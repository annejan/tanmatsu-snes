// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The game's sound on its way to the codec: a ring of stereo frames. The
// emulator's task writes, the audio task reads; each side changes only its
// own end. This is the ring of version 0.2.1 (snes_port.c), with a pause for
// the menu: while it is paused the reader takes nothing, so the sound that
// waits is still there when the game goes on, and what the speaker gets
// fades to silence and comes in again without a step (128 frames, 4 ms at
// 32000 Hz; the fade is tanmatsu-amiga's components/port/gapfade.c). Plain
// C: hosttest/soundtest.c runs it on the PC.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SOUNDRING_FRAMES 4096
#define SOUNDRING_FADE   128  // frames of a fade

// The frames that wait
uint32_t soundring_level(void);

// The writer: `frames` stereo frames. The caller waits for room first: the
// ring holds SOUNDRING_FRAMES.
void soundring_write(const int16_t* stereo, uint32_t frames);

// The reader: fills `frames` stereo frames. True when the ring ran dry
// while the game runs (an underrun: the last frame is held, as in 0.2.1).
bool soundring_read(int16_t* stereo, int frames);

// Pause (the menu shows) or go on. From the writer's task.
void soundring_pause(bool on);

// True when the reader has faded to silence and takes nothing from the ring
bool soundring_silent(void);

// The writer forgets what waits: after a load or a restart, the sound of
// the game before it must not play. Only while soundring_silent().
void soundring_drop(void);
