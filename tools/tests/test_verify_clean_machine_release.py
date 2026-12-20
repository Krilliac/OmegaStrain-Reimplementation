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

    def test_gpu_smoke_rejects_missing_duplicate_or_windowed_results(self) -> None:
        menu = {"mode": "menu", "ok": True, "diagnostic": {"headless": True}}
        sandbox = dict(menu, mode="sandbox")
        for modes in ([], [menu], [menu, menu], [menu, dict(sandbox, ok=False)],
                      [menu, dict(sandbox, diagnostic={})],
                      [menu, dict(sandbox, diagnostic={"headless": "false"})],
                      [menu, dict(sandbox, diagnostic={"headless": False})]):
            proc = mock.Mock(returncode=0, stdout=json.dumps({"ok": True, "modes": modes}).encode())
            with self.subTest(modes=modes), mock.patch.object(
                    verifier.subprocess, "run", return_value=proc):
                with self.assertRaises(verifier.ReleaseVerificationError):
                    verifier.run_gpu_smoke(Path("synthetic.exe"), Path("out"), {}, 15.0,
                                           gpu_driver="direct3d12")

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
                proc.stdout = json.dumps({"ok": True, "modes": [
                    {"mode": mode, "ok": True, "diagnostic": {"headless": True}}
                    for mode in ("menu", "sandbox")
                ]}).encode("utf-8")
                proc.stderr = b""
                return proc

            for inherited_headless in (None, "0"):
                with self.subTest(inherited_headless=inherited_headless):
                    base_env = {"PATH": "synthetic"}
                    if inherited_headless is not None:
                        base_env["OPENOMEGA_HEADLESS"] = inherited_headless
                    original_env = dict(base_env)
                    with mock.patch.object(verifier.subprocess, "run", side_effect=fake_run):
                        ok = verifier.run_gpu_smoke(
                            exe_path, out_dir, base_env, 15.0, gpu_driver="direct3d12"
                        )
                    self.assertTrue(ok)
                    self.assertEqual(base_env, original_env)
                    self.assertEqual(captured["env"]["OPENOMEGA_HEADLESS"], "1")

            cmd = captured["cmd"]
            assert isinstance(cmd, list)
            smoke_argv = cmd[3:]
            parsed = smoke._build_parser().parse_args(smoke_argv)
            self.assertEqual(parsed.exe, exe_path)
            self.assertEqual(parsed.out_dir, out_dir)
            self.assertEqual(parsed.modes, ["menu", "sandbox"])
            self.assertTrue(parsed.diagnostic_summary)
            env = captured["env"]
            assert isinstance(env, dict)
            self.assertEqual(env["SDL_AUDIO_DRIVER"], "dummy")
            self.assertEqual(env["SDL_GPU_DRIVER"], "direct3d12")

    def test_install_tree_windows_layout_passes_clean_machine_checks(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp) / PACKAGE_ROOT
            (tree / "LICENSES").mkdir(parents=True)
            for rel_file in verifier.EXPECTED_RELATIVE_FILES:
                (tree / rel_file).write_text(f"synthetic:{rel_file}\n", encoding="ascii")

            recorded_launchers: list[Path] = []
            recorded_args: list[list[str]] = []
            base_runner = make_fake_runner(recorded_calls=recorded_args)

            def capturing_runner(
                launcher: Path,
                working_dir: Path,
                arguments: Sequence[str],
                env: dict[str, str],
                timeout_seconds: float,
            ) -> verifier.LauncherInvocation:
                recorded_launchers.append(launcher)
                return base_runner(launcher, working_dir, arguments, env, timeout_seconds)

            report = verifier.verify_install_tree(
                tree,
                runner=capturing_runner,
                env_builder=make_fake_env,
            )
            self.assertTrue(report.ok)
            self.assertFalse(report.sha256_verified)
            self.assertEqual(report.package_root, PACKAGE_ROOT)
            self.assertEqual(report.entries_verified, 10)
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
            self.assertTrue(all(path.name == "launch-openomega.cmd" for path in recorded_launchers))
            self.assertEqual(len(recorded_args), 5)

    def test_install_tree_linux_layout_passes_with_xdg_native_save(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp) / "OpenOmega-0.1.0-linux-x86_64"
            bin_dir = tree / "bin"
            bin_dir.mkdir(parents=True)
            exe = bin_dir / "openomega"
            exe.write_bytes(b"#!/bin/sh\n")
            exe.chmod(0o755)

            def make_posix_env(profile_dir: Path) -> dict[str, str]:
                return {
                    "PATH": "/usr/bin:/bin",
                    "HOME": str(profile_dir),
                    "XDG_CONFIG_HOME": str(profile_dir / "XdgConfig"),
                    "XDG_DATA_HOME": str(profile_dir / "XdgData"),
                    "XDG_STATE_HOME": str(profile_dir / "XdgState"),
                    "TMPDIR": str(profile_dir / "Temp"),
                    "TEMP": str(profile_dir / "Temp"),
                    "TMP": str(profile_dir / "Temp"),
                    "OPENOMEGA_DISABLE_STARTUP_DIALOG": "1",
                }

            def make_xdg_runner(*, leave_xdg_sentinel: bool = False) -> verifier.LauncherRunner:
                def runner(
                    launcher: Path,
                    working_dir: Path,
                    arguments: Sequence[str],
                    env: dict[str, str],
                    timeout_seconds: float,
                ) -> verifier.LauncherInvocation:
                    del working_dir, timeout_seconds
                    self.assertEqual(launcher.name, "openomega")
                    args = list(arguments)
                    if "--set=accessibility.ui_scale_percent=999" in args:
                        return verifier.LauncherInvocation(
                            exit_code=1,
                            stdout="",
                            stderr=verifier.INVALID_ACCESSIBILITY_STDERR,
                        )
                    native_save = Path(env["XDG_DATA_HOME"]) / "openomega" / "native-save"
                    native_save.mkdir(parents=True, exist_ok=True)
                    db_file = native_save / "save.db"
                    if not db_file.exists():
                        db_file.write_bytes(b"synthetic-xdg-save-v1")
                    if leave_xdg_sentinel:
                        cfg_dir = Path(env["XDG_CONFIG_HOME"]) / "openomega"
                        cfg_dir.mkdir(parents=True, exist_ok=True)
                        (cfg_dir / "openomega-session.sentinel").write_bytes(b"stale")
                    return verifier.LauncherInvocation(
                        exit_code=0,
                        stdout=verifier.ZERO_FRAME_STDOUT,
                        stderr="",
                    )

                return runner

            report = verifier.verify_install_tree(
                tree,
                runner=make_xdg_runner(),
                env_builder=make_posix_env,
            )
            self.assertTrue(report.ok)
            self.assertFalse(report.sha256_verified)
            self.assertEqual(report.package_root, "OpenOmega-0.1.0-linux-x86_64")
            self.assertEqual(len(report.cases_passed), 5)

            with self.assertRaises(verifier.ReleaseVerificationError):
                verifier.verify_install_tree(
                    tree,
                    runner=make_xdg_runner(leave_xdg_sentinel=True),
                    env_builder=make_posix_env,
                )

    def test_install_tree_rejects_missing_executable_and_symlink_entry(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            empty_tree = Path(tmp) / "empty_tree"
            empty_tree.mkdir()
            (empty_tree / "README.md").write_text("docs only\n", encoding="ascii")
            with self.assertRaises(verifier.ReleaseVerificationError):
                verifier.inspect_install_tree(empty_tree)

            linked_tree = Path(tmp) / "linked_tree"
            linked_tree.mkdir()
            exe = linked_tree / "openomega.exe"
            exe.write_bytes(b"MZ")
            suspect = linked_tree / "suspicious_link"
            suspect.write_text("target", encoding="ascii")

            real_check = verifier._is_reparse_or_symlink

            def fake_reparse(path: Path) -> bool:
                if path == suspect:
                    return True
                return real_check(path)

            with mock.patch.object(verifier, "_is_reparse_or_symlink", side_effect=fake_reparse):
                with self.assertRaises(verifier.ReleaseVerificationError):
                    verifier.inspect_install_tree(linked_tree)

    def test_cli_install_tree_mutually_exclusive_with_zip_and_rejects_sha256(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp) / "tree"
            tree.mkdir()
            zip_path = Path(tmp) / ZIP_FILENAME

            stderr_buf = io.StringIO()
            with mock.patch.object(sys, "stderr", stderr_buf):
                with self.assertRaises(SystemExit) as cm:
                    verifier.main(["--zip", str(zip_path), "--install-tree", str(tree)])
            self.assertEqual(cm.exception.code, 2)

            stdout_buf = io.StringIO()
            with redirect_stdout(stdout_buf):
                rc = verifier.main(
                    ["--install-tree", str(tree), "--sha256", str(tmp) + "/fake.sha256"]
                )
            self.assertEqual(rc, 1)
            payload = json.loads(stdout_buf.getvalue())
            self.assertFalse(payload["ok"])
            self.assertTrue(any("--sha256" in err for err in payload["errors"]))

            missing_tree = Path(tmp) / "does_not_exist"
            missing_buf = io.StringIO()
            with redirect_stdout(missing_buf):
                rc_missing = verifier.main(["--install-tree", str(missing_tree)])
            self.assertEqual(rc_missing, 1)
            missing_payload = json.loads(missing_buf.getvalue())
            self.assertFalse(missing_payload["ok"])
            self.assertTrue(missing_payload["errors"])

    def test_default_launcher_runner_dispatches_cmd_sh_and_direct_binary(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            direct_bin = tmp_path / "openomega"
            shell_wrap = tmp_path / "launch-openomega.sh"
            direct_bin.write_bytes(b"")
            shell_wrap.write_bytes(b"")

            seen_cmds: list[list[str]] = []

            def fake_run(cmd: list[str], **kwargs: object) -> mock.Mock:
                del kwargs
                seen_cmds.append(list(cmd))
                proc = mock.Mock()
                proc.returncode = 0
                proc.stdout = verifier.ZERO_FRAME_STDOUT.encode("utf-8")
                proc.stderr = b""
                return proc

            with mock.patch.object(verifier.subprocess, "run", side_effect=fake_run):
                res_bin = verifier.default_launcher_runner(
                    direct_bin, tmp_path, ["--frames=0"], {"PATH": "/usr/bin:/bin"}, 5.0
                )
                res_sh = verifier.default_launcher_runner(
                    shell_wrap, tmp_path, ["--frames=0"], {"PATH": "/usr/bin:/bin"}, 5.0
                )

            self.assertEqual(res_bin.exit_code, 0)
            self.assertEqual(res_sh.exit_code, 0)
            self.assertEqual(seen_cmds[0], [str(direct_bin), "--frames=0"])
            self.assertEqual(seen_cmds[1], ["/bin/sh", str(shell_wrap), "--frames=0"])


if __name__ == "__main__":
    unittest.main()
