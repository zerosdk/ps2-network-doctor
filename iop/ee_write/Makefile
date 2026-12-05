IOP_BIN = ee_write.irx
IOP_OBJS = ee_write.o imports.o

# ---------------------------------------------------------------------------
# Write capability is a build-time property, not a runtime flag.
#
#   0 (default) - verify-only: ee_cmd_ewen()/ee_cmd_write_word() are not
#                 compiled, so this module has no program sequence at all.
#   1           - repair-capable: compiled only when tools/build.sh is given
#                 --repair, which exports P2ND_EEW_REPAIR=1 for this make.
#
# Default 0 means a stray environment cannot produce a writing artifact: the
# build has to ask for it explicitly.
# ---------------------------------------------------------------------------
P2ND_EEW_REPAIR ?= 0
ifeq ($(filter $(P2ND_EEW_REPAIR),0 1),)
$(error P2ND_EEW_REPAIR must be 0 or 1, got '$(P2ND_EEW_REPAIR)')
endif
IOP_CFLAGS += -DP2ND_EEW_REPAIR=$(P2ND_EEW_REPAIR)

all: $(IOP_BIN)

clean:
	rm -f $(IOP_BIN) $(IOP_OBJS) obj/build-imports.c
	rm -rf obj

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.iopglobal
