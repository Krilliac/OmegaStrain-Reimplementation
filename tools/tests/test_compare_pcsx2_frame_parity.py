#!/usr/bin/env python3
"""Synthetic unit tests for tools/compare_pcsx2_frame_parity.py."""

from __future__ import annotations

import io
import json
import struct
import tempfile
import unittest
import zlib
from contextlib import redirect_stdout
from pathlib import Path

from tools import compare_pcsx2_frame_parity as cpfp
from tools import gs_dump_inspect as gdi
from tools.tests import test_gs_dump_inspect as gs_helpers


def _write_synthetic_png(
    path: Path, width: int, height: int, *, filter_type: int = 0, gradient: bool = True,
    palette: tuple[int, int] | None = None,
) -> None:
    def _chunk(tag: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    raw_rows = bytearray()
    prev = bytearray(width * 3)
    for y in range(height):
        cur = bytearray(width * 3)
        for x in range(width):
            r = (x * 16 + y * 8) & 0xFF if gradient else 120
            g = (y * 16 + 40) & 0xFF if gradient else 100
            b = ((x + y) * 12 + 20) & 0xFF if gradient else 80
            if palette is not None:
                r = g = b = palette[(x + y) % 2]
            cur[x * 3 : x * 3 + 3] = bytes((r, g, b))
        encoded = bytearray()
        for i in range(width * 3):
            left = cur[i - 3] if i >= 3 else 0
            up = prev[i]
            up_left = prev[i - 3] if i >= 3 else 0
            if filter_type == 0:
                encoded.append(cur[i])
            elif filter_type == 1:
                encoded.append((cur[i] - left) & 0xFF)
            elif filter_type == 2:
                encoded.append((cur[i] - up) & 0xFF)
            elif filter_type == 3:
                encoded.append((cur[i] - ((left + up) >> 1)) & 0xFF)
            elif filter_type == 4:
                encoded.append((cur[i] - cpfp._paeth(left, up, up_left)) & 0xFF)
        raw_rows.append(filter_type)
        raw_rows += encoded
        prev = cur

    png = (
        b"\x89PNG\r\n\x1a\n"
        + _chunk(b"IHDR", ihdr)
        + _chunk(b"IDAT", zlib.compress(bytes(raw_rows)))
        + _chunk(b"IEND", b"")
    )
    path.write_bytes(png)


def _build_3d_gs_dump_bytes(*, overbright: bool = True, fog_rgb: tuple[int, int, int] = (10, 20, 30)) -> bytes:
    ofx_fixed = 2048 * 16
    ofy_fixed = 2048 * 16
    xyoffset = ofx_fixed | (ofy_fixed << 32)
    # TEST: ATE=1, ATST=6 (GREATER), AREF=64, AFAIL=1, ZTE=1, ZTST=2 (GEQUAL)
    test_val = 1 | (6 << 1) | (64 << 4) | (1 << 12) | (1 << 16) | (2 << 17)
    # TEX1: MMAG=1 (LINEAR), MMIN=1 (LINEAR)
    tex1_val = (1 << 5) | (1 << 6)
    fogcol_val = fog_rgb[0] | (fog_rgb[1] << 8) | (fog_rgb[2] << 16)
    ad_payload = b"".join(
        [
            gs_helpers._pack_ad(gdi.REG_XYOFFSET_1, xyoffset),
            gs_helpers._pack_ad(gdi.REG_TEST_1, test_val),
            gs_helpers._pack_ad(gdi.REG_ALPHA_1, 0x00000044),
            gs_helpers._pack_ad(gdi.REG_TEX0_1, 0x0000000000000040),  # TFX=0 MODULATE
            gs_helpers._pack_ad(gdi.REG_CLAMP_1, 0),  # WMS=0 REPEAT, WMT=0 REPEAT
            gs_helpers._pack_ad(gdi.REG_TEX1_1, tex1_val),
            gs_helpers._pack_ad(gdi.REG_FOGCOL, fogcol_val),
            gs_helpers._pack_ad(gdi.REG_COLCLAMP, 1),
        ]
    )
    setup_gif = gs_helpers._pack_giftag(nloop=8, flg=gdi.GIF_FLG_PACKED, nreg=1, regs=(gdi.REG_AD,)) + ad_payload

    # Two opposite-winding triangles (CW + CCW) with TME=1, FGE=1, ABE=1
    prim_val = 3 | (1 << 4) | (1 << 5) | (1 << 6)
    tri_tag = gs_helpers._pack_giftag(
        nloop=6,
        eop=1,
        pre=1,
        prim=prim_val,
        flg=gdi.GIF_FLG_PACKED,
        nreg=3,
        regs=(gdi.REG_ST, gdi.REG_RGBAQ, gdi.REG_XYZF2),
    )
    r_val = 200 if overbright else 120
    verts = b"".join(
        [
            # CW triangle in screen (+X right, +Y down)
            gs_helpers._pack_st(0.0, 0.0, 1.0),
            gs_helpers._pack_rgbaq(r_val, 80, 40, 128),
            gs_helpers._pack_xyzf2((2048 + 10) * 16, (2048 + 10) * 16, 5000, fog=240),
            gs_helpers._pack_st(1.0, 0.0, 1.0),
            gs_helpers._pack_rgbaq(128, 80, 40, 128),
            gs_helpers._pack_xyzf2((2048 + 60) * 16, (2048 + 10) * 16, 5000, fog=240),
            gs_helpers._pack_st(0.5, 1.0, 1.0),
            gs_helpers._pack_rgbaq(128, 80, 40, 128),
            gs_helpers._pack_xyzf2((2048 + 30) * 16, (2048 + 60) * 16, 5000, fog=240),
            # CCW triangle in screen (+X right, +Y down)
            gs_helpers._pack_st(0.0, 0.0, 1.0),
            gs_helpers._pack_rgbaq(128, 80, 40, 128),
            gs_helpers._pack_xyzf2((2048 + 100) * 16, (2048 + 10) * 16, 4000, fog=200),
            gs_helpers._pack_st(0.5, 1.0, 1.0),
            gs_helpers._pack_rgbaq(128, 80, 40, 128),
            gs_helpers._pack_xyzf2((2048 + 130) * 16, (2048 + 60) * 16, 4000, fog=200),
            gs_helpers._pack_st(1.0, 0.0, 1.0),
            gs_helpers._pack_rgbaq(128, 80, 40, 128),
            gs_helpers._pack_xyzf2((2048 + 160) * 16, (2048 + 10) * 16, 4000, fog=200),
        ]
    )
    return gs_helpers._build_new_style_dump(
        gs_helpers._packet_transfer(2, setup_gif + tri_tag + verts) + gs_helpers._packet_vsync(0)
    )


class ComparePcsx2FrameParityTests(unittest.TestCase):
    def test_png_decoder_all_five_filter_modes_identical(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            baseline = None
            for filt in range(5):
                png_path = root / f"filt_{filt}.png"
                _write_synthetic_png(png_path, 16, 12, filter_type=filt, gradient=True)
                metrics = cpfp.decode_png_rgb_metrics(png_path)
                if baseline is None:
                    baseline = metrics
                else:
                    self.assertEqual(metrics, baseline)
            assert baseline is not None
            self.assertEqual(baseline["width"], 16)
            self.assertEqual(baseline["height"], 12)
            self.assertGreater(baseline["luma_stddev"], 10.0)
            self.assertGreater(baseline["mean_edge_gradient"], 0.0)

    def test_end_to_end_gs_native_and_png_parity_passes_and_redacts_paths(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dump_path = root / "secret_level_capture.gs"
            dump_path.write_bytes(_build_3d_gs_dump_bytes(overbright=True, fog_rgb=(12, 16, 24)))
            native_report_path = root / "smoke_report.json"
            native_report_path.write_text(
                json.dumps(
                    {
                        "ok": True,
                        "frames": 4,
                        "screenshot_frame": 3,
                        "modes": [
                            {
                                "mode": "native-level",
                                "level": "SYNTH",
                                "ok": True,
                                "width": 640,
                                "height": 448,
                                "distinct_colors": 256,
                                "luma_stddev": 42.5,
                                "non_uniform_ok": True,
                                "world_distinct_colors": 256,
                                "world_luma_stddev": 38.0,
                                "scene": {
                                    "environment_meshes": 500,
                                    "textures": 624,
                                    "vertex_lit": True,
                                },
                            }
                        ],
                    }
                ),
                encoding="utf-8",
            )
            gs_png = root / "gs_ref.png"
            native_png = root / "native_cap.png"
            _write_synthetic_png(gs_png, 16, 12, filter_type=4, gradient=True)
            _write_synthetic_png(native_png, 16, 12, filter_type=1, gradient=True)

            out_buf = io.StringIO()
            with redirect_stdout(out_buf):
                rc = cpfp.main(
                    [
                        "--gs-dump",
                        str(dump_path),
                        "--native-report",
                        str(native_report_path),
                        "--gs-png",
                        str(gs_png),
                        "--native-png",
                        str(native_png),
                        "--fail-on-mismatch",
                    ]
                )
            self.assertEqual(rc, 0)
            raw_json = out_buf.getvalue()
            self.assertNotIn("secret_level_capture", raw_json)
            self.assertNotIn("gs_ref.png", raw_json)
            report = json.loads(raw_json)
            self.assertTrue(report["all_checks_passed"])
            gs_hw = report["gs_hardware_summary"]
            self.assertEqual(gs_hw["display_width"], 640)
            self.assertEqual(gs_hw["display_height"], 448)
            self.assertEqual(gs_hw["overbright_gt128_vertices"], 1)
            self.assertEqual(gs_hw["fogcol_top_rgb"], [[12, 16, 24]])
            self.assertEqual(gs_hw["cutout_aref_histogram"], {"64": gs_hw["draws_3d"]})
            self.assertTrue(gs_hw["requires_no_backface_cull"])
            self.assertEqual(
                report["image_statistics_comparison"]["luma_histogram_similarity"]["bhattacharyya"],
                1.0,
            )

    def test_resolution_mismatch_fails_closed_when_requested(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dump_path = root / "dump.gs"
            dump_path.write_bytes(_build_3d_gs_dump_bytes())
            native_report_path = root / "bad_res.json"
            native_report_path.write_text(
                json.dumps(
                    {
                        "mode": "native-level",
                        "ok": True,
                        "width": 320,
                        "height": 240,
                        "distinct_colors": 100,
                        "luma_stddev": 20.0,
                        "non_uniform_ok": True,
                        "scene": {"environment_meshes": 10, "textures": 5, "vertex_lit": True},
                    }
                ),
                encoding="utf-8",
            )
            out_buf = io.StringIO()
            with redirect_stdout(out_buf):
                rc = cpfp.main(
                    [
                        "--gs-dump",
                        str(dump_path),
                        "--native-report",
                        str(native_report_path),
                        "--fail-on-mismatch",
                    ]
                )
            self.assertEqual(rc, 2)
            report = json.loads(out_buf.getvalue())
            self.assertFalse(report["all_checks_passed"])

    def test_flat_reference_fails_non_blank_check(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dump = root / "synthetic.gs"
            dump.write_bytes(_build_3d_gs_dump_bytes())
            reference, capture = root / "reference.png", root / "capture.png"
            for flat_reference in (False, True):
                with self.subTest(flat_reference=flat_reference):
                    _write_synthetic_png(reference, 16, 12, gradient=not flat_reference)
                    _write_synthetic_png(capture, 16, 12, gradient=flat_reference)
                    out = io.StringIO()
                    with redirect_stdout(out):
                        rc = cpfp.main(["--gs-dump", str(dump),
                            "--gs-png", str(reference), "--native-png", str(capture),
                            "--fail-on-mismatch"])
                    self.assertEqual(rc, 2)
                    report = json.loads(out.getvalue())
                    check = next(c for c in report["checks"] if c["name"] == "capture_non_blank_both")
                    self.assertFalse(check["passed"])

    def test_histogram_threshold_is_opt_in_and_controls_mismatch_exit(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dump = root / "synthetic.gs"
            dump.write_bytes(_build_3d_gs_dump_bytes())
            reference, capture = root / "reference.png", root / "capture.png"
            _write_synthetic_png(reference, 16, 12, palette=(32, 64))
            _write_synthetic_png(capture, 16, 12, palette=(192, 224))
            args = ["--gs-dump", str(dump), "--gs-png", str(reference),
                "--native-png", str(capture)]
            for threshold, fail, expected_exit, expected_pass in (
                    (None, True, 0, True), (0.0, True, 0, True),
                    (0.5, False, 0, False), (0.5, True, 2, False)):
                with self.subTest(threshold=threshold, fail=fail):
                    out = io.StringIO()
                    extra = [] if threshold is None else ["--min-histogram-similarity", str(threshold)]
                    if fail:
                        extra.append("--fail-on-mismatch")
                    with redirect_stdout(out):
                        rc = cpfp.main(args + extra)
                    self.assertEqual(rc, expected_exit)
                    report = json.loads(out.getvalue())
                    self.assertEqual(report["all_checks_passed"], expected_pass)
                    self.assertEqual(report["schema_version"], 1)
                    self.assertEqual(report["image_statistics_comparison"]
                        ["luma_histogram_similarity"]["bhattacharyya"], 0.0)
                    matches = [c for c in report["checks"]
                        if c["name"] == "capture_histogram_similarity_bhattacharyya"]
                    self.assertEqual(len(matches), int(threshold is not None))
                    self.assertNotIn(str(root), out.getvalue())
            _write_synthetic_png(capture, 16, 12, palette=(32, 64))
            with redirect_stdout(io.StringIO()):
                self.assertEqual(cpfp.main(args + ["--min-histogram-similarity", "1",
                    "--fail-on-mismatch"]), 0)

    def test_histogram_threshold_rejects_invalid_values_and_missing_images(self) -> None:
        # Invalid configuration must fail before the nonexistent dump is opened.
        for value in ("nan", "inf", "-inf", "-0.1", "1.1"):
            with self.subTest(value=value), self.assertRaises(cpfp.ParityError):
                cpfp.main(["--gs-dump", "unused.gs", "--min-histogram-similarity=" + value])
        with self.assertRaises(cpfp.ParityError):
            cpfp.main(["--gs-dump", "unused.gs", "--min-histogram-similarity", "0.5"])
        for value in (float("nan"), float("inf"), -0.1, 1.1, 0.5):
            with self.subTest(api_value=value), self.assertRaises(cpfp.ParityError):
                cpfp.compare_frame_parity({}, min_histogram_similarity=value)

    def test_out_rejects_directory_and_reparse_target(self) -> None:
        import stat as _stat
        from unittest import mock

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dump_path = root / "dump.gs"
            dump_path.write_bytes(_build_3d_gs_dump_bytes())
            dir_target = root / "existing_dir"
            dir_target.mkdir()
            with self.assertRaises(cpfp.ParityError):
                cpfp.main(["--gs-dump", str(dump_path), "--out", str(dir_target)])

            fake_reparse = mock.MagicMock()
            fake_reparse.st_mode = _stat.S_IFREG
            fake_reparse.st_file_attributes = cpfp._REPARSE_ATTR
            out_file = root / "reparse.json"
            real_lstat = cpfp.os.lstat

            def _lstat_side_effect(p):
                if Path(p).name == "reparse.json":
                    return fake_reparse
                return real_lstat(p)

            with mock.patch("tools.compare_pcsx2_frame_parity.os.lstat", side_effect=_lstat_side_effect):
                with self.assertRaises(cpfp.ParityError):
                    cpfp.main(["--gs-dump", str(dump_path), "--out", str(out_file)])


if __name__ == "__main__":
    unittest.main()
