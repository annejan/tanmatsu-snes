// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A sampling profiler, from tanmatsu-redalert. Every tick a task on the
// emulator's core preempts it and records where it was (its saved program
// counter and return address) and whether it was running or waiting. The
// last minute is kept; at leave the samples go to /sd/snes/profile.bin. Turn
// them into a report with tools/profile_report.py.
#pragma once

#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

/// What file call the game is in, set by the wrappers in trace.cpp, so a
/// sample that waits for the SD card can tell which call it waits in.
enum { PROFILER_IO_NONE, PROFILER_IO_OPEN, PROFILER_IO_READ, PROFILER_IO_SEEK };
extern volatile uint8_t profiler_io;

/// Start sampling `task`, which runs on `core`.
void profiler_start(TaskHandle_t task, int core);

/// Stop sampling and write the samples to `path`.
void profiler_stop(const char* path);

#ifdef __cplusplus
}
#endif
