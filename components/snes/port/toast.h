// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// A line of text over the game's picture: "Saved in slot 1". White letters
// of an 8x8 font on a black box, near the bottom left corner. After
// tanmatsu-picodrive main/menu.c.
#pragma once

#include <stdint.h>

// `picture`: RGB565, `width` x `height` pixels, lines `stride` pixels apart.
// A picture more than 256 wide or more than 240 high (the SNES's high
// resolution and interlaced modes) gets letters of twice the size. Text
// that does not fit is cut.
void toast_draw(uint16_t* picture, int stride, int width, int height, const char* text);
