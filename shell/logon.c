#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "logon.h"
#include "ui.h"

const char *logon_font_big, *logon_font_mid, *logon_font_small, *logon_font_name, *logon_font_9, *logon_font_btn;
static cairo_surface_t *wallpaper;

void logon_init(void) {
	ui_init();
	bool segoe = strstr(ui_font, "Segoe") != NULL;
	logon_font_big = segoe ? "Segoe UI 22" : "Sans 22";
	logon_font_mid = segoe ? "Segoe UI 12" : "Sans 12";
	logon_font_small = segoe ? "Segoe UI 10" : "Sans 10";
	logon_font_name = segoe ? "Segoe UI 18" : "Sans 18";                 /* the account name on the lock screen */
	logon_font_9 = segoe ? "Segoe UI 9" : "Sans 9";
	logon_font_btn = segoe ? "Segoe UI 11" : "Sans 11";
	char wp[1024];
	snprintf(wp, sizeof wp, "%s/wallpaper.png", ui_assets_dir());
	wallpaper = cairo_image_surface_create_from_png(wp);
	if (cairo_surface_status(wallpaper) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(wallpaper);
		wallpaper = NULL;
	}
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

/* Vista's own logon backgrounds (one per resolution, from imageres.dll: tools/extract-logon-assets.sh): the one whose
 * shape is closest to the screen, largest first among equals; the darkened wallpaper when they are not extracted */
static cairo_surface_t *logon_bg;
static bool logon_bg_tried;
static cairo_surface_t *load_logon_bg(int w, int h) {
	static const struct { int id, w, h; } c[] = { { 5036, 1920, 1200 }, { 5034, 1600, 1200 }, { 5035, 1440, 900 }, { 5031, 1280, 1024 },
		{ 5033, 1024, 768 }, { 5039, 1024, 1280 }, { 5041, 900, 1440 } };
	double want = (double)w / h, best = 1e9;
	int pick = -1;
	for (unsigned i = 0; i < sizeof c / sizeof *c; i++) {
		double d = fabs((double)c[i].w / c[i].h - want);
		if (d < best - 0.02) { best = d; pick = (int)i; }
	}
	char p[1100];
	snprintf(p, sizeof p, "%s/logon/bg_%d.jpg", ui_assets_dir(), c[pick].id);
	GdkPixbuf *pb = gdk_pixbuf_new_from_file(p, NULL);
	if (!pb) return NULL;
	int pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	cairo_surface_t *s2 = cairo_image_surface_create(CAIRO_FORMAT_RGB24, pw, ph);
	uint32_t *dst = (uint32_t *)cairo_image_surface_get_data(s2);
	int ds = cairo_image_surface_get_stride(s2) / 4;
	const guchar *src = gdk_pixbuf_get_pixels(pb);
	for (int y = 0; y < ph; y++)
		for (int x = 0; x < pw; x++) { const guchar *q = src + (size_t)y * rs + (size_t)x * n; dst[y * ds + x] = 0xff000000u | q[0] << 16 | q[1] << 8 | q[2]; }
	cairo_surface_mark_dirty(s2);
	g_object_unref(pb);
	return s2;
}

/* the background already scaled to the output (one per size): redrawing the lock screen on a keypress must not
 * resample a 1920x1200 picture to 3440x1440 again, which made it crawl */
static struct { int w, h; cairo_surface_t *s; } scaled[4];

static cairo_surface_t *scaled_bg(int w, int h) {
	for (int i = 0; i < 4; i++) if (scaled[i].s && scaled[i].w == w && scaled[i].h == h) return scaled[i].s;
	if (!logon_bg_tried) { logon_bg_tried = true; logon_bg = load_logon_bg(w, h); }
	if (!logon_bg) return NULL;
	cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	cairo_t *c = cairo_create(o);
	double iw = cairo_image_surface_get_width(logon_bg), ih = cairo_image_surface_get_height(logon_bg);
	double sc = fmax(w / iw, h / ih);
	cairo_translate(c, (w - iw * sc) / 2, (h - ih * sc) / 2);
	cairo_scale(c, sc, sc);
	cairo_set_source_surface(c, logon_bg, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(c), CAIRO_FILTER_BILINEAR);
	cairo_paint(c);
	cairo_destroy(c);
	static int next;
	if (scaled[next % 4].s) cairo_surface_destroy(scaled[next % 4].s);
	scaled[next % 4].w = w; scaled[next % 4].h = h; scaled[next % 4].s = o;
	next++;
	return o;
}

void logon_background(cairo_t *cr, int w, int h) {
	cairo_surface_t *bg = scaled_bg(w, h);
	if (bg) {
		cairo_set_source_surface(cr, bg, 0, 0);
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		return;
	}
	cairo_set_source_rgb(cr, 0.03, 0.08, 0.12);
	cairo_paint(cr);
	if (wallpaper) {
		double iw = cairo_image_surface_get_width(wallpaper), ih = cairo_image_surface_get_height(wallpaper);
		double s = fmax(w / iw, h / ih);
		cairo_save(cr);
		cairo_translate(cr, (w - iw * s) / 2, (h - ih * s) / 2);
		cairo_scale(cr, s, s);
		cairo_set_source_surface(cr, wallpaper, 0, 0);
		cairo_paint(cr);
		cairo_restore(cr);
	}
	cairo_pattern_t *v = cairo_pattern_create_radial(w / 2.0, h / 2.0, h * 0.2, w / 2.0, h / 2.0, fmax(w, h) * 0.75);
	cairo_pattern_add_color_stop_rgba(v, 0, 0, 0, 0, 0.45);
	cairo_pattern_add_color_stop_rgba(v, 1, 0, 0, 0, 0.82);
	cairo_set_source(cr, v);
	cairo_paint(cr);
	cairo_pattern_destroy(v);
}

/* the "Windows Vista Ultimate" logo at the bottom and the two small glass buttons at the bottom left (ease of access
 * and the keyboard layout) that the real logon screen has */
bool logon_pw_selected;
bool logon_caret_on = true;                       /* the lock screen blinks it */
int logon_chrome_hover = -1;                      /* the clients set this to 0 / 1 while the pointer is over the ease-of-access / layout button */
void logon_chrome(cairo_t *cr, int w, int h, const char *layout) { logon_chrome_ex(cr, w, h, layout, true); }
/* access: false on the "Logging off..." / "Shutting down..." screens, which keep only the layout button (measured in the VM) */
void logon_chrome_ex(cairo_t *cr, int w, int h, const char *layout, bool access) {
	static cairo_surface_t *logo; static bool tried;
	if (!tried) {
		tried = true;
		char p[1100]; snprintf(p, sizeof p, "%s/logon/logo.png", ui_assets_dir());
		logo = cairo_image_surface_create_from_png(p);
		if (cairo_surface_status(logo) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(logo); logo = NULL; }
	}
	if (logo) {
		double lw = cairo_image_surface_get_width(logo), lh = cairo_image_surface_get_height(logo);
		cairo_set_source_surface(cr, logo, floor((w - lw) / 2), h - lh - 28);
		cairo_paint(cr);
	}
	/* the two glass buttons at the bottom left (measured on the VM: 34 px from the edges, 37 and 34 wide, 28 tall): ease of access
	 * and the keyboard layout's short name, authui's button art + glyph */
	static const double bx[2] = { 34, 80 }, bwd[2] = { 37, 34 };
	char lay[16] = "";
	if (layout && *layout) snprintf(lay, sizeof lay, "%s", layout);
	else {
		const char *rt = getenv("XDG_RUNTIME_DIR"), *d = getenv("WAYLAND_DISPLAY"); char p[600];
		snprintf(p, sizeof p, "%s/wayhorn-layout.%s", rt ? rt : "/tmp", d ? d : "0");
		FILE *f = fopen(p, "r"); if (f) { if (fgets(lay, sizeof lay, f)) lay[strcspn(lay, "\n")] = 0; fclose(f); }
		for (int i = 0; lay[i]; i++) lay[i] = (char)toupper((unsigned char)lay[i]);
		if (strlen(lay) > 2) lay[2] = 0;
	}
	for (int i = 0; i < 2; i++) {
		if (i == 1 && !lay[0]) break;
		if (i == 0 && !access) continue;
		double y = h - 62;
		cairo_push_group(cr); logon_button(cr, bx[i], y, bwd[i], 28, logon_chrome_hover == i ? 1 : 0); cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, logon_chrome_hover == i ? 1.0 : 0.6);       /* the real ones are see-through */
		if (i == 0) {
			cairo_surface_t *gl = logon_art("access_glyph");
			if (gl) { double gw = cairo_image_surface_get_width(gl), gh = cairo_image_surface_get_height(gl); cairo_set_source_surface(cr, gl, floor(bx[i] + (bwd[i] - gw) / 2), floor(y + (28 - gh) / 2)); cairo_paint(cr); }
		} else ui_text(cr, logon_font_9, lay, bx[i], y + 6, bwd[i], 1, 1, 1, 1, 1, false);
	}
}

/* an image from the logon art (authui.dll's bitmaps and the default user picture, all from the install image) */
cairo_surface_t *logon_art(const char *name) {
	static struct { char n[40]; cairo_surface_t *s; } cache[24];
	static int cnt;
	for (int i = 0; i < cnt; i++) if (!strcmp(cache[i].n, name)) return cache[i].s;
	char p[1100]; snprintf(p, sizeof p, "%s/logon/%s.png", ui_assets_dir(), name);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (cnt < 24) { snprintf(cache[cnt].n, sizeof cache[cnt].n, "%s", name); cache[cnt++].s = s; }
	return s;
}

/* the account picture: ~/.face when there is one, else Vista's default */
static cairo_surface_t *lu_pic; static bool lu_tried;
void logon_user_picture_reload(void) { if (lu_pic && lu_pic != logon_art("user")) cairo_surface_destroy(lu_pic); lu_pic = NULL; lu_tried = false; }
cairo_surface_t *logon_user_picture(void) {
	cairo_surface_t *pic = lu_pic; bool tried = lu_tried;
	if (tried) return pic;
	lu_tried = true;
	tried = true;
	const char *home = getenv("HOME");
	if (home) {
		static const char *names[] = { "/.face", "/.face.icon" };
		for (int i = 0; i < 2 && !pic; i++) {
			char p[600]; snprintf(p, sizeof p, "%s%s", home, names[i]);
			GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(p, 128, 128, FALSE, NULL);
			if (!pb) continue;
			int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
			const unsigned char *src = gdk_pixbuf_get_pixels(pb);
			pic = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
			unsigned char *dst = cairo_image_surface_get_data(pic); int ds = cairo_image_surface_get_stride(pic);
			for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
				const unsigned char *q = src + y * rs + x * n; unsigned a2 = n == 4 ? q[3] : 255;
				*((uint32_t *)(dst + y * ds) + x) = (a2 << 24) | ((q[0] * a2 / 255) << 16) | ((q[1] * a2 / 255) << 8) | (q[2] * a2 / 255);
			}
			cairo_surface_mark_dirty(pic); g_object_unref(pb);
		}
	}
	if (!pic) pic = logon_art("user");
	lu_pic = pic;
	return pic;
}

void logon_tile(cairo_t *cr, double x, double y, double size, bool highlight) {
	(void)highlight;
	/* the frame art is 190 px with the 126 px picture window 32 px in: scale it so the picture fills `size` */
	double k = size / 126.0;
	cairo_surface_t *pic = logon_user_picture(), *frame = logon_art("tile_190");
	if (pic) {
		double pw = cairo_image_surface_get_width(pic), ph = cairo_image_surface_get_height(pic);
		cairo_save(cr);
		cairo_rectangle(cr, x, y, size, size); cairo_clip(cr);
		cairo_translate(cr, x, y); cairo_scale(cr, size / pw, size / ph);
		cairo_set_source_surface(cr, pic, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr);
		cairo_restore(cr);
	}
	if (frame) {
		cairo_save(cr);
		cairo_translate(cr, x - 32 * k, y - 32 * k); cairo_scale(cr, k, k);
		cairo_set_source_surface(cr, frame, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr);
		cairo_restore(cr);
	}
}

void logon_small_tile(cairo_t *cr, double x, double y) {
	cairo_surface_t *pic = logon_user_picture(), *frame = logon_art("tile_80c");
	if (pic) {
		double pw = cairo_image_surface_get_width(pic), ph = cairo_image_surface_get_height(pic);
		cairo_save(cr);
		cairo_rectangle(cr, x + 15, y + 15, 50, 50); cairo_clip(cr);
		cairo_translate(cr, x + 15, y + 15); cairo_scale(cr, 50 / pw, 50 / ph);
		cairo_set_source_surface(cr, pic, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr);
		cairo_restore(cr);
	}
	if (frame) { cairo_set_source_surface(cr, frame, x, y); cairo_paint(cr); }
}

/* a Vista logon button (35x28 art from authui.dll), stretched sideways: state 0 normal, 1 hot, 2 pressed */
void logon_button(cairo_t *cr, double x, double y, double w, double h, int state) {
	cairo_surface_t *im = logon_art(state == 2 ? "btn_p" : state == 1 ? "btn_h" : "btn_n");
	if (!im) return;
	double iw = cairo_image_surface_get_width(im), ih = cairo_image_surface_get_height(im), cap = 10, ky = h / ih;
	for (int part = 0; part < 3; part++) {
		double sx = part == 0 ? 0 : part == 1 ? cap : iw - cap, sw = part == 1 ? iw - 2 * cap : cap;
		double dx = part == 0 ? x : part == 1 ? x + cap : x + w - cap, dw = part == 1 ? w - 2 * cap : cap;
		cairo_save(cr);
		cairo_rectangle(cr, dx, y, dw, h); cairo_clip(cr);
		cairo_translate(cr, dx, y); cairo_scale(cr, dw / sw, ky);
		cairo_set_source_surface(cr, im, -sx, 0);
		cairo_paint(cr);
		cairo_restore(cr);
	}
}

struct logon_row logon_row_at(double cx, double y) {
	struct logon_row r;
	r.field_w = 220; r.field_h = LOGON_FIELD_H;
	r.field_x = cx - (r.field_w + 8 + LOGON_BTN) / 2.0;
	r.field_y = y;
	r.btn_x = r.field_x + r.field_w + 8;
	r.btn_y = y;
	return r;
}

/* the lock screen's own row (measured on Vista's: a 225 x 23 box with the arrow 6 px to its right) */
struct logon_row logon_row_lock(double cx, double y) {
	struct logon_row r;
	r.field_w = 225; r.field_h = 23;
	r.field_x = floor(cx - r.field_w / 2.0);
	r.field_y = y;
	r.btn_x = r.field_x + r.field_w + 4;
	r.btn_y = y + (r.field_h - LOGON_BTN) / 2.0;
	return r;
}

/* a 9x9 nine-slice (4 px corners) drawn at any size */
static void nine(cairo_t *cr, cairo_surface_t *im, double x, double y, double w, double h) {
	double iw = cairo_image_surface_get_width(im), ih = cairo_image_surface_get_height(im), c = 4;
	for (int py = 0; py < 3; py++) for (int pxi = 0; pxi < 3; pxi++) {
		double sx = pxi == 0 ? 0 : pxi == 1 ? c : iw - c, sw = pxi == 1 ? iw - 2 * c : c;
		double sy = py == 0 ? 0 : py == 1 ? c : ih - c, sh = py == 1 ? ih - 2 * c : c;
		double dx = pxi == 0 ? x : pxi == 1 ? x + c : x + w - c, dw = pxi == 1 ? w - 2 * c : c;
		double dy = py == 0 ? y : py == 1 ? y + c : y + h - c, dh = py == 1 ? h - 2 * c : c;
		cairo_save(cr); cairo_rectangle(cr, dx, dy, dw, dh); cairo_clip(cr);
		cairo_translate(cr, dx, dy); cairo_scale(cr, dw / sw, dh / sh); cairo_set_source_surface(cr, im, -sx, -sy);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST); cairo_paint(cr); cairo_restore(cr);
	}
}

void logon_password_row_s(cairo_t *cr, const struct logon_row *r, size_t n, int state);
void logon_password_row(cairo_t *cr, const struct logon_row *r, size_t n, bool busy) { logon_password_row_s(cr, r, n, busy ? 2 : 0); }
void logon_password_row_s(cairo_t *cr, const struct logon_row *r, size_t n, int state) {
	cairo_surface_t *tb = logon_art("tb_focus");
	if (tb) nine(cr, tb, r->field_x, r->field_y, r->field_w, r->field_h);
	else {
		rounded(cr, r->field_x + 0.5, r->field_y + 0.5, r->field_w - 1, r->field_h - 1, 4);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
		cairo_set_source_rgba(cr, 0.30, 0.38, 0.50, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	if (n == 0) ui_text(cr, r->field_h < 28 ? logon_font_9 : logon_font_small, "Password", r->field_x + 8, r->field_y + (r->field_h < 28 ? 3 : 7), r->field_w - 16, 0, 0.55, 0.55, 0.55, 1, false);
	bool lock_style = r->field_h < 28;                               /* the lock screen's 23 px box: small dots, a thin black caret (measured on the VM) */
	if (lock_style) {
		const double pitch = 6.75, first = 11;
		bool sel = logon_pw_selected && n;
		if (sel) { size_t k = n > 30 ? 30 : n; cairo_set_source_rgb(cr, 0.20, 0.60, 1.0); cairo_rectangle(cr, r->field_x + first - 4, r->field_y + 3, (k - 1) * pitch + 8, r->field_h - 6); cairo_fill(cr); }
		for (size_t i = 0; i < n && i < 30; i++) { cairo_new_path(cr); cairo_arc(cr, r->field_x + first + i * pitch, r->field_y + r->field_h / 2.0, 2.8, 0, 2 * M_PI); if (sel) cairo_set_source_rgb(cr, 1, 1, 1); else cairo_set_source_rgb(cr, 0, 0, 0); cairo_fill(cr); }
		if (logon_caret_on && !sel) { double cx = n ? r->field_x + first + (n > 30 ? 29 : n - 1) * pitch + 4.5 : r->field_x + 7; cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, floor(cx), r->field_y + 4, 1, r->field_h - 8); cairo_fill(cr); }
	} else {
		bool sel = logon_pw_selected && n;
		if (sel) { size_t k = n > 24 ? 24 : n; cairo_set_source_rgb(cr, 0.20, 0.60, 1.0); cairo_rectangle(cr, r->field_x + 9, r->field_y + 4, (k - 1) * 9 + 10, r->field_h - 8); cairo_fill(cr); }
		for (size_t i = 0; i < n && i < 24; i++) {
			cairo_new_path(cr);
			cairo_arc(cr, r->field_x + 14 + i * 9, r->field_y + r->field_h / 2.0, 3, 0, 2 * M_PI);
			if (sel) cairo_set_source_rgb(cr, 1, 1, 1); else cairo_set_source_rgb(cr, 0.1, 0.1, 0.12);
			cairo_fill(cr);
		}
	}
	/* the blue arrow button: authui.dll's own bitmap */
	cairo_surface_t *g = logon_art(state == 2 ? "go_p" : state == 1 ? "go_h" : "go_n");
	if (g) { cairo_set_source_surface(cr, g, r->btn_x, r->btn_y); cairo_paint(cr); }
}

bool logon_over_button(const struct logon_row *r, double px, double py) {
	double dx = px - (r->btn_x + LOGON_BTN / 2.0), dy = py - (r->btn_y + LOGON_BTN / 2.0);
	return dx * dx + dy * dy <= (LOGON_BTN / 2.0) * (LOGON_BTN / 2.0);
}

/* which of the two bottom-left buttons a point is on: 0 ease of access, 1 keyboard layout, -1 none (the layout button only exists when a layout is known) */
int logon_chrome_at(int w, int h, const char *layout, double px, double py) {
	(void)w; static const double bx[2] = { 34, 80 }, bwd[2] = { 37, 34 }; double y = h - 62; if (py < y || py >= y + 28) return -1;
	char lay[16] = ""; if (layout && *layout) snprintf(lay, sizeof lay, "%s", layout); else { const char *rt = getenv("XDG_RUNTIME_DIR"), *d = getenv("WAYLAND_DISPLAY"); char p[600]; snprintf(p, sizeof p, "%s/wayhorn-layout.%s", rt ? rt : "/tmp", d ? d : "0"); FILE *f = fopen(p, "r"); if (f) { if (fgets(lay, sizeof lay, f)) lay[strcspn(lay, "\n")] = 0; fclose(f); } }
	for (int i = 0; i < 2; i++) { if (i == 1 && !lay[0]) break; if (px >= bx[i] && px < bx[i] + bwd[i]) return i; }
	return -1;
}
