#!/usr/bin/env python3
"""Deterministic end-to-end Renode verification for NXP FRDM-MCXW72."""

import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RESC = ROOT / "renode" / "frdm_mcxw72.resc"
RENODE = os.environ.get("RENODE_BIN", "/Users/pzmpdm/.local/bin/renode")

MONITOR_SCRIPT = f"""
include @{RESC}

# 1. Boot & initial self-test (50 ms virtual time)
emulation RunFor "0.05"
echo "=== CHECK BOOT LEDS ==="
sysbus.gpioa.led_red State
sysbus.gpioa.led_green State
sysbus.gpioa.led_blue State
sysbus.gpioc.led_user_blue State

# 2. Inject PING -> verify LPTMR0 ticks & UART RX IRQ
sysbus.mculink_vcom Inject "PING"
emulation RunFor "0.05"

# 3. Inject custom acceleration into U10 FXLS8964AF and read back over LPI2C1
sysbus.lpi2c1.fxls8964af SetAccelerationRaw 250 -125 980
sysbus.mculink_vcom Inject "ACCEL"
emulation RunFor "0.05"

# 4. Query U12 MX25R6435F SPI Flash over LPSPI1
sysbus.mculink_vcom Inject "FLASH"
emulation RunFor "0.05"

# 5. Turn on all LEDs (D13 R/G/B + D14 User Blue) and verify states
sysbus.mculink_vcom Inject "LED RGB"
emulation RunFor "0.05"
echo "=== CHECK ALL LEDS ON ==="
sysbus.gpioa.led_red State
sysbus.gpioa.led_green State
sysbus.gpioa.led_blue State
sysbus.gpioc.led_user_blue State

# 6. Press SW2 (PTC6 active-low) and verify firmware reads PRESSED
sysbus.gpioc.sw2 Press
emulation RunFor "0.005"
sysbus.mculink_vcom Inject "BTN"
emulation RunFor "0.05"

# 7. Release SW2 and verify firmware reads RELEASED
sysbus.gpioc.sw2 Release
emulation RunFor "0.005"
sysbus.mculink_vcom Inject "BTN"
emulation RunFor "0.05"

quit
"""


def main() -> int:
    proc = subprocess.run(
        [RENODE, "--disable-gui", "--plain", "--console"],
        input=MONITOR_SCRIPT,
        text=True,
        capture_output=True,
        timeout=60,
    )
    output = proc.stdout + "\n" + proc.stderr

    # Extract VCOM> lines logged by HostPeer
    vcom_lines = re.findall(r"VCOM>\s*(.+)", output)
    print("=== VCOM OUTPUT ===")
    for line in vcom_lines:
        print(" ", line)

    checks = [
        ("Boot banner", any("FRDM-MCXW72 RENODE SELFTEST BOOT OK" in l for l in vcom_lines)),
        ("FXLS8964AF boot WHO_AM_I=0x84 & default +1g", any("FXLS8964AF WHO_AM_I=0x84 RAW=(0,0,1024)" in l for l in vcom_lines)),
        ("MX25R6435F JEDEC ID C2 28 17", any("MX25R6435F JEDEC_ID=C2 28 17" in l for l in vcom_lines)),
        ("PING/PONG + LPTMR0 ticks > 0", any(re.search(r"PONG TICKS=[1-9]\d*", l) for l in vcom_lines)),
        ("FXLS8964AF injected RAW=(250,-125,980)", any("FXLS8964AF WHO_AM_I=0x84 RAW=(250,-125,980)" in l for l in vcom_lines)),
        ("LED RGB command ACK", any("LED RGB=ON USER_BLUE=ON" in l for l in vcom_lines)),
        ("SW2 pressed detected on PTC6", any("BTN SW2=PRESSED SW3=RELEASED SW4=RELEASED" in l for l in vcom_lines)),
        ("SW2 released detected on PTC6", any("BTN SW2=RELEASED SW3=RELEASED SW4=RELEASED" in l for l in vcom_lines)),
    ]

    # Verify LED state printouts after CHECK ALL LEDS ON
    m_all_on = re.search(r"=== CHECK ALL LEDS ON ===(.*)", output, re.S)
    all_on_trues = len(re.findall(r"\bTrue\b", m_all_on.group(1))) if m_all_on else 0
    checks.append(("All 4 LEDs (D13 R/G/B + D14 Blue) ON", all_on_trues >= 4))

    print("\n=== VERIFICATION SUMMARY ===")
    failed = 0
    for name, ok in checks:
        mark = "PASS" if ok else "FAIL"
        print(f"  [{mark}] {name}")
        if not ok:
            failed += 1

    if failed:
        print("\n--- RAW RENODE OUTPUT (last 120 lines) ---")
        print("\n".join(output.splitlines()[-120:]))
        return 1

    print("\nALL CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
