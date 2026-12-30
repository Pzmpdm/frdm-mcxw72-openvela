# FRDM-MCXW72 openvela Port

**English** | [简体中文](README.zh-CN.md) | [日本語](README.ja.md)

Complete out-of-tree Apache NuttX / **openvela** chip and board support package (BSP) for the **NXP FRDM-MCXW72** development board (**MCXW727CMFTBT**, Arm Cortex-M33 @ 96 MHz, 2 MiB CM33_0 Flash, 232 KiB configured application STCM SRAM, 8 MiB external SPI NOR Flash, `FXLS8964AF` accelerometer, `ALS-PT19` ambient light sensor, `TPM0` 3-channel RGB PWM, `FlexCAN0` Classic CAN + ISO CAN-FD/BRS routed to **`J21`**, `WDOG0` watchdog, `LPTMR0` + `LPIT0` hardware timers, `RTC` 32.768 kHz clock/alarm with VBAT retention, secondary `LPUART0`, and `CRC0` hardware accelerator).

Implemented cleanly out-of-tree under `vendor/nxp/` using openvela's `CONFIG_ARCH_CHIP_CUSTOM` + `CONFIG_ARCH_BOARD_CUSTOM` architecture — **zero modifications** to upstream `nuttx/` or `apps/`, and **zero accesses** to factory NBU radio firmware (`0x48800000`) or `WDOG1`.

## Complete Adaptation & Verification Matrix

| Phase | Scope | Renode | Physical FRDM-MCXW72 | Status |
|---|---|---:|---:|---|
| **Phase 0** | Minimal shallow-clone openvela bootstrap (~600 MB), macOS CMake+Ninja toolchain, NBU-safe flash script | — | Verified | ✅ Done |
| **Phase 1** | `SCG0` 96 MHz FIRC, `MRCC0`, `WDOG0` early disable, NXP ROM vector table, 78 external IRQs, SysTick, `LPUART1` NSH (`nsh`) | `7/7` | Verified | ✅ Done |
| **Phase 2A** | `PORT` (`ALT1` GPIO) + `RGPIO` (`/dev/userleds`, `/dev/buttons` edge IRQs), `LPSPI1` + `MX25R6435F` (`/dev/mtd0`) + safe LittleFS `/data` | `14/14` | Verified | ✅ Done |
| **Phase 2B** | `LPI2C1` 100 kHz (`/dev/i2c1`) + `FXLS8964AF` (`/dev/uorb/sensor_accel0`), calibrated `LPADC0` + `VREF0` `ALS-PT19` (`/dev/uorb/sensor_light0`) (`sensor`) | *(incl. above)* | Verified | ✅ Done |
| **Phase 3** | `FlexCAN0` Classic CAN 2.0A/B SocketCAN (`can0`, 500 kbps, Std/Ext/RTR + 500 ms RTR reclamation + TX backpressure + atomic `ifdown` rollback) + `LPTMR0` 32.768 kHz (`/dev/timer0`) | `24/24` | Verified | ✅ Done |
| **Phase 4** | **4A.1** FlexCAN0 forced-DOWN carrier notify + 4-rate bitrate ioctl (`canctl`), **4B.1** `TPM0` 3-ch RGB PWM (`/dev/pwm0`, exclusive D13 vs D14 `pwmctl`), **4A.2** ISO CAN-FD 64 B + BRS (`canfd` config, `7 x 72B` MBs), **4B.2** `WDOG0` hardware watchdog (`/dev/watchdog0`, `wdogctl`) | `29/29` (`20` + `9`) | Verified | ✅ Done |
| **Phase 5** | Remaining CM33_0-safe board peripherals: `RTC` 32.768 kHz (`/dev/rtc0`, IRQ 32 alarm + VBAT reset retention), `LPUART0` (`/dev/ttyS1`, `PTA16/17 ALT6`, POSIX `termios`), `LPIT0` 48 MHz (`/dev/timer1`, IRQ 36), `CRC0` hardware CRC-32/CRC-16 engine (`p5ctl`) | `10/10` (×3) | `18/18`* | ✅ Done |
| **Total** | **All CM33_0-safe FRDM-MCXW72 board peripherals (4 configs: `nsh`, `sensor`, `full`, `canfd`)** | **`84/84`** | **`18/18` + `canfd`** | ✅ Complete |

> \* Physical FRDM-MCXW72 verification (`18/18 PASS` + `canfd` silicon qualification + real-silicon RTC retention across `SYSRESETREQ` & reflashing, see [docs/HARDWARE_VERIFICATION.md](docs/HARDWARE_VERIFICATION.md)) covers every adapted CM33_0 peripheral non-destructively (never formatting `/dev/mtd0`, preserving retained RTC state/alarms by default, and never touching NBU `0x48800000`). External-bus CAN/CAN-FD peer exchange requires a second physical CAN node on **`J21`** (`CANH`/`CANL`) and is verified deterministically with external Renode peers (`84/84 PASS` across all 6 suites).

## Quick Start

```bash
# 1. Bootstrap minimal openvela core repos & Python venv (~600 MB)
./scripts/setup_openvela.sh

# 2. Build any configuration: nsh, sensor, full (Classic CAN + all peripherals), or canfd (ISO CAN-FD + all peripherals)
./scripts/build_mcxw72.sh nsh build
./scripts/build_mcxw72.sh sensor build
./scripts/build_mcxw72.sh full build
./scripts/build_mcxw72.sh canfd build

# 3. Verify end-to-end in Renode (no hardware required; 84/84 checks across all 6 suites)
for ph in 1 2 3 4 4_canfd 5; do
  HOME=/tmp/renode_home CFFIXED_USER_HOME=/tmp/renode_home python3 "renode/verify_openvela_phase${ph}.py"
done

# 4a. Safe flash via MCU-Link CMSIS-DAP + ROM ISP (`blhost`; preserves NBU @ 0x48800000)
./scripts/flash_mcxw72.sh out/frdm_mcxw72_full/nuttx.bin

# 4b. Or safe flash via J-Link MCU-Link OB (SWD `MCXW727C_M33_0`, `loadbin` + `verifybin @ 0x00000000`)
#     See docs/HARDWARE_VERIFICATION.md or the opt-in `jlink_safe_flash` MCP tool.

# 5. Run non-destructive real-hardware verification over MCU-Link VCOM (18/18 checks)
.venv/bin/python scripts/verify_hardware_mcxw72.py
```

## On-Board NSH Diagnostic Utilities

- `canctl` — `get`, `set <kbps> <sp> [data_kbps data_sp]`, `loopback <0|1>`, `fdtest <peer|loopback>`
- `pwmctl` — `test`, `race`, `ramp <freq> <steps> <delay_ms>`, `set <freq> <r> <g> <b>`, `stop`
- `wdogctl` — `status`, `test <timeout_ms> <pings> <interval_ms>`, `expire <timeout_ms>`
- `p5ctl` — `rtc get|set <epoch>|alarm <rel_secs>`, `crc test`, `uart1 <peer|loopback>`, `timers`

## Flash & Storage Safety

- **CM33_0 Flash Boundary**: `0x00000000..0x001FFFFF` (2 MiB). **Never** run mass-erase or touch factory NBU radio firmware at `0x48800000` or `WDOG1` (`0x4001B000`).
- **Safe LittleFS Default**: `frdm_mcxw72_bringup()` mounts `/dev/mtd0` at `/data` non-destructively and never auto-formats blank flash.
- **WARNING — Destructive Format**: `mount -t littlefs -o forceformat /dev/mtd0 /data` **permanently erases** existing contents on the 8 MiB external SPI NOR Flash. Run it only when intentionally initializing a blank or expendable flash partition.

## Agent Skill & MCP Server Tooling

Real-silicon debugging lessons and verification workflows are packaged directly in this repository:

- **Reusable Agent Skill**: [.agents/skills/frdm-mcxw72-openvela/SKILL.md](.agents/skills/frdm-mcxw72-openvela/SKILL.md) (progressive-disclosure references for silicon errata, hardware map, and verification).
- **Hardened MCP Server (`frdm-mcxw72`)**: [tools/frdm_mcxw72_mcp/README.md](tools/frdm_mcxw72_mcp/README.md) — zero-dependency Python 3 stdio JSON-RPC 2.0 server (`16/16` host unit tests covering MCP & RTC safety) exposing `repo_status`, `build_firmware`, `run_renode_suite`, `inspect_elf`, `jlink_probe_status`, `jlink_clear_fpb`, `jlink_read_mem`, `jlink_safe_flash`, and `hardware_verify`.

## Directory Layout

- `vendor/nxp/chips/mcxw72/` — MCXW727C chip port (ROM vectors, clocks, IRQ, SysTick, `LPUART0/1`, `RGPIO`, `LPSPI1`, `LPI2C1`, `LPADC0`, `FlexCAN0` Classic + CAN-FD, `LPTMR0`, `LPIT0`, `TPM0`, `WDOG0`, `RTC`, `CRC0`).
- `vendor/nxp/boards/mcxw72/frdm-mcxw72/` — FRDM-MCXW72 board configs (`nsh`, `sensor`, `full`, `canfd`), linker script, bring-up, uORB sensor lower-halfs, and out-of-tree NSH utilities (`canctl`, `pwmctl`, `wdogctl`, `p5ctl`).
- `renode/` — Deterministic Renode platform description (`NXP_RGPIO`, `NXP_LPTMR`, `NXP_LPSPI`, `MCXW72_FlexCAN`, `NXP_TPM`, `NXP_WDOG32`, `NXP_RTC`, `NXP_CRC`, `FXLS8964AF`, `CANEchoPeer`, `UARTEchoPeer`) and 6 automated regression suites (`84/84` checks).
- `scripts/` — Bootstrap, CMake/Ninja build wrapper, NBU-safe `blhost` flash script, and non-destructive 18-check real-hardware verifier.
- `tools/frdm_mcxw72_mcp/` — Zero-dependency MCP server + host unit tests.
- `.agents/skills/frdm-mcxw72-openvela/` — Board & silicon debugging skill for coding agents.
- `docs/` — Reproducible real-hardware verification record and Phase 4 roadmap.
