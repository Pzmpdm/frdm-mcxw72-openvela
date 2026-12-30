#!/usr/bin/env python3
"""Deterministic Renode end-to-end verification for FRDM-MCXW72 openvela Phase 4.

Covers:
  - Milestone 4A.1 (FlexCAN0 Production Hardening):
      * Default bitrate SIOCGCANBITRATE (500 kbps, 75% SP) & CTRL1 PRESDIV=5 readback
      * SIOCSCANBITRATE while UP rejected with -EBUSY (errno=16), state unchanged
      * SIOCSCANBITRATE round-trip across 125 / 250 / 500 / 1000 kbps (incl. 87% SP)
        with hardware CTRL1 PRESDIV register readback (23 / 11 / 5 / 2)
      * Unsupported bitrate (333 kbps) and unsupported sample point (60%) rejected
        with -EINVAL (errno=22) without mutating prior timing
      * R5-01 forced-DOWN carrier notification (no false wakeup on successful rollback,
        immediate POLLERR|POLLHUP on double freeze/exit failure, direct ifup recovery)
  - Milestone 4B.1 (TPM0 3-Channel RGB PWM /dev/pwm0):
      * /dev/pwm0 registration & in-session negative controls (freq=0/2MHz, ch=4/-2,
        duplicate channel, duty>100% -> -EINVAL; GETCHARACTERISTICS round-trip)
      * Live 1 kHz 25%/50%/75% register readback (SC=0x08, MOD=15999, CnSC=0x24,
        C0V=4000, C1V=8000, C2V=12000) & PORTA PTA19/20/21 ALT5 pinmux verification
      * Exclusive D13 ownership isolation while /dev/pwm0 is open + D14 User Blue
        (PTC1) independent control via /dev/userleds
      * Prescaler & 0%/100%/50% verification at 200 Hz (PS=1, MOD=39999,
        C0V=0, C1V=40000, C2V=20000)
      * Deterministic OFF after stop/close (SC=0, CnSC=0, CnV=0, D13 R/G/B all False)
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
sysbus.mculink_vcom Inject "canctl set 250 75"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "canctl get"
emulation RunFor "0.15"

# 2. Qualified nominal bitrates (125, 250, 1000 @ 87%, restore 500 @ 75%) + invalid rejection
echo "STAGE_BEGIN_BITRATE_SWEEP"
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "canctl set 333 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "canctl set 500 60"
emulation RunFor "0.12"
# m-04: reject uint16 truncation (66036 == 65536 + 500)
sysbus.mculink_vcom Inject "canctl set 66036 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "canctl get"
emulation RunFor "0.12"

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

sysbus.mculink_vcom Inject "canctl set 250 75"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.12"
echo "CTRL1_250_START"
sysbus.can0 ReadDoubleWord 0x4
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.12"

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
sysbus.mculink_vcom Inject "canctl fdowncount"
emulation RunFor "0.1"

# 4. R5-01: Double freeze/exit failure (forced DOWN) MUST wake poll() waiter with POLLERR|POLLHUP
echo "STAGE_BEGIN_R501_FORCED_DOWN_POLL"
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
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.2"
# Ordinary ifdown + ifup must NOT increment forced_down_count (exact-once check m-01)
sysbus.mculink_vcom Inject "ifdown can0"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "canctl fdowncount"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "ifup can0"
emulation RunFor "0.15"
sysbus.mculink_vcom Inject "candump -n 1 can0 &"
emulation RunFor "0.1"
sysbus.mculink_vcom Inject "cansend can0 316#DEAD0002"
emulation RunFor "0.25"

# 5. Phase 4B.1: TPM0 RGB PWM (/dev/pwm0) selftest, negative controls & M-01 concurrency stress
echo "STAGE_BEGIN_PWM_SELFTEST"
sysbus.mculink_vcom Inject "ls /dev"
emulation RunFor "0.12"
sysbus.mculink_vcom Inject "pwmctl test"
emulation RunFor "0.25"
sysbus.mculink_vcom Inject "pwmctl race"
emulation RunFor "0.5"

# 6. Phase 4B.1: Live 1 kHz 25%/50%/75% register + ALT5 pinmux + D13/D14 isolation
echo "STAGE_BEGIN_PWM_1KHZ"
sysbus.mculink_vcom Inject "pwmctl raw 1000 0x4000 0x8000 0xC000 600 &"
emulation RunFor "0.12"
# Attempt to turn on ALL LEDs (D13 RGB + D14 User Blue) via /dev/userleds while /dev/pwm0 owns D13
sysbus.mculink_vcom Inject "pwmctl uled 0x0f"
emulation RunFor "0.10"
echo "D14_ISO_ON"
sysbus.gpioc.led_user_blue State
echo "D13_RED_ISO"
sysbus.gpioa.led_red State
echo "D13_BLUE_ISO"
sysbus.gpioa.led_blue State
echo "D13_GREEN_ISO"
sysbus.gpioa.led_green State
sysbus.mculink_vcom Inject "pwmctl uled 0x00"
emulation RunFor "0.08"
echo "D14_ISO_OFF"
sysbus.gpioc.led_user_blue State
echo "TPM_SC_1K"
sysbus.tpm0 ReadDoubleWord 0x10
echo "TPM_MOD_1K"
sysbus.tpm0 ReadDoubleWord 0x18
echo "TPM_C0SC_1K"
sysbus.tpm0 ReadDoubleWord 0x20
echo "TPM_C0V_1K"
sysbus.tpm0 ReadDoubleWord 0x24
echo "TPM_C1SC_1K"
sysbus.tpm0 ReadDoubleWord 0x28
echo "TPM_C1V_1K"
sysbus.tpm0 ReadDoubleWord 0x2C
echo "TPM_C2SC_1K"
sysbus.tpm0 ReadDoubleWord 0x30
echo "TPM_C2V_1K"
sysbus.tpm0 ReadDoubleWord 0x34
echo "PORTA_PCR19_1K"
sysbus.porta ReadDoubleWord 0xCC
echo "PORTA_PCR20_1K"
sysbus.porta ReadDoubleWord 0xD0
echo "PORTA_PCR21_1K"
sysbus.porta ReadDoubleWord 0xD4
emulation RunFor "0.45"

# 7. Phase 4B.1: Live 200 Hz (PS=1, MOD=39999) 0%/100%/50% + deterministic OFF after stop
echo "STAGE_BEGIN_PWM_200HZ_AND_STOP"
sysbus.mculink_vcom Inject "pwmctl raw 200 0x0000 0xFFFF 0x8000 250 &"
emulation RunFor "0.1"
echo "TPM_SC_200"
sysbus.tpm0 ReadDoubleWord 0x10
echo "TPM_MOD_200"
sysbus.tpm0 ReadDoubleWord 0x18
echo "TPM_C0V_200"
sysbus.tpm0 ReadDoubleWord 0x24
echo "TPM_C1V_200"
sysbus.tpm0 ReadDoubleWord 0x2C
echo "TPM_C2V_200"
sysbus.tpm0 ReadDoubleWord 0x34
emulation RunFor "0.3"
echo "TPM_SC_STOP"
sysbus.tpm0 ReadDoubleWord 0x10
echo "TPM_C0V_STOP"
sysbus.tpm0 ReadDoubleWord 0x24
echo "LED_RED_STOP"
sysbus.gpioa.led_red State
echo "LED_BLUE_STOP"
sysbus.gpioa.led_blue State
echo "LED_GREEN_STOP"
sysbus.gpioa.led_green State

# 8. Phase 4B.2: WDOG0 (/dev/watchdog0) keepalive (>=5 windows), invalid timeout rejection, stop (no reset)
echo "STAGE_BEGIN_WDOG_KEEPALIVE_STOP"
echo "WDOG_RESETS_BOOT"
sysbus.wdog0 ResetCount
sysbus.mculink_vcom Inject "wdogctl status"
emulation RunFor "0.1"
# 150 ms timeout, 10 pings every 80 ms => 800 ms (> 5.3x timeout windows) without reset!
sysbus.mculink_vcom Inject "wdogctl test 150 10 80"
emulation RunFor "1.2"
# Wait 400 ms (> 2.6x timeout) after STOP to verify WDOG0 is truly stopped
emulation RunFor "0.4"
echo "WDOG_RESETS_AFTER_STOP"
sysbus.wdog0 ResetCount

# 9. Phase 4B.2: Withheld keepalive triggers EXACTLY ONE clean reset back to openvela> NSH
echo "STAGE_BEGIN_WDOG_EXPIRE"
sysbus.mculink_vcom Inject "wdogctl expire 200"
emulation RunFor "0.9"
echo "WDOG_RESETS_AFTER_EXPIRE"
sysbus.wdog0 ResetCount
echo "LED_GREEN_REBOOT"
sysbus.gpioa.led_green State
echo "LED_RED_REBOOT"
sysbus.gpioa.led_red State
echo "LED_BLUE_REBOOT"
sysbus.gpioa.led_blue State
sysbus.mculink_vcom Inject "uname -a"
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


def parse_hex(chunk: str, marker: str) -> int:
    m = re.search(rf"(?m)^{marker}\s*$.*?^\s*(0x[0-9a-fA-F]+)\s*$", chunk, re.M | re.S)
    return int(m.group(1), 16) if m else -1


def parse_int(chunk: str, marker: str) -> int:
    m = re.search(rf"(?m)^{marker}\s*$.*?^\s*(0x[0-9a-fA-F]+|\d+)\s*$", chunk, re.M | re.S)
    return int(m.group(1), 0) if m else -1


def parse_bool(chunk: str, marker: str):
    m = re.search(rf"(?m)^{marker}\s*$.*?^\s*(True|False)\s*$", chunk, re.M | re.S)
    if not m:
        return None
    return m.group(1) == "True"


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
    st_pwm_test = vcom_text(extract_stage(out, "PWM_SELFTEST"))
    st_pwm_1k_raw = extract_stage(out, "PWM_1KHZ")
    st_pwm_1k = vcom_text(st_pwm_1k_raw)
    st_pwm_200_raw = extract_stage(out, "PWM_200HZ_AND_STOP")
    st_pwm_200 = vcom_text(st_pwm_200_raw)
    st_wdog_raw = extract_stage(out, "WDOG_KEEPALIVE_STOP")
    st_wdog = vcom_text(st_wdog_raw)
    st_wexp_raw = extract_stage(out, "WDOG_EXPIRE")
    st_wexp = vcom_text(st_wexp_raw)

    c500 = parse_hex(st_def_raw, "CTRL1_500_START")
    c125 = parse_hex(st_sweep_raw, "CTRL1_125_START")
    c250 = parse_hex(st_sweep_raw, "CTRL1_250_START")
    c1000 = parse_hex(st_sweep_raw, "CTRL1_1000_START")
    crest = parse_hex(st_sweep_raw, "CTRL1_RESTORE_START")

    m_poll = re.search(r"canctl pollwait DONE ret=(\d+) revents=0x([0-9a-fA-F]+)", st_fdown)
    poll_ret = int(m_poll.group(1)) if m_poll else -1
    poll_revents = int(m_poll.group(2), 16) if m_poll else 0
    poll_woke_down = (poll_ret == 1) and ((poll_revents & 0x18) == 0x18)

    # 4B.1 TPM0 register readbacks
    sc_1k = parse_hex(st_pwm_1k_raw, "TPM_SC_1K")
    mod_1k = parse_hex(st_pwm_1k_raw, "TPM_MOD_1K")
    c0sc_1k = parse_hex(st_pwm_1k_raw, "TPM_C0SC_1K")
    c0v_1k = parse_hex(st_pwm_1k_raw, "TPM_C0V_1K")
    c1sc_1k = parse_hex(st_pwm_1k_raw, "TPM_C1SC_1K")
    c1v_1k = parse_hex(st_pwm_1k_raw, "TPM_C1V_1K")
    c2sc_1k = parse_hex(st_pwm_1k_raw, "TPM_C2SC_1K")
    c2v_1k = parse_hex(st_pwm_1k_raw, "TPM_C2V_1K")
    pcr19_1k = parse_hex(st_pwm_1k_raw, "PORTA_PCR19_1K")
    pcr20_1k = parse_hex(st_pwm_1k_raw, "PORTA_PCR20_1K")
    pcr21_1k = parse_hex(st_pwm_1k_raw, "PORTA_PCR21_1K")
    d14_iso_on = parse_bool(st_pwm_1k_raw, "D14_ISO_ON")
    d14_iso_off = parse_bool(st_pwm_1k_raw, "D14_ISO_OFF")
    d13_r_iso = parse_bool(st_pwm_1k_raw, "D13_RED_ISO")
    d13_b_iso = parse_bool(st_pwm_1k_raw, "D13_BLUE_ISO")
    d13_g_iso = parse_bool(st_pwm_1k_raw, "D13_GREEN_ISO")

    sc_200 = parse_hex(st_pwm_200_raw, "TPM_SC_200")
    mod_200 = parse_hex(st_pwm_200_raw, "TPM_MOD_200")
    c0v_200 = parse_hex(st_pwm_200_raw, "TPM_C0V_200")
    c1v_200 = parse_hex(st_pwm_200_raw, "TPM_C1V_200")
    c2v_200 = parse_hex(st_pwm_200_raw, "TPM_C2V_200")
    sc_stop = parse_hex(st_pwm_200_raw, "TPM_SC_STOP")
    c0v_stop = parse_hex(st_pwm_200_raw, "TPM_C0V_STOP")
    led_r_stop = parse_bool(st_pwm_200_raw, "LED_RED_STOP")
    led_b_stop = parse_bool(st_pwm_200_raw, "LED_BLUE_STOP")
    led_g_stop = parse_bool(st_pwm_200_raw, "LED_GREEN_STOP")

    wdog_resets_boot = parse_int(st_wdog_raw, "WDOG_RESETS_BOOT")
    wdog_resets_stop = parse_int(st_wdog_raw, "WDOG_RESETS_AFTER_STOP")
    wdog_resets_exp = parse_int(st_wexp_raw, "WDOG_RESETS_AFTER_EXPIRE")
    led_g_reboot = parse_bool(st_wexp_raw, "LED_GREEN_REBOOT")
    led_r_reboot = parse_bool(st_wexp_raw, "LED_RED_REBOOT")
    led_b_reboot = parse_bool(st_wexp_raw, "LED_BLUE_REBOOT")

    checks = [
        ("Renode exited cleanly (rc == 0)", proc.returncode == 0),
        # 4A.1 FlexCAN0
        ("4A.1: Default SIOCGCANBITRATE 500 kbps / 75% SP and CTRL1 PRESDIV == 5",
         ("can0 bitrate=500 samplep=75 data_bitrate=0 data_samplep=0" in st_def) and
         (presdiv_of(c500) == 5)),
        ("4A.1: SIOCSCANBITRATE while UP rejected with EBUSY (errno=16), 500 kbps unchanged",
         ("canctl set ERROR: errno=16" in st_def) and
         (st_def.count("can0 bitrate=500 samplep=75") >= 2)),
        ("4A.1: Invalid bitrate (333 kbps), bad SP (60%) & u16 overflow (66036) rejected EINVAL (22)",
         (st_sweep.count("canctl set ERROR: errno=22") >= 3) and
         ("can0 bitrate=500 samplep=75" in st_sweep)),
        ("4A.1: 125 kbps round-trip & CTRL1 PRESDIV == 23",
         ("can0 bitrate=125 samplep=75" in st_sweep) and (presdiv_of(c125) == 23)),
        ("4A.1: 250 kbps applied & CTRL1 PRESDIV == 11",
         ("canctl set OK: can0 bitrate=250 samplep=75" in st_sweep) and (presdiv_of(c250) == 11)),
        ("4A.1: 1000 kbps @ 87% SP round-trip & CTRL1 PRESDIV == 2 (PSEG2=1)",
         ("can0 bitrate=1000 samplep=87" in st_sweep) and
         (presdiv_of(c1000) == 2) and (((c1000 >> 16) & 0x7) == 1)),
        ("4A.1: Restore 500 kbps @ 75% SP & CTRL1 PRESDIV == 5 (PSEG2=3)",
         (presdiv_of(crest) == 5) and (((crest >> 16) & 0x7) == 3)),
        ("4A.1: R5-01 successful freeze rollback emits NO false poll() wakeup (forced_down_count==0)",
         ("canctl pollwait READY can0" in st_rb) and
         ("canctl pollwait DONE" not in st_rb) and
         ("can0 forced_down_count=0" in st_rb)),
        ("4A.1: R5-01 forced DOWN wakes poll() with POLLERR|POLLHUP (0x18) & exact-once forced_down_count==1",
         poll_woke_down and bool(re.search(r"can0.*DOWN\s+mtu\s+16", st_fdown)) and
         (st_fdown.count("can0 forced_down_count=1") == 2)),
        ("4A.1: R5-01 direct ifup recovers bidirectional 316 -> 317 [4] DE AD 00 02",
         ("ifup can0...OK" in st_fdown) and
         ("id=0x316 ext=False rtr=False len=4 data=DEAD0002" in peer_text) and
         bool(re.search(r"can0\s+317\s+\[4\]\s+DE\s+AD\s+00\s+02", st_fdown))),
        # 4B.1 TPM0 RGB PWM
        ("4B.1: /dev/pwm0 registered, negative controls PASS & M-01 concurrent D13/D14 stress race (0 glitches)",
         ("pwm0" in st_pwm_test) and
         ("freq=0 rejected EINVAL" in st_pwm_test) and
         ("freq=2MHz rejected EINVAL" in st_pwm_test) and
         ("ch=4 rejected EINVAL" in st_pwm_test) and
         ("ch=-2 rejected EINVAL" in st_pwm_test) and
         ("duplicate channel rejected EINVAL" in st_pwm_test) and
         ("duty>100% rejected EINVAL" in st_pwm_test) and
         ("1kHz 25/50/75% GET round-trip" in st_pwm_test) and
         ("live update 100/0/50%" in st_pwm_test) and
         ("pwmctl test SUMMARY: failed=0" in st_pwm_test) and
         bool(re.search(r"pwmctl race SUMMARY: cycles=20 d14_ops=[1-9]\d* d14_during_pwm=[1-9]\d* d13_glitches=0", st_pwm_test))),
        ("4B.1: Live 1 kHz 25%/50%/75% TPM0 regs exact (CMOD=1/PS=0, TOF=1, MOD=15999, CnSC=0x24, CnV=4000/8000/12000)",
         ("pwmctl RUNNING freq=1000" in st_pwm_1k) and
         ((sc_1k & 0x1F) == 0x08) and ((sc_1k & 0x80) != 0) and (mod_1k == 15999) and
         (c0sc_1k == 0x24) and (c1sc_1k == 0x24) and (c2sc_1k == 0x24) and
         (c0v_1k == 4000) and (c1v_1k == 8000) and (c2v_1k == 12000)),
        ("4B.1: PORTA PTA19/20/21 muxed to ALT5 (TPM0_CH2/CH1/CH0) while running",
         (((pcr19_1k >> 8) & 0xF) == 5) and
         (((pcr20_1k >> 8) & 0xF) == 5) and
         (((pcr21_1k >> 8) & 0xF) == 5)),
        ("4B.1: Exclusive D13 ownership (/dev/userleds blocked on D13, D14 User Blue independent)",
         (d14_iso_on is True) and (d14_iso_off is False) and
         (d13_r_iso is False) and (d13_b_iso is False) and (d13_g_iso is False)),
        ("4B.1: Live 200 Hz auto-prescaler PS=1 (CMOD=1/PS=1, TOF=1, MOD=39999) & 0%/100%/50% (CnV=0/40000/20000)",
         ("pwmctl RUNNING freq=200" in st_pwm_200) and
         ((sc_200 & 0x1F) == 0x09) and ((sc_200 & 0x80) != 0) and (mod_200 == 39999) and
         (c0v_200 == 0) and (c1v_200 == 40000) and (c2v_200 == 20000)),
        ("4B.1: Stop/close halts TPM0 (SC=0, C0V=0) & puts D13 R/G/B deterministically OFF",
         ("pwmctl STOPPED" in st_pwm_200) and
         (sc_stop == 0) and (c0v_stop == 0) and
         (led_r_stop is False) and (led_b_stop is False) and (led_g_stop is False)),
        # 4B.2 WDOG0 Watchdog
        ("4B.2: /dev/watchdog0 stopped at boot (active=0, ResetCount==0)",
         ("watchdog0" in st_pwm_test) and
         ("watchdog0 active=0" in st_wdog) and (wdog_resets_boot == 0)),
        ("4B.2: Invalid timeouts (0 & 999999 ms) rejected EINVAL; 10x keepalives (>5 windows) & STOP prevent reset",
         ("timeout=0 rejected EINVAL" in st_wdog) and
         ("timeout=999999 rejected EINVAL" in st_wdog) and
         ("sustained 10 keepalives" in st_wdog) and
         ("stopped cleanly" in st_wdog) and
         ("wdogctl test SUMMARY: failed=0" in st_wdog) and
         (wdog_resets_stop == 0)),
        ("4B.2: Withheld keepalive triggers EXACTLY ONE clean reset (ResetCount==1), deterministic boot LED & NSH",
         ("wdogctl EXPIRE armed timeout=200 ms" in st_wexp) and
         (wdog_resets_exp == 1) and
         (led_g_reboot is True) and (led_r_reboot is False) and (led_b_reboot is False) and
         ("NuttShell (NSH)" in st_wexp) and
         ("frdm-mcxw72" in st_wexp)),
    ]

    print("\n=== PHASE 4 (4A.1 + 4B.1 + 4B.2) VERIFICATION SUMMARY ===")
    failed = 0
    for name, ok in checks:
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}")
        if not ok:
            failed += 1

    if failed:
        print(f"\nFAILED: {failed}/{len(checks)} checks failed "
              f"(sc_1k=0x{sc_1k:x} mod_1k={mod_1k} cnv_1k={c0v_1k}/{c1v_1k}/{c2v_1k} "
              f"pcr={pcr19_1k:#x}/{pcr20_1k:#x}/{pcr21_1k:#x} "
              f"sc_200=0x{sc_200:x} mod_200={mod_200} cnv_200={c0v_200}/{c1v_200}/{c2v_200} "
              f"stop_leds={led_r_stop}/{led_b_stop}/{led_g_stop})")
        return 1

    print(f"\nALL {len(checks)}/{len(checks)} PHASE 4 (4A.1 + 4B.1) CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
