#ifndef NUGWIKI_LAYOUT_H
#define NUGWIKI_LAYOUT_H

#include "wiki.h"
#include <stdint.h>

#define LINE_HEADING 0x01
#define LINE_BLANK   0x08
#define LINE_LINK    0x10

struct wrap_line {
	uint32_t off;
	uint16_t len;
	uint8_t flags;
	uint8_t pad;
};

struct article_layout {
	struct wrap_line *lines;
	int nlines;
	int cap;
	int cols;
};

void layout_init(struct article_layout *L);
void layout_free(struct article_layout *L);
int layout_wrap(struct article_layout *L, const struct wiki_article *a, int cols);
int layout_line_for_offset(const struct article_layout *L, uint32_t off);
uint32_t layout_offset_for_line(const struct article_layout *L, int line_idx);

#endif
