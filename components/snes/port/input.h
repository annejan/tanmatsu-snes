// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The badge's keys and a USB gamepad as a SNES pad and as menu events.
// Nothing in here touches the hardware: the caller hands over the events of
// the BSP's queue and the gamepad's reports, so hosttest/inputtest.c runs
// the same code on the PC with the badge's own event structures. After
// tanmatsu-picodrive main/input.c; the keys and the pad's buttons are those
// of version 0.2.1 (snes_port.c).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "badge_hid_drivers.h"
#include "bsp/input.h"

// The SNES pad, as the core reads it
#define SNES_PAD_R      (1u << 4)
#define SNES_PAD_L      (1u << 5)
#define SNES_PAD_X      (1u << 6)
#define SNES_PAD_A      (1u << 7)
#define SNES_PAD_RIGHT  (1u << 8)
#define SNES_PAD_LEFT   (1u << 9)
#define SNES_PAD_DOWN   (1u << 10)
#define SNES_PAD_UP     (1u << 11)
#define SNES_PAD_START  (1u << 12)
#define SNES_PAD_SELECT (1u << 13)
#define SNES_PAD_Y      (1u << 14)
#define SNES_PAD_B      (1u << 15)

// What happened, apart from the pad: the keys that are the app's own. The
// menu reads the keys, the pad and the mouse itself (the port kit's tpk_menu).
enum {
    EV_POWER    = 1 << 0,  // the power button: the menu
    EV_ESC      = 1 << 1,  // Esc: the menu
    EV_PAD_MENU = 1 << 2,  // pad: the home button, or Select and Start together
    EV_MOUSE    = 1 << 3,  // the right mouse button: the menu
    EV_F2       = 1 << 4,  // save
    EV_F3       = 1 << 5,  // load
    EV_F4       = 1 << 6,  // picture size
    EV_VOL_UP   = 1 << 7,
    EV_VOL_DOWN = 1 << 8,
};
#define EV_MENU (EV_POWER | EV_ESC | EV_PAD_MENU | EV_MOUSE)

// Forget every key that is down, and do not see a pad button that is down
// now until it was let go: for the moment the menu opens, and the moment it
// closes. (The menu took the keys' releases; a button that chose "Back to
// the game" is still down when the game goes on.)
void input_reset(void);

// One event from the BSP's queue. Returns EV_* bits.
uint32_t input_event(const bsp_input_event_t* event);

// The USB gamepad as it is now. `connected`: a pad is in; `report`: its
// latest report, or NULL when it sent none that says where its buttons are
// (the last one then stays). Returns EV_PAD_MENU when the menu's buttons
// went down.
uint32_t input_gamepad(bool connected, const gamepad_report_t* report);

// The mouse buttons that went down since the last call (bit 1: the right
// one). Returns EV_MOUSE for the right button.
uint32_t input_mouse(uint8_t pressed);

// The SNES pad's bits now
uint32_t input_pad(void);

// F1 is down: held for two seconds it is the console's reset button
bool input_reset_key(void);
