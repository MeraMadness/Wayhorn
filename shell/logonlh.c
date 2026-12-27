/* The Longhorn builds' logon and lock screens: see logonlh.h */
#define _GNU_SOURCE
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "logon.h"
#include "logonlh.h"
#include "ui.h"

static enum lh_kind kind; static char base[1100]; static bool blue, cover;     /* blue: 4029, the others of its family are grey; cover: a fan-made one with a photo-like background, cropped rather than stretched */
enum lh_kind lh_look(void) { return kind; }
bool lh_photo(void) { return kind == LH_PANEL && cover; }

/* the "look" file: panel, panel-blue, panel-glass (tools/longhorn-logon.py), xp or flag */
static bool load_look(const char *dir) {
	char p[1200], l[32] = ""; snprintf(p, sizeof p, "%s/look", dir);
	FILE *f = fopen(p, "r"); if (!f) return false;
	if (fgets(l, sizeof l, f)) l[strcspn(l, "\r\n")] = 0;
	fclose(f);
	kind = !strncmp(l, "panel", 5) ? LH_PANEL : !strcmp(l, "xp") ? LH_XP : !strcmp(l, "flag") ? LH_FLAG : LH_NONE;
	blue = !strcmp(l, "panel-blue"); cover = !strcmp(l, "panel-glass");
	snprintf(base, sizeof base, "%s", dir);
	return kind != LH_NONE;
}
bool lh_load(const char *dir) {
	if (dir) return load_look(dir);
	const char *h = getenv("HOME"), *x = getenv("XDG_CONFIG_HOME"); char p[1100], l[1100], st[1024] = ""; bool off = false;
	if (x && *x) snprintf(p, sizeof p, "%s/wayhorn/appearance", x); else snprintf(p, sizeof p, "%s/.config/wayhorn/appearance", h ? h : "");
	FILE *f = fopen(p, "r"); if (!f) return false;
	while (fgets(l, sizeof l, f)) {
		l[strcspn(l, "\r\n")] = 0;
		if (!strncmp(l, "visual_style=", 13)) snprintf(st, sizeof st, "%s", l + 13);
		else if (!strcmp(l, "scheme=classic")) off = true;
	}
	fclose(f);
	{ char *b = strrchr(p, '/'); snprintf(b, sizeof p - (size_t)(b - p), "/logon");      /* the word "vista" there: Vista's screens with every theme */
	  f = fopen(p, "r"); if (f) { if (fgets(l, sizeof l, f) && !strncasecmp(l, "vista", 5)) off = true; fclose(f); } }
	if (off || !st[0]) return false;
	snprintf(p, sizeof p, "%s/assets/logonui", st);
	return load_look(p);
}
bool lh_load_newest(void) {
	char best[600] = ""; time_t t = 0; struct passwd *p; struct stat d, st;
	setpwent();
	while ((p = getpwent())) {
		if (p->pw_uid < 1000 || p->pw_uid >= 60000) continue;
		char a[500], b[600]; snprintf(a, sizeof a, "/var/lib/wayhorn/faces/%s.logon", p->pw_name); snprintf(b, sizeof b, "%s/look", a);
		if (lstat(a, &d) || !S_ISDIR(d.st_mode) || d.st_uid != p->pw_uid || lstat(b, &st) || !S_ISREG(st.st_mode) || st.st_uid != p->pw_uid) continue;   /* anybody can write there */
		if (st.st_mtime >= t) { t = st.st_mtime; snprintf(best, sizeof best, "%s", a); }
	}
	endpwent();
	return best[0] && load_look(best);
}

static cairo_surface_t *art(const char *name) {
	static struct { char n[24]; cairo_surface_t *s; } c[32]; static int n;
	for (int i = 0; i < n; i++) if (!strcmp(c[i].n, name)) return c[i].s;
	char p[1200]; struct stat st; snprintf(p, sizeof p, "%s/%s.png", base, name);
	cairo_surface_t *s = stat(p, &st) == 0 && S_ISREG(st.st_mode) && st.st_size < 16 << 20 ? cairo_image_surface_create_from_png(p) : NULL;
	if (s && cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (n < 32) { snprintf(c[n].n, sizeof c[n].n, "%s", name); c[n++].s = s; }
	return s;
}
static void put(cairo_t *cr, cairo_surface_t *im, double x, double y) { if (im) { cairo_set_source_surface(cr, im, x, y); cairo_paint(cr); } }
static void fit(cairo_t *cr, cairo_surface_t *im, double x, double y, double w, double h) {
	if (!im) return;
	cairo_save(cr); cairo_rectangle(cr, x, y, w, h); cairo_clip(cr); cairo_translate(cr, x, y);
	cairo_scale(cr, w / cairo_image_surface_get_width(im), h / cairo_image_surface_get_height(im));
	cairo_set_source_surface(cr, im, 0, 0); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); cairo_paint(cr); cairo_restore(cr);
}
static void nine(cairo_t *cr, cairo_surface_t *im, double x, double y, double w, double h, double l, double t, double r, double b) {
	if (!im) return;
	double iw = cairo_image_surface_get_width(im), ih = cairo_image_surface_get_height(im);
	double sx[4] = { 0, l, iw - r, iw }, sy[4] = { 0, t, ih - b, ih }, dx[4] = { x, x + l, x + w - r, x + w }, dy[4] = { y, y + t, y + h - b, y + h };
	for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) {
		double sw = sx[i + 1] - sx[i], sh = sy[j + 1] - sy[j], dw = dx[i + 1] - dx[i], dh = dy[j + 1] - dy[j];
		if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) continue;
		cairo_save(cr); cairo_rectangle(cr, dx[i], dy[j], dw, dh); cairo_clip(cr);
		cairo_translate(cr, dx[i], dy[j]); cairo_scale(cr, dw / sw, dh / sh); cairo_set_source_surface(cr, im, -sx[i], -sy[j]);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST); cairo_paint(cr); cairo_restore(cr);
	}
}
static void box(cairo_t *cr, double x, double y, double w, double h, unsigned rgb, double a) {
	cairo_set_source_rgba(cr, (rgb >> 16) / 255., (rgb >> 8 & 255) / 255., (rgb & 255) / 255., a); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
}
/* DirectUI's FontStyle: Shadow is a soft dark copy one pixel down and right */
static void text(cairo_t *cr, const char *font, const char *t, double x, double y, double w, int align, unsigned rgb, double a, bool shadow) {
	if (shadow) ui_text(cr, font, t, x + 1, y + 1, w, align, 0, 0, 0, 0.5 * a, false);
	ui_text(cr, font, t, x, y, w, align, (rgb >> 16) / 255., (rgb >> 8 & 255) / 255., (rgb & 255) / 255., a, false);
}

/* what can be clicked, as it was drawn on a screen of each size */
static struct boxes { int w, h, n; struct { double x, y, w, h; struct lh_hot t; } b[40]; } sets[6], *cur;
static void begin(int w, int h) {
	static int next; cur = NULL;
	for (int i = 0; i < 6; i++) if (sets[i].w == w && sets[i].h == h) cur = &sets[i];
	if (!cur) { cur = &sets[next++ % 6]; cur->w = w; cur->h = h; }
	cur->n = 0;
}
static void hit(double x, double y, double w, double h, enum lh_hit k, int idx) {
	if (cur->n < 40) { cur->b[cur->n].x = x; cur->b[cur->n].y = y; cur->b[cur->n].w = w; cur->b[cur->n].h = h; cur->b[cur->n++].t = (struct lh_hot){ k, idx }; }
}
struct lh_hot lh_at(int w, int h, double px, double py) {
	for (int i = 0; i < 6; i++) if (sets[i].w == w && sets[i].h == h)
		for (int j = sets[i].n - 1; j >= 0; j--)                    /* the menu is drawn last and lies on top */
			if (px >= sets[i].b[j].x && px < sets[i].b[j].x + sets[i].b[j].w && py >= sets[i].b[j].y && py < sets[i].b[j].y + sets[i].b[j].h) return sets[i].b[j].t;
	return (struct lh_hot){ LHH_NONE, 0 };
}
static bool is(const struct lh_hot *h, enum lh_hit k, int idx) { return h->k == k && h->idx == idx; }
static bool lit(const struct lh_state *s, enum lh_hit k) { return is(&s->hot, k, 0) || is(&s->focus, k, 0); }

static void dots(cairo_t *cr, double x, double y, double h, size_t n, size_t max) {
	if (n > max) n = max;
	bool sel = logon_pw_selected && n;
	if (sel) box(cr, x - 3, y + 4, n * 7 + 3, h - 8, 0x3399ff, 1);
	for (size_t i = 0; i < n; i++) { cairo_new_path(cr); cairo_arc(cr, x + 3 + i * 7, y + h / 2, 2.8, 0, 2 * M_PI); if (sel) cairo_set_source_rgb(cr, 1, 1, 1); else cairo_set_source_rgb(cr, 0, 0, 0); cairo_fill(cr); }
	if (logon_caret_on && !sel) box(cr, x + n * 7, y + 5, 1, h - 10, 0, 1);
}
/* the menu the arrow opens: these builds show a plain Windows menu */
static void menu(cairo_t *cr, const struct lh_state *s, double x, double y) {
	static const char *t[2] = { "Restart", "Shut Down" };
	box(cr, x + 3, y + 3, 130, 50, 0, 0.35); box(cr, x, y, 130, 50, 0x808080, 1); box(cr, x + 1, y + 1, 128, 48, 0xffffff, 1);
	hit(x, y, 130, 50, LHH_NONE, 0);
	for (int i = 0; i < 2; i++) {
		bool h = s->hot.k == (i ? LHH_SHUTDOWN : LHH_RESTART);
		if (h) box(cr, x + 3, y + 3 + i * 22, 124, 22, 0x316ac5, 1);
		text(cr, logon_font_9, t[i], x + 22, y + 5 + i * 22, 100, 0, h ? 0xffffff : 0, 1, false);
		hit(x + 3, y + 3 + i * 22, 124, 22, i ? LHH_SHUTDOWN : LHH_RESTART, 0);
	}
}
/* a caption that lights up under the pointer (ARGB(64,255,255,255)), with a picture before it in the later builds */
static double label(cairo_t *cr, const struct lh_state *s, const char *font, const char *t, cairo_surface_t *im, double x, double y, double h, enum lh_hit k) {
	double iw = im ? cairo_image_surface_get_width(im) + 4 : 0, w = 6 + iw + ceil(ui_text_width(font, t)), fh = !strcmp(font, logon_font_mid) ? 22 : 18;
	if (lit(s, k) && !im) box(cr, x, y, w, h, 0xffffff, 0.25);
	if (im) put(cr, im, x + 3, y + floor((h - cairo_image_surface_get_height(im)) / 2));
	text(cr, font, t, x + 3 + iw, y + floor((h - fh) / 2) - 1, w, 0, 0xffffff, 1, true);
	hit(x, y, w, h, k, 0);
	return w;
}
static void options(cairo_t *cr, const struct lh_state *s, double cx, double y, double h, bool pics) {
	const char *f = pics ? logon_font_mid : logon_font_small;
	if (s->message) { double w = ceil(ui_text_width(f, "OK")) + 6; label(cr, s, f, "OK", NULL, floor(cx - w / 2), y, h, LHH_OK); return; }
	cairo_surface_t *is = pics ? art(lit(s, LHH_SWITCH) ? "switch_h" : "switch_n") : NULL, *ip = pics ? art(lit(s, LHH_POWER) ? "power_h" : "power_n") : NULL;
	double pic = pics ? 40 : 0, a = s->sw ? ceil(ui_text_width(f, "Switch User")) + 6 + pic : 0, b = s->power ? ceil(ui_text_width(f, "Shut Down")) + 6 + pic : 0;
	double c = s->power ? 16 : 0, gap = s->sw && s->power ? 80 : 0, x = floor(cx - (a + b + c + gap) / 2);
	if (s->sw) label(cr, s, f, "Switch User", is, x, y, h, LHH_SWITCH);
	if (!s->power) return;
	x += a + gap; label(cr, s, f, "Shut Down", ip, x, y, h, LHH_POWER); label(cr, s, f, ">", NULL, x + b, y + (h > 40 ? (h - 24) / 2 : 0), h > 40 ? 24 : h, LHH_ARROW);
	if (s->menu) menu(cr, s, x + b, y + floor(h / 2) - 54);
}
/* the message with its picture, wrapped */
static void message(cairo_t *cr, const char *m, double x, double y, double w, unsigned rgb, bool shadow) {
	char l[4][160]; int n = 0; const char *p = m; l[0][0] = 0;
	while (*p && n < 4) {                                           /* greedy, by words */
		size_t k = strcspn(p, " "); char t[330]; snprintf(t, sizeof t, "%s%s%.*s", l[n], l[n][0] ? " " : "", (int)(k < 150 ? k : 150), p);
		if (l[n][0] && ui_text_width(logon_font_small, t) > w) { if (++n < 4) l[n][0] = 0; continue; }
		snprintf(l[n], sizeof l[n], "%.159s", t); p += k; while (*p == ' ') p++;
	}
	if (n > 3) n = 3;
	for (int i = 0; i <= n; i++) text(cr, logon_font_small, l[i], x, y + i * 19, w + 10, 0, rgb, 1, shadow);
}

/* 4029, 4053, 4074 and, with bigger tiles and no window, Beta 1 and 5259: one column of users, the chosen one opens */
static void column(cairo_t *cr, const struct lh_state *s, double x, double y, double rowh, int vis) {
	bool flag = kind == LH_FLAG; unsigned ink = flag ? 0xffffff : blue ? 0x023b8a : 0;
	int at = s->sel >= 0 ? s->sel : s->cursor, first = at >= vis ? at - vis + 1 : 0;
	for (int k = 0; k < vis && first + k < s->n; k++) {
		int i = first + k; bool on = i == s->sel, hot = is(&s->hot, LHH_TILE, i), key = s->sel < 0 && s->focus.k == LHH_NONE && i == s->cursor;
		double yy = y + k * rowh, sz = flag ? (on ? 82 : 62) : on ? 72 : 52, px = x + (on ? 0 : 10), py = yy + floor((rowh - sz) / 2);
		if (!on) hit(px, yy, 430 - (px - x), rowh, LHH_TILE, i);
		cairo_surface_t *pic = s->pic(i), *fr = art("frame"); if (!pic) pic = art("user"); if (!pic) pic = logon_art("user");   /* 5259 has none of its own */
		if (flag) { fit(cr, pic, px + (on ? 9 : 8), py + (on ? 7 : 6), on ? 59 : 43, on ? 60 : 44); fit(cr, fr, px, py, sz, on ? 83 : 62); }
		else { nine(cr, fr, px, py, sz, sz, 3, 3, 3, 3); fit(cr, pic, px + 3, py + 3, sz - 6, sz - 6); }
		double tx = px + sz + (on ? flag ? 17 : 15 : 25); const char *nf = flag || on ? "Segoe UI 16" : "Segoe UI 14";
		if (!strstr(ui_font, "Segoe")) nf = logon_font_name;
		if (!on) { text(cr, nf, s->name(i), tx, yy + floor(rowh / 2) - 16, 300, 0, ink, 1, flag);
			if (hot || key) box(cr, tx, yy + floor(rowh / 2) + 15, ceil(fmin(300, ui_text_width(nf, s->name(i)))), 1, ink, 1);
			continue; }
		double top = yy + floor(rowh / 2) - (s->note ? 44 : 38);
		text(cr, nf, s->name(i), tx, top, 300, 0, ink, 1, flag);
		if (s->note) { text(cr, logon_font_9, s->note, tx + 3, top + 28, 200, 0, ink, 1, flag); top += 14; }
		double fy = top + (flag ? 36 : 40);
		if (flag) nine(cr, logon_art("tb_focus"), tx, fy, 225, 25, 4, 4, 4, 4); else nine(cr, art("edit"), tx, fy, 225, 25, 3, 3, 3, 3);
		dots(cr, tx + 8, fy, 25, s->chars, 29);
		bool go = is(&s->hot, LHH_GO, 0); double gx = tx + (flag ? 231 : 225), gy = fy + (flag ? -3 : -9), gw = flag ? 30 : 42, gh = flag ? 30 : 43;
		put(cr, art(flag && go ? s->down ? "go_p" : "go_h" : "go"), gx + (!flag && go && s->down), gy + (!flag && go && s->down));
		hit(gx, gy, gw, gh, LHH_GO, 0);
	}
}
static void draw_panel(cairo_t *cr, int w, int h, const struct lh_state *s) {
	cairo_surface_t *bg = art("bg"), *logo = art("flag");
	if (bg && cover) {
		double iw = cairo_image_surface_get_width(bg), ih = cairo_image_surface_get_height(bg), k = fmax(w / iw, h / ih);
		box(cr, 0, 0, w, h, 0, 1); fit(cr, bg, (w - iw * k) / 2, (h - ih * k) / 2, iw * k, ih * k);
	} else if (bg) fit(cr, bg, 0, 0, w, h); else box(cr, 0, 0, w, h, 0, 1);
	double cx = floor(w / 2.);
	if (s->status) {                                               /* the window is gone, the flag and the text stay */
		double y = floor(h / 2. - 60); put(cr, logo, cx - 37, y + (blue ? 40 : 0)); text(cr, logon_font_name, s->status, 0, y + (blue ? 0 : 90), w, 1, 0xffffff, 1, false); return;
	}
	int fits = (int)((h - 95 - 89) / 88); if (fits < 2) fits = 2;
	int vis = s->n < 2 ? 2 : s->n > fits ? fits : s->n;            /* the window holds two; more make it taller */
	double wh = 302 + (vis - 2) * 88, x = floor(cx - 266), top = floor((h - 95 - wh) / 2), y = blue ? top : top + 95;
	put(cr, logo, cx - 37, blue ? y + wh + 10 : top + 10);
	nine(cr, art("panel"), x, y, 533, wh, 265, 234, 265, 67);
	text(cr, logon_font_name, s->message ? "Logon Message" : s->note ? "Computer Locked" : s->n > 1 ? "Click your user name" : "Welcome", x, y + 11, 533, 1, 0xffffff, 1, true);
	if (s->message) { put(cr, logon_art("dlg_error"), x + 64, y + 130); message(cr, s->message, x + 110, y + 136, 350, 0, false); }
	else { int shown = s->n < vis ? s->n : vis; column(cr, s, x + 56, y + 54 + floor((wh - 89 - shown * 88) / 2), 88, vis); }
	options(cr, s, cx, y + wh - 33, 26, false);
}
static void draw_flag(cairo_t *cr, int w, int h, const struct lh_state *s) {
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, h);
	cairo_pattern_add_color_stop_rgb(g, 0, 0, 132 / 255., 217 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 0, 36 / 255., 58 / 255.);
	cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g);
	put(cr, art("flag"), 0, 0);
	double cx = floor(w / 2.), area = h - 100;
	if (s->status) { text(cr, logon_font_name, s->status, 0, floor(area / 2) - 14, w, 1, 0xffffff, 1, true); return; }
	int fits = (int)((area - 60) / 100); if (fits < 2) fits = 2;
	int vis = s->n < 2 ? 2 : s->n > fits ? fits : s->n, shown = s->n < vis ? s->n : vis;
	double wh = 54 + vis * 100, y = floor((area - wh) / 2), x = cx - 268;
	text(cr, logon_font_name, s->message ? "" : s->note ? "This computer is locked" : s->n > 1 ? "Click your user name" : "Welcome", x, y + 11, 536, 1, 0xffffff, 1, true);
	if (s->message) { put(cr, logon_art("dlg_error"), x + 64, y + 100); message(cr, s->message, x + 110, y + 106, 350, 0xffffff, true); }
	else column(cr, s, x + 56, y + 54 + floor((vis - shown) * 50), 100, vis);
	options(cr, s, cx, h - 100, 98, true);
}

/* 5048 still had Windows XP's welcome screen */
static void draw_xp(cairo_t *cr, int w, int h, const struct lh_state *s) {
	const double bot = 96; double cx = floor(w / 2.), ch = h - 82 - bot, cy = 82 + floor(ch / 2);
	box(cr, 0, 0, w, h, 0x5a7edc, 1); put(cr, art("bg"), 0, 82);
	box(cr, 0, 0, w, 80, 0x00309c, 1); fit(cr, art("line_top"), 0, 80, w, 2);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, w, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, 57 / 255., 52 / 255., 173 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 0, 48 / 255., 156 / 255.);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, h - bot, w, bot); cairo_fill(cr); cairo_pattern_destroy(g);
	fit(cr, art("line_bottom"), 0, h - bot, w, 3);
	bool franklin = ui_text_width("Franklin Gothic Medium Italic 36", "welcome") != ui_text_width("Tahoma Bold Italic 36", "welcome");
	if (s->status) {
		char low[80]; snprintf(low, sizeof low, "%s", s->status); if (!strcmp(low, "Welcome")) low[0] = 'w';
		const char *f = franklin ? "Franklin Gothic Medium Italic 36" : "Tahoma Bold Italic 34";
		double tw = ui_text_width(f, low); text(cr, f, low, cx - 20 - tw, cy - 29, tw + 20, 0, 0x3151b5, 1, false); text(cr, f, low, cx - 22 - tw, cy - 32, tw + 20, 0, 0xeff7ff, 1, false);
	} else {
		put(cr, art("logo"), cx - 157, cy - 68);
		const char *help = s->message ? "" : s->note ? "This computer is locked" : "To begin, click your user name"; double tw = ui_text_width(logon_font_mid, help);
		text(cr, logon_font_mid, help, cx - 40 - tw, cy + 38, tw + 10, 0, 0xeff7ff, 1, false);
	}
	fit(cr, art("line_mid"), cx, cy - 170, 1, 340);
	double x = cx + 27, pw = 352;
	if (s->message) {
		put(cr, logon_art("dlg_error"), x, cy - 30); message(cr, s->message, x + 44, cy - 24, 290, 0xffffff, false);
		label(cr, s, logon_font_mid, "OK", NULL, x + 41, cy + 24, 26, LHH_OK);
	} else {
		int vis = (int)((ch - 52) / 80); if (vis < 1) vis = 1;
		int at = s->sel >= 0 ? s->sel : s->cursor, first = at >= vis ? at - vis + 1 : 0, shown = s->n < vis ? s->n : vis;
		for (int k = 0; k < shown; k++) {
			int i = first + k; bool on = i == s->sel, hot = is(&s->hot, LHH_TILE, i), key = s->sel < 0 && s->focus.k == LHH_NONE && i == s->cursor;
			if (s->status && !on) continue;
			double y = floor(s->status ? cy - 40 : cy - shown * 40 + k * 80), a = on || hot || key || s->sel < 0 ? 1 : 96 / 255.;
			if (!on) hit(x, y, pw, 72, LHH_TILE, i);
			cairo_push_group(cr);
			if (on && !s->status) nine(cr, art("bar"), x, y, pw, 72, 8, 8, 0 + 1, 8);
			nine(cr, art(on || hot || key ? "frame_h" : "frame"), x + 7, y + 7, 58, 58, 5, 5, 5, 5);
			cairo_surface_t *pic = s->pic(i); fit(cr, pic ? pic : art("user"), x + 12, y + 12, 48, 48);
			text(cr, logon_font_mid, s->name(i), x + 72, y + (on && !s->status ? 4 : 6), 265, 0, 0xeff7ff, 1, false);
			if (on && s->status) text(cr, "Tahoma Bold 8", "Loading your personal settings...", x + 72, y + 30, 265, 0, 0x00309c, 1, false);
			else if (on) {
				text(cr, "Tahoma 8", s->note ? "Locked: type your password" : "Type your password", x + 75, y + 27, 250, 0, 0xffffff, 1, false);
				nine(cr, art("edit"), x + 72, y + 42, 171, 26, 5, 5, 5, 5);
				dots(cr, x + 80, y + 41, 25, s->chars, 21);
				bool go = is(&s->hot, LHH_GO, 0); put(cr, art(go ? "go_h" : "go"), x + 248 + (go && s->down), y + 42 + (go && s->down)); hit(x + 248, y + 42, 26, 26, LHH_GO, 0);
			}
			cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, a);
		}
	}
	double bx = 25, by = h - bot + 22;
	if (s->power) {
		put(cr, art("power"), bx, by); const char *t = "Turn off computer"; double tw = ceil(ui_text_width(logon_font_mid, t));
		text(cr, logon_font_mid, t, bx + 32, by + 1, tw + 6, 0, 0xffffff, 1, false);
		if (lit(s, LHH_ARROW) || lit(s, LHH_POWER)) box(cr, bx + 32, by + 23, tw, 1, 0xffffff, 1);
		hit(bx, by, 34 + tw, 26, LHH_ARROW, 0);
	}
	if (s->sw && !s->status) {
		double sy = s->power ? by + 32 : by; put(cr, art("switch"), bx, sy); double tw = ceil(ui_text_width(logon_font_mid, "Switch User"));
		text(cr, logon_font_mid, "Switch User", bx + 32, sy + 1, tw + 6, 0, 0xffffff, 1, false);
		if (lit(s, LHH_SWITCH)) box(cr, bx + 32, sy + 23, tw, 1, 0xffffff, 1);
		hit(bx, sy, 34 + tw, 26, LHH_SWITCH, 0);
	}
	if (s->menu) menu(cr, s, bx + 32, by - 54);
}

void lh_draw(cairo_t *cr, int w, int h, const struct lh_state *s) {
	begin(w, h);
	if (kind == LH_PANEL) draw_panel(cr, w, h, s); else if (kind == LH_XP) draw_xp(cr, w, h, s); else draw_flag(cr, w, h, s);
}
