// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The menu on the badge's panel: the port kit's menu (tpk_menu) draws into
// two pictures of 800 x 480 that the kit's display shows, and the player's
// choices live here, with their file on the card. Used by the start
// (main.c, before a game runs) and by the game (snes_port.c).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "settings.h"

// Where the app writes: the saves, the choices, the log. A test build (make
// TEST=1, slug test.snes) has a folder of its own, so that the released
// app's saves and choices stay as they are; it reads the games from the
// same folder as the app.
#define PAGES_SD      "/sd"
#define PAGES_GAMES   PAGES_SD "/snes"
#ifdef SNES_TEST
#define PAGES_DATA    PAGES_SD "/snes-test"
#else
#define PAGES_DATA    PAGES_SD "/snes"
#endif
#define PAGES_SAVES   PAGES_DATA "/saves"
#define PAGES_CHOICES PAGES_DATA "/settings.txt"
#define PAGES_TYPES   "sfc smc swc fig"

// Starts the display for the menu's pictures, and the menu. Reads the
// choices from the card (the defaults when there is no file, or no card).
// False: no memory, or no display.
bool pages_init(void);

// The player's choices. One task changes them at a time: the start's, then
// the emulator's.
settings_t* pages_settings(void);

// A choice changed: the file is written at the next pages_settings_save()
void pages_settings_changed(void);
// Writes the file when a choice changed since it was written. On the task
// that calls: the card takes its time.
void pages_settings_save(void);
// For a task that writes the file itself, with settings_save(): a copy of
// the choices when they changed since they were written (and they count as
// written from here). False: nothing to write.
bool pages_settings_take(settings_t* copy);

// Called while the menu waits for the player, about 100 times a second:
// the app's own work there (a test's pictures). NULL: none.
void pages_set_idle(void (*idle)(void));

// The picture of the menu that went to the panel last, 800 x 480, or NULL
const uint16_t* pages_shown(void);
// How many pictures the menu drew, and the longest time it took to draw one
void pages_stats(uint32_t* pictures, uint32_t* longest_us, bool restart);
