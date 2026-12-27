#!/bin/zsh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MEMSTICK="${1:-$ROOT/build/ppsspp-ms}"
mkdir -p "$MEMSTICK/PSP/GAME/PSPNDS/ROMS"
cp "$ROOT/build/psp/EBOOT.PBP" "$MEMSTICK/PSP/GAME/PSPNDS/EBOOT.PBP"
if [[ -f "$ROOT/testdata/homebrew_pattern.nds" ]]; then
  cp "$ROOT/testdata/homebrew_pattern.nds" "$MEMSTICK/PSP/GAME/PSPNDS/ROMS/"
fi
echo "Memstick ready at $MEMSTICK"
echo "PPSSPP 1.20 does not honor --memstick= (added in PPSSPP 2.0)."
echo "For 1.20 on macOS, copy into the default stick (~/.config/ppsspp) or set PPSSPP's memstick_dir.txt."
echo "Disable PSPNDS-BENCH markers (pspnds-bench*) when testing the library UI."
echo "Launch: /Applications/PPSSPPSDL.app/Contents/MacOS/PPSSPPSDL --windowed $MEMSTICK/PSP/GAME/PSPNDS/EBOOT.PBP"