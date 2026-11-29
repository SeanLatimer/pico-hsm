"""
The hardware test rig: a Pico 2 running a test build, flashed and reset over
SWD (Raspberry Pi Debug Probe, OpenOCD), with its UART log on the probe's
serial port and presses from an ESP32 (tools/press-fixture) on the test
press pin (PICOKEYS_PRESENCE_TEST_GPIO).

Configured from the environment:
    PICO_HSM_RIG_OPENOCD   openocd executable with RP2350 support
    PICO_HSM_RIG_SCRIPTS   its scripts directory (default: next to the executable)
    PICO_HSM_RIG_PRESS     serial port of the ESP32, e.g. COM4
    PICO_HSM_RIG_LOG       serial port of the probe's UART, e.g. COM5 (optional)
    PICO_HSM_RIG_ELF       firmware to flash at the start of the session (optional;
                           tests/presence needs it for the symbol addresses)
    PICO_HSM_RIG_NM        arm-none-eabi-nm, to read those (default: on PATH)
"""

import os
import shutil
import socket
import subprocess
import sys
import threading
import time
import warnings
from contextlib import contextmanager

import serial
from smartcard.System import readers

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "tools"))
from press import press as fixture_command  # noqa: E402

READER_NAME = "pico-hsm"
UART0_DR = 0x40070000       # the UART stdio_init_all sets up, on GP0/GP1
WATCHDOG_CTRL = 0x400d8000
WATCHDOG_TRIGGER = 0x80000000
TCL_PORT = 6666


class Rig:
    def __init__(self, openocd, scripts, press_port, log_port=None, elf=None):
        self.openocd, self.scripts = openocd, scripts
        self.press_port, self.log_port, self.elf = press_port, log_port, elf
        self._log = bytearray()
        self._log_lock = threading.Lock()
        self._log_stop = threading.Event()
        self._log_thread = None
        self._server = None
        self._tcl = None
        self._tcl_lock = threading.Lock()

    @classmethod
    def from_env(cls):
        openocd = os.environ.get("PICO_HSM_RIG_OPENOCD")
        press_port = os.environ.get("PICO_HSM_RIG_PRESS")
        if not openocd or not press_port:
            return None
        scripts = os.environ.get("PICO_HSM_RIG_SCRIPTS") or os.path.join(os.path.dirname(openocd), "scripts")
        return cls(openocd, scripts, press_port, os.environ.get("PICO_HSM_RIG_LOG"),
                   os.environ.get("PICO_HSM_RIG_ELF"))

    # SWD

    def _ocd_args(self):
        return [self.openocd, "-s", self.scripts, "-f", "interface/cmsis-dap.cfg",
                "-f", "target/rp2350.cfg", "-c", "adapter speed 5000"]

    def _ocd(self, *commands, timeout=120):
        """Runs OpenOCD commands: through the server while it runs (the probe
        takes one OpenOCD at a time), otherwise in a new OpenOCD."""
        if self._tcl:
            return "\n".join(self.tcl(c) for c in commands if c not in ("init", "exit"))
        args = self._ocd_args()
        for c in commands:
            args += ["-c", c]
        r = subprocess.run(args, capture_output=True, text=True, timeout=timeout)
        out = r.stdout + r.stderr
        if r.returncode != 0:
            raise RuntimeError(f"openocd failed ({r.returncode}):\n{out[-2000:]}")
        return out

    def start_server(self):
        """Keeps one OpenOCD running, for reads many times a second."""
        if self._tcl:
            return
        args = self._ocd_args() + ["-c", f"tcl_port {TCL_PORT}", "-c", "gdb_port disabled",
                                   "-c", "telnet_port disabled", "-c", "init"]
        self._server = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        deadline = time.monotonic() + 15
        while True:
            try:
                self._tcl = socket.create_connection(("127.0.0.1", TCL_PORT), timeout=10)
                break
            except OSError:
                if self._server.poll() is not None or time.monotonic() > deadline:
                    self.stop_server()
                    raise RuntimeError("the OpenOCD server did not start")
                time.sleep(0.2)

    def stop_server(self):
        if self._tcl:
            try:
                self.tcl("shutdown")
            except Exception:
                pass
            self._tcl.close()
            self._tcl = None
        if self._server:
            try:
                self._server.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self._server.kill()
            self._server = None

    def tcl(self, command):
        """One command through the server; returns what it printed."""
        return self._tcl_send(f"capture {{{command}}}")

    def _tcl_send(self, text):
        """Sends Tcl to the server; returns the value of the last command."""
        with self._tcl_lock:
            self._tcl.sendall(text.encode() + b"\x1a")
            reply = bytearray()
            while not reply.endswith(b"\x1a"):
                part = self._tcl.recv(4096)
                if not part:
                    raise RuntimeError("the OpenOCD server went away")
                reply += part
            return reply[:-1].decode(errors="replace")

    def flash(self, elf):
        """Writes, verifies and starts the firmware; no BOOTSEL needed."""
        path = os.path.abspath(elf).replace("\\", "/")
        self._ocd("init", f"program {path} verify", self._watchdog_reset(), "exit")
        try:
            self.wait_for_card(15)
        except RuntimeError:
            # About one flash in six the board's USB never enumerates after
            # this reset (TinyUSB sees no bus reset; Windows still lists
            # the old device). A second reset brings it up.
            warnings.warn("the card did not come up after flashing; reset the board again")
            self.reset()

    @staticmethod
    def _watchdog_reset():
        """A watchdog reset, not OpenOCD's `reset`: that one leaves the OTP
        software locks as they were. After a reboot into BOOTSEL, the
        bootrom has locked the firmware's OTP key page even against secure
        code, and the firmware would then read its keys as all ones."""
        return f"mww {WATCHDOG_CTRL:#x} {WATCHDOG_TRIGGER:#x}"

    def reset(self):
        """Restarts the firmware, from any state, BOOTSEL and hangs included."""
        self._ocd("init", self._watchdog_reset(), "exit")
        self.wait_for_card()

    def read(self, addr, width=32):
        """One value of `width` bits from the running board."""
        if self._tcl:
            out = self._tcl_send(f"read_memory {addr:#x} {width} 1")
        else:
            out = self._ocd("init", f"echo [read_memory {addr:#x} {width} 1]", "exit").splitlines()[-1]
        return int(out.strip().split()[0], 16)

    def read_word(self, addr):
        return self.read(addr, 32)

    def uart_send(self, data):
        """Puts bytes out of the board's UART as if the firmware printed them,
        to check the log path without the firmware's help."""
        self._ocd("init", *[f"mww {UART0_DR:#x} {b:#x}" for b in data], "exit")

    def symbols(self, names):
        """Addresses of firmware variables, from the ELF."""
        if not self.elf:
            raise RuntimeError("PICO_HSM_RIG_ELF is not set")
        nm = os.environ.get("PICO_HSM_RIG_NM") or shutil.which("arm-none-eabi-nm")
        if not nm:
            raise RuntimeError("no arm-none-eabi-nm (set PICO_HSM_RIG_NM)")
        out = subprocess.run([nm, self.elf], capture_output=True, text=True, check=True).stdout
        found = {}
        for line in out.splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[2] in names:
                found[parts[2]] = int(parts[0], 16)
        missing = set(names) - set(found)
        if missing:
            raise RuntimeError(f"not in {self.elf}: {', '.join(sorted(missing))}")
        return found

    # card

    @staticmethod
    def card_present(timeout=5):
        """Whether the board's card answers. A connect to a board that is
        on the bus but not enumerated blocks for about 100 s, so it is
        given up on after `timeout`."""
        result = []

        def connect():
            for r in readers():
                if READER_NAME in str(r):
                    try:
                        c = r.createConnection()
                        c.connect()
                        c.disconnect()
                        result.append(True)
                    except Exception:
                        result.append(False)
                    return
            result.append(False)

        t = threading.Thread(target=connect, daemon=True)
        t.start()
        t.join(timeout)
        return bool(result and result[0])

    def wait_for_card(self, timeout=20, settle=2.0):
        """Waits for the card, then `settle` seconds more: about half a second
        after the reader appears, another program (most likely Windows'
        smart card plug and play, identifying the card) selects another
        applet on the shared card, and a session opened before that answers
        6D00 afterwards. An exclusive connection doesn't see it."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.card_present():
                time.sleep(settle)
                return
            time.sleep(0.3)
        raise RuntimeError("the board's card did not appear")

    # presses

    def press(self, ms=150):
        fixture_command(self.press_port, f"press {ms}")

    @contextmanager
    def press_after(self, delay=1.0, ms=150):
        """Presses `delay` seconds after the block starts, while the block
        waits for the firmware: send the gated command inside it."""
        failure = []

        def run():
            time.sleep(delay)
            try:
                self.press(ms)
            except Exception as e:      # reported after the block
                failure.append(e)

        t = threading.Thread(target=run, daemon=True)
        t.start()
        try:
            yield
        finally:
            t.join()
        if failure:
            raise failure[0]

    # log

    def start_log(self):
        if not self.log_port or self._log_thread:
            return
        self._log_stop.clear()

        def run():
            link = serial.Serial()
            link.port, link.baudrate, link.timeout = self.log_port, 115200, 0.2
            with link:
                while not self._log_stop.is_set():
                    data = link.read(4096)
                    if data:
                        with self._log_lock:
                            self._log += data

        self._log_thread = threading.Thread(target=run, daemon=True)
        self._log_thread.start()

    def stop_log(self):
        if self._log_thread:
            self._log_stop.set()
            self._log_thread.join(timeout=2)
            self._log_thread = None

    def peek_log(self):
        with self._log_lock:
            return self._log.decode(errors="replace")

    def take_log(self):
        """The log since the last call."""
        with self._log_lock:
            text = self._log.decode(errors="replace")
            self._log.clear()
        return text


@contextmanager
def session():
    """The rig for one pytest session, or None when it is not configured:
    flashes PICO_HSM_RIG_ELF (or resets) and captures the log."""
    r = Rig.from_env()
    if r is None:
        yield None
        return
    r.start_log()
    try:
        if r.elf:
            r.flash(r.elf)
        else:
            r.reset()
        yield r
    finally:
        r.stop_server()
        r.stop_log()


class PresenceWatcher:
    """Stands in for the emulator's presence hook (tests/presence) on the
    rig. Watches the firmware over SWD; for each wait for a press it logs
    the command's INS and P1 and whether the wait was forced, and presses
    if the test asked for one. Otherwise the wait runs to its timeout.
    Hardware has no "cancel" for the HSM's CCID interface, so a cancel is
    left to time out too: both refuse."""

    SYMBOLS = ("req_button_pending", "async_button_started", "force_button_wait", "apdu")

    def __init__(self, rig):
        self.rig = rig
        # the board's reader, for pypicohsm: other cards may be plugged in
        names = [str(r) for r in readers()]
        self.slot = next(i for i, n in enumerate(names) if READER_NAME in n)
        self.addr = rig.symbols(self.SYMBOLS)
        self._press = False
        self._log = []
        self._lock = threading.Lock()
        self._stop = threading.Event()
        self.error = None
        rig.start_server()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def answer(self, word):
        with self._lock:
            self._press = word == "press"

    def clear(self):
        with self._lock:
            self._press = False

    def requests(self):
        if self.error:
            raise RuntimeError(f"presence watcher failed: {self.error}")
        with self._lock:
            return [list(r) for r in self._log]

    def stop(self):
        self._stop.set()
        self._thread.join(timeout=5)

    def _run(self):
        a, read = self.addr, self.rig.read
        last_started = None
        try:
            while not self._stop.is_set():
                if read(a["req_button_pending"], 8):
                    # a wait's start time tells one wait from the next
                    started = read(a["async_button_started"])
                    if started != last_started:
                        last_started = started
                        force = read(a["force_button_wait"], 8)
                        header = read(a["apdu"])
                        ins, p1 = read(header + 1, 8), read(header + 2, 8)
                        with self._lock:
                            press, self._press = self._press, False
                            self._log.append([f"ins={ins:02X}", f"p1={p1:02X}", f"force={force}",
                                              f"answer={'press' if press else 'timeout'}"])
                        if press:
                            self.rig.press()
                time.sleep(0.01)
        except Exception as e:      # reported by requests()
            self.error = e
