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
echo "Launch: /Applications/PPSSPPSDL.app/Contents/MacOS/PPSSPPSDL --memstick=$MEMSTICK $MEMSTICK/PSP/GAME/PSPNDS/EBOOT.PBP"
