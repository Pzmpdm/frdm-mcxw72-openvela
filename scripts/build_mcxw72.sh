#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CONFIG="${1:-nsh}"
ACTION="${2:-build}"

case "$CONFIG" in
  nsh|sensor|full|canfd)
    ;;
  *)
    echo "Error: Invalid config '$CONFIG'. Allowed configs: nsh, sensor, full, canfd" >&2
    exit 1
    ;;
esac

BUILD_DIR="$ROOT/out/frdm_mcxw72_${CONFIG}"
BOARD_CONFIG="../vendor/nxp/boards/mcxw72/frdm-mcxw72/configs/${CONFIG}"

export PATH="$ROOT/prebuilts/build-tools/darwin-aarch64/bin:$ROOT/.venv/bin:/Applications/ArmGNUToolchain/15.2.rel1/arm-none-eabi/bin:/opt/homebrew/bin:$PATH"

case "$ACTION" in
  clean|distclean)
    rm -rf -- "$BUILD_DIR"
    echo "Cleaned $BUILD_DIR"
    exit 0
    ;;
  menuconfig)
    if [[ ! -d "$BUILD_DIR" ]]; then
      cmake -Wno-author -B "$BUILD_DIR" -S "$ROOT/nuttx" \
        -DBOARD_CONFIG="$BOARD_CONFIG" \
        -DEXTRA_FLAGS="-Wno-error=implicit-function-declaration -Wno-cpp" \
        -GNinja
    fi
    cmake --build "$BUILD_DIR" -t menuconfig
    exit 0
    ;;
  build)
    if [[ ! -d "$BUILD_DIR" ]]; then
      cmake -Wno-author -B "$BUILD_DIR" -S "$ROOT/nuttx" \
        -DBOARD_CONFIG="$BOARD_CONFIG" \
        -DEXTRA_FLAGS="-Wno-error=implicit-function-declaration -Wno-cpp" \
        -GNinja
    fi
    cmake --build "$BUILD_DIR" -j"$(sysctl -n hw.ncpu)"
    arm-none-eabi-objcopy -O binary "$BUILD_DIR/nuttx" "$BUILD_DIR/nuttx.bin"
    arm-none-eabi-size "$BUILD_DIR/nuttx"
    echo "Artifacts:"
    echo "  ELF: $BUILD_DIR/nuttx"
    echo "  BIN: $BUILD_DIR/nuttx.bin"
    ;;
  *)
    echo "Usage: $0 [nsh|sensor|full|canfd] [build|menuconfig|clean]" >&2
    exit 1
    ;;
esac
