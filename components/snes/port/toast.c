// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#include "toast.h"

#include <stdbool.h>

#include "font8x8.h"

void toast_draw(uint16_t* picture, int stride, int width, int height, const char* text) {
    const int wide = width > 256 ? 2 : 1;   // pixels a dot, across
    const int tall = height > 240 ? 2 : 1;  // and down
    const int x0   = 8 * wide;
    const int y0   = height - 20 * tall;
    if (y0 < tall || x0 < wide) {
        return;
    }
    // A box one dot wider than the letters, on every side
    int x = x0;
    for (const char* c = text; *c != '\0' && x + 9 * wide <= width; c++, x += 8 * wide) {
        // Anything outside ASCII (a name with an accent) shows as "?"
        const unsigned char  ch    = (unsigned char)*c;
        const uint8_t* const glyph = font8x8[(ch >= 0x20 && ch <= 0x7E ? ch : '?') - 0x20];
        for (int j = -1; j < 9; j++) {
            for (int i = -1; i < 9; i++) {
                const bool     on     = j >= 0 && j < 8 && i >= 0 && i < 8 && (glyph[j] & (1u << i)) != 0;
                const uint16_t colour = on ? 0xFFFF : 0x0000;
                for (int v = 0; v < tall; v++) {
                    uint16_t* p = picture + (y0 + j * tall + v) * stride + x + i * wide;
                    for (int u = 0; u < wide; u++) {
                        p[u] = colour;
                    }
                }
            }
        }
    }
}
