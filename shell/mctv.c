/* Wayhorn Media Center: live TV and radio from the internet.
 *  - Live TV: the free-to-air channels of a country from the Free-TV/IPTV list (github.com/Free-TV/IPTV: only
 *    channels their broadcasters stream for free, legally), or your own M3U file (Settings > TV). The list is fetched
 *    with curl, kept a day in ~/.cache/wayhorn/mediacenter. Channel up / down, the channel list as the guide.
 *  - Radio: the stations of your country from radio-browser.info (a free, open directory), and the ones you played. */
#define _GNU_SOURCE
#include <glib.h>
#include <json-glib/json-glib.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <math.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <unistd.h>

#include "mc.h"
#include "mclib.h"

static void cache_file(char *out, size_t n, const char *name) {
	const char *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME"); char d[1024];
	if (x && *x) snprintf(d, sizeof d, "%s/wayhorn/mediacenter", x); else snprintf(d, sizeof d, "%s/.cache/wayhorn/mediacenter", h ? h : ".");
	char t[1100]; snprintf(t, sizeof t, "%s", d); for (char *p = t + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(t, 0755); *p = '/'; } mkdir(t, 0755);
	snprintf(out, n, "%s/%s", d, name);
}
static bool fresh(const char *f, int max_age) { struct stat st; return stat(f, &st) == 0 && st.st_size > 100 && time(NULL) - st.st_mtime < max_age; }
static int fetch(const char *url, const char *out) {
	char tmp[1200]; snprintf(tmp, sizeof tmp, "%s.part", out);
	char *const av[] = { "curl", "-sfL", "--max-time", "40", "-A", "WayhornMediaCenter/1.0", "-o", tmp, (char *)url, NULL };
	pid_t p = fork(); if (p == 0) { execvp(av[0], av); _exit(127); }
	int st = 0; if (p > 0) waitpid(p, &st, 0);
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0) { rename(tmp, out); return 0; }
	unlink(tmp); return -1;
}

/* ---------- live TV ---------- */
struct prog { time_t start, stop; char *title, *desc; };
struct chan { char *name, *group, *url, *alt, *key, *tvgid; int num; bool youtube; struct prog *pg; int npg, cappg; };
static char *epg_urls;                 /* the list's x-tvg-url: where its programme guide is */
static char *epg_extra[16]; static int n_epg_extra;   /* the guides your own lists name */
static volatile int epg_state;         /* 0 none, 1 loading, 2 ready */
static struct chan *chans; static int n_chans; static int cur_chan = -1;
static volatile int tv_state;          /* 0 not loaded, 1 loading, 2 ready, 3 failed */
static char tv_error[200];
static const char *country_file(const char *code) {
	static const char *const map[][2] = { { "it", "italy" }, { "uk", "uk" }, { "us", "usa" }, { "de", "germany" }, { "fr", "france" }, { "es", "spain" }, { "ch", "switzerland" }, { "at", "austria" }, { "nl", "netherlands" }, { "be", "belgium" }, { "pt", "portugal" }, { "ie", "ireland" }, { "ca", "canada" }, { "au", "australia" }, { "se", "sweden" }, { "no", "norway" }, { "dk", "denmark" }, { "fi", "finland" }, { "pl", "poland" }, { "gr", "greece" } };
	for (size_t i = 0; i < sizeof map / sizeof *map; i++) if (!strcmp(map[i][0], code)) return map[i][1];
	return "italy";
}
static char *attr(const char *line, const char *name) {
	char k[64]; snprintf(k, sizeof k, "%s=\"", name); const char *s = strstr(line, k); if (!s) return NULL;
	s += strlen(k); const char *e = strchr(s, '"'); return e ? g_strndup(s, e - s) : NULL;
}
static struct chan *parse_m3u(const char *file, int *n_out) {
	FILE *f = fopen(file, "r"); if (!f) return NULL;
	struct chan *v = NULL; int n = 0, cap = 0; char *line = NULL; size_t lcap = 0; char *info = NULL;
	GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	while (getline(&line, &lcap, f) > 0) {
		g_strstrip(line);
		if (!strncmp(line, "#EXTM3U", 7)) { char *u = attr(line, "x-tvg-url"); if (!u) u = attr(line, "url-tvg"); if (u) { g_free(epg_urls); epg_urls = u; } continue; }
		if (!strncmp(line, "#EXTINF", 7)) { g_free(info); info = g_strdup(line); continue; }
		if (!line[0] || line[0] == '#' || !info) continue;
		const char *comma = strrchr(info, ','); char *disp = g_strdup(comma ? comma + 1 : "Channel"); g_strstrip(disp);
		bool yt = strstr(disp, "\u24e8") != NULL || strstr(line, "youtube.com") != NULL;   /* Ⓨ: a YouTube channel */
		char *clean = g_strdup(disp); for (const char *mk = "\u24bc"; (mk = strstr(clean, "\u24bc")); ) memmove((char *)mk, mk + 3, strlen(mk + 3) + 1);   /* Ⓖ geo-blocked */
		for (char *mk; (mk = strstr(clean, "\u24e8")); ) memmove(mk, mk + 3, strlen(mk + 3) + 1);
		g_strstrip(clean);
		char *key = attr(info, "tvg-name"); if (!key || !*key) { g_free(key); key = g_strdup(clean); }
		int ix = GPOINTER_TO_INT(g_hash_table_lookup(seen, key));
		if (ix) { struct chan *c = &v[ix - 1]; if (!c->alt) c->alt = g_strdup(line); g_free(key); g_free(clean); g_free(disp); g_free(info); info = NULL; continue; }
		if (n == cap) { cap = cap ? cap * 2 : 64; v = realloc(v, cap * sizeof *v); }
		struct chan *c = &v[n++]; memset(c, 0, sizeof *c);
		c->name = clean; c->url = g_strdup(line); c->key = key; c->youtube = yt;
		char *g = attr(info, "group-title"); c->group = g ? g : g_strdup("");
		c->tvgid = attr(info, "tvg-id"); if (!c->tvgid) c->tvgid = g_strdup("");
		char *no = attr(info, "tvg-chno"); c->num = no ? atoi(no) : 0; g_free(no);
		g_hash_table_insert(seen, g_strdup(key), GINT_TO_POINTER(n));
		g_free(disp); g_free(info); info = NULL;
	}
	g_hash_table_destroy(seen); free(line); g_free(info); fclose(f);
	/* number the channels as the list does, the others after them */
	int next = 1; for (int i = 0; i < n; i++) if (v[i].num >= next) next = v[i].num + 1;
	for (int i = 0; i < n; i++) if (!v[i].num) v[i].num = next++;
	*n_out = n; return v;
}
/* your own lists: "name\x1fsource" entries joined by \x1e in iptv_lists; a source is an address or a file */
struct ulist { char name[200], src[1500]; };
static int user_lists(struct ulist *out, int max) {
	char *cp = strdup(cfg_get("iptv_lists", "")); int n = 0;
	for (char *e = strtok(cp, "\x1e"); e && n < max; e = strtok(NULL, "\x1e")) { char *us = strchr(e, '\x1f'); if (!us) continue; *us = 0; snprintf(out[n].name, sizeof out[n].name, "%s", e); snprintf(out[n].src, sizeof out[n].src, "%s", us + 1); n++; }
	free(cp);
	/* the earlier single "your own list" setting becomes a list */
	if (!strcmp(cfg_get("iptv_country", ""), "custom") && *cfg_get("iptv_file", "") && n < max) { snprintf(out[n].name, sizeof out[n].name, "My channels"); snprintf(out[n].src, sizeof out[n].src, "%s", cfg_get("iptv_file", "")); n++; }
	return n;
}
static void save_lists(struct ulist *v, int n) {
	GString *g = g_string_new(NULL);
	for (int i = 0; i < n; i++) { if (i) g_string_append_c(g, '\x1e'); g_string_append_printf(g, "%s\x1f%s", v[i].name, v[i].src); }
	cfg_set("iptv_lists", g->str); if (!strcmp(cfg_get("iptv_country", ""), "custom")) { cfg_set("iptv_country", "none"); cfg_set("iptv_file", ""); }
	cfg_save(); g_string_free(g, TRUE);
}
static void add_channels(struct chan **all, int *total, struct chan *v, int n, const char *group) {
	int maxn = 0; for (int i = 0; i < *total; i++) if ((*all)[i].num > maxn) maxn = (*all)[i].num;
	bool clash = false; for (int i = 0; i < n && !clash; i++) for (int k = 0; k < *total; k++) if ((*all)[k].num == v[i].num) { clash = true; break; }
	*all = realloc(*all, (*total + n) * sizeof **all);
	for (int i = 0; i < n; i++) {
		struct chan c = v[i]; if (clash) c.num = maxn + i + 1;   /* after the channels already there */
		if (group && (!c.group || !*c.group)) { g_free(c.group); c.group = g_strdup(group); }
		(*all)[(*total)++] = c;
	}
	free(v);
}
static void *tv_thread(void *a) {
	(void)a;
	const char *code = cfg_get("iptv_country", "it");
	struct chan *all = NULL; int total = 0; bool net_fail = false;
	n_epg_extra = 0;
	if (strcmp(code, "none") && strcmp(code, "custom")) {
		char file[1200], name[64]; snprintf(name, sizeof name, "iptv-%s.m3u8", code); cache_file(file, sizeof file, name);
		if (!fresh(file, 24 * 3600)) {
			char url[300]; snprintf(url, sizeof url, "https://raw.githubusercontent.com/Free-TV/IPTV/master/playlists/playlist_%s.m3u8", country_file(code));
			if (fetch(url, file) != 0 && access(file, R_OK) != 0) net_fail = true;
		}
		int n = 0; struct chan *v = parse_m3u(file, &n); if (v && n) add_channels(&all, &total, v, n, NULL);
	}
	char *freetv_epg = epg_urls; epg_urls = NULL;
	struct ulist ul[16]; int nu = user_lists(ul, 16);
	for (int i = 0; i < nu; i++) {
		char file[1200];
		if (!strncmp(ul[i].src, "http://", 7) || !strncmp(ul[i].src, "https://", 8)) {
			char *h = g_compute_checksum_for_string(G_CHECKSUM_MD5, ul[i].src, -1); char name[80]; snprintf(name, sizeof name, "iptv-user-%s.m3u8", h); g_free(h);
			cache_file(file, sizeof file, name);
			if (!fresh(file, 24 * 3600) && fetch(ul[i].src, file) != 0 && access(file, R_OK) != 0) { net_fail = true; continue; }
		} else snprintf(file, sizeof file, "%s", ul[i].src);
		int n = 0; struct chan *v = parse_m3u(file, &n);
		if (v && n) add_channels(&all, &total, v, n, ul[i].name);
		if (epg_urls && n_epg_extra < 16) {                    /* this list's own guide: its first address that is not "all sources" */
			char **u = g_strsplit(epg_urls, ",", 0);
			for (int k = 0; u[k]; k++) { g_strstrip(u[k]); if (*u[k] && !strstr(u[k], "ALL_SOURCES")) { epg_extra[n_epg_extra++] = g_strdup(u[k]); break; } }
			g_strfreev(u);
		}
		g_free(epg_urls); epg_urls = NULL;
	}
	epg_urls = freetv_epg;
	if (!total) {
		snprintf(tv_error, sizeof tv_error, net_fail ? "Wayhorn Media Center could not get the list of channels. Check the internet connection and try again." : "There are no channels. Choose a country or add a list of channels in Settings > TV.");
		tv_state = 3; request_redraw(); return NULL;
	}
	chans = all; n_chans = total; tv_state = 2; request_redraw();
	void epg_load(const char *code); epg_load(code);
	return NULL;
}
static void tv_load(void) {
	if (tv_state == 1 || tv_state == 2) return;
	tv_state = 1; pthread_t t; pthread_create(&t, NULL, tv_thread, NULL); pthread_detach(t);
}
void iptv_reload(void) {
	if (tv_state == 1) return;
	if (epg_state == 1) return;                                   /* the guide is still being read into these channels */
	for (int i = 0; i < n_chans; i++) { g_free(chans[i].name); g_free(chans[i].group); g_free(chans[i].url); g_free(chans[i].alt); g_free(chans[i].key); g_free(chans[i].tvgid);
		for (int k = 0; k < chans[i].npg; k++) { g_free(chans[i].pg[k].title); g_free(chans[i].pg[k].desc); } free(chans[i].pg); }
	epg_state = 0;
	free(chans); chans = NULL; n_chans = 0; cur_chan = -1; tv_state = 0;
}
static void tv_guide(void);
static void tv_change(int d);
static bool guide_pending;
static void tv_tune(int i) {
	if (!n_chans) return;
	i = ((i % n_chans) + n_chans) % n_chans; cur_chan = i;
	struct chan *c = &chans[i];
	char t[300], sub[300];
	if (cfg_int("tv_numbers", 1)) snprintf(t, sizeof t, "%d   %s", c->num, c->name); else snprintf(t, sizeof t, "%s", c->name);
	snprintf(sub, sizeof sub, "%s", c->group[0] ? c->group : "Live TV");
	cfg_set("tv_last", c->key); cfg_save();
	play_video_tv(c->url, t, sub, tv_change, tv_guide);
	if (guide_pending) { guide_pending = false; tv_guide(); }   /* the Guide button pressed before the list was there */
}
static void tv_change(int d) { tv_tune(cur_chan + d); sound("focus_a"); }

/* the waiting page while the list arrives */
static void wait_draw(cairo_t *cr, struct page *p, double now) {
	(void)p;
	draw_corner_title(cr, "live tv", 1);
	char dots[4] = "..."; dots[(int)fmod(now * 2, 3) + 1] = 0;
	char t[96]; snprintf(t, sizeof t, "Getting the list of channels%s", dots);
	draw_text_w(cr, F_REG, 24, t, 224, 300, 0, 0, offwhite, 1);
}
static const struct page_ops wait_ops = { .draw = wait_draw };
/* the list arrived, or did not: not while the page is being drawn, it goes away here */
void tv_tick(void) {
	struct page *p = page_top(); if (!p || p->ops != &wait_ops) return;
	if (tv_state == 2) {
		page_pop();
		const char *last = cfg_get("tv_last", ""); int start = 0;
		for (int i = 0; i < n_chans; i++) if (!strcmp(chans[i].key, last)) start = i;
		tv_tune(start); return;
	}
	if (tv_state == 3) { page_pop(); dialog_show("LIVE TV", tv_error, "OK", NULL, NULL, NULL); return; }
}
void open_live_tv(void) {
	if (tv_state == 2 && n_chans) {
		const char *last = cfg_get("tv_last", ""); int start = cur_chan >= 0 ? cur_chan : 0;
		if (cur_chan < 0) for (int i = 0; i < n_chans; i++) if (!strcmp(chans[i].key, last)) start = i;
		tv_tune(start); return;
	}
	if (tv_state == 3) tv_state = 0;
	tv_load();
	page_push(page_new(&wait_ops, NULL, "live tv"));
}

/* ---------- the programme guide (XMLTV, as the list says where: epgshare01 for the Free-TV lists) ---------- */
/* a channel's name for matching the list and the guide: lower case, letters and digits only, without "(101)", the
 * country suffix (".it") and a trailing "hd" - "Rai.1.HD..101.it" / "Rai 1 HD (101)" and "Rai1.it" all give "rai1" */
static char *norm(const char *in) {
	GString *o = g_string_new(NULL); int par = 0; size_t n = strlen(in);
	if (n > 3 && in[n - 3] == '.' && g_ascii_isalpha(in[n - 2]) && g_ascii_isalpha(in[n - 1])) n -= 3;
	for (size_t i = 0; i < n; i++) { char c = in[i]; if (c == '(') par++; else if (c == ')') { if (par) par--; } else if (!par && g_ascii_isalnum(c)) g_string_append_c(o, g_ascii_tolower(c)); }
	for (const char *suf[] = { "fhd", "uhd", "hd", NULL }, **sp = suf; *sp; sp++) { size_t l = strlen(*sp); if (o->len > l + 1 && !strcmp(o->str + o->len - l, *sp)) { g_string_truncate(o, o->len - l); break; } }
	return g_string_free(o, FALSE);
}
static time_t xmltv_time(const char *s) {
	struct tm tm = { 0 }; int off = 0; char sign = '+';
	if (sscanf(s, "%4d%2d%2d%2d%2d%2d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) < 5) return 0;
	tm.tm_year -= 1900; tm.tm_mon -= 1;
	const char *z = strchr(s, ' '); if (z) { while (*z == ' ') z++; if (*z == '+' || *z == '-') { sign = *z; off = atoi(z + 1); } }
	time_t t = timegm(&tm); int secs = (off / 100) * 3600 + (off % 100) * 60;
	return sign == '-' ? t + secs : t - secs;
}
struct xp { GHashTable *ours, *idmap; char chan_id[256]; int cur; struct prog p; int field; GString *text; time_t now; };
static void xp_start(GMarkupParseContext *c, const char *el, const char **an, const char **av, gpointer u, GError **e) {
	(void)c; (void)e; struct xp *x = u;
	if (!strcmp(el, "channel")) { x->chan_id[0] = 0; for (int i = 0; an[i]; i++) if (!strcmp(an[i], "id")) snprintf(x->chan_id, sizeof x->chan_id, "%s", av[i]); }
	else if (!strcmp(el, "display-name")) { x->field = 3; g_string_truncate(x->text, 0); }
	else if (!strcmp(el, "programme")) {
		x->cur = -1; memset(&x->p, 0, sizeof x->p);
		const char *ch = NULL, *st = NULL, *sp = NULL;
		for (int i = 0; an[i]; i++) { if (!strcmp(an[i], "channel")) ch = av[i]; else if (!strcmp(an[i], "start")) st = av[i]; else if (!strcmp(an[i], "stop")) sp = av[i]; }
		if (!ch || !st) return;
		int ix = GPOINTER_TO_INT(g_hash_table_lookup(x->idmap, ch)); if (!ix) return;
		x->p.start = xmltv_time(st); x->p.stop = sp ? xmltv_time(sp) : x->p.start + 1800;
		if (x->p.stop < x->now - 3600 || x->p.start > x->now + 30 * 3600) return;   /* from an hour ago to tomorrow */
		x->cur = ix - 1;
	}
	else if (x->cur >= 0 && !strcmp(el, "title") && !x->p.title) { x->field = 1; g_string_truncate(x->text, 0); }
	else if (x->cur >= 0 && !strcmp(el, "desc") && !x->p.desc) { x->field = 2; g_string_truncate(x->text, 0); }
}
static void xp_text(GMarkupParseContext *c, const char *t, gsize len, gpointer u, GError **e) { (void)c; (void)e; struct xp *x = u; if (x->field) g_string_append_len(x->text, t, len); }
static void xp_end(GMarkupParseContext *c, const char *el, gpointer u, GError **e) {
	(void)c; (void)e; struct xp *x = u;
	if (x->field == 3 && !strcmp(el, "display-name")) {
		x->field = 0; if (!x->chan_id[0] || g_hash_table_contains(x->idmap, x->chan_id)) return;
		char *k = norm(x->text->str); int ix = GPOINTER_TO_INT(g_hash_table_lookup(x->ours, k)); g_free(k);
		if (!ix) { k = norm(x->chan_id); ix = GPOINTER_TO_INT(g_hash_table_lookup(x->ours, k)); g_free(k); }
		if (ix) g_hash_table_insert(x->idmap, g_strdup(x->chan_id), GINT_TO_POINTER(ix));
	}
	else if (x->field == 1 && !strcmp(el, "title")) { x->p.title = g_strdup(x->text->str); x->field = 0; }
	else if (x->field == 2 && !strcmp(el, "desc")) { x->p.desc = g_strdup(x->text->str); x->field = 0; }
	else if (!strcmp(el, "programme") && x->cur >= 0) {
		struct chan *ch = &chans[x->cur];
		if (ch->npg == ch->cappg) { ch->cappg = ch->cappg ? ch->cappg * 2 : 32; ch->pg = realloc(ch->pg, ch->cappg * sizeof *ch->pg); }
		if (!x->p.title) x->p.title = g_strdup("Unknown");
		ch->pg[ch->npg++] = x->p; memset(&x->p, 0, sizeof x->p); x->cur = -1;
	}
}
static int cmp_prog(const void *a, const void *b) { time_t x = ((const struct prog *)a)->start, y = ((const struct prog *)b)->start; return x < y ? -1 : x > y; }
static void epg_parse_file(const char *file) {
	struct xp x = { 0 }; x.now = time(NULL); x.text = g_string_new(NULL); x.cur = -1;
	x.ours = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL); x.idmap = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (int i = 0; i < n_chans; i++) {
		if (chans[i].npg) continue;                                /* already has its programmes from an earlier guide */
		char *k1 = norm(chans[i].tvgid), *k2 = norm(chans[i].key);
		if (*k1 && !g_hash_table_contains(x.ours, k1)) g_hash_table_insert(x.ours, k1, GINT_TO_POINTER(i + 1)); else g_free(k1);
		if (*k2 && !g_hash_table_contains(x.ours, k2)) g_hash_table_insert(x.ours, k2, GINT_TO_POINTER(i + 1)); else g_free(k2);
	}
	GMarkupParser mp = { xp_start, xp_end, xp_text, NULL, NULL };
	GMarkupParseContext *ctx = g_markup_parse_context_new(&mp, 0, &x, NULL);
	char *q = g_shell_quote(file), cmd[1400]; snprintf(cmd, sizeof cmd, "gzip -dcf %s", q); g_free(q);   /* -f: a plain .xml passes through */
	FILE *f = popen(cmd, "r"); char buf[65536]; size_t r; bool first = true;
	while (f && (r = fread(buf, 1, sizeof buf, f)) > 0) {
		char *b = buf; if (first && r >= 3 && (unsigned char)b[0] == 0xEF) { b += 3; r -= 3; } first = false;   /* a byte order mark */
		if (!g_markup_parse_context_parse(ctx, b, r, NULL)) break;
	}
	if (f) pclose(f);
	g_markup_parse_context_free(ctx); g_string_free(x.text, TRUE); g_hash_table_destroy(x.ours); g_hash_table_destroy(x.idmap);
}
static void epg_get(const char *url) {
	char *h = g_compute_checksum_for_string(G_CHECKSUM_MD5, url, -1); char name[80], file[1200]; snprintf(name, sizeof name, "epg-%s.xml.gz", h); g_free(h);
	cache_file(file, sizeof file, name);
	if (!fresh(file, 12 * 3600)) fetch(url, file);
	if (access(file, R_OK) == 0) epg_parse_file(file);
}
static void *epg_thread(void *a) {
	char *code = a;
	/* the Free-TV list names many guides; the country's own is "epg_ripper_<CC><n>" (IT1, UK1, US1, ...) */
	char want[32]; snprintf(want, sizeof want, "ripper_%c%c", g_ascii_toupper(code[0]), g_ascii_toupper(code[1]));
	char *url = NULL;
	if (epg_urls && strcmp(code, "none") && strcmp(code, "custom")) { char **v = g_strsplit(epg_urls, ",", 0); for (int i = 0; v[i] && !url; i++) { g_strstrip(v[i]); const char *p = strstr(v[i], want); if (p && g_ascii_isdigit(p[strlen(want)])) url = g_strdup(v[i]); } g_strfreev(v); }
	free(code);
	if (url) { epg_get(url); g_free(url); }
	for (int i = 0; i < n_epg_extra; i++) { epg_get(epg_extra[i]); g_free(epg_extra[i]); }
	n_epg_extra = 0;
	for (int i = 0; i < n_chans; i++) if (chans[i].npg) qsort(chans[i].pg, chans[i].npg, sizeof *chans[i].pg, cmp_prog);
	__atomic_store_n(&epg_state, 2, __ATOMIC_RELEASE); request_redraw();
	return NULL;
}
void epg_load(const char *code) {
	if (epg_state) return;
	epg_state = 1; pthread_t t; pthread_create(&t, NULL, epg_thread, strdup(code)); pthread_detach(t);
}
static struct prog *prog_at(int ch, time_t t) {
	if (__atomic_load_n(&epg_state, __ATOMIC_ACQUIRE) != 2 || ch < 0 || ch >= n_chans) return NULL;
	for (int i = 0; i < chans[ch].npg; i++) if (chans[ch].pg[i].start <= t && t < chans[ch].pg[i].stop) return &chans[ch].pg[i];
	return NULL;
}
static void hm(time_t t, char *b, size_t n) { struct tm tm; localtime_r(&t, &tm); strftime(b, n, "%H.%M", &tm); }
/* the info bar's programme: what is on now, its times, how far it has gone */
bool tv_now(char *title, size_t tn, char *times, size_t mn, double *progress) {
	time_t now = time(NULL); struct prog *p = prog_at(cur_chan, now); if (!p) return false;
	snprintf(title, tn, "%s", p->title);
	char a[16], b[16]; hm(p->start, a, sizeof a); hm(p->stop, b, sizeof b);
	struct prog *nx = prog_at(cur_chan, p->stop);
	if (nx) snprintf(times, mn, "%s - %s     next: %s", a, b, nx->title); else snprintf(times, mn, "%s - %s", a, b);
	*progress = p->stop > p->start ? clamp01((double)(now - p->start) / (p->stop - p->start)) : 0;
	return true;
}

/* the guide: channels down the left, half hours across, the focused programme's details above (Guide, Video.EPG.*) */
struct guide { int ch, top; time_t ft, t0; };
#define G_X 300.0
#define G_Y 214.0
#define G_RH 51.0
#define G_ROWS 9
static double g_colw(void) { return 238; }
static int g_cols(void) { int c = (int)((DW - 40 - G_X) / g_colw()); return c < 2 ? 2 : c; }
static time_t floor30(time_t t) { return t - t % 1800; }
static void guide_fix(struct guide *g) {
	time_t now = time(NULL);
	if (g->ft < now) g->ft = now;
	if (g->ch < 0) g->ch = 0; if (g->ch >= n_chans) g->ch = n_chans - 1;
	if (g->ch < g->top) g->top = g->ch; if (g->ch >= g->top + G_ROWS) g->top = g->ch - G_ROWS + 1;
	time_t span = g_cols() * 1800;
	if (g->ft < g->t0) g->t0 = floor30(g->ft); if (g->ft >= g->t0 + span) g->t0 = floor30(g->ft) - span + 1800;
	if (g->t0 < floor30(now)) g->t0 = floor30(now);
}
static void guide_draw(cairo_t *cr, struct page *p, double now_d) {
	(void)now_d; struct guide *g = p->d; guide_fix(g);
	cairo_set_source_rgba(cr, 0.01, 0.05, 0.16, 0.86); cairo_paint(cr);           /* the live picture stays faintly behind */
	draw_img(cr, img("Video.EPG.Background.Overlay"), 0, 0, DW, 768, 0.6);
	draw_corner_title(cr, "guide", 1);
	time_t now = time(NULL), span = g_cols() * 1800; double cw = g_colw(), pxs = cw / 1800.0;
	/* the focused programme, above */
	struct prog *fp = prog_at(g->ch, g->ft);
	char a[16], b[16], line[200];
	if (fp) {
		draw_text_w(cr, F_SEMI, 24, fp->title, G_X, 48, DW - G_X - 60, 0, offwhite, 1);
		hm(fp->start, a, sizeof a); hm(fp->stop, b, sizeof b); snprintf(line, sizeof line, "%s - %s      %d %s", a, b, chans[g->ch].num, chans[g->ch].name);
		draw_text_w(cr, F_REG, 18, line, G_X, 86, DW - G_X - 60, 0, lightblue, 1);
		if (fp->desc) draw_text_box(cr, F_REG, 16, fp->desc, G_X, 112, DW - G_X - 60, 2, offwhite, 0.9);
	} else {
		draw_text_w(cr, F_SEMI, 24, chans[g->ch].name, G_X, 48, DW - G_X - 60, 0, offwhite, 1);
		draw_text_w(cr, F_REG, 18, epg_state == 1 ? "Getting the guide..." : "No guide information for this channel.", G_X, 86, DW - G_X - 60, 0, lightblue, 1);
	}
	/* the half hours */
	for (int c = 0; c < g_cols(); c++) { hm(g->t0 + c * 1800, a, sizeof a); draw_text_w(cr, F_SEMI, 17, a, G_X + c * cw + 8, G_Y - 30, 0, 0, lightblue, 1); }
	static const int ng[4] = { 20, 12, 20, 10 };
	for (int r = 0; r < G_ROWS && g->top + r < n_chans; r++) {
		int ci = g->top + r; double y = G_Y + r * G_RH; struct chan *c = &chans[ci];
		draw_nine(cr, img("Video.EPG.ChannelID.Background"), ng, 96, y, G_X - 100, G_RH - 1, 1);
		char num[16]; snprintf(num, sizeof num, "%d", c->num);
		draw_text_w(cr, F_SEMI, 18, num, 150, y + 14, 0, 2, ci == cur_chan ? offwhite : lightblue, 1);
		draw_text_w(cr, F_REG, 17, c->name, 160, y + 15, G_X - 172, 0, offwhite, 1);
		add_hit(96, y, G_X - 100, G_RH, HIT_PAGE + 1000000 + ci);
		bool any = false;
		for (int k = 0; epg_state == 2 && k < c->npg; k++) {
			struct prog *pr = &c->pg[k]; if (pr->stop <= g->t0 || pr->start >= g->t0 + span) continue;
			time_t s0 = pr->start < g->t0 ? g->t0 : pr->start, s1 = pr->stop > g->t0 + span ? g->t0 + span : pr->stop;
			double x = G_X + (s0 - g->t0) * pxs, w = (s1 - s0) * pxs - 2; if (w < 6) continue;
			bool f = ci == g->ch && pr == fp;
			if (f) draw_btn(cr, 1, x, y, w, G_RH - 1, 1); else draw_nine(cr, img(pr->start > now ? "Video.EPG.Future.Full" : "Video.EPG.NoFocus.Full"), ng, x, y, w, G_RH - 1, 1);
			if (pr->start < g->t0) { cairo_surface_t *l = img("Video.EPG.LeftContinue"); draw_img(cr, l, x + 2, y + 1, iw(l), ih(l), 1); }
			if (pr->stop > g->t0 + span) { cairo_surface_t *rr = img("Video.EPG.RightContinue"); draw_img(cr, rr, x + w - iw(rr) - 2, y + 1, iw(rr), ih(rr), 1); }
			draw_text_w(cr, f ? F_SEMI : F_REG, 17, pr->title, x + 14, y + 15, w - 28, 0, offwhite, 1);
			add_hit(x, y, w, G_RH, HIT_PAGE + 2000000 + ci * 1000 + k);
			any = true;
		}
		if (!any) {
			double w = span * pxs - 2; bool f = ci == g->ch;
			if (f) draw_btn(cr, 1, G_X, y, w, G_RH - 1, 1); else draw_nine(cr, img("Video.EPG.NoFocus.Full"), ng, G_X, y, w, G_RH - 1, 1);
			draw_text_w(cr, F_REG, 17, ci == cur_chan ? "On now" : (epg_state == 1 ? "..." : "No guide information"), G_X + 14, y + 15, w - 28, 0, f ? offwhite : lightblue, 1);
			add_hit(G_X, y, w, G_RH, HIT_PAGE + 1000000 + ci);
		}
	}
	/* now: a thin line across the grid */
	if (now >= g->t0 && now < g->t0 + span) { double x = G_X + (now - g->t0) * pxs; cairo_set_source_rgba(cr, C_LIGHTBLUE, 0.9); cairo_rectangle(cr, x - 1, G_Y - 8, 2, G_ROWS * G_RH + 8); cairo_fill(cr); }
	char c[32]; snprintf(c, sizeof c, "%d of %d", g->ch + 1, n_chans); draw_text_w(cr, F_REG, 18, c, DW - 60, G_Y + G_ROWS * G_RH + 12, 0, 2, lightblue, 0.8);
}
static void guide_tune(struct page *p) { struct guide *g = p->d; int ch = g->ch; sound("select_a"); page_pop(); tv_tune(ch); }
static bool guide_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct guide *g = p->d; if (!down) return false;
	struct prog *fp = prog_at(g->ch, g->ft);
	switch (sym) {
	case XKB_KEY_Up: if (g->ch > 0) { g->ch--; sound("focus_a"); } return true;
	case XKB_KEY_Down: if (g->ch < n_chans - 1) { g->ch++; sound("focus_a"); } return true;
	case XKB_KEY_Page_Up: g->ch = g->ch > G_ROWS ? g->ch - G_ROWS : 0; sound("focus_a"); return true;
	case XKB_KEY_Page_Down: g->ch = g->ch + G_ROWS < n_chans ? g->ch + G_ROWS : n_chans - 1; sound("focus_a"); return true;
	case XKB_KEY_Right: g->ft = fp ? fp->stop : g->ft + 1800; sound("focus_a"); return true;
	case XKB_KEY_Left: { time_t t = fp ? fp->start - 1 : g->ft - 1800; if (t >= time(NULL) - 1) { g->ft = t; sound("focus_a"); } else if (fp && fp->start <= time(NULL)) {} return true; }
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: guide_tune(p); return true;
	default: return false;
	}
}
static void guide_motion(struct page *p, int hit, double x, double y, double now) {
	(void)x; (void)y; (void)now; struct guide *g = p->d;
	if (hit >= HIT_PAGE + 2000000) { int v = hit - HIT_PAGE - 2000000; g->ch = v / 1000; struct prog *pr = &chans[g->ch].pg[v % 1000]; g->ft = pr->start > time(NULL) ? pr->start : time(NULL); }
	else if (hit >= HIT_PAGE + 1000000) g->ch = hit - HIT_PAGE - 1000000;
}
static bool guide_click(struct page *p, int hit, double x, double y, double now) { guide_motion(p, hit, x, y, now); if (hit >= HIT_PAGE + 1000000) { guide_tune(p); return true; } return false; }
static void guide_wheel(struct page *p, int dir, double now) { (void)now; guide_key(p, dir > 0 ? XKB_KEY_Down : XKB_KEY_Up, true, now); }
static void guide_free(struct page *p) { free(p->d); }
static const struct page_ops guide_ops = { .draw = guide_draw, .key = guide_key, .motion = guide_motion, .click = guide_click, .wheel = guide_wheel, .free = guide_free };
static void tv_guide(void) {
	struct guide *g = calloc(1, sizeof *g); g->ch = cur_chan > 0 ? cur_chan : 0; g->ft = time(NULL); g->t0 = floor30(g->ft); g->top = g->ch > 3 ? g->ch - 3 : 0;
	struct page *p = page_new(&guide_ops, g, "guide"); p->overlay = true; page_push(p);
}

/* ---------- radio ---------- */
struct station { char *name, *url, *tags, *uuid; };
static struct station *stations; static int n_stations; static volatile int radio_state;
static void *radio_thread(void *a) {
	(void)a;
	const char *lang = getenv("LANG"); char cc[3] = "IT"; if (lang && strlen(lang) >= 5 && lang[2] == '_') { cc[0] = lang[3]; cc[1] = lang[4]; }
	char file[1200]; cache_file(file, sizeof file, "radio.json");
	if (!fresh(file, 24 * 3600)) {
		char url[400]; snprintf(url, sizeof url, "https://all.api.radio-browser.info/json/stations/bycountrycodeexact/%s?order=clickcount&reverse=true&limit=150&hidebroken=true", cc);
		if (fetch(url, file) != 0) { snprintf(url, sizeof url, "https://de1.api.radio-browser.info/json/stations/bycountrycodeexact/%s?order=clickcount&reverse=true&limit=150&hidebroken=true", cc); fetch(url, file); }
	}
	JsonParser *jp = json_parser_new();
	if (!json_parser_load_from_file(jp, file, NULL) || !JSON_NODE_HOLDS_ARRAY(json_parser_get_root(jp))) { g_object_unref(jp); radio_state = 3; request_redraw(); return NULL; }
	JsonArray *arr = json_node_get_array(json_parser_get_root(jp)); int n = json_array_get_length(arr);
	struct station *v = calloc(n ? n : 1, sizeof *v); int k = 0;
	for (int i = 0; i < n; i++) {
		JsonObject *o = json_array_get_object_element(arr, i);
		const char *nm = json_object_has_member(o, "name") ? json_object_get_string_member(o, "name") : NULL;
		const char *u = json_object_has_member(o, "url_resolved") ? json_object_get_string_member(o, "url_resolved") : NULL;
		if (!nm || !u || !*u) continue;
		v[k].name = g_strstrip(g_strdup(nm)); v[k].url = g_strdup(u);
		v[k].tags = g_strdup(json_object_has_member(o, "tags") ? json_object_get_string_member(o, "tags") : "");
		v[k].uuid = g_strdup(json_object_has_member(o, "stationuuid") ? json_object_get_string_member(o, "stationuuid") : u);
		k++;
	}
	g_object_unref(jp);
	stations = v; n_stations = k; radio_state = k ? 2 : 3; request_redraw();
	return NULL;
}
/* the stations played, newest first, as "recent" (radio_recent: name\x1furl lines joined with \x1e) */
static void recent_add(const char *name, const char *url) {
	char *b = calloc(1, 4096); snprintf(b, 4096, "%s\x1f%s", name, url);
	const char *old = cfg_get("radio_recent", ""); char *cp = strdup(old); int n = 1;
	for (char *s = strtok(cp, "\x1e"); s && n < 12; s = strtok(NULL, "\x1e")) { char *us = strchr(s, '\x1f'); if (us && !strcmp(us + 1, url)) continue; strncat(b, "\x1e", 4095 - strlen(b)); strncat(b, s, 4095 - strlen(b)); n++; }
	cfg_set("radio_recent", b); cfg_save(); free(cp); free(b);
}
struct rpage { int piv, focus, scroll; struct station rec[12]; int n_rec; };
static void rpage_recent(struct rpage *r) {
	for (int i = 0; i < r->n_rec; i++) { free(r->rec[i].name); free(r->rec[i].url); }
	r->n_rec = 0; char *cp = strdup(cfg_get("radio_recent", ""));
	for (char *s = strtok(cp, "\x1e"); s && r->n_rec < 12; s = strtok(NULL, "\x1e")) { char *us = strchr(s, '\x1f'); if (!us) continue; *us = 0; r->rec[r->n_rec].name = strdup(s); r->rec[r->n_rec].url = strdup(us + 1); r->rec[r->n_rec].tags = NULL; r->n_rec++; }
	free(cp);
}
static int rcount(struct rpage *r) { return r->piv == 0 ? n_stations : r->n_rec; }
static struct station *rget(struct rpage *r, int i) { return r->piv == 0 ? &stations[i] : &r->rec[i]; }
static void radio_draw(cairo_t *cr, struct page *p, double now) {
	(void)now; struct rpage *r = p->d;
	draw_page_title(cr, "radio", 1);
	/* the two pivots, as the VM's "sources" / "presets" */
	static const char *const pv[2] = { "stations", "recent" };
	int w0, h; text_size(cr, F_SEMI, 22, pv[r->piv], &w0, &h);
	draw_text_w(cr, F_SEMI, 22, pv[r->piv], 224, 160 - h / 2.0, 0, 0, offwhite, 1);
	cairo_surface_t *la = img("Pivot.Arrow.Left.NoFocus"), *ra = img("Pivot.Arrow.Right.NoFocus");
	draw_img(cr, la, 224 - 22, 154, 12, 14, 1); draw_img(cr, ra, 224 + w0 + 10, 154, 12, 14, 1);
	draw_text_w(cr, F_REG, 18, pv[!r->piv], 224 + w0 + 65, 160 - 13, 0, 0, mediumblue, 1);
	add_hit(224 + w0 + 60, 140, 120, 40, HIT_PAGE + 900);
	int n = rcount(r);
	if (r->piv == 0 && radio_state != 2) { draw_text_w(cr, F_REG, 24, radio_state == 3 ? "No Services Found" : "Looking for stations...", 224, 215, 0, 0, offwhite, 1); return; }
	if (!n) { draw_text_w(cr, F_REG, 24, "The stations you play appear here.", 224, 215, 0, 0, offwhite, 1); return; }
	if (r->focus < r->scroll) r->scroll = r->focus; if (r->focus >= r->scroll + 10) r->scroll = r->focus - 9;
	static const int gg[4] = { 7, 7, 7, 7 };
	for (int i = r->scroll; i < n && i < r->scroll + 10; i++) {
		double y = 222 + (i - r->scroll) * 44; bool f = i == r->focus; struct station *s = rget(r, i);
		if (f) draw_btn(cr, 1, 215, y - 21, 760, 42, 1);
		draw_text_w(cr, f ? F_SEMI : F_REG, 20, s->name, 224, y - 13, 380, 0, offwhite, 1);
		if (s->tags) draw_text_w(cr, F_REG, 16, s->tags, 620, y - 10, 340, 0, lightblue, 1);
		add_hit(215, y - 22, 760, 44, HIT_PAGE + i);
	}
	char c[32]; snprintf(c, sizeof c, "%d", r->focus + 1); char t[32]; snprintf(t, sizeof t, "| %d", n);
	draw_text_w(cr, F_SEMI, 18, c, 900, 670, 0, 2, offwhite, 1); draw_text_w(cr, F_SEMI, 18, t, 906, 670, 0, 0, lightblue, 1);
}
static void radio_play(struct rpage *r) {
	if (r->focus >= rcount(r)) return;
	struct station *s = rget(r, r->focus);
	char name[300], url[1500]; snprintf(name, sizeof name, "%s", s->name); snprintf(url, sizeof url, "%s", s->url);
	sound("select_a"); play_stream_audio(url, name, "Internet radio"); recent_add(name, url);
	if (r->piv == 1) rpage_recent(r);
	open_now_playing();
}
static bool radio_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct rpage *r = p->d; if (!down) return false; int n = rcount(r);
	switch (sym) {
	case XKB_KEY_Left: case XKB_KEY_Right: r->piv = !r->piv; r->focus = r->scroll = 0; if (r->piv) rpage_recent(r); sound("focus_a"); return true;
	case XKB_KEY_Up: if (r->focus > 0) { r->focus--; sound("focus_a"); } return true;
	case XKB_KEY_Down: if (r->focus < n - 1) { r->focus++; sound("focus_a"); } return true;
	case XKB_KEY_Page_Down: r->focus = r->focus + 10 < n ? r->focus + 10 : (n ? n - 1 : 0); return true;
	case XKB_KEY_Page_Up: r->focus = r->focus > 10 ? r->focus - 10 : 0; return true;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: radio_play(r); return true;
	default: return false;
	}
}
static void radio_motion(struct page *p, int hit, double x, double y, double now) { (void)x; (void)y; (void)now; struct rpage *r = p->d; if (hit >= HIT_PAGE && hit < HIT_PAGE + 900) r->focus = hit - HIT_PAGE; }
static bool radio_click(struct page *p, int hit, double x, double y, double now) {
	struct rpage *r = p->d;
	if (hit == HIT_PAGE + 900) { radio_key(p, XKB_KEY_Right, true, now); return true; }
	radio_motion(p, hit, x, y, now); if (hit >= HIT_PAGE) { radio_play(r); return true; } return false;
}
static void radio_free(struct page *p) { struct rpage *r = p->d; for (int i = 0; i < r->n_rec; i++) { free(r->rec[i].name); free(r->rec[i].url); } free(r); }
static const struct page_ops radio_ops = { .draw = radio_draw, .key = radio_key, .motion = radio_motion, .click = radio_click, .free = radio_free };
void open_radio(void) {
	if (radio_state == 0 || radio_state == 3) { radio_state = 1; pthread_t t; pthread_create(&t, NULL, radio_thread, NULL); pthread_detach(t); }
	struct rpage *r = calloc(1, sizeof *r); rpage_recent(r);
	page_push(page_new(&radio_ops, r, "radio"));
}

/* ---------- Settings > TV > Channel Lists: your own lists of channels (M3U), from an address or a file ---------- */
static struct ulist set_ul[16]; static int set_nu; static char set_labels[16][260];
struct newlist { char src[1500]; };
static void lists_page(void);
static void list_removed(int choice, void *u) {
	int i = (int)(intptr_t)u; if (choice != 0 || i >= set_nu) return;
	memmove(&set_ul[i], &set_ul[i + 1], (set_nu - i - 1) * sizeof *set_ul); set_nu--;
	save_lists(set_ul, set_nu); iptv_reload(); page_pop(); lists_page();
}
static void list_pick(void *u) {
	int i = (int)(intptr_t)u; char m[1800]; snprintf(m, sizeof m, "Remove \"%s\" (%s) from your channel lists?", set_ul[i].name, set_ul[i].src);
	dialog_show("CHANNEL LISTS", m, "Yes", "No", list_removed, u);
}
static void list_named(const char *name, void *u) {
	struct newlist *nl = u;
	if (set_nu < 16) { snprintf(set_ul[set_nu].name, sizeof set_ul[0].name, "%s", *name ? name : "My channels"); snprintf(set_ul[set_nu].src, sizeof set_ul[0].src, "%s", nl->src); set_nu++; save_lists(set_ul, set_nu); iptv_reload(); }
	free(nl); page_pop(); lists_page();
}
static void ask_name(struct newlist *nl) {
	const char *b = strrchr(nl->src, '/'); char def[200]; snprintf(def, sizeof def, "%s", b && b[1] ? b + 1 : "My channels"); char *d = strrchr(def, '.'); if (d && d != def) *d = 0;
	text_prompt("channel lists", "A name for this list (it shows as the channels' group in the guide):", def, false, list_named, nl);
}
static void got_address(const char *addr, void *u) {
	(void)u; char a[1500]; snprintf(a, sizeof a, "%s", addr); g_strstrip(a); if (!*a) return;
	struct newlist *nl = calloc(1, sizeof *nl);
	if (strncmp(a, "http://", 7) && strncmp(a, "https://", 8)) snprintf(nl->src, sizeof nl->src, "http://%s", a); else snprintf(nl->src, sizeof nl->src, "%s", a);
	ask_name(nl);
}
static void add_address(void *u) { (void)u; text_prompt("channel lists", "The address of the list of channels (an M3U or M3U8 playlist):", "https://", false, got_address, NULL); }
static void add_file(void *u) {
	(void)u;
	FILE *f = popen("wayhorn-dialog --file-selection --title='Choose a list of channels (M3U)' --file-filter='Playlists | *.m3u *.m3u8 *.M3U *.M3U8' 2>/dev/null", "r");
	char path[1500] = ""; if (f) { if (fgets(path, sizeof path, f)) path[strcspn(path, "\n")] = 0; pclose(f); }
	if (!path[0]) return;
	struct newlist *nl = calloc(1, sizeof *nl); snprintf(nl->src, sizeof nl->src, "%s", path); ask_name(nl);
}
static void lists_page(void) {
	set_nu = user_lists(set_ul, 16);
	void *m = menu_open("settings", "CHANNEL LISTS");
	for (int i = 0; i < set_nu && i < 13; i++) { snprintf(set_labels[i], sizeof set_labels[i], "%s", set_ul[i].name); menu_item(m, set_labels[i], list_pick, (void *)(intptr_t)i); }
	menu_item(m, "Add a List from an Address...", add_address, NULL);
	menu_item(m, "Add a List from a File...", add_file, NULL);
}
void tv_lists_settings(void) { lists_page(); }

/* ---------- recording live TV (the transport bar's Record, R / Ctrl+R) ----------
 * ffmpeg copies the stream as it comes (no re-encoding) into Recorded TV as "<programme> - <channel> - <date>.ts",
 * until the programme ends by the guide (plus two minutes), or an hour without one; Record again stops it. The
 * recording goes on when you change channel or leave live TV. */
static pid_t rec_pid; static char rec_title[300], rec_file[2048]; static bool rec_stopped;
const char *tv_recording_title(void) { return rec_title; }
bool tv_recording(void) {
	if (rec_pid > 0) {
		int st; pid_t r = waitpid(rec_pid, &st, WNOHANG);
		if (r == rec_pid || (r < 0 && errno == ECHILD)) {
			rec_pid = 0; lib_rescan();
			struct stat sb; bool ok = stat(rec_file, &sb) == 0 && sb.st_size > 100000;
			if (!ok) { unlink(rec_file); if (!rec_stopped) dialog_show("RECORD", "The recording could not be made: the channel's stream could not be saved.", "OK", NULL, NULL, NULL); }
		}
	}
	return rec_pid > 0;
}
void tv_record_toggle(void) {
	if (tv_recording()) { kill(rec_pid, SIGINT); rec_stopped = true; sound("select_a"); return; }   /* ffmpeg closes the file properly on SIGINT */
	if (cur_chan < 0 || cur_chan >= n_chans) { sound("error_a"); return; }
	struct chan *c = &chans[cur_chan];
	if (c->youtube) { dialog_show("RECORD", "This channel cannot be recorded.", "OK", NULL, NULL, NULL); return; }
	time_t now = time(NULL); struct prog *p = prog_at(cur_chan, now);
	long secs = p ? (long)(p->stop - now) + 120 : 3600; if (secs < 300) secs = 300; if (secs > 6 * 3600) secs = 6 * 3600;
	char roots[16][1024]; if (lib_roots(ROOT_RECTV, roots, 16) < 1) { sound("error_a"); return; }
	char t[1100]; snprintf(t, sizeof t, "%s", roots[0]); for (char *q = t + 1; *q; q++) if (*q == '/') { *q = 0; mkdir(t, 0755); *q = '/'; } mkdir(t, 0755);
	struct tm tm; localtime_r(&now, &tm); char d[32]; strftime(d, sizeof d, "%Y-%m-%d %H.%M", &tm);
	snprintf(rec_title, sizeof rec_title, "%s", p ? p->title : c->name);
	char name[600]; snprintf(name, sizeof name, "%s - %s - %s", rec_title, c->name, d);
	for (char *q = name; *q; q++) if (*q == '/' || *q == '\\' || *q == ':' || *q == '*' || *q == '?' || *q == '"' || *q == '<' || *q == '>' || *q == '|') *q = '-';
	snprintf(rec_file, sizeof rec_file, "%s/%s.ts", roots[0], name);
	char dur[32]; snprintf(dur, sizeof dur, "%ld", secs);
	char meta1[400], meta2[600]; snprintf(meta1, sizeof meta1, "title=%s", rec_title); snprintf(meta2, sizeof meta2, "comment=%s%s%s", c->name, p && p->desc ? " - " : "", p && p->desc ? p->desc : "");
	pid_t pid = fork();
	if (pid == 0) {
		setsid(); int fd = open("/dev/null", O_RDWR); if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); }
		execlp("ffmpeg", "ffmpeg", "-nostdin", "-loglevel", "error", "-y", "-user_agent", "Mozilla/5.0", "-i", c->url, "-c", "copy", "-t", dur,
			"-metadata", meta1, "-metadata", meta2, "-f", "mpegts", rec_file, (char *)NULL);
		_exit(127);
	}
	if (pid < 0) { sound("error_a"); return; }
	rec_pid = pid; rec_stopped = false; sound("select_a");
}

/* ---------- for the remote: the Guide button and the digits ---------- */
void open_tv_guide(void) {
	if (tv_state == 2 && n_chans) tv_guide();
	else { guide_pending = true; open_live_tv(); }              /* the list first: live TV, and the guide over it once tuned */
}
bool tv_tune_number(int num) {
	if (tv_state != 2) return false;
	for (int i = 0; i < n_chans; i++) if (chans[i].num == num) { tv_tune(i); return true; }
	return false;
}
