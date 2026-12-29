// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The Super Nintendo's menu: its rows and what they do. The pages, the look
// and the input are the port kit's (tpk_menu); the work is the app's,
// through the functions of gamemenu_host_t. Nothing in here touches the
// hardware, so hosttest/menutest.c plays these same pages on the PC. After
// tanmatsu-picodrive main/gamemenu.c.
//
// The menu:  Back to the game, Save, Load, Options, Other game, Leave.
//            Save and Load are not there for a game with an expansion chip:
//            the core's state does not hold the chip.
// Options:   Volume, Picture, Keys, Restart.
// With no game (the start): the list of files, and behind it Back to the
// list, Options (Volume, Picture, Keys), Leave.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "settings.h"
#include "tpk_menu.h"

typedef enum {
    GAMEMENU_BACK,     // to the game, or to the list when no game runs
    GAMEMENU_OTHER,    // another file is chosen: it is in host->path
    GAMEMENU_RESTART,  // the game from its beginning
    GAMEMENU_LEAVE,    // to the launcher
} gamemenu_did_t;

typedef struct {
    const char* game;    // the game's name, the page's title. NULL: no game runs
    bool        states;  // the rows Save and Load
    settings_t* all;     // volume, picture, slot
    char*       path;    // the game's file, or where the list begins; the chosen file comes back in it
    size_t      path_size;
    const char* types;      // the endings for the list of files, "sfc smc"
    char        toast[48];  // out: a line to show over the game, "" for none

    // When a slot was saved, "27 Dec 14:32". False: it holds nothing.
    bool (*slot)(int slot, char* text, size_t size);
    // Saves to a slot, or loads from one, and returns when that is done.
    // NULL: it worked. Else why not, for the bottom line: a text that stays.
    const char* (*save)(int slot);
    const char* (*load)(int slot);
    // An option changed: do it. The app writes its file when the menu closes.
    void (*changed)(void);
} gamemenu_host_t;

// The menu in a game. Returns what to do next.
gamemenu_did_t gamemenu_run(gamemenu_host_t* host);

// The start, with no game: the list of files, with the menu behind it.
// Returns GAMEMENU_OTHER (a file is chosen) or GAMEMENU_LEAVE.
gamemenu_did_t gamemenu_start(gamemenu_host_t* host);

// Draws the menu's first page and returns: for a picture of it with nobody
// at the badge.
void gamemenu_show(gamemenu_host_t* host);

// A page with the game's name and "Loading" at the bottom, drawn once
void gamemenu_loading(const char* name);

// The page with the keys, for tpk_menu_config_t
void gamemenu_keys(const tpk_key_row_t** keys, int* count);

// For tpk_menu_config_t.volume: the volume keys while the menu shows
void gamemenu_volume_key(int step);

// The next volume, 5 up or down, between 0 and 100
int gamemenu_volume_step(int volume, int step);

// The first file of a folder with one of the endings ("sfc smc"), as the
// list of files sorts them: its whole path goes into `path`, so that the
// list stands on the first game and not on "..". False (and `path` is the
// folder) when it holds none.
bool gamemenu_first_game(const char* folder, const char* types, char* path, size_t size);

// The name of a file without its folders and without its ending: the name
// of a game's saves, and its title. False when it does not fit.
bool gamemenu_base_name(const char* path, char* base, size_t size);

// Errors, each a page with one row "Back". True: the player closed the menu
// with the power button.
bool gamemenu_no_card(void);
bool gamemenu_no_games(void);
bool gamemenu_not_loaded(const char* name, const char* why);
