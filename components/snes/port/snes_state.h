// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The whole machine as one block of bytes, in the core's own state file
// format (snes_state.c).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/// The size of a state of this build: 430656 bytes on the badge
size_t snes_state_bytes(void);

/// Writes the machine as it is now, between two frames. Returns the bytes
/// written, or 0 when `room` is less than snes_state_bytes().
size_t snes_state_to_memory(uint8_t* data, size_t room);

/// True for a state that this build can read: the right length and head
bool snes_state_is_one(const uint8_t* data, size_t size);

/// Reads a state into the machine. False for one that this build cannot
/// read: the machine is then as it was.
bool snes_state_from_memory(const uint8_t* data, size_t size);
