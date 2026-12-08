#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
"""Report on a start-up profile from the badge (see port/profiler.c).

    tools/profile_report.py profile.bin build/tanmatsu/application.elf [seconds]

Each sample is where the game task was at one tick: its program counter, its
return address and its state. Samples taken while it waited (blocked) are
reported apart, by the function that waited.
"""
import collections
import glob
import os
import struct
import subprocess
import sys

IO = {0: "none", 1: "fopen", 2: "fread", 3: "fseek"}
STATES = {0: "running", 1: "ready", 2: "blocked", 3: "suspended", 4: "deleted"}


def addr2line_tool():
    found = sorted(glob.glob(os.path.expanduser(
        "~/.espressif/tools/**/riscv32-esp-elf-addr2line"), recursive=True))
    if not found:
        sys.exit("riscv32-esp-elf-addr2line not found")
    return found[-1]


def resolve(elf, addresses):
    addresses = sorted(set(addresses))
    out = subprocess.run([addr2line_tool(), "-f", "-C", "-e", elf] + ["0x%x" % a for a in addresses],
                         capture_output=True, text=True, check=True).stdout.splitlines()
    names = {}
    for i, address in enumerate(addresses):
        function = out[2 * i]
        where = os.path.basename(out[2 * i + 1].split(" ")[0])
        names[address] = "%s (%s)" % (function, where)
    return names


def main():
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    data = open(sys.argv[1], "rb").read()
    size = 92  # STACK_CODE 20 in port/profiler.c
    samples = [struct.unpack_from("<23I", data, i) for i in range(0, len(data) - size + 1, size)]
    # The state word also carries the file call the game was in (bits 8-15).
    io = [s[2] >> 8 for s in samples]
    samples = [(s[0], s[1], s[2] & 0xFF) + s[3:] for s in samples]
    if len(sys.argv) > 3:  # only the first N seconds
        samples, io = samples[:int(float(sys.argv[3]) * 100)], io[:int(float(sys.argv[3]) * 100)]

    names = resolve(sys.argv[2], [a for s in samples for a in (s[0], s[1]) + s[3:] if a])
    total = len(samples)
    print("%d samples, %.1f s\n" % (total, total / 100.0))

    by_state = collections.Counter(STATES.get(s[2], "?") for s in samples)
    for state, n in by_state.most_common():
        print("%-9s %5d  %5.1f%%" % (state, n, 100.0 * n / total))

    print("\nBy file call:")
    for call, n in collections.Counter(IO.get(i, "?") for i in io).most_common():
        waits = sum(1 for s, i in zip(samples, io) if IO.get(i, "?") == call and s[2] == 2)
        print("%-9s %5d  %5.1f%%  (%d waiting)" % (call, n, 100.0 * n / total, waits))
    outside = [s for s, i in zip(samples, io) if i == 0 and s[2] == 2]

    working = [s for s in samples if s[2] != 2]
    waiting = [s for s in samples if s[2] == 2]

    def table(title, rows, key, limit=30):
        print("\n%s" % title)
        counts = collections.Counter(key(s) for s in rows)
        for name, n in counts.most_common(limit):
            print("%5d  %5.1f%%  %s" % (n, 100.0 * n / total, name))

    table("Working, by function:", working, lambda s: names[s[0]])
    table("Working, by caller (return address):", working, lambda s: names[s[1]])
    table("Waiting, by caller:", waiting, lambda s: names[s[1]], 15)

    # The first code address on the stack outside FreeRTOS and the C
    # library tells what the game was doing when it waited.
    skip = ("vPort", "xPort", "xQueue", "vTask", "xTask", "prv", "ulTask", "esp_crosscore", "rv_utils",
            "esp_cpu", "pvTask", "??", "xSemaphore", "lock_acquire", "_lock_", "sdmmc_", "ff_", "f_",
            "vfs_", "esp_vfs", "_read", "read", "fread", "__wrap_", "__real_", "ppa_", "esp_", "sdlog")
    def waiter(s):
        chain = [names[a] for a in s[3:] if a]
        for name in chain:
            if not name.split(" ")[0].startswith(skip):
                return name
        return chain[0] if chain else "?"
    table("Waiting, by the first game function on the stack:", waiting, waiter, 25)
    table("Waiting outside fopen/fread/fseek, by backtrace:", outside,
          lambda s: " < ".join(dict.fromkeys(names[a].split(" (")[0] for a in s[3:] if a))[:200], 25)


if __name__ == "__main__":
    main()
