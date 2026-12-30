# FRDM-MCXW72 Real-Hardware Verification Record

Reproducible real-silicon verification record for the **openvela (Apache NuttX)** out-of-tree port (`frdm-mcxw72:full` & `frdm-mcxw72:canfd`) running on a physical **NXP FRDM-MCXW72** (`MCXW727CMFTBT`, Arm Cortex-M33 @ 96 MHz).

## Hardware & Environment

- **Board**: NXP FRDM-MCXW72 (`MCXW727CMFTBT`, Cortex-M33 r0p4, `VTref = 3.300 V`)
- **Debug Probe**: On-board MCU-Link (SEGGER J-Link MCU-Link V1, `S/N: 1063531518`, SWD @ `4000 kHz`, device `MCXW727C_M33_0`)
- **Console**: `/dev/cu.usbmodem0010635315181` (`LPUART1`, `115200 8N1`)
- **Firmware Artifact (`full`)**: `out/frdm_mcxw72_full/nuttx.bin` (`328,616` bytes, SHA-256 `43c2d1c941f169ae33b914436b857aacc46a6d5f974e8d1fab2655ef66deabc2`)
- **Flash Safety**: Flashed via hardened MCP `jlink_safe_flash` strictly to CM33_0 application region (`0x00000000`, ELF-to-BIN match + `loadbin` + `verifybin` verified byte-for-byte, `fpb_clear_verified=true`, `nbu_access_requested=false`). No mass-erase executed; factory NBU radio firmware (`0x48800000`) and external SPI NOR Flash (`/dev/mtd0`) contents untouched.

## Reproduction Commands

```bash
# 1. Build full (Classic CAN) and canfd (ISO CAN-FD) configurations
./scripts/build_mcxw72.sh full build
./scripts/build_mcxw72.sh canfd build

# 2. Flash CM33_0 application safely (either via blhost ISP or MCP jlink_safe_flash)
#    blhost:  ./scripts/flash_mcxw72.sh out/frdm_mcxw72_full/nuttx.bin

# 3. Run automated non-destructive real-hardware verification
.venv/bin/python scripts/verify_hardware_mcxw72.py --port /dev/cu.usbmodem0010635315181
```

## Verification Results (`14/14 PASS`, complete Phase 4 `4A.1 + 4B.1 + 4B.2`)

| # | Check | Observed Real-Silicon Result | Status |
|---|---|---|---|
| 1 | NSH prompt | `openvela>` | PASS |
| 2 | `uname -a` | `NuttX 0.0.0 ... arm frdm-mcxw72` | PASS |
| 3 | `/dev` device nodes | `buttons`, `console`, `i2c1`, `mtd0` (`MX25R6435F` 8 MiB device registration), `null`, `pwm0`, `timer0`, `ttyS0`, `uorb/`, `usensor`, `userleds`, `watchdog0`, `zero` | PASS |
| 4 | `/dev/uorb` topics | `sensor_accel0`, `sensor_light0` | PASS |
| 5 | `LPI2C1` 100 kHz scan | `i2c dev -b 1 0x18 0x1a` detected `0x19` (`FXLS8964AF`) | PASS |
| 6 | `uORB sensor_accel0` | `norm(a) = 10.42 m/s^2`, `temperature:23.0 °C` (`1/1`) | PASS |
| 7 | `uORB sensor_light0` | `LPADC0` + `ALS-PT19` valid lux sample (`1/1`) | PASS |
| 8 | `LPTMR0 /dev/timer0` | 32.768 kHz XTAL (`CCM32K_STATUS == 0x05`), 3 signals, `Finished` | PASS |
| 9 | `FlexCAN0 can0` lifecycle | `ifup can0...OK` (`RUNNING`) -> `ifdown can0...OK` (`DOWN`) -> `ifup can0...OK` (`RUNNING`), `NETDEV_STATISTICS` active, zero faults | PASS |
| 10 | `FlexCAN0` Phase 4A.1 4-rate bitrate ioctl | `500/75` -> `EBUSY(16)` while UP -> `EINVAL(22)` on `333` & `66036` (u16 overflow) -> complete 4-rate DOWN/SET/UP/GET sweep with allowlisted J-Link `CTRL1 (0x4003B004)` readback at **all 4 rates**: `125 kbps = 0x17630005 (PRESDIV=23)`, `250 kbps = 0x0B630005 (PRESDIV=11)`, `1000 kbps @ 87% = 0x02690006 (PRESDIV=2)`, restored `500 kbps = 0x05630005 (PRESDIV=5)` | PASS |
| 11 | `TPM0` Phase 4B.1 RGB PWM (`/dev/pwm0`) | `pwmctl test` (`failed=0`, invalid freq/ch/dup/duty rejected `EINVAL`, D13/D14 isolation), `pwmctl race` (`cycles=20, d13_glitches=0` concurrent `/dev/userleds` contention), `pwmctl ramp 1000 3 60` (`OK`); live J-Link `TPM0` readback @ `1 kHz 25/50/75%`: `SC=0x88`, `MOD=15999 (0x3E7F)`, `C0V=4000`, `C1V=8000`, `C2V=12000`, post-stop `SC=0x00000000`, `CnV=0`. *(Unattended bench run verified register/pinmux/isolation behavior; human optical inspection & oscilloscope capture are optional bench additions. D13 Green remains the boot indicator prior to opening `/dev/pwm0`, per Phase 4 plan M-02 contract.)* | PASS |
| 12 | `WDOG0` Phase 4B.2 watchdog (`/dev/watchdog0`) | Stopped at boot (`active=0`), invalid `0`/`999999` ms rejected `EINVAL`, `wdogctl test 1500 6 300` sustained 6 keepalives (`last_left=1164 ms` @ `32.768 kHz/256 = 128 Hz`, ceiling-rounded ticks), clean `WDIOC_STOP` + `3.2 s` (`> 2x` timeout) observation with zero reset (`WDOG1` untouched) | PASS |
| 13 | Free heap | `199,728 B` free / `210,424 B` total (`10,696 B` used) | PASS |
| 14 | Continuous stability | Monotonic `cat /proc/uptime`: `2.77 s -> 35.68 s` (`+32.91 s`, zero boot banners / unintended resets) | PASS |

> **Scope note**: On-board `FlexCAN0` bidirectional external-bus CAN frame exchange requires an external CAN bus transceiver/peer on **`J21`** (`CANH`/`CANL`); controller bring-up, `UP -> DOWN -> UP` lifecycle, and all 4 nominal bitrates + `CTRL1` readbacks are verified on physical silicon. Full multi-frame external-peer CAN exchange, forced-DOWN carrier notification (`poll()`/`select()` wakes with `POLLHUP|POLLERR`; note upstream `nuttx/net/can/can_recvmsg.c` subscribes only to `CAN_NEWDATA|CAN_POLL`, so indefinite blocking `recv()` requires `SO_RCVTIMEO` or `poll()`), `TPM0` pinmux/D13-isolation, and `WDOG0` expiry-reset (`ResetCount == 1`) are verified deterministically in `renode/verify_openvela_phase3.py` (`24/24 PASS`) and `renode/verify_openvela_phase4.py` (`20/20 PASS`, **`74/74`** across all 5 Renode suites).

## Phase 4A.2 ISO CAN-FD Real-Silicon Qualification (`frdm-mcxw72:canfd`)

- **Firmware Artifact**: `out/frdm_mcxw72_canfd/nuttx.bin` (`330,908` bytes, SHA-256 `40252a572edbad9180e039b211ea58375a0d2de3dc25041a835c8a3387ed93f4`), flashed via hardened MCP `jlink_safe_flash` (`fpb_clear_verified=true`, `nbu_access_requested=false`).
- **Normal Bus-Mode Register Readback (allowlisted J-Link)**:
  - `MCR (0x4003B000) = 0x00830806` (`FDEN=1`, `MAXMB=6` -> `7 x 72B` MBs in 512 B MB RAM, `IRMQ=1`, `SRXDIS=1`)
  - `CTRL1 (0x4003B004) = 0x05630005` (`LPB=0`, `PRESDIV=5`)
  - `CTRL2 (0x4003B034) = 0x00031000` (`ISOCANFDEN=1`, `EACEN=1`, `RRS=1`)
  - `CBT (0x4003B050) = 0x80A11483` (`BTF=1`, `500 kbps @ 75% SP`)
  - `FDCTRL (0x4003BC00) = 0x80039200` (`FDRATE=1`, `MBDSR0=3` 64 B, `TDCEN=1`, `TDCOFF=18`)
  - `FDCBT (0x4003BC04) = 0x00111442` (`FPRESDIV=1`, `2000 kbps @ 75% SP`)
- **Dual Nominal + Data Bitrate IOCTL**: `500/2000` default -> `EBUSY (16)` while UP -> `EINVAL (22)` on `1000/500` (`data < arbi`), `500/3000` (unsupported), & `66036` (u16 overflow) -> `500/4000` OK -> restore `500/2000`.
- **Internal Hardware Loopback 64-Byte Datapath (`canctl loopback 1`, `CTRL1=0x05631005 LPB=1`, `FDCTRL=0x80030000 TDCEN=0`)**:
  - `canctl fdtest loopback`: all 16 legal ISO CAN-FD lengths (`0..8, 12, 16, 20, 24, 32, 48, 64` B, alternating Std/Ext and BRS ON/OFF with 64 B BRS=1 and 48 B BRS=0) passed (`ALL16_LENGTHS failed=0`), Classic CAN coexistence (`0x350`) passed (`CLASSIC_COEX OK`), illegal FD-RTR (`0x360`) rejected in driver (`FD_RTR_REJECT OK`).
  - **Multi-cycle memory stability**: 3 consecutive `canctl fdtest loopback` cycles showed identical `free` heap before and after every cycle (`199,600 -> 199,600 -> 199,600 -> 199,600 B`, `0 B` delta; no socket/buffer leak).
- **Qualification Tier Note**: External-bus electrical CAN-FD qualification on **`J21`** (at 2–4 Mbps across physical `TJA1462AT` transceiver + wiring) is **explicitly deferred** until a second physical CAN-FD peer is connected; full external-peer CAN-FD verification (zero loopback, incl. successful freeze rollback & forced-DOWN recovery under active 3-MB saturation + `IllegalFdRtrDropCount == 0`) passes `9/9` in `renode/verify_openvela_phase4_canfd.py` (**`74/74`** across all 5 Renode suites).
