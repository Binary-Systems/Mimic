# mimic — 6809/6309 emulator and Mimic SuperMon

`mimic` is Mimic SuperMon for one or more `mimicVM` machines. The default core is a 6309 starting in 6809 mode. `LDMD` with bit 0 set starts native 6309 execution. There is no prompt character. Help is `?`. `H` is hunt.

`mimicVM` is the standalone virtual machine. It can be 6800, 6809, or 6309. Machine maps and ACIA links are `mimicVM` options. They are not part of `mimicVM-tiny`. `mimic09` runs `mimic`.

The operator guide is [`../docs/user-manual.md`](../docs/user-manual.md). The command reference, register glass, and screen editor are [`../docs/monitor-commands.md`](../docs/monitor-commands.md). This page is the program's command line and a short copy of that behavior.

## Command line

```
mimic [options] [file]
```

`mimic -h` prints this usage on stdout and exits 0. An unknown option prints it and exits 1. `mimic -v` prints `mimic 0.9 (modern re-creation)` and exits 0.

| Option | Effect |
| --- | --- |
| `-i`, `--interactive` | Enter Mimic SuperMon. |
| `-l`, `--load <file>` | Load an S-record, Intel hex, or raw binary file into the first `mimicVM`. |
| `-a`, `--addr <hex>` | Force the load address for a raw binary. |
| `-g`, `--go [addr]` | Run. With no machine option and no `-i`, `mimic` starts a standalone `mimicVM` and returns when the program halts. With a machine option or `-i`, SuperMon starts and then runs. |
| `-c`, `--cpu 6800\|6809\|6309` | CPU model. The default is a 6309 starting in 6809 mode. |
| `--acia ADDR[=LINK]` | Map a 6850 ACIA. `chario.asm` uses `0xF940`. |
| `--pia ADDR` | Map a 6821 PIA at this base. |
| `-v`, `--version` | Print the version and exit 0. |
| `-h`, `--help` | Print the usage text and exit 0. |
| `[file]` | Loaded when `-l` was not given. |

With no `-g`, `mimic` enters SuperMon. `-g` without `-i` and without a machine option runs the image and returns.

```
./bin/mimic -h
./bin/mimic -i
./bin/mimic -l prog.mik --acia 0xF940 -g
./bin/mimic -c 6309 -i
```

## Monitor

The first letter of a command is case-insensitive. A prefix sets the radix: `$` hex, `+` decimal, `&` octal, `%` binary, `0x` hex. No prefix means hex. A line that is only a number prints that value in all four forms.

| Command | What it does |
| --- | --- |
| `r` | Print the register names, then one `;` value line. |
| `;` | Set registers. With `=`, names are `PC`, `CC`, `A`, `B`, `D`, `E`, `F`, `W`, `Q`, `DP`, `X`, `Y`, `U`, `S`, `V`, `MD`. |
| `m [start [end]]` | Eight-byte hex and ASCII lines. One address shows 12 lines. |
| `>addr bytes` | Write bytes. A `:` stops the parse so the ASCII tail is left alone. |
| `d [start [end]]` | Disassemble. Opcode bytes use five columns. |
| `a addr mnem` | Assemble one 6809 or Hitachi 6309 instruction. |
| `f start end value` | Fill the inclusive range. |
| `g [addr]` | Run. Stops on halt, a breakpoint, or Ctrl-C. |
| `j addr` | Call that address. `RTS` returns to the monitor. |
| `h start end pattern` | Hunt. A leading `'` or `"` takes the rest of the line as text. |
| `t` `c` | Copy or compare an inclusive range. |
| `l path [addr]` | Load a POSIX file. |
| `s path start end [fmt]` | Save. `fmt` is `S19` (the default), `IHEX`, or `BIN`. |
| `x` | Exit. `Q` also exits. |
| `?` | The command list. |

`S [n]` steps `n` decimal instructions. `B` toggles a breakpoint. `BC` clears them. `!` runs a host shell command. `IRQ`, `FIRQ`, and `NMI` assert that interrupt when the word is the whole command. There is no `N` step-over command.

`r`, startup, a step, and a finished `g` or `j` print two lines. On a 6809 or 6309 the names are:

```
 PC   CC EFHINZVC A  B  E  F  DP X    Y    U    S    V    MD
```

On a 6800 the names are:

```
 PC   CC HINZVC A  B  X    SP
```

`D` is `A:B` and `W` is `E:F`, so those names are not printed. `Q` is not printed either. `; D=`, `; W=`, and `; Q=` still store them on a 6809 or 6309. In 6809 emulation, `E`, `F`, `V`, and `MD` are dashes until an instruction or a monitor edit writes them. A dash is zero. Native 6309 mode prints the values. `LDMD` with bit 0 set enters native mode.

## Screen editing

On a terminal, the arrow keys move through the lines the monitor has drawn. A pipe or a script stays on the line reader.

Hex digits on a `>` memory line write that byte as they are typed. The ASCII column is display only. Hex digits on the `;` register line write that register as they are typed. A dash on `E`, `F`, `V`, or `MD` is zero until a hex digit is typed there. The `EFHINZVC` or `HINZVC` letters are the CC flags and are display only. Return on a `.` disassembly line assembles the mnemonic with the same assembler as `a`, and leaves the line unchanged when that assembler rejects it. Return on the blank command line runs the command.

The drawing set is the one shared by macOS Terminal, xterm, a VT100, the Linux console, and a VK100 GIGI in text mode. Cursor address is `ESC [ row ; col H`. Erase to end of line is `ESC [ K`. A VK100 ships in ANSI mode (TM1). In VT52 mode (TM0) the address is `ESC Y` with each coordinate stored as 31 plus the 1-based position, and erase-to-end-of-line is `ESC K`. Arrow keys are accepted as `ESC [ A` through `D`, `ESC O A` through `D`, and `ESC A` through `D`.

The editor does not enter ReGIS, graphics mode, or locator mode, and it does not switch to the alternate screen. `g` leaves the editor until the run stops. Ctrl-C still raises SIGINT.

`a` writes 6809 and Hitachi 6309 bytes. `LDAA #$FF` is `86 FF`. The monitor assembles and disassembles the 6309 set. The interpreter executes `SEXW`, immediate `LDQ`, direct `AIM`, and the E/F loads and adds it already implements. Immediate `LDQ` writes `Q`, which is `D:W`, so `A`, `B`, `E`, and `F` all change. `N` comes from bit 31, `Z` is set when the value is zero, and `V` is cleared. `C` and `H` stay as they were. After that write, `E` and `F` are printed as digits.

## Building

```
make
make debug
make test
```

The binaries are `bin/mimic`, `bin/mimicVM`, and `bin/mimicVM-tiny`. `bin/mimic09` runs `mimic`. `make` also copies `EXOR`, `CoCo`, `Dragon`, and `APF` into `bin/`. `make install PREFIX=/usr/local` installs `mimic`, `mimicVM`, those system commands, the `mimic09` wrapper, and the man pages under `share/man`. `man mimic`, `man mimicVM`, and `man mimic-supermon` are the installed references.

```
./bin/mimicVM program.s19
./bin/mimicVM -c 6809 --EXORciser
./bin/mimicVM -c 6809 --EXORdisk
./bin/mimicVM --CoCo
./bin/mimicVM --CoCo1
./bin/mimicVM --CoCo2
./bin/mimicVM --CoCo3
./bin/mimic --EXORciser --EXORterm
./bin/mimic --EXORciser --EXORterm --EXORdisk
./bin/mimic --CoCo
./bin/mimic --Dragon
./bin/mimic --APF
./bin/EXOR
./bin/CoCo
./bin/Dragon
./bin/APF
./bin/mimicVM -c 6809 --Votrax job.hex
./bin/mimicVM -c 6809 --OKI 1280 job.hex
./bin/mimic -c 6809 --Panel job.hex
./bin/mimicVM --acia FCF4=unix:/tmp/acia.sock program.s19
```

`--acia ADDR` maps a 6850 to the host terminal. `--acia ADDR=unix:PATH` or `tcp:PORT` links that ACIA to another `mimicVM`. The first opener of a UNIX path listens; the peer connects. A write on one side is receive data on the other. `--EXORciser` boots EXBUG from the ROM cache. 6809 EXBUG starts MDOS with `MDOS`. 6800 EXBUG uses `MAID` and then `E800;G`. `--EXORterm` is an EXORterm 155 and defaults to a 6800 core. Its ACIA is `$EF00`, the keyboard is the PIA at `$EF04`, and visible characters start at `$E080`. A cell with bit 7 set is a Field Attribute Code. `$E8` hides that cell and the rest of the line. An interactive EXORterm opens its own 80×24 glass. SuperMon stays on the host terminal. Drag to select, release to copy, Command-C copies, and Command-V types the clipboard. `MIMIC_GLASS=0` keeps the host-terminal paint used by the headless tests. Machine CPUs default to 16 MHz so the host can sleep. `MIMIC_MHZ=0` runs uncapped. The glass still paints the 6847 or EXORterm picture at 60 Hz. `--disk PATH` is an MDOS image or a host directory. A directory currently boots from the cached MDOS image. `--EXORdisk [PATH]` attaches that drive and boots MDOS. On `mimic`, `--EXORdisk` also starts the attached machines. ROMs and disk images stay in `~/.mimic/roms`, `$MIMIC_ROMS`, or `./roms`. `scripts/fetch-roms.sh` fills that cache. Those Motorola files are not stored in the Mimic git tree.

Each `mimicVM` is one process with one 6800, 6809, or 6309 core. `mimicVM` starts by itself from the shell. `mimic` starts those processes and debugs them with SuperMon ICE. `mimic --EXORciser --EXORterm` starts both machines and wires the two ACIAs together. Type on the EXORterm glass. SuperMon `g` runs every attached mimicVM. `vm EXORterm` selects the EXORterm so `M E080` can show the screen. `vm +` starts another mimicVM process. `mimic --EXORciser --EXORterm --EXORdisk` does that start, runs the pair, and boots MDOS. `EXOR` starts that complete EXORciser, EXORdisk, and EXORterm session as mimicVM processes, with no `mimic` process. A later bare `mimic` attaches to those running machines. A machine that already has SuperMon attached is skipped. `../tests/exorterm/check.sh` boots that pair, types on the EXORterm, and checks EXBUG, MDOS, and DIR on the screen. `--CoCo`, `--Dragon`, and `--APF` start those machines. `--CoCo` starts a Color Computer 3 named `CoCo3`. `--CoCo1` and `--CoCo2` start those earlier machines. `--Coco` is accepted as `--CoCo`. `CoCo`, `Dragon`, and `APF` start those machines as mimicVM processes and run them, with no `mimic` process. The Mac glass shows the machine logo in the window bar. Clicking that logo and dragging moves the window. CoCo 1, CoCo 2, and CoCo 3 use the matching Tandy nameplate and a square icon with TANDY and the color bars at the top, then COLOR COMPUTER 1, 2, or 3. The Dragon icon puts the multi-colored DRAGON word above the dragon mark. `../scripts/install-macos-apps.sh` and `../scripts/install-linux-desktop.sh` install clickable icons. `--go` runs the attached mimicVMs after `mimic` starts. Each opens its own glass. `--CoCo` is a Color Computer 3 named `CoCo3`, with the GIME, 512K RAM, Super Extended Color BASIC 2.0, Disk BASIC 2.1, and 80-column text. `--CoCo1` is a 64K Color Computer 1 with Color BASIC 1.2, Disk BASIC 1.0, and the MC6847 character ROM. `--CoCo2` is a 64K Color Computer 2 with Color BASIC 1.4, Disk BASIC 1.1, lowercase, and the MC6847T1 character ROM. Caps Lock, or a host NUL, is SHIFT-0. CoCo 2 and CoCo 3 then store lowercase as `$01`–`$1A`. `WIDTH 80` selects GIME 80-column text. Each CoCo start connects a disk drive. Dragon is a Dragon 64 with both BASIC ROMs, DragonDOS 4.2 when that dump is cached, and the MC6847 character ROM. APF loads the S68047 character ROM, Recker Extended BASIC when that dump is cached, 24K RAM, and the FI-100 floppy. `--disk PATH` mounts a CoCo or Dragon `.dsk` or an APF APD image. With no `--disk`, each CoCo still connects a drive. Disk BASIC, DragonDOS, and APF BASIC `DIR`, `SAVE`, and `LOAD` use that drive. The glass draws the 6847 display, including the color-changing BASIC cursor. Drag to select, release to copy, Command-C copies, and Command-V types the clipboard on that glass. The Mac Delete key and the Linux BackSpace and Delete keys are backspace. Control-C is BREAK. On Linux, Control-Shift-C copies. The Mac green button, or Control-Command-F, puts the glass in full screen. On Linux, F11 does the same. Closing the glass, Command-W, or Quit dismisses that window and stops the mimicVM. SuperMon stays on the host terminal. `MIMIC_GLASS=0` keeps the host-terminal paint. Machine CPUs default to 16 MHz. `MIMIC_MHZ=0` runs uncapped. The glass still paints at 60 Hz. CoCo and Dragon keyboards strobe columns on PIA0 `$FF02` and sense rows on `$FF00`. SHIFT is column 7 row 6. Host and glass shifted characters press SHIFT with the base key. APF SHIFT is PIA1 line 6 bit 0. APF shows the boot menu; pad key `1` starts BASIC. `--Votrax` adds a Speech-PAC PIA at `$8400`. Phonemes print on stderr. `--OKI` adds an MSM5205 Real Voice board. That option plays digitized samples. Sample bytes print on stderr. WINTEK jobs use `--Votrax 1280` or `--OKI 1280`. `--Panel` maps the BSI PIA board. SuperMon `pia` paints the switches and red LEDs on Mac Terminal, xterm, or a GIGI. On a GIGI the keys are PF1-PF4 and 1-8. SuperMon `vm` lists the instance names, selects one, renames one, or kills one. `../tests/machines/check.sh` boots those machines and checks the names.

The default flags include `-D_DEFAULT_SOURCE`. Current glibc hides `cfmakeraw` and `strcasecmp` under `-std=c11` without it, and GCC 14 rejects the implicit calls. Keep that macro if you override `CFLAGS`.

From this directory, the instruction suite is:

```
../tests/run-instr-suite.sh
../tests/run-instr-suite.sh --test 6809_ABX_inh
../tests/run-instr-suite.sh --list
```

## License

mimic — 6809/6309 emulator and Mimic SuperMon
Copyright (C) 2026 Binary Systems, Inc.

This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with this program. If not, see <https://www.gnu.org/licenses/>.

The full text is [`../LICENSE`](../LICENSE), the GNU GPL version 3, the same license as PROTEL.

Repository: https://gitea.binary-systems.com/binary-systems.com/Mimic.git
