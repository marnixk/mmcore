"""AFK Mystify-style screensaver: starts, draws, and restores the mode."""

import os
import shutil
import subprocess
import sys
import time

import pytest

from harness import MMBasicConsole

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(REPO, "mmbasic", "src")

AFK_IDLE_DRIVER = r'''
#include "mmb_priv.h"
#include "frontend.h"
#include "session.h"

#include <stdio.h>
#include <string.h>

static mmb s_ctx[MMB_MAX_CONSOLES];
mmb *g_mmb[MMB_MAX_CONSOLES];
mmb *g_cur;
int g_console;

static unsigned s_now;
static int s_visible;
static int s_visible_app;
static int s_app_console[MMB_MAX_CONSOLES];
static int s_juke;
static int s_ftp;
static int s_mouse_present, s_mouse_x, s_mouse_y, s_mouse_buttons, s_mouse_wheel;
static int fails;

#define CHECK(cond, msg)                                                       \
	do                                                                     \
	{                                                                      \
		if (!(cond))                                                   \
		{                                                              \
			fprintf(stderr, "FAIL %s\n", msg);                     \
			fails++;                                               \
		}                                                              \
	} while (0)

unsigned mmb_now_ms(void) { return s_now; }
void mmb_error(const char *msg) { (void)msg; }
void mmb_gfx_set_mode(int mode, int bits) { (void)mode; (void)bits; }
void mmb_gfx_reset_console(int wipe) { (void)wipe; }
void mmb_gfx_cls(unsigned rgb) { (void)rgb; }
void mmb_gfx_line(int x0, int y0, int x1, int y1, unsigned rgb, int lw)
{ (void)x0; (void)y0; (void)x1; (void)y1; (void)rgb; (void)lw; }
void mmb_gfx_box(int x, int y, int w, int h, unsigned rgb, int lw, int fill)
{ (void)x; (void)y; (void)w; (void)h; (void)rgb; (void)lw; (void)fill; }
void mmb_gfx_text(int x, int y, const char *s, unsigned rgb)
{ (void)x; (void)y; (void)s; (void)rgb; }
void mmb_gfx_dirty_add(int x, int y, int w, int h)
{ (void)x; (void)y; (void)w; (void)h; }
void mmb_gfx_present(void) {}
int mmb_editor_theme_rgb(const char *name, unsigned *rgb)
{ (void)name; (void)rgb; return 0; }

int mmb_front_in_app(void) { return s_visible_app; }
int mmb_front_in_app_console(int idx)
{
	if (idx < 0 || idx >= MMB_MAX_CONSOLES)
		return 0;
	if (idx == g_console && s_visible_app)
		return 1;
	return s_app_console[idx];
}
int mmb_console_visible(void) { return s_visible; }
int mmb_juke_playing(void) { return s_juke; }
int mmb_ftp_running(void) { return s_ftp; }
int mmb_mouse_read(mmb_mouse_state *out)
{
	if (out)
	{
		out->present = s_mouse_present;
		out->x = s_mouse_x;
		out->y = s_mouse_y;
		out->buttons = s_mouse_buttons;
		out->wheel = s_mouse_wheel;
	}
	return s_mouse_present;
}

static void reset(void)
{
	memset(s_ctx, 0, sizeof s_ctx);
	memset(g_mmb, 0, sizeof g_mmb);
	g_mmb[0] = &s_ctx[0];
	g_mmb[1] = &s_ctx[1];
	g_console = 0;
	g_cur = &s_ctx[0];
	s_now = 0;
	s_visible = 0;
	s_visible_app = 0;
	memset(s_app_console, 0, sizeof s_app_console);
	s_juke = 0;
	s_ftp = 0;
	s_mouse_present = 0;
	s_mouse_x = s_mouse_y = s_mouse_buttons = s_mouse_wheel = 0;
	fails = 0;
}

static void at(unsigned t) { s_now = t; }
static int in_afk(void) { return mmb_in_afk(); }
static void leave_afk(void)
{
	if (in_afk())
		mmb_afk_key(3);
}

static void setup_locked(unsigned minutes)
{
	reset();
	G.opt.lock_after = (int)minutes;
	at(0);
	mmb_activity_touch();
}

static int scenario_trigger(void)
{
	setup_locked(1);
	at(59999);
	mmb_afk_poll();
	CHECK(!in_afk(), "does not trigger before n minutes");
	at(60000);
	mmb_afk_poll();
	CHECK(in_afk(), "triggers at n minutes");
	mmb_afk_key('\r');
	CHECK(!in_afk(), "no password: key exits the auto-started AFK");
	CHECK(g_console == 0 && g_cur == &s_ctx[0], "stays on the same console");
	return fails ? 1 : 0;
}

static int scenario_disabled(void)
{
	reset();
	G.opt.lock_after = 0;
	at(0);
	mmb_activity_touch();
	at(600000);
	mmb_afk_poll();
	CHECK(!in_afk(), "lock_after 0 stays off");
	return fails ? 1 : 0;
}

static int scenario_activity_resets(void)
{
	setup_locked(1);
	at(40000);
	mmb_activity_touch();
	at(99999);
	mmb_afk_poll();
	CHECK(!in_afk(), "activity restarts the countdown");
	at(100000);
	mmb_afk_poll();
	CHECK(in_afk(), "triggers n minutes after the last activity");
	return fails ? 1 : 0;
}

static int scenario_mouse_resets(void)
{
	setup_locked(1);
	s_mouse_present = 1;
	s_mouse_x = 10;
	s_mouse_y = 10;
	at(30000);
	mmb_afk_poll(); /* primes the pointer baseline without touching */
	s_mouse_x = 20;
	at(40000);
	mmb_afk_poll();
	CHECK(!in_afk(), "mouse movement counts as activity");
	at(99999);
	mmb_afk_poll();
	CHECK(!in_afk(), "countdown restarted by mouse movement");
	at(100000);
	mmb_afk_poll();
	CHECK(in_afk(), "triggers after idle time post-mouse");
	return fails ? 1 : 0;
}

static int scenario_visible_app(void)
{
	setup_locked(1);
	s_visible_app = 1;
	at(60000);
	mmb_afk_poll();
	CHECK(!in_afk(), "visible console in an app does not lock");
	s_visible_app = 0;
	at(119999);
	mmb_afk_poll();
	CHECK(!in_afk(), "app session kept the idle timer fresh");
	at(120000);
	mmb_afk_poll();
	CHECK(in_afk(), "triggers once back at the prompt");
	return fails ? 1 : 0;
}

static int scenario_visible_running(void)
{
	setup_locked(1);
	G.running = 1;
	at(60000);
	mmb_afk_poll();
	CHECK(!in_afk(), "program running on the visible console blocks");
	G.running = 0;
	at(119999);
	mmb_afk_poll();
	CHECK(!in_afk(), "running program kept the idle timer fresh");
	at(120000);
	mmb_afk_poll();
	CHECK(in_afk(), "triggers after the program stops");
	return fails ? 1 : 0;
}

static int scenario_other_running(void)
{
	setup_locked(1);
	g_mmb[1]->running = 1;
	at(60000);
	mmb_afk_poll();
	CHECK(!in_afk(), "program on another console blocks");
	at(120000);
	mmb_afk_poll();
	CHECK(!in_afk(), "background RUN keeps blocking");
	g_mmb[1]->running = 0;
	at(179999);
	mmb_afk_poll();
	CHECK(!in_afk(), "idle timer restarts when background RUN ends");
	at(180000);
	mmb_afk_poll();
	CHECK(in_afk(), "triggers n minutes after background RUN ends");
	return fails ? 1 : 0;
}

static int scenario_other_app(void)
{
	setup_locked(1);
	s_app_console[1] = 1;
	at(60000);
	mmb_afk_poll();
	CHECK(!in_afk(), "app on another console blocks");
	at(120000);
	mmb_afk_poll();
	CHECK(!in_afk(), "background app keeps blocking");
	s_app_console[1] = 0;
	at(179999);
	mmb_afk_poll();
	CHECK(!in_afk(), "idle timer restarts when background app closes");
	at(180000);
	mmb_afk_poll();
	CHECK(in_afk(), "triggers n minutes after background app closes");
	return fails ? 1 : 0;
}

static int scenario_juke(void)
{
	setup_locked(1);
	s_juke = 1;
	at(60000);
	mmb_afk_poll();
	CHECK(!in_afk(), "background JUKE playback blocks");
	at(120000);
	mmb_afk_poll();
	CHECK(!in_afk(), "JUKE playing keeps blocking");
	s_juke = 0;
	at(179999);
	mmb_afk_poll();
	CHECK(!in_afk(), "idle timer restarts after JUKE stops");
	at(180000);
	mmb_afk_poll();
	CHECK(in_afk(), "triggers n minutes after JUKE stops");
	return fails ? 1 : 0;
}

static int scenario_ftp(void)
{
	setup_locked(1);
	s_ftp = 1;
	at(60000);
	mmb_afk_poll();
	CHECK(!in_afk(), "running FTP server blocks");
	at(120000);
	mmb_afk_poll();
	CHECK(!in_afk(), "FTP server keeps blocking");
	s_ftp = 0;
	at(179999);
	mmb_afk_poll();
	CHECK(!in_afk(), "idle timer restarts after FTP stops");
	at(180000);
	mmb_afk_poll();
	CHECK(in_afk(), "triggers n minutes after FTP stops");
	return fails ? 1 : 0;
}

static int scenario_leave_resets(void)
{
	setup_locked(1);
	at(60000);
	mmb_afk_poll();
	CHECK(in_afk(), "triggers for leave test");
	leave_afk();
	CHECK(!in_afk(), "Ctrl+C leaves auto-started AFK");
	at(119999);
	mmb_afk_poll();
	CHECK(!in_afk(), "leaving AFK restarts the countdown");
	at(120000);
	mmb_afk_poll();
	CHECK(in_afk(), "triggers n minutes after leaving AFK");
	return fails ? 1 : 0;
}

static int scenario_line_input(void)
{
	setup_locked(1);
	at(30000);
	mmb_line_input_begin();
	at(60000);
	mmb_afk_poll();
	CHECK(!in_afk(), "active blocking line input blocks auto-lock");
	at(300000);
	mmb_afk_poll();
	CHECK(!in_afk(), "long blocking line input stays busy");
	at(400000);
	mmb_activity_touch(); /* a key typed at the prompt */
	mmb_line_input_end();
	at(459999);
	mmb_afk_poll();
	CHECK(!in_afk(), "countdown restarts from prompt activity");
	at(460000);
	mmb_afk_poll();
	CHECK(in_afk(), "triggers n minutes after the prompt ends");
	return fails ? 1 : 0;
}

static int scenario_password(void)
{
	setup_locked(1);
	mmb_afk_hash_password("secret", G.opt.afk_password,
			      (int)sizeof(G.opt.afk_password));
	at(60000);
	mmb_afk_poll();
	CHECK(in_afk(), "triggers with a password armed");
	mmb_afk_key('x');
	CHECK(in_afk(), "auto-AFK shows the password lock");
	{
		const char *pw = "secret\r";
		int i;
		for (i = 0; pw[i]; i++)
			mmb_afk_key(pw[i]);
	}
	CHECK(!in_afk(), "the correct password exits auto-AFK");
	return fails ? 1 : 0;
}

int main(int argc, char **argv)
{
	const char *what = argc > 1 ? argv[1] : "";
	int rc;

	if (strcmp(what, "trigger") == 0)
		rc = scenario_trigger();
	else if (strcmp(what, "disabled") == 0)
		rc = scenario_disabled();
	else if (strcmp(what, "activity") == 0)
		rc = scenario_activity_resets();
	else if (strcmp(what, "mouse") == 0)
		rc = scenario_mouse_resets();
	else if (strcmp(what, "visible_app") == 0)
		rc = scenario_visible_app();
	else if (strcmp(what, "visible_running") == 0)
		rc = scenario_visible_running();
	else if (strcmp(what, "other_running") == 0)
		rc = scenario_other_running();
	else if (strcmp(what, "other_app") == 0)
		rc = scenario_other_app();
	else if (strcmp(what, "juke") == 0)
		rc = scenario_juke();
	else if (strcmp(what, "ftp") == 0)
		rc = scenario_ftp();
	else if (strcmp(what, "leave") == 0)
		rc = scenario_leave_resets();
	else if (strcmp(what, "line_input") == 0)
		rc = scenario_line_input();
	else if (strcmp(what, "password") == 0)
		rc = scenario_password();
	else
	{
		fprintf(stderr, "unknown scenario: %s\n", what);
		return 2;
	}
	if (rc == 0)
		printf("all checks passed\n");
	return rc;
}
'''


def _build_afk_idle_host(tmp_path):
    if shutil.which("cc") is None:
        pytest.skip("needs a host C toolchain (cc)")
    src = os.path.join(tmp_path, "afk_idle_driver.c")
    with open(src, "w", encoding="utf-8") as fh:
        fh.write(AFK_IDLE_DRIVER)
    exe = os.path.join(tmp_path, "afk_idle_host")
    subprocess.run(
        [
            "cc", "-std=c11", "-O0", "-g", "-Wall", "-Wextra", "-Werror",
            "-DMMB_PLATFORM_POSIX",
            "-I", os.path.join(REPO, "mmbasic", "include"),
            "-I", SRC,
            "-o", exe,
            src,
            os.path.join(SRC, "cmd_afk.c"),
        ],
        check=True,
        cwd=REPO,
    )
    return exe


@pytest.fixture(scope="module")
def afk_idle_host(tmp_path_factory):
    return _build_afk_idle_host(tmp_path_factory.mktemp("afk_idle"))


def _run_afk_scenario(exe, scenario):
    out = subprocess.run(
        [exe, scenario], capture_output=True, text=True, timeout=30
    )
    assert out.returncode == 0, out.stdout + out.stderr
    assert "all checks passed" in out.stdout, out.stdout + out.stderr


def test_lock_after_triggers_with_fake_clock(afk_idle_host):
    _run_afk_scenario(afk_idle_host, "trigger")


def test_lock_after_zero_stays_off(afk_idle_host):
    _run_afk_scenario(afk_idle_host, "disabled")


def test_lock_after_any_activity_resets_timer(afk_idle_host):
    _run_afk_scenario(afk_idle_host, "activity")
    _run_afk_scenario(afk_idle_host, "mouse")


def test_lock_after_blocked_by_visible_app_or_run(afk_idle_host):
    _run_afk_scenario(afk_idle_host, "visible_app")
    _run_afk_scenario(afk_idle_host, "visible_running")


def test_lock_after_blocked_by_other_console(afk_idle_host):
    _run_afk_scenario(afk_idle_host, "other_running")
    _run_afk_scenario(afk_idle_host, "other_app")


def test_lock_after_blocked_by_background_juke_and_ftp(afk_idle_host):
    _run_afk_scenario(afk_idle_host, "juke")
    _run_afk_scenario(afk_idle_host, "ftp")


def test_lock_after_leave_resets_and_password_locks(afk_idle_host):
    _run_afk_scenario(afk_idle_host, "leave")
    _run_afk_scenario(afk_idle_host, "password")


def test_lock_after_blocked_by_blocking_line_input(afk_idle_host):
    """#1570: INPUT/LINE INPUT prompts stay busy and touch activity on keys."""
    _run_afk_scenario(afk_idle_host, "line_input")


def _lit_fraction(con) -> float:
    """Fraction of the framebuffer above a low brightness threshold."""
    png = con.capture_png()
    out = subprocess.run(
        [
            "convert", png, "-colorspace", "gray", "-threshold", "8%",
            "-format", "%[fx:mean]", "info:",
        ],
        check=True, capture_output=True, text=True,
    ).stdout.strip()
    return float(out)


def _peak_lit(con, samples: int = 10, gap: float = 0.35) -> float:
    """Peak lit fraction across several captures.

    QEMU repaints the whole frame through a slow emulated clear, so a single
    capture can land in the black phase; sample until a drawn frame is seen.
    """
    best = 0.0
    for _ in range(samples):
        best = max(best, _lit_fraction(con))
        if best > 0.0005:
            break
        time.sleep(gap)
    return best


def test_afk_draws_and_enter_exits(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        before = con.send_line("PRINT MM.INFO(MODE)")
        con.drain(quiet=0.2)
        con._ser.sendall(b"AFK\r")
        con.drain(quiet=0.8, timeout=8)
        assert _peak_lit(con) > 0.0005
        # Enter exits and restores the previous mode and prompt.
        con._ser.sendall(b"\r")
        con.drain(quiet=0.6, timeout=8)
        assert con.send_line("PRINT MM.INFO(MODE)") == before
        assert con.send_line("PRINT 1+1") == "2"
    finally:
        con.stop()


def test_afk_exit_homes_pages_and_framebuffer(kernel_image):
    """#1185: AFK homes PAGE WRITE/DISPLAY and the framebuffer target to 0.

    The saved page/framebuffer fields were dead code: afk_leave() only
    restored mode/bits and reset the console. A non-default page state before
    AFK must not come back afterwards (that would leave the prompt on an
    off-screen page), so draw after exit and check the pixel landed on page 0.
    """
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line("MODE 12") == ""
        # Enter AFK from a non-default page/framebuffer state.
        assert con.send_line("PAGE WRITE 1") == ""
        assert con.send_line("PAGE DISPLAY 1") == ""
        con.drain(quiet=0.2)
        con._ser.sendall(b"AFK\r")
        con.drain(quiet=0.8, timeout=8)
        assert _peak_lit(con) > 0.0005
        con._ser.sendall(b"\r")
        con.drain(quiet=0.6, timeout=8)
        assert con.send_line("PRINT 1+1") == "2"
        # PAGE WRITE/DISPLAY are back at 0, not the page 1 AFK started from:
        # a drawn pixel lands on page 0 and nowhere else.
        assert con.send_line("CLS") == ""
        assert con.send_line("PIXEL 200,200,RGB(255,0,0)") == ""
        assert (int(con.send_line("PRINT PIXEL(200,200,0)")) & 0xFFFFFF) == 0xFF0000
        assert (int(con.send_line("PRINT PIXEL(200,200,1)")) & 0xFFFFFF) != 0xFF0000
    finally:
        con.stop()


def test_afk_ctrl_c_exits(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        con.drain(quiet=0.2)
        con._ser.sendall(b"AFK\r")
        con.drain(quiet=0.8, timeout=8)
        assert _peak_lit(con) > 0.0005
        con._ser.sendall(bytes([3]))
        con.drain(quiet=0.6, timeout=8)
        assert con.send_line("PRINT 2+2") == "4"
    finally:
        con.stop()


def test_afk_follows_turbo_theme(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line("OPTION THEME TURBO") == ""
        con.drain(quiet=0.2)
        con._ser.sendall(b"AFK\r")
        con.drain(quiet=0.8, timeout=8)
        assert _peak_lit(con) > 0.0005
        con._ser.sendall(b"\r")
        con.drain(quiet=0.6, timeout=8)
        assert con.send_line("OPTION THEME SLATE") == ""
    finally:
        con.stop()


def test_afk_not_available_in_run(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPEN "AFK.BAS" FOR OUTPUT AS #1') == ""
        assert con.send_line('PRINT #1, "AFK"') == ""
        assert con.send_line("CLOSE #1") == ""
        out = con.send_line('RUN "AFK.BAS"').upper()
        assert "NOT AVAILABLE IN RUN" in out, out
    finally:
        con.stop()


def test_afk_password_listed_and_hidden(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPTION AFK PASSWORD "secret"') == ""
        listed = con.send_line("OPTION LIST")
        assert "AFK PASSWORD" in listed
        assert "secret" not in listed
        # An empty password disarms like FORGET.
        assert con.send_line('OPTION AFK PASSWORD ""') == ""
        assert "AFK PASSWORD" not in con.send_line("OPTION LIST")
        # FORGET removes it again.
        assert con.send_line('OPTION AFK PASSWORD "secret"') == ""
        assert con.send_line("OPTION AFK PASSWORD FORGET") == ""
        assert "AFK PASSWORD" not in con.send_line("OPTION LIST")
    finally:
        con.stop()


def test_afk_password_locks_and_wrong_then_right(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPTION AFK PASSWORD "secret"') == ""
        con.drain(quiet=0.2)
        con._ser.sendall(b"AFK\r")
        con.drain(quiet=0.8, timeout=8)
        assert _peak_lit(con) > 0.0005
        # A key stops the animation and raises the lock prompt.
        con._ser.sendall(b" ")
        con.drain(quiet=0.5, timeout=4)
        # A wrong password keeps AFK locked, so a command is swallowed.
        con._ser.sendall(b"wrong\r")
        con.drain(quiet=0.4, timeout=3)
        con._ser.sendall(b"PRINT 5+5\r")
        locked = con.drain(quiet=0.6, timeout=4)
        assert b"10" not in locked
        # The right password exits; the prompt is back.
        con._ser.sendall(b"secret\r")
        con.drain(quiet=0.8, timeout=8)
        assert con.send_line("PRINT 6*7") == "42"
    finally:
        con.stop()


def test_afk_escape_cancels_lock_and_resumes(kernel_image):
    """#1178: Escape cancels the lock dialog and resumes the animation."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPTION AFK PASSWORD "secret"') == ""
        con.drain(quiet=0.2)
        con._ser.sendall(b"AFK\r")
        con.drain(quiet=0.8, timeout=8)
        assert _peak_lit(con) > 0.0005
        # Any key raises the lock and freezes the animation.
        con._ser.sendall(b" ")
        con.drain(quiet=0.5, timeout=4)
        frozen = con.capture_png()
        time.sleep(0.6)
        assert con.image_diff_ratio(frozen) < 0.001, "animation did not stop"
        # Escape drops the lock and the frame starts changing again.
        con._ser.sendall(bytes([27]))
        con.drain(quiet=0.5, timeout=4)
        assert _peak_lit(con) > 0.0005
        # AFK is still the active app, in its own 960x540 mode.
        assert con.screen_size() == (960, 540)
        moving = con.capture_png()
        time.sleep(0.6)
        assert con.image_diff_ratio(moving) > 0.001, "animation did not resume"
        # A later key re-arms the lock, and the right password still exits.
        con._ser.sendall(b" ")
        con.drain(quiet=0.4, timeout=3)
        con._ser.sendall(b"secret\r")
        con.drain(quiet=0.8, timeout=8)
        assert con.send_line("PRINT 7*6") == "42"
    finally:
        con.stop()


def test_afk_uses_chromebook_mode_for_19_and_20(kernel_image):
    """#1179: AFK renders in MODE 19 when the console is already in 19/20."""
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        # A MODE 19 console: AFK keeps the 1366x768 panel size.
        assert con.send_line("MODE 19,32") == ""
        con._ser.sendall(b"AFK\r")
        con.drain(quiet=0.8, timeout=8)
        assert con.screen_size() == (1366, 768)
        assert _peak_lit(con) > 0.0005
        con._ser.sendall(b"\r")
        con.drain(quiet=0.6, timeout=8)
        assert con.send_line("PRINT MM.INFO(MODE)") == "19.32"

        # A MODE 20 console also renders AFK in MODE 19 (1366x768), then the
        # console's own 683x384 mode comes back.
        assert con.send_line("MODE 20,32") == ""
        con._ser.sendall(b"AFK\r")
        con.drain(quiet=0.8, timeout=8)
        assert con.screen_size() == (1366, 768)
        con._ser.sendall(b"\r")
        con.drain(quiet=0.6, timeout=8)
        assert con.send_line("PRINT MM.INFO(MODE)") == "20.32"

        # Any other console mode still gets AFK's 960x540 MODE 12.
        assert con.send_line("MODE 11,16") == ""
        con._ser.sendall(b"AFK\r")
        con.drain(quiet=0.8, timeout=8)
        assert con.screen_size() == (960, 540)
        con._ser.sendall(b"\r")
        con.drain(quiet=0.6, timeout=8)
        assert con.send_line("PRINT MM.INFO(MODE)") == "11.16"
    finally:
        con.stop()


def test_afk_password_forget_exits_on_key(kernel_image):
    con = MMBasicConsole(kernel_image)
    con.start()
    try:
        assert con.send_line('OPTION AFK PASSWORD "hunter2"') == ""
        assert con.send_line("OPTION AFK PASSWORD FORGET") == ""
        con.drain(quiet=0.2)
        con._ser.sendall(b"AFK\r")
        con.drain(quiet=0.8, timeout=8)
        assert _peak_lit(con) > 0.0005
        # No lock armed: the first key exits as before.
        con._ser.sendall(b"\r")
        con.drain(quiet=0.6, timeout=8)
        assert con.send_line("PRINT 8+1") == "9"
    finally:
        con.stop()
