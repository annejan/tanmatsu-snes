// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The app's menu (components/snes/port/gamemenu.c) on the PC, through the
// badge's own input structures: the port kit's scripted badge
// (tpk_menu/test/script.h) plays every page three times, by the keys only,
// by a gamepad only and by a mouse only, and each must do the same things.
// The app's work (saving, loading, options) is a stand-in that writes down
// what it was asked. After tanmatsu-picodrive tools/host/test_menu.c.
//   menutest <scratch folder> [folder for pictures]
// The games on the made-up card are empty files with made-up names.
#include <sys/stat.h>
#include <unistd.h>
#include "gamemenu.h"
#include "script.h"
#include "tpk_menu_draw.h"

static int failed, checks;
#define CHECK(what)                                                           \
    do {                                                                      \
        checks++;                                                             \
        if (!(what)) {                                                        \
            printf("FAILED %s, line %d: %s\n", script_test, __LINE__, #what); \
            failed++;                                                         \
        }                                                                     \
    } while (0)

// ---- The app's side ------------------------------------------------------------

static char card[200];  // the folder that stands for the SD card
static char did_log[600];
static void did(const char* format, int number) {
    const size_t n = strlen(did_log);
    snprintf(did_log + n, sizeof(did_log) - n, format, number);
}

static settings_t all;
static char       path[SETTINGS_PATH_LEN];
static bool       slot_used[SLOTS + 1];
static bool       save_fails;

static bool app_slot(int slot, char* text, size_t size) {
    static const char* const when[SLOTS + 1] = {"", "27 Dec 14:32", "28 Dec 09:10", "26 Dec 21:05", "28 Dec 09:10"};
    snprintf(text, size, "%s", when[slot]);
    return slot_used[slot];
}

static const char* app_save(int slot) {
    did("save %d; ", slot);
    if (save_fails) {
        return "Not saved: the card did not take it";
    }
    slot_used[slot] = true;
    return NULL;
}

static const char* app_load(int slot) {
    did("load %d; ", slot);
    return NULL;
}

static void app_changed(void) {
    did("changed%.0d; ", 0);
}

static gamemenu_host_t host = {
    .all       = &all,
    .path      = path,
    .path_size = sizeof(path),
    .types     = "sfc smc swc fig",
    .slot      = app_slot,
    .save      = app_save,
    .load      = app_load,
    .changed   = app_changed,
};

static tpk_menu_config_t config = {
    .machine = "SNES",
    .picture = script_picture,
    .show    = script_show,
    .volume  = gamemenu_volume_key,
    // (no accent and no mark, as the app: the common blue)
};

// ---- The card ------------------------------------------------------------------

// The rows of the list in /snes: "..", "saves/", and these, by name
static const char* const games[] = {"Air Garden.sfc", "Bramble Run (Europe).sfc", "Copper Canyon.smc",
                                    "Glass Harbour.sfc", "Moss.sfc",               "night ferry.fig"};
#define FILE_ROWS  8
#define FIRST_GAME 2
#define COPPER     4

static void make_card(const char* scratch) {
    char name[600];
    snprintf(card, sizeof(card), "%s/sd", scratch);
    snprintf(name, sizeof(name), "rm -rf '%s'", card);
    if (system(name) != 0) exit(1);
    static const char* const folders[] = {"", "/snes", "/snes/saves", "/empty"};
    for (size_t i = 0; i < sizeof(folders) / sizeof(folders[0]); i++) {
        snprintf(name, sizeof(name), "%s%s", card, folders[i]);
        mkdir(name, 0777);
    }
    for (size_t i = 0; i < sizeof(games) / sizeof(games[0]); i++) {
        snprintf(name, sizeof(name), "%s/snes/%s", card, games[i]);
        fclose(fopen(name, "w"));
    }
    snprintf(name, sizeof(name), "%s/snes/notes.txt", card);  // not a game: not in the list
    fclose(fopen(name, "w"));
    snprintf(name, sizeof(name), "%s/snes/saves/Copper Canyon.sav", card);  // nor is a save
    fclose(fopen(name, "w"));
    config.root = card;
}

// ---- The same things by each device ----------------------------------------------

typedef enum {
    BY_KEYS,
    BY_PAD,
    BY_MOUSE
} by_t;
static const char* const by_name[] = {"keys", "pad", "mouse"};
static by_t              by;
static tpk_page_t        now;  // the page the player is on, as far as the place of its rows goes: for the mouse
static tpk_row_t         now_rows[16];
static int               now_row;  // the chosen row, for the keys and the pad
static char              now_text[16];

// The player is on a page with `count` rows, of which those in `values` (a
// bit each) have a value to change; `lines` of text over the rows of a
// question or an error (0: none); `row`: the row that is chosen.
static void on(int count, unsigned values, bool dense, int lines, int row) {
    memset(now_rows, 0, sizeof(now_rows));
    for (int i = 0; i < count; i++) {
        now_rows[i].label = "";
        if (values >> i & 1) {
            now_rows[i].value  = "";
            now_rows[i].change = true;
        }
    }
    now_text[0] = '\0';
    for (int i = 1; i < lines; i++) strcat(now_text, "\n");
    if (lines > 0) strcat(now_text, ".");
    now = (tpk_page_t){.rows = now_rows, .count = count, .dense = dense};
    if (lines > 0) {
        now.head = "?";
        now.text = now_text;
    }
    now_row = row;
}
static void on_menu(void) {
    on(6, 0x06, false, 0, 0);
}
static void on_options(void) {
    on(4, 0x03, false, 0, 0);
}
static void on_files(int count, int row) {
    on(count, 0, true, 0, row);
}

// Moves the pointer onto a part of a row
static void mouse_row(int row, tpk_part_t part) {
    for (int y = 0; y < TPK_MENU_H; y += 2) {
        for (int x = 30; x < TPK_MENU_W - 30; x += 6) {
            tpk_part_t got;
            if (tpk_menu_row_at(&now, x, y, &got) == row && got == part) {
                mouse_to(x + 2, y + 6);
                return;
            }
        }
    }
    printf("FAILED %s: row %d is not on the page\n", script_test, row);
    exit(1);
}

// Goes to a row of the page, from the row the player is on
static void go(int row) {
    if (by == BY_MOUSE) mouse_row(row, TPK_PART_ROW);
    for (; now_row < row; now_row++) {
        if (by == BY_KEYS) key(BSP_INPUT_NAVIGATION_KEY_DOWN);
        if (by == BY_PAD) pad("d");
    }
    for (; now_row > row; now_row--) {
        if (by == BY_KEYS) key(BSP_INPUT_NAVIGATION_KEY_UP);
        if (by == BY_PAD) pad("u");
    }
    now_row = row;
}
static void choose(void) {
    if (by == BY_KEYS) key(BSP_INPUT_NAVIGATION_KEY_RETURN);
    if (by == BY_PAD) pad("a");  // the bottom button
    if (by == BY_MOUSE) {
        mouse_row(now_row, TPK_PART_ROW);  // not on its value: a click there changes it
        click(1);
    }
}
static void back(void) {
    if (by == BY_KEYS) key(BSP_INPUT_NAVIGATION_KEY_ESC);
    if (by == BY_PAD) pad("b");  // the right button
    if (by == BY_MOUSE) click(2);
}
// Back to the game from any page: the power button, the pad's Home. A mouse
// has no such button: it goes back a page, `pages` times.
static void close_menu(int pages) {
    if (by == BY_KEYS) power();
    if (by == BY_PAD) pad("h");
    for (int i = 0; by == BY_MOUSE && i < pages; i++) click(2);
}
// Left or right on the row the player is on
static void change(int step) {
    if (by == BY_KEYS) key(step < 0 ? BSP_INPUT_NAVIGATION_KEY_LEFT : BSP_INPUT_NAVIGATION_KEY_RIGHT);
    if (by == BY_PAD) pad(step < 0 ? "l" : "r");
    if (by == BY_MOUSE) {
        mouse_row(now_row, step < 0 ? TPK_PART_LESS : TPK_PART_MORE);
        click(1);
    }
}
static void shot_by(const char* name) {
    char full[48];
    snprintf(full, sizeof(full), "%s-%s", name, by_name[by]);
    shot(full);
}

static void expect(const char* log) {
    checks++;
    if (strcmp(did_log, log) != 0) {
        printf("FAILED %s:\n  did:    %s\n  expect: %s\n", script_test, did_log, log);
        failed++;
    }
}

static bool path_is(const char* on_card) {
    return strncmp(path, card, strlen(card)) == 0 && strcmp(path + strlen(card), on_card) == 0;
}

// A game runs and the menu opens
static void begin(const char* test) {
    static char name[80];
    snprintf(name, sizeof(name), "%s by %s", test, by_name[by]);
    host.game      = "Copper Canyon";
    host.states    = true;
    config.machine = "SNES";
    gamemenu_keys(&config.keys, &config.key_count);
    tpk_menu_init(&config);  // no list stands anywhere
    script_begin(name);
    wait_ms(30);  // the menu opens: the player needs a moment
    tpk_menu_device(by == BY_KEYS ? TPK_KEYS : by == BY_PAD ? TPK_PAD : TPK_MOUSE);
    settings_defaults(&all);
    snprintf(path, sizeof(path), "%s/snes/Copper Canyon.smc", card);
    memset(slot_used, 0, sizeof(slot_used));
    slot_used[1] = slot_used[3] = true;
    save_fails                  = false;
    did_log[0]                  = '\0';
    on_menu();
}

// The app starts and no game runs
static void begin_start(const char* test) {
    begin(test);
    host.game = NULL;
    CHECK(gamemenu_first_game("", host.types, path, sizeof(path)) == false);
    char folder[300];
    snprintf(folder, sizeof(folder), "%s/snes", card);
    CHECK(gamemenu_first_game(folder, host.types, path, sizeof(path)));
    CHECK(path_is("/snes/Air Garden.sfc"));
    on_files(FILE_ROWS, FIRST_GAME);
}

static void every_page(void) {
    // Back to the game: the first row is chosen
    begin("back to the game");
    if (by == BY_MOUSE) go(0);
    shot_by("menu");
    choose();
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    expect("");
    CHECK(host.toast[0] == '\0');

    // The power button, the pad's Home and the right mouse button close it
    begin("closes");
    close_menu(1);
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    // ... and so does the way back
    begin("back closes");
    back();
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);

    // Save in slot 3: two to the right on the row. The menu closes, with a
    // line for over the game.
    begin("save in slot 3");
    go(1);
    shot_by("menu-save");
    change(1);
    shot_by("menu-save-empty");  // slot 2 holds nothing
    change(1);
    choose();
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    expect("changed; changed; save 3; ");
    CHECK(all.slot == 3 && strcmp(host.toast, "Saved in slot 3") == 0);

    // A save that fails: the menu stays and says why
    begin("a save that fails");
    save_fails = true;
    go(1);
    choose();
    shot_by("menu-not-saved");
    back();
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    expect("save 1; ");
    CHECK(host.toast[0] == '\0');

    // Load: slot 4 is empty (one to the left, round the end) and the menu
    // says so; slot 3 loads
    begin("load");
    slot_used[2] = true;  // so that a step the wrong way would load
    go(2);
    change(-1);
    choose();
    shot_by("menu-load-empty");
    change(-1);
    choose();
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    expect("changed; changed; load 3; ");
    CHECK(all.slot == 3 && strcmp(host.toast, "Loaded slot 3") == 0);

    // Options: every value, then Leave
    begin("options");
    go(3);
    choose();
    on_options();
    if (by == BY_MOUSE) go(0);
    shot_by("options");
    change(-1);  // volume 95
    change(-1);  // 90
    change(1);   // 95
    go(1);
    change(1);  // picture: whole pixels
    shot_by("options-picture");
    change(1);  // television shape
    change(1);  // round the end: fill the panel
    change(-1);  // and back round it: television shape
    back();
    on_menu();
    now_row = 3;
    go(5);
    choose();
    CHECK(gamemenu_run(&host) == GAMEMENU_LEAVE);
    expect("changed; changed; changed; changed; changed; changed; changed; ");
    CHECK(all.volume == 95 && all.picture == PICTURE_TV);

    // The volume stops at 0 and at 100
    begin("volume ends");
    go(3);
    choose();
    on_options();
    change(1);
    CHECK(gamemenu_volume_step(100, 1) == 100 && gamemenu_volume_step(0, -1) == 0);
    CHECK(gamemenu_volume_step(50, 1) == 55 && gamemenu_volume_step(50, -1) == 45);
    close_menu(2);
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    CHECK(all.volume == 100);

    // Enter, the pad's bottom button or a click on a value's row is its next value
    begin("choose changes");
    go(3);
    choose();
    on_options();
    go(1);
    choose();
    close_menu(2);
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    expect("changed; ");
    CHECK(all.picture == PICTURE_WHOLE);

    // The keys, and back from them; then Restart: first no, then yes
    begin("keys and restart");
    go(3);
    choose();
    on_options();
    go(2);
    choose();
    shot_by("keys");
    back();
    go(3);
    choose();
    on(2, 0, false, 2, 0);
    wait_ms(600);
    if (by == BY_MOUSE) go(0);
    shot_by("restart");
    choose();  // "No" is chosen
    on_options();
    now_row = 3;
    if (by == BY_MOUSE) go(3);
    choose();
    on(2, 0, false, 2, 0);
    wait_ms(600);
    go(1);
    choose();
    CHECK(gamemenu_run(&host) == GAMEMENU_RESTART);
    expect("");

    // Other game: the list stands at the game that runs. The next one is chosen.
    begin("other game");
    go(4);
    choose();
    on_files(FILE_ROWS, COPPER);
    if (by == BY_MOUSE) go(COPPER);
    shot_by("files");
    go(COPPER + 1);
    choose();
    CHECK(gamemenu_run(&host) == GAMEMENU_OTHER);
    CHECK(path_is("/snes/Glass Harbour.sfc"));

    // The game that runs, chosen again, goes on. Back from the list is the
    // menu again; the power button in the list is the game.
    begin("the same game");
    go(4);
    choose();
    on_files(FILE_ROWS, COPPER);
    choose();
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    CHECK(path_is("/snes/Copper Canyon.smc"));
    begin("back from the list");
    go(4);
    choose();
    on_files(FILE_ROWS, COPPER);
    back();
    on_menu();
    now_row = 4;
    go(5);
    choose();
    CHECK(gamemenu_run(&host) == GAMEMENU_LEAVE);
    CHECK(path_is("/snes/Copper Canyon.smc"));
    begin("the list closes");
    go(4);
    choose();
    close_menu(2);
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);

    // A folder in the list: into "saves" (nothing there is a game), and up
    // again with ".."; the list stands on "saves/" then
    begin("a folder and back");
    go(4);
    choose();
    on_files(FILE_ROWS, COPPER);
    go(1);
    choose();
    on_files(1, 0);
    if (by == BY_MOUSE) go(0);
    shot_by("files-folder");
    choose();
    on_files(FILE_ROWS, 1);
    go(FILE_ROWS - 1);
    choose();
    CHECK(gamemenu_run(&host) == GAMEMENU_OTHER);
    CHECK(path_is("/snes/night ferry.fig"));

    // A game with an expansion chip: no Save and no Load
    begin("a game with a chip");
    host.states = false;
    on(4, 0, false, 0, 0);
    if (by == BY_MOUSE) go(0);
    shot_by("menu-chip");
    go(1);
    choose();
    on_options();
    if (by == BY_MOUSE) go(0);
    change(-1);
    back();
    on(4, 0, false, 0, 1);
    go(3);
    choose();
    CHECK(gamemenu_run(&host) == GAMEMENU_LEAVE);
    expect("changed; ");
    CHECK(all.volume == 95 && all.slot == 1);

    // The start, with no game: the list, on the first game. Back is the menu
    // with Options and Leave; its first row is the list again, where it
    // stood. A file there is the game.
    begin_start("the start");
    if (by == BY_MOUSE) go(FIRST_GAME);
    shot_by("start-files");
    go(FIRST_GAME + 1);
    back();
    on(3, 0, false, 0, 0);
    if (by == BY_MOUSE) go(0);
    shot_by("start-menu");
    go(1);
    choose();
    on(3, 0x03, false, 0, 0);
    if (by == BY_MOUSE) go(0);
    shot_by("start-options");
    change(-1);
    go(2);
    choose();  // the keys
    back();
    back();
    on(3, 0, false, 0, 1);
    go(0);
    choose();
    on_files(FILE_ROWS, FIRST_GAME + 1);
    if (by == BY_MOUSE) go(FIRST_GAME + 1);
    choose();
    CHECK(gamemenu_start(&host) == GAMEMENU_OTHER);
    expect("changed; ");
    CHECK(all.volume == 95);
    CHECK(path_is("/snes/Bramble Run (Europe).sfc"));

    // The first game is one press away
    begin_start("the first game");
    choose();
    CHECK(gamemenu_start(&host) == GAMEMENU_OTHER);
    CHECK(path_is("/snes/Air Garden.sfc"));

    // ... and Leave is the last row there too: Up from the first row
    begin_start("leave from the start");
    close_menu(1);
    on(3, 0, false, 0, 0);
    if (by == BY_MOUSE) {
        go(2);
    } else {
        if (by == BY_KEYS) key(BSP_INPUT_NAVIGATION_KEY_UP);
        if (by == BY_PAD) pad("u");
        now_row = 2;
    }
    choose();
    CHECK(gamemenu_start(&host) == GAMEMENU_LEAVE);

    // A card with no game in /snes: the list shows the folder, and says so
    begin("no games in the folder");
    host.game = NULL;
    char folder[300];
    snprintf(folder, sizeof(folder), "%s/empty", card);
    CHECK(!gamemenu_first_game(folder, host.types, path, sizeof(path)));
    CHECK(path_is("/empty"));
    on_files(1, 0);
    if (by == BY_MOUSE) go(0);
    shot_by("start-empty");
    choose();  // "..": the card
    on_files(2, 0);
    go(1);
    choose();  // snes/
    on_files(FILE_ROWS, 0);
    go(COPPER);
    choose();
    CHECK(gamemenu_start(&host) == GAMEMENU_OTHER);
    CHECK(path_is("/snes/Copper Canyon.smc"));

    // The errors: one row, "Back"
    begin("no card");
    on(1, 0, false, 2, 0);
    wait_ms(600);
    if (by == BY_MOUSE) go(0);
    shot_by("error-no-card");
    choose();
    CHECK(!gamemenu_no_card());
    begin("no games");
    on(1, 0, false, 4, 0);
    wait_ms(600);
    if (by == BY_MOUSE) go(0);
    shot_by("error-no-games");
    choose();
    CHECK(!gamemenu_no_games());
    begin("not loaded");
    on(1, 0, false, 2, 0);
    wait_ms(600);
    if (by == BY_MOUSE) go(0);
    shot_by("error-not-loaded");
    choose();
    CHECK(!gamemenu_not_loaded("night ferry", "This file is not a SNES ROM\n(it is too small or too large)."));
    // ... and the power button there says so, for the app to leave
    begin("not loaded, power");
    on(1, 0, false, 1, 0);
    wait_ms(600);
    if (by == BY_MOUSE) {
        go(0);
        choose();
        CHECK(!gamemenu_not_loaded("night ferry", "Not enough memory for this ROM."));
    } else {
        close_menu(1);
        CHECK(gamemenu_not_loaded("night ferry", "Not enough memory for this ROM."));
    }
}

// What only the keys do
static void test_keys(void) {
    by = BY_KEYS;
    // The volume keys change the volume on every page, and the Volume row
    // shows it at once
    begin("volume keys");
    key(BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN);
    go(3);
    choose();
    key(BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN);
    key(BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN);
    key(BSP_INPUT_NAVIGATION_KEY_VOLUME_UP);
    shot("options-volume-key");
    fn_esc();
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    expect("changed; changed; changed; changed; ");
    CHECK(all.volume == 90);
    // F1 is the page with the keys, from the menu too
    begin("F1");
    key(BSP_INPUT_NAVIGATION_KEY_F1);
    key(BSP_INPUT_NAVIGATION_KEY_ESC);
    key(BSP_INPUT_NAVIGATION_KEY_RETURN);
    CHECK(gamemenu_run(&host) == GAMEMENU_BACK);
    // The picture of the menu for a test with nobody at the badge: it does
    // not wait for a player
    int shown_before = script_shows;
    gamemenu_show(&host);
    CHECK(script_shows == shown_before + 1);
    script_save("menu-shown");
    // The page while a game loads: drawn once, and it does not wait either
    shown_before = script_shows;
    gamemenu_loading("Copper Canyon");
    CHECK(script_shows == shown_before + 1);
    script_save("loading");

    // The names of a game's files
    char base[64];
    CHECK(gamemenu_base_name("/sd/snes/Copper Canyon.smc", base, sizeof(base)) && strcmp(base, "Copper Canyon") == 0);
    CHECK(gamemenu_base_name("/sd/snes/a.b/Bramble Run (Europe).v1.1.sfc", base, sizeof(base)) &&
          strcmp(base, "Bramble Run (Europe).v1.1") == 0);
    CHECK(gamemenu_base_name("Moss", base, sizeof(base)) && strcmp(base, "Moss") == 0);
    CHECK(gamemenu_base_name("/sd/snes/.hidden", base, sizeof(base)) && strcmp(base, ".hidden") == 0);
    CHECK(!gamemenu_base_name("/sd/snes/", base, sizeof(base)));
    CHECK(!gamemenu_base_name("/sd/snes/A name that is longer than the room for it, by a good bit, you see.sfc", base,
                              sizeof(base)));
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    script_shots = argc > 2 ? argv[2] : NULL;
    make_card(argv[1]);
    for (by = BY_KEYS; by <= BY_MOUSE; by++) {
        every_page();
    }
    test_keys();
    script_begin("end");
    if (failed != 0) {
        printf("%d check(s) FAILED of %d\n", failed, checks);
        return 1;
    }
    printf("menu: every page by keys, by pad and by mouse: ok (%d checks, %d pictures drawn)\n", checks, script_shows);
    return 0;
}
