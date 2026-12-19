"""NativeSession process lifecycle: one guest per session (#1534)."""
import os
import sys

import pytest

from native_harness import NativeSession


_FAKE_GUEST = '''#!{python}
import os
import sys
import time

with open(os.environ["FAKE_GUEST_LOG"], "a") as fh:
    fh.write("%d\\n" % os.getpid())

harness = os.environ["MMB_SDL_HARNESS"]
deadline = time.time() + 5
while time.time() < deadline:
    with open(harness) as fh:
        if any(line.strip() == "quit" for line in fh):
            print("FAKE QUIT", flush=True)
            sys.exit(0)
    time.sleep(0.01)
sys.exit(3)
'''


def _fake_guest(tmp_path):
    path = tmp_path / "fake_guest.py"
    path.write_text(_FAKE_GUEST.format(python=sys.executable))
    path.chmod(0o755)
    log = tmp_path / "guest.log"
    return path, log


def _pids(log):
    if not os.path.exists(log):
        return []
    with open(log) as fh:
        return [int(line) for line in fh if line.strip()]


def test_run_after_start_reuses_single_guest(tmp_path):
    binary, log = _fake_guest(tmp_path)
    s = NativeSession(tmp_path, env={"FAKE_GUEST_LOG": str(log)},
                      binary=str(binary))
    s.quit()
    s.start()
    out = s.run(timeout=10)
    assert out.strip() == "FAKE QUIT", out
    assert len(_pids(log)) == 1, _pids(log)


def test_start_rejects_running_guest(tmp_path):
    binary, log = _fake_guest(tmp_path)
    s = NativeSession(tmp_path, env={"FAKE_GUEST_LOG": str(log)},
                      binary=str(binary))
    s.start()
    try:
        with pytest.raises(RuntimeError, match="already running"):
            s.start()
        s.quit()
        out = s.wait(timeout=10)
    finally:
        s.stop()
    assert out.strip() == "FAKE QUIT", out
    assert len(_pids(log)) == 1, _pids(log)


def test_run_only_spawns_one_guest(tmp_path):
    binary, log = _fake_guest(tmp_path)
    s = NativeSession(tmp_path, env={"FAKE_GUEST_LOG": str(log)},
                      binary=str(binary))
    s.quit()
    out = s.run(timeout=10)
    assert out.strip() == "FAKE QUIT", out
    assert len(_pids(log)) == 1, _pids(log)
    with pytest.raises(RuntimeError, match="already finished"):
        s.run(timeout=10)
    assert len(_pids(log)) == 1, _pids(log)
