"""Synthetic unit and live-loopback tests for tools/pcsx2_resymbol_bridge.py."""

from __future__ import annotations

import contextlib
import hashlib
import io
import json
import socket
import tempfile
import threading
import unittest
from pathlib import Path

import sys

TOOLS_DIR = Path(__file__).resolve().parents[1]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import pcsx2_resymbol_bridge as bridge  # noqa: E402


def build_canonical_target_xml() -> bytes:
    """Reproduce PCSX2 OmegaGdbRSP::BuildTargetXml() byte-for-byte."""
    lines: list[str] = [
        '<?xml version="1.0"?>',
        '<!DOCTYPE target SYSTEM "gdb-target.dtd">',
        '<target version="1.0">',
        '  <architecture>mips:5900</architecture>',
        '  <feature name="org.gnu.gdb.mips.cpu">',
    ]
    for i in range(32):
        lines.append(
            f'    <reg name="r{i}" bitsize="64" regnum="{i}" type="uint64" group="general"/>'
        )
    lines.append('    <reg name="lo" bitsize="64" regnum="33" type="uint64" group="general"/>')
    lines.append('    <reg name="hi" bitsize="64" regnum="34" type="uint64" group="general"/>')
    lines.append('    <reg name="pc" bitsize="32" regnum="37" type="code_ptr" group="general"/>')
    lines.append('  </feature>')
    lines.append('  <feature name="org.gnu.gdb.mips.cp0">')
    lines.append('    <reg name="status" bitsize="32" regnum="32" type="uint32" group="system"/>')
    lines.append('    <reg name="badvaddr" bitsize="32" regnum="35" type="uint32" group="system"/>')
    lines.append('    <reg name="cause" bitsize="32" regnum="36" type="uint32" group="system"/>')
    lines.append('  </feature>')
    lines.append('  <feature name="org.gnu.gdb.mips.fpu">')
    for i in range(32):
        lines.append(
            f'    <reg name="f{i}" bitsize="32" regnum="{38 + i}" type="ieee_single" group="float"/>'
        )
    lines.append('    <reg name="fcsr" bitsize="32" regnum="70" type="uint32" group="float"/>')
    lines.append('    <reg name="fir" bitsize="32" regnum="71" type="uint32" group="float"/>')
    lines.append('  </feature>')
    lines.append('  <feature name="org.openomega.ps2.ee">')
    lines.append('    <reg name="epc" bitsize="32" regnum="72" type="uint32" group="system"/>')
    for i in range(32):
        lines.append(
            f'    <reg name="r{i}_upper" bitsize="64" regnum="{73 + i}" type="uint64" group="general"/>'
        )
    lines.append('    <reg name="lo_upper" bitsize="64" regnum="105" type="uint64" group="general"/>')
    lines.append('    <reg name="hi_upper" bitsize="64" regnum="106" type="uint64" group="general"/>')
    lines.append('    <reg name="sa" bitsize="32" regnum="107" type="uint32" group="general"/>')
    lines.append('    <reg name="fpu_acc" bitsize="32" regnum="108" type="ieee_single" group="float"/>')
    lines.append('  </feature>')
    lines.append('</target>')
    return ("\n".join(lines) + "\n").encode("utf-8")


class MockPcsx2RspServer:
    """Loopback TCP server speaking the exact PCSX2 OmegaGdbRSP wire dialect."""

    def __init__(
        self,
        *,
        target_xml: bytes | None = None,
        gpacket_bytes: bytes | None = None,
        gpacket_raw: bytes | None = None,
        read_only_reply: bytes = b"E03",
        stop_reply: bytes = b"S05",
    ) -> None:
        self.target_xml = target_xml if target_xml is not None else build_canonical_target_xml()
        self.gpacket_bytes = (
            gpacket_bytes if gpacket_bytes is not None else bytes(bridge.CANONICAL_GPACKET_BYTES)
        )
        self.gpacket_raw = gpacket_raw
        self.read_only_reply = read_only_reply
        self.stop_reply = stop_reply
        self.received_packets: list[str] = []
        self._sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._sock.bind(("127.0.0.1", 0))
        self._sock.listen(1)
        self._sock.settimeout(5.0)
        self.port: int = self._sock.getsockname()[1]
        self._thread = threading.Thread(target=self._serve, daemon=True)

    def __enter__(self) -> MockPcsx2RspServer:
        self._thread.start()
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        self._thread.join(timeout=5.0)
        self._sock.close()

    def _serve(self) -> None:
        try:
            conn, _ = self._sock.accept()
        except OSError:
            return
        with conn:
            conn.settimeout(5.0)
            while True:
                ch = conn.recv(1)
                if not ch:
                    return
                if ch != b"$":
                    continue
                payload = bytearray()
                checksum = 0
                escaped = False
                while True:
                    b = conn.recv(1)
                    if not b:
                        return
                    val = b[0]
                    if not escaped and val == ord("#"):
                        break
                    checksum = (checksum + val) & 0xFF
                    if escaped:
                        payload.append(val ^ 0x20)
                        escaped = False
                    elif val == ord("}"):
                        escaped = True
                    else:
                        payload.append(val)
                csum_hex = conn.recv(2)
                if len(csum_hex) < 2:
                    return
                if int(csum_hex.decode("ascii"), 16) != checksum:
                    conn.sendall(b"-")
                    continue
                conn.sendall(b"+")
                pkt = payload.decode("ascii")
                self.received_packets.append(pkt)
                reply, close_after = self._dispatch(pkt)
                if reply is not None:
                    conn.sendall(bridge.frame_rsp_packet(reply))
                if close_after:
                    return

    def _dispatch(self, pkt: str) -> tuple[bytes | None, bool]:
        if pkt == "qSupported" or pkt.startswith("qSupported:"):
            return b"PacketSize=1000;qXfer:features:read+", False
        if pkt.startswith("qXfer:features:read:target.xml:"):
            off_hex, len_hex = pkt.split(":", 4)[4].split(",", 1)
            offset = int(off_hex, 16)
            length = min(int(len_hex, 16), 0x0FFF)
            if offset >= len(self.target_xml) or length == 0:
                return b"l", False
            chunk = self.target_xml[offset : offset + length]
            prefix = b"m" if offset + len(chunk) < len(self.target_xml) else b"l"
            return prefix + chunk, False
        if pkt == "?":
            return self.stop_reply, False
        if pkt == "g":
            if self.gpacket_raw is not None:
                return self.gpacket_raw, False
            return self.gpacket_bytes.hex().encode("ascii"), False
        if pkt and pkt[0] in ("G", "P", "M", "X"):
            return self.read_only_reply, False
        if pkt == "D":
            return b"OK", True
        if pkt == "k":
            return None, True
        return b"", False


class Pcsx2ResymbolBridgeTests(unittest.TestCase):
    def test_canonical_target_xml_matches_pinned_sha256_and_size(self) -> None:
        xml = build_canonical_target_xml()
        self.assertEqual(len(xml), bridge.CANONICAL_TARGET_XML_BYTES)
        self.assertEqual(hashlib.sha256(xml).hexdigest(), bridge.CANONICAL_TARGET_XML_SHA256)

    def test_binary_marker_scan_detects_all_8_required_markers_and_missing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            full_bin = Path(tmp) / "pcsx2_unified_synth.bin"
            # Mix ASCII and UTF-16LE encodings just like MSVC + Qt string literals.
            blob = b"\x00".join(
                m.encode("utf-16le") if m == "gsdumpframes" else m.encode("ascii")
                for m in bridge.REQUIRED_BINARY_MARKERS
            )
            full_bin.write_bytes(b"HEADER" + blob + b"TRAILER")

            ok_report = bridge.scan_binary_markers(full_bin)
            self.assertTrue(ok_report.checked)
            self.assertTrue(ok_report.all_present)
            self.assertEqual(ok_report.missing_markers, [])
            self.assertEqual(len(ok_report.present_markers), 8)

            partial_bin = Path(tmp) / "pcsx2_no_gdb_synth.bin"
            partial_bin.write_bytes(b"OMEGA_VUM_TRACE\x00OMEGA_FRONTEND_TRACE\x00gsdumpframes")
            bad_report = bridge.scan_binary_markers(partial_bin)
            self.assertFalse(bad_report.all_present)
            self.assertIn("OMEGA_GDB_RSP", bad_report.missing_markers)
            self.assertIn("mips:5900", bad_report.missing_markers)

    def test_mutual_exclusion_rejects_trace_env_gsdump_args_and_bad_values(self) -> None:
        clean = bridge.validate_mutual_exclusion(
            {"OMEGA_GDB_RSP": "1", "OMEGA_GDB_RSP_PORT": "1234"},
            ["-batch"],
        )
        self.assertTrue(clean.ok)
        self.assertTrue(clean.gdb_requested)

        for conflict_key in (
            "OMEGA_VUM_TRACE",
            "OMEGA_FRONTEND_TRACE",
            "OMEGA_SCENE_TRACE",
            "OMEGA_SCENE_SPANS",
        ):
            res = bridge.validate_mutual_exclusion(
                {"OMEGA_GDB_RSP": "1", conflict_key: "1"},
                [],
            )
            self.assertFalse(res.ok, f"expected conflict for {conflict_key}")

        for flag in (
            "-gsdumpdir",
            "-gsdumpframes",
            "-gsdumprange=10-20",
            "-gsdumpevery",
            "-gsdumpstop",
            "--gsdumpframes",
        ):
            res = bridge.validate_mutual_exclusion({"OMEGA_GDB_RSP": "1"}, [flag])
            self.assertFalse(res.ok, f"expected conflict for {flag}")

        bad_enable = bridge.validate_mutual_exclusion({"OMEGA_GDB_RSP": "true"}, [])
        self.assertFalse(bad_enable.ok)

        bad_port = bridge.validate_mutual_exclusion(
            {"OMEGA_GDB_RSP": "1", "OMEGA_GDB_RSP_PORT": "70000"}, []
        )
        self.assertFalse(bad_port.ok)

    def test_non_loopback_host_is_rejected(self) -> None:
        with self.assertRaises(bridge.BridgeError):
            bridge.validate_loopback_host("0.0.0.0")
        with self.assertRaises(bridge.BridgeError):
            bridge.validate_loopback_host("192.168.1.50")
        self.assertEqual(bridge.validate_loopback_host("127.0.0.1"), "127.0.0.1")
        self.assertEqual(bridge.validate_loopback_host("localhost"), "127.0.0.1")

    def test_port_availability_detects_bound_loopback_socket(self) -> None:
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as occupied:
            occupied.bind(("127.0.0.1", 0))
            occupied.listen(1)
            port = occupied.getsockname()[1]
            busy = bridge.check_port_available("127.0.0.1", port)
            self.assertFalse(busy.available)

        free = bridge.check_port_available("127.0.0.1", port)
        self.assertTrue(free.available)

    def test_probe_rsp_succeeds_against_loopback_mock_pcsx2(self) -> None:
        # Fill g-packet with non-zero synthetic bytes; probe must verify 708 bytes
        # without ever leaking register values into its JSON report.
        synth_g = bytes((i * 37) & 0xFF for i in range(bridge.CANONICAL_GPACKET_BYTES))
        with MockPcsx2RspServer(gpacket_bytes=synth_g, read_only_reply=b"E03") as server:
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                rc = bridge.main(
                    ["probe-rsp", "--host", "127.0.0.1", "--port", str(server.port), "--json"]
                )
            self.assertEqual(rc, 0, buf.getvalue())
            data = json.loads(buf.getvalue())
            self.assertTrue(data["ok"])
            self.assertEqual(data["target_xml_bytes"], 9018)
            self.assertTrue(data["target_xml_sha256_matches"])
            self.assertEqual(data["architecture"], "mips:5900")
            self.assertEqual(data["register_count"], 109)
            self.assertEqual(data["gpacket_bytes"], 708)
            self.assertTrue(data["gpacket_size_matches"])
            self.assertTrue(data["stop_reply_valid"])
            self.assertTrue(data["read_only_enforced"])
            self.assertEqual(data["read_only_reply"], "E03")
            self.assertTrue(data["detached_cleanly"])
            # Ensure no raw register hex leaked into JSON output.
            self.assertNotIn(synth_g[:16].hex(), buf.getvalue())
            self.assertIn("?", server.received_packets)
            self.assertIn("g", server.received_packets)
            self.assertIn("D", server.received_packets)

    def test_probe_rsp_fails_on_writable_endpoint_or_schema_drift(self) -> None:
        with MockPcsx2RspServer(read_only_reply=b"OK") as writable_server:
            report = bridge.probe_rsp_endpoint("127.0.0.1", writable_server.port)
            self.assertFalse(report.ok)
            self.assertFalse(report.read_only_enforced)

        drifted_xml = build_canonical_target_xml().replace(b"mips:5900", b"mips:4000")
        with MockPcsx2RspServer(target_xml=drifted_xml) as drifted_server:
            report = bridge.probe_rsp_endpoint("127.0.0.1", drifted_server.port)
            self.assertFalse(report.ok)
            self.assertFalse(report.target_xml_sha256_matches)

        short_g = bytes(704)
        with MockPcsx2RspServer(gpacket_bytes=short_g) as short_server:
            report = bridge.probe_rsp_endpoint("127.0.0.1", short_server.port)
            self.assertFalse(report.ok)
            self.assertFalse(report.gpacket_size_matches)

        whitespace_g = b" ".join(b"00" for _ in range(bridge.CANONICAL_GPACKET_BYTES))
        with MockPcsx2RspServer(gpacket_raw=whitespace_g) as ws_server:
            report = bridge.probe_rsp_endpoint("127.0.0.1", ws_server.port)
            self.assertFalse(report.ok)
            self.assertFalse(report.gpacket_size_matches)

    def test_timeout_rejects_nan_and_launch_plan_uses_powershell_single_quotes(self) -> None:
        for bad_timeout in (float("nan"), float("inf"), float("-inf"), 0.0, -1.0, True):
            with self.subTest(timeout=bad_timeout):
                with self.assertRaises(bridge.BridgeError):
                    bridge.validate_timeout(bad_timeout)

        plan = bridge.format_launch_plan(
            pcsx2_bin="C:/Tools/O'Brien/$env:PWN/`tick/pcsx2.exe",
            resymbol_dir="C:/Tools/$dir/ReSymbol",
            port=2345,
            elf_path="C:/Priv/$elf.elf",
            report_output="C:/Priv/$out.json",
        )
        self.assertIn("'C:/Tools/O''Brien/$env:PWN/`tick/pcsx2.exe'", plan)
        self.assertIn("Push-Location 'C:/Tools/$dir/ReSymbol'", plan)
        self.assertNotIn('"$', plan)
        with self.assertRaises(bridge.BridgeError):
            bridge.format_launch_plan(pcsx2_bin="bad\npath.exe")

    def test_print_launch_plan_cli_and_preflight_cli(self) -> None:
        plan_out = io.StringIO()
        with contextlib.redirect_stdout(plan_out):
            rc = bridge.main(["print-launch-plan", "--port", "2345"])
        self.assertEqual(rc, 0)
        text = plan_out.getvalue()
        self.assertIn("OMEGA_GDB_RSP = '1'", text)
        self.assertIn("OMEGA_GDB_RSP_PORT = '2345'", text)
        self.assertIn("127.0.0.1:2345", text)
        self.assertIn("resymbol-workbench", text)
        self.assertIn("ps2 observe", text)

        with tempfile.TemporaryDirectory() as tmp:
            bin_path = Path(tmp) / "pcsx2.bin"
            bin_path.write_bytes(b"\x00".join(m.encode("ascii") for m in bridge.REQUIRED_BINARY_MARKERS))
            pf_out = io.StringIO()
            with contextlib.redirect_stdout(pf_out):
                rc = bridge.main(
                    [
                        "preflight",
                        "--pcsx2-bin",
                        str(bin_path),
                        "--skip-port-check",
                        "--env",
                        "OMEGA_GDB_RSP=1",
                        "--json",
                    ]
                )
            self.assertEqual(rc, 0, pf_out.getvalue())
            pf_data = json.loads(pf_out.getvalue())
            self.assertTrue(pf_data["ok"])
            self.assertTrue(pf_data["binary_markers"]["all_present"])

            bad_out = io.StringIO()
            with contextlib.redirect_stdout(bad_out):
                rc_bad = bridge.main(
                    [
                        "preflight",
                        "--pcsx2-bin",
                        str(bin_path),
                        "--skip-port-check",
                        "--env",
                        "OMEGA_GDB_RSP=1",
                        "--env",
                        "OMEGA_SCENE_TRACE=1",
                    ]
                )
            self.assertEqual(rc_bad, 1)


if __name__ == "__main__":
    unittest.main()
