#ifndef NUGWIKI_SESSION_H
#define NUGWIKI_SESSION_H

#include "wiki.h"

#define SESSION_TAB_MAX 8
#define SESSION_HIST_MAX 16

struct session_tab {
	int entry;
	unsigned int scroll_off;
	char title[WIKI_TITLE_MAX];
	int hist[SESSION_HIST_MAX];
	int nhist;
};

struct session_state {
	int ntabs;
	struct session_tab tab[SESSION_TAB_MAX];
	int split;
	int div_pct;   /* 20..80; left pane width percent */
	int focus;     /* 0 or 1 */
	int pane0;     /* tab index, or -1 */
	int pane1;     /* tab index, or -1 */
	int toc_open;  /* 0 or 1 */
	int toc_w;     /* saved TOC window width, or 0 for default */
	int toc_h;     /* saved TOC window height, or 0 for default */
};

void session_clear(struct session_state *s);
int session_load(struct session_state *s);
int session_save(const struct session_state *s);
void session_remove(void);

#endif
