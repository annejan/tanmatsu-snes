// SPDX-FileCopyrightText: 1996-2001 Gary Henderson and Jerremy Koot (snes9x)
// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: LicenseRef-Snes9x
//
// S9xLoadState() from the core's snes_snapshot.c (retro-go's, by way of
// Retro_Metro 43a5041), with one fix. The core's copy reads the sound CPU's
// 64 KB through IAPU.RAM after IAPU itself came from the file, so it writes
// to the address the saving run had: a crash on the host (address space
// randomised), and random memory overwritten on the badge after any change
// to the firmware. This copy reads it into this run's IAPU.RAM. The file
// format is the core's own, so S9xSaveState() still writes it.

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
#define STATE_BOUNCE 16384
static uint8_t *bounce;

static int read_chunk(void *dst, size_t size, FILE *fp)
{
   uint8_t *out = (uint8_t *) dst;
   while (size)
   {
      size_t n = size < STATE_BOUNCE ? size : STATE_BOUNCE;
      if (fread(bounce, 1, n, fp) != n)
         return 0;
      memcpy(out, bounce, n);
      out += n;
      size -= n;
   }
   return 1;
}

bool snes_state_load(const char* filename)
{
   uint8_t buffer[512];
   int chunks = 0;
   FILE *fp = NULL;

   if (!(fp = fopen(filename, "rb")))
      return false;
   if (!(bounce = (uint8_t *) aligned_alloc(128, STATE_BOUNCE)))
   {
      fclose(fp);
      return false;
   }

   if (!fread(buffer, 16, 1, fp) || memcmp(header, buffer, sizeof(header)) != 0)
   {
      printf("Wrong header found\n");
      goto fail;
   }

   // At this point we can't go back and a failure will corrupt the state anyway
   S9xReset();

   uint8_t *IAPU_RAM = IAPU.RAM;

   chunks += read_chunk(&CPU, sizeof(CPU), fp);
   chunks += read_chunk(&ICPU, sizeof(ICPU), fp);
   chunks += read_chunk(&PPU, sizeof(PPU), fp);
   chunks += read_chunk(&DMA, sizeof(DMA), fp);
   chunks += read_chunk(Memory.VRAM, VRAM_SIZE, fp);
   chunks += read_chunk(Memory.RAM, RAM_SIZE, fp);
   chunks += read_chunk(Memory.SRAM, SRAM_SIZE, fp);
   chunks += read_chunk(Memory.FillRAM, FILLRAM_SIZE, fp);
   chunks += read_chunk(&APU, sizeof(APU), fp);
   chunks += read_chunk(&IAPU, sizeof(IAPU), fp);
   chunks += read_chunk(IAPU_RAM, 0x10000, fp);  // the fix: this run's RAM, not the file's pointer
   chunks += read_chunk(&SoundData, sizeof(SoundData), fp);

   printf("Loaded chunks = %d\n", chunks);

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

   fclose(fp);
   free(bounce);
   bounce = NULL;
   return true;

fail:
   fclose(fp);
   free(bounce);
   bounce = NULL;
   return false;
}
