cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED OMEGA_MP_NODE_EXECUTABLE OR OMEGA_MP_NODE_EXECUTABLE STREQUAL "")
    message(FATAL_ERROR "OMEGA_MP_NODE_EXECUTABLE is required")
endif()
if(NOT IS_ABSOLUTE "${OMEGA_MP_NODE_EXECUTABLE}" OR
   NOT EXISTS "${OMEGA_MP_NODE_EXECUTABLE}" OR
   IS_DIRECTORY "${OMEGA_MP_NODE_EXECUTABLE}")
    message(FATAL_ERROR "OMEGA_MP_NODE_EXECUTABLE must name an existing absolute file")
endif()
if(NOT DEFINED OMEGA_TEST_WORK_ROOT OR OMEGA_TEST_WORK_ROOT STREQUAL "")
    message(FATAL_ERROR "OMEGA_TEST_WORK_ROOT is required")
endif()

find_program(OMEGA_PYTHON_EXECUTABLE NAMES python3 python REQUIRED)

file(REMOVE_RECURSE "${OMEGA_TEST_WORK_ROOT}")
file(MAKE_DIRECTORY "${OMEGA_TEST_WORK_ROOT}")

set(runner_script "${OMEGA_TEST_WORK_ROOT}/run_mp_node_contract.py")
file(WRITE "${runner_script}" [=[
from __future__ import annotations

import json
import os
import pathlib
import socket
import subprocess
import sys
import time


def assert_true(cond: bool, msg: str) -> None:
    if not cond:
        raise AssertionError(msg)


def wait_for_port_file(
    port_file: pathlib.Path,
    host_proc: subprocess.Popen[str],
    deadline_sec: float = 5.0,
) -> int:
    end = time.monotonic() + deadline_sec
    while time.monotonic() < end:
        if host_proc.poll() is not None:
            out, err = host_proc.communicate(timeout=2)
            raise AssertionError(
                f"host exited early rc={host_proc.returncode} out={out!r} err={err!r}"
            )
        try:
            text = port_file.read_text(encoding="utf-8").strip()
        except FileNotFoundError:
            pass
        except PermissionError:
            # Windows can briefly deny the first open as the file appears.
            # Keep polling the host under the same deadline and range checks.
            if os.name != "nt":
                raise
        else:
            if text.isdigit():
                port = int(text)
                if 1 <= port <= 65535:
                    return port
        time.sleep(0.01)
    host_proc.kill()
    out, err = host_proc.communicate(timeout=2)
    raise AssertionError(f"timed out waiting for port file: out={out!r} err={err!r}")


def parse_json_output(stdout: str, label: str) -> dict:
    assert_true(bool(stdout.strip()), f"{label}: empty stdout")
    data = json.loads(stdout)
    assert_true(isinstance(data, dict), f"{label}: stdout is not a JSON object")
    return data


def test_two_process_loopback_session(exe: str, work: pathlib.Path) -> None:
    port_file = work / "canary_port_file_2p.port"
    host_proc = subprocess.Popen(
        [
            exe,
            "host",
            "--bind", "127.0.0.1",
            "--port", "0",
            "--name", "HostAlpha",
            "--expected-clients", "1",
            "--ticks", "5",
            "--port-file", str(port_file),
            "--timeout-ms", "8000",
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    try:
        bound_port = wait_for_port_file(port_file, host_proc)
        join_proc = subprocess.Popen(
            [
                exe,
                "join",
                "--host", "127.0.0.1",
                "--port", str(bound_port),
                "--name", "ClientBravo",
                "--ticks", "5",
                "--timeout-ms", "8000",
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        try:
            join_out, join_err = join_proc.communicate(timeout=10)
            host_out, host_err = host_proc.communicate(timeout=10)
        except Exception:
            join_proc.kill()
            raise
    except Exception:
        if host_proc.poll() is None:
            host_proc.kill()
        raise

    assert_true(
        host_proc.returncode == 0,
        f"2p host rc={host_proc.returncode} out={host_out!r} err={host_err!r}",
    )
    assert_true(
        join_proc.returncode == 0,
        f"2p join rc={join_proc.returncode} out={join_out!r} err={join_err!r}",
    )
    assert_true("canary_port_file_2p" not in host_out, "host stdout leaked port-file path")

    host_json = parse_json_output(host_out, "2p host")
    join_json = parse_json_output(join_out, "2p join")

    assert_true(host_json["role"] == "host", f"host role mismatch: {host_json}")
    assert_true(host_json["ok"] is True, f"host ok false: {host_json}")
    assert_true(host_json["bound_port"] == bound_port, f"host bound_port mismatch: {host_json}")
    assert_true(host_json["clients_joined"] == 1, f"host clients_joined != 1: {host_json}")
    assert_true(host_json["ticks_exchanged"] >= 5, f"host ticks_exchanged < 5: {host_json}")
    assert_true(host_json["packets_sent"] > 0 and host_json["packets_received"] > 0, f"host packets 0: {host_json}")
    assert_true(host_json["packets_rejected"] == 0, f"host packets_rejected != 0: {host_json}")

    assert_true(join_json["role"] == "join", f"join role mismatch: {join_json}")
    assert_true(join_json["ok"] is True, f"join ok false: {join_json}")
    assert_true(
        1 <= join_json["bound_port"] <= 65535 and join_json["bound_port"] != bound_port,
        f"join bound_port invalid: {join_json}",
    )
    assert_true(join_json["ticks_exchanged"] >= 5, f"join ticks_exchanged < 5: {join_json}")
    assert_true(join_json["packets_sent"] > 0 and join_json["packets_received"] > 0, f"join packets 0: {join_json}")
    assert_true(join_json["packets_rejected"] == 0, f"join packets_rejected != 0: {join_json}")


def test_three_process_loopback_session(exe: str, work: pathlib.Path) -> None:
    port_file = work / "host_3p.port"
    host_proc = subprocess.Popen(
        [
            exe,
            "host",
            "--bind", "127.0.0.1",
            "--port", "0",
            "--name", "SquadHost",
            "--expected-clients", "2",
            "--ticks", "6",
            "--port-file", str(port_file),
            "--timeout-ms", "8000",
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    clients: list[subprocess.Popen[str]] = []
    try:
        bound_port = wait_for_port_file(port_file, host_proc)
        for idx, name in enumerate(("ClientOne", "ClientTwo"), start=1):
            clients.append(
                subprocess.Popen(
                    [
                        exe,
                        "join",
                        "--host", "127.0.0.1",
                        "--port", str(bound_port),
                        "--name", name,
                        "--nonce", str(100 + idx),
                        "--ticks", "6",
                        "--timeout-ms", "8000",
                    ],
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                )
            )
        client_results = [proc.communicate(timeout=10) for proc in clients]
        host_out, host_err = host_proc.communicate(timeout=10)
    except Exception:
        if host_proc.poll() is None:
            host_proc.kill()
        for proc in clients:
            if proc.poll() is None:
                proc.kill()
        raise

    assert_true(
        host_proc.returncode == 0,
        f"3p host rc={host_proc.returncode} out={host_out!r} err={host_err!r}",
    )
    host_json = parse_json_output(host_out, "3p host")
    assert_true(host_json["ok"] is True, f"3p host not ok: {host_json}")
    assert_true(host_json["clients_joined"] == 2, f"3p host clients_joined != 2: {host_json}")
    assert_true(host_json["ticks_exchanged"] >= 6, f"3p host ticks_exchanged < 6: {host_json}")

    for idx, (proc, (c_out, c_err)) in enumerate(zip(clients, client_results), start=1):
        assert_true(
            proc.returncode == 0,
            f"3p client {idx} rc={proc.returncode} out={c_out!r} err={c_err!r}",
        )
        c_json = parse_json_output(c_out, f"3p client {idx}")
        assert_true(c_json["ok"] is True, f"3p client {idx} not ok: {c_json}")
        assert_true(c_json["ticks_exchanged"] >= 6, f"3p client {idx} ticks < 6: {c_json}")


def test_bad_usage_returns_64(exe: str) -> None:
    bad_invocations = [
        [],
        ["bogus"],
        ["host", "--name", "Host", "--expected-clients", "4", "--ticks", "1"],
        ["host", "--name", "Host", "--expected-clients", "9", "--ticks", "1"],
        ["host", "--name", "Host", "--expected-clients", "4294967297", "--ticks", "1"],
        ["host", "--name", "Host", "--expected-clients", "1", "--ticks", "4294967297"],
        ["host", "--name", "Host", "--expected-clients", "1", "--ticks", "0"],
        ["host", "--bind", "224.0.0.1", "--name", "Host", "--expected-clients", "1", "--ticks", "1"],
        ["join", "--host", "127.0.0.1", "--port", "0", "--name", "Cli", "--ticks", "1"],
        ["join", "--host", "127.0.0.1", "--port", "7777", "--ticks", "1"],
        ["join", "--host", "127.0.0.1", "--port", "7777", "--name", "Cli", "--ticks", "1", "--ticks", "2"],
        ["host", "--name", "Host", "--expected-clients", "1", "--sync-ticks", "0"],
        ["host", "--name", "Host", "--expected-clients", "1", "--sync-ticks", "121"],
        ["host", "--name", "Host", "--expected-clients", "1", "--sync-ticks", "4294967297"],
        ["join", "--host", "127.0.0.1", "--port", "7777", "--name", "Cli", "--sync-ticks", "5", "--sync-ticks", "6"],
        ["host", "--name", "Host", "--expected-clients", "1", "--ticks", "5", "--sync-ticks", "5"],
        ["join", "--host", "127.0.0.1", "--port", "7777", "--name", "Cli", "--ticks", "5", "--sync-ticks", "5"],
    ]
    for args in bad_invocations:
        res = subprocess.run(
            [exe, *args],
            capture_output=True,
            text=True,
            timeout=5,
        )
        assert_true(
            res.returncode == 64,
            f"expected rc=64 for {args}, got rc={res.returncode} out={res.stdout!r} err={res.stderr!r}",
        )
        assert_true(
            res.stdout == "",
            f"expected empty stdout on usage error for {args}, got {res.stdout!r}",
        )


def test_timeouts_fail_closed(exe: str) -> None:
    host_res = subprocess.run(
        [
            exe,
            "host",
            "--bind", "127.0.0.1",
            "--port", "0",
            "--name", "LonelyHost",
            "--expected-clients", "1",
            "--ticks", "3",
            "--timeout-ms", "150",
        ],
        capture_output=True,
        text=True,
        timeout=5,
    )
    assert_true(host_res.returncode == 1, f"expected host timeout rc=1, got {host_res.returncode}")
    host_json = parse_json_output(host_res.stdout, "host timeout")
    assert_true(host_json["ok"] is False and host_json.get("error") == "timeout", f"host timeout json: {host_json}")
    assert_true(host_json["clients_joined"] == 0 and host_json["ticks_exchanged"] == 0, f"host timeout counts: {host_json}")

    # Pick an unbound ephemeral port to target so join cleanly times out.
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        unused_port = s.getsockname()[1]

    join_res = subprocess.run(
        [
            exe,
            "join",
            "--host", "127.0.0.1",
            "--port", str(unused_port),
            "--name", "LonelyClient",
            "--ticks", "3",
            "--timeout-ms", "150",
        ],
        capture_output=True,
        text=True,
        timeout=5,
    )
    assert_true(join_res.returncode == 1, f"expected join timeout rc=1, got {join_res.returncode}")
    join_json = parse_json_output(join_res.stdout, "join timeout")
    assert_true(join_json["ok"] is False and join_json.get("error") == "timeout", f"join timeout json: {join_json}")
    assert_true(join_json["ticks_exchanged"] == 0, f"join timeout counts: {join_json}")


def test_unsafe_port_file_ancestor_link_rejected(exe: str, work: pathlib.Path) -> None:
    real_dir = work / "real_port_dir"
    link_dir = work / "link_port_dir"
    real_dir.mkdir(parents=True, exist_ok=True)
    created_link = False
    try:
        if os.name == "nt":
            mk = subprocess.run(
                ["cmd", "/c", "mklink", "/J", str(link_dir), str(real_dir)],
                capture_output=True,
                text=True,
                timeout=5,
            )
            created_link = (mk.returncode == 0)
        else:
            os.symlink(real_dir, link_dir)
            created_link = True

        assert_true(created_link, "failed to create test junction/symlink for port-file contract")
        unsafe_port_file = link_dir / "canary_unsafe.port"
        res = subprocess.run(
            [
                exe,
                "host",
                "--bind", "127.0.0.1",
                "--port", "0",
                "--name", "SafeHost",
                "--expected-clients", "1",
                "--ticks", "1",
                "--port-file", str(unsafe_port_file),
                "--timeout-ms", "500",
            ],
            capture_output=True,
            text=True,
            timeout=5,
        )
        assert_true(res.returncode == 1, f"expected unsafe port-file rc=1, got {res.returncode}")
        data = parse_json_output(res.stdout, "unsafe port-file")
        assert_true(
            data["ok"] is False and data.get("error") == "unsafe_port_file",
            f"unexpected unsafe port-file json: {data}",
        )
        assert_true("canary_unsafe" not in res.stdout, "stdout leaked port-file path")
        assert_true(not (real_dir / "canary_unsafe.port").exists(), "wrote through junction/symlink")
    finally:
        if created_link and link_dir.exists():
            if os.name == "nt":
                subprocess.run(["cmd", "/c", "rmdir", str(link_dir)], capture_output=True, timeout=5)
            else:
                link_dir.unlink()


def test_three_process_pose_sync_session(exe: str, work: pathlib.Path) -> None:
    port_file = work / "canary_pose_sync_3p.port"
    target_sync_ticks = 10
    host_proc = subprocess.Popen(
        [
            exe,
            "host",
            "--bind", "127.0.0.1",
            "--port", "0",
            "--name", "PoseHost",
            "--expected-clients", "2",
            "--sync-ticks", str(target_sync_ticks),
            "--port-file", str(port_file),
            "--timeout-ms", "8000",
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    clients: list[subprocess.Popen[str]] = []
    try:
        bound_port = wait_for_port_file(port_file, host_proc)
        for idx, name in enumerate(("PoseClientOne", "PoseClientTwo"), start=1):
            clients.append(
                subprocess.Popen(
                    [
                        exe,
                        "join",
                        "--host", "127.0.0.1",
                        "--port", str(bound_port),
                        "--name", name,
                        "--nonce", str(200 + idx),
                        "--sync-ticks", str(target_sync_ticks),
                        "--timeout-ms", "8000",
                    ],
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                )
            )
        client_results = [proc.communicate(timeout=10) for proc in clients]
        host_out, host_err = host_proc.communicate(timeout=10)
    except Exception:
        if host_proc.poll() is None:
            host_proc.kill()
        for proc in clients:
            if proc.poll() is None:
                proc.kill()
        raise

    assert_true(
        host_proc.returncode == 0,
        f"pose-sync host rc={host_proc.returncode} out={host_out!r} err={host_err!r}",
    )
    assert_true("canary_pose_sync_3p" not in host_out, "pose-sync host stdout leaked port-file path")
    host_json = parse_json_output(host_out, "pose-sync host")
    assert_true(host_json["role"] == "host", f"pose-sync host role mismatch: {host_json}")
    assert_true(host_json["ok"] is True, f"pose-sync host not ok: {host_json}")
    assert_true(host_json["clients_joined"] == 2, f"pose-sync host clients_joined != 2: {host_json}")
    assert_true(host_json["sync_ticks"] >= target_sync_ticks, f"pose-sync host sync_ticks: {host_json}")
    assert_true(
        host_json["remote_pose_packets_received"] >= 2 * target_sync_ticks,
        f"pose-sync host remote_pose_packets_received too low: {host_json}",
    )
    assert_true(
        host_json["remote_peer_snapshots"] == 2,
        f"pose-sync host remote_peer_snapshots != 2: {host_json}",
    )
    assert_true(host_json["packets_rejected"] == 0, f"pose-sync host rejected != 0: {host_json}")

    for idx, (proc, (c_out, c_err)) in enumerate(zip(clients, client_results), start=1):
        assert_true(
            proc.returncode == 0,
            f"pose-sync client {idx} rc={proc.returncode} out={c_out!r} err={c_err!r}",
        )
        c_json = parse_json_output(c_out, f"pose-sync client {idx}")
        assert_true(c_json["role"] == "join", f"pose-sync client {idx} role mismatch: {c_json}")
        assert_true(c_json["ok"] is True, f"pose-sync client {idx} not ok: {c_json}")
        assert_true(c_json["sync_ticks"] >= target_sync_ticks, f"pose-sync client {idx} sync_ticks: {c_json}")
        assert_true(
            c_json["remote_pose_packets_received"] >= target_sync_ticks,
            f"pose-sync client {idx} remote_pose_packets_received too low: {c_json}",
        )
        assert_true(
            c_json["remote_peer_snapshots"] == 2,
            f"pose-sync client {idx} remote_peer_snapshots != 2: {c_json}",
        )
        assert_true(c_json["packets_rejected"] == 0, f"pose-sync client {idx} rejected != 0: {c_json}")


def test_coop_events_requires_sync_ticks_returns_64(exe: str) -> None:
    bad_coop_invocations = [
        (["host", "--coop-events"], "--coop-events requires --sync-ticks"),
        (
            ["host", "--name", "Host", "--expected-clients", "1", "--coop-events"],
            "--coop-events requires --sync-ticks",
        ),
        (
            ["host", "--name", "Host", "--expected-clients", "1", "--ticks", "5", "--coop-events"],
            "--coop-events requires --sync-ticks",
        ),
        (["join", "--coop-events"], "--coop-events requires --sync-ticks"),
        (
            ["join", "--host", "127.0.0.1", "--port", "7777", "--name", "Cli", "--ticks", "5", "--coop-events"],
            "--coop-events requires --sync-ticks",
        ),
        (
            [
                "host",
                "--name", "Host",
                "--expected-clients", "1",
                "--sync-ticks", "5",
                "--coop-events",
                "--coop-events",
            ],
            "duplicate --coop-events",
        ),
    ]
    for args, expected_err in bad_coop_invocations:
        res = subprocess.run(
            [exe, *args],
            capture_output=True,
            text=True,
            timeout=5,
        )
        assert_true(
            res.returncode == 64,
            f"expected rc=64 for {args}, got rc={res.returncode} out={res.stdout!r} err={res.stderr!r}",
        )
        assert_true(
            res.stdout == "",
            f"expected empty stdout on coop-events usage error for {args}, got {res.stdout!r}",
        )
        assert_true(
            expected_err in res.stderr,
            f"expected {expected_err!r} in stderr for {args}, got {res.stderr!r}",
        )


def test_three_process_coop_events_sync_session(exe: str, work: pathlib.Path) -> None:
    port_file = work / "canary_coop_events_3p.port"
    target_sync_ticks = 20
    host_proc = subprocess.Popen(
        [
            exe,
            "host",
            "--bind", "127.0.0.1",
            "--port", "0",
            "--name", "CoopHost",
            "--expected-clients", "2",
            "--sync-ticks", str(target_sync_ticks),
            "--coop-events",
            "--port-file", str(port_file),
            "--timeout-ms", "8000",
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    clients: list[subprocess.Popen[str]] = []
    try:
        bound_port = wait_for_port_file(port_file, host_proc)
        for idx, name in enumerate(("CoopClientOne", "CoopClientTwo"), start=1):
            clients.append(
                subprocess.Popen(
                    [
                        exe,
                        "join",
                        "--host", "127.0.0.1",
                        "--port", str(bound_port),
                        "--name", name,
                        "--nonce", str(300 + idx),
                        "--sync-ticks", str(target_sync_ticks),
                        "--coop-events",
                        "--timeout-ms", "8000",
                    ],
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                )
            )
        client_results = [proc.communicate(timeout=10) for proc in clients]
        host_out, host_err = host_proc.communicate(timeout=10)
    except Exception:
        if host_proc.poll() is None:
            host_proc.kill()
        for proc in clients:
            if proc.poll() is None:
                proc.kill()
        raise

    forbidden_tokens = (
        "canary_coop_events_3p",
        str(work),
        "CoopHost",
        "CoopClientOne",
        "CoopClientTwo",
    )

    assert_true(
        host_proc.returncode == 0,
        f"coop-events host rc={host_proc.returncode} out={host_out!r} err={host_err!r}",
    )
    for token in forbidden_tokens:
        assert_true(
            token not in host_out,
            f"coop-events host stdout leaked {token!r}: {host_out!r}",
        )
    host_json = parse_json_output(host_out, "coop-events host")
    assert_true(host_json["role"] == "host", f"coop-events host role mismatch: {host_json}")
    assert_true(host_json["ok"] is True, f"coop-events host not ok: {host_json}")
    assert_true(host_json["clients_joined"] == 2, f"coop-events host clients_joined != 2: {host_json}")
    assert_true(host_json["sync_ticks"] >= target_sync_ticks, f"coop-events host sync_ticks: {host_json}")
    assert_true(
        host_json["remote_pose_packets_received"] >= 2 * target_sync_ticks,
        f"coop-events host remote_pose_packets_received too low: {host_json}",
    )
    assert_true(
        host_json["remote_peer_snapshots"] == 2,
        f"coop-events host remote_peer_snapshots != 2: {host_json}",
    )
    assert_true(host_json["coop_events_mode"] is True, f"coop-events host mode false: {host_json}")
    assert_true(host_json["coop_events_sent"] >= 3, f"coop-events host sent < 3: {host_json}")
    assert_true(host_json["coop_events_received"] >= 4, f"coop-events host received < 4: {host_json}")
    assert_true(
        host_json["shared_objective_mask"] == 7,
        f"coop-events host shared_objective_mask != 7: {host_json}",
    )
    assert_true(host_json["packets_rejected"] == 0, f"coop-events host rejected != 0: {host_json}")

    for idx, (proc, (c_out, c_err)) in enumerate(zip(clients, client_results), start=1):
        assert_true(
            proc.returncode == 0,
            f"coop-events client {idx} rc={proc.returncode} out={c_out!r} err={c_err!r}",
        )
        for token in forbidden_tokens:
            assert_true(
                token not in c_out,
                f"coop-events client {idx} stdout leaked {token!r}: {c_out!r}",
            )
        c_json = parse_json_output(c_out, f"coop-events client {idx}")
        assert_true(c_json["role"] == "join", f"coop-events client {idx} role mismatch: {c_json}")
        assert_true(c_json["ok"] is True, f"coop-events client {idx} not ok: {c_json}")
        assert_true(c_json["sync_ticks"] >= target_sync_ticks, f"coop-events client {idx} sync_ticks: {c_json}")
        assert_true(
            c_json["remote_pose_packets_received"] >= target_sync_ticks,
            f"coop-events client {idx} remote_pose_packets_received too low: {c_json}",
        )
        assert_true(
            c_json["remote_peer_snapshots"] == 2,
            f"coop-events client {idx} remote_peer_snapshots != 2: {c_json}",
        )
        assert_true(c_json["coop_events_mode"] is True, f"coop-events client {idx} mode false: {c_json}")
        assert_true(c_json["coop_events_sent"] >= 3, f"coop-events client {idx} sent < 3: {c_json}")
        assert_true(c_json["coop_events_received"] >= 4, f"coop-events client {idx} received < 4: {c_json}")
        assert_true(
            c_json["shared_objective_mask"] == 7,
            f"coop-events client {idx} shared_objective_mask != 7: {c_json}",
        )
        assert_true(c_json["packets_rejected"] == 0, f"coop-events client {idx} rejected != 0: {c_json}")


def test_host_coop_events_fails_closed_without_client_coop_events(
    exe: str, work: pathlib.Path
) -> None:
    port_file = work / "canary_coop_events_mismatch.port"
    target_sync_ticks = 10
    host_proc = subprocess.Popen(
        [
            exe,
            "host",
            "--bind", "127.0.0.1",
            "--port", "0",
            "--name", "CoopMismatchHost",
            "--expected-clients", "1",
            "--sync-ticks", str(target_sync_ticks),
            "--coop-events",
            "--port-file", str(port_file),
            "--timeout-ms", "1500",
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    join_proc: subprocess.Popen[str] | None = None
    try:
        bound_port = wait_for_port_file(port_file, host_proc)
        join_proc = subprocess.Popen(
            [
                exe,
                "join",
                "--host", "127.0.0.1",
                "--port", str(bound_port),
                "--name", "PoseOnlyClient",
                "--nonce", "401",
                "--sync-ticks", str(target_sync_ticks),
                "--timeout-ms", "1500",
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        join_out, join_err = join_proc.communicate(timeout=10)
        host_out, host_err = host_proc.communicate(timeout=10)
    except Exception:
        if host_proc.poll() is None:
            host_proc.kill()
        if join_proc is not None and join_proc.poll() is None:
            join_proc.kill()
        raise

    forbidden_tokens = (
        "canary_coop_events_mismatch",
        str(work),
        "CoopMismatchHost",
        "PoseOnlyClient",
    )

    assert_true(
        host_proc.returncode == 1,
        f"coop-mismatch host expected rc=1, got rc={host_proc.returncode} out={host_out!r} err={host_err!r}",
    )
    for token in forbidden_tokens:
        assert_true(
            token not in host_out,
            f"coop-mismatch host stdout leaked {token!r}: {host_out!r}",
        )
    host_json = parse_json_output(host_out, "coop-mismatch host")
    assert_true(host_json["role"] == "host", f"coop-mismatch host role mismatch: {host_json}")
    assert_true(host_json["ok"] is False, f"coop-mismatch host failed open: {host_json}")
    assert_true(
        host_json.get("error") == "coop_events_incomplete",
        f"coop-mismatch host error != coop_events_incomplete: {host_json}",
    )
    assert_true(host_json["coop_events_mode"] is True, f"coop-mismatch host mode false: {host_json}")
    assert_true(host_json["coop_events_sent"] >= 3, f"coop-mismatch host sent < 3: {host_json}")
    assert_true(host_json["coop_events_received"] == 0, f"coop-mismatch host received != 0: {host_json}")
    assert_true(
        host_json["shared_objective_mask"] == 1,
        f"coop-mismatch host shared_objective_mask != 1: {host_json}",
    )
    assert_true(
        "coop_events_incomplete" in host_err,
        f"coop-mismatch host stderr missing coop_events_incomplete: {host_err!r}",
    )

    assert_true(
        join_proc.returncode == 0,
        f"coop-mismatch client expected rc=0, got rc={join_proc.returncode} out={join_out!r} err={join_err!r}",
    )
    join_json = parse_json_output(join_out, "coop-mismatch client")
    assert_true(join_json["role"] == "join", f"coop-mismatch client role mismatch: {join_json}")
    assert_true(join_json["ok"] is True, f"coop-mismatch client not ok: {join_json}")
    assert_true(join_json["coop_events_mode"] is False, f"coop-mismatch client mode true: {join_json}")


def main() -> int:
    exe = sys.argv[1]
    work = pathlib.Path(sys.argv[2])
    test_two_process_loopback_session(exe, work)
    test_three_process_loopback_session(exe, work)
    test_bad_usage_returns_64(exe)
    test_timeouts_fail_closed(exe)
    test_unsafe_port_file_ancestor_link_rejected(exe, work)
    test_three_process_pose_sync_session(exe, work)
    test_coop_events_requires_sync_ticks_returns_64(exe)
    test_three_process_coop_events_sync_session(exe, work)
    test_host_coop_events_fails_closed_without_client_coop_events(exe, work)
    print("omega_mp_node_process_contract: ALL 9 CONTRACTS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
]=])

execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${runner_script}"
        "${OMEGA_MP_NODE_EXECUTABLE}"
        "${OMEGA_TEST_WORK_ROOT}"
    RESULT_VARIABLE contract_rc
    OUTPUT_VARIABLE contract_out
    ERROR_VARIABLE contract_err
)

if(NOT contract_rc EQUAL 0)
    message(FATAL_ERROR
        "omega_mp_node_process_contract failed (rc=${contract_rc})\n"
        "STDOUT:\n${contract_out}\n"
        "STDERR:\n${contract_err}")
endif()

message(STATUS "${contract_out}")
