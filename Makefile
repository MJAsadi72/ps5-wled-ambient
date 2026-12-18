# PS5 payload build (ps5-payload-sdk, prospero-clang).
#
#   export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
#   make deps
#   make
#   make deploy PS5_HOST=192.168.1.20

# `make version` answers without the SDK; every other target needs it.
ifneq ($(MAKECMDGOALS),version)
ifndef PS5_PAYLOAD_SDK
$(error PS5_PAYLOAD_SDK is undefined: point it at the installed ps5-payload-sdk)
endif
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
endif

VERSION  := 1.0.0
PS5_HOST ?= ps5
PS5_PORT ?= 9021

DEPS := deps/ps5
OUT  := build
ELF  := $(OUT)/WledAmbient-$(VERSION)-ps5.elf

CFLAGS := -O2 -g -std=gnu11 -Wall -Wextra -Wno-unused-parameter \
          -DWA_PS5 -DSL_PS5 -DSL_AMBIENT=1 -DWA_HAVE_DECODER -DWA_HAVE_GLINT \
          -Isrc -Ithird_party/glint -I$(DEPS)/include

# Explicit .a paths: prospero-clang also searches SDK homebrew and would link
# a full libavcodec there (zlib, swresample, …) instead of our minimal H.264 build.
LIBS := $(DEPS)/lib/libavcodec.a $(DEPS)/lib/libavutil.a -lSceRegMgr -lpthread

CORE := src/main.c src/config.c src/runtime.c src/service.c src/log.c src/stop.c src/hfr.c \
        src/cpu_load.c \
        src/ddp.c src/led_layout.c src/layout_test.c src/color.c \
        src/sampler.c src/webui.c src/capture_common.c

CAPTURE := src/capture_test.c src/capture_glint.c src/capture_file.c src/h264dec.c \
           third_party/glint/capture_ps5.c third_party/glint/inject.c

all: $(ELF)

deps: $(DEPS)/lib/libavcodec.a

$(DEPS)/lib/libavcodec.a: scripts/build-ffmpeg.sh
	scripts/build-ffmpeg.sh ps5

$(ELF): $(CORE) $(CAPTURE) $(wildcard src/*.h) | deps
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ $(CORE) $(CAPTURE) $(LIBS)

dist: $(ELF)
	@mkdir -p dist
	rm -f dist/*.elf dist/SHA256SUMS
	$(PS5_PAYLOAD_SDK)/bin/prospero-strip --strip-debug -o dist/$(notdir $(ELF)) $(ELF)
	cd dist && sha256sum *.elf > SHA256SUMS && cat SHA256SUMS

deploy: $(ELF)
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $(ELF)

clean:
	rm -rf $(OUT) dist

distclean: clean
	rm -rf deps/ps5

version:
	@echo $(VERSION)

.PHONY: all deps dist deploy clean distclean version