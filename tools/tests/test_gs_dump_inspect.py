#!/usr/bin/env python3
"""Synthetic unit tests for tools/gs_dump_inspect.py."""

from __future__ import annotations

import io
import json
import lzma
import os
import stat
import struct
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

from tools import gs_dump_inspect as gdi


def _pack_giftag(
    nloop: int,
    eop: int = 1,
    pre: int = 0,
    prim: int = 0,
    flg: int = gdi.GIF_FLG_PACKED,
    nreg: int = 1,
    regs: tuple[int, ...] = (gdi.REG_AD,),
) -> bytes:
    lo = (
        (nloop & 0x7FFF)
        | ((eop & 1) << 15)
        | ((pre & 1) << 46)
        | ((prim & 0x7FF) << 47)
        | ((flg & 3) << 58)
        | ((nreg & 0xF) << 60)
    )
    hi = 0
    for idx, reg in enumerate(regs):
        hi |= (reg & 0xF) << (4 * idx)
    return struct.pack("<QQ", lo, hi)


def _pack_ad(addr: int, value: int) -> bytes:
    return struct.pack("<QQ", value, addr)


def _pack_xyzf2(x_fixed: int, y_fixed: int, z: int, fog: int = 0, adc: int = 0) -> bytes:
    lo = (x_fixed & 0xFFFF) | ((y_fixed & 0xFFFF) << 32)
    hi = ((z & 0xFFFFFF) << 4) | ((fog & 0xFF) << 36) | ((adc & 1) << 47)
    return struct.pack("<QQ", lo, hi)


def _pack_rgbaq(r: int, g: int, b: int, a: int) -> bytes:
    lo = (r & 0xFF) | ((g & 0xFF) << 32)
    hi = (b & 0xFF) | ((a & 0xFF) << 32)
    return struct.pack("<QQ", lo, hi)


def _pack_st(s: float, t: float, q: float = 1.0) -> bytes:
    s_u32 = struct.unpack("<I", struct.pack("<f", s))[0]
    t_u32 = struct.unpack("<I", struct.pack("<f", t))[0]
    q_u32 = struct.unpack("<I", struct.pack("<f", q))[0]
    return struct.pack("<QQ", s_u32 | (t_u32 << 32), q_u32)


def _make_priv_regs(width_px: int = 640, height_px: int = 448) -> bytes:
    regs = bytearray(8192)
    struct.pack_into("<Q", regs, 0x00, 0x000000000000FF61)
    # DISP0: DISPFB at 0x70, DISPLAY at 0x80
    dispfb0 = (0x10 & 0x1FF) | ((10 & 0x3F) << 9) | ((0 & 0x1F) << 15)
    dw = (width_px * 4) - 1
    dh = height_px - 1
    display0 = (636 & 0xFFF) | ((50 & 0x7FF) << 12) | (3 << 23) | (0 << 27) | (dw << 32) | (dh << 44)
    struct.pack_into("<Q", regs, 0x70, dispfb0)
    struct.pack_into("<Q", regs, 0x80, display0)
    return bytes(regs)


def _build_new_style_dump(
    packets_bytes: bytes,
    *,
    crc: int = 0x12345678,
    serial: str = "SYNTH-00001",
    state_version: int = 8,
    state_blob_bytes: int = 32,
    shot_w: int = 64,
    shot_h: int = 48,
    shot_bytes: int = 16,
) -> bytes:
    serial_bytes = serial.encode("ascii")
    serial_offset = gdi.GS_DUMP_HEADER.size
    shot_offset = serial_offset + len(serial_bytes)
    header_struct = gdi.GS_DUMP_HEADER.pack(
        state_version,
        state_blob_bytes,
        serial_offset,
        len(serial_bytes),
        crc,
        shot_w,
        shot_h,
        shot_offset,
        shot_bytes,
    )
    header_blob = header_struct + serial_bytes + bytes(shot_bytes)
    out = bytearray()
    out += struct.pack("<II", 0xFFFFFFFF, len(header_blob))
    out += header_blob
    out += bytes(state_blob_bytes)
    out += _make_priv_regs()
    out += packets_bytes
    return bytes(out)


def _packet_transfer(path_id: int, gif_data: bytes) -> bytes:
    return struct.pack("<BBI", gdi.PACKET_TRANSFER, path_id, len(gif_data)) + gif_data


def _packet_vsync(field_id: int = 0) -> bytes:
    return struct.pack("<BB", gdi.PACKET_VSYNC, field_id)


def _packet_readfifo2(size: int = 16) -> bytes:
    return struct.pack("<BI", gdi.PACKET_READFIFO2, size)


def _packet_registers() -> bytes:
    return struct.pack("<B", gdi.PACKET_REGISTERS) + _make_priv_regs()


def _build_triangle_gif() -> bytes:
    # A+D setup: XYOFFSET_1 (OFX=2048.0, OFY=2048.0), TEX0_1, FRAME_1, SCISSOR_1, TEST_1, ALPHA_1
    ofx_fixed = 2048 * 16
    ofy_fixed = 2048 * 16
    xyoffset = ofx_fixed | (ofy_fixed << 32)
    scissor = (0 & 0x7FF) | ((639 & 0x7FF) << 16) | ((0 & 0x7FF) << 32) | ((447 & 0x7FF) << 48)
    ad_payload = b"".join(
        [
            _pack_ad(gdi.REG_XYOFFSET_1, xyoffset),
            _pack_ad(gdi.REG_SCISSOR_1, scissor),
            _pack_ad(gdi.REG_TEST_1, 0x00050003),
            _pack_ad(gdi.REG_ALPHA_1, 0x00000044),
            _pack_ad(gdi.REG_TEX0_1, 0x0000000000000040),
        ]
    )
    setup_gif = _pack_giftag(nloop=5, flg=gdi.GIF_FLG_PACKED, nreg=1, regs=(gdi.REG_AD,)) + ad_payload

    # Triangle draw (PRIM=3, TME=1, ABE=1) in PACKED mode with ST, RGBAQ, XYZF2
    prim_val = 3 | (1 << 4) | (1 << 6)
    tri_tag = _pack_giftag(
        nloop=3,
        eop=1,
        pre=1,
        prim=prim_val,
        flg=gdi.GIF_FLG_PACKED,
        nreg=3,
        regs=(gdi.REG_ST, gdi.REG_RGBAQ, gdi.REG_XYZF2),
    )
    verts = b"".join(
        [
            _pack_st(0.0, 0.0, 1.0),
            _pack_rgbaq(128, 64, 32, 128),
            _pack_xyzf2((2048 + 10) * 16, (2048 + 20) * 16, 1000, fog=5, adc=0),
            _pack_st(1.0, 0.0, 1.0),
            _pack_rgbaq(128, 64, 32, 128),
            _pack_xyzf2((2048 + 50) * 16, (2048 + 20) * 16, 1200, fog=5, adc=0),
            _pack_st(0.5, 1.0, 1.0),
            _pack_rgbaq(128, 64, 32, 128),
            _pack_xyzf2((2048 + 30) * 16, (2048 + 60) * 16, 1100, fog=5, adc=0),
        ]
    )

    # Also test IMAGE transfer (2 skipped qwords) and REGLIST (2 registers)
    image_gif = _pack_giftag(nloop=2, flg=gdi.GIF_FLG_IMAGE, nreg=1, regs=(gdi.REG_NOP,)) + bytes(32)
    reglist_gif = (
        _pack_giftag(nloop=1, flg=gdi.GIF_FLG_REGLIST, nreg=2, regs=(gdi.REG_NOP, gdi.REG_TEXA))
        + struct.pack("<QQ", 0, 0x0000008000000000)
    )
    return setup_gif + tri_tag + verts + image_gif + reglist_gif


class GsDumpInspectTests(unittest.TestCase):
    def test_new_style_uncompressed_and_draw_decoding(self) -> None:
        packets = (
            _packet_transfer(2, _build_triangle_gif())
            + _packet_vsync(0)
            + _packet_readfifo2(8)
            + _packet_registers()
        )
        dump_bytes = _build_new_style_dump(packets)
        with tempfile.TemporaryDirectory() as tmp:
            dump_path = Path(tmp) / "synthetic.gs"
            dump_path.write_bytes(dump_bytes)
            result = gdi.inspect(dump_path, include_vertices=True, max_vertices=0, max_draws=0)

        self.assertEqual(result["tool"], "gs_dump_inspect")
        self.assertEqual(result["decompression"], "uncompressed")
        self.assertEqual(result["container"]["crc"], "0x12345678")
        self.assertEqual(result["container"]["serial"], "SYNTH-00001")
        self.assertEqual(result["container"]["packet_count"], 4)
        self.assertEqual(result["container"]["packet_counts"]["transfer"], 1)
        self.assertEqual(result["container"]["packet_counts"]["vsync"], 1)
        self.assertEqual(result["container"]["packet_counts"]["readfifo2"], 1)
        self.assertEqual(result["container"]["packet_counts"]["registers"], 1)
        self.assertEqual(result["priv_regs"]["DISP0"]["DISPLAY"]["width_px"], 640)
        self.assertEqual(result["priv_regs"]["DISP0"]["DISPLAY"]["height_px"], 448)
        self.assertEqual(result["gif"]["image_qwords"], 2)
        self.assertEqual(result["draw_call_count"], 1)
        self.assertEqual(result["vsync_draw_marks"], [1])

        draw = result["draws"][0]
        self.assertEqual(draw["prim"], "triangle")
        self.assertEqual(draw["vertex_count"], 3)
        self.assertEqual(draw["screen_bbox"], {"xmin": 10.0, "xmax": 50.0, "ymin": 20.0, "ymax": 60.0})
        self.assertEqual(draw["z_range"], {"min": 1000, "max": 1200})
        self.assertEqual(draw["rgba_first"], [128, 64, 32, 128])
        self.assertIsNotNone(draw["alpha"])
        self.assertEqual(draw["clamp"]["WMS"], 0)
        self.assertEqual(draw["tex1"]["MMAG"], 0)
        self.assertEqual(draw["zbuf"]["ZMSK"], 0)
        self.assertEqual(draw["fogcol"], [0, 0, 0])
        self.assertEqual(draw["colclamp"], 1)
        self.assertFalse(draw["vertices_truncated"])
        self.assertEqual(len(draw["vertices"]), 3)
        self.assertEqual(draw["vertices"][0]["f"], 5)

    def test_xz_concatenated_streams_and_caps(self) -> None:
        packets = _packet_transfer(1, _build_triangle_gif()) + _packet_vsync(1)
        dump_bytes = _build_new_style_dump(packets)
        mid = len(dump_bytes) // 2
        concat_xz = lzma.compress(dump_bytes[:mid]) + lzma.compress(dump_bytes[mid:])
        with tempfile.TemporaryDirectory() as tmp:
            xz_path = Path(tmp) / "synthetic.gs.xz"
            xz_path.write_bytes(concat_xz)
            result = gdi.inspect(xz_path, include_vertices=True, max_vertices=2, max_draws=1)

        self.assertEqual(result["decompression"], "python-lzma")
        self.assertEqual(result["draw_call_count"], 1)
        self.assertEqual(result["draws_emitted"], 1)
        self.assertTrue(result["draws"][0]["vertices_truncated"])
        self.assertEqual(len(result["draws"][0]["vertices"]), 2)

    def test_legacy_container_header(self) -> None:
        legacy = bytearray()
        legacy += struct.pack("<II", 0xAABBCCDD, 16)
        legacy += bytes(16)
        legacy += _make_priv_regs()
        legacy += _packet_vsync(0)
        container = gdi.parse_container(bytes(legacy))
        self.assertEqual(container.crc, 0xAABBCCDD)
        self.assertEqual(container.serial, "")
        self.assertEqual(len(container.packets), 1)

    def test_fail_closed_bounds_and_corruption(self) -> None:
        with self.assertRaises(ValueError):
            gdi.parse_container(b"\x00\x01\x02")
        with self.assertRaises(ValueError):
            gdi.parse_container(struct.pack("<II", 0x11111111, 9999))
        with self.assertRaises(ValueError):
            gdi.parse_container(struct.pack("<II", 0xFFFFFFFF, 8) + bytes(8))
        # Serial out of bounds inside header blob
        bad_hdr = gdi.GS_DUMP_HEADER.pack(8, 0, 100, 10, 0x1, 0, 0, 0, 0)
        with self.assertRaises(ValueError):
            gdi.parse_container(struct.pack("<II", 0xFFFFFFFF, len(bad_hdr)) + bad_hdr + _make_priv_regs())
        # Missing GSPrivRegSet
        with self.assertRaises(ValueError):
            gdi.parse_container(struct.pack("<II", 0x1234, 0) + bytes(100))
        # Unknown packet kind
        bad_pkt = _build_new_style_dump(b"\x7F")
        with self.assertRaises(ValueError):
            gdi.parse_container(bad_pkt)
        # Packet limit enforced
        many_vsyncs = _build_new_style_dump(_packet_vsync(0) * 5)
        with self.assertRaises(ValueError):
            gdi.parse_container(many_vsyncs, max_packets=3)

    def test_decompression_and_file_size_bounds_and_reparse_rejection(self) -> None:
        bomb_plain = bytes(64 * 1024)
        bomb_xz = lzma.compress(bomb_plain)
        with self.assertRaises(ValueError):
            gdi._decompress_xz(bomb_xz, max_output_bytes=1024)

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            small = root / "sample.gs"
            small.write_bytes(b"1234567890")
            with self.assertRaises(ValueError):
                gdi.load_dump_bytes(small, max_compressed_bytes=4)
            with self.assertRaises(ValueError):
                gdi.load_dump_bytes(root)

            # Simulated Windows reparse point fails closed
            fake_stat = mock.MagicMock()
            fake_stat.st_mode = stat.S_IFREG
            fake_stat.st_size = 10
            fake_stat.st_file_attributes = gdi._REPARSE_ATTR
            with mock.patch("tools.gs_dump_inspect.os.lstat", return_value=fake_stat):
                with self.assertRaises(ValueError):
                    gdi.load_dump_bytes(small)

    def test_cli_main_stdout_and_file_output(self) -> None:
        packets = _packet_transfer(2, _build_triangle_gif()) + _packet_vsync(0)
        dump_bytes = _build_new_style_dump(packets)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dump_path = root / "cli.gs"
            out_path = root / "out.json"
            dump_path.write_bytes(dump_bytes)

            stdout_buf = io.StringIO()
            stderr_buf = io.StringIO()
            with redirect_stdout(stdout_buf), redirect_stderr(stderr_buf):
                rc = gdi.main([str(dump_path), "-", "--no-vertices"])
            self.assertEqual(rc, 0)
            parsed = json.loads(stdout_buf.getvalue())
            self.assertEqual(parsed["draw_call_count"], 1)
            self.assertNotIn("vertices", parsed["draws"][0])

            stderr_buf2 = io.StringIO()
            with redirect_stderr(stderr_buf2):
                rc2 = gdi.main([str(dump_path), str(out_path)])
            self.assertEqual(rc2, 0)
            parsed2 = json.loads(out_path.read_text(encoding="utf-8"))
            self.assertIn("vertices", parsed2["draws"][0])

    def test_transfer_path_zero_reports_path1old(self) -> None:
        gif = _build_triangle_gif()
        packets = _packet_transfer(0, gif) + _packet_vsync(0)
        dump_bytes = _build_new_style_dump(packets)
        with tempfile.TemporaryDirectory() as tmp:
            dump_path = Path(tmp) / "path0.gs"
            dump_path.write_bytes(dump_bytes)
            result = gdi.inspect(dump_path, include_vertices=False, max_vertices=0, max_draws=0)
        by_path = result["container"]["transfer_bytes_by_path"]
        self.assertEqual(by_path.get("Path1Old"), len(gif))
        self.assertNotIn("Dummy", by_path)

    def test_zstd_cli_fallback_streams_and_kills_on_overrun(self) -> None:
        class _FakeProc:
            def __init__(self, payload: bytes) -> None:
                self.stdin = io.BytesIO()
                self.stdout = io.BytesIO(payload)
                self.stderr = io.BytesIO(b"")
                self.returncode = 0
                self.killed = False

            def kill(self) -> None:
                self.killed = True
                self.returncode = -9

            def wait(self, timeout: float | None = None) -> int:
                del timeout
                return self.returncode

        fake_proc = _FakeProc(b"A" * 4096)
        with (
            mock.patch.dict("sys.modules", {"zstandard": None}),
            mock.patch("tools.gs_dump_inspect.shutil.which", return_value="fake-zstd"),
            mock.patch("tools.gs_dump_inspect.subprocess.Popen", return_value=fake_proc),
        ):
            with self.assertRaises(ValueError):
                gdi._decompress_zstd(b"compressed", max_output_bytes=512)
        self.assertTrue(fake_proc.killed)

    def test_ctypes_zstd_tail_drain_and_truncated_stream_rejection(self) -> None:
        import ctypes as _ct

        class _FakeZstdLib:
            def __init__(self, chunks: list[tuple[int, bytes, int]]) -> None:
                self._chunks = list(chunks)
                self._idx = 0
                self.init_calls = 0
                self.free_calls = 0

                class _Fn:
                    def __init__(self, fn) -> None:
                        self._fn = fn
                        self.argtypes = None
                        self.restype = None

                    def __call__(self, *a):
                        return self._fn(*a)

                self.ZSTD_createDStream = _Fn(lambda: 0x1234)
                self.ZSTD_initDStream = _Fn(self._init)
                self.ZSTD_decompressStream = _Fn(self._decomp)
                self.ZSTD_isError = _Fn(lambda code: 0)
                self.ZSTD_freeDStream = _Fn(self._free)

            def _init(self, _ctx: int) -> int:
                self.init_calls += 1
                return 0

            def _free(self, _ctx: int) -> int:
                self.free_calls += 1
                return 0

            def _decomp(self, _ctx: int, out_ptr, in_ptr) -> int:
                in_b = in_ptr._obj
                out_b = out_ptr._obj
                if self._idx >= len(self._chunks):
                    return 1
                consume, emit, ret = self._chunks[self._idx]
                self._idx += 1
                in_b.pos += consume
                if emit:
                    _ct.memmove(out_b.dst, emit, len(emit))
                    out_b.pos = len(emit)
                return ret

        # All input consumed on call 1, but buffered tail drains on call 2 (ret=0),
        # then second concatenated frame consumes remaining input on call 3.
        fake_ok = _FakeZstdLib([(4, b"ABCD", 1), (0, b"EFGH", 0), (2, b"IJ", 0)])
        with (
            mock.patch("tools.gs_dump_inspect._candidate_zstd_shared_libs", return_value=["fake"]),
            mock.patch("tools.gs_dump_inspect.ctypes.CDLL", return_value=fake_ok),
        ):
            out, mode = gdi._decompress_zstd_ctypes(b"123456", max_output_bytes=1024)
        self.assertEqual(mode, "ctypes-libzstd")
        self.assertEqual(out, b"ABCDEFGHIJ")
        self.assertEqual(fake_ok.init_calls, 2)
        self.assertEqual(fake_ok.free_calls, 1)

        # Truncated/stalled stream (ret != 0 with zero progress) must fail closed.
        fake_trunc = _FakeZstdLib([(4, b"AB", 1), (0, b"", 1)])
        with (
            mock.patch("tools.gs_dump_inspect._candidate_zstd_shared_libs", return_value=["fake"]),
            mock.patch("tools.gs_dump_inspect.ctypes.CDLL", return_value=fake_trunc),
        ):
            with self.assertRaises(RuntimeError):
                gdi._decompress_zstd_ctypes(b"1234", max_output_bytes=1024)
        self.assertEqual(fake_trunc.free_calls, 1)


if __name__ == "__main__":
    unittest.main()
