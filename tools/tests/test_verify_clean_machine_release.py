"""Synthetic unit tests for tools/verify_clean_machine_release.py."""

from __future__ import annotations

import hashlib
import io
import json
import sys
import tempfile
import unittest
import zipfile
from contextlib import redirect_stdout
from pathlib import Path
from typing import Sequence
from unittest import mock

TOOLS_DIR = Path(__file__).resolve().parents[1]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import launch_openomega_smoke as smoke  # noqa: E402
import verify_clean_machine_release as verifier  # noqa: E402

PACKAGE_ROOT = "OpenOmega-0.1.0-windows-x86_64"
ZIP_FILENAME = f"{PACKAGE_ROOT}.zip"


def build_synthetic_package(
    directory: Path,
    *,
    extra_file: str | None = None,
    omit_file: str | None = None,
    bad_digest: bool = False,
    non_ascii_sidecar: bool = False,
) -> tuple[Path, Path]:
    zip_path = directory / ZIP_FILENAME
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr(f"{PACKAGE_ROOT}/", "")
        archive.writestr(f"{PACKAGE_ROOT}/LICENSES/", "")
        for rel_file in verifier.EXPECTED_RELATIVE_FILES:
            if rel_file == omit_file:
                continue
            archive.writestr(f"{PACKAGE_ROOT}/{rel_file}", f"synthetic:{rel_file}\n")
        if extra_file is not None:
            archive.writestr(f"{PACKAGE_ROOT}/{extra_file}", "unexpected\n")

    digest = hashlib.sha256(zip_path.read_bytes()).hexdigest()
    if bad_digest:
        digest = ("0" if digest[0] != "0" else "1") + digest[1:]
    sidecar_path = Path(str(zip_path) + ".sha256")
    if non_ascii_sidecar:
        sidecar_path.write_bytes(b"\xef\xbb\xbf" + f"{digest}  {ZIP_FILENAME}\r\n".encode("ascii"))
    else:
        sidecar_path.write_bytes(f"{digest}  {ZIP_FILENAME}\r\n".encode("ascii"))
    return zip_path, sidecar_path


def make_fake_env(profile_dir: Path) -> dict[str, str]:
    return {
        "ComSpec": "synthetic-cmd",
        "PATH": "synthetic-system32;synthetic-windows",
        "LOCALAPPDATA": str(profile_dir / "LocalAppData"),
        "APPDATA": str(profile_dir / "AppData"),
        "USERPROFILE": str(profile_dir),
        "TEMP": str(profile_dir / "Temp"),
        "TMP": str(profile_dir / "Temp"),
        "OPENOMEGA_DISABLE_STARTUP_DIALOG": "1",
    }


def make_fake_runner(
    *,
    leave_sentinel: bool = False,
    mutate_on_reopen: bool = False,
    mutate_package: bool = False,
    recorded_calls: list[list[str]] | None = None,
) -> verifier.LauncherRunner:
    state = {"calls": 0}

    def runner(
        launcher: Path,
        working_dir: Path,
        arguments: Sequence[str],
        env: dict[str, str],
        timeout_seconds: float,
    ) -> verifier.LauncherInvocation:
        del working_dir, timeout_seconds
        state["calls"] += 1
        args = list(arguments)
        if recorded_calls is not None:
            recorded_calls.append(args)

        if mutate_package:
            (launcher.parent / "mutated.txt").write_text("bad\n", encoding="ascii")

        if "--set=accessibility.ui_scale_percent=999" in args:
            return verifier.LauncherInvocation(
                exit_code=1,
                stdout="",
                stderr=verifier.INVALID_ACCESSIBILITY_STDERR,
            )

        native_save = Path(env["LOCALAPPDATA"]) / "OpenOmega" / "native-save"
        native_save.mkdir(parents=True, exist_ok=True)
        db_file = native_save / "save.db"
        if not db_file.exists():
            db_file.write_bytes(b"synthetic-save-v1")
        elif mutate_on_reopen and state["calls"] == 2:
            db_file.write_bytes(b"synthetic-save-mutated")

        if leave_sentinel:
            (native_save / "crash_sentinel.lock").write_bytes(b"stale")

        return verifier.LauncherInvocation(
            exit_code=0,
            stdout=verifier.ZERO_FRAME_STDOUT,
            stderr="",
        )

    return runner


class VerifyCleanMachineReleaseTests(unittest.TestCase):
    def test_valid_package_passes_all_clean_machine_checks(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            zip_path, sidecar_path = build_synthetic_package(Path(tmp))
            recorded: list[list[str]] = []
            report = verifier.verify_release_archive(
                zip_path,
                sidecar_path,
                runner=make_fake_runner(recorded_calls=recorded),
                env_builder=make_fake_env,
            )
            self.assertTrue(report.ok)
            self.assertTrue(report.sha256_verified)
            self.assertEqual(report.entries_verified, 11)
            self.assertEqual(report.package_root, PACKAGE_ROOT)
            self.assertEqual(
                report.cases_passed,
                [
                    "zero_frames_genesis",
                    "zero_frames_reopen",
                    "accessibility_overrides_valid",
                    "accessibility_scale_invalid",
                    "isolated_input_profile",
                ],
            )
            self.assertIsNone(report.gpu_smoke_ok)
            self.assertEqual(len(recorded), 5)
            self.assertTrue(
                any(arg.startswith("--input-profile=") for arg in recorded[4])
            )

    def test_rejects_bad_sha256_and_bom_sidecar(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            zip_path, sidecar_path = build_synthetic_package(Path(tmp), bad_digest=True)
            with self.assertRaises(verifier.ReleaseVerificationError):
                verifier.verify_sha256_sidecar(zip_path, sidecar_path)

        with tempfile.TemporaryDirectory() as tmp:
            zip_path, sidecar_path = build_synthetic_package(Path(tmp), non_ascii_sidecar=True)
            with self.assertRaises(verifier.ReleaseVerificationError):
                verifier.verify_sha256_sidecar(zip_path, sidecar_path)

    def test_rejects_extra_or_missing_zip_member(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            zip_path, sidecar_path = build_synthetic_package(Path(tmp), extra_file="extra.dll")
            with self.assertRaises(verifier.ReleaseVerificationError):
                verifier.verify_release_archive(
                    zip_path,
                    sidecar_path,
                    runner=make_fake_runner(),
                    env_builder=make_fake_env,
                )

        with tempfile.TemporaryDirectory() as tmp:
            zip_path, sidecar_path = build_synthetic_package(
                Path(tmp), omit_file="openomega_launcher.exe"
            )
            with self.assertRaises(verifier.ReleaseVerificationError):
                verifier.verify_release_archive(
                    zip_path,
                    sidecar_path,
                    runner=make_fake_runner(),
                    env_builder=make_fake_env,
                )

    def test_rejects_traversal_and_symlink_zip_members(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            zip_path = Path(tmp) / ZIP_FILENAME
            with zipfile.ZipFile(zip_path, "w") as archive:
                archive.writestr(f"{PACKAGE_ROOT}/../escape.txt", "bad")
            with self.assertRaises(verifier.ReleaseVerificationError):
                verifier.verify_and_extract_zip(zip_path, Path(tmp) / "out")

        with tempfile.TemporaryDirectory() as tmp:
            zip_path = Path(tmp) / ZIP_FILENAME
            with zipfile.ZipFile(zip_path, "w") as archive:
                info = zipfile.ZipInfo(f"{PACKAGE_ROOT}/link")
                info.external_attr = 0o120777 << 16
                archive.writestr(info, "target")
            with self.assertRaises(verifier.ReleaseVerificationError):
                verifier.verify_and_extract_zip(zip_path, Path(tmp) / "out")

    def test_detects_lingering_sentinel_reopen_mutation_and_package_mutation(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            zip_path, sidecar_path = build_synthetic_package(Path(tmp))
            with self.assertRaises(verifier.ReleaseVerificationError):
                verifier.verify_release_archive(
                    zip_path,
                    sidecar_path,
                    runner=make_fake_runner(leave_sentinel=True),
                    env_builder=make_fake_env,
                )
            with self.assertRaises(verifier.ReleaseVerificationError):
                verifier.verify_release_archive(
                    zip_path,
                    sidecar_path,
                    runner=make_fake_runner(mutate_on_reopen=True),
                    env_builder=make_fake_env,
                )
            with self.assertRaises(verifier.ReleaseVerificationError):
                verifier.verify_release_archive(
                    zip_path,
                    sidecar_path,
                    runner=make_fake_runner(mutate_package=True),
                    env_builder=make_fake_env,
                )

    def test_cli_returns_json_error_on_missing_zip(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            missing = Path(tmp) / ZIP_FILENAME
            buf = io.StringIO()
            with redirect_stdout(buf):
                rc = verifier.main(["--zip", str(missing)])
            self.assertEqual(rc, 1)
            payload = json.loads(buf.getvalue())
            self.assertFalse(payload["ok"])
            self.assertTrue(payload["errors"])

    def test_run_gpu_smoke_argv_matches_launch_openomega_smoke_parser(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            exe_path = tmp_path / "openomega.exe"
            out_dir = tmp_path / "smoke_out"
            captured: dict[str, object] = {}

            def fake_run(cmd: list[str], **kwargs: object) -> mock.Mock:
                captured["cmd"] = list(cmd)
                captured["env"] = dict(kwargs["env"])  # type: ignore[arg-type]
                proc = mock.Mock()
                proc.returncode = 0
                proc.stdout = json.dumps({"ok": True, "modes": []}).encode("utf-8")
                proc.stderr = b""
                return proc

            with mock.patch.object(verifier.subprocess, "run", side_effect=fake_run):
                ok = verifier.run_gpu_smoke(
                    exe_path, out_dir, {"PATH": "synthetic"}, 15.0, gpu_driver="direct3d12"
                )

            self.assertTrue(ok)
            cmd = captured["cmd"]
            assert isinstance(cmd, list)
            smoke_argv = cmd[3:]
            parsed = smoke._build_parser().parse_args(smoke_argv)
            self.assertEqual(parsed.exe, exe_path)
            self.assertEqual(parsed.out_dir, out_dir)
            self.assertEqual(parsed.modes, ["menu", "sandbox"])
            env = captured["env"]
            assert isinstance(env, dict)
            self.assertEqual(env["SDL_AUDIO_DRIVER"], "dummy")
            self.assertEqual(env["SDL_GPU_DRIVER"], "direct3d12")


if __name__ == "__main__":
    unittest.main()
