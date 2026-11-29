# Presses the BOOT button (or, on a test build, the test press pin) of an
# RP2350 board for tests, from an ESP32 running MicroPython, driven over USB
# serial by tools/press.py. Copy to the ESP32 as main.py:
#     mpremote connect COM4 cp tools/press-fixture/main.py :main.py
#
# Wiring:
#   ESP32 GPIO 18 -> 402 ohm resistor -> the press input (test build: Pico 2 GP15)
#   ESP32 GND     -> board GND
#
# The pin is open drain: a press pulls the line low, a release lets go. It
# is never driven high. Keep the ESP32 powered whenever the board is: an
# unpowered pin can hold the line low.
#
# Commands, one per line, each answered "ok" or "error":
#   press [ms]   press for ms (default 150), then release
#   hold         press until "release"
#   release      let go
#   ping         check the link

import sys
import time
from machine import Pin

PRESS_PIN = 18          # not an ESP32 strapping pin
DEFAULT_PRESS_MS = 150
MAX_PRESS_MS = 60000

pin = Pin(PRESS_PIN, Pin.OPEN_DRAIN, value=1)   # released from the start


def release():
    pin.value(1)        # open drain: 1 lets go


def press():
    pin.value(0)


def handle(line):
    words = line.split()
    if not words:
        return None
    cmd = words[0]
    if cmd == "ping" and len(words) == 1:
        return "ok"
    if cmd == "hold" and len(words) == 1:
        press()
        return "ok"
    if cmd == "release" and len(words) == 1:
        release()
        return "ok"
    if cmd == "press" and len(words) <= 2:
        ms = DEFAULT_PRESS_MS
        if len(words) == 2:
            try:
                ms = int(words[1])
            except ValueError:
                return "error"
            if ms <= 0 or ms > MAX_PRESS_MS:
                return "error"
        press()
        time.sleep_ms(ms)
        release()
        return "ok"
    return "error"


while True:
    line = sys.stdin.readline()
    answer = handle(line.strip())
    if answer:
        print(answer)
