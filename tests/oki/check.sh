#!/bin/sh
# OKI MSM5205 digitized playback. This is not the Votrax phoneme board.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MV="${1:-$ROOT/mimic/bin/mimicVM}"
MIMIC="${2:-$ROOT/mimic/bin/mimic}"
WORK="$(mktemp -d /tmp/mimic-oki-XXXX)"
trap 'rm -rf "$WORK"; kill $(jobs -p) 2>/dev/null || true' EXIT
LEGACY="${LEGACY_SCADA:-$HOME/Legacy_SCADA}"

echo "mimicVM help names OKI digitized playback"
"$MV" -h 2>"$WORK/help.err" || true
grep -q -- "--OKI" "$WORK/help.err"
grep -q "MSM5205" "$WORK/help.err"

echo "mimic help names OKI"
"$MIMIC" -h >"$WORK/mimic.help"
grep -q -- "--OKI" "$WORK/mimic.help"

echo "MSM5205 handshake at 8400"
python3 - "$WORK/oki8400.s19" << 'PY'
import sys
def s1(addr, data):
    payload = bytes([len(data)+3, addr>>8, addr & 0xFF]) + data
    return "S1" + payload.hex().upper() + f"{((~sum(payload)) & 0xFF):02X}\n"
# Mikul Real Voice: data $8408, strobe $840A bit 3, busy $840A bit 7.
code = bytes([
    0x7F,0x84,0x0A,
    0x86,0xFF, 0xB7,0x84,0x08,
    0x86,0x34, 0xB7,0x84,0x0A,
    0x86,0x5A, 0xB7,0x84,0x08,
    0xB6,0x84,0x0A, 0x8A,0x08, 0xB7,0x84,0x0A,
    0x84,0xF7, 0xB7,0x84,0x0A,
    0xB6,0x84,0x08,
    0xB6,0x84,0x0A, 0x2A,0xFB,
    0x7F,0xFF,0x01,
])
open(sys.argv[1], "w").write(s1(0x1000, code) + s1(0xFFFE, bytes([0x10,0x00])))
PY
"$MV" -c 6809 --OKI "$WORK/oki8400.s19" >"$WORK/oki.out" 2>"$WORK/oki.err"
grep -q "OKI 5A" "$WORK/oki.err"

echo "MSM5205 handshake at 1280, 2115 strobe"
python3 - "$WORK/oki1280.s19" << 'PY'
import sys
def s1(addr, data):
    payload = bytes([len(data)+3, addr>>8, addr & 0xFF]) + data
    return "S1" + payload.hex().upper() + f"{((~sum(payload)) & 0xFF):02X}\n"
# WINTEK 2115: data $1300, strobe $1302 bit 3, busy $1303 bit 7.
code = bytes([
    0x7F,0x13,0x02,
    0x86,0xFF, 0xB7,0x13,0x00,
    0x86,0x34, 0xB7,0x13,0x02,
    0x7F,0x13,0x03,
    0x86,0xFF, 0xB7,0x13,0x01,
    0x86,0x3C, 0xB7,0x13,0x03,
    0x86,0xA5, 0xB7,0x13,0x00,
    0xB6,0x13,0x02, 0x8A,0x08, 0xB7,0x13,0x02,
    0x84,0xF7, 0xB7,0x13,0x02,
    0xB6,0x13,0x00,
    0xB6,0x13,0x01,
    0xB6,0x13,0x03, 0x2A,0xFB,
    0x7F,0xFF,0x01,
])
open(sys.argv[1], "w").write(s1(0x1000, code) + s1(0xFFFE, bytes([0x10,0x00])))
PY
"$MV" -c 6809 --OKI 1280 "$WORK/oki1280.s19" >"$WORK/oki.out" 2>"$WORK/oki.err"
grep -q "OKI A5" "$WORK/oki.err"

echo "MSM5205 handshake at 1280, 2342 strobe"
python3 - "$WORK/oki2342.s19" << 'PY'
import sys
def s1(addr, data):
    payload = bytes([len(data)+3, addr>>8, addr & 0xFF]) + data
    return "S1" + payload.hex().upper() + f"{((~sum(payload)) & 0xFF):02X}\n"
# 2342 RealVox: data $1281, strobe $1301 bit 6, busy $1303 bit 7.
code = bytes([
    0x7F,0x12,0x83,
    0x86,0xFF, 0xB7,0x12,0x81,
    0x86,0x3C, 0xB7,0x12,0x83,
    0x7F,0x13,0x03,
    0x86,0xFF, 0xB7,0x13,0x01,
    0x86,0x3C, 0xB7,0x13,0x03,
    0x86,0x3C, 0xB7,0x12,0x81,
    0xB6,0x13,0x01, 0x8A,0x40, 0xB7,0x13,0x01,
    0x84,0xBF, 0xB7,0x13,0x01,
    0xB6,0x13,0x01,
    0xB6,0x13,0x03, 0x2A,0xFB,
    0x7F,0xFF,0x01,
])
open(sys.argv[1], "w").write(s1(0x1000, code) + s1(0xFFFE, bytes([0x10,0x00])))
PY
"$MV" -c 6809 --OKI 1280 "$WORK/oki2342.s19" >"$WORK/oki.out" 2>"$WORK/oki.err"
grep -q "OKI 3C" "$WORK/oki.err"

if [ -f "$LEGACY/2115/2115.hex" ]; then
    echo "job 2115 resets the MSM5205"
    python3 - "$MV" "$LEGACY/2115/2115.hex" "$WORK/2115.err" << 'PY'
import subprocess, sys
mv, image, errpath = sys.argv[1:4]
proc = subprocess.Popen(
    [mv, "-c", "6809", "--OKI", "1280", image],
    stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
try:
    _, err = proc.communicate(timeout=2)
except subprocess.TimeoutExpired:
    proc.kill()
    _, err = proc.communicate()
open(errpath, "w").write(err)
if "OKI reset" not in err:
    sys.stderr.write(err)
    sys.exit("2115 did not reset the MSM5205")
PY
else
    echo "skip 2115; $LEGACY/2115/2115.hex is missing"
fi

echo "oki checks passed"
