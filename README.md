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
Kart (Mode 7, DSP-1), Super Mario World and Zelda: A Link to the Past, with the
keyboard and a Stadia controller. The games run at full speed (60 frames a
second) with sound; heavy scenes show fewer frames (Mario Kart races about 36,
Super Mario World about 46). Battery saves and save states work. Games with
the Super FX, SA-1 or other expansion chips are not tested yet, and the
Konsool is not tested.

Release: [v0.1.0](https://github.com/annejan/tanmatsu-snes/releases/tag/v0.1.0).
In the Tanmatsu app repository: pull request
[#256](https://github.com/Nicolai-Electronics/app-repository/pull/256).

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
Sony pads (DualShock and DualSense) get their own numbering.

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

## Licence

The core is under the Snes9x licence (non-commercial use only) and the GNU
GPL (version 2 or later for ndssfc's code, 3 or later for pico-snesPlus's).
The port is under the GNU GPL, version 3 or later. See `LICENSE`.
