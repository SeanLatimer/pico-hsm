import pytest


@pytest.fixture(autouse=True)
def rig_log(request):
    """Prints the board's log for a failed rig test."""
    yield
    if "rig" in request.fixturenames:
        r = request.getfixturevalue("rig")
        text = r.take_log()
        rep = getattr(request.node, "rep_call", None)
        if rep is not None and rep.failed and text:
            print(f"\n--- board log ---\n{text}")


@pytest.hookimpl(hookwrapper=True, tryfirst=True)
def pytest_runtest_makereport(item, call):
    outcome = yield
    rep = outcome.get_result()
    setattr(item, "rep_" + rep.when, rep)
