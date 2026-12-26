#include "session.h"
#include "prefs.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SESS_BUF 8192

static char sess_buf[SESS_BUF];

void session_clear(struct session_state *s)
{
	memset(s, 0, sizeof(*s));
	s->pane0 = -1;
	s->pane1 = -1;
	s->div_pct = 50;
}

static int parse_int(const char *p, int *out)
{
	int v = 0, neg = 0;
	if (*p == '-') {
		neg = 1;
		p++;
	}
	if (*p < '0' || *p > '9')
		return -1;
	while (*p >= '0' && *p <= '9') {
		v = v * 10 + (*p - '0');
		p++;
	}
	*out = neg ? -v : v;
	return 0;
}

static int parse_uint(const char *p, unsigned int *out)
{
	unsigned int v = 0;
	if (*p < '0' || *p > '9')
		return -1;
	while (*p >= '0' && *p <= '9') {
		v = v * 10u + (unsigned)(*p - '0');
		p++;
	}
	*out = v;
	return 0;
}

static int parse_buf(struct session_state *s, char *buf)
{
	char *line, *e, *next;
	int ti;

	for (line = buf; *line; line = next) {
		e = strchr(line, '\n');
		if (e) {
			*e = '\0';
			next = e + 1;
		} else {
			next = line + strlen(line);
		}
		if (strncmp(line, "split=", 6) == 0)
			parse_int(line + 6, &s->split);
		else if (strncmp(line, "div=", 4) == 0)
			parse_int(line + 4, &s->div_pct);
		else if (strncmp(line, "focus=", 6) == 0)
			parse_int(line + 6, &s->focus);
		else if (strncmp(line, "pane0=", 6) == 0)
			parse_int(line + 6, &s->pane0);
		else if (strncmp(line, "pane1=", 6) == 0)
			parse_int(line + 6, &s->pane1);
		else if (strncmp(line, "toc_open=", 9) == 0)
			parse_int(line + 9, &s->toc_open);
		else if (strncmp(line, "toc_w=", 6) == 0 || strncmp(line, "toc_h=", 6) == 0)
			;
		else if (line[0] == 'e' && line[1] >= '0' && line[1] <= '7' &&
			 line[2] == '=') {
			ti = line[1] - '0';
			if (ti >= s->ntabs)
				s->ntabs = ti + 1;
			parse_int(line + 3, &s->tab[ti].entry);
		} else if (line[0] == 'o' && line[1] >= '0' && line[1] <= '7' &&
			   line[2] == '=') {
			ti = line[1] - '0';
			if (ti >= s->ntabs)
				s->ntabs = ti + 1;
			parse_uint(line + 3, &s->tab[ti].scroll_off);
		} else if (line[0] == 't' && line[1] >= '0' && line[1] <= '7' &&
			   line[2] == '=') {
			int i;
			ti = line[1] - '0';
			if (ti >= s->ntabs)
				s->ntabs = ti + 1;
			for (i = 0; i < WIKI_TITLE_MAX - 1 && line[3 + i]; i++)
				s->tab[ti].title[i] = line[3 + i];
			s->tab[ti].title[i] = '\0';
		} else if (line[0] == 'h' && line[1] >= '0' && line[1] <= '7' &&
			   line[2] == '=') {
			const char *p = line + 3;
			ti = line[1] - '0';
			if (ti >= s->ntabs)
				s->ntabs = ti + 1;
			s->tab[ti].nhist = 0;
			while (*p && s->tab[ti].nhist < SESSION_HIST_MAX) {
				int v = 0;
				if (parse_int(p, &v) < 0)
					break;
				s->tab[ti].hist[s->tab[ti].nhist++] = v;
				while (*p && *p != ',')
					p++;
				if (*p == ',')
					p++;
			}
		}
	}
	if (s->div_pct < 20)
		s->div_pct = 20;
	if (s->div_pct > 80)
		s->div_pct = 80;
	s->split = s->split ? 1 : 0;
	s->toc_open = s->toc_open ? 1 : 0;
	if (s->focus != 1)
		s->focus = 0;
	if (s->ntabs > SESSION_TAB_MAX)
		s->ntabs = SESSION_TAB_MAX;
	return s->ntabs > 0 ? 0 : -1;
}

void session_remove(void)
{
	char path[216];
	if (!prefs_home_ok())
		return;
	prefs_cfg_file(path, (int)sizeof(path), "session");
	unlink(path);
}

int session_load(struct session_state *s)
{
	char path[216];
	int fd, n, ok = -1;

	session_clear(s);
	if (!prefs_home_ok())
		return -1;
	prefs_cfg_file(path, (int)sizeof(path), "session");
	fd = open(path, O_RDONLY);
	if (fd < 0) {
		prefs_cfg_file_legacy(path, (int)sizeof(path), "session");
		fd = open(path, O_RDONLY);
		if (fd < 0)
			return -1;
	}
	n = (int)read(fd, sess_buf, sizeof(sess_buf) - 1);
	close(fd);
	if (n < 0)
		n = 0;
	sess_buf[n] = '\0';
	ok = parse_buf(s, sess_buf);
	if (ok == 0)
		return 0;
	session_clear(s);
	return -1;
}

static char *put_str(char *dst, char *end, const char *s)
{
	while (*s && dst < end - 1)
		*dst++ = *s++;
	*dst = '\0';
	return dst;
}

static char *put_int(char *dst, char *end, int v)
{
	char tmp[16];
	int n = 0, i, neg = 0;
	unsigned u;

	if (v < 0) {
		neg = 1;
		u = (unsigned)(-(v + 1)) + 1u;
	} else {
		u = (unsigned)v;
	}
	if (u == 0) {
		tmp[n++] = '0';
	} else {
		while (u > 0 && n < 15) {
			tmp[n++] = (char)('0' + (u % 10));
			u /= 10;
		}
	}
	if (neg && dst < end - 1)
		*dst++ = '-';
	for (i = n - 1; i >= 0 && dst < end - 1; i--)
		*dst++ = tmp[i];
	*dst = '\0';
	return dst;
}

static char *put_uint(char *dst, char *end, unsigned int v)
{
	char tmp[16];
	int n = 0, i;

	if (v == 0) {
		tmp[n++] = '0';
	} else {
		while (v > 0 && n < 15) {
			tmp[n++] = (char)('0' + (v % 10u));
			v /= 10u;
		}
	}
	for (i = n - 1; i >= 0 && dst < end - 1; i--)
		*dst++ = tmp[i];
	*dst = '\0';
	return dst;
}

static int format_session(const struct session_state *s, char *buf, int bufsz)
{
	char *w, *end;
	int i, j;

	w = buf;
	end = buf + bufsz;
	w = put_str(w, end, "v=1\n");
	w = put_str(w, end, "split=");
	w = put_int(w, end, s->split ? 1 : 0);
	w = put_str(w, end, "\ndiv=");
	w = put_int(w, end, s->div_pct);
	w = put_str(w, end, "\nfocus=");
	w = put_int(w, end, s->focus);
	w = put_str(w, end, "\npane0=");
	w = put_int(w, end, s->pane0);
	w = put_str(w, end, "\npane1=");
	w = put_int(w, end, s->pane1);
	w = put_str(w, end, "\ntoc_open=");
	w = put_int(w, end, s->toc_open ? 1 : 0);
	w = put_str(w, end, "\n");
	for (i = 0; i < s->ntabs && i < SESSION_TAB_MAX; i++) {
		w = put_str(w, end, "e");
		w = put_int(w, end, i);
		w = put_str(w, end, "=");
		w = put_int(w, end, s->tab[i].entry);
		w = put_str(w, end, "\no");
		w = put_int(w, end, i);
		w = put_str(w, end, "=");
		w = put_uint(w, end, s->tab[i].scroll_off);
		w = put_str(w, end, "\nt");
		w = put_int(w, end, i);
		w = put_str(w, end, "=");
		w = put_str(w, end, s->tab[i].title);
		w = put_str(w, end, "\n");
		if (s->tab[i].nhist > 0) {
			w = put_str(w, end, "h");
			w = put_int(w, end, i);
			w = put_str(w, end, "=");
			for (j = 0; j < s->tab[i].nhist; j++) {
				if (j)
					w = put_str(w, end, ",");
				w = put_int(w, end, s->tab[i].hist[j]);
			}
			w = put_str(w, end, "\n");
		}
	}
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

int session_save(const struct session_state *s)
{
	char path[216], tmp[224];
	int n, fd;

	if (!prefs_home_ok())
		return -1;
	prefs_cfg_dir();
	prefs_cfg_file(path, (int)sizeof(path), "session");
	prefs_cfg_file(tmp, (int)sizeof(tmp), "session.tmp");
	n = format_session(s, sess_buf, (int)sizeof(sess_buf));
	if (n <= 0 || n >= (int)sizeof(sess_buf) - 1)
		return -1;
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	if (write_all(fd, sess_buf, n) < 0) {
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
