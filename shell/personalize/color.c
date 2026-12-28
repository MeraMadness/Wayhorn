/* wayhorn-personalize: Window Color and Appearance.
 * Part of shell/personalize.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- Window Color and Appearance ---------- */

struct preset { const char *name; uint32_t swatch; double h, s, v; };   /* swatch colours sampled from the real Vista page */
static const struct preset presets[] = {
	{ "Default", 0xd8ebff, 0.585, 0.44, 0.89 }, { "Graphite", 0x707070, 0.0, 0.0, 0.17 }, { "Blue", 0x729aec, 0.612, 0.90, 0.77 },
	{ "Teal", 0x94cfd9, 0.524, 0.71, 0.64 }, { "Red", 0xe0696b, 0.997, 0.90, 0.69 }, { "Orange", 0xffaa60, 0.078, 0.90, 0.89 },
	{ "Pink", 0xfdc0f7, 0.850, 0.58, 0.87 }, { "Frost", 0xe9f1f1, 0.500, 0.05, 0.80 },
};
static double c_h = 0.585, c_s = 0.44, c_v = 0.89, c_int = 0.4, c_wop = -1, c_refl = 0.75, c_sop = -1, c_blur = 1, c_sblur = 1, c_bar = 1;   /* window / texture / sidebar opacity (-1: follow the intensity) */
static bool c_transp = true, c_mixer;
static double wop_val(void) { return c_wop >= 0 ? c_wop : (c_transp ? 0.25 + 0.75 * c_int : 1.0); }
static double sop_val(void) { return c_sop >= 0 ? c_sop : wop_val(); }

static int c_sel = 0, c_drag = -1;                 /* the chosen preset (-1: custom), the slider being dragged */
static char old_app[600];
static char c_vstyle[700];                                         /* appearance "visual_style=": an imported visual style */
static bool had_app;

static void app_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/appearance", home ? home : ".");
}
static void app_read(void) {
	char p[600], line[1100];
	c_vstyle[0] = 0;
	app_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) return;
	size_t n = fread(old_app, 1, sizeof old_app - 1, f);
	old_app[n] = 0; had_app = true;
	rewind(f);
	c_sel = -1;
	while (fgets(line, sizeof line, f)) {
		double x; int i;
		if (sscanf(line, "hue=%lf", &x) == 1) c_h = x; else if (sscanf(line, "sat=%lf", &x) == 1) c_s = x;
		else if (sscanf(line, "bri=%lf", &x) == 1) c_v = x; else if (sscanf(line, "intensity=%lf", &x) == 1) c_int = x;
		else if (sscanf(line, "transparency=%d", &i) == 1) c_transp = i;
		else if (!strncmp(line, "visual_style=", 13)) { snprintf(c_vstyle, sizeof c_vstyle, "%s", line + 13); c_vstyle[strcspn(c_vstyle, "\r\n")] = 0; }
		else if (sscanf(line, "opacity=%lf", &x) == 1) c_wop = x; else if (sscanf(line, "reflection=%lf", &x) == 1) c_refl = x; else if (sscanf(line, "sidebar_opacity=%lf", &x) == 1) c_sop = x;
		else if (sscanf(line, "blur=%lf", &x) == 1) c_blur = x; else if (sscanf(line, "sidebar_blur=%lf", &x) == 1) c_sblur = x; else if (sscanf(line, "taskbar=%lf", &x) == 1) c_bar = x;
	}
	fclose(f);
	for (unsigned k = 0; k < sizeof presets / sizeof *presets; k++)
		if (fabs(presets[k].h - c_h) < 0.002 && fabs(presets[k].s - c_s) < 0.002 && fabs(presets[k].v - c_v) < 0.002) c_sel = (int)k;
}
static int app_scheme = -1;
static int fx_w_smooth = -1, fx_w_shadows = -1, fx_w_drag = -1;        /* Effects' choices to write; -1: keep */                         /* Appearance Settings' choice, to write; -1: keep what is in the file */
/* the six glass values as the file has them now (Advanced Glass Settings, another process, may have changed them) */
static void app_reload_glass(void) {
	char p[600], line[1100]; double x;
	app_path(p, sizeof p);
	FILE *f = fopen(p, "r"); if (!f) return;
	c_wop = -1; c_sop = -1;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, "opacity=%lf", &x) == 1) c_wop = x; else if (sscanf(line, "reflection=%lf", &x) == 1) c_refl = x; else if (sscanf(line, "sidebar_opacity=%lf", &x) == 1) c_sop = x;
		else if (sscanf(line, "blur=%lf", &x) == 1) c_blur = x; else if (sscanf(line, "sidebar_blur=%lf", &x) == 1) c_sblur = x; else if (sscanf(line, "taskbar=%lf", &x) == 1) c_bar = x;
	}
	fclose(f);
}
static int c_dark = -1;                                        /* the dark mode chosen on this page, -1 not touched */
static void app_write(void) {
	char p[600], d[600];
	if (page == PAGE_COLOR) app_reload_glass();                    /* this page has no glass sliders now: keep the dialog's */
	int sch = app_scheme >= 0 ? app_scheme : ui_scheme();          /* read before the file is truncated below */
	int w_sm = fx_w_smooth >= 0 ? fx_w_smooth : ui_font_smoothing(), w_sh = fx_w_shadows >= 0 ? fx_w_shadows : ui_menu_shadows(), w_dr = fx_w_drag >= 0 ? fx_w_drag : ui_drag_contents();
	int w_dark = c_dark >= 0 ? c_dark : ui_dark_pref();
	app_path(p, sizeof p);
	snprintf(d, sizeof d, "%s", p);
	*strrchr(d, '/') = 0;
	mkdir(d, 0755);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "hue=%.4f\nsat=%.4f\nbri=%.4f\nintensity=%.4f\ntransparency=%d\nscheme=%s\n", c_h, c_s, c_v, c_int, c_transp, (const char *[]){ "aero", "basic", "standard", "classic" }[sch]);
	fprintf(f, "smoothing=%d\nmenu_shadows=%d\ndrag_contents=%d\n", w_sm, w_sh, w_dr);   /* the Effects */
	fprintf(f, "dark=%d\n", w_dark);                                /* dark mode: 0 light, 1 dark, 2 automatic */
	if (c_vstyle[0]) fprintf(f, "visual_style=%s\n", c_vstyle);
	if (c_wop >= 0) fprintf(f, "opacity=%.4f\n", c_wop);
	fprintf(f, "reflection=%.4f\n", c_refl);
	if (c_sop >= 0) fprintf(f, "sidebar_opacity=%.4f\n", c_sop);
	fprintf(f, "blur=%.4f\nsidebar_blur=%.4f\ntaskbar=%.4f\n", c_blur, c_sblur, c_bar);
	fclose(f);
}
static void app_restore(void) {
	char p[600];
	app_path(p, sizeof p);
	double g[6]; bool keep_glass = page == PAGE_COLOR;           /* Cancel here undoes the colours, not what Advanced Glass Settings set */
	if (keep_glass) { app_reload_glass(); g[0] = c_wop; g[1] = c_refl; g[2] = c_sop; g[3] = c_blur; g[4] = c_sblur; g[5] = c_bar; }
	if (had_app) { FILE *f = fopen(p, "w"); if (f) { fputs(old_app, f); fclose(f); } } else unlink(p);
	if (keep_glass && !had_app) {                                   /* there was no file: only the glass values go back in */
		FILE *f = fopen(p, "w");
		if (f) { if (g[0] >= 0) fprintf(f, "opacity=%.4f\n", g[0]); fprintf(f, "reflection=%.4f\n", g[1]); if (g[2] >= 0) fprintf(f, "sidebar_opacity=%.4f\n", g[2]);
			fprintf(f, "blur=%.4f\nsidebar_blur=%.4f\ntaskbar=%.4f\n", g[3], g[4], g[5]); fclose(f); }
	} else if (keep_glass) {
		app_read();
		c_wop = g[0]; c_refl = g[1]; c_sop = g[2]; c_blur = g[3]; c_sblur = g[4]; c_bar = g[5];
		int pg = page; page = -1; app_write(); page = pg;          /* page -1: write these values as they are */
	}
}
static void hsv_rgb(double h, double s, double v, double *r, double *g, double *b) {
	h = (h - floor(h)) * 6;
	double f = h - (int)h, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
	switch ((int)h % 6) { case 0: *r = v; *g = t; *b = p; break; case 1: *r = q; *g = v; *b = p; break; case 2: *r = p; *g = v; *b = t; break;
	case 3: *r = p; *g = q; *b = v; break; case 4: *r = t; *g = p; *b = v; break; default: *r = v; *g = p; *b = q; }
}

/* layout (window coordinates) */
#define CX 97
#define SW_Y (TOP_H + 100)
#define SW_PITCH 72
#define TRK_X (CX + 103)
#define TRK_W 260
static double int_y(void) { return TOP_H + 262; }
static double mix_y(void) { return TOP_H + 300; }
static double slider_y(int i) { return TOP_H + 346 + i * 36; }       /* 0 hue, 1 sat, 2 bri */

#define TRK2_X 590
#define TRK2_W 170
static void slider(cairo_t *cr, double y, double val, int kind) {   /* kind 0 plain line, 1 hue, 2 sat, 3 bri, 4 plain line in the right column */
	cairo_pattern_t *g = NULL;
	double tx0 = kind == 4 ? TRK2_X : TRK_X, tw0 = kind == 4 ? TRK2_W : TRK_W;
	if (kind == 4) kind = 0;
	if (kind == 0) {
		cairo_rectangle(cr, tx0, y - 2, tw0, 4);
		cairo_set_source_rgb(cr, 0.78, 0.80, 0.82); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 0.55, 0.58, 0.62); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	} else {
		g = cairo_pattern_create_linear(tx0, 0, tx0 + tw0, 0);
		if (kind == 1) for (int i = 0; i <= 6; i++) { double r, gg, b; hsv_rgb(i / 6.0, 1, 1, &r, &gg, &b); cairo_pattern_add_color_stop_rgb(g, i / 6.0, r, gg, b); }
		else if (kind == 2) { double r, gg, b; hsv_rgb(c_h, 1, c_v, &r, &gg, &b); cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, r, gg, b); }
		else { double r, gg, b; hsv_rgb(c_h, c_s, 1, &r, &gg, &b); cairo_pattern_add_color_stop_rgb(g, 0, 0, 0, 0); cairo_pattern_add_color_stop_rgb(g, 1, r, gg, b); }
		cairo_rectangle(cr, tx0, y - 3, tw0, 7);
		cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
		cairo_set_source_rgb(cr, 0.55, 0.58, 0.62); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	double tx = tx0 + val * tw0;
	cairo_pattern_t *t = cairo_pattern_create_linear(0, y - 9, 0, y + 9);
	cairo_pattern_add_color_stop_rgb(t, 0, 0.96, 0.96, 0.96);
	cairo_pattern_add_color_stop_rgb(t, 1, 0.78, 0.80, 0.83);
	rounded(cr, tx - 5.5, y - 9.5, 11, 19, 2);
	cairo_set_source(cr, t); cairo_fill_preserve(cr); cairo_pattern_destroy(t);
	cairo_set_source_rgb(cr, 0.35, 0.38, 0.42); cairo_set_line_width(cr, 1); cairo_stroke(cr);
}

static void draw_color(cairo_t *cr) {
	cairo_rectangle(cr, 0, TOP_H, W, H - TOP_H);
	dk_page(cr); cairo_fill(cr);
	ui_text(cr, "Segoe UI 12", "Window Color and Appearance", CX, TOP_H + 18, 500, 0, 0, 0.2, 0.6, 1, false);
	para(cr, "You can change the color of windows, the Start menu, and the taskbar. Pick one of the available colors or create your own color using the color mixer.", CX, TOP_H + 46, 583, 0x000000);
	for (unsigned i = 0; i < sizeof presets / sizeof *presets; i++) {
		double x = CX + 6 + i * SW_PITCH, y = SW_Y;
		if ((int)i == c_sel || hover == 400 + (int)i) {
			ui_glass_hover(cr, x - 6, y - 4, 66, 94, 3, (int)i == c_sel ? 1 : 0);
		}
		uint32_t sw = presets[i].swatch;
		double r = ((sw >> 16) & 255) / 255.0, g = ((sw >> 8) & 255) / 255.0, b = (sw & 255) / 255.0;
		rounded(cr, x, y, 54, 54, 6);
		cairo_pattern_t *p = cairo_pattern_create_linear(0, y, 0, y + 54);
		cairo_pattern_add_color_stop_rgb(p, 0, r * 0.35 + 0.65, g * 0.35 + 0.65, b * 0.35 + 0.65);
		cairo_pattern_add_color_stop_rgb(p, 0.5, r, g, b);
		cairo_pattern_add_color_stop_rgb(p, 1, r * 0.82, g * 0.82, b * 0.82);
		cairo_set_source(cr, p); cairo_fill_preserve(cr); cairo_pattern_destroy(p);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.9); cairo_set_line_width(cr, 2); cairo_stroke(cr);
		rounded(cr, x + 0.5, y + 0.5, 53, 53, 6);
		cairo_set_source_rgba(cr, 0.4, 0.45, 0.5, 0.7); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		ui_text(cr, PFONT, presets[i].name, x - 6, y + 64, 66, 1, 0, 0, 0, 1, false);
	}
	/* Enable transparency */
	double ty = TOP_H + 196;
	cairo_rectangle(cr, CX + 0.5, ty + 1.5, 12, 12);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.12, 0.22, 0.36); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	if (c_transp) { cairo_set_source_rgb(cr, 0.17, 0.29, 0.55); cairo_set_line_width(cr, 2); cairo_move_to(cr, CX + 3, ty + 8); cairo_line_to(cr, CX + 5.5, ty + 11); cairo_line_to(cr, CX + 10, ty + 4); cairo_stroke(cr); }
	text(cr, "Enable transparency", CX + 20, ty, 300, 0x000000);
	cairo_new_path(cr); cairo_arc(cr, CX + 6, ty + 30, 7, 0, 2 * M_PI); cairo_set_source_rgb(cr, 0.22, 0.45, 0.80); cairo_fill(cr);
	ui_text(cr, ui_font_bold, "i", CX - 2, ty + 22, 16, 1, 1, 1, 1, 1, false);
	text(cr, "Enabling transparency might adversely affect the performance of this computer.", CX + 20, ty + 22, 600, 0x000000);
	text(cr, "Color intensity:", CX, int_y() - 8, 140, 0x000000);
	slider(cr, int_y(), c_int, 0);
	/* the colour mixer */
	double my = mix_y();
	cairo_new_path(cr); cairo_arc(cr, CX + 9, my + 9, 8.5, 0, 2 * M_PI);
	cairo_set_source_rgb(cr, 0.93, 0.95, 0.98); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.45, 0.50, 0.58); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 0.15, 0.2, 0.3); cairo_set_line_width(cr, 2);
	if (c_mixer) { cairo_move_to(cr, CX + 5.5, my + 11); cairo_line_to(cr, CX + 9, my + 7); cairo_line_to(cr, CX + 12.5, my + 11); }
	else { cairo_move_to(cr, CX + 5.5, my + 7); cairo_line_to(cr, CX + 9, my + 11); cairo_line_to(cr, CX + 12.5, my + 7); }
	cairo_stroke(cr);
	text(cr, c_mixer ? "Hide color mixer" : "Show color mixer", CX + 26, my + 2, 200, hover == 410 ? 0x0033cc : 0x000000);
	if (c_mixer) {
		static const char *names[] = { "Hue:", "Saturation:", "Brightness:" };
		double vals[] = { c_h, c_s, c_v };
		for (int i = 0; i < 3; i++) { text(cr, names[i], CX, slider_y(i) - 8, 130, 0x000000); slider(cr, slider_y(i), vals[i], i + 1); }
	}
	ui_text(cr, PFONT, "Open classic appearance properties for more color options", CX, c_mixer ? slider_y(2) + 40 : my + 40, 460, 0, 0.0, 0.2, 0.8, 1, false);
	ui_text(cr, PFONT, "Advanced glass and taskbar settings", CX, (c_mixer ? slider_y(2) : my) + 62, 460, 0, 0.0, 0.2, 0.8, 1, false);   /* Wayhorn's own sliders: a dialog of their own */
	{                                                                    /* Wayhorn's dark mode, in Windows 7 Media Center's black */
		double dy = (c_mixer ? slider_y(2) : my) + 96; int cur = c_dark >= 0 ? c_dark : ui_dark_pref();
		static const char *dl[3] = { "Light", "Dark", "Automatic (as the system)" };
		static const double dx[3] = { 0, 70, 140 };
		text(cr, "Dark mode:", CX, dy, 160, 0x000000);
		for (int i = 0; i < 3; i++) { radio(cr, CX + 170 + dx[i] + 6.5, dy + 8, cur == i); text(cr, dl[i], CX + 170 + dx[i] + 17, dy, 190, hover == 413 + i ? 0x0033cc : 0x000000); }
	}
	cairo_rectangle(cr, 0, H - 44, W, 44);
	ui_set_face(cr); cairo_fill(cr);
	cairo_rectangle(cr, 0, H - 44, W, 1);
	cairo_set_source_rgb(cr, 0.84, 0.84, 0.84); cairo_fill(cr);
	button(cr, W - 169, H - 34, 73, 23, "OK", hover == 201, true);
	button(cr, W - 89, H - 34, 73, 23, "Cancel", hover == 202, false);
}

