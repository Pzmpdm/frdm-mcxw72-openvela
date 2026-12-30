# FRDM-MCXW72 openvela Port

Apache NuttX / **openvela** chip and board support package (BSP) for the **NXP FRDM-MCXW72** development board (**MCXW727CMFTBT**, Arm Cortex-M33 @ 96 MHz, 2 MB Flash, 240 KB STCM, 8 MB external SPI NOR Flash, FXLS8964AF accelerometer, ALS-PT19 ambient light sensor).

Implemented cleanly out-of-tree under `vendor/nxp/` using openvela's `CONFIG_ARCH_CHIP_CUSTOM` + `CONFIG_ARCH_BOARD_CUSTOM` architecture — zero modifications required to upstream `nuttx/` or `apps/`.

## Progress

- [x] **Phase 0**: Minimal shallow-clone openvela bootstrap (~600 MB), macOS CMake+Ninja toolchain, safe `blhost` flashing script (dynamically aligns 8 KB erase region and strictly preserves NBU radio firmware at `0x48800000`).
- [x] **Phase 1**: MCXW727C chip bring-up (`SCG0` 96 MHz FIRC, `MRCC0`, 78 external IRQs, SysTick, interrupt-driven `LPUART1` console) + `frdm-mcxw72:nsh` verified in Renode.
- [x] **Phase 2A**: `PORT` + `RGPIO` (D13 RGB LED / D14 / SW2–SW4 via `/dev/userleds` & `/dev/buttons`), `LPSPI1` + `MX25R6435F` 8 MB SPI NOR Flash MTD (`/dev/mtd0`) + **LittleFS** auto-mount at `/data`.
- [x] **Phase 2B**: `LPI2C1` (`/dev/i2c1`) + `FXLS8964AF` accelerometer/temperature driver integrated with **openvela uORB** (`/dev/uorb/sensor_accel0`), plus `LPADC0` + `VREF0` ambient light sensor (`ALS-PT19`, `/dev/uorb/sensor_light0`).

## Resource Footprint (`sensor` full Phase 2 config)

- **Flash**: `244,256 B / 2 MB` (`11.65%`)
- **Static SRAM**: `10,760 B / 232 KB` (`4.53%`)
- **Runtime Free Heap**: `~212 KB` available in NSH

## Quick Start

```bash
# 1. Bootstrap minimal openvela core repos & Python venv (~600 MB)
./scripts/setup_openvela.sh

# 2. Build Phase 1 minimal NSH or Phase 2 full sensor+LittleFS firmware
./scripts/build_mcxw72.sh nsh build
./scripts/build_mcxw72.sh sensor build

# 3. Verify end-to-end in Renode (no hardware required)
python3 renode/verify_openvela_phase1.py
python3 renode/verify_openvela_phase2.py

# 4. Safe flash to FRDM-MCXW72 via MCU-Link (preserves NBU @ 0x48800000)
./scripts/flash_mcxw72.sh out/frdm_mcxw72_sensor/nuttx.bin
```

## Verified NSH Commands (`sensor` config)

```text
openvela> ls /dev/uorb
sensor_accel0  sensor_light0
openvela> mount
  /data type littlefs
  /proc type procfs
openvela> i2c dev -b 1 0x18 0x1a
openvela> uorb_listener -n 1 sensor_accel0
openvela> uorb_listener -n 1 sensor_light0
```

## Directory Layout

- `vendor/nxp/chips/mcxw72/` — MCXW727C chip port (clocks, IRQ, SysTick, LPUART, RGPIO, LPSPI, LPI2C, LPADC).
- `vendor/nxp/boards/mcxw72/frdm-mcxw72/` — FRDM-MCXW72 board configs (`nsh`, `sensor`), linker script, bring-up, uORB sensor lower-halfs.
- `renode/` — Deterministic Renode platform description (including `NXP_RGPIO`, `NXP_LPTMR`, `NXP_LPSPI`, `FXLS8964AF`) and automated verification scripts.
- `scripts/` — Bootstrap, CMake/Ninja build wrapper, and NBU-safe `spsdk`/`blhost` flash script.
