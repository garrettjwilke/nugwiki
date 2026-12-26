#include "prefs.h"

#include <crisp_config.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_cfg_dir[192];
static char g_cfg_prefs[208];
static char g_cfg_tmp[216];

static const char *home_dir(void)
{
	const char *h = getenv("HOME");
	if (h && h[0])
		return h;
	return "/home";
}

int prefs_cfg_file(char *out, int cap, const char *leaf)
{
	if (!out || cap < 8 || !leaf)
		return -1;
	if (crisp_config_app_path("crisp-wiki", leaf, out, (size_t)cap) != 0) {
		snprintf(out, (size_t)cap, "%s/.config/crisp-wiki/%s", home_dir(), leaf);
		return 0;
	}
	return 0;
}

int prefs_cfg_file_legacy(char *out, int cap, const char *leaf)
{
	if (!out || cap < 8 || !leaf)
		return -1;
	if (crisp_config_app_path("nugwiki", leaf, out, (size_t)cap) != 0) {
		snprintf(out, (size_t)cap, "%s/.config/nugwiki/%s", home_dir(), leaf);
		return 0;
	}
	return 0;
}

static void refresh_paths(void)
{
	if (crisp_config_app_path("crisp-wiki", "", g_cfg_dir, sizeof(g_cfg_dir)) != 0)
		snprintf(g_cfg_dir, sizeof(g_cfg_dir), "%s/.config/crisp-wiki", home_dir());
	prefs_cfg_file(g_cfg_prefs, (int)sizeof(g_cfg_prefs), "prefs");
	prefs_cfg_file(g_cfg_tmp, (int)sizeof(g_cfg_tmp), "prefs.tmp");
}

int prefs_home_ok(void)
{
	struct stat st;
	char cfg[192];

	snprintf(cfg, sizeof(cfg), "%s", home_dir());
	return stat(cfg, &st) == 0 && S_ISDIR(st.st_mode);
}

void prefs_cfg_dir(void)
{
	if (!prefs_home_ok())
		return;
	refresh_paths();
	crisp_config_mkdirs(g_cfg_dir);
	mkdir(g_cfg_dir, 0755);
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
	p->toc_tab = 0;
	p->art_x = PREFS_POS_AUTO;
	p->art_y = PREFS_POS_AUTO;
	p->art_w = ART_W_DEF;
	p->art_h = ART_H_DEF;
	p->art_max = 0;
	p->body_font[0] = '\0';
	p->head_font[0] = '\0';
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
	if (p->toc_tab != 1)
		p->toc_tab = 0;
	p->body_font[sizeof(p->body_font) - 1] = '\0';
	p->head_font[sizeof(p->head_font) - 1] = '\0';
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
		else if (strncmp(line, "toc_tab=", 8) == 0)
			p->toc_tab = parse_int(line + 8);
		else if (strncmp(line, "body_font=", 10) == 0) {
			strncpy(p->body_font, line + 10, sizeof(p->body_font) - 1);
			p->body_font[sizeof(p->body_font) - 1] = '\0';
		} else if (strncmp(line, "head_font=", 10) == 0) {
			strncpy(p->head_font, line + 10, sizeof(p->head_font) - 1);
			p->head_font[sizeof(p->head_font) - 1] = '\0';
		}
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
	w = append_kv(w, buf + bufsz, "toc_tab=", c.toc_tab);
	if (c.body_font[0] && w < buf + bufsz - 48) {
		w += snprintf(w, (size_t)(buf + bufsz - w), "body_font=%s\n", c.body_font);
	}
	if (c.head_font[0] && w < buf + bufsz - 48) {
		w += snprintf(w, (size_t)(buf + bufsz - w), "head_font=%s\n", c.head_font);
	}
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

void prefs_load(struct nugwiki_prefs *p)
{
	char buf[768];
	int fd, n;

	prefs_init(p);
	refresh_paths();
	if (!prefs_home_ok())
		return;
	fd = open(g_cfg_prefs, O_RDONLY);
	if (fd < 0) {
		char legacy[208];
		prefs_cfg_file_legacy(legacy, (int)sizeof(legacy), "prefs");
		fd = open(legacy, O_RDONLY);
		if (fd < 0)
			return;
	}
	n = (int)read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n < 0)
		n = 0;
	buf[n] = '\0';
	parse_buf(p, buf);
}

int prefs_save(const struct nugwiki_prefs *p)
{
	char buf[512];
	int n, fd;

	if (!prefs_home_ok())
		return -1;
	prefs_cfg_dir();
	refresh_paths();
	n = format_prefs(p, buf, (int)sizeof(buf));
	fd = open(g_cfg_tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	if (write_all(fd, buf, n) < 0) {
		close(fd);
		unlink(g_cfg_tmp);
		return -1;
	}
	close(fd);
	if (rename(g_cfg_tmp, g_cfg_prefs) < 0) {
		unlink(g_cfg_tmp);
		return -1;
	}
	return 0;
}
