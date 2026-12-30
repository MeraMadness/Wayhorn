/* wayhorn-photos: the Wayhorn Windows Photo Gallery, a Windows Photo Gallery (Vista) clone.
 *
 * The window is drawn the way the real one is: a dark toolbar band (File / Fix / Info / Print / E-mail / Burn / Make a Movie /
 * Open) under the title, the navigation tree on the left (All Pictures and Videos, Tags, Date Taken, Ratings, Folders), the
 * thumbnails grouped by date, and the glass bar at the bottom with the thumbnail-size, previous / slide show / next, rotate
 * and delete buttons. Pictures and videos come from ~/Pictures and ~/Videos (more folders: ~/.config/wayhorn/photos,
 * "folder=PATH" lines). Ratings, tags and captions live in ~/.local/share/wayhorn/photos/gallery.db.
 * Artwork: local-assets/wayhorn/photos (tools/extract-photos-assets.sh).
 *
 *   keys: arrows move, Enter opens the viewer, Ctrl+A select all, Delete moves to the trash, Ctrl+1..5 rate, Ctrl+0 clears the
 *         rating, F11 slide show, Ctrl+I the Info pane, Ctrl+F the search box, Backspace back. */
#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <libexif/exif-data.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sqlite3.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include "keyrep.h"
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

/* ---------- layout (client coordinates, measured on a real Vista) ---------- */
#define BAND_H 38            /* the dark toolbar band */
#define BB_H 62              /* the glass bar at the bottom (transparent: the frame's glass shows through) */
#define TREE_W 192
#define SB_W 17
#define VP_Y 72              /* top of the thumbnail viewport (under the search row) */
#define STATUS_H 18
#define INFO_W 262           /* the Fix pane */
#define INFO_PW 206          /* the Info pane (measured on the VM) */
#define TILE_DEF 117

static const char *F = "Segoe UI 9";
static const char *FB = "Segoe UI Bold 9";

static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static void col(cairo_t *cr, int r, int g, int b, double a) { cairo_set_source_rgba(cr, r / 255., g / 255., b / 255., a); }
static void rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_path(cr); cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 1.5 * M_PI); cairo_close_path(cr);
}
static int text(cairo_t *cr, const char *t, double x, double y, double w, int al, int r, int g, int b) {
	return ui_text(cr, F, t ? t : "", x, y, w, al, r / 255., g / 255., b / 255., 1, false);
}
static int textb(cairo_t *cr, const char *t, double x, double y, double w, int al, int r, int g, int b) {
	return ui_text(cr, FB, t ? t : "", x, y, w, al, r / 255., g / 255., b / 255., 1, false);
}
static bool inr(double x, double y, double rx, double ry, double rw, double rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }
static void mkdir_p(const char *path) {
	char t[1100]; snprintf(t, sizeof t, "%s", path);
	for (char *c = t + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(t, 0755); *c = '/'; }
	mkdir(t, 0755);
}
static const char *home(void) { const char *h = getenv("HOME"); return h ? h : "."; }

/* ---------- art ---------- */
static cairo_surface_t *png(const char *name) {
	static struct { char key[40]; cairo_surface_t *s; } cache[200]; static int nc;
	for (int i = 0; i < nc; i++) if (!strcmp(cache[i].key, name)) return cache[i].s;
	char p[900]; snprintf(p, sizeof p, "%s/photos/%s.png", ui_assets_dir(), name);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (nc < 200) { snprintf(cache[nc].key, sizeof cache[nc].key, "%s", name); cache[nc++].s = s; }
	return s;
}
static cairo_surface_t *lib(int id) { char n[40]; snprintf(n, sizeof n, "png/lib_%d", id); return png(n); }
static void blit(cairo_t *cr, cairo_surface_t *s, double x, double y) { if (!s) return; cairo_set_source_surface(cr, s, floor(x), floor(y)); cairo_paint(cr); }
/* one cell of a horizontal state strip (disabled, normal, hover, pressed) */
static void cell(cairo_t *cr, cairo_surface_t *s, int n, int st, double x, double y, double alpha) {
	if (!s) return; int w = cairo_image_surface_get_width(s) / n, h = cairo_image_surface_get_height(s);
	cairo_save(cr); cairo_rectangle(cr, floor(x), floor(y), w, h); cairo_clip(cr);
	cairo_set_source_surface(cr, s, floor(x) - st * w, floor(y)); cairo_paint_with_alpha(cr, alpha); cairo_restore(cr);
}
static int cell_w(cairo_surface_t *s, int n) { return s ? cairo_image_surface_get_width(s) / n : 0; }
static int cell_h(cairo_surface_t *s) { return s ? cairo_image_surface_get_height(s) : 0; }

/* ---------- the library ---------- */
struct item {
	char *path, *name, *dir;
	time_t taken, mtime, imported; off_t size;
	int w, h, rating;                    /* rating 0..5 (0 = not rated) */
	int dur;                             /* video length in seconds: 0 not asked yet, -1 unknown */
	char *tags;                          /* "Ocean;Wildlife" (sorted), NULL when untagged */
	char *caption;
	bool video, sel, gone, selflag;
	GdkPixbuf *pb;                       /* a worker's finished thumbnail, waiting to become a surface */
	cairo_surface_t *th;
	volatile int ts;                     /* thumbnail: 0 none, 1 queued, 2 pixbuf ready, 3 failed */
	int sw, shh;                         /* thumbnail size */
};
static struct item **it; static int n_it, cap_it;
static int scan_fd = -1;                 /* eventfd: a worker says "something arrived" */
static volatile bool scanning;
static bool dirty;

static const char *img_ext[] = { "jpg", "jpeg", "jpe", "png", "gif", "bmp", "tif", "tiff", "webp", "heic", "heif", "jxl", "avif", NULL };
static const char *vid_ext[] = { "mp4", "m4v", "mov", "mkv", "webm", "avi", "wmv", "mpg", "mpeg", "3gp", "flv", "ogv", "mts", "m2ts", NULL };
static int media_kind(const char *name) {              /* 1 picture, 2 video, 0 neither */
	const char *d = strrchr(name, '.'); if (!d || d == name) return 0; d++;
	for (int i = 0; img_ext[i]; i++) if (!strcasecmp(d, img_ext[i])) return 1;
	for (int i = 0; vid_ext[i]; i++) if (!strcasecmp(d, vid_ext[i])) return 2;
	return 0;
}

/* ---------- ratings, tags and captions: one small sqlite file ---------- */
struct meta { int rating; char *caption, *tags; };
static GHashTable *metas;                                  /* path -> struct meta */
static struct { int theme, speed; bool shuffle, loop; } ss = { 1, 1, false, true };   /* slide show settings: theme 0..5, speed 0 slow..2 fast */
static sqlite3 *db; static GHashTable *imp_ts;               /* path -> time it was imported (Recently Imported) */
static char **taglist; static int n_tags_all;              /* every tag the user created (kept even when no picture has it) */
static void db_path(char *out, size_t n) { const char *xd = getenv("XDG_DATA_HOME"); if (xd && *xd) snprintf(out, n, "%s/wayhorn/photos", xd); else snprintf(out, n, "%s/.local/share/wayhorn/photos", home()); }
static void db_open(void) {
	char d[900], f[1000]; db_path(d, sizeof d); mkdir_p(d); snprintf(f, sizeof f, "%s/gallery.db", d);
	if (sqlite3_open(f, &db) != SQLITE_OK) { db = NULL; return; }
	sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS meta(path TEXT PRIMARY KEY, rating INTEGER, caption TEXT, tags TEXT);"
		"CREATE TABLE IF NOT EXISTS taglist(name TEXT PRIMARY KEY);"
		"CREATE TABLE IF NOT EXISTS imports(path TEXT PRIMARY KEY, ts INTEGER);"
		"CREATE TABLE IF NOT EXISTS settings(k TEXT PRIMARY KEY, v INTEGER);", NULL, NULL, NULL);
	imp_ts = g_hash_table_new(g_str_hash, g_str_equal);
	metas = g_hash_table_new(g_str_hash, g_str_equal);
	sqlite3_stmt *st;
	if (sqlite3_prepare_v2(db, "SELECT path,rating,caption,tags FROM meta", -1, &st, NULL) == SQLITE_OK) {
		while (sqlite3_step(st) == SQLITE_ROW) {
			struct meta *m = calloc(1, sizeof *m); const char *p = (const char *)sqlite3_column_text(st, 0);
			m->rating = sqlite3_column_int(st, 1);
			const char *c = (const char *)sqlite3_column_text(st, 2), *t = (const char *)sqlite3_column_text(st, 3);
			m->caption = c && *c ? strdup(c) : NULL; m->tags = t && *t ? strdup(t) : NULL;
			g_hash_table_insert(metas, strdup(p), m);
		}
		sqlite3_finalize(st);
	}
	if (sqlite3_prepare_v2(db, "SELECT k,v FROM settings", -1, &st, NULL) == SQLITE_OK) {
		while (sqlite3_step(st) == SQLITE_ROW) { const char *k = (const char *)sqlite3_column_text(st, 0); int v = sqlite3_column_int(st, 1);
			if (!strcmp(k, "sl_theme") && v >= 0 && v < 6) ss.theme = v; else if (!strcmp(k, "sl_speed") && v >= 0 && v < 3) ss.speed = v; else if (!strcmp(k, "sl_shuffle")) ss.shuffle = v != 0; else if (!strcmp(k, "sl_loop")) ss.loop = v != 0; }
		sqlite3_finalize(st);
	}
	if (sqlite3_prepare_v2(db, "SELECT path,ts FROM imports", -1, &st, NULL) == SQLITE_OK) {
		while (sqlite3_step(st) == SQLITE_ROW) g_hash_table_insert(imp_ts, strdup((const char *)sqlite3_column_text(st, 0)), GSIZE_TO_POINTER((gsize)sqlite3_column_int64(st, 1)));
		sqlite3_finalize(st);
	}
	if (sqlite3_prepare_v2(db, "SELECT name FROM taglist ORDER BY name COLLATE NOCASE", -1, &st, NULL) == SQLITE_OK) {
		while (sqlite3_step(st) == SQLITE_ROW) { taglist = realloc(taglist, sizeof(char *) * (n_tags_all + 1)); taglist[n_tags_all++] = strdup((const char *)sqlite3_column_text(st, 0)); }
		sqlite3_finalize(st);
	}
}
static void ss_save(void) {
	if (!db) return; const char *k[4] = { "sl_theme", "sl_speed", "sl_shuffle", "sl_loop" }; int v[4] = { ss.theme, ss.speed, ss.shuffle, ss.loop };
	for (int n = 0; n < 4; n++) { sqlite3_stmt *st; if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO settings(k,v) VALUES(?,?)", -1, &st, NULL) == SQLITE_OK) { sqlite3_bind_text(st, 1, k[n], -1, SQLITE_STATIC); sqlite3_bind_int(st, 2, v[n]); sqlite3_step(st); sqlite3_finalize(st); } }
}
static void db_save(struct item *i) {
	if (!db) return; sqlite3_stmt *st;
	if (!i->rating && !i->tags && !i->caption) { if (sqlite3_prepare_v2(db, "DELETE FROM meta WHERE path=?", -1, &st, NULL) == SQLITE_OK) { sqlite3_bind_text(st, 1, i->path, -1, SQLITE_STATIC); sqlite3_step(st); sqlite3_finalize(st); } return; }
	if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO meta(path,rating,caption,tags) VALUES(?,?,?,?)", -1, &st, NULL) != SQLITE_OK) return;
	sqlite3_bind_text(st, 1, i->path, -1, SQLITE_STATIC); sqlite3_bind_int(st, 2, i->rating);
	sqlite3_bind_text(st, 3, i->caption ? i->caption : "", -1, SQLITE_STATIC); sqlite3_bind_text(st, 4, i->tags ? i->tags : "", -1, SQLITE_STATIC);
	sqlite3_step(st); sqlite3_finalize(st);
}
static bool tag_known(const char *t) { for (int i = 0; i < n_tags_all; i++) if (!strcasecmp(taglist[i], t)) return true; return false; }
static int strcmp_ci(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }
static void tag_register(const char *t) {
	if (!t[0] || tag_known(t)) return;
	taglist = realloc(taglist, sizeof(char *) * (n_tags_all + 1)); taglist[n_tags_all++] = strdup(t);
	qsort(taglist, n_tags_all, sizeof(char *), strcmp_ci);
	if (db) { sqlite3_stmt *st; if (sqlite3_prepare_v2(db, "INSERT OR IGNORE INTO taglist(name) VALUES(?)", -1, &st, NULL) == SQLITE_OK) { sqlite3_bind_text(st, 1, t, -1, SQLITE_STATIC); sqlite3_step(st); sqlite3_finalize(st); } }
}
static void tag_forget(const char *t) {
	for (int i = 0; i < n_tags_all; i++) if (!strcasecmp(taglist[i], t)) { free(taglist[i]); memmove(&taglist[i], &taglist[i + 1], sizeof(char *) * (n_tags_all - i - 1)); n_tags_all--; break; }
	if (db) { sqlite3_stmt *st; if (sqlite3_prepare_v2(db, "DELETE FROM taglist WHERE name=?", -1, &st, NULL) == SQLITE_OK) { sqlite3_bind_text(st, 1, t, -1, SQLITE_STATIC); sqlite3_step(st); sqlite3_finalize(st); } }
}
static bool item_has_tag(const struct item *i, const char *t) {
	if (!i->tags) return false; size_t l = strlen(t);
	for (const char *p = i->tags; *p;) { const char *e = strchr(p, ';'); size_t n = e ? (size_t)(e - p) : strlen(p); if (n == l && !strncasecmp(p, t, l)) return true; if (!e) break; p = e + 1; }
	return false;
}
static void item_set_tags(struct item *i, char **v, int n) {       /* v sorted, unique */
	free(i->tags); i->tags = NULL; if (!n) return;
	size_t len = 1; for (int k = 0; k < n; k++) len += strlen(v[k]) + 1;
	i->tags = malloc(len); i->tags[0] = 0; for (int k = 0; k < n; k++) { if (k) strcat(i->tags, ";"); strcat(i->tags, v[k]); }
}
static void item_add_tag(struct item *i, const char *t) {
	if (!t[0] || item_has_tag(i, t)) return; tag_register(t);
	char *v[64]; int n = 0; char *cp = i->tags ? strdup(i->tags) : NULL;
	if (cp) for (char *s = strtok(cp, ";"); s && n < 62; s = strtok(NULL, ";")) v[n++] = s;
	char *nt = strdup(t); v[n++] = nt; qsort(v, n, sizeof(char *), strcmp_ci); item_set_tags(i, v, n); free(cp); free(nt); db_save(i);
}
static void item_del_tag(struct item *i, const char *t) {
	if (!item_has_tag(i, t)) return; char *v[64]; int n = 0; char *cp = strdup(i->tags);
	for (char *s = strtok(cp, ";"); s && n < 62; s = strtok(NULL, ";")) if (strcasecmp(s, t)) v[n++] = s;
	item_set_tags(i, v, n); free(cp); db_save(i);
}

/* ---------- scanning (a thread walks the folders and reads the EXIF date and size) ---------- */
struct pend { struct item *i; struct pend *next; };
static struct pend *pend_head; static pthread_mutex_t pmx = PTHREAD_MUTEX_INITIALIZER;
static char roots[16][900]; static int n_roots;
static void roots_load(void) {
	n_roots = 0; char f[900]; const char *xc = getenv("XDG_CONFIG_HOME");
	if (xc && *xc) snprintf(f, sizeof f, "%s/wayhorn/photos", xc); else snprintf(f, sizeof f, "%s/.config/wayhorn/photos", home());
	FILE *fp = fopen(f, "r"); char l[1000];
	while (fp && fgets(l, sizeof l, fp) && n_roots < 16) { l[strcspn(l, "\r\n")] = 0; if (!strncmp(l, "folder=", 7) && l[7]) snprintf(roots[n_roots++], sizeof roots[0], "%s", l + 7); }
	if (fp) fclose(fp);
	if (!n_roots) { snprintf(roots[n_roots++], sizeof roots[0], "%s/Pictures", home()); snprintf(roots[n_roots++], sizeof roots[0], "%s/Videos", home()); }
}
static time_t exif_time(const char *s) {
	struct tm tm; memset(&tm, 0, sizeof tm);
	if (sscanf(s, "%d:%d:%d %d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) < 6 || tm.tm_year < 1900) return 0;
	tm.tm_year -= 1900; tm.tm_mon--; tm.tm_isdst = -1; return mktime(&tm);
}
static void probe_file(struct item *i) {
	const char *e = strrchr(i->name, '.');
	if (!i->video && e && (!strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg") || !strcasecmp(e, ".jpe") || !strcasecmp(e, ".tif") || !strcasecmp(e, ".tiff"))) {
		ExifData *ed = exif_data_new_from_file(i->path);
		if (ed) {
			ExifEntry *en = exif_content_get_entry(ed->ifd[EXIF_IFD_EXIF], EXIF_TAG_DATE_TIME_ORIGINAL);
			if (!en) en = exif_content_get_entry(ed->ifd[EXIF_IFD_0], EXIF_TAG_DATE_TIME);
			char b[64]; if (en && exif_entry_get_value(en, b, sizeof b)) { time_t t = exif_time(b); if (t > 0) i->taken = t; }
			exif_data_unref(ed);
		}
	}
	if (!i->video) { int w = 0, h = 0; if (gdk_pixbuf_get_file_info(i->path, &w, &h)) { i->w = w; i->h = h; } }
}
static void scan_dir(const char *dir, int depth, struct pend **batch, int *nb) {
	DIR *d = opendir(dir); if (!d) return; struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[2048]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name); struct stat st; if (stat(p, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) { if (depth < 8) scan_dir(p, depth + 1, batch, nb); continue; }
		int k = media_kind(e->d_name); if (!k || !S_ISREG(st.st_mode)) continue;
		struct item *i = calloc(1, sizeof *i); i->path = strdup(p); i->name = strdup(e->d_name); i->dir = strdup(dir);
		i->mtime = st.st_mtime; i->taken = st.st_mtime; i->size = st.st_size; i->video = k == 2; probe_file(i);
		struct pend *pe = calloc(1, sizeof *pe); pe->i = i; pe->next = *batch; *batch = pe; (*nb)++;
		if (*nb >= 40) {
			pthread_mutex_lock(&pmx); struct pend *t = *batch; while (t->next) t = t->next; t->next = pend_head; pend_head = *batch; pthread_mutex_unlock(&pmx);
			*batch = NULL; *nb = 0; uint64_t v = 1; if (write(scan_fd, &v, 8) < 0) {}
		}
	}
	closedir(d);
}
static void *scan_thread(void *arg) {
	(void)arg; struct pend *batch = NULL; int nb = 0;
	for (int r = 0; r < n_roots; r++) scan_dir(roots[r], 0, &batch, &nb);
	if (batch) { pthread_mutex_lock(&pmx); struct pend *t = batch; while (t->next) t = t->next; t->next = pend_head; pend_head = batch; pthread_mutex_unlock(&pmx); }
	scanning = false; uint64_t v = 1; if (write(scan_fd, &v, 8) < 0) {}
	return NULL;
}

/* ---------- thumbnails: worker threads, cached as PNGs under ~/.cache/wayhorn/photos ---------- */
#define TH_MAX 256
static pthread_mutex_t tmx = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t tcv = PTHREAD_COND_INITIALIZER;
static struct item **rq; static int n_rq, cap_rq;
static void cache_file(const struct item *i, char *out, size_t n) {
	char key[2300]; snprintf(key, sizeof key, "%s|%ld|%ld", i->path, (long)i->mtime, (long)i->size);
	char *h = g_compute_checksum_for_string(G_CHECKSUM_SHA1, key, -1);
	const char *xc = getenv("XDG_CACHE_HOME"); if (xc && *xc) snprintf(out, n, "%s/wayhorn/photos/%s.png", xc, h); else snprintf(out, n, "%s/.cache/wayhorn/photos/%s.png", home(), h);
	g_free(h);
}
static GdkPixbuf *make_thumb(struct item *i) {
	char cf[1100]; cache_file(i, cf, sizeof cf);
	GdkPixbuf *pb = gdk_pixbuf_new_from_file(cf, NULL); if (pb) return pb;
	char *sl = strrchr(cf, '/'); if (sl) { *sl = 0; mkdir_p(cf); *sl = '/'; }
	if (i->video) {
		char sz[16]; snprintf(sz, sizeof sz, "%d", TH_MAX);
		char *argv[] = { "ffmpegthumbnailer", "-i", i->path, "-o", cf, "-s", sz, "-q", "6", NULL };
		GError *err = NULL; int status = 0; g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, &status, &err);
		if (err) g_error_free(err);
		return gdk_pixbuf_new_from_file(cf, NULL);
	}
	GdkPixbuf *src = gdk_pixbuf_new_from_file_at_scale(i->path, TH_MAX, TH_MAX, TRUE, NULL); if (!src) return NULL;
	pb = gdk_pixbuf_apply_embedded_orientation(src); g_object_unref(src); if (!pb) return NULL;
	gdk_pixbuf_save(pb, cf, "png", NULL, NULL);
	return pb;
}
static void *thumb_thread(void *arg) {
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&tmx); while (!n_rq) pthread_cond_wait(&tcv, &tmx);
		struct item *i = rq[--n_rq]; pthread_mutex_unlock(&tmx);       /* newest request first: what is on screen now */
		GdkPixbuf *pb = i->gone ? NULL : make_thumb(i);
		i->pb = pb; i->ts = pb ? 2 : 3; uint64_t v = 1; if (write(scan_fd, &v, 8) < 0) {}
	}
	return NULL;
}
static void thumb_want(struct item *i) {
	if (i->ts != 0) return; i->ts = 1;
	pthread_mutex_lock(&tmx); if (n_rq == cap_rq) { cap_rq = cap_rq ? cap_rq * 2 : 256; rq = realloc(rq, sizeof(struct item *) * cap_rq); }
	rq[n_rq++] = i; pthread_cond_signal(&tcv); pthread_mutex_unlock(&tmx);
}
static void thumb_forget(struct item *i) {                           /* the picture changed (rotated, edited): make a new thumbnail */
	char cf[1100]; cache_file(i, cf, sizeof cf); unlink(cf);
	if (i->th) { cairo_surface_destroy(i->th); i->th = NULL; } i->ts = 0;
}
static cairo_surface_t *pb_surface(GdkPixbuf *pb) {
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), ch = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	const guchar *px = gdk_pixbuf_read_pixels(pb); cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	uint32_t *d = (uint32_t *)cairo_image_surface_get_data(s); int ds = cairo_image_surface_get_stride(s) / 4;
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		const guchar *p = px + y * rs + x * ch; unsigned a = ch == 4 ? p[3] : 255;
		d[y * ds + x] = (a << 24) | ((p[0] * a / 255) << 16) | ((p[1] * a / 255) << 8) | (p[2] * a / 255);
	}
	cairo_surface_mark_dirty(s); return s;
}
static cairo_surface_t *item_thumb(struct item *i) {                  /* the thumbnail surface, or NULL while it is being made */
	if (i->th) return i->th;
	if (i->ts == 2 && i->pb) { i->th = pb_surface(i->pb); i->sw = cairo_image_surface_get_width(i->th); i->shh = cairo_image_surface_get_height(i->th); g_object_unref(i->pb); i->pb = NULL; return i->th; }
	if (i->ts == 0) thumb_want(i);
	return NULL;
}

/* ---------- the navigation tree and the current view ---------- */
enum { K_ALL, K_PICS, K_VIDS, K_RECENT, K_TAGS, K_NEWTAG, K_NOTAG, K_TAG, K_DATE, K_YEAR, K_MONTH, K_RATINGS, K_RATING, K_NORATING, K_FOLDERS, K_FOLDER };
struct node { int kind, level, icon, y, m, n; bool exp, kids; char label[200], id[920], key[900]; };
static struct node *nodes; static int n_nodes, cap_nodes;
static GHashTable *expanded;                              /* node ids the user opened */
static char cur_id[920] = "all"; static int cur_kind = K_ALL, cur_y, cur_m, cur_rating; static char cur_key[900];
static double tree_scroll;
static char hist[64][920]; static int n_hist, hist_pos;

enum { GM_AUTO = -1, GM_NONE, GM_YEAR, GM_MONTH, GM_DAY, GM_FOLDER, GM_RATING, GM_TYPE };
enum { SM_TAKEN, SM_NAME, SM_SIZE, SM_RATING, SM_MODIFIED };
static int group_user = GM_AUTO, sort_mode = SM_TAKEN; static bool sort_desc;
static int tile = TILE_DEF;                               /* thumbnail cell size: the slider at the bottom */

struct grp { char title[160]; int first, n; double y; bool collapsed; };
static int *order; static int n_order, cap_order;         /* indexes into it[] in display order */
static struct grp *grps; static int n_grps, cap_grps;
static double total_h, scroll_y; static int vcols = 1;
static GHashTable *collapsed;                             /* "<node id>|<group title>" */
static char search[128]; static bool search_focus;
static int cursor = -1, anchor = -1;                      /* positions in order[] */

static time_t year_start(int y) { struct tm tm = { 0 }; tm.tm_year = y - 1900; tm.tm_mday = 1; tm.tm_isdst = -1; return mktime(&tm); }
static struct tm tm_of(time_t t) { struct tm tm; localtime_r(&t, &tm); return tm; }
static struct node *add_node(int kind, int level, int icon, const char *label, const char *id) {
	if (n_nodes == cap_nodes) { cap_nodes = cap_nodes ? cap_nodes * 2 : 128; nodes = realloc(nodes, sizeof *nodes * cap_nodes); }
	struct node *n = &nodes[n_nodes++]; memset(n, 0, sizeof *n); n->kind = kind; n->level = level; n->icon = icon;
	snprintf(n->label, sizeof n->label, "%s", label); snprintf(n->id, sizeof n->id, "%s", id); n->exp = expanded && g_hash_table_contains(expanded, n->id); return n;
}
static bool is_exp(const char *id) { return g_hash_table_contains(expanded, id); }
static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static const char *mon_names[12] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
static bool under_root(const char *dir, const char *root) { size_t l = strlen(root); return !strncmp(dir, root, l) && (dir[l] == 0 || dir[l] == '/'); }
static void emit_dirs(char **dirs, int nd, const char *parent, int level) {
	for (int i = 0; i < nd; i++) {
		char *d = dirs[i]; char *sl = strrchr(d, '/'); if (!sl) continue;
		if (strlen(parent) != (size_t)(sl - d) || strncmp(d, parent, sl - d)) continue;
		char id[950]; snprintf(id, sizeof id, "folder:%s", d);
		struct node *n = add_node(K_FOLDER, level, !strcmp(sl + 1, "Pictures") ? 12 : !strcmp(sl + 1, "Videos") ? 13 : 11, sl + 1, id); snprintf(n->key, sizeof n->key, "%s", d);
		for (int k = 0; k < nd; k++) { char *s2 = strrchr(dirs[k], '/'); if (s2 && strlen(d) == (size_t)(s2 - dirs[k]) && !strncmp(dirs[k], d, s2 - dirs[k])) { n->kids = true; break; } }
		if (n->kids && n->exp) emit_dirs(dirs, nd, d, level + 1);
	}
}
static void tree_build(void) {
	n_nodes = 0;
	struct node *n = add_node(K_ALL, 0, 0, "All Pictures and Videos", "all"); n->kids = true; n->n = 0;
	if (n->exp) { add_node(K_PICS, 1, 6, "Pictures", "pics"); add_node(K_VIDS, 1, 7, "Videos", "vids"); }
	add_node(K_RECENT, 0, 4, "Recently Imported", "recent");
	n = add_node(K_TAGS, 0, 1, "Tags", "tags"); n->kids = true;
	if (n->exp) {
		add_node(K_NEWTAG, 1, 8, "Create a New Tag", "newtag"); add_node(K_NOTAG, 1, 9, "Not Tagged", "notag");
		for (int i = 0; i < n_tags_all; i++) { char id[300]; snprintf(id, sizeof id, "tag:%s", taglist[i]); struct node *t = add_node(K_TAG, 1, 10, taglist[i], id); snprintf(t->key, sizeof t->key, "%s", taglist[i]); }
	}
	n = add_node(K_DATE, 0, 3, "Date Taken", "date"); n->kids = true;
	if (n->exp) {
		int years[256], ny = 0;
		for (int i = 0; i < n_it; i++) if (!it[i]->gone) { int y = tm_of(it[i]->taken).tm_year + 1900; bool f = false; for (int k = 0; k < ny; k++) if (years[k] == y) f = true; if (!f && ny < 256) years[ny++] = y; }
		qsort(years, ny, sizeof(int), cmp_int);
		for (int k = 0; k < ny; k++) {
			char id[40], lb[16]; snprintf(id, sizeof id, "year:%d", years[k]); snprintf(lb, sizeof lb, "%d", years[k]);
			struct node *yn = add_node(K_YEAR, 1, 18, lb, id); yn->y = years[k]; yn->kids = true;
			if (yn->exp) { for (int m = 0; m < 12; m++) {
				bool any = false; for (int i = 0; i < n_it && !any; i++) if (!it[i]->gone) { struct tm t = tm_of(it[i]->taken); if (t.tm_year + 1900 == years[k] && t.tm_mon == m) any = true; }
				if (!any) continue; snprintf(id, sizeof id, "month:%d-%d", years[k], m); struct node *mn = add_node(K_MONTH, 2, 19, mon_names[m], id); mn->y = years[k]; mn->m = m; } }
		}
	}
	n = add_node(K_RATINGS, 0, 5, "Ratings", "ratings"); n->kids = true;
	if (n->exp) { for (int r = 5; r >= 1; r--) { char id[16]; snprintf(id, sizeof id, "rating:%d", r); struct node *rn = add_node(K_RATING, 1, 21, "", id); rn->n = r; } add_node(K_NORATING, 1, 22, "Not Rated", "norating"); }
	n = add_node(K_FOLDERS, 0, 2, "Folders", "folders"); n->kids = true;
	if (n->exp) {
		char **dirs = NULL; int nd = 0;
		for (int i = 0; i < n_it; i++) if (!it[i]->gone) {
			char *d = strdup(it[i]->dir);
			for (;;) { bool f = false; for (int k = 0; k < nd; k++) if (!strcmp(dirs[k], d)) f = true;
				if (!f) { dirs = realloc(dirs, sizeof(char *) * (nd + 1)); dirs[nd++] = strdup(d); }
				bool isroot = false; for (int r = 0; r < n_roots; r++) if (!strcmp(roots[r], d)) isroot = true;
				char *sl = strrchr(d, '/'); if (isroot || !sl || sl == d) break; *sl = 0; }
			free(d);
		}
		if (nd > 1) qsort(dirs, nd, sizeof(char *), cmp_str);
		for (int r = 0; r < n_roots; r++) {
			bool have = false; for (int k = 0; k < nd; k++) if (!strcmp(dirs[k], roots[r])) have = true; if (!have) continue;
			char id[950]; snprintf(id, sizeof id, "folder:%s", roots[r]); const char *sl = strrchr(roots[r], '/');
			struct node *fn = add_node(K_FOLDER, 1, !strcmp(sl ? sl + 1 : roots[r], "Pictures") ? 12 : !strcmp(sl ? sl + 1 : roots[r], "Videos") ? 13 : 11, sl ? sl + 1 : roots[r], id); snprintf(fn->key, sizeof fn->key, "%s", roots[r]);
			for (int k = 0; k < nd; k++) { char *s2 = strrchr(dirs[k], '/'); if (s2 && strlen(roots[r]) == (size_t)(s2 - dirs[k]) && !strncmp(dirs[k], roots[r], s2 - dirs[k])) { fn->kids = true; break; } }
			if (fn->kids && fn->exp) emit_dirs(dirs, nd, roots[r], 2);
		}
		for (int k = 0; k < nd; k++) free(dirs[k]); free(dirs);
	}
}
static bool node_match(const struct item *i) {
	switch (cur_kind) {
	case K_PICS: return !i->video;
	case K_VIDS: return i->video;
	case K_RECENT: return i->imported && time(NULL) - i->imported < 30 * 86400;
	case K_TAGS: return i->tags != NULL;
	case K_NOTAG: return i->tags == NULL;
	case K_TAG: return item_has_tag(i, cur_key);
	case K_YEAR: return tm_of(i->taken).tm_year + 1900 == cur_y;
	case K_MONTH: { struct tm t = tm_of(i->taken); return t.tm_year + 1900 == cur_y && t.tm_mon == cur_m; }
	case K_RATINGS: return i->rating > 0;
	case K_RATING: return i->rating == cur_rating;
	case K_NORATING: return i->rating == 0;
	case K_FOLDER: return under_root(i->dir, cur_key);
	default: return true;
	}
}
static int group_mode(void) {
	if (group_user != GM_AUTO) return group_user;
	switch (cur_kind) { case K_YEAR: return GM_MONTH; case K_MONTH: return GM_NONE; case K_RATING: case K_NORATING: return GM_NONE; default: return GM_YEAR; }
}
static void group_title(const struct item *i, int gm, char *out, size_t n) {
	struct tm t = tm_of(i->taken);
	switch (gm) {
	case GM_YEAR: snprintf(out, n, "%d", t.tm_year + 1900); break;
	case GM_MONTH: snprintf(out, n, "%s %d", mon_names[t.tm_mon], t.tm_year + 1900); break;
	case GM_DAY: strftime(out, n, "%A, %B %d, %Y", &t); break;
	case GM_FOLDER: { const char *s = strrchr(i->dir, '/'); snprintf(out, n, "%s", s ? s + 1 : i->dir); break; }
	case GM_RATING: if (i->rating) snprintf(out, n, "%d star%s", i->rating, i->rating > 1 ? "s" : ""); else snprintf(out, n, "Not rated"); break;
	case GM_TYPE: snprintf(out, n, "%s", i->video ? "Videos" : "Pictures"); break;
	default: out[0] = 0;
	}
}
static long group_key(const struct item *i, int gm) {
	struct tm t = tm_of(i->taken);
	switch (gm) { case GM_YEAR: return -(t.tm_year + 1900); case GM_MONTH: return -((t.tm_year + 1900) * 12L + t.tm_mon); case GM_DAY: return -(long)(i->taken / 86400);
	case GM_RATING: return 5 - i->rating; case GM_TYPE: return i->video; default: return 0; }
}
static int cmp_gm;
static int cmp_items(const void *pa, const void *pb) {
	const struct item *a = it[*(const int *)pa], *b = it[*(const int *)pb];
	long ka = group_key(a, cmp_gm), kb = group_key(b, cmp_gm); if (ka != kb) return ka < kb ? -1 : 1;
	if (cmp_gm == GM_FOLDER) { int c = strcasecmp(a->dir, b->dir); if (c) return c; }
	long r = 0;
	switch (sort_mode) {
	case SM_NAME: r = strcasecmp(a->name, b->name); break;
	case SM_SIZE: r = a->size < b->size ? -1 : a->size > b->size; break;
	case SM_RATING: r = a->rating - b->rating; break;
	case SM_MODIFIED: r = a->mtime < b->mtime ? -1 : a->mtime > b->mtime; break;
	default: r = a->taken < b->taken ? -1 : a->taken > b->taken; break;
	}
	if (!r) r = strcasecmp(a->name, b->name);
	return sort_desc ? -r : r;
}
static int W = 0, H = 0;
static bool info_on, fix_on;
static int right_w(void) { return info_on ? INFO_PW : fix_on ? INFO_W : 0; }
static int vp_w(void) { return W - TREE_W - SB_W - right_w(); }
static int vp_h(void) { return H - BB_H - VP_Y; }
static int tile_h(void) { return tile; }
/* the scrollbar, drawn from pixels measured on the Vista VM: 17 px track, 15 px thumb (light left half, darker right half), 18 px for each arrow */
static void sb_geom(double *th, double *ty) {
	double vh = vp_h(), avail = vh - 36; *th = 0; *ty = VP_Y + 18;
	if (total_h > vh) { *th = fmax(24, avail * vh / total_h); *ty = VP_Y + 18 + (avail - *th) * scroll_y / (total_h - vh); }
}
static void draw_wh_scrollbar(cairo_t *cr, double x, double y, double h, double ty, double th, bool hot) {
	static const int trk[17] = { 248, 227, 231, 237, 239, 239, 239, 239, 240, 239, 240, 240, 240, 240, 241, 242, 234 };
	static const int thm[15] = { 151, 245, 244, 241, 238, 236, 233, 217, 213, 209, 205, 199, 192, 207, 149 };
	for (int c = 0; c < 17; c++) { cairo_set_source_rgb(cr, trk[c] / 255., trk[c] / 255., trk[c] / 255.); cairo_rectangle(cr, x + c, y, 1, h); cairo_fill(cr); }
	for (int k = 0; k < 2; k++) {                                                  /* the arrows are plain dark triangles on the track */
		double cx = x + 9.5, by = k ? y + h - 10 : y + 11, ay = k ? y + h - 6 : y + 7;
		cairo_pattern_t *g = cairo_pattern_create_linear(cx - 4.5, 0, cx + 4.5, 0); cairo_pattern_add_color_stop_rgb(g, 0, .13, .13, .13); cairo_pattern_add_color_stop_rgb(g, 1, .62, .62, .62);
		cairo_move_to(cr, cx - 4.5, by); cairo_line_to(cr, cx + 4.5, by); cairo_line_to(cr, cx, ay); cairo_close_path(cr); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g); }
	if (th <= 0) return;
	for (int c = 0; c < 15; c++) { cairo_set_source_rgb(cr, thm[c] / 255., thm[c] / 255., thm[c] / 255.); cairo_rectangle(cr, x + 1 + c, ty, 1, th); cairo_fill(cr); }
	cairo_set_source_rgba(cr, 1, 1, 1, .45); cairo_rectangle(cr, x + 2, ty + 1, 7, 1); cairo_fill(cr);                     /* the glassy top and bottom edges */
	cairo_set_source_rgb(cr, 153 / 255., 153 / 255., 153 / 255.); cairo_rectangle(cr, x + 2, ty, 13, 1); cairo_fill(cr);
	cairo_set_source_rgb(cr, 149 / 255., 149 / 255., 149 / 255.); cairo_rectangle(cr, x + 2, ty + th - 1, 13, 1); cairo_fill(cr);
	cairo_set_source_rgba(cr, 1, 1, 1, .2); cairo_rectangle(cr, x + 2, ty + th - 2, 13, 1); cairo_fill(cr);
	cairo_set_source_rgb(cr, trk[1] / 255., trk[1] / 255., trk[1] / 255.); for (int k = 0; k < 4; k++) { double cx2 = k & 1 ? x + 15 : x + 1, cy2 = k & 2 ? ty + th - 1 : ty; cairo_rectangle(cr, cx2, cy2, 1, 1); cairo_fill(cr); }
	if (hot) { cairo_set_source_rgba(cr, .55, .75, 1, .35); cairo_rectangle(cr, x + 2, ty + 1, 13, th - 2); cairo_fill(cr); }
}
#define HDR_H 18
#define GRP_GAP 14
static void layout(void) {
	vcols = (vp_w() - 11) / tile; if (vcols < 1) vcols = 1;
	int gm = group_mode(); double y = gm == GM_NONE ? 12 : 4;
	for (int g = 0; g < n_grps; g++) {
		grps[g].y = y; char key[1100]; snprintf(key, sizeof key, "%s|%s", cur_id, grps[g].title); grps[g].collapsed = collapsed && g_hash_table_contains(collapsed, key);
		if (gm != GM_NONE) y += HDR_H;
		if (!grps[g].collapsed) y += ((grps[g].n + vcols - 1) / vcols) * tile_h();
		y += gm == GM_NONE ? 0 : GRP_GAP;
	}
	total_h = y + (gm == GM_NONE ? 12 : 0);
	double mx = fmax(0, total_h - vp_h() + (gm == GM_NONE ? 0 : 0)); if (scroll_y > mx) scroll_y = mx; if (scroll_y < 0) scroll_y = 0;
}
static void model_rebuild(void) {
	int gm = group_mode(); cmp_gm = gm; n_order = 0;
	/* keep the selection across a rebuild: remember what was selected, the cursor works on item pointers */
	for (int i = 0; i < n_it; i++) {
		struct item *p = it[i]; if (p->gone || !node_match(p)) continue;
		if (search[0]) { if (!strcasestr(p->name, search) && !(p->tags && strcasestr(p->tags, search)) && !(p->caption && strcasestr(p->caption, search))) continue; }
		if (n_order == cap_order) { cap_order = cap_order ? cap_order * 2 : 1024; order = realloc(order, sizeof(int) * cap_order); }
		order[n_order++] = i;
	}
	if (n_order > 1) qsort(order, n_order, sizeof(int), cmp_items);
	n_grps = 0; char last[160] = "\x01";
	for (int k = 0; k < n_order; k++) {
		char t[160]; group_title(it[order[k]], gm, t, sizeof t);
		if (k == 0 || strcmp(t, last)) {
			if (n_grps == cap_grps) { cap_grps = cap_grps ? cap_grps * 2 : 64; grps = realloc(grps, sizeof *grps * cap_grps); }
			struct grp *g = &grps[n_grps++]; memset(g, 0, sizeof *g); snprintf(g->title, sizeof g->title, "%s", t); g->first = k; snprintf(last, sizeof last, "%s", t);
		}
		grps[n_grps - 1].n++;
	}
	if (cursor >= n_order) cursor = n_order - 1;
	layout();
}
static int sel_count(void) { int n = 0; for (int i = 0; i < n_it; i++) if (!it[i]->gone && it[i]->sel) n++; return n; }
static void sel_clear(void) { for (int i = 0; i < n_it; i++) it[i]->sel = false; }
static struct item *cur_item(void) { return cursor >= 0 && cursor < n_order ? it[order[cursor]] : NULL; }
static int sel_list(struct item **out, int max) { int n = 0; for (int i = 0; i < n_it && n < max; i++) if (!it[i]->gone && it[i]->sel) out[n++] = it[i]; return n; }
static void sel_range(int a, int b) { if (a > b) { int t = a; a = b; b = t; } for (int k = a; k <= b && k < n_order; k++) if (k >= 0) it[order[k]]->sel = true; }
static void select_node(const char *id, bool push) {
	tree_build(); struct node *f = NULL; for (int i = 0; i < n_nodes; i++) if (!strcmp(nodes[i].id, id)) f = &nodes[i];
	if (!f) { id = "all"; for (int i = 0; i < n_nodes; i++) if (!strcmp(nodes[i].id, id)) f = &nodes[i]; if (!f) return; }
	snprintf(cur_id, sizeof cur_id, "%s", f->id); cur_kind = f->kind; cur_y = f->y; cur_m = f->m; cur_rating = f->n; snprintf(cur_key, sizeof cur_key, "%s", f->key);
	if (f->kind == K_TAG || f->kind == K_FOLDER) snprintf(cur_key, sizeof cur_key, "%s", f->key);
	if (push) { if (hist_pos < n_hist - 1) n_hist = hist_pos + 1; if (n_hist == 64) { memmove(hist[0], hist[1], sizeof hist[0] * 63); n_hist--; } snprintf(hist[n_hist++], sizeof hist[0], "%s", id); hist_pos = n_hist - 1; }
	sel_clear(); cursor = anchor = -1; scroll_y = 0; model_rebuild(); dirty = true;
}
static void items_changed(void) { tree_build(); model_rebuild(); dirty = true; }
static void items_compact(void) { int j = 0; for (int i = 0; i < n_it; i++) if (!it[i]->gone) it[j++] = it[i]; n_it = j; }
static void apply_meta(struct item *i) {
	if (imp_ts) { gpointer v = g_hash_table_lookup(imp_ts, i->path); if (v) i->imported = (time_t)GPOINTER_TO_SIZE(v); }
	struct meta *m = metas ? g_hash_table_lookup(metas, i->path) : NULL; if (!m) return;
	i->rating = m->rating; i->caption = m->caption ? strdup(m->caption) : NULL; i->tags = m->tags ? strdup(m->tags) : NULL;
	if (i->tags) { char *cp = strdup(i->tags); for (char *s = strtok(cp, ";"); s; s = strtok(NULL, ";")) tag_register(s); free(cp); }
}
static void absorb_pending(void) {
	pthread_mutex_lock(&pmx); struct pend *p = pend_head; pend_head = NULL; pthread_mutex_unlock(&pmx);
	bool any = false;
	while (p) { struct pend *nx = p->next; struct item *i = p->i; apply_meta(i);
		if (n_it == cap_it) { cap_it = cap_it ? cap_it * 2 : 1024; it = realloc(it, sizeof(struct item *) * cap_it); }
		it[n_it++] = i; any = true; free(p); p = nx; }
	if (any) items_changed();
}

static cairo_surface_t *png_strip(int id) { return lib(id); }

/* ---------- hit regions: drawing registers them, the pointer looks them up (topmost = last) ---------- */
enum { H_NONE, H_BACK, H_FWD, H_TB = 20 /* +0..7 */, H_HELP = 40, H_SEARCH, H_VIEWBTN, H_SB = 50, H_B_ZOOM = 60, H_B_GRID, H_B_PREV, H_B_ORB, H_B_NEXT, H_B_CCW, H_B_CW, H_B_DEL,
	H_B_FIT, H_B_SLIDER, H_PANE, H_INFO_RATE = 100 /* +1..5 */, H_INFO_TAGS = 110, H_INFO_CAP, H_INFO_CLOSE, H_INFO_TAGDEL = 200 /* +n */,
	H_TREE = 1000, H_EXP = 2000, H_GHDR = 3000, H_MENU = 4000, H_TILE = 100000 };
struct hit { double x, y, w, h; int id; };
static struct hit hits[8192]; static int n_hits;
static void hit_add(double x, double y, double w, double h, int id) { if (n_hits < 8192) hits[n_hits++] = (struct hit){ x, y, w, h, id }; }
static int hit_at(double x, double y) { for (int i = n_hits - 1; i >= 0; i--) if (inr(x, y, hits[i].x, hits[i].y, hits[i].w, hits[i].h)) return hits[i].id; return H_NONE; }
static double px, py; static int hover, pressed;
static bool win_focus = true;                                          /* the window has keyboard focus: selections turn grey without it */
static int press_tile = -1; static bool drag_on;                                                   /* dragging the selected pictures onto a tag / rating in the tree */

/* ---------- popup menus ---------- */
struct pmi { char label[96]; int id; bool en, sep, check, radio, on; };
static struct { bool open; int n, hover; double x, y, w; struct pmi m[32]; } pm;
static void pm_begin(void) { pm.n = 0; pm.hover = -1; }
static void pm_item(const char *label, int id, bool en) { if (pm.n < 32) { struct pmi *m = &pm.m[pm.n++]; memset(m, 0, sizeof *m); snprintf(m->label, sizeof m->label, "%s", label); m->id = id; m->en = en; } }
static void pm_opt(const char *label, int id, bool radio, bool on) { pm_item(label, id, true); pm.m[pm.n - 1].check = !radio; pm.m[pm.n - 1].radio = radio; pm.m[pm.n - 1].on = on; }
static void pm_sep(void) { if (pm.n < 32) { struct pmi *m = &pm.m[pm.n++]; memset(m, 0, sizeof *m); m->sep = true; } }
static void pm_show(double x, double y) {
	double w = 120; for (int i = 0; i < pm.n; i++) { char b[100]; double tw = ui_text_width(F, ui_strip_mn(pm.m[i].label, b, sizeof b)); if (tw + 64 > w) w = tw + 64; }
	double h = 6; for (int i = 0; i < pm.n; i++) h += pm.m[i].sep ? 8 : 22;
	pm.w = w; pm.x = fmin(fmax(2, x), W - w - 2); pm.y = fmin(y, H - h - 2); pm.open = true; pm.hover = -1;
}
static double pm_h(void) { double h = 6; for (int i = 0; i < pm.n; i++) h += pm.m[i].sep ? 8 : 22; return h; }
static int pm_at(double x, double y) {
	if (!pm.open || !inr(x, y, pm.x, pm.y, pm.w, pm_h())) return -2;
	double yy = pm.y + 3; for (int i = 0; i < pm.n; i++) { double h = pm.m[i].sep ? 8 : 22; if (y >= yy && y < yy + h) return pm.m[i].sep ? -1 : i; yy += h; } return -1;
}
static void draw_pm(cairo_t *cr) {
	if (!pm.open) return; double h = pm_h();
	rrect(cr, pm.x + 2, pm.y + 3, pm.w, h, 3); col(cr, 0, 0, 0, 0.18); cairo_fill(cr);
	rrect(cr, pm.x + .5, pm.y + .5, pm.w - 1, h - 1, 2); col(cr, 245, 245, 245, 1); cairo_fill_preserve(cr); col(cr, 151, 151, 151, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	col(cr, 226, 227, 228, 1); cairo_rectangle(cr, pm.x + 28, pm.y + 2, 1, h - 4); cairo_fill(cr); col(cr, 255, 255, 255, 1); cairo_rectangle(cr, pm.x + 29, pm.y + 2, 1, h - 4); cairo_fill(cr);
	double y = pm.y + 3;
	for (int i = 0; i < pm.n; i++) {
		struct pmi *m = &pm.m[i];
		if (m->sep) { col(cr, 215, 215, 215, 1); cairo_rectangle(cr, pm.x + 32, y + 3, pm.w - 36, 1); cairo_fill(cr); y += 8; continue; }
		if (i == pm.hover && m->en) { rrect(cr, pm.x + 3.5, y + .5, pm.w - 7, 21, 2); col(cr, 175, 210, 245, .55); cairo_fill_preserve(cr); col(cr, 120, 180, 235, 1); cairo_stroke(cr); }
		if (m->on) { col(cr, 40, 40, 40, 1); if (m->radio) { cairo_arc(cr, pm.x + 15, y + 11, 3, 0, 2 * M_PI); cairo_fill(cr); } else { cairo_set_line_width(cr, 1.8); cairo_move_to(cr, pm.x + 10, y + 11); cairo_line_to(cr, pm.x + 13.5, y + 14.5); cairo_line_to(cr, pm.x + 19, y + 7); cairo_stroke(cr); } }
		int c = m->en ? 0 : 140; ui_text_mn(cr, F, m->label, pm.x + 36, y + 3, pm.w - 44, 0, c / 255., c / 255., c / 255., 1, false);
		y += 22;
	}
}

/* ---------- state shared by the modes ---------- */
enum { M_GALLERY, M_VIEWER, M_SLIDE };
static int mode = M_GALLERY;
static int tb_menu = -1;                                  /* the toolbar item whose menu is open */

/* the toolbar band, row by row (copied from a real Vista) */
static const unsigned char band_rows[BAND_H][3] = { {154,162,170},{19,28,36},{133,133,135},{90,100,135},{88,97,131},{85,94,126},{83,92,122},{80,89,118},{78,86,113},{75,83,109},{73,80,104},{70,78,100},{68,75,96},{65,72,91},{63,69,87},{60,66,83},{58,63,78},{55,61,74},{53,58,69},
	{15,15,20},{15,15,20},{15,15,20},{15,15,20},{15,15,20},{15,15,20},{15,15,20},{15,15,20},{15,15,20},{15,15,20},{15,15,20},{17,17,24},{29,33,46},{40,48,69},{52,63,92},{64,78,116},{76,94,139},{170,181,208},{15,15,20} };
struct tbi { const char *label; int strip; bool arrow; };
static const struct tbi tbitems[8] = { { "File", 14021, true }, { "Fix", 14022, false }, { "Info", 14023, false }, { "Print", 14024, true }, { "E-mail", 14026, false }, { "Burn", 14046, true }, { "Make a Movie", 14025, false }, { "Open", 14027, true } };
static bool tb_enabled(int k);
static double tb_x[8], tb_w[8];
static void tb_layout(void) {
	double tot = 0; for (int k = 0; k < 8; k++) { tb_w[k] = 27 + ui_text_width(F, tbitems[k].label) + (tbitems[k].arrow ? 15 : 0); tot += tb_w[k] + (k < 7 ? 20 : 0); }
	double x = floor(W * 0.4925 - tot / 2); if (x < 70) x = 70;
	for (int k = 0; k < 8; k++) { tb_x[k] = x; x += tb_w[k] + 20; }
}
static void draw_band(cairo_t *cr) {
	for (int y = 0; y < BAND_H; y++) { cairo_set_source_rgb(cr, band_rows[y][0] / 255., band_rows[y][1] / 255., band_rows[y][2] / 255.); cairo_rectangle(cr, 0, y, W, 1); cairo_fill(cr); }
	/* back and forward */
	int nb = hist_pos > 0 || mode != M_GALLERY, nf = mode == M_GALLERY && hist_pos < n_hist - 1;
	cell(cr, lib(14019), 4, !nb ? 0 : hover == H_BACK ? (pressed == H_BACK ? 3 : 2) : 1, 6, 3, 1); hit_add(6, 3, 30, 29, H_BACK);
	if (mode == M_VIEWER) { text(cr, "Back To Gallery", 40, 9, 140, 0, 255, 255, 255); hit_add(40, 3, 120, 29, H_BACK); }      /* the VM's viewer: one arrow with a label */
	else { cell(cr, lib(14020), 4, !nf ? 0 : hover == H_FWD ? (pressed == H_FWD ? 3 : 2) : 1, 36, 3, 1); hit_add(36, 3, 29, 29, H_FWD); }
	tb_layout();
	for (int k = 0; k < 8; k++) {
		bool en = tb_enabled(k), hot = hover == H_TB + k || tb_menu == k, dn = pressed == H_TB + k || tb_menu == k;
		double x = tb_x[k];
		if (en && (hot || dn)) ui_glass_hover(cr, x - 3, 5, tb_w[k] + 4, 28, 3, 2);
		cell(cr, png_strip(tbitems[k].strip), 4, !en ? 0 : dn ? 3 : hot ? 2 : 1, x, 9.5, 1);
		double tw = text(cr, tbitems[k].label, x + 27, 11.5, 200, 0, en ? 255 : 120, en ? 255 : 125, en ? 255 : 135);
		if (tbitems[k].arrow) { double ax = x + 27 + tw + 8; cairo_move_to(cr, ax, 17); cairo_rel_line_to(cr, 7, 0); cairo_rel_line_to(cr, -3.5, 4); cairo_close_path(cr); col(cr, en ? 255 : 110, en ? 255 : 115, en ? 255 : 125, 1); cairo_fill(cr); }
		hit_add(x - 4, 4, tb_w[k] + 6, 30, H_TB + k);
	}
	cell(cr, lib(14029), 4, hover == H_HELP ? 2 : 1, W - 30, 11, 1); hit_add(W - 32, 9, 20, 20, H_HELP);
}

/* ---------- the navigation tree ---------- */
static cairo_surface_t *tree_icon(int n) { char nm[24]; snprintf(nm, sizeof nm, "ui/t%d", n); return png(nm); }
static void expander(cairo_t *cr, double x, double y, bool open, bool hot) {
	if (open) { cairo_move_to(cr, x + 6.5, y + 1.5); cairo_line_to(cr, x + 6.5, y + 6.5); cairo_line_to(cr, x + 1.5, y + 6.5); cairo_close_path(cr); col(cr, 60, 70, 85, 1); cairo_fill(cr); }
	else { cairo_move_to(cr, x + 1.5, y + .5); cairo_line_to(cr, x + 5.5, y + 4); cairo_line_to(cr, x + 1.5, y + 7.5); cairo_close_path(cr); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, hot ? 40 : 120, hot ? 90 : 130, hot ? 190 : 145, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
}
static int count_for(const struct node *nd);
static void draw_tree(cairo_t *cr) {
	double top = BAND_H, bot = H - BB_H - STATUS_H;
	cairo_save(cr); cairo_rectangle(cr, 0, top, TREE_W, bot - top); cairo_clip(cr);
	for (int k = 0; k < n_nodes; k++) {
		struct node *nd = &nodes[k]; double y = 42 + k * 18 - tree_scroll; if (y + 18 < top || y > bot) continue;
		double ix = 24 + 11 * nd->level; bool cur = !strcmp(nd->id, cur_id), hot = hover == H_TREE + k, drop = false;
		if (drag_on && hot) { drop = nd->kind == K_TAG || nd->kind == K_NEWTAG || nd->kind == K_RATING; if (!drop) hot = false; }
		double tx = ix + 21;
		int tw = nd->kind == K_RATING ? nd->n * 19 : ui_text_width(F, nd->label);
		if (cur || hot || drop || nd->kind == K_PICS || nd->kind == K_VIDS || nd->kind == K_ALL) {
			rrect(cr, ix - 3.5, y + .5, (nd->kind == K_RATING ? tw + 8 : tx - ix + tw + 6), 17, 3);
			if (drop) { col(cr, 190, 215, 250, 1); cairo_fill_preserve(cr); col(cr, 92, 137, 204, 1); }
			else if (cur) { col(cr, 224, 232, 245, 1); cairo_fill_preserve(cr); col(cr, 198, 208, 226, 1); }
			else if (hot) { col(cr, 235, 241, 250, 1); cairo_fill_preserve(cr); col(cr, 205, 218, 238, 1); }
			else { col(cr, 232, 237, 246, 1); cairo_fill_preserve(cr); col(cr, 214, 221, 234, 1); }
			cairo_set_line_width(cr, 1); cairo_stroke(cr);
		}
		if (nd->kids) { expander(cr, ix - 12, y + 5, nd->exp, hover == H_EXP + k); hit_add(ix - 14, y, 14, 18, H_EXP + k); }
		if (nd->kind == K_RATING) { for (int s = 0; s < nd->n; s++) blit(cr, tree_icon(21), ix + s * 19 - 1, y + 1); }
		else { blit(cr, tree_icon(nd->icon), ix, y + 1); bool it_ = nd->kind == K_NEWTAG; ui_text(cr, it_ ? "Segoe UI Italic 9" : F, nd->label, tx, y + 1.5, TREE_W - tx - 4, 0, 0, 0, 0, 1, false); }
		hit_add(ix - 4, y, TREE_W - ix, 18, H_TREE + k);
	}
	cairo_restore(cr);
}
static int count_for(const struct node *nd) { (void)nd; return 0; }

/* ---------- the thumbnails ---------- */
static const char *fmt_date(time_t t, char *out, size_t n) { struct tm tm = tm_of(t); strftime(out, n, "%d/%m/%Y %H.%M", &tm); return out; }
static void draw_frame_video(cairo_t *cr, cairo_surface_t *img, double cx, double cy, double box) {
	cairo_surface_t *fr = lib(7009); if (!fr) return;
	double fw = box, fh = box * 187 / 246.0, x = cx - fw / 2, y = cy - fh / 2;
	double hx = x + fw * 29 / 246, hy = y + fh * 7 / 187, hw = fw * 188 / 246, hh = fh * 172 / 187;
	for (int s = 3; s >= 1; s--) { rrect(cr, x + s, y + s + 1, fw, fh, 2); col(cr, 0, 0, 0, 0.07); cairo_fill(cr); }
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, x, y, fw, fh); cairo_fill(cr);
	if (img) {
		double iw = cairo_image_surface_get_width(img), ih = cairo_image_surface_get_height(img), s = fmin(hw / iw, hh / ih);
		cairo_save(cr); cairo_rectangle(cr, hx, hy, hw, hh); cairo_clip(cr); cairo_translate(cr, hx + (hw - iw * s) / 2, hy + (hh - ih * s) / 2); cairo_scale(cr, s, s);
		cairo_set_source_surface(cr, img, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr);
	}
	cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, fw / 246.0, fh / 187.0); cairo_set_source_surface(cr, fr, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr);
}
static void draw_thumb(cairo_t *cr, struct item *i, double x0, double y0, bool hot) {
	double cx = x0 + tile / 2.0, cy = y0 + tile_h() / 2.0, hb = tile - 7;
	if (i->sel) { rrect(cr, cx - hb / 2 + .5, cy - hb / 2 + .5, hb - 1, hb - 1, 4); cairo_pattern_t *g = cairo_pattern_create_linear(0, cy - hb / 2, 0, cy + hb / 2); if (win_focus) { cairo_pattern_add_color_stop_rgb(g, 0, 225 / 255., 236 / 255., 250 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 175 / 255., 211 / 255., 250 / 255.); } else { cairo_pattern_add_color_stop_rgb(g, 0, 230 / 255., 235 / 255., 241 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 195 / 255., 198 / 255., 202 / 255.); } cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); if (win_focus) col(cr, 105, 170, 250, 1); else col(cr, 162, 163, 165, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
	else if (hot) { rrect(cr, cx - hb / 2 + .5, cy - hb / 2 + .5, hb - 1, hb - 1, 4); cairo_pattern_t *g = cairo_pattern_create_linear(0, cy - hb / 2, 0, cy + hb / 2); cairo_pattern_add_color_stop_rgb(g, 0, 223 / 255., 236 / 255., 250 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 208 / 255., 228 / 255., 251 / 255.); cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); col(cr, 176, 213, 252, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
	cairo_surface_t *th = item_thumb(i); double box = tile - 15;      /* measured on the VM: a film frame is 96 px wide, a picture 96 px plus its white border */
	if (i->video) { draw_frame_video(cr, th, cx, cy, tile - 21); return; }
	if (!th) { rrect(cr, cx - box * .35, cy - box * .27, box * .7, box * .54, 2); col(cr, 255, 255, 255, .6); cairo_fill(cr); return; }
	double iw = i->sw, ih = i->shh, s = fmin((box - 6) / iw, (box - 6) / ih), dw = floor(iw * s), dh = floor(ih * s), x = floor(cx - dw / 2), y = floor(cy - dh / 2);
	for (int k = 3; k >= 1; k--) { cairo_rectangle(cr, x - 3 + k, y - 3 + k + 1, dw + 6, dh + 6); col(cr, 0, 0, 0, 0.07); cairo_fill(cr); }
	cairo_rectangle(cr, x - 3, y - 3, dw + 6, dh + 6); col(cr, 255, 255, 255, 1); cairo_fill(cr);
	cairo_rectangle(cr, x - 2.5, y - 2.5, dw + 5, dh + 5); col(cr, 196, 200, 208, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, dw / iw, dh / ih); cairo_set_source_surface(cr, th, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr);
}
static void tile_pos(int k, int *g_out, double *x, double *y) {          /* viewport-relative position of order[k] (screen coordinates) */
	int g = 0; while (g + 1 < n_grps && grps[g + 1].first <= k) g++;
	int gm = group_mode(); int j = k - grps[g].first; int r = j / vcols, c = j % vcols;
	*g_out = g; *x = TREE_W + 11 + c * tile; *y = VP_Y + grps[g].y + (gm == GM_NONE ? 0 : HDR_H) + r * tile_h() - scroll_y;
}
static void group_label(int g, char *out, size_t n) {
	int ns = 0; for (int k = grps[g].first; k < grps[g].first + grps[g].n; k++) if (it[order[k]]->sel) ns++;
	char c[64]; snprintf(c, sizeof c, grps[g].n == 1 ? "%d item" : "%d items", grps[g].n);
	if (ns) snprintf(out, n, "%s - %s, %d selected", grps[g].title, c, ns); else snprintf(out, n, "%s - %s", grps[g].title, c);
}
static int hover_tile = -1; static uint64_t hover_since;
static void draw_grid(cairo_t *cr) {
	double top = VP_Y, bot = H - BB_H, left = TREE_W, right = W - SB_W - right_w();
	cairo_save(cr); cairo_rectangle(cr, left, top, right - left, bot - top); cairo_clip(cr);
	int gm = group_mode();
	for (int g = 0; g < n_grps; g++) {
		double gy = top + grps[g].y - scroll_y, gh = (gm == GM_NONE ? 0 : HDR_H) + (grps[g].collapsed ? 0 : ((grps[g].n + vcols - 1) / vcols) * tile_h());
		if (gy + gh < top - 4 || gy > bot) continue;
		if (gm != GM_NONE) {
			char lb[300]; group_label(g, lb, sizeof lb); int ns = 0; for (int k = grps[g].first; k < grps[g].first + grps[g].n; k++) if (it[order[k]]->sel) ns++;
			double tw = ns ? text(cr, lb, left + 11, gy - 0.5, right - left - 80, 0, 0, 0, 0) : text(cr, lb, left + 11, gy - 0.5, right - left - 80, 0, 130, 140, 156);
			col(cr, 166, 172, 184, 1); cairo_rectangle(cr, left + 11 + tw + 7, gy + 8, right - 22 - (left + 11 + tw + 7), 1); cairo_fill(cr);
			double ax = right - 11; cairo_move_to(cr, ax, gy + (grps[g].collapsed ? 6 : 10)); cairo_rel_line_to(cr, 8, 0); cairo_rel_line_to(cr, -4, grps[g].collapsed ? 4 : -4); cairo_close_path(cr); col(cr, 70, 75, 85, 1); cairo_fill(cr);
			hit_add(left, gy - 2, right - left, HDR_H, H_GHDR + g);
		}
		if (grps[g].collapsed) continue;
		for (int j = 0; j < grps[g].n; j++) {
			int k = grps[g].first + j; int r = j / vcols, c = j % vcols;
			double x = left + 11 + c * tile, y = top + grps[g].y + (gm == GM_NONE ? 0 : HDR_H) + r * tile_h() - scroll_y;
			if (y + tile_h() < top || y > bot) continue;
			draw_thumb(cr, it[order[k]], x, y, hover == H_TILE + k);
			hit_add(x, y, tile, tile_h(), H_TILE + k);
		}
	}
	cairo_restore(cr);
	/* the scrollbar */
	double vh = vp_h(), sth, sty; sb_geom(&sth, &sty);
	draw_wh_scrollbar(cr, right, top, vh, sty, sth, hover == H_SB); hit_add(right, top, SB_W, vh, H_SB);
}
static void draw_searchrow(cairo_t *cr) {
	double rx = W - right_w();
	cell(cr, png("png/lib_313"), 4, hover == H_VIEWBTN ? 2 : 1, rx - 292, 49, 1);
	cairo_move_to(cr, rx - 268, 55); cairo_rel_line_to(cr, 7, 0); cairo_rel_line_to(cr, -3.5, 4); cairo_close_path(cr); col(cr, 20, 20, 20, 1); cairo_fill(cr);
	hit_add(rx - 296, 46, 40, 22, H_VIEWBTN);
	double bx = rx - 247, by = 46, bw = 237, bh = 21;
	rrect(cr, bx + .5, by + .5, bw - 1, bh - 1, 2); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, search_focus ? 90 : 143, search_focus ? 150 : 152, search_focus ? 220 : 168, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	if (search[0]) text(cr, search, bx + 6, by + 3, bw - 50, 0, 0, 0, 0); else ui_text(cr, "Segoe UI Italic 9", "Search", bx + 6, by + 3, bw - 50, 0, .45, .45, .5, 1, false);
	if (search_focus && ((now_ms() / 530) & 1)) { double tw = search[0] ? ui_text_width(F, search) : 0; col(cr, 0, 0, 0, 1); cairo_rectangle(cr, bx + 6 + tw, by + 3, 1, 15); cairo_fill(cr); }
	double mx = bx + bw - 30, my = by + 9; cairo_new_path(cr); cairo_set_line_width(cr, 1.8); col(cr, 40, 95, 200, 1); cairo_arc(cr, mx + 1, my - 1.5, 4.2, 0, 2 * M_PI); cairo_stroke(cr);
	cairo_move_to(cr, mx - 2, my + 1.5); cairo_line_to(cr, mx - 6, my + 5.5); cairo_stroke(cr);
	cairo_move_to(cr, bx + bw - 14, by + 9); cairo_rel_line_to(cr, 7, 0); cairo_rel_line_to(cr, -3.5, 4); cairo_close_path(cr); col(cr, 20, 20, 20, 1); cairo_fill(cr);
	hit_add(bx, by, bw, bh, H_SEARCH);
}
static void draw_status(cairo_t *cr) {
	char b[96]; int ns = sel_count();
	if (ns) snprintf(b, sizeof b, "%d item%s, %d selected", n_order, n_order == 1 ? "" : "s", ns); else snprintf(b, sizeof b, "%d item%s", n_order, n_order == 1 ? "" : "s");
	if (scanning) strncat(b, "  (looking for pictures...)", sizeof b - strlen(b) - 1);
	text(cr, b, 16, H - BB_H - 16, TREE_W - 18, 0, 0, 0, 0); if (scanning) blit(cr, png("png/lib_2761"), 0, H - BB_H - 17);   /* the VM shows no icon here */
}

/* ---------- the glass bar at the bottom ---------- */
static bool bar_slider_open; static bool sizing;
static double slider_x0, slider_y0;
static void draw_pill(cairo_t *cr, double pl, double pt, double pw, double ph) {
	rrect(cr, pl + .5, pt + .5, pw - 1, ph - 1, ph / 2); cairo_pattern_t *g = cairo_pattern_create_linear(0, pt, 0, pt + ph);
	cairo_pattern_add_color_stop_rgba(g, 0, 118 / 255., 132 / 255., 150 / 255., .62); cairo_pattern_add_color_stop_rgba(g, .5, 74 / 255., 88 / 255., 108 / 255., .62); cairo_pattern_add_color_stop_rgba(g, 1, 58 / 255., 72 / 255., 92 / 255., .7);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); col(cr, 22, 32, 48, .9); cairo_set_line_width(cr, 1.2); cairo_stroke(cr);
	rrect(cr, pl + 1.5, pt + 1.5, pw - 3, ph - 3, ph / 2 - 1); col(cr, 170, 185, 205, .35); cairo_set_line_width(cr, 1); cairo_stroke(cr);
}
static bool can_prev_next(int d) { int c = cursor + d; return n_order > 0 && c >= 0 && c < n_order; }
static void draw_bottom(cairo_t *cr) {
	double bt = H - BB_H; col(cr, 149, 158, 166, 1); cairo_rectangle(cr, 0, bt, W, 1); cairo_fill(cr);
	double pw = 404, pl = floor(W / 2.0 - pw / 2), pt = bt + 11, ph = 37, mid = pt + ph / 2;
	draw_pill(cr, pl, pt, pw, ph);
	bool has = sel_count() > 0 || cursor >= 0; struct item *ci = cur_item(); bool pic = ci && !ci->video;
	struct { cairo_surface_t *s; int n; double x; int id; bool en; } b[] = {
		{ lib(4019), 4, pl + 26, H_B_ZOOM, true }, { mode == M_VIEWER ? lib(4124) : lib(4127), 4, pl + 84, mode == M_VIEWER ? H_B_FIT : H_B_GRID, pic || mode == M_VIEWER }, { lib(4006), 4, pl + 130, H_B_PREV, can_prev_next(-1) },
		{ lib(4000), 4, pl + 180, H_B_ORB, n_order > 0 }, { lib(4003), 4, pl + 225, H_B_NEXT, can_prev_next(1) },
		{ lib(4009), 4, pl + 287, H_B_CCW, pic }, { lib(4012), 4, pl + 320, H_B_CW, pic }, { lib(4015), 4, pl + 367, H_B_DEL, has } };
	for (int k = 0; k < 8; k++) {
		if (!b[k].s) continue; int w = cell_w(b[k].s, 4), h = cell_h(b[k].s);
		int st = !b[k].en ? 0 : hover == b[k].id ? (pressed == b[k].id ? 3 : 2) : 1; if (b[k].id == H_B_ZOOM && bar_slider_open) st = 3;
		cell(cr, b[k].s, 4, st, b[k].x, mid - h / 2.0 + (b[k].id == H_B_ORB ? 0 : 0), 1); hit_add(b[k].x, mid - h / 2.0, w, h, b[k].id);
	}
	col(cr, 22, 32, 48, .6); cairo_rectangle(cr, pl + 357, mid - 10, 1, 20); cairo_fill(cr); col(cr, 150, 165, 185, .4); cairo_rectangle(cr, pl + 358, mid - 10, 1, 20); cairo_fill(cr);
}
static void draw_size_slider(cairo_t *cr) {                           /* the thumbnail-size popup above the magnifier */
	if (!bar_slider_open) return;
	double bt = H - BB_H, pl = floor(W / 2.0 - 202), x = pl + 14, w = 36, h = 150, y = bt - h - 2;
	rrect(cr, x + .5, y + .5, w - 1, h - 1, 3); col(cr, 238, 240, 244, 1); cairo_fill_preserve(cr); col(cr, 110, 120, 135, 1); cairo_stroke(cr);
	double ty = y + 14, th = h - 28; col(cr, 120, 130, 148, 1); cairo_rectangle(cr, x + w / 2 - 1, ty, 2, th); cairo_fill(cr);
	double f = (tile - 64) / 192.0, ky = ty + th * (1 - f);
	rrect(cr, x + w / 2 - 7, ky - 5, 14, 10, 3); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, 60, 110, 200, 1); cairo_stroke(cr);
	slider_x0 = x; slider_y0 = y; hit_add(x, y, w, h, H_B_SLIDER);
}

/* ---------- the toolbar enabled states and the file operations ---------- */
static bool tb_enabled(int k) {
	struct item *c = cur_item(); int ns = sel_count();
	switch (k) { case 0: case 2: return true; case 1: return mode == M_VIEWER || (c && !c->video); case 3: return c && !c->video; default: return ns > 0 || mode != M_GALLERY; }
}

/* ---------- toasts, the text prompt, and the edit fields ---------- */
static char toast_msg[200]; static uint64_t toast_until;
static void toast(const char *m) { snprintf(toast_msg, sizeof toast_msg, "%s", m); toast_until = now_ms() + 3500; dirty = true; }
enum { EF_NONE, EF_SEARCH, EF_TAGS, EF_CAPTION, EF_PROMPT };
static int ef = EF_NONE; static char tag_buf[200], cap_buf[400], prompt_buf[500], prompt_title[120]; static int prompt_kind;
enum { P_NEWTAG, P_RENAME, P_FOLDER, P_RENAMETAG, P_IMPORT, P_BURN };
static char prompt_arg[900]; static bool drop_pending;                   /* the pictures dropped on "Create a New Tag" wait for the name */
static char *ef_buf(size_t *cap) {
	switch (ef) { case EF_SEARCH: *cap = sizeof search; return search; case EF_TAGS: *cap = sizeof tag_buf; return tag_buf; case EF_CAPTION: *cap = sizeof cap_buf; return cap_buf; case EF_PROMPT: *cap = sizeof prompt_buf; return prompt_buf; default: *cap = 0; return NULL; }
}
static void prompt_open(const char *title, const char *init, int kind) { snprintf(prompt_title, sizeof prompt_title, "%s", title); snprintf(prompt_buf, sizeof prompt_buf, "%s", init ? init : ""); prompt_kind = kind; ef = EF_PROMPT; dirty = true; }

/* ---------- operations on the selection ---------- */
static void act_delete(void) {
	struct item *l[4096]; int n = sel_list(l, 4096); if (!n && cursor >= 0 && cursor < n_order) l[n++] = it[order[cursor]]; if (!n) return;
	int ok = 0; for (int k = 0; k < n; k++) { GFile *f = g_file_new_for_path(l[k]->path); GError *e = NULL; if (g_file_trash(f, NULL, &e)) { l[k]->gone = true; ok++; } else { if (e) g_error_free(e); } g_object_unref(f); }
	if (ok) { items_compact(); sel_clear(); cursor = anchor = -1; items_changed(); char b[80]; snprintf(b, sizeof b, "%d item%s moved to the Recycle Bin", ok, ok == 1 ? "" : "s"); toast(b); } else toast("Could not delete the selected files.");
}
static void act_rate(int r) { struct item *l[4096]; int n = sel_list(l, 4096); if (!n) { struct item *c = cur_item(); if (c) l[n++] = c; } for (int k = 0; k < n; k++) { l[k]->rating = r; db_save(l[k]); } if (n) { model_rebuild(); dirty = true; } }
static bool rotate_file(struct item *i, int deg) {                                /* deg 90 or 270; JPEGs losslessly with jpegtran */
	const char *e = strrchr(i->name, '.'); bool jpg = e && (!strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg") || !strcasecmp(e, ".jpe"));
	char tmp[2100]; snprintf(tmp, sizeof tmp, "%s.rot-tmp", i->path); bool ok = false;
	if (jpg) { char d[8]; snprintf(d, sizeof d, "%d", deg); char *argv[] = { "jpegtran", "-rotate", d, "-copy", "all", "-outfile", tmp, i->path, NULL }; int st = 1; GError *er = NULL;
		if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, &st, &er) && st == 0) ok = rename(tmp, i->path) == 0; if (er) g_error_free(er); }
	else { GdkPixbuf *pb = gdk_pixbuf_new_from_file(i->path, NULL); if (pb) { GdkPixbuf *r = gdk_pixbuf_rotate_simple(pb, deg == 90 ? GDK_PIXBUF_ROTATE_CLOCKWISE : GDK_PIXBUF_ROTATE_COUNTERCLOCKWISE);
		if (r) { char *fmt = e && !strcasecmp(e, ".png") ? "png" : e && !strcasecmp(e, ".bmp") ? "bmp" : e && (!strcasecmp(e, ".tif") || !strcasecmp(e, ".tiff")) ? "tiff" : NULL;
			ok = fmt && gdk_pixbuf_save(r, tmp, fmt, NULL, NULL) && rename(tmp, i->path) == 0; g_object_unref(r); } g_object_unref(pb); } }
	if (!ok) unlink(tmp);
	return ok;
}
static void act_rotate(int deg) {
	struct item *l[4096]; int n = sel_list(l, 4096); if (!n) { struct item *c = cur_item(); if (c) l[n++] = c; } int ok = 0;
	for (int k = 0; k < n; k++) if (!l[k]->video && rotate_file(l[k], deg)) { struct stat st; if (stat(l[k]->path, &st) == 0) { l[k]->mtime = st.st_mtime; l[k]->size = st.st_size; } int t = l[k]->w; l[k]->w = l[k]->h; l[k]->h = t; thumb_forget(l[k]); ok++; }
	if (n && !ok) toast("This picture can't be rotated."); dirty = true;
}
static void act_email(void) {
	struct item *l[64]; int n = sel_list(l, 64); if (!n) { struct item *c = cur_item(); if (c) l[n++] = c; } if (!n) return;
	char *argv[140]; int a = 0; argv[a++] = "xdg-email"; for (int k = 0; k < n && a < 136; k++) { argv[a++] = "--attach"; argv[a++] = l[k]->path; } argv[a] = NULL;
	GError *e = NULL; if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, &e)) { toast("No e-mail program found."); if (e) g_error_free(e); }
}
static void spawn_cmd(char **argv, const char *fail) { GError *e = NULL; if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, &e)) { toast(fail); if (e) g_error_free(e); } }
static void act_open_with(const char *prog, bool folder) {
	struct item *c = cur_item(); if (!c) return;
	if (folder) { char *argv[] = { "xdg-open", c->dir, NULL }; spawn_cmd(argv, "Could not open the folder."); }
	else if (prog) { char *argv[] = { (char *)prog, c->path, NULL }; spawn_cmd(argv, "That program is not installed."); }
	else { char *argv[] = { "xdg-open", c->path, NULL }; spawn_cmd(argv, "Could not open the file."); }
}
static void act_print(void) { struct item *l[64]; int n = sel_list(l, 64); if (!n) { struct item *c = cur_item(); if (c) l[n++] = c; } for (int k = 0; k < n; k++) { if (l[k]->video) continue; char *argv[] = { "lp", l[k]->path, NULL }; spawn_cmd(argv, "No printer is available."); } }
static void roots_add(const char *dir);
static void import_start(const char *src, const char *tags);
static void burn_start(const char *title);
/* a folder chooser (wayhorn-dialog / kdialog) that never blocks the window: the dialog runs as a child, a watch collects its answer */
struct chooser { int fd; void (*cb)(const char *); GString *out; };
static void chooser_done(GPid pid, gint status, gpointer ud) {
	struct chooser *c = ud; char tmp[512]; ssize_t n; while ((n = read(c->fd, tmp, sizeof tmp)) > 0) g_string_append_len(c->out, tmp, n);
	close(c->fd); g_spawn_close_pid(pid);
	char *o = c->out->str; o[strcspn(o, "\r\n")] = 0;
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0 && o[0]) c->cb(o);
	g_string_free(c->out, TRUE); free(c);
}
static bool choose_folder(const char *start, void (*cb)(const char *)) {
	char *tool = g_find_program_in_path("wayhorn-dialog"); bool kd = false; if (!tool) { tool = g_find_program_in_path("kdialog"); kd = tool != NULL; } if (!tool) return false;
	char sf[1100]; snprintf(sf, sizeof sf, "--filename=%s/", start ? start : home());
	char *argv_z[] = { tool, "--file-selection", "--directory", sf, NULL }; char *argv_k[] = { tool, "--getexistingdirectory", (char *)(start ? start : home()), NULL };
	GPid pid; gint out = -1; GError *e = NULL;
	bool ok = g_spawn_async_with_pipes(NULL, kd ? argv_k : argv_z, NULL, G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid, NULL, &out, NULL, &e); g_free(tool);
	if (!ok) { if (e) g_error_free(e); return false; }
	fcntl(out, F_SETFL, fcntl(out, F_GETFL) | O_NONBLOCK);
	struct chooser *c = calloc(1, sizeof *c); c->fd = out; c->cb = cb; c->out = g_string_new(NULL); g_child_watch_add(pid, chooser_done, c); return true;
}
static void act_add_folder(void) { if (!choose_folder(home(), roots_add)) prompt_open("Add a folder to the gallery", home(), P_FOLDER); }

/* ---------- Import: copy pictures and videos from a card / folder into Pictures\\<date> <tag> ---------- */
static struct { char src[900], dest[900], tags[300]; volatile int total, done, skipped; volatile bool active, finished; GPtrArray *paths; } imp;
static void import_collect(const char *dir, int depth, GPtrArray *a) {
	DIR *d = opendir(dir); if (!d) return; struct dirent *e;
	while ((e = readdir(d))) { if (e->d_name[0] == '.') continue; char p[2048]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name); struct stat st; if (stat(p, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) { if (depth < 8) import_collect(p, depth + 1, a); } else if (S_ISREG(st.st_mode) && media_kind(e->d_name)) g_ptr_array_add(a, g_strdup(p)); }
	closedir(d);
}
static bool import_copy(const char *src, const char *dest_dir, char *out, size_t on) {      /* never overwrites: "name (2).jpg" */
	int in = open(src, O_RDONLY | O_CLOEXEC); if (in < 0) return false; struct stat st; if (fstat(in, &st) != 0) { close(in); return false; }
	const char *base = strrchr(src, '/'); base = base ? base + 1 : src; const char *dot = strrchr(base, '.'); int stem = dot ? (int)(dot - base) : (int)strlen(base);
	int fd = -1; for (int n = 1; n < 1000 && fd < 0; n++) {
		if (n == 1) snprintf(out, on, "%s/%s", dest_dir, base); else snprintf(out, on, "%s/%.*s (%d)%s", dest_dir, stem, base, n, dot ? dot : "");
		fd = open(out, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644); if (fd < 0 && errno != EEXIST) break; }
	if (fd < 0) { close(in); return false; }
	char *buf = malloc(1 << 20); bool ok = buf != NULL; ssize_t r;
	while (ok && (r = read(in, buf, 1 << 20)) > 0) for (ssize_t w = 0; w < r;) { ssize_t k = write(fd, buf + w, r - w); if (k <= 0) { ok = false; break; } w += k; }
	if (r < 0) ok = false; free(buf);
	struct timespec ts[2] = { st.st_atim, st.st_mtim }; if (ok) futimens(fd, ts);
	close(in); if (close(fd) != 0) ok = false; if (!ok) unlink(out); return ok;
}
static void *import_thread(void *arg) {
	(void)arg; GPtrArray *a = g_ptr_array_new_with_free_func(g_free); import_collect(imp.src, 0, a); imp.total = a->len;
	GPtrArray *made = g_ptr_array_new_with_free_func(g_free); struct pend *batch = NULL; int nb = 0; time_t now = time(NULL);
	for (guint k = 0; k < a->len; k++) {
		const char *s = a->pdata[k]; const char *b = strrchr(s, '/'); b = b ? b + 1 : s; char same[2300]; snprintf(same, sizeof same, "%s/%s", imp.dest, b); struct stat s1, s2;
		if (stat(s, &s1) == 0 && stat(same, &s2) == 0 && s1.st_size == s2.st_size && s1.st_mtime == s2.st_mtime) { imp.skipped++; imp.done++; continue; }       /* imported before */
		char dst[2300]; if (import_copy(s, imp.dest, dst, sizeof dst)) {
			g_ptr_array_add(made, g_strdup(dst)); struct stat st; stat(dst, &st); const char *nm = strrchr(dst, '/') + 1;
			struct item *i = calloc(1, sizeof *i); i->path = strdup(dst); i->name = strdup(nm); i->dir = strdup(imp.dest); i->mtime = i->taken = st.st_mtime; i->size = st.st_size; i->video = media_kind(nm) == 2;
			i->imported = now; if (imp.tags[0]) i->tags = strdup(imp.tags); probe_file(i);
			struct pend *pe = calloc(1, sizeof *pe); pe->i = i; pe->next = batch; batch = pe; nb++;
		}
		imp.done++;
		if (nb >= 20) { pthread_mutex_lock(&pmx); struct pend *t = batch; while (t->next) t = t->next; t->next = pend_head; pend_head = batch; pthread_mutex_unlock(&pmx); batch = NULL; nb = 0; uint64_t v = 1; if (write(scan_fd, &v, 8) < 0) {} }
	}
	if (batch) { pthread_mutex_lock(&pmx); struct pend *t = batch; while (t->next) t = t->next; t->next = pend_head; pend_head = batch; pthread_mutex_unlock(&pmx); }
	g_ptr_array_free(a, TRUE); imp.paths = made; imp.finished = true; uint64_t v = 1; if (write(scan_fd, &v, 8) < 0) {}
	return NULL;
}
static void import_finish(void) {                                          /* main thread: remember the import date and the tags */
	imp.finished = false; imp.active = false; GPtrArray *made = imp.paths; imp.paths = NULL; if (!made) return;
	time_t now = time(NULL); if (db) sqlite3_exec(db, "BEGIN", NULL, NULL, NULL);
	for (guint k = 0; k < made->len; k++) { const char *p = made->pdata[k]; sqlite3_stmt *st;
		g_hash_table_insert(imp_ts, strdup(p), GSIZE_TO_POINTER((gsize)now));
		if (db && sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO imports(path,ts) VALUES(?,?)", -1, &st, NULL) == SQLITE_OK) { sqlite3_bind_text(st, 1, p, -1, SQLITE_STATIC); sqlite3_bind_int64(st, 2, now); sqlite3_step(st); sqlite3_finalize(st); }
		if (db && imp.tags[0] && sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO meta(path,rating,caption,tags) VALUES(?,0,'',?)", -1, &st, NULL) == SQLITE_OK) { sqlite3_bind_text(st, 1, p, -1, SQLITE_STATIC); sqlite3_bind_text(st, 2, imp.tags, -1, SQLITE_STATIC); sqlite3_step(st); sqlite3_finalize(st); }
		if (imp.tags[0]) { struct meta *m = calloc(1, sizeof *m); m->tags = strdup(imp.tags); g_hash_table_insert(metas, strdup(p), m); } }
	if (db) sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
	if (imp.tags[0]) { char *cp = strdup(imp.tags); for (char *s = strtok(cp, ";"); s; s = strtok(NULL, ";")) tag_register(s); free(cp); }
	char b[200]; if (made->len) { snprintf(b, sizeof b, "%u item%s imported.%s", made->len, made->len == 1 ? "" : "s", imp.skipped ? " Items imported earlier were skipped." : ""); select_node("recent", true); }
	else snprintf(b, sizeof b, imp.total ? "Everything on this device was already imported." : "No pictures or videos were found there.");
	g_ptr_array_free(made, TRUE); items_changed(); toast(b);
}
static void import_start(const char *src, const char *tags_in) {
	if (imp.active) { toast("An import is already in progress."); return; }
	char *tg[32]; int nt = 0; char *cp = strdup(tags_in); for (char *s = strtok(cp, ";,"); s && nt < 30; s = strtok(NULL, ";,")) { s = g_strstrip(s); if (s[0] && !strchr(s, '/')) { bool dup = false; for (int k = 0; k < nt; k++) if (!strcasecmp(tg[k], s)) dup = true; if (!dup) tg[nt++] = s; } }
	qsort(tg, nt, sizeof(char *), strcmp_ci); imp.tags[0] = 0; for (int k = 0; k < nt; k++) { if (k) strncat(imp.tags, ";", sizeof imp.tags - strlen(imp.tags) - 1); strncat(imp.tags, tg[k], sizeof imp.tags - strlen(imp.tags) - 1); }
	const char *pics = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES); char base[900]; snprintf(base, sizeof base, "%s", pics ? pics : "");
	if (!base[0]) snprintf(base, sizeof base, "%s/Pictures", home());
	char day[16]; time_t now = time(NULL); strftime(day, sizeof day, "%Y-%m-%d", localtime(&now));
	snprintf(imp.dest, sizeof imp.dest, "%s/%s%s%s", base, day, nt ? " " : "", nt ? tg[0] : ""); free(cp);
	snprintf(imp.src, sizeof imp.src, "%s", src); imp.total = imp.done = imp.skipped = 0; imp.finished = false;
	mkdir_p(imp.dest); bool covered = false; for (int r = 0; r < n_roots; r++) if (!strncmp(imp.dest, roots[r], strlen(roots[r]))) covered = true;
	if (!covered) roots_add(imp.dest);
	imp.active = true; pthread_t th; pthread_create(&th, NULL, import_thread, NULL); pthread_detach(th); toast("Importing...");
}
/* ---------- Burn > Data Disc: xorriso writes the selection to the drive (WAYHORN_BURN_DEV=file.iso writes an image instead: for tests) ---------- */
static struct { bool active; int pct; GString *log; guint wid; GPid pid; char dev[300]; bool block; } burn;
static const char *burn_dev(void) { const char *e = getenv("WAYHORN_BURN_DEV"); return e && *e ? e : "/dev/sr0"; }
static gboolean burn_read(GIOChannel *ch, GIOCondition cond, gpointer ud) {
	(void)ud; char buf[1024]; gsize n = 0; GIOStatus st = g_io_channel_read_chars(ch, buf, sizeof buf - 1, &n, NULL);
	if (n) { buf[n] = 0; g_string_append_len(burn.log, buf, n); if (burn.log->len > 4000) g_string_erase(burn.log, 0, burn.log->len - 3000);
		double pc; for (const char *q = buf; (q = strstr(q, "Writing:")); q += 8) if (sscanf(q, "Writing: %*[0-9]s %lf%%", &pc) == 1) burn.pct = (int)pc; }
	(void)cond; return st != G_IO_STATUS_EOF && st != G_IO_STATUS_ERROR;
}
static void burn_done(GPid pid, gint status, gpointer ud) {
	(void)ud; g_spawn_close_pid(pid); burn.active = false; char b[240]; const char *lg = burn.log->str;
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0) snprintf(b, sizeof b, burn.block ? "The disc was burned successfully." : "The disc image was written.");
	else if (strcasestr(lg, "no media") || strcasestr(lg, "media is not present") || strcasestr(lg, "not ready")) snprintf(b, sizeof b, "Insert a blank writable disc into the drive.");
	else if (strcasestr(lg, "not blank") || strcasestr(lg, "appendable") || strcasestr(lg, "closed") || strcasestr(lg, "write once")) snprintf(b, sizeof b, "This disc is full or closed. Insert a blank disc.");
	else if (strcasestr(lg, "exceeds") || strcasestr(lg, "too large") || strcasestr(lg, "free space") || strcasestr(lg, "cannot be added")) snprintf(b, sizeof b, "The files don't fit on this disc.");
	else if (strcasestr(lg, "permission") || strcasestr(lg, "cannot open")) snprintf(b, sizeof b, "Could not use the disc drive (permission denied).");
	else snprintf(b, sizeof b, "The disc could not be burned.");
	g_string_free(burn.log, TRUE); burn.log = NULL; toast(b);
}
static void burn_start(const char *title) {
	if (burn.active) { toast("A disc is already being burned."); return; }
	struct item *l[4096]; int n = sel_list(l, 4096); if (!n) { toast("Select the pictures you want to burn first."); return; }
	char *xo = g_find_program_in_path("xorriso"); if (!xo) { toast("xorriso is not installed."); return; }
	snprintf(burn.dev, sizeof burn.dev, "%s", burn_dev()); struct stat st; burn.block = stat(burn.dev, &st) == 0 && S_ISBLK(st.st_mode);
	if (burn.block && access(burn.dev, W_OK) != 0) { g_free(xo); toast("Could not use the disc drive (permission denied)."); return; }
	GPtrArray *a = g_ptr_array_new_with_free_func(g_free); g_ptr_array_add(a, xo); g_ptr_array_add(a, g_strdup(burn.block ? "-dev" : "-outdev")); g_ptr_array_add(a, g_strdup(burn.dev));
	char vol[40]; snprintf(vol, sizeof vol, "%s", title[0] ? title : "Data Disc"); for (char *c = vol; *c; c++) if (*c == '/' || *c == '"') *c = '_'; g_ptr_array_add(a, g_strdup("-volid")); g_ptr_array_add(a, g_strdup(vol));
	GHashTable *used = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (int k = 0; k < n; k++) { char nm[600]; snprintf(nm, sizeof nm, "%s", l[k]->name); for (int u = 2; g_hash_table_contains(used, nm); u++) { const char *d = strrchr(l[k]->name, '.'); int stem = d ? (int)(d - l[k]->name) : (int)strlen(l[k]->name); snprintf(nm, sizeof nm, "%.*s (%d)%s", stem, l[k]->name, u, d ? d : ""); }
		g_hash_table_add(used, g_strdup(nm)); g_ptr_array_add(a, g_strdup("-map")); g_ptr_array_add(a, g_strdup(l[k]->path)); g_ptr_array_add(a, g_strdup_printf("/%s", nm)); }
	g_hash_table_destroy(used); g_ptr_array_add(a, g_strdup("-commit")); if (burn.block) { g_ptr_array_add(a, g_strdup("-eject")); g_ptr_array_add(a, g_strdup("all")); } g_ptr_array_add(a, NULL);
	gint err_fd = -1; GError *e = NULL;
	bool ok = g_spawn_async_with_pipes(NULL, (char **)a->pdata, NULL, G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, &burn.pid, NULL, NULL, &err_fd, &e);
	g_ptr_array_free(a, TRUE); if (!ok) { if (e) g_error_free(e); toast("Could not start the disc burner."); return; }
	burn.active = true; burn.pct = 0; burn.log = g_string_new(NULL); GIOChannel *ch = g_io_channel_unix_new(err_fd); g_io_channel_set_encoding(ch, NULL, NULL); g_io_channel_set_flags(ch, G_IO_FLAG_NONBLOCK, NULL); g_io_channel_set_close_on_unref(ch, TRUE);
	burn.wid = g_io_add_watch(ch, G_IO_IN | G_IO_HUP | G_IO_ERR, burn_read, NULL); g_io_channel_unref(ch); g_child_watch_add(burn.pid, burn_done, NULL); toast("Preparing to burn the disc...");
}
static void act_burn(void) {
	struct item *l[4096]; int n = sel_list(l, 4096); if (!n) { toast("Select the pictures you want to burn first."); return; }
	struct stat st; const char *dev = burn_dev(); if (stat(dev, &st) != 0 && !getenv("WAYHORN_BURN_DEV")) { toast("No disc drive was found."); return; }
	double mb = 0; for (int k = 0; k < n; k++) mb += l[k]->size / 1048576.0; char day[16], t[120]; time_t now = time(NULL); strftime(day, sizeof day, "%Y-%m-%d", localtime(&now));
	snprintf(t, sizeof t, "Disc title (%d item%s, %.0f MB):", n, n == 1 ? "" : "s", mb); prompt_open(t, day, P_BURN);
}
static void import_source_chosen(const char *dir) { snprintf(prompt_arg, sizeof prompt_arg, "%s", dir); prompt_open("Tag these pictures and videos (optional):", "", P_IMPORT); }
static void act_import(void) {                                                       /* a mounted card / camera if there is exactly one, else ask */
	const char *user = getenv("USER"); char found[900] = ""; int nf = 0; const char *bases[2]; char b0[300], b1[300]; snprintf(b0, sizeof b0, "/run/media/%s", user ? user : ""); snprintf(b1, sizeof b1, "/media/%s", user ? user : ""); bases[0] = b0; bases[1] = b1;
	for (int b = 0; b < 2; b++) { DIR *d = opendir(bases[b]); if (!d) continue; struct dirent *e;
		while ((e = readdir(d))) { if (e->d_name[0] == '.') continue; char p[1200], dc[1300]; snprintf(p, sizeof p, "%s/%s", bases[b], e->d_name); snprintf(dc, sizeof dc, "%s/DCIM", p); struct stat st;
			if (stat(dc, &st) == 0 && S_ISDIR(st.st_mode)) { snprintf(found, sizeof found, "%s", p); nf++; } }
		closedir(d); }
	if (nf == 1) { import_source_chosen(found); return; }
	if (!choose_folder(b0, import_source_chosen)) prompt_open("Import from which folder or card?", home(), P_IMPORT + 100);
}
static void roots_add(const char *dir) {
	struct stat st; if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) { toast("That folder doesn't exist."); return; }
	for (int r = 0; r < n_roots; r++) if (!strcmp(roots[r], dir)) { toast("That folder is already in the gallery."); return; }
	if (n_roots >= 16) return; snprintf(roots[n_roots++], sizeof roots[0], "%s", dir);
	char f[900]; const char *xc = getenv("XDG_CONFIG_HOME"); if (xc && *xc) snprintf(f, sizeof f, "%s/wayhorn/photos", xc); else snprintf(f, sizeof f, "%s/.config/wayhorn/photos", home());
	char d[900]; snprintf(d, sizeof d, "%s", f); char *sl = strrchr(d, '/'); if (sl) { *sl = 0; mkdir_p(d); }
	FILE *fp = fopen(f, "w"); if (fp) { for (int r = 0; r < n_roots; r++) fprintf(fp, "folder=%s\n", roots[r]); fclose(fp); }
	scanning = true; struct pend *b = NULL; int nb = 0; scan_dir(dir, 0, &b, &nb);
	pthread_mutex_lock(&pmx); if (b) { struct pend *t = b; while (t->next) t = t->next; t->next = pend_head; pend_head = b; } pthread_mutex_unlock(&pmx); scanning = false; uint64_t v = 1; if (write(scan_fd, &v, 8) < 0) {}
	toast("Folder added to the gallery.");
}
static void rename_item(struct item *i, const char *nn) {
	if (!nn[0] || strchr(nn, '/')) { toast("That name isn't valid."); return; }
	char np[2300]; snprintf(np, sizeof np, "%s/%s", i->dir, nn); if (!strcmp(np, i->path)) return;
	if (access(np, F_OK) == 0) { toast("A file with that name already exists."); return; }
	if (rename(i->path, np) != 0) { toast("Could not rename the file."); return; }
	if (db) { sqlite3_stmt *st; if (sqlite3_prepare_v2(db, "UPDATE meta SET path=? WHERE path=?", -1, &st, NULL) == SQLITE_OK) { sqlite3_bind_text(st, 1, np, -1, SQLITE_STATIC); sqlite3_bind_text(st, 2, i->path, -1, SQLITE_STATIC); sqlite3_step(st); sqlite3_finalize(st); } }
	if (db) { sqlite3_stmt *st; if (sqlite3_prepare_v2(db, "UPDATE imports SET path=? WHERE path=?", -1, &st, NULL) == SQLITE_OK) { sqlite3_bind_text(st, 1, np, -1, SQLITE_STATIC); sqlite3_bind_text(st, 2, i->path, -1, SQLITE_STATIC); sqlite3_step(st); sqlite3_finalize(st); } }
	if (imp_ts && g_hash_table_lookup(imp_ts, i->path)) { gpointer v = g_hash_table_lookup(imp_ts, i->path); g_hash_table_remove(imp_ts, i->path); g_hash_table_insert(imp_ts, strdup(np), v); }
	free(i->path); free(i->name); i->path = strdup(np); i->name = strdup(nn); thumb_forget(i); model_rebuild(); dirty = true;
}
static void prompt_done(bool ok) {
	ef = EF_NONE; dirty = true; bool dp = drop_pending; drop_pending = false; if (!ok) return;
	switch (prompt_kind) {
	case P_NEWTAG: { char *t = g_strstrip(prompt_buf); if (t[0]) { tag_register(t);
		if (dp) { struct item *l[4096]; int n = sel_list(l, 4096); for (int k = 0; k < n; k++) item_add_tag(l[k], t); char b[260]; snprintf(b, sizeof b, "Tag \"%s\" created and added to %d item%s.", t, n, n == 1 ? "" : "s"); items_changed(); toast(b); }
		else { items_changed(); toast("Tag created."); } } break; }
	case P_RENAME: { struct item *c = cur_item(); if (c) rename_item(c, g_strstrip(prompt_buf)); break; }
	case P_FOLDER: roots_add(g_strstrip(prompt_buf)); break;
	case P_IMPORT: import_start(prompt_arg, g_strstrip(prompt_buf)); break;
	case P_BURN: burn_start(g_strstrip(prompt_buf)); break;
	case P_IMPORT + 100: import_source_chosen(g_strstrip(prompt_buf)); break;
	case P_RENAMETAG: { char *nt = g_strstrip(prompt_buf); if (nt[0] && strcasecmp(nt, prompt_arg)) { for (int k = 0; k < n_it; k++) if (item_has_tag(it[k], prompt_arg)) { item_del_tag(it[k], prompt_arg); item_add_tag(it[k], nt); } tag_forget(prompt_arg); tag_register(nt); items_changed(); } break; }
	}
}
static void tag_delete_all(const char *t) { for (int k = 0; k < n_it; k++) if (item_has_tag(it[k], t)) item_del_tag(it[k], t); tag_forget(t); if (cur_kind == K_TAG) select_node("all", false); items_changed(); }
static void commit_tags(void) {                                          /* the Add tags box: "Ocean; Wildlife" */
	struct item *l[4096]; int n = sel_list(l, 4096); if (!n) { struct item *c = cur_item(); if (c) l[n++] = c; }
	for (char *s = strtok(tag_buf, ";,"); s; s = strtok(NULL, ";,")) { char *t = g_strstrip(s); if (t[0]) for (int k = 0; k < n; k++) item_add_tag(l[k], t); }
	tag_buf[0] = 0; items_changed();
}
static void commit_caption(void) { struct item *l[4096]; int n = sel_list(l, 4096); if (!n) { struct item *c = cur_item(); if (c) l[n++] = c; } for (int k = 0; k < n; k++) { free(l[k]->caption); l[k]->caption = cap_buf[0] ? strdup(cap_buf) : NULL; db_save(l[k]); } }

/* ---------- the Info pane ---------- */
static char *fmt_size(off_t b, char *out, size_t n) { if (b >= 1 << 30) snprintf(out, n, "%.1f GB", b / 1073741824.0); else if (b >= 1 << 20) snprintf(out, n, "%.1f MB", b / 1048576.0); else snprintf(out, n, "%ld KB", (long)((b + 1023) / 1024)); return out; }
static void star_row(cairo_t *cr, double x, double y, int r, int hover_n, int id_base) {
	for (int s = 1; s <= 5; s++) { int v = hover_n ? hover_n : r; blit(cr, tree_icon(s <= v ? 21 : 22), x + (s - 1) * 19, y); hit_add(x + (s - 1) * 19, y, 18, 17, id_base + s); }
}
static int item_duration(struct item *c) {                                  /* ffprobe, once, only for the video being looked at */
	if (c->dur) return c->dur; c->dur = -1; char *argv[] = { "ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", c->path, NULL }; char *out = NULL; int st = 0;
	if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL) && st == 0 && out) { double d = g_ascii_strtod(out, NULL); if (d > 0) c->dur = (int)(d + .5); } g_free(out); return c->dur;
}
static void info_thumb(cairo_t *cr, struct item *c, cairo_surface_t *th, double cx, double ytop) {        /* the picture / film frame, 78 px wide */
	if (c->video) { draw_frame_video(cr, th, cx, ytop + 28, 74); return; }
	double iw = c->sw, ih = c->shh, s = fmin(80 / iw, 56 / ih), dw = floor(iw * s), dh = floor(ih * s), x = floor(cx - dw / 2), y = floor(ytop + 54 - dh - 3);
	for (int k = 3; k >= 1; k--) { cairo_rectangle(cr, x - 3 + k, y - 3 + k + 1, dw + 6, dh + 6); col(cr, 0, 0, 0, 0.07); cairo_fill(cr); }
	cairo_rectangle(cr, x - 3, y - 3, dw + 6, dh + 6); col(cr, 255, 255, 255, 1); cairo_fill(cr); cairo_rectangle(cr, x - 2.5, y - 2.5, dw + 5, dh + 5); col(cr, 196, 200, 208, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, dw / iw, dh / ih); cairo_set_source_surface(cr, th, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr);
}
static void draw_info(cairo_t *cr) {
	double x0 = W - INFO_PW, top = BAND_H, bot = H - BB_H, cx = x0 + 105, ph = bot - top;
	cairo_pattern_t *g = cairo_pattern_create_linear(0, top, 0, top + 240); cairo_pattern_add_color_stop_rgb(g, 0, 207 / 255., 218 / 255., 231 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 238 / 255., 243 / 255., 250 / 255.);
	cairo_rectangle(cr, x0, top, INFO_PW, ph); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	col(cr, 218, 226, 237, 1); cairo_rectangle(cr, x0, top, 1, ph); cairo_fill(cr); col(cr, 255, 255, 255, 1); cairo_rectangle(cr, x0 + 1, top, 1, ph); cairo_fill(cr); col(cr, 196, 203, 211, 1); cairo_rectangle(cr, x0 + 2, top, 1, ph); cairo_fill(cr);
	hit_add(x0, top, INFO_PW, ph, H_PANE);
	textb(cr, "x", W - 22, top + 8, 12, 1, hover == H_INFO_CLOSE ? 40 : 123, hover == H_INFO_CLOSE ? 90 : 146, hover == H_INFO_CLOSE ? 160 : 168); hit_add(W - 28, top + 2, 22, 22, H_INFO_CLOSE);
	struct item *l[4096]; int n = sel_list(l, 4096); struct item *c = n ? l[0] : cur_item();
	if (!c) { text(cr, "Select a picture or video to see its information.", x0 + 16, top + 90, INFO_PW - 32, 1, 90, 100, 120); return; }
	cairo_surface_t *th = item_thumb(c); const int LK_R = 0, LK_G = 102, LK_B = 204;
	if (th && n <= 1) { cairo_push_group(cr); info_thumb(cr, c, th, cx, top + 51); cairo_pattern_t *grp = cairo_pop_group(cr); cairo_set_source(cr, grp); cairo_paint(cr);
		double yb = top + 51 + 55; cairo_save(cr); cairo_translate(cr, 0, 2 * yb); cairo_scale(cr, 1, -1); cairo_set_source(cr, grp);
		cairo_pattern_t *fade = cairo_pattern_create_linear(0, yb, 0, yb - 13); cairo_pattern_add_color_stop_rgba(fade, 0, 0, 0, 0, .38); cairo_pattern_add_color_stop_rgba(fade, 1, 0, 0, 0, 0); cairo_mask(cr, fade); cairo_pattern_destroy(fade); cairo_restore(cr); cairo_pattern_destroy(grp); }
	double y = top + 114.5, tw = INFO_PW - 20; double sx = x0 + 10;
	if (n > 1) { char b[64]; snprintf(b, sizeof b, "%d items selected", n); text(cr, b, sx, y + 12, tw, 1, LK_R, LK_G, LK_B); }
	else { char b[96], d[64], sz[32]; text(cr, c->name, sx, y, tw, 1, LK_R, LK_G, LK_B); text(cr, fmt_date(c->taken, d, sizeof d), sx, y + 22, tw, 1, LK_R, LK_G, LK_B);
		if (c->video) { int du = item_duration(c); if (du > 0) snprintf(b, sizeof b, "%s (%02d:%02d:%02d)", fmt_size(c->size, sz, sizeof sz), du / 3600, du / 60 % 60, du % 60); else snprintf(b, sizeof b, "%s", fmt_size(c->size, sz, sizeof sz)); }
		else if (c->w > 0) snprintf(b, sizeof b, "%s (%d x %d)", fmt_size(c->size, sz, sizeof sz), c->w, c->h); else snprintf(b, sizeof b, "%s", fmt_size(c->size, sz, sizeof sz));
		text(cr, b, sx, y + 43, tw, 1, LK_R, LK_G, LK_B); }
	int hn = (hover > H_INFO_RATE && hover <= H_INFO_RATE + 5) ? hover - H_INFO_RATE : 0; star_row(cr, cx - 47, top + 181, n > 1 ? 0 : c->rating, hn, H_INFO_RATE);
	double ly = top + 203; col(cr, 212, 222, 234, 1); cairo_rectangle(cr, x0 + 14, ly, INFO_PW - 28, 1); cairo_fill(cr); col(cr, 251, 252, 254, 1); cairo_rectangle(cr, x0 + 14, ly + 1, INFO_PW - 28, 1); cairo_fill(cr);
	double x = x0 + 14, w = INFO_PW - 28; y = ly + 11;
	double tx = x, ty = y; if (n <= 1 && c->tags) { char *cp = strdup(c->tags); int ti = 0; for (char *s = strtok(cp, ";"); s; s = strtok(NULL, ";"), ti++) { double tw2 = ui_text_width(F, s) + 28; if (tx + tw2 > x + w) { tx = x; ty += 24; }
			rrect(cr, tx + .5, ty + .5, tw2 - 3, 20, 3); col(cr, 226, 234, 247, 1); cairo_fill_preserve(cr); col(cr, 170, 188, 220, 1); cairo_stroke(cr); text(cr, s, tx + 6, ty + 2.5, tw2 - 22, 0, 0, 0, 0);
			text(cr, "x", tx + tw2 - 15, ty + 1.5, 10, 0, hover == H_INFO_TAGDEL + ti ? 200 : 110, hover == H_INFO_TAGDEL + ti ? 30 : 120, hover == H_INFO_TAGDEL + ti ? 30 : 135); hit_add(tx + tw2 - 18, ty, 16, 20, H_INFO_TAGDEL + ti); tx += tw2 + 4; } free(cp); ty += 28; }
	if (ef == EF_TAGS) { rrect(cr, x + .5, ty + .5, w - 1, 21, 2); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, 90, 150, 220, 1); cairo_stroke(cr); text(cr, tag_buf, x + 5, ty + 3, w - 10, 0, 0, 0, 0);
		if ((now_ms() / 530) & 1) { col(cr, 0, 0, 0, 1); cairo_rectangle(cr, x + 5 + ui_text_width(F, tag_buf), ty + 3, 1, 15); cairo_fill(cr); } }
	else { blit(cr, tree_icon(8), x, ty + 1); text(cr, "Add Tags", x + 21, ty, w - 22, 0, 0, 0, 0); }
	hit_add(x, ty, w, 22, H_INFO_TAGS);
	double cy2 = bot - 69; col(cr, 212, 222, 234, 1); cairo_rectangle(cr, x0 + 14, cy2, INFO_PW - 28, 1); cairo_fill(cr); col(cr, 251, 252, 254, 1); cairo_rectangle(cr, x0 + 14, cy2 + 1, INFO_PW - 28, 1); cairo_fill(cr);
	double cy = bot - 46.5;
	if (ef == EF_CAPTION) { rrect(cr, x + .5, cy - 2.5, w - 1, 21, 2); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, 90, 150, 220, 1); cairo_stroke(cr); text(cr, cap_buf, x + 5, cy, w - 10, 0, 0, 0, 0);
		if ((now_ms() / 530) & 1) { col(cr, 0, 0, 0, 1); cairo_rectangle(cr, x + 5 + ui_text_width(F, cap_buf), cy, 1, 15); cairo_fill(cr); } }
	else { const char *cs = n <= 1 && c->caption ? c->caption : "<Add Caption>"; int cw = ui_text_width(F, cs); if (cw > w - 24) cw = (int)(w - 24); double gx = cx - (cw + 22) / 2.0;
		blit(cr, png("png/lib_2761"), gx, cy - 1); text(cr, cs, gx + 22, cy, w - 22, 0, 0, 0, 0); }
	hit_add(x, cy - 3, w, 22, H_INFO_CAP);
}

/* forward declarations for the viewer, the Fix pane and the slide show (below) */
static void viewer_open(int k);
static void viewer_close(void);
static void viewer_draw(cairo_t *cr);
static void viewer_bottom(cairo_t *cr);
static bool viewer_click(int id, double x, double y, bool press);
static bool viewer_key(xkb_keysym_t sym, bool ctrl);
static void viewer_nav(int d);
static void viewer_motion(double x, double y);
static void viewer_wheel(double v);
static void slide_start(void);
static void slide_draw(cairo_t *cr);
static bool slide_key(xkb_keysym_t sym);
static void slide_tick(void);
static void fix_draw(cairo_t *cr);
static bool fix_click(int id, double x, double y, bool press);
static void fix_open(void);

/* ---------- the viewer ---------- */
static void set_fullscreen(bool on);
static struct item *vi;                                   /* the picture being viewed */
static GdkPixbuf *vsrc, *vwork;                           /* the picture (<= 2000 px), and the same with the edits applied */
static cairo_surface_t *vsurf;
static bool vfit = true; static double vzoom = 1, vpx, vpy; static bool vpan; static double vpan_x0, vpan_y0, vpan_px0, vpan_py0;
struct edit { bool autoadj; double lo[3], hi[3]; double bright, contrast, temp, tint, sat; double c0x, c0y, c1x, c1y; bool cropped; bool dirty; };
static struct edit ed;
static int fix_tool;                                      /* 0 none, 1 crop selection, 2 red eye */
static double sel_x0, sel_y0, sel_x1, sel_y1; static bool sel_on, sel_drag;      /* the crop / red-eye rectangle, in picture fractions */
static int crop_prop;                                     /* 0 original, 1 4:3, 2 16:9, 3 square, 4 free */
static const char *prop_names[5] = { "Original", "4 x 3", "16 x 9", "Square", "Free" };
static void ed_reset(void) { memset(&ed, 0, sizeof ed); ed.c1x = ed.c1y = 1; }
static unsigned char clamp8(double v) { return v < 0 ? 0 : v > 255 ? 255 : (unsigned char)(v + .5); }
static GdkPixbuf *edit_apply(GdkPixbuf *src, const struct edit *e) {
	int sw = gdk_pixbuf_get_width(src), sh = gdk_pixbuf_get_height(src);
	int x0 = (int)(e->c0x * sw), y0 = (int)(e->c0y * sh), x1 = (int)(e->c1x * sw + .5), y1 = (int)(e->c1y * sh + .5); if (x1 <= x0 + 1) x1 = x0 + 2; if (y1 <= y0 + 1) y1 = y0 + 2; if (x1 > sw) x1 = sw; if (y1 > sh) y1 = sh;
	GdkPixbuf *sub = gdk_pixbuf_new_subpixbuf(src, x0, y0, x1 - x0, y1 - y0), *dst = gdk_pixbuf_copy(sub); g_object_unref(sub); if (!dst) return NULL;
	int w = gdk_pixbuf_get_width(dst), h = gdk_pixbuf_get_height(dst), ch = gdk_pixbuf_get_n_channels(dst), rs = gdk_pixbuf_get_rowstride(dst); guchar *px = gdk_pixbuf_get_pixels(dst);
	unsigned char lut[3][256];
	for (int c = 0; c < 3; c++) for (int v = 0; v < 256; v++) {
		double f = v; if (e->autoadj) f = (f - e->lo[c]) * 255.0 / fmax(1, e->hi[c] - e->lo[c]);
		f += e->bright * 100; f = (f - 128) * (1 + e->contrast) + 128;
		if (c == 0) f += e->temp * 40; if (c == 2) f -= e->temp * 40; if (c == 1) f -= e->tint * 30;
		lut[c][v] = clamp8(f);
	}
	for (int y = 0; y < h; y++) { guchar *p = px + (size_t)y * rs; for (int x = 0; x < w; x++, p += ch) {
		double r = lut[0][p[0]], g = lut[1][p[1]], b = lut[2][p[2]];
		if (e->sat != 0) { double gr = .3 * r + .59 * g + .11 * b, k = 1 + e->sat; r = gr + (r - gr) * k; g = gr + (g - gr) * k; b = gr + (b - gr) * k; }
		p[0] = clamp8(r); p[1] = clamp8(g); p[2] = clamp8(b); } }
	return dst;
}
static void edit_auto_levels(GdkPixbuf *src, struct edit *e) {                          /* stretch each channel between its 0.5% and 99.5% points */
	int w = gdk_pixbuf_get_width(src), h = gdk_pixbuf_get_height(src), ch = gdk_pixbuf_get_n_channels(src), rs = gdk_pixbuf_get_rowstride(src); const guchar *px = gdk_pixbuf_read_pixels(src);
	for (int c = 0; c < 3; c++) { long hist[256] = { 0 }; for (int y = 0; y < h; y += 2) for (int x = 0; x < w; x += 2) hist[px[(size_t)y * rs + x * ch + c]]++;
		long tot = 0; for (int v = 0; v < 256; v++) tot += hist[v]; long a = 0; int lo = 0, hi = 255; for (int v = 0; v < 256; v++) { a += hist[v]; if (a > tot * 0.005) { lo = v; break; } }
		a = 0; for (int v = 255; v >= 0; v--) { a += hist[v]; if (a > tot * 0.005) { hi = v; break; } } e->lo[c] = lo; e->hi[c] = hi; }
	e->autoadj = true;
}
static void viewer_refresh(void) {                                                           /* redo the edited copy and its surface */
	if (!vsrc) return; if (vwork) g_object_unref(vwork); if (vsurf) cairo_surface_destroy(vsurf);
	vwork = edit_apply(vsrc, &ed); vsurf = vwork ? pb_surface(vwork) : NULL; dirty = true;
}
static void set_win_title(const char *name);
static void viewer_unload(void) { if (vsrc) g_object_unref(vsrc); if (vwork) g_object_unref(vwork); if (vsurf) cairo_surface_destroy(vsurf); vsrc = vwork = NULL; vsurf = NULL; }
static bool viewer_load(struct item *i) {
	viewer_unload(); ed_reset(); fix_tool = 0; sel_on = false; vfit = true; vpx = vpy = 0;
	GdkPixbuf *p = gdk_pixbuf_new_from_file_at_scale(i->path, 2000, 2000, TRUE, NULL); if (!p) return false;
	vsrc = gdk_pixbuf_apply_embedded_orientation(p); g_object_unref(p); if (!vsrc) return false;
	if (gdk_pixbuf_get_has_alpha(vsrc)) { GdkPixbuf *n = gdk_pixbuf_composite_color_simple(vsrc, gdk_pixbuf_get_width(vsrc), gdk_pixbuf_get_height(vsrc), GDK_INTERP_NEAREST, 255, 64, 0xffffffff, 0xffffffff); g_object_unref(vsrc); vsrc = n; }
	vi = i; set_win_title(i->name); viewer_refresh(); return true;
}
static char *orig_path(const struct item *i, char *out, size_t n) { char d[900]; db_path(d, sizeof d); char *h = g_compute_checksum_for_string(G_CHECKSUM_SHA1, i->path, -1); snprintf(out, n, "%s/originals/%s", d, h); g_free(h); return out; }
static void viewer_save(void) {                                                               /* write the edits to the file, keeping the original for Revert */
	if (!vi || !ed.dirty) return; struct stat st; if (stat(vi->path, &st) != 0) return;
	char op[1100]; orig_path(vi, op, sizeof op); if (access(op, F_OK) != 0) { char d[1100]; snprintf(d, sizeof d, "%s", op); *strrchr(d, '/') = 0; mkdir_p(d);
		GFile *a = g_file_new_for_path(vi->path), *b = g_file_new_for_path(op); g_file_copy(a, b, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, NULL); g_object_unref(a); g_object_unref(b); }
	GdkPixbuf *full = gdk_pixbuf_new_from_file(vi->path, NULL); if (!full) return; GdkPixbuf *o = gdk_pixbuf_apply_embedded_orientation(full); g_object_unref(full); if (!o) return;
	GdkPixbuf *r = edit_apply(o, &ed); g_object_unref(o); if (!r) return;
	const char *e = strrchr(vi->name, '.'); bool png_ = e && !strcasecmp(e, ".png"); char tmp[2100]; snprintf(tmp, sizeof tmp, "%s.fix-tmp", vi->path);
	bool ok = png_ ? gdk_pixbuf_save(r, tmp, "png", NULL, NULL) : gdk_pixbuf_save(r, tmp, "jpeg", NULL, "quality", "95", NULL);
	if (ok && rename(tmp, vi->path) == 0) { struct utimbuf { time_t a, m; } ub = { vi->taken, vi->taken }; (void)ub; struct timespec ts[2] = { { vi->taken, 0 }, { vi->taken, 0 } }; utimensat(AT_FDCWD, vi->path, ts, 0);
		if (stat(vi->path, &st) == 0) { vi->size = st.st_size; vi->mtime = st.st_mtime; } vi->w = gdk_pixbuf_get_width(r); vi->h = gdk_pixbuf_get_height(r); thumb_forget(vi); ed.dirty = false; toast("Your changes were saved. The original is kept: use Revert to get it back."); }
	else { unlink(tmp); toast("The picture could not be saved."); }
	g_object_unref(r);
}
static void viewer_revert(void) {
	if (!vi) return; char op[1100]; orig_path(vi, op, sizeof op); if (access(op, F_OK) != 0) { ed_reset(); viewer_refresh(); toast("This picture has no saved changes."); return; }
	GFile *a = g_file_new_for_path(op), *b = g_file_new_for_path(vi->path); g_file_copy(a, b, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, NULL); g_object_unref(a); g_object_unref(b); unlink(op);
	struct timespec ts[2] = { { vi->taken, 0 }, { vi->taken, 0 } }; utimensat(AT_FDCWD, vi->path, ts, 0); thumb_forget(vi); viewer_load(vi); toast("The original picture was restored.");
}
static void viewer_open(int k) {
	if (k < 0 || k >= n_order) return; struct item *i = it[order[k]];
	if (i->video) { char *argv[] = { "wayhorn-wmp", i->path, NULL }; GError *e = NULL; if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, &e)) { char *a2[] = { "xdg-open", i->path, NULL }; spawn_cmd(a2, "Could not play the video."); if (e) g_error_free(e); } return; }
	cursor = anchor = k; sel_clear(); i->sel = true;
	if (!viewer_load(i)) { toast("This picture can't be opened."); return; }
	mode = M_VIEWER; fix_on = false; bar_slider_open = false; dirty = true;
}
static void viewer_close(void) { viewer_save(); viewer_unload(); vi = NULL; set_win_title(NULL); mode = M_GALLERY; fix_on = false; bar_slider_open = false; if (cursor >= 0 && cursor < n_order) { sel_clear(); it[order[cursor]]->sel = true; } dirty = true; }
static void viewer_nav(int d) {
	int k = cursor + d; while (k >= 0 && k < n_order && it[order[k]]->video) k += d; if (k < 0 || k >= n_order) return;
	viewer_save(); cursor = anchor = k; sel_clear(); it[order[k]]->sel = true; if (!viewer_load(it[order[k]])) toast("This picture can't be opened."); dirty = true;
}
static void view_geom(double *x, double *y, double *w, double *h, double *sc) {                    /* where the picture sits (screen coordinates) */
	double ax = 0, ay = BAND_H, aw = W - right_w(), ah = H - BB_H - BAND_H; double iw = vwork ? gdk_pixbuf_get_width(vwork) : 1, ih = vwork ? gdk_pixbuf_get_height(vwork) : 1;
	double fit = fmin((aw - 40) / iw, (ah - 40) / ih); if (fit > 1) fit = fmax(1, fmin(fit, 1)); double s = vfit ? fit : vzoom;
	*sc = s; *w = iw * s; *h = ih * s; *x = ax + (aw - *w) / 2 + (vfit ? 0 : vpx); *y = ay + (ah - *h) / 2 + (vfit ? 0 : vpy);
}
static void draw_sliderbtn(cairo_t *cr, double x, double y, double w, double v, int id, const char *label) {   /* a Fix pane slider: v in -1..1 */
	text(cr, label, x, y, w, 0, 0, 0, 0); double ty = y + 22; col(cr, 150, 160, 178, 1); cairo_rectangle(cr, x, ty, w, 3); cairo_fill(cr); col(cr, 255, 255, 255, .8); cairo_rectangle(cr, x, ty + 3, w, 1); cairo_fill(cr);
	double kx = x + (v + 1) / 2 * w; cairo_move_to(cr, kx - 5, ty - 5); cairo_line_to(cr, kx + 5, ty - 5); cairo_line_to(cr, kx + 5, ty + 2); cairo_line_to(cr, kx, ty + 8); cairo_line_to(cr, kx - 5, ty + 2); cairo_close_path(cr);
	col(cr, 245, 248, 252, 1); cairo_fill_preserve(cr); col(cr, 70, 105, 175, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); hit_add(x - 6, ty - 8, w + 12, 20, id);
}
static void aero_btn(cairo_t *cr, double x, double y, double w, double h, const char *label, int id, bool en) {
	ui_button_frame(cr, x, y, w, h, ui_button_state(en, hover == id, pressed == id, false)); int c = en ? 0 : 130; ui_text(cr, F, label, x, y + (h - 16) / 2, w, 1, c / 255., c / 255., c / 255., 1, false); if (en) hit_add(x, y, w, h, id);
}
enum { F_AUTO = 300, F_BRIGHT, F_CONTRAST, F_TEMP, F_TINT, F_SAT, F_CROP_APPLY, F_REVERT, F_BACK, F_REDEYE, F_CROPTOOL, F_PROP, F_RESET };
static void fix_draw(cairo_t *cr) {
	double x0 = W - INFO_W, top = BAND_H, bot = H - BB_H; col(cr, 247, 249, 252, 1); cairo_rectangle(cr, x0, top, INFO_W, bot - top); cairo_fill(cr); col(cr, 176, 184, 198, 1); cairo_rectangle(cr, x0, top, 1, bot - top); cairo_fill(cr); hit_add(x0, top, INFO_W, bot - top, H_PANE);
	double x = x0 + 14, w = INFO_W - 28, y = top + 12; textb(cr, "Fix", x, y, w, 0, 0, 51, 153); y += 28;
	aero_btn(cr, x, y, w, 26, "Auto Adjust", F_AUTO, true); y += 38;
	textb(cr, "Adjust Exposure", x, y, w, 0, 0, 0, 0); y += 22; draw_sliderbtn(cr, x, y, w, ed.bright, F_BRIGHT, "Brightness"); y += 42; draw_sliderbtn(cr, x, y, w, ed.contrast, F_CONTRAST, "Contrast"); y += 48;
	textb(cr, "Adjust Color", x, y, w, 0, 0, 0, 0); y += 22; draw_sliderbtn(cr, x, y, w, ed.temp, F_TEMP, "Color temperature"); y += 42; draw_sliderbtn(cr, x, y, w, ed.tint, F_TINT, "Tint"); y += 42; draw_sliderbtn(cr, x, y, w, ed.sat, F_SAT, "Saturation"); y += 48;
	textb(cr, "Crop Picture", x, y, w, 0, 0, 0, 0); y += 22; text(cr, "Proportion:", x, y + 3, 70, 0, 0, 0, 0); aero_btn(cr, x + 74, y, w - 74, 22, prop_names[crop_prop], F_PROP, true); y += 30;
	aero_btn(cr, x, y, (w - 6) / 2, 24, fix_tool == 1 ? "Drawing..." : "Select", F_CROPTOOL, true); aero_btn(cr, x + (w + 6) / 2, y, (w - 6) / 2, 24, "Apply", F_CROP_APPLY, sel_on && fix_tool == 1); y += 36;
	textb(cr, "Fix Red Eye", x, y, w, 0, 0, 0, 0); y += 20; aero_btn(cr, x, y, w, 24, fix_tool == 2 ? "Drag around the eye..." : "Fix red eye", F_REDEYE, true); y += 40;
	aero_btn(cr, x, y, (w - 6) / 2, 24, "Revert", F_REVERT, true); aero_btn(cr, x + (w + 6) / 2, y, (w - 6) / 2, 24, "Back to Gallery", F_BACK, true);
}
static void fix_open(void) { if (mode != M_VIEWER) { struct item *c = cur_item(); if (!c || c->video) return; viewer_open(cursor); if (mode != M_VIEWER) return; } fix_on = !fix_on; if (fix_on) info_on = false; fix_tool = 0; sel_on = false; dirty = true; }
static void apply_slider(int id, double fx) {
	double v = fmax(-1, fmin(1, fx * 2 - 1)); if (fabs(v) < 0.04) v = 0;
	switch (id) { case F_BRIGHT: ed.bright = v; break; case F_CONTRAST: ed.contrast = v; break; case F_TEMP: ed.temp = v; break; case F_TINT: ed.tint = v; break; case F_SAT: ed.sat = v; break; }
	ed.dirty = true; viewer_refresh();
}
static int drag_slider; static double drag_x0, drag_w;
static void redeye_fix(void) {
	if (!vsrc) return; int sw = gdk_pixbuf_get_width(vsrc), sh = gdk_pixbuf_get_height(vsrc), ch = gdk_pixbuf_get_n_channels(vsrc), rs = gdk_pixbuf_get_rowstride(vsrc); guchar *px = gdk_pixbuf_get_pixels(vsrc);
	double a = fmin(sel_x0, sel_x1), b = fmax(sel_x0, sel_x1), c = fmin(sel_y0, sel_y1), d = fmax(sel_y0, sel_y1);
	/* the selection is in the cropped, edited picture's fractions: map back to the source */
	double cw = ed.c1x - ed.c0x, chh = ed.c1y - ed.c0y; a = ed.c0x + a * cw; b = ed.c0x + b * cw; c = ed.c0y + c * chh; d = ed.c0y + d * chh;
	for (int y = (int)(c * sh); y < (int)(d * sh) && y < sh; y++) for (int x = (int)(a * sw); x < (int)(b * sw) && x < sw; x++) { guchar *p = px + (size_t)y * rs + x * ch; int g = p[1], bl = p[2], m = g > bl ? g : bl;
		if (p[0] > m * 1.4 + 20) { int avg = (g + bl) / 2; p[0] = (guchar)(avg * 0.9); } }
	ed.dirty = true; viewer_refresh();
}
static bool fix_click(int id, double x, double y, bool press) {
	(void)y;
	if (!press) { drag_slider = 0; return false; }
	switch (id) {
	case F_AUTO: if (vsrc) { GdkPixbuf *cur = vsrc; edit_auto_levels(cur, &ed); ed.dirty = true; viewer_refresh(); } return true;
	case F_BRIGHT: case F_CONTRAST: case F_TEMP: case F_TINT: case F_SAT: { double x0 = W - INFO_W + 14, w = INFO_W - 28; drag_slider = id; drag_x0 = x0; drag_w = w; apply_slider(id, (x - x0) / w); return true; }
	case F_PROP: crop_prop = (crop_prop + 1) % 5; sel_on = false; dirty = true; return true;
	case F_CROPTOOL: fix_tool = fix_tool == 1 ? 0 : 1; sel_on = false; dirty = true; return true;
	case F_REDEYE: fix_tool = fix_tool == 2 ? 0 : 2; sel_on = false; dirty = true; return true;
	case F_CROP_APPLY: if (sel_on && fix_tool == 1) { double a = fmin(sel_x0, sel_x1), b = fmax(sel_x0, sel_x1), c = fmin(sel_y0, sel_y1), d = fmax(sel_y0, sel_y1), cw = ed.c1x - ed.c0x, chh = ed.c1y - ed.c0y;
			ed.c1x = ed.c0x + b * cw; ed.c1y = ed.c0y + d * chh; ed.c0x += a * cw; ed.c0y += c * chh; ed.cropped = true; ed.dirty = true; sel_on = false; fix_tool = 0; viewer_refresh(); } return true;
	case F_REVERT: viewer_revert(); return true;
	case F_BACK: viewer_close(); return true;
	}
	return false;
}
static void viewer_draw(cairo_t *cr) {
	double aw = W - right_w(), ah = H - BB_H - BAND_H; cairo_pattern_t *g = cairo_pattern_create_linear(0, BAND_H, 0, BAND_H + ah);
	cairo_pattern_add_color_stop_rgb(g, 0, 252 / 255., 253 / 255., 255 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 226 / 255., 235 / 255., 248 / 255.); cairo_set_source(cr, g); cairo_rectangle(cr, 0, BAND_H, aw, ah); cairo_fill(cr); cairo_pattern_destroy(g);
	if (!vsurf) return; double x, y, w, h, sc; view_geom(&x, &y, &w, &h, &sc); int iw = cairo_image_surface_get_width(vsurf), ih = cairo_image_surface_get_height(vsurf);
	cairo_save(cr); cairo_rectangle(cr, 0, BAND_H, aw, ah); cairo_clip(cr);
	for (int k = 4; k >= 1; k--) { cairo_rectangle(cr, x - 2 + k, y - 2 + k + 1, w + 4, h + 4); col(cr, 0, 0, 0, 0.05); cairo_fill(cr); }
	cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, sc, sc); cairo_set_source_surface(cr, vsurf, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), sc < 1 ? CAIRO_FILTER_BEST : sc > 2 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_GOOD); cairo_paint(cr); cairo_restore(cr);
	(void)iw; (void)ih;
	if (sel_on) { double a = x + fmin(sel_x0, sel_x1) * w, b = x + fmax(sel_x0, sel_x1) * w, c = y + fmin(sel_y0, sel_y1) * h, d = y + fmax(sel_y0, sel_y1) * h;
		col(cr, 0, 0, 0, fix_tool == 1 ? .45 : 0); cairo_rectangle(cr, x, y, w, c - y); cairo_rectangle(cr, x, d, w, y + h - d); cairo_rectangle(cr, x, c, a - x, d - c); cairo_rectangle(cr, b, c, x + w - b, d - c); cairo_fill(cr);
		col(cr, fix_tool == 2 ? 255 : 255, fix_tool == 2 ? 60 : 255, fix_tool == 2 ? 60 : 255, 1); cairo_set_line_width(cr, 1.5); cairo_rectangle(cr, a, c, b - a, d - c); cairo_stroke(cr); }
	cairo_restore(cr);
	char b[200]; snprintf(b, sizeof b, "%s", vi ? vi->name : ""); (void)b;
}
static void viewer_bottom(cairo_t *cr) { (void)cr; }
static bool viewer_click(int id, double x, double y, bool press) {
	if (fix_on && id >= F_AUTO && id <= F_RESET) return fix_click(id, x, y, press);
	if (!press) { vpan = false; sel_drag = false; return false; }
	if (id == H_B_FIT) { vfit = !vfit; if (!vfit) { vzoom = 1; vpx = vpy = 0; } dirty = true; return true; }
	if (fix_on && fix_tool && (id == H_NONE || id == 0)) {
		double ix, iy, iw, ih, sc; view_geom(&ix, &iy, &iw, &ih, &sc); if (x >= ix && x < ix + iw && y >= iy && y < iy + ih) { sel_x0 = sel_x1 = (x - ix) / iw; sel_y0 = sel_y1 = (y - iy) / ih; sel_on = true; sel_drag = true; return true; } }
	if (!vfit || (vwork && gdk_pixbuf_get_width(vwork) * vzoom > W)) { vpan = true; vpan_x0 = x; vpan_y0 = y; vpan_px0 = vpx; vpan_py0 = vpy; return false; }
	return false;
}
static void viewer_motion(double x, double y) {
	if (vpan && !vfit) { vpx = vpan_px0 + x - vpan_x0; vpy = vpan_py0 + y - vpan_y0; dirty = true; }
	if (sel_drag) { double ix, iy, iw, ih, sc; view_geom(&ix, &iy, &iw, &ih, &sc);
		sel_x1 = fmin(1, fmax(0, (x - ix) / iw)); sel_y1 = fmin(1, fmax(0, (y - iy) / ih));
		if (fix_tool == 1 && crop_prop != 4) { double ar = crop_prop == 0 ? iw / ih : crop_prop == 1 ? 4. / 3 : crop_prop == 2 ? 16. / 9 : 1; double dx = (sel_x1 - sel_x0) * iw, dy = (sel_y1 - sel_y0) * ih; double sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
			if (fabs(dx) / ar > fabs(dy)) dy = sy * fabs(dx) / ar; else dx = sx * fabs(dy) * ar; sel_x1 = fmin(1, fmax(0, sel_x0 + dx / iw)); sel_y1 = fmin(1, fmax(0, sel_y0 + dy / ih)); }
		dirty = true; }
	if (drag_slider) apply_slider(drag_slider, (x - drag_x0) / drag_w);
}
static void viewer_release(void) { if (sel_drag && fix_tool == 2 && sel_on && fabs(sel_x1 - sel_x0) > .005) { redeye_fix(); sel_on = false; fix_tool = 0; } sel_drag = false; vpan = false; drag_slider = 0; }
static void viewer_wheel(double v) {
	if (!vwork) return; double x, y, w, h, sc; view_geom(&x, &y, &w, &h, &sc); double ns = sc * (v < 0 ? 1.15 : 1 / 1.15); if (ns < 0.05) ns = 0.05; if (ns > 8) ns = 8; vfit = false; vzoom = ns; dirty = true;
}
static bool viewer_key(xkb_keysym_t sym, bool ctrl) {
	(void)ctrl;
	switch (sym) {
	case XKB_KEY_Escape: if (fix_tool) { fix_tool = 0; sel_on = false; dirty = true; } else viewer_close(); return true;
	case XKB_KEY_BackSpace: viewer_close(); return true;
	case XKB_KEY_Left: case XKB_KEY_Page_Up: viewer_nav(-1); return true;
	case XKB_KEY_Right: case XKB_KEY_Page_Down: case XKB_KEY_space: viewer_nav(1); return true;
	case XKB_KEY_plus: case XKB_KEY_equal: case XKB_KEY_KP_Add: viewer_wheel(-1); return true;
	case XKB_KEY_minus: case XKB_KEY_KP_Subtract: viewer_wheel(1); return true;
	case XKB_KEY_0: case XKB_KEY_KP_0: vfit = true; dirty = true; return true;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: viewer_close(); return true;
	}
	return false;
}

/* ---------- the slide show: full screen, themes, speed, shuffle and loop ---------- */
enum { SLT_CLASSIC, SLT_PANZOOM, SLT_FADE, SLT_MOSAIC, SLT_BW, SLT_SEPIA };
static const char *sl_theme_names[] = { "Classic", "Pan and Zoom", "Fade", "Mosaic", "Black and White", "Sepia" };
static const char *sl_speed_names[] = { "Slow", "Medium", "Fast" };
enum { MI_SLT0 = 100, MI_SLS0 = 110, MI_SLSHUF = 120, MI_SLLOOP, MI_SLPLAY, MI_SLNEXT, MI_SLPREV, MI_SLEXIT };
enum { H_SL = 80 /* +0 prev, +1 play, +2 next, +3 themes, +4 speed, +5 shuffle, +6 loop, +7 exit */ };
struct sl_mo { double z0, z1, dx, dy; };                                     /* the slow zoom / pan of one picture */
static int sl_pos = -1, sl_prev = -1; static uint64_t sl_start, sl_fade; static bool sl_paused; static uint64_t sl_ui_until;
static cairo_surface_t *sl_cur, *sl_old; static double sl_cur_w, sl_cur_h, sl_old_w, sl_old_h; static struct sl_mo sl_cur_m, sl_old_m;
static int sl_hist[256], sl_nhist, sl_shown;
static int sl_ms(void) { static const int v[] = { 8000, 5000, 3000 }; return v[ss.speed]; }
static int sl_trans_ms(void) { return ss.theme == SLT_FADE ? 1500 : ss.theme == SLT_MOSAIC ? 1400 : 900; }
static void sl_tone(cairo_surface_t *s, bool sepia) {                          /* Black and White / Sepia: recolour once, when the picture is loaded */
	cairo_surface_flush(s); int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), st = cairo_image_surface_get_stride(s) / 4; uint32_t *d = (uint32_t *)cairo_image_surface_get_data(s);
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { uint32_t v = d[y * st + x]; double r = (v >> 16) & 255, g = (v >> 8) & 255, b = v & 255, a = (v >> 24) & 255, l = .299 * r + .587 * g + .114 * b;
		double nr = l, ng = l, nb = l; if (sepia) { nr = fmin(a, l * 1.07 + 6 * a / 255); ng = l * .86; nb = l * .62; }
		d[y * st + x] = ((uint32_t)a << 24) | ((uint32_t)fmin(nr, a) << 16) | ((uint32_t)fmin(ng, a) << 8) | (uint32_t)fmin(nb, a); }
	cairo_surface_mark_dirty(s);
}
static void sl_new_motion(struct sl_mo *m) {                                      /* Pan and Zoom (and the toned themes): a random slow drift */
	bool in = g_random_int_range(0, 2) == 0; if (ss.theme == SLT_PANZOOM) { m->z0 = in ? 1.0 : 1.14; m->z1 = in ? 1.14 : 1.0; m->dx = (g_random_double() - .5) * .06; m->dy = (g_random_double() - .5) * .06; }
	else if (ss.theme == SLT_BW || ss.theme == SLT_SEPIA) { m->z0 = 1.0; m->z1 = 1.07; m->dx = m->dy = 0; } else { m->z0 = m->z1 = 1.0; m->dx = m->dy = 0; }
}
static bool sl_load(int k) {
	if (k < 0 || k >= n_order || it[order[k]]->video) return false;
	GdkPixbuf *p = gdk_pixbuf_new_from_file_at_scale(it[order[k]]->path, 2400, 1600, TRUE, NULL); if (!p) return false; GdkPixbuf *o = gdk_pixbuf_apply_embedded_orientation(p); g_object_unref(p); if (!o) return false;
	if (sl_old) cairo_surface_destroy(sl_old); sl_old = sl_cur; sl_old_w = sl_cur_w; sl_old_h = sl_cur_h; sl_old_m = sl_cur_m; sl_old_m.z0 = sl_old_m.z1; sl_old_m.dx = sl_old_m.dy = 0;
	sl_cur = pb_surface(o); sl_cur_w = gdk_pixbuf_get_width(o); sl_cur_h = gdk_pixbuf_get_height(o); g_object_unref(o);
	if (ss.theme == SLT_BW || ss.theme == SLT_SEPIA) sl_tone(sl_cur, ss.theme == SLT_SEPIA); sl_new_motion(&sl_cur_m);
	sl_prev = sl_pos; sl_pos = k; sl_start = now_ms(); sl_fade = now_ms(); return true;
}
static void slide_start(void) {
	if (n_order == 0) return; int k = cursor >= 0 && !it[order[cursor]]->video ? cursor : 0; while (k < n_order && it[order[k]]->video) k++; if (k >= n_order) { toast("There are no pictures to show."); return; }
	if (mode == M_VIEWER) viewer_save(); sl_cur = sl_old = NULL; sl_paused = false; sl_nhist = 0; sl_shown = 1; sl_pos = -1; if (!sl_load(k)) return; sl_old = NULL; mode = M_SLIDE; set_fullscreen(true); sl_ui_until = now_ms() + 3000; dirty = true;
}
static void slide_stop(void); static void draw_toast_prompt(cairo_t *cr);
static void slide_step(int d) {
	if (ss.shuffle) {
		if (d < 0) { if (sl_nhist > 0) { int k = sl_hist[--sl_nhist]; if (sl_load(k)) cursor = k; } return; }
		int np = 0; for (int k = 0; k < n_order; k++) if (!it[order[k]]->video) np++;
		if (!ss.loop && sl_shown >= np) { slide_stop(); return; }
		for (int tries = 0; tries < 30 && np > 0; tries++) { int k = g_random_int_range(0, n_order); if (it[order[k]]->video || (k == sl_pos && np > 1)) continue;
			if (sl_load(k)) { if (sl_nhist < 256) sl_hist[sl_nhist++] = sl_prev; cursor = k; sl_shown++; return; } }
		return; }
	int k = sl_pos + d, tries = 0;
	while (tries++ < n_order) { if (k >= n_order) { if (!ss.loop) { slide_stop(); return; } k = 0; } if (k < 0) { if (!ss.loop) return; k = n_order - 1; }
		if (!it[order[k]]->video && sl_load(k)) { cursor = k; return; } k += d; }
}
static void slide_stop(void) { mode = M_GALLERY; set_fullscreen(false); if (sl_cur) cairo_surface_destroy(sl_cur); if (sl_old) cairo_surface_destroy(sl_old); sl_cur = sl_old = NULL; pm.open = false; if (cursor >= 0 && cursor < n_order) { sel_clear(); it[order[cursor]]->sel = true; } dirty = true; }
static void slide_tick(void) { if (mode != M_SLIDE) return; uint64_t t = now_ms(); if (!sl_paused && !pm.open && t - sl_start > (uint64_t)sl_ms()) slide_step(1); dirty = true; }
static void slide_toggle_pause(void) { sl_paused = !sl_paused; if (!sl_paused) sl_start = now_ms(); sl_ui_until = now_ms() + 2000; }
static bool slide_key(xkb_keysym_t sym) {
	switch (sym) { case XKB_KEY_Escape: case XKB_KEY_BackSpace: slide_stop(); return true; case XKB_KEY_space: slide_toggle_pause(); return true;
	case XKB_KEY_Left: case XKB_KEY_Up: slide_step(-1); return true; case XKB_KEY_Right: case XKB_KEY_Down: case XKB_KEY_Page_Down: slide_step(1); return true;
	case XKB_KEY_s: case XKB_KEY_S: ss.shuffle = !ss.shuffle; ss_save(); sl_ui_until = now_ms() + 2000; return true;
	case XKB_KEY_l: case XKB_KEY_L: ss.loop = !ss.loop; ss_save(); sl_ui_until = now_ms() + 2000; return true;
	case XKB_KEY_t: case XKB_KEY_T: ss.theme = (ss.theme + 1) % 6; ss_save(); { char b[80]; snprintf(b, sizeof b, "Theme: %s", sl_theme_names[ss.theme]); toast(b); } return true;
	case XKB_KEY_plus: case XKB_KEY_equal: case XKB_KEY_KP_Add: if (ss.speed < 2) ss.speed++; ss_save(); { char b[80]; snprintf(b, sizeof b, "Speed: %s", sl_speed_names[ss.speed]); toast(b); } return true;
	case XKB_KEY_minus: case XKB_KEY_KP_Subtract: if (ss.speed > 0) ss.speed--; ss_save(); { char b[80]; snprintf(b, sizeof b, "Speed: %s", sl_speed_names[ss.speed]); toast(b); } return true; }
	return false;
}
static void slide_img_clip(cairo_t *cr, cairo_surface_t *s, double iw, double ih, double alpha, const struct sl_mo *m, double t) {
	if (!s) return; double zz = m->z0 + (m->z1 - m->z0) * t, sc = fmin(W / iw, H / ih) * zz; cairo_save(cr); cairo_translate(cr, W / 2.0 + m->dx * W * (t - .5), H / 2.0 + m->dy * H * (t - .5)); cairo_scale(cr, sc, sc); cairo_set_source_surface(cr, s, -iw / 2, -ih / 2);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_NONE); cairo_paint_with_alpha(cr, alpha); cairo_restore(cr);
}
static void slide_bar(cairo_t *cr) {
	const char *lab[8] = { NULL, NULL, NULL, "Themes", "Speed", "Shuffle", "Loop", "Exit" }; double wd[8] = { 34, 34, 34, 74, 64, 70, 54, 50 }, gap = 6, tot = 28; for (int k = 0; k < 8; k++) tot += wd[k] + gap + (k == 2 ? 10 : 0);
	double ph = 40, pl = W / 2 - tot / 2, pt = H - 80, x = pl + 14; draw_pill(cr, pl, pt, tot, ph);
	for (int k = 0; k < 8; k++) { double bx = x, by = pt + 5, bh = ph - 10; bool on = (k == 5 && ss.shuffle) || (k == 6 && ss.loop), hot = hover == H_SL + k;
		if (on || hot) { rrect(cr, bx, by, wd[k], bh, 5); if (on) col(cr, 70, 130, 220, hot ? .85 : .65); else col(cr, 255, 255, 255, .22); cairo_fill(cr); }
		hit_add(bx, by, wd[k], bh, H_SL + k); cairo_set_source_rgb(cr, 1, 1, 1); double cx = bx + wd[k] / 2, cy = by + bh / 2;
		if (k == 0) { cairo_rectangle(cr, cx - 7, cy - 6, 2.5, 12); cairo_move_to(cr, cx + 6, cy - 6); cairo_line_to(cr, cx - 3, cy); cairo_line_to(cr, cx + 6, cy + 6); cairo_close_path(cr); cairo_fill(cr); }
		else if (k == 2) { cairo_rectangle(cr, cx + 4.5, cy - 6, 2.5, 12); cairo_move_to(cr, cx - 6, cy - 6); cairo_line_to(cr, cx + 3, cy); cairo_line_to(cr, cx - 6, cy + 6); cairo_close_path(cr); cairo_fill(cr); }
		else if (k == 1) { if (sl_paused) { cairo_move_to(cr, cx - 5, cy - 7); cairo_rel_line_to(cr, 0, 14); cairo_rel_line_to(cr, 12, -7); cairo_close_path(cr); cairo_fill(cr); } else { cairo_rectangle(cr, cx - 5, cy - 7, 4, 14); cairo_rectangle(cr, cx + 2, cy - 7, 4, 14); cairo_fill(cr); } }
		else text(cr, lab[k], bx + 8, cy - 8, wd[k] - 12, 0, 255, 255, 255);
		x += wd[k] + gap + (k == 2 ? 10 : 0); }
}
static void slide_draw(cairo_t *cr) {
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr); uint64_t t = now_ms(); int tm = sl_trans_ms(); double f = fmin(1, (double)(t - sl_fade) / tm), z = fmin(1, (double)(t - sl_start) / (sl_ms() + tm));
	switch (ss.theme) {
	case SLT_FADE:                                                              /* out through black, then in */
		if (sl_old && f < .5) slide_img_clip(cr, sl_old, sl_old_w, sl_old_h, 1 - f * 2, &sl_old_m, 1); else if (f >= .5 || !sl_old) slide_img_clip(cr, sl_cur, sl_cur_w, sl_cur_h, sl_old ? f * 2 - 1 : 1, &sl_cur_m, z); break;
	case SLT_MOSAIC:                                                            /* the new picture appears tile by tile */
		if (sl_old && f < 1) { slide_img_clip(cr, sl_old, sl_old_w, sl_old_h, 1, &sl_old_m, 1); int cols = 14, rows = (int)ceil(cols * (double)H / W); double tw = (double)W / cols, th = (double)H / rows;
			for (int r = 0; r < rows; r++) for (int c = 0; c < cols; c++) { uint32_t hsh = (uint32_t)(r * cols + c) * 2654435761u; double thr = ((hsh >> 12) & 1023) / 1023.0 * .75, a = fmin(1, fmax(0, (f - thr) / .25)); if (a <= 0) continue;
				cairo_save(cr); cairo_rectangle(cr, floor(c * tw), floor(r * th), ceil(tw) + 1, ceil(th) + 1); cairo_clip(cr); slide_img_clip(cr, sl_cur, sl_cur_w, sl_cur_h, a, &sl_cur_m, z); cairo_restore(cr); } }
		else slide_img_clip(cr, sl_cur, sl_cur_w, sl_cur_h, 1, &sl_cur_m, z); break;
	default:                                                                    /* Classic, Pan and Zoom, Black and White, Sepia: cross-fade */
		if (sl_old && f < 1) slide_img_clip(cr, sl_old, sl_old_w, sl_old_h, 1 - f, &sl_old_m, 1); slide_img_clip(cr, sl_cur, sl_cur_w, sl_cur_h, f, &sl_cur_m, z); }
	if (t < sl_ui_until || sl_paused || pm.open) slide_bar(cr);
	draw_toast_prompt(cr); draw_pm(cr);
}
static void slide_menu(bool from_bar, int which, double x) {                      /* right click: everything; the bar's Themes / Speed: just that list */
	pm_begin();
	if (!from_bar) { pm_item(sl_paused ? "Play" : "Pause", MI_SLPLAY, true); pm_item("Next", MI_SLNEXT, true); pm_item("Previous", MI_SLPREV, true); pm_sep(); pm_opt("Shuffle", MI_SLSHUF, false, ss.shuffle); pm_opt("Loop", MI_SLLOOP, false, ss.loop); pm_sep(); }
	if (!from_bar || which == 0) { if (!from_bar) pm_item("Theme", 0, false); for (int k = 0; k < 6; k++) pm_opt(sl_theme_names[k], MI_SLT0 + k, true, ss.theme == k); }
	if (!from_bar) pm_sep();
	if (!from_bar || which == 1) { if (!from_bar) pm_item("Speed", 0, false); for (int k = 0; k < 3; k++) pm_opt(sl_speed_names[k], MI_SLS0 + k, true, ss.speed == k); }
	if (!from_bar) { pm_sep(); pm_item("Exit", MI_SLEXIT, true); }
	pm_show(x, from_bar ? H - 90 : py); if (from_bar) { double h = 6; for (int i = 0; i < pm.n; i++) h += pm.m[i].sep ? 8 : 22; pm.y = H - 86 - h; }
	sl_ui_until = now_ms() + 3000; dirty = true;
}
static void slide_menu_run(int id) {
	if (id >= MI_SLT0 && id < MI_SLT0 + 6) { ss.theme = id - MI_SLT0; ss_save(); }
	else if (id >= MI_SLS0 && id < MI_SLS0 + 3) { ss.speed = id - MI_SLS0; ss_save(); }
	else switch (id) { case MI_SLSHUF: ss.shuffle = !ss.shuffle; ss_save(); break; case MI_SLLOOP: ss.loop = !ss.loop; ss_save(); break; case MI_SLPLAY: slide_toggle_pause(); break; case MI_SLNEXT: slide_step(1); break; case MI_SLPREV: slide_step(-1); break; case MI_SLEXIT: slide_stop(); break; }
	sl_ui_until = now_ms() + 2500; dirty = true;
}

/* ---------- the hover preview (a big thumbnail with name, date, rating, size and tags) ---------- */
static void draw_tile_tip(cairo_t *cr) {
	if (mode != M_GALLERY || hover < H_TILE || pm.open || now_ms() - hover_since < 700) return; int k = hover - H_TILE; if (k >= n_order) return;
	struct item *i = it[order[k]]; cairo_surface_t *th = item_thumb(i); if (!th) return;
	double iw = i->sw, ih = i->shh, s = fmin(1.0, fmin(256 / iw, 200 / ih)); if (iw * s < 140) s = 140 / iw; double dw = iw * s, dh = ih * s;
	char l1[300], d[64], sz[32], l3[200]; fmt_date(i->taken, d, sizeof d); snprintf(l3, sizeof l3, "%s%s", fmt_size(i->size, sz, sizeof sz), ""); if (i->w > 0) snprintf(l3, sizeof l3, "%s (%d x %d)", sz, i->w, i->h);
	snprintf(l1, sizeof l1, "%s", i->name); double bw = fmax(dw + 8, 220), bh = dh + 8 + 20 + 18 + (i->tags ? 18 : 0) + 8;
	double x = px + 14, y = py + 18; if (x + bw > W - 4) x = px - bw - 6; if (y + bh > H - BB_H) y = H - BB_H - bh - 4; if (x < 2) x = 2; if (y < BAND_H + 2) y = BAND_H + 2;
	for (int q = 3; q >= 1; q--) { cairo_rectangle(cr, x + q, y + q, bw, bh); col(cr, 0, 0, 0, .08); cairo_fill(cr); }
	cairo_rectangle(cr, x + .5, y + .5, bw - 1, bh - 1); col(cr, 246, 249, 253, 1); cairo_fill_preserve(cr); col(cr, 118, 130, 150, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_save(cr); cairo_translate(cr, x + (bw - dw) / 2, y + 4); cairo_scale(cr, dw / iw, dh / ih); cairo_set_source_surface(cr, th, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr);
	double ty = y + dh + 10; text(cr, l1, x + 4, ty, bw - 120, 0, 60, 60, 70); text(cr, d, x + bw - 4 - ui_text_width(F, d), ty, 120, 0, 60, 60, 70); ty += 18;
	char rt[40]; snprintf(rt, sizeof rt, i->rating ? "%d Star%s" : "Not rated", i->rating, i->rating == 1 ? "" : "s"); text(cr, rt, x + 4, ty, 120, 0, 60, 60, 70); text(cr, l3, x + bw - 4 - ui_text_width(F, l3), ty, 160, 0, 60, 60, 70);
	if (i->tags) { ty += 18; char *tg = strdup(i->tags); for (char *c = tg; *c; c++) if (*c == ';') { *c = ' '; } char *j = g_strjoinv("; ", g_strsplit(i->tags, ";", -1)); text(cr, j, x + 4, ty, bw - 8, 0, 60, 60, 70); g_free(j); free(tg); }
}
static bool band_on; static double band_x0, band_y0;                                  /* rubber-band selection (absolute y) */
static void draw_drag_ghost(cairo_t *cr) {
	if (!drag_on || press_tile < 0 || press_tile >= n_order) return; struct item *i = it[order[press_tile]]; cairo_surface_t *th = item_thumb(i); int n = sel_count();
	double box = 64, gx = px + 12, gy = py + 10;
	if (n > 1) { rrect(cr, gx + 8, gy + 8, box, box, 3); col(cr, 255, 255, 255, .8); cairo_fill_preserve(cr); col(cr, 140, 150, 170, .8); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
	rrect(cr, gx, gy, box, box, 3); col(cr, 255, 255, 255, .92); cairo_fill_preserve(cr); col(cr, 120, 135, 160, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	if (th && i->sw > 0 && i->shh > 0) { double s = fmin((box - 6) / i->sw, (box - 6) / i->shh); cairo_save(cr); cairo_translate(cr, gx + box / 2 - i->sw * s / 2, gy + box / 2 - i->shh * s / 2); cairo_scale(cr, s, s); cairo_set_source_surface(cr, th, 0, 0); cairo_paint_with_alpha(cr, .9); cairo_restore(cr); }
	if (n > 1) { char b[16]; snprintf(b, sizeof b, "%d", n); double bw = fmax(20, ui_text_width(F, b) + 10); rrect(cr, gx + box - bw / 2, gy - 8, bw, 18, 9); col(cr, 56, 108, 190, 1); cairo_fill(cr); text(cr, b, gx + box - bw / 2 + 5, gy - 6, bw, 0, 255, 255, 255); }
}
static void draw_toast_prompt(cairo_t *cr) {
	if (now_ms() < toast_until) { double w = ui_text_width(F, toast_msg) + 32, x = (W - w) / 2, y = H - BB_H - 40; rrect(cr, x, y, w, 26, 4); col(cr, 20, 30, 48, .92); cairo_fill(cr); text(cr, toast_msg, x + 16, y + 4.5, w - 24, 0, 255, 255, 255); }
	if (ef == EF_PROMPT) {
		col(cr, 0, 0, 0, .25); cairo_rectangle(cr, 0, 0, W, H); cairo_fill(cr); double bw = 400, bh = 132, x = (W - bw) / 2, y = (H - bh) / 2 - 30;
		rrect(cr, x + .5, y + .5, bw - 1, bh - 1, 4); col(cr, 240, 243, 249, 1); cairo_fill_preserve(cr); col(cr, 70, 85, 110, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		textb(cr, prompt_title, x + 16, y + 14, bw - 32, 0, 0, 51, 153);
		rrect(cr, x + 16.5, y + 46.5, bw - 33, 23, 2); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, 90, 150, 220, 1); cairo_stroke(cr); text(cr, prompt_buf, x + 22, y + 50, bw - 46, 0, 0, 0, 0);
		if ((now_ms() / 530) & 1) { col(cr, 0, 0, 0, 1); cairo_rectangle(cr, x + 22 + fmin(ui_text_width(F, prompt_buf), bw - 48), y + 50, 1, 15); cairo_fill(cr); }
		aero_btn(cr, x + bw - 180, y + bh - 40, 80, 24, "OK", H_MENU + 900, true); aero_btn(cr, x + bw - 92, y + bh - 40, 76, 24, "Cancel", H_MENU + 901, true);
	}
}
static void draw(cairo_t *cr) {
	n_hits = 0;
	if (mode == M_SLIDE) { slide_draw(cr); return; }
	cairo_save(cr); cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_paint(cr); cairo_restore(cr);
	col(cr, 238, 243, 250, 1); cairo_rectangle(cr, 0, BAND_H, W, H - BB_H - BAND_H); cairo_fill(cr);
	if (mode == M_GALLERY) {
		draw_tree(cr); draw_grid(cr); draw_searchrow(cr); draw_status(cr); if (info_on) draw_info(cr);
		if (band_on) { double x0 = fmin(band_x0, px), x1 = fmax(band_x0, px), y0 = fmin(band_y0 - scroll_y, py), y1 = fmax(band_y0 - scroll_y, py); col(cr, 120, 170, 240, .25); cairo_rectangle(cr, x0, y0, x1 - x0, y1 - y0); cairo_fill(cr); col(cr, 80, 140, 230, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x0 + .5, y0 + .5, x1 - x0, y1 - y0); cairo_stroke(cr); }
	} else { viewer_draw(cr); if (fix_on) fix_draw(cr); else if (info_on) draw_info(cr); }
	draw_band(cr); draw_bottom(cr); draw_size_slider(cr); draw_tile_tip(cr); draw_toast_prompt(cr); draw_pm(cr); draw_drag_ghost(cr);
}

/* ---------- Wayland plumbing ---------- */
static struct wl_display *dpy; static struct wl_compositor *comp; static struct wl_shm *shm; static struct xdg_wm_base *wmbase; static struct wl_seat *seat;
static struct wl_pointer *pointer; static struct wl_keyboard *keyboard; static struct wl_surface *surf; static struct xdg_surface *xsurf; static struct xdg_toplevel *top;
static bool configured, running; static bool fs_on; static int save_w, save_h;
static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
struct buf { void *data; size_t size; };
static void buf_release(void *d, struct wl_buffer *b) { struct buf *x = d; wl_buffer_destroy(b); munmap(x->data, x->size); free(x); }
static const struct wl_buffer_listener buf_listener = { buf_release };
static struct wl_callback *frame_cb;                           /* set while the last picture has not been shown yet: drawing faster is wasted work */
static void frame_done(void *d, struct wl_callback *cb, uint32_t t) { (void)d; (void)t; wl_callback_destroy(cb); if (cb == frame_cb) frame_cb = NULL; }
static const struct wl_callback_listener frame_listener = { frame_done };
static void redraw(void) {
	if (!configured || W <= 0 || H <= 0) return;
	int stride = W * 4; size_t size = (size_t)stride * H; int fd = memfd_create("wayhorn-photos", MFD_CLOEXEC); if (fd < 0) return; if (ftruncate(fd, size) < 0) { close(fd); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); if (data == MAP_FAILED) { close(fd); return; } struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, W, H, stride, WL_SHM_FORMAT_ARGB8888); wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buf_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, W, H, stride); cairo_t *cr = cairo_create(cs); draw(cr); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(surf, wb, 0, 0); wl_surface_damage_buffer(surf, 0, 0, W, H);
	if (!frame_cb) { frame_cb = wl_surface_frame(surf); wl_callback_add_listener(frame_cb, &frame_listener, NULL); }
	wl_surface_commit(surf); dirty = false;
}
static void set_fullscreen(bool on) { if (on == fs_on) return; fs_on = on; if (on) xdg_toplevel_set_fullscreen(top, NULL); else xdg_toplevel_unset_fullscreen(top); dirty = true; }

/* ---------- menus ---------- */
enum { MI_ADDFOLDER = 1, MI_RENAME, MI_DELETE, MI_ROTCW, MI_ROTCCW, MI_EXIT, MI_PRINT, MI_OPENVIEW, MI_OPENDEF, MI_OPENFOLDER, MI_BURNWMP, MI_INFO, MI_SLIDE, MI_NEWTAG, MI_IMPORT, MI_RATE0 = 20, MI_GROUP0 = 40, MI_SORT0 = 50, MI_ASC = 60, MI_DESC, MI_AUTOGROUP, MI_TAGREN = 70, MI_TAGDEL, MI_FOLDEROPEN, MI_EDITOR0 = 80 };
static const char *editors[] = { "gimp", "krita", "kolourpaint", "gwenview", "pinta", "mypaint", NULL };
static char tag_ctx[200], folder_ctx[900];
static void menu_at_tb(int k) {
	pm_begin(); tb_menu = k;
	switch (k) {
	case 0: pm_item("Add Folder to Gallery...", MI_ADDFOLDER, true); pm_item("Import from Camera or Scanner...", MI_IMPORT, true); pm_sep(); pm_item("Rename", MI_RENAME, cur_item() != NULL); pm_item("Delete", MI_DELETE, cur_item() != NULL); pm_sep(); pm_item("Rotate Clockwise", MI_ROTCW, cur_item() != NULL); pm_item("Rotate Counterclockwise", MI_ROTCCW, cur_item() != NULL); pm_sep(); pm_item("Play Slide Show", MI_SLIDE, n_order > 0); pm_sep(); pm_item("Exit", MI_EXIT, true); break;
	case 3: pm_item("Print...", MI_PRINT, true); pm_item("Order Prints", 0, false); break;
	case 5: pm_item("Data Disc...", MI_BURNWMP, true); pm_item("Video DVD", 0, false); break;
	case 7: pm_item("Photo Viewer", MI_OPENVIEW, true); pm_item("Open with default program", MI_OPENDEF, true); for (int e = 0; editors[e]; e++) { char *p = g_find_program_in_path(editors[e]); if (p) { char b[80]; snprintf(b, sizeof b, "Open in %s", editors[e]); pm_item(b, MI_EDITOR0 + e, true); g_free(p); } } pm_sep(); pm_item("Open containing folder", MI_OPENFOLDER, true); break;
	}
	pm_show(tb_x[k] - 4, BAND_H);
}
static void menu_view(void) {
	pm_begin(); tb_menu = -1; int gm = group_mode(); pm_item("Group by", 0, false);
	const char *gn[] = { "None", "Year", "Month", "Day", "Folder", "Rating", "Type" }; for (int g = 0; g < 7; g++) pm_opt(gn[g], MI_GROUP0 + g, true, group_user == GM_AUTO ? false : gm == g);
	pm_opt("Automatic", MI_AUTOGROUP, true, group_user == GM_AUTO); pm_sep(); pm_item("Sort by", 0, false);
	const char *sn[] = { "Date taken", "Name", "Size", "Rating", "Date modified" }; for (int s = 0; s < 5; s++) pm_opt(sn[s], MI_SORT0 + s, true, sort_mode == s);
	pm_sep(); pm_opt("Ascending", MI_ASC, true, !sort_desc); pm_opt("Descending", MI_DESC, true, sort_desc);
	pm_show(W - right_w() - 300, 70);
}
static void menu_tile(void) {
	pm_begin(); tb_menu = -1; pm_item("Open", MI_OPENVIEW, true); pm_item("Info", MI_INFO, true); pm_item("Play Slide Show", MI_SLIDE, true); pm_sep(); pm_item("Rotate Clockwise", MI_ROTCW, true); pm_item("Rotate Counterclockwise", MI_ROTCCW, true); pm_sep();
	for (int r = 5; r >= 1; r--) { char b[32]; snprintf(b, sizeof b, "Rate %d star%s", r, r > 1 ? "s" : ""); pm_item(b, MI_RATE0 + r, true); } pm_item("Clear rating", MI_RATE0, true); pm_sep(); pm_item("Rename", MI_RENAME, true); pm_item("Delete", MI_DELETE, true); pm_item("Open containing folder", MI_OPENFOLDER, true);
	pm_show(px, py);
}
static void menu_node(const struct node *nd) {
	pm_begin(); tb_menu = -1;
	if (nd->kind == K_TAG) { snprintf(tag_ctx, sizeof tag_ctx, "%s", nd->key); pm_item("Rename Tag", MI_TAGREN, true); pm_item("Delete Tag", MI_TAGDEL, true); }
	else if (nd->kind == K_FOLDER) { snprintf(folder_ctx, sizeof folder_ctx, "%s", nd->key); pm_item("Open Folder", MI_FOLDEROPEN, true); }
	else if (nd->kind == K_TAGS) pm_item("Create a New Tag", MI_NEWTAG, true);
	else return;
	pm_show(px, py);
}
static void pm_run(int id) {
	if (id >= MI_SLT0) { slide_menu_run(id); return; }
	if (id >= MI_EDITOR0) { act_open_with(editors[id - MI_EDITOR0], false); return; }
	if (id >= MI_GROUP0 && id < MI_GROUP0 + 7) { group_user = id - MI_GROUP0; model_rebuild(); return; }
	if (id >= MI_SORT0 && id < MI_SORT0 + 5) { sort_mode = id - MI_SORT0; model_rebuild(); return; }
	if (id >= MI_RATE0 && id <= MI_RATE0 + 5) { act_rate(id - MI_RATE0); return; }
	switch (id) {
	case MI_ADDFOLDER: act_add_folder(); break;
	case MI_IMPORT: act_import(); break;
	case MI_RENAME: { struct item *c = cur_item(); if (c) prompt_open("Rename", c->name, P_RENAME); break; }
	case MI_DELETE: act_delete(); break;
	case MI_ROTCW: act_rotate(90); break; case MI_ROTCCW: act_rotate(270); break;
	case MI_EXIT: running = false; break;
	case MI_PRINT: act_print(); break;
	case MI_OPENVIEW: if (cursor >= 0) viewer_open(cursor); break;
	case MI_OPENDEF: act_open_with(NULL, false); break;
	case MI_OPENFOLDER: act_open_with(NULL, true); break;
	case MI_BURNWMP: act_burn(); break;
	case MI_INFO: info_on = !info_on; fix_on = false; layout(); break;
	case MI_SLIDE: slide_start(); break;
	case MI_NEWTAG: prompt_open("Create a new tag", "", P_NEWTAG); break;
	case MI_ASC: sort_desc = false; model_rebuild(); break; case MI_DESC: sort_desc = true; model_rebuild(); break;
	case MI_AUTOGROUP: group_user = GM_AUTO; model_rebuild(); break;
	case MI_TAGREN: snprintf(prompt_arg, sizeof prompt_arg, "%s", tag_ctx); prompt_open("Rename tag", tag_ctx, P_RENAMETAG); break;
	case MI_TAGDEL: tag_delete_all(tag_ctx); break;
	case MI_FOLDEROPEN: { char *argv[] = { "xdg-open", folder_ctx, NULL }; spawn_cmd(argv, "Could not open the folder."); break; }
	}
	dirty = true;
}
static void toolbar_click(int k) {
	switch (k) {
	case 1: fix_open(); break;
	case 2: info_on = !info_on; if (info_on) fix_on = false; layout(); dirty = true; break;
	case 4: act_email(); break;
	case 6: { static const char *eds[] = { "kdenlive", "shotcut", "openshot-qt", "olive-editor", "pitivi", "flowblade", NULL }; for (int e = 0; eds[e]; e++) { char *pp = g_find_program_in_path(eds[e]); if (pp) { g_free(pp); char *argv[] = { (char *)eds[e], NULL }; spawn_cmd(argv, "Could not start the video editor."); return; } } toast("No video editor is installed."); break; }
	default: menu_at_tb(k); break;
	}
}

/* ---------- input ---------- */
static uint64_t last_click_ms; static int last_click_tile = -1; static bool press_multi, sbdrag; static double sb_off, press_x, press_y; static bool press_moved;
static void ensure_visible(int k) {
	if (k < 0 || k >= n_order) return; int g; double x, y; tile_pos(k, &g, &x, &y); double top = VP_Y, bot = H - BB_H;
	if (y < top) scroll_y -= top - y + 6; else if (y + tile_h() > bot) scroll_y += y + tile_h() - bot + 6; layout();
}
static void select_cursor(int k, bool extend, bool add) {
	if (k < 0 || k >= n_order) return; if (extend) { if (anchor < 0) anchor = cursor < 0 ? k : cursor; sel_clear(); sel_range(anchor, k); } else if (add) { it[order[k]]->sel = !it[order[k]]->sel; anchor = k; } else { sel_clear(); it[order[k]]->sel = true; anchor = k; }
	cursor = k; ensure_visible(k); dirty = true;
}
static void sb_scroll_to(double y) { double vh = vp_h(), th, ty; sb_geom(&th, &ty); if (total_h <= vh) return; scroll_y = (y - VP_Y - 18 - sb_off) / (vh - 36 - th) * (total_h - vh); layout(); dirty = true; }
static void band_select(void) {
	double x0 = fmin(band_x0, px), x1 = fmax(band_x0, px), y0 = fmin(band_y0, py + scroll_y), y1 = fmax(band_y0, py + scroll_y);
	sel_clear(); for (int k = 0; k < n_order; k++) { int g; double x, y; tile_pos(k, &g, &x, &y); y += scroll_y; double hb = tile - 7, cx = x + tile / 2.0, cy = y + tile_h() / 2.0;
		if (cx + hb / 2 > x0 && cx - hb / 2 < x1 && cy + hb / 2 > y0 && cy - hb / 2 < y1) it[order[k]]->sel = true; }
}
static bool kctrl, kshift, kalt;
static bool drop_ok(const struct node *nd) { return nd->kind == K_TAG || nd->kind == K_NEWTAG || nd->kind == K_RATING; }
static void drop_on_node(const struct node *nd) {
	struct item *l[4096]; int n = sel_list(l, 4096); if (!n) return; char b[260];
	if (nd->kind == K_TAG) { int added = 0; for (int k = 0; k < n; k++) if (!item_has_tag(l[k], nd->key)) { item_add_tag(l[k], nd->key); added++; }
		snprintf(b, sizeof b, added ? "Added the tag \"%s\" to %d item%s." : "Already tagged \"%s\".", nd->key, added, added == 1 ? "" : "s"); if (!added) snprintf(b, sizeof b, "These items already have the tag \"%s\".", nd->key); items_changed(); toast(b); }
	else if (nd->kind == K_RATING) { act_rate(nd->n); snprintf(b, sizeof b, "Rated %d item%s %d star%s.", n, n == 1 ? "" : "s", nd->n, nd->n == 1 ? "" : "s"); toast(b); }
	else if (nd->kind == K_NEWTAG) { drop_pending = true; prompt_open("Create a new tag", "", P_NEWTAG); }
}
static void on_left_press(void) {
	press_x = px; press_y = py; press_moved = false;
	if (ef == EF_PROMPT) { int h = hit_at(px, py); if (h == H_MENU + 900) prompt_done(true); else if (h == H_MENU + 901) prompt_done(false); return; }
	if (pm.open) { int i = pm_at(px, py); if (i >= 0 && pm.m[i].en) { int id = pm.m[i].id; pm.open = false; tb_menu = -1; pm_run(id); } else if (i == -2) { pm.open = false; tb_menu = -1; } dirty = true; return; }
	int id = hit_at(px, py); pressed = id;
	if (ef != EF_NONE && id != H_SEARCH && id != H_INFO_TAGS && id != H_INFO_CAP) { if (ef == EF_TAGS) commit_tags(); else if (ef == EF_CAPTION) commit_caption(); ef = EF_NONE; search_focus = false; }
	if (bar_slider_open && id != H_B_SLIDER && id != H_B_ZOOM) bar_slider_open = false;
	if (mode == M_SLIDE) { sl_ui_until = now_ms() + 2500; return; }
	if (mode == M_VIEWER && viewer_click(id, px, py, true)) { dirty = true; return; }
	if (id >= H_TILE) { int k = id - H_TILE; press_tile = k; press_multi = false;
		if (kctrl) select_cursor(k, false, true); else if (kshift) select_cursor(k, true, false);
		else if (it[order[k]]->sel && sel_count() > 1) { press_multi = true; cursor = k; } else select_cursor(k, false, false);
		if (!kctrl && !kshift && now_ms() - last_click_ms < 450 && last_click_tile == k) { viewer_open(k); last_click_tile = -1; return; }
		last_click_ms = now_ms(); last_click_tile = k; dirty = true; return; }
	if (id >= H_GHDR && id < H_MENU) { int g = id - H_GHDR; char key[1100]; snprintf(key, sizeof key, "%s|%s", cur_id, grps[g].title);
		if (px > W - right_w() - SB_W - 40) { if (g_hash_table_contains(collapsed, key)) g_hash_table_remove(collapsed, key); else g_hash_table_insert(collapsed, strdup(key), (gpointer)1); layout(); }
		else { sel_clear(); for (int k = grps[g].first; k < grps[g].first + grps[g].n; k++) it[order[k]]->sel = true; cursor = anchor = grps[g].first; } dirty = true; return; }
	if (id >= H_EXP && id < H_GHDR) { int k = id - H_EXP; if (k < n_nodes) { if (g_hash_table_contains(expanded, nodes[k].id)) g_hash_table_remove(expanded, nodes[k].id); else g_hash_table_insert(expanded, strdup(nodes[k].id), (gpointer)1); tree_build(); } dirty = true; return; }
	if (id >= H_TREE && id < H_EXP) { int k = id - H_TREE; if (k < n_nodes) { if (nodes[k].kind == K_NEWTAG) prompt_open("Create a new tag", "", P_NEWTAG); else { char nid[920]; snprintf(nid, sizeof nid, "%s", nodes[k].id); if (mode == M_VIEWER) viewer_close(); select_node(nid, true); } } return; }
	switch (id) {
	case H_SB: { double vh = vp_h(), th, ty; sb_geom(&th, &ty);
		if (py < VP_Y + 18) { scroll_y -= 48; layout(); }                                  /* the arrows scroll a few rows */
		else if (py >= VP_Y + vh - 18) { scroll_y += 48; layout(); }
		else if (th > 0 && py >= ty && py < ty + th) { sbdrag = true; sb_off = py - ty; }
		else { scroll_y += py < ty ? -vh * .9 : vh * .9; layout(); } dirty = true; return; }
	case H_SEARCH: ef = EF_SEARCH; search_focus = true; dirty = true; return;
	case H_VIEWBTN: menu_view(); return;
	case H_INFO_TAGS: ef = EF_TAGS; dirty = true; return;
	case H_INFO_CAP: { struct item *c = cur_item(); snprintf(cap_buf, sizeof cap_buf, "%s", c && c->caption ? c->caption : ""); ef = EF_CAPTION; dirty = true; return; }
	case H_B_SLIDER: slider_x0 = slider_x0; return;
	}
	if (id >= H_INFO_RATE + 1 && id <= H_INFO_RATE + 5) { struct item *c = cur_item(); int r = id - H_INFO_RATE; if (c && c->rating == r && sel_count() <= 1) r = 0; act_rate(r); return; }
	if (id >= H_INFO_TAGDEL && id < H_INFO_TAGDEL + 100) { struct item *c = cur_item(); if (c && c->tags) { char *cp = strdup(c->tags); int ti = 0; for (char *s = strtok(cp, ";"); s; s = strtok(NULL, ";"), ti++) if (ti == id - H_INFO_TAGDEL) { char nm[200]; snprintf(nm, sizeof nm, "%s", s); item_del_tag(c, nm); break; } free(cp); items_changed(); } return; }
	if (id == H_NONE && mode == M_GALLERY && px >= TREE_W && px < W - SB_W - right_w() && py >= VP_Y && py < H - BB_H) { band_on = true; band_x0 = px; band_y0 = py + scroll_y; if (!kctrl) { sel_clear(); cursor = -1; } dirty = true; }
}
static void on_left_release(void) {
	int rel = hit_at(px, py); int was = pressed; pressed = 0; sbdrag = false; bool wasband = band_on; band_on = false;
	if (drag_on) { drag_on = false; press_tile = -1; press_multi = false; dirty = true;
		if (rel >= H_TREE && rel < H_EXP) { int k = rel - H_TREE; if (k < n_nodes && drop_ok(&nodes[k])) drop_on_node(&nodes[k]); } return; }
	if (mode == M_VIEWER) viewer_release();
	if (press_multi && press_tile >= 0 && !press_moved && !kctrl && !kshift && rel == H_TILE + press_tile) select_cursor(press_tile, false, false);
	press_tile = -1; press_multi = false; (void)wasband;
	if (ef == EF_PROMPT || pm.open) { dirty = true; return; }
	if (was != rel) { dirty = true; return; }
	if (mode == M_SLIDE) { sl_ui_until = now_ms() + 2500; dirty = true;
		if (rel >= H_SL && rel < H_SL + 8) switch (rel - H_SL) { case 0: slide_step(-1); break; case 1: slide_toggle_pause(); break; case 2: slide_step(1); break; case 3: slide_menu(true, 0, px - 30); break; case 4: slide_menu(true, 1, px - 30); break;
			case 5: ss.shuffle = !ss.shuffle; ss_save(); break; case 6: ss.loop = !ss.loop; ss_save(); break; case 7: slide_stop(); break; }
		return; }
	if (rel >= H_TB && rel < H_TB + 8) { if (tb_enabled(rel - H_TB)) toolbar_click(rel - H_TB); }
	else switch (rel) {
	case H_BACK: if (mode == M_VIEWER) viewer_close(); else if (hist_pos > 0) select_node(hist[--hist_pos], false); break;
	case H_FWD: if (mode == M_GALLERY && hist_pos < n_hist - 1) select_node(hist[++hist_pos], false); break;
	case H_INFO_CLOSE: info_on = false; layout(); break;
	case H_HELP: toast("Wayhorn Photo Gallery"); break;
	case H_B_ZOOM: bar_slider_open = !bar_slider_open; break;
	case H_B_GRID: break;
	case H_B_PREV: if (mode == M_VIEWER) viewer_nav(-1); else select_cursor(cursor < 0 ? 0 : cursor - 1, false, false); break;
	case H_B_NEXT: if (mode == M_VIEWER) viewer_nav(1); else select_cursor(cursor < 0 ? 0 : cursor + 1, false, false); break;
	case H_B_ORB: slide_start(); break;
	case H_B_CCW: if (mode == M_VIEWER && vi) { viewer_save(); struct item *c = vi; if (rotate_file(c, 270)) { int t = c->w; c->w = c->h; c->h = t; thumb_forget(c); viewer_load(c); } } else act_rotate(270); break;
	case H_B_CW: if (mode == M_VIEWER && vi) { viewer_save(); struct item *c = vi; if (rotate_file(c, 90)) { int t = c->w; c->w = c->h; c->h = t; thumb_forget(c); viewer_load(c); } } else act_rotate(90); break;
	case H_B_DEL: if (mode == M_VIEWER && vi) { struct item *c = vi; int k = cursor; viewer_unload(); vi = NULL; mode = M_GALLERY; sel_clear(); c->sel = true; act_delete(); if (n_order > 0) { int nk = k < n_order ? k : n_order - 1; if (!it[order[nk]]->video) viewer_open(nk); } } else act_delete(); break;
	}
	dirty = true;
}
static void set_size_from(double y) { double h = 150, ty = H - BB_H - h - 2 + 14, th = h - 28; double f = 1 - (y - ty) / th; f = fmin(1, fmax(0, f));
	if (mode == M_VIEWER) { vfit = false; vzoom = 0.1 * pow(80, f); vpx = vpy = 0; } else { tile = 64 + (int)(f * 192); layout(); } dirty = true; }
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; hover = 0; dirty = true; }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (pressed == H_B_SLIDER) { set_size_from(py); return; }
	if (sbdrag) { sb_scroll_to(py); return; }
	if (mode == M_VIEWER) viewer_motion(px, py);
	if (mode == M_SLIDE) { sl_ui_until = now_ms() + 2500; dirty = true; }
	if (band_on) { band_select(); dirty = true; }
	if (fabs(px - press_x) + fabs(py - press_y) > 5) press_moved = true;
	if (!drag_on && press_moved && press_tile >= 0 && press_tile < n_order && mode == M_GALLERY && !pm.open && ef != EF_PROMPT && it[order[press_tile]]->sel) drag_on = true;
	if (drag_on) dirty = true;
	if (pm.open) { int i = pm_at(px, py); if (i != pm.hover) { pm.hover = i >= 0 ? i : -1; dirty = true; } }
	int h = hit_at(px, py); if (h != hover) { if (h >= H_TILE || hover >= H_TILE) hover_since = now_ms(); hover = h; dirty = true; }
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button == BTN_LEFT) { if (state == WL_POINTER_BUTTON_STATE_PRESSED) { on_left_press(); if (pressed == H_B_SLIDER) set_size_from(py); } else on_left_release(); }
	else if (button == BTN_RIGHT && state == WL_POINTER_BUTTON_STATE_PRESSED && (mode == M_GALLERY || mode == M_SLIDE)) {
		if (pm.open) { pm.open = false; tb_menu = -1; dirty = true; return; }
		if (mode == M_SLIDE) { slide_menu(false, 0, px); return; }
		int id = hit_at(px, py);
		if (id >= H_TILE) { int k = id - H_TILE; if (!it[order[k]]->sel) select_cursor(k, false, false); else cursor = k; menu_tile(); dirty = true; }
		else if (id >= H_TREE && id < H_EXP) { int k = id - H_TREE; if (k < n_nodes) { menu_node(&nodes[k]); dirty = true; } }
	}
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v) {
	(void)d; (void)p; (void)t; if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) return; double dv = wl_fixed_to_double(v);
	if (mode == M_VIEWER) { viewer_wheel(dv); return; } if (mode == M_SLIDE) return;
	if (kctrl) { tile += dv > 0 ? -8 : 8; if (tile < 64) tile = 64; if (tile > 256) tile = 256; layout(); dirty = true; return; }
	if (px < TREE_W) { tree_scroll += dv * 3; double mx = fmax(0, 42 + n_nodes * 18 - (H - BB_H - STATUS_H) + 8); if (tree_scroll > mx) tree_scroll = mx; if (tree_scroll < 0) tree_scroll = 0; }
	else { scroll_y += dv * 5; layout(); } dirty = true;
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis, ptr_frame, ptr_axis_source, ptr_axis_stop, ptr_axis_discrete };

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) { if (xkb_st) xkb_state_unref(xkb_st); if (xkb_map) xkb_keymap_unref(xkb_map); xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS); xkb_st = xkb_map ? xkb_state_new(xkb_map) : NULL; munmap(map, size); } }
	close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)sf; (void)keys; win_focus = true; dirty = true; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { kr_stop(); (void)d; (void)k; (void)s; (void)sf; win_focus = false; dirty = true; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
	(void)d; (void)k; (void)s; if (!xkb_st) return; xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp);
	kctrl = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0; kshift = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0; kalt = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; kr_info(r, del); }
static void edit_text(xkb_keysym_t sym, uint32_t key) {
	size_t cap; char *b = ef_buf(&cap); if (!b) return; size_t n = strlen(b);
	if (sym == XKB_KEY_BackSpace) { if (n) { while (n && ((unsigned char)b[n - 1] & 0xC0) == 0x80) n--; if (n) n--; b[n] = 0; if (ef == EF_SEARCH) { model_rebuild(); } } dirty = true; return; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { if (ef == EF_PROMPT) prompt_done(true); else if (ef == EF_TAGS) { commit_tags(); } else if (ef == EF_CAPTION) { commit_caption(); ef = EF_NONE; } else { ef = EF_NONE; search_focus = false; } dirty = true; return; }
	if (sym == XKB_KEY_Escape) { if (ef == EF_PROMPT) prompt_done(false); else { if (ef == EF_SEARCH && search[0]) { search[0] = 0; model_rebuild(); } ef = EF_NONE; search_focus = false; } dirty = true; return; }
	char u[8]; int l = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
	if (l > 0 && (unsigned char)u[0] >= 32 && u[0] != 127 && !kctrl && n + l < cap - 1) { memcpy(b + n, u, l); b[n + l] = 0; if (ef == EF_SEARCH) { scroll_y = 0; model_rebuild(); } dirty = true; }
}
static void key_one(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time; if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8), lo = xkb_keysym_to_lower(sym);
	if (drag_on && sym == XKB_KEY_Escape) { drag_on = false; press_tile = -1; dirty = true; return; }
	if (ef != EF_NONE) { edit_text(sym, key); return; }
	if (pm.open) { if (sym == XKB_KEY_Escape) { pm.open = false; tb_menu = -1; dirty = true; } return; }
	if (mode == M_SLIDE) { if (slide_key(sym)) dirty = true; return; }
	if (sym == XKB_KEY_F11 || sym == XKB_KEY_F12) { slide_start(); return; }
	if (kctrl) { switch (lo) { case 'a': if (mode == M_GALLERY) { for (int k2 = 0; k2 < n_order; k2++) it[order[k2]]->sel = true; dirty = true; } return; case 'i': info_on = !info_on; if (info_on) fix_on = false; layout(); dirty = true; return;
		case 'f': ef = EF_SEARCH; search_focus = true; dirty = true; return; case '0': act_rate(0); return; case '1': case '2': case '3': case '4': case '5': act_rate(lo - '0'); return; case 'q': running = false; return; default: break; } }
	if (sym == XKB_KEY_Delete) { if (mode == M_VIEWER && vi) { struct item *c = vi; int kk = cursor; viewer_unload(); vi = NULL; mode = M_GALLERY; sel_clear(); c->sel = true; act_delete(); if (n_order > 0) { int nk = kk < n_order ? kk : n_order - 1; if (!it[order[nk]]->video) viewer_open(nk); } } else act_delete(); return; }
	if (sym == XKB_KEY_F2 && mode == M_GALLERY) { struct item *c = cur_item(); if (c) prompt_open("Rename", c->name, P_RENAME); return; }
	if (mode == M_VIEWER) { if (viewer_key(sym, kctrl)) dirty = true; return; }
	int cols = vcols; int k0 = cursor < 0 ? 0 : cursor;
	switch (sym) {
	case XKB_KEY_Left: select_cursor(cursor < 0 ? 0 : k0 - 1, kshift, false); break; case XKB_KEY_Right: select_cursor(cursor < 0 ? 0 : k0 + 1, kshift, false); break;
	case XKB_KEY_Up: select_cursor(cursor < 0 ? 0 : k0 - cols, kshift, false); break; case XKB_KEY_Down: select_cursor(cursor < 0 ? 0 : k0 + cols, kshift, false); break;
	case XKB_KEY_Home: select_cursor(0, kshift, false); break; case XKB_KEY_End: select_cursor(n_order - 1, kshift, false); break;
	case XKB_KEY_Page_Down: scroll_y += vp_h() * .9; layout(); dirty = true; break; case XKB_KEY_Page_Up: scroll_y -= vp_h() * .9; layout(); dirty = true; break;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: if (cursor >= 0) viewer_open(cursor); break;
	case XKB_KEY_BackSpace: if (hist_pos > 0) select_node(hist[--hist_pos], false); break;
	case XKB_KEY_Escape: if (search[0]) { search[0] = 0; model_rebuild(); } else { sel_clear(); dirty = true; } break;
	default: { char u[8]; int l = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u); if (l > 0 && (unsigned char)u[0] >= 32 && u[0] != 127 && !kctrl && !kalt) { ef = EF_SEARCH; search_focus = true; edit_text(sym, key); } }
	}
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	key_one(d, k, serial, time, key, state);
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) kr_up(key); else if (ef != EF_NONE) kr_press(xkb_map, xkb_st, key); else kr_stop();
}
static void key_again(void) { uint32_t k = kr_due(); if (k && (ef != EF_NONE)) key_one(NULL, NULL, 0, 0, k, WL_KEYBOARD_KEY_STATE_PRESSED); else if (k) kr_stop(); }      /* held down, in a text box */
static const struct wl_keyboard_listener kb_listener = { kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat };
static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
	(void)d; if ((caps & WL_SEAT_CAPABILITY_POINTER) && !pointer) { pointer = wl_seat_get_pointer(s); wl_pointer_add_listener(pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) { keyboard = wl_seat_get_keyboard(s); wl_keyboard_add_listener(keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };
static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); configured = true; layout(); redraw(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st) { (void)d; (void)t; (void)st; if (w > 0) W = w; if (h > 0) H = h; }
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; running = false; }
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };
static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) wmbase = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) { seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(seat, &seat_listener, NULL); }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static void set_win_title(const char *name) {
	if (!top) return; char b[600]; if (name) { snprintf(b, sizeof b, "%s", name); char *d = strrchr(b, '.'); if (d && d != b) *d = 0; strncat(b, " - Wayhorn Photo Gallery", sizeof b - strlen(b) - 1); } else snprintf(b, sizeof b, "Wayhorn Photo Gallery");
	xdg_toplevel_set_title(top, b);
}
static char open_after[2048];                                  /* "wayhorn-photos FILE": open it in the viewer once it has been found */
static void try_open_after(void) {
	if (!open_after[0]) return;
	for (int k = 0; k < n_order; k++) if (!strcmp(it[order[k]]->path, open_after)) { open_after[0] = 0; viewer_open(k); return; }
	if (!scanning) open_after[0] = 0;
}

int main(int argc, char **argv) {
	ui_init(); ui_dark_text(true); signal(SIGPIPE, SIG_IGN); xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS); W = 1200; H = 800;
	dpy = wl_display_connect(NULL); if (!dpy) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(dpy); wl_registry_add_listener(reg, &reg_listener, NULL); wl_display_roundtrip(dpy);
	if (!comp || !shm || !wmbase) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(wmbase, &wm_listener, NULL);
	expanded = g_hash_table_new(g_str_hash, g_str_equal); collapsed = g_hash_table_new(g_str_hash, g_str_equal);
	g_hash_table_insert(expanded, strdup("all"), (gpointer)1); g_hash_table_insert(expanded, strdup("tags"), (gpointer)1); g_hash_table_insert(expanded, strdup("date"), (gpointer)1); g_hash_table_insert(expanded, strdup("ratings"), (gpointer)1); g_hash_table_insert(expanded, strdup("folders"), (gpointer)1);
	db_open(); roots_load();
	for (int i = 1; i < argc; i++) { char rp[4096]; if (!strcmp(argv[i], "--import")) { i++; continue; } if (!realpath(argv[i], rp)) continue; struct stat st; if (stat(rp, &st) != 0) continue;
		if (S_ISREG(st.st_mode)) { snprintf(open_after, sizeof open_after, "%s", rp); char d[2048]; snprintf(d, sizeof d, "%s", rp); *strrchr(d, '/') = 0; bool have = false; for (int r = 0; r < n_roots; r++) if (!strncmp(d, roots[r], strlen(roots[r]))) have = true; if (!have && n_roots < 16) snprintf(roots[n_roots++], sizeof roots[0], "%s", d); }
		else if (S_ISDIR(st.st_mode) && n_roots < 16) { bool have = false; for (int r = 0; r < n_roots; r++) if (!strcmp(roots[r], rp)) have = true; if (!have) snprintf(roots[n_roots++], sizeof roots[0], "%s", rp); } }
	scan_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK); tree_build(); model_rebuild();
	scanning = true; pthread_t th; pthread_create(&th, NULL, scan_thread, NULL); pthread_detach(th);
	for (int i = 0; i < 3; i++) { pthread_t t2; pthread_create(&t2, NULL, thumb_thread, NULL); pthread_detach(t2); }
	surf = wl_compositor_create_surface(comp); xsurf = xdg_wm_base_get_xdg_surface(wmbase, surf); xdg_surface_add_listener(xsurf, &xs_listener, NULL);
	top = xdg_surface_get_toplevel(xsurf); xdg_toplevel_add_listener(top, &top_listener, NULL); xdg_toplevel_set_title(top, "Wayhorn Photo Gallery"); xdg_toplevel_set_app_id(top, "wayhorn-photos"); xdg_toplevel_set_min_size(top, 760, 480);
	wl_surface_commit(surf); running = true; uint64_t next = now_ms() + 250;
	for (int i = 1; i + 1 < argc; i++) if (!strcmp(argv[i], "--import")) { char rp[4096]; if (realpath(argv[i + 1], rp)) import_source_chosen(rp); }   /* AutoPlay: "Import pictures using Windows" */
	while (running) {
		wl_display_flush(dpy); if (!wl_loop_prepare(dpy)) break;
		int wait = (int)(next - now_ms()); if (wait < 0) wait = 0; if (mode == M_SLIDE && wait > 30) wait = 30;
		struct pollfd pf[2] = { { wl_display_get_fd(dpy), POLLIN, 0 }, { scan_fd, POLLIN, 0 } };
		if (poll(pf, 2, kr_wait(wait)) > 0 && (pf[0].revents & POLLIN)) { if (wl_display_read_events(dpy) < 0) break; } else wl_display_cancel_read(dpy);
		if (wl_display_dispatch_pending(dpy) < 0) break;
		key_again();
		for (int k = 0; k < 64; k++) {                           /* all that is waiting, not one mouthful per picture drawn: a fast mouse says more than that */
			struct pollfd more = { wl_display_get_fd(dpy), POLLIN, 0 }; if (poll(&more, 1, 0) <= 0 || !(more.revents & POLLIN)) break;
			if (!wl_loop_prepare(dpy)) { running = false; break; }
			if (wl_display_read_events(dpy) < 0 || wl_display_dispatch_pending(dpy) < 0) { running = false; break; }
		}
		if (pf[1].revents & POLLIN) { uint64_t v; if (read(scan_fd, &v, 8)) {} absorb_pending(); if (imp.finished) import_finish(); try_open_after(); dirty = true; }
		while (g_main_context_iteration(NULL, FALSE)) {}
		if (mode == M_SLIDE) slide_tick();
		if (now_ms() >= next) { next = now_ms() + 250; if (burn.active) { char bb[96]; if (burn.pct > 0) snprintf(bb, sizeof bb, "Burning the disc... %d%%", burn.pct); else snprintf(bb, sizeof bb, "Burning the disc..."); toast(bb); } if (imp.active && imp.total) { char ib[96]; snprintf(ib, sizeof ib, "Importing %d of %d items...", imp.done, imp.total); toast(ib); } if (scanning || ef != EF_NONE || now_ms() < toast_until + 300 || (hover >= H_TILE && now_ms() - hover_since < 900)) dirty = true; }
		if (dirty && !frame_cb) redraw();
	}
	return 0;
}
