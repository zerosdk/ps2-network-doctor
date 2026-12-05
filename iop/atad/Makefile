IOP_BIN := ps2atad.irx
IOP_SRC_DIR := ./
IOP_OBJS_DIR := obj/
IOP_INCS := -I.

# PS2DEV ATAD driver with the repository-proven retryable sceAtaInit fix.
# This diagnostic build has no BDM block-device dependency.
IOP_CFLAGS += -DATA_USE_DEV9=1 -DATA_GAMESTAR_WORKAROUND=1
IOP_OBJS = exports.o ps2atad.o imports.o

all:: $(IOP_BIN)

clean::
	rm -rf $(IOP_BIN) $(IOP_OBJS_DIR)

$(IOP_OBJS_DIR):
	mkdir -p $@

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.iopglobal
