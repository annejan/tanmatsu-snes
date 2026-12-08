// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See crashlog.h. esp_panic_handler is wrapped (-Wl,--wrap=esp_panic_handler,
// as the ESP-IDF documentation describes): record, then hand over.

#ifndef SNES_RELEASE  // see crashlog.h

#include "crashlog.h"

#include <stdint.h>
#include <string.h>

#include "bootloader_common.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include <stdio.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_private/panic_internal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "riscv/rvruntime-frames.h"

#define CRASH_MAGIC       0x52414b43  // "RAKC"
#define CRASH_STACK_WORDS 48

typedef struct {
    uint32_t magic;
    int      core;
    uint32_t mepc, ra, sp, mcause, mtval;
    char     reason[48];
    char     task[16];
    uint32_t stack[CRASH_STACK_WORDS];
} crash_record_t;

static RTC_NOINIT_ATTR crash_record_t record;
static const char                     TAG[] = "crashlog";

// The run after a crash has started and reports it (crashlog_pending()).
#define REPORT_MAGIC (CRASH_MAGIC ^ 0xFFFFFFFFu)

void __real_esp_panic_handler(panic_info_t* info);

static void clear_app_slot(void) {
    // The launcher leaves the slug of the app to boot in RTC memory, and a
    // restart keeps it; clear it as bsp_device_restart_to_launcher() does.
#if CONFIG_BOOTLOADER_RESERVE_RTC_MEM
    memset(bootloader_common_get_rtc_retain_mem()->custom, 0, sizeof(uint64_t));
#endif
}

void __wrap_esp_panic_handler(panic_info_t* info) {
    if (record.magic == CRASH_MAGIC || record.magic == REPORT_MAGIC) {
        // Crashed again before the last crash was reported: give up on the
        // report and restart into the launcher, so that a crash at start-up
        // cannot loop.
        record.magic = 0;
        clear_app_slot();
        __real_esp_panic_handler(info);
        return;
    }
    memset(&record, 0, sizeof(record));
    record.core = info->core;
    if (info->reason != NULL) {
        strlcpy(record.reason, info->reason, sizeof(record.reason));
    }
    const RvExcFrame* frame = (const RvExcFrame*)info->frame;
    if (frame != NULL) {
        record.mepc   = frame->mepc;
        record.ra     = frame->ra;
        record.sp     = frame->sp;
        record.mcause = frame->mcause;
        record.mtval  = frame->mtval;
        const uint32_t* stack = (const uint32_t*)frame->sp;
        for (int i = 0; i < CRASH_STACK_WORDS; i++) {
            if (!esp_ptr_byte_accessible(stack + i)) {
                break;
            }
            record.stack[i] = stack[i];
        }
    }
    TaskHandle_t task = xTaskGetCurrentTaskHandleForCore(info->core);
    if (task != NULL) {
        strlcpy(record.task, pcTaskGetName(task), sizeof(record.task));
    }
    record.magic = CRASH_MAGIC;

    // The restart goes into Descent once more, on purpose: the launcher uses
    // the free RTC memory as heap and would overwrite the record. That run
    // only writes the report (main.c) and goes to the launcher.
    __real_esp_panic_handler(info);
}

bool crashlog_pending(void) {
    if (record.magic != CRASH_MAGIC) {
        record.magic = 0;  // also clears what RTC memory holds after power-on
        return false;
    }
    record.magic = REPORT_MAGIC;
    return true;
}

void crashlog_report(void) {
    if (record.magic != REPORT_MAGIC) {
        return;
    }
    record.magic = 0;

    ESP_LOGW(TAG, "The previous run crashed: '%s' on core %d in task '%.16s'", record.reason, record.core,
             record.task);
    ESP_LOGW(TAG, "MEPC 0x%08lx RA 0x%08lx SP 0x%08lx MCAUSE 0x%08lx MTVAL 0x%08lx", (unsigned long)record.mepc,
             (unsigned long)record.ra, (unsigned long)record.sp, (unsigned long)record.mcause,
             (unsigned long)record.mtval);
    // Words on the stack that point into code are likely return addresses:
    // the closest thing to a backtrace without frame pointers.
    char line[160];
    int  len = 0;
    for (int i = 0; i < CRASH_STACK_WORDS; i++) {
        uint32_t word = record.stack[i];
        if (esp_ptr_executable((void*)word)) {
            len += snprintf(line + len, sizeof(line) - len, " 0x%08lx", (unsigned long)word);
            if (len > (int)sizeof(line) - 12) {
                ESP_LOGW(TAG, "Code addresses on the stack:%s", line);
                len = 0;
            }
        }
    }
    if (len > 0) {
        ESP_LOGW(TAG, "Code addresses on the stack:%s", line);
    }
}

// ---------------------------------------------------------------------------
// Stall detector. When neither frames nor file reads make progress for
// STALL_SECONDS, record where every task is waiting and restart. Nothing is
// logged first: in the stalls seen so far the SD card hangs, and the log with
// it.

#define STALL_MAGIC      0x52415354  // "RAST"
#define STALL_SECONDS    30
#define STALL_TASKS      24
#define STALL_CODE_WORDS 10

typedef struct {
    char     name[16];
    uint8_t  state;  // eTaskState
    uint8_t  core;
    uint32_t mepc, ra;
    uint32_t code[STALL_CODE_WORDS];  // code addresses found on the stack
} stall_task_t;

typedef struct {
    uint32_t     magic;
    uint32_t     progress;
    int          count;
    stall_task_t tasks[STALL_TASKS];
} stall_record_t;

static RTC_NOINIT_ATTR stall_record_t stall;
static volatile uint32_t              progress_count = 0;
static volatile bool                  watch_paused   = false;

void crashlog_progress(void) {
    progress_count++;
}

void crashlog_pause(bool paused) {
    watch_paused = paused;
    progress_count++;
}

static void snapshot_tasks(void) {
    memset(&stall, 0, sizeof(stall));
    stall.progress = progress_count;
    UBaseType_t   total  = uxTaskGetNumberOfTasks();
    TaskStatus_t* status = heap_caps_calloc(total + 4, sizeof(TaskStatus_t), MALLOC_CAP_INTERNAL);
    if (status == NULL) {
        return;
    }
    UBaseType_t n = uxTaskGetSystemState(status, total + 4, NULL);
    for (UBaseType_t i = 0; i < n && stall.count < STALL_TASKS; i++) {
        stall_task_t* t = &stall.tasks[stall.count++];
        strlcpy(t->name, status[i].pcTaskName, sizeof(t->name));
        t->state = (uint8_t)status[i].eCurrentState;
        t->core  = (uint8_t)xTaskGetCoreID(status[i].xHandle);
        if (status[i].eCurrentState == eRunning) {
            continue;  // its saved context is stale
        }
        // The first word of a task's control block points at its saved
        // context, an RvExcFrame.
        const RvExcFrame* frame = *(const RvExcFrame* const*)status[i].xHandle;
        if (!esp_ptr_byte_accessible(frame)) {
            continue;
        }
        t->mepc               = frame->mepc;
        t->ra                 = frame->ra;
        const uint32_t* words = (const uint32_t*)(frame + 1);
        int             found = 0;
        for (int w = 0; w < 256 && found < STALL_CODE_WORDS; w++) {
            if (!esp_ptr_byte_accessible(words + w)) {
                break;
            }
            if (esp_ptr_executable((void*)words[w])) {
                t->code[found++] = words[w];
            }
        }
    }
    free(status);
    stall.magic = STALL_MAGIC;
}

static void watch_task(void* arg) {
    (void)arg;
    uint32_t last  = progress_count;
    int      still = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        uint32_t now = progress_count;
        if (now != last || watch_paused) {
            last  = now;
            still = 0;
            continue;
        }
        if (++still >= STALL_SECONDS) {
            snapshot_tasks();
            esp_restart();
        }
    }
}

void crashlog_watch(void) {
    xTaskCreatePinnedToCore(watch_task, "ra-watch", 3072, NULL, configMAX_PRIORITIES - 2, NULL, 1);
}

void crashlog_report_stall(void) {
    if (stall.magic != STALL_MAGIC) {
        return;
    }
    stall.magic = 0;
    static const char* states[] = {"running", "ready", "blocked", "suspended", "deleted", "invalid"};
    ESP_LOGW(TAG, "The previous run stalled for %d s; where each task was:", STALL_SECONDS);
    for (int i = 0; i < stall.count && i < STALL_TASKS; i++) {
        const stall_task_t* t = &stall.tasks[i];
        char                line[160];
        int                 len = 0;
        for (int w = 0; w < STALL_CODE_WORDS && t->code[w] != 0; w++) {
            len += snprintf(line + len, sizeof(line) - len, " 0x%08lx", (unsigned long)t->code[w]);
        }
        line[len] = '\0';
        ESP_LOGW(TAG, "  %-16.16s %-9s core %d MEPC 0x%08lx RA 0x%08lx stack:%s", t->name,
                 states[t->state < 6 ? t->state : 5], t->core == 0 || t->core == 1 ? t->core : -1,
                 (unsigned long)t->mepc, (unsigned long)t->ra, line);
    }
}

#endif // SNES_RELEASE
