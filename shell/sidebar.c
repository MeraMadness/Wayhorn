#define _GNU_SOURCE
/* wayhorn-sidebar: the Windows Sidebar with gadgets: analog clock, CPU/memory
 * meter (live from /proc) and a picture slide show. A docked glass bar on the
 * right edge that reserves its space (windows and maximize respect it). */

#include <cairo.h>
#include <dirent.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <linux/input-event-codes.h>
#include <malloc.h>
#include <math.h>
#include <fcntl.h>
#include <errno.h>
#include <ctype.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include "gplugin.h"
#include "gplugdraw.h"
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "overlay.h"
#include "sbtray.h"
#include "ui.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

/* Vista's docked sidebar, measured on a real one (96 dpi): 150 px wide, no background panel (the gadgets
 * float over the wallpaper), gadgets 130 px wide at x=11 with 10 px between them, the first at y=47,
 * and a small pill with + and the page arrows at the top right. */
#define SB_W      150
#define GADGET_W  130
#define GADGET_X  11
#define GAP       10
#define GADGET_Y0 47

/* artwork extracted from the user's Vista install (tools/extract-sidebar-assets.sh) */
static cairo_surface_t *art(const char *rel) {
	static struct { char name[96]; cairo_surface_t *s; } cache[160];
	static int n;
	for (int i = 0; i < n; i++) if (!strcmp(cache[i].name, rel)) return cache[i].s;
	char path[1100];
	snprintf(path, sizeof path, "%s/sidebar/%s", ui_assets_dir(), rel);
	cairo_surface_t *img = cairo_image_surface_create_from_png(path);
	if (cairo_surface_status(img) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(img); img = NULL; }
	if (n < 160) { snprintf(cache[n].name, sizeof cache[n].name, "%s", rel); cache[n++].s = img; }
	return img;
}

/* one frame (height `fh`) of a vertical sprite sheet */
static void paint_frame(cairo_t *cr, cairo_surface_t *sheet, double x, double y, int fh, int frame) {
	if (!sheet) return;
	cairo_save(cr);
	cairo_rectangle(cr, x, y, cairo_image_surface_get_width(sheet), fh);
	cairo_clip(cr);
	cairo_set_source_surface(cr, sheet, x, y - frame * fh);
	cairo_paint(cr);
	cairo_restore(cr);
}

/* ---------- CPU / memory ---------- */

static double cpu_pct, mem_pct;
static unsigned long long prev_total, prev_idle;

static void sample(void) {
	FILE *f = fopen("/proc/stat", "r");
	if (f) {
		unsigned long long u, n, s, idle, io, irq, sirq, steal;
		if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &u, &n, &s, &idle, &io, &irq, &sirq, &steal) >= 8) {
			unsigned long long total = u + n + s + idle + io + irq + sirq + steal, idl = idle + io;
			if (prev_total && total > prev_total)
				cpu_pct = 100.0 * (double)((total - prev_total) - (idl - prev_idle)) / (double)(total - prev_total);
			prev_total = total; prev_idle = idl;
		}
		fclose(f);
	}
	f = fopen("/proc/meminfo", "r");
	if (f) {
		char key[64]; unsigned long long v, total = 0, avail = 0;
		char line[128];
		while (fgets(line, sizeof line, f)) {
			if (sscanf(line, "%63[^:]: %llu", key, &v) == 2) {
				if (!strcmp(key, "MemTotal")) total = v;
				else if (!strcmp(key, "MemAvailable")) avail = v;
			}
		}
		fclose(f);
		if (total) mem_pct = 100.0 * (double)(total - avail) / (double)total;
	}
	if (cpu_pct < 0) cpu_pct = 0;
	if (cpu_pct > 100) cpu_pct = 100;
}

/* ---------- slide show ---------- */

#define PIC_W 120   /* picture area inside the 130x100 glass frame, at (4, 5) */
#define PIC_H 90
static char *pics[128];
static int n_pics, cur_pic = -1;
static cairo_surface_t *pic_surf;     /* the current picture scaled to fit inside PIC_W x PIC_H */
static int pic_ticks;
static bool slide_playing = true;

/* ---------- per-gadget options (the wrench), written by wayhorn-gadgetopts to ~/.config/wayhorn/gadget-settings ---------- */
static struct {
	char wloc[128];          /* weather.location */
	bool wf;                 /* weather.fahrenheit */
	bool csec;               /* clock.seconds: the second hand */
	char sdir[512];          /* slide.dir */
	int sdelay;              /* slide.seconds */
	char cname[48];          /* clock.name */
	char cskin[16];          /* clock.skin: trad, system, cronometer, diner, flower, modern, square, novelty */
	char czone[64];          /* clock.zone: "Asia/Tokyo"; "" the computer's */
} gs = { .sdelay = 5 };
static time_t gs_mtime;

static void gs_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/gadget-settings", home ? home : ".");
}

static void gs_load(void) {
	const char *el = getenv("WAYHORN_WEATHER_LOCATION"), *ed = getenv("WAYHORN_SLIDESHOW_DIR");
	snprintf(gs.wloc, sizeof gs.wloc, "%s", el ? el : "");
	snprintf(gs.sdir, sizeof gs.sdir, "%s", ed ? ed : "");
	gs.wf = gs.csec = false; gs.sdelay = 5; gs.cname[0] = gs.cskin[0] = gs.czone[0] = 0;
	char path[600], line[700];
	gs_path(path, sizeof path);
	FILE *f = fopen(path, "r");
	if (!f) { gs_mtime = 0; return; }
	struct stat st;
	if (fstat(fileno(f), &st) == 0) gs_mtime = st.st_mtime;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		char *eq = strchr(line, '=');
		if (!eq) continue;
		*eq = 0;
		const char *k = line, *v = eq + 1;
		if (!strcmp(k, "weather.location")) snprintf(gs.wloc, sizeof gs.wloc, "%s", v);
		else if (!strcmp(k, "weather.fahrenheit")) gs.wf = atoi(v) != 0;
		else if (!strcmp(k, "clock.seconds")) gs.csec = atoi(v) != 0;
		else if (!strcmp(k, "slide.dir")) snprintf(gs.sdir, sizeof gs.sdir, "%s", v);
		else if (!strcmp(k, "slide.seconds")) gs.sdelay = atoi(v) < 1 ? 5 : atoi(v);
		else if (!strcmp(k, "clock.name")) snprintf(gs.cname, sizeof gs.cname, "%s", v);
		else if (!strcmp(k, "clock.skin")) snprintf(gs.cskin, sizeof gs.cskin, "%.15s", v);
		else if (!strcmp(k, "clock.zone")) snprintf(gs.czone, sizeof gs.czone, "%.63s", v);
	}
	fclose(f);
}

static void add_pics_from(const char *dir) {
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d)) && n_pics < 128) {
		size_t n = strlen(e->d_name);
		if (n > 4 && (!strcasecmp(e->d_name + n - 4, ".jpg") || !strcasecmp(e->d_name + n - 4, ".png") ||
				(n > 5 && !strcasecmp(e->d_name + n - 5, ".jpeg")))) {
			char p[1024];
			snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
			pics[n_pics++] = strdup(p);
		}
	}
	closedir(d);
}

/* $WAYHORN_SLIDESHOW_DIR, else ~/Pictures, else Vista's own sample picture */
static void scan_pics(void) {
	const char *dir = gs.sdir[0] ? gs.sdir : NULL;
	if (dir) add_pics_from(dir);
	else {
		const char *home = getenv("HOME");
		char p[1024];
		if (home) { snprintf(p, sizeof p, "%s/Pictures", home); add_pics_from(p); }
	}
	if (!n_pics) {
		char p[1100];
		snprintf(p, sizeof p, "%s/sidebar/slide/garden.jpg", ui_assets_dir());
		if (access(p, R_OK) == 0) pics[n_pics++] = strdup(p);
	}
}

static void load_pic(int idx) {
	if (pic_surf) { cairo_surface_destroy(pic_surf); pic_surf = NULL; }
	if (!n_pics) return;
	cur_pic = ((idx % n_pics) + n_pics) % n_pics;
	/* decode straight to twice the gadget size: a full-resolution photo would be tens of megabytes for a 120x90 thumbnail */
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_size(pics[cur_pic], PIC_W * 2, PIC_H * 2, NULL);
	if (!pb) return;
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
	int rs = gdk_pixbuf_get_rowstride(pb), ch = gdk_pixbuf_get_n_channels(pb);
	const guchar *px = gdk_pixbuf_get_pixels(pb);
	cairo_surface_t *full = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	guint32 *dst = (guint32 *)cairo_image_surface_get_data(full);
	int ds = cairo_image_surface_get_stride(full) / 4;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			const guchar *p = px + y * rs + x * ch;
			guint a = ch == 4 ? p[3] : 255;
			dst[y * ds + x] = (a << 24) | ((p[0] * a / 255) << 16) | ((p[1] * a / 255) << 8) | (p[2] * a / 255);
		}
	cairo_surface_mark_dirty(full);
	g_object_unref(pb);
	/* the gadget fits the picture inside 120x90 keeping its proportions (never enlarging it past that box) */
	double s2 = fmin((double)PIC_W / w, (double)PIC_H / h);
	int tw = (int)lround(w * s2), th = (int)lround(h * s2);
	if (tw < 1) tw = 1;
	if (th < 1) th = 1;
	pic_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, tw, th);
	cairo_t *cr = cairo_create(pic_surf);
	cairo_scale(cr, (double)tw / w, (double)th / h);
	cairo_set_source_surface(cr, full, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(full);
#ifdef __GLIBC__
	malloc_trim(0);                       /* hand the decoder's scratch memory back (glibc only) */
#endif
}

/* ---------- drawing ---------- */

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

/* Calendar: Vista's day page (white on weekdays, orange on weekends) */
static void draw_calendar_gadget(cairo_t *cr, double x, double y, const struct tm *now) {
	bool hot = now->tm_wday == 0 || now->tm_wday == 6;
	cairo_surface_t *page = art(hot ? "calendar/page_orange.png" : "calendar/page.png");
	if (page) { cairo_set_source_surface(cr, page, x, y); cairo_paint(cr); }
	char month[48], day[8], wd[32];
	strftime(month, sizeof month, "%B %Y", now);
	snprintf(day, sizeof day, "%d", now->tm_mday);
	strftime(wd, sizeof wd, "%A", now);
	double r = hot ? 1 : 0.27, g = hot ? 1 : 0.27, b = hot ? 1 : 0.27;
	ui_text(cr, "Segoe UI Bold 9", month, x, y + 18, GADGET_W, 1, r, g, b, 1, false);
	ui_text(cr, "Segoe UI 56", day, x, y + 19, GADGET_W, 1, r, g, b, 1, false);
	ui_text(cr, "Segoe UI Bold 10", wd, x, y + 108, GADGET_W, 1, r, g, b, 1, false);
}

/* ---------- Picture Puzzle: a 4x4 sliding puzzle made from one of your pictures ---------- */

static bool in_rect(struct rect r, double x, double y);
#define PZ_N 4
#define PZ_TILE 28
#define PZ_BOARD (PZ_N * PZ_TILE)
static int pz[PZ_N * PZ_N];             /* the tile on each square, 0..14; 15 = the empty square */
static bool pz_ready, pz_solved, pz_shuffled;
static cairo_surface_t *pz_img;         /* the picture, cropped square, PZ_BOARD x PZ_BOARD */
static struct rect pz_board;
static int pz_moves;

static int pz_empty(void) { for (int i = 0; i < PZ_N * PZ_N; i++) if (pz[i] == PZ_N * PZ_N - 1) return i; return 0; }
static bool pz_is_solved(void) { for (int i = 0; i < PZ_N * PZ_N; i++) if (pz[i] != i) return false; return true; }

static void pz_load_image(void) {
	if (pz_img) { cairo_surface_destroy(pz_img); pz_img = NULL; }
	char fallback[640];
	snprintf(fallback, sizeof fallback, "%.560s/sidebar/slide/garden.jpg", ui_assets_dir());
	const char *file = n_pics ? pics[rand() % n_pics] : fallback;
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_size(file, PZ_BOARD * 3, PZ_BOARD * 3, NULL);
	if (!pb) return;
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), side = w < h ? w : h;
	GdkPixbuf *sq = gdk_pixbuf_new_subpixbuf(pb, (w - side) / 2, (h - side) / 2, side, side);   /* the middle square */
	GdkPixbuf *sc = gdk_pixbuf_scale_simple(sq, PZ_BOARD, PZ_BOARD, GDK_INTERP_BILINEAR);
	g_object_unref(sq); g_object_unref(pb);
	if (!sc) return;
	int rs = gdk_pixbuf_get_rowstride(sc), ch = gdk_pixbuf_get_n_channels(sc);
	const guchar *px = gdk_pixbuf_get_pixels(sc);
	pz_img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, PZ_BOARD, PZ_BOARD);
	guint32 *dst = (guint32 *)cairo_image_surface_get_data(pz_img);
	int ds = cairo_image_surface_get_stride(pz_img) / 4;
	for (int y = 0; y < PZ_BOARD; y++)
		for (int x = 0; x < PZ_BOARD; x++) {
			const guchar *p = px + y * rs + x * ch;
			dst[y * ds + x] = 0xff000000u | (p[0] << 16) | (p[1] << 8) | p[2];
		}
	cairo_surface_mark_dirty(pz_img);
	g_object_unref(sc);
#ifdef __GLIBC__
	malloc_trim(0);
#endif
}

/* shuffle with random legal moves, so the puzzle is always solvable */
static void pz_shuffle(void) {
	for (int i = 0; i < PZ_N * PZ_N; i++) pz[i] = i;
	int e = PZ_N * PZ_N - 1, last = -1;
	for (int k = 0; k < 220; k++) {
		int r = e / PZ_N, c = e % PZ_N, opts[4], n = 0;
		if (r > 0) opts[n++] = e - PZ_N;
		if (r < PZ_N - 1) opts[n++] = e + PZ_N;
		if (c > 0) opts[n++] = e - 1;
		if (c < PZ_N - 1) opts[n++] = e + 1;
		int pick = opts[rand() % n];
		for (int tries = 0; pick == last && n > 1 && tries < 8; tries++) pick = opts[rand() % n];   /* no immediate undo */
		int t = pz[pick]; pz[pick] = pz[e]; pz[e] = t;
		last = e; e = pick;
	}
	if (pz_is_solved()) { int t = pz[0]; pz[0] = pz[1]; pz[1] = t; }   /* (never hand out a solved board) */
	pz_solved = false; pz_shuffled = true; pz_moves = 0;
}

static void draw_puzzle(cairo_t *cr, double x, double y, bool hot) {
	(void)hot;
	if (!pz_ready) { pz_ready = true; pz_load_image(); pz_shuffle(); }
	/* a wooden frame */
	cairo_pattern_t *wood = cairo_pattern_create_linear(x, y, x, y + 130);
	cairo_pattern_add_color_stop_rgb(wood, 0, 0.62, 0.41, 0.22);
	cairo_pattern_add_color_stop_rgb(wood, 0.5, 0.45, 0.28, 0.13);
	cairo_pattern_add_color_stop_rgb(wood, 1, 0.33, 0.19, 0.08);
	rounded(cr, x + 0.5, y + 0.5, 129, 129, 5);
	cairo_set_source(cr, wood); cairo_fill_preserve(cr); cairo_pattern_destroy(wood);
	cairo_set_source_rgba(cr, 0.1, 0.05, 0.02, 0.9); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_set_source_rgba(cr, 1, 0.85, 0.6, 0.35);                       /* the light edge */
	rounded(cr, x + 1.5, y + 1.5, 127, 127, 4); cairo_stroke(cr);
	double bx = x + (130 - PZ_BOARD) / 2.0, by = y + (130 - PZ_BOARD) / 2.0;
	pz_board = (struct rect){ bx, by, PZ_BOARD, PZ_BOARD };
	cairo_set_source_rgb(cr, 0.08, 0.05, 0.03);
	cairo_rectangle(cr, bx - 1, by - 1, PZ_BOARD + 2, PZ_BOARD + 2); cairo_fill(cr);
	for (int p = 0; p < PZ_N * PZ_N; p++) {
		int t = pz[p];
		if (t == PZ_N * PZ_N - 1 && !pz_solved) continue;               /* the empty square */
		double dx = bx + (p % PZ_N) * PZ_TILE, dy = by + (p / PZ_N) * PZ_TILE;
		cairo_save(cr);
		cairo_rectangle(cr, dx, dy, PZ_TILE, PZ_TILE); cairo_clip(cr);
		if (pz_img) {
			cairo_set_source_surface(cr, pz_img, dx - (t % PZ_N) * PZ_TILE, dy - (t / PZ_N) * PZ_TILE);
			cairo_paint(cr);
		} else { cairo_set_source_rgb(cr, 0.5, 0.6, 0.7); cairo_paint(cr); }
		cairo_restore(cr);
		if (!pz_solved) { cairo_set_source_rgba(cr, 0, 0, 0, 0.55); cairo_set_line_width(cr, 1); cairo_rectangle(cr, dx + 0.5, dy + 0.5, PZ_TILE - 1, PZ_TILE - 1); cairo_stroke(cr); }
	}
	if (pz_solved) {
		cairo_set_source_rgba(cr, 0, 0, 0, 0.55); cairo_rectangle(cr, bx, by + PZ_BOARD / 2 - 14, PZ_BOARD, 28); cairo_fill(cr);
		ui_text(cr, ui_font, "Solved! Click to shuffle", bx, by + PZ_BOARD / 2 - 9, PZ_BOARD, 1, 1, 1, 1, 1, false);
	}
}

static void puzzle_click(double x, double y) {
	if (!in_rect(pz_board, x, y)) return;
	if (pz_solved) { pz_load_image(); pz_shuffle(); return; }              /* a new picture and a new shuffle */
	int c = (int)((x - pz_board.x) / PZ_TILE), r = (int)((y - pz_board.y) / PZ_TILE);
	if (c < 0 || c >= PZ_N || r < 0 || r >= PZ_N) return;
	int p = r * PZ_N + c, e = pz_empty();
	int dr = abs(p / PZ_N - e / PZ_N), dc = abs(p % PZ_N - e % PZ_N);
	if (dr + dc != 1) {                                                    /* a whole row or column slides, as on a real puzzle */
		if (!((dr == 0 || dc == 0) && dr + dc > 1)) return;
		int step = dr == 0 ? (p < e ? 1 : -1) : (p < e ? PZ_N : -PZ_N);
		for (int q2 = e; q2 != p; q2 -= step) { pz[q2] = pz[q2 - step]; }
		pz[p] = PZ_N * PZ_N - 1;
		pz_moves++;
	} else { int t = pz[p]; pz[p] = pz[e]; pz[e] = t; pz_moves++; }
	if (pz_shuffled && pz_is_solved()) pz_solved = true;
}

/* ---------- gadgets: table, persistence, notes ---------- */

/* Vista's defaults are Clock, Feed Headlines and Slide Show; the others are in the gallery */
enum gadget { G_CLOCK, G_FEED, G_SLIDE, G_CAL, G_CPU, G_NOTE, G_WEATHER, G_PUZZLE, G_WELCOME, G_DISK, G_COUNT };
#define G_MAX (G_COUNT + GPLUG_MAX)
static int n_g = G_COUNT;                         /* the built-in gadgets, then the add-ons found in the gadget folders */
static const char *gid[G_MAX] = { "clock", "feed", "slideshow", "calendar", "cpu", "notes", "weather", "puzzle", "welcome", "disk" };
static const char *gname[G_MAX] = { "Clock", "Feed Headlines", "Slide Show", "Calendar", "CPU Meter", "Notes", "Weather", "Picture Puzzle", "Welcome Center", "Drive Meter" };
static int gheight[G_MAX] = { 130, 173, 100, 141, 103, 121, 67, 130, 112, 96 };
static struct gplug plug[GPLUG_MAX]; static struct gplug_run prun[GPLUG_MAX]; static int n_plug;
static void plugins_init(void) {                  /* the add-on gadgets take the ids after the built-in ones */
	n_plug = gplug_scan(plug, GPLUG_MAX);
	for (int i = 0; i < n_plug; i++) { gid[G_COUNT + i] = plug[i].id; gname[G_COUNT + i] = plug[i].name; gheight[G_COUNT + i] = plug[i].height; }
	n_g = G_COUNT + n_plug;
}

static struct { bool autostart, ontop, left; int monitor; } sset = { true, false, false, 1 };

/* ---------- floating gadgets: dragged out of the sidebar they live on the desktop, one `wayhorn-sidebar --float <id>` each ---------- */
static bool fmode;                       /* this process is one floating gadget */
static int fgadget = -1;
static int fm_h, fm_top;                 /* distance from the docking edge (the side the sidebar is on) and from the top */
static bool drag_outside;                /* the pointer left the sidebar while dragging: dropping floats the gadget */

static void floats_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/sidebar-floats", home ? home : ".");
}
/* "<id> <h> <top>" per line; `id` NULL: just list them through cb */
static bool floats_get(const char *id, int *h, int *top) {
	char p[600], line[200];
	floats_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) return false;
	bool found = false;
	while (fgets(line, sizeof line, f)) {
		char nm[64]; int a, b;
		if (sscanf(line, "%63s %d %d", nm, &a, &b) == 3 && !strcmp(nm, id)) { *h = a; *top = b; found = true; }
	}
	fclose(f);
	return found;
}
static void floats_set(const char *id, int h, int top, bool remove) {
	char p[600], line[200], keep[4096] = "";
	floats_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			char nm[64];
			if (sscanf(line, "%63s", nm) == 1 && strcmp(nm, id) && strlen(keep) + strlen(line) < sizeof keep - 1) strcat(keep, line);
		}
		fclose(f);
	} else {
		char d[600]; snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	}
	f = fopen(p, "w");
	if (!f) return;
	fputs(keep, f);
	if (!remove) fprintf(f, "%s %d %d\n", id, h, top);
	fclose(f);
}
static void spawn_self(const char *a1, const char *a2) {
	char self[512];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	if (n <= 0) return;
	self[n] = 0;
	if (fork() == 0) { setsid(); execl(self, self, a1, a2, (char *)NULL); _exit(127); }
}
static bool avail[G_MAX];              /* weather is only offered when a location is configured */
static bool on[G_MAX];
static int order[G_MAX];               /* display order (gadget ids), persisted by the config file's line order */
static struct rect grect[G_MAX];       /* where each gadget was last drawn (w == 0: not shown) */
static int hover_g = -1;
static bool sb_hover;                    /* the pointer is somewhere over the sidebar: Vista shows its glass panel */
static bool gallery;
static struct rect plus_rect, gal_item[G_MAX];
static struct rect lh_search;                    /* the Longhorn sidebar's Search box (w == 0: none) */
static double mx = -1, my = -1;
static int press_g = -1;                 /* gadget under the pointer at button press */
static double press_x, press_y;
static bool dragging;
static bool dnd_over;                    /* a gadget is being dragged in from the Gadget Gallery */
static int drop_target = -2;             /* gadget the dragged one would be inserted before (-1: at the end) */

static time_t cfg_mtime_hint;            /* mtime of our own last write: not a change by the gallery */

static void config_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/sidebar", home ? home : ".");
}

static void load_config(void) {
	for (int i = 0; i < n_g; i++) { on[i] = avail[i] && (i == G_CLOCK || i == G_FEED || i == G_SLIDE); order[i] = i; }
	char path[512], line[128];
	config_path(path, sizeof path);
	FILE *f = fopen(path, "r");
	if (!f) return;
	for (int i = 0; i < n_g; i++) on[i] = false;
	int n = 0;
	bool placed[G_MAX] = { false };
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		for (int i = 0; i < n_g; i++)
			if (!strcmp(line, gid[i]) && !placed[i] && avail[i]) { on[i] = true; placed[i] = true; order[n++] = i; }
	}
	fclose(f);
	for (int i = 0; i < n_g; i++) if (!placed[i]) order[n++] = i; /* closed gadgets keep their slot at the end */
}

static void save_config(void) {
	char path[512];
	config_path(path, sizeof path);
	char dir[512];
	snprintf(dir, sizeof dir, "%s", path);
	*strrchr(dir, '/') = 0;
	char parent[512];
	snprintf(parent, sizeof parent, "%s", dir);
	*strrchr(parent, '/') = 0;
	mkdir(parent, 0755); mkdir(dir, 0755);
	FILE *f = fopen(path, "w");
	if (!f) return;
	for (int k = 0; k < n_g; k++) if (on[order[k]]) fprintf(f, "%s\n", gid[order[k]]);
	fclose(f);
	{ struct stat st; if (stat(path, &st) == 0) cfg_mtime_hint = st.st_mtime; }
}

/* ---- weather: wttr.in, fetched in the background, only if WAYHORN_WEATHER_LOCATION is set ---- */
static char wx_temp[32], wx_cond[64], wx_place[64];
static int wx_state;                     /* 0 not fetched, 1 loading, 2 ok, 3 failed */
static FILE *wx_pipe;
static char wx_buf[512];
static size_t wx_len;
static time_t wx_last;

static void weather_start(void) {
	const char *fake = getenv("WAYHORN_WEATHER_FAKE");              /* developer knob: "12°C|Partly cloudy|Rome" */
	if (fake) { char *c1 = strchr(fake, '|'), *c2 = c1 ? strchr(c1 + 1, '|') : NULL; if (c2) { snprintf(wx_temp, sizeof wx_temp, "%.*s", (int)(c1 - fake), fake); snprintf(wx_cond, sizeof wx_cond, "%.*s", (int)(c2 - c1 - 1), c1 + 1); snprintf(wx_place, sizeof wx_place, "%s", c2 + 1); wx_state = 2; return; } }
	const char *loc = gs.wloc;
	if (!*loc) { wx_state = 4; return; }          /* no location yet: the gadget asks for one */
	if (wx_pipe) return;
	char enc[200] = "";
	size_t j = 0;
	for (const char *c = loc; *c && j + 4 < sizeof enc; c++) {
		if (isalnum((unsigned char)*c) || *c == ',' || *c == '-') enc[j++] = *c;
		else if (*c == ' ') enc[j++] = '+';
		else j += snprintf(enc + j, sizeof enc - j, "%%%02X", (unsigned char)*c);
	}
	char cmd[400];
	snprintf(cmd, sizeof cmd, "curl -sf --max-time 10 -A wayhorn 'https://wttr.in/%s?%c&format=%%t|%%C|%%l' 2>/dev/null", enc, gs.wf ? 'u' : 'm');
	wx_pipe = popen(cmd, "r");
	if (!wx_pipe) { wx_state = 3; return; }
	fcntl(fileno(wx_pipe), F_SETFL, fcntl(fileno(wx_pipe), F_GETFL) | O_NONBLOCK);
	wx_len = 0;
	wx_state = wx_state == 2 ? 2 : 1;
	wx_last = time(NULL);
}

static void weather_poll(void) {
	if (!avail[G_WEATHER]) return;
	if (!wx_pipe) {
		if (wx_state == 4 && !*gs.wloc) return;
		if (wx_state == 0 || time(NULL) - wx_last > 900) weather_start();
		return;
	}
	ssize_t n = read(fileno(wx_pipe), wx_buf + wx_len, sizeof wx_buf - 1 - wx_len);
	if (n > 0) { wx_len += n; return; }
	if (n < 0 && errno == EAGAIN) return;
	/* EOF: parse "temp|condition|place" */
	pclose(wx_pipe);
	wx_pipe = NULL;
	wx_buf[wx_len] = 0;
	char *a = wx_buf, *b = a ? strchr(a, '|') : NULL, *c = b ? strchr(b + 1, '|') : NULL;
	if (!b || !c) { wx_state = wx_state == 2 ? 2 : 3; return; }
	*b = 0; *c = 0;
	c++;
	c[strcspn(c, "\r\n")] = 0;
	snprintf(wx_temp, sizeof wx_temp, "%.31s", a[0] == '+' ? a + 1 : a);
	snprintf(wx_cond, sizeof wx_cond, "%.63s", b + 1);
	snprintf(wx_place, sizeof wx_place, "%.63s", c);
	wx_state = 2;
}

/* the Weather gadget as Vista draws it: the backdrop, the picture for the sky, two highlight layers, the temperature and the place
 * (art and layout from Weather.Gadget in the install image; the sky -> picture and backdrop rules are the gadget's own weather.js) */
static void draw_weather(cairo_t *cr, double x, double y) {
	if (wx_state != 2) {
		cairo_surface_t *b = art("weather/BLUEDOCKED-base.png");
		if (b) { cairo_set_source_surface(cr, b, x, y); cairo_paint(cr); }
		ui_text(cr, ui_font, wx_state == 4 ? "Click the wrench to choose a location" : wx_state == 3 ? "Weather unavailable" : "Loading weather...", x + 8, y + 26,
			GADGET_W - 16, 1, 0, 0, 0, 0.85, false);
		return;
	}
	char lc[64];
	snprintf(lc, sizeof lc, "%s", wx_cond);
	for (char *p = lc; *p; p++) *p = tolower((unsigned char)*p);
	const char *state = "sun", *back = "BLUE";
	if (strstr(lc, "thunder")) { state = "thunderstorm"; back = "GRAY"; }
	else if (strstr(lc, "hail") || strstr(lc, "ice pellets")) { state = "hail"; back = "GRAY"; }
	else if (strstr(lc, "snow") || strstr(lc, "sleet") || strstr(lc, "blizzard")) { state = "snow"; back = "GRAY"; }
	else if (strstr(lc, "shower") || strstr(lc, "drizzle")) { state = "few-showers"; back = "GRAY"; }
	else if (strstr(lc, "rain")) { state = "rainy"; back = "GRAY"; }
	else if (strstr(lc, "fog") || strstr(lc, "mist") || strstr(lc, "haze")) { state = "foggy"; back = "GRAY"; }
	else if (strstr(lc, "partly") || strstr(lc, "patchy")) { state = "partly-cloudy"; back = "BLUE"; }
	else if (strstr(lc, "cloud") || strstr(lc, "overcast")) { state = "cloudy"; back = "GRAY"; }
	else if (strstr(lc, "wind") || strstr(lc, "gale")) { state = "windy"; back = "BLUE"; }
	time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
	bool night = tm.tm_hour < 6 || tm.tm_hour >= 20;
	if (night) back = "BLACK";
	char path[96];
	snprintf(path, sizeof path, "weather/%sDOCKED-base.png", back); cairo_surface_t *img = art(path);
	if (img) { cairo_set_source_surface(cr, img, x, y); cairo_paint(cr); }
	snprintf(path, sizeof path, "weather/docked_%s.png", state); img = art(path);
	if (img) { cairo_set_source_surface(cr, img, x, y); cairo_paint(cr); }
	for (int h = 1; h <= 2; h++) {
		snprintf(path, sizeof path, "weather/%sDOCKED-highlight-0%d.png", back, h); img = art(path);
		if (img) { cairo_set_source_surface(cr, img, x + 3, y + 3); cairo_paint(cr); }
	}
	double ink = night ? 1 : 0;
	/* the temperature reads like "12°C": the gadget shows the number and the degree sign only */
	char t[32]; snprintf(t, sizeof t, "%s", wx_temp);
	size_t n = strlen(t); while (n && (t[n - 1] == 'C' || t[n - 1] == 'F')) t[--n] = 0;
	bool segoe = strstr(ui_font, "Segoe") != NULL;
	const char *tf = segoe ? "Segoe UI 18" : "Sans 18";
	if (night) ui_text(cr, tf, t, x + 54, y - 3 + 3, 70, 2, 0, 0, 0, 0.6, false);
	ui_text(cr, tf, t, x + 54, y - 3 + 1, 70, 2, ink, ink, ink, 1, false);
	if (night) ui_text(cr, ui_font, wx_place, x + 7, y + 34 + 1, 116, 2, 0, 0, 0, 0.6, false);
	ui_text(cr, ui_font, wx_place, x + 6, y + 34, 116, 2, ink, ink, ink, 1, false);
}

/* the sticky note */
static char note[1024];
static bool editing, blink = true;

static void note_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.local/state/wayhorn/note.txt", home ? home : ".");
}

static void load_note(void) {
	char path[512];
	note_path(path, sizeof path);
	FILE *f = fopen(path, "r");
	if (!f) { snprintf(note, sizeof note, "Click to write a note"); return; }
	size_t n = fread(note, 1, sizeof note - 1, f);
	note[n] = 0;
	fclose(f);
}

static void save_note(void) {
	char path[512], dir[512], parent[512];
	note_path(path, sizeof path);
	snprintf(dir, sizeof dir, "%s", path);
	*strrchr(dir, '/') = 0;
	snprintf(parent, sizeof parent, "%s", dir);
	*strrchr(parent, '/') = 0;
	mkdir(parent, 0755); mkdir(dir, 0755);
	FILE *f = fopen(path, "w");
	if (!f) return;
	fputs(note, f);
	fclose(f);
}

static void draw_note(cairo_t *cr, double x, double y) {
	const double w = GADGET_W, h = 121;
	cairo_surface_t *paper = art("notes/yellow.png");
	if (paper) { cairo_set_source_surface(cr, paper, x, y); cairo_paint(cr); }
	/* text: wrapped, clipped to the paper */
	cairo_save(cr);
	cairo_new_path(cr);
	cairo_rectangle(cr, x + 12, y + 16, w - 26, h - 36);
	cairo_clip(cr);
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(ui_font);
	pango_layout_set_font_description(layout, fd);
	pango_layout_set_width(layout, (int)((w - 28) * PANGO_SCALE));
	pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
	char shown[1100];
	snprintf(shown, sizeof shown, "%s%s", *note || editing ? note : "Click to write a note", editing && blink ? "|" : "");
	pango_layout_set_text(layout, shown, -1);
	double a = *note || editing ? 1.0 : 0.55;
	cairo_set_source_rgba(cr, 0.22, 0.17, 0.05, a);
	cairo_move_to(cr, x + 13, y + 17);
	pango_cairo_show_layout(cr, layout);
	pango_font_description_free(fd);
	g_object_unref(layout);
	cairo_restore(cr);
}

static void draw_cpu(cairo_t *cr, double x, double y) {
	cairo_surface_t *back = art("cpu/back.png"), *dot = art("cpu/dialdot.png"), *glass = art("cpu/glass.png");
	if (back) { cairo_set_source_surface(cr, back, x, y); cairo_paint(cr); }
	struct { const char *img; double cx, cy; double pct; } needles[2] = {
		{ "cpu/dial.png", 38 + 4, 22 + 36, cpu_pct }, { "cpu/dial_sml.png", 92 + 4, 8 + 25, mem_pct } };
	for (int i = 0; i < 2; i++) {
		cairo_surface_t *n = art(needles[i].img);
		if (!n) continue;
		int w = cairo_image_surface_get_width(n), h = cairo_image_surface_get_height(n);
		cairo_save(cr);
		cairo_translate(cr, x + needles[i].cx, y + needles[i].cy);
		cairo_rotate(cr, (needles[i].pct * 2.5 - 125) * M_PI / 180);
		cairo_set_source_surface(cr, n, -w / 2.0, -h / 2.0);
		cairo_paint(cr);
		cairo_restore(cr);
	}
	if (dot) { cairo_set_source_surface(cr, dot, x, y); cairo_paint(cr); }
	if (glass) { cairo_set_source_surface(cr, glass, x, y); cairo_paint(cr); }
	char t[16];
	snprintf(t, sizeof t, "%02d%%", (int)lround(cpu_pct));
	ui_text(cr, ui_font_bold, t, x + 42 - 25, y + 74, 50, 1, 1, 1, 1, 1, false);
	snprintf(t, sizeof t, "%02d%%", (int)lround(mem_pct));
	ui_text(cr, ui_font_bold, t, x + 98 - 25, y + 42, 50, 1, 1, 1, 1, 1, false);
}

/* ---- the three default gadgets, drawn from Vista's own artwork ---- */

/* the eight faces of Vista's gadget, with the places its own script gives them: the hands' picture (left, top, size), the name's font,
 * colour, offset and longest width */
static const struct clock_face { const char *id; int hx, hy, hw, hh; const char *font; unsigned rgb; int nx, ny, nw; } faces[8] = {
	{ "trad", 57, -1, 13, 129, "Constantia,Segoe UI 10", 0x2F2E2E, -1, -3, 66 }, { "system", 58, 0, 13, 129, "Arial Narrow,Segoe UI 10", 0x666666, 1, 3, 72 },
	{ "cronometer", 57, -1, 13, 129, "Arial Narrow,Segoe UI 10", 0xFF0000, 0, 6, 70 }, { "diner", 58, -1, 13, 129, "Segoe Script,Segoe UI Bold 9", 0xD3D9E3, 0, 0, 56 },
	{ "flower", 59, 0, 13, 129, "Arial Rounded MT Bold,Segoe UI Bold 9", 0xFE8E08, 2, 2, 71 }, { "modern", 58, -1, 13, 129, "Arial Narrow,Segoe UI 10", 0xFFFFFF, 0, 3, 74 },
	{ "square", 57, -1, 13, 129, "Calibri,Segoe UI 9", 0x000000, 0, 0, 70 }, { "novelty", 59, 46, 7, 81, "Calibri,Segoe UI Bold 10", 0x6DADFF, 0, 18, 60 },
};
static cairo_surface_t *face_art(const struct clock_face *f, const char *part) { char p[64]; snprintf(p, sizeof p, "clock/%s%s.png", f->id, part); return art(p); }

static void draw_clock_gadget(cairo_t *cr, double x, double y, const struct tm *now) {
	const struct clock_face *f = &faces[0];
	for (int i = 1; i < 8; i++) if (!strcmp(gs.cskin, faces[i].id)) f = &faces[i];
	cairo_surface_t *face = face_art(f, "");
	if (!face) { f = &faces[0]; face = face_art(f, ""); }           /* artwork taken from the disc before the other faces were */
	struct tm there; const struct tm *tm = now;
	if (gs.czone[0]) { ui_time_in_zone(gs.czone, &there); tm = &there; }
	if (face) { cairo_set_source_surface(cr, face, x, y); cairo_paint(cr); }
	if (gs.cname[0]) ui_text(cr, f->font, gs.cname, x + f->nx + (130 - f->nw) / 2.0, y + 83 + f->ny - 8, f->nw, 1, (f->rgb >> 16) / 255.0, (f->rgb >> 8 & 255) / 255.0, (f->rgb & 255) / 255.0, 1, false);
	int sec = gs.csec ? tm->tm_sec : 0;                          /* without the second hand the others move once a minute, as Vista's */
	double ang[3] = { (tm->tm_hour % 12) * 30 + tm->tm_min / 2.0, tm->tm_min * 6 + sec / 10.0, sec * 6 };
	static const char *hands[3] = { "_h", "_m", "_s" };
	for (int i = 0; i < (gs.csec ? 3 : 2); i++) { /* the second hand is an option (the wrench), off by default as in Vista */
		cairo_surface_t *h = face_art(f, hands[i]);
		if (!h) continue;
		for (int k = 0; k < 2; k++) {                     /* its soft shadow first */
			cairo_save(cr);
			cairo_translate(cr, x + f->hx + f->hw / 2.0 + (k ? 0 : 1.5), y + f->hy + f->hh / 2.0 + (k ? 0 : 1.5));
			cairo_rotate(cr, ang[i] * M_PI / 180);
			if (k) { cairo_set_source_surface(cr, h, -f->hw / 2.0, -f->hh / 2.0); cairo_paint(cr); }
			else { cairo_set_source_rgba(cr, 0, 0, 0, 0.18); cairo_mask_surface(cr, h, -f->hw / 2.0, -f->hh / 2.0); }
			cairo_restore(cr);
		}
	}
	cairo_surface_t *dot = gs.csec ? NULL : face_art(f, "_dot"), *hl = face_art(f, "_highlights");
	if (dot) { cairo_set_source_surface(cr, dot, x + f->hx, y + f->hy); cairo_paint(cr); }
	if (hl) {
		cairo_save(cr);
		cairo_translate(cr, x + 3, y + 3);
		cairo_scale(cr, 124.0 / 130, 124.0 / 130);
		cairo_set_source_surface(cr, hl, 0, 0);
		cairo_paint(cr);
		cairo_restore(cr);
	}
}

/* ---- Feed Headlines: an RSS/Atom feed fetched with curl in the background ---- */

struct fitem { char title[200]; char link[512]; };
static struct fitem fitems[32];
static int n_fitems, feed_page;
static char feed_title[100], feed_url[512];
static int feed_state;                 /* 0 no feed configured ("View headlines"), 1 loading, 2 ok, 3 failed */
static FILE *feed_pipe;
static char *feed_buf;
static size_t feed_len, feed_cap;
static time_t feed_last;
static struct rect feed_item_r[4], feed_nav_r[2];
#define FEED_PAGE 4

/* ~/.config/wayhorn/feed (first line) or $WAYHORN_FEED_URL */
static void feed_config(void) {
	const char *env = getenv("WAYHORN_FEED_URL");
	if (env && *env) { snprintf(feed_url, sizeof feed_url, "%s", env); return; }
	const char *home = getenv("HOME");
	char path[512];
	snprintf(path, sizeof path, "%s/.config/wayhorn/feed", home ? home : ".");
	FILE *f = fopen(path, "r");
	if (!f) return;
	if (fgets(feed_url, sizeof feed_url, f)) feed_url[strcspn(feed_url, "\r\n")] = 0;
	fclose(f);
}

static void feed_start(void) {
	if (!*feed_url || feed_pipe) return;
	/* single quotes in the URL would break out of the shell string */
	for (const char *c = feed_url; *c; c++) if (*c == '\'' || *c == '\n') { feed_state = 3; return; }
	char cmd[640];
	snprintf(cmd, sizeof cmd, "curl -sfL --max-time 15 -A wayhorn '%s' 2>/dev/null", feed_url);
	feed_pipe = popen(cmd, "r");
	if (!feed_pipe) { feed_state = 3; return; }
	fcntl(fileno(feed_pipe), F_SETFL, fcntl(fileno(feed_pipe), F_GETFL) | O_NONBLOCK);
	feed_len = 0;
	if (feed_state != 2) feed_state = 1;
	feed_last = time(NULL);
}

static void xml_text(char *dst, size_t n, const char *src, size_t len) {
	size_t j = 0;
	if (len >= 9 && !strncmp(src, "<![CDATA[", 9)) { src += 9; len -= 9; if (len >= 3) len -= 3; }
	for (size_t i = 0; i < len && j + 1 < n; i++) {
		if (src[i] == '<') { while (i < len && src[i] != '>') i++; continue; } /* tags inside titles */
		if (src[i] == '&') {
			static const struct { const char *e; char c; } ents[] = { {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&#39;", '\''}, {"&apos;", '\''} };
			bool hit = false;
			for (unsigned k = 0; k < sizeof ents / sizeof *ents; k++) {
				size_t el = strlen(ents[k].e);
				if (i + el <= len && !strncmp(src + i, ents[k].e, el)) { dst[j++] = ents[k].c; i += el - 1; hit = true; break; }
			}
			if (hit) continue;
		}
		dst[j++] = src[i] == '\n' || src[i] == '\r' || src[i] == '\t' ? ' ' : src[i];
	}
	dst[j] = 0;
	while (j && dst[j - 1] == ' ') dst[--j] = 0;
	char *lead = dst;
	while (*lead == ' ') lead++;
	if (lead != dst) memmove(dst, lead, strlen(lead) + 1);
}

/* the text between <tag ...> and </tag> inside [from, to) */
static bool xml_find(const char *from, const char *to, const char *tag, const char **a, size_t *len, const char **open_end) {
	char open[40], close[40];
	snprintf(open, sizeof open, "<%s", tag);
	snprintf(close, sizeof close, "</%s>", tag);
	for (const char *p = from; p && p < to; ) {
		p = strstr(p, open);
		if (!p || p >= to) return false;
		char after = p[strlen(open)];
		if (after != '>' && after != ' ' && after != '/') { p += strlen(open); continue; }
		const char *gt = strchr(p, '>');
		if (!gt || gt >= to) return false;
		if (open_end) *open_end = gt;
		if (gt[-1] == '/') { *a = gt; *len = 0; return true; }       /* <link href="..."/> */
		const char *e = strstr(gt + 1, close);
		if (!e || e > to) return false;
		*a = gt + 1;
		*len = (size_t)(e - (gt + 1));
		return true;
	}
	return false;
}

static void feed_parse(char *buf) {
	n_fitems = 0;
	feed_title[0] = 0;
	const char *end = buf + strlen(buf);
	const char *p = buf;
	const char *first_item = strstr(buf, "<item");
	const char *first_entry = strstr(buf, "<entry");
	const char *fi = first_item && (!first_entry || first_item < first_entry) ? first_item : first_entry;
	const char *ta; size_t tl;
	if (xml_find(buf, fi ? fi : end, "title", &ta, &tl, NULL)) xml_text(feed_title, sizeof feed_title, ta, tl);
	if (!fi) return;
	bool atom = fi == first_entry;
	p = fi;
	while (n_fitems < 32 && p) {
		const char *blk = strstr(p, atom ? "<entry" : "<item");
		if (!blk) break;
		const char *blk_end = strstr(blk, atom ? "</entry>" : "</item>");
		if (!blk_end) blk_end = end;
		struct fitem *it = &fitems[n_fitems];
		it->title[0] = it->link[0] = 0;
		if (xml_find(blk, blk_end, "title", &ta, &tl, NULL)) xml_text(it->title, sizeof it->title, ta, tl);
		const char *la, *oe;
		size_t ll;
		if (xml_find(blk, blk_end, "link", &la, &ll, &oe)) {
			if (ll) xml_text(it->link, sizeof it->link, la, ll);
			else { /* Atom: href="..." */
				const char *h = strstr(oe - 120 > blk ? oe - 120 : blk, "href=\"");
				if (h && h < oe) { h += 6; const char *q = strchr(h, '"'); if (q) xml_text(it->link, sizeof it->link, h, (size_t)(q - h)); }
			}
		}
		if (it->title[0]) n_fitems++;
		p = blk_end;
	}
	if (feed_page * FEED_PAGE >= n_fitems) feed_page = 0;
}

static void feed_poll(void) {
	if (!*feed_url) return;
	if (!feed_pipe) {
		if (feed_state == 0 || time(NULL) - feed_last > 900) feed_start();
		return;
	}
	if (feed_len + 4096 > feed_cap) { feed_cap = feed_cap ? feed_cap * 2 : 65536; feed_buf = realloc(feed_buf, feed_cap); }
	ssize_t n = read(fileno(feed_pipe), feed_buf + feed_len, feed_cap - feed_len - 1);
	if (n > 0) { feed_len += n; if (feed_len > (1u << 22)) feed_len = 1u << 22; return; }
	if (n < 0 && errno == EAGAIN) return;
	pclose(feed_pipe);
	feed_pipe = NULL;
	feed_buf[feed_len] = 0;
	feed_parse(feed_buf);
	feed_state = n_fitems ? 2 : (feed_state == 2 ? 2 : 3);
}

static void draw_feed(cairo_t *cr, double x, double y) {
	cairo_surface_t *back = art("rss/back.png");
	if (back) { cairo_set_source_surface(cr, back, x, y); cairo_paint(cr); }
	for (int i = 0; i < 4; i++) feed_item_r[i] = (struct rect){ 0, 0, 0, 0 };
	feed_nav_r[0] = feed_nav_r[1] = (struct rect){ 0, 0, 0, 0 };
	if (feed_state != 2 || !n_fitems) {
		cairo_surface_t *logo = art("rss/logo.png");
		if (logo) { cairo_set_source_surface(cr, logo, x + 49, y + 52); cairo_paint(cr); }
		const char *msg = feed_state == 1 ? "Loading..." : feed_state == 3 ? "Cannot download feed" : "View headlines";
		ui_text(cr, ui_font, msg, x, y + 88, GADGET_W, 1, 1, 1, 1, 1, false);
		return;
	}
	ui_text(cr, "Segoe UI Bold 8.5", feed_title[0] ? feed_title : "Feed", x + 8, y + 2, GADGET_W - 16, 0, 1, 1, 1, 1, false);
	int first = feed_page * FEED_PAGE;
	for (int i = 0; i < FEED_PAGE && first + i < n_fitems; i++) {
		struct rect r = { x + 3, y + 21 + i * 32, 124, 32 };
		feed_item_r[i] = r;
		if (mx >= r.x && mx < r.x + r.w && my >= r.y && my < r.y + r.h) {
			cairo_surface_t *hv = art("rss/item_hover_docked.png");
			if (hv) { cairo_set_source_surface(cr, hv, r.x, r.y - 1); cairo_paint(cr); }
		}
		cairo_save(cr);
		cairo_rectangle(cr, r.x + 3, r.y, r.w - 6, r.h);
		cairo_clip(cr);
		PangoLayout *lay = pango_cairo_create_layout(cr);
		PangoFontDescription *fd = pango_font_description_from_string("Segoe UI 8.5");
		pango_layout_set_font_description(lay, fd);
		pango_layout_set_width(lay, (int)((r.w - 10) * PANGO_SCALE));
		pango_layout_set_height(lay, -2);                 /* at most two lines */
		pango_layout_set_ellipsize(lay, PANGO_ELLIPSIZE_END);
		pango_layout_set_text(lay, fitems[first + i].title, -1);
		cairo_set_source_rgba(cr, 1, 1, 1, 1);
		cairo_move_to(cr, r.x + 5, r.y + 2);
		pango_cairo_show_layout(cr, lay);
		pango_font_description_free(fd);
		g_object_unref(lay);
		cairo_restore(cr);
	}
	/* paging strip at the bottom: up, "1-4", down */
	int last = first + FEED_PAGE < n_fitems ? first + FEED_PAGE : n_fitems;
	char pos[24];
	snprintf(pos, sizeof pos, "%d-%d", first + 1, last);
	ui_text(cr, ui_font, pos, x + 43, y + 152, 44, 1, 1, 1, 1, 1, false);
	feed_nav_r[0] = (struct rect){ x + 24, y + 152, 16, 16 };
	feed_nav_r[1] = (struct rect){ x + 90, y + 152, 16, 16 };
	for (int k = 0; k < 2; k++) {
		bool over = mx >= feed_nav_r[k].x && mx < feed_nav_r[k].x + 16 && my >= feed_nav_r[k].y && my < feed_nav_r[k].y + 16;
		char f[40];
		snprintf(f, sizeof f, "rss/button%s_%s.png", k ? "Down" : "Up", over ? "On" : "Off");
		cairo_surface_t *b = art(f);
		if (b) { cairo_set_source_surface(cr, b, feed_nav_r[k].x, feed_nav_r[k].y); cairo_paint(cr); }
	}
}

static struct rect slide_btn[4];       /* previous, play/pause, next, reveal (valid while the controls are shown) */
static bool slide_controls;

static void draw_slide(cairo_t *cr, double x, double y, bool hot) {
	cairo_surface_t *frame = art("slide/frame.png");
	if (frame) { cairo_set_source_surface(cr, frame, x, y); cairo_paint(cr); }
	if (pic_surf) {
		int w = cairo_image_surface_get_width(pic_surf), h = cairo_image_surface_get_height(pic_surf);
		cairo_set_source_surface(cr, pic_surf, x + 4 + (PIC_W - w) / 2.0, y + 5 + (PIC_H - h) / 2.0);
		cairo_paint(cr);
	}
	slide_controls = hot;
	if (!hot) return;
	/* the control bar shows while the pointer is over the gadget */
	cairo_surface_t *bar = art("slide/controls.png");
	if (bar) { cairo_set_source_surface(cr, bar, x + 4, y + 3); cairo_paint(cr); }
	static const char *name[4] = { "prev", "play", "next", "reveal" };
	double bx[4] = { x + 4 + 6, x + 4 + 32, x + 4 + 54, x + 4 + 86 };   /* the bar art has a separator before "reveal" */
	for (int i = 0; i < 4; i++) {
		const char *base = i == 1 && slide_playing ? "pause" : name[i];
		char f[48];
		bool over = mx >= bx[i] && mx < bx[i] + 20 && my >= y + 6 && my < y + 23;
		snprintf(f, sizeof f, "slide/%s_%s.png", base, over ? "hov" : "rest");
		cairo_surface_t *b = art(f);
		if (b) { cairo_set_source_surface(cr, b, bx[i], y + 6); cairo_paint(cr); }
		slide_btn[i] = (struct rect){ bx[i], y + 6, 20, 17 };
	}
}

/* docked gadgets show a close button just outside their right edge while hovered */
static struct rect close_rect(struct rect g) { return (struct rect){ SB_W - 11, g.y + 3, 11, 15 }; }
static bool in_rect(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
static bool has_options(int i) { return i == G_CLOCK || i == G_SLIDE || i == G_WEATHER; }
static struct rect wrench_rect(struct rect g) { return (struct rect){ SB_W - 11, g.y + 18, 11, 13 }; }
static void draw_close_button(cairo_t *cr, struct rect g, bool hot, bool opts, bool wrench_hot) {
	struct rect c = close_rect(g);
	paint_frame(cr, art("chrome/close.png"), c.x, c.y, 15, hot ? 1 : 0);
	if (opts) paint_frame(cr, art("chrome/wrench.png"), c.x, c.y + 15, 13, wrench_hot ? 1 : 0);   /* Options */
	paint_frame(cr, art("chrome/grip.png"), c.x, c.y + (opts ? 28 : 15), 19, 0);       /* the drag handle under the buttons */
}

/* Welcome Center: a card of links into the shell (Vista has one that lists "Get started" tasks) */
static struct rect welcome_link[3];
static const char *welcome_name[3] = { "Personalize", "Volume Mixer", "Task Manager" };
static const char *welcome_cmd[3] = { "wayhorn-personalize", "wayhorn-mixer", "wayhorn-taskmgr" };
static void draw_welcome(cairo_t *cr, double x, double y) {
	rounded(cr, x, y, GADGET_W, 112, 7);
	cairo_pattern_t *p = cairo_pattern_create_linear(0, y, 0, y + 112);
	cairo_pattern_add_color_stop_rgba(p, 0, 0.16, 0.30, 0.46, 0.93);
	cairo_pattern_add_color_stop_rgba(p, 1, 0.06, 0.12, 0.22, 0.95);
	cairo_set_source(cr, p); cairo_fill_preserve(cr); cairo_pattern_destroy(p);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.28); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	ui_text(cr, ui_font_bold, "Welcome Center", x + 10, y + 8, GADGET_W - 20, 0, 1, 1, 1, 1, true);
	for (int i = 0; i < 3; i++) {
		welcome_link[i] = (struct rect){ x + 8, y + 34 + i * 24, GADGET_W - 16, 22 };
		bool hot = in_rect(welcome_link[i], mx, my);
		if (hot) ui_glass_hover(cr, welcome_link[i].x, welcome_link[i].y, welcome_link[i].w, welcome_link[i].h, 3, 2);
		ui_text(cr, ui_font, welcome_name[i], x + 16, y + 38 + i * 24, GADGET_W - 28, 0, hot ? 1 : 0.78, hot ? 1 : 0.9, 1, 1, false);
	}
}

/* Drive Meter: the mounted disks and how full each is (the look of Vista's drive-meter gadgets: the drive icon sitting on a dark glass panel,
 * a name, a green bar and the percentage per disk) */
struct drive { char label[24]; double pct; };
static int drives_get(struct drive *d, int max) {
	FILE *f = fopen("/proc/self/mounts", "r"); if (!f) return 0;
	char line[1024], seen[8][64]; int n = 0, ns = 0;
	while (n < max && fgets(line, sizeof line, f)) {
		char dev[256], mnt[512], fs[64];
		if (sscanf(line, "%255s %511s %63s", dev, mnt, fs) != 3) continue;
		if (strncmp(dev, "/dev/", 5) || !strncmp(dev, "/dev/loop", 9) || !strncmp(dev, "/dev/ram", 8)) continue;
		if (!strncmp(mnt, "/boot", 5) || !strncmp(mnt, "/efi", 4) || !strncmp(mnt, "/snap", 5) || !strncmp(mnt, "/var/lib", 8) || !strncmp(mnt, "/run", 4) || !strncmp(mnt, "/sys", 4)) continue;
		bool dup = false; for (int i = 0; i < ns; i++) if (!strcmp(seen[i], dev)) dup = true;        /* btrfs subvolumes and bind mounts: one row per device */
		if (dup) continue;
		struct statvfs v; if (statvfs(mnt, &v) != 0 || !v.f_blocks) continue;
		if (ns < 8) snprintf(seen[ns++], sizeof seen[0], "%s", dev);
		double used = 1.0 - (double)v.f_bavail / (double)v.f_blocks;
		const char *base = strrchr(mnt, '/');
		if (!strcmp(mnt, "/")) snprintf(d[n].label, sizeof d[n].label, "Root"); else snprintf(d[n].label, sizeof d[n].label, "%.12s", base && base[1] ? base + 1 : mnt);
		if (d[n].label[0] >= 'a' && d[n].label[0] <= 'z') d[n].label[0] -= 32;
		d[n].pct = used * 100.0; n++;
	}
	fclose(f);
	return n;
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
static void draw_disk(cairo_t *cr, double x, double y) {
	struct drive d[4]; int n = drives_get(d, 4);
	if (n < 1) { snprintf(d[0].label, sizeof d[0].label, "No disks"); d[0].pct = 0; n = 1; }
	gheight[G_DISK] = 48 + 22 * n;
	dark_panel(cr, x, y + 22, GADGET_W, 26 + 22 * n, 5);
	cairo_surface_t *ic = art("drive_gadget.png");
	if (ic) { cairo_set_source_surface(cr, ic, x + 3, y - 1); cairo_paint(cr); }
	for (int i = 0; i < n; i++) {
		double ry = y + 22 + 22 + i * 22 - (i ? 0 : 0);
		ui_text(cr, ui_font_bold, d[i].label, x + 8, ry - 1, 50, 0, 1, 1, 1, 1, true);
		meter_bar(cr, x + 52, ry + 2, 46, 9, d[i].pct / 100.0, d[i].pct > 90 ? 0.9 : 0.35, d[i].pct > 90 ? 0.25 : 0.85, d[i].pct > 90 ? 0.2 : 0.25);
		char t[16]; snprintf(t, sizeof t, "%.0f%%", d[i].pct);
		ui_text(cr, ui_font_bold, t, x + 98, ry - 1, 26, 2, 1, 1, 1, 1, true);
	}
}

/* ---- add-on gadgets (shell/gplugin.c): the command's output drawn with a few primitives (shell/gplugdraw.c) ---- */
static void draw_plugin(cairo_t *cr, int idx, double x, double y) {
	struct gplug *g = &plug[idx]; struct gplug_run *r = &prun[idx];
	gplug_poll(g, r);
	gplug_render(cr, r->out, g->dir, g->panel, x, y, GADGET_W, g->height);
}

static void draw_gadget(cairo_t *cr, int gdt, double x0, double y, const struct tm *tm) {
	switch (gdt) {
	case G_CLOCK: draw_clock_gadget(cr, x0, y, tm); break;
	case G_FEED: draw_feed(cr, x0, y); break;
	case G_CAL: draw_calendar_gadget(cr, x0, y, tm); break;
	case G_CPU: draw_cpu(cr, x0, y); break;
	case G_SLIDE: draw_slide(cr, x0, y, hover_g == G_SLIDE && !dragging); break;
	case G_NOTE: draw_note(cr, x0, y); break;
	case G_WEATHER: draw_weather(cr, x0, y); break;
	case G_PUZZLE: draw_puzzle(cr, x0, y, hover_g == G_PUZZLE && !dragging); break;
	case G_WELCOME: draw_welcome(cr, x0, y); break;
	case G_DISK: draw_disk(cr, x0, y); break;
	default: if (gdt >= G_COUNT && gdt < n_g) draw_plugin(cr, gdt - G_COUNT, x0, y); break;
	}
}

/* a floating gadget: just that gadget, 8 px from the top of its own small surface */
static void draw_float(cairo_t *cr, int W, int H, void *user) {
	(void)W; (void)H; (void)user;
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	for (int i = 0; i < n_g; i++) grect[i] = (struct rect){ 0, 0, 0, 0 };
	if (!dragging && hover_g == fgadget) ui_glass_hover(cr, GADGET_X - 5, 3, GADGET_W + 10, gheight[fgadget] + 10, 8, 2);
	draw_gadget(cr, fgadget, GADGET_X, 8, &tm);
	grect[fgadget] = (struct rect){ GADGET_X, 8, GADGET_W, gheight[fgadget] };
	if (!dragging && hover_g == fgadget)
		draw_close_button(cr, grect[fgadget], in_rect(close_rect(grect[fgadget]), mx, my), has_options(fgadget), in_rect(wrench_rect(grect[fgadget]), mx, my));
}

/* the window glass colour: ~/.config/wayhorn/appearance (hue/sat/bri/intensity/transparency), like src/view.c; Vista's default blue otherwise */
static void sb_glass_color(double out[4]) {
	double h = 0.585, sa = 0.44, v = 0.89, inten = 0.4, sop = -1; int transp = 1; bool have = false;
	const char *home = getenv("HOME"); char p[600], line[128]; snprintf(p, sizeof p, "%s/.config/wayhorn/appearance", home ? home : ".");
	FILE *f = fopen(p, "r");
	if (f) { have = true; while (fgets(line, sizeof line, f)) { double x; int i; if (sscanf(line, "hue=%lf", &x) == 1) h = x; else if (sscanf(line, "sat=%lf", &x) == 1) sa = x; else if (sscanf(line, "bri=%lf", &x) == 1) v = x; else if (sscanf(line, "intensity=%lf", &x) == 1) inten = x; else if (sscanf(line, "transparency=%d", &i) == 1) transp = i; else if (sscanf(line, "sidebar_opacity=%lf", &x) == 1) sop = x; } fclose(f); }
	if (!have) { out[0] = 0.216; out[1] = 0.282; out[2] = 0.349; out[3] = 0.45; return; }
	h -= floor(h); double r = v, g = v, b = v;
	if (sa > 0) { double hh = h * 6; int i = (int)hh; double fr = hh - i, pp = v * (1 - sa), q = v * (1 - sa * fr), t = v * (1 - sa * (1 - fr));
		switch (i % 6) { case 0: r = v; g = t; b = pp; break; case 1: r = q; g = v; b = pp; break; case 2: r = pp; g = v; b = t; break; case 3: r = pp; g = q; b = v; break; case 4: r = t; g = pp; b = v; break; default: r = v; g = pp; b = q; } }
	double a = transp ? 0.25 + 0.75 * inten : 1.0;
	if (sop >= 0) a = sop > 1 ? 1 : sop;                                    /* Window Color and Appearance > Sidebar opacity */
	if (!transp) { out[0] = 186 / 255.; out[1] = 210 / 255.; out[2] = 234 / 255.; out[3] = 1; return; }   /* Vista Basic: the flat frame blue */
	out[0] = r; out[1] = g; out[2] = b; out[3] = a;
}

/* build 4029's rule between two Sidebar tiles, six rows (VM) */
static void plex_rule(cairo_t *cr, double y, double h) {
	static const unsigned char c[6][3] = { { 56, 108, 184 }, { 64, 124, 192 }, { 72, 132, 200 }, { 80, 136, 208 }, { 56, 108, 176 }, { 80, 132, 200 } };
	if (y + 6 > h) return;
	cairo_surface_t *t = ui_vstyle_part("plex/rule", NULL, NULL);       /* the theme's own */
	if (t) { cairo_save(cr); cairo_translate(cr, 3, round(y)); cairo_scale(cr, 200.0 / cairo_image_surface_get_width(t), 1); cairo_set_source_surface(cr, t, 0, 0); cairo_paint(cr); cairo_restore(cr); return; }
	for (int i = 0; i < 6; i++) { cairo_set_source_rgba(cr, c[i][0] / 255.0, c[i][1] / 255.0, c[i][2] / 255.0, 0.85); cairo_rectangle(cr, 3, y + i, 200, 1); cairo_fill(cr); }
}
/* its clock: a silver rim, a pale face, a tick for each hour and a dot for each minute, thin hands */
static void plex_clock(cairo_t *cr, double cx, double cy, double r, const struct tm *tm) {
	cairo_surface_t *own = ui_vstyle_part("plex/clock", NULL, NULL), *glass = ui_vstyle_part("plex/clockglass", NULL, NULL); cairo_pattern_t *p;
	double fw = own ? cairo_image_surface_get_width(own) : 0, fh = own ? cairo_image_surface_get_height(own) : 0;
	if (own) { cairo_set_source_surface(cr, own, round(cx - fw / 2), round(cy - fh / 2)); cairo_paint(cr); goto hands; }     /* the theme's face, as it is */
	p = cairo_pattern_create_linear(cx - r, cy - r, cx + r, cy + r);
	cairo_pattern_add_color_stop_rgb(p, 0, 0.90, 0.88, 0.87); cairo_pattern_add_color_stop_rgb(p, 0.5, 0.60, 0.60, 0.60); cairo_pattern_add_color_stop_rgb(p, 1, 0.80, 0.79, 0.78);
	cairo_new_path(cr); cairo_arc(cr, cx, cy, r, 0, 2 * M_PI); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
	p = cairo_pattern_create_linear(cx - r, cy - r, cx + r, cy + r);
	cairo_pattern_add_color_stop_rgb(p, 0, 0.76, 0.79, 0.77); cairo_pattern_add_color_stop_rgb(p, 0.45, 0.96, 0.97, 0.96); cairo_pattern_add_color_stop_rgb(p, 1, 0.90, 0.91, 0.88);
	cairo_new_path(cr); cairo_arc(cr, cx, cy, r - 4, 0, 2 * M_PI); cairo_set_source(cr, p); cairo_fill(cr); cairo_pattern_destroy(p);
	for (int i = 0; i < 60; i++) {
		double a = i * M_PI / 30, s = sin(a), c = -cos(a);
		if (i % 5) { cairo_set_source_rgb(cr, 0.72, 0.73, 0.72); cairo_new_path(cr); cairo_arc(cr, cx + s * (r - 12), cy + c * (r - 12), 0.7, 0, 2 * M_PI); cairo_fill(cr); }
		else { cairo_set_source_rgb(cr, 0.22, 0.22, 0.24); cairo_set_line_width(cr, 1.8); cairo_move_to(cr, cx + s * (r - 10), cy + c * (r - 10)); cairo_line_to(cr, cx + s * (r - 21), cy + c * (r - 21)); cairo_stroke(cr); }
	}
hands:;
	double h = (tm->tm_hour % 12 + tm->tm_min / 60.0) * M_PI / 6, m = (tm->tm_min + tm->tm_sec / 60.0) * M_PI / 30, sc = tm->tm_sec * M_PI / 30;
	struct { double a, l, w, g; } hd[3] = { { h, r * 0.5, 2, 0.3 }, { m, r * 0.76, 1.4, 0.15 }, { sc, r * 0.78, 0.8, 0.15 } };
	for (int i = 0; i < 3; i++) { cairo_set_source_rgb(cr, hd[i].g, hd[i].g, hd[i].g); cairo_set_line_width(cr, hd[i].w);
		cairo_move_to(cr, cx - sin(hd[i].a) * 11, cy + cos(hd[i].a) * 11); cairo_line_to(cr, cx + sin(hd[i].a) * hd[i].l, cy - cos(hd[i].a) * hd[i].l); cairo_stroke(cr); }
	if (own && glass) { cairo_set_source_surface(cr, glass, round(cx - cairo_image_surface_get_width(glass) / 2.0), round(cy - cairo_image_surface_get_height(glass) / 2.0)); cairo_paint(cr); }
}

static void draw_sidebar(cairo_t *cr, int W, int H, void *user) {
	(void)user;
	/* no panel: Vista's sidebar is just the gadgets over the wallpaper */
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	double x0 = GADGET_X, y = GADGET_Y0;
	bool xc = ui_classic();
	bool lhs = !xc && ui_vstyle_part("taskbar/startbutton", NULL, NULL) != NULL && (ui_vstyle_part("explorer/back", NULL, NULL) || ui_vstyle_part("sidebar/background", NULL, NULL));   /* Beta 1 had no Sidebar: Vista's stays */   /* a Longhorn style: build 4074's sidebar */
	lh_search = (struct rect){ 0, 0, 0, 0 };
	bool plx = lhs && ui_vstyle_part("sidebar/background", NULL, NULL) != NULL;
	if (plx) {
		/* build 4029 (Plex, VM): the taskbar turned upright, light rules between the tiles, "Search" with a box that fades from
		 * white into the pane, then the big silver clock with the time under it */
		int sm[4], sn; cairo_surface_t *sp = ui_vstyle_part("sidebar/background", sm, &sn);
		ui_vstyle_draw(cr, sp, sm, sn, 0, 0, 0, W, H, 1);
		plus_rect = (struct rect){ W - 18, 4, 18, 16 };             /* the arrow: the gadget gallery */
		bool ph = in_rect(plus_rect, mx, my) || gallery;
		cairo_set_source_rgb(cr, ph ? 1 : 0.78, ph ? 1 : 0.86, 1);
		cairo_move_to(cr, W - 12, 11.5); cairo_line_to(cr, W - 5, 11.5); cairo_line_to(cr, W - 8.5, 15); cairo_close_path(cr); cairo_fill(cr);
		plex_rule(cr, 21, H);
		ui_text(cr, "Franklin Gothic Medium, Tahoma 9", "Search", 6, 29, 90, 0, 1, 1, 1, 1, false);
		lh_search = (struct rect){ 5, 53, 135, 21 };
		cairo_pattern_t *sg = cairo_pattern_create_linear(5, 0, 140, 0);
		cairo_pattern_add_color_stop_rgb(sg, 0, 0.98, 0.99, 0.98); cairo_pattern_add_color_stop_rgb(sg, 0.33, 0.98, 0.99, 0.98);
		if (ui_vstyle_part("plex/rule", NULL, NULL)) cairo_pattern_add_color_stop_rgba(sg, 0.95, 1, 1, 1, 0.12);      /* whatever the theme's colour is */
		else { cairo_pattern_add_color_stop_rgb(sg, 0.9, 50 / 255.0, 94 / 255.0, 154 / 255.0); cairo_pattern_add_color_stop_rgb(sg, 1, 48 / 255.0, 92 / 255.0, 152 / 255.0); }
		cairo_new_path(cr); cairo_arc(cr, 11.5, 59.5, 6, M_PI, 1.5 * M_PI); cairo_arc(cr, 133.5, 59.5, 6, 1.5 * M_PI, 2 * M_PI);
		cairo_arc(cr, 133.5, 67.5, 6, 0, 0.5 * M_PI); cairo_arc(cr, 11.5, 67.5, 6, 0.5 * M_PI, M_PI); cairo_close_path(cr);
		cairo_set_source(cr, sg); cairo_fill_preserve(cr); cairo_pattern_destroy(sg);
		if (in_rect(lh_search, mx, my)) cairo_set_source_rgb(cr, 0.75, 0.88, 1); else cairo_set_source_rgb(cr, 120 / 255.0, 156 / 255.0, 184 / 255.0);
		cairo_set_line_width(cr, 1); cairo_stroke(cr);
		ui_text(cr, "Tahoma 8", "Search for ...", 9, 57, 110, 0, 0, 0, 0, 1, false);
		plex_rule(cr, 85, H);
		plex_clock(cr, 67.5, 164, 62, &tm);
		{ char tb[32]; strftime(tb, sizeof tb, "%-I:%M %p", &tm);
		  ui_text(cr, "Arial 20", tb, 6, 243, W - 8, 0, 0.1, 0.18, 0.35, 0.8, false); ui_text(cr, "Arial 20", tb, 5, 242, W - 8, 0, 1, 1, 1, 1, false); }
		plex_rule(cr, 284, H);
		y = 300;
		for (int i = 0; i < n_g; i++) grect[i] = (struct rect){ 0, 0, 0, 0 };
		for (int k = 0; k < n_g; k++) {
			int gdt = order[k];
			if (!on[gdt] || gdt == G_CLOCK || y + gheight[gdt] >= H - 6) continue;   /* the tile above is the clock */
			draw_gadget(cr, gdt, x0, y, &tm);
			grect[gdt] = (struct rect){ x0, y, GADGET_W, gheight[gdt] };
			y += gheight[gdt] + GAP + 6;
			plex_rule(cr, y - GAP / 2 - 6, H);
		}
		goto after_gadgets;
	}
	if (lhs) {
		/* build 4074 (Slate, the same with every style, VM): an opaque slate pane, a lit edge on its left, rules between its
		 * tiles (a dark line over a light one), the Search box at the top, a small arrow at the top right for the gadgets */
		static const unsigned char edge[7][3] = { { 112, 112, 112 }, { 161, 166, 169 }, { 148, 153, 157 }, { 124, 130, 135 }, { 104, 111, 117 }, { 89, 97, 103 }, { 78, 86, 93 } };
		bool lhg = ui_scheme() == UI_SCHEME_AERO && ui_vstyle_color("lhglass.on", (double[3]){ 0 });
		if (lhg) {                                                  /* with 4074's compositor: glass, grey on the left and black on the right (measured against the wallpaper) */
			static const double st[][3] = { { 2, .72, 56 }, { 14, .73, 43 }, { 30, .75, 26 }, { 38, .76, 12 }, { 46, .77, 7 }, { 62, .80, 2 }, { 78, .84, 0 }, { 102, .90, 0 }, { 126, .96, 0 }, { 150, .99, 0 } };
			cairo_pattern_t *p = cairo_pattern_create_linear(0, 0, W, 0);
			for (size_t i = 0; i < sizeof st / sizeof *st; i++) { double v = st[i][2] / 255 / st[i][1]; cairo_pattern_add_color_stop_rgba(p, fmin(st[i][0] / W, 1), v, v, v, st[i][1]); }
			cairo_set_source(cr, p); cairo_rectangle(cr, 2, 0, W - 2, H); cairo_fill(cr); cairo_pattern_destroy(p);
			cairo_set_source_rgba(cr, 0.25, 0.25, 0.25, 0.87); cairo_rectangle(cr, 0, 0, 1, H); cairo_fill(cr); cairo_set_source_rgba(cr, 0.54, 0.54, 0.54, 0.92); cairo_rectangle(cr, 1, 0, 1, H); cairo_fill(cr);
		} else {
		cairo_set_source_rgb(cr, 56 / 255.0, 65 / 255.0, 70 / 255.0); cairo_rectangle(cr, 0, 0, W, H); cairo_fill(cr);
		cairo_pattern_t *g = cairo_pattern_create_linear(7, 0, 30, 0);
		cairo_pattern_add_color_stop_rgb(g, 0, 78 / 255.0, 86 / 255.0, 93 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 56 / 255.0, 65 / 255.0, 70 / 255.0);
		cairo_set_source(cr, g); cairo_rectangle(cr, 7, 0, 23, H); cairo_fill(cr); cairo_pattern_destroy(g);
		for (int i = 0; i < 7; i++) { cairo_set_source_rgb(cr, edge[i][0] / 255.0, edge[i][1] / 255.0, edge[i][2] / 255.0); cairo_rectangle(cr, i, 0, 1, H); cairo_fill(cr); }
		}
		#define LH_RULE(yy) do { if (lhg) { cairo_set_source_rgba(cr, 0, 0, 0, 0.35); cairo_rectangle(cr, 2, (yy), W - 5, 1); cairo_fill(cr); cairo_set_source_rgba(cr, 1, 1, 1, 0.20); cairo_rectangle(cr, 2, (yy) + 1, W - 5, 1); cairo_fill(cr); break; } cairo_set_source_rgb(cr, 48 / 255.0, 56 / 255.0, 60 / 255.0); cairo_rectangle(cr, 7, (yy), W - 7, 1); cairo_fill(cr); 			cairo_set_source_rgb(cr, 82 / 255.0, 91 / 255.0, 94 / 255.0); cairo_rectangle(cr, 7, (yy) + 1, W - 7, 1); cairo_fill(cr); } while (0)
		LH_RULE(17);
		lh_search = (struct rect){ 7, 27, 129, 26 };
		cairo_pattern_t *sg = cairo_pattern_create_linear(0, 28, 0, 52);
		cairo_pattern_add_color_stop_rgb(sg, 0, 71 / 255.0, 77 / 255.0, 78 / 255.0); cairo_pattern_add_color_stop_rgb(sg, 0.2, 86 / 255.0, 93 / 255.0, 95 / 255.0); cairo_pattern_add_color_stop_rgb(sg, 1, 86 / 255.0, 93 / 255.0, 95 / 255.0);
		cairo_set_source(cr, sg); cairo_rectangle(cr, 8, 28, 127, 24); cairo_fill(cr); cairo_pattern_destroy(sg);
		cairo_set_source_rgb(cr, 112 / 255.0, 112 / 255.0, 112 / 255.0); cairo_rectangle(cr, 7, 27, 128, 1); cairo_rectangle(cr, 7, 27, 1, 26); cairo_fill(cr);
		cairo_set_source_rgb(cr, 128 / 255.0, 128 / 255.0, 128 / 255.0); cairo_rectangle(cr, 7, 52, 129, 1); cairo_rectangle(cr, 135, 27, 1, 26); cairo_fill(cr);
		bool sh = in_rect(lh_search, mx, my);
		ui_text(cr, "Tahoma 8", "Search for...", 12, 34, 120, 0, sh ? 1 : 0.9, sh ? 1 : 0.9, sh ? 1 : 0.9, 1, false);
		LH_RULE(60);
		plus_rect = (struct rect){ W - 14, 0, 14, 17 };              /* the arrow: the gadget gallery */
		cairo_set_source_rgb(cr, in_rect(plus_rect, mx, my) || gallery ? 1 : 0.78, in_rect(plus_rect, mx, my) || gallery ? 1 : 0.8, in_rect(plus_rect, mx, my) || gallery ? 1 : 0.82);
		cairo_move_to(cr, W - 10.5, 7.5); cairo_line_to(cr, W - 4.5, 7.5); cairo_line_to(cr, W - 7.5, 10.5); cairo_close_path(cr); cairo_fill(cr);
		/* the clock tile at the bottom (VM: 102 px, a silver clock and "3:54 AM, Dec 24" under it) */
		double ty = H - 102;
		LH_RULE(ty - 3);
		{ double cx = W / 2.0 + 3, cy = ty + 40, r = 38;
		  cairo_pattern_t *rim = cairo_pattern_create_linear(cx - r, cy - r, cx + r, cy + r);
		  cairo_pattern_add_color_stop_rgb(rim, 0, 0.95, 0.95, 0.96); cairo_pattern_add_color_stop_rgb(rim, 0.5, 0.62, 0.63, 0.66); cairo_pattern_add_color_stop_rgb(rim, 1, 0.85, 0.86, 0.88);
		  cairo_new_path(cr); cairo_arc(cr, cx, cy, r, 0, 2 * M_PI); cairo_set_source(cr, rim); cairo_fill(cr); cairo_pattern_destroy(rim);
		  cairo_pattern_t *face = cairo_pattern_create_radial(cx - 8, cy - 10, 2, cx, cy, r - 4);
		  cairo_pattern_add_color_stop_rgb(face, 0, 0.99, 0.99, 1); cairo_pattern_add_color_stop_rgb(face, 1, 0.80, 0.82, 0.85);
		  cairo_new_path(cr); cairo_arc(cr, cx, cy, r - 4, 0, 2 * M_PI); cairo_set_source(cr, face); cairo_fill(cr); cairo_pattern_destroy(face);
		  cairo_set_source_rgb(cr, 0.35, 0.37, 0.40);
		  for (int i = 0; i < 12; i++) { double a = i * M_PI / 6; cairo_set_line_width(cr, i % 3 ? 1 : 2);
			cairo_move_to(cr, cx + sin(a) * (r - 7), cy - cos(a) * (r - 7)); cairo_line_to(cr, cx + sin(a) * (r - (i % 3 ? 10 : 12)), cy - cos(a) * (r - (i % 3 ? 10 : 12))); cairo_stroke(cr); }
		  double hm = (tm.tm_hour % 12 + tm.tm_min / 60.0) * M_PI / 6, mm = (tm.tm_min + tm.tm_sec / 60.0) * M_PI / 30, sm = tm.tm_sec * M_PI / 30;
		  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
		  cairo_set_source_rgb(cr, 0.2, 0.22, 0.25); cairo_set_line_width(cr, 2.6); cairo_move_to(cr, cx, cy); cairo_line_to(cr, cx + sin(hm) * 17, cy - cos(hm) * 17); cairo_stroke(cr);
		  cairo_set_line_width(cr, 1.6); cairo_move_to(cr, cx, cy); cairo_line_to(cr, cx + sin(mm) * 26, cy - cos(mm) * 26); cairo_stroke(cr);
		  cairo_set_source_rgb(cr, 0.25, 0.5, 0.85); cairo_set_line_width(cr, 1); cairo_move_to(cr, cx, cy); cairo_line_to(cr, cx + sin(sm) * 28, cy - cos(sm) * 28); cairo_stroke(cr);
		  cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
		  char tb[64]; strftime(tb, sizeof tb, "%-I:%M %p, %b %-d", &tm);
		  ui_text(cr, "Tahoma 8", tb, 0, ty + 84, W, 1, 1, 1, 1, 1, false); }
		y = 70;
		for (int i = 0; i < n_g; i++) grect[i] = (struct rect){ 0, 0, 0, 0 };
		for (int k = 0; k < n_g; k++) {                                 /* the gadgets as tiles, a rule under each */
			int gdt = order[k];
			if (!on[gdt] || y + gheight[gdt] >= ty - 6) continue;
			draw_gadget(cr, gdt, x0, y, &tm);
			grect[gdt] = (struct rect){ x0, y, GADGET_W, gheight[gdt] };
			y += gheight[gdt] + GAP;
			LH_RULE(y - GAP / 2 - 1);
		}
		#undef LH_RULE
		goto after_gadgets;
	} else if (xc) {                                                            /* classic (the VM): always an opaque face panel, white on its left edge */
		ui_set_face(cr); cairo_rectangle(cr, 2, 0, W - 2, H); cairo_fill(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, 0, 2, H); cairo_fill(cr);
	} else if (!ui_dark() && ui_scheme() == UI_SCHEME_AERO && ui_vstyle_part("glass/sidebar", NULL, NULL)) {      /* a Vista theme's Sidebar skin: always there */
		cairo_surface_t *sk = ui_vstyle_part("glass/sidebar", NULL, NULL);
		cairo_save(cr); cairo_rectangle(cr, 0, 0, W, H); cairo_clip(cr); cairo_scale(cr, W / (double)cairo_image_surface_get_width(sk), H / (double)cairo_image_surface_get_height(sk));
		cairo_set_source_surface(cr, sk, 0, 0); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); cairo_paint(cr); cairo_restore(cr);
	} else if (sb_hover) {                                                      /* the glass panel behind all the gadgets while the pointer is over the sidebar */
		double gc[4]; sb_glass_color(gc);                                 /* the same colour as the window glass (Window Color and Appearance) */
		cairo_set_source_rgba(cr, gc[0], gc[1], gc[2], gc[3]); cairo_rectangle(cr, 3, 0, W - 3, H); cairo_fill(cr);
		cairo_pattern_t *sh = cairo_pattern_create_linear(0, 0, W, H * 0.35);                       /* a diagonal reflection, as on the window glass */
		cairo_pattern_add_color_stop_rgba(sh, 0, 1, 1, 1, 0.10); cairo_pattern_add_color_stop_rgba(sh, 0.55, 1, 1, 1, 0.03); cairo_pattern_add_color_stop_rgba(sh, 1, 1, 1, 1, 0);
		cairo_set_source(cr, sh); cairo_rectangle(cr, 3, 0, W - 3, H); cairo_fill(cr); cairo_pattern_destroy(sh);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.45); cairo_rectangle(cr, 3, 0, 1, H); cairo_fill(cr);   /* the lit left edge */
		cairo_set_source_rgba(cr, 0, 0, 0, 0.30); cairo_rectangle(cr, 2, 0, 1, H); cairo_fill(cr);
	}

	/* the pill: "+" (opens the gallery), a divider and the page arrows (a single page: disabled) */
	double pxl = SB_W - 11 - 79, pyl = 10;
	plus_rect = (struct rect){ pxl, pyl, 31, 22 };
	if (xc) {                                                            /* classic: black glyphs, a grey divider, the back arrow disabled */
		double cx = pxl + 15, cy = pyl + 11;
		if (gallery || in_rect(plus_rect, mx, my)) ui_classic_edge(cr, pxl + 2, pyl + 1, 27, 20, gallery ? 1 : 0, true);
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, cx - 4, cy - 1, 9, 3); cairo_rectangle(cr, cx - 1, cy - 4, 3, 9); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, pxl + 32, pyl + 1, 1, 20); cairo_fill(cr);
		cairo_new_path(cr); cairo_move_to(cr, pxl + 48, cy - 5); cairo_line_to(cr, pxl + 43, cy); cairo_line_to(cr, pxl + 48, cy + 5); cairo_close_path(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		cairo_new_path(cr); cairo_move_to(cr, pxl + 66, cy - 5); cairo_line_to(cr, pxl + 71, cy); cairo_line_to(cr, pxl + 66, cy + 5); cairo_close_path(cr);
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_fill(cr);
		goto gadgets;
	}
	paint_frame(cr, art("chrome/pill.png"), pxl, pyl, 22, 0);
	paint_frame(cr, art("chrome/plus.png"), pxl, pyl, 22, gallery ? 2 : in_rect(plus_rect, mx, my) ? 1 : 0);
	paint_frame(cr, art("chrome/divider.png"), pxl + 31, pyl, 22, 0);
	paint_frame(cr, art("chrome/prev.png"), pxl + 32, pyl, 22, 3);   /* frame 3 = disabled: there is a single page */
	paint_frame(cr, art("chrome/next.png"), pxl + 56, pyl, 22, 3);
	gadgets:

	for (int i = 0; i < n_g; i++) grect[i] = (struct rect){ 0, 0, 0, 0 };
	for (int k = 0; k < n_g; k++) {
		int gdt = order[k];
		if (!on[gdt] || y + gheight[gdt] >= H) continue;
		draw_gadget(cr, gdt, x0, y, &tm);
		grect[gdt] = (struct rect){ x0, y, GADGET_W, gheight[gdt] };
		y += gheight[gdt] + GAP;
	}
	if ((dragging && press_g >= 0 && grect[press_g].w > 0) || dnd_over) {
		if (dragging && press_g >= 0 && grect[press_g].w > 0) {
			struct rect d = grect[press_g];
			rounded(cr, d.x, d.y, d.w, d.h, 6);
			cairo_set_source_rgba(cr, 0, 0, 0, 0.5);
			cairo_fill(cr);
		}
		double ly = -1;
		if (drop_target >= 0 && grect[drop_target].w > 0) ly = grect[drop_target].y - GAP / 2.0;
		else if (drop_target == -1) {
			for (int k = 0; k < n_g; k++)
				if (grect[order[k]].w > 0) ly = grect[order[k]].y + grect[order[k]].h + GAP / 2.0;
		}
		if (ly >= 0) {
			cairo_set_source_rgba(cr, 0.55, 0.80, 1.0, 0.95);
			cairo_rectangle(cr, x0, ly - 1.5, GADGET_W, 3);
			cairo_fill(cr);
		}
	}
	after_gadgets:
	if (!dragging && hover_g >= 0 && grect[hover_g].w > 0)
		draw_close_button(cr, grect[hover_g], in_rect(close_rect(grect[hover_g]), mx, my), has_options(hover_g), in_rect(wrench_rect(grect[hover_g]), mx, my));

	/* gallery of gadgets that are currently closed */
	if (gallery) {
		int n = 0;
		for (int i = 0; i < n_g; i++) if (!on[i] && avail[i]) n++;
		double gh = (n ? n : 1) * 24 + 12, gx = x0 - 4, gy = 38, gw = GADGET_W + 8;
		rounded(cr, gx, gy, gw, gh, 6);
		cairo_set_source_rgba(cr, 0.06, 0.12, 0.19, 0.96);
		cairo_fill_preserve(cr);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.35);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
		for (int i = 0; i < n_g; i++) gal_item[i] = (struct rect){ 0, 0, 0, 0 };
		if (!n) ui_text(cr, ui_font, "All gadgets are shown", gx + 8, gy + 8, gw - 16, 0, 1, 1, 1, 0.8, true);
		int row = 0;
		for (int i = 0; i < n_g; i++) {
			if (on[i] || !avail[i]) continue;
			gal_item[i] = (struct rect){ gx + 4, gy + 6 + row * 24, gw - 8, 24 };
			if (in_rect(gal_item[i], mx, my)) {
				rounded(cr, gal_item[i].x, gal_item[i].y, gal_item[i].w, gal_item[i].h, 3);
				cairo_set_source_rgba(cr, 0.4, 0.65, 1.0, 0.45);
				cairo_fill(cr);
			}
			ui_text(cr, ui_font, gname[i], gal_item[i].x + 10, gal_item[i].y + 4, gal_item[i].w - 14, 0, 1, 1, 1, 1, true);
			row++;
		}
	}
}

/* ---------- input / timers ---------- */

/* the Gadget Gallery is a window of its own (wayhorn-gadgets, next to this binary) */
static void open_gallery(void) {
	char self[512];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	if (n <= 0) return;
	self[n] = 0;
	char *slash = strrchr(self, '/');
	if (slash) *slash = 0;
	char path[640];
	snprintf(path, sizeof path, "%s/wayhorn-gadgets", self);
	if (fork() == 0) {
		setsid();
		execl(path, path, (char *)NULL);
		_exit(127);
	}
}

static void stop_editing(void) {
	if (!editing) return;
	editing = false;
	overlay_set_keyboard(false);
}
static void kb_left(void) { if (editing) { stop_editing(); overlay_redraw(); } }

static void on_motion(double x, double y, void *u) {
	(void)u;
	{ bool was = sb_hover; sb_hover = x >= 0 && y >= 0; if (was != sb_hover) overlay_redraw(); }
	mx = x; my = y;
	int old = hover_g;
	hover_g = -1;
	for (int i = 0; i < n_g; i++) if (grect[i].w > 0 && in_rect(grect[i], x, y)) hover_g = i;
	/* the close button sits just outside the gadget: keep the gadget hovered while the pointer is on it */
	if (hover_g < 0 && old >= 0 && grect[old].w > 0 && in_rect(close_rect(grect[old]), x, y)) hover_g = old;
	if (press_g >= 0 && !dragging && hypot(x - press_x, y - press_y) > 7 && !(press_g == G_NOTE && editing))
		dragging = true;
	if (dragging && fmode) { /* a floating gadget follows the pointer: the surface moves, so the pointer stays on the same spot of it */
		fm_h += sset.left ? (int)(x - press_x) : -(int)(x - press_x);
		fm_top += (int)(y - press_y);
		if (fm_top < 0) fm_top = 0;
		overlay_set_margin(fm_top, sset.left ? 0 : fm_h, 0, sset.left ? fm_h : 0);
		return;
	}
	drag_outside = dragging && (sset.left ? x > SB_W + 12 : x < -12);
	if (dragging) { /* insert before the first gadget whose middle is below the pointer */
		drop_target = drag_outside ? -2 : -1;
		if (!drag_outside)
		for (int k = 0; k < n_g; k++) {
			int g = order[k];
			if (grect[g].w > 0 && y < grect[g].y + grect[g].h / 2) { drop_target = g; break; }
		}
	}
	overlay_redraw();
}

/* a gadget dragged in from the gallery: the insertion line follows the pointer, and dropping adds it there */
static void dnd_motion(double x, double y, void *u) {
	(void)u; (void)x;
	dnd_over = true;
	drop_target = -1;
	for (int k = 0; k < n_g; k++) {
		int g = order[k];
		if (grect[g].w > 0 && y < grect[g].y + grect[g].h / 2) { drop_target = g; break; }
	}
	overlay_redraw();
}
static void dnd_leave(void *u) {
	(void)u;
	dnd_over = false;
	drop_target = -2;
	overlay_redraw();
}
static void apply_drop(void);
static void dnd_drop(const char *data, double x, double y, void *u) {
	(void)u; (void)x; (void)y;
	char id[64];
	snprintf(id, sizeof id, "%s", data);
	id[strcspn(id, "\r\n")] = 0;
	for (int i = 0; i < n_g; i++) {
		if (strcmp(gid[i], id) || !avail[i]) continue;
		on[i] = true;
		press_g = i;                      /* apply_drop moves press_g before drop_target */
		apply_drop();
		press_g = -1;
		save_config();
		break;
	}
	dnd_over = false;
	drop_target = -2;
	overlay_redraw();
}

static void apply_drop(void) {
	if (press_g < 0 || drop_target == press_g) return;
	int neworder[G_MAX], n = 0;
	bool inserted = false;
	for (int k = 0; k < n_g; k++) {
		int g = order[k];
		if (g == press_g) continue;
		if (g == drop_target) { neworder[n++] = press_g; inserted = true; }
		neworder[n++] = g;
	}
	if (!inserted) neworder[n++] = press_g; /* dropped at the end */
	memcpy(order, neworder, sizeof order);
	save_config();
}

static void open_flyout(const char *id, double y, const char *picture) {
	char self[512];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	if (n <= 0) return;
	self[n] = 0;
	char *slash = strrchr(self, '/');
	if (slash) *slash = 0;
	char path[640], ys[24];
	snprintf(path, sizeof path, "%s/wayhorn-gadgetfly", self);
	snprintf(ys, sizeof ys, "%d", (int)y);
	const char *side = fmode ? "float" : sset.left ? "left" : "right";
	if (fork() == 0) { setsid(); execl(path, path, id, ys, side, picture ? picture : "", (char *)NULL); _exit(127); }
}

static void open_gadget_options(const char *id) {
	char self[512];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	if (n <= 0) return;
	self[n] = 0;
	char *slash = strrchr(self, '/');
	if (slash) *slash = 0;
	char path[640];
	snprintf(path, sizeof path, "%s/wayhorn-gadgetopts", self);
	if (fork() == 0) { setsid(); execl(path, path, id, (char *)NULL); _exit(127); }
}

static void on_button(bool down, uint32_t button, double x, double y, void *u) {
	(void)u;
	if (button != BTN_LEFT) return;
	if (down) { /* remember what was pressed: a drag reorders, a click acts on release */
		press_g = -1;
		dragging = false;
		if (!gallery && !in_rect(plus_rect, x, y))
			for (int i = 0; i < n_g; i++)
				if (grect[i].w > 0 && in_rect(grect[i], x, y) && !in_rect(close_rect(grect[i]), x, y)) press_g = i;
		press_x = x; press_y = y;
		return;
	}
	if (dragging && fmode) { /* dropped: near the sidebar's side it docks again, anywhere else it stays where it is */
		dragging = false;
		press_g = -1;
		if (fm_h < SB_W + 6) {
			load_config();
			on[fgadget] = true;
			save_config();
			floats_set(gid[fgadget], 0, 0, true);
			overlay_quit();
		} else floats_set(gid[fgadget], fm_h, fm_top, false);
		return;
	}
	if (dragging && drag_outside) { /* dragged out of the sidebar: the gadget floats where it was dropped */
		int g = press_g;
		int h = sset.left ? (int)(x - 76) : (int)(76 - x), top = (int)(y - gheight[g] / 2.0 - 8);
		if (h < SB_W + 6) h = SB_W + 6;
		if (top < 0) top = 0;
		floats_set(gid[g], h, top, false);
		on[g] = false;
		save_config();
		spawn_self("--float", gid[g]);
		dragging = drag_outside = false;
		press_g = -1;
		drop_target = -2;
		overlay_redraw();
		return;
	}
	if (dragging) {
		apply_drop();
		dragging = false;
		press_g = -1;
		drop_target = -2;
		overlay_redraw();
		return;
	}
	press_g = -1;

	if (gallery) { /* pick a closed gadget, or click away */
		bool picked = false;
		for (int i = 0; i < n_g; i++)
			if (gal_item[i].w > 0 && in_rect(gal_item[i], x, y)) { on[i] = true; save_config(); picked = true; }
		(void)picked;
		gallery = false;
		overlay_redraw();
		return;
	}
	if (in_rect(plus_rect, x, y)) { open_gallery(); stop_editing(); overlay_redraw(); return; }
	if (lh_search.w > 0 && in_rect(lh_search, x, y)) {              /* the Longhorn sidebar's Search: the Start menu, whose typing searches */
		if (fork() == 0) { setsid(); execlp("wayhorn-startmenu", "wayhorn-startmenu", (char *)NULL); _exit(127); }
		return;
	}

	for (int i = 0; i < n_g; i++) {
		if (grect[i].w > 0 && has_options(i) && hover_g == i && in_rect(wrench_rect(grect[i]), x, y)) { /* the wrench */
			open_gadget_options(gid[i]);
			return;
		}
	}
	for (int i = 0; i < n_g; i++) {
		if (grect[i].w <= 0) continue;
		if (in_rect(close_rect(grect[i]), x, y) && hover_g == i) { /* the x shown on hover */
			if (fmode) { floats_set(gid[i], 0, 0, true); overlay_quit(); return; }
			on[i] = false;
			if (i == G_NOTE) stop_editing();
			save_config();
			hover_g = -1;
			overlay_redraw();
			return;
		}
	}
	if (grect[G_WELCOME].w > 0 && in_rect(grect[G_WELCOME], x, y)) {
		for (int i = 0; i < 3; i++) if (in_rect(welcome_link[i], x, y)) {
			char self[512]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
			if (n > 0) { self[n] = 0; char *sl = strrchr(self, '/'); if (sl) *sl = 0;
				char path[640]; snprintf(path, sizeof path, "%s/%s", self, welcome_cmd[i]);
				if (fork() == 0) { setsid(); execl(path, path, (char *)NULL); _exit(127); } }
		}
		return;
	}
	if (grect[G_CAL].w > 0 && in_rect(grect[G_CAL], x, y)) { open_flyout("calendar", grect[G_CAL].y, NULL); return; }
	if (grect[G_WEATHER].w > 0 && in_rect(grect[G_WEATHER], x, y)) { open_flyout("weather", grect[G_WEATHER].y, NULL); return; }
	if (grect[G_SLIDE].w > 0 && in_rect(grect[G_SLIDE], x, y)) {
		pic_ticks = 0;
		if (slide_controls && in_rect(slide_btn[0], x, y)) load_pic(cur_pic - 1);
		else if (slide_controls && in_rect(slide_btn[1], x, y)) slide_playing = !slide_playing;
		else if (slide_controls && in_rect(slide_btn[3], x, y)) { /* the picture, large, in a flyout */
			if (cur_pic >= 0) open_flyout("slideshow", grect[G_SLIDE].y, pics[cur_pic]);
		}
		else load_pic(cur_pic + 1); /* the next button, or the picture itself */
	}
	if (grect[G_FEED].w > 0 && in_rect(grect[G_FEED], x, y)) {
		if (feed_state != 2 || !n_fitems) { /* "View headlines": open the feed's site (or retry) */
			if (*feed_url && feed_state == 3) feed_start();
			else if (fork() == 0) {
				setsid();
				execlp("xdg-open", "xdg-open", *feed_url ? feed_url : "https://news.google.com", (char *)NULL);
				_exit(127);
			}
		} else if (in_rect(feed_nav_r[0], x, y)) { if (feed_page > 0) feed_page--; }
		else if (in_rect(feed_nav_r[1], x, y)) { if ((feed_page + 1) * FEED_PAGE < n_fitems) feed_page++; }
		else for (int i = 0; i < FEED_PAGE; i++)
			if (feed_item_r[i].w > 0 && in_rect(feed_item_r[i], x, y)) {
				const char *link = fitems[feed_page * FEED_PAGE + i].link;
				if (*link && fork() == 0) { setsid(); execlp("xdg-open", "xdg-open", link, (char *)NULL); _exit(127); }
			}
	}
	if (grect[G_PUZZLE].w > 0 && in_rect(grect[G_PUZZLE], x, y)) puzzle_click(x, y);
	if (grect[G_NOTE].w > 0 && in_rect(grect[G_NOTE], x, y)) {
		if (!editing) { editing = true; overlay_set_keyboard(true); }
	} else stop_editing();
	overlay_redraw();
}

static void on_key(xkb_keysym_t sym, const char *utf8, void *u) {
	(void)u;
	if (!editing) return;
	size_t n = strlen(note);
	if (sym == XKB_KEY_Escape) { stop_editing(); overlay_redraw(); return; }
	if (sym == XKB_KEY_BackSpace) {
		while (n && (note[n - 1] & 0xC0) == 0x80) n--;
		if (n) note[n - 1] = 0;
	} else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		if (n + 1 < sizeof note) { note[n] = '\n'; note[n + 1] = 0; }
	} else if (utf8[0] && (unsigned char)utf8[0] >= 0x20 && utf8[0] != 0x7f && n + strlen(utf8) + 1 < sizeof note) {
		strcat(note, utf8);
	} else return;
	save_note();
	blink = true;
	overlay_redraw();
}

static time_t cfg_mtime;

static time_t config_mtime(void) {
	char path[512];
	struct stat st;
	config_path(path, sizeof path);
	return stat(path, &st) == 0 ? st.st_mtime : 0;
}

/* ---------- the tray icon (sbtray.c): its menu commands arrive on a pipe ---------- */

static int cmd_pipe[2] = { -1, -1 };
static bool sidebar_shown = true;
static time_t front_until;                /* "Bring Gadgets to Front": above the windows for a few seconds */

/* ---------- ~/.config/wayhorn/sidebar-settings (Windows Sidebar Properties) ---------- */

static time_t sset_mtime;

static void sset_load(void) {
	const char *home = getenv("HOME");
	char p[600], line[128];
	snprintf(p, sizeof p, "%s/.config/wayhorn/sidebar-settings", home ? home : ".");
	struct stat st;
	sset_mtime = stat(p, &st) == 0 ? st.st_mtime : 0;
	sset.autostart = true; sset.ontop = false; sset.left = false; sset.monitor = 1;
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		int v;
		if (sscanf(line, "autostart=%d", &v) == 1) sset.autostart = v != 0;
		else if (sscanf(line, "ontop=%d", &v) == 1) sset.ontop = v != 0;
		else if (!strncmp(line, "side=left", 9)) sset.left = true;
		else if (sscanf(line, "monitor=%d", &v) == 1) sset.monitor = v == 2 ? 2 : 1;
	}
	fclose(f);
}

static uint32_t sset_anchor(void) {
	return ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
		(sset.left ? ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT : ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
}
static int base_layer(void) { return sset.ontop ? ZWLR_LAYER_SHELL_V1_LAYER_TOP : ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM; }

static void sset_apply_changes(void) {          /* Properties > Apply on a running sidebar */
	bool old_left = sset.left, old_top = sset.ontop;
	int old_mon = sset.monitor;
	sset_load();
	if (sset.monitor != old_mon) { /* another monitor: start over there */
		char self[512];
		ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
		if (n > 0) { self[n] = 0; overlay_prepare_exec(); execl(self, self, (char *)NULL); }
	}
	if (sset.left != old_left) overlay_set_anchor(sset_anchor());
	if (sset.ontop != old_top && !front_until) overlay_set_layer(base_layer());
}

static void open_sibling(const char *name) {
	char self[512];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	if (n <= 0) return;
	self[n] = 0;
	char *slash = strrchr(self, '/');
	if (slash) *slash = 0;
	char path[640];
	snprintf(path, sizeof path, "%s/%s", self, name);
	if (fork() == 0) { setsid(); execl(path, path, (char *)NULL); _exit(127); }
}

static void tray_command(void) {
	char c;
	while (read(cmd_pipe[0], &c, 1) == 1) {
		if (c == 'f') {
			if (!sidebar_shown) { sidebar_shown = true; sbtray_set_open(true); overlay_set_hidden(false); }
			overlay_set_layer(ZWLR_LAYER_SHELL_V1_LAYER_TOP);
			front_until = time(NULL) + 6;
		} else if (c == 'p') {
			open_sibling("wayhorn-sbprops");
		} else if (c == 'h') {
			if (fork() == 0) { setsid(); execlp("xdg-open", "xdg-open", "https://en.wikipedia.org/wiki/Windows_Sidebar", (char *)NULL); _exit(127); }
		} else if (c == 'g') {
			open_gallery();
		} else if (c == 't') {
			sidebar_shown = !sidebar_shown;
			sbtray_set_open(sidebar_shown);
			overlay_set_hidden(!sidebar_shown);
		}
	}
}

static void on_tick(void *u) {
	(void)u;
	if (front_until && time(NULL) >= front_until) { front_until = 0; overlay_set_layer(base_layer()); }
	{ /* Properties > Apply / OK wrote the settings file */
		const char *home = getenv("HOME");
		char p[600]; struct stat st;
		snprintf(p, sizeof p, "%s/.config/wayhorn/sidebar-settings", home ? home : ".");
		if (stat(p, &st) == 0 && st.st_mtime != sset_mtime) sset_apply_changes();
	}
	{ /* the gadget Options dialog wrote new settings */
		char gp[600]; struct stat gst;
		gs_path(gp, sizeof gp);
		if (stat(gp, &gst) == 0 && gst.st_mtime != gs_mtime) {
			char old_loc[128], old_dir[512]; bool old_f = gs.wf;
			snprintf(old_loc, sizeof old_loc, "%s", gs.wloc); snprintf(old_dir, sizeof old_dir, "%s", gs.sdir);
			gs_load();
			if (strcmp(old_loc, gs.wloc) || old_f != gs.wf) { if (wx_pipe) { pclose(wx_pipe); wx_pipe = NULL; } wx_state = 0; wx_last = 0; }
			if (strcmp(old_dir, gs.sdir)) { for (int i = 0; i < n_pics; i++) free(pics[i]); n_pics = 0; scan_pics(); if (n_pics) load_pic(0); }
		}
	}
	time_t m = config_mtime();
	if (m != cfg_mtime) { cfg_mtime = m; if (m != cfg_mtime_hint) load_config(); } /* the gallery added a gadget */
	sample();
	weather_poll();
	feed_poll();
	blink = !blink;
	if (slide_playing && ++pic_ticks >= gs.sdelay) { pic_ticks = 0; load_pic(cur_pic + 1); }
}

int main(int argc, char **argv) {
	ui_init();
	plugins_init();
	for (int i = 0; i < n_g; i++) avail[i] = true;
	gs_load();
	scan_pics();
	if (n_pics) load_pic(rand() % n_pics);
	feed_config();
	load_config();
	cfg_mtime = config_mtime();
	load_note();
	sample();

	if (argc >= 3 && !strcmp(argv[1], "--float")) { /* one gadget on the desktop */
		for (int i = 0; i < n_g; i++) if (!strcmp(gid[i], argv[2])) fgadget = i;
		if (fgadget < 0) return 1;
		fmode = true;
		sset_load();
		if (!floats_get(gid[fgadget], &fm_h, &fm_top)) { fm_h = 300; fm_top = 100; }
		static const struct overlay_ops fops = { .draw = draw_float, .motion = on_motion, .button = on_button, .key = on_key, .tick = on_tick };
		static struct overlay_cfg fcfg = { .width = SB_W, .exclusive = -1, .keyboard = 0 };
		fcfg.height = gheight[fgadget] + 16;
		fcfg.anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | (sset.left ? ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT : ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
		fcfg.margin_t = fm_top;
		if (sset.left) fcfg.margin_l = fm_h; else fcfg.margin_r = fm_h;
		if (sset.monitor == 2) overlay_secondary = true;
		char nm[96]; snprintf(nm, sizeof nm, "gfloat-%s", gid[fgadget]);
		overlay_kb_leave_hook = kb_left; return overlay_main_cfg(nm, "sidebar", base_layer(), &fops, NULL, &fcfg);
	}
	static const struct overlay_ops ops = {
		.draw = draw_sidebar, .motion = on_motion, .button = on_button, .key = on_key, .tick = on_tick,
		.dnd_motion = dnd_motion, .dnd_leave = dnd_leave, .dnd_drop = dnd_drop,
	};
	static struct overlay_cfg cfg = { .width = SB_W, .height = 0, .exclusive = SB_W, .keyboard = 0 };
	srand((unsigned)time(NULL));
	sset_load();
	cfg.anchor = sset_anchor();
	if (sset.monitor == 2) overlay_secondary = true;              /* the non-primary monitor */
	if (!sset.autostart) { overlay_start_hidden = true; sidebar_shown = false; sbtray_set_open(false); }
	if (pipe2(cmd_pipe, O_CLOEXEC | O_NONBLOCK) == 0) {
		static char icon[640];   /* the tray thread keeps reading it */
		snprintf(icon, sizeof icon, "%.560s/sidebar/icons/sidebar-tray.png", ui_assets_dir());
		overlay_extra_fd = cmd_pipe[0];
		overlay_extra_cb = tray_command;
		sbtray_start(cmd_pipe[1], icon);
	}
	{ /* gadgets left on the desktop last time */
		char fp[600], fl[200];
		floats_path(fp, sizeof fp);
		FILE *ff = fopen(fp, "r");
		if (ff) {
			while (fgets(fl, sizeof fl, ff)) { char nm[64]; if (sscanf(fl, "%63s", nm) == 1) spawn_self("--float", nm); }
			fclose(ff);
		}
	}
	/* BOTTOM layer: arranged after the taskbar, so it never takes its space */
	overlay_kb_leave_hook = kb_left; return overlay_main_cfg("sidebar", "wayhorn-sidebar", base_layer(), &ops, NULL, &cfg); /* "wayhorn-": blur behind the glass pane (masked by the surface alpha, so bare wallpaper stays sharp) */
}
