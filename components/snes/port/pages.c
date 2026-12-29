// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#include "pages.h"

#include <string.h>

#include "crashlog.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gamemenu.h"
#include "tpk_display.h"
#include "tpk_menu.h"

static char const TAG[] = "pages";

static uint16_t*       pictures[2];  // TPK_MENU_W x TPK_MENU_H: one on the panel, one to draw into
static const uint16_t* shown;
static settings_t      settings;
static bool            dirty;
static void (*app_idle)(void);
static int64_t  draw_from;
static uint32_t drawn, longest_us;

// tpk_menu_config_t.picture: a picture that the panel does not read
static uint16_t* page_picture(void) {
    for (;;) {
        for (int i = 0; i < 2; i++) {
            if (!tpk_display_picture_busy(pictures[i])) {
                draw_from = esp_timer_get_time();
                return pictures[i];
            }
        }
        vTaskDelay(1);
    }
}

// tpk_menu_config_t.show: square pixels, one for one on the panel
static void page_show(const uint16_t* picture) {
    const uint32_t us = (uint32_t)(esp_timer_get_time() - draw_from);
    drawn++;
    if (us > longest_us) {
        longest_us = us;
    }
    shown = picture;
    tpk_display_set_pixel_aspect(1.0f);
    tpk_display_set_max_scale(0.0f);
    tpk_display_present_async_sized(picture, TPK_MENU_W, TPK_MENU_H, TPK_MENU_W);
}

static void page_idle(void) {
    crashlog_progress();  // the menu waits for the player: that is no stall
    if (app_idle != NULL) {
        app_idle();
    }
}

static tpk_menu_config_t config = {
    .machine = "SNES",
    .picture = page_picture,
    .show    = page_show,
    .volume  = gamemenu_volume_key,
    .idle    = page_idle,
    .root    = PAGES_SD,
    // (no accent and no mark: the common blue of the emulators)
};

bool pages_init(void) {
    if (tpk_display_init(TPK_MENU_W, TPK_MENU_H) != ESP_OK) {
        ESP_LOGE(TAG, "The display did not start");
        return false;
    }
    for (int i = 0; i < 2; i++) {
        pictures[i] = tpk_display_alloc_buffer(TPK_MENU_W, TPK_MENU_H);
        if (pictures[i] == NULL) {
            ESP_LOGE(TAG, "No memory for the menu's pictures");
            return false;
        }
    }
    gamemenu_keys(&config.keys, &config.key_count);
    tpk_menu_init(&config);
    if (!settings_load(&settings, PAGES_CHOICES)) {
        ESP_LOGI(TAG, "No %s yet: the choices are as the app comes", PAGES_CHOICES);
    }
    dirty = false;
    return true;
}

settings_t* pages_settings(void) {
    return &settings;
}

void pages_settings_changed(void) {
    dirty = true;
}

bool pages_settings_take(settings_t* copy) {
    if (!dirty) {
        return false;
    }
    *copy = settings;
    dirty = false;
    return true;
}

void pages_settings_save(void) {
    if (!dirty) {
        return;
    }
    if (settings_save(&settings, PAGES_CHOICES)) {
        dirty = false;
    } else {
        ESP_LOGW(TAG, "The choices were not written to %s", PAGES_CHOICES);
    }
}

void pages_set_idle(void (*idle)(void)) {
    app_idle = idle;
}

const uint16_t* pages_shown(void) {
    return shown;
}

void pages_stats(uint32_t* count, uint32_t* longest, bool restart) {
    *count   = drawn;
    *longest = longest_us;
    if (restart) {
        drawn = longest_us = 0;
    }
}
