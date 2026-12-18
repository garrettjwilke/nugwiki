#include "prefs.h"

#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CFG_ROOT  "/root/.config"
#define CFG_DIR   "/root/.config/nugwiki"
#define CFG_PREFS "/root/.config/nugwiki/prefs"

int prefs_home_ok(void)
{
	struct stat sr, sh;

	return stat("/", &sr) == 0 && stat("/root", &sh) == 0 &&
	       sr.st_dev != sh.st_dev && access("/root", W_OK) == 0;
}

void prefs_cfg_dir(void)
{
	if (!prefs_home_ok())
		return;
	mkdir(CFG_ROOT, 0755);
	mkdir(CFG_DIR, 0755);
}

void prefs_init(struct nugwiki_prefs *p)
{
	p->scroll_lines = SCROLL_LINES_DEF;
	p->start_tab = START_TAB_SEARCH;
	p->font = 1;
	p->dark_mode = 0;
	p->link_click = LINK_CLICK_SINGLE;
}

static void clamp(struct nugwiki_prefs *p)
{
	if (p->scroll_lines < SCROLL_LINES_MIN)
		p->scroll_lines = SCROLL_LINES_MIN;
	if (p->scroll_lines > SCROLL_LINES_MAX)
		p->scroll_lines = SCROLL_LINES_MAX;
	if (p->start_tab != START_TAB_BOOKMARKS)
		p->start_tab = START_TAB_SEARCH;
	if (p->font < 0 || p->font > 3)
		p->font = 1;
	p->dark_mode = p->dark_mode ? 1 : 0;
	if (p->link_click != LINK_CLICK_DOUBLE)
		p->link_click = LINK_CLICK_SINGLE;
}

static int parse_int(const char *s)
{
	int v = 0, neg = 0;
	if (*s == '-') {
		neg = 1;
		s++;
	}
	while (*s >= '0' && *s <= '9') {
		v = v * 10 + (*s - '0');
		s++;
	}
	return neg ? -v : v;
}

void prefs_load(struct nugwiki_prefs *p)
{
	char buf[512], *line, *e;
	int fd, n;

	prefs_init(p);
	if (!prefs_home_ok())
		return;
	fd = open(CFG_PREFS, O_RDONLY);
	if (fd < 0)
		return;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n < 0)
		n = 0;
	buf[n] = '\0';
	for (line = buf; *line; line = (*e ? e + 1 : e)) {
		e = strchr(line, '\n');
		if (e)
			*e = '\0';
		else
			e = line + strlen(line);
		if (strncmp(line, "scroll_lines=", 13) == 0)
			p->scroll_lines = parse_int(line + 13);
		else if (strncmp(line, "start_tab=", 10) == 0)
			p->start_tab = parse_int(line + 10);
		else if (strncmp(line, "font=", 5) == 0)
			p->font = parse_int(line + 5);
		else if (strncmp(line, "dark_mode=", 10) == 0)
			p->dark_mode = parse_int(line + 10);
		else if (strncmp(line, "link_click=", 11) == 0)
			p->link_click = parse_int(line + 11);
	}
	clamp(p);
}

static char *append_kv(char *dst, char *end, const char *key, int val)
{
	const char *k;
	char tmp[16];
	int n = 0, i;

	for (k = key; *k && dst < end - 1; k++)
		*dst++ = *k;
	if (val == 0) {
		tmp[n++] = '0';
	} else {
		int v = val < 0 ? -val : val;
		if (val < 0)
			tmp[n++] = '-';
		{
			char dig[12];
			int d = 0;
			while (v > 0 && d < 11) {
				dig[d++] = (char)('0' + (v % 10));
				v /= 10;
			}
			while (d > 0)
				tmp[n++] = dig[--d];
		}
	}
	for (i = 0; i < n && dst < end - 1; i++)
		*dst++ = tmp[i];
	if (dst < end - 1)
		*dst++ = '\n';
	*dst = '\0';
	return dst;
}

int prefs_save(const struct nugwiki_prefs *p)
{
	char buf[256];
	char *w;
	int fd, n, ok;
	struct nugwiki_prefs c = *p;

	if (!prefs_home_ok())
		return -1;
	prefs_cfg_dir();
	clamp(&c);
	w = buf;
	w = append_kv(w, buf + sizeof(buf), "scroll_lines=", c.scroll_lines);
	w = append_kv(w, buf + sizeof(buf), "start_tab=", c.start_tab);
	w = append_kv(w, buf + sizeof(buf), "font=", c.font);
	w = append_kv(w, buf + sizeof(buf), "dark_mode=", c.dark_mode);
	w = append_kv(w, buf + sizeof(buf), "link_click=", c.link_click);
	n = (int)(w - buf);
	fd = open(CFG_PREFS, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	ok = write(fd, buf, (size_t)n) == n;
	close(fd);
	return ok ? 0 : -1;
}
