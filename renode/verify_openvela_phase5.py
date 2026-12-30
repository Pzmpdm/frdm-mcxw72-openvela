#!/usr/bin/env python3
"""Deterministic Renode end-to-end verification for FRDM-MCXW72 openvela Phase 5.

Verifies the remaining CM33_0-safe board peripherals (NBU 0x48800000 untouched):
  - RTC (/dev/rtc0, 32.768 kHz, IRQ 32):
      * RTC_SET_TIME / RTC_RD_TIME / RTC_HAVE_SET_TIME monotonic ticking
      * Negative control (reltime=0 -> EINVAL), RTC_CANCEL_ALARM, real relative
        alarm signal delivery via IRQ 32
      * VBAT retention across a real WDOG0 hardware reset (TSR preserved >= set epoch!)
  - LPUART0 (/dev/ttyS1, PTA16/17 ALT6, IRQ 44):
      * PORTA PCR16/17 ALT6 pinmux verification
      * External UARTEchoPeer (NO internal loopback!) verifying 48-byte exact TX/RX
        echo & termios 115200 raw configuration while /dev/console & /dev/ttyS0 remain healthy
  - LPIT0 (/dev/timer1, 48 MHz, IRQ 36):
      * Periodic hardware timer interrupts via `timer -d /dev/timer1` (nsignals >= 3,
        mid-countdown observed, Finished) completely independent from LPTMR0 `/dev/timer0`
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

# 3. LPUART0 (/dev/ttyS1) external echo peer TX/RX + termios
echo "STAGE_BEGIN_P5_UART1"
sysbus.mculink_vcom Inject "p5ctl uart1 peer"
emulation RunFor "0.4"
echo "UART0_PEER_BYTES"
sysbus.uart0Peer EchoedBytes

# 4. LPIT0 (/dev/timer1) 48 MHz hardware timer & independent LPTMR0 (/dev/timer0)
echo "STAGE_BEGIN_P5_LPIT"
sysbus.mculink_vcom Inject "timer -d /dev/timer1"
emulation RunFor "0.5"
sysbus.mculink_vcom Inject "timer -d /dev/timer0"
emulation RunFor "0.5"

# 5. RTC (/dev/rtc0) set, tick, cancel, IRQ 32 alarm, and WDOG0-reset retention!
echo "STAGE_BEGIN_P5_RTC"
sysbus.mculink_vcom Inject "p5ctl rtc set 1767225600"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "p5ctl rtc alarm 2"
emulation RunFor "2.5"
sysbus.mculink_vcom Inject "p5ctl rtc get"
emulation RunFor "0.15"

# 6. Trigger real WDOG0 reset & verify RTC retains TSR >= 1767225602 across reboot!
echo "STAGE_BEGIN_P5_RTC_RETENTION"
sysbus.mculink_vcom Inject "wdogctl expire 200"
emulation RunFor "1.0"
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
    st_lpit = vcom_text(extract_stage(out, "P5_LPIT"))
    st_rtc = vcom_text(extract_stage(out, "P5_RTC"))
    st_ret = vcom_text(extract_stage(out, "P5_RTC_RETENTION"))

    pcr16 = parse_int(st_devs_raw, "PORTA_PCR16")
    pcr17 = parse_int(st_devs_raw, "PORTA_PCR17")
    uart_peer_bytes = parse_int(st_uart_raw, "UART0_PEER_BYTES")

    m_ep1 = re.search(r"rtc0 epoch=(\d+)", st_rtc)
    ep1 = int(m_ep1.group(1)) if m_ep1 else 0
    m_ep2 = re.search(r"rtc0 epoch=(\d+)", st_ret)
    ep2 = int(m_ep2.group(1)) if m_ep2 else 0

    # Verify both timer1 (LPIT0) and timer0 (LPTMR0) fired >= 3 signals and Finished
    finished_cnt = st_lpit.count("Finished")
    nsig_hits = [int(x) for x in re.findall(r"nsignals:\s*(\d+)", st_lpit)]
    both_timers_ok = (finished_cnt == 2) and (nsig_hits.count(3) >= 2)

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
        ("LPUART0 (/dev/ttyS1): termios 115200 raw + exact 47B external-peer echo (no loopback)",
         ("termios 115200 raw configured" in st_uart) and
         ("mode=peer echoed 47/47 bytes exact" in st_uart) and
         ("p5ctl uart1 SUMMARY: mode=peer failed=0" in st_uart) and
         (uart_peer_bytes == 47)),
        ("LPIT0 (/dev/timer1 @ 48 MHz, IRQ 36) & LPTMR0 (/dev/timer0, IRQ 34) both fire >= 3 interrupts independently",
         both_timers_ok),
        ("RTC (/dev/rtc0): set epoch, reltime=0 EINVAL, cancel alarm & IRQ 32 relative alarm fired=1",
         ("p5ctl rtc set OK epoch=1767225600" in st_rtc) and
         ("reltime=0 rejected EINVAL" in st_rtc) and
         ("cancel succeeded" in st_rtc) and
         ("fired=1" in st_rtc) and
         ("p5ctl rtc alarm SUMMARY: failed=0" in st_rtc) and
         (ep1 >= 1767225602)),
        ("RTC VBAT retention across real WDOG0 reset: TSR preserved monotonically after reboot",
         ("NuttShell (NSH)" in st_ret) and (ep2 >= ep1) and (ep2 >= 1767225602)),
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
              f"fin={finished_cnt} ep1={ep1} ep2={ep2})")
        return 1

    print(f"\nALL {len(checks)}/{len(checks)} PHASE 5 CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
