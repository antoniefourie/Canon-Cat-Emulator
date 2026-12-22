# Canon Cat emulator
#   make            build ./catemu (needs SDL2: apt install libsdl2-dev / brew install sdl2)
#   make test       build and run the synthetic test ROMs (needs 68000 binutils:
#                   binutils-m68k-linux-gnu on Linux, m68k-elf-binutils on macOS)
#   make romtest    floppy, serial and printer tests with the real ROMs in ./roms (see scripts/)
#   make clean

CC      ?= cc
CFLAGS  ?= -O2 -g
SDL_CFLAGS := $(shell sdl2-config --cflags)
SDL_LIBS   := $(shell sdl2-config --libs)

MUSASHI = third_party/musashi
CPPFLAGS += -fno-common -Isrc -I$(MUSASHI) -DMUSASHI_CNF='"m68kconf_cat.h"'
WARN = -Wall -Wextra

SRC = src/main.c src/cat.c src/duart.c src/floppy.c src/serial.c src/printer.c src/video.c
MUSASHI_SRC = $(MUSASHI)/m68kcpu.c $(MUSASHI)/m68kops.c $(MUSASHI)/m68kdasm.c $(MUSASHI)/softfloat/softfloat.c

OBJ = $(SRC:.c=.o)
MUSASHI_OBJ = $(MUSASHI_SRC:.c=.o)

all: catemu

catemu: $(OBJ) $(MUSASHI_OBJ)
	$(CC) -o $@ $^ $(SDL_LIBS) -lm

src/%.o: src/%.c src/cat.h src/duart.h src/floppy.h src/serial.h src/printer.h src/video.h src/m68kconf_cat.h $(MUSASHI)/m68kops.h
	$(CC) $(CFLAGS) $(WARN) $(CPPFLAGS) $(SDL_CFLAGS) -c $< -o $@

# Musashi: generate the opcode tables, then compile (quietly - it's third-party code)
$(MUSASHI)/m68kmake: $(MUSASHI)/m68kmake.c
	$(CC) -o $@ $<

$(MUSASHI)/m68kops.c $(MUSASHI)/m68kops.h: $(MUSASHI)/m68kmake $(MUSASHI)/m68k_in.c
	cd $(MUSASHI) && ./m68kmake

$(MUSASHI)/%.o: $(MUSASHI)/%.c $(MUSASHI)/m68kops.h src/m68kconf_cat.h
	$(CC) $(CFLAGS) -w $(CPPFLAGS) -c $< -o $@

# ---- synthetic test ROM (not Canon firmware; just exercises the hardware model) ----
# 68000 cross binutils for the test ROMs: m68k-linux-gnu-* on Linux
# (apt install binutils-m68k-linux-gnu) or m68k-elf-* on macOS
# (brew install m68k-elf-binutils). Override with M68K_PREFIX=...
M68K_PREFIX ?= $(if $(shell command -v m68k-linux-gnu-as 2>/dev/null),m68k-linux-gnu-,m68k-elf-)
M68K_AS ?= $(M68K_PREFIX)as
M68K_LD ?= $(M68K_PREFIX)ld
M68K_OBJCOPY ?= $(M68K_PREFIX)objcopy

tests/build/cat.bin: tests/testrom.s
	mkdir -p tests/build
	$(M68K_AS) -m68000 -o tests/build/testrom.o $<
	$(M68K_LD) -Ttext=0 -o tests/build/testrom.elf tests/build/testrom.o
	$(M68K_OBJCOPY) -O binary --pad-to 0x40000 tests/build/testrom.elf $@

tests/build/selftest: tests/selftest.c src/cat.o src/duart.o src/floppy.o src/serial.o src/printer.o src/video.o $(MUSASHI_OBJ)
	$(CC) $(CFLAGS) $(WARN) $(CPPFLAGS) -o $@ $^ -lm

tests/build/serialtest: tests/serialtest.c src/duart.o src/serial.o
	mkdir -p tests/build
	$(CC) $(CFLAGS) $(WARN) $(CPPFLAGS) -o $@ $^ -lm

tests/build/fdrom/cat.bin: tests/fdtest.s
	mkdir -p tests/build/fdrom
	$(M68K_AS) -m68000 -o tests/build/fdrom/fdtest.o $<
	$(M68K_LD) -Ttext=0 -o tests/build/fdrom/fdtest.elf tests/build/fdrom/fdtest.o
	$(M68K_OBJCOPY) -O binary --pad-to 0x40000 tests/build/fdrom/fdtest.elf $@

tests/build/fdtest: tests/fdtest.c src/cat.o src/duart.o src/floppy.o src/serial.o src/printer.o src/video.o $(MUSASHI_OBJ)
	$(CC) $(CFLAGS) $(WARN) $(CPPFLAGS) -o $@ $^ -lm

tests/build/wdrom/cat.bin: tests/wdtest.s
	mkdir -p tests/build/wdrom
	$(M68K_AS) -m68000 -o tests/build/wdrom/wdtest.o $<
	$(M68K_LD) -Ttext=0 -o tests/build/wdrom/wdtest.elf tests/build/wdrom/wdtest.o
	$(M68K_OBJCOPY) -O binary --pad-to 0x40000 tests/build/wdrom/wdtest.elf $@

tests/build/wdtest: tests/wdtest.c src/cat.o src/duart.o src/floppy.o src/serial.o src/printer.o src/video.o $(MUSASHI_OBJ)
	mkdir -p tests/build
	$(CC) $(CFLAGS) $(WARN) $(CPPFLAGS) -o $@ $^ -lm

tests/build/videotest: tests/videotest.c src/cat.o src/duart.o src/floppy.o src/serial.o src/printer.o src/video.o $(MUSASHI_OBJ)
	mkdir -p tests/build
	$(CC) $(CFLAGS) $(WARN) $(CPPFLAGS) -o $@ $^ -lm

tests/build/prtest: tests/prtest.c src/cat.o src/duart.o src/floppy.o src/serial.o src/printer.o src/video.o $(MUSASHI_OBJ)
	mkdir -p tests/build
	$(CC) $(CFLAGS) $(WARN) $(CPPFLAGS) -o $@ $^ -lm

test: catemu tests/build/cat.bin tests/build/selftest tests/build/fdrom/cat.bin tests/build/fdtest tests/build/serialtest tests/build/prtest tests/build/videotest tests/build/wdrom/cat.bin tests/build/wdtest
	./tests/build/selftest
	./tests/build/serialtest
	./tests/build/prtest tests/build/prtest.prn
	./tests/build/videotest
	./tests/build/wdtest tests/build/wdrom
	cp tests/disks/catterm.edsk tests/build/catterm.edsk
	./tests/build/fdtest tests/build/catterm.edsk tests/build/fdrom
	./catemu --log-wdt -r tests/build -n tests/build/test.nv --headless 100 --screenshot tests/build/test.ppm
	rm -f tests/build/script.ppm
	./catemu --log-wdt -r tests/build -n tests/build/test.nv -d tests/build/catterm.edsk --headless 200 \
		--script tests/script-smoke.script
	test -s tests/build/script.ppm && echo "script smoke test OK"

# Floppy acceptance test with the real Canon ROMs (docs/floppy-spec.md section 8).
# Writes screenshots and the --log-fdc trace to tests/build/.
romtest: catemu
	mkdir -p tests/build
	rm -f tests/build/diag.edsk tests/build/diag.nv
	./catemu --log-wdt --diag -n tests/build/diag.nv --new-disk tests/build/diag.edsk --log-fdc \
		--script scripts/diag-fdd-check.script --headless 14400 2> tests/build/diag-fdc.log
	@echo "Diagnostics: check tests/build/diag-*.ppm (Pass: counts, no Error: lines)"
	sh tests/editor-save-load.sh 240 174
	@echo "editor test again on a stock 256 KB Cat (--ram 256):"
	CATEMU_ARGS="--ram 256" sh tests/editor-save-load.sh 240
	sh tests/serial-romtest.sh
	rm -f tests/build/print.nv tests/build/print-cat180.prn tests/build/print-common.prn
	./catemu --log-wdt -n tests/build/print.nv --printer tests/build/print-cat180.prn --printer-cps 100 \
		--script scripts/print-test.script --headless 2400
	grep -q "hello printer world" tests/build/print-cat180.prn
	rm -f tests/build/print.nv
	./catemu --log-wdt -n tests/build/print.nv --printer tests/build/print-common.prn \
		--script scripts/print-common.script --headless 2400
	grep -q "hello printer world" tests/build/print-common.prn
	@echo "printer test OK (output in tests/build/print-*.prn)"
	sh tests/watchdog-romtest.sh 240 174

clean:
	rm -f catemu $(OBJ) $(MUSASHI_OBJ) $(MUSASHI)/m68kmake $(MUSASHI)/m68kops.c $(MUSASHI)/m68kops.h
	rm -rf tests/build

.PHONY: all test romtest clean
