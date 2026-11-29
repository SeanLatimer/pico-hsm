"""
/*
 * This file is part of the Pico HSM distribution (https://github.com/polhenarejos/pico-hsm).
 * Copyright (c) 2022 Pol Henarejos.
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

import pytest


@pytest.fixture(scope="session")
def device():
    # imported here, so tests that talk to the card directly (tests/rig)
    # run without pypicohsm
    try:
        from picohsm import PicoHSM
    except ModuleNotFoundError:
        pytest.exit('picohsm module not found! Install picohsm package.\nTry with `pip install pypicohsm`', returncode=1)
    dev = PicoHSM()
    return dev


@pytest.fixture(scope="session")
def rig():
    """The hardware rig (tests/rig/rig.py), shared by every test that uses it
    in a session, since the probe takes one OpenOCD at a time."""
    import os
    import sys
    sys.path.insert(0, os.path.join(os.path.dirname(__file__), "rig"))
    from rig import session
    with session() as r:
        if r is None:
            pytest.skip("no hardware rig (set PICO_HSM_RIG_OPENOCD and PICO_HSM_RIG_PRESS, see tests/rig/rig.py)")
        yield r
