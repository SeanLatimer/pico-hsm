"""
Checks the hardware rig itself (see rig.py): presses reach the firmware,
no press times out, and SWD brings the board back from BOOTSEL. Needs a
test build with PICOKEYS_PRESENCE_TEST_GPIO.
"""

import time

import pytest

from smartcard.System import readers

RESCUE_AID = [0xA0, 0x58, 0x3F, 0xC1, 0x9B, 0x7E, 0x4F, 0x21]
SW_CONDITIONS_NOT_SATISFIED = 0x6985


def rescue():
    """A connection to the rescue applet."""
    for r in readers():
        if "pico-hsm" in str(r):
            c = r.createConnection()
            c.connect()
            _, sw1, sw2 = c.transmit([0x00, 0xA4, 0x04, 0x04, len(RESCUE_AID)] + RESCUE_AID)
            assert (sw1, sw2) == (0x90, 0x00)
            return c
    raise RuntimeError("no pico-hsm reader")


def button_counters(c):
    data, sw1, sw2 = c.transmit([0x80, 0x1E, 0x07, 0x00, 0x00])
    assert (sw1, sw2) == (0x90, 0x00)
    return int.from_bytes(bytes(data[0:4]), "big"), int.from_bytes(bytes(data[4:8]), "big")


def test_no_press_times_out(rig):
    c = rescue()
    start = time.monotonic()
    _, sw1, sw2 = c.transmit([0x80, 0x1F, 0x01, 0x00])      # REBOOT_BOOTSEL, gated
    waited = time.monotonic() - start
    assert (sw1 << 8 | sw2) == SW_CONDITIONS_NOT_SATISFIED
    assert 10 < waited < 40, f"refused after {waited:.1f} s"
    assert rig.card_present()


def test_press_approves_and_swd_recovers(rig):
    c = rescue()
    with rig.press_after(1.0):
        try:
            c.transmit([0x80, 0x1F, 0x01, 0x00])    # reboots before answering
        except Exception:
            pass
    time.sleep(2)
    assert not rig.card_present(), "the press did not reach the firmware"
    rig.reset()
    time.sleep(1.5)     # the firmware polls the button from one second after boot
    after_polls, after_failures = button_counters(rescue())
    assert after_failures == 0
    assert after_polls > 0


def test_uart_log_reaches_the_host(rig):
    """The probe's UART carries the firmware's log; a healthy boot prints
    nothing, so bytes are put out of the board's UART over SWD instead."""
    if not rig.log_port:
        pytest.skip("PICO_HSM_RIG_LOG not set")
    rig.take_log()
    marker = b"rig-uart-check\r\n"
    rig.uart_send(marker)
    deadline = time.monotonic() + 2
    while time.monotonic() < deadline and "rig-uart-check" not in rig.peek_log():
        time.sleep(0.1)
    assert "rig-uart-check" in rig.take_log(), (
        f"nothing on {rig.log_port}: check the probe's yellow lead (its RX) is on GP0, physical pin 1")
