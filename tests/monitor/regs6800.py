#!/usr/bin/env python3
"""6800 SuperMon shows only the 6800 registers."""

import argparse
import os
import re
import subprocess
import sys


NAMES_6800 = re.compile(r"(?m)^ PC   CC HINZVC A  B  X    SP\s*$")
VALS_6800 = re.compile(
    r"(?m)^;[0-9A-Fa-f]{4} [0-9A-Fa-f]{2} [HINZVC.]{6} "
    r"[0-9A-Fa-f]{2} [0-9A-Fa-f]{2} [0-9A-Fa-f]{4} [0-9A-Fa-f]{4}\s*$"
)
WIDE = re.compile(r"EFHINZVC|  E  |  F  | DP |  Y  |  U  |  V  | MD")


def run(cmd, script):
    proc = subprocess.run(
        cmd,
        input=script,
        text=True,
        capture_output=True,
        timeout=8,
    )
    return proc.stdout + proc.stderr, proc.returncode


def check(label, out, rc):
    fails = []
    if rc != 0:
        fails.append(f"{label}: exit {rc}")
    if NAMES_6800.search(out) is None:
        fails.append(f"{label}: missing 6800 register names")
    if VALS_6800.search(out) is None:
        fails.append(f"{label}: missing 6800 register values")
    if WIDE.search(out):
        fails.append(f"{label}: 6809/6309 register columns still printed")
    if ";1234 D0 .I.... 55 66 7777 8888" not in out:
        fails.append(f"{label}: named 6800 register edit did not stick")
    return fails


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", required=True)
    ap.add_argument("--mimic", default=None)
    args = ap.parse_args()
    if not os.path.isfile(args.binary) or not os.access(args.binary, os.X_OK):
        print(f"binary is not executable: {args.binary}")
        return 1

    script = (
        "r\n"
        "; PC=1234 CC=D0 A=55 B=66 X=7777 SP=8888\n"
        "r\n"
        "; Y=1111 U=2222 DP=33 E=44\n"
        "r\n"
        "x\n"
    )
    fails = []
    out, rc = run([args.binary, "-c", "6800", "-i"], script)
    fails.extend(check("mimic -c 6800", out, rc))

    if args.mimic:
        if not os.path.isfile(args.mimic) or not os.access(args.mimic, os.X_OK):
            print(f"mimic is not executable: {args.mimic}")
            return 1
        out, rc = run([args.mimic, "-c", "6800"], script)
        fails.extend(check("mimic -c 6800", out, rc))

    nine, rc = run([args.binary, "-c", "6309", "-i"], "r\nx\n")
    if rc != 0:
        fails.append(f"mimic 6309: exit {rc}")
    if " PC   CC EFHINZVC " not in nine:
        fails.append("6809 register names changed")
    if "HINZVC" in nine and "EFHINZVC" not in nine:
        fails.append("6809 printed the 6800 flag letters")

    if fails:
        print(f"FAIL {len(fails)}")
        for msg in fails:
            print(f"  {msg}")
        print(out)
        return 1
    print("PASS 6800 registers")
    return 0


if __name__ == "__main__":
    sys.exit(main())
