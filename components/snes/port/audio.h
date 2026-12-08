// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: BSD-2-Clause

#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_SAMPLE_RATE 32000  // the SNES DSP's own rate

/// Fills `frames` interleaved stereo int16 frames. Called from the audio task.
typedef void (*audio_fill_cb_t)(int16_t* samples, int frames);

/// Start a task on core 1 that pulls from `fill` and feeds the codec.
esp_err_t audio_start(audio_fill_cb_t fill);
void      audio_stop(void);

/// Hardware volume, 0-100.
void audio_set_volume(int percent);
int  audio_get_volume(void);

#ifdef __cplusplus
}
#endif
