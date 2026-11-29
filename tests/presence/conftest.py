"""
Where tests/presence get their presses from: the emulator's presence hook
(PICO_HSM_PRESENCE_CTRL and PICO_HSM_PRESENCE_LOG, see run.sh), or the
hardware rig (tests/rig/rig.py, with PICO_HSM_RIG_ELF set).
"""

import os

import pytest


class HookFiles:
    """The emulator hook: one answer in a file, a line per request."""

    slot = -1       # the emulator is the only reader

    def __init__(self, ctrl, log):
        self.ctrl, self.log = ctrl, log

    def answer(self, word):
        with open(self.ctrl, "w") as f:
            f.write(word)

    def clear(self):
        if os.path.exists(self.ctrl):
            os.remove(self.ctrl)

    def requests(self):
        if not os.path.exists(self.log):
            return []
        with open(self.log) as f:
            return [line.split() for line in f if line.strip()]


@pytest.fixture(scope="session")
def presence(request):
    ctrl = os.environ.get("PICO_HSM_PRESENCE_CTRL")
    log = os.environ.get("PICO_HSM_PRESENCE_LOG")
    if ctrl and log:
        yield HookFiles(ctrl, log)
        return
    if not (os.environ.get("PICO_HSM_RIG_OPENOCD") and os.environ.get("PICO_HSM_RIG_ELF")):
        pytest.skip("needs the emulator's presence hook or the hardware rig with PICO_HSM_RIG_ELF")
    rig = request.getfixturevalue("rig")
    from rig import PresenceWatcher
    watcher = PresenceWatcher(rig)
    yield watcher
    watcher.stop()
