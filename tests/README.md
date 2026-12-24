# Mimic tests

Sources and checks that run cc09 output on mimic.

- `asm/` : 6809 assembly for `a9`. `acia-hello.asm` is the ACIA banner. `make acia-test` assembles it, links it, and runs it.
- `c/` : C sources. `hello.c` prints one line through `printf`. `make hello` compiles it with `xc9`, links `cc09/lib/rnlib9.lib`, and runs it on the ACIA at `0xF940`.
- `instr/` : instruction checks, including immediate `LDQ` writing `A`, `B`, `E`, and `F`. `./tests/run-instr-suite.sh` runs them.
- `monitor/regs6800.py` : `make -C mimic monitor-test` checks that 6800 SuperMon prints `PC CC HINZVC A B X SP` and leaves the 6809/6309 line unchanged.
- `machines/` : named mimicVM list, select, rename, and kill, plus CoCo, Dragon, and APF boot. `./tests/machines/check.sh` dumps each text screen, checks the VDG glass decode and the CoCo 1/2/3 window brands, loads the MC6847 character ROM, boots `--CoCo` as a CoCo 3 named `CoCo3` and also boots `--CoCo1`, `--CoCo2`, and `--CoCo3`, runs CoCo and Dragon `PRINT 7` and `PRINT 1+1`, runs APF `PRINT 7` and `PRINT 1+1` after pad key `1`, checks Recker `SIN`, 24K RAM, `DIR`, and `INIT`/`SAVE`/`RUN` when those APF dumps are cached, checks CoCo 1 uppercase, CoCo 2 and CoCo 3 lowercase `$01`–`$1A`, CoCo 3 `WIDTH 40` and `WIDTH 80`, default disk `DIR` on each CoCo start, CoCo Disk BASIC and DragonDOS `DIR`/`SAVE`/`LOAD`/`RUN`, checks VDG selection text and paste keys, checks backspace and BREAK, checks that `vm +` starts another process, checks the `EXOR`, `CoCo`, `Dragon`, and `APF` commands start mimicVM without mimic, checks that a later `mimic` attaches to a running CoCo, checks that SuperMon `pia` help omits BSI and GIGI, and on macOS checks that closing a CoCo glass quits that mimicVM, including while SuperMon is attached. EXORciser MDOS `DIR` stays in `tests/front/check.sh` and `tests/exorterm/check.sh`.
- `votrax/` : `--Votrax` Speech-PAC handshake, plus Binary Systems jobs 2191 and 1873 when those hex images are present under `$LEGACY_SCADA` or `~/Legacy_SCADA`.
- `oki/` : `--OKI` MSM5205 handshake on the Mikul and WINTEK maps, plus job 2115 reset when `2115.hex` is present. Digitized samples are not Votrax phonemes.
- `panel/` : SuperMon `pia` panel. LED writes, switch reads, GIGI ASCII paint without mouse tracking, and job 1873 display text when that hex image is present.
- `exorterm/` : EXORterm cases that run against a linked EXORciser. `--EXORterm` defaults to a 6800 core. `./tests/exorterm/check.sh` boots a 6809 pair and a 6800 pair, types on the EXORterm keyboard, and reads the screen at `$E080`. It also runs `mimic --EXORciser --EXORterm` through SuperMon, and `mimic --EXORciser --EXORterm --EXORdisk` to boot MDOS without a typed EXBUG command. One case starts that session on a terminal and checks the painted screen. Those cases set `MIMIC_GLASS=0` so they stay headless. A glass case checks FAC decode, GIGI-style selection text, and paste keys. A keyboard case checks DEL backspace and BREAK.
- `linker/` : linker directive and map checks.
- `gen_acia_bin.py` : older helper that emits ACIA machine-code bytes. `make acia-test` does not use it.

Run from the Mimic root:

```
make
make hello
make acia-test
make test
./tests/exorterm/check.sh
./tests/machines/check.sh
EXOR
CoCo
Dragon
APF
```

`make acia-test` uses `cc09/bin/a9`, `cc09/bin/xld`, and `mimic` with `--acia 0xF940`. `make hello` uses `xc9` and the same ACIA. `cstart` restarts `main`, so the hello run stops after the banner appears.

## Instruction Set Validation (new)

`tests/instr/validate.py` (with `tests/run-instr-suite.sh` wrapper) contains automated tests that:

- For each instruction + addressing mode:
  - "Enter the opcodes and operands by hand" into memory using the monitor's `:` command (exactly as a human would in the debugger).
  - Set up initial register state (via `;` edit command).
  - Single-step the instruction (`S`).
  - Capture final register state (`R`).
  - Compare against expected values derived from the Motorola 6809 / Hitachi 6309 programming reference manuals (flag update rules, register effects, etc.).
- Before/after register states (A,B,D,X,Y,S,U,PC,CC,E,F,Q,MD,...) are printed for every test.
- Each test can be run individually or the whole suite.
- The suite prints Pass/Fail for **each test as it runs** + a final summary.

Run from project root:

    ./tests/run-instr-suite.sh                 # full suite (6809 + 6309)
    ./tests/run-instr-suite.sh --list
    ./tests/run-instr-suite.sh --test 6809_ABX_inh

The script uses the built `mimic/bin/mimic`. 6809 cases run on the default 6309 core in 6809 emulation mode. Rebuild with `make -C mimic` if needed.

Add more tests by extending the TESTS list in `tests/instr/validate.py`. All tests are self-contained and documented with the source reference for the expected behavior.
