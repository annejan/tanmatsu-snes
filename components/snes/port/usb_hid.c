// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// USB mice, gamepads and keyboards through badge_hid (components/badge_hid,
// from tanmatsu-duke3d). badge_hid keeps the latest state of the mouse and the
// gamepad; snes_port.c asks for the changes once a frame and turns
// them into SNES pad buttons. USB keyboards go straight into the
// BSP's input queue, like the built-in one.

#include "usb_hid.h"

#include <string.h>

#include "badge_hid_host.h"
#include "bsp/input.h"
#include "bsp/power.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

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

bool usb_hid_poll_mouse(int* dx, int* dy, int* wheel, usb_hid_buttons_t* buttons)
{
    static uint32_t sequence;
    static int      x, y, scroll;
    static bool     seen;

    if (!started) {
        return false;
    }
    // The state and the presses and releases since the last poll, in one step
    badge_hid_state_t state;
    badge_hid_take_state(&state, true, false);
    if (!state.mouse_seen || (state.sequence == sequence && (state.mouse_pressed | state.mouse_released) == 0)) {
        return false;
    }
    sequence = state.sequence;

    if (!seen) {
        // First report: start counting from here.
        ESP_LOGI(TAG, "Mouse: %s %s", state.manufacturer, state.product);
        x      = state.mouse_x;
        y      = state.mouse_y;
        scroll = state.mouse_scroll;
        seen   = true;
    }
    *dx      = state.mouse_x - x;
    *dy      = state.mouse_y - y;
    *wheel   = state.mouse_scroll - scroll;
    buttons->now      = state.mouse.buttons.val & 0x07;
    buttons->pressed  = state.mouse_pressed & 0x07;
    buttons->released = state.mouse_released & 0x07;
    x        = state.mouse_x;
    y        = state.mouse_y;
    scroll   = state.mouse_scroll;
    return true;
}

static int16_t to_axis(uint8_t v)
{
    // badge_hid scales every stick to a byte with 128 in the middle.
    return (int16_t)(((int)v - 128) * 256);
}

bool usb_hid_poll_pad(usb_hid_pad_t* pad)
{
    static uint32_t      sequence;
    static usb_hid_pad_t last;
    static bool          announced;

    if (!started) {
        return false;
    }
    badge_hid_state_t state;
    badge_hid_take_state(&state, false, true);
    const bool edges = (state.gamepad_pressed | state.gamepad_released) != 0;
    if (state.sequence == sequence && !edges) {
        return false;
    }
    sequence = state.sequence;

    usb_hid_pad_t now;
    memset(&now, 0, sizeof(now));
    const gamepad_report_t* g = &state.gamepad;
    if (state.gamepad_seen && g->valid) {
        if (!announced) {
            ESP_LOGI(TAG, "Gamepad: %s %s", state.manufacturer, state.product);
            announced = true;
        }
        now.connected = true;
        now.axis[0]   = to_axis(g->lx);
        now.axis[1]   = to_axis(g->ly);
        now.axis[2]   = to_axis(g->rx);
        now.axis[3]   = to_axis(g->ry);
        now.hat       = (g->dpad_up ? USB_HID_HAT_UP : 0) | (g->dpad_down ? USB_HID_HAT_DOWN : 0) |
                  (g->dpad_left ? USB_HID_HAT_LEFT : 0) | (g->dpad_right ? USB_HID_HAT_RIGHT : 0);
        // Analog triggers stay buttons (L2 and R2 are buttons on most pads).
        now.buttons.now      = g->usage_buttons;
        now.vid              = state.vid;
        now.pid              = state.pid;
        now.ds4_shaped       = badge_hid_gamepad_ds4_shaped();
        now.buttons.pressed  = state.gamepad_pressed;
        now.buttons.released = state.gamepad_released;
    } else {
        announced = false;
    }
    if (!edges && memcmp(&now, &last, sizeof(now)) == 0) {
        return false;
    }
    last                  = now;
    last.buttons.pressed  = 0;
    last.buttons.released = 0;
    *pad = now;
    return true;
}
