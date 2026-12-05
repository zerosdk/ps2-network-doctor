IOP_BIN = eeprom_dump.irx
IOP_OBJS = eeprom_dump.o imports.o
IOP_INCS += -I../../src

all: $(IOP_BIN)

clean:
	rm -f $(IOP_BIN) $(IOP_OBJS) obj/build-imports.c
	rm -rf obj

include $(PS2SDK)/samples/Makefile.pref
include $(PS2SDK)/samples/Makefile.iopglobal
