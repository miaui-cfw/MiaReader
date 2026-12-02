# NekoReader: desktop build, loader test, and the RG35XX cross build + pak.
#
#   make                  desktop build -> ./nekoreader (needs SDL2, SDL2_ttf, SDL2_image, zlib dev packages)
#   make test             loader check (no SDL): every book in books/ and the fixtures, with ASan
#   make rg35xx           cross build, run INSIDE the toolchain image -> build/rg35xx/nekoreader
#   make docker-rg35xx    the same, started from the host in the koriki-soh Docker image
#   make pak              docker-rg35xx + build/NekoReader.pak (binary, fonts, themes, README)
#   make clean
#
# Test builds (scripted input + screenshots, NEKOREADER_SCRIPT): build/nekoreader-test (desktop),
# docker-rg35xx-tests -> build/rg35xx/nekoreader-test.

SRC     := src/main.c src/book_loader.c src/epub.c src/zip.c src/comic.c src/json.c src/renderer.c src/ui_menu.c src/vecart.c src/sound.c src/events.c
LOADER  := src/book_loader.c src/epub.c src/zip.c src/json.c
WARN    := -std=c11 -Wall -Wextra -Wpedantic -Wshadow
# MinUI's common headers (nekobit_events.h: the NekoBit journal; nekobit_store.h: its power-off
# flush), from the workspace
MINUI_COMMON := ../../src/common

# ---- desktop ---------------------------------------------------------------
CC      ?= cc
SDL_CFLAGS := $(shell pkg-config --cflags sdl2 SDL2_ttf SDL2_image 2>/dev/null)
SDL_LIBS   := $(shell pkg-config --libs sdl2 SDL2_ttf SDL2_image 2>/dev/null)
DESKTOP_OBJ := $(SRC:src/%.c=build/desktop/%.o)

nekoreader: $(DESKTOP_OBJ)
	$(CC) -o $@ $^ $(SDL_LIBS) -lz -ldl -lm -lpthread

build/desktop/%.o: src/%.c src/*.h
	@mkdir -p $(@D)
	$(CC) $(WARN) -O2 -g $(SDL_CFLAGS) -I$(MINUI_COMMON) -c -o $@ $<

# eVenture desktop viewer (../eVenture/cyoa_creator.py): the loader + renderer as a host library, so the
# viewer draws gamebook pages with this exact code (ctypes)
build/libmiaview.so: src/renderer.c src/comic.c src/vecart.c src/events.c $(LOADER) src/*.h
	@mkdir -p $(@D)
	$(CC) $(WARN) -O2 -fPIC -shared $(SDL_CFLAGS) -o $@ src/renderer.c src/comic.c src/vecart.c src/events.c $(LOADER) $(SDL_LIBS) -lz -ldl -lm

build/dump: tests/dump.c $(LOADER) src/*.h
	@mkdir -p $(@D)
	$(CC) $(WARN) -O1 -g -fsanitize=address,undefined -o $@ tests/dump.c $(LOADER) -lz

test: build/dump
	sh tests/run_loader.sh

build/nekoreader-test: $(SRC) src/*.h
	@mkdir -p $(@D)
	$(CC) $(WARN) -O2 -g -DNEKOREADER_TEST $(SDL_CFLAGS) -I$(MINUI_COMMON) -o $@ $(SRC) $(SDL_LIBS) -lz -ldl -lm -lpthread

# ---- RG35XX (Cortex-A9 + NEON, hard float) -----------------------------------
CROSS   := /opt/rg35xx/bin/arm-buildroot-linux-gnueabihf-
TOOLCHAIN_IMAGE ?= koriki-soh
ARM_OBJ := $(SRC:src/%.c=build/rg35xx/%.o)
ARM_CFLAGS = $(WARN) -O3 -flto=auto -marm -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -DRG35XX -DHAVE_TURBOJPEG -DNDEBUG \
             -I$(shell $(CROSS)gcc -print-sysroot)/usr/include/SDL2 -I$(MINUI_COMMON) -D_REENTRANT
ARM_LIBS = -lSDL2 -lSDL2_ttf -lSDL2_image -lturbojpeg -lz -ldl -lm -lpthread

rg35xx: build/rg35xx/nekoreader

build/rg35xx/nekoreader: $(ARM_OBJ)
	$(CROSS)gcc $(ARM_CFLAGS) -o $@ $^ $(ARM_LIBS)
	$(CROSS)strip -o $@.stripped $@
	@ls -l $@ $@.stripped

build/rg35xx/%.o: src/%.c src/*.h
	@mkdir -p $(@D)
	$(CROSS)gcc $(ARM_CFLAGS) -c -o $@ $<

rg35xx-tests: build/rg35xx/nekoreader-test

build/rg35xx/nekoreader-test: $(SRC) src/*.h
	@mkdir -p $(@D)
	$(CROSS)gcc $(ARM_CFLAGS) -DNEKOREADER_TEST -o $@ $(SRC) $(ARM_LIBS)

# the whole workspace is mounted: the build reads MinUI's headers from ../../src/common
DOCKER_MAKE = docker run --rm -u "$$(id -u):$$(id -g)" -e HOME=/tmp -v "$(CURDIR)/../..":/ws \
              -w /ws/projects/$(notdir $(CURDIR)) $(TOOLCHAIN_IMAGE) make -j"$$(nproc)"

docker-rg35xx:
	$(DOCKER_MAKE) rg35xx

docker-rg35xx-tests:
	$(DOCKER_MAKE) rg35xx-tests

PAK := build/NekoReader.pak
pak: docker-rg35xx
	rm -rf $(PAK)
	mkdir -p $(PAK)
	cp build/rg35xx/nekoreader.stripped $(PAK)/nekoreader
	cp -r fonts themes $(PAK)/   # the UI font is MinUI's own (/opt/minui/res); assets/ is for desktop builds
	cp README.md $(PAK)/README.md
	@du -sh $(PAK); ls -l $(PAK)

send: docker-rg35xx
	adb push build/rg35xx/nekoreader.stripped /userdata/Media/Apps/NekoReader.pak/nekoreader
	adb kill-server

clean:
	rm -rf build nekoreader

.PHONY: test rg35xx rg35xx-tests docker-rg35xx docker-rg35xx-tests pak clean
