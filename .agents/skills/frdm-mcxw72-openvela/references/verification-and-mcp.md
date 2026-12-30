# Build, Verification & `frdm-mcxw72` MCP Tooling

## Build & Renode CLI

```bash
# Build any configuration (clean before build if defconfig/Kconfig changed)
./scripts/build_mcxw72.sh nsh build
./scripts/build_mcxw72.sh sensor build
./scripts/build_mcxw72.sh full build

# Run deterministic Renode suites (no hardware required; 45/45 checks total)
HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 renode/verify_openvela_phase1.py
HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 renode/verify_openvela_phase2.py
HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 renode/verify_openvela_phase3.py

# Non-destructive real-hardware verification (11/11 checks)
.venv/bin/python scripts/verify_hardware_mcxw72.py --port /dev/cu.usbmodem0010635315181
```

## `frdm-mcxw72` MCP Server (`tools/frdm_mcxw72_mcp/server.py`)

Offline tools (`repo_status`, `build_firmware`, `run_renode_suite`, `inspect_elf`) are enabled by default; hardware tools require opt-in `--enable-hardware` (or `MCXW72_ENABLE_HARDWARE=1`) and explicit probe `serial_no`.

Example local registration paths (adjust for your workstation): `~/.local/share/agent-library/servers.json` and `~/.codex/config.toml` (`[mcp_servers.frdm-mcxw72]`).

| MCP Tool | Mode | Purpose | Safety Guardrails |
|---|---|---|---|
| `repo_status` | Offline | Git HEAD, standalone `nuttx/` & `apps/` cleanliness, artifact SHA-256 | Checks all git return codes |
| `build_firmware` | Offline | Run `./scripts/build_mcxw72.sh <nsh\|sensor\|full> <build\|clean>` | Strict schema & enum validation |
| `run_renode_suite` | Offline | Run Phase 1 / 2 / 3 / `all` Renode verification scripts | Private per-run temp `HOME` + serialized lock |
| `inspect_elf` | Offline | `size`, `addr2line`, `strings` search on `.bin`, ELF-to-BIN byte equality | Canonical non-symlink check |
| `jlink_probe_status` | Hardware | Intrusive SWD halt+inspect (`DHCSR`, `VTref`, core/fault regs, FPB `COMP0..7`) | Requires `--enable-hardware` + explicit `serial_no`; verifies complete output |
| `jlink_clear_fpb` | Hardware | Clear Cortex-M33 FPB `COMP0..7` + readback verification | Verifies `FP_CTRL.ENABLE == 0` and all 8 `COMP == 0` |
| `jlink_read_mem` | Hardware | Allowlisted aligned 32-bit CM33_0 `mem32` read (`1..64` words) | Rejects NBU (`0x48800000+`) & unapproved MMIO before launching J-Link |
| `jlink_safe_flash` | Hardware | CM33_0 `loadbin` + `verifybin @ 0x00000000` | Rejects symlinks, checks ELF/BIN match & `<= 2 MiB`, `nbu_access_requested=false` |
| `hardware_verify` | Hardware | Run `scripts/verify_hardware_mcxw72.py` over MCU-Link VCOM | Rejects ambiguous ports; non-destructive (never formats `/dev/mtd0`) |

### Example CLI Invocation via `agent-tools`

```bash
# Offline tools
~/.local/bin/agent-tools list frdm-mcxw72
echo '{}' | ~/.local/bin/agent-tools call frdm-mcxw72 repo_status
echo '{"phase":"all"}' | ~/.local/bin/agent-tools call frdm-mcxw72 run_renode_suite

# Host-only MCP security/regression unit tests (no board required)
python3 -m unittest discover -s tools/frdm_mcxw72_mcp/tests -v

# Hardware tools (only when server started with --enable-hardware; use your probe serial)
echo '{"serial_no":"1063531518","config":"full","clear_fpb":true}' | ~/.local/bin/agent-tools call frdm-mcxw72 jlink_safe_flash
echo '{"port":"/dev/cu.usbmodem0010635315181"}' | ~/.local/bin/agent-tools call frdm-mcxw72 hardware_verify
```
