---
name: frdm-mcxw72-openvela
description: >-
  NXP FRDM-MCXW72 (MCXW727CMFTBT, Cortex-M33 @ 96 MHz) openvela / Apache NuttX
  out-of-tree BSP development, Renode deterministic simulation, NBU-safe J-Link/blhost
  flashing, and real-silicon bring-up debugging. Trigger when working on FRDM-MCXW72,
  MCXW727C, vendor/nxp/chips/mcxw72, frdm-mcxw72, FlexCAN0/LPTMR0/LPI2C1/LPSPI1/LPADC0
  on MCXW72, Cortex-M33 FPB stale breakpoints, or the frdm-mcxw72 MCP server.
---

# FRDM-MCXW72 openvela BSP & Bring-Up Skill

Out-of-tree **openvela (Apache NuttX)** port for **NXP FRDM-MCXW72** (`MCXW727CMFTBT`, Arm Cortex-M33 @ 96 MHz, 2 MiB Flash, 240 KiB STCM).

## Non-Negotiable Safety Redlines

1. **Zero upstream modifications**: Keep all port code strictly under `vendor/nxp/`, `renode/`, `scripts/`, `tools/`, and `docs/`. Verify `git -C nuttx status --short` and `git -C apps status --short` are always empty.
2. **Protect NBU radio firmware (`0x48800000`)**: CM33_0 application flash is strictly `0x00000000..0x001FFFFF` (2 MiB). **NEVER** run mass-erase (`flash-erase-all` / J-Link `erase` without range) and **NEVER** target `_M33_1` or `0x48800000`. Always flash CM33_0 via `loadbin` + `verifybin @ 0x00000000` (J-Link `MCXW727C_M33_0`) or `scripts/flash_mcxw72.sh` (`blhost flash-erase-region`).
3. **Never auto-format external SPI Flash (`/dev/mtd0`)**: Keep LittleFS boot mount non-destructive; never run `mount -t littlefs -o forceformat` on a physical board without explicit user approval.
4. **Clear stale Cortex-M33 FPB breakpoints**: `SYSRESETREQ` does **not** clear FPB `COMP0..7` (`0xE0002000..0xE0002024`). If a newly flashed binary mysteriously halts at a fixed address, inspect and clear FPB before debugging firmware!

## Reference Library (Read On Demand)

- **Real-silicon bring-up bugs, register traps & SocketCAN/NuttX pitfalls**: read [references/silicon-errata-and-debug.md](references/silicon-errata-and-debug.md).
- **Board pinout, memory map, clocks, IRQs & probe parameters**: read [references/hardware-map.md](references/hardware-map.md).
- **Build, Renode 6-suite verification (`82/82`), real-hardware test (`18/18`) & `frdm-mcxw72` MCP tools**: read [references/verification-and-mcp.md](references/verification-and-mcp.md).

## Standard Engineering Workflow

1. **Edit out-of-tree** under `vendor/nxp/chips/mcxw72/` or `vendor/nxp/boards/mcxw72/frdm-mcxw72/`.
2. **Offline build & simulation first** (no board required):
   - Build (`nsh`, `sensor`, `full`, or `canfd`) using `./scripts/build_mcxw72.sh <cfg> build` (or MCP `build_firmware`); run `clean` before `build` whenever `defconfig` or `Kconfig` changes.
   - Simulate deterministically in Renode (`verify_openvela_phase{1,2,3,4,4_canfd,5}.py` or MCP `run_renode_suite`), including negative-control checks for new assertions.
3. **Physical FRDM-MCXW72 execution (explicit user intent only)**:
   - A connected board alone must **not** trigger automatic flashing, reset, FPB clearing, or VCOM commands.
   - When physical verification is requested, start the MCP server with `--enable-hardware`, pass an explicit probe `serial_no`, flash safely via `jlink_safe_flash` (verifies canonical non-symlink path + ELF-to-BIN byte equality + `<= 2 MiB` + `verifybin`), then run non-destructive `hardware_verify`.
4. **Debug hardware stalls** via MCP `jlink_probe_status` (note: intrusive halt+inspect checking pre-halt `DHCSR`, `PC`/`LR`/`CFSR`/`HFSR`, and stale FPB `COMP0..7`) + `inspect_elf(query="addr2line")` + allowlisted `jlink_read_mem`.
5. **Before committing**: verify `repo_status` reports clean `nuttx/` & `apps/`, matching ELF/BIN SHA-256, and update `docs/HARDWARE_VERIFICATION.md` when hardware-verified artifacts change.
