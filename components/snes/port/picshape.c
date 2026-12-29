// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#include "picshape.h"

#include "settings.h"

#define PANEL_W 800
#define PANEL_H 480

picshape_t picshape_for(int picture, int width, int height) {
    picshape_t shape = {1.0f, 0.0f};
    if (picture == PICTURE_WHOLE && width > 0 && height > 0) {
        // Every pixel as wide and as high as the next: 2 for 256 x 224
        // (512 x 448 on the panel), 1 for an interlaced 512 x 448
        const int across = PANEL_W / width, down = PANEL_H / height;
        const int n      = across < down ? across : down;
        shape.max_scale  = n > 1 ? (float)n : 1.0f;
    } else if (picture == PICTURE_TV) {
        // A television showed the SNES's 256 pixels over its full width:
        // each 8/7 as wide as it is high. 256 x 224 becomes 624 x 476.
        shape.aspect = 7.0f / 8.0f;
    }
    return shape;
}
