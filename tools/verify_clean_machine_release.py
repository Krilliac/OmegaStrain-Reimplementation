#!/usr/bin/env python3
"""Clean-machine Windows portable release verifier for OpenOmega.

Verifies a packaged ``OpenOmega-<version>-windows-x86_64.zip`` and its
``<zip>.sha256`` sidecar in an isolated temporary environment with a stripped
``PATH``, fresh ``LOCALAPPDATA``/``APPDATA``/``USERPROFILE``/``TEMP``, and an
unrelated working directory:

1. Validates BOM-free ASCII SHA-256 sidecar syntax and ZIP digest.
2. Enforces the exact 11-entry (2 directories + 9 files) package allowlist and
   rejects unsafe paths, symlinks, and Windows reparse points.
3. Exercises ``launch-openomega.cmd`` for zero-frame genesis, native-save
   reopen non-mutation, sentinel cleanup, valid & invalid
   ``--set=accessibility.*`` overrides, and isolated ``--input-profile``.
4. Optionally runs ``--with-gpu-smoke`` via ``tools/launch_openomega_smoke.py``
   against the extracted ``openomega.exe``.

Stdlib-only; zero hardcoded user paths or drive letters.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import stat
import subprocess
import sys
import tempfile
import zipfile
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Callable, Sequence

FILE_ATTRIBUTE_REPARSE_POINT = 0x0400
MAX_SIDECAR_BYTES = 4096
DEFAULT_TIMEOUT_SECONDS = 15.0
MAX_TIMEOUT_SECONDS = 120.0

ZIP_NAME_PATTERN = re.compile(r"^OpenOmega-[A-Za-z0-9._-]+-windows-x86_64\.zip$")

EXPECTED_RELATIVE_FILES: tuple[str, ...] = (
    "LICENSE",
    "LICENSES/SDL3.txt",
    "NOTICE",
    "README-WINDOWS.md",
    "THIRD_PARTY_NOTICES.md",
    "TRADEMARKS.md",
    "launch-openomega.cmd",
    "openomega.exe",
    "openomega_launcher.exe",
)

EXPECTED_RELATIVE_DIRS: tuple[str, ...] = (
    "",
    "LICENSES",
)

ZERO_FRAME_STDOUT = (
    "OpenOmega native persistence: profiles=0\n"
    "OpenOmega native shell: rendered_frames=0\n"
)

INVALID_ACCESSIBILITY_STDERR = (
    "runtime configuration: accessibility.ui_scale_percent must be in [100, 200]\n"
)


class ReleaseVerificationError(Exception):
    """Fail-closed error raised when a release contract invariant is violated."""


@dataclass(frozen=True)
class LauncherInvocation:
    exit_code: int
    stdout: str
    stderr: str


@dataclass(frozen=True)
class VerificationReport:
    ok: bool
    package_root: str
    sha256_verified: bool
    entries_verified: int
    cases_passed: list[str]
    gpu_smoke_ok: bool | None
    errors: list[str]


LauncherRunner = Callable[
    [Path, Path, Sequence[str], dict[str, str], float], LauncherInvocation
]


def _is_reparse_or_symlink(path: Path) -> bool:
    try:
        st = os.lstat(path)
    except OSError:
        return False
    if stat.S_ISLNK(st.st_mode):
        return True
    attrs = getattr(st, "st_file_attributes", 0)
    return bool(attrs & FILE_ATTRIBUTE_REPARSE_POINT)


def ensure_no_reparse_in_chain(path: Path, *, require_exists: bool = True) -> Path:
    """Reject symlinks and Windows reparse points on ``path`` and every ancestor."""
    expanded = Path(os.path.abspath(str(path)))
    if require_exists and not expanded.exists() and not _is_reparse_or_symlink(expanded):
        raise ReleaseVerificationError("required path does not exist")
    for candidate in (expanded, *expanded.parents):
        if _is_reparse_or_symlink(candidate):
            raise ReleaseVerificationError("symlink or reparse point rejected")
    return expanded


def expected_package_entries(package_root_name: str) -> set[str]:
    """Return the exact 11-entry normalized set (2 dirs with trailing '/', 9 files)."""
    entries: set[str] = set()
    for rel_dir in EXPECTED_RELATIVE_DIRS:
        if rel_dir:
            entries.add(f"{package_root_name}/{rel_dir}/")
        else:
            entries.add(f"{package_root_name}/")
    for rel_file in EXPECTED_RELATIVE_FILES:
        entries.add(f"{package_root_name}/{rel_file}")
    return entries


def compute_file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        while True:
            chunk = handle.read(65536)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest()


def verify_sha256_sidecar(zip_path: Path, sidecar_path: Path) -> str:
    """Validate BOM-free ASCII sidecar syntax and match against the ZIP digest."""
    safe_zip = ensure_no_reparse_in_chain(zip_path, require_exists=True)
    safe_sidecar = ensure_no_reparse_in_chain(sidecar_path, require_exists=True)
    if not safe_zip.is_file() or not safe_sidecar.is_file():
        raise ReleaseVerificationError("zip and sha256 sidecar must be regular files")
    if ZIP_NAME_PATTERN.fullmatch(safe_zip.name) is None:
        raise ReleaseVerificationError("zip filename does not match OpenOmega Windows pattern")

    raw = safe_sidecar.read_bytes()
    if len(raw) > MAX_SIDECAR_BYTES:
        raise ReleaseVerificationError("sha256 sidecar exceeds size limit")
    if any(byte > 0x7F for byte in raw):
        raise ReleaseVerificationError("sha256 sidecar is not BOM-free ASCII")
    text = raw.decode("ascii")
    pattern = re.compile(r"^([0-9a-f]{64})  " + re.escape(safe_zip.name) + r"\r\n\Z")
    match = pattern.match(text)
    if match is None:
        raise ReleaseVerificationError("sha256 sidecar does not match exact syntax contract")

    expected_digest = match.group(1)
    actual_digest = compute_file_sha256(safe_zip)
    if actual_digest != expected_digest:
        raise ReleaseVerificationError("sha256 sidecar digest does not match zip")
    return actual_digest


def _normalize_zip_member_name(name: str) -> str:
    if not name or "\\" in name or name.startswith("/") or re.match(r"^[A-Za-z]:", name):
        raise ReleaseVerificationError(f"unsafe zip member name: {name!r}")
    parts = [part for part in name.rstrip("/").split("/") if part]
    if not parts or any(part in (".", "..") for part in parts):
        raise ReleaseVerificationError(f"unsafe zip member traversal: {name!r}")
    normalized = "/".join(parts)
    if name.endswith("/"):
        normalized += "/"
    return normalized


def verify_and_extract_zip(zip_path: Path, extract_dir: Path) -> tuple[Path, int]:
    """Verify exact 11-entry ZIP allowlist, extract cleanly, and re-verify extracted tree."""
    package_root_name = zip_path.stem
    expected = expected_package_entries(package_root_name)

    with zipfile.ZipFile(zip_path, "r") as archive:
        seen: list[str] = []
        for info in archive.infolist():
            mode = (info.external_attr >> 16) & 0o170000
            if mode == stat.S_IFLNK:
                raise ReleaseVerificationError("zip archive contains a symlink entry")
            normalized = _normalize_zip_member_name(info.filename)
            seen.append(normalized)
            if info.is_dir():
                if not normalized.endswith("/"):
                    seen[-1] = normalized + "/"
            else:
                # Ensure parent directory entries are accounted for if a producer omitted explicit
                # directory records while still enforcing exact regular-file membership.
                pass

        if len(seen) != len(set(seen)):
            raise ReleaseVerificationError("zip archive contains duplicate member names")

        # Require every regular file to match and disallow any extra entries; allow ZIP tools that
        # either include explicit directory entries or omit them, then verify the extracted tree
        # has the exact 11 entries.
        file_members = {entry for entry in seen if not entry.endswith("/")}
        expected_files = {entry for entry in expected if not entry.endswith("/")}
        dir_members = {entry for entry in seen if entry.endswith("/")}
        expected_dirs = {entry for entry in expected if entry.endswith("/")}
        if file_members != expected_files or not dir_members.issubset(expected_dirs):
            raise ReleaseVerificationError(
                "zip member list does not match the exact 2-directory / 9-file allowlist"
            )

        archive.extractall(extract_dir)

    actual_extracted: set[str] = set()
    for root, dirs, files in os.walk(extract_dir, followlinks=False):
        root_path = Path(root)
        for dirname in dirs:
            entry_path = root_path / dirname
            if _is_reparse_or_symlink(entry_path):
                raise ReleaseVerificationError("extracted package contains a reparse point")
            rel = entry_path.relative_to(extract_dir).as_posix() + "/"
            actual_extracted.add(rel)
        for filename in files:
            entry_path = root_path / filename
            if _is_reparse_or_symlink(entry_path) or not entry_path.is_file():
                raise ReleaseVerificationError("extracted package contains a non-regular entry")
            rel = entry_path.relative_to(extract_dir).as_posix()
            actual_extracted.add(rel)

    if actual_extracted != expected:
        raise ReleaseVerificationError(
            "extracted package tree does not match the exact 11-entry allowlist"
        )
    return extract_dir / package_root_name, len(actual_extracted)


def tree_manifest(root: Path) -> dict[str, tuple[str, int, str]]:
    """Deterministic manifest of directories and regular files (type, size, sha256)."""
    manifest: dict[str, tuple[str, int, str]] = {}
    if not root.exists():
        return manifest
    for cur_root, dirs, files in os.walk(root, followlinks=False):
        cur_path = Path(cur_root)
        for dirname in sorted(dirs):
            entry = cur_path / dirname
            if _is_reparse_or_symlink(entry):
                raise ReleaseVerificationError("reparse point encountered during manifest scan")
            rel = entry.relative_to(root).as_posix() + "/"
            manifest[rel] = ("dir", 0, "")
        for filename in sorted(files):
            entry = cur_path / filename
            if _is_reparse_or_symlink(entry) or not entry.is_file():
                raise ReleaseVerificationError("non-regular entry encountered during manifest scan")
            rel = entry.relative_to(root).as_posix()
            manifest[rel] = ("file", entry.stat().st_size, compute_file_sha256(entry))
    return manifest


def assert_native_save_genesis(profile_root: Path) -> None:
    """Verify native-save genesis files exist and zero crash-recovery sentinels remain."""
    local_app_data = profile_root / "LocalAppData"
    native_save = local_app_data / "OpenOmega" / "native-save"
    if not native_save.is_dir():
        raise ReleaseVerificationError("native-save directory was not created on first startup")

    found_files: list[str] = []
    for cur_root, _, files in os.walk(native_save, followlinks=False):
        cur_path = Path(cur_root)
        for filename in files:
            entry = cur_path / filename
            if _is_reparse_or_symlink(entry):
                raise ReleaseVerificationError("native-save contains a reparse point")
            rel = entry.relative_to(native_save).as_posix()
            found_files.append(rel)
            lower = filename.lower()
            if "sentinel" in lower or lower.endswith(".tmp"):
                raise ReleaseVerificationError(f"lingering sentinel or temp file: {rel}")

    if not found_files:
        raise ReleaseVerificationError("native-save genesis produced no database files")

    # Also verify no crash sentinel was left under LocalAppData/OpenOmega.
    openomega_dir = local_app_data / "OpenOmega"
    for entry in openomega_dir.iterdir():
        if "sentinel" in entry.name.lower():
            raise ReleaseVerificationError(f"lingering crash sentinel after clean exit: {entry.name}")


def build_clean_machine_env(profile_dir: Path) -> dict[str, str]:
    """Build a minimal isolated Windows environment with stripped PATH."""
    system_root = os.environ.get("SystemRoot") or os.environ.get("WINDIR") or ""
    if not system_root:
        raise ReleaseVerificationError("SystemRoot/WINDIR environment variable is unavailable")
    system32 = str(Path(system_root) / "System32")
    comspec = str(Path(system32) / "cmd.exe")
    local_app_data = profile_dir / "LocalAppData"
    roaming_app_data = profile_dir / "AppData"
    temp_dir = profile_dir / "Temp"
    return {
        "ComSpec": comspec,
        "SystemRoot": system_root,
        "WINDIR": system_root,
        "PATH": f"{system32};{system_root}",
        "LOCALAPPDATA": str(local_app_data),
        "APPDATA": str(roaming_app_data),
        "USERPROFILE": str(profile_dir),
        "TEMP": str(temp_dir),
        "TMP": str(temp_dir),
        "OPENOMEGA_DISABLE_STARTUP_DIALOG": "1",
    }


def default_launcher_runner(
    launcher: Path,
    working_dir: Path,
    arguments: Sequence[str],
    env: dict[str, str],
    timeout_seconds: float,
) -> LauncherInvocation:
    comspec = env.get("ComSpec", "")
    if not comspec or not Path(comspec).is_file():
        raise ReleaseVerificationError("Windows ComSpec cmd.exe is unavailable")
    cmd = [comspec, "/d", "/s", "/c", "call", str(launcher), *arguments]
    try:
        completed = subprocess.run(
            cmd,
            cwd=str(working_dir),
            env=env,
            capture_output=True,
            timeout=timeout_seconds,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        raise ReleaseVerificationError("launcher subprocess exceeded timeout") from exc
    stdout = completed.stdout.decode("utf-8", errors="replace").replace("\r\n", "\n").replace("\r", "\n")
    stderr = completed.stderr.decode("utf-8", errors="replace").replace("\r\n", "\n").replace("\r", "\n")
    return LauncherInvocation(exit_code=completed.returncode, stdout=stdout, stderr=stderr)


def _check_case(
    name: str,
    runner: LauncherRunner,
    launcher: Path,
    working_dir: Path,
    arguments: Sequence[str],
    env: dict[str, str],
    timeout_seconds: float,
    expected_exit: int,
    expected_stdout: str,
    expected_stderr: str,
) -> None:
    result = runner(launcher, working_dir, arguments, env, timeout_seconds)
    if result.exit_code != expected_exit:
        raise ReleaseVerificationError(
            f"{name}: expected exit {expected_exit}, got {result.exit_code}"
        )
    if result.stdout != expected_stdout:
        raise ReleaseVerificationError(f"{name}: stdout mismatch")
    if result.stderr != expected_stderr:
        raise ReleaseVerificationError(f"{name}: stderr mismatch")


def run_gpu_smoke(
    extracted_exe: Path,
    smoke_out_dir: Path,
    base_env: dict[str, str],
    timeout_seconds: float,
    gpu_driver: str = "direct3d12",
) -> bool:
    smoke_script = Path(__file__).resolve().parent / "launch_openomega_smoke.py"
    if not smoke_script.is_file():
        raise ReleaseVerificationError("tools/launch_openomega_smoke.py is unavailable")
    smoke_env = dict(base_env)
    smoke_env["SDL_AUDIO_DRIVER"] = "dummy"
    smoke_env["SDL_GPU_DRIVER"] = gpu_driver
    completed = subprocess.run(
        [
            sys.executable,
            "-I",
            str(smoke_script),
            "--exe",
            str(extracted_exe),
            "--mode",
            "menu",
            "--mode",
            "sandbox",
            "--out-dir",
            str(smoke_out_dir),
        ],
        env=smoke_env,
        capture_output=True,
        timeout=max(timeout_seconds, 60.0),
        check=False,
    )
    if completed.returncode != 0:
        raise ReleaseVerificationError(
            f"gpu smoke failed with exit code {completed.returncode}"
        )
    try:
        payload = json.loads(completed.stdout.decode("utf-8", errors="replace"))
    except json.JSONDecodeError as exc:
        raise ReleaseVerificationError("gpu smoke produced invalid JSON") from exc
    if not isinstance(payload, dict) or not payload.get("ok"):
        raise ReleaseVerificationError("gpu smoke summary reported failure")
    return True


def verify_release_archive(
    zip_path: Path,
    sidecar_path: Path | None = None,
    *,
    with_gpu_smoke: bool = False,
    gpu_driver: str = "direct3d12",
    timeout_seconds: float = DEFAULT_TIMEOUT_SECONDS,
    runner: LauncherRunner = default_launcher_runner,
    env_builder: Callable[[Path], dict[str, str]] = build_clean_machine_env,
) -> VerificationReport:
    if not (1.0 <= timeout_seconds <= MAX_TIMEOUT_SECONDS):
        raise ReleaseVerificationError("timeout must be in [1, 120] seconds")

    resolved_sidecar = sidecar_path if sidecar_path is not None else Path(str(zip_path) + ".sha256")
    verify_sha256_sidecar(zip_path, resolved_sidecar)

    cases_passed: list[str] = []
    gpu_smoke_ok: bool | None = None

    with tempfile.TemporaryDirectory(prefix="openomega_clean_release_") as tmp_name:
        tmp_root = Path(tmp_name)
        extract_dir = tmp_root / "extract"
        unrelated_dir = tmp_root / "unrelated"
        profile_dir = tmp_root / "profile"
        input_profile_dir = tmp_root / "input_profile"
        smoke_out_dir = tmp_root / "smoke_out"
        for directory in (
            extract_dir,
            unrelated_dir,
            profile_dir / "LocalAppData",
            profile_dir / "AppData",
            profile_dir / "Temp",
            input_profile_dir,
            smoke_out_dir,
        ):
            directory.mkdir(parents=True, exist_ok=True)

        package_root, entry_count = verify_and_extract_zip(zip_path, extract_dir)
        launcher = package_root / "launch-openomega.cmd"
        extracted_exe = package_root / "openomega.exe"

        package_before = tree_manifest(package_root)
        unrelated_before = tree_manifest(unrelated_dir)
        env = env_builder(profile_dir)

        # 1. Zero-frame genesis + clean exit (no lingering sentinels).
        _check_case(
            "zero_frames_genesis",
            runner,
            launcher,
            unrelated_dir,
            ["--frames=0"],
            env,
            timeout_seconds,
            0,
            ZERO_FRAME_STDOUT,
            "",
        )
        assert_native_save_genesis(profile_dir)
        if tree_manifest(package_root) != package_before:
            raise ReleaseVerificationError("zero_frames_genesis mutated extracted package")
        if tree_manifest(unrelated_dir) != unrelated_before:
            raise ReleaseVerificationError("zero_frames_genesis mutated unrelated working dir")
        profile_after_genesis = tree_manifest(profile_dir)
        cases_passed.append("zero_frames_genesis")

        # 2. Zero-frame native persistence reopen (zero mutation).
        _check_case(
            "zero_frames_reopen",
            runner,
            launcher,
            unrelated_dir,
            ["--frames=0"],
            env,
            timeout_seconds,
            0,
            ZERO_FRAME_STDOUT,
            "",
        )
        if tree_manifest(profile_dir) != profile_after_genesis:
            raise ReleaseVerificationError("zero_frames_reopen mutated profile state")
        cases_passed.append("zero_frames_reopen")

        # 3. Valid --set=accessibility.* overrides (exit 0, zero save mutation).
        _check_case(
            "accessibility_overrides_valid",
            runner,
            launcher,
            unrelated_dir,
            [
                "--set=accessibility.high_contrast_hud=true",
                "--set=accessibility.ui_scale_percent=125",
                "--set=accessibility.toggle_aim=true",
                "--set=accessibility.audio_cue_captions=true",
                "--frames=0",
            ],
            env,
            timeout_seconds,
            0,
            ZERO_FRAME_STDOUT,
            "",
        )
        if tree_manifest(profile_dir) != profile_after_genesis:
            raise ReleaseVerificationError("accessibility_overrides_valid mutated profile state")
        cases_passed.append("accessibility_overrides_valid")

        # 4. Out-of-range --set=accessibility.ui_scale_percent=999 (exit 1, sanitized stderr).
        _check_case(
            "accessibility_scale_invalid",
            runner,
            launcher,
            unrelated_dir,
            ["--set=accessibility.ui_scale_percent=999", "--frames=0"],
            env,
            timeout_seconds,
            1,
            "",
            INVALID_ACCESSIBILITY_STDERR,
        )
        if tree_manifest(profile_dir) != profile_after_genesis:
            raise ReleaseVerificationError("accessibility_scale_invalid mutated profile state")
        cases_passed.append("accessibility_scale_invalid")

        # 5. Isolated --input-profile=<isolated>/input_bindings.cfg --frames=0 (exit 0).
        isolated_input_cfg = input_profile_dir / "input_bindings.cfg"
        isolated_input_cfg.write_text(
            "move_forward.primary=key:W\ngamepad.deadzone_percent=15\n",
            encoding="ascii",
            newline="\n",
        )
        _check_case(
            "isolated_input_profile",
            runner,
            launcher,
            unrelated_dir,
            [f"--input-profile={isolated_input_cfg}", "--frames=0"],
            env,
            timeout_seconds,
            0,
            ZERO_FRAME_STDOUT,
            "",
        )
        if tree_manifest(profile_dir) != profile_after_genesis:
            raise ReleaseVerificationError("isolated_input_profile mutated profile state")
        if tree_manifest(package_root) != package_before:
            raise ReleaseVerificationError("package tree mutated during verification")
        if tree_manifest(unrelated_dir) != unrelated_before:
            raise ReleaseVerificationError("unrelated directory mutated during verification")
        cases_passed.append("isolated_input_profile")

        if with_gpu_smoke:
            gpu_smoke_ok = run_gpu_smoke(
                extracted_exe, smoke_out_dir, env, timeout_seconds, gpu_driver=gpu_driver
            )
            cases_passed.append("gpu_smoke")

        return VerificationReport(
            ok=True,
            package_root=package_root.name,
            sha256_verified=True,
            entries_verified=entry_count,
            cases_passed=cases_passed,
            gpu_smoke_ok=gpu_smoke_ok,
            errors=[],
        )


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify OpenOmega Windows portable release ZIP in an isolated environment."
    )
    parser.add_argument("--zip", required=True, type=Path, help="Path to portable ZIP archive.")
    parser.add_argument(
        "--sha256",
        default=None,
        type=Path,
        help="Optional path to .zip.sha256 sidecar (defaults to <zip>.sha256).",
    )
    parser.add_argument(
        "--with-gpu-smoke",
        action="store_true",
        help="Also run tools/launch_openomega_smoke.py (menu + sandbox) on extracted openomega.exe.",
    )
    parser.add_argument(
        "--gpu-driver",
        default="direct3d12",
        help="SDL_GPU_DRIVER for --with-gpu-smoke (default: direct3d12).",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=DEFAULT_TIMEOUT_SECONDS,
        help="Per-launch timeout in seconds (1..120, default: 15).",
    )
    args = parser.parse_args(argv)

    try:
        report = verify_release_archive(
            args.zip,
            args.sha256,
            with_gpu_smoke=args.with_gpu_smoke,
            gpu_driver=args.gpu_driver,
            timeout_seconds=args.timeout,
        )
    except ReleaseVerificationError as exc:
        failure = VerificationReport(
            ok=False,
            package_root=args.zip.stem,
            sha256_verified=False,
            entries_verified=0,
            cases_passed=[],
            gpu_smoke_ok=None,
            errors=[str(exc)],
        )
        print(json.dumps(asdict(failure), sort_keys=True))
        return 1

    print(json.dumps(asdict(report), sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
