# SDK-6 End-to-End Cook-to-Boot Contract
#
# Runs unconditionally in default CI:
#   omega_assetc cook-scene -> verify-package -> export-package
#   for ALL THREE SDK-6 sample scenes:
#     - samples/sdk6/training_courtyard.ooscene
#     - samples/sdk6/dockyard_infiltration.ooscene
#     - samples/sdk6/research_facility.ooscene
#   verifying OOCOOK01 magic, SHA-256 & chunk-count parity, valid GLB + WAV
#   interchange outputs, and privacy-clean stdout/stderr.
#
# When OMEGA_BOOT_OPENOMEGA is enabled (GPU CI / local GPU host), ALSO boots
# openomega --developer-diagnostics --3d-sandbox --cooked-package=<pkg>
# --start-diagnostic-play --frames=2 in an isolated temp LOCALAPPDATA with
# SDL_AUDIO_DRIVER=dummy for all three cooked scenes.

cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED OMEGA_ASSETC_EXECUTABLE OR NOT EXISTS "${OMEGA_ASSETC_EXECUTABLE}")
    message(FATAL_ERROR "OMEGA_ASSETC_EXECUTABLE must name an existing file: '${OMEGA_ASSETC_EXECUTABLE}'")
endif()
if(NOT DEFINED OMEGA_TRAINING_SCENE OR NOT EXISTS "${OMEGA_TRAINING_SCENE}")
    message(FATAL_ERROR "OMEGA_TRAINING_SCENE does not exist: '${OMEGA_TRAINING_SCENE}'")
endif()
if(NOT DEFINED OMEGA_DOCKYARD_SCENE OR NOT EXISTS "${OMEGA_DOCKYARD_SCENE}")
    message(FATAL_ERROR "OMEGA_DOCKYARD_SCENE does not exist: '${OMEGA_DOCKYARD_SCENE}'")
endif()
if(NOT DEFINED OMEGA_FACILITY_SCENE OR OMEGA_FACILITY_SCENE STREQUAL "")
    get_filename_component(_sdk6_samples_dir "${OMEGA_TRAINING_SCENE}" DIRECTORY)
    set(OMEGA_FACILITY_SCENE "${_sdk6_samples_dir}/research_facility.ooscene")
endif()
if(NOT EXISTS "${OMEGA_FACILITY_SCENE}")
    message(FATAL_ERROR "OMEGA_FACILITY_SCENE does not exist: '${OMEGA_FACILITY_SCENE}'")
endif()
if(NOT DEFINED OMEGA_TEST_WORK_ROOT OR OMEGA_TEST_WORK_ROOT STREQUAL "")
    message(FATAL_ERROR "OMEGA_TEST_WORK_ROOT is required")
endif()

find_program(OMEGA_PYTHON_EXECUTABLE NAMES python3 python REQUIRED)

file(REMOVE_RECURSE "${OMEGA_TEST_WORK_ROOT}")
file(MAKE_DIRECTORY "${OMEGA_TEST_WORK_ROOT}")

set(_verify_script "${OMEGA_TEST_WORK_ROOT}/verify_sdk6_e2e.py")
file(WRITE "${_verify_script}" [=[
import json
import os
import pathlib
import subprocess
import sys

assetc = pathlib.Path(sys.argv[1])
work_root = pathlib.Path(sys.argv[2])
boot_flag = sys.argv[3].strip().upper() in ("1", "ON", "TRUE", "YES")
openomega = pathlib.Path(sys.argv[4]) if len(sys.argv) > 4 and sys.argv[4] else None
scene_paths = [pathlib.Path(p) for p in sys.argv[5:]]

assert len(scene_paths) == 3, f"expected 3 SDK-6 scenes, got {len(scene_paths)}"

for scene in scene_paths:
    stem = scene.stem
    pkg_path = work_root / f"{stem}.oocook"
    export_dir = work_root / f"{stem}_export"
    export_dir.mkdir(parents=True, exist_ok=True)

    # 1. cook-scene
    cook = subprocess.run(
        [str(assetc), "cook-scene", str(scene), "--output", str(pkg_path)],
        capture_output=True,
        text=True,
        check=False,
    )
    if cook.returncode != 0:
        raise SystemExit(
            f"cook-scene failed for {stem} (rc={cook.returncode}):\nSTDOUT:\n{cook.stdout}\nSTDERR:\n{cook.stderr}"
        )
    if stem in cook.stdout or stem in cook.stderr:
        raise SystemExit(f"privacy violation: scene name leaked in cook-scene output for {stem}")

    cook_json = json.loads(cook.stdout)
    assert cook_json.get("chunk_count", 0) >= 2, f"expected >= 2 cooked chunks for {stem}: {cook_json}"
    assert cook_json.get("package_bytes", 0) > 64, f"unexpected package_bytes for {stem}: {cook_json}"
    sha = cook_json.get("sha256", "")
    assert len(sha) == 64 and all(c in "0123456789abcdef" for c in sha), f"bad sha256: {sha!r}"

    pkg_bytes = pkg_path.read_bytes()
    assert pkg_bytes[:8] == b"OOCOOK01", f"missing OOCOOK01 magic in {stem}.oocook"

    # 2. verify-package
    ver = subprocess.run(
        [str(assetc), "verify-package", str(pkg_path)],
        capture_output=True,
        text=True,
        check=False,
    )
    if ver.returncode != 0:
        raise SystemExit(
            f"verify-package failed for {stem} (rc={ver.returncode}):\nSTDOUT:\n{ver.stdout}\nSTDERR:\n{ver.stderr}"
        )
    ver_json = json.loads(ver.stdout)
    assert ver_json.get("sha256") == sha, f"verify sha256 mismatch for {stem}"
    assert ver_json.get("chunk_count") == cook_json.get("chunk_count"), f"verify chunk_count mismatch for {stem}"

    # 3. export-package -> validate GLB + WAV headers
    exp = subprocess.run(
        [str(assetc), "export-package", str(pkg_path), "--out-dir", str(export_dir)],
        capture_output=True,
        text=True,
        check=False,
    )
    if exp.returncode != 0:
        raise SystemExit(
            f"export-package failed for {stem} (rc={exp.returncode}):\nSTDOUT:\n{exp.stdout}\nSTDERR:\n{exp.stderr}"
        )
    glbs = sorted(export_dir.glob("*.glb"))
    wavs = sorted(export_dir.glob("*.wav"))
    assert len(glbs) >= 1, f"expected >= 1 exported GLB for {stem}"
    assert len(wavs) >= 2, f"expected >= 2 exported WAV cues for {stem}, got {len(wavs)}"
    if stem == "research_facility":
        assert len(glbs) == 18, f"expected 18 exported GLBs (3 floors + 2 ramps + 7 boxes + 6 covers) for {stem}, got {len(glbs)}"
        assert len(wavs) == 3, f"expected 3 exported WAV cues for {stem}, got {len(wavs)}"
    for g in glbs:
        hdr = g.read_bytes()[:8]
        assert hdr[:4] == b"glTF", f"invalid GLB magic in {g.name}"
    for w in wavs:
        hdr = w.read_bytes()[:12]
        assert hdr[:4] == b"RIFF" and hdr[8:12] == b"WAVE", f"invalid WAV header in {w.name}"

    # 4. Optional live GPU boot in isolated LOCALAPPDATA when OMEGA_RUN_GPU_SMOKE_TEST=ON
    if boot_flag:
        if openomega is None or not openomega.is_file():
            raise SystemExit(f"OMEGA_BOOT_OPENOMEGA enabled but openomega executable missing: {openomega}")
        iso_appdata = work_root / f"{stem}_localappdata"
        iso_appdata.mkdir(parents=True, exist_ok=True)
        child_env = dict(os.environ)
        child_env["LOCALAPPDATA"] = str(iso_appdata)
        child_env["XDG_DATA_HOME"] = str(iso_appdata)
        child_env["SDL_AUDIO_DRIVER"] = "dummy"
        child_env["OPENOMEGA_DISABLE_STARTUP_DIALOG"] = "1"
        child_env["OPENOMEGA_HEADLESS"] = "1"
        boot = subprocess.run(
            [
                str(openomega),
                "--developer-diagnostics",
                "--3d-sandbox",
                f"--cooked-package={pkg_path}",
                "--start-diagnostic-play",
                "--frames=2",
            ],
            env=child_env,
            cwd=str(openomega.parent),
            capture_output=True,
            text=True,
            timeout=20,
            check=False,
        )
        if boot.returncode != 0:
            raise SystemExit(
                f"openomega cooked-sandbox boot failed for {stem} (rc={boot.returncode}):\nSTDOUT:\n{boot.stdout}\nSTDERR:\n{boot.stderr}"
            )

print(
    f"omega_sdk6_cook_and_boot_contract: PASS (scenes={len(scene_paths)}, gpu_boot={boot_flag})"
)
]=])

set(_openomega_arg "")
if(OMEGA_BOOT_OPENOMEGA AND DEFINED OPENOMEGA_EXECUTABLE)
    set(_openomega_arg "${OPENOMEGA_EXECUTABLE}")
endif()

execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${_verify_script}"
        "${OMEGA_ASSETC_EXECUTABLE}"
        "${OMEGA_TEST_WORK_ROOT}"
        "${OMEGA_BOOT_OPENOMEGA}"
        "${_openomega_arg}"
        "${OMEGA_TRAINING_SCENE}"
        "${OMEGA_DOCKYARD_SCENE}"
        "${OMEGA_FACILITY_SCENE}"
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err
)

if(NOT _rc EQUAL 0)
    message(FATAL_ERROR
        "omega_sdk6_cook_and_boot_contract failed (exit ${_rc}):\nSTDOUT:\n${_out}\nSTDERR:\n${_err}")
endif()

message(STATUS "${_out}")
