#include "mmb_priv.h"
#include "frontend.h"
#include "session.h"

#include <string.h>

int g_console = 0;

static int s_initialized[MMB_MAX_CONSOLES];
static int s_shown[MMB_MAX_CONSOLES];
static int s_pending = -1;
/* The console whose screen is actually shown. Unlike g_console this does not
 * change while a background yield callback temporarily selects its owner
 * (#1427), so painting code can tell "focused" from "just running here". */
static int s_visible = 0;

/* Background yield callbacks (yield.c) run while their owning console is not
 * active. Select that console's interpreter context for the callback and hand
 * the real one back afterwards. Only one callback runs at a time, so a single
 * saved pair is enough. */
static int s_bg_saved_console = -1;
static mmb *s_bg_saved_cur;

int mmb_bg_console_enter(int console)
{
	if (console < 0 || console >= MMB_MAX_CONSOLES)
		return 0;
	if (console == g_console || !g_mmb[console])
		return 0;
	s_bg_saved_console = g_console;
	s_bg_saved_cur = g_cur;
	g_console = console;
	g_cur = g_mmb[console];
	return 1;
}

void mmb_bg_console_leave(void)
{
	if (s_bg_saved_console < 0)
		return;
	g_console = s_bg_saved_console;
	g_cur = s_bg_saved_cur;
	s_bg_saved_console = -1;
}

int mmb_console_switch_pending(void)
{
	return s_pending >= 0;
}

void mmb_console_init(void)
{
	memset(s_initialized, 0, sizeof(s_initialized));
	memset(s_shown, 0, sizeof(s_shown));
	g_console = 0;
	s_visible = 0;
	g_cur = g_mmb[0];
	g_cur->gfx.background = 0;
	s_initialized[0] = 1;
	s_shown[0] = 1; /* the host prints the boot banner and prompt */
	mmb_front_select(0);
}

int mmb_console_count(void)
{
	return MMB_MAX_CONSOLES;
}

int mmb_console_active(void)
{
	return g_console;
}

int mmb_console_visible(void)
{
	return s_visible;
}

/* Release the interpreter-owned allocations (vars, graphics pages, sprites)
 * of one context. mmb_reset() operates on g_cur. */
static void console_free_context(mmb *m)
{
	mmb *save = g_cur;

	if (!m)
		return;
	g_cur = m;
	mmb_reset();
	g_cur = save;
}

void mmb_console_reset(void)
{
	const mmb_platform *plat = G.plat;
	int i;

	/* Cold-boot the app layer: a warm reset must leave every virtual console
	 * exactly as a fresh boot would, so the per-console app arrays and the
	 * shared session data they keep are cleared, not just the active
	 * console's (#763). */
	mmb_term_reset_all();
	mmb_files_reset_all();
	mmb_paint_reset_all();
	mmb_wordpad_reset_all();
	mmb_editor_reset_all();
	mmb_tui_reset_all();
	mmb_mouse_reset_all();

	for (i = 1; i < MMB_MAX_CONSOLES; i++)
	{
		if (!g_mmb[i])
			continue;
		console_free_context(g_mmb[i]);
		if (plat && plat->free)
			plat->free(g_mmb[i]);
		g_mmb[i] = 0;
	}
	if (g_mmb[0])
	{
		console_free_context(g_mmb[0]);
		memset(g_mmb[0], 0, sizeof(mmb));
		g_mmb[0]->plat = plat;
	}
	memset(s_initialized, 0, sizeof(s_initialized));
	memset(s_shown, 0, sizeof(s_shown));
	s_pending = -1;
	g_console = 0;
	s_visible = 0;
	g_cur = g_mmb[0];
	g_cur->gfx.background = 0;
	/* A fresh session starts at the ramdisk root, like boot. */
	mmb_vfs_cwd_reset();
	s_initialized[0] = 1;
	s_shown[0] = 1; /* the warm reset paints the banner and prompt itself */
	/* Background yield callbacks hold pointers into the contexts just freed
	 * (and into app state that is about to be cleared), so drop them all
	 * (#858). Apps re-register when they are next started. */
	mmb_yield_clear();
	mmb_front_reset();
}

/* A full-screen app owns the keyboard until it closes itself. The warm reset
 * reuses the interpreter in place, so without this the app stays active and the
 * REPL never gets the keyboard back (#606). Ask each app to leave through its
 * own key handler rather than reaching into its private state; PAINT buffers
 * Esc to tell an arrow key from the quit chord (#726), so it exposes a
 * force-leave lifecycle call instead.
 *
 * Apps use their own `g_console`/`g_cur` to find their state, so the reset must
 * run this for every console, not just the active one (#763): an app left on a
 * background console otherwise stays active with stale state. */
static void close_apps_on_console(int idx)
{
	int guard;
	int save_console = g_console;
	mmb *save_cur = g_cur;

	g_console = idx;
	g_cur = g_mmb[idx];

	for (guard = 0; guard < 16; guard++)
	{
		if (mmb_in_ihelp())
			mmb_ihelp_key(27);          /* Esc */
		else if (mmb_in_package())
			mmb_package_key(27);
		else if (mmb_apptui_active())
			mmb_apptui_key(27);
		else if (mmb_settings_active())
			mmb_settings_key(27);
		/* These own the screen and leave on Alt+X. A modal does not eat the
		 * chord because the Alt prefix is decoded before the dialog. */
		else if (mmb_in_editor() || mmb_in_term() || mmb_in_wordpad() ||
			 mmb_in_connect())
		{
			if (mmb_in_editor())
			{
				mmb_editor_key(1);
				mmb_editor_key('x');
			}
			else if (mmb_in_term())
			{
				mmb_term_key(1);
				mmb_term_key('x');
			}
			else if (mmb_in_wordpad())
			{
				mmb_wordpad_key(1);
				mmb_wordpad_key('x');
			}
			else
			{
				mmb_connect_key(1);
				mmb_connect_key('x');
			}
		}
		else if (mmb_in_files())
			mmb_files_key(27);
		else if (mmb_in_paint())
			pt_paint_leave();
		else if (mmb_in_afk())
			mmb_afk_key(3);             /* Ctrl+C leaves AFK */
		else if (mmb_in_juke())
			mmb_juke_close();
		else if (mmb_in_hub())
			mmb_hub_close();
		else
			break;
	}

	g_console = save_console;
	g_cur = save_cur;
}

static void warm_reset_close_apps(void)
{
	int idx;

	for (idx = 0; idx < MMB_MAX_CONSOLES; idx++)
		if (g_mmb[idx])
			close_apps_on_console(idx);
}

/* Ctrl+Alt+Del: re-initialise the interpreter in place. A hardware reset
 * restarts the whole SoC but can leave the USB controller unusable on a Pi,
 * so the prompt never returns (#577). A warm reset keeps the display and
 * keyboard attached and always lands at a ready prompt. */
void mmb_warm_reset(void)
{
	G.running = 0;
	mmb_play_stop();
	/* The socket may be owned by a background console, so close it on every
	 * console before mmb_console_reset() frees the contexts (#785). */
	mmb_close_tcp_files_all();
	mmb_settings_save();

	/* Hand the keyboard back before the interpreter state is replaced. */
	warm_reset_close_apps();

	mmb_console_reset();
	mmb_gfx_init();
	mmb_settings_load();
	mmb_gfx_apply_default_mode();
	mmb_audio_apply_options();
	mmb_console_apply_colour();

	mmb_print_startup();
	mmb_boot_start();
}

/* Bring up a fresh interpreter context for a console that has not run yet.
 * Options mirror the console we switched from so PROMPT/MODE/etc. match. */
static void console_bring_up(int idx, const mmb *from)
{
	mmb *save = g_cur;
	int existing = g_mmb[idx] != 0;

	if (!g_mmb[idx] && from->plat && from->plat->alloc)
		g_mmb[idx] = (mmb *)from->plat->alloc(sizeof(mmb));
	if (!g_mmb[idx])
		return;
	g_cur = g_mmb[idx];
	/* The context is about to be wiped; return the per-console arena chunks
	 * and the STRUCT return staging buffer first so re-bringing up an
	 * existing slot does not leak them (#1351, #1496). */
	if (existing)
	{
		mmb_arena_free();
		mmb_func_ret_blob_free();
	}
	memset(g_cur, 0, sizeof(mmb));
	g_cur->plat = from->plat;
	mmb_option_reset();
	g_cur->opt = from->opt;
	mmb_gfx_init();
	mmb_gfx_apply_default_mode();
	g_cur->timer_base = 0;
	g_cur->rnd_seed = mmb_rng_seed();
	/* A fresh console starts at the ramdisk root (mmb_vfs_init owns the
	 * shared VFS node table and must not run again per console). */
	mmb_vfs_cwd_reset();
	mmb_console_apply_colour();
	s_initialized[idx] = 1;

	g_cur = save;
}

static int console_do_switch(int idx)
{
	const mmb_platform *plat;
	const mmb *from;

	plat = G.plat;
	from = g_cur;

	/* Snapshot the current screen before bringing the target up: a fresh
	 * console's gfx init retunes the HDMI framebuffer and would otherwise
	 * wipe the screen we are leaving. Keep the mixer fed across the
	 * snapshot and the mode change. */
	mmb_play_mix();
	if (plat && plat->console_save)
		plat->console_save(g_console, mmb_front_in_app());
	mmb_play_mix();

	if (!s_initialized[idx])
		console_bring_up(idx, from);
	if (!g_mmb[idx])
		return 0;

	/* The pointer is a global device and PAINT's poll does not run on a
	 * background screen, so a stroke still held here would be committed from
	 * its stale press point when focus returns. Drop it as this screen stops
	 * being active (#811). */
	mmb_paint_console_deactivated(g_console);

	/* From here on the console we are leaving is off-screen: it keeps its
	 * own page buffers and dirty AABB, but the graphics layer must not let it
	 * write the shared display (#1432). */
	if (g_mmb[g_console])
		g_mmb[g_console]->gfx.background = 1;
	g_console = idx;
	g_cur = g_mmb[idx];
	g_cur->gfx.background = 0;
	s_visible = idx;
	mmb_front_select(idx);
	/* The editor on this screen now owns the keyboard: drop any Ctrl+Alt
	 * hold clock left over from the screen we are leaving (#810). */
	mmb_editor_console_activated(idx);
	/* The pointer is a global device too: seed PAINT's button-edge tracker
	 * from the live state so a button already held on arrival cannot begin a
	 * stroke with no press observed here (#814). */
	mmb_paint_console_activated(idx);

	/* Retune the display to this console's MODE before repainting it: the
	 * hardware is still sized for the console we are leaving (#580). */
	mmb_play_mix();
	mmb_gfx_reapply_mode();
	mmb_play_mix();

	/* The saved screen does not carry the terminal pen: re-apply this
	 * console's COLOUR so the next characters use its foreground/background
	 * (#580). Do it before the restore so a terminal repaint cannot cover a
	 * TUI console's restored framebuffer. */
	mmb_console_apply_colour();

	if (plat && plat->console_restore)
		plat->console_restore(idx, mmb_front_in_app());
	else
		mmb_console_write("\x1b[H\x1b[2J");

	if (!s_shown[idx])
	{
		s_shown[idx] = 1;
		mmb_print_startup();
		mmb_front_prompt();
	}

	/* A console whose program was suspended resumes where it left off. */
	if (G.run_suspended)
		mmb_resume_program();
	mmb_activity_touch();
	return 1;
}

/* Ask to switch consoles. While a program is running the switch is deferred
 * to the next line boundary (the run loop suspends and the host loop calls
 * mmb_console_poll); otherwise it happens now. */
int mmb_console_switch(int idx)
{
	if (idx < 0 || idx >= MMB_MAX_CONSOLES)
		return 0;
	if (idx == g_console)
	{
		s_pending = -1;
		return 0;
	}
	mmb_activity_touch();
	if (mmb_is_running())
	{
		s_pending = idx;
		return 0;
	}
	return console_do_switch(idx);
}

/* Host loop hook: perform a switch deferred by a running program. */
int mmb_console_poll(void)
{
	int idx = s_pending;

	if (idx < 0 || mmb_is_running())
		return 0;
	s_pending = -1;
	return console_do_switch(idx);
}
