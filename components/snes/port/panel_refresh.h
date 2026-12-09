// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The panel's refresh signal (panel_refresh.c).

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// True when the refresh callback is registered with the panel driver.
bool panel_refresh_available(void);

/// Forget a refresh signal that came before now. Call right after a flip.
void panel_refresh_clear(void);

/// Wait for the next refresh to start, at most `timeout_ms`. False on a
/// time-out, or when there is no refresh callback.
bool panel_refresh_wait(uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
