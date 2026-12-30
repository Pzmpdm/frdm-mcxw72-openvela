#!/usr/bin/env python3
"""Deterministic Renode end-to-end verification for FRDM-MCXW72 openvela Phase 3.

Verifies:
  - Full-config core health: NSH, D13 Green LED ON, /dev/mtd0, /dev/timer0, heap > 190 KB, uORB accel + light
  - Phase 3B: LPTMR0 32.768 kHz hardware timer (/dev/timer0) interrupt callbacks & countdown interval sanity
  - Phase 3A: FlexCAN0 SocketCAN (can0) via external CANEchoPeer on canHub (no internal loopback):
      * Standard (11-bit) and Extended (29-bit) bidirectional TX/RX
      * RTR TX->RX mailbox ownership: same-ID Data response (0x125 -> 0x125 AA BB CC DD)
        with concurrent ordinary Data TX (0x200 -> 0x201) while RTR mailbox is pending
      * TX mailbox exhaustion backpressure: TxHold=true across 10 frames (8 MBs filled + 2 backpressured),
        then FlushPendingTx() verifying ALL 10 frames arrive with zero silent drops
      * Negative-control-sensitive ifdown/ifup lifecycle:
          ifdown -> ifconfig shows DOWN -> cansend rejected & suppressed on bus ->
          ifup -> ifconfig shows UP -> bidirectional recovery (0x321 -> 0x322)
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

# 1. Check devices, D13 Green LED ON, and initial SocketCAN can0 UP
echo "STAGE_BEGIN_INIT"
sysbus.gpioa.led_green State
sysbus.mculink_vcom Inject "ls /dev"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "ifconfig"
emulation RunFor "0.2"

# 2. Phase 3B: LPTMR0 32.768 kHz hardware timer interrupts via /dev/timer0
echo "STAGE_BEGIN_TIMER"
sysbus.mculink_vcom Inject "timer -d /dev/timer0"
emulation RunFor "0.5"

# 3. Phase 3A-1: Standard + Extended bidirectional TX/RX
echo "STAGE_BEGIN_CAN_STD_EXT"
sysbus.mculink_vcom Inject "candump -n 2 can0 &"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "cansend can0 123#DEADBEEF"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "cansend can0 12345678#CAFEBABE"
emulation RunFor "0.2"

# 4. Phase 3A-2: RTR TX->RX mailbox ownership + concurrent ordinary TX while RTR is pending
echo "STAGE_BEGIN_CAN_RTR"
sysbus.canPeer HoldRtrReply true
sysbus.mculink_vcom Inject "candump -n 2 can0 &"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "cansend can0 125#R4"
emulation RunFor "0.15"
# Send an ordinary Data frame while MB8 is held in RX_EMPTY awaiting 0x125 Data response!
sysbus.mculink_vcom Inject "cansend can0 200#55667788"
emulation RunFor "0.15"
# Now release the same-ID remote Data response (0x125 AA BB CC DD) into the RTR-switched MB!
sysbus.canPeer FlushRtrReplies
emulation RunFor "0.25"

# 4b. Phase 3A-2b (R2-01 / R3-02): 8 disjoint unanswered RTRs (0x140..0x147) occupy ALL 8 TX MBs
echo "STAGE_BEGIN_CAN_RTR_EXHAUST"
sysbus.canPeer HoldRtrReply true
sysbus.mculink_vcom Inject "cansend can0 140#R4"
emulation RunFor "0.04"
sysbus.mculink_vcom Inject "cansend can0 141#R4"
emulation RunFor "0.04"
sysbus.mculink_vcom Inject "cansend can0 142#R4"
emulation RunFor "0.04"
sysbus.mculink_vcom Inject "cansend can0 143#R4"
emulation RunFor "0.04"
sysbus.mculink_vcom Inject "cansend can0 144#R4"
emulation RunFor "0.04"
sysbus.mculink_vcom Inject "cansend can0 145#R4"
emulation RunFor "0.04"
sysbus.mculink_vcom Inject "cansend can0 146#R4"
emulation RunFor "0.04"
sysbus.mculink_vcom Inject "cansend can0 147#R4"
emulation RunFor "0.04"
echo "ACTIVE_RTR_MB_COUNT_START"
sysbus.can0 ActiveRtrMailboxCount
sysbus.mculink_vcom Inject "candump -n 1 can0 &"
emulation RunFor "0.05"
# Ordinary Data TX MUST succeed automatically after bounded RTR timeout reclamation (without replies!)
sysbus.mculink_vcom Inject "cansend can0 300#AABBCCDD &"
emulation RunFor "0.8"
sysbus.canPeer ClearRtrReplies

# 5. Phase 3A-3: TX mailbox saturation backpressure (10 frames > 8 TX MBs, zero silent drops!)
echo "STAGE_BEGIN_CAN_SATURATION"
sysbus.mculink_vcom Inject "candump -n 10 can0 &"
emulation RunFor "0.1"
sysbus.can0 TxHold true
sysbus.mculink_vcom Inject "cansend can0 400#01000000"
emulation RunFor "0.05"
sysbus.mculink_vcom Inject "cansend can0 402#02000000"
emulation RunFor "0.05"
sysbus.mculink_vcom Inject "cansend can0 404#03000000"
emulation RunFor "0.05"
sysbus.mculink_vcom Inject "cansend can0 406#04000000"
emulation RunFor "0.05"
sysbus.mculink_vcom Inject "cansend can0 408#05000000"
emulation RunFor "0.05"
sysbus.mculink_vcom Inject "cansend can0 40A#06000000"
emulation RunFor "0.05"
sysbus.mculink_vcom Inject "cansend can0 40C#07000000"
emulation RunFor "0.05"
sysbus.mculink_vcom Inject "cansend can0 40E#08000000"
emulation RunFor "0.05"
# Frames 9 & 10 exceed the 8 TX mailboxes and MUST block cleanly in background until flushed!
sysbus.mculink_vcom Inject "cansend can0 410#09000000 &"
emulation RunFor "0.08"
sysbus.mculink_vcom Inject "cansend can0 412#0A000000 &"
emulation RunFor "0.08"
echo "PENDING_TX_COUNT_START"
sysbus.can0 PendingTxCount
sysbus.can0 FlushPendingTx
emulation RunFor "0.4"

# 6a. Phase 3A-4a (R2-03 / R3-03): Failed ifdown freeze timeout rollback (success + stuck-exit fault)
echo "STAGE_BEGIN_IFDOWN_ROLLBACK"
sysbus.can0 FailFreezeAck true
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "ifconfig"
emulation RunFor "0.15"
sysbus.can0 FailFreezeAck false
sysbus.mculink_vcom Inject "candump -n 1 can0 &"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "cansend can0 310#FEEDBEEF"
emulation RunFor "0.2"

echo "STAGE_BEGIN_IFDOWN_ROLLBACK_STUCK"
sysbus.can0 FailFreezeAck true
sysbus.can0 FailFreezeExit true
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.35"
# Stuck rollback must force interface DOWN (never false UP) and reject TX 0x315
sysbus.mculink_vcom Inject "ifconfig"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "cansend can0 315#DEAD0001"
emulation RunFor "0.2"
# Clear injected faults and verify DIRECT ifup (no extra ifdown!) recovers bidirectional 316->317
sysbus.can0 FailFreezeAck false
sysbus.can0 FailFreezeExit false
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "candump -n 1 can0 &"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "cansend can0 316#DEAD0002"
emulation RunFor "0.25"

# 6b. Phase 3A-4b (M-03 / R2-02 / R3-01 / R4-02): ifdown / foreground DOWN rejection / concurrent ifup race
echo "STAGE_BEGIN_LIFECYCLE_DOWN"
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "ifconfig"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "cansend can0 320#BAD00001"
emulation RunFor "0.2"
sysbus.mculink_vcom Inject "echo DOWN_TX_RC=$?"
emulation RunFor "0.1"

echo "STAGE_BEGIN_LIFECYCLE_UP"
# Sub-tick (5 ms < 10 ms tick) handoff: background cansend submits while DOWN right before ifup!
sysbus.mculink_vcom Inject "cansend can0 323#BAD00002 &"
emulation RunFor "0.005"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.25"
sysbus.mculink_vcom Inject "ifconfig"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "candump -n 1 can0 &"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "cansend can0 321#11223344"
emulation RunFor "0.25"

# 7. Phase 2 sensors & heap regression under full Phase 3 stack
echo "STAGE_BEGIN_SENSORS_HEAP"
sysbus.lpi2c1.fxls8964af SetAccelerationRaw 250 -125 980
sysbus.mculink_vcom Inject "uorb_listener -n 1 sensor_accel0"
emulation RunFor "0.3"
sysbus.mculink_vcom Inject "uorb_listener -n 1 sensor_light0"
emulation RunFor "0.3"
sysbus.mculink_vcom Inject "free"
emulation RunFor "0.2"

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
    peer_lines = re.findall(r"CAN_PEER>\s*(.*)", out)
    flex_lines = re.findall(r"CAN_FLEX>\s*(.*)", out)
    text = "\n".join(vcom_all)
    peer_text = "\n".join(peer_lines)
    flex_text = "\n".join(flex_lines)

    print("=== RENODE VCOM OUTPUT ===")
    for line in vcom_all:
        print(" ", line)
    print("=== RENODE CAN_PEER OUTPUT ===")
    for line in peer_lines:
        print(" ", line)
    if flex_lines:
        print("=== RENODE CAN_FLEX RTR-MB EVENTS ===")
        for line in flex_lines:
            print(" ", line)

    if proc.returncode != 0:
        print(f"ERROR: Renode exited with non-zero code {proc.returncode}")
        return 1

    if not vcom_all:
        print("ERROR: No VCOM output captured!")
        return 1

    st_init = extract_stage(out, "INIT")
    st_timer = vcom_text(extract_stage(out, "TIMER"))
    st_std_ext = vcom_text(extract_stage(out, "CAN_STD_EXT"))
    st_rtr = vcom_text(extract_stage(out, "CAN_RTR"))
    st_rtr_ex_raw = extract_stage(out, "CAN_RTR_EXHAUST")
    st_rtr_ex = vcom_text(st_rtr_ex_raw)
    st_sat_raw = extract_stage(out, "CAN_SATURATION")
    st_sat = vcom_text(st_sat_raw)
    st_rollback = vcom_text(extract_stage(out, "IFDOWN_ROLLBACK"))
    st_rollback_stuck = vcom_text(extract_stage(out, "IFDOWN_ROLLBACK_STUCK"))
    st_down_raw = extract_stage(out, "LIFECYCLE_DOWN")
    st_down = vcom_text(st_down_raw)
    st_up = vcom_text(extract_stage(out, "LIFECYCLE_UP"))
    st_sens = vcom_text(extract_stage(out, "SENSORS_HEAP"))

    # Parse ActiveRtrMailboxCount before ordinary TX in CAN_RTR_EXHAUST (must be 8 = ALL 8 TX MBs full!)
    m_rtr_cnt = re.search(
        r"(?m)^ACTIVE_RTR_MB_COUNT_START\s*$.*?^\s*(0x[0-9a-fA-F]+|\d+)\s*$",
        st_rtr_ex_raw, re.M | re.S,
    )
    active_rtr_before_tx = int(m_rtr_cnt.group(1), 0) if m_rtr_cnt else -1

    # Parse DOWN-stage cansend return code (must be non-zero)
    m_down_rc = re.search(r"DOWN_TX_RC=(\d+)", st_down)
    down_tx_rc = int(m_down_rc.group(1)) if m_down_rc else 0

    # Parse timer samples: verify timeleft drops mid-interval (< 80000 us) and nsignals reaches >= 3
    timer_samples = re.findall(r"timeleft:\s*(\d+)\s+nsignals:\s*(\d+)", st_timer)
    has_mid_countdown = any(0 < int(tl) < 80000 for tl, _ in timer_samples)
    max_signals = max((int(ns) for _, ns in timer_samples), default=0)

    # Parse PendingTxCount right before FlushPendingTx (must be 8 = all 8 TX MBs full!)
    # Renode prints integers as hex (e.g. 0x00000008).
    m_pend = re.search(
        r"(?m)^PENDING_TX_COUNT_START\s*$.*?^\s*(0x[0-9a-fA-F]+|\d+)\s*$",
        st_sat_raw, re.M | re.S,
    )
    pending_before_flush = int(m_pend.group(1), 0) if m_pend else -1

    # Verify ALL 10 saturation frames (0x400..0x412 step 2 -> echoed 0x401..0x413)
    sat_expected_ids = [0x400 + 2 * i for i in range(10)]
    sat_peer_ok = all(
        f"id=0x{cid:X} ext=False rtr=False len=4 data={i+1:02X}000000" in peer_text
        for i, cid in enumerate(sat_expected_ids)
    )
    sat_rx_ok = all(
        bool(re.search(rf"can0\s+{cid + 1:X}\s+\[4\]\s+{i+1:02X}\s+00\s+00\s+00", st_sat))
        for i, cid in enumerate(sat_expected_ids)
    )

    # Parse free heap (must be > 190 KB)
    m_free = re.search(r"\b(\d+)\s+(\d+)\s+(\d+)\s+\d+\s+\d+\s+\d+\s+\d+\s+Umem", st_sens)
    free_bytes = int(m_free.group(3)) if m_free else 0

    checks = [
        ("Renode subprocess exited cleanly (rc == 0)", proc.returncode == 0),
        ("NSH prompt (openvela>)", "openvela>" in text),
        ("D13 Green LED ON on bringup", "True" in st_init),
        ("/dev/mtd0 and /dev/timer0 registered in full config",
         ("mtd0" in vcom_text(st_init)) and ("timer0" in vcom_text(st_init))),
        ("Initial SocketCAN can0 UP in ifconfig",
         ("ifup can0...OK" in vcom_text(st_init)) and
         bool(re.search(r"can0.*(?:UP|RUNNING)\s+mtu\s+16", vcom_text(st_init)))),
        ("LPTMR0 timer interrupt fired (nsignals >= 3, mid-countdown observed, Finished)",
         ("Finished" in st_timer) and (max_signals >= 3) and has_mid_countdown),
        ("CANHub peer received std frame 0x123 DEADBEEF",
         "id=0x123 ext=False rtr=False len=4 data=DEADBEEF" in peer_text),
        ("CANHub peer received ext frame 0x12345678 CAFEBABE",
         "id=0x12345678 ext=True rtr=False len=4 data=CAFEBABE" in peer_text),
        ("candump received echoed std frame 124 [4] DE AD BE EF",
         bool(re.search(r"can0\s+124\s+\[4\]\s+DE\s+AD\s+BE\s+EF", st_std_ext))),
        ("candump received echoed ext frame 12345679 [4] CA FE BA BE",
         bool(re.search(r"can0\s+12345679\s+\[4\]\s+CA\s+FE\s+BA\s+BE", st_std_ext))),
        ("RTR TX->RX: concurrent ordinary TX (200->201) succeeded while RTR pending",
         ("id=0x200 ext=False rtr=False len=4 data=55667788" in peer_text) and
         bool(re.search(r"can0\s+201\s+\[4\]\s+55\s+66\s+77\s+88", st_rtr))),
        ("RTR TX->RX: same-ID remote Data response delivered via RTR-switched MB (125 [4] AA BB CC DD)",
         ("id=0x125 ext=False rtr=True len=4" in peer_text) and
         ("RTR_RX_MB" in flex_text) and
         bool(re.search(r"can0\s+125\s+\[4\]\s+AA\s+BB\s+CC\s+DD", st_rtr))),
        ("RTR exhaustion (R2-01/R3-02): all 8 disjoint RTRs (0x140..0x147) filled 8/8 TX MBs & reclaimed for 300->301",
         (active_rtr_before_tx == 8) and
         all(f"id=0x{0x140 + i:X} ext=False rtr=True len=4" in st_rtr_ex_raw for i in range(8)) and
         ("id=0x300 ext=False rtr=False len=4 data=AABBCCDD" in st_rtr_ex_raw) and
         bool(re.search(r"can0\s+301\s+\[4\]\s+AA\s+BB\s+CC\s+DD", st_rtr_ex))),
        ("TX saturation: all 8 TX mailboxes filled before flush (PendingTxCount == 8)",
         pending_before_flush == 8),
        ("TX saturation: all 10 frames delivered on bus with zero silent loss",
         sat_peer_ok),
        ("TX saturation: all 10 echoed frames received by candump",
         sat_rx_ok),
        ("Failed ifdown rollback (R2-03): freeze timeout retains UP & immediate 310->311 TX works without ifup",
         ("ifdown can0...OK" not in st_rollback) and
         bool(re.search(r"can0.*(?:UP|RUNNING)\s+mtu\s+16", st_rollback)) and
         ("id=0x310 ext=False rtr=False len=4 data=FEEDBEEF" in peer_text) and
         bool(re.search(r"can0\s+311\s+\[4\]\s+FE\s+ED\s+BE\s+EF", st_rollback))),
        ("Failed ifdown stuck-exit rollback (R3-03/R4-01): forces DOWN, rejects 0x315, direct ifup recovers 316->317",
         ("ifdown can0...OK" not in st_rollback_stuck) and
         ("rollback exit-freeze failed" in st_rollback_stuck) and
         bool(re.search(r"can0.*DOWN\s+mtu\s+16", st_rollback_stuck)) and
         ("write:" in st_rollback_stuck) and
         ("id=0x315" not in peer_text) and
         ("ifup can0...OK" in st_rollback_stuck) and
         ("id=0x316 ext=False rtr=False len=4 data=DEAD0002" in peer_text) and
         bool(re.search(r"can0\s+317\s+\[4\]\s+DE\s+AD\s+00\s+02", st_rollback_stuck))),
        ("Lifecycle DOWN: ifdown can0 succeeded and ifconfig reports DOWN",
         ("ifdown can0...OK" in st_down) and
         bool(re.search(r"can0.*DOWN\s+mtu\s+16", st_down))),
        ("Lifecycle DOWN (R2-02): foreground 0x320 rejected with write error & non-zero rc, NEVER escapes onto bus",
         ("write:" in st_down) and (down_tx_rc != 0) and ("id=0x320" not in peer_text)),
        ("Lifecycle UP concurrent race (R3-01/R4-02): back-to-back 0x323 & + ifup spawns/rejects 0x323 & recovers 321->322",
         bool(re.search(r"cansend\s+\[\d+:\d+\]", st_up)) and
         ("write:" in st_up) and
         ("id=0x323" not in peer_text) and
         ("ifup can0...OK" in st_up) and
         bool(re.search(r"can0.*(?:UP|RUNNING)\s+mtu\s+16", st_up)) and
         ("id=0x321 ext=False rtr=False len=4 data=11223344" in peer_text) and
         bool(re.search(r"can0\s+322\s+\[4\]\s+11\s+22\s+33\s+44", st_up))),
        ("Phase 2 uORB sensor_accel0 healthy under full config",
         bool(re.search(r"x:\s*2\.3\d.*y:\s*-1\.1\d.*z:\s*9\.3\d", st_sens))),
        ("Phase 2 uORB sensor_light0 healthy under full config",
         bool(re.search(r"light:\s*500\.", st_sens))),
        ("Heap healthy under full config (free > 190 KB)",
         free_bytes > 190000),
    ]

    print("\n=== PHASE 3 VERIFICATION SUMMARY ===")
    failed = 0
    for name, ok in checks:
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}")
        if not ok:
            failed += 1

    if failed:
        print(f"\nFAILED: {failed}/{len(checks)} checks failed (PendingTxCount={pending_before_flush}, free={free_bytes})")
        return 1

    print(f"\nALL {len(checks)}/{len(checks)} PHASE 3 CHECKS PASSED! (PendingTxCount={pending_before_flush}, free={free_bytes} B)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
