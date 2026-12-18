/*
 * Host-side NugWiki core tests (pack reader + layout).
 * Usage: test_core /path/to/corpus
 */
#include "wiki.h"
#include "layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* snprintf */

static int fails;

static void expect(int cond, const char *msg)
{
	if (!cond) {
		fprintf(stderr, "FAIL: %s\n", msg);
		fails++;
	}
}

int main(int argc, char **argv)
{
	struct wiki_pack pack;
	struct wiki_idx idx;
	struct wiki_article art;
	struct article_layout lay;
	int i, n;
	char title[WIKI_TITLE_MAX];

	if (argc < 2) {
		fprintf(stderr, "usage: %s CORPUS_DIR\n", argv[0]);
		return 2;
	}

	wiki_pack_init(&pack);
	expect(wiki_pack_open(&pack, argv[1]) == 0, "open pack");
	expect(pack.meta.n_entries > 0, "entries > 0");
	expect(pack.meta.n_shards >= 1, "shards >= 1");

	/* Nested a/DDD/NN layout (or legacy flat still loadable). */
	{
		char path[256];
		FILE *fp;
		snprintf(path, sizeof(path), "%s/a/000/00", argv[1]);
		fp = fopen(path, "rb");
		if (fp) {
			fclose(fp);
			expect(1, "nested shard a/000/00 present");
		} else {
			snprintf(path, sizeof(path), "%s/articles.0000", argv[1]);
			fp = fopen(path, "rb");
			expect(fp != NULL, "legacy or nested shard present");
			if (fp)
				fclose(fp);
		}
	}

	n = wiki_find_title(&pack, "Alpha", &idx);
	expect(n >= 0, "find Alpha");
	expect(!(idx.flags & WIKI_IDX_REDIRECT), "Alpha not redirect");

	wiki_article_init(&art);
	expect(wiki_load_article(&pack, n, &art) == 0, "load Alpha");
	expect(strstr(art.text, "first letter") != NULL, "Alpha body");
	expect(art.nlinks >= 1, "Alpha has links");

	layout_init(&lay);
	expect(layout_wrap(&lay, &art, 40) == 0, "wrap Alpha");
	expect(lay.nlines > 0, "wrapped lines");

	/* Redirect Gamma -> Alpha */
	{
		int g = wiki_find_title(&pack, "Gamma", &idx);
		expect(g >= 0, "find Gamma via redirect");
		wiki_read_title(&pack, &idx, title, sizeof(title));
		/* After redirect follow, entry is Alpha's body */
		expect(wiki_load_article(&pack, g, &art) == 0, "load via Gamma");
		expect(strstr(art.text, "first letter") != NULL, "Gamma->Alpha body");
	}

	/* Eta -> Alpha must survive dangling redirects earlier in the index */
	{
		int e = wiki_find_title(&pack, "Eta", &idx);
		expect(e >= 0, "find Eta via redirect");
		expect(wiki_load_article(&pack, e, &art) == 0, "load via Eta");
		expect(strstr(art.text, "first letter") != NULL, "Eta->Alpha body");
		expect(wiki_find_title(&pack, "Aardvark", &idx) < 0, "dangling Aardvark dropped");
		expect(wiki_find_title(&pack, "Banana", &idx) < 0, "dangling Banana dropped");
	}

	/* Prefix search */
	{
		int lo = wiki_prefix_lower(&pack, "Be");
		int found = 0;
		for (i = lo; i < (int)pack.meta.n_entries && i < lo + 10; i++) {
			wiki_read_entry(&pack, i, &idx);
			wiki_read_title(&pack, &idx, title, sizeof(title));
			if (strncmp(title, "Be", 2) == 0 || strncmp(title, "be", 2) == 0 ||
			    (title[0] == 'B' && title[1] == 'e'))
				found = 1;
		}
		expect(found, "prefix Be finds Beta");
	}

	/* Verify strict ascending sort order across the whole index */
	{
		char prev[WIKI_TITLE_MAX];
		int prev_len = 0;
		for (i = 0; i < (int)pack.meta.n_entries; i++) {
			int tlen;
			expect(wiki_read_entry(&pack, i, &idx) == 0, "read entry in order");
			tlen = wiki_read_title(&pack, &idx, title, sizeof(title));
			expect(tlen > 0, "non-empty title");
			if (i > 0) {
				expect(wiki_title_cmp(prev, prev_len, title, tlen) < 0,
				       "titles.idx strictly sorted");
			}
			memcpy(prev, title, (size_t)tlen + 1);
			prev_len = tlen;
		}
	}

	/* Diacritic title Arigatō -> ASCII Arigato must be findable via binary search */
	{
		int a = wiki_find_title(&pack, "Arigato", &idx);
		expect(a >= 0, "find Arigato");
		expect(wiki_load_article(&pack, a, &art) == 0, "load Arigato");
		expect(strstr(art.text, "macron") != NULL, "Arigato body");
	}

	/* Self-closing <ref /> inside {{Infobox}} must not eat article body */
	{
		int ny = wiki_find_title(&pack, "New York (state)", &idx);
		expect(ny >= 0, "find New York (state)");
		expect(wiki_load_article(&pack, ny, &art) == 0, "load New York (state)");
		expect(strstr(art.text, "Northeastern United States") != NULL, "New York (state) body");
	}

	expect(wiki_find_title(&pack, "NoSuchArticleXYZ", &idx) < 0, "missing title");

	layout_free(&lay);
	wiki_article_free(&art);
	wiki_pack_close(&pack);

	if (fails) {
		fprintf(stderr, "%d failure(s)\n", fails);
		return 1;
	}
	printf("ok\n");
	return 0;
}
