# ShadowRipper - PS5 payload
#
#   make              build shadowripper.elf with the ps5-payload-sdk
#   make send         send it to the console's ELF loader (PS5_HOST, PS5_PORT)
#   make host         build a native test binary (macOS/Linux/FreeBSD)
#   make host-test    run the end-to-end test against fake directories
#   make clean

ifdef PS5_PAYLOAD_SDK
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
endif

ELF      := shadowripper.elf
HOST_BIN := build/shadowripper-host
GEN      := build/ui_html.h

SRCS := src/main.c src/util.c src/sha256.c src/titles.c src/storage.c \
        src/notify.c src/ripper.c src/httpd.c src/dumps.c src/payloads.c
HDRS := $(wildcard src/*.h)

CFLAGS += -std=gnu11 -Wall -Wextra -O2 -Isrc -Ibuild
# pthreads come from libkernel on the PS5. If your SDK version complains
# that -lpthread cannot be found, build with:  make LDLIBS=
LDLIBS ?= -lpthread

HOST_CC ?= cc

PS5_HOST ?= ps5
PS5_PORT ?= 9021

.PHONY: all send host host-test clean

all: $(ELF)

$(GEN): ui/index.html tools/embed.sh
	@mkdir -p build
	sh tools/embed.sh ui/index.html $@

$(ELF): $(SRCS) $(HDRS) $(GEN)
ifndef PS5_PAYLOAD_SDK
	$(error PS5_PAYLOAD_SDK is not set - install ps5-payload-sdk and export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk)
endif
	$(CC) $(CFLAGS) $(SRCS) -o $@ $(LDLIBS)

send: $(ELF)
	socat -t 99999999 - TCP:$(PS5_HOST):$(PS5_PORT) < $(ELF)

host: $(HOST_BIN)

# gcc flags every bounded path-buffer snprintf as possible truncation; the console
# clang build is clean and every such buffer is checked or length-limited.
$(HOST_BIN): $(SRCS) $(HDRS) $(GEN)
	@mkdir -p build
	$(HOST_CC) -DSR_HOST_TEST -std=gnu11 -Wall -Wextra -Wno-format-truncation -O2 -Isrc -Ibuild $(SRCS) -o $@ -lpthread

host-test: $(HOST_BIN)
	sh tools/host_test.sh $(HOST_BIN)

clean:
	rm -rf build $(ELF)
