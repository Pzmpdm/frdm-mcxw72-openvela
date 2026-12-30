#!/usr/bin/env python3
"""Deterministic Renode end-to-end verification for FRDM-MCXW72 openvela Phase 5.

Verifies all remaining CM33_0-safe board peripherals (NBU 0x48800000 untouched):
  - RTC (/dev/rtc0, 32.768 kHz, IRQ 32):
      * Cold-boot set=0 (SR.TIF==1), 32.768 kHz live sub-second TPR progression
      * RTC_SET_TIME / RTC_RD_TIME / RTC_HAVE_SET_TIME monotonic ticking
      * Negative control (reltime=0 -> EINVAL), RTC_CANCEL_ALARM, real relative
        alarm delivery via IRQ 32
      * M-03 boundary-crossing regression test (TSR advances to TAR during TAR
        write -> driver detects missed edge & delivers callback immediately, wait_ms=0)
      * R2-M03 post-TAR unstable-TSR fault-injection regression (driver returns
        ETIMEDOUT=110 and disarms IER.TAIE=0 & TAR=0)
      * Low-epoch (epoch=500) hardware-native VBAT validity (`SR.TIF==0 &&
        SR.TOF==0 && SR.TCE==1`, set=1) retention across an attributed WDOG0
        hardware reset (`sysbus.wdog0 ResetCount 0 -> 1`)
  - LPUART0 (/dev/ttyS1, PTA16/17 ALT6, IRQ 44):
      * PORTA PCR16/17 ALT6 pinmux verification
      * M-02/R2-M02/M-04 termios negative controls (unachievable 2.6 Mbps and
        exact 2.5% counterexample 2,601,623 bps, plus PARENB and CS7 rejected
        EINVAL with hardware BAUD register unchanged)
      * Genuine hardware baud reconfiguration 115200 -> 921600 (0x19000004,
        OSR=25/26x, SBR=4, +0.16%) -> 115200 (0x10000031, OSR=16/17x, SBR=49,
        +0.04%) verified via full cfmakeraw() flag readback and Renode sysbus
        LPUART0 BAUD register readback
      * External UARTEchoPeer (NO internal loopback!) verifying 47-byte exact
        TX/RX echo while /dev/console & /dev/ttyS0 remain healthy
  - LPIT0 (/dev/timer1, 48 MHz, IRQ 36) & LPTMR0 (/dev/timer0, 32.768 kHz, IRQ 34):
      * Separated stages discarding pre-start stale lines, requiring active-state
        (flags=00000003) mid-countdown & complete 0 -> 1 -> 2 -> 3 progression on EACH
      * Simultaneous concurrent coexistence via `p5ctl timers` (both running at
        once with distinct signals SIGUSR1/SIGUSR2 + mid-countdown + post-stop check)
  - CRC0 (0x40023000 hardware CRC accelerator):
      * IEEE 802.3 CRC-32 ("123456789" -> 0xCBF43926), CRC-16/CCITT-FALSE (0x29B1),
        CRC-16/MODBUS (0x4B37), 256-byte binary cross-check across all 3 modes,
        empty payload, and invalid mode rejection (-EINVAL)
"""

import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RESC = ROOT / "renode" / "frdm_mcxw72.resc"
UART_PEER_CS = ROOT / "renode" / "peripherals" / "UARTEchoPeer.cs"
ELF = ROOT / "out" / "frdm_mcxw72_full" / "nuttx"
RENODE = os.environ.get("RENODE_BIN", "/Users/pzmpdm/.local/bin/renode")

MONITOR_SCRIPT = f"""
$elf=@{ELF}
include @{RESC}
include @{UART_PEER_CS}

# Attach external virtual UART echo peer to lpuart0 (no internal loopback!)
machine LoadPlatformDescriptionFromString "uart0Peer: UART.UARTEchoPeer @ sysbus <0x60000020, +4> {{ uart: lpuart0 }}"

emulation RunFor "0.8"

# 1. Check Phase 5 /dev nodes & PORTA ALT6 pinmux for LPUART0
echo "STAGE_BEGIN_P5_DEVS"
sysbus.mculink_vcom Inject "ls /dev"
emulation RunFor "0.15"
echo "PORTA_PCR16"
sysbus.porta ReadDoubleWord 0xC0
echo "PORTA_PCR17"
sysbus.porta ReadDoubleWord 0xC4

# 2. CRC0 hardware known-answer tests + 256B binary cross-check + negative control
echo "STAGE_BEGIN_P5_CRC"
sysbus.mculink_vcom Inject "p5ctl crc test"
emulation RunFor "0.2"

# 3. LPUART0 (/dev/ttyS1): negative controls, genuine 921600<->115200 HW BAUD
#    reconfig, raw-mode readback & 47B external-peer echo (no loopback!)
echo "STAGE_BEGIN_P5_UART1"
sysbus.mculink_vcom Inject "p5ctl uart1 peer"
emulation RunFor "0.4"
echo "UART0_PEER_BYTES"
sysbus.uart0Peer EchoedBytes
echo "UART0_HW_BAUD"
sysbus.lpuart0 ReadDoubleWord 0x10

# 4. Separated LPIT0 (/dev/timer1) stage
echo "STAGE_BEGIN_P5_LPIT1"
sysbus.mculink_vcom Inject "timer -d /dev/timer1"
emulation RunFor "0.5"

# 5. Separated LPTMR0 (/dev/timer0) stage
echo "STAGE_BEGIN_P5_LPTMR0"
sysbus.mculink_vcom Inject "timer -d /dev/timer0"
emulation RunFor "0.5"

# 6. Simultaneous concurrent timer0 + timer1 coexistence (M-05)
echo "STAGE_BEGIN_P5_TIMERS_COEX"
sysbus.mculink_vcom Inject "p5ctl timers"
emulation RunFor "0.7"

# 7. RTC (/dev/rtc0): cold set=0 check, set, 32.768 kHz TPR progression, cancel, IRQ 32 alarm
echo "STAGE_BEGIN_P5_RTC"
sysbus.mculink_vcom Inject "p5ctl rtc get"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "p5ctl rtc set 1767225600"
emulation RunFor "0.15"
echo "RTC_TPR_BEFORE"
sysbus.rtc0 ReadDoubleWord 0x04
emulation RunFor "0.25"
echo "RTC_TPR_AFTER"
sysbus.rtc0 ReadDoubleWord 0x04
sysbus.mculink_vcom Inject "p5ctl rtc alarm 2"
emulation RunFor "2.5"
sysbus.mculink_vcom Inject "p5ctl rtc get"
emulation RunFor "0.15"

# 8. M-03 boundary-crossing alarm regression: simulate TSR reaching TAR as TAR
#    latches (TAF=0) and verify driver delivers alarm immediately (wait_ms=0)!
echo "STAGE_BEGIN_P5_RTC_BOUNDARY"
sysbus.rtc0 ForceBoundaryAdvanceOnNextTar true
sysbus.mculink_vcom Inject "p5ctl rtc alarm_only 1"
emulation RunFor "0.2"

# 8b. R2-M03 post-TAR unstable-TSR fault injection: verify driver returns
#     ETIMEDOUT (errno=110) and disarms IER.TAIE=0 & TAR=0 cleanly!
echo "STAGE_BEGIN_P5_RTC_UNSTABLE"
sysbus.rtc0 ForceUnstableTsrAfterNextTar true
sysbus.mculink_vcom Inject "p5ctl rtc alarm_only 1"
emulation RunFor "0.2"
echo "RTC_IER_AFTER_TIMEOUT"
sysbus.rtc0 ReadDoubleWord 0x1C
echo "RTC_TAR_AFTER_TIMEOUT"
sysbus.rtc0 ReadDoubleWord 0x08

# 9. Low-epoch (500) VBAT hardware validity (set=1) retention across REAL WDOG0 reset (m-04, m-06)
echo "STAGE_BEGIN_P5_RTC_RETENTION"
echo "WDOG_RESETS_BEFORE"
sysbus.wdog0 ResetCount
sysbus.mculink_vcom Inject "p5ctl rtc set 500"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "wdogctl expire 200"
emulation RunFor "1.2"
echo "WDOG_RESETS_AFTER"
sysbus.wdog0 ResetCount
sysbus.mculink_vcom Inject "p5ctl rtc get"
emulation RunFor "0.15"

quit
"""


def extract_stage(raw: str, stage: str) -> str:
    m = re.search(rf"(?m)^STAGE_BEGIN_{stage}\s*$", raw)
    if not m:
        return ""
    rest = raw[m.end():]
    nxt = re.search(r"(?m)^STAGE_BEGIN_[A-Z0-9_]+\s*$", rest)
    return rest if not nxt else rest[:nxt.start()]


def vcom_text(chunk: str) -> str:
    return "\n".join(re.findall(r"VCOM>\s*(.*)", chunk))


def parse_int(chunk: str, marker: str) -> int:
    m = re.search(rf"(?m)^{marker}\s*$.*?^\s*(0x[0-9a-fA-F]+|\d+)\s*$", chunk, re.M | re.S)
    return int(m.group(1), 0) if m else -1


def check_single_timer_stage(stage_text: str) -> bool:
    """Validate an individual `timer -d /dev/timerX` run AFTER `Start the timer`."""
    m = re.search(r"Start the timer(.*?)Stop the timer", stage_text, re.S)
    if not m or "Finished" not in stage_text:
        return False
    active_block = m.group(1)
    rows = re.findall(
        r"flags:\s*([0-9a-fA-F]+)\s+timeout:\s*(\d+)\s+timeleft:\s*(\d+)\s+nsignals:\s*(\d+)",
        active_block,
    )
    if not rows:
        return False
    sigs = [int(r[3]) for r in rows]
    all_active = all(int(r[0], 16) == 3 for r in rows)
    mid_seen = any(0 < int(r[2]) < int(r[1]) for r in rows)
    # Must show complete monotonic 0 -> 1 -> 2 -> 3 progression strictly inside active window (R2-m03)
    monotonic = all(sigs[i] <= sigs[i + 1] for i in range(len(sigs) - 1))
    full_seq = (sigs[0] == 0) and ({0, 1, 2, 3}.issubset(set(sigs)))
    return all_active and mid_seen and monotonic and full_seq


def main() -> int:
    if not ELF.exists():
        print(f"ERROR: ELF not found at {ELF}. Run ./scripts/build_mcxw72.sh full build first.")
        return 1

    proc = subprocess.run(
        [RENODE, "--disable-gui", "--plain", "--console"],
        input=MONITOR_SCRIPT,
        text=True,
        capture_output=True,
        timeout=180,
    )
    out = proc.stdout + "\n" + proc.stderr
    vcom_all = re.findall(r"VCOM>\s*(.*)", out)

    print("=== RENODE PHASE 5 VCOM OUTPUT ===")
    for line in vcom_all:
        print(" ", line)

    if proc.returncode != 0:
        print(f"ERROR: Renode exited with rc={proc.returncode}")
        return 1

    st_devs_raw = extract_stage(out, "P5_DEVS")
    st_devs = vcom_text(st_devs_raw)
    st_crc = vcom_text(extract_stage(out, "P5_CRC"))
    st_uart_raw = extract_stage(out, "P5_UART1")
    st_uart = vcom_text(st_uart_raw)
    st_lpit1 = vcom_text(extract_stage(out, "P5_LPIT1"))
    st_lptmr0 = vcom_text(extract_stage(out, "P5_LPTMR0"))
    st_coex = vcom_text(extract_stage(out, "P5_TIMERS_COEX"))
    st_rtc_raw = extract_stage(out, "P5_RTC")
    st_rtc = vcom_text(st_rtc_raw)
    st_bnd = vcom_text(extract_stage(out, "P5_RTC_BOUNDARY"))
    st_unst_raw = extract_stage(out, "P5_RTC_UNSTABLE")
    st_unst = vcom_text(st_unst_raw)
    st_ret_raw = extract_stage(out, "P5_RTC_RETENTION")
    st_ret = vcom_text(st_ret_raw)

    pcr16 = parse_int(st_devs_raw, "PORTA_PCR16")
    pcr17 = parse_int(st_devs_raw, "PORTA_PCR17")
    uart_peer_bytes = parse_int(st_uart_raw, "UART0_PEER_BYTES")
    uart_hw_baud = parse_int(st_uart_raw, "UART0_HW_BAUD")
    tpr_before = parse_int(st_rtc_raw, "RTC_TPR_BEFORE")
    tpr_after = parse_int(st_rtc_raw, "RTC_TPR_AFTER")
    ier_after_to = parse_int(st_unst_raw, "RTC_IER_AFTER_TIMEOUT")
    tar_after_to = parse_int(st_unst_raw, "RTC_TAR_AFTER_TIMEOUT")
    wdog_before = parse_int(st_ret_raw, "WDOG_RESETS_BEFORE")
    wdog_after = parse_int(st_ret_raw, "WDOG_RESETS_AFTER")

    m_ep1 = re.findall(r"rtc0 epoch=(\d+).*set=(\d+)", st_rtc)
    cold_set = int(m_ep1[0][1]) if len(m_ep1) >= 2 else -1
    ep1 = int(m_ep1[-1][0]) if m_ep1 else 0
    set1 = int(m_ep1[-1][1]) if m_ep1 else 0

    m_ep2 = re.search(r"rtc0 epoch=(\d+).*set=(\d+)", st_ret)
    ep2 = int(m_ep2.group(1)) if m_ep2 else 0
    set2 = int(m_ep2.group(2)) if m_ep2 else 0

    lpit1_ok = check_single_timer_stage(st_lpit1)
    lptmr0_ok = check_single_timer_stage(st_lptmr0)
    coex_ok = (
        ("p5ctl timers OK: simultaneous" in st_coex) and
        ("p5ctl timers SUMMARY: failed=0" in st_coex)
    )

    checks = [
        ("Renode exited cleanly (rc == 0)", proc.returncode == 0),
        ("Phase 5 /dev nodes registered (rtc0, timer1, ttyS1 alongside ttyS0 & timer0)",
         all(k in st_devs for k in ("rtc0", "timer0", "timer1", "ttyS0", "ttyS1"))),
        ("LPUART0 PTA16/PTA17 muxed to ALT6",
         (((pcr16 >> 8) & 0xF) == 6) and (((pcr17 >> 8) & 0xF) == 6)),
        ("CRC0 hardware engine: IEEE CRC-32 (0xCBF43926), CCITT-FALSE (0x29B1), MODBUS (0x4B37), 256B, empty & EINVAL",
         ("CRC32-IEEE KAT=0xcbf43926" in st_crc) and
         ("CRC16-CCITT KAT=0x29b1" in st_crc) and
         ("CRC16-MODBUS KAT=0x4b37" in st_crc) and
         ("empty CRC32=0x00000000" in st_crc) and
         ("invalid mode rejected EINVAL" in st_crc) and
         ("p5ctl crc SUMMARY: failed=0" in st_crc)),
        ("LPUART0 (/dev/ttyS1): negative controls (2.6M/2601623/PARENB/CS7 EINVAL), genuine 921600<->115200 HW BAUD (0x19000004->0x10000031) + 47B peer echo",
         ("baud=2600000 rejected EINVAL (hw unchanged)" in st_uart) and
         ("baud=2601623 rejected EINVAL (hw unchanged)" in st_uart) and
         ("PARENB rejected EINVAL (hw unchanged)" in st_uart) and
         ("CS7 rejected EINVAL (hw unchanged)" in st_uart) and
         ("termios 921600 raw reconfigured hw_baud=0x19000004" in st_uart) and
         ("termios 115200 raw configured hw_baud=0x10000031" in st_uart) and
         (uart_hw_baud == 0x10000031) and
         ("mode=peer echoed 47/47 bytes exact" in st_uart) and
         ("p5ctl uart1 SUMMARY: mode=peer failed=0" in st_uart) and
         (uart_peer_bytes == 47)),
        ("LPIT0 (/dev/timer1) & LPTMR0 (/dev/timer0): separated post-start active countdown (0->1->2->3) + simultaneous coexistence (`p5ctl timers`)",
         lpit1_ok and lptmr0_ok and coex_ok),
        ("RTC (/dev/rtc0): cold set=0, 32.768 kHz TPR progression, set, reltime=0 EINVAL, cancel & IRQ 32 alarm fired=1",
         (cold_set == 0) and
         (tpr_before >= 0 and tpr_after >= 0 and tpr_before != tpr_after) and
         ("p5ctl rtc set OK epoch=1767225600" in st_rtc) and
         ("reltime=0 rejected EINVAL" in st_rtc) and
         ("cancel succeeded" in st_rtc) and
         ("fired=1" in st_rtc) and
         ("p5ctl rtc alarm SUMMARY: failed=0" in st_rtc) and
         (ep1 >= 1767225602) and (set1 == 1)),
        ("RTC M-03 boundary-crossing regression: TSR reaching TAR during TAR write fires immediately (fired=1 wait_ms=0)",
         ("fired=1 wait_ms=0" in st_bnd) and ("p5ctl rtc alarm SUMMARY: failed=0" in st_bnd)),
        ("RTC R2-M03 post-TAR unstable-TSR fault injection: returns ETIMEDOUT(110) and disarms TAIE=0 & TAR=0",
         ("setrelative errno=110" in st_unst) and
         (ier_after_to >= 0 and (ier_after_to & (1 << 2)) == 0) and
         (tar_after_to == 0)),
        ("RTC low-epoch (500) VBAT hardware validity (set=1) retention across attributed WDOG0 reset (ResetCount 0 -> 1)",
         (wdog_before == 0) and (wdog_after == 1) and
         ("NuttShell (NSH)" in st_ret) and (500 <= ep2 <= 520) and (set2 == 1)),
    ]

    print("\n=== PHASE 5 VERIFICATION SUMMARY ===")
    failed = 0
    for name, ok in checks:
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}")
        if not ok:
            failed += 1

    if failed:
        print(f"\nFAILED: {failed}/{len(checks)} checks failed "
              f"(pcr16={pcr16:#x} pcr17={pcr17:#x} uart_bytes={uart_peer_bytes} "
              f"baud={uart_hw_baud:#x} lpit1={lpit1_ok} lptmr0={lptmr0_ok} coex={coex_ok} "
              f"tpr={tpr_before}->{tpr_after} ep1={ep1}/s={set1} ep2={ep2}/s={set2} "
              f"wdog={wdog_before}->{wdog_after})")
        return 1

    print(f"\nALL {len(checks)}/{len(checks)} PHASE 5 CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
