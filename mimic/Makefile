# mimic — fast 6809/6309 emulator + C64-style monitor + ACIA/PIA
# Targets macOS and Linux/UNIX with clang or gcc

CC ?= cc
# _DEFAULT_SOURCE keeps cfmakeraw and strcasecmp visible under -std=c11.
# Current glibc hides them without it, and GCC 14 rejects the implicit calls.
CFLAGS_BASE := -std=c11 -Wall -Wextra -Wpedantic -D_DEFAULT_SOURCE -I. -Isrc \
	-I../cc09/src/common
LDFLAGS :=

# Detect OS for optional flags
UNAME := $(shell uname -s)
ifeq ($(UNAME),Darwin)
  # Apple Silicon + Intel macOS
  CFLAGS_BASE += -mmacosx-version-min=10.15
endif

# Modes
ifeq ($(MODE),debug)
  CFLAGS := $(CFLAGS_BASE) -O0 -g -DDEBUG=1
else
  # Release: very fast
  CFLAGS := $(CFLAGS_BASE) -O3 -flto -DNDEBUG=1
  ifneq ($(UNAME),Darwin)
    # On Linux allow -march=native if available (safe for most dev machines)
    CFLAGS += -march=native
  else
    # On macOS -march=native is usually fine too with Apple clang
    CFLAGS += -march=native
  endif
endif

# Output
BIN_DIR := bin
BUILD_DIR := build
TARGET := $(BIN_DIR)/mimic
OPCODE6800_OBJ := $(BUILD_DIR)/opcode6800.o

MIMIC_SRCS := \
  src/mimic.c \
  src/cpu.c \
  src/cpu6800.c \
  src/disasm.c \
  src/asm.c \
  src/debug.c \
  src/screen.c \
  src/loader.c \
  src/acia.c \
  src/pia.c \
  src/util.c \
  src/ice.c \
  src/panel.c

MV_SRCS := src/mimicvm.c src/cpu.c src/cpu6800.c src/loader.c src/ice.c \
	src/acia.c src/pia.c src/machine.c src/votrax.c src/oki.c src/bsi.c src/glass.c \
	src/vdg.c src/brand.c
MV_TINY_SRCS := src/mimicvm.c src/cpu.c src/loader.c src/ice.c
GLASS_LIBS :=
GLASS_CFLAGS :=
ifeq ($(UNAME),Darwin)
  MV_SRCS += src/glass_mac.m
  GLASS_LIBS += -framework Cocoa
  GLASS_CFLAGS += -fobjc-arc
else
  MV_SRCS += src/glass_x11.c
  GLASS_LIBS += -lX11
endif
MV_TINY_CFLAGS := -std=c11 -Wall -Wextra -D_DEFAULT_SOURCE -Isrc \
	-Oz -fno-asynchronous-unwind-tables -fno-unwind-tables -DNDEBUG \
	-ffunction-sections -fdata-sections -fno-stack-protector -fno-common \
	-DMV_TINY
MV_TINY_LDFLAGS := -Wl,-dead_strip

.PHONY: all release debug clean install uninstall test monitor-test run mimicVM mimicVM-tiny mimicVM-size mimic systems mimic09

all: release mimic mimic09 mimicVM mimicVM-tiny systems

systems: $(BIN_DIR)
	@for s in EXOR CoCo Dragon APF; do \
	  cp ../scripts/$$s $(BIN_DIR)/$$s; chmod +x $(BIN_DIR)/$$s; \
	done
	@if [ ! $(BIN_DIR)/CoCo -ef $(BIN_DIR)/Coco ] 2>/dev/null; then \
	  printf '%s\n' '#!/bin/sh' 'exec "$$(dirname "$$0")/CoCo" "$$@"' > $(BIN_DIR)/Coco; \
	  chmod +x $(BIN_DIR)/Coco; \
	fi

release:
	@$(MAKE) MODE=release $(TARGET)

debug:
	@$(MAKE) MODE=debug $(TARGET)

$(OPCODE6800_OBJ): ../cc09/src/common/opcode6800.c ../cc09/src/common/opcode6800.h
	$(CC) $(CFLAGS) -c $< -o $@

mimic: $(BIN_DIR)/mimic

MIMIC_OBJS := $(patsubst src/%.c,$(BUILD_DIR)/mimic-%.o,$(MIMIC_SRCS))

$(BUILD_DIR)/mimic-%.o: src/%.c
	$(CC) $(CFLAGS) -c $< -o $@

$(BIN_DIR)/mimic: $(BIN_DIR) $(BUILD_DIR) $(MIMIC_OBJS) $(OPCODE6800_OBJ)
	$(CC) $(CFLAGS) $(MIMIC_OBJS) $(OPCODE6800_OBJ) -o $@ $(LDFLAGS)
	@echo "Built $@"

# Compatibility wrapper. SuperMon and the operator CLI live in mimic.
mimic09: $(BIN_DIR)/mimic09

$(BIN_DIR)/mimic09: $(BIN_DIR)/mimic
	printf '%s\n' '#!/bin/sh' 'exec "$$(dirname "$$0")/mimic" "$$@"' > $@
	chmod +x $@
	@echo "Built $@"

# Full mimicVM: 6800, 6809, and 6309. The size gate is the single-CPU mimicVM-tiny.
mimicVM: $(BIN_DIR)/mimicVM

BRAND_FILES := $(wildcard branding/*)

$(BIN_DIR)/mimicVM: $(BIN_DIR) $(MV_SRCS) $(BRAND_FILES)
	$(CC) $(CFLAGS_BASE) $(GLASS_CFLAGS) -O2 -DNDEBUG -o $@ $(MV_SRCS) $(GLASS_LIBS)
	@mkdir -p $(BIN_DIR)/branding
	@cp branding/* $(BIN_DIR)/branding/

# L0 10.1: stripped text+data of one CPU, no host monitor.
mimicVM-tiny: $(BIN_DIR)/mimicVM-tiny

$(BIN_DIR)/mimicVM-tiny: $(BIN_DIR) $(MV_TINY_SRCS)
	$(CC) $(MV_TINY_CFLAGS) $(MV_TINY_LDFLAGS) -o $@ $(MV_TINY_SRCS)
	strip $@

mimicVM-size: $(BIN_DIR)/mimicVM-tiny
	@size $(BIN_DIR)/mimicVM-tiny
	@python3 -c 'import subprocess,sys; t=subprocess.check_output(["size","$(BIN_DIR)/mimicVM-tiny"],text=True).splitlines()[1].split(); n=int(t[0])+int(t[1]); print("text+data", n); sys.exit(0 if n<=32768 else 1)'

$(BIN_DIR):
	mkdir -p $(BIN_DIR)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

clean:
	rm -rf $(BUILD_DIR) $(BIN_DIR)/mimic09 $(BIN_DIR)/mimic $(BIN_DIR)/mimicVM $(BIN_DIR)/mimicVM-tiny $(BIN_DIR)/mVM $(BIN_DIR)/mVM-tiny $(BIN_DIR)/mV $(BIN_DIR)/mV-tiny $(BIN_DIR)/EXOR $(BIN_DIR)/CoCo $(BIN_DIR)/Coco $(BIN_DIR)/Dragon $(BIN_DIR)/APF

PREFIX ?= /usr/local
DESTDIR ?=
MANDIR ?= $(PREFIX)/share/man

install: $(BIN_DIR)/mimic $(BIN_DIR)/mimic09 $(BIN_DIR)/mimicVM systems
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 $(BIN_DIR)/mimic09 $(DESTDIR)$(PREFIX)/bin/mimic09
	rm -f $(DESTDIR)$(PREFIX)/bin/mimicVM $(DESTDIR)$(PREFIX)/bin/mimic
	install -m 755 $(BIN_DIR)/mimicVM $(DESTDIR)$(PREFIX)/bin/mimicVM
	install -m 755 $(BIN_DIR)/mimic $(DESTDIR)$(PREFIX)/bin/mimic
	install -d $(DESTDIR)$(PREFIX)/share/mimic/branding
	install -m 644 branding/* $(DESTDIR)$(PREFIX)/share/mimic/branding/
	install -m 755 $(BIN_DIR)/EXOR $(BIN_DIR)/CoCo $(BIN_DIR)/Dragon $(BIN_DIR)/APF $(DESTDIR)$(PREFIX)/bin/
	install -d $(DESTDIR)$(MANDIR)/man1 $(DESTDIR)$(MANDIR)/man7
	install -m 644 ../man/mimic.1 ../man/mimic09.1 ../man/mimicVM.1 ../man/mimic-supermon.1 \
		../man/EXOR.1 ../man/CoCo.1 ../man/Dragon.1 ../man/APF.1 $(DESTDIR)$(MANDIR)/man1/
	install -m 644 ../man/mimic.7 ../man/mimic-ice.7 ../man/mimic-disk.7 $(DESTDIR)$(MANDIR)/man7/
	@echo "Installed mimic09, mimic, mimicVM, EXOR, CoCo, Dragon, and APF to $(DESTDIR)$(PREFIX)/bin/"

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/mimic09 $(DESTDIR)$(PREFIX)/bin/mimicVM $(DESTDIR)$(PREFIX)/bin/mimic
	rm -f $(DESTDIR)$(PREFIX)/bin/EXOR $(DESTDIR)$(PREFIX)/bin/CoCo $(DESTDIR)$(PREFIX)/bin/Coco \
		$(DESTDIR)$(PREFIX)/bin/Dragon $(DESTDIR)$(PREFIX)/bin/APF
	rm -f $(DESTDIR)$(MANDIR)/man1/mimic.1 $(DESTDIR)$(MANDIR)/man1/mimic09.1 \
		$(DESTDIR)$(MANDIR)/man1/mimicVM.1 $(DESTDIR)$(MANDIR)/man1/mimic-supermon.1 \
		$(DESTDIR)$(MANDIR)/man1/EXOR.1 $(DESTDIR)$(MANDIR)/man1/CoCo.1 \
		$(DESTDIR)$(MANDIR)/man1/Coco.1 $(DESTDIR)$(MANDIR)/man1/Dragon.1 \
		$(DESTDIR)$(MANDIR)/man1/APF.1
	rm -f $(DESTDIR)$(MANDIR)/man7/mimic.7 $(DESTDIR)$(MANDIR)/man7/mimic-ice.7 \
		$(DESTDIR)$(MANDIR)/man7/mimic-disk.7

test: $(BIN_DIR)/mimic $(BIN_DIR)/mimicVM
	../tests/run-instr-suite.sh --mimicvm $(BIN_DIR)/mimicVM
	../tests/mimicvm/check.sh $(BIN_DIR)/mimicVM $(BIN_DIR)/mimic
	../tests/front/check.sh $(BIN_DIR)/mimic $(BIN_DIR)/mimicVM
	../tests/exorterm/check.sh $(BIN_DIR)/mimicVM $(BIN_DIR)/mimic
	../tests/machines/check.sh $(BIN_DIR)/mimicVM $(BIN_DIR)/mimic
	../tests/votrax/check.sh $(BIN_DIR)/mimicVM $(BIN_DIR)/mimic
	../tests/oki/check.sh $(BIN_DIR)/mimicVM $(BIN_DIR)/mimic
	../tests/panel/check.sh $(BIN_DIR)/mimicVM $(BIN_DIR)/mimic

monitor-test: $(BIN_DIR)/mimic $(BIN_DIR)/mimicVM
	python3 ../tests/monitor/supermon64.py --binary $(BIN_DIR)/mimic
	python3 ../tests/monitor/screen_edit.py --binary $(BIN_DIR)/mimic
	python3 ../tests/monitor/asm6309.py --binary $(BIN_DIR)/mimic
	python3 ../tests/monitor/regs6800.py --binary $(BIN_DIR)/mimic --mimic $(BIN_DIR)/mimic

run: $(BIN_DIR)/mimic
	./$(BIN_DIR)/mimic -h

# Convenience: build debug and drop into interactive
idb: debug
	./$(BIN_DIR)/mimic -i

# Show size and basic info (useful for perf curiosity)
size: $(BIN_DIR)/mimic
	size $(BIN_DIR)/mimic
	file $(BIN_DIR)/mimic
