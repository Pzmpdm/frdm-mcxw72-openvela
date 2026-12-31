# MCXW727C / FRDM-MCXW72 Real-Silicon Bring-Up Errata & Debugging Playbook

Every item below was hit and root-caused on physical **NXP FRDM-MCXW72 (`MCXW727CMFTBT`)** silicon or during adversarial **Codex Astra** review of the openvela (Apache NuttX) BSP.

## 1. Boot, Watchdog & Clocks

| # | Trap / Symptom | Root Cause on Real Silicon | Verified Fix |
|---|---|---|---|
| 1 | ROM bootloader rejects firmware / stays in ISP | Default NuttX `arm_vectors.c` fills reserved vector slots `[8..10]` (`0x20..0x28`) and `[13]` (`0x34`) with `exception_common`, corrupting the NXP ROM boot image header. | Enable `CONFIG_ARCH_HAVE_CUSTOM_VECTORS` and provide `vendor/nxp/chips/mcxw72/mcxw72_vectors.c` with slots `[8..10, 13]` zeroed. |
| 2 | BusFault at `0x4001B004` during early boot | `WDOG1` is clock-gated off at reset; writing `WDOG1` before gating causes an immediate BusFault. | Disable **only `WDOG0`** at early startup. |
| 3 | Board resets every ~2 s after boot | `WDOG0` (WDOG32) requires the exact NXP `SystemInit` unlock-and-reconfigure sequence (handling both 32-bit `CMD32EN` and legacy 16-bit unlock modes) and verification that `CS.EN == 0`. | Unlock `WDOG0` (`0xD928C520` 32-bit or `0xC520`/`0xD928` 16-bit) -> wait `CS.ULK == 1` -> write `TOVAL = 0xFFFF` -> write `CS` with `EN=0 | UPDATE | CMD32EN` -> wait `CS.RCS == 1` -> verify `CS.EN == 0` (`mcxw72_clock.c`). |
| 4 | Clock init corrupts FIRC / `g_clock_ready` always `false` | Writing `SCG0_FIRCCSR` without preserving bits `[10:8]` (`0x700`) breaks FIRC config; setting a `.bss` bool before `mcxw72_start` clears `.bss` wipes it back to `false`. | Preserve `SCG0_FIRCCSR` `[10:8]`; query `SCG0_FIRCCSR` / `SCG0_CSR` directly in `mcxw72_clock_is_ready()`. |
| 5 | `LPUART1` / `LPSPI1` / `LPI2C1` / `CAN0` wrong baud/clock | MCXW727C FIRC defaults to **96 MHz** (`MRCC_SRC_FRO192M` actually routes 96 MHz FIRC). | Set MRCC dividers against 96 MHz: `LPUART1 /1 = 96 MHz`, `CAN0 /2 = 48 MHz`, `LPSPI1 /6 = 16 MHz`, `LPI2C1 /16 = 6 MHz` (`MCCR0` tuned for 6 MHz -> ~100 kHz). |

## 2. Peripherals (PORT, LPSPI, LPADC, CCM32K, FlexCAN)

| # | Trap / Symptom | Root Cause on Real Silicon | Verified Fix |
|---|---|---|---|
| 6 | LEDs, buttons, and SPI CS (`PTB0`) dead on silicon | On MCXW727C `PORT_PCR`, `MUX=0` is **Analog/Disabled**, NOT GPIO! | Always configure GPIO pins with `MCXW72_PORT_PCR_MUX(1u)` (`ALT1`); enable `ODE` (open-drain) on `LPI2C1` (`PTB4`/`PTB5`). |
| 7 | `MX25R6435F` (`/dev/mtd0`) hangs in `m25p_waitwritecomplete` reading `0xFF` forever | `LPSPI1` `CONT=1` continuous transfers leave a phantom RX word if not cleanly terminated. | Terminate continuous frame with `TCR` `CONT=0 | TXMSK | RXMSK` and flush RX FIFO via `CR.RRF` (`mcxw72_lpspi.c`). |
| 8 | `LPADC0` hangs waiting for calibration ready | `STAT.CAL_RDY` bit position differs from naive bit-0 assumptions (and requires confirming gain calibration completion on both channels). | Poll `GCC0.RDY && GCC1.RDY` (and `OFS` calibration completion) in `mcxw72_lpadc.c` rather than relying solely on `STAT.CAL_RDY`. |
| 9 | `LPTMR0` 32.768 kHz crystal fails or misdetects `FRO32K` | Overwriting `CCM32K_OSC32K_CTRL` wipes factory XTAL load/trim bits; checking only `STATUS & 0x05` accepts `0x07`. Real silicon `0x4001F00C == 0x00000005`. | `modifyreg32(CCM32K_OSC32K_CTRL, 0, 1)`, enable `CGC32K`, and poll `(CCM32K_STATUS & 0x07u) == 0x05u` (`mcxw72_lptmr.c`). |
| 10 | `FlexCAN0` BusFault at `0x4003B024` / `0x4003B02C` | MCXW727C FlexCAN0 implements **32 MBs** only (`IFLAG1`/`IMASK1`); `IFLAG2`/`IMASK2` are unimplemented and fault on access. | Access only `IFLAG1`/`IMASK1`. |
| 11 | `PSPLIM` hardware UsageFault during LittleFS mount / NSH | Cortex-M33 enforces hardware stack limit `PSPLIM`; default 2 KiB task stacks overflow under LittleFS + NSH. | Set `INIT_STACKSIZE`, `BOARD_INITTHREAD_STACKSIZE`, and `SYSTEM_NSH_STACKSIZE` to `4096` in `sensor`/`full`. |
| 12 | Cold-VBAT boot hangs silently with zero UART output (`IPSR = 0x30`, IRQ 32 storm) | After a cold VBAT power-on reset, MCXW727C resets `RTC_SR = 0x01 (TIF=1)` and `RTC_IER = 0x07 (TIIE|TOIE|TAIE)`. Enabling IRQ 32 while leaving `TIIE=1` triggers an immediate infinite `RTC_ALARM` interrupt storm. | Mask all three bits (`RTC_IER_TIIE | RTC_IER_TOIE | RTC_IER_TAIE`) in `mcxw72_rtc_ensure_hw_ready()` and defensively clear `TIIE|TOIE` in `mcxw72_rtc_alarm_isr()` (`mcxw72_rtc.c`). |
| 13 | Cold-POR Precise BusFault (`CFSR = 0x8200`, `BFAR` in `0x2000xxxx`) on `-O0` stack/heap byte store | MCXW727C STCM SRAM enforces hardware ECC; cold-POR words have invalid ECC syndromes until initialized by a 32-bit aligned write. Any sub-word store (`strb`/`strh`) or read triggers an ECC RMW BusFault. | 32-bit word-zero the idle stack in naked `start()` (`mcxw72_vectors.c`) and the entire remaining STCM SRAM `[IDLE_STACK_TOP, RAM_END)` with `volatile uint32_t *` in `__start()` (`mcxw72_start.c`). |

## 3. SocketCAN & FlexCAN0 Driver Contract Pitfalls

- **TX saturation & IOB starvation**: Under bursty multi-socket SocketCAN traffic (`candump` + concurrent `cansend`), draining RX bursts before TX completions can fill all IOBs in `conn->readahead` and cause `devif_send()` to fail with `-ENOMEM` (`Error 12`). **Fix**: Reap TX completions and call `flexcan_drain_tx()` *before* draining RX mailboxes; cap per-socket readahead (`CONFIG_NET_RECV_BUFSIZE=2048`, `CONFIG_NET_MAX_RECV_BUFSIZE=2048`) and size `CONFIG_IOB_NBUFFERS=40`.
- **RTR `TX -> RX_EMPTY` ownership**: FlexCAN switches a TX MB to `RX_EMPTY` after transmitting an RTR frame. Set exact 29-bit masks `RXIMR[8..15] = 0x1FFFFFFFu`, exclude non-`TX_INACTIVE` MBs from TX allocation, deliver remote Data responses from MB `8..15`, and reclaim unanswered RTR MBs after a bounded timeout (`500 ms`, `flexcan_reap_expired_rtr()`).
- **DOWN-stage TX escape**: Upstream NuttX `can_sendmsg()` does not check `IFF_UP` before blocking on `CAN_POLL`. Reject DOWN submissions **synchronously** inside `flexcan_txavail()` under `net_lock()` (and drain stale callbacks in `flexcan_ifup()` before setting `bifup = true`) via atomic `d_pktsize = 0` during `devif_poll()`.
- **`ifdown` freeze-timeout rollback**: Attempt `flexcan_enter_freeze()` before tearing down state. If freeze fails, attempt `flexcan_exit_freeze()`: if exit succeeds, restore operational UP; if exit also fails (stuck controller), call `flexcan_finalize_down()` **and** clear `dev->d_flags &= ~(IFF_UP | IFF_RUNNING)` before returning the error so direct `ifup` can soft-reset and recover.

## 4. J-Link & Verification Pitfalls

- **Stale Cortex-M33 FPB breakpoint (`0xE0002000..0xE0002024`)**: Previous GDB/CLion sessions can leave an enabled comparator in `FP_COMP0..7` that survives `SYSRESETREQ`. After reflashing a shifted binary, the CPU mysteriously halts inside an unrelated function (e.g., `i2cdrvr_ioctl`). Always clear `0xE0002000 = 0x2` and `0xE0002008..0xE0002024 = 0` via MCP `jlink_clear_fpb` or `jlink_safe_flash(..., clear_fpb=true)`.
- **True monotonic uptime on NSH**: `uptime` prints wall-clock `localtime()` first and only 1-minute resolution for `up H:MM`. Always read `cat /proc/uptime` for monotonic seconds with 0.01 s precision.
