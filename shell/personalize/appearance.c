/* wayhorn-personalize: Appearance Settings, Effects and Advanced Glass Settings.
 * Part of shell/personalize.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- Appearance Settings (Window Color and Appearance > "Open classic appearance properties"): the colour scheme list
 * and its preview, as Vista's (measured in the VM). The scheme is ~/.config/wayhorn/appearance "scheme=": the compositor redraws
 * the window frames, and the taskbar and Start menu restart in the new look. ---------- */
#include "../darken_pale_off.h"               /* the preview's window painters keep the scheme's own colours */
static const char *ap_names[4] = { "Windows Aero", "Windows Vista Basic", "Windows Standard", "Windows Classic" };
static int ap_sel, ap_cur;
static cairo_surface_t *ap_img[7];
static int ap_btn_n = 8;                                             /* states in a caption button's strip: 4074's styles have ten */
static char ap_style_name[24][64], ap_style_dir[24][700]; static int ap_nstyles, ap_top;   /* visual styles imported with tools/msstyles-import.py */
static char ap_img_dir[700] = "-";                                  /* whose pictures ap_img holds */
static double ap_cap[2][3];                                         /* the caption text, active and inactive: the style's, else black and grey */
static void ap_load_from(const char *dir) {                          /* "" = the built-in Basic art */
	if (!strcmp(dir, ap_img_dir)) return;
	snprintf(ap_img_dir, sizeof ap_img_dir, "%s", dir);
	ap_cap[0][0] = ap_cap[0][1] = ap_cap[0][2] = 0; ap_cap[1][0] = 0.45; ap_cap[1][1] = 0.47; ap_cap[1][2] = 0.5;
	ap_btn_n = 8;
	if (dir[0]) { char ip[760], ln[200]; unsigned r, g, b; snprintf(ip, sizeof ip, "%s/style.ini", dir); FILE *f = fopen(ip, "r");
		while (f && fgets(ln, sizeof ln, f)) {
			int c; if (sscanf(ln, "btn_close.count=%d", &c) == 1 && c > 4) ap_btn_n = c;
			if (sscanf(ln, "captiontext=#%2x%2x%2x", &r, &g, &b) == 3) { ap_cap[0][0] = r / 255.0; ap_cap[0][1] = g / 255.0; ap_cap[0][2] = b / 255.0; }
			else if (sscanf(ln, "inactivecaptiontext=#%2x%2x%2x", &r, &g, &b) == 3) { ap_cap[1][0] = r / 255.0; ap_cap[1][1] = g / 255.0; ap_cap[1][2] = b / 255.0; }
		}
		if (f) fclose(f); }
	static const char *n[7] = { "caption", "frame_left", "frame_right", "frame_bottom", "btn_min", "btn_max", "btn_close" };
	for (int i = 0; i < 7; i++) {
		if (ap_img[i]) cairo_surface_destroy(ap_img[i]);
		ap_img[i] = NULL;
		char p[900];
		if (dir[0]) snprintf(p, sizeof p, "%s/basic/%s.png", dir, n[i]); else snprintf(p, sizeof p, "%s/basic/%s.png", ui_assets_dir(), n[i]);
		if (dir[0] && access(p, R_OK) != 0) snprintf(p, sizeof p, "%s/basic/%s.png", ui_assets_dir(), n[i]);
		cairo_surface_t *s = cairo_image_surface_create_from_png(p); if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) ap_img[i] = s; else cairo_surface_destroy(s);
	}
}
static void ap_load(void) { ap_load_from(""); }
static void ap_styles_scan(void) {
	ap_nstyles = 0;
	const char *xd = getenv("XDG_DATA_HOME"), *home = getenv("HOME"); char d[600];
	if (xd && *xd) snprintf(d, sizeof d, "%s/wayhorn/styles", xd); else snprintf(d, sizeof d, "%s/.local/share/wayhorn/styles", home ? home : ".");
	DIR *dir = opendir(d); struct dirent *e;
	while (dir && (e = readdir(dir)) && ap_nstyles < 24) {            /* the list shows seven rows and scrolls */
		if (e->d_name[0] == '.') continue;
		char ini[900]; snprintf(ini, sizeof ini, "%s/%s/style.ini", d, e->d_name);
		if (access(ini, R_OK) != 0) continue;
		snprintf(ap_style_name[ap_nstyles], 64, "%s", e->d_name);
		snprintf(ap_style_dir[ap_nstyles], 700, "%s/%s", d, e->d_name);
		ap_nstyles++;
	}
	if (dir) closedir(dir);
	for (int i = 1; i < ap_nstyles; i++) for (int k = i; k > 0 && strcmp(ap_style_name[k - 1], ap_style_name[k]) > 0; k--) {   /* by name */
		char t[700]; memcpy(t, ap_style_name[k], 64); memcpy(ap_style_name[k], ap_style_name[k - 1], 64); memcpy(ap_style_name[k - 1], t, 64);
		memcpy(t, ap_style_dir[k], 700); memcpy(ap_style_dir[k], ap_style_dir[k - 1], 700); memcpy(ap_style_dir[k - 1], t, 700);
	}
}
static const char *ap_row_name(int i) { return i < 4 ? ap_names[i] : ap_style_name[i - 4]; }
static int ap_rows(void) { return 4 + ap_nstyles; }
#define AP_VIS 7                                                      /* rows in view */
static void ap_scroll_to(int top) { int m = ap_rows() - AP_VIS; ap_top = top > m ? m : top; if (ap_top < 0) ap_top = 0; }
static void goto_appear(void) {
	page = PAGE_APPEAR;
	ap_styles_scan();
	app_read();
	ap_sel = ap_cur = ui_scheme();
	if (ap_cur == UI_SCHEME_BASIC && c_vstyle[0]) for (int k = 0; k < ap_nstyles; k++) if (!strcmp(c_vstyle, ap_style_dir[k])) ap_sel = ap_cur = 4 + k;
	ap_scroll_to(ap_sel - AP_VIS + 1);                                  /* the scheme in force is in view */
	ap_load();
	xdg_toplevel_set_title(G.top, "Appearance Settings");
}
static void ap_nine(cairo_t *cr, cairo_surface_t *s, int nst, int st, double x, double y, double w, double h, int l, int r, int t, int b) {
	if (!s || w <= 0 || h <= 0) return;
	int iw = cairo_image_surface_get_width(s), sh = cairo_image_surface_get_height(s) / nst;
	if (t + b >= sh) t = b = 0;                                       /* a frame side one pixel tall (Plex, Jade): all of it stretches */
	if (t + b > h) { t = (int)(h * t / (double)(t + b)); b = (int)h - t; }
	double sx[4] = { 0, l, iw - r, iw }, sy[4] = { 0, t, sh - b, sh }, dx[4] = { x, x + l, x + w - r, x + w }, dy[4] = { y, y + t, y + h - b, y + h };
	for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) {
		double sw = sx[i + 1] - sx[i], s2 = sy[j + 1] - sy[j], dw = dx[i + 1] - dx[i], dh = dy[j + 1] - dy[j];
		if (sw <= 0 || s2 <= 0 || dw <= 0 || dh <= 0) continue;
		cairo_save(cr); cairo_rectangle(cr, dx[i], dy[j], dw, dh); cairo_clip(cr);
		cairo_translate(cr, dx[i], dy[j]); cairo_scale(cr, dw / sw, dh / s2);
		cairo_set_source_surface(cr, s, -sx[i], -(st * sh + sy[j])); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); cairo_paint(cr); cairo_restore(cr);
	}
}
/* one window of the preview in scheme `sch`: buttons is 3 (min, max, close) or 1 (close); returns the top of its client area */
static double ap_window(cairo_t *cr, int sch, double x, double y, double w, double h, const char *title, bool active, int buttons) {
	bool cls = sch >= UI_SCHEME_STANDARD;
	if (!cls) {
		int st = active ? 0 : 1;
		ap_nine(cr, ap_img[1], 2, st, x, y, 6, h, 2, 1, 91, 0); ap_nine(cr, ap_img[2], 2, st, x + w - 6, y, 6, h, 1, 2, 91, 0);
		ap_nine(cr, ap_img[3], 2, st, x, y + h - 5, w, 5, 2, 2, 0, 2); ap_nine(cr, ap_img[0], 2, st, x, y, w, 25, 28, 35, 9, 17);
		const double *tc = ap_cap[active ? 0 : 1];
		ui_text(cr, PFONT, title, x + 10, y + 5, w - 20 - buttons * 28, 0, tc[0], tc[1], tc[2], 1, false);
		for (int i = 0; i < buttons; i++) {                               /* right to left: close, max, min */
			int k = buttons == 1 ? 2 : 2 - i; double bx = x + w - 9 - (i + 1) * 28 + 3;
			ap_nine(cr, ap_img[4 + k], ap_btn_n, active ? 0 : 4, bx, y + 6, 25, 14, 2, 2, 7, 7);
			cairo_set_source_rgb(cr, k == 2 ? 1 : 0.25, k == 2 ? 1 : 0.3, k == 2 ? 1 : 0.38);   /* the glyphs, simplified */
			if (k == 0) { cairo_rectangle(cr, bx + 9, y + 15, 7, 2); cairo_fill(cr); }
			else if (k == 1) { cairo_rectangle(cr, bx + 9.5, y + 9.5, 6, 5); cairo_set_line_width(cr, 1.5); cairo_stroke(cr); }
			else { cairo_set_line_width(cr, 2); cairo_move_to(cr, bx + 9, y + 9); cairo_line_to(cr, bx + 16, y + 16); cairo_move_to(cr, bx + 16, y + 9); cairo_line_to(cr, bx + 9, y + 16); cairo_stroke(cr); }
		}
		return y + 25;
	}
	int bd = buttons == 1 ? 3 : 4;                                      /* measured: a window's border is 4 px, a message box's 3 */
	ui_classic_edge(cr, x, y, w, h, 0, true);
	double a1[3] = { 0, 0, 128 }, a2[3] = { 16, 132, 208 }, i1[3] = { 128, 128, 128 }, i2[3] = { 192, 192, 192 };
	if (sch == UI_SCHEME_STANDARD) { a1[0] = 10; a1[1] = 36; a1[2] = 106; a2[0] = 166; a2[1] = 202; a2[2] = 240; }
	const double *c1 = active ? a1 : i1, *c2 = active ? a2 : i2;
	cairo_pattern_t *g = cairo_pattern_create_linear(x + bd, 0, x + w - bd, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, c1[0] / 255, c1[1] / 255, c1[2] / 255); cairo_pattern_add_color_stop_rgb(g, 1, c2[0] / 255, c2[1] / 255, c2[2] / 255);
	cairo_set_source(cr, g); cairo_rectangle(cr, x + bd, y + bd, w - 2 * bd, 18); cairo_fill(cr); cairo_pattern_destroy(g);
	double f[3]; ui_classic_face(f);
	ui_text(cr, ui_font_bold, title, x + bd + 2, y + bd + 1, w - 80, 0, active ? 1 : f[0], active ? 1 : f[1], active ? 1 : f[2], 1, false);
	for (int i = 0; i < buttons; i++) {                                 /* close at right-22 (right-21 on a message box), max and min 16 px apart, 2 px gap */
		int k = buttons == 1 ? 2 : i;
		double bx = x + w - (buttons == 1 ? 21 : 22) - (k == 2 ? 0 : k == 1 ? 18 : 34), by = y + bd + 2;
		ui_classic_edge(cr, bx, by, 16, 14, 0, true);
		cairo_set_source_rgb(cr, 0, 0, 0);
		if (k == 0) { cairo_rectangle(cr, bx + 4, by + 9, 6, 2); cairo_fill(cr); }
		else if (k == 1) { cairo_rectangle(cr, bx + 3.5, by + 2.5, 8, 8); cairo_set_line_width(cr, 1); cairo_stroke(cr); cairo_rectangle(cr, bx + 3, by + 3, 9, 1); cairo_fill(cr); }
		else for (int kk = 0; kk < 6; kk++) { cairo_rectangle(cr, bx + 4 + kk, by + 3 + kk, 2, 1); cairo_rectangle(cr, bx + 10 - kk, by + 3 + kk, 2, 1); cairo_fill(cr); }
	}
	return y + bd + 18;
}
#include "../darken_pale_on.h"
static void draw_appear(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	dlg_tab(cr, "Appearance");
	int sch = ap_sel >= 4 ? UI_SCHEME_BASIC : ap_sel;
	ap_load_from(ap_sel >= 4 ? ap_style_dir[ap_sel - 4] : "");
	bool cls = sch >= UI_SCHEME_STANDARD;
	double px = 26, py = 40, pw = 347, ph = 185;                          /* the preview */
	if (cls) cairo_set_source_rgb(cr, 58 / 255.0, 110 / 255.0, 165 / 255.0); else cairo_set_source_rgb(cr, 0, 0, 0);
	cairo_rectangle(cr, px, py, pw, ph); cairo_fill(cr);
	if (ui_classic()) ui_classic_field(cr, px - 2, py - 2, pw + 4, ph + 4, false);
	cairo_save(cr); cairo_rectangle(cr, px, py, pw, ph); cairo_clip(cr);
	ui_dark_text(false);                                                /* the preview shows the scheme as it is */
#include "../darken_pale_off.h"
	if (cls) {                                                          /* measured in the VM's Windows Classic preview */
		double f[3]; ui_classic_face(f);
		ap_window(cr, sch, px + 16, py + 8, 305, 140, "Inactive Window", false, 3);
		double ax = px + 20, ay = py + 31, aw = 323, ah = 121;
		double cy = ap_window(cr, sch, ax, ay, aw, ah, "Active Window", true, 3);
		text(cr, "Normal", ax + 10, cy + 1, 60, 0x000000);
		text(cr, "Disabled", ax + 57, cy + 2, 70, 0xffffff); text(cr, "Disabled", ax + 56, cy + 1, 70, 0x808080);   /* embossed */
		text(cr, "Selected", ax + 110, cy + 1, 70, 0x000000);
		double cx = ax + 4, ct = cy + 19, cw = aw - 8, ch = ay + ah - 4 - ct;          /* the sunken client area */
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, cx, ct, cw, ch); cairo_fill(cr);
		ui_classic_edge(cr, cx, ct, cw, ch, 1, false);
		ui_text(cr, ui_font_bold, "Window Text", cx + 4, ct + 3, 120, 0, 0, 0, 0, 1, false);
		double sx = cx + cw - 2 - 16, st = ct + 2, sh = ch - 4;                         /* the scroll bar: face track, two raised arrows */
		cairo_set_source_rgb(cr, f[0], f[1], f[2]); cairo_rectangle(cr, sx, st, 16, sh); cairo_fill(cr);
		for (int k = 0; k < 2; k++) {
			double by = k ? st + sh - 16 : st;
			ui_classic_edge(cr, sx, by, 16, 16, 0, true);
			cairo_set_source_rgb(cr, 0, 0, 0);
			for (int r = 0; r < 4; r++) { double yy = k ? by + 6 + r : by + 9 - r; cairo_rectangle(cr, sx + 5 + r, yy, 7 - 2 * r, 1); cairo_fill(cr); }
		}
		double mx = px + 28, my0 = py + 110, mw = 207, mh = 63;
		double my = ap_window(cr, sch, mx, my0, mw, mh, "Message Box", true, 1);
		text(cr, "Message Text", mx + 6, my + 2, mw - 12, 0x000000);
		ui_classic_edge(cr, mx + 67, my0 + 33, 72, 24, 0, true);
		ui_text(cr, PFONT, "OK", mx + 67, my0 + 37, 72, 1, 0, 0, 0, 1, false);
	} else {
	ap_window(cr, sch, px + 10, py + 9, 313, 137, "Inactive Window", false, 3);
	double cy = ap_window(cr, sch, px + 21, py + 32, 319, 132, "Active Window", true, 3);
	double cx0 = px + 21 + 6, cw = 319 - 12;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, cx0, cy, cw - 17, py + 32 + 132 - 5 - cy); cairo_fill(cr);
	ui_text(cr, PFONT, "Window Text", cx0 + 3, cy + 2, 120, 0, 0, 0, 0, 1, false);
	ui_scrollbar_v(cr, cx0 + cw - 17, cy, py + 32 + 132 - 5 - cy, 10, 18, false);
	double my = ap_window(cr, sch, px + 100, py + 60, 149, 98, "Message Box", true, 1);
	double mx0 = px + 100 + 6, mw = 149 - 12, mh = py + 60 + 98 - 5 - my;
	cairo_set_source_rgb(cr, 0.94, 0.94, 0.94); cairo_rectangle(cr, mx0, my, mw, mh); cairo_fill(cr);   /* the preview shows its own scheme */
	ui_button_frame(cr, mx0 + (mw - 75) / 2, my + mh - 34, 75, 26, ui_button_state(true, false, false, true));
	ui_text(cr, PFONT, "OK", mx0 + (mw - 75) / 2, my + mh - 29, 75, 1, 0, 0, 0, 1, false);
	}
#include "../darken_pale_on.h"
	cairo_restore(cr);
	ui_dark_text(true);
	ui_text_mn(cr, PFONT, "Color sc&heme:", 23, 256, 150, 0, 0, 0, 0, 1, false);
	if (ui_classic()) ui_classic_field(cr, 23, 271, 197, 97, true);
	else { ui_list_box(cr, 23, 271, 197, 97); }
	bool sb = ap_rows() > AP_VIS; double rw = sb ? 176 : 192;
	for (int i = ap_top; i < ap_rows() && i < ap_top + AP_VIS; i++) {
		double y = 273 + (i - ap_top) * 13;
		if (i == ap_sel) { cairo_rectangle(cr, 25, y, rw, 13); ui_set_highlight(cr); cairo_fill(cr); }
		ui_text(cr, PFONT, ap_row_name(i), 27, y - 1, rw - 6, 0, i == ap_sel ? 1 : 0, i == ap_sel ? 1 : 0, i == ap_sel ? 1 : 0, 1, false);
	}
	if (sb) { double th = 59.0 * AP_VIS / ap_rows(); ui_scrollbar_v(cr, 202, 273, 93, 290 + (59 - th) * ap_top / (ap_rows() - AP_VIS), th, false); }
	dlg_button(cr, 295, 322, 82, "&Effects...", hover == 1110, false, true);
	dlg_button(cr, 295, 351, 82, "Advance&d...", false, false, false);
	dlg_button(cr, W - 238, 394, 73, "OK", hover == 507, true, true);
	dlg_button(cr, W - 159, 394, 73, "Cancel", hover == 508, false, true);
	dlg_button(cr, W - 80, 394, 73, "Apply", hover == 509, false, ap_sel != ap_cur);
}
static int appear_hit(double x, double y) {
	if (inr(x, y, W - 238, 394, 73, 23)) return 507;
	if (inr(x, y, W - 159, 394, 73, 23)) return 508;
	if (inr(x, y, W - 80, 394, 73, 23)) return 509;
	if (ap_rows() > AP_VIS && inr(x, y, 202, 272, 17, 95)) return y < 289 ? 1090 : y > 350 ? 1091 : -1;   /* the scroll bar's arrows; the wheel scrolls too */
	for (int i = ap_top; i < ap_rows() && i < ap_top + AP_VIS; i++) if (inr(x, y, 25, 273 + (i - ap_top) * 13, 192, 13)) return 1100 + i;
	if (inr(x, y, 295, 322, 82, 23)) return 1110;
	return -1;
}
static void appear_apply(void) {
	app_read();                                                         /* the colour settings stay as they are */
	app_scheme = ap_sel >= 4 ? UI_SCHEME_BASIC : ap_sel;                /* a visual style is drawn as Basic, with its own pictures */
	snprintf(c_vstyle, sizeof c_vstyle, "%s", ap_sel >= 4 ? ap_style_dir[ap_sel - 4] : "");
	app_write(); app_scheme = -1;
	ap_cur = ap_sel;
	st_ipc("shell restart");
}
static void appear_click(int h) {
	if (h == 1090 || h == 1091) ap_scroll_to(ap_top + (h == 1090 ? -1 : 1));
	else if (h >= 1100 && h < 1100 + ap_rows()) ap_sel = h - 1100;
	else if (h == 1110) run("wayhorn-personalize --page effects");
	else if (h == 507) { if (ap_sel != ap_cur) appear_apply(); G.running = false; }
	else if (h == 508) G.running = false;
	else if (h == 509 && ap_sel != ap_cur) appear_apply();
}



/* ---------- Effects (Appearance Settings > Effects...): the three settings of Vista's dialog, measured in the VM (client 402 x 141).
 * Font smoothing reaches every Wayhorn program through ui.c and GTK through gsettings; menu shadows the shell's menus;
 * "Show window contents while dragging" is stored for the compositor. ---------- */
static int ef_smooth_on, ef_type, ef_shadows, ef_drag; static bool ef_dd;
static void goto_effects(void) {
	page = PAGE_EFFECTS;
	int sm = ui_font_smoothing();
	ef_smooth_on = sm != 0; ef_type = sm == 1 ? 0 : 1; ef_shadows = ui_menu_shadows(); ef_drag = ui_drag_contents();
	xdg_toplevel_set_title(G.top, "Effects");
}
static void draw_effects(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	ui_checkbox(cr, 12, 13, ef_smooth_on, true, hover == 1200, false);
	ui_text_mn(cr, PFONT, "&Use the following method to smooth edges of screen fonts:", 26, 11, 370, 0, 0, 0, 0, 1, false);
	ui_combo_frame(cr, 29, 32, 118, 20, ef_smooth_on, hover == 1201, ef_dd);
	ui_text(cr, PFONT, ef_type ? "ClearType" : "Standard", 33, 34, 90, 0, ef_smooth_on ? 0 : 0.5, ef_smooth_on ? 0 : 0.5, ef_smooth_on ? 0 : 0.5, 1, false);
	ui_checkbox(cr, 12, 63, ef_shadows, true, hover == 1202, false);
	ui_text_mn(cr, PFONT, "Show s&hadows under menus", 26, 61, 300, 0, 0, 0, 0, 1, false);
	ui_checkbox(cr, 12, 83, ef_drag, true, hover == 1203, false);
	ui_text_mn(cr, PFONT, "Show &window contents while dragging", 26, 81, 300, 0, 0, 0, 0, 1, false);
	dlg_button(cr, 240, 110, 74, "OK", hover == 507, true, true);
	dlg_button(cr, 321, 110, 74, "Cancel", hover == 508, false, true);
	if (ef_dd) {                                                         /* the drop-down list */
		ui_list_box(cr, 29, 52, 118, 34);
		for (int i = 0; i < 2; i++) {
			bool on = hover == 1210 + i;
			if (on) { ui_set_highlight(cr); cairo_rectangle(cr, 31, 54 + i * 15, 114, 15); cairo_fill(cr); }
			ui_text(cr, PFONT, i ? "ClearType" : "Standard", 33, 53 + i * 15, 100, 0, on, on, on, 1, false);
		}
	}
}
static int effects_hit(double x, double y) {
	if (ef_dd) { for (int i = 0; i < 2; i++) if (inr(x, y, 29, 54 + i * 15, 118, 15)) return 1210 + i; return 1299; }
	if (inr(x, y, 240, 110, 74, 23)) return 507;
	if (inr(x, y, 321, 110, 74, 23)) return 508;
	if (inr(x, y, 10, 10, 360, 17)) return 1200;
	if (ef_smooth_on && inr(x, y, 29, 32, 118, 20)) return 1201;
	if (inr(x, y, 10, 60, 250, 17)) return 1202;
	if (inr(x, y, 10, 80, 250, 17)) return 1203;
	return -1;
}
static void effects_click(int h) {
	if (ef_dd) { if (h == 1210 || h == 1211) ef_type = h - 1210; ef_dd = false; return; }
	if (h == 1200) ef_smooth_on = !ef_smooth_on;
	else if (h == 1201) ef_dd = true;
	else if (h == 1202) ef_shadows = !ef_shadows;
	else if (h == 1203) ef_drag = !ef_drag;
	else if (h == 508) G.running = false;
	else if (h == 507) {
		app_read();
		fx_w_smooth = ef_smooth_on ? (ef_type ? 2 : 1) : 0; fx_w_shadows = ef_shadows; fx_w_drag = ef_drag;
		app_write();
		fx_w_smooth = fx_w_shadows = fx_w_drag = -1;
		const char *aa = !ef_smooth_on ? "none" : ef_type ? "rgba" : "grayscale";        /* GTK programs follow too */
		char c[200]; snprintf(c, sizeof c, "gsettings set org.gnome.desktop.interface font-antialiasing %s >/dev/null 2>&1", aa); run(c);
		G.running = false;
	}
}

/* ---------- Advanced Glass Settings (Window Color and Appearance > "Advanced glass and taskbar settings"): Wayhorn's own extra
 * sliders, in a dialog of their own so the Vista page keeps Vista's layout. Every move is shown at once; Cancel puts back what
 * was there when the dialog opened, OK keeps it, Restore Defaults goes back to Vista's look. ---------- */
static void slider_set(int id, double x);
#define GL_TRK_X 150
#define GL_TRK_W 226
static double gl_old[6];
static double gl_row_y(int i) { return 86 + (i % 3) * 32 + (i / 3) * 128; }      /* 0-2 Windows group, 3-5 Sidebar and taskbar */
static const int gl_ids[6] = { 434, 435, 437, 436, 438, 439 };                 /* window opacity, texture, blur; sidebar opacity, blur; taskbar */
static double gl_val(int i) { int id = gl_ids[i]; return id == 434 ? wop_val() : id == 435 ? c_refl : id == 436 ? sop_val() : id == 437 ? c_blur : id == 438 ? c_sblur : c_bar; }
static void goto_glass(void) {
	page = PAGE_GLASS;
	app_read();
	gl_old[0] = c_wop; gl_old[1] = c_refl; gl_old[2] = c_sop; gl_old[3] = c_blur; gl_old[4] = c_sblur; gl_old[5] = c_bar;
	xdg_toplevel_set_title(G.top, "Advanced Glass Settings");
}
static void gl_group(cairo_t *cr, double x, double y, double w, double h, const char *label) {   /* a Vista group box: a soft line, the label in a gap */
	double tw = ui_text_width(PFONT, label);
	cairo_set_source_rgb(cr, 0.84, 0.86, 0.88); cairo_set_line_width(cr, 1);
	cairo_move_to(cr, x + 6, y + 0.5); cairo_line_to(cr, x + 0.5 + 2, y + 0.5); cairo_arc_negative(cr, x + 3, y + 3, 2.5, -M_PI / 2, M_PI);
	cairo_line_to(cr, x + 0.5, y + h - 3); cairo_arc_negative(cr, x + 3, y + h - 3, 2.5, M_PI, M_PI / 2); cairo_line_to(cr, x + w - 3, y + h - 0.5);
	cairo_arc_negative(cr, x + w - 3, y + h - 3, 2.5, M_PI / 2, 0); cairo_line_to(cr, x + w - 0.5, y + 3); cairo_arc_negative(cr, x + w - 3, y + 3, 2.5, 0, -M_PI / 2);
	cairo_line_to(cr, x + 12 + tw + 4, y + 0.5); cairo_stroke(cr);
	ui_text(cr, PFONT, label, x + 10, y - 8, tw + 6, 0, 0.0, 0.2, 0.6, 1, false);
}
static void draw_glass(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	para(cr, "Fine-tune the glass of windows, of the Windows Sidebar and of the taskbar. Each change shows at once.", 14, 12, W - 28, 0x000000);
	gl_group(cr, 10, 58, W - 20, 112, "Windows");
	gl_group(cr, 10, 186, W - 20, 112, "Sidebar and taskbar");
	static const char *nm[6] = { "Window &opacity:", "Glass &texture:", "Window &blur:", "&Sidebar opacity:", "Sidebar b&lur:", "Tas&kbar opacity:" };
	for (int i = 0; i < 6; i++) {
		double y = gl_row_y(i), tx = GL_TRK_X + gl_val(i) * GL_TRK_W;
		ui_text_mn(cr, PFONT, nm[i], 24, y - 8, 120, 0, 0, 0, 0, 1, false);
		cairo_rectangle(cr, GL_TRK_X, y - 2, GL_TRK_W, 4);
		cairo_set_source_rgb(cr, 0.78, 0.80, 0.82); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 0.55, 0.58, 0.62); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		cairo_pattern_t *t = cairo_pattern_create_linear(0, y - 9, 0, y + 9);
		bool hot = hover == gl_ids[i] || c_drag == gl_ids[i];
		cairo_pattern_add_color_stop_rgb(t, 0, hot ? 0.90 : 0.96, hot ? 0.96 : 0.96, hot ? 1.0 : 0.96);
		cairo_pattern_add_color_stop_rgb(t, 1, hot ? 0.62 : 0.78, hot ? 0.80 : 0.80, hot ? 0.93 : 0.83);
		rounded(cr, tx - 5.5, y - 9.5, 11, 19, 2);
		cairo_set_source(cr, t); cairo_fill_preserve(cr); cairo_pattern_destroy(t);
		cairo_set_source_rgb(cr, 0.35, 0.38, 0.42); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	dlg_button(cr, 10, H - 33, 110, "&Restore Defaults", hover == 1402, false, true);
	dlg_button(cr, W - 166, H - 33, 74, "OK", hover == 1400, true, true);
	dlg_button(cr, W - 84, H - 33, 74, "Cancel", hover == 1401, false, true);
}
static int glass_hit(double x, double y) {
	if (inr(x, y, W - 166, H - 33, 74, 23)) return 1400;
	if (inr(x, y, W - 84, H - 33, 74, 23)) return 1401;
	if (inr(x, y, 10, H - 33, 110, 23)) return 1402;
	for (int i = 0; i < 6; i++) if (inr(x, y, GL_TRK_X - 8, gl_row_y(i) - 12, GL_TRK_W + 16, 24)) return gl_ids[i];
	return -1;
}
static void glass_click(int h, double px) {
	if (h >= 434 && h <= 439) { c_drag = h; slider_set(h, px); }
	else if (h == 1400) G.running = false;                                   /* OK: what is shown is already written */
	else if (h == 1401) { c_wop = gl_old[0]; c_refl = gl_old[1]; c_sop = gl_old[2]; c_blur = gl_old[3]; c_sblur = gl_old[4]; c_bar = gl_old[5]; app_write(); G.running = false; }
	else if (h == 1402) { c_wop = -1; c_refl = 0.75; c_sop = -1; c_blur = 1; c_sblur = 1; c_bar = 1; app_write(); }
}

