// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// How the game's picture goes on the 800 x 480 panel, for each choice of
// Options, Picture. The port kit's display does the fitting
// (tpk_display_set_pixel_aspect(), tpk_display_set_max_scale()); this says
// what to ask it for.
#pragma once

typedef struct {
    float aspect;     // a pixel's height over its width
    float max_scale;  // the largest scale across; 0: as large as fits
} picshape_t;

// `picture`: PICTURE_* of settings.h. `width` x `height`: the picture as it
// goes to the panel: 256 wide, or 512 x 448 for an interlaced game.
picshape_t picshape_for(int picture, int width, int height);
