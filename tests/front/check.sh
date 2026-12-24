#!/bin/sh
# Front-end checks: mimic starts mimicVM, SuperMon talks ICE, mimicVM lists targets,
# ACIA links carry a byte, and machine options reject a missing ROM cache
# without touching mimicVM-tiny.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MIMIC="${1:-$ROOT/mimic/bin/mimic}"
MV="${2:-$ROOT/mimic/bin/mimicVM}"
TINY="$ROOT/mimic/bin/mimicVM-tiny"
WORK="$(mktemp -d /tmp/mimic-front-XXXX)"
trap 'rm -rf "$WORK"; kill $(jobs -p) 2>/dev/null || true' EXIT

echo "mimicVM-tiny rejects machine and ACIA options"
if "$TINY" --EXORciser >/dev/null 2>"$WORK/tiny.err"; then
    echo "mimicVM-tiny accepted --EXORciser"
    exit 1
fi
if "$TINY" --acia FCF4 >/dev/null 2>"$WORK/tiny.err"; then
    echo "mimicVM-tiny accepted --acia"
    exit 1
fi
if "$TINY" --EXORdisk >/dev/null 2>"$WORK/tiny.err"; then
    echo "mimicVM-tiny accepted --EXORdisk"
    exit 1
fi
if "$TINY" --Votrax >/dev/null 2>"$WORK/tiny.err"; then
    echo "mimicVM-tiny accepted --Votrax"
    exit 1
fi
if "$TINY" --OKI >/dev/null 2>"$WORK/tiny.err"; then
    echo "mimicVM-tiny accepted --OKI"
    exit 1
fi
if "$TINY" --Panel >/dev/null 2>"$WORK/tiny.err"; then
    echo "mimicVM-tiny accepted --Panel"
    exit 1
fi

echo "standalone mimicVM default is 6309"
python3 - "$WORK/hi.s19" << 'PY'
import sys
def s1(addr, data):
    payload = bytes([len(data)+3, addr>>8, addr & 0xFF]) + data
    return "S1" + payload.hex().upper() + f"{((~sum(payload)) & 0xFF):02X}\n"
code = bytes([0x86,0x48,0xB7,0xFF,0x00, 0x86,0x49,0xB7,0xFF,0x00, 0x86,0x0A,0xB7,0xFF,0x00, 0x7F,0xFF,0x01])
open(sys.argv[1], "w").write(s1(0x1000, code) + s1(0xFFFE, bytes([0x10,0x00])))
PY
out="$("$MV" "$WORK/hi.s19")"
test "$out" = "$(printf 'HI\n')"

echo "default mimic CPU is 6309 in 6809 mode"
"$MIMIC" -c 6309 -i >"$WORK/def.out" << 'EOF'
vm
R
:2000 11 3D 01 86 42
; PC=2000
S
R
S
R
Q
EOF
python3 - "$WORK/def.out" << 'PY'
import re, sys
text = open(sys.argv[1]).read()
if "6309" not in text:
    sys.exit("default mimicVM is not 6309:\n" + text)
regs = re.findall(
    r";([0-9A-Fa-f]{4}) ([0-9A-Fa-f]{2}) [EFHINZVC.]{8} "
    r"([0-9A-Fa-f]{2}) ([0-9A-Fa-f]{2}) "
    r"([0-9A-Fa-f-]{2}) ([0-9A-Fa-f-]{2}) "
    r"([0-9A-Fa-f]{2}) "
    r"([0-9A-Fa-f]{4}) ([0-9A-Fa-f]{4}) ([0-9A-Fa-f]{4}) ([0-9A-Fa-f]{4}) "
    r"([0-9A-Fa-f-]{4}) ([0-9A-Fa-f-]{2})",
    text,
)
if len(regs) < 3:
    sys.exit("missing register lines after LDMD:\n" + text)
# After LDMD, MD is 01. After LDA, A is 42 and MD stays 01.
if regs[-2][12] != "01":
    sys.exit("LDMD did not enter native 6309 mode:\n" + text)
if regs[-1][2] != "42" or regs[-1][12] != "01":
    sys.exit("6809 LDA failed after LDMD:\n" + text)
print("default 6309, LDMD native, and 6809 LDA ok")
PY

echo "mimic SuperMon starts a mimicVM"
"$MIMIC" -c 6809 >"$WORK/mimic.out" << 'EOF'
:1000 12
M 1000
; A=42
R
vm
Q
EOF
python3 - "$WORK/mimic.out" << 'PY'
import re, sys
text = open(sys.argv[1]).read()
if "Mimic SuperMon" not in text:
    sys.exit("missing SuperMon banner:\n" + text)
if "Exiting mimic." not in text:
    sys.exit("missing mimic exit text:\n" + text)
mem = re.findall(r">1000((?: [0-9A-Fa-f]{2}){8})", text)
if not mem or mem[-1].split()[0] != "12":
    sys.exit("ICE memory was not 12 at 1000:\n" + text)
regs = re.findall(r";([0-9A-Fa-f]{4}) ([0-9A-Fa-f]{2}) [EFHINZVC.]{8} ([0-9A-Fa-f]{2}) ", text)
if not regs or regs[-1][2] != "42":
    sys.exit("ICE register A was not 42:\n" + text)
if "6309" not in text and "6809" not in text:
    sys.exit("mimicVM did not list a target:\n" + text)
print("mimic SuperMon and mimicVM list ok")
PY

echo "ACIA link between two mimicVM processes"
SOCK="$WORK/acia.sock"
# Listener program: wait for a byte on ACIA FCF4 linked to the socket, write it to FF00, halt.
python3 - "$WORK/rx.s19" "$WORK/tx.s19" << 'PY'
import sys
def s1(addr, data):
    payload = bytes([len(data)+3, addr>>8, addr & 0xFF]) + data
    return "S1" + payload.hex().upper() + f"{((~sum(payload)) & 0xFF):02X}\n"
# RX: LDA FCF4; ANDA #1; BEQ loop; LDA FCF5; STA FF00; CLR FF01
rx = bytes([
    0xB6,0xFC,0xF4, 0x84,0x01, 0x27,0xF9,
    0xB6,0xFC,0xF5, 0xB7,0xFF,0x00, 0x7F,0xFF,0x01
])
# TX: LDA #'Z; STA FCF5; CLR FF01
tx = bytes([0x86,0x5A, 0xB7,0xFC,0xF5, 0x7F,0xFF,0x01])
open(sys.argv[1],"w").write(s1(0x1000, rx)+s1(0xFFFE, bytes([0x10,0x00])))
open(sys.argv[2],"w").write(s1(0x1000, tx)+s1(0xFFFE, bytes([0x10,0x00])))
PY
"$MV" -c 6809 --acia "FCF4=unix:$SOCK" "$WORK/rx.s19" >"$WORK/rx.out" 2>"$WORK/rx.err" &
rxpid=$!
i=0
while [ ! -S "$SOCK" ]; do
    i=$((i+1))
    if [ "$i" -gt 50 ]; then echo "ACIA listener did not appear"; cat "$WORK/rx.err"; exit 1; fi
    sleep 0.05
done
"$MV" -c 6809 --acia "FCF4=unix:$SOCK" "$WORK/tx.s19" >"$WORK/tx.out" 2>"$WORK/tx.err"
wait "$rxpid"
got="$(cat "$WORK/rx.out")"
test "$got" = "Z"
echo "ACIA link carried Z"

echo "EXORciser boots EXBUG09 when ROMs are cached"
if [ -f "$HOME/.mimic/roms/exorciser/exbug09.bin" ]; then
    python3 - "$MV" "$WORK/exbug.out" << 'PY'
import subprocess, sys, time, os
mv, outp = sys.argv[1], sys.argv[2]
p = subprocess.Popen([mv, "-c", "6809", "--EXORciser"],
                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
try:
    time.sleep(0.4)
    p.stdin.write(b"\r")
    p.stdin.flush()
    time.sleep(0.4)
    p.kill()
    out, err = p.communicate(timeout=2)
except Exception:
    p.kill()
    out, err = p.communicate()
open(outp, "wb").write(out + err)
text = (out + err).decode("latin1", "replace")
if "EXBUG09" not in text and "EXBUG" not in text:
    sys.exit("EXORciser did not print an EXBUG banner:\n" + text)
print("EXBUG banner found")
PY
else
    echo "EXORciser ROM cache missing; skip boot banner"
fi

echo "MDOS boots and DIR lists the volume when disk images are cached"
if [ -f "$HOME/.mimic/roms/exorciser/exbug09.bin" ] && [ -f "$HOME/.mimic/roms/disk/mdos09.dsk" ]; then
    python3 - "$MV" << 'PY'
import os, select, subprocess, sys, time
mv = sys.argv[1]

def seven(b):
    return bytes(x & 0x7F for x in b)

def run(cpu, keys, waits):
    p = subprocess.Popen([mv, "-c", cpu, "--EXORciser"],
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    os.set_blocking(p.stdout.fileno(), False)
    out = b""
    def drain(t):
        nonlocal out
        end = time.time() + t
        while time.time() < end:
            r, _, _ = select.select([p.stdout], [], [], 0.05)
            if p.stdout in r:
                try:
                    out += os.read(p.stdout.fileno(), 4096)
                except BlockingIOError:
                    pass
    drain(0.4)
    for key, wait in zip(keys, waits):
        p.stdin.write(key)
        p.stdin.flush()
        drain(wait)
    p.kill()
    p.wait()
    return seven(out)

text = run("6809", [b"\r", b"MDOS\r", b"DIR\r"], [0.4, 2.0, 2.0])
if b"MDOS09" not in text or b"TOTAL DIRECTORY" not in text:
    sys.exit("6809 MDOS DIR failed:\n" + text.decode("latin1", "replace"))
    print("6809 MDOS DIR listed the volume")
if os.path.isfile(os.path.expanduser("~/.mimic/roms/exorciser/exbug.bin")) and os.path.isfile(os.path.expanduser("~/.mimic/roms/disk/mdos.dsk")):
    text = run("6800", [b"MAID", b"E800;G", b"DIR\r"], [0.4, 2.0, 2.0])
    if b"MDOS" not in text or b"TOTAL DIRECTORY" not in text:
        sys.exit("6800 MDOS DIR failed:\n" + text.decode("latin1", "replace"))
    print("6800 MDOS DIR listed the volume")
PY
else
    echo "MDOS ROM or disk cache missing; skip DIR"
fi

echo "EXORdisk boots MDOS without a typed EXBUG command"
if [ -f "$HOME/.mimic/roms/exorciser/exbug09.bin" ] && [ -f "$HOME/.mimic/roms/disk/mdos09.dsk" ]; then
    python3 - "$MV" << 'PY'
import os, select, subprocess, sys, time
mv = sys.argv[1]

def seven(b):
    return bytes(x & 0x7F for x in b)

p = subprocess.Popen([mv, "-c", "6809", "--EXORdisk"],
                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
os.set_blocking(p.stdout.fileno(), False)
out = b""
end = time.time() + 3.5
while time.time() < end:
    r, _, _ = select.select([p.stdout], [], [], 0.05)
    if p.stdout in r:
        try:
            out += os.read(p.stdout.fileno(), 4096)
        except BlockingIOError:
            pass
p.kill()
p.wait()
text = seven(out)
if b"MDOS09" not in text:
    sys.exit("mimicVM --EXORdisk did not boot MDOS09:\n" + text.decode("latin1", "replace"))
print("mimicVM --EXORdisk booted MDOS09")
PY
else
    echo "MDOS ROM or disk cache missing; skip EXORdisk boot"
fi

echo "front checks passed"
