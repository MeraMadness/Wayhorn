/* Wayhorn Media Center: the library (see mclib.h). */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>
#include <libexif/exif-data.h>
#include <pthread.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <taglib/tag_c.h>
#include <unistd.h>

#include "mc.h"
#include "mclib.h"

struct mlist lib_pictures, lib_videos, lib_songs, lib_rectv;
int lib_generation;
bool lib_scanning;
static int efd = -1;

void mlist_add(struct mlist *l, struct mitem *it) {
	if (l->n == l->cap) { l->cap = l->cap ? l->cap * 2 : 64; l->v = realloc(l->v, l->cap * sizeof *l->v); }
	l->v[l->n++] = it;
}
void mlist_free(struct mlist *l) { free(l->v); l->v = NULL; l->n = l->cap = 0; }

/* ---------- roots ---------- */
static void xdg_dir(const char *kind, const char *fallback, char *out, size_t n) {
	out[0] = 0;
	char cmd[128]; snprintf(cmd, sizeof cmd, "xdg-user-dir %s 2>/dev/null", kind);
	FILE *f = popen(cmd, "r");
	if (f) { if (fgets(out, n, f)) out[strcspn(out, "\n")] = 0; pclose(f); }
	const char *h = getenv("HOME");
	if (!out[0] || (h && !strcmp(out, h))) snprintf(out, n, "%s/%s", h ? h : "", fallback);
}
static const char *root_key[N_ROOTS] = { "lib_pictures", "lib_videos", "lib_music", "lib_rectv", "lib_games" };
int lib_roots(int kind, char out[][1024], int max) {
	const char *v = cfg_get(root_key[kind], NULL); int n = 0;
	if (v && *v) {
		char *cp = strdup(v);
		for (char *s = strtok(cp, ";"); s && n < max; s = strtok(NULL, ";")) snprintf(out[n++], 1024, "%s", s);
		free(cp); return n;
	}
	if (v) return 0;                                          /* set, and empty: nothing watched */
	switch (kind) {
	case ROOT_PICTURES: xdg_dir("PICTURES", "Pictures", out[0], 1024); return 1;
	case ROOT_VIDEOS: xdg_dir("VIDEOS", "Videos", out[0], 1024); return 1;
	case ROOT_MUSIC: xdg_dir("MUSIC", "Music", out[0], 1024); return 1;
	case ROOT_GAMES: {                                        /* the usual homes of ROM collections (EmuDeck, ES-DE, RetroPie...) that exist */
		const char *h = getenv("HOME"); static const char *cand[] = { "Games", "ROMs", "roms", "Roms", "Emulation/roms", "ES-DE/ROMs", "RetroPie/roms", "RetroArch/roms" };
		for (unsigned i = 0; i < sizeof cand / sizeof *cand && n < max; i++) {
			char d[1024]; snprintf(d, sizeof d, "%s/%s", h ? h : "", cand[i]); struct stat st;
			if (stat(d, &st) == 0 && S_ISDIR(st.st_mode)) { bool dup = false; for (int k = 0; k < n; k++) if (!strcasecmp(out[k], d)) dup = true; if (!dup) snprintf(out[n++], 1024, "%s", d); }
		}
		if (!n) { snprintf(out[0], 1024, "%s/Games", h ? h : ""); n = 1; }
		return n;
	}
	default: xdg_dir("VIDEOS", "Videos", out[0], 1024); strncat(out[0], "/Recorded TV", 1023 - strlen(out[0])); return 1;
	}
}
void lib_set_roots(int kind, char roots[][1024], int n) {
	char *b = calloc(1, 8192); for (int i = 0; i < n; i++) { if (i) strcat(b, ";"); strncat(b, roots[i], 8192 - strlen(b) - 2); }
	cfg_set(root_key[kind], b); cfg_save(); free(b);
}

/* ---------- small helpers ---------- */
static bool has_ext(const char *p, const char *const *exts) {
	const char *d = strrchr(p, '.'); if (!d) return false;
	for (int i = 0; exts[i]; i++) if (!strcasecmp(d + 1, exts[i])) return true;
	return false;
}
static const char *const pic_ext[] = { "jpg", "jpeg", "png", "gif", "bmp", "tif", "tiff", "webp", "heic", "avif", NULL };
static const char *const vid_ext[] = { "mp4", "mkv", "avi", "mov", "wmv", "webm", "mpg", "mpeg", "m4v", "ts", "dvr-ms", "wtv", "flv", "ogv", "3gp", NULL };
static const char *const aud_ext[] = { "mp3", "flac", "ogg", "oga", "opus", "m4a", "aac", "wma", "wav", "aiff", "ape", "wv", NULL };
static char *base_name(const char *path) {
	const char *b = strrchr(path, '/'); b = b ? b + 1 : path;
	char *n = strdup(b), *d = strrchr(n, '.'); if (d && d != n) *d = 0; return n;
}
static char *dupn(const char *s) { return strdup(s ? s : ""); }
const char *lib_month(time_t t, char *buf, size_t n) {
	struct tm tm; localtime_r(&t, &tm); strftime(buf, n, "%b %Y", &tm);
	for (char *c = buf; *c; c++) *c = (char)g_ascii_tolower(*c);
	return buf;
}
void lib_fmt_length(int s, char *b, size_t n) {
	if (s >= 3600) snprintf(b, n, "%d.%02d.%02d", s / 3600, s / 60 % 60, s % 60); else snprintf(b, n, "%d.%02d", s / 60, s % 60);
}
static void cache_dir(char *out, size_t n, const char *sub) {
	const char *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME");
	if (x && *x) snprintf(out, n, "%s/wayhorn/mediacenter/%s", x, sub); else snprintf(out, n, "%s/.cache/wayhorn/mediacenter/%s", h ? h : ".", sub);
	char t[1100]; snprintf(t, sizeof t, "%s", out);
	for (char *p = t + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(t, 0755); *p = '/'; }
	mkdir(t, 0755);
}

/* EXIF's DateTimeOriginal, else the file's time */
static time_t picture_date(const char *path, time_t mtime) {
	ExifData *ed = exif_data_new_from_file(path); if (!ed) return mtime;
	ExifEntry *e = exif_content_get_entry(ed->ifd[EXIF_IFD_EXIF], EXIF_TAG_DATE_TIME_ORIGINAL);
	time_t r = mtime;
	if (e) { char v[64]; exif_entry_get_value(e, v, sizeof v); struct tm tm = { 0 };
		if (sscanf(v, "%d:%d:%d %d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) == 6 && tm.tm_year > 1900) { tm.tm_year -= 1900; tm.tm_mon -= 1; tm.tm_isdst = -1; r = mktime(&tm); } }
	exif_data_unref(ed); return r;
}

/* ---------- the scan ---------- */
struct scan { struct mlist pics, vids, songs, rectv; GHashTable *tags, *songcache; FILE *newcache; };
static void scan_song(struct scan *sc, const char *path, struct stat *st) {
	struct mitem *it = calloc(1, sizeof *it); it->path = strdup(path); it->kind = MK_SONG; it->date = st->st_mtime; it->name = base_name(path);
	char key[80]; snprintf(key, sizeof key, "%lld:%lld", (long long)st->st_mtime, (long long)st->st_size);
	char *line = sc->songcache ? g_hash_table_lookup(sc->songcache, path) : NULL;
	char **f = NULL;
	if (line) { f = g_strsplit(line, "\t", 0); if (g_strv_length(f) < 9 || strcmp(f[0], key)) { g_strfreev(f); f = NULL; } }
	if (f) {
		it->title = strdup(f[1]); it->artist = strdup(f[2]); it->album = strdup(f[3]); it->genre = strdup(f[4]); it->year = atoi(f[5]); it->track = atoi(f[6]); it->length = atoi(f[7]); it->composer = strdup(f[8]);
		g_strfreev(f);
	} else {
		TagLib_File *tf = taglib_file_new(path);
		if (tf && taglib_file_is_valid(tf)) {
			TagLib_Tag *t = taglib_file_tag(tf); const TagLib_AudioProperties *ap = taglib_file_audioproperties(tf);
			it->title = dupn(t ? taglib_tag_title(t) : ""); it->artist = dupn(t ? taglib_tag_artist(t) : ""); it->album = dupn(t ? taglib_tag_album(t) : "");
			it->genre = dupn(t ? taglib_tag_genre(t) : ""); it->year = t ? (int)taglib_tag_year(t) : 0; it->track = t ? (int)taglib_tag_track(t) : 0;
			it->length = ap ? taglib_audioproperties_length(ap) : 0;
			char **cv = taglib_property_get(tf, "COMPOSER"); it->composer = dupn(cv && cv[0] ? cv[0] : ""); if (cv) taglib_property_free(cv);
			taglib_tag_free_strings();
		} else { it->title = dupn(""); it->artist = dupn(""); it->album = dupn(""); it->genre = dupn(""); it->composer = dupn(""); }
		if (tf) taglib_file_free(tf);
	}
	if (!it->title[0]) { free(it->title); it->title = strdup(it->name); }
	if (sc->newcache) {
		char *clean[6] = { it->title, it->artist, it->album, it->genre, it->composer, NULL };
		for (int i = 0; clean[i]; i++) for (char *c = clean[i]; *c; c++) if (*c == '\t' || *c == '\n') *c = ' ';
		fprintf(sc->newcache, "%s\t%s\t%s\t%s\t%s\t%s\t%d\t%d\t%d\t%s\n", path, key, it->title, it->artist, it->album, it->genre, it->year, it->track, it->length, it->composer);
	}
	mlist_add(&sc->songs, it);
}
static void scan_dir(struct scan *sc, const char *dir, int kind, int depth) {
	if (depth > 12) return;
	DIR *d = opendir(dir); if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[4096]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		struct stat st; if (stat(p, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) { scan_dir(sc, p, kind, depth + 1); continue; }
		if (!S_ISREG(st.st_mode)) continue;
		if (kind == ROOT_PICTURES && has_ext(p, pic_ext)) {
			struct mitem *it = calloc(1, sizeof *it); it->path = strdup(p); it->name = base_name(p); it->kind = MK_PICTURE; it->date = picture_date(p, st.st_mtime);
			const char *t = sc->tags ? g_hash_table_lookup(sc->tags, p) : NULL; it->tags = t ? strdup(t) : NULL;
			mlist_add(&sc->pics, it);
		} else if ((kind == ROOT_VIDEOS || kind == ROOT_PICTURES || kind == ROOT_RECTV) && has_ext(p, vid_ext)) {
			struct mitem *it = calloc(1, sizeof *it); it->path = strdup(p); it->name = base_name(p); it->kind = MK_VIDEO; it->date = st.st_mtime;
			mlist_add(kind == ROOT_RECTV ? &sc->rectv : kind == ROOT_PICTURES ? &sc->pics : &sc->vids, it);   /* videos among the pictures count as pictures + videos */
		} else if (kind == ROOT_MUSIC && has_ext(p, aud_ext)) scan_song(sc, p, &st);
	}
	closedir(d);
}
/* Photo Gallery's tags (wayhorn-photos keeps them in its database) */
static GHashTable *load_tags(void) {
	const char *xd = getenv("XDG_DATA_HOME"), *h = getenv("HOME"); char p[1100];
	if (xd && *xd) snprintf(p, sizeof p, "%s/wayhorn/photos/gallery.db", xd); else snprintf(p, sizeof p, "%s/.local/share/wayhorn/photos/gallery.db", h ? h : ".");
	sqlite3 *db; if (access(p, R_OK) != 0 || sqlite3_open_v2(p, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) return NULL;
	GHashTable *t = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free); sqlite3_stmt *st;
	if (sqlite3_prepare_v2(db, "SELECT path, tags FROM meta WHERE tags IS NOT NULL AND tags != ''", -1, &st, NULL) == SQLITE_OK) {
		while (sqlite3_step(st) == SQLITE_ROW) g_hash_table_insert(t, g_strdup((const char *)sqlite3_column_text(st, 0)), g_strdup((const char *)sqlite3_column_text(st, 1)));
		sqlite3_finalize(st);
	}
	sqlite3_close(db); return t;
}
static GHashTable *load_songcache(const char *file) {
	FILE *f = fopen(file, "r"); if (!f) return NULL;
	GHashTable *t = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	char *l = NULL; size_t cap = 0;
	while (getline(&l, &cap, f) > 0) { l[strcspn(l, "\n")] = 0; char *tab = strchr(l, '\t'); if (!tab) continue; *tab = 0; g_hash_table_insert(t, g_strdup(l), g_strdup(tab + 1)); }
	free(l); fclose(f); return t;
}

/* results handed from the workers to the main thread */
enum { R_SCAN, R_THUMB };
struct result { int type; struct scan *scan; struct mitem *item; cairo_surface_t *thumb; struct result *next; };
static pthread_mutex_t res_mu = PTHREAD_MUTEX_INITIALIZER;
static struct result *res_head;
static void post(struct result *r) { pthread_mutex_lock(&res_mu); r->next = res_head; res_head = r; pthread_mutex_unlock(&res_mu); uint64_t one = 1; if (write(efd, &one, 8) < 0) {} }

static void *scan_thread(void *a) {
	(void)a;
	struct scan *sc = calloc(1, sizeof *sc);
	sc->tags = load_tags();
	char cd[1100], cf[1200], nf[1200]; cache_dir(cd, sizeof cd, ""); snprintf(cf, sizeof cf, "%s/music.tsv", cd); snprintf(nf, sizeof nf, "%s/music.tsv.new", cd);
	sc->songcache = load_songcache(cf); sc->newcache = fopen(nf, "w");
	static const int kinds[] = { ROOT_PICTURES, ROOT_VIDEOS, ROOT_MUSIC, ROOT_RECTV };   /* not the games */
	for (int k = 0; k < 4; k++) { char roots[16][1024]; int n = lib_roots(kinds[k], roots, 16); for (int i = 0; i < n; i++) scan_dir(sc, roots[i], kinds[k], 0); }
	if (sc->newcache) { fclose(sc->newcache); rename(nf, cf); }
	if (sc->songcache) g_hash_table_destroy(sc->songcache);
	if (sc->tags) g_hash_table_destroy(sc->tags);
	struct result *r = calloc(1, sizeof *r); r->type = R_SCAN; r->scan = sc; post(r);
	return NULL;
}
void lib_rescan(void) {
	if (lib_scanning) return;
	lib_scanning = true;
	pthread_t t; pthread_create(&t, NULL, scan_thread, NULL); pthread_detach(t);
}

/* ---------- thumbnails ---------- */
#define THUMB_PX 256
struct job { struct mitem *item; char *path, *url; int kind; struct job *next; };
static pthread_mutex_t job_mu = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t job_cv = PTHREAD_COND_INITIALIZER;
static struct job *jobs_head, *jobs_tail;
static cairo_surface_t *pixbuf_surface(GdkPixbuf *pb) {
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), ch = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	const guchar *px = gdk_pixbuf_get_pixels(pb);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); unsigned char *d = cairo_image_surface_get_data(s); int ds = cairo_image_surface_get_stride(s);
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		const guchar *p = px + y * rs + x * ch; unsigned a = ch == 4 ? p[3] : 255; uint32_t *o = (uint32_t *)(d + y * ds) + x;
		*o = (a << 24) | ((p[0] * a / 255) << 16) | ((p[1] * a / 255) << 8) | (p[2] * a / 255);
	}
	cairo_surface_mark_dirty(s); return s;
}
cairo_surface_t *lib_load_picture(const char *path, int max_w, int max_h) {
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(path, max_w, max_h, TRUE, NULL); if (!pb) return NULL;
	GdkPixbuf *o = gdk_pixbuf_apply_embedded_orientation(pb); g_object_unref(pb);
	cairo_surface_t *s = pixbuf_surface(o); g_object_unref(o); return s;
}
static int run_quiet(char *const argv[]) {
	pid_t p = fork(); if (p < 0) return -1;
	if (p == 0) { int fd = open("/dev/null", O_RDWR); if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); } execvp(argv[0], argv); _exit(127); }
	int st = 0; waitpid(p, &st, 0); return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
/* an album's cover: a picture in the folder (folder.jpg, cover.jpg, front..., or the only one), else the one in the file */
static bool find_cover(const char *song, char *out, size_t n, const char *cache_file) {
	char dir[4096]; snprintf(dir, sizeof dir, "%s", song); char *sl = strrchr(dir, '/'); if (!sl) return false; *sl = 0;
	static const char *const names[] = { "folder", "cover", "front", "album", "albumart", "albumartsmall", NULL };
	DIR *d = opendir(dir); char any[4096] = ""; int n_any = 0;
	if (d) { struct dirent *e;
		while ((e = readdir(d))) {
			if (!has_ext(e->d_name, pic_ext)) continue;
			char b[512]; snprintf(b, sizeof b, "%s", e->d_name); char *dot = strrchr(b, '.'); if (dot) *dot = 0;
			for (int i = 0; names[i]; i++) if (!strcasecmp(b, names[i]) || (!strncasecmp(b, "albumart_", 9) && strstr(b, "Large"))) { snprintf(out, n, "%s/%s", dir, e->d_name); closedir(d); return true; }
			snprintf(any, sizeof any, "%s/%s", dir, e->d_name); n_any++;
		}
		closedir(d); }
	if (n_any >= 1) { snprintf(out, n, "%s", any); return true; }
	char *const av[] = { "ffmpeg", "-v", "quiet", "-y", "-i", (char *)song, "-an", "-frames:v", "1", (char *)cache_file, NULL };
	if (run_quiet(av) == 0 && access(cache_file, R_OK) == 0) { snprintf(out, n, "%s", cache_file); return true; }
	return false;
}
static void *thumb_worker(void *a) {
	(void)a;
	char td[1100]; cache_dir(td, sizeof td, "thumbs");
	for (;;) {
		pthread_mutex_lock(&job_mu);
		while (!jobs_head) pthread_cond_wait(&job_cv, &job_mu);
		struct job *j = jobs_head; jobs_head = j->next; if (!jobs_head) jobs_tail = NULL;
		pthread_mutex_unlock(&job_mu);
		struct stat st; long long mt = stat(j->path, &st) == 0 ? (long long)st.st_mtime : 0;
		char key[4200]; snprintf(key, sizeof key, "%d:%s:%lld", j->kind, j->url ? j->url : j->path, j->url ? 0LL : mt);
		char *h = g_compute_checksum_for_string(G_CHECKSUM_MD5, key, -1);
		char cf[1300]; snprintf(cf, sizeof cf, "%s/%s.png", td, h); g_free(h);
		cairo_surface_t *s = NULL;
		if (access(cf, R_OK) == 0) { s = cairo_image_surface_create_from_png(cf); if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; } }
		if (!s) {
			if (j->url && j->url[0] == '/') s = lib_load_picture(j->url, THUMB_PX * 2, THUMB_PX * 2);   /* a picture on disk for it (a game's cover) */
			else if (j->url) {                               /* a server's picture: fetched once into the cache */
				char tmp[1320]; snprintf(tmp, sizeof tmp, "%s.dl", cf);
				char *const av[] = { "curl", "-sfL", "--max-time", "30", "-o", tmp, j->url, NULL };
				if (run_quiet(av) == 0) s = lib_load_picture(tmp, THUMB_PX * 2, THUMB_PX * 2);
				unlink(tmp);
			}
			else if (j->kind == MK_PICTURE) s = lib_load_picture(j->path, THUMB_PX, THUMB_PX);
			else if (j->kind == MK_VIDEO) {
				char *const av[] = { "ffmpegthumbnailer", "-i", j->path, "-o", cf, "-s", "256", "-t", "15%", "-c", "png", NULL };
				if (run_quiet(av) == 0) s = lib_load_picture(cf, THUMB_PX, THUMB_PX);
			} else {
				char pic[4200], tmp[1320]; snprintf(tmp, sizeof tmp, "%s.cover.jpg", cf);
				if (find_cover(j->path, pic, sizeof pic, tmp)) s = lib_load_picture(pic, THUMB_PX, THUMB_PX);
				unlink(tmp);
			}
			if (s && (j->kind != MK_VIDEO || j->url)) cairo_surface_write_to_png(s, cf);
		}
		struct result *r = calloc(1, sizeof *r); r->type = R_THUMB; r->item = j->item; r->thumb = s; post(r);
		free(j->path); free(j->url); free(j);
	}
	return NULL;
}
cairo_surface_t *lib_thumb(struct mitem *it) {
	if (!it) return NULL;
	if (it->thumb_state == 0) {
		it->thumb_state = 1;
		if (it->kind == MK_REMOTE && !it->thumb_url) { it->thumb_state = 3; return NULL; }
		struct job *j = calloc(1, sizeof *j); j->item = it; j->path = strdup(it->path); j->kind = it->kind; j->url = it->thumb_url ? strdup(it->thumb_url) : NULL;
		pthread_mutex_lock(&job_mu);
		/* the newest request first: what is on screen now */
		j->next = jobs_head; jobs_head = j; if (!jobs_tail) jobs_tail = j;
		pthread_cond_signal(&job_cv); pthread_mutex_unlock(&job_mu);
	}
	return it->thumb;
}

/* ---------- main thread ---------- */
static struct mitem **old_items; static int n_old;     /* items of replaced libraries: kept, pages may still point at them */
static void adopt(struct mlist *dst, struct mlist *src) {
	for (int i = 0; i < dst->n; i++) { old_items = realloc(old_items, (n_old + 1) * sizeof *old_items); old_items[n_old++] = dst->v[i]; }
	mlist_free(dst); *dst = *src; memset(src, 0, sizeof *src);
}
static int cmp_name(const void *a, const void *b) { return g_utf8_collate((*(struct mitem *const *)a)->name, (*(struct mitem *const *)b)->name); }
void lib_dispatch(void) {
	uint64_t v; if (read(efd, &v, 8) < 0) {}
	pthread_mutex_lock(&res_mu); struct result *r = res_head; res_head = NULL; pthread_mutex_unlock(&res_mu);
	while (r) {
		struct result *nx = r->next;
		if (r->type == R_SCAN) {
			struct scan *sc = r->scan;
			qsort(sc->pics.v, sc->pics.n, sizeof *sc->pics.v, cmp_name); qsort(sc->vids.v, sc->vids.n, sizeof *sc->vids.v, cmp_name);
			qsort(sc->rectv.v, sc->rectv.n, sizeof *sc->rectv.v, cmp_name);
			adopt(&lib_pictures, &sc->pics); adopt(&lib_videos, &sc->vids); adopt(&lib_songs, &sc->songs); adopt(&lib_rectv, &sc->rectv);
			free(sc); lib_scanning = false; lib_generation++;
		} else if (r->type == R_THUMB) {
			r->item->thumb = r->thumb; r->item->thumb_state = r->thumb ? 2 : 3;
		}
		free(r); r = nx;
	}
	request_redraw();
}
int lib_fd(void) { return efd; }
void lib_init(void) {
	efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	for (int i = 0; i < 3; i++) { pthread_t t; pthread_create(&t, NULL, thumb_worker, NULL); pthread_detach(t); }
	lib_rescan();
}
