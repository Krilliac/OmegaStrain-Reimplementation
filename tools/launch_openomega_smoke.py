#!/usr/bin/env python3
"""Turnkey visual game-launch smoke harness for OpenOmega.

Launches a supplied ``openomega.exe`` in an isolated temporary ``LOCALAPPDATA``
across selectable modes (``menu``, ``sandbox``, ``cooked-sandbox``, ``native-level``), captures
the ``--screenshot-frame=N --frames=M`` BMP output, verifies exit code 0 and
non-blank/non-uniform pixel variance, converts BMP -> PNG via stdlib ``zlib``
and ``struct`` into ``--out-dir``, and prints a clean JSON summary.

Zero hardcoded user/drive paths; enforces ancestor-chain symlink/reparse-point
checks on inputs and output directories.
"""

from __future__ import annotations

import argparse
import json
import math
import os
import re
import stat
import struct
import subprocess
import sys
import tempfile
import zlib
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Sequence

SUPPORTED_MODES: tuple[str, ...] = (
    "menu",
    "sandbox",
    "cooked-sandbox",
    "native-level",
    "native-play",
)
SUPPORTED_PRESETS: tuple[str, ...] = ("ps2-classic", "enhanced-pc")
SUPPORTED_UI_STYLES: tuple[str, ...] = ("custom-ipca", "vanilla-disc")
DEFAULT_FRAMES = 4
DEFAULT_SCREENSHOT_FRAME = 3
DEFAULT_TIMEOUT_SECONDS = 30.0
MAX_TIMEOUT_SECONDS = 120.0
MAX_BMP_BYTES = 64 * 1024 * 1024
MAX_IMAGE_DIM = 8192
MAX_DIAGNOSTIC_SUMMARY_BYTES = 16 * 1024
DIAGNOSTIC_SUMMARY_PREFIX = "OpenOmega diagnostic summary: "
FILE_ATTRIBUTE_REPARSE_POINT = 0x0400


class SmokeHarnessError(Exception):
    """Fail-closed error raised by path, subprocess, or image validation."""


@dataclass(frozen=True)
class FrameMetrics:
    width: int
    height: int
    distinct_colors: int
    luma_mean: float
    luma_stddev: float
    non_uniform_ok: bool


@dataclass(frozen=True)
class ModeSmokeResult:
    mode: str
    ok: bool
    exit_code: int | None
    width: int
    height: int
    distinct_colors: int
    luma_stddev: float
    non_uniform_ok: bool
    png_name: str | None
    png_bytes: int
    errors: list[str]
    diagnostic: dict[str, object] | None = field(default=None, kw_only=True)


@dataclass(frozen=True)
class NativeLevelSmokeResult(ModeSmokeResult):
    """Owned categorical result for one explicitly requested native level."""

    level: str | None


@dataclass(frozen=True)
class NativeLevelEvidenceResult(NativeLevelSmokeResult):
    """Validated counts describe this diagnostic launch, not geometry completeness.

    World colors use the same 256-color saturation as the full-frame metric.
    Failed launches retain the earlier categorical result schema.
    """

    scene: dict[str, object]
    world_distinct_colors: int
    world_luma_stddev: float


def _checked_level(level: str | None) -> str:
    """Pure, reentrant validation before a level becomes an argument or filename."""
    if level is None or re.fullmatch(r"[A-Za-z0-9]{1,16}", level) is None:
        raise SmokeHarnessError("native-level requires an ASCII level code")
    return level.upper()


def _checked_agent_variant(spec: str) -> list[int]:
    """Validate a borrowed canonical pair and return owned zero-based components."""
    if not isinstance(spec, str) or re.fullmatch(r"(0|[1-9]|1[01]):(0|[1-9]|1[01])", spec) is None:
        raise SmokeHarnessError("--agent-variant requires canonical BODY:HEAD in 0..11")
    return [int(component) for component in spec.split(":")]


def _checked_data_root(data_root: Path | None) -> Path:
    """Check a borrowed input path without reading its owner-supplied contents."""
    if data_root is None:
        raise SmokeHarnessError("native-level requires --data-root")
    safe_root = ensure_no_symlink_in_chain(data_root, require_exists=True)
    if not safe_root.is_file() and not safe_root.is_dir():
        raise SmokeHarnessError("--data-root must be a regular file or directory")
    return safe_root


def _validate_native_launch(
    stdout: bytes, stderr: bytes, level: str, frames: int, *, fixed_capture_step: bool = False
) -> dict[str, object]:
    """Validate borrowed logs without returning paths, payloads or raw diagnostics.

    This synchronous launch check allocates line/field lists outside the renderer.
    Matching uses fixed patterns with bounded digit counts and no caller patterns.
    """
    out_lines = stdout.decode("utf-8", errors="replace").splitlines()
    err_lines = stderr.decode("utf-8", errors="replace").splitlines()
    summaries = [line for line in out_lines if line.startswith("OpenOmega level:")]
    if len(summaries) != 1:
        raise SmokeHarnessError("native level identity summary missing or ambiguous")
    identity = re.fullmatch(
        r"OpenOmega level: code=([A-Z0-9]{1,16}) terrain_cells=([0-9]{1,10}) "
        r"spatial_meshes=([0-9]{1,10}) view=developer-3d-sandbox", summaries[0]
    )
    if (identity is None or identity[1] != level or int(identity[2]) <= 0
            or int(identity[2]) != int(identity[3])):
        raise SmokeHarnessError("native level identity or terrain count mismatch")
    timing = None
    if fixed_capture_step:
        # The startup device report shares this prefix. Only the terminal
        # frame-count report carries simulation and input timing.
        rendered = [line for line in out_lines
                    if line.startswith("OpenOmega native shell: rendered_frames=")]
        if len(rendered) != 1:
            raise SmokeHarnessError("native fixed capture timing summary missing or ambiguous")
        fixed = re.fullmatch(
            r"OpenOmega native shell: rendered_frames=(?P<rendered_frames>[0-9]{1,10}) "
            r"planned_simulation_steps=(?P<planned_simulation_steps>[0-9]{1,10}) "
            r"executed_simulation_steps=(?P<executed_simulation_steps>[0-9]{1,10}) "
            r"input_frames=(?P<input_frames>[0-9]{1,10}) "
            r"audio_callbacks=(?P<audio_callbacks>[0-9]{1,10}) "
            r"audio_frames_provided=(?P<audio_frames_provided>[0-9]{1,10})", rendered[0]
        )
        if fixed is None:
            raise SmokeHarnessError("native fixed capture timing summary malformed")
        timing = {key: int(value) for key, value in fixed.groupdict().items()}
        if any(timing[key] != frames for key in (
                "rendered_frames", "planned_simulation_steps", "executed_simulation_steps", "input_frames")):
            raise SmokeHarnessError("native fixed capture timing count mismatch")
        timing["fixed_capture_step"] = True
    else:
        rendered = [line for line in out_lines
                    if line.startswith("OpenOmega native shell: rendered_frames=")]
        expected = f"OpenOmega native shell: rendered_frames={frames}"
        if len(rendered) != 1 or rendered[0].split(" ", 4)[:4] != expected.split(" "):
            raise SmokeHarnessError("native rendered frame count mismatch")
    prefix = " INFO sandbox_3d: project-authored 3D sandbox ready: "
    ready = [line.split(prefix, 1)[1] for line in err_lines if prefix in line]
    if len(ready) != 1:
        raise SmokeHarnessError("native level readiness summary missing or ambiguous")
    match = re.fullmatch(
        r"env_meshes=([0-9]{1,10}) cells=([0-9]{1,10})/([0-9]{1,10}) "
        r"collision_tris=([0-9]{1,10}) bvh_nodes=([0-9]{1,10}) "
        r"npcs=[0-9]{1,10} active_pop_npcs=([0-9]{1,10}) "
        r"pop_patrol_waypoints=([0-9]{1,10}) triggers=([0-9]{1,10}) "
        r"textured=yes textures=([0-9]{1,10}) vum_vertex_lit=(yes|no) "
        r"hud=yes source=loaded-level", ready[0]
    )
    if (match is None or any(int(match[i]) <= 0 for i in (1, 3, 4, 5, 9))
            or int(match[2]) > int(match[3])):
        raise SmokeHarnessError("native level geometry or texture readiness failed")
    scene: dict[str, object] = {
        "terrain_cells": int(identity[2]), "spatial_meshes": int(identity[3]),
        "environment_meshes": int(match[1]),
        "spatial_cells": int(match[3]), "collision_triangles": int(match[4]),
        "textures": int(match[9]), "active_npcs": int(match[6]),
        "patrol_waypoints": int(match[7]), "triggers": int(match[8]),
        "vertex_lit": match[10] == "yes",
    }
    if timing is not None:
        scene["timing"] = timing
    coverage_prefix = " INFO sandbox_3d: level cell coverage: "
    coverage_lines = [line.split(coverage_prefix, 1)[1] for line in err_lines if coverage_prefix in line]
    if len(coverage_lines) > 1:
        raise SmokeHarnessError("native cell coverage summary ambiguous")
    if coverage_lines:
        coverage = re.fullmatch(
            r"renderer=(visual|spatial) drawn=([0-9]{1,10}) shared=([0-9]{1,10})",
            coverage_lines[0],
        )
        if coverage is None:
            raise SmokeHarnessError("native cell coverage summary malformed")
        drawn, shared = int(coverage[2]), int(coverage[3])
        spatial, terrain = int(match[3]), int(identity[2])
        if (shared != int(match[2]) or shared > min(drawn, spatial)
                or not 0 < drawn <= terrain or spatial > terrain
                or drawn + spatial - shared > terrain
                or (coverage[1] == "spatial" and drawn != shared)):
            raise SmokeHarnessError("native cell coverage counts inconsistent")
        scene.update(renderer=coverage[1], displayed_cells=drawn, shared_cells=shared,
            partial_spatial_coverage=shared < spatial)
    elif int(match[2]) == 0:
        raise SmokeHarnessError("native displayed cell count is zero")
    else:
        # Previous executables capped the visual count at the spatial count.
        # Neither the published set size nor its intersection is recoverable.
        scene["legacy_cell_numerator"] = int(match[2])
    # This is a separate decoder/bridge aggregate, before GPU publication.
    # Counts here need not equal the renderer's non-empty spatial cell count.
    visual_prefix = " INFO sandbox_3d: loaded live level sandbox assets: "
    visual_lines = [line.split(visual_prefix, 1)[1] for line in err_lines if visual_prefix in line]
    if len(visual_lines) > 1:
        raise SmokeHarnessError("native visual summary ambiguous")
    if visual_lines:
        visual = re.fullmatch(
            r"textures=(?P<textures>[0-9]{1,10}) primary_texture=(?:[0-9]{1,10}x[0-9]{1,10}|none) "
            r"audio_clips=(?P<audio_clips>[0-9]{1,10}) provisional_vum_meshes=(?P<meshes>[0-9]{1,10}) "
            r"\((?P<decoded_cells>[0-9]{1,10})/(?P<total_cells>[0-9]{1,10}) cells, "
            r"empty=(?P<empty_cells>[0-9]{1,10}), unsupported=(?P<unsupported_cells>[0-9]{1,10}), "
            r"malformed=(?P<malformed_cells>[0-9]{1,10}), "
            r"limit_skipped=(?P<limit_skipped_cells>[0-9]{1,10}), rejected=(?P<rejected_cells>[0-9]{1,10})\) "
            r"vum_render_batches=(?P<render_batches>[0-9]{1,10}) "
            r"vum_matched_textures=(?P<matched_textures>[0-9]{1,10}) "
            r"vum_matched_meshes=(?P<matched_meshes>[0-9]{1,10}) vum_vertex_lit=(?P<vertex_lit>yes|no) "
            r"provisional_pop_npcs=(?P<npc_candidates>[0-9]{1,10}) "
            r"provisional_pop_nav_nodes=(?P<nav_nodes>[0-9]{1,10})", visual_lines[0]
        )
        if visual is None:
            raise SmokeHarnessError("native visual summary malformed")
        counts = {key: int(value) for key, value in visual.groupdict().items() if key != "vertex_lit"}
        if counts["decoded_cells"] > counts["total_cells"]:
            raise SmokeHarnessError("native visual cell counts inconsistent")
        scene["visual"] = {**counts, "vertex_lit": visual["vertex_lit"] == "yes"}
    audio_prefix = " INFO sandbox_3d: level audio coverage"
    audio_lines = [line.split(audio_prefix, 1)[1] for line in err_lines if audio_prefix in line]
    if len(audio_lines) > 1:
        raise SmokeHarnessError("native audio coverage summary ambiguous")
    if audio_lines:
        audio = re.fullmatch(
            r": examined=([0-9]{1,10}) eligible=([0-9]{1,10}) bound=([0-9]{1,10}) "
            r"truncated=(yes|no) read_failed=(yes|no)", audio_lines[0]
        )
        if audio is None:
            raise SmokeHarnessError("native audio coverage summary malformed")
        examined, eligible, bound = (int(audio[i]) for i in (1, 2, 3))
        # The viewer widens discovery from 8 to 32 and finally 128 entries.
        # The mixer still accepts at most two short diagnostic cues.
        if not (bound <= min(eligible, 2) and eligible <= examined <= 128):
            raise SmokeHarnessError("native audio coverage counts inconsistent")
        scene["audio"] = {"examined": examined, "eligible": eligible, "bound": bound,
            "truncated": audio[4] == "yes", "read_failed": audio[5] == "yes"}
    material_prefix = " INFO sandbox_3d: level material coverage"
    material_lines = [line.split(material_prefix, 1)[1] for line in err_lines if material_prefix in line]
    if len(material_lines) > 1:
        raise SmokeHarnessError("native material coverage summary ambiguous")
    if material_lines:
        materials = re.fullmatch(
            r": requested=([0-9]{1,10}) resident=([0-9]{1,10}) "
            r"meshes=([0-9]{1,10}) fallback=([0-9]{1,10})", material_lines[0]
        )
        if materials is None:
            raise SmokeHarnessError("native material coverage summary malformed")
        requested, resident, meshes, fallback = (int(materials[i]) for i in (1, 2, 3, 4))
        # Requested counts distinct IDs, while fallback counts meshes, including
        # meshes without an ID. Their difference cannot determine fallback.
        if (scene.get("renderer") != "visual" or not 0 < resident <= requested <= meshes
                or fallback > meshes or resident != scene["textures"]
                or (visual_lines and meshes != counts["meshes"])):
            raise SmokeHarnessError("native material coverage counts inconsistent")
        scene["materials"] = {"requested": requested, "resident": resident,
            "meshes": meshes, "fallback": fallback}
    mip_prefix = " INFO sandbox_3d: level mip coverage"
    mip_lines = [line.split(mip_prefix, 1)[1] for line in err_lines if mip_prefix in line]
    if len(mip_lines) > 1:
        raise SmokeHarnessError("native mip coverage summary ambiguous")
    if mip_lines:
        mips = re.fullmatch(
            r": textures=([0-9]{1,10}) levels=([0-9]{1,12}) "
            r"bytes=([0-9]{1,20}) omitted=([0-9]{1,12})", mip_lines[0]
        )
        if mips is None:
            raise SmokeHarnessError("native mip coverage summary malformed")
        textures, levels, lower_bytes, omitted = (int(mips[i]) for i in (1, 2, 3, 4))
        # Only resident lower planes count toward levels and logical RGBA8 bytes.
        # Omitted validated planes may belong to slots beyond the resident set.
        if ("materials" not in scene or scene.get("renderer") != "visual"
                or textures > resident or not textures <= levels <= 31 * textures
                or lower_bytes > (1 << 64) - 1 or lower_bytes % 4
                or (levels == 0 and lower_bytes != 0) or lower_bytes < 4 * levels
                or levels + omitted > 31 * requested):
            raise SmokeHarnessError("native mip coverage counts inconsistent")
        scene["mips"] = {"textures": textures, "levels": levels,
            "bytes": lower_bytes, "omitted": omitted}
    return scene


def _is_reparse_or_symlink(path: Path) -> bool:
    try:
        st = os.lstat(path)
    except FileNotFoundError:
        return False
    if stat.S_ISLNK(st.st_mode):
        return True
    file_attrs = getattr(st, "st_file_attributes", 0)
    return bool(file_attrs & FILE_ATTRIBUTE_REPARSE_POINT)


def ensure_no_symlink_in_chain(path: Path, *, require_exists: bool) -> Path:
    """Reject symlinks and Windows reparse points on path and every existing ancestor."""
    raw = Path(os.path.abspath(str(path)))
    # Walk from filesystem root down to leaf so junctions anywhere above fail closed.
    parts = raw.parts
    if not parts:
        raise SmokeHarnessError("empty filesystem path")

    cur = Path(parts[0])
    if _is_reparse_or_symlink(cur):
        raise SmokeHarnessError("symlink or reparse point rejected in path chain")
    for part in parts[1:]:
        cur = cur / part
        if _is_reparse_or_symlink(cur):
            raise SmokeHarnessError("symlink or reparse point rejected in path chain")

    if require_exists and not raw.exists():
        raise SmokeHarnessError("required path does not exist")
    return raw


def parse_bmp_to_rgba8(bmp_bytes: bytes) -> tuple[int, int, bytes]:
    """Decode uncompressed 24-bit BGR or 32-bit BGRA BMP into top-down RGBA8 bytes."""
    if len(bmp_bytes) < 54:
        raise SmokeHarnessError("BMP file is truncated (< 54 bytes)")
    if len(bmp_bytes) > MAX_BMP_BYTES:
        raise SmokeHarnessError("BMP file exceeds bounded size ceiling")
    if bmp_bytes[0:2] != b"BM":
        raise SmokeHarnessError("invalid BMP signature (expected 'BM')")

    pixel_offset = struct.unpack_from("<I", bmp_bytes, 10)[0]
    dib_size = struct.unpack_from("<I", bmp_bytes, 14)[0]
    if dib_size < 40 or 14 + dib_size > len(bmp_bytes):
        raise SmokeHarnessError("unsupported or truncated BMP DIB header")

    width, height_signed, planes, bpp, compression = struct.unpack_from(
        "<iiHHI", bmp_bytes, 18
    )
    if planes != 1:
        raise SmokeHarnessError("invalid BMP plane count")
    if width <= 0 or width > MAX_IMAGE_DIM:
        raise SmokeHarnessError("BMP width out of supported bounds")
    if height_signed == 0 or abs(height_signed) > MAX_IMAGE_DIM:
        raise SmokeHarnessError("BMP height out of supported bounds")
    if bpp not in (24, 32):
        raise SmokeHarnessError(f"unsupported BMP bit depth {bpp} (expected 24 or 32)")
    if compression != 0:
        raise SmokeHarnessError(
            f"unsupported BMP compression {compression} (only uncompressed BI_RGB=0 is supported)"
        )

    height = abs(height_signed)
    top_down = height_signed < 0
    bytes_per_pixel = bpp // 8
    row_stride = ((width * bytes_per_pixel + 3) // 4) * 4
    required_end = pixel_offset + row_stride * height
    if pixel_offset < 14 + dib_size or required_end > len(bmp_bytes):
        raise SmokeHarnessError("BMP pixel payload is truncated")

    out = bytearray(width * height * 4)
    for out_y in range(height):
        src_y = out_y if top_down else (height - 1 - out_y)
        src_row_start = pixel_offset + src_y * row_stride
        dst_row_start = out_y * width * 4
        if bytes_per_pixel == 3:
            for x in range(width):
                s = src_row_start + x * 3
                d = dst_row_start + x * 4
                out[d] = bmp_bytes[s + 2]      # R
                out[d + 1] = bmp_bytes[s + 1]  # G
                out[d + 2] = bmp_bytes[s]      # B
                out[d + 3] = 255               # A
        else:
            for x in range(width):
                s = src_row_start + x * 4
                d = dst_row_start + x * 4
                out[d] = bmp_bytes[s + 2]      # R
                out[d + 1] = bmp_bytes[s + 1]  # G
                out[d + 2] = bmp_bytes[s]      # B
                out[d + 3] = 255               # Opaque framebuffer output

    return width, height, bytes(out)


def compute_frame_metrics(
    width: int,
    height: int,
    rgba: bytes,
    *,
    min_distinct_colors: int = 2,
    min_luma_stddev: float = 1.0,
) -> FrameMetrics:
    """Measure pixel diversity and luminance variance to detect blank/uniform frames."""
    pixel_count = width * height
    if pixel_count <= 0 or len(rgba) != pixel_count * 4:
        raise SmokeHarnessError("invalid RGBA8 buffer dimensions")

    seen: set[int] = set()
    luma_sum = 0.0
    luma_sq_sum = 0.0

    # Sample every pixel for small frames; stride deterministically only for very large frames
    # while keeping exact pixel coverage on standard 640x448 / 1280x720 captures.
    mv = memoryview(rgba)
    for offset in range(0, len(rgba), 4):
        r = mv[offset]
        g = mv[offset + 1]
        b = mv[offset + 2]
        if len(seen) < 256:
            seen.add((r << 16) | (g << 8) | b)
        luma = 0.2126 * r + 0.7152 * g + 0.0722 * b
        luma_sum += luma
        luma_sq_sum += luma * luma

    mean = luma_sum / pixel_count
    variance = max(0.0, (luma_sq_sum / pixel_count) - (mean * mean))
    stddev = math.sqrt(variance)
    distinct = len(seen)
    non_uniform_ok = distinct >= min_distinct_colors and stddev >= min_luma_stddev

    return FrameMetrics(
        width=width,
        height=height,
        distinct_colors=distinct,
        luma_mean=round(mean, 4),
        luma_stddev=round(stddev, 4),
        non_uniform_ok=non_uniform_ok,
    )


def _png_chunk(chunk_type: bytes, payload: bytes) -> bytes:
    crc = zlib.crc32(chunk_type)
    crc = zlib.crc32(payload, crc) & 0xFFFFFFFF
    return struct.pack(">I", len(payload)) + chunk_type + payload + struct.pack(">I", crc)


def encode_rgba8_to_png(width: int, height: int, rgba: bytes) -> bytes:
    """Encode top-down RGBA8 pixels to a valid PNG using stdlib zlib/struct only."""
    if width <= 0 or height <= 0 or width > MAX_IMAGE_DIM or height > MAX_IMAGE_DIM:
        raise SmokeHarnessError("PNG dimensions out of bounds")
    if len(rgba) != width * height * 4:
        raise SmokeHarnessError("RGBA8 byte length does not match width * height * 4")

    row_bytes = width * 4
    raw_scanlines = bytearray((row_bytes + 1) * height)
    mv = memoryview(rgba)
    for y in range(height):
        dst = y * (row_bytes + 1)
        raw_scanlines[dst] = 0  # Filter type 0 (None)
        raw_scanlines[dst + 1 : dst + 1 + row_bytes] = mv[y * row_bytes : (y + 1) * row_bytes]

    compressed = zlib.compress(bytes(raw_scanlines), level=6)
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + _png_chunk(b"IHDR", ihdr)
        + _png_chunk(b"IDAT", compressed)
        + _png_chunk(b"IEND", b"")
    )


def _parse_diagnostic_summary(stdout: bytes) -> dict[str, object] | None:
    """Parse optional bounded single-line JSON diagnostic summary from stdout."""
    out_lines = stdout.decode("utf-8", errors="replace").splitlines()
    matches = [
        line[len(DIAGNOSTIC_SUMMARY_PREFIX):]
        for line in out_lines
        if line.startswith(DIAGNOSTIC_SUMMARY_PREFIX)
    ]
    if not matches:
        return None
    if len(matches) != 1:
        raise SmokeHarnessError("diagnostic summary line ambiguous")
    raw = matches[0]
    if len(raw.encode("utf-8")) > MAX_DIAGNOSTIC_SUMMARY_BYTES:
        raise SmokeHarnessError("diagnostic summary JSON exceeds bounded size ceiling")
    try:
        parsed = json.loads(raw)
    except json.JSONDecodeError as exc:
        raise SmokeHarnessError("diagnostic summary JSON malformed") from exc
    if not isinstance(parsed, dict):
        raise SmokeHarnessError("diagnostic summary must be a JSON object")
    return parsed


def _serialize_mode_result(mode_result: ModeSmokeResult) -> dict[str, object]:
    payload = asdict(mode_result)
    if payload.get("diagnostic") is None:
        payload.pop("diagnostic", None)
    return payload


def _validate_native_play_launch(stdout: bytes, frames: int) -> None:
    """Validate non-sandbox native-play launch frame count without exposing raw logs."""
    out_lines = stdout.decode("utf-8", errors="replace").splitlines()
    rendered = [
        line for line in out_lines
        if line.startswith("OpenOmega native shell: rendered_frames=")
    ]
    expected = f"OpenOmega native shell: rendered_frames={frames}"
    if len(rendered) != 1 or rendered[0].split(" ", 4)[:4] != expected.split(" "):
        raise SmokeHarnessError("native-play rendered frame count mismatch")


def build_mode_args(
    mode: str,
    *,
    frames: int,
    screenshot_frame: int,
    cooked_package: Path | None = None,
    data_root: Path | None = None,
    level: str | None = None,
    fixed_capture_step: bool = False,
    preset: str | None = None,
    ui_style: str | None = None,
) -> list[str]:
    """Construct openomega CLI arguments for one smoke mode."""
    if mode not in SUPPORTED_MODES:
        raise SmokeHarnessError(f"unsupported smoke mode: {mode!r}")
    if frames < 1 or screenshot_frame < 1 or screenshot_frame > frames:
        raise SmokeHarnessError("require 1 <= screenshot_frame <= frames")
    if fixed_capture_step and mode != "native-level":
        raise SmokeHarnessError("--fixed-capture-step requires native-level mode")
    if preset is not None and preset not in SUPPORTED_PRESETS:
        raise SmokeHarnessError(f"unsupported graphics preset: {preset!r}")
    if ui_style is not None and ui_style not in SUPPORTED_UI_STYLES:
        raise SmokeHarnessError(f"unsupported UI style: {ui_style!r}")

    extra_sets: list[str] = []
    if preset is not None:
        extra_sets.append(f"--set=graphics.preset={preset}")
    if ui_style is not None:
        extra_sets.append(f"--set=graphics.ui_style={ui_style}")

    uses_native_root = mode in ("native-level", "native-play")
    if not uses_native_root and (data_root is not None or level is not None):
        raise SmokeHarnessError("--data-root and --level require native-level or native-play mode")
    if mode == "native-level":
        if cooked_package is not None:
            raise SmokeHarnessError("native-level conflicts with --cooked-package")
        safe_level = _checked_level(level)
        safe_root = _checked_data_root(data_root)
        return [
            "--developer-diagnostics", "--3d-sandbox", "--start-diagnostic-play",
            f"--data-root={safe_root}", f"--level={safe_level}",
            f"--frames={frames}", f"--screenshot-frame={screenshot_frame}",
            *(["--fixed-capture-step"] if fixed_capture_step else []),
            *extra_sets,
        ]
    if mode == "native-play":
        if cooked_package is not None:
            raise SmokeHarnessError("native-play conflicts with --cooked-package")
        safe_level = _checked_level(level)
        safe_root = _checked_data_root(data_root)
        return [
            "--developer-diagnostics", "--start-diagnostic-play",
            f"--data-root={safe_root}", f"--level={safe_level}",
            f"--frames={frames}", f"--screenshot-frame={screenshot_frame}",
            *extra_sets,
        ]

    common = [f"--frames={frames}", f"--screenshot-frame={screenshot_frame}", *extra_sets]
    if mode == "menu":
        return ["--developer-diagnostics", *common]
    if mode == "sandbox":
        return [
            "--developer-diagnostics",
            "--3d-sandbox",
            "--start-diagnostic-play",
            *common,
        ]
    if mode == "cooked-sandbox":
        if cooked_package is None:
            raise SmokeHarnessError("cooked-sandbox mode requires --cooked-package")
        safe_pkg = ensure_no_symlink_in_chain(cooked_package, require_exists=True)
        if not safe_pkg.is_file():
            raise SmokeHarnessError("--cooked-package must be a regular file")
        return [
            "--developer-diagnostics",
            "--3d-sandbox",
            "--start-diagnostic-play",
            f"--cooked-package={safe_pkg}",
            *common,
        ]
    raise SmokeHarnessError(f"unsupported smoke mode: {mode!r}")


def _find_captured_bmp(localappdata_root: Path) -> Path:
    candidates: list[Path] = []
    for app_dir_name in ("OpenOmega", "openomega"):
        screenshots_dir = localappdata_root / app_dir_name / "screenshots"
        if screenshots_dir.is_dir():
            ensure_no_symlink_in_chain(screenshots_dir, require_exists=True)
            for entry in sorted(screenshots_dir.iterdir()):
                if entry.name.lower().endswith(".bmp"):
                    candidates.append(entry)
    if not candidates:
        raise SmokeHarnessError("no screenshot BMP was written in isolated LOCALAPPDATA")
    bmp_path = ensure_no_symlink_in_chain(candidates[0], require_exists=True)
    if not bmp_path.is_file():
        raise SmokeHarnessError("captured screenshot path is not a regular file")
    return bmp_path


def run_mode_smoke(
    exe_path: Path,
    mode: str,
    out_dir: Path,
    *,
    frames: int = DEFAULT_FRAMES,
    screenshot_frame: int = DEFAULT_SCREENSHOT_FRAME,
    cooked_package: Path | None = None,
    data_root: Path | None = None,
    level: str | None = None,
    fixed_capture_step: bool = False,
    preset: str | None = None,
    ui_style: str | None = None,
    hires: bool = False,
    windowed: bool = False,
    diagnostic_summary: bool = False,
    agent_variant: str | None = None,
    timeout_seconds: float = DEFAULT_TIMEOUT_SECONDS,
    min_distinct_colors: int = 2,
    min_luma_stddev: float = 1.0,
) -> ModeSmokeResult:
    """Launch openomega in isolated LOCALAPPDATA, verify screenshot variance, and emit PNG."""
    errors: list[str] = []
    exit_code: int | None = None
    native = mode == "native-level"
    native_play = mode == "native-play"
    uses_native_root = native or native_play
    safe_level: str | None = None
    scene: dict[str, object] | None = None
    world: FrameMetrics | None = None
    diagnostic: dict[str, object] | None = None

    def result(**values: object) -> ModeSmokeResult:
        # Results own their fields. Invalid input never becomes a JSON identity.
        if native:
            if values["ok"] and scene is not None and world is not None:
                return NativeLevelEvidenceResult(**values, level=safe_level, scene=scene,
                    world_distinct_colors=world.distinct_colors, world_luma_stddev=world.luma_stddev,
                    diagnostic=diagnostic)
            return NativeLevelSmokeResult(**values, level=safe_level, diagnostic=diagnostic)
        if native_play:
            return NativeLevelSmokeResult(**values, level=safe_level, diagnostic=diagnostic)
        return ModeSmokeResult(**values, diagnostic=diagnostic)

    try:
        requested_variant = None
        if agent_variant is not None:
            requested_variant = _checked_agent_variant(agent_variant)
            if not uses_native_root:
                raise SmokeHarnessError("--agent-variant requires native-level or native-play mode")
        require_summary = diagnostic_summary or requested_variant is not None
        safe_exe = ensure_no_symlink_in_chain(exe_path, require_exists=True)
        if not safe_exe.is_file():
            raise SmokeHarnessError("--exe must point to a regular executable file")
        if (
            not math.isfinite(timeout_seconds)
            or timeout_seconds <= 0.0
            or timeout_seconds > MAX_TIMEOUT_SECONDS
        ):
            raise SmokeHarnessError(f"timeout must be in (0, {MAX_TIMEOUT_SECONDS}] seconds")

        cli_args = build_mode_args(
            mode,
            frames=frames,
            screenshot_frame=screenshot_frame,
            cooked_package=cooked_package,
            data_root=data_root,
            level=level,
            fixed_capture_step=fixed_capture_step,
            preset=preset,
            ui_style=ui_style,
        )
        if uses_native_root:
            safe_level = _checked_level(level)
        safe_out_dir = ensure_no_symlink_in_chain(out_dir, require_exists=False)
        png_name = f"{mode}-{safe_level}.png" if uses_native_root else f"{mode}.png"
        png_path = ensure_no_symlink_in_chain(safe_out_dir / png_name, require_exists=False)
        if uses_native_root and png_path.exists():
            raise SmokeHarnessError("native screenshot output already exists")
        safe_out_dir.mkdir(parents=True, exist_ok=True)
        ensure_no_symlink_in_chain(safe_out_dir, require_exists=True)

        with tempfile.TemporaryDirectory(prefix=f"openomega-smoke-{mode}-") as tmp_dir:
            tmp_root = ensure_no_symlink_in_chain(Path(tmp_dir), require_exists=True)
            child_env = dict(os.environ)
            child_env["LOCALAPPDATA"] = str(tmp_root)
            child_env["XDG_DATA_HOME"] = str(tmp_root)
            if uses_native_root:
                child_env["APPDATA"] = str(tmp_root)
                child_env["XDG_CONFIG_HOME"] = str(tmp_root)
                child_env["HOME"] = str(tmp_root)
            child_env["SDL_AUDIO_DRIVER"] = "dummy"
            child_env["OPENOMEGA_DISABLE_STARTUP_DIALOG"] = "1"
            if windowed:
                child_env.pop("OPENOMEGA_HEADLESS", None)
            else:
                child_env["OPENOMEGA_HEADLESS"] = "1"
            if requested_variant is not None:
                child_env["OPENOMEGA_AGENT_VARIANT"] = agent_variant
            if require_summary:
                child_env["OPENOMEGA_DIAGNOSTIC_SUMMARY"] = "1"
            else:
                child_env.pop("OPENOMEGA_DIAGNOSTIC_SUMMARY", None)
            if hires:
                child_env["OPENOMEGA_HIRES_SCREENSHOT"] = "1"

            proc = subprocess.run(
                [str(safe_exe), *cli_args],
                env=child_env,
                cwd=str(safe_exe.parent),
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                timeout=timeout_seconds,
                check=False,
            )
            exit_code = proc.returncode
            if exit_code != 0:
                errors.append(f"executable exited with non-zero code {exit_code}")
                return result(
                    mode=mode,
                    ok=False,
                    exit_code=exit_code,
                    width=0,
                    height=0,
                    distinct_colors=0,
                    luma_stddev=0.0,
                    non_uniform_ok=False,
                    png_name=None,
                    png_bytes=0,
                    errors=errors,
                )

            if native:
                assert safe_level is not None
                scene = _validate_native_launch(proc.stdout, proc.stderr, safe_level, frames,
                    fixed_capture_step=fixed_capture_step)
            elif native_play:
                _validate_native_play_launch(proc.stdout, frames)
            candidate_diagnostic = _parse_diagnostic_summary(proc.stdout)
            if require_summary and candidate_diagnostic is None:
                raise SmokeHarnessError("requested diagnostic summary missing")
            if requested_variant is not None:
                assert candidate_diagnostic is not None
                for key in ("selected_agent_variant", "loaded_agent_variant"):
                    value = candidate_diagnostic.get(key)
                    if (not isinstance(value, list) or len(value) != 2
                            or any(type(component) is not int for component in value)
                            or value != requested_variant):
                        raise SmokeHarnessError("requested agent variant not confirmed")
            diagnostic = candidate_diagnostic

            bmp_path = _find_captured_bmp(tmp_root)
            if bmp_path.stat().st_size > MAX_BMP_BYTES:
                raise SmokeHarnessError("captured BMP exceeds bounded size ceiling")
            bmp_bytes = bmp_path.read_bytes()
            width, height, rgba = parse_bmp_to_rgba8(bmp_bytes)
            metrics = compute_frame_metrics(
                width,
                height,
                rgba,
                min_distinct_colors=min_distinct_colors,
                min_luma_stddev=min_luma_stddev,
            )
            if uses_native_root:
                # The diagnostic strip can make an otherwise blank world pass.
                # Measure the world below the upper 1/16 of the frame as well.
                first_world_row = max(1, height // 16)
                if first_world_row >= height:
                    raise SmokeHarnessError("native frame has no world pixels")
                world = compute_frame_metrics(
                    width, height - first_world_row, rgba[first_world_row * width * 4:],
                    min_distinct_colors=min_distinct_colors,
                    min_luma_stddev=min_luma_stddev,
                )
                if not world.non_uniform_ok:
                    raise SmokeHarnessError("native world frame failed non-uniform variance check")
            png_bytes = encode_rgba8_to_png(width, height, rgba)

            ensure_no_symlink_in_chain(png_path, require_exists=False)
            if uses_native_root:
                with png_path.open("xb") as stream:
                    stream.write(png_bytes)
            else:
                png_path.write_bytes(png_bytes)

            if not metrics.non_uniform_ok:
                errors.append(
                    f"captured frame failed non-uniform variance check "
                    f"(distinct_colors={metrics.distinct_colors}, luma_stddev={metrics.luma_stddev})"
                )

            return result(
                mode=mode,
                ok=len(errors) == 0,
                exit_code=exit_code,
                width=metrics.width,
                height=metrics.height,
                distinct_colors=metrics.distinct_colors,
                luma_stddev=metrics.luma_stddev,
                non_uniform_ok=metrics.non_uniform_ok,
                png_name=png_name,
                png_bytes=len(png_bytes),
                errors=errors,
            )
    except subprocess.TimeoutExpired:
        errors.append(f"executable timed out after {timeout_seconds}s")
    except (OSError, SmokeHarnessError) as exc:
        errors.append("native launch or capture validation failed" if uses_native_root and isinstance(exc, OSError)
                      else str(exc))

    return result(
        mode=mode,
        ok=False,
        exit_code=exit_code,
        width=0,
        height=0,
        distinct_colors=0,
        luma_stddev=0.0,
        non_uniform_ok=False,
        png_name=None,
        png_bytes=0,
        errors=errors,
    )


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="launch_openomega_smoke.py",
        description=(
            "Launch openomega.exe across selectable smoke modes in isolated "
            "LOCALAPPDATA, verify non-blank screenshots, and emit PNGs + JSON."
        ),
    )
    parser.add_argument(
        "--exe",
        type=Path,
        required=True,
        help="Path to the built openomega executable.",
    )
    parser.add_argument(
        "--out-dir",
        type=Path,
        required=True,
        help="Directory to write converted PNG screenshots into (no symlinks/reparse points).",
    )
    parser.add_argument(
        "--mode",
        action="append",
        choices=SUPPORTED_MODES,
        dest="modes",
        help="Smoke mode to run (repeatable; defaults to menu and sandbox).",
    )
    parser.add_argument(
        "--cooked-package",
        type=Path,
        default=None,
        help="Path to an OOCOOK01 package (required when --mode cooked-sandbox is selected).",
    )
    parser.add_argument("--data-root", type=Path, help="Owner-supplied native data file or directory.")
    parser.add_argument("--level", action="append", dest="levels",
                        help="Native level code (case-insensitive, repeatable with --mode native-level).")
    parser.add_argument("--fixed-capture-step", action="store_true",
                        help="Require one simulation step per captured frame (native-level only).")
    parser.add_argument(
        "--preset",
        choices=SUPPORTED_PRESETS,
        default=None,
        help="Optional graphics.preset override (ps2-classic or enhanced-pc).",
    )
    parser.add_argument(
        "--ui-style",
        choices=SUPPORTED_UI_STYLES,
        default=None,
        help="Optional graphics.ui_style override (custom-ipca or vanilla-disc).",
    )
    parser.add_argument(
        "--hires",
        action="store_true",
        help="Capture 1280x896 HD screenshots (sets OPENOMEGA_HIRES_SCREENSHOT=1).",
    )
    parser.add_argument(
        "--windowed",
        action="store_true",
        help="Run with a visible window instead of default OPENOMEGA_HEADLESS=1.",
    )
    parser.add_argument(
        "--agent-variant",
        help="Require canonical zero-based BODY:HEAD in 0..11 for native-level or native-play.",
    )
    parser.add_argument(
        "--diagnostic-summary",
        action="store_true",
        help="Request single-line structured JSON diagnostic summary (sets OPENOMEGA_DIAGNOSTIC_SUMMARY=1).",
    )
    parser.add_argument(
        "--frames",
        type=int,
        default=DEFAULT_FRAMES,
        help=f"Total frames to render per mode (default: {DEFAULT_FRAMES}).",
    )
    parser.add_argument(
        "--screenshot-frame",
        type=int,
        default=DEFAULT_SCREENSHOT_FRAME,
        help=f"1-based frame index to capture (default: {DEFAULT_SCREENSHOT_FRAME}).",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=DEFAULT_TIMEOUT_SECONDS,
        help=f"Per-mode timeout in seconds (default: {DEFAULT_TIMEOUT_SECONDS}).",
    )
    parser.add_argument(
        "--min-distinct-colors",
        type=int,
        default=2,
        help="Minimum distinct RGB colors required for a non-blank frame (default: 2).",
    )
    parser.add_argument(
        "--min-luma-stddev",
        type=float,
        default=1.0,
        help="Minimum luminance standard deviation required (default: 1.0).",
    )
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = _build_parser()
    args = parser.parse_args(argv)
    modes = args.modes if args.modes else ["menu", "sandbox"]
    if args.agent_variant is not None:
        try:
            _checked_agent_variant(args.agent_variant)
        except SmokeHarnessError as exc:
            parser.error(str(exc))
        if len(modes) != 1 or modes[0] not in ("native-level", "native-play"):
            parser.error("--agent-variant requires only native-level or native-play mode")
    if args.fixed_capture_step and modes != ["native-level"]:
        parser.error("--fixed-capture-step requires only --mode native-level")
    native_modes = [m for m in modes if m in ("native-level", "native-play")]
    levels = args.levels or []
    if native_modes:
        if len(native_modes) != 1:
            parser.error("select native-level or native-play once and supply multiple --level values")
        native_mode = native_modes[0]
        if not levels or args.data_root is None:
            parser.error(f"{native_mode} requires --data-root and at least one --level")
        if args.cooked_package is not None:
            parser.error(f"{native_mode} conflicts with --cooked-package")
        try:
            levels = [_checked_level(level) for level in levels]
            if len(set(levels)) != len(levels):
                raise SmokeHarnessError("duplicate native levels are not allowed")
            _checked_data_root(args.data_root)
            safe_out = ensure_no_symlink_in_chain(args.out_dir, require_exists=False)
            for level in levels:
                target = ensure_no_symlink_in_chain(
                    safe_out / f"{native_mode}-{level}.png", require_exists=False)
                if target.exists():
                    raise SmokeHarnessError("native screenshot output already exists")
        except (OSError, SmokeHarnessError):
            parser.error("invalid native input or output path, level code, or existing output")
    elif args.data_root is not None or levels:
        parser.error("--data-root and --level require explicit --mode native-level or native-play")

    results = [
        run_mode_smoke(
            args.exe,
            mode,
            args.out_dir,
            frames=args.frames,
            screenshot_frame=args.screenshot_frame,
            cooked_package=args.cooked_package,
            data_root=args.data_root if mode in ("native-level", "native-play") else None,
            level=level,
            fixed_capture_step=args.fixed_capture_step,
            preset=args.preset,
            ui_style=args.ui_style,
            hires=args.hires,
            windowed=args.windowed,
            diagnostic_summary=args.diagnostic_summary,
            agent_variant=args.agent_variant,
            timeout_seconds=args.timeout,
            min_distinct_colors=args.min_distinct_colors,
            min_luma_stddev=args.min_luma_stddev,
        )
        for mode in modes
        for level in (levels if mode in ("native-level", "native-play") else [None])
    ]
    overall_ok = all(r.ok for r in results)
    summary = {
        "ok": overall_ok,
        "frames": args.frames,
        "screenshot_frame": args.screenshot_frame,
        "modes": [_serialize_mode_result(r) for r in results],
    }
    print(json.dumps(summary, indent=2, sort_keys=True))
    return 0 if overall_ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
