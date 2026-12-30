# Changes

## 0.3.1 (2026-12-30)

The port kit at version 0.3.1. The saves, the states and the settings are as
in 0.3.0.

**This version did not run on a badge when it was written.** What was
tested, and what was not, is at the end of this section.

- **A short press of a gamepad's button and a click of the mouse are no
  longer lost in the menu and in the list of files.** A press that began
  and ended while the app read a folder or drew a page was gone before, and
  one that was still held then did nothing.
- A gamepad that numbers its twelve buttons in Sony's order, such as a
  Logitech F310 in its D mode, has the right names for its buttons now, in
  the menu and in a game. Every other gamepad is read as before.
- The licence file names the motion sensor's driver bmi270 (Nicolai
  Electronics and Bosch Sensortec, BSD-3-Clause), which the board support
  puts into every app, with its notice.

Tested:

- By hand on a Tanmatsu, by the owner on 2026-12-30, in the Mega Drive app
  with the same port kit, not in this app: two quick taps of the gamepad
  while a folder loads, the menu opened with a button held, back to the
  game, and a click of the mouse. All four were good; about the last:
  "works great".
- On the PC: the kit's own test plays short presses and clicks through its
  real USB code and its real menu, with this app's copies of the board
  support and the USB decoder. All of this app's own tests
  (`hosttest/run.sh`).

Not tested:

- This version on a badge, by hand or by script.
- A gamepad with twelve buttons in Sony's order: on the PC only, by the
  kit's test.
- What 0.3.0 lists as not tested was not tested for this version either.

## 0.3.0 (2026-12-29)

A menu, and Save and Load by hand. The battery saves and the save states of
0.2.1 are read as they are.

**Nobody had played this version by hand when it was released.** What was
tested, and what was not, is at the end of this section.

- The menu is the port kit's `tpk_menu`, the one that all the emulators get:
  by the badge's keys, by a gamepad and by a mouse. The power button opens
  it and closes it; the game stands still and is silent while it shows.
  Its rows: Back to the game, Save, Load, Options, Other game, Leave.
- The power button no longer leaves the app, and Esc no longer goes to the
  list of games: both open the menu. Leave and Other game are rows of it. On
  a gamepad, Home or Select with Start opens the menu; on a mouse, the right
  button.
- Save and Load by hand, in four slots, with the day and the time of each.
  Left and Right on the Save or the Load row choose the slot. F2 saves and
  F3 loads in play, in the slot that the menu shows. Load brings back the
  battery RAM of the moment of the save too.
- A game still goes on where it was left, as in 0.2: that state
  (`saves/<name>.sst`) is not one of the four slots. It is written when the
  menu opens, so the power button held longer (power off) loses nothing.
  Restart, in Options, starts the game from its beginning; the battery save
  stays.
- Games with an expansion chip (Super FX, SA-1, DSP-1, S-DD1, SPC7110, C4,
  OBC1) have no save states, as before: the menu has no Save and Load for
  them.
- Options: Volume, Picture (fill the panel, as before; whole pixels;
  television shape) and the list of the keys. F4 changes the picture in
  play. Volume and Picture are kept on the card (`/snes/settings.txt`), with
  the slot and the game that was chosen last.
- The start is the menu's list of files, at the game that was chosen last,
  with folders: a ROM may be anywhere on the card. In a list a direction
  that is held goes on and speeds up, Left and Right turn a page, and a
  letter jumps to the next name with it.
- Other game starts the app again with the game that was chosen, without the
  list in between.
- The first picture after a load or a restart is not shown, and the sound
  that waited is dropped: a game that was loaded does not begin with a
  picture and a sound of the game before it.
- The display, the menu and USB input come from the port kit
  (`port-kit`, a git submodule) in place of this app's own copies.
- For those who build the app: `make build` checks that the bootloader will
  map all of the app (`tools/check-page-tail.py`); `make build DEVICE=tanmatsu
  RELEASE=1 TEST=1` makes a test build that stands beside the released app
  (`test.snes`, with its files in `/snes-test`) and plays a script by itself;
  `hosttest/run.sh` runs the tests on the PC.

Tested on a Tanmatsu, by a script with nobody there (2026-12-29, the test
build, one free homebrew game, three starts of the app, 89 s): all 33 limits
of `tools/check-record.py` were met.

- No late refresh of the panel in 2598 while the game ran and in 997 in the
  menu; no sound underrun while the menu showed.
- Save in the menu took 466 ms, Load 65 ms. After Load, F3 and a new start the
  machine had the same RAM and video RAM as at the save.
- Volume, Picture and the slot were kept over two new starts.
- The test build has the speaker silent, and it presses the keys itself.

Tested on the PC only:

- Save states: 18 states that version 0.2.1's own code wrote (nine free
  homebrew ROMs, with the sizes of the PC and with the sizes of the badge)
  load in this version, with the same pictures and sound over 600 frames as
  0.2.1 gives after its own load (`hosttest/compat.sh`). Two states that
  0.2.1 wrote on the badge, in the owner's own games, load too. The sizes
  of the seven structures in a state, read from the badge build, are those
  of the 32-bit PC build: 4656 bytes together, 430,656 for a state.
- Every page of the menu by the keys alone, by a gamepad alone and by a
  mouse alone (`hosttest/menutest.c`); the gamepad by made-up USB reports of
  seven pads through the port kit's decoder, with the same buttons as
  0.2.1's tables gave (`hosttest/inputtest.c`).
- The choices over a new start; the sound while the menu shows (nothing
  taken from the buffer, a fade of 4 ms and no step in the samples); the
  picture's place for the three choices, where "fill the panel" is 0.2.1's
  (`hosttest/parttest.c`).

Not tested:

- A game played by hand, a real gamepad or mouse, the sound by ear, and how the
  three choices of Picture look on the panel.
- On the badge: a state or a battery save of 0.2.1.
- A second game in one run of the app: "Other game" starts the app again,
  as Esc did in 0.2.1.
- The Konsool.

## 0.2.1 (2026-12-09)

- The sound no longer drops out every 30 seconds in Super FX games (Star
  Fox, Yoshi's Island): the battery save is written by a save task.
- The display flips on the panel's refresh signal.

## 0.2.0 (2026-12-08)

- The Super FX runs on the second core.
- The frame skip follows what a drawn and a skipped frame cost.
- The gamepad works in the list of games.

## 0.1.0 (2026-12-08)

- The first version: snes9x from pico-snesPlus and Adafruit Retro_Metro on
  the Tanmatsu. Save states (a game goes on where it was left), Esc to the
  list of games, a reset by F1 held.
