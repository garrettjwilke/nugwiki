#ifndef NUGWIKI_PREFS_H
#define NUGWIKI_PREFS_H

#define SCROLL_LINES_MIN 1
#define SCROLL_LINES_MAX 24
#define SCROLL_LINES_DEF 8

#define START_TAB_SEARCH    0
#define START_TAB_BOOKMARKS 1

#define LINK_CLICK_SINGLE 0
#define LINK_CLICK_DOUBLE 1

struct nugwiki_prefs {
	int scroll_lines;
	int start_tab;   /* START_TAB_SEARCH or START_TAB_BOOKMARKS */
	int font;        /* 0..3 */
	int dark_mode;
	int link_click;  /* LINK_CLICK_SINGLE or LINK_CLICK_DOUBLE */
	int save_tabs;   /* 0/1: persist article tabs on quit */
};

void prefs_init(struct nugwiki_prefs *p);
void prefs_load(struct nugwiki_prefs *p);
int prefs_save(const struct nugwiki_prefs *p);
int prefs_home_ok(void);
void prefs_cfg_dir(void);

#endif
