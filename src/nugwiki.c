/*
 * NugWiki: offline Wikipedia for Nugget Linux (nugdesk).
 *
 * One window: a tab strip (max 8). A tab is either Search/Bookmarks ("home")
 * or an article. Background article tabs keep only entry id + scroll offset.
 * Optional split view shows two tabs. Session restore on launch when enabled.
 * Corpus at /root/nugwiki; prefs/bookmarks/session under /root/.config/nugwiki/.
 */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "nugapp.h"
#include "font6x10.h"
#include "font6x13.h"
#include "font7x14.h"
#include "font8x16.h"

#include "bookmarks.h"
#include "layout.h"
#include "prefs.h"
#include "session.h"
#include "wiki.h"

/* ---- Fonts ---- */

struct font_info {
	const unsigned char *bits;
	int w, h;
	const char *label;
};

static const struct font_info fonts[4] = {
	{ font6x10, 6, 10, "Small (6 x 10)" },
	{ font6x13, 6, 13, "Medium (6 x 13)" },
	{ font7x14, 7, 14, "Large (7 x 14)" },
	{ font8x16, 8, 16, "Larger (8 x 16)" },
};

enum {
	M_OPEN = 1,
	M_BACK,
	M_BOOKMARK,
	M_RANDOM,
	M_FONT0,
	M_FONT1,
	M_FONT2,
	M_FONT3,
	M_DARK,
	M_TOC,
	M_SETTINGS,
	M_SPLIT,
	M_CLOSE_TAB,
	M_NEW_TAB,
	M_BM_DELETE,
	M_GAME,
	M_GAME_END,
};

#define GAME_PATH_MAX 64
#define GAME_NAME_MAX 80

struct wiki_game {
	int active;        /* round in progress (or stats dialog open) */
	int finished;      /* target reached */
	int pending_click; /* next open_entry came from an article link */
	int start_entry;
	int target_entry;
	char start_title[WIKI_TITLE_MAX];
	char target_title[WIKI_TITLE_MAX];
	long long elapsed_ms;
	long long run_start_ms;
	int timer_running;
	int elapsed_sec;
	int shown_sec;
	int clicks;
	int path_n;
	char path[GAME_PATH_MAX][GAME_NAME_MAX];
};

static struct wiki_game game;

enum {
	TAB_HIT_NONE = -1,
	TAB_HIT_PLUS = -2,
	TAB_HIT_CLOSE = -3, /* ti in tab_hit_ti */
	TAB_HIT_TOC = -4,
};

enum { TAB_SEARCH = 0, TAB_BOOKMARKS = 1 };

enum { H_NONE, H_UP, H_DN, H_PUP, H_PDN, H_THUMB };

#define SBW       16
#define MX        8
#define MY        6
#define LINE_GAP  3
#define TAB_H     22
#define ART_TAB_H 20
#define ROW_H     16
#define PAGE_KEEP 2
#define SCROLL_DELAY_MS 300
#define DIV_W     4
#define PANE_MIN  120
#define ART_TAB_MAX SESSION_TAB_MAX

#define SW_W       440
#define SW_H       250
#define SW_SIDE_W  126
#define SW_ITEM_Y0 12
#define SW_ITEM_H  20
#define SW_CONTENT_X 140
#define SW_BTN_W   72
#define SW_BTN_H   20
#define SW_BTN_Y   (SW_H - 34)
#define SW_OK_X    (SW_W - 14 - SW_BTN_W)
#define SW_CANCEL_X (SW_OK_X - 12 - SW_BTN_W)
#define SW_MAX_HITS 24
#define PTR_MAX    48

struct art_tab {
	int entry; /* >=0 article; -1 = Search/Bookmarks home tab */
	char title[WIKI_TITLE_MAX];
	uint32_t scroll_off;
	int hist[WIKI_HIST_MAX];
	int nhist;
};

struct art_pane {
	struct wiki_article art;
	struct article_layout lay;
	int tab; /* index into tabs[], or -1 */
	int top_line;      /* rendered top line */
	int target_line;   /* scrollbar preview target (while scroll_pending) */
	int scroll_pending;
	int loaded;
};

static struct nugwiki_prefs prefs;
static struct bookmarks bms;

static struct wiki_pack pack;
static int pack_open;
static char pack_dir[WIKI_PATH_MAX] = "/root/nugwiki";

static struct art_tab tabs[ART_TAB_MAX];
static int ntabs;
static struct art_pane panes[2];
static int focus_pane;
static int split_on;
static int div_pct = 50;
static int tab_drag = -1;
static int tab_hit_ti = -1; /* for TAB_HIT_CLOSE */
static int div_drag;
static int sb_drag_pane = -1; /* pane whose scrollbar thumb is being dragged */
static int sb_drag_grab;      /* pointer y offset inside the thumb */
static int home_scroll_pending;
static int home_scroll_target;
static long long scroll_due_ms;

#define TOC_MAX_ITEMS 128
#define TOC_LABEL_MAX 48
#define TOC_ROW_H     14

struct toc_item {
	uint32_t off;
	char label[TOC_LABEL_MAX];
};

static int art_win = -1, bwin = -1, swin = -1;
static int art_x = NUG_POS_AUTO, art_y = NUG_POS_AUTO;
static int art_ww = ART_W_DEF, art_wh = ART_H_DEF;
static int art_norm_w = ART_W_DEF, art_norm_h = ART_H_DEF;
static int art_max;
static int art_drawn;
static int art_got_bounds;
static int art_need_draw;
static int geom_dirty;
static struct toc_item toc_items[TOC_MAX_ITEMS];
static int toc_open;
static int toc_w = TOC_W_DEF;
static int toc_n;
static int toc_top;
static int toc_pin = -1;
static int toc_pin_line = -1;
static int toc_sb_drag;
static int toc_sb_grab;
static int toc_resize_drag;
static int toc_resize_grab;
static int toc_resize_w;
static int toc_resize_line_x = -1;
static int main_tab = TAB_SEARCH; /* Search vs Bookmarks inside a home tab */
static int chrome_bot = 15;

static char query[80];
static int query_len;
static int match_idx[WIKI_SEARCH_MAX];
static char match_title[WIKI_SEARCH_MAX][WIKI_TITLE_MAX];
static int nmatch, sel_match, list_top;
static int searched;
static char last_search_q[80];

static char status[80];
static int bwin_w = 260;

static unsigned short *page_bm;
static int page_bm_bytes;

struct sw_hit {
	int x0, y0, x1, y1;
	int kind, val;
};

static int sw_scroll_pick;
static int sw_start_pick;
static int sw_link_pick;
static int sw_font_pick;
static int sw_dark_pick;
static int sw_save_pick;
static int sw_toc_side_pick;
static int sw_random_pick;
static int sw_page;
static int sw_held = -1;
static struct sw_hit sw_hits[SW_MAX_HITS];
static int sw_nhits;
static const int sw_scroll_opts[] = { 6, 8, 10, 12 };

static void draw_article(void);
static void draw_scroll_preview(int pi);
static void ensure_art_window(void);
static void update_art_pointers(void);
static void maybe_save_session(void);
static int is_home_tab(int ti);
static void open_home_tab(void);
static void handle_key_home(const char *k, int n);
static void on_click_home(int pi, int x, int y, int clicks);
static int toc_rows(void);
static void toc_clamp_top(void);
static void toc_rebuild(void);
static void toc_jump(int idx);
static void draw_toc_sidebar(void);
static void draw_toc_resize_box(void);
static void draw_toc_resize_line(int x);
static void draw_toc(void);
static void toc_set_open(int open);
static int toc_sidebar_w(void);
static void toc_layout_rects(int *sb_x0, int *sb_x1, int *bar_x0, int *bar_x1,
			     int *art_x0, int *art_x1);
static void game_finish(void);
static void game_record_click(const char *title);
static void game_update_menus(void);
static void game_end_mode(void);
static void game_redraw_clock(void);
static int game_setup_event(struct nug_event *e);
static void game_setup_close(void);

/* ---- helpers ---- */

static char *scat(char *dst, const char *src)
{
	while (*dst)
		dst++;
	while ((*dst++ = *src++) != 0)
		;
	return dst - 1;
}

static void fmt_uint(char *out, unsigned long v)
{
	char tmp[16];
	int n = 0, i;

	if (v == 0) {
		out[0] = '0';
		out[1] = '\0';
		return;
	}
	while (v > 0 && n < 15) {
		tmp[n++] = (char)('0' + (v % 10));
		v /= 10;
	}
	for (i = 0; i < n; i++)
		out[i] = tmp[n - 1 - i];
	out[n] = '\0';
}

static void set_status(const char *s)
{
	int i;
	for (i = 0; i < 79 && s && s[i]; i++)
		status[i] = s[i];
	status[i] = '\0';
}

static int fold_eq_prefix(const char *title, const char *prefix)
{
	int i;
	for (i = 0; prefix[i]; i++) {
		unsigned char a = (unsigned char)title[i];
		unsigned char b = (unsigned char)prefix[i];
		if (!a)
			return 0;
		if (a == '_')
			a = ' ';
		if (b == '_')
			b = ' ';
		if (a >= 'A' && a <= 'Z')
			a += 32;
		if (b >= 'A' && b <= 'Z')
			b += 32;
		if (a != b)
			return 0;
	}
	return 1;
}

static int cur_font(void)
{
	return prefs.font;
}

static int dark_mode(void)
{
	return prefs.dark_mode;
}

static struct art_pane *fpane(void)
{
	return &panes[focus_pane];
}

/* ---- deferred scrolling ----
 * Scrolling input moves the scrollbar and status line at once, but leaves
 * the page text alone until there has been no input for SCROLL_DELAY_MS.
 * That keeps scrolling to a far-off spot cheap on the 68k.
 */

static int pane_disp_top(const struct art_pane *pn)
{
	return pn->scroll_pending ? pn->target_line : pn->top_line;
}

static int home_disp_top(void)
{
	return home_scroll_pending ? home_scroll_target : list_top;
}

static int scroll_any_pending(void)
{
	int p;

	if (home_scroll_pending)
		return 1;
	for (p = 0; p < 2; p++)
		if (panes[p].scroll_pending)
			return 1;
	return 0;
}

static long long now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void scroll_arm_timer(void)
{
	scroll_due_ms = now_ms() + SCROLL_DELAY_MS;
}

/* Apply pending scroll positions without drawing.  Returns 1 if any
 * rendered position changed. */
static int scroll_flush_pending(void)
{
	int p, changed = 0;

	for (p = 0; p < 2; p++) {
		struct art_pane *pn = &panes[p];

		if (!pn->scroll_pending)
			continue;
		if (pn->loaded && pn->target_line != pn->top_line) {
			pn->top_line = pn->target_line;
			changed = 1;
		}
		pn->scroll_pending = 0;
		pn->target_line = pn->top_line;
		if (pn->loaded && pn->tab >= 0 && pn->tab < ntabs)
			tabs[pn->tab].scroll_off =
				layout_offset_for_line(&pn->lay, pn->top_line);
	}
	if (home_scroll_pending) {
		if (home_scroll_target != list_top) {
			list_top = home_scroll_target;
			changed = 1;
		}
		home_scroll_pending = 0;
		home_scroll_target = list_top;
	}
	return changed;
}

static void draw_article(void);
static void draw_pane_scroll(int pi, int old_top);
static void draw_home_pane(int pi);
static void update_status_text(void);
static void draw_status_bar(int win, int W, int H);
static void update_art_pointers(void);
static void draw_toc(void);

static void scroll_commit_now(void)
{
	int old_top[2] = { panes[0].top_line, panes[1].top_line };
	int old_home = list_top;
	int p, any = 0;

	if (!scroll_flush_pending())
		return;
	if (art_win < 0)
		return;
	for (p = 0; p < (split_on ? 2 : 1); p++) {
		if (is_home_tab(panes[p].tab)) {
			if (list_top != old_home) {
				draw_home_pane(p);
				any = 1;
			}
		} else if (panes[p].loaded && panes[p].top_line != old_top[p]) {
			draw_pane_scroll(p, old_top[p]);
			any = 1;
		}
	}
	if (!any) {
		draw_article();
	} else {
		if (toc_open)
			draw_toc_sidebar();
		update_status_text();
		draw_status_bar(art_win, art_ww, art_wh);
		update_art_pointers();
		nug_show();
	}
}

/* ---- busy popup ---- */

static void busy_show(const char *what, const char *name)
{
	char msg[84];
	int bw;

	if (bwin >= 0)
		return;
	msg[0] = '\0';
	scat(msg, what);
	if (name && name[0]) {
		size_t cur = strlen(msg);
		size_t avail = sizeof(msg) - cur - 5;
		size_t nl = strlen(name);
		if (nl > avail)
			nl = avail;
		memcpy(msg + cur, name, nl);
		msg[cur + nl] = '\0';
	}
	scat(msg, "...");
	bw = nug_text_w(NUG_SYSTEM, msg, (int)strlen(msg)) + 48;
	if (bw < 240)
		bw = 240;
	if (bw > nug_screen_w - 24)
		bw = nug_screen_w - 24;
	bwin_w = bw;
	bwin = nug_window(bw, 44, 0, "Please Wait");
	if (bwin < 0)
		return;
	nug_fill(bwin, 0, 0, bw, 44, NUG_WHITE);
	nug_text(bwin, (bw - nug_text_w(NUG_SYSTEM, msg, (int)strlen(msg))) / 2,
		 (44 - nug_font_h(NUG_SYSTEM)) / 2,
		 NUG_SYSTEM, NUG_TEXT_BLACK, msg, (int)strlen(msg));
	nug_show();
	nug_wait_ready();
}

static void busy_end(void)
{
	if (bwin >= 0) {
		nug_close(bwin);
		bwin = -1;
	}
}

/* Modal alert (Help-style): lines separated by '\n', OK / Return / Esc / close. */
static void alert_modal(const char *title, const char *text)
{
	struct nug_event e;
	const char *p, *q;
	int fh = nug_font_h(NUG_SYSTEM);
	int aw = 280, ah, bx, by, bw = 64;
	int win, w, t, y, first;

	if (!text)
		return;
	w = 200;
	ah = 12 + fh / 2;
	for (p = text; *p; p = *q ? q + 1 : q) {
		q = strchr(p, '\n');
		if (!q)
			q = p + strlen(p);
		t = nug_text_w(NUG_SYSTEM, p, (int)(q - p)) + 1;
		if (t > w)
			w = t;
		ah += (*q == '\n' && q == p) ? fh / 2 + 1 : fh + 2;
	}
	aw = w + 32;
	bx = aw - 16 - bw;
	by = ah + 10;
	ah = by + fh + 8 + 14;
	win = nug_window(aw, ah, NUG_REDRAWS, title ? title : "NugWiki");
	if (win < 0)
		return;

	for (;;) {
		if (nug_event(&e, -1) < 0)
			break;
		if (e.win != win && e.type != NUG_CLOSED)
			continue;
		switch (e.type) {
		case NUG_EXPOSE:
			nug_fill(win, 0, 0, aw, ah, NUG_WHITE);
			y = 12;
			first = 1;
			for (p = text; *p; p = *q ? q + 1 : q, first = 0) {
				q = strchr(p, '\n');
				if (!q)
					q = p + strlen(p);
				nug_text(win, 16, y, NUG_SYSTEM, NUG_TEXT_BLACK,
					 p, (int)(q - p));
				if (first)
					nug_text(win, 17, y, NUG_SYSTEM, NUG_TEXT_BLACK,
						 p, (int)(q - p));
				y += (q == p) ? fh / 2 + 1 : fh + 2;
				if (first)
					y += fh / 2;
			}
			nug_frame(win, bx, by, bx + bw, by + fh + 8);
			nug_frame(win, bx - 4, by - 3, bx + bw + 4, by + fh + 11);
			nug_frame(win, bx - 3, by - 2, bx + bw + 3, by + fh + 10);
			nug_text(win, bx + (bw - nug_text_w(NUG_SYSTEM, "OK", 2)) / 2,
				 by + 4, NUG_SYSTEM, NUG_TEXT_BLACK, "OK", 2);
			nug_show();
			break;
		case NUG_DOWN:
			if (e.x >= bx && e.x < bx + bw && e.y >= by &&
			    e.y < by + fh + 8)
				goto done;
			break;
		case NUG_KEY:
			if (e.n >= 1 && (e.key[0] == '\r' || e.key[0] == '\n' ||
					 e.key[0] == ' ' ||
					 (e.key[0] == 033 && e.n == 1)))
				goto done;
			break;
		case NUG_CLOSED:
			goto done;
		default:
			break;
		}
	}
done:
	nug_close(win);
}

/* Yes/No confirmation dialog. Returns 1 for Yes, 0 for No/closed. */
static int confirm_modal(const char *title, const char *text)
{
	struct nug_event e;
	const char *p, *q;
	int fh = nug_font_h(NUG_SYSTEM);
	int aw, ah, bw = 64, gap = 16;
	int bx_no, bx_yes, by;
	int win, w, t, y, first, result = 0;

	if (!text)
		return 0;
	w = 200;
	ah = 12 + fh / 2;
	for (p = text; *p; p = *q ? q + 1 : q) {
		q = strchr(p, '\n');
		if (!q)
			q = p + strlen(p);
		t = nug_text_w(NUG_SYSTEM, p, (int)(q - p)) + 1;
		if (t > w)
			w = t;
		ah += (*q == '\n' && q == p) ? fh / 2 + 1 : fh + 2;
	}
	aw = w + 32;
	if (aw < 232)
		aw = 232;
	bx_yes = aw - 16 - bw;
	bx_no = bx_yes - gap - bw;
	by = ah + 10;
	ah = by + fh + 8 + 14;
	win = nug_window(aw, ah, NUG_REDRAWS, title ? title : "NugWiki");
	if (win < 0)
		return 0;

	for (;;) {
		if (nug_event(&e, -1) < 0) {
			result = 0;
			break;
		}
		if (e.win != win && e.type != NUG_CLOSED)
			continue;
		switch (e.type) {
		case NUG_EXPOSE:
			nug_fill(win, 0, 0, aw, ah, NUG_WHITE);
			y = 12;
			first = 1;
			for (p = text; *p; p = *q ? q + 1 : q, first = 0) {
				q = strchr(p, '\n');
				if (!q)
					q = p + strlen(p);
				nug_text(win, 16, y, NUG_SYSTEM, NUG_TEXT_BLACK,
					 p, (int)(q - p));
				if (first)
					nug_text(win, 17, y, NUG_SYSTEM, NUG_TEXT_BLACK,
						 p, (int)(q - p));
				y += (q == p) ? fh / 2 + 1 : fh + 2;
				if (first)
					y += fh / 2;
			}
			nug_frame(win, bx_no, by, bx_no + bw, by + fh + 8);
			nug_frame(win, bx_yes, by, bx_yes + bw, by + fh + 8);
			nug_frame(win, bx_yes - 4, by - 3, bx_yes + bw + 4,
				  by + fh + 11);
			nug_frame(win, bx_yes - 3, by - 2, bx_yes + bw + 3,
				  by + fh + 10);
			nug_text(win, bx_no + (bw - nug_text_w(NUG_SYSTEM, "No", 2)) / 2,
				 by + 4, NUG_SYSTEM, NUG_TEXT_BLACK, "No", 2);
			nug_text(win, bx_yes + (bw - nug_text_w(NUG_SYSTEM, "Yes", 3)) / 2,
				 by + 4, NUG_SYSTEM, NUG_TEXT_BLACK, "Yes", 3);
			nug_show();
			break;
		case NUG_DOWN:
			if (e.x >= bx_yes && e.x < bx_yes + bw &&
			    e.y >= by && e.y < by + fh + 8) {
				result = 1;
				goto done;
			}
			if (e.x >= bx_no && e.x < bx_no + bw &&
			    e.y >= by && e.y < by + fh + 8) {
				result = 0;
				goto done;
			}
			break;
		case NUG_KEY:
			if (e.n >= 1) {
				char c = e.key[0];
				if (c == '\r' || c == '\n' || c == 'y' || c == 'Y') {
					result = 1;
					goto done;
				}
				if (c == 'n' || c == 'N' ||
				    (c == 033 && e.n == 1)) {
					result = 0;
					goto done;
				}
			}
			break;
		case NUG_CLOSED:
			result = 0;
			goto done;
		default:
			break;
		}
	}
done:
	nug_close(win);
	return result;
}

/* ---- pack / search ---- */

static int try_open_pack(const char *dir)
{
	wiki_pack_close(&pack);
	pack_open = 0;
	if (wiki_pack_open(&pack, dir) != 0)
		return -1;
	{
		size_t n = strlen(dir);
		if (n >= sizeof(pack_dir))
			n = sizeof(pack_dir) - 1;
		memcpy(pack_dir, dir, n);
		pack_dir[n] = '\0';
	}
	pack_open = 1;
	return 0;
}

static void try_open_default_corpus(void)
{
	static const char *paths[] = { "/root/nugwiki", "/tmp/nugwiki", NULL };
	int i;
	for (i = 0; paths[i]; i++) {
		if (try_open_pack(paths[i]) == 0) {
			set_status("Ready");
			return;
		}
	}
	set_status("No corpus at /root/nugwiki");
	alert_modal("NugWiki",
		    "No NugWiki data mounted at:\n"
		    "/root/nugwiki\n"
		    "\n"
		    "Check your SD card for HD30_nugwiki.hda");
}

static void run_search(void)
{
	int lo, i;
	struct wiki_idx e;

	nmatch = 0;
	sel_match = 0;
	list_top = 0;
	home_scroll_pending = 0;
	home_scroll_target = 0;
	searched = 1;
	if (!pack_open || query_len == 0) {
		set_status(query_len ? "No corpus" : "Type a title, then Return");
		return;
	}
	lo = wiki_prefix_lower(&pack, query);
	for (i = lo; i < (int)pack.meta.n_entries && nmatch < WIKI_SEARCH_MAX; i++) {
		if (wiki_read_entry(&pack, i, &e) != 0)
			break;
		if (wiki_read_title(&pack, &e, match_title[nmatch], WIKI_TITLE_MAX) < 0)
			break;
		if (!fold_eq_prefix(match_title[nmatch], query))
			break;
		match_idx[nmatch] = i;
		nmatch++;
	}
	{
		char buf[64], nbuf[16];
		buf[0] = '\0';
		fmt_uint(nbuf, (unsigned long)nmatch);
		scat(buf, nbuf);
		scat(buf, " matches");
		set_status(buf);
	}
}

/* ---- drawing primitives (needed before article draw) ---- */

static void bm_clear(unsigned short *bm, int stride_w, int h)
{
	int n = stride_w * h, i;
	for (i = 0; i < n; i++)
		bm[i] = 0;
}

static void bm_set(unsigned short *bm, int stride_w, int x, int y, int on)
{
	unsigned short *w;
	unsigned short bit;
	if (x < 0 || y < 0)
		return;
	w = &bm[y * stride_w + (x >> 4)];
	bit = (unsigned short)(0x8000u >> (x & 15));
	if (on)
		*w |= bit;
	else
		*w &= (unsigned short)~bit;
}

static void draw_glyph(unsigned short *bm, int stride_w, int px, int py,
		       unsigned char ch, unsigned char sty, int fi)
{
	const struct font_info *f = &fonts[fi];
	const unsigned char *glyph;
	int r, wi, sh;
	int bold = (sty & (STY_BOLD | STY_HEADING)) ? 1 : 0;
	unsigned int mask;

	if (px < 0 || py < 0)
		return;
	if (ch < 32 || ch > 126)
		ch = '?';
	glyph = f->bits + (ch - 32) * f->h;
	mask = (0xff00u >> f->w) & 0xffu;
	wi = px >> 4;
	sh = px & 15;
	for (r = 0; r < f->h; r++) {
		unsigned int bits = glyph[r] & mask;
		unsigned short *rp;

		if (!bits)
			continue;
		if (bold)
			bits |= ((unsigned int)glyph[r] << 1) & mask;
		rp = &bm[(py + r) * stride_w + wi];
		if (sh <= 8) {
			rp[0] |= (unsigned short)((bits << 8) >> sh);
		} else {
			rp[0] |= (unsigned short)((bits << 8) >> sh);
			rp[1] |= (unsigned short)((bits << 8) << (16 - sh));
		}
	}
	if (sty & STY_LINK) {
		unsigned short *rp = &bm[(py + f->h - 1) * stride_w + wi];
		if (sh <= 8) {
			rp[0] |= (unsigned short)((mask << 8) >> sh);
		} else {
			rp[0] |= (unsigned short)((mask << 8) >> sh);
			rp[1] |= (unsigned short)((mask << 8) << (16 - sh));
		}
	}
}

static int ensure_page_bm(int w, int h)
{
	int stride = (w + 15) / 16;
	int need = stride * h * (int)sizeof(unsigned short);
	if (need <= page_bm_bytes && page_bm)
		return stride;
	free(page_bm);
	page_bm = (unsigned short *)malloc((size_t)need);
	page_bm_bytes = page_bm ? need : 0;
	return page_bm ? stride : 0;
}

static void draw_grow_box(int win, int W, int H)
{
	int gx = W - SBW, y0 = H - chrome_bot;
	int sy = y0 + (chrome_bot - 9) / 2 - 1;

	nug_fill(win, gx, y0, W, H, NUG_WHITE);
	nug_fill(win, gx, y0, gx + 1, H, NUG_BLACK);
	nug_frame(win, gx + 6, sy + 3, gx + 13, sy + 9);
	nug_frame(win, gx + 4, sy + 1, gx + 9, sy + 6);
}

static void draw_status_bar(int win, int W, int H)
{
	int y0 = H - chrome_bot, maxn, n, fh;
	int tx0 = 4, tx1 = W - SBW - 4;

	fh = nug_font_h(NUG_MONO);
	nug_fill(win, 0, y0 - 1, W, y0, NUG_BLACK);
	nug_fill(win, 0, y0, W - SBW, H, NUG_WHITE);
	if (win == art_win && toc_open) {
		int sb0, sb1, bar0, bar1, ax0, ax1;
		toc_layout_rects(&sb0, &sb1, &bar0, &bar1, &ax0, &ax1);
		if (prefs.toc_side == TOC_SIDE_LEFT)
			tx0 = sb1 + 4;
		else
			tx1 = sb0 - 4;
	}
	if (tx1 > tx0 + 8) {
		maxn = (tx1 - tx0) / nug_text_w(NUG_MONO, "M", 1);
		if (maxn < 1)
			maxn = 1;
		n = (int)strlen(status);
		if (n > maxn)
			n = maxn;
		nug_text(win, tx0, y0 + (chrome_bot - fh) / 2, NUG_MONO, NUG_CELLS, status, n);
	}
	draw_grow_box(win, W, H);
	if (win == art_win && toc_open)
		draw_toc_resize_box();
}

static void draw_scrollbar(int win, int W, int H, int y0, int nlines, int rows, int top)
{
	int y1 = H - chrome_bot, x0 = W - SBW;
	int max_top, track, thumb_y, i;

	nug_fill(win, x0, y0, W, y1, NUG_WHITE);
	nug_fill(win, x0, y0, x0 + 1, y1, NUG_BLACK);
	nug_fill(win, W - 1, y0, W, y1, NUG_BLACK);
	nug_fill(win, x0, y0 + SBW - 1, W, y0 + SBW, NUG_BLACK);
	nug_fill(win, x0, y1 - SBW, W, y1 - SBW + 1, NUG_BLACK);
	for (i = 0; i < 5; i++) {
		nug_fill(win, x0 + 8 - i, y0 + 4 + i, x0 + 9 + i, y0 + 5 + i, NUG_BLACK);
		nug_fill(win, x0 + 8 - i, y1 - 5 - i, x0 + 9 + i, y1 - 4 - i, NUG_BLACK);
	}
	max_top = nlines > rows ? nlines - rows : 0;
	track = y1 - y0 - 2 * SBW;
	if (max_top < 1 || track < SBW) {
		nug_fill(win, x0 + 1, y0 + SBW, W - 1, y1 - SBW, NUG_WHITE);
		return;
	}
	nug_fill(win, x0 + 1, y0 + SBW, W - 1, y1 - SBW, NUG_GRAY);
	thumb_y = y0 + SBW + (int)((long)(track - SBW) * top / max_top);
	nug_fill(win, x0 + 1, thumb_y, W - 1, thumb_y + SBW, NUG_WHITE);
	nug_frame(win, x0, thumb_y, W, thumb_y + SBW);
}

static int bar_thumb_y(int H, int y0, int nlines, int rows, int top)
{
	int y1 = H - chrome_bot;
	int max_top = nlines > rows ? nlines - rows : 0;
	int track = y1 - y0 - 2 * SBW;

	if (max_top < 1 || track < SBW)
		return -1;
	return y0 + SBW + (int)((long)(track - SBW) * top / max_top);
}

static int bar_hit(int y, int H, int y0, int nlines, int rows, int top)
{
	int y1 = H - chrome_bot, ty;

	if (y < y0 + SBW)
		return H_UP;
	if (y >= y1 - SBW)
		return H_DN;
	ty = bar_thumb_y(H, y0, nlines, rows, top);
	if (ty < 0)
		return H_NONE;
	return y < ty ? H_PUP : y >= ty + SBW ? H_PDN : H_THUMB;
}

/* ---- geometry ---- */

static void art_recompute(void)
{
	chrome_bot = nug_font_h(NUG_MONO) + 2;
}

static int content_top(void)
{
	return ntabs > 0 ? ART_TAB_H : 0;
}

static int toc_sidebar_w(void)
{
	int w, max_w;
	if (!toc_open)
		return 0;
	w = toc_w;
	if (w < TOC_W_MIN)
		w = TOC_W_MIN;
	max_w = art_ww - 120;
	if (max_w > TOC_W_MAX)
		max_w = TOC_W_MAX;
	if (max_w < TOC_W_MIN)
		max_w = TOC_W_MIN;
	if (w > max_w)
		w = max_w;
	return w;
}

static void toc_layout_rects(int *sb_x0, int *sb_x1, int *bar_x0, int *bar_x1,
			     int *art_x0, int *art_x1)
{
	int sw = toc_sidebar_w();
	if (sw <= 0) {
		*sb_x0 = *sb_x1 = 0;
		*bar_x0 = *bar_x1 = 0;
		*art_x0 = 0;
		*art_x1 = art_ww;
		return;
	}
	if (prefs.toc_side == TOC_SIDE_RIGHT) {
		*art_x0 = 0;
		*art_x1 = art_ww - sw;
		*sb_x0 = *art_x1;
		*sb_x1 = art_ww;
		*bar_x0 = *sb_x0;
		*bar_x1 = *sb_x0 + SBW;
	} else {
		*sb_x0 = 0;
		*sb_x1 = sw;
		*bar_x0 = sw - SBW;
		*bar_x1 = sw;
		*art_x0 = sw;
		*art_x1 = art_ww;
	}
}

static int split_x(void)
{
	int sb0, sb1, b0, b1, ax0, ax1, aw, left;
	toc_layout_rects(&sb0, &sb1, &b0, &b1, &ax0, &ax1);
	aw = ax1 - ax0;
	left = ax0 + (aw * div_pct) / 100;
	if (left < ax0 + PANE_MIN)
		left = ax0 + PANE_MIN;
	if (left > ax1 - PANE_MIN - DIV_W)
		left = ax1 - PANE_MIN - DIV_W;
	if (left < ax0 + 40)
		left = ax0 + aw / 2;
	return left;
}

static void pane_rect(int pi, int *x0, int *y0, int *x1, int *y1)
{
	int sb0, sb1, b0, b1, ax0, ax1;
	int top = content_top();
	toc_layout_rects(&sb0, &sb1, &b0, &b1, &ax0, &ax1);
	*y0 = top;
	*y1 = art_wh - chrome_bot;
	if (!split_on) {
		*x0 = ax0;
		*x1 = ax1;
		return;
	}
	{
		int mid = split_x();
		if (pi == 0) {
			*x0 = ax0;
			*x1 = mid;
		} else {
			*x0 = mid + DIV_W;
			*x1 = ax1;
		}
	}
}

static int pane_at_xy(int x, int y)
{
	int x0, y0, x1, y1;
	if (!split_on)
		return 0;
	if (y < content_top() || y >= art_wh - chrome_bot)
		return focus_pane;
	pane_rect(0, &x0, &y0, &x1, &y1);
	if (x >= x0 && x < x1)
		return 0;
	pane_rect(1, &x0, &y0, &x1, &y1);
	if (x >= x0 && x < x1)
		return 1;
	return focus_pane;
}

static int pane_rows(int pi)
{
	int x0, y0, x1, y1, fh, text_h, rows;
	pane_rect(pi, &x0, &y0, &x1, &y1);
	fh = fonts[cur_font()].h;
	text_h = (y1 - y0) - MY * 2;
	rows = text_h / (fh + LINE_GAP);
	return rows > 1 ? rows : 1;
}

static int pane_cols(int pi)
{
	int x0, y0, x1, y1, fw, text_w, cols;
	pane_rect(pi, &x0, &y0, &x1, &y1);
	fw = fonts[cur_font()].w;
	text_w = (x1 - x0) - SBW - MX * 2;
	cols = text_w / fw;
	return cols > 12 ? cols : 12;
}

/* ---- session / tab stubs ---- */

static void session_capture(struct session_state *s)
{
	int i, j;
	session_clear(s);
	s->ntabs = ntabs;
	s->split = split_on;
	s->div_pct = div_pct;
	s->focus = focus_pane;
	s->pane0 = panes[0].tab;
	s->pane1 = panes[1].tab;
	s->toc_open = toc_open ? 1 : 0;
	for (i = 0; i < ntabs; i++) {
		s->tab[i].entry = tabs[i].entry;
		s->tab[i].scroll_off = tabs[i].scroll_off;
		memcpy(s->tab[i].title, tabs[i].title, WIKI_TITLE_MAX);
		s->tab[i].nhist = tabs[i].nhist;
		for (j = 0; j < tabs[i].nhist; j++)
			s->tab[i].hist[j] = tabs[i].hist[j];
	}
}

static void maybe_save_session(void)
{
	struct session_state s;
	if (game.active)
		return;
	/* Only remove the session file when the user turns the option off
	 * in Settings — never as a side effect of tab/home ops while the
	 * flag is merely unset (e.g. prefs failed to load). */
	if (!prefs.save_tabs)
		return;
	(void)scroll_flush_pending();
	if (ntabs <= 0) {
		session_remove();
		return;
	}
	/* flush scroll from loaded panes into stubs */
	{
		int p;
		for (p = 0; p < 2; p++) {
			if (panes[p].loaded && panes[p].tab >= 0 && panes[p].tab < ntabs)
				tabs[panes[p].tab].scroll_off =
					layout_offset_for_line(&panes[p].lay, panes[p].top_line);
		}
	}
	session_capture(&s);
	session_save(&s);
}

static void tab_push_hist(struct art_tab *t, int entry)
{
	if (t->nhist >= WIKI_HIST_MAX) {
		int i;
		for (i = 1; i < WIKI_HIST_MAX; i++)
			t->hist[i - 1] = t->hist[i];
		t->nhist = WIKI_HIST_MAX - 1;
	}
	t->hist[t->nhist++] = entry;
}

static void unload_pane(int pi)
{
	struct art_pane *pn = &panes[pi];
	if (pn->loaded && pn->tab >= 0 && pn->tab < ntabs)
		tabs[pn->tab].scroll_off =
			layout_offset_for_line(&pn->lay, pane_disp_top(pn));
	wiki_article_free(&pn->art);
	wiki_article_init(&pn->art);
	layout_free(&pn->lay);
	layout_init(&pn->lay);
	pn->loaded = 0;
	pn->top_line = 0;
	pn->target_line = 0;
	pn->scroll_pending = 0;
}

static int resolve_entry(int entry, struct wiki_idx *e_out, char *tbuf)
{
	struct wiki_idx e;
	int resolved = entry;
	int hops = 0;

	if (!pack_open)
		return -1;
	while (hops < 8) {
		if (wiki_read_entry(&pack, resolved, &e) != 0)
			return -1;
		if (!(e.flags & WIKI_IDX_REDIRECT))
			break;
		if (e.offset >= pack.meta.n_entries)
			return -1;
		resolved = (int)e.offset;
		hops++;
	}
	if (e.flags & WIKI_IDX_REDIRECT)
		return -1;
	if (wiki_read_title(&pack, &e, tbuf, WIKI_TITLE_MAX) < 0)
		return -1;
	if (e_out)
		*e_out = e;
	return resolved;
}

static int is_home_tab(int ti)
{
	return ti >= 0 && ti < ntabs && tabs[ti].entry < 0;
}

static int load_pane_tab(int pi, int ti)
{
	struct art_pane *pn = &panes[pi];
	struct art_tab *t;
	char tbuf[WIKI_TITLE_MAX];
	int resolved;

	if (ti < 0 || ti >= ntabs)
		return -1;
	t = &tabs[ti];

	/* Search/Bookmarks home tab: no article body in RAM. */
	if (t->entry < 0) {
		if (pn->loaded)
			unload_pane(pi);
		pn->tab = ti;
		pn->loaded = 0;
		pn->target_line = 0;
		pn->scroll_pending = 0;
		busy_end();
		if (pi == focus_pane)
			toc_rebuild();
		return 0;
	}

	resolved = resolve_entry(t->entry, NULL, tbuf);
	if (resolved < 0)
		return -1;

	if (bwin < 0)
		busy_show("Loading article: ", tbuf[0] ? tbuf : t->title);

	if (pn->loaded) {
		int same_tab = (pn->tab == ti);
		uint32_t saved_scroll = t->scroll_off;
		unload_pane(pi);
		if (same_tab)
			t->scroll_off = saved_scroll;
	}

	if (wiki_load_article(&pack, resolved, &pn->art) != 0) {
		busy_end();
		pn->tab = -1;
		pn->loaded = 0;
		return -1;
	}
	t->entry = resolved;
	if (tbuf[0]) {
		int i;
		for (i = 0; i < WIKI_TITLE_MAX - 1 && tbuf[i]; i++)
			t->title[i] = tbuf[i];
		t->title[i] = '\0';
	}
	pn->tab = ti;
	pn->loaded = 1;
	layout_wrap(&pn->lay, &pn->art, pane_cols(pi));
	pn->top_line = layout_line_for_offset(&pn->lay, t->scroll_off);
	{
		int rows = pane_rows(pi);
		if (pn->top_line > pn->lay.nlines - rows && pn->lay.nlines > rows)
			pn->top_line = pn->lay.nlines - rows;
		if (pn->top_line < 0)
			pn->top_line = 0;
	}
	pn->target_line = pn->top_line;
	pn->scroll_pending = 0;
	busy_end();
	if (pi == focus_pane)
		toc_rebuild();
	return 0;
}

static void rewrap_pane(int pi)
{
	struct art_pane *pn = &panes[pi];
	uint32_t off;
	if (!pn->loaded)
		return;
	off = layout_offset_for_line(&pn->lay, pane_disp_top(pn));
	layout_wrap(&pn->lay, &pn->art, pane_cols(pi));
	pn->top_line = layout_line_for_offset(&pn->lay, off);
	{
		int rows = pane_rows(pi);
		if (pn->top_line > pn->lay.nlines - rows && pn->lay.nlines > rows)
			pn->top_line = pn->lay.nlines - rows;
		if (pn->top_line < 0)
			pn->top_line = 0;
	}
	pn->target_line = pn->top_line;
	pn->scroll_pending = 0;
	if (pn->tab >= 0 && pn->tab < ntabs)
		tabs[pn->tab].scroll_off = off;
}

static void rewrap_all(void)
{
	(void)scroll_flush_pending();
	rewrap_pane(0);
	if (split_on)
		rewrap_pane(1);
}

static void update_art_title(void)
{
	char t[96];
	struct art_pane *pn = fpane();
	t[0] = '\0';
	scat(t, "NugWiki");
	if (pn->tab >= 0 && pn->tab < ntabs) {
		scat(t, ": ");
		scat(t, tabs[pn->tab].title);
	}
	if (art_win >= 0)
		nug_title(art_win, t);
}

static int open_entry(int entry, int push, int new_tab)
{
	char tbuf[WIKI_TITLE_MAX];
	int resolved, ti, pi, prev_entry;
	struct art_pane *pn;

	resolved = resolve_entry(entry, NULL, tbuf);
	if (resolved < 0)
		return -1;

	pi = focus_pane;
	pn = &panes[pi];
	prev_entry = (pn->tab >= 0 && pn->tab < ntabs) ? tabs[pn->tab].entry : -1;
	if (game.active) {
		new_tab = 0;
		push = 0;
	}

	if (new_tab) {
		if (ntabs >= ART_TAB_MAX) {
			set_status("Too many tabs (max 8)");
			busy_end();
			return -1;
		}
		ti = ntabs++;
		memset(&tabs[ti], 0, sizeof(tabs[ti]));
		tabs[ti].entry = resolved;
		{
			int i;
			for (i = 0; i < WIKI_TITLE_MAX - 1 && tbuf[i]; i++)
				tabs[ti].title[i] = tbuf[i];
			tabs[ti].title[i] = '\0';
		}
		/* If this pane already shows a tab, keep that stub; load new. */
		if (pn->loaded)
			unload_pane(pi);
		pn->tab = ti;
	} else {
		/* Replace focused tab (link follow). */
		if (pn->tab < 0 || pn->tab >= ntabs) {
			if (ntabs >= ART_TAB_MAX) {
				busy_end();
				return -1;
			}
			ti = ntabs++;
			memset(&tabs[ti], 0, sizeof(tabs[ti]));
			pn->tab = ti;
		} else {
			ti = pn->tab;
			if (push && pn->loaded && tabs[ti].entry >= 0)
				tab_push_hist(&tabs[ti], tabs[ti].entry);
		}
		tabs[ti].entry = resolved;
		{
			int i;
			for (i = 0; i < WIKI_TITLE_MAX - 1 && tbuf[i]; i++)
				tabs[ti].title[i] = tbuf[i];
			tabs[ti].title[i] = '\0';
		}
		tabs[ti].scroll_off = 0;
	}

	ensure_art_window();
	if (load_pane_tab(pi, ti) != 0) {
		set_status("Cannot load article");
		return -1;
	}
	set_status(tabs[ti].title);
	if (game.active && game.pending_click) {
		game.pending_click = 0;
		if (resolved != prev_entry)
			game_record_click(tabs[ti].title);
	}
	update_art_title();
	draw_article();
	if (game.active && resolved == game.target_entry)
		game_finish();
	return 0;
}

static int open_title(const char *title, int push, int new_tab)
{
	struct wiki_idx e;
	int ent;

	if (!pack_open)
		return -1;
	if (bwin < 0)
		busy_show("Loading article: ", title);
	ent = wiki_find_title(&pack, title, &e);
	if (ent < 0) {
		busy_end();
		set_status("Not found");
		draw_article();
		return -1;
	}
	return open_entry(ent, push, new_tab);
}

/* ---- Wiki Game ---- */

#define GW_W 460
#define GW_H 304
#define GW_FIELD_H 20
#define GW_START_FIELD_Y 38
#define GW_END_FIELD_Y 96
#define GW_START_ROW_Y 22
#define GW_END_ROW_Y 80
#define GW_HINT_Y 124
#define GW_RES_Y 142
#define GW_LIST_Y 158
#define GW_ROW_H 14
#define GW_RES_ROWS 7
#define GW_BTN_Y 272
#define GW_BTN_W 72
#define GW_BTN_H 20
#define GW_START_BTN_X (GW_W - 16 - GW_BTN_W)
#define GW_CANCEL_BTN_X (GW_START_BTN_X - 16 - GW_BTN_W)
#define GW_RADIO_RAND_X 16
#define GW_RADIO_TITLE_X 150

static int gwin = -1;
static int gs_start_random = 1;
static int gs_end_random = 1;
static int gs_field = -1; /* -1 none, 0 start, 1 end */
static char gs_start[WIKI_TITLE_MAX];
static char gs_end[WIKI_TITLE_MAX];
static char gs_err[80];
static int gs_results_field = -1;
static int gs_match_idx[WIKI_SEARCH_MAX];
static char gs_match_title[WIKI_SEARCH_MAX][WIKI_TITLE_MAX];
static int gs_nmatch, gs_sel, gs_top;

static void game_copy_str(char *dst, const char *src)
{
	int i;

	for (i = 0; i < WIKI_TITLE_MAX - 1 && src && src[i]; i++)
		dst[i] = src[i];
	dst[i] = '\0';
}

static void game_format_time(int sec, char *out)
{
	char nbuf[16];

	if (sec < 0)
		sec = 0;
	out[0] = '\0';
	fmt_uint(out, (unsigned long)(sec / 60));
	scat(out, ":");
	if (sec % 60 < 10)
		scat(out, "0");
	fmt_uint(nbuf, (unsigned long)(sec % 60));
	scat(out, nbuf);
}

static void game_timer_start(void)
{
	if (!game.active || game.finished || game.timer_running)
		return;
	game.run_start_ms = now_ms();
	game.timer_running = 1;
}

static void game_timer_pause(void)
{
	long long now;

	if (!game.timer_running)
		return;
	now = now_ms();
	game.elapsed_ms += now - game.run_start_ms;
	if (game.elapsed_ms < 0)
		game.elapsed_ms = 0;
	game.timer_running = 0;
}

static long long game_elapsed_ms(void)
{
	long long ms = game.elapsed_ms;

	if (game.timer_running) {
		long long now = now_ms();
		if (now > game.run_start_ms)
			ms += now - game.run_start_ms;
	}
	return ms;
}

static void game_record_click(const char *title)
{
	int i;

	game.clicks++;
	if (game.path_n < GAME_PATH_MAX) {
		for (i = 0; i < GAME_NAME_MAX - 1 && title[i]; i++)
			game.path[game.path_n][i] = title[i];
		game.path[game.path_n][i] = '\0';
		game.path_n++;
	}
}

static void game_update_menus(void)
{
	int en = !game.active;

	nug_item_enable(M_OPEN, en);
	nug_item_enable(M_NEW_TAB, en);
	nug_item_enable(M_RANDOM, en);
	nug_item_enable(M_BACK, en);
	nug_item_enable(M_CLOSE_TAB, en);
	nug_item_enable(M_GAME, en);
	nug_item_enable(M_GAME_END, !en);
}

static int game_fit_chars(const char *s, int maxw)
{
	int n = (int)strlen(s);

	if (n <= 0 || maxw <= 0)
		return 0;
	while (n > 1 && nug_text_w(NUG_SYSTEM, s, n) > maxw)
		n--;
	return n;
}

static int game_lookup_title(const char *in, int *entry, char *title)
{
	struct wiki_idx e;
	int idx, res;

	if (!pack_open || !in || !in[0])
		return -1;
	idx = wiki_find_title(&pack, in, &e);
	if (idx < 0)
		return -1;
	res = resolve_entry(idx, NULL, title);
	if (res < 0)
		return -1;
	*entry = res;
	return 0;
}

static int game_random_pick(int avoid_entry, int *entry, char *title)
{
	struct wiki_idx e;
	uint32_t n;
	int try, pick, res;

	if (!pack_open)
		return -1;
	n = pack.meta.n_entries;
	if (n == 0)
		return -1;
	for (try = 0; try < 200; try++) {
		pick = (int)((unsigned)rand() % n);
		if (pick == avoid_entry)
			continue;
		if (wiki_read_entry(&pack, pick, &e) != 0)
			continue;
		if (e.flags & WIKI_IDX_REDIRECT)
			continue;
		res = resolve_entry(pick, NULL, title);
		if (res < 0 || res == avoid_entry)
			continue;
		*entry = res;
		return 0;
	}
	return -1;
}

static int start_game_round(int se, int te, const char *st, const char *tt)
{
	int p;

	(void)scroll_flush_pending();
	unload_pane(0);
	unload_pane(1);
	memset(tabs, 0, sizeof(tabs));
	ntabs = 0;
	split_on = 0;
	focus_pane = 0;
	for (p = 0; p < 2; p++) {
		panes[p].tab = -1;
		panes[p].loaded = 0;
	}
	home_scroll_pending = 0;
	home_scroll_target = 0;
	list_top = 0;
	game.active = 1;
	game.finished = 0;
	game.pending_click = 0;
	game.start_entry = se;
	game.target_entry = te;
	game_copy_str(game.start_title, st);
	game_copy_str(game.target_title, tt);
	game.elapsed_ms = 0;
	game.run_start_ms = 0;
	game.timer_running = 0;
	game.elapsed_sec = 0;
	game.shown_sec = 0;
	game.clicks = 0;
	game.path_n = 0;
	game_update_menus();
	{
		int r = open_entry(se, 0, 0);
		if (r == 0)
			game_timer_start();
		return r;
	}
}

static void game_draw_button(int win, int x, int y, const char *lab, int primary)
{
	int tw = nug_text_w(NUG_SYSTEM, lab, (int)strlen(lab));

	nug_fill(win, x - 2, y - 2, x + GW_BTN_W + 2, y + GW_BTN_H + 2,
		 NUG_WHITE);
	nug_fill(win, x, y, x + GW_BTN_W, y + GW_BTN_H, NUG_WHITE);
	nug_frame(win, x, y, x + GW_BTN_W, y + GW_BTN_H);
	if (primary)
		nug_frame(win, x - 1, y - 1, x + GW_BTN_W + 1, y + GW_BTN_H + 1);
	nug_text(win, x + (GW_BTN_W - tw) / 2, y + 4, NUG_SYSTEM,
		 NUG_TEXT_BLACK, lab, (int)strlen(lab));
}

static void game_radio(int win, int x, int y, int on, const char *lab)
{
	nug_frame(win, x, y + 1, x + 12, y + 13);
	if (on)
		nug_fill(win, x + 3, y + 4, x + 9, y + 10, NUG_BLACK);
	nug_text(win, x + 20, y + 1, NUG_SYSTEM, NUG_TEXT_BLACK,
		 lab, (int)strlen(lab));
}

static void game_heading(int win, int x, int y, const char *s)
{
	nug_text(win, x, y, NUG_SYSTEM, NUG_TEXT_BLACK, s, (int)strlen(s));
	nug_text(win, x + 1, y, NUG_SYSTEM, NUG_TEXT_BLACK, s, (int)strlen(s));
}

static void game_setup_field(int win, int x, int y, int w, const char *s,
			     int active)
{
	char tmp[WIKI_TITLE_MAX + 2];
	int len = (int)strlen(s);
	int total = len + (active ? 1 : 0);
	int maxc = (w - 8) / nug_text_w(NUG_SYSTEM, "M", 1);
	int start, show, i;

	if (maxc < 1)
		maxc = 1;
	start = total > maxc ? total - maxc : 0;
	show = total - start;
	for (i = 0; i < show; i++) {
		int pos = start + i;
		if (pos < len)
			tmp[i] = s[pos];
		else
			tmp[i] = active ? '_' : ' ';
	}
	tmp[show] = '\0';
	nug_fill(win, x, y, x + w, y + GW_FIELD_H, NUG_WHITE);
	nug_frame(win, x, y, x + w, y + GW_FIELD_H);
	nug_text(win, x + 4, y + 4, NUG_SYSTEM, NUG_TEXT_BLACK, tmp, show);
}

static void game_setup_clear_results(void)
{
	gs_results_field = -1;
	gs_nmatch = 0;
	gs_sel = 0;
	gs_top = 0;
}

static void game_setup_draw_field(int field)
{
	int y = field == 0 ? GW_START_FIELD_Y : GW_END_FIELD_Y;
	const char *s = field == 0 ? gs_start : gs_end;
	int active = field == 0 ? (!gs_start_random && gs_field == 0) :
				  (!gs_end_random && gs_field == 1);

	if (gwin < 0)
		return;
	game_setup_field(gwin, 16, y, GW_W - 32, s, active);
}

static void game_setup_draw_hint(void)
{
	const char *hint;

	if (gwin < 0)
		return;
	nug_fill(gwin, 16, GW_HINT_Y, GW_W - 16,
		 GW_HINT_Y + nug_font_h(NUG_SYSTEM) + 2, NUG_WHITE);
	if (gs_err[0])
		hint = gs_err;
	else
		hint = "Type a title, Return to search, double-click a match.";
	nug_text(gwin, 16, GW_HINT_Y, NUG_SYSTEM, NUG_TEXT_BLACK,
		 hint, (int)strlen(hint));
}

static void game_setup_draw_results(void)
{
	int r;
	char line[48], nbuf[16];

	if (gwin < 0)
		return;
	nug_fill(gwin, 12, GW_RES_Y, GW_W - 12, GW_BTN_Y - 4, NUG_WHITE);
	if (gs_results_field < 0)
		return;
	line[0] = '\0';
	scat(line, gs_results_field == 0 ? "Start matches: " : "End matches: ");
	fmt_uint(nbuf, (unsigned long)gs_nmatch);
	scat(line, nbuf);
	if (gs_nmatch > GW_RES_ROWS)
		scat(line, "  (Up/Down)");
	nug_text(gwin, 16, GW_RES_Y, NUG_SYSTEM, NUG_TEXT_BLACK,
		 line, (int)strlen(line));
	for (r = 0; r < GW_RES_ROWS; r++) {
		int idx = gs_top + r;
		int y = GW_LIST_Y + r * GW_ROW_H;

		if (idx >= gs_nmatch)
			break;
		if (idx == gs_sel)
			nug_fill(gwin, 12, y - 1, GW_W - 12,
				 y + GW_ROW_H - 2, NUG_GRAY);
		nug_text(gwin, 16, y, NUG_SYSTEM, NUG_TEXT_BLACK,
			 gs_match_title[idx],
			 (int)strlen(gs_match_title[idx]));
	}
}

static void game_setup_draw(void)
{
	if (gwin < 0)
		return;
	nug_fill(gwin, 0, 0, GW_W, GW_H, NUG_WHITE);

	game_heading(gwin, 16, 8, "Start article");
	game_radio(gwin, GW_RADIO_RAND_X, GW_START_ROW_Y, gs_start_random,
		   "Random");
	game_radio(gwin, GW_RADIO_TITLE_X, GW_START_ROW_Y, !gs_start_random,
		   "Title:");
	game_setup_draw_field(0);

	game_heading(gwin, 16, 66, "End article");
	game_radio(gwin, GW_RADIO_RAND_X, GW_END_ROW_Y, gs_end_random,
		   "Random");
	game_radio(gwin, GW_RADIO_TITLE_X, GW_END_ROW_Y, !gs_end_random,
		   "Title:");
	game_setup_draw_field(1);

	game_setup_draw_hint();
	game_setup_draw_results();
	game_draw_button(gwin, GW_CANCEL_BTN_X, GW_BTN_Y, "Cancel", 0);
	game_draw_button(gwin, GW_START_BTN_X, GW_BTN_Y, "Start", 1);
	nug_show();
}

static void game_setup_close(void)
{
	if (gwin >= 0)
		nug_close(gwin);
	gwin = -1;
	gs_field = -1;
}

static void game_setup_open(void)
{
	if (game.active)
		return;
	if (gwin >= 0)
		return;
	if (!pack_open) {
		set_status("Open a corpus first");
		draw_article();
		return;
	}
	gs_start_random = 1;
	gs_end_random = 1;
	gs_field = -1;
	gs_start[0] = '\0';
	gs_end[0] = '\0';
	gs_err[0] = '\0';
	game_setup_clear_results();
	gwin = nug_window(GW_W, GW_H, NUG_REDRAWS, "Wiki Game");
	if (gwin < 0) {
		set_status("Too many windows");
		return;
	}
	game_setup_draw();
}

static void game_setup_run_search(int field)
{
	const char *q = field == 0 ? gs_start : gs_end;
	struct wiki_idx e;
	int lo, i;

	gs_results_field = field;
	gs_nmatch = 0;
	gs_sel = 0;
	gs_top = 0;
	gs_err[0] = '\0';
	if (!pack_open) {
		scat(gs_err, "No corpus loaded.");
		return;
	}
	if (!q[0]) {
		scat(gs_err, "Type a title first.");
		gs_results_field = -1;
		return;
	}
	lo = wiki_prefix_lower(&pack, q);
	for (i = lo; i < (int)pack.meta.n_entries &&
	     gs_nmatch < WIKI_SEARCH_MAX; i++) {
		if (wiki_read_entry(&pack, i, &e) != 0)
			break;
		if (wiki_read_title(&pack, &e, gs_match_title[gs_nmatch],
				    WIKI_TITLE_MAX) < 0)
			break;
		if (!fold_eq_prefix(gs_match_title[gs_nmatch], q))
			break;
		gs_match_idx[gs_nmatch] = i;
		gs_nmatch++;
	}
	if (gs_nmatch == 0)
		scat(gs_err, "No matches.");
}

static void game_setup_choose_row(int row)
{
	int field = gs_results_field;

	if (row < 0 || row >= gs_nmatch || field < 0)
		return;
	if (field == 0) {
		game_copy_str(gs_start, gs_match_title[row]);
		gs_start_random = 0;
		gs_field = 0;
	} else {
		game_copy_str(gs_end, gs_match_title[row]);
		gs_end_random = 0;
		gs_field = 1;
	}
	gs_sel = row;
	gs_err[0] = '\0';
	game_setup_draw_field(field);
	game_setup_draw_hint();
	game_setup_draw_results();
	nug_show();
}

static void game_setup_try_start(void)
{
	int se = -1, te = -1;
	char st[WIKI_TITLE_MAX], tt[WIKI_TITLE_MAX];

	gs_err[0] = '\0';
	if (!pack_open) {
		scat(gs_err, "No corpus loaded.");
		game_setup_draw();
		return;
	}
	if (gs_start_random) {
		if (game_random_pick(-1, &se, st) < 0) {
			scat(gs_err, "Could not pick a random start.");
			game_setup_draw();
			return;
		}
	} else {
		if (!gs_start[0]) {
			scat(gs_err, "Enter a start article title.");
			game_setup_draw();
			return;
		}
		if (game_lookup_title(gs_start, &se, st) < 0) {
			scat(gs_err, "Start article not found.");
			game_setup_draw();
			return;
		}
	}
	if (gs_end_random) {
		if (game_random_pick(se, &te, tt) < 0) {
			scat(gs_err, "Could not pick a random end.");
			game_setup_draw();
			return;
		}
	} else {
		if (!gs_end[0]) {
			scat(gs_err, "Enter an end article title.");
			game_setup_draw();
			return;
		}
		if (game_lookup_title(gs_end, &te, tt) < 0) {
			scat(gs_err, "End article not found.");
			game_setup_draw();
			return;
		}
	}
	if (se == te) {
		scat(gs_err, "Start and end must be different articles.");
		game_setup_draw();
		return;
	}
	game_setup_close();
	if (start_game_round(se, te, st, tt) != 0) {
		game.active = 0;
		game_update_menus();
		set_status("Cannot start Wiki Game");
		draw_article();
	}
}

static int game_setup_click(int x, int y, int clicks)
{
	int rw = nug_text_w(NUG_SYSTEM, "Random", 6) + 24;
	int tw = nug_text_w(NUG_SYSTEM, "Title:", 6) + 24;

	if (y >= GW_BTN_Y && y < GW_BTN_Y + GW_BTN_H) {
		if (x >= GW_CANCEL_BTN_X && x < GW_CANCEL_BTN_X + GW_BTN_W) {
			game_setup_close();
			return 1;
		}
		if (x >= GW_START_BTN_X && x < GW_START_BTN_X + GW_BTN_W) {
			game_setup_try_start();
			return 1;
		}
	}
	if (gs_results_field >= 0 && x >= 12 && x < GW_W - 12 &&
	    y >= GW_LIST_Y && y < GW_LIST_Y + GW_RES_ROWS * GW_ROW_H) {
		int row = gs_top + (y - GW_LIST_Y) / GW_ROW_H;

		if (row >= 0 && row < gs_nmatch) {
			gs_sel = row;
			if (clicks >= 2)
				game_setup_choose_row(row);
			else {
				game_setup_draw_results();
				nug_show();
			}
		}
		return 1;
	}
	if (y >= GW_START_ROW_Y && y < GW_START_ROW_Y + 16) {
		if (x >= GW_RADIO_RAND_X && x < GW_RADIO_RAND_X + rw) {
			gs_start_random = 1;
			if (gs_field == 0)
				gs_field = -1;
			gs_err[0] = '\0';
			game_setup_clear_results();
			game_setup_draw();
			return 1;
		}
		if (x >= GW_RADIO_TITLE_X && x < GW_RADIO_TITLE_X + tw) {
			gs_start_random = 0;
			gs_field = 0;
			gs_err[0] = '\0';
			game_setup_clear_results();
			game_setup_draw();
			return 1;
		}
	}
	if (y >= GW_END_ROW_Y && y < GW_END_ROW_Y + 16) {
		if (x >= GW_RADIO_RAND_X && x < GW_RADIO_RAND_X + rw) {
			gs_end_random = 1;
			if (gs_field == 1)
				gs_field = -1;
			gs_err[0] = '\0';
			game_setup_clear_results();
			game_setup_draw();
			return 1;
		}
		if (x >= GW_RADIO_TITLE_X && x < GW_RADIO_TITLE_X + tw) {
			gs_end_random = 0;
			gs_field = 1;
			gs_err[0] = '\0';
			game_setup_clear_results();
			game_setup_draw();
			return 1;
		}
	}
	if (x >= 16 && x < GW_W - 16) {
		if (y >= GW_START_FIELD_Y &&
		    y < GW_START_FIELD_Y + GW_FIELD_H) {
			gs_start_random = 0;
			gs_field = 0;
			gs_err[0] = '\0';
			game_setup_clear_results();
			game_setup_draw();
			return 1;
		}
		if (y >= GW_END_FIELD_Y && y < GW_END_FIELD_Y + GW_FIELD_H) {
			gs_end_random = 0;
			gs_field = 1;
			gs_err[0] = '\0';
			game_setup_clear_results();
			game_setup_draw();
			return 1;
		}
	}
	return 1;
}

static int game_setup_event(struct nug_event *e)
{
	int i, changed = 0, had_results;

	if (gwin < 0 || e->win != gwin)
		return 0;
	switch (e->type) {
	case NUG_CLOSED:
		game_setup_close();
		return 1;
	case NUG_EXPOSE:
		game_setup_draw();
		return 1;
	case NUG_DOWN:
		return game_setup_click(e->x, e->y, e->clicks);
	case NUG_KEY:
		if (e->n <= 0)
			return 1;
		if (e->key[0] == 033 && e->n >= 3 && e->key[1] == '[') {
			if (gs_results_field >= 0 && gs_nmatch > 0) {
				if (e->key[2] == 'A' && gs_sel > 0) {
					gs_sel--;
					if (gs_sel < gs_top)
						gs_top = gs_sel;
				} else if (e->key[2] == 'B' &&
					   gs_sel + 1 < gs_nmatch) {
					gs_sel++;
					if (gs_sel >= gs_top + GW_RES_ROWS)
						gs_top = gs_sel - GW_RES_ROWS + 1;
				}
				game_setup_draw_results();
				nug_show();
			}
			return 1;
		}
		if (e->key[0] == 033) {
			if (e->n == 1)
				game_setup_close();
			return 1;
		}
		had_results = gs_results_field >= 0;
		for (i = 0; i < e->n; i++) {
			char c = e->key[i];
			char *buf;
			int *is_random;

			if (c == '\r' || c == '\n') {
				if (changed) {
					game_setup_draw_field(gs_field);
					game_setup_draw_hint();
					if (had_results)
						game_setup_draw_results();
					nug_show();
					changed = 0;
				}
				if (gs_field < 0)
					return 1;
				if (gs_field == 0) {
					buf = gs_start;
					is_random = &gs_start_random;
				} else {
					buf = gs_end;
					is_random = &gs_end_random;
				}
				if (*is_random)
					return 1;
				if (gs_results_field == gs_field &&
				    gs_nmatch > 0) {
					game_setup_choose_row(gs_sel);
				} else {
					game_setup_run_search(gs_field);
					game_setup_draw_hint();
					game_setup_draw_results();
					nug_show();
				}
				return 1;
			}
			if (gs_field == 0) {
				buf = gs_start;
				is_random = &gs_start_random;
			} else if (gs_field == 1) {
				buf = gs_end;
				is_random = &gs_end_random;
			} else {
				continue;
			}
			if (*is_random)
				continue;
			if (c == 8 || c == 127) {
				int len = (int)strlen(buf);
				if (len > 0) {
					buf[len - 1] = '\0';
					changed = 1;
				}
			} else if (c >= 32 && c < 127) {
				int len = (int)strlen(buf);
				if (len < WIKI_TITLE_MAX - 1) {
					buf[len++] = c;
					buf[len] = '\0';
					changed = 1;
				}
			}
			if (changed && gs_results_field >= 0) {
				game_setup_clear_results();
				had_results = 1;
			}
			if (changed)
				gs_err[0] = '\0';
		}
		if (changed) {
			game_setup_draw_field(gs_field);
			game_setup_draw_hint();
			if (had_results)
				game_setup_draw_results();
			nug_show();
		}
		return 1;
	default:
		return 1;
	}
}

/* Draw the end-of-round stats dialog. */
static void game_stats_draw(int win, int aw, int ah, int scroll, int rows,
			    int list_y)
{
	char line[WIKI_TITLE_MAX + 32];
	char tbuf[16], nbuf[16];
	int x = 16, maxw = aw - 32;
	int y, r, total = game.path_n + 1;
	int by = ah - 28;
	int bx = aw - 16 - 64;
	int okw = nug_text_w(NUG_SYSTEM, "OK", 2);

	nug_fill(win, 0, 0, aw, ah, NUG_WHITE);
	game_heading(win, x, 12, "Wiki Game Complete");
	y = 30;
	line[0] = '\0';
	game_format_time(game.elapsed_sec, tbuf);
	scat(line, "Time: ");
	scat(line, tbuf);
	scat(line, "   Clicks: ");
	fmt_uint(nbuf, (unsigned long)game.clicks);
	scat(line, nbuf);
	nug_text(win, x, y, NUG_SYSTEM, NUG_TEXT_BLACK, line, (int)strlen(line));

	y = 44;
	line[0] = '\0';
	scat(line, "Target: ");
	scat(line, game.target_title);
	r = game_fit_chars(line, maxw);
	nug_text(win, x, y, NUG_SYSTEM, NUG_TEXT_BLACK, line, r);

	nug_fill(win, x, 62, aw - x, 63, NUG_BLACK);
	nug_text(win, x, 68, NUG_SYSTEM, NUG_TEXT_BLACK, "Path:", 5);

	for (r = 0; r < rows; r++) {
		int idx = scroll + r;

		if (idx >= total)
			break;
		line[0] = '\0';
		if (idx == 0) {
			scat(line, "Start: ");
			scat(line, game.start_title);
		} else {
			fmt_uint(nbuf, (unsigned long)idx);
			scat(line, nbuf);
			scat(line, ". ");
			if (idx - 1 < game.path_n)
				scat(line, game.path[idx - 1]);
		}
		y = list_y + r * 14;
		nug_text(win, x, y, NUG_SYSTEM, NUG_TEXT_BLACK, line,
			 game_fit_chars(line, maxw));
	}

	nug_fill(win, x, by - 8, aw - x, by - 7, NUG_BLACK);
	if (total > rows)
		nug_text(win, x, by + 4, NUG_SYSTEM, NUG_TEXT_BLACK,
			 "Up/Down scroll", 13);
	nug_fill(win, bx, by, bx + 64, by + 20, NUG_WHITE);
	nug_frame(win, bx, by, bx + 64, by + 20);
	nug_frame(win, bx - 1, by - 1, bx + 65, by + 21);
	nug_text(win, bx + (64 - okw) / 2, by + 4, NUG_SYSTEM,
		 NUG_TEXT_BLACK, "OK", 2);
	nug_show();
}

static void game_show_stats_modal(void)
{
	struct nug_event e;
	int aw = 420, ah = 280;
	int win, list_y = 82, rows, total, max_scroll, scroll = 0;
	int by, bx = 0;

	if (aw > nug_screen_w - 12)
		aw = nug_screen_w - 12;
	if (aw < 240)
		aw = 240;
	if (ah > nug_screen_h - 20)
		ah = nug_screen_h - 20;
	if (ah < 180)
		ah = 180;
	by = ah - 28;
	bx = aw - 16 - 64;
	rows = (by - 10 - list_y) / 14;
	if (rows < 1)
		rows = 1;
	total = game.path_n + 1;
	max_scroll = total > rows ? total - rows : 0;

	win = nug_window(aw, ah, NUG_REDRAWS, "Wiki Game Stats");
	if (win < 0)
		return;
	game_stats_draw(win, aw, ah, scroll, rows, list_y);
	for (;;) {
		if (nug_event(&e, -1) < 0)
			break;
		if (e.win != win)
			continue;
		switch (e.type) {
		case NUG_EXPOSE:
			game_stats_draw(win, aw, ah, scroll, rows, list_y);
			break;
		case NUG_DOWN:
			if (e.x >= bx && e.x < bx + 64 &&
			    e.y >= by && e.y < by + 20)
				goto done;
			break;
		case NUG_KEY:
			if (e.n <= 0)
				break;
			if (e.key[0] == '\r' || e.key[0] == '\n' ||
			    e.key[0] == ' ' ||
			    (e.key[0] == 033 && e.n == 1))
				goto done;
			if (e.key[0] == 033 && e.n >= 3 && e.key[1] == '[') {
				int ns = scroll;
				if (e.key[2] == 'A')
					ns--;
				else if (e.key[2] == 'B')
					ns++;
				if (ns < 0)
					ns = 0;
				if (ns > max_scroll)
					ns = max_scroll;
				if (ns != scroll) {
					scroll = ns;
					game_stats_draw(win, aw, ah, scroll,
							rows, list_y);
				}
			}
			break;
		case NUG_CLOSED:
			goto done;
		default:
			break;
		}
	}
done:
	nug_close(win);
}

static void game_finish(void)
{
	if (!game.active || game.finished)
		return;
	game.finished = 1;
	game_timer_pause();
	game.elapsed_sec = (int)(game_elapsed_ms() / 1000);
	if (game.elapsed_sec < 0)
		game.elapsed_sec = 0;
	game_show_stats_modal();
	game.active = 0;
	game.finished = 0;
	game.pending_click = 0;
	game_update_menus();
	draw_article();
}

static void game_end_mode(void)
{
	if (!game.active)
		return;
	game.active = 0;
	game.finished = 0;
	game.pending_click = 0;
	game_update_menus();
	draw_article();
}

static void game_redraw_clock(void)
{
	int sec;

	if (!game.active || game.finished || art_win < 0)
		return;
	sec = (int)(game_elapsed_ms() / 1000);
	if (sec < 0)
		sec = 0;
	if (sec == game.shown_sec)
		return;
	game.shown_sec = sec;
	update_status_text();
	draw_status_bar(art_win, art_ww, art_wh);
	nug_show();
}

static void close_tab_at(int ti)
{
	int p, i;

	if (game.active)
		return;
	if (ti < 0 || ti >= ntabs)
		return;
	(void)scroll_flush_pending();
	for (p = 0; p < 2; p++) {
		if (panes[p].tab == ti)
			unload_pane(p);
	}
	for (i = ti + 1; i < ntabs; i++)
		tabs[i - 1] = tabs[i];
	ntabs--;
	for (p = 0; p < 2; p++) {
		if (panes[p].tab > ti)
			panes[p].tab--;
		else if (panes[p].tab == ti)
			panes[p].tab = -1;
	}
	if (ntabs == 0) {
		/* Always keep one Search tab — never an empty window. */
		unload_pane(0);
		unload_pane(1);
		panes[0].tab = panes[1].tab = -1;
		split_on = 0;
		focus_pane = 0;
		open_home_tab();
		return;
	}
	/* Focus a remaining tab in focus pane */
	if (panes[focus_pane].tab < 0 || panes[focus_pane].tab >= ntabs) {
		int pick = ti < ntabs ? ti : ntabs - 1;
		panes[focus_pane].tab = pick;
		load_pane_tab(focus_pane, pick);
	} else if (!panes[focus_pane].loaded && !is_home_tab(panes[focus_pane].tab)) {
		load_pane_tab(focus_pane, panes[focus_pane].tab);
	} else if (is_home_tab(panes[focus_pane].tab)) {
		load_pane_tab(focus_pane, panes[focus_pane].tab);
	}
	if (split_on) {
		int other = 1 - focus_pane;
		if (panes[other].tab < 0 || panes[other].tab >= ntabs) {
			unload_pane(other);
			panes[other].tab = -1;
		} else if (!panes[other].loaded && panes[other].tab != panes[focus_pane].tab) {
			load_pane_tab(other, panes[other].tab);
		}
	}
	update_art_title();
	draw_article();
}

static void switch_tab(int ti)
{
	int other;
	if (ti < 0 || ti >= ntabs)
		return;
	(void)scroll_flush_pending();
	other = 1 - focus_pane;
	if (split_on && panes[other].tab == ti) {
		/* Swap focus to the pane already showing it */
		focus_pane = other;
		update_art_title();
		draw_article();
		return;
	}
	if (panes[focus_pane].tab == ti && panes[focus_pane].loaded) {
		draw_article();
		return;
	}
	if (load_pane_tab(focus_pane, ti) != 0) {
		set_status("Cannot load article");
		return;
	}
	update_art_title();
	draw_article();
}

static void go_back(void)
{
	struct art_pane *pn = fpane();
	struct art_tab *t;
	int prev;

	if (game.active)
		return;
	(void)scroll_flush_pending();
	if (pn->tab < 0 || pn->tab >= ntabs) {
		open_home_tab();
		return;
	}
	if (is_home_tab(pn->tab))
		return;
	t = &tabs[pn->tab];
	if (t->nhist <= 0) {
		close_tab_at(pn->tab);
		return;
	}
	t->nhist--;
	prev = t->hist[t->nhist];
	t->entry = prev;
	t->scroll_off = 0;
	if (load_pane_tab(focus_pane, pn->tab) != 0)
		set_status("Cannot load article");
	else {
		update_art_title();
		draw_article();
	}
}

static void go_random(void)
{
	struct wiki_idx e;
	char tbuf[WIKI_TITLE_MAX];
	uint32_t n;
	int try, pick = -1;

	if (game.active)
		return;
	if (!pack_open) {
		set_status("Open a corpus first");
		return;
	}
	n = pack.meta.n_entries;
	if (n == 0)
		return;
	for (try = 0; try < 40; try++) {
		pick = (int)((unsigned)rand() % n);
		if (wiki_read_entry(&pack, pick, &e) != 0)
			continue;
		if (!(e.flags & WIKI_IDX_REDIRECT))
			break;
		pick = -1;
	}
	if (pick < 0)
		return;
	tbuf[0] = '\0';
	if (wiki_read_title(&pack, &e, tbuf, sizeof(tbuf)) < 0)
		scat(tbuf, "...");
	busy_show("Loading article: ", tbuf);
	open_entry(pick, 0, prefs.random_new_tab ? 1 : 0);
}

static void toggle_split(void)
{
	if (game.active)
		return;
	(void)scroll_flush_pending();
	if (!split_on) {
		if (ntabs < 1) {
			set_status("Open an article first");
			return;
		}
		split_on = 1;
		if (panes[1].tab < 0 || panes[1].tab >= ntabs) {
			/* Prefer a different tab than left */
			int i, pick = -1;
			for (i = 0; i < ntabs; i++) {
				if (i != panes[0].tab) {
					pick = i;
					break;
				}
			}
			if (pick >= 0) {
				panes[1].tab = pick;
				load_pane_tab(1, pick);
			} else {
				panes[1].tab = -1;
				unload_pane(1);
			}
		} else if (!panes[1].loaded) {
			load_pane_tab(1, panes[1].tab);
		}
	} else {
		int keep = focus_pane;
		if (keep == 0) {
			unload_pane(1);
			panes[1].tab = -1;
		} else {
			unload_pane(0);
			panes[0] = panes[1];
			memset(&panes[1], 0, sizeof(panes[1]));
			wiki_article_init(&panes[1].art);
			layout_init(&panes[1].lay);
			panes[1].tab = -1;
			panes[1].loaded = 0;
		}
		split_on = 0;
		focus_pane = 0;
		rewrap_pane(0);
	}
	update_art_title();
	draw_article();
}

static void reorder_tab(int from, int to)
{
	struct art_tab tmp;
	int p;

	if (from < 0 || from >= ntabs || to < 0 || to >= ntabs || from == to)
		return;
	tmp = tabs[from];
	if (from < to) {
		int i;
		for (i = from; i < to; i++)
			tabs[i] = tabs[i + 1];
	} else {
		int i;
		for (i = from; i > to; i--)
			tabs[i] = tabs[i - 1];
	}
	tabs[to] = tmp;
	for (p = 0; p < 2; p++) {
		int t = panes[p].tab;
		if (t == from)
			panes[p].tab = to;
		else if (from < to) {
			if (t > from && t <= to)
				panes[p].tab = t - 1;
		} 		else {
			if (t >= to && t < from)
				panes[p].tab = t + 1;
		}
	}
}

static int restore_session(void)
{
	struct session_state s;
	int i, ok = 0;

	if (!pack_open)
		return -1;
	/* Restore whenever a session file exists. Prefs.save_tabs gates
	 * writing; if prefs failed to persist but the session did, still
	 * bring tabs back and re-enable the flag. */
	if (session_load(&s) < 0)
		return -1;
	if (!prefs.save_tabs) {
		prefs.save_tabs = 1;
		prefs_save(&prefs);
	}
	ntabs = 0;
	for (i = 0; i < s.ntabs && i < ART_TAB_MAX; i++) {
		char tbuf[WIKI_TITLE_MAX];
		int resolved;
		memset(&tabs[ntabs], 0, sizeof(tabs[ntabs]));
		if (s.tab[i].entry < 0) {
			tabs[ntabs].entry = -1;
			if (s.tab[i].title[0])
				memcpy(tabs[ntabs].title, s.tab[i].title, WIKI_TITLE_MAX);
			else {
				tabs[ntabs].title[0] = 'S';
				tabs[ntabs].title[1] = 'e';
				tabs[ntabs].title[2] = 'a';
				tabs[ntabs].title[3] = 'r';
				tabs[ntabs].title[4] = 'c';
				tabs[ntabs].title[5] = 'h';
				tabs[ntabs].title[6] = '\0';
			}
			ntabs++;
			ok = 1;
			continue;
		}
		resolved = resolve_entry(s.tab[i].entry, NULL, tbuf);
		if (resolved < 0)
			continue;
		tabs[ntabs].entry = resolved;
		tabs[ntabs].scroll_off = s.tab[i].scroll_off;
		if (s.tab[i].title[0])
			memcpy(tabs[ntabs].title, s.tab[i].title, WIKI_TITLE_MAX);
		else {
			int j;
			for (j = 0; j < WIKI_TITLE_MAX - 1 && tbuf[j]; j++)
				tabs[ntabs].title[j] = tbuf[j];
			tabs[ntabs].title[j] = '\0';
		}
		tabs[ntabs].nhist = s.tab[i].nhist;
		if (tabs[ntabs].nhist > WIKI_HIST_MAX)
			tabs[ntabs].nhist = WIKI_HIST_MAX;
		memcpy(tabs[ntabs].hist, s.tab[i].hist,
		       sizeof(int) * (size_t)tabs[ntabs].nhist);
		ntabs++;
		ok = 1;
	}
	if (!ok)
		return -1;
	div_pct = s.div_pct;
	focus_pane = s.focus ? 1 : 0;
	split_on = s.split && ntabs >= 1;
	panes[0].tab = (s.pane0 >= 0 && s.pane0 < ntabs) ? s.pane0 : 0;
	panes[1].tab = (s.pane1 >= 0 && s.pane1 < ntabs) ? s.pane1 : -1;
	if (panes[1].tab == panes[0].tab)
		panes[1].tab = -1;
	if (s.toc_open != toc_open) {
		toc_open = s.toc_open ? 1 : 0;
		prefs.toc_open = toc_open;
		nug_item_check(M_TOC, toc_open);
	}
	ensure_art_window();
	if (load_pane_tab(0, panes[0].tab) != 0) {
		ntabs = 0;
		return -1;
	}
	if (split_on && panes[1].tab >= 0)
		load_pane_tab(1, panes[1].tab);
	else
		split_on = 0;
	update_art_title();
	art_need_draw = 1;
	return 0;
}

static void save_geom_if_dirty(void)
{
	if (!geom_dirty)
		return;
	prefs.art_x = art_x;
	prefs.art_y = art_y;
	prefs.art_w = art_norm_w;
	prefs.art_h = art_norm_h;
	prefs.art_max = art_max ? 1 : 0;
	prefs.toc_open = toc_open ? 1 : 0;
	prefs.toc_w = toc_w;
	prefs_save(&prefs);
	geom_dirty = 0;
}

/* ---- single window ---- */

static void ensure_art_window(void)
{
	int flags = NUG_GROW | NUG_OWN_GROW | NUG_REDRAWS | NUG_MAX_NO_TITLE;
	if (art_win >= 0)
		return;
	if (art_max)
		flags |= NUG_MAXIMIZED;
	art_win = nug_window_at(art_x, art_y, art_norm_w, art_norm_h,
				flags, "NugWiki");
	if (art_win >= 0)
		nug_min_size(art_win, 320, 180);
}

#define TAB_TOC_W   18
#define TAB_START_X (4 + TAB_TOC_W + 2)
#define TAB_CLOSE_W 14
#define TAB_PLUS_W  18

static int tab_width(void)
{
	int avail = art_ww - TAB_START_X - TAB_PLUS_W - 8;
	int w = avail / (ntabs > 0 ? ntabs : 1);
	if (w > 120)
		w = 120;
	if (w < 48)
		w = 48;
	return w;
}

/* Returns TAB_HIT_* or tab index (>=0). Sets tab_hit_ti for CLOSE. */
static int tab_hit_test(int x, int y)
{
	int tw, i, x0, plus_x;

	tab_hit_ti = -1;
	if (y < 0 || y >= ART_TAB_H || ntabs <= 0)
		return TAB_HIT_NONE;
	if (x >= 4 && x < 4 + TAB_TOC_W - 2)
		return TAB_HIT_TOC;
	tw = tab_width();
	for (i = 0; i < ntabs; i++) {
		x0 = TAB_START_X + i * tw;
		if (x < x0 || x >= x0 + tw - 2)
			continue;
		/* Close box on the right of the tab */
		if (!game.active && x >= x0 + tw - 2 - TAB_CLOSE_W) {
			tab_hit_ti = i;
			return TAB_HIT_CLOSE;
		}
		return i;
	}
	plus_x = TAB_START_X + ntabs * tw;
	if (!game.active && x >= plus_x && x < plus_x + TAB_PLUS_W)
		return TAB_HIT_PLUS;
	return TAB_HIT_NONE;
}

static void draw_art_tab_strip(void)
{
	int i, tw, x, y = 2, h = ART_TAB_H - 4, plus_x;
	int active0 = panes[0].tab;
	int active1 = split_on ? panes[1].tab : -1;
	char glyph;

	if (ntabs <= 0)
		return;
	tw = tab_width();
	nug_fill(art_win, 0, 0, art_ww, ART_TAB_H, NUG_WHITE);
	nug_fill(art_win, 0, ART_TAB_H - 1, art_ww, ART_TAB_H, NUG_BLACK);

	/* Left-side TOC sidebar toggle button ('<' / '>') */
	if (prefs.toc_side == TOC_SIDE_RIGHT)
		glyph = toc_open ? '>' : '<';
	else
		glyph = toc_open ? '<' : '>';
	nug_fill(art_win, 4, y, 4 + TAB_TOC_W - 2, ART_TAB_H, NUG_WHITE);
	nug_frame(art_win, 4, y, 4 + TAB_TOC_W - 2, ART_TAB_H);
	{
		int gx = 4 + (TAB_TOC_W - 2 - nug_text_w(NUG_SYSTEM, &glyph, 1)) / 2;
		nug_text(art_win, gx, y + 3, NUG_SYSTEM, NUG_TEXT_BLACK, &glyph, 1);
	}

	for (i = 0; i < ntabs; i++) {
		int active = (i == active0 || i == active1);
		int n, cx;
		x = TAB_START_X + i * tw;
		if (active)
			nug_fill(art_win, x, y, x + tw - 2, ART_TAB_H, NUG_WHITE);
		else
			nug_fill(art_win, x, y, x + tw - 2, y + h, NUG_GRAY);
		nug_frame(art_win, x, y, x + tw - 2, ART_TAB_H);
		n = (int)strlen(tabs[i].title);
		{
			int reserve = game.active ? 8 : (8 + TAB_CLOSE_W);
			int maxn = (tw - reserve) / nug_text_w(NUG_SYSTEM, "M", 1);
			if (maxn < 1)
				maxn = 1;
			if (n > maxn)
				n = maxn;
		}
		nug_text(art_win, x + 4, y + 3, NUG_SYSTEM, NUG_TEXT_BLACK,
			 tabs[i].title, n);
		/* Close "x" */
		if (!game.active) {
			cx = x + tw - 2 - TAB_CLOSE_W + 3;
			nug_text(art_win, cx, y + 3, NUG_SYSTEM,
				 NUG_TEXT_BLACK, "x", 1);
		}
	}
	plus_x = TAB_START_X + ntabs * tw;
	nug_fill(art_win, plus_x, y, plus_x + TAB_PLUS_W - 2, ART_TAB_H,
		 game.active ? NUG_GRAY : NUG_WHITE);
	nug_frame(art_win, plus_x, y, plus_x + TAB_PLUS_W - 2, ART_TAB_H);
	nug_text(art_win, plus_x + 4, y + 3, NUG_SYSTEM, NUG_TEXT_BLACK, "+", 1);
}

static void open_home_tab(void)
{
	int ti, pi;

	if (game.active)
		return;
	(void)scroll_flush_pending();
	if (ntabs >= ART_TAB_MAX) {
		set_status("Too many tabs (max 8)");
		draw_article();
		return;
	}
	ti = ntabs++;
	memset(&tabs[ti], 0, sizeof(tabs[ti]));
	tabs[ti].entry = -1;
	tabs[ti].title[0] = 'S';
	tabs[ti].title[1] = 'e';
	tabs[ti].title[2] = 'a';
	tabs[ti].title[3] = 'r';
	tabs[ti].title[4] = 'c';
	tabs[ti].title[5] = 'h';
	tabs[ti].title[6] = '\0';
	/* title stays "Search"; main_tab (Search vs Bookmarks) is separate */
	ensure_art_window();
	pi = focus_pane;
	if (!split_on)
		pi = 0;
	focus_pane = pi;
	if (panes[pi].loaded)
		unload_pane(pi);
	panes[pi].tab = ti;
	panes[pi].loaded = 0;
	set_status("Type a title, then Return");
	update_art_title();
	draw_article();
}

static int home_list_rows(int pi)
{
	int x0, y0, x1, y1, h, rows;
	pane_rect(pi, &x0, &y0, &x1, &y1);
	h = (y1 - y0) - TAB_H - 8;
	rows = h / ROW_H;
	return rows > 1 ? rows : 1;
}

static void draw_scrollbar_for_pane(int pi)
{
	struct art_pane *pn = &panes[pi];
	int x0, y0, x1, y1, rows, vis, nitems, top;

	if (pi == 1 && !split_on)
		return;
	pane_rect(pi, &x0, &y0, &x1, &y1);
	if (is_home_tab(pn->tab)) {
		rows = home_list_rows(pi);
		nitems = (main_tab == TAB_SEARCH) ? (searched ? nmatch : 0) : bms.n;
		vis = (main_tab == TAB_SEARCH) ? rows - 1 : rows;
		top = home_disp_top();
		draw_scrollbar(art_win, x1, art_wh, y0 + TAB_H,
			       nitems > 0 ? nitems : 1, vis > 0 ? vis : 1, top);
		return;
	}
	if (!pn->loaded)
		return;
	rows = pane_rows(pi);
	draw_scrollbar(art_win, x1, art_wh, y0, pn->lay.nlines, rows,
		       pane_disp_top(pn));
}

/* Draw the search input as a normal white text field (not an inactive-tab
 * dither strip). */
static void draw_home_search_field(int pi)
{
	int x0, y0, x1, y1, fx0, fy0, fx1, fy1;
	char prompt[96];

	if (art_win < 0)
		return;
	pane_rect(pi, &x0, &y0, &x1, &y1);
	fx0 = x0 + 4;
	fy0 = y0 + TAB_H + 2;
	fx1 = x1 - SBW - 4;
	fy1 = y0 + TAB_H + ROW_H + 4;
	prompt[0] = '\0';
	scat(prompt, "Search: ");
	scat(prompt, query);
	if (pi == focus_pane)
		scat(prompt, "_");
	nug_fill(art_win, fx0, fy0, fx1, fy1, NUG_WHITE);
	nug_frame(art_win, fx0, fy0, fx1, fy1);
	nug_text(art_win, x0 + MX, y0 + TAB_H + 4, NUG_SYSTEM, NUG_TEXT_BLACK,
		 prompt, (int)strlen(prompt));
}

/* Redraw only the search prompt line; plus the result list/scrollbar when a
 * previous search is cleared.  Avoids a full-window repaint on every key. */
static void redraw_home_query(int pi, int was_searched)
{
	int x0, y0, x1, y1;
	int tc = dark_mode() ? NUG_TEXT_WHITE : NUG_TEXT_BLACK;

	if (art_win < 0)
		return;
	pane_rect(pi, &x0, &y0, &x1, &y1);
	draw_home_search_field(pi);
	if (was_searched) {
		int ly0 = y0 + TAB_H + ROW_H + 4;

		nug_fill(art_win, x0, ly0, x1 - SBW, y1,
			 dark_mode() ? NUG_BLACK : NUG_WHITE);
		if (!searched && query_len == 0) {
			nug_text(art_win, x0 + MX, y0 + TAB_H + ROW_H + 12,
				 NUG_SYSTEM, tc,
				 "Type a title, then press Return.", 32);
		}
		draw_scrollbar_for_pane(pi);
		if (pi == focus_pane)
			nug_frame(art_win, x0, y0, x1, y1);
		update_status_text();
		draw_status_bar(art_win, art_ww, art_wh);
	}
	nug_show();
}

static void draw_home_pane(int pi)
{
	int x0, y0, x1, y1, i, y, rows, nitems, tw1, tw2, x, vis;
	int tc = dark_mode() ? NUG_TEXT_WHITE : NUG_TEXT_BLACK;

	pane_rect(pi, &x0, &y0, &x1, &y1);
	nug_fill(art_win, x0, y0, x1, y1, dark_mode() ? NUG_BLACK : NUG_WHITE);

	tw1 = nug_text_w(NUG_SYSTEM, "Search", 6) + 24;
	tw2 = nug_text_w(NUG_SYSTEM, "Bookmarks", 9) + 24;
	x = x0 + 4;
	nug_fill(art_win, x0, y0, x1 - SBW, y0 + TAB_H, dark_mode() ? NUG_BLACK : NUG_WHITE);
	nug_fill(art_win, x0, y0 + TAB_H - 1, x1 - SBW, y0 + TAB_H, NUG_BLACK);
	if (main_tab == TAB_SEARCH)
		nug_fill(art_win, x, y0 + 2, x + tw1, y0 + TAB_H, dark_mode() ? NUG_BLACK : NUG_WHITE);
	else
		nug_fill(art_win, x, y0 + 2, x + tw1, y0 + TAB_H - 4, NUG_GRAY);
	nug_frame(art_win, x, y0 + 2, x + tw1, y0 + TAB_H);
	nug_text(art_win, x + 12, y0 + 6, NUG_SYSTEM, tc, "Search", 6);
	x += tw1 + 2;
	if (main_tab == TAB_BOOKMARKS)
		nug_fill(art_win, x, y0 + 2, x + tw2, y0 + TAB_H, dark_mode() ? NUG_BLACK : NUG_WHITE);
	else
		nug_fill(art_win, x, y0 + 2, x + tw2, y0 + TAB_H - 4, NUG_GRAY);
	nug_frame(art_win, x, y0 + 2, x + tw2, y0 + TAB_H);
	nug_text(art_win, x + 12, y0 + 6, NUG_SYSTEM, tc, "Bookmarks", 9);

	rows = home_list_rows(pi);
	if (main_tab == TAB_SEARCH) {
		draw_home_search_field(pi);
		nitems = searched ? nmatch : 0;
		vis = rows - 1;
		for (i = 0; i < nitems; i++) {
			int row = i - list_top;
			if (row < 0 || row >= vis)
				continue;
			y = y0 + TAB_H + ROW_H + 8 + row * ROW_H;
			if (i == sel_match)
				nug_fill(art_win, x0 + MX - 2, y - 1,
					 x1 - SBW - 4, y + ROW_H - 2, NUG_GRAY);
			nug_text(art_win, x0 + MX, y, NUG_SYSTEM, tc,
				 match_title[i], (int)strlen(match_title[i]));
		}
		if (!searched && query_len == 0) {
			nug_text(art_win, x0 + MX, y0 + TAB_H + ROW_H + 12, NUG_SYSTEM, tc,
				 "Type a title, then press Return.", 32);
		}
		draw_scrollbar_for_pane(pi);
	} else {
		nitems = bms.n;
		vis = rows;
		for (i = 0; i < nitems; i++) {
			int row = i - list_top;
			if (row < 0 || row >= vis)
				continue;
			y = y0 + TAB_H + 6 + row * ROW_H;
			if (i == sel_match)
				nug_fill(art_win, x0 + MX - 2, y - 1,
					 x1 - SBW - 4, y + ROW_H - 2, NUG_GRAY);
			nug_text(art_win, x0 + MX, y, NUG_SYSTEM, tc,
				 bms.item[i].title, (int)strlen(bms.item[i].title));
		}
		if (nitems == 0) {
			nug_text(art_win, x0 + MX, y0 + TAB_H + 12, NUG_SYSTEM, tc,
				 "No bookmarks yet. Cmd-D while reading.", 38);
		}
		draw_scrollbar_for_pane(pi);
	}
	if (pi == focus_pane)
		nug_frame(art_win, x0, y0, x1, y1);
}

static void draw_pane_content(int pi)
{
	struct art_pane *pn = &panes[pi];
	int x0, y0, x1, y1, fw, fh, step, text_w, text_h, stride, r, i, rows;
	int ox, oy;

	pane_rect(pi, &x0, &y0, &x1, &y1);
	if (is_home_tab(pn->tab)) {
		draw_home_pane(pi);
		return;
	}
	if (!pn->loaded) {
		nug_fill(art_win, x0, y0, x1, y1, dark_mode() ? NUG_BLACK : NUG_WHITE);
		if (pi == focus_pane)
			nug_text(art_win, x0 + MX, y0 + MY, NUG_SYSTEM,
				 dark_mode() ? NUG_TEXT_WHITE : NUG_TEXT_BLACK,
				 "Open an article", 15);
		return;
	}
	fw = fonts[cur_font()].w;
	fh = fonts[cur_font()].h;
	step = fh + LINE_GAP;
	rows = pane_rows(pi);
	text_w = (x1 - x0) - SBW - MX * 2;
	text_h = (y1 - y0) - MY * 2;
	ox = x0 + MX;
	oy = y0 + MY;

	stride = ensure_page_bm(text_w + 2, text_h + 2);
	if (!stride || !page_bm)
		return;
	bm_clear(page_bm, stride, text_h + 2);

	for (r = 0; r < rows; r++) {
		int li = pn->top_line + r;
		int py = r * step;
		const struct wrap_line *wl;

		if (li >= pn->lay.nlines || py + fh > text_h)
			break;
		wl = &pn->lay.lines[li];
		if (wl->flags & LINE_BLANK)
			continue;
		for (i = 0; i < (int)wl->len; i++) {
			uint32_t idx = wl->off + (uint32_t)i;
			int px = i * fw;
			if (px + fw > text_w)
				break;
			draw_glyph(page_bm, stride, px, py,
				   (unsigned char)pn->art.text[idx],
				   pn->art.style[idx], cur_font());
		}
		if (wl->flags & LINE_HEADING) {
			int x, uy = py + fh;
			for (x = 0; x < (int)wl->len * fw && x < text_w; x++)
				bm_set(page_bm, stride, x, uy, 1);
		}
	}
	if (dark_mode()) {
		int nwords = stride * (text_h + 2);
		for (i = 0; i < nwords; i++)
			page_bm[i] ^= 0xffffu;
	}

	nug_fill(art_win, x0, y0, x1, y1, dark_mode() ? NUG_BLACK : NUG_WHITE);
	nug_bits_stride(art_win, ox, oy, text_w, text_h, page_bm, stride, NUG_COPY);
	draw_scrollbar_for_pane(pi);
	if (pi == focus_pane) {
		nug_frame(art_win, x0, y0, x1, y1);
	}
}

/* Incremental scroll redraw for a single article pane: shifts existing
 * pixels via nug_scroll() and rasterizes only the newly exposed strip. */
static void draw_pane_scroll(int pi, int old_top)
{
	struct art_pane *pn = &panes[pi];
	int x0, y0, x1, y1, fw, fh, step, text_w, text_h, ox, oy;
	int dlines, dy_px, strip_y0, strip_h, r_first, r_end, r, i, stride, rows;

	pane_rect(pi, &x0, &y0, &x1, &y1);
	if (!pn->loaded || is_home_tab(pn->tab)) {
		draw_pane_content(pi);
		return;
	}
	fw = fonts[cur_font()].w;
	fh = fonts[cur_font()].h;
	step = fh + LINE_GAP;
	rows = pane_rows(pi);
	text_w = (x1 - x0) - SBW - MX * 2;
	text_h = (y1 - y0) - MY * 2;
	ox = x0 + MX;
	oy = y0 + MY;

	dlines = pn->top_line - old_top;
	dy_px = dlines * step;
	if (dlines == 0) {
		draw_scrollbar_for_pane(pi);
		return;
	}
	if (dy_px >= text_h || -dy_px >= text_h || text_w <= 0 || text_h <= 0) {
		draw_pane_content(pi);
		return;
	}

	nug_scroll(art_win, ox, oy, ox + text_w, oy + text_h, 0, -dy_px);
	if (dy_px > 0) {
		/* scrolled down: pixels moved up, draw bottom exposed strip */
		r_first = (text_h - dy_px) / step;
		if (r_first < 0)
			r_first = 0;
		r_end = rows;
		strip_y0 = r_first * step;
		strip_h = text_h - strip_y0;
	} else {
		/* scrolled up: pixels moved down, draw top exposed strip */
		r_first = 0;
		r_end = -dlines;
		if (r_end > rows)
			r_end = rows;
		strip_y0 = 0;
		strip_h = -dy_px;
	}
	if (strip_h <= 0) {
		draw_scrollbar_for_pane(pi);
		return;
	}

	stride = ensure_page_bm(text_w + 2, strip_h + 2);
	if (!stride || !page_bm)
		return;
	bm_clear(page_bm, stride, strip_h + 2);

	for (r = r_first; r < r_end; r++) {
		int li = pn->top_line + r;
		int py = r * step - strip_y0;
		const struct wrap_line *wl;

		if (li >= pn->lay.nlines || py + fh > strip_h)
			break;
		if (py < 0)
			continue;
		wl = &pn->lay.lines[li];
		if (wl->flags & LINE_BLANK)
			continue;
		for (i = 0; i < (int)wl->len; i++) {
			uint32_t idx = wl->off + (uint32_t)i;
			int px = i * fw;
			if (px + fw > text_w)
				break;
			draw_glyph(page_bm, stride, px, py,
				   (unsigned char)pn->art.text[idx],
				   pn->art.style[idx], cur_font());
		}
		if (wl->flags & LINE_HEADING) {
			int x, uy = py + fh;
			if (uy < strip_h) {
				for (x = 0; x < (int)wl->len * fw && x < text_w; x++)
					bm_set(page_bm, stride, x, uy, 1);
			}
		}
	}
	if (dark_mode()) {
		int nwords = stride * (strip_h + 2);
		for (i = 0; i < nwords; i++)
			page_bm[i] ^= 0xffffu;
	}
	nug_bits_stride(art_win, ox, oy + strip_y0, text_w, strip_h, page_bm, stride, NUG_COPY);
	draw_scrollbar_for_pane(pi);
}

static void update_status_text(void)
{
	struct art_pane *pn = fpane();
	char buf[96], nbuf[16];

	buf[0] = '\0';
	if (game.active) {
		char tbuf[16];
		int sec = game.finished ? game.elapsed_sec :
			(int)(game_elapsed_ms() / 1000);
		if (sec < 0)
			sec = 0;
		game_format_time(sec, tbuf);
		scat(buf, "Time ");
		scat(buf, tbuf);
		scat(buf, "  Clicks ");
		fmt_uint(nbuf, (unsigned long)game.clicks);
		scat(buf, nbuf);
		scat(buf, "  Find: ");
		scat(buf, game.target_title);
	} else if (is_home_tab(pn->tab)) {
		if (main_tab == TAB_SEARCH) {
			if (searched) {
				fmt_uint(nbuf, (unsigned long)nmatch);
				scat(buf, nbuf);
				scat(buf, " matches");
			} else {
				scat(buf, "Type a title, then Return");
			}
		} else {
			fmt_uint(nbuf, (unsigned long)bms.n);
			scat(buf, nbuf);
			scat(buf, " bookmarks");
		}
	} else if (pn->loaded && pn->tab >= 0 && pn->tab < ntabs) {
		scat(buf, tabs[pn->tab].title);
		scat(buf, "  ");
		fmt_uint(nbuf, (unsigned long)(pane_disp_top(pn) + 1));
		scat(buf, nbuf);
		scat(buf, "/");
		fmt_uint(nbuf, (unsigned long)(pn->lay.nlines > 0 ? pn->lay.nlines : 1));
		scat(buf, nbuf);
	} else {
		scat(buf, "NugWiki");
	}
	set_status(buf);
}

/* Cheap redraw while a scroll is pending: only the scrollbar and status
 * line move; page text stays as it was until the idle timer fires. */
static void draw_scroll_preview(int pi)
{
	if (art_win < 0)
		return;
	if (pi != 0 && !split_on)
		return;
	draw_scrollbar_for_pane(pi);
	update_status_text();
	draw_status_bar(art_win, art_ww, art_wh);
	nug_show();
}

static void draw_article(void)
{
	if (art_win < 0)
		return;
	art_drawn = 1;
	art_need_draw = 0;
	art_recompute();
	nug_fill(art_win, 0, 0, art_ww, art_wh, dark_mode() ? NUG_BLACK : NUG_WHITE);
	draw_art_tab_strip();
	draw_toc_sidebar();
	draw_pane_content(0);
	if (split_on) {
		int mid = split_x();
		nug_fill(art_win, mid, content_top(), mid + DIV_W, art_wh - chrome_bot, NUG_GRAY);
		nug_fill(art_win, mid + 1, content_top(), mid + 2, art_wh - chrome_bot, NUG_BLACK);
		draw_pane_content(1);
	}
	update_status_text();
	draw_status_bar(art_win, art_ww, art_wh);
	update_art_pointers();
	nug_show();
}

static void update_art_pointers(void)
{
	short areas[5 * PTR_MAX];
	int n = 0, r, rows, fw, fh, step, pi;
	struct art_pane *pn;
	int x0, y0, x1, y1;

	if (art_win < 0) {
		return;
	}
	if (prefs.link_click != LINK_CLICK_SINGLE) {
		nug_pointer_areas(art_win, NULL, 0);
		return;
	}
	pi = focus_pane;
	pn = &panes[pi];
	if (!pn->loaded) {
		nug_pointer_areas(art_win, NULL, 0);
		return;
	}
	pane_rect(pi, &x0, &y0, &x1, &y1);
	fw = fonts[cur_font()].w;
	fh = fonts[cur_font()].h;
	step = fh + LINE_GAP;
	rows = pane_rows(pi);
	for (r = 0; r < rows && n < PTR_MAX; r++) {
		int li = pn->top_line + r;
		const struct wrap_line *wl;
		uint32_t lo, hi;
		int link;

		if (li >= pn->lay.nlines)
			break;
		wl = &pn->lay.lines[li];
		if (wl->flags & LINE_BLANK || wl->len == 0)
			continue;
		lo = wl->off;
		hi = wl->off + wl->len;
		for (link = 0; link < pn->art.nlinks && n < PTR_MAX; link++) {
			uint32_t a = pn->art.links[link].start;
			uint32_t b = pn->art.links[link].end;
			int lx0, lx1;

			if (b <= lo || a >= hi)
				continue;
			if (a < lo)
				a = lo;
			if (b > hi)
				b = hi;
			lx0 = x0 + MX + (int)(a - wl->off) * fw;
			lx1 = x0 + MX + (int)(b - wl->off) * fw;
			areas[n * 5 + 0] = (short)lx0;
			areas[n * 5 + 1] = (short)(y0 + MY + r * step);
			areas[n * 5 + 2] = (short)lx1;
			areas[n * 5 + 3] = (short)(y0 + MY + r * step + fh);
			areas[n * 5 + 4] = NUG_PTR_HAND;
			n++;
		}
	}
	nug_pointer_areas(art_win, areas, n);
}

static void pane_scroll_to(int pi, int top)
{
	struct art_pane *pn = &panes[pi];
	int rows, max_top, old_disp, old_pending, new_disp;

	if (!pn->loaded)
		return;
	rows = pane_rows(pi);
	max_top = pn->lay.nlines > rows ? pn->lay.nlines - rows : 0;
	if (top < 0)
		top = 0;
	if (top > max_top)
		top = max_top;

	old_disp = pane_disp_top(pn);
	old_pending = pn->scroll_pending;
	if (top == pn->top_line) {
		pn->scroll_pending = 0;
		pn->target_line = pn->top_line;
	} else {
		pn->scroll_pending = 1;
		pn->target_line = top;
	}
	new_disp = pane_disp_top(pn);
	if (pn->tab >= 0 && pn->tab < ntabs)
		tabs[pn->tab].scroll_off =
			layout_offset_for_line(&pn->lay, new_disp);
	if (old_disp != new_disp || old_pending != pn->scroll_pending)
		draw_scroll_preview(pi);
	if (scroll_any_pending())
		scroll_arm_timer();
}

static void home_scroll_to(int pi, int top)
{
	int rows = home_list_rows(pi);
	int nitems = (main_tab == TAB_SEARCH) ? (searched ? nmatch : 0) : bms.n;
	int vis = (main_tab == TAB_SEARCH) ? rows - 1 : rows;
	int max_top, old_disp, old_pending, new_disp;

	if (vis < 1)
		vis = 1;
	max_top = nitems > vis ? nitems - vis : 0;
	if (top < 0)
		top = 0;
	if (top > max_top)
		top = max_top;

	old_disp = home_disp_top();
	old_pending = home_scroll_pending;
	if (top == list_top) {
		home_scroll_pending = 0;
		home_scroll_target = list_top;
	} else {
		home_scroll_pending = 1;
		home_scroll_target = top;
	}
	new_disp = home_disp_top();
	if (old_disp != new_disp || old_pending != home_scroll_pending)
		draw_scroll_preview(pi);
	if (scroll_any_pending())
		scroll_arm_timer();
}

static void art_scroll_by(int delta)
{
	struct art_pane *pn = fpane();
	if (!pn->loaded)
		return;
	pane_scroll_to(focus_pane, pane_disp_top(pn) + delta);
}

static void art_scroll_page(int dir)
{
	int rows = pane_rows(focus_pane);
	int step = rows > PAGE_KEEP ? rows - PAGE_KEEP : 1;
	art_scroll_by(dir * step);
}

static int link_at_offset(struct art_pane *pn, uint32_t off)
{
	int i;
	for (i = 0; i < pn->art.nlinks; i++) {
		if (off >= pn->art.links[i].start && off < pn->art.links[i].end)
			return i;
	}
	return -1;
}

static uint32_t xy_to_offset(int pi, int x, int y)
{
	struct art_pane *pn = &panes[pi];
	int x0, y0, x1, y1;
	int fw = fonts[cur_font()].w;
	int step = fonts[cur_font()].h + LINE_GAP;
	int row, li, col;
	const struct wrap_line *wl;

	pane_rect(pi, &x0, &y0, &x1, &y1);
	if (!pn->loaded || pn->lay.nlines == 0)
		return 0;
	row = (y - (y0 + MY)) / step;
	if (row < 0)
		row = 0;
	if (row >= pane_rows(pi))
		row = pane_rows(pi) - 1;
	li = pn->top_line + row;
	if (li >= pn->lay.nlines)
		li = pn->lay.nlines - 1;
	wl = &pn->lay.lines[li];
	if (wl->flags & LINE_BLANK)
		return wl->off;
	col = (x - (x0 + MX)) / fw;
	if (col < 0)
		col = 0;
	if (col > (int)wl->len)
		col = (int)wl->len;
	if (col == (int)wl->len && col > 0)
		col--;
	return wl->off + (uint32_t)col;
}

/* ---- settings ---- */

enum {
	SWA_NONE,
	SWA_PAGE,
	SWA_SCROLL,
	SWA_START,
	SWA_LINK,
	SWA_RANDOM,
	SWA_TOC_SIDE,
	SWA_FONT,
	SWA_DARK,
	SWA_SAVE
};

static const char *sw_page_names[] = {
	"General", "Reading", "Appearance", "Session"
};
#define SW_NPAGES 4

static int sw_row_h(void)
{
	return nug_font_h(NUG_SYSTEM) + 2;
}

static void sw_record_hit(int x0, int y0, int x1, int y1, int kind, int val)
{
	if (sw_nhits >= SW_MAX_HITS)
		return;
	sw_hits[sw_nhits].x0 = x0;
	sw_hits[sw_nhits].y0 = y0;
	sw_hits[sw_nhits].x1 = x1;
	sw_hits[sw_nhits].y1 = y1;
	sw_hits[sw_nhits].kind = kind;
	sw_hits[sw_nhits].val = val;
	sw_nhits++;
}

static void sw_draw_btn(int which, int on)
{
	int x = which ? SW_OK_X : SW_CANCEL_X;
	const char *lab = which ? "OK" : "Cancel";
	int tw, y = SW_BTN_Y;

	nug_fill(swin, x - 2, y - 2, x + SW_BTN_W + 2, y + SW_BTN_H + 2, NUG_WHITE);
	nug_fill(swin, x, y, x + SW_BTN_W, y + SW_BTN_H, on ? NUG_BLACK : NUG_WHITE);
	nug_frame(swin, x, y, x + SW_BTN_W, y + SW_BTN_H);
	if (which)
		nug_frame(swin, x - 1, y - 1, x + SW_BTN_W + 1, y + SW_BTN_H + 1);
	tw = nug_text_w(NUG_SYSTEM, lab, (int)strlen(lab));
	nug_text(swin, x + (SW_BTN_W - tw) / 2, y + 3, NUG_SYSTEM,
		 on ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, lab, (int)strlen(lab));
}

static void sw_heading(int x, int y, const char *lab)
{
	nug_text(swin, x, y, NUG_SYSTEM, NUG_TEXT_BLACK, lab, (int)strlen(lab));
}

static void sw_radio_at(int x, int y, int on, const char *lab, int kind, int val)
{
	int w = nug_text_w(NUG_SYSTEM, lab, (int)strlen(lab));

	nug_frame(swin, x, y + 1, x + 12, y + 13);
	if (on)
		nug_fill(swin, x + 3, y + 4, x + 9, y + 10, NUG_BLACK);
	nug_text(swin, x + 20, y + 1, NUG_SYSTEM, NUG_TEXT_BLACK,
		 lab, (int)strlen(lab));
	sw_record_hit(x - 4, y, x + 20 + w + 4, y + sw_row_h(), kind, val);
}

static void sw_draw_sidebar(void)
{
	int i;

	for (i = 0; i < SW_NPAGES; i++) {
		const char *lab = sw_page_names[i];
		int y = SW_ITEM_Y0 + i * SW_ITEM_H;

		if (i == sw_page) {
			nug_fill(swin, 4, y, SW_SIDE_W - 4, y + SW_ITEM_H - 2,
				 NUG_BLACK);
			nug_text(swin, 12, y + 3, NUG_SYSTEM, NUG_TEXT_WHITE,
				 lab, (int)strlen(lab));
		} else {
			nug_text(swin, 12, y + 3, NUG_SYSTEM, NUG_TEXT_BLACK,
				 lab, (int)strlen(lab));
		}
		sw_record_hit(0, y, SW_SIDE_W, y + SW_ITEM_H, SWA_PAGE, i);
	}
}

static void sw_draw(void)
{
	int i, y, rh = sw_row_h(), lx = SW_CONTENT_X;
	char line[40];

	if (swin < 0)
		return;
	sw_nhits = 0;
	nug_fill(swin, 0, 0, SW_W, SW_H, NUG_WHITE);
	sw_draw_sidebar();
	nug_fill(swin, SW_SIDE_W, 0, SW_SIDE_W + 1, SW_H, NUG_BLACK);

	sw_heading(lx, 8, sw_page_names[sw_page]);
	nug_text(swin, lx + 1, 8, NUG_SYSTEM, NUG_TEXT_BLACK,
		 sw_page_names[sw_page], (int)strlen(sw_page_names[sw_page]));
	nug_fill(swin, lx, 24, SW_W - 12, 25, NUG_BLACK);

	y = 32;
	switch (sw_page) {
	case 0: /* General */
		sw_heading(lx, y, "Open to");
		y += rh;
		sw_radio_at(lx, y, sw_start_pick == START_TAB_SEARCH,
			    "Search", SWA_START, START_TAB_SEARCH);
		y += rh;
		sw_radio_at(lx, y, sw_start_pick == START_TAB_BOOKMARKS,
			    "Bookmarks", SWA_START, START_TAB_BOOKMARKS);
		y += rh + 4;
		sw_heading(lx, y, "Follow links");
		y += rh;
		sw_radio_at(lx, y, sw_link_pick == LINK_CLICK_SINGLE,
			    "Single click", SWA_LINK, LINK_CLICK_SINGLE);
		y += rh;
		sw_radio_at(lx, y, sw_link_pick == LINK_CLICK_DOUBLE,
			    "Double click", SWA_LINK, LINK_CLICK_DOUBLE);
		y += rh + 4;
		sw_heading(lx, y, "Random article");
		y += rh;
		sw_radio_at(lx, y, sw_random_pick == 0,
			    "Replace current page", SWA_RANDOM, 0);
		y += rh;
		sw_radio_at(lx, y, sw_random_pick == 1,
			    "Open in a new tab", SWA_RANDOM, 1);
		break;
	case 1: /* Reading */
		sw_heading(lx, y, "Scroll speed");
		y += rh;
		for (i = 0; i < 4; i++) {
			int v = sw_scroll_opts[i];

			line[0] = '\0';
			if (v >= 10) {
				line[0] = (char)('0' + v / 10);
				line[1] = (char)('0' + v % 10);
				line[2] = '\0';
			} else {
				line[0] = (char)('0' + v);
				line[1] = '\0';
			}
			scat(line, " lines");
			sw_radio_at(lx, y, sw_scroll_pick == v, line,
				    SWA_SCROLL, i);
			y += rh;
		}
		y += 4;
		sw_heading(lx, y, "TOC sidebar");
		y += rh;
		sw_radio_at(lx, y, sw_toc_side_pick == TOC_SIDE_LEFT,
			    "Left", SWA_TOC_SIDE, TOC_SIDE_LEFT);
		y += rh;
		sw_radio_at(lx, y, sw_toc_side_pick == TOC_SIDE_RIGHT,
			    "Right", SWA_TOC_SIDE, TOC_SIDE_RIGHT);
		break;
	case 2: /* Appearance */
		sw_heading(lx, y, "Font");
		y += rh;
		for (i = 0; i < 4; i++) {
			sw_radio_at(lx, y, sw_font_pick == i, fonts[i].label,
				    SWA_FONT, i);
			y += rh;
		}
		y += 4;
		sw_heading(lx, y, "Theme");
		y += rh;
		sw_radio_at(lx, y, sw_dark_pick == 0, "Light",
			    SWA_DARK, 0);
		y += rh;
		sw_radio_at(lx, y, sw_dark_pick == 1, "Dark",
			    SWA_DARK, 1);
		break;
	case 3: /* Session */
		sw_heading(lx, y, "Tabs on quit");
		y += rh;
		sw_radio_at(lx, y, sw_save_pick == 1, "Save tabs on quit",
			    SWA_SAVE, 1);
		y += rh;
		sw_radio_at(lx, y, sw_save_pick == 0, "Don't save tabs",
			    SWA_SAVE, 0);
		break;
	}

	sw_draw_btn(0, sw_held == 0);
	sw_draw_btn(1, sw_held == 1);
	nug_show();
}

static void settings_close(void)
{
	if (swin >= 0)
		nug_close(swin);
	swin = -1;
	sw_held = -1;
}

static void settings_open(void)
{
	if (swin >= 0)
		return;
	sw_scroll_pick = prefs.scroll_lines;
	if (sw_scroll_pick != 6 && sw_scroll_pick != 8 &&
	    sw_scroll_pick != 10 && sw_scroll_pick != 12)
		sw_scroll_pick = SCROLL_LINES_DEF;
	sw_start_pick = prefs.start_tab;
	sw_link_pick = prefs.link_click;
	sw_random_pick = prefs.random_new_tab ? 1 : 0;
	sw_font_pick = prefs.font;
	sw_dark_pick = prefs.dark_mode;
	sw_save_pick = prefs.save_tabs ? 1 : 0;
	sw_toc_side_pick = prefs.toc_side;
	sw_page = 0;
	sw_held = -1;
	swin = nug_window(SW_W, SW_H, NUG_REDRAWS, "NugWiki Settings");
	if (swin < 0) {
		set_status("Too many windows");
		draw_article();
		return;
	}
	sw_draw();
}

static void settings_apply(void)
{
	int font_changed = (prefs.font != sw_font_pick);
	int side_changed = (prefs.toc_side != sw_toc_side_pick);
	(void)scroll_flush_pending();
	prefs.scroll_lines = sw_scroll_pick;
	prefs.start_tab = sw_start_pick;
	prefs.link_click = sw_link_pick;
	prefs.random_new_tab = sw_random_pick ? 1 : 0;
	prefs.font = sw_font_pick;
	prefs.dark_mode = sw_dark_pick;
	prefs.save_tabs = sw_save_pick ? 1 : 0;
	prefs.toc_side = sw_toc_side_pick;
	if (prefs_save(&prefs) < 0) {
		set_status("Couldn't save settings");
	} else if (!prefs.save_tabs) {
		session_remove();
		set_status("Settings saved");
	} else {
		maybe_save_session();
		set_status("Settings saved");
	}
	settings_close();
	if (font_changed || side_changed)
		rewrap_all();
	draw_article();
}

static void sw_apply_hit(int kind, int val)
{
	switch (kind) {
	case SWA_PAGE:
		if (val >= 0 && val < SW_NPAGES)
			sw_page = val;
		break;
	case SWA_SCROLL:
		if (val >= 0 && val < 4)
			sw_scroll_pick = sw_scroll_opts[val];
		break;
	case SWA_START:
		sw_start_pick = val;
		break;
	case SWA_LINK:
		sw_link_pick = val;
		break;
	case SWA_RANDOM:
		sw_random_pick = val;
		break;
	case SWA_TOC_SIDE:
		sw_toc_side_pick = val;
		break;
	case SWA_FONT:
		if (val >= 0 && val < 4)
			sw_font_pick = val;
		break;
	case SWA_DARK:
		sw_dark_pick = val;
		break;
	case SWA_SAVE:
		sw_save_pick = val;
		break;
	}
	sw_draw();
}

static int settings_event(struct nug_event *e)
{
	int i;

	if (swin < 0 || e->win != swin)
		return 0;
	switch (e->type) {
	case NUG_CLOSED:
		settings_close();
		return 1;
	case NUG_EXPOSE:
		sw_draw();
		return 1;
	case NUG_DOWN:
		sw_held = -1;
		if (e->y >= SW_BTN_Y && e->y < SW_BTN_Y + SW_BTN_H) {
			if (e->x >= SW_CANCEL_X && e->x < SW_CANCEL_X + SW_BTN_W)
				sw_held = 0;
			else if (e->x >= SW_OK_X && e->x < SW_OK_X + SW_BTN_W)
				sw_held = 1;
			sw_draw();
			return 1;
		}
		for (i = 0; i < sw_nhits; i++) {
			struct sw_hit *h = &sw_hits[i];
			if (e->x >= h->x0 && e->x < h->x1 &&
			    e->y >= h->y0 && e->y < h->y1) {
				sw_apply_hit(h->kind, h->val);
				return 1;
			}
		}
		return 1;
	case NUG_UP:
		if (sw_held == 0) {
			settings_close();
			return 1;
		}
		if (sw_held == 1) {
			settings_apply();
			return 1;
		}
		return 1;
	default:
		return 1;
	}
}

/* ---- input handlers ---- */

/* from_home: open into the focused home tab (replace Search with article).
 * otherwise open a brand-new article tab (main window / + flow). */
static void main_open_selected(int from_home)
{
	int as_new = from_home ? 0 : 1;

	if (main_tab == TAB_SEARCH) {
		if (searched && nmatch > 0 && sel_match < nmatch) {
			home_scroll_pending = 0;
			busy_show("Loading article: ", match_title[sel_match]);
			open_entry(match_idx[sel_match], 0, as_new);
		}
	} else {
		if (bms.n > 0 && sel_match < bms.n) {
			home_scroll_pending = 0;
			open_title(bms.item[sel_match].title, 0, as_new);
		}
	}
}

static void handle_key_art(const char *k, int n)
{
	if (n <= 0)
		return;
	if (is_home_tab(fpane()->tab)) {
		handle_key_home(k, n);
		return;
	}
	if (k[0] == 27 && n >= 3 && k[1] == '[') {
		if (k[2] == 'A') {
			art_scroll_by(-prefs.scroll_lines);
			return;
		}
		if (k[2] == 'B') {
			art_scroll_by(prefs.scroll_lines);
			return;
		}
		if (k[2] == 'C') {
			art_scroll_page(1);
			return;
		}
		if (k[2] == 'D') {
			art_scroll_page(-1);
			return;
		}
	}
	if (k[0] == ' ' || k[0] == 'j') {
		art_scroll_page(1);
		return;
	}
	if (k[0] == 'k' || k[0] == 8) {
		art_scroll_page(-1);
		return;
	}
	if (scroll_any_pending())
		scroll_commit_now();
	switch (k[0]) {
	case 'b':
	case 'B':
		go_back();
		break;
	case 'd':
	case 'D':
		prefs.dark_mode = !prefs.dark_mode;
		prefs_save(&prefs);
		draw_article();
		break;
	case 'w':
	case 'W':
		if (fpane()->tab >= 0)
			close_tab_at(fpane()->tab);
		break;
	case '1':
	case '2':
	case '3':
	case '4':
		prefs.font = k[0] - '1';
		prefs_save(&prefs);
		rewrap_all();
		draw_article();
		break;
	default:
		break;
	}
}

static void home_list_scroll(int pi, int delta)
{
	home_scroll_to(pi, home_disp_top() + delta);
}

static void on_click_home(int pi, int x, int y, int clicks)
{
	int x0, y0, x1, y1, tw1, tw2, rows, vis, nitems, had_pending;

	pane_rect(pi, &x0, &y0, &x1, &y1);
	tw1 = nug_text_w(NUG_SYSTEM, "Search", 6) + 24;
	tw2 = nug_text_w(NUG_SYSTEM, "Bookmarks", 9) + 24;
	if (y >= y0 && y < y0 + TAB_H) {
		had_pending = home_scroll_pending;
		home_scroll_pending = 0;
		if (x >= x0 + 4 && x < x0 + 4 + tw1) {
			main_tab = TAB_SEARCH;
			sel_match = 0;
			list_top = 0;
			draw_article();
		} else if (x >= x0 + 4 + tw1 + 2 && x < x0 + 4 + tw1 + 2 + tw2) {
			main_tab = TAB_BOOKMARKS;
			sel_match = 0;
			list_top = 0;
			draw_article();
		} else if (had_pending) {
			draw_article();
		}
		return;
	}
	rows = home_list_rows(pi);
	vis = (main_tab == TAB_SEARCH) ? rows - 1 : rows;
	if (vis < 1)
		vis = 1;
	nitems = (main_tab == TAB_SEARCH) ? (searched ? nmatch : 0) : bms.n;
	if (x >= x1 - SBW && x < x1) {
		int top = home_disp_top();
		int bar_y0 = y0 + TAB_H;
		int hit = bar_hit(y, art_wh, bar_y0, nitems > 0 ? nitems : 1, vis, top);
		if (hit == H_UP)
			home_list_scroll(pi, -prefs.scroll_lines);
		else if (hit == H_DN)
			home_list_scroll(pi, prefs.scroll_lines);
		else if (hit == H_PUP)
			home_list_scroll(pi, -(vis > 1 ? vis - 1 : 1));
		else if (hit == H_PDN)
			home_list_scroll(pi, vis > 1 ? vis - 1 : 1);
		else if (hit == H_THUMB) {
			int ty = bar_thumb_y(art_wh, bar_y0,
					     nitems > 0 ? nitems : 1, vis, top);
			if (ty >= 0) {
				sb_drag_pane = pi;
				sb_drag_grab = y - ty;
				tab_drag = -1;
				div_drag = 0;
			}
		}
		return;
	}
	had_pending = home_scroll_pending;
	home_scroll_pending = 0;
	{
		int row;
		if (main_tab == TAB_SEARCH)
			row = (y - (y0 + TAB_H + ROW_H + 8)) / ROW_H + list_top;
		else
			row = (y - (y0 + TAB_H + 6)) / ROW_H + list_top;
		if (row >= 0 && row < nitems) {
			sel_match = row;
			if (clicks >= 2)
				main_open_selected(1);
			else
				draw_article();
		} else if (had_pending) {
			draw_article();
		}
	}
}

static void delete_selected_bookmark(void)
{
	struct art_pane *pn = fpane();
	char msg[192];
	int i, n;

	if (!is_home_tab(pn->tab) || main_tab != TAB_BOOKMARKS) {
		set_status("Not in bookmarks");
		draw_article();
		return;
	}
	if (bms.n <= 0 || sel_match < 0 || sel_match >= bms.n) {
		set_status("No bookmark selected");
		draw_article();
		return;
	}
	msg[0] = '\0';
	scat(msg, "Delete this bookmark?\n\n");
	n = (int)strlen(bms.item[sel_match].title);
	if (n > 60)
		n = 60;
	for (i = 0; i < n; i++)
		msg[strlen(msg)] = bms.item[sel_match].title[i];
	scat(msg, "\n\nThis cannot be undone.");
	if (!confirm_modal("Delete Bookmark", msg)) {
		draw_article();
		return;
	}
	bm_del(&bms, sel_match);
	if (sel_match >= bms.n && sel_match > 0)
		sel_match--;
	if (sel_match < list_top)
		list_top = sel_match;
	if (bms.n == 0)
		list_top = 0;
	set_status("Bookmark removed");
	draw_article();
}

static void handle_key_home(const char *k, int n)
{
	int i, nitems, vis, rows;

	if (n <= 0)
		return;
	if (scroll_any_pending())
		scroll_commit_now();
	rows = home_list_rows(focus_pane);
	vis = (main_tab == TAB_SEARCH) ? rows - 1 : rows;
	nitems = (main_tab == TAB_SEARCH) ? (searched ? nmatch : 0) : bms.n;

	if (k[0] == 27 && n >= 3 && k[1] == '[') {
		if (k[2] == 'A') {
			if (sel_match > 0)
				sel_match--;
			if (sel_match < list_top)
				list_top = sel_match;
			draw_article();
			return;
		}
		if (k[2] == 'B') {
			if (sel_match + 1 < nitems)
				sel_match++;
			if (sel_match >= list_top + vis)
				list_top = sel_match - vis + 1;
			draw_article();
			return;
		}
	}
	if (k[0] == '\r' || k[0] == '\n') {
		if (main_tab == TAB_SEARCH) {
			if (!searched || strcmp(last_search_q, query) != 0) {
				run_search();
				memcpy(last_search_q, query, sizeof(last_search_q));
				draw_article();
			} else if (nmatch > 0) {
				main_open_selected(1);
			}
			return;
		}
		main_open_selected(1);
		return;
	}
	if (main_tab == TAB_BOOKMARKS && (k[0] == 8 || k[0] == 127)) {
		delete_selected_bookmark();
		return;
	}
	if (main_tab != TAB_SEARCH)
		return;
	if (k[0] == 8 || k[0] == 127) {
		int was_searched = searched;

		if (query_len > 0) {
			query_len--;
			query[query_len] = '\0';
			searched = 0;
			nmatch = 0;
			last_search_q[0] = '\0';
			redraw_home_query(focus_pane, was_searched);
		}
		return;
	}
	{
		int was_searched = searched;
		int changed = 0;

		for (i = 0; i < n; i++) {
			char c = k[i];
			if (c >= 32 && c < 127 &&
			    query_len < (int)sizeof(query) - 1) {
				query[query_len++] = c;
				query[query_len] = '\0';
				searched = 0;
				nmatch = 0;
				last_search_q[0] = '\0';
				changed = 1;
			}
		}
		if (changed)
			redraw_home_query(focus_pane, was_searched);
	}
}

static void on_click_art(int x, int y, int clicks)
{
	int pi, x0, y0, x1, y1;
	struct art_pane *pn;

	if (y >= art_wh - chrome_bot) {
		if (toc_open) {
			int sb0, sb1, bar0, bar1, ax0, ax1;
			toc_layout_rects(&sb0, &sb1, &bar0, &bar1, &ax0, &ax1);
			if (x >= bar0 && x < bar1) {
				if (scroll_any_pending())
					scroll_commit_now();
				toc_resize_drag = 1;
				toc_resize_w = toc_sidebar_w();
				toc_resize_grab = x - (prefs.toc_side == TOC_SIDE_RIGHT ? sb0 : sb1);
				toc_resize_line_x = (prefs.toc_side == TOC_SIDE_RIGHT) ?
					(art_ww - toc_resize_w) : toc_resize_w;
				draw_toc_resize_line(toc_resize_line_x);
				nug_show();
			}
		}
		return;
	}

	if (y < content_top() && ntabs > 0) {
		int hit;
		if (scroll_any_pending())
			scroll_commit_now();
		hit = tab_hit_test(x, y);
		if (hit == TAB_HIT_TOC) {
			toc_set_open(!toc_open);
			return;
		}
		if (hit == TAB_HIT_PLUS) {
			open_home_tab();
			return;
		}
		if (hit == TAB_HIT_CLOSE && tab_hit_ti >= 0) {
			close_tab_at(tab_hit_ti);
			return;
		}
		if (hit >= 0) {
			if (game.active)
				return;
			tab_drag = hit;
			focus_pane = 0;
			if (split_on && panes[1].tab == hit)
				focus_pane = 1;
			switch_tab(hit);
		}
		return;
	}

	if (toc_open) {
		int sb0, sb1, bar0, bar1, ax0, ax1;
		int top = content_top();
		toc_layout_rects(&sb0, &sb1, &bar0, &bar1, &ax0, &ax1);
		if (x >= sb0 && x < sb1) {
			int rows = toc_rows();
			int max_top = toc_n > rows ? toc_n - rows : 0;
			if (x >= bar0 && x < bar1) {
				int hit = bar_hit(y, art_wh, top,
						  toc_n > 0 ? toc_n : 1,
						  rows, toc_top);
				if (hit == H_UP && toc_top > 0) {
					toc_top--;
					draw_toc();
				} else if (hit == H_DN && toc_top < max_top) {
					toc_top++;
					draw_toc();
				} else if (hit == H_PUP) {
					toc_top -= rows > 1 ? rows - 1 : 1;
					toc_clamp_top();
					draw_toc();
				} else if (hit == H_PDN) {
					toc_top += rows > 1 ? rows - 1 : 1;
					toc_clamp_top();
					draw_toc();
				} else if (hit == H_THUMB) {
					int ty = bar_thumb_y(art_wh, top,
							     toc_n > 0 ? toc_n : 1,
							     rows, toc_top);
					toc_sb_drag = 1;
					toc_sb_grab = (ty >= 0) ? (y - ty) : (SBW / 2);
				}
				return;
			}
			if (toc_n > 0 && y >= top + MY) {
				int idx = toc_top + (y - top - MY) / TOC_ROW_H;
				if (idx >= 0 && idx < toc_n)
					toc_jump(idx);
			}
			return;
		}
	}

	if (split_on) {
		int mid = split_x();
		if (x >= mid && x < mid + DIV_W) {
			if (scroll_any_pending())
				scroll_commit_now();
			div_drag = 1;
			return;
		}
	}

	pi = pane_at_xy(x, y);
	focus_pane = pi;
	pn = &panes[pi];
	pane_rect(pi, &x0, &y0, &x1, &y1);

	if (is_home_tab(pn->tab)) {
		on_click_home(pi, x, y, clicks);
		return;
	}

	if (x >= x1 - SBW && x < x1) {
		int rows = pane_rows(pi);
		int top = pn->loaded ? pane_disp_top(pn) : 0;
		int hit = bar_hit(y, art_wh, y0,
				  pn->loaded ? pn->lay.nlines : 1, rows, top);
		if (hit == H_UP)
			art_scroll_by(-prefs.scroll_lines);
		else if (hit == H_DN)
			art_scroll_by(prefs.scroll_lines);
		else if (hit == H_PUP)
			art_scroll_page(-1);
		else if (hit == H_PDN)
			art_scroll_page(1);
		else if (hit == H_THUMB && pn->loaded) {
			int ty = bar_thumb_y(art_wh, y0, pn->lay.nlines, rows, top);
			if (ty >= 0) {
				sb_drag_pane = pi;
				sb_drag_grab = y - ty;
				tab_drag = -1;
				div_drag = 0;
			}
		}
		return;
	}

	if (!pn->loaded)
		return;
	{
		uint32_t off = xy_to_offset(pi, x, y);
		int li = link_at_offset(pn, off);
		char tbuf[WIKI_TITLE_MAX];

		if (li < 0)
			return;
		if (prefs.link_click == LINK_CLICK_DOUBLE && clicks < 2)
			return;
		if (wiki_link_title(&pn->art, li, tbuf, sizeof(tbuf)) < 0)
			return;
		if (game.active)
			game_timer_pause();
		busy_show("Loading article: ", tbuf);
		if (game.active) {
			game.pending_click = 1;
			open_title(tbuf, 0, 0);
			game.pending_click = 0;
			if (game.active && !game.finished)
				game_timer_start();
		} else if (nug_mods() &
			   (NUG_MOD_CMD | NUG_MOD_LOPTION | NUG_MOD_ROPTION)) {
			open_title(tbuf, 0, 1);
		} else {
			open_title(tbuf, 1, 0);
		}
	}
}

static void on_drag_art(int x, int y)
{
	if (toc_resize_drag && toc_open) {
		int nw, max_w, nx;
		if (prefs.toc_side == TOC_SIDE_RIGHT)
			nw = art_ww - (x - toc_resize_grab);
		else
			nw = x - toc_resize_grab;
		max_w = art_ww - 120;
		if (max_w > TOC_W_MAX)
			max_w = TOC_W_MAX;
		if (max_w < TOC_W_MIN)
			max_w = TOC_W_MIN;
		if (nw < TOC_W_MIN)
			nw = TOC_W_MIN;
		if (nw > max_w)
			nw = max_w;
		nx = (prefs.toc_side == TOC_SIDE_RIGHT) ? (art_ww - nw) : nw;
		if (nx != toc_resize_line_x) {
			draw_toc_resize_line(toc_resize_line_x);
			toc_resize_line_x = nx;
			toc_resize_w = nw;
			draw_toc_resize_line(toc_resize_line_x);
			nug_show();
		}
		return;
	}
	if (toc_sb_drag) {
		int rows = toc_rows();
		int max_top = toc_n > rows ? toc_n - rows : 0;
		int top = content_top();
		int track = (art_wh - chrome_bot) - top - 3 * SBW;
		if (max_top > 0 && track > 0) {
			long num = (long)(y - toc_sb_grab - (top + SBW)) * max_top;
			int pos = (int)((num + track / 2) / track);
			if (pos < 0)
				pos = 0;
			if (pos > max_top)
				pos = max_top;
			if (pos != toc_top) {
				toc_top = pos;
				draw_toc();
			}
		}
		return;
	}
	if (sb_drag_pane >= 0) {
		int pi = sb_drag_pane;
		struct art_pane *pn = &panes[pi];
		int x0, y0, x1, y1, bar_y0, y1bar, track, max_top, pos;
		long num;

		pane_rect(pi, &x0, &y0, &x1, &y1);
		y1bar = art_wh - chrome_bot;
		if (is_home_tab(pn->tab)) {
			int rows = home_list_rows(pi);
			int nitems = (main_tab == TAB_SEARCH) ?
				(searched ? nmatch : 0) : bms.n;
			int vis = (main_tab == TAB_SEARCH) ? rows - 1 : rows;

			if (vis < 1)
				vis = 1;
			bar_y0 = y0 + TAB_H;
			max_top = nitems > vis ? nitems - vis : 0;
			track = y1bar - bar_y0 - 3 * SBW;
			if (max_top > 0 && track > 0) {
				num = (long)(y - sb_drag_grab - (bar_y0 + SBW)) *
				      max_top;
				pos = (int)((num + track / 2) / track);
				if (pos < 0)
					pos = 0;
				if (pos > max_top)
					pos = max_top;
				home_scroll_to(pi, pos);
			}
		} else if (pn->loaded) {
			int rows = pane_rows(pi);

			bar_y0 = y0;
			max_top = pn->lay.nlines > rows ?
				pn->lay.nlines - rows : 0;
			track = y1bar - bar_y0 - 3 * SBW;
			if (max_top > 0 && track > 0) {
				num = (long)(y - sb_drag_grab - (bar_y0 + SBW)) *
				      max_top;
				pos = (int)((num + track / 2) / track);
				if (pos < 0)
					pos = 0;
				if (pos > max_top)
					pos = max_top;
				pane_scroll_to(pi, pos);
			}
		}
		return;
	}
	if (tab_drag >= 0 && ntabs > 1) {
		int hit = tab_hit_test(x, y);
		int to = (hit >= 0) ? hit : TAB_HIT_NONE;
		if (to >= 0 && to != tab_drag) {
			reorder_tab(tab_drag, to);
			tab_drag = to;
			draw_article();
		}
		return;
	}
	if (div_drag && split_on) {
		int pct = (x * 100) / (art_ww > 0 ? art_ww : 1);
		if (pct < 20)
			pct = 20;
		if (pct > 80)
			pct = 80;
		if (pct != div_pct) {
			div_pct = pct;
			rewrap_all();
			draw_article();
		}
	}
}

static void on_up_art(void)
{
	if (toc_resize_drag) {
		if (toc_resize_line_x >= 0)
			draw_toc_resize_line(toc_resize_line_x);
		toc_resize_drag = 0;
		toc_resize_line_x = -1;
		if (toc_resize_w != toc_w) {
			toc_w = prefs.toc_w = toc_resize_w;
			geom_dirty = 1;
			rewrap_all();
			draw_article();
		} else {
			nug_show();
		}
	}
	toc_sb_drag = 0;
	sb_drag_pane = -1;
	tab_drag = -1;
	div_drag = 0;
	if (scroll_any_pending())
		scroll_arm_timer();
}

/* ---- menus ---- */

static void menu_open_corpus(void)
{
	static const char *paths[] = {
		"/root/nugwiki", "/tmp/nugwiki", "/tmp/nugwiki_fixture", NULL
	};
	static int which;
	const char *p;
	(void)scroll_flush_pending();
	p = paths[which];
	which++;
	if (!paths[which])
		which = 0;
	if (try_open_pack(p) == 0) {
		query_len = 0;
		query[0] = '\0';
		searched = 0;
		nmatch = 0;
		set_status(p);
	} else {
		char msg[80];
		msg[0] = '\0';
		scat(msg, "Fail: ");
		scat(msg, p);
		set_status(msg);
	}
	draw_article();
}

static void bookmark_here(void)
{
	int r;
	struct art_pane *pn = fpane();
	if (!pn->loaded || pn->tab < 0 || is_home_tab(pn->tab)) {
		set_status("Open an article first");
		draw_article();
		return;
	}
	r = bm_add(&bms, tabs[pn->tab].title);
	if (r == 0)
		set_status("Bookmarked");
	else if (r == -4)
		set_status("Already bookmarked");
	else if (r == -1)
		set_status("Bookmarks full");
	else
		set_status("Couldn't save bookmark");
	draw_article();
}

/* ---- Table of Contents sidebar ---- */

static int toc_rows(void)
{
	int h = (art_wh - chrome_bot) - content_top() - MY * 2;
	int r = h / TOC_ROW_H;
	return r > 1 ? r : 1;
}

static void toc_clamp_top(void)
{
	int rows = toc_rows();
	int max_top = toc_n > rows ? toc_n - rows : 0;
	if (toc_top > max_top)
		toc_top = max_top;
	if (toc_top < 0)
		toc_top = 0;
}

static int toc_active_index(void)
{
	struct art_pane *pn = fpane();
	uint32_t cur_off;
	int i, active = 0;

	if (!pn->loaded || toc_n <= 0)
		return -1;
	if (toc_pin >= 0 && toc_pin < toc_n && pane_disp_top(pn) == toc_pin_line)
		return toc_pin;
	toc_pin = -1;
	cur_off = layout_offset_for_line(&pn->lay, pane_disp_top(pn));
	for (i = 0; i < toc_n; i++) {
		if (toc_items[i].off <= cur_off)
			active = i;
		else
			break;
	}
	return active;
}

static int toc_looks_like_heading(const char *t, const unsigned char *sty,
				  uint32_t start, uint32_t end)
{
	uint32_t k, len;
	int words = 1, has_alpha = 0;
	unsigned char first, last;

	while (start < end && t[start] == ' ')
		start++;
	while (end > start && t[end - 1] == ' ')
		end--;
	len = end - start;
	if (len < 2 || len > 50)
		return 0;
	first = (unsigned char)t[start];
	last = (unsigned char)t[end - 1];
	if (!((first >= 'A' && first <= 'Z') || (first >= '0' && first <= '9')))
		return 0;
	if (last == '.' || last == ',' || last == ';' || last == ':' ||
	    last == '!' || last == '?' || last == ']' || last == '"' ||
	    last == ')' || last == '\'')
		return 0;
	for (k = start; k < end; k++) {
		unsigned char c = (unsigned char)t[k];
		if (sty[k] & STY_LINK)
			return 0;
		if (c == '[' || c == ']' || c == '(' || c == ')' || c == '|')
			return 0;
		if ((c == '.' || c == ',') && k + 1 < end && t[k + 1] == ' ')
			return 0;
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))
			has_alpha = 1;
		if (c == ' ' && k > start && t[k - 1] != ' ')
			words++;
	}
	if (!has_alpha || words > 6)
		return 0;
	return 1;
}

static void toc_rebuild(void)
{
	struct art_pane *pn = fpane();
	uint32_t i, len;

	toc_n = 0;
	toc_top = 0;
	toc_pin = -1;
	toc_pin_line = -1;
	toc_sb_drag = 0;
	if (!pn->loaded || !pn->art.text || !pn->art.style || pn->art.len == 0) {
		if (toc_open && art_drawn)
			draw_toc();
		return;
	}

	/* First entry jumps to the top (lead section) of the article. */
	toc_items[0].off = 0;
	toc_items[0].label[0] = '(';
	toc_items[0].label[1] = 'T';
	toc_items[0].label[2] = 'o';
	toc_items[0].label[3] = 'p';
	toc_items[0].label[4] = ')';
	toc_items[0].label[5] = '\0';
	toc_n = 1;

	len = pn->art.len;
	i = 0;
	while (i < len && toc_n < TOC_MAX_ITEMS) {
		if (pn->art.style[i] & STY_HEADING) {
			uint32_t start = i;
			int n = 0;
			while (i < len && (pn->art.style[i] & STY_HEADING) &&
			       pn->art.text[i] != CH_PARA) {
				if (n < TOC_LABEL_MAX - 1)
					toc_items[toc_n].label[n++] = pn->art.text[i];
				i++;
			}
			while (n > 0 && toc_items[toc_n].label[n - 1] == ' ')
				n--;
			if (n > 0) {
				toc_items[toc_n].label[n] = '\0';
				toc_items[toc_n].off = start;
				toc_n++;
			}
		} else {
			i++;
		}
	}

	/* Fallback for corpora packed before pack.py preserved '\x01' SOH markers:
	 * detect standalone short heading paragraphs without links or punctuation. */
	if (toc_n == 1) {
		i = 0;
		while (i < len && toc_n < TOC_MAX_ITEMS) {
			uint32_t start = i;
			while (i < len && pn->art.text[i] != CH_PARA)
				i++;
			if (start > 0 &&
			    toc_looks_like_heading(pn->art.text, pn->art.style, start, i)) {
				uint32_t s = start, e = i;
				int n = 0;
				while (s < e && pn->art.text[s] == ' ')
					s++;
				while (e > s && pn->art.text[e - 1] == ' ')
					e--;
				while (s < e && n < TOC_LABEL_MAX - 1)
					toc_items[toc_n].label[n++] = pn->art.text[s++];
				toc_items[toc_n].label[n] = '\0';
				toc_items[toc_n].off = start;
				toc_n++;
			}
			if (i < len && pn->art.text[i] == CH_PARA)
				i++;
		}
	}

	if (toc_open && art_drawn)
		draw_toc();
}

static void draw_toc_resize_line(int x)
{
	static const unsigned short dither[16] = {
		0x8000, 0x4000, 0x8000, 0x4000,
		0x8000, 0x4000, 0x8000, 0x4000,
		0x8000, 0x4000, 0x8000, 0x4000,
		0x8000, 0x4000, 0x8000, 0x4000,
	};
	int y, y1;

	if (art_win < 0 || x < 0 || x >= art_ww - 1)
		return;
	y = content_top();
	y1 = art_wh;
	while (y < y1) {
		int h = y1 - y;
		if (h > 16)
			h = 16;
		nug_bits(art_win, x, y, 2, h, dither, NUG_XOR);
		y += h;
	}
}

static void draw_toc_resize_box(void)
{
	int sb0, sb1, bar0, bar1, ax0, ax1;
	int y0, my, i;

	if (art_win < 0 || !toc_open)
		return;
	toc_layout_rects(&sb0, &sb1, &bar0, &bar1, &ax0, &ax1);
	if (bar1 <= bar0)
		return;
	y0 = art_wh - chrome_bot;
	my = y0 + chrome_bot / 2;

	nug_fill(art_win, bar0, y0, bar1, art_wh, NUG_WHITE);
	nug_fill(art_win, bar0, y0, bar0 + 1, art_wh, NUG_BLACK);
	nug_fill(art_win, bar1 - 1, y0, bar1, art_wh, NUG_BLACK);

	/* Horizontal-only resize icon: <-> */
	nug_fill(art_win, bar0 + 4, my, bar1 - 4, my + 1, NUG_BLACK);
	for (i = 0; i < 3; i++) {
		/* Left arrowhead */
		nug_fill(art_win, bar0 + 3 + i, my - i,
			 bar0 + 4 + i, my + i + 1, NUG_BLACK);
		/* Right arrowhead */
		nug_fill(art_win, bar1 - 4 - i, my - i,
			 bar1 - 3 - i, my + i + 1, NUG_BLACK);
	}
}

static void draw_toc_sidebar(void)
{
	int sb0, sb1, bar0, bar1, ax0, ax1;
	int lx0, lx1, y0, y1, bg, tc, tc_inv, rows, r, y, max_w, active;

	if (art_win < 0 || !toc_open)
		return;
	toc_layout_rects(&sb0, &sb1, &bar0, &bar1, &ax0, &ax1);
	if (sb1 <= sb0 + SBW)
		return;
	if (prefs.toc_side == TOC_SIDE_RIGHT) {
		lx0 = bar1;
		lx1 = sb1;
	} else {
		lx0 = sb0;
		lx1 = bar0;
	}
	y0 = content_top();
	y1 = art_wh - chrome_bot;
	bg = dark_mode() ? NUG_BLACK : NUG_WHITE;
	tc = dark_mode() ? NUG_TEXT_WHITE : NUG_TEXT_BLACK;
	tc_inv = dark_mode() ? NUG_TEXT_BLACK : NUG_TEXT_WHITE;

	toc_clamp_top();
	rows = toc_rows();
	max_w = (lx1 - lx0) - 8;
	if (max_w < 12)
		max_w = 12;

	nug_fill(art_win, lx0, y0, lx1, y1, bg);
	if (toc_n == 0) {
		const char *msg = "No article";
		int mn = (int)strlen(msg);
		while (mn > 1 && nug_text_w(NUG_SYSTEM, msg, mn) > max_w)
			mn--;
		nug_text(art_win, lx0 + 4, y0 + MY + 2, NUG_SYSTEM, tc, msg, mn);
	} else {
		active = toc_active_index();
		for (r = 0; r < rows && toc_top + r < toc_n; r++) {
			int idx = toc_top + r;
			const char *s = toc_items[idx].label;
			int n = (int)strlen(s);
			y = y0 + MY + r * TOC_ROW_H;
			while (n > 1 && nug_text_w(NUG_SYSTEM, s, n) > max_w)
				n--;
			if (idx == active) {
				nug_fill(art_win, lx0 + 2, y,
					 lx1 - 2, y + TOC_ROW_H - 1,
					 dark_mode() ? NUG_WHITE : NUG_BLACK);
				nug_text(art_win, lx0 + 4, y + 1,
					 NUG_SYSTEM, tc_inv, s, n);
			} else {
				nug_text(art_win, lx0 + 4, y + 1,
					 NUG_SYSTEM, tc, s, n);
			}
		}
	}
	draw_scrollbar(art_win, bar1, art_wh, y0,
		       toc_n > 0 ? toc_n : 1, rows, toc_top);
}

static void draw_toc(void)
{
	if (art_win < 0)
		return;
	draw_toc_sidebar();
	nug_show();
}

static void toc_jump(int idx)
{
	struct art_pane *pn = fpane();
	int line, was_top, was_active;

	if (!pn->loaded || idx < 0 || idx >= toc_n)
		return;
	(void)scroll_flush_pending();
	was_top = pn->top_line;
	was_active = toc_active_index();
	line = layout_line_for_offset(&pn->lay, toc_items[idx].off);
	pane_scroll_to(focus_pane, line);
	toc_pin = idx;
	toc_pin_line = pane_disp_top(pn);
	if (pn->scroll_pending)
		scroll_commit_now();
	else if (was_top != pn->top_line || was_active != idx)
		draw_toc();
}

static void toc_set_open(int open)
{
	open = open ? 1 : 0;
	if (toc_open == open)
		return;
	toc_open = open;
	toc_sb_drag = 0;
	prefs.toc_open = toc_open;
	geom_dirty = 1;
	nug_item_check(M_TOC, toc_open);
	rewrap_all();
	draw_article();
}

static void setup_menus(void)
{
	int m_go, m_view;

	nug_item(NUG_FILE, "Open Corpus...", M_OPEN, 'O');
	nug_item(NUG_FILE, "-", 0, 0);
	nug_item(NUG_EDIT, "Delete Bookmark", M_BM_DELETE, 0);

	m_go = nug_menu("Go");
	nug_item(m_go, "New Tab", M_NEW_TAB, 'T');
	nug_item(m_go, "Random Article", M_RANDOM, 'R');
	nug_item(m_go, "Back", M_BACK, 'B');
	nug_item(m_go, "Close Tab", M_CLOSE_TAB, 'W');
	nug_item(m_go, "Bookmark This Article", M_BOOKMARK, 'D');
	nug_item(m_go, "-", 0, 0);
	nug_item(m_go, "Wiki Game...", M_GAME, 'G');
	nug_item(m_go, "End Wiki Game", M_GAME_END, 0);

	m_view = nug_menu("View");
	nug_item(m_view, fonts[0].label, M_FONT0, 0);
	nug_item(m_view, fonts[1].label, M_FONT1, 0);
	nug_item(m_view, fonts[2].label, M_FONT2, 0);
	nug_item(m_view, fonts[3].label, M_FONT3, 0);
	nug_item(m_view, "-", 0, 0);
	/* Split View works but is impractical on small screens; keep code, hide UI.
	 * nug_item(m_view, "Split View", M_SPLIT, 0);
	 */
	nug_item(m_view, "Dark Mode", M_DARK, 0);
	nug_item(m_view, "-", 0, 0);
	nug_item(m_view, "Table of Contents", M_TOC, 'I');

	nug_about(
		"NugWiki\n"
		"\n"
		"Offline Wikipedia for Nugget Linux.\n"
		"Search titles, bookmarks, follow links."
	);
	nug_item(NUG_APP, "Settings...", M_SETTINGS, 0);
	nug_help("NugWiki",
		"NugWiki Help\n"
		"\n"
		"One window, tabs along the top (max 8).\n"
		"A tab is Search/Bookmarks, or an article.\n"
		"Type a title, Return to search, Return or\n"
		"double-click to open (that tab becomes the\n"
		"article).\n"
		"\n"
		"+ / Cmd-T: new Search tab.\n"
		"Cmd or Option+click a link: new tab.\n"
		"Plain link click replaces the current tab.\n"
		"Delete/Backspace in Bookmarks removes one.\n"
		"Wiki Game (Go menu): find the target\n"
		"article using links only; one tab.\n"
		"Click x on a tab to close it.\n"
		"Drag tabs to reorder.\n"
		"Drag the scrollbar thumb to scroll;\n"
		"the page redraws after a short pause.\n"
		"\n"
		"Settings: Save tabs on quit restores your\n"
		"session next launch.\n"
		"Corpus: /root/nugwiki"
	);
}

static void on_menu(int id)
{
	if (scroll_any_pending())
		scroll_commit_now();
	switch (id) {
	case M_OPEN:
		if (!game.active)
			menu_open_corpus();
		break;
	case M_BACK:
		go_back();
		break;
	case M_CLOSE_TAB:
		if (!game.active && fpane()->tab >= 0)
			close_tab_at(fpane()->tab);
		break;
	case M_NEW_TAB:
		open_home_tab();
		break;
	case M_RANDOM:
		go_random();
		break;
	case M_BOOKMARK:
		bookmark_here();
		break;
	case M_SPLIT:
		toggle_split();
		break;
	case M_GAME:
		game_setup_open();
		break;
	case M_GAME_END:
		game_end_mode();
		break;
	case M_FONT0:
	case M_FONT1:
	case M_FONT2:
	case M_FONT3:
		prefs.font = id - M_FONT0;
		prefs_save(&prefs);
		rewrap_all();
		draw_article();
		break;
	case M_DARK:
		prefs.dark_mode = !prefs.dark_mode;
		prefs_save(&prefs);
		draw_article();
		break;
	case M_TOC:
		toc_set_open(!toc_open);
		break;
	case M_SETTINGS:
		settings_open();
		break;
	case M_BM_DELETE:
		delete_selected_bookmark();
		break;
	}
}

int main(void)
{
	struct nug_event e;

	if (nug_init() < 0)
		return 1;

	srand((unsigned)time(NULL) ^ (unsigned)getpid());
	prefs_load(&prefs);
	art_x = prefs.art_x;
	art_y = prefs.art_y;
	art_ww = art_norm_w = prefs.art_w;
	art_wh = art_norm_h = prefs.art_h;
	art_max = prefs.art_max ? 1 : 0;
	toc_open = prefs.toc_open ? 1 : 0;
	toc_w = prefs.toc_w;
	bm_load(&bms);
	wiki_pack_init(&pack);
	wiki_article_init(&panes[0].art);
	wiki_article_init(&panes[1].art);
	layout_init(&panes[0].lay);
	layout_init(&panes[1].lay);
	panes[0].tab = panes[1].tab = -1;
	query[0] = '\0';
	main_tab = prefs.start_tab;

	setup_menus();
	game_update_menus();
	nug_item_check(M_TOC, toc_open);
	chrome_bot = nug_font_h(NUG_MONO) + 2;

	try_open_default_corpus();
	if (pack_open && restore_session() == 0) {
		/* session restored; draw once after initial bounds/size arrive */
	} else {
		open_home_tab();
		if (prefs.start_tab == TAB_BOOKMARKS)
			main_tab = TAB_BOOKMARKS;
		art_need_draw = 1;
	}

	for (;;) {
		int r, tmo = -1;

		if (art_need_draw && art_got_bounds && !nug_queued())
			draw_article();
		game_redraw_clock();
		if (scroll_any_pending() && sb_drag_pane < 0) {
			long long rem = scroll_due_ms - now_ms();
			tmo = rem > 0 ? (int)rem : 0;
		}
		if (game.active && !game.finished && game.timer_running &&
		    art_win >= 0) {
			long long elapsed = game_elapsed_ms();
			long long rem = 1000 - (elapsed % 1000);
			if (rem < 1)
				rem = 1;
			if (tmo < 0 || rem < tmo)
				tmo = (int)rem;
		}
		r = nug_event(&e, tmo);
		if (r < 0)
			break;
		if (r == 0) {
			if (scroll_any_pending() && sb_drag_pane < 0 &&
			    now_ms() >= scroll_due_ms)
				scroll_commit_now();
			game_redraw_clock();
			continue;
		}
		if (e.type == NUG_MENU) {
			if (e.x == NUG_MQUIT || e.x == 0xfe)
				goto done;
			on_menu(e.x);
			continue;
		}
		if (game_setup_event(&e))
			continue;
		if (settings_event(&e))
			continue;
		if (art_win < 0 || e.win != art_win)
			continue;
		switch (e.type) {
		case NUG_CLOSED:
			art_win = -1;
			goto done;
		case NUG_BOUNDS: {
			int z = e.clicks ? 1 : 0;
			int size_changed = (e.x1 != art_ww || e.y1 != art_wh);
			art_got_bounds = 1;
			if (z) {
				if (!art_max) {
					art_max = prefs.art_max = 1;
					geom_dirty = 1;
				}
			} else {
				if (art_max || e.x != art_x || e.y != art_y ||
				    e.x1 != art_norm_w || e.y1 != art_norm_h) {
					art_max = prefs.art_max = 0;
					art_x = prefs.art_x = e.x;
					art_y = prefs.art_y = e.y;
					art_norm_w = prefs.art_w = e.x1;
					art_norm_h = prefs.art_h = e.y1;
					geom_dirty = 1;
				}
			}
			if (size_changed) {
				art_ww = e.x1;
				art_wh = e.y1;
				rewrap_all();
				art_need_draw = 1;
			}
			break;
		}
		case NUG_SIZE:
			art_got_bounds = 1;
			if (e.x != art_ww || e.y != art_wh) {
				art_ww = e.x;
				art_wh = e.y;
				rewrap_all();
				art_need_draw = 1;
			} else if (!art_drawn) {
				art_need_draw = 1;
			}
			break;
		case NUG_EXPOSE:
			if (!art_drawn || art_need_draw) {
				art_need_draw = 1;
			} else {
				nug_clip(art_win, e.x, e.y, e.x1, e.y1);
				draw_article();
				nug_clip_off();
			}
			break;
		case NUG_KEY:
			handle_key_art(e.key, e.n);
			break;
		case NUG_DOWN:
			on_click_art(e.x, e.y, e.clicks);
			break;
		case NUG_DRAG:
			on_drag_art(e.x, e.y);
			break;
		case NUG_UP:
			on_up_art();
			break;
		default:
			break;
		}
	}
done:
	(void)scroll_flush_pending();
	save_geom_if_dirty();
	maybe_save_session();
	busy_end();
	game_setup_close();
	settings_close();
	if (art_win >= 0)
		nug_close(art_win);
	unload_pane(0);
	unload_pane(1);
	wiki_pack_close(&pack);
	free(page_bm);
	return 0;
}
