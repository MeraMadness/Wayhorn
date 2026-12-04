#define _GNU_SOURCE
#include "thumbs.h"
#include <glib.h>
#include <math.h>
#include <stdint.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct thumbnailer { char *exec; char **mimes; };
static struct thumbnailer *tn; static int n_tn; static GMutex tn_lock;
static bool tn_loaded;

static void tn_scan(const char *dir) {
	GDir *d = g_dir_open(dir, 0, NULL); if (!d) return;
	const char *fn;
	while ((fn = g_dir_read_name(d))) {
		if (!g_str_has_suffix(fn, ".thumbnailer")) continue;
		char *path = g_build_filename(dir, fn, NULL);
		GKeyFile *kf = g_key_file_new();
		if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
			char *exec = g_key_file_get_string(kf, "Thumbnailer Entry", "Exec", NULL), *tryexec = g_key_file_get_string(kf, "Thumbnailer Entry", "TryExec", NULL);
			char *mt = g_key_file_get_string(kf, "Thumbnailer Entry", "MimeType", NULL);
			bool ok = exec && mt;
			if (ok && tryexec) { char *f = g_find_program_in_path(tryexec); ok = f != NULL; g_free(f); }
			if (ok) { tn = g_realloc(tn, (n_tn + 1) * sizeof *tn); tn[n_tn].exec = exec; tn[n_tn].mimes = g_strsplit(mt, ";", -1); n_tn++; exec = NULL; }
			g_free(exec); g_free(tryexec); g_free(mt);
		}
		g_key_file_free(kf); g_free(path);
	}
	g_dir_close(d);
}
static void tn_load(void) {
	if (tn_loaded) return;
	tn_loaded = true;
	char *ud = g_build_filename(g_get_user_data_dir(), "thumbnailers", NULL); tn_scan(ud); g_free(ud);
	for (const char *const *sd = g_get_system_data_dirs(); *sd; sd++) { char *d = g_build_filename(*sd, "thumbnailers", NULL); tn_scan(d); g_free(d); }
}
static const struct thumbnailer *tn_for(const char *ct) {
	for (int i = 0; i < n_tn; i++) for (char **m = tn[i].mimes; *m; m++) if (**m && !strcmp(*m, ct)) return &tn[i];
	return NULL;
}
static bool ffmpeg_ok(void) { static int v = -1; if (v < 0) { char *f = g_find_program_in_path("ffmpeg"); v = f != NULL; g_free(f); } return v; }

bool vt_thumb_can(const char *ct) {
	if (!ct) return false;
	if (g_str_has_prefix(ct, "image/")) return true;
	static struct { char ct[80]; bool can; } cache[96]; static int n; static GMutex lk;
	g_mutex_lock(&lk);
	for (int i = 0; i < n; i++) if (!strcmp(cache[i].ct, ct)) { bool r = cache[i].can; g_mutex_unlock(&lk); return r; }
	g_mutex_lock(&tn_lock); tn_load(); bool can = tn_for(ct) != NULL; g_mutex_unlock(&tn_lock);
	if (!can && g_str_has_prefix(ct, "video/") && ffmpeg_ok()) can = true;
	if (n < 96) { snprintf(cache[n].ct, sizeof cache[n].ct, "%s", ct); cache[n++].can = can; }
	g_mutex_unlock(&lk);
	return can;
}

/* run the thumbnailer's Exec line: %i the file, %u its URI, %o the output PNG, %s the size */
static bool run_thumbnailer(const char *exec, const char *path, const char *uri, const char *out, int size) {
	char **argv = NULL; int argc = 0;
	if (!g_shell_parse_argv(exec, &argc, &argv, NULL)) return false;
	GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(a, g_strdup("timeout")); g_ptr_array_add(a, g_strdup("25"));               /* a stuck thumbnailer must not hang the window */
	char sz[16]; snprintf(sz, sizeof sz, "%d", size);
	for (int i = 0; i < argc; i++) {
		GString *g = g_string_new(NULL);
		for (const char *c = argv[i]; *c; c++) {
			if (*c != '%' || !c[1]) { g_string_append_c(g, *c); continue; }
			c++;
			switch (*c) { case 'i': g_string_append(g, path); break; case 'u': g_string_append(g, uri); break; case 'o': g_string_append(g, out); break; case 's': g_string_append(g, sz); break; case '%': g_string_append_c(g, '%'); break; default: break; }
		}
		g_ptr_array_add(a, g_string_free(g, FALSE));
	}
	g_ptr_array_add(a, NULL); g_strfreev(argv);
	int status = 0; gboolean ok = g_spawn_sync(NULL, (char **)a->pdata, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, &status, NULL);
	g_ptr_array_free(a, TRUE);
	return ok && g_spawn_check_wait_status(status, NULL);
}
static bool ffmpeg_frame(const char *path, const char *out, int size) {
	char vf[96]; snprintf(vf, sizeof vf, "scale='min(%d,iw)':-2", size);
	char *argv[] = { "timeout", "25", "ffmpeg", "-nostdin", "-loglevel", "error", "-y", "-ss", "1", "-i", (char *)path, "-frames:v", "1", "-vf", vf, (char *)out, NULL };
	int status = 0; gboolean ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, &status, NULL);
	if (ok && g_spawn_check_wait_status(status, NULL) && g_file_test(out, G_FILE_TEST_EXISTS)) return true;
	/* a very short clip has no frame at one second */
	char *argv2[] = { "timeout", "25", "ffmpeg", "-nostdin", "-loglevel", "error", "-y", "-i", (char *)path, "-frames:v", "1", "-vf", vf, (char *)out, NULL };
	ok = g_spawn_sync(NULL, argv2, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, &status, NULL);
	return ok && g_spawn_check_wait_status(status, NULL) && g_file_test(out, G_FILE_TEST_EXISTS);
}

GdkPixbuf *vt_thumb_make(const char *path, const char *ct, time_t mtime, int size) {
	if (ct && g_str_has_prefix(ct, "image/")) {
		GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(path, size, size, TRUE, NULL);
		if (pb) return pb;
	}
	if (!ct) return NULL;
	g_mutex_lock(&tn_lock); tn_load(); const struct thumbnailer *t = tn_for(ct); char *exec = t ? g_strdup(t->exec) : NULL; g_mutex_unlock(&tn_lock);
	bool video = g_str_has_prefix(ct, "video/") && ffmpeg_ok();
	if (!exec && !video) return NULL;
	char *uri = g_filename_to_uri(path, NULL, NULL); if (!uri) { g_free(exec); return NULL; }
	char *md5 = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
	char *dir = g_build_filename(g_get_user_cache_dir(), "thumbnails", "large", NULL); g_mkdir_with_parents(dir, 0700);
	char *cache = g_strdup_printf("%s/%s.png", dir, md5), *tmp = g_strdup_printf("%s/%s.tmp.png", dir, md5);
	GdkPixbuf *pb = NULL;
	struct stat cs;
	if (g_stat(cache, &cs) == 0 && cs.st_mtime >= mtime) pb = gdk_pixbuf_new_from_file_at_scale(cache, size, size, TRUE, NULL);       /* made before, and still newer than the file */
	if (!pb) {
		g_unlink(tmp);
		bool ok = exec && run_thumbnailer(exec, path, uri, tmp, size);
		if (!ok || !g_file_test(tmp, G_FILE_TEST_EXISTS)) ok = video && ffmpeg_frame(path, tmp, size);
		if (ok && g_file_test(tmp, G_FILE_TEST_EXISTS)) { g_rename(tmp, cache); pb = gdk_pixbuf_new_from_file_at_scale(cache, size, size, TRUE, NULL); }
		g_unlink(tmp);
	}
	g_free(exec); g_free(uri); g_free(md5); g_free(dir); g_free(cache); g_free(tmp);
	return pb;
}

static void vt_rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}
cairo_surface_t *vt_surface_from_pixbuf(GdkPixbuf *pb) {
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	const guchar *src = gdk_pixbuf_get_pixels(pb);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	unsigned char *dst = cairo_image_surface_get_data(s); int ds = cairo_image_surface_get_stride(s);
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		const guchar *p = src + y * rs + x * n; unsigned a = n == 4 ? p[3] : 255;
		*((uint32_t *)(dst + y * ds) + x) = (a << 24) | ((p[0] * a / 255) << 16) | ((p[1] * a / 255) << 8) | (p[2] * a / 255);
	}
	cairo_surface_mark_dirty(s);
	return s;
}
void vt_draw_thumb(cairo_t *cr, cairo_surface_t *s, double x, double y, int box, bool film) {
	double sw = cairo_image_surface_get_width(s), sh = cairo_image_surface_get_height(s);
	int pad = box >= 96 ? 4 : 2;
	double k = fmin((box - 2 * pad - 4) / sw, (box - 2 * pad - 4) / sh);
	if (k > 1) k = 1;
	double w = sw * k, h = sh * k, fw = w + 2 * pad, fh = h + 2 * pad;
	double fx = x + (box - fw) / 2, fy = y + (box - fh);
	for (int i = 3; i >= 1; i--) { cairo_set_source_rgba(cr, 0, 0, 0, 0.07); cairo_rectangle(cr, fx + i - 1, fy + i, fw + 1, fh + 1); cairo_fill(cr); }
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, fx, fy, fw, fh); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.70, 0.70, 0.72); cairo_set_line_width(cr, 1); cairo_rectangle(cr, fx + 0.5, fy + 0.5, fw - 1, fh - 1); cairo_stroke(cr);
	cairo_save(cr);
	cairo_translate(cr, fx + pad, fy + pad); cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, s, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
	cairo_paint(cr);
	cairo_restore(cr);
	if (film) {                                                          /* Vista frames a video's picture in a film strip and puts a play button on it */
		double sx = fmax(5, w * 0.10), ix = fx + pad, iy = fy + pad;
		cairo_set_source_rgb(cr, 0.16, 0.16, 0.17);
		cairo_rectangle(cr, ix, iy, sx, h); cairo_fill(cr); cairo_rectangle(cr, ix + w - sx, iy, sx, h); cairo_fill(cr);
		double hs = sx * 0.55, pitch = fmax(hs * 1.7, 7);
		cairo_set_source_rgb(cr, 0.80, 0.81, 0.83);
		for (double hy = iy + pitch * 0.45; hy + hs < iy + h; hy += pitch) {
			vt_rrect(cr, ix + (sx - hs) / 2, hy, hs, hs, 1); cairo_fill(cr);
			vt_rrect(cr, ix + w - sx + (sx - hs) / 2, hy, hs, hs, 1); cairo_fill(cr);
		}
		double bs = fmin(18, fmax(11, w * 0.2)), bx = ix + w - sx - bs - 1, by = iy + h - bs - 2;
		vt_rrect(cr, bx + 0.5, by + 0.5, bs - 1, bs - 1, 3);
		cairo_pattern_t *g = cairo_pattern_create_linear(0, by, 0, by + bs);
		cairo_pattern_add_color_stop_rgb(g, 0, 1.0, 0.72, 0.38); cairo_pattern_add_color_stop_rgb(g, 1, 0.93, 0.50, 0.10);
		cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		cairo_move_to(cr, bx + bs * 0.38, by + bs * 0.27); cairo_line_to(cr, bx + bs * 0.38, by + bs * 0.73); cairo_line_to(cr, bx + bs * 0.74, by + bs * 0.5); cairo_close_path(cr); cairo_fill(cr);
	}
}
