# SNES for Tanmatsu

A Super Nintendo emulator for the [Tanmatsu](https://tanmatsu.cloud) and the
Konsool, the ESP32-P4 badges of badge.team.

The emulator is the snes9x in
[Adafruit Retro_Metro](https://github.com/adafruit/Adafruit_Retro_Metro)
(`src/machines/snes/core`). That is the C-only snes9x of
[pico-snesPlus](https://github.com/fhoedemakers/pico-snesPlus), with
Retro_Metro's speed fixes for the ESP32-P4. It is an unchanged git submodule
in `components/snes/retro_metro`. This repository adds the badge's platform
layer (`components/snes/port/`) and the start of the app (`main/`). The
menu, the display and USB input are the
[port kit](https://github.com/annejan/tanmatsu-port-kit)'s, a git submodule
in `port-kit`.

The core emulates the Super FX, SA-1, DSP-1, S-DD1, SPC7110, C4 and OBC1
chips.

Status: plays on the Tanmatsu. Tested with Donkey Kong Country, Super Mario
Kart (Mode 7, DSP-1), Super Mario World, Zelda: A Link to the Past, Star Fox and
Yoshi's Island (Super FX) and Kirby Super Star (SA-1), with the keyboard and a
Stadia controller. The games run at full speed (60 frames a second) with sound.
Heavy scenes show fewer frames: Mario Kart races about 36 a second, Kirby Super
Star 24 to 60, Star Fox levels 12 to 15 (the real Star Fox draws its 3D at 15
to 20). Battery saves work. Save states work too, except in games with an
expansion chip (see below). The Konsool is not tested. All of that is what
version 0.2.1 did on the badge.

Version 0.3.0 adds a menu, and Save and Load by hand. Its test build ran by
itself on a Tanmatsu on 2026-12-29 and met all of its 33 limits; the other
tests ran on the PC (`CHANGELOG.md` says which). **When this was written
nobody had played 0.3.0 by hand.**

Version 0.3.1 has the port kit at 0.3.1: a short press of a gamepad's button
and a click of the mouse are no longer lost in the menu. It was tested on
the PC only; the owner tried the same kit by hand in the Mega Drive app.

Release: [v0.3.0](https://github.com/annejan/tanmatsu-snes/releases/tag/v0.3.0).
In the Tanmatsu app repository since pull request
[#256](https://github.com/Nicolai-Electronics/app-repository/pull/256) (0.2.0).

## What you need

Bring your own ROMs: the app has none. Put your `.sfc`, `.smc`, `.swc` or
`.fig` files in the folder `/snes` on the SD card. The app starts with a
list of that folder, at the game that you chose last; a ROM in another
folder of the card can be chosen too.

## The menu

The power button opens the menu, and closes it. So do Esc, the Home button
of a gamepad (or Select with Start) and the right button of a mouse. The
game stands still while the menu shows. Every row works with the badge's
keys, with a gamepad and with a mouse.

| Row | What it does |
|---|---|
| Back to the game | Closes the menu |
| Save | Saves the game in the slot of the row (1 to 4; Left and Right change it) |
| Load | Loads that slot. It does not ask first |
| Options | Volume, Picture, Keys, Restart |
| Other game | The list of files. The game that runs is saved first |
| Leave | Saves, and back to the launcher |

Picture has three sizes: fill the panel, whole pixels (every pixel of the
game twice as wide and as high: sharp, with a border), and television shape
(the 4:3 picture of a television). Restart starts the game from its
beginning; it asks first. Volume and Picture are kept on the card, in
`/snes/settings.txt`.

## Saves

- **Where you left.** A game goes on where you left it: the whole machine
  goes to `/snes/saves/<name>.sst` when the menu opens and when you leave,
  and the next start of that game reads it back. Restart, in Options, is the
  way to the game's beginning.
- **Four slots**, by Save and Load in the menu, or by F2 and F3 in play, in
  `/snes/saves/<name>.slot1.sst` to `.slot4.sst`. A row shows the day and
  the time of its slot. Load also brings back the battery RAM of that
  moment: a save that the game made after it is gone from the game.
- **The game's own battery saves** go to `/snes/saves/<name>.sav` for every
  game, in pico-snesPlus's `.sav` format: when the menu opens, when you
  leave, and every 30 seconds when it changed.

Games with an expansion chip (Super FX, SA-1, DSP-1, S-DD1, SPC7110, C4,
OBC1) have no save states: a state does not hold the chip. They start from
their beginning, with their battery save, and their menu has no Save and
Load.

The files of version 0.2.1 are read as they are.

## Keys

| Badge | SNES |
|---|---|
| Arrows | D-pad |
| X, right space bar | A |
| Z, left space bar | B |
| S | X |
| A | Y |
| Q | L |
| W | R |
| Enter | Start |
| Backspace, Tab | Select |
| Volume keys | Volume |
| Power button, Esc | The menu |
| F2 | Save in the slot that the menu shows |
| F3 | Load that slot |
| F4 | The next size of the picture |
| F1, held 2 seconds | Reset the game (the game in play is lost) |

A USB gamepad works too: the d-pad or the left stick, the face buttons by
their place as on a SNES pad (bottom B, right A, left Y, top X), the shoulder
buttons for L and R, and Select and Start. Tested with a Stadia controller.
Sony pads (DualShock and DualSense) get their own numbering. Home, or
Select with Start, opens the menu. In the menu and in the list of files the
d-pad or the stick moves, the bottom button chooses and the right button
goes back.

A USB mouse works in the menu and in the list: its left button chooses, its
right button goes back, and in play the right button opens the menu.

## Build and install

```
git submodule update --init
make build DEVICE=tanmatsu
make install-sd DEVICE=tanmatsu                       # on the SD card
make install-roms ROMS="path/to/game.sfc"             # your ROMs to /sd/snes
```

`make install` puts the app in the app flash (AppFS) instead, when there is
room. Never use `make flash` or esptool on the badge's serial port.

`make build RELEASE=1` leaves out the log on the SD card (`/snes/log.txt`)
and the crash report. `make build` ends with a check that the badge's
bootloader will map all of the app (`tools/check-page-tail.py`).

## Tests

On the PC, on one core: `hosttest/run.sh` (the keys and seven gamepads by
made-up USB reports, every page of the menu by keys, by pad and by mouse,
the settings file, the sound's pause, the picture's place, save states with
the unchanged core, and the states of version 0.2.1). The save-state tests
need free homebrew ROMs, which are not in this repository: set
`SNES_TEST_ROMS` to a folder with some.

On the badge, with nobody there: `make build DEVICE=tanmatsu RELEASE=1
TEST=1` makes a test build that stands beside the released app (`test.snes`).
It plays a script by itself in three starts of the app: the menu, Save,
Load, an option, Restart, F2, F3 and F4, Other game, the list of files,
Leave. Its waits add up to about two minutes. It writes `/sd/snes-test/record.txt` and
pictures of the menu (`shot-*.raw`; the port kit's `tools/shot2png.py` makes
PNGs), and nothing outside `/sd/snes-test`. A watchdog ends a part that
hangs. `tools/check-record.py record.txt` says whether the run passed. The
game it plays is free homebrew that you put on the card yourself:
`/sd/snes/Space Rescue Squad demo 1.1 - undisbeliever (game).sfc`
(undisbeliever, zlib licence).

## How it works

- The emulator runs on core 0. The sound, the display and USB run on core 1.
- The sound card's clock paces the game. Each frame's sound goes into a buffer;
  the emulator waits while the buffer is full. When the buffer runs low, frames
  are emulated without being drawn. How often a frame must still be drawn
  follows from what a drawn and a skipped frame cost
  (`components/snes/port/snes_port.c`, `emu_task()`).
- snes9x draws straight into the buffers that the PPA scales onto the panel:
  no copy (the port kit's `tpk_display`).
- The menu runs on the emulator's task, so no frame runs while it shows. The
  audio task goes on and plays silence, after a fade of 4 ms
  (`port/soundring.c`).
- A saver task on core 1 writes the battery save, the states and the
  settings, so the emulator does not wait for the card.
- The Super FX runs on core 1, in parallel with the main CPU
  (`port/superfx_async.c`). The core is unchanged: the linker wraps its calls
  into the chip.
- Save states use the core's format, with a loader of this app
  (`port/snes_state.c`), which checks a file before it changes the machine.

## Licence

The core is under the Snes9x licence (non-commercial use only) and the GNU
GPL (version 2 or later for ndssfc's code, 3 or later for pico-snesPlus's).
The port is under the GNU GPL, version 3 or later; its newer files, which
have no code of others, under the MIT licence. The letters of the menu are
the font Saira Regular (SIL Open Font License 1.1). See `LICENSE`.
