#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
#
# Did a run of the test build pass? Reads the record that the test build
# (make build TEST=1, components/snes/port/testplay.c) wrote on the card:
#
#   check-record.py record.txt
#
# Prints each limit with what the record says, and exits 1 when one is not
# met. The limits are the numbers below. What it cannot see: the panel and
# the speaker. The pictures beside the record (shot-*.raw) show the menu as
# the app drew it, not as the panel showed it.
import re
import sys

LATE_REFRESHES = 0  # in play and in the menu
LONGEST_GAP_US = 17580  # a refresh of the panel is 16.7 ms: later than this is a late one
SAVE_MS = 2000  # Save in the menu, until the state is on the card
LOAD_MS = 1000  # Load in the menu or by F3, and the state at the app's start
STATE_BYTES = 430656  # a state of version 0.2.1 has this size on the badge
ALL_PARTS_S = 340  # "under 6 minutes", with 20 s for the two starts in between
STACK_FREE = 2048  # least free stack of the two tasks that run the menu, in bytes
FIRST_SPAN_FRAMES = 330  # the first 6 s of play: 360 frames at full speed
FIRST_SPAN_DRAWN = 165  # at least every second frame on the panel

results = []


def check(ok, what, says):
    results.append(bool(ok))
    print(f"{'ok    ' if ok else 'FAILED'} {what}: {says}")


def main(name):
    with open(name, encoding="utf-8", errors="replace") as f:
        lines = [line.rstrip("\n") for line in f if line.strip()]
    parts, at = {}, None
    for line in lines:
        m = re.match(r"\s*(\d+) (.*)", line)
        if not m:
            continue
        ms, text = int(m.group(1)), m.group(2)
        begins = re.match(r"part (\d) of \d begins", text)
        if begins:
            at = int(begins.group(1))
            parts[at] = []
        if at is not None:
            parts[at].append((ms, text))

    bad = [line for line in lines if "FAILED" in line or "WATCHDOG" in line or "REFUSED" in line or "NOT WRITTEN" in line]
    check(not bad, "no failure, no watchdog", bad[0] if bad else "none in the record")
    check(sorted(parts) == [1, 2, 3], "all three parts ran", f"parts {sorted(parts)}")
    if sorted(parts) != [1, 2, 3]:
        return
    every = (1, 2, 3)

    def find(part, pattern):
        return [(ms, re.search(pattern, text)) for ms, text in parts[part] if re.search(pattern, text)]

    end1 = find(1, r"part 1 ends: the app leaves to start again, as Other game does")
    end2 = find(2, r"part 2 ends: the app leaves to start again, at the list")
    end3 = find(3, r"part 3 ends: the app leaves to the launcher")
    check(end1, "part 1 ended by starting the app again, as Other game does", f"at {end1[0][0]} ms" if end1 else "no such line")
    check(end2, "part 2 ended by starting the app again, at its list", f"at {end2[0][0]} ms" if end2 else "no such line")
    check(end3, "part 3 ended in the launcher", f"at {end3[0][0]} ms" if end3 else "no such line")
    if end1 and end2 and end3:
        # Each part's clock begins when the badge starts the app
        seconds = (end1[0][0] + end2[0][0] + end3[0][0]) / 1000
        check(seconds < ALL_PARTS_S, f"the three parts in under {ALL_PARTS_S} s together", f"{seconds:.0f} s")

    # The panel and the sound, span by span
    # (without the seconds in which the test wrote a picture to the card: those are in the pictures' own lines)
    span = (r"(in play|in the menu), [^:]*: refreshes (\d+), late (\d+), longest gap (\d+) us, shortest (\d+) us, "
            r"mean (\d+) us; frames run (\d+), drawn (\d+); sound underruns (\d+), ring holds (\d+); "
            r"menu pictures (\d+), slowest (\d+) us; machine sum ([0-9a-f]+)")
    spans = {p: find(p, span) for p in every}
    for where in ("in play", "in the menu"):
        these = [m for p in every for _, m in spans[p] if m.group(1) == where]
        late = sum(int(m.group(3)) for m in these)
        longest = max((int(m.group(4)) for m in these), default=0)
        refreshes = sum(int(m.group(2)) for m in these)
        check(these and late <= LATE_REFRESHES and longest < LONGEST_GAP_US,
              f"late refreshes {where}: {LATE_REFRESHES}, and no gap of {LONGEST_GAP_US} us",
              f"{late} late of {refreshes} in {len(these)} spans, longest gap {longest} us")
    menus = [m for p in every for _, m in spans[p] if m.group(1) == "in the menu"]
    check(len(menus) == 6, "the menu opened and closed 6 times (4 in part 1, 1 in each of parts 2 and 3)", f"{len(menus)} times")
    check(menus and all(int(m.group(9)) == 0 for m in menus), "no sound underrun while the menu showed",
          f"{sum(int(m.group(9)) for m in menus)} underruns")
    # Nothing was taken from the ring while the menu showed: it holds what it held when the menu opened
    held = []
    for p in every:
        for before, after in zip(spans[p], spans[p][1:]):
            if before[1].group(1) == "in play" and after[1].group(1) == "in the menu":
                held.append((int(before[1].group(10)), int(after[1].group(10))))
    check(held and all(a == b for a, b in held), "the sound that waited when the menu opened still waited when it closed",
          ", ".join(f"{a} and {b} frames" for a, b in held) or "no pair of spans")
    check(menus and all(int(m.group(11)) > 0 for m in menus), "the menu drew its pictures",
          f"{sum(int(m.group(11)) for m in menus)} pictures, slowest {max((int(m.group(12)) for m in menus), default=0)} us")
    first = spans[1][0][1] if spans[1] else None
    check(first and int(first.group(7)) >= FIRST_SPAN_FRAMES and int(first.group(8)) >= FIRST_SPAN_DRAWN,
          f"the first 6 s of play: at least {FIRST_SPAN_FRAMES} frames run, {FIRST_SPAN_DRAWN} drawn",
          f"{first.group(7)} run, {first.group(8)} drawn, {first.group(9)} sound underruns" if first else "no span")

    hot = [m for p in every for _, m in find(p, r"memory: hot blocks in PSRAM (\d+); internal RAM free (\d+) bytes")]
    check(len(hot) == 3 and all(int(m.group(1)) == 0 for m in hot), "the core's hot blocks are all in internal RAM, in every part",
          ", ".join(f"{m.group(1)} in PSRAM with {m.group(2)} bytes of internal RAM free" for m in hot) or "no such line")

    # Save and load
    game = find(1, r"a state is (\d+) bytes")
    check(game and int(game[0][1].group(1)) == STATE_BYTES, f"a state is {STATE_BYTES} bytes, as in 0.2.1",
          game[0][1].group(1) if game else "no such line")
    start1 = find(1, r"at the start: no state, from the beginning in (\d+) ms; machine sum ([0-9a-f]+)")
    saved = find(1, r"saved slot 2 in (\d+) ms: machine sum ([0-9a-f]+)")
    loaded = find(1, r"loaded slot 2 in (\d+) ms: machine sum ([0-9a-f]+)")
    by_key = find(1, r"F2: slot 2 goes to the saver: machine sum ([0-9a-f]+)")
    restarted = find(1, r"restarted: machine sum ([0-9a-f]+)")
    check(start1, "part 1 began with no state", "from the beginning" if start1 else "no such line")
    check(len(saved) == 1 and int(saved[0][1].group(1)) < SAVE_MS, f"Save in the menu: on the card in under {SAVE_MS} ms",
          f"{saved[0][1].group(1)} ms" if saved else "no such line")
    check(len(loaded) == 2 and all(int(m.group(1)) < LOAD_MS for _, m in loaded),
          f"Load, by the menu and by F3: each in under {LOAD_MS} ms",
          ", ".join(m.group(1) + " ms" for _, m in loaded) or "no such line")
    if saved and len(loaded) == 2 and by_key and len(spans[1]) >= 3:
        s1 = saved[0][1].group(2)
        before_load = spans[1][2][1].group(13)  # in play, until the menu opened for the Load
        check(loaded[0][1].group(2) == s1 and before_load != s1,
              "Load in the menu brought back the machine of the Save, after 7 s of other play",
              f"saved {s1}, in play {before_load}, loaded {loaded[0][1].group(2)}")
        s2 = by_key[0][1].group(1)
        check(loaded[1][1].group(2) == s2 and s2 != s1, "F3 brought back the machine of the F2",
              f"F2 {s2}, F3 {loaded[1][1].group(2)}")
    else:
        check(False, "Load brought back the machine of the Save", "the lines for it are not all there")
    written = find(1, r"the saver wrote: .*state (.+) \((\d+) bytes, on the card\) in (\d+) ms")
    slots = [m for _, m in written if ".slot2." in m.group(1)]
    check(len(slots) == 2 and all(int(m.group(2)) == STATE_BYTES for m in slots),
          "slot 2 was written twice (the menu, F2)", ", ".join(f"{m.group(2)} bytes in {m.group(3)} ms" for m in slots))
    check(restarted and start1 and restarted[0][1].group(1) == start1[0][1].group(2),
          "Restart: the machine of a first start",
          f"{restarted[0][1].group(1)} and {start1[0][1].group(2)}" if restarted and start1 else "no such lines")

    # The choices, over the new start of the app
    choices = r"choices: picture (\d) \(([a-z ]+)\), volume (\d+), slot (\d)"
    c1, c2, c3 = find(1, choices), find(2, choices), find(3, choices)
    check(c1 and c1[0][1].groups() == ("0", "fill the panel", "100", "1"), "part 1 began with the app's own choices",
          " ".join(c1[0][1].groups()) if c1 else "no such line")
    check(c2 and c2[0][1].groups() == ("2", "television shape", "85", "2"),
          "part 2 began with the choices of part 1: television shape, volume 85, slot 2",
          " ".join(c2[0][1].groups()) if c2 else "no such line")
    check(c3 and c2 and c3[0][1].groups() == c2[0][1].groups(), "part 3 began with the same choices",
          " ".join(c3[0][1].groups()) if c3 else "no such line")
    leaving = r"leaving: machine sum ([0-9a-f]+); the emulator's task: least free stack (\d+) bytes"
    resumed = r"at the start: the game goes on from its state in (\d+) ms; machine sum ([0-9a-f]+)"
    for p in (2, 3):
        left, start = find(p - 1, leaving), find(p, resumed)
        check(start and int(start[0][1].group(1)) < LOAD_MS, f"part {p} went on from the state, read in under {LOAD_MS} ms",
              f"{start[0][1].group(1)} ms" if start else "no such line")
        check(left and start and left[0][1].group(1) == start[0][1].group(2),
              f"part {p} went on with the machine that part {p - 1} left",
              f"left {left[0][1].group(1)}, started {start[0][1].group(2)}" if left and start else "no such lines")

    # The list of files at the start (part 3), and the stacks of the two tasks that run the menu
    listed = find(3, r"in the list at the start: refreshes (\d+), late (\d+), longest gap (\d+) us; "
                     r"menu pictures (\d+), slowest (\d+) us")
    check(listed and int(listed[0][1].group(2)) <= LATE_REFRESHES and int(listed[0][1].group(3)) < LONGEST_GAP_US
          and int(listed[0][1].group(4)) > 0,
          f"the list at the start drew, with late refreshes {LATE_REFRESHES}",
          (f"{listed[0][1].group(4)} pictures, {listed[0][1].group(2)} late of {listed[0][1].group(1)}, "
           f"longest gap {listed[0][1].group(3)} us") if listed else "no such line")
    main_stack = find(3, r"the main task: least free stack (\d+) bytes of (\d+)")
    check(main_stack and int(main_stack[0][1].group(1)) >= STACK_FREE,
          f"the main task (it runs the list) kept {STACK_FREE} bytes of stack free",
          f"{main_stack[0][1].group(1)} of {main_stack[0][1].group(2)}" if main_stack else "no such line")
    emu_stack = [int(m.group(2)) for p in every for _, m in find(p, leaving)]
    check(len(emu_stack) == 3 and min(emu_stack) >= STACK_FREE,
          f"the emulator's task (it runs the menu) kept {STACK_FREE} bytes of stack free",
          ", ".join(str(n) for n in emu_stack) or "no such line")

    # The pictures
    shots = [m for p in every for _, m in find(
        p, r"picture of (the menu|the game): (\S+) \((\w+)\) in (\d+) ms; while it was written: "
           r"refreshes (\d+), late (\d+), longest gap (\d+) us")]
    good = [m for m in shots if m.group(3) == "ESP_OK"]
    check(len(shots) == 15 and len(good) == 15 and sum(m.group(1) == "the menu" for m in good) == 8,
          "15 pictures written (8 of the menu, with the list; 7 of the game)",
          f"{len(good)} of {len(shots)}, {sum(m.group(1) == 'the menu' for m in good)} of the menu")
    if shots:
        # No limit: the write of 768 KB to the card is the test's own doing
        print(f"       (while the pictures were written, {sum(int(m.group(4)) for m in shots)} ms in all: "
              f"{sum(int(m.group(6)) for m in shots)} late refreshes of {sum(int(m.group(5)) for m in shots)}, "
              f"longest gap {max(int(m.group(7)) for m in shots)} us: no limit)")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print("usage: check-record.py record.txt", file=sys.stderr)
        sys.exit(2)
    main(sys.argv[1])
    failed = results.count(False)
    print(f"{'PASSED' if failed == 0 else 'NOT PASSED'}: {len(results) - failed} of {len(results)} limits met")
    sys.exit(1 if failed else 0)
