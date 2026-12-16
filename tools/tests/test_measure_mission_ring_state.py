from __future__ import annotations

import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from unittest import mock

TOOLS_ROOT = Path(__file__).resolve().parents[1]
if str(TOOLS_ROOT) not in sys.path:
    sys.path.insert(0, str(TOOLS_ROOT))

import measure_mission_ring_state as mrs  # noqa: E402


def quad(index: int, cx: float, cy: float, w: float, h: float, *,
         alpha: int = 0, frame: int = 0, tbp0: int = 0) -> dict:
    """A draw record shaped like the one ``gs_dump_inspect`` emits."""
    return {
        "index": index,
        "vsync_index": frame,
        "prim": "triangle_strip",
        "prim_flags": {"TME": 1, "ABE": 1},
        "vertex_count": 6,
        "screen_bbox": {
            "xmin": cx - w / 2.0, "xmax": cx + w / 2.0,
            "ymin": cy - h / 2.0, "ymax": cy + h / 2.0,
        },
        "tex0": {"TBP0": tbp0, "PSM": 19, "TW": 5, "TH": 5},
        "rgba_first": [0, 0, 0, alpha],
        "vertices": [{"rgba": [0, 0, 0, alpha]} for _ in range(6)],
    }


def synthetic_ring(highlight_node: int, *, frame: int = 0) -> dict:
    """Two band draws bracketing three markers, one of which paints a big halo."""
    draws: list[dict] = []
    idx = 0
    draws.append(quad(idx, 300.0, 240.0, 320.0, 290.0, frame=frame))
    idx += 1
    for node, (cx, cy) in enumerate([(200.0, 100.0), (300.0, 380.0), (400.0, 120.0)]):
        big_alpha = 127 if node == highlight_node else 0
        dot_alpha = 0 if node == highlight_node else 127
        draws.append(quad(idx, cx, cy, 52.0, 47.0, alpha=big_alpha, frame=frame))
        idx += 1
        draws.append(quad(idx, cx, cy, 29.0, 27.0, alpha=dot_alpha, frame=frame))
        idx += 1
    draws.append(quad(idx, 300.0, 240.0, 320.0, 290.0, frame=frame))
    idx += 1
    # Screen furniture after the ring run: a lone quad separated by a non-ring draw.
    draws.append({
        "index": idx, "vsync_index": frame, "prim": "sprite", "prim_flags": {},
        "vertex_count": 2,
        "screen_bbox": {"xmin": 0.0, "xmax": 10.0, "ymin": 0.0, "ymax": 10.0},
        "tex0": {}, "rgba_first": [0, 0, 0, 127], "vertices": [],
    })
    idx += 1
    draws.append(quad(idx, 90.0, 410.0, 33.0, 27.0, alpha=127, frame=frame))
    return {"draws": draws}


def synthetic_inspect_result(highlight_node: int | None) -> dict:
    base = synthetic_ring(highlight_node if highlight_node is not None else -1)
    if highlight_node is None:
        # Leave node 1 with no opaque passes at all (Personnel-like signature).
        for d in base["draws"]:
            if d["index"] in (3, 4):
                d["rgba_first"][3] = 0
                for v in d["vertices"]:
                    v["rgba"][3] = 0
    return {
        "container": {"packet_count": 42},
        "draw_call_count": len(base["draws"]),
        "prim_histogram": {"triangle_strip": len(base["draws"]) - 1, "sprite": 1},
        "vsync_draw_marks": [0],
        "priv_regs": {"DISP0": {"width": 640, "height": 448}},
        "draws": base["draws"],
    }


class ExtractRingTest(unittest.TestCase):
    def test_separates_band_markers_and_trailing_furniture(self) -> None:
        ring = mrs.extract_ring(synthetic_ring(1), None, 120.0)
        self.assertEqual(ring["band_quads"], 2)
        self.assertEqual(ring["marker_quads"], 6)
        self.assertEqual(len(ring["nodes"]), 3)
        # Draws 0-7 are the ring run; draw 8 is a sprite, so the button-glyph quad
        # at draw 9 falls outside it.
        self.assertEqual(ring["ring_draw_span"], [0, 7])
        self.assertEqual(ring["excluded_outside_span"], [9])

    def test_reports_the_smallest_quad_centre_as_the_node_position(self) -> None:
        ring = mrs.extract_ring(synthetic_ring(1), None, 120.0)
        self.assertEqual(
            [(n["cx"], n["cy"]) for n in ring["nodes"]],
            [(200.0, 100.0), (300.0, 380.0), (400.0, 120.0)],
        )
        self.assertEqual([n["w"] for n in ring["nodes"]], [29.0, 29.0, 29.0])
        self.assertEqual([n["largest_w"] for n in ring["nodes"]], [52.0, 52.0, 52.0])

    def test_highlight_is_the_node_whose_opaque_pass_is_not_its_dot(self) -> None:
        for expected in (0, 1, 2):
            with self.subTest(highlight=expected):
                summary = {"ring": mrs.extract_ring(synthetic_ring(expected), None, 120.0)}
                self.assertEqual([n["node"] for n in mrs.highlight_of(summary)], [expected])
                ratios = [n["opaque_area_ratio"] for n in summary["ring"]["nodes"]]
                self.assertGreater(ratios[expected], mrs.HIGHLIGHT_AREA_RATIO)
                for i, r in enumerate(ratios):
                    if i != expected:
                        self.assertEqual(r, 1.0)

    def test_band_modal_box_ignores_an_unrelated_wide_quad(self) -> None:
        result = synthetic_ring(1)
        # A wide backdrop far from the band must not be counted as band art.
        result["draws"].insert(0, quad(-1, 300.0, 240.0, 700.0, 510.0))
        for i, d in enumerate(result["draws"]):
            d["index"] = i
        ring = mrs.extract_ring(result, None, 120.0)
        self.assertEqual(ring["band_quads"], 2)
        self.assertEqual(ring["band_modal"]["count"], 2)

    def test_a_close_pass_merges_two_markers_at_the_default_radius(self) -> None:
        result = synthetic_ring(1)
        # An extra quad 4 px from node 0 joins it; 2 px of separation is under 8 px.
        result["draws"].insert(1, quad(-1, 204.0, 100.0, 43.0, 37.0))
        for i, d in enumerate(result["draws"]):
            d["index"] = i
        self.assertEqual(len(mrs.extract_ring(result, None, 120.0)["nodes"]), 3)
        self.assertEqual(
            len(mrs.extract_ring(result, None, 120.0, cluster_radius=1.0)["nodes"]), 4)

    def test_empty_draws_and_missing_frame_return_empty_ring(self) -> None:
        empty = mrs.extract_ring({"draws": []}, None, 120.0)
        self.assertEqual(empty["nodes"], [])
        self.assertEqual(empty["frame_draw_count"], 0)
        self.assertEqual(empty["ring_draw_span"], [-1, -1])

        absent_frame = mrs.extract_ring(synthetic_ring(1, frame=0), 99, 120.0)
        self.assertEqual(absent_frame["frame"], 99)
        self.assertEqual(absent_frame["nodes"], [])
        self.assertEqual(absent_frame["frame_draw_count"], 0)

    def test_degenerate_zero_area_quad_does_not_divide_by_zero(self) -> None:
        draws = [
            quad(0, 300.0, 240.0, 320.0, 290.0),
            quad(1, 200.0, 100.0, 0.0, 27.0, alpha=127),
            quad(2, 200.0, 100.0, 52.0, 47.0, alpha=127),
            quad(3, 300.0, 240.0, 320.0, 290.0),
        ]
        ring = mrs.extract_ring({"draws": draws}, None, 120.0)
        self.assertEqual(len(ring["nodes"]), 1)
        self.assertEqual(ring["nodes"][0]["opaque_area_ratio"], 0.0)
        self.assertFalse(ring["nodes"][0]["highlighted"])

    def test_invalid_extraction_parameters_are_rejected(self) -> None:
        ring = synthetic_ring(1)
        for args in (
            (ring, None, 0.0, 8.0),
            (ring, None, -5.0, 8.0),
            (ring, None, float("nan"), 8.0),
            (ring, None, 120.0, -1.0),
            (ring, None, 120.0, float("inf")),
            (ring, -1, 120.0, 8.0),
        ):
            with self.subTest(args=args[1:]):
                with self.assertRaises(ValueError):
                    mrs.extract_ring(*args)


class MatchNodesTest(unittest.TestCase):
    def _summary(self, highlight: int) -> dict:
        return {"slot": f"h{highlight}", "ring": mrs.extract_ring(
            synthetic_ring(highlight), None, 120.0)}

    def test_pairs_by_ordinal_and_reports_zero_movement(self) -> None:
        cmp = mrs.match_nodes(self._summary(1), self._summary(2))
        self.assertEqual(cmp["paired"], 3)
        self.assertEqual(cmp["exact_zero"], 3)
        self.assertEqual(cmp["max_dist"], 0.0)
        self.assertEqual(cmp["a_highlight"], [1])
        self.assertEqual(cmp["b_highlight"], [2])

    def test_reports_movement_when_a_marker_actually_moves(self) -> None:
        moved = synthetic_ring(1)
        for d in moved["draws"][1:3]:
            d["screen_bbox"]["xmin"] += 10.0
            d["screen_bbox"]["xmax"] += 10.0
        cmp = mrs.match_nodes(
            self._summary(1), {"slot": "moved", "ring": mrs.extract_ring(moved, None, 120.0)})
        self.assertEqual(cmp["exact_zero"], 2)
        self.assertAlmostEqual(cmp["max_dist"], 10.0)


class DiscoveryAndCliTest(unittest.TestCase):
    def test_dumps_under_filters_extensions_and_skips_links(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            slot = root / "slot08"
            slot.mkdir()
            kept_gs = slot / "a.gs"
            kept_zst = slot / "b.gs.zst"
            kept_xz = slot / "c.gs.xz"
            ignored_png = slot / "preview.png"
            for path in (kept_gs, kept_zst, kept_xz, ignored_png):
                path.write_bytes(b"synthetic")

            outside = root / "outside"
            outside.mkdir()
            (outside / "escaped.gs").write_bytes(b"synthetic")
            link = slot / "linked"
            created_link = False
            if os.name == "nt":
                proc = subprocess.run(
                    ["cmd", "/c", "mklink", "/J", str(link), str(outside)],
                    capture_output=True,
                    check=False,
                )
                created_link = proc.returncode == 0
            else:
                os.symlink(outside, link, target_is_directory=True)
                created_link = True

            try:
                found = mrs._dumps_under(slot)
                self.assertEqual(found, [kept_gs, kept_zst, kept_xz])
            finally:
                if created_link:
                    if os.name == "nt":
                        os.rmdir(link)
                    else:
                        os.unlink(link)

    def test_cli_end_to_end_with_mocked_inspector_and_json_output(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dump_a = root / "slot08" / "capture.gs.zst"
            dump_b = root / "slot06" / "capture.gs.zst"
            dump_a.parent.mkdir()
            dump_b.parent.mkdir()
            dump_a.write_bytes(b"a")
            dump_b.write_bytes(b"b")
            out_json = root / "out" / "ring.json"

            def fake_inspect(path: Path) -> dict:
                if path == dump_a:
                    return synthetic_inspect_result(1)
                return synthetic_inspect_result(None)

            stdout = io.StringIO()
            stderr = io.StringIO()
            with mock.patch.object(mrs, "_inspect_dump", side_effect=fake_inspect):
                with redirect_stdout(stdout), redirect_stderr(stderr):
                    rc = mrs.main([str(dump_a), str(dump_b), "--nodes", "--json", str(out_json)])

            self.assertEqual(rc, 0)
            self.assertEqual(stderr.getvalue(), "")
            self.assertIn("HIGHLIGHT: node 1", stdout.getvalue())
            self.assertIn("HIGHLIGHT: none", stdout.getvalue())
            self.assertIn("nodes with no opaque pass at all: [1]", stdout.getvalue())
            doc = json.loads(out_json.read_text(encoding="utf-8"))
            self.assertEqual(len(doc["dumps"]), 2)
            self.assertEqual(doc["dumps"][0]["dump"], "capture.gs.zst")
            self.assertEqual(doc["dumps"][0]["slot"], "slot08")

    def test_cli_rejects_empty_target_and_invalid_numeric_flags(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            stdout = io.StringIO()
            stderr = io.StringIO()
            with redirect_stdout(stdout), redirect_stderr(stderr):
                rc = mrs.main([tmp])
            self.assertEqual(rc, 2)
            self.assertIn("no dumps found", stderr.getvalue())

            for bad_args in (
                [tmp, "--band-min-width", "0"],
                [tmp, "--cluster-radius", "-1"],
                [tmp, "--frame", "-2"],
            ):
                with self.subTest(bad_args=bad_args):
                    err = io.StringIO()
                    with redirect_stderr(err):
                        self.assertEqual(mrs.main(bad_args), 2)

    def test_cli_rejects_json_output_through_link_or_reparse_point(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dump = root / "slot08" / "capture.gs.zst"
            dump.parent.mkdir()
            dump.write_bytes(b"a")

            real_out = root / "real_out"
            real_out.mkdir()
            link_out = root / "link_out"
            if os.name == "nt":
                proc = subprocess.run(
                    ["cmd", "/c", "mklink", "/J", str(link_out), str(real_out)],
                    capture_output=True,
                    check=False,
                )
                if proc.returncode != 0:
                    self.skipTest("cannot create directory junction")
            else:
                os.symlink(real_out, link_out, target_is_directory=True)

            try:
                stdout = io.StringIO()
                stderr = io.StringIO()
                with mock.patch.object(
                    mrs, "_inspect_dump", return_value=synthetic_inspect_result(1)
                ):
                    with redirect_stdout(stdout), redirect_stderr(stderr):
                        rc = mrs.main([str(dump), "--json", str(link_out / "ring.json")])
                self.assertEqual(rc, 2)
                self.assertIn("symlink or reparse point", stderr.getvalue())
                self.assertEqual(list(real_out.iterdir()), [])
            finally:
                if os.name == "nt":
                    os.rmdir(link_out)
                else:
                    os.unlink(link_out)


if __name__ == "__main__":
    unittest.main()
