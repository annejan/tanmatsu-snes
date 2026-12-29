// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// What the player chose, kept in a text file on the card ("name=value" a
// line). A file from another version reads as far as its names are known.
// After tanmatsu-picodrive main/settings.c.
#pragma once

#include <stdbool.h>

// PICTURE_FILL is what version 0.2.1 showed: as large as fits, 544 x 476
// for a 256 x 224 picture.
enum { PICTURE_FILL, PICTURE_WHOLE, PICTURE_TV, PICTURE_MODES };

#define SETTINGS_PATH_LEN 256
#define SLOTS             4

typedef struct {
    int  picture;  // PICTURE_*
    int  volume;   // 0-100
    int  slot;     // 1 to SLOTS: the one that Save, Load, F2 and F3 use
    // "Other game" starts the app again, and that start goes straight to
    // the game: this says so, for one start.
    bool start;
    char game[SETTINGS_PATH_LEN];  // the file that was chosen last, "" for none
} settings_t;

void settings_defaults(settings_t* s);
// Defaults for what the file does not say. False when there is no file.
bool settings_load(settings_t* s, const char* path);
bool settings_save(const settings_t* s, const char* path);

const char* settings_picture_name(int picture);
