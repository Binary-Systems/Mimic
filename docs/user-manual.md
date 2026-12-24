# Mimic user manual

Installed references: `man mimic`, `man mimicVM`, `man mimic-supermon`, `man CoCo`, `man Dragon`, `man APF`, `man EXOR`, `man mimic-disk`, and `man mimic-ice`.

Mimic is a 6800, 6809, and Hitachi 6309 toolchain and emulator for macOS and UNIX. `cc09` is the assembler, relocatable linker, and C compiler. `mimicVM` is the standalone virtual machine. `mimic` starts one or more `mimicVM` processes and debugs them with Mimic SuperMon. The default core is a 6309 starting in 6809 mode. `LDMD` with bit 0 set starts native 6309 execution.

## Build and cache

```
make
scripts/fetch-roms.sh
```

ROMs and disk images stay out of the Mimic git tree. The cache is `~/.mimic/roms`, `$MIMIC_ROMS`, or `./roms`. `make install` puts the binaries and man pages under `PREFIX`.

## Start machines

`EXOR`, `CoCo`, `Dragon`, and `APF` start those complete systems as `mimicVM` processes. They do not start `mimic`. A later bare `mimic` attaches SuperMon to the running machines.

```
CoCo
Dragon
APF
EXOR
mimic --CoCo
mimic --CoCo1
mimic --CoCo2
mimic --CoCo3
mimic --Dragon
mimic --APF
mimic --EXORciser --EXORterm --EXORdisk
```

`--CoCo` starts a Color Computer 3. The mimicVM name is `CoCo3`. `--CoCo3` starts the same machine. `--CoCo1` is a 64K Color Computer 1 with Color BASIC 1.2, Disk BASIC 1.0, the SAM, and the MC6847. `--CoCo2` is a 64K Color Computer 2 with Color BASIC 1.4, Disk BASIC 1.1, lowercase, and the MC6847T1. `--Coco`, `--Coco1`, `--Coco2`, and `--Coco3` are accepted aliases.

A CoCo 1 glass title is `CoCo1`. A CoCo 2 glass title is `CoCo2`. A CoCo 3 glass title, including `--CoCo`, is `CoCo3`. The Mac glass puts the matching Tandy nameplate in the window bar. Clicking that nameplate and dragging moves the window. The square icon shows TANDY and the color bars at the top, then COLOR COMPUTER 1, 2, or 3. `scripts/install-macos-apps.sh` installs clickable `EXOR`, `CoCo`, `Dragon`, and `APF` apps in `~/Applications`. `CoCo.app` starts a Color Computer 3. `scripts/install-linux-desktop.sh` installs the same launchers for MATE and Cairo Dock.

A CoCo 3 starts in compatible 32-column mode. `WIDTH 40` selects GIME 40-column text. `WIDTH 80` selects GIME 80-column text.

Caps Lock, or a host NUL, presses SHIFT-0, the Color BASIC lowercase toggle. CoCo 2 and CoCo 3 then store lowercase letters as `$01`–`$1A`. CoCo 1 has no lowercase.

Each CoCo start connects a disk drive. `--disk PATH` mounts a `.dsk`. With no `--disk`, CoCo copies the cached `158K-RS.DSK` when it is present, or mounts a private blank. Disk BASIC `DIR`, `SAVE`, `LOAD`, and `RUN` use that drive.

Dragon is a Dragon 64. APF is the Imagination Machine; pad key `1` starts BASIC. EXOR starts EXORciser, EXORdisk, and an EXORterm glass, and wires the two ACIAs.

Machine glass opens when a TTY is present, or when `MIMIC_GLASS=1`. `MIMIC_GLASS=0` keeps host-terminal paint. Machine CPUs default to 16 MHz. `MIMIC_MHZ=0` runs uncapped. `MIMIC_MHZ=1` is about the original machine speed. The glass still paints at 60 Hz.

The Mac Delete key and the Linux BackSpace and Delete keys are backspace. Control-C is BREAK. On Linux, Control-Shift-C copies. The Mac green button, or Control-Command-F, puts the glass in full screen. On Linux, F11 does the same. Drag to select glass text, release to copy, Command-C copies, and Command-V types the clipboard. Closing the glass, Command-W, or Quit dismisses that window and stops the mimicVM.

## Mimic SuperMon

SuperMon stays on the host terminal. There is no prompt character. Help is `?`. After SuperMon attaches, the machine stays halted at the prompt until `g`. `g` runs every attached mimicVM. `vm` lists instance names. `vm CoCo3` selects the default CoCo. `Q` disconnects and the machine resumes. SuperMon exit does not kill a mimicVM that `mimic` did not start. Closing that machine glass still stops the mimicVM.

The command list is `docs/monitor-commands.md` and `man mimic-supermon`.

## PIA panel

`--Panel [ADDR]` maps a Binary Systems, Inc. (BSI) PIA board. `ADDR` defaults to `$8400`. `--Votrax` and `--OKI` map that same board with a speech chip.

SuperMon `pia` paints the panel. Input bits are switches. Output bits are red LEDs. The ACIA display line sits under the ports. SuperMon `?` help describes the panel without naming BSI or GIGI.

The paint uses the SuperMon ANSI set, so it runs on Mac Terminal, xterm, and a VK100 GIGI. On Mac Terminal or xterm, click a switch or press F1-F8. A GIGI panel does not enable mouse tracking. On a GIGI, use PF1-PF4, the digits 1-8, Tab, A for ACK, and Q to return to SuperMon.

`mimicVM-tiny` has no `--Panel`.

## Disks

Disk layouts are in `docs/disk-formats.md` and `man mimic-disk`. CoCo uses RS-DOS `.dsk` images. Dragon uses DragonDOS. APF uses APD images. EXORciser uses MDOS images or a host directory.
