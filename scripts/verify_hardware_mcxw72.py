#!/usr/bin/env python3
"""Reproducible real-hardware smoke & regression test for FRDM-MCXW72 openvela.

Connects to the board's MCU-Link VCOM serial console (115200 8N1) and verifies:
  1. NSH prompt & uname -a (frdm-mcxw72)
  2. All /dev nodes (mtd0, timer0, userleds, buttons, i2c1, uorb/*)
  3. LPI2C1 100 kHz scan detecting real FXLS8964AF @ 0x19
  4. uORB sensor_accel0 (real gravity magnitude ~9.8 m/s^2) and sensor_light0 (LPADC0)
  5. LPTMR0 32.768 kHz hardware timer (/dev/timer0) interrupt callbacks & Finished
  6. FlexCAN0 SocketCAN can0 lifecycle (UP -> DOWN -> UP via ifup/ifdown/ifconfig)
  7. Free heap > 180 KB
  8. 5-second continuous stability (no WDOG0 reset, monotonic uptime)

Non-destructive: NEVER formats /dev/mtd0 and NEVER touches NBU flash @ 0x48800000.
"""

import argparse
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


def main() -> int:
    ap = argparse.ArgumentParser(description="FRDM-MCXW72 real-hardware verification")
    ap.add_argument("--port", default=find_default_port(), help="VCOM serial port")
    ap.add_argument("--baud", type=int, default=115200, help="Baud rate (default 115200)")
    ap.add_argument("--log", type=Path, default=None, help="Optional path to save raw transcript")
    args = ap.parse_args()

    if not args.port:
        print("ERROR: No /dev/cu.usbmodem* serial port found. Pass --port explicitly.", file=sys.stderr)
        return 2

    transcript = []

    def run(cmd: str, wait_s: float = 0.6) -> str:
        out = send_cmd(ser, cmd, wait_s)
        transcript.append(f"### CMD: {cmd}\n{out.strip()}\n")
        return out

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
        out_timer = run("timer -d /dev/timer0", 1.5)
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
        out_p5_uart1 = run("p5ctl uart1 loopback", 1.0)
        out_p5_lpit = run("timer -d /dev/timer1", 1.5)
        out_p5_rtc_set = run("p5ctl rtc set 1767225600", 0.5)
        out_p5_rtc_alarm = run("p5ctl rtc alarm 2", 3.5)
        out_p5_rtc_get = run("p5ctl rtc get", 0.5)
        out_free = run("free", 0.6)

        # Wait so total elapsed between /proc/uptime samples is >= 5s (verifies WDOG0 disabled)
        time.sleep(1.5)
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

    timer_samples = re.findall(r"timeleft:\s*(\d+)\s+nsignals:\s*(\d+)", out_timer)
    max_signals = max((int(ns) for _, ns in timer_samples), default=0)
    timer_ok = ("Finished" in out_timer) and (max_signals >= 3)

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
        (f"LPTMR0 /dev/timer0 interrupts fired (nsignals={max_signals}, Finished)", timer_ok),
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
        ("LPUART0 Phase 5 /dev/ttyS1 (termios 115200 + 47B hardware loopback exact echo)",
         ("termios 115200 raw configured" in out_p5_uart1) and
         ("mode=loopback echoed 47/47 bytes exact" in out_p5_uart1) and
         ("p5ctl uart1 SUMMARY: mode=loopback failed=0" in out_p5_uart1)),
        ("LPIT0 Phase 5 /dev/timer1 (48 MHz IRQ 36 periodic interrupts >= 3 & Finished)",
         ("Finished" in out_p5_lpit) and
         (max((int(ns) for _, ns in re.findall(r"timeleft:\s*(\d+)\s+nsignals:\s*(\d+)", out_p5_lpit)), default=0) >= 3)),
        ("RTC Phase 5 /dev/rtc0 (32.768 kHz set/tick + reltime=0 EINVAL + cancel + IRQ 32 alarm fired=1)",
         ("p5ctl rtc set OK epoch=1767225600" in out_p5_rtc_set) and
         ("fired=1" in out_p5_rtc_alarm) and
         ("p5ctl rtc alarm SUMMARY: failed=0" in out_p5_rtc_alarm) and
         bool(re.search(r"rtc0 epoch=176722560[2-9]", out_p5_rtc_get))),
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
