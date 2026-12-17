#!/usr/bin/env python3
"""Turnkey preflight, RSP wire-parity probe, and launch planner for PCSX2-Omega <-> ReSymbol.

This utility operates strictly on loopback (127.0.0.1 / ::1) and never prints
raw guest register values, program counters, guest memory bytes, or private
filesystem payloads.
"""

from __future__ import annotations

import argparse
import hashlib
import ipaddress
import json
import math
import os
import socket
import sys
import xml.etree.ElementTree as ET
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Mapping, Sequence

CANONICAL_ARCHITECTURE = "mips:5900"
CANONICAL_REGISTER_COUNT = 109
CANONICAL_GPACKET_BYTES = 708
CANONICAL_TARGET_XML_BYTES = 9018
CANONICAL_TARGET_XML_SHA256 = (
    "df12a325bb542df0f46ebca86c4f7cc47f48574fe518cd2b55dbb7369083fca7"
)
CANONICAL_EE_EXTENSION_FEATURE = "org.openomega.ps2.ee"

DEFAULT_HOST = "127.0.0.1"
DEFAULT_PORT = 1234
DEFAULT_TIMEOUT_SECONDS = 3.0
MAX_TIMEOUT_SECONDS = 30.0
MAX_RSP_PACKET_BYTES = 0x4000
MAX_TARGET_XML_BYTES = 64 * 1024
MAX_XFER_CHUNKS = 64

REQUIRED_BINARY_MARKERS: tuple[str, ...] = (
    "OMEGA_GDB_RSP",
    "OMEGA_GDB_RSP_PORT",
    "OMEGA_VUM_TRACE",
    "OMEGA_FRONTEND_TRACE",
    "OMEGA_SCENE_TRACE",
    "gsdumpframes",
    "mips:5900",
    "qXfer:features:read",
)

CONFLICTING_ENV_PREFIXES: tuple[str, ...] = (
    "OMEGA_VUM_",
    "OMEGA_FRONTEND_",
    "OMEGA_SCENE_",
)

CONFLICTING_GSDUMP_FLAGS: frozenset[str] = frozenset(
    {
        "-gsdumpdir",
        "-gsdumpframes",
        "-gsdumprange",
        "-gsdumpevery",
        "-gsdumpstop",
    }
)

SUPPORTED_OBSERVER_PROFILES: tuple[str, ...] = (
    "ps2-ee-r5900-le-core-v1",
    "ps2-ee-r5900-le-core-v1-mmi-word-shift-v1",
    "ps2-ee-r5900-le-core-v1-mmi-word-shift-v1-packed-logical-v1",
    "ps2-ee-r5900-le-core-v1-mmi-word-shift-v1-packed-logical-v1-packed-add-v1",
    "ps2-ee-r5900-le-core-v1-mmi-word-shift-v1-packed-logical-v1-packed-add-v1-packed-sub-v1",
    "ps2-ee-r5900-le-core-v1-mmi-word-shift-v1-packed-logical-v1-packed-add-v1-packed-sub-v1-packed-compare-gt-v1",
)


class BridgeError(Exception):
    """Fail-closed error raised by preflight or RSP probe checks."""


@dataclass(frozen=True)
class BinaryMarkerReport:
    checked: bool
    all_present: bool
    present_markers: list[str]
    missing_markers: list[str]


@dataclass(frozen=True)
class MutualExclusionReport:
    ok: bool
    gdb_requested: bool
    errors: list[str]


@dataclass(frozen=True)
class PortCheckReport:
    checked: bool
    host: str
    port: int
    available: bool | None
    detail: str


@dataclass(frozen=True)
class PreflightReport:
    ok: bool
    binary_markers: BinaryMarkerReport
    mutual_exclusion: MutualExclusionReport
    port_check: PortCheckReport


@dataclass(frozen=True)
class RspProbeReport:
    ok: bool
    host: str
    port: int
    qsupported: str
    target_xml_bytes: int
    target_xml_sha256: str
    target_xml_sha256_matches: bool
    architecture: str | None
    register_count: int
    declared_gpacket_bytes: int
    has_ee_extension_feature: bool
    stop_reply_valid: bool
    gpacket_bytes: int
    gpacket_size_matches: bool
    read_only_enforced: bool | None
    read_only_reply: str | None
    detached_cleanly: bool
    errors: list[str]


def validate_loopback_host(host: str) -> str:
    """Reject any non-loopback host so traffic stays strictly local."""
    normalized = host.strip()
    if not normalized:
        raise BridgeError("host must not be empty")
    if normalized.lower() == "localhost":
        return "127.0.0.1"
    try:
        ip = ipaddress.ip_address(normalized)
    except ValueError as exc:
        raise BridgeError("host must be an IPv4/IPv6 loopback address or localhost") from exc
    if not ip.is_loopback:
        raise BridgeError("refusing non-loopback GDB host; only loopback is permitted")
    return str(ip)


def validate_port(port: int) -> int:
    if isinstance(port, bool) or not isinstance(port, int) or port < 1 or port > 65535:
        raise BridgeError("port must be an integer from 1 through 65535")
    return port


def validate_timeout(timeout: float) -> float:
    if (
        isinstance(timeout, bool)
        or not isinstance(timeout, (int, float))
        or not math.isfinite(timeout)
        or timeout <= 0.0
        or timeout > MAX_TIMEOUT_SECONDS
    ):
        raise BridgeError(f"timeout must be in (0, {MAX_TIMEOUT_SECONDS}] seconds")
    return float(timeout)


def scan_binary_markers(
    binary_path: Path,
    required_markers: Sequence[str] = REQUIRED_BINARY_MARKERS,
) -> BinaryMarkerReport:
    """Scan a PCSX2 binary for required ASCII or UTF-16LE capability markers."""
    if not binary_path.is_file():
        raise BridgeError("PCSX2 binary path does not exist or is not a regular file")

    patterns: list[tuple[str, bytes, bytes]] = [
        (marker, marker.encode("ascii"), marker.encode("utf-16le"))
        for marker in required_markers
    ]
    max_pat_len = max((max(len(a), len(u)) for _, a, u in patterns), default=1)
    found: set[str] = set()

    chunk_size = 1024 * 1024
    overlap = max_pat_len - 1
    tail = b""
    with binary_path.open("rb") as handle:
        while True:
            chunk = handle.read(chunk_size)
            if not chunk:
                break
            window = tail + chunk
            for marker, ascii_bytes, utf16_bytes in patterns:
                if marker not in found and (
                    ascii_bytes in window or utf16_bytes in window
                ):
                    found.add(marker)
            if len(found) == len(patterns):
                break
            tail = window[-overlap:] if overlap > 0 else b""

    present = [m for m in required_markers if m in found]
    missing = [m for m in required_markers if m not in found]
    return BinaryMarkerReport(
        checked=True,
        all_present=len(missing) == 0,
        present_markers=present,
        missing_markers=missing,
    )


def validate_mutual_exclusion(
    env: Mapping[str, str],
    pcsx2_args: Sequence[str],
) -> MutualExclusionReport:
    """Enforce PCSX2-Omega GDB env and CLI mutual-exclusion rules."""
    errors: list[str] = []
    gdb_raw = env.get("OMEGA_GDB_RSP")
    gdb_requested = False

    if gdb_raw is not None:
        if gdb_raw != "1":
            errors.append("OMEGA_GDB_RSP must be exactly '1' when present")
        else:
            gdb_requested = True

    port_raw = env.get("OMEGA_GDB_RSP_PORT")
    if port_raw is not None:
        if not port_raw.isascii() or not port_raw.isdigit() or len(port_raw) > 5:
            errors.append("OMEGA_GDB_RSP_PORT must be a decimal port from 1 through 65535")
        else:
            port_val = int(port_raw)
            if port_val < 1 or port_val > 65535:
                errors.append("OMEGA_GDB_RSP_PORT must be a decimal port from 1 through 65535")

    if gdb_requested:
        for key, value in sorted(env.items()):
            if not value:
                continue
            if any(key.startswith(prefix) for prefix in CONFLICTING_ENV_PREFIXES):
                errors.append(
                    f"conflicting environment variable '{key}' cannot be combined with OMEGA_GDB_RSP=1"
                )

        for raw_arg in pcsx2_args:
            token = raw_arg.strip()
            if not token:
                continue
            lower = token.lower()
            flag_name = lower.split("=", 1)[0]
            if flag_name.startswith("--"):
                flag_name = "-" + flag_name[2:]
            if flag_name in CONFLICTING_GSDUMP_FLAGS:
                errors.append(
                    f"conflicting headless GS dump argument '{flag_name}' cannot be combined with OMEGA_GDB_RSP=1"
                )

    return MutualExclusionReport(
        ok=len(errors) == 0,
        gdb_requested=gdb_requested,
        errors=errors,
    )


def check_port_available(host: str, port: int) -> PortCheckReport:
    """Verify whether a loopback TCP port is currently free for PCSX2 to bind."""
    clean_host = validate_loopback_host(host)
    clean_port = validate_port(port)
    family = socket.AF_INET6 if ":" in clean_host else socket.AF_INET

    with socket.socket(family, socket.SOCK_STREAM) as sock:
        if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        try:
            sock.bind((clean_host, clean_port))
        except OSError:
            return PortCheckReport(
                checked=True,
                host=clean_host,
                port=clean_port,
                available=False,
                detail="port is already bound or unavailable on loopback",
            )
    return PortCheckReport(
        checked=True,
        host=clean_host,
        port=clean_port,
        available=True,
        detail="loopback port is available",
    )


def frame_rsp_packet(payload: bytes) -> bytes:
    """Encode an RSP payload with standard escaping and two-hex-digit checksum."""
    escaped = bytearray()
    checksum = 0
    for b in payload:
        if b in (0x24, 0x23, 0x7D, 0x2A):  # $, #, }, *
            escaped.append(0x7D)
            xb = b ^ 0x20
            escaped.append(xb)
            checksum = (checksum + 0x7D + xb) & 0xFF
        else:
            escaped.append(b)
            checksum = (checksum + b) & 0xFF
    return b"$" + bytes(escaped) + f"#{checksum:02x}".encode("ascii")


def _recv_exact_one(sock: socket.socket) -> int:
    data = sock.recv(1)
    if not data:
        raise BridgeError("unexpected EOF from GDB remote endpoint")
    return data[0]


def rsp_transact(sock: socket.socket, payload: bytes, expect_reply: bool = True) -> bytes:
    """Send one framed RSP packet, wait for '+' ACK, and optionally read one framed reply."""
    framed = frame_rsp_packet(payload)
    for attempt in range(4):
        sock.sendall(framed)
        ack = _recv_exact_one(sock)
        if ack == ord("+"):
            break
        if ack == ord("-") and attempt < 3:
            continue
        raise BridgeError(f"unexpected RSP acknowledgement byte 0x{ack:02x}")

    if not expect_reply:
        return b""

    # Wait for '$' packet start.
    for _ in range(64):
        ch = _recv_exact_one(sock)
        if ch == ord("$"):
            break
    else:
        raise BridgeError("did not receive RSP packet start '$'")

    body = bytearray()
    checksum = 0
    escaped = False
    wire_bytes = 0
    while True:
        ch = _recv_exact_one(sock)
        if not escaped and ch == ord("#"):
            break
        wire_bytes += 1
        if wire_bytes > MAX_RSP_PACKET_BYTES:
            raise BridgeError("RSP reply exceeded maximum permitted payload size")
        checksum = (checksum + ch) & 0xFF
        if escaped:
            body.append(ch ^ 0x20)
            escaped = False
        elif ch == ord("}"):
            escaped = True
        else:
            body.append(ch)

    c_hi = _recv_exact_one(sock)
    c_lo = _recv_exact_one(sock)
    try:
        expected = int(bytes([c_hi, c_lo]).decode("ascii"), 16)
    except (UnicodeDecodeError, ValueError) as exc:
        raise BridgeError("malformed RSP reply checksum") from exc

    if expected != checksum:
        sock.sendall(b"-")
        raise BridgeError("RSP reply checksum mismatch")

    sock.sendall(b"+")
    return bytes(body)


def _fetch_target_xml(sock: socket.socket) -> bytes:
    buf = bytearray()
    offset = 0
    for _ in range(MAX_XFER_CHUNKS):
        query = f"qXfer:features:read:target.xml:{offset:x},fff".encode("ascii")
        reply = rsp_transact(sock, query)
        if not reply:
            raise BridgeError("empty reply to qXfer:features:read:target.xml")
        prefix = reply[0:1]
        if prefix not in (b"m", b"l"):
            raise BridgeError(
                f"unexpected qXfer prefix {reply[:4]!r} while reading target.xml"
            )
        chunk = reply[1:]
        if len(buf) + len(chunk) > MAX_TARGET_XML_BYTES:
            raise BridgeError("target.xml exceeded bounded transfer limit")
        buf.extend(chunk)
        offset += len(chunk)
        if prefix == b"l":
            return bytes(buf)
        if not chunk:
            raise BridgeError("stalled qXfer transfer (zero-length 'm' chunk)")
    raise BridgeError("target.xml exceeded maximum chunk count")


def parse_and_validate_target_xml(xml_bytes: bytes) -> tuple[str | None, int, int, bool, list[str]]:
    """Validate structural invariants of the canonical mips:5900 target.xml."""
    errors: list[str] = []
    try:
        root = ET.fromstring(xml_bytes.decode("utf-8"))
    except (UnicodeDecodeError, ET.ParseError) as exc:
        return None, 0, 0, False, [f"invalid target.xml XML: {exc}"]

    arch_elem = root.find("architecture")
    architecture = arch_elem.text.strip() if (arch_elem is not None and arch_elem.text) else None
    if architecture != CANONICAL_ARCHITECTURE:
        errors.append(
            f"architecture mismatch: expected '{CANONICAL_ARCHITECTURE}', got {architecture!r}"
        )

    reg_bits: dict[int, int] = {}
    has_ee_ext = False
    for feature in root.findall("feature"):
        if feature.attrib.get("name") == CANONICAL_EE_EXTENSION_FEATURE:
            has_ee_ext = True
        for reg in feature.findall("reg"):
            try:
                regnum = int(reg.attrib["regnum"])
                bitsize = int(reg.attrib["bitsize"])
            except (KeyError, ValueError):
                errors.append("register element missing numeric regnum or bitsize")
                continue
            if regnum in reg_bits:
                errors.append(f"duplicate regnum {regnum} in target.xml")
            if bitsize <= 0 or (bitsize % 8) != 0:
                errors.append(f"non-byte-aligned bitsize {bitsize} for regnum {regnum}")
            reg_bits[regnum] = bitsize

    if not has_ee_ext:
        errors.append(f"missing required feature '{CANONICAL_EE_EXTENSION_FEATURE}'")

    reg_count = len(reg_bits)
    if reg_count != CANONICAL_REGISTER_COUNT:
        errors.append(
            f"register count mismatch: expected {CANONICAL_REGISTER_COUNT}, got {reg_count}"
        )
    elif sorted(reg_bits.keys()) != list(range(CANONICAL_REGISTER_COUNT)):
        errors.append("register numbers are not contiguous 0..108")

    declared_bytes = sum(reg_bits.values()) // 8
    if declared_bytes != CANONICAL_GPACKET_BYTES:
        errors.append(
            f"declared g-packet size mismatch: expected {CANONICAL_GPACKET_BYTES}, got {declared_bytes}"
        )

    return architecture, reg_count, declared_bytes, has_ee_ext, errors


def probe_rsp_endpoint(
    host: str = DEFAULT_HOST,
    port: int = DEFAULT_PORT,
    timeout: float = DEFAULT_TIMEOUT_SECONDS,
    check_read_only: bool = True,
    detach: bool = True,
) -> RspProbeReport:
    """Connect to a loopback PCSX2-Omega GDB endpoint and verify wire parity."""
    clean_host = validate_loopback_host(host)
    clean_port = validate_port(port)
    clean_timeout = validate_timeout(timeout)

    errors: list[str] = []
    qsupported_text = ""
    xml_bytes = b""
    xml_sha256 = ""
    xml_sha_ok = False
    architecture: str | None = None
    reg_count = 0
    declared_gpacket_bytes = 0
    has_ee_ext = False
    stop_reply_valid = False
    gpacket_bytes = 0
    gpacket_size_matches = False
    read_only_enforced: bool | None = None
    read_only_reply: str | None = None
    detached_cleanly = False

    try:
        with socket.create_connection((clean_host, clean_port), timeout=clean_timeout) as sock:
            sock.settimeout(clean_timeout)
            try:
                sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            except OSError:
                pass

            qsup = rsp_transact(
                sock, b"qSupported:multiprocess+;swbreak+;qXfer:features:read+"
            )
            qsupported_text = qsup.decode("ascii", errors="replace")
            if "qXfer:features:read+" not in qsupported_text:
                errors.append("endpoint did not advertise qXfer:features:read+")

            xml_bytes = _fetch_target_xml(sock)
            xml_sha256 = hashlib.sha256(xml_bytes).hexdigest()
            if len(xml_bytes) != CANONICAL_TARGET_XML_BYTES:
                errors.append(
                    f"target.xml byte length mismatch: expected {CANONICAL_TARGET_XML_BYTES}, got {len(xml_bytes)}"
                )
            xml_sha_ok = xml_sha256 == CANONICAL_TARGET_XML_SHA256
            if not xml_sha_ok:
                errors.append(
                    f"target.xml SHA-256 mismatch: expected {CANONICAL_TARGET_XML_SHA256}, got {xml_sha256}"
                )

            (
                architecture,
                reg_count,
                declared_gpacket_bytes,
                has_ee_ext,
                xml_errors,
            ) = parse_and_validate_target_xml(xml_bytes)
            errors.extend(xml_errors)

            stop_raw = rsp_transact(sock, b"?")
            stop_text = stop_raw.decode("ascii", errors="replace")
            stop_reply_valid = (
                len(stop_text) >= 3
                and stop_text[0] in ("S", "T")
                and all(c in "0123456789abcdefABCDEF" for c in stop_text[1:3])
            )
            if not stop_reply_valid:
                errors.append(f"unexpected stop-reason reply to '?': {stop_text!r}")

            g_raw = rsp_transact(sock, b"g")
            try:
                g_text = g_raw.decode("ascii")
                if (
                    not g_text
                    or (len(g_text) % 2) != 0
                    or any(c not in "0123456789abcdefABCDEF" for c in g_text)
                ):
                    raise ValueError("non-hex or whitespace byte in 'g' reply")
                decoded_g = bytes.fromhex(g_text)
                gpacket_bytes = len(decoded_g)
            except (UnicodeDecodeError, ValueError):
                errors.append("reply to 'g' was not valid hexadecimal")
            else:
                gpacket_size_matches = gpacket_bytes == CANONICAL_GPACKET_BYTES
                if not gpacket_size_matches:
                    errors.append(
                        f"g-packet length mismatch: expected {CANONICAL_GPACKET_BYTES} bytes, got {gpacket_bytes}"
                    )

            if check_read_only:
                # Write attempt to r0 (hardwired zero on MIPS) verifies read-only refusal
                # without risking guest mutation on compliant stubs.
                ro_raw = rsp_transact(sock, b"P0=0000000000000000")
                read_only_reply = ro_raw.decode("ascii", errors="replace")
                if read_only_reply == "OK":
                    read_only_enforced = False
                    errors.append("endpoint accepted register write ('P0=...'), violating read-only posture")
                elif read_only_reply == "" or read_only_reply.startswith("E"):
                    read_only_enforced = True
                else:
                    read_only_enforced = False
                    errors.append(
                        f"unexpected reply to read-only write probe: {read_only_reply!r}"
                    )

            if detach:
                detach_raw = rsp_transact(sock, b"D")
                detached_cleanly = detach_raw == b"OK"
                if not detached_cleanly:
                    errors.append(
                        f"clean detach ('D') did not reply OK: {detach_raw!r}"
                    )
    except (OSError, BridgeError) as exc:
        errors.append(str(exc))

    return RspProbeReport(
        ok=len(errors) == 0,
        host=clean_host,
        port=clean_port,
        qsupported=qsupported_text,
        target_xml_bytes=len(xml_bytes),
        target_xml_sha256=xml_sha256,
        target_xml_sha256_matches=xml_sha_ok,
        architecture=architecture,
        register_count=reg_count,
        declared_gpacket_bytes=declared_gpacket_bytes,
        has_ee_extension_feature=has_ee_ext,
        stop_reply_valid=stop_reply_valid,
        gpacket_bytes=gpacket_bytes,
        gpacket_size_matches=gpacket_size_matches,
        read_only_enforced=read_only_enforced,
        read_only_reply=read_only_reply,
        detached_cleanly=detached_cleanly,
        errors=errors,
    )


def _ps_single_quote(value: str) -> str:
    """Wrap a path/value in PowerShell single quotes so $ and backticks never expand."""
    if "\r" in value or "\n" in value or "\x00" in value:
        raise BridgeError("launch-plan value must not contain newlines or NUL bytes")
    return "'" + value.replace("'", "''") + "'"


def format_launch_plan(
    pcsx2_bin: str = "<PCSX2_UNIFIED_GDB_EXE>",
    resymbol_dir: str = "<RESYMBOL_WORKTREE>",
    port: int = DEFAULT_PORT,
    elf_path: str = "<PRIVATE_PS2_EE_ELF>",
    report_output: str = "<NEW_PRIVATE_REPORT_JSON>",
    profile: str = SUPPORTED_OBSERVER_PROFILES[0],
) -> str:
    """Render copy-paste PowerShell 5.1 launch commands with zero hardcoded user paths."""
    clean_port = validate_port(port)
    if profile not in SUPPORTED_OBSERVER_PROFILES:
        raise BridgeError(f"unsupported R5900 observer profile: {profile!r}")

    q_pcsx2 = _ps_single_quote(pcsx2_bin)
    q_resymbol = _ps_single_quote(resymbol_dir)
    q_report = _ps_single_quote(report_output)
    q_elf = _ps_single_quote(elf_path)

    lines = [
        "# PCSX2-Omega <-> ReSymbol Turnkey Launch Plan (Windows PowerShell 5.1)",
        "# Keep BIOS, disc images, savestates, and private reports OUTSIDE every Git worktree.",
        "",
        "# 1. Run preflight (binary markers + port + mutual-exclusion check):",
        f"python -B tools/pcsx2_resymbol_bridge.py preflight --pcsx2-bin {q_pcsx2} --port {clean_port} --env OMEGA_GDB_RSP=1 --env OMEGA_GDB_RSP_PORT={clean_port}",
        "",
        "# 2. Launch PCSX2-Omega with GDB RSP enabled (and conflicting trace vars cleared):",
        "Remove-Item Env:OMEGA_VUM_TRACE,Env:OMEGA_FRONTEND_TRACE,Env:OMEGA_SCENE_TRACE -ErrorAction SilentlyContinue",
        "$env:OMEGA_GDB_RSP = '1'",
        f"$env:OMEGA_GDB_RSP_PORT = '{clean_port}'",
        f"& {q_pcsx2}",
        "# Boot the owned title in PCSX2-Omega (do NOT combine with -gsdump* flags).",
        "",
        "# 3. Probe the live loopback GDB endpoint (verifies 9,018-byte mips:5900 XML, 708-byte g-packet, read-only posture):",
        f"python -B tools/pcsx2_resymbol_bridge.py probe-rsp --host 127.0.0.1 --port {clean_port}",
        "",
        "# 4. Launch ReSymbol Workbench and connect to 127.0.0.1:" + str(clean_port) + ":",
        f"Push-Location {q_resymbol}; cargo run -p resymbol-workbench; Pop-Location",
        "",
        "# 5. Optional: static deterministic PS2 EE observer-site scan (never executes the ELF):",
        f"Push-Location {q_resymbol}; cargo run -p resymbol-cli -- ps2 observe --profile {profile} --output {q_report} {q_elf}; Pop-Location",
    ]
    return "\n".join(lines) + "\n"


def _parse_env_pairs(pairs: Sequence[str], include_process_env: bool) -> dict[str, str]:
    env: dict[str, str] = dict(os.environ) if include_process_env else {}
    for item in pairs:
        if "=" not in item:
            raise BridgeError(f"--env entry must be KEY=VALUE, got {item!r}")
        key, value = item.split("=", 1)
        if not key:
            raise BridgeError("--env key must not be empty")
        env[key] = value
    return env


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="pcsx2_resymbol_bridge.py",
        description=(
            "Preflight, loopback RSP wire-parity probe, and launch planner for "
            "PCSX2-Omega <-> ReSymbol native PS2 debugging."
        ),
    )
    sub = parser.add_subparsers(dest="command", required=True)

    pf = sub.add_parser(
        "preflight",
        help="Validate PCSX2 binary markers, loopback port availability, and GDB/trace mutual exclusion.",
    )
    pf.add_argument("--pcsx2-bin", type=Path, help="Path to the built PCSX2-Omega executable.")
    pf.add_argument("--host", default=DEFAULT_HOST, help="Loopback host (default: 127.0.0.1).")
    pf.add_argument("--port", type=int, default=DEFAULT_PORT, help="TCP port (default: 1234).")
    pf.add_argument(
        "--skip-port-check",
        action="store_true",
        help="Skip live loopback port bind check.",
    )
    pf.add_argument(
        "--use-process-env",
        action="store_true",
        help="Inspect current process environment in addition to explicit --env pairs.",
    )
    pf.add_argument(
        "--env",
        action="append",
        default=[],
        metavar="KEY=VALUE",
        help="Environment variable entry to validate (repeatable).",
    )
    pf.add_argument(
        "--pcsx2-arg",
        action="append",
        default=[],
        metavar="ARG",
        help="Planned PCSX2 CLI argument to validate against GDB mutual exclusion (repeatable).",
    )
    pf.add_argument("--json", action="store_true", help="Emit structured JSON output.")

    pr = sub.add_parser(
        "probe-rsp",
        help="Connect to a loopback PCSX2-Omega GDB endpoint and verify mips:5900 wire parity.",
    )
    pr.add_argument("--host", default=DEFAULT_HOST, help="Loopback host (default: 127.0.0.1).")
    pr.add_argument("--port", type=int, default=DEFAULT_PORT, help="TCP port (default: 1234).")
    pr.add_argument(
        "--timeout",
        type=float,
        default=DEFAULT_TIMEOUT_SECONDS,
        help="Socket timeout in seconds (default: 3.0).",
    )
    pr.add_argument(
        "--skip-readonly-check",
        action="store_true",
        help="Skip the P0 register-write refusal check.",
    )
    pr.add_argument(
        "--no-detach",
        action="store_true",
        help="Do not send 'D' before closing the probe socket.",
    )
    pr.add_argument("--json", action="store_true", help="Emit structured JSON output.")

    lp = sub.add_parser(
        "print-launch-plan",
        help="Print copy-paste PowerShell launch commands for PCSX2-Omega + ReSymbol.",
    )
    lp.add_argument(
        "--pcsx2-bin",
        default="<PCSX2_UNIFIED_GDB_EXE>",
        help="PCSX2 executable path or placeholder.",
    )
    lp.add_argument(
        "--resymbol-dir",
        default="<RESYMBOL_WORKTREE>",
        help="ReSymbol checkout directory or placeholder.",
    )
    lp.add_argument("--port", type=int, default=DEFAULT_PORT, help="TCP port (default: 1234).")
    lp.add_argument(
        "--elf-path",
        default="<PRIVATE_PS2_EE_ELF>",
        help="Private PS2 EE ELF path or placeholder for static ps2 observe.",
    )
    lp.add_argument(
        "--report-output",
        default="<NEW_PRIVATE_REPORT_JSON>",
        help="Private observer report output path or placeholder.",
    )
    lp.add_argument(
        "--profile",
        default=SUPPORTED_OBSERVER_PROFILES[0],
        choices=SUPPORTED_OBSERVER_PROFILES,
        help="Exact bundled R5900 decoder profile for ps2 observe.",
    )

    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = _build_parser()
    args = parser.parse_args(argv)

    try:
        if args.command == "preflight":
            clean_host = validate_loopback_host(args.host)
            clean_port = validate_port(args.port)
            env = _parse_env_pairs(args.env, include_process_env=args.use_process_env)
            if args.pcsx2_bin is not None:
                marker_report = scan_binary_markers(args.pcsx2_bin)
            else:
                marker_report = BinaryMarkerReport(
                    checked=False,
                    all_present=True,
                    present_markers=[],
                    missing_markers=[],
                )
            me_report = validate_mutual_exclusion(env, args.pcsx2_arg)
            if args.skip_port_check:
                port_report = PortCheckReport(
                    checked=False,
                    host=clean_host,
                    port=clean_port,
                    available=None,
                    detail="port check skipped",
                )
            else:
                port_report = check_port_available(clean_host, clean_port)

            overall_ok = (
                marker_report.all_present
                and me_report.ok
                and (not port_report.checked or bool(port_report.available))
            )
            report = PreflightReport(
                ok=overall_ok,
                binary_markers=marker_report,
                mutual_exclusion=me_report,
                port_check=port_report,
            )
            if args.json:
                print(json.dumps(asdict(report), indent=2, sort_keys=True))
            else:
                status = "OK" if report.ok else "FAILED"
                print(f"preflight: {status}")
                if marker_report.checked:
                    print(
                        f"  binary markers: {len(marker_report.present_markers)}/{len(REQUIRED_BINARY_MARKERS)} present"
                    )
                    if marker_report.missing_markers:
                        print(f"  missing markers: {', '.join(marker_report.missing_markers)}")
                print(f"  mutual exclusion: {'ok' if me_report.ok else 'CONFLICT'}")
                for err in me_report.errors:
                    print(f"    - {err}")
                print(f"  port {clean_host}:{clean_port}: {port_report.detail}")
            return 0 if report.ok else 1

        if args.command == "probe-rsp":
            report = probe_rsp_endpoint(
                host=args.host,
                port=args.port,
                timeout=args.timeout,
                check_read_only=not args.skip_readonly_check,
                detach=not args.no_detach,
            )
            if args.json:
                print(json.dumps(asdict(report), indent=2, sort_keys=True))
            else:
                status = "OK" if report.ok else "FAILED"
                print(f"probe-rsp ({report.host}:{report.port}): {status}")
                print(
                    f"  target.xml: {report.target_xml_bytes} bytes, sha256={report.target_xml_sha256} (match={report.target_xml_sha256_matches})"
                )
                print(
                    f"  schema: arch={report.architecture}, regs={report.register_count}, g={report.gpacket_bytes}/{report.declared_gpacket_bytes} bytes"
                )
                print(
                    f"  stop_reply_valid={report.stop_reply_valid}, read_only_enforced={report.read_only_enforced} ({report.read_only_reply}), detached={report.detached_cleanly}"
                )
                for err in report.errors:
                    print(f"  error: {err}")
            return 0 if report.ok else 1

        if args.command == "print-launch-plan":
            plan = format_launch_plan(
                pcsx2_bin=args.pcsx2_bin,
                resymbol_dir=args.resymbol_dir,
                port=args.port,
                elf_path=args.elf_path,
                report_output=args.report_output,
                profile=args.profile,
            )
            sys.stdout.write(plan)
            return 0
    except BridgeError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    return 1


if __name__ == "__main__":
    raise SystemExit(main())
