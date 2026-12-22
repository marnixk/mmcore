"""TERM dirty-region refresh regressions (#1582)."""

import base64
import os
import time

from harness import MMBasicConsole, TermReplay
from test_term import _connect_bookmark, _open_term, _plain, _quit, _seed_80x25_bookmark
from test_term_replay import _open_replay

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def _b64(data: bytes) -> bytes:
    return base64.b64encode(data)


def _apc(cmd: bytes) -> bytes:
    return b"\x1b_SyncTERM:" + cmd + b"\x1b\\"


def _is_red(rgb) -> bool:
    r, g, b = rgb
    return r > 170 and g < 90 and b < 90


def _is_blue(rgb) -> bool:
    r, g, b = rgb
    return b > 170 and r < 90 and g < 90


def _lum(rgb) -> float:
    r, g, b = rgb
    return 0.299 * r + 0.587 * g + 0.114 * b


RED_PPM8 = b"P6\n8 8\n255\n" + bytes([255, 0, 0]) * 64
BLUE_PPM8 = b"P6\n8 8\n255\n" + bytes([0, 0, 255]) * 64
RED_PPM1 = b"P6\n1 1\n255\n" + bytes([255, 0, 0])
BLUE_PPM1 = b"P6\n1 1\n255\n" + bytes([0, 0, 255])


def _seed_two_bookmarks(con):
    path = "A:/.termconfig"
    assert con.send_line("NEW") == ""
    program = [
        f'10 OPEN "{path}" FOR OUTPUT AS #1',
        '20 PRINT #1, "# TERM bookmarks"',
        '30 PRINT #1, ""',
        '40 PRINT #1, "[bm.0]"',
        '50 PRINT #1, "name=A-Full"',
        '60 PRINT #1, "host=replay"',
        '70 PRINT #1, "port=23"',
        '80 PRINT #1, "echo=0"',
        '90 PRINT #1, "letterboxed=0"',
        '100 PRINT #1, "mode80x25=0"',
        '110 PRINT #1, ""',
        '120 PRINT #1, "[bm.1]"',
        '130 PRINT #1, "name=B-Eighty"',
        '140 PRINT #1, "host=replay"',
        '150 PRINT #1, "port=23"',
        '160 PRINT #1, "echo=0"',
        '170 PRINT #1, "letterboxed=0"',
        '180 PRINT #1, "mode80x25=1"',
        '190 CLOSE #1',
    ]
    for line in program:
        assert con.send_line(line) == ""
    assert con.send_line("RUN", timeout=8) == ""


def _open_bookmarks(con):
    con._ser.sendall(b"\x1b[21~")
    _plain(con.drain(quiet=0.4, timeout=6).decode(errors="replace"))
    con._ser.sendall(b"k")
    return _plain(con.drain(quiet=0.5, timeout=6).decode(errors="replace"))


def _pick_bookmark(con, arrow: bytes):
    con._ser.sendall(arrow)
    _plain(con.drain(quiet=0.3, timeout=4).decode(errors="replace"))
    con._ser.sendall(b"\r")
    return _plain(con.drain(quiet=1.0, timeout=12).decode(errors="replace"))


def _tall_sixel(width=16, height=256) -> bytes:
    bands = (height + 5) // 6
    return (
        b'\x1bPq"1;1;%d;%d#0;2;100;0;0' % (width, height)
        + b"!%d~" % width
        + (b"-!%d~" % width) * (bands - 1)
        + b"\x1b\\"
    )


def test_mid_cell_dy_presents_top_of_img_lo(kernel_image):
    """#1582: a mid-cell image (DY=16, 80x25 EGA cell_h=14) must present
    the scanlines of row img_lo above T.img_y when that row is dirty.

    MODE 18 (640x360) is a short even-width display, so the 80x25 fallback
    uses the 8x14 EGA face with cell_h=14 and pane_top=5 without hitting
    QEMU's odd-width MODE 20 scanout shear (#1050).
    """
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_80x25_bookmark(con, host="replay")
        assert con.send_line("MODE 18,32") == ""
        assert con.screen_size() == (640, 360)
        _open_term(con, "TERM", quiet=0.8, timeout=10.0)
        _connect_bookmark(con)
        assert con.screen_size() == (640, 360)

        replay = TermReplay(con, "127.0.0.1", 1)
        try:
            # Move the cursor off row 1 so only the image is there.
            replay._to_guest(b"\x1b[3;10H")
            time.sleep(0.4)
            replay.pump_once(recv_tcp=False)

            # MODE 18 80x25 EGA: pane_left=0, pane_top=5, cell_h=14.
            px0, py0 = 0, 5
            replay._to_guest(
                _apc(b"C;DrawPPMBlob;DX=0;DY=16;" + _b64(RED_PPM8))
            )
            time.sleep(0.5)
            replay.pump_once(recv_tcp=False)
            red = con.screen_pixels([(px0 + 2, py0 + 18),
                                     (px0 + 4, py0 + 22)])
            assert all(_is_red(p) for p in red), red

            top_before = con.screen_pixels(
                [(px0 + x, py0 + 14 + dy) for x in (1, 4)
                 for dy in (0, 1)]
            )
            assert all(_lum(p) < 30 for p in top_before), top_before

            # Draw a solid block in row 1: the top two scanlines (y 14..15
            # of the cell) are above the image and used to be clipped from
            # the present.
            replay._to_guest(b"\x1b[2;1H\xdb")
            time.sleep(0.5)
            replay.pump_once(recv_tcp=False)
            top_after = con.screen_pixels(
                [(px0 + x, py0 + 14 + dy) for x in (1, 4)
                 for dy in (0, 1)]
            )
            assert all(_lum(p) > 60 for p in top_after), top_after
        finally:
            replay.stop()
        _quit(con)
        assert con.send_line("PRINT 2+3") == "5"
    finally:
        con.stop()


def test_burst_of_images_unions_dirty_rect(kernel_image):
    """#1582: two images fed in one burst must present both boxes, not the
    last image's box only."""
    con = MMBasicConsole(kernel_image)
    con.start()
    replay = TermReplay(con, "127.0.0.1", 1)
    try:
        _open_replay(con, replay, connect=False)
        burst = (
            _apc(b"C;DrawPPMBlob;DX=0;DY=0;" + _b64(RED_PPM1))
            + _apc(b"C;DrawPPMBlob;DX=64;DY=0;" + _b64(BLUE_PPM1))
        )
        replay._to_guest(burst, chunk=len(burst) + 16)
        time.sleep(0.5)
        replay.pump_once(recv_tcp=False)
        # Boxed MODE 14: pane_left=20, so DX=0 is x=160 and DX=64 is x=224.
        hits = con.screen_pixels([(160, 0), (224, 0)])
        assert _is_red(hits[0]), f"first image lost: {hits}"
        assert _is_blue(hits[1]), f"second image lost: {hits}"
        _quit(con)
        assert con.send_line("PRINT 4+4") == "8"
    finally:
        replay.stop()
        con.stop()


def test_bookmark_connect_reallocates_image_plane(kernel_image):
    """#1582: connecting a bookmark that changes mode must free the old
    plane so the next image allocates the new pane geometry."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        _seed_two_bookmarks(con)
        assert con.send_line("MODE 11,32") == ""
        _open_term(con, "TERM", quiet=0.8, timeout=10.0)

        # Start on A-Full (list starts at index 0), move to B-Eighty.
        listing = _open_bookmarks(con)
        assert "A-Full" in listing and "B-Eighty" in listing
        _pick_bookmark(con, b"\x1b[B")
        assert con.screen_size() == (640, 400)

        replay = TermReplay(con, "127.0.0.1", 1)
        try:
            # Allocate the small 80x25 plane (640x400).
            replay._to_guest(
                _apc(b"C;DrawPPMBlob;DX=0;DY=0;" + _b64(RED_PPM8))
            )
            time.sleep(0.5)
            replay.pump_once(recv_tcp=False)
            assert _is_red(con.screen_pixels([(2, 2)])[0])

            # Switch to A-Full (index 0) -> MODE 11 1280x720, larger plane.
            _open_bookmarks(con)
            _pick_bookmark(con, b"\x1b[A")
            assert con.screen_size() == (1280, 720)

            replay._to_guest(
                _apc(b"C;DrawPPMBlob;DX=1000;DY=100;" + _b64(BLUE_PPM8))
            )
            time.sleep(0.5)
            replay.pump_once(recv_tcp=False)
            hit = con.screen_pixels([(1002, 102)])[0]
            assert _is_blue(hit), f"new plane clipped to old width: {hit}"
        finally:
            replay.stop()
        _quit(con)
        assert con.send_line("PRINT 5+5") == "10"
    finally:
        con.stop()


def test_sixel_raster_clamps_to_decstbm_region(kernel_image):
    """#1582: a raster sixel in a DECSTBM sub-region is clipped at the
    region bottom instead of maxh running to the pane height."""
    con = MMBasicConsole(kernel_image)
    con.start()
    replay = TermReplay(con, "127.0.0.1", 1)
    try:
        _open_replay(con, replay, connect=False)
        # Rows 1..10 are a 160px region in the boxed pane (cell_h=16).
        replay._to_guest(b"\x1b[1;10r\x1b[1;1H" + _tall_sixel())
        time.sleep(0.8)
        replay.pump_once(recv_tcp=False)
        below = con.screen_pixels([(160, 170), (168, 180), (160, 200),
                                   (168, 250)])
        assert not any(_is_red(p) for p in below), below
        _quit(con)
        assert con.send_line("PRINT 6+6") == "12"
    finally:
        replay.stop()
        con.stop()


def test_term_dirty_geometry_static_guards():
    """#1582: status bar stays out of the pane/image AABB and the bookmark
    path drops the stale plane before switching mode."""
    term = open(
        os.path.join(REPO, "mmbasic", "src", "cmd_term.c"), encoding="utf-8"
    ).read()
    # Both image entry points union T.img_* instead of overwriting.
    assert term.count("term_img_union(") >= 3
    # Status drawing is keyed and presented separately, not unioned into px.
    assert "term_status_key(" in term
    assert "strcmp(key, T.status_key)" in term
    assert "term_rect_union(&px, &py, &pw, &ph, 0, term_status_y()" not in term
    assert "term_present_async_rect(0, term_status_y()" in term
    # Bookmark connect frees the plane and clears img_dirty before layout.
    body = term[term.index("static void term_bm_connect(void)"):]
    body = body[:body.index("static void term_dlg_close(void)")]
    apply = body.index("term_apply_session_mode();")
    assert body.index("term_plane_free(g_console);") < apply
    assert body.index("T.img_dirty = 0;") < apply
