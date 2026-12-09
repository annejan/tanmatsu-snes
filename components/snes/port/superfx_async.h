// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdbool.h>
#include <stdint.h>

/// Runs Super FX jobs on a worker (core 1 on the badge) from now on. Before
/// this, and when it fails, the core runs them itself. See superfx_async.c.
bool superfx_async_start(void);

/// Jobs to the worker (true, the default) or on the caller's core (false).
/// To measure what the second core costs: PSRAM is shared.
void superfx_async_use(bool use);
bool superfx_async_used(void);

/// Microseconds spent in Super FX jobs so far, for the log
uint64_t superfx_async_busy_us(void);

/// Waits until no Super FX job runs: before a reset, a state or the exit.
void superfx_async_wait(void);
