#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEBUGMBOX="$ROOT/.venv/bin/nxpdebugmbox"
BLHOST="$ROOT/.venv/bin/blhost"

BIN="${1:-$ROOT/out/frdm_mcxw72_sensor/nuttx.bin}"
PORT="${2:-$(ls /dev/cu.usbmodem* 2>/dev/null | head -n 1 || true)}"
BAUD="${3:-115200}"
VERIFY="${MCXW72_FLASH_VERIFY:-1}"

# Hard safety boundary: CM33_core0 internal program flash is 2 MiB @ 0x00000000..0x001FFFFF.
# NEVER perform flash-erase-all or touch NBU radio firmware at 0x48800000!
MAX_APP_FLASH=$((2 * 1024 * 1024))
FLASH_SECTOR_SIZE=8192

if [[ -L "$BIN" ]]; then
  echo "Error: Refusing to flash symbolic link for safety: $BIN" >&2
  exit 1
fi

if [[ ! -f "$BIN" ]]; then
  echo "Error: Regular binary file not found: $BIN" >&2
  exit 1
fi

if [[ -z "$PORT" ]]; then
  echo "Error: No /dev/cu.usbmodem* serial port found. Pass serial port as arg2." >&2
  exit 1
fi

# Snapshot binary to an isolated temp file to eliminate symlink/TOCTOU races
TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/mcxw72_flash.XXXXXX")"
trap 'rm -rf "$TMP_DIR"' EXIT

SNAP_BIN="$TMP_DIR/firmware.bin"
VERIFY_BIN="$TMP_DIR/readback.bin"
cp -P "$BIN" "$SNAP_BIN"

if [[ -L "$SNAP_BIN" || ! -f "$SNAP_BIN" ]]; then
  echo "Error: Snapshot is not a regular file." >&2
  exit 1
fi

BIN_SIZE="$(wc -c < "$SNAP_BIN" | tr -d '[:space:]')"
if [[ ! "$BIN_SIZE" =~ ^[0-9]+$ ]] || (( BIN_SIZE == 0 || BIN_SIZE > MAX_APP_FLASH )); then
  echo "Error: Invalid firmware size ($BIN_SIZE bytes; valid range: 1..$MAX_APP_FLASH)." >&2
  exit 1
fi

ERASE_SIZE=$(( ((BIN_SIZE + FLASH_SECTOR_SIZE - 1) / FLASH_SECTOR_SIZE) * FLASH_SECTOR_SIZE ))
if (( ERASE_SIZE > MAX_APP_FLASH )); then
  echo "Error: Aligned erase size ($ERASE_SIZE) exceeds CM33 2 MiB flash boundary ($MAX_APP_FLASH)." >&2
  exit 1
fi

ERASE_HEX=$(printf "0x%X" "$ERASE_SIZE")
SIZE_HEX=$(printf "0x%X" "$BIN_SIZE")

echo "=== FRDM-MCXW72 Safe Flash (preserving NBU @ 0x48800000) ==="
echo "  Source : $BIN"
echo "  Size   : $BIN_SIZE bytes ($SIZE_HEX)"
echo "  Erase  : 0x00000000 .. $ERASE_HEX ($ERASE_SIZE bytes, 8 KiB aligned)"
echo "  Port   : $PORT @ $BAUD"

echo "1) Entering ROM ISP mode via MCU-Link Debug Mailbox..."
"$DEBUGMBOX" -i mcu-link cmd -f mcxw727c ispmode -m 1
sleep 0.3

echo "2) Verifying ROM ISP bootloader & flash geometry..."
"$BLHOST" -p "$PORT,$BAUD" get-property 1
"$BLHOST" -p "$PORT,$BAUD" get-property 4

echo "3) Erasing CM33_core0 application region ($ERASE_HEX bytes)..."
"$BLHOST" -p "$PORT,$BAUD" flash-erase-region 0x0 "$ERASE_HEX"

echo "4) Writing firmware snapshot ($SIZE_HEX bytes)..."
"$BLHOST" -p "$PORT,$BAUD" write-memory 0x0 "$SNAP_BIN"

if [[ "$VERIFY" == "1" ]]; then
  echo "5) Reading back and verifying written image..."
  "$BLHOST" -p "$PORT,$BAUD" read-memory 0x0 "$SIZE_HEX" "$VERIFY_BIN"
  if ! cmp -s "$SNAP_BIN" "$VERIFY_BIN"; then
    echo "Error: Flash readback verification mismatch!" >&2
    exit 1
  fi
  echo "   Verification OK (byte-for-byte match)."
fi

echo "6) Resetting MCU..."
"$BLHOST" -p "$PORT,$BAUD" reset

echo "Done! Board is now running $(basename "$BIN")."
