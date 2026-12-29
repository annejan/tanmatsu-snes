// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#include "input.h"

static uint32_t keys_down;    // SNES_PAD_* bits from the keys (scancodes)
static uint32_t spaces_down;  // the space bars, which come as navigation events
static uint32_t usb_down;     // SNES_PAD_* bits from the USB gamepad
static uint32_t usb_unseen;   // of those, the ones that the game does not see until they were let go
static bool     usb_menu;     // the pad's menu buttons are down
static bool     f1_down;

void input_reset(void) {
    keys_down = spaces_down = 0;
    f1_down                 = false;
    usb_unseen              = usb_down;
}

// The badge's keys, by scancode. Face buttons as on a SNES pad, laid out on
// the keyboard: Y X on A S, B A on Z X.
static uint32_t scancode_bit(uint32_t code) {
    switch (code) {
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_UP: return SNES_PAD_UP;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_DOWN: return SNES_PAD_DOWN;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_LEFT: return SNES_PAD_LEFT;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_RIGHT: return SNES_PAD_RIGHT;
        case BSP_INPUT_SCANCODE_Z: return SNES_PAD_B;
        case BSP_INPUT_SCANCODE_X: return SNES_PAD_A;
        case BSP_INPUT_SCANCODE_A: return SNES_PAD_Y;
        case BSP_INPUT_SCANCODE_S: return SNES_PAD_X;
        case BSP_INPUT_SCANCODE_Q: return SNES_PAD_L;
        case BSP_INPUT_SCANCODE_W: return SNES_PAD_R;
        case BSP_INPUT_SCANCODE_ENTER: return SNES_PAD_START;
        case BSP_INPUT_SCANCODE_BACKSPACE:
        case BSP_INPUT_SCANCODE_TAB: return SNES_PAD_SELECT;
        default: return 0;
    }
}

// A USB gamepad: the d-pad (or the left stick), and the buttons by their
// place on the pad, as on a SNES pad: bottom B, right A, left Y, top X. The
// kit names them by place (a bottom, b right, x left, y top) for the three
// ways that pads number their buttons, the same three as version 0.2.1 had
// tables for.
static uint32_t pad_from_usb(const gamepad_report_t* pad) {
    uint32_t bits = 0;
    if (pad->dpad_up || pad->ly < 64) bits |= SNES_PAD_UP;
    if (pad->dpad_down || pad->ly > 192) bits |= SNES_PAD_DOWN;
    if (pad->dpad_left || pad->lx < 64) bits |= SNES_PAD_LEFT;
    if (pad->dpad_right || pad->lx > 192) bits |= SNES_PAD_RIGHT;
    if (pad->buttons.a) bits |= SNES_PAD_B;
    if (pad->buttons.b) bits |= SNES_PAD_A;
    if (pad->buttons.x) bits |= SNES_PAD_Y;
    if (pad->buttons.y) bits |= SNES_PAD_X;
    if (pad->buttons.l1) bits |= SNES_PAD_L;
    if (pad->buttons.r1) bits |= SNES_PAD_R;
    if (pad->buttons.select) bits |= SNES_PAD_SELECT;
    if (pad->buttons.start) bits |= SNES_PAD_START;
    return bits;
}

uint32_t input_event(const bsp_input_event_t* event) {
    uint32_t events = 0;
    switch (event->type) {
        case INPUT_EVENT_TYPE_SCANCODE: {
            const uint32_t code    = event->args_scancode.scancode;
            const bool     release = (code & BSP_INPUT_SCANCODE_RELEASE_MODIFIER) != 0;
            const uint32_t key     = code & ~(uint32_t)BSP_INPUT_SCANCODE_RELEASE_MODIFIER;
            const uint32_t bit     = scancode_bit(key);
            if (key == BSP_INPUT_SCANCODE_F1) {
                f1_down = !release;
            }
            if (release) {
                keys_down &= ~bit;
            } else {
                keys_down |= bit;
            }
            break;
        }
        case INPUT_EVENT_TYPE_NAVIGATION: {
            const bsp_input_event_args_navigation_t* nav = &event->args_navigation;
            uint32_t                                 bit = 0;
            uint32_t                                 ev  = 0;
            switch (nav->key) {
                case BSP_INPUT_NAVIGATION_KEY_SPACE_L: bit = SNES_PAD_B; break;
                case BSP_INPUT_NAVIGATION_KEY_SPACE_M:
                case BSP_INPUT_NAVIGATION_KEY_SPACE_R: bit = SNES_PAD_A; break;
                case BSP_INPUT_NAVIGATION_KEY_VOLUME_UP: ev = EV_VOL_UP; break;
                case BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN: ev = EV_VOL_DOWN; break;
                case BSP_INPUT_NAVIGATION_KEY_ESC: ev = EV_ESC; break;
                case BSP_INPUT_NAVIGATION_KEY_F2: ev = EV_F2; break;
                case BSP_INPUT_NAVIGATION_KEY_F3: ev = EV_F3; break;
                case BSP_INPUT_NAVIGATION_KEY_F4: ev = EV_F4; break;
                default: break;  // everything else also comes as a scancode
            }
            if (nav->state) {
                spaces_down |= bit;
                events      |= ev;
            } else {
                spaces_down &= ~bit;
            }
            break;
        }
        case INPUT_EVENT_TYPE_ACTION:
            if (event->args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON && event->args_action.state) {
                events |= EV_POWER;
            }
            break;
        default: break;
    }
    return events;
}

uint32_t input_gamepad(bool connected, const gamepad_report_t* report) {
    const bool menu_before = usb_menu;
    if (!connected) {
        usb_down = usb_unseen = 0;
        usb_menu              = false;
    } else if (report != NULL) {
        usb_down = pad_from_usb(report);
        usb_menu = report->buttons.home || (report->buttons.start && report->buttons.select);
        if (usb_menu) {
            // Select was down a moment before Start, and the game saw it;
            // from here it sees neither until both were let go
            usb_unseen |= SNES_PAD_START | SNES_PAD_SELECT;
        }
        usb_unseen &= usb_down;
    }
    return usb_menu && !menu_before ? EV_PAD_MENU : 0;
}

uint32_t input_mouse(uint8_t pressed) {
    return (pressed & 2) != 0 ? EV_MOUSE : 0;
}

uint32_t input_pad(void) {
    return keys_down | spaces_down | (usb_down & ~usb_unseen);
}

bool input_reset_key(void) {
    return f1_down;
}
