# FRDM-MCXW72 openvela — Phase 4 Engineering Plan

Co-designed with **Codex Astra (`gpt-6.3-astra`)** after Phase 3 passed Round 5 acceptance (`ca6dea3`, `45/45` Renode + `11/11` physical FRDM-MCXW72).

## Architectural Invariants

- **Zero upstream edits**: `nuttx/` and `apps/` remain 100% unmodified.
- **Zero NBU accesses**: No reads, writes, or mass-erase on NBU radio flash (`0x48800000`). MU0/NBU discovery and WFI/low-power idle are deferred to Phase 5 (`4C`).
- **Preserve Phase 3 baseline**: Keep `frdm-mcxw72:nsh` (`7/7`), `frdm-mcxw72:sensor` (`14/14`), and Classic CAN `frdm-mcxw72:full` (`24/24`) green throughout Phase 4.
- **Separate qualification tiers**: Report simulation (Renode), physical silicon loopback/controller lifecycle, and physical external-bus electrical qualification separately.

---

## Ordered Milestones (`4A.1 → 4B.1 → 4A.2 → 4B.2`)

### Milestone 1 — `4A.1`: FlexCAN0 Production Hardening & Bitrate IOCTL (Mandatory)

- **Scope**:
  - `vendor/nxp/chips/mcxw72/mcxw72_flexcan.c`, `vendor/nxp/chips/mcxw72/Kconfig`, `vendor/nxp/boards/mcxw72/frdm-mcxw72/configs/full/defconfig`
  - `renode/peripherals/MCXW72_FlexCAN.cs`, `renode/verify_openvela_phase4.py`, `scripts/verify_hardware_mcxw72.py`
- **Deliverables**:
  1. **Close `R5-01` (forced-DOWN notification)**: Track carrier state cleanly (`netdev_carrier_on`/`netdev_carrier_off`) so a forced-DOWN transition on double freeze/exit failure notifies `poll`/`select` waiters with `POLLHUP | POLLERR` exactly once without duplicate events on ordinary `ifdown` (explicitly documenting upstream NuttX `can_recvmsg.c` blocking-receive semantics).
  2. **Bitrate IOCTL (`SIOCGCANBITRATE` / `SIOCSCANBITRATE`)**: Enable `CONFIG_NETDEV_IOCTL` + `CONFIG_NETDEV_CAN_BITRATE_IOCTL` supporting qualified nominal bitrates **125, 250, 500 (default, 75% SP), and 1000 kbit/s** (`struct can_ioctl_data_s`, kbit/s + integer sample-point %). `GET` returns effective config; `SET` succeeds while `DOWN`, returns `-EBUSY` while `UP`, rejects unsupported values without mutating prior config, and applies validated timing on next `ifup`.
- **Definition of Done (DoD)**:
  - **Renode**: Poll waiter wakes once on forced-DOWN; successful rollback emits no false DOWN; direct `ifup` still recovers; all 4 bitrates round-trip and update `CTRL1`; invalid/UP `SET` rejected; negative controls fail as expected.
  - **Physical FRDM-MCXW72**: Bitrate `GET`/`SET` + `ifup`/`ifdown` across all 4 qualified rates (`125/250/500/1000 kbit/s`), `CTRL1` register readback (`PRESDIV = 23/11/5/2`) at every rate, restore `500 kbit/s`, zero BusFaults/resets.
  - **Upstream blocking-receive caveat (`m-01`)**: Upstream NuttX `nuttx/net/can/can_recvmsg.c` subscribes only to `CAN_NEWDATA | CAN_POLL` and does not subscribe to `NETDEV_DOWN`. Consequently, a forced-DOWN carrier-loss transition reliably wakes `poll()`/`select()` waiters with `POLLHUP | POLLERR`, whereas an indefinite blocking `recv()`/`read()` requires `SO_RCVTIMEO` or `poll()`/`select()` (zero upstream edits invariant preserved).

### Milestone 2 — `4B.1`: `TPM0` 3-Channel RGB PWM Driver (`/dev/pwm0`) (Mandatory)

- **Scope**:
  - `vendor/nxp/chips/mcxw72/mcxw72_tpm.{c,h}`, `hardware/mcxw72_tpm.h`, `hardware/mcxw72_memorymap.h`, `Kconfig`, `CMakeLists.txt`
  - Board PWM registration (`PTA21` = `TPM0_CH0` Red, `PTA20` = `TPM0_CH1` Blue, `PTA19` = `TPM0_CH2` Green — active-low; exclusive ownership vs `/dev/userleds` while keeping D14 independent)
  - `renode/peripherals/NXP_TPM.cs`, `renode/mcxw727c.repl`, `renode/verify_openvela_phase4.py`
- **DoD**:
  - **Renode**: Verify prescaler, `MOD`, `CnV` active-low conversion across 0%/25%/50%/75%/100%, independent RGB channel updates, stop/restart -> deterministic OFF, invalid channel/frequency rejection, and GPIO/PWM ownership isolation.
  - **Boot vs PWM D13 ownership contract (M-02 resolution)**: To preserve the Phase 3 baseline (`frdm-mcxw72:full` green boot indicator), `mcxw72_bringup.c` leaves D13 Green illuminated at boot/reboot while `/dev/pwm0` is unopened (`mcxw72_tpm0_owns_d13() == false`). Opening `/dev/pwm0` atomically claims D13 under IRQ lock and drives `PTA19/20/21` deterministically OFF (HIGH), `PWMIOC_STOP` and `close()` guarantee deterministic D13 OFF, and D14 User Blue (`PTC1`) remains independently controllable at all times.
  - **Physical FRDM-MCXW72**: Register/pinmux readback (`TPM0` `SC`/`MOD`/`CnSC`/`CnV` at 1 kHz 25/50/75% and post-stop `SC=0`/`CnV=0`), `pwmctl test`, `pwmctl race` concurrent D13/D14 stress test, and `pwmctl ramp` execution (optical/human visual inspection and oscilloscope waveform capture are optional bench additions and explicitly distinguished from automated register/VCOM verification).

### Milestone 3 — `4A.2`: `FlexCAN0` CAN-FD with BRS (Mandatory, Electrically Provisional)

- **Scope**:
  - Message-buffer RAM layout redesign for 64-byte payloads (`MB` count/stride/offsets/masks derived from MCXW727C RM), `CONFIG_NET_CAN_CANFD`, dual nominal (500 kbit/s) + data (2 Mbit/s) timing (`CBT`/`FDCBT`/`FDCTRL`/TDC), FD-RTR rejection, Classic+FD coexistence.
  - Extended `MCXW72_FlexCAN.cs` and `CANEchoPeer.cs` for FD/BRS framing + `verify_openvela_phase4.py`.
- **DoD**:
  - **Renode**: Bidirectional Std & Ext FD across all legal DLC lengths (`0..8, 12, 16, 20, 24, 32, 48, 64` B), BRS on/off, Classic+FD coexistence, saturation/rollback/recovery under FD load, negative controls.
  - **Physical FRDM-MCXW72**: FD init + register readback + internal hardware loopback 64-byte verification, Classic/FD transitions, zero faults/IOB leaks. *(External-bus CAN-FD electrical qualification on `J21` explicitly deferred until a second FD node is attached.)*

### Milestone 4 — `4B.2`: `WDOG0` NuttX Watchdog Lower-Half (`/dev/watchdog0`) (Recommended)

- **Scope**:
  - `vendor/nxp/chips/mcxw72/mcxw72_wdog.{c,h}` sharing WDOG32 helpers with `mcxw72_clock.c`, board registration at `/dev/watchdog0` (stopped at boot; `WDOG1` untouched), Renode watchdog model + expiry test.
- **DoD**:
  - **Renode**: No reset before start; keepalive sustains >= 5 timeout windows; stop prevents expiry; withheld keepalive triggers exactly one clean reset back to NSH.
  - **Physical FRDM-MCXW72**: Start with conservative timeout, periodic keepalive, clean stop + 2x timeout observation without reset.

---

## Deferred to Phase 5 (`4C`)

- `MU0`/NBU messaging & BLE version discovery (zero NBU access in Phase 4).
- Low-power `WFI`/sleep idle (requires current measurement and wake-source qualification).
- `LPIT0`, `TRNG`, `RTC`.
