/* The dark mode (ui_dark()) for pages drawn for white: the light, pale colours they set (white, the greys, the pale blues
 * of the bars) become dark ones of the same tint; bright colours, dark ones, images and text (lightened apart, by
 * ui_dark_text) pass unchanged, and nothing changes in the light or the classic schemes. darken_pale_on.h turns every
 * cairo colour call after it into these; darken_pale_off.h ends it. */
#ifndef WH_DARKEN_H
#define WH_DARKEN_H
#include <cairo.h>
#include <math.h>
#include "ui.h"
static inline void dk_pale(double *r, double *g, double *b) {
	if (!ui_dark()) return;
	double l = 0.2126 * *r + 0.7152 * *g + 0.0722 * *b, mx = fmax(*r, fmax(*g, *b)), mn = fmin(*r, fmin(*g, *b));
	if (l > 0.6 && mx - mn < 0.25) ui_dark_bg_rgb(r, g, b);
}
static inline void dkp_src_rgb(cairo_t *cr, double r, double g, double b) { dk_pale(&r, &g, &b); cairo_set_source_rgb(cr, r, g, b); }
static inline void dkp_src_rgba(cairo_t *cr, double r, double g, double b, double a) { dk_pale(&r, &g, &b); cairo_set_source_rgba(cr, r, g, b, a); }
static inline void dkp_stop_rgb(cairo_pattern_t *p, double o, double r, double g, double b) { dk_pale(&r, &g, &b); cairo_pattern_add_color_stop_rgb(p, o, r, g, b); }
static inline void dkp_stop_rgba(cairo_pattern_t *p, double o, double r, double g, double b, double a) { dk_pale(&r, &g, &b); cairo_pattern_add_color_stop_rgba(p, o, r, g, b, a); }
/* a text colour for pango drawn by hand (ui_text does it alone): light on the dark page, and never darkened again */
static inline void dk_text_src(cairo_t *cr, double r, double g, double b) { if (ui_dark()) ui_dark_rgb(&r, &g, &b); cairo_set_source_rgb(cr, r, g, b); }
/* a page's white, or the dark page */
static inline void dk_page(cairo_t *cr) { if (ui_dark()) cairo_set_source_rgb(cr, 25 / 255.0, 25 / 255.0, 27 / 255.0); else cairo_set_source_rgb(cr, 1, 1, 1); }
#endif
