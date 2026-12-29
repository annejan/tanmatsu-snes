// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See corehost.h. The start-up order and the settings are those of
// components/snes/port/snes_port.c (snes_tanmatsu_start() and
// settings_defaults()); the screen is one block with the same pitch and the
// same guard lines.

#include "corehost.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rm_snes_config.h"
#include "snes9x.h"
#include "apu.h"
#include "cpuexec.h"
#include "gfx.h"
#include "memmap.h"
#include "port_alloc.h"
#include "ppu.h"
#include "soundux.h"

#define RATE 32000

void* port_alloc_sram(size_t bytes) {
    return malloc(bytes);
}
void* port_alloc_psram(size_t bytes) {
    return malloc(bytes);
}
void port_alloc_free(void* p) {
    free(p);
}

#define FB_W         512
#define FB_H         480
#define PITCH        (FB_W * 2)
#define ZPITCH       FB_W
#define SCREEN_BLOCK (PITCH * (FB_H * 2 + 2))
static uint8_t* screen;
static uint8_t* zbuffers;

bool S9xInitDisplay(void) {
    screen   = calloc(1, SCREEN_BLOCK);
    zbuffers = calloc(1, ZPITCH * (FB_H * 2 + 2));
    if (screen == NULL || zbuffers == NULL) {
        return false;
    }
    GFX.Pitch      = PITCH;
    GFX.ZPitch     = ZPITCH;
    GFX.Screen     = screen + PITCH;
    GFX.SubScreen  = GFX.Screen + PITCH * FB_H;
    GFX.ZBuffer    = zbuffers + ZPITCH;
    GFX.SubZBuffer = GFX.ZBuffer + ZPITCH * FB_H;
    return true;
}

void S9xDeinitDisplay(void) {
    free(screen);
    free(zbuffers);
    screen = zbuffers = NULL;
}

static uint32_t pad_bits;

uint32_t S9xReadJoypad(int32_t port) {
    return port == 0 ? (pad_bits | 0x80000000u) : 0;
}
bool S9xReadMousePosition(int32_t which, int32_t* x, int32_t* y, uint32_t* buttons) {
    (void)which, (void)x, (void)y, (void)buttons;
    return false;
}
bool S9xReadSuperScopePosition(int32_t* x, int32_t* y, uint32_t* buttons) {
    (void)x, (void)y, (void)buttons;
    return false;
}
bool JustifierOffscreen(void) {
    return true;
}
void JustifierButtons(uint32_t* b) {
    (void)b;
}
void S9xToggleSoundChannel(int32_t c) {
    (void)c;
}

static void settings_defaults(void) {
    memset(&Settings, 0, sizeof(Settings));
    Settings.CyclesPercentage  = 100;
    Settings.H_Max             = SNES_CYCLES_PER_SCANLINE;
    Settings.HBlankStart       = (256 * Settings.H_Max) / SNES_HCOUNTER_MAX;
    Settings.FrameTimePAL      = 20000;
    Settings.FrameTimeNTSC     = 16667;
    Settings.ControllerOption  = SNES_JOYPAD;
    Settings.SoundPlaybackRate = RATE;
    Settings.SoundInputRate    = RATE;
    Settings.SoundBufferSize   = 1024;
    Settings.SoundMixInterval  = 0;
    Settings.InterpolatedSound = false;
    Settings.DisableSoundEcho  = false;
    Settings.Mute              = false;
    Settings.APUEnabled        = true;
    Settings.Shutdown          = true;
}

static double due;

const char* corehost_start(const char* rom_path) {
    FILE* f = fopen(rom_path, "rb");
    if (f == NULL) {
        return "cannot open the ROM file";
    }
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* rom = malloc((size_t)size);
    if (rom == NULL || fread(rom, 1, (size_t)size, f) != (size_t)size) {
        fclose(f);
        return "cannot read the ROM file";
    }
    fclose(f);
    settings_defaults();
    if (!S9xInitAPU()) return "APU";
    if (!S9xInitMemory()) return "memory";
    if (!S9xInitSound(0, 0)) return "sound";
    S9xSetPlaybackRate(RATE);
    Memory.ROM           = rom;
    Memory.ROM_AllocSize = (size_t)size;
    Memory.ROM_Offset    = 0;
    Memory.ROMReadOnly   = false;
    if (!LoadROM(NULL)) return "not a ROM that the core reads";
    S9xReset();
    if (!S9xInitDisplay() || !S9xInitGFX()) return "display";
    Settings.SoundPlaybackRate = RATE;
    Settings.SoundInputRate    = RATE;
    S9xSetPlaybackRate(RATE);
    due = 0;
    return NULL;
}

const uint16_t* corehost_picture(int* width, int* height, int* stride) {
    int w = IPPU.RenderedScreenWidth, h = IPPU.RenderedScreenHeight;
    if (w <= 0 || w > FB_W) w = 256;
    if (h <= 0 || h > FB_H) h = 224;
    *width  = w;
    *height = h;
    *stride = (int)(GFX.RealPitch / 2);
    return (const uint16_t*)GFX.Screen;
}

static uint32_t sum_of(uint32_t sum, const uint8_t* data, size_t size) {
    for (size_t i = 0; i < size; i++) {
        sum = (sum ^ data[i]) * 16777619u;
    }
    return sum;
}

uint32_t corehost_frame(uint32_t pad, uint32_t* sound) {
    static int16_t mix[2048];
    pad_bits             = pad;
    IPPU.RenderThisFrame = true;
    S9xMainLoop();
    const double fps  = Settings.PAL ? 50.006979 : 60.098814;
    due              += RATE / fps;
    const uint32_t n  = (uint32_t)due;
    due              -= n;
    memset(mix, 0, sizeof(mix));
    S9xMixSamples(mix, (int32_t)(n * 2));
    uint32_t sum = 2166136261u;
    int      w, h, stride;
    const uint16_t* pic = corehost_picture(&w, &h, &stride);
    for (int y = 0; y < h; y++) {
        sum = sum_of(sum, (const uint8_t*)(pic + y * stride), (size_t)w * 2);
    }
    if (sound != NULL) {
        *sound = sum_of(2166136261u, (const uint8_t*)mix, n * 4);
    }
    // COREHOST_SOUND=<file>: the sound as 16 bit stereo, to compare two runs
    static FILE* wave;
    if (wave == NULL && getenv("COREHOST_SOUND") != NULL) {
        wave = fopen(getenv("COREHOST_SOUND"), "wb");
    }
    if (wave != NULL) {
        fwrite(mix, 4, n, wave);
        fflush(wave);
    }
    return sum;
}

void corehost_even_sound(void) {
    due = 0;
}

void corehost_restart(void) {
    S9xReset();
    due = 0;
}

bool corehost_ppm(const char* path) {
    int             w, h, stride;
    const uint16_t* pic = corehost_picture(&w, &h, &stride);
    FILE*           f   = fopen(path, "wb");
    if (f == NULL) {
        return false;
    }
    fprintf(f, "P6 %d %d 255\n", w, h);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            const uint16_t p = pic[y * stride + x];
            const int      r = p >> 11, g = p >> 5 & 63, b = p & 31;
            fputc(r << 3 | r >> 2, f);
            fputc(g << 2 | g >> 4, f);
            fputc(b << 3 | b >> 2, f);
        }
    }
    return fclose(f) == 0;
}

size_t corehost_battery_size(void) {
    return Memory.SRAMSize ? (size_t)Memory.SRAMMask + 1 : 0;
}
