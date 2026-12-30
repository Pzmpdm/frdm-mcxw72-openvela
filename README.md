# FRDM-MCXW72 openvela Port

Apache NuttX / **openvela** chip and board support package (BSP) for the **NXP FRDM-MCXW72** development board (**MCXW727CMFTBT**, Arm Cortex-M33 @ 96 MHz, 2 MB Flash, 240 KB STCM, 8 MB external SPI NOR Flash, FXLS8964AF accelerometer, ALS-PT19 ambient light sensor).

Implemented cleanly out-of-tree under `vendor/nxp/` using openvela's `CONFIG_ARCH_CHIP_CUSTOM` + `CONFIG_ARCH_BOARD_CUSTOM` architecture — zero modifications required to upstream `nuttx/` or `apps/`.

## Progress

- [x] **Phase 0**: Minimal shallow-clone openvela bootstrap (~600 MB), macOS CMake+Ninja toolchain, safe `blhost` flashing script (protects NBU firmware at `0x48800000`).
- [x] **Phase 1**: MCXW727C chip bring-up (`SCG0` 96 MHz FIRC, `MRCC0`, 78 external IRQs, SysTick, interrupt-driven `LPUART1` console) + `frdm-mcxw72:nsh` verified in Renode.
- [ ] **Phase 2A**: `PORT` + `RGPIO` (D13 RGB LED / D14 / SW2), `LPSPI1` + `MX25R6435F` 8 MB SPI NOR Flash MTD + **LittleFS** auto-mount at `/data`.
- [ ] **Phase 2B**: `LPI2C1` + `FXLS8964AF` accelerometer/temperature driver integrated with **openvela uORB**, plus `LPADC0` + `VREF0` ambient light sensor (`ALS-PT19`).

## Quick Start

```bash
# 1. Bootstrap minimal openvela core repos & Python venv
./scripts/setup_openvela.sh

# 2. Build NSH firmware
./scripts/build_mcxw72.sh nsh build

# 3. Verify in Renode (no hardware required)
python3 renode/verify_openvela_phase1.py

# 4. Safe flash to FRDM-MCXW72 via MCU-Link (preserves NBU @ 0x48800000)
./scripts/flash_mcxw72.sh out/frdm_mcxw72_nsh/nuttx.bin
```

## Directory Layout

- `vendor/nxp/chips/mcxw72/` — MCXW727C chip port (clocks, IRQ, SysTick, LPUART, RGPIO, LPSPI, LPI2C, LPADC).
- `vendor/nxp/boards/mcxw72/frdm-mcxw72/` — FRDM-MCXW72 board configs (`nsh`, `sensor`), linker script, bring-up.
- `renode/` — Deterministic Renode platform description and automated verification scripts.
- `scripts/` — Bootstrap, CMake/Ninja build wrapper, and NBU-safe `spsdk`/`blhost` flash script.
