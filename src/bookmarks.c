#include "bookmarks.h"
#include "prefs.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "nugapp.h"

#define CFG_BM    "/root/.config/nugwiki/bookmarks"
#define CFG_TMP   "/root/.config/nugwiki/bookmarks.tmp"
#define BM_TMP    "/tmp/.nugwiki-bm"
#define BM_HFS    "@0:NugPrefs:nugwiki Bookmarks"

/* Large shared I/O buffer kept in BSS, not on the app's small stack. */
static char bm_buf[4096];

static void parse_buf(struct bookmarks *b, char *buf)
{
	char *p, *e, *next;

	for (p = buf; *p && b->n < BM_MAX; p = next) {
		char *tab;
		int i;

		e = strchr(p, '\n');
		if (e) {
			*e = '\0';
			next = e + 1;
		} else {
			next = p + strlen(p);
		}
		if (!p[0] || p[0] == '#')
			continue;
		/* title\ttitle  or just title */
		tab = strchr(p, '\t');
		if (tab)
			*tab = '\0';
		for (i = 0; i < 79 && p[i]; i++)
			b->item[b->n].title[i] = p[i];
		b->item[b->n].title[i] = '\0';
		if (b->item[b->n].title[0])
			b->n++;
	}
}

static void load_hfs(struct bookmarks *b)
{
	char *buf = bm_buf;
	int fd, n = 0;

	unlink(BM_TMP);
	if (nug_disk("c\t" BM_HFS "\t" BM_TMP, NULL, NULL) < 0)
		return;
	fd = open(BM_TMP, O_RDONLY);
	if (fd >= 0) {
		n = (int)read(fd, buf, sizeof(bm_buf) - 1);
		close(fd);
	}
	unlink(BM_TMP);
	if (n < 0)
		n = 0;
	buf[n] = '\0';
	parse_buf(b, buf);
}

void bm_load(struct bookmarks *b)
{
	char *buf = bm_buf;
	int fd, n;

	memset(b, 0, sizeof(*b));
	if (prefs_home_ok()) {
		fd = open(CFG_BM, O_RDONLY);
		if (fd >= 0) {
			n = (int)read(fd, buf, sizeof(bm_buf) - 1);
			close(fd);
			if (n < 0)
				n = 0;
			buf[n] = '\0';
			parse_buf(b, buf);
			return;
		}
		load_hfs(b);
		if (b->n > 0)
			bm_save(b);
		return;
	}
	load_hfs(b);
}

static int write_all(int fd, const char *buf, int n)
{
	int off = 0, w;

	while (off < n) {
		w = (int)write(fd, buf + off, (size_t)(n - off));
		if (w <= 0)
			return -1;
		off += w;
	}
	return 0;
}

static int format_bm(struct bookmarks *b, char *buf, int bufsz)
{
	int i, l = 0;

	for (i = 0; i < b->n && l < bufsz - 90; i++) {
		const char *t = b->item[i].title;
		int j;
		for (j = 0; t[j] && l < bufsz - 3; j++)
			buf[l++] = t[j];
		buf[l++] = '\t';
		for (j = 0; t[j] && l < bufsz - 2; j++)
			buf[l++] = t[j];
		buf[l++] = '\n';
	}
	return l;
}

static int save_linux(struct bookmarks *b)
{
	char *buf = bm_buf;
	int fd, l;

	prefs_cfg_dir();
	l = format_bm(b, buf, (int)sizeof(bm_buf));
	fd = open(CFG_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	if (write_all(fd, buf, l) < 0) {
		close(fd);
		unlink(CFG_TMP);
		return -1;
	}
	/* Bookmarks are rare; fsync is fine. Never call sync(). */
	fsync(fd);
	close(fd);
	if (rename(CFG_TMP, CFG_BM) < 0) {
		unlink(CFG_TMP);
		return -1;
	}
	return 0;
}

static int save_hfs(struct bookmarks *b)
{
	char *buf = bm_buf;
	int fd, l;

	l = format_bm(b, buf, (int)sizeof(bm_buf));
	fd = open(BM_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		return -1;
	if (write_all(fd, buf, l) < 0) {
		close(fd);
		unlink(BM_TMP);
		return -1;
	}
	close(fd);
	nug_disk("k\t@0:NugPrefs", NULL, NULL);
	nug_disk("x\t" BM_HFS, NULL, NULL);
	if (nug_disk("c\t" BM_TMP "\t" BM_HFS, NULL, NULL) < 0) {
		unlink(BM_TMP);
		return -1;
	}
	nug_disk("f\t@0", NULL, NULL);
	unlink(BM_TMP);
	return 0;
}

int bm_save(struct bookmarks *b)
{
	if (prefs_home_ok())
		return save_linux(b);
	return save_hfs(b);
}

int bm_add(struct bookmarks *b, const char *title)
{
	int i;

	if (!title || !title[0])
		return -2;
	for (i = 0; i < b->n; i++) {
		if (strcmp(b->item[i].title, title) == 0)
			return -4;
	}
	if (b->n >= BM_MAX)
		return -1;
	for (i = 0; i < 79 && title[i]; i++)
		b->item[b->n].title[i] = title[i];
	b->item[b->n].title[i] = '\0';
	b->n++;
	return bm_save(b) == 0 ? 0 : -5;
}

int bm_del(struct bookmarks *b, int i)
{
	if (i < 0 || i >= b->n)
		return -1;
	memmove(&b->item[i], &b->item[i + 1],
		(size_t)(b->n - i - 1) * sizeof(b->item[0]));
	b->n--;
	return bm_save(b);
}
