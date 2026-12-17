/* Host CLI: look up a title in a NugWiki corpus and print the article. */
#include "wiki.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
	struct wiki_pack pack;
	struct wiki_idx idx;
	struct wiki_article art;
	int ent, i;

	if (argc < 3) {
		fprintf(stderr, "usage: %s CORPUS_DIR Title\n", argv[0]);
		return 2;
	}
	wiki_pack_init(&pack);
	if (wiki_pack_open(&pack, argv[1]) != 0) {
		fprintf(stderr, "cannot open %s\n", argv[1]);
		return 1;
	}
	ent = wiki_find_title(&pack, argv[2], &idx);
	if (ent < 0) {
		fprintf(stderr, "not found: %s\n", argv[2]);
		wiki_pack_close(&pack);
		return 1;
	}
	wiki_article_init(&art);
	if (wiki_load_article(&pack, ent, &art) != 0) {
		fprintf(stderr, "load failed\n");
		wiki_pack_close(&pack);
		return 1;
	}
	printf("TITLE: %s\n", art.title);
	printf("LINKS: %d\n", art.nlinks);
	for (i = 0; i < art.nlinks && i < 20; i++) {
		char tbuf[WIKI_TITLE_MAX];
		wiki_link_title(&art, i, tbuf, sizeof(tbuf));
		printf("  [%d] %s\n", i, tbuf);
	}
	printf("---\n");
	fwrite(art.text, 1, art.len, stdout);
	printf("\n");
	wiki_article_free(&art);
	wiki_pack_close(&pack);
	return 0;
}
