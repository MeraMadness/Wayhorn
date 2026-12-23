/* Drawing an add-on gadget: see gplugdraw.h. Moved out of shell/sidebar.c, unchanged, so the Gadget Maker draws the same. */
#define _GNU_SOURCE
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui.h"
#include "gplugdraw.h"

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}
static void dark_panel(cairo_t *cr, double x, double y, double w, double h, double radius) {
	rounded(cr, x, y, w, h, radius);
	cairo_pattern_t *p = cairo_pattern_create_linear(0, y, 0, y + h);
	cairo_pattern_add_color_stop_rgba(p, 0, 0.26, 0.28, 0.26, 0.80); cairo_pattern_add_color_stop_rgba(p, 1, 0.15, 0.16, 0.15, 0.82);
	cairo_set_source(cr, p); cairo_fill_preserve(cr); cairo_pattern_destroy(p);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.38); cairo_set_line_width(cr, 1); cairo_stroke(cr);
}
static void meter_bar(cairo_t *cr, double x, double y, double w, double h, double frac, double r, double g, double b) {
	rounded(cr, x, y, w, h, h / 2); cairo_set_source_rgba(cr, 0.05, 0.06, 0.05, 0.85); cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 1, 1, 1, 0.55); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	if (frac < 0) frac = 0; if (frac > 1) frac = 1;
	double fw = (w - 4) * frac; if (fw < 1) return;
	rounded(cr, x + 2, y + 2, fw, h - 4, (h - 4) / 2);
	cairo_pattern_t *p = cairo_pattern_create_linear(0, y + 2, 0, y + h - 2);
	cairo_pattern_add_color_stop_rgb(p, 0, r * 0.55 + 0.45, g * 0.55 + 0.45, b * 0.55 + 0.45); cairo_pattern_add_color_stop_rgb(p, 0.5, r, g, b); cairo_pattern_add_color_stop_rgb(p, 1, r * 0.6, g * 0.6, b * 0.6);
	cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
}

static bool hex_col(const char *h, double *r, double *g, double *b, double *a) {
	if (*h == '#') h++;
	unsigned v; int n = (int)strlen(h); if ((n != 6 && n != 8) || sscanf(h, "%x", &v) != 1) return false;
	if (n == 6) v = v << 8 | 0xff;
	*r = ((v >> 24) & 255) / 255.0; *g = ((v >> 16) & 255) / 255.0; *b = ((v >> 8) & 255) / 255.0; *a = (v & 255) / 255.0; return true;
}
void gplug_render(cairo_t *cr, const char *out, const char *dir, int panel, double x, double y, double w, double h) {
	if (panel == 0) dark_panel(cr, x, y, w, h, 5);
	else if (panel == 1) { rounded(cr, x, y, w, h, 5); cairo_set_source_rgba(cr, 1, 1, 1, 0.22); cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 1, 1, 1, 0.5); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
	if (!out) { ui_text(cr, ui_font, "Loading...", x, y + h / 2.0 - 8, w, 1, 1, 1, 1, 0.8, true); return; }
	cairo_save(cr); cairo_rectangle(cr, x, y, w, h); cairo_clip(cr);
	char *copy = strdup(out), *save = NULL;
	for (char *ln = strtok_r(copy, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
		char *f[10]; int nf = 0; char *sv2 = NULL;
		if (*ln == '#') continue;
		for (char *t = ln; nf < 9; ) { char *bar = strchr(t, '|'); if (!bar || (!strncmp(ln, "text", 4) && nf == 8)) { f[nf++] = t; break; } *bar = 0; f[nf++] = t; t = bar + 1; }
		(void)sv2;
		double cr_, cg, cb, ca;
		if (!strcmp(f[0], "text") && nf >= 9) {
			double tx = atof(f[1]), ty = atof(f[2]), tw = atof(f[3]); int al = f[4][0] == 'c' ? 1 : f[4][0] == 'r' ? 2 : 0; int sz = atoi(f[5]); if (sz < 6 || sz > 40) sz = 9;
			char font[96], base[80]; snprintf(base, sizeof base, "%s", atoi(f[6]) ? ui_font_bold : ui_font); char *sp = strrchr(base, ' '); if (sp) *sp = 0; snprintf(font, sizeof font, "%s %d", base, sz);
			if (!hex_col(f[7], &cr_, &cg, &cb, &ca)) { cr_ = cg = cb = ca = 1; }
			ui_text(cr, font, f[8], x + tx, y + ty, tw, al, cr_, cg, cb, ca, atoi(f[6]) != 0);
		} else if (!strcmp(f[0], "bar") && nf >= 7) {
			if (!hex_col(f[6], &cr_, &cg, &cb, &ca)) { cr_ = 0.35; cg = 0.85; cb = 0.25; }
			meter_bar(cr, x + atof(f[1]), y + atof(f[2]), atof(f[3]), atof(f[4]) < 6 ? 6 : atof(f[4]), atof(f[5]), cr_, cg, cb);
		} else if (!strcmp(f[0], "rect") && nf >= 6) {
			if (!hex_col(f[5], &cr_, &cg, &cb, &ca)) continue;
			rounded(cr, x + atof(f[1]), y + atof(f[2]), atof(f[3]), atof(f[4]), nf >= 7 ? atof(f[6]) : 0); cairo_set_source_rgba(cr, cr_, cg, cb, ca); cairo_fill(cr);
		} else if (!strcmp(f[0], "image") && nf >= 6 && !strstr(f[5], "..")) {
			static struct { char path[700]; cairo_surface_t *s; } ic[24]; static int nic; cairo_surface_t *im = NULL;
			char pp[700]; snprintf(pp, sizeof pp, "%s/%s", dir, f[5]);
			for (int i = 0; i < nic; i++) if (!strcmp(ic[i].path, pp)) im = ic[i].s;
			if (!im) { im = cairo_image_surface_create_from_png(pp); if (cairo_surface_status(im) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(im); im = NULL; } if (nic < 24) { snprintf(ic[nic].path, sizeof ic[nic].path, "%s", pp); ic[nic++].s = im; } }
			if (im) { double iw = cairo_image_surface_get_width(im), ih = cairo_image_surface_get_height(im), dw = atof(f[3]), dh = atof(f[4]); cairo_save(cr); cairo_translate(cr, x + atof(f[1]), y + atof(f[2])); cairo_scale(cr, dw > 0 ? dw / iw : 1, dh > 0 ? dh / ih : 1); cairo_set_source_surface(cr, im, 0, 0); cairo_paint(cr); cairo_restore(cr); }
		}
	}
	free(copy);
	cairo_restore(cr);
}

