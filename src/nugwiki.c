/*
 * NugWiki: offline Wikipedia viewer for Nugget Linux (nugdesk).
 *
 * Opens a NugWiki corpus on BlueSCSI FAT (/root/nugwiki by default): title
 * search, article reader, [[link]] navigation, and a back stack.
 */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "nugapp.h"
#include "font6x10.h"
#include "font6x13.h"
#include "font7x14.h"
#include "font8x16.h"

#include "layout.h"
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

static int cur_font = 1;
static int dark_mode = 0;

enum {
	M_OPEN = 1,
	M_BACK,
	M_HOME,
	M_FONT0,
	M_FONT1,
	M_FONT2,
	M_FONT3,
	M_DARK,
};

enum { VIEW_SEARCH, VIEW_READ };
static int view_mode = VIEW_SEARCH;

static struct wiki_pack pack;
static int pack_open = 0;
static char pack_dir[WIKI_PATH_MAX] = "/root/nugwiki";

static struct wiki_article art;
static struct article_layout lay;
static int art_loaded = 0;
static int cur_entry = -1;
static int top_line = 0;

static int hist[WIKI_HIST_MAX];
static int nhist;

static int win = -1;
static int ww = 460, wh = 290;
static int cols = 60, rows = 15;

#define SB_W      15
#define STATUS_H  18
#define MX        8
#define MY        6
#define LINE_GAP  3
#define SEARCH_H  22
#define ROW_H     16

static unsigned short *page_bm;
static int page_bm_bytes;
static int sb_dragging;

/* Search state */
static char query[80];
static int query_len;
static int match_idx[WIKI_SEARCH_MAX];
static char match_title[WIKI_SEARCH_MAX][WIKI_TITLE_MAX];
static int nmatch;
static int sel_match;
static int search_top;

static char status_err[64];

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

/* ---- glyph / page bitmap (same idea as NugBook) ---- */

static void bm_clear(unsigned short *bm, int stride_w, int h, int black)
{
	int n = stride_w * h;
	int i;
	unsigned short v = black ? 0xffffu : 0;
	for (i = 0; i < n; i++)
		bm[i] = v;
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
		       unsigned char ch, unsigned char sty, int fi, int inv)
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
			if (inv)
				on = !on;
			bm_set(bm, stride_w, px + c, py + r, on);
		}
	}
	if (sty & STY_LINK) {
		int uy = py + f->h - 1;
		for (c = 0; c < f->w; c++)
			bm_set(bm, stride_w, px + c, uy, inv ? 0 : 1);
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

static void recompute_grid(void)
{
	int fw = fonts[cur_font].w;
	int fh = fonts[cur_font].h;
	int text_h = wh - STATUS_H - MY * 2;
	int text_w = ww - SB_W - MX * 2;

	if (view_mode == VIEW_SEARCH)
		text_h = wh - STATUS_H - SEARCH_H - MY * 2 - 8;
	cols = text_w / fw;
	if (cols < 20)
		cols = 20;
	rows = text_h / (fh + LINE_GAP);
	if (rows < 5)
		rows = 5;
}

/* ---- corpus / navigation ---- */

static void clear_status(void)
{
	status_err[0] = '\0';
}

static void set_status(const char *s)
{
	int i;
	for (i = 0; i < 63 && s[i]; i++)
		status_err[i] = s[i];
	status_err[i] = '\0';
}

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

static void refresh_matches(void)
{
	int lo, i, n;
	struct wiki_idx e;

	nmatch = 0;
	sel_match = 0;
	search_top = 0;
	if (!pack_open || query_len == 0)
		return;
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
	(void)n;
}

static int open_entry(int entry, int push)
{
	struct wiki_idx e;
	char tbuf[WIKI_TITLE_MAX];
	int resolved;
	int hops = 0;

	if (!pack_open)
		return -1;
	resolved = entry;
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

	if (push && art_loaded && cur_entry >= 0)
		push_hist(cur_entry);

	wiki_article_free(&art);
	wiki_article_init(&art);
	if (wiki_load_article(&pack, resolved, &art) != 0) {
		set_status("Cannot load article");
		art_loaded = 0;
		return -1;
	}
	cur_entry = resolved;
	art_loaded = 1;
	top_line = 0;
	layout_free(&lay);
	layout_init(&lay);
	recompute_grid();
	if (layout_wrap(&lay, &art, cols) != 0)
		set_status("Layout failed");
	view_mode = VIEW_READ;
	clear_status();
	{
		char t[96];
		t[0] = '\0';
		scat(t, "NugWiki: ");
		scat(t, art.title);
		nug_title(win, t);
	}
	return 0;
}

static int open_title(const char *title, int push)
{
	struct wiki_idx e;
	int ent;

	if (!pack_open)
		return -1;
	ent = wiki_find_title(&pack, title, &e);
	if (ent < 0) {
		set_status("Not found");
		return -1;
	}
	return open_entry(ent, push);
}

static void go_back(void)
{
	if (nhist <= 0) {
		view_mode = VIEW_SEARCH;
		nug_title(win, "NugWiki");
		clear_status();
		return;
	}
	nhist--;
	open_entry(hist[nhist], 0);
}

static void go_home(void)
{
	view_mode = VIEW_SEARCH;
	nug_title(win, "NugWiki");
	clear_status();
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

/* ---- drawing ---- */

static void draw_scrollbar(int win_id, int nlines)
{
	int track_y0 = (view_mode == VIEW_SEARCH) ? SEARCH_H + 4 : 2;
	int track_y1 = wh - STATUS_H - 2;
	int track_h = track_y1 - track_y0;
	int thumb_h, thumb_y;
	int x0 = ww - SB_W;

	nug_fill(win_id, x0, 0, ww, wh - STATUS_H, dark_mode ? NUG_BLACK : NUG_WHITE);
	nug_frame(win_id, x0, track_y0, ww - 1, track_y1);
	if (nlines <= rows || track_h < 8)
		return;
	thumb_h = track_h * rows / nlines;
	if (thumb_h < 8)
		thumb_h = 8;
	thumb_y = track_y0 + (int)((long)(track_h - thumb_h) * top_line /
				   (nlines > rows ? nlines - rows : 1));
	nug_fill(win_id, x0 + 2, thumb_y, ww - 3, thumb_y + thumb_h, NUG_GRAY);
}

static void draw_status(int win_id)
{
	char buf[96];
	int y0 = wh - STATUS_H;

	nug_fill(win_id, 0, y0, ww, wh, dark_mode ? NUG_BLACK : NUG_GRAY);
	nug_frame(win_id, 0, y0, ww, wh);
	buf[0] = '\0';
	if (status_err[0]) {
		scat(buf, status_err);
	} else if (view_mode == VIEW_READ && art_loaded) {
		char nbuf[16];
		scat(buf, art.title);
		scat(buf, "  ");
		fmt_uint(nbuf, (unsigned long)(top_line + 1));
		scat(buf, nbuf);
		scat(buf, "/");
		fmt_uint(nbuf, (unsigned long)(lay.nlines > 0 ? lay.nlines : 1));
		scat(buf, nbuf);
	} else if (pack_open) {
		char nbuf[16];
		scat(buf, "Articles: ");
		fmt_uint(nbuf, (unsigned long)pack.meta.n_articles);
		scat(buf, nbuf);
		scat(buf, "  Type to search");
	} else {
		scat(buf, "No corpus — File > Open Wiki...");
	}
	nug_text(win_id, 6, y0 + 4, NUG_SYSTEM,
		 dark_mode ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, buf, (int)strlen(buf));
}

static void draw_search(void)
{
	int i, y, max_rows;
	char prompt[96];
	int bg = dark_mode ? NUG_BLACK : NUG_WHITE;
	int fg = dark_mode ? NUG_TEXT_WHITE : NUG_TEXT_BLACK;

	nug_fill(win, 0, 0, ww, wh, bg);
	prompt[0] = '\0';
	scat(prompt, "Search: ");
	scat(prompt, query);
	scat(prompt, "_");
	nug_fill(win, 0, 0, ww - SB_W, SEARCH_H, dark_mode ? NUG_BLACK : NUG_GRAY);
	nug_text(win, MX, 4, NUG_SYSTEM, fg, prompt, (int)strlen(prompt));

	max_rows = (wh - STATUS_H - SEARCH_H - 8) / ROW_H;
	if (max_rows < 1)
		max_rows = 1;
	for (i = 0; i < nmatch; i++) {
		int row = i - search_top;
		if (row < 0 || row >= max_rows)
			continue;
		y = SEARCH_H + 6 + row * ROW_H;
		if (i == sel_match)
			nug_fill(win, MX - 2, y - 1, ww - SB_W - 4, y + ROW_H - 2, NUG_GRAY);
		nug_text(win, MX, y, NUG_SYSTEM, fg, match_title[i],
			 (int)strlen(match_title[i]));
	}
	draw_scrollbar(win, nmatch > max_rows ? nmatch : max_rows);
	draw_status(win);
	nug_show();
}

static void draw_reader(void)
{
	int fw = fonts[cur_font].w;
	int fh = fonts[cur_font].h;
	int step = fh + LINE_GAP;
	int text_w = ww - SB_W - MX * 2;
	int text_h = wh - STATUS_H - MY * 2;
	int stride, r, i;

	recompute_grid();
	stride = ensure_page_bm(text_w + 2, text_h + 2);
	if (!stride || !page_bm)
		return;
	bm_clear(page_bm, stride, text_h + 2, 0);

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
				   art.style[idx], cur_font, 0);
		}
		if (wl->flags & LINE_HEADING) {
			int x;
			int uy = py + fh;
			for (x = 0; x < (int)wl->len * fw && x < text_w; x++)
				bm_set(page_bm, stride, x, uy, 1);
		}
	}
	if (dark_mode) {
		int nwords = stride * (text_h + 2);
		for (i = 0; i < nwords; i++)
			page_bm[i] ^= 0xffffu;
	}

	nug_fill(win, 0, 0, ww, wh, dark_mode ? NUG_BLACK : NUG_WHITE);
	nug_bits(win, MX, MY, text_w, text_h, page_bm, NUG_COPY);
	draw_scrollbar(win, lay.nlines);
	draw_status(win);
	nug_show();
}

static void draw_main(void)
{
	if (view_mode == VIEW_SEARCH)
		draw_search();
	else
		draw_reader();
}

static void rewrap_keep_pos(void)
{
	uint32_t off = art_loaded ? layout_offset_for_line(&lay, top_line) : 0;
	recompute_grid();
	if (art_loaded) {
		layout_wrap(&lay, &art, cols);
		top_line = layout_line_for_offset(&lay, off);
		if (top_line > lay.nlines - rows && lay.nlines > rows)
			top_line = lay.nlines - rows;
		if (top_line < 0)
			top_line = 0;
	}
}

/* ---- input ---- */

static void page_delta(int delta_lines)
{
	if (!art_loaded)
		return;
	top_line += delta_lines;
	if (top_line < 0)
		top_line = 0;
	if (lay.nlines <= rows)
		top_line = 0;
	else if (top_line > lay.nlines - rows)
		top_line = lay.nlines - rows;
	draw_main();
}

static uint32_t xy_to_offset(int x, int y)
{
	int fw = fonts[cur_font].w;
	int step = fonts[cur_font].h + LINE_GAP;
	int row, li, col;
	const struct wrap_line *wl;

	if (!art_loaded || lay.nlines == 0)
		return 0;
	row = (y - MY) / step;
	if (row < 0)
		row = 0;
	if (row >= rows)
		row = rows - 1;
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

static void handle_key_search(const char *k, int n)
{
	int i;
	if (n <= 0)
		return;
	if (k[0] == 27 && n >= 3 && k[1] == '[') {
		if (k[2] == 'A') { /* up */
			if (sel_match > 0)
				sel_match--;
			if (sel_match < search_top)
				search_top = sel_match;
			draw_main();
			return;
		}
		if (k[2] == 'B') { /* down */
			if (sel_match + 1 < nmatch)
				sel_match++;
			{
				int max_rows = (wh - STATUS_H - SEARCH_H - 8) / ROW_H;
				if (max_rows < 1)
					max_rows = 1;
				if (sel_match >= search_top + max_rows)
					search_top = sel_match - max_rows + 1;
			}
			draw_main();
			return;
		}
	}
	if (k[0] == '\r' || k[0] == '\n') {
		if (nmatch > 0 && sel_match < nmatch)
			open_entry(match_idx[sel_match], 1);
		draw_main();
		return;
	}
	if (k[0] == 8 || k[0] == 127) { /* backspace */
		if (query_len > 0) {
			query_len--;
			query[query_len] = '\0';
			refresh_matches();
		}
		draw_main();
		return;
	}
	for (i = 0; i < n; i++) {
		char c = k[i];
		if (c >= 32 && c < 127 && query_len < (int)sizeof(query) - 1) {
			query[query_len++] = c;
			query[query_len] = '\0';
		}
	}
	refresh_matches();
	draw_main();
}

static void handle_key_read(const char *k, int n)
{
	if (n <= 0)
		return;
	if (k[0] == 27 && n >= 3 && k[1] == '[') {
		if (k[2] == 'A') {
			page_delta(-1);
			return;
		}
		if (k[2] == 'B') {
			page_delta(1);
			return;
		}
		if (k[2] == 'C') {
			page_delta(rows);
			return;
		}
		if (k[2] == 'D') {
			page_delta(-rows);
			return;
		}
	}
	switch (k[0]) {
	case ' ':
	case 'j':
		page_delta(rows);
		break;
	case 'k':
	case 8:
		page_delta(-rows);
		break;
	case 'b':
	case 'B':
		go_back();
		draw_main();
		break;
	case 's':
	case 'S':
	case '/':
		go_home();
		draw_main();
		break;
	case 'd':
	case 'D':
		dark_mode = !dark_mode;
		draw_main();
		break;
	case '1':
	case '2':
	case '3':
	case '4':
		cur_font = k[0] - '1';
		rewrap_keep_pos();
		draw_main();
		break;
	default:
		break;
	}
}

static void on_click_search(int x, int y, int clicks)
{
	int max_rows = (wh - STATUS_H - SEARCH_H - 8) / ROW_H;
	int row;
	(void)x;
	if (max_rows < 1)
		max_rows = 1;
	if (y < SEARCH_H)
		return;
	row = (y - SEARCH_H - 6) / ROW_H + search_top;
	if (row >= 0 && row < nmatch) {
		sel_match = row;
		if (clicks >= 2) {
			open_entry(match_idx[sel_match], 1);
		}
		draw_main();
	}
}

static void on_click_read(int x, int y, int clicks)
{
	uint32_t off;
	int li;
	(void)clicks;
	if (x >= ww - SB_W) {
		int track_y0 = 2, track_y1 = wh - STATUS_H - 2;
		int track_h = track_y1 - track_y0;
		if (lay.nlines > rows && track_h > 0) {
			top_line = (int)((long)(y - track_y0) * (lay.nlines - rows) / track_h);
			if (top_line < 0)
				top_line = 0;
			if (top_line > lay.nlines - rows)
				top_line = lay.nlines - rows;
			draw_main();
		}
		return;
	}
	off = xy_to_offset(x, y);
	li = link_at_offset(off);
	if (li >= 0) {
		char tbuf[WIKI_TITLE_MAX];
		if (wiki_link_title(&art, li, tbuf, sizeof(tbuf)) >= 0)
			open_title(tbuf, 1);
		draw_main();
	}
}

static void try_open_default_corpus(void)
{
	static const char *paths[] = {
		"/root/nugwiki",
		"/tmp/nugwiki",
		NULL
	};
	int i;
	for (i = 0; paths[i]; i++) {
		if (try_open_pack(paths[i]) == 0) {
			clear_status();
			return;
		}
	}
	set_status("Open a Wiki corpus (File menu)");
}

/* Cycle known corpus locations */
static void menu_open(void)
{
	static const char *paths[] = {
		"/root/nugwiki",
		"/tmp/nugwiki",
		"/tmp/nugwiki_fixture",
		NULL
	};
	static int which;
	const char *p = paths[which];
	which++;
	if (!paths[which])
		which = 0;
	if (try_open_pack(p) == 0) {
		query_len = 0;
		query[0] = '\0';
		refresh_matches();
		set_status(p);
		view_mode = VIEW_SEARCH;
		nug_title(win, "NugWiki");
	} else {
		char msg[80];
		msg[0] = '\0';
		scat(msg, "Fail: ");
		scat(msg, p);
		set_status(msg);
	}
	draw_main();
}

static void setup_menus(void)
{
	int m_view;

	nug_item(NUG_FILE, "Open Wiki...", M_OPEN, 'O');
	nug_item(NUG_FILE, "Search", M_HOME, 'S');
	nug_item(NUG_FILE, "Back", M_BACK, 'B');
	nug_item(NUG_FILE, "-", 0, 0);

	m_view = nug_menu("View");
	nug_item(m_view, fonts[0].label, M_FONT0, 0);
	nug_item(m_view, fonts[1].label, M_FONT1, 0);
	nug_item(m_view, fonts[2].label, M_FONT2, 0);
	nug_item(m_view, fonts[3].label, M_FONT3, 0);
	nug_item(m_view, "-", 0, 0);
	nug_item(m_view, "Dark Mode", M_DARK, 'D');

	nug_about(
		"NugWiki\n"
		"\n"
		"Offline Wikipedia for Nugget Linux.\n"
		"Search titles, follow links, go Back."
	);
	nug_help("NugWiki",
		"NugWiki Help\n"
		"\n"
		"Put a packed corpus in /root/nugwiki\n"
		"(wiki.meta, titles.*, articles.*).\n"
		"\n"
		"Search:\n"
		"  Type a title prefix\n"
		"  Up/Down select, Return open\n"
		"  Double-click a result\n"
		"\n"
		"Reading:\n"
		"  Space / j   Next page\n"
		"  Backspace / k  Previous page\n"
		"  Click a link to follow\n"
		"  b / Cmd-B   Back\n"
		"  s / Cmd-S   Search\n"
		"  d           Dark mode\n"
		"  1-4         Font size"
	);
}

static void on_menu(int id)
{
	switch (id) {
	case M_OPEN:
		menu_open();
		break;
	case M_HOME:
		go_home();
		draw_main();
		break;
	case M_BACK:
		go_back();
		draw_main();
		break;
	case M_FONT0:
	case M_FONT1:
	case M_FONT2:
	case M_FONT3:
		cur_font = id - M_FONT0;
		rewrap_keep_pos();
		draw_main();
		break;
	case M_DARK:
		dark_mode = !dark_mode;
		draw_main();
		break;
	}
}

int main(void)
{
	struct nug_event e;

	if (nug_init() < 0)
		return 1;

	wiki_pack_init(&pack);
	wiki_article_init(&art);
	layout_init(&lay);
	query[0] = '\0';

	setup_menus();
	win = nug_window(ww, wh, NUG_GROW | NUG_REDRAWS, "NugWiki");
	if (win < 0)
		return 1;
	nug_min_size(win, 320, 180);

	try_open_default_corpus();
	recompute_grid();
	draw_main();

	while (nug_event(&e, -1) >= 0) {
		if (e.type == NUG_MENU) {
			on_menu(e.x);
			continue;
		}
		if (e.win != win && e.type != NUG_CLOSED)
			continue;
		switch (e.type) {
		case NUG_CLOSED:
			goto done;
		case NUG_SIZE:
			ww = e.x;
			wh = e.y;
			rewrap_keep_pos();
			draw_main();
			break;
		case NUG_EXPOSE:
			draw_main();
			break;
		case NUG_KEY:
			if (view_mode == VIEW_SEARCH)
				handle_key_search(e.key, e.n);
			else
				handle_key_read(e.key, e.n);
			break;
		case NUG_DOWN:
			if (view_mode == VIEW_SEARCH)
				on_click_search(e.x, e.y, e.clicks);
			else
				on_click_read(e.x, e.y, e.clicks);
			if (e.x >= ww - SB_W)
				sb_dragging = 1;
			break;
		case NUG_DRAG:
			if (sb_dragging && view_mode == VIEW_READ && art_loaded) {
				int track_y0 = 2, track_y1 = wh - STATUS_H - 2;
				int track_h = track_y1 - track_y0;
				if (lay.nlines > rows && track_h > 0) {
					top_line = (int)((long)(e.y - track_y0) *
							 (lay.nlines - rows) / track_h);
					if (top_line < 0)
						top_line = 0;
					if (top_line > lay.nlines - rows)
						top_line = lay.nlines - rows;
					draw_main();
				}
			}
			break;
		case NUG_UP:
			sb_dragging = 0;
			break;
		default:
			break;
		}
	}
done:
	wiki_article_free(&art);
	layout_free(&lay);
	wiki_pack_close(&pack);
	free(page_bm);
	return 0;
}
