/* Wayhorn Media Center: the pages one browses - the picture, video and music libraries (BrowsePage.mcml: pivots,
 * the gallery, the details under it, the counter), album and movie details, settings, the search, the dialog.
 * Measured against Media Center on the Vista VM (local-assets/.work/mc-ref) in design units. */
#define _GNU_SOURCE
#include <glib.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "mc.h"
#include "mclib.h"

#define GX 224.0                     /* BrowsePage RootPadding: the gallery's left edge */
#define CMD_Y 117.0                  /* the command line's centre ("play slide show") */
#define PIV_Y 160.0                  /* the pivots' centre */

/* ---------- text helpers ---------- */
double text_baseline(cairo_t *cr, const char *font, double pt) {
	static char last[64]; static double lpt, lb;
	if (!strcmp(last, font) && lpt == pt) return lb;
	cairo_save(cr); cairo_identity_matrix(cr);
	PangoLayout *l = pango_cairo_create_layout(cr); pango_cairo_context_set_resolution(pango_layout_get_context(l), 96);
	char fd[160]; snprintf(fd, sizeof fd, "%s %.2f", font, pt);
	PangoFontDescription *d = pango_font_description_from_string(fd); pango_layout_set_font_description(l, d); pango_font_description_free(d);
	pango_layout_set_text(l, "Ag", -1); lb = pango_layout_get_baseline(l) / (double)PANGO_SCALE; g_object_unref(l); cairo_restore(cr);
	snprintf(last, sizeof last, "%s", font); lpt = pt; return lb;
}
/* text whose centre line (half its line height) sits at cy */
static double text_mid(cairo_t *cr, const char *font, double pt, const char *s, double x, double cy, double maxw, int align, const double rgb[3], double a) {
	int w, h; text_size(cr, font, pt, "Ag", &w, &h);
	return draw_text_w(cr, font, pt, s, x, cy - h / 2.0, maxw, align, rgb, a);
}
void draw_page_title(cairo_t *cr, const char *title, double alpha) {
	/* BrowseMainTitle: Light 48, MediumBlue, right-aligned 56 from the right, its baseline at 102 (VM) */
	double b = text_baseline(cr, F_LIGHT, 48);
	draw_text_w(cr, F_LIGHT, 48, title, DW - 56, 102 - b, DW - 280, 2, mediumblue, 0.55 * alpha);
}
void draw_corner_title(cairo_t *cr, const char *title, double alpha) {
	/* "settings", "now playing", "album details": Light 30 at the top left, baseline 82 (VM) */
	double b = text_baseline(cr, F_LIGHT, 30);
	draw_text_w(cr, F_LIGHT, 30, title, 38, 82 - b, 600, 0, lightblue, 0.65 * alpha);
}
void draw_btn(cairo_t *cr, int state, double x, double y, double w, double h, double alpha) {
	static const int g[4] = { 20, 12, 20, 10 };                  /* Common.Button.Left.* SplitX 20,231 SplitY 12,41 of 251 x 51 */
	if (state == 1) { draw_nine(cr, img("Common.Button.Left.Focus"), g, x, y, w, h, alpha); draw_nine(cr, img("Common.Button.Left.FocusOverlay"), g, x, y, w, h, alpha); }
	else draw_nine(cr, img(state == 2 ? "Common.Button.Dormant.Full" : "Common.Button.NoFocus.Full"), g, x, y, w, h, alpha);
}
void draw_button_list(cairo_t *cr, const char *const *labels, int n, int focus, bool focused, double x, double y, double w, double pitch, int hit_base, double alpha) {
	static const int g[4] = { 7, 7, 7, 7 };
	for (int i = 0; i < n; i++) {
		double cy = y + i * pitch;
		if (i == focus && focused) draw_btn(cr, 1, x, cy - 24, w, 48, alpha);
		else if (i == focus) draw_btn(cr, 2, x, cy - 24, w, 48, alpha * 0.6);
		text_mid(cr, F_REG, 21, labels[i], x + 9, cy, w - 18, 0, offwhite, alpha);
		if (hit_base) add_hit(x, cy - pitch / 2, w, pitch, hit_base + i);
	}
}

/* ---------- entries of a gallery ---------- */
enum etype { E_PIC, E_VID, E_FOLDER, E_ALBUM, E_ARTIST, E_GENRE, E_COMPOSER, E_SONG, E_GROUP, E_REC, E_REMOTE };
struct entry {
	int type; char *label, *sub1, *sub2;
	struct mitem *item;              /* the picture / video / song itself, or the one whose cover stands for it */
	struct mitem *cov[3];
	struct mlist members;
	char *path;
	time_t date;
};
static void entries_free(struct entry *e, int n) {
	for (int i = 0; i < n; i++) { free(e[i].label); free(e[i].sub1); free(e[i].sub2); free(e[i].path); mlist_free(&e[i].members); }
	free(e);
}
enum bkind { K_PICLIB, K_PICFOLDER, K_VIDLIB, K_VIDFOLDER, K_GROUP, K_MUSIC, K_MUSICSUB, K_RECTV, K_REMOTE };
enum bmode { BM_GRID3, BM_ROW1, BM_SQUARE1, BM_LIST, BM_GRID5, BM_SQUARE3, BM_POSTER2 };
struct bpage {
	int kind; char *path; struct mlist scope; int scope_kind;
	const char *pivots[8]; int npiv, piv, prev_piv; double piv_t0;
	const char *cmd;
	struct entry *e; int n, cap;
	int mode, focus, area;           /* area: 0 gallery, 1 pivots, 2 the command */
	double scroll, scroll_from, scroll_to, scroll_t0;
	double focus_t0; int prev_focus;
	int wrapk;                       /* which turn of the wrapped gallery holds the focus */
	int view;                        /* the context menu's View Small (1) / View List (2) */
	struct page *self;               /* K_REMOTE: filled from elsewhere, opened through these */
	void (*ropen)(struct page *, int, void *); void (*rpivot)(struct page *, int, void *); void (*rcmd)(struct page *, void *); void *ru; int rmode; void (*rfree)(void *);
	const char *rctx_l[6]; int rctx_n; void (*rctx)(struct page *, int index, int which, void *u);   /* K_REMOTE: its own More Info entries */
	int gen;
	char filter[256]; int filter_type;   /* K_MUSICSUB: the artist / genre / composer */
	char empty[200];
};
static struct entry *eadd(struct bpage *b) {
	if (b->n == b->cap) { b->cap = b->cap ? b->cap * 2 : 64; b->e = realloc(b->e, b->cap * sizeof *b->e); }
	struct entry *e = &b->e[b->n++]; memset(e, 0, sizeof *e); return e;
}
static int cmp_label(const void *a, const void *b) { return g_utf8_collate(((const struct entry *)a)->label, ((const struct entry *)b)->label); }
static int cmp_date_desc(const void *a, const void *b) { time_t x = ((const struct entry *)a)->date, y = ((const struct entry *)b)->date; return x < y ? 1 : x > y ? -1 : 0; }
static int cmp_date_asc(const void *a, const void *b) { return -cmp_date_desc(a, b); }
static void fmt_date(time_t t, char *b, size_t n) { struct tm tm; localtime_r(&t, &tm); strftime(b, n, "%x", &tm); }
static char *items_text(int n, const char *one, const char *many) { char b[64]; snprintf(b, sizeof b, "%d %s", n, n == 1 ? one : many); return strdup(b); }
static void entry_from_item(struct entry *e, struct mitem *it) {
	e->type = it->kind == MK_PICTURE ? E_PIC : it->kind == MK_VIDEO ? E_VID : E_SONG; e->item = it; e->label = strdup(it->name); e->date = it->date;
	char d[64]; fmt_date(it->date, d, sizeof d); e->sub1 = strdup(d);
}
/* a group (folder, tag, month): its members and the first three as its picture */
static struct entry *group_get(struct bpage *b, GHashTable *idx, const char *key, int type, const char *label) {
	struct entry *e = g_hash_table_lookup(idx, key);
	if (e) return e;
	e = eadd(b); e->type = type; e->label = strdup(label); e->path = strdup(key);
	g_hash_table_insert(idx, g_strdup(key), GINT_TO_POINTER(b->n));
	return e;
}
static void groups_finish(struct bpage *b, int from, const char *one, const char *many) {
	for (int i = from; i < b->n; i++) {
		struct entry *e = &b->e[i];
		if (e->type != E_FOLDER && e->type != E_GROUP) continue;
		for (int k = 0; k < 3 && k < e->members.n; k++) e->cov[k] = e->members.v[k];
		e->item = e->members.n ? e->members.v[0] : NULL;
		time_t newest = 0; for (int k = 0; k < e->members.n; k++) if (e->members.v[k]->date > newest) newest = e->members.v[k]->date;
		e->date = newest; char d[64]; fmt_date(newest, d, sizeof d); free(e->sub1); e->sub1 = strdup(d);
		free(e->sub2); e->sub2 = items_text(e->members.n, one, many);
	}
}
/* folders and loose files directly under `dir` (or under each library root when dir is NULL) */
static void build_folders(struct bpage *b, struct mlist *src, const char *dir, int root_kind) {
	char roots[16][1024]; int nr = 0;
	if (dir) { snprintf(roots[0], 1024, "%s", dir); nr = 1; } else nr = lib_roots(root_kind, roots, 16);
	GHashTable *idx = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	int from = b->n;
	for (int i = 0; i < src->n; i++) {
		struct mitem *it = src->v[i];
		for (int r = 0; r < nr; r++) {
			size_t l = strlen(roots[r]);
			if (strncmp(it->path, roots[r], l) || it->path[l] != '/') continue;
			const char *rest = it->path + l + 1, *sl = strchr(rest, '/');
			if (!sl) { entry_from_item(eadd(b), it); break; }
			char key[4096]; snprintf(key, sizeof key, "%s/%.*s", roots[r], (int)(sl - rest), rest);
			char lab[1024]; snprintf(lab, sizeof lab, "%.*s", (int)(sl - rest), rest);
			int ix = GPOINTER_TO_INT(g_hash_table_lookup(idx, key));
			struct entry *e = ix ? &b->e[ix - 1] : group_get(b, idx, key, E_FOLDER, lab);
			mlist_add(&e->members, it);
			break;
		}
	}
	g_hash_table_destroy(idx);
	groups_finish(b, from, "item", "items");
	/* folders first, then the files, each by name */
	int nf = 0; for (int i = from; i < b->n; i++) if (b->e[i].type == E_FOLDER) { struct entry t = b->e[from + nf]; b->e[from + nf] = b->e[i]; b->e[i] = t; nf++; }
	qsort(b->e + from, nf, sizeof *b->e, cmp_label); qsort(b->e + from + nf, b->n - from - nf, sizeof *b->e, cmp_label);
}
static void build_by_month(struct bpage *b, struct mlist *src) {
	GHashTable *idx = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (int i = 0; i < src->n; i++) {
		struct tm tm; localtime_r(&src->v[i]->date, &tm); char key[16]; snprintf(key, sizeof key, "%04d-%02d", tm.tm_year + 1900, tm.tm_mon + 1);
		char lab[64]; lib_month(src->v[i]->date, lab, sizeof lab);
		int ix = GPOINTER_TO_INT(g_hash_table_lookup(idx, key));
		struct entry *e = ix ? &b->e[ix - 1] : group_get(b, idx, key, E_GROUP, lab);
		mlist_add(&e->members, src->v[i]);
	}
	g_hash_table_destroy(idx);
	groups_finish(b, 0, "item", "items");
	qsort(b->e, b->n, sizeof *b->e, cmp_date_desc);
}
static void build_by_tag(struct bpage *b, struct mlist *src) {
	GHashTable *idx = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (int i = 0; i < src->n; i++) {
		if (!src->v[i]->tags) continue;
		char *cp = strdup(src->v[i]->tags);
		for (char *t = strtok(cp, ";"); t; t = strtok(NULL, ";")) {
			if (!*t || strchr(t, '/')) continue;
			char key[300]; snprintf(key, sizeof key, "%s", t); for (char *c = key; *c; c++) *c = (char)g_ascii_tolower(*c);
			int ix = GPOINTER_TO_INT(g_hash_table_lookup(idx, key));
			struct entry *e = ix ? &b->e[ix - 1] : group_get(b, idx, key, E_GROUP, t);
			mlist_add(&e->members, src->v[i]);
		}
		free(cp);
	}
	g_hash_table_destroy(idx);
	groups_finish(b, 0, "item", "items");
	qsort(b->e, b->n, sizeof *b->e, cmp_label);
}
static void build_items(struct bpage *b, struct mlist *src, bool by_date) {
	for (int i = 0; i < src->n; i++) entry_from_item(eadd(b), src->v[i]);
	qsort(b->e, b->n, sizeof *b->e, by_date ? cmp_date_asc : cmp_label);
}
/* music: albums (by album and album artist), artists, genres, composers, songs */
static const char *or_unknown(const char *s, const char *u) { return s && *s ? s : u; }
static int cmp_track(const void *a, const void *b) { const struct mitem *x = *(struct mitem *const *)a, *y = *(struct mitem *const *)b; return x->track != y->track ? x->track - y->track : g_utf8_collate(x->title, y->title); }
static void album_finish(struct entry *e) {
	qsort(e->members.v, e->members.n, sizeof *e->members.v, cmp_track);
	int len = 0, year = 0; for (int k = 0; k < e->members.n; k++) { len += e->members.v[k]->length; if (e->members.v[k]->year) year = e->members.v[k]->year; }
	char l[32], b[96]; lib_fmt_length(len, l, sizeof l);
	if (year) snprintf(b, sizeof b, "%d %s   %s   %d", e->members.n, e->members.n == 1 ? "track" : "tracks", l, year); else snprintf(b, sizeof b, "%d %s   %s", e->members.n, e->members.n == 1 ? "track" : "tracks", l);
	free(e->sub2); e->sub2 = strdup(b); e->item = e->members.n ? e->members.v[0] : NULL;
}
static bool song_matches(struct bpage *b, struct mitem *s) {
	if (b->kind != K_MUSICSUB) return true;
	const char *v = b->filter_type == E_ARTIST ? or_unknown(s->artist, "Unknown Artist") : b->filter_type == E_GENRE ? or_unknown(s->genre, "Unknown Genre") : or_unknown(s->composer, "Unknown Composer");
	return !strcmp(v, b->filter);
}
static void build_albums(struct bpage *b) {
	GHashTable *idx = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (int i = 0; i < lib_songs.n; i++) {
		struct mitem *s = lib_songs.v[i]; if (!song_matches(b, s)) continue;
		const char *al = or_unknown(s->album, "Unknown Album"), *ar = or_unknown(s->artist, "Unknown Artist");
		char key[1100]; snprintf(key, sizeof key, "%s\x1f%s", al, *s->album ? "" : ar);
		int ix = GPOINTER_TO_INT(g_hash_table_lookup(idx, key));
		struct entry *e = ix ? &b->e[ix - 1] : group_get(b, idx, key, E_ALBUM, al);
		if (!e->sub1) e->sub1 = strdup(ar); else if (strcmp(e->sub1, ar) && strcmp(e->sub1, "Various Artists")) { free(e->sub1); e->sub1 = strdup("Various Artists"); }
		mlist_add(&e->members, s);
	}
	g_hash_table_destroy(idx);
	for (int i = 0; i < b->n; i++) album_finish(&b->e[i]);
	qsort(b->e, b->n, sizeof *b->e, cmp_label);
}
static void build_music_groups(struct bpage *b, int type) {
	GHashTable *idx = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (int i = 0; i < lib_songs.n; i++) {
		struct mitem *s = lib_songs.v[i];
		const char *v = type == E_ARTIST ? or_unknown(s->artist, "Unknown Artist") : type == E_GENRE ? or_unknown(s->genre, "Unknown Genre") : or_unknown(s->composer, NULL);
		if (!v) continue;
		int ix = GPOINTER_TO_INT(g_hash_table_lookup(idx, v));
		struct entry *e = ix ? &b->e[ix - 1] : group_get(b, idx, v, type, v);
		mlist_add(&e->members, s);
	}
	g_hash_table_destroy(idx);
	for (int i = 0; i < b->n; i++) {
		struct entry *e = &b->e[i]; e->item = e->members.v[0];
		GHashTable *al = g_hash_table_new(g_str_hash, g_str_equal); int na = 0;
		for (int k = 0; k < e->members.n; k++) if (!g_hash_table_contains(al, e->members.v[k]->album)) { g_hash_table_add(al, e->members.v[k]->album); if (na < 3) e->cov[na] = e->members.v[k]; na++; }
		g_hash_table_destroy(al);
		e->sub1 = items_text(na, "album", "albums"); e->sub2 = items_text(e->members.n, "song", "songs");
	}
	qsort(b->e, b->n, sizeof *b->e, cmp_label);
}
static void build_songs(struct bpage *b) {
	for (int i = 0; i < lib_songs.n; i++) {
		struct mitem *s = lib_songs.v[i]; if (!song_matches(b, s)) continue;
		struct entry *e = eadd(b); e->type = E_SONG; e->item = s; e->label = strdup(s->title); e->sub1 = strdup(or_unknown(s->artist, "Unknown Artist"));
		char l[32]; lib_fmt_length(s->length, l, sizeof l); e->sub2 = strdup(l);
	}
	qsort(b->e, b->n, sizeof *b->e, cmp_label);
}
static void build_rectv(struct bpage *b) {
	for (int i = 0; i < lib_rectv.n; i++) {
		struct entry *e = eadd(b); entry_from_item(e, lib_rectv.v[i]); e->type = E_REC;
		struct tm tm; localtime_r(&e->date, &tm); char d[64]; strftime(d, sizeof d, "%a %-d %b", &tm); free(e->sub1); e->sub1 = strdup(d);
	}
	qsort(b->e, b->n, sizeof *b->e, b->piv == 0 ? cmp_date_desc : cmp_label);
}
static void bpage_build(struct bpage *b) {
	if (b->kind == K_REMOTE) { b->gen = lib_generation; b->mode = b->view == 2 ? BM_LIST : b->rmode; return; }
	if (b->e) entries_free(b->e, b->n);
	b->e = NULL; b->n = b->cap = 0; b->gen = lib_generation;
	const char *pv = b->npiv ? b->pivots[b->piv] : "";
	switch (b->kind) {
	case K_PICLIB:
		if (!strcmp(pv, "folders")) { b->mode = BM_ROW1; build_folders(b, &lib_pictures, NULL, ROOT_PICTURES); }
		else if (!strcmp(pv, "tags")) { b->mode = BM_ROW1; build_by_tag(b, &lib_pictures); }
		else { b->mode = BM_ROW1; build_by_month(b, &lib_pictures); }
		snprintf(b->empty, sizeof b->empty, lib_scanning ? "Looking for pictures..." : "There are no pictures in the picture library. Add a folder in Settings > Library Setup.");
		break;
	case K_VIDLIB:
		if (!strcmp(pv, "folders")) { b->mode = BM_GRID3; build_folders(b, &lib_videos, NULL, ROOT_VIDEOS); }
		else { b->mode = BM_ROW1; build_by_month(b, &lib_videos); }
		snprintf(b->empty, sizeof b->empty, lib_scanning ? "Looking for videos..." : "There are no videos in the video library. Add a folder in Settings > Library Setup.");
		break;
	case K_PICFOLDER: case K_VIDFOLDER: {
		b->mode = BM_GRID3;
		struct bpage tmp = { 0 }; build_folders(&tmp, b->kind == K_PICFOLDER ? &lib_pictures : &lib_videos, b->path, 0);
		if (!strcmp(pv, "by date")) qsort(tmp.e, tmp.n, sizeof *tmp.e, cmp_date_asc);
		b->e = tmp.e; b->n = tmp.n; b->cap = tmp.cap;
		break; }
	case K_GROUP: b->mode = BM_GRID3; build_items(b, &b->scope, !strcmp(pv, "by date")); break;
	case K_MUSIC: case K_MUSICSUB:
		if (!strcmp(pv, "albums")) { b->mode = BM_SQUARE1; build_albums(b); }
		else if (!strcmp(pv, "artists")) { b->mode = BM_SQUARE1; build_music_groups(b, E_ARTIST); }
		else if (!strcmp(pv, "genres")) { b->mode = BM_SQUARE1; build_music_groups(b, E_GENRE); }
		else if (!strcmp(pv, "composers")) { b->mode = BM_SQUARE1; build_music_groups(b, E_COMPOSER); }
		else { b->mode = BM_LIST; build_songs(b); }
		snprintf(b->empty, sizeof b->empty, lib_scanning ? "Looking for music..." : "There is no music in the music library. Add a folder in Settings > Library Setup.");
		break;
	case K_RECTV: b->mode = BM_ROW1; build_rectv(b);
		snprintf(b->empty, sizeof b->empty, "There are no recorded TV programs. Recordings of live TV go to the Recorded TV folder (Settings > Library Setup).");
		break;
	}
	/* View Small: the next smaller gallery; View List: a list */
	if (b->view == 2) b->mode = BM_LIST;
	else if (b->view == 1) b->mode = b->mode == BM_GRID3 ? BM_GRID5 : b->mode == BM_ROW1 ? BM_GRID3 : b->mode == BM_SQUARE1 ? BM_SQUARE3 : b->mode;
	if (b->mode == BM_LIST) for (int i = 0; i < b->n; i++) if (!b->e[i].sub2 && b->e[i].type == E_ALBUM) b->e[i].sub2 = strdup("");
	if (b->focus >= b->n) b->focus = b->n ? b->n - 1 : 0;
	b->prev_focus = b->focus;
}

/* ---------- gallery geometry ---------- */
struct geo { double cw, ch, gap, top; int rows; };
static struct geo geom(struct bpage *b) {
	switch (b->mode) {
	case BM_GRID3: return (struct geo){ 162, 122, 2, 203, 3 };    /* ThumbSize 122 high, 4:3 (VM) */
	case BM_ROW1: return (struct geo){ 202, 152, 2, 244, 1 };     /* 1 row: 152 high, 4:3 */
	case BM_SQUARE1: return (struct geo){ 152, 152, 2, 244, 1 };  /* album covers */
	case BM_GRID5: return (struct geo){ 96, 72, 2, 203, 5 };      /* View Small: ThumbSize 72, 5 rows */
	case BM_SQUARE3: return (struct geo){ 122, 122, 2, 203, 3 };
	case BM_POSTER2: return (struct geo){ 112, 168, 4, 203, 2 };   /* movie posters, 2:3 (Browse.NoImage2RowPoster) */
	default: return (struct geo){ 640, 37, 0, 203, 10 };
	}
}
static double col_x(struct bpage *b, int col) { struct geo g = geom(b); return GX + col * (g.cw + g.gap); }
/* gallery targets: their own range, the turn of a wrapped gallery (relative to the focus's) in the high digits */
#define GAL_HIT(i, k) (HIT_PAGE + 100000 + (i) + ((k) + 4) * 10000000)
static bool is_gal_hit(int h) { return h >= HIT_PAGE + 100000; }
static int gal_i(int h) { return (h - HIT_PAGE - 100000) % 10000000; }
static int gal_k(int h) { return (h - HIT_PAGE - 100000) / 10000000 - 4; }
static int ncols(struct bpage *b) { struct geo g = geom(b); return (b->n + g.rows - 1) / g.rows; }
/* Repeat="WhenTooBig", RepeatGap 70: a gallery wider than the screen goes round, the last column 70 before the first */
static bool wraps(struct bpage *b) { struct geo g = geom(b); return b->mode != BM_LIST && ncols(b) * (g.cw + g.gap) > DW - GX; }
static double period(struct bpage *b) { struct geo g = geom(b); return ncols(b) * (g.cw + g.gap) - g.gap + 70; }
static double cur_scroll(struct bpage *b, double now) { double u = ease_in(seg(now, b->scroll_t0, 0.35), 2); return lerp(b->scroll_from, b->scroll_to, u); }
static void ensure_visible(struct bpage *b, double now) {
	struct geo g = geom(b);
	if (b->mode == BM_LIST) {
		double y = b->focus * g.ch, s = b->scroll_to;
		if (y < s) s = y; if (y + g.ch > s + 9 * g.ch) s = y + g.ch - 9 * g.ch;
		if (s != b->scroll_to) { b->scroll_from = cur_scroll(b, now); b->scroll_to = s; b->scroll_t0 = now; }
		return;
	}
	int col = b->focus / g.rows; bool wr = wraps(b);
	double x = col_x(b, col) - GX + (wr ? b->wrapk * period(b) : 0), s = b->scroll_to;
	double right = DW - 140 - GX;                                /* the focus keeps clear of the right edge (EndPadding) */
	if (x - s < 0) s = x;
	if (x - s + g.cw > right) s = x + g.cw - right;
	if (s < 0 && !wr) s = 0;
	if (s != b->scroll_to) { b->scroll_from = cur_scroll(b, now); b->scroll_to = s; b->scroll_t0 = now; }
}

/* ---------- drawing ---------- */
static void draw_composite(cairo_t *cr, struct entry *e, double x, double y, double w, double h, double a) {
	/* a folder: the first picture large on the left, two small ones stacked on the right (VM) */
	cairo_surface_t *t0 = e->cov[0] ? lib_thumb(e->cov[0]) : NULL, *t1 = e->cov[1] ? lib_thumb(e->cov[1]) : NULL, *t2 = e->cov[2] ? lib_thumb(e->cov[2]) : NULL;
	cairo_set_source_rgba(cr, 0.12, 0.30, 0.52, a); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
	double bw = w * 0.64;
	if (t0) draw_img_fit(cr, t0, x, y, t1 ? bw - 1 : w, h, a, true);
	if (t1) draw_img_fit(cr, t1, x + bw + 1, y, w - bw - 1, t2 ? h / 2 - 1 : h, a, true);
	if (t2) draw_img_fit(cr, t2, x + bw + 1, y + h / 2 + 1, w - bw - 1, h / 2 - 1, a, true);
	if (!t0) { cairo_surface_t *ni = img(e->members.n && e->members.v[0]->kind == MK_SONG ? "Browse.Audio.NoImage" : "Browse.NoImage1Row4x3"); draw_img(cr, ni, x, y, w, h, a); }
}
static void draw_label_band(cairo_t *cr, const char *s, double x, double y, double w, double h, double a, double pt) {
	/* the folder's name on a blue band across the bottom of its picture (VM) */
	double bh = pt * 1.9;
	cairo_set_source_rgba(cr, 0.27, 0.55, 0.78, 0.92 * a); cairo_rectangle(cr, x, y + h - bh, w, bh); cairo_fill(cr);
	text_mid(cr, F_REG, pt, s, x + 7, y + h - bh / 2, w - 12, 0, offwhite, a);
}
static void draw_tile(cairo_t *cr, struct bpage *b, struct entry *e, double x, double y, double w, double h, double a, bool focus) {
	cairo_surface_t *t = NULL;
	switch (e->type) {
	case E_PIC: case E_VID: case E_REC:
		t = lib_thumb(e->item);
		if (t) draw_img_fit(cr, t, x, y, w, h, a, true);
		else {
			draw_img(cr, img(b->mode == BM_GRID3 ? "Browse.NoImage3Row4x3" : "Browse.NoImage1Row4x3"), x, y, w, h, a);
			if (e->type != E_PIC) { char up[256]; snprintf(up, sizeof up, "%s", e->label); for (char *c = up; *c; c++) *c = (char)g_ascii_toupper(*c);
				draw_text_box(cr, F_REG, 11, up, x + 6, y + h / 2 - 12, w - 12, 2, darkblue, a); }
		}
		if (e->type != E_PIC && t) { cairo_surface_t *vi = img("Browse.VideoItem"); if (focus) draw_img(cr, vi, x + w - iw(vi) * 0.6 - 4, y + h - ih(vi) * 0.6 - 4, iw(vi) * 0.6, ih(vi) * 0.6, a); }
		break;
	case E_FOLDER: case E_GROUP:
		draw_composite(cr, e, x, y, w, h, a);
		if (b->mode != BM_GRID3 || e->type == E_FOLDER) draw_label_band(cr, e->label, x, y, w, h, a, b->mode == BM_GRID3 ? 11 : 13);
		break;
	case E_REMOTE:
		t = e->item ? lib_thumb(e->item) : NULL;
		if (t) draw_img_fit(cr, t, x, y, w, h, a, true);
		else { draw_img(cr, img(b->mode == BM_POSTER2 ? "Browse.NoImage2RowPoster" : b->mode == BM_SQUARE1 ? "Browse.Audio.NoImage" : "Browse.NoImage1Row4x3"), x, y, w, h, a);
			draw_text_box(cr, F_REG, 12, e->label, x + 6, y + h / 2 - 12, w - 12, 3, darkblue, a); }
		break;
	case E_ALBUM:
		t = e->item ? lib_thumb(e->item) : NULL;
		if (t) draw_img_fit(cr, t, x, y, w, h, a, true); else draw_img(cr, img("Browse.Audio.NoImage"), x, y, w, h, a);
		break;
	case E_ARTIST: case E_GENRE: case E_COMPOSER: {
		/* the covers of the first albums, fanned out as a stack */
		int nc = 0; for (int k = 0; k < 3; k++) if (e->cov[k]) nc++;
		for (int k = nc - 1; k >= 0; k--) {
			double o = k * 10; cairo_surface_t *ct = lib_thumb(e->cov[k]);
			if (ct) draw_img_fit(cr, ct, x + o, y + o * 0.6, w - 2 * 10 * (nc - 1) + 10 * (nc - 1) - o * 0, h - 10 * (nc - 1), a * (k ? 0.7 : 1), true);
			else draw_img(cr, img("Browse.Audio.NoImage"), x + o, y + o * 0.6, w - 10 * (nc - 1), h - 10 * (nc - 1), a);
		}
		break; }
	default: break;
	}
}
static void draw_pivots(cairo_t *cr, struct bpage *b, double now, double a) {
	if (!b->npiv) return;
	bool rowf = b->area == 1;
	int fw, fh; text_size(cr, F_SEMI, 22, b->pivots[b->piv], &fw, &fh);
	/* the pivots slide when the choice changes (0.25 s) */
	double slide = 0; if (now - b->piv_t0 < 0.25 && b->prev_piv != b->piv) { int pw, ph; text_size(cr, F_REG, 18, b->pivots[b->prev_piv], &pw, &ph); slide = (b->prev_piv < b->piv ? 1 : -1) * (pw + 65) * (1 - ease_in((now - b->piv_t0) / 0.25, 2)); }
	double x = GX + slide;
	text_mid(cr, F_SEMI, 22, b->pivots[b->piv], x, PIV_Y, 0, 0, offwhite, a);
	add_hit(x, PIV_Y - 18, fw, 36, HIT_PAGE + 900 + b->piv);
	if (b->npiv > 1) {
		cairo_surface_t *la = img(rowf ? "Pivot.Arrow.Left" : "Pivot.Arrow.Left.NoFocus"), *ra = img(rowf ? "Pivot.Arrow.Right" : "Pivot.Arrow.Right.NoFocus");
		draw_img(cr, la, x - 10 - iw(la), PIV_Y - ih(la) / 2.0 + 1, iw(la), ih(la), a);
		draw_img(cr, ra, x + fw + 10, PIV_Y - ih(ra) / 2.0 + 1, iw(ra), ih(ra), a);
	}
	const double *col = rowf ? lightblue : mediumblue;
	double rx = x + fw + 65;                                     /* the following ones to the right (the list does not wrap: VM) */
	for (int i = b->piv + 1; i < b->npiv && rx < DW; i++) {
		int w, h; text_size(cr, F_REG, 18, b->pivots[i], &w, &h);
		text_mid(cr, F_REG, 18, b->pivots[i], rx, PIV_Y, 0, 0, col, a); add_hit(rx, PIV_Y - 18, w, 36, HIT_PAGE + 900 + i); rx += w + 65;
	}
	double lx = x - 65;                                          /* the ones before to the left, fading towards the edge */
	for (int i = b->piv - 1; i >= 0 && lx > 0; i--) {
		int w, h; text_size(cr, F_REG, 18, b->pivots[i], &w, &h); lx -= w;
		text_mid(cr, F_REG, 18, b->pivots[i], lx, PIV_Y, 0, 0, col, a * clamp01((lx + w) / 80.0)); add_hit(lx, PIV_Y - 18, w, 36, HIT_PAGE + 900 + i); lx -= 65;
	}
}
static void draw_command(cairo_t *cr, struct bpage *b, double a) {
	if (!b->cmd) return;
	bool f = b->area == 2;
	int w, h; text_size(cr, f ? F_SEMI : F_REG, 18, b->cmd, &w, &h);
	if (f) { static const int g[4] = { 7, 7, 7, 7 }; draw_btn(cr, 1, GX - 42, CMD_Y - 18, w + 67, 36, a); }
	cairo_surface_t *ic = img(f ? "Browse.Cmd.Play.Focus" : "Browse.Cmd.Play");
	draw_img(cr, ic, GX - 7 - iw(ic), CMD_Y - ih(ic) / 2.0, iw(ic), ih(ic), a);
	text_mid(cr, f ? F_SEMI : F_REG, 18, b->cmd, GX, CMD_Y, 0, 0, f ? offwhite : mediumblue, a);
	add_hit(GX - 40, CMD_Y - 18, w + 60, 36, HIT_PAGE + 950);
}
static void draw_details(cairo_t *cr, struct bpage *b, double a) {
	if (b->area != 0 || b->focus >= b->n || b->mode == BM_LIST) return;
	struct entry *e = &b->e[b->focus];
	double y = b->mode == BM_ROW1 || b->mode == BM_SQUARE1 ? 457 : b->mode == BM_POSTER2 ? 592 : 590;
	if (b->kind == K_PICLIB && b->mode == BM_ROW1 && e->type == E_FOLDER) {   /* "Public Pictures : Sample Pictures" */
		const char *p = e->path ? e->path : ""; const char *sl = strrchr(p, '/'); char parent[256] = "";
		if (sl && sl > p) { const char *ps = sl - 1; while (ps > p && *ps != '/') ps--; snprintf(parent, sizeof parent, "%.*s", (int)(sl - ps - 1), ps + 1); }
		char t[600]; snprintf(t, sizeof t, "%s   :   %s", parent, e->label);
		draw_text_w(cr, F_SEMI, 20, t, GX, y, 700, 0, offwhite, a);
	} else draw_text_w(cr, F_SEMI, 20, e->label, GX, y, 700, 0, offwhite, a);
	char line[300] = "";
	if (e->type == E_ALBUM) { draw_text_w(cr, F_REG, 18, e->sub1, GX, y + 36, 700, 0, lightblue, a); draw_text_w(cr, F_REG, 18, e->sub2, GX, y + 71, 700, 0, lightblue, a); return; }
	if (e->sub2) snprintf(line, sizeof line, "%s   %s", e->sub1 ? e->sub1 : "", e->sub2); else snprintf(line, sizeof line, "%s", e->sub1 ? e->sub1 : "");
	draw_text_w(cr, F_REG, 18, line, GX, y + 37, 700, 0, lightblue, a);
}
static void draw_counter(cairo_t *cr, struct bpage *b, double a) {
	if (!b->n) return;
	char n1[16], n2[16]; snprintf(n1, sizeof n1, "%d", b->focus + 1); snprintf(n2, sizeof n2, "%d", b->n);
	int w2, h; text_size(cr, F_SEMI, 18, n2, &w2, &h); int w1; text_size(cr, F_SEMI, 18, n1, &w1, &h);
	double right = DW - 113, y = 670;
	draw_text(cr, F_SEMI, 18, n2, right - w2, y, lightblue, a);
	cairo_set_source_rgba(cr, C_LIGHTBLUE, a); cairo_rectangle(cr, right - w2 - 6, y + 4, 1.5, h - 6); cairo_fill(cr);
	draw_text(cr, F_SEMI, 18, n1, right - w2 - 11 - w1, y, offwhite, a);
}
static void draw_gallery(cairo_t *cr, struct bpage *b, double now, double a) {
	struct geo g = geom(b);
	double ga = b->area == 0 ? 1 : 0.35;                          /* the pivots or the command have the focus: the gallery dims */
	if (!b->n) { draw_text_box(cr, F_REG, 24, b->empty, GX, 245, 683, 6, offwhite, a); return; }
	double sc = cur_scroll(b, now);
	if (b->mode == BM_LIST) {
		cairo_save(cr); cairo_rectangle(cr, 0, g.top - 4, DW, 9 * g.ch + 8); cairo_clip(cr);
		for (int i = 0; i < b->n; i++) {
			double y = g.top + i * g.ch - sc; if (y < g.top - g.ch || y > g.top + 9 * g.ch) continue;
			struct entry *e = &b->e[i]; bool f = i == b->focus && b->area == 0;
			if (f) { static const int gg[4] = { 7, 7, 7, 7 }; draw_btn(cr, 1, GX - 9, y, 750, g.ch, a); }
			text_mid(cr, f ? F_SEMI : F_REG, 18, e->label, GX, y + g.ch / 2, 420, 0, offwhite, a * ga);
			text_mid(cr, F_REG, 18, e->sub1, GX + 440, y + g.ch / 2, 220, 0, lightblue, a * ga);
			text_mid(cr, F_REG, 18, e->sub2, GX + 735, y + g.ch / 2, 0, 2, lightblue, a * ga);
			add_hit(GX - 9, y, 750, g.ch, GAL_HIT(i, 0));
		}
		cairo_restore(cr); return;
	}
	double fe = ease_in(seg(now, b->focus_t0, 0.2), 1.5);
	int fi = -1; double fx = 0, fy = 0;
	bool wr = wraps(b); double per = wr ? period(b) : 0;
	int k0 = wr ? (int)floor((sc - (DW - GX)) / per) - 1 : 0, k1 = wr ? (int)ceil((sc + DW) / per) + 1 : 0;
	for (int k = k0; k <= k1; k++) for (int i = 0; i < b->n; i++) {
		int col = i / g.rows, row = i % g.rows;
		double x = col_x(b, col) + k * per - sc, y = g.top + row * (g.ch + g.gap);
		if (x > DW || x + g.cw < -60) continue;
		struct entry *e = &b->e[i];
		int kk = k - (wr ? b->wrapk : 0); if (kk >= -3 && kk <= 3) add_hit(x, y, g.cw, g.ch, GAL_HIT(i, kk));
		if (i == b->focus && b->area == 0 && kk == 0) { fi = i; fx = x; fy = y; continue; }
		double s = 1; if (i == b->prev_focus && b->area == 0 && kk == 0) s = lerp(1.26, 1, fe);
		cairo_save(cr); cairo_translate(cr, x + g.cw / 2, y + g.ch / 2); cairo_scale(cr, s, s); cairo_translate(cr, -(x + g.cw / 2), -(y + g.ch / 2));
		draw_tile(cr, b, e, x, y, g.cw, g.ch, a * ga * 0.85, false);
		cairo_restore(cr);
		if (b->mode == BM_SQUARE1 || (b->mode == BM_ROW1 && (e->type == E_REC || e->type == E_VID || e->type == E_PIC || e->type == E_REMOTE)))
			draw_text_box(cr, F_REG, 16, e->label, x, y + g.ch + 6, g.cw - 6, 2, offwhite, a * ga);
	}
	if (fi >= 0) {                                               /* the focused tile last: 1.26x, its frame and shadow */
		struct entry *e = &b->e[fi]; double s = lerp(1, 1.26, fe);
		double w = g.cw * s, h = g.ch * s, x = fx + g.cw / 2 - w / 2, y = fy + g.ch / 2 - h / 2;
		if (g.rows > 1) { int row = fi % g.rows; if (row == 0) y += (h - g.ch) / 2 * 0.6; else if (row == g.rows - 1) y -= (h - g.ch) / 2 * 0.6; }   /* Top / BottomThumbGainMarginShift */
		draw_shadow(cr, x - 6, y - 6, w + 12, h + 12, a * 0.8);
		cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, s, s); cairo_translate(cr, -x, -y);
		draw_tile(cr, b, e, x, y, g.cw, g.ch, a, true);
		cairo_restore(cr);
		draw_focus_frame(cr, x, y, w, h, a);
		if (b->mode == BM_SQUARE1 || (b->mode == BM_ROW1 && (e->type == E_REC || e->type == E_VID || e->type == E_PIC))) {}
	}
}
static void bpage_draw(cairo_t *cr, struct page *p, double now) {
	struct bpage *b = p->d;
	if (b->gen != lib_generation) { int f = b->focus; bpage_build(b); b->focus = f < b->n ? f : 0; }
	draw_page_title(cr, p->title, 1);
	draw_command(cr, b, 1);
	draw_pivots(cr, b, now, 1);
	draw_gallery(cr, b, now, 1);
	draw_details(cr, b, 1);
	draw_counter(cr, b, 1);
}

/* ---------- the context menu (Ctrl+D, right click): what can be done with the item, then the page's views ---------- */
void open_burn(void);
static void set_focus(struct bpage *b, int f, double now);
enum cact { C_DETAILS, C_DELETE, C_PLAY, C_QUEUE, C_BURN, C_SLIDESHOW, C_OPEN, C_VIEWSMALL, C_VIEWLIST, C_LIBSETUP, C_SETTINGS, C_REMOTE0 = 100 };
struct ctx { struct page *owner; int entry; struct { const char *label; int act; } it[12]; int n, nspec, focus; double ax, acy; };
static void ctx_draw(cairo_t *cr, struct page *p, double now) {
	struct ctx *c = p->d;
	double w = 284, h = 14 * 2 + c->n * 51 + (c->nspec && c->nspec < c->n ? 6 : 0);
	double x = c->ax + 12, y = c->acy - h / 2;
	if (x + w > DW - 20) x = DW - 20 - w; if (y < 20) y = 20; if (y + h > 748) y = 748 - h;
	double a = clamp01((now - p->t0) / 0.2), sc = lerp(0.9, 1, ease_in(a, 2));
	cairo_save(cr); cairo_translate(cr, x + w / 2, y + h / 2); cairo_scale(cr, sc, sc); cairo_translate(cr, -(x + w / 2), -(y + h / 2));
	draw_shadow(cr, x - 4, y - 4, w + 8, h + 8, a);
	draw_img(cr, img("ContextMenu.Background"), x, y, w, h, a);
	static const int og[4] = { 4, 4, 4, 4 }; draw_nine(cr, img("Overlays.Outline"), og, x - 3, y - 3, w + 6, h + 6, a);
	double iy = y + 14;
	for (int i = 0; i < c->n; i++) {
		if (i == c->nspec && c->nspec) {                         /* the page's own commands below, on a darker band (VM) */
			iy += 6; draw_img(cr, img("ContextMenu.Button.NoFocus"), x + 4, iy, w - 8, (c->n - i) * 51 + 6, a * 0.55);
		} else if (i) { cairo_set_source_rgba(cr, 1, 1, 1, 0.08 * a); cairo_rectangle(cr, x + 16, iy, w - 32, 1); cairo_fill(cr); }
		double cy = iy + 51 / 2.0;
		if (i == c->focus) draw_btn(cr, 1, x + 16, cy - 24, w - 32, 48, a);
		int tw, th; text_size(cr, F_SEMI, 20.5, c->it[i].label, &tw, &th);
		draw_text_w(cr, F_SEMI, 20.5, c->it[i].label, x + 33, cy - th / 2.0, w - 50, 0, offwhite, a);
		add_hit(x + 10, iy, w - 20, 51, HIT_PAGE + i);
		iy += 51;
	}
	cairo_restore(cr);
}
static void ctx_close(struct page *p) { (void)p; page_pop(); }
static void entry_deleted(int choice, void *u);
static void open_picture_details(struct bpage *b, int i);
static void ctx_run(struct page *p) {
	struct ctx *c = p->d; struct bpage *b = c->owner->d; int act = c->it[c->focus].act, i = c->entry;
	sound("select_a"); ctx_close(p);
	struct entry *e = i >= 0 && i < b->n ? &b->e[i] : NULL;
	if (act >= C_REMOTE0) { if (b->rctx) b->rctx(b->self, i, act - C_REMOTE0, b->ru); return; }   /* a remote page's own entry */
	switch (act) {
	case C_DETAILS: if (e && e->type == E_PIC) open_picture_details(b, i); else if (e && e->type == E_REC) { void open_movie_details(struct mitem *); open_movie_details(e->item); } else if (e && e->type == E_ALBUM) { void open_album_details(struct entry *); open_album_details(e); } break;
	case C_PLAY: case C_OPEN:
		if (e && (e->type == E_ALBUM || e->type == E_ARTIST || e->type == E_GENRE || e->type == E_COMPOSER)) { play_songs(e->members.v, e->members.n, 0, false); open_now_playing(); }
		else if (e) { int f = b->focus; b->focus = i; void open_entry_pub(struct bpage *, int); open_entry_pub(b, i); b->focus = f; }
		break;
	case C_QUEUE: if (e) { if (e->type == E_SONG) play_songs(&e->item, 1, 0, true); else play_songs(e->members.v, e->members.n, 0, true); } break;
	case C_SLIDESHOW: if (e) { struct mlist pics = { 0 }; for (int k = 0; k < e->members.n; k++) if (e->members.v[k]->kind == MK_PICTURE) mlist_add(&pics, e->members.v[k]); if (pics.n) play_pictures(pics.v, pics.n, 0, true); mlist_free(&pics); } break;
	case C_BURN: open_burn(); break;
	case C_DELETE: if (e) {
		struct mlist *v = calloc(1, sizeof *v);
		if (e->type == E_PIC || e->type == E_VID || e->type == E_REC || e->type == E_SONG) mlist_add(v, e->item); else for (int k = 0; k < e->members.n; k++) mlist_add(v, e->members.v[k]);
		char t[300]; snprintf(t, sizeof t, v->n == 1 ? "Do you want to delete \"%s\"? It is removed from the disk." : "Do you want to delete \"%s\"? Its %d files are removed from the disk.", e->label, v->n);
		dialog_show("DELETE", t, "Yes", "No", entry_deleted, v); }
		break;
	case C_VIEWSMALL: b->view = b->view == 1 ? 0 : 1; b->scroll = b->scroll_from = b->scroll_to = 0; b->wrapk = 0; bpage_build(b); break;
	case C_VIEWLIST: b->view = b->view == 2 ? 0 : 2; b->scroll = b->scroll_from = b->scroll_to = 0; b->wrapk = 0; bpage_build(b); break;
	case C_LIBSETUP: { void library_setup_pub(void); library_setup_pub(); break; }
	case C_SETTINGS: open_settings(); break;
	}
}
static void entry_deleted(int choice, void *u) {
	struct mlist *v = u;
	if (choice == 0) { int bad = 0; for (int k = 0; k < v->n; k++) if (unlink(v->v[k]->path) != 0) bad++; if (bad) sound("error_a"); lib_rescan(); }
	mlist_free(v); free(v);
}
static bool ctx_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct ctx *c = p->d; if (!down) return true;
	switch (sym) {
	case XKB_KEY_Up: c->focus = (c->focus + c->n - 1) % c->n; sound("focus_a"); return true;
	case XKB_KEY_Down: c->focus = (c->focus + 1) % c->n; sound("focus_a"); return true;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: ctx_run(p); return true;
	case XKB_KEY_Escape: case XKB_KEY_BackSpace: case XKB_KEY_Left: case XKB_KEY_Menu: sound("select_a"); ctx_close(p); return true;
	default: return true;
	}
}
static void ctx_motion(struct page *p, int hit, double x, double y, double now) { (void)x; (void)y; (void)now; struct ctx *c = p->d; if (hit >= HIT_PAGE && hit < HIT_PAGE + c->n && c->focus != hit - HIT_PAGE) { c->focus = hit - HIT_PAGE; sound("focus_a"); } }
static bool ctx_click(struct page *p, int hit, double x, double y, double now) { struct ctx *c = p->d; ctx_motion(p, hit, x, y, now); if (hit >= HIT_PAGE && hit < HIT_PAGE + c->n) ctx_run(p); else { sound("select_a"); ctx_close(p); } return true; }
static void ctx_free(struct page *p) { free(p->d); }
static const struct page_ops ctx_ops = { .draw = ctx_draw, .key = ctx_key, .motion = ctx_motion, .click = ctx_click, .free = ctx_free };
static void ctx_add(struct ctx *c, const char *l, int a) { if (c->n < 12) { c->it[c->n].label = l; c->it[c->n].act = a; c->n++; } }
/* the focused tile's rectangle on screen, to place the menu beside it */
static void focus_rect(struct bpage *b, double now, double *x, double *y, double *w, double *h) {
	struct geo g = geom(b);
	if (b->mode == BM_LIST) { *x = GX + 750; *y = g.top + b->focus * g.ch - cur_scroll(b, now); *w = 0; *h = g.ch; return; }
	int col = b->focus / g.rows, row = b->focus % g.rows;
	*x = col_x(b, col) + (wraps(b) ? b->wrapk * period(b) : 0) - cur_scroll(b, now); *y = g.top + row * (g.ch + g.gap);
	*w = g.cw * 1.26; *h = g.ch; *x -= (g.cw * 0.26) / 2;
}
static void bpage_context(struct page *p, int hit, double now) {
	struct bpage *b = p->d;
	if (b->kind == K_REMOTE && !b->rctx_n) return;
	if (is_gal_hit(hit)) { int i = gal_i(hit); b->area = 0; b->wrapk += gal_k(hit); if (i != b->focus) set_focus(b, i, now); }
	struct ctx *c = calloc(1, sizeof *c); c->owner = p; c->entry = b->area == 0 && b->n ? b->focus : -1;
	struct entry *e = c->entry >= 0 ? &b->e[c->entry] : NULL;
	if (e && b->kind == K_REMOTE) for (int k = 0; k < b->rctx_n; k++) ctx_add(c, b->rctx_l[k], C_REMOTE0 + k);
	else if (e) switch (e->type) {
	case E_PIC: ctx_add(c, "Picture Details", C_DETAILS); ctx_add(c, "Delete", C_DELETE); break;
	case E_VID: ctx_add(c, "Play", C_PLAY); ctx_add(c, "Delete", C_DELETE); break;
	case E_REC: ctx_add(c, "Play", C_PLAY); ctx_add(c, "Program Info", C_DETAILS); ctx_add(c, "Delete", C_DELETE); break;
	case E_FOLDER: case E_GROUP:
		ctx_add(c, "Open", C_OPEN); if (b->kind == K_PICLIB || b->kind == K_PICFOLDER) ctx_add(c, "Play Slide Show", C_SLIDESHOW); break;
	case E_ALBUM: ctx_add(c, "Play", C_PLAY); ctx_add(c, "Add to Queue", C_QUEUE); ctx_add(c, "Album Details", C_DETAILS); ctx_add(c, "Delete", C_DELETE); ctx_add(c, "Burn", C_BURN); break;
	case E_SONG: ctx_add(c, "Play", C_PLAY); ctx_add(c, "Add to Queue", C_QUEUE); ctx_add(c, "Delete", C_DELETE); ctx_add(c, "Burn", C_BURN); break;
	default: ctx_add(c, "Play", C_PLAY); ctx_add(c, "Add to Queue", C_QUEUE); break;
	}
	c->nspec = c->n;
	if (b->mode != BM_LIST || b->view == 2) ctx_add(c, b->view == 1 ? "View Large" : "View Small", C_VIEWSMALL);
	if (b->kind == K_MUSIC || b->kind == K_MUSICSUB || b->kind == K_RECTV) ctx_add(c, b->view == 2 ? "View Gallery" : "View List", C_VIEWLIST);
	ctx_add(c, "Library Setup", C_LIBSETUP); ctx_add(c, "Settings", C_SETTINGS);
	double x, y, w, h; focus_rect(b, now, &x, &y, &w, &h);
	if (!e) { x = GX + 200; y = PIV_Y; h = 0; }
	c->ax = x + w; c->acy = y + h / 2;
	struct page *np = page_new(&ctx_ops, c, "context"); np->overlay = true; np->push_back = true;
	page_push(np); sound("miniselect_a");
}

/* ---------- picture details: the picture large, its caption, date and tags; Play Slide Show, Rotate, Touch Up, ... ---------- */
struct pdet { struct mlist items; int cur, focus; cairo_surface_t *pic; };
static const char *const pdet_actions[] = { "Play Slide Show", "Rotate", "Touch Up", "Delete", "Next", "Previous" };
static void pdet_load(struct pdet *d) { if (d->pic) cairo_surface_destroy(d->pic); d->pic = lib_load_picture(d->items.v[d->cur]->path, 1100, 830); }
static void pdet_draw(cairo_t *cr, struct page *p, double now) {
	(void)now; struct pdet *d = p->d; struct mitem *it = d->items.v[d->cur];
	draw_corner_title(cr, "picture details", 1);
	text_mid(cr, F_REG, 22, it->name, 352, 62, DW - 400, 0, offwhite, 1);
	draw_button_list(cr, pdet_actions, 6, d->focus, true, 52, 185, 268, 54, HIT_PAGE + 800, 1);
	if (d->pic) { draw_shadow(cr, 357 - 6, 164 - 6, 558 + 12, 419 + 12, 0.6); draw_img_fit(cr, d->pic, 357, 164, 558, 419, 1, false); }
	char folder[512] = ""; { const char *sl = strrchr(it->path, '/'); if (sl) { const char *ps = sl - 1; while (ps > it->path && *ps != '/') ps--; snprintf(folder, sizeof folder, "%.*s", (int)(sl - ps - 1), ps + 1); } }
	struct tm tm; localtime_r(&it->date, &tm); char dt[64]; strftime(dt, sizeof dt, "Taken on %x", &tm);
	text_mid(cr, F_REG, 20, it->name, 361, 624, DW - 420, 0, offwhite, 1);
	text_mid(cr, F_REG, 20, folder, 361, 660, DW - 420, 0, lightblue, 1);
	text_mid(cr, F_REG, 20, dt, 361, 695, DW - 420, 0, lightblue, 1);
	if (it->tags) { char t[512]; snprintf(t, sizeof t, "%s", it->tags); for (char *c = t; *c; c++) if (*c == ';') *c = 1; char out[700] = ""; for (char *c = t; *c; c++) { if (*c == 1) strcat(out, "; "); else strncat(out, c, 1); } text_mid(cr, F_REG, 20, out, 361, 730, DW - 420, 0, lightblue, 1); }
}
static void rotate_done(struct pdet *d) {
	struct mitem *it = d->items.v[d->cur];
	char *q = g_shell_quote(it->path), cmd[4200];
	const char *dot = strrchr(it->path, '.');
	if (dot && (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg"))) snprintf(cmd, sizeof cmd, "jpegtran -copy all -rotate 90 -outfile %s.rot %s && mv %s.rot %s", q, q, q, q);   /* lossless */
	else snprintf(cmd, sizeof cmd, "mogrify -rotate 90 %s", q);
	g_free(q);
	if (system(cmd) != 0) { sound("error_a"); return; }
	if (it->thumb) cairo_surface_destroy(it->thumb); it->thumb = NULL; it->thumb_state = 0;
	pdet_load(d);
}
static void pdet_run(struct pdet *d) {
	sound("select_a");
	switch (d->focus) {
	case 0: play_pictures(d->items.v, d->items.n, d->cur, true); break;
	case 1: rotate_done(d); break;
	case 2: { char *q = g_shell_quote(d->items.v[d->cur]->path), cmd[4200]; snprintf(cmd, sizeof cmd, "wayhorn-photos %s", q); g_free(q); run_cmd(cmd); break; }   /* Photo Gallery's Fix */
	case 3: { struct mlist *v = calloc(1, sizeof *v); mlist_add(v, d->items.v[d->cur]); char t[300]; snprintf(t, sizeof t, "Do you want to delete \"%s\"? It is removed from the disk.", d->items.v[d->cur]->name); dialog_show("DELETE", t, "Yes", "No", entry_deleted, v); break; }
	case 4: d->cur = (d->cur + 1) % d->items.n; pdet_load(d); break;
	case 5: d->cur = (d->cur + d->items.n - 1) % d->items.n; pdet_load(d); break;
	}
}
static bool pdet_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct pdet *d = p->d; if (!down) return false;
	if (sym == XKB_KEY_Up && d->focus > 0) { d->focus--; sound("focus_a"); return true; }
	if (sym == XKB_KEY_Down && d->focus < 5) { d->focus++; sound("focus_a"); return true; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { pdet_run(d); return true; }
	return false;
}
static void pdet_motion(struct page *p, int hit, double x, double y, double now) { (void)x; (void)y; (void)now; struct pdet *d = p->d; if (hit >= HIT_PAGE + 800 && hit < HIT_PAGE + 806) d->focus = hit - HIT_PAGE - 800; }
static bool pdet_click(struct page *p, int hit, double x, double y, double now) { pdet_motion(p, hit, x, y, now); if (hit >= HIT_PAGE + 800 && hit < HIT_PAGE + 806) { pdet_run(p->d); return true; } return false; }
static void pdet_free(struct page *p) { struct pdet *d = p->d; if (d->pic) cairo_surface_destroy(d->pic); mlist_free(&d->items); free(d); }
static const struct page_ops pdet_ops = { .draw = pdet_draw, .key = pdet_key, .motion = pdet_motion, .click = pdet_click, .free = pdet_free };
static void open_picture_details(struct bpage *b, int i) {
	struct pdet *d = calloc(1, sizeof *d);
	for (int k = 0; k < b->n; k++) if (b->e[k].type == E_PIC) { if (k == i) d->cur = d->items.n; mlist_add(&d->items, b->e[k].item); }
	if (!d->items.n) { free(d); return; }
	pdet_load(d); page_push(page_new(&pdet_ops, d, "picture details"));
}

/* ---------- opening things ---------- */
static struct page *bpage_new(int kind, const char *title, const char *const *pivots, int npiv, const char *cmd);
static void open_entry(struct bpage *b, int i) {
	if (i < 0 || i >= b->n) return;
	if (b->kind == K_REMOTE) { sound("select_a"); if (b->ropen) b->ropen(b->self, i, b->ru); return; }
	struct entry *e = &b->e[i];
	sound("select_a");
	switch (e->type) {
	case E_PIC: case E_VID: {
		/* the pictures (and videos) of this page, in its order: the viewer moves through them */
		struct mitem **v = malloc(b->n * sizeof *v); int n = 0, start = 0;
		for (int k = 0; k < b->n; k++) if (b->e[k].type == E_PIC || b->e[k].type == E_VID) { if (k == i) start = n; v[n++] = b->e[k].item; }
		if (e->type == E_VID) play_video(e->item->path, e->label); else play_pictures(v, n, start, false);
		free(v); break; }
	case E_FOLDER: {
		static const char *const pv[] = { "by name", "by date" };
		bool pics = b->kind == K_PICLIB || b->kind == K_PICFOLDER;
		struct page *np = bpage_new(pics ? K_PICFOLDER : K_VIDFOLDER, e->label, pv, 2, pics ? "play slide show" : NULL);
		((struct bpage *)np->d)->path = strdup(e->path); bpage_build(np->d); page_push(np); break; }
	case E_GROUP: {
		static const char *const pv[] = { "by name", "by date" };
		bool pics = b->kind == K_PICLIB;
		struct page *np = bpage_new(K_GROUP, e->label, pv, 2, pics ? "play slide show" : NULL);
		struct bpage *nb = np->d; for (int k = 0; k < e->members.n; k++) mlist_add(&nb->scope, e->members.v[k]);
		bpage_build(nb); page_push(np); break; }
	case E_ALBUM: { void open_album_details(struct entry *e); open_album_details(e); break; }
	case E_ARTIST: case E_GENRE: case E_COMPOSER: {
		static const char *const pv[] = { "albums", "songs" };
		struct page *np = bpage_new(K_MUSICSUB, e->label, pv, 2, "play all");
		struct bpage *nb = np->d; snprintf(nb->filter, sizeof nb->filter, "%s", e->label); nb->filter_type = e->type;
		bpage_build(nb); page_push(np); break; }
	case E_SONG: {
		struct mitem **v = malloc(b->n * sizeof *v); for (int k = 0; k < b->n; k++) v[k] = b->e[k].item;
		play_songs(v, b->n, i, false); free(v); open_now_playing(); break; }
	case E_REC: { void open_movie_details(struct mitem *it); open_movie_details(e->item); break; }
	}
}
static void run_command(struct bpage *b) {
	sound("select_a");
	if (b->kind == K_REMOTE) { if (b->rcmd) b->rcmd(b->self, b->ru); return; }
	struct mlist all = { 0 };
	for (int k = 0; k < b->n; k++) {
		struct entry *e = &b->e[k];
		if (e->type == E_PIC || e->type == E_SONG) mlist_add(&all, e->item);
		else for (int m = 0; m < e->members.n; m++) mlist_add(&all, e->members.v[m]);
	}
	if (!all.n) { sound("error_a"); return; }
	if (all.v[0]->kind == MK_SONG) { play_songs(all.v, all.n, 0, false); open_now_playing(); }
	else { struct mlist pics = { 0 }; for (int k = 0; k < all.n; k++) if (all.v[k]->kind == MK_PICTURE) mlist_add(&pics, all.v[k]); if (pics.n) play_pictures(pics.v, pics.n, 0, true); mlist_free(&pics); }
	mlist_free(&all);
}

/* ---------- input ---------- */
static void set_focus(struct bpage *b, int f, double now) {
	if (f < 0 || f >= b->n) return;
	if (f == b->focus) { ensure_visible(b, now); return; }
	b->prev_focus = b->focus; b->focus = f; b->focus_t0 = now; ensure_visible(b, now); sound("focus_a");
}
static void set_pivot(struct bpage *b, int i, double now) {
	if (i == b->piv) return;
	b->prev_piv = b->piv; b->piv = i; b->piv_t0 = now; b->focus = 0; b->wrapk = 0; b->scroll = b->scroll_from = b->scroll_to = 0;
	if (b->kind == K_REMOTE) { if (b->rpivot) b->rpivot(b->self, i, b->ru); sound("focus_a"); return; }
	bpage_build(b); sound("focus_a");
}
static bool bpage_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	struct bpage *b = p->d; if (!down) return false;
	struct geo g = geom(b); int rows = g.rows;
	if (b->area == 2) {
		if (sym == XKB_KEY_Down) { b->area = b->npiv ? 1 : 0; sound("focus_a"); return true; }
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { run_command(b); return true; }
		return sym == XKB_KEY_Up || sym == XKB_KEY_Left || sym == XKB_KEY_Right;
	}
	if (b->area == 1) {
		switch (sym) {
		case XKB_KEY_Left: if (b->piv > 0) set_pivot(b, b->piv - 1, now); return true;
		case XKB_KEY_Right: if (b->piv < b->npiv - 1) set_pivot(b, b->piv + 1, now); return true;
		case XKB_KEY_Down: case XKB_KEY_Return: case XKB_KEY_KP_Enter: if (b->n) { b->area = 0; b->focus_t0 = now; sound("focus_a"); } return true;
		case XKB_KEY_Up: if (b->cmd) { b->area = 2; sound("focus_a"); } return true;
		default: return false;
		}
	}
	if (b->mode == BM_LIST) {
		switch (sym) {
		case XKB_KEY_Up: if (b->focus == 0) { if (b->npiv) { b->area = 1; sound("focus_a"); } else if (b->cmd) b->area = 2; } else set_focus(b, b->focus - 1, now); return true;
		case XKB_KEY_Down: set_focus(b, b->focus + 1 < b->n ? b->focus + 1 : b->focus, now); return true;
		case XKB_KEY_Page_Down: set_focus(b, b->focus + 9 < b->n ? b->focus + 9 : b->n - 1, now); return true;
		case XKB_KEY_Page_Up: set_focus(b, b->focus > 9 ? b->focus - 9 : 0, now); return true;
		case XKB_KEY_Return: case XKB_KEY_KP_Enter: open_entry(b, b->focus); return true;
		default: return false;
		}
	}
	switch (sym) {
	case XKB_KEY_Left:
		if (b->focus - rows >= 0) set_focus(b, b->focus - rows, now);
		else if (wraps(b)) { int f = (ncols(b) - 1) * rows + b->focus % rows; if (f >= b->n) f = b->n - 1; b->wrapk--; set_focus(b, f, now); }   /* round to the last column */
		return true;
	case XKB_KEY_Right:
		if (b->focus + rows < b->n) set_focus(b, b->focus + rows, now);
		else if (b->focus / rows < (b->n - 1) / rows) set_focus(b, b->n - 1, now);
		else if (wraps(b)) { b->wrapk++; set_focus(b, b->focus % rows, now); }   /* round to the first */
		return true;
	case XKB_KEY_Up: if (rows > 1 && b->focus % rows) set_focus(b, b->focus - 1, now); else if (b->npiv) { b->area = 1; sound("focus_a"); } else if (b->cmd) { b->area = 2; sound("focus_a"); } return true;
	case XKB_KEY_Down: if (rows > 1 && b->focus % rows < rows - 1 && b->focus + 1 < b->n) set_focus(b, b->focus + 1, now); return true;
	case XKB_KEY_Page_Down: { int f = b->focus + rows * 4; set_focus(b, f < b->n ? f : b->n - 1, now); return true; }
	case XKB_KEY_Page_Up: { int f = b->focus - rows * 4; set_focus(b, f >= 0 ? f : 0, now); return true; }
	case XKB_KEY_Home: set_focus(b, 0, now); return true;
	case XKB_KEY_End: set_focus(b, b->n - 1, now); return true;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: open_entry(b, b->focus); return true;
	default: return false;
	}
}
static void bpage_motion(struct page *p, int hit, double x, double y, double now) {
	(void)x; (void)y; struct bpage *b = p->d;
	if (is_gal_hit(hit)) { int i = gal_i(hit); if (b->area != 0) { b->area = 0; b->focus_t0 = now; } if (i != b->focus || gal_k(hit)) { b->wrapk += gal_k(hit); set_focus(b, i, now); } }
}
static bool bpage_click(struct page *p, int hit, double x, double y, double now) {
	(void)x; (void)y; struct bpage *b = p->d;
	if (is_gal_hit(hit)) { int i = gal_i(hit); b->area = 0; if (i != b->focus || gal_k(hit)) { b->wrapk += gal_k(hit); set_focus(b, i, now); } else open_entry(b, i); return true; }
	if (hit == HIT_PAGE + 950) { run_command(b); return true; }
	if (hit >= HIT_PAGE + 900 && hit < HIT_PAGE + 950) { b->area = 1; set_pivot(b, hit - HIT_PAGE - 900, now); return true; }
	return false;
}
static void bpage_wheel(struct page *p, int dir, double now) {
	struct bpage *b = p->d; struct geo g = geom(b);
	int step = b->mode == BM_LIST ? 3 : g.rows * 2; int f = b->focus + dir * step;
	if (f < 0) f = 0; if (f >= b->n) f = b->n - 1; b->area = 0; set_focus(b, f, now);
}
static void bpage_free(struct page *p) { struct bpage *b = p->d; if (b->rfree) b->rfree(b->ru); if (b->e) entries_free(b->e, b->n); free(b->path); mlist_free(&b->scope); free(b); }
static void bpage_shown(struct page *p, double now) {     /* a server's page comes back up to date (continue watching) */
	(void)now; struct bpage *b = p->d;
	if (b->kind == K_REMOTE && b->rpivot && b->npiv) { int f = b->focus; b->rpivot(p, b->piv, b->ru); b->focus = f; }
}
static const struct page_ops bpage_ops = { .draw = bpage_draw, .key = bpage_key, .motion = bpage_motion, .click = bpage_click, .wheel = bpage_wheel, .free = bpage_free, .context = bpage_context, .shown = bpage_shown };
void open_entry_pub(struct bpage *b, int i) { open_entry(b, i); }
static struct page *bpage_new(int kind, const char *title, const char *const *pivots, int npiv, const char *cmd) {
	struct bpage *b = calloc(1, sizeof *b); b->kind = kind; b->npiv = npiv; for (int i = 0; i < npiv; i++) b->pivots[i] = pivots[i]; b->cmd = cmd; b->gen = -1;
	return page_new(&bpage_ops, b, title);
}

struct page *rpage_new(const char *title, const char *const *pivots, int npiv, const char *cmd,
	void (*open)(struct page *, int, void *), void (*pivot)(struct page *, int, void *), void (*command)(struct page *, void *), void *u) {
	struct page *p = bpage_new(K_REMOTE, title, pivots, npiv, cmd);
	struct bpage *b = p->d; b->self = p; b->ropen = open; b->rpivot = pivot; b->rcmd = command; b->ru = u; b->rmode = BM_ROW1;
	snprintf(b->empty, sizeof b->empty, "Loading...");
	return p;
}
void rpage_set(struct page *p, const struct rentry *v, int n, int mode, const char *empty) {
	struct bpage *b = p->d;
	if (b->e) entries_free(b->e, b->n);
	b->e = NULL; b->n = b->cap = 0;
	for (int i = 0; i < n; i++) { struct entry *e = eadd(b); e->type = E_REMOTE; e->label = strdup(v[i].label ? v[i].label : ""); e->sub1 = v[i].sub1 ? strdup(v[i].sub1) : NULL; e->sub2 = v[i].sub2 ? strdup(v[i].sub2) : NULL; e->item = v[i].item; }
	b->rmode = mode; b->mode = b->view == 2 ? BM_LIST : mode;
	if (b->mode == BM_LIST) for (int i = 0; i < b->n; i++) { if (!b->e[i].sub1) b->e[i].sub1 = strdup(""); if (!b->e[i].sub2) b->e[i].sub2 = strdup(""); }
	if (empty) snprintf(b->empty, sizeof b->empty, "%s", empty);
	if (b->focus >= b->n) b->focus = 0; b->prev_focus = b->focus; b->wrapk = 0; b->scroll = b->scroll_from = b->scroll_to = 0;
	request_redraw();
}
void rpage_on_free(struct page *p, void (*fn)(void *)) { ((struct bpage *)p->d)->rfree = fn; }
void rpage_context(struct page *p, const char *const *labels, int n, void (*fn)(struct page *, int, int, void *)) {
	struct bpage *b = p->d; b->rctx_n = n > 6 ? 6 : n; for (int i = 0; i < b->rctx_n; i++) b->rctx_l[i] = labels[i]; b->rctx = fn;
}
void rpage_refresh(struct page *p) { (void)p; request_redraw(); }
int rpage_pivot(struct page *p) { return ((struct bpage *)p->d)->piv; }
void open_pictures(void) {
	static const char *const pv[] = { "folders", "tags", "date taken" };
	struct page *p = bpage_new(K_PICLIB, "picture library", pv, 3, "play slide show"); bpage_build(p->d); page_push(p);
}
void open_videos(void) {
	static const char *const pv[] = { "folders", "date taken" };
	struct page *p = bpage_new(K_VIDLIB, "video library", pv, 2, NULL); bpage_build(p->d); page_push(p);
}
void open_music(void) {
	static const char *const pv[] = { "albums", "artists", "genres", "songs", "composers" };
	struct page *p = bpage_new(K_MUSIC, "music library", pv, 5, "play all"); bpage_build(p->d); page_push(p);
}
void open_recorded_tv(void) {
	static const char *const pv[] = { "date recorded", "title" };
	struct page *p = bpage_new(K_RECTV, "recorded tv", pv, 2, NULL); bpage_build(p->d); page_push(p);
}
void play_all_pictures(void) {
	if (!lib_pictures.n) { dialog_show("PLAY ALL", lib_scanning ? "Wayhorn Media Center is still looking for your pictures. Try again in a moment." : "There are no pictures in the picture library. Add a folder in Settings > Library Setup.", "OK", NULL, NULL, NULL); return; }
	struct mlist pics = { 0 }; for (int k = 0; k < lib_pictures.n; k++) if (lib_pictures.v[k]->kind == MK_PICTURE) mlist_add(&pics, lib_pictures.v[k]);
	play_pictures(pics.v, pics.n, 0, true); mlist_free(&pics);
}
void play_all_music(void) {
	if (!lib_songs.n) { dialog_show("PLAY ALL", lib_scanning ? "Wayhorn Media Center is still looking for your music. Try again in a moment." : "There is no music in the music library. Add a folder in Settings > Library Setup.", "OK", NULL, NULL, NULL); return; }
	struct mlist all = { 0 }; for (int k = 0; k < lib_songs.n; k++) mlist_add(&all, lib_songs.v[k]);
	for (int k = all.n - 1; k > 0; k--) { int j = g_random_int_range(0, k + 1); struct mitem *t = all.v[k]; all.v[k] = all.v[j]; all.v[j] = t; }   /* play all shuffles, as Media Center */
	play_songs(all.v, all.n, 0, false); mlist_free(&all); open_now_playing();
}

/* ---------- album details (AUDIO.ALBUM.DETAILS: the cover, the title in capitals, the actions, the songs) ---------- */
struct album { struct entry e; int focus, area, sfocus; double t0; };
static const char *const album_actions[] = { "Play Album", "Add to Queue", "Shuffle" };
static void album_draw(cairo_t *cr, struct page *p, double now) {
	(void)now; struct album *a = p->d; struct entry *e = &a->e;
	draw_corner_title(cr, "album details", 1);
	cairo_surface_t *t = e->item ? lib_thumb(e->item) : NULL;
	if (t) draw_img_fit(cr, t, 352, 43, 152, 152, 1, true); else draw_img(cr, img("Browse.Audio.NoImage"), 352, 43, 152, 152, 1);
	char up[512]; snprintf(up, sizeof up, "%s", e->label); for (char *c = up; *c; c++) *c = (char)g_ascii_toupper(*c);
	text_mid(cr, F_SEMI, 21, up, 530, 92, DW - 580, 0, offwhite, 1);
	text_mid(cr, F_REG, 21, e->sub1, 530, 129, DW - 580, 0, offwhite, 1);
	char info[128]; snprintf(info, sizeof info, "%s", e->sub2); for (char *c = info; *c; c++) if (c[0] == ' ' && c[1] == ' ' && c[2] == ' ') { memmove(c + 2, c + 3, strlen(c + 3) + 1); c[0] = ','; }
	text_mid(cr, F_REG, 18, info, 530, 184, DW - 580, 0, lightblue, 1);
	draw_button_list(cr, album_actions, 3, a->focus, a->area == 0, 47, 239, 270, 54, HIT_PAGE + 800, 1);
	for (int i = 0; i < e->members.n && i < 9; i++) {
		double y = 239 + i * 42; struct mitem *s = e->members.v[i]; bool f = a->area == 1 && a->sfocus == i;
		if (f) { static const int g[4] = { 7, 7, 7, 7 }; draw_btn(cr, 1, 365, y - 20, DW - 410, 40, 1); }
		text_mid(cr, f ? F_SEMI : F_REG, 21, s->title, 375, y, DW - 560, 0, f ? offwhite : lightblue, 1);
		char l[32]; lib_fmt_length(s->length, l, sizeof l); text_mid(cr, F_REG, 18, l, DW - 137, y, 0, 2, lightblue, 1);
		add_hit(365, y - 21, DW - 410, 42, HIT_PAGE + i);
	}
}
static void album_play(struct album *a, int start, bool add, bool shuffle) {
	struct mlist v = { 0 }; for (int k = 0; k < a->e.members.n; k++) mlist_add(&v, a->e.members.v[k]);
	if (shuffle) for (int k = v.n - 1; k > 0; k--) { int j = g_random_int_range(0, k + 1); struct mitem *t = v.v[k]; v.v[k] = v.v[j]; v.v[j] = t; }
	play_songs(v.v, v.n, start, add); mlist_free(&v);
	sound("select_a");
	if (!add) open_now_playing();
}
static bool album_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct album *a = p->d; if (!down) return false;
	int n = a->area == 0 ? 3 : (a->e.members.n < 9 ? a->e.members.n : 9);
	int *f = a->area == 0 ? &a->focus : &a->sfocus;
	switch (sym) {
	case XKB_KEY_Up: if (*f > 0) { (*f)--; sound("focus_a"); } return true;
	case XKB_KEY_Down: if (*f < n - 1) { (*f)++; sound("focus_a"); } return true;
	case XKB_KEY_Right: if (a->area == 0 && a->e.members.n) { a->area = 1; sound("focus_a"); } return true;
	case XKB_KEY_Left: if (a->area == 1) { a->area = 0; sound("focus_a"); } return true;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter:
		if (a->area == 1) album_play(a, a->sfocus, false, false);
		else album_play(a, 0, a->focus == 1, a->focus == 2);
		return true;
	default: return false;
	}
}
static void album_motion(struct page *p, int hit, double x, double y, double now) {
	(void)x; (void)y; (void)now; struct album *a = p->d;
	if (hit >= HIT_PAGE + 800) { a->area = 0; a->focus = hit - HIT_PAGE - 800; } else if (hit >= HIT_PAGE) { a->area = 1; a->sfocus = hit - HIT_PAGE; }
}
static bool album_click(struct page *p, int hit, double x, double y, double now) {
	album_motion(p, hit, x, y, now);
	if (hit >= HIT_PAGE) { struct album *a = p->d; if (a->area == 1) album_play(a, a->sfocus, false, false); else album_play(a, 0, a->focus == 1, a->focus == 2); return true; }
	return false;
}
static void album_free(struct page *p) { struct album *a = p->d; free(a->e.label); free(a->e.sub1); free(a->e.sub2); free(a->e.path); mlist_free(&a->e.members); free(a); }
static const struct page_ops album_ops = { .draw = album_draw, .key = album_key, .motion = album_motion, .click = album_click, .free = album_free };
void open_album_details(struct entry *e) {
	struct album *a = calloc(1, sizeof *a); a->e = *e;
	a->e.label = strdup(e->label); a->e.sub1 = strdup(e->sub1 ? e->sub1 : ""); a->e.sub2 = strdup(e->sub2 ? e->sub2 : ""); a->e.path = e->path ? strdup(e->path) : NULL;
	memset(&a->e.members, 0, sizeof a->e.members); for (int k = 0; k < e->members.n; k++) mlist_add(&a->e.members, e->members.v[k]);
	page_push(page_new(&album_ops, a, "album details"));
}

/* ---------- movie details (recorded tv: Play, Delete) ---------- */
struct movie { struct mitem *it; int focus; };
static const char *const movie_actions[] = { "Play", "Delete" };
static void movie_draw(cairo_t *cr, struct page *p, double now) {
	(void)now; struct movie *m = p->d;
	draw_corner_title(cr, "movie details", 1);
	cairo_surface_t *t = lib_thumb(m->it);
	if (t) draw_img_fit(cr, t, 474, 286, 113, 85, 1, true); else draw_img(cr, img("Browse.NoImage1Row4x3"), 474, 286, 113, 85, 1);
	text_mid(cr, F_SEMI, 21, m->it->name, 548 + 60, 300, DW - 660, 0, offwhite, 1);
	struct tm tm; localtime_r(&m->it->date, &tm); char d[96]; strftime(d, sizeof d, "Recorded %x, %H.%M", &tm);
	text_mid(cr, F_REG, 18, d, 548 + 60, 333, DW - 660, 0, lightblue, 1);
	draw_text_box(cr, F_REG, 16, m->it->path, 474, 390, DW - 530, 3, lightblue, 0.8);
	draw_button_list(cr, movie_actions, 2, m->focus, true, 47, 324, 270, 54, HIT_PAGE + 800, 1);
}
static void movie_deleted(int choice, void *u) {
	struct mitem *it = u;
	if (choice != 0) return;
	if (unlink(it->path) == 0) { page_pop(); lib_rescan(); } else sound("error_a");
}
static void movie_run(struct movie *m) {
	if (m->focus == 0) { sound("select_a"); play_video(m->it->path, m->it->name); }
	else dialog_show("DELETE", "Do you want to delete this recording? It is removed from the disk.", "Yes", "No", movie_deleted, m->it);
}
static bool movie_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct movie *m = p->d; if (!down) return false;
	if (sym == XKB_KEY_Up && m->focus > 0) { m->focus--; sound("focus_a"); return true; }
	if (sym == XKB_KEY_Down && m->focus < 1) { m->focus++; sound("focus_a"); return true; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { movie_run(m); return true; }
	return false;
}
static void movie_motion(struct page *p, int hit, double x, double y, double now) { (void)x; (void)y; (void)now; struct movie *m = p->d; if (hit >= HIT_PAGE + 800) m->focus = hit - HIT_PAGE - 800; }
static bool movie_click(struct page *p, int hit, double x, double y, double now) { movie_motion(p, hit, x, y, now); if (hit >= HIT_PAGE + 800) { movie_run(p->d); return true; } return false; }
static void movie_free(struct page *p) { free(p->d); }
static const struct page_ops movie_ops = { .draw = movie_draw, .key = movie_key, .motion = movie_motion, .click = movie_click, .free = movie_free };
void open_movie_details(struct mitem *it) { struct movie *m = calloc(1, sizeof *m); m->it = it; page_push(page_new(&movie_ops, m, "movie details")); }

/* ---------- the dialog (LIBRARY SETUP, PLAY DVD: bottom right, a title in capitals, the text, buttons) ---------- */
struct dlg { char title[64], text[600], b[2][32]; int nb, focus; void (*done)(int, void *); void *u; };
static void dlg_draw(cairo_t *cr, struct page *p, double now) {
	struct dlg *d = p->d;
	double a = seg(now, p->t0, 0.2);
	double w = 537, x = DW - 59 - w;
	int th = (int)draw_text_box(cr, F_REG, 18, d->text, x + 16, 0, w - 32, 8, offwhite, 0);
	double h = 52 + th + 22 + 50, y = 768 - 62 - h;
	draw_shadow(cr, x - 4, y - 4, w + 8, h + 8, a);
	cairo_surface_t *bg = img("Overlays.Background.Medium"); draw_img(cr, bg, x, y, w, h, a);
	static const int og[4] = { 4, 4, 4, 4 }; draw_nine(cr, img("Overlays.Outline"), og, x - 3, y - 3, w + 6, h + 6, a);
	text_mid(cr, F_SEMI, 18, d->title, x + 16, y + 26, w - 32, 0, darkblue, a);
	draw_text_box(cr, F_REG, 18, d->text, x + 16, y + 44, w - 32, 8, offwhite, a);
	double bw = (w - 32 - 8) / 2, by = y + h - 50;
	static const int bg9[4] = { 5, 5, 5, 5 }, fg9[4] = { 7, 7, 7, 7 };
	for (int i = 0; i < d->nb; i++) {
		double bx = d->nb == 1 ? x + w - 16 - bw : x + 16 + i * (bw + 8);
		if (i == d->focus) draw_btn(cr, 1, bx, by, bw, 40, a);
		else draw_btn(cr, 0, bx, by, bw, 40, a);
		text_mid(cr, F_REG, 20, d->b[i], bx + bw / 2, by + 20, bw - 10, 1, offwhite, a);
		add_hit(bx, by, bw, 40, HIT_PAGE + i);
	}
}
static void dlg_close(struct page *p, int choice) {
	struct dlg *d = p->d; void (*done)(int, void *) = d->done; void *u = d->u;
	page_pop();
	if (done) done(choice, u);
}
static bool dlg_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct dlg *d = p->d; if (!down) return true;
	switch (sym) {
	case XKB_KEY_Left: if (d->focus > 0) { d->focus--; sound("focus_a"); } return true;
	case XKB_KEY_Right: if (d->focus < d->nb - 1) { d->focus++; sound("focus_a"); } return true;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: sound("select_a"); dlg_close(p, d->focus); return true;
	case XKB_KEY_Escape: case XKB_KEY_BackSpace: sound("select_a"); dlg_close(p, -1); return true;
	default: return true;
	}
}
static void dlg_motion(struct page *p, int hit, double x, double y, double now) { (void)x; (void)y; (void)now; struct dlg *d = p->d; if (hit >= HIT_PAGE && hit < HIT_PAGE + d->nb) d->focus = hit - HIT_PAGE; }
static bool dlg_click(struct page *p, int hit, double x, double y, double now) { (void)x; (void)y; (void)now; if (hit >= HIT_PAGE) { sound("select_a"); dlg_close(p, hit - HIT_PAGE); } return true; }
static void dlg_free(struct page *p) { free(p->d); }
static const struct page_ops dlg_ops = { .draw = dlg_draw, .key = dlg_key, .motion = dlg_motion, .click = dlg_click, .free = dlg_free };
void dialog_show(const char *title, const char *text, const char *b1, const char *b2, void (*done)(int, void *), void *u) {
	struct dlg *d = calloc(1, sizeof *d);
	snprintf(d->title, sizeof d->title, "%s", title); snprintf(d->text, sizeof d->text, "%s", text);
	snprintf(d->b[0], sizeof d->b[0], "%s", b1 ? b1 : "OK"); d->nb = 1;
	if (b2) { snprintf(d->b[1], sizeof d->b[1], "%s", b2); d->nb = 2; d->focus = 1; }   /* the safe answer has the focus, as on the VM */
	d->done = done; d->u = u;
	struct page *p = page_new(&dlg_ops, d, title); p->overlay = true;
	page_push(p); sound("error_a");
}

/* ---------- menu pages: settings and its sub-pages (a heading, a column of choices) ---------- */
struct menu_item { const char *label; void (*run)(void *); void *arg; };
struct menu { char heading[64]; struct menu_item it[16]; int n, focus; };
static void menu_draw(cairo_t *cr, struct page *p, double now) {
	(void)now; struct menu *m = p->d;
	draw_corner_title(cr, p->title, 1);
	if (m->heading[0]) text_mid(cr, F_SEMI, 18, m->heading, 352, 61, 600, 0, offwhite, 1);
	const char *labels[16]; for (int i = 0; i < m->n; i++) labels[i] = m->it[i].label;
	draw_button_list(cr, labels, m->n, m->focus, true, 352, 186, 586, 54, HIT_PAGE, 1);
}
static bool menu_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct menu *m = p->d; if (!down) return false;
	if (sym == XKB_KEY_Up) { if (m->focus > 0) { m->focus--; sound("focus_a"); } return true; }
	if (sym == XKB_KEY_Down) { if (m->focus < m->n - 1) { m->focus++; sound("focus_a"); } return true; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { sound("select_a"); m->it[m->focus].run(m->it[m->focus].arg); return true; }
	return false;
}
static void menu_motion(struct page *p, int hit, double x, double y, double now) { (void)x; (void)y; (void)now; struct menu *m = p->d; if (hit >= HIT_PAGE && hit < HIT_PAGE + m->n && m->focus != hit - HIT_PAGE) { m->focus = hit - HIT_PAGE; sound("focus_a"); } }
static bool menu_click(struct page *p, int hit, double x, double y, double now) { (void)x; (void)y; (void)now; struct menu *m = p->d; if (hit >= HIT_PAGE && hit < HIT_PAGE + m->n) { m->focus = hit - HIT_PAGE; sound("select_a"); m->it[m->focus].run(m->it[m->focus].arg); return true; } return false; }
static void menu_free(struct page *p) { free(p->d); }
static const struct page_ops menu_ops = { .draw = menu_draw, .key = menu_key, .motion = menu_motion, .click = menu_click, .free = menu_free };
static struct menu *menu_push(const char *title, const char *heading) {
	struct menu *m = calloc(1, sizeof *m); snprintf(m->heading, sizeof m->heading, "%s", heading ? heading : "");
	page_push(page_new(&menu_ops, m, title)); return m;
}
static void menu_add(struct menu *m, const char *label, void (*run)(void *), void *arg) { if (m->n < 16) m->it[m->n++] = (struct menu_item){ label, run, arg }; }
void *menu_open(const char *title, const char *heading) { return menu_push(title, heading); }
void menu_item(void *m, const char *label, void (*run)(void *), void *arg) { menu_add(m, label, run, arg); }

/* ---------- option pages: checkboxes and choices, Save / Cancel (as Media Center's settings pages) ---------- */
enum { O_CHECK, O_CHOICE };
struct opt { int type; const char *label, *key; int def; const char *choices[24]; const char *values[24]; int nch; };
struct optpage { struct opt o[12]; int n; int val[12]; int focus; int area; /* 0 options, 1 Save / Cancel */ int bfocus; char heading[64]; void (*saved)(void); };
static const char *const save_cancel[] = { "Save", "Cancel" };
static void opt_draw(cairo_t *cr, struct page *p, double now) {
	(void)now; struct optpage *o = p->d;
	draw_corner_title(cr, "settings", 1);
	text_mid(cr, F_SEMI, 18, o->heading, 352, 61, 600, 0, offwhite, 1);
	draw_button_list(cr, save_cancel, 2, o->bfocus, o->area == 1, 47, 186, 270, 54, HIT_PAGE + 800, 1);
	static const int g[4] = { 7, 7, 7, 7 };
	for (int i = 0; i < o->n; i++) {
		double y = 186 + i * 54; bool f = o->area == 0 && o->focus == i;
		if (f) draw_btn(cr, 1, 352, y - 24, 586, 48, 1);
		struct opt *op = &o->o[i];
		if (op->type == O_CHECK) {
			cairo_surface_t *cb = img(o->val[i] ? "Overlays.Checkbox.Select.NoFocus" : "Overlays.Checkbox.NoFocus");
			draw_img(cr, cb, 360, y - 17, 34, 34, 1);
			text_mid(cr, F_REG, 21, op->label, 404, y, 520, 0, offwhite, 1);
		} else {
			text_mid(cr, F_REG, 21, op->label, 361, y, 300, 0, offwhite, 1);
			char v[160]; snprintf(v, sizeof v, "%s   %s   %s", f ? "\u2039" : " ", op->choices[o->val[i]], f ? "\u203a" : " ");
			text_mid(cr, F_SEMI, 21, v, 930, y, 330, 2, f ? offwhite : lightblue, 1);
		}
		add_hit(352, y - 27, 586, 54, HIT_PAGE + i);
	}
}
static void opt_save(struct optpage *o) {
	for (int i = 0; i < o->n; i++) {
		struct opt *op = &o->o[i];
		if (op->type == O_CHECK) cfg_set(op->key, o->val[i] ? "1" : "0"); else cfg_set(op->key, op->values[o->val[i]]);
	}
	cfg_save(); if (o->saved) o->saved();
}
static void opt_change(struct optpage *o, int i, int d) {
	struct opt *op = &o->o[i];
	if (op->type == O_CHECK) o->val[i] = !o->val[i]; else o->val[i] = (o->val[i] + d + op->nch) % op->nch;
	sound("focus_a");
}
static bool opt_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct optpage *o = p->d; if (!down) return false;
	if (o->area == 1) {
		if (sym == XKB_KEY_Up && o->bfocus > 0) { o->bfocus--; sound("focus_a"); }
		else if (sym == XKB_KEY_Down && o->bfocus < 1) { o->bfocus++; sound("focus_a"); }
		else if (sym == XKB_KEY_Right) { o->area = 0; sound("focus_a"); }
		else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { sound("select_a"); if (o->bfocus == 0) opt_save(o); page_pop(); }
		else return false;
		return true;
	}
	switch (sym) {
	case XKB_KEY_Up: if (o->focus > 0) { o->focus--; sound("focus_a"); } return true;
	case XKB_KEY_Down: if (o->focus < o->n - 1) { o->focus++; sound("focus_a"); } return true;
	case XKB_KEY_Left: if (o->o[o->focus].type == O_CHOICE) opt_change(o, o->focus, -1); else { o->area = 1; sound("focus_a"); } return true;
	case XKB_KEY_Right: if (o->o[o->focus].type == O_CHOICE) opt_change(o, o->focus, 1); return true;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: case XKB_KEY_space: opt_change(o, o->focus, 1); return true;
	default: return false;
	}
}
static void opt_motion(struct page *p, int hit, double x, double y, double now) {
	(void)x; (void)y; (void)now; struct optpage *o = p->d;
	if (hit >= HIT_PAGE + 800) { o->area = 1; o->bfocus = hit - HIT_PAGE - 800; } else if (hit >= HIT_PAGE) { o->area = 0; o->focus = hit - HIT_PAGE; }
}
static bool opt_click(struct page *p, int hit, double x, double y, double now) {
	struct optpage *o = p->d; opt_motion(p, hit, x, y, now);
	if (hit >= HIT_PAGE + 800) { sound("select_a"); if (o->bfocus == 0) opt_save(o); page_pop(); return true; }
	if (hit >= HIT_PAGE) { opt_change(o, o->focus, x > 700 ? 1 : (o->o[o->focus].type == O_CHOICE && x > 600 ? -1 : 1)); return true; }
	return false;
}
static void opt_free(struct page *p) { free(p->d); }
static const struct page_ops opt_ops = { .draw = opt_draw, .key = opt_key, .motion = opt_motion, .click = opt_click, .free = opt_free };
static void opt_push(struct optpage *o) {
	for (int i = 0; i < o->n; i++) {
		struct opt *op = &o->o[i];
		if (op->type == O_CHECK) o->val[i] = cfg_int(op->key, op->def);
		else { const char *v = cfg_get(op->key, op->values[op->def]); o->val[i] = op->def; for (int k = 0; k < op->nch; k++) if (!strcmp(op->values[k], v)) o->val[i] = k; }
	}
	page_push(page_new(&opt_ops, o, "settings"));
}

/* the settings themselves */
static void set_general_startup(void *u) {
	(void)u; struct optpage *o = calloc(1, sizeof *o); snprintf(o->heading, sizeof o->heading, "STARTUP AND WINDOW BEHAVIOR");
	o->o[o->n++] = (struct opt){ O_CHECK, "Start Wayhorn Media Center in full screen", "start_fullscreen", 1, { 0 }, { 0 }, 0 };
	o->o[o->n++] = (struct opt){ O_CHECK, "Show the start animation", "start_animation", 1, { 0 }, { 0 }, 0 };
	opt_push(o);
}
static void set_general_effects(void *u) {
	(void)u; struct optpage *o = calloc(1, sizeof *o); snprintf(o->heading, sizeof o->heading, "VISUAL AND SOUND EFFECTS");
	o->o[o->n++] = (struct opt){ O_CHECK, "Play sounds when using Wayhorn Media Center", "sounds", 1, { 0 }, { 0 }, 0 };
	o->o[o->n++] = (struct opt){ O_CHECK, "Animated background", "animated_background", 1, { 0 }, { 0 }, 0 };
	o->o[o->n++] = (struct opt){ O_CHOICE, "Color scheme", "color_scheme", 0,
		{ "Media Center", "Changes every month", "Silver", "Gold", "Lime", "Pink", "Green", "Purple", "Aqua", "Azure", "Violet", "Orange", "Brown", "Red" },
		{ "mediacenter", "monthly", "silver", "gold", "lime", "pink", "green", "purple", "aqua", "azure", "violet", "orange", "brown", "red" }, 14 };
	opt_push(o);
}
static void about_page(void *u) {
	(void)u; dialog_show("ABOUT WAYHORN MEDIA CENTER", "Wayhorn Media Center: Windows Media Center as it was in Windows Vista, made again for Wayhorn. Its pictures, sounds and fonts come from your own copy of Windows Vista.", "OK", NULL, NULL, NULL);
}
static void library_setup(void *u);
static void set_general(void *u) {
	(void)u; struct menu *m = menu_push("settings", "GENERAL");
	menu_add(m, "Startup and Window Behavior", set_general_startup, NULL);
	menu_add(m, "Visual and Sound Effects", set_general_effects, NULL);
	menu_add(m, "Library Setup", library_setup, NULL);
	menu_add(m, "About Wayhorn Media Center", about_page, NULL);
}
void iptv_reload(void);
static void tv_saved(void) { iptv_reload(); }
static void set_tv(void *u) {
	(void)u; struct optpage *o = calloc(1, sizeof *o); snprintf(o->heading, sizeof o->heading, "TV"); o->saved = tv_saved;
	struct opt op = { O_CHOICE, "Free-TV channels of", "iptv_country", 0, { 0 }, { 0 }, 0 };
	static const char *const names[] = { "Italy", "United Kingdom", "United States", "Germany", "France", "Spain", "Switzerland", "Austria", "Netherlands", "Belgium", "Portugal", "Ireland", "Canada", "Australia", "Sweden", "Norway", "Denmark", "Finland", "Poland", "Greece", "None (only your own lists)" };
	static const char *const codes[] = { "it", "uk", "us", "de", "fr", "es", "ch", "at", "nl", "be", "pt", "ie", "ca", "au", "se", "no", "dk", "fi", "pl", "gr", "none" };
	int n = (int)(sizeof codes / sizeof *codes); for (int i = 0; i < n; i++) { op.choices[i] = names[i]; op.values[i] = codes[i]; } op.nch = n;
	const char *lang = getenv("LANG"); op.def = 0; if (lang) for (int i = 0; i < n - 1; i++) if (!strncmp(lang + 3, codes[i], 2) || (!strncmp(lang, "en_GB", 5) && !strcmp(codes[i], "uk"))) { char up[3] = { (char)g_ascii_toupper(codes[i][0]), (char)g_ascii_toupper(codes[i][1]), 0 }; if (!strncmp(lang + 3, up, 2)) op.def = i; }
	o->o[o->n++] = op;
	o->o[o->n++] = (struct opt){ O_CHECK, "Show channel numbers in the info bar", "tv_numbers", 1, { 0 }, { 0 }, 0 };
	opt_push(o);
}
static void set_pictures(void *u) {
	(void)u; struct optpage *o = calloc(1, sizeof *o); snprintf(o->heading, sizeof o->heading, "PICTURES");
	o->o[o->n++] = (struct opt){ O_CHOICE, "Transition type", "ss_transition", 0, { "Cross-fade", "Pan and zoom", "Animated" }, { "fade", "panzoom", "animated" }, 3 };
	o->o[o->n++] = (struct opt){ O_CHOICE, "Show each picture for", "ss_seconds", 2, { "3 seconds", "5 seconds", "8 seconds", "12 seconds", "20 seconds", "30 seconds" }, { "3", "5", "8", "12", "20", "30" }, 6 };
	o->o[o->n++] = (struct opt){ O_CHECK, "Show pictures in random order", "ss_shuffle", 0, { 0 }, { 0 }, 0 };
	o->o[o->n++] = (struct opt){ O_CHECK, "Show caption and tag information", "ss_captions", 0, { 0 }, { 0 }, 0 };
	opt_push(o);
}
static void set_music(void *u) {
	(void)u; struct optpage *o = calloc(1, sizeof *o); snprintf(o->heading, sizeof o->heading, "MUSIC");
	o->o[o->n++] = (struct opt){ O_CHECK, "Show the visualizer when music plays on its own", "auto_visualize", 0, { 0 }, { 0 }, 0 };
	o->o[o->n++] = (struct opt){ O_CHECK, "Play a slide show of your pictures while music plays", "music_slideshow", 0, { 0 }, { 0 }, 0 };
	opt_push(o);
}

/* Library Setup: the folders watched for each kind */
struct libset { int kind; };
static void libfolders_open(void *u);
static const char *kind_names[N_ROOTS] = { "Pictures", "Videos", "Music", "Recorded TV", "Games" };
static void folder_remove_done(int choice, void *u) {
	if (choice != 0) return;
	intptr_t v = (intptr_t)u; int kind = (int)(v >> 8), idx = (int)(v & 0xff);
	char roots[16][1024]; int n = lib_roots(kind, roots, 16);
	for (int i = idx; i + 1 < n; i++) memcpy(roots[i], roots[i + 1], 1024);
	lib_set_roots(kind, roots, n - 1); page_pop(); libfolders_open((void *)(intptr_t)kind); lib_rescan();
}
static void folder_remove(void *u) { dialog_show("LIBRARY SETUP", "Stop watching this folder? Its files stay where they are; they are only taken out of the library.", "Yes", "No", folder_remove_done, u); }
static void folder_add(void *u) {
	int kind = (int)(intptr_t)u;
	FILE *f = popen("wayhorn-dialog --file-selection --directory --title='Add a folder to the library' 2>/dev/null", "r");
	char path[1024] = ""; if (f) { if (fgets(path, sizeof path, f)) path[strcspn(path, "\n")] = 0; pclose(f); }
	if (!path[0]) return;
	char roots[16][1024]; int n = lib_roots(kind, roots, 16);
	for (int i = 0; i < n; i++) if (!strcmp(roots[i], path)) return;
	if (n < 16) snprintf(roots[n++], 1024, "%s", path);
	lib_set_roots(kind, roots, n); page_pop(); libfolders_open((void *)(intptr_t)kind); lib_rescan();
}
static char folder_labels[16][1024];
static void libfolders_open(void *u) {
	int kind = (int)(intptr_t)u;
	char h[64]; snprintf(h, sizeof h, "LIBRARY SETUP: %s", kind_names[kind]); for (char *c = h; *c; c++) *c = (char)g_ascii_toupper(*c);
	struct menu *m = menu_push("settings", h);
	char roots[16][1024]; int n = lib_roots(kind, roots, 16);
	for (int i = 0; i < n && i < 14; i++) { snprintf(folder_labels[i], sizeof folder_labels[i], "%s", roots[i]); menu_add(m, folder_labels[i], folder_remove, (void *)(intptr_t)((kind << 8) | i)); }
	menu_add(m, "Add Folder...", folder_add, (void *)(intptr_t)kind);
}
void library_setup_pub(void);
static void library_setup(void *u) {
	(void)u; struct menu *m = menu_push("settings", "LIBRARY SETUP");
	for (int k = 0; k < N_ROOTS; k++) menu_add(m, kind_names[k], libfolders_open, (void *)(intptr_t)k);
}
void library_setup_pub(void) { library_setup(NULL); }
static void set_jellyfin(void *u) { (void)u; jellyfin_settings(); }
static void set_games(void *u) { (void)u; void games_settings(void); games_settings(); }
static void set_tv_lists(void *u) { (void)u; tv_lists_settings(); }
static void set_tv_menu(void *u) {
	(void)u; struct menu *m = menu_push("settings", "TV");
	menu_add(m, "Channel Lists", set_tv_lists, NULL);
	menu_add(m, "Free-TV Country and Info Bar", set_tv, NULL);
}
void open_settings(void) {
	struct menu *m = menu_push("settings", NULL);
	menu_add(m, "General", set_general, NULL);
	menu_add(m, "TV", set_tv_menu, NULL);
	menu_add(m, "Games", set_games, NULL);
	menu_add(m, "Jellyfin", set_jellyfin, NULL);
	menu_add(m, "Pictures", set_pictures, NULL);
	menu_add(m, "Music", set_music, NULL);
	menu_add(m, "Library Setup", library_setup, NULL);
}

/* ---------- burn cd/dvd: what kind of disc ---------- */
static void burn_video(void *u) { (void)u; run_cmd("wayhorn-dvdmaker"); page_pop(); }
static void burn_data(void *u) { (void)u; run_cmd("wayhorn-explorer burn:/dev/sr0 || wayhorn-explorer"); page_pop(); }
static void burn_audio(void *u) { (void)u; run_cmd("wayhorn-wmp");   /* its Burn tab */ page_pop(); }
void open_burn(void) {
	struct menu *m = menu_push("burn cd/dvd", "SELECT DISC FORMAT");
	menu_add(m, "Audio CD", burn_audio, NULL);
	menu_add(m, "Data CD/DVD", burn_data, NULL);
	menu_add(m, "DVD Video", burn_video, NULL);
}

/* ---------- music search: type, the results narrow down ---------- */
struct search { char q[128]; struct entry *e; int n, cap, focus; };
static void search_build(struct search *s) {
	struct bpage tmp = { 0 }; tmp.kind = K_MUSIC;
	if (s->e) entries_free(s->e, s->n);
	if (s->q[0]) {
		for (int i = 0; i < lib_songs.n && tmp.n < 200; i++) {
			struct mitem *it = lib_songs.v[i];
			if (strcasestr(it->title, s->q) || strcasestr(it->artist, s->q) || strcasestr(it->album, s->q)) {
				struct entry *e = eadd(&tmp); e->type = E_SONG; e->item = it; e->label = strdup(it->title);
				char l[600]; snprintf(l, sizeof l, "%s - %s", or_unknown(it->artist, "Unknown Artist"), or_unknown(it->album, "Unknown Album")); e->sub1 = strdup(l);
			}
		}
	}
	s->e = tmp.e; s->n = tmp.n; s->cap = tmp.cap; s->focus = 0;
}
static void search_draw(cairo_t *cr, struct page *p, double now) {
	struct search *s = p->d;
	draw_corner_title(cr, "search", 1);
	text_mid(cr, F_REG, 18, "Type the name of a song, an artist or an album:", 224, 150, 700, 0, lightblue, 1);
	static const int g[4] = { 7, 7, 7, 7 }; draw_btn(cr, 0, 215, 172, 600, 56, 1);
	double w = text_mid(cr, F_LIGHT, 30, s->q, 228, 200, 570, 0, offwhite, 1);
	if (fmod(now, 1.0) < 0.55) { cairo_set_source_rgba(cr, C_OFFWHITE, 1); cairo_rectangle(cr, 230 + w, 184, 2, 32); cairo_fill(cr); }
	for (int i = 0; i < s->n && i < 9; i++) {
		double y = 270 + i * 46; bool f = i == s->focus;
		if (f) draw_btn(cr, 1, 215, y - 22, 750, 44, 1);
		text_mid(cr, f ? F_SEMI : F_REG, 20, s->e[i].label, 224, y, 380, 0, offwhite, 1);
		text_mid(cr, F_REG, 18, s->e[i].sub1, 620, y, 330, 0, lightblue, 1);
		add_hit(215, y - 23, 750, 46, HIT_PAGE + i);
	}
	if (s->q[0] && !s->n) text_mid(cr, F_REG, 20, "No matches.", 224, 270, 600, 0, offwhite, 1);
}
static void search_play(struct search *s) {
	if (!s->n) return;
	struct mitem **v = malloc(s->n * sizeof *v); for (int k = 0; k < s->n; k++) v[k] = s->e[k].item;
	play_songs(v, s->n, s->focus, false); free(v); sound("select_a"); open_now_playing();
}
static bool search_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct search *s = p->d; if (!down) return false;
	switch (sym) {
	case XKB_KEY_BackSpace: { size_t n = strlen(s->q); if (!n) return false; while (n && ((unsigned char)s->q[n - 1] & 0xC0) == 0x80) n--; if (n) n--; s->q[n] = 0; search_build(s); return true; }
	case XKB_KEY_Up: if (s->focus > 0) { s->focus--; sound("focus_a"); } return true;
	case XKB_KEY_Down: if (s->focus < s->n - 1 && s->focus < 8) { s->focus++; sound("focus_a"); } return true;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: search_play(s); return true;
	default: return false;
	}
}
static void search_text(struct page *p, const char *u, double now) { (void)now; struct search *s = p->d; if (strlen(s->q) + strlen(u) < sizeof s->q - 1) { strcat(s->q, u); search_build(s); } }
static void search_motion(struct page *p, int hit, double x, double y, double now) { (void)x; (void)y; (void)now; struct search *s = p->d; if (hit >= HIT_PAGE && hit - HIT_PAGE < s->n) s->focus = hit - HIT_PAGE; }
static bool search_click(struct page *p, int hit, double x, double y, double now) { search_motion(p, hit, x, y, now); if (hit >= HIT_PAGE) { search_play(p->d); return true; } return false; }
static void search_free(struct page *p) { struct search *s = p->d; if (s->e) entries_free(s->e, s->n); free(s); }
static const struct page_ops search_ops = { .draw = search_draw, .key = search_key, .motion = search_motion, .click = search_click, .text = search_text, .free = search_free };
void open_music_search(void) { page_push(page_new(&search_ops, calloc(1, sizeof(struct search)), "search")); }

/* ---------- a line of text: the field as the search's, the keyboard types into it ---------- */
struct prompt { char title[64], label[200], text[600]; bool secret; void (*done)(const char *, void *); void *u; };
static void prompt_draw(cairo_t *cr, struct page *p, double now) {
	struct prompt *q = p->d;
	draw_corner_title(cr, q->title, 1);
	draw_text_box(cr, F_REG, 20, q->label, 224, 160, 700, 3, offwhite, 1);
	draw_btn(cr, 0, 215, 262, 640, 56, 1);
	char shown[600]; if (q->secret) { size_t n = g_utf8_strlen(q->text, -1); size_t k = 0; for (size_t i = 0; i < n && k + 3 < sizeof shown; i++) { memcpy(shown + k, "\u25cf", 3); k += 3; } shown[k] = 0; } else snprintf(shown, sizeof shown, "%s", q->text);
	double w = text_mid(cr, F_REG, 24, shown, 230, 290, 600, 0, offwhite, 1);
	if (fmod(now, 1.0) < 0.55) { cairo_set_source_rgba(cr, C_OFFWHITE, 1); cairo_rectangle(cr, 232 + w, 274, 2, 32); cairo_fill(cr); }
	static const char *const b[] = { "OK", "Cancel" };
	draw_button_list(cr, b, 2, 0, false, 224, 368, 268, 54, HIT_PAGE + 800, 1);
	draw_text_w(cr, F_REG, 16, "Type with the keyboard, then press Enter.", 224, 470, 700, 0, lightblue, 0.8);
}
static void prompt_finish(struct page *p, bool ok) {
	struct prompt *q = p->d; void (*done)(const char *, void *) = q->done; void *u = q->u; char *t = strdup(q->text);
	sound("select_a"); page_pop();
	if (ok && done) done(t, u);
	free(t);
}
static bool prompt_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct prompt *q = p->d; if (!down) return true;
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { prompt_finish(p, true); return true; }
	if (sym == XKB_KEY_Escape) { prompt_finish(p, false); return true; }
	if (sym == XKB_KEY_BackSpace) { size_t n = strlen(q->text); if (!n) { prompt_finish(p, false); return true; } while (n && ((unsigned char)q->text[n - 1] & 0xC0) == 0x80) n--; if (n) n--; q->text[n] = 0; return true; }
	return true;
}
static void prompt_text(struct page *p, const char *u, double now) { (void)now; struct prompt *q = p->d; if (strlen(q->text) + strlen(u) < sizeof q->text - 1) strcat(q->text, u); }
static bool prompt_click(struct page *p, int hit, double x, double y, double now) { (void)x; (void)y; (void)now; if (hit == HIT_PAGE + 800) prompt_finish(p, true); else if (hit == HIT_PAGE + 801) prompt_finish(p, false); return true; }
static void prompt_free(struct page *p) { struct prompt *q = p->d; memset(q->text, 0, sizeof q->text); free(q); }   /* a password does not linger */
static const struct page_ops prompt_ops = { .draw = prompt_draw, .key = prompt_key, .click = prompt_click, .text = prompt_text, .free = prompt_free };
void text_prompt(const char *title, const char *label, const char *initial, bool secret, void (*done)(const char *, void *), void *u) {
	struct prompt *q = calloc(1, sizeof *q);
	snprintf(q->title, sizeof q->title, "%s", title); snprintf(q->label, sizeof q->label, "%s", label); snprintf(q->text, sizeof q->text, "%s", initial ? initial : "");
	q->secret = secret; q->done = done; q->u = u;
	page_push(page_new(&prompt_ops, q, title));
}
