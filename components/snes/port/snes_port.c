// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The SNES on the badge: the port functions the snes9x core calls
// (port_alloc_*, S9xInitDisplay, S9xReadJoypad and stubs), and the machine
// around it: the ROM, the frame loop, the picture, the sound, the keys, the
// menu, the battery saves and the save states.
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
//
// The menu (the port kit's tpk_menu, with this app's rows in gamemenu.c)
// runs on the emulator's task: while it shows, no frame runs, and the audio
// task plays silence (soundring.c). What must not be lost goes to the card
// the moment the menu opens, on the saver's task behind it: the power
// button, held half a second more, cuts the power.

#include "snes_tanmatsu.h"
#include "snes_state.h"
#include "superfx_async.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "audio.h"
#include "bsp/device.h"
#include "bsp/input.h"
#include "crashlog.h"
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
#include "gamemenu.h"
#include "input.h"
#include "pages.h"
#include "picshape.h"
#include "profiler.h"
#include "safefile.h"
#include "sdlog.h"
#include "soundring.h"
#include "testplay.h"
#include "toast.h"
#include "tpk_display.h"
#include "tpk_panel_refresh.h"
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
static unsigned hot_in_psram;  // blocks of the hot set that did not fit in internal RAM

void* port_alloc_sram(size_t bytes) {
    void* p = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p == NULL) {
        hot_in_psram++;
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
        screens[i] = (uint8_t*)tpk_display_alloc_buffer(SCREEN_BLOCK / 2, 1);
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

// Stereo frames, in a ring (soundring.c). About 4 SNES frames of sound may
// wait in it: 70 ms. With 600 as the low mark (build 2), a Mario Kart race
// ran the ring dry 45 times in 5 s: the audio task takes 512 frames at once.
#define RING_HIGH    2200  // the emulator waits above this
#define RING_LOW     1100  // below this, the next frame is not drawn
#define MIX_CHUNK    512   // the core mixes at most 660 stereo frames a call

static SemaphoreHandle_t ring_space;
static volatile uint32_t underruns;
static volatile uint32_t consumed;  // stereo frames the codec took, for its real rate
static volatile int64_t  consumed_us;  // when `consumed` last grew
static portMUX_TYPE      consumed_lock = portMUX_INITIALIZER_UNLOCKED;

// The rate the codec really runs at. Asked for 32000 Hz, the first badge run
// drained 34130 frames a second (16/15 of it): the game ran 6.5% fast and
// high. So the rate is measured at the start, and the core mixes at that.
static uint32_t out_rate = AUDIO_SAMPLE_RATE;

// The audio task asks for a block. While the menu shows the ring gives
// silence and keeps what waits in it; the blocks go on, so the codec's
// clock, and the count below, never stop.
static void audio_fill(int16_t* samples, int frames) {
    if (soundring_read(samples, frames)) {
        underruns++;
    }
    const int64_t now = esp_timer_get_time();
    taskENTER_CRITICAL(&consumed_lock);
    consumed += (uint32_t)frames;
    consumed_us = now;
    taskEXIT_CRITICAL(&consumed_lock);
    xSemaphoreGive(ring_space);
}

static int16_t mix[MIX_CHUNK * 2];

// Mixes `frames` stereo frames of the DSP's output into the ring, waiting for
// room when the ring is full.
static void mix_into_ring(uint32_t frames) {
    while (frames > 0) {
        const uint32_t n = frames < MIX_CHUNK ? frames : MIX_CHUNK;
        S9xMixSamples(mix, (int32_t)(n * 2));
        while (soundring_level() + n > RING_HIGH) {
            xSemaphoreTake(ring_space, pdMS_TO_TICKS(50));
        }
        soundring_write(mix, n);
        frames -= n;
    }
}

// The game stands still (the menu, a load): the speaker fades to silence in
// 4 ms and stays there. Returns when it is silent: the audio task takes a
// block every 16 ms.
static void sound_pause(void) {
    soundring_pause(true);
    for (int i = 0; i < 20 && !soundring_silent(); i++) {
        vTaskDelay(1);
    }
}

// The game goes on. `fresh`: it is not the game that stood still (a load, a
// restart), so the sound that waited is not its sound.
static void sound_resume(bool fresh) {
    if (fresh && soundring_silent()) {
        soundring_drop();
    }
    soundring_pause(false);
}

// ---- Keys -------------------------------------------------------------------

static bool f6_was_down;

// Reads the keys, the gamepad and the mouse. Returns the EV_* (input.h)
// that happened: the menu's keys and the app's own.
static uint32_t poll_input(void) {
    static QueueHandle_t queue;
    if (queue == NULL) {
        bsp_input_get_queue(&queue);
    }
    uint32_t          events = 0;
    bsp_input_event_t event;
    while (queue != NULL && xQueueReceive(queue, &event, 0) == pdTRUE) {
        events |= input_event(&event);
#ifndef SNES_RELEASE
        // F6: the Super FX on core 1 or on the emulator's core, to measure
        // what sharing PSRAM between the cores costs (F2 until 0.2.1, which
        // is the save key now)
        if (event.type == INPUT_EVENT_TYPE_SCANCODE) {
            const uint32_t code = event.args_scancode.scancode;
            const bool     down = (code & BSP_INPUT_SCANCODE_RELEASE_MODIFIER) == 0;
            if ((code & ~(uint32_t)BSP_INPUT_SCANCODE_RELEASE_MODIFIER) == BSP_INPUT_SCANCODE_F6) {
                if (down && !f6_was_down && Settings.SuperFX) {
                    superfx_async_use(!superfx_async_used());
                    ESP_LOGI(TAG, "F6: the Super FX now runs on %s", superfx_async_used() ? "core 1" : "core 0");
                }
                f6_was_down = down;
            }
        }
#endif
    }
    events   |= usb_hid_poll();
    pad_bits  = input_pad();
    return events;
}

// The menu closed, or a load is done: no key that was down for that is a key
// of the game. The gamepad is read first, so that a button that chose a row
// and is still down stays unseen until it was let go.
static void forget_input(void) {
    usb_hid_poll();
    input_reset();
    f6_was_down = false;
    pad_bits    = 0;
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
    mkdir(PAGES_SAVES, 0777);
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

// ---- Save states --------------------------------------------------------------

// The whole machine in one block, so a game goes on where it was left, and
// so the player can save and load by hand. snes9x's snapshot
// (core/snes_snapshot.c, from retro-go by way of Retro_Metro) holds the CPU,
// PPU, DMA, APU, sound and the RAMs, but none of the expansion chips' own
// state: for those carts a state would come back broken, so they keep only
// their battery save. Retro_Metro's rm_snes.c makes the same choice.
//
// The files, in the saves folder beside <name>.sav:
//   <name>.sst          where the game was left (written when the menu
//                       opens and when the app leaves, read at the start)
//   <name>.slot1.sst    to .slot4.sst: the player's own, by Save and Load
// All in the format of version 0.2.1's <name>.sst (snes_state.c).
#define STATE_PATH_LEN 192
#define GAME_NAME_LEN  128

static char     game_path[SETTINGS_PATH_LEN];  // the ROM's file
static char     game_name[GAME_NAME_LEN];      // its name, without folders and ending
static char     state_file[STATE_PATH_LEN];    // where the game was left
static uint8_t* state_copy;                    // a state on its way to or from the card
static size_t   state_room;

static bool states_supported(void) {
    return !(Settings.SA1 || Settings.SuperFX || Settings.SDD1 || Settings.SPC7110 || Settings.C4 ||
             Settings.OBC1 || Settings.DSP1Master || Settings.SRTC);
}

static void slot_path(char* path, size_t size, int slot) {
    snprintf(path, size, PAGES_SAVES "/%s.slot%d.sst", game_name, slot);
}

#ifdef SNES_TEST
// A sum over the console's memory and its video memory: the same after a
// load as at the save, and another one a few seconds of play later
static uint32_t machine_sum(void) {
    return esp_rom_crc32_le(esp_rom_crc32_le(0, Memory.RAM, 0x20000), Memory.VRAM, 0x10000);
}
#endif

// ---- The saver ----------------------------------------------------------------

// The saver's task writes to the card, so the emulator does not wait for
// it. On the emulator's task a write of 32 KB emptied the sound ring every
// time (4 underruns): a Super FX cart's battery RAM is the chip's work RAM,
// which changes all the time, so Star Fox wrote every 30 s. The emulator
// copies what must be written (microseconds for the battery RAM, a few
// milliseconds for a state) and hands the copies over.
static uint8_t*          save_copy;  // battery RAM, then the RTC trailer
static SemaphoreHandle_t save_idle;  // held while the saver has a job
static TaskHandle_t      save_task_handle;
static struct {
    bool       battery;
    size_t     battery_bytes;
    uint32_t   battery_crc;
    bool       battery_trailer;
    bool       state;
    size_t     state_bytes;
    char       state_path[STATE_PATH_LEN];
    int        slot;  // 0: where the game was left
    bool       choices;
    settings_t choices_copy;
} job;
static volatile bool job_state_ok;  // the last state that the saver wrote got to the card
static volatile int  slot_written;  // a slot saved by F2: its number when it is on the card, minus that when not

static void save_task(void* arg) {
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        const int64_t t0 = esp_timer_get_time();
        if (job.battery &&
            write_battery(save_copy, job.battery_bytes, job.battery_trailer ? save_copy + job.battery_bytes : NULL)) {
            saved_crc = job.battery_crc;
        }
        const int64_t t1 = esp_timer_get_time();
        if (job.state) {
            job_state_ok = safefile_write(job.state_path, state_copy, job.state_bytes);
            if (!job_state_ok) {
                ESP_LOGE(TAG, "Writing %s failed", job.state_path);
            }
            if (job.slot != 0) {
                slot_written = job_state_ok ? job.slot : -job.slot;
            }
        }
        const int64_t t2 = esp_timer_get_time();
        if (job.choices && !settings_save(&job.choices_copy, PAGES_CHOICES)) {
            ESP_LOGW(TAG, "The choices were not written to %s", PAGES_CHOICES);
        }
        ESP_LOGI(TAG, "The saver: battery %s, state %s, choices %s, %lld ms", job.battery ? "written" : "-",
                 job.state ? job.state_path : "-", job.choices ? "written" : "-", (esp_timer_get_time() - t0) / 1000);
#ifdef SNES_TEST
        testplay_record("the saver wrote: battery %s in %lld ms, state %s (%u bytes, %s) in %lld ms, choices %s",
                        job.battery ? "yes" : "no", (long long)((t1 - t0) / 1000),
                        job.state ? strrchr(job.state_path, '/') + 1 : "none", (unsigned)(job.state ? job.state_bytes : 0),
                        !job.state ? "-" : job_state_ok ? "on the card" : "NOT WRITTEN", (long long)((t2 - t1) / 1000),
                        job.choices ? "yes" : "no");
#else
        (void)t1, (void)t2;
#endif
        job.battery = job.state = job.choices = false;
        xSemaphoreGive(save_idle);
    }
}

// Memory for the copies, and the task. NULL, or why the game cannot start.
static const char* saver_start(void) {
    const size_t battery = battery_size();
    if (battery != 0) {
        save_copy = heap_caps_malloc(battery + RTC_TRAILER, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (save_copy == NULL) {
            return "Not enough memory for the battery save.";
        }
    }
    if (states_supported()) {
        // The card's driver writes into this when a state is read: it starts
        // on a cache line of 128 bytes and ends on one (see safefile.h)
        state_room = (snes_state_bytes() + 127) & ~(size_t)127;
        state_copy = heap_caps_aligned_alloc(128, state_room, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (state_copy == NULL) {
            return "Not enough memory for the save states.";
        }
    }
    save_idle = xSemaphoreCreateBinary();
    if (save_idle == NULL) {
        return "The saver could not start.";
    }
    xSemaphoreGive(save_idle);
    // Core 1, above the Super FX worker (1): it mostly waits for the SD card
    if (xTaskCreatePinnedToCore(save_task, "snes-save", 4096, NULL, 2, &save_task_handle, 1) != pdPASS) {
        return "The saver could not start.";
    }
    return NULL;
}

// Waits until the saver has nothing on its way to the card
static void saver_wait(void) {
    xSemaphoreTake(save_idle, portMAX_DELAY);
    xSemaphoreGive(save_idle);
}

typedef enum {
    SAVE_IF_FREE,   // skip this round while the saver still writes the last one
    SAVE_BEHIND,    // hand it over and go on
    SAVE_AND_WAIT,  // return when it is on the card
} save_how_t;

// Writes what changed since it was written: the battery RAM and the player's
// choices; and the game as it stands to `state_path` (NULL: no state; `slot`
// 0 for where the game was left). False: with SAVE_AND_WAIT, the state did
// not get to the card.
static bool save_things(save_how_t how, const char* state_path, int slot) {
    if (xSemaphoreTake(save_idle, how == SAVE_IF_FREE ? 0 : portMAX_DELAY) != pdTRUE) {
        return true;  // still writing the last one
    }
    superfx_async_wait();  // a Super FX game's battery RAM is the chip's work RAM
    const size_t size = battery_size();
    if (size != 0 && save_file[0] != '\0') {
        memcpy(save_copy, Memory.SRAM, size);
        uint32_t crc        = esp_rom_crc32_le(0, save_copy, size);
        job.battery_trailer = Settings.SPC7110RTC;
        if (job.battery_trailer) {
            make_trailer(save_copy + size);
            crc = esp_rom_crc32_le(crc, save_copy + size, RTC_TRAILER);
        }
        job.battery       = crc != saved_crc;
        job.battery_bytes = size;
        job.battery_crc   = crc;
    }
    if (state_path != NULL && state_copy != NULL) {
        job.state_bytes = snes_state_to_memory(state_copy, state_room);
        job.state       = job.state_bytes != 0;
        job.slot        = slot;
        snprintf(job.state_path, sizeof(job.state_path), "%s", state_path);
    }
    job.choices = pages_settings_take(&job.choices_copy);
    if (!job.battery && !job.state && !job.choices) {
        xSemaphoreGive(save_idle);
        return true;
    }
    const bool with_state = job.state;
    job_state_ok          = false;
    xTaskNotifyGive(save_task_handle);
    if (how != SAVE_AND_WAIT) {
        return true;
    }
    saver_wait();
    return !with_state || job_state_ok;
}

// ---- The machine ------------------------------------------------------------

static uint8_t*     rom;
static size_t       rom_size;
static int          screen_now;  // the screen block snes9x draws into
static TaskHandle_t emu_handle;

// Frame counters for the log
static uint32_t frames_run, frames_drawn;

// The machine is not the one that ran a moment ago (a state was loaded, the
// game was restarted): the sound that waits is not its sound, and its first
// frame is not drawn. That frame mixes its colours in another way than the
// frames after it, in two of nine games tried, as in version 0.2.1
// (hosttest/compat.sh).
static bool fresh_machine;

// A line over the game's picture, for a second and a half
#define TOAST_FRAMES 90
static char toast_text[48];
static int  toast_frames;

static void toast(const char* text) {
    snprintf(toast_text, sizeof(toast_text), "%s", text);
    toast_frames = TOAST_FRAMES;
}

// Reads a state into the machine. 1: done. 0: no such file. -1: the file is
// not a state (the machine is as it was).
static int read_state(const char* path) {
    const long got = safefile_read(path, state_copy, state_room);
    if (got < 0) {
        return 0;
    }
    return snes_state_from_memory(state_copy, (size_t)got) ? 1 : -1;
}

// Load, by the menu or by F3. NULL, or why not: a text that stays.
static const char* load_slot(int slot) {
    static char why[40];
    if (!states_supported()) {
        return "This game has no save states";
    }
    char path[STATE_PATH_LEN];
    slot_path(path, sizeof(path), slot);
    saver_wait();  // the copy's memory is the saver's while it writes
    const int64_t t0  = esp_timer_get_time();
    const int     got = read_state(path);
    if (got == 0) {
        snprintf(why, sizeof(why), "Slot %d is empty", slot);
        return why;
    }
    if (got < 0) {
        return "Not loaded: the file is not a save state";
    }
    // The battery RAM is the state's from here: a game that keeps work in
    // it goes on with what it had. It goes to <name>.sav at the next save.
    fresh_machine = true;
    ESP_LOGI(TAG, "Slot %d loaded in %lld ms", slot, (esp_timer_get_time() - t0) / 1000);
#ifdef SNES_TEST
    testplay_record("loaded slot %d in %lld ms: machine sum %08x", slot,
                    (long long)((esp_timer_get_time() - t0) / 1000), (unsigned)machine_sum());
#endif
    return NULL;
}

// Save, by the menu: returns when the state is on the card
static const char* save_slot(int slot) {
    if (!states_supported()) {
        return "This game has no save states";
    }
    char path[STATE_PATH_LEN];
    slot_path(path, sizeof(path), slot);
    const int64_t t0 = esp_timer_get_time();
    if (!save_things(SAVE_AND_WAIT, path, slot)) {
        slot_written = 0;
        return "Not saved: the card did not take it";
    }
    slot_written = 0;  // the menu says so itself
    ESP_LOGI(TAG, "Slot %d saved in %lld ms", slot, (esp_timer_get_time() - t0) / 1000);
#ifdef SNES_TEST
    testplay_record("saved slot %d in %lld ms: machine sum %08x", slot, (long long)((esp_timer_get_time() - t0) / 1000),
                    (unsigned)machine_sum());
#endif
    return NULL;
}

// A day and a time as a slot's row shows it. False: the clock was not set
// then, so the time means nothing.
static bool when_text(time_t t, char* text, size_t size) {
    static const char* const months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    struct tm                tm;
    if (t < 1735689600 || localtime_r(&t, &tm) == NULL) {  // before 2025
        return false;
    }
    snprintf(text, size, "%d %s %02d:%02d", tm.tm_mday, months[tm.tm_mon % 12], tm.tm_hour, tm.tm_min);
    return true;
}

static bool menu_slot(int slot, char* text, size_t size) {
    char   path[STATE_PATH_LEN];
    time_t when;
    slot_path(path, sizeof(path), slot);
    if (!safefile_when(path, &when)) {
        return false;
    }
    if (!when_text(when, text, size)) {
        snprintf(text, size, "saved");
    }
    return true;
}

// An option changed in the menu, or by a key: do it. The picture's shape is
// read at each frame (show_picture()).
static void menu_changed(void) {
    audio_set_volume(pages_settings()->volume);
    pages_settings_changed();
}

static void core_defaults(void) {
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
        if (!tpk_display_picture_busy(screen_picture(i))) {
            screen_now = i;
            use_screen(i);
            return true;
        }
    }
    return false;
}

// The game's picture that went to the panel last: the menu's pictures take
// its place while the menu shows, and it comes back when the menu closes
static const uint16_t* shown_picture;
static size_t          shown_w, shown_h, shown_stride;

// Offers a picture of the game to the panel, in the shape of Options, Picture
static void show_picture(const uint16_t* picture, size_t w, size_t h, size_t stride) {
    const picshape_t shape = picshape_for(pages_settings()->picture, (int)w, (int)h);
    tpk_display_set_pixel_aspect(shape.aspect);
    tpk_display_set_max_scale(shape.max_scale);
    tpk_display_present_async_sized(picture, w, h, stride);
    shown_picture = picture;
    shown_w       = w;
    shown_h       = h;
    shown_stride  = stride;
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
    if (toast_frames > 0) {
        // Over the finished frame: the core draws every frame anew
        toast_draw(picture, (int)stride, w, h, toast_text);
    }
    show_picture(picture, (size_t)w, (size_t)h, stride);
    frames_drawn++;
}

typedef enum {
    LEAVE_TO_LAUNCHER,
    LEAVE_TO_OTHER,  // start the app again, with the game of game_path
    LEAVE_TO_LIST,   // start the app again, at its list (only the test build asks for it)
} leave_t;

static void leave(leave_t where) {
    ESP_LOGI(TAG, "Leaving to %s: %u frames run",
             where == LEAVE_TO_OTHER ? "another game" : where == LEAVE_TO_LIST ? "the list" : "the launcher",
             (unsigned)frames_run);
    // Writing the profile and the save takes seconds, without frames: the
    // stall watcher must not restart the badge in the middle of it.
    crashlog_pause(true);
    sound_pause();
    superfx_async_wait();
    sdlog_flush();
    if (where == LEAVE_TO_OTHER) {
        // The app starts again and goes straight to the game: the list was
        // on the panel a moment ago. The core is started once in a run of
        // the app: it has no way back from LoadROM().
        settings_t* all = pages_settings();
        snprintf(all->game, sizeof(all->game), "%s", game_path);
        all->start = true;
        pages_settings_changed();
    }
#ifdef SNES_TEST
    // (the menu runs on this task: its stack is the menu's too)
    testplay_record("leaving: machine sum %08x; the emulator's task: least free stack %u bytes", (unsigned)machine_sum(),
                    (unsigned)uxTaskGetStackHighWaterMark(NULL));
#endif
    // The saves first: they matter more than the profile. Each step logs and
    // flushes, to find where builds 4 and 5 stopped (profile.bin created at
    // 0 bytes, no save, no crash report).
    const bool saved = save_things(SAVE_AND_WAIT, states_supported() ? state_file : NULL, 0);
    ESP_LOGI(TAG, "Leaving: %s, stopping the sound", saved ? "saved" : "the state was not written");
    sdlog_flush();
    audio_stop();
    if (!tpk_display_present_wait_ms(500)) {
        ESP_LOGW(TAG, "The last picture did not finish in 500 ms");
    }
    ESP_LOGI(TAG, "Leaving: sound stopped, stopping USB");
    sdlog_flush();
    usb_hid_stop();
#ifndef SNES_RELEASE
    ESP_LOGI(TAG, "Leaving: USB stopped, writing the profile");
    sdlog_flush();
    profiler_stop(PAGES_DATA "/profile.bin");
#endif
    ESP_LOGI(TAG, "Leaving: done");
    sdlog_stop();
    testplay_leaving(where == LEAVE_TO_OTHER  ? "start again, as Other game does"
                     : where == LEAVE_TO_LIST ? "start again, at the list"
                                              : "the launcher");
    if (where != LEAVE_TO_LAUNCHER) {
        // The launcher keeps this app in RTC memory as the one to start, so
        // a restart comes back to it.
        esp_restart();
    }
    bsp_device_restart_to_launcher();
    for (;;) {
        vTaskDelay(portMAX_DELAY);
    }
}

// The game from its beginning. The battery RAM stays as it is: that is what
// the cartridge keeps when the console is switched off and on.
static void restart_game(void) {
    saver_wait();
    superfx_async_wait();
    S9xReset();
    // Where the game was left is its beginning now. It goes from the card
    // here, not when the app leaves: the power may be gone before that.
    if (states_supported()) {
        safefile_remove(state_file);
    }
    fresh_machine = true;
    ESP_LOGI(TAG, "Restart: the game runs from its beginning");
#ifdef SNES_TEST
    testplay_record("restarted: machine sum %08x", (unsigned)machine_sum());
#endif
}

#ifdef SNES_TEST
// What the panel and the sound did since the last call, for the test's record
static void record_span(const char* what) {
    static uint32_t run_before, drawn_before, underruns_before;
    tpk_panel_refresh_stats_t r;
    testplay_refreshes(&r);  // without the seconds in which a picture went to the card
    uint32_t pages, page_us;
    pages_stats(&pages, &page_us, true);
    testplay_record("%s: refreshes %u, late %u, longest gap %u us, shortest %u us, mean %u us; frames run %u, drawn %u; "
                    "sound underruns %u, ring holds %u; menu pictures %u, slowest %u us; machine sum %08x",
                    what, (unsigned)r.refreshes, (unsigned)r.late, (unsigned)r.longest_us, (unsigned)r.shortest_us,
                    (unsigned)(r.refreshes != 0 ? r.sum_us / r.refreshes : 0), (unsigned)(frames_run - run_before),
                    (unsigned)(frames_drawn - drawn_before), (unsigned)(underruns - underruns_before),
                    (unsigned)soundring_level(), (unsigned)pages, (unsigned)page_us, (unsigned)machine_sum());
    run_before       = frames_run;
    drawn_before     = frames_drawn;
    underruns_before = underruns;
}
#endif

static void menu_idle(void) {
    testplay_menu_idle();
}

// The menu, on the emulator's task: no frame runs until it returns
static void run_menu(void) {
    // What must not be lost goes to the card now, behind the menu: the power
    // button, held half a second more, cuts the power
    save_things(SAVE_BEHIND, states_supported() ? state_file : NULL, 0);
    sound_pause();
    input_reset();
#ifdef SNES_TEST
    record_span("in play, until the menu opened");
#endif
    testplay_in_menu(true);
    pages_set_idle(menu_idle);
    gamemenu_host_t host = {
        .game      = game_name,
        .states    = states_supported(),
        .all       = pages_settings(),
        .path      = game_path,
        .path_size = sizeof(game_path),
        .types     = PAGES_TYPES,
        .slot      = menu_slot,
        .save      = save_slot,
        .load      = load_slot,
        .changed   = menu_changed,
    };
    const gamemenu_did_t did = gamemenu_run(&host);
    testplay_in_menu(false);
#ifdef SNES_TEST
    record_span(did == GAMEMENU_LEAVE     ? "in the menu, until Leave"
                : did == GAMEMENU_OTHER   ? "in the menu, until another game was chosen"
                : did == GAMEMENU_RESTART ? "in the menu, until Restart"
                                          : "in the menu, until it closed");
#endif
    if (did == GAMEMENU_LEAVE) {
        leave(LEAVE_TO_LAUNCHER);
    }
    if (did == GAMEMENU_OTHER) {
        leave(LEAVE_TO_OTHER);  // game_path is the other game now
    }
    if (did == GAMEMENU_RESTART) {
        restart_game();
    }
    if (host.toast[0] != '\0') {
        toast(host.toast);
    }
}

// The game goes on, after the menu or a load
static void back_to_play(void) {
    forget_input();
    if (!fresh_machine && shown_picture != NULL) {
        // The picture that the menu's pages stood in for
        show_picture(shown_picture, shown_w, shown_h, shown_stride);
    }
    sound_resume(fresh_machine);
    crashlog_progress();
}

#define RESET_FRAMES 120  // F1 held 2 s: a reset throws away the game in play

static void emu_task(void* arg) {
    (void)arg;
    const double fps            = Settings.PAL ? 50.006979 : 60.098814;  // 21477272 Hz / (1364 x 262)
    double       due            = 0;
    int64_t      busy_us        = 0;
    int64_t      drawn_us       = 0;  // of busy_us, in the frames that were drawn
    uint32_t     since_save     = 0;
    uint32_t     skipped        = 0;
#ifndef SNES_RELEASE
    // For the log's line every 5 s
    int64_t      log_start      = esp_timer_get_time();
    uint32_t     log_run        = 0;
    uint32_t     log_drawn      = 0;
    uint64_t     log_gsu_us     = superfx_async_busy_us();
    uint32_t     last_underruns = 0;
    uint32_t     log_consumed   = consumed;
#endif
    // The longest run of skipped frames before one is drawn anyway, from what
    // a drawn and a skipped frame cost (running averages, in us). A Star Fox
    // level: 42 ms drawn, 5 ms skipped (build 11). Drawing 1 frame in k fits
    // the frame when (drawn + (k - 1) x skipped) / k <= the budget, which is
    // a frame less 3 ms for the sound and the rest.
    double       drawn_avg      = 8000;
    double       skipped_avg    = 4000;
    uint32_t     max_skip       = 3;

    for (;;) {
        const uint32_t events = poll_input();
        bool           paused = false;  // the game stood still in this round
        if (events & EV_MENU) {
            run_menu();
            paused = true;
        } else if ((events & EV_F3) != 0) {
            // Load, without the menu
            sound_pause();
            const char* why = load_slot(pages_settings()->slot);
            if (why == NULL) {
                char text[32];
                snprintf(text, sizeof(text), "Loaded slot %d", pages_settings()->slot);
                toast(text);
            } else {
                toast(why);
            }
            paused = true;
        }
        if ((events & EV_F2) != 0 && !paused) {
            // Save, without the menu: the saver writes it while the game goes on
            if (states_supported()) {
                char path[STATE_PATH_LEN];
                slot_path(path, sizeof(path), pages_settings()->slot);
#ifdef SNES_TEST
                testplay_record("F2: slot %d goes to the saver: machine sum %08x", pages_settings()->slot,
                                (unsigned)machine_sum());
#endif
                save_things(SAVE_BEHIND, path, pages_settings()->slot);
            } else {
                toast("This game has no save states");
            }
        }
        if (slot_written != 0) {
            char text[40];
            if (slot_written > 0) {
                snprintf(text, sizeof(text), "Saved in slot %d", slot_written);
            } else {
                snprintf(text, sizeof(text), "Not saved: the card did not take it");
            }
            slot_written = 0;
            toast(text);
        }
        if ((events & (EV_VOL_UP | EV_VOL_DOWN)) != 0 && !paused) {
            settings_t* all = pages_settings();
            all->volume     = gamemenu_volume_step(all->volume, (events & EV_VOL_UP) != 0 ? 1 : -1);
            menu_changed();
        }
        if ((events & EV_F4) != 0 && !paused) {
            settings_t* all = pages_settings();
            all->picture    = (all->picture + 1) % PICTURE_MODES;
            menu_changed();
            char text[40];
            snprintf(text, sizeof(text), "Picture: %s", settings_picture_name(all->picture));
            toast(text);
#ifdef SNES_TEST
            testplay_record("F4: picture %d (%s)", all->picture, settings_picture_name(all->picture));
#endif
        }
        const testplay_ask_t asked = testplay_frame();
        if (asked != TESTPLAY_NOTHING) {
#ifdef SNES_TEST
            record_span("in play, until the app left");
#endif
            leave(asked == TESTPLAY_OTHER ? LEAVE_TO_OTHER : LEAVE_TO_LIST);
        }
        if (paused) {
            back_to_play();
            since_save = 0;
            busy_us    = 0;
            drawn_us   = 0;
#ifndef SNES_RELEASE
            // The time in the menu is no time of the game
            log_start      = esp_timer_get_time();
            log_run        = frames_run;
            log_drawn      = frames_drawn;
            log_gsu_us     = superfx_async_busy_us();
            last_underruns = underruns;
            log_consumed   = consumed;
#endif
        }
        static uint32_t f1_frames;
        f1_frames = input_reset_key() ? f1_frames + 1 : 0;
        if (f1_frames == RESET_FRAMES) {
            ESP_LOGI(TAG, "Reset (F1 held 2 s)");
            S9xSoftReset();
        }

        // Draw this frame when the ring holds enough sound to cover what a
        // drawn frame costs, on top of RING_LOW. A game that cannot keep up
        // still draws one frame in max_skip + 1. (Build 12 drew whenever the
        // ring was above RING_LOW: in Star Fox each such draw took 38 ms and
        // emptied the ring again.) The first frame of a fresh machine is
        // never drawn (see fresh_machine).
        const uint32_t draw_at  = RING_LOW + (uint32_t)(drawn_avg * out_rate / 1e6);
        const bool     draw     =
            !fresh_machine && (soundring_level() >= draw_at || skipped >= max_skip) && pick_screen();
        fresh_machine           = false;
        skipped                 = draw ? 0 : skipped + 1;
        IPPU.RenderThisFrame    = draw;
        const int64_t t0        = esp_timer_get_time();
        S9xMainLoop();
        frames_run++;
        if (toast_frames > 0) {
            toast_frames--;
        }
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

        // Every 30 s, when it changed: the battery RAM, and a choice that a
        // key made in play
        if (++since_save >= 30 * 60) {
            since_save = 0;
            save_things(SAVE_IF_FREE, NULL, 0);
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
                     (unsigned)soundring_level(), (taken - log_consumed) / secs);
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

const char* snes_tanmatsu_start(const char* rom_path) {
#if CONFIG_PM_ENABLE
    static esp_pm_lock_handle_t pm_lock;
    if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "snes", &pm_lock) == ESP_OK) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif
    heap_caps_register_failed_alloc_callback(alloc_failed);
    // The saves, by the game's name: <name>.sav for the battery RAM, as
    // pico-snesPlus, and <name>.sst for where the game was left, both as in
    // version 0.2.1
    if (strlen(rom_path) >= sizeof(game_path) || !gamemenu_base_name(rom_path, game_name, sizeof(game_name))) {
        return "The name of this file is too long:\n127 letters before the ending is the most.";
    }
    snprintf(game_path, sizeof(game_path), "%s", rom_path);
    snprintf(save_file, sizeof(save_file), PAGES_SAVES "/%s.sav", game_name);
    snprintf(state_file, sizeof(state_file), PAGES_SAVES "/%s.sst", game_name);
    mkdir(PAGES_SAVES, 0777);

    const char* err = load_rom(rom_path);
    if (err != NULL) {
        return err;
    }

    // The order pico-snesPlus uses: the APU first (a 64 KB block while the
    // heap is whole), then memory, sound, the playback rate, the ROM, the
    // display.
    core_defaults();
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
    err = saver_start();
    if (err != NULL) {
        return err;
    }
    // The game goes on where it was left. After the state, the battery save
    // is read again: it is never older than the state (both are written
    // when the menu opens and at leave, the battery also every 30 s), and a
    // crash after an in-game save must not bring back the older battery RAM.
    int resumed = 0;
    if (states_supported()) {
        const int64_t t0 = esp_timer_get_time();
        resumed          = read_state(state_file);
        if (resumed > 0) {
            fresh_machine = true;
            ESP_LOGI(TAG, "State read from %s in %lld ms: the game goes on where it was left", state_file,
                     (esp_timer_get_time() - t0) / 1000);
        } else {
            ESP_LOGI(TAG, "%s %s: the game runs from its beginning", resumed < 0 ? "Not a state:" : "No state yet:",
                     state_file);
        }
#ifdef SNES_TEST
        testplay_record("at the start: %s in %lld ms; machine sum %08x",
                        resumed > 0 ? "the game goes on from its state" : resumed < 0 ? "the state file was REFUSED"
                                                                                    : "no state, from the beginning",
                        (long long)((esp_timer_get_time() - t0) / 1000), (unsigned)machine_sum());
#endif
    }
    load_battery();
    saved_crc = battery_size() ? battery_crc() : 0;

    const char* chip = Settings.SuperFX ? ", Super FX" : Settings.SA1 ? ", SA-1" : Settings.SDD1 ? ", S-DD1"
                     : Settings.SPC7110 ? ", SPC7110" : Settings.C4 ? ", C4" : Settings.OBC1 ? ", OBC1"
                     : Settings.DSP1Master ? ", DSP-1" : "";
    ESP_LOGI(TAG, "%s%s%s, battery RAM %u bytes", Memory.HiROM ? "HiROM" : "LoROM", chip,
             Settings.PAL ? ", PAL" : ", NTSC", (unsigned)battery_size());

    ring_space = xSemaphoreCreateBinary();
    if (ring_space == NULL || audio_start(audio_fill) != ESP_OK) {
        return "The sound could not start.";
    }
    audio_set_volume(pages_settings()->volume);
    measure_codec_rate();
    Settings.SoundPlaybackRate = out_rate;
    Settings.SoundInputRate    = out_rate;
    S9xSetPlaybackRate(out_rate);
#ifdef SNES_TEST
    {
        const settings_t* all = pages_settings();
        testplay_record("the game: %s%s%s, battery RAM %u bytes, a state is %u bytes; codec %u Hz; choices: picture %d (%s), "
                        "volume %d, slot %d",
                        Memory.HiROM ? "HiROM" : "LoROM", chip, Settings.PAL ? ", PAL" : ", NTSC",
                        (unsigned)battery_size(), (unsigned)(states_supported() ? snes_state_bytes() : 0),
                        (unsigned)out_rate, all->picture, settings_picture_name(all->picture), all->volume, all->slot);
        // The core's hot blocks belong in internal RAM: one in PSRAM makes every frame slower
        testplay_record("memory: hot blocks in PSRAM %u; internal RAM free %u bytes, largest block %u; PSRAM free %u bytes",
                        hot_in_psram, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        tpk_panel_refresh_stats_t r;
        testplay_refreshes(&r);  // the count for "in play" begins here
    }
#endif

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
    testplay_start();
    vTaskPrioritySet(NULL, priority);
    return NULL;
}
