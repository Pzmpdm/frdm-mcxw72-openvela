#!/usr/bin/env python3
"""Reproducible real-hardware smoke & regression test for FRDM-MCXW72 openvela.

Connects to the board's MCU-Link VCOM serial console (115200 8N1) and verifies:
  1. NSH prompt & uname -a (frdm-mcxw72)
  2. All /dev nodes (mtd0, timer0, timer1, pwm0, watchdog0, rtc0, ttyS1, userleds, buttons, i2c1, uorb/*)
  3. LPI2C1 100 kHz scan detecting real FXLS8964AF @ 0x19
  4. uORB sensor_accel0 (real gravity magnitude ~9.8 m/s^2) and sensor_light0 (LPADC0)
  5. LPTMR0 (/dev/timer0) & LPIT0 (/dev/timer1) separated post-start active interrupts + simultaneous coexistence
  6. FlexCAN0 SocketCAN can0 lifecycle + 4-rate bitrate ioctl
  7. TPM0 3-channel RGB PWM (/dev/pwm0) + D13/D14 concurrency race
  8. WDOG0 hardware watchdog (/dev/watchdog0) keepalive & clean stop
  9. CRC0 hardware CRC-32/CRC-16 engine + 256B binary cross-check
 10. LPUART0 (/dev/ttyS1) negative controls, genuine 921600<->115200 HW BAUD reconfig & 47B hardware loopback
 11. RTC (/dev/rtc0) NON-DESTRUCTIVE monotonic tick check by default (preserves VBAT time & any active alarm!);
     pass explicit `--test-rtc-write` to additionally test RTC_SET_TIME + IRQ 32 alarm with unconditional
     elapsed-time restoration of the original epoch in a try/finally block.
 12. Free heap > 180 KB & continuous stability (no WDOG0 reset, monotonic uptime)

Non-destructive by default: NEVER formats /dev/mtd0, NEVER overwrites RTC state/alarms
(unless `--test-rtc-write` is passed), and NEVER touches NBU flash @ 0x48800000.
"""

import argparse
from datetime import datetime, timezone
import glob
import math
import re
import sys
import time
from pathlib import Path

try:
    import serial
except ImportError:
    print("ERROR: pyserial is required. Run with .venv/bin/python.", file=sys.stderr)
    sys.exit(2)


RTC_INT32_MAX = 0x7FFFFFFF
RTC_RESTORE_HEADROOM_S = 300
RTC_MAX_RESTORABLE_EPOCH = RTC_INT32_MAX - RTC_RESTORE_HEADROOM_S

_ANSI_CSI_RE = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")
_RTC_BENIGN_LINE_RE = re.compile(r"^(?:openvela>\s*)*(?:p5ctl rtc get)?$")
_RTC_SNAPSHOT_RE = re.compile(
    r"^rtc0 epoch=([0-9]{1,10}) ([0-9]{4}-[0-9]{2}-[0-9]{2}) ([0-9]{2}:[0-9]{2}:[0-9]{2}) set=([01])$"
)


def parse_rtc_get_snapshot(text: str) -> tuple[int, int] | None:
    """Strictly fail-closed parser for `p5ctl rtc get` console output.

    Uses an explicit allowlist: after stripping ANSI CSI sequences, every
    non-empty line MUST be either a benign shell echo/prompt (`openvela>` /
    `p5ctl rtc get`) or a complete snapshot line whose calendar date/time
    matches `epoch` in UTC bit-for-bit. Any unexpected, error, oversized, or
    contradictory line immediately returns `None`.
    """
    snapshots: list[tuple[int, int]] = []
    for raw_line in (text or "").splitlines():
        line = _ANSI_CSI_RE.sub("", raw_line).strip()
        if not line or _RTC_BENIGN_LINE_RE.match(line):
            continue
        m = _RTC_SNAPSHOT_RE.match(line)
        if not m:
            return None
        ep_str, date_s, time_s, set_str = m.groups()
        ep = int(ep_str)
        set_flag = int(set_str)
        if ep < 0 or ep > 0xFFFFFFFF:
            return None
        expected_utc = datetime.fromtimestamp(ep, tz=timezone.utc).strftime("%Y-%m-%d %H:%M:%S")
        if f"{date_s} {time_s}" != expected_utc:
            return None
        snapshots.append((ep, set_flag))

    if len(snapshots) != 1:
        return None
    return snapshots[0]


def run_optin_rtc_write_test(
    run_fn,
    monotonic_fn,
    snap1: tuple[int, int] | None,
    snap2: tuple[int, int] | None,
    t_rtc_start: float,
) -> tuple[bool, dict]:
    """Execute opt-in destructive RTC set/alarm test with strict preflight and
    mandatory restoration + readback verification inside `finally`.

    Refuses any mutation unless BOTH pre-test snapshots are strictly parsed,
    initialized (`set == 1`), monotonically consistent, and have >= 300 s of
    signed 32-bit `time_t` restoration headroom (`<= INT32_MAX - 300`).
    """
    info: dict = {
        "preflight_ok": False,
        "mutated": False,
        "restore_verified": False,
        "restored_target": 0,
        "restore_error": "",
        "out_set": "",
        "out_alarm": "",
        "out_after": "",
        "out_restore": "",
        "out_restore_rb": "",
    }

    if snap1 is None or snap2 is None:
        info["restore_error"] = f"missing/malformed pre-test RTC snapshot (snap1={snap1}, snap2={snap2})"
        return False, info

    ep1, set1 = snap1
    ep2, set2 = snap2
    if set1 != 1 or set2 != 1 or ep1 <= 0 or ep2 <= 0:
        info["restore_error"] = f"unrestorable uninitialized RTC state (snap1={snap1}, snap2={snap2})"
        return False, info

    if ep2 < ep1 + 1 or (ep2 - ep1) > 15:
        info["restore_error"] = f"inconsistent pre-test RTC progression ({ep1} -> {ep2})"
        return False, info

    if ep1 > RTC_MAX_RESTORABLE_EPOCH or ep2 > RTC_MAX_RESTORABLE_EPOCH:
        info["restore_error"] = (
            f"insufficient signed 32-bit time_t headroom for restoration "
            f"(ep1={ep1}, ep2={ep2}, max={RTC_MAX_RESTORABLE_EPOCH})"
        )
        return False, info

    info["preflight_ok"] = True
    caught_exc: BaseException | None = None
    try:
        info["mutated"] = True
        info["out_set"] = run_fn("p5ctl rtc set 1767225600", 0.5)
        info["out_alarm"] = run_fn("p5ctl rtc alarm 2", 3.5)
        info["out_after"] = run_fn("p5ctl rtc get", 0.5)
    except BaseException as exc:
        caught_exc = exc
        raise
    finally:
        elapsed = max(1, int(round(monotonic_fn() - t_rtc_start)))
        restored_target = ep1 + elapsed
        info["restored_target"] = restored_target
        restore_ok = False
        restore_err = ""

        if restored_target <= 0 or restored_target > RTC_INT32_MAX:
            restore_err = f"computed restoration epoch {restored_target} exceeds signed 32-bit time_t"
        else:
            try:
                info["out_restore"] = run_fn(f"p5ctl rtc set {restored_target}", 0.5)
                info["out_restore_rb"] = run_fn("p5ctl rtc get", 0.5)
                rb = parse_rtc_get_snapshot(info["out_restore_rb"])
                set_ack = f"p5ctl rtc set OK epoch={restored_target}" in info["out_restore"]
                if set_ack and rb is not None and rb[1] == 1 and (restored_target <= rb[0] <= restored_target + 5):
                    restore_ok = True
                else:
                    restore_err = (
                        f"RTC restoration readback verification failed "
                        f"(target={restored_target}, set_ack={set_ack}, readback={rb})"
                    )
            except BaseException as r_exc:
                restore_err = f"RTC restoration raised {type(r_exc).__name__}: {r_exc}"

        info["restore_verified"] = restore_ok
        info["restore_error"] = restore_err

        if not restore_ok:
            print(f"ERROR: {restore_err}", file=sys.stderr)
            if caught_exc is not None:
                raise RuntimeError(
                    f"{restore_err} (while unwinding {type(caught_exc).__name__}: {caught_exc})"
                ) from caught_exc

    snap_after = parse_rtc_get_snapshot(info["out_after"])
    ok = (
        info["restore_verified"] and
        ("p5ctl rtc set OK epoch=1767225600" in info["out_set"]) and
        ("reltime=0 rejected EINVAL" in info["out_alarm"]) and
        ("cancel succeeded" in info["out_alarm"]) and
        ("fired=1" in info["out_alarm"]) and
        ("p5ctl rtc alarm SUMMARY: failed=0" in info["out_alarm"]) and
        (snap_after is not None and snap_after[1] == 1 and 1767225602 <= snap_after[0] <= 1767225609)
    )
    return ok, info


def find_default_port() -> str:
    ports = sorted(glob.glob("/dev/cu.usbmodem*"))
    return ports[0] if ports else ""


def send_cmd(ser: "serial.Serial", cmd: str, wait_s: float = 0.6) -> str:
    ser.reset_input_buffer()
    ser.write((cmd + "\r\n").encode("ascii"))
    ser.flush()
    deadline = time.monotonic() + wait_s
    chunks = []
    while time.monotonic() < deadline:
        n = ser.in_waiting
        if n > 0:
            chunks.append(ser.read(n).decode("utf-8", errors="replace"))
        else:
            time.sleep(0.02)
    return "".join(chunks)


def parse_proc_uptime_seconds(text: str) -> float:
    """Parse monotonic kernel uptime (seconds) from `cat /proc/uptime`."""
    m = re.search(r"(?m)^\s*(\d+(?:\.\d+)?)\b", text)
    if not m:
        return -1.0
    return float(m.group(1))


def check_single_timer_output(out: str) -> tuple[bool, int]:
    """Validate `timer -d /dev/timerX` strictly AFTER `Start the timer`."""
    m = re.search(r"Start the timer(.*?)Stop the timer", out, re.S)
    if not m or "Finished" not in out:
        return False, 0
    rows = re.findall(
        r"flags:\s*([0-9a-fA-F]+)\s+timeout:\s*(\d+)\s+timeleft:\s*(\d+)\s+nsignals:\s*(\d+)",
        m.group(1),
    )
    if not rows:
        return False, 0
    sigs = [int(r[3]) for r in rows]
    all_active = all(int(r[0], 16) == 3 for r in rows)
    mid_seen = any(0 < int(r[2]) < int(r[1]) for r in rows)
    monotonic = all(sigs[i] <= sigs[i + 1] for i in range(len(sigs) - 1))
    full_seq = (sigs[0] == 0) and ({0, 1, 2, 3}.issubset(set(sigs)))
    ok = all_active and mid_seen and monotonic and full_seq
    return ok, sigs[-1]


def main() -> int:
    ap = argparse.ArgumentParser(description="FRDM-MCXW72 real-hardware verification")
    ap.add_argument("--port", default=find_default_port(), help="VCOM serial port")
    ap.add_argument("--baud", type=int, default=115200, help="Baud rate (default 115200)")
    ap.add_argument("--log", type=Path, default=None, help="Optional path to save raw transcript")
    ap.add_argument(
        "--test-rtc-write",
        action="store_true",
        help="Opt-in destructive RTC set/alarm test (saves & restores original epoch with elapsed-time compensation)",
    )
    args = ap.parse_args()

    if not args.port:
        print("ERROR: No /dev/cu.usbmodem* serial port found. Pass --port explicitly.", file=sys.stderr)
        return 2

    transcript = []

    def run(cmd: str, wait_s: float = 0.6) -> str:
        out = send_cmd(ser, cmd, wait_s)
        transcript.append(f"### CMD: {cmd}\n{out.strip()}\n")
        return out

    rtc_write_ok = True
    rtc_write_info: dict = {}

    with serial.Serial(args.port, args.baud, timeout=0.2) as ser:
        # Wake prompt cleanly
        ser.write(b"\r\n\r\n")
        time.sleep(0.3)
        ser.reset_input_buffer()

        out_prompt = run("", 0.3)
        out_uname = run("uname -a", 0.5)
        out_up1 = run("cat /proc/uptime", 0.5)
        out_dev = run("ls /dev", 0.6)
        out_uorb = run("ls /dev/uorb", 0.5)
        out_i2c = run("i2c dev -b 1 0x18 0x1a", 0.8)
        out_accel = run("uorb_listener -n 1 sensor_accel0", 1.2)
        out_light = run("uorb_listener -n 1 sensor_light0", 1.2)
        out_timer0 = run("timer -d /dev/timer0", 1.5)
        out_can_up1 = run("ifup can0", 0.6)
        out_if_up1 = run("ifconfig", 0.6)
        out_can_get0 = run("canctl get", 0.5)
        out_can_busy = run("canctl set 250 75", 0.5)
        out_can_down = run("ifdown can0", 0.6)
        out_if_down = run("ifconfig", 0.6)
        out_can_inv = run("canctl set 333 75", 0.5)
        out_can_ovf = run("canctl set 66036 75", 0.5)
        out_can_125 = run("canctl set 125 75", 0.5)
        out_can_up125 = run("ifup can0", 0.6)
        out_can_get125 = run("canctl get", 0.5)
        out_can_down125 = run("ifdown can0", 0.6)
        out_can_250 = run("canctl set 250 75", 0.5)
        out_can_up250 = run("ifup can0", 0.6)
        out_can_get250 = run("canctl get", 0.5)
        out_can_down250 = run("ifdown can0", 0.6)
        out_can_1000 = run("canctl set 1000 87", 0.5)
        out_can_up1000 = run("ifup can0", 0.6)
        out_can_get1000 = run("canctl get", 0.5)
        out_can_down1000 = run("ifdown can0", 0.6)
        out_can_500 = run("canctl set 500 75", 0.5)
        out_can_up2 = run("ifup can0", 0.6)
        out_if_up2 = run("ifconfig", 0.6)
        out_pwm_test = run("pwmctl test", 1.2)
        out_pwm_race = run("pwmctl race", 1.5)
        out_pwm_ramp = run("pwmctl ramp 1000 3 60", 1.8)
        out_wdog_st = run("wdogctl status", 0.5)
        # Non-destructive WDOG0 test: 1500 ms timeout, 6 pings every 300 ms (1.8 s > timeout), then clean STOP
        out_wdog_test = run("wdogctl test 1500 6 300", 2.8)
        # Observe > 2x timeout (3.2 s) after STOP to prove zero unintended reset
        time.sleep(3.2)
        out_p5_crc = run("p5ctl crc test", 0.8)
        out_p5_uart1 = run("p5ctl uart1 loopback", 1.2)
        out_p5_lpit1 = run("timer -d /dev/timer1", 1.5)
        out_p5_timers = run("p5ctl timers", 1.5)

        # Non-destructive RTC monotonic check (preserves retained VBAT time & active alarms)
        out_rtc_t1 = run("p5ctl rtc get", 0.5)
        t_rtc_start = time.monotonic()
        snap1 = parse_rtc_get_snapshot(out_rtc_t1)
        time.sleep(1.3)
        out_rtc_t2 = run("p5ctl rtc get", 0.5)
        snap2 = parse_rtc_get_snapshot(out_rtc_t2)

        if args.test_rtc_write:
            rtc_write_ok, rtc_write_info = run_optin_rtc_write_test(
                run, time.monotonic, snap1, snap2, t_rtc_start
            )
            if not rtc_write_info.get("preflight_ok"):
                transcript.append(
                    f"### RTC WRITE ABORTED: {rtc_write_info.get('restore_error')}; zero mutation issued\n"
                )

        out_free = run("free", 0.6)
        time.sleep(1.0)
        out_up2 = run("cat /proc/uptime", 0.5)

    raw_log = "\n".join(transcript)
    print(raw_log)
    if args.log:
        args.log.parent.mkdir(parents=True, exist_ok=True)
        args.log.write_text(raw_log, encoding="utf-8")

    # Parse measurements
    m_acc = re.search(
        r"x:([+-]?\d+\.\d+),y:([+-]?\d+\.\d+),z:([+-]?\d+\.\d+),temperature:([+-]?\d+\.\d+)",
        out_accel,
    )
    accel_ok = False
    accel_mag = 0.0
    if m_acc:
        ax, ay, az, temp = map(float, m_acc.groups())
        accel_mag = math.sqrt(ax * ax + ay * ay + az * az)
        accel_ok = (7.0 <= accel_mag <= 13.0) and (5.0 <= temp <= 65.0)

    m_light = re.search(r"light:([+-]?\d+\.\d+)", out_light)
    light_ok = (m_light is not None) and (float(m_light.group(1)) >= 0.0) and ("received Message:1/1" in out_light)

    timer0_ok, timer0_sigs = check_single_timer_output(out_timer0)
    timer1_ok, timer1_sigs = check_single_timer_output(out_p5_lpit1)
    timers_coex_ok = (
        ("p5ctl timers OK: simultaneous" in out_p5_timers) and
        ("p5ctl timers SUMMARY: failed=0" in out_p5_timers)
    )

    r_ep1, r_set1 = snap1 if snap1 is not None else (-1, -1)
    r_ep2, r_set2 = snap2 if snap2 is not None else (-1, -1)
    # If RTC was previously set (set=1), verify monotonic ticking; if cold
    # uninitialized (set=0), verify non-destructive read without mutating VBAT.
    rtc_ok = ((r_set1 == 1 and r_set2 == 1 and r_ep2 >= r_ep1 + 1) or
              (r_set1 == 0 and r_set2 == 0 and r_ep1 == 0 and r_ep2 == 0))
    if args.test_rtc_write:
        rtc_ok = rtc_ok and rtc_write_ok

    m_free = re.search(r"\b(\d+)\s+(\d+)\s+(\d+)\s+\d+\s+\d+\s+\d+\s+\d+\s+Umem", out_free)
    free_bytes = int(m_free.group(3)) if m_free else 0

    t1 = parse_proc_uptime_seconds(out_up1)
    t2 = parse_proc_uptime_seconds(out_up2)
    uptime_delta = (t2 - t1) if (t1 >= 0.0 and t2 >= 0.0) else -1.0
    no_boot_banner = "NuttShell (NSH)" not in raw_log

    checks = [
        ("NSH prompt (openvela>)", "openvela>" in out_prompt or "openvela>" in out_uname),
        ("uname reports NuttX on frdm-mcxw72", ("NuttX" in out_uname) and ("frdm-mcxw72" in out_uname)),
        ("/dev nodes registered (mtd0, timer0, timer1, pwm0, watchdog0, rtc0, ttyS1, userleds, buttons, i2c1, uorb)",
         all(k in out_dev for k in ("mtd0", "timer0", "timer1", "pwm0", "watchdog0", "rtc0", "ttyS1", "userleds", "buttons", "i2c1", "uorb"))),
        ("/dev/uorb sensors registered (sensor_accel0, sensor_light0)",
         ("sensor_accel0" in out_uorb) and ("sensor_light0" in out_uorb)),
        ("LPI2C1 100 kHz scan detects real FXLS8964AF @ 0x19",
         bool(re.search(r"(?m)^10:.*\b19\b", out_i2c))),
        (f"uORB sensor_accel0 valid 1g vector (|a|={accel_mag:.2f} m/s^2)", accel_ok),
        ("uORB sensor_light0 valid LPADC0 lux reading", light_ok),
        (f"LPTMR0 /dev/timer0 post-start active countdown & interrupts (nsignals={timer0_sigs}, Finished)", timer0_ok),
        ("FlexCAN0 can0 UP -> DOWN -> UP lifecycle",
         ("ifup can0...OK" in out_can_up1) and
         bool(re.search(r"can0.*(?:UP|RUNNING)\s+mtu\s+16", out_if_up1)) and
         ("ifdown can0...OK" in out_can_down) and
         bool(re.search(r"can0.*DOWN\s+mtu\s+16", out_if_down)) and
         ("ifup can0...OK" in out_can_up2) and
         bool(re.search(r"can0.*(?:UP|RUNNING)\s+mtu\s+16", out_if_up2))),
        ("FlexCAN0 Phase 4A.1 4-rate bitrate ioctl (500->EBUSY/EINVAL/u16-ovf->125->250->1000@87%->500)",
         ("can0 bitrate=500 samplep=75" in out_can_get0) and
         ("errno=16" in out_can_busy) and
         ("errno=22" in out_can_inv) and
         ("errno=22" in out_can_ovf) and
         ("canctl set OK: can0 bitrate=125" in out_can_125) and
         ("ifup can0...OK" in out_can_up125) and
         ("can0 bitrate=125 samplep=75" in out_can_get125) and
         ("ifdown can0...OK" in out_can_down125) and
         ("canctl set OK: can0 bitrate=250" in out_can_250) and
         ("ifup can0...OK" in out_can_up250) and
         ("can0 bitrate=250 samplep=75" in out_can_get250) and
         ("ifdown can0...OK" in out_can_down250) and
         ("canctl set OK: can0 bitrate=1000" in out_can_1000) and
         ("ifup can0...OK" in out_can_up1000) and
         ("can0 bitrate=1000 samplep=87" in out_can_get1000) and
         ("ifdown can0...OK" in out_can_down1000) and
         ("canctl set OK: can0 bitrate=500" in out_can_500)),
        ("TPM0 Phase 4B.1 RGB PWM (/dev/pwm0 selftest + M-01 concurrency race + RGB ramp)",
         ("pwmctl test SUMMARY: failed=0" in out_pwm_test) and
         ("freq=0 rejected EINVAL" in out_pwm_test) and
         ("ch=4 rejected EINVAL" in out_pwm_test) and
         ("userleds SETALL issued (D14 ON, D13 isolated)" in out_pwm_test) and
         bool(re.search(r"pwmctl race SUMMARY: cycles=20 d14_ops=[1-9]\d* d14_during_pwm=[1-9]\d* d13_glitches=0", out_pwm_race)) and
         ("pwmctl RAMP OK freq=1000 steps=3" in out_pwm_ramp)),
        ("WDOG0 Phase 4B.2 watchdog (/dev/watchdog0 stopped at boot, keepalive + clean stop + >2x obs)",
         ("watchdog0 active=0" in out_wdog_st) and
         ("timeout=0 rejected EINVAL" in out_wdog_test) and
         ("timeout=999999 rejected EINVAL" in out_wdog_test) and
         ("sustained 6 keepalives" in out_wdog_test) and
         ("stopped cleanly" in out_wdog_test) and
         ("wdogctl test SUMMARY: failed=0" in out_wdog_test)),
        ("CRC0 Phase 5 hardware CRC engine (IEEE 0xCBF43926, CCITT 0x29B1, MODBUS 0x4B37, 256B, EINVAL)",
         ("CRC32-IEEE KAT=0xcbf43926" in out_p5_crc) and
         ("CRC16-CCITT KAT=0x29b1" in out_p5_crc) and
         ("CRC16-MODBUS KAT=0x4b37" in out_p5_crc) and
         ("p5ctl crc SUMMARY: failed=0" in out_p5_crc)),
        ("LPUART0 Phase 5 /dev/ttyS1 (neg controls + genuine 921600<->115200 HW BAUD + 47B hardware loopback)",
         ("baud=2600000 rejected EINVAL (hw unchanged)" in out_p5_uart1) and
         ("baud=2601623 rejected EINVAL (hw unchanged)" in out_p5_uart1) and
         ("PARENB rejected EINVAL (hw unchanged)" in out_p5_uart1) and
         ("CS7 rejected EINVAL (hw unchanged)" in out_p5_uart1) and
         ("termios 921600 raw reconfigured hw_baud=0x19000004" in out_p5_uart1) and
         ("termios 115200 raw configured hw_baud=0x10000031" in out_p5_uart1) and
         ("mode=loopback echoed 47/47 bytes exact" in out_p5_uart1) and
         ("p5ctl uart1 SUMMARY: mode=loopback failed=0" in out_p5_uart1)),
        (f"LPIT0 Phase 5 /dev/timer1 post-start active countdown & simultaneous timer0+timer1 coexistence (nsignals={timer1_sigs})",
         timer1_ok and timers_coex_ok),
        (f"RTC Phase 5 /dev/rtc0 ({'opt-in set/alarm+restore' if args.test_rtc_write else 'non-destructive monotonic tick'} {r_ep1}->{r_ep2})",
         rtc_ok),
        (f"Heap healthy (free={free_bytes} B > 180000 B)", free_bytes > 180000),
        (f"No WDOG0 reset (monotonic /proc/uptime {t1:.2f}s -> {t2:.2f}s, delta={uptime_delta:.2f}s >= 5.0s)",
         (uptime_delta >= 5.0) and (t2 > t1) and no_boot_banner),
    ]

    print("\n=== REAL-HARDWARE VERIFICATION SUMMARY ===")
    failed = 0
    for name, ok in checks:
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}")
        if not ok:
            failed += 1

    if failed:
        print(f"\nFAILED: {failed}/{len(checks)} hardware checks failed")
        return 1

    print(f"\nALL {len(checks)}/{len(checks)} REAL-HARDWARE CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
