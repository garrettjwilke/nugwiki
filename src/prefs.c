#include "prefs.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "nugapp.h"

#define CFG_ROOT   "/root/.config"
#define CFG_DIR    "/root/.config/nugwiki"
#define CFG_PREFS  "/root/.config/nugwiki/prefs"
#define CFG_TMP    "/root/.config/nugwiki/prefs.tmp"
#define PREFS_TMP  "/tmp/.nugwiki-prefs"
#define PREFS_HFS  "@0:NugPrefs:nugwiki Prefs"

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
	p->random_new_tab = 0;
	p->save_tabs = 0;
	p->toc_open = 0;
	p->toc_side = TOC_SIDE_LEFT;
	p->toc_w = TOC_W_DEF;
	p->art_x = PREFS_POS_AUTO;
	p->art_y = PREFS_POS_AUTO;
	p->art_w = ART_W_DEF;
	p->art_h = ART_H_DEF;
	p->art_max = 0;
}

static void clamp_pos(int *v)
{
	if (*v != PREFS_POS_AUTO && (*v < -32 || *v > 720))
		*v = PREFS_POS_AUTO;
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
	p->random_new_tab = p->random_new_tab ? 1 : 0;
	p->save_tabs = p->save_tabs ? 1 : 0;
	p->toc_open = p->toc_open ? 1 : 0;
	if (p->toc_side != TOC_SIDE_RIGHT)
		p->toc_side = TOC_SIDE_LEFT;
	if (p->toc_w < TOC_W_MIN || p->toc_w > TOC_W_MAX)
		p->toc_w = TOC_W_DEF;
	clamp_pos(&p->art_x);
	clamp_pos(&p->art_y);
	if (p->art_w < 320 || p->art_w > 720)
		p->art_w = ART_W_DEF;
	if (p->art_h < 180 || p->art_h > 480)
		p->art_h = ART_H_DEF;
	p->art_max = p->art_max ? 1 : 0;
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

static void parse_buf(struct nugwiki_prefs *p, char *buf)
{
	char *line, *e, *next;

	for (line = buf; *line; line = next) {
		e = strchr(line, '\n');
		if (e) {
			*e = '\0';
			next = e + 1;
		} else {
			next = line + strlen(line);
		}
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
		else if (strncmp(line, "random_new_tab=", 15) == 0)
			p->random_new_tab = parse_int(line + 15);
		else if (strncmp(line, "save_tabs=", 10) == 0)
			p->save_tabs = parse_int(line + 10);
		else if (strncmp(line, "toc_open=", 9) == 0)
			p->toc_open = parse_int(line + 9);
		else if (strncmp(line, "toc_side=", 9) == 0)
			p->toc_side = parse_int(line + 9);
		else if (strncmp(line, "toc_w=", 6) == 0)
			p->toc_w = parse_int(line + 6);
		else if (strncmp(line, "art_x=", 6) == 0)
			p->art_x = parse_int(line + 6);
		else if (strncmp(line, "art_y=", 6) == 0)
			p->art_y = parse_int(line + 6);
		else if (strncmp(line, "art_w=", 6) == 0)
			p->art_w = parse_int(line + 6);
		else if (strncmp(line, "art_h=", 6) == 0)
			p->art_h = parse_int(line + 6);
		else if (strncmp(line, "art_max=", 8) == 0)
			p->art_max = parse_int(line + 8);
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

static int format_prefs(const struct nugwiki_prefs *p, char *buf, int bufsz)
{
	char *w;
	struct nugwiki_prefs c = *p;

	clamp(&c);
	w = buf;
	w = append_kv(w, buf + bufsz, "scroll_lines=", c.scroll_lines);
	w = append_kv(w, buf + bufsz, "start_tab=", c.start_tab);
	w = append_kv(w, buf + bufsz, "font=", c.font);
	w = append_kv(w, buf + bufsz, "dark_mode=", c.dark_mode);
	w = append_kv(w, buf + bufsz, "link_click=", c.link_click);
	w = append_kv(w, buf + bufsz, "random_new_tab=", c.random_new_tab);
	w = append_kv(w, buf + bufsz, "save_tabs=", c.save_tabs);
	w = append_kv(w, buf + bufsz, "toc_open=", c.toc_open);
	w = append_kv(w, buf + bufsz, "toc_side=", c.toc_side);
	w = append_kv(w, buf + bufsz, "toc_w=", c.toc_w);
	if (c.art_x != PREFS_POS_AUTO && c.art_y != PREFS_POS_AUTO) {
		w = append_kv(w, buf + bufsz, "art_x=", c.art_x);
		w = append_kv(w, buf + bufsz, "art_y=", c.art_y);
	}
	w = append_kv(w, buf + bufsz, "art_w=", c.art_w);
	w = append_kv(w, buf + bufsz, "art_h=", c.art_h);
	w = append_kv(w, buf + bufsz, "art_max=", c.art_max);
	return (int)(w - buf);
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

/* Write prefs. durable=1 does fsync (Settings / quit only — never on a hot path). */
static int save_linux(const char *buf, int n, int durable)
{
	int fd;

	prefs_cfg_dir();
	fd = open(CFG_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	if (write_all(fd, buf, n) < 0) {
		close(fd);
		unlink(CFG_TMP);
		return -1;
	}
	if (durable)
		fsync(fd);
	close(fd);
	if (rename(CFG_TMP, CFG_PREFS) < 0) {
		unlink(CFG_TMP);
		return -1;
	}
	return 0;
}

static int save_hfs(const char *buf, int n)
{
	int fd;

	fd = open(PREFS_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		return -1;
	if (write_all(fd, buf, n) < 0) {
		close(fd);
		unlink(PREFS_TMP);
		return -1;
	}
	close(fd);
	nug_disk("k\t@0:NugPrefs", NULL, NULL);
	nug_disk("x\t" PREFS_HFS, NULL, NULL);
	if (nug_disk("c\t" PREFS_TMP "\t" PREFS_HFS, NULL, NULL) < 0) {
		unlink(PREFS_TMP);
		return -1;
	}
	nug_disk("f\t@0", NULL, NULL);
	unlink(PREFS_TMP);
	return 0;
}

static void load_hfs(struct nugwiki_prefs *p)
{
	char buf[512];
	int fd, n = 0;

	unlink(PREFS_TMP);
	if (nug_disk("c\t" PREFS_HFS "\t" PREFS_TMP, NULL, NULL) < 0)
		return;
	fd = open(PREFS_TMP, O_RDONLY);
	if (fd >= 0) {
		n = (int)read(fd, buf, sizeof(buf) - 1);
		close(fd);
	}
	unlink(PREFS_TMP);
	if (n < 0)
		n = 0;
	buf[n] = '\0';
	if (n > 0)
		parse_buf(p, buf);
}

void prefs_load(struct nugwiki_prefs *p)
{
	char buf[512];
	int fd, n;

	prefs_init(p);
	if (prefs_home_ok()) {
		fd = open(CFG_PREFS, O_RDONLY);
		if (fd >= 0) {
			n = (int)read(fd, buf, sizeof(buf) - 1);
			close(fd);
			if (n < 0)
				n = 0;
			buf[n] = '\0';
			parse_buf(p, buf);
			return;
		}
		/* First run on Home: migrate from apps-disk NugPrefs. */
		load_hfs(p);
		if (p->save_tabs || p->scroll_lines != SCROLL_LINES_DEF ||
		    p->font != 1 || p->dark_mode ||
		    p->start_tab != START_TAB_SEARCH ||
		    p->link_click != LINK_CLICK_SINGLE)
			prefs_save(p);
		return;
	}
	load_hfs(p);
}

int prefs_save(const struct nugwiki_prefs *p)
{
	char buf[320];
	int n;

	n = format_prefs(p, buf, (int)sizeof(buf));
	if (prefs_home_ok())
		return save_linux(buf, n, 1);
	return save_hfs(buf, n);
}
