// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The small parts of the app on the PC, each as the badge builds it:
//   the settings file (kept over a restart; a card without one; a file of
//   another version; a broken file),
//   the sound ring with its pause for the menu (no step in what the speaker
//   gets, nothing taken while the menu shows, no underrun counted for it),
//   the picture's place on the panel for each choice of Options, Picture
//   (the first one is what version 0.2.1 showed),
//   the line of text over the game.
//     parttest <scratch folder>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "picshape.h"
#include "safefile.h"
#include "settings.h"
#include "soundring.h"
#include "toast.h"

static int         failed, checks;
static const char* test = "";
#define CHECK(what)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(what)) {                                                 \
            printf("FAILED %s, line %d: %s\n", test, __LINE__, #what); \
            failed++;                                                  \
        }                                                              \
    } while (0)

// ---- Settings ------------------------------------------------------------------

static void write_text(const char* path, const char* text) {
    FILE* f = fopen(path, "wb");
    if (f == NULL) {
        printf("cannot write %s\n", path);
        exit(2);
    }
    fputs(text, f);
    fclose(f);
}

static void test_settings(const char* scratch) {
    test = "settings";
    char path[400];
    snprintf(path, sizeof(path), "%s/settings.txt", scratch);
    remove(path);

    // A card without the file: the defaults, which are what 0.2.1 did
    settings_t s;
    memset(&s, 0x55, sizeof(s));
    CHECK(!settings_load(&s, path));
    CHECK(s.picture == PICTURE_FILL && s.volume == 100 && s.slot == 1 && !s.start && s.game[0] == '\0');

    // Every value changed, written, and read by a "restart" (a fresh structure)
    s.picture = PICTURE_TV;
    s.volume  = 35;
    s.slot    = 4;
    s.start   = true;
    snprintf(s.game, sizeof(s.game), "/sd/snes/Space Rescue Squad demo 1.1 - undisbeliever (game).sfc");
    CHECK(settings_save(&s, path));
    settings_t r;
    memset(&r, 0x55, sizeof(r));
    CHECK(settings_load(&r, path));
    CHECK(r.picture == PICTURE_TV && r.volume == 35 && r.slot == 4 && r.start);
    CHECK(strcmp(r.game, s.game) == 0);
    // Nothing is left beside it
    time_t when;
    char   other[420];
    snprintf(other, sizeof(other), "%s.new", path);
    CHECK(!safefile_when(other, &when));
    CHECK(safefile_when(path, &when));
    snprintf(other, sizeof(other), "%s.tmp", path);
    CHECK(!safefile_when(other, &when));

    // Written again and again: the last one counts
    for (int volume = 0; volume <= 100; volume += 5) {
        s.volume = volume;
        s.slot   = 1 + volume / 5 % SLOTS;
        CHECK(settings_save(&s, path) && settings_load(&r, path) && r.volume == volume && r.slot == s.slot);
    }

    // A file of another version: names it does not know are passed over, and
    // what it does not say is the default
    write_text(path, "volume=40\nfilter=3\nregion=1\n");
    CHECK(settings_load(&r, path));
    CHECK(r.volume == 40 && r.picture == PICTURE_FILL && r.slot == 1 && !r.start && r.game[0] == '\0');
    // Values out of range, lines without a "=", a name that is too long, DOS line ends
    char longname[SETTINGS_PATH_LEN + 40];
    memset(longname, 'a', sizeof(longname) - 1);
    longname[sizeof(longname) - 1] = '\0';
    char text[1200];
    snprintf(text, sizeof(text), "picture=9\r\nvolume=-5\r\nslot=0\r\nnonsense\r\n=\r\ngame=%s\r\nstart=1\r\n", longname);
    write_text(path, text);
    CHECK(settings_load(&r, path));
    CHECK(r.picture == PICTURE_FILL && r.volume == 100 && r.slot == 1 && r.start && r.game[0] == '\0');
    write_text(path, "slot=5\nvolume=101\npicture=2\n");
    CHECK(settings_load(&r, path) && r.slot == 1 && r.volume == 100 && r.picture == PICTURE_TV);
    // An empty file, and one of bytes that are no text
    write_text(path, "");
    CHECK(settings_load(&r, path) && r.volume == 100);
    FILE* f = fopen(path, "wb");
    for (int i = 0; i < 300; i++) fputc(i * 37 % 256, f);
    fclose(f);
    settings_load(&r, path);
    CHECK(r.picture >= 0 && r.picture < PICTURE_MODES && r.volume >= 0 && r.volume <= 100 && r.slot >= 1 &&
          r.slot <= SLOTS && strlen(r.game) < sizeof(r.game));

    // A write that was cut off (the power went) leaves the file before it
    s.volume = 60;
    CHECK(settings_save(&s, path));
    snprintf(other, sizeof(other), "%s.new", path);
    write_text(other, "volu");
    CHECK(settings_load(&r, path) && r.volume == 60);

    // The names of the choices
    for (int p = 0; p < PICTURE_MODES; p++) {
        CHECK(settings_picture_name(p) != NULL && strlen(settings_picture_name(p)) > 3);
        for (int q = 0; q < p; q++) CHECK(strcmp(settings_picture_name(p), settings_picture_name(q)) != 0);
    }
}

// ---- The sound ring ------------------------------------------------------------

#define BLOCK 512  // what the audio task takes at once

// A tone that is loud at every moment: a step to silence would show
static int16_t tone(uint32_t n, int channel) {
    return (int16_t)(12000.0 * sin(n * 0.031 + channel) + 9000);
}

static uint32_t written;
static void     write_tone(uint32_t frames) {
    int16_t buffer[256 * 2];
    while (frames > 0) {
        const uint32_t n = frames < 256 ? frames : 256;
        for (uint32_t i = 0; i < n; i++) {
            buffer[2 * i]     = tone(written + i, 0);
            buffer[2 * i + 1] = tone(written + i, 1);
        }
        soundring_write(buffer, n);
        written += n;
        frames  -= n;
    }
}

// The largest step between two frames in a row that the tone itself makes
static int tone_step(void) {
    int most = 0;
    for (uint32_t n = 1; n < 4000; n++) {
        for (int c = 0; c < 2; c++) {
            const int d = abs(tone(n, c) - tone(n - 1, c));
            most        = d > most ? d : most;
        }
    }
    return most;
}

static int16_t out[200 * BLOCK * 2];
static int     out_frames;
static int     underruns;
static void    read_blocks(int blocks) {
    for (int b = 0; b < blocks; b++) {
        if (soundring_read(out + out_frames * 2, BLOCK)) {
            underruns++;
        }
        out_frames += BLOCK;
    }
}

static void test_sound(void) {
    test = "sound ring";
    const int natural = tone_step();
    // The game runs: what goes in comes out, frame for frame
    write_tone(2000);
    read_blocks(2);
    write_tone(1000);
    read_blocks(1);
    CHECK(underruns == 0);
    bool same = true;
    for (int i = 0; i < out_frames; i++) {
        same &= out[2 * i] == tone((uint32_t)i, 0) && out[2 * i + 1] == tone((uint32_t)i, 1);
    }
    CHECK(same);
    CHECK(!soundring_silent());
    CHECK(soundring_level() == written - (uint32_t)out_frames);

    // The menu opens. The emulator stands still: nothing is written. The
    // audio task goes on asking.
    const uint32_t level     = soundring_level();
    const int      pause_at  = out_frames;
    soundring_pause(true);
    read_blocks(30);
    CHECK(underruns == 0);                   // no underrun counted for the menu
    CHECK(soundring_level() == level);       // nothing taken while it shows
    CHECK(soundring_silent());
    // Silent from SOUNDRING_FADE frames on, and all the way
    bool silent = true;
    for (int i = pause_at + SOUNDRING_FADE; i < out_frames; i++) {
        silent &= out[2 * i] == 0 && out[2 * i + 1] == 0;
    }
    CHECK(silent);
    // ... and it got there without a step: no two frames in a row further
    // apart than the fade's own slope (the level over its length, and the
    // rounding) plus nothing of the tone, which stands still in the pause
    int most = 0;
    for (int i = pause_at; i < pause_at + SOUNDRING_FADE + 2; i++) {
        for (int c = 0; c < 2; c++) {
            const int d = abs(out[2 * i + c] - out[2 * (i - 1) + c]);
            most        = d > most ? d : most;
        }
    }
    const int slope = 21000 / SOUNDRING_FADE + 2;
    CHECK(most <= slope);
    CHECK(abs(out[2 * (pause_at - 1)]) > 3000 || abs(out[2 * (pause_at - 1) + 1]) > 3000);  // it was loud

    // The menu closes: the sound that waited comes first, from the frame
    // after the last one that played, and it comes in without a step
    const int resume_at = out_frames;
    soundring_pause(false);
    CHECK(!soundring_silent());
    write_tone(600);
    read_blocks(1);
    write_tone(1200);
    read_blocks(2);
    CHECK(underruns == 0);
    most = 0;
    for (int i = resume_at; i < resume_at + SOUNDRING_FADE + 2; i++) {
        for (int c = 0; c < 2; c++) {
            const int d = abs(out[2 * i + c] - out[2 * (i - 1) + c]);
            most        = d > most ? d : most;
        }
    }
    CHECK(most <= slope + natural);
    // After the fade it is the tone again, and no frame of it was lost: the
    // frame that plays at `resume_at + i` is tone number `pause_at + i`
    same = true;
    for (int i = SOUNDRING_FADE; i < out_frames - resume_at; i++) {
        same &= out[2 * (resume_at + i)] == tone((uint32_t)(pause_at + i), 0) &&
                out[2 * (resume_at + i) + 1] == tone((uint32_t)(pause_at + i), 1);
    }
    CHECK(same);
    // During the fade it is that same tone, softer
    bool softer = true;
    for (int i = 0; i < SOUNDRING_FADE; i++) {
        softer &= abs(out[2 * (resume_at + i)]) <= abs(tone((uint32_t)(pause_at + i), 0));
    }
    CHECK(softer);

    // A load or a restart in the menu: what waited is dropped, and the game
    // that goes on is heard from its own first frame
    soundring_pause(true);
    read_blocks(2);
    CHECK(soundring_silent());
    CHECK(soundring_level() > 0);
    soundring_drop();
    CHECK(soundring_level() == 0);
    read_blocks(1);
    CHECK(underruns == 0 && soundring_level() == 0);
    const uint32_t fresh = written;
    write_tone(1100);
    soundring_pause(false);
    const int after_drop = out_frames;
    read_blocks(2);
    CHECK(underruns == 0);
    CHECK(out[2 * (after_drop + SOUNDRING_FADE + 5)] == tone(fresh + SOUNDRING_FADE + 5, 0));

    // The game is behind (the ring runs dry while it plays): that is an
    // underrun, and the last frame is held, as in 0.2.1
    const int dry_at = out_frames;
    read_blocks(1);
    CHECK(underruns == 1);
    const int had = (int)(written - fresh) - 2 * BLOCK;  // frames that were left
    CHECK(had > 0 && had < BLOCK);
    CHECK(out[2 * (dry_at + had)] == out[2 * (dry_at + had - 1)] && out[2 * (dry_at + BLOCK - 1)] == out[2 * (dry_at + had - 1)]);
    // The ring wraps: many times its size through it, and still frame for frame
    soundring_pause(true);
    read_blocks(1);
    soundring_drop();
    soundring_pause(false);
    underruns  = 0;
    out_frames = 0;
    written    = 0;
    write_tone(BLOCK);
    read_blocks(1);  // the fade in
    same = true;
    for (int round = 0; round < 60; round++) {
        write_tone(BLOCK * 2);
        const int at = out_frames;
        read_blocks(2);
        for (int i = 0; i < 2 * BLOCK; i++) {
            same &= out[2 * (at + i)] == tone((uint32_t)(at + i), 0) && out[2 * (at + i) + 1] == tone((uint32_t)(at + i), 1);
        }
    }
    CHECK(same && underruns == 0 && written > 10 * SOUNDRING_FRAMES);

    // On the badge a load leaves the ring empty when the game goes on: the
    // audio task finds nothing for a block. That block is silence, and the
    // sound that comes after it fades in from nothing: no step.
    soundring_pause(true);
    read_blocks(2);
    CHECK(soundring_silent());
    soundring_drop();
    soundring_pause(false);
    out_frames = 0;
    underruns  = 0;
    read_blocks(1);
    bool quiet = true;
    for (int i = 0; i < 2 * BLOCK; i++) {
        quiet &= out[i] == 0;
    }
    CHECK(quiet && underruns == 1);
    written = 0;
    write_tone(2 * BLOCK);
    read_blocks(2);
    int worst = 0;
    for (int i = BLOCK; i < 3 * BLOCK; i++) {
        for (int c = 0; c < 2; c++) {
            const int d = abs(out[2 * i + c] - out[2 * (i - 1) + c]);
            worst       = d > worst ? d : worst;
        }
    }
    // A frame of the fade adds 1/128 of the level (21000 at most) to the tone's own step
    CHECK(abs(out[2 * BLOCK]) <= 21000 / SOUNDRING_FADE + 1);
    CHECK(worst <= tone_step() + 21000 / SOUNDRING_FADE + 1);
    CHECK(out[2 * (BLOCK + SOUNDRING_FADE + 5)] == tone(SOUNDRING_FADE + 5, 0));
}

// ---- The picture's place -------------------------------------------------------

// Version 0.2.1's layout() (components/snes/port/display.c of tag v0.2.1,
// with the PPA): the picture's size on the 800 x 480 panel
static void shape_0_2_1(int width, int height, int* on_wide, int* on_tall) {
    const float scale_x = 800.0f / width, scale_y = 480.0f / height;
    float       scale   = scale_x < scale_y ? scale_x : scale_y;
    scale               = floorf(scale * 16.0f) / 16.0f;
    scale               = scale < 1.0f ? 1.0f : scale;
    *on_wide            = (int)(width * scale);
    *on_tall            = (int)(height * scale);
}

// The port kit's fit() (tpk_display.c, with the PPA), which cannot be built
// on the PC: copied here, for a pixel's shape and a largest scale
static void shape_kit(int width, int height, picshape_t shape, int* on_wide, int* on_tall) {
    const float fit_wide = 800.0f / width, fit_tall = 480.0f / (height * shape.aspect);
    float       scale = fit_wide < fit_tall ? fit_wide : fit_tall;
    if (shape.max_scale > 0.0f && scale > shape.max_scale) {
        scale = shape.max_scale;
    }
    scale            = floorf(scale * 16.0f + 0.01f) / 16.0f;
    float scale_tall = floorf(scale * shape.aspect * 16.0f + 0.01f) / 16.0f;
    scale            = scale < 1.0f ? 1.0f : scale;
    scale_tall       = scale_tall < 1.0f ? 1.0f : scale_tall;
    *on_wide         = (int)(width * scale);
    *on_tall         = (int)(height * scale_tall);
}

static void test_shape(void) {
    test = "picture";
    // What the app hands to the display: 256 wide (the high resolution mode
    // is halved across first), 224 or 239 lines; or 512 x 448 and 512 x 478
    // for a game that interlaces
    static const struct {
        int w, h;
        int fill_w, fill_h, whole_w, whole_h, tv_w, tv_h;
    } sizes[] = {{256, 224, 544, 476, 512, 448, 624, 476},
                 {256, 239, 512, 478, 512, 478, 576, 463},
                 {512, 448, 544, 476, 512, 448, 608, 448},
                 {512, 478, 512, 478, 512, 478, 576, 478}};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        const int w = sizes[i].w, h = sizes[i].h;
        int       old_w, old_h, now_w, now_h;
        // "Fill the panel" is the picture of 0.2.1, to the pixel
        shape_0_2_1(w, h, &old_w, &old_h);
        shape_kit(w, h, picshape_for(PICTURE_FILL, w, h), &now_w, &now_h);
        CHECK(now_w == old_w && now_h == old_h);
        CHECK(now_w == sizes[i].fill_w && now_h == sizes[i].fill_h);
        // "Whole pixels": every pixel of the game the same whole number of the panel's
        shape_kit(w, h, picshape_for(PICTURE_WHOLE, w, h), &now_w, &now_h);
        CHECK(now_w == sizes[i].whole_w && now_h == sizes[i].whole_h);
        CHECK(now_w % w == 0 && now_h % h == 0 && now_w / w == now_h / h);
        // "Television shape": wider than high by 8 to 7 (1.143), within the
        // panel. The display scales in steps of 1/16 each way, so it comes
        // to 1.147 for 256 x 224 and to between 1.125 and 1.19 for the others.
        shape_kit(w, h, picshape_for(PICTURE_TV, w, h), &now_w, &now_h);
        CHECK(now_w == sizes[i].tv_w && now_h == sizes[i].tv_h);
        CHECK(now_w <= 800 && now_h <= 480);
        const double wide = (double)now_w / w, tall = (double)now_h / h;
        CHECK(fabs(wide / tall - 8.0 / 7.0) < (i == 0 ? 0.005 : 0.05));
    }
    // A choice that is not one of the three (a file of a later version) is the first
    const picshape_t odd = picshape_for(7, 256, 224);
    CHECK(odd.aspect == 1.0f && odd.max_scale == 0.0f);
}

// ---- The line over the game ----------------------------------------------------

static void test_toast(void) {
    test = "toast";
    // The game's picture as the display gets it: 512 pixels a line, 256 x 224
    // of them the picture. Guards around it: the text must stay inside.
    enum { STRIDE = 512, GUARD = 4 };
    static uint16_t memory[STRIDE * (480 + 2 * GUARD)];
    static const struct {
        int w, h;
    } sizes[] = {{256, 224}, {256, 239}, {512, 448}, {512, 478}};
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        const int w = sizes[s].w, h = sizes[s].h;
        for (size_t i = 0; i < sizeof(memory) / sizeof(memory[0]); i++) memory[i] = 0x1234;
        uint16_t* picture = memory + STRIDE * GUARD;
        toast_draw(picture, STRIDE, w, h, "Saved in slot 3");
        int white = 0, black = 0, outside = 0, low = h, high = 0, left = w, right = 0;
        for (int y = -GUARD; y < 480 + GUARD; y++) {
            for (int x = 0; x < STRIDE; x++) {
                const uint16_t p = memory[(y + GUARD) * STRIDE + x];
                if (p == 0x1234) continue;
                if (y < 0 || y >= h || x >= w) outside++;
                white += p == 0xFFFF;
                black += p == 0x0000;
                low    = y < low ? y : low;
                high   = y > high ? y : high;
                left   = x < left ? x : left;
                right  = x > right ? x : right;
            }
        }
        CHECK(outside == 0 && white > 100 && black > white);
        CHECK(high < h - 4 && low > h * 3 / 4 && left > 0 && right < w);  // near the bottom left corner, inside
        // A text that is too long is cut, and stays inside; a letter that is no ASCII is a "?"
        toast_draw(picture, STRIDE, w, h, "A line of text that is much too long for a picture of 256 pixels \xC3\xA9");
        outside = 0;
        for (int y = -GUARD; y < 480 + GUARD; y++) {
            for (int x = 0; x < STRIDE; x++) {
                outside += memory[(y + GUARD) * STRIDE + x] != 0x1234 && (y < 0 || y >= h || x >= w);
            }
        }
        CHECK(outside == 0);
    }
    // A picture too small for a line of text: nothing is drawn
    static uint16_t small[16 * 16];
    memset(small, 0x11, sizeof(small));
    toast_draw(small, 16, 16, 16, "Loaded slot 1");
    bool untouched = true;
    for (size_t i = 0; i < sizeof(small) / sizeof(small[0]); i++) untouched &= small[i] == 0x1111;
    CHECK(untouched);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        return 2;
    }
    mkdir(argv[1], 0777);
    test_settings(argv[1]);
    test_sound();
    test_shape();
    test_toast();
    if (failed != 0) {
        printf("%d check(s) FAILED of %d\n", failed, checks);
        return 1;
    }
    printf("parts: settings, sound ring with pause, picture's place, toast: ok (%d checks)\n", checks);
    return 0;
}
