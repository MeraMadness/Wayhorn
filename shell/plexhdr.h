/* build 4029's (Longhorn "Plex") Explorer header, measured in the VM: 56 px of blue, lighter downwards, a round Back and Forward
 * with their names under them (grey when there is nowhere to go, blue, green under the mouse on a teal tile), the folder's name
 * in big white letters, the path under it, the star behind a dotted line. The build keeps these pictures in its browser DLLs, not
 * in the style, so they are drawn here. Shared by Explorer and Personalization. */
#ifndef PLEXHDR_H
#define PLEXHDR_H
#include <cairo.h>
#include <math.h>
#include "ui.h"

#define PLEX_TOP 56
#define PLEX_TX  178                                   /* where the name starts */

/* the style is build 4029's: the only one with the blue Sidebar's picture (tools/msstyles-import.py makes it) */
static inline bool plex_style(void) { return !ui_classic() && !ui_dark() && ui_vstyle_part("sidebar/background", NULL, NULL) != NULL; }

static inline void plex_blue(cairo_t *cr, double x, double y, double w, double h, double full) {
	cairo_surface_t *t = ui_vstyle_part("plex/header", NULL, NULL);      /* a theme made for these builds (Protoplex): its own colours, side to side, a little darker downwards */
	if (t && w > 0) {
		cairo_save(cr); cairo_rectangle(cr, x, y, w, h); cairo_clip(cr); cairo_save(cr); cairo_translate(cr, 0, y); cairo_scale(cr, (x + w) / cairo_image_surface_get_width(t), h);
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE); cairo_set_source_surface(cr, t, 0, 0); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); cairo_paint(cr); cairo_restore(cr);
		cairo_pattern_t *s = cairo_pattern_create_linear(0, y, 0, y + full); cairo_pattern_add_color_stop_rgba(s, 0, 1, 1, 1, 0.10); cairo_pattern_add_color_stop_rgba(s, 0.5, 1, 1, 1, 0); cairo_pattern_add_color_stop_rgba(s, 1, 0, 0, 0, 0.12);
		cairo_set_source(cr, s); cairo_paint(cr); cairo_pattern_destroy(s); cairo_restore(cr); return;
	}
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + full);
	cairo_pattern_add_color_stop_rgb(g, 0, 48 / 255.0, 108 / 255.0, 200 / 255.0);
	cairo_pattern_add_color_stop_rgb(g, 1, 90 / 255.0, 149 / 255.0, 226 / 255.0);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE); cairo_set_source(cr, g); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER); cairo_pattern_destroy(g);
}
static inline void plex_grip(cairo_t *cr, double x) {
	if (ui_vstyle_part("plex/header", NULL, NULL)) cairo_set_source_rgba(cr, 0, 0, 0, 0.4); else cairo_set_source_rgb(cr, 32 / 255.0, 84 / 255.0, 150 / 255.0);
	for (int y = 5; y < 54; y += 3) cairo_rectangle(cr, x, y, 2, 1.5);
	cairo_fill(cr);
}
static inline struct rect plex_btn(int fwd) { return (struct rect){ fwd ? 96 : 12, 2, 80, 52 }; }
/* state: 0 nowhere to go, 1 can, 2 under the mouse, 3 held down */
static inline void plex_travel(cairo_t *cr, int fwd, int state) {
	struct rect r = plex_btn(fwd); double cx = fwd ? 129 : 46, cy = 20;
	if (state >= 2) {
		cairo_pattern_t *g = cairo_pattern_create_linear(0, r.y, 0, r.y + r.h); double d = state == 3 ? 0.82 : 1;
		cairo_pattern_add_color_stop_rgb(g, 0, 0.13 * d, 0.45 * d, 0.66 * d); cairo_pattern_add_color_stop_rgb(g, 0.6, 0.17 * d, 0.52 * d, 0.72 * d); cairo_pattern_add_color_stop_rgb(g, 1, 0.42 * d, 0.75 * d, 0.82 * d);
		cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1); cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
		cairo_set_source_rgb(cr, 0.13, 0.33, 0.6); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	static const double top[3][3] = { { 0.66, 0.66, 0.66 }, { 0.45, 0.70, 1.0 }, { 0.33, 0.76, 0.22 } }, bot[3][3] = { { 0.38, 0.38, 0.38 }, { 0.13, 0.35, 0.86 }, { 0.04, 0.47, 0.02 } };
	int k = state >= 2 ? 2 : state;
	cairo_pattern_t *g = cairo_pattern_create_linear(0, cy - 11, 0, cy + 11);
	cairo_pattern_add_color_stop_rgb(g, 0, top[k][0], top[k][1], top[k][2]); cairo_pattern_add_color_stop_rgb(g, 1, bot[k][0], bot[k][1], bot[k][2]);
	cairo_new_path(cr); cairo_arc(cr, cx, cy, 10.8, 0, 2 * M_PI); cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgba(cr, bot[k][0] * 0.6, bot[k][1] * 0.6, bot[k][2] * 0.6, 0.8); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	double s = fwd ? 1 : -1;
	cairo_save(cr); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER); cairo_set_line_width(cr, 2.6); cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_move_to(cr, cx - 5.5 * s, cy); cairo_line_to(cr, cx + 5 * s, cy); cairo_move_to(cr, cx + 0.5 * s, cy - 5.5); cairo_line_to(cr, cx + 6 * s, cy); cairo_line_to(cr, cx + 0.5 * s, cy + 5.5); cairo_stroke(cr); cairo_restore(cr);
	const char *l = fwd ? "Forward" : "Back"; int tw = ui_text_width("Tahoma 8", l);
	if (state) ui_text(cr, "Tahoma 8", l, cx - tw / 2.0, 33, tw + 8, 0, 1, 1, 1, 1, false);
	else ui_text(cr, "Tahoma 8", l, cx - tw / 2.0, 33, tw + 8, 0, 172 / 255.0, 200 / 255.0, 240 / 255.0, 1, false);
}
static inline void plex_star(cairo_t *cr, double cx, double cy, bool hot) {
	cairo_new_path(cr);
	for (int i = 0; i < 10; i++) { double a = -M_PI / 2 + i * M_PI / 5, r = i & 1 ? 4.6 : 11.5; cairo_line_to(cr, cx + cos(a) * r, cy + sin(a) * r); }
	cairo_close_path(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, cy - 11, 0, cy + 11);
	cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, hot ? 0.85 : 0.62, hot ? 0.93 : 0.78, 1);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	if (ui_vstyle_part("plex/header", NULL, NULL)) cairo_set_source_rgba(cr, 0, 0, 0, 0.5); else cairo_set_source_rgb(cr, 0.10, 0.25, 0.62);
	cairo_set_line_width(cr, 1); cairo_stroke(cr);
}
#endif
