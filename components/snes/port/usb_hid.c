// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// USB mice, gamepads and keyboards through the port kit's tpk_badge_hid.
// badge_hid keeps the latest state of the mouse and the gamepad; snes_port.c
// asks for it once a frame, and input.c turns it into SNES pad buttons and
// the menu's buttons. While the menu shows, the menu reads both itself
// (tpk_menu_badge.c). USB keyboards go straight into the BSP's input queue,
// like the built-in one.

#include "usb_hid.h"

#include <string.h>

#include "badge_hid_host.h"
#include "bsp/input.h"
#include "bsp/power.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "input.h"

static char const TAG[] = "usb-hid";

static volatile bool started;

static void usb_hid_task(void* arg)
{
    (void)arg;

    // Let the game get through its start before the USB host claims its share.
    vTaskDelay(pdMS_TO_TICKS(3000));

    esp_err_t err = bsp_power_set_usb_host_boost_enabled(true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB host power failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }

    QueueHandle_t input_queue = NULL;
    bsp_input_get_queue(&input_queue);
    err = badge_hid_init(input_queue);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB HID host failed: %s", esp_err_to_name(err));
        bsp_power_set_usb_host_boost_enabled(false);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "USB HID host started");
    started = true;
    vTaskDelete(NULL);
}

void usb_hid_start(void)
{
    // The game list starts the host, and the game finds it running.
    static bool launched = false;
    if (launched) {
        return;
    }
    launched = true;
    // badge_hid logs every report.
    esp_log_level_set("BADGE_HID_HOST", ESP_LOG_WARN);
    esp_log_level_set("BADGE_HID_DRIVER", ESP_LOG_ERROR);
    xTaskCreatePinnedToCore(usb_hid_task, "usb-hid", 4096, NULL, 4, NULL, 1);
}

void usb_hid_stop(void)
{
    if (!started) {
        return;
    }
    // Cutting the port's power under a running host, with a device still
    // plugged in, crashes the host when the device vanishes. With a device
    // in, badge_hid_deinit() refuses, and the power stays on: the restart
    // that follows resets the host anyway.
    if (badge_hid_deinit() == ESP_OK) {
        bsp_power_set_usb_host_boost_enabled(false);
    }
}

uint32_t usb_hid_poll(void)
{
    static bool announced;

    if (!started) {
        return input_gamepad(false, NULL);
    }
    // The state, and the presses and releases since the last poll, in one step
    badge_hid_state_t state;
    badge_hid_take_state(&state, true, true);
    if (state.gamepad_seen && !announced) {
        ESP_LOGI(TAG, "Gamepad: %s %s", state.manufacturer, state.product);
    }
    announced = state.gamepad_seen;
    // badge_hid keeps the pad's last report that said where its buttons are
    uint32_t events = input_gamepad(state.gamepad_seen, state.gamepad_seen && state.gamepad.valid ? &state.gamepad : NULL);
    if (state.mouse_seen) {
        events |= input_mouse(state.mouse_pressed);
    }
    return events;
}
