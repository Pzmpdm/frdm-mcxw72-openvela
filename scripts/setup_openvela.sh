#!/usr/bin/env bash
set -euo pipefail

# Minimal shallow-clone bootstrap for openvela core trees (~600 MB total)
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

clone_shallow() {
  local dst="$1"
  local url="$2"
  local branch="${3:-dev}"
  if [[ -d "$dst/.git" ]]; then
    echo "[skip] $dst already exists"
    return
  fi
  mkdir -p "$(dirname "$dst")"
  echo "[clone] $url ($branch) -> $dst"
  git clone --depth=1 --single-branch -b "$branch" "$url" "$dst"
}

clone_shallow "nuttx"  "https://github.com/open-vela/nuttx.git" dev
clone_shallow "apps"   "https://github.com/open-vela/nuttx-apps.git" dev
clone_shallow "build"  "https://github.com/open-vela/build.git" dev
clone_shallow "nuttx/fs/littlefs/littlefs" "https://github.com/open-vela/nuttx_fs_littlefs_littlefs.git" dev

if [[ "$(uname -s)" == "Darwin" && "$(uname -m)" == "arm64" ]]; then
  clone_shallow "prebuilts/build-tools/darwin-aarch64" \
    "https://github.com/open-vela/prebuilts_build-tools_darwin-aarch64.git" dev
fi

ln -sf nuttx/tools/build.sh build.sh

if [[ ! -d ".venv" ]]; then
  python3 -m venv .venv
  .venv/bin/pip install --upgrade pip kconfiglib spsdk pyserial pyelftools
fi

echo "Done! Next: ./scripts/build_mcxw72.sh nsh build"
