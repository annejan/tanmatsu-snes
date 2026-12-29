// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The app's SNES on the PC: the unchanged core, started in the order
// components/snes/port/snes_port.c uses, with the port functions the core
// calls. For the tests of the save states.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/// Loads the ROM and starts the machine. NULL, or why it did not start.
const char* corehost_start(const char* rom_path);

/// One frame with these pad bits (the SNES pad's own bits). Returns a sum of
/// the frame's picture; *sound (when not NULL) gets a sum of its sound.
uint32_t corehost_frame(uint32_t pad, uint32_t* sound);

/// The share of a sample that waits for the next frame goes: as in a
/// program that has just started. (How many samples a frame mixes is the
/// harness's count, not the machine's, and a game can hear the difference.)
void corehost_even_sound(void);

/// The machine from its beginning, as the menu's Restart does it
void corehost_restart(void);

/// The picture of the last frame: 16 bits a pixel, `stride` pixels a line
const uint16_t* corehost_picture(int* width, int* height, int* stride);

/// Writes the last picture as a PPM file
bool corehost_ppm(const char* path);

/// The bytes of the game's battery RAM, 0 for a game without
size_t corehost_battery_size(void);
