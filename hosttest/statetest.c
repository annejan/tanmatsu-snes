// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Save states on the PC, with the app's own state code
// (components/snes/port/snes_state.c and safefile.c) and the unchanged core.
// Built twice by compat.sh: with the state code of a released version
// (-DOLD: its loader reads a file, and it saves with the core's
// S9xSaveState(), as that version's snes_port.c did) and with this tree's.
//
//   statetest run   <rom> <frames> [picture.ppm]
//   statetest save  <rom> <at> <state file> <more>
//       runs <at> frames, writes the state as version 0.2.1 did, runs <more>
//   statetest load  <rom> <state file> <at> <more> [picture.ppm]
//       loads it into a fresh machine and runs <more> frames from frame <at>
//   statetest write <rom> <at> <state file>         (this tree only)
//       runs <at> frames and writes the state with this tree's code
//   statetest check <rom> <at> <folder>             (this tree only)
//       the checks of one process, see check()
//
// run, save and load end with one line, "pictures <sum> sound <sum> later
// <sum>", over the frames after the state: two runs with the same sum showed
// the same pictures, frame by frame. "later" is the pictures without the
// first frame: the core draws the first frame after a load with the colour
// mixing of a machine that was just reset (seen in two of nine free ROMs),
// so the app does not draw that frame.
// STATETEST_TRACE=1 prints each frame's sums; COREHOST_SOUND=<file> writes
// the sound.
//
// The pad is pressed by the frame's number, so a run that goes on from a
// state gets the presses that the run before it would have had.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "corehost.h"
#include "snes_state.h"

#include "rm_snes_config.h"
#include "snes9x.h"
#include "apu.h"
#include "cpuexec.h"
#include "memmap.h"
#include "ppu.h"
#include "snapshot.h"
#include "soundux.h"

#ifndef OLD
#include "safefile.h"
#endif

#define PAD_A      (1u << 7)
#define PAD_RIGHT  (1u << 8)
#define PAD_START  (1u << 12)
#define PAD_B      (1u << 15)

// Start now and then, to get past a title; then to the right with a jump or
// a shot now and then, so that the picture moves.
static uint32_t pad_at(int frame) {
    uint32_t pad = 0;
    if (frame % 240 >= 200 && frame % 240 < 206) pad |= PAD_START;
    if (frame % 240 < 180 && frame > 300) pad |= PAD_RIGHT;
    if (frame % 50 < 4) pad |= PAD_B;
    if (frame % 70 >= 30 && frame % 70 < 34) pad |= PAD_A;
    return pad;
}

static uint32_t pictures, sounds, later;

static void frames_from(int at, int count) {
    for (int i = 0; i < count; i++) {
        uint32_t       sound;
        const uint32_t picture = corehost_frame(pad_at(at + i), &sound);
        if (getenv("STATETEST_TRACE") != NULL) {
            fprintf(stderr, "frame %d picture %08x sound %08x\n", at + i, (unsigned)picture, (unsigned)sound);
        }
        pictures               = pictures * 31 + picture;
        sounds                 = sounds * 31 + sound;
        if (i > 0) later = later * 31 + picture;
    }
}

static int result(void) {
    printf("pictures %08x sound %08x later %08x\n", (unsigned)pictures, (unsigned)sounds, (unsigned)later);
    return 0;
}

static void start(const char* rom) {
    const char* err = corehost_start(rom);
    if (err != NULL) {
        printf("%s: %s\n", rom, err);
        exit(2);
    }
}

#ifndef OLD
// A state file into the machine, as the app does it
static bool load_file(const char* path) {
    const size_t room = snes_state_bytes() + 128;
    uint8_t*     data = aligned_alloc(128, (room + 127) & ~(size_t)127);
    const long   got  = safefile_read(path, data, room);
    const bool   ok   = got > 0 && snes_state_from_memory(data, (size_t)got);
    free(data);
    return ok;
}

static int failed, checks;
#define CHECK(cond, ...)                          \
    do {                                          \
        checks++;                                 \
        if (!(cond)) {                            \
            failed++;                             \
            printf("FAIL (line %d): ", __LINE__); \
            printf(__VA_ARGS__);                  \
            printf("\n");                         \
        }                                         \
    } while (0)

static uint8_t* file_bytes(const char* path, size_t* size) {
    FILE* f = fopen(path, "rb");
    if (f == NULL) {
        *size = 0;
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* data = malloc(*size + 1);
    if (fread(data, 1, *size, f) != *size) {
        *size = 0;
    }
    fclose(f);
    return data;
}

// The checks of one process:
//   - this tree's state has the bytes of the file that the core's
//     S9xSaveState() writes at the same moment;
//   - a file that is cut short, too long, with a wrong head or empty is
//     refused, and the machine is then byte for byte as it was;
//   - a state that is loaded later brings the machine back: the frames
//     after it are the frames that followed the save, also the battery
//     RAM, which was changed in between;
//   - a state goes through safefile to the card and back unchanged;
//   - Restart (S9xReset(), as Options has it) shows the frames of a fresh
//     start, and keeps the battery RAM.
static int check(const char* rom, int at, const char* folder) {
    char path[512], other[512];
    start(rom);
    // The frames of a fresh start, for Restart
    enum { FRESH = 300, AFTER = 400 };
    static uint32_t fresh[FRESH], after[AFTER];
    for (int i = 0; i < at; i++) {
        const uint32_t p = corehost_frame(pad_at(i), NULL);
        if (i < FRESH) fresh[i] = p;
    }

    const size_t bytes = snes_state_bytes();
    uint8_t*     mine  = malloc(bytes);
    uint8_t*     again = malloc(bytes);
    CHECK(snes_state_to_memory(mine, bytes - 1) == 0, "a state went into too little room");
    CHECK(snes_state_to_memory(mine, bytes) == bytes, "a state is not %zu bytes", bytes);
    snprintf(path, sizeof(path), "%s/core.sst", folder);
    CHECK(S9xSaveState(path), "the core's S9xSaveState() failed");
    size_t   core_size;
    uint8_t* core = file_bytes(path, &core_size);
    CHECK(core_size == bytes && core != NULL && memcmp(core, mine, bytes) == 0,
          "this tree's state (%zu bytes) is not the core's file (%zu bytes)", bytes, core_size);
    CHECK(snes_state_is_one(mine, bytes), "its own state is not one");

    // Through the card and back
    snprintf(other, sizeof(other), "%s/slot.sst", folder);
    CHECK(safefile_write(other, mine, bytes), "safefile_write failed");
    uint8_t*   back = aligned_alloc(128, (bytes + 128 + 127) & ~(size_t)127);
    const long got  = safefile_read(other, back, bytes + 128);
    CHECK(got == (long)bytes && memcmp(back, mine, bytes) == 0, "the state came back from the card as %ld bytes", got);

    // What is no state is refused, and nothing changes
    const struct {
        const char* what;
        long        size;   // of the file
        int         spoil;  // a byte of the head to change, -1: none
    } bad[] = {
        {"one byte short", (long)bytes - 1, -1}, {"half a file", (long)bytes / 2, -1}, {"only the head", 16, -1},
        {"empty", 0, -1},                        {"one byte long", (long)bytes + 1, -1},
        {"a wrong head", (long)bytes, 15},       {"a wrong first byte", (long)bytes, 0},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        const size_t size = (size_t)bad[i].size;
        uint8_t*     file = calloc(1, size + 1);
        memcpy(file, mine, size < bytes ? size : bytes);
        if (bad[i].spoil >= 0) file[bad[i].spoil] ^= 0x20;
        snprintf(other, sizeof(other), "%s/bad.sst", folder);
        FILE* f = fopen(other, "wb");
        fwrite(file, 1, size, f);
        fclose(f);
        CHECK(!load_file(other), "%s: loaded", bad[i].what);
        CHECK(snes_state_to_memory(again, bytes) == bytes && memcmp(again, mine, bytes) == 0,
              "%s: refused, but the machine changed", bad[i].what);
        free(file);
    }
    snprintf(other, sizeof(other), "%s/none.sst", folder);
    CHECK(!load_file(other), "a file that is not there loaded");

    // The frames after the save
    for (int i = 0; i < AFTER; i++) {
        after[i] = corehost_frame(pad_at(at + i), NULL);
    }
    // ... and then the battery RAM changes, as a game's own save would
    const size_t battery = corehost_battery_size();
    uint8_t*     kept    = malloc(battery + 1);
    memcpy(kept, Memory.SRAM, battery);
    for (size_t i = 0; i < battery; i++) {
        Memory.SRAM[i] ^= 0x5A;
    }
    CHECK(snes_state_from_memory(mine, bytes), "its own state does not load");
    CHECK(battery == 0 || memcmp(Memory.SRAM, kept, battery) == 0, "a load did not bring the battery RAM back");
    // The first frame after a load may be drawn differently: in two of the
    // nine ROMs tried, and the same in 0.2.1 (compat.sh says so for each).
    // The cause was not looked for. The app does not show that frame. Every
    // frame after it must be the frame that followed the save.
    int  same  = 0;
    bool first = false;
    for (int i = 0; i < AFTER; i++) {
        const bool equal = corehost_frame(pad_at(at + i), NULL) == after[i];
        if (i == 0) {
            first = equal;
        } else {
            same += equal;
        }
    }
    CHECK(same == AFTER - 1, "after a load, %d of %d frames (the first left out) are the frames that followed the save",
          same, AFTER - 1);
    printf("the first frame after a load: %s\n", first ? "as it followed the save" : "drawn differently (not shown by the app)");

    // Restart: the machine from its beginning, with the battery RAM as it is
    memcpy(kept, Memory.SRAM, battery);
    corehost_restart();
    CHECK(memcmp(kept, Memory.SRAM, battery) == 0, "Restart changed the battery RAM");
    same = 0;
    for (int i = 0; i < FRESH && i < at; i++) {
        same += corehost_frame(pad_at(i), NULL) == fresh[i];
    }
    CHECK(same == (at < FRESH ? at : FRESH), "after Restart, %d of %d frames are those of a fresh start", same,
          at < FRESH ? at : FRESH);

    printf("%s: %d checks, %d failed (a state is %zu bytes, battery RAM %zu)\n", failed ? "FAILED" : "ok", checks,
           failed, bytes, battery);
    return failed ? 1 : 0;
}
#endif

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc >= 4 && strcmp(argv[1], "run") == 0) {
        start(argv[2]);
        frames_from(0, atoi(argv[3]));
        if (argc > 4) corehost_ppm(argv[4]);
        return result();
    }
    if (argc >= 6 && strcmp(argv[1], "save") == 0) {
        start(argv[2]);
        const int at = atoi(argv[3]);
        for (int i = 0; i < at; i++) {
            corehost_frame(pad_at(i), NULL);
        }
        if (!S9xSaveState(argv[4])) {
            printf("the state was not written\n");
            return 2;
        }
        corehost_even_sound();  // as the program that loads the file begins
        frames_from(at, atoi(argv[5]));
        return result();
    }
    if (argc >= 6 && strcmp(argv[1], "load") == 0) {
        start(argv[2]);
#ifdef OLD
        const bool ok = snes_state_load(argv[3]);
#else
        const bool ok = load_file(argv[3]);
#endif
        if (!ok) {
            printf("the state does not load\n");
            return 2;
        }
        frames_from(atoi(argv[4]), atoi(argv[5]));
        if (argc > 6) corehost_ppm(argv[6]);
        return result();
    }
#ifndef OLD
    if (argc >= 5 && strcmp(argv[1], "write") == 0) {
        start(argv[2]);
        const int at = atoi(argv[3]);
        for (int i = 0; i < at; i++) {
            corehost_frame(pad_at(i), NULL);
        }
        const size_t bytes = snes_state_bytes();
        uint8_t*     data  = malloc(bytes);
        if (snes_state_to_memory(data, bytes) != bytes || !safefile_write(argv[4], data, bytes)) {
            printf("the state was not written\n");
            return 2;
        }
        printf("written\n");
        return 0;
    }
    if (argc >= 5 && strcmp(argv[1], "check") == 0) {
        return check(argv[2], atoi(argv[3]), argv[4]);
    }
#endif
    fprintf(stderr, "usage: see the head of statetest.c\n");
    return 2;
}
