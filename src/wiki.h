#ifndef NUGWIKI_WIKI_H
#define NUGWIKI_WIKI_H

#include <stdint.h>

#define WIKI_MAGIC0 'N'
#define WIKI_MAGIC1 'U'
#define WIKI_MAGIC2 'G'
#define WIKI_MAGIC3 'W'
#define WIKI_VERSION 1

#define WIKI_FLAG_DEFLATE 0x0001 /* reserved; v1 uses STORE only */

#define WIKI_IDX_REDIRECT 0x0001
#define WIKI_SHARD_NONE   0xFFFFu

#define WIKI_META_SIZE    64
#define WIKI_IDX_SIZE     20
#define WIKI_TITLE_MAX    180
#define WIKI_DEFAULT_MAX_ARTICLE 98304u /* 96 KiB */
#define WIKI_PATH_MAX     200
#define WIKI_MAX_LINKS    256
#define WIKI_HIST_MAX     32
#define WIKI_SEARCH_MAX   24
#define WIKI_SKIP_MAX     256
#define WIKI_SKIP_KEY     32

struct wiki_meta {
	uint16_t version;
	uint16_t flags;
	uint32_t n_entries;
	uint32_t n_articles;
	uint16_t n_shards;
	uint32_t max_article;
	uint32_t titles_dat_size;
};

struct wiki_idx {
	uint32_t title_off;
	uint16_t title_len;
	uint16_t flags;
	uint16_t shard;
	uint32_t offset;
	uint32_t length;
};

/* Compact link span: target title bytes live in link_titles[]. */
struct wiki_link {
	uint32_t start;
	uint32_t end;
	uint16_t title_off;
	uint16_t title_len;
};

struct wiki_article {
	char *text;
	unsigned char *style;
	uint32_t len;
	uint32_t cap;
	struct wiki_link *links;
	int nlinks;
	char *link_titles;
	uint32_t link_titles_len;
	uint32_t link_titles_cap;
	char title[WIKI_TITLE_MAX];
};

struct wiki_skip_entry {
	int32_t  idx;
	uint16_t full_len;
	uint8_t  key_len;
	char     key[WIKI_SKIP_KEY];
};

struct wiki_pack {
	char dir[WIKI_PATH_MAX];
	struct wiki_meta meta;
	int fd_idx;
	int fd_titles;
	int fd_shard;   /* lazily opened article shard (only one at a time) */
	int shard_open; /* which shard fd_shard refers to, or -1 */
	struct wiki_skip_entry *skip;
	int skip_n;
	int skip_built;
	char title_buf[WIKI_TITLE_MAX];
};

/* Style flags (parallel to text[]) */
#define STY_BOLD    0x01
#define STY_ITALIC  0x02
#define STY_HEADING 0x04
#define STY_LINK    0x10

#define CH_PARA '\n'

void wiki_pack_init(struct wiki_pack *p);
void wiki_pack_close(struct wiki_pack *p);
int wiki_pack_open(struct wiki_pack *p, const char *dir);

/* Case-insensitive MediaWiki-ish title compare ( '_' == ' ' ). */
int wiki_title_cmp(const char *a, int alen, const char *b, int blen);

/* Binary search: exact title match -> entry index, or -1. Follows redirects. */
int wiki_find_title(struct wiki_pack *p, const char *title, struct wiki_idx *out);

/* Lower-bound index for prefix (may equal n_entries). */
int wiki_prefix_lower(struct wiki_pack *p, const char *prefix);

/* Bulk prefix search: returns number of matching hits (0..max_hits). */
int wiki_search_prefix(struct wiki_pack *p, const char *prefix,
		       char titles[][WIKI_TITLE_MAX], int *entries, int max_hits);

int wiki_read_entry(struct wiki_pack *p, int index, struct wiki_idx *out);
int wiki_read_title(struct wiki_pack *p, const struct wiki_idx *e, char *buf, int buflen);

void wiki_article_init(struct wiki_article *a);
void wiki_article_free(struct wiki_article *a);

/* Load article for entry index (redirects already resolved by wiki_find_title). */
int wiki_load_article(struct wiki_pack *p, int entry_index, struct wiki_article *a);

/* Load article from an already-read non-redirect wiki_idx entry. */
int wiki_load_article_idx(struct wiki_pack *p, const struct wiki_idx *e, struct wiki_article *a);

/* Copy link target title into buf; returns length or -1. */
int wiki_link_title(const struct wiki_article *a, int link_index, char *buf, int buflen);

#endif
