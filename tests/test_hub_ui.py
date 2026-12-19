"""HUB screens (#1526): key handling and layout in the native SDL build.

Drives ``native/mmcore`` through ``native_harness.NativeSession`` against the
hermetic fixture server from ``test_hub.py``. Covers tab switching, opening the
detail page, Esc returning to the same tab/selection, and remove with N/Y.

The pure layout maths live in ``test_hub_layout.py``; these tests need the SDL
backend and are skipped without it.
"""

import os
import shutil
import time

import pytest

from native_harness import NativeSession, Ppm, SDL_BIN, build_native, \
    sdl_backend_available
from test_hub import APPS, BIN, HubServer, app_entry, index_doc, \
    make_app, preinstall, run as hub_run, set_url, solid_png

pytestmark = pytest.mark.skipif(
    shutil.which("cc") is None or shutil.which("make") is None,
    reason="needs a host C toolchain (cc/make)",
)


@pytest.fixture(scope="module")
def native_mmcore():
    build_native()
    if not sdl_backend_available():
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    return SDL_BIN


@pytest.fixture()
def hub():
    s = HubServer(None)
    s.add_apps()
    try:
        yield s
    finally:
        s.close()


def _session(tmp_path, hub, mode="9,16", preinstalled=("jetpack",)):
    root = os.path.join(str(tmp_path), "root")
    os.makedirs(os.path.join(root, "C", "APPS"), exist_ok=True)
    for app_id in preinstalled:
        preinstall(root, app_id, make_app(app_id, app_id.title(), "1.0"))
    work = os.path.join(str(tmp_path), "work")
    s = NativeSession(work, env={
        "MMB_DRIVE_ROOT": root,
        "MMCORE_RELEASE_VERSION": "0.312.0",
    })
    s.feed('OPTION PATH "C:/APPS/"')
    s.feed(set_url(hub.base))
    s.feed("MODE %s" % mode)
    s.feed("HUB")
    s.wait_ms(2000)
    s.start()
    return s, root


def _same(a: Ppm, b: Ppm) -> bool:
    return a.data == b.data


def _wait_file(path, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if os.path.isfile(path):
            return True
        time.sleep(0.02)
    return False


def _yellow(ppm):
    d = ppm.data
    n = 0
    for i in range(0, len(d), 3):
        r, g, b = d[i], d[i + 1], d[i + 2]
        if r > 200 and g > 200 and b < 90:
            n += 1
    return n


@pytest.mark.parametrize("mode", ["9,16", "11,16"])
def test_listing_skips_preview_and_shows_icon(native_mmcore, hub, tmp_path,
                                              mode):
    """#1561: the list is text-only on the side and never fetches previews;
    row icons still load, and the detail screen keeps hero and shots."""
    entry = app_entry("jetpack", category="GAMES")
    entry["hero"] = "info/jetpack/HERO.PNG"
    entry["thumb"] = "info/jetpack/thumb.png"
    entry["shots"] = ["info/jetpack/shot1.png"]
    hub.add_index("/index.json", index_doc(apps=[entry]))
    hub.routes["/info/jetpack/HERO.PNG"] = (
        200, solid_png((255, 255, 0)), "image/png")
    hub.routes["/info/jetpack/thumb.png"] = (
        200, solid_png((255, 0, 255)), "image/png")
    hub.routes["/info/jetpack/shot1.png"] = (
        200, solid_png((0, 255, 255)), "image/png")
    hub.routes["/info/jetpack/icon.png"] = (
        200, solid_png((255, 255, 0)), "image/png")
    s, _ = _session(tmp_path, hub, mode=mode, preinstalled=())
    listing = s.snapshot("listing.ppm")
    assert _yellow(listing) > 20, "list row icon did not render"
    assert "/info/jetpack/HERO.PNG" not in hub.requests, hub.requests
    assert "/info/jetpack/thumb.png" not in hub.requests, hub.requests
    assert "/info/jetpack/shot1.png" not in hub.requests, hub.requests

    s.key("enter")
    s.wait_ms(900)
    detail = s.snapshot("detail.ppm")
    assert not _same(listing, detail)
    assert "/info/jetpack/HERO.PNG" in hub.requests, hub.requests
    assert "/info/jetpack/shot1.png" in hub.requests, hub.requests
    s.quit()
    out = s.wait()
    assert "?SYNTAX" not in out, out


def test_scrolling_cached_list_makes_no_requests(native_mmcore, hub, tmp_path):
    """#1561: once icons are cached, moving through the list fetches nothing."""
    s, _ = _session(tmp_path, hub)
    s.snapshot("ready.ppm")
    hub.requests.clear()
    for key in ("down", "down", "up", "right", "left"):
        s.key(key)
        s.wait_ms(120)
    s.snapshot("scrolled.ppm")
    assert hub.requests == [], hub.requests
    s.quit()
    out = s.wait()
    assert "?SYNTAX" not in out, out


def test_asset_download_keeps_mix_gap_short(native_mmcore, hub, tmp_path):
    """#1560: a slow asset download keeps audio mixing (Juke) serviced."""
    entry = app_entry("jetpack", category="GAMES")
    hub.add_index("/index.json", index_doc(apps=[entry]))
    hub.routes["/info/jetpack/icon.png"] = (
        200, solid_png((255, 255, 0)), "image/png")
    hub.pre_delay("/info/jetpack/icon.png", 0.45)
    root = os.path.join(str(tmp_path), "root")
    os.makedirs(os.path.join(root, "C", "APPS"), exist_ok=True)
    work = os.path.join(str(tmp_path), "work")
    trace = os.path.join(str(tmp_path), "mix.trace")
    s = NativeSession(work, env={
        "MMB_DRIVE_ROOT": root,
        "MMCORE_RELEASE_VERSION": "0.312.0",
        "MMCORE_MIX_TRACE": trace,
    })
    s.feed('OPTION PATH "C:/APPS/"')
    s.feed(set_url(hub.base))
    s.feed("MODE 9,16")
    s.feed("PLAY TONE 440, 880, 15000")
    s.feed("HUB")
    s.wait_ms(2600)
    s.start()
    listing = s.snapshot("slow-listing.ppm")
    s.key("esc")
    s.wait_ms(250)
    s.quit()
    out = s.wait(timeout=40)

    assert "?SYNTAX" not in out and "?HUB" not in out, out
    assert "/info/jetpack/icon.png" in hub.requests, hub.requests
    assert _yellow(listing) > 20, "slow icon did not appear"

    timing = [t for t in hub.timings
              if t[0] == "/info/jetpack/icon.png"]
    assert timing, hub.timings
    _, start_us, end_us = timing[0]
    assert end_us - start_us >= 300_000, timing
    with open(trace) as fh:
        stamps = [int(line) for line in fh if line.strip()]
    inside = [t for t in stamps if start_us <= t <= end_us]
    assert inside, "no mmb_play_mix calls while the asset downloaded"
    before = [t for t in stamps if t < start_us]
    after = [t for t in stamps if t > end_us]
    window = ([before[-1]] if before else []) + inside + \
             ([after[0]] if after else [])
    max_gap_us = max(b - a for a, b in zip(window, window[1:]))
    assert max_gap_us < 20000, (
        "audio mix gap during asset download: %.1f ms" % (max_gap_us / 1000))


def test_hub_paint_keeps_mix_gap_short(native_mmcore, hub, tmp_path):
    """#1571: opening and repainting HUB keeps audio mixing (Juke) serviced.

    The paint trace brackets each full HUB paint so the measured gap covers
    the paint itself and not host-loop idling between frames. Display-grid
    pacing is disabled so the window reflects HUB's paint loops, not the SDL
    present wait.
    """
    entry = app_entry("jetpack", category="GAMES")
    entry["hero"] = "info/jetpack/HERO.PNG"
    hub.add_index("/index.json", index_doc(apps=[entry]))
    hub.routes["/info/jetpack/HERO.PNG"] = (
        200, solid_png((255, 255, 0)), "image/png")
    root = os.path.join(str(tmp_path), "root")
    os.makedirs(os.path.join(root, "C", "APPS"), exist_ok=True)
    work = os.path.join(str(tmp_path), "work")
    trace = os.path.join(str(tmp_path), "mix.trace")
    paint_trace = os.path.join(str(tmp_path), "paint.trace")
    s = NativeSession(work, env={
        "MMB_DRIVE_ROOT": root,
        "MMCORE_RELEASE_VERSION": "0.312.0",
        "MMCORE_MIX_TRACE": trace,
        "MMCORE_HUB_PAINT_TRACE": paint_trace,
        "MMB_SDL_ALIGN_PRESENT": "0",
    })
    s.feed('OPTION PATH "C:/APPS/"')
    s.feed(set_url(hub.base))
    s.feed("MODE 11,16")
    s.feed("PLAY TONE 440, 880, 15000")
    tone = s.mark("tone.mark")
    s.start()
    NativeSession.wait_mark(tone)

    s.feed("HUB")
    time.sleep(1.9)
    s.key("enter")
    time.sleep(0.7)
    s.key("esc")
    time.sleep(0.35)
    s.quit()
    out = s.wait(timeout=40)

    assert "?SYNTAX" not in out and "?HUB" not in out, out
    assert "/index.json" in hub.requests, hub.requests
    assert "/info/jetpack/HERO.PNG" in hub.requests, hub.requests

    with open(trace) as fh:
        stamps = [int(line) for line in fh if line.strip()]
    assert stamps, "no mmb_play_mix calls"
    with open(paint_trace) as fh:
        edges = [int(line) for line in fh if line.strip()]
    assert len(edges) >= 6 and len(edges) % 2 == 0, edges
    windows = list(zip(edges[0::2], edges[1::2]))
    assert len(windows) >= 3, windows

    max_gap_us = 0
    for start_us, end_us in windows:
        before = [t for t in stamps if t <= start_us]
        if not before:
            continue
        seq = [before[-1]]
        seq += [t for t in stamps if start_us < t < end_us]
        seq.append(end_us)
        gap = max(b - a for a, b in zip(seq, seq[1:]))
        if gap > max_gap_us:
            max_gap_us = gap
    assert max_gap_us < 20000, (
        "audio mix gap during HUB paint: %.1f ms" % (max_gap_us / 1000))


def test_detail_loads_about_path(native_mmcore, hub, tmp_path):
    """A path in `about` is fetched; prose with spaces is left as text."""
    entry = app_entry("jetpack", category="GAMES")
    entry["about"] = "info/jetpack/about.txt"
    entry["changes"] = "New maps. Same belt."
    hub.add_index("/index.json", index_doc(apps=[entry]))
    hub.routes["/info/jetpack/about.txt"] = (
        200, b"Fly the jetpack.\n", "text/plain")
    s, _ = _session(tmp_path, hub, preinstalled=())
    s.key("enter")
    s.wait_ms(800)
    s.quit()
    out = s.wait()
    assert "?SYNTAX" not in out, out
    # One HUB session fetches the catalogue and about once per load.
    assert hub.requests.count("/info/jetpack/about.txt") == hub.requests.count(
        "/index.json") > 0, hub.requests


def test_tabs_left_right(native_mmcore, hub, tmp_path):
    s, _ = _session(tmp_path, hub)
    listing = s.snapshot("listing.ppm")
    s.key("right")
    s.wait_ms(180)
    other = s.snapshot("other.ppm")
    s.key("left")
    s.wait_ms(180)
    back = s.snapshot("back.ppm")
    s.quit()
    out = s.wait()
    assert "?SYNTAX" not in out, out
    assert not _same(listing, other), "Right did not change the tab"
    assert _same(listing, back), "Left did not restore the ALL tab"


def test_enter_detail_esc_keeps_selection(native_mmcore, hub, tmp_path):
    s, _ = _session(tmp_path, hub)
    first = s.snapshot("first.ppm")
    s.key("down")
    s.wait_ms(180)
    second = s.snapshot("second.ppm")
    s.key("enter")
    s.wait_ms(250)
    detail = s.snapshot("detail.ppm")
    s.key("esc")
    s.wait_ms(180)
    back = s.snapshot("back.ppm")
    s.quit()
    s.wait()
    assert not _same(first, second), "Down did not move the selection"
    assert not _same(second, detail), "Enter did not open the detail page"
    assert _same(second, back), "Esc did not return to the same selection"


def test_remove_no_keeps_and_yes_deletes(native_mmcore, hub, tmp_path):
    s, root = _session(tmp_path, hub)
    path = os.path.join(root, "C", "APPS", "jetpack.APP")
    assert os.path.isfile(path)
    listing = s.snapshot("listing.ppm")

    s.key("delete")
    s.wait_ms(150)
    modal = s.snapshot("modal.ppm")
    s.text("n")
    s.wait_ms(150)
    kept = s.snapshot("kept.ppm")
    assert not _same(listing, modal), "Del did not open the remove modal"
    assert _same(listing, kept), "N did not return to the listing"
    assert os.path.isfile(path), "N removed the file"

    s.key("delete")
    s.wait_ms(150)
    s.text("y")
    s.wait_ms(400)
    s.quit()
    s.wait()
    assert not os.path.exists(path), "Y did not remove the file"


def test_remove_on_not_installed_does_nothing(native_mmcore, hub, tmp_path):
    s, root = _session(tmp_path, hub)
    # Puzzle is not installed and has no update.
    s.key("down")
    s.wait_ms(180)
    before = s.snapshot("before.ppm")
    s.key("delete")
    s.wait_ms(180)
    after = s.snapshot("after.ppm")
    s.quit()
    s.wait()
    assert _same(before, after), "Del opened remove for a not-installed app"
    assert not os.path.exists(os.path.join(root, "C", "APPS",
                                           "puzzle.APP"))


def test_offline_error_and_esc_leave(native_mmcore, tmp_path):
    import socket

    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]
    sock.close()
    root = os.path.join(str(tmp_path), "root")
    os.makedirs(os.path.join(root, "C", "APPS"), exist_ok=True)
    work = os.path.join(str(tmp_path), "work")
    s = NativeSession(work, env={
        "MMB_DRIVE_ROOT": root,
        "MMCORE_RELEASE_VERSION": "0.312.0",
    })
    s.feed('OPTION HUB URL "http://127.0.0.1:%d/"' % port)
    s.feed("MODE 9,16")
    s.feed("HUB")
    s.wait_ms(1400)
    s.start()
    err = s.snapshot("err.ppm")
    red = 0
    for y in range(0, err.height, 3):
        for x in range(0, err.width, 3):
            r, g, b = err.pixel(x, y)
            if r > 150 and g < 120 and b < 120:
                red += 1
    assert red > 40, "loading screen did not show the red error state"
    s.key("esc")
    s.wait_ms(200)
    left = s.snapshot("left.ppm")
    s.quit()
    out = s.wait()
    assert err.data != left.data, "Esc did not leave the HUB screen"
    assert "?HUB" not in out, out


def test_install_then_run(native_mmcore, hub, tmp_path):
    s, root = _session(tmp_path, hub)
    path = os.path.join(root, "C", "APPS", "puzzle.APP")
    assert not os.path.exists(path)
    s.key("down")
    s.wait_ms(150)
    s.key("enter")
    s.wait_ms(250)
    s.key("enter")          # INSTALL on the detail page
    s.wait_ms(600)
    installed = s.mark("installed")
    s.wait_mark(installed)
    # The install input pump may consume harness steps while the transfer is
    # still unwinding, so poll the file instead of assuming the mark implies
    # the rename has completed.
    assert _wait_file(path), "install did not write puzzle.APP"
    s.key("enter")          # the main button is now RUN
    s.wait_ms(400)
    ran = s.mark("ran")
    s.wait_mark(ran)
    s.quit()
    out = s.wait(timeout=30)
    assert "PUZZLE RAN" in out, out


# --- virtual consoles and single instance (#1548) ---------------------------


def test_switching_console_keeps_hub_state(native_mmcore, hub, tmp_path):
    """Ctrl+Alt+2 must show the other console, not paint HUB over it, and
    Ctrl+Alt+1 must bring the HUB screen back unchanged."""
    s, _ = _session(tmp_path, hub)
    hub_before = s.snapshot("hub-before.ppm")
    s.key("ctrl+alt+2")
    s.wait_ms(300)
    other = s.snapshot("console-2.ppm")
    s.key("ctrl+alt+1")
    s.wait_ms(300)
    hub_back = s.snapshot("hub-back.ppm")
    s.quit()
    out = s.wait()
    assert "?SYNTAX" not in out, out
    assert not _same(hub_before, other), "HUB stayed on the forwarded screen"
    assert _same(hub_before, hub_back), \
        "returning to the HUB console did not restore its screen"


def test_second_hub_instance_is_refused(native_mmcore, hub, tmp_path):
    """HUB is one global app, so starting it on another console while it runs
    is refused and the original keeps its state."""
    s, _ = _session(tmp_path, hub)
    hub_before = s.snapshot("hub-before.ppm")
    s.key("ctrl+alt+2")
    s.wait_ms(300)
    s.feed("HUB")
    s.wait_ms(300)
    s.key("ctrl+alt+1")
    s.wait_ms(300)
    hub_back = s.snapshot("hub-back.ppm")
    s.quit()
    out = s.wait()
    assert "?HUB: already running" in out, out
    assert _same(hub_before, hub_back), \
        "a refused second HUB disturbed the running one"


def _bulk_session(tmp_path, hub, delay=0.03):
    """HUB with a single 8 KB app whose body is served in throttled chunks."""
    hub.add_index("/index.json", index_doc(apps=[app_entry("bulk")]))
    hub.throttle("/apps/bulk.app", delay)
    return _session(tmp_path, hub, preinstalled=())


def _tmp_leftovers(apps_dir):
    if not os.path.isdir(apps_dir):
        return []
    return [n for n in os.listdir(apps_dir) if n.endswith(".tmp")]


def test_esc_cancels_inflight_install(native_mmcore, hub, tmp_path):
    s, root = _bulk_session(tmp_path, hub)
    apps_dir = os.path.join(root, "C", "APPS")
    app = os.path.join(apps_dir, "bulk.APP")

    s.key("enter")          # open the detail page
    s.wait_ms(250)
    detail = s.snapshot("detail.ppm")
    s.key("enter")          # start the blocking INSTALL
    s.key("esc")            # cancelled by the install input pump
    # A following text byte makes the front-end screenshot decoder replay the
    # buffered Esc immediately instead of waiting for its idle timeout, so the
    # cancel does not race the transfer. The no-op moves soak up one harness
    # step per progress callback before the scripted marker runs.
    s.text("x")
    s.move(0, 0)
    s.move(0, 0)
    s.move(0, 0)
    done = s.mark("cancelled")
    s.wait_mark(done)
    back = s.snapshot("back.ppm")
    s.quit()
    out = s.wait(timeout=30)

    assert not os.path.exists(app), "cancel still wrote bulk.APP"
    assert _tmp_leftovers(apps_dir) == [], _tmp_leftovers(apps_dir)
    assert _same(detail, back), "cancel did not return to the detail page"
    assert "?HUB" not in out, out


def test_cancel_button_stops_install(native_mmcore, hub, tmp_path):
    s, root = _bulk_session(tmp_path, hub)
    apps_dir = os.path.join(root, "C", "APPS")
    app = os.path.join(apps_dir, "bulk.APP")

    s.key("enter")
    s.wait_ms(250)
    detail = s.snapshot("detail.ppm")
    s.key("enter")          # start the blocking INSTALL
    # MODE 9 is 1024x768 (p=1). The dialog is 195px tall and centred, and
    # the 44px CANCEL plate sits on the bottom of its clear area: the
    # button spans y 422..465, so its centre is (512, 444).
    s.move(512, 444)
    s.down("l")
    s.up("l")
    s.move(0, 0)
    s.move(0, 0)
    s.move(0, 0)
    done = s.mark("cancelled")
    s.wait_mark(done)
    back = s.snapshot("back.ppm")
    s.quit()
    out = s.wait(timeout=30)

    assert not os.path.exists(app), "CANCEL still wrote bulk.APP"
    assert _tmp_leftovers(apps_dir) == [], _tmp_leftovers(apps_dir)
    assert _same(detail, back), "CANCEL did not return to the detail page"
    assert "?HUB" not in out, out


def _orange(ppm):
    """Pixels in the size-chip / WHAT'S NEW orange, not the gold frame."""
    d = ppm.data
    n = 0
    for i in range(0, len(d), 3):
        r, g, b = d[i], d[i + 1], d[i + 2]
        if r > 230 and 130 < g < 190 and b < 80:
            n += 1
    return n


def test_sparse_metadata_hides_empty_fields(native_mmcore, hub, tmp_path):
    """Empty version, author, summary and size draw nothing, and WHAT'S NEW
    appears only when the index carries a changes blurb."""
    sparse = app_entry("puzzle")
    sparse.update({
        "id": "sparse",
        "title": "Sparse",
        "author": "",
        "version": "",
        "summary": "",
        "size": 0,
        "category": "GAMES",
        "about": "Just the description.",
        "changes": "",
        "icon": "",
        "thumb": "",
        "shots": [],
    })
    rich = app_entry("puzzle", category="GAMES")
    rich["changes"] = "New rotation. Faster drop."
    hub.add_index("/index.json", index_doc(apps=[sparse, rich]))

    s, _ = _session(tmp_path, hub, preinstalled=())
    s.key("enter")
    s.wait_ms(400)
    bare = s.snapshot("bare.ppm")
    s.key("esc")
    s.wait_ms(200)
    s.key("down")
    s.wait_ms(150)
    s.key("enter")
    s.wait_ms(400)
    full = s.snapshot("full.ppm")
    s.quit()
    out = s.wait()

    assert "?HUB" not in out, out
    assert not _same(bare, full)
    assert _orange(bare) < 30, _orange(bare)
    assert _orange(full) > _orange(bare) + 40


# --- offline cache mode (#1544) ---------------------------------------------


def _dead_base():
    import socket

    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]
    sock.close()
    return "http://127.0.0.1:%d/" % port


def _populate_cache(hub, root):
    os.makedirs(os.path.join(root, "C", "APPS"), exist_ok=True)
    out = hub_run(BIN, [set_url(hub.base), "HUB LIST"], root)
    assert "jetpack" in out, out
    assert os.path.isfile(os.path.join(root, "C", "APPS", ".hub",
                                       "index.json")), out


def _offline_session(tmp_path, root):
    work = os.path.join(str(tmp_path), "work-offline")
    s = NativeSession(work, env={
        "MMB_DRIVE_ROOT": root,
        "MMCORE_RELEASE_VERSION": "0.312.0",
    })
    s.feed('OPTION PATH "C:/APPS/"')
    s.feed('OPTION HUB URL "%s"' % _dead_base())
    s.feed("MODE 9,16")
    s.feed("HUB")
    s.wait_ms(2200)
    s.start()
    return s


def _amber_badge(ppm):
    """Pixels in the offline badge amber, not the header's bronze rim."""
    d = ppm.data
    n = 0
    for i in range(0, len(d), 3):
        r, g, b = d[i], d[i + 1], d[i + 2]
        if r > 240 and 185 < g < 225 and 95 < b < 155:
            n += 1
    return n


def test_offline_cached_list_shows_and_run_works(native_mmcore, hub, tmp_path):
    root = os.path.join(str(tmp_path), "root")
    _populate_cache(hub, root)
    preinstall(root, "jetpack", APPS["jetpack"])
    s = _offline_session(tmp_path, root)
    listing = s.snapshot("offline-list.ppm")
    assert _amber_badge(listing) > 20, "offline badge did not draw"
    assert listing.nonblack() > 1000, "offline listing did not draw"

    s.key("enter")          # first row (jetpack) -> detail
    s.wait_ms(350)
    s.key("enter")          # RUN, not INSTALL
    s.wait_ms(400)
    ran = s.mark("ran")
    s.wait_mark(ran)
    s.quit()
    out = s.wait()
    assert "JETPACK RAN" in out, out
    assert "?HUB" not in out, out


def test_offline_install_is_disabled(native_mmcore, hub, tmp_path):
    root = os.path.join(str(tmp_path), "root")
    _populate_cache(hub, root)
    s = _offline_session(tmp_path, root)
    app = os.path.join(root, "C", "APPS", "jetpack.APP")

    s.key("enter")          # first row (jetpack, not installed) -> detail
    s.wait_ms(350)
    before = s.snapshot("offline-detail.ppm")
    s.key("enter")          # should show the OFFLINE note, not download
    s.wait_ms(350)
    after = s.snapshot("offline-note.ppm")
    s.quit()
    out = s.wait()

    assert not _same(before, after), "OFFLINE note did not appear"
    assert not os.path.exists(app), "offline INSTALL wrote the app"
    assert "?HUB" not in out, out
