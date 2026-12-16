#!/usr/bin/env python3
"""Synthetic unit tests for tools/analyze_vum_batch_pair_alignment.py."""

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

from tools import analyze_vum_batch_pair_alignment as avbpa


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


def _make_vif_geometry_batch(vertex_count: int = 4) -> bytes:
    out = bytearray()
    # V4-32 anchors (cmd 0x6C, num 2)
    out += _vif_code(0x6C, 2)
    out += struct.pack("<8f", -2.0, -2.0, -2.0, 1.0, 2.0, 2.0, 2.0, 1.0)
    # V3-16 positions (cmd 0x69)
    out += _vif_code(0x69, vertex_count)
    for i in range(vertex_count):
        out += struct.pack("<3h", i * 100, i * 200, i * 300)
    while len(out) % 4 != 0:
        out.append(0)
    # V2-16 UVs (cmd 0x65)
    out += _vif_code(0x65, vertex_count)
    for i in range(vertex_count):
        out += struct.pack("<2h", i * 100, i * 100)
    return bytes(out)


def _make_vum_with_aligned_batch() -> bytes:
    """Contract-valid VUM where a VIF batch starts at final+16 (exact compact_reference match)."""
    names_end = 116
    materials_end = 208
    target_count = 1
    pair_count = 1
    qp_begin = materials_end + target_count * 16
    metadata_end = qp_begin + pair_count * 32
    middle_begin = (metadata_end + 15) & ~15
    final_begin = middle_begin + 16  # 1 compact middle span

    batch = _make_vif_geometry_batch(vertex_count=4)
    batch_start_rel = 16
    batch_end_rel = batch_start_rel + len(batch)
    aligned_after_batch = (batch_end_rel + 15) & ~15
    ref_q_rel = aligned_after_batch + 4
    ref_p0_rel = ref_q_rel + 4
    ref_p2_rel = ref_p0_rel + 4
    ref_p3_rel = ref_p2_rel + 4  # == aligned_after_batch + 16
    primary_end = final_begin + ref_p3_rel + 16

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
    struct.pack_into("<I", vum, materials_end + 8, qp_begin)
    struct.pack_into("<I", vum, qp_begin + 4, middle_begin)
    struct.pack_into("<I", vum, qp_begin + 12, final_begin + ref_q_rel)
    p_off = qp_begin + 16
    struct.pack_into("<I", vum, p_off + 0, final_begin + ref_p0_rel)
    struct.pack_into("<I", vum, p_off + 8, final_begin + ref_p2_rel)
    struct.pack_into("<I", vum, p_off + 12, final_begin + ref_p3_rel)
    struct.pack_into("<I", vum, middle_begin + 4, final_begin + batch_start_rel)

    vum[final_begin + batch_start_rel : final_begin + batch_end_rel] = batch
    vum[primary_end:] = bytes([0xC3] * 16)
    return bytes(vum)


class AnalyzeVumBatchPairAlignmentTests(unittest.TestCase):
    def test_walk_geometry_batches_variants(self) -> None:
        # 16 NOP bytes + 1 valid batch
        payload = bytes(16) + _make_vif_geometry_batch(vertex_count=4)
        walk = avbpa.walk_geometry_batches(payload)
        self.assertEqual(walk.termination, "stream_end")
        self.assertEqual(walk.unanchored_batches, 0)
        self.assertEqual(len(walk.starts), 1)
        self.assertEqual(walk.starts[0].command_word, 16)
        self.assertEqual(walk.starts[0].unpack_data, 20)
        self.assertTrue(walk.starts[0].emitted)

        # Truncated unpack stops cleanly
        trunc_unpack = _vif_code(0x6C, 2) + bytes(8)
        walk_trunc = avbpa.walk_geometry_batches(trunc_unpack)
        self.assertEqual(walk_trunc.termination, "truncated_unpack")

        # Unknown VIF command stops cleanly
        unknown_cmd = _vif_code(0x55, 0, imm=0)
        walk_unk = avbpa.walk_geometry_batches(unknown_cmd)
        self.assertEqual(walk_unk.termination, "unknown_command")

    def test_scan_disc_nested_hog_and_loose_vum_and_privacy(self) -> None:
        vum_bytes = _make_vum_with_aligned_batch()
        inner_hog = _make_hog([("SECRET_INNER_CANARY.VUM", vum_bytes)])
        outer_hog = _make_hog([("SECRET_NESTED_CANARY.HOG", inner_hog)])

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "CANARY_DISC_ROOT_551"
            sub = root / "CANARY_SUBDIR"
            sub.mkdir(parents=True)
            (sub / "canary_pack.hog").write_bytes(outer_hog)
            (sub / "canary_loose.vum").write_bytes(vum_bytes)

            doc = avbpa.scan_disc(root)

        self.assertEqual(doc["errors"], {})
        self.assertEqual(doc["totals"]["containers_scanned"], 1)
        self.assertEqual(doc["totals"]["spans_discovered"], 2)
        self.assertEqual(doc["totals"]["spans_accepted"], 2)
        self.assertEqual(doc["totals"]["pairs"], 2)
        self.assertEqual(doc["totals"]["pairs_compact"], 2)
        self.assertEqual(doc["totals"]["batch_starts_defined"], 2)
        self.assertEqual(doc["counters"]["batch_count_equals_pair_count_spans"], 2)
        self.assertTrue(doc["hypotheses"]["h1_batch_count_equals_pair_count"]["pass"])
        self.assertEqual(doc["membership"]["command_word_in_any_reference"], 2)
        self.assertEqual(
            doc["membership"]["command_word_equals_documented_first_reference"], 2
        )
        self.assertEqual(doc["role_index_aligned"]["command_word_compact_reference_exact"], 2)

        # Strict privacy invariance: zero paths/filenames/member names in output.
        serialized = json.dumps(doc, sort_keys=True)
        for canary in ("CANARY_", "SECRET_", "canary_pack", "canary_loose"):
            self.assertNotIn(canary, serialized)

    def test_fail_closed_errors_and_reparse_rejection(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            missing = root / "does_not_exist"
            with self.assertRaises(avbpa.AnalysisError) as ctx:
                avbpa.scan_disc(missing)
            self.assertEqual(ctx.exception.category, "unsafe_input")

            # Malformed HOG + malformed loose VUM are counted in errors
            bad_root = root / "bad_tree"
            bad_root.mkdir()
            (bad_root / "broken.hog").write_bytes(b"NOT_A_HOG")
            (bad_root / "broken.vum").write_bytes(b"NOT_A_VUM")
            doc = avbpa.scan_disc(bad_root)
            self.assertEqual(doc["errors"]["container_malformed"], 1)
            self.assertEqual(doc["errors"]["vum_truncated"], 1)

            # Simulated Windows reparse root fails closed
            fake_stat = mock.MagicMock()
            fake_stat.st_mode = stat.S_IFDIR
            fake_stat.st_file_attributes = avbpa._REPARSE_ATTR
            with mock.patch("tools.analyze_vum_batch_pair_alignment.os.lstat", return_value=fake_stat):
                with self.assertRaises(avbpa.AnalysisError) as ctx_rep:
                    avbpa.scan_disc(bad_root)
            self.assertEqual(ctx_rep.exception.category, "unsafe_input")

            # Oversized loose .vum reports payload_limit consistently
            big_vum = bad_root / "oversized.vum"
            big_vum.write_bytes(b"0123456789ABCDEF")
            with self.assertRaises(avbpa.AnalysisError) as ctx_lim:
                avbpa._read_regular_file_bounded(big_vum, max_bytes=8)
            self.assertEqual(ctx_lim.exception.category, "payload_limit")

    def test_cli_main_and_output_file(self) -> None:
        vum_bytes = _make_vum_with_aligned_batch()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "cli_disc"
            root.mkdir()
            (root / "sample.vum").write_bytes(vum_bytes)
            out_json = Path(tmp) / "report.json"

            buf = io.StringIO()
            with redirect_stdout(buf):
                rc = avbpa.main([str(root), "--output", str(out_json)])
            self.assertEqual(rc, 0)
            stdout_doc = json.loads(buf.getvalue())
            file_doc = json.loads(out_json.read_text(encoding="utf-8"))
            self.assertEqual(stdout_doc, file_doc)
            self.assertEqual(file_doc["totals"]["spans_accepted"], 1)


if __name__ == "__main__":
    unittest.main()
