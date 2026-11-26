"""
RSA key-file formats (rsa_key_encode / rsa_key_decode in src/hsm/sc_hsm.c).
Format 1 stores P || Q and is rebuilt on every load; format 2 stores the
whole key. Keys written by older firmware must keep working, and new keys
must sign and report the right size.

Needs PICO_HSM_EMULATOR (this firmware) and PICO_HSM_EMULATOR_OLD
(firmware that writes format 1); see run.sh.
"""

import os
import shutil
import signal
import subprocess
import tempfile
import time

import pytest
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import padding
from smartcard.System import readers
from smartcard.Exceptions import CardConnectionException, NoCardException
from picohsm import PicoHSM, KeyType
from picohsm.PicoHSM import DOPrefixes

EMU = os.environ.get("PICO_HSM_EMULATOR")
EMU_OLD = os.environ.get("PICO_HSM_EMULATOR_OLD")
pytestmark = pytest.mark.skipif(not (EMU and EMU_OLD), reason="needs both emulators (see run.sh)")

PIN = "648219"
SO_PIN = "57621880"
SHA256 = 0x33   # PKCS#1 v1.5 with SHA-256
MESSAGE = b"rsa key format test"


class Emulator:
    def __init__(self, binary, workdir):
        self.binary, self.workdir, self.proc = binary, workdir, None

    def start(self):
        self.proc = subprocess.Popen([self.binary], cwd=self.workdir,
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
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

    def stop(self):
        if self.proc and self.proc.poll() is None:
            self.proc.send_signal(signal.SIGKILL)
        if self.proc:
            self.proc.wait(timeout=10)
        time.sleep(1.0)


def device():
    d = PicoHSM(PIN)
    return d


def sign_and_verify(dev, keyid, public):
    signature = bytes(dev.sign(keyid=keyid, data=MESSAGE, scheme=SHA256))
    public.verify(signature, MESSAGE, padding.PKCS1v15(), hashes.SHA256())
    return signature


def prkd_declares_bits(dev, keyid, bits):
    prkd = bytes(dev.get_contents(p1=DOPrefixes.PRKD_PREFIX, p2=keyid))
    return bytes([0x02, 0x02]) + bits.to_bytes(2, "big") in prkd


@pytest.fixture
def workdir():
    d = tempfile.mkdtemp(prefix="rsakey-")
    yield d
    shutil.rmtree(d, ignore_errors=True)


def test_old_key_works_after_upgrade_and_new_keys_work(workdir):
    old = Emulator(EMU_OLD, workdir)
    old.start()
    try:
        dev = device()
        dev.initialize(pin=PIN, sopin=SO_PIN, no_dev_cert=True)
        dev.login(PIN)
        old_id = dev.key_generation(KeyType.RSA, 2048)
        old_public = dev.public_key(old_id)
        sign_and_verify(dev, old_id, old_public)
    finally:
        old.stop()

    new = Emulator(EMU, workdir)
    new.start()
    try:
        dev = device()
        dev.login(PIN)
        # A key written by the old firmware (format 1) still signs.
        sign_and_verify(dev, old_id, old_public)
        assert old_public.key_size == 2048

        # A new key (format 2) signs, twice, and its PRKD says 2048 bits.
        new_id = dev.key_generation(KeyType.RSA, 2048)
        new_public = dev.public_key(new_id)
        assert new_public.key_size == 2048
        sign_and_verify(dev, new_id, new_public)
        sign_and_verify(dev, new_id, new_public)
        assert prkd_declares_bits(dev, new_id, 2048), "PRKD does not declare 2048 bits"
        assert prkd_declares_bits(dev, old_id, 2048)
    finally:
        new.stop()

    # And after a restart, both keys still work.
    new.start()
    try:
        dev = device()
        dev.login(PIN)
        sign_and_verify(dev, old_id, old_public)
        sign_and_verify(dev, new_id, new_public)
    finally:
        new.stop()


@pytest.mark.parametrize("bits", [1024, 3072])
def test_other_sizes(workdir, bits):
    emu = Emulator(EMU, workdir)
    emu.start()
    try:
        dev = device()
        dev.initialize(pin=PIN, sopin=SO_PIN, no_dev_cert=True)
        dev.login(PIN)
        keyid = dev.key_generation(KeyType.RSA, bits)
        public = dev.public_key(keyid)
        assert public.key_size == bits
        sign_and_verify(dev, keyid, public)
        assert prkd_declares_bits(dev, keyid, bits)
    finally:
        emu.stop()
