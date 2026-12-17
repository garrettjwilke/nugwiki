#include "layout.h"

#include <stdlib.h>
#include <string.h>

void layout_init(struct article_layout *L)
{
	memset(L, 0, sizeof(*L));
}

void layout_free(struct article_layout *L)
{
	free(L->lines);
	memset(L, 0, sizeof(*L));
}

static int push_line(struct article_layout *L, uint32_t off, uint16_t len, uint8_t flags)
{
	if (L->nlines >= L->cap) {
		int ncap = L->cap ? L->cap * 2 : 256;
		struct wrap_line *nl = (struct wrap_line *)realloc(
			L->lines, sizeof(struct wrap_line) * (size_t)ncap);
		if (!nl)
			return -1;
		L->lines = nl;
		L->cap = ncap;
	}
	L->lines[L->nlines].off = off;
	L->lines[L->nlines].len = len;
	L->lines[L->nlines].flags = flags;
	L->lines[L->nlines].pad = 0;
	L->nlines++;
	return 0;
}

int layout_wrap(struct article_layout *L, const struct wiki_article *a, int cols)
{
	uint32_t p = 0;

	if (cols < 10)
		cols = 10;
	L->nlines = 0;
	L->cols = cols;
	if (!a || !a->text || a->len == 0)
		return 0;

	while (p < a->len) {
		char c = a->text[p];

		if (c == CH_PARA) {
			if (L->nlines > 0 && !(L->lines[L->nlines - 1].flags & LINE_BLANK)) {
				if (push_line(L, p, 0, LINE_BLANK) != 0)
					return -1;
			}
			p++;
			continue;
		}
		if (c == ' ') {
			p++;
			continue;
		}

		{
			uint8_t flags = 0;
			uint32_t start = p;
			uint32_t last_space = 0;
			int has_space = 0;
			int w = 0;

			if (a->style[start] & STY_HEADING)
				flags |= LINE_HEADING;
			if (a->style[start] & STY_LINK)
				flags |= LINE_LINK;

			while (p < a->len) {
				char ch = a->text[p];
				if (ch == CH_PARA)
					break;
				if (ch == ' ') {
					last_space = p;
					has_space = 1;
				}
				if (w >= cols) {
					if (has_space && last_space > start)
						p = last_space;
					break;
				}
				p++;
				w++;
			}

			{
				uint32_t end = p;
				while (end > start && a->text[end - 1] == ' ')
					end--;
				if (end > start) {
					if (push_line(L, start, (uint16_t)(end - start), flags) != 0)
						return -1;
				}
			}
			while (p < a->len && a->text[p] == ' ')
				p++;
		}
	}
	return 0;
}

int layout_line_for_offset(const struct article_layout *L, uint32_t off)
{
	int lo = 0, hi = L->nlines - 1, ans = 0;

	if (L->nlines <= 0)
		return 0;
	while (lo <= hi) {
		int mid = lo + (hi - lo) / 2;
		uint32_t s = L->lines[mid].off;
		uint32_t e = s + L->lines[mid].len;
		if (off < s)
			hi = mid - 1;
		else if (off >= e && L->lines[mid].len > 0)
			lo = mid + 1;
		else {
			ans = mid;
			break;
		}
		ans = mid;
	}
	if (ans < 0)
		ans = 0;
	if (ans >= L->nlines)
		ans = L->nlines - 1;
	return ans;
}

uint32_t layout_offset_for_line(const struct article_layout *L, int line_idx)
{
	if (!L || line_idx < 0 || line_idx >= L->nlines)
		return 0;
	return L->lines[line_idx].off;
}
