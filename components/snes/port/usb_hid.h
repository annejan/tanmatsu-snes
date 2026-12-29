// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Starts the USB host for mice, gamepads and keyboards, a few seconds from now.
void usb_hid_start(void);

/// Before going back to the launcher: stops the USB host and turns the
/// port's power off, unless a device is still plugged in.
void usb_hid_stop(void);

/// In play, once a frame: hands the gamepad as it is now and the mouse's
/// presses to input.c. Returns the EV_* of input.h that happened (the menu's
/// buttons). The menu reads both devices itself while it shows.
uint32_t usb_hid_poll(void);

#ifdef __cplusplus
}
#endif
