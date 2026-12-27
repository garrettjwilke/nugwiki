#include "wiki.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef __m68k__
extern size_t crisp_scan_wiki_plain(const char *p, size_t n);
extern int    crisp_wiki_title_cmp(const char *a, int alen, const char *b, int blen);
#endif

static uint16_t rd_u16(const unsigned char *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd_u32(const unsigned char *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

#ifndef __m68k__
static int fold_ch(unsigned char c)
{
	if (c == '_')
		return ' ';
	if (c >= 'A' && c <= 'Z')
		return c + 32;
	return (int)c;
}
#endif

int wiki_title_cmp(const char *a, int alen, const char *b, int blen)
{
#ifdef __m68k__
	return crisp_wiki_title_cmp(a, alen, b, blen);
#else
	int i, n = alen < blen ? alen : blen;

	for (i = 0; i < n; i++) {
		int ca = fold_ch((unsigned char)a[i]);
		int cb = fold_ch((unsigned char)b[i]);
		if (ca != cb)
			return ca - cb;
	}
	return alen - blen;
#endif
}

static int title_prefix_cmp(const char *title, int tlen, const char *prefix, int plen)
{
	int n = tlen < plen ? tlen : plen;
	int c = wiki_title_cmp(title, n, prefix, n);
	if (c != 0)
		return c;
	if (tlen >= plen)
		return 0;
	return -1;
}

void wiki_pack_init(struct wiki_pack *p)
{
	memset(p, 0, sizeof(*p));
	p->fd_idx = -1;
	p->fd_titles = -1;
	p->fd_shard = -1;
	p->shard_open = -1;
}

void wiki_pack_close(struct wiki_pack *p)
{
	if (p->fd_idx >= 0) {
		close(p->fd_idx);
		p->fd_idx = -1;
	}
	if (p->fd_titles >= 0) {
		close(p->fd_titles);
		p->fd_titles = -1;
	}
	if (p->fd_shard >= 0) {
		close(p->fd_shard);
		p->fd_shard = -1;
	}
	free(p->skip);
	p->skip = NULL;
	p->skip_n = 0;
	p->skip_built = 0;
	p->shard_open = -1;
	memset(&p->meta, 0, sizeof(p->meta));
}

static int open_ro(const char *dir, const char *name)
{
	char path[WIKI_PATH_MAX + 32];
	int n = 0;

	while (dir[n] && n < WIKI_PATH_MAX - 1) {
		path[n] = dir[n];
		n++;
	}
	if (n > 0 && path[n - 1] != '/')
		path[n++] = '/';
	while (*name && n < (int)sizeof(path) - 1)
		path[n++] = *name++;
	path[n] = '\0';
	return open(path, O_RDONLY);
}

int wiki_pack_open(struct wiki_pack *p, const char *dir)
{
	unsigned char hdr[WIKI_META_SIZE];
	ssize_t n;
	int i;
	size_t dlen;

	wiki_pack_close(p);
	dlen = strlen(dir);
	if (dlen == 0 || dlen >= WIKI_PATH_MAX)
		return -1;
	memcpy(p->dir, dir, dlen + 1);

	{
		int fd = open_ro(dir, "wiki.meta");
		if (fd < 0)
			return -1;
		n = read(fd, hdr, WIKI_META_SIZE);
		close(fd);
		if (n != WIKI_META_SIZE)
			return -1;
	}
	if (hdr[0] != WIKI_MAGIC0 || hdr[1] != WIKI_MAGIC1 ||
	    hdr[2] != WIKI_MAGIC2 || hdr[3] != WIKI_MAGIC3)
		return -1;
	p->meta.version = rd_u16(hdr + 4);
	p->meta.flags = rd_u16(hdr + 6);
	p->meta.n_entries = rd_u32(hdr + 8);
	p->meta.n_articles = rd_u32(hdr + 12);
	p->meta.n_shards = rd_u16(hdr + 16);
	p->meta.max_article = rd_u32(hdr + 20);
	p->meta.titles_dat_size = rd_u32(hdr + 24);
	if (p->meta.version != WIKI_VERSION || p->meta.n_shards == 0)
		return -1;
	if (p->meta.flags & WIKI_FLAG_DEFLATE)
		return -1; /* v1 reader: STORE only */

	p->fd_idx = open_ro(dir, "titles.idx");
	p->fd_titles = open_ro(dir, "titles.dat");
	if (p->fd_idx < 0 || p->fd_titles < 0) {
		wiki_pack_close(p);
		return -1;
	}
	/* Article shards open on demand (one fd) — hundreds of shards must not
	 * all be held open on a 4 MB no-MMU system. */
	(void)i;
	return 0;
}

static int shard_fd(struct wiki_pack *p, int shard)
{
	char name[16];
	int d, f;

	if (shard < 0 || shard >= (int)p->meta.n_shards)
		return -1;
	if (p->shard_open == shard && p->fd_shard >= 0)
		return p->fd_shard;
	if (p->fd_shard >= 0) {
		close(p->fd_shard);
		p->fd_shard = -1;
		p->shard_open = -1;
	}
	/* Preferred: a/DDD/NN (100 files per dir, FAT32-friendly). */
	d = shard / 100;
	f = shard % 100;
	name[0] = 'a';
	name[1] = '/';
	name[2] = (char)('0' + (d / 100) % 10);
	name[3] = (char)('0' + (d / 10) % 10);
	name[4] = (char)('0' + d % 10);
	name[5] = '/';
	name[6] = (char)('0' + (f / 10) % 10);
	name[7] = (char)('0' + f % 10);
	name[8] = '\0';
	p->fd_shard = open_ro(p->dir, name);
	if (p->fd_shard < 0) {
		/* Legacy flat: articles.NNNN, then articles.NNN */
		name[0] = 'a';
		name[1] = 'r';
		name[2] = 't';
		name[3] = 'i';
		name[4] = 'c';
		name[5] = 'l';
		name[6] = 'e';
		name[7] = 's';
		name[8] = '.';
		name[9] = (char)('0' + (shard / 1000) % 10);
		name[10] = (char)('0' + (shard / 100) % 10);
		name[11] = (char)('0' + (shard / 10) % 10);
		name[12] = (char)('0' + shard % 10);
		name[13] = '\0';
		p->fd_shard = open_ro(p->dir, name);
		if (p->fd_shard < 0 && shard < 1000) {
			name[9] = (char)('0' + (shard / 100) % 10);
			name[10] = (char)('0' + (shard / 10) % 10);
			name[11] = (char)('0' + shard % 10);
			name[12] = '\0';
			p->fd_shard = open_ro(p->dir, name);
		}
	}
	if (p->fd_shard < 0)
		return -1;
	p->shard_open = shard;
	return p->fd_shard;
}

static void decode_idx(const unsigned char *buf, struct wiki_idx *out)
{
	out->title_off = rd_u32(buf + 0);
	out->title_len = rd_u16(buf + 4);
	out->flags = rd_u16(buf + 6);
	out->shard = rd_u16(buf + 8);
	out->offset = rd_u32(buf + 12);
	out->length = rd_u32(buf + 16);
}

int wiki_read_entry(struct wiki_pack *p, int index, struct wiki_idx *out)
{
	unsigned char buf[WIKI_IDX_SIZE];
	off_t off;
	ssize_t n;

	if (!p || index < 0 || (uint32_t)index >= p->meta.n_entries)
		return -1;
	off = (off_t)index * (off_t)WIKI_IDX_SIZE;
	if (lseek(p->fd_idx, off, SEEK_SET) != off)
		return -1;
	n = read(p->fd_idx, buf, WIKI_IDX_SIZE);
	if (n != WIKI_IDX_SIZE)
		return -1;
	decode_idx(buf, out);
	return 0;
}

static void skip_ensure(struct wiki_pack *p)
{
	uint32_t n;
	int count, i;

	if (!p || p->skip_built)
		return;
	p->skip_built = 1;
	n = p->meta.n_entries;
	if (n < 64)
		return;
	count = (n < (uint32_t)WIKI_SKIP_MAX) ? (int)n : WIKI_SKIP_MAX;
	p->skip = (struct wiki_skip_entry *)malloc((size_t)count * sizeof(struct wiki_skip_entry));
	if (!p->skip)
		return;
	for (i = 0; i < count; i++) {
		struct wiki_idx e;
		char tbuf[WIKI_SKIP_KEY + 1];
		int idx = (int)(((uint32_t)i * n) / (uint32_t)count);
		int klen;
		if (wiki_read_entry(p, idx, &e) != 0)
			break;
		klen = wiki_read_title(p, &e, tbuf, (int)sizeof(tbuf));
		if (klen < 0)
			break;
		p->skip[i].idx = (int32_t)idx;
		p->skip[i].full_len = e.title_len;
		p->skip[i].key_len = (uint8_t)klen;
		if (klen > 0)
			memcpy(p->skip[i].key, tbuf, (size_t)klen);
	}
	p->skip_n = i;
}

int wiki_read_title(struct wiki_pack *p, const struct wiki_idx *e, char *buf, int buflen)
{
	ssize_t n;
	int len;

	if (!e || buflen < 2)
		return -1;
	len = (int)e->title_len;
	if (len >= buflen)
		len = buflen - 1;
	if (len > 0) {
		if (lseek(p->fd_titles, (off_t)e->title_off, SEEK_SET) < 0)
			return -1;
		n = read(p->fd_titles, buf, (size_t)len);
		if (n != len)
			return -1;
	}
	buf[len] = '\0';
	return len;
}

static int entry_title_cmp(struct wiki_pack *p, int index, const char *key, int klen)
{
	struct wiki_idx e;
	char tbuf[WIKI_TITLE_MAX];
	int tlen;

	if (wiki_read_entry(p, index, &e) != 0)
		return 1;
	tlen = wiki_read_title(p, &e, tbuf, (int)sizeof(tbuf));
	if (tlen < 0)
		return 1;
	return wiki_title_cmp(tbuf, tlen, key, klen);
}

int wiki_prefix_lower(struct wiki_pack *p, const char *prefix)
{
	int lo = 0, hi = (int)p->meta.n_entries, mid, c;
	int plen = (int)strlen(prefix);
	struct wiki_idx e;
	char tbuf[WIKI_TITLE_MAX];
	int tlen;

	skip_ensure(p);
	if (p->skip && p->skip_n > 0) {
		int slo = 0, shi = p->skip_n;
		while (slo < shi) {
			int smid = slo + ((shi - slo) >> 1);
			const struct wiki_skip_entry *sk = &p->skip[smid];
			int slen = (int)sk->key_len;
			int m = slen < plen ? slen : plen;
			int sc = wiki_title_cmp(sk->key, m, prefix, m);
			if (sc < 0 || (sc == 0 && slen == (int)sk->full_len && slen < plen)) {
				lo = (int)sk->idx + 1;
				slo = smid + 1;
			} else if (sc > 0 || (sc == 0 && slen >= plen)) {
				hi = (int)sk->idx;
				shi = smid;
			} else {
				/* Ambiguous: key truncated at WIKI_SKIP_KEY < plen; keep safe bounds. */
				if (smid > 0)
					lo = (int)p->skip[smid - 1].idx;
				if (smid + 1 < p->skip_n)
					hi = (int)p->skip[smid + 1].idx;
				break;
			}
		}
	}

	while (lo < hi) {
		mid = lo + ((hi - lo) >> 1);
		if (wiki_read_entry(p, mid, &e) != 0)
			return (int)p->meta.n_entries;
		tlen = wiki_read_title(p, &e, tbuf, (int)sizeof(tbuf));
		if (tlen < 0)
			return (int)p->meta.n_entries;
		c = title_prefix_cmp(tbuf, tlen, prefix, plen);
		if (c < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo;
}

int wiki_search_prefix(struct wiki_pack *p, const char *prefix,
		       char titles[][WIKI_TITLE_MAX], int *entries, int max_hits)
{
	unsigned char ibuf[WIKI_SEARCH_MAX * WIKI_IDX_SIZE];
	struct wiki_idx idxs[WIKI_SEARCH_MAX];
	char tslab[4096];
	int lo, avail, plen, i, nhits = 0;
	uint32_t min_off = 0, max_end = 0;
	int use_slab = 0;
	off_t off;
	ssize_t n;

	if (!p || !prefix || !prefix[0] || max_hits <= 0)
		return 0;
	if (max_hits > WIKI_SEARCH_MAX)
		max_hits = WIKI_SEARCH_MAX;
	plen = (int)strlen(prefix);
	lo = wiki_prefix_lower(p, prefix);
	if (lo >= (int)p->meta.n_entries)
		return 0;

	avail = (int)p->meta.n_entries - lo;
	if (avail > max_hits)
		avail = max_hits;

	off = (off_t)lo * (off_t)WIKI_IDX_SIZE;
	if (lseek(p->fd_idx, off, SEEK_SET) != off)
		return 0;
	n = read(p->fd_idx, ibuf, (size_t)avail * WIKI_IDX_SIZE);
	if (n < WIKI_IDX_SIZE)
		return 0;
	avail = (int)(n / WIKI_IDX_SIZE);

	for (i = 0; i < avail; i++) {
		uint32_t e0, e1;
		decode_idx(ibuf + (size_t)i * WIKI_IDX_SIZE, &idxs[i]);
		e0 = idxs[i].title_off;
		e1 = e0 + (uint32_t)idxs[i].title_len;
		if (i == 0 || e0 < min_off)
			min_off = e0;
		if (i == 0 || e1 > max_end)
			max_end = e1;
	}

	if (max_end > min_off && (max_end - min_off) <= sizeof(tslab)) {
		if (lseek(p->fd_titles, (off_t)min_off, SEEK_SET) == (off_t)min_off) {
			ssize_t tn = read(p->fd_titles, tslab, (size_t)(max_end - min_off));
			if (tn == (ssize_t)(max_end - min_off))
				use_slab = 1;
		}
	}

	for (i = 0; i < avail; i++) {
		char tbuf[WIKI_TITLE_MAX];
		int tlen;
		if (use_slab) {
			tlen = (int)idxs[i].title_len;
			if (tlen >= WIKI_TITLE_MAX)
				tlen = WIKI_TITLE_MAX - 1;
			if (tlen > 0)
				memcpy(tbuf, tslab + (idxs[i].title_off - min_off), (size_t)tlen);
			tbuf[tlen] = '\0';
		} else {
			tlen = wiki_read_title(p, &idxs[i], tbuf, (int)sizeof(tbuf));
			if (tlen < 0)
				break;
		}
		if (tlen < plen || wiki_title_cmp(tbuf, plen, prefix, plen) != 0)
			break;
		memcpy(titles[nhits], tbuf, (size_t)tlen + 1);
		entries[nhits] = lo + i;
		nhits++;
	}
	return nhits;
}

int wiki_find_title(struct wiki_pack *p, const char *title, struct wiki_idx *out)
{
	int lo = 0, hi = (int)p->meta.n_entries - 1, hops = 0;
	int tlen = (int)strlen(title);
	int idx = -1;

	skip_ensure(p);
	if (p->skip && p->skip_n > 0) {
		int slo = 0, shi = p->skip_n - 1;
		while (slo <= shi) {
			int smid = slo + ((shi - slo) >> 1);
			const struct wiki_skip_entry *sk = &p->skip[smid];
			int slen = (int)sk->key_len;
			int m = slen < tlen ? slen : tlen;
			int sc = wiki_title_cmp(sk->key, m, title, m);
			if (sc == 0 && slen == (int)sk->full_len && slen == tlen) {
				idx = (int)sk->idx;
				break;
			}
			if (sc < 0 || (sc == 0 && slen == (int)sk->full_len && slen < tlen)) {
				lo = (int)sk->idx + 1;
				slo = smid + 1;
			} else if (sc > 0 || (sc == 0 && (int)sk->full_len > tlen)) {
				hi = (int)sk->idx - 1;
				shi = smid - 1;
			} else {
				if (smid > 0)
					lo = (int)p->skip[smid - 1].idx;
				if (smid + 1 < p->skip_n)
					hi = (int)p->skip[smid + 1].idx;
				break;
			}
		}
	}

	while (idx < 0 && lo <= hi) {
		int mid = lo + ((hi - lo) >> 1);
		int c = entry_title_cmp(p, mid, title, tlen);
		if (c == 0) {
			idx = mid;
			break;
		}
		if (c < 0)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	if (idx < 0)
		return -1;

	/* Follow redirects (cap hops). */
	while (hops < 8) {
		if (wiki_read_entry(p, idx, out) != 0)
			return -1;
		if (!(out->flags & WIKI_IDX_REDIRECT))
			return idx;
		if (out->offset >= p->meta.n_entries)
			return -1;
		idx = (int)out->offset;
		hops++;
	}
	return -1;
}

void wiki_article_init(struct wiki_article *a)
{
	memset(a, 0, sizeof(*a));
}

void wiki_article_free(struct wiki_article *a)
{
	free(a->text);
	free(a->style);
	free(a->links);
	free(a->link_titles);
	memset(a, 0, sizeof(*a));
}

int wiki_link_title(const struct wiki_article *a, int link_index, char *buf, int buflen)
{
	const struct wiki_link *L;
	int n;

	if (!a || link_index < 0 || link_index >= a->nlinks || buflen < 2)
		return -1;
	L = &a->links[link_index];
	n = (int)L->title_len;
	if (n >= buflen)
		n = buflen - 1;
	if (n > 0)
		memcpy(buf, a->link_titles + L->title_off, (size_t)n);
	buf[n] = '\0';
	return n;
}

static int art_ensure(struct wiki_article *a, uint32_t need)
{
	char *nt;
	unsigned char *ns;

	if (need <= a->cap)
		return 0;
	if (need < 4096)
		need = 4096;
	nt = (char *)realloc(a->text, need);
	ns = (unsigned char *)realloc(a->style, need);
	if (!nt || !ns) {
		free(nt);
		if (ns && ns != a->style)
			a->style = ns;
		if (nt)
			a->text = nt;
		return -1;
	}
	a->text = nt;
	a->style = ns;
	a->cap = need;
	return 0;
}

static int art_append(struct wiki_article *a, const char *src, uint32_t n, unsigned char sty)
{
	if (n == 0)
		return 0;
	if (art_ensure(a, a->len + n) != 0)
		return -1;
	memcpy(a->text + a->len, src, n);
	memset(a->style + a->len, sty, n);
	a->len += n;
	return 0;
}

static int add_link(struct wiki_article *a, uint32_t start, uint32_t end,
		    const char *title, uint16_t tlen)
{
	struct wiki_link *nl;
	uint32_t need;

	if (a->nlinks >= WIKI_MAX_LINKS)
		return 0;
	need = a->link_titles_len + tlen;
	if (need > a->link_titles_cap) {
		uint32_t ncap = a->link_titles_cap ? a->link_titles_cap * 2 : 1024;
		char *nt;
		while (ncap < need)
			ncap *= 2;
		nt = (char *)realloc(a->link_titles, ncap);
		if (!nt)
			return -1;
		a->link_titles = nt;
		a->link_titles_cap = ncap;
	}
	if ((a->nlinks & 15) == 0) {
		nl = (struct wiki_link *)realloc(
			a->links, sizeof(struct wiki_link) * (size_t)(a->nlinks + 16));
		if (!nl)
			return -1;
		a->links = nl;
	}
	a->links[a->nlinks].start = start;
	a->links[a->nlinks].end = end;
	a->links[a->nlinks].title_off = (uint16_t)a->link_titles_len;
	a->links[a->nlinks].title_len = tlen;
	if (tlen)
		memcpy(a->link_titles + a->link_titles_len, title, tlen);
	a->link_titles_len += tlen;
	a->nlinks++;
	return 0;
}

/* Parse STORE payload into display text + link spans (bulk copies). */
static int parse_payload(struct wiki_article *a, const char *raw, uint32_t raw_len)
{
	uint32_t i = 0;

	a->len = 0;
	a->nlinks = 0;
	a->link_titles_len = 0;
	if (art_ensure(a, raw_len + 64) != 0)
		return -1;

	while (i < raw_len) {
		if (raw[i] == '\x01') {
			uint32_t start = ++i;
			while (i < raw_len && raw[i] != '\n')
				i++;
			if (art_append(a, raw + start, i - start, STY_HEADING | STY_BOLD) != 0)
				return -1;
			if (i < raw_len && raw[i] == '\n') {
				if (art_append(a, "\n", 1, 0) != 0)
					return -1;
				i++;
			}
			continue;
		}
		if (raw[i] == '[' && i + 1 < raw_len && raw[i + 1] == '[') {
			uint32_t j = i + 2, pipe = 0, start;
			const char *target;
			const char *label;
			uint16_t tlen = 0, llen = 0;

			while (j + 1 < raw_len && !(raw[j] == ']' && raw[j + 1] == ']')) {
				if (raw[j] == '|' && !pipe)
					pipe = j;
				j++;
			}
			if (j + 1 >= raw_len) {
				if (art_append(a, raw + i, 1, 0) != 0)
					return -1;
				i++;
				continue;
			}
			if (pipe) {
				target = raw + i + 2;
				tlen = (uint16_t)(pipe - (i + 2));
				label = raw + pipe + 1;
				llen = (uint16_t)(j - (pipe + 1));
			} else {
				target = raw + i + 2;
				tlen = (uint16_t)(j - (i + 2));
				label = target;
				llen = tlen;
			}
			if (tlen >= WIKI_TITLE_MAX)
				tlen = WIKI_TITLE_MAX - 1;
			if (llen >= WIKI_TITLE_MAX)
				llen = WIKI_TITLE_MAX - 1;
			start = a->len;
			if (llen > 0 && art_append(a, label, llen, STY_LINK) != 0)
				return -1;
			if (llen > 0 && add_link(a, start, a->len, target, tlen) != 0)
				return -1;
			i = j + 2;
			continue;
		}
		/* Run of plain text until special */
		{
			uint32_t start = i;
#ifdef __m68k__
			i += (uint32_t)crisp_scan_wiki_plain(raw + i, (size_t)(raw_len - i));
#else
			while (i < raw_len && raw[i] != '\x01' &&
			       !(raw[i] == '[' && i + 1 < raw_len && raw[i + 1] == '['))
				i++;
#endif
			if (art_append(a, raw + start, i - start, 0) != 0)
				return -1;
		}
	}
	return 0;
}

int wiki_load_article_idx(struct wiki_pack *p, const struct wiki_idx *e, struct wiki_article *a)
{
	char *raw;
	ssize_t n;
	int fd;
	uint32_t len;

	if (!p || !e || !a)
		return -1;
	if (e->flags & WIKI_IDX_REDIRECT)
		return -1;
	if (e->shard == WIKI_SHARD_NONE || e->shard >= p->meta.n_shards)
		return -1;
	len = e->length;
	if (len == 0 || len > p->meta.max_article)
		return -1;
	if (wiki_read_title(p, e, a->title, WIKI_TITLE_MAX) < 0)
		return -1;

	fd = shard_fd(p, (int)e->shard);
	if (fd < 0)
		return -1;

	raw = (char *)malloc(len + 1);
	if (!raw)
		return -1;
	if (lseek(fd, (off_t)e->offset, SEEK_SET) < 0) {
		free(raw);
		return -1;
	}
	n = read(fd, raw, len);
	if (n != (ssize_t)len) {
		free(raw);
		return -1;
	}
	raw[len] = '\0';
	if (parse_payload(a, raw, len) != 0) {
		free(raw);
		return -1;
	}
	free(raw);
	return 0;
}

int wiki_load_article(struct wiki_pack *p, int entry_index, struct wiki_article *a)
{
	struct wiki_idx e;

	if (wiki_read_entry(p, entry_index, &e) != 0)
		return -1;
	return wiki_load_article_idx(p, &e, a);
}
