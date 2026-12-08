// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Starts the SNES emulator on the badge.

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define SNES_SD_MOUNT "/sd"
#define SNES_FOLDER   "/snes"
#define SNES_DATA_DIR SNES_SD_MOUNT SNES_FOLDER
#define SNES_SAVE_DIR SNES_DATA_DIR "/saves"

/// Load the ROM at `rom_path` (a full path) and start the emulator on its own
/// task. Battery RAM is read from and written to `save_path`. Returns NULL
/// when the game runs, or a message for the player when it cannot start.
const char* snes_tanmatsu_start(const char* rom_path, const char* save_path);

/// Write the battery RAM, leave the emulator and return to the launcher.
/// Does not return.
void snes_tanmatsu_quit(void);

#ifdef __cplusplus
}
#endif
