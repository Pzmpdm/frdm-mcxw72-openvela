#!/usr/bin/env python3
"""Host-only regression tests for the FRDM-MCXW72 openvela MCP server.

Requires NO physical board, J-Link probe, or serial port.
Verifies every rejected hardware operation fails BEFORE launching J-Link or
opening a serial port.
"""

from __future__ import annotations

import json
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

SERVER_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(SERVER_DIR))

import server as mcp_srv  # noqa: E402


class TestMcpProtocolAndValidation(unittest.TestCase):
    def setUp(self) -> None:
        self._orig_hw = mcp_srv.HARDWARE_ENABLED
        mcp_srv.HARDWARE_ENABLED = False

    def tearDown(self) -> None:
        mcp_srv.HARDWARE_ENABLED = self._orig_hw

    def test_initialize_negotiates_supported_version(self) -> None:
        resp = mcp_srv.handle_request({
            "jsonrpc": "2.0", "id": 1, "method": "initialize",
            "params": {"protocolVersion": "2024-11-05"},
        })
        self.assertEqual(resp["result"]["protocolVersion"], "2024-11-05")

        resp2 = mcp_srv.handle_request({
            "jsonrpc": "2.0", "id": 2, "method": "initialize",
            "params": {"protocolVersion": "9999-01-01"},
        })
        self.assertIn(resp2["result"]["protocolVersion"], mcp_srv.SUPPORTED_PROTOCOL_VERSIONS)

    def test_invalid_request_shapes_return_jsonrpc_errors(self) -> None:
        for bad in ([], "hello", {"id": 1}, {"jsonrpc": "2.0", "id": 2, "method": 123}):
            resp = mcp_srv.handle_request(bad)
            self.assertIn("error", resp)
            self.assertEqual(resp["error"]["code"], -32600)

    def test_unknown_argument_and_bool_as_int_rejected(self) -> None:
        resp = mcp_srv.handle_request({
            "jsonrpc": "2.0", "id": 3, "method": "tools/call",
            "params": {"name": "repo_status", "arguments": {"extra": 1}},
        })
        self.assertEqual(resp["error"]["code"], -32602)

        resp2 = mcp_srv.handle_request({
            "jsonrpc": "2.0", "id": 4, "method": "tools/call",
            "params": {
                "name": "jlink_read_mem",
                "arguments": {"serial_no": "1063531518", "address": "0x4001F000", "words": True},
            },
        })
        self.assertEqual(resp2["error"]["code"], -32602)

    def test_hardware_tools_hidden_and_blocked_by_default(self) -> None:
        lst = mcp_srv.handle_request({"jsonrpc": "2.0", "id": 5, "method": "tools/list"})
        names = {t["name"] for t in lst["result"]["tools"]}
        self.assertEqual(names, {"repo_status", "build_firmware", "run_renode_suite", "inspect_elf"})

        with mock.patch.object(mcp_srv, "_run_cmd") as m_run:
            resp = mcp_srv.handle_request({
                "jsonrpc": "2.0", "id": 6, "method": "tools/call",
                "params": {"name": "jlink_safe_flash", "arguments": {"serial_no": "1063531518", "config": "full"}},
            })
            self.assertTrue(resp["result"]["isError"])
            m_run.assert_not_called()


class TestHardwareSafetyBoundaries(unittest.TestCase):
    def setUp(self) -> None:
        self._orig_hw = mcp_srv.HARDWARE_ENABLED
        mcp_srv.HARDWARE_ENABLED = True

    def tearDown(self) -> None:
        mcp_srv.HARDWARE_ENABLED = self._orig_hw

    def test_read_mem_allowlist_and_nbu_rejection(self) -> None:
        # Allowed intervals pass validation
        start, words, _ = mcp_srv._validate_read_interval("0x4001F000", 8)
        self.assertEqual((start, words), (0x4001F000, 8))
        mcp_srv._validate_read_interval("0x00000000", 64)
        mcp_srv._validate_read_interval("0x20000000", 16)

        # Forbidden NBU range, interval crossing boundary, unaligned, overflow
        for bad_addr, bad_words in [
            ("0x48800000", 4),   # NBU flash
            ("0x48800004", 1),   # NBU flash
            ("0x001FFFC0", 32),  # crosses 2 MiB CM33_0 flash end
            ("0x4001F01C", 2),   # crosses CCM32K end (0x4001F020)
            ("0x4001B000", 4),   # WDOG1 (BusFault on silicon)
            ("0x4001F002", 1),   # unaligned
            ("0xFFFFFFFC", 4),   # 32-bit overflow
        ]:
            with mock.patch.object(mcp_srv, "_run_cmd") as m_run:
                with self.assertRaises(ValueError, msg=f"Should reject {bad_addr} x {bad_words}"):
                    mcp_srv.tool_jlink_read_mem({
                        "serial_no": "1063531518",
                        "address": bad_addr,
                        "words": bad_words,
                    })
                m_run.assert_not_called()

    def test_serial_no_validation_blocks_before_jlink(self) -> None:
        for bad_sn in ("", "abc123", "1063531518;rm", "12345"):
            with mock.patch.object(mcp_srv, "_run_cmd") as m_run:
                with self.assertRaises(ValueError):
                    mcp_srv.tool_jlink_probe_status({"serial_no": bad_sn})
                m_run.assert_not_called()

    def test_safe_flash_rejects_symlink_oversized_and_elf_mismatch(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = pathlib.Path(td)
            out = root / "out" / "frdm_mcxw72_full"
            out.mkdir(parents=True)
            real_bin = root / "evil.bin"
            real_bin.write_bytes(b"\x00" * 64)
            (out / "nuttx").write_bytes(b"\x7fELF")
            (out / "nuttx.bin").symlink_to(real_bin)

            with mock.patch.object(mcp_srv, "REPO_ROOT", root), \
                 mock.patch.object(mcp_srv, "_run_cmd") as m_run:
                with self.assertRaises(ValueError):
                    mcp_srv.tool_jlink_safe_flash({"serial_no": "1063531518", "config": "full"})
                m_run.assert_not_called()

            # Replace with regular oversized binary + mocked matching ELF
            (out / "nuttx.bin").unlink()
            (out / "nuttx.bin").write_bytes(b"\xAA" * (mcp_srv.MAX_CM33_FLASH_BYTES + 4))
            with mock.patch.object(mcp_srv, "REPO_ROOT", root), \
                 mock.patch.object(mcp_srv, "_verify_elf_bin_match", return_value={"ok": True}), \
                 mock.patch.object(mcp_srv, "_run_cmd") as m_run:
                with self.assertRaises(ValueError):
                    mcp_srv.tool_jlink_safe_flash({"serial_no": "1063531518", "config": "full"})
                m_run.assert_not_called()

            # Mismatched ELF/BIN rejected before J-Link launch
            (out / "nuttx.bin").write_bytes(b"\xAA" * 64)
            with mock.patch.object(mcp_srv, "REPO_ROOT", root), \
                 mock.patch.object(
                     mcp_srv,
                     "_verify_elf_bin_match",
                     return_value={"ok": False, "bin_sha256": "aaa", "objcopy_sha256": "bbb"},
                 ), \
                 mock.patch.object(mcp_srv, "_run_cmd") as m_run:
                with self.assertRaises(RuntimeError):
                    mcp_srv.tool_jlink_safe_flash({"serial_no": "1063531518", "config": "full"})
                m_run.assert_not_called()

    def test_safe_flash_reports_failure_honestly(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = pathlib.Path(td)
            out = root / "out" / "frdm_mcxw72_full"
            out.mkdir(parents=True)
            (out / "nuttx").write_bytes(b"\x7fELF")
            (out / "nuttx.bin").write_bytes(b"\x11" * 128)
            fake_fail = {"returncode": 1, "stdout": "ERROR: flash failed", "stderr": "err"}
            with mock.patch.object(mcp_srv, "REPO_ROOT", root), \
                 mock.patch.object(mcp_srv, "_verify_elf_bin_match", return_value={"ok": True}), \
                 mock.patch.object(mcp_srv, "_run_jlink_script", return_value=fake_fail):
                res = mcp_srv.tool_jlink_safe_flash({"serial_no": "1063531518", "config": "full", "clear_fpb": True})
                self.assertFalse(res["ok"])
                self.assertFalse(res["application_readback_verified"])
                self.assertFalse(res["fpb_clear_verified"])
                self.assertFalse(res["nbu_access_requested"])
                self.assertNotIn("nbu_preserved", res)

    def test_probe_status_rejects_incomplete_transcript(self) -> None:
        incomplete = {"returncode": 0, "stdout": "VTref=3.300V\nPC = 00000100\n", "stderr": ""}
        with mock.patch.object(mcp_srv, "_run_jlink_script", return_value=incomplete):
            res = mcp_srv.tool_jlink_probe_status({"serial_no": "1063531518"})
            self.assertFalse(res["ok"])
            self.assertIsNone(res["fault_regs"])
            self.assertIsNone(res["stale_fpb_breakpoints"])

    def test_hardware_verify_rejects_ambiguous_ports(self) -> None:
        with mock.patch.object(mcp_srv.glob, "glob", return_value=["/dev/cu.usbmodem1", "/dev/cu.usbmodem2"]), \
             mock.patch.object(mcp_srv, "_run_cmd") as m_run:
            with self.assertRaises(ValueError):
                mcp_srv.tool_hardware_verify({})
            m_run.assert_not_called()

    def test_repo_status_fails_on_git_error(self) -> None:
        failed = subprocess.CompletedProcess(["git"], 128, "", "fatal: not a git repo")
        with mock.patch.object(mcp_srv, "_run_cmd", return_value=failed):
            with self.assertRaises(RuntimeError):
                mcp_srv.tool_repo_status({})


if __name__ == "__main__":
    unittest.main()
