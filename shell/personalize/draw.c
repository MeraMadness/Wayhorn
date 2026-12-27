/* wayhorn-personalize: drawing the Personalization page.
 * Part of shell/personalize.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- drawing ---------- */

static void col(cairo_t *cr, uint32_t rgb, double a) {
	cairo_set_source_rgba(cr, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, a);
}
static void text(cairo_t *cr, const char *s, double x, double y, double w, uint32_t rgb) {
	ui_text(cr, PFONT, s, x, y, w, 0, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, 1, false);
}
static void ctext(cairo_t *cr, const char *s, double x, double y, double w, uint32_t rgb) {
	ui_text(cr, PFONT, s, x, y, w, 1, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, 1, false);
}
static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}
static bool inr(double x, double y, double rx, double ry, double rw, double rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }

/* a paragraph wrapped to `w` pixels, returns its height */
static double para2(cairo_t *cr, const char *s, double x, double y, double w, uint32_t rgb, int lh);
static double para(cairo_t *cr, const char *s, double x, double y, double w, uint32_t rgb) { return para2(cr, s, x, y, w, rgb, 16); }
static double para2(cairo_t *cr, const char *s, double x, double y, double w, uint32_t rgb, int lh) {
	char line[400], word[120];
	const char *p = s;
	double yy = y;
	line[0] = 0;
	while (*p) {
		int n = 0;
		while (*p && *p != ' ' && n < 119) word[n++] = *p++;
		word[n] = 0;
		while (*p == ' ') p++;
		char trial[520];
		snprintf(trial, sizeof trial, "%s%s%s", line, line[0] ? " " : "", word);
		if (line[0] && ui_text_width(PFONT, trial) > w) { text(cr, line, x, yy, w + 30, rgb); yy += lh; snprintf(line, sizeof line, "%s", word); }
		else snprintf(line, sizeof line, "%s", trial);
	}
	if (line[0]) { text(cr, line, x, yy, w + 30, rgb); yy += lh; }
	return yy - y;
}

/* the light swoosh at the bottom of Vista's Control Panel pane: shell32.dll bitmap 632 (black = nothing), added to the gradient */
static void pane_swoosh(cairo_t *cr) {
	static cairo_surface_t *sw; static bool tried;
	if (!tried) { tried = true; char p[700]; snprintf(p, sizeof p, "%s/personalize/pane_swoosh.png", ui_assets_dir()); sw = cairo_image_surface_create_from_png(p); if (cairo_surface_status(sw) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(sw); sw = NULL; } }
	if (!sw) return;
	cairo_save(cr);
	cairo_rectangle(cr, 0, TOP_H, NAV_W, H - TOP_H); cairo_clip(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
	cairo_set_source_surface(cr, sw, 0, H - cairo_image_surface_get_height(sw));
	cairo_paint_with_alpha(cr, 0.10);          /* the real pane shows it faintly */
	cairo_restore(cr);
}

/* build 4074's task pane (plh), XP's: the style's gradient behind, a "Tasks" group and a "See also" group, each a head (the
 * style's picture, its title in the style's blue, the collapse button) over a light body with the links (VM) */
static void lh_group(cairo_t *cr, double x, double y, double w, double h, const char *title) {
	double hc[3] = { 0.15, 0.36, 0.75 }, fill[3] = { 0.94, 0.945, 0.96 }, bd[3] = { 1, 1, 1 };
	ui_vstyle_color("taskpane.head", hc); ui_vstyle_color("taskpane.fill", fill); ui_vstyle_color("taskpane.border", bd);
	int m[4], n; cairo_surface_t *hs = ui_vstyle_part("explorer/taskpane_head", m, &n);
	if (hs) ui_vstyle_draw(cr, hs, m, n, 0, x, y, w, 25, 1);
	else { cairo_set_source_rgb(cr, 0.96, 0.96, 0.96); cairo_rectangle(cr, x, y, w, 25); cairo_fill(cr); }
	ui_text(cr, "Tahoma Bold 8", title, x + 12, y + 6, w - 40, 0, hc[0], hc[1], hc[2], 1, false);
	cairo_surface_t *cs = ui_vstyle_part("explorer/taskpane_collapse", m, &n);
	if (cs) { int fh = cairo_image_surface_get_height(cs) / (n > 0 ? n : 1); cairo_save(cr); cairo_rectangle(cr, x + w - 23, y + 3, cairo_image_surface_get_width(cs), fh); cairo_clip(cr);
		cairo_set_source_surface(cr, cs, x + w - 23, y + 3); cairo_paint(cr); cairo_restore(cr); }
	cairo_set_source_rgb(cr, bd[0], bd[1], bd[2]); cairo_rectangle(cr, x, y + 25, w, h - 25); cairo_fill(cr);
	cairo_set_source_rgb(cr, fill[0], fill[1], fill[2]); cairo_rectangle(cr, x + 1, y + 25, w - 2, h - 26); cairo_fill(cr);
}
static void draw_nav_lh(cairo_t *cr) {
	double g1[3] = { 0.77, 0.78, 0.83 }, g2[3] = { 0.69, 0.70, 0.78 }, tc[3] = { 0.15, 0.36, 0.75 };
	ui_vstyle_color("taskpane.grad1", g1); ui_vstyle_color("taskpane.grad2", g2); ui_vstyle_color("taskpane.text", tc);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, TOP_H, 0, H);
	cairo_pattern_add_color_stop_rgb(g, 0, g1[0], g1[1], g1[2]); cairo_pattern_add_color_stop_rgb(g, 1, g2[0], g2[1], g2[2]);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, TOP_H, NAV_W, H - TOP_H); cairo_fill(cr); cairo_pattern_destroy(g);
	lh_group(cr, 12, TOP_H + 8, NAV_W - 24, 135, "Tasks");
	lh_group(cr, 12, H - 102, NAV_W - 24, 90, "See also");
	bool h1 = hover == 100, h2 = hover == 101;
	struct { const char *t; double y; bool h; } l[6] = { { "Change desktop icons", TOP_H + 40, h1 }, { "Adjust font size (DPI)", TOP_H + 65, h2 }, { "Change shell style", TOP_H + 90, hover == 104 }, { "Change account picture", TOP_H + 115, hover == 105 },
		{ "Taskbar and Start Menu", H - 66, hover == 102 }, { "Ease of Access", H - 41, hover == 103 } };
	for (int i = 0; i < 6; i++) {
		ui_text(cr, "Tahoma 8", l[i].t, 28, l[i].y, 160, 0, tc[0], tc[1], tc[2], 1, false);
		if (l[i].h) { cairo_set_source_rgb(cr, tc[0], tc[1], tc[2]); cairo_rectangle(cr, 28, l[i].y + 13, ui_text_width("Tahoma 8", l[i].t), 1); cairo_fill(cr); }
	}
	char sp[700]; snprintf(sp, sizeof sp, "%s/personalize/shield16.png", ui_assets_dir());   /* the UAC shield on the DPI link */
	cairo_surface_t *sh = ui_icon(sp, 16); if (sh) { cairo_set_source_surface(cr, sh, 10, TOP_H + 63); cairo_paint(cr); }
}
/* the pane's background, as Explorer's draw_nav_panel: Vista's blue-green, the classic schemes' white, the Longhorn builds' */
static void pane_bg(cairo_t *cr) {
	if (ui_classic()) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, TOP_H, NAV_W, H - TOP_H); cairo_fill(cr); return; }
	cairo_surface_t *np = ui_dark() ? NULL : ui_vstyle_part("glass/navpane", NULL, NULL);
	if (np) {                                                        /* a Vista theme's own pane */
		cairo_save(cr); cairo_rectangle(cr, 0, TOP_H, NAV_W, H - TOP_H); cairo_clip(cr); cairo_translate(cr, 0, TOP_H); cairo_scale(cr, NAV_W / (double)cairo_image_surface_get_width(np), (H - TOP_H) / (double)cairo_image_surface_get_height(np));
		cairo_set_source_surface(cr, np, 0, 0); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); cairo_paint(cr); cairo_restore(cr); return;
	}
	int lh = ui_longhorn();
	cairo_pattern_t *g = cairo_pattern_create_linear(0, TOP_H, 0, H);
	if (lh == UI_LH_BETA1) {
		cairo_pattern_add_color_stop_rgb(g, 0, 40 / 255.0, 36 / 255.0, 80 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 32 / 255.0, 76 / 255.0, 148 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 40 / 255.0, 40 / 255.0, 88 / 255.0);
	} else if (lh) {
		double g1[3] = { 0.77, 0.78, 0.83 }, g2[3] = { 0.69, 0.70, 0.78 }; ui_vstyle_color("taskpane.grad1", g1); ui_vstyle_color("taskpane.grad2", g2);
		cairo_pattern_add_color_stop_rgb(g, 0, g1[0], g1[1], g1[2]); cairo_pattern_add_color_stop_rgb(g, 1, g2[0], g2[1], g2[2]);
	} else {
		cairo_pattern_add_color_stop_rgb(g, 0, 65 / 255.0, 111 / 255.0, 165 / 255.0);       /* sampled on the real window */
		cairo_pattern_add_color_stop_rgb(g, 0.5, 88 / 255.0, 151 / 255.0, 135 / 255.0);
		cairo_pattern_add_color_stop_rgb(g, 1, 111 / 255.0, 186 / 255.0, 114 / 255.0);
	}
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, TOP_H, NAV_W, H - TOP_H); cairo_fill(cr); cairo_pattern_destroy(g);
	if (lh) return;
	pane_swoosh(cr);
	if (ui_dark()) { cairo_set_source_rgba(cr, 0, 0, 0, 0.58); cairo_rectangle(cr, 0, TOP_H, NAV_W, H - TOP_H); cairo_fill(cr); }   /* dark: the pane dimmed, as the Control Panel's */
}
#define PLNK(h) NAVLB(h)
static void draw_nav(cairo_t *cr) {
	if (plh) { draw_nav_lh(cr); return; }
	pane_bg(cr);
	ui_text(cr, PFONT, "Tasks", 28, TOP_H + 15, 160, 0, NAVH, 1, false);
	bool h1 = hover == 100, h2 = hover == 101;
	ui_text(cr, PFONT, "Change desktop icons", 28, TOP_H + 40, 165, 0, PLNK(h1), 1, false);
	ui_text(cr, PFONT, "Adjust font size (DPI)", 28, TOP_H + 65, 160, 0, PLNK(h2), 1, false);
	ui_text(cr, PFONT, "Change shell style", 28, TOP_H + 90, 160, 0, PLNK(hover == 104), 1, false);
	ui_text(cr, PFONT, "Change account picture", 28, TOP_H + 115, 160, 0, PLNK(hover == 105), 1, false);
	{ /* the UAC shield: this one needs administrator rights on Windows */
		char sp[700];
		snprintf(sp, sizeof sp, "%s/personalize/shield16.png", ui_assets_dir());
		cairo_surface_t *sh = ui_icon(sp, 16);
		if (sh) { cairo_set_source_surface(cr, sh, 8, TOP_H + 64); cairo_paint(cr); }
	}
	ui_text(cr, PFONT, "See also", 28, H - 91, 160, 0, NAVH, 1, false);
	ui_text(cr, PFONT, "Taskbar and Start Menu", 28, H - 66, 165, 0, PLNK(hover == 102), 1, false);
	ui_text(cr, PFONT, "Ease of Access", 28, H - 41, 165, 0, PLNK(hover == 103), 1, false);
}

/* build 4074's header (plh): the frame's colour shows through, the style's round Back / Forward, the page's name in bold white
 * and the path under it, "Control Panel" a link (VM, as Explorer's) */
static void draw_top_lh(cairo_t *cr) {
	cairo_save(cr); cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_rectangle(cr, 0, 0, W, TOP_H); cairo_fill(cr); cairo_restore(cr);
	double tc[3] = { 1, 1, 1 }; ui_vstyle_color("captiontext", tc);   /* the style's caption text: white on Slate, navy on Jade */
	if (tc[0] + tc[1] + tc[2] < 1.5) cairo_set_source_rgb(cr, 160 / 255.0, 166 / 255.0, 178 / 255.0); else cairo_set_source_rgb(cr, 33 / 255.0, 36 / 255.0, 36 / 255.0);
	cairo_rectangle(cr, 0, TOP_H - 1, W, 1); cairo_fill(cr);
	crumb_home.w = 0; pc_cp.w = 0; memset(pc_arrow, 0, sizeof pc_arrow);
	if (plp) {
		plex_blue(cr, 0, 0, W, TOP_H, TOP_H); plex_grip(cr, 4);
		for (int i = 0; i < 2; i++) { struct rect r = plex_btn(i); bool can = i ? nav_can_fwd() : nav_can_back(), hot = can && inr(px, py, r.x, r.y, r.w, r.h); plex_travel(cr, i, !can ? 0 : (hot && pressed_btn) ? 3 : hot ? 2 : 1); }
	} else for (int i = 0; i < 2; i++) {
		int m[4], n; cairo_surface_t *s = ui_vstyle_part(i ? "explorer/forward" : "explorer/back", m, &n); if (!s) continue;
		int fh = cairo_image_surface_get_height(s) / (n > 0 ? n : 1), fw = cairo_image_surface_get_width(s);
		double bx = i ? 42 : 2, by = 1;
		bool can = i ? nav_can_fwd() : nav_can_back(), hot = can && inr(px, py, bx, by, fw, fh);
		int st = !can ? 0 : (hot && pressed_btn) ? 3 : hot ? 2 : 1;
		cairo_save(cr); cairo_rectangle(cr, bx, by, fw, fh); cairo_clip(cr); cairo_set_source_surface(cr, s, bx, by - st * fh); cairo_paint(cr); cairo_restore(cr);
	}
	const char *parts[4]; int np = 0; parts[np++] = "Control Panel";
	if (page == PAGE_EASE) { parts[np++] = "Ease of Access"; parts[np++] = "Ease of Access Center"; }
	else { parts[np++] = "Personalization"; if (page == PAGE_COLOR) parts[np++] = "Window Color and Appearance"; else if (page == PAGE_WALL) parts[np++] = "Desktop Background"; else if (page == PAGE_TGRID) parts[np++] = "Theme"; }
	pc_np = np; for (int k = 0; k < np; k++) pc_parts[k] = parts[k];
	double tx = plp ? PLEX_TX + 20 : 86, ty = plp ? 5 : 0;                /* Plex: the path 5 px lower */
	ui_text(cr, plp ? "Arial 16" : "Tahoma Bold 14", parts[np - 1], plp ? PLEX_TX : 86, plp ? 2 : 4, W - (plp ? PLEX_TX + 20 : 120), 0, tc[0], tc[1], tc[2], 1, false);
	for (int k = 0; k < np; k++) {
		int tw = ui_text_width("Tahoma 8", parts[k]);
		if (k == 0) pc_cp = (struct rect){ tx - 2, 27 + ty, tw + 4, 16 };
		if (k == 1 && page != PAGE_EASE) crumb_home = (struct rect){ tx - 2, 27 + ty, tw + 4, 16 };
		bool h = inr(px, py, tx - 2, 27 + ty, tw + 4, 16) && k < np - 1;
		ui_text(cr, h ? "Tahoma Bold 8" : "Tahoma 8", parts[k], tx, 29 + ty, tw + 20, 0, tc[0], tc[1], tc[2], 1, false);
		tx += tw + 6;
		if (k < np - 1) { cairo_set_source_rgb(cr, tc[0], tc[1], tc[2]); cairo_move_to(cr, tx, 33 + ty); cairo_line_to(cr, tx + 3, 36 + ty); cairo_line_to(cr, tx, 39 + ty); cairo_close_path(cr); cairo_fill(cr); tx += 9; }
	}
}
static void draw_top(cairo_t *cr) {
	if (plh) { draw_top_lh(cr); return; }
	/* the address row is glass in Vista: the client leaves it transparent and the window frame shows through */
	cairo_save(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_rectangle(cr, 0, 0, W, TOP_H);
	cairo_fill(cr);
	cairo_restore(cr);
	for (int i = 0; i < 2; i++) { /* back / forward: the real Vista buttons (aero.msstyles), four stacked states */
		static cairo_surface_t *nav[2];                              /* read once, not at every redraw */
		if (!nav[i]) { char ip[700]; snprintf(ip, sizeof ip, "%s/personalize/%s.png", ui_assets_dir(), i ? "nav_fwd" : "nav_back"); nav[i] = cairo_image_surface_create_from_png(ip); }
		cairo_surface_t *im = nav[i];
		if (cairo_surface_status(im) == CAIRO_STATUS_SUCCESS) {
			int fh = cairo_image_surface_get_height(im) / 4, fw = cairo_image_surface_get_width(im);
			double bx = 2 + i * 27, by = 1;
			bool can = i ? nav_can_fwd() : nav_can_back(), hot = can && inr(px, py, bx, by, fw, fh);
			int st = !can ? 3 : (hot && pressed_btn) ? 2 : hot ? 1 : 0;
			cairo_save(cr); cairo_rectangle(cr, bx, by, fw, fh); cairo_clip(cr);
			cairo_set_source_surface(cr, im, bx, by - st * fh); cairo_paint(cr); cairo_restore(cr);
		}
	}
	cairo_set_source_rgba(cr, 0.1, 0.1, 0.1, 0.85);                    /* the history drop-down arrow */
	cairo_move_to(cr, 60, 14); cairo_line_to(cr, 66, 14); cairo_line_to(cr, 63, 18); cairo_close_path(cr); cairo_fill(cr);
	/* the breadcrumb */
	double bx = 72, bw = W - 72 - 274;
	rounded(cr, bx + 0.5, 4.5, bw, 21, 2);
	cairo_set_source_rgba(cr, 0.93, 0.97, 1, 0.82); cairo_fill_preserve(cr);                 /* Aero's address bar is see-through glass */
	cairo_set_source_rgba(cr, 0.15, 0.25, 0.38, 0.75); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	{ static cairo_surface_t *cp; static bool cpl; if (!cpl) { cpl = true; char ip[700]; snprintf(ip, sizeof ip, "%s/personalize/cp16.png", ui_assets_dir()); cp = cairo_image_surface_create_from_png(ip); if (cairo_surface_status(cp) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(cp); cp = NULL; } }
	  if (cp) { cairo_set_source_surface(cr, cp, bx + 5, 7); cairo_paint(cr); } }       /* the Personalization icon (themecpl.dll) */
	double tx = bx + 33; crumb_home.w = 0; pc_cp.w = 0; memset(pc_arrow, 0, sizeof pc_arrow);
	{ pc_arrow[0] = (struct rect){ tx - 8, 5, 12, 20 };
	  if (inr(px, py, pc_arrow[0].x, pc_arrow[0].y, 12, 20) || dd_for == 0) { rounded(cr, tx - 7.5, 5.5, 11, 19, 2); cairo_set_source_rgba(cr, 1, 1, 1, 0.55); cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 0.4, 0.55, 0.75, 0.8); cairo_stroke(cr); }
	  cairo_set_source_rgb(cr, 0.1, 0.1, 0.1); cairo_move_to(cr, tx - 6, 11); cairo_line_to(cr, tx - 2, 15); cairo_line_to(cr, tx - 6, 19); cairo_fill(cr); tx += 6; }       /* the arrow after the icon */
	const char *parts[4]; int np = 0; parts[np++] = "Control Panel";
	if (page == PAGE_EASE) { parts[np++] = "Ease of Access"; parts[np++] = "Ease of Access Center"; }
	else { parts[np++] = "Personalization"; if (page == PAGE_COLOR) parts[np++] = "Window Color and Appearance"; else if (page == PAGE_WALL) parts[np++] = "Desktop Background"; else if (page == PAGE_TGRID) parts[np++] = "Theme"; }
	pc_np = np; for (int k = 0; k < np; k++) pc_parts[k] = parts[k];
	for (int k = 0; k < np; k++) {
		if (k == 0) pc_cp = (struct rect){ tx - 2, 5, ui_text_width(PFONT, parts[k]) + 6, 20 };
		if (k == 1 && page != PAGE_EASE) crumb_home = (struct rect){ tx - 2, 5, ui_text_width(PFONT, parts[k]) + 6, 20 };
		text(cr, parts[k], tx, 8, 260, 0x000000); tx += ui_text_width(PFONT, parts[k]) + 10;
		if (k < np - 1) {
			pc_arrow[k + 1] = (struct rect){ tx - 3, 5, 12, 20 };
			if (inr(px, py, tx - 3, 5, 12, 20) || dd_for == k + 1) { rounded(cr, tx - 2.5, 5.5, 11, 19, 2); cairo_set_source_rgba(cr, 1, 1, 1, 0.55); cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 0.4, 0.55, 0.75, 0.8); cairo_stroke(cr); }
			cairo_set_source_rgb(cr, 0.1, 0.1, 0.1); cairo_move_to(cr, tx, 11); cairo_line_to(cr, tx + 4, 15); cairo_line_to(cr, tx, 19); cairo_fill(cr); tx += 14;
		}
	}
	/* refresh */
	rounded(cr, bx + bw + 6.5, 4.5, 20, 21, 2);
	cairo_set_source_rgba(cr, 0.85, 0.9, 0.97, 0.9); cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.25, 0.35, 0.5, 0.9); cairo_stroke(cr);
	{ static cairo_surface_t *rg; static bool rgl; if (!rgl) { rgl = true; char rp[700]; snprintf(rp, sizeof rp, "%s/explorer/refresh_glyph_0.png", ui_assets_dir()); rg = cairo_image_surface_create_from_png(rp); if (cairo_surface_status(rg) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(rg); rg = NULL; } }
	  if (rg) { cairo_set_source_surface(cr, rg, bx + bw + 8, 7); cairo_paint(cr); } }       /* the two blue arrows, cut from the real button */
	/* search */
	double sx = W - 239;
	rounded(cr, sx + 0.5, 4.5, 237, 21, 2);
	cairo_set_source_rgba(cr, 0.93, 0.97, 1, 0.78); cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.15, 0.25, 0.38, 0.75); cairo_stroke(cr);
	ui_text(cr, strstr(ui_font, "Segoe") ? "Segoe UI Italic 9" : "Sans Italic 9", "Search", sx + 8, 8, 160, 0, 0.5, 0.5, 0.5, 1, false);
	cairo_set_source_rgb(cr, 0.2, 0.35, 0.65); cairo_set_line_width(cr, 1.6);          /* the magnifier */
	cairo_new_path(cr); cairo_arc(cr, sx + 222, 13, 4, 0, 2 * M_PI); cairo_stroke(cr);
	cairo_move_to(cr, sx + 225, 16); cairo_line_to(cr, sx + 229, 20); cairo_stroke(cr);
}

/* a picture of the page (32 px). They were cut from a Vista window with its white around them: the white that touches the edge goes, for the dark mode */
static cairo_surface_t *page_icon(const char *name) {
	static struct { char name[16]; cairo_surface_t *s; } kept[12]; static int n;
	for (int i = 0; i < n; i++) if (!strcmp(kept[i].name, name)) return kept[i].s;
	char ip[700]; snprintf(ip, sizeof ip, "%s/personalize/%s.png", ui_assets_dir(), name);
	cairo_surface_t *ic = ui_icon(ip, 32); if (!ic) return NULL;
	int w = cairo_image_surface_get_width(ic), h = cairo_image_surface_get_height(ic);
	if (n >= 12 || w < 1 || h < 1 || w * h > 4096) return ic;
	cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	cairo_t *c = cairo_create(o); cairo_set_source_surface(c, ic, 0, 0); cairo_paint(c); cairo_destroy(c); cairo_surface_flush(o);
	uint32_t *d = (uint32_t *)cairo_image_surface_get_data(o); int st = cairo_image_surface_get_stride(o) / 4;
	static int stack[4096 * 4 + 1024]; int k = 0;
	for (int x = 0; x < w; x++) { stack[k++] = x; stack[k++] = (h - 1) * w + x; }
	for (int y = 0; y < h; y++) { stack[k++] = y * w; stack[k++] = y * w + w - 1; }
	while (k > 0) {
		int q = stack[--k], x = q % w, y = q / w; uint32_t v = d[y * st + x];
		if (v >> 24 != 255 || (v & 255) < 238 || (v >> 8 & 255) < 238 || (v >> 16 & 255) < 238) continue;
		d[y * st + x] = 0;
		if (x > 0) stack[k++] = q - 1;
		if (x < w - 1) stack[k++] = q + 1;
		if (y > 0) stack[k++] = q - w;
		if (y < h - 1) stack[k++] = q + w;
	}
	cairo_surface_mark_dirty(o);
	snprintf(kept[n].name, sizeof kept[n].name, "%s", name); kept[n].s = o;
	return kept[n++].s;
}
static void draw_main(cairo_t *cr) {
	draw_nav(cr);
	cairo_rectangle(cr, NAV_W, TOP_H, W - NAV_W, H - TOP_H);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	ui_text(cr, "Segoe UI 12", "Personalize appearance and sounds", NAV_W + 23, TOP_H + 21, 520, 0, 0, 0.2, 0.6, 1, false);
	for (int i = 0; i < N_LINKS; i++) {
		double y = TOP_H + 54 + link_y(i);
		static const char *pic[N_LINKS] = { "color", "wall", "saver", "sounds", "mouse", "theme", "display" };
		cairo_surface_t *ic = page_icon(pic[i]);                                     /* the real icons, cut from a Vista window */
		if (!ic) ic = ui_icon_or_app(links[i].icon, 32);
		if (ic) { cairo_set_source_surface(cr, ic, NAV_W + 18, y - 4); cairo_paint(cr); }
		bool dead = !links[i].cmd;
		text(cr, links[i].title, NAV_W + 57, y, 400, dead ? 0x6a7c97 : hover == i ? 0x0066cc : 0x0033cc);
		if (!dead && hover == i) { /* the link underlines under the pointer */
			cairo_rectangle(cr, NAV_W + 57, y + 17, ui_text_width(PFONT, links[i].title), 1);
			col(cr, 0x0066cc, 1); cairo_fill(cr);
		}
		para2(cr, links[i].desc, NAV_W + 57, y + 21, 512, 0x000000, 15);
	}
	if (note[0]) text(cr, note, NAV_W + 24, H - 34, W - NAV_W - 48, 0x707070);
}

#define GRID_X 100      /* the VM centres this page: content starts 101 px in, the list is 583 x 255 */
#define GRID_Y (TOP_H + 130)
#define CELL_W 112
#define CELL_H 106
#define GRID_W 566
#define GRID_H 248
static int cols(void) { return GRID_W / CELL_W; }

static void radio(cairo_t *cr, double x, double y, bool on) { ui_radio(cr, x - 6.5, y - 6.5, on, true, false, false); }

static void button(cairo_t *cr, double x, double y, double w, double h, const char *label, bool hot, bool def) {
	ui_button_frame(cr, x, y, w, h, ui_button_state(true, hot, hot && pressed_btn, def));
	ui_text_mn(cr, PFONT, label, x, y + (h - 16) / 2, w, 1, 0, 0, 0, 1, false);
}

/* the slide show's settings, to the right of "How should the picture..." (only with two pictures or more) */
#define EV_W 104
#define EV_X (GRID_X + 384)
#define EV_Y (GRID_Y + GRID_H + 9)
#define SA_X (GRID_X + GRID_W - 152)
/* the Location list: Vista's eight, your folders, "Add a folder..." */
#define LOC_N (8 + n_folds + (n_folds < MAXFOLD))
static void loc_name(int k, char *out, size_t n) {
	static const char *lab[8] = { "Windows Wallpapers", "Videos", "Sample Videos", "Public Videos", "Pictures", "Sample Pictures", "Public Pictures", "Solid Colors" };
	snprintf(out, n, "%s", k < 8 ? lab[k] : k < 8 + n_folds ? base_name(folds[k - 8]) : "Add a folder...");
}
/* where picture i sits: its box (110 x 90) */
static bool wp_box(int i, double *bx, double *by) {
	for (int r = 0; r < n_prows; r++) if (!prows[r].hdr && i >= prows[r].first && i < prows[r].first + prows[r].n) {
		cairo_surface_t *t = wps[i].thumb; if (!t) return false;
		double tw = cairo_image_surface_get_width(t), th = cairo_image_surface_get_height(t), sc = fmin(88.0 / tw, 66.0 / th);
		*bx = GRID_X + 11 + (i - prows[r].first) * CELL_PW + (92 - tw * sc) / 2 - 9; *by = GRID_Y + prows[r].y - scroll_px + 6 + (72 - th * sc) / 2 + 2 - 15; return true; }
	return false;
}
static bool wp_tick_hit(int i, double x, double y) { double bx, by; return i >= 0 && i < n_wps && !vid_ext(wps[i].path) && wp_box(i, &bx, &by) && inr(x, y, bx, by, 21, 21); }
/* the monitors, for a picture of their own */
static int wm_count(void);
static int wm_num(int head);
static bool wm_on(const char *path, char *out, size_t n);
static int wm_mode(void);
static void wm_draw(cairo_t *cr);
static void draw_wall(cairo_t *cr) {
	cairo_rectangle(cr, 0, TOP_H, W, H - TOP_H);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	ui_text(cr, "Segoe UI 12", "Choose a desktop background", GRID_X, TOP_H + 18, 500, 0, 0, 0.2, 0.6, 1, false);
	para(cr, "Click a picture or video to make it your desktop background. To use a picture or video that's not listed, browse to the picture or video and double click it.", GRID_X, TOP_H + 45, 548, 0x000000);
	text(cr, "Location", GRID_X, TOP_H + 93, 80, 0x000000);
	double bx = GRID_X + 56, by = TOP_H + 93;
	ui_combo_frame(cr, bx, by, 250, 22, true, hover == 199, loc_open);                                       /* the real combo box: the text and a button for the arrow */
	{ char lab[260]; loc_name(loc_pick, lab, sizeof lab);
	  ui_text(cr, PFONT, lab, bx + 6, by + 3, 216, 0, 0, 0, 0, 1, false);
	  cairo_set_source_rgba(cr, 0, 0, 0, 0.5); static const double dd[2] = { 1, 1 }; cairo_set_dash(cr, dd, 2, 0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, bx + 4.5, by + 3.5, fmin(ui_text_width(PFONT, lab), 216) + 4, 15); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0); }
	button(cr, bx + 261, by - 1, 77, 23, "&Browse...", hover == 200, false);
	if (location != 4 && location != 2) { button(cr, SA_X, by - 1, 73, 23, "Select all", hover == 750, false); if (is_show(picks)) button(cr, SA_X + 79, by - 1, 73, 23, "Clear all", hover == 751, false); }
	/* the picture grid: groups with a header and a rule, four pictures to a row, a scroll bar inside the box */
	cairo_rectangle(cr, GRID_X + 0.5, GRID_Y - 0.5, GRID_W, GRID_H + 1); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.51, 0.55, 0.62); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_save(cr); cairo_rectangle(cr, GRID_X + 1, GRID_Y, GRID_W - 2 - 17, GRID_H); cairo_clip(cr);
	for (int r_ = 0; r_ < n_prows; r_++) {
		struct prow *pr = &prows[r_]; double ry = GRID_Y + pr->y - scroll_px; if (ry > GRID_Y + GRID_H || ry + pr->h < GRID_Y) continue;
		if (pr->hdr) {
			char hb[80]; snprintf(hb, sizeof hb, "%s (%d)", wps[pr->first].grp, pr->n); text(cr, hb, GRID_X + 12, ry + 16, 300, 0x0033cc);
			double tw = ui_text_width(PFONT, hb) + 8; cairo_rectangle(cr, GRID_X + 12 + tw, ry + 24, GRID_W - 17 - 12 - 12 - tw - 22, 1); cairo_set_source_rgb(cr, 0.7, 0.78, 0.9); cairo_fill(cr);
			cairo_set_source_rgb(cr, 0.1, 0.2, 0.6); cairo_set_line_width(cr, 1.4); cairo_move_to(cr, GRID_X + GRID_W - 17 - 30, ry + 26); cairo_rel_line_to(cr, 3.5, -3.5); cairo_rel_line_to(cr, 3.5, 3.5); cairo_stroke(cr);   /* the collapse chevron */
			continue;
		}
		for (int c = 0; c < pr->n; c++) {
			int i = pr->first + c; double x = GRID_X + 11 + c * CELL_PW, y = ry + 6; cairo_surface_t *t = wps[i].thumb; if (!t) continue;
			double tw = cairo_image_surface_get_width(t), th = cairo_image_surface_get_height(t), sc = fmin(88.0 / tw, 66.0 / th), dw = tw * sc, dh = th * sc, dx = x + (92 - dw) / 2, dy = y + (72 - dh) / 2 + 2;
			char on[24]; bool in = i == selected || picked(wps[i].path) || wm_on(wps[i].path, on, sizeof on);
			if (in || hover == 300 + i) { rounded(cr, dx - 9, dy - 15, 110, 90, 2); if (in) cairo_set_source_rgb(cr, 0.91, 0.91, 0.91); else cairo_set_source_rgb(cr, 0.95, 0.96, 0.98); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.84, 0.85, 0.88); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
			cairo_rectangle(cr, dx - 1.5, dy - 1.5, dw + 3, dh + 3); cairo_set_source_rgba(cr, 0, 0, 0, 0.18); cairo_fill(cr);          /* a soft shadow */
			cairo_rectangle(cr, dx - 4.5, dy - 4.5, dw + 8, dh + 8); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.72, 0.74, 0.78); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			cairo_save(cr); cairo_translate(cr, dx, dy); cairo_scale(cr, sc, sc); ui_paint_best(cr, t, 1); cairo_restore(cr);
			if (wm_on(wps[i].path, on, sizeof on)) {              /* which monitors show it, when each has its own */
				double bw = ui_text_width(PFONT, on) + 10; rounded(cr, dx + dw - bw + 4, dy + dh - 14, bw, 17, 3); cairo_set_source_rgb(cr, 0.16, 0.42, 0.72); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
				ui_text(cr, PFONT, on, dx + dw - bw + 9, dy + dh - 13, bw, 0, 1, 1, 1, 1, false);
			}
			if (!vid_ext(wps[i].path) && (hover == 300 + i || (in && is_show(picks)))) ui_checkbox(cr, dx - 5, dy - 11, in, true, hover == 300 + i && wp_tick_hit(i, px, py), false);
		}
	}
	cairo_restore(cr);
	{ double room = GRID_H - 32, th = list_h > GRID_H ? fmax(room * GRID_H / list_h, 22) : 0, range = room - th;
	  ui_scrollbar_v(cr, GRID_X + GRID_W - 18, GRID_Y, GRID_H, list_h > GRID_H ? range * scroll_px / (list_h - GRID_H) : 0, th, false); }
	{ char q[100]; if (pos_for >= 0) snprintf(q, sizeof q, "How should it be positioned on monitor %d?", wm_num(pos_for)); else snprintf(q, sizeof q, "How should the picture or video be positioned?"); text(cr, q, GRID_X, GRID_Y + GRID_H + 13, 270, 0x000000); }
	if (is_show(picks)) {
		const char *l = "Change every:"; text(cr, l, EV_X - 6 - ui_text_width(PFONT, l), EV_Y + 4, 100, 0x000000);
		ui_combo_frame(cr, EV_X, EV_Y, EV_W, 22, true, hover == 740, every_open); text(cr, every[every_index()].label, EV_X + 6, EV_Y + 3, EV_W - 26, 0x000000);
		ui_checkbox(cr, EV_X + EV_W + 12, EV_Y + 5, pick_shuffle, true, hover == 741, hover == 741 && pressed_btn); text(cr, "Shuffle", EV_X + EV_W + 29, EV_Y + 4, 60, 0x000000);
	}
	for (int i = 0; i < 5; i++) {
		double x = GRID_X + 6 + i * 113, y = GRID_Y + GRID_H + 62;
		radio(cr, x, y, wm_mode() == i);
		{ char ip[700]; snprintf(ip, sizeof ip, "%s/personalize/pos%d.png", ui_assets_dir(), i); static cairo_surface_t *posimg[5]; static bool posload[5]; if (!posload[i]) { posload[i] = true; posimg[i] = cairo_image_surface_create_from_png(ip); if (cairo_surface_status(posimg[i]) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(posimg[i]); posimg[i] = NULL; } } cairo_surface_t *pi = posimg[i];            /* the real previews, cut from the VM */
		  if (pi) { cairo_set_source_surface(cr, pi, x + 16, y - 27); cairo_paint(cr); } }
	}
	{ double hh = H - 44 - TOP_H; ui_scrollbar_v(cr, W - 17, TOP_H, hh, 0, hh - 32 - 3, false); }                  /* the page's own scroll bar (it scrolls a little in the real one) */
	/* OK / Cancel strip */
	cairo_rectangle(cr, 0, H - 44, W, 44);
	ui_set_face(cr); cairo_fill(cr);
	cairo_rectangle(cr, 0, H - 44, W, 1);
	cairo_set_source_rgb(cr, 0.84, 0.84, 0.84); cairo_fill(cr);
	button(cr, W - 169, H - 34, 73, 23, "OK", hover == 201, true);
	button(cr, W - 89, H - 34, 73, 23, "Cancel", hover == 202, false);
	wm_draw(cr);
	if (every_open) {
		double y0 = EV_Y - N_EVERY * 17 - 3;
		cairo_rectangle(cr, EV_X + .5, y0 + .5, EV_W - 1, N_EVERY * 17 + 1); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.35, 0.4, 0.5); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		for (int k = 0; k < N_EVERY; k++) { bool hv = hover == 720 + k || (hover < 720 && k == every_index()); if (hv) { cairo_rectangle(cr, EV_X + 1, y0 + 1 + k * 17, EV_W - 2, 17); cairo_set_source_rgb(cr, 0.2, 0.45, 0.8); cairo_fill(cr); }
			ui_text(cr, PFONT, every[k].label, EV_X + 6, y0 + 1 + k * 17, EV_W - 10, 0, hv, hv, hv, 1, false); }
	}
	if (loc_open) {                                                         /* the Location list, as the real combo opens it */
		double bx2 = GRID_X + 57, by2 = TOP_H + 92 + 22;
		cairo_rectangle(cr, bx2 + .5, by2 + .5, 247, LOC_N * 17 + 1); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.35, 0.4, 0.5); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		for (int k = 0; k < LOC_N; k++) { bool hv = hover == 700 + k || (k >= 8 && k < 8 + n_folds && hover == 760 + k); char it[260]; loc_name(k, it, sizeof it); if (hv) { cairo_rectangle(cr, bx2 + 1, by2 + 1 + k * 17, 246, 17); cairo_set_source_rgb(cr, 0.2, 0.45, 0.8); cairo_fill(cr); }
			ui_text(cr, PFONT, it, bx2 + 5, by2 + 1 + k * 17, k >= 8 ? 214 : 230, 0, hv ? 1 : 0, hv ? 1 : 0, hv ? 1 : 0, 1, false);
			if (k >= 8 && k < 8 + n_folds) { double cx = bx2 + 236, cy = by2 + 9.5 + k * 17; bool on = hover == 760 + k; cairo_set_source_rgba(cr, hv ? 1 : 0.3, hv ? 1 : 0.3, hv ? 1 : 0.3, on ? 1 : 0.6); cairo_set_line_width(cr, 1.6);   /* off the list (the folder stays) */
				cairo_move_to(cr, cx - 3, cy - 3); cairo_line_to(cr, cx + 3, cy + 3); cairo_move_to(cr, cx + 3, cy - 3); cairo_line_to(cr, cx - 3, cy + 3); cairo_stroke(cr); } }
	}
}

