#!/usr/bin/env python3
"""Renode automated verification for FRDM-MCXW72 openvela Phase 1 (NSH)."""

import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RESC = ROOT / "renode" / "frdm_mcxw72.resc"
ELF = ROOT / "out" / "frdm_mcxw72_nsh" / "nuttx"
RENODE = os.environ.get("RENODE_BIN", "/Users/pzmpdm/.local/bin/renode")

MONITOR_SCRIPT = f"""
$elf=@{ELF}
include @{RESC}
emulation RunFor "0.3"
sysbus.mculink_vcom Inject "uname -a"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "free"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "ps"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "hello"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "ls /dev"
emulation RunFor "0.2"
quit
"""


def main() -> int:
    if not ELF.exists():
        print(f"ERROR: ELF not found at {ELF}. Run ./scripts/build_mcxw72.sh nsh build first.")
        return 1

    proc = subprocess.run(
        [RENODE, "--disable-gui", "--plain", "--console"],
        input=MONITOR_SCRIPT,
        text=True,
        capture_output=True,
        timeout=60,
    )
    out = proc.stdout + "\n" + proc.stderr
    vcom = re.findall(r"VCOM>\s*(.*)", out)
    text = "\n".join(vcom)

    checks = [
        ("NSH Banner", "NuttShell (NSH)" in text),
        ("openvela prompt", "openvela>" in text),
        ("uname frdm-mcxw72", "frdm-mcxw72" in text),
        ("free heap > 200KB", bool(re.search(r"22\d{4}\s+\d+\s+21\d{4}", text))),
        ("ps shows nsh_main", "nsh_main" in text),
        ("hello builtin app", "Hello, World!!" in text),
        ("/dev/ttyS0 registered", "ttyS0" in text),
    ]

    failed = 0
    for name, ok in checks:
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}")
        if not ok:
            failed += 1

    if failed:
        print(text)
        return 1
    print("Phase 1 Renode verification PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
