#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEBUGMBOX="$ROOT/.venv/bin/nxpdebugmbox"
BLHOST="$ROOT/.venv/bin/blhost"

BIN="${1:-$ROOT/out/frdm_mcxw72_nsh/nuttx.bin}"
PORT="${2:-$(ls /dev/cu.usbmodem* 2>/dev/null | head -n 1 || true)}"
BAUD="${3:-115200}"

# Hard safety boundary: CM33_core0 internal program flash is 2 MB @ 0x00000000..0x001FFFFF.
# NEVER perform flash-erase-all or touch NBU radio firmware at 0x48800000!
MAX_APP_FLASH=$((2 * 1024 * 1024))
FLASH_SECTOR_SIZE=8192

if [[ ! -f "$BIN" ]]; then
  echo "Error: Binary not found: $BIN" >&2
  exit 1
fi

if [[ -z "$PORT" ]]; then
  echo "Error: No /dev/cu.usbmodem* serial port found. Pass serial port as arg2." >&2
  exit 1
fi

BIN_SIZE=$(stat -f%z "$BIN")
ERASE_SIZE=$(( ((BIN_SIZE + FLASH_SECTOR_SIZE - 1) / FLASH_SECTOR_SIZE) * FLASH_SECTOR_SIZE ))

if (( BIN_SIZE == 0 || ERASE_SIZE > MAX_APP_FLASH )); then
  echo "Error: Invalid binary size ($BIN_SIZE bytes, aligned=$ERASE_SIZE, max=$MAX_APP_FLASH)" >&2
  exit 1
fi

ERASE_HEX=$(printf "0x%X" "$ERASE_SIZE")

echo "=== FRDM-MCXW72 Safe Flash (preserving NBU @ 0x48800000) ==="
echo "  Binary : $BIN ($BIN_SIZE bytes)"
echo "  Erase  : 0x00000000 .. $ERASE_HEX ($ERASE_SIZE bytes, 8 KB aligned)"
echo "  Port   : $PORT @ $BAUD"

echo "1) Entering ROM ISP mode via MCU-Link Debug Mailbox..."
"$DEBUGMBOX" -i mcu-link cmd -f mcxw727c ispmode -m 1
sleep 0.3

echo "2) Verifying ROM ISP bootloader..."
"$BLHOST" -p "$PORT,$BAUD" get-property 1

echo "3) Erasing CM33_core0 application region ($ERASE_HEX bytes)..."
"$BLHOST" -p "$PORT,$BAUD" flash-erase-region 0x0 "$ERASE_HEX"

echo "4) Writing firmware..."
"$BLHOST" -p "$PORT,$BAUD" write-memory 0x0 "$BIN"

echo "5) Resetting MCU..."
"$BLHOST" -p "$PORT,$BAUD" reset

echo "Done! Board is now running $(basename "$BIN")."
