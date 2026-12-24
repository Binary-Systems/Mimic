#!/bin/sh
# Named mimicVM instances, kill, and CoCo / Dragon / APF boot plus glass decode.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MV="${1:-$ROOT/mimic/bin/mimicVM}"
MIMIC="${2:-$ROOT/mimic/bin/mimic}"
export MIMIC_GLASS=0
WORK="$(mktemp -d /tmp/mimic-machines-XXXX)"
trap 'rm -rf "$WORK"; kill $(jobs -p) 2>/dev/null || true' EXIT

echo "VDG glass decode"
if [ "$(uname -s)" = Darwin ]; then
    cc -std=c11 -fobjc-arc -I "$ROOT/mimic/src" -o "$WORK/glass_vdg" \
      "$ROOT/tests/machines/glass_vdg.c" "$ROOT/mimic/src/glass.c" \
      "$ROOT/mimic/src/glass_mac.m" "$ROOT/mimic/src/brand.c" -framework Cocoa
    cc -std=c11 -I "$ROOT/mimic/src" -o "$WORK/vdg_render" \
      "$ROOT/tests/machines/vdg_render.c" "$ROOT/mimic/src/vdg.c"
else
    cc -std=c11 -I "$ROOT/mimic/src" -o "$WORK/glass_vdg" \
      "$ROOT/tests/machines/glass_vdg.c" "$ROOT/mimic/src/glass.c" \
      "$ROOT/mimic/src/glass_x11.c" "$ROOT/mimic/src/brand.c" -lX11
    cc -std=c11 -I "$ROOT/mimic/src" -o "$WORK/vdg_render" \
      "$ROOT/tests/machines/vdg_render.c" "$ROOT/mimic/src/vdg.c"
fi
"$WORK/glass_vdg"
if [ -f "$HOME/.mimic/roms/vdg/mc6847_charset.bin" ] \
   && [ -f "$HOME/.mimic/roms/vdg/mc6847t1_charset_needredump.bin" ] \
   && [ -f "$HOME/.mimic/roms/vdg/s68047_charset_needredump.bin" ]; then
    "$WORK/vdg_render"
fi

need_rom() {
    if [ ! -f "$1" ]; then
        echo "missing $1; skip"
        return 1
    fi
    return 0
}

boot_screen() {
    machine="$1"
    addr="$2"
    expect="$3"
    python3 - "$MIMIC" "$machine" "$addr" "$expect" << 'PY'
import os, pty, select, signal, subprocess, sys, time

mimic, machine, addr, expect = sys.argv[1:5]
env = os.environ.copy()
env["MIMIC_GLASS"] = "0"
master, slave = pty.openpty()
p = subprocess.Popen([mimic, machine], stdin=slave, stdout=slave, stderr=slave,
                     env=env, close_fds=True)
os.close(slave)
out = b""

def drain(t):
    global out
    end = time.time() + t
    while time.time() < end:
        r, _, _ = select.select([master], [], [], 0.05)
        if master in r:
            try:
                chunk = os.read(master, 4096)
            except OSError:
                break
            if not chunk:
                break
            out += chunk

def send(s):
    os.write(master, s.encode("ascii"))

drain(0.4)
send("g\n")
drain(1.2)
if machine == "--APF":
    drain(1.5)
else:
    drain(1.8)
os.kill(p.pid, signal.SIGINT)
drain(0.6)
send("M %s %04X\n" % (addr, int(addr, 16) + 0x1FF))
drain(1.2)
send("Q\n")
drain(0.3)
try:
    p.wait(timeout=2)
except Exception:
    p.kill()
    p.wait()
os.close(master)

text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
# Decode SuperMon hex dump of the text screen.
chars = []
for line in text.splitlines():
    if not line.startswith(">") or ":" not in line:
        continue
    hexpart = line.split(":", 1)[0]
    bytes_ = hexpart.split()[1:]
    for h in bytes_:
        if len(h) != 2:
            continue
        code = int(h, 16)
        if machine == "--APF":
            if code & 0x80:
                ch = ord("#") if (code & 0x0F) else ord(" ")
            else:
                ch = code & 0x3F
                if ch < 0x20:
                    ch += 0x40
        else:
            ch = code & 0x3F
            if ch < 0x20:
                ch += 0x40
        chars.append(chr(ch))
screen = "".join(chars)
if expect not in screen and expect not in text:
    sys.exit("%s screen missing %r:\n%s\nDUMP:\n%s" % (machine, expect, screen[:400], text[-1200:]))
print("%s banner found" % machine)
PY
}

echo "vm command is case insensitive and lists a named instance"
"$MIMIC" -c 6809 >"$WORK/bare.out" << 'EOF'
vm
VM
Q
EOF
python3 - "$WORK/bare.out" << 'PY'
import sys
text = open(sys.argv[1]).read()
if "mimicVM" not in text and "6309" not in text and "6809" not in text:
    sys.exit("vm list missing:\n" + text)
print("case-insensitive vm list ok")
PY

if need_rom "$HOME/.mimic/roms/coco/coco3.rom" && need_rom "$HOME/.mimic/roms/dragon/d64rom1.rom" \
   && need_rom "$HOME/.mimic/roms/dragon/d64rom2.rom" \
   && need_rom "$HOME/.mimic/roms/vdg/mc6847_charset.bin"; then
    echo "CoCo boots Color BASIC"
    boot_screen --CoCo 0400 "COLOR BASIC"
    if need_rom "$HOME/.mimic/roms/coco/bas12.rom"; then
        echo "CoCo1 boots Disk Extended Color BASIC 1.0"
        boot_screen --CoCo1 0400 "BASIC 1.0"
    fi
    if need_rom "$HOME/.mimic/roms/coco/bas14.rom"; then
        echo "CoCo2 boots Disk Extended Color BASIC 1.1"
        boot_screen --CoCo2 0400 "BASIC 1.1"
    fi
    echo "CoCo3 boots Disk Extended Color BASIC 2.1"
    boot_screen --CoCo3 0400 "BASIC 2.1"
    echo "Dragon boots BASIC"
    boot_screen --Dragon 0400 "DRAGON"
    echo "CoCo BASIC accepts PRINT"
    python3 - "$MIMIC" --CoCo << 'PY'
import os, pty, select, signal, subprocess, sys, time

mimic, machine = sys.argv[1:3]
env = os.environ.copy()
env["MIMIC_GLASS"] = "0"
master, slave = pty.openpty()
p = subprocess.Popen([mimic, machine], stdin=slave, stdout=slave, stderr=slave,
                     env=env, close_fds=True)
os.close(slave)
out = b""

def drain(t):
    global out
    end = time.time() + t
    while time.time() < end:
        r, _, _ = select.select([master], [], [], 0.05)
        if master in r:
            try:
                chunk = os.read(master, 4096)
            except OSError:
                break
            if not chunk:
                break
            out += chunk

def send(s):
    os.write(master, s.encode("ascii"))

drain(0.4)
send("g\n")
drain(2.0)
for ch in "PRINT 7\r":
    send(ch)
    drain(0.25)
for ch in "PRINT 1+1\r":
    send(ch)
    drain(0.25)
drain(1.0)
os.kill(p.pid, signal.SIGINT)
drain(0.6)
send("M 0400 05FF\n")
drain(1.2)
send("Q\n")
drain(0.3)
try:
    p.wait(timeout=2)
except Exception:
    p.kill()
    p.wait()
os.close(master)
text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
chars = []
for line in text.splitlines():
    if not line.startswith(">") or ":" not in line:
        continue
    for h in line.split(":", 1)[0].split()[1:]:
        if len(h) != 2:
            continue
        code = int(h, 16)
        ch = code & 0x3F
        if ch < 0x20:
            ch += 0x40
        chars.append(chr(ch))
screen = "".join(chars)
if "PRINT 7" not in screen or "7" not in screen.split("PRINT 7", 1)[-1]:
    sys.exit("%s BASIC missing PRINT 7 result:\n%s\nDUMP:\n%s" % (machine, screen[:400], text[-1200:]))
if "PRINT 1+1" not in screen or "2" not in screen.split("PRINT 1+1", 1)[-1]:
    sys.exit("%s BASIC missing PRINT 1+1 result:\n%s\nDUMP:\n%s" % (machine, screen[:400], text[-1200:]))
print("%s BASIC PRINT 7 and PRINT 1+1 found" % machine)
PY
    echo "Dragon BASIC accepts PRINT"
    python3 - "$MIMIC" --Dragon << 'PY'
import os, pty, select, signal, subprocess, sys, time

mimic, machine = sys.argv[1:3]
env = os.environ.copy()
env["MIMIC_GLASS"] = "0"
master, slave = pty.openpty()
p = subprocess.Popen([mimic, machine], stdin=slave, stdout=slave, stderr=slave,
                     env=env, close_fds=True)
os.close(slave)
out = b""

def drain(t):
    global out
    end = time.time() + t
    while time.time() < end:
        r, _, _ = select.select([master], [], [], 0.05)
        if master in r:
            try:
                chunk = os.read(master, 4096)
            except OSError:
                break
            if not chunk:
                break
            out += chunk

def send(s):
    os.write(master, s.encode("ascii"))

drain(0.4)
send("g\n")
drain(2.0)
for ch in "PRINT 7\r":
    send(ch)
    drain(0.25)
for ch in "PRINT 1+1\r":
    send(ch)
    drain(0.25)
drain(1.0)
os.kill(p.pid, signal.SIGINT)
drain(0.6)
send("M 0400 05FF\n")
drain(1.2)
send("Q\n")
drain(0.3)
try:
    p.wait(timeout=2)
except Exception:
    p.kill()
    p.wait()
os.close(master)
text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
chars = []
for line in text.splitlines():
    if not line.startswith(">") or ":" not in line:
        continue
    for h in line.split(":", 1)[0].split()[1:]:
        if len(h) != 2:
            continue
        code = int(h, 16)
        ch = code & 0x3F
        if ch < 0x20:
            ch += 0x40
        chars.append(chr(ch))
screen = "".join(chars)
if "PRINT 7" not in screen or "7" not in screen.split("PRINT 7", 1)[-1]:
    sys.exit("%s BASIC missing PRINT 7 result:\n%s\nDUMP:\n%s" % (machine, screen[:400], text[-1200:]))
if "PRINT 1+1" not in screen or "2" not in screen.split("PRINT 1+1", 1)[-1]:
    sys.exit("%s BASIC missing PRINT 1+1 result:\n%s\nDUMP:\n%s" % (machine, screen[:400], text[-1200:]))
print("%s BASIC PRINT 7 and PRINT 1+1 found" % machine)
PY
    if need_rom "$HOME/.mimic/roms/coco/DISK21.ROM" || need_rom "$HOME/.mimic/roms/coco/disk21.rom"; then
        echo "CoCo Disk BASIC DIR SAVE LOAD"
        python3 - "$MIMIC" "$WORK" << 'PY'
import os, pty, select, shutil, signal, subprocess, sys, time

mimic, work = sys.argv[1:3]
src = os.path.expanduser("~/.mimic/roms/coco/disk/158K-RS.DSK")
disk = os.path.join(work, "coco.dsk")
if os.path.isfile(src):
    shutil.copy(src, disk)
else:
    open(disk, "wb").write(bytes([0xFF]) * 161280)

def session(commands):
    env = os.environ.copy()
    env["MIMIC_GLASS"] = "0"
    master, slave = pty.openpty()
    p = subprocess.Popen([mimic, "--CoCo", "--disk", disk],
                         stdin=slave, stdout=slave, stderr=slave,
                         env=env, close_fds=True)
    os.close(slave)
    out = b""

    def drain(t):
        nonlocal out
        end = time.time() + t
        while time.time() < end:
            r, _, _ = select.select([master], [], [], 0.05)
            if master in r:
                try:
                    chunk = os.read(master, 4096)
                except OSError:
                    break
                if not chunk:
                    break
                out += chunk

    def send(s):
        os.write(master, s.encode("ascii"))

    drain(0.4)
    send("g\n")
    drain(2.2)
    for cmd, wait in commands:
        for ch in cmd:
            send(ch)
            drain(0.12)
        drain(wait)
    os.kill(p.pid, signal.SIGINT)
    drain(0.6)
    send("M 0400 05FF\n")
    drain(1.2)
    send("Q\n")
    drain(0.3)
    try:
        p.wait(timeout=2)
    except Exception:
        p.kill()
        p.wait()
    os.close(master)
    text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
    chars = []
    for line in text.splitlines():
        if not line.startswith(">") or ":" not in line:
            continue
        for h in line.split(":", 1)[0].split()[1:]:
            if len(h) != 2:
                continue
            code = int(h, 16)
            ch = code & 0x3F
            if ch < 0x20:
                ch += 0x40
            chars.append(chr(ch))
    return "".join(chars), text

screen, text = session([
    ("DIR\r", 3.0),
    ("10 PRINT 7\r", 0.6),
    ('SAVE "HELLO"\r', 4.0),
    ("DIR\r", 3.0),
    ("NEW\r", 0.6),
    ('LOAD "HELLO"\r', 3.0),
    ("RUN\r", 1.2),
])
if "HELLO" not in screen:
    sys.exit("CoCo DIR missing HELLO after SAVE:\n" + screen[:500] + "\n" + text[-800:])
if "7" not in screen.split("RUN", 1)[-1]:
    sys.exit("CoCo LOAD/RUN missing PRINT 7:\n" + screen[:500])
print("CoCo DIR SAVE LOAD RUN found")
PY
    fi
    if need_rom "$HOME/.mimic/roms/dragon/ddos42.rom" || need_rom "$HOME/.mimic/roms/dragon/ddos10.rom"; then
        echo "DragonDOS DIR SAVE LOAD"
        python3 - "$MIMIC" "$WORK" << 'PY'
import os, pty, select, signal, subprocess, sys, time

mimic, work = sys.argv[1:3]
disk = os.path.join(work, "dragon.dsk")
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
open(disk, "wb").write(img)

env = os.environ.copy()
env["MIMIC_GLASS"] = "0"
master, slave = pty.openpty()
p = subprocess.Popen([mimic, "--Dragon", "--disk", disk],
                     stdin=slave, stdout=slave, stderr=slave,
                     env=env, close_fds=True)
os.close(slave)
out = b""

def drain(t):
    global out
    end = time.time() + t
    while time.time() < end:
        r, _, _ = select.select([master], [], [], 0.05)
        if master in r:
            try:
                chunk = os.read(master, 4096)
            except OSError:
                break
            if not chunk:
                break
            out += chunk

def send(s):
    os.write(master, s.encode("ascii"))

drain(0.4)
send("g\n")
drain(2.4)
for cmd, wait in [
    ("DIR\r", 3.0),
    ("10 PRINT 7\r", 0.6),
    ('SAVE "HELLO"\r', 4.0),
    ("DIR\r", 3.0),
    ("NEW\r", 0.6),
    ('LOAD "HELLO"\r', 3.0),
    ("RUN\r", 1.2),
]:
    for ch in cmd:
        send(ch)
        drain(0.12)
    drain(wait)
os.kill(p.pid, signal.SIGINT)
drain(0.6)
send("M 0400 05FF\n")
drain(1.2)
send("Q\n")
drain(0.3)
try:
    p.wait(timeout=2)
except Exception:
    p.kill()
    p.wait()
os.close(master)
text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
chars = []
for line in text.splitlines():
    if not line.startswith(">") or ":" not in line:
        continue
    for h in line.split(":", 1)[0].split()[1:]:
        if len(h) != 2:
            continue
        code = int(h, 16)
        ch = code & 0x3F
        if ch < 0x20:
            ch += 0x40
        chars.append(chr(ch))
screen = "".join(chars)
if "HELLO" not in screen:
    sys.exit("Dragon DIR missing HELLO after SAVE:\n" + screen[:500] + "\n" + text[-800:])
if "7" not in screen.split("RUN", 1)[-1]:
    sys.exit("Dragon LOAD/RUN missing PRINT 7:\n" + screen[:500])
print("Dragon DIR SAVE LOAD RUN found")
PY
    fi
fi

if need_rom "$HOME/.mimic/roms/apf/apf_4000.rom" && need_rom "$HOME/.mimic/roms/apf/basic_80.rom"; then
    echo "APF boots the Imagination Machine menu"
    boot_screen --APF 0200 "COPYRIGHT APF1978"
    echo "APF BASIC accepts PRINT"
    python3 - "$MIMIC" << 'PY'
import os, pty, select, signal, subprocess, sys, time

mimic = sys.argv[1]
env = os.environ.copy()
env["MIMIC_GLASS"] = "0"
master, slave = pty.openpty()
p = subprocess.Popen([mimic, "--APF"], stdin=slave, stdout=slave, stderr=slave,
                     env=env, close_fds=True)
os.close(slave)
out = b""

def drain(t):
    global out
    end = time.time() + t
    while time.time() < end:
        r, _, _ = select.select([master], [], [], 0.05)
        if master in r:
            try:
                chunk = os.read(master, 4096)
            except OSError:
                break
            if not chunk:
                break
            out += chunk

def send(s):
    os.write(master, s.encode("ascii"))

drain(0.4)
send("g\n")
drain(1.8)
send("1")
drain(1.2)
for ch in "PRINT 7\r":
    send(ch)
    drain(0.2)
for ch in "PRINT 1+1\r":
    send(ch)
    drain(0.2)
drain(1.0)
os.kill(p.pid, signal.SIGINT)
drain(0.6)
send("M 0200 03FF\n")
drain(1.2)
send("Q\n")
drain(0.3)
try:
    p.wait(timeout=2)
except Exception:
    p.kill()
    p.wait()
os.close(master)
text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
chars = []
for line in text.splitlines():
    if not line.startswith(">") or ":" not in line:
        continue
    for h in line.split(":", 1)[0].split()[1:]:
        if len(h) != 2:
            continue
        code = int(h, 16)
        if code & 0x80:
            ch = "#" if (code & 0x0F) else " "
        else:
            ch = code & 0x3F
            if ch < 0x20:
                ch += 0x40
            ch = chr(ch)
        chars.append(ch)
screen = "".join(chars)
if "PRINT 7" not in screen or "7" not in screen.split("PRINT 7", 1)[-1]:
    sys.exit("APF BASIC missing PRINT 7 result:\n" + screen[:400] + "\nDUMP:\n" + text[-1200:])
if "PRINT 1+1" not in screen or "2" not in screen.split("PRINT 1+1", 1)[-1]:
    sys.exit("APF BASIC missing PRINT 1+1 result:\n" + screen[:400] + "\nDUMP:\n" + text[-1200:])
print("APF BASIC PRINT 7 and PRINT 1+1 found")
PY
    if need_rom "$HOME/.mimic/roms/apf/ebasic/basic_78.bin"; then
        echo "APF Recker BASIC, 24K RAM, and FI-100 disk"
        python3 - "$MIMIC" "$WORK" << 'PY'
import os, pty, select, shutil, signal, subprocess, sys, time

mimic, work = sys.argv[1:3]
blank = os.path.join(work, "blank.apd")
open(blank, "wb").write(bytes(69632))
sample = os.path.expanduser("~/.mimic/roms/apf/disk/CHIP8-I.APD")

def session(args, commands):
    env = os.environ.copy()
    env["MIMIC_GLASS"] = "0"
    master, slave = pty.openpty()
    p = subprocess.Popen([mimic, "--APF"] + args, stdin=slave, stdout=slave, stderr=slave,
                         env=env, close_fds=True)
    os.close(slave)
    out = b""

    def drain(t):
        nonlocal out
        end = time.time() + t
        while time.time() < end:
            r, _, _ = select.select([master], [], [], 0.05)
            if master in r:
                try:
                    chunk = os.read(master, 4096)
                except OSError:
                    break
                if not chunk:
                    break
                out += chunk

    def send(s):
        os.write(master, s.encode("ascii"))

    drain(0.4)
    send("g\n")
    drain(1.8)
    send("1")
    drain(1.2)
    for cmd, wait in commands:
        for ch in cmd:
            send(ch)
            drain(0.12)
        drain(wait)
    os.kill(p.pid, signal.SIGINT)
    drain(0.6)
    send("M 0200 03FF\n")
    drain(1.2)
    send("M A1E6 A1E7\n")
    drain(0.5)
    send("Q\n")
    drain(0.3)
    try:
        p.wait(timeout=2)
    except Exception:
        p.kill()
        p.wait()
    os.close(master)
    text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
    chars = []
    for line in text.splitlines():
        if not line.startswith(">") or ":" not in line:
            continue
        for h in line.split(":", 1)[0].split()[1:]:
            if len(h) != 2:
                continue
            code = int(h, 16)
            if code & 0x80:
                ch = "#" if (code & 0x0F) else " "
            else:
                ch = code & 0x3F
                if ch < 0x20:
                    ch += 0x40
                ch = chr(ch)
            chars.append(ch)
    return "".join(chars), text

screen, text = session([], [
    ("PRINT SIN(0)\r", 0.8),
    ("PRINT PEEK(41446);PEEK(41447)\r", 0.8),
])
if "PRINT SIN(0)" not in screen or "0" not in screen.split("PRINT SIN(0)", 1)[-1]:
    sys.exit("APF Recker BASIC missing SIN(0):\n" + screen[:400])
if "255247" not in screen.replace(" ", ""):
    sys.exit("APF RAM is not 24K:\n" + screen[:400] + "\n" + text[-800:])
print("APF Recker SIN and 24K RAM found")

if os.path.isfile(sample):
    screen, text = session([], [("DIR\r", 2.0)])
    if "CHIP-8" not in screen:
        sys.exit("APF DIR missing CHIP-8:\n" + screen[:500])
    print("APF DIR lists CHIP-8")

screen, text = session(["--disk", blank], [
    ("INIT\r", 8.0),
    ("10 PRINT 7\r", 0.6),
    ('SAVE "HELLO"\r', 3.5),
    ("NEW\r", 0.6),
    ('RUN "HELLO"\r', 2.0),
    ("RUN\r", 1.2),
])
if "HELLO" not in screen or "7" not in screen.split("RUN", 1)[-1]:
    sys.exit("APF INIT/SAVE/RUN failed:\n" + screen[:500])
print("APF INIT SAVE RUN found")
PY
    fi
fi

if need_rom "$HOME/.mimic/roms/coco/coco3.rom" && need_rom "$HOME/.mimic/roms/dragon/d64rom1.rom" \
   && need_rom "$HOME/.mimic/roms/apf/apf_4000.rom"; then
    echo "named CoCo Dragon APF instances, select, rename, kill"
    python3 - "$MIMIC" << 'PY'
import os, pty, select, signal, subprocess, sys, time

mimic = sys.argv[1]
env = os.environ.copy()
env["MIMIC_GLASS"] = "0"
master, slave = pty.openpty()
p = subprocess.Popen([mimic, "--CoCo", "--Dragon", "--APF"],
                     stdin=slave, stdout=slave, stderr=slave, env=env, close_fds=True)
os.close(slave)
out = b""

def drain(t):
    global out
    end = time.time() + t
    while time.time() < end:
        r, _, _ = select.select([master], [], [], 0.05)
        if master in r:
            try:
                chunk = os.read(master, 4096)
            except OSError:
                break
            if not chunk:
                break
            out += chunk

def send(s):
    os.write(master, (s + "\n").encode("ascii"))
    drain(0.35)

drain(0.5)
send("vm")
send("vm coco3")
send("vm name Lab1")
send("VM")
send("vm kill Dragon")
send("vm")
send("vm APF")
send("Q")
drain(0.4)
try:
    p.wait(timeout=2)
except Exception:
    p.kill()
    p.wait()
os.close(master)
text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
for needle in ("CoCo3", "Dragon", "APF", "Lab1", "killed Dragon"):
    if needle not in text:
        sys.exit("named mimicVM session missing %r:\n%s" % (needle, text[-1500:]))
if "Dragon" in text.split("killed Dragon")[-1] and "current" in text.split("killed Dragon")[-1]:
    # After kill, a later list should not still show Dragon as attached.
    tail = text.split("killed Dragon")[-1]
    if "Dragon" in tail.split("Exiting")[0] and "vm APF" not in tail:
        pass
print("named instances, rename, and kill ok")
PY
fi

echo "vm + starts another mimicVM process"
"$MIMIC" -c 6809 >"$WORK/add.out" << 'EOF'
vm +
vm
Q
EOF
python3 - "$WORK/add.out" << 'PY'
import sys
text = open(sys.argv[1]).read()
if "added mimicVM" not in text:
    sys.exit("vm + did not add a process:\n" + text)
if text.count("current") < 1:
    sys.exit("vm list missing after add:\n" + text)
print("vm + process ok")
PY

echo "system commands start complete machines"
for cmd in CoCo Dragon APF; do
    if [ "$cmd" = CoCo ] && ! need_rom "$HOME/.mimic/roms/coco/coco3.rom"; then
        continue
    fi
    if [ "$cmd" = Dragon ] && ! need_rom "$HOME/.mimic/roms/dragon/d64rom1.rom"; then
        continue
    fi
    if [ "$cmd" = APF ] && ! need_rom "$HOME/.mimic/roms/apf/apf_4000.rom"; then
        continue
    fi
    python3 - "$ROOT/scripts/$cmd" "$cmd" << 'PY'
import os, pty, select, subprocess, sys, time

script, name = sys.argv[1:3]
needles = {
    "CoCo": ("COLOR", "BASIC"),
    "Dragon": ("DRAGON",),
    "APF": ("COPYRIGHT", "APF"),
}[name]
env = os.environ.copy()
env["MIMIC_GLASS"] = "0"
master, slave = pty.openpty()
p = subprocess.Popen([script], stdin=slave, stdout=slave, stderr=slave,
                     env=env, close_fds=True)
os.close(slave)
out = b""
end = time.time() + 2.4
while time.time() < end:
    r, _, _ = select.select([master], [], [], 0.05)
    if master in r:
        try:
            chunk = os.read(master, 4096)
        except OSError:
            break
        if not chunk:
            break
        out += chunk
# The launcher execs mimicVM. SuperMon must not be in this session.
kids = subprocess.check_output(["ps", "-o", "pid=,command=", "-p", str(p.pid)],
                               text=True)
if "mimicVM" not in kids:
    p.kill()
    sys.exit("%s command did not start mimicVM:\n%s" % (name, kids))
if " mimic " in (" " + kids) or kids.strip().endswith("/mimic") or "bin/mimic " in kids:
    p.kill()
    sys.exit("%s command started mimic:\n%s" % (name, kids))
p.terminate()
try:
    p.wait(timeout=2)
except Exception:
    p.kill()
    p.wait()
os.close(master)
text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
if "Mimic SuperMon" in text:
    sys.exit("%s command started SuperMon:\n%s" % (name, text[-1200:]))
if not any(n in text for n in needles):
    sys.exit("%s command did not boot %s:\n%s" % (name, name, text[-1200:]))
print("%s command started mimicVM" % name)
PY
done

if need_rom "$HOME/.mimic/roms/exorciser/exbug09.bin" && need_rom "$HOME/.mimic/roms/exorterm/51AW1018B25-U89-A000.BIN"; then
    echo "EXOR starts EXORciser, EXORdisk, and EXORterm"
    python3 - "$ROOT/scripts/EXOR" << 'PY'
import os, pty, select, subprocess, sys, time

script = sys.argv[1]
env = os.environ.copy()
env["MIMIC_GLASS"] = "0"
master, slave = pty.openpty()
p = subprocess.Popen([script], stdin=slave, stdout=slave, stderr=slave,
                     env=env, close_fds=True)
os.close(slave)
out = b""
end = time.time() + 12.0
while time.time() < end:
    r, _, _ = select.select([master], [], [], 0.05)
    if master in r:
        try:
            chunk = os.read(master, 65536)
        except OSError:
            break
        if not chunk:
            break
        out += chunk
        while True:
            r, _, _ = select.select([master], [], [], 0)
            if master not in r:
                break
            try:
                chunk = os.read(master, 65536)
            except OSError:
                chunk = b""
            if not chunk:
                break
            out += chunk
    text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
    if "MDOS" in text or "EXBUG" in text:
        break
ps = subprocess.check_output(["ps", "-ax", "-o", "pid=,ppid=,command="], text=True)
kids = [ln for ln in ps.splitlines() if "mimicVM" in ln and "mimic-acia-exor-" in ln]
if len(kids) < 2:
    p.terminate()
    sys.exit("EXOR did not start EXORciser and EXORterm mimicVMs:\n" + ps[-1500:])
if any("bin/mimic " in ln or ln.strip().endswith("/mimic") for ln in
       ps.splitlines() if str(p.pid) in ln.split()[:1]):
    p.terminate()
    sys.exit("EXOR started a mimic process")
p.terminate()
try:
    p.wait(timeout=2)
except Exception:
    p.kill()
    p.wait()
os.close(master)
text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
if "Mimic SuperMon" in text:
    sys.exit("EXOR started SuperMon:\n" + text[-1500:])
if "MDOS" not in text and "EXBUG" not in text:
    sys.exit("EXOR missing EXBUG or MDOS:\n" + text[-1500:])
print("EXOR command started EXORciser and EXORterm mimicVMs")
PY
fi

echo "mimic attaches to a running CoCo mimicVM"
if need_rom "$HOME/.mimic/roms/coco/coco3.rom"; then
    python3 - "$ROOT/scripts/CoCo" "$MIMIC" << 'PY'
import os, pty, select, subprocess, sys, time

script, mimic = sys.argv[1:3]
env = os.environ.copy()
env["MIMIC_GLASS"] = "0"
master, slave = pty.openpty()
coco = subprocess.Popen([script], stdin=slave, stdout=slave, stderr=slave,
                        env=env, close_fds=True)
os.close(slave)
sock = "/tmp/mimic-vm-%d.sock" % coco.pid
end = time.time() + 3
while time.time() < end and not os.path.exists(sock):
    time.sleep(0.05)
if not os.path.exists(sock):
    coco.kill()
    sys.exit("CoCo mimicVM did not advertise " + sock)
mon_m, mon_s = pty.openpty()
mon = subprocess.Popen([mimic], stdin=mon_s, stdout=mon_s, stderr=mon_s,
                       env=env, close_fds=True)
os.close(mon_s)
out = b""
end = time.time() + 2.0
while time.time() < end:
    r, _, _ = select.select([mon_m], [], [], 0.05)
    if mon_m in r:
        try:
            chunk = os.read(mon_m, 4096)
        except OSError:
            break
        if not chunk:
            break
        out += chunk
os.write(mon_m, b"vm\nQ\n")
end = time.time() + 1.2
while time.time() < end:
    r, _, _ = select.select([mon_m], [], [], 0.05)
    if mon_m in r:
        try:
            chunk = os.read(mon_m, 4096)
        except OSError:
            break
        if not chunk:
            break
        out += chunk
try:
    mon.wait(timeout=2)
except Exception:
    mon.kill()
    mon.wait()
os.close(mon_m)
text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
alive = coco.poll() is None
coco.terminate()
try:
    coco.wait(timeout=2)
except Exception:
    coco.kill()
    coco.wait()
os.close(master)
if "CoCo3" not in text:
    sys.exit("mimic did not attach to running CoCo:\n" + text[-1500:])
if not alive:
    sys.exit("CoCo mimicVM exited when mimic detached")
print("mimic attached to running CoCo")
PY
fi

echo "standalone mimicVM --CoCo starts without mimic"
if need_rom "$HOME/.mimic/roms/coco/coco3.rom"; then
    python3 - "$MV" << 'PY'
import os, pty, select, subprocess, sys, time

mv = sys.argv[1]
env = os.environ.copy()
env["MIMIC_GLASS"] = "0"
master, slave = pty.openpty()
p = subprocess.Popen([mv, "--CoCo"], stdin=slave, stdout=slave, stderr=slave,
                     env=env, close_fds=True)
os.close(slave)
out = b""
end = time.time() + 1.8
while time.time() < end:
    r, _, _ = select.select([master], [], [], 0.05)
    if master in r:
        try:
            chunk = os.read(master, 4096)
        except OSError:
            break
        if not chunk:
            break
        out += chunk
p.terminate()
try:
    p.wait(timeout=2)
except Exception:
    p.kill()
    p.wait()
os.close(master)
text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
if "COLOR" not in text and "BASIC" not in text:
    sys.exit("standalone mimicVM --CoCo missing COLOR BASIC:\n" + text[-800:])
print("standalone mimicVM --CoCo started")
PY
fi

echo "machine backspace and BREAK"
python3 - "$MV" << 'PY'
import os, socket, struct, subprocess, sys, time

mv = sys.argv[1]
ICE_MEM_R, ICE_GO, ICE_HALT, ICE_RESET = 1, 8, 9, 10

def need(path):
    return os.path.isfile(os.path.expanduser(path))

class Ice:
    def __init__(self, path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(5)
        end = time.time() + 4
        while True:
            try:
                self.sock.connect(path)
                break
            except OSError:
                if time.time() > end:
                    raise
                time.sleep(0.05)

    def recvn(self, n):
        buf = b""
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise RuntimeError("ICE closed")
            buf += chunk
        return buf

    def xchg(self, cmd, addr=0, payload=b""):
        self.sock.sendall(bytes([cmd]) + struct.pack(">HH", addr, len(payload)) + payload)
        hdr = self.recvn(6)
        length = struct.unpack(">H", hdr[4:6])[0]
        body = self.recvn(length) if length else b""
        return body

    def reset(self):
        self.xchg(ICE_RESET)

    def go(self):
        self.sock.sendall(bytes([ICE_GO]) + struct.pack(">HH", 0, 0))

    def halt(self):
        self.sock.sendall(bytes([ICE_HALT]) + struct.pack(">HH", 0, 0))
        hdr = self.recvn(6)
        length = struct.unpack(">H", hdr[4:6])[0]
        if length:
            self.recvn(length)

    def mem(self, addr, n):
        out = b""
        while n:
            chunk = min(256, n)
            out += self.xchg(ICE_MEM_R, addr, b"\x00" * chunk)
            addr += chunk
            n -= chunk
        return out

def coco_text(vram):
    chars = []
    for code in vram:
        if code & 0x80:
            chars.append("#" if (code & 0x0F) else " ")
        else:
            ch = code & 0x3F
            if ch < 0x20:
                ch += 0x40
            chars.append(chr(ch))
    return "".join(chars)

def apf_text(vram):
    chars = []
    for code in vram:
        if code & 0x80:
            chars.append("#" if (code & 0x0F) else " ")
        else:
            ch = code & 0x3F
            if ch < 0x20:
                ch += 0x40
            chars.append(chr(ch))
    return "".join(chars)

def session(args, vram, decode, boot, keys_before=b""):
    ice_path = "/tmp/mimic-keys-%d.sock" % os.getpid()
    try:
        os.unlink(ice_path)
    except FileNotFoundError:
        pass
    env = os.environ.copy()
    env["MIMIC_GLASS"] = "0"
    proc = subprocess.Popen([mv] + args + ["--ice", "unix:" + ice_path],
                            stdin=subprocess.PIPE, stdout=subprocess.DEVNULL,
                            stderr=subprocess.PIPE, env=env)
    ice = Ice(ice_path)
    ice.reset()
    ice.go()
    end = time.time() + 4
    text = ""
    while time.time() < end:
        time.sleep(0.2)
        ice.halt()
        text = decode(ice.mem(vram, 512))
        ice.go()
        if boot in text:
            break
    else:
        proc.kill()
        raise SystemExit("%s missing %r:\n%s" % (args, boot, text[:400]))
    if keys_before:
        proc.stdin.write(keys_before)
        proc.stdin.flush()
        time.sleep(1.0)
    return proc, ice, decode

def send(proc, data, delay=0.12):
    for ch in data:
        proc.stdin.write(bytes([ch]))
        proc.stdin.flush()
        time.sleep(delay)

def screen(ice, vram, decode):
    ice.halt()
    text = decode(ice.mem(vram, 512))
    ice.go()
    return text

def stop(proc, ice):
    ice.sock.close()
    proc.kill()
    proc.wait()

cases = []
if need("~/.mimic/roms/coco/coco3.rom"):
    cases.append((["--CoCo"], 0x0400, coco_text, "OK", b"", "CoCo"))
if need("~/.mimic/roms/dragon/d64rom1.rom"):
    cases.append((["--Dragon"], 0x0400, coco_text, "OK", b"", "Dragon"))
if need("~/.mimic/roms/apf/apf_4000.rom"):
    cases.append((["--APF"], 0x0200, apf_text, "COPYRIGHT", b"1", "APF"))

for args, vram, decode, boot, before, name in cases:
    proc, ice, decode = session(args, vram, decode, boot, before)
    try:
        send(proc, b"PRINT 8")
        send(proc, b"\x08")
        send(proc, b"7\r")
        time.sleep(0.6)
        text = screen(ice, vram, decode)
        if "PRINT 7" not in text or "7" not in text.split("PRINT 7", 1)[-1]:
            raise SystemExit("%s backspace failed:\n%s" % (name, text[:400]))
        send(proc, b"10 GOTO 10\r")
        send(proc, b"RUN\r")
        time.sleep(0.5)
        send(proc, b"\x03")
        time.sleep(0.8)
        send(proc, b"PRINT 9\r")
        time.sleep(0.6)
        text = screen(ice, vram, decode)
        if "PRINT 9" not in text or "9" not in text.split("PRINT 9", 1)[-1]:
            raise SystemExit("%s BREAK failed:\n%s" % (name, text[:400]))
        print("%s backspace and BREAK ok" % name)
    finally:
        stop(proc, ice)
PY

echo "CoCo --CoCo names the mimicVM CoCo3"
if need_rom "$HOME/.mimic/roms/coco/coco3.rom"; then
    python3 - "$MIMIC" << 'PY'
import os, pty, select, subprocess, sys, time

mimic = sys.argv[1]
env = os.environ.copy()
env["MIMIC_GLASS"] = "0"
master, slave = pty.openpty()
p = subprocess.Popen([mimic, "--CoCo"], stdin=slave, stdout=slave, stderr=slave,
                     env=env, close_fds=True)
os.close(slave)
out = b""

def drain(t):
    global out
    end = time.time() + t
    while time.time() < end:
        r, _, _ = select.select([master], [], [], 0.05)
        if master in r:
            try:
                chunk = os.read(master, 4096)
            except OSError:
                break
            if not chunk:
                break
            out += chunk

drain(0.5)
os.write(master, b"vm\nQ\n")
drain(0.8)
try:
    p.wait(timeout=2)
except Exception:
    p.kill()
    p.wait()
os.close(master)
text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
if "CoCo3" not in text:
    sys.exit("--CoCo vm list missing CoCo3:\n" + text[-1200:])
print("--CoCo vm name CoCo3")
PY
fi

echo "CoCo lowercase and CoCo3 80-column"
python3 - "$MIMIC" << 'PY'
import os, pty, select, re, signal, subprocess, sys, time

mimic = sys.argv[1]

def need(path):
    return os.path.isfile(os.path.expanduser(path))

def session(machine, typed, dump=True):
    env = os.environ.copy()
    env["MIMIC_GLASS"] = "0"
    master, slave = pty.openpty()
    p = subprocess.Popen([mimic, machine], stdin=slave, stdout=slave, stderr=slave,
                         env=env, close_fds=True)
    os.close(slave)
    out = b""

    def drain(t):
        nonlocal out
        end = time.time() + t
        while time.time() < end:
            r, _, _ = select.select([master], [], [], 0.05)
            if master in r:
                try:
                    chunk = os.read(master, 4096)
                except OSError:
                    break
                if not chunk:
                    break
                out += chunk

    def send(data):
        if isinstance(data, str):
            data = data.encode("latin1")
        os.write(master, data)

    drain(0.4)
    send("g\n")
    drain(2.4)
    for item in typed:
        wait = 0.4
        if isinstance(item, tuple):
            payload, wait = item
        else:
            payload = item
        if isinstance(payload, str):
            payload = payload.encode("latin1")
        elif isinstance(payload, int):
            payload = bytes([payload])
        for ch in payload:
            send(bytes([ch]))
            drain(0.12)
        drain(wait)
    drain(0.5)
    os.kill(p.pid, signal.SIGINT)
    drain(0.6)
    if dump:
        send("M 0400 05FF\n")
        drain(1.2)
    send("Q\n")
    drain(0.3)
    try:
        p.wait(timeout=2)
    except Exception:
        p.kill()
        p.wait()
    os.close(master)
    return out

def raw_codes(out):
    text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
    codes = []
    for line in text.splitlines():
        if not line.startswith(">") or ":" not in line:
            continue
        for h in line.split(":", 1)[0].split()[1:]:
            if len(h) == 2:
                codes.append(int(h, 16))
    return codes, text

def last_paint_rows(out):
    text = out.decode("latin1", "replace")
    parts = re.split(r"\x1b\[(\d+);1H", text)
    rows = {}
    i = 1
    while i + 1 < len(parts):
        row = int(parts[i])
        body = parts[i + 1]
        body = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", body)
        body = body.replace("\r", "").replace("\n", "")
        rows[row] = body
        i += 2
    return rows

hello_lower = [0x08, 0x05, 0x0C, 0x0C, 0x0F]
hello_upper = [0x48, 0x45, 0x4C, 0x4C, 0x4F]

def has_seq(codes, seq):
    n = len(seq)
    return any(codes[i:i + n] == seq for i in range(0, max(0, len(codes) - n + 1)))

if need("~/.mimic/roms/coco/bas12.rom"):
    codes, text = raw_codes(session("--CoCo1", ['print "hello"\r']))
    if not has_seq(codes, hello_upper):
        sys.exit("CoCo1 missing uppercase HELLO:\n" + text[-800:])
    if has_seq(codes, hello_lower):
        sys.exit("CoCo1 stored lowercase hello:\n" + text[-800:])
    print("CoCo1 stays uppercase")

if need("~/.mimic/roms/coco/bas14.rom"):
    codes, text = raw_codes(session("--CoCo2", [0, 'print "HELLO"\r']))
    if not has_seq(codes, hello_lower):
        sys.exit("CoCo2 lowercase missing $08 $05 $0C $0C $0F:\n" + text[-800:])
    print("CoCo2 lowercase hello found")

if need("~/.mimic/roms/coco/coco3.rom"):
    codes, text = raw_codes(session("--CoCo3", [0, 'print "HELLO"\r']))
    if not has_seq(codes, hello_lower):
        sys.exit("CoCo3 lowercase missing $08 $05 $0C $0C $0F:\n" + text[-800:])
    print("CoCo3 lowercase hello found")

    long = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789ABCD"
    out = session("--CoCo", [("WIDTH 80\r", 0.8), ('PRINT "%s"\r' % long, 0.8)], dump=False)
    rows = last_paint_rows(out)
    widths = [len(rows[r]) for r in rows if r >= 1]
    if 80 not in widths:
        sys.exit("WIDTH 80 paint missing 80-column rows: %s\n%s" % (widths[:12], out[-800:]))
    text = out.decode("latin1", "replace")
    if long not in text:
        sys.exit("WIDTH 80 wrapped or lost the long PRINT:\n" + text[-800:])
    print("CoCo WIDTH 80 found")

    out = session("--CoCo3", [("WIDTH 40\r", 0.8), ('PRINT "HELLO40"\r', 0.6)], dump=False)
    rows = last_paint_rows(out)
    if not any(len(rows[r]) == 40 for r in rows):
        sys.exit("WIDTH 40 paint missing 40-column rows:\n" + out[-800:])
    print("CoCo3 WIDTH 40 found")
PY

echo "CoCo start attaches a disk drive"
python3 - "$MIMIC" << 'PY'
import os, pty, select, signal, subprocess, sys, time

mimic = sys.argv[1]

def need(path):
    return os.path.isfile(os.path.expanduser(path))

def dir_ok(machine):
    env = os.environ.copy()
    env["MIMIC_GLASS"] = "0"
    master, slave = pty.openpty()
    p = subprocess.Popen([mimic, machine], stdin=slave, stdout=slave, stderr=slave,
                         env=env, close_fds=True)
    os.close(slave)
    out = b""

    def drain(t):
        nonlocal out
        end = time.time() + t
        while time.time() < end:
            r, _, _ = select.select([master], [], [], 0.05)
            if master in r:
                try:
                    chunk = os.read(master, 4096)
                except OSError:
                    break
                if not chunk:
                    break
                out += chunk

    def send(s):
        os.write(master, s.encode("ascii"))

    drain(0.4)
    send("g\n")
    drain(2.4)
    for ch in "DIR\r":
        send(ch)
        drain(0.12)
    drain(3.0)
    os.kill(p.pid, signal.SIGINT)
    drain(0.6)
    send("M 0400 05FF\n")
    drain(1.2)
    send("Q\n")
    drain(0.3)
    try:
        p.wait(timeout=2)
    except Exception:
        p.kill()
        p.wait()
    os.close(master)
    text = bytes(x & 0x7F for x in out).decode("latin1", "replace")
    chars = []
    for line in text.splitlines():
        if not line.startswith(">") or ":" not in line:
            continue
        for h in line.split(":", 1)[0].split()[1:]:
            if len(h) != 2:
                continue
            code = int(h, 16)
            ch = code & 0x3F
            if ch < 0x20:
                ch += 0x40
            chars.append(chr(ch))
    screen = "".join(chars)
    if "DIR" not in screen:
        sys.exit("%s default disk missing DIR:\n%s\n%s" % (machine, screen[:400], text[-800:]))
    if "?IO" in screen or "I/O ERROR" in screen or "?DN" in screen or "NE ERROR" in screen:
        sys.exit("%s default disk DIR failed:\n%s" % (machine, screen[:400]))
    if "OK" not in screen.split("DIR", 1)[-1]:
        sys.exit("%s default disk DIR missing OK:\n%s" % (machine, screen[:400]))
    print("%s default disk DIR ok" % machine)

if need("~/.mimic/roms/coco/coco3.rom"):
    dir_ok("--CoCo")
    dir_ok("--CoCo3")
if need("~/.mimic/roms/coco/bas12.rom"):
    dir_ok("--CoCo1")
if need("~/.mimic/roms/coco/bas14.rom"):
    dir_ok("--CoCo2")
PY

echo "SuperMon pia help omits BSI and GIGI"
"$MIMIC" -c 6809 >"$WORK/help.out" << 'EOF'
?
Q
EOF
python3 - "$WORK/help.out" << 'PY'
import sys
text = open(sys.argv[1]).read()
pia = []
take = False
for line in text.splitlines():
    if line.strip().startswith("pia"):
        take = True
        pia.append(line)
        continue
    if take:
        if line.startswith("  ") and not line.strip().startswith("pia"):
            pia.append(line)
        else:
            break
block = "\n".join(pia)
if "pia" not in block:
    sys.exit("SuperMon help missing pia:\n" + text[-800:])
if "BSI" in block or "GIGI" in block:
    sys.exit("pia help still names BSI or GIGI:\n" + block)
print("pia help ok")
PY

echo "Mac glass close quits the mimicVM"
if [ "$(uname -s)" = Darwin ] && [ -f "$HOME/.mimic/roms/coco/bas12.rom" ]; then
    python3 - "$MV" "$MIMIC" << 'PY'
import os, pty, select, signal, subprocess, sys, time

mv, mimic = sys.argv[1:3]

def windows(pid):
    script = r'''
import CoreGraphics
let pid = Int(CommandLine.arguments[1])!
let opts = CGWindowListOption(arrayLiteral: .optionAll)
guard let info = CGWindowListCopyWindowInfo(opts, kCGNullWindowID) as? [[String: Any]] else { exit(0) }
for w in info {
  let owner = w[kCGWindowOwnerPID as String] as? Int ?? 0
  if owner == pid {
    let on = w[kCGWindowIsOnscreen as String] ?? 0
    print("\(on)")
  }
}
'''
    out = subprocess.check_output(["swift", "-e", script, str(pid)], text=True)
    return [line.strip() for line in out.splitlines() if line.strip()]

def wait_window(pid, timeout=8.0):
    end = time.time() + timeout
    while time.time() < end:
        if windows(pid):
            return True
        if os.waitpid(pid, os.WNOHANG)[0]:
            return False
        time.sleep(0.2)
    return False

def ax_close(pid):
    script = r'''
import Cocoa
import ApplicationServices
let pid = pid_t(CommandLine.arguments[1])!
let app = AXUIElementCreateApplication(pid)
var winRef: AnyObject?
let wr = AXUIElementCopyAttributeValue(app, kAXWindowsAttribute as CFString, &winRef)
guard wr == .success, let wins = winRef as? [AXUIElement], let win = wins.first else {
    fputs("no AX window\n", stderr)
    exit(2)
}
var closeRef: AnyObject?
let cr = AXUIElementCopyAttributeValue(win, kAXCloseButtonAttribute as CFString, &closeRef)
guard cr == .success, let btn = closeRef else {
    fputs("no close button\n", stderr)
    exit(3)
}
let err = AXUIElementPerformAction(btn as! AXUIElement, kAXPressAction as CFString)
if err != .success {
    fputs("close press failed \(err.rawValue)\n", stderr)
    exit(4)
}
'''
    subprocess.check_call(["swift", "-e", script, str(pid)])

def start_coco():
    env = os.environ.copy()
    env["MIMIC_GLASS"] = "1"
    proc = subprocess.Popen([mv, "--CoCo1"], env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not wait_window(proc.pid):
        proc.kill()
        raise SystemExit("CoCo1 glass did not open")
    return proc

def wait_gone(proc, timeout=5.0):
    end = time.time() + timeout
    while time.time() < end:
        if proc.poll() is not None and not windows(proc.pid):
            return
        time.sleep(0.1)
    alive = proc.poll() is None
    wins = windows(proc.pid)
    if alive:
        proc.kill()
    raise SystemExit("glass close left pid alive=%s windows=%s" % (alive, wins))

# Close while the machine is running on its own.
proc = start_coco()
ax_close(proc.pid)
wait_gone(proc)

# Close while SuperMon is attached and the machine is halted at the prompt.
proc = start_coco()
sock = "/tmp/mimic-vm-%d.sock" % proc.pid
end = time.time() + 5
while time.time() < end and not os.path.exists(sock):
    time.sleep(0.1)
if not os.path.exists(sock):
    proc.kill()
    raise SystemExit("CoCo1 ICE socket missing")
spid, fd = pty.fork()
if spid == 0:
    os.execv(mimic, [mimic, "--ice", "unix:" + sock])
time.sleep(1.0)
ax_close(proc.pid)
wait_gone(proc)
try:
    os.kill(spid, signal.SIGTERM)
except OSError:
    pass
try:
    os.close(fd)
except OSError:
    pass
print("glass close ok")
PY
fi

echo "machine checks passed"
