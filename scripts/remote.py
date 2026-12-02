"""Opens pages on an LCD remote (examples/idf/lcd_remote) over its console,
one after another, and reports for each: whether the board crashed (its
panic, decoded with --elf), the lowest free heap while the page was shown,
and the UI task's lowest free stack. For pages that crash or run out of
memory on the board but not on the host (docs: AGENTS.md, "LVGL and C++
renderer gotchas").

    uv run --with pyserial python scripts/remote.py /dev/cu.wchusbserial1120 \\
        --node soleil --elf <build>/tesserui_lcd_remote.elf \\
        /peers/soleil/drivers /peers/soleil/sys/network

Opening the port doesn't reset the board (DTR and RTS stay released);
--reset does, for a clean start. --node waits until that peer answers
before the first page, and again after a crash. Every line the console
printed goes to --log.
"""

import argparse
import glob
import json
import os
import re
import subprocess
import sys
import time

import serial


class Console:
    def __init__(self, port, log):
        self.s = serial.Serial()
        self.s.port = port
        self.s.baudrate = 115200
        self.s.timeout = 0.05
        self.s.dtr = False  # released: opening the port leaves the board running
        self.s.rts = False
        self.s.open()
        self.buf = b""  # everything since the last mark()
        self.lines = []
        self.log = open(log, "ab") if log else None
        self.next_id = 1000
        self.replies = {}

    def reset(self):
        self.s.rts = True  # EN low
        time.sleep(0.1)
        self.s.rts = False

    def pump(self, seconds):
        end = time.time() + seconds
        while True:
            d = self.s.read(4096)
            if d:
                self.buf += d
                if self.log:
                    self.log.write(d)
                    self.log.flush()
                self._parse(d)
            if time.time() >= end:
                break

    def _parse(self, data):
        self._partial = getattr(self, "_partial", b"") + data
        while b"\n" in self._partial:
            line, self._partial = self._partial.split(b"\n", 1)
            line = line.strip()
            self.lines.append(line)
            if line.startswith(b"{"):
                try:
                    env = json.loads(line)
                except ValueError:
                    continue
                if "id" in env:
                    self.replies[env["id"]] = env

    def send(self, env):
        self.s.write((json.dumps(env) + "\n").encode())

    def request(self, op, path, body=None, timeout=3.0, **query):
        self.next_id += 1
        rid = self.next_id
        env = {"id": rid, "op": op, "path": path}
        if body is not None:
            env["body"] = body
        env.update(query)
        self.send(env)
        end = time.time() + timeout
        while time.time() < end and rid not in self.replies:
            self.pump(0.05)
        return self.replies.pop(rid, None)

    def value(self, path, timeout=3.0):
        r = self.request("get", path, timeout=timeout)
        return r["body"] if r and r.get("status") == "ok" else None

    def mark(self):
        self.buf = b""
        self.lines = []

    def crashed(self):
        return b"rst:" in self.buf or b"Guru Meditation" in self.buf or b"abort() was called" in self.buf


def addr2line():
    found = sorted(glob.glob(os.path.expanduser("~/.espressif/tools/xtensa-esp-elf/*/xtensa-esp-elf/bin/xtensa-esp32-elf-addr2line")))
    return found[-1] if found else "xtensa-esp32-elf-addr2line"


def panic_report(console, elf):
    out = []
    for line in console.lines:
        text = line.decode(errors="replace")
        if re.search(r"Guru Meditation|panic|abort\(\)|stack overflow|Debug exception reason|EXCVADDR", text):
            out.append("    " + text)
        if text.startswith("Backtrace:"):
            out.append("    " + text)
            if elf:
                pcs = re.findall(r"(0x4[0-9a-f]{7}):0x", text)
                try:
                    decoded = subprocess.run([addr2line(), "-pfiaC", "-e", elf] + pcs, capture_output=True, text=True).stdout
                except OSError as e:
                    decoded = f"(addr2line: {e})\n"
                for d in decoded.splitlines():
                    if d.startswith(" (inlined"):
                        continue
                    out.append("      " + re.sub(r"\(std::basic_string.*?\) at", " at", d)[:220])
    return "\n".join(out)


def wait_for(console, node, limit=90):
    end = time.time() + limit
    while time.time() < end:
        r = console.request("get", f"/peers/{node}", timeout=2.0, view="hash")
        if r and r.get("status") == "ok":
            return True
        console.pump(1.0)
    return False


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port")
    ap.add_argument("pages", nargs="+", help="paths to open, e.g. /peers/soleil/drivers")
    ap.add_argument("--node", help="a peer to wait for before the first page and after a crash")
    ap.add_argument("--elf", help="the firmware's ELF, to decode backtraces")
    ap.add_argument("--hold", type=float, default=8.0, help="seconds each page is shown (default 8)")
    ap.add_argument("--reset", action="store_true", help="reset the board first")
    ap.add_argument("--log", help="append the console's output to this file")
    args = ap.parse_args()

    c = Console(args.port, args.log)
    if args.reset:
        c.reset()
        c.pump(3.0)
    if args.node and not wait_for(c, args.node):
        sys.exit(f"{args.node} didn't answer")
    failures = 0
    for page in args.pages:
        c.mark()
        c.request("set", "/remote/open", page)
        lowest = None
        end = time.time() + args.hold
        while time.time() < end and not c.crashed():
            h = c.value("/remote/heap", timeout=0.5)
            if isinstance(h, int):
                lowest = h if lowest is None else min(lowest, h)
            c.pump(0.15)
        if c.crashed():
            failures += 1
            c.pump(2.0)  # the rest of the panic
            print(f"{page}: CRASHED (lowest heap seen {lowest})")
            print(panic_report(c, args.elf))
            if args.node:
                wait_for(c, args.node)
            continue
        shown = c.value("/remote/page")
        stack = c.value("/remote/minStack")
        heap = c.value("/remote/heap")
        note = "" if shown == page else f", showing {shown!r}"
        print(f"{page}: ok, heap {heap} (lowest {lowest}), stack free {stack}{note}", flush=True)
        c.request("set", "/remote/open", "back")
        c.pump(1.0)
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
