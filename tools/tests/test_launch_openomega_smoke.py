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

TOOLS_DIR = Path(__file__).resolve().parents[1]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import launch_openomega_smoke as smoke  # noqa: E402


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


if __name__ == "__main__":
    unittest.main()
