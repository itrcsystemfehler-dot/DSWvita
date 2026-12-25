#!/usr/bin/env bash
# Deep Space Waifu Vita - extractor for Linux/macOS.
# Usage: ./extract.sh [path/to/Deep Space Waifu | path/to/ExportedProject]   (the Windows build of the game)
set -euo pipefail
cd "$(dirname "$0")"
script=dsw_build.py
[ -f "$script" ] || script=../stages/dsw_build.py
[ -x .venv/bin/python ] || python3 -m venv .venv
.venv/bin/python -m pip install --disable-pip-version-check --no-cache-dir -q -r requirements.txt
.venv/bin/python "$script" "$@" --out out --work work
echo "Finished. Copy $(pwd)/out/ux0 to your Vita's ux0: so that ux0:data/DeepSpaceWaifu/manifest.json exists."
