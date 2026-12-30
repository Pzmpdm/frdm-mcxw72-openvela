# `frdm-mcxw72` MCP Server

Zero-dependency Python 3 stdio JSON-RPC 2.0 MCP server packaging build, deterministic Renode verification, ELF inspection, and opt-in NBU-safe J-Link / hardware verification workflows for **FRDM-MCXW72 openvela**.

## Security & Safety Model

- **Offline-first by default**: Without `--enable-hardware` (or `MCXW72_ENABLE_HARDWARE=1`), only offline tools (`repo_status`, `build_firmware`, `run_renode_suite`, `inspect_elf`) are exposed; all hardware tools are rejected before invoking J-Link or opening serial ports.
- **CM33_0 Read Allowlist**: `jlink_read_mem` checks the full half-open `[start, end)` interval against an explicit CM33_0 allowlist (blocking NBU `0x48800000+` and unapproved MMIO before launching J-Link).
- **Hardened Flash Contract**: `jlink_safe_flash` requires explicit probe `serial_no`, verifies canonical non-symlink paths, checks ELF-to-BIN byte identity via `arm-none-eabi-objcopy`, enforces `0 < size <= 2 MiB`, stages to a private `0700` temp file, runs `loadbin` + `verifybin @ 0x00000000`, verifies FPB readback if `clear_fpb=true`, and reports `application_range_validated`, `elf_bin_match_verified`, `application_readback_verified`, and `nbu_access_requested=false` independently.
- **Host-only Regression Suite**: Run `python3 -m unittest discover -s tools/frdm_mcxw72_mcp/tests -v` (requires no hardware).

## Tools

| Tool | Mode | Description |
|---|---|---|
| `repo_status` | Offline | Verify root & standalone `nuttx/`/`apps/` cleanliness + artifact sizes & SHA-256 |
| `build_firmware` | Offline | Build or clean `nsh`, `sensor`, `full`, or `canfd` via `./scripts/build_mcxw72.sh` |
| `run_renode_suite` | Offline | Run Phase `1`/`2`/`3`/`4`/`4_canfd`/`5`/`all` Renode verification with per-run private temp `HOME` |
| `inspect_elf` | Offline | `arm-none-eabi-size`, `addr2line`, binary string check, ELF-to-BIN byte equality |
| `jlink_probe_status` | Hardware (`--enable-hardware`) | Intrusive halt+inspect of pre-halt `DHCSR`, `VTref`, core/fault regs, and FPB `COMP0..7` |
| `jlink_clear_fpb` | Hardware (`--enable-hardware`) | Clear Cortex-M33 FPB `COMP0..7` with readback verification + optional reset |
| `jlink_read_mem` | Hardware (`--enable-hardware`) | Allowlisted aligned 32-bit CM33_0 read (`1..64` words) |
| `jlink_safe_flash` | Hardware (`--enable-hardware`) | NBU-safe CM33_0 `loadbin` + `verifybin @ 0x00000000` with ELF/BIN verification |
| `hardware_verify` | Hardware (`--enable-hardware`) | Non-destructive verification via `scripts/verify_hardware_mcxw72.py` (rejects ambiguous ports) |

## Example Registration

```toml
# Offline-only (default, safe for autonomous agents)
[mcp_servers.frdm-mcxw72]
command = "python3"
args = ["/path/to/FRDM-MCXW72-openvela/tools/frdm_mcxw72_mcp/server.py"]

# With opt-in physical hardware tools
# args = ["/path/to/FRDM-MCXW72-openvela/tools/frdm_mcxw72_mcp/server.py", "--enable-hardware"]
```
