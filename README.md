# FRDM-MCXW72 openvela Port

**English** | [简体中文](README.zh-CN.md) | [日本語](README.ja.md)

Apache NuttX / **openvela** chip and board support package (BSP) for the **NXP FRDM-MCXW72** development board (**MCXW727CMFTBT**, Arm Cortex-M33 @ 96 MHz, 2 MiB CM33 Flash, 232 KiB configured application STCM SRAM, 8 MiB external SPI NOR Flash, `FXLS8964AF` accelerometer, `ALS-PT19` ambient light sensor, CAN-FD transceiver `TJA1462AT` on Rev C/D schematic [`TJA1057GTK/3Z` in UM12222] routed to **`J21`**, `LPTMR0` 32.768 kHz timer).

Implemented cleanly out-of-tree under `vendor/nxp/` using openvela's `CONFIG_ARCH_CHIP_CUSTOM` + `CONFIG_ARCH_BOARD_CUSTOM` architecture — **zero modifications** to upstream `nuttx/` or `apps/`.

## Progress & Verification Status

| Phase | Scope | Renode | Physical FRDM-MCXW72 | Status |
|---|---|---:|---:|---|
| **Phase 0** | Minimal shallow-clone openvela bootstrap (~600 MB), macOS CMake+Ninja toolchain, NBU-safe flash script | — | Verified | ✅ Done |
| **Phase 1** | `SCG0` 96 MHz FIRC, `MRCC0`, `WDOG0`, NXP ROM vector table, 78 external IRQs, SysTick, `LPUART1` NSH (`nsh`) | `7/7` | Verified | ✅ Done |
| **Phase 2A** | `PORT` (`ALT1` GPIO) + `RGPIO` (`/dev/userleds`, `/dev/buttons` edge IRQs), `LPSPI1` + `MX25R6435F` (`/dev/mtd0`) + safe LittleFS `/data` | `14/14` | Verified | ✅ Done |
| **Phase 2B** | `LPI2C1` 100 kHz (`/dev/i2c1`) + `FXLS8964AF` (`/dev/uorb/sensor_accel0`), calibrated `LPADC0` + `VREF0` `ALS-PT19` (`/dev/uorb/sensor_light0`) (`sensor`) | *(incl. above)* | Verified | ✅ Done |
| **Phase 3** | `FlexCAN0` Classic CAN 2.0A/B SocketCAN (`can0`, 500 kbps, Std/Ext/RTR + 500 ms RTR reclamation + TX backpressure + atomic `ifdown` rollback) + `LPTMR0` 32.768 kHz (`/dev/timer0`) (`full`) | `24/24` | `11/11`* | ✅ Done (Astra `PASS`) |
| **Phase 4** | Production hardening & extended peripherals (**4A.1** FlexCAN0 R5-01 + bitrate ioctl → **4B.1** `TPM0` RGB PWM → **4A.2** CAN-FD/BRS → **4B.2** `WDOG0` `/dev/watchdog0`; see [docs/PHASE4_PLAN.md](docs/PHASE4_PLAN.md)) | Planned | Planned | 🚧 In Progress |

> \* Physical FRDM-MCXW72 verification (`11/11 PASS`, see [docs/HARDWARE_VERIFICATION.md](docs/HARDWARE_VERIFICATION.md)) covers boot/NSH, monotonic `/proc/uptime` stability with `WDOG0` disabled, `/dev/mtd0` device registration, `LPI2C1` 100 kHz scan + `FXLS8964AF` uORB accel/temp, calibrated `LPADC0` `ALS-PT19` uORB light, `LPTMR0 /dev/timer0` interrupts, and `FlexCAN0 can0` controller `UP -> DOWN -> UP` lifecycle. External-peer bidirectional CAN frame exchange requires an external CAN node on **`J21`** (`CANH`/`CANL`) and is verified deterministically in Renode (`24/24 PASS`, `45/45` combined).

## Quick Start

```bash
# 1. Bootstrap minimal openvela core repos & Python venv (~600 MB)
./scripts/setup_openvela.sh

# 2. Build Phase 1 (nsh), Phase 2 (sensor), or Phase 3 (full)
./scripts/build_mcxw72.sh nsh build
./scripts/build_mcxw72.sh sensor build
./scripts/build_mcxw72.sh full build

# 3. Verify end-to-end in Renode (no hardware required; 45/45 checks)
HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 renode/verify_openvela_phase1.py
HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 renode/verify_openvela_phase2.py
HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 renode/verify_openvela_phase3.py

# 4a. Safe flash via MCU-Link CMSIS-DAP + ROM ISP (`blhost`, requires ISP entry; preserves NBU @ 0x48800000)
./scripts/flash_mcxw72.sh out/frdm_mcxw72_full/nuttx.bin

# 4b. Or safe flash via J-Link MCU-Link OB (SWD `MCXW727C_M33_0`, `loadbin` + `verifybin @ 0x00000000`)
#     See docs/HARDWARE_VERIFICATION.md or the opt-in `jlink_safe_flash` MCP tool.

# 5. Run non-destructive real-hardware verification over MCU-Link VCOM (11/11 checks)
.venv/bin/python scripts/verify_hardware_mcxw72.py
```

## Flash & Storage Safety

- **CM33_0 Flash Boundary**: `0x00000000..0x001FFFFF` (2 MiB). **Never** run mass-erase or touch factory NBU radio firmware at `0x48800000`.
- **Safe LittleFS Default**: `frdm_mcxw72_bringup()` mounts `/dev/mtd0` at `/data` non-destructively and never auto-formats blank flash.
- **WARNING — Destructive Format**: `mount -t littlefs -o forceformat /dev/mtd0 /data` **permanently erases** existing contents on the 8 MiB external SPI NOR Flash. Run it only when intentionally initializing a blank or expendable flash partition:

```text
openvela> mount -t littlefs -o forceformat /dev/mtd0 /data
openvela> echo hello > /data/test.txt
openvela> cat /data/test.txt
```

## Agent Skill & MCP Server Tooling

Real-silicon debugging lessons (NXP ROM vector slots, `WDOG0`/`SCG0`, `PORT ALT1`, `LPSPI1` `CONT` teardown, `LPADC0` calibration, `CCM32K 0x05`, Cortex-M33 stale FPB breakpoint recovery, FlexCAN0 SocketCAN backpressure & RTR ownership) are packaged directly in this repository:

- **Reusable Agent Skill**: [.agents/skills/frdm-mcxw72-openvela/SKILL.md](.agents/skills/frdm-mcxw72-openvela/SKILL.md) (progressive-disclosure references for silicon errata, hardware map, and verification).
- **Hardened MCP Server (`frdm-mcxw72`)**: [tools/frdm_mcxw72_mcp/README.md](tools/frdm_mcxw72_mcp/README.md) — zero-dependency Python 3 stdio JSON-RPC 2.0 server exposing `repo_status`, `build_firmware`, `run_renode_suite`, `inspect_elf`, `jlink_probe_status`, `jlink_clear_fpb`, `jlink_read_mem`, `jlink_safe_flash`, and `hardware_verify`.

## Directory Layout

- `vendor/nxp/chips/mcxw72/` — MCXW727C chip port (ROM vectors, clocks, IRQ, SysTick, LPUART, RGPIO, LPSPI, LPI2C, LPADC, FlexCAN0, LPTMR0).
- `vendor/nxp/boards/mcxw72/frdm-mcxw72/` — FRDM-MCXW72 board configs (`nsh`, `sensor`, `full`), linker script, bring-up, uORB sensor lower-halfs.
- `renode/` — Deterministic Renode platform description (`NXP_RGPIO`, `NXP_LPTMR`, `NXP_LPSPI`, `MCXW72_FlexCAN`, `FXLS8964AF`, `CANEchoPeer`) and automated regression suites.
- `scripts/` — Bootstrap, CMake/Ninja build wrapper, NBU-safe `blhost` flash script, and non-destructive real-hardware verifier.
- `tools/frdm_mcxw72_mcp/` — Zero-dependency MCP server wrapping build, Renode, ELF, safe J-Link, and hardware verification.
- `.agents/skills/frdm-mcxw72-openvela/` — Board & silicon debugging skill for coding agents.
- `docs/` — Reproducible real-hardware verification record and Phase 4 roadmap.
