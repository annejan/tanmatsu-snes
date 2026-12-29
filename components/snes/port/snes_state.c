// SPDX-FileCopyrightText: 1996-2001 Gary Henderson and Jerremy Koot (snes9x)
// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: LicenseRef-Snes9x
//
// S9xSaveState() and S9xLoadState() from the core's snes_snapshot.c
// (retro-go's, by way of Retro_Metro 43a5041), to and from memory: the card
// is then not in the middle of it, a file can be checked before anything of
// the running game changes, and a save can go to the card on another task.
// The bytes are the core's own file format: a state that version 0.2.1 wrote
// with S9xSaveState() is read here, and S9xLoadState() reads these.
//
// One fix, as in 0.2.1's copy of the loader: the core reads the sound CPU's
// 64 KB through IAPU.RAM after IAPU itself came from the file, so it writes
// to the address the saving run had: a crash on the host (address space
// randomised), and random memory overwritten on the badge after any change
// to the firmware. This copy reads it into this run's IAPU.RAM.

#include "rm_snes_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snes_state.h"
#include "snes9x.h"
#include "memmap.h"
#include "ppu.h"
#include "cpuexec.h"
#include "apu.h"
#include "dma.h"
#include "srtc.h"
#include "soundux.h"

static const char header[16] = {'S', 'N', 'E', 'S', '9', 'X', '_', '0', '0', '0', '0', '0', '0', '0', '0', '2'};

size_t snes_state_bytes(void)
{
   return sizeof(header) + sizeof(CPU) + sizeof(ICPU) + sizeof(PPU) + sizeof(DMA) + VRAM_SIZE + RAM_SIZE +
          SRAM_SIZE + FILLRAM_SIZE + sizeof(APU) + sizeof(IAPU) + 0x10000 + sizeof(SoundData);
}

static uint8_t *put(uint8_t *out, const void *src, size_t size)
{
   memcpy(out, src, size);
   return out + size;
}

static const uint8_t *get(void *dst, const uint8_t *in, size_t size)
{
   memcpy(dst, in, size);
   return in + size;
}

size_t snes_state_to_memory(uint8_t *data, size_t room)
{
   const size_t size = snes_state_bytes();
   uint8_t *out = data;

   if (room < size)
      return 0;
   /* The order of S9xSaveState() */
   out = put(out, header, sizeof(header));
   out = put(out, &CPU, sizeof(CPU));
   out = put(out, &ICPU, sizeof(ICPU));
   out = put(out, &PPU, sizeof(PPU));
   out = put(out, &DMA, sizeof(DMA));
   out = put(out, Memory.VRAM, VRAM_SIZE);
   out = put(out, Memory.RAM, RAM_SIZE);
   out = put(out, Memory.SRAM, SRAM_SIZE);
   out = put(out, Memory.FillRAM, FILLRAM_SIZE);
   out = put(out, &APU, sizeof(APU));
   out = put(out, &IAPU, sizeof(IAPU));
   out = put(out, IAPU.RAM, 0x10000);
   out = put(out, &SoundData, sizeof(SoundData));
   return (size_t) (out - data);
}

bool snes_state_is_one(const uint8_t *data, size_t size)
{
   return size == snes_state_bytes() && memcmp(header, data, sizeof(header)) == 0;
}

bool snes_state_from_memory(const uint8_t *data, size_t size)
{
   const uint8_t *in = data;

   /* Before anything changes: a file that was cut short, one of another
    * build of the core (its structures have another size) or no state at
    * all leaves the game as it is. 0.2.1 looked at the first 16 bytes only. */
   if (!snes_state_is_one(data, size))
      return false;
   in += sizeof(header);

   S9xReset();

   uint8_t *IAPU_RAM = IAPU.RAM;

   in = get(&CPU, in, sizeof(CPU));
   in = get(&ICPU, in, sizeof(ICPU));
   in = get(&PPU, in, sizeof(PPU));
   in = get(&DMA, in, sizeof(DMA));
   in = get(Memory.VRAM, in, VRAM_SIZE);
   in = get(Memory.RAM, in, RAM_SIZE);
   in = get(Memory.SRAM, in, SRAM_SIZE);
   in = get(Memory.FillRAM, in, FILLRAM_SIZE);
   in = get(&APU, in, sizeof(APU));
   in = get(&IAPU, in, sizeof(IAPU));
   in = get(IAPU_RAM, in, 0x10000);  // the fix: this run's RAM, not the file's pointer
   in = get(&SoundData, in, sizeof(SoundData));

   // Fixing up registers and pointers:

   IAPU.PC = IAPU.PC - IAPU.RAM + IAPU_RAM;
   IAPU.DirectPage = IAPU.DirectPage - IAPU.RAM + IAPU_RAM;
   IAPU.WaitAddress1 = IAPU.WaitAddress1 - IAPU.RAM + IAPU_RAM;
   IAPU.WaitAddress2 = IAPU.WaitAddress2 - IAPU.RAM + IAPU_RAM;
   IAPU.RAM = IAPU_RAM;

   FixROMSpeed();
   IPPU.ColorsChanged = true;
   IPPU.OBJChanged = true;
   CPU.InDMA = false;
   S9xFixColourBrightness();
   S9xAPUUnpackStatus();
   S9xFixSoundAfterSnapshotLoad();
   ICPU.ShiftedPB = ICPU.Registers.PB << 16;
   ICPU.ShiftedDB = ICPU.Registers.DB << 16;
   S9xSetPCBase(ICPU.ShiftedPB + ICPU.Registers.PC);
   /* Retro_Metro: addresses from the saving run (only compared, never read). */
   CPU.PCAtOpcodeStart = CPU.PC;
   CPU.WaitAddress = NULL;
   S9xUnpackStatus();
   S9xFixCycles();
   S9xReschedule();
   return true;
}
