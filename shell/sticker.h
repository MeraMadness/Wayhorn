/* The stickers of the System page (a penguin) and of System Properties (a longhorn). After ui.h and cairo.h; needs M_PI. */
#ifndef WAYHORN_STICKER_H
#define WAYHORN_STICKER_H
/* The sticker of "Windows activation": not Microsoft's "genuine" one but a penguin in sunglasses, in the glossy Frutiger Aero manner; a click changes what it says. */
static int sticker_n;
static void sticker_round(cairo_t *cr, double x, double y, double w, double h, double r) { cairo_new_path(cr); cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2); cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 1.5 * M_PI); cairo_close_path(cr); }
static void sticker_oval(cairo_t *cr, double x, double y, double rx, double ry, double r, double g, double b) { cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, rx, ry); cairo_new_path(cr); cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI); cairo_restore(cr); cairo_set_source_rgb(cr, r, g, b); cairo_fill(cr); }
__attribute__((unused)) static void draw_sticker(cairo_t *cr, double x, double y) {          /* 176 x 78 */
	static const char *say[][2] = { { "100% free-range code", "No key. No phone call." }, { "Activated by a fish", "Valid until the heat death" }, { "Compiled with love", "...and with -O2" }, { "Clippy was not harmed", "He just retired" }, { "Runs on herring", "Never feed at midnight" }, { "We phoned home", "They were out for pizza" } };
	static const double sky[][9] = {                             /* the sky's top and bottom, the hill: a colour set for every click */
		{ 0.02, 0.36, 0.78, 0.62, 0.92, 1.00, 0.36, 0.76, 0.10 }, { 0.00, 0.48, 0.56, 0.66, 1.00, 0.90, 0.20, 0.70, 0.30 }, { 0.16, 0.26, 0.74, 0.80, 0.84, 1.00, 0.10, 0.66, 0.62 } };
	const double *q = sky[sticker_n % 3]; const char **t = say[sticker_n % (int)(sizeof say / sizeof *say)]; const double w = 176, h = 78; cairo_pattern_t *p;
	ui_dark_disable(true); cairo_save(cr);
	for (int i = 4; i > 0; i--) { sticker_round(cr, x - i + 1, y - i + 3, w + 2 * i - 2, h + 2 * i - 2, 9 + i); cairo_set_source_rgba(cr, 0, 0.10, 0.25, 0.05); cairo_fill(cr); }
	cairo_save(cr); sticker_round(cr, x, y, w, h, 9); cairo_clip(cr);
	p = cairo_pattern_create_linear(0, y, 0, y + h); cairo_pattern_add_color_stop_rgb(p, 0, q[0], q[1], q[2]); cairo_pattern_add_color_stop_rgb(p, 0.85, q[3], q[4], q[5]); cairo_set_source(cr, p); cairo_paint(cr); cairo_pattern_destroy(p);
	p = cairo_pattern_create_radial(x + 30, y + 34, 2, x + 30, y + 34, 48); cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 0.75); cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, 0); cairo_set_source(cr, p); cairo_paint(cr); cairo_pattern_destroy(p);   /* the light behind the penguin */
	for (int i = 0; i < 3; i++) {                                 /* the aurora */
		cairo_new_path(cr); cairo_move_to(cr, x - 5, y + 50 - i * 9); cairo_curve_to(cr, x + 50, y + 8 + i * 6, x + 100, y + 78 - i * 8, x + w + 5, y + 18 + i * 7);
		cairo_curve_to(cr, x + 110, y + 88 - i * 8, x + 50, y + 22 + i * 6, x - 5, y + 50 - i * 9); cairo_close_path(cr); cairo_set_source_rgba(cr, 1, 1, 1, 0.20); cairo_fill(cr);
	}
	for (int i = 0; i < 2; i++) {                                 /* two hills */
		double b = i ? 1 : 0.80; cairo_new_path(cr); cairo_move_to(cr, x, y + h); cairo_line_to(cr, x, y + (i ? 67 : 71));
		if (i) cairo_curve_to(cr, x + 34, y + 60, x + 70, y + 73, x + w, y + 75); else cairo_curve_to(cr, x + 70, y + 78, x + 130, y + 67, x + w, y + 69);
		cairo_line_to(cr, x + w, y + h); cairo_close_path(cr);
		p = cairo_pattern_create_linear(0, y + 56, 0, y + h); cairo_pattern_add_color_stop_rgb(p, 0, fmin(1, q[6] * b + 0.30), fmin(1, q[7] * b + 0.20), q[8] * b + 0.12); cairo_pattern_add_color_stop_rgb(p, 1, q[6] * b * 0.6, q[7] * b * 0.75, q[8] * b * 0.6); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
	}
	static const double bub[][3] = { { 8, 16, 5 }, { 57, 12, 3.5 }, { 55, 50, 5 }, { 166, 15, 6 }, { 150, 8, 3 }, { 141, 20, 4 }, { 7, 44, 3 } };
	for (int i = 0; i < 7; i++) { double bx = x + bub[i][0], by = y + bub[i][1] + (sticker_n * 5 + i * 3) % 7 - 3, r = bub[i][2];
		p = cairo_pattern_create_radial(bx, by, r * 0.3, bx, by, r); cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 0.05); cairo_pattern_add_color_stop_rgba(p, 0.85, 1, 1, 1, 0.35); cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, 0.85);
		cairo_new_path(cr); cairo_arc(cr, bx, by, r, 0, 2 * M_PI); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p); cairo_arc(cr, bx - r * 0.35, by - r * 0.4, r * 0.25, 0, 2 * M_PI); cairo_set_source_rgba(cr, 1, 1, 1, 0.95); cairo_fill(cr); }
	double c = x + 31, k = y + 40;                                 /* the penguin, as glossy as a button of the time */
	{ cairo_save(cr); cairo_translate(cr, c, k + 30); cairo_scale(cr, 22, 4); cairo_new_path(cr); cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI); cairo_restore(cr); cairo_set_source_rgba(cr, 0, 0.15, 0, 0.35); cairo_fill(cr); }
	sticker_oval(cr, c - 9, k + 28, 9, 4, 1, 0.60, 0.05); sticker_oval(cr, c + 9, k + 28, 9, 4, 1, 0.60, 0.05); sticker_oval(cr, c - 10, k + 26.8, 6, 1.6, 1, 0.86, 0.45); sticker_oval(cr, c + 8, k + 26.8, 6, 1.6, 1, 0.86, 0.45);
	sticker_oval(cr, c - 17, k + 9, 4.5, 12, 0.07, 0.10, 0.17); sticker_oval(cr, c + 17, k + 9, 4.5, 12, 0.07, 0.10, 0.17);
	sticker_oval(cr, c, k + 8, 17, 21, 0.09, 0.12, 0.20); sticker_oval(cr, c, k - 14, 13, 14, 0.09, 0.12, 0.20); sticker_oval(cr, c, k + 13, 12, 15.5, 0.80, 0.88, 0.96); sticker_oval(cr, c, k + 11, 11, 13, 1, 1, 1); sticker_oval(cr, c, k - 9, 8.5, 6.5, 1, 1, 1);
	cairo_new_path(cr); cairo_move_to(cr, c - 6, k - 9); cairo_line_to(cr, c + 6, k - 9); cairo_line_to(cr, c, k - 2); cairo_close_path(cr);
	p = cairo_pattern_create_linear(0, k - 9, 0, k - 2); cairo_pattern_add_color_stop_rgb(p, 0, 1, 0.82, 0.30); cairo_pattern_add_color_stop_rgb(p, 1, 0.96, 0.52, 0); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
	p = cairo_pattern_create_linear(0, k - 28, 0, k - 18); cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 0.75); cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, 0.05);   /* the shine on the head */
	cairo_save(cr); cairo_translate(cr, c, k - 22.5); cairo_scale(cr, 8.5, 4.5); cairo_new_path(cr); cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI); cairo_restore(cr); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
	p = cairo_pattern_create_linear(0, k - 19, 0, k - 11); cairo_pattern_add_color_stop_rgb(p, 0, 0.45, 0.85, 1); cairo_pattern_add_color_stop_rgb(p, 0.5, 0.05, 0.45, 0.85); cairo_pattern_add_color_stop_rgb(p, 1, 0, 0.16, 0.45); cairo_set_source(cr, p);
	for (int i = 0; i < 2; i++) { sticker_round(cr, c - 12 + i * 13, k - 19, 11, 8, 3); cairo_fill(cr); } cairo_pattern_destroy(p);
	cairo_rectangle(cr, c - 13, k - 19, 26, 1.6); cairo_set_source_rgb(cr, 0.02, 0.12, 0.30); cairo_fill(cr);
	p = cairo_pattern_create_linear(0, y, 0, y + h * 0.46); cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 0.55); cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, 0.08);   /* the glass over the upper half */
	cairo_new_path(cr); cairo_move_to(cr, x, y); cairo_line_to(cr, x + w, y); cairo_line_to(cr, x + w, y + h * 0.36); cairo_curve_to(cr, x + w * 0.7, y + h * 0.50, x + w * 0.3, y + h * 0.50, x, y + h * 0.36); cairo_close_path(cr); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
	cairo_restore(cr);
	sticker_round(cr, x + 1.5, y + 1.5, w - 3, h - 3, 7.5); cairo_set_source_rgba(cr, 1, 1, 1, 0.70); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	sticker_round(cr, x + 0.5, y + 0.5, w - 1, h - 1, 8.5); cairo_set_source_rgb(cr, q[0] * 0.6, q[1] * 0.6, q[2] * 0.7); cairo_stroke(cr);
	static const struct { const char *font; int dy; } ln[] = { { "Segoe UI Bold 11", 5 }, { "Segoe UI Bold 11", 21 }, { "Segoe UI Bold 7", 40 }, { "Segoe UI 7", 51 } };
	const char *tx[] = { "Genuine", "Penguin", t[0], t[1] };
	for (int i = 0; i < 4; i++) {                                 /* the first two white with a shadow, the others dark on the pale sky */
		if (i < 2) { ui_text(cr, ln[i].font, tx[i], x + 65, y + ln[i].dy + 1, 110, 0, 0, 0.14, 0.36, 0.75, false); ui_text(cr, ln[i].font, tx[i], x + 64, y + ln[i].dy, 110, 0, 1, 1, 1, 1, false); }
		else ui_text(cr, ln[i].font, tx[i], x + 64, y + ln[i].dy, 112, 0, 0, 0.13, 0.32, 1, false);
	}
	cairo_restore(cr); ui_dark_disable(false);
}

/* The Longhorn themes' one, in System Properties: a longhorn, with the same sunglasses, on the colours of its build. `build` is
 * 4029 (Plex), 4053 and 4074 (Slate), 4075 (Jade: 4074's too) or 5112 (Beta 1). */
__attribute__((unused)) static void draw_longhorn_sticker(cairo_t *cr, double x, double y, int build) {   /* 176 x 78 */
	static const struct { int build; double top[3], bot[3], line[3], text[3], sub[3]; const char *say[4][2]; } st[] = {
		{ 4029, { 0.42, 0.68, 1.00 }, { 0.10, 0.34, 0.80 }, { 0.75, 0.90, 1.00 }, { 1, 1, 1 }, { 0.90, 0.96, 1 }, { { "Build 4029", "Ships in 2003. Promise." }, { "Milestone 5 of 4", "We lost count" }, { "WinFS inside*", "*not inside" }, { "Moo.", "This is not a beta" } } },
		{ 4053, { 0.46, 0.48, 0.52 }, { 0.13, 0.14, 0.17 }, { 1.00, 0.62, 0.15 }, { 1, 1, 1 }, { 0.88, 0.89, 0.92 }, { { "Build 4053", "The clock is a feature" }, { "WinFS inside*", "*not inside" }, { "Evaluation copy", "Evaluated: it's a cow" }, { "Leaks memory", "...and milk" } } },
		{ 4066, { 0.42, 0.52, 0.54 }, { 0.10, 0.16, 0.18 }, { 1.00, 0.62, 0.15 }, { 1, 1, 1 }, { 0.88, 0.92, 0.93 }, { { "Build 4066", "The herd's server" }, { "Serves files", "...and milk" }, { "Windows .NET", "Name subject to moo" }, { "Uptime:", "until the next grass" } } },
		{ 4074, { 0.44, 0.45, 0.48 }, { 0.10, 0.11, 0.13 }, { 1.00, 0.62, 0.15 }, { 1, 1, 1 }, { 0.88, 0.89, 0.92 }, { { "Build 4074", "WinHEC's finest beef" }, { "Leaks memory", "...and milk" }, { "WinFS inside*", "*not inside" }, { "Ships in 2005", "Reset? What reset?" } } },
		{ 4075, { 1.00, 1.00, 1.00 }, { 0.74, 0.77, 0.90 }, { 0.36, 0.40, 0.72 }, { 0.05, 0.07, 0.42 }, { 0.20, 0.22, 0.45 }, { { "Build 4074", "Now in jade. Sort of" }, { "Grass-fed code", "Free to roam" }, { "WinFS inside*", "*not inside" }, { "Ships in 2005", "Reset? What reset?" } } },
		{ 5048, { 0.90, 0.91, 0.93 }, { 0.55, 0.57, 0.62 }, { 0.13, 0.20, 0.52 }, { 0.05, 0.08, 0.30 }, { 0.18, 0.20, 0.34 }, { { "Build 5048", "Shown at WinHEC" }, { "Silver plated", "Do not polish" }, { "Glass sold", "separately" }, { "Started over", "Moo from scratch" } } },
		{ 5112, { 0.24, 0.36, 0.56 }, { 0.02, 0.04, 0.10 }, { 0.45, 0.80, 0.35 }, { 1, 1, 1 }, { 0.82, 0.90, 0.98 }, { { "Beta 1", "Call me Vista now" }, { "Now with glass", "Do not graze on it" }, { "Only 18 months left", "Who is counting?" }, { "Rebuilt from scratch", "Same cow, though" } } },
	};
	int n = 2; for (int i = 0; i < (int)(sizeof st / sizeof *st); i++) if (st[i].build == build) n = i;
	const char *const *t = st[n].say[sticker_n % 4]; const double w = 176, h = 78; cairo_pattern_t *p; double c = x + 34, k = y + 42;
	ui_dark_disable(true); cairo_save(cr);
	for (int i = 4; i > 0; i--) { sticker_round(cr, x - i + 1, y - i + 3, w + 2 * i - 2, h + 2 * i - 2, 5 + i); cairo_set_source_rgba(cr, 0, 0.05, 0.15, 0.05); cairo_fill(cr); }
	cairo_save(cr); sticker_round(cr, x, y, w, h, 5); cairo_clip(cr);
	p = cairo_pattern_create_linear(0, y, 0, y + h); cairo_pattern_add_color_stop_rgb(p, 0, st[n].top[0], st[n].top[1], st[n].top[2]); cairo_pattern_add_color_stop_rgb(p, 1, st[n].bot[0], st[n].bot[1], st[n].bot[2]); cairo_set_source(cr, p); cairo_paint(cr); cairo_pattern_destroy(p);
	p = cairo_pattern_create_radial(c, k, 4, c, k, 46); cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 0.55); cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, 0); cairo_set_source(cr, p); cairo_paint(cr); cairo_pattern_destroy(p);
	for (int side = -1; side <= 1; side += 2) {                    /* the horns, the ears */
		cairo_new_path(cr); cairo_move_to(cr, c + side * 8, k - 13); cairo_curve_to(cr, c + side * 20, k - 12, c + side * 27, k - 16, c + side * 29, k - 31); cairo_curve_to(cr, c + side * 33, k - 14, c + side * 24, k - 3, c + side * 8, k - 5); cairo_close_path(cr);
		p = cairo_pattern_create_linear(c + side * 8, 0, c + side * 31, 0); cairo_pattern_add_color_stop_rgb(p, 0, 0.80, 0.68, 0.48); cairo_pattern_add_color_stop_rgb(p, 0.6, 1, 0.97, 0.88); cairo_pattern_add_color_stop_rgb(p, 1, 0.45, 0.36, 0.28); cairo_set_source(cr, p); cairo_fill_preserve(cr); cairo_pattern_destroy(p);
		cairo_set_source_rgba(cr, 0.2, 0.12, 0.05, 0.55); cairo_set_line_width(cr, 0.8); cairo_stroke(cr);
		cairo_save(cr); cairo_translate(cr, c + side * 17, k + 1); cairo_rotate(cr, side * 0.35); cairo_scale(cr, 7.5, 3.6); cairo_new_path(cr); cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI); cairo_restore(cr); cairo_set_source_rgb(cr, 0.46, 0.22, 0.09); cairo_fill(cr);
	}
	cairo_new_path(cr); cairo_move_to(cr, c - 13, k - 10); cairo_curve_to(cr, c - 8, k - 19, c + 8, k - 19, c + 13, k - 10); cairo_curve_to(cr, c + 15, k + 6, c + 10, k + 14, c + 9, k + 24); cairo_curve_to(cr, c + 6, k + 31, c - 6, k + 31, c - 9, k + 24); cairo_curve_to(cr, c - 10, k + 14, c - 15, k + 6, c - 13, k - 10); cairo_close_path(cr);
	p = cairo_pattern_create_linear(c - 14, k - 18, c + 12, k + 26); cairo_pattern_add_color_stop_rgb(p, 0, 0.86, 0.50, 0.24); cairo_pattern_add_color_stop_rgb(p, 0.5, 0.64, 0.32, 0.13); cairo_pattern_add_color_stop_rgb(p, 1, 0.42, 0.19, 0.08); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
	cairo_new_path(cr); cairo_move_to(cr, c - 4, k - 16); cairo_curve_to(cr, c + 3, k - 17, c + 5, k + 4, c + 3, k + 16); cairo_line_to(cr, c - 3, k + 16); cairo_curve_to(cr, c - 6, k + 2, c - 5, k - 8, c - 4, k - 16); cairo_set_source_rgb(cr, 0.99, 0.94, 0.86); cairo_fill(cr);   /* the blaze */
	sticker_oval(cr, c, k + 21, 10.5, 7.5, 0.95, 0.76, 0.68); sticker_oval(cr, c, k + 18.5, 7, 2.4, 1, 0.90, 0.85); sticker_oval(cr, c - 4.5, k + 21.5, 1.7, 2.2, 0.35, 0.14, 0.12); sticker_oval(cr, c + 4.5, k + 21.5, 1.7, 2.2, 0.35, 0.14, 0.12);
	cairo_new_path(cr); cairo_arc(cr, c, k + 27, 3.2, 0.15 * M_PI, 0.85 * M_PI); cairo_set_source_rgb(cr, 0.85, 0.66, 0.15); cairo_set_line_width(cr, 1.6); cairo_stroke(cr);   /* the ring */
	p = cairo_pattern_create_linear(0, k - 7, 0, k + 3); cairo_pattern_add_color_stop_rgb(p, 0, 0.45, 0.85, 1); cairo_pattern_add_color_stop_rgb(p, 0.5, 0.05, 0.40, 0.80); cairo_pattern_add_color_stop_rgb(p, 1, 0, 0.12, 0.36); cairo_set_source(cr, p);
	for (int i = 0; i < 2; i++) { sticker_round(cr, c - 13.5 + i * 14.5, k - 7, 12.5, 9, 3.2); cairo_fill(cr); } cairo_pattern_destroy(p);
	cairo_rectangle(cr, c - 15, k - 7, 30, 1.8); cairo_set_source_rgb(cr, 0.03, 0.08, 0.20); cairo_fill(cr);
	cairo_new_path(cr); cairo_set_source_rgba(cr, 1, 1, 1, 0.85); cairo_set_line_width(cr, 1.3); cairo_move_to(cr, c - 10.5, k); cairo_line_to(cr, c - 7, k - 4.5); cairo_move_to(cr, c + 4, k); cairo_line_to(cr, c + 7.5, k - 4.5); cairo_stroke(cr);
	p = cairo_pattern_create_linear(0, y, 0, y + h * 0.45); cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 0.38); cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, 0.05); cairo_rectangle(cr, x, y, w, h * 0.42); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
	cairo_rectangle(cr, x, y + h - 4, w, 4); cairo_set_source_rgb(cr, st[n].line[0], st[n].line[1], st[n].line[2]); cairo_fill(cr);
	cairo_restore(cr);
	sticker_round(cr, x + 0.5, y + 0.5, w - 1, h - 1, 4.5); cairo_set_source_rgb(cr, st[n].bot[0] * 0.65, st[n].bot[1] * 0.65, st[n].bot[2] * 0.7); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	static const struct { const char *font; int dy; } ln[] = { { "Segoe UI Bold 11", 5 }, { "Segoe UI Bold 11", 21 }, { "Segoe UI Bold 7", 41 }, { "Segoe UI 7", 53 } };
	const char *tx[] = { "Genuine", "Longhorn", t[0], t[1] }; const double *q;
	for (int i = 0; i < 4; i++) { q = i < 3 ? st[n].text : st[n].sub; if (i < 2 && st[n].text[0] > 0.5) ui_text(cr, ln[i].font, tx[i], x + 69, y + ln[i].dy + 1, 106, 0, 0, 0, 0.10, 0.6, false); ui_text(cr, ln[i].font, tx[i], x + 68, y + ln[i].dy, 107, 0, q[0], q[1], q[2], 1, false); }
	cairo_restore(cr); ui_dark_disable(false);
}
#endif
