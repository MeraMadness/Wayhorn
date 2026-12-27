/* wayhorn-personalize: the Theme page, a grid of every theme (the idea is Windows 7's, the look Vista's). One click applies a theme.
 * Part of shell/personalize.c, which includes the parts in order (one translation unit: they share its state).
 * What is in force and is no theme of the list is the "Unsaved Theme": it is written to ~/.config/wayhorn/theme-unsaved before
 * another theme takes its place, so one click brings it back. In Classic and the Longhorn styles the Theme Settings dialog stays. */

#define TG_X (NAV_W + 23)
#define TG_Y (TOP_H + 70)
#define TG_W (W - NAV_W - 46)
#define TG_H (H - 104 - TG_Y)
#define TG_CW 128
#define TG_CH 124
static const char *const tg_grp[4] = { "My Themes", "Aero Themes", "Longhorn Themes", "Basic and Classic" };
static struct { int hdr, grp, n, th[12]; double y, h; } tg_rows[60];
static int tg_n_rows, tg_cur;                      /* the theme in force (themes[0]: the unsaved one) */
static bool tg_unsaved, tg_drag;                   /* themes[0] is shown; the scroll bar is being dragged */
static double tg_h, tg_scroll, tg_drag0;
static int tg_menu = -1; static double tg_mx, tg_my;                         /* the right-click menu: on which theme */
static char tg_sound[64];
static struct { char path[700]; cairo_surface_t *s; bool tried; } tg_pic[120]; static int tg_n_pic;


/* ---- the pictures, read one by one while the window is already up ---- */
static int show_n3(const char *l) { char p[1000]; int n = 0; while (n < 3 && show_pic(l, n, p, sizeof p)) n++; return n; }     /* its first pictures, up to three */
static int tg_pic_at(const struct theme *t, int k) {                 /* the k-th picture of a slide show (0: the only one) */
	char p[1000];
	if (!strcmp(t->wp, "none")) return -1;
	if (k > 0) { if (!show_pic(t->slides, k, p, 700)) return -1; }
	else if (t->wp[0]) snprintf(p, sizeof p, "%s", t->wp); else snprintf(p, sizeof p, "%s/wallpaper.png", ui_assets_dir());
	for (int i = 0; i < tg_n_pic; i++) if (!strcmp(tg_pic[i].path, p)) return i;
	if (tg_n_pic >= 120) return -1;
	snprintf(tg_pic[tg_n_pic].path, sizeof tg_pic[0].path, "%s", p); tg_pic[tg_n_pic].s = NULL; tg_pic[tg_n_pic].tried = false;
	return tg_n_pic++;
}
static bool tg_loading(void) { for (int i = 0; i < tg_n_pic; i++) if (!tg_pic[i].tried) return true; return false; }
static void tg_load_one(void) {
	int i = 0; while (i < tg_n_pic && tg_pic[i].tried) i++;
	if (i == tg_n_pic) return;
	tg_pic[i].tried = true;
	char tp[900]; const char *src = tg_pic[i].path;
	if (vid_ext(src)) { if (!video_thumb(src, tp, sizeof tp)) return; src = tp; }
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(src, 200, -1, TRUE, NULL);
	if (!pb) return;
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	uint32_t *dst = (uint32_t *)cairo_image_surface_get_data(s); int ds = cairo_image_surface_get_stride(s) / 4;
	const guchar *px_ = gdk_pixbuf_get_pixels(pb);
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { const guchar *q = px_ + (size_t)y * rs + (size_t)x * n; dst[y * ds + x] = 0xff000000u | q[0] << 16 | q[1] << 8 | q[2]; }
	cairo_surface_mark_dirty(s); g_object_unref(pb);
	tg_pic[i].s = s;
}

/* ---- the list ---- */
static bool near_(double a, double b) { return fabs(a - b) < 0.002; }
/* the same look? (the screen saver's wait is a setting of its own, not a part of the look) */
static bool theme_same(const struct theme *a, const struct theme *b) {
	for (int i = 0; i < 6; i++) if (!near_(a->glass[i], b->glass[i])) return false;
	if (strcmp(a->mons, b->mons) || strcmp(a->orb, b->orb) || a->orb_size != b->orb_size) return false;
	if (strcmp(a->slides, b->slides) || (a->slides[0] && (a->every != b->every || a->shuffle != b->shuffle))) return false;
	return !strcmp(a->wp, b->wp) && (!a->wp[0] || !strcmp(a->wp, "none") || !strcmp(a->mode, b->mode)) && !strcmp(a->color, b->color)
		&& near_(a->h, b->h) && near_(a->s, b->s) && near_(a->v, b->v) && near_(a->inten, b->inten) && a->transp == b->transp
		&& !strcmp(a->saver, b->saver) && !strcmp(a->style, b->style) && !strcmp(a->scheme, b->scheme) && !strcmp(a->vstyle, b->vstyle);
}
static int theme_group(int i) { return i == 0 || i >= n_builtin ? 0 : strstr(themes[i].vstyle, "/styles/longhorn-") ? 2 : strcmp(themes[i].scheme, "aero") ? 3 : 1; }
static void tg_unsaved_path(char *out, size_t n) { cfgfile("theme-unsaved", out, n); }
static double tg_max(void) { return tg_h > TG_H ? tg_h - TG_H : 0; }
static void tg_clamp(void) { if (tg_scroll > tg_max()) tg_scroll = tg_max(); if (tg_scroll < 0) tg_scroll = 0; }
static void tg_layout(void) {                      /* again at every redraw: the window resizes */
	int cols = (TG_W - 17 - 6) / TG_CW; if (cols < 1) cols = 1; if (cols > 12) cols = 12;
	double y = 0; tg_n_rows = 0;
	for (int g = 0; g < 4; g++) {
		int cnt = 0, row = -1, hd = tg_n_rows;
		for (int i = tg_unsaved ? 0 : 1; i < n_themes; i++) {
			if (theme_group(i) != g || tg_n_rows > 57) continue;
			if (!cnt) { tg_rows[tg_n_rows].hdr = 1; tg_rows[tg_n_rows].grp = g; tg_rows[tg_n_rows].y = y; tg_rows[tg_n_rows++].h = 30; y += 30; }
			if (cnt % cols == 0) { row = tg_n_rows++; tg_rows[row].hdr = 0; tg_rows[row].grp = g; tg_rows[row].n = 0; tg_rows[row].y = y; tg_rows[row].h = TG_CH; y += TG_CH; }
			tg_rows[row].th[tg_rows[row].n++] = i; cnt++;
		}
		if (cnt) { tg_rows[hd].n = cnt; y += g == 0 && tg_cur == 0 ? 26 : 6; }     /* room for "Save theme" */
	}
	tg_h = y; tg_clamp();
}
static void tg_refresh(void) {
	themes_load();                                 /* themes[0]: what is in force now */
	tg_cur = 0;
	for (int i = n_themes - 1; i >= 1; i--) if (theme_same(&themes[0], &themes[i])) tg_cur = i;
	tg_unsaved = tg_cur == 0;
	if (!tg_unsaved) {                             /* a theme is in force: the last unsaved one can still be had */
		char p[600]; tg_unsaved_path(p, sizeof p);
		struct theme u; memset(&u, 0, sizeof u);
		if (theme_read(p, &u)) { tg_unsaved = true; for (int i = 1; i < n_themes; i++) if (theme_same(&u, &themes[i])) tg_unsaved = false; }
		if (tg_unsaved) themes[0] = u;
	}
	snprintf(themes[0].name, sizeof themes[0].name, "Unsaved Theme");
	for (int i = tg_unsaved ? 0 : 1; i < n_themes; i++) for (int k = 0, n = show_n3(themes[i].slides); k < (n > 1 ? n : 1); k++) tg_pic_at(&themes[i], k);
	snprintf(tg_sound, sizeof tg_sound, "Windows Default");
	char p[600], ln[200]; cfgfile("sounds", p, sizeof p);
	FILE *f = fopen(p, "r");
	while (f && fgets(ln, sizeof ln, f)) if (!strncmp(ln, "scheme=", 7)) {
		ln[strcspn(ln, "\r\n")] = 0; const char *v = ln + 7;
		snprintf(tg_sound, sizeof tg_sound, "%.60s", !strcmp(v, "default") ? "Windows Default" : !strcmp(v, "none") ? "No Sounds" : !strcmp(v, "glass") ? "Glass" : !strcmp(v, "pearl") ? "Pearl" : v);
	}
	if (f) fclose(f);
	tg_layout();
}
static void goto_tgrid(void) {
	page = PAGE_TGRID; tg_menu = -1; t_msg[0] = 0;
	tg_refresh();
	xdg_toplevel_set_title(G.top, "Theme");
	nav_push();
}
static void tg_apply(int i) {
	if (i == tg_cur) return;
	char p[600]; tg_unsaved_path(p, sizeof p);
	struct theme now, t = themes[i]; theme_capture(&now, "Unsaved Theme");
	bool known = false; for (int k = 1; k < n_themes; k++) if (theme_same(&now, &themes[k])) known = true;
	if (!known && i != 0 && !theme_write(p, &now)) { snprintf(t_msg, sizeof t_msg, "The current settings could not be kept, so the theme was not changed."); return; }
	if (i > 0 && i < n_builtin) { t.wait = now.wait; t.logon = now.logon; }      /* the themes of Wayhorn leave these alone */
	theme_apply(&t);
	snprintf(t_msg, sizeof t_msg, "%s", "");
	tg_refresh();
}
static void tg_save(void) {
	char name[80] = "", d[600], p[800];
	if (!st_ask("wayhorn-dialog --entry --title='Save Theme As' --text='Theme name:' 2>/dev/null", name, sizeof name)) return;
	name[strcspn(name, "/")] = 0; if (!name[0] || name[0] == '.') return;
	name[63] = 0;                                  /* struct theme's name */
	theme_dir(d, sizeof d); snprintf(p, sizeof p, "%s/%s.theme", d, name);
	if (access(p, F_OK) == 0 && system("wayhorn-dialog --question --title='Save Theme As' --text='A theme with this name already exists. Do you want to replace it?' 2>/dev/null") != 0) return;
	struct theme t; theme_capture(&t, name); theme_save_file(&t);
	tg_refresh();
}
static void tg_delete(int i) {
	if (i < n_builtin || i == tg_cur) return;
	if (system("wayhorn-dialog --question --title='Delete Theme' --text='Are you sure you want to delete this theme?' 2>/dev/null") != 0) return;
	char d[600], p[800]; theme_dir(d, sizeof d); snprintf(p, sizeof p, "%s/%s.theme", d, themes[i].name);
	unlink(p); tg_refresh();
}

/* ---- drawing ---- */
#include "../darken_pale_off.h"
/* an imported style's own frame colour, from the middle of its caption picture */
static bool tg_style_rgb(const char *dir, double *r, double *g, double *b) {
	static struct { char dir[700]; double c[3]; bool ok; } kept[16]; static int n;
	int i = 0; while (i < n && strcmp(kept[i].dir, dir)) i++;
	if (i == n) {
		if (n == 16) return false;
		snprintf(kept[n].dir, sizeof kept[n].dir, "%s", dir); kept[n].ok = false;
		char p[800]; snprintf(p, sizeof p, "%s/basic/caption.png", dir);
		GdkPixbuf *pb = gdk_pixbuf_new_from_file(p, NULL);
		if (pb) {
			int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb) / 2, nc = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb), k = 0; double sum[3] = { 0 };   /* the upper half: the active window */
			for (int y = h / 4; y < h - h / 4; y++) { const guchar *q = gdk_pixbuf_get_pixels(pb) + (size_t)y * rs + (size_t)(w / 2) * nc; for (int c = 0; c < 3; c++) sum[c] += q[c] / 255.0; k++; }
			for (int c = 0; k && c < 3; c++) kept[n].c[c] = sum[c] / k;
			kept[n].ok = k > 0; g_object_unref(pb);
		}
		n++;
	}
	*r = kept[i].c[0]; *g = kept[i].c[1]; *b = kept[i].c[2];
	return kept[i].ok;
}
/* the glass square: the theme's colour, as see-through as its windows; opaque styles show their frame's grey-blue */
static void tg_square(cairo_t *cr, const struct theme *t, double x, double y, double s) {
	double r, g, b, a; hsv_rgb(t->h, t->s, t->v, &r, &g, &b);
	a = t->transp ? 0.30 + 0.55 * t->inten : 0.95;
	if (!strcmp(t->scheme, "basic")) { if (!t->vstyle[0] || !tg_style_rgb(t->vstyle, &r, &g, &b)) { r = 0.73; g = 0.82; b = 0.92; } a = 1; } else if (strcmp(t->scheme, "aero")) { r = 0.83; g = 0.82; b = 0.78; a = 1; }
	rounded(cr, x + 1.5, y + 2.5, s, s, 4); cairo_set_source_rgba(cr, 0, 0, 0, 0.22); cairo_fill(cr);
	rounded(cr, x, y, s, s, 4); cairo_set_source_rgba(cr, 1, 1, 1, 0.45); cairo_fill_preserve(cr); cairo_set_source_rgba(cr, r, g, b, a); cairo_fill(cr);
	cairo_pattern_t *p = cairo_pattern_create_linear(x, y, x + s * 0.35, y + s);
	cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 0.75); cairo_pattern_add_color_stop_rgba(p, 0.48, 1, 1, 1, 0.22); cairo_pattern_add_color_stop_rgba(p, 0.5, 1, 1, 1, 0); cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, 0.25);
	rounded(cr, x, y, s, s, 4); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
	cairo_set_line_width(cr, 1);
	rounded(cr, x + 0.5, y + 0.5, s - 1, s - 1, 3.5); cairo_set_source_rgba(cr, 0.15, 0.2, 0.3, 0.75); cairo_stroke(cr);
	rounded(cr, x + 1.5, y + 1.5, s - 3, s - 3, 2.5); cairo_set_source_rgba(cr, 1, 1, 1, 0.6); cairo_stroke(cr);
}
static void tg_photo(cairo_t *cr, const struct theme *t, int k, double x, double y, double w, double h);
/* a theme's background; a slide show is a fan of its first three pictures, turned about their lower left corner */
static void tg_picture(cairo_t *cr, const struct theme *t, double x, double y, double w, double h) {
	int n = show_n3(t->slides);
	if (n < 2) { tg_photo(cr, t, 0, x, y, w, h); return; }
	double fw = w * 0.80, fh = h * 0.80;
	for (int k = n - 1; k >= 0; k--) {
		cairo_save(cr); cairo_translate(cr, x + k * w * 0.045, y + h - k * h * 0.03); cairo_rotate(cr, k * 0.135); cairo_translate(cr, 0, -fh);
		tg_photo(cr, t, k, 0, 0, fw, fh); cairo_restore(cr);
	}
}
static void tg_photo(cairo_t *cr, const struct theme *t, int k, double x, double y, double w, double h) {
	cairo_rectangle(cr, x + 1.5, y + 2, w, h); cairo_set_source_rgba(cr, 0, 0, 0, 0.25); cairo_fill(cr);
	int r = 150, g = 155, b = 165, i = tg_pic_at(t, k);
	if (t->color[0]) { if (sscanf(t->color, "%d,%d,%d", &r, &g, &b) != 3) r = g = b = 150; }
	cairo_rectangle(cr, x, y, w, h); cairo_set_source_rgb(cr, r / 255.0, g / 255.0, b / 255.0); cairo_fill(cr);
	if (i >= 0 && tg_pic[i].s) {
		cairo_surface_t *s = tg_pic[i].s; double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s), sc = fmax(w / iw, h / ih);
		cairo_save(cr); cairo_rectangle(cr, x, y, w, h); cairo_clip(cr);
		cairo_translate(cr, x + (w - iw * sc) / 2, y + (h - ih * sc) / 2); cairo_scale(cr, sc, sc); ui_paint_best(cr, s, 1); cairo_restore(cr);
	}
	cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_set_source_rgba(cr, 1, 1, 1, 0.55); cairo_set_line_width(cr, 1); cairo_stroke(cr);
}
#include "../darken_pale_on.h"
static double tg_foot_x(int k) { return TG_X + (TG_W / 4.0) * k; }
static struct rect tg_save_rect(void) {
	double y = -1; for (int r = 0; r < tg_n_rows; r++) if (tg_rows[r].grp == 0) y = tg_rows[r].y + tg_rows[r].h;
	double w = ui_text_width(PFONT, "Save theme");
	return (struct rect){ TG_X + TG_W - 17 - 16 - w, TG_Y + y - tg_scroll + 2, w, 18 };
}
static struct rect tg_install_rect(void) { double w = ui_text_width(PFONT, "Install themes..."); return (struct rect){ TG_X + TG_W - w, TOP_H + 21, w, 18 }; }
static void tg_bar(double *pos, double *len) { double room = TG_H - 32; *len = tg_h > TG_H ? fmax(room * TG_H / tg_h, 22) : 0; *pos = tg_max() > 0 ? (room - *len) * tg_scroll / tg_max() : 0; }
static void draw_tgrid(cairo_t *cr) {
	tg_layout();
	draw_nav(cr);
	cairo_rectangle(cr, NAV_W, TOP_H, W - NAV_W, H - TOP_H); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	ui_text(cr, "Segoe UI 12", "Change the visuals and sounds on your computer", TG_X, TOP_H + 17, TG_W, 0, 0, 0.2, 0.6, 1, false);
	text(cr, t_msg[0] ? t_msg : "Click a theme to change the desktop background, window color and screen saver all at once.", TG_X, TOP_H + 44, TG_W, 0x000000);
	{ struct rect s = tg_install_rect(); text(cr, "Install themes...", s.x, s.y, s.w + 4, hover == 861 ? 0x0066cc : 0x0033cc); if (hover == 861) { cairo_rectangle(cr, s.x, s.y + 17, s.w, 1); col(cr, 0x0066cc, 1); cairo_fill(cr); } }
	cairo_rectangle(cr, TG_X + 0.5, TG_Y - 0.5, TG_W - 1, TG_H + 1); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.51, 0.55, 0.62); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_save(cr); cairo_rectangle(cr, TG_X + 1, TG_Y, TG_W - 2 - 17, TG_H); cairo_clip(cr);
	for (int r = 0; r < tg_n_rows; r++) {
		double ry = TG_Y + tg_rows[r].y - tg_scroll; if (ry > TG_Y + TG_H || ry + tg_rows[r].h < TG_Y) continue;
		if (tg_rows[r].hdr) {
			char hb[60]; snprintf(hb, sizeof hb, "%s (%d)", tg_grp[tg_rows[r].grp], tg_rows[r].n);
			text(cr, hb, TG_X + 8, ry + 7, 300, 0x0033cc);
			double tw = ui_text_width(PFONT, hb) + 14; cairo_rectangle(cr, TG_X + 8 + tw, ry + 15, TG_W - 17 - 8 - tw - 12, 1); cairo_set_source_rgb(cr, 0.7, 0.78, 0.9); cairo_fill(cr);
			continue;
		}
		for (int c = 0; c < tg_rows[r].n; c++) {
			int i = tg_rows[r].th[c]; double x = TG_X + 5 + c * TG_CW;
			if (i == tg_cur || hover == 800 + i) ui_glass_hover(cr, x, ry + 1, TG_CW - 4, TG_CH - 4, 3, i == tg_cur ? 1 : 0);
			tg_picture(cr, &themes[i], x + 24, ry + 10, 92, 62);
			tg_square(cr, &themes[i], x + 8, ry + 42, 40);
			const char *nm = themes[i].name; char l1[64]; snprintf(l1, sizeof l1, "%s", nm);
			if (ui_text_width(PFONT, nm) > TG_CW - 8) {             /* a long name takes two lines */
				char *sp = strstr(l1, " ("); if (!sp) sp = strrchr(l1, ' ');                   /* before the bracket, if there is one */
				while (sp) { *sp = 0; if (ui_text_width(PFONT, l1) <= TG_CW - 8) break; sp = strrchr(l1, ' '); }
				if (sp) ctext(cr, nm + (sp - l1) + 1, x + 1, ry + 103, TG_CW - 6, 0x000000); else snprintf(l1, sizeof l1, "%s", nm);
			}
			ctext(cr, l1, x + 1, ry + 88, TG_CW - 6, 0x000000);
		}
	}
	if (tg_cur == 0) { struct rect s = tg_save_rect(); text(cr, "Save theme", s.x, s.y, s.w + 4, hover == 860 ? 0x0066cc : 0x0033cc);
		if (hover == 860) { cairo_rectangle(cr, s.x, s.y + 17, s.w, 1); col(cr, 0x0066cc, 1); cairo_fill(cr); } }
	cairo_restore(cr);
	{ double pos, len; tg_bar(&pos, &len); ui_scrollbar_v(cr, TG_X + TG_W - 18, TG_Y, TG_H, pos, len, false); }
	/* what the theme is made of, each a link to its own page */
	struct theme now; theme_capture(&now, "");
	char wp[80] = "Windows Vista", colr[40] = "Custom", sv[60] = "(None)";
	if (is_show(now.slides)) snprintf(wp, sizeof wp, "Slide Show");
	else if (!strcmp(now.wp, "none")) snprintf(wp, sizeof wp, "Solid Color");
	else if (now.wp[0]) { const char *b = strrchr(now.wp, '/'); snprintf(wp, sizeof wp, "%.70s", b ? b + 1 : now.wp); char *dot = strrchr(wp, '.'); if (dot && dot != wp) *dot = 0; wp[0] = toupper((unsigned char)wp[0]); }
	for (size_t k = 0; k < sizeof presets / sizeof *presets; k++) if (near_(presets[k].h, now.h) && near_(presets[k].s, now.s) && near_(presets[k].v, now.v)) snprintf(colr, sizeof colr, "%s", presets[k].name);
	for (int i = 0; i < n_themes; i++) if (i == tg_cur && i > 0 && i < n_builtin && !themes[i].vstyle[0] && !strcmp(themes[i].name, "Frutiger Aero")) snprintf(colr, sizeof colr, "Aqua"); else if (i == tg_cur && i > 0 && i < n_builtin && !strcmp(themes[i].name, "AeroVG")) snprintf(colr, sizeof colr, "Clear");
	if (strcmp(now.scheme, "aero")) snprintf(colr, sizeof colr, "%s", now.vstyle[0] ? "Visual style" : !strcmp(now.scheme, "basic") ? "Windows Vista Basic" : "Classic");
	for (int i = 0; i < n_savers; i++) if (!strcmp(savers[i].id, now.saver)) snprintf(sv, sizeof sv, "%s", savers[i].label);
	static const char *const ft[4] = { "Desktop Background", "Window Color", "Sounds", "Screen Saver" };
	const char *fv[4] = { wp, colr, tg_sound, sv };
	for (int k = 0; k < 4; k++) {
		double x = tg_foot_x(k), w = TG_W / 4.0, y = H - 92;
		if (k == 0) tg_picture(cr, &now, x + w / 2 - 25, y, 50, 34);
		else if (k == 1) tg_square(cr, &now, x + w / 2 - 17, y, 34);
		else { cairo_surface_t *ic = page_icon(k == 2 ? "sounds" : "saver"); if (ic) { cairo_set_source_surface(cr, ic, x + w / 2 - 16, y + 1); cairo_paint(cr); } }
		bool hot = hover == 870 + k; double tw = ui_text_width(PFONT, ft[k]);
		ctext(cr, ft[k], x, y + 42, w, hot ? 0x0066cc : 0x0033cc);
		if (hot) { cairo_rectangle(cr, x + (w - tw) / 2, y + 59, tw, 1); col(cr, 0x0066cc, 1); cairo_fill(cr); }
		ctext(cr, fv[k], x + 4, y + 60, w - 8, 0x606060);
	}
	if (tg_menu >= 0) {
		cairo_rectangle(cr, tg_mx + 2, tg_my + 2, 130, 28); cairo_set_source_rgba(cr, 0, 0, 0, 0.2); cairo_fill(cr);
		cairo_rectangle(cr, tg_mx + 0.5, tg_my + 0.5, 129, 27); ui_set_face(cr); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.59, 0.59, 0.59); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		bool en = tg_menu != tg_cur;               /* the theme in force cannot go */
		if (en && hover == 880) ui_glass_hover(cr, tg_mx + 3, tg_my + 3, 124, 22, 2, 0);
		text(cr, "Delete theme", tg_mx + 30, tg_my + 6, 96, en ? 0x000000 : 0x8c8c8c);
	}
}

/* ---- input ---- */
static int tgrid_hit(double x, double y) {
	if (tg_menu >= 0) return inr(x, y, tg_mx, tg_my, 130, 28) ? 880 : -1;
	for (int k = 0; k < 4; k++) if (inr(x, y, tg_foot_x(k) + 8, H - 92, TG_W / 4.0 - 16, 60)) return 870 + k;
	{ struct rect s = tg_install_rect(); if (inr(x, y, s.x, s.y, s.w, s.h)) return 861; }
	if (!inr(x, y, TG_X + 1, TG_Y, TG_W - 2, TG_H)) return -1;
	if (x >= TG_X + TG_W - 18) return 890;
	if (tg_cur == 0) { struct rect s = tg_save_rect(); if (inr(x, y, s.x, s.y, s.w, s.h)) return 860; }
	double ly = y - TG_Y + tg_scroll;
	for (int r = 0; r < tg_n_rows; r++) if (!tg_rows[r].hdr && ly >= tg_rows[r].y && ly < tg_rows[r].y + tg_rows[r].h - 3) {
		int c = (int)floor((x - TG_X - 5) / TG_CW); if (c >= 0 && c < tg_rows[r].n) return 800 + tg_rows[r].th[c]; }
	return -1;
}
static void tgrid_click(int h) {
	if (tg_menu >= 0) { int i = tg_menu; tg_menu = -1; if (h == 880) tg_delete(i); return; }
	if (h >= 800 && h < 800 + n_themes) tg_apply(h - 800);
	else if (h == 860) tg_save();
	else if (h == 861) run("wayhorn-themes &");
	else if (h == 870) goto_wall();
	else if (h == 871) goto_color();
	else if (h == 872) run("wayhorn-personalize --page sound");
	else if (h == 873) run("wayhorn-personalize --page screensaver");
	else if (h == 890 && tg_max() > 0) {
		double pos, len; tg_bar(&pos, &len); double y = py - TG_Y;
		if (y < 16) tg_scroll -= 40; else if (y > TG_H - 16) tg_scroll += 40;
		else if (y - 16 < pos) tg_scroll -= TG_H; else if (y - 16 > pos + len) tg_scroll += TG_H;
		else { tg_drag = true; tg_drag0 = y - pos; }
		tg_clamp();
	}
}
static void tgrid_rclick(void) {
	tg_menu = -1; int h = tgrid_hit(px, py);
	if (h >= 800 + n_builtin && h < 800 + n_themes) { tg_menu = h - 800; tg_mx = fmin(px, W - 134); tg_my = fmin(py, H - 32); }
}
static void tgrid_dragto(double y) {
	double pos, len; tg_bar(&pos, &len); double range = TG_H - 32 - len;
	if (range > 0) tg_scroll = (y - TG_Y - tg_drag0) / range * tg_max();
	tg_clamp();
}
