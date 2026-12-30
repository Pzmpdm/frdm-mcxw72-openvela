#!/usr/bin/env python3
"""FRDM-MCXW72 openvela MCP Server (stdio JSON-RPC 2.0, pure Python stdlib).

Offline tools (enabled by default):
  - repo_status        : verified git HEAD/upstream cleanliness, built artifact SHA-256
  - build_firmware     : build/clean nsh, sensor, full, or canfd configs via build_mcxw72.sh
  - run_renode_suite   : run Phase 1/2/3/4/4_canfd/5/all Renode suites with private temp HOME
  - inspect_elf        : size, addr2line, binary string lookup, ELF-to-BIN byte equality

Hardware tools (opt-in via --enable-hardware or MCXW72_ENABLE_HARDWARE=1):
  - jlink_probe_status : intrusive SWD halt+inspect of core/fault regs & FPB COMP0..7
  - jlink_clear_fpb    : clear Cortex-M33 FPB COMP0..7 with readback verification
  - jlink_read_mem     : allowlisted read-only aligned 32-bit CM33_0 memory/register read
  - jlink_safe_flash   : NBU-safe CM33_0 flash (canonical path + ELF/BIN verify + <= 2 MiB)
  - hardware_verify    : non-destructive real-hardware verification over MCU-Link VCOM

Hard safety invariants:
  - Positive CM33_0 memory allowlist; NBU (0x48800000+) and unapproved MMIO are rejected
    BEFORE launching J-Link.
  - Zero shell=True invocations; process-group timeout termination; strict JSON-RPC &
    tool-argument schema validation before dispatch.
"""

from __future__ import annotations

import argparse
import glob
import hashlib
import json
import os
import pathlib
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
from typing import Any, Callable, Dict, List, Optional, Tuple

MAX_MCP_MESSAGE_BYTES = 1 * 1024 * 1024
MAX_CM33_FLASH_BYTES = 2 * 1024 * 1024  # 2 MiB @ 0x00000000..0x001FFFFF
ALLOWED_CONFIGS = ("nsh", "sensor", "full", "canfd")
ALLOWED_BUILD_ACTIONS = ("build", "clean")
ALLOWED_PHASES = ("1", "2", "3", "4", "4_canfd", "5", "all")
SUPPORTED_PROTOCOL_VERSIONS = ("2025-06-18", "2025-03-26", "2024-11-05")
DEFAULT_JLINK_DEVICE = "MCXW727C_M33_0"
DEFAULT_JLINK_SPEED = "4000"

# Positive read-only allowlist of CM33_0 address intervals [start, end_exclusive).
# Explicitly excludes NBU flash/RAM (0x48800000+) and unapproved side-effecting MMIO.
ALLOWED_READ_RANGES: Tuple[Tuple[int, int, str], ...] = (
    (0x00000000, 0x00200000, "CM33_0 Flash (2 MiB)"),
    (0x20000000, 0x2003A000, "CM33_0 STCM SRAM (232 KiB)"),
    (0x4001A000, 0x4001A010, "WDOG0 control/status"),
    (0x4001C000, 0x4001C500, "MRCC0 clock control"),
    (0x4001E000, 0x4001E400, "SCG0 clock status"),
    (0x4001F000, 0x4001F020, "CCM32K 32 kHz oscillator control/status"),
    (0x40023000, 0x40023010, "CRC0 hardware CRC engine"),
    (0x4002C000, 0x4002C040, "RTC 32.768 kHz real-time clock"),
    (0x4002D000, 0x4002D010, "LPTMR0 timer registers"),
    (0x4002F000, 0x4002F060, "LPIT0 periodic interrupt timer"),
    (0x40031000, 0x40031088, "TPM0 3-channel RGB PWM registers"),
    (0x4003B000, 0x4003B054, "FlexCAN0 control/timing/mask/flag registers"),
    (0x4003BC00, 0x4003BC20, "FlexCAN0 CAN-FD FDCTRL/FDCBT registers"),
    (0xE0002000, 0xE0002028, "Cortex-M33 FPB control & COMP0..7"),
    (0xE000ED00, 0xE000ED40, "Cortex-M33 SCB CPUID/CFSR/HFSR/DFSR/MMFAR"),
    (0xE000EDF0, 0xE000EE00, "Cortex-M33 CoreDebug DHCSR/DEMCR"),
)

_RENODE_LOCK = threading.Lock()


def _resolve_repo_root() -> pathlib.Path:
    default_root = pathlib.Path(__file__).resolve().parent.parent.parent
    raw = os.environ.get("MCXW72_REPO_ROOT")
    if not raw:
        return default_root
    cand = pathlib.Path(raw).resolve()
    if not (cand / "vendor" / "nxp" / "chips" / "mcxw72").is_dir():
        raise ValueError(f"MCXW72_REPO_ROOT does not point to a valid FRDM-MCXW72 repo: {cand}")
    return cand


REPO_ROOT = _resolve_repo_root()
HARDWARE_ENABLED = os.environ.get("MCXW72_ENABLE_HARDWARE", "0") == "1"


def _run_cmd(
    argv: List[str],
    *,
    cwd: Optional[pathlib.Path] = None,
    env: Optional[Dict[str, str]] = None,
    timeout: int = 180,
) -> subprocess.CompletedProcess[str]:
    proc = subprocess.Popen(
        argv,
        cwd=str(cwd or REPO_ROOT),
        env=env,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        start_new_session=True,
    )
    try:
        stdout, stderr = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        stdout, stderr = proc.communicate()
        raise TimeoutError(f"Command timed out after {timeout}s: {' '.join(argv[:3])}")
    return subprocess.CompletedProcess(argv, proc.returncode, stdout, stderr)


def _sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def _assert_no_symlinks_under(base: pathlib.Path, target: pathlib.Path) -> pathlib.Path:
    """Ensure every path component from base down to target is a real non-symlink inside base."""
    base_real = base.resolve()
    rel = target.relative_to(base)
    cur = base
    if cur.is_symlink():
        raise ValueError(f"Refusing symlink repository root: {cur}")
    for part in rel.parts:
        cur = cur / part
        if cur.is_symlink():
            raise ValueError(f"Refusing symlink path component: {cur}")
    resolved = target.resolve()
    try:
        resolved.relative_to(base_real)
    except ValueError as exc:
        raise ValueError(f"Path escapes repository root: {resolved}") from exc
    return resolved


def _validate_serial_no(serial_no: Any, *, required: bool) -> Optional[str]:
    if serial_no is None or serial_no == "":
        if required:
            raise ValueError("Explicit J-Link 'serial_no' (6..16 digits) is required for hardware operations")
        return None
    if not isinstance(serial_no, str) or not re.fullmatch(r"[0-9]{6,16}", serial_no):
        raise ValueError(f"Invalid J-Link serial_no (must be 6..16 digits): {serial_no!r}")
    return serial_no


def _validate_read_interval(raw_addr: Any, words: Any) -> Tuple[int, int, str]:
    if not isinstance(raw_addr, str) or not re.fullmatch(r"0[xX][0-9a-fA-F]{1,8}", raw_addr):
        raise ValueError(f"address must be a 32-bit hex string like '0x4001F000', got {raw_addr!r}")
    if isinstance(words, bool) or not isinstance(words, int) or words < 1 or words > 64:
        raise ValueError(f"words must be an integer in 1..64, got {words!r}")
    start = int(raw_addr, 16)
    if (start & 0x3) != 0:
        raise ValueError(f"address must be 32-bit word-aligned: {raw_addr!r}")
    end = start + (words * 4)
    if end > 0x100000000:
        raise ValueError("Read interval overflows 32-bit address space")
    for lo, hi, label in ALLOWED_READ_RANGES:
        if start >= lo and end <= hi:
            return start, words, label
    raise ValueError(
        f"Address range [0x{start:08X}, 0x{end:08X}) is outside the approved CM33_0 read-only allowlist"
    )


def _require_hardware_enabled() -> None:
    if not HARDWARE_ENABLED:
        raise PermissionError(
            "Hardware tools are disabled by default. Start server with --enable-hardware "
            "or MCXW72_ENABLE_HARDWARE=1 to allow J-Link / serial hardware operations."
        )


def _run_jlink_script(script: str, serial_no: str, timeout: int = 60) -> Dict[str, Any]:
    _require_hardware_enabled()
    sn = _validate_serial_no(serial_no, required=True)
    jlink_exe = shutil.which("JLinkExe") or "/usr/local/bin/JLinkExe"
    if not pathlib.Path(jlink_exe).is_file():
        raise FileNotFoundError("JLinkExe not found in PATH or /usr/local/bin/JLinkExe")

    tmp_dir = pathlib.Path(tempfile.mkdtemp(prefix="mcxw72_jl_"))
    os.chmod(tmp_dir, 0o700)
    cmd_file = tmp_dir / "cmd.jlink"
    try:
        cmd_file.write_text(script, encoding="utf-8")
        argv = [
            jlink_exe,
            "-NoGui", "1",
            "-ExitOnError", "1",
            "-AutoConnect", "1",
            "-SelectEmuBySN", sn,
            "-device", DEFAULT_JLINK_DEVICE,
            "-if", "SWD",
            "-speed", DEFAULT_JLINK_SPEED,
            "-CommandFile", str(cmd_file),
        ]
        proc = _run_cmd(argv, timeout=timeout)
        return {
            "returncode": proc.returncode,
            "stdout": proc.stdout,
            "stderr": proc.stderr,
        }
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)


def _verify_elf_bin_match(config: str) -> Dict[str, Any]:
    out_dir = REPO_ROOT / "out" / f"frdm_mcxw72_{config}"
    elf_p = _assert_no_symlinks_under(REPO_ROOT, out_dir / "nuttx")
    bin_p = _assert_no_symlinks_under(REPO_ROOT, out_dir / "nuttx.bin")
    if not elf_p.is_file():
        raise FileNotFoundError(f"ELF not found: {elf_p}")
    if not bin_p.is_file():
        raise FileNotFoundError(f"BIN not found: {bin_p}")

    tmp_dir = pathlib.Path(tempfile.mkdtemp(prefix="mcxw72_objcopy_"))
    os.chmod(tmp_dir, 0o700)
    tmp_bin = tmp_dir / "regen.bin"
    try:
        proc = _run_cmd(["arm-none-eabi-objcopy", "-O", "binary", str(elf_p), str(tmp_bin)], timeout=60)
        if proc.returncode != 0:
            raise RuntimeError(f"arm-none-eabi-objcopy failed (rc={proc.returncode}): {proc.stderr.strip()}")
        orig_sha = _sha256_file(bin_p)
        regen_sha = _sha256_file(tmp_bin)
        return {
            "ok": orig_sha == regen_sha,
            "size_bytes": bin_p.stat().st_size,
            "bin_sha256": orig_sha,
            "objcopy_sha256": regen_sha,
            "byte_identical": orig_sha == regen_sha,
        }
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)


def _git_checked(argv: List[str]) -> str:
    proc = _run_cmd(argv, timeout=30)
    if proc.returncode != 0:
        raise RuntimeError(f"git command failed (rc={proc.returncode}): {' '.join(argv)}: {proc.stderr.strip()}")
    return proc.stdout


# ---------------------------------------------------------------------------
# Tool Implementations
# ---------------------------------------------------------------------------

def tool_repo_status(_args: Dict[str, Any]) -> Dict[str, Any]:
    root_top = pathlib.Path(_git_checked(["git", "rev-parse", "--show-toplevel"]).strip()).resolve()
    if root_top != REPO_ROOT.resolve():
        raise RuntimeError(f"Unexpected root git toplevel: {root_top}")

    nuttx_top = pathlib.Path(_git_checked(["git", "-C", "nuttx", "rev-parse", "--show-toplevel"]).strip()).resolve()
    apps_top = pathlib.Path(_git_checked(["git", "-C", "apps", "rev-parse", "--show-toplevel"]).strip()).resolve()
    if nuttx_top != (REPO_ROOT / "nuttx").resolve():
        raise RuntimeError(f"nuttx/ is not a standalone git checkout (toplevel={nuttx_top})")
    if apps_top != (REPO_ROOT / "apps").resolve():
        raise RuntimeError(f"apps/ is not a standalone git checkout (toplevel={apps_top})")

    head = _git_checked(["git", "rev-parse", "--short", "HEAD"]).strip()
    branch = _git_checked(["git", "rev-parse", "--abbrev-ref", "HEAD"]).strip()
    nuttx_head = _git_checked(["git", "-C", "nuttx", "rev-parse", "--short", "HEAD"]).strip()
    apps_head = _git_checked(["git", "-C", "apps", "rev-parse", "--short", "HEAD"]).strip()
    root_dirty = _git_checked(["git", "status", "--short"]).splitlines()
    nuttx_dirty = _git_checked(["git", "-C", "nuttx", "status", "--short"]).splitlines()
    apps_dirty = _git_checked(["git", "-C", "apps", "status", "--short"]).splitlines()

    artifacts: Dict[str, Any] = {}
    for cfg in ALLOWED_CONFIGS:
        bin_p = REPO_ROOT / "out" / f"frdm_mcxw72_{cfg}" / "nuttx.bin"
        elf_p = REPO_ROOT / "out" / f"frdm_mcxw72_{cfg}" / "nuttx"
        if bin_p.is_file() and not bin_p.is_symlink():
            artifacts[cfg] = {
                "bin": str(bin_p),
                "elf": str(elf_p) if elf_p.is_file() else None,
                "size_bytes": bin_p.stat().st_size,
                "sha256": _sha256_file(bin_p),
            }
        else:
            artifacts[cfg] = {"built": False}

    return {
        "ok": True,
        "repo_root": str(REPO_ROOT),
        "hardware_tools_enabled": HARDWARE_ENABLED,
        "branch": branch,
        "head": head,
        "root_clean": len(root_dirty) == 0,
        "root_status": root_dirty,
        "upstream_nuttx_head": nuttx_head,
        "upstream_nuttx_clean": len(nuttx_dirty) == 0,
        "upstream_apps_head": apps_head,
        "upstream_apps_clean": len(apps_dirty) == 0,
        "artifacts": artifacts,
    }


def tool_build_firmware(args: Dict[str, Any]) -> Dict[str, Any]:
    config = args.get("config", "full")
    action = args.get("action", "build")
    proc = _run_cmd(["./scripts/build_mcxw72.sh", config, action], timeout=300)
    res: Dict[str, Any] = {
        "config": config,
        "action": action,
        "ok": proc.returncode == 0,
        "returncode": proc.returncode,
        "stdout_tail": proc.stdout[-3000:],
        "stderr_tail": proc.stderr[-1500:],
    }
    if action == "build" and proc.returncode == 0:
        bin_p = REPO_ROOT / "out" / f"frdm_mcxw72_{config}" / "nuttx.bin"
        if bin_p.is_file() and not bin_p.is_symlink():
            res["bin_size_bytes"] = bin_p.stat().st_size
            res["bin_sha256"] = _sha256_file(bin_p)
    return res


def tool_run_renode_suite(args: Dict[str, Any]) -> Dict[str, Any]:
    phase = args.get("phase", "all")
    phases = ["1", "2", "3", "4", "4_canfd", "5"] if phase == "all" else [phase]

    results: Dict[str, Any] = {}
    all_ok = True
    with _RENODE_LOCK:
        for ph in phases:
            tmp_home = pathlib.Path(tempfile.mkdtemp(prefix=f"mcxw72_renode_p{ph}_"))
            os.chmod(tmp_home, 0o700)
            try:
                env = os.environ.copy()
                env["HOME"] = str(tmp_home)
                env["CFFIXED_USER_HOME"] = str(tmp_home)
                script = REPO_ROOT / "renode" / f"verify_openvela_phase{ph}.py"
                proc = _run_cmd(["python3", str(script)], env=env, timeout=240)
                passed = len(re.findall(r"\[PASS\]", proc.stdout))
                failed = len(re.findall(r"\[FAIL\]", proc.stdout))
                summary_lines = [
                    ln.strip()
                    for ln in proc.stdout.splitlines()
                    if any(k in ln for k in ("[PASS]", "[FAIL]", "PASSED", "FAILED"))
                ]
                ok = proc.returncode == 0
                all_ok = all_ok and ok
                results[f"phase{ph}"] = {
                    "ok": ok,
                    "returncode": proc.returncode,
                    "passed": passed,
                    "failed": failed,
                    "summary": summary_lines,
                    "stderr_tail": proc.stderr[-1000:] if not ok else "",
                }
            finally:
                shutil.rmtree(tmp_home, ignore_errors=True)

    return {"ok": all_ok, "results": results}


def tool_inspect_elf(args: Dict[str, Any]) -> Dict[str, Any]:
    config = args.get("config", "full")
    query = args.get("query", "size")

    if query == "verify_bin":
        return _verify_elf_bin_match(config)

    out_dir = REPO_ROOT / "out" / f"frdm_mcxw72_{config}"
    elf_p = _assert_no_symlinks_under(REPO_ROOT, out_dir / "nuttx")
    bin_p = _assert_no_symlinks_under(REPO_ROOT, out_dir / "nuttx.bin")
    if not elf_p.is_file():
        raise FileNotFoundError(f"ELF not found: {elf_p}")

    if query == "size":
        proc = _run_cmd(["arm-none-eabi-size", str(elf_p)], timeout=30)
        return {"ok": proc.returncode == 0, "output": proc.stdout.strip()}

    if query == "addr2line":
        addrs = args.get("addresses")
        if not isinstance(addrs, list) or not (1 <= len(addrs) <= 16):
            raise ValueError("'addresses' must be a list of 1..16 hex strings")
        clean_addrs: List[str] = []
        for a in addrs:
            if not isinstance(a, str) or not re.fullmatch(r"(0x)?[0-9a-fA-F]{1,8}", a):
                raise ValueError(f"Invalid hex address: {a!r}")
            clean_addrs.append(a)
        proc = _run_cmd(["arm-none-eabi-addr2line", "-f", "-i", "-e", str(elf_p), *clean_addrs], timeout=30)
        return {"ok": proc.returncode == 0, "output": proc.stdout.strip()}

    # strings
    pattern = args.get("pattern")
    if not isinstance(pattern, str) or not (1 <= len(pattern) <= 128):
        raise ValueError("'pattern' must be a non-empty string (<= 128 chars)")
    if not bin_p.is_file():
        raise FileNotFoundError(f"BIN not found: {bin_p}")
    found = pattern.encode("utf-8") in bin_p.read_bytes()
    return {"ok": True, "bin": str(bin_p), "pattern": pattern, "found": found}


def _parse_mem32_words(stdout: str, base_addr: int, expected_words: int) -> Optional[List[int]]:
    word_map: Dict[int, int] = {}
    for ln in stdout.splitlines():
        m = re.match(r"^\s*([0-9A-Fa-f]{8})\s*=\s*([0-9A-Fa-f ]+)\s*$", ln)
        if not m:
            continue
        row_addr = int(m.group(1), 16)
        for idx, tok in enumerate(m.group(2).split()):
            word_map[row_addr + idx * 4] = int(tok, 16)
    out: List[int] = []
    for i in range(expected_words):
        addr = base_addr + i * 4
        if addr not in word_map:
            return None
        out.append(word_map[addr])
    return out


def tool_jlink_probe_status(args: Dict[str, Any]) -> Dict[str, Any]:
    _require_hardware_enabled()
    sn = _validate_serial_no(args.get("serial_no"), required=True)
    resume_after = args.get("resume_after", True)

    # Read DHCSR before halting so caller knows whether CPU was already halted.
    script = (
        "si SWD\nspeed 4000\nconnect\n"
        "mem32 0xE000EDF0, 1\n"   # DHCSR before halt
        "h\nregs\n"
        "mem32 0xE000ED28, 4\n"   # CFSR, HFSR, DFSR, MMFAR
        "mem32 0xE0002000, 10\n"  # FP_CTRL, FP_REMAP, FP_COMP0..7
        + ("g\n" if resume_after else "")
        + "q\n"
    )
    res = _run_jlink_script(script, serial_no=sn)
    out = res["stdout"]

    dhcsr_words = _parse_mem32_words(out, 0xE000EDF0, 1)
    fault_words = _parse_mem32_words(out, 0xE000ED28, 4)
    fpb_words = _parse_mem32_words(out, 0xE0002000, 10)
    vtref = re.search(r"VTref=([0-9.]+V)", out)
    pc = re.search(r"PC\s*=\s*([0-9A-Fa-f]{8})", out)
    lr = re.search(r"R14\(LR\)\s*=\s*([0-9A-Fa-f]{8})", out)
    sp = re.search(r"SP\(R13\)\s*=\s*([0-9A-Fa-f]{8})", out)
    xpsr = re.search(r"XPSR\s*=\s*([0-9A-Fa-f]{8}:[^\n]+)", out)

    complete = all([
        res["returncode"] == 0,
        dhcsr_words is not None,
        fault_words is not None,
        fpb_words is not None,
        pc is not None,
        lr is not None,
        sp is not None,
    ])

    active_fpb: Optional[List[str]] = None
    fpb_enabled: Optional[bool] = None
    if fpb_words is not None:
        fpb_enabled = bool(fpb_words[0] & 1)
        active_fpb = [
            f"COMP{idx}=0x{comp:08X} (addr=0x{comp & ~1:08X})"
            for idx, comp in enumerate(fpb_words[2:10])
            if (comp & 1) != 0
        ]

    was_halted = bool(dhcsr_words[0] & (1 << 17)) if dhcsr_words is not None else None
    return {
        "ok": complete,
        "intrusive_halt_performed": True,
        "was_halted_before_probe": was_halted,
        "resumed_after_probe": resume_after if complete else False,
        "vtref": vtref.group(1) if vtref else None,
        "pc": f"0x{pc.group(1)}" if pc else None,
        "lr": f"0x{lr.group(1)}" if lr else None,
        "sp": f"0x{sp.group(1)}" if sp else None,
        "xpsr": xpsr.group(1).strip() if xpsr else None,
        "fault_regs": (
            {
                "CFSR": f"0x{fault_words[0]:08X}",
                "HFSR": f"0x{fault_words[1]:08X}",
                "DFSR": f"0x{fault_words[2]:08X}",
                "MMFAR": f"0x{fault_words[3]:08X}",
            }
            if fault_words is not None
            else None
        ),
        "fpb_enabled": fpb_enabled,
        "stale_fpb_breakpoints": active_fpb,
    }


def tool_jlink_clear_fpb(args: Dict[str, Any]) -> Dict[str, Any]:
    _require_hardware_enabled()
    sn = _validate_serial_no(args.get("serial_no"), required=True)
    do_reset = args.get("reset", True)

    script = (
        "si SWD\nspeed 4000\nconnect\nh\n"
        "w4 0xE0002000 0x00000002\n"
        "w4 0xE0002008 0x00000000\n"
        "w4 0xE000200C 0x00000000\n"
        "w4 0xE0002010 0x00000000\n"
        "w4 0xE0002014 0x00000000\n"
        "w4 0xE0002018 0x00000000\n"
        "w4 0xE000201C 0x00000000\n"
        "w4 0xE0002020 0x00000000\n"
        "w4 0xE0002024 0x00000000\n"
        "mem32 0xE0002000, 10\n"
        + ("r\n" if do_reset else "")
        + "g\nq\n"
    )
    res = _run_jlink_script(script, serial_no=sn)
    fpb_words = _parse_mem32_words(res["stdout"], 0xE0002000, 10)
    fpb_verified = (
        fpb_words is not None
        and (fpb_words[0] & 1) == 0
        and all((c & 1) == 0 for c in fpb_words[2:10])
    )
    return {
        "ok": res["returncode"] == 0 and fpb_verified,
        "fpb_clear_requested": True,
        "fpb_clear_verified": fpb_verified,
        "reset_executed": do_reset if (res["returncode"] == 0) else False,
        "stderr_tail": res["stderr"][-500:] if res["returncode"] != 0 else "",
    }


def tool_jlink_read_mem(args: Dict[str, Any]) -> Dict[str, Any]:
    _require_hardware_enabled()
    sn = _validate_serial_no(args.get("serial_no"), required=True)
    start, words, region_label = _validate_read_interval(args.get("address"), args.get("words", 4))

    script = f"si SWD\nspeed 4000\nconnect\nmem32 0x{start:08X}, {words}\nq\n"
    res = _run_jlink_script(script, serial_no=sn)
    parsed = _parse_mem32_words(res["stdout"], start, words)
    return {
        "ok": res["returncode"] == 0 and parsed is not None,
        "region": region_label,
        "address": f"0x{start:08X}",
        "words": words,
        "values": [f"0x{v:08X}" for v in parsed] if parsed is not None else None,
        "stderr_tail": res["stderr"][-500:] if res["returncode"] != 0 else "",
    }


def tool_jlink_safe_flash(args: Dict[str, Any]) -> Dict[str, Any]:
    _require_hardware_enabled()
    config = args.get("config", "full")
    sn = _validate_serial_no(args.get("serial_no"), required=True)
    clear_fpb = args.get("clear_fpb", True)

    # 1. Validate canonical paths (no symlinks) & ELF-to-BIN byte identity BEFORE touching hardware
    elf_check = _verify_elf_bin_match(config)
    if not elf_check["ok"]:
        raise RuntimeError(
            f"Refusing to flash: nuttx.bin does not match ELF objcopy "
            f"(bin={elf_check['bin_sha256']}, objcopy={elf_check['objcopy_sha256']})"
        )

    src_bin = _assert_no_symlinks_under(REPO_ROOT, REPO_ROOT / "out" / f"frdm_mcxw72_{config}" / "nuttx.bin")
    tmp_dir = pathlib.Path(tempfile.mkdtemp(prefix="mcxw72_flash_"))
    os.chmod(tmp_dir, 0o700)
    try:
        snap = tmp_dir / "firmware.bin"
        if not re.fullmatch(r"[A-Za-z0-9._/-]+", str(snap)):
            raise ValueError(f"Unsafe temporary staging path for J-Link script: {snap}")
        shutil.copy2(src_bin, snap)
        size = snap.stat().st_size
        range_ok = 0 < size <= MAX_CM33_FLASH_BYTES
        if not range_ok:
            raise ValueError(f"Binary size {size} exceeds CM33_0 2 MiB boundary ({MAX_CM33_FLASH_BYTES})")
        sha256 = _sha256_file(snap)

        fpb_cmds = (
            "w4 0xE0002000 0x00000002\n"
            "w4 0xE0002008 0x00000000\n"
            "w4 0xE000200C 0x00000000\n"
            "w4 0xE0002010 0x00000000\n"
            "w4 0xE0002014 0x00000000\n"
            "w4 0xE0002018 0x00000000\n"
            "w4 0xE000201C 0x00000000\n"
            "w4 0xE0002020 0x00000000\n"
            "w4 0xE0002024 0x00000000\n"
            "mem32 0xE0002000, 10\n"
            if clear_fpb
            else ""
        )
        script = (
            "si SWD\nspeed 4000\nconnect\nh\n"
            + fpb_cmds
            + f"loadbin {snap} 0x00000000\n"
            + f"verifybin {snap} 0x00000000\n"
            + "r\ng\nq\n"
        )
        res = _run_jlink_script(script, serial_no=sn, timeout=90)
        verified = "Verify successful." in res["stdout"]
        fpb_verified = False
        if clear_fpb:
            fpb_words = _parse_mem32_words(res["stdout"], 0xE0002000, 10)
            fpb_verified = (
                fpb_words is not None
                and (fpb_words[0] & 1) == 0
                and all((c & 1) == 0 for c in fpb_words[2:10])
            )

        ok = res["returncode"] == 0 and verified and (fpb_verified if clear_fpb else True)
        return {
            "ok": ok,
            "device": DEFAULT_JLINK_DEVICE,
            "serial_no": sn,
            "address": "0x00000000",
            "application_range_validated": range_ok,
            "elf_bin_match_verified": True,
            "nbu_access_requested": False,
            "application_readback_verified": verified,
            "fpb_clear_requested": clear_fpb,
            "fpb_clear_verified": fpb_verified if clear_fpb else None,
            "size_bytes": size,
            "sha256": sha256,
            "stdout_tail": res["stdout"][-1500:],
            "stderr_tail": res["stderr"][-500:],
        }
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)


def tool_hardware_verify(args: Dict[str, Any]) -> Dict[str, Any]:
    _require_hardware_enabled()
    port = args.get("port")
    baud = args.get("baud", 115200)

    if port is None or port == "":
        ports = sorted(glob.glob("/dev/cu.usbmodem*"))
        if len(ports) == 0:
            raise FileNotFoundError("No /dev/cu.usbmodem* serial port detected")
        if len(ports) > 1:
            raise ValueError(
                f"Ambiguous serial ports ({ports}); pass 'port' explicitly to avoid targeting the wrong board"
            )
        port = ports[0]
    if not isinstance(port, str) or not re.fullmatch(r"/dev/cu\.usbmodem[0-9A-Za-z]+", port):
        raise ValueError(f"Unsupported serial port path (expected /dev/cu.usbmodem<id>): {port!r}")

    py = REPO_ROOT / ".venv" / "bin" / "python"
    python_bin = str(py) if py.is_file() else sys.executable
    proc = _run_cmd(
        [python_bin, str(REPO_ROOT / "scripts" / "verify_hardware_mcxw72.py"), "--port", port, "--baud", str(baud)],
        timeout=90,
    )
    summary = [
        ln.strip()
        for ln in proc.stdout.splitlines()
        if any(k in ln for k in ("[PASS]", "[FAIL]", "PASSED", "FAILED"))
    ]
    return {
        "ok": proc.returncode == 0,
        "port": port,
        "baud": baud,
        "returncode": proc.returncode,
        "summary": summary,
        "stderr_tail": proc.stderr[-1000:] if proc.returncode != 0 else "",
    }


# ---------------------------------------------------------------------------
# Strict Schema Validation & Tool Registry
# ---------------------------------------------------------------------------

TOOLS: List[Dict[str, Any]] = [
    {
        "name": "repo_status",
        "description": "Verify git HEAD, standalone nuttx/ & apps/ cleanliness, and built artifact sizes & SHA-256.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "build_firmware",
        "description": "Build or clean FRDM-MCXW72 openvela firmware (nsh, sensor, or full) via ./scripts/build_mcxw72.sh.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "config": {"type": "string", "enum": list(ALLOWED_CONFIGS), "default": "full"},
                "action": {"type": "string", "enum": list(ALLOWED_BUILD_ACTIONS), "default": "build"},
            },
            "additionalProperties": False,
        },
    },
    {
        "name": "run_renode_suite",
        "description": "Run deterministic Renode verification scripts (phase 1, 2, 3, 4, 4_canfd, 5, or all) using isolated per-run temp HOME directories.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "phase": {"type": "string", "enum": list(ALLOWED_PHASES), "default": "all"},
            },
            "additionalProperties": False,
        },
    },
    {
        "name": "inspect_elf",
        "description": "Inspect built ELF/BIN artifacts: size, addr2line, binary strings lookup, or ELF-to-BIN byte equality.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "config": {"type": "string", "enum": list(ALLOWED_CONFIGS), "default": "full"},
                "query": {"type": "string", "enum": ["size", "addr2line", "strings", "verify_bin"], "default": "size"},
                "addresses": {"type": "array", "items": {"type": "string"}},
                "pattern": {"type": "string"},
            },
            "additionalProperties": False,
        },
    },
    {
        "name": "jlink_probe_status",
        "description": "Intrusive J-Link SWD halt+inspect on MCXW727C_M33_0 (requires --enable-hardware and explicit serial_no): DHCSR pre-state, VTref, core/fault regs, and FPB COMP0..7.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "serial_no": {"type": "string"},
                "resume_after": {"type": "boolean", "default": True},
            },
            "required": ["serial_no"],
            "additionalProperties": False,
        },
    },
    {
        "name": "jlink_clear_fpb",
        "description": "Clear Cortex-M33 FPB COMP0..7 (0xE0002000..0xE0002024) with readback verification (requires --enable-hardware and explicit serial_no).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "serial_no": {"type": "string"},
                "reset": {"type": "boolean", "default": True},
            },
            "required": ["serial_no"],
            "additionalProperties": False,
        },
    },
    {
        "name": "jlink_read_mem",
        "description": "Allowlisted read-only aligned 32-bit CM33_0 memory/register read (1..64 words; NBU ranges rejected before J-Link launch).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "serial_no": {"type": "string"},
                "address": {"type": "string"},
                "words": {"type": "integer", "minimum": 1, "maximum": 64, "default": 4},
            },
            "required": ["serial_no", "address"],
            "additionalProperties": False,
        },
    },
    {
        "name": "jlink_safe_flash",
        "description": "NBU-safe CM33_0 flash via J-Link loadbin+verifybin @ 0x00000000 (requires --enable-hardware, explicit serial_no, canonical non-symlink path, ELF/BIN byte match, <= 2 MiB).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "serial_no": {"type": "string"},
                "config": {"type": "string", "enum": list(ALLOWED_CONFIGS), "default": "full"},
                "clear_fpb": {"type": "boolean", "default": True},
            },
            "required": ["serial_no"],
            "additionalProperties": False,
        },
    },
    {
        "name": "hardware_verify",
        "description": "Run non-destructive real-hardware verification (scripts/verify_hardware_mcxw72.py) over MCU-Link VCOM (preserves /dev/mtd0, NBU, and retained RTC state/alarms; requires --enable-hardware; rejects ambiguous ports).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "port": {"type": "string"},
                "baud": {"type": "integer", "minimum": 9600, "maximum": 921600, "default": 115200},
            },
            "additionalProperties": False,
        },
    },
]

TOOL_SCHEMAS: Dict[str, Dict[str, Any]] = {t["name"]: t["inputSchema"] for t in TOOLS}

DISPATCH: Dict[str, Callable[[Dict[str, Any]], Dict[str, Any]]] = {
    "repo_status": tool_repo_status,
    "build_firmware": tool_build_firmware,
    "run_renode_suite": tool_run_renode_suite,
    "inspect_elf": tool_inspect_elf,
    "jlink_probe_status": tool_jlink_probe_status,
    "jlink_clear_fpb": tool_jlink_clear_fpb,
    "jlink_read_mem": tool_jlink_read_mem,
    "jlink_safe_flash": tool_jlink_safe_flash,
    "hardware_verify": tool_hardware_verify,
}


def validate_tool_args(tool_name: str, arguments: Any) -> Dict[str, Any]:
    if not isinstance(arguments, dict):
        raise ValueError("Tool arguments must be a JSON object")
    schema = TOOL_SCHEMAS[tool_name]
    props = schema.get("properties", {})
    required = schema.get("required", [])

    if schema.get("additionalProperties") is False:
        unknown = [k for k in arguments if k not in props]
        if unknown:
            raise ValueError(f"Unknown argument(s) for {tool_name}: {unknown}")

    for req_key in required:
        if req_key not in arguments or arguments[req_key] is None:
            raise ValueError(f"Missing required argument '{req_key}' for {tool_name}")

    for key, val in arguments.items():
        spec = props[key]
        expected_type = spec.get("type")
        if expected_type == "string":
            if not isinstance(val, str):
                raise ValueError(f"Argument '{key}' must be a string, got {type(val).__name__}")
        elif expected_type == "boolean":
            if not isinstance(val, bool):
                raise ValueError(f"Argument '{key}' must be a boolean, got {type(val).__name__}")
        elif expected_type == "integer":
            if isinstance(val, bool) or not isinstance(val, int):
                raise ValueError(f"Argument '{key}' must be an integer, got {type(val).__name__}")
            if "minimum" in spec and val < spec["minimum"]:
                raise ValueError(f"Argument '{key}' must be >= {spec['minimum']}")
            if "maximum" in spec and val > spec["maximum"]:
                raise ValueError(f"Argument '{key}' must be <= {spec['maximum']}")
        elif expected_type == "array":
            if not isinstance(val, list):
                raise ValueError(f"Argument '{key}' must be an array, got {type(val).__name__}")
            item_type = spec.get("items", {}).get("type")
            if item_type == "string" and not all(isinstance(x, str) for x in val):
                raise ValueError(f"Argument '{key}' elements must all be strings")

        if "enum" in spec and val not in spec["enum"]:
            raise ValueError(f"Argument '{key}' must be one of {spec['enum']}, got {val!r}")

    return arguments


# ---------------------------------------------------------------------------
# Strict Stdio JSON-RPC 2.0 MCP Transport (mirrors NDJSON or Content-Length)
# ---------------------------------------------------------------------------

def _read_message() -> Tuple[Optional[Any], str]:
    """Return (parsed_message_or_None_on_EOF, framing_mode)."""
    stdin = sys.stdin.buffer
    while True:
        line = stdin.readline(MAX_MCP_MESSAGE_BYTES + 1)
        if not line:
            return None, "ndjson"
        if len(line) > MAX_MCP_MESSAGE_BYTES:
            raise ValueError("Incoming MCP message exceeds maximum size limit")
        stripped = line.strip()
        if not stripped:
            continue
        if stripped.lower().startswith(b"content-length:"):
            length = int(stripped.split(b":", 1)[1].strip())
            if length < 0 or length > MAX_MCP_MESSAGE_BYTES:
                raise ValueError(f"Invalid Content-Length: {length}")
            while True:
                hdr = stdin.readline(4096)
                if not hdr or hdr in (b"\r\n", b"\n"):
                    break
            body = stdin.read(length)
            if len(body) != length:
                raise ValueError("Truncated Content-Length body")
            return json.loads(body.decode("utf-8")), "lsp"
        return json.loads(stripped.decode("utf-8")), "ndjson"


def _write_message(msg: Dict[str, Any], framing: str = "ndjson") -> None:
    body = json.dumps(msg, ensure_ascii=False).encode("utf-8")
    if framing == "lsp":
        header = f"Content-Length: {len(body)}\r\n\r\n".encode("ascii")
        sys.stdout.buffer.write(header + body)
    else:
        sys.stdout.buffer.write(body + b"\n")
    sys.stdout.buffer.flush()


def handle_request(req: Any) -> Optional[Dict[str, Any]]:
    if not isinstance(req, dict):
        return {"jsonrpc": "2.0", "id": None, "error": {"code": -32600, "message": "Invalid Request: expected object"}}

    req_id = req.get("id")
    if req.get("jsonrpc") != "2.0" or not isinstance(req.get("method"), str):
        return {"jsonrpc": "2.0", "id": req_id, "error": {"code": -32600, "message": "Invalid JSON-RPC 2.0 request"}}

    method = req["method"]
    params = req.get("params")
    if params is None:
        params = {}
    elif not isinstance(params, dict):
        return {"jsonrpc": "2.0", "id": req_id, "error": {"code": -32602, "message": "Invalid params: expected object"}}

    if method == "notifications/initialized" or req_id is None:
        return None

    if method == "initialize":
        client_ver = params.get("protocolVersion")
        if client_ver is not None and not isinstance(client_ver, str):
            return {"jsonrpc": "2.0", "id": req_id, "error": {"code": -32602, "message": "protocolVersion must be string"}}
        negotiated = client_ver if client_ver in SUPPORTED_PROTOCOL_VERSIONS else SUPPORTED_PROTOCOL_VERSIONS[0]
        return {
            "jsonrpc": "2.0",
            "id": req_id,
            "result": {
                "protocolVersion": negotiated,
                "capabilities": {"tools": {}},
                "serverInfo": {"name": "frdm-mcxw72-mcp", "version": "1.1.0"},
            },
        }

    if method == "ping":
        return {"jsonrpc": "2.0", "id": req_id, "result": {}}

    if method == "tools/list":
        visible = [
            t for t in TOOLS
            if HARDWARE_ENABLED or t["name"] in ("repo_status", "build_firmware", "run_renode_suite", "inspect_elf")
        ]
        return {"jsonrpc": "2.0", "id": req_id, "result": {"tools": visible}}

    if method == "tools/call":
        name = params.get("name")
        if not isinstance(name, str) or name not in DISPATCH:
            return {"jsonrpc": "2.0", "id": req_id, "error": {"code": -32601, "message": f"Unknown tool: {name!r}"}}
        arguments = params.get("arguments", {})
        try:
            validated = validate_tool_args(name, arguments)
        except ValueError as exc:
            return {"jsonrpc": "2.0", "id": req_id, "error": {"code": -32602, "message": str(exc)}}

        try:
            result = DISPATCH[name](validated)
            is_err = isinstance(result, dict) and result.get("ok") is False
            return {
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "content": [{"type": "text", "text": json.dumps(result, indent=2, ensure_ascii=False)}],
                    "isError": is_err,
                },
            }
        except Exception as exc:
            return {
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "content": [{"type": "text", "text": json.dumps({"ok": False, "error": str(exc)}, ensure_ascii=False)}],
                    "isError": True,
                },
            }

    return {"jsonrpc": "2.0", "id": req_id, "error": {"code": -32601, "message": f"Method not found: {method}"}}


def main(argv: Optional[List[str]] = None) -> int:
    global HARDWARE_ENABLED
    ap = argparse.ArgumentParser(description="FRDM-MCXW72 openvela MCP Server")
    ap.add_argument(
        "--enable-hardware",
        action="store_true",
        default=HARDWARE_ENABLED,
        help="Opt-in to J-Link and serial hardware tools (default: offline tools only)",
    )
    ns = ap.parse_args(argv)
    HARDWARE_ENABLED = bool(ns.enable_hardware)

    while True:
        try:
            req, framing = _read_message()
        except json.JSONDecodeError as exc:
            _write_message(
                {"jsonrpc": "2.0", "id": None, "error": {"code": -32700, "message": f"Parse error: {exc}"}},
                "ndjson",
            )
            continue
        except ValueError as exc:
            _write_message(
                {"jsonrpc": "2.0", "id": None, "error": {"code": -32600, "message": str(exc)}},
                "ndjson",
            )
            continue

        if req is None:
            break
        resp = handle_request(req)
        if resp is not None:
            _write_message(resp, framing)
    return 0


if __name__ == "__main__":
    sys.exit(main())
