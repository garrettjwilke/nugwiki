/*
 * NugWiki: offline Wikipedia for Nugget Linux (nugdesk).
 *
 * Main window (Search / Bookmarks tabs) stays open for the app lifetime.
 * Articles open in a separate reader window; closing it returns to main.
 * Corpus at /root/nugwiki; prefs/bookmarks under /root/.config/nugwiki/.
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
	M_SEARCH_TAB,
	M_BM_TAB,
	M_BOOKMARK,
	M_RANDOM,
	M_FONT0,
	M_FONT1,
	M_FONT2,
	M_FONT3,
	M_DARK,
	M_SETTINGS,
};

enum { TAB_SEARCH = 0, TAB_BOOKMARKS = 1 };

enum { H_NONE, H_UP, H_DN, H_PUP, H_PDN, H_THUMB };

#define SBW       16
#define MX        8
#define MY        6
#define LINE_GAP  3
#define TAB_H     22
#define ROW_H     16
#define PAGE_KEEP 2

#define SW_W       460
#define SW_H       240
#define SW_ROW0    26
#define SW_LEFT_X  14
#define SW_RIGHT_X 242
#define SW_MID     230
#define SW_BTN_W   72
#define SW_BTN_H   20
#define SW_CANCEL_X  150
#define SW_OK_X      238
#define SW_BTN_Y     208
#define PTR_MAX    48

static struct nugwiki_prefs prefs;
static struct bookmarks bms;

static struct wiki_pack pack;
static int pack_open;
static char pack_dir[WIKI_PATH_MAX] = "/root/nugwiki";

static struct wiki_article art;
static struct article_layout lay;
static int art_loaded;
static int cur_entry = -1;
static int top_line;
static int hist[WIKI_HIST_MAX];
static int nhist;

static int main_win = -1, art_win = -1, bwin = -1, swin = -1;
static int main_ww = 420, main_wh = 280;
static int art_ww = 460, art_wh = 290;
static int main_tab = TAB_SEARCH;
static int chrome_bot = 15;

static char query[80];
static int query_len;
static int match_idx[WIKI_SEARCH_MAX];
static char match_title[WIKI_SEARCH_MAX][WIKI_TITLE_MAX];
static int nmatch, sel_match, list_top;
static int searched; /* 1 after Enter; show results */
static char last_search_q[80];

static char status[80];
static int bwin_w = 260;

static unsigned short *page_bm;
static int page_bm_bytes;

static int sw_scroll_pick;
static int sw_start_pick;
static int sw_link_pick;
static int sw_font_pick;
static int sw_dark_pick;
static int sw_held = -1;
static const int sw_scroll_opts[] = { 6, 8, 10, 12 };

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
		    "Check your SD card for HD20_nugwiki.hda");
}

static void run_search(void)
{
	int lo, i;
	struct wiki_idx e;

	nmatch = 0;
	sel_match = 0;
	list_top = 0;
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

/* ---- article load / nav ---- */

static void push_hist(int entry)
{
	if (nhist >= WIKI_HIST_MAX) {
		int i;
		for (i = 1; i < WIKI_HIST_MAX; i++)
			hist[i - 1] = hist[i];
		nhist = WIKI_HIST_MAX - 1;
	}
	hist[nhist++] = entry;
}

static void art_recompute(void);
static int art_cols(void);
static void draw_article(void);
static void draw_main(void);
static void ensure_art_window(void);
static void update_art_pointers(void);
static void rewrap_article(void);

static int open_entry(int entry, int push)
{
	struct wiki_idx e;
	char tbuf[WIKI_TITLE_MAX];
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
	if (wiki_read_title(&pack, &e, tbuf, sizeof(tbuf)) < 0)
		return -1;

	/* Show popup immediately if caller did not already. */
	if (bwin < 0)
		busy_show("Loading article: ", tbuf);

	if (push && art_loaded && cur_entry >= 0)
		push_hist(cur_entry);

	wiki_article_free(&art);
	wiki_article_init(&art);
	if (wiki_load_article(&pack, resolved, &art) != 0) {
		busy_end();
		set_status("Cannot load article");
		art_loaded = 0;
		draw_main();
		return -1;
	}
	cur_entry = resolved;
	art_loaded = 1;
	top_line = 0;
	layout_free(&lay);
	layout_init(&lay);
	ensure_art_window();
	art_recompute();
	layout_wrap(&lay, &art, art_cols());
	busy_end();
	{
		char t[96];
		t[0] = '\0';
		scat(t, "NugWiki: ");
		scat(t, art.title);
		if (art_win >= 0)
			nug_title(art_win, t);
	}
	set_status(art.title);
	draw_article();
	return 0;
}

static int open_title(const char *title, int push)
{
	struct wiki_idx e;
	int ent;

	if (!pack_open)
		return -1;
	/* Popup first — before index seeks — so the click feels instant. */
	if (bwin < 0)
		busy_show("Loading article: ", title);
	ent = wiki_find_title(&pack, title, &e);
	if (ent < 0) {
		busy_end();
		set_status("Not found");
		if (main_win >= 0)
			draw_main();
		return -1;
	}
	return open_entry(ent, push);
}

static void close_article(void)
{
	if (art_win >= 0) {
		nug_close(art_win);
		art_win = -1;
	}
	art_loaded = 0;
	wiki_article_free(&art);
	layout_free(&lay);
	cur_entry = -1;
	nhist = 0;
	set_status("Ready");
	draw_main();
}

static void go_back(void)
{
	if (nhist <= 0) {
		close_article();
		return;
	}
	nhist--;
	open_entry(hist[nhist], 0);
}

static void go_random(void)
{
	struct wiki_idx e;
	char tbuf[WIKI_TITLE_MAX];
	uint32_t n;
	int try, pick = -1;

	if (!pack_open) {
		set_status("Open a corpus first");
		draw_main();
		return;
	}
	n = pack.meta.n_entries;
	if (n == 0) {
		set_status("Corpus is empty");
		draw_main();
		return;
	}
	/* Prefer a real article; redirects still resolve via open_entry. */
	for (try = 0; try < 24; try++) {
		pick = (int)((uint32_t)rand() % n);
		if (wiki_read_entry(&pack, pick, &e) != 0)
			continue;
		if (!(e.flags & WIKI_IDX_REDIRECT))
			break;
	}
	if (pick < 0 || wiki_read_entry(&pack, pick, &e) != 0) {
		set_status("Random failed");
		draw_main();
		return;
	}
	tbuf[0] = '\0';
	if (wiki_read_title(&pack, &e, tbuf, sizeof(tbuf)) < 0)
		scat(tbuf, "...");
	busy_show("Loading article: ", tbuf);
	open_entry(pick, 1);
}

static int link_at_offset(uint32_t off)
{
	int i;
	for (i = 0; i < art.nlinks; i++) {
		if (off >= art.links[i].start && off < art.links[i].end)
			return i;
	}
	return -1;
}

/* ---- drawing primitives ---- */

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
	int r, c, on;
	int bold = (sty & (STY_BOLD | STY_HEADING)) ? 1 : 0;

	if (ch < 32 || ch > 126)
		ch = '?';
	glyph = f->bits + (ch - 32) * f->h;
	for (r = 0; r < f->h; r++) {
		unsigned char row = glyph[r];
		for (c = 0; c < f->w; c++) {
			on = (row >> (7 - c)) & 1;
			if (bold && c + 1 < f->w)
				on |= (row >> (7 - (c + 1))) & 1;
			bm_set(bm, stride_w, px + c, py + r, on);
		}
	}
	if (sty & STY_LINK) {
		int uy = py + f->h - 1;
		for (c = 0; c < f->w; c++)
			bm_set(bm, stride_w, px + c, uy, 1);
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

	fh = nug_font_h(NUG_MONO);
	nug_fill(win, 0, y0 - 1, W, y0, NUG_BLACK);
	nug_fill(win, 0, y0, W - SBW, H, NUG_WHITE);
	maxn = (W - SBW - 8) / nug_text_w(NUG_MONO, "M", 1);
	if (maxn < 1)
		maxn = 1;
	n = (int)strlen(status);
	if (n > maxn)
		n = maxn;
	nug_text(win, 4, y0 + (chrome_bot - fh) / 2, NUG_MONO, NUG_CELLS, status, n);
	draw_grow_box(win, W, H);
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

/* ---- main window ---- */

static int main_list_rows(void)
{
	int h = main_wh - TAB_H - chrome_bot - 8;
	int rows = h / ROW_H;
	return rows > 1 ? rows : 1;
}

static void draw_tabs(void)
{
	int tw1 = nug_text_w(NUG_SYSTEM, "Search", 6) + 24;
	int tw2 = nug_text_w(NUG_SYSTEM, "Bookmarks", 9) + 24;
	int x = 4, y = 2, h = TAB_H - 4;

	nug_fill(main_win, 0, 0, main_ww, TAB_H, NUG_WHITE);
	nug_fill(main_win, 0, TAB_H - 1, main_ww, TAB_H, NUG_BLACK);

	/* Search tab */
	if (main_tab == TAB_SEARCH)
		nug_fill(main_win, x, y, x + tw1, TAB_H, NUG_WHITE);
	else
		nug_fill(main_win, x, y, x + tw1, y + h, NUG_GRAY);
	nug_frame(main_win, x, y, x + tw1, TAB_H);
	nug_text(main_win, x + 12, y + 4, NUG_SYSTEM, NUG_TEXT_BLACK, "Search", 6);

	x += tw1 + 2;
	if (main_tab == TAB_BOOKMARKS)
		nug_fill(main_win, x, y, x + tw2, TAB_H, NUG_WHITE);
	else
		nug_fill(main_win, x, y, x + tw2, y + h, NUG_GRAY);
	nug_frame(main_win, x, y, x + tw2, TAB_H);
	nug_text(main_win, x + 12, y + 4, NUG_SYSTEM, NUG_TEXT_BLACK, "Bookmarks", 9);
}

static void draw_main(void)
{
	int i, y, rows, nitems, fh;

	if (main_win < 0)
		return;
	chrome_bot = nug_font_h(NUG_MONO) + 2;
	nug_fill(main_win, 0, 0, main_ww, main_wh, NUG_WHITE);
	draw_tabs();

	rows = main_list_rows();
	fh = nug_font_h(NUG_SYSTEM);

	if (main_tab == TAB_SEARCH) {
		char prompt[96];
		prompt[0] = '\0';
		scat(prompt, "Search: ");
		scat(prompt, query);
		scat(prompt, "_");
		nug_fill(main_win, 0, TAB_H, main_ww - SBW, TAB_H + ROW_H + 4, NUG_GRAY);
		nug_text(main_win, MX, TAB_H + 4, NUG_SYSTEM, NUG_TEXT_BLACK,
			 prompt, (int)strlen(prompt));

		nitems = searched ? nmatch : 0;
		for (i = 0; i < nitems; i++) {
			int row = i - list_top;
			if (row < 0 || row >= rows - 1)
				continue;
			y = TAB_H + ROW_H + 8 + row * ROW_H;
			if (i == sel_match)
				nug_fill(main_win, MX - 2, y - 1,
					 main_ww - SBW - 4, y + ROW_H - 2, NUG_GRAY);
			nug_text(main_win, MX, y, NUG_SYSTEM, NUG_TEXT_BLACK,
				 match_title[i], (int)strlen(match_title[i]));
		}
		if (!searched && query_len == 0) {
			nug_text(main_win, MX, TAB_H + ROW_H + 12, NUG_SYSTEM, NUG_TEXT_BLACK,
				 "Type a title, then press Return.", 32);
		}
		draw_scrollbar(main_win, main_ww, main_wh, TAB_H,
			       nitems > 0 ? nitems : 1, rows - 1, list_top);
	} else {
		nitems = bms.n;
		for (i = 0; i < nitems; i++) {
			int row = i - list_top;
			if (row < 0 || row >= rows)
				continue;
			y = TAB_H + 6 + row * ROW_H;
			if (i == sel_match)
				nug_fill(main_win, MX - 2, y - 1,
					 main_ww - SBW - 4, y + ROW_H - 2, NUG_GRAY);
			nug_text(main_win, MX, y, NUG_SYSTEM, NUG_TEXT_BLACK,
				 bms.item[i].title, (int)strlen(bms.item[i].title));
		}
		if (nitems == 0) {
			nug_text(main_win, MX, TAB_H + 12, NUG_SYSTEM, NUG_TEXT_BLACK,
				 "No bookmarks yet. Cmd-D while reading.", 38);
		}
		draw_scrollbar(main_win, main_ww, main_wh, TAB_H,
			       nitems > 0 ? nitems : 1, rows, list_top);
	}
	(void)fh;
	draw_status_bar(main_win, main_ww, main_wh);
	nug_show();
}

static void set_tab(int tab)
{
	main_tab = tab;
	sel_match = 0;
	list_top = 0;
	if (tab == TAB_SEARCH)
		set_status(searched ? status : "Type a title, then Return");
	else {
		char buf[48], nbuf[16];
		buf[0] = '\0';
		fmt_uint(nbuf, (unsigned long)bms.n);
		scat(buf, nbuf);
		scat(buf, " bookmarks");
		set_status(buf);
	}
	draw_main();
}

/* ---- article window ---- */

static void art_recompute(void)
{
	chrome_bot = nug_font_h(NUG_MONO) + 2;
}

static int art_rows(void)
{
	int fh = fonts[cur_font()].h;
	int text_h = art_wh - chrome_bot - MY * 2;
	int rows = text_h / (fh + LINE_GAP);
	return rows > 1 ? rows : 1;
}

static int art_cols(void)
{
	int fw = fonts[cur_font()].w;
	int text_w = art_ww - SBW - MX * 2;
	int cols = text_w / fw;
	return cols > 20 ? cols : 20;
}

static void ensure_art_window(void)
{
	if (art_win >= 0)
		return;
	art_win = nug_window(art_ww, art_wh, NUG_GROW | NUG_OWN_GROW | NUG_REDRAWS, "NugWiki");
	if (art_win >= 0)
		nug_min_size(art_win, 320, 180);
}

static void draw_article(void)
{
	int fw, fh, step, text_w, text_h, stride, r, i, rows, cols;

	if (art_win < 0 || !art_loaded)
		return;
	art_recompute();
	fw = fonts[cur_font()].w;
	fh = fonts[cur_font()].h;
	step = fh + LINE_GAP;
	rows = art_rows();
	cols = art_cols();
	text_w = art_ww - SBW - MX * 2;
	text_h = art_wh - chrome_bot - MY * 2;

	stride = ensure_page_bm(text_w + 2, text_h + 2);
	if (!stride || !page_bm)
		return;
	bm_clear(page_bm, stride, text_h + 2);

	for (r = 0; r < rows; r++) {
		int li = top_line + r;
		int py = r * step;
		const struct wrap_line *wl;

		if (li >= lay.nlines || py + fh > text_h)
			break;
		wl = &lay.lines[li];
		if (wl->flags & LINE_BLANK)
			continue;
		for (i = 0; i < (int)wl->len; i++) {
			uint32_t idx = wl->off + (uint32_t)i;
			int px = i * fw;
			if (px + fw > text_w)
				break;
			draw_glyph(page_bm, stride, px, py,
				   (unsigned char)art.text[idx],
				   art.style[idx], cur_font());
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

	nug_fill(art_win, 0, 0, art_ww, art_wh, dark_mode() ? NUG_BLACK : NUG_WHITE);
	nug_bits(art_win, MX, MY, text_w, text_h, page_bm, NUG_COPY);
	draw_scrollbar(art_win, art_ww, art_wh, 0, lay.nlines, rows, top_line);
	{
		char buf[96], nbuf[16];
		buf[0] = '\0';
		scat(buf, art.title);
		scat(buf, "  ");
		fmt_uint(nbuf, (unsigned long)(top_line + 1));
		scat(buf, nbuf);
		scat(buf, "/");
		fmt_uint(nbuf, (unsigned long)(lay.nlines > 0 ? lay.nlines : 1));
		scat(buf, nbuf);
		set_status(buf);
	}
	draw_status_bar(art_win, art_ww, art_wh);
	update_art_pointers();
	nug_show();
	(void)cols;
}

static void update_art_pointers(void)
{
	short areas[5 * PTR_MAX];
	int n = 0, r, rows, fw, fh, step;

	if (art_win < 0)
		return;
	if (prefs.link_click != LINK_CLICK_SINGLE || !art_loaded) {
		nug_pointer_areas(art_win, NULL, 0);
		return;
	}
	fw = fonts[cur_font()].w;
	fh = fonts[cur_font()].h;
	step = fh + LINE_GAP;
	rows = art_rows();
	for (r = 0; r < rows && n < PTR_MAX; r++) {
		int li = top_line + r;
		const struct wrap_line *wl;
		uint32_t lo, hi;
		int i, link;

		if (li >= lay.nlines)
			break;
		wl = &lay.lines[li];
		if (wl->flags & LINE_BLANK || wl->len == 0)
			continue;
		lo = wl->off;
		hi = wl->off + wl->len;
		for (link = 0; link < art.nlinks && n < PTR_MAX; link++) {
			uint32_t a = art.links[link].start;
			uint32_t b = art.links[link].end;
			int x0, x1;

			if (b <= lo || a >= hi)
				continue;
			if (a < lo)
				a = lo;
			if (b > hi)
				b = hi;
			x0 = MX + (int)(a - wl->off) * fw;
			x1 = MX + (int)(b - wl->off) * fw;
			areas[n * 5 + 0] = (short)x0;
			areas[n * 5 + 1] = (short)(MY + r * step);
			areas[n * 5 + 2] = (short)x1;
			areas[n * 5 + 3] = (short)(MY + r * step + fh);
			areas[n * 5 + 4] = NUG_PTR_HAND;
			n++;
			(void)i;
		}
	}
	nug_pointer_areas(art_win, areas, n);
}

static void art_scroll_by(int delta)
{
	int rows = art_rows();
	if (!art_loaded)
		return;
	top_line += delta;
	if (top_line < 0)
		top_line = 0;
	if (lay.nlines <= rows)
		top_line = 0;
	else if (top_line > lay.nlines - rows)
		top_line = lay.nlines - rows;
	draw_article();
}

static void art_scroll_page(int dir)
{
	int rows = art_rows();
	int step = rows > PAGE_KEEP ? rows - PAGE_KEEP : 1;
	art_scroll_by(dir * step);
}

static void rewrap_article(void)
{
	uint32_t off = art_loaded ? layout_offset_for_line(&lay, top_line) : 0;
	if (!art_loaded)
		return;
	layout_wrap(&lay, &art, art_cols());
	top_line = layout_line_for_offset(&lay, off);
	{
		int rows = art_rows();
		if (top_line > lay.nlines - rows && lay.nlines > rows)
			top_line = lay.nlines - rows;
		if (top_line < 0)
			top_line = 0;
	}
}

static uint32_t xy_to_offset(int x, int y)
{
	int fw = fonts[cur_font()].w;
	int step = fonts[cur_font()].h + LINE_GAP;
	int row, li, col;
	const struct wrap_line *wl;

	if (!art_loaded || lay.nlines == 0)
		return 0;
	row = (y - MY) / step;
	if (row < 0)
		row = 0;
	if (row >= art_rows())
		row = art_rows() - 1;
	li = top_line + row;
	if (li >= lay.nlines)
		li = lay.nlines - 1;
	wl = &lay.lines[li];
	if (wl->flags & LINE_BLANK)
		return wl->off;
	col = (x - MX) / fw;
	if (col < 0)
		col = 0;
	if (col > (int)wl->len)
		col = (int)wl->len;
	if (col == (int)wl->len && col > 0)
		col--;
	return wl->off + (uint32_t)col;
}

/* ---- settings (two-pane: nav left, view right) ---- */

static int sw_row_h(void)
{
	return nug_font_h(NUG_SYSTEM) + 2;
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
		nug_frame(swin, x - 2, y - 2, x + SW_BTN_W + 2, y + SW_BTN_H + 2);
	tw = nug_text_w(NUG_SYSTEM, lab, (int)strlen(lab));
	nug_text(swin, x + (SW_BTN_W - tw) / 2, y + (SW_BTN_H - nug_font_h(NUG_SYSTEM)) / 2,
		 NUG_SYSTEM, on ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, lab, (int)strlen(lab));
}

static void sw_radio(int x, int y, int on, const char *lab)
{
	nug_frame(swin, x, y + 1, x + 12, y + 13);
	if (on)
		nug_fill(swin, x + 3, y + 4, x + 9, y + 10, NUG_BLACK);
	nug_text(swin, x + 20, y + 1, NUG_SYSTEM, NUG_TEXT_BLACK, lab, (int)strlen(lab));
}

static void sw_heading(int x, int y, const char *lab)
{
	nug_text(swin, x, y, NUG_SYSTEM, NUG_TEXT_BLACK, lab, (int)strlen(lab));
}

static void sw_draw(void)
{
	int i, y, rh = sw_row_h(), lx = SW_LEFT_X, rx = SW_RIGHT_X;
	char line[40];

	if (swin < 0)
		return;
	nug_fill(swin, 0, 0, SW_W, SW_H, NUG_WHITE);
	nug_fill(swin, SW_MID, 8, SW_MID + 1, SW_BTN_Y - 10, NUG_BLACK);

	/* Left pane: navigation */
	sw_heading(lx, 8, "Scroll speed");
	y = SW_ROW0;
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
		sw_radio(lx, y + i * rh, sw_scroll_pick == v, line);
	}

	y = SW_ROW0 + 4 * rh + 6;
	sw_heading(lx, y, "Open to");
	y += rh;
	sw_radio(lx, y, sw_start_pick == START_TAB_SEARCH, "Search");
	y += rh;
	sw_radio(lx, y, sw_start_pick == START_TAB_BOOKMARKS, "Bookmarks");

	y += rh + 4;
	sw_heading(lx, y, "Follow links");
	y += rh;
	sw_radio(lx, y, sw_link_pick == LINK_CLICK_SINGLE, "Single click");
	y += rh;
	sw_radio(lx, y, sw_link_pick == LINK_CLICK_DOUBLE, "Double click");

	/* Right pane: view */
	sw_heading(rx, 8, "Font");
	y = SW_ROW0;
	for (i = 0; i < 4; i++)
		sw_radio(rx, y + i * rh, sw_font_pick == i, fonts[i].label);

	y = SW_ROW0 + 4 * rh + 6;
	sw_heading(rx, y, "Appearance");
	y += rh;
	sw_radio(rx, y, sw_dark_pick == 0, "Light");
	y += rh;
	sw_radio(rx, y, sw_dark_pick == 1, "Dark");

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
	sw_font_pick = prefs.font;
	sw_dark_pick = prefs.dark_mode;
	sw_held = -1;
	swin = nug_window(SW_W, SW_H, NUG_REDRAWS, "NugWiki Settings");
	if (swin < 0) {
		set_status("Too many windows");
		draw_main();
		return;
	}
	sw_draw();
}

static void settings_apply(void)
{
	int font_changed = (prefs.font != sw_font_pick);
	prefs.scroll_lines = sw_scroll_pick;
	prefs.start_tab = sw_start_pick;
	prefs.link_click = sw_link_pick;
	prefs.font = sw_font_pick;
	prefs.dark_mode = sw_dark_pick;
	if (prefs_save(&prefs) < 0)
		set_status("Couldn't save (is Home mounted?)");
	else
		set_status("Settings saved");
	settings_close();
	draw_main();
	if (art_win >= 0 && art_loaded) {
		if (font_changed)
			rewrap_article();
		draw_article();
	}
}

static int settings_event(struct nug_event *e)
{
	int i, rh, y, row, left;

	if (swin < 0 || e->win != swin)
		return 0;
	switch (e->type) {
	case NUG_EXPOSE:
		sw_draw();
		return 1;
	case NUG_CLOSED:
		settings_close();
		return 1;
	case NUG_KEY:
		if (e->n == 1 && e->key[0] == 27) {
			settings_close();
			return 1;
		}
		if (e->n == 1 && (e->key[0] == '\r' || e->key[0] == '\n')) {
			settings_apply();
			return 1;
		}
		return 1;
	case NUG_DOWN:
		rh = sw_row_h();
		if (e->y >= SW_BTN_Y && e->y < SW_BTN_Y + SW_BTN_H) {
			if (e->x >= SW_CANCEL_X && e->x < SW_CANCEL_X + SW_BTN_W) {
				sw_held = 0;
				sw_draw();
			} else if (e->x >= SW_OK_X && e->x < SW_OK_X + SW_BTN_W) {
				sw_held = 1;
				sw_draw();
			}
			return 1;
		}
		left = (e->x < SW_MID);
		if (left) {
			for (i = 0; i < 4; i++) {
				y = SW_ROW0 + i * rh;
				if (e->y >= y && e->y < y + rh) {
					sw_scroll_pick = sw_scroll_opts[i];
					sw_draw();
					return 1;
				}
			}
			y = SW_ROW0 + 4 * rh + 6 + rh; /* first Open to */
			if (e->y >= y && e->y < y + rh) {
				sw_start_pick = START_TAB_SEARCH;
				sw_draw();
				return 1;
			}
			y += rh;
			if (e->y >= y && e->y < y + rh) {
				sw_start_pick = START_TAB_BOOKMARKS;
				sw_draw();
				return 1;
			}
			y += rh + 4 + rh; /* first Follow links */
			if (e->y >= y && e->y < y + rh) {
				sw_link_pick = LINK_CLICK_SINGLE;
				sw_draw();
				return 1;
			}
			y += rh;
			if (e->y >= y && e->y < y + rh) {
				sw_link_pick = LINK_CLICK_DOUBLE;
				sw_draw();
				return 1;
			}
		} else {
			for (i = 0; i < 4; i++) {
				row = SW_ROW0 + i * rh;
				if (e->y >= row && e->y < row + rh) {
					sw_font_pick = i;
					sw_draw();
					return 1;
				}
			}
			y = SW_ROW0 + 4 * rh + 6 + rh; /* Light */
			if (e->y >= y && e->y < y + rh) {
				sw_dark_pick = 0;
				sw_draw();
				return 1;
			}
			y += rh;
			if (e->y >= y && e->y < y + rh) {
				sw_dark_pick = 1;
				sw_draw();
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

static void main_open_selected(void)
{
	if (main_tab == TAB_SEARCH) {
		if (searched && nmatch > 0 && sel_match < nmatch) {
			busy_show("Loading article: ", match_title[sel_match]);
			open_entry(match_idx[sel_match], 1);
		}
	} else {
		if (bms.n > 0 && sel_match < bms.n)
			open_title(bms.item[sel_match].title, 1);
	}
}

static void main_list_scroll(int delta)
{
	int rows = main_list_rows();
	int nitems = (main_tab == TAB_SEARCH) ? (searched ? nmatch : 0) : bms.n;
	int vis = (main_tab == TAB_SEARCH) ? rows - 1 : rows;

	list_top += delta;
	if (list_top < 0)
		list_top = 0;
	if (nitems <= vis)
		list_top = 0;
	else if (list_top > nitems - vis)
		list_top = nitems - vis;
	draw_main();
}

static void handle_key_main(const char *k, int n)
{
	int i, nitems, vis, rows;

	if (n <= 0)
		return;
	rows = main_list_rows();
	vis = (main_tab == TAB_SEARCH) ? rows - 1 : rows;
	nitems = (main_tab == TAB_SEARCH) ? (searched ? nmatch : 0) : bms.n;

	if (k[0] == 27 && n >= 3 && k[1] == '[') {
		if (k[2] == 'A') {
			if (sel_match > 0)
				sel_match--;
			if (sel_match < list_top)
				list_top = sel_match;
			draw_main();
			return;
		}
		if (k[2] == 'B') {
			if (sel_match + 1 < nitems)
				sel_match++;
			if (sel_match >= list_top + vis)
				list_top = sel_match - vis + 1;
			draw_main();
			return;
		}
	}
	if (k[0] == '\r' || k[0] == '\n') {
		if (main_tab == TAB_SEARCH) {
			if (!searched || strcmp(last_search_q, query) != 0) {
				run_search();
				memcpy(last_search_q, query, sizeof(last_search_q));
				draw_main();
			} else if (nmatch > 0) {
				main_open_selected();
			}
			return;
		}
		main_open_selected();
		return;
	}
	if (main_tab == TAB_BOOKMARKS && (k[0] == 8 || k[0] == 127)) {
		if (bms.n > 0 && sel_match < bms.n) {
			bm_del(&bms, sel_match);
			if (sel_match >= bms.n && sel_match > 0)
				sel_match--;
			set_status("Bookmark removed");
			draw_main();
		}
		return;
	}
	if (main_tab != TAB_SEARCH)
		return;
	if (k[0] == 8 || k[0] == 127) {
		if (query_len > 0) {
			query_len--;
			query[query_len] = '\0';
			searched = 0;
			nmatch = 0;
			last_search_q[0] = '\0';
		}
		draw_main();
		return;
	}
	for (i = 0; i < n; i++) {
		char c = k[i];
		if (c >= 32 && c < 127 && query_len < (int)sizeof(query) - 1) {
			query[query_len++] = c;
			query[query_len] = '\0';
			searched = 0;
			nmatch = 0;
			last_search_q[0] = '\0';
		}
	}
	draw_main();
}

static void handle_key_art(const char *k, int n)
{
	if (n <= 0)
		return;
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
	switch (k[0]) {
	case ' ':
	case 'j':
		art_scroll_page(1);
		break;
	case 'k':
	case 8:
		art_scroll_page(-1);
		break;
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
	case '1':
	case '2':
	case '3':
	case '4':
		prefs.font = k[0] - '1';
		prefs_save(&prefs);
		rewrap_article();
		draw_article();
		break;
	default:
		break;
	}
}

static void on_click_main(int x, int y, int clicks)
{
	int tw1 = nug_text_w(NUG_SYSTEM, "Search", 6) + 24;
	int tw2 = nug_text_w(NUG_SYSTEM, "Bookmarks", 9) + 24;
	int rows = main_list_rows();
	int vis = (main_tab == TAB_SEARCH) ? rows - 1 : rows;
	int nitems = (main_tab == TAB_SEARCH) ? (searched ? nmatch : 0) : bms.n;
	int y0 = TAB_H;

	if (y >= main_wh - chrome_bot)
		return;
	if (y < TAB_H) {
		if (x >= 4 && x < 4 + tw1)
			set_tab(TAB_SEARCH);
		else if (x >= 4 + tw1 + 2 && x < 4 + tw1 + 2 + tw2)
			set_tab(TAB_BOOKMARKS);
		return;
	}
	if (x >= main_ww - SBW) {
		int hit = bar_hit(y, main_wh, y0, nitems > 0 ? nitems : 1, vis, list_top);
		if (hit == H_UP)
			main_list_scroll(-prefs.scroll_lines);
		else if (hit == H_DN)
			main_list_scroll(prefs.scroll_lines);
		else if (hit == H_PUP)
			main_list_scroll(-(vis > 1 ? vis - 1 : 1));
		else if (hit == H_PDN)
			main_list_scroll(vis > 1 ? vis - 1 : 1);
		return;
	}
	{
		int row;
		if (main_tab == TAB_SEARCH)
			row = (y - (TAB_H + ROW_H + 8)) / ROW_H + list_top;
		else
			row = (y - (TAB_H + 6)) / ROW_H + list_top;
		if (row >= 0 && row < nitems) {
			sel_match = row;
			if (clicks >= 2)
				main_open_selected();
			else
				draw_main();
		}
	}
}

static void on_click_art(int x, int y, int clicks)
{
	int y0 = 0;

	if (y >= art_wh - chrome_bot)
		return;
	if (x >= art_ww - SBW) {
		int rows = art_rows();
		int hit = bar_hit(y, art_wh, y0, lay.nlines, rows, top_line);
		if (hit == H_UP)
			art_scroll_by(-prefs.scroll_lines);
		else if (hit == H_DN)
			art_scroll_by(prefs.scroll_lines);
		else if (hit == H_PUP)
			art_scroll_page(-1);
		else if (hit == H_PDN)
			art_scroll_page(1);
		return;
	}
	{
		uint32_t off = xy_to_offset(x, y);
		int li = link_at_offset(off);
		char tbuf[WIKI_TITLE_MAX];

		if (li < 0)
			return;
		if (prefs.link_click == LINK_CLICK_DOUBLE && clicks < 2)
			return;
		if (wiki_link_title(&art, li, tbuf, sizeof(tbuf)) < 0)
			return;
		/* Popup before any index/IO work */
		busy_show("Loading article: ", tbuf);
		open_title(tbuf, 1);
	}
}

/* ---- menus ---- */

static void menu_open_corpus(void)
{
	static const char *paths[] = {
		"/root/nugwiki", "/tmp/nugwiki", "/tmp/nugwiki_fixture", NULL
	};
	static int which;
	const char *p = paths[which];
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
	draw_main();
}

static void bookmark_here(void)
{
	int r;
	if (!art_loaded) {
		set_status("Open an article first");
		draw_main();
		return;
	}
	r = bm_add(&bms, art.title);
	if (r == 0)
		set_status("Bookmarked");
	else if (r == -4)
		set_status("Already bookmarked");
	else if (r == -1)
		set_status("Bookmarks full");
	else
		set_status("Couldn't save bookmark");
	if (main_tab == TAB_BOOKMARKS)
		draw_main();
	else if (art_win >= 0)
		draw_article();
	else
		draw_main();
}

static void setup_menus(void)
{
	int m_go, m_view;

	nug_item(NUG_FILE, "Open Corpus...", M_OPEN, 'O');
	nug_item(NUG_FILE, "-", 0, 0);

	m_go = nug_menu("Go");
	nug_item(m_go, "Search Tab", M_SEARCH_TAB, 'S');
	nug_item(m_go, "Bookmarks Tab", M_BM_TAB, 0);
	nug_item(m_go, "-", 0, 0);
	nug_item(m_go, "Random Article", M_RANDOM, 'R');
	nug_item(m_go, "Back", M_BACK, 'B');
	nug_item(m_go, "Bookmark This Article", M_BOOKMARK, 'D');

	m_view = nug_menu("View");
	nug_item(m_view, fonts[0].label, M_FONT0, 0);
	nug_item(m_view, fonts[1].label, M_FONT1, 0);
	nug_item(m_view, fonts[2].label, M_FONT2, 0);
	nug_item(m_view, fonts[3].label, M_FONT3, 0);
	nug_item(m_view, "-", 0, 0);
	nug_item(m_view, "Dark Mode", M_DARK, 0);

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
		"Main window: Search and Bookmarks tabs.\n"
		"Type a title, press Return to search,\n"
		"Return again or double-click to open.\n"
		"\n"
		"Articles open in a separate window.\n"
		"Go > Random Article (R) opens a random page.\n"
		"Links: single or double click (Settings).\n"
		"Single-click mode shows a hand cursor.\n"
		"\n"
		"NugWiki > Settings: scroll, start tab,\n"
		"link click, font, dark mode.\n"
		"Corpus: /root/nugwiki"
	);
}

static void on_menu(int id)
{
	switch (id) {
	case M_OPEN:
		menu_open_corpus();
		break;
	case M_SEARCH_TAB:
		set_tab(TAB_SEARCH);
		break;
	case M_BM_TAB:
		set_tab(TAB_BOOKMARKS);
		break;
	case M_BACK:
		if (art_win >= 0)
			go_back();
		break;
	case M_RANDOM:
		go_random();
		break;
	case M_BOOKMARK:
		bookmark_here();
		break;
	case M_FONT0:
	case M_FONT1:
	case M_FONT2:
	case M_FONT3:
		prefs.font = id - M_FONT0;
		prefs_save(&prefs);
		if (art_loaded) {
			rewrap_article();
			draw_article();
		}
		break;
	case M_DARK:
		prefs.dark_mode = !prefs.dark_mode;
		prefs_save(&prefs);
		if (art_win >= 0)
			draw_article();
		break;
	case M_SETTINGS:
		settings_open();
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
	bm_load(&bms);
	wiki_pack_init(&pack);
	wiki_article_init(&art);
	layout_init(&lay);
	query[0] = '\0';
	main_tab = prefs.start_tab;

	setup_menus();
	chrome_bot = nug_font_h(NUG_MONO) + 2;
	main_win = nug_window(main_ww, main_wh, NUG_GROW | NUG_OWN_GROW | NUG_REDRAWS, "NugWiki");
	if (main_win < 0)
		return 1;
	nug_min_size(main_win, 300, 160);

	try_open_default_corpus();
	if (pack_open) {
		if (main_tab == TAB_BOOKMARKS)
			set_status("Bookmarks");
		else
			set_status("Type a title, then Return");
	}
	draw_main();

	while (nug_event(&e, -1) >= 0) {
		if (e.type == NUG_MENU) {
			/* NUG_MQUIT, or legacy app-menu Quit id 0xfe. */
			if (e.x == NUG_MQUIT || e.x == 0xfe)
				goto done;
			on_menu(e.x);
			continue;
		}
		if (settings_event(&e))
			continue;
		if (e.win == art_win && art_win >= 0) {
			switch (e.type) {
			case NUG_CLOSED:
				art_win = -1;
				close_article();
				break;
			case NUG_SIZE:
				art_ww = e.x;
				art_wh = e.y;
				rewrap_article();
				draw_article();
				break;
			case NUG_EXPOSE:
				draw_article();
				break;
			case NUG_KEY:
				handle_key_art(e.key, e.n);
				break;
			case NUG_DOWN:
				on_click_art(e.x, e.y, e.clicks);
				break;
			default:
				break;
			}
			continue;
		}
		if (e.win != main_win && e.type != NUG_CLOSED)
			continue;
		switch (e.type) {
		case NUG_CLOSED:
			goto done;
		case NUG_SIZE:
			main_ww = e.x;
			main_wh = e.y;
			draw_main();
			break;
		case NUG_EXPOSE:
			draw_main();
			break;
		case NUG_KEY:
			handle_key_main(e.key, e.n);
			break;
		case NUG_DOWN:
			on_click_main(e.x, e.y, e.clicks);
			break;
		default:
			break;
		}
	}
done:
	busy_end();
	settings_close();
	if (art_win >= 0)
		nug_close(art_win);
	if (main_win >= 0)
		nug_close(main_win);
	wiki_article_free(&art);
	layout_free(&lay);
	wiki_pack_close(&pack);
	free(page_bm);
	return 0;
}
