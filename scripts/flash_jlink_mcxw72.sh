#!/usr/bin/env bash
# NBU-safe one-click Build + J-Link Flash + Verify + FPB Clear for FRDM-MCXW72 openvela.
#
# Safety invariants:
#   - CM33_0 application flash strictly bounded to 0x00000000..0x001FFFFF (2 MiB)
#   - NEVER runs mass-erase; NEVER touches NBU radio firmware @ 0x48800000
#   - Verifies ELF-to-BIN byte equality before flashing
#   - Clears stale Cortex-M33 FPB comparators (0xE0002000..0xE0002024) before reset/go
#
# Usage:
#   ./scripts/flash_jlink_mcxw72.sh [full|canfd|sensor|nsh] [--no-build] [--serial <sn>]

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

CONFIG="full"
DO_BUILD=1
SERIAL_NO=""

while [[ $# -gt 0 ]]; do
  case "$1" in
    full|canfd|sensor|nsh)
      CONFIG="$1"
      shift
      ;;
    --no-build)
      DO_BUILD=0
      shift
      ;;
    --serial)
      SERIAL_NO="${2:-}"
      shift 2
      ;;
    -h|--help)
      sed -n '2,12p' "$0"
      exit 0
      ;;
    *)
      echo "ERROR: Unknown argument: $1" >&2
      exit 2
      ;;
  esac
done

export PATH="/Users/pzmpdm/.local/bin:/Applications/ArmGNUToolchain/15.2.rel1/arm-none-eabi/bin:/opt/homebrew/bin:${PATH}"

JLINK_EXE="$(command -v JLinkExe || true)"
OBJCOPY="$(command -v arm-none-eabi-objcopy || true)"
if [[ -z "${JLINK_EXE}" ]]; then
  echo "ERROR: JLinkExe not found in PATH" >&2
  exit 1
fi
if [[ -z "${OBJCOPY}" ]]; then
  echo "ERROR: arm-none-eabi-objcopy not found in PATH" >&2
  exit 1
fi

if [[ "${DO_BUILD}" -eq 1 ]]; then
  echo "==> Building FRDM-MCXW72 (${CONFIG})..."
  "${REPO_ROOT}/scripts/build_mcxw72.sh" "${CONFIG}" build
fi

ELF_PATH="${REPO_ROOT}/out/frdm_mcxw72_${CONFIG}/nuttx"
BIN_PATH="${REPO_ROOT}/out/frdm_mcxw72_${CONFIG}/nuttx.bin"

if [[ ! -f "${ELF_PATH}" || -L "${ELF_PATH}" ]]; then
  echo "ERROR: Valid non-symlink ELF not found: ${ELF_PATH}" >&2
  exit 1
fi
if [[ ! -f "${BIN_PATH}" || -L "${BIN_PATH}" ]]; then
  echo "ERROR: Valid non-symlink BIN not found: ${BIN_PATH}" >&2
  exit 1
fi

BIN_SIZE="$(stat -f%z "${BIN_PATH}")"
MAX_SIZE=$((2 * 1024 * 1024))
if [[ "${BIN_SIZE}" -le 0 || "${BIN_SIZE}" -gt "${MAX_SIZE}" ]]; then
  echo "ERROR: BIN size ${BIN_SIZE} B outside CM33_0 2 MiB flash boundary!" >&2
  exit 1
fi

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/mcxw72_jlink_XXXXXX")"
trap 'rm -rf "${TMP_DIR}"' EXIT

"${OBJCOPY}" -O binary "${ELF_PATH}" "${TMP_DIR}/check.bin"
if ! cmp -s "${BIN_PATH}" "${TMP_DIR}/check.bin"; then
  echo "ERROR: ELF and BIN mismatch (${ELF_PATH} vs ${BIN_PATH})!" >&2
  exit 1
fi

JLINK_CMD="${TMP_DIR}/flash.jlink"
cat > "${JLINK_CMD}" <<EOF
si SWD
speed 4000
connect
h
w4 0xE0002000 0x00000002
w4 0xE0002008 0x00000000
w4 0xE000200C 0x00000000
w4 0xE0002010 0x00000000
w4 0xE0002014 0x00000000
w4 0xE0002018 0x00000000
w4 0xE000201C 0x00000000
w4 0xE0002020 0x00000000
w4 0xE0002024 0x00000000
loadbin ${BIN_PATH} 0x00000000
verifybin ${BIN_PATH} 0x00000000
r
g
q
EOF

JLINK_ARGS=(-device MCXW727C_M33_0 -if SWD -speed 4000 -autoconnect 1 -ExitOnError 1 -NoGui 1)
if [[ -n "${SERIAL_NO}" ]]; then
  JLINK_ARGS=(-SelectEmuBySN "${SERIAL_NO}" "${JLINK_ARGS[@]}")
fi

echo "==> Flashing ${BIN_PATH} (${BIN_SIZE} B) to CM33_0 @ 0x00000000 (NBU untouched)..."
"${JLINK_EXE}" "${JLINK_ARGS[@]}" -CommanderScript "${JLINK_CMD}"
echo "==> Flash + Verify + FPB Clear + Reset complete! (${CONFIG}, ${BIN_SIZE} B)"
