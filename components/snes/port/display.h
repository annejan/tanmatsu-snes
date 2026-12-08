// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/// Set up presenting a landscape RGB565 picture of width x height on the panel.
/// The picture is scaled up by the largest factor that fits (in steps of 1/16
/// with the PPA, whole steps without), rotated to match the panel and centred.
esp_err_t display_init(size_t width, size_t height);

/// Change the size of the pictures display_present() gets, between frames.
esp_err_t display_set_picture_size(size_t width, size_t height);

/// Lines of the pictures are `stride` pixels apart, not `width` (call after
/// display_set_picture_size(), which sets the stride to the width). The PPA
/// reads the picture's left `width` pixels in place, without a copy.
esp_err_t display_set_picture_stride(size_t stride);

/// Allocate a picture buffer that display_present() can hand to the PPA as-is.
uint16_t* display_alloc_buffer(size_t width, size_t height);

/// Put a picture on the panel. Blocks until the PPA has finished reading it.
void display_present(const uint16_t* picture);

/// Offer a picture to the panel and return at once. A task on core 1 scales
/// and flips it. A picture offered while an earlier one still waits replaces
/// that one. Do not write a picture while display_picture_busy() says so.
void display_present_async(const uint16_t* picture);

/// True while `picture` waits for the panel or the PPA reads it.
bool display_picture_busy(const uint16_t* picture);

/// Wait until every offered picture is on the panel.
void display_present_wait(void);

#ifdef __cplusplus
}
#endif
