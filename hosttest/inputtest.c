// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The app's input code (components/snes/port/input.c) on the PC.
//
// The keys: the BSP's own events, as the badge's keyboard sends them.
//
// The pads: made-up USB reports, bytes as a pad sends them, built from the
// report descriptors of seven real pads (hid-host's test_descriptors.h),
// through the port kit's decoder (badge_hid_drivers.c, the code that runs on
// the badge) into input_gamepad(). Each button of each pad, each direction
// of its d-pad and its left stick: the SNES pad must get what version 0.2.1
// gave it. The reference is 0.2.1's own code, copied below from
// snes_port.c of tag v0.2.1: its three tables by the pad's button numbers.
// "-v" prints what each pad's buttons are.
//
// What this does not say: that the names are right for a pad that nobody
// held. The numberings are konsool-HID's, which its author tested on a
// Stadia pad and on a copy of a DualShock 4 (so says snes_port.c of 0.2.1).
// hid-host has two descriptors more that are left out
// here, both made up by Windows' driver for an Xbox 360 pad (which is no
// HID device, and which the badge does not read): they number Back and
// Start 7 and 8, where the standard numbering has the shoulders.
//
// The mouse: a made-up report of a real mouse's descriptor, through the
// kit's parse_mouse_report().
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "badge_hid_drivers.h"
#include "input.h"
#include "test_descriptors.h"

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

// ---- Version 0.2.1, the reference ----------------------------------------------

static const uint32_t standard_buttons[] = {
    [0] = SNES_PAD_B, [1] = SNES_PAD_A, [3] = SNES_PAD_Y,       [4] = SNES_PAD_X,
    [6] = SNES_PAD_L, [7] = SNES_PAD_R, [10] = SNES_PAD_SELECT, [11] = SNES_PAD_START,
};
static const uint32_t playstation_buttons[] = {
    [0] = SNES_PAD_Y, [1] = SNES_PAD_B, [2] = SNES_PAD_A,      [3] = SNES_PAD_X,
    [4] = SNES_PAD_L, [5] = SNES_PAD_R, [8] = SNES_PAD_SELECT, [9] = SNES_PAD_START,
};
static const uint32_t dualshock3_buttons[] = {
    [0] = SNES_PAD_SELECT, [3] = SNES_PAD_START, [10] = SNES_PAD_L, [11] = SNES_PAD_R,
    [12] = SNES_PAD_X,     [13] = SNES_PAD_A,    [14] = SNES_PAD_B, [15] = SNES_PAD_Y,
};

// badge_hid_gamepad_ds4_shaped() of 0.2.1's components/badge_hid
static bool ds4_shaped(const hid_layout_t* layout) {
    if (!layout->hat.present || layout->button_count != 14 || !layout->z.present || !layout->rz.present ||
        !layout->rx.present || !layout->ry.present || layout->brake.present || layout->accelerator.present) {
        return false;
    }
    for (uint16_t i = 0; i < 14; i++) {
        if (layout->button_usage[i] != i + 1) {
            return false;
        }
    }
    return true;
}

// pad_from_usb() of 0.2.1, with usb_hid_poll_pad() before it: the axes as
// (byte - 128) * 256, the d-pad's four directions, the buttons by number
static uint32_t reference(const gamepad_report_t* g, const hid_layout_t* layout, uint16_t vid, uint16_t pid) {
    const int axis_x = ((int)g->lx - 128) * 256, axis_y = ((int)g->ly - 128) * 256;
    uint32_t  bits = 0;
    if (g->dpad_up || axis_y < -16384) bits |= SNES_PAD_UP;
    if (g->dpad_down || axis_y > 16384) bits |= SNES_PAD_DOWN;
    if (g->dpad_left || axis_x < -16384) bits |= SNES_PAD_LEFT;
    if (g->dpad_right || axis_x > 16384) bits |= SNES_PAD_RIGHT;
    const uint32_t* names = standard_buttons;
    size_t          count = sizeof(standard_buttons) / sizeof(standard_buttons[0]);
    if (vid == 0x054C && pid == 0x0268) {
        names = dualshock3_buttons;
        count = sizeof(dualshock3_buttons) / sizeof(dualshock3_buttons[0]);
    } else if (vid == 0x054C || ds4_shaped(layout)) {
        names = playstation_buttons;
        count = sizeof(playstation_buttons) / sizeof(playstation_buttons[0]);
    }
    for (size_t i = 0; i < count; i++) {
        if (g->usage_buttons & (1u << i)) {
            bits |= names[i];
        }
    }
    return bits;
}

// ---- Made-up reports -----------------------------------------------------------

static hid_gamepad_t       pad;
static gamepad_numbering_t numbering;
static uint16_t            pad_vid, pad_pid;

static void put(uint8_t* d, const hid_field_t* f, int32_t v) {
    for (int i = 0; i < f->bit_size; i++) {
        const int b = f->bit_offset + i;
        d[b / 8]    = (uint8_t)((d[b / 8] & ~(1 << (b % 8))) | (((uint32_t)v >> i & 1) << (b % 8)));
    }
}

// The bytes of a report: the left stick at x and y (-1 to 1), the d-pad at
// `hat` (0 up, clockwise to 7; -1: let go), and up to two buttons down by
// the numbers that the descriptor gives them (0: none)
static gamepad_report_t report(float x, float y, int hat, int button_a, int button_b) {
    uint8_t             d[80]  = {0};
    const hid_layout_t* l      = &pad.layout;
    const hid_field_t*  axes[] = {&l->x, &l->y, &l->z, &l->rz, &l->rx, &l->ry};
    const float         at[]   = {x, y, 0, 0, 0, 0};
    uint8_t*            body   = d + (l->report_id != 0);
    d[0]                       = l->report_id;
    for (int i = 0; i < 6; i++) {
        const double span = (double)axes[i]->logical_max - axes[i]->logical_min;
        // (a pad without brake and accelerator may have its triggers in rx and ry: let go)
        const double to = i < 4 ? (at[i] + 1) / 2 : 0;
        if (axes[i]->present) {
            put(body, axes[i], (int32_t)(axes[i]->logical_min + span * to + (to > 0 ? 0.5 : 0)));
        }
    }
    if (l->hat.present) {
        put(body, &l->hat, hat < 0 ? l->hat.logical_max + 1 : l->hat.logical_min + hat);
    }
    for (int i = 0; i < l->button_count && i < HID_LAYOUT_MAX_BUTTONS; i++) {
        if (l->button_usage[i] != 0 && (l->button_usage[i] == button_a || l->button_usage[i] == button_b)) {
            const int b  = l->buttons.bit_offset + i;
            body[b / 8] |= (uint8_t)(1 << (b % 8));
        }
    }
    const gamepad_report_t g = parse_gamepad_report(d, sizeof(d) - 1, &pad, numbering);
    CHECK(g.valid);
    return g;
}

// A report into the app, and what the SNES pad shows then
static uint32_t feed(const gamepad_report_t* g, uint32_t* events) {
    const uint32_t ev = input_gamepad(true, g);
    if (events != NULL) {
        *events = ev;
    }
    return input_pad();
}

static const char* const bit_names[16] = {"",      "",     "",     "",   "R",     "L",      "X", "A",
                                          "Right", "Left", "Down", "Up", "Start", "Select", "Y", "B"};
static void name_bits(uint32_t bits, char* text, size_t size) {
    text[0] = '\0';
    for (int i = 0; i < 16; i++) {
        if (bits & (1u << i)) {
            snprintf(text + strlen(text), size - strlen(text), "%s%s", text[0] != '\0' ? "+" : "", bit_names[i]);
        }
    }
    if (text[0] == '\0') {
        snprintf(text, size, "-");
    }
}

// What this pad's button for a SNES button is numbered, 0 when it has none
static int button_for(uint32_t snes_bit) {
    for (int usage = 1; usage <= 32; usage++) {
        const gamepad_report_t g = report(0, 0, -1, usage, 0);
        if (reference(&g, &pad.layout, pad_vid, pad_pid) == snes_bit) {
            return usage;
        }
    }
    return 0;
}

static void device(const char* name, const uint8_t* desc, size_t size, uint16_t vid, uint16_t pid, bool verbose) {
    static char label[80];
    snprintf(label, sizeof(label), "%s", name);
    test = label;
    memset(&pad, 0, sizeof(pad));
    if (!hid_gamepad_open(&pad, desc, size, vid, pid)) {
        failed++;
        printf("FAILED: %s does not open\n", name);
        return;
    }
    numbering = gamepad_numbering(&pad, vid, pid);
    pad_vid   = vid;
    pad_pid   = pid;
    const int before = failed;
    char      line[400] = "";
    input_gamepad(false, NULL);
    input_reset();

    // Nothing down
    gamepad_report_t g = report(0, 0, -1, 0, 0);
    CHECK(feed(&g, NULL) == 0);
    CHECK(reference(&g, &pad.layout, vid, pid) == 0);

    // Every button that the descriptor numbers, one at a time
    uint32_t reached = 0;
    for (int usage = 1; usage <= 32; usage++) {
        bool has = false;
        for (int i = 0; i < pad.layout.button_count && i < HID_LAYOUT_MAX_BUTTONS; i++) {
            has |= pad.layout.button_usage[i] == usage;
        }
        if (!has) {
            continue;
        }
        g                   = report(0, 0, -1, usage, 0);
        const uint32_t want = reference(&g, &pad.layout, vid, pid);
        uint32_t       events;
        const uint32_t got = feed(&g, &events);
        // The home button is the menu's, and no SNES button: 0.2.1 gave it nothing either
        if (got != want) {
            char a[80], b[80];
            name_bits(got, a, sizeof(a));
            name_bits(want, b, sizeof(b));
            printf("FAILED %s: button %d is %s, and was %s in 0.2.1\n", name, usage, a, b);
            failed++;
        }
        checks++;
        if (want != 0) {
            char a[80];
            name_bits(want, a, sizeof(a));
            snprintf(line + strlen(line), sizeof(line) - strlen(line), " %d=%s", usage, a);
            reached |= want;
        }
        if (events != 0) {
            snprintf(line + strlen(line), sizeof(line) - strlen(line), " %d=menu", usage);
        }
        g = report(0, 0, -1, 0, 0);
        CHECK(feed(&g, NULL) == 0);
    }
    // All eight are there: B A Y X L R Start Select (a DualShock 3 numbers
    // its d-pad as four buttons more)
    CHECK((reached & 0xF0F0) == 0xF0F0);

    // The d-pad, eight ways (a pad without a hat switch has it as buttons)
    static const uint32_t ways[8] = {SNES_PAD_UP,   SNES_PAD_UP | SNES_PAD_RIGHT,  SNES_PAD_RIGHT, SNES_PAD_RIGHT | SNES_PAD_DOWN,
                                     SNES_PAD_DOWN, SNES_PAD_DOWN | SNES_PAD_LEFT, SNES_PAD_LEFT,  SNES_PAD_LEFT | SNES_PAD_UP};
    if (pad.layout.hat.present) {
        for (int hat = 0; hat < 8; hat++) {
            g = report(0, 0, hat, 0, 0);
            CHECK(reference(&g, &pad.layout, vid, pid) == ways[hat]);
            CHECK(feed(&g, NULL) == ways[hat]);
        }
    }
    // The left stick: past half way it is a direction, and not before
    static const struct {
        float    x, y;
        uint32_t bits;
    } sticks[] = {{0, -1, SNES_PAD_UP},
                  {0, 1, SNES_PAD_DOWN},
                  {-1, 0, SNES_PAD_LEFT},
                  {1, 0, SNES_PAD_RIGHT},
                  {1, -1, SNES_PAD_UP | SNES_PAD_RIGHT},
                  {-0.4f, 0.4f, 0},
                  {0.6f, 0, SNES_PAD_RIGHT},
                  {0, -0.6f, SNES_PAD_UP}};
    if (pad.layout.x.present && pad.layout.y.present) {
        for (size_t i = 0; i < sizeof(sticks) / sizeof(sticks[0]); i++) {
            g = report(sticks[i].x, sticks[i].y, -1, 0, 0);
            CHECK(reference(&g, &pad.layout, vid, pid) == sticks[i].bits);
            CHECK(feed(&g, NULL) == sticks[i].bits);
        }
    }

    // Select and Start together are the menu. Select was down first, and the
    // game saw it; from the moment both are down it sees neither, until each
    // was let go.
    const int select = button_for(SNES_PAD_SELECT), start = button_for(SNES_PAD_START), b = button_for(SNES_PAD_B);
    CHECK(select != 0 && start != 0 && b != 0);
    uint32_t events;
    g = report(0, 0, -1, 0, 0);
    feed(&g, NULL);
    g = report(0, 0, -1, select, 0);
    CHECK(feed(&g, &events) == SNES_PAD_SELECT && events == 0);
    g = report(0, 0, -1, select, start);
    CHECK(feed(&g, &events) == 0 && events == EV_PAD_MENU);
    CHECK(feed(&g, &events) == 0 && events == 0);  // held: one event
    g = report(0, 0, -1, start, 0);
    CHECK(feed(&g, &events) == 0 && events == 0);  // Select let go: Start stays unseen
    g = report(0, 0, -1, 0, 0);
    CHECK(feed(&g, &events) == 0 && events == 0);
    g = report(0, 0, -1, start, 0);
    CHECK(feed(&g, &events) == SNES_PAD_START && events == 0);  // a new press is the game's
    g = report(0, 0, -1, 0, 0);
    feed(&g, NULL);

    // A button that is down when the menu closes (it chose "Back to the
    // game") stays unseen until it was let go; another button is seen
    g = report(0, 0, -1, b, 0);
    CHECK(feed(&g, NULL) == SNES_PAD_B);
    input_reset();
    CHECK(input_pad() == 0);
    CHECK(feed(&g, NULL) == 0);
    g = report(-1, 0, -1, b, 0);
    CHECK(feed(&g, NULL) == SNES_PAD_LEFT);
    g = report(0, 0, -1, 0, 0);
    CHECK(feed(&g, NULL) == 0);
    g = report(0, 0, -1, b, 0);
    CHECK(feed(&g, NULL) == SNES_PAD_B);

    // Pulled out with a button down: nothing stays down
    CHECK(input_gamepad(false, NULL) == 0 && input_pad() == 0);
    // In again, with no report yet that says where its buttons are
    CHECK(input_gamepad(true, NULL) == 0 && input_pad() == 0);

    if (verbose) {
        printf("%-28s %04X:%04X numbering %d:%s\n", name, vid, pid, (int)numbering, line);
    }
    if (failed != before) {
        printf("%s: BAD\n", name);
    }
}

// ---- The keys ------------------------------------------------------------------

static uint32_t scan(uint32_t code, bool down) {
    const bsp_input_event_t e = {
        .type = INPUT_EVENT_TYPE_SCANCODE,
        .args_scancode.scancode = code | (down ? 0 : BSP_INPUT_SCANCODE_RELEASE_MODIFIER),
    };
    return input_event(&e);
}

static uint32_t nav(bsp_input_navigation_key_t key, bool down) {
    const bsp_input_event_t e = {
        .type = INPUT_EVENT_TYPE_NAVIGATION, .args_navigation.key = key, .args_navigation.state = down};
    return input_event(&e);
}

static uint32_t power_button(bool down) {
    const bsp_input_event_t e = {.type                = INPUT_EVENT_TYPE_ACTION,
                                 .args_action.type    = BSP_INPUT_ACTION_TYPE_POWER_BUTTON,
                                 .args_action.state   = down};
    return input_event(&e);
}

static void keys(void) {
    test = "keys";
    input_gamepad(false, NULL);
    input_reset();
    // The keys of 0.2.1
    static const struct {
        uint32_t code, bit;
    } table[] = {
        {BSP_INPUT_SCANCODE_ESCAPED_GREY_UP, SNES_PAD_UP},     {BSP_INPUT_SCANCODE_ESCAPED_GREY_DOWN, SNES_PAD_DOWN},
        {BSP_INPUT_SCANCODE_ESCAPED_GREY_LEFT, SNES_PAD_LEFT}, {BSP_INPUT_SCANCODE_ESCAPED_GREY_RIGHT, SNES_PAD_RIGHT},
        {BSP_INPUT_SCANCODE_Z, SNES_PAD_B},                    {BSP_INPUT_SCANCODE_X, SNES_PAD_A},
        {BSP_INPUT_SCANCODE_A, SNES_PAD_Y},                    {BSP_INPUT_SCANCODE_S, SNES_PAD_X},
        {BSP_INPUT_SCANCODE_Q, SNES_PAD_L},                    {BSP_INPUT_SCANCODE_W, SNES_PAD_R},
        {BSP_INPUT_SCANCODE_ENTER, SNES_PAD_START},            {BSP_INPUT_SCANCODE_BACKSPACE, SNES_PAD_SELECT},
        {BSP_INPUT_SCANCODE_TAB, SNES_PAD_SELECT},
    };
    uint32_t all = 0;
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        CHECK(scan(table[i].code, true) == 0);
        CHECK(input_pad() == table[i].bit);
        CHECK(scan(table[i].code, false) == 0);
        CHECK(input_pad() == 0);
        all |= table[i].bit;
    }
    CHECK(all == 0xFFF0);  // every button of the SNES pad has a key
    // Two keys together, and the space bars
    scan(BSP_INPUT_SCANCODE_Z, true);
    scan(BSP_INPUT_SCANCODE_ESCAPED_GREY_RIGHT, true);
    CHECK(input_pad() == (SNES_PAD_B | SNES_PAD_RIGHT));
    scan(BSP_INPUT_SCANCODE_Z, false);
    CHECK(input_pad() == SNES_PAD_RIGHT);
    scan(BSP_INPUT_SCANCODE_ESCAPED_GREY_RIGHT, false);
    CHECK(nav(BSP_INPUT_NAVIGATION_KEY_SPACE_L, true) == 0 && input_pad() == SNES_PAD_B);
    CHECK(nav(BSP_INPUT_NAVIGATION_KEY_SPACE_M, true) == 0 && input_pad() == (SNES_PAD_B | SNES_PAD_A));
    nav(BSP_INPUT_NAVIGATION_KEY_SPACE_L, false);
    nav(BSP_INPUT_NAVIGATION_KEY_SPACE_M, false);
    CHECK(nav(BSP_INPUT_NAVIGATION_KEY_SPACE_R, true) == 0 && input_pad() == SNES_PAD_A);
    nav(BSP_INPUT_NAVIGATION_KEY_SPACE_R, false);
    CHECK(input_pad() == 0);

    // The app's own keys: an event at the press, none at the release, and
    // nothing for the game
    static const struct {
        bsp_input_navigation_key_t key;
        uint32_t                   event;
    } own[] = {{BSP_INPUT_NAVIGATION_KEY_ESC, EV_ESC},
               {BSP_INPUT_NAVIGATION_KEY_F2, EV_F2},
               {BSP_INPUT_NAVIGATION_KEY_F3, EV_F3},
               {BSP_INPUT_NAVIGATION_KEY_F4, EV_F4},
               {BSP_INPUT_NAVIGATION_KEY_VOLUME_UP, EV_VOL_UP},
               {BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN, EV_VOL_DOWN}};
    for (size_t i = 0; i < sizeof(own) / sizeof(own[0]); i++) {
        CHECK(nav(own[i].key, true) == own[i].event);
        CHECK(nav(own[i].key, false) == 0);
        CHECK(input_pad() == 0);
    }
    // The keyboard sends a scancode beside each navigation event: the
    // scancodes of these keys do nothing
    CHECK(scan(BSP_INPUT_SCANCODE_ESC, true) == 0 && scan(BSP_INPUT_SCANCODE_F2, true) == 0 && input_pad() == 0);
    scan(BSP_INPUT_SCANCODE_ESC, false);
    scan(BSP_INPUT_SCANCODE_F2, false);
    CHECK(power_button(true) == EV_POWER && power_button(false) == 0);
    CHECK((EV_MENU & EV_POWER) && (EV_MENU & EV_ESC) && (EV_MENU & EV_PAD_MENU) && (EV_MENU & EV_MOUSE));
    CHECK(!(EV_MENU & (EV_F2 | EV_F3 | EV_F4 | EV_VOL_UP | EV_VOL_DOWN)));

    // F1, the reset button: down as long as it is held
    CHECK(!input_reset_key());
    scan(BSP_INPUT_SCANCODE_F1, true);
    CHECK(input_reset_key() && input_pad() == 0);
    scan(BSP_INPUT_SCANCODE_F1, false);
    CHECK(!input_reset_key());

    // The menu opens with keys down: they are forgotten (the menu takes
    // their releases), F1 too
    scan(BSP_INPUT_SCANCODE_X, true);
    nav(BSP_INPUT_NAVIGATION_KEY_SPACE_L, true);
    scan(BSP_INPUT_SCANCODE_F1, true);
    CHECK(input_pad() == (SNES_PAD_A | SNES_PAD_B));
    input_reset();
    CHECK(input_pad() == 0 && !input_reset_key());
    // ... and a release that comes after all does no harm
    scan(BSP_INPUT_SCANCODE_X, false);
    nav(BSP_INPUT_NAVIGATION_KEY_SPACE_L, false);
    CHECK(input_pad() == 0);

    // Keys and a pad together
    test = "keys and pad";
    memset(&pad, 0, sizeof(pad));
    CHECK(hid_gamepad_open(&pad, gamepad1_desc, sizeof(gamepad1_desc), 0x18D1, 0x9400));
    numbering = gamepad_numbering(&pad, 0x18D1, 0x9400);
    pad_vid   = 0x18D1;
    pad_pid   = 0x9400;
    gamepad_report_t g = report(0, 0, 0, 0, 0);  // d-pad up
    scan(BSP_INPUT_SCANCODE_Z, true);
    CHECK(feed(&g, NULL) == (SNES_PAD_UP | SNES_PAD_B));
    scan(BSP_INPUT_SCANCODE_Z, false);
    CHECK(input_pad() == SNES_PAD_UP);
    input_gamepad(false, NULL);
    CHECK(input_pad() == 0);
}

// ---- The mouse -----------------------------------------------------------------

static void mouse(void) {
    test = "mouse";
    hid_layout_t layout;
    CHECK(hid_layout_parse(mouse1_desc, sizeof(mouse1_desc), &layout));
    uint8_t before = 0;
    int     opened = 0;
    // No button, the left one, the right one, both, the middle one
    for (int buttons = 0; buttons < 8; buttons++) {
        for (int down = 1; down >= 0; down--) {
            uint8_t  d[32] = {0};
            uint8_t* body  = d + (layout.report_id != 0);
            d[0]           = layout.report_id;
            for (int i = 0; i < layout.button_count && i < 3; i++) {
                if (down && (buttons >> i & 1)) {
                    const int b  = layout.buttons.bit_offset + i;
                    body[b / 8] |= (uint8_t)(1 << (b % 8));
                }
            }
            const mouse_report_t m = parse_mouse_report(d, sizeof(d) - 1, &layout);
            CHECK(m.valid);
            // As badge_hid_host.c keeps the presses between two reads
            const uint8_t pressed = m.buttons.val & (uint8_t)~before;
            before                = m.buttons.val;
            const uint32_t events = input_mouse(pressed);
            CHECK(events == (down && (buttons & 2) ? EV_MOUSE : 0u));
            opened += events != 0;
            CHECK(input_pad() == 0);  // the mouse is no SNES pad
        }
    }
    CHECK(opened == 4);
}

int main(int argc, char** argv) {
    const bool verbose = argc > 1 && strcmp(argv[1], "-v") == 0;
    keys();
    device("Stadia Controller", gamepad1_desc, sizeof(gamepad1_desc), 0x18D1, 0x9400, verbose);
    device("copy of a DualShock 4", gamepad2_desc, sizeof(gamepad2_desc), 0, 0, verbose);
    device("DualShock 3", gamepad3_desc, sizeof(gamepad3_desc), 0x054C, 0x0268, verbose);
    device("Xbox Wireless Controller", gamepad5_desc, sizeof(gamepad5_desc), 0x045E, 0x0B12, verbose);
    device("Switch Pro Controller", gamepad6_desc, sizeof(gamepad6_desc), 0x057E, 0x2009, verbose);
    device("Luna Controller", gamepad8_desc, sizeof(gamepad8_desc), 0x1949, 0x0419, verbose);
    device("DualSense", gamepad9_desc, sizeof(gamepad9_desc), 0x054C, 0x0CE6, verbose);
    mouse();
    if (failed != 0) {
        printf("%d check(s) FAILED of %d\n", failed, checks);
        return 1;
    }
    printf("input: the keys, 7 pads by made-up USB reports, the mouse: ok (%d checks)\n", checks);
    return 0;
}
