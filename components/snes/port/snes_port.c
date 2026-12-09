// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The SNES on the badge: the port functions the snes9x core calls
// (port_alloc_*, S9xInitDisplay, S9xReadJoypad and stubs), and the machine
// around it: the ROM, the frame loop, the picture, the sound, the keys and
// the battery saves.
//
// The start-up order and the settings follow Retro_Metro's
// src/machines/snes/rm_snes.c and pico-snesPlus's main.cpp (both
// GPL-3.0-or-later).
//
// Timing: the emulator task (core 0) runs one SNES frame, mixes that frame's
// share of the sound into a ring and waits while the ring is full. The audio
// task (core 1) empties the ring into the codec at 32000 Hz, so the codec's
// clock paces the game. When the ring runs low the emulator is behind, and
// the next frame runs without drawing.

#include "snes_tanmatsu.h"
#include "snes_state.h"
#include "superfx_async.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "audio.h"
#include "bsp/device.h"
#include "bsp/input.h"
#include "crashlog.h"
#include "display.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_private/esp_clk.h"
#include "esp_rom_crc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "profiler.h"
#include "sdlog.h"
#include "usb_hid.h"

#include "rm_snes_config.h"
#include "snes9x.h"
#include "apu.h"
#include "cpuexec.h"
#include "gfx.h"
#include "memmap.h"
#include "port_alloc.h"
#include "ppu.h"
#include "soundux.h"
#include "snapshot.h"
#include "spc7110.h"

static char const TAG[] = "snes";

// ---- Port functions the core calls --------------------------------------

// Two tiers: the hot working set (APU RAM, the memory map, the renderer's
// state) in internal RAM when it fits, the rest in PSRAM.
void* port_alloc_sram(size_t bytes) {
    void* p = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p == NULL) {
        ESP_LOGW(TAG, "%u bytes go to PSRAM: internal RAM %u free", (unsigned)bytes,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    return p;
}

void* port_alloc_psram(size_t bytes) {
    void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p == NULL) {
        p = heap_caps_malloc(bytes, MALLOC_CAP_8BIT);
    }
    if (p == NULL) {
        ESP_LOGE(TAG, "No memory for %u bytes: PSRAM %u free, largest block %u", (unsigned)bytes,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    }
    return p;
}

void port_alloc_free(void* p) {
    free(p);
}

// The renderer's buffers: 512 x 480, room for the hi-res and interlaced
// modes. Screen and sub-screen in one block, and the two depth buffers in
// another, because gfx.c keeps the distance between each pair in an int.
// A line of guard space before and after each block: a tile clipped at the
// left edge reads the depth a few pixels before x = 0 (Retro_Metro found
// that with AddressSanitizer).
//
// There are three screen blocks. snes9x draws a frame straight into one,
// and the display's PPA reads the picture from there (with a 512-pixel
// stride): no copy. A copy of each frame was 8.6% of a Mario Kart race
// (build 3's profile). One block is read, one may wait, one is drawn into.
#define FB_W     512
#define FB_H     480
#define SCREENS  3
#define PITCH    (FB_W * 2)
#define ZPITCH   FB_W
#define SCREEN_BLOCK (PITCH * (FB_H * 2 + 2))
static uint8_t* screens[SCREENS];
static uint8_t* zbuffers;

// The picture area of screen block i
static uint16_t* screen_picture(int i) {
    return (uint16_t*)(screens[i] + PITCH);
}

// Points snes9x's renderer at screen block i.
static void use_screen(int i) {
    GFX.Screen    = screens[i] + PITCH;
    GFX.SubScreen = GFX.Screen + PITCH * FB_H;
}

bool S9xInitDisplay(void) {
    for (int i = 0; i < SCREENS; i++) {
        // Aligned for the PPA, which reads them through the cache
        screens[i] = (uint8_t*)display_alloc_buffer(SCREEN_BLOCK / 2, 1);
        if (screens[i] == NULL) {
            return false;
        }
    }
    zbuffers = port_alloc_psram(ZPITCH * (FB_H * 2 + 2));
    if (zbuffers == NULL) {
        return false;
    }
    memset(zbuffers, 0, ZPITCH * (FB_H * 2 + 2));
    GFX.Pitch      = PITCH;
    GFX.ZPitch     = ZPITCH;
    use_screen(0);
    GFX.ZBuffer    = zbuffers + ZPITCH;
    GFX.SubZBuffer = GFX.ZBuffer + ZPITCH * FB_H;
    return true;
}

void S9xDeinitDisplay(void) {
    for (int i = 0; i < SCREENS; i++) {
        free(screens[i]);
        screens[i] = NULL;
    }
    port_alloc_free(zbuffers);
    zbuffers = NULL;
    GFX.Screen = GFX.SubScreen = GFX.ZBuffer = GFX.SubZBuffer = NULL;
}

static volatile uint32_t pad_bits;

uint32_t S9xReadJoypad(int32_t port) {
    return port == 0 ? (pad_bits | 0x80000000u) : 0;  // bit 31: a pad is connected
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

// ---- Sound ------------------------------------------------------------------

// Stereo frames. About 4 SNES frames of sound may wait in the ring: 70 ms.
// With 600 as the low mark (build 2), a Mario Kart race ran the ring dry 45
// times in 5 s: the audio task takes 512 frames at once.
#define RING_FRAMES  4096
#define RING_HIGH    2200  // the emulator waits above this
#define RING_LOW     1100  // below this, the next frame is not drawn
#define MIX_CHUNK    512   // the core mixes at most 660 stereo frames a call

static int16_t           ring[RING_FRAMES * 2];  // internal RAM (.bss)
static volatile uint32_t ring_head;              // written by the emulator
static volatile uint32_t ring_tail;              // written by the audio task
static SemaphoreHandle_t ring_space;
static volatile uint32_t underruns;
static volatile uint32_t consumed;  // stereo frames the codec took, for its real rate
static volatile int64_t  consumed_us;  // when `consumed` last grew
static portMUX_TYPE      consumed_lock = portMUX_INITIALIZER_UNLOCKED;

// The rate the codec really runs at. Asked for 32000 Hz, the first badge run
// drained 34130 frames a second (16/15 of it): the game ran 6.5% fast and
// high. So the rate is measured at the start, and the core mixes at that.
static uint32_t out_rate = AUDIO_SAMPLE_RATE;

static uint32_t ring_fill(void) {
    return ring_head - ring_tail;
}

static void audio_fill(int16_t* samples, int frames) {
    uint32_t tail = ring_tail;
    uint32_t have = ring_head - tail;
    int      i    = 0;
    for (; i < frames && have > 0; i++, have--, tail++) {
        const uint32_t at  = (tail % RING_FRAMES) * 2;
        samples[i * 2]     = ring[at];
        samples[i * 2 + 1] = ring[at + 1];
    }
    ring_tail = tail;
    const int64_t now = esp_timer_get_time();
    taskENTER_CRITICAL(&consumed_lock);
    consumed += (uint32_t)frames;
    consumed_us = now;
    taskEXIT_CRITICAL(&consumed_lock);
    if (i < frames) {
        // Behind: hold the last sample rather than click to zero.
        const int16_t l = i > 0 ? samples[i * 2 - 2] : 0;
        const int16_t r = i > 0 ? samples[i * 2 - 1] : 0;
        for (; i < frames; i++) {
            samples[i * 2]     = l;
            samples[i * 2 + 1] = r;
        }
        underruns++;
    }
    xSemaphoreGive(ring_space);
}

static int16_t mix[MIX_CHUNK * 2];

// Mixes `frames` stereo frames of the DSP's output into the ring, waiting for
// room when the ring is full.
static void mix_into_ring(uint32_t frames) {
    while (frames > 0) {
        const uint32_t n = frames < MIX_CHUNK ? frames : MIX_CHUNK;
        S9xMixSamples(mix, (int32_t)(n * 2));
        while (ring_fill() + n > RING_HIGH) {
            xSemaphoreTake(ring_space, pdMS_TO_TICKS(50));
        }
        uint32_t head = ring_head;
        for (uint32_t i = 0; i < n; i++, head++) {
            const uint32_t at = (head % RING_FRAMES) * 2;
            ring[at]          = mix[i * 2];
            ring[at + 1]      = mix[i * 2 + 1];
        }
        ring_head = head;
        frames -= n;
    }
}

// ---- Keys -------------------------------------------------------------------

#define PAD_R      (1u << 4)
#define PAD_L      (1u << 5)
#define PAD_X      (1u << 6)
#define PAD_A      (1u << 7)
#define PAD_RIGHT  (1u << 8)
#define PAD_LEFT   (1u << 9)
#define PAD_DOWN   (1u << 10)
#define PAD_UP     (1u << 11)
#define PAD_START  (1u << 12)
#define PAD_SELECT (1u << 13)
#define PAD_Y      (1u << 14)
#define PAD_B      (1u << 15)

// The badge's keys, by scancode. Face buttons as on a SNES pad, laid out on
// the keyboard: Y X on A S, B A on Z X.
static uint32_t scancode_bit(uint32_t code) {
    switch (code) {
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_UP: return PAD_UP;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_DOWN: return PAD_DOWN;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_LEFT: return PAD_LEFT;
        case BSP_INPUT_SCANCODE_ESCAPED_GREY_RIGHT: return PAD_RIGHT;
        case BSP_INPUT_SCANCODE_Z: return PAD_B;
        case BSP_INPUT_SCANCODE_X: return PAD_A;
        case BSP_INPUT_SCANCODE_A: return PAD_Y;
        case BSP_INPUT_SCANCODE_S: return PAD_X;
        case BSP_INPUT_SCANCODE_Q: return PAD_L;
        case BSP_INPUT_SCANCODE_W: return PAD_R;
        case BSP_INPUT_SCANCODE_ENTER: return PAD_START;
        case BSP_INPUT_SCANCODE_BACKSPACE:
        case BSP_INPUT_SCANCODE_TAB: return PAD_SELECT;
        default: return 0;
    }
}

static uint32_t keys_down;   // from the badge
static uint32_t spaces_down; // the space bars, which come as navigation events
static uint32_t usb_down;    // from a USB gamepad
// What the player asked for: leave to the launcher (power button), leave to
// the game list (Esc), or reset the game (F1)
enum { QUIT_NONE, QUIT_TO_LAUNCHER, QUIT_TO_LIST };
static volatile int  quit_asked;
static bool          f1_down;      // F1 resets the game when held for RESET_FRAMES
#define RESET_FRAMES 120             // 2 s: a reset throws away the game in play

// A USB gamepad: the d-pad (or the left stick), and the buttons by their
// place on the pad, as on a SNES pad: bottom B, right A, left Y, top X. HID
// numbers buttons but does not name them; these numberings are konsool-HID's
// (main/badge_hid_drivers.c, tested on a Stadia and a DualShock 4 clone).
// Bit n is the pad's button n + 1.
//
// Standard (Linux / Android: Stadia, 8BitDo, Xbox-like): 0 A (bottom),
// 1 B (right), 3 X (left), 4 Y (top), 6 L1, 7 R1, 10 Select, 11 Start.
static const uint32_t standard_buttons[] = {
    [0] = PAD_B, [1] = PAD_A, [3] = PAD_Y, [4] = PAD_X, [6] = PAD_L, [7] = PAD_R, [10] = PAD_SELECT, [11] = PAD_START,
};
// Sony (DualShock 4, DualSense, and DS4 clones by their descriptor): 0 Square (left), 1 Cross (bottom), 2 Circle
// (right), 3 Triangle (top), 4 L1, 5 R1, 8 Share, 9 Options.
static const uint32_t playstation_buttons[] = {
    [0] = PAD_Y, [1] = PAD_B, [2] = PAD_A, [3] = PAD_X, [4] = PAD_L, [5] = PAD_R, [8] = PAD_SELECT, [9] = PAD_START,
};
// DualShock 3 (054C:0268): 0 Select, 3 Start, 10 L1, 11 R1, 12 Triangle,
// 13 Circle, 14 Cross, 15 Square. Its d-pad (4-7) comes as directions.
static const uint32_t dualshock3_buttons[] = {
    [0] = PAD_SELECT, [3] = PAD_START, [10] = PAD_L, [11] = PAD_R,
    [12] = PAD_X,     [13] = PAD_A,    [14] = PAD_B, [15] = PAD_Y,
};

static uint32_t pad_from_usb(const usb_hid_pad_t* pad) {
    if (!pad->connected) {
        return 0;
    }
    uint32_t bits = 0;
    if ((pad->hat & USB_HID_HAT_UP) || pad->axis[1] < -16384) bits |= PAD_UP;
    if ((pad->hat & USB_HID_HAT_DOWN) || pad->axis[1] > 16384) bits |= PAD_DOWN;
    if ((pad->hat & USB_HID_HAT_LEFT) || pad->axis[0] < -16384) bits |= PAD_LEFT;
    if ((pad->hat & USB_HID_HAT_RIGHT) || pad->axis[0] > 16384) bits |= PAD_RIGHT;
    const uint32_t* names = standard_buttons;
    size_t          count = sizeof(standard_buttons) / sizeof(standard_buttons[0]);
    if (pad->vid == 0x054C && pad->pid == 0x0268) {
        names = dualshock3_buttons;
        count = sizeof(dualshock3_buttons) / sizeof(dualshock3_buttons[0]);
    } else if (pad->vid == 0x054C || pad->ds4_shaped) {
        names = playstation_buttons;
        count = sizeof(playstation_buttons) / sizeof(playstation_buttons[0]);
    }
    for (size_t i = 0; i < count; i++) {
        if (pad->buttons.now & (1u << i)) {
            bits |= names[i];
        }
    }
    return bits;
}

static void poll_input(void) {
    static QueueHandle_t queue;
    if (queue == NULL) {
        bsp_input_get_queue(&queue);
    }
    bsp_input_event_t event;
    while (queue != NULL && xQueueReceive(queue, &event, 0) == pdTRUE) {
        switch (event.type) {
            case INPUT_EVENT_TYPE_SCANCODE: {
                const uint32_t code    = event.args_scancode.scancode;
                const bool     release = (code & BSP_INPUT_SCANCODE_RELEASE_MODIFIER) != 0;
                const uint32_t key     = code & ~(uint32_t)BSP_INPUT_SCANCODE_RELEASE_MODIFIER;
                const uint32_t bit     = scancode_bit(key);
                if (!release && key == BSP_INPUT_SCANCODE_ESC) {
                    quit_asked = QUIT_TO_LIST;
                }
                if (key == BSP_INPUT_SCANCODE_F1) {
                    f1_down = !release;
                }
#ifndef SNES_RELEASE
                // F2: the Super FX on core 1 or on the emulator's core, to
                // measure what sharing PSRAM between the cores costs
                if (!release && key == BSP_INPUT_SCANCODE_F2 && Settings.SuperFX) {
                    superfx_async_use(!superfx_async_used());
                    ESP_LOGI(TAG, "F2: the Super FX now runs on %s", superfx_async_used() ? "core 1" : "core 0");
                }
#endif
                if (release) {
                    keys_down &= ~bit;
                } else {
                    keys_down |= bit;
                }
                break;
            }
            case INPUT_EVENT_TYPE_NAVIGATION: {
                const bsp_input_event_args_navigation_t* nav = &event.args_navigation;
                uint32_t                                 bit = 0;
                switch (nav->key) {
                    case BSP_INPUT_NAVIGATION_KEY_SPACE_L: bit = PAD_B; break;
                    case BSP_INPUT_NAVIGATION_KEY_SPACE_M:
                    case BSP_INPUT_NAVIGATION_KEY_SPACE_R: bit = PAD_A; break;
                    case BSP_INPUT_NAVIGATION_KEY_VOLUME_UP:
                    case BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN:
                        if (nav->state) {
                            audio_set_volume(audio_get_volume() +
                                             (nav->key == BSP_INPUT_NAVIGATION_KEY_VOLUME_UP ? 5 : -5));
                        }
                        break;
                    default: break;  // everything else also comes as a scancode
                }
                if (nav->state) {
                    spaces_down |= bit;
                } else {
                    spaces_down &= ~bit;
                }
                break;
            }
            case INPUT_EVENT_TYPE_ACTION:
                if (event.args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON && event.args_action.state) {
                    quit_asked = QUIT_TO_LAUNCHER;
                }
                break;
            default: break;
        }
    }
    usb_hid_pad_t pad;
    if (usb_hid_poll_pad(&pad)) {
        usb_down = pad_from_usb(&pad);
    }
    pad_bits = keys_down | spaces_down | usb_down;
}

// ---- Battery saves ----------------------------------------------------------

// pico-snesPlus's .SAV format, so saves move between the two: the battery
// RAM, and for SPC7110 carts a 32-byte trailer after it ("S7RT", version 1,
// the RTC-4513's 20 bytes at offset 8, a checksum at 28).
#define RTC_TRAILER 32

static char     save_file[160];
static uint32_t saved_crc;

static size_t battery_size(void) {
    return Memory.SRAMSize ? (size_t)Memory.SRAMMask + 1 : 0;
}

static uint32_t trailer_sum(const uint8_t* t) {
    uint32_t sum = 0;
    for (int i = 0; i < RTC_TRAILER - 4; i++) {
        sum = (sum << 1) + (sum >> 31) + t[i];
    }
    return sum;
}

static void make_trailer(uint8_t* t) {
    memset(t, 0, RTC_TRAILER);
    memcpy(t, "S7RT", 4);
    t[4] = 1;
    S9xSPC7110RTCExport(t + 8);
    const uint32_t sum = trailer_sum(t);
    t[28] = (uint8_t)sum;
    t[29] = (uint8_t)(sum >> 8);
    t[30] = (uint8_t)(sum >> 16);
    t[31] = (uint8_t)(sum >> 24);
}

static uint32_t battery_crc(void) {
    uint32_t crc = esp_rom_crc32_le(0, Memory.SRAM, battery_size());
    if (Settings.SPC7110RTC) {
        uint8_t t[RTC_TRAILER];
        make_trailer(t);
        crc = esp_rom_crc32_le(crc, t, sizeof(t));
    }
    return crc;
}

static void load_battery(void) {
    const size_t size = battery_size();
    if (size == 0) {
        return;
    }
    memset(Memory.SRAM, 0, size);
    FILE* f = fopen(save_file, "rb");
    if (f == NULL) {
        ESP_LOGI(TAG, "No battery save yet: %s", save_file);
        return;
    }
    const size_t got = fread(Memory.SRAM, 1, size, f);
    uint8_t      t[RTC_TRAILER];
    if (Settings.SPC7110RTC && fread(t, 1, RTC_TRAILER, f) == RTC_TRAILER && memcmp(t, "S7RT", 4) == 0 &&
        t[4] == 1) {
        const uint32_t sum = trailer_sum(t);
        if (t[28] == (uint8_t)sum && t[29] == (uint8_t)(sum >> 8) && t[30] == (uint8_t)(sum >> 16) &&
            t[31] == (uint8_t)(sum >> 24)) {
            S9xSPC7110RTCImport(t + 8);
        }
    }
    fclose(f);
    ESP_LOGI(TAG, "Battery save read: %u of %u bytes from %s", (unsigned)got, (unsigned)size, save_file);
}

// Writes a save file through a temporary file, so a write that fails halfway
// leaves the old save. `trailer` is the SPC7110 RTC trailer, or NULL.
static bool write_battery(const uint8_t* ram, size_t size, const uint8_t* trailer) {
    mkdir(SNES_SAVE_DIR, 0777);
    char tmp[sizeof(save_file) + 4];
    snprintf(tmp, sizeof(tmp), "%s.tmp", save_file);
    FILE* f = fopen(tmp, "wb");
    if (f == NULL) {
        ESP_LOGE(TAG, "Cannot write %s", tmp);
        return false;
    }
    bool ok = fwrite(ram, 1, size, f) == size;
    if (trailer != NULL) {
        ok = fwrite(trailer, 1, RTC_TRAILER, f) == RTC_TRAILER && ok;
    }
    ok = fclose(f) == 0 && ok;
    if (!ok) {
        ESP_LOGE(TAG, "Writing %s failed", tmp);
        remove(tmp);
        return false;
    }
    remove(save_file);  // FAT's rename does not overwrite
    if (rename(tmp, save_file) != 0) {
        ESP_LOGE(TAG, "Cannot rename %s", tmp);
        return false;
    }
    ESP_LOGI(TAG, "Battery save written: %u bytes to %s", (unsigned)size, save_file);
    return true;
}

// The save task writes the 30 s saves, so the emulator does not wait for the
// SD card. On the emulator's task a write of 32 KB emptied the sound ring
// every time (4 underruns): a Super FX cart's battery RAM is the chip's work
// RAM, which changes all the time, so Star Fox wrote every 30 s. The
// emulator copies the battery RAM (microseconds) and hands the copy over.
static uint8_t*          save_copy;         // battery RAM, then the RTC trailer
static size_t            save_copy_size;
static uint32_t          save_copy_crc;
static bool              save_copy_trailer;
static SemaphoreHandle_t save_idle;         // held while the save task writes
static TaskHandle_t      save_task_handle;

static void save_task(void* arg) {
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        const int64_t t0 = esp_timer_get_time();
        if (write_battery(save_copy, save_copy_size, save_copy_trailer ? save_copy + save_copy_size : NULL)) {
            saved_crc = save_copy_crc;
        }
        ESP_LOGI(TAG, "Battery save took %lld ms on the save task", (esp_timer_get_time() - t0) / 1000);
        xSemaphoreGive(save_idle);
    }
}

static void save_task_start(void) {
    const size_t size = battery_size();
    if (size == 0 || save_task_handle != NULL) {
        return;
    }
    save_copy = heap_caps_malloc(size + RTC_TRAILER, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    save_idle = xSemaphoreCreateBinary();
    if (save_copy == NULL || save_idle == NULL) {
        ESP_LOGW(TAG, "No save task: the 30 s saves are written by the emulator");
        return;
    }
    xSemaphoreGive(save_idle);
    // Core 1, above the Super FX worker (1): it mostly waits for the SD card
    if (xTaskCreatePinnedToCore(save_task, "snes-save", 4096, NULL, 2, &save_task_handle, 1) != pdPASS) {
        save_task_handle = NULL;
        ESP_LOGW(TAG, "No save task: the 30 s saves are written by the emulator");
    }
}

// Writes the battery RAM when it changed since the last write. In the
// background: hands a copy to the save task, or skips this round while that
// task still writes the last one. Otherwise (at leave): waits for the save
// task, then writes here.
static void save_battery(bool in_background) {
    superfx_async_wait();  // a Super FX game's battery RAM is the chip's work RAM
    const size_t size = battery_size();
    if (size == 0 || save_file[0] == '\0') {
        return;
    }
    if (in_background && save_task_handle != NULL) {
        if (xSemaphoreTake(save_idle, 0) != pdTRUE) {
            return;  // still writing the last one
        }
        memcpy(save_copy, Memory.SRAM, size);
        uint32_t crc = esp_rom_crc32_le(0, save_copy, size);
        save_copy_trailer = Settings.SPC7110RTC;
        if (save_copy_trailer) {
            make_trailer(save_copy + size);
            crc = esp_rom_crc32_le(crc, save_copy + size, RTC_TRAILER);
        }
        if (crc == saved_crc) {
            xSemaphoreGive(save_idle);
            return;
        }
        save_copy_size = size;
        save_copy_crc  = crc;
        xTaskNotifyGive(save_task_handle);
        return;
    }
    if (save_task_handle != NULL) {
        xSemaphoreTake(save_idle, portMAX_DELAY);  // a write in progress ends first
    }
    const uint32_t crc = battery_crc();
    if (crc != saved_crc) {
        uint8_t t[RTC_TRAILER];
        if (Settings.SPC7110RTC) {
            make_trailer(t);
        }
        if (write_battery(Memory.SRAM, size, Settings.SPC7110RTC ? t : NULL)) {
            saved_crc = crc;
        }
    }
    if (save_task_handle != NULL) {
        xSemaphoreGive(save_idle);
    }
}

// ---- Save states --------------------------------------------------------------

// The whole machine, written at leave and read at start, so a game goes on
// where it was left. snes9x's snapshot (core/snes_snapshot.c, from retro-go
// by way of Retro_Metro) holds the CPU, PPU, DMA, APU, sound and the RAMs,
// but none of the expansion chips' own state: for those carts a state would
// come back broken, so they keep only their battery save. Retro_Metro's
// rm_snes.c makes the same choice.
static char state_file[192];

static bool states_supported(void) {
    return !(Settings.SA1 || Settings.SuperFX || Settings.SDD1 || Settings.SPC7110 || Settings.C4 ||
             Settings.OBC1 || Settings.DSP1Master || Settings.SRTC);
}

static void save_state(void) {
    if (state_file[0] == '\0' || !states_supported()) {
        return;
    }
    char tmp[sizeof(state_file) + 4];
    snprintf(tmp, sizeof(tmp), "%s.tmp", state_file);
    if (!S9xSaveState(tmp)) {
        ESP_LOGE(TAG, "Writing %s failed", tmp);
        remove(tmp);
        return;
    }
    remove(state_file);  // FAT's rename does not overwrite
    if (rename(tmp, state_file) != 0) {
        ESP_LOGE(TAG, "Cannot rename %s", tmp);
        return;
    }
    ESP_LOGI(TAG, "State saved to %s", state_file);
}

// After the state, the battery save is read again: it is never older than the
// state (both are written at leave, the battery also every 30 s), and a crash
// after an in-game save must not bring back the older battery RAM.
static void load_state(void) {
    if (state_file[0] == '\0' || !states_supported()) {
        return;
    }
    FILE* f = fopen(state_file, "rb");
    if (f == NULL) {
        ESP_LOGI(TAG, "No state yet: %s", state_file);
        return;
    }
    fclose(f);
    if (!snes_state_load(state_file)) {
        ESP_LOGE(TAG, "State %s could not be read: starting the game afresh", state_file);
        S9xReset();
        return;
    }
    ESP_LOGI(TAG, "State read from %s: the game goes on where it was left", state_file);
}

// ---- The machine ------------------------------------------------------------

static uint8_t*     rom;
static size_t       rom_size;
static int          screen_now;  // the screen block snes9x draws into
static size_t       shown_w, shown_h, shown_stride;
static TaskHandle_t emu_handle;

// Frame counters for the log
static uint32_t frames_run, frames_drawn;

static void settings_defaults(void) {
    memset(&Settings, 0, sizeof(Settings));
    Settings.CyclesPercentage  = 100;
    Settings.H_Max             = SNES_CYCLES_PER_SCANLINE;
    Settings.HBlankStart       = (256 * Settings.H_Max) / SNES_HCOUNTER_MAX;
    Settings.FrameTimePAL      = 20000;
    Settings.FrameTimeNTSC     = 16667;
    Settings.ControllerOption  = SNES_JOYPAD;
    Settings.SoundPlaybackRate = out_rate;
    Settings.SoundInputRate    = out_rate;
    Settings.SoundBufferSize   = 1024;
    Settings.SoundMixInterval  = 0;
    Settings.InterpolatedSound = false;
    Settings.DisableSoundEcho  = false;
    Settings.Mute              = false;
    Settings.APUEnabled        = true;
    Settings.Shutdown          = true;
}

// Picks a screen block the display does not use, for the next frame to be
// drawn into. False when none is free (cannot happen with three: at most one
// is read and one waits).
static bool pick_screen(void) {
    for (int k = 0; k < SCREENS; k++) {
        const int i = (screen_now + 1 + k) % SCREENS;
        if (!display_picture_busy(screen_picture(i))) {
            screen_now = i;
            use_screen(i);
            return true;
        }
    }
    return false;
}

// Hands the frame snes9x drew to the display task, which scales it onto the
// panel while the next frame runs. The hi-res mode (512 wide, 224 or 239
// high) is halved across in place by averaging pixel pairs, so it keeps the
// shape of the normal mode instead of showing at 800x350. Interlaced frames
// (512 x 448) keep all their pixels.
static void present_frame(void) {
    int w = IPPU.RenderedScreenWidth, h = IPPU.RenderedScreenHeight;
    if (w <= 0 || w > FB_W) w = 256;
    if (h <= 0 || h > FB_H) h = 224;
    uint16_t*      picture = screen_picture(screen_now);
    const uint32_t stride  = GFX.RealPitch / 2;  // pixels a line
    if (w > 256 && h <= 240) {
        for (int y = 0; y < h; y++) {
            uint16_t* line = picture + y * stride;
            for (int x = 0; x < w / 2; x++) {
                const uint16_t a = line[2 * x], b = line[2 * x + 1];
                line[x]          = (uint16_t)(((a & 0xF7DE) >> 1) + ((b & 0xF7DE) >> 1));
            }
        }
        w = 256;
    }
    if ((size_t)w != shown_w || (size_t)h != shown_h || stride != shown_stride) {
        display_present_wait();
        if (display_set_picture_size((size_t)w, (size_t)h) != ESP_OK ||
            display_set_picture_stride(stride) != ESP_OK) {
            return;
        }
        shown_w      = (size_t)w;
        shown_h      = (size_t)h;
        shown_stride = stride;
    }
    display_present_async(picture);
    frames_drawn++;
}

static void leave(void) {
    const bool to_list = quit_asked == QUIT_TO_LIST;
    ESP_LOGI(TAG, "Leaving to the %s: %u frames run", to_list ? "game list" : "launcher", (unsigned)frames_run);
    // Writing the profile and the save takes seconds, without frames: the
    // stall watcher must not restart the badge in the middle of it.
    crashlog_pause(true);
    superfx_async_wait();
    sdlog_flush();
    // The save first: it matters more than the profile. Each step logs and
    // flushes, to find where builds 4 and 5 stopped (profile.bin created at
    // 0 bytes, no save, no crash report).
    save_battery(false);
    save_state();
    ESP_LOGI(TAG, "Leaving: saved, stopping the sound");
    sdlog_flush();
    audio_stop();
    ESP_LOGI(TAG, "Leaving: sound stopped, stopping USB");
    sdlog_flush();
    usb_hid_stop();
#ifndef SNES_RELEASE
    ESP_LOGI(TAG, "Leaving: USB stopped, writing the profile");
    sdlog_flush();
    profiler_stop(SNES_DATA_DIR "/profile.bin");
#endif
    ESP_LOGI(TAG, "Leaving: done");
    sdlog_stop();
    if (to_list) {
        // The launcher keeps this app in RTC memory as the one to start, so
        // a restart comes back to it, at the game list.
        esp_restart();
    }
    bsp_device_restart_to_launcher();
    for (;;) {
        vTaskDelay(portMAX_DELAY);
    }
}

static void emu_task(void* arg) {
    (void)arg;
    const double fps            = Settings.PAL ? 50.006979 : 60.098814;  // 21477272 Hz / (1364 x 262)
    double       due            = 0;
    int64_t      log_start      = esp_timer_get_time();
    uint32_t     log_run        = 0;
    uint32_t     log_drawn      = 0;
    int64_t      busy_us        = 0;
    int64_t      drawn_us       = 0;  // of busy_us, in the frames that were drawn
    uint64_t     log_gsu_us     = superfx_async_busy_us();
    uint32_t     last_underruns = 0;
    uint32_t     since_save     = 0;
    uint32_t     skipped        = 0;
    // The longest run of skipped frames before one is drawn anyway, from what
    // a drawn and a skipped frame cost (running averages, in us). A Star Fox
    // level: 42 ms drawn, 5 ms skipped (build 11). Drawing 1 frame in k fits
    // the frame when (drawn + (k - 1) x skipped) / k <= the budget, which is
    // a frame less 3 ms for the sound and the rest.
    double       drawn_avg      = 8000;
    double       skipped_avg    = 4000;
    uint32_t     max_skip       = 3;
    uint32_t     log_consumed   = consumed;

    for (;;) {
        poll_input();
        if (quit_asked != QUIT_NONE) {
            leave();
        }
        static uint32_t f1_frames;
        f1_frames = f1_down ? f1_frames + 1 : 0;
        if (f1_frames == RESET_FRAMES) {
            ESP_LOGI(TAG, "Reset (F1 held 2 s)");
            S9xSoftReset();
        }

        // Draw this frame when the ring holds enough sound to cover what a
        // drawn frame costs, on top of RING_LOW. A game that cannot keep up
        // still draws one frame in max_skip + 1. (Build 12 drew whenever the
        // ring was above RING_LOW: in Star Fox each such draw took 38 ms and
        // emptied the ring again.)
        const uint32_t draw_at  = RING_LOW + (uint32_t)(drawn_avg * out_rate / 1e6);
        const bool     draw     = (ring_fill() >= draw_at || skipped >= max_skip) && pick_screen();
        skipped                 = draw ? 0 : skipped + 1;
        IPPU.RenderThisFrame    = draw;
        const int64_t t0        = esp_timer_get_time();
        S9xMainLoop();
        frames_run++;
        if (Settings.SPC7110RTC) {
            S9xSPC7110RTCTick((uint64_t)(frames_run * 1000000.0 / fps));
        }
        if (draw) {
            present_frame();
        }
        const int64_t took = esp_timer_get_time() - t0;
        busy_us += took;
        if (draw) {
            drawn_us += took;
            drawn_avg = drawn_avg * 0.9 + took * 0.1;
        } else {
            skipped_avg = skipped_avg * 0.9 + took * 0.1;
        }
        {
            const double budget = 1e6 / fps - 3000;
            uint32_t     k      = 4;  // draw 1 in k
            if (skipped_avg < budget - 500) {
                while (k < 8 && (drawn_avg + (k - 1) * skipped_avg) / k > budget) {
                    k++;
                }
            } else {
                k = 8;
            }
            max_skip = k - 1;
        }

        due += out_rate / fps;
        const uint32_t n = (uint32_t)due;
        due -= n;
        mix_into_ring(n);  // waits while the ring is full: this paces the game
        crashlog_progress();

        // The battery RAM, every 30 s when it changed
        if (++since_save >= 30 * 60) {
            since_save = 0;
            save_battery(true);
        }

#ifndef SNES_RELEASE
        const int64_t now = esp_timer_get_time();
        if (now - log_start >= 5000000) {
            const double   secs  = (now - log_start) / 1e6;
            const uint32_t taken = consumed;
            // The codec's rate and ours should match: frames run x out_rate / fps
            ESP_LOGI(TAG,
                     "%.1f frames/s run, %.1f drawn, %.2f ms emulation a frame, %u underruns, ring %u, "
                     "codec took %.0f Hz",
                     (frames_run - log_run) / secs, (frames_drawn - log_drawn) / secs,
                     busy_us / 1000.0 / (frames_run - log_run), (unsigned)(underruns - last_underruns),
                     (unsigned)ring_fill(), (taken - log_consumed) / secs);
            log_consumed = taken;
            // Where the time goes: frames drawn against frames skipped, and
            // the Super FX's share of core 1
            const uint32_t run_n   = frames_run - log_run;
            const uint32_t drawn_n = frames_drawn - log_drawn;
            const uint64_t gsu_us  = superfx_async_busy_us();
            ESP_LOGI(TAG, "  drawn frames %.2f ms, skipped %.2f ms, Super FX on core 1 %.0f%% (%s), draws at least 1 in %u",
                     drawn_n ? drawn_us / 1000.0 / drawn_n : 0.0,
                     run_n > drawn_n ? (busy_us - drawn_us) / 1000.0 / (run_n - drawn_n) : 0.0,
                     (gsu_us - log_gsu_us) / 1e4 / secs, superfx_async_used() ? "on" : "off",
                     (unsigned)(max_skip + 1));
            log_gsu_us = gsu_us;
            drawn_us   = 0;
            log_start      = now;
            log_run        = frames_run;
            log_drawn      = frames_drawn;
            busy_us        = 0;
            last_underruns = underruns;
        }
#endif
    }
}

static void alloc_failed(size_t size, uint32_t caps, const char* function) {
    ESP_LOGW(TAG, "Allocation of %u bytes (caps 0x%x) failed in %s; internal %u free (largest %u), PSRAM %u free",
             (unsigned)size, (unsigned)caps, function ? function : "?",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

#ifndef SNES_RELEASE
// Every two seconds: is the emulator alive, and how much memory is left.
// Free sizes only: heap_caps_get_largest_free_block() walks every block with
// interrupts off (15-27 ms in tanmatsu-fallout), which delays the panel's
// refresh interrupt and makes the screen blink light blue.
static void heartbeat_task(void* arg) {
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        ESP_LOGI(TAG,
                 "alive: CPU %d MHz, internal %u free, PSRAM %u free, stack %u words left",
                 esp_clk_cpu_freq() / 1000000, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 emu_handle ? (unsigned)uxTaskGetStackHighWaterMark(emu_handle) : 0u);
        sdlog_sync();
    }
}
#endif

// The frames the audio task had handed over, and when, read as a pair.
static void consumed_now(uint32_t* frames, int64_t* us) {
    taskENTER_CRITICAL(&consumed_lock);
    *frames = consumed;
    *us     = consumed_us;
    taskEXIT_CRITICAL(&consumed_lock);
}

// Counts the frames the audio task hands to the codec for about a second,
// while it plays silence. The I2S writes block on the codec, so that is its
// real rate. Measured from one block to another, not from the clock, so the
// 512-frame blocks do not round it.
static void measure_codec_rate(void) {
    vTaskDelay(pdMS_TO_TICKS(200));  // the DMA buffers fill first
    uint32_t c0, c1;
    int64_t  t0, t1;
    consumed_now(&c0, &t0);
    vTaskDelay(pdMS_TO_TICKS(1000));
    consumed_now(&c1, &t1);
    const uint32_t rate = (uint32_t)((uint64_t)(c1 - c0) * 1000000 / (uint64_t)(t1 - t0));
    if (rate > AUDIO_SAMPLE_RATE * 3 / 4 && rate < AUDIO_SAMPLE_RATE * 5 / 4) {
        out_rate = rate;
    }
    ESP_LOGI(TAG, "Codec asked for %d Hz, measured %u Hz, mixing at %u Hz", AUDIO_SAMPLE_RATE, (unsigned)rate,
             (unsigned)out_rate);
}

static const char* load_rom(const char* path) {
    FILE* f = fopen(path, "rb");
    if (f == NULL) {
        return "Cannot open the ROM file.";
    }
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0x8000 || size > 8 * 1024 * 1024) {
        fclose(f);
        return "This file is not a SNES ROM\n(it is too small or too large).";
    }
    rom = heap_caps_malloc((size_t)size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (rom == NULL) {
        fclose(f);
        return "Not enough memory for this ROM.";
    }
    const int64_t t0  = esp_timer_get_time();
    const size_t  got = fread(rom, 1, (size_t)size, f);
    fclose(f);
    if (got != (size_t)size) {
        return "Reading the ROM file failed.";
    }
    rom_size = (size_t)size;
    ESP_LOGI(TAG, "ROM %s: %u bytes in %lld ms", path, (unsigned)rom_size,
             (long long)((esp_timer_get_time() - t0) / 1000));
    return NULL;
}

const char* snes_tanmatsu_start(const char* rom_path, const char* save_path) {
#if CONFIG_PM_ENABLE
    static esp_pm_lock_handle_t pm_lock;
    if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "snes", &pm_lock) == ESP_OK) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif
    heap_caps_register_failed_alloc_callback(alloc_failed);
    snprintf(save_file, sizeof(save_file), "%s", save_path ? save_path : "");
    // The state beside the battery save: <name>.sav and <name>.sst
    state_file[0] = '\0';
    const size_t save_len = strlen(save_file);
    if (save_len > 4 && save_len < sizeof(state_file)) {
        snprintf(state_file, sizeof(state_file), "%.*s.sst", (int)(save_len - 4), save_file);
    }

    const char* err = load_rom(rom_path);
    if (err != NULL) {
        return err;
    }

    // The order pico-snesPlus uses: the APU first (a 64 KB block while the
    // heap is whole), then memory, sound, the playback rate, the ROM, the
    // display.
    settings_defaults();
    if (!S9xInitAPU()) return "The emulator could not start: APU.";
    if (!S9xInitMemory()) return "The emulator could not start: memory.";
    if (!S9xInitSound(0, 0)) return "The emulator could not start: sound.";
    S9xSetPlaybackRate(AUDIO_SAMPLE_RATE);
    Memory.ROM           = rom;
    Memory.ROM_AllocSize = rom_size;
    Memory.ROM_Offset    = 0;
    Memory.ROMReadOnly   = false;
    if (!LoadROM(NULL)) {
        return "This file is not a SNES ROM\nthat the emulator can read.";
    }
    S9xReset();
    if (!S9xInitDisplay() || !S9xInitGFX()) {
        return "The emulator could not start: display.";
    }
    if (Settings.SuperFX && !superfx_async_start()) {
        ESP_LOGW(TAG, "The Super FX runs on the emulator's core: no task for it");
    }
    load_state();
    load_battery();
    saved_crc = battery_size() ? battery_crc() : 0;
    save_task_start();

    const char* chip = Settings.SuperFX ? ", Super FX" : Settings.SA1 ? ", SA-1" : Settings.SDD1 ? ", S-DD1"
                     : Settings.SPC7110 ? ", SPC7110" : Settings.C4 ? ", C4" : Settings.OBC1 ? ", OBC1"
                     : Settings.DSP1Master ? ", DSP-1" : "";
    ESP_LOGI(TAG, "%s%s%s, battery RAM %u bytes", Memory.HiROM ? "HiROM" : "LoROM", chip,
             Settings.PAL ? ", PAL" : ", NTSC", (unsigned)battery_size());

    shown_w      = 256;
    shown_h      = 224;
    shown_stride = FB_W;
    if (display_init(shown_w, shown_h) != ESP_OK || display_set_picture_stride(shown_stride) != ESP_OK) {
        return "The display could not start.";
    }

    ring_space = xSemaphoreCreateBinary();
    if (ring_space == NULL || audio_start(audio_fill) != ESP_OK) {
        return "The sound could not start.";
    }
    measure_codec_rate();
    Settings.SoundPlaybackRate = out_rate;
    Settings.SoundInputRate    = out_rate;
    S9xSetPlaybackRate(out_rate);

    // This task runs on core 0 at priority 1, below the emulator. A game
    // that needs the whole frame (Super Mario World, resumed from a state:
    // 16.1 ms of 16.6) never lets it run again, and the USB host started
    // 50 s late. So it goes above the emulator until the start is done.
    const UBaseType_t priority = uxTaskPriorityGet(NULL);
    vTaskPrioritySet(NULL, 6);
    // The emulator's stack in internal RAM: it is used all the time.
    if (xTaskCreatePinnedToCore(emu_task, "snes", 16384, NULL, 5, &emu_handle, 0) != pdPASS) {
        vTaskPrioritySet(NULL, priority);
        return "The emulator task could not start.";
    }
    usb_hid_start();
    crashlog_watch();
#ifndef SNES_RELEASE
    profiler_start(emu_handle, 0);
    xTaskCreatePinnedToCore(heartbeat_task, "snes-heartbeat", 3072, NULL, 2, NULL, 1);
#endif
    vTaskPrioritySet(NULL, priority);
    return NULL;
}

void snes_tanmatsu_quit(void) {
    quit_asked = QUIT_TO_LAUNCHER;
    for (;;) {
        vTaskDelay(portMAX_DELAY);
    }
}
