// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// A file that is whole or the one before: written as "<path>.new", renamed
// to "<path>.tmp" when it is complete, and then to the name itself. FAT
// does not rename over a file, so the old one is removed before the last
// step; when the power goes there, the next read finds the ".tmp", which is
// always a complete file, and takes that. A ".new" is never read.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

// True when `path` now holds the `size` bytes.
bool safefile_write(const char* path, const void* data, size_t size);

// Reads at most `size` bytes of `path` (or of a finished "<path>.tmp" when
// `path` is not there, which it then becomes). Returns the bytes read, or
// -1 when there is no file. On the badge, give it memory that starts on
// a cache line (128 bytes) and ends on one: the card's driver writes there.
long safefile_read(const char* path, void* data, size_t size);

// Removes `path`, and what a write of it that did not finish left behind.
void safefile_remove(const char* path);

// When `path` (or a finished "<path>.tmp") was written. False: there is none.
bool safefile_when(const char* path, time_t* when);
