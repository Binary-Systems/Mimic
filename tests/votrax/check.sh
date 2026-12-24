#!/bin/sh
# Votrax Speech-PAC handshake, plus Binary Systems jobs 2191 and 1873
# when those hex images are present.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MV="${1:-$ROOT/mimic/bin/mimicVM}"
MIMIC="${2:-$ROOT/mimic/bin/mimic}"
WORK="$(mktemp -d /tmp/mimic-votrax-XXXX)"
trap 'rm -rf "$WORK"; kill $(jobs -p) 2>/dev/null || true' EXIT
LEGACY="${LEGACY_SCADA:-$HOME/Legacy_SCADA}"

echo "mimicVM help names Votrax phonemes"
"$MV" -h 2>"$WORK/help.err" || true
grep -q -- "--Votrax" "$WORK/help.err"
grep -q "Phonemes" "$WORK/help.err"

echo "mimic help names Votrax"
"$MIMIC" -h >"$WORK/mimic.help"
grep -q -- "--Votrax" "$WORK/mimic.help"

echo "Speech-PAC handshake at 8400"
python3 - "$WORK/vox.s19" << 'PY'
import sys
def s1(addr, data):
    payload = bytes([len(data)+3, addr>>8, addr & 0xFF]) + data
    return "S1" + payload.hex().upper() + f"{((~sum(payload)) & 0xFF):02X}\n"
# PIA1B DDR out, CR $3E, speak EH3, wait A/R, halt.
code = bytes([
    0x7F,0x84,0x03,
    0x86,0xFF, 0xB7,0x84,0x01,
    0x86,0x3E, 0xB7,0x84,0x03,
    0x86,0x00, 0xB7,0x84,0x01,
    0x8A,0x40, 0xB7,0x84,0x01,
    0x84,0xBF, 0xB7,0x84,0x01,
    0xB6,0x84,0x03, 0x2A,0xFB,
    0x7F,0xFF,0x01,
])
open(sys.argv[1], "w").write(s1(0x1000, code) + s1(0xFFFE, bytes([0x10,0x00])))
PY
"$MV" -c 6809 --Votrax "$WORK/vox.s19" >"$WORK/vox.out" 2>"$WORK/vox.err"
grep -q "Votrax EH3" "$WORK/vox.err"

run_legacy() {
    image="$1"
    addr="$2"
    want="$3"
    seconds="$4"
    python3 - "$MV" "$image" "$addr" "$want" "$seconds" "$WORK/legacy.err" << 'PY'
import subprocess, sys
mv, image, addr, want, seconds, errpath = sys.argv[1:7]
proc = subprocess.Popen(
    [mv, "-c", "6809", "--Votrax", addr, image],
    stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
try:
    _, err = proc.communicate(timeout=float(seconds))
except subprocess.TimeoutExpired:
    proc.kill()
    _, err = proc.communicate()
open(errpath, "w").write(err)
if want not in err:
    sys.stderr.write(err)
    sys.exit("missing %s from %s" % (want, image))
print(want)
PY
}

if [ -f "$LEGACY/2191/2191.hex" ]; then
    echo "job 2191 speaks WELL on the WINTEK Speech-PAC"
    run_legacy "$LEGACY/2191/2191.hex" 1280 "Votrax W" 4
else
    echo "skip 2191; $LEGACY/2191/2191.hex is missing"
fi

if [ -f "$LEGACY/1873/1873.HEX" ]; then
    echo "job 1873 reaches the Speech-PAC"
    run_legacy "$LEGACY/1873/1873.HEX" 8400 "Votrax STOP" 2
else
    echo "skip 1873; $LEGACY/1873/1873.HEX is missing"
fi

echo "votrax checks passed"
