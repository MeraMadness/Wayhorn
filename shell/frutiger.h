/* The Frutiger Aero landscapes, drawn from nothing with cairo (no pictures, nothing of Microsoft's): Meadow, Lagoon, Aurora and
 * Morning dew. fr_back is what stands still, fr_front what moves with the time t. tools/frutiger-gen.c makes the wallpapers of
 * them while Wayhorn is built, shell/savers.c the "Frutiger Aero" screen saver. Sizes are in heights of the picture. */
#ifndef WAYHORN_FRUTIGER_H
#define WAYHORN_FRUTIGER_H
#include <cairo.h>
#include <math.h>
#include <stdbool.h>

enum { FR_MEADOW, FR_LAGOON, FR_AURORA, FR_DEW, FR_N };
static const char *const fr_name[FR_N] = { "meadow", "lagoon", "aurora", "dew" };

static double fr_hash(double n) { double x = sin(n * 127.1 + 311.7) * 43758.5453; return x - floor(x); }
static double fr_mix(double a, double b, double k) { return a + (b - a) * k; }

static void fr_glow(cairo_t *cr, double x, double y, double r, double R, double G, double B, double a) {
	cairo_pattern_t *p = cairo_pattern_create_radial(x, y, 0, x, y, r);
	cairo_pattern_add_color_stop_rgba(p, 0, R, G, B, a); cairo_pattern_add_color_stop_rgba(p, 0.45, R, G, B, a * 0.38); cairo_pattern_add_color_stop_rgba(p, 1, R, G, B, 0);
	cairo_new_path(cr); cairo_arc(cr, x, y, r, 0, 2 * M_PI); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
}
static void fr_oval(cairo_t *cr, double x, double y, double rx, double ry, double rot) {
	cairo_save(cr); cairo_translate(cr, x, y); cairo_rotate(cr, rot); cairo_scale(cr, rx, ry); cairo_new_path(cr); cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI); cairo_restore(cr);
}
static void fr_bubble(cairo_t *cr, double x, double y, double r, double a) {
	cairo_pattern_t *p = cairo_pattern_create_radial(x - r * 0.15, y - r * 0.15, r * 0.55, x, y, r);
	cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 0.03 * a); cairo_pattern_add_color_stop_rgba(p, 0.80, 0.85, 0.97, 1, 0.22 * a); cairo_pattern_add_color_stop_rgba(p, 0.97, 1, 1, 1, 0.80 * a); cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, 0.30 * a);
	cairo_new_path(cr); cairo_arc(cr, x, y, r, 0, 2 * M_PI); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
	cairo_save(cr); cairo_arc(cr, x, y, r * 0.95, 0, 2 * M_PI); cairo_clip(cr);
	fr_glow(cr, x + r * 0.45, y + r * 0.55, r * 0.75, 1, 0.80, 0.95, 0.30 * a); fr_glow(cr, x - r * 0.55, y + r * 0.35, r * 0.6, 0.65, 1, 0.85, 0.25 * a); cairo_restore(cr);
	fr_oval(cr, x - r * 0.40, y - r * 0.50, r * 0.30, r * 0.15, -0.75); cairo_set_source_rgba(cr, 1, 1, 1, 0.90 * a); cairo_fill(cr);
	fr_oval(cr, x + r * 0.48, y + r * 0.58, r * 0.13, r * 0.06, -0.75); cairo_set_source_rgba(cr, 1, 1, 1, 0.65 * a); cairo_fill(cr);
}
/* a sweep of light over the whole width, thin where it twists */
static void fr_ribbon(cairo_t *cr, double w, double h, double y, double amp, double ph, double thick, double r, double g, double b, double a) {
	enum { N = 48 }; double ty[N + 1], by[N + 1];
	for (int i = 0; i <= N; i++) { double u = (double)i / N; ty[i] = h * (y + amp * sin(u * 4.2 + ph) + amp * 0.4 * sin(u * 8.3 - ph * 0.7)); by[i] = ty[i] + h * thick * sin(u * 5.1 + ph * 1.3 + 0.6); }
	cairo_pattern_t *p = cairo_pattern_create_linear(0, 0, w, 0);
	cairo_pattern_add_color_stop_rgba(p, 0, r, g, b, a * 0.15); cairo_pattern_add_color_stop_rgba(p, 0.35, r, g, b, a); cairo_pattern_add_color_stop_rgba(p, 0.7, r, g, b, a * 0.55); cairo_pattern_add_color_stop_rgba(p, 1, r, g, b, a * 0.1);
	cairo_new_path(cr); for (int i = 0; i <= N; i++) cairo_line_to(cr, w * i / N, ty[i]); for (int i = N; i >= 0; i--) cairo_line_to(cr, w * i / N, by[i]);
	cairo_close_path(cr); cairo_set_source(cr, p); cairo_fill(cr);
	for (int i = 0; i <= N; i++) cairo_line_to(cr, w * i / N, ty[i]);
	cairo_set_line_width(cr, fmax(0.6, h * 0.0016)); cairo_stroke(cr); cairo_pattern_destroy(p);
}
static double fr_hill(int k, double u) {                            /* the crest of hill k at u heights from the left */
	static const double y[4] = { 0.665, 0.71, 0.77, 0.86 }, a[4] = { 0.030, 0.045, 0.055, 0.045 }, f[4] = { 2.3, 1.7, 1.45, 1.2 }, o[4] = { 0.4, 2.2, 4.4, 0.9 };
	return y[k] + a[k] * sin(u * f[k] + o[k]) + a[k] * 0.35 * sin(u * f[k] * 2.7 + o[k] * 3);
}
static void fr_hills(cairo_t *cr, double w, double h, const double lit[3], const double deep[3], const double haze[3], double hz) {
	for (int k = 0; k < 4; k++) {
		double z = hz * (3 - k) / 3.0, top = h, L[3], D[3];
		for (int c = 0; c < 3; c++) { L[c] = fr_mix(lit[c], haze[c], z); D[c] = fr_mix(deep[c], haze[c], z * 0.8); }
		cairo_new_path(cr); cairo_move_to(cr, 0, h);
		for (int i = 0; i <= 96; i++) { double y = h * fr_hill(k, w / h * i / 96); top = fmin(top, y); cairo_line_to(cr, w * i / 96, y); }
		cairo_line_to(cr, w, h); cairo_close_path(cr);
		cairo_pattern_t *p = cairo_pattern_create_linear(0, top, 0, top + h * 0.30);
		cairo_pattern_add_color_stop_rgb(p, 0, L[0], L[1], L[2]); cairo_pattern_add_color_stop_rgb(p, 1, D[0], D[1], D[2]); cairo_set_source(cr, p); cairo_fill_preserve(cr); cairo_pattern_destroy(p);
		cairo_save(cr); cairo_clip(cr);                               /* the light on the crest */
		for (int i = 0; i <= 96; i++) cairo_line_to(cr, w * i / 96, h * fr_hill(k, w / h * i / 96));
		cairo_set_source_rgba(cr, 1, 1, 0.85, 0.10); for (int s = 4; s > 0; s--) { cairo_set_line_width(cr, h * 0.008 * s); cairo_stroke_preserve(cr); }
		cairo_new_path(cr); cairo_restore(cr);
	}
}
static void fr_grass(cairo_t *cr, double w, double h, const double lit[3], const double deep[3]) {
	int n = (int)(330 * w / h);
	for (int i = 0; i < n; i++) {
		double z = (double)i / n, x = fr_hash(i * 1.31) * w, len = h * (0.05 + 0.11 * fr_hash(i * 2.77)) * (0.6 + 0.5 * z), lean = (fr_hash(i * 3.9) - 0.42) * len * 0.9, wd = h * (0.0022 + 0.0028 * fr_hash(i * 4.3)) * (0.6 + 0.6 * z), y = h * 1.01, q = fr_hash(i * 6.1);
		cairo_new_path(cr); cairo_move_to(cr, x - wd, y); cairo_curve_to(cr, x - wd, y - len * 0.5, x + lean * 0.4, y - len * 0.8, x + lean, y - len); cairo_curve_to(cr, x + lean * 0.4 + wd, y - len * 0.75, x + wd, y - len * 0.45, x + wd, y); cairo_close_path(cr);
		cairo_pattern_t *p = cairo_pattern_create_linear(0, y, 0, y - len);
		cairo_pattern_add_color_stop_rgb(p, 0, deep[0] * 0.7, deep[1] * 0.75, deep[2] * 0.7); cairo_pattern_add_color_stop_rgb(p, 1, fr_mix(deep[0], fmin(1, lit[0] * 1.15), 0.3 + 0.7 * q), fr_mix(deep[1], fmin(1, lit[1] * 1.08), 0.3 + 0.7 * q), fr_mix(deep[2], lit[2], 0.3 + 0.7 * q));
		cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
	}
}
static void fr_cloud(cairo_t *cr, double x, double y, double s, double seed, double a) {
	cairo_push_group(cr);                                           /* many small puffs on a flat bottom, a blue shade underneath */
	for (int i = 0; i < 70; i++) {
		double u = fr_hash(seed + i * 1.7) * 2 - 1, top = pow(1 - u * u, 0.8) * (0.62 + 0.38 * sin(u * 5 + seed)), k = fr_hash(seed + i * 5.1), r = s * (0.10 + 0.15 * fr_hash(seed + i * 3.3)) * (0.55 + 0.45 * top), q = 0.88 + 0.12 * k;
		fr_glow(cr, x + u * s * 1.15, y - k * top * s * 0.52, r * 1.25, q, 0.5 + q * 0.5, 1, 0.85);
	}
	cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, a);
}
static void fr_daisy(cairo_t *cr, double x, double y, double r) {
	for (int k = 0; k < 9; k++) { double q = k * 2 * M_PI / 9; fr_oval(cr, x + cos(q) * r * 0.62, y + sin(q) * r * 0.42, r * 0.42, r * 0.17, atan2(sin(q) * 0.7, cos(q))); cairo_set_source_rgb(cr, 1, 1, 0.97 - 0.05 * (k % 2)); cairo_fill(cr); }
	fr_oval(cr, x, y, r * 0.28, r * 0.21, 0); cairo_set_source_rgb(cr, 1, 0.78, 0.10); cairo_fill(cr); fr_oval(cr, x - r * 0.07, y - r * 0.07, r * 0.12, r * 0.07, 0); cairo_set_source_rgba(cr, 1, 1, 0.8, 0.8); cairo_fill(cr);
}
static void fr_drop(cairo_t *cr, double x, double y, double rx, double ry, double rot) {   /* water: dark where the light comes in, bright on the far side */
	fr_oval(cr, x + rx * 0.05, y + ry * 0.16, rx * 1.05, ry * 1.05, rot); cairo_set_source_rgba(cr, 0, 0.16, 0, 0.22); cairo_fill(cr);
	cairo_save(cr); cairo_translate(cr, x, y); cairo_rotate(cr, rot); cairo_scale(cr, rx, ry); cairo_new_path(cr); cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI); cairo_clip(cr);
	cairo_pattern_t *p = cairo_pattern_create_linear(-0.5, -1, 0.5, 1); cairo_pattern_add_color_stop_rgba(p, 0, 0.05, 0.34, 0.08, 0.60); cairo_pattern_add_color_stop_rgba(p, 0.55, 0.55, 0.86, 0.35, 0.35); cairo_pattern_add_color_stop_rgba(p, 1, 0.96, 1, 0.80, 0.90);
	cairo_set_source(cr, p); cairo_paint(cr); cairo_pattern_destroy(p); fr_glow(cr, 0.35, 0.55, 0.8, 1, 1, 0.9, 0.75);
	fr_oval(cr, -0.38, -0.48, 0.30, 0.17, -0.6); cairo_set_source_rgba(cr, 1, 1, 1, 0.95); cairo_fill(cr); fr_oval(cr, 0.05, -0.74, 0.09, 0.05, 0); cairo_set_source_rgba(cr, 1, 1, 1, 0.8); cairo_fill(cr); cairo_restore(cr);
}
static void fr_sky(cairo_t *cr, double h, const double (*s)[4], int n) {
	cairo_pattern_t *p = cairo_pattern_create_linear(0, 0, 0, h); for (int i = 0; i < n; i++) cairo_pattern_add_color_stop_rgb(p, s[i][0], s[i][1], s[i][2], s[i][3]);
	cairo_set_source(cr, p); cairo_paint(cr); cairo_pattern_destroy(p);
}

static void fr_back(cairo_t *cr, double w, double h, int v) {
	double a = w / h;
	if (v == FR_LAGOON) {
		static const double s[][4] = { { 0, 0.62, 0.98, 0.96 }, { 0.18, 0.16, 0.82, 0.90 }, { 0.60, 0.00, 0.50, 0.74 }, { 1, 0.00, 0.24, 0.48 } }; fr_sky(cr, h, s, 4);
		fr_glow(cr, w * 0.62, -h * 0.10, h * 0.95, 1, 1, 0.92, 0.85);
		for (int k = 0; k < 3; k++) {                                 /* the sand */
			cairo_new_path(cr); cairo_move_to(cr, 0, h); for (int i = 0; i <= 96; i++) { double u = a * i / 96; cairo_line_to(cr, w * i / 96, h * (0.84 + k * 0.05 + 0.025 * sin(u * (1.6 + k * 0.5) + k * 2.1) + 0.006 * sin(u * 9 + k))); }
			cairo_line_to(cr, w, h); cairo_close_path(cr); cairo_pattern_t *p = cairo_pattern_create_linear(0, h * (0.82 + k * 0.05), 0, h * (0.96 + k * 0.05));
			double d = 0.62 + 0.17 * k; cairo_pattern_add_color_stop_rgb(p, 0, 0.72 * d, 0.98 * d, 0.90 * d); cairo_pattern_add_color_stop_rgb(p, 1, 0.20 * d, 0.62 * d, 0.68 * d); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
		}
		return;
	}
	if (v == FR_DEW) {
		static const double s[][4] = { { 0, 0.86, 0.98, 0.55 }, { 0.45, 0.58, 0.88, 0.20 }, { 1, 0.16, 0.56, 0.06 } }; fr_sky(cr, h, s, 3);
		fr_glow(cr, w * 0.74, h * 0.12, h * 0.9, 1, 1, 0.80, 0.95);
		for (int i = 0; i < 26; i++) { double r = h * (0.03 + 0.09 * fr_hash(i * 3.1)), x = fr_hash(i * 1.9) * w, y = fr_hash(i * 5.3) * h * 0.75; cairo_new_path(cr); cairo_arc(cr, x, y, r, 0, 2 * M_PI); cairo_set_source_rgba(cr, 1, 1, 0.85, 0.05 + 0.10 * fr_hash(i * 7.7)); cairo_fill(cr); }   /* the light out of focus */
		for (int i = 0; i < 9; i++) {                                 /* big blades across the picture */
			double x = w * (-0.10 + 0.125 * i + 0.04 * fr_hash(i * 2.2)), wd = h * (0.055 + 0.05 * fr_hash(i * 4.1)), len = h * (0.55 + 0.55 * fr_hash(i * 6.6)), lean = h * (0.25 + 0.35 * fr_hash(i * 8.8)), y = h * 1.05, q = 0.55 + 0.45 * fr_hash(i * 3.7);
			for (int half = 0; half < 2; half++) {
				cairo_new_path(cr); cairo_move_to(cr, x, y); cairo_curve_to(cr, x + lean * 0.05, y - len * 0.45, x + lean * 0.45, y - len * 0.85, x + lean, y - len);
				if (half) cairo_curve_to(cr, x + lean * 0.62 + wd * 0.5, y - len * 0.72, x + lean * 0.25 + wd * 1.3, y - len * 0.40, x + wd, y); else cairo_curve_to(cr, x + lean * 0.30 - wd * 0.6, y - len * 0.88, x - lean * 0.12 - wd * 0.9, y - len * 0.45, x - wd, y);
				cairo_close_path(cr); cairo_pattern_t *p = cairo_pattern_create_linear(x, y, x + lean, y - len); double m = half ? 0.82 : 1;
				cairo_pattern_add_color_stop_rgb(p, 0, 0.05 * m, 0.38 * q * m, 0.02); cairo_pattern_add_color_stop_rgb(p, 0.55, 0.32 * q * m, 0.76 * q * m + 0.08, 0.06); cairo_pattern_add_color_stop_rgb(p, 1, 0.80 * m, 0.98 * m, 0.35); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
			}
			cairo_new_path(cr); cairo_move_to(cr, x, y); cairo_curve_to(cr, x + lean * 0.05, y - len * 0.45, x + lean * 0.45, y - len * 0.85, x + lean, y - len); cairo_set_source_rgba(cr, 0.95, 1, 0.7, 0.45); cairo_set_line_width(cr, h * 0.0022); cairo_stroke(cr);
			for (int k = 0; k < 4; k++) {                             /* the drops sit on the blade */
				double u = 0.22 + 0.17 * k + 0.05 * fr_hash(i * 5 + k), iu = 1 - u, bx = iu * iu * iu * x + 3 * iu * iu * u * (x + lean * 0.05) + 3 * iu * u * u * (x + lean * 0.45) + u * u * u * (x + lean), by = iu * iu * iu * y + 3 * iu * iu * u * (y - len * 0.45) + 3 * iu * u * u * (y - len * 0.85) + u * u * u * (y - len);
				double r = wd * (0.16 + 0.30 * fr_hash(i * 7 + k * 3)) * (1.1 - u * 0.6); fr_drop(cr, bx + (fr_hash(i + k * 2) - 0.5) * wd * 0.6 * iu, by, r * 0.88, r, 0.3); }
		}
		return;
	}
	bool night = v == FR_AURORA;
	static const double day[][4] = { { 0, 0.01, 0.33, 0.80 }, { 0.35, 0.16, 0.60, 0.95 }, { 0.62, 0.62, 0.90, 1.00 }, { 0.75, 0.90, 0.99, 1.00 }, { 1, 0.9, 1, 1 } };
	static const double eve[][4] = { { 0, 0.03, 0.04, 0.22 }, { 0.35, 0.12, 0.13, 0.46 }, { 0.58, 0.42, 0.30, 0.74 }, { 0.72, 0.96, 0.62, 0.80 }, { 1, 1, 0.8, 0.7 } };
	fr_sky(cr, h, night ? eve : day, 5);
	if (night) {
		for (int i = 0; i < (int)(170 * a); i++) { double y = fr_hash(i * 2.3); y *= y; double m = fr_hash(i * 9.7); cairo_new_path(cr); cairo_arc(cr, fr_hash(i * 1.1) * w, y * h * 0.55, h * (0.0006 + 0.0013 * m * m), 0, 2 * M_PI); cairo_set_source_rgba(cr, 1, 1, 1, (0.35 + 0.6 * m) * (1 - y)); cairo_fill(cr); }
		static const double l[3] = { 0.16, 0.66, 0.62 }, d[3] = { 0.02, 0.16, 0.30 }, hz[3] = { 0.62, 0.42, 0.78 }; fr_hills(cr, w, h, l, d, hz, 0.75); fr_grass(cr, w, h, l, d);
		return;
	}
	double sx = w * 0.76, sy = h * 0.20;                                /* the sun and its flare */
	fr_glow(cr, sx, sy, h * 0.75, 1, 1, 0.92, 0.70); fr_glow(cr, sx, sy, h * 0.16, 1, 1, 1, 1); fr_glow(cr, sx, sy, h * 0.07, 1, 1, 1, 1);
	fr_cloud(cr, w * 0.16, h * 0.30, h * 0.24, 3, 0.75); fr_cloud(cr, w * 0.50, h * 0.47, h * 0.20, 21, 0.60); fr_cloud(cr, w * 0.90, h * 0.50, h * 0.26, 47, 0.70); fr_cloud(cr, w * 0.36, h * 0.13, h * 0.12, 77, 0.50); fr_cloud(cr, w * 0.04, h * 0.56, h * 0.18, 91, 0.55);
	static const double l[3] = { 0.62, 0.90, 0.16 }, d[3] = { 0.09, 0.50, 0.05 }, hz[3] = { 0.78, 0.95, 0.90 }; fr_hills(cr, w, h, l, d, hz, 0.55);
	for (int i = 0; i < (int)(26 * a); i++) { double u = fr_hash(i * 2.9), k = fr_hash(i * 6.3), x = u * w; fr_daisy(cr, x, h * (fr_hill(3, x / h) + 0.02 + 0.09 * k), h * (0.006 + 0.010 * k)); }
	fr_grass(cr, w, h, l, d);
	for (int i = 1; i < 6; i++) { double u = i * 0.23, r = h * (0.012 + 0.026 * fr_hash(i * 4.4)); cairo_new_path(cr); cairo_arc(cr, sx + (w * 0.42 - sx) * u, sy + (h * 0.62 - sy) * u, r, 0, 2 * M_PI); cairo_set_source_rgba(cr, i % 2 ? 1 : 0.7, 1, i % 2 ? 0.8 : 1, 0.13); cairo_fill(cr); }
}

static void fr_turbine(cairo_t *cr, double x, double y, double s, double ang) {
	double hy = y - s; cairo_new_path(cr); cairo_move_to(cr, x - s * 0.022, y); cairo_line_to(cr, x - s * 0.010, hy); cairo_line_to(cr, x + s * 0.010, hy); cairo_line_to(cr, x + s * 0.022, y); cairo_close_path(cr);
	cairo_pattern_t *p = cairo_pattern_create_linear(x - s * 0.02, 0, x + s * 0.02, 0); cairo_pattern_add_color_stop_rgb(p, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(p, 1, 0.70, 0.80, 0.88); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
	for (int k = 0; k < 3; k++) { cairo_save(cr); cairo_translate(cr, x, hy); cairo_rotate(cr, ang + k * 2 * M_PI / 3); cairo_new_path(cr); cairo_move_to(cr, 0, -s * 0.012); cairo_curve_to(cr, s * 0.10, -s * 0.045, s * 0.25, -s * 0.02, s * 0.50, 0); cairo_line_to(cr, 0, s * 0.012); cairo_close_path(cr); cairo_set_source_rgb(cr, 0.97, 0.99, 1); cairo_fill(cr); cairo_restore(cr); }
	cairo_new_path(cr); cairo_arc(cr, x, hy, s * 0.024, 0, 2 * M_PI); cairo_set_source_rgb(cr, 0.85, 0.91, 0.96); cairo_fill(cr);
}
static void fr_fish(cairo_t *cr, double x, double y, double s, int dir, int col, double wag) {
	static const double c[4][3] = { { 1, 0.52, 0.05 }, { 1, 0.84, 0.10 }, { 0.98, 0.32, 0.45 }, { 0.45, 0.95, 0.45 } }; const double *q = c[col & 3];
	cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, s * dir, s);
	cairo_new_path(cr); cairo_move_to(cr, -0.75, 0); cairo_curve_to(cr, -1.1, -0.1, -1.3, -0.5 + wag, -1.55, -0.55 + wag); cairo_curve_to(cr, -1.4, -0.1, -1.4, 0.1, -1.55, 0.55 + wag); cairo_curve_to(cr, -1.3, 0.5 + wag, -1.1, 0.1, -0.75, 0); cairo_set_source_rgb(cr, q[0] * 0.85, q[1] * 0.8, q[2] * 0.8); cairo_fill(cr);
	cairo_move_to(cr, -0.4, -0.45); cairo_curve_to(cr, -0.3, -0.95, 0.2, -0.95, 0.35, -0.45); cairo_close_path(cr); cairo_fill(cr);
	fr_oval(cr, 0, 0, 1, 0.55, 0); cairo_pattern_t *p = cairo_pattern_create_linear(0, -0.55, 0, 0.55); cairo_pattern_add_color_stop_rgb(p, 0, q[0], q[1], q[2]); cairo_pattern_add_color_stop_rgb(p, 1, fmin(1, q[0] * 0.6 + 0.4), fmin(1, q[1] * 0.6 + 0.4), q[2] * 0.6 + 0.4); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
	fr_oval(cr, 0.05, -0.28, 0.62, 0.17, 0); cairo_set_source_rgba(cr, 1, 1, 1, 0.45); cairo_fill(cr);
	fr_oval(cr, 0.60, -0.08, 0.15, 0.15, 0); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr); fr_oval(cr, 0.64, -0.08, 0.08, 0.08, 0); cairo_set_source_rgb(cr, 0.05, 0.10, 0.20); cairo_fill(cr); cairo_restore(cr);
}
static void fr_front(cairo_t *cr, double w, double h, double t, int v) {
	double a = w / h;
	if (v == FR_LAGOON) {
		for (int i = 0; i < 7; i++) {                                 /* the rays of the sun in the water */
			double x = w * (0.62 + (i - 3) * 0.035), q = (i - 3) * 0.20 + 0.03 * sin(t * 0.25 + i * 1.7), wd = 0.035 + 0.02 * sin(t * 0.4 + i * 2.3), al = 0.10 + 0.06 * sin(t * 0.5 + i * 3.1);
			cairo_pattern_t *p = cairo_pattern_create_linear(0, 0, 0, h * 0.95); cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 0.95, al * 1.6); cairo_pattern_add_color_stop_rgba(p, 1, 0.7, 1, 1, 0);
			cairo_new_path(cr); cairo_move_to(cr, x - h * 0.01, 0); cairo_line_to(cr, x + h * 0.01, 0); cairo_line_to(cr, x + h * (q + wd), h); cairo_line_to(cr, x + h * (q - wd), h); cairo_close_path(cr); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
		}
		for (int i = 0; i < (int)(26 * a); i++) {                      /* sea grass, in the current */
			double cl = floor(fr_hash(i * 1.9) * 5), x = w * (0.04 + cl * 0.22 + 0.10 * fr_hash(i * 2.7)), len = h * (0.10 + 0.24 * fr_hash(i * 3.3)), sw = h * 0.030 * sin(t * 0.8 + x / h * 3 + i * 0.3), wd = h * 0.0065, y = h * (0.90 + 0.10 * fr_hash(i * 8.1)), g = fr_hash(i * 5.9);
			cairo_new_path(cr); cairo_move_to(cr, x, y); cairo_curve_to(cr, x - wd * 1.6 - sw, y - len * 0.4, x + sw * 1.4 - wd, y - len * 0.7, x + sw * 1.5, y - len); cairo_curve_to(cr, x + sw * 1.4 + wd, y - len * 0.7, x + wd * 1.6 - sw, y - len * 0.4, x, y); cairo_close_path(cr);
			cairo_pattern_t *p = cairo_pattern_create_linear(0, y, 0, y - len); cairo_pattern_add_color_stop_rgb(p, 0, 0, 0.32, 0.30); cairo_pattern_add_color_stop_rgb(p, 1, 0.35 + 0.35 * g, 0.88, 0.30 + 0.2 * g); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
		}
		for (int i = 0; i < 11; i++) {
			double s = h * (0.014 + 0.022 * fr_hash(i * 4.7)), span = w + s * 8, sp = h * (0.018 + 0.03 * fr_hash(i * 2.1)), x = fmod(fr_hash(i * 7.9) * span + t * sp, span); int dir = i % 3 ? 1 : -1;
			fr_fish(cr, (dir > 0 ? x : span - x) - s * 4, h * (0.24 + 0.52 * fr_hash(i * 9.1)) + h * 0.012 * sin(t * 0.7 + i), s, dir, i, 0.14 * sin(t * 5 + i * 2)); }
	} else if (v == FR_AURORA) {
		enum { AW = 256, AH = 96 };                                   /* the curtains: drawn small, a column at a time, and enlarged softly */
		cairo_surface_t *as = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, AW, AH); cairo_t *ac = cairo_create(as); cairo_set_operator(ac, CAIRO_OPERATOR_ADD);
		for (int k = 0; k < 3; k++) for (int i = 0; i < AW; i++) {
			static const double c[3][3] = { { 0.25, 1, 0.65 }, { 0.30, 0.85, 1 }, { 0.85, 0.45, 1 } };
			double u = (double)i / AW, y = AH * (0.76 - 0.12 * k + 0.09 * sin(u * 5.2 + k * 1.9 + t * 0.10) + 0.04 * sin(u * 12 - t * 0.16 + k)), len = AH * (0.42 + 0.14 * sin(u * 31 + k + t * 0.2));
			double al = (0.20 + 0.34 * pow(0.5 + 0.5 * sin(u * 19 + k * 2.2 + t * 0.35), 2) + 0.10 * sin(u * 70 + k * 3 - t * 0.5)) * sin(M_PI * (0.04 + 0.92 * u)); if (al < 0) al = 0;
			cairo_pattern_t *p = cairo_pattern_create_linear(0, y - len, 0, y + AH * 0.05); cairo_pattern_add_color_stop_rgba(p, 0, c[k][0], c[k][1], c[k][2], 0); cairo_pattern_add_color_stop_rgba(p, 0.86, c[k][0], c[k][1], c[k][2], al); cairo_pattern_add_color_stop_rgba(p, 1, c[k][0], c[k][1], c[k][2], 0);
			cairo_new_path(ac); cairo_rectangle(ac, i, 0, 1, AH); cairo_set_source(ac, p); cairo_fill(ac); cairo_pattern_destroy(p);
		}
		cairo_destroy(ac); cairo_save(cr); cairo_scale(cr, w / AW, h * 0.60 / AH); cairo_set_source_surface(cr, as, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); cairo_rectangle(cr, 0, 0, AW, AH); cairo_fill(cr); cairo_restore(cr); cairo_surface_destroy(as);
		fr_ribbon(cr, w, h, 0.50, 0.035, 1.3 + t * 0.06, 0.05, 1, 0.9, 1, 0.22);
	} else {
		if (v == FR_MEADOW) {
			static const double tb[][3] = { { 0.30, 1, 0.20 }, { 0.375, 0, 0.13 }, { 0.44, 0, 0.11 }, { 0.62, 1, 0.16 }, { 0.885, 1, 0.23 } };
			fr_ribbon(cr, w, h, 0.34, 0.08, 0.4 + t * 0.05, 0.10, 1, 1, 1, 0.26); fr_ribbon(cr, w, h, 0.42, 0.07, 1.6 - t * 0.04, 0.07, 0.85, 1, 1, 0.24);
			cairo_save(cr); cairo_new_path(cr); cairo_move_to(cr, 0, 0); cairo_line_to(cr, 0, h * fr_hill(2, 0)); for (int i = 1; i <= 96; i++) cairo_line_to(cr, w * i / 96, h * fr_hill(2, a * i / 96)); cairo_line_to(cr, w, 0); cairo_close_path(cr); cairo_clip(cr);   /* they stand behind the nearer hills */
			for (int i = 0; i < 5; i++) { double x = tb[i][0] * w; fr_turbine(cr, x, h * (fr_hill((int)tb[i][1], x / h) + 0.012), h * tb[i][2], t * (0.55 + 0.12 * i) + i * 1.3); }
			cairo_restore(cr);
		} else { fr_ribbon(cr, w, h, 0.26, 0.09, 0.9 + t * 0.05, 0.10, 1, 1, 0.9, 0.22); fr_ribbon(cr, w, h, 0.36, 0.06, 2.6 - t * 0.04, 0.06, 1, 1, 1, 0.20); }
	}
	int nb = v == FR_LAGOON ? 34 : v == FR_DEW ? 12 : v == FR_AURORA ? 14 : 20;
	for (int i = 0; i < nb; i++) {                                    /* the bubbles, going up */
		double m = fr_hash(i * 5.7), r = h * (0.008 + 0.045 * m * m) * (v == FR_LAGOON ? 0.75 : 1), sp = 0.012 + 0.022 * fr_hash(i * 3.3), u = fr_hash(i * 8.3) + t * sp; u -= floor(u);
		double y = h * (1.08 - 1.18 * u), x = w * fr_hash(i * 2.41 + 0.3) + h * 0.02 * sin(t * 0.5 + i * 1.9);
		fr_bubble(cr, x, y, r, v == FR_AURORA ? 0.70 : 0.95);
	}
}
static void fr_scene(cairo_t *cr, double w, double h, double t, int v) { cairo_save(cr); cairo_rectangle(cr, 0, 0, w, h); cairo_clip(cr); fr_back(cr, w, h, v); fr_front(cr, w, h, t, v); cairo_restore(cr); }
#endif
