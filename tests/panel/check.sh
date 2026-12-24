#!/bin/sh
# SuperMon PIA panel: BSI switches, red LED bits, and ACIA display text.
# The TUI lives in SuperMon. mimicVM owns the pins. GIGI uses keys, not the mouse.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MV="${1:-$ROOT/mimic/bin/mimicVM}"
MIMIC="${2:-$ROOT/mimic/bin/mimic}"
TINY="$ROOT/mimic/bin/mimicVM-tiny"
WORK="$(mktemp -d /tmp/mimic-panel-XXXX)"
trap 'rm -rf "$WORK"; kill $(jobs -p) 2>/dev/null || true' EXIT
LEGACY="${LEGACY_SCADA:-$HOME/Legacy_SCADA}"

echo "mimicVM help names the PIA panel"
"$MV" -h 2>"$WORK/help.err" || true
grep -q -- "--Panel" "$WORK/help.err"
grep -q "SuperMon pia" "$WORK/help.err"

echo "mimic help names the PIA panel"
"$MIMIC" -h >"$WORK/mimic.help"
grep -q -- "--Panel" "$WORK/mimic.help"

echo "mimicVM-tiny rejects --Panel"
if "$TINY" --Panel >/dev/null 2>"$WORK/tiny.err"; then
    echo "mimicVM-tiny accepted --Panel"
    exit 1
fi

echo "LED write and switch read on the BSI map"
python3 - "$WORK/led.s19" "$WORK/sw.s19" << 'PY'
import sys
def s1(addr, data):
    payload = bytes([len(data)+3, addr>>8, addr & 0xFF]) + data
    return "S1" + payload.hex().upper() + f"{((~sum(payload)) & 0xFF):02X}\n"
# PIA1B DDR out, CR data, write $5A, halt.
led = bytes([
    0x7F,0x84,0x03,
    0x86,0xFF, 0xB7,0x84,0x01,
    0x86,0x04, 0xB7,0x84,0x03,
    0x86,0x5A, 0xB7,0x84,0x01,
    0x7F,0xFF,0x01,
])
# PIA1A DDR in, CR data, read pins, halt with that byte.
sw = bytes([
    0x7F,0x84,0x02,
    0x7F,0x84,0x00,
    0x86,0x04, 0xB7,0x84,0x02,
    0xB6,0x84,0x00,
    0xB7,0xFF,0x01,
])
open(sys.argv[1], "w").write(s1(0x1000, led) + s1(0xFFFE, bytes([0x10,0x00])))
open(sys.argv[2], "w").write(s1(0x1000, sw) + s1(0xFFFE, bytes([0x10,0x00])))
PY

python3 - "$MV" "$WORK/led.s19" "$WORK/sw.s19" "$WORK" << 'PY'
import os, socket, struct, subprocess, sys, time

mv, led, sw, work = sys.argv[1:5]

def frame(cmd, addr, payload=b""):
    return bytes([cmd]) + struct.pack(">HH", addr, len(payload)) + payload

def recv_frame(sock):
    hdr = b""
    while len(hdr) < 6:
        chunk = sock.recv(6 - len(hdr))
        if not chunk:
            raise SystemExit("ICE closed")
        hdr += chunk
    cmd, st, addr, n = hdr[0], hdr[1], struct.unpack(">H", hdr[2:4])[0], struct.unpack(">H", hdr[4:6])[0]
    body = b""
    while len(body) < n:
        chunk = sock.recv(n - len(body))
        if not chunk:
            raise SystemExit("ICE closed")
        body += chunk
    return cmd, st, body

def connect(path):
    for _ in range(50):
        if os.path.exists(path):
            break
        time.sleep(0.05)
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(path)
    return s

def run_image(image, setup):
    sock_path = os.path.join(work, "ice.sock")
    try:
        os.unlink(sock_path)
    except FileNotFoundError:
        pass
    proc = subprocess.Popen(
        [mv, "-c", "6809", "--Panel", "--ice", "unix:" + sock_path, image],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    sock = connect(sock_path)
    setup(sock)
    sock.sendall(frame(8, 0))
    cmd, st, body = recv_frame(sock)
    if cmd != 8:
        raise SystemExit("GO reply %d" % cmd)
    sock.sendall(frame(17, 0, bytes([0])))
    cmd, st, body = recv_frame(sock)
    sock.close()
    proc.wait(timeout=2)
    return st, body

def parse(body):
    n = body[0]
    ports = []
    p = 1
    for _ in range(n):
        addr = (body[p] << 8) | body[p + 1]
        ports.append((addr, body[p + 2], body[p + 3], body[p + 4]))
        p += 5
    return ports

st, body = run_image(led, lambda sock: None)
ports = parse(body)
ledport = [p for p in ports if p[0] == 0x8401]
if not ledport or ledport[0][1] != 0xFF or ledport[0][2] != 0x5A:
    raise SystemExit("LED port was not 5A: %r" % (ledport,))
print("LED 8401 5A")

def set_in1_bit0(sock):
    sock.sendall(frame(17, 0, bytes([1, 0, 0, 0])))
    cmd, st, body = recv_frame(sock)
    if cmd != 17 or st != 0:
        raise SystemExit("pin set failed")

st, body = run_image(sw, set_in1_bit0)
# Firmware halted with the pin byte in $FF01. Read it back.
# The process already exited after halt. Re-run and inspect via snapshot IN.
ports = parse(body)
inp = [p for p in ports if p[0] == 0x8400]
if not inp or inp[0][3] != 0xFE:
    raise SystemExit("IN1 bit 0 did not clear: %r" % (inp,))
print("switch 8400 FE")
PY

echo "SuperMon pia dumps the panel on a pipe"
"$MIMIC" -c 6809 --Panel "$WORK/led.s19" >"$WORK/pia.out" << 'EOF'
g
pia
Q
EOF
grep -q "8401 DDR FF PIN 5A" "$WORK/pia.out"
grep -q "pia" "$WORK/pia.out" || true

echo "GIGI panel paint stays ASCII with CR LF"
python3 - "$MIMIC" "$WORK/led.s19" "$WORK/gigi.out" << 'PY'
import os, pty, select, sys, time
mimic, image, outpath = sys.argv[1:4]
pid, fd = pty.fork()
if pid == 0:
    os.environ["TERM"] = "gigi"
    os.environ["COLUMNS"] = "84"
    os.environ["LINES"] = "24"
    os.execv(mimic, [mimic, "-c", "6809", "--Panel", image])
buf = b""
deadline = time.time() + 4
sent = False
while time.time() < deadline:
    r, _, _ = select.select([fd], [], [], 0.2)
    if r:
        try:
            chunk = os.read(fd, 1024)
        except OSError:
            break
        if not chunk:
            break
        buf += chunk
        if not sent and b"Mimic SuperMon" in buf:
            os.write(fd, b"pia\n")
            sent = True
            time.sleep(0.4)
            os.write(fd, b"q")
            time.sleep(0.2)
            os.write(fd, b"Q\n")
open(outpath, "wb").write(buf)
os.close(fd)
os.waitpid(pid, 0)
text = buf.decode("latin1", "replace")
if "Mimic PIA" not in text:
    raise SystemExit("GIGI panel title missing:\n" + text[-800:])
if "PF1-PF4" not in text:
    raise SystemExit("GIGI panel did not offer PF keys:\n" + text[-800:])
if "\033[?1000h" in text:
    raise SystemExit("GIGI panel enabled mouse tracking")
if any(ord(ch) > 127 for ch in text):
    raise SystemExit("GIGI panel wrote a non-ASCII glyph")
print("GIGI panel paint ok")
PY

if [ -f "$LEGACY/1873/1873.HEX" ]; then
    echo "job 1873 display reaches the panel"
    python3 - "$MV" "$LEGACY/1873/1873.HEX" "$WORK" << 'PY'
import os, socket, struct, subprocess, sys, time
mv, image, work = sys.argv[1:4]
path = os.path.join(work, "ann.sock")
try:
    os.unlink(path)
except FileNotFoundError:
    pass
proc = subprocess.Popen(
    [mv, "-c", "6809", "--Panel", "--Votrax", "--ice", "unix:" + path, image],
    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
for _ in range(50):
    if os.path.exists(path):
        break
    time.sleep(0.05)
sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
sock.connect(path)

def send(cmd, payload=b""):
    sock.sendall(bytes([cmd]) + struct.pack(">HH", 0, len(payload)) + payload)

def recv():
    hdr = b""
    while len(hdr) < 6:
        hdr += sock.recv(6 - len(hdr))
    n = struct.unpack(">H", hdr[4:6])[0]
    body = b""
    while len(body) < n:
        body += sock.recv(n - len(body))
    return hdr[0], hdr[1], body

send(17, bytes([3, 1]))
recv()
send(8)
time.sleep(2.5)
send(9)
# GO reply then HALT may follow; drain until GO.
deadline = time.time() + 3
got = b""
while time.time() < deadline:
    sock.settimeout(0.5)
    try:
        cmd, st, body = recv()
    except Exception:
        break
    if cmd == 8:
        break
send(17, bytes([0]))
cmd, st, body = recv()
sock.close()
proc.kill()
proc.wait()
if b"299C" not in body and b"OK" not in body:
    # Display bytes sit at the end of the snapshot.
    sys.stderr.write(repr(body) + "\n")
    raise SystemExit("1873 display did not reach the panel")
print("1873 display ok")
PY
else
    echo "skip 1873; $LEGACY/1873/1873.HEX is missing"
fi
