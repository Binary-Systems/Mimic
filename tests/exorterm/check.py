#!/usr/bin/env python3
"""EXORterm cases that run against a linked EXORciser.

Headless cases type on the EXORterm stdin of the terminal mimicVM. An
interactive session opens its own glass. EXORciser output arrives on
the EXORterm ACIA and is drawn at $E080. These cases boot that pair,
type on the EXORterm, and read the screen.
"""

from __future__ import annotations

import argparse
import os
import pty
import select
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time


ICE_MEM_R = 1
ICE_REG_R = 3
ICE_GO = 8
ICE_HALT = 9
ICE_RESET = 10

VRAM = 0xE080
COLS = 80
ROWS = 24


def rom_root():
    env = os.environ.get("MIMIC_ROMS")
    if env:
        return env
    home = os.path.expanduser("~/.mimic/roms")
    if os.path.isdir(home):
        return home
    return "roms"


def have_roms():
    root = rom_root()
    need = [
        os.path.join(root, "exorciser", "exbug09.bin"),
        os.path.join(root, "exorciser", "exbug.bin"),
        os.path.join(root, "exorterm", "51AW1018B25-U89-A000.BIN"),
        os.path.join(root, "disk", "mdos09.dsk"),
        os.path.join(root, "disk", "mdos.dsk"),
    ]
    return all(os.path.isfile(p) for p in need)


def seven(data):
    return bytes(b & 0x7F for b in data)


def exorterm_glyph(code, non_display):
    """Decode one EXORterm cell. Bit 7 marks a FAC; $E8 hides the rest of the line."""
    if code & 0x80:
        return " ", bool(code & 0x08)
    if non_display:
        return " ", non_display
    c = code & 0x7F
    return (chr(c) if 32 <= c < 127 else " "), non_display


def vt100_glass(data, cols=84, rows=24):
    """Render host paint the way GIGI does: LF moves down and keeps the column."""
    screen = [[" "] * cols for _ in range(rows)]
    row = 0
    col = 0
    i = 0
    text = data.decode("latin1", "replace")
    while i < len(text):
        ch = text[i]
        if ch == "\033":
            i += 1
            if i < len(text) and text[i] == "[":
                i += 1
                params = ""
                while i < len(text) and not text[i].isalpha():
                    params += text[i]
                    i += 1
                cmd = text[i] if i < len(text) else ""
                if cmd == "H":
                    parts = [p for p in params.split(";") if p]
                    row = (int(parts[0]) - 1) if parts else 0
                    col = (int(parts[1]) - 1) if len(parts) > 1 else 0
                    row = 0 if row < 0 else min(row, rows - 1)
                    col = 0 if col < 0 else min(col, cols - 1)
                elif cmd == "K":
                    for x in range(col, cols):
                        screen[row][x] = " "
                i += 1
                continue
            i += 1
            continue
        if ch == "\r":
            col = 0
        elif ch == "\n":
            if row + 1 < rows:
                row += 1
        elif ch == "\b":
            col = max(0, col - 1)
        elif 32 <= ord(ch) < 127:
            if col < cols:
                screen[row][col] = ch
            col += 1
            if col >= cols:
                col = cols - 1
        i += 1
    return "\n".join("".join(line).rstrip() for line in screen)


def screen_text(vram):
    lines = []
    for row in range(ROWS):
        raw = vram[row * COLS:(row + 1) * COLS]
        non_display = False
        chars = []
        for code in raw:
            glyph, non_display = exorterm_glyph(code, non_display)
            chars.append(glyph)
        lines.append("".join(chars).rstrip())
    return "\n".join(lines)


class Ice:
    def __init__(self, path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(5)
        self.sock.connect(path)

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass

    def _recvn(self, n):
        buf = b""
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise RuntimeError("ICE closed")
            buf += chunk
        return buf

    def xchg(self, cmd, addr=0, payload=b""):
        self.sock.sendall(bytes([cmd]) + struct.pack(">HH", addr, len(payload)) + payload)
        return self._reply(cmd)

    def _reply(self, expect):
        hdr = self._recvn(6)
        cmd, status = hdr[0], hdr[1]
        length = struct.unpack(">H", hdr[4:6])[0]
        body = self._recvn(length) if length else b""
        if cmd != expect:
            raise RuntimeError("ICE reply %d, expected %d" % (cmd, expect))
        return status, body

    def reset(self):
        self.xchg(ICE_RESET)

    def go(self):
        self.sock.sendall(bytes([ICE_GO]) + struct.pack(">HH", 0, 0))

    def halt(self):
        self.sock.sendall(bytes([ICE_HALT]) + struct.pack(">HH", 0, 0))
        status, body = self._reply(ICE_GO)
        return status, body

    def mem(self, addr, n):
        out = b""
        while n:
            chunk = min(256, n)
            _, body = self.xchg(ICE_MEM_R, addr, b"\x00" * chunk)
            out += body
            addr += chunk
            n -= chunk
        return out

    def vram(self):
        return self.mem(VRAM, COLS * ROWS)

    def screen(self):
        return screen_text(self.vram())


def wait_path(path, timeout=4.0):
    end = time.time() + timeout
    while time.time() < end:
        if os.path.exists(path):
            return
        time.sleep(0.05)
    raise RuntimeError("timed out waiting for %s" % path)


def kill_proc(proc):
    if proc is None:
        return
    if proc.poll() is None:
        proc.kill()
        try:
            proc.wait(timeout=2)
        except subprocess.TimeoutExpired:
            proc.kill()


class StandalonePair:
    """Two mimicVM processes: EXORciser ACIA linked to EXORterm ACIA."""

    def __init__(self, mv, work, cpu):
        self.mv = mv
        self.cpu = cpu
        self.link = os.path.join(work, "exor-%s.sock" % cpu)
        self.ice_path = os.path.join(work, "term-%s.ice" % cpu)
        self.ex = None
        self.term = None
        self.ice = None

    def start(self):
        for path in (self.link, self.ice_path):
            try:
                os.unlink(path)
            except FileNotFoundError:
                pass
        self.ex = subprocess.Popen(
            [self.mv, "-c", self.cpu, "--EXORciser", "--acia", "FCF4=unix:" + self.link],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        wait_path(self.link)
        self.term = subprocess.Popen(
            [self.mv, "-c", "6800", "--EXORterm",
             "--acia", "EF00=unix:" + self.link,
             "--ice", "unix:" + self.ice_path],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        wait_path(self.ice_path)
        self.ice = Ice(self.ice_path)
        self.ice.reset()
        self.ice.go()

    def stop(self):
        if self.ice:
            self.ice.close()
            self.ice = None
        kill_proc(self.term)
        kill_proc(self.ex)

    def halt_screen(self):
        self.ice.halt()
        text = self.ice.screen()
        return text

    def resume(self):
        self.ice.go()

    def type(self, keys, delay=0.08):
        if isinstance(keys, str):
            keys = keys.encode("ascii")
        for ch in keys:
            self.term.stdin.write(bytes([ch]))
            self.term.stdin.flush()
            time.sleep(delay)

    def wait_screen(self, needle, timeout=6.0):
        end = time.time() + timeout
        last = ""
        while time.time() < end:
            time.sleep(0.25)
            last = self.halt_screen()
            if needle in last:
                self.resume()
                return last
            self.resume()
        raise AssertionError("EXORterm screen missing %r:\n%s" % (needle, last))


class MimicPair:
    """mimic --EXORciser --EXORterm, SuperMon g, then dump EXORterm VRAM."""

    def __init__(self, mimic, args=None):
        self.mimic = mimic
        self.args = list(args) if args else ["--EXORciser", "--EXORterm"]
        self.autoboot = "--EXORdisk" in self.args
        self.proc = None
        self.out = b""

    def start(self):
        self.proc = subprocess.Popen(
            [self.mimic] + self.args,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        os.set_blocking(self.proc.stdout.fileno(), False)
        self._drain(0.4)
        if b"Mimic SuperMon" not in self.out:
            raise AssertionError("mimic did not start SuperMon:\n" + self._text())
        if self.autoboot:
            end = time.time() + 2.0
            while time.time() < end and b"Running from" not in self.out:
                self._drain(0.1)
            if b"Running from" not in self.out:
                raise AssertionError("mimic --EXORdisk did not auto-run:\n" + self._text())

    def stop(self):
        if self.proc and self.proc.poll() is None:
            try:
                self.proc.stdin.write(b"Q\n")
                self.proc.stdin.flush()
            except Exception:
                pass
            try:
                self.proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                kill_proc(self.proc)
        else:
            kill_proc(self.proc)

    def _text(self):
        return seven(self.out).decode("ascii", "replace")

    def _drain(self, timeout):
        end = time.time() + timeout
        while time.time() < end:
            ready, _, _ = select.select([self.proc.stdout], [], [], 0.05)
            if self.proc.stdout in ready:
                try:
                    chunk = os.read(self.proc.stdout.fileno(), 4096)
                except BlockingIOError:
                    continue
                if not chunk:
                    break
                self.out += chunk

    def go(self):
        before = self._text().count("Running from")
        self.proc.stdin.write(b"g\n")
        self.proc.stdin.flush()
        end = time.time() + 2.0
        while time.time() < end:
            self._drain(0.1)
            if self._text().count("Running from") > before:
                return
        raise RuntimeError("mimic g did not start:\n" + self._text()[-800:])

    def type(self, keys, delay=0.08):
        if isinstance(keys, str):
            keys = keys.encode("ascii")
        for ch in keys:
            self.proc.stdin.write(bytes([ch]))
            self.proc.stdin.flush()
            time.sleep(delay)

    def _since_run(self):
        text = self._text()
        at = text.rfind("Running from")
        return text[at:] if at >= 0 else text

    def halt(self):
        tail = self._since_run()
        if "Running from" in tail and ("Halted at" in tail or "Break (SIGINT)" in tail):
            return
        os.kill(self.proc.pid, signal.SIGINT)
        end = time.time() + 8.0
        while time.time() < end:
            self._drain(0.1)
            tail = self._since_run()
            if ("Halted at" in tail or "Break (SIGINT)" in tail) and "\n;" in tail:
                # SuperMon and the EXORterm share this pipe. A key that
                # arrived after the break is a monitor line, not a key.
                self.proc.stdin.write(b"\n")
                self.proc.stdin.flush()
                self._drain(0.2)
                return
        raise RuntimeError("mimic g did not halt:\n" + self._text()[-800:])

    def select(self, n):
        before = len(self.out)
        self.proc.stdin.write(("vm %d\n" % n).encode("ascii"))
        self.proc.stdin.flush()
        end = time.time() + 2.0
        while time.time() < end:
            self._drain(0.1)
            added = seven(self.out[before:]).decode("ascii", "replace")
            if "\n;" in added or added.startswith(";"):
                return
        raise RuntimeError("vm %d did not select that mimicVM:\n" % n + self._text()[-800:])

    def dump_screen(self):
        self.select(1)
        before = len(self.out)
        self.proc.stdin.write(b"M E080 E7FF\n")
        self.proc.stdin.flush()
        end = time.time() + 3.0
        dump = ""
        while time.time() < end:
            self._drain(0.1)
            dump = seven(self.out[before:]).decode("ascii", "replace")
            if ">E7F8" in dump:
                break
        else:
            raise RuntimeError("EXORterm screen dump missing:\n" + dump[-800:])
        chars = []
        raw = []
        for line in dump.splitlines():
            if not line.startswith(">") or ":" not in line:
                continue
            left, right = line.split(":", 1)
            chars.append(right)
            for tok in left.split()[1:]:
                if len(tok) == 2:
                    try:
                        raw.append(int(tok, 16))
                    except ValueError:
                        pass
        text = "\n".join(chars)
        decoded = screen_text(bytes(raw[:COLS * ROWS])) if len(raw) >= COLS * ROWS else ""
        return text + "\n" + decoded + "\n" + dump

    def wait_screen(self, needle, timeout=6.0):
        end = time.time() + timeout
        last = ""
        while time.time() < end:
            # Leave the pair running long enough for typed keys to leave
            # the shared SuperMon/EXORterm pipe before the break.
            time.sleep(0.8)
            self.halt()
            last = self.dump_screen()
            self.select(0)
            if needle in last:
                self.go()
                return last
            self.go()
        raise AssertionError("EXORterm screen missing %r:\n%s" % (needle, last))


def fail(name, message):
    print("FAIL %s" % name)
    print(message)
    return False


def pass_(name):
    print("PASS %s" % name)
    return True


def case_6809_banner(mv, work):
    name = "6809 EXORciser banner on EXORterm"
    pair = StandalonePair(mv, work, "6809")
    try:
        pair.start()
        text = pair.wait_screen("*E")
        if "EXBUG09" not in text:
            return fail(name, "EXORterm screen missing EXBUG banner:\n" + text)
        if "EXBUG09 2.1h" in text or "\nh\n" in text or text.startswith("h"):
            return fail(name, "EXORterm FAC $E8 displayed as h:\n" + text)
        return pass_(name)
    except Exception as exc:
        return fail(name, str(exc))
    finally:
        pair.stop()


def case_6809_keyboard_echo(mv, work):
    name = "EXORterm keyboard reaches 6809 EXBUG"
    pair = StandalonePair(mv, work, "6809")
    try:
        pair.start()
        pair.wait_screen("EXBUG09")
        pair.type("MDOS\r")
        text = pair.wait_screen("MDOS09", timeout=8.0)
        if "MDOS" not in text:
            return fail(name, "typed MDOS did not appear:\n" + text)
        return pass_(name)
    except Exception as exc:
        return fail(name, str(exc))
    finally:
        pair.stop()


def case_6809_rubout(mv, work):
    name = "6809 MDOS DEL backspace on EXORterm"
    pair = StandalonePair(mv, work, "6809")
    try:
        pair.start()
        pair.wait_screen("EXBUG09")
        pair.type("MDOS\r")
        pair.wait_screen("MDOS09", timeout=8.0)
        pair.type("DIX")
        pair.type(b"\x08")
        pair.type("R\r")
        text = pair.wait_screen("TOTAL DIRECTORY", timeout=8.0)
        if "DISK I.D." not in text and "DRIVE" not in text:
            return fail(name, "DEL backspace did not produce DIR:\n" + text)
        pair.type(b"\x03")
        time.sleep(0.4)
        pair.type("DIR\r")
        text = pair.wait_screen("TOTAL DIRECTORY", timeout=8.0)
        if "DISK I.D." not in text and "DRIVE" not in text:
            return fail(name, "BREAK left MDOS unable to run DIR:\n" + text)
        return pass_(name)
    except Exception as exc:
        return fail(name, str(exc))
    finally:
        pair.stop()


def case_6809_mdos_dir(mv, work):
    name = "6809 MDOS DIR on EXORterm"
    pair = StandalonePair(mv, work, "6809")
    try:
        pair.start()
        pair.wait_screen("EXBUG09")
        pair.type("MDOS\r")
        pair.wait_screen("MDOS09", timeout=8.0)
        pair.type("DIR\r")
        text = pair.wait_screen("TOTAL DIRECTORY", timeout=8.0)
        if "DISK I.D." not in text and "DRIVE" not in text:
            return fail(name, "DIR header missing:\n" + text)
        return pass_(name)
    except Exception as exc:
        return fail(name, str(exc))
    finally:
        pair.stop()


def case_6800_mdos_dir(mv, work):
    name = "6800 EXORciser MDOS DIR on EXORterm"
    pair = StandalonePair(mv, work, "6800")
    try:
        pair.start()
        pair.wait_screen("EXBUG 1.1")
        # 6800 EXBUG commands are four characters and are not CR-terminated.
        pair.type("MAID")
        pair.wait_screen("MAID", timeout=4.0)
        pair.type("E800;G")
        pair.wait_screen("MDOS", timeout=8.0)
        pair.type("DIR\r")
        text = pair.wait_screen("TOTAL DIRECTORY", timeout=8.0)
        if "MDOS" not in text:
            return fail(name, "6800 MDOS banner missing:\n" + text)
        return pass_(name)
    except Exception as exc:
        return fail(name, str(exc))
    finally:
        pair.stop()


def case_mimic_pair(mimic):
    name = "mimic EXORciser EXORterm MDOS DIR"
    pair = MimicPair(mimic)
    try:
        pair.start()
        pair.go()
        pair.wait_screen("EXBUG09")
        pair.type("MDOS\r")
        time.sleep(1.0)
        pair.wait_screen("MDOS09", timeout=8.0)
        pair.type("DIR\r")
        time.sleep(1.0)
        text = pair.wait_screen("DISK I.D.", timeout=10.0)
        if "DRIVE" not in text and "TOTAL DIRECTORY" not in text:
            return fail(name, "mimic pair screen missing DIR:\n" + text)
        return pass_(name)
    except Exception as exc:
        return fail(name, str(exc))
    finally:
        pair.stop()


def case_mimic_exordisk(mimic, work):
    name = "mimic EXORciser EXORterm EXORdisk boots MDOS"
    diskdir = os.path.join(work, "exordisk")
    os.makedirs(diskdir, exist_ok=True)
    pair = MimicPair(mimic, ["--EXORciser", "--EXORterm", "--EXORdisk", diskdir])
    try:
        pair.start()
        text = pair.wait_screen("MDOS09", timeout=8.0)
        if "EXBUG09" not in text:
            return fail(name, "auto-boot screen missing EXBUG09:\n" + text)
        if "EXBUG09 2.1h" in text or "MDOS09  3.04h" in text:
            return fail(name, "auto-boot screen showed FAC $E8 as h:\n" + text)
        pair.type("DIR\r")
        time.sleep(1.0)
        text = pair.wait_screen("DISK I.D.", timeout=10.0)
        if "DRIVE" not in text and "TOTAL DIRECTORY" not in text:
            return fail(name, "auto-boot DIR missing:\n" + text)
        return pass_(name)
    except Exception as exc:
        return fail(name, str(exc))
    finally:
        pair.stop()


def case_mimic_exordisk_tty(mimic):
    """A controlling terminal must keep the EXORterm running and paint MDOS."""
    name = "mimic EXORciser EXORterm EXORdisk paints MDOS on a terminal"
    pid = None
    fd = None
    try:
        pid, fd = pty.fork()
        if pid == 0:
            os.execv(mimic, [mimic, "--EXORciser", "--EXORterm", "--EXORdisk"])
        out = b""
        end = time.time() + 10.0
        while time.time() < end and b"MDOS09" not in out:
            ready, _, _ = select.select([fd], [], [], 0.2)
            if fd not in ready:
                continue
            try:
                chunk = os.read(fd, 8192)
            except OSError:
                break
            if not chunk:
                break
            out += chunk
        text = out.decode("latin1", "replace")
        glass = vt100_glass(out)
        if "MDOS09" not in glass:
            return fail(name, "terminal paint missing MDOS09 on a VT100 glass:\n" + glass)
        if "EXBUG09 2.1" not in glass:
            return fail(name, "terminal paint missing EXBUG09 at the left margin:\n" + glass)
        if "EXBUG09 2.1h" in glass or "MDOS09  3.04h" in glass:
            return fail(name, "terminal paint showed FAC $E8 as h:\n" + glass)
        os.write(fd, b"DIR\r")
        end = time.time() + 8.0
        while time.time() < end and b"DISK I.D." not in out and b"TOTAL DIRECTORY" not in out:
            ready, _, _ = select.select([fd], [], [], 0.2)
            if fd not in ready:
                continue
            try:
                chunk = os.read(fd, 8192)
            except OSError:
                break
            if not chunk:
                break
            out += chunk
        glass = vt100_glass(out)
        if "DISK I.D." not in glass and "TOTAL DIRECTORY" not in glass:
            return fail(name, "terminal DIR missing from painted screen:\n" + glass)
        return pass_(name)
    except Exception as exc:
        return fail(name, str(exc))
    finally:
        if pid:
            try:
                os.kill(pid, signal.SIGINT)
            except OSError:
                pass
            time.sleep(0.2)
            try:
                os.kill(pid, signal.SIGTERM)
            except OSError:
                pass
            try:
                os.waitpid(pid, 0)
            except OSError:
                pass
        if fd is not None:
            try:
                os.close(fd)
            except OSError:
                pass


def case_glass_select(mv):
    name = "EXORterm glass decode and selection text"
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(mv))))
    src = os.path.join(root, "mimic", "src")
    helper = os.path.join(root, "tests", "exorterm", "glass_select.c")
    glass = os.path.join(src, "glass.c")
    out = os.path.join(tempfile.gettempdir(), "mimic-glass-select")
    try:
        built = subprocess.run(
            ["cc", "-std=c11", "-Wall", "-Wextra", "-I", src, "-o", out, helper, glass],
            capture_output=True,
            text=True,
        )
        if built.returncode != 0:
            return fail(name, built.stderr or built.stdout)
        ran = subprocess.run([out], capture_output=True, text=True)
        if ran.returncode != 0 or "glass_select ok" not in ran.stdout:
            return fail(name, ran.stderr or ran.stdout)
        return pass_(name)
    except Exception as exc:
        return fail(name, str(exc))
    finally:
        try:
            os.unlink(out)
        except OSError:
            pass


def case_mimic_exordisk_6800(mimic):
    name = "mimic 6800 EXORciser EXORterm EXORdisk boots MDOS"
    pair = MimicPair(mimic, ["-c", "6800", "--EXORciser", "--EXORterm", "--EXORdisk"])
    try:
        pair.start()
        text = pair.wait_screen("MDOS", timeout=8.0)
        if "EXBUG" not in text:
            return fail(name, "6800 auto-boot screen missing EXBUG:\n" + text)
        pair.type("DIR\r")
        time.sleep(1.0)
        text = pair.wait_screen("TOTAL DIRECTORY", timeout=10.0)
        if "MDOS" not in text:
            return fail(name, "6800 auto-boot DIR missing MDOS:\n" + text)
        return pass_(name)
    except Exception as exc:
        return fail(name, str(exc))
    finally:
        pair.stop()


def main():
    parser = argparse.ArgumentParser(description="EXORterm tests against an EXORciser")
    parser.add_argument("--mimicvm", default="mimic/bin/mimicVM")
    parser.add_argument("--mimic", default="mimic/bin/mimic")
    parser.add_argument("--require-roms", action="store_true")
    args = parser.parse_args()

    os.environ["MIMIC_GLASS"] = "0"

    results = []
    results.append(case_glass_select(args.mimicvm))

    if not have_roms():
        msg = "EXORciser or EXORterm ROM cache missing under %s" % rom_root()
        if args.require_roms:
            print(msg)
            failed = results.count(False)
            print("EXORterm/EXORciser cases: %d passed, %d failed" % (results.count(True), failed))
            return 1
        print(msg + "; skip EXORterm/EXORciser cases")
        failed = results.count(False)
        print("EXORterm/EXORciser cases: %d passed, %d failed" % (results.count(True), failed))
        return 1 if failed else 0

    work = tempfile.mkdtemp(prefix="mimic-exorterm-")
    try:
        results.append(case_6809_banner(args.mimicvm, work))
        results.append(case_6809_keyboard_echo(args.mimicvm, work))
        results.append(case_6809_rubout(args.mimicvm, work))
        results.append(case_6809_mdos_dir(args.mimicvm, work))
        results.append(case_6800_mdos_dir(args.mimicvm, work))
        results.append(case_mimic_pair(args.mimic))
        results.append(case_mimic_exordisk(args.mimic, work))
        results.append(case_mimic_exordisk_tty(args.mimic))
        results.append(case_mimic_exordisk_6800(args.mimic))
    finally:
        for name in os.listdir(work):
            try:
                os.unlink(os.path.join(work, name))
            except OSError:
                pass
        try:
            os.rmdir(work)
        except OSError:
            pass

    failed = results.count(False)
    print("EXORterm/EXORciser cases: %d passed, %d failed" % (results.count(True), failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
