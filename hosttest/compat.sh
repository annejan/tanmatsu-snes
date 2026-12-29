#!/bin/sh
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
# Do the save states of a released version still load in this tree?
#   hosttest/compat.sh [tag] [ROM files...]      (default tag: v0.2.1)
# Builds statetest.c twice: with components/snes/port/snes_state.c of the tag
# (from git, into build/host/old-<tag>) and with this tree's. For each ROM
# the released code runs 900 frames, writes a state with the core's
# S9xSaveState() as the released app did, and runs 600 frames more. Then a
# fresh program of the released code loads that file and runs 600 frames,
# and so does one of this tree. This tree must do what the released code
# does after a load: the same pictures and the same sound, frame by frame.
# And the game must go on as if it never stopped: the pictures of the run
# that went on, from the second frame. A fourth run shows that the state
# matters: 600 frames from a fresh start are other pictures. All of it
# twice: as the PC builds the core (64 bit) and with the sizes of the badge
# (-m32 -malign-double), where a state has the 430656 bytes of a file from
# the badge.
# (The sound after a load is not the sound of the run that went on, sample
# for sample, in the released version either: the core's state does not
# hold all of the sound chip's mixer.)
#
# The ROMs: free homebrew, not in git. Without ROM files on the command line
# it takes every .sfc and .smc in $SNES_TEST_ROMS (default:
# ~/scout-data/free-demos/card/snes).
# What it does not cover: the names of the files, which snes_port.c makes,
# and the card.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
tag=${1:-v0.2.1}
[ $# -gt 0 ] && shift
out=$root/build/host
old=$out/old-$tag
core=components/snes/retro_metro
mkdir -p "$old" "$out/compat"
git -C "$root" show "$tag:components/snes/port/snes_state.c" > "$old/snes_state.c"
git -C "$root" show "$tag:components/snes/port/snes_state.h" > "$old/snes_state.h"
was=$(git -C "$root" ls-tree "$tag" $core | cut -c15-54)
now=$(git -C "$root/$core" rev-parse HEAD)
if [ "$was" != "$now" ]; then
    echo "The core of $tag is commit $was, this tree has $now: check the old one out and build by hand." >&2
    exit 2
fi
one=$(taskset -c 1 true 2>/dev/null && echo "taskset -c 1" || true)
$one make -s -C "$root/hosttest" -j1 OLD="$old" "$out/statetest" "$out/statetest32" "$out/statetest-old" \
    "$out/statetest32-old"
if [ $# -eq 0 ]; then
    dir=${SNES_TEST_ROMS:-$HOME/scout-data/free-demos/card/snes}
    set --
    for f in "$dir"/*.sfc "$dir"/*.smc; do
        [ -f "$f" ] && set -- "$@" "$f"
    done
    if [ $# -eq 0 ]; then
        echo "No ROM files: name some, or set SNES_TEST_ROMS to a folder with free homebrew." >&2
        exit 2
    fi
fi
export ASAN_OPTIONS=detect_leaks=0
# The last line a program prints is its result; the core's own lines go before it
last() { $one "$@" 2>/dev/null | tail -n 1; }
bad=0
n=0
for rom in "$@"; do
    name=$(basename "$rom")
    for bits in "" 32; do
        f=$out/compat/state$bits.sst
        rm -f "$f"
        want=$(last "$out/statetest$bits-old" save "$rom" 900 "$f" 600)
        same=$(last "$out/statetest$bits-old" load "$rom" "$f" 900 600)
        got=$(last "$out/statetest$bits" load "$rom" "$f" 900 600)
        cold=$(last "$out/statetest$bits" run "$rom" 600)
        size=$(wc -c < "$f")
        # "pictures <a> sound <b> later <c>": a and b over all 600 frames, c
        # over the 599 after the first (statetest.c says why)
        if [ -n "$got" ] && [ "$got" = "$same" ] && [ "${got##* later }" = "${want##* later }" ]; then
            [ "${cold%% sound*}" = "${want%% sound*}" ] && moves="a still picture" || moves="not the pictures of a fresh start"
            [ "${got%% sound*}" = "${want%% sound*}" ] && first="the first frame too" || first="the first frame is drawn differently, as in $tag"
            echo "state of $tag (${bits:-64} bit, $size bytes), $name: loads as in $tag, pictures and sound; the game goes on as if it never stopped ($first; $moves)"
        else
            echo "state of $tag (${bits:-64} bit), $name: FAILS ($tag after its own save: $want; $tag after a load: $same; this tree: $got)"
            bad=1
        fi
        n=$((n + 1))
    done
done
[ $bad = 0 ] && echo "compat: $n states of $tag load in this tree: ok" || { echo "compat: FAILED"; exit 1; }
