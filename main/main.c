// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// SNES for Tanmatsu: brings up the badge, lets the player choose a ROM on
// the SD card in the menu's list of files, and hands over to the emulator
// (components/snes). Every page is the port kit's menu (tpk_menu): the
// list, the errors and "Loading" work with the badge's keys, with a USB
// gamepad and with a USB mouse.
//
// "Other game" in the menu starts the app again (the core runs one ROM in
// a run of the app) with the game's file and start=1 in the choices on the
// card: that start goes straight to the game.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "audio.h"
#include "bsp/device.h"
#include "bsp/input.h"
#include "bsp/rtc.h"
#include "bsp/storage.h"
#include "crashlog.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gamemenu.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "pages.h"
#include "sdlog.h"
#include "snes_tanmatsu.h"
#include "testplay.h"
#include "tpk_display.h"
#include "tpk_panel_refresh.h"
#include "usb_hid.h"

static char const TAG[] = "main";

// The BSP owns the SD card. A card that was busy in the launcher a moment ago
// can need a second try.
static esp_err_t mount_sd_card(void) {
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < 3; attempt++) {
        err = bsp_storage_mount(BSP_STORAGE_TYPE_SDCARD, PAGES_SD);
        if (err == ESP_OK) {
            return ESP_OK;
        }
        ESP_LOGW(TAG, "SD mount attempt %d failed: %s", attempt + 1, esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    return err;
}

// The badge's clock and the launcher's time zone, for the day and the time
// on a slot's row. Without them a slot says "saved".
static void set_clock(void) {
    char         zone[64] = "";
    nvs_handle_t nvs;
    if (nvs_open("system", NVS_READONLY, &nvs) == ESP_OK) {
        size_t size = sizeof(zone);
        if (nvs_get_str(nvs, "tz", zone, &size) != ESP_OK) {
            zone[0] = '\0';
        }
        nvs_close(nvs);
    }
    if (zone[0] != '\0') {
        setenv("TZ", zone, 1);
        tzset();
    }
    const esp_err_t res = bsp_rtc_update_time();
    ESP_LOGI(TAG, "Clock: %lld (%s), time zone %s", (long long)time(NULL), esp_err_to_name(res),
             zone[0] != '\0' ? zone : "not set: UTC");
}

// To the launcher, before a game runs
static void leave(void) {
    pages_settings_save();
    if (!tpk_display_present_wait_ms(500)) {
        ESP_LOGW(TAG, "The last picture did not finish in 500 ms");
    }
    usb_hid_stop();
#ifndef SNES_RELEASE
    sdlog_stop();
#endif
    testplay_leaving("the launcher, before a game ran");
    bsp_device_restart_to_launcher();
    for (;;) {
        vTaskDelay(portMAX_DELAY);
    }
}

// An option changed in the menu behind the list
static void start_changed(void) {
    audio_set_volume(pages_settings()->volume);
    pages_settings_changed();
}

static bool is_file(const char* path) {
    struct stat st;
    return path[0] != '\0' && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

void app_main(void) {
    const bool crashed = crashlog_pending();
#if defined(SNES_RELEASE) && !defined(SNES_TEST)
    // A release build keeps no crash report: after a crash, go back to the
    // launcher instead of starting the game again. (A test build goes on to
    // the card first, and writes it in its record.)
    const esp_reset_reason_t reason = esp_reset_reason();
    if (reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT) {
        bsp_device_restart_to_launcher();
        return;
    }
#endif
    esp_err_t res = nvs_flash_init();
    if (res == ESP_ERR_NVS_NO_FREE_PAGES || res == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    const bsp_configuration_t bsp_configuration = {
        .display =
            {
                .requested_color_format = BSP_DISPLAY_COLOR_FORMAT_16_565RGB,
                .num_fbs                = 2,  // the PPA draws into one while the other is on screen
            },
    };
    res = bsp_device_initialize(&bsp_configuration);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize BSP: %s", esp_err_to_name(res));
        bsp_device_restart_to_launcher();
        return;
    }

    const bool card = mount_sd_card() == ESP_OK;
    if (card) {
#ifndef SNES_TEST
        mkdir(PAGES_GAMES, 0777);  // (a test build writes in its own folder only)
#endif
        mkdir(PAGES_DATA, 0777);
#ifndef SNES_RELEASE
        // The P4 has no serial console on the Tanmatsu: keep the log on the card.
        sdlog_start(PAGES_DATA "/log.txt", PAGES_DATA "/log.old.txt");
        // The emulator's own messages, on stdout and stderr. With picolibc, stderr
        // is a plain global pointer that shares one static stream with stdout,
        // and freopen() on that does not take: point them at a new stream
        // instead. sdlog keeps the console it saw at the start.
        // A run that only reports a crash keeps the crashed run's stdout.txt.
        FILE* game_log = crashed ? NULL : fopen(PAGES_DATA "/stdout.txt", "w");
        if (game_log != NULL) {
            setvbuf(game_log, NULL, _IOLBF, 512);
            stderr = game_log;
            stdout = game_log;
        }
        ESP_LOGI(TAG, "SNES for Tanmatsu starting");
        // A crash early in start-up must not take its own report with it: write
        // the previous one now, and get it onto the card.
        crashlog_report();
        crashlog_report_stall();
        sdlog_flush();
#endif
    }
    if (crashed) {
        // This run only reports the crash of the previous one (crashlog.c).
#ifndef SNES_RELEASE
        sdlog_stop();
#endif
        bsp_device_restart_to_launcher();
        return;
    }
#ifdef SNES_TEST
    // A test with nobody at the badge (testplay.c). False: this run cannot
    // be a part of it (no card, no game, or the run before crashed).
    if (!card || !testplay_begin()) {
        bsp_device_restart_to_launcher();
        return;
    }
#endif

    // The display and the menu: every page from here on is the menu's
    set_clock();
    if (!pages_init()) {
        bsp_device_restart_to_launcher();
        return;
    }
    settings_t* all = pages_settings();
    audio_set_volume(all->volume);
    usb_hid_start();
    if (!card) {
        gamemenu_no_card();
        leave();
    }

    static char path[SETTINGS_PATH_LEN];
    bool        chosen = false;
    if (all->start) {
        // "Other game" started the app again: straight to that game, once
        all->start = false;
        pages_settings_changed();
        pages_settings_save();
        if (is_file(all->game)) {
            snprintf(path, sizeof(path), "%s", all->game);
            chosen = true;
        }
    }
#ifdef SNES_TEST
    if (!chosen && testplay_part() == 1) {
        snprintf(path, sizeof(path), "%s", testplay_game());  // part 1 of the test: no list
        chosen = true;
    }
#endif
    if (!chosen) {
        // The list stands on the game that was chosen last, or on the first
        // game of the folder
        if (is_file(all->game)) {
            snprintf(path, sizeof(path), "%s", all->game);
        } else if (!gamemenu_first_game(PAGES_GAMES, PAGES_TYPES, path, sizeof(path))) {
            ESP_LOGI(TAG, "No game in " PAGES_GAMES);
            if (gamemenu_no_games()) {
                leave();
            }
        }
        gamemenu_host_t host = {
            .game      = NULL,
            .all       = all,
            .path      = path,
            .path_size = sizeof(path),
            .types     = PAGES_TYPES,
            .changed   = start_changed,
        };
#ifdef SNES_TEST
        // Part 3 of the test: the script chooses in the list
        tpk_panel_refresh_stats_t refreshes;
        uint32_t                  pictures, slowest_us;
        testplay_refreshes(&refreshes);
        pages_stats(&pictures, &slowest_us, true);
        pages_set_idle(testplay_menu_idle);
        testplay_in_menu(true);
        testplay_start();
#endif
        const gamemenu_did_t did = gamemenu_start(&host);
#ifdef SNES_TEST
        testplay_in_menu(false);
        pages_set_idle(NULL);
        testplay_refreshes(&refreshes);
        pages_stats(&pictures, &slowest_us, true);
        testplay_record("in the list at the start: refreshes %u, late %u, longest gap %u us; menu pictures %u, slowest %u us",
                        (unsigned)refreshes.refreshes, (unsigned)refreshes.late, (unsigned)refreshes.longest_us,
                        (unsigned)pictures, (unsigned)slowest_us);
#endif
        if (did == GAMEMENU_LEAVE) {
            leave();
        }
    }

    // A game is chosen. The list stands on it the next time.
    if (strcmp(all->game, path) != 0) {
        snprintf(all->game, sizeof(all->game), "%s", path);
        pages_settings_changed();
    }
    pages_settings_save();
    static char name[128];
    if (!gamemenu_base_name(path, name, sizeof(name))) {
        snprintf(name, sizeof(name), "Super Nintendo");
    }
    gamemenu_loading(name);
    ESP_LOGI(TAG, "Starting %s", path);
#ifndef SNES_RELEASE
    sdlog_flush();
#endif
    const char* err = snes_tanmatsu_start(path);
    if (err != NULL) {
        ESP_LOGE(TAG, "%s", err);
#ifdef SNES_TEST
        testplay_record("FAILED: the game did not start: %s", err);
        leave();
#endif
        // The core may hold half a game by now: the way back to the list is
        // a new start of the app. The power button on the page: the launcher.
        const bool away = gamemenu_not_loaded(name, err);
        pages_settings_save();
        if (away) {
            leave();
        }
        tpk_display_present_wait_ms(500);
#ifndef SNES_RELEASE
        sdlog_stop();
#endif
        esp_restart();
    }
#ifdef SNES_TEST
    // (the list of files runs on this task)
    testplay_record("the main task: least free stack %u bytes of %u", (unsigned)uxTaskGetStackHighWaterMark(NULL),
                    (unsigned)CONFIG_ESP_MAIN_TASK_STACK_SIZE);
#endif
}
