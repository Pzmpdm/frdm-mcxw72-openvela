#!/usr/bin/env python3
"""Host-only unit tests for scripts/verify_hardware_mcxw72.py RTC preflight & restoration (R3-M01)."""

from __future__ import annotations

import importlib.util
import pathlib
import sys
import types
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[3]
SCRIPT_PATH = REPO_ROOT / "scripts" / "verify_hardware_mcxw72.py"


def _load_verifier():
    # Allow host unittest execution even when pyserial is not installed in system Python.
    stub_added = False
    if "serial" not in sys.modules:
        sys.modules["serial"] = types.ModuleType("serial")
        stub_added = True
    try:
        spec = importlib.util.spec_from_file_location("verify_hardware_mcxw72", SCRIPT_PATH)
        assert spec and spec.loader
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        return mod
    finally:
        if stub_added:
            sys.modules.pop("serial", None)


hw = _load_verifier()


class TestRtcPreflightAndRestoration(unittest.TestCase):
    def test_strict_parser_rejects_malformed_and_accepts_valid(self) -> None:
        self.assertEqual(
            hw.parse_rtc_get_snapshot(
                "openvela> \x1b[Kp5ctl rtc get\r\n"
                "rtc0 epoch=1767225602 2026-01-01 00:00:02 set=1\r\n"
                "openvela> \x1b[K\r\n"
            ),
            (1767225602, 1),
        )
        self.assertEqual(
            hw.parse_rtc_get_snapshot("rtc0 epoch=0 1970-01-01 00:00:00 set=0"),
            (0, 0),
        )
        # Malformed epoch token, missing fields, trailing junk, invalid set flag, empty,
        # oversized 5000-digit epoch (R7-m01), and contradictory UTC date/time (R7-M01)
        self.assertIsNone(hw.parse_rtc_get_snapshot("rtc0 epoch=123x 1970-01-01 00:02:03 set=1"))
        self.assertIsNone(hw.parse_rtc_get_snapshot("rtc0 epoch=123 set=1"))
        self.assertIsNone(hw.parse_rtc_get_snapshot("rtc0 epoch=123 1970-01-01 00:02:03 set=2"))
        self.assertIsNone(hw.parse_rtc_get_snapshot(""))
        self.assertIsNone(hw.parse_rtc_get_snapshot(f"rtc0 epoch={'9' * 5000} 2026-01-01 00:00:00 set=1"))
        self.assertIsNone(hw.parse_rtc_get_snapshot("rtc0 epoch=767225600 2026-01-01 00:00:00 set=1"))
        self.assertIsNone(hw.parse_rtc_get_snapshot("rtc0 epoch=1767225600 2026-99-99 00:00:00 set=1"))
        # Mixed valid + malformed/error/unexpected lines MUST be rejected fail-closed (R3-M01, R6-M01)
        mixed_samples = [
            "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\nrtc0 epoch=0 1970-01-01 00:00:00 set=2\n",
            "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\nrtc0 epoch=123x 1970-01-01 00:02:03 set=1\n",
            "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\np5ctl rtc get ERROR: errno=110\n",
            "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\np5ctl rtc open ERROR: errno=16\n",
            "p5ctl rtc open ERROR: errno=16\nrtc0 epoch=1002 1970-01-01 00:16:42 set=1\n",
            "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\nepoch=\n",
            "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\nepoch= 123\n",
            "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\nepoch=-1\n",
            "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\nnsh: p5ctl: command not found\n",
        ]
        for sample in mixed_samples:
            with self.subTest(sample=sample):
                self.assertIsNone(hw.parse_rtc_get_snapshot(sample))

    def test_refuses_missing_cold_malformed_and_inconsistent_snapshots(self) -> None:
        cases = [
            ("missing", None, (1002, 1)),
            ("cold", (0, 0), (0, 0)),
            ("malformed_snap1", hw.parse_rtc_get_snapshot("rtc0 epoch=123x 2026-01-01 00:00:00 set=1"), (125, 1)),
            ("mixed_valid_and_bad_set", (1000, 1), hw.parse_rtc_get_snapshot(
                "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\n"
                "rtc0 epoch=0 1970-01-01 00:00:00 set=2\n"
            )),
            ("mixed_valid_and_bad_epoch", (1000, 1), hw.parse_rtc_get_snapshot(
                "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\n"
                "rtc0 epoch=123x 1970-01-01 00:02:03 set=1\n"
            )),
            ("mixed_valid_and_error", (1000, 1), hw.parse_rtc_get_snapshot(
                "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\n"
                "p5ctl rtc get ERROR: errno=110\n"
            )),
            ("mixed_valid_and_open_error", (1000, 1), hw.parse_rtc_get_snapshot(
                "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\n"
                "p5ctl rtc open ERROR: errno=16\n"
            )),
            ("mixed_open_error_then_valid", (1000, 1), hw.parse_rtc_get_snapshot(
                "p5ctl rtc open ERROR: errno=16\n"
                "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\n"
            )),
            ("mixed_valid_and_empty_epoch", (1000, 1), hw.parse_rtc_get_snapshot(
                "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\n"
                "epoch=\n"
            )),
            ("mixed_valid_and_spaced_epoch", (1000, 1), hw.parse_rtc_get_snapshot(
                "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\n"
                "epoch= 123\n"
            )),
            ("mixed_valid_and_negative_epoch", (1000, 1), hw.parse_rtc_get_snapshot(
                "rtc0 epoch=1002 1970-01-01 00:16:42 set=1\n"
                "epoch=-1\n"
            )),
            ("contradictory_utc_timestamps",
             hw.parse_rtc_get_snapshot("rtc0 epoch=767225600 2026-01-01 00:00:00 set=1"),
             hw.parse_rtc_get_snapshot("rtc0 epoch=767225602 2026-01-01 00:00:02 set=1")),
            ("oversized_5000_digit_epoch",
             hw.parse_rtc_get_snapshot(f"rtc0 epoch={'9' * 5000} 2026-01-01 00:00:00 set=1"),
             (1002, 1)),
            ("valid_then_cold", (1000, 1), (0, 0)),
            ("non_monotonic", (1000, 1), (1000, 1)),
            ("near_int32_max", (2147483644, 1), (2147483645, 1)),
        ]
        for label, s1, s2 in cases:
            with self.subTest(case=label):
                cmds: list[str] = []
                ok, info = hw.run_optin_rtc_write_test(
                    lambda c, w=0.5: cmds.append(c) or "",
                    lambda: 10.0,
                    s1,
                    s2,
                    5.0,
                )
                self.assertFalse(ok)
                self.assertFalse(info["preflight_ok"])
                self.assertFalse(info["mutated"])
                self.assertEqual(cmds, [], f"case {label} must issue zero destructive commands")

    def test_happy_path_sets_alarms_restores_and_verifies_readback(self) -> None:
        cmds: list[str] = []
        now = [100.0]

        def run_fn(cmd: str, _w: float = 0.5) -> str:
            cmds.append(cmd)
            if cmd == "p5ctl rtc set 1767225600":
                return "p5ctl rtc set OK epoch=1767225600"
            if cmd == "p5ctl rtc alarm 2":
                now[0] += 5.0
                return (
                    "p5ctl rtc alarm OK: reltime=0 rejected EINVAL\n"
                    "p5ctl rtc alarm OK: cancel succeeded\n"
                    "p5ctl rtc alarm OK: fired=1 wait_ms=1750\n"
                    "p5ctl rtc alarm SUMMARY: failed=0"
                )
            if cmd == "p5ctl rtc get" and len(cmds) == 3:
                return "rtc0 epoch=1767225604 2026-01-01 00:00:04 set=1"
            if cmd == "p5ctl rtc set 1767226005":
                return "p5ctl rtc set OK epoch=1767226005"
            if cmd == "p5ctl rtc get":
                return "rtc0 epoch=1767226006 2026-01-01 00:06:46 set=1"
            raise AssertionError(f"unexpected cmd: {cmd}")

        ok, info = hw.run_optin_rtc_write_test(
            run_fn,
            lambda: now[0],
            (1767226000, 1),
            (1767226002, 1),
            100.0,
        )
        self.assertTrue(ok)
        self.assertTrue(info["preflight_ok"])
        self.assertTrue(info["restore_verified"])
        self.assertEqual(info["restored_target"], 1767226005)
        self.assertEqual(cmds[-2:], ["p5ctl rtc set 1767226005", "p5ctl rtc get"])

    def test_exception_path_verifies_restoration_inside_finally_and_preserves_original_error(self) -> None:
        cmds: list[str] = []

        def run_fn(cmd: str, _w: float = 0.5) -> str:
            cmds.append(cmd)
            if cmd == "p5ctl rtc set 1767225600":
                return "p5ctl rtc set OK epoch=1767225600"
            if cmd == "p5ctl rtc alarm 2":
                raise IOError("simulated serial disconnect during alarm")
            if cmd == "p5ctl rtc set 1767226006":
                return "p5ctl rtc set OK epoch=1767226006"
            if cmd == "p5ctl rtc get":
                return "rtc0 epoch=1767226006 2026-01-01 00:06:46 set=1"
            raise AssertionError(f"unexpected cmd: {cmd}")

        with self.assertRaises(IOError):
            hw.run_optin_rtc_write_test(
                run_fn,
                lambda: 106.0,
                (1767226000, 1),
                (1767226002, 1),
                100.0,
            )
        self.assertEqual(cmds[-2:], ["p5ctl rtc set 1767226006", "p5ctl rtc get"])

    def test_exception_path_reports_failed_restoration_readback_inside_finally(self) -> None:
        def run_fn(cmd: str, _w: float = 0.5) -> str:
            if cmd == "p5ctl rtc set 1767225600":
                return "p5ctl rtc set OK epoch=1767225600"
            if cmd == "p5ctl rtc alarm 2":
                raise IOError("alarm failed")
            if cmd == "p5ctl rtc set 1767226006":
                return "p5ctl rtc set OK epoch=1767226006"
            if cmd == "p5ctl rtc get":
                # Simulated stale/wrong readback after restore!
                return "rtc0 epoch=1767225604 2026-01-01 00:00:04 set=1"
            raise AssertionError(f"unexpected cmd: {cmd}")

        with self.assertRaises(RuntimeError) as ctx:
            hw.run_optin_rtc_write_test(
                run_fn,
                lambda: 106.0,
                (1767226000, 1),
                (1767226002, 1),
                100.0,
            )
        self.assertIn("restoration readback verification failed", str(ctx.exception))
        self.assertIsInstance(ctx.exception.__cause__, IOError)

    def test_restoration_readback_rejects_mixed_open_error(self) -> None:
        cmds: list[str] = []
        now = [100.0]

        def run_fn(cmd: str, _w: float = 0.5) -> str:
            cmds.append(cmd)
            if cmd == "p5ctl rtc set 1767225600":
                return "p5ctl rtc set OK epoch=1767225600"
            if cmd == "p5ctl rtc alarm 2":
                now[0] += 5.0
                return (
                    "p5ctl rtc alarm OK: reltime=0 rejected EINVAL\n"
                    "p5ctl rtc alarm OK: cancel succeeded\n"
                    "p5ctl rtc alarm OK: fired=1 wait_ms=1750\n"
                    "p5ctl rtc alarm SUMMARY: failed=0"
                )
            if cmd == "p5ctl rtc get" and len(cmds) == 3:
                return "rtc0 epoch=1767225604 2026-01-01 00:00:04 set=1"
            if cmd == "p5ctl rtc set 1767226005":
                return "p5ctl rtc set OK epoch=1767226005"
            if cmd == "p5ctl rtc get":
                return (
                    "rtc0 epoch=1767226005 2026-01-01 00:06:45 set=1\n"
                    "p5ctl rtc open ERROR: errno=16\n"
                )
            raise AssertionError(f"unexpected cmd: {cmd}")

        ok, info = hw.run_optin_rtc_write_test(
            run_fn,
            lambda: now[0],
            (1767226000, 1),
            (1767226002, 1),
            100.0,
        )
        self.assertFalse(ok)
        self.assertFalse(info["restore_verified"])

    def test_restoration_readback_rejects_contradictory_utc_timestamp(self) -> None:
        cmds: list[str] = []
        now = [100.0]

        def run_fn(cmd: str, _w: float = 0.5) -> str:
            cmds.append(cmd)
            if cmd == "p5ctl rtc set 1767225600":
                return "p5ctl rtc set OK epoch=1767225600"
            if cmd == "p5ctl rtc alarm 2":
                now[0] += 5.0
                return (
                    "p5ctl rtc alarm OK: reltime=0 rejected EINVAL\n"
                    "p5ctl rtc alarm OK: cancel succeeded\n"
                    "p5ctl rtc alarm OK: fired=1 wait_ms=1750\n"
                    "p5ctl rtc alarm SUMMARY: failed=0"
                )
            if cmd == "p5ctl rtc get" and len(cmds) == 3:
                return "rtc0 epoch=1767225604 2026-01-01 00:00:04 set=1"
            if cmd == "p5ctl rtc set 1767226005":
                return "p5ctl rtc set OK epoch=1767226005"
            if cmd == "p5ctl rtc get":
                # Contradictory date (1994 date with 2026 epoch) MUST fail verification!
                return "rtc0 epoch=1767226005 1994-04-24 22:13:27 set=1"
            raise AssertionError(f"unexpected cmd: {cmd}")

        ok, info = hw.run_optin_rtc_write_test(
            run_fn,
            lambda: now[0],
            (1767226000, 1),
            (1767226002, 1),
            100.0,
        )
        self.assertFalse(ok)
        self.assertFalse(info["restore_verified"])


if __name__ == "__main__":
    unittest.main()
