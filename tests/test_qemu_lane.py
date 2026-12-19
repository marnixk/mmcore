"""Host-side tests for the QEMU lane lock (#1518)."""

import fcntl
import subprocess
import sys

import pytest

from harness import qemu_harness as qh

_PROBE = """
import fcntl, sys
path, mode = sys.argv[1], sys.argv[2]
fh = open(path, "w")
flag = fcntl.LOCK_EX if mode == "ex" else fcntl.LOCK_SH
try:
    fcntl.flock(fh.fileno(), flag | fcntl.LOCK_NB)
except BlockingIOError:
    print("blocked")
else:
    fcntl.flock(fh.fileno(), fcntl.LOCK_UN)
    print("ok")
"""


def _probe(path, mode):
    res = subprocess.run(
        [sys.executable, "-c", _PROBE, str(path), mode],
        check=True,
        capture_output=True,
        text=True,
    )
    return res.stdout.strip()


@pytest.fixture
def lane(tmp_path, monkeypatch):
    path = tmp_path / "qemu.lane"
    monkeypatch.setattr(qh, "_QEMU_LANE_LOCK", str(path))
    assert qh._lane_fh is None
    assert qh._lane_shared == 0 and qh._lane_exclusive == 0
    yield path
    if qh._lane_fh is not None:
        fcntl.flock(qh._lane_fh.fileno(), fcntl.LOCK_UN)
        qh._lane_fh.close()
        qh._lane_fh = None
    qh._lane_shared = 0
    qh._lane_exclusive = 0


def test_exclusive_upgrades_shared_lane_and_downgrades(lane):
    qh._acquire_qemu_lane(False)
    assert _probe(lane, "ex") == "blocked"
    assert _probe(lane, "sh") == "ok"

    qh._acquire_qemu_lane(True)
    assert _probe(lane, "sh") == "blocked"
    assert _probe(lane, "ex") == "blocked"

    qh._release_qemu_lane(exclusive=True)
    assert _probe(lane, "ex") == "blocked"
    assert _probe(lane, "sh") == "ok"

    qh._release_qemu_lane(exclusive=False)
    assert _probe(lane, "ex") == "ok"
    assert _probe(lane, "sh") == "ok"


def test_exclusive_reentrant_and_shared_overlap(lane):
    qh._acquire_qemu_lane(True)
    qh._acquire_qemu_lane(True)
    qh._acquire_qemu_lane(False)
    assert _probe(lane, "sh") == "blocked"

    qh._release_qemu_lane(exclusive=True)
    assert _probe(lane, "sh") == "blocked"

    qh._release_qemu_lane(exclusive=True)
    assert _probe(lane, "ex") == "blocked"
    assert _probe(lane, "sh") == "ok"

    qh._release_qemu_lane(exclusive=False)
    assert _probe(lane, "ex") == "ok"
