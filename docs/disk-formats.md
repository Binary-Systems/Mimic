# Disk formats

Installed reference: `man mimic-disk`.

Mimic keeps disk images out of the git tree. Cached images live under `~/.mimic/roms`.

## EXORciser MDOS

MDOS uses 128-byte sectors. A single-sided volume is 77 tracks of 26 sectors, 2002 sectors. A double-sided volume is 4004 sectors. Directory sectors are 3 through 22. Boot sectors are 23 and 24. `--EXORdisk` and `--disk` attach that image or a host directory. The EXORciser firmware calls are intercepted in software. There is no WD1771 on that path.

## CoCo Disk BASIC

A standard RS-DOS image is 35 tracks, 18 sectors of 256 bytes, 161280 bytes. Track 17 holds the FAT and directory. Track 17 sector 2 is the FAT. Sectors 3 through 11 hold 32-byte directory entries. Other tracks split into 9-sector granules of 2304 bytes. The controller is a WD1793 or WD1773. The write-only latch is `$FF40`. FDC registers are `$FF48`–`$FF4B`. `$FF40` bit 7 enables HALT from DRQ. INTRQ raises NMI. Each CoCo start connects a disk drive. `--disk PATH` mounts a `.dsk`. With no `--disk`, CoCo copies the cached `158K-RS.DSK` blank when it is present, or mounts a private blank. Disk BASIC `DIR`, `SAVE`, `LOAD`, and `DSKINI` use that drive. CoCo 1 loads Disk BASIC 1.0. CoCo 2 loads Disk BASIC 1.1. CoCo 3 loads Disk BASIC 2.1 from `DISK21.ROM` in the cartridge window when the GIME maps external ROM at `$C000`.

## DragonDOS

A standard DragonDOS image is 40 tracks, 18 sectors of 256 bytes, 184320 bytes. The directory is on track 20. Track 20 sectors 1 and 2 hold the free-sector bitmap. Sectors 3 through 18 hold 25-byte directory entries. An empty directory entry starts with flag `$89`. Track 16 holds the backup directory and is marked used in the bitmap. Geometry bytes at offsets `$FC`–`$FF` of track 20 sector 1 store tracks, sectors per track, and their one's complements. The controller is a WD2797. FDC registers are `$FF40`–`$FF43`. The drive latch is `$FF48`. `$FF48` bit 5 enables NMI from INTRQ. DRQ pulses CART on PIA1 CB1. The DragonDOS ROM occupies cartridge space `$C000`–`$DFFF`. Mimic loads `ddos42.rom` when it is cached, otherwise an earlier DragonDOS dump. `--disk PATH` mounts a `.dsk`. With no `--disk`, Dragon mounts a private formatted blank. DragonDOS `DIR`, `SAVE`, and `LOAD` use that drive. Dragon 64 `EXEC` still enters 64K mode and overlays the cartridge window.

## APF FI-100

The FI-100 is the Imagination Machine minifloppy cartridge. Mimic maps a WD1771-family controller at `$6500`–`$6503` and the drive latch at `$6600`. Serial status sits at `$6400`–`$6401`. APF BASIC inverts command, status, track, and sector bytes on that bus. Sector data stays logical.

An APD image is a raw sector dump. Public samples are 65536 bytes, 32 tracks, or 69632 bytes, 34 tracks. Each track has 8 sectors of 256 bytes. Sector numbers start at 1. Track 0 sector 1 holds a 32-byte allocation bitmap. Directory entries are 16 bytes: an 8-byte space-padded name, track, sector, and a type letter. Type `S` is a BASIC program. Type `I` is a data file. `DIR` prints the names from track 0 sector 2 onward.

`--APF --disk PATH` mounts an APD. With no `--disk`, APF copies the cached `CHIP8-I.APD` sample when it is present. BASIC `INIT` formats the mounted image. `SAVE`, `RUN "file"`, `DIR`, `OPEN`, and `CLOSE` use the same drive.
