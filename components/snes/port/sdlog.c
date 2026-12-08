// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: BSD-2-Clause
//
// Logging only copies the line into a ring buffer; a task of its own writes
// the buffer to the card. Writing from the task that logs is not safe: a task
// that logs from inside the FAT filesystem (the SD card driver reporting a
// retry, a failed allocation) holds the volume's lock, and writing the line
// to the same card then waits for that lock: 10 seconds, until FatFS gives up.

#include "sdlog.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define RING_SIZE  (32 * 1024)
#define CHUNK_SIZE 2048
#define LINE_SIZE  256

static char*          ring        = NULL;
static size_t         ring_head   = 0;  // where the next byte goes
static size_t         ring_tail   = 0;  // the next byte to write out
static unsigned       dropped     = 0;  // lines lost to a full buffer
static bool           want_sync   = false;
static portMUX_TYPE   ring_mux    = portMUX_INITIALIZER_UNLOCKED;
static FILE*          log_file    = NULL;
static TaskHandle_t   writer      = NULL;
static volatile bool  stopping    = false;
static SemaphoreHandle_t stopped  = NULL;
static vprintf_like_t old_vprintf = NULL;
static FILE*          console     = NULL;  // stdout when the log started
// drain() has one buffer, and the writer task and sdlog_flush() both call
// it. Never taken where a line is logged.
static SemaphoreHandle_t file_lock = NULL;

static void queue_text(const char* text, size_t len, bool sync) {
    taskENTER_CRITICAL(&ring_mux);
    size_t used = (ring_head - ring_tail + RING_SIZE) % RING_SIZE;
    if (len >= RING_SIZE - used) {
        dropped++;
    } else {
        for (size_t i = 0; i < len; i++) {
            ring[ring_head] = text[i];
            ring_head       = (ring_head + 1) % RING_SIZE;
        }
        want_sync |= sync;
    }
    taskEXIT_CRITICAL(&ring_mux);
}

static int sdlog_vprintf(const char* format, va_list args) {
    va_list copy;
    va_copy(copy, args);
    // Not vprintf(): the app may point stdout at a file on the card later,
    // and writing to the card from here is what the ring buffer avoids.
    int written = vfprintf(console != NULL ? console : stdout, format, args);

    if (ring != NULL) {
        char line[LINE_SIZE];
        int  len = vsnprintf(line, sizeof(line), format, copy);
        if (len > (int)sizeof(line) - 1) {
            len = sizeof(line) - 1;
        }
        if (len > 0) {
            // Errors and warnings reach the card soon, so the last ones before
            // a crash survive.
            queue_text(line, len, format[0] == 'E' || format[0] == 'W');
            if (writer != NULL && !xPortInIsrContext()) {
                xTaskNotifyGive(writer);
            }
        }
    }
    va_end(copy);
    return written;
}

int sdlog_printf(const char* format, ...) {
    va_list args;
    va_start(args, format);
    int written = sdlog_vprintf(format, args);
    va_end(args);
    return written;
}

// Moves what is in the ring buffer to the file. Returns true when it wrote.
static bool drain(bool* sync) {
    static char chunk[CHUNK_SIZE];
    size_t      len = 0;
    unsigned    lost;

    taskENTER_CRITICAL(&ring_mux);
    while (ring_tail != ring_head && len < CHUNK_SIZE) {
        chunk[len++] = ring[ring_tail];
        ring_tail    = (ring_tail + 1) % RING_SIZE;
    }
    lost    = dropped;
    dropped = 0;
    *sync |= want_sync;
    want_sync = false;
    taskEXIT_CRITICAL(&ring_mux);

    if (lost > 0) {
        fprintf(log_file, "[%u log lines lost: the log buffer was full]\n", lost);
    }
    if (len > 0) {
        fwrite(chunk, 1, len, log_file);
    }
    return len > 0 || lost > 0;
}

static void writer_task(void* arg) {
    (void)arg;
    TickType_t last_sync = xTaskGetTickCount();
    for (;;) {
        // Gather lines for a moment: one write for many lines.
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        vTaskDelay(pdMS_TO_TICKS(200));

        bool sync  = false;
        bool wrote = false;
        xSemaphoreTake(file_lock, portMAX_DELAY);
        while (drain(&sync)) {
            wrote = true;
        }
        if (wrote) {
            fflush(log_file);
        }
        TickType_t now = xTaskGetTickCount();
        if ((sync || stopping) && (wrote || now - last_sync > pdMS_TO_TICKS(2000))) {
            fsync(fileno(log_file));
            last_sync = now;
        }
        if (stopping) {
            fclose(log_file);
            log_file = NULL;
            xSemaphoreGive(file_lock);
            xSemaphoreGive(stopped);
            vTaskDelete(NULL);
        }
        xSemaphoreGive(file_lock);
    }
}

void sdlog_start(const char* path, const char* old_path) {
    if (log_file != NULL) {
        return;
    }
    if (old_path != NULL) {
        remove(old_path);
        rename(path, old_path);
    }
    ring    = heap_caps_malloc(RING_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    stopped   = xSemaphoreCreateBinary();
    file_lock = xSemaphoreCreateMutex();
    if (ring == NULL || stopped == NULL || file_lock == NULL) {
        return;
    }
    log_file = fopen(path, "w");
    if (log_file == NULL) {
        return;
    }
    // The stack in internal RAM: this task writes to the card.
    if (xTaskCreatePinnedToCore(writer_task, "snes-log", 4096, NULL, 3, &writer, 1) != pdPASS) {
        fclose(log_file);
        log_file = NULL;
        return;
    }
    console     = stdout;
    old_vprintf = esp_log_set_vprintf(sdlog_vprintf);
}

void sdlog_stop(void) {
    if (writer == NULL) {
        return;
    }
    if (old_vprintf != NULL) {
        esp_log_set_vprintf(old_vprintf);
        old_vprintf = NULL;
    }
    stopping = true;
    xTaskNotifyGive(writer);
    xSemaphoreTake(stopped, pdMS_TO_TICKS(3000));
    writer = NULL;
}

void sdlog_sync(void) {
    taskENTER_CRITICAL(&ring_mux);
    want_sync = true;
    taskEXIT_CRITICAL(&ring_mux);
    if (writer != NULL) {
        xTaskNotifyGive(writer);
    }
}

void sdlog_flush(void) {
    if (log_file == NULL) {
        return;
    }
    xSemaphoreTake(file_lock, portMAX_DELAY);
    if (log_file != NULL) {  // the writer closes it when it stops
        bool sync = false;
        while (drain(&sync)) {
        }
        fflush(log_file);
        fsync(fileno(log_file));
    }
    xSemaphoreGive(file_lock);
}
