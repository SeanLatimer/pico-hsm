"""
Retry-counter log tests. They need an emulator
built with -DENABLE_EMULATION=1 -DHSM_COUNTER_TEST_HOOK=1 (power-cut points
and 24 events per epoch), named by PICO_HSM_EMULATOR; see run.sh. The
migration test also needs PICO_HSM_EMULATOR_OLD: an emulator built from
firmware that keeps the counters in files.

Each test runs its own emulator process in its own directory, so it can
stop it, edit memory.flash and start it again on the same flash.
"""

import os
import shutil
import signal
import struct
import subprocess
import tempfile
import time

import pytest
from smartcard.System import readers
from smartcard.Exceptions import CardConnectionException, NoCardException

EMU = os.environ.get("PICO_HSM_EMULATOR")
EMU_OLD = os.environ.get("PICO_HSM_EMULATOR_OLD")
pytestmark = pytest.mark.skipif(not EMU, reason="needs PICO_HSM_EMULATOR (see run.sh)")

PIN = b"648219"
SO_PIN = b"57621880"
WRONG = b"000000"
AID = bytes.fromhex("E82B0601040181C31F0201")

# Emulator flash geometry (low_flash.c) and the log layout (counter_log.c).
SECTOR, PAGE, EVENTS = 0x4000, 0x400, 24
MAGIC = 0x314C4350


class Emulator:
    def __init__(self, binary, workdir):
        self.binary = binary
        self.workdir = workdir
        self.proc = None
        self.card = None

    def start(self, **env):
        e = dict(os.environ)
        e.pop("PICO_HSM_CUT_AT", None)
        e.update(env)
        self.proc = subprocess.Popen([self.binary], cwd=self.workdir, env=e,
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self._connect()

    def _connect(self):
        deadline = time.time() + 30
        while time.time() < deadline:
            for r in readers():
                if "00 00" not in str(r):
                    continue
                try:
                    c = r.createConnection()
                    c.connect()
                    self.card = c
                    return
                except (CardConnectionException, NoCardException):
                    pass
            time.sleep(0.2)
        raise RuntimeError("emulator card did not appear")

    def stop(self):
        if self.card:
            try:
                self.card.disconnect()
            except Exception:
                pass
            self.card = None
        if self.proc and self.proc.poll() is None:
            self.proc.send_signal(signal.SIGKILL)
        if self.proc:
            self.proc.wait(timeout=10)
        time.sleep(1.0)   # let pcscd notice the card is gone

    def exited(self, timeout=10):
        try:
            return self.proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            return None

    def send(self, cla, ins, p1, p2, data=b""):
        apdu = [cla, ins, p1, p2] + ([len(data)] + list(data) if data else [])
        resp, sw1, sw2 = self.card.transmit(apdu)
        while sw1 == 0x61:
            more, sw1, sw2 = self.card.transmit([0x00, 0xC0, 0x00, 0x00, sw2])
            resp += more
        return bytes(resp), (sw1 << 8) | sw2

    def select(self):
        _, sw = self.send(0x00, 0xA4, 0x04, 0x04, AID)
        assert sw == 0x9000, hex(sw)

    def verify(self, pin, ref=0x81):
        try:
            return self.send(0x00, 0x20, 0x00, ref, pin)[1]
        except CardConnectionException:
            return None   # the emulator stopped: a cut point

    def status(self, ref=0x81):
        self.select()   # forget any session so the status shows tries
        return self.send(0x00, 0x20, 0x00, ref)[1]

    @property
    def flash(self):
        return os.path.join(self.workdir, "memory.flash")


def tlv(tag, value):
    return bytes([tag, len(value)]) + value


def initialize(emu, retries=3):
    emu.select()
    data = (tlv(0x80, b"\x00\x01") + tlv(0x81, PIN) + tlv(0x82, SO_PIN)
            + tlv(0x91, bytes([retries])))
    _, sw = emu.send(0x80, 0x50, 0x00, 0x00, data)
    assert sw == 0x9000, hex(sw)
    emu.select()


def tries(sw):
    return sw & 0x0F if (sw & 0xFFF0) == 0x63C0 else sw


def current_epoch(path):
    """(sector offset, sequence) of the valid epoch with the higher sequence."""
    with open(path, "rb") as f:
        raw = f.read(2 * SECTOR)
    best = None
    for s in (0, 1):
        h = raw[s * SECTOR:s * SECTOR + 32]
        magic, = struct.unpack_from("<I", h, 0)
        seq, = struct.unpack_from("<I", h, 8)
        if magic == MAGIC and h[4] == 1 and (best is None or seq > best[1]):
            best = (s * SECTOR, seq)
    return best


def events(path):
    base, _ = current_epoch(path)
    with open(path, "rb") as f:
        f.seek(base + PAGE)
        ev = f.read(EVENTS)
    return base, ev


@pytest.fixture
def emu():
    workdir = tempfile.mkdtemp(prefix="counters-")
    e = Emulator(EMU, workdir)
    e.start()
    initialize(e)
    yield e
    e.stop()
    shutil.rmtree(workdir, ignore_errors=True)


def test_wrong_then_right(emu):
    assert tries(emu.verify(WRONG)) == 2
    assert tries(emu.status()) == 2
    assert emu.verify(PIN) == 0x9000
    assert tries(emu.status()) == 3


def test_counts_survive_a_restart(emu):
    assert tries(emu.verify(WRONG)) == 2
    assert tries(emu.verify(WRONG)) == 1
    emu.stop()
    emu.start()
    assert tries(emu.status()) == 1
    assert emu.verify(PIN) == 0x9000
    emu.stop()
    emu.start()
    assert tries(emu.status()) == 3


@pytest.mark.parametrize("point", ["after-attempt", "before-succeed"])
def test_power_cut_costs_the_try(emu, point):
    """The right PIN, cut before its success is recorded: the try is spent."""
    emu.stop()
    emu.start(PICO_HSM_CUT_AT=point)
    emu.select()
    assert emu.verify(PIN) is None
    assert emu.exited() == 3, "the emulator did not stop at the cut point"
    emu.stop()
    emu.start()
    assert tries(emu.status()) == 2
    assert emu.verify(PIN) == 0x9000
    assert tries(emu.status()) == 3


def test_blocked_pin_writes_nothing(emu):
    for left in (2, 1):
        assert tries(emu.verify(WRONG)) == left
    assert emu.verify(WRONG) == 0x6983
    with open(emu.flash, "rb") as f:
        before = f.read(2 * SECTOR)
    assert emu.verify(PIN) == 0x6983
    assert emu.verify(WRONG) == 0x6983
    with open(emu.flash, "rb") as f:
        assert f.read(2 * SECTOR) == before


def test_rollover_carries_counts(emu):
    assert tries(emu.verify(WRONG)) == 2
    assert tries(emu.verify(WRONG)) == 1
    _, seq = current_epoch(emu.flash)
    for _ in range(EVENTS + 5):          # each SO login is one event byte
        emu.select()
        assert emu.verify(SO_PIN, 0x88) == 0x9000
    _, seq_after = current_epoch(emu.flash)
    assert seq_after > seq, "no rollover happened"
    assert tries(emu.status()) == 1
    emu.stop()
    emu.start()
    assert tries(emu.status()) == 1
    assert tries(emu.status(0x88)) == 15


def test_torn_byte_is_sealed_and_counted(emu):
    assert emu.verify(PIN) == 0x9000     # one event, so the log has content
    emu.stop()
    base, ev = events(emu.flash)
    nxt = len(ev.rstrip(b"\xff"))
    with open(emu.flash, "r+b") as f:
        f.seek(base + PAGE + nxt)
        f.write(b"\x5b")                 # a half-programmed byte
    emu.start()
    assert tries(emu.status()) == 2
    assert tries(emu.status(0x88)) == 14
    _, ev = events(emu.flash)
    assert ev[nxt] == 0x00, "the torn byte was not sealed"
    assert emu.verify(PIN) == 0x9000
    assert tries(emu.status()) == 3


def test_new_epoch_on_initialize(emu):
    assert tries(emu.verify(WRONG)) == 2
    _, seq = current_epoch(emu.flash)
    initialize(emu)
    _, seq_after = current_epoch(emu.flash)
    assert seq_after > seq
    assert tries(emu.status()) == 3


@pytest.mark.skipif(not EMU_OLD, reason="needs PICO_HSM_EMULATOR_OLD")
def test_migration_from_file_counters():
    """Failures counted by the old firmware in its files carry over."""
    workdir = tempfile.mkdtemp(prefix="counters-mig-")
    old = Emulator(EMU_OLD, workdir)
    old.start()
    initialize(old)
    assert tries(old.verify(WRONG)) == 2
    assert tries(old.verify(WRONG)) == 1
    old.stop()
    with open(os.path.join(workdir, "memory.flash"), "rb") as f:
        assert current_epoch_or_none(f.read(2 * SECTOR)) is None
    new = Emulator(EMU, workdir)
    new.start()
    try:
        assert tries(new.status()) == 1
        assert new.verify(PIN) == 0x9000
        assert tries(new.status()) == 3
        assert current_epoch(new.flash) is not None
    finally:
        new.stop()
        shutil.rmtree(workdir, ignore_errors=True)


def current_epoch_or_none(raw):
    for s in (0, 1):
        magic, = struct.unpack_from("<I", raw, s * SECTOR)
        if magic == MAGIC:
            return s
    return None
