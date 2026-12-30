#!/usr/bin/env python3
"""Deterministic Renode end-to-end verification for FRDM-MCXW72 openvela Phase 2."""

import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RESC = ROOT / "renode" / "frdm_mcxw72.resc"
ELF = ROOT / "out" / "frdm_mcxw72_sensor" / "nuttx"
RENODE = os.environ.get("RENODE_BIN", "/Users/pzmpdm/.local/bin/renode")

MONITOR_SCRIPT = f"""
$elf=@{ELF}
include @{RESC}
emulation RunFor "0.8"

echo "=== CHECK GREEN LED ==="
sysbus.gpioa.led_green State

# 1. Check /dev and /dev/uorb device nodes
sysbus.mculink_vcom Inject "ls /dev"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "ls /dev/uorb"
emulation RunFor "0.2"

# 2. Verify safe default: blank flash is NOT auto-formatted on boot
sysbus.mculink_vcom Inject "mount"
emulation RunFor "0.2"

# 3. Explicitly format LittleFS on /dev/mtd0, write, unmount, remount WITHOUT forceformat, and read back
sysbus.mculink_vcom Inject "mount -t littlefs -o forceformat /dev/mtd0 /data"
emulation RunFor "0.5"
sysbus.mculink_vcom Inject "echo openvela_phase2_ok > /data/hello.txt"
emulation RunFor "0.4"
sysbus.mculink_vcom Inject "umount /data"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "mount -t littlefs /dev/mtd0 /data"
emulation RunFor "0.3"
sysbus.mculink_vcom Inject "mount"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "cat /data/hello.txt"
emulation RunFor "0.2"

# 4. Verify LPI2C1 bus scan finds FXLS8964AF @ 0x19
sysbus.mculink_vcom Inject "i2c dev -b 1 0x18 0x1a"
emulation RunFor "0.2"

# 5. Inject known acceleration into FXLS8964AF and read via openvela uORB listener
sysbus.lpi2c1.fxls8964af SetAccelerationRaw 250 -125 980
sysbus.mculink_vcom Inject "uorb_listener -n 1 sensor_accel0"
emulation RunFor "0.3"

# 6. Read ALS-PT19 ambient light via LPADC0 + openvela uORB listener
sysbus.mculink_vcom Inject "uorb_listener -n 1 sensor_light0"
emulation RunFor "0.3"

# 7. Check free heap after full Phase 2 stack
sysbus.mculink_vcom Inject "free"
emulation RunFor "0.2"

quit
"""


def main() -> int:
    if not ELF.exists():
        print(f"ERROR: ELF not found at {ELF}. Run ./scripts/build_mcxw72.sh sensor build first.")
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
    text = "\n".join(vcom)

    print("=== RENODE VCOM OUTPUT ===")
    for line in vcom:
        print(" ", line)

    if not vcom:
        print("ERROR: No VCOM serial output captured from Renode!")
        return 1

    led_m = re.search(r"=== CHECK GREEN LED ===\s*\n.*?\b(True|False)\b", out, re.S)
    green_on = bool(led_m and led_m.group(1) == "True")

    # Verify blank flash was not auto-formatted before explicit mount
    before_fmt = text.split("mount -t littlefs -o forceformat")[0]
    safe_no_autoformat = ("openvela>" in before_fmt) and ("/data type littlefs" not in before_fmt)

    # Verify no mount/umount failure occurred during explicit format & remount
    no_mount_err = ("mount failed" not in text) and ("umount failed" not in text)

    # Verify exact standalone line output (not matching the echo command line)
    cat_readback_ok = any(line.strip() == "openvela_phase2_ok" for line in vcom)
    i2c_found_0x19 = bool(re.search(r"10:\s+--\s+19\s+--", text))

    checks = [
        ("NSH prompt (openvela>)", "openvela>" in text),
        ("D13 Green LED ON on bringup", green_on),
        ("/dev/userleds registered", "userleds" in text),
        ("/dev/buttons registered", "buttons" in text),
        ("/dev/mtd0 registered", "mtd0" in text),
        ("/dev/i2c1 registered", "i2c1" in text),
        ("/dev/uorb/sensor_accel0 registered", "sensor_accel0" in text),
        ("/dev/uorb/sensor_light0 registered", "sensor_light0" in text),
        ("Safe default: blank flash NOT auto-formatted on boot", safe_no_autoformat),
        ("LittleFS mount/umount/remount error-free", no_mount_err and ("/data type littlefs" in text)),
        ("LittleFS persistence verified (standalone readback line)", cat_readback_ok),
        ("I2C scan detects FXLS8964AF @ 0x19 (strict row match)", i2c_found_0x19),
        ("uORB sensor_accel0 reads injected accel (~2.39,-1.20,9.39 m/s^2)",
         bool(re.search(r"x:\s*2\.3\d.*y:\s*-1\.1\d.*z:\s*9\.3\d", text))),
        ("uORB sensor_light0 reads LPADC0 light (~500 lux)",
         bool(re.search(r"light:\s*500\.", text))),
    ]

    print("\n=== PHASE 2 VERIFICATION SUMMARY ===")
    failed = 0
    for name, ok in checks:
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}")
        if not ok:
            failed += 1

    if failed:
        return 1

    print("\nALL PHASE 2 CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
