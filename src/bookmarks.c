#include "bookmarks.h"
#include "prefs.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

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

void bm_load(struct bookmarks *b)
{
	char path[216];
	int fd, n;

	memset(b, 0, sizeof(*b));
	if (!prefs_home_ok())
		return;
	prefs_cfg_file(path, (int)sizeof(path), "bookmarks");
	fd = open(path, O_RDONLY);
	if (fd < 0) {
		prefs_cfg_file_legacy(path, (int)sizeof(path), "bookmarks");
		fd = open(path, O_RDONLY);
		if (fd < 0)
			return;
	}
	n = (int)read(fd, bm_buf, sizeof(bm_buf) - 1);
	close(fd);
	if (n < 0)
		n = 0;
	bm_buf[n] = '\0';
	parse_buf(b, bm_buf);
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

int bm_save(struct bookmarks *b)
{
	char path[216], tmp[224];
	int fd, l;

	if (!prefs_home_ok())
		return -1;
	prefs_cfg_dir();
	prefs_cfg_file(path, (int)sizeof(path), "bookmarks");
	prefs_cfg_file(tmp, (int)sizeof(tmp), "bookmarks.tmp");
	l = format_bm(b, bm_buf, (int)sizeof(bm_buf));
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	if (write_all(fd, bm_buf, l) < 0) {
		close(fd);
		unlink(tmp);
		return -1;
	}
	close(fd);
	if (rename(tmp, path) < 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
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
