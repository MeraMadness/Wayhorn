/* The screen savers, as pure drawing functions of time: the same code draws the full-screen saver (wayhorn-screensaver)
 * and the little preview monitor in Screen Saver Settings. Nothing keeps state between frames except the photo cache,
 * so a saver can be drawn at any size and at any moment. */
#define _GNU_SOURCE
#include <dirent.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "frutiger.h"
#include "savers.h"
#include "ui.h"

const struct saver_info savers[] = {
	{ "none", "(None)" }, { "blank", "Blank" }, { "bubbles", "Bubbles" }, { "mystify", "Mystify" },
	{ "photos", "Photos" }, { "ribbons", "Ribbons" }, { "logo", "Windows Logo" }, { "frutiger", "Frutiger Aero" },
};
const int n_savers = (int)(sizeof savers / sizeof *savers);

static double frac(double x) { return x - floor(x); }
static double hash(double n) { return frac(sin(n * 127.1 + 311.7) * 43758.5453); }
static void hue(double h, double *r, double *g, double *b) {
	h = frac(h) * 6;
	double f = h - (int)h, q = 1 - f;
	switch ((int)h % 6) { case 0: *r = 1; *g = f; *b = 0; break; case 1: *r = q; *g = 1; *b = 0; break; case 2: *r = 0; *g = 1; *b = f; break;
	case 3: *r = 0; *g = q; *b = 1; break; case 4: *r = f; *g = 0; *b = 1; break; default: *r = 1; *g = 0; *b = q; }
}
/* a point that bounces inside [0,1] at a steady speed */
static double bounce(double phase) { double x = frac(phase / 2) * 2; return x < 1 ? x : 2 - x; }

/* Bubbles (Vista's, measured on the VM): about a dozen see-through soap bubbles of one size drifting over the desktop, each with a thin
 * coloured rim, a faint glow on the side away from the light and a small white highlight at the upper left */
static void bubbles(cairo_t *cr, int w, int h, double t) {
	cairo_set_source_rgba(cr, 0, 0, 0, 1.0 / 255); cairo_paint(cr);        /* practically clear: the desktop shows through, but the surface still counts as covered */
	double m = fmin(w, h);
	for (int i = 0; i < 12; i++) {
		double rad = m * (0.068 + 0.016 * hash(i * 3.1));
		double vx = 0.035 + 0.03 * hash(i * 7.3), vy = 0.03 + 0.03 * hash(i * 5.3);          /* screens per minute-ish, one direction each */
		double x = rad + bounce(hash(i * 1.7) * 2 + t * vx * (hash(i * 2.9) < 0.5 ? -1 : 1)) * (w - 2 * rad);
		double y = rad + bounce(hash(i * 5.9) * 2 + t * vy * (hash(i * 4.1) < 0.5 ? -1 : 1)) * (h - 2 * rad);
		double r, g, b; hue(hash(i * 11.3), &r, &g, &b);
		r = r * 0.55 + 0.45; g = g * 0.55 + 0.45; b = b * 0.55 + 0.45;       /* pastel */
		/* the faint body: clear in the middle, a little tint toward the edge */
		cairo_pattern_t *p = cairo_pattern_create_radial(x, y, rad * 0.7, x, y, rad);
		cairo_pattern_add_color_stop_rgba(p, 0, r, g, b, 0.0);
		cairo_pattern_add_color_stop_rgba(p, 1, r, g, b, 0.22);
		cairo_arc(cr, x, y, rad, 0, 2 * M_PI); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
		/* the glow on the lower right, inside the rim */
		cairo_save(cr); cairo_arc(cr, x, y, rad - 1, 0, 2 * M_PI); cairo_clip(cr);
		p = cairo_pattern_create_radial(x + rad * 0.55, y + rad * 0.55, rad * 0.1, x + rad * 0.55, y + rad * 0.55, rad * 0.9);
		cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 0.30); cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, 0);
		cairo_set_source(cr, p); cairo_paint(cr); cairo_pattern_destroy(p); cairo_restore(cr);
		/* the rim */
		cairo_set_line_width(cr, fmax(2.0, m / 400.0)); cairo_arc(cr, x, y, rad, 0, 2 * M_PI);
		cairo_set_source_rgba(cr, r, g, b, 0.85); cairo_stroke(cr);
		/* the highlight */
		cairo_save(cr); cairo_translate(cr, x - rad * 0.5, y - rad * 0.62); cairo_rotate(cr, -0.7); cairo_scale(cr, rad * 0.17, rad * 0.075);
		cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI); cairo_restore(cr); cairo_set_source_rgba(cr, 1, 1, 1, 0.92); cairo_fill(cr);
	}
}

/* Mystify (Vista's): two four-cornered shapes bouncing around a black screen, each leaving a long fan of thin lines behind it that
 * fades out; the colour of each shape drifts slowly */
static void mystify(cairo_t *cr, int w, int h, double t) {
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr);
	cairo_set_line_width(cr, 1.2);
	for (int poly = 0; poly < 2; poly++)
		for (int trail = 39; trail >= 0; trail--) {
			double tt = t - trail * 0.11;
			double r, g, b; hue(tt * 0.02 + poly * 0.45 + 0.08, &r, &g, &b);
			double fade = 1.0 - trail / 40.0;
			cairo_set_source_rgba(cr, r, g, b, 0.15 + 0.85 * fade * fade);
			for (int k = 0; k < 4; k++) {
				double x = bounce(0.022 * tt * (0.7 + hash(poly * 9 + k)) + hash(poly * 4 + k * 1.3)) * w;
				double y = bounce(0.027 * tt * (0.7 + hash(poly * 7 + k + 3)) + hash(poly * 6 + k * 2.1)) * h;
				if (k == 0) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y);
			}
			cairo_close_path(cr);
			cairo_stroke(cr);
		}
}

/* Ribbons (Vista's): a handful of thick glowing ribbons, each a head sweeping a smooth curve with a long tail that thins and fades;
 * white and grey ones are translucent, the coloured ones saturated */
static void ribbons(cairo_t *cr, int w, int h, double t) {
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr);
	static const double col[7][4] = { {1, 1, 1, 0.8}, {1, 0, 0.85, 0.95}, {1, 0.9, 0.1, 0.8}, {0.35, 1, 0.95, 0.9}, {0.75, 0.3, 1, 0.8}, {0.6, 0.8, 1, 0.9}, {0.8, 0.8, 0.8, 0.5} };
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	for (int k = 0; k < 7; k++) {
		double f1 = 0.45 + 0.35 * hash(k * 2.3), f2 = 0.5 + 0.35 * hash(k * 3.7), ph = hash(k * 9.1) * 100;
		double wmax = h * (0.014 + 0.018 * hash(k * 6.7));
		for (int pass = 0; pass < 4; pass++) {                         /* wide faint passes for the glow, then the body; each drawn solid and laid on at once, so no beads */
			cairo_push_group(cr);
			for (int i = 0; i < 60; i++) {
				double tt0 = t + ph - i * 0.04, tt1 = t + ph - (i + 1) * 0.04;
				double x0 = w * (0.5 + 0.5 * (0.8 * sin(tt0 * f1) + 0.35 * sin(tt0 * f1 * 2.3 + k))), y0 = h * (0.5 + 0.5 * (0.8 * sin(tt0 * f2 + 1.1 * k) + 0.35 * sin(tt0 * f2 * 1.9)));
				double x1 = w * (0.5 + 0.5 * (0.8 * sin(tt1 * f1) + 0.35 * sin(tt1 * f1 * 2.3 + k))), y1 = h * (0.5 + 0.5 * (0.8 * sin(tt1 * f2 + 1.1 * k) + 0.35 * sin(tt1 * f2 * 1.9)));
				double u = i / 60.0, taper = pow(sin(M_PI * (0.08 + 0.92 * (1 - u)) ), 0.6);
				double twist = 0.5 + 0.5 * fabs(sin(tt0 * 0.8 + k));
				cairo_set_line_width(cr, wmax * (0.2 + 0.8 * taper) * (0.4 + 0.9 * twist) * (pass == 0 ? 3.2 : pass == 1 ? 2.0 : pass == 2 ? 1.4 : 1.0));
				cairo_set_source_rgb(cr, col[k][0], col[k][1], col[k][2]);
				cairo_move_to(cr, x0, y0); cairo_line_to(cr, x1, y1); cairo_stroke(cr);
			}
			cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, col[k][3] * (pass == 0 ? 0.07 : pass == 1 ? 0.12 : pass == 2 ? 0.25 : 1.0));
		}
	}
}

/* ---- Photos: the Vista wallpapers (or your Pictures), cross-fading ---- */
static struct { char *path[60]; int n; bool scanned; cairo_surface_t *img[2]; int idx[2]; int cw, ch; } P;

static cairo_surface_t *load(const char *path, int w, int h) {
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(path, w, h, TRUE, NULL);
	if (!pb) return NULL;
	int pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, pw, ph);
	uint32_t *dst = (uint32_t *)cairo_image_surface_get_data(s);
	int ds = cairo_image_surface_get_stride(s) / 4;
	const guchar *src = gdk_pixbuf_get_pixels(pb);
	for (int y = 0; y < ph; y++)
		for (int x = 0; x < pw; x++) { const guchar *p = src + (size_t)y * rs + (size_t)x * n; dst[y * ds + x] = 0xff000000u | p[0] << 16 | p[1] << 8 | p[2]; }
	cairo_surface_mark_dirty(s);
	g_object_unref(pb);
	return s;
}

static void scan(void) {
	P.scanned = true;
	char dir[700];
	snprintf(dir, sizeof dir, "%s/wallpapers", ui_assets_dir());
	DIR *d = opendir(dir);
	if (!d) { const char *home = getenv("HOME"); snprintf(dir, sizeof dir, "%s/Pictures", home ? home : "."); d = opendir(dir); }
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d)) && P.n < 60) {
		size_t l = strlen(e->d_name);
		if (l > 4 && (!strcasecmp(e->d_name + l - 4, ".jpg") || !strcasecmp(e->d_name + l - 4, ".png"))) {
			char p[900]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name); P.path[P.n++] = strdup(p);
		}
	}
	closedir(d);
}

static void photos(cairo_t *cr, int w, int h, double t) {
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr);
	if (!P.scanned) scan();
	if (!P.n) return;
	const double hold = 5.0, fade = 1.5;
	int step = (int)(t / hold);
	double into = t - step * hold, a = into > hold - fade ? (into - (hold - fade)) / fade : 0;   /* fading into the next one */
	for (int k = 0; k < 2; k++) {
		int want = (step + k) % P.n;
		if (P.idx[k] != want + 1 || P.cw != w) {
			if (P.img[k]) cairo_surface_destroy(P.img[k]);
			P.img[k] = load(P.path[want], w, h);
			P.idx[k] = want + 1;
			if (k == 1) P.cw = w;
		}
	}
	for (int k = 0; k < 2; k++) {
		if (!P.img[k]) continue;
		double iw = cairo_image_surface_get_width(P.img[k]), ih = cairo_image_surface_get_height(P.img[k]);
		double zoom = 1.0 + 0.04 * ((step + k) * hold + (k ? 0 : into)) / hold * 0;   /* kept still: a steady picture */
		cairo_save(cr);
		cairo_translate(cr, (w - iw * zoom) / 2, (h - ih * zoom) / 2);
		cairo_scale(cr, zoom, zoom);
		cairo_set_source_surface(cr, P.img[k], 0, 0);
		cairo_paint_with_alpha(cr, k == 0 ? 1.0 - a : a);
		cairo_restore(cr);
	}
}

/* Windows Logo (Vista's logon.scr, measured on the VM): a black screen where the "Windows Vista" flag fades in somewhere, stays a few seconds and fades
 * out, while the light-streak flare from logon.scr (45 frames) plays at other spots; both at their own size, never scaled */
static cairo_surface_t *saver_png(const char *name) {
	char p[800]; snprintf(p, sizeof p, "%s/saver/%s", ui_assets_dir(), name);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
	return s;
}
static void logo(cairo_t *cr, int w, int h, double t) {
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr);
	static cairo_surface_t *lg, *fl; static bool tried;
	if (!tried) { tried = true; lg = saver_png("logo.png"); fl = saver_png("flare.png"); }
	if (lg) {                                                         /* a 7 s round: 1 s in, 5 s still, 1 s out */
		double lw = cairo_image_surface_get_width(lg), lh = cairo_image_surface_get_height(lg), cyc = 7.0;
		int n = (int)(t / cyc); double u = t - n * cyc, a = u < 1 ? u : u > 6 ? 7 - u : 1;
		double x = floor(hash(n * 3.3 + 1) * (w - lw)), y = floor(hash(n * 5.7 + 2) * (h - lh));
		cairo_set_source_surface(cr, lg, x, y); cairo_paint_with_alpha(cr, a);
	}
	if (fl) {                                                         /* the streak: 45 frames over 3 s, a new place every 4.5 s */
		double fw = cairo_image_surface_get_width(fl) / 45.0, fh = cairo_image_surface_get_height(fl), cyc = 4.5, off = 1.7;
		int n = (int)((t + off) / cyc); double u = t + off - n * cyc; int fr = (int)(u / 3.0 * 45);
		if (fr >= 0 && fr < 45) {
			double x = floor(hash(n * 7.1 + 5) * (w - fw)), y = floor(hash(n * 2.9 + 9) * (h - fh));
			cairo_save(cr); cairo_rectangle(cr, x, y, fw, fh); cairo_clip(cr);
			cairo_set_operator(cr, CAIRO_OPERATOR_ADD); cairo_set_source_surface(cr, fl, x - fr * fw, y); cairo_paint(cr); cairo_restore(cr);
		}
	}
}

/* Frutiger Aero: the four landscapes (frutiger.h), 45 seconds each, one fading into the next. What stands still is drawn once for
 * each size and kept: two landscapes for a screen, and those of the little preview or of a second monitor. */
static cairo_surface_t *frutiger_back(int w, int h, int v) {
	static struct { cairo_surface_t *s; int w, h, v; unsigned used; } c[6]; static unsigned now; int old = 0;
	for (int i = 0; i < 6; i++) { if (c[i].s && c[i].w == w && c[i].h == h && c[i].v == v) { c[i].used = ++now; return c[i].s; } if (c[i].used < c[old].used) old = i; }
	if (c[old].s) cairo_surface_destroy(c[old].s);
	c[old].s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h); c[old].w = w; c[old].h = h; c[old].v = v; c[old].used = ++now;
	cairo_t *k = cairo_create(c[old].s); fr_back(k, w, h, v); cairo_destroy(k);
	return c[old].s;
}
static void frutiger(cairo_t *cr, int w, int h, double t) {
	const double hold = 45, fade = 2.5; int n = (int)(t / hold); double into = t - n * hold, a = into > hold - fade ? (into - hold + fade) / fade : 0;
	cairo_save(cr); cairo_rectangle(cr, 0, 0, w, h); cairo_clip(cr);
	cairo_set_source_surface(cr, frutiger_back(w, h, n % FR_N), 0, 0); cairo_paint(cr); fr_front(cr, w, h, t, n % FR_N);
	if (a > 0) { cairo_push_group(cr); cairo_set_source_surface(cr, frutiger_back(w, h, (n + 1) % FR_N), 0, 0); cairo_paint(cr); fr_front(cr, w, h, t, (n + 1) % FR_N); cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, a); }
	cairo_restore(cr);
}

void saver_draw(const char *name, cairo_t *cr, int w, int h, double t) {
	if (!strcmp(name, "bubbles")) bubbles(cr, w, h, t);
	else if (!strcmp(name, "mystify")) mystify(cr, w, h, t);
	else if (!strcmp(name, "ribbons")) ribbons(cr, w, h, t);
	else if (!strcmp(name, "photos")) photos(cr, w, h, t);
	else if (!strcmp(name, "logo")) logo(cr, w, h, t);
	else if (!strcmp(name, "frutiger")) frutiger(cr, w, h, t);
	else { cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr); }
}
