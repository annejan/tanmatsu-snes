// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: BSD-2-Clause
//
// A copy of the log on the SD card. The P4 has no serial console on the
// Tanmatsu, so this is the way to see what happened after a run: fetch the
// file over badgelink or with a card reader. Lines go through a buffer in
// RAM and a task of their own (see sdlog.c for why).

#pragma once

#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Start copying the log to `path`. The previous log is kept as `old_path`.
void sdlog_start(const char* path, const char* old_path);

/// Ask for what was logged so far to be pushed to the card soon, so that it
/// survives a hang. Does not wait.
void sdlog_sync(void);

/// Write what was logged so far to the card now, and wait for it. For the
/// start-up, where a crash can come before the writer task gets to run. Not
/// from code that may hold the card's lock.
void sdlog_flush(void);

/// Stop copying and close the file.
void sdlog_stop(void);

/// printf that goes to the console and, once started, to the file.
int sdlog_printf(const char* format, ...) __attribute__((format(printf, 1, 2)));

#ifdef __cplusplus
}
#endif
