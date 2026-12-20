"""Synthetic unit and subprocess smoke tests for tools/launch_openomega_smoke.py."""

from __future__ import annotations

import contextlib
import io
import json
import os
import stat
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest import mock
from types import SimpleNamespace

TOOLS_DIR = Path(__file__).resolve().parents[1]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import launch_openomega_smoke as smoke  # noqa: E402


# Log fields and values were supplied by the integration owner from the native
# MINSK capture. These stubs contain no game data and do not assert retail parity.
NATIVE_LEVEL_LOG = (
    "OpenOmega level: code=MINSK terrain_cells=299 spatial_meshes=299 "
    "view=developer-3d-sandbox\n"
    "OpenOmega native shell: rendered_frames=48 planned_simulation_steps=9 "
    "executed_simulation_steps=9 input_frames=48 audio_callbacks=17 "
    "audio_frames_provided=8160\n"
)
NATIVE_FIXED_LEVEL_LOG = NATIVE_LEVEL_LOG.replace("simulation_steps=9", "simulation_steps=48")
NATIVE_READY_LOG = (
    "[1] +123ns INFO sandbox_3d: project-authored 3D sandbox ready: "
    "env_meshes=361 cells=226/226 collision_tris=90329 bvh_nodes=32767 "
    "npcs=24 active_pop_npcs=24 pop_patrol_waypoints=113 triggers=1 "
    "textured=yes textures=361 vum_vertex_lit=yes hud=yes source=loaded-level\n"
)
NATIVE_VISUAL_LOG = (
    "[2] +456ns INFO sandbox_3d: loaded live level sandbox assets: textures=124 "
    "primary_texture=256x256 audio_clips=8 provisional_vum_meshes=5191 "
    "(135/135 cells, empty=31, unsupported=0, malformed=0, limit_skipped=0, rejected=0) "
    "vum_render_batches=124 vum_matched_textures=124 vum_matched_meshes=5191 "
    "vum_vertex_lit=yes provisional_pop_npcs=28 provisional_pop_nav_nodes=561\n"
)
NATIVE_AUDIO_LOG = (
    "[4] +890ns INFO sandbox_3d: level audio coverage: examined=32 eligible=3 "
    "bound=2 truncated=yes read_failed=no\n"
)
NATIVE_MATERIAL_LOG = (
    "[5] +901ns INFO sandbox_3d: level material coverage: requested=550 "
    "resident=464 meshes=12300 fallback=111\n"
)
NATIVE_MIP_LOG = (
    "[7] +321ns INFO sandbox_3d: level mip coverage: textures=2 "
    "levels=5 bytes=352 omitted=1\n"
)
NATIVE_CELL_LOG = (
    "[3] +789ns INFO sandbox_3d: level cell coverage: renderer=visual drawn=226 shared=226\n"
)


def make_synthetic_bmp(
    width: int,
    height: int,
    pixels_rgba: bytes,
    *,
    bpp: int = 24,
    top_down: bool = False,
) -> bytes:
    """Construct a valid uncompressed 24-bit BGR or 32-bit BGRA BMP."""
    assert len(pixels_rgba) == width * height * 4
    bytes_per_pixel = bpp // 8
    row_stride = ((width * bytes_per_pixel + 3) // 4) * 4
    pixel_data = bytearray(row_stride * height)

    for src_y in range(height):
        dst_y = src_y if top_down else (height - 1 - src_y)
        dst_row = dst_y * row_stride
        for x in range(width):
            p = (src_y * width + x) * 4
            r, g, b, a = pixels_rgba[p : p + 4]
            o = dst_row + x * bytes_per_pixel
            pixel_data[o] = b
            pixel_data[o + 1] = g
            pixel_data[o + 2] = r
            if bytes_per_pixel == 4:
                pixel_data[o + 3] = a

    file_size = 54 + len(pixel_data)
    header = struct.pack("<2sIHHI", b"BM", file_size, 0, 0, 54)
    dib_height = -height if top_down else height
    dib = struct.pack(
        "<IIIHHIIIIII",
        40,
        width,
        dib_height & 0xFFFFFFFF if dib_height >= 0 else dib_height,
        1,
        bpp,
        0,
        len(pixel_data),
        2835,
        2835,
        0,
        0,
    ) if dib_height >= 0 else struct.pack(
        "<IiiHHIIIIII",
        40,
        width,
        dib_height,
        1,
        bpp,
        0,
        len(pixel_data),
        2835,
        2835,
        0,
        0,
    )
    return header + dib + bytes(pixel_data)


def verify_png_bytes(png: bytes, expected_w: int, expected_h: int) -> bytes:
    """Validate PNG signature, IHDR/IDAT/IEND CRCs, and return raw scanlines."""
    assert png.startswith(b"\x89PNG\r\n\x1a\n")
    pos = 8
    idat_parts: list[bytes] = []
    saw_ihdr = False
    saw_iend = False
    while pos < len(png):
        length = struct.unpack_from(">I", png, pos)[0]
        ctype = png[pos + 4 : pos + 8]
        data = png[pos + 8 : pos + 8 + length]
        stored_crc = struct.unpack_from(">I", png, pos + 8 + length)[0]
        calc_crc = zlib.crc32(data, zlib.crc32(ctype)) & 0xFFFFFFFF
        assert stored_crc == calc_crc, f"CRC mismatch on chunk {ctype!r}"
        pos += 12 + length
        if ctype == b"IHDR":
            w, h, depth, col = struct.unpack_from(">IIBB", data, 0)
            assert (w, h, depth, col) == (expected_w, expected_h, 8, 6)
            saw_ihdr = True
        elif ctype == b"IDAT":
            idat_parts.append(data)
        elif ctype == b"IEND":
            saw_iend = True
    assert saw_ihdr and saw_iend and pos == len(png)
    return zlib.decompress(b"".join(idat_parts))


class LaunchOpenOmegaSmokeTests(unittest.TestCase):
    def test_bmp_to_png_round_trip_24bit_and_32bit(self) -> None:
        w, h = 5, 4  # Odd width exercises BMP 4-byte row padding.
        rgba = bytearray()
        for y in range(h):
            for x in range(w):
                rgba.extend(((x * 50) & 0xFF, (y * 60) & 0xFF, 128, 255))

        for bpp, top_down in ((24, False), (32, True)):
            bmp = make_synthetic_bmp(w, h, bytes(rgba), bpp=bpp, top_down=top_down)
            dec_w, dec_h, dec_rgba = smoke.parse_bmp_to_rgba8(bmp)
            self.assertEqual((dec_w, dec_h), (w, h))
            self.assertEqual(dec_rgba, bytes(rgba))

            png = smoke.encode_rgba8_to_png(dec_w, dec_h, dec_rgba)
            scanlines = verify_png_bytes(png, w, h)
            # Strip 1-byte filter prefix per row and verify pixel-exact equality.
            reconstructed = bytearray()
            stride = 1 + w * 4
            for y in range(h):
                self.assertEqual(scanlines[y * stride], 0)
                reconstructed.extend(scanlines[y * stride + 1 : (y + 1) * stride])
            self.assertEqual(bytes(reconstructed), bytes(rgba))

    def test_blank_frame_rejected_and_varied_frame_passes(self) -> None:
        w, h = 16, 16
        blank = bytes([20, 20, 20, 255] * (w * h))
        blank_metrics = smoke.compute_frame_metrics(w, h, blank)
        self.assertFalse(blank_metrics.non_uniform_ok)
        self.assertEqual(blank_metrics.distinct_colors, 1)
        self.assertEqual(blank_metrics.luma_stddev, 0.0)

        varied = bytearray()
        for y in range(h):
            for x in range(w):
                if (x + y) % 2 == 0:
                    varied.extend((10, 20, 30, 255))
                else:
                    varied.extend((240, 200, 180, 255))
        varied_metrics = smoke.compute_frame_metrics(w, h, bytes(varied))
        self.assertTrue(varied_metrics.non_uniform_ok)
        self.assertEqual(varied_metrics.distinct_colors, 2)
        self.assertGreater(varied_metrics.luma_stddev, 50.0)

    def test_symlink_and_reparse_point_rejected_in_out_dir_chain(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "real_out"
            target.mkdir()
            child = target / "nested"

            real_lstat = os.lstat

            def fake_lstat_reparse(p: os.PathLike[str] | str):
                res = real_lstat(p)
                if Path(p) == target:
                    fake = mock.MagicMock()
                    fake.st_mode = res.st_mode
                    fake.st_file_attributes = smoke.FILE_ATTRIBUTE_REPARSE_POINT
                    return fake
                return res

            with mock.patch("os.lstat", side_effect=fake_lstat_reparse):
                with self.assertRaises(smoke.SmokeHarnessError):
                    smoke.ensure_no_symlink_in_chain(child, require_exists=False)

            def fake_lstat_symlink(p: os.PathLike[str] | str):
                res = real_lstat(p)
                if Path(p) == target:
                    fake = mock.MagicMock()
                    fake.st_mode = stat.S_IFLNK | 0o777
                    fake.st_file_attributes = 0
                    return fake
                return res

            with mock.patch("os.lstat", side_effect=fake_lstat_symlink):
                with self.assertRaises(smoke.SmokeHarnessError):
                    smoke.ensure_no_symlink_in_chain(child, require_exists=False)

    def test_end_to_end_stub_subprocess_smoke_pass_and_blank_fail(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            out_dir = tmp_path / "out_pngs"
            stub_py = tmp_path / "stub_openomega.py"
            stub_py.write_text(
                """
import os, struct, sys
from pathlib import Path

mode_blank = os.environ.get("STUB_BLANK_FRAME") == "1"
assert os.environ.get("SDL_AUDIO_DRIVER") == "dummy"
assert any(a.startswith("--screenshot-frame=") for a in sys.argv[1:])
assert any(a.startswith("--frames=") for a in sys.argv[1:])

root = Path(os.environ["LOCALAPPDATA"]) / "OpenOmega" / "screenshots"
root.mkdir(parents=True, exist_ok=True)

w, h = 16, 8
stride = ((w * 3 + 3) // 4) * 4
pixels = bytearray(stride * h)
for y in range(h):
    for x in range(w):
        o = y * stride + x * 3
        if mode_blank:
            pixels[o : o + 3] = b"\\x10\\x10\\x10"
        else:
            pixels[o : o + 3] = bytes([(x * 16) & 0xFF, (y * 30) & 0xFF, 200])

header = struct.pack("<2sIHHI", b"BM", 54 + len(pixels), 0, 0, 54)
dib = struct.pack("<IIIHHIIIIII", 40, w, h, 1, 24, 0, len(pixels), 2835, 2835, 0, 0)
(root / "screenshot-0001.bmp").write_bytes(header + dib + bytes(pixels))
""",
                encoding="utf-8",
            )

            if os.name == "nt":
                wrapper = tmp_path / "stub_openomega.cmd"
                wrapper.write_text(
                    f'@echo off\r\n"{sys.executable}" -B "{stub_py}" %*\r\n',
                    encoding="utf-8",
                )
            else:
                wrapper = tmp_path / "stub_openomega.sh"
                wrapper.write_text(
                    f'#!/bin/sh\nexec "{sys.executable}" -B "{stub_py}" "$@"\n',
                    encoding="utf-8",
                )
                wrapper.chmod(0o755)

            # 1. Varied screenshot -> exit 0, PNG created and valid, JSON ok=True.
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                rc = smoke.main(
                    [
                        "--exe",
                        str(wrapper),
                        "--out-dir",
                        str(out_dir),
                        "--mode",
                        "sandbox",
                        "--frames",
                        "4",
                        "--screenshot-frame",
                        "3",
                    ]
                )
            self.assertEqual(rc, 0, buf.getvalue())
            summary = json.loads(buf.getvalue())
            self.assertTrue(summary["ok"])
            self.assertEqual(len(summary["modes"]), 1)
            mode_res = summary["modes"][0]
            self.assertTrue(mode_res["ok"])
            self.assertTrue(mode_res["non_uniform_ok"])
            self.assertEqual(mode_res["width"], 16)
            self.assertEqual(mode_res["height"], 8)
            png_file = out_dir / "sandbox.png"
            self.assertTrue(png_file.is_file())
            verify_png_bytes(png_file.read_bytes(), 16, 8)

            # 2. Blank screenshot -> exit 1, non_uniform_ok=False.
            blank_out = tmp_path / "out_blank"
            buf_blank = io.StringIO()
            with mock.patch.dict(os.environ, {"STUB_BLANK_FRAME": "1"}):
                with contextlib.redirect_stdout(buf_blank):
                    rc_blank = smoke.main(
                        [
                            "--exe",
                            str(wrapper),
                            "--out-dir",
                            str(blank_out),
                            "--mode",
                            "menu",
                        ]
                    )
            self.assertEqual(rc_blank, 1)
            blank_summary = json.loads(buf_blank.getvalue())
            self.assertFalse(blank_summary["ok"])
            self.assertFalse(blank_summary["modes"][0]["non_uniform_ok"])

    def test_bitfields_bmp_rejected_and_lowercase_posix_screenshots_found(self) -> None:
        self.assertIn(
            "--developer-diagnostics",
            smoke.build_mode_args("menu", frames=4, screenshot_frame=3),
        )
        w, h = 4, 4
        rgba = bytes([10, 20, 30, 255] * (w * h))
        bmp = bytearray(make_synthetic_bmp(w, h, rgba, bpp=32, top_down=True))
        # Set DIB compression field (offset 30) to BI_BITFIELDS (3).
        struct.pack_into("<I", bmp, 30, 3)
        with self.assertRaises(smoke.SmokeHarnessError):
            smoke.parse_bmp_to_rgba8(bytes(bmp))

        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            lower_dir = tmp_path / "openomega" / "screenshots"
            lower_dir.mkdir(parents=True)
            valid_bmp = lower_dir / "screenshot-0001.bmp"
            valid_bmp.write_bytes(make_synthetic_bmp(w, h, rgba, bpp=24))
            found = smoke._find_captured_bmp(tmp_path)
            self.assertEqual(found.resolve(), valid_bmp.resolve())


class NativeLevelSmokeTests(unittest.TestCase):
    def _invoke(self, argv: list[str]) -> tuple[int, str]:
        output = io.StringIO()
        with contextlib.redirect_stdout(output), contextlib.redirect_stderr(io.StringIO()):
            try:
                rc = smoke.main(argv)
            except SystemExit as exc:
                rc = int(exc.code)
        return rc, output.getvalue()

    def _runner(self, calls: list[dict], *, stdout: str = NATIVE_LEVEL_LOG,
                stderr: str = NATIVE_READY_LOG, hud_only: bool = False):
        def run(argv, **kwargs):
            env = kwargs["env"]
            calls.append({"argv": list(map(str, argv)), "env": dict(env)})
            w, h = 32, 32
            rgba = bytearray()
            for y in range(h):
                for x in range(w):
                    if hud_only and y >= 2:
                        rgba.extend((10, 15, 26, 255))
                    else:
                        rgba.extend((x * 7, y * 7, 180, 255))
            root = Path(env["LOCALAPPDATA"]) / "OpenOmega" / "screenshots"
            root.mkdir(parents=True)
            (root / "screenshot-0001.bmp").write_bytes(
                make_synthetic_bmp(w, h, bytes(rgba)))
            level = next(arg.split("=", 1)[1] for arg in map(str, argv)
                         if arg.startswith("--level="))
            # Repeated-level test uses the same log schema for each requested code.
            actual_stdout = stdout.replace("MINSK", level) if stdout == NATIVE_LEVEL_LOG else stdout
            return SimpleNamespace(returncode=0, stdout=actual_stdout.encode(), stderr=stderr.encode())
        return run

    def test_native_level_args_accept_file_directory_and_normalize_code(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            iso = root / "owned input.iso"
            iso.write_bytes(b"synthetic path fixture")
            for data in (root, iso):
                with self.subTest(data=data.name):
                    args = smoke.build_mode_args("native-level", frames=48,
                        screenshot_frame=40, data_root=data, level="minsk")
                    self.assertEqual(args, ["--developer-diagnostics", "--3d-sandbox",
                        "--start-diagnostic-play", f"--data-root={data}", "--level=MINSK",
                        "--frames=48", "--screenshot-frame=40"])
            boundary = smoke.build_mode_args("native-level", frames=48,
                screenshot_frame=40, data_root=root, level="A" * 16)
            self.assertIn("--level=" + "A" * 16, boundary)

    def test_native_level_cli_repeated_levels_are_isolated_and_named(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            out = root / "captures"
            calls = []
            inherited = {"HOME": str(root / "real-home"),
                         "XDG_CONFIG_HOME": str(root / "real-settings")}
            with mock.patch.dict(os.environ, inherited), mock.patch.object(
                    smoke.subprocess, "run", side_effect=self._runner(calls)):
                rc, output = self._invoke(["--exe", str(exe), "--out-dir", str(out),
                    "--mode", "native-level", "--data-root", str(root),
                    "--level", "minsk", "--level", "TRAINING", "--frames", "48",
                    "--screenshot-frame", "40"])
            self.assertEqual(rc, 0, output)
            summary = json.loads(output)
            self.assertTrue(summary["ok"])
            self.assertEqual([r["level"] for r in summary["modes"]], ["MINSK", "TRAINING"])
            self.assertEqual(len(calls), 2)
            self.assertNotEqual(calls[0]["env"]["LOCALAPPDATA"], calls[1]["env"]["LOCALAPPDATA"])
            for call, level in zip(calls, ("MINSK", "TRAINING")):
                self.assertIn(f"--level={level}", call["argv"])
                self.assertEqual(call["env"]["SDL_AUDIO_DRIVER"], "dummy")
                self.assertEqual(call["env"]["XDG_DATA_HOME"], call["env"]["LOCALAPPDATA"])
                for key in (*inherited, "APPDATA"):
                    self.assertEqual(call["env"][key], call["env"]["LOCALAPPDATA"])
                self.assertFalse(Path(call["env"]["LOCALAPPDATA"]).exists())
                capture = out / f"native-level-{level}.png"
                self.assertTrue(capture.is_file())
                verify_png_bytes(capture.read_bytes(), 32, 32)
            self.assertNotIn(str(root), output)

    def test_fixed_capture_is_opt_in_and_reports_validated_timing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            for fixed, stdout in ((False, NATIVE_LEVEL_LOG), (False, NATIVE_FIXED_LEVEL_LOG),
                    (True, NATIVE_FIXED_LEVEL_LOG)):
                calls = []
                out = root / f"out-{fixed}-{len(stdout)}"
                with mock.patch.object(smoke.subprocess, "run", side_effect=self._runner(
                        calls, stdout=stdout)):
                    rc, output = self._invoke(["--exe", str(exe), "--out-dir", str(out),
                        "--mode", "native-level", "--data-root", str(root), "--level", "MINSK",
                        "--frames", "48", "--screenshot-frame", "40"] +
                        (["--fixed-capture-step"] if fixed else []))
                self.assertEqual(rc, 0, output)
                self.assertEqual(calls[0]["argv"].count("--fixed-capture-step"), int(fixed))
                result = json.loads(output)["modes"][0]
                if fixed:
                    self.assertEqual(result["scene"]["timing"], {
                        "fixed_capture_step": True, "rendered_frames": 48,
                        "planned_simulation_steps": 48, "executed_simulation_steps": 48,
                        "input_frames": 48, "audio_callbacks": 17, "audio_frames_provided": 8160})
                    self.assertIs(type(result["scene"]["timing"]["fixed_capture_step"]), bool)
                else:
                    self.assertNotIn("timing", result["scene"])
                self.assertTrue((out / "native-level-MINSK.png").is_file())
                self.assertNotIn(str(root), output)
                self.assertNotIn("OpenOmega native shell:", output)
        short = NATIVE_FIXED_LEVEL_LOG.replace("=48", "=4")
        scene = smoke._validate_native_launch(short.encode(), NATIVE_READY_LOG.encode(),
            "MINSK", 4, fixed_capture_step=True)
        self.assertEqual(scene["timing"]["executed_simulation_steps"], 4)

    def test_fixed_capture_distinguishes_device_header_from_frame_counters(self) -> None:
        header = ("OpenOmega native shell: GPU driver=direct3d12 audio_driver=dummy "
                  "audio_format=f32/48000Hz/2ch\n")
        stdout = header + NATIVE_FIXED_LEVEL_LOG
        scene = smoke._validate_native_launch(stdout.encode(), NATIVE_READY_LOG.encode(),
            "MINSK", 48, fixed_capture_step=True)
        self.assertEqual(scene["timing"]["executed_simulation_steps"], 48)
        self.assertNotIn("direct3d12", json.dumps(scene))
        with self.assertRaises(smoke.SmokeHarnessError):
            smoke._validate_native_launch((stdout + NATIVE_FIXED_LEVEL_LOG.splitlines()[1]).encode(),
                NATIVE_READY_LOG.encode(), "MINSK", 48, fixed_capture_step=True)

    def test_fixed_capture_rejects_missing_duplicate_and_wrong_timing_before_publication(self) -> None:
        fields = ("rendered_frames", "planned_simulation_steps", "executed_simulation_steps",
            "input_frames", "audio_callbacks", "audio_frames_provided")
        cases = [NATIVE_LEVEL_LOG, NATIVE_FIXED_LEVEL_LOG.splitlines()[0] + "\n",
            NATIVE_FIXED_LEVEL_LOG + NATIVE_FIXED_LEVEL_LOG.splitlines()[1] + "\n",
            NATIVE_FIXED_LEVEL_LOG.rstrip() + " private=host-path\n"]
        for field in fields:
            value = "48" if field in fields[:4] else ("17" if field == "audio_callbacks" else "8160")
            token = f"{field}={value}"
            cases.extend(NATIVE_FIXED_LEVEL_LOG.replace(token, replacement) for replacement in (
                "", f"{field}=-1", f"{field}=99999999999", f"{token} {token}"))
            if field in fields[:4]:
                cases.append(NATIVE_FIXED_LEVEL_LOG.replace(token, f"{field}=47"))
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            for index, stdout in enumerate(cases):
                out = root / str(index)
                with self.subTest(index=index), mock.patch.object(smoke.subprocess, "run",
                        side_effect=self._runner([], stdout=stdout.replace("host-path", str(root)))):
                    result = smoke.run_mode_smoke(exe, "native-level", out, data_root=root,
                        level="MINSK", frames=48, screenshot_frame=40, fixed_capture_step=True)
                    self.assertFalse(result.ok)
                    self.assertNotIn("scene", smoke.asdict(result))
                    self.assertFalse(list(out.glob("*.png")))
                    report = json.dumps(smoke.asdict(result))
                    self.assertNotIn(str(root), report)
                    self.assertNotIn("OpenOmega native shell:", report)

    def test_fixed_capture_disallows_other_and_mixed_modes_before_launch(self) -> None:
        selections = ([], ["--mode", "menu"], ["--mode", "sandbox"],
            ["--mode", "cooked-sandbox"], ["--mode", "native-level", "--mode", "menu"],
            ["--mode", "sandbox", "--mode", "native-level"])
        with mock.patch.object(smoke.subprocess, "run") as run:
            for modes in selections:
                with self.subTest(modes=modes):
                    rc, _ = self._invoke(["--exe", "unused.exe", "--out-dir", "unused",
                        "--fixed-capture-step", *modes])
                    self.assertNotEqual(rc, 0)
            run.assert_not_called()
        for mode in ("menu", "sandbox", "cooked-sandbox"):
            with self.subTest(mode=mode), self.assertRaises(smoke.SmokeHarnessError):
                smoke.build_mode_args(mode, frames=48, screenshot_frame=40, fixed_capture_step=True)

    def test_fixed_capture_failed_image_omits_timing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            with mock.patch.object(smoke.subprocess, "run", side_effect=self._runner(
                    [], stdout=NATIVE_FIXED_LEVEL_LOG, hud_only=True)):
                result = smoke.run_mode_smoke(exe, "native-level", root / "out", data_root=root,
                    level="MINSK", frames=48, screenshot_frame=40, fixed_capture_step=True)
            self.assertFalse(result.ok)
            self.assertNotIn("scene", smoke.asdict(result))

    def test_native_level_partial_draw_counts_are_accepted(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            calls = []
            with mock.patch.object(smoke.subprocess, "run", side_effect=self._runner(
                    calls, stderr=NATIVE_READY_LOG.replace("cells=226/226", "cells=104/119"))):
                result = smoke.run_mode_smoke(exe, "native-level", root / "out",
                    frames=48, screenshot_frame=40, data_root=root, level="MINSK")
            self.assertTrue(result.ok, result.errors)
            self.assertEqual(len(calls), 1)
            self.assertEqual(result.scene, {
                "terrain_cells": 299, "spatial_meshes": 299,
                "environment_meshes": 361, "legacy_cell_numerator": 104,
                "spatial_cells": 119, "collision_triangles": 90329,
                "textures": 361, "active_npcs": 24, "patrol_waypoints": 113,
                "triggers": 1, "vertex_lit": True,
            })
            self.assertGreater(result.world_distinct_colors, 2)
            self.assertLessEqual(result.world_distinct_colors, 256)
            self.assertGreater(result.world_luma_stddev, 1.0)

    def test_native_visual_evidence_is_optional_numeric_and_separate(self) -> None:
        scene = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
            (NATIVE_READY_LOG + NATIVE_VISUAL_LOG).encode(), "MINSK", 48)
        self.assertEqual(scene["legacy_cell_numerator"], 226)
        for unmeasured in ("displayed_cells", "partial_spatial_coverage", "shared_cells"):
            self.assertNotIn(unmeasured, scene)
        self.assertEqual(scene["visual"], {
            "textures": 124, "audio_clips": 8, "meshes": 5191,
            "decoded_cells": 135, "total_cells": 135, "empty_cells": 31,
            "unsupported_cells": 0, "malformed_cells": 0,
            "limit_skipped_cells": 0, "rejected_cells": 0,
            "render_batches": 124, "matched_textures": 124, "matched_meshes": 5191,
            "vertex_lit": True, "npc_candidates": 28, "nav_nodes": 561,
        })
        self.assertTrue(all(type(value) in (int, bool) for value in scene["visual"].values()))
        absent = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
            NATIVE_READY_LOG.encode(), "MINSK", 48)
        self.assertNotIn("visual", absent)

    def test_native_coverage_distinguishes_drawn_and_shared_cells(self) -> None:
        ready = NATIVE_READY_LOG.replace("cells=226/226", "cells=200/226")
        coverage = "[3] +789ns INFO sandbox_3d: level cell coverage: renderer=visual drawn=240 shared=200\n"
        scene = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
            (ready + coverage).encode(), "MINSK", 48)
        self.assertEqual(scene["renderer"], "visual")
        self.assertEqual(scene["displayed_cells"], 240)
        self.assertEqual(scene["shared_cells"], 200)
        self.assertEqual(scene["spatial_cells"], 226)
        self.assertTrue(scene["partial_spatial_coverage"])
        older = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(), ready.encode(), "MINSK", 48)
        self.assertEqual(older["legacy_cell_numerator"], 200)
        self.assertNotIn("legacy_cell_numerator", scene)
        self.assertNotIn("displayed_cells", older)
        self.assertNotIn("partial_spatial_coverage", older)
        self.assertNotIn("shared_cells", older)
        self.assertNotIn("renderer", older)
        spatial = coverage.replace("renderer=visual drawn=240", "renderer=spatial drawn=200")
        fallback = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
            (ready + spatial).encode(), "MINSK", 48)
        self.assertEqual((fallback["renderer"], fallback["displayed_cells"], fallback["shared_cells"]),
            ("spatial", 200, 200))
        full = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
            (NATIVE_READY_LOG + coverage.replace("shared=200", "shared=226")).encode(), "MINSK", 48)
        self.assertFalse(full["partial_spatial_coverage"])
        self.assertEqual(full["displayed_cells"], 240)
        boundary = coverage.replace("drawn=240", "drawn=273")
        union_at_terrain = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
            (ready + boundary).encode(), "MINSK", 48)
        self.assertEqual(union_at_terrain["displayed_cells"] + union_at_terrain["spatial_cells"] -
            union_at_terrain["shared_cells"], union_at_terrain["terrain_cells"])

    def test_native_audio_evidence_is_optional_and_bounded(self) -> None:
        for examined, eligible, bound, truncated, failed in (
                (32, 3, 2, "yes", "no"), (0, 0, 0, "no", "yes"),
                (33, 2, 2, "no", "no"), (128, 128, 2, "yes", "no"),
                (32, 1, 1, "yes", "yes"), (128, 0, 0, "yes", "no"),
                (32, 32, 2, "no", "no"), (1, 1, 1, "yes", "yes")):
            line = (f"[4] +890ns INFO sandbox_3d: level audio coverage: examined={examined} "
                f"eligible={eligible} bound={bound} truncated={truncated} read_failed={failed}\n")
            scene = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
                (NATIVE_READY_LOG + line).encode(), "MINSK", 48)
            self.assertEqual(scene["audio"], {"examined": examined, "eligible": eligible,
                "bound": bound, "truncated": truncated == "yes", "read_failed": failed == "yes"})
            self.assertIs(type(scene["audio"]["truncated"]), bool)
            self.assertIs(type(scene["audio"]["read_failed"]), bool)
            self.assertNotIn("materials", scene)
        absent = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
            NATIVE_READY_LOG.encode(), "MINSK", 48)
        self.assertNotIn("audio", absent)
        self.assertNotIn("materials", absent)

    def test_native_audio_rejects_partial_duplicate_and_invalid_evidence(self) -> None:
        cases = [NATIVE_AUDIO_LOG * 2,
            NATIVE_AUDIO_LOG.replace("examined=32", "examined=129"),
            NATIVE_AUDIO_LOG.replace("examined=32 eligible=3", "examined=128 eligible=129"),
            NATIVE_AUDIO_LOG.replace("examined=32", "examined=2"),
            NATIVE_AUDIO_LOG.replace("bound=2", "bound=3"),
            NATIVE_AUDIO_LOG.replace("eligible=3", "eligible=1"),
            NATIVE_AUDIO_LOG.replace("eligible=3", "eligible=-1"),
            NATIVE_AUDIO_LOG.replace("examined=32", "examined=99999999999"),
            NATIVE_AUDIO_LOG.replace("truncated=yes", "truncated=true"),
            NATIVE_AUDIO_LOG.replace("read_failed=no", "read_failed=unknown"),
            NATIVE_AUDIO_LOG.replace(" read_failed=no", ""),
            NATIVE_AUDIO_LOG.replace("coverage:", "coverage"),
            NATIVE_AUDIO_LOG.rstrip() + " path=private\n"]
        for line in cases:
            with self.subTest(line=line), self.assertRaises(smoke.SmokeHarnessError):
                smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
                    (NATIVE_READY_LOG + line).encode(), "MINSK", 48)

    def test_native_material_evidence_matches_active_renderer_and_optional_meshes(self) -> None:
        ready = NATIVE_READY_LOG.replace("textures=361", "textures=464")
        for visual in ("", NATIVE_VISUAL_LOG.replace("meshes=5191", "meshes=12300")):
            scene = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
                (ready + NATIVE_CELL_LOG + visual + NATIVE_MATERIAL_LOG).encode(), "MINSK", 48)
            self.assertEqual(scene["materials"], {
                "requested": 550, "resident": 464, "meshes": 12300, "fallback": 111})
            self.assertNotIn("audio", scene)
        # Fully resident IDs can coexist with fallback meshes that have no ID.
        for fallback in (0, 12300):
            line = NATIVE_MATERIAL_LOG.replace("requested=550", "requested=464")
            line = line.replace("fallback=111", f"fallback={fallback}")
            scene = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
                (ready + NATIVE_CELL_LOG + line).encode(), "MINSK", 48)
            self.assertEqual(scene["materials"]["fallback"], fallback)

    def test_native_material_rejects_partial_duplicate_and_invalid_evidence(self) -> None:
        ready = NATIVE_READY_LOG.replace("textures=361", "textures=464")
        cases = [(NATIVE_CELL_LOG, NATIVE_MATERIAL_LOG * 2),
            ("", NATIVE_MATERIAL_LOG),
            (NATIVE_CELL_LOG.replace("renderer=visual", "renderer=spatial"), NATIVE_MATERIAL_LOG),
            (NATIVE_CELL_LOG + NATIVE_VISUAL_LOG, NATIVE_MATERIAL_LOG)]
        cases += [(NATIVE_CELL_LOG, NATIVE_MATERIAL_LOG.replace(old, new)) for old, new in (
            ("resident=464", "resident=463"), ("resident=464", "resident=0"),
            ("requested=550", "requested=463"), ("requested=550", "requested=12301"),
            ("meshes=12300", "meshes=0"), ("fallback=111", "fallback=12301"),
            ("fallback=111", "fallback=-1"), ("fallback=111", "fallback=99999999999"),
            (" fallback=111", ""), ("coverage:", "coverage"),
            ("fallback=111", "fallback=111 path=private"))]
        for coverage, line in cases:
            with self.subTest(line=line, coverage=coverage), self.assertRaises(smoke.SmokeHarnessError):
                smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
                    (ready + coverage + line).encode(), "MINSK", 48)

    def test_native_mip_evidence_is_optional_and_uses_lower_planes_only(self) -> None:
        evidence = (NATIVE_READY_LOG.replace("textures=361", "textures=464") +
            NATIVE_CELL_LOG + NATIVE_MATERIAL_LOG)
        absent = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
            evidence.encode(), "MINSK", 48)
        self.assertNotIn("mips", absent)
        for textures, levels, lower_bytes, omitted in (
                (2, 5, 352, 1), (0, 0, 0, 0), (0, 0, 0, 31 * 550),
                (464, 464, 4 * 464, 0), (464, 31 * 464, 4 * 31 * 464, 31 * (550 - 464)),
                (1, 1, (1 << 64) - 4, 0)):
            line = (f"[7] +321ns INFO sandbox_3d: level mip coverage: textures={textures} "
                f"levels={levels} bytes={lower_bytes} omitted={omitted}\n")
            with self.subTest(line=line):
                scene = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
                    (evidence + line).encode(), "MINSK", 48)
                self.assertEqual(scene["mips"], {"textures": textures, "levels": levels,
                    "bytes": lower_bytes, "omitted": omitted})
                self.assertTrue(all(type(value) is int for value in scene["mips"].values()))

    def test_native_mip_rejects_missing_material_or_visual_evidence(self) -> None:
        ready = NATIVE_READY_LOG.replace("textures=361", "textures=464")
        for evidence in (ready, ready + NATIVE_CELL_LOG,
                ready + NATIVE_CELL_LOG.replace("renderer=visual", "renderer=spatial")):
            with self.subTest(evidence=evidence), self.assertRaisesRegex(
                    smoke.SmokeHarnessError, "mip coverage counts inconsistent"):
                smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
                    (evidence + NATIVE_MIP_LOG).encode(), "MINSK", 48)

    def test_native_mip_rejects_partial_duplicate_and_invalid_counts(self) -> None:
        evidence = (NATIVE_READY_LOG.replace("textures=361", "textures=464") +
            NATIVE_CELL_LOG + NATIVE_MATERIAL_LOG)
        cases = [NATIVE_MIP_LOG * 2]
        cases += [NATIVE_MIP_LOG.replace(old, new) for old, new in (
            ("textures=2", "textures=465"), ("textures=2", "textures=0"),
            ("textures=2", "textures=-1"), ("textures=2", "textures=99999999999"),
            ("levels=5", "levels=1"), ("levels=5", "levels=63"),
            ("levels=5", "levels=-1"), ("levels=5", "levels=9999999999999"),
            ("bytes=352", "bytes=16"), ("bytes=352", "bytes=353"),
            ("bytes=352", "bytes=0"), ("bytes=352", "bytes=-4"),
            ("bytes=352", f"bytes={1 << 64}"),
            ("bytes=352", "bytes=999999999999999999999"),
            ("omitted=1", "omitted=-1"), ("omitted=1", "omitted=9999999999999"),
            ("omitted=1", f"omitted={31 * 550 - 4}"),
            (" omitted=1", ""), ("coverage:", "coverage"),
            ("omitted=1", "omitted=1 path=private"),
            ("textures=2 levels=5 bytes=352", "textures=0 levels=0 bytes=4"))]
        for line in cases:
            with self.subTest(line=line), self.assertRaisesRegex(
                    smoke.SmokeHarnessError, "native mip coverage"):
                smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
                    (evidence + line).encode(), "MINSK", 48)

    def test_native_audio_material_report_privacy_and_failed_capture_schema(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            evidence = (NATIVE_READY_LOG.replace("textures=361", "textures=464") +
                NATIVE_CELL_LOG + NATIVE_AUDIO_LOG + NATIVE_MATERIAL_LOG)
            cases = (("valid", evidence, False), ("hud", evidence, True),
                ("private", evidence.replace("fallback=111", f"fallback={root}"), False),
                ("audio-invalid", evidence.replace("bound=2", "bound=3"), False))
            for name, stderr, hud_only in cases:
                with self.subTest(name=name), mock.patch.object(smoke.subprocess, "run",
                        side_effect=self._runner([], stderr=stderr + f"private diagnostic {root}\n",
                            hud_only=hud_only)):
                    rc, output = self._invoke(["--exe", str(exe), "--out-dir", str(root / name),
                        "--mode", "native-level", "--data-root", str(root), "--level", "MINSK",
                        "--frames", "48", "--screenshot-frame", "40"])
                result = json.loads(output)["modes"][0]
                if name == "valid":
                    self.assertEqual(rc, 0, output)
                    self.assertEqual(result["scene"]["audio"]["bound"], 2)
                    self.assertEqual(result["scene"]["materials"]["resident"], 464)
                else:
                    self.assertNotEqual(rc, 0)
                    self.assertNotIn("scene", result)
                for private in (str(root), "+890ns", "+901ns", "private diagnostic",
                        "level audio coverage:", "level material coverage:"):
                    self.assertNotIn(private, output)

    def test_native_coverage_json_and_failure_do_not_publish_unverified_counts(self) -> None:
        coverage = "[3] +789ns INFO sandbox_3d: level cell coverage: renderer=visual drawn=240 shared=200\n"
        ready = NATIVE_READY_LOG.replace("cells=226/226", "cells=200/226")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            for valid in (True, False):
                out = root / str(valid)
                evidence = coverage if valid else coverage.replace("shared=200", "shared=201")
                with mock.patch.object(smoke.subprocess, "run", side_effect=self._runner(
                        [], stderr=ready + evidence)):
                    rc, output = self._invoke(["--exe", str(exe), "--out-dir", str(out),
                        "--mode", "native-level", "--data-root", str(root), "--level", "MINSK",
                        "--frames", "48", "--screenshot-frame", "40"])
                result = json.loads(output)["modes"][0]
                if valid:
                    self.assertEqual(rc, 0, output)
                    self.assertEqual(result["scene"]["renderer"], "visual")
                    self.assertEqual(result["scene"]["shared_cells"], 200)
                    self.assertEqual(result["scene"]["displayed_cells"], 240)
                    self.assertTrue((out / "native-level-MINSK.png").is_file())
                else:
                    self.assertNotEqual(rc, 0)
                    self.assertNotIn("scene", result)
                    self.assertFalse(list(out.glob("*.png")))
                self.assertNotIn(str(root), output)
                self.assertNotIn("+789ns", output)

    def test_native_coverage_allows_disjoint_nonempty_cell_sets(self) -> None:
        ready = NATIVE_READY_LOG.replace("cells=226/226", "cells=0/100")
        coverage = "[3] +789ns INFO sandbox_3d: level cell coverage: renderer=visual drawn=100 shared=0\n"
        scene = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
            (ready + coverage).encode(), "MINSK", 48)
        self.assertEqual(scene["displayed_cells"], 100)
        self.assertEqual(scene["shared_cells"], 0)
        self.assertTrue(scene["partial_spatial_coverage"])
        with self.assertRaises(smoke.SmokeHarnessError):
            smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(), ready.encode(), "MINSK", 48)

    def test_native_coverage_rejects_inconsistent_or_ambiguous_counts(self) -> None:
        line = "[3] +789ns INFO sandbox_3d: level cell coverage: renderer=visual drawn=240 shared=200\n"
        ready = NATIVE_READY_LOG.replace("cells=226/226", "cells=200/226")
        cases = [(ready, line * 2),
            (ready, line.replace("renderer=visual", "renderer=unknown")),
            (ready, line.replace("shared=200", "shared=199")),
            (ready, line.replace("drawn=240", "drawn=199")),
            (ready, line.replace("drawn=240", "drawn=0")),
            (ready, line.replace("drawn=240", "drawn=300")),
            (ready, line.replace("drawn=240", "drawn=280")),  # union 306 > terrain 299
            (ready, line.replace("renderer=visual", "renderer=spatial")),
            (ready, line.replace("drawn=240", "drawn=-1")),
            (ready, line.replace("drawn=240", "drawn=99999999999")),
            (ready, line.rstrip() + " extra=untrusted\n"),
            (ready.replace("cells=200/226", "cells=200/300"), line),
            (ready.replace("cells=200/226", "cells=200/199"), line)]
        for summary, coverage in cases:
            with self.subTest(coverage=coverage), self.assertRaises(smoke.SmokeHarnessError):
                smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
                    (summary + coverage).encode(), "MINSK", 48)

    def test_native_scene_json_contains_only_validated_numeric_evidence(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            calls = []
            with mock.patch.object(smoke.subprocess, "run", side_effect=self._runner(
                    calls, stderr=NATIVE_READY_LOG + NATIVE_VISUAL_LOG)):
                rc, output = self._invoke(["--exe", str(exe), "--out-dir", str(root / "out"),
                    "--mode", "native-level", "--data-root", str(root), "--level", "MINSK",
                    "--frames", "48", "--screenshot-frame", "40"])
            self.assertEqual(rc, 0, output)
            result = json.loads(output)["modes"][0]
            scene = result["scene"]
            self.assertEqual(scene["visual"]["decoded_cells"], 135)
            self.assertEqual(scene["spatial_meshes"], 299)
            self.assertGreater(result["world_distinct_colors"], 2)
            self.assertGreater(result["world_luma_stddev"], 1.0)
            self.assertTrue(all(type(v) in (int, bool) for k, v in scene.items() if k != "visual"))
            self.assertNotIn(str(root), output)
            self.assertNotIn("+456ns", output)
            self.assertNotIn("primary_texture", output)

    def test_native_scene_accepts_zero_optional_activity_counts(self) -> None:
        ready = NATIVE_READY_LOG.replace("active_pop_npcs=24", "active_pop_npcs=0")
        ready = ready.replace("pop_patrol_waypoints=113", "pop_patrol_waypoints=0")
        ready = ready.replace("triggers=1", "triggers=0").replace("vum_vertex_lit=yes", "vum_vertex_lit=no")
        scene = smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(), ready.encode(), "MINSK", 48)
        self.assertEqual((scene["active_npcs"], scene["patrol_waypoints"], scene["triggers"]), (0, 0, 0))
        self.assertFalse(scene["vertex_lit"])

    def test_native_visual_rejects_ambiguous_or_malformed_evidence(self) -> None:
        cases = [NATIVE_VISUAL_LOG * 2,
            NATIVE_VISUAL_LOG.replace("(135/135", "(136/135"),
            NATIVE_VISUAL_LOG.replace("empty=31", "empty=-1"),
            NATIVE_VISUAL_LOG.replace("unsupported=0", "unsupported=unknown"),
            NATIVE_VISUAL_LOG.replace("malformed=0", "malformed=99999999999"),
            NATIVE_VISUAL_LOG.replace("textures=124", "textures=private-path"),
            NATIVE_VISUAL_LOG.replace("nav_nodes=561", "nav_nodes=561 extra=untrusted")]
        for extra in cases:
            with self.subTest(extra=extra), self.assertRaises(smoke.SmokeHarnessError):
                smoke._validate_native_launch(NATIVE_LEVEL_LOG.encode(),
                    (NATIVE_READY_LOG + extra).encode(), "MINSK", 48)

    def test_native_level_preserves_existing_capture_and_rejects_duplicate_levels(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            out = root / "out"
            out.mkdir()
            saved = out / "native-level-MINSK.png"
            saved.write_bytes(b"previous capture")
            with mock.patch.object(smoke.subprocess, "run") as run:
                result = smoke.run_mode_smoke(exe, "native-level", out,
                    frames=48, screenshot_frame=40, data_root=root, level="MINSK")
            self.assertFalse(result.ok)
            self.assertEqual(saved.read_bytes(), b"previous capture")
            run.assert_not_called()
            with mock.patch.object(smoke.subprocess, "run") as run:
                rc, _ = self._invoke(["--exe", str(exe), "--out-dir", str(root / "new"),
                    "--mode", "native-level", "--data-root", str(root),
                    "--level", "MINSK", "--level", "MINSK"])
            self.assertNotEqual(rc, 0)
            run.assert_not_called()

    def test_legacy_cli_defaults_keep_original_result_schema(self) -> None:
        result = smoke.ModeSmokeResult("menu", True, 0, 32, 32, 20, 2.0,
                                       True, "menu.png", 100, [])
        with mock.patch.object(smoke, "run_mode_smoke", return_value=result) as run:
            rc, output = self._invoke(["--exe", "unused.exe", "--out-dir", "unused"])
        self.assertEqual(rc, 0)
        self.assertEqual([call.args[1] for call in run.call_args_list], ["menu", "sandbox"])
        self.assertTrue(all("level" not in value for value in json.loads(output)["modes"]))

    def test_native_level_rejects_unproven_source_and_hud_only_frame(self) -> None:
        cases = {
            "wrong-level": (NATIVE_LEVEL_LOG.replace("code=MINSK", "code=TOKYO"), NATIVE_READY_LOG, False),
            "missing-level": ("", NATIVE_READY_LOG, False),
            "duplicate-level": (NATIVE_LEVEL_LOG + NATIVE_LEVEL_LOG, NATIVE_READY_LOG, False),
            "mismatched-cells": (NATIVE_LEVEL_LOG.replace("spatial_meshes=299", "spatial_meshes=298"), NATIVE_READY_LOG, False),
            "short-run": (NATIVE_LEVEL_LOG.replace("rendered_frames=48", "rendered_frames=47"), NATIVE_READY_LOG, False),
            "fallback": (NATIVE_LEVEL_LOG, NATIVE_READY_LOG.replace("source=loaded-level", "source=synthetic-arena"), False),
            "missing-ready": (NATIVE_LEVEL_LOG, "", False),
            "zero-textures": (NATIVE_LEVEL_LOG, NATIVE_READY_LOG.replace("textures=361", "textures=0"), False),
            "zero-meshes": (NATIVE_LEVEL_LOG, NATIVE_READY_LOG.replace("env_meshes=361", "env_meshes=0"), False),
            "zero-cells": (NATIVE_LEVEL_LOG.replace("terrain_cells=299 spatial_meshes=299", "terrain_cells=0 spatial_meshes=0"), NATIVE_READY_LOG, False),
            "duplicate-visual": (NATIVE_LEVEL_LOG, NATIVE_READY_LOG + NATIVE_VISUAL_LOG * 2, False),
            "malformed-visual": (NATIVE_LEVEL_LOG, NATIVE_READY_LOG + NATIVE_VISUAL_LOG.replace("empty=31", "empty=bad"), False),
            "hud-only": (NATIVE_LEVEL_LOG, NATIVE_READY_LOG, True),
        }
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            for name, (stdout, stderr, hud_only) in cases.items():
                with self.subTest(name=name):
                    calls = []
                    out = root / name
                    with mock.patch.object(smoke.subprocess, "run", side_effect=self._runner(
                            calls, stdout=stdout, stderr=stderr, hud_only=hud_only)):
                        rc, output = self._invoke(["--exe", str(exe), "--out-dir", str(out),
                            "--mode", "native-level", "--data-root", str(root), "--level", "MINSK",
                            "--frames", "48", "--screenshot-frame", "40"])
                    self.assertEqual(len(calls), 1)
                    self.assertNotEqual(rc, 0)
                    summary = json.loads(output)
                    self.assertFalse(summary["ok"])
                    self.assertTrue(summary["modes"][0]["errors"])
                    self.assertNotIn("scene", summary["modes"][0])
                    self.assertNotIn("world_distinct_colors", summary["modes"][0])
                    self.assertNotIn(str(root), output)
                    self.assertNotIn("+123ns", output)
                    if name != "hud-only":
                        self.assertFalse(list(out.glob("*.png")))

    def test_native_level_invalid_inputs_do_not_spawn(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            base = ["--exe", str(exe), "--out-dir", str(root / "out"), "--mode", "native-level"]
            extra_cases = [[], ["--data-root", str(root)], ["--level", "MINSK"],
                ["--data-root", str(root / "missing"), "--level", "MINSK"],
                ["--data-root", str(root), "--level", "MINSK", "--cooked-package", str(exe)]]
            extra_cases += [["--data-root", str(root), "--level", code]
                           for code in ("", "../MINSK", "MINSK/../../escape", "A" * 17,
                                        "MINSK.png", "MINSK ", "ＭＩＮＳＫ", "A_B")]
            for extra in extra_cases:
                with self.subTest(extra=extra), mock.patch.object(smoke.subprocess, "run") as run:
                    rc, _ = self._invoke(base + extra)
                    self.assertNotEqual(rc, 0)
                    run.assert_not_called()
            self.assertFalse((root / "out" / "native-level-MINSK.png").exists())

    def test_native_level_symlink_data_root_does_not_spawn(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            data = root / "mounted"
            data.mkdir()
            real_lstat = os.lstat
            def fake_lstat(path):
                result = real_lstat(path)
                if Path(path) == data:
                    return SimpleNamespace(st_mode=stat.S_IFLNK | 0o777, st_file_attributes=0)
                return result
            with mock.patch("os.lstat", side_effect=fake_lstat), mock.patch.object(smoke.subprocess, "run") as run:
                rc, _ = self._invoke(["--exe", str(exe), "--out-dir", str(root / "out"),
                    "--mode", "native-level", "--data-root", str(data), "--level", "MINSK"])
            self.assertNotEqual(rc, 0)
            run.assert_not_called()

    def test_native_play_args_preset_ui_style_and_hires_env(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            out = root / "out"

            args = smoke.build_mode_args(
                "native-play",
                frames=6,
                screenshot_frame=5,
                data_root=root,
                level="italy",
                preset="enhanced-pc",
                ui_style="vanilla-disc",
            )
            self.assertIn("--developer-diagnostics", args)
            self.assertIn("--start-diagnostic-play", args)
            self.assertNotIn("--3d-sandbox", args)
            self.assertIn("--level=ITALY", args)
            self.assertIn("--set=graphics.preset=enhanced-pc", args)
            self.assertIn("--set=graphics.ui_style=vanilla-disc", args)

            with self.assertRaises(smoke.SmokeHarnessError):
                smoke.build_mode_args("native-play", frames=6, screenshot_frame=5,
                    data_root=root, level="ITALY", preset="ultra-fake")
            with self.assertRaises(smoke.SmokeHarnessError):
                smoke.build_mode_args("native-play", frames=6, screenshot_frame=5,
                    data_root=root, level="ITALY", ui_style="retro-fake")
            with self.assertRaises(smoke.SmokeHarnessError):
                smoke.build_mode_args("native-play", frames=6, screenshot_frame=5,
                    data_root=root, level="ITALY", fixed_capture_step=True)

            calls: list[dict[str, object]] = []
            stdout = "OpenOmega native shell: rendered_frames=6\n"
            with mock.patch.object(smoke.subprocess, "run",
                    side_effect=self._runner(calls, stdout=stdout, stderr="")):
                rc, output = self._invoke([
                    "--exe", str(exe), "--out-dir", str(out),
                    "--mode", "native-play", "--data-root", str(root),
                    "--level", "ITALY", "--frames", "6", "--screenshot-frame", "5",
                    "--preset", "enhanced-pc", "--ui-style", "custom-ipca", "--hires",
                ])
            self.assertEqual(rc, 0, output)
            self.assertEqual(len(calls), 1)
            cmd = calls[0]["argv"]
            env = calls[0]["env"]
            self.assertNotIn("--3d-sandbox", cmd)
            self.assertIn("--set=graphics.preset=enhanced-pc", cmd)
            self.assertIn("--set=graphics.ui_style=custom-ipca", cmd)
            self.assertEqual(env.get("OPENOMEGA_HIRES_SCREENSHOT"), "1")
            summary = json.loads(output)
            self.assertTrue(summary["ok"])
            self.assertEqual(summary["modes"][0]["mode"], "native-play")
            self.assertEqual(summary["modes"][0]["level"], "ITALY")
            self.assertEqual(summary["modes"][0]["png_name"], "native-play-ITALY.png")
            self.assertNotIn("diagnostic", summary["modes"][0])
            self.assertTrue((out / "native-play-ITALY.png").is_file())

    def test_explicit_agent_variant_overrides_inheritance_in_both_modes(self) -> None:
        for mode in ("native-level", "native-play"):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                exe = root / "openomega.exe"
                exe.write_bytes(b"not executed")
                calls: list[dict[str, object]] = []
                metadata = {"selected_agent_variant": [1, 11], "loaded_agent_variant": [1, 11]}
                stdout = NATIVE_LEVEL_LOG + smoke.DIAGNOSTIC_SUMMARY_PREFIX + json.dumps(metadata) + "\n"
                with mock.patch.dict(os.environ, {"OPENOMEGA_AGENT_VARIANT": "7:9"}), \
                        mock.patch.object(smoke.subprocess, "run",
                            side_effect=self._runner(calls, stdout=stdout)):
                    rc, output = self._invoke([
                        "--exe", str(exe), "--out-dir", str(root / "out"),
                        "--mode", mode, "--data-root", str(root), "--level", "MINSK",
                        "--frames", "48", "--screenshot-frame", "47", "--agent-variant", "1:11",
                    ])
                    self.assertEqual(os.environ["OPENOMEGA_AGENT_VARIANT"], "7:9")
                self.assertEqual(rc, 0, output)
                self.assertEqual(calls[0]["env"]["OPENOMEGA_AGENT_VARIANT"], "1:11")
                self.assertEqual(calls[0]["env"]["OPENOMEGA_DIAGNOSTIC_SUMMARY"], "1")
                self.assertEqual(json.loads(output)["modes"][0]["diagnostic"], metadata)
                self.assertTrue((root / "out" / f"{mode}-MINSK.png").is_file())

    def test_omitted_agent_variant_preserves_inheritance_without_requiring_metadata(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            calls: list[dict[str, object]] = []
            with mock.patch.dict(os.environ, {"OPENOMEGA_AGENT_VARIANT": "7:9"}), \
                    mock.patch.object(smoke.subprocess, "run", side_effect=self._runner(calls)):
                rc, output = self._invoke([
                    "--exe", str(exe), "--out-dir", str(root / "out"),
                    "--mode", "native-level", "--data-root", str(root), "--level", "MINSK",
                    "--frames", "48", "--screenshot-frame", "47",
                ])
                self.assertEqual(os.environ["OPENOMEGA_AGENT_VARIANT"], "7:9")
            self.assertEqual(rc, 0, output)
            self.assertEqual(calls[0]["env"]["OPENOMEGA_AGENT_VARIANT"], "7:9")
            self.assertNotIn("diagnostic", json.loads(output)["modes"][0])

    def test_agent_variant_requires_exact_selected_and_loaded_metadata_before_export(self) -> None:
        summaries = [None, "broken-json", {}, {"selected_agent_variant": [1, 2]},
            {"loaded_agent_variant": [1, 2]}]
        for key in ("selected_agent_variant", "loaded_agent_variant"):
            for invalid in (None, [1, 3], [True, 2], [1, 2.0], [1], [1, 2, 3], "1:2"):
                value = {"selected_agent_variant": [1, 2], "loaded_agent_variant": [1, 2]}
                value[key] = invalid
                summaries.append(value)
        for mode in ("native-level", "native-play"):
            for summary in summaries:
                with self.subTest(mode=mode, summary=summary), tempfile.TemporaryDirectory() as tmp:
                    root = Path(tmp)
                    exe = root / "openomega.exe"
                    exe.write_bytes(b"not executed")
                    stdout = NATIVE_LEVEL_LOG
                    if summary is not None:
                        encoded = summary if isinstance(summary, str) else json.dumps(summary)
                        stdout += smoke.DIAGNOSTIC_SUMMARY_PREFIX + encoded + "\n"
                    with mock.patch.object(smoke.subprocess, "run",
                            side_effect=self._runner([], stdout=stdout)):
                        rc, output = self._invoke([
                            "--exe", str(exe), "--out-dir", str(root / "out"),
                            "--mode", mode, "--data-root", str(root), "--level", "MINSK",
                            "--frames", "48", "--screenshot-frame", "47", "--agent-variant", "1:2",
                        ])
                    self.assertEqual(rc, 1, output)
                    result = json.loads(output)["modes"][0]
                    self.assertFalse(result["ok"])
                    self.assertEqual(len(result["errors"]), 1)
                    self.assertIsNone(result["png_name"])
                    self.assertFalse(any((root / "out").glob("*.png")))
                    self.assertNotIn("diagnostic", result)

    def test_invalid_agent_variant_and_mixed_modes_rejected_before_launch(self) -> None:
        with mock.patch.object(smoke.subprocess, "run") as runner:
            for spec in ("", "12:0", "0:12", "-1:2", "1,2", "01:2", " 1:2", "1:2 ",
                    "١:2", "1:２", "1:2:3", "1.0:2"):
                with self.subTest(spec=spec):
                    rc, _ = self._invoke(["--exe", "unused.exe", "--out-dir", "unused",
                        "--mode", "native-play", "--agent-variant", spec])
                    self.assertEqual(rc, 2)
            for modes in ([], ["menu"], ["sandbox"], ["native-level", "menu"],
                    ["native-level", "native-play"]):
                with self.subTest(modes=modes):
                    args = ["--exe", "unused.exe", "--out-dir", "unused", "--agent-variant", "0:11"]
                    for mode in modes:
                        args += ["--mode", mode]
                    self.assertEqual(self._invoke(args)[0], 2)
            runner.assert_not_called()

    def test_requested_diagnostic_summary_missing_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            calls: list[dict[str, object]] = []
            with mock.patch.object(smoke.subprocess, "run",
                    side_effect=self._runner(calls,
                        stdout="OpenOmega native shell: rendered_frames=6\n", stderr="")):
                rc, output = self._invoke([
                    "--exe", str(exe), "--out-dir", str(root / "out"),
                    "--mode", "native-play", "--data-root", str(root),
                    "--level", "ITALY", "--frames", "6", "--screenshot-frame", "5",
                    "--diagnostic-summary",
                ])
            self.assertEqual(rc, 1, output)
            summary = json.loads(output)
            self.assertFalse(summary["ok"])
            self.assertEqual(summary["modes"][0]["errors"],
                ["requested diagnostic summary missing"])
            self.assertFalse((root / "out/native-play-ITALY.png").exists())

    def test_inherited_diagnostic_summary_is_cleared_without_request(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")
            calls: list[dict[str, object]] = []
            with mock.patch.dict(os.environ,
                    {"OPENOMEGA_DIAGNOSTIC_SUMMARY": "1"}, clear=False), \
                    mock.patch.object(smoke.subprocess, "run",
                        side_effect=self._runner(calls,
                            stdout="OpenOmega native shell: rendered_frames=6\n", stderr="")):
                rc, output = self._invoke([
                    "--exe", str(exe), "--out-dir", str(root / "out"),
                    "--mode", "native-play", "--data-root", str(root),
                    "--level", "ITALY", "--frames", "6", "--screenshot-frame", "5",
                ])
                self.assertEqual(os.environ["OPENOMEGA_DIAGNOSTIC_SUMMARY"], "1")
            self.assertEqual(rc, 0, output)
            self.assertNotIn("OPENOMEGA_DIAGNOSTIC_SUMMARY", calls[0]["env"],
                "child inherited diagnostics without an explicit request")
            self.assertNotIn("diagnostic", json.loads(output)["modes"][0])

    def test_headless_default_windowed_opt_out_and_diagnostic_summary(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe = root / "openomega.exe"
            exe.write_bytes(b"not executed")

            # 1. Default launch sets OPENOMEGA_HEADLESS=1 and omits diagnostic when absent.
            calls_default: list[dict[str, object]] = []
            with mock.patch.object(smoke.subprocess, "run",
                    side_effect=self._runner(calls_default, stdout="OpenOmega native shell: rendered_frames=6\n", stderr="")):
                rc, output = self._invoke([
                    "--exe", str(exe), "--out-dir", str(root / "out_default"),
                    "--mode", "native-play", "--data-root", str(root),
                    "--level", "ITALY", "--frames", "6", "--screenshot-frame", "5",
                ])
            self.assertEqual(rc, 0, output)
            self.assertEqual(calls_default[0]["env"].get("OPENOMEGA_HEADLESS"), "1")
            self.assertNotIn("OPENOMEGA_DIAGNOSTIC_SUMMARY", calls_default[0]["env"])
            self.assertNotIn("diagnostic", json.loads(output)["modes"][0])

            # 2. --windowed pops inherited OPENOMEGA_HEADLESS.
            calls_windowed: list[dict[str, object]] = []
            with mock.patch.dict(os.environ, {"OPENOMEGA_HEADLESS": "1"}, clear=False), \
                    mock.patch.object(smoke.subprocess, "run",
                        side_effect=self._runner(calls_windowed, stdout="OpenOmega native shell: rendered_frames=6\n", stderr="")):
                rc, output = self._invoke([
                    "--exe", str(exe), "--out-dir", str(root / "out_windowed"),
                    "--mode", "native-play", "--data-root", str(root),
                    "--level", "ITALY", "--frames", "6", "--screenshot-frame", "5",
                    "--windowed",
                ])
            self.assertEqual(rc, 0, output)
            self.assertNotIn("OPENOMEGA_HEADLESS", calls_windowed[0]["env"])

            # 3. --diagnostic-summary sets env and parses single-line JSON into result["diagnostic"].
            calls_diag: list[dict[str, object]] = []
            diag_stdout = (
                "OpenOmega native shell: rendered_frames=6\n"
                'OpenOmega diagnostic summary: {"headless":true,"rendered_frames":6,"level":"ITALY"}\n'
            )
            with mock.patch.object(smoke.subprocess, "run",
                    side_effect=self._runner(calls_diag, stdout=diag_stdout, stderr="")):
                rc, output = self._invoke([
                    "--exe", str(exe), "--out-dir", str(root / "out_diag"),
                    "--mode", "native-play", "--data-root", str(root),
                    "--level", "ITALY", "--frames", "6", "--screenshot-frame", "5",
                    "--diagnostic-summary",
                ])
            self.assertEqual(rc, 0, output)
            self.assertEqual(calls_diag[0]["env"].get("OPENOMEGA_HEADLESS"), "1")
            self.assertEqual(calls_diag[0]["env"].get("OPENOMEGA_DIAGNOSTIC_SUMMARY"), "1")
            mode_out = json.loads(output)["modes"][0]
            self.assertEqual(
                mode_out["diagnostic"],
                {"headless": True, "rendered_frames": 6, "level": "ITALY"},
            )


if __name__ == "__main__":
    unittest.main()
