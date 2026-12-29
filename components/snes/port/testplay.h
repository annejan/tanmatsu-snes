// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// A test with nobody at the badge (make build TEST=1): the app plays a
// script by itself and writes down what happened. See testplay.c. In the
// app itself all of this is nothing.
#pragma once

#include "tpk_panel_refresh.h"
#include <stdbool.h>

typedef enum {
    TESTPLAY_NOTHING,
    TESTPLAY_OTHER,  // do what "Other game" does, with the game that runs
    TESTPLAY_LIST,   // start the app again as the launcher starts it: the list
} testplay_ask_t;

#ifdef SNES_TEST
// At the app's start, with the card in: which part of the test this run is,
// a clean folder for the first part, the record, the watchdog. False: this
// run is no part of the test (the game is not on the card, or the run
// before this one crashed): the record says so, and the app leaves.
bool testplay_begin(void);
// The game that the test plays: its path
const char* testplay_game(void);
// Which part of the test this run is, from 1
int testplay_part(void);
// A line in the record: "<milliseconds since the start> <text>"
void testplay_record(const char* format, ...) __attribute__((format(printf, 1, 2)));
// The script begins: when the game runs, or before the list of files. A
// second call does nothing.
void testplay_start(void);
// The menu shows, or not: the script waits for that
void testplay_in_menu(bool on);
// While the menu waits for the player: the picture that the script asked for
void testplay_menu_idle(void);
// In play, once a frame, on the task that draws: the picture that the
// script asked for, and what the script asks of the app
testplay_ask_t testplay_frame(void);
// The app leaves (to the launcher, or to start again): the last line
void testplay_leaving(const char* where);
// The gaps between the panel's refreshes since the last call, without the
// seconds in which a picture went to the card (those are in the picture's
// own line of the record)
void testplay_refreshes(tpk_panel_refresh_stats_t* out);
#else
static inline bool testplay_begin(void) {
    return true;
}
static inline const char* testplay_game(void) {
    return 0;
}
static inline int testplay_part(void) {
    return 0;
}
static inline void testplay_record(const char* format, ...) {
    (void)format;
}
static inline void testplay_start(void) {
}
static inline void testplay_in_menu(bool on) {
    (void)on;
}
static inline void testplay_menu_idle(void) {
}
static inline testplay_ask_t testplay_frame(void) {
    return TESTPLAY_NOTHING;
}
static inline void testplay_leaving(const char* where) {
    (void)where;
}
#endif
