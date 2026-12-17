#include "bookmarks.h"
#include "prefs.h"

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#define CFG_BM "/root/.config/nugwiki/bookmarks"

static void parse_buf(struct bookmarks *b, char *buf)
{
	char *p, *e;

	for (p = buf; *p && b->n < BM_MAX; p = (*e ? e + 1 : e)) {
		char *tab;
		int i;

		e = strchr(p, '\n');
		if (!e)
			e = p + strlen(p);
		else
			*e = '\0';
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

void bm_load(struct bookmarks *b)
{
	char buf[4096];
	int fd, n;

	memset(b, 0, sizeof(*b));
	if (!prefs_home_ok())
		return;
	fd = open(CFG_BM, O_RDONLY);
	if (fd < 0)
		return;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n < 0)
		n = 0;
	buf[n] = '\0';
	parse_buf(b, buf);
}

int bm_save(struct bookmarks *b)
{
	char buf[4096];
	int fd, i, l = 0, ok;

	if (!prefs_home_ok())
		return -1;
	prefs_cfg_dir();
	for (i = 0; i < b->n && l < (int)sizeof(buf) - 90; i++) {
		const char *t = b->item[i].title;
		int j;
		for (j = 0; t[j] && l < (int)sizeof(buf) - 3; j++)
			buf[l++] = t[j];
		buf[l++] = '\t';
		for (j = 0; t[j] && l < (int)sizeof(buf) - 2; j++)
			buf[l++] = t[j];
		buf[l++] = '\n';
	}
	fd = open(CFG_BM, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	ok = write(fd, buf, (size_t)l) == l;
	close(fd);
	return ok ? 0 : -1;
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
