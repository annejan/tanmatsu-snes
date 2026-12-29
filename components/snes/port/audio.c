// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: BSD-2-Clause
//
// The codec runs 16 bit stereo at AUDIO_SAMPLE_RATE, the SNES DSP's own
// 32000 Hz, so the emulator's mix needs no conversion. A task on core 1
// pulls a block from the emulator's ring (snes_port.c) and blocks on the I2S
// write, which paces it to the codec. The game runs on core 0.

#include "audio.h"

#include <stdbool.h>
#include <string.h>

#include "bsp/audio.h"
#include "driver/i2s_common.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static char const TAG[] = "audio";

// 512 frames is 11.6 ms: short enough to keep latency low, long enough that
// the mixer's per-call overhead does not matter.
#define AUDIO_BLOCK_FRAMES 512

static i2s_chan_handle_t i2s_handle = NULL;
static TaskHandle_t      audio_task = NULL;
static audio_fill_cb_t   fill_cb    = NULL;
static volatile bool     running    = false;
// The BSP scales this so that 100 stays below the level where the speaker clips.
static int               volume     = 100;

// In internal RAM, so the output path never competes with the renderer for PSRAM.
static int16_t block[AUDIO_BLOCK_FRAMES * 2];

static void audio_task_entry(void* arg) {
    (void)arg;
    while (running) {
        fill_cb(block, AUDIO_BLOCK_FRAMES);

        const uint8_t* data      = (const uint8_t*)block;
        size_t         remaining = sizeof(block);
        while (remaining > 0 && running) {
            size_t    written = 0;
            esp_err_t res     = i2s_channel_write(i2s_handle, data, remaining, &written, pdMS_TO_TICKS(100));
            if (res == ESP_ERR_INVALID_STATE) {
                // Something disabled the channel under us; bring it back.
                if (i2s_channel_enable(i2s_handle) == ESP_OK) {
                    bsp_audio_set_amplifier(true);
                }
                vTaskDelay(1);  // at least one tick; pdMS_TO_TICKS(2) is 0 at 100 Hz
            } else if (res != ESP_OK && written == 0) {
                vTaskDelay(1);
                break;
            }
            data      += written;
            remaining -= written;
        }
    }
    audio_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t audio_start(audio_fill_cb_t fill) {
    if (fill == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t res = bsp_audio_get_i2s_handle(&i2s_handle);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "No I2S handle: %s", esp_err_to_name(res));
        return res;
    }

    // The BSP brings the codec up at 44100 Hz already. Say so anyway in case
    // that default moves; the clock can only change while the channel is off.
    if (i2s_channel_disable(i2s_handle) == ESP_OK) {
        res = bsp_audio_set_rate(AUDIO_SAMPLE_RATE);
        if (res != ESP_OK) {
            ESP_LOGW(TAG, "Failed to set the sample rate: %s", esp_err_to_name(res));
        }
        res = i2s_channel_enable(i2s_handle);
        if (res != ESP_OK) {
            ESP_LOGE(TAG, "Failed to re-enable the I2S channel: %s", esp_err_to_name(res));
            return res;
        }
    }

    audio_set_volume(volume);
    bsp_audio_set_amplifier(true);

    fill_cb = fill;
    running = true;
    // The stack is in internal RAM. The game's mixer needs little of it; the
    // OPL3 synthesizer (music_tanmatsu.cpp, libADLMIDI) needs more.
    if (xTaskCreatePinnedToCore(audio_task_entry, "snes-audio", 12288, NULL, 10, &audio_task, 1) != pdPASS) {
        ESP_LOGE(TAG, "Could not start the audio task");
        running = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void audio_stop(void) {
    running = false;
    for (int i = 0; i < 50 && audio_task != NULL; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    bsp_audio_set_amplifier(false);
}

void audio_set_volume(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    volume = percent;
#ifdef SNES_TEST
    percent = 0;  // the test runs by itself, also at night: the setting is kept, the speaker stays silent
#endif
    esp_err_t res = bsp_audio_set_volume((float)percent);
    if (res != ESP_OK) {
        ESP_LOGW(TAG, "Failed to set the volume: %s", esp_err_to_name(res));
    }
}

int audio_get_volume(void) {
    return volume;
}
