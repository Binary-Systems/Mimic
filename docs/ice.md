# mimicVM ICE

Installed reference: `man mimicVM`, `man mimic`, `man mimic-ice`.

`mimicVM` is the virtual machine. It is not `mimic-cc09` and it does not call `xc9`. A process runs `6800`, `6809`, or `6309`. The default is a `6309` starting in 6809 emulation mode. `--EXORterm` defaults to a 6800 core. `mimic` is the SuperMon interface. A standalone `mimicVM` advertises `/tmp/mimic-vm-<pid>.sock`. Bare `mimic` attaches to those running processes. If none are running, `mimic` starts one `mimicVM`.

```
mimicVM [-c 6800|6809|6309] [--ice stdio|unix:PATH|tcp:PORT] [-a ADDR] [-l file]
   [--acia ADDR[=term|unix:PATH|tcp:PORT]] [--pia ADDR] [--EXORciser] [--EXORterm]
   [--CoCo] [--CoCo1] [--CoCo2] [--CoCo3] [--Dragon] [--APF] [--Votrax [ADDR]] [--OKI [ADDR]] [--Panel [ADDR]] [--name NAME] [--roms DIR] [--disk PATH] [--EXORdisk [PATH]] [file]
```

With no `--ice`, `mimicVM` loads the file and runs from the reset vector at `FFFE`, or from `-a`. Exit status is 0 on a clean halt or the byte written to `$FF01`, 2 on an illegal opcode or an unhandled vector, and 1 on a usage or load error. A write to `$FF00` is one byte on stdout unless ICE owns stdio.

A shebang skips the `#!` line, loads the rest as S-record, Intel HEX, or raw binary, and runs at the reset vector:

```
#!/usr/bin/env mimicVM
```

## Framing

The same frame is used on stdio, a UNIX socket, and TCP. Multi-byte fields are big-endian. The request has no status byte. The reply has one.

Request: `u8 cmd, u16 addr, u16 length, u8 payload[length]`

Reply: `u8 cmd, u8 status, u16 addr, u16 length, u8 payload[length]`

Memory length is 1..256. A memory read still sends `length` payload bytes; the slave ignores them and returns `length` bytes. Register text is ASCII `NAME=hex` separated by spaces. 6800 names are `A B X SP PC CC`. 6809 and 6309 names are `PC CC D X Y U S DP E F V MD`. `SP` is the stack pointer. Unread 6309 `E`, `F`, `V`, and `MD` may be dashes.

| cmd | value | payload |
| --- | --- | --- |
| MEM_R | 1 | length is the byte count |
| MEM_W | 2 | bytes to store |
| REG_R | 3 | empty |
| REG_W | 4 | register text |
| BRK_SET | 5 | address in the header |
| BRK_CLR | 6 | address, or one byte `FF` to clear all |
| STEP | 7 | count is the address field |
| GO | 8 | runs until halt, breakpoint, or HALT |
| HALT | 9 | stops a GO |
| RESET | 10 | loads `FFFE` |
| LOAD | 11 | bytes, same as MEM_W |
| TARGETS | 12 | empty; reply lists `n cpu name` lines |
| SELECT | 13 | target index in the address field |
| ADD | 14 | unused; SuperMon starts another mimicVM process |
| KILL | 15 | empty; the slave exits |
| NAME | 16 | alphanumeric instance name |
| PANEL | 17 | BSI PIA snapshot, pin set, CA1 pulse, or ACIA capture |
| IRQ | 18 | address 0 IRQ, 1 FIRQ, 2 NMI |

Status is `OK` 0, `ERR` 1, `HALTED` 2, or `BREAK` 3.

During GO the slave checks the same stream every 256 instructions. `HALT` stops it. `MEM_R` and `PANEL` are answered and execution continues. Any other command is answered with `ERR` and execution continues. `STEP` still checks the stream on every instruction.

## Monitor

Mimic SuperMon is the ICE master:

```
mimic
mimic -c 6809
mimic --EXORciser --EXORterm
mimic --EXORciser --EXORterm --EXORdisk
mimic --CoCo
mimic --Dragon
mimic --APF
mimic --go --CoCo
EXOR
CoCo
Dragon
APF
mimic --CoCo --Dragon --APF
mimic -c 6809 --Votrax
mimicVM -c 6809 --Votrax
mimic -c 6809 --OKI
mimicVM -c 6809 --OKI
mimic -c 6809 --Panel
mimicVM -c 6809 --Panel
mimic --ice unix:PATH -c 6809 -i
mimicVM --ice unix:PATH -c 6809 [file]
```

Each `mimicVM` is one process with one core. SuperMon talks to those processes over ICE. `vm` lists attached instances. The command is case-insensitive. `vm name` or `vm n` selects one. `vm +` starts another mimicVM process and attaches it. `vm name NAME` renames the current instance. `vm kill [name]` stops one. `mimicVM` can also start by itself from the shell with the same machine options. `EXOR` starts EXORciser, EXORdisk, and an EXORterm glass as mimicVM processes, with no `mimic` process. `CoCo`, `Dragon`, and `APF` start those complete systems the same way and run them. A later bare `mimic` finds the advertised `/tmp/mimic-vm-<pid>.sock` sockets and attaches SuperMon. Stale sockets whose process is gone are removed. A mimicVM that already has a SuperMon attached is left running and is skipped. `--go` still runs machines that `mimic` itself started. `--EXORciser`, `--EXORterm`, `--CoCo`, `--Dragon`, and `--APF` name those instances automatically. `--CoCo` names that instance `CoCo3`. `--CoCo1`, `--CoCo2`, and `--CoCo3` name `CoCo1`, `CoCo2`, and `CoCo3`. `--EXORterm` defaults to a 6800 core, including when `-c` names another CPU. `--EXORciser --EXORterm` starts two mimicVM processes and connects the EXORciser ACIA at `$FCF4` to the EXORterm ACIA at `$EF00` over a UNIX socket. Bytes written to one ACIA arrive as receive data on the other. An interactive EXORterm opens its own 80×24 glass. SuperMon stays on the host terminal. Keys and paste come from that glass. The Mac Delete key and the Linux BackSpace and Delete keys are the machine backspace: left arrow on CoCo and Dragon, RUBOUT on APF, and DEL on EXORterm. Control-C is BREAK on CoCo, Dragon, and APF, and a serial BREAK on EXORterm so MDOS can stop a running program. On Linux, Control-Shift-C copies. The Mac green button, or Control-Command-F, puts the glass in full screen. The picture scales and keeps its aspect ratio. On Linux, F11 does the same. EXORciser output appears on the EXORterm screen at `$E080`. A cell with bit 7 set is a Field Attribute Code. `$E8` is SET NON-DISPLAY: that cell and the rest of the line stay blank. Drag across the glass to select text. Releasing the drag copies it. Double-click selects a word. Triple-click selects a line. Shift-click extends the selection. Edit → Copy, or Command-C, copies the selection, or the whole screen when nothing is selected. Edit → Paste, or Command-V, types the clipboard on the EXORterm keyboard. Right-click offers Cut, Copy, and Paste. Cut copies the same screen text; the glass has no caret to delete. On Linux, releasing the drag owns PRIMARY and CLIPBOARD, and middle-click or paste types that text. `MIMIC_GLASS=0` keeps the older host-terminal paint and stdin keyboard, which the headless tests use. Machine CPUs default to 16 MHz so the host is not pegged. `MIMIC_MHZ=0` runs uncapped. `MIMIC_MHZ=1` is about the original machine speed. The glass still draws the 6847 or EXORterm picture at 60 Hz. `--Votrax [ADDR]` adds a Votrax Speech-PAC on a 6821 PIA. `ADDR` is the PIA base and defaults to `$8400`. A WINTEK C0012 image uses `--Votrax 1280`. Phoneme codes sit on port B at `ADDR+1`. Firmware writes the 6-bit phoneme, pulses STB on PB6, and waits for A/R on the port B control register. Each spoken phoneme is named on stderr. Binary Systems job 1873 uses `$8400`. Job 2191 `2191.hex` uses `$1280`. A 4K PROM at `$D000` or a 2K PROM at `$E800` is mirrored into the reset page when `$FFFE` is empty. `--OKI [ADDR]` adds an OKI MSM5205 Real Voice board. That board plays digitized samples. It does not take Votrax phonemes. `ADDR` defaults to `$8400`. Job 2115 and job 2342 use `--OKI 1280`. Firmware writes a sample byte, pulses the board strobe, and waits for busy. Each accepted sample is printed on stderr as `OKI` and a hex byte. `--Panel [ADDR]` maps the same BSI PIA board without a speech chip. SuperMon `pia` paints that board: input bits are switches, output bits are red LEDs, and the ACIA display line sits under the ports. The paint uses the SuperMon ANSI set, so it runs on Mac Terminal, xterm, and a GIGI. On a GIGI the panel takes PF1-PF4 and the digits 1-8. Mouse clicks are for Mac Terminal and xterm. `--CoCo` starts a Color Computer 3 named `CoCo3`. `--CoCo3` starts the same machine. `--CoCo1` starts a 64K Color Computer 1 with Color BASIC 1.2 and the SAM. `--CoCo2` starts a 64K Color Computer 2 with Color BASIC 1.4 and lowercase. `--Coco`, `--Coco1`, `--Coco2`, and `--Coco3` are accepted as the same options. CoCo and Dragon use the default 6309 in 6809 mode unless `-c 6809` is given. `--CoCo`, `--Dragon`, and `--APF` each open their own glass. A CoCo 1 or CoCo 2 glass is 32×16. A `--CoCo` or `--CoCo3` glass title is `CoCo3`. A CoCo 3 starts in that compatible mode. `WIDTH 40` selects GIME 40-column text, and `WIDTH 80` selects GIME 80-column text. Caps Lock, or a host NUL, is SHIFT-0. CoCo 2 and CoCo 3 then store lowercase letters as `$01`–`$1A`. Each CoCo start connects a disk drive. The Mac glass puts the machine logo in the window bar and uses the square icon in the Dock. Clicking that logo and dragging moves the window. A CoCo 1 glass uses the 64KB COLOR COMPUTER nameplate and an icon with TANDY and the color bars at the top, then COLOR COMPUTER 1. A CoCo 2 glass uses the 64KB COLOR COMPUTER 2 nameplate and the same icon layout with COLOR COMPUTER 2. A CoCo 3 glass, including `--CoCo`, uses the 512K COLOR COMPUTER 3 nameplate and the same icon layout with COLOR COMPUTER 3. The Dragon icon puts the multi-colored DRAGON word above the dragon mark. Linux sets the window icon and `StartupWMClass`. `scripts/install-macos-apps.sh` installs clickable `EXOR`, `CoCo`, `Dragon`, and `APF` apps. `scripts/install-linux-desktop.sh` installs the same launchers for MATE and Cairo Dock, including Commodore OS Vision. CoCo 3 has the GIME, 512K RAM, Super Extended Color BASIC 2.0, and Disk BASIC 2.1. CoCo 2 uses the MC6847T1 character ROM. CoCo 1 uses the MC6847 character ROM. Dragon is a Dragon 64 with the 1982 32K BASIC ROM, the 1983 64K BASIC ROM, and the MC6847 character ROM. APF uses the S68047 character ROM. Those dumps load from `~/.mimic/roms/vdg`. The glass draws the 6847 256×192 display, including semigraphics-4 cells. Color BASIC and Dragon BASIC show the cursor as a solid block that changes color. CoCo and Dragon SHIFT is PIA0 column 7 row 6. APF SHIFT is PIA1 line 6 bit 0. Host and glass shifted characters press SHIFT with the base key. APF Imagination Machine shows the boot menu first; pad key `1` starts BASIC, then the keyboard types on that glass. APF loads R.L. Recker Extended BASIC when `~/.mimic/roms/apf/ebasic` is present, maps 24K RAM at `$A000`–`$FFF7`, and attaches the FI-100 WD1771-family controller at `$6500`–`$6503` with drive latch `$6600`. `--disk PATH` mounts an APD image. With no `--disk`, APF copies `~/.mimic/roms/apf/disk/CHIP8-I.APD` when that sample is cached. APD images are 32 or 34 tracks, 8 sectors of 256 bytes. BASIC `DIR`, `RUN "file"`, `SAVE "file"`, and `INIT` use that drive. CoCo Disk BASIC uses a WD1793 at `$FF48`–`$FF4B` and latch `$FF40`. DragonDOS uses a WD2797 at `$FF40`–`$FF43` and latch `$FF48`. Each CoCo start connects a disk drive. `--disk PATH` also mounts a CoCo or Dragon `.dsk`. With no `--disk`, CoCo copies the cached `158K-RS.DSK` when it is present, or mounts a private blank. Drag to select glass text, release to copy, Command-C copies, and Command-V types the clipboard on every machine glass. Closing the glass, Command-W, or Quit dismisses that window and stops the mimicVM. When that fallback paints a terminal, each row is addressed at column 1 and ended with CR LF. `--EXORdisk [PATH]` attaches that EXORdisk image or host directory, starts the machines, and boots MDOS. 6809 EXBUG receives `MDOS`. 6800 EXBUG receives `MAID` and `E800;G`. `--disk PATH` attaches the same drive and leaves the EXBUG command to the operator. `tests/exorterm/check.sh` boots that pair, types on the EXORterm, and checks the screen.

`tcp:PORT` listens on all interfaces in the slave and connects to `127.0.0.1` from the master. `tcp:HOST:PORT` connects to that host. Inspect and execution commands (`m`, `:`, `r`, `;`, `g`, `j`, `S`, `B`, `BC`) use this stream while the master is attached.

## Size

`make -C mimic mimicVM-size` checks the stripped single-CPU `mimicVM-tiny` binary. `size` text+data is at most 32768. That build is one CPU and has no host monitor. The installed `mimicVM` includes the 6800 core as well.
