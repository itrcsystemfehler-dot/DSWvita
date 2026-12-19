#!/usr/bin/env bash
# Deep Space Waifu Vita - extractor for Linux/macOS.
# Usage: ./extract.sh [path/to/Deep Space Waifu]   (the Windows build of the game)
set -euo pipefail
cd "$(dirname "$0")"
python3 -m venv .venv
. .venv/bin/activate
python -m pip install --disable-pip-version-check --no-cache-dir -q -r requirements.txt
if [ $# -ge 1 ]; then
  python dsw_extract.py --game "$1" --out out
else
  python dsw_extract.py --out out
fi
echo
echo "Finished. Copy the folder $(pwd)/out/ux0 to your Vita's ux0:"
