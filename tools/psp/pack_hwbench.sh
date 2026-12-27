#!/bin/zsh
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
DEST="${1:-}"

if [[ -z "$DEST" ]]; then
  for vol in /Volumes/*; do
    if [[ -d "$vol/PSP/GAME" || -d "$vol/psp/game" ]]; then
      DEST="$vol"
      break
    fi
  done
fi

if [[ -z "$DEST" ]]; then
  DEST="$ROOT/build/hwbench-ms"
fi

GAME="$DEST/PSP/GAME/PSPNDS-BENCH"
mkdir -p "$GAME/ROMS"
cp "$ROOT/build/psp/EBOOT.PBP" "$GAME/EBOOT.PBP"
touch "$GAME/pspnds-bench"
rm -f "$GAME/pspnds-bench-quick"

copy_rom() {
  local src="$1"
  local name="$2"
  if [[ -f "$src" ]]; then
    cp "$src" "$GAME/ROMS/$name"
  fi
}

copy_rom "$ROOT/testdata/homebrew_pattern.nds" homebrew_pattern.nds
copy_rom /tmp/pspnds-rom-hold/tetris_ds.nds tetris_ds.nds
copy_rom /tmp/pspnds-rom-hold/mario64ds.nds mario64ds.nds
copy_rom /tmp/pspnds-rom-hold/castlevania_dos.nds castlevania_dos.nds
copy_rom /tmp/pspnds-roms-aside/tetris_ds.dsv tetris_ds.dsv
copy_rom /tmp/pspnds-roms-aside/mario64ds.dsv mario64ds.dsv

echo "Hardware benchmark ready at $GAME"
echo "Boot PSPNDS-BENCH. It writes pspnds-hwbench.txt and exits."
