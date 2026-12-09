// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Super FX (GSU) on its own core.
//
// snes9x runs a GSU job to its STOP at once, inside the main CPU's scanline,
// so the chip is infinitely fast in emulated time and its whole cost lands on
// the emulator's core. In a Star Fox level that was 55% of 26-32 ms a frame
// (the badge's profile, build 9): half speed, with sound underruns.
//
// Here a job runs on core 1 instead, in parallel with the main CPU, which
// polls the GSU's status register (GO stays set until the job ends) the way
// it waits for the real chip. The core is unchanged: the linker wraps the
// calls that its other files make into the GSU (-Wl,--wrap, see
// CMakeLists.txt). Calls inside snes_fxemu.c and snes_fxinst.c themselves
// are not wrapped.
//
// - __wrap_S9xSuperFXExec(), called every scanline and when the CPU starts
//   the GSU: hands a job to the worker, and raises the GSU's IRQ on the main
//   core once a job has ended (the core does that right after its job).
// - FxFlushCache(), fx_dirtySCBR(), fx_updateRamBank() and FxReset(), which
//   the CPU's register writes and the reset call, change the GSU's state:
//   they wait for a running job to end first.
// - Games with a per-scanline budget (Winter Gold, Dirt Racer) keep the
//   core's own path.
//
// What this gives up: a register write from the CPU while a job runs is
// overwritten when the job ends. On the real chip a game waits for the GSU
// before it touches it, and the games tested do (Star Fox, Yoshi's Island).
//
// Builds for the badge (FreeRTOS) and for the host test (pthreads).

#include "superfx_async.h"

#include <stdbool.h>
#include <stdint.h>

#include "rm_snes_config.h"
#include "snes9x.h"
#include "cpuexec.h"
#include "fxemu.h"
#include "memmap.h"
#include "ppu.h"

// From fxinst.h, which cannot be included beside memmap.h (its ROM() and
// RAM() macros collide)
#define SFR      0x3030
#define SCMR     0x303a
#define FLG_G    (1 << 5)
#define FLG_IRQ  (1 << 15)

void __real_S9xSuperFXExec(void);
void __real_FxFlushCache(void);
void __real_fx_dirtySCBR(void);
void __real_fx_updateRamBank(uint8_t Byte);
void __real_FxReset(FxInit_s* psFxInfo);

static bool          enabled;     // the worker exists
static volatile bool on_worker = true;  // jobs go to it (F2 in debug builds switches)
static volatile bool busy;      // a job is with the worker
static volatile bool finished;  // a job ended, its IRQ not yet looked at
static volatile uint64_t busy_us; // time spent in jobs, for the log

#ifdef ESP_PLATFORM
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static TaskHandle_t worker;

static void kick(void) {
    xTaskNotifyGive(worker);
}

static void wait_for_job(void) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

static void pause_a_moment(void) {
    esp_rom_delay_us(5);
}

#include "esp_timer.h"
static uint64_t now_us(void) {
    return (uint64_t)esp_timer_get_time();
}
#else
#include <pthread.h>
#include <sched.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  wake = PTHREAD_COND_INITIALIZER;
static bool            pending;

static void kick(void) {
    pthread_mutex_lock(&lock);
    pending = true;
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&lock);
}

static void wait_for_job(void) {
    pthread_mutex_lock(&lock);
    while (!pending) {
        pthread_cond_wait(&wake, &lock);
    }
    pending = false;
    pthread_mutex_unlock(&lock);
}

static void pause_a_moment(void) {
    sched_yield();
}

#include <time.h>
static uint64_t now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}
#endif

static void run_jobs(void) {
    for (;;) {
        wait_for_job();
        const uint64_t t0 = now_us();
        FxEmulate(~0u);
        busy_us += now_us() - t0;
        __atomic_store_n(&finished, true, __ATOMIC_RELEASE);
        __atomic_store_n(&busy, false, __ATOMIC_RELEASE);
    }
}

#ifdef ESP_PLATFORM
static void worker_entry(void* arg) {
    (void)arg;
    run_jobs();
}
#else
static void* worker_entry(void* arg) {
    (void)arg;
    run_jobs();
    return NULL;
}
#endif

bool superfx_async_start(void) {
    if (enabled) {
        return true;
    }
#ifdef ESP_PLATFORM
    // Priority 1 on core 1: below the sound (10), the display (8), USB and
    // the log, which all wait most of the time. The GSU takes what is left.
    // The stack is in internal RAM: the interpreter uses it all the time.
    if (xTaskCreatePinnedToCore(worker_entry, "snes-gsu", 4096, NULL, 1, &worker, 1) != pdPASS) {
        return false;
    }
#else
    pthread_t thread;
    if (pthread_create(&thread, NULL, worker_entry, NULL) != 0) {
        return false;
    }
#endif
    enabled = true;
    return true;
}

uint64_t superfx_async_busy_us(void) {
    return busy_us;
}

void superfx_async_wait(void) {
    while (__atomic_load_n(&busy, __ATOMIC_ACQUIRE)) {
        pause_a_moment();
    }
}

static bool async_for_this_game(void) {
    return enabled && on_worker && !(Settings.WinterGold && !Settings.StarfoxHack);
}

void superfx_async_use(bool use) {
    superfx_async_wait();
    on_worker = use;
}

bool superfx_async_used(void) {
    return enabled && on_worker;
}

void __wrap_S9xSuperFXExec(void) {
    if (!Settings.SuperFX) {
        return;
    }
    if (__atomic_load_n(&busy, __ATOMIC_ACQUIRE)) {
        return;  // the CPU sees GO set, as on the real chip
    }
    if (__atomic_exchange_n(&finished, false, __ATOMIC_ACQ_REL)) {
        const uint32_t status = Memory.FillRAM[SFR] | (Memory.FillRAM[SFR + 1] << 8);
        if ((status & (FLG_G | FLG_IRQ)) == FLG_IRQ) {
            S9xSetIRQ(GSU_IRQ_SOURCE);
        }
    }
    if (!async_for_this_game()) {
        __real_S9xSuperFXExec();
        return;
    }
    if ((Memory.FillRAM[SFR] & FLG_G) && (Memory.FillRAM[SCMR] & 0x18) == 0x18) {
        __atomic_store_n(&busy, true, __ATOMIC_RELEASE);
        kick();
    }
}

void __wrap_FxFlushCache(void) {
    superfx_async_wait();
    __real_FxFlushCache();
}

void __wrap_fx_dirtySCBR(void) {
    superfx_async_wait();
    __real_fx_dirtySCBR();
}

void __wrap_fx_updateRamBank(uint8_t Byte) {
    superfx_async_wait();
    __real_fx_updateRamBank(Byte);
}

void __wrap_FxReset(FxInit_s* psFxInfo) {
    superfx_async_wait();
    __atomic_store_n(&finished, false, __ATOMIC_RELEASE);
    __real_FxReset(psFxInfo);
}
