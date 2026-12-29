#!/bin/sh
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
# Every test of the app that runs on the PC, on one core.
#   hosttest/run.sh [folder for the menu's pictures]
#
#   inputtest   the keys by the BSP's own events; seven pads by made-up USB
#               reports through the port kit's decoder, against the button
#               tables of version 0.2.1; the mouse
#   parttest    the settings file over a "restart", the sound ring's pause
#               for the menu (no step, nothing taken, no underrun), the
#               picture's place for each choice, the line over the game
#   menutest    every page of the menu by the keys only, by a pad only and
#               by a mouse only
#   check-record.py
#               the tool that reads a test build's record from the badge: it
#               passes a made-up record, and fails that record with a late
#               refresh, with a watchdog line, and without its last part
#   statetest   save and load with the unchanged core: 27 checks, as the PC
#               builds it and with the sizes of the badge (-m32)
#   compat.sh   the states of version 0.2.1 load in this tree
#
# The last two need free homebrew ROMs, which are not in git: every .sfc and
# .smc in $SNES_TEST_ROMS (default ~/scout-data/free-demos/card/snes). Without
# them they are passed over, and the last line says so. The headers of the
# BSP and of hid-host come from managed_components: "make build" once.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
out=$root/build/host
[ -d "$root/managed_components/badgeteam__badge-bsp" ] || {
    echo "managed_components is missing: run 'make build' once" >&2
    exit 2
}
one=$(taskset -c 1 true 2>/dev/null && echo "taskset -c 1" || true)
export ASAN_OPTIONS=detect_leaks=0
mkdir -p "$out/scratch"
$one make -s -C "$root/hosttest" -j1 "$out/inputtest" "$out/parttest" "$out/menutest"
$one "$out/inputtest"
$one "$out/parttest" "$out/scratch"
if [ -n "$1" ]; then
    mkdir -p "$1"
    $one "$out/menutest" "$out/scratch" "$1"
    # PNG beside each picture, when Python has PIL
    python3 -I - "$1" <<'PY' || true
import pathlib, sys
from PIL import Image
for p in sorted(pathlib.Path(sys.argv[1]).glob("*.ppm")):
    Image.open(p).save(p.with_suffix(".png"))
    p.unlink()
PY
else
    $one "$out/menutest" "$out/scratch"
fi

# The record's checker, on a record that was typed in (no badge wrote it)
made=$root/hosttest/record-made-up.txt
checker="python3 -I $root/tools/check-record.py"
$checker "$made" > "$out/scratch/checked.txt" || {
    cat "$out/scratch/checked.txt"
    echo "check-record.py: FAILED on the made-up record" >&2
    exit 1
}
sed 's/in the menu, until Leave: refreshes 95, late 0, longest gap 16700/in the menu, until Leave: refreshes 95, late 1, longest gap 21000/' "$made" > "$out/scratch/late.txt"
sed 's/^  12200 part 3 ends.*/ 70000 WATCHDOG: part 3 did not end in 70 s (the menu shows); to the launcher/' "$made" > "$out/scratch/hung.txt"
sed '/part 3 of 3 begins/,$d' "$made" > "$out/scratch/short.txt"
sed 's/loaded slot 2 in 212 ms: machine sum 11111111/loaded slot 2 in 212 ms: machine sum 22222222/' "$made" > "$out/scratch/wrong.txt"
for bad in late hung short wrong; do
    cmp -s "$made" "$out/scratch/$bad.txt" && { echo "check-record.py: the $bad record is not different" >&2; exit 1; }
    if $checker "$out/scratch/$bad.txt" > /dev/null; then
        echo "check-record.py: FAILED, it passed the $bad record" >&2
        exit 1
    fi
done
echo "check-record.py: passes the made-up record ($(tail -n 1 "$out/scratch/checked.txt")), fails four bad ones: ok"

dir=${SNES_TEST_ROMS:-$HOME/scout-data/free-demos/card/snes}
rom=
for f in "$dir"/*.sfc "$dir"/*.smc; do
    [ -f "$f" ] && { rom=$f; break; }
done
if [ -z "$rom" ]; then
    echo "NOT RUN: statetest and compat.sh (no ROM in $dir: set SNES_TEST_ROMS to a folder with free homebrew)"
    exit 0
fi
$one make -s -C "$root/hosttest" -j1 "$out/statetest" "$out/statetest32"
# Every ROM of the folder, with the sizes of the PC and with those of the badge
n=0
for f in "$dir"/*.sfc "$dir"/*.smc; do
    [ -f "$f" ] || continue
    for bits in "" 32; do
        if ! $one "$out/statetest$bits" check "$f" 900 "$out/scratch" > "$out/scratch/state.txt" 2>/dev/null; then
            grep -a "FAIL" "$out/scratch/state.txt"
            echo "statetest$bits: FAILED with $(basename "$f")" >&2
            exit 1
        fi
        n=$((n + 1))
    done
done
echo "statetest: $n runs (every ROM, 64 and 32 bit): $(tail -n 1 "$out/scratch/state.txt")"
"$root/hosttest/compat.sh" v0.2.1 > "$out/scratch/compat.txt" || {
    cat "$out/scratch/compat.txt"
    exit 1
}
tail -n 1 "$out/scratch/compat.txt"
echo "all tests on the PC: ok"
