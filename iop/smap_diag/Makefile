IOP_BIN = smap_diag.irx
IOP_OBJS = exports.o main.o smap.o xfer.o ipstack.o imports.o
IOP_INCS += -I.
IOP_PREFER_GPOPT = 16384
IOP_CFLAGS += -DBUILDING_SMAP_NETMAN=1 -DSMAP_RX_PACKETS_POLLING_MODE=1 -mno-check-zero-division

all: $(IOP_BIN)

clean:
	rm -f $(IOP_BIN) $(IOP_OBJS)
	rm -rf obj

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.iopglobal
