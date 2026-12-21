#!/usr/bin/env python3
"""Clean-room PCSX2 GS-dump vs OpenOmega native-level frame parity comparator.

Compares hardware PS2 GS register/geometry statistics parsed from a PCSX2 GS dump
(.gs / .gs.xz / .gs.zst) against an OpenOmega native-level smoke report JSON
(emitted by tools/launch_openomega_smoke.py --mode native-level) and optional
reference/native PNG captures.

Privacy & Clean-Room Guarantee:
- Reads owner-provided inputs strictly read-only at runtime.
- Never writes, prints, or retains private paths, filenames, raw pixel data,
  texture payloads, or screenshots. Emits aggregate structural and statistical
  metrics only.
- Stdlib-only (includes a bounded pure-Python PNG decoder supporting RGB/RGBA
  and standard PNG filter modes 0..4).
"""

from __future__ import annotations

import argparse
import collections
import json
import math
import os
import stat
import struct
import sys
import zlib
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Any

if __package__:
    from . import gs_dump_inspect as gdi
else:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import gs_dump_inspect as gdi


SCHEMA_VERSION = 1
MAX_PNG_BYTES = 32 * 1024 * 1024
MAX_JSON_BYTES = 8 * 1024 * 1024
MAX_IMAGE_DIM = 4096
HISTOGRAM_BINS = 16
_REPARSE_ATTR = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)


class ParityError(ValueError):
    """Fail-closed error raised on invalid inputs or unsafe paths."""


def _check_no_symlink_or_reparse_ancestors(path: Path) -> Path:
    anchored = Path(os.path.abspath(os.fspath(path)))
    cur = anchored
    checked: set[Path] = set()
    while cur not in checked:
        checked.add(cur)
        try:
            info = os.lstat(cur)
        except FileNotFoundError:
            info = None
        if info is not None and (
            stat.S_ISLNK(info.st_mode)
            or bool((getattr(info, "st_file_attributes", 0) or 0) & _REPARSE_ATTR)
        ):
            raise ParityError("symbolic links and reparse points are rejected")
        parent = cur.parent
        if parent == cur:
            break
        cur = parent
    return anchored


def _ensure_regular_no_symlink(path: Path, *, max_bytes: int) -> Path:
    anchored = _check_no_symlink_or_reparse_ancestors(path)
    info = os.lstat(anchored)
    if not stat.S_ISREG(info.st_mode):
        raise ParityError("input path is not a regular file")
    if info.st_size > max_bytes:
        raise ParityError(f"input file exceeds safety limit ({max_bytes} bytes)")
    return anchored


def _read_regular_bounded(path: Path, *, max_bytes: int) -> bytes:
    safe_path = _ensure_regular_no_symlink(path, max_bytes=max_bytes)
    with safe_path.open("rb") as handle:
        data = handle.read(max_bytes + 1)
    if len(data) > max_bytes:
        raise ParityError(f"input file exceeds safety limit ({max_bytes} bytes)")
    return data


def _write_output_safe(out_path: Path, text: str) -> None:
    anchored = _check_no_symlink_or_reparse_ancestors(out_path)
    try:
        out_info = os.lstat(anchored)
    except FileNotFoundError:
        out_info = None
    if out_info is not None and (
        stat.S_ISLNK(out_info.st_mode)
        or bool((getattr(out_info, "st_file_attributes", 0) or 0) & _REPARSE_ATTR)
        or stat.S_ISDIR(out_info.st_mode)
    ):
        raise ParityError("output path must not be a symlink, reparse point, or directory")
    anchored.parent.mkdir(parents=True, exist_ok=True)
    _check_no_symlink_or_reparse_ancestors(anchored)
    anchored.write_text(text, encoding="utf-8")


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def decode_png_rgb_metrics(path: Path) -> dict[str, Any]:
    """Decode a bounded 8-bit RGB/RGBA PNG and return aggregate visual statistics only."""
    raw = _read_regular_bounded(path, max_bytes=MAX_PNG_BYTES)
    if len(raw) < 33 or raw[:8] != b"\x89PNG\r\n\x1a\n":
        raise ParityError("invalid PNG signature")

    pos = 8
    width = height = 0
    bit_depth = color_type = 0
    idat_parts: list[bytes] = []
    saw_ihdr = False
    saw_iend = False

    while pos + 12 <= len(raw):
        length, ctype = struct.unpack_from(">I4s", raw, pos)
        pos += 8
        if pos + length + 4 > len(raw):
            raise ParityError("truncated PNG chunk")
        chunk = raw[pos : pos + length]
        pos += length + 4  # skip CRC
        if ctype == b"IHDR":
            if length != 13:
                raise ParityError("malformed IHDR chunk")
            width, height, bit_depth, color_type, comp, filt, interlace = struct.unpack(
                ">IIBBBBB", chunk
            )
            if (
                width <= 0
                or height <= 0
                or width > MAX_IMAGE_DIM
                or height > MAX_IMAGE_DIM
                or bit_depth != 8
                or color_type not in (2, 6)
                or comp != 0
                or filt != 0
                or interlace != 0
            ):
                raise ParityError("unsupported PNG format (expected non-interlaced 8-bit RGB/RGBA)")
            saw_ihdr = True
        elif ctype == b"IDAT":
            idat_parts.append(chunk)
        elif ctype == b"IEND":
            saw_iend = True
            break

    if not saw_ihdr or not saw_iend or not idat_parts:
        raise ParityError("incomplete PNG stream")

    bpp = 3 if color_type == 2 else 4
    stride = width * bpp
    expected_bytes = height * (1 + stride)
    decompressor = zlib.decompressobj()
    inflated = decompressor.decompress(b"".join(idat_parts), expected_bytes + 1)
    if len(inflated) != expected_bytes:
        raise ParityError("PNG scanline length mismatch")

    prev_row = bytearray(stride)
    luma_hist = [0] * HISTOGRAM_BINS
    sum_r = sum_g = sum_b = 0.0
    sum_luma = 0.0
    sum_luma_sq = 0.0
    non_black = 0
    edge_sum = 0.0
    edge_samples = 0

    prev_luma_row: list[float] | None = None
    in_off = 0
    for _y in range(height):
        filt = inflated[in_off]
        in_off += 1
        row = bytearray(inflated[in_off : in_off + stride])
        in_off += stride
        if filt == 0:
            pass
        elif filt == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif filt == 2:
            for i in range(stride):
                row[i] = (row[i] + prev_row[i]) & 0xFF
        elif filt == 3:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((left + prev_row[i]) >> 1)) & 0xFF
        elif filt == 4:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                up = prev_row[i]
                up_left = prev_row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + _paeth(left, up, up_left)) & 0xFF
        else:
            raise ParityError(f"unsupported PNG filter type {filt}")

        cur_luma_row = [0.0] * width
        for x in range(width):
            base = x * bpp
            r = row[base]
            g = row[base + 1]
            b = row[base + 2]
            sum_r += r
            sum_g += g
            sum_b += b
            luma = 0.2126 * r + 0.7152 * g + 0.0722 * b
            cur_luma_row[x] = luma
            sum_luma += luma
            sum_luma_sq += luma * luma
            if r > 8 or g > 8 or b > 8:
                non_black += 1
            b_idx = min(HISTOGRAM_BINS - 1, int(luma * HISTOGRAM_BINS / 256.0))
            luma_hist[b_idx] += 1
            if x > 0:
                edge_sum += abs(luma - cur_luma_row[x - 1])
                edge_samples += 1
            if prev_luma_row is not None:
                edge_sum += abs(luma - prev_luma_row[x])
                edge_samples += 1

        prev_row = row
        prev_luma_row = cur_luma_row

    total_pixels = float(width * height)
    mean_luma = sum_luma / total_pixels
    variance = max(0.0, (sum_luma_sq / total_pixels) - mean_luma * mean_luma)
    hist_norm = [round(c / total_pixels, 6) for c in luma_hist]
    return {
        "width": width,
        "height": height,
        "aspect_ratio": round(width / height, 5),
        "mean_rgb": [
            round(sum_r / total_pixels, 3),
            round(sum_g / total_pixels, 3),
            round(sum_b / total_pixels, 3),
        ],
        "luma_mean": round(mean_luma, 3),
        "luma_stddev": round(math.sqrt(variance), 3),
        "non_black_ratio": round(non_black / total_pixels, 5),
        "mean_edge_gradient": round(edge_sum / max(1, edge_samples), 4),
        "luma_histogram_16": hist_norm,
    }


def summarize_gs_dump(dump_path: Path) -> dict[str, Any]:
    """Parse a PCSX2 GS dump and return privacy-safe aggregate hardware GS state metrics."""
    _ensure_regular_no_symlink(dump_path, max_bytes=gdi.MAX_COMPRESSED_BYTES)
    buf, decomp = gdi.load_dump_bytes(dump_path)
    container = gdi.parse_container(buf)

    class _WindingTrackingGS(gdi.GSStateMachine):
        def __init__(self) -> None:
            super().__init__()
            self.strip_parity = 0
            self.winding_pos = 0
            self.winding_neg = 0
            self.winding_zero = 0

        def write_reg(self, addr: int, value: int) -> None:
            if addr == gdi.REG_PRIM:
                self.strip_parity = 0
            super().write_reg(addr, value)

        def kick(self, x: int, y: int, z: int, f: int, adc: int) -> None:
            p = self.prim["PRIM"]
            if adc and p == 4:
                self.strip_parity = 0
            before = 0 if (self.dirty and self.queue) else len(self.queue)
            super().kick(x, y, z, f, adc)
            if p in (3, 4, 5) and len(self.queue) == before + 3:
                v0, v1, v2 = self.queue[-3], self.queue[-2], self.queue[-1]
                if p == 4 and (self.strip_parity & 1):
                    v1, v2 = v2, v1
                area = (v1.x - v0.x) * (v2.y - v0.y) - (v2.x - v0.x) * (v1.y - v0.y)
                if area > 0:
                    self.winding_pos += 1
                elif area < 0:
                    self.winding_neg += 1
                else:
                    self.winding_zero += 1
                if p == 4:
                    self.strip_parity ^= 1

    sm = _WindingTrackingGS()
    stats = {"giftags": 0, "image_qwords": 0}
    for pkt in container.packets:
        sm.packet_index = pkt.index
        if pkt.kind == gdi.PACKET_TRANSFER:
            gdi.process_transfer(sm, container.data, pkt.offset, pkt.length, stats)
        elif pkt.kind == gdi.PACKET_VSYNC:
            sm.flush("vsync")
            sm.vsync_index += 1
        elif pkt.kind == gdi.PACKET_READFIFO2:
            sm.flush("readfifo2")
    sm.flush("eof")

    priv = gdi.decode_priv_regs(container.regs_data)
    d0 = priv["DISP0"]["DISPLAY"]

    draws_3d = 0
    draws_2d_sprite = 0
    textured_3d = 0
    modulate_3d = 0
    repeat_clamp_3d = 0
    linear_mag_3d = 0
    fog_enabled_3d = 0
    alpha_blend_3d = 0
    additive_3d = 0
    subtractive_3d = 0
    reverse_z_3d = 0
    cutout_aref_hist: collections.Counter[int] = collections.Counter()
    fogcol_hist: collections.Counter[tuple[int, int, int]] = collections.Counter()
    verts_3d = 0
    verts_over_128 = 0
    z_min = 1 << 32
    z_max = 0

    for d in sm.draws:
        p = d.prim["PRIM"]
        if p == 6:
            draws_2d_sprite += 1
            continue
        if p not in (3, 4, 5):
            continue
        draws_3d += 1
        t = gdi.decode_test(d.ctx.test)
        if t["ZTE"] and t["ZTST"] in (2, 3):
            reverse_z_3d += 1
        if t["ATE"] and t["ATST"] in (5, 6):
            cutout_aref_hist[t["AREF"]] += 1
        if d.prim["TME"]:
            textured_3d += 1
            t0 = gdi.decode_tex0(d.ctx.tex0)
            if t0["TFX"] == 0:
                modulate_3d += 1
            cl = gdi.decode_clamp(d.ctx.clamp)
            if cl["WMS"] == 0 and cl["WMT"] == 0:
                repeat_clamp_3d += 1
            t1 = gdi.decode_tex1(d.ctx.tex1)
            if t1["MMAG"] == 1:
                linear_mag_3d += 1
        if d.prim["FGE"]:
            fog_enabled_3d += 1
            fc = gdi.decode_fogcol(d.fogcol)
            fogcol_hist[(fc[0], fc[1], fc[2])] += 1
        if d.prim["ABE"]:
            alpha_blend_3d += 1
            al = gdi.decode_alpha(d.ctx.alpha)
            if al["A"] == 0 and al["B"] == 2 and al["D"] == 1:
                additive_3d += 1
            elif al["A"] == 2 and al["B"] == 0 and al["D"] == 1:
                subtractive_3d += 1
        for v in d.vertices:
            verts_3d += 1
            if v.r > 128 or v.g > 128 or v.b > 128:
                verts_over_128 += 1
            if v.z < z_min:
                z_min = v.z
            if v.z > z_max:
                z_max = v.z

    total_wound = sm.winding_pos + sm.winding_neg
    winding_balance = (
        min(sm.winding_pos, sm.winding_neg) / max(1, total_wound)
        if total_wound > 0
        else 0.0
    )

    return {
        "decompression": decomp,
        "display_width": d0["width_px"],
        "display_height": d0["height_px"],
        "vsync_count": sm.vsync_index,
        "total_draws": len(sm.draws),
        "draws_3d": draws_3d,
        "draws_2d_sprite": draws_2d_sprite,
        "textured_3d_draws": textured_3d,
        "modulate_fraction": round(modulate_3d / max(1, textured_3d), 5),
        "repeat_address_fraction": round(repeat_clamp_3d / max(1, textured_3d), 5),
        "linear_mag_fraction": round(linear_mag_3d / max(1, textured_3d), 5),
        "reverse_z_fraction": round(reverse_z_3d / max(1, draws_3d), 5),
        "fog_enabled_3d_draws": fog_enabled_3d,
        "alpha_blend_3d_draws": alpha_blend_3d,
        "additive_3d_draws": additive_3d,
        "subtractive_3d_draws": subtractive_3d,
        "cutout_aref_histogram": {str(k): v for k, v in sorted(cutout_aref_hist.items())},
        "fogcol_top_rgb": [list(rgb) for rgb, _ in fogcol_hist.most_common(3)],
        "vertices_3d": verts_3d,
        "overbright_gt128_vertices": verts_over_128,
        "overbright_gt128_fraction": round(verts_over_128 / max(1, verts_3d), 5),
        "z_range": [z_min, z_max] if verts_3d > 0 else [0, 0],
        "winding_screen_cw": sm.winding_pos,
        "winding_screen_ccw": sm.winding_neg,
        "winding_degenerate": sm.winding_zero,
        "requires_no_backface_cull": winding_balance >= 0.15,
    }


def _histogram_similarity(h1: list[float], h2: list[float]) -> dict[str, float]:
    bhattacharyya = sum(math.sqrt(max(0.0, a) * max(0.0, b)) for a, b in zip(h1, h2))
    l1_dist = sum(abs(a - b) for a, b in zip(h1, h2))
    return {
        "bhattacharyya": round(min(1.0, bhattacharyya), 5),
        "l1_distance": round(l1_dist, 5),
    }


@dataclass(frozen=True)
class ParityCheck:
    name: str
    passed: bool
    detail: str


def _validate_similarity_threshold(minimum: float | None, have_pair: bool) -> None:
    if minimum is None:
        return
    if not math.isfinite(minimum) or not 0.0 <= minimum <= 1.0:
        raise ParityError("minimum histogram similarity must be finite and in [0, 1]")
    if not have_pair:
        raise ParityError("minimum histogram similarity requires both PNG captures")


def compare_frame_parity(
    gs_summary: dict[str, Any],
    native_report: dict[str, Any] | None = None,
    gs_image_metrics: dict[str, Any] | None = None,
    native_image_metrics: dict[str, Any] | None = None,
    *,
    min_histogram_similarity: float | None = None,
) -> dict[str, Any]:
    """Compare GS and native metrics, optionally gating on the reported histogram score."""
    _validate_similarity_threshold(
        min_histogram_similarity, gs_image_metrics is not None and native_image_metrics is not None
    )
    checks: list[ParityCheck] = []

    checks.append(
        ParityCheck(
            name="gs_has_3d_draws",
            passed=gs_summary["draws_3d"] > 0 and gs_summary["textured_3d_draws"] > 0,
            detail=f"draws_3d={gs_summary['draws_3d']} textured={gs_summary['textured_3d_draws']}",
        )
    )
    checks.append(
        ParityCheck(
            name="gs_modulate_combiner_dominant",
            passed=gs_summary["modulate_fraction"] >= 0.95,
            detail=f"modulate_fraction={gs_summary['modulate_fraction']}",
        )
    )
    checks.append(
        ParityCheck(
            name="gs_repeat_linear_sampler_dominant",
            passed=gs_summary["repeat_address_fraction"] >= 0.90
            and gs_summary["linear_mag_fraction"] >= 0.90,
            detail=(
                f"repeat={gs_summary['repeat_address_fraction']} "
                f"linear_mag={gs_summary['linear_mag_fraction']}"
            ),
        )
    )

    native_summary: dict[str, Any] | None = None
    if native_report is not None:
        results = native_report.get("modes")
        if not isinstance(results, list):
            results = native_report.get("results")
        mode_entry = None
        if isinstance(results, list):
            for entry in results:
                if isinstance(entry, dict) and entry.get("mode") == "native-level":
                    mode_entry = entry
                    break
        elif isinstance(native_report, dict) and native_report.get("mode") == "native-level":
            mode_entry = native_report

        if mode_entry is None:
            raise ParityError("native smoke report contains no native-level result")

        scene = mode_entry.get("scene") if isinstance(mode_entry.get("scene"), dict) else {}
        native_w = int(mode_entry.get("width", 0))
        native_h = int(mode_entry.get("height", 0))
        native_summary = {
            "ok": bool(mode_entry.get("ok", False)),
            "width": native_w,
            "height": native_h,
            "distinct_colors": int(mode_entry.get("distinct_colors", 0)),
            "luma_stddev": float(mode_entry.get("luma_stddev", 0.0)),
            "non_uniform_ok": bool(mode_entry.get("non_uniform_ok", False)),
            "environment_meshes": int(scene.get("environment_meshes", 0)),
            "textures": int(scene.get("textures", 0)),
            "vertex_lit": bool(scene.get("vertex_lit", False)),
            "world_distinct_colors": int(mode_entry.get("world_distinct_colors", 0)),
            "world_luma_stddev": float(mode_entry.get("world_luma_stddev", 0.0)),
        }
        checks.append(
            ParityCheck(
                name="native_resolution_matches_gs_disp0",
                passed=(
                    native_w == gs_summary["display_width"]
                    and native_h == gs_summary["display_height"]
                ),
                detail=(
                    f"native={native_w}x{native_h} "
                    f"gs_disp0={gs_summary['display_width']}x{gs_summary['display_height']}"
                ),
            )
        )
        checks.append(
            ParityCheck(
                name="native_level_textured_and_vertex_lit",
                passed=(
                    native_summary["ok"]
                    and native_summary["non_uniform_ok"]
                    and native_summary["textures"] > 0
                    and native_summary["vertex_lit"]
                ),
                detail=(
                    f"ok={native_summary['ok']} textures={native_summary['textures']} "
                    f"vertex_lit={native_summary['vertex_lit']}"
                ),
            )
        )

    image_comparison: dict[str, Any] | None = None
    if gs_image_metrics is not None and native_image_metrics is not None:
        sim = _histogram_similarity(
            gs_image_metrics["luma_histogram_16"],
            native_image_metrics["luma_histogram_16"],
        )
        luma_delta = abs(gs_image_metrics["luma_mean"] - native_image_metrics["luma_mean"])
        aspect_delta = abs(
            gs_image_metrics["aspect_ratio"] - native_image_metrics["aspect_ratio"]
        )
        image_comparison = {
            "gs_reference": gs_image_metrics,
            "native_capture": native_image_metrics,
            "luma_mean_abs_delta": round(luma_delta, 3),
            "aspect_ratio_abs_delta": round(aspect_delta, 5),
            "luma_histogram_similarity": sim,
        }
        checks.append(
            ParityCheck(
                name="capture_non_blank_both",
                passed=(
                    gs_image_metrics["non_black_ratio"] >= 0.05
                    and native_image_metrics["non_black_ratio"] >= 0.05
                    and gs_image_metrics["luma_stddev"] >= 5.0
                    and native_image_metrics["luma_stddev"] >= 5.0
                ),
                detail=(
                    f"gs_non_black={gs_image_metrics['non_black_ratio']} "
                    f"native_non_black={native_image_metrics['non_black_ratio']} "
                    f"gs_stddev={gs_image_metrics['luma_stddev']} "
                    f"native_stddev={native_image_metrics['luma_stddev']}"
                ),
            )
        )

        if min_histogram_similarity is not None:
            checks.append(
                ParityCheck(
                    name="capture_histogram_similarity_bhattacharyya",
                    passed=sim["bhattacharyya"] >= min_histogram_similarity,
                    detail=(
                        f"bhattacharyya={sim['bhattacharyya']} "
                        f"minimum={min_histogram_similarity}"
                    ),
                )
            )

    all_passed = all(c.passed for c in checks)
    return {
        "schema": "openomega-pcsx2-frame-parity-v1",
        "schema_version": SCHEMA_VERSION,
        "privacy": "aggregate-metrics-only-no-paths-or-pixels",
        "all_checks_passed": all_passed,
        "gs_hardware_summary": gs_summary,
        "native_smoke_summary": native_summary,
        "image_statistics_comparison": image_comparison,
        "checks": [asdict(c) for c in checks],
    }


def _load_json_bounded(path: Path) -> dict[str, Any]:
    raw = _read_regular_bounded(path, max_bytes=MAX_JSON_BYTES)
    data = json.loads(raw.decode("utf-8"))
    if not isinstance(data, dict):
        raise ParityError("JSON input must be an object")
    return data


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--gs-dump", type=Path, required=True, help="PCSX2 .gs/.gs.xz/.gs.zst dump")
    parser.add_argument(
        "--native-report",
        type=Path,
        default=None,
        help="Optional launch_openomega_smoke.py JSON report for --mode native-level",
    )
    parser.add_argument(
        "--gs-png",
        type=Path,
        default=None,
        help="Optional PCSX2 reference PNG for aggregate luminance/histogram stats",
    )
    parser.add_argument(
        "--native-png",
        type=Path,
        default=None,
        help="Optional OpenOmega native-level PNG for aggregate luminance/histogram stats",
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=None,
        help="Optional output JSON file (defaults to stdout)",
    )
    parser.add_argument(
        "--fail-on-mismatch",
        action="store_true",
        help="Return exit code 2 if any parity check fails",
    )
    parser.add_argument(
        "--min-histogram-similarity",
        type=float,
        default=None,
        help="Minimum Bhattacharyya histogram similarity in [0, 1], requiring both PNGs",
    )
    args = parser.parse_args(argv)

    if (args.gs_png is None) != (args.native_png is None):
        raise ParityError("--gs-png and --native-png must either both be provided or both omitted")

    _validate_similarity_threshold(args.min_histogram_similarity, args.gs_png is not None)

    gs_summary = summarize_gs_dump(args.gs_dump)
    native_report = _load_json_bounded(args.native_report) if args.native_report else None
    gs_img = decode_png_rgb_metrics(args.gs_png) if args.gs_png else None
    native_img = decode_png_rgb_metrics(args.native_png) if args.native_png else None

    report = compare_frame_parity(
        gs_summary, native_report, gs_img, native_img,
        min_histogram_similarity=args.min_histogram_similarity,
    )
    encoded = json.dumps(report, indent=2) + "\n"
    if args.out is not None:
        _write_output_safe(args.out, encoded)
    else:
        sys.stdout.write(encoded)

    if args.fail_on_mismatch and not report["all_checks_passed"]:
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
