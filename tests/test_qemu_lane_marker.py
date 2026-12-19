"""Per-test qemu_exclusive marker holds the QEMU lane exclusively (#1518)."""

import pytest

from harness import qemu_harness as qh
from test_qemu_lane import _probe


def _probe_lane(mode):
    return _probe(qh._QEMU_LANE_LOCK, mode)


def test_module_console_holds_shared_lane(console):
    assert console.exclusive is False
    assert _probe_lane("ex") == "blocked"
    assert _probe_lane("sh") == "ok"


@pytest.mark.qemu_exclusive
def test_per_test_marker_upgrades_existing_shared_lane(console):
    assert console.exclusive is False
    assert _probe_lane("ex") == "blocked"
    assert _probe_lane("sh") == "blocked"


def test_lane_downgrades_after_marked_test(console):
    assert console.exclusive is False
    assert _probe_lane("ex") == "blocked"
    assert _probe_lane("sh") == "ok"
