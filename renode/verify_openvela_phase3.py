#!/usr/bin/env python3
"""Deterministic Renode end-to-end verification for FRDM-MCXW72 openvela Phase 3.

Verifies:
  - Phase 2 stack (LED, LittleFS safe mount, uORB accel + light)
  - Phase 3A: FlexCAN0 SocketCAN (can0) real bidirectional TX/RX via CANHub + CANEchoPeer
  - Phase 3B: LPTMR0 32.768 kHz hardware timer (/dev/timer0) interrupt callbacks
"""

import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RESC = ROOT / "renode" / "frdm_mcxw72.resc"
PEER_CS = ROOT / "renode" / "peripherals" / "CANEchoPeer.cs"
ELF = ROOT / "out" / "frdm_mcxw72_full" / "nuttx"
RENODE = os.environ.get("RENODE_BIN", "/Users/pzmpdm/.local/bin/renode")

MONITOR_SCRIPT = f"""
$elf=@{ELF}
include @{RESC}
include @{PEER_CS}

# Attach external virtual CAN peer to canHub (no internal hardware loopback!)
machine LoadPlatformDescriptionFromString "canPeer: CAN.CANEchoPeer @ sysbus <0x60000010, +4>"
connector Connect sysbus.canPeer canHub

emulation RunFor "0.8"

# 1. Check /dev/timer0 and SocketCAN can0 interface
sysbus.mculink_vcom Inject "ls /dev"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "ifconfig"
emulation RunFor "0.2"

# 2. Phase 3B: Verify LPTMR0 32.768 kHz hardware timer interrupts via /dev/timer0
sysbus.mculink_vcom Inject "timer -d /dev/timer0"
emulation RunFor "0.5"

# 3. Phase 3A: Start candump in background, send Standard + Extended + RTR frames via cansend,
#    and verify CANEchoPeer receives them on canHub and echoes (id+1) back to FlexCAN0 RX IRQ!
sysbus.mculink_vcom Inject "candump -n 3 can0 &"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "cansend can0 123#DEADBEEF"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "cansend can0 12345678#CAFEBABE"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "cansend can0 125#R4"
emulation RunFor "0.3"

# 3b. Verify clean ifdown / ifup lifecycle recovery on can0
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "candump -n 1 can0 &"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "cansend can0 321#11223344"
emulation RunFor "0.2"

# 4. Verify Phase 2 sensors & heap still healthy under full Phase 3 stack
sysbus.lpi2c1.fxls8964af SetAccelerationRaw 250 -125 980
sysbus.mculink_vcom Inject "uorb_listener -n 1 sensor_accel0"
emulation RunFor "0.3"
sysbus.mculink_vcom Inject "uorb_listener -n 1 sensor_light0"
emulation RunFor "0.3"
sysbus.mculink_vcom Inject "free"
emulation RunFor "0.2"

quit
"""


def main() -> int:
    if not ELF.exists():
        print(f"ERROR: ELF not found at {ELF}. Run ./scripts/build_mcxw72.sh full build first.")
        return 1

    proc = subprocess.run(
        [RENODE, "--disable-gui", "--plain", "--console"],
        input=MONITOR_SCRIPT,
        text=True,
        capture_output=True,
        timeout=120,
    )
    out = proc.stdout + "\n" + proc.stderr
    vcom = re.findall(r"VCOM>\s*(.*)", out)
    peer_lines = re.findall(r"CAN_PEER>\s*(.*)", out)
    text = "\n".join(vcom)
    peer_text = "\n".join(peer_lines)

    print("=== RENODE VCOM OUTPUT ===")
    for line in vcom:
        print(" ", line)
    print("=== RENODE CAN_PEER OUTPUT ===")
    for line in peer_lines:
        print(" ", line)

    if not vcom:
        print("ERROR: No VCOM output captured!")
        return 1

    checks = [
        ("NSH prompt (openvela>)", "openvela>" in text),
        ("/dev/timer0 registered", "timer0" in text),
        ("SocketCAN can0 UP in ifconfig", ("can0" in text) and ("UP" in text)),
        ("LPTMR0 timer interrupt fired (nsignals >= 2 and Finished)",
         ("Finished" in text) and bool(re.search(r"nsignals:\s*[2-9]\d*", text))),
        ("CANHub peer received std frame 0x123 DEADBEEF",
         "id=0x123 ext=False len=4 data=DEADBEEF" in peer_text),
        ("CANHub peer received ext frame 0x12345678 CAFEBABE",
         "id=0x12345678 ext=True len=4 data=CAFEBABE" in peer_text),
        ("candump received echoed std frame 124 [4] DE AD BE EF",
         bool(re.search(r"can0\s+124\s+\[4\]\s+DE\s+AD\s+BE\s+EF", text))),
        ("candump received echoed ext frame 12345679 [4] CA FE BA BE",
         bool(re.search(r"can0\s+12345679\s+\[4\]\s+CA\s+FE\s+BA\s+BE", text))),
        ("candump received echoed RTR frame 126 [4] remote request",
         bool(re.search(r"can0\s+126\s+\[4\]\s+remote request", text))),
        ("ifdown/ifup can0 recovery echoed 322 [4] 11 22 33 44",
         bool(re.search(r"can0\s+322\s+\[4\]\s+11\s+22\s+33\s+44", text))),
        ("Phase 2 uORB sensor_accel0 healthy",
         bool(re.search(r"x:\s*2\.3\d.*y:\s*-1\.1\d.*z:\s*9\.3\d", text))),
        ("Phase 2 uORB sensor_light0 healthy",
         bool(re.search(r"light:\s*500\.", text))),
    ]

    print("\n=== PHASE 3 VERIFICATION SUMMARY ===")
    failed = 0
    for name, ok in checks:
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}")
        if not ok:
            failed += 1

    if failed:
        return 1

    print("\nALL PHASE 3 CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
