/* wayhorn-personalize: Screen Saver Settings and Theme Settings, and the themes themselves.
 * Part of shell/personalize.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- Screen Saver Settings and Theme Settings (small dialogs) ---------- */

static char s_saver[32] = "none";
static int s_wait = 10;
static bool s_logon, s_menu, s_dirty;
static char old_ss[300];
static bool had_ss;
static double s_t0;

static double mono(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static void cfgfile(const char *name, char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/%s", home ? home : ".", name);
}
static void ensure_dir(void) {
	char p[600], d[600];
	cfgfile("x", p, sizeof p);
	snprintf(d, sizeof d, "%s", p);
	*strrchr(d, '/') = 0;
	mkdir(d, 0755);
}
static void ss_read(void) {
	char p[600], line[1100];
	cfgfile("screensaver", p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		int v;
		if (!strncmp(line, "saver=", 6)) { line[strcspn(line, "\r\n")] = 0; snprintf(s_saver, sizeof s_saver, "%s", line + 6); }
		else if (sscanf(line, "wait=%d", &v) == 1) s_wait = v < 1 ? 1 : v > 999 ? 999 : v;
		else if (sscanf(line, "logon=%d", &v) == 1) s_logon = v;
	}
	fclose(f);
}
static void ss_write(void) {
	char p[600];
	ensure_dir();
	cfgfile("screensaver", p, sizeof p);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "saver=%s\nwait=%d\nlogon=%d\n", s_saver, s_wait, s_logon);
	fclose(f);
	s_dirty = false;
}
static int saver_index(void) { for (int i = 0; i < n_savers; i++) if (!strcmp(savers[i].id, s_saver)) return i; return 0; }

static void goto_saver(void) {
	page = PAGE_SAVER;
	ss_read();
	s_t0 = mono();
	xdg_toplevel_set_title(G.top, "Screen Saver Settings");
}

/* drawing helpers for the dialog look */
static void dlg_button(cairo_t *cr, double x, double y, double w, const char *label, bool hot, bool def, bool enabled) {
	ui_button_frame(cr, x, y, w, 23, ui_button_state(enabled, hot, hot && pressed_btn, def));
	if (!enabled && ui_classic()) { ui_text_mn(cr, PFONT, label, x + 1, y + 5, w, 1, 1, 1, 1, 1, false); ui_text_mn(cr, PFONT, label, x, y + 4, w, 1, 0.5, 0.5, 0.5, 1, false); return; }   /* classic: embossed grey */
	{ double g = enabled ? 0.0 : 0.55; ui_text_mn(cr, PFONT, label, x, y + 4, w, 1, g, g, g, 1, false); }   /* centred, underlined letter */
}
static void draw_checkbox_sound(cairo_t *cr, double x, double y, bool on, bool hot) { ui_checkbox(cr, x, y, on, true, hot, hot && pressed_btn); }
static void dlg_tab(cairo_t *cr, const char *label) {
	if (ui_classic()) {                                                  /* measured in the VM: a raised panel, the tab joined to it */
		double tw = ui_text_width(PFONT, label) + 25, px = 7, py = 29, pw = W - 14, ph = H - 81;
		ui_set_face(cr); cairo_rectangle(cr, px, py, pw, ph); cairo_fill(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, px, py, pw - 1, 1); cairo_rectangle(cr, px, py, 1, ph - 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, px, py + ph - 1, pw, 1); cairo_rectangle(cr, px + pw - 1, py, 1, ph); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, px + 1, py + ph - 2, pw - 2, 1); cairo_rectangle(cr, px + pw - 2, py + 1, 1, ph - 2); cairo_fill(cr);
		double tx = 7, ty = 7;                                               /* the selected tab */
		ui_set_face(cr); cairo_rectangle(cr, tx, ty, tw, py - ty + 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, tx + 2, ty, tw - 4, 1); cairo_rectangle(cr, tx, ty + 2, 1, py - ty - 1); cairo_rectangle(cr, tx + 1, ty + 1, 1, 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, tx + tw - 1, ty + 2, 1, py - ty - 1); cairo_rectangle(cr, tx + tw - 2, ty + 1, 1, 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, tx + tw - 2, ty + 2, 1, py - ty - 1); cairo_fill(cr);
		text(cr, label, 19, 11, 200, 0x000000);
		return;
	}
	cairo_rectangle(cr, 7.5, 7.5, ui_text_width(PFONT, label) + 24, 22);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.54, 0.55, 0.58); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	text(cr, label, 19, 11, 200, 0x000000);
	cairo_rectangle(cr, 7.5, 29.5, W - 15, H - 82);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.54, 0.55, 0.58); cairo_stroke(cr);
	cairo_rectangle(cr, 8, 29, ui_text_width(PFONT, label) + 23, 2);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
}
static void dlg_group(cairo_t *cr, double x, double y, double w, double h, const char *title) {
	if (ui_classic()) {                                                  /* etched: a grey frame with a white one 1 px inside-right */
		cairo_set_line_width(cr, 1);
		cairo_rectangle(cr, x + 1.5, y + 8.5, w - 2, h - 9); cairo_set_source_rgb(cr, 1, 1, 1); cairo_stroke(cr);
		cairo_rectangle(cr, x + 0.5, y + 7.5, w - 2, h - 9); cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_stroke(cr);
		ui_set_face(cr); cairo_rectangle(cr, x + 8, y, ui_text_width(PFONT, title) + 8, 16); cairo_fill(cr);
		text(cr, title, x + 12, y + 1, 300, 0x000000);
		return;
	}
	rounded(cr, x + 0.5, y + 8.5, w - 1, h - 9, 3);
	cairo_set_source_rgb(cr, 0.84, 0.87, 0.90); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_rectangle(cr, x + 8, y, ui_text_width(PFONT, title) + 8, 16);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	text(cr, title, x + 12, y + 1, 300, 0x000000);
}
static void dlg_bottom(cairo_t *cr, bool apply_on) {
	dlg_button(cr, W - 249, H - 34, 73, "OK", hover == 507, true, true);
	dlg_button(cr, W - 169, H - 34, 73, "Cancel", hover == 508, false, true);
	dlg_button(cr, W - 89, H - 34, 73, "Apply", hover == 509, false, apply_on);
}
static void combo(cairo_t *cr, double x, double y, double w, const char *label, bool hot) {
	ui_combo_frame(cr, x, y, w, 23, true, hot, s_menu && hot);
	text(cr, label, x + 6, y + 4, w - 28, 0x000000);
}
static void dropdown(cairo_t *cr, double x, double y, double w, int n, const char *(*label)(int), int sel) {
	cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, n * 17 + 3);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.3, 0.3, 0.3); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	for (int i = 0; i < n; i++) {
		double yy = y + 2 + i * 17;
		bool hot = hover == 520 + i;
		if (hot || (i == sel && hover < 520)) { cairo_rectangle(cr, x + 2, yy, w - 4, 17); ui_set_highlight(cr); cairo_fill(cr); }
		text(cr, label(i), x + 6, yy + 1, w - 10, (hot || (i == sel && hover < 520)) ? 0xffffff : 0x000000);
	}
}
static const char *saver_label(int i) { return savers[i].label; }

#define SV_COMBO_Y 262
static void draw_saver(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	dlg_tab(cr, "Screen Saver");
	/* the monitor with the live preview */
	double mx = (W - 176) / 2.0, my = 52;
	rounded(cr, mx, my, 176, 146, 6);
	cairo_pattern_t *bz = cairo_pattern_create_linear(0, my, 0, my + 146);
	cairo_pattern_add_color_stop_rgb(bz, 0, 0.93, 0.94, 0.95); cairo_pattern_add_color_stop_rgb(bz, 1, 0.74, 0.76, 0.79);
	cairo_set_source(cr, bz); cairo_fill_preserve(cr); cairo_pattern_destroy(bz);
	cairo_set_source_rgb(cr, 0.45, 0.47, 0.50); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	double sx = mx + 10, sy = my + 12, sw = 154, sh = 114;
	cairo_save(cr);
	cairo_rectangle(cr, sx, sy, sw, sh); cairo_clip(cr);
	cairo_translate(cr, sx, sy);
	saver_draw(s_saver, cr, (int)sw, (int)sh, mono() - s_t0);
	cairo_restore(cr);
	cairo_rectangle(cr, sx - 0.5, sy - 0.5, sw + 1, sh + 1);
	cairo_set_source_rgb(cr, 0.25, 0.27, 0.3); cairo_stroke(cr);
	cairo_new_path(cr); cairo_arc(cr, mx + 156, my + 136, 2.8, 0, 2 * M_PI); cairo_set_source_rgb(cr, 0.55, 0.57, 0.6); cairo_stroke(cr);
	dlg_group(cr, 16, SV_COMBO_Y - 16, W - 32, 80, "Screen saver");
	combo(cr, 24, SV_COMBO_Y + 6, 199, savers[saver_index()].label, hover == 500);
	dlg_button(cr, 236, SV_COMBO_Y + 6, 82, "Settings...", false, false, false);
	dlg_button(cr, 331, SV_COMBO_Y + 6, 86, "Preview", hover == 502, false, strcmp(s_saver, "none") != 0);
	text(cr, "Wait:", 24, SV_COMBO_Y + 42, 40, 0x000000);
	rounded(cr, 62.5, SV_COMBO_Y + 38.5, 50, 22, 2);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.45, 0.5, 0.58); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	char nb[8]; snprintf(nb, sizeof nb, "%d", s_wait);
	ui_text(cr, PFONT, nb, 62, SV_COMBO_Y + 42, 32, 2, 0, 0, 0, 1, false);
	for (int u = 0; u < 2; u++) { /* the spin arrows */
		double ay = SV_COMBO_Y + 39 + u * 10.5;
		cairo_rectangle(cr, 97, ay, 14, 10); cairo_set_source_rgb(cr, hover == 503 + u ? 0.85 : 0.92, hover == 503 + u ? 0.92 : 0.93, 0.97); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.6, 0.62, 0.66); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 0.15, 0.15, 0.2);
		if (u == 0) { cairo_move_to(cr, 101, ay + 6.5); cairo_line_to(cr, 107, ay + 6.5); cairo_line_to(cr, 104, ay + 3); } else { cairo_move_to(cr, 101, ay + 3.5); cairo_line_to(cr, 107, ay + 3.5); cairo_line_to(cr, 104, ay + 7); }
		cairo_close_path(cr); cairo_fill(cr);
	}
	text(cr, "minutes", 120, SV_COMBO_Y + 42, 60, 0x000000);
	cairo_rectangle(cr, 190.5, SV_COMBO_Y + 42.5, 12, 12);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.12, 0.22, 0.36); cairo_stroke(cr);
	if (s_logon) { cairo_set_source_rgb(cr, 0.17, 0.29, 0.55); cairo_set_line_width(cr, 2); cairo_move_to(cr, 193, SV_COMBO_Y + 48); cairo_line_to(cr, 195.5, SV_COMBO_Y + 51); cairo_line_to(cr, 200, SV_COMBO_Y + 44); cairo_stroke(cr); }
	text(cr, "On resume, display logon screen", 208, SV_COMBO_Y + 42, 180, 0x000000);
	dlg_group(cr, 16, SV_COMBO_Y + 76, W - 32, 84, "Power management");
	para(cr, "Conserve energy or maximize performance by adjusting display brightness and other power settings.", 28, SV_COMBO_Y + 98, W - 60, 0x000000);
	text(cr, "Change power settings...", 28, SV_COMBO_Y + 138, 220, hover == 506 ? 0x0066cc : 0x0033cc);
	dlg_bottom(cr, s_dirty);
	if (s_menu) dropdown(cr, 24, SV_COMBO_Y + 28, 199, n_savers, saver_label, saver_index());
}

/* ---- themes: a theme is the wallpaper, the window colour and the screen saver, saved together ---- */
struct theme { char name[64]; char wp[700]; char mode[12]; double h, s, v, inten; int transp; char saver[32]; int wait, logon; char style[64]; char scheme[16], color[24]; char vstyle[700];
	char mons[MONS_LEN];                           /* the monitors with a picture of their own: NAME|mode|path lines */
	char slides[SLIDES_LEN]; int every, shuffle;   /* two pictures or more, one to a line: the background is a slide show */
	char orb[32]; int orb_size;                    /* a Start orb of your own: its copy's name in ~/.config/wayhorn/orbs; empty = the style's or Vista's */
	double glass[6]; };                            /* Advanced Glass Settings: opacity, reflection, sidebar opacity, blur, sidebar blur, taskbar */
static const char *const gl_key[6] = { "opacity", "reflection", "sidebar_opacity", "blur", "sidebar_blur", "taskbar" };
static const double gl_def[6] = { -1, 0.75, -1, 1, 1, 1 };      /* as color.c's: -1 follows the intensity */
static bool gl_line(const char *line, double *gl) {
	for (int k = 0; k < 6; k++) { size_t l = strlen(gl_key[k]); if (!strncmp(line, gl_key[k], l) && line[l] == '=') { gl[k] = atof(line + l + 1); return true; } }
	return false;
}
static void gl_write(FILE *f, const double *gl) { for (int k = 0; k < 6; k++) if (fabs(gl[k] - gl_def[k]) > 0.0001) fprintf(f, "%s=%.4f\n", gl_key[k], gl[k]); }
/* a line of a slide show, in the wallpaper settings and in a .theme file alike */
static bool slide_line(const char *line, struct theme *t) {
	if (!strncmp(line, "monitor=", 8)) { char p[1000]; snprintf(p, sizeof p, "%s", line + 8); p[strcspn(p, "\r\n")] = 0; mons_add(t->mons, p); return true; }
	if (!strncmp(line, "slide=", 6)) { char p[1000]; snprintf(p, sizeof p, "%s", line + 6); p[strcspn(p, "\r\n")] = 0; if (p[0]) lines_add(t->slides, p); return true; }
	return sscanf(line, "interval=%d", &t->every) == 1 || sscanf(line, "shuffle=%d", &t->shuffle) == 1;
}
static void st_ipc(const char *msg);
static bool st_ask(const char *cmd, char *out, size_t n);
static void goto_wall(void);
static void goto_color(void);
static void draw_displaykeep(cairo_t *cr);
static void draw_displayadv(cairo_t *cr);
static void draw_display(cairo_t *cr);
static void goto_mouse_images(void);
static void trackbar(cairo_t *cr, double x, double y, double w, double val, int ticks, bool enabled, int id);
static void run(const char *cmd);
static void ap_load(void);
static void ap_load_from(const char *dir);
static double ap_window(cairo_t *cr, int sch, double x, double y, double w, double h, const char *title, bool active, int buttons);
static struct theme themes[40];
static int n_themes;
static int n_builtin = 4;                          /* the themes that come with Wayhorn (no Delete): the first ones */
static char t_msg[100];

static void theme_dir(char *out, size_t n) { cfgfile("themes", out, n); }

/* The Start orb chosen in Taskbar and Start Menu Properties is ~/.config/wayhorn/orb.png. A theme remembers it by the name of a
 * copy in orbs/, made from its contents: the same picture is kept once, and a theme's orb survives the choice of another. */
static bool orb_copy(const char *from, const char *to) {
	char *d = NULL; gsize n = 0;
	bool ok = g_file_get_contents(from, &d, &n, NULL) && g_file_set_contents(to, d, (gssize)n, NULL);
	g_free(d); return ok;
}
static bool orb_name_ok(const char *s) { return strlen(s) == 20 && strspn(s, "0123456789abcdef") == 16 && !strcmp(s + 16, ".png"); }
static void orb_capture(struct theme *t) {
	char p[600], line[64]; char *d = NULL; gsize n = 0;
	cfgfile("orb.png", p, sizeof p);
	if (g_file_get_contents(p, &d, &n, NULL)) {
		char *h = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)d, n); snprintf(t->orb, sizeof t->orb, "%.16s.png", h); g_free(h); g_free(d);
	}
	cfgfile("orb-settings", p, sizeof p);
	FILE *f = fopen(p, "r");
	if (f) { while (fgets(line, sizeof line, f)) { int v; if (sscanf(line, "size=%d", &v) == 1) t->orb_size = v < 0 ? 0 : v > 64 ? 64 : v; } fclose(f); }
}
/* keeps the orb in force where themes find it; false: it could not be */
static bool orb_keep(const char *name) {
	char d[600], p[700], cur[600]; if (!name[0]) return true;
	cfgfile("orbs", d, sizeof d); snprintf(p, sizeof p, "%s/%s", d, name);
	if (access(p, R_OK) == 0) return true;
	ensure_dir(); mkdir(d, 0755); cfgfile("orb.png", cur, sizeof cur);
	return orb_copy(cur, p);
}
static void orb_put(const struct theme *t) {
	struct theme now; memset(&now, 0, sizeof now); orb_capture(&now);
	char p[600], d[600], from[700];
	if (strcmp(now.orb, t->orb)) {
		cfgfile("orb.png", p, sizeof p);
		if (now.orb[0] && !orb_keep(now.orb)) return;        /* never lose the only copy */
		cfgfile("orbs", d, sizeof d); snprintf(from, sizeof from, "%s/%s", d, t->orb);
		if (!t->orb[0] || !orb_copy(from, p)) unlink(p);
	}
	if (now.orb_size != t->orb_size) { cfgfile("orb-settings", p, sizeof p); FILE *f = fopen(p, "w"); if (f) { fprintf(f, "size=%d\n", t->orb_size); fclose(f); } }
}

static void theme_capture(struct theme *t, const char *name) {   /* what is in force now */
	memset(t, 0, sizeof *t);
	snprintf(t->name, sizeof t->name, "%s", name); memcpy(t->glass, gl_def, sizeof gl_def);
	t->h = 0.585; t->s = 0.44; t->v = 0.89; t->inten = 0.4; t->transp = 1; snprintf(t->saver, sizeof t->saver, "none"); t->wait = 10;
	snprintf(t->mode, sizeof t->mode, "fill");
	char p[600], line[800];
	cfgfile("wallpaper", p, sizeof p);
	FILE *f = fopen(p, "r");
	if (f) { while (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; if (slide_line(line, t)) continue; if (!strncmp(line, "path=", 5)) snprintf(t->wp, sizeof t->wp, "%s", line + 5); else if (!strncmp(line, "mode=", 5)) snprintf(t->mode, sizeof t->mode, "%s", line + 5); else if (!strncmp(line, "color=", 6)) snprintf(t->color, sizeof t->color, "%s", line + 6); } fclose(f); }
	snprintf(t->scheme, sizeof t->scheme, "%s", (const char *[]){ "aero", "basic", "standard", "classic" }[ui_scheme()]);
	cfgfile("appearance", p, sizeof p);
	f = fopen(p, "r");
	if (f) { while (fgets(line, sizeof line, f)) { if (!strncmp(line, "visual_style=", 13)) { snprintf(t->vstyle, sizeof t->vstyle, "%s", line + 13); t->vstyle[strcspn(t->vstyle, "\r\n")] = 0; } } rewind(f); }
	if (f) { while (fgets(line, sizeof line, f)) { double x; int i; if (gl_line(line, t->glass)) continue; if (sscanf(line, "hue=%lf", &x) == 1) t->h = x; else if (sscanf(line, "sat=%lf", &x) == 1) t->s = x; else if (sscanf(line, "bri=%lf", &x) == 1) t->v = x; else if (sscanf(line, "intensity=%lf", &x) == 1) t->inten = x; else if (sscanf(line, "transparency=%d", &i) == 1) t->transp = i; } fclose(f); }
	ws_active(t->style, sizeof t->style); orb_capture(t);
	cfgfile("screensaver", p, sizeof p);
	f = fopen(p, "r");
	if (f) { while (fgets(line, sizeof line, f)) { int v; line[strcspn(line, "\r\n")] = 0; if (!strncmp(line, "saver=", 6)) snprintf(t->saver, sizeof t->saver, "%s", line + 6); else if (sscanf(line, "wait=%d", &v) == 1) t->wait = v; else if (sscanf(line, "logon=%d", &v) == 1) t->logon = v; } fclose(f); }
}
static void theme_apply(const struct theme *t) {
	char p[600];
	ensure_dir();
	orb_put(t);                                    /* before the shell restarts */
	cfgfile("wallpaper", p, sizeof p);
	if (t->wp[0] || t->mons[0]) { FILE *f = fopen(p, "w"); if (f) { if (t->wp[0]) fprintf(f, "path=%s\n", t->wp); fprintf(f, "mode=%s\n", t->mode); if (t->color[0]) fprintf(f, "color=%s\n", t->color); slides_write(f, t->slides, t->every, t->shuffle); mons_write(f, t->mons); fclose(f); } } else unlink(p);
	cfgfile("appearance", p, sizeof p);
	FILE *f;
	int k_sm = ui_font_smoothing(), k_sh = ui_menu_shadows(), k_dr = ui_drag_contents(), k_dk = ui_dark_pref();   /* read before the file is truncated */
	char old_vs[700] = "";                                         /* the visual style in force, to know if the shell must redraw */
	{ FILE *o = fopen(p, "r"); char ln[800]; while (o && fgets(ln, sizeof ln, o)) if (!strncmp(ln, "visual_style=", 13)) { snprintf(old_vs, sizeof old_vs, "%s", ln + 13); old_vs[strcspn(old_vs, "\r\n")] = 0; } if (o) fclose(o); }
	f = fopen(p, "w");
	if (f) { fprintf(f, "hue=%.4f\nsat=%.4f\nbri=%.4f\nintensity=%.4f\ntransparency=%d\nscheme=%s\nsmoothing=%d\nmenu_shadows=%d\ndrag_contents=%d\n", t->h, t->s, t->v, t->inten, t->transp, t->scheme[0] ? t->scheme : "aero", k_sm, k_sh, k_dr); if (t->vstyle[0]) fprintf(f, "visual_style=%s\n", t->vstyle); fprintf(f, "dark=%d\n", k_dk); gl_write(f, t->glass); fclose(f); }
	if (strcmp(t->scheme[0] ? t->scheme : "aero", (const char *[]){ "aero", "basic", "standard", "classic" }[ui_scheme()]) || strcmp(old_vs, t->vstyle)) st_ipc("shell restart");   /* the taskbar and the Start menu take the new look */
	cfgfile("screensaver", p, sizeof p);
	f = fopen(p, "w");
	if (f) { fprintf(f, "saver=%s\nwait=%d\nlogon=%d\n", t->saver, t->wait, t->logon); fclose(f); }
	{ char cur[64]; ws_active(cur, sizeof cur);                         /* the shell style that goes with the theme */
	  if (strcmp(cur, t->style)) { ws_set_active(t->style); if (ws_rebuild()) st_ipc("style reload"); } }
}
static bool theme_write(const char *p, const struct theme *t) {
	FILE *f = fopen(p, "w");
	if (!f) return false;
	fprintf(f, "wallpaper=%s\nmode=%s\nhue=%.4f\nsat=%.4f\nbri=%.4f\nintensity=%.4f\ntransparency=%d\nsaver=%s\nwait=%d\nlogon=%d\nstyle=%s\nscheme=%s\ncolor=%s\nvisual_style=%s\n", t->wp, t->mode, t->h, t->s, t->v, t->inten, t->transp, t->saver, t->wait, t->logon, t->style, t->scheme, t->color, t->vstyle);
	slides_write(f, t->slides, t->every, t->shuffle); mons_write(f, t->mons);
	gl_write(f, t->glass);
	if (t->orb[0]) fprintf(f, "orb=%s\n", t->orb);
	if (t->orb_size) fprintf(f, "orb_size=%d\n", t->orb_size);
	return fclose(f) == 0 && orb_keep(t->orb);
}
static void theme_save_file(const struct theme *t) {
	char d[600], p[700];
	theme_dir(d, sizeof d);
	ensure_dir(); mkdir(d, 0755);
	snprintf(p, sizeof p, "%s/%s.theme", d, t->name);
	theme_write(p, t);
}
static bool theme_read(const char *p, struct theme *t) {           /* all but the name */
	char line[800];
	FILE *f = fopen(p, "r");
	if (!f) return false;
	theme_capture(t, "x");                                 /* defaults for any missing line */
	t->wp[0] = t->style[0] = t->color[0] = t->vstyle[0] = t->slides[0] = t->mons[0] = t->orb[0] = 0; t->every = t->shuffle = t->orb_size = 0; memcpy(t->glass, gl_def, sizeof gl_def);
	while (fgets(line, sizeof line, f)) {
		double x; int i;
		line[strcspn(line, "\r\n")] = 0;
		if (gl_line(line, t->glass) || slide_line(line, t)) continue;
		if (!strncmp(line, "orb=", 4)) { if (orb_name_ok(line + 4)) snprintf(t->orb, sizeof t->orb, "%s", line + 4); continue; }
		if (sscanf(line, "orb_size=%d", &i) == 1) { t->orb_size = i < 0 ? 0 : i > 64 ? 64 : i; continue; }
		if (!strncmp(line, "wallpaper=", 10)) snprintf(t->wp, sizeof t->wp, "%s", line + 10);
		else if (!strncmp(line, "mode=", 5)) snprintf(t->mode, sizeof t->mode, "%s", line + 5);
		else if (sscanf(line, "hue=%lf", &x) == 1) t->h = x; else if (sscanf(line, "sat=%lf", &x) == 1) t->s = x; else if (sscanf(line, "bri=%lf", &x) == 1) t->v = x;
		else if (sscanf(line, "intensity=%lf", &x) == 1) t->inten = x; else if (sscanf(line, "transparency=%d", &i) == 1) t->transp = i;
		else if (!strncmp(line, "saver=", 6)) snprintf(t->saver, sizeof t->saver, "%s", line + 6);
		else if (!strncmp(line, "style=", 6)) snprintf(t->style, sizeof t->style, "%s", line + 6);
		else if (!strncmp(line, "scheme=", 7)) snprintf(t->scheme, sizeof t->scheme, "%s", line + 7);
		else if (!strncmp(line, "color=", 6)) snprintf(t->color, sizeof t->color, "%s", line + 6);
		else if (!strncmp(line, "visual_style=", 13)) snprintf(t->vstyle, sizeof t->vstyle, "%s", line + 13);
		else if (sscanf(line, "wait=%d", &i) == 1) t->wait = i; else if (sscanf(line, "logon=%d", &i) == 1) t->logon = i;
	}
	fclose(f);
	return true;
}
static void themes_load(void) {
	n_themes = 0;
	theme_capture(&themes[n_themes++], "My Current Theme");
	struct theme *v = &themes[n_themes++];            /* the built-in default */
	memset(v, 0, sizeof *v); memcpy(v->glass, gl_def, sizeof gl_def);
	snprintf(v->name, sizeof v->name, "Windows Vista");
	v->h = 0.585; v->s = 0.44; v->v = 0.89; v->inten = 0.4; v->transp = 1; snprintf(v->saver, sizeof v->saver, "logo"); v->wait = 10; snprintf(v->mode, sizeof v->mode, "fill");
	snprintf(v->scheme, sizeof v->scheme, "aero");
	struct theme *c = &themes[n_themes++];            /* Windows Classic: the classic colour scheme on a plain steel-blue desktop */
	*c = *v; snprintf(c->name, sizeof c->name, "Windows Classic"); snprintf(c->scheme, sizeof c->scheme, "classic");
	snprintf(c->wp, sizeof c->wp, "none"); snprintf(c->color, sizeof c->color, "58,110,165"); snprintf(c->saver, sizeof c->saver, "none");
	struct theme *vb = &themes[n_themes++];           /* the same without glass */
	*vb = *v; snprintf(vb->name, sizeof vb->name, "Windows Vista Basic"); snprintf(vb->scheme, sizeof vb->scheme, "basic");
	struct theme *fa = &themes[n_themes++];           /* Frutiger Aero, all Wayhorn's own: the meadow, aqua glass, the landscapes' screen saver */
	*fa = *v; snprintf(fa->name, sizeof fa->name, "Frutiger Aero"); fa->h = 0.525; fa->s = 0.62; fa->v = 0.96; fa->inten = 0.42;
	snprintf(fa->wp, sizeof fa->wp, "%s/frutiger/meadow.png", ui_assets_dir()); snprintf(fa->saver, sizeof fa->saver, "frutiger");
	{ static const char *const land[] = { "meadow", "lagoon", "aurora", "dew" }; char lp[700]; fa->every = 1800;      /* its landscapes take turns, half an hour each */
	  for (int k = 0; k < 4; k++) { snprintf(lp, sizeof lp, "%s/frutiger/%s.png", ui_assets_dir(), land[k]); if (access(lp, R_OK) == 0) lines_add(fa->slides, lp); } }
	if (access(fa->wp, R_OK) != 0) n_themes--;        /* not installed by the build */
	{ const char *xd = getenv("XDG_DATA_HOME"), *home = getenv("HOME"); char sd[600], ini[700];      /* AeroVG, once tools/setup-aerovg.sh has read your copy of it */
	  if (xd && *xd) snprintf(sd, sizeof sd, "%s/wayhorn/styles/aerovg", xd); else snprintf(sd, sizeof sd, "%s/.local/share/wayhorn/styles/aerovg", home ? home : ".");
	  snprintf(ini, sizeof ini, "%s/style.ini", sd);
	  if (access(ini, R_OK) == 0) {
		struct theme *av = &themes[n_themes++]; *av = *v; snprintf(av->name, sizeof av->name, "AeroVG"); av->h = 0.40; av->s = 0.12; av->v = 1; av->inten = 0.1;
		av->glass[0] = 0.05; av->glass[1] = 0.55; av->glass[3] = 0; av->glass[4] = 0; snprintf(av->vstyle, sizeof av->vstyle, "%s", sd);
		snprintf(av->wp, sizeof av->wp, "%s/wallpapers/img6.jpg", ui_assets_dir()); if (access(av->wp, R_OK) != 0) snprintf(av->wp, sizeof av->wp, "%s/frutiger/dew.png", ui_assets_dir());   /* wet grass, as in its author's screenshots */
	  } }
	{ const char *xd = getenv("XDG_DATA_HOME"), *home = getenv("HOME"); char base[600], sd[700], ini[760];      /* build 5259 (November 2005), nearly Vista: a clearer glass, the lake and the fish */
	  if (xd && *xd) snprintf(base, sizeof base, "%s/wayhorn", xd); else snprintf(base, sizeof base, "%s/.local/share/wayhorn", home ? home : ".");
	  snprintf(sd, sizeof sd, "%s/styles/vista-5259", base); snprintf(ini, sizeof ini, "%s/style.ini", sd);
	  if (access(ini, R_OK) == 0) {
		struct theme *t = &themes[n_themes++]; *t = *v; snprintf(t->name, sizeof t->name, "Windows Vista (5259)"); t->h = 0.58; t->s = 0.06; t->v = 0.97; t->inten = 0.22;
		snprintf(t->vstyle, sizeof t->vstyle, "%s", sd); snprintf(t->saver, sizeof t->saver, "none"); t->every = 1800;
		static const char *const pic[] = { "5259.jpg", "5259-fish.jpg" }; char wpp[700]; int got = 0;
		for (int k = 0; k < 2; k++) {
			snprintf(wpp, sizeof wpp, "%s/longhorn/hd/%s", base, pic[k]); if (access(wpp, R_OK) != 0) snprintf(wpp, sizeof wpp, "%s/longhorn/%s", base, pic[k]);
			if (access(wpp, R_OK) != 0) continue;
			if (!got++) { snprintf(t->wp, sizeof t->wp, "%s", wpp); snprintf(t->mode, sizeof t->mode, "fill"); }
			lines_add(t->slides, wpp);
		}
		if (got < 2) { t->slides[0] = 0; t->every = 0; }
	  } }
	/* the Longhorn ones, once tools/setup-longhorn.sh has taken them from your build 4074 media: Slate and Jade with their
	 * opaque frames (as the build without its desktop compositor), Aero with Wayhorn's glass (the patched Aero style has
	 * Jade's frames: in 4074 the glass came from the compositor); the build's leaves wallpaper */
	{ const char *xd = getenv("XDG_DATA_HOME"), *home = getenv("HOME"); char base[600], sd[700], wpp[700];
	  if (xd && *xd) snprintf(base, sizeof base, "%s/wayhorn", xd); else snprintf(base, sizeof base, "%s/.local/share/wayhorn", home ? home : ".");
	  static const struct { const char *id, *name, *scheme, *wp; } lt[] = {
		{ "longhorn-plex", "Longhorn Plex (4029)", "basic", "plex.jpg" }, { "longhorn-slate-4053", "Longhorn Slate (4053)", "basic", "slate-4053.jpg" }, { "longhorn-slate-4066", "Longhorn Server (4066)", "basic", "server-4066.jpg" },
		{ "longhorn-slate", "Longhorn Slate", "basic", "lnghrnm6.jpg" }, { "longhorn-jade", "Longhorn Jade", "basic", "lnghrnm6.jpg" }, { "longhorn-aero", "Longhorn Aero", "aero", "lnghrnm6.jpg" },
		{ "longhorn-5048", "Longhorn (5048)", "basic", "5048.jpg" },
		{ "longhorn-aero-beta1", "Longhorn Aero (Beta 1)", "aero", "aero-beta1.jpg" } };
	  for (size_t k = 0; k < sizeof lt / sizeof *lt; k++) {
		snprintf(wpp, sizeof wpp, "%s/longhorn/hd/%s", base, lt[k].wp);                 /* enlarged, when the script could */
		if (access(wpp, R_OK) != 0) snprintf(wpp, sizeof wpp, "%s/longhorn/%s", base, lt[k].wp);
		snprintf(sd, sizeof sd, "%s/styles/%s", base, lt[k].id);
		if (!strcmp(lt[k].id, "longhorn-5048")) {        /* 5054, three days younger, has the grass that Beta 1's media carries: that one, when it is there */
			char gr[700]; snprintf(gr, sizeof gr, "%s/longhorn/hd/aero-beta1.jpg", base); if (access(gr, R_OK) != 0) snprintf(gr, sizeof gr, "%s/longhorn/aero-beta1.jpg", base);
			if (access(gr, R_OK) == 0) snprintf(wpp, sizeof wpp, "%s", gr);
		}
		char ini[760]; snprintf(ini, sizeof ini, "%s/style.ini", sd);
		if (access(ini, R_OK) != 0) continue;
		struct theme *l = &themes[n_themes++];
		*l = *v; snprintf(l->name, sizeof l->name, "%s", lt[k].name); snprintf(l->scheme, sizeof l->scheme, "%s", lt[k].scheme);
		snprintf(l->vstyle, sizeof l->vstyle, "%s", sd); snprintf(l->saver, sizeof l->saver, "none");
		if (!strcmp(lt[k].id, "longhorn-aero")) { l->s = 0; l->v = 1; l->inten = 0.1; l->glass[0] = 0.30; }      /* 4074's glass is white */
		if (access(wpp, R_OK) == 0) { snprintf(l->wp, sizeof l->wp, "%s", wpp); snprintf(l->mode, sizeof l->mode, "fill"); }
	  } }
	{ const char *xd = getenv("XDG_DATA_HOME"), *home = getenv("HOME"); char base[600];      /* Vista themes imported whole (tools/vista-theme.py): their style.ini says vista.name */
	  if (xd && *xd) snprintf(base, sizeof base, "%s/wayhorn/styles", xd); else snprintf(base, sizeof base, "%s/.local/share/wayhorn/styles", home ? home : ".");
	  struct dirent **de = NULL; int nd = scandir(base, &de, NULL, alphasort);
	  for (int k = 0; k < nd; k++) {
		char p[960], line[256], nm[64] = ""; unsigned col = 0; bool hc = false, basic = false;
		snprintf(p, sizeof p, "%s/%s/style.ini", base, de[k]->d_name);
		FILE *f = de[k]->d_name[0] != '.' && n_themes < 32 ? fopen(p, "r") : NULL;      /* room is left for the user's own */
		while (f && fgets(line, sizeof line, f)) { line[strcspn(line, "\n")] = 0; if (!strncmp(line, "vista.name=", 11)) snprintf(nm, sizeof nm, "%.63s", line + 11); else if (sscanf(line, "vista.glass=#%8x", &col) == 1) hc = true; else if (!strcmp(line, "vista.scheme=basic")) basic = true; }
		if (f) fclose(f);
		if (nm[0]) {
			struct theme *t = &themes[n_themes++]; *t = *v; memcpy(t->name, nm, sizeof t->name); snprintf(t->vstyle, sizeof t->vstyle, "%.255s/%.255s", base, de[k]->d_name); snprintf(t->saver, sizeof t->saver, "none");
			if (basic) snprintf(t->scheme, sizeof t->scheme, "basic");      /* a Longhorn one: opaque frames */
			if (hc && col != 0x45409EFEu) {                          /* its glass colour, alpha first; that one is Vista's default, which *v has already */
				double r = (col >> 16 & 255) / 255.0, g = (col >> 8 & 255) / 255.0, b = (col & 255) / 255.0, mx = fmax(r, fmax(g, b)), dl = mx - fmin(r, fmin(g, b)), h = 0;
				if (dl > 0) h = mx == r ? fmod((g - b) / dl + 6, 6) : mx == g ? (b - r) / dl + 2 : (r - g) / dl + 4;
				t->h = h / 6; t->s = mx > 0 ? dl / mx : 0; t->v = mx; t->inten = (col >> 24) / 255.0;
			}
			snprintf(p, sizeof p, "%s/%s/wallpaper.jpg", base, de[k]->d_name);
			if (access(p, R_OK) == 0) { snprintf(t->wp, sizeof t->wp, "%.690s", p); snprintf(t->mode, sizeof t->mode, "fill"); }
		}
		free(de[k]);
	  }
	  free(de); }
	n_builtin = n_themes;
	char d[600];
	theme_dir(d, sizeof d);
	DIR *dir = opendir(d);
	struct dirent *e;
	while (dir && (e = readdir(dir)) && n_themes < 40) {
		size_t l = strlen(e->d_name);
		if (l < 7 || strcmp(e->d_name + l - 6, ".theme")) continue;
		struct theme *t = &themes[n_themes];
		snprintf(t->name, sizeof t->name, "%.*s", (int)(l - 6) < 63 ? (int)(l - 6) : 63, e->d_name);
		char p[900], nm[64]; snprintf(nm, sizeof nm, "%s", t->name);
		snprintf(p, sizeof p, "%s/%s", d, e->d_name);
		if (!theme_read(p, t)) continue;
		snprintf(t->name, sizeof t->name, "%s", nm);
		n_themes++;
	}
	if (dir) closedir(dir);
}
