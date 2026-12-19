#ifndef MMB_PRIV_H
#define MMB_PRIV_H

#include "mmbasic.h"
#include "yield.h"
#if defined(MMB_PLATFORM_POSIX)
/* Native (Linux/macOS) build: use libc for setjmp/alloc/strings. This is a
 * compile-time-only substitution so the Circle build keeps its own headers
 * and codegen unchanged. */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#else
#include <circle/setjmp.h>
#include <circle/alloc.h>
#include <circle/util.h>
#endif
#include <stdint.h>
#include <stddef.h>

#define MMB_MAX_NAME      40
#define MMB_MAX_VARS      256
#define MMB_MAX_DIMS      4
#define MMB_LINE_LEN      256
/* Initial capacity of the growable program store, in lines (#1303). The
 * store doubles as needed, so this is a memory hint, not a limit. */
#define MMB_LINES_INIT    256
#define MMB_MAX_FILES     10
#define MMB_MAX_PAGES     8
#define MMB_OPT_DEFAULT_MODE       11 /* 1280x720 */
#define MMB_OPT_DEFAULT_PROMPT     1  /* CWD */
#define MMB_OPT_DEFAULT_THEME      5  /* Slate */
#define MMB_OPT_EDIT_THEME_SYSTEM  (-1) /* editor follows the system theme */
/* Prompt/console: grey on black (CMM2 is white/black). IBM 15/1 is white/blue. */
#define MMB_DEFAULT_FG             0x808080u
#define MMB_DEFAULT_BG             0u
#define MMB_MAX_BLIT      64
#define MMB_MAX_SPRITE    64
#define MMB_MAX_SUB_ARGS  16
#define MMB_MAX_LOCALS    64
#define MMB_MAX_TICK      4
#define MMB_MAX_ONKEY     24
#define MMB_INKEY         64
#define MMB_FB_MAX_W      1920
#define MMB_FB_MAX_H      1080
#define MMB_PAGE_CUR      (-1)
#define MMB_PAGE_FB       (-2)
#define MMB_TURTLE_MAX    128
#define MMB_OUT_LEN       4096
#define MMB_ED_TABS       6
#define MMB_ED_BUF        16384
/* Shared undo policy for the creative/writing apps (#532): Ctrl+Z is the
 * documented chord and snapshot-based apps keep this many steps. EDIT uses a
 * deeper op-journal; matching UX matters more than identical engines. */
#define MMB_UNDO_DEPTH    8
/* Crash-resume sidecar checkpoint period, shared by EDIT and WORDPAD so the
 * two cannot drift (#1011). WORDPAD moved to 60 s in #973; EDIT follows. */
#define MMB_AUTOSAVE_MS   60000
#define MMB_PROG_NAME     80
#define MMB_MAX_GOSUB     32
/* Nested entries (FUNCTION calls, GOSUB bodies, event handlers).  One frame
 * per entry; a little above MMB_MAX_GOSUB because an event handler can nest
 * inside a FUNCTION body before the gosub limit is reached. */
#define MMB_MAX_NESTED    40
#define MMB_MAX_CTRL      32
#define MMB_MAX_IF_DEPTH  32
#define MMB_MAX_SELECT    32
#define MMB_MAX_CONST     256 /* initial CONST table capacity (#1303) */
#define MMB_MAX_SUBS      128 /* initial SUB table capacity (#1303) */
#define MMB_MAX_LABELS    64  /* initial label table capacity (#1303) */

#define T_NUM   1
#define T_INT   2
#define T_STR   4
#define T_STRUCT 8

#define MMB_MAX_STRUCT_TYPES    32
#define MMB_MAX_STRUCT_MEMBERS  16
#define MMB_MAX_STRUCT_NEST     8
/* Capacity a STRING member had before #1512; only used to read old
 * fixed-layout STRUCT binary files. */
#define MMB_STRUCT_STR_DEFAULT  1024
#define MMB_STRUCT_STRLEN       4
/* A STRING member slot is a pointer plus an ownership tag. Dynamic members
 * have no inline characters: the record only stores the pointer, so the
 * characters can grow without touching the record layout (#1512). */
#define MMB_STRUCT_STR_SLOT     16
#define MMB_STR_OWN_NONE        0
#define MMB_STR_OWN_POOL        1 /* mmb_str_alloc() block, freed per slot   */
#define MMB_STR_OWN_ARENA       2 /* mmb_tmp_alloc() block, arena owns it    */

typedef struct mmb_val {
	int type;          /* T_NUM, T_INT, T_STR, T_STRUCT */
	double f;
	int64_t i;
	const char *s;
	unsigned char *blob;
	int struct_idx;
} mmb_val;

typedef struct mmb_smem {
	char name[MMB_MAX_NAME];
	int type;
	int size;      /* T_STR: maximum length, -1 = unbounded (#1512) */
	int offset;
	int dims;
	int dim[MMB_MAX_DIMS];
	int count;
} mmb_smem;

typedef struct mmb_sdef {
	char name[MMB_MAX_NAME];
	int nmem;
	mmb_smem mem[MMB_MAX_STRUCT_MEMBERS];
	int total;
	int used;
} mmb_sdef;

typedef struct mmb_var {
	char name[MMB_MAX_NAME];
	int type;
	int dims;
	int dim[MMB_MAX_DIMS]; /* inclusive upper bound */
	int stride[MMB_MAX_DIMS]; /* cached row-major strides (#998) */
	int stride_base;       /* OPTION BASE the strides were built for (#998) */
	int size;              /* element count */
	int struct_idx;
	union {
		double *f;
		int64_t *i;
		char **s;
		unsigned char *blob;
	} data;
	int used;
	int unsuffixed; /* 1 = DIM INTEGER N / A=1; 0 = A% / A$ */
	int maxlen;     /* DIM ... LENGTH n: hard string cap (0 = unbounded) */
	/* Binding generation (#1368): bumped whenever this slot is freed,
	 * reused or rebound (LOCAL shadow/restore, new DIM).  Caches that hold
	 * an mmb_var* compare the generation instead of flushing wholesale, so
	 * a cache hit can never read a slot that now means a different name,
	 * type or dims.  A mismatch always falls back to the interpreter. */
	unsigned gen;
} mmb_var;

/* One LOCAL declaration in the current SUB/FUNCTION frame: the binding that
 * was in place before the LOCAL shadowed it, so it can be restored on return.
 * `existed == 0` means the variable did not exist before and is removed. */
typedef struct mmb_localsave {
	int slot;
	int existed;
	int type;
	int dims;
	int dim[MMB_MAX_DIMS];
	int size;
	int struct_idx;
	int unsuffixed;
	int maxlen;
	void *data;
} mmb_localsave;

typedef struct mmb_arrview {
	mmb_var *v;
	int moff;
	int mtype;
	int count;
} mmb_arrview;

#ifdef MMB_CIRCLE_WLAN
#define MMB_DEFAULT_CONSOLE 2 /* SCREEN on hardware so TUI does not stall UART */
#else
#define MMB_DEFAULT_CONSOLE 3 /* BOTH in QEMU so pytest can drive the prompt */
#endif

typedef struct mmb_options {
	int base;              /* 0 or 1 */
	int explicit;          /* OPTION EXPLICIT */
	int default_type;      /* T_NUM/T_INT/T_STR/0=NONE */
	int angle_degrees;
	int y_axis_up;
	int tab;
	int break_key;         /* ASCII, 3 = Ctrl-C */
	int autorun;
	int colourcode;
	int colourcode_reverse;
	int console;           /* 1 serial, 2 screen, 3 both, 0 none */
	int console_port;
	int console_saved;
	int crlf;              /* 0 CR, 1 LF, 2 CRLF */
	int default_mode;
	int baudrate;
	int case_mode;         /* 0 UPPER 1 LOWER 2 TITLE */
	int legacy;
	int milliseconds;
	int mouse;
	int mouse_sens;
	int pin;
	int profiling;
	int frame_profile;
	int fastdraw;          /* OPTION FASTDRAW: coalesce/defer graphics writes */
	char frame_profile_path[96];
	int tracecache;
	int ram_prog;
	int status;
	int vcc_mv;            /* millivolts * 10? store as float via vcc */
	double vcc;
	int sleep_min;
	int lock_after;        /* OPTION LOCK_AFTER: idle minutes before auto-AFK (0 off) */
	int sd_fast;
	int serial_pullup;
	int rtc_cal;
	int ds3231;
	int baseline;
	int flash_page;
	int keyboard_lang;     /* 0 US 1 UK 2 DE 3 FR 4 ES */
	int keyboard_noled;
	int repeat_first;
	int repeat_next;
	int edit_font;         /* 0 small .. 4 very large */
	int theme;             /* system-wide colour theme, default Slate */
	int edit_theme;        /* editor colour theme, -1 = follow system */
	int edit_jump_break;   /* jump to the line on a run break/error */
	int autosave;          /* OPTION AUTOSAVE ON|OFF (default ON) */
	int web_cache;         /* OPTION WEB CACHE ON|OFF (default OFF, #1507) */
	int escape;
	char search_path[128];
	char app_path[128];    /* OPTION PATH: .APP dirs, ';' separated (#520) */
	char hub_url[192];     /* OPTION HUB URL: index base, always ends '/' (#1525) */
	int boot_mode;         /* OPTION BOOT: 0 REPL, 1 launcher, 2 app (#515) */
	char boot_app[80];     /* OPTION BOOT "name": app to run at power-on */
	char fkey[12][65];     /* F1..F12 */
	int list_changed_only;
	int error_continue;    /* 0 ABORT (default) 1 CONTINUE */
	char wifi_ssid[64];
	char wifi_psk[64];
	int wifi_enabled;
	int wifi_debug;        /* OPTION WIFI DEBUG ON|OFF (default OFF) */
	char wifi_country[4];  /* ISO 3166-1 alpha-2 Circle accepts; default US */
	int ethernet_enabled;  /* OPTION ETHERNET ON|OFF (default OFF) */
	int audio_on;          /* OPTION AUDIO ON|OFF (default ON) */
	int audio_target;      /* 0 JACK, 1 HDMI (default HDMI) */
	int brightness;        /* MM.BRIGHTNESS% persisted in .mmbasic.ini (#1157) */
	int volume_l;          /* PLAY VOLUME left persisted in .mmbasic.ini (#1157) */
	int volume_r;          /* PLAY VOLUME right persisted in .mmbasic.ini (#1157) */
	int prompt;            /* 0 BARE "> ", 1 CWD "A:/> " (default CWD) */
	int term_log;          /* OPTION TERM LOG ON|OFF (default OFF) */
	int term_scrollback;   /* OPTION TERM SCROLLBACK lines (default 200) */
	int term_autolog;      /* OPTION TERM AUTOLOG ON|OFF (default OFF) */
	int term_cterm;        /* OPTION TERM CTERM ON|OFF (default ON) */
	int term_scroll_buffer; /* TERM "Scroll buffer" toggle (default OFF) */
	int wordpad_view;      /* WORDPAD last view: 0 normal 1 wide 2 narrow */
	char ntp_server[64];   /* OPTION NTP SERVER "host[:port]" (#524) */
	int ntp_enabled;       /* OPTION NTP: MMB_NTP_AUTO/0 OFF/1 ON (#581) */
	char timezone[64];     /* OPTION TIMEZONE name/offset (default UTC) */
	int tz_offset_min;     /* derived minutes east of UTC */
	/* OPTION NETWORK DRIVE (#1128): mounts an SMB share at Z:. */
	char netdrv_unc[128];  /* normalised \\host[:port]\share[\sub] */
	char netdrv_user[64];  /* DOMAIN\user or user; empty = guest */
	char netdrv_pass[64];  /* stored form: "ntlm:<32 hex>" or empty (guest) */
	int netdrv_enabled;    /* 1 when a network drive is configured */
	char afk_password[65]; /* OPTION AFK PASSWORD: FNV-1a hash (hex); empty = none */
} mmb_options;

#define MMB_NTP_DEFAULT_SERVER "pool.ntp.org"
#define MMB_NTP_DEFAULT_PORT   123
/* Default policy: sync at boot once the network is up, unless explicitly
 * disabled with OPTION NTP OFF. */
#define MMB_NTP_AUTO           (-1)

/* Default OPTION PATH: first-party .APP packages ship on the ramdisk (#520). */
#define MMB_APP_PATH_DEFAULT "A:/APPS/"
/* Persistent app folder on the SD card. With the default PATH it is searched
 * first and is where HUB installs, whenever the folder exists (A: is the
 * ramdisk and does not survive a power cycle). */
#define MMB_APP_PATH_SD "C:/APPS/"

/* Default HUB index base (#1525). OPTION HUB URL keeps a trailing '/'. */
#define MMB_HUB_DEFAULT_URL "https://hub.mmcore.dev/"

#define MMB_FK_FILE 0
#define MMB_FK_TCP  1
#define MMB_FK_URL  2 /* OPEN of an http(s) URL: private temp file, read-only */
#define MMB_FM_BOTH 3

/* Read-ahead cache for one open input file (#1205). A network drive (Z:)
 * issues one SMB2 READ PDU per backend call, so the byte-at-a-time LINE INPUT /
 * INPUT# loop used to cost a round trip per character. The cache holds a chunk
 * fetched from `start`; the caller's logical `pos` decides when it is refetched,
 * so seek, ungetc and EOF stay exact. */
typedef struct mmb_vfs_rbuf {
	unsigned char *buf; /* heap buffer, NULL until first refill */
	int cap;            /* allocated capacity */
	int len;            /* valid bytes in buf (0 = empty) */
	unsigned start;     /* file offset of buf[0] */
	unsigned gen;       /* storage generation the bytes came from */
} mmb_vfs_rbuf;

typedef struct mmb_file {
	int open;
	int mode; /* 0 input 1 output 2 append 3 both (TCP default) */
	int pos;
	int kind;  /* MMB_FK_FILE or MMB_FK_TCP */
	int ungot; /* TCP pushback, -1 none */
	char path[128];
	mmb_vfs_rbuf rbuf; /* read-ahead cache for MMB_FK_FILE (#1205) */
} mmb_file;

typedef struct mmb_blit_buf {
	int used;
	int w, h;
	uint32_t *pix; /* user-order RGB888 */
} mmb_blit_buf;

typedef struct mmb_gfx {
	int mode;
	int bits;
	int w, h;
	int pages;
	int write_page;
	int display_page;
	int write_fb;          /* drawing goes to framebuffer */
	int fb_w, fb_h;
	/* HDMI-native pixels (16-bit COLOR16 when DEPTH=16). */
	uint16_t *fb;
	uint16_t *fb_bak;
	mmb_blit_buf blit[MMB_MAX_BLIT];
	struct {
		int used, vis, x, y, layer, w, h;
		int seq; /* SPRITE SHOW sequence, for stable equal-layer ordering */
		int next_x, next_y, has_next;
		uint32_t *pix; /* RGB888 + alpha source */
		uint16_t *npix; /* HDMI-native; 0 = transparent */
		uint16_t *store; /* saved background, native */
	} sprite[MMB_MAX_SPRITE];
	int turtle_on;
	double turtle_x, turtle_y, turtle_hdg;
	int turtle_pen;
	unsigned turtle_pen_col, turtle_fill_col;
	int turtle_filling;
	int turtle_fn;
	int turtle_fx[MMB_TURTLE_MAX];
	int turtle_fy[MMB_TURTLE_MAX];
	unsigned fg, bg;
	int font, font_scale;
	/* HDMI-native page buffers. Every page is a plain pixel plane. They
	 * belong to this interpreter context, so a virtual console's PAGE 0 is
	 * private even while another console is on the shared display (#1432). */
	uint16_t *page[MMB_MAX_PAGES];
	/* Dirty AABB for present_rect coalescing (x0,y0 inclusive; x1,y1 exclusive). */
	int dirty;
	int dirty_x0, dirty_y0, dirty_x1, dirty_y1;
	/* Deferred display-page present (#1402). Per console: a pending frame
	 * must not be flushed by whichever console happens to poll next. */
	int present_pending;
	/* Per-page damage for delta PAGE COPY (#1436). valid marks an AABB that
	 * has been tracked since the last full invalidation; page_gen advances
	 * on every tracked write so a destination can tell whether its last
	 * source is still current. */
	struct {
		int valid;
		int x0, y0, x1, y1;
	} page_damage[MMB_MAX_PAGES];
	unsigned page_gen[MMB_MAX_PAGES];
	int page_copy_src[MMB_MAX_PAGES];
	unsigned page_copy_gen[MMB_MAX_PAGES];
	/* This context is not the console whose screen is shown (#1432). It still
	 * draws into its own page[] buffers, but must never write the shared
	 * framebuffer, its cached text/pixel buffer, or the present flip state.
	 * The session manager updates this on every switch. */
	int background;
} mmb_gfx;

typedef struct mmb_ed_hop {
	int kind; /* 0 insert, 1 delete */
	int pos;
	int len;
	int off;
	int txn;
} mmb_ed_hop;

typedef struct mmb_ed_hist {
	mmb_ed_hop ops[128];
	int n;          /* ops stored (applied + redo tail) */
	int cur;        /* applied op count */
	int pool_n;
	int saved;      /* cur at last save; -1 = dirty */
	int txn;        /* next txn id */
	int typing;     /* last recorded op was a typing run */
	int typing_txn;
	unsigned typing_at;
	char pool[65536];
} mmb_ed_hist;

typedef struct mmb_ed_tab {
	int used;
	char path[128];
	char *buf;   /* growable heap buffer (#1303) */
	int cap;     /* allocated capacity of buf */
	int len;
	int cx, cy, row0, col0;
	int dirty;
	int sel;
	int sel_anchor;
	mmb_ed_hist hist;
} mmb_ed_tab;

typedef struct mmb_editor {
	int active;
	int run_on_exit;
	int wait_continue;
	int run_pending;   /* yielded the screen to a RUN a console switch parked
			    * (#1012); finish it from mmb_editor_poll() */
	int saved_mode;
	int saved_bits;
	int ntabs;
	int cur;
	int menu_open;     /* dropdown visible */
	int menu;          /* 0 File 1 Edit 2 Run 3 Theme 4 Help */
	int menu_item;
	int dialog;        /* 0 none 1 open 2 saveas 3 help */
	char dlg[128];
	int dlglen;
	char status[80];
	mmb_ed_tab tab[MMB_ED_TABS];
} mmb_editor;

/* g_audio volume before any PLAY VOLUME / persisted setting has been applied.
 * settings_finish() and PLAY VOLUME only ever store 0..100, so a negative
 * value is an unambiguous "never set" signal: JUKE seeds 100 for it while
 * leaving an intentional 0 (a persisted or in-session mute) alone (#1163). */
#define MMB_AUDIO_VOL_UNSET (-1)

typedef struct mmb_audio {
	int playing; /* 0 none 1 mp3 2 mod 3 xm 4 tone */
	int paused;
	int vol_l, vol_r; /* 0..100, or MMB_AUDIO_VOL_UNSET before first set */
	unsigned samples_decoded;
	char name[128];
	/* Virtual console that started the current playback (-1 = none). A
	 * program that ends on another console must not silence this one's
	 * music (#805). PLAY STOP stays global: it clears the engine for every
	 * console, matching the single shared audio resource (#620). */
	int owner;
} mmb_audio;

/* Trace-cache slot (#1013). The cache is keyed by a pointer into this
 * interpreter instance's tokenized program buffer, so it must live in the
 * instance: a shared table let one console's compiled statement entries (with
 * variable pointers bound to that console) alias another console's, freezing
 * its variables. */
#define MMB_TC_SLOTS 256
/* The table starts at MMB_TC_SLOTS and doubles on demand (#1369). A flat
 * 4096-slot table would add more than 1 MB per console (mmb_tc_ent is a few
 * hundred bytes), so a program that never needs the room keeps paying only
 * for the inline base.  MMB_TC_CODE grew for expression-index array accesses
 * and compound IF conditions (#1370). */
#define MMB_TC_MAX_SLOTS 4096
#define MMB_TC_CODE  64
#define MMB_TC_VARS  8
#define MMB_TC_CONST 8
/* Failed compiles live in a compact negative set instead of taking a full
 * slot, so setup code that cannot be cached cannot crowd out hot statements.
 * A negative entry is a key plus the binding generation it failed at. */
#define MMB_TC_NEG_SLOTS 256
#define MMB_TC_NEG_MAX_SLOTS 4096

/* One SELECT CASE nesting level (#1299).  The value is owned by the frame
 * (str) when the selected expression is a string.  ``skipped`` means this
 * SELECT itself was reached only through skipped code, so its expression was
 * never evaluated and its CASE arms must not be. */
typedef struct mmb_selframe {
	mmb_val val;
	char *str;
	int active;    /* a CASE arm has matched */
	int skip;      /* statements in this SELECT are being skipped */
	int skipped;   /* whole SELECT lies in skipped code */
} mmb_selframe;

typedef struct mmb_tc_ent {
	const char *key;
	const char *endp;
	uint8_t code[MMB_TC_CODE];
	int ncode;
	mmb_var *vp[MMB_TC_VARS];
	unsigned vgen[MMB_TC_VARS]; /* binding generation of each vp (#1368) */
	int nvp;
	double c[MMB_TC_CONST];
	int64_t ci[MMB_TC_CONST]; /* T_INT constants keep full 64-bit precision */
	uint8_t ctype[MMB_TC_CONST];
	int nc;
	/* Resolved target of a cached `IF ... THEN GOTO/GOSUB` (#1370).  The
	 * program text (and therefore both label and line-number tables) is
	 * fixed while an entry is live; re-tokenizing invalidates the cache. */
	int branch_pc;
	int8_t state;
	/* Second-chance bit used when a full table has to evict a cold entry. */
	uint8_t ref;
	/* G.var_gen when this entry last failed to compile.  A later binding
	 * change (DIM/LOCAL) makes the statement worth retrying, without any
	 * full-cache flush (#1368).  Failed compiles now live in the negative
	 * set; kept here so the entry layout (and padding) does not change. */
	unsigned fail_gen;
} mmb_tc_ent;

/* One key that failed to compile at binding generation ``fail_gen`` (#1369).
 * The statement is not compiled again until G.var_gen changes, exactly like
 * the old state == -1 slot, but it costs 16 bytes instead of 256. */
typedef struct mmb_tc_neg {
	const char *key;
	unsigned fail_gen;
} mmb_tc_neg;

/* Program-metadata tables (#1303): labels, SUBs and CONSTs were fixed-size
 * arrays; they are heap tables that grow with the program. */
typedef struct mmb_label {
	char name[MMB_MAX_NAME];
	int pc;
	int used;
} mmb_label;

typedef struct mmb_sub {
	char name[MMB_MAX_NAME];
	int line_pc;
	int is_func;
	int used;
	int nargs;
	int ret_sid;
	int ret_type; /* T_NUM/T_INT/T_STR return type for functions */
	int arg_sid[MMB_MAX_SUB_ARGS];
	int arg_type[MMB_MAX_SUB_ARGS]; /* declared scalar type, 0 = from name */
	char args[MMB_MAX_SUB_ARGS][MMB_MAX_NAME];
} mmb_sub;

typedef struct mmb_const {
	char name[MMB_MAX_NAME];
	int type;
	mmb_val val;
	char *s;
	int used;
} mmb_const;

/* One chunk of the expression-temporary bump arena.  The chunk list is owned
 * by the console context (mmb.arena) so two consoles never share temporaries
 * (#1351). */
typedef struct mmb_achunk {
	struct mmb_achunk *next;
	unsigned used, size;
} mmb_achunk;

/* Expression-temporary arena high-water mark. */
typedef struct mmb_arena_save {
	void *chunk;
	unsigned used;
} mmb_arena_save;
void mmb_arena_mark(mmb_arena_save *m);
void mmb_arena_release(mmb_arena_save *m);
/* Release every arena chunk of the current context (console reset/destroy). */
void mmb_arena_free(void);
/* Release the current context's STRUCT function-return staging buffer (#1496). */
void mmb_func_ret_blob_free(void);

/* What a captured frame resumes on.  Position is restored from run_pc,
 * branch_pc/branch_pos and p; the kind records which of those owns the resume
 * so a later push/pop can dispatch without re-inferring it. */
enum mmb_resume_kind {
	MMB_RESUME_P = 0,       /* continue the current line at G.p */
	MMB_RESUME_BRANCH_PC,   /* jump to branch_pc */
	MMB_RESUME_BRANCH_POS   /* resume inside run_pc at branch_pos */
};

/* Complete execution state for one nested entry: everything the interpreter
 * must put back after a handler, FUNCTION call or SUB call returns.  It is
 * deliberately a plain value type (no heap), so capture/restore are struct
 * copies and are safe on the interrupt path.
 *
 * It sits beside the gosub_* side arrays rather than embedding them: the side
 * arrays are indexed by gosub_sp and shared with the call-frame protocol, so
 * moving them here would change every call site.  See exec_frame.c.
 *
 * Excluded on purpose: running and end_req (an END inside a nested body must
 * stop the whole program, #1343), gosub_sp and the gosub/call arrays (owned
 * by the call-frame push/pop), the ctrl/for/sel stack contents (only their
 * depths are framed; the arrays stay shared), and acc_* / ON ERROR jump state
 * (a cache and a longjmp landing, not restorable from a plain snapshot). */
typedef struct mmb_exec_frame {
	/* Program position */
	int run_pc;
	int branch_pc;
	const char *branch_pos;
	const char *p;
	enum mmb_resume_kind resume;

	/* Block IF */
	int if_depth;
	unsigned char if_stack[MMB_MAX_IF_DEPTH];
	int if_pc_stack[MMB_MAX_IF_DEPTH];
	int if_shadow;

	/* One-line IF */
	int if_inline;
	int if_armed;
	int if_inline_keep;

	/* SELECT CASE */
	int sel_sp;
	int sel_base;

	/* DO/WHILE and FOR */
	int ctrl_sp;
	int for_sp;
	int loop_seq;

	int dim_local;

	/* Expression-temporary high-water mark. */
	mmb_arena_save arena;
} mmb_exec_frame;

/* Why a nested body is running.  Kept for call-site clarity and future
 * per-kind policy; the frame restore is the same for all of them. */
enum mmb_nested_kind {
	MMB_NESTED_GOSUB = 0,   /* GOSUB, SUB/FUNCTION body, event handler */
	MMB_NESTED_EVENT        /* reserved for call sites that need to differ */
};

void mmb_frame_capture(mmb_exec_frame *f);
void mmb_frame_enter(void);
void mmb_frame_restore(mmb_exec_frame *f);
void mmb_frame_restore_nested(mmb_exec_frame *f);
void mmb_run_nested(void (*body)(void *), void *arg, enum mmb_nested_kind kind);
/* Branch-aware nested entry used by EXECUTE: push/enter, then either an exact
 * pop (discard the island) or a drop (the body restored the caller itself). */
void mmb_nested_push(void);
mmb_exec_frame *mmb_nested_top(void);
void mmb_nested_pop_exact(void);
void mmb_nested_drop(void);
void mmb_nested_unwind(void);
void mmb_nested_set_p(const char *p);
mmb_arena_save *mmb_nested_arena(void);
void mmb_sel_truncate(int depth);

typedef struct mmb {
	const mmb_platform *plat;
	jmp_buf errjmp;
	char err[160];
	char out[MMB_OUT_LEN];
	int outn;
	const char *p;
	mmb_options opt;
	mmb_var *vars;   /* growable variable table (#1303) */
	int vars_cap;
	int nvars;
	int dim_used;
	/* Monotonic binding-generation counter (#1368).  Every slot free,
	 * reuse or rebind takes a fresh value, stored in mmb_var.gen; caches
	 * validate a held pointer against it.  It also lets a failed
	 * trace-cache compile be retried once the binding set changes. */
	unsigned var_gen;
	mmb_sdef sdef[MMB_MAX_STRUCT_TYPES];
	int nstruct;
	int acc_on;
	int acc_mtype;
	int acc_moff;
	int acc_msize;
	int acc_sid;
	int acc_base_nidx;
	int acc_base_idx[MMB_MAX_DIMS];
	/* Expression-temporary arena for this console. The chunks are allocated
	 * lazily and retained across program lines/runs; mmb_arena_free() returns
	 * them when the context is reset or destroyed (#1351). */
	mmb_achunk *arena;
	mmb_achunk *arena_cur;
	/* Staging copy for a STRUCT FUNCTION return (#1496). The callee's local
	 * blob is freed when its frame is popped, so the value is copied here
	 * first. Grown on demand: a TYPE may be far larger than the old fixed
	 * 64 KB buffer. Dynamic STRING members keep their pool blocks alive
	 * here (owned by the staging record), so the TYPE and the record that
	 * owns those blocks are tracked together. Freed by
	 * mmb_func_ret_blob_free(). */
	unsigned char *func_ret_blob;
	int func_ret_blob_cap;
	int func_ret_blob_sid; /* -1 = no record stored */
	/* Program store (#1303): heap-owned arrays that grow on demand. Each
	 * line is individually strdup'd, so insert/delete move pointers only.
	 * prog_num is kept sorted; lookups use binary search. */
	char **prog;
	int *prog_num;
	int prog_cap;
	int nprog;
	char current_prog[MMB_PROG_NAME];
	int running;
	/* END/STOP requested.  Unlike running, a FUNCTION/SUB body does not
	 * restore this on return, so an END inside a call stops the program
	 * (#1343).  Cleared when a fresh RUN starts. */
	int end_req;
	int run_suspended;      /* virtual-console switch suspended RUN */
	int for_sp;
	struct {
		char var[MMB_MAX_NAME];
		mmb_var *vp;
		int off;
		int64_t to, step;
		/* Evaluated float bounds for fractional/mixed STEP (#1280).
		 * Integer-only ranges keep the exact int64 path. */
		double to_f, step_f, cur_f;
		int float_loop;
		int line, stmt;
		int for_pc;    /* pc of the FOR statement (EXIT/CONTINUE, #997) */
		const char *pos; /* same-line loop-body resume, else NULL (#997) */
		int end_line; /* matching NEXT pc, from jmp_next (#992) */
		int next_pc;  /* matching NEXT statement pc, same-line scan (#1004) */
		const char *next_pos;  /* matching NEXT statement pointer (#1004) */
		const char *after_pos; /* statement after that NEXT, else NULL (#1004) */
		int if_depth;  /* block IF depth when the loop was entered (#1273) */
		int sel_depth; /* SELECT depth when the loop was entered (#1299) */
		int seq;       /* creation order across FOR/DO/WHILE (#1300) */
	} forstack[16];
	mmb_gfx gfx;
	mmb_file files[MMB_MAX_FILES + 1];
	mmb_editor ed;
	char cwd[128];
	int drive;             /* 'A'..'H', default 'A' (ramdisk) */
	/* Per-console working directory. The VFS node table and the FAT mount
	 * table are machine-global, but where each console is looking is session
	 * state, so it lives here rather than in file-scope statics. */
	int cwd_node[2];                   /* A: (0) / B: (1) ramdisk node */
	char cwd_path[MMB_MAX_DRIVES][128]; /* C:.. physical, letter - 'A' */
	int data_line, data_pos;
	int data_off;          /* byte offset of the next item in prog[data_line] (#990) */
	int gosub_sp;
	int cur_sub;           /* executing SUB/FUNCTION index, -1 outside */
	int gosub_sub[MMB_MAX_GOSUB]; /* cur_sub saved per call frame */
	int gosub_stack[MMB_MAX_GOSUB];
	const char *gosub_pos[MMB_MAX_GOSUB]; /* same-line resume after a call (#1276) */
	int gosub_event[MMB_MAX_GOSUB];
	int gosub_nsave[MMB_MAX_GOSUB];
	char gosub_saven[MMB_MAX_GOSUB][MMB_MAX_SUB_ARGS][MMB_MAX_NAME];
	mmb_val gosub_savev[MMB_MAX_GOSUB][MMB_MAX_SUB_ARGS];
	mmb_val func_ret;
	int branch_pc;         /* GOTO/GOSUB/RETURN/loop control */
	const char *branch_pos;/* mid-line resume at branch_pc, else NULL (#1004) */
	const char *stmt_start;/* token start of the statement being executed */
	int run_pc;            /* current program line index */
	int on_error_pc;       /* ON ERROR GOTO target, -1 when inactive */
	int error_active;      /* handling a trapped runtime error */
	int err_resume_pc;     /* line that raised the trapped error */
	int error_skip;        /* ON ERROR SKIP/IGNORE: 0 abort, -1 ignore,
				* >0 statements still tolerated */
	int error_skip_base;   /* RUN fallback when no explicit ON ERROR mode:
				* -1 OPTION ERROR CONTINUE, 0 ABORT */
	int skip_stmt_valid;   /* stmt_errjmp has the current statement */
	int skip_line_valid;   /* skip_errjmp has the current line */
	int mm_errno;          /* MM.ERRNO: 0 when no trapped error */
	char mm_errmsg[160];   /* MM.ERRMSG$: last trapped error text */
	jmp_buf run_errjmp;    /* setjmp target while a handler is active */
	jmp_buf skip_errjmp;   /* line-level SKIP/IGNORE landing */
	jmp_buf stmt_errjmp;   /* statement-level SKIP/IGNORE landing */
	int ctrl_sp;
	struct {
		int type;          /* 1=while 2=do 3=if 4=select */
		int line_pc;
		int skip;          /* skip statements on this line */
		int endif_pc;      /* for if/select */
		/* A DO that does not start its line resumes at its own statement
		 * on loop-back, and carries the matching LOOP location so EXIT /
		 * CONTINUE DO work without a line-granular jump entry (#1329). */
		int mid_line;
		const char *pos;        /* DO statement pointer, loop-back resume */
		int loop_pc;            /* matching LOOP line, -1 when unknown */
		const char *loop_pos;   /* matching LOOP statement, else NULL */
		const char *after_loop; /* statement after that LOOP, else NULL */
		int if_depth;      /* block IF depth when the loop was entered (#1273) */
		int sel_depth;     /* SELECT depth when the loop was entered (#1299) */
		int seq;           /* creation order across FOR/DO/WHILE (#1300) */
	} ctrlstack[MMB_MAX_CTRL];
	/* Per-nesting-level block IF state (#1273).  Each entry is one active
	 * IF ... END IF block; the top entry owns the current skip decision. */
	unsigned char if_stack[MMB_MAX_IF_DEPTH];
	int if_pc_stack[MMB_MAX_IF_DEPTH]; /* line that opened each block IF */
	int if_depth;
	/* One-line IF ... THEN selected a branch and still owns the rest of the
	 * line: 0 = none, 1 = THEN part (stop at ELSE), 2 = ELSE part (#1276). */
	int if_inline;
	int if_armed;          /* if_inline was just set; run the arm statements */
	/* A SUB/FUNCTION return restored the caller's one-line IF state; the
	 * callee's END line must not clear it (#1295). */
	int if_inline_keep;
	/* Skipped block IFs need only a count, not per-level state, so a deeply
	 * nested false branch cannot hit the executed-IF depth limit (#1301). */
	int if_shadow;
	/* SELECT CASE nesting stack (#1299).  sel_base isolates a SUB/FUNCTION
	 * call: frames below it belong to the caller and are invisible until the
	 * call returns. */
	mmb_selframe selstack[MMB_MAX_SELECT];
	int sel_sp;
	int sel_base;
	int loop_seq;          /* monotonically increasing loop frame order (#1300) */
	char *func_ret_s;
	char *gosub_ss[MMB_MAX_GOSUB][MMB_MAX_SUB_ARGS];
	int gosub_nlocal[MMB_MAX_GOSUB];
	mmb_localsave gosub_local[MMB_MAX_GOSUB][MMB_MAX_LOCALS];
	unsigned char gosub_if_stack[MMB_MAX_GOSUB][MMB_MAX_IF_DEPTH];
	int gosub_if_pc_stack[MMB_MAX_GOSUB][MMB_MAX_IF_DEPTH];
	int gosub_if_depth[MMB_MAX_GOSUB];
	int gosub_if_inline[MMB_MAX_GOSUB];
	/* The rest of the one-line IF owner: an arm may already be running when
	 * an interrupt or nested call checkpoints the caller, so save these
	 * beside if_inline instead of clearing them for the callee (#1353). */
	int gosub_if_armed[MMB_MAX_GOSUB];
	int gosub_if_inline_keep[MMB_MAX_GOSUB];
	/* Caller's skipped-nested-IF count.  An interrupt handler can run between
	 * lines in the middle of a skip, so the count must survive the call
	 * (#1342). */
	int gosub_if_shadow[MMB_MAX_GOSUB];
	/* Loop frames owned by the caller: a SUB/FUNCTION/GOSUB that returns
	 * (EXIT SUB, END SUB, RETURN) must drop the DO/WHILE and FOR frames it
	 * opened, or the caller resumes with a stale frame (#1297). */
	int gosub_ctrl_sp[MMB_MAX_GOSUB];
	int gosub_for_sp[MMB_MAX_GOSUB];
	/* Caller SELECT frames below sel_base are left in place; only the
	 * depth/base pair needs saving (#1299). */
	int gosub_sel_sp[MMB_MAX_GOSUB];
	int gosub_sel_base[MMB_MAX_GOSUB];
	int nconst;
	mmb_const *consts;
	int consts_cap;
	int nsubs;
	mmb_sub *subs;
	int subs_cap;
	/* Case-insensitive name index into G.subs: open addressing, each slot
	 * holds si+1 (0 = empty). Built lazily and kept in step with
	 * sub_register()/subs_clear() so sub_find() is O(1) (#1418). */
	int *sub_hash;
	int sub_hash_cap;
	int in_sub;            /* executing inside sub body */
	int home_prompt;       /* CLS/app exit: next prompt has no leading CR/LF
				* (consumed by mmb_front_prompt, #957) */
	int quit_requested;    /* QUIT: host app should exit its main loop */
	int print_x;           /* PRINT/LOCATE cursor X in pixels */
	int print_y;           /* PRINT/LOCATE cursor Y in pixels */
	int print_locate;      /* next PRINT emits cursor positioning first */
	int64_t timer_base;    /* TIMER = n  →  TIMER reports now-ms minus this */
	uint32_t rnd_seed;
	char date_s[16];
	char time_s[16];
	int clk_y, clk_mo, clk_d, clk_h, clk_mi, clk_s;
	unsigned clk_ms;
	int dim_local;
	char on_key[MMB_MAX_NAME];
	char on_keydown[MMB_MAX_NAME];   /* ON KEYDOWN held-set handler */
	struct {
		int code;
		char sub[MMB_MAX_NAME];
	} on_key_ascii[MMB_MAX_ONKEY];   /* ON KEY ascii, sub handlers */
	char on_mouseclick[MMB_MAX_NAME]; /* ON MOUSECLICK / ON MOUSEDOWN handler */
	char on_mousemove[MMB_MAX_NAME];  /* ON MOUSEMOVE handler */
	char on_mouseup[MMB_MAX_NAME];    /* ON MOUSEUP handler */
	int tick_busy;
	struct {
		int period;
		char sub[MMB_MAX_NAME];
		unsigned last;
	} tick[MMB_MAX_TICK];
	int inkey_q[MMB_INKEY];
	int inkey_r, inkey_w, inkey_n;
	/* Bumped whenever the queue changes (push or drop). The general ON KEY
	 * handler fires once per change, so an unread key is not re-dispatched
	 * at every statement/wait-loop boundary. */
	int inkey_gen, on_key_gen;
	int keydown[6];
	int nkeydown;
	/* Bumped only when the held set actually changes (a new key goes down or
	 * a held key goes up). OS auto-repeat republishes the same set, so it
	 * does not bump this and the ON KEYDOWN handler does not re-fire. */
	int keydown_gen, on_keydown_gen;
	int nlabels;
	mmb_label *labels;
	int labels_cap;
	struct {
		unsigned t0_ms;
		unsigned stmt;
		unsigned match;
		unsigned expr;
		unsigned find_var;
		unsigned check_break;
		unsigned gfx_present;
		unsigned tcache_hit;
		unsigned tcache_comp;
		unsigned tcache_bad;
	} prof;
	/* Per-console interpreter run state (formerly file statics in core.c)
	 * so multiple interpreter contexts can suspend and resume. The jump
	 * tables are heap arrays grown alongside the program (#1303). */
	int *jmp_wend;
	int *jmp_loop;
	int *jmp_next;
	int *jmp_endsub;
	int *jmp_else;
	int *jmp_endif;
	int *jmp_endsel;
	int jmp_cap;           /* allocated capacity of the jump tables (#1303) */
	int jmp_ready;
	int run_preserve_vars;
	/* mmb_run_nested saves each caller frame here so the single pop path can
	 * restore it, including after an ON ERROR longjmp unwinds the C stack. */
	mmb_exec_frame nested_frame[MMB_MAX_NESTED];
	int nested_depth;
	/* Heap-allocated tokenized EXECUTE bodies, indexed by nested depth.  A
	 * same-line FOR that dynamic code opens records a resume pointer into
	 * this buffer, so it must stay alive until the loop finishes and must
	 * be released when an error unwinds the entry (#1364). */
	char *exec_body[MMB_MAX_NESTED];
	int prog_dirty;        /* program text changed since last tokenize (#992) */
	int prog_ready;        /* tokenizer + jump tables are current (#992) */
	int break_primed;      /* rate limiter for mmb_check_break's heavy work (#988) */
	unsigned break_ms;     /* last time the heavy break poll ran */
	/* Tokenized program buffer, owned by this instance (#1013). A single
	 * file-scope buffer let two consoles running the same program tokenize
	 * onto the same addresses, aliasing each other's trace-cache entries. */
	char *tprog;
	int tcap;              /* capacity of tprog, in MMB_LINE_LEN lines */
	int tok_ready;         /* tprog holds the current program text */
	char tline[MMB_LINE_LEN]; /* immediate-mode tokenize buffer (#1013) */
	/* Trace cache for this instance (#1013); see mmb_tc_ent above. The
	 * active table is tcache_base until a program needs more slots, when it
	 * moves to a heap table (tcache) that grows by doubling (#1369). */
	mmb_tc_ent *tcache;
	unsigned tcache_cap;  /* slots in the active table (power of two) */
	unsigned tcache_used; /* occupied slots, including stale bindings */
	unsigned tcache_hand; /* clock eviction hand for a full table */
	mmb_tc_neg *tcneg;    /* active negative set, same inline/heap scheme */
	unsigned tcneg_cap;
	unsigned tcneg_used;
	mmb_tc_ent tcache_base[MMB_TC_SLOTS];
	mmb_tc_neg tcneg_base[MMB_TC_NEG_SLOTS];
} mmb;

/* Virtual consoles: one interpreter context per console. The active context
 * is selected by the session manager, so all existing interpreter code keeps
 * using G unchanged. Contexts are heap-allocated (each is ~2 MB) to stay
 * inside Circle's kernel BSS budget. MMB_MAX_CONSOLES lives in mmbasic.h. */
extern mmb *g_mmb[MMB_MAX_CONSOLES];
extern mmb *g_cur;
extern int g_console;
#define G (*g_cur)

/* The audio engine is a single machine resource shared by every console, so
 * its status is global rather than a field of the per-console mmb. */
extern mmb_audio g_audio;

/* Virtual-console suspension handshake (session.c / core.c). */
int mmb_console_switch_pending(void);
int mmb_program_suspended(void);
void mmb_resume_program(void);

/* Background yield callbacks (core.c / session.c, #858). mmb_bg_console_enter()
 * selects `console` as the active interpreter context so a registered callback
 * can touch that console's per-console app state; mmb_bg_console_leave()
 * restores the real active console. Enter returns 0 (and the callback must do
 * nothing) when the console is already active or has no context. */
int mmb_bg_console_enter(int console);
void mmb_bg_console_leave(void);

void mmb_error(const char *msg);
void mmb_syntax(void);
void mmb_skip_sp(void);
int mmb_normalize_newlines(char *buf, int len);
int mmb_match(const char *kw);
int mmb_match_exact(const char *kw);
void mmb_expect(char c);
int mmb_is_ident(char c);
int mmb_is_ident_start(char c);
int mmb_is_digit(char c);
void mmb_ident(char *dst, int dstsz);
int mmb_type_suffix(char *name); /* strips $ % ! and returns type, 0 if none */
int sprintf(char *str, const char *fmt, ...);
mmb_val mmb_expr(void);
mmb_val mmb_num_val(double f);
mmb_val mmb_int_val(int64_t i);
mmb_val mmb_str_val(const char *s);
mmb_val mmb_str_valn(const char *s, int n);
mmb_val mmb_arena_val(char *p);
void mmb_str_reset(void);
void mmb_strpool_reset(void);

char *mmb_tmp_alloc(int n);
char *mmb_str_alloc(int n);
void mmb_str_free(char *p);
char *mmb_str_empty(void);
char *mmb_read_line(int hide);
char *mmb_str_set(char **slot, const char *s, int len, int maxlen, const char *what);
char *mmb_str_append(char **slot, const char *s, int len, int maxlen, const char *what);
void mmb_val_own(mmb_val *v, char **slot, int maxlen, const char *what);
double mmb_as_float(mmb_val v);
int64_t mmb_as_int(mmb_val v);
void mmb_need_num(mmb_val v);
mmb_val mmb_json_query(const char *js, const char *path);
void mmb_cmd_json_parse(void);
mmb_val mmb_json_stringify(mmb_val v);
/* Fill a TYPE record (sid, already zeroed, G.sdef[sid].total bytes) from JSON
 * using the same mapping as JSON_PARSE. Returns 0 on success, -1 on malformed
 * JSON and -2 when the root is not a JSON object. */
int mmb_json_parse_struct(int sid, const char *js, unsigned char *rec);
void mmb_print_val(mmb_val v);
void mmb_out(const char *s);
void mmb_out_flush(void);
int mmb_print_font_w(void);
int mmb_print_font_h(void);
void mmb_print_cursor_goto(int px, int py);
void mmb_print_locate_pending(void);
int mmb_print_try_at(void);
void mmb_print_track(const char *s, unsigned n);
void mmb_cmd_locate(void);
void mmb_outf(const char *fmt_num, int64_t n); /* simple integer out */

/* Release version baked at build time (MMB_VERSION, e.g. v0.312.0-5-gabc).
 * The HUB compares minver against this. mmb_release_version_set() is a host
 * test hook (the MMCORE_RELEASE_VERSION environment variable also overrides
 * it on the native builds); normal code never calls the setter. */
const char *mmb_release_version(void);
void mmb_release_version_set(const char *version);
void mmb_prof_reset(void);
void mmb_prof_report(void);

/* Opt-in per-statement wall-time profiler. Off unless MMB_STMTPROF is set.
 * mmb_stmtprof_active is 1 only while a profiled RUN is in progress. */
extern int mmb_stmtprof_active;
void mmb_stmtprof_env_init(void);
void mmb_stmtprof_run_begin(void);
void mmb_stmtprof_run_end(void);
int mmb_stmtprof_enter_slow(void);
int mmb_stmtprof_enter_break(void);
void mmb_stmtprof_leave(void);
void mmb_stmtprof_note_uncached(void);
void mmb_stmtprof_hit_builtin(int id);
void mmb_stmtprof_hit_sub(const char *name);
int mmb_stmtprof_depth(void);
void mmb_stmtprof_set_depth(int depth);

unsigned long long mmb_now_us(void);
void mmb_frame_prof_env_init(void);
void mmb_frame_prof_run_begin(void);
void mmb_frame_prof_run_end(void);
void mmb_frame_prof_draw_begin(void);
void mmb_frame_prof_draw_end(void);
void mmb_frame_prof_present_begin(void);
void mmb_frame_prof_present_end(void);
void mmb_frame_prof_wait_begin(void);
void mmb_frame_prof_wait_end(void);
void mmb_frame_prof_stmt_tick(void);
void mmb_frame_prof_set_output_path(const char *path);
void mmb_tokenize_program(void);
void mmb_tok_release(void); /* free the instance-owned tokenized program (#1013) */
const char *mmb_tok_line(int pc);
const char *mmb_tok_immediate(const char *src);
int mmb_kw_id(const char *kw);
const char *mmb_kw_name(int id);
void mmb_tokenize_text(const char *src, char *dst, int dstsz);
int mmb_match_token(const char *kw);
int mmb_tok_expand(char *dst, int dstsz);
void mmb_clear_vars(int keep_options);
void mmb_local_restore(int g);
void mmb_vars_rehash(void);
mmb_var *mmb_find_var(const char *name, int type, int create, int nidx, int *idx);
/* Non-throwing O(1) lookup for the trace-cache compiler (#1385): resolve
 * `name` through the same name hash and type rules as mmb_find_var(), but
 * return NULL instead of raising or creating.  A miss means "not a variable"
 * (a user function, constant or struct path) and lets the caller bail to the
 * interpreter. */
mmb_var *mmb_lookup_var_nothrow(const char *name, int type);
/* Type that a bare (unsuffixed) name denotes in the executing call frame
 * (#1315): the nearest visible LOCAL binding, else a parameter of the nearest
 * enclosing SUB/FUNCTION. -1 when the name is not scoped, 0 when it is an
 * untyped parameter (the OPTION default type applies). */
int mmb_bare_name_type(const char *name);
/* Resolve a variable reference parsed from source, caching the binding per
 * source-token address so a repeat execution skips the hash lookup (#1002). */
mmb_var *mmb_find_var_ref(const char *ref, const char *name, int type, int create,
			  int nidx, int *idx);
void mmb_do_assign_ref(const char *ref, const char *name, int type_hint, int nidx,
		       int *idx, mmb_val val);
void mmb_resolve_invalidate(void);
int mmb_var_offset(mmb_var *v, int nidx, const int *idx);
int mmb_elem_off(mmb_var *v, int nidx, const int *idx);
int mmb_parse_var_ref(char *name, int *nidx, int *idx);
mmb_val mmb_load_var(mmb_var *v, int off);
void mmb_store_var(mmb_var *v, mmb_val val);
mmb_var *mmb_lookup_struct_var(const char *name);
void mmb_bind_struct_var(const char *name, int sid);
void mmb_tcache_invalidate(void);
int mmb_tcache_try_let(void);
int mmb_tcache_try_if(void);
int mmb_tcache_try_cond(mmb_val *out);
int mmb_tcache_try_args(mmb_val *out, int maxn, int *nvals);
int mmb_tcache_try_call_args(mmb_val *out, int maxn, int *nvals);
void mmb_if_push_block(int cond);
void mmb_cmd_print(void);
void mmb_cmd_dim(void);
void mmb_cmd_redim(void);
void mmb_cmd_common(void);
void mmb_cmd_swap(void);
void mmb_struct_clear(void);
void mmb_struct_prepare(void);
int mmb_struct_lookup(const char *name);
mmb_sdef *mmb_struct_def(int idx);
int mmb_try_struct_fun(mmb_val *out);
void mmb_cmd_type(void);
void mmb_cmd_end_type(void);
void mmb_cmd_struct(void);
void mmb_cmd_list_type(void);
unsigned char *mmb_struct_elem(mmb_var *v, int off);
/* Dynamic TYPE STRING member helpers (#1512). A slot holds a pointer and an
 * ownership tag; store frees the previous value and copies (honouring a
 * maximum), copy/free walk whole records including member arrays and nested
 * TYPEs. */
void mmb_struct_str_store(unsigned char *slot, const char *s, int max, int owner,
			  const char *what);
const char *mmb_struct_str_get(const unsigned char *slot);
void mmb_struct_free_record(unsigned char *rec, int sid);
void mmb_struct_free_array(unsigned char *blob, int sid, int nrec);
void mmb_struct_copy_record(unsigned char *dst, const unsigned char *src, int sid,
			    int owner);
int mmb_try_parse_arrview(mmb_arrview *out);
double mmb_arrview_get(mmb_arrview a, int i);
void mmb_arrview_set(mmb_arrview a, int i, double x);
int mmb_arrview_int(mmb_arrview a, int i);
int mmb_struct_resolve(mmb_var *v, const char *path, int nidx, const int *idx);
int mmb_decode_part(const char *s, int len, char *name, int *nidx, int *idx);
void mmb_struct_store_member(mmb_var *v, int eoff, mmb_val val);
mmb_val mmb_struct_load_member(mmb_var *v, int eoff);
void mmb_cmd_local(void);
void mmb_cmd_static(void);
void mmb_cmd_error(void);
void mmb_cmd_memory(void);
void mmb_cmd_randomize(void);
void mmb_cmd_inc(void);
void mmb_cmd_dec(void);
void mmb_cmd_cat(void);
void mmb_cmd_on(void);
void mmb_cmd_mouse(void);
void mmb_mouse_reset_all(void);
int mmb_mouse_cursor_type_from_name(const char *name);
int mmb_mouse_cursor_type_count(void);
const char *mmb_mouse_cursor_type_name(int type);
void mmb_mouse_cursor_set_on(int on);
void mmb_mouse_cursor_set_type(int type);
void mmb_mouse_cursor_refresh(void);
void mmb_mouse_cursor_present(const uint16_t *pg, int w, int h);
void mmb_mouse_cursor_reset_all(void);
int mmb_mouse_cursor_art(int type, int *w, int *h, int *hot_x, int *hot_y,
			 const char *const **rows);
int mmb_mouse_take_event(int *x, int *y, int *button);
void mmb_cmd_continue(void);
void mmb_cmd_exit(void);
void mmb_cmd_mid(void);
void mmb_cmd_lset(void);
void mmb_cmd_rset(void);
void mmb_cmd_bit(void);
void mmb_cmd_byte(void);
void mmb_cmd_execute(void);
void mmb_cmd_array(void);
void mmb_cmd_sort(void);
void mmb_cmd_clear(void);
void mmb_cmd_new(void);
void mmb_cmd_list(void);
void mmb_cmd_run(void);
void mmb_cmd_end(void);
void mmb_cmd_chain(void);
void mmb_cmd_resume(void);
int mmb_parse_target(void);
void mmb_cmd_if(void);
void mmb_cmd_for(void);
void mmb_cmd_next(void);
void mmb_cmd_option(void);
void mmb_cmd_help(void);
void mmb_ihelp_open(const char *topic);
int mmb_in_ihelp(void);
const char *mmb_ihelp_key(char c);
void mmb_ihelp_poll(void);
int mmb_help_topic_count(void);
const char *mmb_help_topic_name(int i);
const char *mmb_help_topic_text(int i);
int mmb_help_topic_kind(int i);
int mmb_help_lookup(const char *name);
int mmb_help_alias_count(void);
const char *mmb_help_alias_name(int i);
const char *mmb_help_alias_canon(int i);
void mmb_cmd_math(void);
int mmb_try_math_fn(mmb_val *out);
void mmb_cmd_graphics(const char *kw);
void mmb_cmd_files(const char *kw);
void mmb_cmd_files_ui(void);
int mmb_in_files(void);
int mmb_files_take_prompt(void);
const char *mmb_files_key(char c);
void mmb_files_poll(void);
const char *mmb_files_resume(void);
const char *mmb_files_on_editor_exit(void);
void mmb_files_close(void);
void mmb_package_wiz_open(void);
int mmb_in_package(void);
const char *mmb_package_key(char c);
void mmb_package_poll(void);
void mmb_cmd_play(void);
void mmb_cmd_beep(void);
void mmb_cmd_juke(void);
int mmb_in_juke(void);
/* Non-zero while the JUKE queue is playing, even with its screen closed. */
int mmb_juke_playing(void);
const char *mmb_juke_key(char c);
void mmb_juke_close(void);
void mmb_juke_poll(void);
void mmb_cmd_load(void);
void mmb_cmd_edit(void);
void mmb_cmd_open(void);
void mmb_cmd_close(void);
int mmb_file_is_tcp(int fn);
int mmb_tcp_any_open(void);
int mmb_tcp_owner(void);
int mmb_tcp_claim(void);
void mmb_tcp_release(void);
char *mmb_tcp_in_use_text(char *buf);
void mmb_tcp_in_use(void);
void mmb_file_close_n(int fn);
void mmb_close_tcp_files(void);
void mmb_close_tcp_files_all(void);
int mmb_file_read(int fn, char *buf, int nch);
void mmb_file_write(int fn, const char *buf, unsigned n);
void mmb_cmd_chdir(void);
void mmb_cmd_mkdir(void);
void mmb_cmd_rmdir(void);
void mmb_cmd_kill(void);
void mmb_cmd_copy(void);
void mmb_cmd_xfer(void);
void mmb_cmd_name(void);
void mmb_cmd_cat_file(const char *arg);
void mmb_cmd_pause(void);
void mmb_cmd_vsync_wait(void);
void mmb_cmd_cls(void);
void mmb_cmd_mode(void);
void mmb_cmd_colour(void);
void mmb_cmd_page(void);
void mmb_cmd_text(void);
void mmb_cmd_font(void);
/* Native TheDraw font commands and TDF.<fn> accessors (#866, #867). */
void mmb_cmd_tdf(void);
void mmb_tdf_fn_width(mmb_val *out);
void mmb_tdf_fn_name(mmb_val *out);
void mmb_tdf_fn_type(mmb_val *out);
void mmb_tdf_fn_spacing(mmb_val *out);
void mmb_tdf_fn_height(mmb_val *out);
void mmb_tdf_fn_variants(mmb_val *out);
void mmb_tdf_fn_variant(mmb_val *out);
void mmb_tdf_fn_variantname(mmb_val *out);
void mmb_cmd_blit(void);
void mmb_cmd_rbox(void);
void mmb_cmd_arc(void);
void mmb_cmd_triangle(void);
void mmb_cmd_polygon(void);
void mmb_cmd_pixel(void);
void mmb_cmd_line(void);
void mmb_cmd_box(void);
void mmb_cmd_circle(void);
void mmb_cmd_image(void);
void mmb_cmd_framebuffer(void);
void mmb_cmd_turtle(void);
void mmb_cmd_bitmap(void);
void mmb_cmd_screenshot(void);
int mmb_screenshot_capture(const char *path);
void mmb_screenshot_default_path(char *out, int outsz);
int mmb_screenshot_hotkey(char *msg, int msgsz);
void mmb_front_poll(void);
void mmb_cmd_save(void);
void mmb_cmd_input(void);
void mmb_cmd_line_input(void);
void mmb_cmd_seek(void);
void mmb_cmd_goto(void);
void mmb_cmd_gosub(void);
void gosub_push_return(void);
void mmb_cmd_return(void);
void mmb_cmd_while(void);
void mmb_cmd_wend(void);
void mmb_cmd_do(void);
void mmb_cmd_loop(void);
void mmb_cmd_exit_do(void);
void mmb_cmd_select(void);
void mmb_cmd_case(void);
void mmb_cmd_end_select(void);
void mmb_cmd_endif(void);
void mmb_cmd_data(void);
void mmb_cmd_read(void);
void mmb_cmd_restore(void);
void mmb_cmd_const(void);
void mmb_cmd_call(void);
void mmb_cmd_sub(void);
void mmb_cmd_function(void);
void mmb_cmd_end_sub(void);
void mmb_cmd_end_function(void);

void mmb_gfx_init(void);
void mmb_gfx_apply_default_mode(void);
void mmb_gfx_reapply_mode(void);
void mmb_gfx_set_mode(int mode, int bits);
int mmb_gfx_mode_valid(int mode);
int mmb_gfx_mode_h(int mode);
int mmb_gfx_mode_for_size(int w, int h);
void mmb_gfx_reset_console(int wipe);
void mmb_gfx_cls(unsigned rgb);
void mmb_gfx_plot(int x, int y, unsigned rgb);
unsigned mmb_gfx_get(int x, int y);
unsigned mmb_gfx_get_page(int x, int y, int page);
void mmb_gfx_line(int x0, int y0, int x1, int y1, unsigned rgb, int lw);
void mmb_gfx_box(int x, int y, int w, int h, unsigned rgb, int lw, int fill);
void mmb_gfx_circle(int cx, int cy, int r, unsigned rgb, int lw, int fill);
void mmb_gfx_rbox(int x, int y, int w, int h, int r, unsigned rgb, int lw, int fill);
void mmb_gfx_triangle(int x1, int y1, int x2, int y2, int x3, int y3, unsigned rgb, int fill);
void mmb_gfx_fill_polygon(const int *xs, const int *ys, int n, unsigned rgb);
void mmb_gfx_text(int x, int y, const char *s, unsigned rgb);
extern const unsigned char mmb_cp437_8x16[256 * 16];
extern const unsigned char mmb_cp437_8x14[256 * 14];
extern const unsigned char mmb_tnr_8x16[256 * 16];
extern const unsigned char mmb_tnr_16x32[95 * 32 * 2];
extern const unsigned char mmb_tnr_24x48[95 * 48 * 3];
extern const unsigned char mmb_tnr_32x64[95 * 64 * 4];
void mmb_gfx_glyph_cp437(int x, int y, unsigned ch, unsigned rgb);
void mmb_gfx_glyph_cell(int x, int y, unsigned ch, unsigned fg, unsigned bg);
void mmb_gfx_glyph_cell_topdown(int x, int y, unsigned ch, unsigned fg,
				unsigned bg);
/* Top-down character cell with a selectable glyph height: 14 draws the EGA
 * 8x14 CP437 face, anything else the VGA 8x16 face. TERM uses 8x14 when an
 * 80x25 bookmark cannot fit 25 rows of 8x16 on the current display. */
void mmb_gfx_glyph_cell_topdown_h(int x, int y, unsigned ch, unsigned fg,
				  unsigned bg, int h);
void mmb_gfx_fill_rect(int x, int y, int w, int h, unsigned rgb);
void mmb_gfx_fill_rect_topdown(int x, int y, int w, int h, unsigned rgb);
void mmb_gfx_copy_rect(int srcpage, int dstpage, int x, int y, int w, int h);
void mmb_gfx_page_damage_add(int page, int x, int y, int w, int h);
void mmb_gfx_page_damage_invalidate(void);
int mmb_gfx_copy_page(int src, int dst, int blit);
void mmb_gfx_present(void);
void mmb_gfx_present_rect(int x, int y, int w, int h);
void mmb_gfx_present_native(int x, int y, int w, int h, const uint16_t *pix,
			    int stride);
void mmb_gfx_present_if(int page);
void mmb_gfx_sync_console(int page);
void mmb_gfx_dirty_reset(void);
void mmb_gfx_dirty_add(int x, int y, int w, int h);
void mmb_gfx_dirty_flush(void);
void mmb_gfx_flush_pending(void);
uint16_t *mmb_gfx_buf_for(int page, int *w, int *h);
unsigned mmb_rgb_to_native(unsigned rgb888);
unsigned mmb_native_to_rgb(unsigned native);
uint16_t mmb_pix_store(unsigned rgb888);
int mmb_gfx_map_y(int y, int h);
int mmb_gfx_writing_fb(void);
void mmb_gfx_fb_create(int w, int h);
void mmb_gfx_fb_write(void);
void mmb_gfx_fb_backup(void);
void mmb_gfx_fb_restore(int x, int y, int w, int h, int all);
void mmb_gfx_fb_window(int x, int y, int page);
void mmb_gfx_fb_close(void);
void mmb_blit_copy_u16(uint16_t *dst, const uint16_t *src, unsigned n);
void mmb_blit_copy_rect16(uint16_t *dst, int dst_stride,
			 const uint16_t *src, int src_stride,
			 int w, int h);
void mmb_blit_sprite_row16(uint16_t *dst, const uint16_t *src, unsigned n);
void mmb_blit_sprite_trans16(uint16_t *dst, int dst_stride,
			     const uint16_t *src, int src_stride,
			     int w, int h);
void mmb_gfx_blit_copy(int x1, int y1, int x2, int y2, int w, int h, int srcpage, int ori);
void mmb_gfx_blit_read(int n, int x, int y, int w, int h, int srcpage);
void mmb_gfx_blit_write(int n, int x, int y, int ori);
void mmb_gfx_blit_close(int n);
void mmb_gfx_image_resize(int x, int y, int w, int h, int nx, int ny, int nw, int nh,
			  int srcpage, int fast, int skip_black);
void mmb_gfx_image_rotate(int x, int y, int w, int h, int nx, int ny, double angle,
			  int srcpage, int fast, int skip_black);
void mmb_gfx_image_warp_h(int x, int y, int w, int h, int x1, int y1, int h1,
			  int x2, int y2, int h2, int srcpage, int skip_black);
void mmb_gfx_image_warp_v(int x, int y, int w, int h, int x1, int y1, int w1,
			  int x2, int y2, int w2, int srcpage, int skip_black);
void mmb_gfx_page_scroll(int page, int dx, int dy, int fill, int has_fill);
void mmb_gfx_page_scroll_buf(int page, int dx, int dy, int fill, int has_fill);
void mmb_gfx_page_logic(int op, int p1, int p2, int dst);
void mmb_gfx_box_logic(int op, int x, int y, int w, int h, unsigned col, int page);
void mmb_gfx_bitmap(int x, int y, const unsigned char *bits, int nbytes,
		    int bw, int bh, int scale, unsigned fg, unsigned bg, int fill_bg);
void mmb_gfx_fill_poly(const int *xs, const int *ys, int n, unsigned rgb);
void mmb_turtle_init_state(int cls);
unsigned mmb_rgb_pack(int r, int g, int b);
unsigned mmb_rgb_pack_a(int r, int g, int b, int a);
void mmb_rgb_unpack(unsigned c, int *r, int *g, int *b);
unsigned mmb_quantize(unsigned rgb888);
unsigned mmb_named_colour(const char *name, int *ok);
unsigned mmb_ibm_colour(int n);
unsigned mmb_colour_from_int(int64_t v);

void mmb_vfs_init(void);
int mmb_vfs_chdir(const char *path);
int mmb_vfs_mkdir(const char *path);
int mmb_vfs_rmdir(const char *path);
int mmb_vfs_kill(const char *path);
int mmb_vfs_copy(const char *src, const char *dst);
int mmb_vfs_rename(const char *src, const char *dst);
/* Move a file, falling back to copy-then-delete when the source and
 * destination live on different volumes (a single rename cannot cross
 * volumes). Only files move; the FILES UI rejects directories first. */
int mmb_vfs_move(const char *src, const char *dst);
/* Newline listing. Fills `out` with matching names, folders first, sorted;
 * *truncated is set (when non-NULL) if the folder held more names than fit in
 * `outsz` so the caller can report the cut instead of silently dropping the
 * tail (#693). */
int mmb_vfs_list(const char *spec, char *out, int outsz, int *truncated);
/* Structured listing (#621): one pass yields name, type and size so callers
 * that draw a size column (FILES) do not stat every file again. Entries come
 * back folders-first, then case-insensitively by name. Returns the count, or
 * -1 on error; *truncated is set when the directory held more than `max`
 * entries. The mmb_dirent type lives in mmbasic.h (shared with the Circle
 * storage backend). */
int mmb_vfs_list_entries(const char *spec, mmb_dirent *out, int max,
			 int *truncated);
int mmb_glob_match(const char *name, const char *pat);
int mmb_vfs_write(const char *path, const void *data, unsigned n, int append);
/* Streaming writes: open the target once, append chunks, then close. Avoids a
 * realloc (A:) or open/seek/write/close cycle (FAT) per received chunk.
 * Returns a handle >= 0, or -1. Handles are closed on error/abort. */
int mmb_vfs_wopen(const char *path, int append);
int mmb_vfs_wwrite(int handle, const void *data, unsigned n);
int mmb_vfs_wclose(int handle);
int mmb_vfs_read(const char *path, void *data, unsigned maxn, unsigned *n);
int mmb_vfs_read_at(const char *path, unsigned pos, void *data, unsigned n, unsigned *got);
/* Sequential read-ahead (#1205): cache a chunk per open file handle so a
 * byte-at-a-time reader (file_getc) does not issue one backend read per byte.
 * `r` may be NULL to bypass the cache. Returns 0 and sets *got (which may be
 * short at EOF), or -1 on a backend error. */
#define MMB_VFS_RBUF (16 * 1024)
int mmb_vfs_rbuf_read(mmb_vfs_rbuf *r, const char *path, unsigned pos,
		      void *data, unsigned n, unsigned *got);
void mmb_vfs_rbuf_free(mmb_vfs_rbuf *r);
int mmb_vfs_exists(const char *path);
int mmb_vfs_size(const char *path);
int mmb_vfs_resolve(const char *path, char *out, int outsz);
void mmb_vfs_drives(char *out, int outsz);
const char *mmb_vfs_cwd(void);
/* Reset the active console's working directory to the ramdisk root. */
void mmb_vfs_cwd_reset(void);
void mmb_vfs_seed_file(const char *path, const void *data, unsigned n);int mmb_vfs_read_ptr(const char *path, const unsigned char **ptr, unsigned *n);
void mmb_cmd_drive(void);
void mmb_cmd_eject(void);

/* Physical volumes C: (SD) and D+ (USB). Implemented in console/storage.cpp. */
int mmb_fat_ready(int letter);
int mmb_fat_chdir(int letter, const char *path);
int mmb_fat_mkdir(int letter, const char *path);
int mmb_fat_rmdir(int letter, const char *path);
int mmb_fat_unlink(int letter, const char *path);
int mmb_fat_rename(int letter, const char *from, const char *to);
int mmb_fat_list(int letter, const char *dir, const char *pat, char *out,
		 int outsz, int *truncated);
/* Structured variant of mmb_fat_list (#621): fills `out` with up to `max`
 * entries in one directory scan, using the backend's own type/size metadata
 * (FatFs FILINFO / POSIX dirent + one stat per file) so callers do not repeat
 * the lookup. See mmb_dirent. */
int mmb_fat_list_entries(int letter, const char *dir, const char *pat,
			 mmb_dirent *out, int max, int *truncated);
int mmb_fat_write(int letter, const char *path, const void *data, unsigned n, int append);
/* Streaming FAT writes; handle is an opaque open file (see mmb_vfs_wopen). */
void *mmb_fat_wopen(int letter, const char *path, int append);
int mmb_fat_wwrite(void *handle, const void *data, unsigned n);
int mmb_fat_wclose(void *handle);
int mmb_fat_read_at(int letter, const char *path, unsigned pos, void *data, unsigned n, unsigned *got);
int mmb_fat_size(int letter, const char *path);
int mmb_fat_exists(int letter, const char *path);
int mmb_fat_isdir(int letter, const char *path);
void mmb_fat_drive_line(int letter, char *out, int outsz);
/* Friendly volume label (FAT name or host mount name); "" when none. */
int mmb_fat_label(int letter, char *out, int outsz);
/* Safe eject/unmount of a removable volume; 0 on success. */
int mmb_fat_eject(int letter);
void mmb_storage_poll(void);

/* Backend contract for a physical volume (#1128). The C:..H: FAT/FatFs
 * backend (console/storage.cpp, native/storage_posix.c) and the Z: SMB
 * backend (mmbasic/src/netfs_smb2.c) each fill one of these tables, so vfs.c
 * dispatches by letter without knowing the transport. Signatures mirror the
 * mmb_fat_* functions; `letter` lets one backend serve more than one letter. */
typedef struct mmb_vol_ops {
	int (*ready)(int letter);
	int (*chdir)(int letter, const char *path);
	int (*mkdir)(int letter, const char *path);
	int (*rmdir)(int letter, const char *path);
	int (*unlink)(int letter, const char *path);
	int (*rename)(int letter, const char *from, const char *to);
	int (*list)(int letter, const char *dir, const char *pat, char *out,
		    int outsz, int *truncated);
	int (*list_entries)(int letter, const char *dir, const char *pat,
			    mmb_dirent *out, int max, int *truncated);
	int (*write)(int letter, const char *path, const void *data, unsigned n,
		     int append);
	void *(*wopen)(int letter, const char *path, int append);
	int (*wwrite)(void *handle, const void *data, unsigned n);
	int (*wclose)(void *handle);
	int (*read_at)(int letter, const char *path, unsigned pos, void *data,
		       unsigned n, unsigned *got);
	int (*size)(int letter, const char *path);
	int (*exists)(int letter, const char *path);
	int (*isdir)(int letter, const char *path);
	void (*drive_line)(int letter, char *out, int outsz);
	int (*label)(int letter, char *out, int outsz);
	int (*eject)(int letter);
} mmb_vol_ops;

/* FAT/FatFs ops table (defined in vfs.c, pointing at mmb_fat_*). */
extern const mmb_vol_ops mmb_fat_ops;
/* SMB2 ops table (defined in netfs_smb2.c when MMB_HAVE_SMB2 is set). */
extern const mmb_vol_ops mmb_net_ops;

/* VFS wrappers that pick the right volume ops for a letter (so the FILES UI
 * and other callers never call mmb_fat_* directly). `mmb_vfs_drive_ready` and
 * `mmb_vfs_drive_line` must not connect the network drive. */
int mmb_vfs_drive_ready(int letter);
int mmb_vfs_label(int letter, char *out, int outsz);
int mmb_vfs_eject(int letter);
void mmb_vfs_drive_line(int letter, char *out, int outsz);

/* OPTION NETWORK DRIVE (#1128). Implemented in netfs_smb2.c. */
/* Normalise a user-typed UNC into "\host[:port]\share[\sub]". Accepts leading
 * "\\", doubled backslashes, "//", "smb://" and mixed separators. Returns 1 on
 * success, 0 if the input is not a usable \\host\share. */
int mmb_netdrive_normalize(const char *in, char *out, int outsz);
/* Convert a plain password to the stored "ntlm:<32 hex>" form (empty stays
 * empty). Uses MD4 over the UTF-16LE password. */
void mmb_netdrive_hash_password(const char *pass, char *out, int outsz);
/* 1 when a network drive is configured (does not connect). */
int mmb_netdrive_configured(void);
/* Lazily connect the configured share with a hard timeout and Ctrl-C abort.
 * Returns 0 on success, -1 on failure (see mmb_netdrive_last_error). */
int mmb_netdrive_connect(void);
const char *mmb_netdrive_last_error(void);
/* Drop any live connection (called by OPTION NETWORK DRIVE OFF / EJECT). */
void mmb_netdrive_disconnect(void);

/* Poll one file descriptor for events (POLLIN/POLLOUT style bitmask) for up to
 * timeout_ms, returning the revents mask, 0 on timeout, -1 on error. The
 * network backend owns its own sockets, so this is the only platform hook the
 * shared SMB code needs; Circle supplies its own implementation. The fd is an
 * intptr_t so a 64-bit Winsock SOCKET (UINT_PTR) survives the call (#1136). */
int mmb_plat_poll_fd(intptr_t fd, int events, int timeout_ms);

void mmb_storage_unmount(void);

/* Persistence health for the C: home. On the live Linux ISO, C: only
 * survives a reboot when MMB_DRIVE_ROOT is a mounted MMCORE volume; after a
 * standby resume the device may reset and drop the mount, leaving writes on
 * the RAM overlay. revalidate() re-checks/remounts (Linux live only) and
 * persistence_lost() reports whether C: is currently volatile. Non-ISO
 * platforms return 0 (nothing to guard). */
void mmb_storage_revalidate(void);
int mmb_storage_persistence_lost(void);

/* Bumped when the backing store is remounted after a suspend. A per-file
 * read-ahead buffer filled from an older generation is stale: drop it so an
 * open file reopens against the recovered volume. */
unsigned mmb_storage_generation(void);

/* Hotplug/idle notices from the storage layer (USB mount/unmount, eject).
 * Printed at the prompt unless a full-screen app claims them (FILES hint). */
void mmb_storage_notice(const char *msg);
int mmb_files_notice(const char *msg);

int mmb_find_line_pc(int num);
int mmb_const_lookup(const char *name, int type, mmb_val *out);
void mmb_const_define(const char *name, int type, mmb_val val);
void mmb_clear_consts(void);

void mmb_option_reset(void);
void mmb_option_list(int all);
void mmb_settings_load(void);
void mmb_settings_save(void);
const char *mmb_settings_path(void);
void mmb_cmd_factory_reset(void);
int mmb_vfs_hidden_name(const char *name);

int mmb_vfs_isdir(const char *path);
int mmb_vfs_readonly_path(const char *path);

/* ZIP stores the entry count in the 16-bit end-of-central-directory field, so
 * that is the format ceiling. The writer's entry table is heap-allocated and
 * grows on demand (#712); the old fixed 64-entry array capped PACKAGE well
 * below what the format allows. */
#define MMB_ZIP_MAX_FILES 65535
/* Store-mode archive ceiling for PACKAGE / RUN name.app. 16 MiB leaves room
 * for program bundles with assets; packaging and mounting share this. */
#define MMB_ZIP_MAX_BYTES (16u * 1024u * 1024u)

typedef struct mmb_zip_ent {
	char name[128];
	unsigned local_off, size, crc, nlen;
} mmb_zip_ent;

typedef struct mmb_zip_w {
	unsigned char *buf;
	unsigned cap, len;
	mmb_zip_ent *ent; /* heap-allocated, grows with nent (#712) */
	int nent;
	int ent_cap;
} mmb_zip_w;

typedef int (*mmb_zip_file_fn)(const char *path, const void *data, unsigned n, void *ctx);

int mmb_zip_begin(mmb_zip_w *z);
int mmb_zip_add(mmb_zip_w *z, const char *name, const void *data, unsigned n);
int mmb_zip_finish(mmb_zip_w *z, unsigned char **out, unsigned *n);
void mmb_zip_abort(mmb_zip_w *z);
int mmb_zip_foreach(const unsigned char *zip, unsigned n, mmb_zip_file_fn fn, void *ctx);
/* Positional range reader used by mmb_zip_read_entry so callers can inspect
 * one entry without loading a whole archive into memory. */
typedef int (*mmb_zip_range_fn)(void *ctx, unsigned pos, void *buf,
				unsigned n, unsigned *got);
/* Find `name` in a ZIP's central directory and copy its (stored or deflated)
 * contents into `out`, without reading the archive body. Sets *out_len on
 * success. Returns -1 when the entry is absent, malformed, too large for
 * `out_cap`, uses another compression method, or fails its CRC. */
int mmb_zip_read_entry(mmb_zip_range_fn rd, void *ctx, unsigned zip_size,
		       const char *name, void *out, unsigned out_cap,
		       unsigned *out_len);
/* Uncompressed size of one entry from the central directory, without reading
 * its data. Lets a caller allocate an exact dynamic buffer (#1523). Returns 0
 * on success, -1 when the entry is absent or the archive is malformed. */
int mmb_zip_entry_size(mmb_zip_range_fn rd, void *ctx, unsigned zip_size,
		       const char *name, unsigned *usize);
int mmb_zip_path_ok(const char *name);
unsigned mmb_crc32(const void *data, unsigned n);
int mmb_inflate(const unsigned char *in, unsigned in_len,
		unsigned char *out, unsigned out_cap, unsigned *out_len);

int mmb_pkg_mounted(void);
void mmb_pkg_unmount(void);
int mmb_pkg_mount(const char *path);
int mmb_pkg_is_name(const char *path);
void mmb_cmd_package(void);
void mmb_cmd_unpack(void);

/* App PATH, bare-token runner, Ctrl+Space picker, and boot launcher
 * (#515 boot-to-app / home, #520 PATH + picker). */
int mmb_app_resolve(const char *name, char *out, int outsz);
const char *mmb_app_path(void);
int mmb_app_path_has(const char *path, const char *dir);
int mmb_apptui_active(void);
int mmb_apptui_launcher(void);
const char *mmb_apptui_key(char c);
void mmb_apptui_open(int launcher);
void mmb_apptui_poll(void);
void mmb_cmd_apps(void);
void mmb_boot_start(void);

/* HUB engine (#1525) and screens (#1526). MMB_HAVE_HUB lets the parallel
 * APPS-launcher work (#1524) add its HUB entry only once both branches are
 * merged. */
#define MMB_HAVE_HUB 1
void mmb_cmd_hub(void);
void mmb_hub_open(void);
int mmb_in_hub(void);
const char *mmb_hub_key(char c);
void mmb_hub_close(void);
void mmb_hub_poll(void);

/* System-wide appearance settings: the SETTINGS theme picker (#509). */
void mmb_cmd_settings(void);
int mmb_settings_active(void);
const char *mmb_settings_key(char c);
void mmb_settings_open(void);
void mmb_settings_poll(void);

int mmb_wlan_available(void);
int mmb_wlan_radio_pending(void);
int mmb_wlan_scan(char ssids[][64], int maxn);
int mmb_wlan_start(const char *ssid, const char *psk);
int mmb_wlan_connect(const char *ssid, const char *psk);
int mmb_wlan_status(void);
int mmb_wlan_ip(char *buf, int bufsize);
int mmb_wlan_ipconfig(char *buf, int bufsize);
void mmb_wlan_poll(void);
void mmb_wlan_apply_country(void);
int mmb_wifi_country_normalize(const char *s, char out[3]);

int mmb_eth_available(void);
int mmb_eth_start(void);
int mmb_eth_status(void);
int mmb_eth_wait_dhcp(unsigned ms);
int mmb_eth_ip(char *buf, int bufsize);
int mmb_eth_ipconfig(char *buf, int bufsize);

int mmb_net_available(void);
int mmb_net_gateway_ok(int force);
int mmb_net_tcp_open(const char *host, int port);
int mmb_net_tcp_begin(const char *host, int port);
int mmb_net_tcp_status(void);
int mmb_net_tcp_cancelling(void);
const char *mmb_net_tcp_errmsg(void);
const char *mmb_net_tcp_close_reason(void);
int mmb_net_tcp_send(const void *data, unsigned n);
int mmb_net_tcp_recv(void *data, unsigned maxn);
int mmb_net_tcp_rx_avail(void);
int mmb_net_tcp_peer_closed(void);
void mmb_net_tcp_close(void);
void mmb_net_tcp_debug_poll(void);
void mmb_net_yield(void);
/* Keep audio and background yield callbacks serviced while a blocking network
 * transfer (HUB assets, WEB waits, TLS handshake) is in progress. Rate-limited
 * internally so tight receive loops can call it every tick. */
void mmb_net_pump(void);

/* One UDP request/response round trip (NTP). Sends tx to host:port and waits
 * up to timeout_ms for a datagram. Returns bytes received, 0 on timeout,
 * <0 on DNS/socket error. */
int mmb_net_udp_roundtrip(const char *host, int port,
			  const void *tx, unsigned txlen,
			  void *rx, unsigned rxcap, int timeout_ms);

/* ---- WEB (PicoMite parity + high-level HTTP) ------------------------- */
/* Expression forms: WEB$() returns text, WEB(... AS Type) returns a TYPE.
 * mmb_web_fn() consumes the opening '(' and parses the whole call. */
mmb_val mmb_web_fn(int text_form);
void mmb_cmd_web(void);
void mmb_web_cleanup(void);
int mmb_web_status_get(void);
mmb_val mmb_web_header_val(const char *name);

/* Shared URL fetch layer for file loaders (#1505). mmb_url_is_url() reports
 * whether a path is http(s)://. mmb_url_fetch() downloads a URL into a
 * dynamically grown platform buffer (no fixed size cap, never the string
 * pool) and returns 1; it returns 0 for a non-URL path. The optional STRING
 * array `hdr` carries "Name: value" HEADERS entries, exactly like WEB. The
 * caller releases the buffer with mmb_url_release(). HTTP/network/TLS/timeout
 * failures raise a catchable BASIC error (non-2xx names the status). */
int mmb_url_is_url(const char *path);
int mmb_url_fetch(const char *url, mmb_arrview *hdr, int have_hdr,
		  unsigned char **out, unsigned *outn, void **token);

/* Progress hook for the download path. `total` is 0 when unknown (no
 * Content-Length and no hint). Return non-zero to cancel. */
typedef int (*mmb_url_progress_fn)(unsigned bytes_done, unsigned bytes_total,
				   void *ctx);

/* Non-throwing variant used by the HUB engine (#1525). Same transport and
 * buffer ownership as mmb_url_fetch(), but a failure returns -1 with a message
 * in `err` instead of raising: `status_out` carries the HTTP status when the
 * server replied (0 for network/TLS/timeout). Cancelling via `cb` returns -1
 * with "?CANCELLED". `total_hint` supplies the expected size when the server
 * omits Content-Length. Returns 1 on success, 0 for a non-URL path. */
int mmb_url_fetch_ex(const char *url, mmb_arrview *hdr, int have_hdr,
		     unsigned char **out, unsigned *outn, void **token,
		     int *status_out, char *err, int errsz,
		     mmb_url_progress_fn cb, void *ctx, unsigned total_hint);
void mmb_url_release(void *token);

/* cJSON bridge for C callers (#1525). The returned tree uses the interpreter
 * allocator and must be released with cJSON_Delete(); NULL on bad JSON. */
void *mmb_json_parse_tree(const char *text);

/* In-memory URL session cache (#1507). OPTION WEB CACHE ON enables it; the
 * bytes of a successful 2xx GET are keyed by URL plus the exact request
 * headers, so a repeat load makes no network request. WEB CACHE CLEAR empties
 * it on demand, and OPTION WEB CACHE OFF, RUN and NEW clear and free it. */
void mmb_web_cache_clear(void);

/* Loader-side helpers shared by the commands that read a whole file by name
 * (#1506). mmb_parse_headers_clause() consumes an optional HEADERS h$()
 * clause at the cursor and returns 1 when present. mmb_read_file_all() reads
 * a local file or an http(s) URL into a platform-allocated buffer (NUL
 * terminated; never the string pool): 0 local success, 1 URL success (with
 * *token set for mmb_url_release), -1 local failure. URL failures raise. */
int mmb_parse_headers_clause(mmb_arrview *hdr);
int mmb_read_file_all(const char *path, mmb_arrview *hdr, int have_hdr,
		      unsigned char **out, unsigned *outn, void **token);

/* TLS transport seam. Implemented with OpenSSL when the native build finds
 * it (-DMMB_HAVE_TLS); every other backend (Circle, Windows) returns the
 * "TLS unavailable" stubs so the build stays green and HTTPS reports a clear
 * platform limitation. Verification of the server certificate and hostname is
 * on by default; mmb_net_tls_set_verify(0) is the explicit insecure mode. */
int mmb_net_tls_available(void);
int mmb_net_tls_open(const char *host, int port, int timeout_ms);
int mmb_net_tls_send(const void *data, unsigned n);
int mmb_net_tls_recv(void *data, unsigned maxn);
int mmb_net_tls_rx_avail(void);
int mmb_net_tls_peer_closed(void);
const char *mmb_net_tls_errmsg(void);
void mmb_net_tls_close(void);
int mmb_net_tls_set_ca_pem(const char *pem, int len);
void mmb_net_tls_set_verify(int verify);

int mmb_net_srv_listen(int port);
int mmb_net_srv_port(int lsn);
void mmb_net_srv_listen_close(int lsn);
int mmb_net_srv_accept(int lsn);
int mmb_net_srv_recv(int conn, void *data, unsigned maxn);
int mmb_net_srv_eof(int err);
const char *mmb_net_srv_reason(int err);
int mmb_net_srv_send(int conn, const void *data, unsigned n);
int mmb_net_srv_closed(int conn);
void mmb_net_srv_close(int conn);
int mmb_net_srv_ip(char *buf, int bufsize);

/* Battery capacity (#857): read an integer 0-100 from a sysfs-style file.
 * Returns fallback when the file is missing, unreadable or non-numeric, and
 * clamps out-of-range values. Shared by MM.BATTERY% and its host test. */
int mmb_battery_capacity_read(const char *path, int fallback);
/* Battery level MM.BATTERY% reports, and the indicator colour band (#1158):
 * 0 red, 1 blue, 2 green. */
int mmb_battery_percent(void);
int mmb_battery_status_class(int pct);

/* Display backlight: MM.BRIGHTNESS% reads and writes the panel
 * brightness percentage. The (devdir, ...) helpers work on a sysfs backlight
 * device directory so the percentage maths is host testable; the get/set
 * wrappers discover the device under /sys/class/backlight on Linux and fall
 * back to 100 / no-op elsewhere. */
int mmb_brightness_read(const char *devdir, int fallback);
int mmb_brightness_write(const char *devdir, int pct);
int mmb_backlight_find(char *out, int outsz);
int mmb_brightness_get(void);
int mmb_brightness_set(int pct);

/* mmb_ftp_start() return codes. The server is one machine-global resource
 * whose UI is per console, so a second console starting it is told BUSY
 * rather than silently adopting the running server (#818). */
#define MMB_FTP_OK   0
#define MMB_FTP_BUSY 1
#define MMB_FTP_ERR  (-1)

int mmb_ftp_start(const char *root, int port);
void mmb_ftp_stop(void);
void mmb_ftp_stop_owned(void);
int mmb_ftp_owner(void);
const char *mmb_ftp_root(void);
void mmb_ftp_poll(void);
int mmb_ftp_running(void);
int mmb_ftp_port(void);
const char *mmb_ftp_status(void);

void mmb_cmd_connect(void);
void mmb_cmd_term(void);
void mmb_cmd_ipconfig(void);
void mmb_cmd_reboot(void);
void mmb_cmd_shutdown(void);
void mmb_cmd_quit(void);
void mmb_check_break(void);
int mmb_in_connect(void);
const char *mmb_connect_key(char c);
void mmb_connect_poll(void);

int mmb_in_term(void);
const char *mmb_term_key(char c);
void mmb_term_poll(void);
void mmb_term_log_enable(int on);
void mmb_term_scrollback_set(int lines);

void mmb_cmd_wordpad(void);
void mmb_wordpad_open(const char *path);
int mmb_in_wordpad(void);
const char *mmb_wordpad_key(char c);
void mmb_wordpad_poll(void);
void mmb_cmd_paint(void);
int mmb_in_paint(void);
const char *mmb_paint_key(char c);
void mmb_paint_poll(void);
void pt_paint_leave(void);
int mmb_mouse_read(mmb_mouse_state *out);
void mmb_cmd_credits(void);
void mmb_cmd_afk(void);
int mmb_in_afk(void);
void mmb_afk_key(char c);
void mmb_afk_poll(void);
void mmb_afk_hash_password(const char *pass, char *out, int outsz);
/* Machine-wide last user activity for OPTION LOCK_AFTER (any console key,
 * mouse movement, or console switch). */
void mmb_activity_touch(void);

/* Cold-boot the app layer on a warm reset: each clears every console's state
 * and the shared session data the app keeps. Called from mmb_console_reset(). */
void mmb_term_reset_all(void);
void mmb_files_reset_all(void);
void mmb_paint_reset_all(void);
void mmb_paint_console_deactivated(int idx);
void mmb_paint_console_activated(int idx);
void mmb_wordpad_reset_all(void);
void mmb_editor_reset_all(void);
void mmb_editor_console_activated(int idx);
void mmb_tui_reset_all(void);

void mmb_editor_open(const char *path);
const char *mmb_editor_feed(char c);
void mmb_editor_poll(void);
int mmb_editor_theme_count(void);
const char *mmb_editor_theme_name(int i);
int mmb_editor_theme_lookup(const char *s);

typedef struct mmb_ed_theme {
	const char *name;
	unsigned char menu_fg, menu_bg, hot;
	unsigned char sel_fg, sel_bg;
	unsigned char edit_fg, edit_bg;
	unsigned char mark_fg, mark_bg;
	unsigned char str_fg, num_fg, cmt_fg;
	unsigned char brd_fg, brd_bg;
	unsigned char tab_fg, tab_bg, tabcur_fg, tabcur_bg;
	unsigned char dlg_fg, dlg_bg;
	unsigned char sh_fg, sh_bg;
	unsigned char list_bg;
	unsigned char err_fg, err_bg;
	unsigned char field_fg, field_bg;
	const unsigned *pal;
} mmb_ed_theme;

const mmb_ed_theme *mmb_editor_theme(void);
const unsigned *mmb_editor_palette(void);
void mmb_editor_apply_tui_palette(void);
int mmb_editor_theme_field(const char *name, unsigned char *idx);
int mmb_editor_theme_rgb(const char *name, unsigned *rgb);

/* Row-0 status header (#1158, #1217): local date/time top-left and the
 * battery badge top-right on the dialog backdrop. Shared by SETTINGS, the
 * Ctrl+Space app navigator and the HOME launcher so the format, colours and
 * battery thresholds stay identical. */
void mmb_tui_status_header(void);

typedef struct mmb_ramdisk_entry {
	const char *path;
	const unsigned char *data;
	unsigned len;
} mmb_ramdisk_entry;

void mmb_ramdisk_seed(void);

void mmb_play_stop(void);
/* Stop only when the active console owns the current playback. Program-exit
 * teardown uses this so a background screen's music keeps playing (#805);
 * explicit commands (PLAY STOP, JUKE 'S', reset) use mmb_play_stop(). */
void mmb_play_stop_owned(void);
void mmb_play_mix(void);
/* Arm a one-shot gain for the next mmb_play_*() call, so the buffer it queues
 * is mixed at this volume instead of being reset to 100 first (#1113). Pass a
 * negative value to drop a pending arm. */
void mmb_play_set_begin_vol(int vl, int vr);
/* Gain used for the first buffer after the last play started (0xFFFFFFFF if
 * none yet) — a diagnostic for the no-full-volume-burst check (#1113). */
unsigned mmb_audio_first_mix_vol(void);
unsigned mmb_audio_mix_gap_ms(void);
unsigned mmb_audio_underruns(void);
unsigned mmb_audio_resets(void);
unsigned mmb_audio_mp3_buffer_peak(void);
/* Source sample rate and decoded/mixed frame counts of the last MP3 (#1247). */
unsigned mmb_audio_mp3_rate(void);
unsigned mmb_audio_mp3_src_frames(void);
unsigned mmb_audio_mp3_out_frames(void);
void mmb_play_pause(int on);
int mmb_play_take_ended(void);
/* Read-only analyser feed for the JUKE visualiser. */
#define MMB_AUDIO_BANDS 24
#define MMB_AUDIO_SCOPE 256
void mmb_audio_spectrum(float *bands, int nbands);
int mmb_audio_scope(short *out, int n);
/* Song title for the loaded engine, or a bounded read of path. 1 if dst
 * holds a printable title. */
int mmb_audio_title(char *dst, int n);
int mmb_media_title(const char *path, char *dst, int n);
void mmb_audio_apply_options(void);
int mmb_play_mp3(const char *path);
int mmb_play_mod(const char *path);
int mmb_play_xm(const char *path);
int mmb_play_s3m(const char *path);
/* In-memory variants for URL playback (#1506); each takes ownership of the
 * platform-allocated file buffer and frees it when playback ends. */
int mmb_play_mp3_buf(unsigned char *file, unsigned n, const char *name);
int mmb_play_mod_buf(unsigned char *file, unsigned n, const char *name);
int mmb_play_xm_buf(unsigned char *file, unsigned n, const char *name);
int mmb_play_s3m_buf(unsigned char *file, unsigned n, const char *name);
int mmb_load_jpeg(const char *path, int x, int y);
int mmb_load_jpeg_buf(const unsigned char *file, unsigned n, int x, int y);
int mmb_load_png(const char *path, int x, int y, int has_trans, unsigned trans_rgb);
int mmb_img_probe(const char *path, int *w, int *h);
typedef void (*mmb_pump_fn)(void *ctx);
int mmb_png_decode_rgba(const unsigned char *file, unsigned n,
			uint32_t **out, int *w, int *h);
/* Same decode, but calls `pump` between stages and every few converted rows
 * so a large image does not hold the main loop for its whole decode. */
int mmb_png_decode_rgba_pump(const unsigned char *file, unsigned n,
			     uint32_t **out, int *w, int *h,
			     mmb_pump_fn pump, void *ctx);
int mmb_png_encode_rgb(const unsigned char *rgb, int w, int h,
		       unsigned char **out, unsigned *out_len);
/* ---- PCX codec (#631): encode/decode for PAINT and the FILES preview ---- */
int mmb_pcx_decode_rgba(const unsigned char *file, unsigned n,
			uint32_t **out, int *w, int *h);
int mmb_pcx_decode_indexed(const unsigned char *file, unsigned n,
			   unsigned char **idx, int *w, int *h,
			   unsigned char *pal, int *ncol);
int mmb_pcx_encode_indexed(const unsigned char *idx, int w, int h,
			   const unsigned char *pal,
			   unsigned char **out, unsigned *out_len);
void mmb_clock_init(void);
void mmb_clock_refresh(void);
int mmb_clock_set_date(const char *s);
int mmb_clock_set_time(const char *s);
int mmb_clock_set_epoch(int64_t utc_epoch);
int mmb_tz_offset_min(void);
int mmb_timezone_normalize(const char *s, int *offset_min, char *out, int outcap);
int64_t mmb_epoch_make(int y, int mo, int d, int h, int mi, int s);
void mmb_epoch_break(int64_t e, int *py, int *pmo, int *pd, int *ph, int *pmi, int *ps);
int64_t mmb_epoch_now(void);

/* ---- NTP clock sync (#524) -------------------------------------------- */
int mmb_ntp_parse_server(const char *spec, char *host, int hostcap, int *port);
int mmb_ntp_sync(const char *server, int64_t *out_epoch);
const char *mmb_ntp_errmsg(int rc);
void mmb_ntp_poll(void);
void mmb_cmd_ntp(void);
/* ---- Host OS clipboard bridge (#525) ---------------------------------- */
/* 1 when the active platform exposes a host text clipboard (native SDL
 * builds); 0 on the bare-metal Pi, where the bridge is a no-op. */
int mmb_clipboard_available(void);
/* Host clipboard text as a malloc'd UTF-8 string (caller frees), or NULL. */
char *mmb_clipboard_get(void);
/* Store UTF-8 text on the host clipboard. Returns 0 on success, -1 when the
 * platform has no clipboard (Pi). */
int mmb_clipboard_set(const char *utf8);
int mmb_clipboard_setn(const char *s, unsigned n);

int mmb_inkey_pop(void);
int mmb_inkey_peek(int *len);
void mmb_inkey_consume(int n);
int mmb_keydown_get(int n);
void mmb_run_events(void);
void mmb_cmd_settick(void);
void mmb_cmd_sprite(void);
void mmb_sprite_reset(void);
/* Deferred hidden-page sprite recorder (#1434). pending is non-zero while a
 * replay is owed; the other helpers materialise, conditionally materialise
 * for a page read, or drop the recorded log. */
extern int mmb_sprite_defer_pending;
void mmb_sprite_defer_flush(void);
void mmb_sprite_defer_flush_page(int page);
void mmb_sprite_defer_invalidate_page(int page);
void mmb_sprite_defer_discard(void);
int mmb_call_named_sub(const char *name);
int mmb_call_named_sub_resolved(const char *name, int si);
int mmb_try_user_function(mmb_val *out);
int mmb_sub_is_func(const char *name);
int mmb_play_wav(const char *path);
int mmb_play_wav_buf(unsigned char *file, unsigned n, const char *name);
void mmb_play_tts(void);
/* Additive WAV sound effects (#1474). Effects mix on top of the active music
 * engine (or play on their own when music is stopped) without touching the
 * music's playback state or position. Up to MMB_SFX_VOICES (4) play at once;
 * the oldest is replaced when all voices are busy. volume is 0..100 or a
 * negative value to use the current PLAY SFX VOLUME default. */
int mmb_sfx_play(const char *path, int volume);
int mmb_sfx_play_buf(unsigned char *file, unsigned n, int volume);
/* Stop every effect; music keeps playing. */
void mmb_sfx_stop_all(void);
/* Stop effects started by the current console (program-exit teardown). */
void mmb_sfx_stop_owned(void);
int mmb_sfx_active(void);
void mmb_sfx_set_volume(int volume);
int mmb_sfx_volume(void);
/* Frames mixed for the current music track since it started; effects do not
 * change it. 0 while no track is playing. MM.INFO("AUDIOPOS"). */
unsigned mmb_audio_position(void);


int mmb_keyword_eq(const char *a, const char *b);
void mmb_upper(char *s);
unsigned mmb_now_ms(void);
/* Seed for a console's RND state (#1015): mixes the platform millisecond
 * clock with a call counter so each fresh interpreter instance starts its RNG
 * at a different point, even when two are brought up in the same tick. */
uint32_t mmb_rng_seed(void);

/* functions inside expressions */
int mmb_try_function(mmb_val *out);
/* True when name is a built-in function (reserved as a variable name). */
int mmb_is_builtin_func(const char *name);
/* Reject a user identifier (SUB/FUNCTION, parameter, DIM/LOCAL/STATIC, CONST,
 * implicitly created variable) whose base name collides with a built-in
 * function or named colour constant (#1304). Errors via mmb_error. */
void mmb_check_user_name(const char *name);
/* True when a bare assignment to this keyword would be dispatched as the
 * command instead (#1337). */
int mmb_command_hijacks_assignment(const char *name);

#endif
