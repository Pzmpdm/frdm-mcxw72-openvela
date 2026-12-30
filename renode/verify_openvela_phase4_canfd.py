#!/usr/bin/env python3
"""Deterministic Renode end-to-end verification for FRDM-MCXW72 openvela Phase 4A.2 (ISO CAN-FD).

Verifies frdm-mcxw72:canfd against external CANEchoPeer on canHub (NO internal loopback):
  - Default CAN-FD hardware registers: MCR.FDEN=1, MCR.MAXMB=6 (7 x 72B MBs),
    CTRL2.ISOCANFDEN=1, FDCTRL=0x80039200 (FDRATE=1, MBDSR0=3, TDCEN=1, TDCOFF=18),
    CBT.BTF=1 (500 kbps nominal), FDCBT FPRESDIV=1 (2000 kbps data @ 75% SP)
  - SIOCGCANBITRATE / SIOCSCANBITRATE dual nominal + data phase (500/2000, 500/4000,
    restore 500/2000) + negative controls (EBUSY while UP, EINVAL on data < arbi,
    unsupported 3000 kbps, and u16 overflow 66036)
  - All 16 legal ISO CAN-FD payload lengths (0..8, 12, 16, 20, 24, 32, 48, 64 B)
    alternating Std (11-bit) & Ext (29-bit) and BRS ON & OFF, byte-for-byte verified
  - Classic CAN coexistence (0x350 -> 0x351) on the FD-enabled interface
  - Negative control (m-02): illegal CAN-FD RTR (0x360) rejected by driver BEFORE
    touching hardware MB (IllegalFdRtrDropCount == 0 & never escapes onto CANHub)
  - M-03 Scenario A: Successful freeze rollback UNDER ACTIVE 3-MB FD SATURATION
    (TxHold=true, 3 occupied MBs + 2 queued senders -> FailFreezeAck=true ifdown
    rolls back cleanly -> FlushPendingTx delivers ALL 5 FD frames with zero loss)
  - M-03 Scenario B: Forced-DOWN UNDER ACTIVE 3-MB FD SATURATION (TxHold=true,
    3 occupied MBs + 2 queued senders + pollwait -> double freeze/exit failure wakes
    poll() with POLLERR|POLLHUP, unblocks queued senders with error, prevents stale
    frames from escaping onto CANHub, and recovers immediately via direct ifup)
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
sysbus.mculink_vcom Inject "canctl set 1000 75 500 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "canctl set 500 75 3000 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "canctl set 66036 75 2000 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "canctl get"
emulation RunFor "0.12"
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
sysbus.mculink_vcom Inject "canctl set 500 75 2000 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.12"

# 3. All 16 legal ISO CAN-FD lengths (0..64B, Std/Ext, BRS on/off) + Classic coex + FD-RTR reject
echo "STAGE_BEGIN_FD_ALL16"
sysbus.mculink_vcom Inject "canctl fdtest peer"
emulation RunFor "1.2"
echo "ILLEGAL_FDRTR_DROPS"
sysbus.can0 IllegalFdRtrDropCount

# 4. M-03 Scenario A: Successful freeze rollback UNDER ACTIVE 3-MB FD SATURATION
echo "STAGE_BEGIN_FD_SAT_ROLLBACK"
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
echo "FD_PENDING_TX_A"
sysbus.can0 PendingTxCount
# Inject freeze-entry failure WHILE all 3 FD TX MBs are held and 2 senders are queued!
sysbus.can0 FailFreezeAck true
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.25"
sysbus.can0 FailFreezeAck false
sysbus.mculink_vcom Inject "canctl fdowncount"
emulation RunFor "0.1"
# Flush held TX MBs: ALL 5 frames (3 occupied + 2 queued) MUST survive rollback & arrive intact!
sysbus.can0 FlushPendingTx
emulation RunFor "0.5"

# 5. M-03 Scenario B: Forced-DOWN UNDER ACTIVE 3-MB FD SATURATION + clean direct ifup recovery
echo "STAGE_BEGIN_FD_SAT_FORCED_DOWN"
sysbus.mculink_vcom Inject "canctl pollwait 3000 &"
emulation RunFor "0.1"
sysbus.can0 TxHold true
sysbus.mculink_vcom Inject "cansend can0 530##1AA0000000000000000000001"
emulation RunFor "0.06"
sysbus.mculink_vcom Inject "cansend can0 532##1AA0000000000000000000002"
emulation RunFor "0.06"
sysbus.mculink_vcom Inject "cansend can0 534##1AA0000000000000000000003"
emulation RunFor "0.06"
sysbus.mculink_vcom Inject "cansend can0 536##1BB0000000000000000000004 &"
emulation RunFor "0.08"
sysbus.mculink_vcom Inject "cansend can0 538##1BB0000000000000000000005 &"
emulation RunFor "0.08"
echo "FD_PENDING_TX_B"
sysbus.can0 PendingTxCount
# Inject double freeze/exit failure WHILE saturated + queued senders blocked!
sysbus.can0 FailFreezeAck true
sysbus.can0 FailFreezeExit true
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.35"
sysbus.mculink_vcom Inject "canctl fdowncount"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "ifconfig"
emulation RunFor "0.15"
sysbus.can0 FailFreezeAck false
sysbus.can0 FailFreezeExit false
sysbus.can0 TxHold false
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
    st_all16_raw = extract_stage(out, "FD_ALL16")
    st_all16 = vcom_text(st_all16_raw)
    st_sat_a_raw = extract_stage(out, "FD_SAT_ROLLBACK")
    st_sat_a = vcom_text(st_sat_a_raw)
    st_sat_b_raw = extract_stage(out, "FD_SAT_FORCED_DOWN")
    st_sat_b = vcom_text(st_sat_b_raw)

    mcr = parse_int(st_init_raw, "REG_MCR")
    ctrl2 = parse_int(st_init_raw, "REG_CTRL2")
    cbt = parse_int(st_init_raw, "REG_CBT")
    fdctrl = parse_int(st_init_raw, "REG_FDCTRL")
    fdcbt = parse_int(st_init_raw, "REG_FDCBT")
    fdcbt_4m = parse_int(st_br_raw, "REG_FDCBT_4M")
    illegal_hw_drops = parse_int(st_all16_raw, "ILLEGAL_FDRTR_DROPS")
    pend_tx_a = parse_int(st_sat_a_raw, "FD_PENDING_TX_A")
    pend_tx_b = parse_int(st_sat_b_raw, "FD_PENDING_TX_B")

    sat_expected = [
        (0x501, r"01\s+02\s+03\s+04\s+05\s+06\s+07\s+08\s+09\s+0A\s+0B\s+0C"),
        (0x503, r"11\s+12\s+13\s+14\s+15\s+16\s+17\s+18\s+19\s+1A\s+1B\s+1C"),
        (0x505, r"21\s+22\s+23\s+24\s+25\s+26\s+27\s+28\s+29\s+2A\s+2B\s+2C"),
        (0x507, r"31\s+32\s+33\s+34\s+35\s+36\s+37\s+38\s+39\s+3A\s+3B\s+3C"),
        (0x509, r"41\s+42\s+43\s+44\s+45\s+46\s+47\s+48\s+49\s+4A\s+4B\s+4C"),
    ]
    sat_rx_ok = all(
        re.search(rf"can0\s+{cid:03X}\s+\[12\]\s+{pat}", st_sat_a)
        for cid, pat in sat_expected
    )
    rollback_diag_ok = "ERROR: FlexCAN0 enter freeze on ifdown failed" in st_sat_a

    m_poll = re.search(r"canctl pollwait DONE ret=(\d+) revents=0x([0-9a-fA-F]+)", st_sat_b)
    poll_ok = bool(m_poll) and int(m_poll.group(1)) == 1 and ((int(m_poll.group(2), 16) & 0x18) == 0x18)
    forced_down_diag_ok = "ERROR: FlexCAN0 ifdown rollback exit-freeze failed" in st_sat_b
    stale_ids = ("id=0x530", "id=0x532", "id=0x534", "id=0x536", "id=0x538")
    no_stale_escape = all(sid not in peer_text for sid in stale_ids)
    # Split st_sat_b at `ifup can0` so we assert BOTH queued senders failed BEFORE recovery!
    pre_recovery_b = st_sat_b.split("ifup can0", 1)[0]
    both_senders_failed_pre_recovery = pre_recovery_b.count("write: Error") >= 2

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
        ("Dual bitrate IOCTL: UP EBUSY(16), invalid data<arbi/3000k/u16-overflow EINVAL(22), 500/4000 -> FPRESDIV=0",
         ("canctl set ERROR: errno=16" in st_br) and
         (st_br.count("canctl set ERROR: errno=22") >= 3) and
         ("can0 bitrate=500 samplep=75 data_bitrate=4000 data_samplep=75" in st_br) and
         (((fdcbt_4m >> 20) & 0x3FF) == 0)),
        ("All 16 legal ISO CAN-FD lengths (0..64B, alternating Std/Ext & BRS ON/OFF) verified vs external peer",
         ("fdtest ALL16_LENGTHS failed=0" in st_all16) and
         bool(re.search(r"len=64\s+data=[0-9A-F]{128}\s+fd=True\s+brs=True", peer_text)) and
         bool(re.search(r"len=48\s+data=[0-9A-F]{96}\s+fd=True\s+brs=False", peer_text))),
        ("Classic CAN coexistence (0x350 -> 0x351) works alongside CAN-FD on can0",
         ("fdtest CLASSIC_COEX OK id=0x351" in st_all16) and
         ("id=0x350 ext=False rtr=False len=4 data=CAFE1234 fd=False brs=False" in peer_text)),
        ("m-02: Illegal CAN-FD RTR (0x360) rejected in driver BEFORE HW MB (IllegalFdRtrDropCount==0, never on bus)",
         ("ERROR: FlexCAN0 rejected illegal CAN-FD RTR" in st_all16) and
         ("fdtest FD_RTR_REJECT OK" in st_all16) and
         ("fdtest SUMMARY mode=peer failed=0" in st_all16) and
         (illegal_hw_drops == 0) and
         ("id=0x360" not in peer_text)),
        ("M-03A: Successful freeze rollback UNDER active 3-MB FD saturation emits rollback diag & preserves all 5 12B payloads",
         (pend_tx_a == 3) and rollback_diag_ok and ("can0 forced_down_count=0" in st_sat_a) and sat_rx_ok),
        ("M-03B: Forced-DOWN UNDER active 3-MB FD saturation wakes poll() (0x18), fails BOTH queued senders pre-recovery, blocks all 5 stale IDs & recovers 510->511",
         (pend_tx_b == 3) and forced_down_diag_ok and poll_ok and ("can0 forced_down_count=1" in st_sat_b) and
         bool(re.search(r"can0.*DOWN\s+mtu\s+72", st_sat_b)) and
         both_senders_failed_pre_recovery and no_stale_escape and
         ("ifup can0...OK" in st_sat_b) and
         bool(re.search(r"can0\s+511\s+\[12\]\s+DE\s+AD\s+BE\s+EF\s+CA\s+FE\s+BA\s+BE\s+11\s+22\s+33\s+44", st_sat_b))),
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
              f"fdcbt=0x{fdcbt:x} fdcbt_4m=0x{fdcbt_4m:x} drops={illegal_hw_drops} "
              f"pend_a={pend_tx_a} pend_b={pend_tx_b} no_stale={no_stale_escape})")
        return 1

    print(f"\nALL {len(checks)}/{len(checks)} PHASE 4A.2 (ISO CAN-FD) CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
