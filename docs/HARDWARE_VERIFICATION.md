# FRDM-MCXW72 Real-Hardware Verification Record

Reproducible real-silicon verification record for the **openvela (Apache NuttX)** out-of-tree port (`frdm-mcxw72:full` & `frdm-mcxw72:canfd`) running on a physical **NXP FRDM-MCXW72** (`MCXW727CMFTBT`, Arm Cortex-M33 @ 96 MHz).

## Hardware & Environment

- **Board**: NXP FRDM-MCXW72 (`MCXW727CMFTBT`, Cortex-M33 r0p4, `VTref = 3.300 V`)
- **Debug Probe**: On-board MCU-Link (SEGGER J-Link MCU-Link V1, `S/N: 1063531518`, SWD @ `4000 kHz`, device `MCXW727C_M33_0`)
- **Console**: `/dev/cu.usbmodem0010635315181` (`LPUART1`, `115200 8N1`)
- **Firmware Artifact (`full`, with `CONFIG_DEBUG_SYMBOLS=y` for CLion/GDB source debugging)**:
  - `out/frdm_mcxw72_full/nuttx.bin` (`572,200` bytes, SHA-256 `9dafc36154b5d7c51950be00420c2515f57540162a23c94f98f040fa8fac3c35`)
  - `out/frdm_mcxw72_full/nuttx` (`6,999,820` bytes, SHA-256 `69930e8d27b98c15f601be41567ca2576fb44a59cb5704b56b08986ccb8b39b1`)
- **Firmware Artifact (`canfd`, with `CONFIG_DEBUG_SYMBOLS=y`)**:
  - `out/frdm_mcxw72_canfd/nuttx.bin` (`575,692` bytes, SHA-256 `9731e1e5331c8edb936f25edc3869bf3f494df76084fbb81821440b8c712995c`)
  - `out/frdm_mcxw72_canfd/nuttx` (`7,004,920` bytes, SHA-256 `a10c54b416969fb716a9e0b27b0125c23d25f253820e8b5510abc0bd4b672a44`)
- **Flash Safety**: Flashed via hardened MCP `jlink_safe_flash` strictly to CM33_0 application region (`0x00000000`, ELF-to-BIN match + `loadbin` + `verifybin` verified byte-for-byte, `fpb_clear_verified=true`, `nbu_access_requested=false`). No mass-erase executed; factory NBU radio firmware (`0x48800000`), `WDOG1` (`0x4001B000`), and external SPI NOR Flash (`/dev/mtd0`) contents untouched.

## Reproduction Commands

```bash
# 1. Build all 4 configurations (nsh, sensor, full, canfd)
./scripts/build_mcxw72.sh nsh build
./scripts/build_mcxw72.sh sensor build
./scripts/build_mcxw72.sh full build
./scripts/build_mcxw72.sh canfd build

# 2. Flash CM33_0 application safely (J-Link SWD or blhost ISP)
#    J-Link:  ./scripts/flash_jlink_mcxw72.sh full
#    blhost:  ./scripts/flash_mcxw72.sh out/frdm_mcxw72_full/nuttx.bin

# 3a. Run default non-destructive real-hardware verification (18 checks; preserves /dev/mtd0 & retained RTC state/alarms)
.venv/bin/python scripts/verify_hardware_mcxw72.py --port /dev/cu.usbmodem0010635315181

# 3b. Optional opt-in RTC set/alarm test (saves & restores original epoch with elapsed-time compensation in try/finally)
.venv/bin/python scripts/verify_hardware_mcxw72.py --port /dev/cu.usbmodem0010635315181 --test-rtc-write
```

## Verification Results (`18/18 PASS`, Complete Phases 1–5)

| # | Check | Observed Real-Silicon Result | Status |
|---|---|---|---|
| 1 | NSH prompt | `openvela>` | PASS |
| 2 | `uname -a` | `NuttX 0.0.0 ... arm frdm-mcxw72` | PASS |
| 3 | `/dev` device nodes | `buttons`, `console`, `i2c1`, `mtd0` (`MX25R6435F` 8 MiB device registration), `null`, `pwm0`, `rtc0`, `timer0`, `timer1`, `ttyS0`, `ttyS1`, `uorb/`, `usensor`, `userleds`, `watchdog0`, `zero` | PASS |
| 4 | `/dev/uorb` topics | `sensor_accel0`, `sensor_light0` | PASS |
| 5 | `LPI2C1` 100 kHz scan | `i2c dev -b 1 0x18 0x1a` detected `0x19` (`FXLS8964AF`) | PASS |
| 6 | `uORB sensor_accel0` | `norm(a) = 10.29 m/s^2`, valid temperature (`1/1`) | PASS |
| 7 | `uORB sensor_light0` | `LPADC0` + `ALS-PT19` valid lux sample (`1/1`) | PASS |
| 8 | `LPTMR0 /dev/timer0` | 32.768 kHz XTAL (`CCM32K_STATUS == 0x05`), verified strictly post-`"Start the timer"` with active `flags=00000003` countdown, `nsignals=3`, `Finished` | PASS |
| 9 | `FlexCAN0 can0` lifecycle | `ifup can0...OK` (`RUNNING`) -> `ifdown can0...OK` (`DOWN`) -> `ifup can0...OK` (`RUNNING`), `NETDEV_STATISTICS` active, zero faults | PASS |
| 10 | `FlexCAN0` Phase 4A.1 4-rate bitrate ioctl | `500/75` -> `EBUSY(16)` while UP -> `EINVAL(22)` on `333` & `66036` (u16 overflow) -> complete 4-rate DOWN/SET/UP/GET sweep with allowlisted J-Link `CTRL1 (0x4003B004)` readback at **all 4 rates**: `125 kbps = 0x17630005 (PRESDIV=23)`, `250 kbps = 0x0B630005 (PRESDIV=11)`, `1000 kbps @ 87% = 0x02690006 (PRESDIV=2)`, restored `500 kbps = 0x05630005 (PRESDIV=5)` | PASS |
| 11 | `TPM0` Phase 4B.1 RGB PWM (`/dev/pwm0`) | `pwmctl test` (`failed=0`, invalid freq/ch/dup/duty rejected `EINVAL`, D13/D14 isolation), `pwmctl race` (`cycles=20, d14_ops=420, d13_glitches=0` concurrent `/dev/userleds` contention), `pwmctl ramp 1000 3 60` (`OK`); live J-Link `TPM0` readback @ `1 kHz 25/50/75%`: `SC=0x88`, `MOD=15999 (0x3E7F)`, `C0V=4000`, `C1V=8000`, `C2V=12000`, post-stop `SC=0x00000000`, `CnV=0`. *(D13 Green remains the boot indicator prior to opening `/dev/pwm0`, per Phase 4 plan M-02 contract.)* | PASS |
| 12 | `WDOG0` Phase 4B.2 watchdog (`/dev/watchdog0`) | Stopped at boot (`active=0`), invalid `0`/`999999` ms rejected `EINVAL`, `wdogctl test 1500 6 300` sustained 6 keepalives (`last_left=1164 ms` @ `32.768 kHz/256 = 128 Hz`, ceiling-rounded ticks), clean `WDIOC_STOP` + `3.2 s` (`> 2x` timeout) observation with zero reset (`WDOG1` untouched) | PASS |
| 13 | `CRC0` Phase 5 hardware CRC engine (`0x40023000`) | `p5ctl crc test` (`failed=0`): IEEE 802.3 CRC-32 (`"123456789"` -> `0xcbf43926`), CRC-16/CCITT-FALSE (`0x29b1`), CRC-16/MODBUS (`0x4b37`), 256-byte binary cross-check matching software references bit-for-bit (`0x0eaf01dc`, `0x96a5`, `0xbf7f`), empty (`0x00000000`), invalid mode (`-EINVAL`); allowlisted J-Link `0x40023000` readback verified | PASS |
| 14 | `LPUART0` Phase 5 secondary UART (`/dev/ttyS1`) | `PTA16 RX / PTA17 TX (ALT6, IRQ 44)`, `p5ctl uart1 loopback` (`failed=0`): negative controls (`2.6 Mbps`, exact `2.5%` boundary counterexample `2,601,623 bps`, `PARENB`, `CS7`) rejected `EINVAL` with hardware `BAUD` unchanged; genuine hardware reconfiguration `115200 -> 921600` (`BAUD=0x19000004`, `OSR=25/26x, SBR=4, +0.16%`) `-> 115200` (`BAUD=0x10000031`, `OSR=16/17x, SBR=49, +0.04%`) with full `cfmakeraw()` `termios` flag readback; exact `47/47` byte hardware loopback (`CTRL.LOOPS=1, RSRC=0`) without affecting `/dev/console` (`/dev/ttyS0`) | PASS |
| 15 | `LPIT0` Phase 5 48 MHz timer (`/dev/timer1`) | `48 MHz (FIRC/2, IRQ 36)` periodic interrupt timer verified strictly post-`"Start the timer"` (polled `TCIOC_GETSTATUS` countdown observed, `flags=00000003`, `nsignals=3`, `Finished`) PLUS simultaneous coexistence with `LPTMR0` (`p5ctl timers`: `t0(LPTMR0) sigs=5 mid=79956/80000`, `t1(LPIT0) sigs=6 mid=3466/50000`, zero post-stop signals, `failed=0`); allowlisted J-Link `0x4002F000` (`VERID=0x01000000, PARAM=0x00000404, MCR=0x00000001`) verified | PASS |
| 16 | `RTC` Phase 5 32.768 kHz clock & alarm (`/dev/rtc0`) | **Default non-destructive mode**: verified monotonic ticking without mutating VBAT time or alarms (`1767226832 -> 1767226834 set=1`). **Opt-in `--test-rtc-write` mode**: saved `1767226880` -> `p5ctl rtc set 1767225600` -> `p5ctl rtc alarm 2` (`reltime=0` `EINVAL`, `RTC_CANCEL_ALARM` OK, real-silicon **IRQ 32** `fired=1 wait_ms=1750`, `failed=0`) -> restored `1767226886` in `finally`; real-silicon VBAT retention across `SYSRESETREQ` & reflashing (`1767226886 -> 1767226912 set=1`) verified | PASS |
| 17 | Free heap | `198,624 B` free / `209,624 B` total (`11,000 B` used) | PASS |
| 18 | Continuous stability | Monotonic `cat /proc/uptime`: `2.72 s -> 42.65 s` (`+39.93 s` default) and `44.45 s -> 89.59 s` (`+45.14 s` opt-in), zero boot banners / unintended resets | PASS |

> **Scope note**: On-board `FlexCAN0` bidirectional external-bus CAN/CAN-FD frame exchange requires an external CAN node on **`J21`** (`CANH`/`CANL`); controller bring-up, `UP -> DOWN -> UP` lifecycle, all 4 nominal bitrates + `CTRL1` readbacks, and `canfd` internal hardware loopback (all 16 ISO lengths `0..64 B` + Classic coexistence + FD-RTR rejection) are verified on physical silicon. External-peer CAN/CAN-FD exchange (zero loopback), forced-DOWN carrier notification (`poll()`/`select()` wakes with `POLLHUP|POLLERR`; note upstream `nuttx/net/can/can_recvmsg.c` subscribes only to `CAN_NEWDATA|CAN_POLL`, so indefinite blocking `recv()` requires `SO_RCVTIMEO` or `poll()`), `TPM0` pinmux/D13-isolation, `WDOG0` expiry-reset (`ResetCount == 1`), `LPUART0` external `UARTEchoPeer` (no loopback), `RTC` M-03 boundary-crossing alarm recovery (`wait_ms=0`), `RTC` R2-M03 post-TAR unstable-TSR disarm (`ETIMEDOUT`, `TAIE=0`, `TAR=0`), and low-epoch (`500`) VBAT `set=1` retention across an attributed `WDOG0` reset (`ResetCount 0 -> 1`) are verified deterministically across all 6 Renode suites (**`84/84 PASS`**).

## Phase 4A.2 ISO CAN-FD + Phase 5 Real-Silicon Qualification (`frdm-mcxw72:canfd`)

- **Firmware Artifact**: `out/frdm_mcxw72_canfd/nuttx.bin` (`346,132` bytes, SHA-256 `9baf6b38141f203ff61e2a46117137fbb18be3f020f3d69e5b451b4d2968b30c`), flashed via hardened MCP `jlink_safe_flash` (`fpb_clear_verified=true`, `nbu_access_requested=false`).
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
  - Phase 5 re-verified on `canfd` silicon: `p5ctl crc test` (`failed=0`), `p5ctl uart1 loopback` (`921600<->115200`, `47/47 bytes exact`), `p5ctl timers` (`simultaneous t0=5 t1=6, failed=0`), `p5ctl rtc get` (`epoch=1767226912 set=1`, retained across flash), `ifup can0` + `canctl get` (`500/75 data 2000/75`).
- **Qualification Tier Note**: External-bus electrical CAN-FD qualification on **`J21`** (at 2–4 Mbps across physical `TJA1462AT` transceiver + wiring) is **explicitly deferred** until a second physical CAN-FD peer is connected; external-peer CAN-FD verification (zero loopback, incl. freeze rollback & forced-DOWN recovery under active 3-MB saturation + `IllegalFdRtrDropCount == 0`) passes `9/9` in `renode/verify_openvela_phase4_canfd.py` (**`84/84`** across all 6 Renode suites).
