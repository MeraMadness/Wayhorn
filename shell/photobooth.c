/* wayhorn-photobooth: Wayhorn Photo Booth. What Mac OS X's Photo Booth does (a mirror, a countdown, a flash, four pictures in a
 * row, a page of effects to pick from, a strip with the pictures taken), in a window built like Vista's Photo Gallery: the dark
 * band with its menus, the glass bar with the round button. The camera and the effects are in booth.h.
 *   wayhorn-photobooth [--source FILE]     FILE: JPEG frames in a row instead of a camera (tests)
 * Pictures go to ~/Pictures/Photo Booth. Settings: ~/.config/wayhorn/photobooth ("camera=", "flip=", "four=", "sound=").
 *   keys: Space takes a picture, Esc stops the countdown or goes back, E the effects, Left / Right the pages and the pictures,
 *         Delete the picture shown goes to the trash */
#define _GNU_SOURCE
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <pwd.h>
#include <signal.h>
#include <sys/stat.h>
#define MW_OWN_PAINT
#include "miniwin.h"
#include "plexhdr.h"
#include "booth.h"

#define BAND_H 38
#define BB_H 62
#define STRIP_H 84
#define TH_W 88
#define TH_H 62
#define F "Segoe UI 9"
#define SHOTS 400

enum { LIVE, GRID, VIEW };
static int mode, page, fx = E_NORMAL, view_i = -1;
static bool four, flip = true, sound = true;
static struct camdev cams[8]; static int n_cams, cam_i = -1; static char cam_name[40], cam_msg[160]; static const char *source;
static struct frame raw, mir, show, grid, tile, quad;                          /* as it came, mirrored, with the effect; the page of nine; the four */
static long flash_at, count_at, next_at, toast_until; static int count_n, quad_n; static char toast[160];
static struct shot { char *path; cairo_surface_t *th; bool tried; } shots[SHOTS]; static int n_shots; static double strip_x;
static cairo_surface_t *full; static int full_of = -1;
static int menu_id; static struct mitem { char t[80]; int id; bool on, off; } mi[14]; static int n_mi; static double menu_x, menu_w;
static bool video_dirty, grid_ok;

enum { B_ORB = 1, B_ONE, B_FOUR, B_FX, B_PREV, B_NEXT, B_OPEN, B_DEL, M_CAM, M_SET, B_RETRY, B_FX0 = 20, B_SHOT0 = 100, B_ITEM0 = 600 };
enum { A_CAM0 = 0, A_FLIP = 10, A_SOUND, A_REFRESH, A_ACCOUNT = 20, A_WALL, A_GALLERY };

static void say(const char *s) { snprintf(toast, sizeof toast, "%s", s); toast_until = mw_now() + 3000; redraw(); }
static char *booth_dir(void) { const char *p = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES); return p ? g_build_filename(p, "Photo Booth", NULL) : g_build_filename(g_get_home_dir(), "Pictures", "Photo Booth", NULL); }
static char *cfg_path(void) { return g_build_filename(g_get_user_config_dir(), "wayhorn", "photobooth", NULL); }
static void cfg_load(void) {
	char *p = cfg_path(), l[200]; FILE *f = fopen(p, "r"); g_free(p); if (!f) return;
	while (fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; if (!strncmp(l, "camera=", 7)) snprintf(cam_name, sizeof cam_name, "%.39s", l + 7); else if (!strncmp(l, "flip=", 5)) flip = l[5] != '0'; else if (!strncmp(l, "four=", 5)) four = l[5] == '1'; else if (!strncmp(l, "sound=", 6)) sound = l[6] != '0'; }
	fclose(f);
}
static void cfg_save(void) { char *p = cfg_path(), *d = g_path_get_dirname(p); g_mkdir_with_parents(d, 0755); FILE *f = fopen(p, "w"); if (f) { fprintf(f, "camera=%s\nflip=%d\nfour=%d\nsound=%d\n", cam_name, flip, four, sound); fclose(f); } g_free(d); g_free(p); }
static void run(const char *a, const char *b) { const char *av[] = { a, b, NULL }; g_spawn_async(NULL, (char **)av, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL); }

/* ---------- sounds: made here, Vista has none for this ---------- */

static void noise(bool shutter) {
	if (!sound || getenv("WAYHORN_NO_SOUND")) return;
	char *p = g_strdup_printf("%s/wayhorn-booth-%s.wav", g_get_user_runtime_dir(), shutter ? "shutter" : "beep");
	if (access(p, R_OK)) {
		enum { R = 44100 }; int n = shutter ? R * 22 / 100 : R * 9 / 100; int16_t *s = g_new0(int16_t, n); uint32_t z = 1;
		for (int i = 0; i < n; i++) {
			double t = (double)i / R, v; z = z * 1664525u + 1013904223u; double ns = (double)(z >> 16) / 32768.0 - 1;
			if (shutter) { double b = t - 0.09; v = ns * (0.75 * exp(-t * 90) + (b > 0 ? 0.55 * exp(-b * 70) : 0)) + 0.25 * sin(2 * G_PI * 190 * t) * exp(-t * 45); }
			else v = 0.35 * sin(2 * G_PI * 880 * t) * fmin(1, fmin(t / 0.004, (0.09 - t) / 0.03));
			s[i] = (int16_t)(fmax(-1, fmin(1, v)) * 26000);
		}
		struct { char a[4]; uint32_t l; char b[8]; uint32_t c; uint16_t f, ch; uint32_t r, by; uint16_t al, bi; char d[4]; uint32_t n; } h = { .l = 36 + n * 2, .c = 16, .f = 1, .ch = 1, .r = R, .by = R * 2, .al = 2, .bi = 16, .n = n * 2 };
		memcpy(h.a, "RIFF", 4); memcpy(h.b, "WAVEfmt ", 8); memcpy(h.d, "data", 4);
		FILE *f = fopen(p, "wb"); if (f) { fwrite(&h, 44, 1, f); fwrite(s, 2, n, f); fclose(f); } g_free(s);
	}
	const char *av[] = { "/bin/sh", "-c", "pw-play \"$0\" 2>/dev/null || paplay \"$0\" 2>/dev/null || aplay -q \"$0\" 2>/dev/null", p, NULL };
	g_spawn_async(NULL, (char **)av, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL); g_free(p);
}

/* ---------- the pictures taken ---------- */

static struct found { char *p; time_t t; } fl[SHOTS * 2];
static int newest(const void *a, const void *b) { const struct found *x = a, *y = b; return x->t < y->t ? 1 : x->t > y->t ? -1 : -strcmp(x->p, y->p); }
static void shots_load(void) {
	for (int i = 0; i < n_shots; i++) { g_free(shots[i].path); if (shots[i].th) cairo_surface_destroy(shots[i].th); }
	memset(shots, 0, sizeof shots); n_shots = 0; full_of = -1; if (full) { cairo_surface_destroy(full); full = NULL; }
	char *d = booth_dir(); GDir *g = g_dir_open(d, 0, NULL); int n = 0; const char *e;
	while (g && n < SHOTS * 2 && (e = g_dir_read_name(g))) { if (!g_str_has_suffix(e, ".jpg")) continue; struct stat st; char *p = g_build_filename(d, e, NULL); if (stat(p, &st)) { g_free(p); continue; } fl[n].p = p; fl[n++].t = st.st_mtime; }
	if (g) g_dir_close(g);
	g_free(d);
	qsort(fl, n, sizeof *fl, newest);
	for (int i = 0; i < n; i++) if (i < SHOTS) shots[n_shots++].path = fl[i].p; else g_free(fl[i].p);
}
static cairo_surface_t *load(const char *path, int w, int h) {                 /* at most w x h */
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(path, w, h, TRUE, NULL); if (!pb) return NULL;
	int pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb), nc = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb); const guchar *s = gdk_pixbuf_read_pixels(pb);
	cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_RGB24, pw, ph); unsigned char *d = cairo_image_surface_get_data(o); int st = cairo_image_surface_get_stride(o);
	for (int y = 0; d && y < ph; y++) for (int x = 0; x < pw; x++) { const guchar *q = s + (size_t)y * rs + x * nc; ((uint32_t *)(d + (size_t)y * st))[x] = (uint32_t)q[0] << 16 | (uint32_t)q[1] << 8 | q[2]; }
	cairo_surface_mark_dirty(o); g_object_unref(pb); return o;
}
static void save_picture(const struct frame *f) {
	char *d = booth_dir(), when[40]; time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm); strftime(when, sizeof when, "%Y-%m-%d at %H.%M", &tm); bool ok = false;
	if (g_mkdir_with_parents(d, 0755) == 0) for (int i = 1; i < 200 && !ok; i++) {
		char *n = i == 1 ? g_strdup_printf("%s/Photo on %s.jpg", d, when) : g_strdup_printf("%s/Photo on %s #%d.jpg", d, when, i);
		if (access(n, F_OK)) { ok = frame_jpeg(f, n); if (!ok && access(n, F_OK)) i = 200; }
		g_free(n);
	}
	g_free(d); if (ok) shots_load(); else say("The picture could not be saved. Check that there is room in your Pictures folder.");
	strip_x = 0;
}
static bool as_account(const char *path) {                                     /* the middle square, to ~/.face, as User Accounts does; and the logon screen's copy */
	GdkPixbuf *p = gdk_pixbuf_new_from_file(path, NULL); if (!p) return false;
	int w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p), m = w < h ? w : h; GdkPixbuf *q = gdk_pixbuf_new_subpixbuf(p, (w - m) / 2, (h - m) / 2, m, m), *s = gdk_pixbuf_scale_simple(q, 128, 128, GDK_INTERP_HYPER);
	char *a = g_build_filename(g_get_home_dir(), ".face", NULL), *b = g_strconcat(a, ".icon", NULL), *tmp = g_strconcat(a, ".new", NULL); bool ok = s && gdk_pixbuf_save(s, tmp, "png", NULL, NULL);
	struct passwd *pw = getpwuid(getuid()); bool own = pw && !strcmp(pw->pw_dir, g_get_home_dir());      /* a borrowed $HOME (a test) does not change the logon screen */
	if (ok) {
		const char *av[] = { "/bin/sh", "-c", "cp \"$0\" \"$1\" && mv -f \"$0\" \"$2\" || exit 1; F=/var/lib/wayhorn/faces; [ -n \"$3\" ] && [ -d $F ] && t=$(mktemp $F/.XXXXXX) && cat \"$2\" > \"$t\" && chmod 644 \"$t\" && { mv -fT \"$t\" \"$F/$3\" || rm -f \"$t\"; }; exit 0", tmp, b, a, own ? g_get_user_name() : "", NULL }; int st = 1;
		ok = g_spawn_sync(NULL, (char **)av, NULL, 0, NULL, NULL, NULL, NULL, &st, NULL) && st == 0;
	}
	g_free(a); g_free(b); g_free(tmp); if (s) g_object_unref(s); g_object_unref(q); g_object_unref(p); return ok;
}
static bool as_wall(const char *path) {
	char *p = g_build_filename(g_get_user_config_dir(), "wayhorn", "wallpaper", NULL); FILE *f = fopen(p, "w"); g_free(p); if (!f) return false;
	fprintf(f, "path=%s\nmode=fill\n", path); return !fclose(f);
}

/* ---------- the camera ---------- */

static void open_camera(int want) {
	if (source) { cam_start(source); return; }
	n_cams = cam_list(cams, 8); cam_i = want;
	if (want < 0 || want >= n_cams) { cam_i = -1; for (int i = 0; i < n_cams; i++) if (cam_name[0] && !strcmp(cams[i].name, cam_name)) cam_i = i; if (cam_i < 0 && n_cams) cam_i = 0; }
	raw.w = 0;
	if (cam_i < 0) { cam_stop(); snprintf(cam_msg, sizeof cam_msg, "No camera was found. Connect one, then try again."); return; }
	snprintf(cam_msg, sizeof cam_msg, "Starting the camera..."); cam_start(cams[cam_i].path);
}
static void mirror(const struct frame *s, struct frame *o) {
	if (!frame_size(o, s->w, s->h)) return;
	for (int y = 0; y < s->h; y++) { const uint32_t *a = s->px + (size_t)y * s->w; uint32_t *b = o->px + (size_t)y * s->w; for (int x = 0; x < s->w; x++) b[x] = a[s->w - 1 - x]; }
}
static int page_fx(int k) { static const int p[2][9] = { { E_SEPIA, E_BW, E_GLOW, E_COMIC, E_NORMAL, E_PENCIL, E_THERMAL, E_XRAY, E_POP }, { E_BULGE, E_DENT, E_TWIRL, E_SQUEEZE, E_NORMAL, E_MIRROR, E_TUNNEL, E_FISH, E_STRETCH } }; return p[page][k]; }
static void make_grid(void) {                                                  /* nine small mirrors, each a third of the picture */
	int tw = raw.w / 3, th = raw.h / 3; if (!frame_size(&tile, tw, th) || !frame_size(&mir, tw, th) || !frame_size(&grid, tw * 3, th * 3)) return;
	for (int y = 0; y < th; y++) for (int x = 0; x < tw; x++) tile.px[(size_t)y * tw + tw - 1 - x] = raw.px[(size_t)(y * 3 + 1) * raw.w + x * 3 + 1];
	for (int k = 0; k < 9; k++) { fx_apply(page_fx(k), tile.px, mir.px, tw, th); for (int y = 0; y < th; y++) memcpy(grid.px + (size_t)(k / 3 * th + y) * grid.w + k % 3 * tw, mir.px + (size_t)y * tw, (size_t)tw * 4); }
	grid_ok = true;
}
static void new_frame(void) {
	if (!cam_take(&raw)) return;
	if (mode == GRID) make_grid();
	else if (mode == LIVE) { mirror(&raw, &mir); if (frame_size(&show, raw.w, raw.h)) fx_apply(fx, mir.px, show.px, raw.w, raw.h); }
	video_dirty = mode != VIEW;
}
static void snap(void) {                                                       /* what the mirror shows, or as the others see you ("Flip new pictures" off) */
	if (!raw.w) return;
	static struct frame out; const struct frame *src = &show;
	if (!flip) { if (!frame_size(&out, raw.w, raw.h)) return; fx_apply(fx, raw.px, out.px, raw.w, raw.h); src = &out; }
	flash_at = mw_now(); noise(true);
	if (!four) { save_picture(src); count_n = 0; return; }
	int g = src->w / 80, w = src->w, h = src->h, cw = (w - 3 * g) / 2, ch = (h - 3 * g) / 2;      /* four on one sheet, white between them */
	if (!quad_n) { if (!frame_size(&quad, w, h)) return; memset(quad.px, 0xff, (size_t)w * h * 4); }
	if (quad.w == w && quad.h == h) { int x0 = g + (quad_n % 2) * (cw + g), y0 = g + (quad_n / 2) * (ch + g); for (int y = 0; y < ch; y++) for (int x = 0; x < cw; x++) {
		int sx = x * 2, sy = y * 2; const uint32_t *p = src->px + (size_t)sy * w + sx; uint32_t a = p[0], b = p[1], c = p[w], d = p[w + 1];
		quad.px[(size_t)(y0 + y) * w + x0 + x] = ((a >> 2 & 0x3f3f3f) + (b >> 2 & 0x3f3f3f) + (c >> 2 & 0x3f3f3f) + (d >> 2 & 0x3f3f3f)); } }
	if (++quad_n < 4) next_at = mw_now() + 900; else { next_at = 0; quad_n = 0; count_n = 0; save_picture(&quad); }
}
static void countdown(void) { if (count_n || next_at || !raw.w || cam_msg[0]) return; count_n = 3; count_at = mw_now(); quad_n = 0; noise(false); redraw(); }
static void stop_count(void) { count_n = 0; next_at = 0; quad_n = 0; redraw(); }
static void tick(void) {
	long t = mw_now();
	if (count_n > 0 && t - count_at >= 1000) { count_at = t; if (--count_n) noise(false); else snap(); redraw(); }
	if (next_at && t >= next_at) { next_at = 0; snap(); redraw(); }
	if (flash_at) { redraw(); if (t - flash_at > 450) flash_at = 0; }
	if (toast_until && t >= toast_until) { toast_until = 0; redraw(); }
}
static int wait_ms(void) {
	long t = mw_now(), w = -1; if (flash_at) return 16;
	if (count_n > 0) w = count_at + 1000 - t;
	if (next_at && (w < 0 || next_at - t < w)) w = next_at - t;
	if (toast_until && (w < 0 || toast_until - t < w)) w = toast_until - t;
	return w < 0 && !count_n && !next_at && !toast_until ? -1 : w < 0 ? 0 : (int)w + 1;
}

/* ---------- drawing ---------- */

static struct rect area(void) { return (struct rect){ 0, BAND_H, G.w, G.h - BAND_H - BB_H - STRIP_H }; }
static struct rect fit(int w, int h) { struct rect a = area(); double k = fmin((a.w - 16) / w, (a.h - 16) / h), nw = floor(w * k), nh = floor(h * k); return (struct rect){ floor(a.x + (a.w - nw) / 2), floor(a.y + (a.h - nh) / 2), nw, nh }; }
static struct rect tile_rect(int k) { struct rect r = fit(raw.w ? raw.w : 16, raw.w ? raw.h : 9); double x0 = r.x + round(r.w * (k % 3) / 3), x1 = r.x + round(r.w * (k % 3 + 1) / 3), y0 = r.y + round(r.h * (k / 3) / 3), y1 = r.y + round(r.h * (k / 3 + 1) / 3); return (struct rect){ x0, y0, x1 - x0, y1 - y0 }; }
static void rr(cairo_t *cr, double x, double y, double w, double h, double r) { cairo_new_sub_path(cr); cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2); cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 1.5 * M_PI); cairo_close_path(cr); }
static void col(cairo_t *cr, int r, int g, int b, double a) { (cairo_set_source_rgba)(cr, r / 255., g / 255., b / 255., a); }          /* never darkened: these are dark already */
static void grad(cairo_t *cr, double y0, double y1, const double (*s)[5], int n) { cairo_pattern_t *p = cairo_pattern_create_linear(0, y0, 0, y1); for (int i = 0; i < n; i++) (cairo_pattern_add_color_stop_rgba)(p, s[i][0], s[i][1] / 255, s[i][2] / 255, s[i][3] / 255, s[i][4]); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p); }
static void white(cairo_t *cr, const char *s, double x, double y, double w, int al, double a) { ui_dark_text(false); ui_text(cr, F, s, x, y, w, al, 1, 1, 1, a, false); ui_dark_text(ui_dark()); }
static void picture(cairo_t *cr, cairo_surface_t *s, struct rect r) {
	int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s); cairo_save(cr); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_clip(cr); cairo_translate(cr, r.x, r.y); cairo_scale(cr, r.w / w, r.h / h);
	cairo_set_source_surface(cr, s, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); cairo_paint(cr); cairo_restore(cr);
}
static void frame_draw(cairo_t *cr, struct frame *f, struct rect r) { cairo_surface_t *s = cairo_image_surface_create_for_data((unsigned char *)f->px, CAIRO_FORMAT_RGB24, f->w, f->h, f->w * 4); picture(cr, s, r); cairo_surface_destroy(s); }

static void draw_video(cairo_t *cr) {                                          /* only this part is drawn for each frame of the camera */
	struct rect a = area(); cairo_rectangle(cr, a.x, a.y, a.w, a.h); static const double bg[2][5] = { { 0, 34, 40, 52, 1 }, { 1, 8, 10, 15, 1 } }; grad(cr, a.y, a.y + a.h, bg, 2);
	if (mode == VIEW && view_i >= 0 && view_i < n_shots) {
		if (full_of != view_i) { if (full) cairo_surface_destroy(full); full = load(shots[view_i].path, 1920, 1080); full_of = view_i; }
		if (full) picture(cr, full, fit(cairo_image_surface_get_width(full), cairo_image_surface_get_height(full))); else white(cr, "This picture cannot be shown.", 0, a.y + a.h / 2 - 10, a.w, 1, .8);
	} else if (cam_msg[0] || !raw.w) {
		white(cr, cam_msg[0] ? cam_msg : "Starting the camera...", 20, a.y + a.h / 2 - 24, a.w - 40, 1, .9);
	} else if (mode == GRID && grid_ok) {
		struct rect r = fit(raw.w, raw.h); frame_draw(cr, &grid, r);
		for (int k = 0; k < 9; k++) {
			struct rect t = tile_rect(k); int e = page_fx(k); bool hot = !menu_id && inr(t, px, py);
			cairo_rectangle(cr, t.x, t.y + t.h - 20, t.w, 20); col(cr, 0, 0, 0, .5); cairo_fill(cr); white(cr, fx_name[e], t.x + 2, t.y + t.h - 18, t.w - 4, 1, 1);
			cairo_rectangle(cr, t.x + 1, t.y + 1, t.w - 2, t.h - 2); cairo_set_line_width(cr, hot || e == fx ? 3 : 2); if (e == fx) col(cr, 90, 190, 255, 1); else if (hot) col(cr, 190, 230, 255, 1); else col(cr, 0, 0, 0, 1); cairo_stroke(cr);
		}
	} else if (show.w) {
		struct rect r = fit(show.w, show.h); frame_draw(cr, &show, r);
		if (next_at || quad_n) { char s[20]; snprintf(s, sizeof s, "%d of 4", quad_n); rr(cr, r.x + 10, r.y + 10, 64, 24, 5); col(cr, 0, 0, 0, .55); cairo_fill(cr); white(cr, s, r.x + 10, r.y + 13, 64, 1, 1); }
	}
	if (toast_until) { double w = fmin(ui_text_width(F, toast) + 32, a.w - 10), x = floor((a.w - w) / 2), y = a.y + a.h - 38; rr(cr, x, y, w, 26, 4); col(cr, 20, 30, 48, .92); cairo_fill(cr); white(cr, toast, x + 4, y + 4, w - 8, 1, 1); }
}
static struct { double x, w; } bi[4];
static const struct { const char *t; bool menu; int id; } band[4] = { { "Camera", true, M_CAM }, { "Set As", true, M_SET }, { "Open Folder", false, B_OPEN }, { "Delete", false, B_DEL } };
static bool can_band(int k) { return k == 0 || k == 2 || (mode == VIEW && view_i >= 0); }
static void draw_band(cairo_t *cr) {
	bool cl = ui_classic();
	if (cl) { ui_set_face(cr); cairo_rectangle(cr, 0, 0, G.w, BAND_H); cairo_fill(cr); }
	else if (plex_style()) plex_blue(cr, 0, 0, G.w, BAND_H, BAND_H);
	else { cairo_rectangle(cr, 0, 0, G.w, BAND_H); static const double s[6][5] = { { 0, 92, 102, 136, 1 }, { .49, 53, 58, 69, 1 }, { .5, 15, 15, 20, 1 }, { .76, 15, 15, 20, 1 }, { .95, 76, 94, 139, 1 }, { 1, 76, 94, 139, 1 } }; grad(cr, 0, BAND_H, s, 6); col(cr, 170, 181, 208, .5); cairo_rectangle(cr, 0, 1, G.w, 1); cairo_fill(cr); }
	double x = 14;
	for (int k = 0; k < 4; k++) {
		double tw = ui_text_width(F, band[k].t); bi[k].x = x; bi[k].w = tw + 20 + (band[k].menu ? 14 : 0); struct rect r = { x, 5, bi[k].w, 28 }; bool en = can_band(k), hot = en && (inr(r, px, py) || menu_id == band[k].id);
		if (hot && !cl) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 2); else if (hot) ui_classic_edge(cr, r.x, r.y, r.w, r.h, 0, false);
		double a = en ? 1 : .4; if (cl) ui_text(cr, F, band[k].t, x + 10, 10, tw + 4, 0, 0, 0, 0, a, false); else white(cr, band[k].t, x + 10, 10, tw + 4, 0, a);
		if (band[k].menu) { double ax = x + 10 + tw + 7; cairo_move_to(cr, ax, 17); cairo_rel_line_to(cr, 7, 0); cairo_rel_line_to(cr, -3.5, 4); cairo_close_path(cr); col(cr, cl ? 0 : 255, cl ? 0 : 255, cl ? 0 : 255, a); cairo_fill(cr); }
		if (en) add_hit(r, band[k].id);
		x += bi[k].w + 10;
	}
	const char *t = mode == VIEW && view_i >= 0 && view_i < n_shots ? strrchr(shots[view_i].path, '/') + 1 : fx != E_NORMAL ? fx_name[fx] : ""; char nm[120]; snprintf(nm, sizeof nm, "%.110s", t); char *dot = strrchr(nm, '.'); if (dot && mode == VIEW) *dot = 0;
	if (G.w - 16 - x > 60) { if (cl) ui_text(cr, F, nm, x, 10, G.w - 16 - x, 2, 0, 0, 0, 1, false); else white(cr, nm, x, 10, G.w - 16 - x, 2, .85); }
}
static void draw_strip(cairo_t *cr) {
	double y = G.h - BB_H - STRIP_H; cairo_set_source_rgb(cr, .933, .953, .980); cairo_rectangle(cr, 0, y, G.w, STRIP_H); cairo_fill(cr);
	if (!n_shots) { ui_text(cr, F, "The pictures you take appear here.", 0, y + 32, G.w, 1, .35, .4, .48, 1, false); return; }
	double total = 10 + n_shots * (TH_W + 8), mx = fmax(0, total - G.w); if (strip_x > mx) strip_x = mx; if (strip_x < 0) strip_x = 0;
	for (int i = 0; i < n_shots; i++) {
		double x = 10 + i * (TH_W + 8) - strip_x; if (x > G.w) break; if (x + TH_W < 0) continue;
		struct rect r = { x - 3, y + 8, TH_W + 6, TH_H + 6 }; bool sel = mode == VIEW && view_i == i, hot = !menu_id && inr(r, px, py);
		if (sel || hot) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, sel);
		if (!shots[i].tried) { shots[i].tried = true; shots[i].th = load(shots[i].path, TH_W, TH_H - 2); }
		if (shots[i].th) { int w = cairo_image_surface_get_width(shots[i].th), h = cairo_image_surface_get_height(shots[i].th); double tx = floor(x + (TH_W - w) / 2.0), ty = floor(y + 11 + (TH_H - h) / 2.0); cairo_set_source_surface(cr, shots[i].th, tx, ty); cairo_paint(cr); cairo_rectangle(cr, tx - .5, ty - .5, w + 1, h + 1); cairo_set_line_width(cr, 1); col(cr, 90, 105, 125, .7); cairo_stroke(cr); }
		if (B_SHOT0 + i < B_ITEM0) add_hit(r, B_SHOT0 + i);
	}
}
static void camera_glyph(cairo_t *cr, double cx, double cy, double k) { rr(cr, cx - 9 * k, cy - 5 * k, 18 * k, 12 * k, 2 * k); cairo_rectangle(cr, cx - 4 * k, cy - 8 * k, 8 * k, 4 * k); cairo_fill(cr); }
static void draw_bottom(cairo_t *cr) {
	double bt = G.h - BB_H, pw = 340, pl = floor((G.w - pw) / 2), pt = bt + 12, ph = 38, mid = pt + ph / 2;
	if (ui_classic()) { ui_set_face(cr); cairo_rectangle(cr, 0, bt, G.w, BB_H); cairo_fill(cr); }
	col(cr, 149, 158, 166, 1); cairo_rectangle(cr, 0, bt, G.w, 1); cairo_fill(cr);
	rr(cr, pl, pt, pw, ph, ph / 2); static const double s[4][5] = { { 0, 214, 227, 243, .92 }, { .48, 148, 171, 201, .92 }, { .5, 104, 131, 168, .92 }, { 1, 160, 194, 228, .92 } }; cairo_path_t *p = cairo_copy_path(cr); grad(cr, pt, pt + ph, s, 4); cairo_append_path(cr, p); cairo_path_destroy(p); col(cr, 24, 36, 58, .8); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	rr(cr, pl + 1.5, pt + 1.5, pw - 3, ph - 3, ph / 2 - 1.5); col(cr, 255, 255, 255, .45); cairo_stroke(cr);
	if (count_n > 0) {                                                      /* 3 - 2 - 1 where the buttons were */
		for (int i = 0; i < 4; i++) { double x = pl + 80 + i * 60; bool now = 3 - count_n == i; cairo_arc(cr, x, mid, now ? 15 : 11, 0, 2 * M_PI); if (now) col(cr, 206, 28, 20, 1); else col(cr, 30, 44, 68, .55); cairo_fill(cr); col(cr, 255, 255, 255, 1);
			if (i == 3) camera_glyph(cr, x, mid + .5, .75); else { char d[2] = { (char)('3' - i), 0 }; ui_dark_text(false); ui_text(cr, now ? "Segoe UI Bold 13" : "Segoe UI 9", d, x - 15, mid - (now ? 13 : 8), 30, 1, 1, 1, 1, 1, false); ui_dark_text(ui_dark()); } }
		return;
	}
	for (int i = 0; i < 2; i++) {                                           /* one picture, four pictures */
		struct rect r = { pl + 26 + i * 40, pt + 6, 34, 26 }; bool on = four == i, hot = !menu_id && inr(r, px, py); double cx = r.x + 17, cy = r.y + 13;
		if (on || hot) { rr(cr, r.x, r.y, r.w, r.h, 4); col(cr, on ? 20 : 255, on ? 50 : 255, on ? 96 : 255, on ? .6 : .35); cairo_fill(cr); }
		if (on) col(cr, 255, 255, 255, 1); else col(cr, 26, 40, 66, .95);
		if (!i) cairo_rectangle(cr, cx - 9, cy - 7, 18, 14); else for (int k = 0; k < 4; k++) cairo_rectangle(cr, cx - 9 + k % 2 * 10, cy - 7 + k / 2 * 8, 8, 6);
		cairo_fill(cr); add_hit(r, i ? B_FOUR : B_ONE);
	}
	struct rect o = { pl + pw / 2 - 24, mid - 24, 48, 48 }; bool ready = (raw.w && !cam_msg[0]) || mode == VIEW, hot = ready && !menu_id && inr(o, px, py); double cx = o.x + 24, r = 23;
	cairo_arc(cr, cx, mid, r + 1.5, 0, 2 * M_PI); col(cr, 20, 28, 44, .9); cairo_fill(cr); cairo_arc(cr, cx, mid, r, 0, 2 * M_PI); col(cr, 225, 232, 242, 1); cairo_fill(cr);
	cairo_pattern_t *g = cairo_pattern_create_radial(cx, mid + 14, 2, cx, mid, r); bool dn = pressed == B_ORB && mouse_down; double q = !ready ? .45 : dn ? .75 : hot ? 1.18 : 1;
	(cairo_pattern_add_color_stop_rgb)(g, 0, fmin(1, 1.0 * q), .42 * q, .28 * q); (cairo_pattern_add_color_stop_rgb)(g, 1, .62 * q, .03 * q, .02 * q); cairo_arc(cr, cx, mid, r - 2.5, 0, 2 * M_PI); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	col(cr, 255, 255, 255, ready ? 1 : .6); camera_glyph(cr, cx, mid + 1, 1); cairo_arc(cr, cx, mid + 2, 3.6, 0, 2 * M_PI); col(cr, 170, 24, 16, 1); cairo_fill(cr);
	cairo_save(cr); cairo_arc(cr, cx, mid, r - 3, 0, 2 * M_PI); cairo_clip(cr); cairo_save(cr); cairo_translate(cr, cx, mid - 14); cairo_scale(cr, 1.25, .75); cairo_arc(cr, 0, 0, 17, 0, 2 * M_PI); cairo_restore(cr); col(cr, 255, 255, 255, .28); cairo_fill(cr); cairo_restore(cr);
	if (ready) add_hit(o, B_ORB);
	if (mode == GRID) for (int i = 0; i < 2; i++) { struct rect a = { pl + 210 + (i ? 88 : 0), pt + 6, 24, 26 }; bool h = !menu_id && inr(a, px, py), en = page != i; double ax = a.x + 12; if (en && h) { rr(cr, a.x, a.y, a.w, a.h, 4); col(cr, 255, 255, 255, .35); cairo_fill(cr); }
		cairo_move_to(cr, ax + (i ? -4 : 4), mid - 6); cairo_line_to(cr, ax + (i ? 5 : -5), mid); cairo_line_to(cr, ax + (i ? -4 : 4), mid + 6); cairo_close_path(cr); col(cr, 26, 40, 66, en ? .95 : .3); cairo_fill(cr); if (en) add_hit(a, i ? B_NEXT : B_PREV); }
	struct rect e = { pl + 236, pt + 6, mode == GRID ? 60 : 78, 26 }; bool h = !menu_id && inr(e, px, py), on = mode == GRID;
	if (on || h) { rr(cr, e.x, e.y, e.w, e.h, 4); col(cr, on ? 20 : 255, on ? 50 : 255, on ? 96 : 255, on ? .6 : .35); cairo_fill(cr); }
	ui_dark_text(false); ui_text(cr, "Segoe UI Semibold 9", "Effects", e.x, e.y + 4, e.w, 1, on ? 1 : .08, on ? 1 : .13, on ? 1 : .24, 1, false); ui_dark_text(ui_dark()); add_hit(e, B_FX);
}
static void draw_menu(cairo_t *cr) {
	double x = menu_x, y = BAND_H - 4, h = 6 + n_mi * 24; n_hits = 0;                       /* the rest waits */
	if (ui_menu_shadows()) for (int i = 4; i > 0; i--) { rr(cr, x + 2, y + 2, menu_w + i, h + i, 3); col(cr, 0, 0, 0, .06); cairo_fill(cr); }
	cairo_set_source_rgb(cr, .945, .945, .945); cairo_rectangle(cr, x, y, menu_w, h); cairo_fill(cr); cairo_rectangle(cr, x + .5, y + .5, menu_w - 1, h - 1); cairo_set_line_width(cr, 1); cairo_set_source_rgb(cr, .6, .6, .6); cairo_stroke(cr);
	for (int i = 0; i < n_mi; i++) {
		struct rect r = { x + 3, y + 3 + i * 24, menu_w - 6, 24 }; bool hot = !mi[i].off && inr(r, px, py); if (hot) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 0);
		if (mi[i].on) { double k = ui_dark() ? .9 : .1; (cairo_set_source_rgb)(cr, k, k, k); cairo_set_line_width(cr, 2); cairo_move_to(cr, r.x + 8, r.y + 12); cairo_rel_line_to(cr, 3, 4); cairo_rel_line_to(cr, 6, -8); cairo_stroke(cr); }
		ui_text(cr, F, mi[i].t, r.x + 28, r.y + 4, r.w - 32, 0, 0, 0, 0, mi[i].off ? .45 : 1, false); if (!mi[i].off) add_hit(r, B_ITEM0 + mi[i].id);
	}
}
static void draw(cairo_t *cr) {
	ui_dark_text(ui_dark()); cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_paint(cr); cairo_set_operator(cr, CAIRO_OPERATOR_OVER);      /* clear at the bottom: the frame's glass */
	draw_band(cr); draw_video(cr);
	if (mode == GRID && grid_ok && !cam_msg[0]) for (int k = 0; k < 9; k++) add_hit(tile_rect(k), B_FX0 + k);
	struct rect a = area();
	if (cam_msg[0] && mode != VIEW && strncmp(cam_msg, "Starting", 8)) button(cr, B_RETRY, "Try Again", floor(a.w / 2 - 45), a.y + floor(a.h / 2) + 6, 90, true);
	draw_strip(cr); draw_bottom(cr); if (menu_id) draw_menu(cr);
	if (flash_at) { double t = (mw_now() - flash_at) / 450.0; if (t < 1) { col(cr, 255, 255, 255, t < .2 ? 1 : 1 - (t - .2) / .8); cairo_paint(cr); } }
}

/* ---------- buffers: one picture kept here, copied into whichever of three is free; for a camera frame only its part ---------- */

static struct pbuf { struct wl_buffer *b; uint8_t *d; bool busy, all; } pb[3]; static size_t pb_size; static cairo_surface_t *master; static bool waiting;
static void pb_release(void *d, struct wl_buffer *b) { (void)b; ((struct pbuf *)d)->busy = false; }
static const struct wl_buffer_listener pb_listener = { .release = pb_release };
static void bufs_drop(void) { for (int i = 0; i < 3; i++) if (pb[i].b) { wl_buffer_destroy(pb[i].b); munmap(pb[i].d, pb_size); pb[i] = (struct pbuf){ 0 }; } if (master) { cairo_surface_destroy(master); master = NULL; } }
static bool bufs_make(void) {
	int st = G.w * 4; pb_size = (size_t)st * G.h; master = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, G.w, G.h); if (cairo_surface_status(master)) return false;
	for (int i = 0; i < 3; i++) {
		int fd = memfd_create("wayhorn-photobooth", MFD_CLOEXEC); if (fd < 0) return false; if (ftruncate(fd, pb_size) < 0) { close(fd); return false; }
		void *d = mmap(NULL, pb_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); if (d == MAP_FAILED) { close(fd); return false; }
		struct wl_shm_pool *p = wl_shm_create_pool(G.shm, fd, pb_size); pb[i].b = wl_shm_pool_create_buffer(p, 0, G.w, G.h, st, WL_SHM_FORMAT_ARGB8888); wl_shm_pool_destroy(p); close(fd);
		pb[i].d = d; pb[i].all = true; pb[i].busy = false; wl_buffer_add_listener(pb[i].b, &pb_listener, &pb[i]);
	}
	return true;
}
static void mw_paint(void) {
	if (!G.configured) return;
	if (!master) { if (!bufs_make()) { G.running = false; return; } G.dirty = true; }
	struct pbuf *b = NULL; for (int i = 0; i < 3; i++) if (!pb[i].busy) { b = &pb[i]; break; }
	waiting = !b; if (!b) return;                                            /* the compositor still holds all three: at its next turn */
	bool all = G.dirty; if (!all && !video_dirty) return;
	cairo_t *cr = cairo_create(master);
	if (all) { n_hits = 0; draw(cr); }
	else { struct rect v = area(); cairo_rectangle(cr, v.x, v.y, v.w, v.h); cairo_clip(cr); draw_video(cr); if (menu_id) draw_menu(cr); }
	cairo_destroy(cr); cairo_surface_flush(master); G.dirty = false; video_dirty = false;
	if (all) for (int i = 0; i < 3; i++) pb[i].all = true;
	int st = G.w * 4; struct rect a = area(); const uint8_t *m = cairo_image_surface_get_data(master); int y0 = b->all ? 0 : (int)a.y, y1 = b->all ? G.h : (int)(a.y + a.h);
	memcpy(b->d + (size_t)y0 * st, m + (size_t)y0 * st, (size_t)(y1 - y0) * st); b->all = false; b->busy = true;
	wl_surface_attach(G.surface, b->b, 0, 0); if (all) wl_surface_damage_buffer(G.surface, 0, 0, G.w, G.h); else wl_surface_damage_buffer(G.surface, 0, (int)a.y, G.w, (int)a.h);
	wl_surface_commit(G.surface);
}
static void on_resize(int w, int h) { G.w = w < 560 ? 560 : w; G.h = h < 440 ? 440 : h; bufs_drop(); redraw(); }

/* ---------- what the buttons do ---------- */

static void item(const char *t, int id, bool on, bool off) { if (n_mi < 14) { snprintf(mi[n_mi].t, sizeof mi[0].t, "%s", t); mi[n_mi].id = id; mi[n_mi].on = on; mi[n_mi++].off = off; } }
static void menu(int id, int k) {
	if (menu_id == id) { menu_id = 0; redraw(); return; }
	menu_id = id; n_mi = 0; menu_x = bi[k].x; menu_w = 0;
	if (id == M_CAM) {
		if (!source) n_cams = cam_list(cams, 8);
		for (int i = 0; i < n_cams; i++) { char t[80]; snprintf(t, sizeof t, "%s%s", cams[i].name, cams[i].grabber ? " (video capture)" : ""); item(t, A_CAM0 + i, cam_i >= 0 && !strcmp(cams[i].path, cam.path), false); }
		if (!n_cams) item("No camera", 9, false, true);
		item("Flip new pictures, as in a mirror", A_FLIP, flip, false); item("Play sounds", A_SOUND, sound, false);
	} else { item("Account Picture", A_ACCOUNT, false, false); item("Desktop Background", A_WALL, false, false); item("Open in Photo Gallery", A_GALLERY, false, false); }
	for (int i = 0; i < n_mi; i++) menu_w = fmax(menu_w, ui_text_width(F, mi[i].t) + 52);
	redraw();
}
static void set_mode(int m) { mode = m; if (m != VIEW) view_i = -1; if (raw.w) { if (m == GRID) make_grid(); if (m == LIVE) { mirror(&raw, &mir); if (frame_size(&show, raw.w, raw.h)) fx_apply(fx, mir.px, show.px, raw.w, raw.h); } } redraw(); }
static void view_shot(int i) { if (i < 0 || i >= n_shots) return; stop_count(); view_i = i; mode = VIEW; double x = 10 + i * (TH_W + 8); if (x - strip_x < 10) strip_x = x - 10; if (x + TH_W + 10 - strip_x > G.w) strip_x = x + TH_W + 10 - G.w; redraw(); }
static void remove_shot(void) {
	if (mode != VIEW || view_i < 0 || view_i >= n_shots) return;
	GFile *f = g_file_new_for_path(shots[view_i].path); bool ok = g_file_trash(f, NULL, NULL); g_object_unref(f); if (!ok) { say("The picture could not be moved to the Recycle Bin."); return; }
	int k = view_i; shots_load(); say("Moved to the Recycle Bin."); if (!n_shots) set_mode(LIVE); else view_shot(k < n_shots ? k : n_shots - 1);
}
static void choose(int a) {
	const char *p = mode == VIEW && view_i >= 0 && view_i < n_shots ? shots[view_i].path : NULL;
	if (a < 8 && a < n_cams) { snprintf(cam_name, sizeof cam_name, "%s", cams[a].name); open_camera(a); set_mode(LIVE); }
	else if (a == A_FLIP) flip = !flip; else if (a == A_SOUND) sound = !sound;
	else if (a == A_ACCOUNT && p) say(as_account(p) ? "This is your account picture now." : "The account picture could not be changed.");
	else if (a == A_WALL && p) say(as_wall(p) ? "This is your desktop background now." : "The desktop background could not be changed.");
	else if (a == A_GALLERY && p) run("wayhorn-photos", p);
	if (a < 20) cfg_save();
}
static void on_hit(int id) {
	focus_id = 0;                                                            /* Space is always the shutter */
	if (id >= B_ITEM0) { menu_id = 0; choose(id - B_ITEM0); redraw(); return; }
	if (id == M_CAM) menu(id, 0); else if (id == M_SET) menu(id, 1);
	else if (id == B_ORB) { if (mode == LIVE) countdown(); else set_mode(LIVE); }
	else if (id == B_ONE || id == B_FOUR) { stop_count(); four = id == B_FOUR; cfg_save(); }
	else if (id == B_FX) { stop_count(); set_mode(mode == GRID ? LIVE : GRID); }
	else if (id == B_PREV || id == B_NEXT) { page = id == B_NEXT; if (raw.w) make_grid(); }
	else if (id == B_OPEN) { char *d = booth_dir(); g_mkdir_with_parents(d, 0755); run("wayhorn-explorer", d); g_free(d); }
	else if (id == B_DEL) remove_shot();
	else if (id == B_RETRY) open_camera(-1);
	else if (id >= B_FX0 && id < B_FX0 + 9) { fx = page_fx(id - B_FX0); set_mode(LIVE); }
	else if (id >= B_SHOT0) view_shot(id - B_SHOT0);
	redraw();
}
static bool on_key(xkb_keysym_t s, const char *t, bool ctrl) {
	(void)t; (void)ctrl;
	if (s == XKB_KEY_Escape) { if (menu_id) menu_id = 0; else if (count_n || next_at) stop_count(); else if (mode != LIVE) set_mode(LIVE); }
	else if (menu_id) return true;
	else if (s == XKB_KEY_space || s == XKB_KEY_Return || s == XKB_KEY_KP_Enter) on_hit(B_ORB);
	else if (s == XKB_KEY_e || s == XKB_KEY_E) on_hit(B_FX);
	else if (s == XKB_KEY_1) on_hit(B_ONE); else if (s == XKB_KEY_4) on_hit(B_FOUR);
	else if (s == XKB_KEY_Delete) remove_shot();
	else if (s == XKB_KEY_Left || s == XKB_KEY_Right) { int d = s == XKB_KEY_Right ? 1 : -1; if (mode == GRID) on_hit(d > 0 ? B_NEXT : B_PREV); else if (mode == VIEW) view_shot(view_i + d); else if (n_shots && d > 0) view_shot(0); }
	return true;
}

static void on_wheel(double v) { if (py >= G.h - BB_H - STRIP_H && py < G.h - BB_H) { strip_x += v * 5; redraw(); } }
static bool on_outside(void) { if (!menu_id) return false; menu_id = 0; redraw(); return true; }

int main(int argc, char **argv) {
	for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--source") && i + 1 < argc) source = argv[++i]; else if (!strcmp(argv[i], "--check")) { cam.efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK); return cam_check(); } else { printf("usage: wayhorn-photobooth [--check | --source FILE.mjpeg]\n"); return strcmp(argv[i], "--help") != 0; }
	signal(SIGCHLD, SIG_DFL); ui_init(); cfg_load(); fx_tables(); cam.efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK); shots_load();
	if (!mw_connect()) return 1;
	mw_open("wayhorn-photobooth", "Wayhorn Photo Booth", 720, 640);
	xdg_toplevel_set_min_size(G.top, 560, 440); xdg_toplevel_set_max_size(G.top, 0, 0);
	open_camera(-1);
	while (G.running) {
		if (mw_turn(cam.efd, waiting ? 8 : wait_ms())) {
			eventfd_t v; eventfd_read(cam.efd, &v); new_frame(); char was[160]; memcpy(was, cam_msg, sizeof was);
			pthread_mutex_lock(&cam.mu); if (cam.err[0]) snprintf(cam_msg, sizeof cam_msg, "%s", cam.err); else if (raw.w) cam_msg[0] = 0; pthread_mutex_unlock(&cam.mu);
			if (strcmp(was, cam_msg)) { if (cam_msg[0]) { raw.w = 0; stop_count(); } redraw(); }
		}
		tick(); if (!G.dirty && video_dirty) mw_paint();
	}
	cam_stop(); return 0;
}
