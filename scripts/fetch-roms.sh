#!/bin/sh
# Fetch copyrighted machine ROMs into ~/.mimic/roms. Nothing here is committed.
set -e
CACHE="${MIMIC_ROMS:-$HOME/.mimic/roms}"
mkdir -p "$CACHE/exorciser" "$CACHE/exorterm" "$CACHE/coco" "$CACHE/dragon" "$CACHE/disk" "$CACHE/apf" "$CACHE/vdg"
TMP="$(mktemp -d /tmp/mimic-roms-XXXX)"
trap 'rm -rf "$TMP"' EXIT

curl -fsSL -o "$TMP/exorsim.tar.gz" "https://codeload.github.com/jhallen/exorsim/tar.gz/refs/heads/master"
tar -xzf "$TMP/exorsim.tar.gz" -C "$TMP" \
  exorsim-master/exorsim/exbug.bin \
  exorsim-master/exorsim/exbug09.bin \
  exorsim-master/exorsim/exbug-1.2.bin \
  exorsim-master/exorsim/mdos.dsk \
  exorsim-master/exorsim/mdos09.dsk \
  exorsim-master/exorsim/dblank.dsk
cp "$TMP/exorsim-master/exorsim/exbug.bin" \
   "$TMP/exorsim-master/exorsim/exbug09.bin" \
   "$TMP/exorsim-master/exorsim/exbug-1.2.bin" \
   "$CACHE/exorciser/"
cp "$TMP/exorsim-master/exorsim/mdos.dsk" \
   "$TMP/exorsim-master/exorsim/mdos09.dsk" \
   "$TMP/exorsim-master/exorsim/dblank.dsk" \
   "$CACHE/disk/"

curl -fsSL -o "$CACHE/exorterm/EXORterm155-Firmware.zip" \
  "https://bitsavers.trailing-edge.com/pdf/motorola/terminal/EXORterm_155/EXORterm155-Firmware.zip"
unzip -o -d "$CACHE/exorterm" "$CACHE/exorterm/EXORterm155-Firmware.zip" >/dev/null

for f in bas10.rom bas11.rom bas12.rom bas13.rom bas14.rom extbas10.rom extbas11.rom coco3.rom; do
  curl -fsSL -o "$CACHE/coco/$f" "https://colorcomputerarchive.com/repo/ROMs/XRoar/CoCo/BASIC_OS/$f"
done
for f in disk10.rom disk11.rom fd502.rom; do
  curl -fsSL -o "$CACHE/coco/$f" "https://colorcomputerarchive.com/repo/ROMs/XRoar/CoCo/DOS/$f"
done
curl -fsSL -o "$CACHE/coco/DISK21.ROM" \
  "https://colorcomputerarchive.com/repo/ROMs/Color%20Computer%20Disk%20BASIC%202.1/MESS/DISK21.ROM"
for f in d32.rom d64rom1.rom d64rom2.rom d200rom1.rom d200rom2.rom; do
  curl -fsSL -o "$CACHE/dragon/$f" "https://colorcomputerarchive.com/repo/ROMs/XRoar/Dragon/BASIC_OS/$f"
done
for f in ddos10.rom ddos11c.rom ddos12a.rom ddos40.rom ddos42.rom; do
  curl -fsSL -o "$CACHE/dragon/$f" "https://colorcomputerarchive.com/repo/ROMs/XRoar/Dragon/DOS/$f"
done
mkdir -p "$CACHE/coco/disk" "$CACHE/dragon/disk"
curl -fsSL -o "$CACHE/coco/disk/158K-RS.DSK" \
  "https://colorcomputerarchive.com/repo/Disks/Blank%20disks/JVC/158K-RS.DSK"
python3 - "$CACHE/dragon/disk/blank.dsk" << 'PY'
import sys
img = bytearray([0xE5]) * 184320
bam = (20 * 18) * 256
img[bam:bam + 512] = bytes(512)
img[bam:bam + 90] = bytes([0xFF]) * 90
for lsn in range(16 * 18, 17 * 18):
    img[bam + lsn // 8] &= ~(1 << (lsn % 8)) & 0xFF
for lsn in range(20 * 18, 21 * 18):
    img[bam + lsn // 8] &= ~(1 << (lsn % 8)) & 0xFF
img[bam + 0xFC] = 40
img[bam + 0xFD] = 18
img[bam + 0xFE] = (~40) & 0xFF
img[bam + 0xFF] = (~18) & 0xFF
dir_off = (20 * 18 + 2) * 256
img[dir_off:dir_off + 16 * 256] = bytes(16 * 256)
for i in range(16 * 10):
    img[dir_off + i * 25] = 0x89
img[(16 * 18) * 256:(17 * 18) * 256] = img[(20 * 18) * 256:(21 * 18) * 256]
open(sys.argv[1], "wb").write(img)
PY
curl -fsSL -o "$TMP/mc6847.zip" "https://colorcomputerarchive.com/repo/ROMs/MAME-MESS/mc6847.zip"
curl -fsSL -o "$TMP/mc6847t1.zip" "https://colorcomputerarchive.com/repo/ROMs/MAME-MESS/mc6847t1.zip"
curl -fsSL -o "$TMP/s68047.zip" "https://colorcomputerarchive.com/repo/ROMs/MAME-MESS/s68047.zip"
unzip -o -d "$CACHE/vdg" "$TMP/mc6847.zip" >/dev/null
unzip -o -d "$CACHE/vdg" "$TMP/mc6847t1.zip" >/dev/null
unzip -o -d "$CACHE/vdg" "$TMP/s68047.zip" >/dev/null

curl -fsSL -o "$TMP/apfm1000.zip" "https://archive.org/download/mame-0.221-roms-merged/apfm1000.zip"
unzip -o -d "$CACHE/apf" "$TMP/apfm1000.zip" apf_4000.rom >/dev/null
curl -fsSL -o "$TMP/apfm1000-sl.zip" "https://archive.org/download/MAME_0.202_Software_List_ROMs_merged/apfm1000.zip"
unzip -o -d "$TMP/apf-sl" "$TMP/apfm1000-sl.zip" >/dev/null
unzip -o -d "$CACHE/apf" "$TMP/apf-sl/apfm1000/basic.zip" >/dev/null
mkdir -p "$CACHE/apf/ebasic" "$CACHE/apf/disk"
if [ -f "$TMP/apf-sl/apfm1000/ebasic.zip" ]; then
  unzip -o -d "$CACHE/apf/ebasic" "$TMP/apf-sl/apfm1000/ebasic.zip" >/dev/null
fi

echo "ROM cache: $CACHE"
find "$CACHE" -type f | sort
