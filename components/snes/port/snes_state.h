// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdbool.h>

/// Reads a state that the core's S9xSaveState() wrote. The core's own
/// S9xLoadState() writes the sound RAM to a stale address: see snes_state.c.
bool snes_state_load(const char* filename);
