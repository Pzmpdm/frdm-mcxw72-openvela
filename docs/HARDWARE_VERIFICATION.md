# FRDM-MCXW72 Real-Hardware Verification Record

Reproducible real-silicon verification record for the **openvela (Apache NuttX)** out-of-tree port (`frdm-mcxw72:full` & `frdm-mcxw72:canfd`) running on a physical **NXP FRDM-MCXW72** (`MCXW727CMFTBT`, Arm Cortex-M33 @ 96 MHz).

## Hardware & Environment

- **Board**: NXP FRDM-MCXW72 (`MCXW727CMFTBT`, Cortex-M33 r0p4, `VTref = 3.300 V`)
- **Debug Probe**: On-board MCU-Link (SEGGER J-Link MCU-Link V1, `S/N: 1063531518`, SWD @ `4000 kHz`, device `MCXW727C_M33_0`)
- **Console**: `/dev/cu.usbmodem0010635315181` (`LPUART1`, `115200 8N1`)
- **Firmware Artifact (`full`)**:
  - `out/frdm_mcxw72_full/nuttx.bin` (`340,528` bytes, SHA-256 `6b2157935f81d5305a775e35ce1328765472075cef541b6cf422cdfc7de030f9`)
  - `out/frdm_mcxw72_full/nuttx` (`500,320` bytes, SHA-256 `a93d2ddebe768ccf4b9929152caf9debf0615473af3ec85d0c8ea17ccec05f6d`)
- **Firmware Artifact (`canfd`)**:
  - `out/frdm_mcxw72_canfd/nuttx.bin` (`342,820` bytes, SHA-256 `b5566e27f09cc1e3dc6f61dca185c4e0724278ed11131831e946b5dbb3e7217b`)
  - `out/frdm_mcxw72_canfd/nuttx` (`504,668` bytes, SHA-256 `c2d98e42ae2c0712aedd513d3e4096e538fd183444082fc9d2755f52136b3e4e`)
- **Flash Safety**: Flashed via hardened MCP `jlink_safe_flash` strictly to CM33_0 application region (`0x00000000`, ELF-to-BIN match + `loadbin` + `verifybin` verified byte-for-byte, `fpb_clear_verified=true`, `nbu_access_requested=false`). No mass-erase executed; factory NBU radio firmware (`0x48800000`), `WDOG1` (`0x4001B000`), and external SPI NOR Flash (`/dev/mtd0`) contents untouched.

## Reproduction Commands

```bash
# 1. Build all 4 configurations (nsh, sensor, full, canfd)
./scripts/build_mcxw72.sh full build
./scripts/build_mcxw72.sh canfd build

# 2. Flash CM33_0 application safely (either via blhost ISP or MCP jlink_safe_flash)
#    blhost:  ./scripts/flash_mcxw72.sh out/frdm_mcxw72_full/nuttx.bin

# 3. Run automated non-destructive real-hardware verification (18 checks)
.venv/bin/python scripts/verify_hardware_mcxw72.py --port /dev/cu.usbmodem0010635315181
```

## Verification Results (`18/18 PASS`, Complete Phases 1–5)

| # | Check | Observed Real-Silicon Result | Status |
|---|---|---|---|
| 1 | NSH prompt | `openvela>` | PASS |
| 2 | `uname -a` | `NuttX 0.0.0 ... arm frdm-mcxw72` | PASS |
| 3 | `/dev` device nodes | `buttons`, `console`, `i2c1`, `mtd0` (`MX25R6435F` 8 MiB device registration), `null`, `pwm0`, `rtc0`, `timer0`, `timer1`, `ttyS0`, `ttyS1`, `uorb/`, `usensor`, `userleds`, `watchdog0`, `zero` | PASS |
| 4 | `/dev/uorb` topics | `sensor_accel0`, `sensor_light0` | PASS |
| 5 | `LPI2C1` 100 kHz scan | `i2c dev -b 1 0x18 0x1a` detected `0x19` (`FXLS8964AF`) | PASS |
| 6 | `uORB sensor_accel0` | `norm(a) = 10.30 m/s^2`, `temperature:22.0 °C` (`1/1`) | PASS |
| 7 | `uORB sensor_light0` | `LPADC0` + `ALS-PT19` valid lux sample (`411.41 lux`, `1/1`) | PASS |
| 8 | `LPTMR0 /dev/timer0` | 32.768 kHz XTAL (`CCM32K_STATUS == 0x05`), 3 signals, `Finished` | PASS |
| 9 | `FlexCAN0 can0` lifecycle | `ifup can0...OK` (`RUNNING`) -> `ifdown can0...OK` (`DOWN`) -> `ifup can0...OK` (`RUNNING`), `NETDEV_STATISTICS` active, zero faults | PASS |
| 10 | `FlexCAN0` Phase 4A.1 4-rate bitrate ioctl | `500/75` -> `EBUSY(16)` while UP -> `EINVAL(22)` on `333` & `66036` (u16 overflow) -> complete 4-rate DOWN/SET/UP/GET sweep with allowlisted J-Link `CTRL1 (0x4003B004)` readback at **all 4 rates**: `125 kbps = 0x17630005 (PRESDIV=23)`, `250 kbps = 0x0B630005 (PRESDIV=11)`, `1000 kbps @ 87% = 0x02690006 (PRESDIV=2)`, restored `500 kbps = 0x05630005 (PRESDIV=5)` | PASS |
| 11 | `TPM0` Phase 4B.1 RGB PWM (`/dev/pwm0`) | `pwmctl test` (`failed=0`, invalid freq/ch/dup/duty rejected `EINVAL`, D13/D14 isolation), `pwmctl race` (`cycles=20, d14_ops=420, d13_glitches=0` concurrent `/dev/userleds` contention), `pwmctl ramp 1000 3 60` (`OK`); live J-Link `TPM0` readback @ `1 kHz 25/50/75%`: `SC=0x88`, `MOD=15999 (0x3E7F)`, `C0V=4000`, `C1V=8000`, `C2V=12000`, post-stop `SC=0x00000000`, `CnV=0`. *(D13 Green remains the boot indicator prior to opening `/dev/pwm0`, per Phase 4 plan M-02 contract.)* | PASS |
| 12 | `WDOG0` Phase 4B.2 watchdog (`/dev/watchdog0`) | Stopped at boot (`active=0`), invalid `0`/`999999` ms rejected `EINVAL`, `wdogctl test 1500 6 300` sustained 6 keepalives (`last_left=1164 ms` @ `32.768 kHz/256 = 128 Hz`, ceiling-rounded ticks), clean `WDIOC_STOP` + `3.2 s` (`> 2x` timeout) observation with zero reset (`WDOG1` untouched) | PASS |
| 13 | `CRC0` Phase 5 hardware CRC engine (`0x40023000`) | `p5ctl crc test` (`failed=0`): IEEE 802.3 CRC-32 (`"123456789"` -> `0xcbf43926`), CRC-16/CCITT-FALSE (`0x29b1`), CRC-16/MODBUS (`0x4b37`), 256-byte binary cross-check matching software references bit-for-bit (`0x0eaf01dc`, `0x96a5`, `0xbf7f`), empty (`0x00000000`), invalid mode (`-EINVAL`); allowlisted J-Link `0x40023000` readback verified | PASS |
| 14 | `LPUART0` Phase 5 secondary UART (`/dev/ttyS1`) | `PTA16 RX / PTA17 TX (ALT6, IRQ 44)`, `p5ctl uart1 loopback` (`failed=0`): POSIX `termios` `TCGETS`/`TCSETS` `115200 8N1 raw` + readback verified, exact `47/47` byte hardware loopback (`CTRL.LOOPS=1, RSRC=0`) without affecting `/dev/console` (`/dev/ttyS0`) | PASS |
| 15 | `LPIT0` Phase 5 48 MHz timer (`/dev/timer1`) | `48 MHz (FIRC/2, IRQ 36)` periodic interrupt timer completely independent from `LPTMR0` (`/dev/timer0`): `timer -d /dev/timer1` observed `timeleft` `47406 -> 99956 -> 47405 -> 99957 -> 47405 -> 99957` (< 1 µs jitter), `nsignals=3`, `Finished`; allowlisted J-Link `0x4002F000` (`VERID=0x01000000, PARAM=0x00000404, MCR=0x00000001`) verified | PASS |
| 16 | `RTC` Phase 5 32.768 kHz clock & alarm (`/dev/rtc0`) | `p5ctl rtc set 1767225600` (`OK`), `p5ctl rtc alarm 2` (`reltime=0` rejected `EINVAL`, `RTC_CANCEL_ALARM` succeeded, real-silicon **IRQ 32** alarm fired `fired=1 wait_ms=1750`, `failed=0`); **real-silicon VBAT retention across `SYSRESETREQ` & reflashing verified**: `1767225602` (`TSR=0x6955B902, TPR=0x0000789A, SR=0x00000010 TCE=1`) -> hardware reset -> `1767225605` -> after `canfd` flash -> `1767225636` | PASS |
| 17 | Free heap | `198,632 B` free / `209,624 B` total (`10,992 B` used) | PASS |
| 18 | Continuous stability | Monotonic `cat /proc/uptime`: `2.77 s -> 43.75 s` (`+40.98 s`, zero boot banners / unintended resets) | PASS |

> **Scope note**: On-board `FlexCAN0` bidirectional external-bus CAN/CAN-FD frame exchange requires an external CAN node on **`J21`** (`CANH`/`CANL`); controller bring-up, `UP -> DOWN -> UP` lifecycle, all 4 nominal bitrates + `CTRL1` readbacks, and `canfd` internal hardware loopback (all 16 ISO lengths `0..64 B` + Classic coexistence + FD-RTR rejection) are verified on physical silicon. External-peer CAN/CAN-FD exchange (zero loopback), forced-DOWN carrier notification (`poll()`/`select()` wakes with `POLLHUP|POLLERR`; note upstream `nuttx/net/can/can_recvmsg.c` subscribes only to `CAN_NEWDATA|CAN_POLL`, so indefinite blocking `recv()` requires `SO_RCVTIMEO` or `poll()`), `TPM0` pinmux/D13-isolation, `WDOG0` expiry-reset (`ResetCount == 1`), `LPUART0` external `UARTEchoPeer` (no loopback), and `RTC` retention across a `WDOG0` expiry reset are verified deterministically across all 6 Renode suites (**`82/82 PASS`**).

## Phase 4A.2 ISO CAN-FD + Phase 5 Real-Silicon Qualification (`frdm-mcxw72:canfd`)

- **Firmware Artifact**: `out/frdm_mcxw72_canfd/nuttx.bin` (`342,820` bytes, SHA-256 `b5566e27f09cc1e3dc6f61dca185c4e0724278ed11131831e946b5dbb3e7217b`), flashed via hardened MCP `jlink_safe_flash` (`fpb_clear_verified=true`, `nbu_access_requested=false`).
- **Normal Bus-Mode Register Readback (allowlisted J-Link)**:
  - `MCR (0x4003B000) = 0x00830806` (`FDEN=1`, `MAXMB=6` -> `7 x 72B` MBs in 512 B MB RAM, `IRMQ=1`, `SRXDIS=1`)
  - `CTRL1 (0x4003B004) = 0x05630005` (`LPB=0`, `PRESDIV=5`)
  - `CTRL2 (0x4003B034) = 0x00031000` (`ISOCANFDEN=1`, `EACEN=1`, `RRS=1`)
  - `CBT (0x4003B050) = 0x80A11483` (`BTF=1`, `500 kbps @ 75% SP`)
  - `FDCTRL (0x4003BC00) = 0x80039200` (`FDRATE=1`, `MBDSR0=3` 64 B, `TDCEN=1`, `TDCOFF=18`)
  - `FDCBT (0x4003BC04) = 0x00111442` (`FPRESDIV=1`, `2000 kbps @ 75% SP`)
- **Dual Nominal + Data Bitrate IOCTL**: `500/2000` default -> `EBUSY (16)` while UP -> `EINVAL (22)` on `1000/500` (`data < arbi`), `500/3000` (unsupported), & `66036` (u16 overflow) -> `500/4000` OK -> restore `500/2000`.
- **Internal Hardware Loopback 64-Byte Datapath & Coexistence**:
  - `canctl fdtest loopback`: all 16 legal ISO CAN-FD lengths (`0..8, 12, 16, 20, 24, 32, 48, 64` B, alternating Std/Ext and BRS ON/OFF) passed (`ALL16_LENGTHS failed=0`), Classic CAN coexistence (`0x350`) passed, illegal FD-RTR (`0x360`) rejected in driver, 3-cycle `0 B` heap delta (`199,600 B` constant).
  - Phase 5 re-verified on `canfd` silicon: `p5ctl crc test` (`failed=0`), `p5ctl uart1 loopback` (`47/47 bytes exact`), `timer -d /dev/timer1` (`nsignals=3, Finished`), `p5ctl rtc get` (`epoch=1767225636`, retained across flash), `ifup can0` + `canctl get` (`500/75 data 2000/75`).
- **Qualification Tier Note**: External-bus electrical CAN-FD qualification on **`J21`** (at 2–4 Mbps across physical `TJA1462AT` transceiver + wiring) is **explicitly deferred** until a second physical CAN-FD peer is connected; external-peer CAN-FD verification (zero loopback, incl. freeze rollback & forced-DOWN recovery under active 3-MB saturation + `IllegalFdRtrDropCount == 0`) passes `9/9` in `renode/verify_openvela_phase4_canfd.py` (**`82/82`** across all 6 Renode suites).
