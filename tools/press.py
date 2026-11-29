#!/usr/bin/env python3
"""
Presses the button of the board on the test fixture
(tools/press-fixture/main.py on an ESP32 running MicroPython), through
its USB serial port.

    python3 tools/press.py COM4 press          # one press
    python3 tools/press.py COM4 press 400      # held for 400 ms
    python3 tools/press.py COM4 hold           # until release
    python3 tools/press.py COM4 release
    python3 tools/press.py COM4 ping

Needs pyserial. Tests can import press() instead.
"""

import sys
import time

import serial


def press(port: str, command: str = "press", timeout: float = 70.0) -> None:
    """Sends one command and waits for the fixture's answer."""
    link = serial.Serial()
    link.port, link.baudrate, link.timeout = port, 115200, timeout
    # ESP32 dev boards reset on DTR/RTS; keep both off so opening the port
    # does not reset it (which would also undo a "hold").
    link.dtr = False
    link.rts = False
    with link:      # opens the port
        time.sleep(0.1)
        link.reset_input_buffer()
        link.write((command + "\n").encode())
        # skip anything else the ESP32 prints, such as its boot banner
        answer = ""
        deadline = time.monotonic() + timeout
        while answer not in ("ok", "error") and time.monotonic() < deadline:
            answer = link.readline().decode(errors="replace").strip()
    if answer != "ok":
        raise RuntimeError(f"fixture answered {answer!r} to {command!r}")


def main() -> None:
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    press(sys.argv[1], " ".join(sys.argv[2:]))
    print("ok")


if __name__ == "__main__":
    main()
