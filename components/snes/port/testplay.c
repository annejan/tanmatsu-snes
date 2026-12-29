// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// A test with nobody at the badge. A test build (make build TEST=1, slug
// test.snes) stands beside the released app, writes only in /sd/snes-test,
// and plays the script below by itself when it starts: it opens the menu,
// saves, loads, changes options, restarts the game, starts the app again
// as "Other game" does, and leaves to the launcher. What happened goes to
// /sd/snes-test/record.txt, a line an event, with pictures of the menu and
// of the game beside it (shot-<part><letter>.raw: tools/shot2png.py of the
// port kit makes a PNG of one). tools/check-record.py reads the record and
// says what passed.
//
// The keys go into the BSP's queue as the keyboard's own task puts them
// there (bsp_input_inject_event()), so the app reads them as a player's.
// There is no gamepad and no mouse in it: those come from USB reports, and
// nothing here can make one (hosttest/inputtest.c and menutest.c do that
// on the PC).
//
// The test has three parts, because the app starts again twice: as "Other
// game" starts it (straight to the game), and as the launcher starts it
// (the list of files). A file (stage.txt) says which part the next start
// is; it is removed when it is read, so a start by hand, or after a crash,
// is always part 1, with a folder that is clean. A watchdog ends a part
// that takes too long: it writes that to the record and goes to the
// launcher.
//
// The game is free homebrew, read from /sd/snes and not changed: Space
// Rescue Squad demo 1.1 by undisbeliever (zlib licence).

#ifdef SNES_TEST

#include "testplay.h"

#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bsp/device.h"
#include "bsp/input.h"
#include "esp_app_desc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "pages.h"
#include "tpk_display.h"
#include "tpk_menu.h"
#include "tpk_panel_refresh.h"

#define GAME   PAGES_GAMES "/Space Rescue Squad demo 1.1 - undisbeliever (game).sfc"
#define RECORD PAGES_DATA "/record.txt"
#define STAGE  PAGES_DATA "/stage.txt"

// A part may take this long, in seconds. Part 1 plays for about 75 s and
// writes ten pictures; parts 2 and 3 about 20 s each. The three together,
// with the starts between them, stay under 6 minutes when every one ends
// by its watchdog.
static const int watchdog_s[] = {140, 70, 70};

// The script: steps with commas between them.
//   800          wait that many milliseconds
//   power esc up down left right enter f2 f3 f4
//                that key of the menu or of the app: a press and its release
//                60 ms later
//   @start @right @b
//                a key of the game (Enter, the right arrow, Z), by scancode;
//                @right*3000 holds it that long
//   menu? play?  wait until the menu shows, or the game runs again (at most
//                10 s: then the part ends as failed)
//   shot         a picture: of the menu when it shows, else of the game
//   "text        a line in the record
//   again        the next start of the app is the next part
//   other        the app does what "Other game" does, with this game
//   list         the app starts again as the launcher starts it: the list
static const char* const scripts[] = {
    // Part 1: a fresh folder, the game from its beginning
    "\"part 1: the game runs from its beginning,6000,shot,"
    "\"the menu opens; Save in slot 2,power,menu?,600,shot,down,right,300,shot,enter,play?,"
    "\"the game goes on: Start and to the right,1500,@start,1500,@start,1000,@right*3000,1000,shot,"
    "\"the menu opens; Load from slot 2,power,menu?,down,down,600,shot,enter,play?,1500,shot,"
    "\"the menu opens; Options: volume 85 and whole pixels,power,menu?,down,down,down,enter,300,"
    "left,left,left,down,right,600,shot,"
    "\"Restart: first No and then Restart,down,down,enter,900,shot,enter,400,enter,900,down,enter,play?,3000,shot,"
    "\"keys in play: F4 for the picture and F2 and F3 for slot 2,f4,1500,shot,@start,2000,f2,2500,@right*1500,f3,2000,"
    "\"the menu opens and closes by Esc,esc,menu?,400,esc,play?,1000,"
    "\"the app starts again as Other game does,again,other,15000",
    // Part 2: the app started again by itself; the choices and the game are as they were left
    "\"part 2: the game goes on where it was left,5000,shot,"
    "\"the menu opens; the slot is still 2,power,menu?,600,shot,"
    "\"Options show the choices that were kept,down,down,down,enter,600,shot,esc,300,esc,play?,800,"
    "\"the app starts again as the launcher starts it,again,list,15000",
    // Part 3: the list of files, which stands on the game that was chosen last
    "\"part 3: the list of files,menu?,800,shot,"
    "\"the game that the list stands on is chosen,enter,play?,5000,shot,"
    "\"the menu opens; Leave,power,menu?,400,down,down,down,down,down,300,enter,15000",
};
#define STAGES ((int)(sizeof(scripts) / sizeof(scripts[0])))
_Static_assert(sizeof(watchdog_s) / sizeof(watchdog_s[0]) == sizeof(scripts) / sizeof(scripts[0]), "a watchdog for each part");

static int           stage = 1;
static volatile bool in_menu;
static volatile int  shot_due;  // a picture is asked for: its number, from 1
static int           shots;
static volatile testplay_ask_t ask;
static volatile bool finished;  // the part ended: the watchdog has nothing to do
static bool          game_found;

// The emulator's task, the saver, the script and the watchdog all write
// lines: one at a time, or two open files append to the same place
static SemaphoreHandle_t record_lock;

void testplay_record(const char* format, ...) {
    const int64_t now = esp_timer_get_time();
    // Not for ever: the watchdog must get to the launcher when the task
    // that holds the lock hangs in the card
    if (record_lock != NULL && xSemaphoreTake(record_lock, pdMS_TO_TICKS(3000)) != pdTRUE) {
        return;
    }
    FILE* f = fopen(RECORD, "a");
    if (f != NULL) {
        fprintf(f, "%7lld ", (long long)(now / 1000));
        va_list args;
        va_start(args, format);
        vfprintf(f, format, args);
        va_end(args);
        fputc('\n', f);
        fclose(f);
    }
    if (record_lock != NULL) {
        xSemaphoreGive(record_lock);
    }
}

static bool ends_in(const char* name, const char* ending) {
    const size_t n = strlen(name), e = strlen(ending);
    return n >= e && strcmp(name + n - e, ending) == 0;
}

// Removes the files of a run before: only the test's own, by their endings,
// in the test's own two folders
static void clean(const char* folder, const char* const* endings) {
    DIR* dir = opendir(folder);
    if (dir == NULL) {
        return;
    }
    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL) {
        for (const char* const* e = endings; *e != NULL; e++) {
            char path[400];
            if (ends_in(entry->d_name, *e) &&
                snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name) < (int)sizeof(path)) {
                unlink(path);
            }
        }
    }
    closedir(dir);
}

static void watchdog_task(void* arg) {
    (void)arg;
    const int limit = watchdog_s[stage - 1];
    for (int s = 0; s < limit && !finished; s++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (!finished) {
        testplay_record("WATCHDOG: part %d did not end in %d s (%s); to the launcher", stage, limit,
                        in_menu ? "the menu shows" : "in play");
        unlink(STAGE);
        bsp_device_restart_to_launcher();
    }
    vTaskDelete(NULL);
}

bool testplay_begin(void) {
    record_lock = xSemaphoreCreateMutex();
    mkdir(PAGES_DATA, 0777);
    FILE* f = fopen(STAGE, "r");
    if (f != NULL) {
        if (fscanf(f, "%d", &stage) != 1 || stage < 1 || stage > STAGES) {
            stage = 1;
        }
        fclose(f);
        unlink(STAGE);  // a start by hand, or after a crash, is part 1 again
    }
    const esp_reset_reason_t why = esp_reset_reason();
    const bool crashed = why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT;
    if (stage == 1 && !crashed) {
        static const char* const own[]   = {".txt", ".raw", ".new", ".tmp", NULL};
        static const char* const saves[] = {".sst", ".sav", ".new", ".tmp", NULL};
        clean(PAGES_DATA, own);
        clean(PAGES_SAVES, saves);
    }
    struct stat st;
    game_found = stat(GAME, &st) == 0;
    const esp_app_desc_t* app = esp_app_get_description();
    testplay_record("part %d of %d begins: version %s, built %s %s, reset reason %d", stage, STAGES, app->version,
                    app->date, app->time, (int)esp_reset_reason());
    if (crashed) {
        // (the record of the run that crashed is kept: no clean-up above)
        testplay_record("FAILED: the run before this one crashed (reset reason %d); to the launcher", (int)why);
        return false;
    }
    if (!game_found) {
        testplay_record("FAILED: the test's game is not on the card: %s", GAME);
        return false;
    }
    // Above the audio task: a part that hangs with its tasks busy still ends
    xTaskCreatePinnedToCore(watchdog_task, "test-watchdog", 4096, NULL, 12, NULL, 1);
    return true;
}

const char* testplay_game(void) {
    return GAME;
}

int testplay_part(void) {
    return stage;
}

void testplay_in_menu(bool on) {
    in_menu = on;
}

// The panel's refreshes, with the seconds in which a picture goes to the
// card kept apart: 768 KB to the card is the test's own doing, and a late
// refresh in that time says nothing about the app.
static tpk_panel_refresh_stats_t apart;  // outside the writing of pictures, since testplay_refreshes()

static void fold(tpk_panel_refresh_stats_t* into) {
    tpk_panel_refresh_stats_t r;
    tpk_panel_refresh_stats(&r, true);
    into->refreshes += r.refreshes;
    into->late      += r.late;
    into->sum_us    += r.sum_us;
    if (r.longest_us > into->longest_us) {
        into->longest_us = r.longest_us;
    }
    if (r.refreshes != 0 && (r.shortest_us < into->shortest_us || into->shortest_us == 0)) {
        into->shortest_us = r.shortest_us;
    }
}

void testplay_refreshes(tpk_panel_refresh_stats_t* out) {
    fold(&apart);
    *out  = apart;
    apart = (tpk_panel_refresh_stats_t){0};
}

static int64_t dump_from;

static void dump_begins(void) {
    fold(&apart);
    dump_from = esp_timer_get_time();
}

static void dump(const char* what, esp_err_t result, const char* path) {
    tpk_panel_refresh_stats_t during = {0};
    fold(&during);
    testplay_record("picture of %s: %s (%s) in %lld ms; while it was written: refreshes %u, late %u, longest gap %u us",
                    what, path, esp_err_to_name(result), (long long)((esp_timer_get_time() - dump_from) / 1000),
                    (unsigned)during.refreshes, (unsigned)during.late, (unsigned)during.longest_us);
    shot_due = 0;
}

static void shot_path(char* path, size_t size) {
    snprintf(path, size, PAGES_DATA "/shot-%d%c.raw", stage, 'a' + (shot_due - 1) % 26);
}

void testplay_menu_idle(void) {
    if (shot_due == 0 || !in_menu || pages_shown() == NULL) {
        return;
    }
    char path[64];
    shot_path(path, sizeof(path));
    dump_begins();
    dump("the menu", tpk_display_dump_picture(path, pages_shown(), TPK_MENU_W, TPK_MENU_H, TPK_MENU_W, false), path);
}

testplay_ask_t testplay_frame(void) {
    if (shot_due != 0 && !in_menu) {
        char path[64];
        shot_path(path, sizeof(path));
        dump_begins();
        dump("the game", tpk_display_dump(path, false), path);
    }
    const testplay_ask_t asked = ask;
    ask                        = TESTPLAY_NOTHING;
    return asked;
}

void testplay_leaving(const char* where) {
    testplay_record("part %d ends: the app leaves to %s", stage, where);
    finished = true;
}

static void press(const char* name, int hold_ms) {
    static const struct {
        const char*                name;
        bsp_input_navigation_key_t key;
    } keys[] = {
        {"esc", BSP_INPUT_NAVIGATION_KEY_ESC},     {"up", BSP_INPUT_NAVIGATION_KEY_UP},
        {"down", BSP_INPUT_NAVIGATION_KEY_DOWN},   {"left", BSP_INPUT_NAVIGATION_KEY_LEFT},
        {"right", BSP_INPUT_NAVIGATION_KEY_RIGHT}, {"enter", BSP_INPUT_NAVIGATION_KEY_RETURN},
        {"f2", BSP_INPUT_NAVIGATION_KEY_F2},       {"f3", BSP_INPUT_NAVIGATION_KEY_F3},
        {"f4", BSP_INPUT_NAVIGATION_KEY_F4},
    };
    static const struct {
        const char* name;
        uint32_t    code;
    } game_keys[] = {
        {"@start", BSP_INPUT_SCANCODE_ENTER},
        {"@right", BSP_INPUT_SCANCODE_ESCAPED_GREY_RIGHT},
        {"@b", BSP_INPUT_SCANCODE_Z},
    };
    bsp_input_event_t event = {0};
    if (strcmp(name, "power") == 0) {
        event.type             = INPUT_EVENT_TYPE_ACTION;
        event.args_action.type = BSP_INPUT_ACTION_TYPE_POWER_BUTTON;
    } else if (name[0] == '@') {
        event.type = INPUT_EVENT_TYPE_SCANCODE;
        for (size_t i = 0; i < sizeof(game_keys) / sizeof(game_keys[0]); i++) {
            if (strcmp(name, game_keys[i].name) == 0) event.args_scancode.scancode = game_keys[i].code;
        }
        if (event.args_scancode.scancode == 0) {
            testplay_record("script: no key \"%s\"", name);
            return;
        }
    } else {
        event.type = INPUT_EVENT_TYPE_NAVIGATION;
        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
            if (strcmp(name, keys[i].name) == 0) event.args_navigation.key = keys[i].key;
        }
        if (event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_NONE) {
            testplay_record("script: no key \"%s\"", name);
            return;
        }
    }
    const uint32_t code = event.args_scancode.scancode;
    for (int down = 1; down >= 0; down--) {
        if (event.type == INPUT_EVENT_TYPE_ACTION) {
            event.args_action.state = down;
        } else if (event.type == INPUT_EVENT_TYPE_SCANCODE) {
            event.args_scancode.scancode = code | (down ? 0 : BSP_INPUT_SCANCODE_RELEASE_MODIFIER);
        } else {
            event.args_navigation.state = down;
        }
        bsp_input_inject_event(&event);
        if (down) vTaskDelay(pdMS_TO_TICKS(hold_ms));
    }
}

// The part cannot go on: say so, and leave
static void give_up(const char* why) {
    testplay_record("FAILED: %s; to the launcher", why);
    unlink(STAGE);
    finished = true;
    bsp_device_restart_to_launcher();
    vTaskDelete(NULL);
}

static void player_task(void* arg) {
    (void)arg;
    for (const char* c = scripts[stage - 1]; *c != '\0';) {
        char         word[96];
        const size_t n = strcspn(c, ",");
        snprintf(word, sizeof(word), "%.*s", (int)(n < sizeof(word) - 1 ? n : sizeof(word) - 1), c);
        c          += n + (c[n] == ',');
        char* star  = word[0] != '"' ? strchr(word, '*') : NULL;
        if (star != NULL) *star = '\0';
        if (word[0] == '"') {
            testplay_record("script: %s", word + 1);
        } else if (word[0] >= '0' && word[0] <= '9') {
            vTaskDelay(pdMS_TO_TICKS(atoi(word)));
        } else if (strcmp(word, "menu?") == 0 || strcmp(word, "play?") == 0) {
            const bool want = word[0] == 'm';
            int        waited = 0;
            for (; in_menu != want && waited < 10000; waited += 20) {
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            if (in_menu != want) {
                give_up(want ? "the menu did not open in 10 s" : "the menu did not close in 10 s");
            }
            vTaskDelay(pdMS_TO_TICKS(150));
        } else if (strcmp(word, "shot") == 0) {
            vTaskDelay(pdMS_TO_TICKS(150));  // what the step before did is on the panel by then
            shot_due = ++shots;
            for (int waited = 0; shot_due != 0; waited += 10) {
                vTaskDelay(pdMS_TO_TICKS(10));
                if (waited > 15000) {
                    give_up("a picture was not written in 15 s");
                }
            }
        } else if (strcmp(word, "again") == 0) {
            FILE* f = fopen(STAGE, "w");
            if (f == NULL) {
                give_up("the test's stage.txt cannot be written");
            }
            fprintf(f, "%d\n", stage + 1);
            fclose(f);
        } else if (strcmp(word, "other") == 0) {
            ask = TESTPLAY_OTHER;
        } else if (strcmp(word, "list") == 0) {
            ask = TESTPLAY_LIST;
        } else {
            press(word, star != NULL ? atoi(star + 1) : 60);
            vTaskDelay(pdMS_TO_TICKS(120));
        }
    }
    // The script ended, and the app is still here: its last step did not leave
    give_up("the script ended and the app did not leave");
}

void testplay_start(void) {
    static bool started;
    if (started) {
        return;  // part 3 began its script at the list
    }
    started = true;
    testplay_record("the script of part %d begins", stage);
    // Core 1: the emulator may keep core 0 to itself for a whole frame
    xTaskCreatePinnedToCore(player_task, "test-player", 4096, NULL, 3, NULL, 1);
}

#endif  // SNES_TEST
