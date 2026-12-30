#!/usr/bin/env python3
"""Deterministic Renode end-to-end verification for FRDM-MCXW72 openvela Phase 4.

Currently covers Milestone 4A.1 (FlexCAN0 Production Hardening):
  - Default bitrate SIOCGCANBITRATE (500 kbps, 75% SP) & CTRL1 PRESDIV=5 readback
  - SIOCSCANBITRATE while UP rejected with -EBUSY (errno=16), state unchanged
  - SIOCSCANBITRATE round-trip across 125 / 250 / 500 / 1000 kbps (incl. 87% SP)
    with hardware CTRL1 PRESDIV register readback (23 / 11 / 5 / 2)
  - Unsupported bitrate (333 kbps) and unsupported sample point (60%) rejected
    with -EINVAL (errno=22) without mutating prior timing
  - R5-01 forced-DOWN carrier notification:
      * Successful freeze-timeout rollback emits NO false POLLHUP/POLLERR
      * Double freeze-entry + exit-freeze failure wakes blocked poll() waiter
        immediately with POLLERR|POLLHUP (0x0018), forces DOWN, and permits
        direct ifup recovery (316 -> 317)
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

machine LoadPlatformDescriptionFromString "canPeer: CAN.CANEchoPeer @ sysbus <0x60000010, +4>"
connector Connect sysbus.canPeer canHub

emulation RunFor "0.8"

# 1. Default bitrate GET (500 kbps, 75%) and CTRL1 PRESDIV=5 while UP
echo "STAGE_BEGIN_DEFAULT_UP"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "canctl get"
emulation RunFor "0.15"
echo "CTRL1_500_START"
sysbus.can0 ReadDoubleWord 0x4
# Attempt SET while UP -> must fail with EBUSY (16) and keep 500 kbps
sysbus.mculink_vcom Inject "canctl set 250 75"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "canctl get"
emulation RunFor "0.15"

# 2. Qualified nominal bitrates (125, 250, 1000 @ 87%, restore 500 @ 75%) + invalid rejection
echo "STAGE_BEGIN_BITRATE_SWEEP"
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.15"
# Invalid bitrate (333 kbps) & invalid sample point (60%) must fail (-EINVAL=22) without mutating 500/75
sysbus.mculink_vcom Inject "canctl set 333 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "canctl set 500 60"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "canctl get"
emulation RunFor "0.12"

# 125 kbps -> PRESDIV=23 (0x17)
sysbus.mculink_vcom Inject "canctl set 125 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "canctl get"
emulation RunFor "0.12"
echo "CTRL1_125_START"
sysbus.can0 ReadDoubleWord 0x4
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.12"

# 250 kbps -> PRESDIV=11 (0x0B)
sysbus.mculink_vcom Inject "canctl set 250 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.12"
echo "CTRL1_250_START"
sysbus.can0 ReadDoubleWord 0x4
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.12"

# 1000 kbps @ 87% SP -> PRESDIV=2 (0x02)
sysbus.mculink_vcom Inject "canctl set 1000 87"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "canctl get"
emulation RunFor "0.12"
echo "CTRL1_1000_START"
sysbus.can0 ReadDoubleWord 0x4
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.12"

# Restore 500 kbps @ 75% SP -> PRESDIV=5 (0x05)
sysbus.mculink_vcom Inject "canctl set 500 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.12"
echo "CTRL1_RESTORE_START"
sysbus.can0 ReadDoubleWord 0x4

# 3. R5-01: Successful freeze rollback must NOT falsely wake poll() waiter
echo "STAGE_BEGIN_R501_ROLLBACK_NO_FALSE_DOWN"
sysbus.mculink_vcom Inject "canctl pollwait 3000 &"
emulation RunFor "0.1"
sysbus.can0 FailFreezeAck true
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.25"
sysbus.can0 FailFreezeAck false

# 4. R5-01: Double freeze/exit failure (forced DOWN) MUST wake poll() waiter with POLLERR|POLLHUP
echo "STAGE_BEGIN_R501_FORCED_DOWN_POLL"
sysbus.can0 FailFreezeAck true
sysbus.can0 FailFreezeExit true
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.35"
sysbus.mculink_vcom Inject "ifconfig"
emulation RunFor "0.15"
sysbus.can0 FailFreezeAck false
sysbus.can0 FailFreezeExit false
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "candump -n 1 can0 &"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "cansend can0 316#DEAD0002"
emulation RunFor "0.25"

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


def parse_ctrl1(chunk: str, marker: str) -> int:
    m = re.search(rf"(?m)^{marker}\s*$.*?^\s*(0x[0-9a-fA-F]+)\s*$", chunk, re.M | re.S)
    return int(m.group(1), 16) if m else -1


def presdiv_of(ctrl1: int) -> int:
    return (ctrl1 >> 24) & 0xFF if ctrl1 >= 0 else -1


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
    peer_text = "\n".join(re.findall(r"CAN_PEER>\s*(.*)", out))

    print("=== RENODE PHASE 4 VCOM OUTPUT ===")
    for line in vcom_all:
        print(" ", line)

    if proc.returncode != 0:
        print(f"ERROR: Renode exited with rc={proc.returncode}")
        return 1

    st_def_raw = extract_stage(out, "DEFAULT_UP")
    st_def = vcom_text(st_def_raw)
    st_sweep_raw = extract_stage(out, "BITRATE_SWEEP")
    st_sweep = vcom_text(st_sweep_raw)
    st_rb = vcom_text(extract_stage(out, "R501_ROLLBACK_NO_FALSE_DOWN"))
    st_fdown = vcom_text(extract_stage(out, "R501_FORCED_DOWN_POLL"))

    c500 = parse_ctrl1(st_def_raw, "CTRL1_500_START")
    c125 = parse_ctrl1(st_sweep_raw, "CTRL1_125_START")
    c250 = parse_ctrl1(st_sweep_raw, "CTRL1_250_START")
    c1000 = parse_ctrl1(st_sweep_raw, "CTRL1_1000_START")
    crest = parse_ctrl1(st_sweep_raw, "CTRL1_RESTORE_START")

    m_poll = re.search(r"canctl pollwait DONE ret=(\d+) revents=0x([0-9a-fA-F]+)", st_fdown)
    poll_ret = int(m_poll.group(1)) if m_poll else -1
    poll_revents = int(m_poll.group(2), 16) if m_poll else 0
    # POLLERR (0x08) | POLLHUP (0x10) == 0x18 on NuttX
    poll_woke_down = (poll_ret == 1) and ((poll_revents & 0x18) == 0x18)

    checks = [
        ("Renode exited cleanly (rc == 0)", proc.returncode == 0),
        ("Default SIOCGCANBITRATE reports 500 kbps / 75% SP and CTRL1 PRESDIV == 5",
         ("can0 bitrate=500 samplep=75 data_bitrate=0 data_samplep=0" in st_def) and
         (presdiv_of(c500) == 5)),
        ("SIOCSCANBITRATE while UP rejected with EBUSY (errno=16) without mutating 500 kbps",
         ("canctl set ERROR: errno=16" in st_def) and
         (st_def.count("can0 bitrate=500 samplep=75") >= 2)),
        ("Invalid bitrate (333 kbps) & samplep (60%) rejected with EINVAL (errno=22) preserving 500/75",
         (st_sweep.count("canctl set ERROR: errno=22") >= 2) and
         ("can0 bitrate=500 samplep=75" in st_sweep)),
        ("125 kbps round-trip & CTRL1 PRESDIV == 23",
         ("can0 bitrate=125 samplep=75" in st_sweep) and (presdiv_of(c125) == 23)),
        ("250 kbps applied & CTRL1 PRESDIV == 11",
         ("canctl set OK: can0 bitrate=250 samplep=75" in st_sweep) and (presdiv_of(c250) == 11)),
        ("1000 kbps @ 87% SP round-trip & CTRL1 PRESDIV == 2 (PSEG2=1)",
         ("can0 bitrate=1000 samplep=87" in st_sweep) and
         (presdiv_of(c1000) == 2) and (((c1000 >> 16) & 0x7) == 1)),
        ("Restore 500 kbps @ 75% SP & CTRL1 PRESDIV == 5 (PSEG2=3)",
         (presdiv_of(crest) == 5) and (((crest >> 16) & 0x7) == 3)),
        ("R5-01: Successful freeze rollback emits NO false poll() wakeup",
         ("canctl pollwait READY can0" in st_rb) and ("canctl pollwait DONE" not in st_rb)),
        ("R5-01: Forced DOWN (double freeze/exit failure) wakes blocked poll() with POLLERR|POLLHUP (0x18)",
         poll_woke_down and bool(re.search(r"can0.*DOWN\s+mtu\s+16", st_fdown))),
        ("R5-01: Direct ifup after forced DOWN recovers bidirectional 316 -> 317 [4] DE AD 00 02",
         ("ifup can0...OK" in st_fdown) and
         ("id=0x316 ext=False rtr=False len=4 data=DEAD0002" in peer_text) and
         bool(re.search(r"can0\s+317\s+\[4\]\s+DE\s+AD\s+00\s+02", st_fdown))),
    ]

    print("\n=== PHASE 4 (4A.1) VERIFICATION SUMMARY ===")
    failed = 0
    for name, ok in checks:
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}")
        if not ok:
            failed += 1

    if failed:
        print(f"\nFAILED: {failed}/{len(checks)} checks failed "
              f"(c500=0x{c500:08x}, c125=0x{c125:08x}, c250=0x{c250:08x}, c1000=0x{c1000:08x}, "
              f"poll_ret={poll_ret}, revents=0x{poll_revents:04x})")
        return 1

    print(f"\nALL {len(checks)}/{len(checks)} PHASE 4 (4A.1) CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
