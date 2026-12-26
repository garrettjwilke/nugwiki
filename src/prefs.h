#ifndef NUGWIKI_PREFS_H
#define NUGWIKI_PREFS_H

#define SCROLL_LINES_MIN 1
#define SCROLL_LINES_MAX 24
#define SCROLL_LINES_DEF 8

#define START_TAB_SEARCH    0
#define START_TAB_BOOKMARKS 1

#define LINK_CLICK_SINGLE 0
#define LINK_CLICK_DOUBLE 1

#define TOC_SIDE_LEFT  0
#define TOC_SIDE_RIGHT 1
#define TOC_W_MIN      56
#define TOC_W_MAX      320
#define TOC_W_DEF      136

#define PREFS_POS_AUTO (-32768)
#define ART_W_DEF 460
#define ART_H_DEF 290

struct nugwiki_prefs {
	int scroll_lines;
	int start_tab;   /* START_TAB_SEARCH or START_TAB_BOOKMARKS */
	int font;        /* 0..3 */
	int dark_mode;
	int link_click;  /* LINK_CLICK_SINGLE or LINK_CLICK_DOUBLE */
	int random_new_tab; /* 0: replace current tab, 1: open in new tab */
	int save_tabs;   /* 0/1: persist article tabs on quit */
	int toc_open;    /* 0/1: TOC sidebar expanded */
	int toc_side;    /* TOC_SIDE_LEFT or TOC_SIDE_RIGHT */
	int toc_w;       /* TOC sidebar width in pixels */
	int toc_tab;     /* 0: Contents, 1: Bookmarks */
	int art_x, art_y, art_w, art_h;
	int art_max;     /* 0/1: main window maximized */
	char body_font[32];
	char head_font[32];
};

void prefs_init(struct nugwiki_prefs *p);
void prefs_load(struct nugwiki_prefs *p);
int prefs_save(const struct nugwiki_prefs *p);
int prefs_home_ok(void);
void prefs_cfg_dir(void);
int prefs_cfg_file(char *out, int cap, const char *leaf);
int prefs_cfg_file_legacy(char *out, int cap, const char *leaf);

#endif
