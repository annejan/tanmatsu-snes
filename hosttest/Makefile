# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The app's own code on the PC, with the unchanged core and the port kit's
# menu. Everything goes to build/host (not in git).
#   make -C hosttest            builds the programs
#   hosttest/run.sh             builds and runs every test (see run.sh)
#
# The core is built twice: for the PC as it is (64 bit), and with -m32
# -malign-double, where its structures have the sizes they have on the
# badge (RV32): a state file of the badge is then a state file here.
HERE := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
PROJ := $(abspath $(HERE)..)
B    := $(PROJ)/build/host
CORE := $(PROJ)/components/snes/retro_metro/src/machines/snes/core
PORT := $(PROJ)/components/snes/port
KIT  := $(PROJ)/port-kit/components
MENU := $(KIT)/tpk_menu
HID  := $(KIT)/tpk_badge_hid
MC   := $(PROJ)/managed_components

CC      ?= gcc
# The address sanitizer for everything: a stale pointer out of a state file
# stops the test. The core is old C with its own undefined shifts (unchanged
# here), so the undefined-behaviour checks are for the app's own files only.
SAN     := -fsanitize=address
UBSAN   := -fsanitize=address,undefined -fno-sanitize-recover=undefined
COREFLAGS := -O2 -g -w -fno-strict-aliasing -I $(CORE)
WARN    := -O1 -g -Wall -Wextra -Werror
core_srcs := $(wildcard $(CORE)/*.c)

all: $(B)/statetest $(B)/statetest32 $(B)/inputtest $(B)/parttest $(B)/menutest

# The core's objects: $(1) a name, $(2) flags
define core
$(B)/$(1)/%.o: $(CORE)/%.c
	@mkdir -p $$(dir $$@)
	$(CC) $(COREFLAGS) $(2) -c -o $$@ $$<
$(B)/$(1)/corehost.o: $(HERE)corehost.c $(HERE)corehost.h
	@mkdir -p $$(dir $$@)
	$(CC) $(COREFLAGS) $(2) -I $(HERE) -c -o $$@ $$<
CORE_$(1) := $$(patsubst $(CORE)/%.c,$(B)/$(1)/%.o,$(core_srcs)) $(B)/$(1)/corehost.o
endef
$(eval $(call core,c64,$(SAN)))
$(eval $(call core,c32,-m32 -malign-double $(SAN)))

STATE := $(HERE)statetest.c $(PORT)/snes_state.c $(PORT)/safefile.c
$(B)/statetest: $(STATE) $(PORT)/snes_state.h $(PORT)/safefile.h $(CORE_c64)
	$(CC) $(COREFLAGS) $(SAN) -I $(HERE) -I $(PORT) -o $@ $(STATE) $(CORE_c64) -lm
$(B)/statetest32: $(STATE) $(PORT)/snes_state.h $(PORT)/safefile.h $(CORE_c32)
	$(CC) $(COREFLAGS) -m32 -malign-double $(SAN) -I $(HERE) -I $(PORT) -o $@ $(STATE) $(CORE_c32) -lm

# The state code of a released version, for compat.sh: OLD=<folder with its
# snes_state.c and snes_state.h>
$(B)/statetest-old: $(HERE)statetest.c $(OLD)/snes_state.c $(CORE_c64)
	$(CC) $(COREFLAGS) $(SAN) -DOLD -I $(HERE) -I $(OLD) -o $@ $(HERE)statetest.c $(OLD)/snes_state.c $(CORE_c64) -lm
$(B)/statetest32-old: $(HERE)statetest.c $(OLD)/snes_state.c $(CORE_c32)
	$(CC) $(COREFLAGS) -m32 -malign-double $(SAN) -DOLD -I $(HERE) -I $(OLD) -o $@ $(HERE)statetest.c $(OLD)/snes_state.c $(CORE_c32) -lm

# ---- The app's plain C files, with the badge's own structures ------------------
# The BSP's input header and hid-host come from managed_components, which a
# badge build fetches ("make build" once).
BSP   := $(MC)/badgeteam__badge-bsp
HIDH  := $(MC)/badgeteam__hid-host
INC   := -I $(HERE)stubs -I $(MENU)/test/stubs -I $(BSP) -I $(HIDH)/include -I $(HID)/include -I $(PORT)
# Code of others, as it is: no warnings asked
$(B)/hid/%.o: $(HIDH)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) -O1 -g -w $(UBSAN) $(INC) -c -o $@ $<
$(B)/hid/badge_hid_drivers.o: $(HID)/src/badge_hid_drivers.c
	@mkdir -p $(dir $@)
	$(CC) -O1 -g -w $(UBSAN) $(INC) -c -o $@ $<
HID_OBJS := $(B)/hid/badge_hid_drivers.o $(B)/hid/hid_layout.o $(B)/hid/hid_gamepad.o

# The keys, the pads by made-up USB reports, the mouse
$(B)/inputtest: $(HERE)inputtest.c $(PORT)/input.c $(PORT)/input.h $(HID_OBJS)
	$(CC) $(WARN) $(UBSAN) $(INC) -I $(HIDH)/test_native -o $@ $(HERE)inputtest.c $(PORT)/input.c $(HID_OBJS)

# The settings file, the sound ring with its pause, the picture's shape, the toast
PARTS := $(PORT)/settings.c $(PORT)/safefile.c $(PORT)/soundring.c $(PORT)/picshape.c $(PORT)/toast.c
$(B)/parttest: $(HERE)parttest.c $(PARTS) $(wildcard $(PORT)/*.h)
	$(CC) $(WARN) $(UBSAN) $(INC) -o $@ $(HERE)parttest.c $(PARTS) -lm

# The menu, every page by the keys, by a pad and by a mouse
MENUSRC := $(PORT)/gamemenu.c $(PORT)/settings.c $(PORT)/safefile.c
$(B)/menu/%.o: $(MENU)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(WARN) $(UBSAN) -DTPK_MENU_COUNT_PIXELS -DTPK_MENU_CHECK_DRAW $(INC) -I $(MENU)/include -I $(MENU)/src -c -o $@ $<
MENU_OBJS := $(B)/menu/tpk_menu.o $(B)/menu/tpk_menu_draw.o $(B)/menu/tpk_menu_font.o
$(B)/menutest: $(HERE)menutest.c $(MENUSRC) $(PORT)/gamemenu.h $(MENU)/test/script.h $(MENU_OBJS)
	$(CC) $(WARN) $(UBSAN) -DTPK_MENU_COUNT_PIXELS -DTPK_MENU_CHECK_DRAW $(INC) -I $(MENU)/include -I $(MENU)/src \
	    -I $(MENU)/test -o $@ $(HERE)menutest.c $(MENUSRC) $(MENU_OBJS)

.PHONY: all
