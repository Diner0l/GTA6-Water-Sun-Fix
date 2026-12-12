ifdef PS5_PAYLOAD_SDK
    include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
else
    $(error PS5_PAYLOAD_SDK is undefined)
endif
ELF := watersun.elf
CFLAGS := -Wall -Werror -O2
all: $(ELF)
$(ELF): watersun.c
	$(CC) $(CFLAGS) -o $@ $^
clean:
	rm -f $(ELF)
