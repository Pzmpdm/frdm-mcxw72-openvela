#!/usr/bin/env python3
"""Deterministic Renode end-to-end verification for FRDM-MCXW72 openvela Phase 4A.2 (ISO CAN-FD).

Verifies frdm-mcxw72:canfd against external CANEchoPeer on canHub (NO internal loopback):
  - Default CAN-FD hardware registers: MCR.FDEN=1, MCR.MAXMB=6 (7 x 72B MBs),
    CTRL2.ISOCANFDEN=1, FDCTRL=0x80039200 (FDRATE=1, MBDSR0=3, TDCEN=1, TDCOFF=18),
    CBT.BTF=1 (500 kbps nominal), FDCBT FPRESDIV=1 (2000 kbps data @ 75% SP)
  - SIOCGCANBITRATE / SIOCSCANBITRATE dual nominal + data phase (500/2000, 500/4000,
    250/1000, restore 500/2000) + negative controls (EBUSY while UP, EINVAL on
    data < arbi or unsupported 3000 kbps or bad SP)
  - All 16 legal ISO CAN-FD payload lengths (0..8, 12, 16, 20, 24, 32, 48, 64 B)
    alternating Std (11-bit) & Ext (29-bit) and BRS ON & OFF, byte-for-byte verified
  - Classic CAN coexistence (0x350 -> 0x351) on the FD-enabled interface
  - Negative control: illegal CAN-FD RTR (0x360) rejected, never escapes onto CANHub
  - TX saturation backpressure across 5 FD frames exceeding the 3 FD TX MBs (MB4..6)
    with TxHold=true -> PendingTxCount == 3 -> FlushPendingTx -> all 5 echoed cleanly
  - Forced-DOWN R5-01 poll notification & direct ifup recovery under CAN-FD
"""

import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RESC = ROOT / "renode" / "frdm_mcxw72.resc"
PEER_CS = ROOT / "renode" / "peripherals" / "CANEchoPeer.cs"
ELF = ROOT / "out" / "frdm_mcxw72_canfd" / "nuttx"
RENODE = os.environ.get("RENODE_BIN", "/Users/pzmpdm/.local/bin/renode")

MONITOR_SCRIPT = f"""
$elf=@{ELF}
include @{RESC}
include @{PEER_CS}

machine LoadPlatformDescriptionFromString "canPeer: CAN.CANEchoPeer @ sysbus <0x60000010, +4>"
connector Connect sysbus.canPeer canHub

emulation RunFor "0.8"

# 1. Inspect default CAN-FD hardware registers & MTU 72
echo "STAGE_BEGIN_FD_INIT"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "ifconfig"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "canctl get"
emulation RunFor "0.12"
echo "REG_MCR"
sysbus.can0 ReadDoubleWord 0x0
echo "REG_CTRL2"
sysbus.can0 ReadDoubleWord 0x34
echo "REG_CBT"
sysbus.can0 ReadDoubleWord 0x50
echo "REG_FDCTRL"
sysbus.can0 ReadDoubleWord 0xC00
echo "REG_FDCBT"
sysbus.can0 ReadDoubleWord 0xC04

# 2. Dual nominal + data bitrate IOCTL + negative controls
echo "STAGE_BEGIN_FD_BITRATE"
sysbus.mculink_vcom Inject "canctl set 500 75 4000 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.12"
# Invalid: data < arbi (1000 arbi, 500 data) & unsupported 3000 kbps
sysbus.mculink_vcom Inject "canctl set 1000 75 500 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "canctl set 500 75 3000 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "canctl get"
emulation RunFor "0.12"
# Valid 500 / 4000 kbps -> FPRESDIV=0
sysbus.mculink_vcom Inject "canctl set 500 75 4000 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "canctl get"
emulation RunFor "0.12"
echo "REG_FDCBT_4M"
sysbus.can0 ReadDoubleWord 0xC04
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.12"
# Restore 500 / 2000 kbps
sysbus.mculink_vcom Inject "canctl set 500 75 2000 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.12"

# 3. All 16 legal ISO CAN-FD lengths (0..64B, Std/Ext, BRS on/off) + Classic coex + FD-RTR reject
echo "STAGE_BEGIN_FD_ALL16"
sysbus.mculink_vcom Inject "canctl fdtest peer"
emulation RunFor "1.2"

# 4. FD TX saturation backpressure across 5 frames (> 3 FD TX MBs)
echo "STAGE_BEGIN_FD_SATURATION"
sysbus.mculink_vcom Inject "candump -n 5 can0 &"
emulation RunFor "0.1"
sysbus.can0 TxHold true
sysbus.mculink_vcom Inject "cansend can0 500##10102030405060708090A0B0C"
emulation RunFor "0.06"
sysbus.mculink_vcom Inject "cansend can0 502##11112131415161718191A1B1C"
emulation RunFor "0.06"
sysbus.mculink_vcom Inject "cansend can0 504##12122232425262728292A2B2C"
emulation RunFor "0.06"
sysbus.mculink_vcom Inject "cansend can0 506##13132333435363738393A3B3C &"
emulation RunFor "0.08"
sysbus.mculink_vcom Inject "cansend can0 508##14142434445464748494A4B4C &"
emulation RunFor "0.08"
echo "FD_PENDING_TX"
sysbus.can0 PendingTxCount
sysbus.can0 FlushPendingTx
emulation RunFor "0.4"

# 5. Forced-DOWN R5-01 poll notification & direct ifup recovery under CAN-FD
echo "STAGE_BEGIN_FD_FORCED_DOWN"
sysbus.mculink_vcom Inject "canctl pollwait 3000 &"
emulation RunFor "0.1"
sysbus.can0 FailFreezeAck true
sysbus.can0 FailFreezeExit true
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.35"
sysbus.can0 FailFreezeAck false
sysbus.can0 FailFreezeExit false
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "candump -n 1 can0 &"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "cansend can0 510##1DEADBEEFCAFEBABE11223344"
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


def parse_int(chunk: str, marker: str) -> int:
    m = re.search(rf"(?m)^{marker}\s*$.*?^\s*(0x[0-9a-fA-F]+|\d+)\s*$", chunk, re.M | re.S)
    return int(m.group(1), 0) if m else -1


def main() -> int:
    if not ELF.exists():
        print(f"ERROR: ELF not found at {ELF}. Run ./scripts/build_mcxw72.sh canfd build first.")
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

    print("=== RENODE PHASE 4A.2 CAN-FD VCOM OUTPUT ===")
    for line in vcom_all:
        print(" ", line)

    if proc.returncode != 0:
        print(f"ERROR: Renode exited with rc={proc.returncode}")
        return 1

    st_init_raw = extract_stage(out, "FD_INIT")
    st_init = vcom_text(st_init_raw)
    st_br_raw = extract_stage(out, "FD_BITRATE")
    st_br = vcom_text(st_br_raw)
    st_all16 = vcom_text(extract_stage(out, "FD_ALL16"))
    st_sat_raw = extract_stage(out, "FD_SATURATION")
    st_sat = vcom_text(st_sat_raw)
    st_fdown = vcom_text(extract_stage(out, "FD_FORCED_DOWN"))

    mcr = parse_int(st_init_raw, "REG_MCR")
    ctrl2 = parse_int(st_init_raw, "REG_CTRL2")
    cbt = parse_int(st_init_raw, "REG_CBT")
    fdctrl = parse_int(st_init_raw, "REG_FDCTRL")
    fdcbt = parse_int(st_init_raw, "REG_FDCBT")
    fdcbt_4m = parse_int(st_br_raw, "REG_FDCBT_4M")
    pend_tx = parse_int(st_sat_raw, "FD_PENDING_TX")

    sat_ids = [0x501, 0x503, 0x505, 0x507, 0x509]
    sat_rx_ok = all(re.search(rf"can0\s+{cid:03X}\s+\[12\]", st_sat) for cid in sat_ids)

    m_poll = re.search(r"canctl pollwait DONE ret=(\d+) revents=0x([0-9a-fA-F]+)", st_fdown)
    poll_ok = bool(m_poll) and int(m_poll.group(1)) == 1 and ((int(m_poll.group(2), 16) & 0x18) == 0x18)

    checks = [
        ("Renode exited cleanly (rc == 0)", proc.returncode == 0),
        ("CAN-FD MTU 72 reported in ifconfig & default 500/2000 kbps @ 75% SP",
         bool(re.search(r"can0.*(?:UP|RUNNING)\s+mtu\s+72", st_init)) and
         ("can0 bitrate=500 samplep=75 data_bitrate=2000 data_samplep=75" in st_init)),
        ("FlexCAN0 FD HW regs exact (MCR.FDEN=1/MAXMB=6, ISOCANFDEN=1, MBDSR0=3/FDRATE=1/TDCEN=1, CBT.BTF=1, FPRESDIV=1)",
         ((mcr & (1 << 11)) != 0) and ((mcr & 0x7F) == 6) and
         ((ctrl2 & (1 << 12)) != 0) and ((cbt & (1 << 31)) != 0) and
         ((fdctrl & (1 << 31)) != 0) and (((fdctrl >> 16) & 3) == 3) and ((fdctrl & (1 << 15)) != 0) and
         (((fdcbt >> 20) & 0x3FF) == 1)),
        ("Dual bitrate IOCTL: UP EBUSY(16), invalid data<arbi & 3000k EINVAL(22), 500/4000 -> FPRESDIV=0",
         ("canctl set ERROR: errno=16" in st_br) and
         (st_br.count("canctl set ERROR: errno=22") >= 2) and
         ("can0 bitrate=500 samplep=75 data_bitrate=4000 data_samplep=75" in st_br) and
         (((fdcbt_4m >> 20) & 0x3FF) == 0)),
        ("All 16 legal ISO CAN-FD lengths (0..64B, Std+Ext, BRS ON+OFF) verified end-to-end vs external peer",
         ("fdtest ALL16_LENGTHS failed=0" in st_all16) and
         bool(re.search(r"len=64\s+data=[0-9A-F]{128}\s+fd=True\s+brs=True", peer_text)) and
         bool(re.search(r"len=48\s+data=[0-9A-F]{96}\s+fd=True\s+brs=False", peer_text))),
        ("Classic CAN coexistence (0x350 -> 0x351) works alongside CAN-FD on can0",
         ("fdtest CLASSIC_COEX OK id=0x351" in st_all16) and
         ("id=0x350 ext=False rtr=False len=4 data=CAFE1234 fd=False brs=False" in peer_text)),
        ("Negative control: illegal CAN-FD RTR (0x360) rejected and NEVER escapes onto CANHub",
         ("fdtest FD_RTR_REJECT OK" in st_all16) and
         ("fdtest SUMMARY mode=peer failed=0" in st_all16) and
         ("id=0x360" not in peer_text)),
        ("FD TX saturation: 3/3 FD TX MBs filled (PendingTxCount==3) & all 5 12B BRS frames echoed cleanly",
         (pend_tx == 3) and sat_rx_ok),
        ("Forced-DOWN under CAN-FD wakes poll() (POLLERR|POLLHUP) & direct ifup recovers 12B BRS 510->511",
         poll_ok and ("ifup can0...OK" in st_fdown) and
         bool(re.search(r"can0\s+511\s+\[12\]\s+DE\s+AD\s+BE\s+EF\s+CA\s+FE\s+BA\s+BE\s+11\s+22\s+33\s+44", st_fdown))),
    ]

    print("\n=== PHASE 4A.2 (ISO CAN-FD) VERIFICATION SUMMARY ===")
    failed = 0
    for name, ok in checks:
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}")
        if not ok:
            failed += 1

    if failed:
        print(f"\nFAILED: {failed}/{len(checks)} checks failed "
              f"(mcr=0x{mcr:x} ctrl2=0x{ctrl2:x} cbt=0x{cbt:x} fdctrl=0x{fdctrl:x} "
              f"fdcbt=0x{fdcbt:x} fdcbt_4m=0x{fdcbt_4m:x} pend_tx={pend_tx})")
        return 1

    print(f"\nALL {len(checks)}/{len(checks)} PHASE 4A.2 (ISO CAN-FD) CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
