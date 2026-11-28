#include "mmb_priv.h"
#include "tui.h"

/*
 * Turbo-style full-screen editor. Layout tracks the current HDMI mode
 * (8x16 cells). Borders use box-drawing glyphs via the offscreen TUI.
 */

#define ED (G.ed.tab[G.ed.cur])

static int ed_cols(void) { return tui_cols(); }
static int ed_rows(void) { return tui_rows(); }
#define COLS        ed_cols()
#define ROWS        ed_rows()
#define TEXT_ROWS   (ed_rows() - 5)
#define TEXT_COLS   (ed_cols() - 2)
#define ROW_MENU    0
#define ROW_TABS    1
#define ROW_BTOP    2
#define ROW_TEXT    3
#define ROW_BBOT    (ed_rows() - 2)
#define ROW_STAT    (ed_rows() - 1)
#define ED_TAB      4

#define MENU_FILE   0
#define MENU_EDIT   1
#define MENU_RUN    2
#define MENU_THEME  3
#define MENU_HELP   4
#define MENU_COUNT  5

#define ED_THEME_N     11
#define ED_THEME_SLATE 5
#define ED_THEME_TURBO 8

static const unsigned pal_paper[16] = {
	0x0A0A0Au, 0x9E3E30u, 0x2E6A38u, 0xC49A4Au,
	0x3D6A9Eu, 0xA05A8Au, 0x4A8A9Eu, 0xF3EBDDu,
	0x5E5A52u, 0xE07060u, 0x7AB86Au, 0xE0B85Au,
	0x5A8AC8u, 0xC070B0u, 0x6AB8D0u, 0xFFF8F0u
};
static const unsigned pal_cloud[16] = {
	0x000000u, 0x9E3C3Cu, 0x2E6E48u, 0xC09040u,
	0x2B6CB0u, 0x9050A0u, 0x32829Cu, 0xD0E8F0u,
	0x3A5A68u, 0xE06060u, 0x50C080u, 0xE0C060u,
	0x4080D0u, 0xC060C0u, 0xC5E8F4u, 0xF5FBFFu
};
static const unsigned pal_snow[16] = {
	0x000000u, 0x9E3C3Cu, 0x2E6E48u, 0xC4A05Au,
	0x4A6AA0u, 0xA05A9Au, 0x32829Cu, 0xE8EEF4u,
	0x5E5E66u, 0xE07070u, 0x70C080u, 0xE8C060u,
	0x6080D0u, 0xC070C0u, 0x90D0E8u, 0xF7FAFCu
};
static const unsigned pal_night[16] = {
	0x0A0A0Cu, 0x8E3A3Au, 0x5A9A6Au, 0xC4A05Au,
	0x3E5EA0u, 0xA05A9Au, 0x6AB4C8u, 0xC8C8D0u,
	0x2A2C32u, 0xE07070u, 0x70C080u, 0xE8C060u,
	0x6080D0u, 0xC070C0u, 0x80D0E0u, 0xECECF0u
};
static const unsigned pal_nord[16] = {
	0x2E3440u, 0x9E4A52u, 0xA3BE8Cu, 0xEBCB8Bu,
	0x415E86u, 0xB48EADu, 0x88C0D0u, 0xD8DEE9u,
	0x3B4252u, 0xD08770u, 0xA3BE8Cu, 0xEBCB8Bu,
	0x81A1C1u, 0xB48EADu, 0x8FBCBBu, 0xECEFF4u
};
static const unsigned pal_slate[16] = {
	0x0C0E12u, 0x9E4A4Au, 0x6A9B72u, 0xC4A06Au,
	0x5A7AB0u, 0xB07AA0u, 0x7EB6C9u, 0xE6E8EEu,
	0x2A2C32u, 0xE07878u, 0x8FBF8Fu, 0xE8C85Au,
	0x24344Eu, 0xD090C0u, 0x8FCBD8u, 0xF4F5F8u
};
static const unsigned pal_forest[16] = {
	0x0A140Cu, 0x9E4A4Au, 0x2A5A30u, 0xC4A05Au,
	0x16281Eu, 0x8A5A8Au, 0x4A9A8Au, 0xC8D8C8u,
	0x24362Au, 0xE07070u, 0x6ED06Au, 0xE0C060u,
	0x5A90C0u, 0xC070C0u, 0x70D0B0u, 0xE8F0E8u
};
static const unsigned pal_violet[16] = {
	0x120A18u, 0x9E4A4Au, 0x5A9A6Au, 0xC4A05Au,
	0x5A4AB0u, 0x6A3A88u, 0x6A90B0u, 0xD0C8D8u,
	0x2C2038u, 0xE07070u, 0x70C080u, 0xE8C060u,
	0x8070D0u, 0xC080E0u, 0x90C0E0u, 0xF0E8F8u
};
static const unsigned pal_phosphor[16] = {
	0x000000u, 0xAA0000u, 0x2A8A2Au, 0x8A8A20u,
	0x0000AAu, 0xAA00AAu, 0x2A8A8Au, 0x88AA88u,
	0x143414u, 0xFF5555u, 0x55FF66u, 0xD4FF4Au,
	0x5555FFu, 0xFF55FFu, 0x55FFCCu, 0xC8FFC8u
};
/* Greyscale: every entry is a neutral grey, spread so the same role map the
 * colour themes use still clears WCAG AA. */
static const unsigned pal_mono[16] = {
	0x0E0E0Eu, 0x484848u, 0x6E6E6Eu, 0xB0B0B0u,
	0x242424u, 0x8A8A8Au, 0xC4C4C4u, 0xDADADAu,
	0x1C1C1Cu, 0x9A9A9Au, 0x7A7A7Au, 0xCACACAu,
	0x323232u, 0x9E9E9Eu, 0xCCCCCCu, 0xECECECu
};

static const mmb_ed_theme k_themes[ED_THEME_N] = {
	/* 3 modern light */
	{ "Paper",
	  TUI_BLACK, TUI_WHITE, TUI_RED,
	  TUI_BRWHITE, TUI_BLUE,
	  TUI_BLACK, TUI_WHITE,
	  TUI_BRWHITE, TUI_BLUE,
	  TUI_RED, TUI_BLUE, TUI_BRBLACK,
	  TUI_BLACK, TUI_WHITE,
	  TUI_BLACK, TUI_BRWHITE, TUI_BRWHITE, TUI_BLUE,
	  TUI_BLACK, TUI_WHITE,
	  TUI_BRBLACK, TUI_BRBLACK, TUI_CYAN, TUI_BRWHITE, TUI_RED, TUI_BLACK, TUI_CYAN, pal_paper },
	{ "Cloud",
	  TUI_BLACK, TUI_BRCYAN, TUI_RED,
	  TUI_BRWHITE, TUI_BLUE,
	  TUI_BLACK, TUI_BRCYAN,
	  TUI_BRWHITE, TUI_BLUE,
	  TUI_GREEN, TUI_RED, TUI_BRBLACK,
	  TUI_BLUE, TUI_BRCYAN,
	  TUI_BLACK, TUI_CYAN, TUI_BRWHITE, TUI_BLUE,
	  TUI_BLACK, TUI_WHITE,
	  TUI_BLACK, TUI_BLACK, TUI_CYAN, TUI_BRWHITE, TUI_RED, TUI_BLACK, TUI_CYAN, pal_cloud },
	{ "Snow",
	  TUI_BLACK, TUI_BRWHITE, TUI_RED,
	  TUI_BLACK, TUI_CYAN,
	  TUI_BLACK, TUI_BRWHITE,
	  TUI_BLACK, TUI_YELLOW,
	  TUI_MAGENTA, TUI_BLUE, TUI_BRBLACK,
	  TUI_BLACK, TUI_BRWHITE,
	  TUI_BLACK, TUI_WHITE, TUI_BLACK, TUI_CYAN,
	  TUI_BLACK, TUI_WHITE,
	  TUI_BRBLACK, TUI_BRBLACK, TUI_CYAN, TUI_BRWHITE, TUI_RED, TUI_BLACK, TUI_CYAN, pal_snow },
	/* 5 modern dark */
	{ "Night",
	  TUI_BRWHITE, TUI_BRBLACK, TUI_BRCYAN,
	  TUI_BLACK, TUI_CYAN,
	  TUI_BRWHITE, TUI_BLACK,
	  TUI_BLACK, TUI_WHITE,
	  TUI_BRGREEN, TUI_BRCYAN, TUI_BRBLUE,
	  TUI_WHITE, TUI_BLACK,
	  TUI_WHITE, TUI_BRBLACK, TUI_BLACK, TUI_CYAN,
	  TUI_BRWHITE, TUI_BLACK,
	  TUI_BRBLACK, TUI_BRBLACK, TUI_BLUE, TUI_BRWHITE, TUI_RED, TUI_BRWHITE, TUI_BLUE, pal_night },
	{ "Nord",
	  TUI_BRWHITE, TUI_BRBLACK, TUI_BRCYAN,
	  TUI_BLACK, TUI_CYAN,
	  TUI_BRWHITE, TUI_BLACK,
	  TUI_BLACK, TUI_CYAN,
	  TUI_BRCYAN, TUI_BRBLUE, TUI_CYAN,
	  TUI_CYAN, TUI_BLACK,
	  TUI_BRWHITE, TUI_BLUE, TUI_BLACK, TUI_CYAN,
	  TUI_BRWHITE, TUI_BLACK,
	  TUI_BRBLACK, TUI_BRBLACK, TUI_BLUE, TUI_BRWHITE, TUI_RED, TUI_BRWHITE, TUI_BLUE, pal_nord },
	{ "Slate",
	  TUI_WHITE, TUI_BRBLACK, TUI_BRYELLOW,
	  TUI_BLACK, TUI_CYAN,
	  TUI_WHITE, TUI_BRBLACK,
	  TUI_BLACK, TUI_WHITE,
	  TUI_BRMAGENTA, TUI_BRYELLOW, TUI_CYAN,
	  TUI_WHITE, TUI_BRBLACK,
	  TUI_WHITE, TUI_BLACK, TUI_BLACK, TUI_WHITE,
	  TUI_WHITE, TUI_BLACK,
	  TUI_BRBLACK, TUI_BRBLACK, TUI_BRBLUE, TUI_BRWHITE, TUI_RED, TUI_WHITE, TUI_BRBLUE, pal_slate },
	{ "Forest",
	  TUI_BRGREEN, TUI_BLACK, TUI_BRYELLOW,
	  TUI_BLACK, TUI_BRGREEN,
	  TUI_BRGREEN, TUI_BLACK,
	  TUI_BLACK, TUI_BRGREEN,
	  TUI_BRYELLOW, TUI_BRCYAN, TUI_CYAN,
	  TUI_CYAN, TUI_BLACK,
	  TUI_BRGREEN, TUI_BLACK, TUI_BLACK, TUI_BRGREEN,
	  TUI_BRGREEN, TUI_BLACK,
	  TUI_BRBLACK, TUI_BRBLACK, TUI_BLUE, TUI_BRWHITE, TUI_RED, TUI_BRGREEN, TUI_BLUE, pal_forest },
	{ "Violet",
	  TUI_BRWHITE, TUI_BLACK, TUI_BRMAGENTA,
	  TUI_BLACK, TUI_BRMAGENTA,
	  TUI_BRWHITE, TUI_BLACK,
	  TUI_BLACK, TUI_BRMAGENTA,
	  TUI_BRMAGENTA, TUI_BRCYAN, TUI_BRBLUE,
	  TUI_BRBLUE, TUI_BLACK,
	  TUI_BRWHITE, TUI_BLACK, TUI_BLACK, TUI_BRMAGENTA,
	  TUI_BRWHITE, TUI_BLACK,
	  TUI_BRBLACK, TUI_BRBLACK, TUI_MAGENTA, TUI_BRWHITE, TUI_RED, TUI_BRWHITE, TUI_MAGENTA, pal_violet },
	/* 2 retro — VGA palette (Turbo was the old default) */
	{ "Turbo",
	  TUI_BLACK, TUI_WHITE, TUI_BLUE,
	  TUI_BLACK, TUI_GREEN,
	  TUI_BRWHITE, TUI_BLUE,
	  TUI_BLACK, TUI_WHITE,
	  TUI_BRYELLOW, TUI_BRCYAN, TUI_WHITE,
	  TUI_WHITE, TUI_BLUE,
	  TUI_WHITE, TUI_BLUE, TUI_BLACK, TUI_WHITE,
	  TUI_BLACK, TUI_WHITE,
	  TUI_BLACK, TUI_BLACK, TUI_CYAN, TUI_BRWHITE, TUI_RED, TUI_BLACK, TUI_CYAN, 0 },
	{ "Phosphor",
	  TUI_GREEN, TUI_BLACK, TUI_BRYELLOW,
	  TUI_BLACK, TUI_GREEN,
	  TUI_GREEN, TUI_BLACK,
	  TUI_BLACK, TUI_BRGREEN,
	  TUI_BRGREEN, TUI_BRYELLOW, TUI_GREEN,
	  TUI_GREEN, TUI_BLACK,
	  TUI_GREEN, TUI_BLACK, TUI_BLACK, TUI_GREEN,
	  TUI_BRGREEN, TUI_BLACK,
	  TUI_BRBLACK, TUI_BRBLACK, TUI_BRBLACK, TUI_BRWHITE, TUI_RED, TUI_BRGREEN, TUI_BRBLACK, pal_phosphor },
	/* 1 greyscale */
	{ "Monochrome",
	  TUI_WHITE, TUI_BRBLACK, TUI_BRWHITE,
	  TUI_BLACK, TUI_CYAN,
	  TUI_WHITE, TUI_BRBLACK,
	  TUI_BLACK, TUI_WHITE,
	  TUI_BRMAGENTA, TUI_BRYELLOW, TUI_CYAN,
	  TUI_WHITE, TUI_BRBLACK,
	  TUI_WHITE, TUI_BLACK, TUI_BLACK, TUI_WHITE,
	  TUI_WHITE, TUI_BLACK,
	  TUI_BRBLACK, TUI_BRBLACK, TUI_BRBLUE, TUI_BRWHITE, TUI_RED, TUI_WHITE, TUI_BRBLUE, pal_mono },
};

static int theme_index_at(int i)
{
	if (i < 0 || i >= ED_THEME_N)
		i = ED_THEME_SLATE;
	return i;
}

/* The editor's own theme: OPTION EDIT THEME, or the system theme while the
 * editor is following it (the default). */
static const mmb_ed_theme *th(void)
{
	int i = G.opt.edit_theme;
	if (i < 0)
		i = G.opt.theme;
	return &k_themes[theme_index_at(i)];
}

/* The system-wide theme shared by FILES, TERM, WORDPAD, HELP, SETTINGS and
 * the rest of the themed chrome. */
const mmb_ed_theme *mmb_editor_theme(void)
{
	return &k_themes[theme_index_at(G.opt.theme)];
}

const unsigned *mmb_editor_palette(void)
{
	return mmb_editor_theme()->pal;
}

static const unsigned ed_vga_pal[16] = {
	0x000000u, 0xAA0000u, 0x00AA00u, 0xAA5500u,
	0x0000AAu, 0xAA00AAu, 0x00AAAAu, 0xAAAAAAu,
	0x555555u, 0xFF5555u, 0x55FF55u, 0xFFFF55u,
	0x5555FFu, 0xFF55FFu, 0x55FFFFu, 0xFFFFFFu
};

typedef struct {
	const char *name;
	int off;
} ed_theme_role;

static const ed_theme_role k_theme_roles[] = {
	{ "MENU_FG", offsetof(mmb_ed_theme, menu_fg) },
	{ "MENU_BG", offsetof(mmb_ed_theme, menu_bg) },
	{ "MENU_HOT", offsetof(mmb_ed_theme, hot) },
	{ "SELECT_FG", offsetof(mmb_ed_theme, sel_fg) },
	{ "SELECT_BG", offsetof(mmb_ed_theme, sel_bg) },
	{ "TEXT_FG", offsetof(mmb_ed_theme, edit_fg) },
	{ "TEXT_BG", offsetof(mmb_ed_theme, edit_bg) },
	{ "MARK_FG", offsetof(mmb_ed_theme, mark_fg) },
	{ "MARK_BG", offsetof(mmb_ed_theme, mark_bg) },
	{ "STRING_FG", offsetof(mmb_ed_theme, str_fg) },
	{ "NUMBER_FG", offsetof(mmb_ed_theme, num_fg) },
	{ "COMMENT_FG", offsetof(mmb_ed_theme, cmt_fg) },
	{ "BORDER_FG", offsetof(mmb_ed_theme, brd_fg) },
	{ "BORDER_BG", offsetof(mmb_ed_theme, brd_bg) },
	{ "TAB_FG", offsetof(mmb_ed_theme, tab_fg) },
	{ "TAB_BG", offsetof(mmb_ed_theme, tab_bg) },
	{ "TAB_ACTIVE_FG", offsetof(mmb_ed_theme, tabcur_fg) },
	{ "TAB_ACTIVE_BG", offsetof(mmb_ed_theme, tabcur_bg) },
	{ "DIALOG_FG", offsetof(mmb_ed_theme, dlg_fg) },
	{ "DIALOG_BG", offsetof(mmb_ed_theme, dlg_bg) },
	{ "SHADOW_FG", offsetof(mmb_ed_theme, sh_fg) },
	{ "SHADOW_BG", offsetof(mmb_ed_theme, sh_bg) },
	{ "LIST_BG", offsetof(mmb_ed_theme, list_bg) },
	{ "ERROR_FG", offsetof(mmb_ed_theme, err_fg) },
	{ "ERROR_BG", offsetof(mmb_ed_theme, err_bg) },
	{ "FIELD_FG", offsetof(mmb_ed_theme, field_fg) },
	{ "FIELD_BG", offsetof(mmb_ed_theme, field_bg) },
};

int mmb_editor_theme_field(const char *name, unsigned char *idx)
{
	char up[32];
	int i, n;
	const mmb_ed_theme *t = mmb_editor_theme();

	if (!name || !idx || !name[0])
		return 0;
	n = (int)strlen(name);
	if (n >= (int)sizeof(up))
		n = (int)sizeof(up) - 1;
	memcpy(up, name, (unsigned)n);
	up[n] = 0;
	mmb_upper(up);
	for (i = 0; i < (int)(sizeof(k_theme_roles) / sizeof(k_theme_roles[0])); i++)
	{
		if (mmb_keyword_eq(up, k_theme_roles[i].name))
		{
			*idx = *((const unsigned char *)t + k_theme_roles[i].off);
			return 1;
		}
	}
	return 0;
}

int mmb_editor_theme_rgb(const char *name, unsigned *rgb)
{
	unsigned char idx;
	const unsigned *pal;

	if (!rgb || !mmb_editor_theme_field(name, &idx))
		return 0;
	pal = mmb_editor_palette();
	if (!pal)
		pal = ed_vga_pal;
	*rgb = pal[idx & 15] & 0xFFFFFFu;
	return 1;
}

void mmb_editor_apply_tui_palette(void)
{
	tui_set_palette(mmb_editor_palette());
}

#define C_MENU_FG   ((int)th()->menu_fg)
#define C_MENU_BG   ((int)th()->menu_bg)
#define C_HOT       ((int)th()->hot)
#define C_SEL_FG    ((int)th()->sel_fg)
#define C_SEL_BG    ((int)th()->sel_bg)
#define C_EDIT_FG   ((int)th()->edit_fg)
#define C_EDIT_BG   ((int)th()->edit_bg)
#define C_MARK_FG   ((int)th()->mark_fg)
#define C_MARK_BG   ((int)th()->mark_bg)
#define C_STR_FG    ((int)th()->str_fg)
#define C_NUM_FG    ((int)th()->num_fg)
#define C_CMT_FG    ((int)th()->cmt_fg)
#define C_BRD_FG    ((int)th()->brd_fg)
#define C_BRD_BG    ((int)th()->brd_bg)
#define C_TAB_FG    ((int)th()->tab_fg)
#define C_TAB_BG    ((int)th()->tab_bg)
#define C_TABCUR_FG ((int)th()->tabcur_fg)
#define C_TABCUR_BG ((int)th()->tabcur_bg)
#define C_DLG_FG    ((int)th()->dlg_fg)
#define C_DLG_BG    ((int)th()->dlg_bg)
#define C_SH_FG     ((int)th()->sh_fg)
#define C_SH_BG     ((int)th()->sh_bg)
#define C_LIST_BG   ((int)th()->list_bg)
#define C_ERR_FG    ((int)th()->err_fg)
#define C_ERR_BG    ((int)th()->err_bg)

int mmb_editor_theme_count(void)
{
	return ED_THEME_N;
}

const char *mmb_editor_theme_name(int i)
{
	if (i < 0 || i >= ED_THEME_N)
		return k_themes[ED_THEME_SLATE].name;
	return k_themes[i].name;
}

int mmb_editor_theme_lookup(const char *s)
{
	char want[32], have[32];
	int i, n;

	if (!s || !s[0])
		return -1;
	n = (int)strlen(s);
	if (n >= (int)sizeof(want))
		n = (int)sizeof(want) - 1;
	memcpy(want, s, (unsigned)n);
	want[n] = 0;
	mmb_upper(want);
	for (i = 0; i < ED_THEME_N; i++)
	{
		strncpy(have, k_themes[i].name, sizeof(have) - 1);
		have[sizeof(have) - 1] = 0;
		mmb_upper(have);
		if (mmb_keyword_eq(want, have))
			return i;
	}
	return -1;
}

#define ESC_NONE    0
#define ESC_GOT     1
#define ESC_CSI     2
#define ESC_SS3     3
#define ESC_IDLE_MS 60

#define DLG_NONE    0
#define DLG_OPEN    1
#define DLG_SAVEAS  2
#define DLG_HELP    3
#define DLG_PICK    4
#define DLG_CONFIRM 5
#define DLG_CHARS   6

#define PEND_NONE   0
#define PEND_CLOSE  1
#define PEND_QUIT    2

#define ED_PICK_MAX   80
#define ED_PICK_DEPTH 8

#define FD_MAX        64
#define FD_NAME       40
#define FD_FOCUS_NAME 0
#define FD_FOCUS_FILE 1
#define FD_FOCUS_DIR  2

#define FIND_QMAX 96

#define ERRBAR_MAX 160

/* The file-picker root and its transient list/selection state are per-console
 * session state (#670, #680): opening the picker on one console must not reuse
 * or rebuild the root/list another console's picker is using. */
static char pick_root_s[MMB_MAX_CONSOLES][128];
#define pick_root (pick_root_s[g_console])
static char pick_path_s[MMB_MAX_CONSOLES][ED_PICK_MAX][128];
static int pick_pos_s[MMB_MAX_CONSOLES][ED_PICK_MAX];
static int pick_n_s[MMB_MAX_CONSOLES];
static int pick_sel_s[MMB_MAX_CONSOLES];
static int pick_row0_s[MMB_MAX_CONSOLES];
static int pick_view_s[MMB_MAX_CONSOLES][ED_PICK_MAX];
static int pick_vn_s[MMB_MAX_CONSOLES];
static int pick_kind_s[MMB_MAX_CONSOLES]; /* 0 files 1 outline */
static int pick_trunc_s[MMB_MAX_CONSOLES];
#define pick_path (pick_path_s[g_console])
#define pick_pos (pick_pos_s[g_console])
#define pick_n (pick_n_s[g_console])
#define pick_sel (pick_sel_s[g_console])
#define pick_row0 (pick_row0_s[g_console])
#define pick_view (pick_view_s[g_console])
#define pick_vn (pick_vn_s[g_console])
#define pick_kind (pick_kind_s[g_console])
#define pick_trunc (pick_trunc_s[g_console])

#define CHARS_CODE0  128
#define CHARS_N      128
#define CHARS_COLS   16
#define CHARS_ROWS   (CHARS_N / CHARS_COLS)
#define CHARS_HOLD_MS 750

/* Editor session statics are per console (#769): an open find bar, kill
 * buffer, dialog, or Esc/CSI parser on one console must not appear or leak
 * into another. Each console keys into its own row of s_ed. */
typedef struct ed_sess {
	char killbuf[8192];
	int killlen;
	int find_active;
	int find_replace;   /* replace bar shows the Replace field */
	int find_field;     /* 0 find field, 1 replace field */
	char find_q[FIND_QMAX];
	int find_qlen;
	char find_repl[FIND_QMAX];
	int find_repllen;
	char repl_last[FIND_QMAX];
	int find_notfound;
	char find_msg[48];
	int find_have_match;
	int find_lo, find_hi;
	int find_confirm;
	int find_confirm_n;
	int find_cx, find_row0, find_col0, find_sel, find_anchor;
	char *find_scratch; /* growable (#1303) */
	int find_scratch_cap;
	int errbar_active;
	char errbar_msg[ERRBAR_MAX];
	int alt_pend;
	int confirm_pending;
	int confirm_btn;
	/* Crash-resume: when set the confirm dialog offers to restore a recovery
	 * sidecar instead of prompting to save an untitled buffer. */
	int confirm_recover;
	int recover_tab;
	char recover_sidecar[160];
	unsigned ed_rec_at;
	unsigned ed_rec_sig;
	int ed_rec_tab;
	int esc_state;
	unsigned esc_at;
	int csi_n;
	int csi_arg;
	int csi_semi;
	int chars_sel;
	int chars_armed;
	int chars_opened;
	unsigned chars_held_at;
	char fd_dir[128];
	/* Not "ed_fd_mask": glibc declares that as a typedef via <sys/select.h>. */
	char ed_fd_mask[32];
	char fd_files[FD_MAX][FD_NAME];
	char fd_dirs[FD_MAX][FD_NAME];
	int fd_nfile, fd_ndir;
	int fd_fsel, fd_dsel;
	int fd_ftop, fd_dtop;
	int fd_focus;
	int fd_truncated; /* current folder listing was cut (#693) */
	int menu_x[MENU_COUNT];
	char edit_jump_label[32];
	int h_txn_active;
	int h_txn_id;
} ed_sess;

static ed_sess s_ed[MMB_MAX_CONSOLES];

/* Reset one console's char-picker hold clock. Defined before the per-console
 * field macros below so the field names are not expanded (#810). */
static void ed_char_hold_reset(int idx)
{
	if (idx < 0 || idx >= MMB_MAX_CONSOLES)
		return;
	s_ed[idx].chars_armed = 0;
	s_ed[idx].chars_opened = 0;
	s_ed[idx].chars_held_at = 0;
}

#define killbuf (s_ed[g_console].killbuf)
#define killlen (s_ed[g_console].killlen)
#define find_active (s_ed[g_console].find_active)
#define find_replace (s_ed[g_console].find_replace)
#define find_field (s_ed[g_console].find_field)
#define find_q (s_ed[g_console].find_q)
#define find_qlen (s_ed[g_console].find_qlen)
#define find_repl (s_ed[g_console].find_repl)
#define find_repllen (s_ed[g_console].find_repllen)
#define repl_last (s_ed[g_console].repl_last)
#define find_notfound (s_ed[g_console].find_notfound)
#define find_msg (s_ed[g_console].find_msg)
#define find_have_match (s_ed[g_console].find_have_match)
#define find_lo (s_ed[g_console].find_lo)
#define find_hi (s_ed[g_console].find_hi)
#define find_confirm (s_ed[g_console].find_confirm)
#define find_confirm_n (s_ed[g_console].find_confirm_n)
#define find_cx (s_ed[g_console].find_cx)
#define find_row0 (s_ed[g_console].find_row0)
#define find_col0 (s_ed[g_console].find_col0)
#define find_sel (s_ed[g_console].find_sel)
#define find_anchor (s_ed[g_console].find_anchor)
#define find_scratch (s_ed[g_console].find_scratch)
#define find_scratch_cap (s_ed[g_console].find_scratch_cap)
#define errbar_active (s_ed[g_console].errbar_active)
#define errbar_msg (s_ed[g_console].errbar_msg)
#define alt_pend (s_ed[g_console].alt_pend)
#define confirm_pending (s_ed[g_console].confirm_pending)
#define confirm_btn (s_ed[g_console].confirm_btn)
#define confirm_recover (s_ed[g_console].confirm_recover)
#define recover_tab (s_ed[g_console].recover_tab)
#define recover_sidecar (s_ed[g_console].recover_sidecar)
#define ed_rec_at (s_ed[g_console].ed_rec_at)
#define ed_rec_sig (s_ed[g_console].ed_rec_sig)
#define ed_rec_tab (s_ed[g_console].ed_rec_tab)
#define esc_state (s_ed[g_console].esc_state)
#define esc_at (s_ed[g_console].esc_at)
#define csi_n (s_ed[g_console].csi_n)
#define csi_arg (s_ed[g_console].csi_arg)
#define csi_semi (s_ed[g_console].csi_semi)
#define chars_sel (s_ed[g_console].chars_sel)
#define chars_armed (s_ed[g_console].chars_armed)
#define chars_opened (s_ed[g_console].chars_opened)
#define chars_held_at (s_ed[g_console].chars_held_at)
#define fd_dir (s_ed[g_console].fd_dir)
#define ed_fd_mask (s_ed[g_console].ed_fd_mask)
#define fd_files (s_ed[g_console].fd_files)
#define fd_dirs (s_ed[g_console].fd_dirs)
#define fd_nfile (s_ed[g_console].fd_nfile)
#define fd_ndir (s_ed[g_console].fd_ndir)
#define fd_fsel (s_ed[g_console].fd_fsel)
#define fd_dsel (s_ed[g_console].fd_dsel)
#define fd_ftop (s_ed[g_console].fd_ftop)
#define fd_dtop (s_ed[g_console].fd_dtop)
#define fd_focus (s_ed[g_console].fd_focus)
#define fd_truncated (s_ed[g_console].fd_truncated)
#define menu_x (s_ed[g_console].menu_x)
#define edit_jump_label (s_ed[g_console].edit_jump_label)
#define h_txn_active (s_ed[g_console].h_txn_active)
#define h_txn_id (s_ed[g_console].h_txn_id)

static const char *k_chars_name[CHARS_N] = {
	"C cedilla", "u umlaut", "e acute", "a circumflex", "a umlaut", "a grave",
	"a ring", "c cedilla", "e circumflex", "e umlaut", "e grave", "i umlaut",
	"i circumflex", "i grave", "A umlaut", "A ring", "E acute", "ae", "AE",
	"o circumflex", "o umlaut", "o grave", "u circumflex", "u grave", "y umlaut",
	"O umlaut", "U umlaut", "cent", "pound", "yen", "peseta", "florin",
	"a acute", "i acute", "o acute", "u acute", "n tilde", "N tilde", "ordinal a",
	"ordinal o", "inverted ?", "reversed not", "not", "one half", "one quarter",
	"inverted !", "left guillemet", "right guillemet", "shade light",
	"shade medium", "shade dark", "box vertical", "box up-left", "box double up-left",
	"box double up-left fill", "box double down-left", "box double down-left fill",
	"box double vertical-left", "box double vertical", "box double down-left corner",
	"box double up-left corner", "box double up-right corner",
	"box double down-right corner", "box single down-right", "box single up-right",
	"box single up-horizontal", "box single down-horizontal",
	"box single vertical-right", "box single horizontal", "box single cross",
	"box double vertical-right", "box double vertical-left", "box double up-right",
	"box double down-right", "box double up-horizontal", "box double down-horizontal",
	"box double vertical-right", "box double horizontal", "box double cross",
	"box double up-right", "box double up-left", "box double down-horizontal",
	"box double up-horizontal", "box double up-right corner",
	"box double down-right corner", "box double down-horizontal",
	"box double down-horizontal", "box double vertical", "box double horizontal",
	"box single down-left", "box single down-right", "block full", "block lower half",
	"block left half", "block right half", "block upper half", "alpha", "sharp s",
	"Gamma", "pi", "Sigma", "sigma", "micro", "tau", "Phi", "Theta", "Omega",
	"delta", "infinity", "phi", "epsilon", "intersection", "identical",
	"plus-minus", "greater-equal", "less-equal", "top bracket", "bottom bracket",
	"divide", "approx", "degree", "bullet", "middle dot", "square root",
	"superscript n", "superscript 2", "black square", "no-break space"
};

static const char *menu_name[MENU_COUNT] = { "File", "Edit", "Run", "Theme", "Help" };
static const char menu_hot[MENU_COUNT] = { 'F', 'E', 'R', 'T', 'H' };

static const char *file_items[] = {
	"New", "Open...", "Quick open...", "Outline...", "Save", "Save As...",
	"Close tab", "Next tab", "Quit"
};
static const char file_hots[] = { 'n', 'o', 'p', 'l', 's', 'a', 'c', 't', 'q' };
static const char *edit_items[] = { "Copy", "Cut", "Cut line", "Paste", "Find...", "Replace...", "Undo", "Redo", "Jump to break" };
static const char edit_hots[] = { 'o', 't', 'c', 'p', 'f', 'r', 'u', 'e', 'j' };
static const char *run_items[] = { "Run" };
static const char run_hots[] = { 'r' };
static const char *help_items[] = { "Keys...", "Manual" };
static const char help_hots[] = { 'k', 'm' };
static const char theme_hots[] = { 'y', 'p', 'c', 's', 'i', 'o', 'l', 'f', 'v', 't', 'h', 'm' };

static void redraw(void);
static int save_tab(void);
static void editor_leave(void);
static void editor_leave_now(void);
static void editor_run(void);
static void editor_resume(void);
static void open_dialog(int which);
static void open_picker(void);
static void open_outline(void);
static void open_char_picker(void);
static void draw_char_picker(void);
static void char_picker_poll(void);
static int is_word_char(char c);
static void activate_menu(void);
static int add_or_switch(const char *path);
static void new_file(void);
static void next_tab(void);
static void close_tab(void);
static void close_tab_now(void);
static void close_ui(void);
static void finish_pending(void);
static void find_abort(void);
static void hist_reset(mmb_ed_tab *t);
static void hist_record(int kind, int pos, const char *data, int len, int coalesce);
static void hist_begin(void);
static void hist_end(void);
static void hist_break(void);

static char *put_uint(char *p, int n)
{
	char tmp[12];
	int i = 0;
	if (n <= 0)
	{
		*p++ = '0';
		return p;
	}
	while (n > 0 && i < 11)
	{
		tmp[i++] = (char)('0' + (n % 10));
		n /= 10;
	}
	while (i--)
		*p++ = tmp[i];
	return p;
}

static void ed_copy(char *dst, int dstsz, const char *src)
{
	if (!dst || dstsz <= 0)
		return;
	if (!src)
		src = "";
	strncpy(dst, src, (unsigned)dstsz - 1);
	dst[dstsz - 1] = 0;
}

static void ensure_bas(char *path, int sz)
{
	char inc[128];

	if (!path[0])
		return;
	if (strchr(path, '.'))
		return;
	ed_copy(inc, sizeof(inc), path);
	strncat(inc, ".INC", sizeof(inc) - strlen(inc) - 1);
	if (mmb_vfs_exists(inc))
		strncat(path, ".INC", (unsigned)sz - strlen(path) - 1);
	else
		strncat(path, ".BAS", (unsigned)sz - strlen(path) - 1);
}

static void fit_name(char *dst, int maxn, const char *name)
{
	int n, ext = 0;
	const char *dot;

	if (!dst || maxn < 2)
		return;
	if (!name)
		name = "";
	n = (int)strlen(name);
	if (n <= maxn)
	{
		memcpy(dst, name, (unsigned)n);
		dst[n] = 0;
		return;
	}
	dot = 0;
	{
		const char *p = name;
		while (*p)
		{
			if (*p == '.')
				dot = p;
			p++;
		}
	}
	if (dot)
		ext = (int)strlen(dot);
	if (ext > 0 && ext < maxn - 1)
	{
		int keep = maxn - ext;
		memcpy(dst, name, (unsigned)keep);
		memcpy(dst + keep, dot, (unsigned)ext);
		dst[maxn] = 0;
		return;
	}
	memcpy(dst, name, (unsigned)maxn);
	dst[maxn] = 0;
}

static const char *path_basename(const char *p)
{
	const char *s = p ? p : "";
	const char *q = s;
	while (*q)
	{
		if (*q == '/' || *q == ':')
			s = q + 1;
		q++;
	}
	return s;
}

static const char *tab_label(int i)
{
	const char *s = path_basename(G.ed.tab[i].path);
	return s[0] ? s : "UNTITLED";
}

static int ch_cols(char ch)
{
	if (ch == '\t')
		return ED_TAB;
	if ((unsigned char)ch < 32)
		return 0;
	return 1;
}

static mmb_ed_tab *cur_tab(void)
{
	if (G.ed.ntabs <= 0 || G.ed.cur < 0 || G.ed.cur >= G.ed.ntabs)
		return 0;
	return &G.ed.tab[G.ed.cur];
}

static int tab_is_main(const mmb_ed_tab *t)
{
	return t->used && t->path[0] &&
	       mmb_keyword_eq(path_basename(t->path), "MAIN.BAS");
}

static mmb_ed_tab *find_main_tab(void)
{
	int i;
	for (i = 0; i < G.ed.ntabs; i++)
		if (tab_is_main(&G.ed.tab[i]))
			return &G.ed.tab[i];
	return 0;
}

static void set_status(const char *s)
{
	G.ed.status[0] = 0;
	if (s)
		strncpy(G.ed.status, s, sizeof(G.ed.status) - 1);
}

static void canon_ed_path(const char *path, char *out, int outsz)
{
	char tmp[128];
	out[0] = 0;
	if (!path || !path[0] || outsz < 2)
		return;
	if (mmb_vfs_resolve(path, tmp, sizeof(tmp)) == 0)
		strncpy(out, tmp, (unsigned)outsz - 1);
	else
		strncpy(out, path, (unsigned)outsz - 1);
	out[outsz - 1] = 0;
	ensure_bas(out, outsz);
}

static int find_tab_path(const char *path)
{
	char want[128];
	int i;
	if (!path || !path[0])
		return -1;
	canon_ed_path(path, want, sizeof(want));
	for (i = 0; i < G.ed.ntabs; i++)
	{
		char have[128];
		if (!G.ed.tab[i].used)
			continue;
		canon_ed_path(G.ed.tab[i].path, have, sizeof(have));
		if (mmb_keyword_eq(have, want))
			return i;
	}
	return -1;
}

/* ---- growable document buffer (#1303) ------------------------------- */

/* Ensure the tab's heap buffer holds at least `need` bytes (including room
 * for the NUL). Returns 0 on allocation failure (buffer untouched). */
static int ed_buf_ensure(mmb_ed_tab *t, int need)
{
	int cap = t->cap > 0 ? t->cap : MMB_ED_BUF;
	char *nb;
	if (need <= t->cap)
		return 1;
	while (cap < need)
		cap *= 2;
	nb = (char *)G.plat->alloc((unsigned)cap);
	if (!nb)
		return 0;
	if (t->buf && t->len > 0)
		memcpy(nb, t->buf, (unsigned)t->len + 1);
	if (t->buf)
		G.plat->free(t->buf);
	t->buf = nb;
	t->cap = cap;
	return 1;
}

static void ed_buf_free(mmb_ed_tab *t)
{
	if (t->buf)
		G.plat->free(t->buf);
	t->buf = 0;
	t->cap = 0;
	t->len = 0;
}

/* Ensure the per-console find-replace scratch buffer holds `need` bytes. */
static int find_scratch_ensure(int need)
{
	int cap = find_scratch_cap > 0 ? find_scratch_cap : MMB_ED_BUF;
	char *nb;
	if (need <= find_scratch_cap)
		return 1;
	while (cap < need)
		cap *= 2;
	nb = (char *)G.plat->alloc((unsigned)cap);
	if (!nb)
		return 0;
	if (find_scratch)
		G.plat->free(find_scratch);
	find_scratch = nb;
	find_scratch_cap = cap;
	return 1;
}

static void load_into(int i, const char *path)
{
	unsigned got = 0;
	mmb_ed_tab *t = &G.ed.tab[i];
	memset(t, 0, sizeof(*t));
	hist_reset(t);
	t->used = 1;
	if (path && path[0])
	{
		int sz;
		canon_ed_path(path, t->path, sizeof(t->path));
		sz = mmb_vfs_size(t->path);
		if (sz >= 0 && ed_buf_ensure(t, sz + 2) &&
		    mmb_vfs_read(t->path, t->buf, (unsigned)sz + 1, &got) == 0)
			t->len = mmb_normalize_newlines(t->buf, (int)got);
		else if (sz >= 0 && !t->buf)
			set_status("Out of memory");
		if (t->buf)
			t->buf[t->len] = 0;
	}
	t->cx = 0;
}

static int add_or_switch(const char *path)
{
	char p[128];
	int i;
	find_abort();
	p[0] = 0;
	if (path && path[0])
	{
		canon_ed_path(path, p, sizeof(p));
		i = find_tab_path(p);
		if (i >= 0)
		{
			G.ed.cur = i;
			return i;
		}
	}
	if (G.ed.ntabs >= MMB_ED_TABS)
	{
		set_status("Too many tabs");
		return -1;
	}
	i = G.ed.ntabs++;
	load_into(i, p[0] ? p : path);
	G.ed.cur = i;
	return i;
}

static void new_file(void)
{
	if (add_or_switch("") < 0)
		set_status("Too many tabs");
	else
		set_status("New file");
}

static int ed_ch_eq(char a, char b)
{
	if (a >= 'a' && a <= 'z')
		a = (char)(a - 32);
	if (b >= 'a' && b <= 'z')
		b = (char)(b - 32);
	return a == b;
}

static int ed_str_icmp(const char *a, const char *b)
{
	int i;
	for (i = 0; a[i] || b[i]; i++)
	{
		char ca = a[i], cb = b[i];
		if (ca >= 'a' && ca <= 'z')
			ca = (char)(ca - 32);
		if (cb >= 'a' && cb <= 'z')
			cb = (char)(cb - 32);
		if (ca != cb)
			return (unsigned char)ca - (unsigned char)cb;
	}
	return 0;
}

static int ed_contains(const char *s, const char *sub)
{
	int i, j;
	if (!sub || !sub[0])
		return 1;
	if (!s)
		return 0;
	for (i = 0; s[i]; i++)
	{
		for (j = 0; sub[j] && s[i + j] && ed_ch_eq(s[i + j], sub[j]); j++)
			;
		if (!sub[j])
			return 1;
	}
	return 0;
}

static void ed_join(char *dst, int dstsz, const char *dir, const char *name)
{
	int n;
	strncpy(dst, dir ? dir : "", (unsigned)dstsz - 1);
	dst[dstsz - 1] = 0;
	n = (int)strlen(dst);
	if (n > 0 && dst[n - 1] != '/' && dst[n - 1] != ':' && n + 1 < dstsz)
	{
		dst[n] = '/';
		dst[n + 1] = 0;
	}
	strncat(dst, name ? name : "", (unsigned)dstsz - strlen(dst) - 1);
}

static const char *pick_rel(const char *full)
{
	int i;
	if (!full)
		return "";
	for (i = 0; pick_root[i]; i++)
	{
		if (!full[i] || !ed_ch_eq(full[i], pick_root[i]))
			return full;
	}
	if (full[i] == '/')
		i++;
	return full[i] ? full + i : full;
}

static const char *pick_item_label(int i)
{
	if (i < 0 || i >= pick_n)
		return "";
	if (pick_kind)
		return pick_path[i];
	return pick_rel(pick_path[i]);
}

static void pick_sort(void)
{
	int i, j;
	for (i = 0; i < pick_n; i++)
		for (j = i + 1; j < pick_n; j++)
			if (ed_str_icmp(pick_rel(pick_path[j]), pick_rel(pick_path[i])) < 0)
			{
				char tmp[128];
				strncpy(tmp, pick_path[i], sizeof(tmp) - 1);
				tmp[sizeof(tmp) - 1] = 0;
				strncpy(pick_path[i], pick_path[j], sizeof(pick_path[i]) - 1);
				pick_path[i][sizeof(pick_path[i]) - 1] = 0;
				strncpy(pick_path[j], tmp, sizeof(pick_path[j]) - 1);
				pick_path[j][sizeof(pick_path[j]) - 1] = 0;
			}
}

static void pick_rebuild_view(void)
{
	int i, keep = -1, found = 0;
	if (pick_sel >= 0 && pick_sel < pick_vn)
		keep = pick_view[pick_sel];
	pick_vn = 0;
	for (i = 0; i < pick_n; i++)
	{
		if (!ed_contains(pick_item_label(i), G.ed.dlg))
			continue;
		if (keep == i)
		{
			pick_sel = pick_vn;
			found = 1;
		}
		pick_view[pick_vn++] = i;
	}
	if (!found)
		pick_sel = 0;
	if (pick_vn <= 0)
		pick_sel = 0;
	else if (pick_sel >= pick_vn)
		pick_sel = pick_vn - 1;
	if (pick_sel < pick_row0)
		pick_row0 = pick_sel;
}

static int pick_skip_name(const char *name)
{
	if (!name || !name[0])
		return 1;
	if (name[0] == '.')
		return 1;
	if (ed_str_icmp(name, "System Volume Information") == 0)
		return 1;
	if (ed_str_icmp(name, "$RECYCLE.BIN") == 0)
		return 1;
	return 0;
}

/* Quick open lists MMBasic sources only: .BAS programs and .INC includes. */
static int pick_ext_ok(const char *name)
{
	const char *dot = 0, *p;
	if (!name || !name[0])
		return 0;
	for (p = name; *p; p++)
		if (*p == '.')
			dot = p;
	if (!dot || dot == name)
		return 0;
	return ed_str_icmp(dot, ".bas") == 0 || ed_str_icmp(dot, ".inc") == 0;
}

/* Only .BAS/.INC tabs get Basic syntax highlighting; anything else (e.g. a
 * .TXT note) renders as plain text.  An untitled buffer is a new program. */
static int path_is_basic(const char *path)
{
	if (!path || !path[0])
		return 1;
	return pick_ext_ok(path_basename(path));
}

static int path_is_dir(const char *path)
{
	return path && path[0] && mmb_vfs_exists(path) && mmb_vfs_size(path) < 0;
}

/* The Open/Save dialog filters to Basic sources while a Basic program is being
 * edited, but offers every file for an untitled buffer (EDIT with no argument
 * or File > New) or a non-Basic document (#1554). */
static int dialog_filter_basic(void)
{
	mmb_ed_tab *t = cur_tab();
	return t && t->path[0] && path_is_basic(t->path);
}

static void pick_walk(const char *dir, int depth)
{
	char list[2048];
	char *s;
	int pass, truncated = 0;
	if (!dir || !dir[0] || depth > ED_PICK_DEPTH || pick_n >= ED_PICK_MAX)
		return;
	if (!path_is_dir(dir))
		return;
	list[0] = 0;
	if (mmb_vfs_list(dir, list, sizeof(list), &truncated) != 0)
		return;
	if (truncated)
		pick_trunc = 1;
	/* Two passes: add this directory's own .BAS/.INC files first, then
	 * descend into its subdirectories.  mmb_vfs_list returns folders before
	 * files, so walking it once would let a big subdirectory exhaust the cap
	 * before the current directory's sources are collected (issue #571). */
	for (pass = 0; pass < 2; pass++)
	{
		s = list;
		while (*s && pick_n < ED_PICK_MAX)
		{
			char name[128];
			int n = 0, is_dir = 0;
			while (*s && *s != '\n' && *s != '\r' && n < (int)sizeof(name) - 1)
				name[n++] = *s++;
			name[n] = 0;
			while (*s == '\r' || *s == '\n')
				s++;
			if (n > 0 && name[n - 1] == '/')
			{
				name[n - 1] = 0;
				is_dir = 1;
			}
			if (pick_skip_name(name))
				continue;
			if ((is_dir != 0) != (pass != 0))
				continue;
			{
				char full[128];
				ed_join(full, sizeof(full), dir, name);
				if (!full[0] || mmb_keyword_eq(full, dir))
					continue;
				if (is_dir)
					pick_walk(full, depth + 1);
				else if (!pick_kind && pick_ext_ok(name))
				{
					strncpy(pick_path[pick_n], full, sizeof(pick_path[0]) - 1);
					pick_path[pick_n][sizeof(pick_path[0]) - 1] = 0;
					pick_n++;
				}
			}
		}
	}
}

static void set_pick_root(const char *path)
{
	char full[128];
	const char *src = (path && path[0]) ? path : mmb_vfs_cwd();
	pick_root[0] = 0;
	if (mmb_vfs_resolve(src, full, sizeof(full)) != 0)
	{
		strncpy(pick_root, mmb_vfs_cwd(), sizeof(pick_root) - 1);
		pick_root[sizeof(pick_root) - 1] = 0;
		return;
	}
	if (!path_is_dir(full))
	{
		char *slash = 0;
		char *q = full;
		while (*q)
		{
			if (*q == '/')
				slash = q;
			q++;
		}
		if (slash)
		{
			if (slash <= full + 2)
				slash[1] = 0;
			else
				*slash = 0;
		}
	}
	if (!path_is_dir(full))
	{
		const char *cwd = mmb_vfs_cwd();
		if (mmb_vfs_resolve(cwd, full, sizeof(full)) != 0)
		{
			strncpy(pick_root, cwd, sizeof(pick_root) - 1);
			pick_root[sizeof(pick_root) - 1] = 0;
			return;
		}
		if (!path_is_dir(full))
		{
			strncpy(pick_root, cwd, sizeof(pick_root) - 1);
			pick_root[sizeof(pick_root) - 1] = 0;
			return;
		}
	}
	strncpy(pick_root, full, sizeof(pick_root) - 1);
	pick_root[sizeof(pick_root) - 1] = 0;
}

static void pick_geom(int *w, int *h, int *r0, int *c0)
{
	int ww = 58, hh = 16;
	if (ww > COLS - 2)
		ww = COLS - 2;
	if (hh > ROWS - 2)
		hh = ROWS - 2;
	if (w)
		*w = ww;
	if (h)
		*h = hh;
	if (r0)
	{
		*r0 = (ROWS - hh) / 2;
		if (*r0 < 2)
			*r0 = 2;
	}
	if (c0)
	{
		*c0 = (COLS - ww) / 2;
		if (*c0 < 0)
			*c0 = 0;
	}
}

static int pick_list_h(int h)
{
	int n = h - 6;
	return n > 1 ? n : 1;
}

static void pick_move(int delta)
{
	int vis;
	int w, h, r0, c0;
	if (pick_vn <= 0)
		return;
	pick_sel += delta;
	if (pick_sel < 0)
		pick_sel = 0;
	if (pick_sel >= pick_vn)
		pick_sel = pick_vn - 1;
	pick_geom(&w, &h, &r0, &c0);
	(void)w;
	(void)r0;
	(void)c0;
	vis = pick_list_h(h);
	if (pick_sel < pick_row0)
		pick_row0 = pick_sel;
	if (pick_sel >= pick_row0 + vis)
		pick_row0 = pick_sel - vis + 1;
}

static void draw_picker(void)
{
	int w, h, r0, c0, i, vis, y;
	const char *title = pick_kind ? " Outline " : " Quick open ";
	const char *sub = pick_kind ? tab_label(G.ed.cur) : pick_root;
	const char *foot = pick_kind ? "Enter=go  Esc=cancel  Up/Down"
				     : "Enter=open  Esc=cancel  Up/Down";
	pick_geom(&w, &h, &r0, &c0);
	vis = pick_list_h(h);
	if (pick_sel < pick_row0)
		pick_row0 = pick_sel;
	if (pick_sel >= pick_row0 + vis)
		pick_row0 = pick_sel - vis + 1;
	if (pick_row0 < 0)
		pick_row0 = 0;
	tui_frame(c0, r0, w, h, C_DLG_FG, C_DLG_BG);
	{
		int left = (w - 2 - (int)strlen(title)) / 2;
		if (left < 1)
			left = 1;
		tui_puts(c0 + 1 + left, r0, title, C_DLG_FG, C_DLG_BG);
	}
	tui_pad(c0 + w, r0, "", 2, C_SH_FG, C_SH_BG);
	for (i = 1; i < h - 1; i++)
	{
		tui_pad(c0 + 1, r0 + i, "", w - 2, C_DLG_FG, C_DLG_BG);
		tui_pad(c0 + w, r0 + i, "", 2, C_SH_FG, C_SH_BG);
	}
	tui_pad(c0 + w, r0 + h - 1, "", 2, C_SH_FG, C_SH_BG);
	tui_pad(c0 + 2, r0 + h, "", w, C_SH_FG, C_SH_BG);
	tui_pad(c0 + 2, r0 + 1, sub ? sub : "", w - 4, C_DLG_FG, C_DLG_BG);
	tui_pad(c0 + 2, r0 + 2, G.ed.dlg[0] ? G.ed.dlg : "(type to filter)", w - 4,
		G.ed.dlg[0] ? C_SEL_FG : C_DLG_FG,
		G.ed.dlg[0] ? C_SEL_BG : C_DLG_BG);
	for (i = 0; i < vis; i++)
	{
		int fg = C_DLG_FG, bg = C_DLG_BG;
		const char *lab = "";
		y = r0 + 3 + i;
		if (pick_row0 + i < pick_vn)
		{
			int idx = pick_view[pick_row0 + i];
			lab = pick_item_label(idx);
			if (pick_row0 + i == pick_sel)
			{
				fg = C_SEL_FG;
				bg = C_SEL_BG;
			}
		}
		tui_pad(c0 + 2, y, lab, w - 4, fg, bg);
	}
	tui_pad(c0 + 2, r0 + h - 2, foot, w - 4, C_DLG_FG, C_DLG_BG);
	if (!pick_kind && pick_trunc)
		tui_pad(c0 + 2, r0 + h - 3, "... more", w - 4, C_DLG_FG, C_DLG_BG);
}

static void draw_char_picker(void)
{
	int w, h, r0, c0, i, x0, cw;
	char info[72];
	char *p;
	pick_geom(&w, &h, &r0, &c0);
	tui_frame(c0, r0, w, h, C_DLG_FG, C_DLG_BG);
	{
		const char *title = " Special characters ";
		int left = (w - 2 - (int)strlen(title)) / 2;
		if (left < 1)
			left = 1;
		tui_puts(c0 + 1 + left, r0, title, C_DLG_FG, C_DLG_BG);
	}
	tui_pad(c0 + w, r0, "", 2, C_SH_FG, C_SH_BG);
	for (i = 1; i < h - 1; i++)
	{
		tui_pad(c0 + 1, r0 + i, "", w - 2, C_DLG_FG, C_DLG_BG);
		tui_pad(c0 + w, r0 + i, "", 2, C_SH_FG, C_SH_BG);
	}
	tui_pad(c0 + w, r0 + h - 1, "", 2, C_SH_FG, C_SH_BG);
	tui_pad(c0 + 2, r0 + h, "", w, C_SH_FG, C_SH_BG);
	tui_pad(c0 + 2, r0 + 1, "Extended CP437 characters (codes 128-255)",
		w - 4, C_DLG_FG, C_DLG_BG);
	cw = (w - 4 >= CHARS_COLS * 3) ? 3 : 1;
	x0 = c0 + (w - CHARS_COLS * cw) / 2;
	if (x0 < c0 + 2)
		x0 = c0 + 2;
	for (i = 0; i < CHARS_N; i++)
	{
		int row = i / CHARS_COLS;
		int col = i % CHARS_COLS;
		int code = CHARS_CODE0 + i;
		int fg = (i == chars_sel) ? C_SEL_FG : C_DLG_FG;
		int bg = (i == chars_sel) ? C_SEL_BG : C_DLG_BG;
		int x = x0 + col * cw;
		int y = r0 + 2 + row;
		if (cw >= 3)
		{
			tui_put(x, y, ' ', fg, bg);
			tui_put(x + 1, y, code, fg, bg);
			tui_put(x + 2, y, ' ', fg, bg);
		}
		else
			tui_put(x, y, code, fg, bg);
	}
	p = info;
	memcpy(p, "Code ", 5);
	p += 5;
	p = put_uint(p, CHARS_CODE0 + chars_sel);
	*p++ = ' ';
	*p++ = ' ';
	strcpy(p, k_chars_name[chars_sel]);
	tui_pad(c0 + 2, r0 + 11, info, w - 4, C_DLG_FG, C_DLG_BG);
	tui_pad(c0 + 2, r0 + h - 2, "Arrows move  Enter insert  Release Ctrl+Alt",
		w - 4, C_DLG_FG, C_DLG_BG);
}

static int outline_kw(const char *p, const char *kw)
{
	int n = (int)strlen(kw);
	int i;
	for (i = 0; i < n; i++)
	{
		if (!p[i] || !ed_ch_eq(p[i], kw[i]))
			return 0;
	}
	return !is_word_char(p[n]);
}

static void outline_scan(void)
{
	mmb_ed_tab *t = cur_tab();
	int i = 0;

	pick_n = 0;
	if (!t || !t->buf || t->len <= 0)
		return;
	while (i <= t->len && pick_n < ED_PICK_MAX)
	{
		int line_pos = i;
		const char *p;
		const char *kind = 0;

		while (i < t->len && (t->buf[i] == ' ' || t->buf[i] == '\t'))
			i++;
		if (i < t->len && t->buf[i] >= '0' && t->buf[i] <= '9')
		{
			while (i < t->len && t->buf[i] >= '0' && t->buf[i] <= '9')
				i++;
			while (i < t->len && (t->buf[i] == ' ' || t->buf[i] == '\t'))
				i++;
		}
		if (i < t->len && is_word_char(t->buf[i]))
		{
			int j = i;
			while (j < t->len && is_word_char(t->buf[j]))
				j++;
			while (j < t->len && (t->buf[j] == ' ' || t->buf[j] == '\t'))
				j++;
			if (j < t->len && t->buf[j] == ':')
			{
				i = j + 1;
				while (i < t->len && (t->buf[i] == ' ' || t->buf[i] == '\t'))
					i++;
			}
		}
		p = t->buf + i;
		if (i < t->len && (t->buf[i] == '\'' || outline_kw(p, "REM")))
			goto next_line;
		if (outline_kw(p, "SUB"))
			kind = "SUB";
		else if (outline_kw(p, "FUNCTION"))
			kind = "FUNCTION";
		else if (outline_kw(p, "TYPE"))
			kind = "TYPE";
		if (kind)
		{
			char lab[128];
			int n = 0, k;
			p += (int)strlen(kind);
			while (*p == ' ' || *p == '\t')
				p++;
			if (is_word_char(*p) && !(*p >= '0' && *p <= '9'))
			{
				for (k = 0; kind[k] && n < 40; k++)
					lab[n++] = kind[k];
				lab[n++] = ' ';
				while (is_word_char(*p) && n < (int)sizeof(lab) - 2)
					lab[n++] = *p++;
				if ((*p == '$' || *p == '%' || *p == '!') && n < (int)sizeof(lab) - 1)
					lab[n++] = *p;
				lab[n] = 0;
				strncpy(pick_path[pick_n], lab, sizeof(pick_path[0]) - 1);
				pick_path[pick_n][sizeof(pick_path[0]) - 1] = 0;
				pick_pos[pick_n] = line_pos;
				pick_n++;
			}
		}
	next_line:
		while (i < t->len && t->buf[i] != '\n')
			i++;
		if (i < t->len && t->buf[i] == '\n')
			i++;
		else
			break;
	}
}

static void open_picker(void)
{
	G.ed.menu_open = 0;
	G.ed.dialog = DLG_PICK;
	G.ed.dlg[0] = 0;
	G.ed.dlglen = 0;
	pick_kind = 0;
	pick_trunc = 0;
	pick_n = 0;
	pick_sel = 0;
	pick_row0 = 0;
	pick_vn = 0;
	if (!pick_root[0] || !path_is_dir(pick_root))
		set_pick_root(mmb_vfs_cwd());
	pick_walk(pick_root, 0);
	pick_sort();
	pick_rebuild_view();
}

static void open_char_picker(void)
{
	G.ed.menu_open = 0;
	G.ed.dialog = DLG_CHARS;
	if (chars_sel < 0 || chars_sel >= CHARS_N)
		chars_sel = 0;
}

static void open_outline(void)
{
	G.ed.menu_open = 0;
	G.ed.dialog = DLG_PICK;
	G.ed.dlg[0] = 0;
	G.ed.dlglen = 0;
	pick_kind = 1;
	pick_trunc = 0;
	pick_sel = 0;
	pick_row0 = 0;
	pick_vn = 0;
	outline_scan();
	pick_rebuild_view();
}

static void pos_to_rowcol(int pos, int *row, int *col)
{
	mmb_ed_tab *t = cur_tab();
	int r = 0, c = 0, i;
	if (!t)
	{
		if (row)
			*row = 0;
		if (col)
			*col = 0;
		return;
	}
	for (i = 0; i < pos && i < t->len; i++)
	{
		if (t->buf[i] == '\n')
		{
			r++;
			c = 0;
		}
		else
			c += ch_cols(t->buf[i]);
	}
	if (row)
		*row = r;
	if (col)
		*col = c;
}

static int rowcol_to_pos(int row, int col)
{
	mmb_ed_tab *t = cur_tab();
	int r = 0, c = 0, i;
	if (!t)
		return 0;
	for (i = 0; i < t->len; i++)
	{
		if (r == row && c == col)
			return i;
		if (t->buf[i] == '\n')
		{
			if (r == row)
				return i;
			r++;
			c = 0;
		}
		else
		{
			int w = ch_cols(t->buf[i]);
			if (r == row && col > c && col < c + w)
				return i;
			c += w;
		}
	}
	if (r == row && c == col)
		return i;
	return t->len;
}

static int line_end(int pos)
{
	mmb_ed_tab *t = cur_tab();
	if (!t)
		return 0;
	while (pos < t->len && t->buf[pos] != '\n')
		pos++;
	return pos;
}

static int line_start(int pos)
{
	mmb_ed_tab *t = cur_tab();
	if (!t)
		return 0;
	while (pos > 0 && t->buf[pos - 1] != '\n')
		pos--;
	return pos;
}

/* First non-blank character on the line, or the line start when the line is
 * blank or whitespace-only. */
static int line_first_nonblank(int pos)
{
	mmb_ed_tab *t = cur_tab();
	int p;
	if (!t)
		return 0;
	p = line_start(pos);
	while (p < t->len && (t->buf[p] == ' ' || t->buf[p] == '\t'))
		p++;
	if (p >= t->len || t->buf[p] == '\n')
		return line_start(pos);
	return p;
}

static int is_word_char(char c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
	       (c >= '0' && c <= '9') || c == '_' || c == '.';
}

static int sel_bounds(int *lo, int *hi)
{
	mmb_ed_tab *t = cur_tab();
	int a, b;
	if (!t || !t->sel)
		return 0;
	a = t->sel_anchor;
	b = t->cx;
	if (a > b)
	{
		int x = a;
		a = b;
		b = x;
	}
	if (a < 0)
		a = 0;
	if (b > t->len)
		b = t->len;
	if (a >= b)
		return 0;
	if (lo)
		*lo = a;
	if (hi)
		*hi = b;
	return 1;
}

static int in_sel(int off)
{
	int lo, hi;
	if (!sel_bounds(&lo, &hi))
		return 0;
	return off >= lo && off < hi;
}

static void sel_clear(void)
{
	mmb_ed_tab *t = cur_tab();
	if (t)
		t->sel = 0;
}

static void sel_prepare(int shift)
{
	mmb_ed_tab *t = cur_tab();
	if (!t)
		return;
	if (!shift)
	{
		t->sel = 0;
		return;
	}
	if (!t->sel)
	{
		t->sel_anchor = t->cx;
		t->sel = 1;
	}
}

static void clip_store(const char *s, int n)
{
	if (n >= (int)sizeof(killbuf))
		n = (int)sizeof(killbuf) - 1;
	if (n < 0)
		n = 0;
	memcpy(killbuf, s, (unsigned)n);
	killlen = n;
	killbuf[killlen] = 0;
	/* Mirror the copy to the host clipboard when one exists (#525). */
	if (killlen > 0)
		mmb_clipboard_setn(killbuf, (unsigned)killlen);
}

static int delete_range(int lo, int hi, int to_clip)
{
	mmb_ed_tab *t = cur_tab();
	int n;
	if (!t || hi <= lo)
		return 0;
	n = hi - lo;
	if (to_clip)
		clip_store(t->buf + lo, n);
	hist_record(1, lo, t->buf + lo, n, 0);
	memmove(t->buf + lo, t->buf + hi, (unsigned)(t->len - hi + 1));
	t->len -= n;
	t->cx = lo;
	t->sel = 0;
	return 1;
}

static int delete_selection(int to_clip)
{
	int lo, hi;
	if (!sel_bounds(&lo, &hi))
	{
		sel_clear();
		return 0;
	}
	return delete_range(lo, hi, to_clip);
}

static void copy_selection(void)
{
	int lo, hi;
	mmb_ed_tab *t = cur_tab();
	if (!sel_bounds(&lo, &hi) || !t)
		return;
	clip_store(t->buf + lo, hi - lo);
	set_status("Copied");
}

static void cut_selection(void)
{
	if (delete_selection(1))
		set_status("Cut");
}

static void move_word_left(void)
{
	mmb_ed_tab *t = cur_tab();
	if (!t || t->cx <= 0)
		return;
	t->cx--;
	while (t->cx > 0 && !is_word_char(t->buf[t->cx]))
		t->cx--;
	while (t->cx > 0 && is_word_char(t->buf[t->cx - 1]))
		t->cx--;
}

static void move_word_right(void)
{
	mmb_ed_tab *t = cur_tab();
	if (!t)
		return;
	while (t->cx < t->len && is_word_char(t->buf[t->cx]))
		t->cx++;
	while (t->cx < t->len && !is_word_char(t->buf[t->cx]))
		t->cx++;
}

static void move_file_home(void)
{
	mmb_ed_tab *t = cur_tab();
	if (t)
		t->cx = 0;
}

static void move_file_end(void)
{
	mmb_ed_tab *t = cur_tab();
	if (t)
		t->cx = t->len;
}

static void ensure_visible(void)
{
	mmb_ed_tab *t = cur_tab();
	int row, col;
	if (!t)
		return;
	pos_to_rowcol(t->cx, &row, &col);
	if (row < t->row0)
		t->row0 = row;
	if (row >= t->row0 + TEXT_ROWS)
		t->row0 = row - TEXT_ROWS + 1;
	if (col < t->col0)
		t->col0 = col;
	if (col >= t->col0 + TEXT_COLS)
		t->col0 = col - TEXT_COLS + 1;
	if (t->row0 < 0)
		t->row0 = 0;
	if (t->col0 < 0)
		t->col0 = 0;
}

/* Scroll so the cursor line sits near the middle of the text pane. */
static void center_visible(void)
{
	mmb_ed_tab *t = cur_tab();
	int row, col;
	if (!t)
		return;
	pos_to_rowcol(t->cx, &row, &col);
	t->row0 = row - TEXT_ROWS / 2;
	if (t->row0 < 0)
		t->row0 = 0;
	if (col < t->col0)
		t->col0 = col;
	if (col >= t->col0 + TEXT_COLS)
		t->col0 = col - TEXT_COLS + 1;
	if (t->col0 < 0)
		t->col0 = 0;
}

/* ---- undo / redo history ---- */

static void hist_dirty(mmb_ed_tab *t)
{
	t->dirty = (t->hist.saved < 0 || t->hist.cur != t->hist.saved);
}

static void hist_reset(mmb_ed_tab *t)
{
	t->hist.n = 0;
	t->hist.cur = 0;
	t->hist.pool_n = 0;
	t->hist.saved = 0;
	t->hist.txn = 1;
	t->hist.typing = 0;
	t->hist.typing_txn = 0;
	t->hist.typing_at = 0;
	t->dirty = 0;
}

static void hist_break(void)
{
	mmb_ed_tab *t = cur_tab();
	if (t)
		t->hist.typing = 0;
}

static void hist_drop_front(mmb_ed_tab *t, int drop)
{
	int i, bytes = 0, c, s;
	if (drop <= 0 || t->hist.n <= 0)
		return;
	if (drop > t->hist.n)
		drop = t->hist.n;
	for (i = 0; i < drop; i++)
		bytes += t->hist.ops[i].len;
	c = t->hist.cur;
	s = t->hist.saved;
	memmove(t->hist.ops, t->hist.ops + drop,
		(unsigned)(t->hist.n - drop) * sizeof(t->hist.ops[0]));
	t->hist.n -= drop;
	t->hist.cur = c > drop ? c - drop : 0;
	if (s == 0)
		t->hist.saved = 0;
	else if (s > drop)
		t->hist.saved = s - drop;
	else if (s == drop)
		t->hist.saved = 0;
	else
		t->hist.saved = -1;
	memmove(t->hist.pool, t->hist.pool + bytes,
		(unsigned)(t->hist.pool_n - bytes));
	t->hist.pool_n -= bytes;
	for (i = 0; i < t->hist.n; i++)
		t->hist.ops[i].off -= bytes;
}

static void hist_push(mmb_ed_tab *t, int kind, int pos, const char *data, int len, int txn)
{
	if (t->hist.cur < t->hist.n)
	{
		t->hist.pool_n = t->hist.ops[t->hist.cur].off;
		t->hist.n = t->hist.cur;
		if (t->hist.saved > t->hist.cur)
			t->hist.saved = -1;
	}
	while ((t->hist.n >= 128 || t->hist.pool_n + len > 65536) &&
	       t->hist.n > 0)
		hist_drop_front(t, 1);
	if (len > 65536)
		len = 65536;
	t->hist.ops[t->hist.n].kind = kind;
	t->hist.ops[t->hist.n].pos = pos;
	t->hist.ops[t->hist.n].len = len;
	t->hist.ops[t->hist.n].off = t->hist.pool_n;
	t->hist.ops[t->hist.n].txn = txn;
	if (len > 0)
		memcpy(t->hist.pool + t->hist.pool_n, data, (unsigned)len);
	t->hist.pool_n += len;
	t->hist.n++;
	t->hist.cur = t->hist.n;
	hist_dirty(t);
}

static void hist_record(int kind, int pos, const char *data, int len, int coalesce)
{
	mmb_ed_tab *t = cur_tab();
	int txn;
	if (!t || len < 0)
		return;
	if (h_txn_active)
		txn = h_txn_id;
	else if (coalesce && t->hist.typing && t->hist.cur == t->hist.n &&
		 mmb_now_ms() - t->hist.typing_at < 1000)
		txn = t->hist.typing_txn;
	else
	{
		t->hist.typing_txn = t->hist.txn++;
		txn = t->hist.typing_txn;
	}
	if (!h_txn_active && coalesce && t->hist.cur == t->hist.n && t->hist.n > 0)
	{
		mmb_ed_hop *op = 0;
		(void)op;
		if (t->hist.ops[t->hist.n - 1].kind == 0 &&
		    t->hist.ops[t->hist.n - 1].txn == txn &&
		    t->hist.ops[t->hist.n - 1].pos + t->hist.ops[t->hist.n - 1].len == pos &&
		    t->hist.pool_n + len <= 65536)
		{
			if (len > 0)
				memcpy(t->hist.pool + t->hist.pool_n, data, (unsigned)len);
			t->hist.pool_n += len;
			t->hist.ops[t->hist.n - 1].len += len;
			t->hist.cur = t->hist.n;
			t->hist.typing = 1;
			t->hist.typing_at = mmb_now_ms();
			hist_dirty(t);
			return;
		}
	}
	t->hist.typing = coalesce;
	t->hist.typing_at = mmb_now_ms();
	t->hist.typing_txn = txn;
	hist_push(t, kind, pos, data, len, txn);
}

static void hist_begin(void)
{
	mmb_ed_tab *t = cur_tab();
	if (!t)
		return;
	if (!h_txn_active)
	{
		h_txn_active = 1;
		h_txn_id = t->hist.txn++;
	}
	hist_break();
}

static void hist_end(void)
{
	h_txn_active = 0;
	hist_break();
}

static void hist_raw_insert(mmb_ed_tab *t, int pos, const char *s, int n)
{
	if (pos < 0)
		pos = 0;
	if (pos > t->len)
		pos = t->len;
	if (!ed_buf_ensure(t, t->len + n + 1))
	{
		set_status("Out of memory");
		return;
	}
	if (n <= 0)
		return;
	if (pos < t->len)
		memmove(t->buf + pos + n, t->buf + pos, (unsigned)(t->len - pos));
	memcpy(t->buf + pos, s, (unsigned)n);
	t->len += n;
	t->buf[t->len] = 0;
}

static void hist_raw_delete(mmb_ed_tab *t, int pos, int n)
{
	if (pos < 0)
		pos = 0;
	if (pos > t->len)
		return;
	if (pos + n > t->len)
		n = t->len - pos;
	if (n <= 0)
		return;
	memmove(t->buf + pos, t->buf + pos + n, (unsigned)(t->len - pos - n));
	t->len -= n;
	t->buf[t->len] = 0;
}

static void hist_undo(void)
{
	mmb_ed_tab *t = cur_tab();
	int g;
	if (!t)
		return;
	if (t->hist.cur <= 0)
	{
		set_status("Nothing to undo");
		return;
	}
	g = t->hist.ops[t->hist.cur - 1].txn;
	while (t->hist.cur > 0 && t->hist.ops[t->hist.cur - 1].txn == g)
	{
		mmb_ed_hop *op = &t->hist.ops[t->hist.cur - 1];
		if (op->kind == 0)
			hist_raw_delete(t, op->pos, op->len);
		else
			hist_raw_insert(t, op->pos, t->hist.pool + op->off, op->len);
		t->cx = op->pos;
		t->sel = 0;
		t->hist.cur--;
	}
	ensure_visible();
	hist_dirty(t);
	set_status(0);
}

static void hist_redo(void)
{
	mmb_ed_tab *t = cur_tab();
	int g;
	if (!t)
		return;
	if (t->hist.cur >= t->hist.n)
	{
		set_status("Nothing to redo");
		return;
	}
	g = t->hist.ops[t->hist.cur].txn;
	while (t->hist.cur < t->hist.n && t->hist.ops[t->hist.cur].txn == g)
	{
		mmb_ed_hop *op = &t->hist.ops[t->hist.cur];
		if (op->kind == 0)
		{
			hist_raw_insert(t, op->pos, t->hist.pool + op->off, op->len);
			t->cx = op->pos + op->len;
		}
		else
		{
			hist_raw_delete(t, op->pos, op->len);
			t->cx = op->pos;
		}
		t->sel = 0;
		t->hist.cur++;
	}
	ensure_visible();
	hist_dirty(t);
	set_status(0);
}

static void insert_char(char c)
{
	mmb_ed_tab *t = cur_tab();
	if (c == '\r')
		return;
	if (!t)
		return;
	delete_selection(0);
	if (!ed_buf_ensure(t, t->len + 2))
	{
		set_status("Out of memory");
		return;
	}
	hist_record(0, t->cx, &c, 1, 1);
	if (t->cx < t->len)
		memmove(t->buf + t->cx + 1, t->buf + t->cx, (unsigned)(t->len - t->cx));
	t->buf[t->cx++] = c;
	t->len++;
	t->buf[t->len] = 0;
}

static int insert_at(int pos, const char *s, int n)
{
	mmb_ed_tab *t = cur_tab();

	if (!t || !s || n <= 0)
		return 0;
	if (pos < 0)
		pos = 0;
	if (pos > t->len)
		pos = t->len;
	if (!ed_buf_ensure(t, t->len + n + 1))
	{
		set_status("Out of memory");
		return 0;
	}
	if (n <= 0)
		return 0;
	if (pos < t->len)
		memmove(t->buf + pos + n, t->buf + pos, (unsigned)(t->len - pos));
	memcpy(t->buf + pos, s, (unsigned)n);
	t->len += n;
	t->buf[t->len] = 0;
	{
		int i, actual = 0;
		for (i = 0; i < n; i++)
			if (s[i] != '\r')
				actual++;
		t->len = mmb_normalize_newlines(t->buf, t->len);
		hist_record(0, pos, t->buf + pos, actual, 0);
	}
	if (t->cx > t->len)
		t->cx = t->len;
	return n;
}

static void shift_off(int *p, int at, int delta)
{
	if (!p)
		return;
	if (delta > 0)
	{
		if (*p >= at)
			*p += delta;
		return;
	}
	if (*p > at)
	{
		int d = -delta;
		if (*p - at < d)
			*p = at;
		else
			*p -= d;
	}
}

static void indent_lines(int outdent)
{
	mmb_ed_tab *t = cur_tab();
	int lo, hi, s, last, n = 0, i;
	int starts[256];
	char pad[ED_TAB];

	if (!t)
		return;
	hist_begin();
	if (sel_bounds(&lo, &hi))
	{
		if (hi > lo && t->buf[hi - 1] == '\n')
			hi--;
		s = line_start(lo);
		last = line_start(hi > 0 ? hi : lo);
	}
	else
	{
		s = last = line_start(t->cx);
		lo = hi = t->cx;
	}
	while (n < 256 && s <= last)
	{
		starts[n++] = s;
		s = line_end(s);
		if (s < t->len && t->buf[s] == '\n')
			s++;
		else
			break;
	}
	for (i = 0; i < ED_TAB; i++)
		pad[i] = ' ';
	for (i = n - 1; i >= 0; i--)
	{
		int p = starts[i];
		int k = 0;

		if (outdent)
		{
			while (k < ED_TAB && p + k < t->len && t->buf[p + k] == ' ')
				k++;
			if (k == 0 && p < t->len && t->buf[p] == '\t')
				k = 1;
			if (k)
			{
				hist_record(1, p, t->buf + p, k, 0);
				memmove(t->buf + p, t->buf + p + k,
					(unsigned)(t->len - p - k + 1));
				t->len -= k;
				shift_off(&t->cx, p, -k);
				if (t->sel)
					shift_off(&t->sel_anchor, p, -k);
			}
		}
		else
		{
			k = insert_at(p, pad, ED_TAB);
			shift_off(&t->cx, p, k);
			if (t->sel)
				shift_off(&t->sel_anchor, p, k);
		}
	}
	hist_end();
}

static void insert_newline_indent(void)
{
	mmb_ed_tab *t = cur_tab();
	char indent[64];
	int n = 0;
	int i;

	if (!t)
		return;
	hist_begin();
	delete_selection(0);
	i = t->cx;
	while (i > 0 && t->buf[i - 1] != '\n')
		i--;
	while (i < t->len && t->buf[i] != '\n' && n < (int)sizeof(indent) &&
	       (t->buf[i] == ' ' || t->buf[i] == '\t'))
		indent[n++] = t->buf[i++];
	insert_char('\n');
	for (i = 0; i < n; i++)
		insert_char(indent[i]);
	hist_end();
}

static void backspace(void)
{
	mmb_ed_tab *t = cur_tab();
	if (!t)
		return;
	if (delete_selection(0))
		return;
	if (t->cx <= 0)
		return;
	hist_record(1, t->cx - 1, t->buf + t->cx - 1, 1, 0);
	memmove(t->buf + t->cx - 1, t->buf + t->cx, (unsigned)(t->len - t->cx + 1));
	t->cx--;
	t->len--;
}

static void delete_char(void)
{
	mmb_ed_tab *t = cur_tab();
	if (!t)
		return;
	if (delete_selection(0))
		return;
	if (t->cx >= t->len)
		return;
	hist_record(1, t->cx, t->buf + t->cx, 1, 0);
	memmove(t->buf + t->cx, t->buf + t->cx + 1, (unsigned)(t->len - t->cx));
	t->len--;
}

static void move_left(void)
{
	mmb_ed_tab *t = cur_tab();
	if (t && t->cx > 0)
		t->cx--;
}

static void move_right(void)
{
	mmb_ed_tab *t = cur_tab();
	if (t && t->cx < t->len)
		t->cx++;
}

static void move_up(void)
{
	mmb_ed_tab *t = cur_tab();
	int row, col;
	if (!t)
		return;
	pos_to_rowcol(t->cx, &row, &col);
	if (row > 0)
		t->cx = rowcol_to_pos(row - 1, col);
}

static void move_down(void)
{
	mmb_ed_tab *t = cur_tab();
	int row, col;
	if (!t)
		return;
	pos_to_rowcol(t->cx, &row, &col);
	t->cx = rowcol_to_pos(row + 1, col);
}

static void move_home(void)
{
	mmb_ed_tab *t = cur_tab();
	int first;
	if (!t)
		return;
	first = line_first_nonblank(t->cx);
	/* Already on the first non-blank character: toggle to column 0. */
	if (t->cx == first && first > line_start(t->cx))
		t->cx = line_start(t->cx);
	else
		t->cx = first;
}

static void move_end(void)
{
	mmb_ed_tab *t = cur_tab();
	if (t)
		t->cx = line_end(t->cx);
}

static void page_up(void)
{
	mmb_ed_tab *t = cur_tab();
	int row, col;
	if (!t)
		return;
	pos_to_rowcol(t->cx, &row, &col);
	row -= TEXT_ROWS;
	if (row < 0)
		row = 0;
	t->cx = rowcol_to_pos(row, col);
}

static void page_down(void)
{
	mmb_ed_tab *t = cur_tab();
	int row, col;
	if (!t)
		return;
	pos_to_rowcol(t->cx, &row, &col);
	t->cx = rowcol_to_pos(row + TEXT_ROWS, col);
}

static void cut_line(void)
{
	mmb_ed_tab *t = cur_tab();
	int end;
	if (!t)
		return;
	sel_clear();
	end = line_end(t->cx);
	if (end < t->len && t->buf[end] == '\n')
		end++;
	killlen = 0;
	if (end > t->cx)
	{
		hist_begin();
		clip_store(t->buf + t->cx, end - t->cx);
		hist_record(1, t->cx, t->buf + t->cx, end - t->cx, 0);
		memmove(t->buf + t->cx, t->buf + end, (unsigned)(t->len - end + 1));
		t->len -= (end - t->cx);
		hist_end();
	}
}

static void paste_kill(void)
{
	mmb_ed_tab *t = cur_tab();
	int n;
	if (!t || killlen <= 0)
		return;
	hist_begin();
	delete_selection(0);
	n = killlen;
	if (!ed_buf_ensure(t, t->len + n + 1))
	{
		set_status("Out of memory");
		hist_end();
		return;
	}
	if (n <= 0)
	{
		hist_end();
		return;
	}
	hist_record(0, t->cx, killbuf, n, 0);
	if (t->cx < t->len)
		memmove(t->buf + t->cx + n, t->buf + t->cx, (unsigned)(t->len - t->cx + 1));
	memcpy(t->buf + t->cx, killbuf, (unsigned)n);
	t->cx += n;
	t->len += n;
	t->buf[t->len] = 0;
	hist_end();
}

/* ---- inline find / replace bar (Ctrl+F, Ctrl+H) ---- */

#define FIND_DISP      28
#define FIND_REPL_X    40
#define FIND_REPL_TX   49

static void find_abort(void)
{
	find_active = 0;
	find_confirm = 0;
	find_have_match = 0;
}

static void find_open(int replace)
{
	mmb_ed_tab *t = cur_tab();
	int lo, hi;
	if (!t)
		return;
	if (find_active)
	{
		find_replace = replace;
		find_field = 0;
		find_confirm = 0;
		return; /* refocus, keep the query */
	}
	find_active = 1;
	find_replace = replace;
	find_field = 0;
	find_notfound = 0;
	find_msg[0] = 0;
	find_have_match = 0;
	find_confirm = 0;
	find_cx = t->cx;
	find_row0 = t->row0;
	find_col0 = t->col0;
	find_sel = t->sel;
	find_anchor = t->sel_anchor;
	if (sel_bounds(&lo, &hi) && hi - lo < FIND_QMAX)
	{
		memcpy(find_q, t->buf + lo, (unsigned)(hi - lo));
		find_q[hi - lo] = 0;
		find_qlen = hi - lo;
	}
	else
	{
		/* Start empty rather than recalling the previous search term. */
		find_q[0] = 0;
		find_qlen = 0;
	}
	ed_copy(find_repl, sizeof(find_repl), repl_last);
	find_repllen = (int)strlen(find_repl);
}

static void find_close(int restore)
{
	mmb_ed_tab *t = cur_tab();
	if (!find_active)
		return;
	find_active = 0;
	find_confirm = 0;
	if (restore && t)
	{
		if (find_have_match)
		{
			/* Leave the cursor at the start of the found match so the
			 * user can act on it, keeping the view scrolled to it. */
			t->cx = find_lo;
			t->sel_anchor = find_lo;
			t->sel = 0;
			ensure_visible();
		}
		else
		{
			t->cx = find_cx;
			t->row0 = find_row0;
			t->col0 = find_col0;
			t->sel = find_sel;
			t->sel_anchor = find_anchor;
		}
	}
	find_have_match = 0;
}

static int find_match_at(mmb_ed_tab *t, int off, int qn)
{
	int j;
	if (!t || off < 0 || qn <= 0 || off + qn > t->len)
		return 0;
	for (j = 0; j < qn; j++)
		if (!ed_ch_eq(t->buf[off + j], find_q[j]))
			return 0;
	return 1;
}

static void find_next(void)
{
	mmb_ed_tab *t = cur_tab();
	int qn, i, m = -1, start;
	if (!t)
		return;
	qn = find_qlen;
	find_notfound = 0;
	find_msg[0] = 0;
	find_have_match = 0;
	if (qn <= 0)
	{
		find_notfound = 1;
		return;
	}
	start = t->cx;
	if (start < 0)
		start = 0;
	if (start > t->len)
		start = t->len;
	for (i = start; i + qn <= t->len; i++)
	{
		if (find_match_at(t, i, qn))
		{
			m = i;
			break;
		}
	}
	if (m < 0)
	{
		for (i = 0; i + qn <= start && i + qn <= t->len; i++)
		{
			if (find_match_at(t, i, qn))
			{
				m = i;
				break;
			}
		}
	}
	if (m < 0)
	{
		find_notfound = 1;
		return;
	}
	t->sel_anchor = m;
	t->cx = m + qn;
	t->sel = 1;
	find_lo = m;
	find_hi = m + qn;
	find_have_match = 1;
	ensure_visible();
}

static int find_count_matches(void)
{
	mmb_ed_tab *t = cur_tab();
	int i, n = 0;
	if (!t || find_qlen <= 0)
		return 0;
	for (i = 0; i + find_qlen <= t->len;)
	{
		if (find_match_at(t, i, find_qlen))
		{
			n++;
			i += find_qlen;
		}
		else
			i++;
	}
	return n;
}

static void find_replace_all_prompt(void)
{
	if (find_qlen <= 0)
	{
		find_notfound = 1;
		return;
	}
	find_confirm_n = find_count_matches();
	if (find_confirm_n <= 0)
	{
		find_notfound = 1;
		find_confirm = 0;
	}
	else
	{
		find_confirm = 1;
		find_notfound = 0;
		find_msg[0] = 0;
	}
}

static int find_replace_all_apply(void)
{
	mmb_ed_tab *t = cur_tab();
	int i = 0, o = 0, n = 0;
	if (!t || find_qlen <= 0)
		return 0;
	while (i < t->len)
	{
		if (find_match_at(t, i, find_qlen))
		{
			int j;
			if (!find_scratch_ensure(o + find_repllen + 1))
			{
				set_status("Out of memory");
				return 0;
			}
			for (j = 0; j < find_repllen; j++)
				find_scratch[o++] = find_repl[j];
			i += find_qlen;
			n++;
		}
		else
		{
			if (!find_scratch_ensure(o + 2))
			{
				set_status("Out of memory");
				return 0;
			}
			find_scratch[o++] = t->buf[i++];
		}
	}
	find_scratch[o] = 0;
	hist_begin();
	hist_record(1, 0, t->buf, t->len, 0);
	memcpy(t->buf, find_scratch, (unsigned)o + 1);
	t->len = o;
	if (t->cx > t->len)
		t->cx = t->len;
	t->sel = 0;
	find_have_match = 0;
	hist_record(0, 0, t->buf, t->len, 0);
	hist_end();
	return n;
}

static void find_replace_one(void)
{
	mmb_ed_tab *t = cur_tab();
	int lo, hi;
	ed_copy(repl_last, sizeof(repl_last), find_repl);
	find_notfound = 0;
	find_msg[0] = 0;
	if (!t)
		return;
	if (find_qlen <= 0)
	{
		find_notfound = 1;
		return;
	}
	if (!find_have_match)
	{
		find_next();
		return;
	}
	lo = find_lo;
	hi = find_hi;
	if (lo < 0 || hi > t->len || hi <= lo)
	{
		find_have_match = 0;
		find_next();
		return;
	}
	hist_begin();
	hist_record(1, lo, t->buf + lo, hi - lo, 0);
	memmove(t->buf + lo, t->buf + hi, (unsigned)(t->len - hi + 1));
	t->len -= (hi - lo);
	t->sel = 0;
	find_have_match = 0;
	if (find_repllen > 0)
		insert_at(lo, find_repl, find_repllen);
	t->cx = lo + find_repllen;
	if (t->cx > t->len)
		t->cx = t->len;
	hist_end();
	find_next();
}

static void find_show_field(int x, const char *s, int n)
{
	char tmp[FIND_QMAX];
	int off = 0;
	if (n > FIND_DISP)
	{
		off = n - FIND_DISP;
		n = FIND_DISP;
	}
	if (n > 0)
		memcpy(tmp, s + off, (unsigned)n);
	tmp[n] = 0;
	tui_puts(x, ROW_STAT, tmp, C_MENU_FG, C_MENU_BG);
}

static void find_key(char c)
{
	if (find_confirm)
	{
		if (c == 'y' || c == 'Y')
		{
			int n = find_replace_all_apply();
			char *p;
			find_confirm = 0;
			find_notfound = 0;
			ed_copy(find_msg, sizeof(find_msg), "Replaced ");
			p = find_msg + (int)strlen(find_msg);
			p = put_uint(p, n);
			*p = 0;
		}
		else
			find_confirm = 0;
		return;
	}
	if (c == '\t')
	{
		if (find_replace)
			find_field = find_field ? 0 : 1;
		return;
	}
	if (c == 127)
	{
		if (find_field == 0)
		{
			if (find_qlen > 0)
				find_q[--find_qlen] = 0;
		}
		else if (find_repllen > 0)
			find_repl[--find_repllen] = 0;
		find_notfound = 0;
		find_msg[0] = 0;
		find_have_match = 0;
		return;
	}
	if (c == '\r' || c == '\n')
	{
		if (find_replace && find_field == 1)
			find_replace_one();
		else
			find_next();
		return;
	}
	if (c >= 32 && c < 127)
	{
		if (find_field == 0)
		{
			if (find_qlen < FIND_QMAX - 1)
			{
				find_q[find_qlen++] = c;
				find_q[find_qlen] = 0;
			}
		}
		else if (find_repllen < FIND_QMAX - 1)
		{
			find_repl[find_repllen++] = c;
			find_repl[find_repllen] = 0;
		}
		find_notfound = 0;
		find_msg[0] = 0;
		find_have_match = 0;
	}
}

static void find_draw_status(void)
{
	int x, shown_q, shown_r;
	tui_pad(0, ROW_STAT, "", COLS, C_MENU_FG, C_MENU_BG);
	if (find_confirm)
	{
		char msg[64];
		char *p = msg;
		ed_copy(p, (int)sizeof(msg), "Replace all ");
		p += (int)strlen(p);
		p = put_uint(p, find_confirm_n);
		ed_copy(p, (int)(sizeof(msg) - (p - msg)), " occurrences? (Y/N)");
		tui_puts(0, ROW_STAT, msg, C_HOT, C_MENU_BG);
		return;
	}
	tui_puts(0, ROW_STAT, "Find: ", C_MENU_FG, C_MENU_BG);
	find_show_field(6, find_q, find_qlen);
	shown_q = find_qlen > FIND_DISP ? FIND_DISP : find_qlen;
	x = 6 + shown_q;
	if (find_replace && COLS > FIND_REPL_TX + 2)
	{
		tui_puts(FIND_REPL_X, ROW_STAT, "Replace: ", C_MENU_FG, C_MENU_BG);
		find_show_field(FIND_REPL_TX, find_repl, find_repllen);
		shown_r = find_repllen > FIND_DISP ? FIND_DISP : find_repllen;
		x = FIND_REPL_TX + shown_r;
	}
	x += 2;
	if (x < COLS)
	{
		if (find_msg[0])
			tui_puts(x, ROW_STAT, find_msg, C_HOT, C_MENU_BG);
		else if (find_notfound)
			tui_puts(x, ROW_STAT, "Not found", C_HOT, C_MENU_BG);
		else if (!find_replace)
			tui_puts(x, ROW_STAT, "Enter=Next Esc=Close", C_MENU_FG, C_MENU_BG);
		else if (find_field == 0)
			tui_puts(x, ROW_STAT, "Tab=Replace Esc=Close", C_MENU_FG, C_MENU_BG);
		else
			tui_puts(x, ROW_STAT, "Enter=Replace ^Enter=All", C_MENU_FG, C_MENU_BG);
	}
}

/* Move the replace-bar focus backwards (Shift+Tab). */
static void find_focus_back(void)
{
	if (find_replace)
		find_field = find_field ? 0 : 1;
}

/* ---- full-width run-error bar ---- */

static void errbar_dismiss(void)
{
	mmb_ed_tab *t = cur_tab();
	if (!errbar_active)
		return;
	errbar_active = 0;
	if (t)
		t->sel = 0;
}

static int errline_eq(const char *buf, int n, const char *src)
{
	int i;
	for (i = 0; i < n; i++)
	{
		if (!src[i] || !ed_ch_eq(buf[i], src[i]))
			return 0;
	}
	return src[n] == 0;
}

static void errbar_locate(void)
{
	mmb_ed_tab *t = cur_tab();
	const char *p = strstr(errbar_msg, " @");
	const char *src;
	long num = 0;
	int i, found = -1, after = -1;
	int want_after;

	if (!G.opt.edit_jump_break)
		return;
	if (!t || !p)
		return;
	p += 2;
	while (*p >= '0' && *p <= '9')
	{
		num = num * 10 + (*p - '0');
		p++;
	}
	if (*p != ':')
		return;
	src = p + 1;
	if (num > 0)
	{
		i = 0;
		while (i <= t->len)
		{
			int s = i, e, k = i;
			long ln = 0;
			while (k < t->len && (t->buf[k] == ' ' || t->buf[k] == '\t'))
				k++;
			while (k < t->len && t->buf[k] >= '0' && t->buf[k] <= '9')
			{
				ln = ln * 10 + (t->buf[k] - '0');
				k++;
			}
			if (ln == num)
			{
				found = s;
				break;
			}
			e = line_end(s);
			if (e < t->len && t->buf[e] == '\n')
				i = e + 1;
			else
				break;
		}
	}
	if (found < 0)
	{
		/* Match the trimmed (line-number-stripped) source text. */
		int best = -1;
		want_after = t->cx;
		i = 0;
		while (i <= t->len)
		{
			int s = i, e = line_end(s), a, b;
			a = s;
			b = e;
			while (a < b && (t->buf[a] == ' ' || t->buf[a] == '\t'))
				a++;
			while (a < b && t->buf[a] >= '0' && t->buf[a] <= '9')
				a++;
			while (a < b && (t->buf[a] == ' ' || t->buf[a] == '\t'))
				a++;
			while (b > a && (t->buf[b - 1] == ' ' || t->buf[b - 1] == '\t'))
				b--;
			if (errline_eq(t->buf + a, b - a, src))
			{
				if (s >= want_after)
				{
					after = s;
					break;
				}
				if (best < 0)
					best = s;
			}
			if (e < t->len && t->buf[e] == '\n')
				i = e + 1;
			else
				break;
		}
		found = after >= 0 ? after : best;
	}
	if (found < 0)
		return;
	t->sel_anchor = found;
	t->cx = line_end(found);
	t->sel = 1;
	ensure_visible();
}

static void errbar_set(const char *msg)
{
	ed_copy(errbar_msg, sizeof(errbar_msg), msg ? msg : "");
	errbar_active = 1;
	errbar_locate();
}

static void errbar_draw(void)
{
	int hint = 4;
	int n = (int)strlen(errbar_msg);
	tui_pad(0, ROW_STAT, "", COLS, C_ERR_FG, C_ERR_BG);
	tui_puts(0, ROW_STAT, errbar_msg, C_ERR_FG, C_ERR_BG);
	if (n + hint + 1 < COLS)
		tui_puts(COLS - hint, ROW_STAT, " Esc", C_ERR_FG, C_ERR_BG);
}

static const char **menu_items(int menu, int *n)
{
	switch (menu)
	{
	case MENU_FILE:
		*n = (int)(sizeof(file_items) / sizeof(file_items[0]));
		return file_items;
	case MENU_EDIT:
		sprintf(edit_jump_label, "Jump to break [%c]", G.opt.edit_jump_break ? 'x' : ' ');
		edit_items[8] = edit_jump_label;
		*n = (int)(sizeof(edit_items) / sizeof(edit_items[0]));
		return edit_items;
	case MENU_RUN:
		*n = (int)(sizeof(run_items) / sizeof(run_items[0]));
		return run_items;
	case MENU_THEME:
	{
		static const char *names[ED_THEME_N + 1];
		static int ready;
		int i;
		if (!ready)
		{
			names[0] = "System";
			for (i = 0; i < ED_THEME_N; i++)
				names[i + 1] = k_themes[i].name;
			ready = 1;
		}
		*n = ED_THEME_N + 1;
		return names;
	}
	default:
		*n = (int)(sizeof(help_items) / sizeof(help_items[0]));
		return help_items;
	}
}

static const char *menu_hots(int menu)
{
	switch (menu)
	{
	case MENU_FILE:
		return file_hots;
	case MENU_EDIT:
		return edit_hots;
	case MENU_RUN:
		return run_hots;
	case MENU_THEME:
		return theme_hots;
	default:
		return help_hots;
	}
}

static int menu_width(int menu)
{
	int n, i, w = 10;
	const char **it = menu_items(menu, &n);
	for (i = 0; i < n; i++)
	{
		int L = (int)strlen(it[i]);
		if (L + 2 > w)
			w = L + 2;
	}
	return w + 2;
}

static void draw_hot_word(int *x, int y, const char *word, char hot, int selected)
{
	int i;
	int fg = selected ? C_SEL_FG : C_MENU_FG;
	int bg = selected ? C_SEL_BG : C_MENU_BG;
	for (i = 0; word[i]; i++)
	{
		int c_fg = fg;
		if ((word[i] == hot || word[i] == hot + 32 || word[i] == hot - 32) &&
		    (i == 0 || hot == word[i]))
			c_fg = C_HOT;
		tui_put(*x, y, (unsigned char)word[i], c_fg, bg);
		(*x)++;
	}
}

static void draw_menu_bar(void)
{
	int i, x = 0;
	tui_put(x++, ROW_MENU, ' ', C_MENU_FG, C_MENU_BG);
	for (i = 0; i < MENU_COUNT; i++)
	{
		int sel = G.ed.menu_open && G.ed.menu == i;
		menu_x[i] = x;
		draw_hot_word(&x, ROW_MENU, menu_name[i], menu_hot[i], sel);
		tui_put(x++, ROW_MENU, ' ', C_MENU_FG, C_MENU_BG);
	}
	if (x < COLS)
		tui_pad(x, ROW_MENU, "", COLS - x, C_MENU_FG, C_MENU_BG);
}

static void draw_tabs(void)
{
	int i, x = 0;
	for (i = 0; i < G.ed.ntabs && x < COLS; i++)
	{
		const char *name = tab_label(i);
		int fg = (i == G.ed.cur) ? C_TABCUR_FG : C_TAB_FG;
		int bg = (i == G.ed.cur) ? C_TABCUR_BG : C_TAB_BG;
		char lab[20];
		int n;
		fit_name(lab, 16, name);
		n = (int)strlen(lab);
		if (x + n + 3 > COLS)
			break;
		tui_put(x++, ROW_TABS, ' ', fg, bg);
		tui_puts(x, ROW_TABS, lab, fg, bg);
		x += n;
		tui_put(x++, ROW_TABS, G.ed.tab[i].dirty ? '*' : ' ', fg, bg);
		tui_put(x++, ROW_TABS, ' ', fg, bg);
	}
	if (x < COLS)
		tui_pad(x, ROW_TABS, "", COLS - x, C_TAB_FG, C_TAB_BG);
}

static void draw_border_row(int row, int top)
{
	mmb_ed_tab *t = cur_tab();
	const char *title;
	char titled[40];
	int n, left, i;
	tui_hline(0, row, COLS, TUI_TL, TUI_H, TUI_TR, C_BRD_FG, C_BRD_BG);
	if (!top)
	{
		int r = 1, c = 1;
		char loc[24];
		char *p;
		if (t)
			pos_to_rowcol(t->cx, &r, &c);
		p = loc;
		p = put_uint(p, r + 1);
		*p++ = ':';
		p = put_uint(p, c + 1);
		*p = 0;
		tui_put(0, row, TUI_BL, C_BRD_FG, C_BRD_BG);
		tui_puts(1, row, loc, C_BRD_FG, C_BRD_BG);
		tui_put(COLS - 1, row, TUI_BR, C_BRD_FG, C_BRD_BG);
		return;
	}
	title = t ? tab_label(G.ed.cur) : "UNTITLED";
	titled[0] = ' ';
	n = (int)strlen(title);
	if (n > 24)
		n = 24;
	for (i = 0; i < n; i++)
		titled[i + 1] = title[i];
	titled[n + 1] = ' ';
	titled[n + 2] = 0;
	n += 2;
	left = (COLS - 2 - n) / 2;
	if (left < 1)
		left = 1;
	tui_puts(1 + left, row, titled, C_BRD_FG, C_BRD_BG);
}

static int line_is_comment(const char *s, int n)
{
	int i = 0;
	while (i < n && (s[i] == ' ' || s[i] == '\t'))
		i++;
	while (i < n && s[i] >= '0' && s[i] <= '9')
		i++;
	while (i < n && (s[i] == ' ' || s[i] == '\t'))
		i++;
	if (i < n && s[i] == '\'')
		return 1;
	if (i + 2 < n)
	{
		char a = s[i], b = s[i + 1], c = s[i + 2];
		if (a >= 'a' && a <= 'z') a = (char)(a - 32);
		if (b >= 'a' && b <= 'z') b = (char)(b - 32);
		if (c >= 'a' && c <= 'z') c = (char)(c - 32);
		if (a == 'R' && b == 'E' && c == 'M' &&
		    (i + 3 >= n || s[i + 3] == ' ' || s[i + 3] == '\t'))
			return 1;
	}
	return 0;
}

static void draw_text_line(int x, int y, const char *s, int n, int col0,
			   int buf_off, int hl)
{
	int i, vis = 0, shown = 0, in_str = 0, in_cmt;
	int pad_mark;
	in_cmt = hl && line_is_comment(s, n);
	for (i = 0; i < n && shown < TEXT_COLS; i++)
	{
		char ch = s[i];
		int fg, bg, k, w, marked;
		if (hl && !in_cmt && !in_str && ch == '\'')
			in_cmt = 1;
		if (hl && !in_cmt && !in_str && ch == '"')
			in_str = 1;
		else if (hl && in_str && ch == '"')
			in_str = 2;
		marked = in_sel(buf_off + i);
		if (marked)
		{
			fg = C_MARK_FG;
			bg = C_MARK_BG;
		}
		else if (in_cmt)
		{
			fg = C_CMT_FG;
			bg = C_EDIT_BG;
		}
		else if (in_str)
		{
			fg = C_STR_FG;
			bg = C_EDIT_BG;
		}
		else if (hl && ch >= '0' && ch <= '9')
		{
			fg = C_NUM_FG;
			bg = C_EDIT_BG;
		}
		else
		{
			fg = C_EDIT_FG;
			bg = C_EDIT_BG;
		}
		if ((unsigned char)ch < 32 && ch != '\t')
			continue;
		w = ch_cols(ch);
		for (k = 0; k < w && shown < TEXT_COLS; k++)
		{
			if (vis >= col0)
			{
				char out = (ch == '\t') ? ' ' : ch;
				tui_put(x + shown, y, (unsigned char)out, fg, bg);
				shown++;
			}
			vis++;
		}
		if (in_str == 2)
			in_str = 0;
	}
	pad_mark = in_sel(buf_off + n);
	if (shown < TEXT_COLS)
		tui_pad(x + shown, y, "", TEXT_COLS - shown,
			pad_mark ? C_MARK_FG : C_EDIT_FG,
			pad_mark ? C_MARK_BG : C_EDIT_BG);
}

static void draw_empty_text_row(int y)
{
	tui_put(0, y, TUI_V, C_BRD_FG, C_BRD_BG);
	tui_pad(1, y, "", TEXT_COLS, C_EDIT_FG, C_EDIT_BG);
	tui_put(COLS - 1, y, TUI_V, C_BRD_FG, C_BRD_BG);
}

static void draw_editor_body(void)
{
	mmb_ed_tab *t = cur_tab();
	int vis, i, pos, row, hl;
	if (!t)
	{
		for (vis = 0; vis < TEXT_ROWS; vis++)
			draw_empty_text_row(ROW_TEXT + vis);
		return;
	}
	hl = path_is_basic(t->path);
	pos = 0;
	row = 0;
	while (row < t->row0 && pos < t->len)
	{
		if (t->buf[pos] == '\n')
			row++;
		pos++;
	}
	for (vis = 0; vis < TEXT_ROWS; vis++)
	{
		int start = pos, n = 0;
		int y = ROW_TEXT + vis;
		tui_put(0, y, TUI_V, C_BRD_FG, C_BRD_BG);
		if (pos > t->len)
			pos = t->len;
		while (pos < t->len && t->buf[pos] != '\n')
		{
			n++;
			pos++;
		}
		draw_text_line(1, y, t->buf + start, n, t->col0, start, hl);
		tui_put(COLS - 1, y, TUI_V, C_BRD_FG, C_BRD_BG);
		if (pos < t->len && t->buf[pos] == '\n')
			pos++;
		else if (pos >= t->len && vis + 1 < TEXT_ROWS)
		{
			for (i = vis + 1; i < TEXT_ROWS; i++)
				draw_empty_text_row(ROW_TEXT + i);
			break;
		}
	}
}

static void draw_dropdown(void)
{
	int n, i, w, r0, c0;
	const char **it;
	int fg, bg;
	if (!G.ed.menu_open)
		return;
	it = menu_items(G.ed.menu, &n);
	w = menu_width(G.ed.menu);
	c0 = menu_x[G.ed.menu];
	if (c0 + w + 2 > COLS)
		c0 = COLS - w - 2;
	if (c0 < 0)
		c0 = 0;
	r0 = ROW_TABS;
	tui_hline(c0, r0, w, TUI_TL, TUI_H, TUI_TR, C_DLG_FG, C_DLG_BG);
	tui_pad(c0 + w, r0, "", 2, C_SH_FG, C_SH_BG);
	for (i = 0; i < n; i++)
	{
		fg = (i == G.ed.menu_item) ? C_SEL_FG : C_DLG_FG;
		bg = (i == G.ed.menu_item) ? C_SEL_BG : C_DLG_BG;
		tui_put(c0, r0 + 1 + i, TUI_V, C_DLG_FG, C_DLG_BG);
		tui_put(c0 + 1, r0 + 1 + i, ' ', fg, bg);
		tui_pad(c0 + 2, r0 + 1 + i, it[i], w - 4, fg, bg);
		tui_put(c0 + w - 2, r0 + 1 + i, ' ', fg, bg);
		tui_put(c0 + w - 1, r0 + 1 + i, TUI_V, C_DLG_FG, C_DLG_BG);
		tui_pad(c0 + w, r0 + 1 + i, "", 2, C_SH_FG, C_SH_BG);
	}
	tui_hline(c0, r0 + 1 + n, w, TUI_BL, TUI_H, TUI_BR, C_DLG_FG, C_DLG_BG);
	tui_pad(c0 + w, r0 + 1 + n, "", 2, C_SH_FG, C_SH_BG);
	tui_pad(c0 + 2, r0 + 2 + n, "", w, C_SH_FG, C_SH_BG);
}

static int fd_on(void)
{
	return G.ed.dialog == DLG_OPEN || G.ed.dialog == DLG_SAVEAS;
}

static void fd_copy(char *dst, int n, const char *s)
{
	if (!dst || n <= 0)
		return;
	if (!s)
		s = "";
	strncpy(dst, s, (unsigned)n - 1);
	dst[n - 1] = 0;
}

static int fd_icmp(const char *a, const char *b)
{
	for (;;)
	{
		unsigned char ca = (unsigned char)*a++;
		unsigned char cb = (unsigned char)*b++;
		if (ca >= 'a' && ca <= 'z')
			ca = (unsigned char)(ca - 32);
		if (cb >= 'a' && cb <= 'z')
			cb = (unsigned char)(cb - 32);
		if (ca != cb)
			return (int)ca - (int)cb;
		if (!ca)
			return 0;
	}
}

static int fd_match(const char *name, const char *pat)
{
	const char *n, *p, *star, *match;
	if (!pat || !pat[0] || (pat[0] == '*' && pat[1] == 0))
		return 1;
	n = name;
	p = pat;
	star = 0;
	match = 0;
	while (*n)
	{
		char cn = *n, cp = *p;
		if (cn >= 'a' && cn <= 'z')
			cn = (char)(cn - 32);
		if (cp >= 'a' && cp <= 'z')
			cp = (char)(cp - 32);
		if (cp == '*')
		{
			star = p++;
			match = n;
			continue;
		}
		if (cp == '?' || cn == cp)
		{
			n++;
			p++;
			continue;
		}
		if (star)
		{
			p = star + 1;
			match++;
			n = match;
			continue;
		}
		return 0;
	}
	while (*p == '*')
		p++;
	return *p == 0;
}

static int fd_has_glob(const char *s)
{
	return s && (strchr(s, '*') || strchr(s, '?'));
}

static const char *fd_rchr(const char *s, char ch)
{
	const char *last = 0;
	if (!s)
		return 0;
	for (; *s; s++)
		if (*s == ch)
			last = s;
	return last;
}

static int fd_is_dir(const char *path)
{
	if (!path || !path[0])
		return 0;
	if (!mmb_vfs_exists(path))
		return 0;
	return mmb_vfs_size(path) < 0;
}

static void fd_parent(char *path)
{
	char *slash = 0, *p;
	if (!path[0])
		return;
	if (path[0] && path[1] == ':' && path[2] == 0)
	{
		path[2] = '/';
		path[3] = 0;
		return;
	}
	for (p = path + 2; *p; p++)
		if (*p == '/')
			slash = p;
	if (!slash || slash <= path + 2)
	{
		if (path[0] && path[1] == ':')
		{
			path[2] = '/';
			path[3] = 0;
		}
		return;
	}
	*slash = 0;
}

static void fd_join(char *dst, int n, const char *dir, const char *name)
{
	int last;
	fd_copy(dst, n, dir);
	if (!name || !name[0])
		return;
	last = dst[0] ? (int)(unsigned char)dst[strlen(dst) - 1] : 0;
	if (last && last != '/' && last != ':')
		strncat(dst, "/", (unsigned)n - strlen(dst) - 1);
	else if (last == ':')
		strncat(dst, "/", (unsigned)n - strlen(dst) - 1);
	strncat(dst, name, (unsigned)n - strlen(dst) - 1);
}

static void fd_make_full(char *dst, int n, const char *name)
{
	if (!name || !name[0])
	{
		fd_copy(dst, n, fd_dir);
		return;
	}
	if (name[1] == ':')
	{
		fd_copy(dst, n, name);
		return;
	}
	fd_join(dst, n, fd_dir, name);
}

static void fd_basename(char *out, int n, const char *path)
{
	const char *s = path, *p;
	if (!path)
		path = "";
	for (p = path; *p; p++)
		if (*p == '/' || *p == ':')
			s = p + 1;
	fd_copy(out, n, s);
}

static void fd_dirname(char *out, int n, const char *path)
{
	char tmp[128];
	char *slash;
	fd_copy(tmp, sizeof(tmp), path);
	slash = (char *)fd_rchr(tmp, '/');
	if (!slash)
	{
		out[0] = 0;
		return;
	}
	if (slash <= tmp + 2 && tmp[1] == ':')
	{
		tmp[2] = '/';
		tmp[3] = 0;
		fd_copy(out, n, tmp);
		return;
	}
	*slash = 0;
	if (tmp[0] && tmp[1] == ':' && tmp[2] == 0)
	{
		tmp[2] = '/';
		tmp[3] = 0;
	}
	fd_copy(out, n, tmp);
}

static void fd_add(char arr[][FD_NAME], int *n, const char *s)
{
	int i;
	if (*n >= FD_MAX || !s || !s[0])
		return;
	for (i = 0; i < *n; i++)
		if (mmb_keyword_eq(arr[i], s))
			return;
	strncpy(arr[*n], s, FD_NAME - 1);
	arr[*n][FD_NAME - 1] = 0;
	(*n)++;
}

static void fd_swap(char arr[][FD_NAME], int i, int j)
{
	char t[FD_NAME];
	memcpy(t, arr[i], FD_NAME);
	memcpy(arr[i], arr[j], FD_NAME);
	memcpy(arr[j], t, FD_NAME);
}

static int fd_dir_rank(const char *s)
{
	if (s[0] == '.' && s[1] == '.' && s[2] == 0)
		return 0;
	if (s[0] == '[' && s[1] == '-')
		return 2;
	return 1;
}

static void fd_sort_files(void)
{
	int i, j;
	for (i = 0; i < fd_nfile; i++)
		for (j = i + 1; j < fd_nfile; j++)
			if (fd_icmp(fd_files[j], fd_files[i]) < 0)
				fd_swap(fd_files, i, j);
}

static void fd_sort_dirs(void)
{
	int i, j;
	for (i = 0; i < fd_ndir; i++)
		for (j = i + 1; j < fd_ndir; j++)
		{
			int ra = fd_dir_rank(fd_dirs[i]);
			int rb = fd_dir_rank(fd_dirs[j]);
			if (rb < ra || (rb == ra && fd_icmp(fd_dirs[j], fd_dirs[i]) < 0))
				fd_swap(fd_dirs, i, j);
		}
}

static void fd_scan(void)
{
	char list[2048], drives[256];
	char *s, *nl;
	fd_nfile = 0;
	fd_ndir = 0;
	fd_truncated = 0;
	fd_add(fd_dirs, &fd_ndir, "..");
	list[0] = 0;
	if (mmb_vfs_list(fd_dir, list, sizeof(list), &fd_truncated) != 0)
		list[0] = 0;
	s = list;
	while (*s)
	{
		char name[FD_NAME];
		int n, is_dir = 0;
		nl = s;
		while (*nl && *nl != '\n' && *nl != '\r')
			nl++;
		n = (int)(nl - s);
		if (n >= FD_NAME)
			n = FD_NAME - 1;
		memcpy(name, s, (unsigned)n);
		name[n] = 0;
		if (n > 0 && name[n - 1] == '/')
			is_dir = 1;
		if (name[0] && !(name[0] == '.' && name[1] == 0) &&
		    !(name[0] == '.' && name[1] == '.' &&
		      (name[2] == 0 || name[2] == '/')))
		{
			if (is_dir)
				fd_add(fd_dirs, &fd_ndir, name);
			else if (fd_match(name, ed_fd_mask) ||
				 (mmb_keyword_eq(ed_fd_mask, "*.BAS") && fd_match(name, "*.INC")))
				fd_add(fd_files, &fd_nfile, name);
		}
		s = nl;
		if (*s == '\r')
			s++;
		if (*s == '\n')
			s++;
	}
	drives[0] = 0;
	mmb_vfs_drives(drives, sizeof(drives));
	s = drives;
	while (*s)
	{
		nl = s;
		while (*nl && *nl != '\n' && *nl != '\r')
			nl++;
		if (s[0] && s[1] == ':')
		{
			char spec[8];
			char L = s[0];
			if (L >= 'a' && L <= 'z')
				L = (char)(L - 32);
			spec[0] = '[';
			spec[1] = '-';
			spec[2] = L;
			spec[3] = '-';
			spec[4] = ']';
			spec[5] = 0;
			fd_add(fd_dirs, &fd_ndir, spec);
		}
		s = nl;
		if (*s == '\r')
			s++;
		if (*s == '\n')
			s++;
	}
	fd_sort_files();
	fd_sort_dirs();
	fd_fsel = 0;
	fd_dsel = 0;
	fd_ftop = 0;
	fd_dtop = 0;
}

static void fd_geom(int *c0, int *r0, int *w, int *h)
{
	*w = 62;
	*h = 18;
	if (*w > COLS - 2)
		*w = COLS - 2;
	if (*h > ROWS - 2)
		*h = ROWS - 2;
	*r0 = (ROWS - *h) / 2;
	*c0 = (COLS - *w) / 2;
	if (*r0 < 2)
		*r0 = 2;
	if (*c0 < 0)
		*c0 = 0;
}

static int fd_list_h(void)
{
	int c0, r0, w, h, lh;
	fd_geom(&c0, &r0, &w, &h);
	lh = h - 8;
	return lh < 4 ? 4 : lh;
}

static void fd_clamp(void)
{
	int lh = fd_list_h();
	if (fd_nfile <= 0)
	{
		fd_fsel = 0;
		fd_ftop = 0;
	}
	else
	{
		if (fd_fsel < 0)
			fd_fsel = 0;
		if (fd_fsel >= fd_nfile)
			fd_fsel = fd_nfile - 1;
		if (fd_fsel < fd_ftop)
			fd_ftop = fd_fsel;
		if (fd_fsel >= fd_ftop + lh)
			fd_ftop = fd_fsel - lh + 1;
		if (fd_ftop < 0)
			fd_ftop = 0;
	}
	if (fd_ndir <= 0)
	{
		fd_dsel = 0;
		fd_dtop = 0;
	}
	else
	{
		if (fd_dsel < 0)
			fd_dsel = 0;
		if (fd_dsel >= fd_ndir)
			fd_dsel = fd_ndir - 1;
		if (fd_dsel < fd_dtop)
			fd_dtop = fd_dsel;
		if (fd_dsel >= fd_dtop + lh)
			fd_dtop = fd_dsel - lh + 1;
		if (fd_dtop < 0)
			fd_dtop = 0;
	}
}

static void fd_copy_file_to_name(void)
{
	if (fd_fsel < 0 || fd_fsel >= fd_nfile)
		return;
	fd_copy(G.ed.dlg, sizeof(G.ed.dlg), fd_files[fd_fsel]);
	G.ed.dlglen = (int)strlen(G.ed.dlg);
}

static void fd_clear_name(void)
{
	G.ed.dlg[0] = 0;
	G.ed.dlglen = 0;
}

static void fd_set_dir(const char *path)
{
	char resolved[128];
	if (mmb_vfs_resolve(path, resolved, sizeof(resolved)) == 0)
		fd_copy(fd_dir, sizeof(fd_dir), resolved);
	else
		fd_copy(fd_dir, sizeof(fd_dir), path);
	fd_scan();
	fd_clamp();
}

static void fd_after_dir_nav(int from_lists)
{
	if (from_lists && fd_nfile > 0)
	{
		fd_focus = FD_FOCUS_FILE;
		fd_copy_file_to_name();
	}
	else
	{
		if (from_lists)
			fd_focus = FD_FOCUS_DIR;
		fd_clear_name();
	}
}

static void fd_enter_listed(const char *name, int from_lists)
{
	char full[128], tmp[FD_NAME];
	int n;
	if (!name || !name[0])
		return;
	if (name[0] == '[' && name[1] == '-' && name[3] == '-' && name[4] == ']')
	{
		tmp[0] = name[2];
		tmp[1] = ':';
		tmp[2] = '/';
		tmp[3] = 0;
		fd_set_dir(tmp);
		fd_after_dir_nav(from_lists);
		return;
	}
	if (name[0] == '.' && name[1] == '.' && name[2] == 0)
	{
		fd_copy(full, sizeof(full), fd_dir);
		fd_parent(full);
		fd_set_dir(full);
		fd_after_dir_nav(from_lists);
		return;
	}
	fd_copy(tmp, sizeof(tmp), name);
	n = (int)strlen(tmp);
	if (n > 0 && tmp[n - 1] == '/')
		tmp[n - 1] = 0;
	fd_join(full, sizeof(full), fd_dir, tmp);
	fd_set_dir(full);
	fd_after_dir_nav(from_lists);
}

static void fd_submit_path(const char *path)
{
	char full[128];
	fd_copy(full, sizeof(full), path);
	if (G.ed.dialog == DLG_OPEN)
	{
		if (full[0] && add_or_switch(full) < 0)
			set_status("Open failed");
		close_ui();
		tui_invalidate();
		return;
	}
	if (G.ed.dialog == DLG_SAVEAS)
	{
		mmb_ed_tab *t = cur_tab();
		int p = confirm_pending;
		if (t && full[0])
		{
			canon_ed_path(full, t->path, sizeof(t->path));
			save_tab();
		}
		close_ui();
		if (p)
		{
			confirm_pending = p;
			finish_pending();
		}
	}
}

static void fd_apply_glob(const char *spec)
{
	const char *slash = fd_rchr(spec, '/');
	char dirpart[128];
	if (slash)
	{
		int n = (int)(slash - spec);
		if (n >= (int)sizeof(dirpart))
			n = (int)sizeof(dirpart) - 1;
		memcpy(dirpart, spec, (unsigned)n);
		dirpart[n] = 0;
		if (dirpart[0] && dirpart[1] == ':' && dirpart[2] == 0)
		{
			dirpart[2] = '/';
			dirpart[3] = 0;
		}
		if (dirpart[0])
			fd_set_dir(dirpart);
		else
			fd_scan();
		fd_copy(ed_fd_mask, sizeof(ed_fd_mask), slash + 1);
		fd_scan();
		fd_clamp();
		return;
	}
	if (spec[0] && spec[1] == ':')
	{
		dirpart[0] = spec[0];
		dirpart[1] = ':';
		dirpart[2] = '/';
		dirpart[3] = 0;
		fd_set_dir(dirpart);
		fd_copy(ed_fd_mask, sizeof(ed_fd_mask), spec + 2);
		fd_scan();
		fd_clamp();
		return;
	}
	fd_copy(ed_fd_mask, sizeof(ed_fd_mask), spec);
	fd_scan();
	fd_clamp();
}

static void fd_enter_key(void)
{
	char full[128];
	if (fd_focus == FD_FOCUS_DIR)
	{
		if (fd_dsel >= 0 && fd_dsel < fd_ndir)
			fd_enter_listed(fd_dirs[fd_dsel], 1);
		return;
	}
	if (fd_focus == FD_FOCUS_FILE)
	{
		if (fd_fsel >= 0 && fd_fsel < fd_nfile)
		{
			fd_make_full(full, sizeof(full), fd_files[fd_fsel]);
			fd_submit_path(full);
		}
		return;
	}
	if (!G.ed.dlg[0])
	{
		if (fd_nfile > 0 && fd_fsel >= 0 && fd_fsel < fd_nfile)
		{
			fd_make_full(full, sizeof(full), fd_files[fd_fsel]);
			fd_submit_path(full);
		}
		return;
	}
	if (fd_has_glob(G.ed.dlg))
	{
		fd_apply_glob(G.ed.dlg);
		fd_clear_name();
		return;
	}
	fd_make_full(full, sizeof(full), G.ed.dlg);
	if (fd_is_dir(full))
	{
		fd_set_dir(full);
		fd_clear_name();
		fd_focus = FD_FOCUS_NAME;
		return;
	}
	fd_submit_path(full);
}

static void fd_tab(void)
{
	if (fd_focus == FD_FOCUS_NAME)
		fd_focus = fd_nfile ? FD_FOCUS_FILE : FD_FOCUS_DIR;
	else if (fd_focus == FD_FOCUS_FILE)
		fd_focus = fd_ndir ? FD_FOCUS_DIR : FD_FOCUS_NAME;
	else
		fd_focus = FD_FOCUS_NAME;
	if (fd_focus == FD_FOCUS_FILE)
		fd_copy_file_to_name();
}

static void fd_tab_back(void)
{
	if (fd_focus == FD_FOCUS_NAME)
		fd_focus = fd_ndir ? FD_FOCUS_DIR : (fd_nfile ? FD_FOCUS_FILE : FD_FOCUS_NAME);
	else if (fd_focus == FD_FOCUS_DIR)
		fd_focus = fd_nfile ? FD_FOCUS_FILE : FD_FOCUS_NAME;
	else
		fd_focus = FD_FOCUS_NAME;
	if (fd_focus == FD_FOCUS_FILE)
		fd_copy_file_to_name();
}

static void fd_move_sel(int *sel, int n, int delta)
{
	if (n <= 0)
		return;
	*sel += delta;
	if (*sel < 0)
		*sel = 0;
	if (*sel >= n)
		*sel = n - 1;
}

static int fd_arrow(int kind)
{
	int lh = fd_list_h();
	if (kind == 0)
		return 0;
	if (fd_focus == FD_FOCUS_NAME)
	{
		if (kind == 2)
			fd_tab();
		return 1;
	}
	if (kind == 3 && fd_focus == FD_FOCUS_FILE)
	{
		fd_focus = FD_FOCUS_DIR;
		return 1;
	}
	if (kind == 4 && fd_focus == FD_FOCUS_DIR)
	{
		fd_focus = fd_nfile ? FD_FOCUS_FILE : FD_FOCUS_NAME;
		if (fd_focus == FD_FOCUS_FILE)
			fd_copy_file_to_name();
		return 1;
	}
	if (fd_focus == FD_FOCUS_FILE)
	{
		if (kind == 1)
			fd_move_sel(&fd_fsel, fd_nfile, -1);
		else if (kind == 2)
			fd_move_sel(&fd_fsel, fd_nfile, 1);
		else if (kind == 5)
			fd_fsel = 0;
		else if (kind == 6)
			fd_fsel = fd_nfile ? fd_nfile - 1 : 0;
		else if (kind == 9)
			fd_move_sel(&fd_fsel, fd_nfile, -lh);
		else if (kind == 10)
			fd_move_sel(&fd_fsel, fd_nfile, lh);
		fd_clamp();
		fd_copy_file_to_name();
		return 1;
	}
	if (kind == 1)
		fd_move_sel(&fd_dsel, fd_ndir, -1);
	else if (kind == 2)
		fd_move_sel(&fd_dsel, fd_ndir, 1);
	else if (kind == 5)
		fd_dsel = 0;
	else if (kind == 6)
		fd_dsel = fd_ndir ? fd_ndir - 1 : 0;
	else if (kind == 9)
		fd_move_sel(&fd_dsel, fd_ndir, -lh);
	else if (kind == 10)
		fd_move_sel(&fd_dsel, fd_ndir, lh);
	fd_clamp();
	return 1;
}

static void fd_status_line(char *out, int n)
{
	int last;
	fd_copy(out, n, fd_dir);
	last = out[0] ? (int)(unsigned char)out[strlen(out) - 1] : 0;
	if (last && last != '/')
		strncat(out, "/", (unsigned)n - strlen(out) - 1);
	strncat(out, ed_fd_mask, (unsigned)n - strlen(out) - 1);
}

static void draw_dialog(void)
{
	int w = 50, h = 8, r0, c0, i;
	const char *title;
	if (G.ed.dialog == DLG_NONE)
		return;
	if (G.ed.dialog == DLG_PICK)
	{
		draw_picker();
		return;
	}
	if (G.ed.dialog == DLG_CHARS)
	{
		draw_char_picker();
		return;
	}
	if (G.ed.dialog == DLG_CONFIRM)
	{
		static const char *save_btns[3] = { " Save ", " Discard ", " Cancel " };
		static const char *rec_btns[3] = { " Recover ", " Discard ", " Cancel " };
		const char **btns = confirm_recover ? rec_btns : save_btns;
		int bw[3], x, msgx;
		const char *msg = confirm_recover
			? "Recover unsaved changes?"
			: "Save changes to untitled file?";
		w = 46;
		h = 8;
		if (w > COLS - 2)
			w = COLS - 2;
		if (h > ROWS - 2)
			h = ROWS - 2;
		r0 = (ROWS - h) / 2;
		c0 = (COLS - w) / 2;
		if (r0 < 2)
			r0 = 2;
		if (c0 < 0)
			c0 = 0;
		title = confirm_recover ? " Recover " : " Save changes ";
		tui_frame(c0, r0, w, h, C_DLG_FG, C_DLG_BG);
		{
			int left = (w - 2 - (int)strlen(title)) / 2;
			if (left < 1)
				left = 1;
			tui_puts(c0 + 1 + left, r0, title, C_DLG_FG, C_DLG_BG);
		}
		tui_pad(c0 + w, r0, "", 2, C_SH_FG, C_SH_BG);
		for (i = 1; i < h - 1; i++)
		{
			tui_pad(c0 + 1, r0 + i, "", w - 2, C_DLG_FG, C_DLG_BG);
			tui_pad(c0 + w, r0 + i, "", 2, C_SH_FG, C_SH_BG);
		}
		tui_pad(c0 + w, r0 + h - 1, "", 2, C_SH_FG, C_SH_BG);
		tui_pad(c0 + 2, r0 + h, "", w, C_SH_FG, C_SH_BG);
		msgx = (w - 2 - (int)strlen(msg)) / 2;
		if (msgx < 1)
			msgx = 1;
		tui_pad(c0 + 1, r0 + 2, "", w - 2, C_DLG_FG, C_DLG_BG);
		tui_puts(c0 + 1 + msgx, r0 + 2, msg, C_DLG_FG, C_DLG_BG);
		bw[0] = (int)strlen(btns[0]);
		bw[1] = (int)strlen(btns[1]);
		bw[2] = (int)strlen(btns[2]);
		x = c0 + (w - (bw[0] + bw[1] + bw[2] + 4)) / 2;
		if (x < c0 + 2)
			x = c0 + 2;
		for (i = 0; i < 3; i++)
		{
			int fg = (i == confirm_btn) ? C_SEL_FG : C_DLG_FG;
			int bg = (i == confirm_btn) ? C_SEL_BG : C_DLG_BG;
			tui_puts(x, r0 + 4, btns[i], fg, bg);
			x += bw[i] + 2;
		}
		tui_pad(c0 + 2, r0 + h - 2,
			confirm_recover ? "R Recover  D Discard  C Cancel  Esc"
					: "S Save  D Discard  C Cancel  Esc",
			w - 4, C_DLG_FG, C_DLG_BG);
		return;
	}
	if (G.ed.dialog == DLG_HELP)
	{
		w = 48;
		h = 23;
		title = " Help ";
	}
	else if (G.ed.dialog == DLG_OPEN)
	{
		fd_geom(&c0, &r0, &w, &h);
		title = " Open ";
	}
	else
	{
		fd_geom(&c0, &r0, &w, &h);
		title = " Save As ";
	}
	if (G.ed.dialog == DLG_HELP)
	{
		if (w > COLS - 2)
			w = COLS - 2;
		if (h > ROWS - 2)
			h = ROWS - 2;
		r0 = (ROWS - h) / 2;
		c0 = (COLS - w) / 2;
		if (r0 < 2)
			r0 = 2;
		if (c0 < 0)
			c0 = 0;
	}
	tui_frame(c0, r0, w, h, C_DLG_FG, C_DLG_BG);
	{
		int left = (w - 2 - (int)strlen(title)) / 2;
		if (left < 1)
			left = 1;
		tui_puts(c0 + 1 + left, r0, title, C_DLG_FG, C_DLG_BG);
	}
	tui_pad(c0 + w, r0, "", 2, C_SH_FG, C_SH_BG);
	for (i = 1; i < h - 1; i++)
	{
		tui_pad(c0 + 1, r0 + i, "", w - 2, C_DLG_FG, C_DLG_BG);
		tui_pad(c0 + w, r0 + i, "", 2, C_SH_FG, C_SH_BG);
	}
	tui_pad(c0 + w, r0 + h - 1, "", 2, C_SH_FG, C_SH_BG);
	tui_pad(c0 + 2, r0 + h, "", w, C_SH_FG, C_SH_BG);

	if (G.ed.dialog == DLG_HELP)
	{
		static const char *lines[] = {
			"Alt+F  File menu     Alt+E  Edit",
			"Alt+R  Run menu      Alt+T  Theme",
			"Alt+H  Help          Esc    close",
			"F1     Keyword HELP  F2     Save",
			"F3     Open          F4     #include",
			"F9     Run           Alt+X  Quit",
			"Alt+F N New file    ^W     Close tab",
			"Untitled close/quit: Save/Discard/Cancel",
			"Alt+Left/Right tabs (no wrap)",
			"^F     Find             ^H     Replace",
			"^O     Outline          ^S     Save",
			"^Z     Undo             ^Y     Redo",
			"Shift+Arrows select  Del    erase sel",
			"^Ins copy  Shift+Del cut  Shift+Ins paste",
			"Tab    4 spaces      Alt+1..9 file tab",
			"Arrows move          Enter  activate",
			"Open/Save: Name, Files, Directories",
			"     Tab/Shift+Tab  Enter file/folder",
			"^R/F9  Run; press a key to return",
			"     Enter or Esc closes this box",
		};
		int L = (int)(sizeof(lines) / sizeof(lines[0]));
		for (i = 0; i < L && r0 + 2 + i < r0 + h - 1; i++)
			tui_pad(c0 + 2, r0 + 2 + i, lines[i], w - 4, C_DLG_FG, C_DLG_BG);
	}
	else
	{
		int inner = w - 4;
		int fw = inner * 3 / 5;
		int dw;
		int fx = c0 + 2;
		int dx, ly, lh, nfg, nbg, ffg, fbg, dfg, dbg;
		char st[160];
		if (fw < 18)
			fw = 18;
		dw = inner - fw - 1;
		if (dw < 12)
		{
			dw = 12;
			fw = inner - dw - 1;
		}
		dx = fx + fw + 1;
		ly = r0 + 4;
		lh = fd_list_h();
		nfg = (fd_focus == FD_FOCUS_NAME) ? C_SEL_FG : C_DLG_FG;
		nbg = (fd_focus == FD_FOCUS_NAME) ? C_SEL_BG : C_LIST_BG;
		ffg = (fd_focus == FD_FOCUS_FILE) ? C_SEL_FG : C_DLG_FG;
		fbg = (fd_focus == FD_FOCUS_FILE) ? C_SEL_BG : C_DLG_BG;
		dfg = (fd_focus == FD_FOCUS_DIR) ? C_SEL_FG : C_DLG_FG;
		dbg = (fd_focus == FD_FOCUS_DIR) ? C_SEL_BG : C_DLG_BG;
		tui_pad(c0 + 2, r0 + 1, "Name", w - 4, C_DLG_FG, C_DLG_BG);
		tui_pad(c0 + 2, r0 + 2, G.ed.dlg, w - 4, nfg, nbg);
		tui_pad(fx, r0 + 3, "Files", fw, ffg, fbg);
		tui_pad(dx, r0 + 3, "Directories", dw, dfg, dbg);
		for (i = 0; i < lh && ly + i < r0 + h - 3; i++)
		{
			int fi = fd_ftop + i;
			int di = fd_dtop + i;
			int sfg, sbg;
			const char *fn = (fi >= 0 && fi < fd_nfile) ? fd_files[fi] : "";
			sfg = C_DLG_FG;
			sbg = C_DLG_BG;
			if (fi == fd_fsel && fd_nfile > 0)
			{
				sfg = (fd_focus == FD_FOCUS_FILE) ? C_SEL_FG : C_DLG_FG;
				sbg = (fd_focus == FD_FOCUS_FILE) ? C_SEL_BG : C_LIST_BG;
			}
			tui_pad(fx, ly + i, fn, fw, sfg, sbg);
			fn = (di >= 0 && di < fd_ndir) ? fd_dirs[di] : "";
			sfg = C_DLG_FG;
			sbg = C_DLG_BG;
			if (di == fd_dsel && fd_ndir > 0)
			{
				sfg = (fd_focus == FD_FOCUS_DIR) ? C_SEL_FG : C_DLG_FG;
				sbg = (fd_focus == FD_FOCUS_DIR) ? C_SEL_BG : C_LIST_BG;
			}
			tui_pad(dx, ly + i, fn, dw, sfg, sbg);
		}
		fd_status_line(st, sizeof(st));
		if (fd_truncated)
			strncat(st, "  ... more", sizeof(st) - strlen(st) - 1);
		tui_pad(c0 + 2, r0 + h - 3, st, w - 4, C_DLG_FG, C_DLG_BG);
		tui_pad(c0 + 2, r0 + h - 2, "Tab/Shift+Tab  Enter=OK  Esc=Cancel", w - 4, C_DLG_FG, C_DLG_BG);
	}
}

static void draw_fkey(int *x, int y, const char *key, const char *lab)
{
	tui_puts(*x, y, key, C_HOT, C_MENU_BG);
	*x += (int)strlen(key);
	tui_puts(*x, y, lab, C_MENU_FG, C_MENU_BG);
	*x += (int)strlen(lab);
}

static void draw_status(void)
{
	int row, col, x = 0;
	char right[48];
	char *p;
	int rightn;
	mmb_ed_tab *t = cur_tab();
	if (find_active)
	{
		find_draw_status();
		return;
	}
	if (errbar_active)
	{
		errbar_draw();
		return;
	}
	draw_fkey(&x, ROW_STAT, "F1", " Help ");
	draw_fkey(&x, ROW_STAT, "F2", " Save ");
	draw_fkey(&x, ROW_STAT, "F3", " Open ");
	draw_fkey(&x, ROW_STAT, "F9", " Run ");
	draw_fkey(&x, ROW_STAT, "Alt+X", " Quit");
	if (G.ed.status[0])
	{
		tui_puts(x, ROW_STAT, " + ", C_MENU_FG, C_MENU_BG);
		x += 3;
		tui_pad(x, ROW_STAT, G.ed.status, 18, C_MENU_FG, C_MENU_BG);
		x += 18;
	}
	row = 1;
	col = 1;
	if (t)
		pos_to_rowcol(t->cx, &row, &col);
	p = right;
	*p++ = (t && t->dirty) ? '*' : ' ';
	*p++ = ' ';
	{
		const char *name = t ? tab_label(G.ed.cur) : "";
		char lab[20];
		int k, n;
		fit_name(lab, 16, name);
		n = (int)strlen(lab);
		for (k = 0; k < n; k++)
			*p++ = lab[k];
	}
	*p++ = ' ';
	p = put_uint(p, row + 1);
	*p++ = ':';
	p = put_uint(p, col + 1);
	*p = 0;
	rightn = (int)strlen(right);
	if (x + rightn < COLS)
	{
		tui_pad(x, ROW_STAT, "", COLS - x - rightn, C_MENU_FG, C_MENU_BG);
		x = COLS - rightn;
	}
	tui_puts(x, ROW_STAT, right, C_MENU_FG, C_MENU_BG);
}

static void place_cursor(void)
{
	if (find_active)
	{
		int col;
		if (find_confirm)
		{
			tui_cursor(-1, -1, 0);
			return;
		}
		if (find_replace && find_field == 1 && COLS > FIND_REPL_TX + 2)
			col = FIND_REPL_TX + (find_repllen > FIND_DISP ? FIND_DISP : find_repllen);
		else
			col = 6 + (find_qlen > FIND_DISP ? FIND_DISP : find_qlen);
		if (col > COLS - 1)
			col = COLS - 1;
		tui_cursor(col, ROW_STAT, 1);
		return;
	}
	if (G.ed.dialog == DLG_PICK)
	{
		int w, h, r0, c0;
		int col = G.ed.dlglen;
		pick_geom(&w, &h, &r0, &c0);
		if (col > w - 4)
			col = w - 4;
		tui_cursor(c0 + 2 + col, r0 + 2, 1);
		return;
	}
	if (G.ed.dialog == DLG_CHARS)
	{
		tui_cursor(-1, -1, 0);
		return;
	}
	if (fd_on())
	{
		int w, h, r0, c0, col;
		if (fd_focus != FD_FOCUS_NAME)
		{
			tui_cursor(-1, -1, 0);
			return;
		}
		fd_geom(&c0, &r0, &w, &h);
		col = G.ed.dlglen;
		if (col > w - 4)
			col = w - 4;
		tui_cursor(c0 + 2 + col, r0 + 2, 1);
		return;
	}
	if (G.ed.dialog || G.ed.menu_open)
	{
		tui_cursor(-1, -1, 0);
		return;
	}
	{
		mmb_ed_tab *t = cur_tab();
		int row = 0, col = 0, sr, sc;
		if (t)
			pos_to_rowcol(t->cx, &row, &col);
		sr = ROW_TEXT + (t ? row - t->row0 : 0);
		sc = 1 + (t ? col - t->col0 : 0);
		if (sr < ROW_TEXT)
			sr = ROW_TEXT;
		if (sr > ROW_BBOT - 1)
			sr = ROW_BBOT - 1;
		if (sc < 1)
			sc = 1;
		if (sc > COLS - 2)
			sc = COLS - 2;
		tui_cursor(sc, sr, 1);
	}
}

static void redraw(void)
{
	G.outn = 0;
	G.out[0] = 0;
	ensure_visible();
	tui_begin();
	tui_set_palette(th()->pal);
	tui_clear(C_EDIT_FG, C_EDIT_BG);
	draw_menu_bar();
	draw_tabs();
	draw_border_row(ROW_BTOP, 1);
	draw_editor_body();
	draw_border_row(ROW_BBOT, 0);
	draw_status();
	if (G.ed.menu_open)
		draw_dropdown();
	if (G.ed.dialog)
		draw_dialog();
	place_cursor();
	tui_flush();
}


/* Crash-resume sidecar: <path>.rec next to the file.  It is refreshed while
 * the buffer is dirty and removed on an explicit save; a surviving sidecar
 * that differs from the file triggers the recover prompt on next launch. */
#define ED_REC_SUFFIX ".rec"

static void ed_rec_path(const char *path, char *out, int outsz)
{
	int n;
	out[0] = 0;
	if (!path || !path[0] || outsz < 2)
		return;
	strncpy(out, path, (unsigned)outsz - 1);
	out[outsz - 1] = 0;
	n = (int)strlen(out);
	strncat(out, ED_REC_SUFFIX, (unsigned)outsz - (unsigned)n - 1);
}

static void ed_rec_kill(const char *path)
{
	char rec[160];
	ed_rec_path(path, rec, sizeof(rec));
	if (rec[0])
		mmb_vfs_kill(rec);
}

static unsigned ed_sig(const mmb_ed_tab *t)
{
	unsigned h = 2166136261u;
	int i;
	for (i = 0; i < t->len; i++)
	{
		h ^= (unsigned char)t->buf[i];
		h *= 16777619u;
	}
	h ^= (unsigned)t->len;
	return h;
}

static void ed_rec_write(const mmb_ed_tab *t)
{
	char rec[160];
	if (!t || !t->used || !t->path[0] || !t->dirty)
		return;
	ed_rec_path(t->path, rec, sizeof(rec));
	mmb_vfs_write(rec, t->buf, (unsigned)t->len, 0);
}

static int save_tab_at(mmb_ed_tab *t)
{
	if (!t || !t->path[0])
		return 0;
	if (mmb_vfs_write(t->path, t->buf, (unsigned)t->len, 0) != 0)
	{
		set_status("Save failed");
		return 0;
	}
	t->dirty = 0;
	t->hist.saved = t->hist.cur;
	strncpy(G.current_prog, t->path, sizeof(G.current_prog) - 1);
	return 1;
}

static int save_tab(void)
{
	mmb_ed_tab *t = cur_tab();
	if (!t)
		return 0;
	if (!t->path[0])
	{
		open_dialog(DLG_SAVEAS);
		return 0;
	}
	if (!save_tab_at(t))
		return 0;
	ed_rec_kill(t->path);
	set_status("Saved");
	return 1;
}

static void open_confirm(int pending)
{
	confirm_pending = pending;
	confirm_btn = 0;
	G.ed.menu_open = 0;
	G.ed.dialog = DLG_CONFIRM;
}

static int save_or_confirm(int pending)
{
	mmb_ed_tab *t = cur_tab();
	if (!t || !t->dirty)
		return 1;
	if (!t->path[0])
	{
		open_confirm(pending);
		return 0;
	}
	return save_tab();
}

static void editor_leave_now(void)
{
	tui_end();
	G.ed.active = 0;
	G.ed.wait_continue = 0;
	G.ed.menu_open = 0;
	G.ed.dialog = 0;
	confirm_pending = PEND_NONE;
}

static void editor_leave(void)
{
	if (!save_or_confirm(PEND_QUIT))
		return;
	editor_leave_now();
}

static void close_tab_now(void)
{
	int i;
	if (G.ed.ntabs <= 1)
	{
		editor_leave_now();
		return;
	}
	/* The closed tab's heap buffer would be leaked by the struct move, so
	 * drop it first (#1303). */
	ed_buf_free(&G.ed.tab[G.ed.cur]);
	for (i = G.ed.cur; i < G.ed.ntabs - 1; i++)
		G.ed.tab[i] = G.ed.tab[i + 1];
	G.ed.ntabs--;
	memset(&G.ed.tab[G.ed.ntabs], 0, sizeof(G.ed.tab[0]));
	if (G.ed.cur >= G.ed.ntabs)
		G.ed.cur = G.ed.ntabs - 1;
}

static void finish_pending(void)
{
	int p = confirm_pending;
	confirm_pending = PEND_NONE;
	if (p == PEND_CLOSE)
		close_tab_now();
	else if (p == PEND_QUIT)
		editor_leave_now();
}

static void confirm_save(void)
{
	mmb_ed_tab *t = cur_tab();
	int p = confirm_pending;
	G.ed.dialog = DLG_NONE;
	if (!t)
	{
		confirm_pending = PEND_NONE;
		return;
	}
	if (!t->path[0])
	{
		open_dialog(DLG_SAVEAS);
		confirm_pending = p;
		return;
	}
	if (save_tab())
		finish_pending();
}

static void confirm_discard(void)
{
	mmb_ed_tab *t = cur_tab();
	if (t)
		t->dirty = 0;
	G.ed.dialog = DLG_NONE;
	finish_pending();
}

static void confirm_cancel(void)
{
	confirm_pending = PEND_NONE;
	G.ed.dialog = DLG_NONE;
}

/* Load a surviving recovery sidecar into its tab (does not touch the real
 * file: the user still has to save). */
static void recover_apply(void)
{
	mmb_ed_tab *t = (recover_tab >= 0 && recover_tab < G.ed.ntabs)
				? &G.ed.tab[recover_tab] : cur_tab();
	unsigned got = 0;
	int sz;
	if (!t || !recover_sidecar[0])
	{
		confirm_recover = 0;
		G.ed.dialog = DLG_NONE;
		return;
	}
	sz = mmb_vfs_size(recover_sidecar);
	if (sz >= 0 && ed_buf_ensure(t, sz + 2) &&
	    mmb_vfs_read(recover_sidecar, t->buf, (unsigned)sz + 1, &got) == 0)
	{
		hist_reset(t);
		t->len = mmb_normalize_newlines(t->buf, (int)got);
		t->buf[t->len] = 0;
		t->cx = 0;
		t->cy = 0;
		t->row0 = 0;
		t->col0 = 0;
		t->hist.saved = -1;
		t->dirty = 1;
		set_status("Recovered");
	}
	else if (sz >= 0)
		set_status("Out of memory");
	confirm_recover = 0;
	G.ed.dialog = DLG_NONE;
}

static void recover_discard(void)
{
	if (recover_sidecar[0])
		mmb_vfs_kill(recover_sidecar);
	confirm_recover = 0;
	G.ed.dialog = DLG_NONE;
}

static void recover_cancel(void)
{
	confirm_recover = 0;
	G.ed.dialog = DLG_NONE;
}

/* Recovery-compare scratch buffer (#1303). Growable; freed on a warm reset. */
static char *s_recovery_tmp;
static int s_recovery_tmp_cap;

/* Called after a tab is loaded: if a recovery sidecar survives and differs
 * from the file, ask before replacing the buffer. */
static void ed_recovery_check(int idx)
{
	char rec[160];
	mmb_ed_tab *t;
	unsigned got = 0;
	int sz;

	if (idx < 0 || idx >= G.ed.ntabs)
		return;
	t = &G.ed.tab[idx];
	if (!t->used || !t->path[0])
		return;
	ed_rec_path(t->path, rec, sizeof(rec));
	if (!mmb_vfs_exists(rec))
		return;
	sz = mmb_vfs_size(rec);
	if (sz < 0)
		return;
	{
		int cap = s_recovery_tmp_cap > 0 ? s_recovery_tmp_cap : MMB_ED_BUF;
		if (sz + 1 > s_recovery_tmp_cap)
		{
			char *nt;
			while (cap < sz + 1)
				cap *= 2;
			nt = (char *)G.plat->alloc((unsigned)cap);
			if (!nt)
				return;
			if (s_recovery_tmp)
				G.plat->free(s_recovery_tmp);
			s_recovery_tmp = nt;
			s_recovery_tmp_cap = cap;
		}
	}
	if (mmb_vfs_read(rec, s_recovery_tmp, (unsigned)sz, &got) == 0)
	{
		if ((int)got == t->len && memcmp(s_recovery_tmp, t->buf, (unsigned)t->len) == 0)
		{
			mmb_vfs_kill(rec);
			return;
		}
	}
	confirm_recover = 1;
	recover_tab = idx;
	strncpy(recover_sidecar, rec, sizeof(recover_sidecar) - 1);
	recover_sidecar[sizeof(recover_sidecar) - 1] = 0;
	G.ed.menu_open = 0;
	confirm_pending = PEND_NONE;
	confirm_btn = 0;
	G.ed.dialog = DLG_CONFIRM;
}

static void confirm_activate(void)
{
	if (confirm_recover)
	{
		if (confirm_btn == 0)
			recover_apply();
		else if (confirm_btn == 1)
			recover_discard();
		else
			recover_cancel();
		return;
	}
	if (confirm_btn == 0)
		confirm_save();
	else if (confirm_btn == 1)
		confirm_discard();
	else
		confirm_cancel();
}

static void editor_restore_gfx(void)
{
	if (G.ed.saved_mode != G.gfx.mode || G.ed.saved_bits != G.gfx.bits)
		mmb_gfx_set_mode(G.ed.saved_mode, G.ed.saved_bits);
	/* PAGE WRITE/DISPLAY, page-1 overlay, and sprites stay as the program
	 * left them. Presenting that (or flipping to it) leaves a black HDMI
	 * plane the TUI cannot recover. CMM2 Ctrl-C also homes PAGE WRITE. */
	mmb_gfx_reset_console(1);
}

/* Complete an editor-launched RUN: show the error bar and re-enter the editor
 * on failure, else wait for a key. Shared by the synchronous path and by a run
 * that a virtual-console switch parked and later resumed (#1012). */
static void editor_run_finished(void)
{
	G.ed.run_pending = 0;
	if (G.err[0])
	{
		errbar_set(G.err);
		editor_resume();
		return;
	}
	if (G.outn && G.out[G.outn - 1] != '\n' && G.out[G.outn - 1] != '\r')
		mmb_out("\n");
	mmb_out("Press any key to continue");
	G.ed.wait_continue = 1;
}

static void editor_run(void)
{
	mmb_ed_tab *entry = find_main_tab();
	char entry_path[160];
	char cmd[176];
	int i;

	if (entry)
	{
		strncpy(entry_path, entry->path, sizeof(entry_path) - 1);
		entry_path[sizeof(entry_path) - 1] = 0;
	}
	else
	{
		char cwd_main[160];
		if (mmb_vfs_resolve("MAIN.BAS", cwd_main, sizeof(cwd_main)) == 0 &&
		    mmb_vfs_exists(cwd_main))
		{
			strncpy(entry_path, cwd_main, sizeof(entry_path) - 1);
			entry_path[sizeof(entry_path) - 1] = 0;
		}
		else
		{
			entry = cur_tab();
			if (!entry)
				return;
			if (!entry->path[0])
			{
				save_tab();
				return;
			}
			strncpy(entry_path, entry->path, sizeof(entry_path) - 1);
			entry_path[sizeof(entry_path) - 1] = 0;
		}
	}
	/* Persist dirty files so Run uses the current content. Untitled
	 * buffers have no path and are skipped rather than prompting. */
	if (entry && entry->dirty && !save_tab_at(entry))
		return;
	for (i = 0; i < G.ed.ntabs; i++)
	{
		mmb_ed_tab *tab = &G.ed.tab[i];
		if (!tab->used || tab == entry || !tab->dirty || !tab->path[0])
			continue;
		if (!save_tab_at(tab))
			return;
	}
	errbar_dismiss();
	hist_break();
	G.ed.saved_mode = G.gfx.mode;
	G.ed.saved_bits = G.gfx.bits;
	G.ed.menu_open = 0;
	G.ed.dialog = 0;
	tui_end();
	G.ed.active = 0;
	strcpy(cmd, "RUN \"");
	strncat(cmd, entry_path, sizeof(cmd) - 8);
	strcat(cmd, "\"");
	mmb_exec_line(cmd);
	if (mmb_program_suspended())
	{
		/* A virtual-console switch parked RUN at a line boundary; the
		 * switch that resumes it is still to come. Do not mistake this
		 * for "program finished" (#1012): leave the editor yielded and
		 * finish the run from mmb_editor_poll() once it really ends. */
		G.ed.run_pending = 1;
		return;
	}
	editor_run_finished();
}

static void editor_resume(void)
{
	G.ed.wait_continue = 0;
	G.ed.active = 1;
	esc_state = 0;
	alt_pend = 0;
	editor_restore_gfx();
	tui_begin();
	tui_invalidate();
	redraw();
}

static void open_menu(int which)
{
	int n;
	find_abort();
	hist_break();
	G.ed.dialog = DLG_NONE;
	G.ed.menu_open = 1;
	G.ed.menu = which;
	G.ed.menu_item = 0;
	if (which == MENU_THEME)
	{
		int cur = G.opt.edit_theme;
		G.ed.menu_item = (cur < 0 || cur >= ED_THEME_N) ? 0 : cur + 1;
	}
	menu_items(which, &n);
	(void)n;
}

static void close_ui(void)
{
	G.ed.menu_open = 0;
	G.ed.dialog = 0;
	G.ed.dlglen = 0;
	G.ed.dlg[0] = 0;
	confirm_pending = PEND_NONE;
	confirm_recover = 0;
}

static void open_dialog(int which)
{
	find_abort();
	hist_break();
	G.ed.menu_open = 0;
	G.ed.dialog = which;
	G.ed.dlg[0] = 0;
	G.ed.dlglen = 0;
	if (which == DLG_OPEN || which == DLG_SAVEAS)
	{
		fd_focus = FD_FOCUS_NAME;
		fd_copy(ed_fd_mask, sizeof(ed_fd_mask),
			dialog_filter_basic() ? "*.BAS" : "*");
		fd_copy(fd_dir, sizeof(fd_dir), mmb_vfs_cwd());
		if (which == DLG_SAVEAS && cur_tab() && cur_tab()->path[0])
		{
			char base[128], dir[128];
			fd_dirname(dir, sizeof(dir), cur_tab()->path);
			fd_basename(base, sizeof(base), cur_tab()->path);
			if (dir[0])
				fd_copy(fd_dir, sizeof(fd_dir), dir);
			fd_copy(G.ed.dlg, sizeof(G.ed.dlg), base);
			G.ed.dlglen = (int)strlen(G.ed.dlg);
		}
		fd_scan();
		fd_clamp();
	}
}

static void next_tab(void)
{
	if (G.ed.ntabs <= 1)
		return;
	find_abort();
	hist_break();
	G.ed.cur = (G.ed.cur + 1) % G.ed.ntabs;
	set_status(0);
}

static void tab_right(void)
{
	if (G.ed.cur + 1 < G.ed.ntabs)
	{
		find_abort();
		hist_break();
		G.ed.cur++;
		set_status(0);
	}
}

static void tab_left(void)
{
	if (G.ed.cur > 0)
	{
		find_abort();
		hist_break();
		G.ed.cur--;
		set_status(0);
	}
}

static void close_tab(void)
{
	if (!save_or_confirm(PEND_CLOSE))
		return;
	close_tab_now();
}

static void submit_dialog(void)
{
	if (G.ed.dialog == DLG_HELP)
	{
		G.ed.dialog = 0;
		return;
	}
	if (G.ed.dialog == DLG_PICK)
	{
		if (pick_vn > 0 && pick_sel >= 0 && pick_sel < pick_vn)
		{
			int idx = pick_view[pick_sel];
			if (idx >= 0 && idx < pick_n)
			{
				if (pick_kind)
				{
					mmb_ed_tab *t = cur_tab();
					if (t)
					{
						t->cx = pick_pos[idx];
						if (t->cx < 0)
							t->cx = 0;
						if (t->cx > t->len)
							t->cx = t->len;
						t->sel = 0;
						center_visible();
					}
				}
				else if (add_or_switch(pick_path[idx]) < 0)
					set_status("Open failed");
			}
		}
		close_ui();
		tui_invalidate();
		return;
	}
	if (G.ed.dialog == DLG_OPEN || G.ed.dialog == DLG_SAVEAS)
	{
		fd_enter_key();
		return;
	}
}

static void activate_menu(void)
{
	int menu = G.ed.menu;
	int item = G.ed.menu_item;
	G.ed.menu_open = 0;
	if (menu == MENU_FILE)
	{
		if (item == 0)
			new_file();
		else if (item == 1)
			open_dialog(DLG_OPEN);
		else if (item == 2)
			open_picker();
		else if (item == 3)
			open_outline();
		else if (item == 4)
			save_tab();
		else if (item == 5)
			open_dialog(DLG_SAVEAS);
		else if (item == 6)
			close_tab();
		else if (item == 7)
			next_tab();
		else if (item == 8)
			editor_leave();
	}
	else if (menu == MENU_EDIT)
	{
		if (item == 0)
			copy_selection();
		else if (item == 1)
			cut_selection();
		else if (item == 2)
			cut_line();
		else if (item == 3)
			paste_kill();
		else if (item == 4)
			find_open(0);
		else if (item == 5)
			find_open(1);
		else if (item == 6)
			hist_undo();
		else if (item == 7)
			hist_redo();
		else if (item == 8)
		{
			G.opt.edit_jump_break = !G.opt.edit_jump_break;
			mmb_settings_save();
			set_status(G.opt.edit_jump_break ? "Jump to break on" : "Jump to break off");
		}
	}
	else if (menu == MENU_RUN)
		editor_run();
	else if (menu == MENU_THEME)
	{
		if (item == 0)
		{
			G.opt.edit_theme = MMB_OPT_EDIT_THEME_SYSTEM;
			mmb_settings_save();
			set_status("System theme");
		}
		else if (item >= 1 && item <= ED_THEME_N)
		{
			G.opt.edit_theme = item - 1;
			mmb_settings_save();
			set_status(k_themes[item - 1].name);
		}
	}
	else if (menu == MENU_HELP)
	{
		if (item == 1)
			mmb_ihelp_open("");
		else
			open_dialog(DLG_HELP);
	}
}

static int handle_alt(char c)
{
	if (c >= 'A' && c <= 'Z')
		c = (char)(c - 'A' + 'a');
	if (c == 'f')
	{
		open_menu(MENU_FILE);
		return 1;
	}
	if (c == 'e')
	{
		open_menu(MENU_EDIT);
		return 1;
	}
	if (c == 'r')
	{
		open_menu(MENU_RUN);
		return 1;
	}
	if (c == 't')
	{
		open_menu(MENU_THEME);
		return 1;
	}
	if (c == 'h')
	{
		open_menu(MENU_HELP);
		return 1;
	}
	if (c == 'x')
	{
		editor_leave();
		return 1;
	}
	if (c >= '1' && c <= '9')
	{
		int i = c - '1';
		if (i < G.ed.ntabs)
			G.ed.cur = i;
		return 1;
	}
	return 0;
}

static int parse_include_line(const char *line, char *inc, int incsz)
{
	const char *p = line;
	int n = 0;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p != '#')
		return 0;
	p++;
	while (*p == ' ' || *p == '\t')
		p++;
	if (!((p[0] == 'I' || p[0] == 'i') && (p[1] == 'N' || p[1] == 'n') &&
	      (p[2] == 'C' || p[2] == 'c') && (p[3] == 'L' || p[3] == 'l') &&
	      (p[4] == 'U' || p[4] == 'u') && (p[5] == 'D' || p[5] == 'd') &&
	      (p[6] == 'E' || p[6] == 'e')))
		return 0;
	p += 7;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p == '"')
	{
		p++;
		while (*p && *p != '"' && n < incsz - 1)
			inc[n++] = *p++;
	}
	else
	{
		while (*p && *p != ' ' && *p != '\t' && *p != '\'' && n < incsz - 1)
			inc[n++] = *p++;
	}
	inc[n] = 0;
	return n ? 1 : 0;
}

static int copy_line_at(mmb_ed_tab *t, int pos, char *line, int linesz)
{
	int s, e, n;
	s = line_start(pos);
	e = line_end(pos);
	n = e - s;
	if (n < 0)
		n = 0;
	if (n >= linesz)
		n = linesz - 1;
	memcpy(line, t->buf + s, (unsigned)n);
	line[n] = 0;
	if (n > 0 && line[n - 1] == '\r')
		line[--n] = 0;
	return n;
}

static void goto_include(void)
{
	mmb_ed_tab *t = cur_tab();
	int n;
	char line[256], inc[128], full[128], dir[128];
	if (!t || G.ed.dialog)
		return;
	n = copy_line_at(t, t->cx, line, (int)sizeof(line));
	if (!parse_include_line(line, inc, sizeof(inc)))
	{
		if (n == 0 && t->cx > 0)
			copy_line_at(t, t->cx - 1, line, (int)sizeof(line));
		if (!parse_include_line(line, inc, sizeof(inc)))
		{
			set_status("No #include on this line");
			return;
		}
	}
	if ((inc[0] && inc[1] == ':') || inc[0] == '/')
		ed_copy(full, sizeof(full), inc);
	else
	{
		fd_dirname(dir, sizeof(dir), t->path[0] ? t->path : mmb_vfs_cwd());
		if (!dir[0])
			ed_copy(dir, sizeof(dir), mmb_vfs_cwd());
		ed_join(full, sizeof(full), dir, inc);
	}
	if (!strchr(inc, '.'))
	{
		char with_inc[128], with_bas[128];
		ed_copy(with_inc, sizeof(with_inc), full);
		strncat(with_inc, ".INC", sizeof(with_inc) - strlen(with_inc) - 1);
		ed_copy(with_bas, sizeof(with_bas), full);
		strncat(with_bas, ".BAS", sizeof(with_bas) - strlen(with_bas) - 1);
		if (mmb_vfs_exists(with_inc))
			ed_copy(full, sizeof(full), with_inc);
		else if (mmb_vfs_exists(with_bas))
			ed_copy(full, sizeof(full), with_bas);
		else
			ed_copy(full, sizeof(full), with_inc);
	}
	if (add_or_switch(full) < 0)
		set_status("Open failed");
	else
	{
		set_status(0);
		tui_invalidate();
	}
}

static int is_kw_char(char c)
{
	return is_word_char(c) || c == '$' || c == '%' || c == '!';
}

static void word_at_cx(char *dst, int dstsz)
{
	mmb_ed_tab *t = cur_tab();
	int a, b, n;

	dst[0] = 0;
	if (!t || dstsz < 2)
		return;
	a = t->cx;
	if (a > t->len)
		a = t->len;
	if (a > 0 && (a >= t->len || !is_kw_char(t->buf[a])) && is_kw_char(t->buf[a - 1]))
		a--;
	b = a;
	while (a > 0 && is_kw_char(t->buf[a - 1]))
		a--;
	while (b < t->len && is_kw_char(t->buf[b]))
		b++;
	n = b - a;
	if (n <= 0)
		return;
	if (n >= dstsz)
		n = dstsz - 1;
	memcpy(dst, t->buf + a, (unsigned)n);
	dst[n] = 0;
}

static void help_at_cursor(void)
{
	char word[40];

	if (G.ed.dialog)
		return;
	word_at_cx(word, (int)sizeof(word));
	if (!word[0])
	{
		set_status("No keyword");
		return;
	}
	G.ed.menu_open = 0;
	G.ed.dialog = 0;
	mmb_ihelp_open(word);
}

static void do_fkey(int n)
{
	if (errbar_active)
		errbar_dismiss();
	if (find_active && n == 3)
	{
		find_next();
		return;
	}
	if (n == 1)
		help_at_cursor();
	else if (n == 2)
		save_tab();
	else if (n == 3)
		open_dialog(DLG_OPEN);
	else if (n == 4)
		goto_include();
	else if (n == 9)
		editor_run();
	else if (n == 10)
		open_menu(MENU_FILE);
}

static int handle_arrow_or_special(int kind, int mod)
{
	/* kind: 1 up 2 down 3 right 4 left 5 home 6 end 7 del 8 ins 9 pgup 10 pgdn */
	int shift = 0, ctrl = 0, alt = 0;
	if (mod > 1)
	{
		shift = ((mod - 1) & 1) != 0;
		alt = ((mod - 1) & 2) != 0;
		ctrl = ((mod - 1) & 4) != 0;
	}
	if (errbar_active)
		errbar_dismiss();
	hist_break();
	if (G.ed.dialog == DLG_HELP)
	{
		if (kind == 0)
			return 0;
		return 1;
	}
	if (G.ed.dialog == DLG_CONFIRM)
	{
		if (kind == 3 || kind == 2)
			confirm_btn = (confirm_btn + 1) % 3;
		else if (kind == 4 || kind == 1)
			confirm_btn = (confirm_btn + 2) % 3;
		return 1;
	}
	if (G.ed.dialog == DLG_PICK)
	{
		int vis, h;
		pick_geom(0, &h, 0, 0);
		vis = pick_list_h(h);
		if (kind == 1)
			pick_move(-1);
		else if (kind == 2)
			pick_move(1);
		else if (kind == 5)
			pick_move(-pick_vn);
		else if (kind == 6)
			pick_move(pick_vn);
		else if (kind == 9)
			pick_move(-vis);
		else if (kind == 10)
			pick_move(vis);
		return 1;
	}
	if (G.ed.dialog == DLG_CHARS)
	{
		if (kind == 1)
			chars_sel -= CHARS_COLS;
		else if (kind == 2)
			chars_sel += CHARS_COLS;
		else if (kind == 3)
			chars_sel++;
		else if (kind == 4)
			chars_sel--;
		else if (kind == 5)
			chars_sel = (chars_sel / CHARS_COLS) * CHARS_COLS;
		else if (kind == 6)
			chars_sel = (chars_sel / CHARS_COLS) * CHARS_COLS + CHARS_COLS - 1;
		else if (kind == 9)
			chars_sel -= CHARS_COLS * CHARS_ROWS;
		else if (kind == 10)
			chars_sel += CHARS_COLS * CHARS_ROWS;
		if (chars_sel < 0)
			chars_sel = 0;
		if (chars_sel >= CHARS_N)
			chars_sel = CHARS_N - 1;
		return 1;
	}
	if (fd_on())
	{
		fd_arrow(kind);
		return 1;
	}
	if (G.ed.dialog)
		return 1;
	if (G.ed.menu_open)
	{
		int n;
		menu_items(G.ed.menu, &n);
		if (kind == 1)
		{
			if (G.ed.menu_item > 0)
				G.ed.menu_item--;
			else
				G.ed.menu_item = n - 1;
		}
		else if (kind == 2)
			G.ed.menu_item = (G.ed.menu_item + 1) % n;
		else if (kind == 4)
		{
			G.ed.menu = (G.ed.menu + MENU_COUNT - 1) % MENU_COUNT;
			G.ed.menu_item = 0;
		}
		else if (kind == 3)
		{
			G.ed.menu = (G.ed.menu + 1) % MENU_COUNT;
			G.ed.menu_item = 0;
		}
		return 1;
	}
	if (alt && !ctrl && !shift)
	{
		if (kind == 3)
			tab_right();
		else if (kind == 4)
			tab_left();
		return 1;
	}
	if (kind == 7)
	{
		if (shift)
			cut_selection();
		else
			delete_char();
		return 1;
	}
	if (kind == 8)
	{
		if (ctrl)
			copy_selection();
		else if (shift)
			paste_kill();
		return 1;
	}
	if (shift && !ctrl && (kind == 1 || kind == 2))
	{
		mmb_ed_tab *t = cur_tab();
		if (t && !t->sel)
		{
			t->sel_anchor = line_start(t->cx);
			t->sel = 1;
		}
		else
			sel_prepare(shift);
		if (t && kind == 2)
		{
			int e = line_end(t->cx);
			if (e < t->len && t->buf[e] == '\n')
				t->cx = e + 1;
			else
				t->cx = e;
		}
		else if (t)
		{
			int s = line_start(t->cx);
			if (s > 0)
				t->cx = line_start(s - 1);
			else
				t->cx = 0;
		}
		return 1;
	}
	sel_prepare(shift);
	if (ctrl && kind == 4)
		move_word_left();
	else if (ctrl && kind == 3)
		move_word_right();
	else if (ctrl && kind == 5)
		move_file_home();
	else if (ctrl && kind == 6)
		move_file_end();
	else if (kind == 1)
		move_up();
	else if (kind == 2)
		move_down();
	else if (kind == 3)
		move_right();
	else if (kind == 4)
		move_left();
	else if (kind == 5)
	{
		/* Plain Home is smart (first non-blank, then column 0);
		 * Shift+Home keeps selecting back to column 0. */
		if (shift)
		{
			mmb_ed_tab *t = cur_tab();
			if (t)
				t->cx = line_start(t->cx);
		}
		else
			move_home();
	}
	else if (kind == 6)
		move_end();
	else if (kind == 9)
		page_up();
	else if (kind == 10)
		page_down();
	return 1;
}

/* Shift+Tab (CSI Z) while a modal is open moves focus backwards inside the
 * modal and never touches the editor buffer behind it. */
static void dialog_focus_back(void)
{
	if (G.ed.dialog == DLG_CONFIRM)
		confirm_btn = (confirm_btn + 2) % 3;
	else if (fd_on())
		fd_tab_back();
}

static int handle_escape(char c)
{
	if (esc_state == ESC_GOT)
	{
		if (c == '[')
		{
			esc_state = ESC_CSI;
			csi_n = 0;
			csi_arg = 0;
			csi_semi = 0;
			return 1;
		}
		if (c == 'O')
		{
			esc_state = ESC_SS3;
			return 1;
		}
		esc_state = ESC_NONE;
		if (errbar_active)
		{
			errbar_dismiss();
			if (G.ed.active)
				redraw();
			return 1;
		}
		if (find_active)
		{
			find_close(1);
			if (G.ed.active)
				redraw();
			return 1;
		}
		if (G.ed.menu_open || G.ed.dialog)
		{
			close_ui();
			if (G.ed.active)
				redraw();
			return 1;
		}
		return 0;
	}
	if (esc_state == ESC_SS3)
	{
		esc_state = ESC_NONE;
		if (c >= 'A' && c <= 'E')
			do_fkey(c - 'A' + 1);
		if (G.ed.active && !mmb_in_ihelp())
			redraw();
		return 1;
	}
	if (esc_state == ESC_CSI)
	{
		if (c >= '0' && c <= '9')
		{
			csi_arg = csi_arg * 10 + (c - '0');
			return 1;
		}
		if (c == ';')
		{
			if (!csi_n)
				csi_n = csi_arg;
			csi_arg = 0;
			csi_semi = 1;
			return 1;
		}
		if (c == '[')
		{
			esc_state = ESC_SS3;
			return 1;
		}
		esc_state = ESC_NONE;
		{
			int mod = csi_semi ? csi_arg : 0;
			if (c == 'A')
				handle_arrow_or_special(1, mod);
			else if (c == 'B')
				handle_arrow_or_special(2, mod);
			else if (c == 'C')
				handle_arrow_or_special(3, mod);
			else if (c == 'D')
				handle_arrow_or_special(4, mod);
			else if (c == 'H')
				handle_arrow_or_special(5, mod);
			else if (c == 'F')
				handle_arrow_or_special(6, mod);
			else if (c == '~')
			{
				int n = csi_semi ? csi_n : csi_arg;
				if (n == 1 || n == 7)
					handle_arrow_or_special(5, mod);
				else if (n == 4 || n == 8)
					handle_arrow_or_special(6, mod);
				else if (n == 3)
					handle_arrow_or_special(7, mod);
				else if (n == 2)
					handle_arrow_or_special(8, mod);
				else if (n == 5)
					handle_arrow_or_special(9, mod);
				else if (n == 6)
					handle_arrow_or_special(10, mod);
				else if (n >= 11 && n <= 15)
					do_fkey(n - 10);
				else if (n >= 17 && n <= 21)
					do_fkey(n - 11);
				else if (n == 29)
				{
					/* Ctrl+Enter arrives as CSI 29~ from the
					 * native SDL/ISO input path while Ctrl+Alt
					 * are held to open the picker (#1105), so it
					 * must insert there too, not only drive the
					 * find/replace-all prompt. */
					if (G.ed.dialog == DLG_CHARS)
						insert_char((char)(CHARS_CODE0 + chars_sel));
					else if (find_active)
						find_replace_all_prompt();
				}
			}
			else if (c == 'Z')
			{
				if (find_active)
					find_focus_back();
				else if (G.ed.dialog)
					dialog_focus_back();
				else if (errbar_active)
					errbar_dismiss();
				else if (!G.ed.menu_open)
					indent_lines(1);
			}
		}
		if (G.ed.active && !mmb_in_ihelp())
			redraw();
		return 1;
	}
	return 0;
}

static int dialog_key(char c)
{
	if (G.ed.dialog == DLG_NONE)
		return 0;
	if (c == 27)
	{
		esc_state = ESC_GOT;
		return 1;
	}
	if (G.ed.dialog == DLG_CONFIRM)
	{
		char u = c;
		if (c == '\r' || c == '\n')
		{
			confirm_activate();
			if (G.ed.active)
				redraw();
			return 1;
		}
		if (c == '\t')
		{
			confirm_btn = (confirm_btn + 1) % 3;
			redraw();
			return 1;
		}
		if (u >= 'A' && u <= 'Z')
			u = (char)(u - 'A' + 'a');
		if ((u == 's' && !confirm_recover) || (u == 'r' && confirm_recover))
		{
			confirm_btn = 0;
			confirm_activate();
		}
		else if (u == 'd')
		{
			confirm_btn = 1;
			confirm_activate();
		}
		else if (u == 'c')
		{
			confirm_btn = 2;
			confirm_activate();
		}
		if (G.ed.active)
			redraw();
		return 1;
	}
	if (G.ed.dialog == DLG_HELP)
	{
		if (c == '\r' || c == '\n' || c == ' ')
		{
			G.ed.dialog = 0;
			redraw();
		}
		return 1;
	}
	if (G.ed.dialog == DLG_PICK)
	{
		if (c == '\r' || c == '\n')
		{
			submit_dialog();
			if (G.ed.active)
				redraw();
			return 1;
		}
		if (c == 8 || c == 127)
		{
			if (G.ed.dlglen > 0)
			{
				G.ed.dlg[--G.ed.dlglen] = 0;
				pick_rebuild_view();
				redraw();
			}
			return 1;
		}
		if (c >= 32 && c < 127 && G.ed.dlglen < (int)sizeof(G.ed.dlg) - 1)
		{
			G.ed.dlg[G.ed.dlglen++] = c;
			G.ed.dlg[G.ed.dlglen] = 0;
			pick_rebuild_view();
			redraw();
			return 1;
		}
		return 1;
	}
	if (G.ed.dialog == DLG_CHARS)
	{
		if (c == '\r' || c == '\n')
		{
			insert_char((char)(CHARS_CODE0 + chars_sel));
			redraw();
		}
		return 1;
	}
	if (c == '\r' || c == '\n')
	{
		submit_dialog();
		if (G.ed.active)
			redraw();
		return 1;
	}
	if (fd_on() && c == 9)
	{
		fd_tab();
		redraw();
		return 1;
	}
	if (c == 8 || c == 127)
	{
		if (fd_on() && fd_focus != FD_FOCUS_NAME)
			fd_focus = FD_FOCUS_NAME;
		if (G.ed.dlglen > 0)
		{
			G.ed.dlg[--G.ed.dlglen] = 0;
			redraw();
		}
		return 1;
	}
	if (c >= 32 && c < 127 && G.ed.dlglen < (int)sizeof(G.ed.dlg) - 1)
	{
		if (fd_on() && fd_focus != FD_FOCUS_NAME)
		{
			fd_focus = FD_FOCUS_NAME;
			fd_clear_name();
		}
		G.ed.dlg[G.ed.dlglen++] = c;
		G.ed.dlg[G.ed.dlglen] = 0;
		redraw();
		return 1;
	}
	return 1;
}

void mmb_editor_open(const char *path)
{
	memset(&G.ed, 0, sizeof(G.ed));
	find_abort();
	errbar_active = 0;
	esc_state = 0;
	confirm_pending = PEND_NONE;
	confirm_btn = 0;
	confirm_recover = 0;
	chars_armed = 0;
	chars_opened = 0;
	ed_rec_at = mmb_now_ms();
	ed_rec_sig = 0;
	ed_rec_tab = -1;
	G.ed.active = 1;
	set_pick_root(path && path[0] ? path : mmb_vfs_cwd());
	add_or_switch(path && path[0] ? path : "");
	if (G.ed.ntabs <= 0)
		add_or_switch("");
	ed_recovery_check(G.ed.cur);
	tui_begin();
	tui_invalidate();
	redraw();
}

const char *mmb_editor_feed(char c)
{
	G.outn = 0;
	G.out[0] = 0;
	if (G.ed.wait_continue)
	{
		(void)c;
		editor_resume();
		return G.out;
	}
	if (alt_pend)
	{
		alt_pend = 0;
		if (handle_alt(c))
		{
			if (G.ed.active)
				redraw();
			return G.out;
		}
	}
	if ((unsigned char)c == 1)
	{
		alt_pend = 1;
		return G.out;
	}
	if (esc_state)
	{
		if (c == 27 && esc_state == ESC_GOT)
		{
			/* USB/serial arrows are CSI (\x1b[C). A lone Esc left pending
			 * must not steal that introducer (that left "[C" in the buffer). */
			if (!G.ed.menu_open && !G.ed.dialog && !find_active && !errbar_active)
			{
				esc_at = mmb_now_ms();
				return G.out;
			}
			esc_state = ESC_NONE;
			if (find_active)
				find_close(1);
			if (errbar_active)
				errbar_dismiss();
			close_ui();
			if (G.ed.active)
				redraw();
			return G.out;
		}
		if (handle_escape(c))
			return G.out;
	}
	if (c == 27)
	{
		esc_state = ESC_GOT;
		esc_at = mmb_now_ms();
		return G.out;
	}
	if (errbar_active)
	{
		int consume = (c >= 32 && c < 127) || c == '\r' || c == '\n' ||
			      c == '\t' || c == 127;
		errbar_dismiss();
		if (consume)
		{
			if (G.ed.active)
				redraw();
			return G.out;
		}
	}
	if (c == 6 && !G.ed.dialog && !G.ed.menu_open) /* Ctrl+F find */
	{
		find_open(0);
		if (G.ed.active)
			redraw();
		return G.out;
	}
	if (c == 8 && !G.ed.dialog && !G.ed.menu_open) /* Ctrl+H replace */
	{
		find_open(1);
		if (G.ed.active)
			redraw();
		return G.out;
	}
	if (find_active)
	{
		find_key(c);
		if (G.ed.active)
			redraw();
		return G.out;
	}
	if (c == 16) /* Ctrl+P quick open */
	{
		open_picker();
		if (G.ed.active)
			redraw();
		return G.out;
	}
	if (c == 15) /* Ctrl+O outline */
	{
		open_outline();
		if (G.ed.active)
			redraw();
		return G.out;
	}
	if (G.ed.dialog)
	{
		dialog_key(c);
		return G.out;
	}
	if (G.ed.menu_open)
	{
		int n;
		const char **it = menu_items(G.ed.menu, &n);
		if (c == '\r' || c == '\n')
		{
			activate_menu();
			if (G.ed.active && !mmb_in_ihelp())
				redraw();
			return G.out;
		}
		if (c >= 32 && c < 127)
		{
			int i;
			char u = c;
			if (u >= 'A' && u <= 'Z')
				u = (char)(u - 'A' + 'a');
			const char *hots = menu_hots(G.ed.menu);
			(void)it;
			for (i = 0; i < n; i++)
			{
				char h = hots[i];
				if (h >= 'A' && h <= 'Z')
					h = (char)(h - 'A' + 'a');
				if (h == u)
				{
					G.ed.menu_item = i;
					activate_menu();
					if (G.ed.active && !mmb_in_ihelp())
						redraw();
					return G.out;
				}
			}
		}
		return G.out;
	}
	if (c == 19) /* Ctrl+S save */
	{
		save_tab();
		redraw();
		return G.out;
	}
	if (c == 23) /* Ctrl+W close tab */
	{
		close_tab();
		if (G.ed.active)
			redraw();
		return G.out;
	}
	if (c == 3) /* Ctrl+C copy */
	{
		copy_selection();
		if (G.ed.active)
			redraw();
		return G.out;
	}
	if (c == 24) /* Ctrl+X cut */
	{
		cut_selection();
		if (G.ed.active)
			redraw();
		return G.out;
	}
	if (c == 22) /* Ctrl+V paste */
	{
		paste_kill();
		if (G.ed.active)
			redraw();
		return G.out;
	}
	if (c == 18) /* Ctrl+R run */
	{
		editor_run();
		return G.out;
	}
	if (c == 11) /* Ctrl+K cut line */
	{
		cut_line();
		redraw();
		return G.out;
	}
	if (c == 26) /* Ctrl+Z undo */
	{
		hist_undo();
		redraw();
		return G.out;
	}
	if (c == 25) /* Ctrl+Y redo */
	{
		hist_redo();
		redraw();
		return G.out;
	}
	if (c == 21) /* Ctrl+U paste */
	{
		paste_kill();
		redraw();
		return G.out;
	}
	if (c == '\t')
	{
		if (cur_tab() && cur_tab()->sel)
			indent_lines(0);
		else
		{
			int i;
			for (i = 0; i < ED_TAB; i++)
				insert_char(' ');
		}
		redraw();
		return G.out;
	}
	if (c == 127)
	{
		backspace();
		redraw();
		return G.out;
	}
	if (c == '\r' || c == '\n')
	{
		insert_newline_indent();
		redraw();
		return G.out;
	}
	if (c >= 32 && c < 127)
	{
		insert_char(c);
		redraw();
		return G.out;
	}
	return G.out;
}

void mmb_cmd_edit(void)
{
	char path[128];
	path[0] = 0;
	mmb_skip_sp();
	if (*G.p && *G.p != ':' && *G.p != '\'')
	{
		mmb_val v = mmb_expr();
		if (v.type != T_STR)
			mmb_syntax();
		strncpy(path, v.s, sizeof(path) - 1);
		path[sizeof(path) - 1] = 0;
	}
	else if (G.current_prog[0] && !mmb_pkg_is_name(G.current_prog) &&
		 !(G.current_prog[0] == 'B' && G.current_prog[1] == ':'))
		strncpy(path, G.current_prog, sizeof(path) - 1);
	if (path[0] && mmb_pkg_is_name(path))
		path[0] = 0;
	mmb_editor_open(path);
}

static void char_picker_poll(void)
{
	int held;

	/* The picker is owned by the editor on the active virtual screen. Only an
	 * editor that owns the keyboard may arm or tick this hold clock; the
	 * per-console hold state is dropped when focus moves here (#810), so a
	 * chord held on another screen can never cash in as an expired debounce. */
	if (!G.ed.active)
	{
		chars_armed = 0;
		chars_opened = 0;
		return;
	}
	held = (G.plat && G.plat->ctrl_alt_held) ? G.plat->ctrl_alt_held() : 0;
	if (held)
	{
		if (!chars_armed)
		{
			chars_armed = 1;
			chars_opened = 0;
			chars_held_at = mmb_now_ms();
		}
		if (!chars_opened && G.ed.dialog == DLG_NONE && !G.ed.menu_open &&
		    !find_active && !errbar_active &&
		    (mmb_now_ms() - chars_held_at) >= CHARS_HOLD_MS)
		{
			open_char_picker();
			chars_opened = 1;
			redraw();
		}
	}
	else
	{
		chars_armed = 0;
		chars_opened = 0;
		if (G.ed.dialog == DLG_CHARS)
		{
			G.ed.dialog = DLG_NONE;
			redraw();
		}
	}
}

int mmb_editor_char_picker_active(void)
{
	return G.ed.active && G.ed.dialog == DLG_CHARS;
}

void mmb_editor_poll(void)
{
	if (G.ed.run_pending)
	{
		/* A run this editor launched was parked by a console switch and
		 * has now finished (or been stopped) on this console. */
		if (!mmb_program_suspended())
			editor_run_finished();
		return;
	}
	if (!G.ed.active || mmb_in_ihelp())
		return;
	char_picker_poll();
	{
		mmb_ed_tab *t = cur_tab();
		unsigned now = mmb_now_ms();
		int counting = G.opt.autosave && t && t->used && t->path[0] &&
			       t->dirty && !G.ed.dialog && !G.ed.menu_open &&
			       !find_active && !errbar_active;
		/* The checkpoint clock only ages while a write could fire.
		 * Pinning it otherwise keeps the first keystroke after an idle
		 * clean buffer from triggering an immediate blocking sidecar
		 * write (#1011). */
		if (!counting)
			ed_rec_at = now;
		else if (now - ed_rec_at >= MMB_AUTOSAVE_MS)
		{
			unsigned s = ed_sig(t);
			ed_rec_at = now;
			if (G.ed.cur != ed_rec_tab || s != ed_rec_sig)
			{
				ed_rec_write(t);
				ed_rec_sig = s;
				ed_rec_tab = G.ed.cur;
			}
		}
	}
	if (esc_state != ESC_GOT)
		return;
	if (mmb_now_ms() - esc_at < ESC_IDLE_MS)
		return;
	esc_state = ESC_NONE;
	if (errbar_active)
	{
		errbar_dismiss();
		redraw();
	}
	else if (find_active)
	{
		find_close(1);
		redraw();
	}
	else if (G.ed.menu_open || G.ed.dialog)
	{
		close_ui();
		redraw();
	}
}

void mmb_editor_on_ihelp_exit(void)
{
	if (!G.ed.active)
		return;
	tui_begin();
	tui_invalidate();
	redraw();
}

/* Cold-boot the EDITOR layer on a warm reset (#763): drop every console's
 * session statics (find, kill buffer, dialogs, char picker, recovery). The
 * per-console document/tab state lives in the interpreter context and is
 * cleared separately. */
void mmb_editor_reset_all(void)
{
	int i;
	/* The per-console field macros expand on the bare names, so undef them
	 * to reach the struct fields directly here. */
#undef find_scratch
#undef find_scratch_cap
	for (i = 0; i < MMB_MAX_CONSOLES; i++)
	{
		if (s_ed[i].find_scratch && G.plat && G.plat->free)
			G.plat->free(s_ed[i].find_scratch);
	}
	if (s_recovery_tmp && G.plat && G.plat->free)
		G.plat->free(s_recovery_tmp);
	s_recovery_tmp = 0;
	s_recovery_tmp_cap = 0;
	memset(s_ed, 0, sizeof(s_ed));
}

/* A virtual-console switch hands the keyboard to a different editor (#810).
 * Drop the Ctrl+Alt hold clock of the console being entered: time accrued on
 * the screen we are leaving is not this editor's, so it must not open the
 * special-characters picker the instant focus arrives. */
void mmb_editor_console_activated(int idx)
{
	ed_char_hold_reset(idx);
}
