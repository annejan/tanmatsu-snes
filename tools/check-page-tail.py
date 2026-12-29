#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
#
# Will the badge's bootloader map all of an app? Run it after each build:
#
#   check-page-tail.py <app.bin> [...]
#
# The AppFS bootloader (badgeteam/appfs 2.1.0, src/appfs.c, appfsBlMapRegions)
# maps a flash segment's 64 KB pages by its length alone. A segment starts
# 0x20 bytes into its first page, so when its end lies 1 to 0x20 bytes over a
# page edge the last page is not mapped. Code there hangs the app before
# app_main, on the launcher's blue screen and with nothing on the
# console. Constants there read as garbage. Any other size of the segment
# helps, 128 bytes more code for example.
#
# Exit 1 when an image has such a segment, 2 when a file is no P4 image.
import struct
import sys

PAGE = 0x10000
FLASH = range(0x40000000, 0x4C000000)  # the P4's flash window
CHIP_P4 = 18


def lost(image):
    """(address, length, bytes that are not mapped) of each such segment"""
    if len(image) < 24 or image[0] != 0xE9 or struct.unpack_from("<H", image, 12)[0] != CHIP_P4:
        raise ValueError("not an ESP32-P4 app image")
    at, found = 24, []
    for _ in range(image[1]):
        address, length = struct.unpack_from("<II", image, at)
        at += 8 + length
        if address in FLASH and length:
            over = address % PAGE + length - -(-length // PAGE) * PAGE
            if over > 0:
                found.append((address, length, over))
    return found


def main(names):
    if not names:
        print("usage: check-page-tail.py <app.bin> [...]", file=sys.stderr)
        return 2
    result = 0
    for name in names:
        try:
            with open(name, "rb") as f:
                found = lost(f.read())
        except (OSError, ValueError, struct.error) as e:
            print(f"check-page-tail: {name}: {e}", file=sys.stderr)
            result = max(result, 2)
            continue
        for address, length, over in found:
            print(f"check-page-tail: {name}: the last {over} bytes of the segment at {address:#x} "
                  f"({length:#x} bytes) are not mapped by the bootloader: change its size")
            result = max(result, 1)
    return result


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
