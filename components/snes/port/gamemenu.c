// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#include "gamemenu.h"
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

enum {
    ROW_BACK,
    ROW_SAVE,
    ROW_LOAD,
    ROW_OPTIONS,
    ROW_OTHER,
    ROW_LEAVE
};
enum {
    OPT_VOLUME,
    OPT_PICTURE,
    OPT_KEYS,
    OPT_RESTART
};
enum {
    GO_ON,
    CLOSED,
    RESTART
};

#define APP_NAME "Super Nintendo"

#define MAX_ROWS 6
typedef struct {
    tpk_row_t rows[MAX_ROWS];
    int       ids[MAX_ROWS];
    int       count;
    char      slot[40];
} page_t;

static gamemenu_host_t* shown;           // the host of the menu that shows now
static char             volume_text[8];  // the Volume row's value: the volume keys change it while the page stands

static tpk_row_t* add(page_t* p, int id, const char* label) {
    tpk_row_t* row = &p->rows[p->count];
    memset(row, 0, sizeof(*row));
    row->label         = label;
    p->ids[p->count++] = id;
    return row;
}

static tpk_row_t* add_value(page_t* p, int id, const char* label, const char* value, const char* help) {
    tpk_row_t* row = add(p, id, label);
    row->value     = value;
    row->change    = true;
    row->help      = help;
    return row;
}

static const char* title_of(const gamemenu_host_t* h) {
    return h->game != NULL ? h->game : APP_NAME;
}

// ---- The menu -----------------------------------------------------------------

static void menu_page(gamemenu_host_t* h, page_t* p) {
    p->count = 0;
    if (h->game == NULL) {
        add(p, ROW_BACK, "Back to the list");
        add(p, ROW_OPTIONS, "Options");
        add(p, ROW_LEAVE, "Leave");
        return;
    }
    add(p, ROW_BACK, "Back to the game");
    if (h->states) {
        // The slot stands on the Save and Load rows, with the date of what it holds
        char       when[24];
        const bool used = h->slot(h->all->slot, when, sizeof(when));
        snprintf(p->slot, sizeof(p->slot), "%d   %s", h->all->slot, used ? when : "empty");
        add_value(p, ROW_SAVE, "Save", p->slot, NULL)->quiet = !used;
        add_value(p, ROW_LOAD, "Load", p->slot, NULL)->quiet = !used;
    }
    add(p, ROW_OPTIONS, "Options");
    add(p, ROW_OTHER, "Other game");
    add(p, ROW_LEAVE, "Leave");
}

int gamemenu_volume_step(int volume, int step) {
    volume += 5 * step;
    return volume < 0 ? 0 : volume > 100 ? 100 : volume;
}

static void change_volume(gamemenu_host_t* h, int step) {
    h->all->volume = gamemenu_volume_step(h->all->volume, step);
    snprintf(volume_text, sizeof(volume_text), "%d", h->all->volume);
    h->changed();
}

void gamemenu_volume_key(int step) {
    if (shown != NULL) {
        change_volume(shown, step);
    }
}

static int options(gamemenu_host_t* h, int* row) {
    for (;;) {
        page_t p = {0};
        snprintf(volume_text, sizeof(volume_text), "%d", h->all->volume);
        add_value(&p, OPT_VOLUME, "Volume", volume_text, NULL);
        add_value(&p, OPT_PICTURE, "Picture", settings_picture_name(h->all->picture), NULL);
        add(&p, OPT_KEYS, "Keys");
        if (h->game != NULL) {
            add(&p, OPT_RESTART, "Restart");
        }
        const tpk_did_t did = tpk_menu_list("Options", p.rows, p.count, row);
        if (did == TPK_CLOSE) return CLOSED;
        if (did == TPK_BACK) return GO_ON;
        // Enter on a value is the next one
        const int step = did == TPK_LEFT ? -1 : 1;
        switch (p.ids[*row]) {
            case OPT_VOLUME:
                change_volume(h, step);
                break;
            case OPT_PICTURE:
                h->all->picture = (h->all->picture + PICTURE_MODES + step) % PICTURE_MODES;
                h->changed();
                break;
            case OPT_KEYS:
                if (tpk_menu_keys() == TPK_CLOSE) return CLOSED;
                break;
            case OPT_RESTART: {
                const tpk_did_t answer = tpk_menu_ask(
                    title_of(h), "Restart the game?",
                    "It starts from its beginning.\nWhat the game did not save itself is lost.", "Restart");
                if (answer == TPK_CHOOSE) return RESTART;
                if (answer == TPK_CLOSE) return CLOSED;
                break;
            }
            default:
                break;
        }
    }
}

// Save or Load was chosen. True: it is done, and the menu closes.
static bool save_or_load(gamemenu_host_t* h, const page_t* p, int row, bool save) {
    static char note[48];
    const int   slot = h->all->slot;
    char        when[24];
    if (!save && !h->slot(slot, when, sizeof(when))) {
        snprintf(note, sizeof(note), "Slot %d is empty", slot);
        tpk_menu_note(note, false);
        return false;
    }
    // The card takes a moment: say so on the page that stands
    snprintf(note, sizeof(note), save ? "Saving in slot %d" : "Loading slot %d", slot);
    tpk_menu_note(note, false);
    tpk_menu_list_show(title_of(h), p->rows, p->count, row);
    const char* why = save ? h->save(slot) : h->load(slot);
    if (why != NULL) {
        tpk_menu_note(why, true);
        return false;
    }
    tpk_menu_note(NULL, false);
    snprintf(h->toast, sizeof(h->toast), save ? "Saved in slot %d" : "Loaded slot %d", slot);
    return true;
}

gamemenu_did_t gamemenu_run(gamemenu_host_t* h) {
    int            row = 0, option_row = 0;
    gamemenu_did_t result = GAMEMENU_BACK;
    h->toast[0]           = '\0';
    shown                 = h;
    for (;;) {
        page_t p;
        menu_page(h, &p);
        const tpk_did_t did = tpk_menu_list(title_of(h), p.rows, p.count, &row);
        if (did == TPK_CLOSE || did == TPK_BACK) {
            break;
        }
        const int id = p.ids[row];
        if (id == ROW_SAVE || id == ROW_LOAD) {
            if (did == TPK_CHOOSE) {
                if (save_or_load(h, &p, row, id == ROW_SAVE)) break;
            } else {
                h->all->slot = 1 + (h->all->slot - 1 + SLOTS + (did == TPK_LEFT ? -1 : 1)) % SLOTS;
                h->changed();
            }
            continue;
        }
        if (did != TPK_CHOOSE) {
            continue;
        }
        if (id == ROW_BACK) {
            break;
        }
        if (id == ROW_LEAVE) {
            result = GAMEMENU_LEAVE;
            break;
        }
        if (id == ROW_OPTIONS) {
            const int went = options(h, &option_row);
            if (went == CLOSED) break;
            if (went == RESTART) {
                result = GAMEMENU_RESTART;
                break;
            }
        }
        if (id == ROW_OTHER) {
            char now[SETTINGS_PATH_LEN];
            snprintf(now, sizeof(now), "%s", h->path);
            const tpk_did_t picked = tpk_menu_pick(h->path, h->path_size, h->types);
            if (picked == TPK_CLOSE) break;
            if (picked == TPK_CHOOSE) {
                // The game that runs, chosen again: it goes on
                result = strcmp(now, h->path) == 0 ? GAMEMENU_BACK : GAMEMENU_OTHER;
                break;
            }
        }
    }
    shown = NULL;
    return result;
}

gamemenu_did_t gamemenu_start(gamemenu_host_t* h) {
    for (;;) {
        if (tpk_menu_pick(h->path, h->path_size, h->types) == TPK_CHOOSE) {
            return GAMEMENU_OTHER;
        }
        // Back, or the power button: the menu, for Options and Leave
        if (gamemenu_run(h) == GAMEMENU_LEAVE) {
            return GAMEMENU_LEAVE;
        }
    }
}

void gamemenu_show(gamemenu_host_t* h) {
    page_t p;
    menu_page(h, &p);
    tpk_menu_list_show(title_of(h), p.rows, p.count, 0);
}

void gamemenu_loading(const char* name) {
    tpk_menu_note("Loading", false);
    tpk_menu_list_show(name, NULL, 0, -1);
    tpk_menu_note(NULL, false);
}

// ---- The keys -----------------------------------------------------------------

static const tpk_key_row_t keys[] = {
    {"Move", "Arrow keys", "D-pad or left stick"},
    {"B  A", "Z  X, or the space bars", "Bottom, right button"},
    {"Y  X", "A  S", "Left, top button"},
    {"L  R", "Q  W", "L1, R1"},
    {"Start", "Enter", "Start"},
    {"Select", "Backspace or Tab", "Select"},
    {"Menu", "Power or Esc", "Home, or Select with Start"},
    {"Menu, by mouse", "Right button", ""},
    {"Save, load", "F2, F3", "In the menu"},
    {"Picture size", "F4", "In Options"},
    {"Reset button", "F1, held 2 seconds", ""},
    {"Volume", "Volume keys", "In Options"},
};

void gamemenu_keys(const tpk_key_row_t** rows, int* count) {
    *rows  = keys;
    *count = (int)(sizeof(keys) / sizeof(keys[0]));
}

// ---- Files --------------------------------------------------------------------

bool gamemenu_first_game(const char* folder, const char* types, char* path, size_t size) {
    char first[256] = "";
    DIR* dir        = opendir(folder);
    if (dir != NULL) {
        struct dirent* entry;
        while ((entry = readdir(dir)) != NULL) {
            const char* dot = strrchr(entry->d_name, '.');
            if (entry->d_name[0] == '.' || dot == NULL || strlen(entry->d_name) >= sizeof(first)) {
                continue;
            }
            const size_t len   = strlen(dot + 1);
            bool         found = false;
            for (const char* t = types; *t != '\0' && !found;) {
                const size_t n  = strcspn(t, " ");
                found           = n == len && strncasecmp(t, dot + 1, n) == 0;
                t              += n + strspn(t + n, " ");
            }
            // The order of the list: by name, capitals as small letters
            const int order = strcasecmp(entry->d_name, first);
            if (found && (first[0] == '\0' || order < 0 || (order == 0 && strcmp(entry->d_name, first) < 0))) {
                strcpy(first, entry->d_name);
            }
        }
        closedir(dir);
    }
    if (first[0] == '\0' || strlen(folder) + strlen(first) + 2 > size) {
        snprintf(path, size, "%s", folder);
        return false;
    }
    snprintf(path, size, "%s/%s", folder, first);
    return true;
}

bool gamemenu_base_name(const char* path, char* base, size_t size) {
    const char* slash = strrchr(path, '/');
    const char* name  = slash != NULL ? slash + 1 : path;
    const char* dot   = strrchr(name, '.');
    const size_t len  = dot != NULL && dot != name ? (size_t)(dot - name) : strlen(name);
    if (len == 0 || len >= size) {
        return false;
    }
    memcpy(base, name, len);
    base[len] = '\0';
    return true;
}

// ---- Errors -------------------------------------------------------------------

bool gamemenu_no_card(void) {
    return tpk_menu_ask(APP_NAME, "There is no SD card",
                        "The games are read from the card. Put your own ROM files\n"
                        "(files that end in .sfc or .smc) in the folder /snes.",
                        NULL) == TPK_CLOSE;
}

bool gamemenu_no_games(void) {
    return tpk_menu_ask(APP_NAME, "No games found in /snes on the SD card",
                        "The emulator comes without games. Put your own ROM files\n"
                        "(files that end in .sfc or .smc) in the folder /snes.\n"
                        "The list that comes next starts there: a game in another\n"
                        "folder of the card can be chosen too.",
                        NULL) == TPK_CLOSE;
}

bool gamemenu_not_loaded(const char* name, const char* why) {
    return tpk_menu_ask(name, "This game does not start", why, NULL) == TPK_CLOSE;
}
