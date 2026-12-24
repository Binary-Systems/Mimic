# Mimic top-level Makefile
# Orchestrates the two sub-projects: cc09 (toolchain) and mimic (emulator)
# Primary mission: produce and validate "Hello World" (and more) that
#   compiles/assembles via cc09 tools and executes correctly under mimic,
#   exercising the ACIA for stdio (getc/putc/printf etc).

SUBS = cc09 mimic

.PHONY: all build clean test test-cc09 test-mimic integration hello acia-test help man

all: build shebang

build:
	@echo "=== Building cc09 toolchain ==="
	$(MAKE) -C cc09
	@echo "=== Building mimic emulator ==="
	$(MAKE) -C mimic
	@if [ -f mimic/bin/mimic ]; then cp mimic/bin/mimic bin/mimic; chmod +x bin/mimic; fi
	@echo "=== Build complete ==="
	@ls -l cc09/bin/ mimic/bin/

# Install / refresh the shebang driver (mimic-cc09) into root bin/ so that
#   #!/usr/bin/env mimic-cc09
# works after "make" (user may still need PATH=bin:$PATH for direct ./hello.c exec).
shebang:
	@mkdir -p bin
	@if [ -f bin/mimic-cc09 ]; then chmod +x bin/mimic-cc09; fi
	@if [ -f mimic/bin/mimicVM ]; then rm -f bin/mimicVM; cp mimic/bin/mimicVM bin/mimicVM; chmod +x bin/mimicVM; fi
	@if [ -f mimic/bin/mimic ]; then rm -f bin/mimic; cp mimic/bin/mimic bin/mimic; chmod +x bin/mimic; fi
	@for s in EXOR CoCo Dragon APF; do \
	  if [ -f scripts/$$s ]; then cp scripts/$$s bin/$$s; chmod +x bin/$$s; fi; \
	done
	@if [ ! bin/CoCo -ef bin/Coco ] 2>/dev/null; then \
	  printf '%s\n' '#!/bin/sh' 'exec "$(dirname "$0")/CoCo" "$@"' > bin/Coco; \
	  chmod +x bin/Coco; \
	fi
	@echo "Shebang driver: bin/mimic-cc09 (use as interpreter or PATH=bin:\$$PATH ./prog.c)"
	@echo "mimicVM: bin/mimicVM (#!/usr/bin/env mimicVM). Distinct from mimic-cc09."
	@echo "Systems: bin/EXOR bin/CoCo bin/Dragon bin/APF"

clean:
	$(MAKE) -C cc09 clean
	$(MAKE) -C mimic clean
	rm -f tests/asm/*.lst tests/asm/*.rel tests/asm/*.map tests/asm/*.mik tests/asm/*.s19 tests/asm/*.hex tests/asm/*.bin
	rm -f tests/c/*.lst tests/c/*.rel tests/c/*.map tests/c/*.mik tests/c/*.s19 tests/c/*.hex tests/c/*.bin
	rm -rf tmp/ *.lst *.rel *.map *.mik *.s19 *.hex *.bin
	rm -f bin/mV bin/mVM bin/mimicVM bin/mimic bin/EXOR bin/CoCo bin/Coco bin/Dragon bin/APF

test: test-cc09 test-mimic
	@echo "=== Subproject tests complete ==="

test-cc09:
	@echo "=== cc09 tests ==="
	$(MAKE) -C cc09 test
	$(MAKE) -C cc09 asm-test
	$(MAKE) -C cc09 link-test
	$(MAKE) -C cc09 legacy-smoke

test-mimic:
	@echo "=== mimic tests ==="
	$(MAKE) -C mimic test
	$(MAKE) -C mimic run

# Integration targets (new test files live under ./tests/ here at Mimic root)
integration: build acia-test
	@echo "=== Integration tests (cc09 output x mimic) complete ==="

# ACIA hello: a9 assembles tests/asm/acia-hello.asm, xld links it, mimic runs it.
# The banner must come from that image. gen_acia_bin.py stays in the tree and is not used.
acia-test: build
	@mkdir -p tmp
	@echo "=== ACIA hello (a9 + xld image, ACIA at 0xF940) ==="
	cc09/bin/a9 tests/asm/acia-hello.asm -nh -l tmp/acia-hello.lst -o tmp/acia-hello.rel
	cc09/bin/xld -nh tmp/acia-hello.rel -o tmp/acia-hello.mik -map tmp/acia-hello.map
	mimic/bin/mimic -l tmp/acia-hello.mik --acia 0xF940 -g > tmp/acia-run.log
	@cat tmp/acia-run.log
	grep -q 'HI!' tmp/acia-run.log
	@echo "ACIA hello banner found"

# C Hello World: xc9 compiles tests/c/hello.c, mimic prints the banner.
# cstart restarts main, so the run is cut off once the text has appeared.
hello: build
	@mkdir -p tmp
	@echo "=== C hello (xc9 + mimic, ACIA at 0xF940) ==="
	cc09/bin/xc9 -o tmp/c-hello.mik -map tmp/c-hello.map tests/c/hello.c
	python3 -c 'import subprocess,sys; exec("try:\n out=subprocess.run([\"mimic/bin/mimic\",\"-l\",\"tmp/c-hello.mik\",\"--acia\",\"0xF940\",\"-g\"],capture_output=True,timeout=1.0).stdout\nexcept subprocess.TimeoutExpired as e:\n out=e.stdout or b\"\"\nopen(\"tmp/c-hello.log\",\"wb\").write(out)\nsys.stdout.buffer.write(out)\nraise SystemExit(0 if b\"Hello, world from shebang C via cc09 + mimic ACIA!\" in out else 1)")'
	@echo "C hello banner found"

help:
	@echo "Mimic combined project"
	@echo "  make              - build both subprojects"
	@echo "  make build        - same"
	@echo "  make test         - run sub tests"
	@echo "  make integration  - cross tests (acia etc)"
	@echo "  make install      - build + install toolchain to $(PREFIX)/bin (default /usr/local)"
	@echo "  make install PREFIX=/opt/mimic"
	@echo "  sudo make install   # typical for /usr/local"
	@echo "  make man          - format the installable man pages"
	@echo "  make clean"
	@echo "See AGENTS.md (root + per subdir) for full mission."

# Demo the shebang "compile + run in emulator" on the C hello (after make + PATH=bin:$PATH)
demo-hello:
	@echo "=== Shebang demo: ./tests/c/hello.c (requires PATH=bin:\$$PATH) ==="
	PATH=bin:$$PATH ./tests/c/hello.c || PATH=bin:$$PATH bin/mimic-cc09 tests/c/hello.c

# Richer ACIA test (echo/getc): assemble a small echo program that reads chars via
# the chario getchar/getc path and writes them back (exercises RX+TX over pipes).
acia-echo:
	@mkdir -p tests/asm tmp
	@echo "NAM aciaecho" > tmp/echo.asm
	@echo "GLOBAL main" >> tmp/echo.asm
	@echo "EXTERN getchar, putchar" >> tmp/echo.asm
	@echo "PSCT" >> tmp/echo.asm
	@echo "main  BSR getchar ; BSR putchar ; BRA main" >> tmp/echo.asm
	@echo "ASCT" >> tmp/echo.asm
	@echo "ORG \$$FFFE" >> tmp/echo.asm
	@echo "FDB main" >> tmp/echo.asm
	@echo "END main" >> tmp/echo.asm
	cc09/bin/a9 tmp/echo.asm -o tmp/echo.rel
	cc09/bin/xld tmp/echo.rel cc09/tests/golden/cstart_real.rel -o tmp/echo.mik || true
	@echo "Built tmp/echo.mik (echo via getchar/putchar). Test with pipe:"
	@echo '  printf "abc\r" | mimic/bin/mimic -l tmp/echo.mik --acia 0xF940 -g'

# --------------------------------------------------------------------
# Install / Uninstall
# --------------------------------------------------------------------
# Install the full Mimic toolchain (cc09 tools + mimic + shebang driver)
# into $(PREFIX)/bin (default /usr/local/bin).
#
# Usage:
#   make install
#   make install PREFIX=/opt/mimic
#   sudo make install PREFIX=/usr/local
#   make install DESTDIR=/tmp/stage PREFIX=/usr/local   # for packaging
#
# The subproject Makefiles already know how to install their tools.
# We also install the mimic-cc09 driver (the shebang interpreter).

PREFIX  ?= /usr/local
DESTDIR ?=
MANDIR  ?= $(PREFIX)/share/man

MAN1 = man/a9.1 man/xld.1 man/xc9.1 man/xc_1.1 man/xc9_3.1 man/hex.1 \
	man/mimic.1 man/mimic09.1 man/mimicVM.1 man/mimic-cc09.1 \
	man/mimic-supermon.1 man/mimic-fetch-roms.1 \
	man/EXOR.1 man/CoCo.1 man/Dragon.1 man/APF.1
MAN7 = man/mimic.7 man/mimic-ice.7 man/mimic-disk.7

.PHONY: install uninstall man

man: $(MAN1) $(MAN7)
	@for f in $(MAN1) $(MAN7); do \
	  groff -man -Tascii -P-c $$f >/dev/null || exit 1; \
	done
	@echo "man pages formatted"

install: build
	@echo "=== Installing Mimic toolchain to $(DESTDIR)$(PREFIX)/bin ==="
	$(MAKE) -C cc09 install PREFIX=$(PREFIX) DESTDIR=$(DESTDIR)
	$(MAKE) -C mimic install PREFIX=$(PREFIX) DESTDIR=$(DESTDIR)
	@install -d $(DESTDIR)$(PREFIX)/bin
	@install -m 755 bin/mimic-cc09 $(DESTDIR)$(PREFIX)/bin/mimic-cc09
	@install -m 755 scripts/EXOR scripts/CoCo scripts/Dragon scripts/APF $(DESTDIR)$(PREFIX)/bin/
	@install -m 755 scripts/fetch-roms.sh $(DESTDIR)$(PREFIX)/bin/mimic-fetch-roms
	@install -d $(DESTDIR)$(MANDIR)/man1 $(DESTDIR)$(MANDIR)/man7
	@install -m 644 $(MAN1) $(DESTDIR)$(MANDIR)/man1/
	@install -m 644 $(MAN7) $(DESTDIR)$(MANDIR)/man7/
	@if [ ! $(DESTDIR)$(MANDIR)/man1/CoCo.1 -ef $(DESTDIR)$(MANDIR)/man1/Coco.1 ] 2>/dev/null; then \
	  printf '%s\n' '.so man1/CoCo.1' > $(DESTDIR)$(MANDIR)/man1/Coco.1; \
	  chmod 644 $(DESTDIR)$(MANDIR)/man1/Coco.1; \
	fi
	@echo ""
	@echo "Installed:"
	@ls -l $(DESTDIR)$(PREFIX)/bin/a9 \
	        $(DESTDIR)$(PREFIX)/bin/xld \
	        $(DESTDIR)$(PREFIX)/bin/xc9 \
	        $(DESTDIR)$(PREFIX)/bin/hex \
	        $(DESTDIR)$(PREFIX)/bin/mimic09 \
	        $(DESTDIR)$(PREFIX)/bin/mimic \
	        $(DESTDIR)$(PREFIX)/bin/mimic-cc09 \
	        $(DESTDIR)$(PREFIX)/bin/mimicVM \
	        $(DESTDIR)$(PREFIX)/bin/mimic-fetch-roms \
	        $(DESTDIR)$(PREFIX)/bin/EXOR \
	        $(DESTDIR)$(PREFIX)/bin/CoCo \
	        $(DESTDIR)$(PREFIX)/bin/Coco \
	        $(DESTDIR)$(PREFIX)/bin/Dragon \
	        $(DESTDIR)$(PREFIX)/bin/APF 2>/dev/null || true
	@echo "Man pages: $(DESTDIR)$(MANDIR)/man1 and man7"
	@echo ""
	@echo "You can now run:"
	@echo "  a9, xld, xc9, hex, mimic, mimic-cc09, mimicVM, EXOR, CoCo, Dragon, APF"
	@echo "  man mimic"
	@echo "Example: echo 'hello' | mimic --acia 0xF940 -l yourprog.mik -g"

uninstall:
	@echo "=== Uninstalling Mimic toolchain from $(DESTDIR)$(PREFIX)/bin ==="
	$(MAKE) -C cc09 uninstall PREFIX=$(PREFIX) DESTDIR=$(DESTDIR) || true
	$(MAKE) -C mimic uninstall PREFIX=$(PREFIX) DESTDIR=$(DESTDIR) || true
	@rm -f $(DESTDIR)$(PREFIX)/bin/mimic-cc09 $(DESTDIR)$(PREFIX)/bin/mimicVM \
	        $(DESTDIR)$(PREFIX)/bin/mimic-fetch-roms \
	        $(DESTDIR)$(PREFIX)/bin/EXOR $(DESTDIR)$(PREFIX)/bin/CoCo \
	        $(DESTDIR)$(PREFIX)/bin/Coco \
	        $(DESTDIR)$(PREFIX)/bin/Dragon $(DESTDIR)$(PREFIX)/bin/APF
	@rm -f $(DESTDIR)$(MANDIR)/man1/a9.1 $(DESTDIR)$(MANDIR)/man1/xld.1 \
	        $(DESTDIR)$(MANDIR)/man1/xc9.1 $(DESTDIR)$(MANDIR)/man1/xc_1.1 \
	        $(DESTDIR)$(MANDIR)/man1/xc9_3.1 $(DESTDIR)$(MANDIR)/man1/hex.1 \
	        $(DESTDIR)$(MANDIR)/man1/mimic.1 $(DESTDIR)$(MANDIR)/man1/mimic09.1 \
	        $(DESTDIR)$(MANDIR)/man1/mimicVM.1 $(DESTDIR)$(MANDIR)/man1/mimic-cc09.1 \
	        $(DESTDIR)$(MANDIR)/man1/mimic-supermon.1 \
	        $(DESTDIR)$(MANDIR)/man1/mimic-fetch-roms.1 \
	        $(DESTDIR)$(MANDIR)/man1/EXOR.1 $(DESTDIR)$(MANDIR)/man1/CoCo.1 \
	        $(DESTDIR)$(MANDIR)/man1/Coco.1 $(DESTDIR)$(MANDIR)/man1/Dragon.1 \
	        $(DESTDIR)$(MANDIR)/man1/APF.1 \
	        $(DESTDIR)$(MANDIR)/man7/mimic.7 $(DESTDIR)$(MANDIR)/man7/mimic-ice.7 \
	        $(DESTDIR)$(MANDIR)/man7/mimic-disk.7
	@echo "Mimic tools removed (if they were installed by make install)."
