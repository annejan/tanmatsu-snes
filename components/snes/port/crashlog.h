// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Crash reports without a serial console: the panic handler keeps the
// registers and the top of the stack in RTC memory, which survives the
// restart, and the next run writes them to the log on the SD card. Turn the
// addresses into source lines with:
//   riscv32-esp-elf-addr2line -pfiaC -e build/tanmatsu/application.elf <addr>...
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef SNES_RELEASE
// A release build has none of this.
static inline bool crashlog_pending(void) { return false; }
static inline void crashlog_report(void) {}
static inline void crashlog_report_stall(void) {}
static inline void crashlog_watch(void) {}
static inline void crashlog_progress(void) {}
static inline void crashlog_pause(bool paused) { (void)paused; }
#else
/// Call first thing: true when the previous run crashed. This run should
/// then only report it (crashlog_report()) and go to the launcher; if it
/// crashes too, the badge restarts into the launcher.
bool crashlog_pending(void);

/// Log the report of the previous crash, if there is one, and forget it.
void crashlog_report(void);

/// Log the report of a stall in the previous run, if there is one.
void crashlog_report_stall(void);

/// Start the stall detector: when crashlog_progress() is not called for 30 s,
/// it records where every task waits and restarts the badge.
void crashlog_watch(void);

/// Call on progress: a frame drawn, a file read.
void crashlog_progress(void);

/// Pause the stall detector while the game waits on purpose (joining Wi-Fi).
void crashlog_pause(bool paused);
#endif

#ifdef __cplusplus
}
#endif
