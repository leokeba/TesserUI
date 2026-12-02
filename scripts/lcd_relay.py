"""Bridges a node's serial console to a program speaking API envelopes on
stdin/stdout: build/tesserui_lcd_relay, the LVGL renderer on the host
(test/lcd_relay.cpp has the details).

    uv run --with pyserial python scripts/lcd_relay.py PORT -- PROGRAM [ARGS...]

The port opens without resetting the board (DTR and RTS stay released).
"""

import subprocess
import sys
import threading

import serial


def main():
    if len(sys.argv) < 4 or sys.argv[2] != "--":
        sys.exit(__doc__)
    s = serial.Serial()
    s.port = sys.argv[1]
    s.baudrate = 115200
    s.timeout = 0.05
    s.dtr = False
    s.rts = False
    s.open()
    p = subprocess.Popen(sys.argv[3:], stdin=subprocess.PIPE, stdout=subprocess.PIPE)

    def up():
        for line in p.stdout:
            s.write(line)

    threading.Thread(target=up, daemon=True).start()
    try:
        while p.poll() is None:
            d = s.read(4096)
            if d:
                p.stdin.write(d)
                p.stdin.flush()
    except BrokenPipeError:
        pass
    sys.exit(p.wait())


if __name__ == "__main__":
    main()
