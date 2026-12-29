// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "safefile.h"

void settings_defaults(settings_t* s) {
    s->picture = PICTURE_FILL;
    s->volume  = 100;  // as version 0.2.1 started
    s->slot    = 1;
    s->start   = false;
    s->game[0] = '\0';
}

static int in_range(int value, int low, int high, int otherwise) {
    return value >= low && value <= high ? value : otherwise;
}

bool settings_load(settings_t* s, const char* path) {
    settings_defaults(s);
    char       text[256 + SETTINGS_PATH_LEN];
    const long got = safefile_read(path, text, sizeof(text) - 1);
    if (got < 0) {
        return false;
    }
    text[got] = '\0';
    for (char* line = strtok(text, "\r\n"); line != NULL; line = strtok(NULL, "\r\n")) {
        char* eq = strchr(line, '=');
        if (eq == NULL) {
            continue;
        }
        *eq             = '\0';
        const int value = atoi(eq + 1);
        if (strcmp(line, "picture") == 0) {
            s->picture = in_range(value, 0, PICTURE_MODES - 1, s->picture);
        } else if (strcmp(line, "volume") == 0) {
            s->volume = in_range(value, 0, 100, s->volume);
        } else if (strcmp(line, "slot") == 0) {
            s->slot = in_range(value, 1, SLOTS, s->slot);
        } else if (strcmp(line, "start") == 0) {
            s->start = value != 0;
        } else if (strcmp(line, "game") == 0 && strlen(eq + 1) < sizeof(s->game)) {
            strcpy(s->game, eq + 1);
        }
    }
    return true;
}

bool settings_save(const settings_t* s, const char* path) {
    char      text[256 + SETTINGS_PATH_LEN];
    const int n = snprintf(text, sizeof(text), "picture=%d\nvolume=%d\nslot=%d\nstart=%d\ngame=%s\n", s->picture,
                           s->volume, s->slot, s->start ? 1 : 0, s->game);
    return n > 0 && (size_t)n < sizeof(text) && safefile_write(path, text, (size_t)n);
}

const char* settings_picture_name(int picture) {
    switch (picture) {
        case PICTURE_WHOLE: return "whole pixels";
        case PICTURE_TV: return "television shape";
        default: return "fill the panel";
    }
}
