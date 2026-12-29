// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT

#include "soundring.h"

static int16_t           ring[SOUNDRING_FRAMES * 2];  // internal RAM (.bss)
static volatile uint32_t head;                        // written by the emulator
static volatile uint32_t tail;                        // written by the audio task
static volatile bool     paused;
static volatile bool     silent;

// The reader's fade
static int32_t gain = SOUNDRING_FADE;  // 0 (silent) to SOUNDRING_FADE
static int16_t hold_l, hold_r;         // the last frame of sound, before the gain

uint32_t soundring_level(void) {
    return head - tail;
}

void soundring_write(const int16_t* stereo, uint32_t frames) {
    uint32_t at = head;
    for (uint32_t i = 0; i < frames; i++, at++) {
        const uint32_t slot = (at % SOUNDRING_FRAMES) * 2;
        ring[slot]          = stereo[i * 2];
        ring[slot + 1]      = stereo[i * 2 + 1];
    }
    head = at;
}

bool soundring_read(int16_t* stereo, int frames) {
    const bool hold     = paused;
    bool       short_of = false;
    int        i        = 0;
    int        real     = 0;  // frames that came from the ring
    if (!hold) {
        uint32_t at   = tail;
        uint32_t have = head - at;
        for (; i < frames && have > 0; i++, have--, at++) {
            const uint32_t slot = (at % SOUNDRING_FRAMES) * 2;
            stereo[i * 2]       = ring[slot];
            stereo[i * 2 + 1]   = ring[slot + 1];
        }
        tail = at;
        real = i;
        if (i < frames) {
            // Behind: hold the last sample rather than click to zero.
            const int16_t l = i > 0 ? stereo[i * 2 - 2] : 0;
            const int16_t r = i > 0 ? stereo[i * 2 - 1] : 0;
            for (; i < frames; i++) {
                stereo[i * 2]     = l;
                stereo[i * 2 + 1] = r;
            }
            short_of = true;
        }
        if (gain == SOUNDRING_FADE) {
            // The usual block, at full gain: as it is
            hold_l = stereo[2 * frames - 2];
            hold_r = stereo[2 * frames - 1];
            silent = false;
            return short_of;
        }
    }
    for (i = 0; i < frames; i++) {
        if (!hold) {
            hold_l = stereo[2 * i];
            hold_r = stereo[2 * i + 1];
            // The fade in is for sound of the game: after a load the ring
            // is empty for a block, and the gain must not rise on nothing
            if (i < real) {
                gain += gain < SOUNDRING_FADE ? 1 : 0;
            }
        } else {
            // Paused: the last frame again, fading
            gain -= gain > 0 ? 1 : 0;
        }
        stereo[2 * i]     = (int16_t)((int32_t)hold_l * gain / SOUNDRING_FADE);
        stereo[2 * i + 1] = (int16_t)((int32_t)hold_r * gain / SOUNDRING_FADE);
    }
    silent = hold && gain == 0;
    return short_of;
}

void soundring_pause(bool on) {
    paused = on;
    if (!on) {
        silent = false;
    }
}

bool soundring_silent(void) {
    return silent;
}

void soundring_drop(void) {
    head = tail;
}
