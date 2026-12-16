#!/usr/bin/env python3
"""Synthetic unit tests for tools/analyze_vum_strip_topology.py."""

from __future__ import annotations

import io
import json
import stat
import struct
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest import mock

from tools import analyze_vum_strip_topology as avst


def _make_hog(members: list[tuple[str, bytes]]) -> bytes:
    count = len(members)
    offsets_offset = 0x14
    names_offset = offsets_offset + (count + 1) * 4
    name_table = bytearray()
    for name, _ in members:
        name_table += name.encode("ascii") + b"\x00"
    while (names_offset + len(name_table)) % 16 != 0:
        name_table.append(0)
    data_offset = names_offset + len(name_table)

    out = bytearray()
    out += struct.pack("<5I", 0x4052673D, count, offsets_offset, names_offset, data_offset)
    cursor = 0
    out += struct.pack("<I", cursor)
    for _, payload in members:
        cursor += len(payload)
        out += struct.pack("<I", cursor)
    out += name_table
    for _, payload in members:
        out += payload
    return bytes(out)


def _vif_code(cmd: int, num: int, imm: int = 0) -> bytes:
    return struct.pack("<HBB", imm, num, cmd)


def _make_canonical_mscl_chunk(vertex_count: int = 8, slots: list[int] | None = None) -> bytes:
    if slots is None:
        # 2 independent strips of 4 verts each -> active slots 5 and 11, sentinel 2
        slots = [5, 11] + [avst.SLOT_SENTINEL] * 10
    assert len(slots) == avst.SLOT_WORDS

    chunk = bytearray(avst.CHUNK_TAG)
    # 1. V4-32 header block (6 quadwords = 24 u32 words)
    chunk += _vif_code(0x6C, avst.HEADER_QUADWORDS)
    # 2 non-zero anchors (8 floats)
    chunk += struct.pack("<8f", -4.0, -4.0, -4.0, 1.0, 4.0, 4.0, 4.0, 1.0)
    # 12 slot words
    chunk += struct.pack("<12I", *slots)
    # marker word + 3 zero padding words
    chunk += struct.pack("<4I", avst.MARKER_HIGH_BIT | vertex_count, 0, 0, 0)

    # 2. V3-16 positions (distinct vertices -> zero degenerate strip triangles)
    chunk += _vif_code(0x69, vertex_count)
    for i in range(vertex_count):
        chunk += struct.pack("<3h", i * 1000, (i % 3) * 1500, i * 500)
    while len(chunk) % 4 != 0:
        chunk.append(0)

    # 3. V3-8 colors
    chunk += _vif_code(0x6A, vertex_count)
    for i in range(vertex_count):
        chunk += bytes([200, (i * 20) & 0xFF, 50])
    while len(chunk) % 4 != 0:
        chunk.append(0)

    # 4. V3-8 second attribute
    chunk += _vif_code(0x6A, vertex_count)
    for i in range(vertex_count):
        chunk += bytes([10, 20, (i * 15) & 0xFF])
    while len(chunk) % 4 != 0:
        chunk.append(0)

    # 5. V2-16 UVs
    chunk += _vif_code(0x65, vertex_count)
    for i in range(vertex_count):
        chunk += struct.pack("<2h", i * 256, i * 128)
    return bytes(chunk)


def _make_valid_vum_with_mscl_chunk() -> bytes:
    """Build a contract-valid VUM whose proven reference at final+16 hosts an MSCL chunk."""
    names_end = 116
    materials_end = 208
    # 1 target record (16 bytes) + 1 Q/P pair (32 bytes) -> metadata_end = 256
    target_count = 1
    pair_count = 1
    qp_begin = materials_end + target_count * 16
    metadata_end = qp_begin + pair_count * 32
    middle_begin = (metadata_end + 15) & ~15  # 256
    final_begin = middle_begin + 16  # 272 (1 compact middle span)

    chunk = _make_canonical_mscl_chunk(vertex_count=8)
    # Place 16 bytes of NOP prefix, then chunk at relative offset 16 (matching compact ref!),
    # followed by 4 words after chunk so Q/P references remain strictly inside and ordered,
    # with primary_end 16-byte aligned and final tail in {4, 8, 12, 16}.
    prefix_nops = bytes(16)
    chunk_start_rel = 16
    chunk_end_rel = chunk_start_rel + len(chunk)
    aligned_after_chunk = (chunk_end_rel + 15) & ~15
    ref_q_rel = aligned_after_chunk + 4
    ref_p0_rel = ref_q_rel + 4
    ref_p2_rel = ref_p0_rel + 4
    ref_p3_rel = ref_p2_rel + 4  # == aligned_after_chunk + 16 (16-byte aligned!)
    final_size = ref_p3_rel + 16  # 16-byte aligned & tail == 16
    primary_end = final_begin + final_size

    vum = bytearray(primary_end + 16)
    vum[0:4] = b"VUMS"
    struct.pack_into("<I", vum, 12, pair_count * 2 + 1)
    struct.pack_into("<I", vum, 16, target_count)
    struct.pack_into("<I", vum, 20, 1)
    struct.pack_into("<I", vum, 24, 1)
    struct.pack_into("<5I", vum, 80, names_end, materials_end, primary_end, middle_begin, final_begin)
    vum[112:114] = b"A\x00"
    vum[names_end : names_end + 4] = b"MTRL"
    struct.pack_into(
        "<9I",
        vum,
        names_end + 56,
        0,
        0xFFFFFFFF,
        0xFFFFFFFF,
        0xFFFFFFFF,
        2,
        0xFFFFFFFF,
        0xFFFFFFFF,
        0xFFFFFFFF,
        1,
    )
    # T record pointing to Q at qp_begin
    struct.pack_into("<I", vum, materials_end + 8, qp_begin)
    # Q record: words[1] = middle_begin, words[3] = final_begin + ref_q_rel
    struct.pack_into("<I", vum, qp_begin + 4, middle_begin)
    struct.pack_into("<I", vum, qp_begin + 12, final_begin + ref_q_rel)
    # P record: words[0], words[2], words[3]
    p_off = qp_begin + 16
    struct.pack_into("<I", vum, p_off + 0, final_begin + ref_p0_rel)
    struct.pack_into("<I", vum, p_off + 8, final_begin + ref_p2_rel)
    struct.pack_into("<I", vum, p_off + 12, final_begin + ref_p3_rel)
    # Compact middle span reference at middle_begin + 4 -> final_begin + chunk_start_rel (== +16)
    struct.pack_into("<I", vum, middle_begin + 4, final_begin + chunk_start_rel)

    # Final payload: 16 NOP bytes + canonical MSCL chunk + trailing NOPs
    vum[final_begin : final_begin + 16] = prefix_nops
    vum[final_begin + chunk_start_rel : final_begin + chunk_end_rel] = chunk
    vum[primary_end:] = bytes([0xC3] * 16)
    return bytes(vum)


class AnalyzeVumStripTopologyTests(unittest.TestCase):
    def test_scan_corpus_scores_canonical_mscl_chunk_and_preserves_privacy(self) -> None:
        vum_bytes = _make_valid_vum_with_mscl_chunk()
        cell_hog = _make_hog([("SECRET_CELL_MEMBER_99.VUM", vum_bytes)])
        data_hog = _make_hog([("SECRET_NESTED_CELL.HOG", cell_hog)])

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "CANARY_CORPUS_ROOT_771"
            level_dir = root / "GAMEDATA" / "CANARY_LEVEL_SECRET"
            level_dir.mkdir(parents=True)
            (level_dir / "DATA.HOG").write_bytes(data_hog)

            doc = avst.scan_corpus(root)

        self.assertEqual(doc["schema"], "vum_strip_topology_hypotheses")
        self.assertEqual(doc["schema_version"], 1)
        self.assertEqual(doc["population"]["level_archives_discovered"], 1)
        self.assertEqual(doc["population"]["level_archives_scanned"], 1)
        self.assertEqual(doc["population"]["vum_occurrences"], 1)
        self.assertEqual(doc["population"]["vum_layout_accepted"], 1)
        self.assertEqual(doc["population"]["vum_layout_rejected"], 0)
        self.assertEqual(doc["hypotheses"]["h1_chunked_container"]["verdict"], "supported")
        self.assertEqual(
            doc["hypotheses"]["h2_header_block_topology_slots"]["verdict"], "supported"
        )
        self.assertEqual(
            doc["hypotheses"]["h2b_slot_groups_are_independent_strips"]["verdict"], "supported"
        )
        self.assertEqual(doc["hypotheses"]["h3_v4_16_positions"]["verdict"], "rejected")
        self.assertEqual(
            doc["hypotheses"]["h4_stmask_strow_per_vertex_flag"]["verdict"], "rejected"
        )
        self.assertEqual(
            doc["hypotheses"]["h5_mscal_immediate_selects_format"]["verdict"], "rejected"
        )
        self.assertEqual(doc["non_degenerate_and_finite"]["chunks_canonical_shape"], 1)
        self.assertEqual(
            doc["non_degenerate_and_finite"]["degenerate_triangles_under_per_chunk_single_strip"], 0
        )

        # Strict privacy invariance: zero path/member/level names in serialized output.
        serialized = json.dumps(doc, sort_keys=True)
        for canary in ("CANARY_", "SECRET_", "DATA.HOG", "GAMEDATA"):
            self.assertNotIn(canary, serialized)

    def test_malformed_vum_and_missing_root_and_budget_limits(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            missing = Path(tmp) / "missing_root"
            with self.assertRaises(avst.ScanFailure) as ctx:
                avst.scan_corpus(missing)
            self.assertEqual(ctx.exception.category, "missing_level_input")

            # Valid GAMEDATA with malformed VUM
            root = Path(tmp) / "bad_vum_corpus"
            level_dir = root / "GAMEDATA" / "LVL0"
            level_dir.mkdir(parents=True)
            bad_hog = _make_hog([("BAD.VUM", b"NOT_A_VUM")])
            (level_dir / "DATA.HOG").write_bytes(bad_hog)

            doc = avst.scan_corpus(root)
            self.assertEqual(doc["population"]["vum_occurrences"], 1)
            self.assertEqual(doc["population"]["vum_layout_rejected"], 1)
            self.assertEqual(doc["errors"]["vum_layout_rejected"], 1)

            # Tight budget triggers payload_limit
            tight = avst.ScanLimits(maximum_vum_bytes=4)
            with self.assertRaises(avst.ScanFailure) as ctx_lim:
                avst.scan_corpus(root, limits=tight)
            self.assertEqual(ctx_lim.exception.category, "payload_limit")

    def test_reparse_point_root_rejected_as_unsafe_input(self) -> None:
        fake_stat = mock.MagicMock()
        fake_stat.st_mode = stat.S_IFDIR
        fake_stat.st_file_attributes = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)
        with mock.patch.object(Path, "lstat", return_value=fake_stat):
            with self.assertRaises(avst.ScanFailure) as ctx:
                avst.scan_corpus(Path("synthetic_reparse_root"))
        self.assertEqual(ctx.exception.category, "unsafe_input")

    def test_cli_main_exit_codes(self) -> None:
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc_bad_args = avst.main([])
        self.assertEqual(rc_bad_args, 1)
        self.assertEqual(json.loads(buf.getvalue())["errors"], {"config": 1})

        vum_bytes = _make_valid_vum_with_mscl_chunk()
        data_hog = _make_hog([("CELL.VUM", vum_bytes)])
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "cli_ok"
            lvl = root / "GAMEDATA" / "L1"
            lvl.mkdir(parents=True)
            (lvl / "DATA.HOG").write_bytes(data_hog)

            out_buf = io.StringIO()
            with redirect_stdout(out_buf):
                rc_ok = avst.main([str(root)])
            self.assertEqual(rc_ok, 0)
            parsed = json.loads(out_buf.getvalue())
            self.assertEqual(parsed["population"]["vum_layout_accepted"], 1)


if __name__ == "__main__":
    unittest.main()
