# PCSX2-Omega <-> ReSymbol Native PS2 Debugging Bridge

This guide documents the turnkey loopback workflow between the unified
**PCSX2-Omega** EE/R5900 GDB RSP endpoint (`omega/unified-research-gdb`) and
**ReSymbol** (`resymbol-gdb-remote`, `resymbol-workbench`, `resymbol-cli`).

## Safety & clean-room boundary

- The PCSX2-Omega GDB endpoint is **disabled by default** and activates only
  when `OMEGA_GDB_RSP=1` (exact value `'1'`).
- It binds **IPv4 loopback (`127.0.0.1`) only** (default port `1234`, override
  with `OMEGA_GDB_RSP_PORT=1..65535`) and accepts one client at a time.
- It is **non-writing** on guest state: `G`, `P`, `M`, and `X` packets are
  rejected with `E03`.
- It is **mutually exclusive** with every Omega trace producer and headless GS
  dump option:
  - `OMEGA_VUM_TRACE` / `OMEGA_VUM_*`
  - `OMEGA_FRONTEND_TRACE` / `OMEGA_FRONTEND_*`
  - `OMEGA_SCENE_TRACE` / `OMEGA_SCENE_*`
  - `-gsdumpdir`, `-gsdumpframes`, `-gsdumprange`, `-gsdumpevery`, `-gsdumpstop`
- Keep all BIOS files, disc images, extracted executables, savestates, and
  private observer reports **outside every Git worktree**. Never commit live
  RSP captures, guest register values, or private paths.

## Canonical wire-protocol contract

Both PCSX2-Omega (`pcsx2/OmegaGdbRSP.cpp`) and ReSymbol
(`crates/resymbol-gdb-remote/src/ps2_ee_target.xml`) share an identical,
lossless R5900 register schema:

| Property | Canonical Value |
|---|---|
| Architecture | `mips:5900` (little-endian) |
| Target XML size | `9018` bytes (LF-normalized) |
| Target XML SHA-256 | `df12a325bb542df0f46ebca86c4f7cc47f48574fe518cd2b55dbb7369083fca7` |
| Register count | `109` (`regnum` `0..108`, contiguous) |
| `g` packet size | `708` bytes (`1416` hex characters) |
| Extension feature | `org.openomega.ps2.ee` (EPC, 128-bit GPR/HI/LO upper halves, SA, FPU ACC) |
| Software breakpoint kind | `4` (4-byte aligned EE instruction; `Z0`/`z0` only, other types empty reply) |
| Bounded memory read (`m`) | `1..=0x800` bytes, non-wrapping 32-bit guest address |
| Default loopback endpoint | `127.0.0.1:1234` (avoid running `resymbol gdbserver` on the same port) |

## Bridge CLI (`tools/pcsx2_resymbol_bridge.py`)

### 1. Preflight check

Verifies the 8 required embedded capability markers in a built PCSX2 binary
(`OMEGA_GDB_RSP`, `OMEGA_GDB_RSP_PORT`, `OMEGA_VUM_TRACE`,
`OMEGA_FRONTEND_TRACE`, `OMEGA_SCENE_TRACE`, `gsdumpframes`, `mips:5900`,
`qXfer:features:read`), checks loopback port availability, and enforces
environment/CLI mutual exclusion:

```powershell
python -B tools/pcsx2_resymbol_bridge.py preflight `
  --pcsx2-bin "<PCSX2_UNIFIED_GDB_EXE>" `
  --port 1234 `
  --env OMEGA_GDB_RSP=1 `
  --env OMEGA_GDB_RSP_PORT=1234
```

### 2. Live loopback wire-parity probe

Connects to a running PCSX2-Omega loopback GDB endpoint, fetches `qSupported`,
reassembles chunked `qXfer:features:read:target.xml`, checks the exact
9,018-byte SHA-256 and 109-register `mips:5900` schema, verifies `?` and the
exact 708-byte `g` packet length without printing guest register values,
confirms read-only refusal (`P0=...` rejected), and detaches cleanly (`D`):

```powershell
python -B tools/pcsx2_resymbol_bridge.py probe-rsp --host 127.0.0.1 --port 1234
```

Add `--json` for machine-readable output (still free of guest register values).

### 3. Print copy-paste launch plan

Generates ready-to-run PowerShell 5.1 commands for PCSX2-Omega, the wire probe,
ReSymbol Workbench, and the static `resymbol ps2 observe` CLI:

```powershell
python -B tools/pcsx2_resymbol_bridge.py print-launch-plan `
  --pcsx2-bin "<PCSX2_UNIFIED_GDB_EXE>" `
  --resymbol-dir "<RESYMBOL_WORKTREE>" `
  --port 1234
```

## Verification tests

- Bridge unit + mock loopback server tests:
  ```powershell
  python -B -m unittest tools/tests/test_pcsx2_resymbol_bridge.py
  ```
- ReSymbol TCP loopback parity tests (in the ReSymbol worktree):
  ```powershell
  cargo test -p resymbol-gdb-remote --test pcsx2_omega_loopback
  cargo test -p resymbol-workbench --test pcsx2_ee_observer_loopback
  ```
