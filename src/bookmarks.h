#ifndef NUGWIKI_BOOKMARKS_H
#define NUGWIKI_BOOKMARKS_H

#define BM_MAX 40

struct bm_item {
	char title[80]; /* article title (lookup key) */
};

struct bookmarks {
	struct bm_item item[BM_MAX];
	int n;
};

void bm_load(struct bookmarks *b);
int bm_save(struct bookmarks *b);
int bm_add(struct bookmarks *b, const char *title); /* 0 ok */
int bm_del(struct bookmarks *b, int i);

#endif
