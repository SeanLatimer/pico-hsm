"""
Presence-gate tests for this fork. They need an emulator built with
-DENABLE_EMULATION=1 -DHSM_PRESENCE_TEST_HOOK=1 and started with
PICO_HSM_PRESENCE_CTRL and PICO_HSM_PRESENCE_LOG set (see
tests/presence/run.sh). The hook answers each presence request with the
word in the control file ("press", "timeout" or "cancel") and deletes it;
no file means timeout.

The hook replaces only the button. The HSM's gating decisions (which
commands ask, whether the request is forced, what happens on refusal) run
unchanged. The core 0 button state machine and the rescue applet's own
checks are not covered here.
"""

import importlib
import os

import pytest
from picohsm import PicoHSM, KeyType

EE_PREFIX = importlib.import_module("picohsm.PicoHSM").DOPrefixes.EE_CERTIFICATE_PREFIX
ALGO_EC_SHA256 = 0x73

PIN = "648219"
SO_PIN = "57621880"
NEW_PIN = "123456"

CTRL = os.environ.get("PICO_HSM_PRESENCE_CTRL")
LOG = os.environ.get("PICO_HSM_PRESENCE_LOG")

pytestmark = pytest.mark.skipif(not (CTRL and LOG), reason="needs the presence test hook")

OPT_RRC = 0x0001            # reset retry counter allowed (pypicohsm default)
OPT_PRESENCE_OPT_OUT = 0x0100   # HSM_OPT_BOOTSEL_BUTTON: inverted in this fork


def answer(word):
    with open(CTRL, "w") as f:
        f.write(word)


def clear_answer():
    if os.path.exists(CTRL):
        os.remove(CTRL)


def requests():
    if not os.path.exists(LOG):
        return []
    with open(LOG) as f:
        return [line.split() for line in f if line.strip()]


def raw(dev, cla, ins, p1=0, p2=0, data=b""):
    """Send one APDU without pypicohsm's retry-on-6982."""
    apdu = [cla, ins, p1, p2]
    if data:
        apdu += [len(data)] + list(data)
    card = dev._PicoHSM__card
    resp, sw1, sw2 = card.transmit(apdu)
    resp = bytes(resp)
    while sw1 == 0x61:   # more data: fetch it with GET RESPONSE
        more, sw1, sw2 = card.transmit([0x00, 0xC0, 0x00, 0x00, sw2])
        resp += bytes(more)
    return resp, (sw1 << 8) | sw2


def tlv(tag, value):
    return bytes([tag, len(value)]) + value


def init_data(pin=PIN, sopin=SO_PIN, options=OPT_RRC):
    return (tlv(0x80, options.to_bytes(2, "big")) + tlv(0x81, pin.encode())
            + tlv(0x82, sopin.encode()) + tlv(0x91, bytes([3])))


def login(dev, pin=PIN):
    return raw(dev, 0x00, 0x20, 0x00, 0x81, pin.encode())[1]


def key_ids(dev):
    resp, sw = raw(dev, 0x80, 0x58)
    assert sw == 0x9000
    return {(resp[i], resp[i + 1]) for i in range(0, len(resp), 2)}


def initialize(dev, options=OPT_RRC):
    """Initialise with a press and log in. Returns the new device state."""
    clear_answer()
    answer("press")
    _, sw = raw(dev, 0x80, 0x50, data=init_data(options=options))
    assert sw == 0x9000, hex(sw)
    assert login(dev) == 0x9000


def new_ec_key(dev):
    answer("press")
    keyid = dev.key_generation(KeyType.ECC, "secp256r1")
    clear_answer()
    return keyid


def refused(sw):
    return sw != 0x9000


def gated(before, ins):
    """Requests logged since `before` for this INS."""
    return [r for r in requests()[before:] if r[0] == f"ins={ins:02X}"]


@pytest.fixture
def dev():
    clear_answer()
    d = PicoHSM(PIN)
    initialize(d)
    yield d
    clear_answer()


# --- Destructive commands: refusal must leave persistent state unchanged ---

@pytest.mark.parametrize("word", ["timeout", "cancel", None])
def test_initialize_refused_keeps_device(dev, word):
    keyid = new_ec_key(dev)
    keys = key_ids(dev)
    before = len(requests())
    clear_answer()
    if word:
        answer(word)
    _, sw = raw(dev, 0x80, 0x50, data=init_data(pin=NEW_PIN, sopin="11112222"))
    assert refused(sw)
    assert gated(before, 0x50), "INITIALIZE did not ask for presence"
    assert key_ids(dev) == keys
    assert (0xCC, keyid) in key_ids(dev)
    assert login(dev, NEW_PIN) != 0x9000
    assert login(dev, PIN) == 0x9000


def test_delete_file_refused_keeps_key(dev):
    keyid = new_ec_key(dev)
    before = len(requests())
    answer("timeout")
    _, sw = raw(dev, 0x00, 0xE4, data=bytes([0xCC, keyid]))
    assert refused(sw)
    assert gated(before, 0xE4)
    assert (0xCC, keyid) in key_ids(dev)


def test_keypair_gen_refused_keeps_existing_key(dev):
    card = dev._PicoHSM__card
    sent = []
    orig_send = card.send

    def record(*args, **kwargs):
        sent.append(kwargs)
        return orig_send(*args, **kwargs)

    card.send = record
    try:
        keyid = new_ec_key(dev)
    finally:
        card.send = orig_send
    gen = [k for k in sent if k.get("command") == 0x46][-1]
    cert_before = bytes(dev.get_contents(EE_PREFIX, keyid))
    keys = key_ids(dev)
    before = len(requests())
    answer("timeout")
    _, sw = raw(dev, 0x00, 0x46, keyid, 0x00, bytes(gen["data"]))   # overwrite same id
    assert refused(sw)
    assert len(gated(before, 0x46)) == 1
    assert bytes(dev.get_contents(EE_PREFIX, keyid)) == cert_before
    assert key_ids(dev) == keys


def test_key_gen_refused_creates_nothing(dev):
    keys = key_ids(dev)
    before = len(requests())
    answer("cancel")
    _, sw = raw(dev, 0x00, 0x48, 0x05, 0xB2)   # AES-256 at id 5
    assert refused(sw)
    assert gated(before, 0x48)
    assert key_ids(dev) == keys


def test_unwrap_refused_creates_nothing(dev):
    keys = key_ids(dev)
    before = len(requests())
    answer("timeout")
    _, sw = raw(dev, 0x80, 0x74, 0x06, 0x93, bytes(64))
    assert refused(sw)
    assert gated(before, 0x74)
    assert key_ids(dev) == keys


def test_update_ef_refused_writes_nothing(dev):
    before = len(requests())
    answer("timeout")
    data = bytes([0x54, 0x02, 0x00, 0x00, 0x53, 0x04]) + b"\xde\xad\xbe\xef"
    _, sw = raw(dev, 0x00, 0xD7, 0xCF, 0x07, data)   # data object EE07
    assert refused(sw)
    assert gated(before, 0xD7)
    _, sw = raw(dev, 0x00, 0xB1, 0xCF, 0x07, bytes([0x54, 0x02, 0x00, 0x00]))
    assert sw != 0x9000, "refused UPDATE_EF still created the file"


def test_change_pin_refused_keeps_pin(dev):
    before = len(requests())
    answer("timeout")
    _, sw = raw(dev, 0x00, 0x24, 0x00, 0x81, (PIN + NEW_PIN).encode())
    assert refused(sw)
    assert gated(before, 0x24)
    assert login(dev, NEW_PIN) != 0x9000
    assert login(dev, PIN) == 0x9000


def test_reset_retry_refused_keeps_pin(dev):
    before = len(requests())
    answer("cancel")
    _, sw = raw(dev, 0x00, 0x2C, 0x00, 0x81, (SO_PIN + NEW_PIN).encode())
    assert refused(sw)
    assert gated(before, 0x2C)
    assert login(dev, NEW_PIN) != 0x9000
    assert login(dev, PIN) == 0x9000


def test_key_domain_delete_refused(dev):
    answer("press")
    dev.initialize(pin=PIN, sopin=SO_PIN, key_domains=1, no_dev_cert=True)
    assert login(dev) == 0x9000
    answer("press")
    dev.set_key_domain(key_domain=0, total=1)   # P1=1, not gated
    clear_answer()
    domain_before = dev.get_key_domain(key_domain=0)
    before = len(requests())
    answer("timeout")
    _, sw = raw(dev, 0x80, 0x52, 0x03, 0x00)
    assert refused(sw)
    assert gated(before, 0x52)
    assert dev.get_key_domain(key_domain=0) == domain_before


# --- Mandatory gates cannot be switched off by the host ---

def test_opt_out_does_not_disable_destructive_gates(dev):
    initialize(dev, options=OPT_RRC | OPT_PRESENCE_OPT_OUT)
    keyid = new_ec_key(dev)
    before = len(requests())
    answer("timeout")
    _, sw = raw(dev, 0x00, 0xE4, data=bytes([0xCC, keyid]))
    assert refused(sw)
    assert [r for r in gated(before, 0xE4) if r[2] == "force=1"]
    assert (0xCC, keyid) in key_ids(dev)


# --- Private-key use: gated by default, host may opt out ---

def test_signature_requires_press_by_default(dev):
    keyid = new_ec_key(dev)
    message = b"presence test"
    before = len(requests())
    answer("timeout")
    _, sw = raw(dev, 0x80, 0x68, keyid, ALGO_EC_SHA256, message)
    assert refused(sw)
    assert gated(before, 0x68)
    answer("press")
    sig, sw = raw(dev, 0x80, 0x68, keyid, ALGO_EC_SHA256, message)
    assert sw == 0x9000 and len(sig) > 0


def test_signature_opt_out_skips_presence(dev):
    initialize(dev, options=OPT_RRC | OPT_PRESENCE_OPT_OUT)
    keyid = new_ec_key(dev)
    before = len(requests())
    sig, sw = raw(dev, 0x80, 0x68, keyid, ALGO_EC_SHA256, b"presence test")
    assert sw == 0x9000 and len(sig) > 0
    assert not gated(before, 0x68)


# --- Answers are single-use; repeated refusals do not wedge the device ---

def test_answer_is_used_once(dev):
    before = len(requests())
    answer("press")
    _, sw = raw(dev, 0x00, 0x48, 0x08, 0xB2)
    assert sw == 0x9000
    _, sw = raw(dev, 0x00, 0x48, 0x09, 0xB2)   # no new answer: refused
    assert refused(sw)
    assert len(gated(before, 0x48)) == 2
    ids = key_ids(dev)
    assert (0xCC, 0x08) in ids and (0xCC, 0x09) not in ids


def test_repeated_refusals_then_success(dev):
    keyid = new_ec_key(dev)
    before = len(requests())
    for word in ["timeout", "cancel", "timeout"]:
        answer(word)
        _, sw = raw(dev, 0x00, 0xE4, data=bytes([0xCC, keyid]))
        assert refused(sw)
        assert (0xCC, keyid) in key_ids(dev)
    assert len(gated(before, 0xE4)) == 3
    answer("press")
    _, sw = raw(dev, 0x00, 0xE4, data=bytes([0xCC, keyid]))
    assert sw == 0x9000
    assert (0xCC, keyid) not in key_ids(dev)


def test_device_key_use_does_not_prompt_again(dev):
    """INITIALIZE and KEYPAIR_GEN use the device key internally (CVC
    signing, device-key check). Each must ask for presence exactly once."""
    before = len(requests())
    initialize(dev)                      # re-initialise: checks the device key
    assert len(gated(before, 0x50)) == 1
    before = len(requests())
    new_ec_key(dev)                      # signs the new key's CVC request
    assert len(gated(before, 0x46)) == 1


def test_every_gate_forces_a_real_wait(dev):
    new_ec_key(dev)
    for r in requests():
        assert "force=1" in r, r
