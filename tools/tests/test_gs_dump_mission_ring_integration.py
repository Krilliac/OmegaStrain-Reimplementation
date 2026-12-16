#!/usr/bin/env python3
"""End-to-end integration tests connecting gs_dump_inspect.py and measure_mission_ring_state.py.

Builds real binary PCSX2 GS dumps (.gs and .gs.xz) using gs_dump_inspect's exact
container/GIF grammar and runs measure_mission_ring_state.py's unmocked pipeline
over them, proving the lazy gs_dump_inspect import seam works end-to-end.
"""

from __future__ import annotations

import io
import json
import lzma
import struct
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

from tools import gs_dump_inspect as gdi
from tools import measure_mission_ring_state as mrs

_OFX = 2048.0
_OFY = 2048.0


def _pack_giftag(
    nloop: int,
    *,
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


def _pack_st(s: float, t: float, q: float = 1.0) -> bytes:
    s_u32 = struct.unpack("<I", struct.pack("<f", s))[0]
    t_u32 = struct.unpack("<I", struct.pack("<f", t))[0]
    q_u32 = struct.unpack("<I", struct.pack("<f", q))[0]
    return struct.pack("<QQ", s_u32 | (t_u32 << 32), q_u32)


def _pack_rgbaq(r: int, g: int, b: int, a: int) -> bytes:
    lo = (r & 0xFF) | ((g & 0xFF) << 32)
    hi = (b & 0xFF) | ((a & 0xFF) << 32)
    return struct.pack("<QQ", lo, hi)


def _pack_xyzf2(x_px: float, y_px: float, z: int = 100, adc: int = 0) -> bytes:
    x_fixed = int(round((_OFX + x_px) * 16.0))
    y_fixed = int(round((_OFY + y_px) * 16.0))
    lo = (x_fixed & 0xFFFF) | ((y_fixed & 0xFFFF) << 32)
    hi = ((z & 0xFFFFFF) << 4) | ((adc & 1) << 47)
    return struct.pack("<QQ", lo, hi)


def _make_priv_regs(width_px: int = 640, height_px: int = 448) -> bytes:
    regs = bytearray(8192)
    struct.pack_into("<Q", regs, 0x00, 0x000000000000FF61)
    dispfb0 = (0x10 & 0x1FF) | ((10 & 0x3F) << 9)
    dw = (width_px * 4) - 1
    dh = height_px - 1
    display0 = (
        (636 & 0xFFF)
        | ((50 & 0x7FF) << 12)
        | (3 << 23)
        | (0 << 27)
        | (dw << 32)
        | (dh << 44)
    )
    struct.pack_into("<Q", regs, 0x70, dispfb0)
    struct.pack_into("<Q", regs, 0x80, display0)
    return bytes(regs)


def _packet_transfer(gif_data: bytes, path_id: int = 1) -> bytes:
    return struct.pack("<BBI", gdi.PACKET_TRANSFER, path_id, len(gif_data)) + gif_data


def _packet_vsync(field_id: int = 0) -> bytes:
    return struct.pack("<BB", gdi.PACKET_VSYNC, field_id)


def _build_dump(packets_bytes: bytes) -> bytes:
    serial = b"SYNTH-RING-01"
    shot_bytes = 16
    header_struct = gdi.GS_DUMP_HEADER.pack(
        8,
        32,
        gdi.GS_DUMP_HEADER.size,
        len(serial),
        0x11223344,
        64,
        48,
        gdi.GS_DUMP_HEADER.size + len(serial),
        shot_bytes,
    )
    header_blob = header_struct + serial + bytes(shot_bytes)
    return (
        struct.pack("<II", 0xFFFFFFFF, len(header_blob))
        + header_blob
        + bytes(32)
        + _make_priv_regs()
        + packets_bytes
    )


def _setup_gif() -> bytes:
    ofx_fixed = int(_OFX * 16)
    ofy_fixed = int(_OFY * 16)
    xyoffset = ofx_fixed | (ofy_fixed << 32)
    scissor = 0 | (639 << 16) | (0 << 32) | (447 << 48)
    ad_payload = b"".join(
        [
            _pack_ad(gdi.REG_XYOFFSET_1, xyoffset),
            _pack_ad(gdi.REG_SCISSOR_1, scissor),
            _pack_ad(gdi.REG_TEST_1, 0x00050003),
            _pack_ad(gdi.REG_ALPHA_1, 0x00000044),
        ]
    )
    return _pack_giftag(nloop=4) + ad_payload


def _ring_quad_gif(
    cx: float,
    cy: float,
    w: float,
    h: float,
    *,
    alpha: int,
    tbp0: int,
) -> bytes:
    # Distinct TEX0.TBP0 forces GSState::CheckFlushes() to emit each quad as its
    # own draw call, matching how PCSX2 flushes distinct ring quads.
    tex0 = (tbp0 & 0x3FFF) | (19 << 20) | (5 << 26) | (5 << 30)
    ad = _pack_giftag(nloop=1) + _pack_ad(gdi.REG_TEX0_1, tex0)

    # PRIM=4 (triangle_strip), IIP=1 (bit 3), TME=1 (bit 4), ABE=1 (bit 6).
    # In PS2 GS triangle_strip, 4 strip vertices kick 2 triangles = 6 vertices.
    prim_val = 4 | (1 << 3) | (1 << 4) | (1 << 6)
    tag = _pack_giftag(
        nloop=4,
        pre=1,
        prim=prim_val,
        nreg=3,
        regs=(gdi.REG_ST, gdi.REG_RGBAQ, gdi.REG_XYZF2),
    )
    x0, x1 = cx - w / 2.0, cx + w / 2.0
    y0, y1 = cy - h / 2.0, cy + h / 2.0
    corners = (
        (0.0, 0.0, x0, y0),
        (0.0, 1.0, x0, y1),
        (1.0, 0.0, x1, y0),
        (1.0, 1.0, x1, y1),
    )
    verts = b"".join(
        _pack_st(s, t) + _pack_rgbaq(127, 127, 127, alpha) + _pack_xyzf2(x, y)
        for s, t, x, y in corners
    )
    return ad + tag + verts


def _sprite_gif(x0: float, y0: float, x1: float, y1: float) -> bytes:
    # PRIM=6 (sprite), TME=1, ABE=1 -> breaks the uninterrupted ring draw run.
    prim_val = 6 | (1 << 4) | (1 << 6)
    tag = _pack_giftag(
        nloop=2,
        pre=1,
        prim=prim_val,
        nreg=3,
        regs=(gdi.REG_ST, gdi.REG_RGBAQ, gdi.REG_XYZF2),
    )
    verts = (
        _pack_st(0.0, 0.0)
        + _pack_rgbaq(127, 127, 127, 127)
        + _pack_xyzf2(x0, y0)
        + _pack_st(1.0, 1.0)
        + _pack_rgbaq(127, 127, 127, 127)
        + _pack_xyzf2(x1, y1)
    )
    return tag + verts


# 12 synthetic fixed ring marker coordinates spaced well apart (> 20 px) so
# clustering at the default 8 px radius yields 12 nodes (enabling main()'s
# >= 10-node pairwise comparison path).
_SYNTHETIC_CENTERS: tuple[tuple[float, float], ...] = (
    (120.0, 140.0),
    (180.0, 110.0),
    (250.0, 100.0),
    (330.0, 100.0),
    (410.0, 110.0),
    (470.0, 140.0),
    (490.0, 220.0),
    (470.0, 310.0),
    (400.0, 360.0),
    (310.0, 370.0),
    (220.0, 360.0),
    (140.0, 300.0),
)


def _build_synthetic_ring_dump(highlight_node: int | None) -> bytes:
    tbp = 100
    # Opening header sprite primes GS draw state before the ring run begins.
    chunks: list[bytes] = [_setup_gif(), _sprite_gif(20.0, 20.0, 200.0, 40.0)]

    # Opening band quad (318.875 x 290.0625 >= 120 px)
    chunks.append(_ring_quad_gif(330.25, 242.5, 318.875, 290.0625, alpha=0, tbp0=tbp))
    tbp += 1

    # 12 markers: each emits one 52x47 halo quad and one 29x27 dot quad.
    for idx, (cx, cy) in enumerate(_SYNTHETIC_CENTERS):
        is_hl = idx == highlight_node
        chunks.append(
            _ring_quad_gif(cx, cy, 52.0, 47.0, alpha=127 if is_hl else 0, tbp0=tbp)
        )
        tbp += 1
        chunks.append(
            _ring_quad_gif(cx, cy, 29.0, 27.0, alpha=0 if is_hl else 127, tbp0=tbp)
        )
        tbp += 1

    # Closing band quad with identical modal extent
    chunks.append(_ring_quad_gif(330.25, 242.5, 318.875, 290.0625, alpha=127, tbp0=tbp))
    tbp += 1

    # Sprite text run interrupts the contiguous ring run, followed by a trailing
    # button-glyph quad that must be excluded outside ring_draw_span.
    chunks.append(_sprite_gif(30.0, 30.0, 180.0, 50.0))
    chunks.append(_ring_quad_gif(90.0, 410.0, 32.0, 26.0, alpha=127, tbp0=tbp))

    packets = _packet_transfer(b"".join(chunks)) + _packet_vsync(0)
    return _build_dump(packets)


def _build_non_ring_dump() -> bytes:
    gif = _setup_gif() + _sprite_gif(10.0, 10.0, 120.0, 30.0)
    return _build_dump(_packet_transfer(gif) + _packet_vsync(0))


class GsDumpMissionRingIntegrationTest(unittest.TestCase):
    def test_end_to_end_pipeline_without_mocks_over_gs_and_gs_xz(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            slot_a = root / "slot_a"
            slot_b = root / "slot_b"
            slot_c = root / "slot_c"
            for slot in (slot_a, slot_b, slot_c):
                slot.mkdir()

            dump_a = slot_a / "state_a.gs"
            dump_b = slot_b / "state_b.gs.xz"
            dump_c = slot_c / "non_ring.gs"
            dump_a.write_bytes(_build_synthetic_ring_dump(highlight_node=2))
            dump_b.write_bytes(lzma.compress(_build_synthetic_ring_dump(highlight_node=5)))
            dump_c.write_bytes(_build_non_ring_dump())

            out_json = root / "report" / "ring_state.json"
            stdout = io.StringIO()
            stderr = io.StringIO()
            with redirect_stdout(stdout), redirect_stderr(stderr):
                rc = mrs.main([str(root), "--nodes", "--json", str(out_json)])

            self.assertEqual(rc, 0, stderr.getvalue())
            self.assertEqual(stderr.getvalue(), "")
            self.assertTrue(out_json.is_file())

            doc = json.loads(out_json.read_text(encoding="utf-8"))
            self.assertEqual(len(doc["dumps"]), 3)
            by_slot = {entry["slot"]: entry for entry in doc["dumps"]}

            # Non-ring screen yields 0 clusters and is excluded from comparisons.
            self.assertEqual(len(by_slot["slot_c"]["ring"]["nodes"]), 0)
            self.assertEqual(by_slot["slot_c"]["ring"]["band_quads"], 0)

            # Both ring dumps recover 12 clusters, 2 band quads, and exclude the
            # trailing button-glyph quad after the sprite break.
            for slot_name, expected_hl in (("slot_a", [2]), ("slot_b", [5])):
                entry = by_slot[slot_name]
                ring = entry["ring"]
                self.assertEqual(entry["display"]["DISP0"]["DISPLAY"]["width_px"], 640)
                self.assertEqual(entry["display"]["DISP0"]["DISPLAY"]["height_px"], 448)
                self.assertEqual(ring["band_quads"], 2)
                self.assertEqual(ring["marker_quads"], 24)
                self.assertEqual(len(ring["nodes"]), 12)
                self.assertEqual(len(ring["excluded_outside_span"]), 1)
                self.assertEqual(
                    [n["node"] for n in mrs.highlight_of(entry)],
                    expected_hl,
                )

            # Pairwise comparison between slot_a (.gs) and slot_b (.gs.xz) proves
            # bit-identical fixed screen positions (0.0 px movement) with swapped highlight.
            self.assertEqual(len(doc["comparisons"]), 1)
            cmp = doc["comparisons"][0]
            self.assertEqual(cmp["a"], "slot_a")
            self.assertEqual(cmp["b"], "slot_b")
            self.assertEqual(cmp["paired"], 12)
            self.assertEqual(cmp["exact_zero"], 12)
            self.assertEqual(cmp["max_dist"], 0.0)
            self.assertEqual(cmp["a_highlight"], [2])
            self.assertEqual(cmp["b_highlight"], [5])

            # Confirm stdout reports both highlights and the 0.0000 px comparison.
            text = stdout.getvalue()
            self.assertIn("HIGHLIGHT: node 2", text)
            self.assertIn("HIGHLIGHT: node 5", text)
            self.assertIn("slot_a vs slot_b: nodes 12/12 paired 12 exact-0px 12", text)

    def test_summarise_and_match_nodes_detect_marker_shift_in_binary_gs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            a_path = root / "s0" / "base.gs"
            b_path = root / "s1" / "shifted.gs"
            a_path.parent.mkdir()
            b_path.parent.mkdir()
            a_path.write_bytes(_build_synthetic_ring_dump(highlight_node=2))

            # Build a second binary dump where node 3 shifts +12.5 px in X.
            shifted_centers = list(_SYNTHETIC_CENTERS)
            shifted_centers[3] = (shifted_centers[3][0] + 12.5, shifted_centers[3][1])
            tbp = 200
            chunks = [_setup_gif(), _sprite_gif(20.0, 20.0, 200.0, 40.0)]
            chunks.append(_ring_quad_gif(330.25, 242.5, 318.875, 290.0625, alpha=0, tbp0=tbp))
            tbp += 1
            for idx, (cx, cy) in enumerate(shifted_centers):
                is_hl = idx == 2
                chunks.append(_ring_quad_gif(cx, cy, 52.0, 47.0, alpha=127 if is_hl else 0, tbp0=tbp))
                tbp += 1
                chunks.append(_ring_quad_gif(cx, cy, 29.0, 27.0, alpha=0 if is_hl else 127, tbp0=tbp))
                tbp += 1
            chunks.append(_ring_quad_gif(330.25, 242.5, 318.875, 290.0625, alpha=127, tbp0=tbp))
            b_path.write_bytes(_build_dump(_packet_transfer(b"".join(chunks)) + _packet_vsync(0)))

            sum_a = mrs.summarise(a_path, None, 120.0)
            sum_b = mrs.summarise(b_path, None, 120.0)
            cmp = mrs.match_nodes(sum_a, sum_b)
            self.assertEqual(cmp["paired"], 12)
            self.assertEqual(cmp["exact_zero"], 11)
            self.assertAlmostEqual(cmp["max_dist"], 12.5, places=3)


if __name__ == "__main__":
    unittest.main()
