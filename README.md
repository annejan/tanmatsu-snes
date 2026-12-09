# SNES for Tanmatsu

A Super Nintendo emulator for the [Tanmatsu](https://tanmatsu.cloud) and the
Konsool, the ESP32-P4 badges of badge.team.

The emulator is the snes9x in
[Adafruit Retro_Metro](https://github.com/adafruit/Adafruit_Retro_Metro)
(`src/machines/snes/core`). That is the C-only snes9x of
[pico-snesPlus](https://github.com/fhoedemakers/pico-snesPlus), with
Retro_Metro's speed fixes for the ESP32-P4. It is an unchanged git submodule
in `components/snes/retro_metro`. This repository adds the badge's platform
layer (`components/snes/port/`) and the ROM picker (`main/`).

The core emulates the Super FX, SA-1, DSP-1, S-DD1, SPC7110, C4 and OBC1
chips.

Status: plays on the Tanmatsu. Tested with Donkey Kong Country, Super Mario
Kart (Mode 7, DSP-1), Super Mario World, Zelda: A Link to the Past, Star Fox and
Yoshi's Island (Super FX) and Kirby Super Star (SA-1), with the keyboard and a
Stadia controller. The games run at full speed (60 frames a second) with sound.
Heavy scenes show fewer frames: Mario Kart races about 36 a second, Kirby Super
Star 24 to 60, Star Fox levels 12 to 15 (the real Star Fox draws its 3D at 15
to 20). Battery saves work. Save states work too, except in games with an
expansion chip (see below). The Konsool is not tested.

Release: [v0.2.1](https://github.com/annejan/tanmatsu-snes/releases/tag/v0.2.1).
In the Tanmatsu app repository since pull request
[#256](https://github.com/Nicolai-Electronics/app-repository/pull/256) (0.2.0).

## What you need

Bring your own ROMs: the app has none. Put your `.sfc`, `.smc`, `.swc` or
`.fig` files in the folder `/snes` on the SD card.

A game goes on where you left it: leaving writes the whole machine to
`/snes/saves/<name>.sst`, and the next start reads it back. Games with an
expansion chip (Super FX, SA-1, DSP-1, S-DD1, SPC7110, C4, OBC1) are the
exception: the save state does not hold the chip, so they start afresh. The
game's own battery saves go to `/snes/saves/<name>.sav` for every game, in
pico-snesPlus's `.sav` format.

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
| Esc | Save, and back to the game list |
| Power button | Save, and back to the launcher |
| F1, held 2 seconds | Reset the game (the game in play is lost) |

A USB gamepad works too: the d-pad or the left stick, the face buttons by
their place as on a SNES pad (bottom B, right A, left Y, top X), the shoulder
buttons for L and R, and Select and Start. Tested with a Stadia controller.
Sony pads (DualShock and DualSense) get their own numbering. The pad also works in the
game list: the d-pad moves, any button starts the game.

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
and the crash report.

## How it works

- The emulator runs on core 0. The sound, the display and USB run on core 1.
- The sound card's clock paces the game. Each frame's sound goes into a buffer;
  the emulator waits while the buffer is full. When the buffer runs low, frames
  are emulated without being drawn. How often a frame must still be drawn
  follows from what a drawn and a skipped frame cost
  (`components/snes/port/snes_port.c`, `emu_task()`).
- snes9x draws straight into the buffers that the PPA scales onto the panel:
  no copy (`port/display.c`).
- The Super FX runs on core 1, in parallel with the main CPU
  (`port/superfx_async.c`). The core is unchanged: the linker wraps its calls
  into the chip.
- Save states use the core's format, with a fixed loader (`port/snes_state.c`).

## Licence

The core is under the Snes9x licence (non-commercial use only) and the GNU
GPL (version 2 or later for ndssfc's code, 3 or later for pico-snesPlus's).
The port is under the GNU GPL, version 3 or later. See `LICENSE`.
