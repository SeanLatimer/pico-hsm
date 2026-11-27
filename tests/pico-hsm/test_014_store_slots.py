"""
/*
 * This file is part of the Pico HSM distribution (https://github.com/polhenarejos/pico-hsm).
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 3.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */
"""

from contextlib import suppress

import pytest

from picokey import APDUResponse
from picohsm.DO import DOPrefixes
from picohsm.const import DEFAULT_PIN


def store_slots(device) -> dict:
    """The rescue applet's STORE SLOTS record: used, total, slot bytes, objects."""
    device.select_applet(rescue=True)
    try:
        resp = device.send(command=0x1E, cla=0x80, p1=0x06, ne=16)
    finally:
        device.select_applet()
    values = [int.from_bytes(resp[i:i + 4], "big") for i in range(0, 16, 4)]
    return dict(zip(("used", "total", "slot_bytes", "objects"), values))


def data_fid(i: int) -> int:
    return (DOPrefixes.DATA_PREFIX << 8) | i


def put(device, fid: int, data: bytes) -> None:
    """UPDATE BINARY in parts: the emulator's link takes APDUs of up to about 4 KB."""
    for offset in range(0, max(len(data), 1), 1800):
        part = data[offset:offset + 1800]
        request = [0x54, 0x04] + list(offset.to_bytes(4, "big"))
        request += [0x53, 0x82] + list(len(part).to_bytes(2, "big")) + list(part)
        device.send(command=0xD7, p1=fid >> 8, p2=fid & 0xFF, data=request)


def head(device, fid: int, n: int = 200) -> bytes:
    return device.send(command=0xB1, p1=fid >> 8, p2=fid & 0xFF, data=[0x54, 0x02, 0x00, 0x00], ne=n)


@pytest.fixture
def empty_device(device):
    device.initialize()
    device.login(DEFAULT_PIN)
    yield device
    for i in range(256):
        with suppress(APDUResponse):
            device.delete_file(data_fid(i))


def test_01_slots_reported(empty_device) -> None:
    s = store_slots(empty_device)

    assert s["slot_bytes"] == 4096
    assert 0 < s["total"] <= 512
    assert s["used"] <= s["total"]


def test_02_objects_cost_slots_by_size(empty_device) -> None:
    device = empty_device
    before = store_slots(device)

    put(device, data_fid(1), bytes(10))
    put(device, data_fid(2), bytes(4097))
    after = store_slots(device)

    assert after["objects"] == before["objects"] + 2
    assert after["used"] == before["used"] + 1 + 2


def test_03_full_store_answers_6a84(empty_device) -> None:
    device = empty_device
    s = store_slots(device)
    free = s["total"] - s["used"]
    # few enough objects for 256 data object IDs, whatever the cap
    per_object = max(1, -(-free // 200))
    payload = bytes(range(256)) * (per_object * s["slot_bytes"] // 256)

    written = 0
    with pytest.raises(APDUResponse) as refused:
        for i in range(256):
            put(device, data_fid(i), payload)
            written += 1

    assert refused.value.sw == 0x6A84
    assert written == free // per_object
    # the refused object keeps the parts written before the one that did not fit
    used = store_slots(device)["used"]
    assert s["used"] + written * per_object <= used <= s["total"]

    # a full store can still change what it holds, and make room
    put(device, data_fid(0), payload[::-1])
    assert head(device, data_fid(0)) == payload[::-1][:200]
    device.delete_file(data_fid(1))
    put(device, data_fid(written), payload)
    assert head(device, data_fid(written)) == payload[:200]
