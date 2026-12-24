# Mimic

Mimic is a 6800, 6809, and Hitachi 6309 toolchain and emulator for macOS and UNIX. `cc09` recreates the WINTEK assembler, relocatable linker, and K&R C compiler. `mimicVM` is the standalone virtual machine. `mimic` starts one or more `mimicVM` processes and debugs them with Mimic SuperMon. The default core is a 6309 starting in 6809 mode. `LDMD` with bit 0 set starts native 6309 execution.

```
make                  # build cc09, mimic, and bin/mimic-cc09
make test             # assembler, linker, compiler smoke, and the CPU suite
make hello            # compile tests/c/hello.c and run it on the ACIA
```

Binaries land in `cc09/bin/` and `mimic/bin/`. The shebang driver is `bin/mimic-cc09`.

`make` uses `cc` and GNU make on macOS and Linux. The makefiles already pass the feature-test macros current glibc needs: `-D_DEFAULT_SOURCE` and `-D_POSIX_C_SOURCE=200809L` for `cc09` (`readlink`, `realpath`, `strcasecmp`), and `-D_DEFAULT_SOURCE` for `mimic` so `-std=c11` still declares `cfmakeraw` and `strcasecmp`. Keep those macros if you set `CFLAGS` yourself.

`make hello` compiles `tests/c/hello.c` and links `cc09/lib/rnlib9.lib` from this tree. That library supplies `printf` and `.LINK`.

## License

Mimic — 6809/6309 toolchain and emulator
Copyright (C) 2026 Binary Systems, Inc.

This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with this program. If not, see <https://www.gnu.org/licenses/>.

The full license text is [`LICENSE`](LICENSE). It is the GNU GPL version 3, the same license as PROTEL.

## Command lines

Each line below is the usage text the program prints. Banners, flags, and exit status are in the linked pages.

| Program | Usage |
| --- | --- |
| [`cc09/bin/a9`](cc09/docs/assembler.md) | `a9 input-files [-l listing-file] [-o output-file] [-nh]` |
| [`cc09/bin/xld`](cc09/docs/linker.md) | `xld [-v] [-nh] [-map mapfile] [userfile ...] [-d dirfile] [-l libfile ...] [-o absfile]` |
| [`cc09/bin/xc9`](cc09/docs/compiler.md) | `xc9 [options] file.c ...` |
| [`cc09/bin/xc_1`](cc09/docs/compiler.md) | `xc_1 icfile1 icfile2 srcfile [-v] [-nh] [-Ipath]` |
| [`cc09/bin/xc9_3`](cc09/docs/compiler.md) | `xc9_3 icfile1 icfile2 asmfile [-v] [-ns] [-ni] [-nh] [-np] [-al]` |
| [`cc09/bin/hex`](cc09/docs/compiler.md) | `hex [options] first last <input >output` |
| [`mimic/bin/mimicVM`](docs/ice.md) | `mimicVM [-c 6800\|6809\|6309] [--acia ADDR[=term\|unix:PATH\|tcp:PORT]] [--pia ADDR] [--EXORciser] [--EXORterm] [--EXORdisk [PATH]] [--CoCo] [--CoCo1] [--CoCo2] [--CoCo3] [--Dragon] [--APF] [--Votrax [ADDR]] [--OKI [ADDR]] [--Panel [ADDR]] [--name NAME] [file]`. `--EXORterm` defaults to a 6800 core. `--Votrax` defaults to PIA `$8400`. `--OKI` plays MSM5205 samples and defaults to `$8400`. `--Panel` maps the BSI PIA board. SuperMon `pia` paints the switches and red LEDs. |
| [`mimic/bin/mimic`](docs/ice.md) | `mimic [options] [file]` |
| [`bin/EXOR`](docs/ice.md) | `EXOR` starts EXORciser, EXORdisk, and an EXORterm glass |
| [`bin/CoCo`](docs/ice.md) | `CoCo` starts a Color Computer 3 named `CoCo3`. `mimicVM --CoCo1` and `--CoCo2` start those earlier machines. |
| [`bin/Dragon`](docs/ice.md) | `Dragon` starts a Dragon 64 |
| [`bin/APF`](docs/ice.md) | `APF` starts an APF Imagination Machine |
| [`bin/mimic-cc09`](cc09/docs/compiler.md) | `mimic-cc09 source.asm` or `mimic-cc09 source.c` |

`a9` writes relocatable S-records. `xld` links them to an absolute image. `xc9` runs `xc_1`, `xc9_3`, `a9`, and `xld` and emits 6809 object code. C and assembly pass arguments on the stack as described in [Argument passing](cc09/docs/compiler.md#argument-passing). `mimic` loads that image. On a terminal, Mimic SuperMon arrow keys edit the memory and register lines it has drawn. The command reference is [`docs/monitor-commands.md`](docs/monitor-commands.md). Each `mimicVM` is its own process. SuperMon debugs those processes with ICE. `mimicVM` still starts by itself from the shell. `EXOR`, `CoCo`, `Dragon`, and `APF` start those machines as `mimicVM` processes. A later bare `mimic` attaches to the running machines. `mimic09` is a compatibility wrapper that runs `mimic`.

## Layout

- `cc09/` assembler, linker, C compiler, and PROM filter. See [`cc09/README.md`](cc09/README.md).
- `mimic/` emulator, `mimicVM`, `mimic`, and Mimic SuperMon. See [`mimic/README.md`](mimic/README.md).
- `docs/user-manual.md` operator guide for Mimic, the machines, SuperMon, and the PIA panel.
- `docs/monitor-commands.md` SuperMon commands and screen editing.
- `docs/ice.md` `mimicVM` ICE, machine options, and ACIA links.
- `docs/disk-formats.md` EXORciser, CoCo, Dragon, and APF disk formats.
- `man/` installable man pages. `make install` puts them in `$(PREFIX)/share/man`. `man mimic` is the SuperMon command. `man 7 mimic` is the overview. `man mimic-supermon` is the monitor command list.
- `tests/` instruction suite, `tests/c/hello.c`, `tests/asm/acia-hello.asm`, `tests/front/check.sh`, `tests/exorterm/check.sh`, and `tests/machines/check.sh`. `mimic --EXORciser --EXORterm --EXORdisk` boots MDOS on that pair. `tests/front/check.sh` and `tests/exorterm/check.sh` run EXORciser MDOS `DIR`. `tests/machines/check.sh` covers named mimicVM instances, CoCo, Dragon, and APF boot, CoCo lowercase and CoCo 3 `WIDTH 80`, default CoCo disk attach, CoCo Disk BASIC and DragonDOS `DIR`/`SAVE`/`LOAD`/`RUN`, APF `DIR` and `INIT`/`SAVE`/`RUN`, glass selection plus paste keys, and on macOS closing a CoCo glass.
