#!/bin/sh
# Wave WE and WF checks: size gate, shebang, ICE from the monitor,
# and assemble-link-step of a 6800 program.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MV="${1:-$ROOT/mimic/bin/mimicVM}"
MON="${2:-$ROOT/mimic/bin/mimic}"
TINY="$ROOT/mimic/bin/mimicVM-tiny"
A9="$ROOT/cc09/bin/a9"
XLD="$ROOT/cc09/bin/xld"
XC9="$ROOT/cc09/bin/xc9"
HEX="$ROOT/cc09/bin/hex"
WORK="$(mktemp -d /tmp/mv-check-XXXX)"
trap 'rm -rf "$WORK"' EXIT

make -C "$ROOT/cc09" bin/a9 bin/xld bin/xc9 bin/hex >/dev/null
make -C "$ROOT/mimic" mimicVM-size >/dev/null

echo "size gate"
python3 -c 'import subprocess,sys; t=subprocess.check_output(["size",sys.argv[1]],text=True).splitlines()[1].split(); n=int(t[0])+int(t[1]); print("text+data", n); sys.exit(0 if n<=32768 else 1)' "$TINY"

echo "shebang"
python3 - "$WORK/hi.s19" << 'PY'
import sys
def s1(addr, data):
    payload = bytes([len(data)+3, addr>>8, addr & 0xFF]) + data
    return "S1" + payload.hex().upper() + f"{((~sum(payload)) & 0xFF):02X}\n"
code = bytes([0x86,0x48,0xB7,0xFF,0x00, 0x86,0x49,0xB7,0xFF,0x00, 0x86,0x0A,0xB7,0xFF,0x00, 0x7F,0xFF,0x01])
open(sys.argv[1], "w").write(s1(0x1000, code) + s1(0xFFFE, bytes([0x10,0x00])))
PY
# CLR $FF01 is 7F FF 01 on the 6809 and writes the exit byte through the trap.
printf '#!/usr/bin/env mimicVM\n' > "$WORK/hi"
cat "$WORK/hi.s19" >> "$WORK/hi"
chmod +x "$WORK/hi"
mkdir -p "$WORK/path"
cp "$MV" "$WORK/path/mimicVM"
out="$(PATH="$WORK/path:$PATH" "$WORK/hi")"
test "$out" = "$(printf 'HI\n')"
echo "shebang output ok"

python3 - "$WORK/loop.s19" << 'PY'
import sys
def s1(addr, data):
    payload = bytes([len(data)+3, addr>>8, addr & 0xFF]) + data
    return "S1" + payload.hex().upper() + f"{((~sum(payload)) & 0xFF):02X}\n"
open(sys.argv[1], "w").write(s1(0x1000, bytes([0x20,0xFE])) + s1(0xFFFE, bytes([0x10,0x00])))
PY
printf '#!/usr/bin/env mimicVM\n' > "$WORK/loop"
cat "$WORK/loop.s19" >> "$WORK/loop"
chmod +x "$WORK/loop"
PATH="$WORK/path:$PATH" "$WORK/loop" &
pid=$!
sleep 0.3
comm="$(ps -p "$pid" -o comm= | tr -d ' ')"
kill "$pid" 2>/dev/null || true
wait "$pid" 2>/dev/null || true
base="$(basename "$comm")"
test "$base" = "mimicVM"
test "$base" != "mimic-cc09"
echo "process name $base"

echo "ICE from monitor"
SOCK="$WORK/ice.sock"
"$MV" --ice "unix:$SOCK" -c 6809 >/dev/null 2>"$WORK/mv.err" &
mvpid=$!
i=0
while [ ! -S "$SOCK" ]; do
    i=$((i+1))
    if [ "$i" -gt 50 ]; then echo "mimicVM did not listen"; cat "$WORK/mv.err"; exit 1; fi
    sleep 0.05
done
"$MON" --ice "unix:$SOCK" -c 6809 -i >"$WORK/ice.out" << 'EOF'
:1000 12
M 1000
; A=42
R
Q
EOF
wait "$mvpid" || true
python3 - "$WORK/ice.out" << 'PY'
import re, sys
text = open(sys.argv[1]).read()
mem = re.findall(r">1000((?: [0-9A-Fa-f]{2}){8})", text)
if not mem or mem[-1].split()[0] != "12":
    sys.exit("ICE memory was not 12 at 1000:\n" + text)
regs = re.findall(r";([0-9A-Fa-f]{4}) ([0-9A-Fa-f]{2}) [EFHINZVC.]{8} ([0-9A-Fa-f]{2}) ", text)
if not regs or regs[-1][2] != "42":
    sys.exit("ICE register A was not 42:\n" + text)
print("ICE memory and A updated")
PY

echo "6800 assemble link step"
"$A9" -c 6800 -nh "$ROOT/tests/asm/m6800-step.asm" -o "$WORK/m6800.rel" >/dev/null
"$XLD" -nh "$WORK/m6800.rel" -o "$WORK/m6800.mik" >/dev/null
python3 - "$WORK/m6800.mik" "$WORK/step.in" << 'PY'
import sys
image = {}
for line in open(sys.argv[1]):
    line = line.strip()
    if len(line) < 4 or line[0] not in "Ss" or line[1] not in "123":
        continue
    raw = bytes.fromhex(line[2:])
    alen = 2 if line[1] == "1" else 3 if line[1] == "2" else 4
    addr = int.from_bytes(raw[1:1+alen], "big")
    data = raw[1+alen:-1]
    for i, b in enumerate(data):
        image[(addr + i) & 0xFFFF] = b
want = bytes([0x01, 0x86, 0x2A, 0xB7, 0x12, 0x34, 0x08, 0x96, 0x30, 0xA6, 0x00, 0x39])
found = None
for addr in range(0x10000):
    if bytes(image.get((addr + i) & 0xFFFF, 0) for i in range(len(want))) == want:
        found = addr
        break
if found is None:
    sys.exit("6800 code bytes were not in the linked image")
entry = (image.get(0xFFFE, 0) << 8) | image.get(0xFFFF, 0)
if entry != found:
    sys.exit(f"reset vector {entry:04X} does not point at {found:04X}")
open(sys.argv[2], "w").write(f"; PC={found:04X}\nS\nS\nR\nQ\n")
print(f"6800 object at {found:04X}", want.hex())
PY
"$MON" -c 6800 -l "$WORK/m6800.mik" -i >"$WORK/step.out" < "$WORK/step.in"
python3 - "$WORK/step.out" "$WORK/step.in" << 'PY'
import re, sys
text = open(sys.argv[1]).read()
start = int(open(sys.argv[2]).readline().split("=")[1], 16)
regs = re.findall(r";([0-9A-Fa-f]{4}) ([0-9A-Fa-f]{2}) [HINZVC.]{6} ([0-9A-Fa-f]{2}) ", text)
if not regs:
    sys.exit("no register line:\n" + text)
pc, cc, a = regs[-1]
want_pc = (start + 3) & 0xFFFF
if int(pc, 16) != want_pc or a != "2A":
    sys.exit(f"step landed PC={pc} A={a}, wanted {want_pc:04X}\n" + text)
print(f"stepped to PC={pc} A={a}")
PY

echo "6809 alias still emits 6809 bytes for INX"
printf '\tINX\n\tEND\n' > "$WORK/inx.asm"
"$A9" -nh "$WORK/inx.asm" -o "$WORK/inx.rel" >/dev/null
if grep -q '3001' "$WORK/inx.rel"; then
    echo "6809 INX is LEAX"
else
    echo "expected 6809 INX to assemble as LEAX 1,X"
    cat "$WORK/inx.rel"
    exit 1
fi

echo "xc9 stays on the 6809"
if "$XC9" -c 6800 "$WORK/no.c" >"$WORK/xc9.out" 2>&1; then
    echo "xc9 accepted 6800"
    exit 1
fi
grep -q "6809" "$WORK/xc9.out"
echo "xc9 rejected 6800"
"$HEX" >"$WORK/hex.out" 2>&1 || true
grep -q "6800 and 6809" "$WORK/hex.out"
"$XLD" >"$WORK/xld.out" 2>&1 || true
grep -q "No CPU-family reject" "$WORK/xld.out"
echo "xld and hex accept both families"
echo "mimicvm checks passed"
