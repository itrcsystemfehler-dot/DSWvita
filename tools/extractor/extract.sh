#!/usr/bin/env bash
# Deep Space Waifu Vita - extractor for Linux/macOS.
# Usage: ./extract.sh [path/to/Deep Space Waifu]   (the Windows build of the game)
set -uo pipefail
cd "$(dirname "$0")"
[ -x .venv/bin/python ] || python3 -m venv .venv || exit 1
. .venv/bin/activate
python -m pip install --disable-pip-version-check --no-cache-dir -q -r requirements.txt || exit 1
# Optional: reads the game's script data into out/meta. Not needed to play.
python -m pip install --disable-pip-version-check --no-cache-dir -q TypeTreeGeneratorAPI >/dev/null 2>&1 || true
# A crash inside a decoder kills Python; the next run skips that object.
for try in 1 2 3 4 5 6 7 8 9 10; do
  if [ $# -ge 1 ]; then python dsw_extract.py --game "$1" --out out; else python dsw_extract.py --out out; fi
  rc=$?
  case $rc in
    0) echo; echo "Finished. Copy $(pwd)/out/ux0 to your Vita's ux0: so that ux0:data/DeepSpaceWaifu/manifest.json exists."; exit 0 ;;
    1|2) echo "Failed, see out/extract-log.txt"; exit $rc ;;
    *) echo "Extractor stopped unexpectedly (code $rc), restarting and skipping the object that caused it ..." ;;
  esac
done
exit 1
