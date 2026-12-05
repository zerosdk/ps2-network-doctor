EE_BIN = PS2_NETWORK_DOCTOR.elf
EE_OBJS = src/main.o src/sha256.o src/p2nd_facts.o src/probe_irx.o src/dev9_irx.o src/netman_irx.o src/smap_irx.o src/ps2atad_irx.o src/sio2man_irx.o src/mcman_irx.o src/mcserv_irx.o src/eeprom_dump_irx.o src/ee_write_irx.o
IRX_MODULES = iomanX fileXio usbd bdm bdmfs_fatfs usbmass_bd ps2hdd poweroff
EE_OBJS += $(patsubst %,src/%_irx.o,$(IRX_MODULES))
EE_INCS = -I$(PS2SDK)/ee/include -I$(PS2SDK)/common/include -Isrc -Iiop/eeprom_dump -Iiop/ee_write -Iiop/smap_diag
EE_LIBS = -ldebug -lpatches -lhdd -lfileXio -lpoweroff

# ---------------------------------------------------------------------------
# Wire View UI (gsKit)
#   The shell is the entry point of every build now, so the UI objects and
#   gsKit are always linked. P2ND_UI_PREVIEW only decides whether the Check
#   card runs the real diagnostic pipeline or just proves the shell:
#       make UI_PREVIEW=1   /  tools/build.sh --ui-preview
#   The pad modules are loaded from ROM at runtime, so padman is not embedded.
# ---------------------------------------------------------------------------
GSKIT ?= $(PS2DEV)/gsKit

EE_OBJS += src/ui_gfx.o src/ui_input.o src/ui_term.o src/ui_preview.o src/p2nd_verdict.o
EE_INCS += -I$(GSKIT)/include
EE_LDFLAGS += -L$(GSKIT)/lib
EE_LIBS += -lgskit -ldmakit -lpad

ifdef UI_PREVIEW
EE_CFLAGS += -DP2ND_UI_PREVIEW=1
endif

# Rehearsal build: the UI judges a SYNTHETIC damaged image instead of this
# console's EEPROM, so the consent gate and the refusal path can be exercised
# on a healthy adapter. Always compiled VERIFY-only - a rehearsal can never
# program a cell.
ifdef UI_REHEARSAL
EE_CFLAGS += -DP2ND_UI_REHEARSAL=1
endif

IRX_DIR = $(PS2SDK)/iop/irx
BIN2C = $(PS2SDK)/bin/bin2c
PROBE_IRX = iop/probe/probe.irx
EEPROM_DUMP_IRX = iop/eeprom_dump/eeprom_dump.irx
EE_WRITE_IRX = iop/ee_write/ee_write.irx
DEV9_IRX = $(IRX_DIR)/ps2dev9.irx
NETMAN_IRX = $(IRX_DIR)/netman.irx
SMAP_IRX = iop/smap_diag/smap_diag.irx
SIO2MAN_IRX = $(IRX_DIR)/sio2man.irx
MCMAN_IRX = $(IRX_DIR)/mcman.irx
MCSERV_IRX = $(IRX_DIR)/mcserv.irx
ATAD_IRX = iop/atad/ps2atad.irx

all: $(EE_BIN)

$(PROBE_IRX): iop/probe/probe.c src/probe_shm.h iop/probe/Makefile
	$(MAKE) -C iop/probe

$(EEPROM_DUMP_IRX): iop/eeprom_dump/eeprom_dump.c iop/eeprom_dump/imports.lst iop/eeprom_dump/irx_imports.h iop/eeprom_dump/exports.tab iop/eeprom_dump/Makefile
	$(MAKE) -C iop/eeprom_dump

src/probe_irx.c: $(PROBE_IRX)
	$(BIN2C) $< $@ probe_irx

src/eeprom_dump_irx.c: $(EEPROM_DUMP_IRX)
	$(BIN2C) $< $@ eeprom_dump_irx

$(EE_WRITE_IRX): iop/ee_write/ee_write.c iop/ee_write/ee_write.h iop/ee_write/imports.lst iop/ee_write/irx_imports.h iop/ee_write/exports.tab iop/ee_write/Makefile
	$(MAKE) -C iop/ee_write

src/ee_write_irx.c: $(EE_WRITE_IRX)
	$(BIN2C) $< $@ ee_write_irx

src/dev9_irx.c: $(DEV9_IRX)
	$(BIN2C) $< $@ ps2dev9_irx

src/netman_irx.c: $(NETMAN_IRX)
	$(BIN2C) $< $@ netman_irx

$(SMAP_IRX): iop/smap_diag/main.c iop/smap_diag/main.h iop/smap_diag/smap.c iop/smap_diag/smap_diag.h iop/smap_diag/xfer.c iop/smap_diag/ipstack.c iop/smap_diag/Makefile iop/smap_diag/imports.lst iop/smap_diag/irx_imports.h
	$(MAKE) -C iop/smap_diag

src/smap_irx.c: $(SMAP_IRX)
	$(BIN2C) $< $@ smap_irx

src/sio2man_irx.c: $(SIO2MAN_IRX)
	$(BIN2C) $< $@ sio2man_irx

src/mcman_irx.c: $(MCMAN_IRX)
	$(BIN2C) $< $@ mcman_irx

src/mcserv_irx.c: $(MCSERV_IRX)
	$(BIN2C) $< $@ mcserv_irx

$(ATAD_IRX): iop/atad/ps2atad.c iop/atad/imports.lst iop/atad/irx_imports.h iop/atad/exports.tab iop/atad/Makefile
	$(MAKE) -C iop/atad

src/ps2atad_irx.c: $(ATAD_IRX)
	$(BIN2C) $< $@ ps2atad_irx

src/%_irx.c: $(IRX_DIR)/%.irx
	$(BIN2C) $< $@ $*_irx

clean:
	rm -f $(EE_OBJS) $(EE_BIN) src/probe_irx.c src/dev9_irx.c src/netman_irx.c src/smap_irx.c src/sio2man_irx.c src/mcman_irx.c src/mcserv_irx.c src/eeprom_dump_irx.c src/ee_write_irx.c
	rm -f $(patsubst %,src/%_irx.c,$(IRX_MODULES))
	rm -f src/padman_irx.c src/padman_irx.o
	rm -f src/ui_gfx.o src/ui_input.o src/ui_term.o src/ui_preview.o src/p2nd_verdict.o
	rm -f src/ps2atad_irx.c
	$(MAKE) -C iop/atad clean
	$(MAKE) -C iop/probe clean
	$(MAKE) -C iop/eeprom_dump clean
	$(MAKE) -C iop/ee_write clean
	$(MAKE) -C iop/smap_diag clean

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.eeglobal