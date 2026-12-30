# FRDM-MCXW72 Hardware & Memory Reference

## MCU & Memory Map (`MCXW727CMFTBT`)

- **Core**: Arm Cortex-M33 r0p4 w/ FPU & TrustZone @ **96 MHz** (`SCG0` FIRC)
- **CM33_0 Program Flash**: `0x00000000 .. 0x001FFFFF` (2 MiB — **hard boundary for flashing**)
- **Factory NBU Radio Flash**: `0x48800000` (**DO NOT ERASE, WRITE, OR READ**)
- **Configured Application SRAM (STCM)**: `0x20000000`, **232 KiB (`237,568` bytes)** (`mcxw727c.ld` / `CONFIG_RAM_SIZE=237568`)
- **External SPI NOR Flash**: `MX25R6435F` (8 MiB, `M25P` `0xC2`/`0x28`, `/dev/mtd0`)

## Active Peripherals, Clocks & Pinmux (Phases 1–5 Complete)

> IRQ numbers below are **external interrupt indices** from `vendor/nxp/chips/mcxw72/include/irq.h` (NuttX internal IRQ numbers add the Cortex-M exception offset).

| Peripheral | Base Address | External IRQ | Clock / Divider (from 96 MHz FIRC) | Pins & Mux | Openvela Device / API |
|---|---|---|---|---|---|
| `LPUART1` | `0x40039000` | `45` | `96 MHz` (`/1`) | `PTC2` RX, `PTC3` TX (`ALT3`) | `/dev/console`, `/dev/ttyS0` (`115200 8N1`) |
| `LPUART0` | `0x40038000` | `44` | `96 MHz` (`/1`) | `PTA16` RX, `PTA17` TX (`ALT6`) | `/dev/ttyS1` (POSIX `termios`, `p5ctl uart1`) |
| `RGPIOA/B/C/D` | `0x48010000` / `20000` / `30000` / `0x40046000` | GPIO IRQs | Bus clock | `ALT1` (`MUX(1)`!) | `/dev/userleds` (D13 RGB, D14), `/dev/buttons` (SW2–SW4) |
| `TPM0` | `0x40031000` | `37` | `16 MHz` (`/6`, auto-PS `1..128`) | `PTA21` CH0 (R), `PTA20` CH1 (B), `PTA19` CH2 (G) (`ALT5`, low-true) | `/dev/pwm0` (exclusive D13 vs `/dev/userleds`, `pwmctl`) |
| `LPSPI1` | `0x40037000` | `43` | `16 MHz` (`/6`, SPI @ 4 MHz) | `PTB0` CS (`ALT1`), `PTB1..3` (`ALT2`) | `/dev/mtd0` (`MX25R6435F` -> LittleFS `/data`) |
| `LPI2C1` | `0x40034000` | `40` | `6 MHz` (`/16`, 100 kHz `MCCR0`) | `PTB4` SDA, `PTB5` SCL (`ALT4 \| ODE`) | `/dev/i2c1` -> `FXLS8964AF @ 0x19` -> `/dev/uorb/sensor_accel0` |
| `LPADC0` + `VREF0` | `0x40047000` / `0x4004A000` | — | Calibrated (`GCC0`/`GCC1`) | `ALS-PT19` ambient light | `/dev/uorb/sensor_light0` |
| `FlexCAN0` | `0x4003B000` | `47` | `48 MHz` (`/2`, 125–1000k nom / 1–4M FD) | `PTC4` TX, `PTC5` RX (`ALT3`) -> U13 -> **`J21`** (`CANH`/`CANL`) | SocketCAN `can0` (`full` Classic / `canfd` ISO CAN-FD, `canctl`) |
| `LPTMR0` | `0x4002D000` | `34` | `32.768 kHz` XTAL (`CCM32K` `0x4001F00C == 0x05`) | Y2 crystal | `/dev/timer0` |
| `LPIT0` | `0x4002F000` | `36` | `48 MHz` (`/2`, 32-bit periodic CH0) | Internal | `/dev/timer1` (independent from `/dev/timer0`) |
| `WDOG0` | `0x4001A000` | `23` | `32.768 kHz / 256 = 128 Hz` (`WDOG1` untouched!) | Internal | `/dev/watchdog0` (stopped at boot, `wdogctl`) |
| `RTC` | `0x4002C000` | `32` (Alarm) / `33` | `32.768 kHz` `CCM32K` (VBAT retained across reset) | Y2 crystal | `/dev/rtc0` (`p5ctl rtc`) |
| `CRC0` | `0x40023000` | — | Bus clock (`MRCC 0x08C`) | Internal | `mcxw72_crc_compute()` (IEEE CRC-32, CCITT-FALSE, MODBUS; `p5ctl crc`) |

> **Board revision note on U13 CAN transceiver**: NXP UM12222 lists U13 as `TJA1057GTK/3Z`, while schematic SPF-91744 Rev C/D documents the change to **`TJA1462AT`** (5 Mbps CAN-FD). Verify the populated U13 marking on your physical board before qualifying high-rate CAN-FD electrical limits.

## Example Workstation Probe & Serial Parameters

- **Debug Probe (example)**: On-board MCU-Link running SEGGER J-Link MCU-Link V1 (pass explicit `--serial-no` / `serial_no` to MCP tools)
- **J-Link Target**: `-device MCXW727C_M33_0 -if SWD -speed 4000`
- **VCOM Serial (example)**: `/dev/cu.usbmodem<id> @ 115200 8N1` (pass explicit `--port` when multiple USB modems exist)
