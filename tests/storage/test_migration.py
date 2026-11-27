"""
Moving to the PKS2 store (pico-keys-sdk src/fs/file_store.c). A device set
up by earlier firmware must keep its PINs, keys and files when this firmware
starts on it, and keep them across further restarts. Earlier firmware is
either the old in-place file system or the first NVS layout, PKS1.

Needs PICO_HSM_EMULATOR (this firmware) and PICO_HSM_EMULATOR_OLD (firmware
with the old file system) or PICO_HSM_EMULATOR_PKS1; see run.sh.
"""

import os
import shutil
import signal
import subprocess
import tempfile
import time

import pytest
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec, padding
from smartcard.System import readers
from smartcard.Exceptions import CardConnectionException, NoCardException
from picokey import APDUResponse
from picohsm import PicoHSM, KeyType
from picohsm.DO import DOPrefixes

EMU = os.environ.get("PICO_HSM_EMULATOR")
EARLIER = {"old": os.environ.get("PICO_HSM_EMULATOR_OLD"), "pks1": os.environ.get("PICO_HSM_EMULATOR_PKS1")}
pytestmark = pytest.mark.skipif(not EMU, reason="needs this firmware's emulator (see run.sh)")

AID = bytes.fromhex("E82B0601040181C31F0201")
PIN = "648219"
SO_PIN = "57621880"
MESSAGE = b"storage migration test"
DATA_FID = (DOPrefixes.DATA_PREFIX << 8) | 0x21
BIG = bytes(((i * 31) ^ (i >> 5)) & 0xFF for i in range(40000))


class Emulator:
    def __init__(self, binary, workdir):
        self.binary, self.workdir, self.proc = binary, workdir, None

    def start(self):
        self.log = open(os.path.join(self.workdir, os.path.basename(self.binary) + ".log"), "ab")
        # line buffered, so a kill keeps what it printed
        self.proc = subprocess.Popen(["stdbuf", "-oL", self.binary], cwd=self.workdir, stdout=self.log, stderr=subprocess.STDOUT)
        deadline = time.time() + 30
        while time.time() < deadline:
            for r in readers():
                if "00 00" in str(r):
                    try:
                        c = r.createConnection()
                        c.connect()
                        c.disconnect()
                        return
                    except (CardConnectionException, NoCardException):
                        pass
            time.sleep(0.2)
        raise RuntimeError("emulator card did not appear")

    def crash_at(self, point):
        """Starts the firmware and lets it stop dead at a crash point in the
        move, as a power cut would (emulator builds only)."""
        log = os.path.join(self.workdir, os.path.basename(self.binary) + ".log")
        with open(log, "ab") as out:
            env = dict(os.environ, PICO_HSM_STORE_CRASH=point)
            proc = subprocess.Popen(["stdbuf", "-oL", self.binary], cwd=self.workdir, stdout=out, stderr=subprocess.STDOUT, env=env)
            try:
                assert proc.wait(timeout=60) == 3, f"firmware did not stop at {point}"
            finally:
                if proc.poll() is None:
                    proc.kill()
        with open(log, "rb") as f:
            assert f"store crash point {point}".encode() in f.read()
        time.sleep(1.0)

    def stop(self):
        if self.proc and self.proc.poll() is None:
            self.proc.send_signal(signal.SIGKILL)
        if self.proc:
            self.proc.wait(timeout=10)
        self.log.close()
        time.sleep(1.0)


def update_binary(dev, fid, offset, data):
    request = [0x54, 0x04] + list(offset.to_bytes(4, "big"))
    request += [0x53, 0x82] + list(len(data).to_bytes(2, "big")) + list(data)
    assert dev.send(command=0xD7, p1=fid >> 8, p2=fid & 0xFF, data=request) == b""


def write_file(dev, fid, data):
    for offset in range(0, len(data), 1500):
        update_binary(dev, fid, offset, data[offset:offset + 1500])


def read_file(dev, fid, size):
    out = bytearray()
    while len(out) < size:
        request = [0x54, 0x04] + list(len(out).to_bytes(4, "big"))
        n = min(1200, size - len(out))
        out += dev.send(command=0xB1, p1=fid >> 8, p2=fid & 0xFF, data=request, ne=n)
    return bytes(out)


def check_ec(dev, keyid, public):
    sig = bytes(dev.sign(keyid=keyid, data=MESSAGE, scheme=0x73))  # ECDSA with SHA-256
    public.verify(sig, MESSAGE, ec.ECDSA(hashes.SHA256()))


def check_rsa(dev, keyid, public):
    sig = bytes(dev.sign(keyid=keyid, data=MESSAGE, scheme=0x33))  # PKCS#1 v1.5 with SHA-256
    public.verify(sig, MESSAGE, padding.PKCS1v15(), hashes.SHA256())


def tries_left():
    """PIN tries left, read over raw PC/SC: PicoHSM() itself logs in, which
    would reset the count."""
    for r in readers():
        if "00 00" in str(r):
            c = r.createConnection()
            c.connect()
            try:
                _, sw1, sw2 = c.transmit([0x00, 0xA4, 0x04, 0x04, len(AID)] + list(AID))
                assert sw1 in (0x90, 0x61)  # 61xx: SELECT data waiting
                _, sw1, sw2 = c.transmit([0x00, 0x20, 0x00, 0x81])
                return sw2 & 0x0F if sw1 == 0x63 else None
            finally:
                c.disconnect()
    raise RuntimeError("no reader")


def log_text(workdir):
    with open(os.path.join(workdir, "pico_hsm.log"), "rb") as f:
        return f.read()


def old_region_blank(workdir):
    """The old file system grew down from the top of memory.flash; PKS1's
    values are copied there while they move."""
    with open(os.path.join(workdir, "memory.flash"), "rb") as f:
        f.seek(-512 * 1024, os.SEEK_END)
        return f.read() == b"\xff" * (512 * 1024)


@pytest.fixture
def workdir():
    d = tempfile.mkdtemp(prefix="storage-")
    yield d
    shutil.rmtree(d, ignore_errors=True)


def set_up_earlier(workdir, earlier):
    """A device as earlier firmware leaves it: two keys, a large file and one
    wrong PIN. Returns the key IDs and public keys."""
    if not EARLIER[earlier]:
        pytest.skip(f"no {earlier} firmware emulator")
    old = Emulator(EARLIER[earlier], workdir)
    old.start()
    try:
        dev = PicoHSM(PIN)
        dev.initialize(pin=PIN, sopin=SO_PIN, no_dev_cert=True)
        dev.login(PIN)
        ec_id = dev.key_generation(KeyType.ECC, "secp256r1")
        ec_pub = dev.public_key(ec_id, param="secp256r1")
        rsa_id = dev.key_generation(KeyType.RSA, 2048)
        rsa_pub = dev.public_key(rsa_id)
        check_ec(dev, ec_id, ec_pub)
        write_file(dev, DATA_FID, BIG)
        assert read_file(dev, DATA_FID, len(BIG)) == BIG
        # one wrong PIN: the count must survive the move
        with pytest.raises(APDUResponse):
            dev.login("000000")
        assert tries_left() == 2
    finally:
        old.stop()
    assert old_region_blank(workdir) == (earlier == "pks1")
    return ec_id, ec_pub, rsa_id, rsa_pub


@pytest.mark.parametrize("earlier", ["old", "pks1"])
def test_earlier_device_moves_to_the_store(workdir, earlier):
    ec_id, ec_pub, rsa_id, rsa_pub = set_up_earlier(workdir, earlier)
    new = Emulator(EMU, workdir)
    expected = bytearray(BIG)
    for round in range(2):
        new.start()
        try:
            if round == 0:
                assert tries_left() == 2
            dev = PicoHSM(PIN)
            dev.login(PIN)
            check_ec(dev, ec_id, ec_pub)
            check_rsa(dev, rsa_id, rsa_pub)
            assert read_file(dev, DATA_FID, len(BIG)) == bytes(expected)
            if round == 0:
                # the store takes new keys and changes after the move
                new_id = dev.key_generation(KeyType.ECC, "secp256r1")
                new_pub = dev.public_key(new_id, param="secp256r1")
                update_binary(dev, DATA_FID, 20000, b"\x55" * 100)
                expected[20000:20100] = b"\x55" * 100
            check_ec(dev, new_id, new_pub)
        finally:
            new.stop()
        assert old_region_blank(workdir), "old file system not erased after the move"

    new.start()
    try:
        dev = PicoHSM(PIN)
        dev.login(PIN)
        assert read_file(dev, DATA_FID, len(BIG)) == bytes(expected)
        dev.delete_file(DATA_FID)
    finally:
        new.stop()
    log = log_text(workdir)
    if earlier == "pks1":
        assert b"PKS1 store copied out" in log
    # the store moved in below what was there, then took the whole area
    assert b"file store grown to" in log


# the crash points in file_store.c, in the order a move passes them
CRASH_POINTS = [("old", p) for p in ("legacy-copied", "marked", "erased")] + \
               [("pks1", p) for p in ("copied-out", "pks1-half-erased", "copy-in", "marked", "erased")]


@pytest.mark.parametrize("earlier,point", CRASH_POINTS)
def test_move_resumes_after_a_power_cut(workdir, earlier, point):
    ec_id, ec_pub, rsa_id, rsa_pub = set_up_earlier(workdir, earlier)
    new = Emulator(EMU, workdir)
    new.crash_at(point)
    for round in range(2):
        new.start()
        try:
            if round == 0:
                assert tries_left() == 2
            dev = PicoHSM(PIN)
            dev.login(PIN)
            check_ec(dev, ec_id, ec_pub)
            check_rsa(dev, rsa_id, rsa_pub)
            assert read_file(dev, DATA_FID, len(BIG)) == BIG
        finally:
            new.stop()
        assert old_region_blank(workdir), "earlier layout not erased after the move"
    assert b"file store grown to" in log_text(workdir)
