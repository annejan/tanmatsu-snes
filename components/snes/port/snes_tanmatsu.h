// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Starts the SNES emulator on the badge.

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/// Load the ROM at `rom_path` (a full path) and start the emulator on its own
/// task. The display and the menu are up by then (pages_init()). The saves
/// are in PAGES_SAVES (pages.h), by the ROM's name. Returns NULL when the
/// game runs, or a message for the player when it cannot start. Call it once
/// in a run of the app: the core has no way back from a ROM.
const char* snes_tanmatsu_start(const char* rom_path);

#ifdef __cplusplus
}
#endif
