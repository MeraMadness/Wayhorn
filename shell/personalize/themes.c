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
	char p[600], line[128];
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
struct theme { char name[64]; char wp[700]; char mode[12]; double h, s, v, inten; int transp; char saver[32]; int wait, logon; char style[64]; char scheme[16], color[24]; char vstyle[700]; };
static void st_ipc(const char *msg);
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
static int n_themes, t_sel, t_applied = -1;
static int n_builtin = 3;                          /* the themes that come with Wayhorn (no Delete): the first ones */
static char t_msg[100];
static cairo_surface_t *t_prev;

static void theme_dir(char *out, size_t n) { cfgfile("themes", out, n); }

static void theme_capture(struct theme *t, const char *name) {   /* what is in force now */
	memset(t, 0, sizeof *t);
	snprintf(t->name, sizeof t->name, "%s", name);
	t->h = 0.585; t->s = 0.44; t->v = 0.89; t->inten = 0.4; t->transp = 1; snprintf(t->saver, sizeof t->saver, "none"); t->wait = 10;
	snprintf(t->mode, sizeof t->mode, "fill");
	char p[600], line[800];
	cfgfile("wallpaper", p, sizeof p);
	FILE *f = fopen(p, "r");
	if (f) { while (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; if (!strncmp(line, "path=", 5)) snprintf(t->wp, sizeof t->wp, "%s", line + 5); else if (!strncmp(line, "mode=", 5)) snprintf(t->mode, sizeof t->mode, "%s", line + 5); else if (!strncmp(line, "color=", 6)) snprintf(t->color, sizeof t->color, "%s", line + 6); } fclose(f); }
	snprintf(t->scheme, sizeof t->scheme, "%s", (const char *[]){ "aero", "basic", "standard", "classic" }[ui_scheme()]);
	cfgfile("appearance", p, sizeof p);
	f = fopen(p, "r");
	if (f) { while (fgets(line, sizeof line, f)) { if (!strncmp(line, "visual_style=", 13)) { snprintf(t->vstyle, sizeof t->vstyle, "%s", line + 13); t->vstyle[strcspn(t->vstyle, "\r\n")] = 0; } } rewind(f); }
	if (f) { while (fgets(line, sizeof line, f)) { double x; int i; if (sscanf(line, "hue=%lf", &x) == 1) t->h = x; else if (sscanf(line, "sat=%lf", &x) == 1) t->s = x; else if (sscanf(line, "bri=%lf", &x) == 1) t->v = x; else if (sscanf(line, "intensity=%lf", &x) == 1) t->inten = x; else if (sscanf(line, "transparency=%d", &i) == 1) t->transp = i; } fclose(f); }
	ws_active(t->style, sizeof t->style);
	cfgfile("screensaver", p, sizeof p);
	f = fopen(p, "r");
	if (f) { while (fgets(line, sizeof line, f)) { int v; line[strcspn(line, "\r\n")] = 0; if (!strncmp(line, "saver=", 6)) snprintf(t->saver, sizeof t->saver, "%s", line + 6); else if (sscanf(line, "wait=%d", &v) == 1) t->wait = v; else if (sscanf(line, "logon=%d", &v) == 1) t->logon = v; } fclose(f); }
}
static void theme_apply(const struct theme *t) {
	char p[600];
	ensure_dir();
	cfgfile("wallpaper", p, sizeof p);
	if (t->wp[0]) { FILE *f = fopen(p, "w"); if (f) { fprintf(f, "path=%s\nmode=%s\n", t->wp, t->mode); if (t->color[0]) fprintf(f, "color=%s\n", t->color); fclose(f); } } else unlink(p);
	cfgfile("appearance", p, sizeof p);
	FILE *f;
	int k_sm = ui_font_smoothing(), k_sh = ui_menu_shadows(), k_dr = ui_drag_contents(), k_dk = ui_dark_pref();   /* read before the file is truncated */
	char old_vs[700] = "";                                         /* the visual style in force, to know if the shell must redraw */
	{ FILE *o = fopen(p, "r"); char ln[800]; while (o && fgets(ln, sizeof ln, o)) if (!strncmp(ln, "visual_style=", 13)) { snprintf(old_vs, sizeof old_vs, "%s", ln + 13); old_vs[strcspn(old_vs, "\r\n")] = 0; } if (o) fclose(o); }
	f = fopen(p, "w");
	if (f) { fprintf(f, "hue=%.4f\nsat=%.4f\nbri=%.4f\nintensity=%.4f\ntransparency=%d\nscheme=%s\nsmoothing=%d\nmenu_shadows=%d\ndrag_contents=%d\n", t->h, t->s, t->v, t->inten, t->transp, t->scheme[0] ? t->scheme : "aero", k_sm, k_sh, k_dr); if (t->vstyle[0]) fprintf(f, "visual_style=%s\n", t->vstyle); fprintf(f, "dark=%d\n", k_dk); fclose(f); }
	if (strcmp(t->scheme[0] ? t->scheme : "aero", (const char *[]){ "aero", "basic", "standard", "classic" }[ui_scheme()]) || strcmp(old_vs, t->vstyle)) st_ipc("shell restart");   /* the taskbar and the Start menu take the new look */
	cfgfile("screensaver", p, sizeof p);
	f = fopen(p, "w");
	if (f) { fprintf(f, "saver=%s\nwait=%d\nlogon=%d\n", t->saver, t->wait, t->logon); fclose(f); }
	{ char cur[64]; ws_active(cur, sizeof cur);                         /* the shell style that goes with the theme */
	  if (strcmp(cur, t->style)) { ws_set_active(t->style); if (ws_rebuild()) st_ipc("style reload"); } }
}
static void theme_save_file(const struct theme *t) {
	char d[600], p[700];
	theme_dir(d, sizeof d);
	ensure_dir(); mkdir(d, 0755);
	snprintf(p, sizeof p, "%s/%s.theme", d, t->name);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "wallpaper=%s\nmode=%s\nhue=%.4f\nsat=%.4f\nbri=%.4f\nintensity=%.4f\ntransparency=%d\nsaver=%s\nwait=%d\nlogon=%d\nstyle=%s\nscheme=%s\ncolor=%s\nvisual_style=%s\n", t->wp, t->mode, t->h, t->s, t->v, t->inten, t->transp, t->saver, t->wait, t->logon, t->style, t->scheme, t->color, t->vstyle);
	fclose(f);
}
static void themes_load(void) {
	n_themes = 0;
	theme_capture(&themes[n_themes++], "My Current Theme");
	struct theme *v = &themes[n_themes++];            /* the built-in default */
	memset(v, 0, sizeof *v);
	snprintf(v->name, sizeof v->name, "Windows Vista");
	v->h = 0.585; v->s = 0.44; v->v = 0.89; v->inten = 0.4; v->transp = 1; snprintf(v->saver, sizeof v->saver, "logo"); v->wait = 10; snprintf(v->mode, sizeof v->mode, "fill");
	snprintf(v->scheme, sizeof v->scheme, "aero");
	struct theme *c = &themes[n_themes++];            /* Windows Classic: the classic colour scheme on a plain steel-blue desktop */
	*c = *v; snprintf(c->name, sizeof c->name, "Windows Classic"); snprintf(c->scheme, sizeof c->scheme, "classic");
	snprintf(c->wp, sizeof c->wp, "none"); snprintf(c->color, sizeof c->color, "58,110,165"); snprintf(c->saver, sizeof c->saver, "none");
	/* the Longhorn ones, once tools/setup-longhorn.sh has taken them from your build 4074 media: Slate and Jade with their
	 * opaque frames (as the build without its desktop compositor), Aero with Wayhorn's glass (the patched Aero style has
	 * Jade's frames: in 4074 the glass came from the compositor); the build's leaves wallpaper */
	{ const char *xd = getenv("XDG_DATA_HOME"), *home = getenv("HOME"); char base[600], sd[700], wpp[700];
	  if (xd && *xd) snprintf(base, sizeof base, "%s/wayhorn", xd); else snprintf(base, sizeof base, "%s/.local/share/wayhorn", home ? home : ".");
	  static const struct { const char *id, *name, *scheme, *wp; } lt[] = {
		{ "longhorn-plex", "Longhorn Plex (4029)", "basic", "plex.jpg" }, { "longhorn-slate-4053", "Longhorn Slate (4053)", "basic", "slate-4053.jpg" },
		{ "longhorn-slate", "Longhorn Slate", "basic", "lnghrnm6.jpg" }, { "longhorn-jade", "Longhorn Jade", "basic", "lnghrnm6.jpg" }, { "longhorn-aero", "Longhorn Aero", "aero", "lnghrnm6.jpg" },
		{ "longhorn-aero-beta1", "Longhorn Aero (Beta 1)", "aero", "aero-beta1.jpg" } };
	  for (size_t k = 0; k < sizeof lt / sizeof *lt; k++) {
		snprintf(wpp, sizeof wpp, "%s/longhorn/hd/%s", base, lt[k].wp);                 /* enlarged, when the script could */
		if (access(wpp, R_OK) != 0) snprintf(wpp, sizeof wpp, "%s/longhorn/%s", base, lt[k].wp);
		snprintf(sd, sizeof sd, "%s/styles/%s", base, lt[k].id);
		char ini[760]; snprintf(ini, sizeof ini, "%s/style.ini", sd);
		if (access(ini, R_OK) != 0) continue;
		struct theme *l = &themes[n_themes++];
		*l = *v; snprintf(l->name, sizeof l->name, "%s", lt[k].name); snprintf(l->scheme, sizeof l->scheme, "%s", lt[k].scheme);
		snprintf(l->vstyle, sizeof l->vstyle, "%s", sd); snprintf(l->saver, sizeof l->saver, "none");
		if (access(wpp, R_OK) == 0) { snprintf(l->wp, sizeof l->wp, "%s", wpp); snprintf(l->mode, sizeof l->mode, "fill"); }
	  } }
	n_builtin = n_themes;
	char d[600];
	theme_dir(d, sizeof d);
	DIR *dir = opendir(d);
	struct dirent *e;
	while (dir && (e = readdir(dir)) && n_themes < 40) {
		size_t l = strlen(e->d_name);
		if (l < 7 || strcmp(e->d_name + l - 6, ".theme")) continue;
		struct theme *t = &themes[n_themes];
		theme_capture(t, "x");                         /* defaults for any missing line */
		snprintf(t->name, sizeof t->name, "%.*s", (int)(l - 6) < 63 ? (int)(l - 6) : 63, e->d_name);
		char p[800], line[800];
		snprintf(p, sizeof p, "%s/%s", d, e->d_name);
		FILE *f = fopen(p, "r");
		if (!f) continue;
		t->wp[0] = 0; t->style[0] = 0;
		while (fgets(line, sizeof line, f)) {
			double x; int i;
			line[strcspn(line, "\r\n")] = 0;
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
		n_themes++;
	}
	if (dir) closedir(dir);
}
static void theme_preview_load(void) {
	if (t_prev) { cairo_surface_destroy(t_prev); t_prev = NULL; }
	const struct theme *t = &themes[t_sel];
	char path[800];
	if (t->wp[0]) snprintf(path, sizeof path, "%s", t->wp); else snprintf(path, sizeof path, "%s/wallpaper.png", ui_assets_dir());
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(path, 300, 190, FALSE, NULL);
	if (!pb) return;
	int pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	t_prev = cairo_image_surface_create(CAIRO_FORMAT_RGB24, pw, ph);
	uint32_t *dst = (uint32_t *)cairo_image_surface_get_data(t_prev);
	int ds = cairo_image_surface_get_stride(t_prev) / 4;
	const guchar *src = gdk_pixbuf_get_pixels(pb);
	for (int y = 0; y < ph; y++) for (int x = 0; x < pw; x++) { const guchar *q = src + (size_t)y * rs + (size_t)x * n; dst[y * ds + x] = 0xff000000u | q[0] << 16 | q[1] << 8 | q[2]; }
	cairo_surface_mark_dirty(t_prev);
	g_object_unref(pb);
}
static void goto_theme(void) {
	page = PAGE_THEME;
	themes_load();
	t_sel = 0;
	theme_preview_load();
	xdg_toplevel_set_title(G.top, "Theme Settings");
}
static const char *theme_label(int i) { return themes[i].name; }

static void draw_theme(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	dlg_tab(cr, "Themes");
	para(cr, "A theme is a background plus a set of sounds, icons, and other elements to help you personalize your computer with one click.", 21, 32, W - 44, 0x000000);
	ui_text_mn(cr, PFONT, "&Theme:", 21, 74, 80, 0, 0, 0, 0, 1, false);
	combo(cr, 21, 90, 191, themes[t_sel].name, hover == 600);
	dlg_button(cr, 219, 90, 74, "Save As...", hover == 601, false, true);
	dlg_button(cr, 302, 90, 72, "Delete", hover == 602, false, t_sel >= n_builtin);
	text(cr, "Sample:", 21, 121, 80, 0x000000);
	/* the preview: the theme's wallpaper with a window in its colour and the Recycle Bin */
	double px0 = 24, py0 = 142, pw = W - 48, ph = 220;
	cairo_rectangle(cr, px0 - 1, py0 - 1, pw + 2, ph + 2); cairo_set_source_rgb(cr, 0.3, 0.3, 0.33); cairo_fill(cr);
	if (!t_prev && !strcmp(themes[t_sel].wp, "none")) {             /* a colour only */
		int r, g, b; if (sscanf(themes[t_sel].color, "%d,%d,%d", &r, &g, &b) == 3) { cairo_set_source_rgb(cr, r / 255.0, g / 255.0, b / 255.0); cairo_rectangle(cr, px0, py0, pw, ph); cairo_fill(cr); }
	}
	if (t_prev) {
		cairo_save(cr); cairo_rectangle(cr, px0, py0, pw, ph); cairo_clip(cr);
		double iw = cairo_image_surface_get_width(t_prev), ih = cairo_image_surface_get_height(t_prev), sc = fmax(pw / iw, ph / ih);
		cairo_translate(cr, px0 + (pw - iw * sc) / 2, py0 + (ph - ih * sc) / 2); cairo_scale(cr, sc, sc);
		cairo_set_source_surface(cr, t_prev, 0, 0); cairo_paint(cr); cairo_restore(cr);
	}
	const struct theme *t = &themes[t_sel];
	double r, g, b; hsv_rgb(t->h, t->s, t->v, &r, &g, &b);
	double a = t->transp ? 0.35 + 0.65 * t->inten : 1;
	ui_dark_text(false);                                                       /* the preview shows the theme as it is */
#include "../darken_pale_off.h"
	double wx = px0 + 33, wy = py0 + 31, ww = 217, wh = 126;
	int ts = !strcmp(t->scheme, "basic") ? 1 : !strcmp(t->scheme, "standard") ? 2 : !strcmp(t->scheme, "classic") ? 3 : 0;
	if (ts) {                                                                   /* Basic / Classic: the same window as Appearance Settings draws */
		if (ts == 1 && t->vstyle[0]) ap_load_from(t->vstyle); else ap_load();   /* a theme with a visual style shows its frame */
		double cy = ap_window(cr, ts, wx, wy, ww, wh, "Active Window", true, 3), bd = ts >= 2 ? 4 : 6;
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, wx + bd, cy, ww - 2 * bd, wy + wh - bd - cy); cairo_fill(cr);
		if (ts >= 2) ui_classic_edge(cr, wx + bd, cy + 1, ww - 2 * bd, wy + wh - bd - cy - 1, 1, false);
		ui_text(cr, ts >= 2 ? ui_font_bold : PFONT, "Window Text", wx + bd + 4, cy + 4, 120, 0, 0, 0, 0, 1, false);
	} else {
	rounded(cr, wx, wy, ww, wh, 4);                                             /* the window frame in the theme colour */
	cairo_set_source_rgba(cr, r, g, b, a); cairo_fill(cr);
	cairo_set_source_rgba(cr, 0.1, 0.2, 0.35, 0.8); cairo_set_line_width(cr, 1); rounded(cr, wx + 0.5, wy + 0.5, ww - 1, wh - 1, 4); cairo_stroke(cr);
	cairo_rectangle(cr, wx + 5, wy + 24, ww - 10, wh - 29); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	text(cr, "Active Window", wx + 8, wy + 4, 120, 0x000000);
	static const double bxo[3] = { 116, 140, 163 };
	for (int i = 0; i < 3; i++) {                                               /* minimise, maximise, close */
		rounded(cr, wx + bxo[i], wy + 3, i == 2 ? 28 : 22, 15, 3);
		if (i == 2) cairo_set_source_rgb(cr, 0.78, 0.25, 0.20); else cairo_set_source_rgba(cr, 1, 1, 1, 0.55);
		cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 0.1, 0.2, 0.35, 0.7); cairo_stroke(cr);
	}
	text(cr, "Window Text", wx + 6, wy + 25, 120, 0x000000);
	cairo_rectangle(cr, wx + ww - 22, wy + 24, 17, wh - 29); cairo_set_source_rgb(cr, 0.93, 0.93, 0.93); cairo_fill(cr);   /* the scroll bar */
	cairo_rectangle(cr, wx + ww - 20, wy + 38, 13, 16); cairo_set_source_rgb(cr, 0.8, 0.84, 0.9); cairo_fill(cr);
	}
#include "../darken_pale_on.h"
	ui_dark_text(true);
	{ char ip[700]; snprintf(ip, sizeof ip, "%s/icons/recycle-bin.png", ui_assets_dir()); cairo_surface_t *ic = ui_icon(ip, 32);
	  if (ic) { cairo_set_source_surface(cr, ic, px0 + pw - 50, py0 + ph - 48); cairo_paint(cr); } }
	if (t_msg[0]) text(cr, t_msg, 76, 121, W - 100, 0x707070);              /* beside "Sample:", clear of the preview */
	dlg_bottom(cr, true);
	if (s_menu) dropdown(cr, 21, 112, 191, n_themes, theme_label, t_sel);
}



