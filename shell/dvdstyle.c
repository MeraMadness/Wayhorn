/* dvdstyle: the main menu of each Windows DVD Maker style, built from the real artwork pieces (local-assets/wayhorn/dvd/art) and placed from
 * screenshots of the real program. Styles are indexed like styles[] in dvdmaker.c. Done so far: Color Cycle, Full Screen, Push, Soft Focus, Vintage. */
#define _GNU_SOURCE
#include "dvdstyle.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ui.h"

enum { ST_BANDWIDTH = 2, ST_COLORCYCLE = 3, ST_FULL = 4, ST_LAYERS = 6, ST_PERFORMANCE = 8, ST_PHOTOGRAPHS = 9, ST_PUSH = 10, ST_REFLECT = 11, ST_HILLS = 12, ST_SOFTFOCUS = 15, ST_SPECIAL = 16, ST_VIDEOWALL = 18, ST_BABYBLUE = 0, ST_BABYPINK = 1, ST_HIGHLIGHTS = 5, ST_PAGEFLIP = 7, ST_SCRAP = 13, ST_SHATTER = 14, ST_TRAVEL = 17, ST_VINTAGE = 19 };
bool dvd_style_known(int s) { return s <= 19; /* every style has its own menu */ return s == ST_BANDWIDTH || s == ST_COLORCYCLE || s == ST_FULL || s == ST_LAYERS || s == ST_PERFORMANCE || s == ST_PHOTOGRAPHS || s == ST_PUSH || s == ST_REFLECT || s == ST_HILLS || s == ST_SOFTFOCUS || s == ST_SPECIAL || s == ST_VIDEOWALL || s == ST_VINTAGE; }

static bool g_overlay;                                  /* overlay mode: draw only the menu elements, the background is a video put underneath later */
void dvd_style_overlay(bool on) { g_overlay = on; }
#define BGCOVER(s) do { if (!g_overlay) cover(cr, (s), W, H); } while (0)
#define BLACKBG() do { if (!g_overlay) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr); } } while (0)
static cairo_surface_t *art(const char *n) {
	static struct { char k[40]; cairo_surface_t *s; } c[48]; static int nc;
	for (int i = 0; i < nc; i++) if (!strcmp(c[i].k, n)) return c[i].s;
	char p[1000]; snprintf(p, sizeof p, "%s/dvd/art/%s.png", ui_assets_dir(), n); cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (nc < 48) { snprintf(c[nc].k, sizeof c[nc].k, "%s", n); c[nc++].s = s; } return s;
}
static void cover(cairo_t *cr, cairo_surface_t *s, double w, double h) {
	if (!s) { cairo_set_source_rgb(cr, .3, .25, .2); cairo_paint(cr); return; }
	double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s), k = fmax(w / iw, h / ih);
	cairo_save(cr); cairo_rectangle(cr, 0, 0, w, h); cairo_clip(cr); cairo_translate(cr, (w - iw * k) / 2, (h - ih * k) / 2); cairo_scale(cr, k, k); cairo_set_source_surface(cr, s, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr);
}
static void stretch(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double h, double a) {
	if (!s) return; cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, w / cairo_image_surface_get_width(s), h / cairo_image_surface_get_height(s)); cairo_set_source_surface(cr, s, 0, 0); cairo_paint_with_alpha(cr, a); cairo_restore(cr);
}
static void fam(char *b, size_t n, const char *user, const char *def, bool defbold, bool bold, bool italic, int sz) {
	bool own = user && user[0] && strcmp(user, "Segoe UI");                         /* an untouched font box means the style's own font */
	snprintf(b, n, "%s%s%s %d", own ? user : def, (own ? bold : (defbold || bold)) ? " Bold" : "", italic ? " Italic" : "", sz);
}
static void label(cairo_t *cr, const char *f, const char *t, double x, double y, double r, double g, double b, bool shadow, double alpha) {
	if (shadow) ui_text(cr, f, t, x + 1.5, y + 1.5, 400, 0, 0, 0, 0, .65 * alpha, false); ui_text(cr, f, t, x, y, 400, 0, r, g, b, alpha, false);
}
static int add(struct sty_btn *o, int n, double x, double y, int w, int h, int kind) { o[n] = (struct sty_btn){ x, y, x + w, y + h, kind }; return n + 1; }

/* a picture covering the box x,y,w,h */
static void cover_box(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double h) {
	cairo_save(cr); cairo_translate(cr, x, y); cairo_rectangle(cr, 0, 0, w, h); cairo_clip(cr); cover(cr, s, w, h); cairo_restore(cr);
}
/* a picture shaped by the alpha of `mask`, in the box x,y,w,h */
static void masked(cairo_t *cr, cairo_surface_t *s, cairo_surface_t *mask, double x, double y, double w, double h) {
	cairo_save(cr); cairo_translate(cr, x, y); cairo_push_group(cr); cover(cr, s, w, h); cairo_pattern_t *g = cairo_pop_group(cr); cairo_set_source(cr, g);
	if (mask) { cairo_pattern_t *mp = cairo_pattern_create_for_surface(mask); cairo_matrix_t mx; cairo_matrix_init_scale(&mx, cairo_image_surface_get_width(mask) / w, cairo_image_surface_get_height(mask) / h); cairo_pattern_set_matrix(mp, &mx); cairo_mask(cr, mp); cairo_pattern_destroy(mp); } else cairo_paint(cr);
	cairo_pattern_destroy(g); cairo_restore(cr);
}
/* a picture with a white border, turned by `deg`, with a soft shadow */
static void photo(cairo_t *cr, cairo_surface_t *s, double cx, double cy, double w, double h, double deg, double border) {
	cairo_save(cr); cairo_translate(cr, cx, cy); cairo_rotate(cr, deg * M_PI / 180);
	for (int k = 6; k >= 1; k--) { cairo_set_source_rgba(cr, 0, 0, 0, .05); cairo_rectangle(cr, -w / 2 + k * 1.5, -h / 2 + k * 2, w, h); cairo_fill(cr); }
	cairo_set_source_rgb(cr, .97, .97, .95); cairo_rectangle(cr, -w / 2, -h / 2, w, h); cairo_fill(cr); cover_box(cr, s, -w / 2 + border, -h / 2 + border, w - 2 * border, h - 2 * border); cairo_restore(cr);
}
static int dvd_style_main_body(cairo_t *cr, int style, cairo_surface_t **bgs, int nbg, const char *title, const char *play, const char *scenes, const char *notes,
	bool have_scenes, bool have_notes, const char *font, bool bold, bool italic, const int fgc[3], struct sty_btn *out);
int dvd_style_main(cairo_t *cr, int style, cairo_surface_t **bgs, int nbg, const char *title, const char *play, const char *scenes, const char *notes,
	bool have_scenes, bool have_notes, const char *font, bool bold, bool italic, const int fgc[3], struct sty_btn *out) {          /* a disc's menu (and its preview) is drawn as it is, never dark */
	ui_dark_disable(true); int r = dvd_style_main_body(cr, style, bgs, nbg, title, play, scenes, notes, have_scenes, have_notes, font, bold, italic, fgc, out); ui_dark_disable(false); return r;
}
static int dvd_style_main_body(cairo_t *cr, int style, cairo_surface_t **bgs, int nbg, const char *title, const char *play, const char *scenes, const char *notes,
	bool have_scenes, bool have_notes, const char *font, bool bold, bool italic, const int fgc[3], struct sty_btn *out) {
	const double W = 640, H = 480; char f[120], fb[120]; int nb = 0; cairo_surface_t *bg = nbg > 0 ? bgs[0] : NULL;
#define PIC(i) (nbg > 0 ? bgs[(i) % nbg] : NULL)
	double gr = fgc[0] / 255., gg = fgc[1] / 255., gb = fgc[2] / 255.; bool custom_col = !(fgc[0] == 240 && fgc[1] == 220 && fgc[2] == 150);
	const char *lab[3] = { play, scenes, notes }; int show[3], ns = 0; show[ns++] = 0; if (have_scenes) show[ns++] = 1; if (have_notes) show[ns++] = 2;
	cairo_save(cr); cairo_rectangle(cr, 0, 0, W, H); cairo_clip(cr);
	switch (style) {
	case ST_SOFTFOCUS: {
		BLACKBG();
		cairo_push_group(cr); BGCOVER(bg); cairo_pattern_t *g = cairo_pop_group(cr); cairo_surface_t *m = art("vignettemask25");
		if (m) { cairo_set_source(cr, g); cairo_pattern_t *mp = cairo_pattern_create_for_surface(m); cairo_matrix_t mx; { const double z = 1.75; cairo_matrix_init_scale(&mx, cairo_image_surface_get_width(m) / (W * z), cairo_image_surface_get_height(m) / (H * z)); cairo_matrix_translate(&mx, -W * (1 - z) / 2, -H * (1 - z) / 2); } cairo_pattern_set_matrix(mp, &mx); cairo_mask(cr, mp); cairo_pattern_destroy(mp); }
		else { cairo_set_source(cr, g); cairo_paint(cr); }
		cairo_pattern_destroy(g);
		fam(f, sizeof f, font, "Georgia", true, bold, italic, 27); fam(fb, sizeof fb, font, "Georgia", true, bold, italic, 17);
		label(cr, f, title, 70, 350, custom_col ? gr : .9, custom_col ? gg : .85, custom_col ? gb : .6, true, 1);
		for (int i = 0; i < ns; i++) { double x = 70 + i * 168; label(cr, fb, lab[show[i]], x, 408, .95, .92, .7, true, 1); nb = add(out, nb, x - 10, 404, ui_text_width(fb, lab[show[i]]) + 20, 30, show[i]); }
		break; }
	case ST_VINTAGE: {
		BGCOVER(bg);
		cairo_set_source_rgba(cr, .78, .62, .38, .30); cairo_paint(cr);                                   /* a warm, faded print */
		cairo_pattern_t *v = cairo_pattern_create_radial(W / 2, H / 2, H * .35, W / 2, H / 2, H * .85); cairo_pattern_add_color_stop_rgba(v, 0, 0, 0, 0, 0); cairo_pattern_add_color_stop_rgba(v, 1, .1, .06, 0, .55); cairo_set_source(cr, v); cairo_paint(cr); cairo_pattern_destroy(v);
		cairo_set_source_rgba(cr, 1, 1, 1, .85); cairo_rectangle(cr, 140, 76, 360, 1.2); cairo_fill(cr);
		stretch(cr, art("decorative_rule"), 59, 432, 522, 19, .95);
		fam(f, sizeof f, font, "Georgia", false, bold, italic, 28); fam(fb, sizeof fb, font, "Georgia", false, bold, italic, 17);
		label(cr, f, title, 70, 44, custom_col ? gr : 1, custom_col ? gg : 1, custom_col ? gb : 1, true, 1);
		for (int i = 0; i < ns; i++) { double x = 84 + i * 174; label(cr, fb, lab[show[i]], x, 398, 1, 1, 1, true, 1); nb = add(out, nb, x - 10, 394, ui_text_width(fb, lab[show[i]]) + 20, 30, show[i]); }
		break; }
	case ST_PUSH: {
		BGCOVER(bg); cairo_set_source_rgba(cr, 0, 0, 0, .12); cairo_paint(cr);
		stretch(cr, art("push_title"), 87, 43, 465, 30, .8);
		fam(f, sizeof f, font, "Segoe UI", false, bold, italic, 20); fam(fb, sizeof fb, font, "Segoe UI", false, bold, italic, 16);
		label(cr, f, title, 95, 43, custom_col ? gr : .95, custom_col ? gg : .93, custom_col ? gb : .8, true, 1);
		for (int i = 0; i < ns; i++) { double y = 345 + i * 36; stretch(cr, art("push_item"), 67, y, 195, 29, .75); cairo_set_source_rgba(cr, .85, .8, .55, .9); cairo_rectangle(cr, 67, y + 28, 195, 1.2); cairo_fill(cr);
			label(cr, fb, lab[show[i]], 80, y + 3, .98, .96, .85, true, 1); nb = add(out, nb, 67, y, 195, 29, show[i]); }
		break; }
	case ST_COLORCYCLE: {
		BGCOVER(bg);
		cairo_save(cr); cairo_set_operator(cr, CAIRO_OPERATOR_HSL_COLOR); cairo_set_source_rgb(cr, 1, .18, .2); cairo_paint(cr); cairo_restore(cr);   /* the picture takes the style's red */
		cairo_set_source_rgba(cr, 1, .2, .25, .18); cairo_paint(cr);
		stretch(cr, art("title_stripe"), 0, 47, W, 52, .0); cairo_set_source_rgba(cr, 1, .35, .38, .55); cairo_rectangle(cr, 0, 47, W, 52); cairo_fill(cr);
		fam(f, sizeof f, font, "Georgia", true, bold, italic, 27); fam(fb, sizeof fb, font, "Georgia", true, bold, italic, 17);
		label(cr, f, title, 92, 52, custom_col ? gr : .95, custom_col ? gg : .92, custom_col ? gb : .7, true, 1);
		for (int i = 0; i < ns; i++) { double y = 358 + i * 29; label(cr, fb, lab[show[i]], 98, y, .95, .9, .6, true, 1); nb = add(out, nb, 88, y - 3, ui_text_width(fb, lab[show[i]]) + 24, 27, show[i]); }
		break; }
	case ST_PHOTOGRAPHS: {
		BGCOVER(PIC(1)); cairo_set_source_rgba(cr, 0, 0, 0, .12); cairo_paint(cr);
		photo(cr, PIC(0), 316, 262, 430, 300, -7, 14);
		fam(f, sizeof f, font, "Georgia", false, bold, italic, 25); fam(fb, sizeof fb, font, "Georgia", false, bold, true, 17);
		label(cr, f, title, 73, 56, custom_col ? gr : .95, custom_col ? gg : .9, custom_col ? gb : .75, true, .9);
		for (int i = 0; i < ns; i++) { double x = 87 + i * 173; label(cr, fb, lab[show[i]], x, 410, .95, .92, .75, true, 1); nb = add(out, nb, x - 10, 406, ui_text_width(fb, lab[show[i]]) + 20, 30, show[i]); }
		break; }
	case ST_PERFORMANCE: {
		BLACKBG();
		cairo_save(cr); cairo_translate(cr, 330, 200); cairo_transform(cr, &(cairo_matrix_t){ .xx = 1, .yx = -.2, .xy = -.22, .yy = .95, .x0 = 0, .y0 = 0 });   /* a tilted, sheared screen */
		for (int k = 5; k >= 1; k--) { cairo_set_source_rgba(cr, 1, 1, 1, .04); cairo_rectangle(cr, -170 - k * 2, -135 - k * 2, 340 + k * 4, 270 + k * 4); cairo_fill(cr); }
		cover_box(cr, PIC(0), -170, -135, 340, 270); cairo_restore(cr);
		fam(f, sizeof f, font, "Georgia", true, bold, italic, 25); fam(fb, sizeof fb, font, "Georgia", true, bold, italic, 17);
		label(cr, f, title, 70, 362, custom_col ? gr : .85, custom_col ? gg : .85, custom_col ? gb : .55, true, 1);
		for (int i = 0; i < ns; i++) { double x = 90 + i * 190; cairo_set_source_rgb(cr, .95, .8, .7); cairo_rectangle(cr, x - 18, 410, 9, 9); cairo_stroke(cr); label(cr, fb, lab[show[i]], x, 403, .92, .88, .6, true, 1); nb = add(out, nb, x - 22, 400, ui_text_width(fb, lab[show[i]]) + 34, 28, show[i]); }
		break; }
	case ST_REFLECT: {
		if (!g_overlay) cover_box(cr, art("wayhornbg"), 0, 0, W, H);
		static const double px[3] = { 62, 238, 414 }, py[3] = { 205, 185, 165 }, pa[3] = { 6, 0, -6 };
		for (int i = 0; i < 3; i++) { double cx = px[i] + 78, cy = py[i] + 82;
			cairo_save(cr); cairo_translate(cr, cx, cy + 82 + 4); cairo_scale(cr, 1, -1); cairo_translate(cr, -cx, -(cy + 82 + 4) + (cy - 82 - 0)); cairo_push_group(cr); photo(cr, PIC(i), cx, cy, 156, 164, pa[i], 6); cairo_pattern_t *gp = cairo_pop_group(cr);
			cairo_pattern_t *fade = cairo_pattern_create_linear(0, cy - 82, 0, cy + 82); cairo_pattern_add_color_stop_rgba(fade, 0, 0, 0, 0, 0); cairo_pattern_add_color_stop_rgba(fade, 1, 0, 0, 0, .3); cairo_set_source(cr, gp); cairo_mask(cr, fade); cairo_pattern_destroy(fade); cairo_pattern_destroy(gp); cairo_restore(cr);
			photo(cr, PIC(i), cx, cy, 156, 164, pa[i], 6); }
		fam(f, sizeof f, font, "Segoe UI", true, bold, italic, 24); fam(fb, sizeof fb, font, "Segoe UI", false, bold, italic, 15);
		label(cr, f, title, 105, 62, custom_col ? gr : .95, custom_col ? gg : .97, custom_col ? gb : 1, true, 1);
		for (int i = 0; i < ns; i++) { double x = 105 + i * 170; label(cr, fb, lab[show[i]], x, 108, .9, .95, 1, true, 1); nb = add(out, nb, x - 8, 104, ui_text_width(fb, lab[show[i]]) + 16, 26, show[i]); }
		break; }
	case ST_HILLS: {
		BLACKBG();
		static const double cx[3] = { 142, 312, 528 }, cy[3] = { 118, 215, 122 };
		for (int i = 0; i < 3; i++) { double w = 280, h = 163, x = cx[i] - w / 2 + (i == 0 ? 20 : 0), y = cy[i] - h / 2; stretch(cr, art("cloud_shadow"), x - 8, y - 6, w + 18, h * 1.1, .55);
			masked(cr, PIC(i), art("cloud_mask"), x, y, w, h); stretch(cr, art("cloud_border"), x, y, w, h, 1); }
		fam(f, sizeof f, font, "Segoe UI", false, bold, italic, 25); fam(fb, sizeof fb, font, "Segoe UI", true, bold, italic, 15);
		label(cr, f, title, 83, 392, custom_col ? gr : .95, custom_col ? gg : .93, custom_col ? gb : .65, true, 1);
		for (int i = 0; i < ns; i++) { double y = 300 + i * 25; label(cr, fb, lab[show[i]], 80, y, .98, .95, .6, true, 1); nb = add(out, nb, 70, y - 3, ui_text_width(fb, lab[show[i]]) + 22, 26, show[i]); }
		break; }
	case ST_SPECIAL: {
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr); BGCOVER(bg);
		for (int e = 0; e < 4; e++) { cairo_pattern_t *g = e < 2 ? cairo_pattern_create_linear(e == 0 ? 0 : W, 0, e == 0 ? 130 : W - 130, 0) : cairo_pattern_create_linear(0, e == 2 ? 0 : H, 0, e == 2 ? 100 : H - 100);
			cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 1); cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0); cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g); }
		stretch(cr, art("scroll"), 372, 150, 226, 289, 1);
		fam(f, sizeof f, font, "Georgia", false, bold, italic, 22); fam(fb, sizeof fb, font, "Georgia", false, bold, italic, 17);
		{ int tw = ui_text_width(f, title); label(cr, f, title, 485 - (tw > 160 ? 80 : tw / 2.0), 232, .22, .22, .24, false, 1); }
		for (int i = 0; i < ns; i++) { double y = 293 + i * 38; int tw = ui_text_width(fb, lab[show[i]]); label(cr, fb, lab[show[i]], 485 - tw / 2.0, y, .3, .3, .3, false, 1); nb = add(out, nb, 485 - tw / 2.0 - 12, y - 4, tw + 24, 30, show[i]); }
		break; }
	case ST_VIDEOWALL: {
		BLACKBG();
		for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) { int k = r * 4 + c; double w = 156, h = 117; cairo_save(cr); cairo_translate(cr, c * 160 + 1, r * 120 + 1); cairo_rectangle(cr, 0, 0, w, h); cairo_clip(cr);
			cairo_translate(cr, -((k * 37) % 60), -((k * 53) % 40)); cairo_scale(cr, 1.5, 1.5); cover(cr, PIC(k), w, h); cairo_restore(cr); }
		cairo_pattern_t *g = cairo_pattern_create_linear(0, 330, 0, 480); cairo_pattern_add_color_stop_rgba(g, 0, 0, 0, 0, 0); cairo_pattern_add_color_stop_rgba(g, 1, 0, 0, 0, .8); cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g);
		fam(f, sizeof f, font, "Segoe UI", false, bold, italic, 22); fam(fb, sizeof fb, font, "Segoe UI", false, bold, italic, 15);
		label(cr, f, title, 70, 395, custom_col ? gr : .95, custom_col ? gg : .93, custom_col ? gb : .7, true, 1);
		for (int i = 0; i < ns; i++) { double x = 70 + i * 190; label(cr, fb, lab[show[i]], x, 435, .92, .9, .7, true, 1); nb = add(out, nb, x - 8, 431, ui_text_width(fb, lab[show[i]]) + 16, 26, show[i]); }
		break; }
	case ST_LAYERS: {
		BGCOVER(PIC(1)); cairo_set_source_rgba(cr, 0, 0, 0, .2); cairo_paint(cr);
		stretch(cr, art("bars60"), 0, 0, W, H, .55);
		fam(f, sizeof f, font, "Segoe UI", true, bold, italic, 120); ui_text(cr, f, title, -70, 150, 900, 0, 1, 1, 1, .32, false); ui_text(cr, f, title, 230, 330, 900, 0, 1, 1, 1, .32, false);
		fam(f, sizeof f, font, "Segoe UI", false, bold, italic, 20); fam(fb, sizeof fb, font, "Segoe UI", false, bold, italic, 16);
		{ int tw = ui_text_width(f, title); label(cr, f, title, W / 2 - tw / 2.0, 262, 1, 1, 1, true, 1); }
		for (int i = 0; i < ns; i++) { double x = 150 + i * 120; label(cr, fb, lab[show[i]], x, 410, 1, 1, 1, true, 1); nb = add(out, nb, x - 10, 406, ui_text_width(fb, lab[show[i]]) + 20, 28, show[i]); }
		break; }
	case ST_BANDWIDTH: {
		BGCOVER(bg); stretch(cr, art("bars80"), 0, 0, W, H, .9);
		fam(f, sizeof f, font, "Georgia", true, bold, italic, 24); fam(fb, sizeof fb, font, "Georgia", true, bold, italic, 16);
		label(cr, f, title, 70, 28, custom_col ? gr : .95, custom_col ? gg : .88, custom_col ? gb : .55, true, 1);
		for (int i = 0; i < ns; i++) { double x = 70 + i * 170; label(cr, fb, lab[show[i]], x, 412, .95, .92, .75, true, 1); nb = add(out, nb, x - 10, 408, ui_text_width(fb, lab[show[i]]) + 20, 28, show[i]); }
		break; }
	case ST_BABYBLUE: {
		BLACKBG();
		cairo_save(cr); cairo_arc(cr, 190, 245, 168, 0, 2 * M_PI); cairo_set_source_rgb(cr, .93, .88, .8); cairo_fill(cr); cairo_arc(cr, 190, 245, 160, 0, 2 * M_PI); cairo_clip(cr); cairo_translate(cr, 30, 85); cover_box(cr, PIC(0), 0, 0, 320, 320); cairo_restore(cr);
		fam(f, sizeof f, font, "Segoe UI", false, bold, italic, 26); fam(fb, sizeof fb, font, "Segoe UI", false, bold, italic, 16);
		label(cr, f, title, 365, 200, custom_col ? gr : .15, custom_col ? gg : .3, custom_col ? gb : .75, false, 1);
		for (int i = 0; i < ns; i++) { double y = 262 + i * 28; cairo_set_source_rgb(cr, .55, .65, .95); cairo_rectangle(cr, 365, y + 5, 11, 11); cairo_fill(cr); label(cr, fb, lab[show[i]], 388, y, .2, .35, .8, false, 1); nb = add(out, nb, 360, y - 2, ui_text_width(fb, lab[show[i]]) + 40, 26, show[i]); }
		break; }
	case ST_BABYPINK: {
		BGCOVER(PIC(0)); stretch(cr, art("pink_curtains"), 0, 0, W, H, 1);
		fam(f, sizeof f, font, "Georgia", false, bold, true, 22); fam(fb, sizeof fb, font, "Georgia", false, bold, true, 15);
		{ int tw = ui_text_width(f, title); label(cr, f, title, W / 2 - tw / 2.0, 372, custom_col ? gr : .8, custom_col ? gg : .7, custom_col ? gb : .55, true, 1); }
		for (int i = 0; i < ns; i++) { double x = 190 + i * 135; static const double fc[3][3] = { { 1, .85, .35 }, { .85, .3, .5 }, { .6, .5, .9 } }; cairo_set_source_rgb(cr, fc[i][0], fc[i][1], fc[i][2]); cairo_arc(cr, x - 14, 418, 10, 0, 2 * M_PI); cairo_fill(cr);
			label(cr, fb, lab[show[i]], x, 409, .75, .65, .55, true, 1); nb = add(out, nb, x - 28, 402, ui_text_width(fb, lab[show[i]]) + 40, 26, show[i]); }
		break; }
	case ST_HIGHLIGHTS: {
		BLACKBG();
		for (int i = 0; i < 3; i++) { double x = 148 + i * 120, w = i == 1 ? 130 : 110; cairo_save(cr); cairo_translate(cr, x, 85 + (i == 1 ? 0 : 8)); cairo_new_path(cr); cairo_rectangle(cr, 0, 0, w, 220 - (i == 1 ? 0 : 16)); cairo_clip(cr);
			cover(cr, PIC(i), w, 230); cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, w, 0); cairo_pattern_add_color_stop_rgba(g, 0, 0, 0, 0, .55); cairo_pattern_add_color_stop_rgba(g, .5, 0, 0, 0, 0); cairo_pattern_add_color_stop_rgba(g, 1, 0, 0, 0, .55); cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g); cairo_restore(cr); }
		fam(f, sizeof f, font, "Georgia", true, bold, italic, 28); fam(fb, sizeof fb, font, "Segoe UI", true, bold, italic, 16);
		{ int tw = ui_text_width(f, title); label(cr, f, title, W / 2 - tw / 2.0, 322, custom_col ? gr : .93, custom_col ? gg : .88, custom_col ? gb : .55, true, 1); }
		for (int i = 0; i < ns; i++) { double x = 215 + i * 150; cairo_set_source_rgb(cr, .93, .85, .45); cairo_set_line_width(cr, 1.5); cairo_arc(cr, x, 380, 7, 0, 2 * M_PI); cairo_stroke(cr); label(cr, fb, lab[show[i]], x + 14, 371, .95, .92, .75, true, 1); nb = add(out, nb, x - 12, 366, ui_text_width(fb, lab[show[i]]) + 40, 26, show[i]); }
		break; }
	case ST_PAGEFLIP: {
		BGCOVER(bg);
		cairo_pattern_t *g = cairo_pattern_create_linear(W, H, W - 110, H - 110); cairo_pattern_add_color_stop_rgba(g, 0, .96, .94, .9, 1); cairo_pattern_add_color_stop_rgba(g, .5, .85, .82, .78, 1); cairo_pattern_add_color_stop_rgba(g, 1, 0, 0, 0, 0);
		cairo_set_source_rgb(cr, .9, .88, .84); cairo_move_to(cr, W, H - 110); cairo_line_to(cr, W - 110, H); cairo_line_to(cr, W, H); cairo_close_path(cr); cairo_fill(cr); cairo_pattern_destroy(g);
		fam(f, sizeof f, font, "Segoe UI", true, bold, italic, 25); fam(fb, sizeof fb, font, "Segoe UI", false, bold, italic, 15);
		label(cr, f, title, 73, 360, custom_col ? gr : .95, custom_col ? gg : .9, custom_col ? gb : .65, true, 1);
		for (int i = 0; i < ns; i++) { double x = 73 + i * 150; label(cr, fb, lab[show[i]], x, 410, .95, .92, .75, true, 1); nb = add(out, nb, x - 10, 406, ui_text_width(fb, lab[show[i]]) + 20, 26, show[i]); }
		break; }
	case ST_SCRAP: {
		if (!g_overlay) cover_box(cr, art("scrap_bg"), 0, 0, W, H); stretch(cr, art("scrap_over"), 30, 72, 580, 352, 1);
		masked(cr, PIC(0), art("scrap_mask"), 62, 122, 246, 187);
		cairo_set_source_rgb(cr, .72, .62, .45); cairo_rectangle(cr, 130, 62, 205, 34); cairo_fill(cr);
		fam(f, sizeof f, font, "Georgia", false, bold, italic, 22); fam(fb, sizeof fb, font, "Georgia", true, bold, italic, 17);
		label(cr, f, title, 148, 66, .25, .2, .12, false, 1);
		for (int i = 0; i < ns; i++) { double y = 215 + i * 40; label(cr, fb, lab[show[i]], 365, y, .22, .17, .1, false, 1); nb = add(out, nb, 355, y - 4, ui_text_width(fb, lab[show[i]]) + 24, 30, show[i]); }
		break; }
	case ST_SHATTER: {
		BGCOVER(bg); unsigned seed = 7;
		for (int r = 0; r < 8; r++) for (int c = 0; c < 10; c++) { seed = seed * 1103515245u + 12345u; double a = ((seed >> 16) & 255) / 255.; double x = c * 64, y = r * 60; cairo_set_source_rgba(cr, a > .5 ? 1 : 0, a > .5 ? .9 : 0, a > .5 ? .8 : 0, .05 + .12 * fabs(a - .5));
			cairo_move_to(cr, x, y); cairo_line_to(cr, x + 64, y + (a - .5) * 30); cairo_line_to(cr, x + 40 * a, y + 60); cairo_close_path(cr); cairo_fill(cr); }
		fam(f, sizeof f, font, "Georgia", true, bold, italic, 25); fam(fb, sizeof fb, font, "Georgia", true, bold, italic, 16);
		label(cr, f, title, 70, 360, custom_col ? gr : .93, custom_col ? gg : .88, custom_col ? gb : .6, true, 1);
		for (int i = 0; i < ns; i++) { double x = 75 + i * 135; label(cr, fb, lab[show[i]], x, 410, .95, .92, .75, true, 1); nb = add(out, nb, x - 10, 406, ui_text_width(fb, lab[show[i]]) + 20, 26, show[i]); }
		break; }
	case ST_TRAVEL: {
		BGCOVER(PIC(1));
		photo(cr, PIC(0), 482, 178, 330, 244, 8, 8);
		cairo_save(cr); cairo_translate(cr, 190, 292); cairo_rotate(cr, -1.5 * M_PI / 180); stretch(cr, art("trav_play"), -120, -80, 240, 168, 1); cairo_restore(cr);
		stretch(cr, art("trav_head"), 52, 346, 520, 84, 1);
		fam(f, sizeof f, font, "Georgia", false, bold, italic, 24); fam(fb, sizeof fb, font, "Georgia", false, bold, italic, 17);
		label(cr, f, title, 84, 374, .3, .28, .25, false, 1);
		for (int i = 0; i < ns; i++) { double y = 236 + i * 34; int tw = ui_text_width(fb, lab[show[i]]); label(cr, fb, lab[show[i]], 190 - tw / 2.0, y, .3, .28, .25, false, 1); nb = add(out, nb, 190 - tw / 2.0 - 10, y - 4, tw + 20, 28, show[i]); }
		break; }
	default: {                                                                                             /* Full Screen: the picture, the title at the top left, the buttons low on the right */
		BGCOVER(bg);
		cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, H); cairo_pattern_add_color_stop_rgba(g, 0, 0, 0, 0, .12); cairo_pattern_add_color_stop_rgba(g, .6, 0, 0, 0, 0); cairo_pattern_add_color_stop_rgba(g, 1, 0, 0, 0, .35); cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g);
		fam(f, sizeof f, font, "Georgia", false, bold, italic, 25); fam(fb, sizeof fb, font, "Segoe UI", false, bold, italic, 15);
		label(cr, f, title, 70, 44, custom_col ? gr : .82, custom_col ? gg : .76, custom_col ? gb : .5, true, 1);
		for (int i = 0; i < ns; i++) { double y = 358 + i * 25; label(cr, fb, lab[show[i]], 428, y, .95, .88, .65, true, 1); nb = add(out, nb, 418, y - 3, ui_text_width(fb, lab[show[i]]) + 22, 25, show[i]); }
	} }
	cairo_restore(cr); return nb;
}

/* ---------- Scenes pages ---------- */
static int frame_kind(int style, int btn) {
	static const int map[14] = { 0, 1, 2, 3, 4, 4, 5, 5, 4, 4, 3, 4, 6, 5 };
	if (btn != 4 && btn >= 0 && btn < 14) return map[btn];
	switch (style) { case ST_BABYBLUE: return 1; case ST_HILLS: return 6; case ST_SCRAP: return 3; case ST_PHOTOGRAPHS: case ST_TRAVEL: case ST_REFLECT: case ST_SPECIAL: return 5; case ST_BABYPINK: return 4; default: return 4; }
}
static void heart_path(cairo_t *cr, double x, double y, double w, double h) {
	cairo_new_path(cr); double cx = x + w / 2; cairo_move_to(cr, cx, y + h);
	cairo_curve_to(cr, x - w * .15, y + h * .55, x + w * .05, y - h * .1, cx, y + h * .28); cairo_curve_to(cr, x + w * .95, y - h * .1, x + w * 1.15, y + h * .55, cx, y + h); cairo_close_path(cr);
}
static void framed(cairo_t *cr, int kind, cairo_surface_t *s, double x, double y, double w, double h) {
	switch (kind) {
	case 1: { cairo_save(cr); double r = fmin(w, h) / 2, cx = x + w / 2, cy = y + h / 2; cairo_arc(cr, cx, cy, r + 3, 0, 2 * M_PI); cairo_set_source_rgb(cr, .95, .93, .88); cairo_fill(cr); cairo_arc(cr, cx, cy, r, 0, 2 * M_PI); cairo_clip(cr); cover_box(cr, s, cx - r, cy - r, 2 * r, 2 * r); cairo_restore(cr); break; }
	case 2: { cairo_save(cr); heart_path(cr, x + 4, y + 4, w - 8, h - 14); cairo_set_source_rgb(cr, 1, 1, 1); cairo_set_line_width(cr, 5); cairo_stroke_preserve(cr); cairo_clip(cr); cover_box(cr, s, x, y, w, h); cairo_restore(cr); break; }
	case 3: { cairo_set_source_rgb(cr, .97, .96, .92); cairo_rectangle(cr, x - 7, y - 7, w + 14, h + 14); cairo_fill(cr); cover_box(cr, s, x, y, w, h);          /* a postage stamp: perforated white edge */
		cairo_set_source_rgb(cr, .55, .5, .42); for (double q = x - 5; q < x + w + 6; q += 10) { cairo_arc(cr, q, y - 7, 3, 0, 2 * M_PI); cairo_arc(cr, q, y + h + 7, 3, 0, 2 * M_PI); } for (double q = y - 5; q < y + h + 6; q += 10) { cairo_arc(cr, x - 7, q, 3, 0, 2 * M_PI); cairo_arc(cr, x + w + 7, q, 3, 0, 2 * M_PI); }
		cairo_set_source_rgba(cr, .6, .55, .45, .0); cairo_fill(cr); break; }
	case 5: { cairo_set_source_rgba(cr, 0, 0, 0, .18); cairo_rectangle(cr, x - 3, y - 2, w + 8, h + 8); cairo_fill(cr); cairo_set_source_rgb(cr, .97, .97, .95); cairo_rectangle(cr, x - 6, y - 6, w + 12, h + 12); cairo_fill(cr); cover_box(cr, s, x, y, w, h); break; }
	case 6: { double cw = w * 1.35, chh = h * 1.3, cx = x - (cw - w) / 2, cy = y - (chh - h) / 2; masked(cr, s, art("cloud_mask"), cx, cy, cw, chh); stretch(cr, art("cloud_border"), cx, cy, cw, chh, 1); break; }
	default: { cover_box(cr, s, x, y, w, h); cairo_set_source_rgba(cr, 1, 1, 1, .85); cairo_set_line_width(cr, 1.5); cairo_rectangle(cr, x + .75, y + .75, w - 1.5, h - 1.5); cairo_stroke(cr);   /* glass: a light edge and a soft sheen */
		cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h); cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, .28); cairo_pattern_add_color_stop_rgba(g, .5, 1, 1, 1, .05); cairo_pattern_add_color_stop_rgba(g, .51, 1, 1, 1, 0); cairo_set_source(cr, g); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); cairo_pattern_destroy(g); }
	}
}
static void page_bg(cairo_t *cr, int style, cairo_surface_t **bgs, int nbg, bool *lightp) {
	const double W = 640, H = 480; cairo_surface_t *bg = nbg > 0 ? bgs[0] : NULL; bool light = false;
	switch (style) {
	case ST_BABYBLUE: case ST_HILLS: case ST_VIDEOWALL: case ST_HIGHLIGHTS: case ST_PERFORMANCE: case ST_SOFTFOCUS: BLACKBG(); break;
	case ST_SCRAP: if (!g_overlay) cover_box(cr, art("scrap_bg"), 0, 0, W, H); light = true; break;
	case ST_REFLECT: if (!g_overlay) cover_box(cr, art("wayhornbg"), 0, 0, W, H); break;
	case ST_SPECIAL: cairo_set_source_rgb(cr, .97, .96, .94); cairo_paint(cr); light = true; break;
	case ST_BABYPINK: light = true; cairo_set_source_rgb(cr, .93, .82, .82); cairo_paint(cr); stretch(cr, art("pink_bg"), 0, 0, W, H, 1); stretch(cr, art("pink_curtains"), 0, 0, W, H, 1); break;
	case ST_PHOTOGRAPHS: case ST_TRAVEL: BGCOVER(nbg > 1 ? bgs[1] : bg); cairo_set_source_rgba(cr, 0, 0, 0, .35); cairo_paint(cr); break;
	default: BGCOVER(bg); cairo_set_source_rgba(cr, 0, 0, 0, .55); cairo_paint(cr); if (style == ST_VINTAGE) { cairo_set_source_rgba(cr, .78, .62, .38, .25); cairo_paint(cr); }
	}
	*lightp = light;
}
static int dvd_style_scenes_body(cairo_t *cr, int style, int btn, cairo_surface_t **bgs, int nbg, const char *scenes_txt, cairo_surface_t **tiles, const char **names, int ntiles,
	bool has_prev, bool has_next, const char *font, bool bold, bool italic, const int fgc[3], struct sty_btn *out);
int dvd_style_scenes(cairo_t *cr, int style, int btn, cairo_surface_t **bgs, int nbg, const char *scenes_txt, cairo_surface_t **tiles, const char **names, int ntiles,
	bool has_prev, bool has_next, const char *font, bool bold, bool italic, const int fgc[3], struct sty_btn *out) {          /* a disc's menu (and its preview) is drawn as it is, never dark */
	ui_dark_disable(true); int r = dvd_style_scenes_body(cr, style, btn, bgs, nbg, scenes_txt, tiles, names, ntiles, has_prev, has_next, font, bold, italic, fgc, out); ui_dark_disable(false); return r;
}
static int dvd_style_scenes_body(cairo_t *cr, int style, int btn, cairo_surface_t **bgs, int nbg, const char *scenes_txt, cairo_surface_t **tiles, const char **names, int ntiles,
	bool has_prev, bool has_next, const char *font, bool bold, bool italic, const int fgc[3], struct sty_btn *out) {
	const double W = 640, H = 480; char f[120], fs[120], ft[120]; int nb = 0; cairo_surface_t *bg = nbg > 0 ? bgs[0] : NULL; bool light = false;
	cairo_save(cr); cairo_rectangle(cr, 0, 0, W, H); cairo_clip(cr);
	page_bg(cr, style, bgs, nbg, &light);
	double tr = light ? .25 : fgc[0] / 255., tg = light ? .2 : fgc[1] / 255., tb = light ? .12 : fgc[2] / 255.; double wr = light ? .22 : .97, wg = light ? .18 : .95, wb = light ? .12 : .88;
	bool serif = style == ST_VINTAGE || style == ST_SPECIAL || style == ST_SCRAP || style == ST_TRAVEL || style == ST_PHOTOGRAPHS || style == ST_COLORCYCLE || style == ST_BANDWIDTH || style == ST_BABYPINK;
	fam(ft, sizeof ft, font, serif ? "Georgia" : "Segoe UI", false, bold, italic, 24); fam(f, sizeof f, font, serif ? "Georgia" : "Segoe UI", false, bold, italic, 16); fam(fs, sizeof fs, font, serif ? "Georgia" : "Segoe UI", false, bold, italic, 12);
	if (style == ST_BABYBLUE) { tr = .15; tg = .3; tb = .75; wr = .2; wg = .35; wb = .8; }
	label(cr, ft, scenes_txt, 40, 22, tr, tg, tb, !light, 1);
	int kind = frame_kind(style, btn); const double tw = 156, th = 117, px = 205, py = 150; bool cloud = kind == 6;
	for (int i = 0; i < ntiles && i < 6; i++) { double x = 62 + (i % 3) * 191 + (cloud ? 8 : 0), y = 78 + (i / 3) * 160; framed(cr, kind, tiles[i], x, y, tw * (cloud ? .85 : 1), th * (cloud ? .85 : 1)); (void)px; (void)py;
		int w2 = ui_text_width(fs, names[i]); if (w2 > tw) w2 = tw; label(cr, fs, names[i], x + (tw - w2) / 2.0, y + th + (cloud ? 30 : 14), wr, wg, wb, !light, 1); nb = add(out, nb, x - 10, y - 10, (int)tw + 20, (int)th + 40, 10 + i); }
	double ny = 420;                                                                                  /* the style's arrow buttons: left, up (menu), right */
	if (has_prev) { stretch(cr, art("nav_left"), 150, ny, 46, 46, 1); nb = add(out, nb, 144, ny - 4, 58, 54, 3); }
	stretch(cr, art("nav_up"), 297, ny, 46, 46, 1); nb = add(out, nb, 291, ny - 4, 58, 54, 4);
	if (has_next) { stretch(cr, art("nav_right"), 444, ny, 46, 46, 1); nb = add(out, nb, 438, ny - 4, 58, 54, 5); }
	cairo_restore(cr); return nb;
}

static int dvd_style_notes_body(cairo_t *cr, int style, cairo_surface_t **bgs, int nbg, const char *notes_txt, const char *body, const char *font, bool bold, bool italic, const int fgc[3], struct sty_btn *out);
int dvd_style_notes(cairo_t *cr, int style, cairo_surface_t **bgs, int nbg, const char *notes_txt, const char *body, const char *font, bool bold, bool italic, const int fgc[3], struct sty_btn *out) {          /* a disc's menu (and its preview) is drawn as it is, never dark */
	ui_dark_disable(true); int r = dvd_style_notes_body(cr, style, bgs, nbg, notes_txt, body, font, bold, italic, fgc, out); ui_dark_disable(false); return r;
}
static int dvd_style_notes_body(cairo_t *cr, int style, cairo_surface_t **bgs, int nbg, const char *notes_txt, const char *body, const char *font, bool bold, bool italic, const int fgc[3], struct sty_btn *out) {
	const double W = 640, H = 480; char ft[120], f[120], fb[120]; bool light = false; cairo_save(cr); cairo_rectangle(cr, 0, 0, W, H); cairo_clip(cr);
	page_bg(cr, style, bgs, nbg, &light);
	bool serif = style == ST_VINTAGE || style == ST_SPECIAL || style == ST_SCRAP || style == ST_TRAVEL || style == ST_PHOTOGRAPHS || style == ST_COLORCYCLE || style == ST_BANDWIDTH || style == ST_BABYPINK;
	fam(ft, sizeof ft, font, serif ? "Georgia" : "Segoe UI", false, bold, italic, 24); fam(f, sizeof f, font, serif ? "Georgia" : "Segoe UI", false, bold, italic, 16); fam(fb, sizeof fb, font, serif ? "Georgia" : "Segoe UI", false, bold, italic, 16);
	double tr = light ? .25 : fgc[0] / 255., tg = light ? .2 : fgc[1] / 255., tb = light ? .12 : fgc[2] / 255.; double wr = light ? .2 : .97, wg = light ? .16 : .96, wb = light ? .1 : .9;
	if (style == ST_BABYBLUE) { tr = .15; tg = .3; tb = .75; wr = .2; wg = .35; wb = .8; }
	double px = 70, py = 80, pw = 500, ph = 300;
	if (style == ST_TRAVEL) { stretch(cr, art("trav_head"), px - 20, py - 14, pw + 40, ph + 40, .95); wr = wg = wb = .25; }
	else if (style == ST_SCRAP || style == ST_SPECIAL) { cairo_set_source_rgba(cr, 1, 1, .95, .55); cairo_rectangle(cr, px, py, pw, ph); cairo_fill(cr); }
	else if (style == ST_BABYPINK) { cairo_set_source_rgba(cr, 1, .97, .97, .6); cairo_rectangle(cr, px, py, pw, ph); cairo_fill(cr); }
	else { cairo_set_source_rgba(cr, 0, 0, 0, style == ST_HILLS || style == ST_BABYBLUE ? .0 : .35); cairo_rectangle(cr, px, py, pw, ph); cairo_fill(cr); }
	label(cr, ft, notes_txt, 40, 22, tr, tg, tb, !light, 1);
	/* the notes text, wrapped to the panel */
	char *cp = strdup(body ? body : ""); double y = py + 18; char *save = NULL;
	for (char *ln = strtok_r(cp, "\n", &save); ln && y < py + ph - 24; ln = strtok_r(NULL, "\n", &save)) {
		char *s = strdup(ln), *line = calloc(strlen(ln) + 2, 1), *sv2 = NULL;
		for (char *wd = strtok_r(s, " ", &sv2); wd; wd = strtok_r(NULL, " ", &sv2)) { char *tryl = line[0] ? g_strdup_printf("%s %s", line, wd) : g_strdup(wd);
			if (line[0] && ui_text_width(f, tryl) > pw - 40) { ui_text(cr, f, line, px + 20, y, pw - 30, 0, wr, wg, wb, 1, !light); y += 24; strcpy(line, wd); } else strcpy(line, tryl); g_free(tryl); }
		if (line[0]) { ui_text(cr, f, line, px + 20, y, pw - 30, 0, wr, wg, wb, 1, !light); y += 24; } y += 6; free(s); free(line); }
	free(cp);
	int nb = 0; double ny = 424; int w2 = ui_text_width(fb, "Menu"); label(cr, fb, "Menu", W / 2 - w2 / 2.0, ny, wr, wg, wb, !light, 1); nb = add(out, nb, W / 2 - w2 / 2.0 - 10, ny - 6, w2 + 20, 30, 4);
	cairo_restore(cr); return nb;
}
