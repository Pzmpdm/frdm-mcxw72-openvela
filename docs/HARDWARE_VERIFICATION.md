# FRDM-MCXW72 Real-Hardware Verification Record

Reproducible real-silicon verification record for the **openvela (Apache NuttX)** out-of-tree port (`frdm-mcxw72:full`) running on a physical **NXP FRDM-MCXW72** (`MCXW727CMFTBT`, Arm Cortex-M33 @ 96 MHz).

## Hardware & Environment

- **Board**: NXP FRDM-MCXW72 (`MCXW727CMFTBT`, Cortex-M33 r0p4, `VTref = 3.300 V`)
- **Debug Probe**: On-board MCU-Link (SEGGER J-Link MCU-Link V1, `S/N: 1063531518`, SWD @ `4000 kHz`, device `MCXW727C_M33_0`)
- **Console**: `/dev/cu.usbmodem0010635315181` (`LPUART1`, `115200 8N1`)
- **Firmware Artifact**: `out/frdm_mcxw72_full/nuttx.bin` (`318,212` bytes, SHA-256 `be40ca92c357cc50948e57910a3c8a7952a34b5b9977250038296931aa763e43`)
- **Flash Safety**: Flashed via hardened MCP `jlink_safe_flash` strictly to CM33_0 application region (`0x00000000`, ELF-to-BIN match + `loadbin` + `verifybin` verified byte-for-byte, `fpb_clear_verified=true`, `nbu_access_requested=false`). No mass-erase executed; factory NBU radio firmware (`0x48800000`) and external SPI NOR Flash (`/dev/mtd0`) contents untouched.

## Reproduction Commands

```bash
# 1. Build full configuration
./scripts/build_mcxw72.sh full build

# 2. Flash CM33_0 application safely (either via blhost ISP or J-Link loadbin @ 0x00000000)
#    blhost:  ./scripts/flash_mcxw72.sh out/frdm_mcxw72_full/nuttx.bin
#    J-Link:  JLinkExe -NoGui 1 -ExitOnError 1 -AutoConnect 1 -device MCXW727C_M33_0 \
#               -if SWD -speed 4000 -CommandFile <loadbin+verifybin @ 0x00000000>

# 3. Run automated non-destructive real-hardware verification
.venv/bin/python scripts/verify_hardware_mcxw72.py --port /dev/cu.usbmodem0010635315181
```

## Verification Results (`12/12 PASS`, incl. Phase 4A.1)

| # | Check | Observed Real-Silicon Result | Status |
|---|---|---|---|
| 1 | NSH prompt | `openvela>` | PASS |
| 2 | `uname -a` | `NuttX 0.0.0 ... arm frdm-mcxw72` | PASS |
| 3 | `/dev` device nodes | `buttons`, `console`, `i2c1`, `mtd0` (`MX25R6435F` 8 MiB device registration), `null`, `timer0`, `ttyS0`, `uorb/`, `usensor`, `userleds`, `zero` | PASS |
| 4 | `/dev/uorb` topics | `sensor_accel0`, `sensor_light0` | PASS |
| 5 | `LPI2C1` 100 kHz scan | `i2c dev -b 1 0x18 0x1a` detected `0x19` (`FXLS8964AF`) | PASS |
| 6 | `uORB sensor_accel0` | `norm(a) = 9.13 m/s^2`, `temperature:26.0 °C` (`1/1`) | PASS |
| 7 | `uORB sensor_light0` | `LPADC0` + `ALS-PT19` valid lux sample (`1/1`) | PASS |
| 8 | `LPTMR0 /dev/timer0` | 32.768 kHz XTAL (`CCM32K_STATUS == 0x05`; independently spot-checked via J-Link `mem32 0x4001F00C = 0x00000005`), 3 signals, `Finished` | PASS |
| 9 | `FlexCAN0 can0` lifecycle | `ifup can0...OK` (`RUNNING`) -> `ifdown can0...OK` (`DOWN`) -> `ifup can0...OK` (`RUNNING`), `NETDEV_STATISTICS` active, zero faults | PASS |
| 10 | `FlexCAN0` Phase 4A.1 bitrate ioctl | `canctl get` (`500/75`) -> `EBUSY (16)` while UP -> `EINVAL (22)` on 333 kbps -> `125/75` -> `1000/87` -> restore `500/75`; allowlisted J-Link `CTRL1 (0x4003B004) = 0x05630005` (`PRESDIV = 5`) | PASS |
| 11 | Free heap | `199,992 B` free / `210,464 B` total (`10,472 B` used) | PASS |
| 12 | WDOG0 disabled stability | Monotonic `cat /proc/uptime`: `3.28 s -> 22.32 s` (`+19.04 s`, zero boot banners / unintended resets while `WDOG0` is disabled; active watchdog driver scheduled in Phase 4B.2) | PASS |

> **Scope note**: On-board `FlexCAN0` bidirectional CAN frame exchange requires an external CAN bus transceiver/peer on **`J21`** (`CANH`/`CANL`); controller bring-up, `UP -> DOWN -> UP` register lifecycle, and `SIOCGCANBITRATE`/`SIOCSCANBITRATE` + `CTRL1` register programming are verified on physical silicon, while full multi-frame bidirectional Standard/Extended/RTR/exhaustion/saturation/freeze-rollback/direct-recovery/R5-01 poll notification CAN bus exchange is verified deterministically against an external `CANEchoPeer` in `renode/verify_openvela_phase3.py` (`24/24 PASS`) and `renode/verify_openvela_phase4.py` (`11/11 PASS`, `56/56` across all 4 phases).
