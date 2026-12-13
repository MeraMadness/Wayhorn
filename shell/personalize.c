/* wayhorn-personalize: Vista's "Personalization" control panel page, as an ordinary window (xdg-toplevel).
 *
 *   Personalize appearance and sounds: seven links (Window Color and Appearance, Desktop Background, Screen Saver,
 *   Sounds, Mouse Pointers, Theme, Display Settings) and Tasks / See also in the green navigation pane.
 *   Desktop Background (wayhorn-personalize --page wallpaper): the wallpaper picker. Clicking a picture previews it on
 *   the desktop at once (it writes ~/.config/wayhorn/wallpaper, which wayhorn-wallpaper watches); OK keeps it,
 *   Cancel puts the old one back. Location switches between the Vista wallpapers and your Pictures; Browse... opens a
 *   file chooser (zenity). The three radio buttons are fill, tile and centre.
 * Window Color and Appearance, Theme and Screen Saver are not implemented: their links say so.
 * The window art follows the real Vista 6.0 pages measured in the VM. */
#define _GNU_SOURCE
#include <cairo.h>
#include <dirent.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <time.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include <X11/Xcursor/Xcursor.h>
#include <dirent.h>
#include "savers.h"
#include "wstyle.h"
#include <sys/socket.h>
#include <sys/un.h>
#include "ui.h"
#include "cpapps.h"
#include <pwd.h>
#include <ctype.h>
#include "xdg-shell-client-protocol.h"
#include "outman.h"
#include <sys/wait.h>

static int W = 785, H = 560;      /* the pages are windows of different sizes (the settings dialogs are small) */
#define NAV_W 200      /* measured on the real Personalization window: a 200 px pane, a 32 px address bar */
#define TOP_H 32

static struct {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct xdg_wm_base *wm;
	struct wl_surface *surface;
	struct xdg_surface *xsurf;
	struct xdg_toplevel *top;
	bool configured, running;
} G;

enum { PAGE_MAIN, PAGE_WALL, PAGE_COLOR, PAGE_SAVER, PAGE_THEME, PAGE_SOUND, PAGE_MOUSE, PAGE_ICONS, PAGE_DISPLAY, PAGE_DPI, PAGE_EASE, PAGE_STYLE, PAGE_APPEAR, PAGE_EFFECTS, PAGE_DISPKEEP, PAGE_DISPADV, PAGE_GLASS };
static int exit_code;                        /* the keep box tells Display Settings whether the new layout was kept */
static int page = PAGE_MAIN;

/* Mouse Properties and Desktop Icon Settings are Segoe UI 8 pt on a real Vista (label widths measured); the other pages are 9 pt */
static const char *page_font(void) {
	extern const char *ui_font;
	return (page == PAGE_MOUSE || page == PAGE_ICONS) ? (strstr(ui_font, "Segoe") ? "Segoe UI 8" : "Sans 8") : ui_font;
}
#define PFONT page_font()

/* ---- history for the address bar's Back / Forward (only the pages inside this window have one) ---- */
static int ease_page = -1;                      /* -1: the Ease of Access centre, 0..6: one of its settings pages */
static int nav_pg[24], nav_ep[24], nav_n, nav_pos;
static bool has_bar(void);
static void redraw(void);
static struct rect crumb_home;                 /* the "Personalization" crumb, set by draw_top */
static struct rect pc_arrow[6], pc_cp;         /* the arrow before each crumb (a menu of what is below the crumb to its left), and the "Control Panel" crumb */
static const char *pc_parts[5]; static int pc_np;
static int dd_for = -1, dd_n, dd_scroll;       /* the address bar's open drop-down: which arrow, how many items, the first row shown */
static void dd_draw(cairo_t *cr);
static void nav_show(int pg, int ep);
static void nav_push(void) {
	if (nav_n == 0) { nav_pg[0] = PAGE_MAIN; nav_ep[0] = -1; nav_n = 1; nav_pos = 0; if (page == PAGE_MAIN) return; }
	if (nav_pg[nav_pos] == page && nav_ep[nav_pos] == ease_page) return;
	if (nav_pos < nav_n - 1) nav_n = nav_pos + 1;                       /* going somewhere new drops the forward pages */
	if (nav_n >= 24) { memmove(nav_pg, nav_pg + 1, 23 * sizeof *nav_pg); memmove(nav_ep, nav_ep + 1, 23 * sizeof *nav_ep); nav_n--; }
	nav_pg[nav_n] = page; nav_ep[nav_n] = ease_page; nav_n++; nav_pos = nav_n - 1;
}
static bool nav_can_back(void) { return nav_pos > 0; }
static bool nav_can_fwd(void) { return nav_pos < nav_n - 1; }
static void nav_back(void) { if (nav_can_back()) { nav_pos--; nav_show(nav_pg[nav_pos], nav_ep[nav_pos]); } }
static void nav_fwd(void) { if (nav_can_fwd()) { nav_pos++; nav_show(nav_pg[nav_pos], nav_ep[nav_pos]); } }
static void nav_home(void) { if (page != PAGE_MAIN) { page = PAGE_MAIN; ease_page = -1; nav_push(); nav_show(PAGE_MAIN, -1); } }
static double px = -1, py = -1;
static bool pressed_btn;                  /* the left button is down (a hovered button looks pressed) */
static int hover = -1;
static char note[160];

struct link { const char *title, *desc, *icon; const char *cmd; };
static const struct link links[] = {
	{ "Window Color and Appearance", "Fine tune the color and style of your windows.", "preferences-desktop-theme", "@color" },
	{ "Desktop Background", "Choose from available backgrounds or colors or use one of your own pictures to decorate the desktop.", "preferences-desktop-wallpaper", "@wall" },
	{ "Screen Saver", "Change your screen saver or adjust when it displays. A screen saver is a picture or animation that covers your screen and appears when your computer is idle for a set period of time.", "preferences-desktop-screensaver", "wayhorn-personalize --page screensaver" },
	{ "Sounds", "Change which sounds are heard when you do everything from getting e-mail to emptying your Recycle Bin.", "preferences-desktop-sound", "wayhorn-personalize --page sound" },
	{ "Mouse Pointers", "Pick a different mouse pointer. You can also change how the mouse pointer looks during such activities as clicking and selecting.", "input-mouse", "wayhorn-personalize --page mouse" },
	{ "Theme", "Change the theme. Themes can change a wide range of visual and auditory elements at one time including the appearance of menus, icons, backgrounds, screen savers, some computer sounds, and mouse pointers.", "preferences-desktop-theme", "wayhorn-personalize --page theme" },
	{ "Display Settings", "Adjust your monitor resolution, which changes the view so more or fewer items fit on the screen. You can also control monitor flicker (refresh rate).", "video-display", "wayhorn-personalize --page display" },
};
#define N_LINKS ((int)(sizeof links / sizeof *links))
static int wrap_lines(const char *s, double w) {
	char line[400], word[120], trial[520];
	const char *p = s;
	int n = 0;
	line[0] = 0;
	while (*p) {
		int k = 0;
		while (*p && *p != ' ' && k < 119) word[k++] = *p++;
		word[k] = 0;
		while (*p == ' ') p++;
		snprintf(trial, sizeof trial, "%s%s%s", line, line[0] ? " " : "", word);
		if (line[0] && ui_text_width(PFONT, trial) > w) { n++; snprintf(line, sizeof line, "%s", word); }
		else snprintf(line, sizeof line, "%s", trial);
	}
	return line[0] ? n + 1 : n;
}

/* the top of link i: each row is its title line, its wrapped description and a gap */
static double link_y(int i) {
	double y = 0;
	for (int k = 0; k < i; k++) y += 21 + 15 * wrap_lines(links[k].desc, 512) + 13;
	return y;
}

/* ---------- wallpapers ---------- */

struct wp { char path[700]; cairo_surface_t *thumb; char grp[48]; int ord; };
static struct wp wps[400];
static int n_wps, selected = -1, scroll_row;
static double scroll_px;                                        /* the picture list scrolls by pixels (groups have headers) */
static bool loc_open; static int loc_hover = -1, loc_pick;      /* the Location drop-down */
static int location;                 /* 0 Windows Wallpapers, 1 Pictures */
static int pos_mode;                 /* radio: 0 fill, 1 tile, 2 centre, 3 fit, 4 stretch */
static char old_cfg[1500];
static bool had_cfg;

static void cfg_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/wallpaper", home ? home : ".");
}

static const char *mode_name(int m) { return m == 1 ? "tile" : m == 2 ? "center" : m == 3 ? "fit" : m == 4 ? "stretch" : "fill"; }

static bool vid_ext(const char *n);
static void write_cfg(const char *path, int mode) {
	char p[600], d[600];
	cfg_path(p, sizeof p);
	snprintf(d, sizeof d, "%s", p);
	*strrchr(d, '/') = 0;
	mkdir(d, 0755);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "path=%s\nmode=%s\n", path, mode_name(mode));
	fclose(f);
	if (vid_ext(path)) { char dp[620]; snprintf(dp, sizeof dp, "%.*s/dream", (int)(strrchr(p, '/') - p), p); unlink(dp); }              /* a freshly chosen Dream plays */
}

static void read_old(void) {
	char p[600];
	cfg_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) return;
	size_t n = fread(old_cfg, 1, sizeof old_cfg - 1, f);
	old_cfg[n] = 0;
	had_cfg = true;
	fclose(f);
	char *m = strstr(old_cfg, "mode=");
	if (m) pos_mode = !strncmp(m + 5, "tile", 4) ? 1 : !strncmp(m + 5, "center", 6) ? 2 : !strncmp(m + 5, "fit", 3) ? 3 : !strncmp(m + 5, "stretch", 7) ? 4 : 0;
}

static void restore_old(void) {
	char p[600];
	cfg_path(p, sizeof p);
	if (had_cfg) { FILE *f = fopen(p, "w"); if (f) { fputs(old_cfg, f); fclose(f); } }
	else unlink(p);
}

static const char *wp_thumb;                                   /* a video: its thumbnail picture (cut with ffmpeg) stands in for the file */
static void add_wp(const char *path) {
	if (n_wps >= (int)(sizeof wps / sizeof *wps)) return;
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(wp_thumb ? wp_thumb : path, 120, 90, TRUE, NULL);
	if (!pb) return;
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	uint32_t *dst = (uint32_t *)cairo_image_surface_get_data(s);
	int ds = cairo_image_surface_get_stride(s) / 4;
	const guchar *src = gdk_pixbuf_get_pixels(pb);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			const guchar *p = src + (size_t)y * rs + (size_t)x * n;
			dst[y * ds + x] = 0xff000000u | p[0] << 16 | p[1] << 8 | p[2];
		}
	cairo_surface_mark_dirty(s);
	g_object_unref(pb);
	snprintf(wps[n_wps].path, sizeof wps[n_wps].path, "%s", path);
	wps[n_wps].grp[0] = 0; wps[n_wps].ord = n_wps;
	if (!wp_thumb) { FILE *xf = fopen(path, "rb"); if (xf) { static char buf[90000]; size_t nn = fread(buf, 1, sizeof buf - 1, xf); buf[nn] = 0; fclose(xf);        /* the picture's own category: XMP dc:subject */
	  char *sj = memmem(buf, nn, "<dc:subject>", 12); if (sj) { char *li = memmem(sj, nn - (sj - buf), "<rdf:li>", 8); if (li) { li += 8; char *e = memmem(li, nn - (li - buf), "</rdf:li>", 9); if (e && e - li < 47) { memcpy(wps[n_wps].grp, li, e - li); wps[n_wps].grp[e - li] = 0; } } } } }
	wps[n_wps++].thumb = s;
}

static int strcoll_names(const void *a, const void *b) { return strverscmp(*(char *const *)a, *(char *const *)b); }
static bool vid_ext(const char *n) {
	static const char *ext[] = { ".mp4", ".m4v", ".mkv", ".webm", ".mov", ".avi", ".wmv", ".mpg", ".mpeg", ".ogv" };
	size_t l = strlen(n);
	for (unsigned i = 0; i < sizeof ext / sizeof *ext; i++) { size_t e = strlen(ext[i]); if (l > e && !strcasecmp(n + l - e, ext[i])) return true; }
	return false;
}
/* Dreamhorn: the videos of a folder are "Dreams"; their thumbnails are a frame cut once and cached */
static void scan_videos(const char *dir) {
	DIR *d = opendir(dir);
	if (!d) return;
	char *names[400]; int n = 0; struct dirent *e;
	while ((e = readdir(d)) && n < 400) if (e->d_name[0] != '.' && vid_ext(e->d_name)) names[n++] = strdup(e->d_name);
	closedir(d);
	qsort(names, n, sizeof *names, (int (*)(const void *, const void *))strcoll_names);
	const char *home = getenv("HOME"); char cd[700]; snprintf(cd, sizeof cd, "%s/.cache/wayhorn/dream", home ? home : "."); g_mkdir_with_parents(cd, 0755);
	for (int i = 0; i < n; i++) {
		char p[900], tp[900]; snprintf(p, sizeof p, "%s/%s", dir, names[i]);
		struct stat st; if (stat(p, &st) != 0) { free(names[i]); continue; }
		snprintf(tp, sizeof tp, "%s/%08x-%lx.png", cd, g_str_hash(p), (long)st.st_mtime);
		if (access(tp, R_OK) != 0) {
			char *argv[] = { "ffmpeg", "-v", "quiet", "-y", "-ss", "2", "-i", p, "-frames:v", "1", "-vf", "scale=240:-1", tp, NULL };
			g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL);
			if (access(tp, R_OK) != 0) { char *a2[] = { "ffmpeg", "-v", "quiet", "-y", "-i", p, "-frames:v", "1", "-vf", "scale=240:-1", tp, NULL };   /* a clip shorter than 2 s */
				g_spawn_sync(NULL, a2, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL); }
		}
		if (access(tp, R_OK) == 0) { wp_thumb = tp; add_wp(p); wp_thumb = NULL; }
		free(names[i]);
	}
}

static int cmp_str(const void *a, const void *b) {
	const char *x = *(char *const *)a, *y = *(char *const *)b;
	return strverscmp(x, y);
}

static void scan_dir(const char *dir) {
	DIR *d = opendir(dir);
	if (!d) return;
	char *names[200];
	int n = 0;
	struct dirent *e;
	while ((e = readdir(d)) && n < 200) {
		size_t l = strlen(e->d_name);
		if (l > 4 && (!strcasecmp(e->d_name + l - 4, ".jpg") || !strcasecmp(e->d_name + l - 4, ".png") || !strcasecmp(e->d_name + l - 5, ".jpeg")))
			names[n++] = strdup(e->d_name);
	}
	closedir(d);
	qsort(names, n, sizeof *names, cmp_str);
	for (int i = 0; i < n; i++) {
		char p[900];
		snprintf(p, sizeof p, "%s/%s", dir, names[i]);
		add_wp(p);
		free(names[i]);
	}
}

struct prow { int hdr; int first, n; double y, h; };           /* a group header or a row of up to four pictures */
static struct prow prows[260]; static int n_prows; static double list_h;
#define CELL_PW 136
#define PCOLS 4
static int cmp_wp(const void *a, const void *b) { const struct wp *x = a, *y = b; int c = strcmp(x->grp, y->grp); return c ? c : x->ord - y->ord; }
static void build_rows(void) {
	n_prows = 0; double y = 0;
	for (int i = 0; i < n_wps && n_prows < 250;) {
		int j = i; while (j < n_wps && !strcmp(wps[j].grp, wps[i].grp)) j++;
		if (wps[i].grp[0]) { prows[n_prows++] = (struct prow){ 1, i, j - i, y, 46 }; y += 46; }
		for (int k = i; k < j && n_prows < 255; k += PCOLS) { int cnt = j - k < PCOLS ? j - k : PCOLS; prows[n_prows++] = (struct prow){ 0, k, cnt, y, 109 }; y += 109; }
		y += 8; i = j;
	}
	list_h = y;
}
static void load_location(void) {
	for (int i = 0; i < n_wps; i++) if (wps[i].thumb) cairo_surface_destroy(wps[i].thumb);
	n_wps = 0; selected = -1; scroll_row = 0;
	char d[700];
	if (location == 0) { snprintf(d, sizeof d, "%s/wallpapers", ui_assets_dir()); scan_dir(d); }
	else if (location == 1) {
		const char *home = getenv("HOME");
		snprintf(d, sizeof d, "%s/Pictures/Wallpapers", home ? home : ".");
		scan_dir(d);
		snprintf(d, sizeof d, "%s/Pictures", home ? home : ".");
		scan_dir(d);
	} else if (location == 4) {                                       /* Videos: the Dreams (Dreamhorn) */
		const char *home = getenv("HOME");
		snprintf(d, sizeof d, "%s/Videos/Dreams", home ? home : "."); scan_videos(d);
		snprintf(d, sizeof d, "%s/Videos", home ? home : "."); scan_videos(d);
	}
	qsort(wps, n_wps, sizeof wps[0], cmp_wp); scroll_px = 0; build_rows();
	char p[600], line[800];
	cfg_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (f) {
		while (fgets(line, sizeof line, f))
			if (!strncmp(line, "path=", 5)) {
				line[strcspn(line, "\r\n")] = 0;
				for (int i = 0; i < n_wps; i++) if (!strcmp(wps[i].path, line + 5)) selected = i;
			}
		fclose(f);
	}
}

/* ---------- drawing ---------- */

static void col(cairo_t *cr, uint32_t rgb, double a) {
	cairo_set_source_rgba(cr, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, a);
}
static void text(cairo_t *cr, const char *s, double x, double y, double w, uint32_t rgb) {
	ui_text(cr, PFONT, s, x, y, w, 0, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, 1, false);
}
static void ctext(cairo_t *cr, const char *s, double x, double y, double w, uint32_t rgb) {
	ui_text(cr, PFONT, s, x, y, w, 1, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, 1, false);
}
static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}
static bool inr(double x, double y, double rx, double ry, double rw, double rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }

/* a paragraph wrapped to `w` pixels, returns its height */
static double para2(cairo_t *cr, const char *s, double x, double y, double w, uint32_t rgb, int lh);
static double para(cairo_t *cr, const char *s, double x, double y, double w, uint32_t rgb) { return para2(cr, s, x, y, w, rgb, 16); }
static double para2(cairo_t *cr, const char *s, double x, double y, double w, uint32_t rgb, int lh) {
	char line[400], word[120];
	const char *p = s;
	double yy = y;
	line[0] = 0;
	while (*p) {
		int n = 0;
		while (*p && *p != ' ' && n < 119) word[n++] = *p++;
		word[n] = 0;
		while (*p == ' ') p++;
		char trial[520];
		snprintf(trial, sizeof trial, "%s%s%s", line, line[0] ? " " : "", word);
		if (line[0] && ui_text_width(PFONT, trial) > w) { text(cr, line, x, yy, w + 30, rgb); yy += lh; snprintf(line, sizeof line, "%s", word); }
		else snprintf(line, sizeof line, "%s", trial);
	}
	if (line[0]) { text(cr, line, x, yy, w + 30, rgb); yy += lh; }
	return yy - y;
}

/* the light swoosh at the bottom of Vista's Control Panel pane: shell32.dll bitmap 632 (black = nothing), added to the gradient */
static void pane_swoosh(cairo_t *cr) {
	static cairo_surface_t *sw; static bool tried;
	if (!tried) { tried = true; char p[700]; snprintf(p, sizeof p, "%s/personalize/pane_swoosh.png", ui_assets_dir()); sw = cairo_image_surface_create_from_png(p); if (cairo_surface_status(sw) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(sw); sw = NULL; } }
	if (!sw) return;
	cairo_save(cr);
	cairo_rectangle(cr, 0, TOP_H, NAV_W, H - TOP_H); cairo_clip(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
	cairo_set_source_surface(cr, sw, 0, H - cairo_image_surface_get_height(sw));
	cairo_paint_with_alpha(cr, 0.10);          /* the real pane shows it faintly */
	cairo_restore(cr);
}

static void draw_nav(cairo_t *cr) {
	cairo_pattern_t *g = cairo_pattern_create_linear(0, TOP_H, 0, H);
	cairo_pattern_add_color_stop_rgb(g, 0, 65 / 255.0, 111 / 255.0, 165 / 255.0);       /* sampled on the real window */
	cairo_pattern_add_color_stop_rgb(g, 0.5, 88 / 255.0, 151 / 255.0, 135 / 255.0);
	cairo_pattern_add_color_stop_rgb(g, 1, 111 / 255.0, 186 / 255.0, 114 / 255.0);
	cairo_set_source(cr, g);
	cairo_rectangle(cr, 0, TOP_H, NAV_W, H - TOP_H);
	cairo_fill(cr);
	cairo_pattern_destroy(g);
	pane_swoosh(cr);
	ui_text(cr, PFONT, "Tasks", 28, TOP_H + 15, 160, 0, 1, 1, 1, 1, false);
	bool h1 = hover == 100, h2 = hover == 101;
	ui_text(cr, PFONT, "Change desktop icons", 28, TOP_H + 40, 165, 0, 1, 1, h1 ? 0.7 : 1, 1, false);
	ui_text(cr, PFONT, "Adjust font size (DPI)", 28, TOP_H + 65, 160, 0, 1, 1, h2 ? 0.7 : 1, 1, false);
	ui_text(cr, PFONT, "Change shell style", 28, TOP_H + 90, 160, 0, 1, 1, hover == 104 ? 0.7 : 1, 1, false);
	{ /* the UAC shield: this one needs administrator rights on Windows */
		char sp[700];
		snprintf(sp, sizeof sp, "%s/personalize/shield16.png", ui_assets_dir());
		cairo_surface_t *sh = ui_icon(sp, 16);
		if (sh) { cairo_set_source_surface(cr, sh, 8, TOP_H + 64); cairo_paint(cr); }
	}
	ui_text(cr, PFONT, "See also", 28, H - 91, 160, 0, 1, 1, 1, 1, false);
	ui_text(cr, PFONT, "Taskbar and Start Menu", 28, H - 66, 165, 0, 1, 1, hover == 102 ? 0.7 : 1, 1, false);
	ui_text(cr, PFONT, "Ease of Access", 28, H - 41, 165, 0, 1, 1, hover == 103 ? 0.7 : 1, 1, false);
}

static void draw_top(cairo_t *cr) {
	/* the address row is glass in Vista: the client leaves it transparent and the window frame shows through */
	cairo_save(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_rectangle(cr, 0, 0, W, TOP_H);
	cairo_fill(cr);
	cairo_restore(cr);
	for (int i = 0; i < 2; i++) { /* back / forward: the real Vista buttons (aero.msstyles), four stacked states */
		char ip[700]; snprintf(ip, sizeof ip, "%s/personalize/%s.png", ui_assets_dir(), i ? "nav_fwd" : "nav_back");
		cairo_surface_t *im = cairo_image_surface_create_from_png(ip);
		if (cairo_surface_status(im) == CAIRO_STATUS_SUCCESS) {
			int fh = cairo_image_surface_get_height(im) / 4, fw = cairo_image_surface_get_width(im);
			double bx = 2 + i * 27, by = 1;
			bool can = i ? nav_can_fwd() : nav_can_back(), hot = can && inr(px, py, bx, by, fw, fh);
			int st = !can ? 3 : (hot && pressed_btn) ? 2 : hot ? 1 : 0;
			cairo_save(cr); cairo_rectangle(cr, bx, by, fw, fh); cairo_clip(cr);
			cairo_set_source_surface(cr, im, bx, by - st * fh); cairo_paint(cr); cairo_restore(cr);
		}
		cairo_surface_destroy(im);
	}
	cairo_set_source_rgba(cr, 0.1, 0.1, 0.1, 0.85);                    /* the history drop-down arrow */
	cairo_move_to(cr, 60, 14); cairo_line_to(cr, 66, 14); cairo_line_to(cr, 63, 18); cairo_close_path(cr); cairo_fill(cr);
	/* the breadcrumb */
	double bx = 72, bw = W - 72 - 274;
	rounded(cr, bx + 0.5, 4.5, bw, 21, 2);
	cairo_set_source_rgba(cr, 0.93, 0.97, 1, 0.82); cairo_fill_preserve(cr);                 /* Aero's address bar is see-through glass */
	cairo_set_source_rgba(cr, 0.15, 0.25, 0.38, 0.75); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	{ static cairo_surface_t *cp; static bool cpl; if (!cpl) { cpl = true; char ip[700]; snprintf(ip, sizeof ip, "%s/personalize/cp16.png", ui_assets_dir()); cp = cairo_image_surface_create_from_png(ip); if (cairo_surface_status(cp) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(cp); cp = NULL; } }
	  if (cp) { cairo_set_source_surface(cr, cp, bx + 5, 7); cairo_paint(cr); } }       /* the Personalization icon (themecpl.dll) */
	double tx = bx + 33; crumb_home.w = 0; pc_cp.w = 0; memset(pc_arrow, 0, sizeof pc_arrow);
	{ pc_arrow[0] = (struct rect){ tx - 8, 5, 12, 20 };
	  if (inr(px, py, pc_arrow[0].x, pc_arrow[0].y, 12, 20) || dd_for == 0) { rounded(cr, tx - 7.5, 5.5, 11, 19, 2); cairo_set_source_rgba(cr, 1, 1, 1, 0.55); cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 0.4, 0.55, 0.75, 0.8); cairo_stroke(cr); }
	  cairo_set_source_rgb(cr, 0.1, 0.1, 0.1); cairo_move_to(cr, tx - 6, 11); cairo_line_to(cr, tx - 2, 15); cairo_line_to(cr, tx - 6, 19); cairo_fill(cr); tx += 6; }       /* the arrow after the icon */
	const char *parts[4]; int np = 0; parts[np++] = "Control Panel";
	if (page == PAGE_EASE) { parts[np++] = "Ease of Access"; parts[np++] = "Ease of Access Center"; }
	else { parts[np++] = "Personalization"; if (page == PAGE_COLOR) parts[np++] = "Window Color and Appearance"; else if (page == PAGE_WALL) parts[np++] = "Desktop Background"; }
	pc_np = np; for (int k = 0; k < np; k++) pc_parts[k] = parts[k];
	for (int k = 0; k < np; k++) {
		if (k == 0) pc_cp = (struct rect){ tx - 2, 5, ui_text_width(PFONT, parts[k]) + 6, 20 };
		if (k == 1 && page != PAGE_EASE) crumb_home = (struct rect){ tx - 2, 5, ui_text_width(PFONT, parts[k]) + 6, 20 };
		text(cr, parts[k], tx, 8, 260, 0x000000); tx += ui_text_width(PFONT, parts[k]) + 10;
		if (k < np - 1) {
			pc_arrow[k + 1] = (struct rect){ tx - 3, 5, 12, 20 };
			if (inr(px, py, tx - 3, 5, 12, 20) || dd_for == k + 1) { rounded(cr, tx - 2.5, 5.5, 11, 19, 2); cairo_set_source_rgba(cr, 1, 1, 1, 0.55); cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 0.4, 0.55, 0.75, 0.8); cairo_stroke(cr); }
			cairo_set_source_rgb(cr, 0.1, 0.1, 0.1); cairo_move_to(cr, tx, 11); cairo_line_to(cr, tx + 4, 15); cairo_line_to(cr, tx, 19); cairo_fill(cr); tx += 14;
		}
	}
	/* refresh */
	rounded(cr, bx + bw + 6.5, 4.5, 20, 21, 2);
	cairo_set_source_rgba(cr, 0.85, 0.9, 0.97, 0.9); cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.25, 0.35, 0.5, 0.9); cairo_stroke(cr);
	{ static cairo_surface_t *rg; static bool rgl; if (!rgl) { rgl = true; char rp[700]; snprintf(rp, sizeof rp, "%s/explorer/refresh_glyph_0.png", ui_assets_dir()); rg = cairo_image_surface_create_from_png(rp); if (cairo_surface_status(rg) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(rg); rg = NULL; } }
	  if (rg) { cairo_set_source_surface(cr, rg, bx + bw + 8, 7); cairo_paint(cr); } }       /* the two blue arrows, cut from the real button */
	/* search */
	double sx = W - 239;
	rounded(cr, sx + 0.5, 4.5, 237, 21, 2);
	cairo_set_source_rgba(cr, 0.93, 0.97, 1, 0.78); cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.15, 0.25, 0.38, 0.75); cairo_stroke(cr);
	ui_text(cr, strstr(ui_font, "Segoe") ? "Segoe UI Italic 9" : "Sans Italic 9", "Search", sx + 8, 8, 160, 0, 0.5, 0.5, 0.5, 1, false);
	cairo_set_source_rgb(cr, 0.2, 0.35, 0.65); cairo_set_line_width(cr, 1.6);          /* the magnifier */
	cairo_new_path(cr); cairo_arc(cr, sx + 222, 13, 4, 0, 2 * M_PI); cairo_stroke(cr);
	cairo_move_to(cr, sx + 225, 16); cairo_line_to(cr, sx + 229, 20); cairo_stroke(cr);
}

static void draw_main(cairo_t *cr) {
	draw_nav(cr);
	cairo_rectangle(cr, NAV_W, TOP_H, W - NAV_W, H - TOP_H);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	ui_text(cr, "Segoe UI 12", "Personalize appearance and sounds", NAV_W + 23, TOP_H + 21, 520, 0, 0, 0.2, 0.6, 1, false);
	for (int i = 0; i < N_LINKS; i++) {
		double y = TOP_H + 54 + link_y(i);
		static const char *pic[N_LINKS] = { "color", "wall", "saver", "sounds", "mouse", "theme", "display" };
		char ip[700];
		snprintf(ip, sizeof ip, "%s/personalize/%s.png", ui_assets_dir(), pic[i]);   /* the real icons, cut from a Vista window */
		cairo_surface_t *ic = ui_icon(ip, 32);
		if (!ic) ic = ui_icon_or_app(links[i].icon, 32);
		if (ic) { cairo_set_source_surface(cr, ic, NAV_W + 18, y - 4); cairo_paint(cr); }
		bool dead = !links[i].cmd;
		text(cr, links[i].title, NAV_W + 57, y, 400, dead ? 0x6a7c97 : hover == i ? 0x0066cc : 0x0033cc);
		if (!dead && hover == i) { /* the link underlines under the pointer */
			cairo_rectangle(cr, NAV_W + 57, y + 17, ui_text_width(PFONT, links[i].title), 1);
			col(cr, 0x0066cc, 1); cairo_fill(cr);
		}
		para2(cr, links[i].desc, NAV_W + 57, y + 21, 512, 0x000000, 15);
	}
	if (note[0]) text(cr, note, NAV_W + 24, H - 34, W - NAV_W - 48, 0x707070);
}

#define GRID_X 100      /* the VM centres this page: content starts 101 px in, the list is 583 x 255 */
#define GRID_Y (TOP_H + 130)
#define CELL_W 112
#define CELL_H 106
#define GRID_W 566
#define GRID_H 248
static int cols(void) { return GRID_W / CELL_W; }

static void radio(cairo_t *cr, double x, double y, bool on) { ui_radio(cr, x - 6.5, y - 6.5, on, true, false, false); }

static void button(cairo_t *cr, double x, double y, double w, double h, const char *label, bool hot, bool def) {
	ui_button_frame(cr, x, y, w, h, ui_button_state(true, hot, hot && pressed_btn, def));
	ui_text_mn(cr, PFONT, label, x, y + (h - 16) / 2, w, 1, 0, 0, 0, 1, false);
}

static void draw_wall(cairo_t *cr) {
	cairo_rectangle(cr, 0, TOP_H, W, H - TOP_H);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	ui_text(cr, "Segoe UI 12", "Choose a desktop background", GRID_X, TOP_H + 18, 500, 0, 0, 0.2, 0.6, 1, false);
	para(cr, "Click a picture or video to make it your desktop background. To use a picture or video that's not listed, browse to the picture or video and double click it.", GRID_X, TOP_H + 45, 548, 0x000000);
	text(cr, "Location", GRID_X, TOP_H + 93, 80, 0x000000);
	double bx = GRID_X + 56, by = TOP_H + 93;
	ui_combo_frame(cr, bx, by, 250, 22, true, hover == 199, loc_open);                                       /* the real combo box: the text and a button for the arrow */
	{ static const char *lab[8] = { "Windows Wallpapers", "Videos", "Sample Videos", "Public Videos", "Pictures", "Sample Pictures", "Public Pictures", "Solid Colors" };
	  text(cr, lab[loc_pick & 7], bx + 6, by + 3, 200, 0x000000);
	  cairo_set_source_rgba(cr, 0, 0, 0, 0.5); static const double dd[2] = { 1, 1 }; cairo_set_dash(cr, dd, 2, 0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, bx + 4.5, by + 3.5, ui_text_width(PFONT, lab[loc_pick & 7]) + 4, 15); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0); }
	button(cr, bx + 261, by - 1, 77, 23, "&Browse...", hover == 200, false);
	/* the picture grid: groups with a header and a rule, four pictures to a row, a scroll bar inside the box */
	cairo_rectangle(cr, GRID_X + 0.5, GRID_Y - 0.5, GRID_W, GRID_H + 1); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.51, 0.55, 0.62); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_save(cr); cairo_rectangle(cr, GRID_X + 1, GRID_Y, GRID_W - 2 - 17, GRID_H); cairo_clip(cr);
	for (int r_ = 0; r_ < n_prows; r_++) {
		struct prow *pr = &prows[r_]; double ry = GRID_Y + pr->y - scroll_px; if (ry > GRID_Y + GRID_H || ry + pr->h < GRID_Y) continue;
		if (pr->hdr) {
			char hb[80]; snprintf(hb, sizeof hb, "%s (%d)", wps[pr->first].grp, pr->n); text(cr, hb, GRID_X + 12, ry + 16, 300, 0x0033cc);
			double tw = ui_text_width(PFONT, hb) + 8; cairo_rectangle(cr, GRID_X + 12 + tw, ry + 24, GRID_W - 17 - 12 - 12 - tw - 22, 1); cairo_set_source_rgb(cr, 0.7, 0.78, 0.9); cairo_fill(cr);
			cairo_set_source_rgb(cr, 0.1, 0.2, 0.6); cairo_set_line_width(cr, 1.4); cairo_move_to(cr, GRID_X + GRID_W - 17 - 30, ry + 26); cairo_rel_line_to(cr, 3.5, -3.5); cairo_rel_line_to(cr, 3.5, 3.5); cairo_stroke(cr);   /* the collapse chevron */
			continue;
		}
		for (int c = 0; c < pr->n; c++) {
			int i = pr->first + c; double x = GRID_X + 11 + c * CELL_PW, y = ry + 6; cairo_surface_t *t = wps[i].thumb; if (!t) continue;
			double tw = cairo_image_surface_get_width(t), th = cairo_image_surface_get_height(t), sc = fmin(88.0 / tw, 66.0 / th), dw = tw * sc, dh = th * sc, dx = x + (92 - dw) / 2, dy = y + (72 - dh) / 2 + 2;
			if (i == selected || hover == 300 + i) { rounded(cr, dx - 9, dy - 15, 110, 90, 2); if (i == selected) cairo_set_source_rgb(cr, 0.91, 0.91, 0.91); else cairo_set_source_rgb(cr, 0.95, 0.96, 0.98); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.84, 0.85, 0.88); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
			cairo_rectangle(cr, dx - 1.5, dy - 1.5, dw + 3, dh + 3); cairo_set_source_rgba(cr, 0, 0, 0, 0.18); cairo_fill(cr);          /* a soft shadow */
			cairo_rectangle(cr, dx - 4.5, dy - 4.5, dw + 8, dh + 8); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.72, 0.74, 0.78); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			cairo_save(cr); cairo_translate(cr, dx, dy); cairo_scale(cr, sc, sc); cairo_set_source_surface(cr, t, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr);
		}
	}
	cairo_restore(cr);
	{ double room = GRID_H - 32, th = list_h > GRID_H ? fmax(room * GRID_H / list_h, 22) : 0, range = room - th;
	  ui_scrollbar_v(cr, GRID_X + GRID_W - 18, GRID_Y, GRID_H, list_h > GRID_H ? range * scroll_px / (list_h - GRID_H) : 0, th, false); }
	text(cr, "How should the picture or video be positioned?", GRID_X, GRID_Y + GRID_H + 13, 400, 0x000000);
	for (int i = 0; i < 5; i++) {
		double x = GRID_X + 6 + i * 113, y = GRID_Y + GRID_H + 62;
		radio(cr, x, y, pos_mode == i);
		{ char ip[700]; snprintf(ip, sizeof ip, "%s/personalize/pos%d.png", ui_assets_dir(), i); static cairo_surface_t *posimg[5]; static bool posload[5]; if (!posload[i]) { posload[i] = true; posimg[i] = cairo_image_surface_create_from_png(ip); if (cairo_surface_status(posimg[i]) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(posimg[i]); posimg[i] = NULL; } } cairo_surface_t *pi = posimg[i];            /* the real previews, cut from the VM */
		  if (pi) { cairo_set_source_surface(cr, pi, x + 16, y - 27); cairo_paint(cr); } }
	}
	{ double hh = H - 44 - TOP_H; ui_scrollbar_v(cr, W - 17, TOP_H, hh, 0, hh - 32 - 3, false); }                  /* the page's own scroll bar (it scrolls a little in the real one) */
	/* OK / Cancel strip */
	cairo_rectangle(cr, 0, H - 44, W, 44);
	ui_set_face(cr); cairo_fill(cr);
	cairo_rectangle(cr, 0, H - 44, W, 1);
	cairo_set_source_rgb(cr, 0.84, 0.84, 0.84); cairo_fill(cr);
	button(cr, W - 169, H - 34, 73, 23, "OK", hover == 201, true);
	button(cr, W - 89, H - 34, 73, 23, "Cancel", hover == 202, false);
	if (loc_open) {                                                         /* the Location list, as the real combo opens it */
		static const char *it[8] = { "Windows Wallpapers", "Videos", "Sample Videos", "Public Videos", "Pictures", "Sample Pictures", "Public Pictures", "Solid Colors" };
		double bx2 = GRID_X + 57, by2 = TOP_H + 92 + 22;
		cairo_rectangle(cr, bx2 + .5, by2 + .5, 247, 8 * 17 + 1); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.35, 0.4, 0.5); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		for (int k = 0; k < 8; k++) { bool hv = hover == 700 + k; if (hv) { cairo_rectangle(cr, bx2 + 1, by2 + 1 + k * 17, 246, 17); cairo_set_source_rgb(cr, 0.2, 0.45, 0.8); cairo_fill(cr); }
			ui_text(cr, PFONT, it[k], bx2 + 5, by2 + 1 + k * 17, 230, 0, hv ? 1 : 0, hv ? 1 : 0, hv ? 1 : 0, 1, false); }
	}
}

/* ---------- Window Color and Appearance ---------- */

struct preset { const char *name; uint32_t swatch; double h, s, v; };   /* swatch colours sampled from the real Vista page */
static const struct preset presets[] = {
	{ "Default", 0xd8ebff, 0.585, 0.44, 0.89 }, { "Graphite", 0x707070, 0.0, 0.0, 0.17 }, { "Blue", 0x729aec, 0.612, 0.90, 0.77 },
	{ "Teal", 0x94cfd9, 0.524, 0.71, 0.64 }, { "Red", 0xe0696b, 0.997, 0.90, 0.69 }, { "Orange", 0xffaa60, 0.078, 0.90, 0.89 },
	{ "Pink", 0xfdc0f7, 0.850, 0.58, 0.87 }, { "Frost", 0xe9f1f1, 0.500, 0.05, 0.80 },
};
static double c_h = 0.585, c_s = 0.44, c_v = 0.89, c_int = 0.4, c_wop = -1, c_refl = 0.75, c_sop = -1, c_blur = 1, c_sblur = 1, c_bar = 1;   /* window / texture / sidebar opacity (-1: follow the intensity) */
static bool c_transp = true, c_mixer;
static double wop_val(void) { return c_wop >= 0 ? c_wop : (c_transp ? 0.25 + 0.75 * c_int : 1.0); }
static double sop_val(void) { return c_sop >= 0 ? c_sop : wop_val(); }

static int c_sel = 0, c_drag = -1;                 /* the chosen preset (-1: custom), the slider being dragged */
static char old_app[600];
static char c_vstyle[700];                                         /* appearance "visual_style=": an imported visual style */
static bool had_app;

static void app_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/appearance", home ? home : ".");
}
static void app_read(void) {
	char p[600], line[128];
	c_vstyle[0] = 0;
	app_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) return;
	size_t n = fread(old_app, 1, sizeof old_app - 1, f);
	old_app[n] = 0; had_app = true;
	rewind(f);
	c_sel = -1;
	while (fgets(line, sizeof line, f)) {
		double x; int i;
		if (sscanf(line, "hue=%lf", &x) == 1) c_h = x; else if (sscanf(line, "sat=%lf", &x) == 1) c_s = x;
		else if (sscanf(line, "bri=%lf", &x) == 1) c_v = x; else if (sscanf(line, "intensity=%lf", &x) == 1) c_int = x;
		else if (sscanf(line, "transparency=%d", &i) == 1) c_transp = i;
		else if (!strncmp(line, "visual_style=", 13)) { snprintf(c_vstyle, sizeof c_vstyle, "%s", line + 13); c_vstyle[strcspn(c_vstyle, "\r\n")] = 0; }
		else if (sscanf(line, "opacity=%lf", &x) == 1) c_wop = x; else if (sscanf(line, "reflection=%lf", &x) == 1) c_refl = x; else if (sscanf(line, "sidebar_opacity=%lf", &x) == 1) c_sop = x;
		else if (sscanf(line, "blur=%lf", &x) == 1) c_blur = x; else if (sscanf(line, "sidebar_blur=%lf", &x) == 1) c_sblur = x; else if (sscanf(line, "taskbar=%lf", &x) == 1) c_bar = x;
	}
	fclose(f);
	for (unsigned k = 0; k < sizeof presets / sizeof *presets; k++)
		if (fabs(presets[k].h - c_h) < 0.002 && fabs(presets[k].s - c_s) < 0.002 && fabs(presets[k].v - c_v) < 0.002) c_sel = (int)k;
}
static int app_scheme = -1;
static int fx_w_smooth = -1, fx_w_shadows = -1, fx_w_drag = -1;        /* Effects' choices to write; -1: keep */                         /* Appearance Settings' choice, to write; -1: keep what is in the file */
/* the six glass values as the file has them now (Advanced Glass Settings, another process, may have changed them) */
static void app_reload_glass(void) {
	char p[600], line[128]; double x;
	app_path(p, sizeof p);
	FILE *f = fopen(p, "r"); if (!f) return;
	c_wop = -1; c_sop = -1;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, "opacity=%lf", &x) == 1) c_wop = x; else if (sscanf(line, "reflection=%lf", &x) == 1) c_refl = x; else if (sscanf(line, "sidebar_opacity=%lf", &x) == 1) c_sop = x;
		else if (sscanf(line, "blur=%lf", &x) == 1) c_blur = x; else if (sscanf(line, "sidebar_blur=%lf", &x) == 1) c_sblur = x; else if (sscanf(line, "taskbar=%lf", &x) == 1) c_bar = x;
	}
	fclose(f);
}
static void app_write(void) {
	char p[600], d[600];
	if (page == PAGE_COLOR) app_reload_glass();                    /* this page has no glass sliders now: keep the dialog's */
	int sch = app_scheme >= 0 ? app_scheme : ui_scheme();          /* read before the file is truncated below */
	int w_sm = fx_w_smooth >= 0 ? fx_w_smooth : ui_font_smoothing(), w_sh = fx_w_shadows >= 0 ? fx_w_shadows : ui_menu_shadows(), w_dr = fx_w_drag >= 0 ? fx_w_drag : ui_drag_contents();
	app_path(p, sizeof p);
	snprintf(d, sizeof d, "%s", p);
	*strrchr(d, '/') = 0;
	mkdir(d, 0755);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "hue=%.4f\nsat=%.4f\nbri=%.4f\nintensity=%.4f\ntransparency=%d\nscheme=%s\n", c_h, c_s, c_v, c_int, c_transp, (const char *[]){ "aero", "basic", "standard", "classic" }[sch]);
	fprintf(f, "smoothing=%d\nmenu_shadows=%d\ndrag_contents=%d\n", w_sm, w_sh, w_dr);   /* the Effects */
	if (c_vstyle[0]) fprintf(f, "visual_style=%s\n", c_vstyle);
	if (c_wop >= 0) fprintf(f, "opacity=%.4f\n", c_wop);
	fprintf(f, "reflection=%.4f\n", c_refl);
	if (c_sop >= 0) fprintf(f, "sidebar_opacity=%.4f\n", c_sop);
	fprintf(f, "blur=%.4f\nsidebar_blur=%.4f\ntaskbar=%.4f\n", c_blur, c_sblur, c_bar);
	fclose(f);
}
static void app_restore(void) {
	char p[600];
	app_path(p, sizeof p);
	double g[6]; bool keep_glass = page == PAGE_COLOR;           /* Cancel here undoes the colours, not what Advanced Glass Settings set */
	if (keep_glass) { app_reload_glass(); g[0] = c_wop; g[1] = c_refl; g[2] = c_sop; g[3] = c_blur; g[4] = c_sblur; g[5] = c_bar; }
	if (had_app) { FILE *f = fopen(p, "w"); if (f) { fputs(old_app, f); fclose(f); } } else unlink(p);
	if (keep_glass && !had_app) {                                   /* there was no file: only the glass values go back in */
		FILE *f = fopen(p, "w");
		if (f) { if (g[0] >= 0) fprintf(f, "opacity=%.4f\n", g[0]); fprintf(f, "reflection=%.4f\n", g[1]); if (g[2] >= 0) fprintf(f, "sidebar_opacity=%.4f\n", g[2]);
			fprintf(f, "blur=%.4f\nsidebar_blur=%.4f\ntaskbar=%.4f\n", g[3], g[4], g[5]); fclose(f); }
	} else if (keep_glass) {
		app_read();
		c_wop = g[0]; c_refl = g[1]; c_sop = g[2]; c_blur = g[3]; c_sblur = g[4]; c_bar = g[5];
		int pg = page; page = -1; app_write(); page = pg;          /* page -1: write these values as they are */
	}
}
static void hsv_rgb(double h, double s, double v, double *r, double *g, double *b) {
	h = (h - floor(h)) * 6;
	double f = h - (int)h, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
	switch ((int)h % 6) { case 0: *r = v; *g = t; *b = p; break; case 1: *r = q; *g = v; *b = p; break; case 2: *r = p; *g = v; *b = t; break;
	case 3: *r = p; *g = q; *b = v; break; case 4: *r = t; *g = p; *b = v; break; default: *r = v; *g = p; *b = q; }
}

/* layout (window coordinates) */
#define CX 97
#define SW_Y (TOP_H + 100)
#define SW_PITCH 72
#define TRK_X (CX + 103)
#define TRK_W 260
static double int_y(void) { return TOP_H + 262; }
static double mix_y(void) { return TOP_H + 300; }
static double slider_y(int i) { return TOP_H + 346 + i * 36; }       /* 0 hue, 1 sat, 2 bri */

#define TRK2_X 590
#define TRK2_W 170
static void slider(cairo_t *cr, double y, double val, int kind) {   /* kind 0 plain line, 1 hue, 2 sat, 3 bri, 4 plain line in the right column */
	cairo_pattern_t *g = NULL;
	double tx0 = kind == 4 ? TRK2_X : TRK_X, tw0 = kind == 4 ? TRK2_W : TRK_W;
	if (kind == 4) kind = 0;
	if (kind == 0) {
		cairo_rectangle(cr, tx0, y - 2, tw0, 4);
		cairo_set_source_rgb(cr, 0.78, 0.80, 0.82); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 0.55, 0.58, 0.62); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	} else {
		g = cairo_pattern_create_linear(tx0, 0, tx0 + tw0, 0);
		if (kind == 1) for (int i = 0; i <= 6; i++) { double r, gg, b; hsv_rgb(i / 6.0, 1, 1, &r, &gg, &b); cairo_pattern_add_color_stop_rgb(g, i / 6.0, r, gg, b); }
		else if (kind == 2) { double r, gg, b; hsv_rgb(c_h, 1, c_v, &r, &gg, &b); cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, r, gg, b); }
		else { double r, gg, b; hsv_rgb(c_h, c_s, 1, &r, &gg, &b); cairo_pattern_add_color_stop_rgb(g, 0, 0, 0, 0); cairo_pattern_add_color_stop_rgb(g, 1, r, gg, b); }
		cairo_rectangle(cr, tx0, y - 3, tw0, 7);
		cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
		cairo_set_source_rgb(cr, 0.55, 0.58, 0.62); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	double tx = tx0 + val * tw0;
	cairo_pattern_t *t = cairo_pattern_create_linear(0, y - 9, 0, y + 9);
	cairo_pattern_add_color_stop_rgb(t, 0, 0.96, 0.96, 0.96);
	cairo_pattern_add_color_stop_rgb(t, 1, 0.78, 0.80, 0.83);
	rounded(cr, tx - 5.5, y - 9.5, 11, 19, 2);
	cairo_set_source(cr, t); cairo_fill_preserve(cr); cairo_pattern_destroy(t);
	cairo_set_source_rgb(cr, 0.35, 0.38, 0.42); cairo_set_line_width(cr, 1); cairo_stroke(cr);
}

static void draw_color(cairo_t *cr) {
	cairo_rectangle(cr, 0, TOP_H, W, H - TOP_H);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	ui_text(cr, "Segoe UI 12", "Window Color and Appearance", CX, TOP_H + 18, 500, 0, 0, 0.2, 0.6, 1, false);
	para(cr, "You can change the color of windows, the Start menu, and the taskbar. Pick one of the available colors or create your own color using the color mixer.", CX, TOP_H + 46, 583, 0x000000);
	for (unsigned i = 0; i < sizeof presets / sizeof *presets; i++) {
		double x = CX + 6 + i * SW_PITCH, y = SW_Y;
		if ((int)i == c_sel || hover == 400 + (int)i) {
			ui_glass_hover(cr, x - 6, y - 4, 66, 94, 3, (int)i == c_sel ? 1 : 0);
		}
		uint32_t sw = presets[i].swatch;
		double r = ((sw >> 16) & 255) / 255.0, g = ((sw >> 8) & 255) / 255.0, b = (sw & 255) / 255.0;
		rounded(cr, x, y, 54, 54, 6);
		cairo_pattern_t *p = cairo_pattern_create_linear(0, y, 0, y + 54);
		cairo_pattern_add_color_stop_rgb(p, 0, r * 0.35 + 0.65, g * 0.35 + 0.65, b * 0.35 + 0.65);
		cairo_pattern_add_color_stop_rgb(p, 0.5, r, g, b);
		cairo_pattern_add_color_stop_rgb(p, 1, r * 0.82, g * 0.82, b * 0.82);
		cairo_set_source(cr, p); cairo_fill_preserve(cr); cairo_pattern_destroy(p);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.9); cairo_set_line_width(cr, 2); cairo_stroke(cr);
		rounded(cr, x + 0.5, y + 0.5, 53, 53, 6);
		cairo_set_source_rgba(cr, 0.4, 0.45, 0.5, 0.7); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		ui_text(cr, PFONT, presets[i].name, x - 6, y + 64, 66, 1, 0, 0, 0, 1, false);
	}
	/* Enable transparency */
	double ty = TOP_H + 196;
	cairo_rectangle(cr, CX + 0.5, ty + 1.5, 12, 12);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.12, 0.22, 0.36); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	if (c_transp) { cairo_set_source_rgb(cr, 0.17, 0.29, 0.55); cairo_set_line_width(cr, 2); cairo_move_to(cr, CX + 3, ty + 8); cairo_line_to(cr, CX + 5.5, ty + 11); cairo_line_to(cr, CX + 10, ty + 4); cairo_stroke(cr); }
	text(cr, "Enable transparency", CX + 20, ty, 300, 0x000000);
	cairo_new_path(cr); cairo_arc(cr, CX + 6, ty + 30, 7, 0, 2 * M_PI); cairo_set_source_rgb(cr, 0.22, 0.45, 0.80); cairo_fill(cr);
	ui_text(cr, ui_font_bold, "i", CX - 2, ty + 22, 16, 1, 1, 1, 1, 1, false);
	text(cr, "Enabling transparency might adversely affect the performance of this computer.", CX + 20, ty + 22, 600, 0x000000);
	text(cr, "Color intensity:", CX, int_y() - 8, 140, 0x000000);
	slider(cr, int_y(), c_int, 0);
	/* the colour mixer */
	double my = mix_y();
	cairo_new_path(cr); cairo_arc(cr, CX + 9, my + 9, 8.5, 0, 2 * M_PI);
	cairo_set_source_rgb(cr, 0.93, 0.95, 0.98); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.45, 0.50, 0.58); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 0.15, 0.2, 0.3); cairo_set_line_width(cr, 2);
	if (c_mixer) { cairo_move_to(cr, CX + 5.5, my + 11); cairo_line_to(cr, CX + 9, my + 7); cairo_line_to(cr, CX + 12.5, my + 11); }
	else { cairo_move_to(cr, CX + 5.5, my + 7); cairo_line_to(cr, CX + 9, my + 11); cairo_line_to(cr, CX + 12.5, my + 7); }
	cairo_stroke(cr);
	text(cr, c_mixer ? "Hide color mixer" : "Show color mixer", CX + 26, my + 2, 200, hover == 410 ? 0x0033cc : 0x000000);
	if (c_mixer) {
		static const char *names[] = { "Hue:", "Saturation:", "Brightness:" };
		double vals[] = { c_h, c_s, c_v };
		for (int i = 0; i < 3; i++) { text(cr, names[i], CX, slider_y(i) - 8, 130, 0x000000); slider(cr, slider_y(i), vals[i], i + 1); }
	}
	ui_text(cr, PFONT, "Open classic appearance properties for more color options", CX, c_mixer ? slider_y(2) + 40 : my + 40, 460, 0, 0.0, 0.2, 0.8, 1, false);
	ui_text(cr, PFONT, "Advanced glass and taskbar settings", CX, (c_mixer ? slider_y(2) : my) + 62, 460, 0, 0.0, 0.2, 0.8, 1, false);   /* Wayhorn's own sliders: a dialog of their own */
	cairo_rectangle(cr, 0, H - 44, W, 44);
	ui_set_face(cr); cairo_fill(cr);
	cairo_rectangle(cr, 0, H - 44, W, 1);
	cairo_set_source_rgb(cr, 0.84, 0.84, 0.84); cairo_fill(cr);
	button(cr, W - 169, H - 34, 73, 23, "OK", hover == 201, true);
	button(cr, W - 89, H - 34, 73, 23, "Cancel", hover == 202, false);
}

/* ---------- Screen Saver Settings and Theme Settings (small dialogs) ---------- */

static char s_saver[32] = "none";
static int s_wait = 10;
static bool s_logon, s_menu, s_dirty;
static char old_ss[300];
static bool had_ss;
static double s_t0;

static double mono(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static void cfgfile(const char *name, char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/%s", home ? home : ".", name);
}
static void ensure_dir(void) {
	char p[600], d[600];
	cfgfile("x", p, sizeof p);
	snprintf(d, sizeof d, "%s", p);
	*strrchr(d, '/') = 0;
	mkdir(d, 0755);
}
static void ss_read(void) {
	char p[600], line[128];
	cfgfile("screensaver", p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		int v;
		if (!strncmp(line, "saver=", 6)) { line[strcspn(line, "\r\n")] = 0; snprintf(s_saver, sizeof s_saver, "%s", line + 6); }
		else if (sscanf(line, "wait=%d", &v) == 1) s_wait = v < 1 ? 1 : v > 999 ? 999 : v;
		else if (sscanf(line, "logon=%d", &v) == 1) s_logon = v;
	}
	fclose(f);
}
static void ss_write(void) {
	char p[600];
	ensure_dir();
	cfgfile("screensaver", p, sizeof p);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "saver=%s\nwait=%d\nlogon=%d\n", s_saver, s_wait, s_logon);
	fclose(f);
	s_dirty = false;
}
static int saver_index(void) { for (int i = 0; i < n_savers; i++) if (!strcmp(savers[i].id, s_saver)) return i; return 0; }

static void goto_saver(void) {
	page = PAGE_SAVER;
	ss_read();
	s_t0 = mono();
	xdg_toplevel_set_title(G.top, "Screen Saver Settings");
}

/* drawing helpers for the dialog look */
static void dlg_button(cairo_t *cr, double x, double y, double w, const char *label, bool hot, bool def, bool enabled) {
	ui_button_frame(cr, x, y, w, 23, ui_button_state(enabled, hot, hot && pressed_btn, def));
	if (!enabled && ui_classic()) { ui_text_mn(cr, PFONT, label, x + 1, y + 5, w, 1, 1, 1, 1, 1, false); ui_text_mn(cr, PFONT, label, x, y + 4, w, 1, 0.5, 0.5, 0.5, 1, false); return; }   /* classic: embossed grey */
	{ double g = enabled ? 0.0 : 0.55; ui_text_mn(cr, PFONT, label, x, y + 4, w, 1, g, g, g, 1, false); }   /* centred, underlined letter */
}
static void draw_checkbox_sound(cairo_t *cr, double x, double y, bool on, bool hot) { ui_checkbox(cr, x, y, on, true, hot, hot && pressed_btn); }
static void dlg_tab(cairo_t *cr, const char *label) {
	if (ui_classic()) {                                                  /* measured in the VM: a raised panel, the tab joined to it */
		double tw = ui_text_width(PFONT, label) + 25, px = 7, py = 29, pw = W - 14, ph = H - 81;
		ui_set_face(cr); cairo_rectangle(cr, px, py, pw, ph); cairo_fill(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, px, py, pw - 1, 1); cairo_rectangle(cr, px, py, 1, ph - 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, px, py + ph - 1, pw, 1); cairo_rectangle(cr, px + pw - 1, py, 1, ph); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, px + 1, py + ph - 2, pw - 2, 1); cairo_rectangle(cr, px + pw - 2, py + 1, 1, ph - 2); cairo_fill(cr);
		double tx = 7, ty = 7;                                               /* the selected tab */
		ui_set_face(cr); cairo_rectangle(cr, tx, ty, tw, py - ty + 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, tx + 2, ty, tw - 4, 1); cairo_rectangle(cr, tx, ty + 2, 1, py - ty - 1); cairo_rectangle(cr, tx + 1, ty + 1, 1, 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, tx + tw - 1, ty + 2, 1, py - ty - 1); cairo_rectangle(cr, tx + tw - 2, ty + 1, 1, 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, tx + tw - 2, ty + 2, 1, py - ty - 1); cairo_fill(cr);
		text(cr, label, 19, 11, 200, 0x000000);
		return;
	}
	cairo_rectangle(cr, 7.5, 7.5, ui_text_width(PFONT, label) + 24, 22);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.54, 0.55, 0.58); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	text(cr, label, 19, 11, 200, 0x000000);
	cairo_rectangle(cr, 7.5, 29.5, W - 15, H - 82);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.54, 0.55, 0.58); cairo_stroke(cr);
	cairo_rectangle(cr, 8, 29, ui_text_width(PFONT, label) + 23, 2);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
}
static void dlg_group(cairo_t *cr, double x, double y, double w, double h, const char *title) {
	if (ui_classic()) {                                                  /* etched: a grey frame with a white one 1 px inside-right */
		cairo_set_line_width(cr, 1);
		cairo_rectangle(cr, x + 1.5, y + 8.5, w - 2, h - 9); cairo_set_source_rgb(cr, 1, 1, 1); cairo_stroke(cr);
		cairo_rectangle(cr, x + 0.5, y + 7.5, w - 2, h - 9); cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_stroke(cr);
		ui_set_face(cr); cairo_rectangle(cr, x + 8, y, ui_text_width(PFONT, title) + 8, 16); cairo_fill(cr);
		text(cr, title, x + 12, y + 1, 300, 0x000000);
		return;
	}
	rounded(cr, x + 0.5, y + 8.5, w - 1, h - 9, 3);
	cairo_set_source_rgb(cr, 0.84, 0.87, 0.90); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_rectangle(cr, x + 8, y, ui_text_width(PFONT, title) + 8, 16);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	text(cr, title, x + 12, y + 1, 300, 0x000000);
}
static void dlg_bottom(cairo_t *cr, bool apply_on) {
	dlg_button(cr, W - 249, H - 34, 73, "OK", hover == 507, true, true);
	dlg_button(cr, W - 169, H - 34, 73, "Cancel", hover == 508, false, true);
	dlg_button(cr, W - 89, H - 34, 73, "Apply", hover == 509, false, apply_on);
}
static void combo(cairo_t *cr, double x, double y, double w, const char *label, bool hot) {
	ui_combo_frame(cr, x, y, w, 23, true, hot, s_menu && hot);
	text(cr, label, x + 6, y + 4, w - 28, 0x000000);
}
static void dropdown(cairo_t *cr, double x, double y, double w, int n, const char *(*label)(int), int sel) {
	cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, n * 17 + 3);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.3, 0.3, 0.3); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	for (int i = 0; i < n; i++) {
		double yy = y + 2 + i * 17;
		bool hot = hover == 520 + i;
		if (hot || (i == sel && hover < 520)) { cairo_rectangle(cr, x + 2, yy, w - 4, 17); ui_set_highlight(cr); cairo_fill(cr); }
		text(cr, label(i), x + 6, yy + 1, w - 10, (hot || (i == sel && hover < 520)) ? 0xffffff : 0x000000);
	}
}
static const char *saver_label(int i) { return savers[i].label; }

#define SV_COMBO_Y 262
static void draw_saver(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	dlg_tab(cr, "Screen Saver");
	/* the monitor with the live preview */
	double mx = (W - 176) / 2.0, my = 52;
	rounded(cr, mx, my, 176, 146, 6);
	cairo_pattern_t *bz = cairo_pattern_create_linear(0, my, 0, my + 146);
	cairo_pattern_add_color_stop_rgb(bz, 0, 0.93, 0.94, 0.95); cairo_pattern_add_color_stop_rgb(bz, 1, 0.74, 0.76, 0.79);
	cairo_set_source(cr, bz); cairo_fill_preserve(cr); cairo_pattern_destroy(bz);
	cairo_set_source_rgb(cr, 0.45, 0.47, 0.50); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	double sx = mx + 10, sy = my + 12, sw = 154, sh = 114;
	cairo_save(cr);
	cairo_rectangle(cr, sx, sy, sw, sh); cairo_clip(cr);
	cairo_translate(cr, sx, sy);
	saver_draw(s_saver, cr, (int)sw, (int)sh, mono() - s_t0);
	cairo_restore(cr);
	cairo_rectangle(cr, sx - 0.5, sy - 0.5, sw + 1, sh + 1);
	cairo_set_source_rgb(cr, 0.25, 0.27, 0.3); cairo_stroke(cr);
	cairo_new_path(cr); cairo_arc(cr, mx + 156, my + 136, 2.8, 0, 2 * M_PI); cairo_set_source_rgb(cr, 0.55, 0.57, 0.6); cairo_stroke(cr);
	dlg_group(cr, 16, SV_COMBO_Y - 16, W - 32, 80, "Screen saver");
	combo(cr, 24, SV_COMBO_Y + 6, 199, savers[saver_index()].label, hover == 500);
	dlg_button(cr, 236, SV_COMBO_Y + 6, 82, "Settings...", false, false, false);
	dlg_button(cr, 331, SV_COMBO_Y + 6, 86, "Preview", hover == 502, false, strcmp(s_saver, "none") != 0);
	text(cr, "Wait:", 24, SV_COMBO_Y + 42, 40, 0x000000);
	rounded(cr, 62.5, SV_COMBO_Y + 38.5, 50, 22, 2);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.45, 0.5, 0.58); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	char nb[8]; snprintf(nb, sizeof nb, "%d", s_wait);
	ui_text(cr, PFONT, nb, 62, SV_COMBO_Y + 42, 32, 2, 0, 0, 0, 1, false);
	for (int u = 0; u < 2; u++) { /* the spin arrows */
		double ay = SV_COMBO_Y + 39 + u * 10.5;
		cairo_rectangle(cr, 97, ay, 14, 10); cairo_set_source_rgb(cr, hover == 503 + u ? 0.85 : 0.92, hover == 503 + u ? 0.92 : 0.93, 0.97); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.6, 0.62, 0.66); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 0.15, 0.15, 0.2);
		if (u == 0) { cairo_move_to(cr, 101, ay + 6.5); cairo_line_to(cr, 107, ay + 6.5); cairo_line_to(cr, 104, ay + 3); } else { cairo_move_to(cr, 101, ay + 3.5); cairo_line_to(cr, 107, ay + 3.5); cairo_line_to(cr, 104, ay + 7); }
		cairo_close_path(cr); cairo_fill(cr);
	}
	text(cr, "minutes", 120, SV_COMBO_Y + 42, 60, 0x000000);
	cairo_rectangle(cr, 190.5, SV_COMBO_Y + 42.5, 12, 12);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.12, 0.22, 0.36); cairo_stroke(cr);
	if (s_logon) { cairo_set_source_rgb(cr, 0.17, 0.29, 0.55); cairo_set_line_width(cr, 2); cairo_move_to(cr, 193, SV_COMBO_Y + 48); cairo_line_to(cr, 195.5, SV_COMBO_Y + 51); cairo_line_to(cr, 200, SV_COMBO_Y + 44); cairo_stroke(cr); }
	text(cr, "On resume, display logon screen", 208, SV_COMBO_Y + 42, 180, 0x000000);
	dlg_group(cr, 16, SV_COMBO_Y + 76, W - 32, 84, "Power management");
	para(cr, "Conserve energy or maximize performance by adjusting display brightness and other power settings.", 28, SV_COMBO_Y + 98, W - 60, 0x000000);
	text(cr, "Change power settings...", 28, SV_COMBO_Y + 138, 220, hover == 506 ? 0x0066cc : 0x0033cc);
	dlg_bottom(cr, s_dirty);
	if (s_menu) dropdown(cr, 24, SV_COMBO_Y + 28, 199, n_savers, saver_label, saver_index());
}

/* ---- themes: a theme is the wallpaper, the window colour and the screen saver, saved together ---- */
struct theme { char name[64]; char wp[700]; char mode[12]; double h, s, v, inten; int transp; char saver[32]; int wait, logon; char style[64]; char scheme[16], color[24]; char vstyle[700]; };
static void st_ipc(const char *msg);
static void draw_displaykeep(cairo_t *cr);
static void draw_displayadv(cairo_t *cr);
static void draw_display(cairo_t *cr);
static void goto_mouse_images(void);
static void trackbar(cairo_t *cr, double x, double y, double w, double val, int ticks, bool enabled, int id);
static void run(const char *cmd);
static void ap_load(void);
static double ap_window(cairo_t *cr, int sch, double x, double y, double w, double h, const char *title, bool active, int buttons);
static struct theme themes[40];
static int n_themes, t_sel, t_applied = -1;
static char t_msg[100];
static cairo_surface_t *t_prev;

static void theme_dir(char *out, size_t n) { cfgfile("themes", out, n); }

static void theme_capture(struct theme *t, const char *name) {   /* what is in force now */
	memset(t, 0, sizeof *t);
	snprintf(t->name, sizeof t->name, "%s", name);
	t->h = 0.585; t->s = 0.44; t->v = 0.89; t->inten = 0.4; t->transp = 1; snprintf(t->saver, sizeof t->saver, "none"); t->wait = 10;
	snprintf(t->mode, sizeof t->mode, "fill");
	char p[600], line[800];
	cfgfile("wallpaper", p, sizeof p);
	FILE *f = fopen(p, "r");
	if (f) { while (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; if (!strncmp(line, "path=", 5)) snprintf(t->wp, sizeof t->wp, "%s", line + 5); else if (!strncmp(line, "mode=", 5)) snprintf(t->mode, sizeof t->mode, "%s", line + 5); else if (!strncmp(line, "color=", 6)) snprintf(t->color, sizeof t->color, "%s", line + 6); } fclose(f); }
	snprintf(t->scheme, sizeof t->scheme, "%s", (const char *[]){ "aero", "basic", "standard", "classic" }[ui_scheme()]);
	cfgfile("appearance", p, sizeof p);
	f = fopen(p, "r");
	if (f) { while (fgets(line, sizeof line, f)) { if (!strncmp(line, "visual_style=", 13)) { snprintf(t->vstyle, sizeof t->vstyle, "%s", line + 13); t->vstyle[strcspn(t->vstyle, "\r\n")] = 0; } } rewind(f); }
	if (f) { while (fgets(line, sizeof line, f)) { double x; int i; if (sscanf(line, "hue=%lf", &x) == 1) t->h = x; else if (sscanf(line, "sat=%lf", &x) == 1) t->s = x; else if (sscanf(line, "bri=%lf", &x) == 1) t->v = x; else if (sscanf(line, "intensity=%lf", &x) == 1) t->inten = x; else if (sscanf(line, "transparency=%d", &i) == 1) t->transp = i; } fclose(f); }
	ws_active(t->style, sizeof t->style);
	cfgfile("screensaver", p, sizeof p);
	f = fopen(p, "r");
	if (f) { while (fgets(line, sizeof line, f)) { int v; line[strcspn(line, "\r\n")] = 0; if (!strncmp(line, "saver=", 6)) snprintf(t->saver, sizeof t->saver, "%s", line + 6); else if (sscanf(line, "wait=%d", &v) == 1) t->wait = v; else if (sscanf(line, "logon=%d", &v) == 1) t->logon = v; } fclose(f); }
}
static void theme_apply(const struct theme *t) {
	char p[600];
	ensure_dir();
	cfgfile("wallpaper", p, sizeof p);
	if (t->wp[0]) { FILE *f = fopen(p, "w"); if (f) { fprintf(f, "path=%s\nmode=%s\n", t->wp, t->mode); if (t->color[0]) fprintf(f, "color=%s\n", t->color); fclose(f); } } else unlink(p);
	cfgfile("appearance", p, sizeof p);
	FILE *f;
	int k_sm = ui_font_smoothing(), k_sh = ui_menu_shadows(), k_dr = ui_drag_contents();   /* read before the file is truncated */
	f = fopen(p, "w");
	if (f) { fprintf(f, "hue=%.4f\nsat=%.4f\nbri=%.4f\nintensity=%.4f\ntransparency=%d\nscheme=%s\nsmoothing=%d\nmenu_shadows=%d\ndrag_contents=%d\n", t->h, t->s, t->v, t->inten, t->transp, t->scheme[0] ? t->scheme : "aero", k_sm, k_sh, k_dr); if (t->vstyle[0]) fprintf(f, "visual_style=%s\n", t->vstyle); fclose(f); }
	if (strcmp(t->scheme[0] ? t->scheme : "aero", (const char *[]){ "aero", "basic", "standard", "classic" }[ui_scheme()])) st_ipc("shell restart");   /* the taskbar and the Start menu take the new look */
	cfgfile("screensaver", p, sizeof p);
	f = fopen(p, "w");
	if (f) { fprintf(f, "saver=%s\nwait=%d\nlogon=%d\n", t->saver, t->wait, t->logon); fclose(f); }
	{ char cur[64]; ws_active(cur, sizeof cur);                         /* the shell style that goes with the theme */
	  if (strcmp(cur, t->style)) { ws_set_active(t->style); if (ws_rebuild()) st_ipc("style reload"); } }
}
static void theme_save_file(const struct theme *t) {
	char d[600], p[700];
	theme_dir(d, sizeof d);
	ensure_dir(); mkdir(d, 0755);
	snprintf(p, sizeof p, "%s/%s.theme", d, t->name);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "wallpaper=%s\nmode=%s\nhue=%.4f\nsat=%.4f\nbri=%.4f\nintensity=%.4f\ntransparency=%d\nsaver=%s\nwait=%d\nlogon=%d\nstyle=%s\nscheme=%s\ncolor=%s\nvisual_style=%s\n", t->wp, t->mode, t->h, t->s, t->v, t->inten, t->transp, t->saver, t->wait, t->logon, t->style, t->scheme, t->color, t->vstyle);
	fclose(f);
}
static void themes_load(void) {
	n_themes = 0;
	theme_capture(&themes[n_themes++], "My Current Theme");
	struct theme *v = &themes[n_themes++];            /* the built-in default */
	memset(v, 0, sizeof *v);
	snprintf(v->name, sizeof v->name, "Windows Vista");
	v->h = 0.585; v->s = 0.44; v->v = 0.89; v->inten = 0.4; v->transp = 1; snprintf(v->saver, sizeof v->saver, "logo"); v->wait = 10; snprintf(v->mode, sizeof v->mode, "fill");
	snprintf(v->scheme, sizeof v->scheme, "aero");
	struct theme *c = &themes[n_themes++];            /* Windows Classic: the classic colour scheme on a plain steel-blue desktop */
	*c = *v; snprintf(c->name, sizeof c->name, "Windows Classic"); snprintf(c->scheme, sizeof c->scheme, "classic");
	snprintf(c->wp, sizeof c->wp, "none"); snprintf(c->color, sizeof c->color, "58,110,165"); snprintf(c->saver, sizeof c->saver, "none");
	char d[600];
	theme_dir(d, sizeof d);
	DIR *dir = opendir(d);
	struct dirent *e;
	while (dir && (e = readdir(dir)) && n_themes < 40) {
		size_t l = strlen(e->d_name);
		if (l < 7 || strcmp(e->d_name + l - 6, ".theme")) continue;
		struct theme *t = &themes[n_themes];
		theme_capture(t, "x");                         /* defaults for any missing line */
		snprintf(t->name, sizeof t->name, "%.*s", (int)(l - 6) < 63 ? (int)(l - 6) : 63, e->d_name);
		char p[800], line[800];
		snprintf(p, sizeof p, "%s/%s", d, e->d_name);
		FILE *f = fopen(p, "r");
		if (!f) continue;
		t->wp[0] = 0; t->style[0] = 0;
		while (fgets(line, sizeof line, f)) {
			double x; int i;
			line[strcspn(line, "\r\n")] = 0;
			if (!strncmp(line, "wallpaper=", 10)) snprintf(t->wp, sizeof t->wp, "%s", line + 10);
			else if (!strncmp(line, "mode=", 5)) snprintf(t->mode, sizeof t->mode, "%s", line + 5);
			else if (sscanf(line, "hue=%lf", &x) == 1) t->h = x; else if (sscanf(line, "sat=%lf", &x) == 1) t->s = x; else if (sscanf(line, "bri=%lf", &x) == 1) t->v = x;
			else if (sscanf(line, "intensity=%lf", &x) == 1) t->inten = x; else if (sscanf(line, "transparency=%d", &i) == 1) t->transp = i;
			else if (!strncmp(line, "saver=", 6)) snprintf(t->saver, sizeof t->saver, "%s", line + 6);
			else if (!strncmp(line, "style=", 6)) snprintf(t->style, sizeof t->style, "%s", line + 6);
			else if (!strncmp(line, "scheme=", 7)) snprintf(t->scheme, sizeof t->scheme, "%s", line + 7);
			else if (!strncmp(line, "color=", 6)) snprintf(t->color, sizeof t->color, "%s", line + 6);
			else if (!strncmp(line, "visual_style=", 13)) snprintf(t->vstyle, sizeof t->vstyle, "%s", line + 13);
			else if (sscanf(line, "wait=%d", &i) == 1) t->wait = i; else if (sscanf(line, "logon=%d", &i) == 1) t->logon = i;
		}
		fclose(f);
		n_themes++;
	}
	if (dir) closedir(dir);
}
static void theme_preview_load(void) {
	if (t_prev) { cairo_surface_destroy(t_prev); t_prev = NULL; }
	const struct theme *t = &themes[t_sel];
	char path[800];
	if (t->wp[0]) snprintf(path, sizeof path, "%s", t->wp); else snprintf(path, sizeof path, "%s/wallpaper.png", ui_assets_dir());
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(path, 300, 190, FALSE, NULL);
	if (!pb) return;
	int pw = gdk_pixbuf_get_width(pb), ph = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	t_prev = cairo_image_surface_create(CAIRO_FORMAT_RGB24, pw, ph);
	uint32_t *dst = (uint32_t *)cairo_image_surface_get_data(t_prev);
	int ds = cairo_image_surface_get_stride(t_prev) / 4;
	const guchar *src = gdk_pixbuf_get_pixels(pb);
	for (int y = 0; y < ph; y++) for (int x = 0; x < pw; x++) { const guchar *q = src + (size_t)y * rs + (size_t)x * n; dst[y * ds + x] = 0xff000000u | q[0] << 16 | q[1] << 8 | q[2]; }
	cairo_surface_mark_dirty(t_prev);
	g_object_unref(pb);
}
static void goto_theme(void) {
	page = PAGE_THEME;
	themes_load();
	t_sel = 0;
	theme_preview_load();
	xdg_toplevel_set_title(G.top, "Theme Settings");
}
static const char *theme_label(int i) { return themes[i].name; }

static void draw_theme(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	dlg_tab(cr, "Themes");
	para(cr, "A theme is a background plus a set of sounds, icons, and other elements to help you personalize your computer with one click.", 21, 32, W - 44, 0x000000);
	ui_text_mn(cr, PFONT, "&Theme:", 21, 74, 80, 0, 0, 0, 0, 1, false);
	combo(cr, 21, 90, 191, themes[t_sel].name, hover == 600);
	dlg_button(cr, 219, 90, 74, "Save As...", hover == 601, false, true);
	dlg_button(cr, 302, 90, 72, "Delete", hover == 602, false, t_sel >= 3);
	text(cr, "Sample:", 21, 121, 80, 0x000000);
	/* the preview: the theme's wallpaper with a window in its colour and the Recycle Bin */
	double px0 = 24, py0 = 142, pw = 367, ph = 220;
	cairo_rectangle(cr, px0 - 1, py0 - 1, pw + 2, ph + 2); cairo_set_source_rgb(cr, 0.3, 0.3, 0.33); cairo_fill(cr);
	if (!t_prev && !strcmp(themes[t_sel].wp, "none")) {             /* a colour only */
		int r, g, b; if (sscanf(themes[t_sel].color, "%d,%d,%d", &r, &g, &b) == 3) { cairo_set_source_rgb(cr, r / 255.0, g / 255.0, b / 255.0); cairo_rectangle(cr, px0, py0, pw, ph); cairo_fill(cr); }
	}
	if (t_prev) {
		cairo_save(cr); cairo_rectangle(cr, px0, py0, pw, ph); cairo_clip(cr);
		double iw = cairo_image_surface_get_width(t_prev), ih = cairo_image_surface_get_height(t_prev), sc = fmax(pw / iw, ph / ih);
		cairo_translate(cr, px0 + (pw - iw * sc) / 2, py0 + (ph - ih * sc) / 2); cairo_scale(cr, sc, sc);
		cairo_set_source_surface(cr, t_prev, 0, 0); cairo_paint(cr); cairo_restore(cr);
	}
	const struct theme *t = &themes[t_sel];
	double r, g, b; hsv_rgb(t->h, t->s, t->v, &r, &g, &b);
	double a = t->transp ? 0.35 + 0.65 * t->inten : 1;
	double wx = px0 + 33, wy = py0 + 31, ww = 217, wh = 126;
	int ts = !strcmp(t->scheme, "basic") ? 1 : !strcmp(t->scheme, "standard") ? 2 : !strcmp(t->scheme, "classic") ? 3 : 0;
	if (ts) {                                                                   /* Basic / Classic: the same window as Appearance Settings draws */
		ap_load();
		double cy = ap_window(cr, ts, wx, wy, ww, wh, "Active Window", true, 3), bd = ts >= 2 ? 4 : 6;
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, wx + bd, cy, ww - 2 * bd, wy + wh - bd - cy); cairo_fill(cr);
		if (ts >= 2) ui_classic_edge(cr, wx + bd, cy + 1, ww - 2 * bd, wy + wh - bd - cy - 1, 1, false);
		ui_text(cr, ts >= 2 ? ui_font_bold : PFONT, "Window Text", wx + bd + 4, cy + 4, 120, 0, 0, 0, 0, 1, false);
	} else {
	rounded(cr, wx, wy, ww, wh, 4);                                             /* the window frame in the theme colour */
	cairo_set_source_rgba(cr, r, g, b, a); cairo_fill(cr);
	cairo_set_source_rgba(cr, 0.1, 0.2, 0.35, 0.8); cairo_set_line_width(cr, 1); rounded(cr, wx + 0.5, wy + 0.5, ww - 1, wh - 1, 4); cairo_stroke(cr);
	cairo_rectangle(cr, wx + 5, wy + 24, ww - 10, wh - 29); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	text(cr, "Active Window", wx + 8, wy + 4, 120, 0x000000);
	static const double bxo[3] = { 116, 140, 163 };
	for (int i = 0; i < 3; i++) {                                               /* minimise, maximise, close */
		rounded(cr, wx + bxo[i], wy + 3, i == 2 ? 28 : 22, 15, 3);
		if (i == 2) cairo_set_source_rgb(cr, 0.78, 0.25, 0.20); else cairo_set_source_rgba(cr, 1, 1, 1, 0.55);
		cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 0.1, 0.2, 0.35, 0.7); cairo_stroke(cr);
	}
	text(cr, "Window Text", wx + 6, wy + 25, 120, 0x000000);
	cairo_rectangle(cr, wx + ww - 22, wy + 24, 17, wh - 29); cairo_set_source_rgb(cr, 0.93, 0.93, 0.93); cairo_fill(cr);   /* the scroll bar */
	cairo_rectangle(cr, wx + ww - 20, wy + 38, 13, 16); cairo_set_source_rgb(cr, 0.8, 0.84, 0.9); cairo_fill(cr);
	}
	{ char ip[700]; snprintf(ip, sizeof ip, "%s/icons/recycle-bin.png", ui_assets_dir()); cairo_surface_t *ic = ui_icon(ip, 32);
	  if (ic) { cairo_set_source_surface(cr, ic, px0 + pw - 50, py0 + ph - 48); cairo_paint(cr); } }
	if (t_msg[0]) text(cr, t_msg, 20, H - 70, W - 40, 0x707070);
	dlg_bottom(cr, true);
	if (s_menu) dropdown(cr, 21, 112, 191, n_themes, theme_label, t_sel);
}



/* ---------- Appearance Settings (Window Color and Appearance > "Open classic appearance properties"): the colour scheme list
 * and its preview, as Vista's (measured in the VM). The scheme is ~/.config/wayhorn/appearance "scheme=": the compositor redraws
 * the window frames, and the taskbar and Start menu restart in the new look. ---------- */
static const char *ap_names[4] = { "Windows Aero", "Windows Vista Basic", "Windows Standard", "Windows Classic" };
static int ap_sel, ap_cur;
static cairo_surface_t *ap_img[7];
static char ap_style_name[8][64], ap_style_dir[8][700]; static int ap_nstyles;   /* visual styles imported with tools/msstyles-import.py */
static char ap_img_dir[700] = "-";                                  /* whose pictures ap_img holds */
static void ap_load_from(const char *dir) {                          /* "" = the built-in Basic art */
	if (!strcmp(dir, ap_img_dir)) return;
	snprintf(ap_img_dir, sizeof ap_img_dir, "%s", dir);
	static const char *n[7] = { "caption", "frame_left", "frame_right", "frame_bottom", "btn_min", "btn_max", "btn_close" };
	for (int i = 0; i < 7; i++) {
		if (ap_img[i]) cairo_surface_destroy(ap_img[i]);
		ap_img[i] = NULL;
		char p[900];
		if (dir[0]) snprintf(p, sizeof p, "%s/basic/%s.png", dir, n[i]); else snprintf(p, sizeof p, "%s/basic/%s.png", ui_assets_dir(), n[i]);
		if (dir[0] && access(p, R_OK) != 0) snprintf(p, sizeof p, "%s/basic/%s.png", ui_assets_dir(), n[i]);
		cairo_surface_t *s = cairo_image_surface_create_from_png(p); if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) ap_img[i] = s; else cairo_surface_destroy(s);
	}
}
static void ap_load(void) { ap_load_from(""); }
static void ap_styles_scan(void) {
	ap_nstyles = 0;
	const char *xd = getenv("XDG_DATA_HOME"), *home = getenv("HOME"); char d[600];
	if (xd && *xd) snprintf(d, sizeof d, "%s/wayhorn/styles", xd); else snprintf(d, sizeof d, "%s/.local/share/wayhorn/styles", home ? home : ".");
	DIR *dir = opendir(d); struct dirent *e;
	while (dir && (e = readdir(dir)) && ap_nstyles < 3) {             /* the list shows seven rows: four schemes and three styles */
		if (e->d_name[0] == '.') continue;
		char ini[900]; snprintf(ini, sizeof ini, "%s/%s/style.ini", d, e->d_name);
		if (access(ini, R_OK) != 0) continue;
		snprintf(ap_style_name[ap_nstyles], 64, "%s", e->d_name);
		snprintf(ap_style_dir[ap_nstyles], 700, "%s/%s", d, e->d_name);
		ap_nstyles++;
	}
	if (dir) closedir(dir);
}
static const char *ap_row_name(int i) { return i < 4 ? ap_names[i] : ap_style_name[i - 4]; }
static int ap_rows(void) { return 4 + ap_nstyles; }
static void goto_appear(void) {
	page = PAGE_APPEAR;
	ap_styles_scan();
	app_read();
	ap_sel = ap_cur = ui_scheme();
	if (ap_cur == UI_SCHEME_BASIC && c_vstyle[0]) for (int k = 0; k < ap_nstyles; k++) if (!strcmp(c_vstyle, ap_style_dir[k])) ap_sel = ap_cur = 4 + k;
	ap_load();
	xdg_toplevel_set_title(G.top, "Appearance Settings");
}
static void ap_nine(cairo_t *cr, cairo_surface_t *s, int nst, int st, double x, double y, double w, double h, int l, int r, int t, int b) {
	if (!s || w <= 0 || h <= 0) return;
	int iw = cairo_image_surface_get_width(s), sh = cairo_image_surface_get_height(s) / nst;
	if (t + b > h) { t = (int)(h * t / (double)(t + b)); b = (int)h - t; }
	double sx[4] = { 0, l, iw - r, iw }, sy[4] = { 0, t, sh - b, sh }, dx[4] = { x, x + l, x + w - r, x + w }, dy[4] = { y, y + t, y + h - b, y + h };
	for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) {
		double sw = sx[i + 1] - sx[i], s2 = sy[j + 1] - sy[j], dw = dx[i + 1] - dx[i], dh = dy[j + 1] - dy[j];
		if (sw <= 0 || s2 <= 0 || dw <= 0 || dh <= 0) continue;
		cairo_save(cr); cairo_rectangle(cr, dx[i], dy[j], dw, dh); cairo_clip(cr);
		cairo_translate(cr, dx[i], dy[j]); cairo_scale(cr, dw / sw, dh / s2);
		cairo_set_source_surface(cr, s, -sx[i], -(st * sh + sy[j])); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); cairo_paint(cr); cairo_restore(cr);
	}
}
/* one window of the preview in scheme `sch`: buttons is 3 (min, max, close) or 1 (close); returns the top of its client area */
static double ap_window(cairo_t *cr, int sch, double x, double y, double w, double h, const char *title, bool active, int buttons) {
	bool cls = sch >= UI_SCHEME_STANDARD;
	if (!cls) {
		int st = active ? 0 : 1;
		ap_nine(cr, ap_img[1], 2, st, x, y, 6, h, 2, 1, 91, 0); ap_nine(cr, ap_img[2], 2, st, x + w - 6, y, 6, h, 1, 2, 91, 0);
		ap_nine(cr, ap_img[3], 2, st, x, y + h - 5, w, 5, 2, 2, 0, 2); ap_nine(cr, ap_img[0], 2, st, x, y, w, 25, 28, 35, 9, 17);
		ui_text(cr, PFONT, title, x + 10, y + 5, w - 20 - buttons * 28, 0, active ? 0 : 0.45, active ? 0 : 0.47, active ? 0 : 0.5, 1, false);
		for (int i = 0; i < buttons; i++) {                               /* right to left: close, max, min */
			int k = buttons == 1 ? 2 : 2 - i; double bx = x + w - 9 - (i + 1) * 28 + 3;
			ap_nine(cr, ap_img[4 + k], 8, active ? 0 : 4, bx, y + 6, 25, 14, 2, 2, 7, 7);
			cairo_set_source_rgb(cr, k == 2 ? 1 : 0.25, k == 2 ? 1 : 0.3, k == 2 ? 1 : 0.38);   /* the glyphs, simplified */
			if (k == 0) { cairo_rectangle(cr, bx + 9, y + 15, 7, 2); cairo_fill(cr); }
			else if (k == 1) { cairo_rectangle(cr, bx + 9.5, y + 9.5, 6, 5); cairo_set_line_width(cr, 1.5); cairo_stroke(cr); }
			else { cairo_set_line_width(cr, 2); cairo_move_to(cr, bx + 9, y + 9); cairo_line_to(cr, bx + 16, y + 16); cairo_move_to(cr, bx + 16, y + 9); cairo_line_to(cr, bx + 9, y + 16); cairo_stroke(cr); }
		}
		return y + 25;
	}
	int bd = buttons == 1 ? 3 : 4;                                      /* measured: a window's border is 4 px, a message box's 3 */
	ui_classic_edge(cr, x, y, w, h, 0, true);
	double a1[3] = { 0, 0, 128 }, a2[3] = { 16, 132, 208 }, i1[3] = { 128, 128, 128 }, i2[3] = { 192, 192, 192 };
	if (sch == UI_SCHEME_STANDARD) { a1[0] = 10; a1[1] = 36; a1[2] = 106; a2[0] = 166; a2[1] = 202; a2[2] = 240; }
	const double *c1 = active ? a1 : i1, *c2 = active ? a2 : i2;
	cairo_pattern_t *g = cairo_pattern_create_linear(x + bd, 0, x + w - bd, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, c1[0] / 255, c1[1] / 255, c1[2] / 255); cairo_pattern_add_color_stop_rgb(g, 1, c2[0] / 255, c2[1] / 255, c2[2] / 255);
	cairo_set_source(cr, g); cairo_rectangle(cr, x + bd, y + bd, w - 2 * bd, 18); cairo_fill(cr); cairo_pattern_destroy(g);
	double f[3]; ui_classic_face(f);
	ui_text(cr, ui_font_bold, title, x + bd + 2, y + bd + 1, w - 80, 0, active ? 1 : f[0], active ? 1 : f[1], active ? 1 : f[2], 1, false);
	for (int i = 0; i < buttons; i++) {                                 /* close at right-22 (right-21 on a message box), max and min 16 px apart, 2 px gap */
		int k = buttons == 1 ? 2 : i;
		double bx = x + w - (buttons == 1 ? 21 : 22) - (k == 2 ? 0 : k == 1 ? 18 : 34), by = y + bd + 2;
		ui_classic_edge(cr, bx, by, 16, 14, 0, true);
		cairo_set_source_rgb(cr, 0, 0, 0);
		if (k == 0) { cairo_rectangle(cr, bx + 4, by + 9, 6, 2); cairo_fill(cr); }
		else if (k == 1) { cairo_rectangle(cr, bx + 3.5, by + 2.5, 8, 8); cairo_set_line_width(cr, 1); cairo_stroke(cr); cairo_rectangle(cr, bx + 3, by + 3, 9, 1); cairo_fill(cr); }
		else for (int kk = 0; kk < 6; kk++) { cairo_rectangle(cr, bx + 4 + kk, by + 3 + kk, 2, 1); cairo_rectangle(cr, bx + 10 - kk, by + 3 + kk, 2, 1); cairo_fill(cr); }
	}
	return y + bd + 18;
}
static void draw_appear(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	dlg_tab(cr, "Appearance");
	int sch = ap_sel >= 4 ? UI_SCHEME_BASIC : ap_sel;
	ap_load_from(ap_sel >= 4 ? ap_style_dir[ap_sel - 4] : "");
	bool cls = sch >= UI_SCHEME_STANDARD;
	double px = 26, py = 40, pw = 347, ph = 185;                          /* the preview */
	if (cls) cairo_set_source_rgb(cr, 58 / 255.0, 110 / 255.0, 165 / 255.0); else cairo_set_source_rgb(cr, 0, 0, 0);
	cairo_rectangle(cr, px, py, pw, ph); cairo_fill(cr);
	if (ui_classic()) ui_classic_field(cr, px - 2, py - 2, pw + 4, ph + 4, false);
	cairo_save(cr); cairo_rectangle(cr, px, py, pw, ph); cairo_clip(cr);
	if (cls) {                                                          /* measured in the VM's Windows Classic preview */
		double f[3]; ui_classic_face(f);
		ap_window(cr, sch, px + 16, py + 8, 305, 140, "Inactive Window", false, 3);
		double ax = px + 20, ay = py + 31, aw = 323, ah = 121;
		double cy = ap_window(cr, sch, ax, ay, aw, ah, "Active Window", true, 3);
		text(cr, "Normal", ax + 10, cy + 1, 60, 0x000000);
		text(cr, "Disabled", ax + 57, cy + 2, 70, 0xffffff); text(cr, "Disabled", ax + 56, cy + 1, 70, 0x808080);   /* embossed */
		text(cr, "Selected", ax + 110, cy + 1, 70, 0x000000);
		double cx = ax + 4, ct = cy + 19, cw = aw - 8, ch = ay + ah - 4 - ct;          /* the sunken client area */
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, cx, ct, cw, ch); cairo_fill(cr);
		ui_classic_edge(cr, cx, ct, cw, ch, 1, false);
		ui_text(cr, ui_font_bold, "Window Text", cx + 4, ct + 3, 120, 0, 0, 0, 0, 1, false);
		double sx = cx + cw - 2 - 16, st = ct + 2, sh = ch - 4;                         /* the scroll bar: face track, two raised arrows */
		cairo_set_source_rgb(cr, f[0], f[1], f[2]); cairo_rectangle(cr, sx, st, 16, sh); cairo_fill(cr);
		for (int k = 0; k < 2; k++) {
			double by = k ? st + sh - 16 : st;
			ui_classic_edge(cr, sx, by, 16, 16, 0, true);
			cairo_set_source_rgb(cr, 0, 0, 0);
			for (int r = 0; r < 4; r++) { double yy = k ? by + 6 + r : by + 9 - r; cairo_rectangle(cr, sx + 5 + r, yy, 7 - 2 * r, 1); cairo_fill(cr); }
		}
		double mx = px + 28, my0 = py + 110, mw = 207, mh = 63;
		double my = ap_window(cr, sch, mx, my0, mw, mh, "Message Box", true, 1);
		text(cr, "Message Text", mx + 6, my + 2, mw - 12, 0x000000);
		ui_classic_edge(cr, mx + 67, my0 + 33, 72, 24, 0, true);
		ui_text(cr, PFONT, "OK", mx + 67, my0 + 37, 72, 1, 0, 0, 0, 1, false);
	} else {
	ap_window(cr, sch, px + 10, py + 9, 313, 137, "Inactive Window", false, 3);
	double cy = ap_window(cr, sch, px + 21, py + 32, 319, 132, "Active Window", true, 3);
	double cx0 = px + 21 + 6, cw = 319 - 12;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, cx0, cy, cw - 17, py + 32 + 132 - 5 - cy); cairo_fill(cr);
	ui_text(cr, PFONT, "Window Text", cx0 + 3, cy + 2, 120, 0, 0, 0, 0, 1, false);
	ui_scrollbar_v(cr, cx0 + cw - 17, cy, py + 32 + 132 - 5 - cy, 10, 18, false);
	double my = ap_window(cr, sch, px + 100, py + 60, 149, 98, "Message Box", true, 1);
	double mx0 = px + 100 + 6, mw = 149 - 12, mh = py + 60 + 98 - 5 - my;
	cairo_set_source_rgb(cr, 0.94, 0.94, 0.94); cairo_rectangle(cr, mx0, my, mw, mh); cairo_fill(cr);   /* the preview shows its own scheme */
	ui_button_frame(cr, mx0 + (mw - 75) / 2, my + mh - 34, 75, 26, ui_button_state(true, false, false, true));
	ui_text(cr, PFONT, "OK", mx0 + (mw - 75) / 2, my + mh - 29, 75, 1, 0, 0, 0, 1, false);
	}
	cairo_restore(cr);
	ui_text_mn(cr, PFONT, "Color sc&heme:", 23, 256, 150, 0, 0, 0, 0, 1, false);
	if (ui_classic()) ui_classic_field(cr, 23, 271, 197, 97, true);
	else { ui_list_box(cr, 23, 271, 197, 97); }
	for (int i = 0; i < ap_rows(); i++) {
		double y = 273 + i * 13;
		if (i == ap_sel) { cairo_rectangle(cr, 25, y, 192, 13); ui_set_highlight(cr); cairo_fill(cr); }
		ui_text(cr, PFONT, ap_row_name(i), 27, y - 1, 170, 0, i == ap_sel ? 1 : 0, i == ap_sel ? 1 : 0, i == ap_sel ? 1 : 0, 1, false);
	}
	dlg_button(cr, 295, 322, 82, "&Effects...", hover == 1110, false, true);
	dlg_button(cr, 295, 351, 82, "Advance&d...", false, false, false);
	dlg_button(cr, W - 238, 394, 73, "OK", hover == 507, true, true);
	dlg_button(cr, W - 159, 394, 73, "Cancel", hover == 508, false, true);
	dlg_button(cr, W - 80, 394, 73, "Apply", hover == 509, false, ap_sel != ap_cur);
}
static int appear_hit(double x, double y) {
	if (inr(x, y, W - 238, 394, 73, 23)) return 507;
	if (inr(x, y, W - 159, 394, 73, 23)) return 508;
	if (inr(x, y, W - 80, 394, 73, 23)) return 509;
	for (int i = 0; i < ap_rows(); i++) if (inr(x, y, 25, 273 + i * 13, 192, 13)) return 1100 + i;
	if (inr(x, y, 295, 322, 82, 23)) return 1110;
	return -1;
}
static void appear_apply(void) {
	app_read();                                                         /* the colour settings stay as they are */
	app_scheme = ap_sel >= 4 ? UI_SCHEME_BASIC : ap_sel;                /* a visual style is drawn as Basic, with its own pictures */
	snprintf(c_vstyle, sizeof c_vstyle, "%s", ap_sel >= 4 ? ap_style_dir[ap_sel - 4] : "");
	app_write(); app_scheme = -1;
	ap_cur = ap_sel;
	st_ipc("shell restart");
}
static void appear_click(int h) {
	if (h >= 1100 && h < 1100 + ap_rows()) ap_sel = h - 1100;
	else if (h == 1110) run("wayhorn-personalize --page effects");
	else if (h == 507) { if (ap_sel != ap_cur) appear_apply(); G.running = false; }
	else if (h == 508) G.running = false;
	else if (h == 509 && ap_sel != ap_cur) appear_apply();
}



/* ---------- Effects (Appearance Settings > Effects...): the three settings of Vista's dialog, measured in the VM (client 402 x 141).
 * Font smoothing reaches every Wayhorn program through ui.c and GTK through gsettings; menu shadows the shell's menus;
 * "Show window contents while dragging" is stored for the compositor. ---------- */
static int ef_smooth_on, ef_type, ef_shadows, ef_drag; static bool ef_dd;
static void goto_effects(void) {
	page = PAGE_EFFECTS;
	int sm = ui_font_smoothing();
	ef_smooth_on = sm != 0; ef_type = sm == 1 ? 0 : 1; ef_shadows = ui_menu_shadows(); ef_drag = ui_drag_contents();
	xdg_toplevel_set_title(G.top, "Effects");
}
static void draw_effects(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	ui_checkbox(cr, 12, 13, ef_smooth_on, true, hover == 1200, false);
	ui_text_mn(cr, PFONT, "&Use the following method to smooth edges of screen fonts:", 26, 11, 370, 0, 0, 0, 0, 1, false);
	ui_combo_frame(cr, 29, 32, 118, 20, ef_smooth_on, hover == 1201, ef_dd);
	ui_text(cr, PFONT, ef_type ? "ClearType" : "Standard", 33, 34, 90, 0, ef_smooth_on ? 0 : 0.5, ef_smooth_on ? 0 : 0.5, ef_smooth_on ? 0 : 0.5, 1, false);
	ui_checkbox(cr, 12, 63, ef_shadows, true, hover == 1202, false);
	ui_text_mn(cr, PFONT, "Show s&hadows under menus", 26, 61, 300, 0, 0, 0, 0, 1, false);
	ui_checkbox(cr, 12, 83, ef_drag, true, hover == 1203, false);
	ui_text_mn(cr, PFONT, "Show &window contents while dragging", 26, 81, 300, 0, 0, 0, 0, 1, false);
	dlg_button(cr, 240, 110, 74, "OK", hover == 507, true, true);
	dlg_button(cr, 321, 110, 74, "Cancel", hover == 508, false, true);
	if (ef_dd) {                                                         /* the drop-down list */
		ui_list_box(cr, 29, 52, 118, 34);
		for (int i = 0; i < 2; i++) {
			bool on = hover == 1210 + i;
			if (on) { ui_set_highlight(cr); cairo_rectangle(cr, 31, 54 + i * 15, 114, 15); cairo_fill(cr); }
			ui_text(cr, PFONT, i ? "ClearType" : "Standard", 33, 53 + i * 15, 100, 0, on, on, on, 1, false);
		}
	}
}
static int effects_hit(double x, double y) {
	if (ef_dd) { for (int i = 0; i < 2; i++) if (inr(x, y, 29, 54 + i * 15, 118, 15)) return 1210 + i; return 1299; }
	if (inr(x, y, 240, 110, 74, 23)) return 507;
	if (inr(x, y, 321, 110, 74, 23)) return 508;
	if (inr(x, y, 10, 10, 360, 17)) return 1200;
	if (ef_smooth_on && inr(x, y, 29, 32, 118, 20)) return 1201;
	if (inr(x, y, 10, 60, 250, 17)) return 1202;
	if (inr(x, y, 10, 80, 250, 17)) return 1203;
	return -1;
}
static void effects_click(int h) {
	if (ef_dd) { if (h == 1210 || h == 1211) ef_type = h - 1210; ef_dd = false; return; }
	if (h == 1200) ef_smooth_on = !ef_smooth_on;
	else if (h == 1201) ef_dd = true;
	else if (h == 1202) ef_shadows = !ef_shadows;
	else if (h == 1203) ef_drag = !ef_drag;
	else if (h == 508) G.running = false;
	else if (h == 507) {
		app_read();
		fx_w_smooth = ef_smooth_on ? (ef_type ? 2 : 1) : 0; fx_w_shadows = ef_shadows; fx_w_drag = ef_drag;
		app_write();
		fx_w_smooth = fx_w_shadows = fx_w_drag = -1;
		const char *aa = !ef_smooth_on ? "none" : ef_type ? "rgba" : "grayscale";        /* GTK programs follow too */
		char c[200]; snprintf(c, sizeof c, "gsettings set org.gnome.desktop.interface font-antialiasing %s >/dev/null 2>&1", aa); run(c);
		G.running = false;
	}
}

/* ---------- Advanced Glass Settings (Window Color and Appearance > "Advanced glass and taskbar settings"): Wayhorn's own extra
 * sliders, in a dialog of their own so the Vista page keeps Vista's layout. Every move is shown at once; Cancel puts back what
 * was there when the dialog opened, OK keeps it, Restore Defaults goes back to Vista's look. ---------- */
static void slider_set(int id, double x);
#define GL_TRK_X 150
#define GL_TRK_W 226
static double gl_old[6];
static double gl_row_y(int i) { return 86 + (i % 3) * 32 + (i / 3) * 128; }      /* 0-2 Windows group, 3-5 Sidebar and taskbar */
static const int gl_ids[6] = { 434, 435, 437, 436, 438, 439 };                 /* window opacity, texture, blur; sidebar opacity, blur; taskbar */
static double gl_val(int i) { int id = gl_ids[i]; return id == 434 ? wop_val() : id == 435 ? c_refl : id == 436 ? sop_val() : id == 437 ? c_blur : id == 438 ? c_sblur : c_bar; }
static void goto_glass(void) {
	page = PAGE_GLASS;
	app_read();
	gl_old[0] = c_wop; gl_old[1] = c_refl; gl_old[2] = c_sop; gl_old[3] = c_blur; gl_old[4] = c_sblur; gl_old[5] = c_bar;
	xdg_toplevel_set_title(G.top, "Advanced Glass Settings");
}
static void gl_group(cairo_t *cr, double x, double y, double w, double h, const char *label) {   /* a Vista group box: a soft line, the label in a gap */
	double tw = ui_text_width(PFONT, label);
	cairo_set_source_rgb(cr, 0.84, 0.86, 0.88); cairo_set_line_width(cr, 1);
	cairo_move_to(cr, x + 6, y + 0.5); cairo_line_to(cr, x + 0.5 + 2, y + 0.5); cairo_arc_negative(cr, x + 3, y + 3, 2.5, -M_PI / 2, M_PI);
	cairo_line_to(cr, x + 0.5, y + h - 3); cairo_arc_negative(cr, x + 3, y + h - 3, 2.5, M_PI, M_PI / 2); cairo_line_to(cr, x + w - 3, y + h - 0.5);
	cairo_arc_negative(cr, x + w - 3, y + h - 3, 2.5, M_PI / 2, 0); cairo_line_to(cr, x + w - 0.5, y + 3); cairo_arc_negative(cr, x + w - 3, y + 3, 2.5, 0, -M_PI / 2);
	cairo_line_to(cr, x + 12 + tw + 4, y + 0.5); cairo_stroke(cr);
	ui_text(cr, PFONT, label, x + 10, y - 8, tw + 6, 0, 0.0, 0.2, 0.6, 1, false);
}
static void draw_glass(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	para(cr, "Fine-tune the glass of windows, of the Windows Sidebar and of the taskbar. Each change shows at once.", 14, 12, W - 28, 0x000000);
	gl_group(cr, 10, 58, W - 20, 112, "Windows");
	gl_group(cr, 10, 186, W - 20, 112, "Sidebar and taskbar");
	static const char *nm[6] = { "Window &opacity:", "Glass &texture:", "Window &blur:", "&Sidebar opacity:", "Sidebar b&lur:", "Tas&kbar opacity:" };
	for (int i = 0; i < 6; i++) {
		double y = gl_row_y(i), tx = GL_TRK_X + gl_val(i) * GL_TRK_W;
		ui_text_mn(cr, PFONT, nm[i], 24, y - 8, 120, 0, 0, 0, 0, 1, false);
		cairo_rectangle(cr, GL_TRK_X, y - 2, GL_TRK_W, 4);
		cairo_set_source_rgb(cr, 0.78, 0.80, 0.82); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 0.55, 0.58, 0.62); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		cairo_pattern_t *t = cairo_pattern_create_linear(0, y - 9, 0, y + 9);
		bool hot = hover == gl_ids[i] || c_drag == gl_ids[i];
		cairo_pattern_add_color_stop_rgb(t, 0, hot ? 0.90 : 0.96, hot ? 0.96 : 0.96, hot ? 1.0 : 0.96);
		cairo_pattern_add_color_stop_rgb(t, 1, hot ? 0.62 : 0.78, hot ? 0.80 : 0.80, hot ? 0.93 : 0.83);
		rounded(cr, tx - 5.5, y - 9.5, 11, 19, 2);
		cairo_set_source(cr, t); cairo_fill_preserve(cr); cairo_pattern_destroy(t);
		cairo_set_source_rgb(cr, 0.35, 0.38, 0.42); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	dlg_button(cr, 10, H - 33, 110, "&Restore Defaults", hover == 1402, false, true);
	dlg_button(cr, W - 166, H - 33, 74, "OK", hover == 1400, true, true);
	dlg_button(cr, W - 84, H - 33, 74, "Cancel", hover == 1401, false, true);
}
static int glass_hit(double x, double y) {
	if (inr(x, y, W - 166, H - 33, 74, 23)) return 1400;
	if (inr(x, y, W - 84, H - 33, 74, 23)) return 1401;
	if (inr(x, y, 10, H - 33, 110, 23)) return 1402;
	for (int i = 0; i < 6; i++) if (inr(x, y, GL_TRK_X - 8, gl_row_y(i) - 12, GL_TRK_W + 16, 24)) return gl_ids[i];
	return -1;
}
static void glass_click(int h, double px) {
	if (h >= 434 && h <= 439) { c_drag = h; slider_set(h, px); }
	else if (h == 1400) G.running = false;                                   /* OK: what is shown is already written */
	else if (h == 1401) { c_wop = gl_old[0]; c_refl = gl_old[1]; c_sop = gl_old[2]; c_blur = gl_old[3]; c_sblur = gl_old[4]; c_bar = gl_old[5]; app_write(); G.running = false; }
	else if (h == 1402) { c_wop = -1; c_refl = 0.75; c_sop = -1; c_blur = 1; c_sblur = 1; c_bar = 1; app_write(); }
}

/* ---------- Shell Style: Start orb, taskbar, window buttons, logon screen... laid over the stock art (see wstyle.h) ---------- */
static struct ws_style st_list[64];
static int st_n, st_sel;                       /* st_sel 0 = the stock Vista art, 1.. = st_list[st_sel - 1] */
static bool st_dirty;
static char st_msg[160];
static cairo_surface_t *st_prev[6];

static const struct st_elem { const char *label, *rel; bool dir; } st_elems[7] = {
	{ "Start orb", "orb.png", false }, { "Taskbar", "tasks.svg", false }, { "Start menu", "start", true }, { "Window buttons", "caption", true },
	{ "Logon and lock screen", "logon", true }, { "Tray icons", "tray", true }, { "Desktop and folder icons", "icons", true } };

static void st_base(char *out, size_t n) {
	const char *a = ui_assets_dir(); char b[800], l[800];
	snprintf(b, sizeof b, "%s/.wh-base", a);
	ssize_t r = readlink(b, l, sizeof l - 1);
	if (r > 0) { l[r] = 0; snprintf(out, n, "%s", l); } else snprintf(out, n, "%s", a);
}
static void st_file(const char *rel, char *out, size_t n) {              /* where `rel` comes from for the style being looked at */
	char c[700], p[900]; ws_config_dir(c, sizeof c);
	snprintf(p, sizeof p, "%s/style-custom/%s", c, rel); if (access(p, R_OK) == 0) { snprintf(out, n, "%s", p); return; }
	if (st_sel > 0) { snprintf(p, sizeof p, "%s/styles/%s/assets/%s", c, st_list[st_sel - 1].id, rel); if (access(p, R_OK) == 0) { snprintf(out, n, "%s", p); return; } }
	char b[800]; st_base(b, sizeof b); snprintf(out, n, "%s/%s", b, rel);
}
static cairo_surface_t *st_load(const char *path, int mw, int mh) {      /* any image, shrunk to fit, with its alpha */
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_size(path, mw, mh, NULL);
	if (!pb) return NULL;
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), nc = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	uint32_t *d = (uint32_t *)cairo_image_surface_get_data(sf); int ds = cairo_image_surface_get_stride(sf) / 4;
	const guchar *src = gdk_pixbuf_get_pixels(pb);
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		const guchar *q = src + (size_t)y * rs + (size_t)x * nc; unsigned a = nc == 4 ? q[3] : 255;
		d[y * ds + x] = a << 24 | (q[0] * a / 255) << 16 | (q[1] * a / 255) << 8 | (q[2] * a / 255);
	}
	cairo_surface_mark_dirty(sf); g_object_unref(pb);
	return sf;
}
static void st_preview_load(void) {
	for (int i = 0; i < 6; i++) if (st_prev[i]) { cairo_surface_destroy(st_prev[i]); st_prev[i] = NULL; }
	char p[1000];
	st_file("orb.png", p, sizeof p); st_prev[0] = st_load(p, 200, 200);
	st_file("caption/focused_close_normal.png", p, sizeof p); st_prev[1] = st_load(p, 80, 30);
	st_file("caption/focused_minimize_normal.png", p, sizeof p); st_prev[4] = st_load(p, 80, 30);
	st_file("caption/focused_maximize_normal.png", p, sizeof p); st_prev[5] = st_load(p, 80, 30);
	st_file("logon/bg_5031.jpg", p, sizeof p); st_prev[2] = st_load(p, 150, 92);
	st_file("icons/folder.png", p, sizeof p); st_prev[3] = st_load(p, 32, 32);
}
static void st_load_list(void) {
	char cur[64]; st_n = ws_list(st_list, 64); st_sel = 0;
	if (ws_active(cur, sizeof cur)) for (int i = 0; i < st_n; i++) if (!strcmp(st_list[i].id, cur)) st_sel = i + 1;
	st_dirty = false; st_preview_load();
}
static void goto_style(void) {
	page = PAGE_STYLE; st_msg[0] = 0; st_load_list();
	xdg_toplevel_set_title(G.top, "Shell Style");
}
static const char *st_label(int i) { return i == 0 ? "Windows Vista (stock)" : st_list[i - 1].name; }
static const char *st_origin_name(int o) { return o == 2 ? "Changed by you" : o == 1 ? "From the style" : "Stock"; }

static void draw_style(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	dlg_tab(cr, "Shell Style");
	para(cr, "A shell style replaces the Start orb, taskbar, window buttons, logon screen and icons in one click. Pick one, or change single pieces below.", 21, 36, W - 44, 0x000000);
	ui_text_mn(cr, PFONT, "&Style:", 21, 76, 80, 0, 0, 0, 0, 1, false);
	combo(cr, 21, 94, 200, st_label(st_sel), hover == 800);
	dlg_button(cr, 229, 94, 70, "Import...", hover == 801, false, true);
	dlg_button(cr, 305, 94, 70, "Export...", hover == 802, false, st_sel > 0);
	dlg_button(cr, 381, 94, 58, "Delete", hover == 803, false, st_sel > 0);
	/* a sample of the style being looked at */
	dlg_group(cr, 15, 126, W - 30, 98, "Sample");
	double bx = 28, by = 144;
	if (st_prev[0]) { int ow = cairo_image_surface_get_width(st_prev[0]), oh = cairo_image_surface_get_height(st_prev[0]); cairo_save(cr); cairo_rectangle(cr, bx + 4, by + 2, ow, oh / 3); cairo_clip(cr);
	  cairo_set_source_surface(cr, st_prev[0], bx + 4, by + 2); cairo_paint(cr); cairo_restore(cr); }
	{ double wx = bx + 110; for (int k = 4; k <= 5; k++) if (st_prev[k]) { cairo_set_source_surface(cr, st_prev[k], wx, by + 10); cairo_paint(cr); wx += cairo_image_surface_get_width(st_prev[k]); }
	  if (st_prev[1]) { cairo_set_source_surface(cr, st_prev[1], wx, by + 10); cairo_paint(cr); } }
	if (st_prev[3]) { cairo_set_source_surface(cr, st_prev[3], bx + 130, by + 38); cairo_paint(cr); }
	if (st_prev[2]) { double lx = W - 28 - 130; cairo_save(cr); cairo_rectangle(cr, lx, by, 130, 72); cairo_clip(cr); cairo_scale(cr, 130.0 / cairo_image_surface_get_width(st_prev[2]), 72.0 / cairo_image_surface_get_height(st_prev[2]));
	  cairo_set_source_surface(cr, st_prev[2], lx * cairo_image_surface_get_width(st_prev[2]) / 130.0, by * cairo_image_surface_get_height(st_prev[2]) / 72.0); cairo_paint(cr); cairo_restore(cr); }
	if (st_sel > 0 && st_list[st_sel - 1].author[0]) { char a[160]; snprintf(a, sizeof a, "by %s", st_list[st_sel - 1].author); text(cr, a, 28, 204, 200, 0x707070); }
	/* single pieces */
	dlg_group(cr, 15, 232, W - 30, 7 * 22 + 34, "Change single pieces");
	for (int i = 0; i < 7; i++) {
		double y = 254 + i * 22;
		text(cr, st_elems[i].label, 28, y + 3, 170, 0x000000);
		text(cr, st_origin_name(ws_origin(st_elems[i].rel)), 200, y + 3, 110, ws_origin(st_elems[i].rel) == 2 ? 0x003399 : 0x707070);
		dlg_button(cr, W - 28 - 70 - 68 - 6, y, 68, "Browse...", hover == 810 + i, false, true);
		dlg_button(cr, W - 28 - 70, y, 70, "Reset", hover == 830 + i, false, ws_origin(st_elems[i].rel) == 2);
	}
	dlg_button(cr, 21, 436, 190, "Save this look as a style...", hover == 840, false, true);
	dlg_button(cr, 219, 436, 150, "Undo my changes", hover == 841, false, true);
	if (st_msg[0]) text(cr, st_msg, 21, 468, W - 40, 0x707070);
	dlg_bottom(cr, st_dirty);
	if (s_menu) dropdown(cr, 21, 117, 200, st_n + 1, st_label, st_sel);
}
static int style_hit(double x, double y) {
	if (inr(x, y, W - 249, H - 34, 73, 23)) return 507;
	if (inr(x, y, W - 169, H - 34, 73, 23)) return 508;
	if (inr(x, y, W - 89, H - 34, 73, 23)) return 509;
	if (s_menu) { for (int i = 0; i <= st_n; i++) if (inr(x, y, 21, 119 + i * 17, 200, 17)) return 520 + i; return 599; }
	if (inr(x, y, 21, 94, 200, 23)) return 800;
	if (inr(x, y, 229, 94, 70, 23)) return 801;
	if (inr(x, y, 305, 94, 70, 23)) return 802;
	if (inr(x, y, 381, 94, 58, 23)) return 803;
	for (int i = 0; i < 7; i++) { double yy = 254 + i * 22; if (inr(x, yy > 0 ? y : y, W - 28 - 70 - 68 - 6, yy, 68, 23)) return 810 + i; if (inr(x, y, W - 28 - 70, yy, 70, 23)) return 830 + i; }
	if (inr(x, y, 21, 436, 190, 23)) return 840;
	if (inr(x, y, 219, 436, 150, 23)) return 841;
	return -1;
}
static void st_ipc(const char *msg) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *wd = getenv("WAYLAND_DISPLAY");
	if (!rt) return;
	int fd = socket(AF_UNIX, SOCK_DGRAM, 0); if (fd < 0) return;
	struct sockaddr_un a; memset(&a, 0, sizeof a); a.sun_family = AF_UNIX;
	snprintf(a.sun_path, sizeof a.sun_path, "%s/wayhorn-compositor.%s.sock", rt, wd ? wd : "wayland-0");
	if (sendto(fd, msg, strlen(msg), 0, (struct sockaddr *)&a, sizeof a) < 0) { }
	close(fd);
}
static bool st_zenity(const char *cmd, char *out, size_t n) {
	out[0] = 0; FILE *pp = popen(cmd, "r"); if (!pp) return false;
	if (fgets(out, (int)n, pp)) out[strcspn(out, "\r\n")] = 0;
	int rc = pclose(pp);
	return rc == 0 && out[0];
}
static void st_apply(void) {
	ws_set_active(st_sel > 0 ? st_list[st_sel - 1].id : "");
	if (ws_rebuild()) { st_ipc("style reload"); snprintf(st_msg, sizeof st_msg, "Applied. The shell restarts to show it."); }
	else snprintf(st_msg, sizeof st_msg, "Saved. Log out and in again to see it.");
	st_dirty = false; st_preview_load();
}
static void style_click(int h) {
	if (s_menu) { s_menu = false; if (h >= 520 && h <= 520 + st_n) { st_sel = h - 520; st_dirty = true; st_msg[0] = 0; st_preview_load(); } return; }
	if (h == 800) s_menu = true;
	else if (h == 801) {
		char f[900], id[96], err[200], cmd[400] = "zenity --file-selection --title='Import a shell style' --file-filter='Shell styles | *.wayhorn-style *.zip *.7z' 2>/dev/null";
		if (st_zenity(cmd, f, sizeof f)) {
			if (ws_import(f, id, sizeof id, err, sizeof err)) { st_load_list(); for (int i = 0; i < st_n; i++) if (!strcmp(st_list[i].id, id)) st_sel = i + 1; st_dirty = true; st_preview_load(); snprintf(st_msg, sizeof st_msg, "Imported \"%s\". Press Apply to use it.", id); }
			else snprintf(st_msg, sizeof st_msg, "%s", err);
		}
	}
	else if (h == 802 && st_sel > 0) {
		char f[900], cmd[500], err[200];
		snprintf(cmd, sizeof cmd, "zenity --file-selection --save --confirm-overwrite --title='Export shell style' --filename='%s.wayhorn-style' 2>/dev/null", st_list[st_sel - 1].id);
		if (st_zenity(cmd, f, sizeof f)) snprintf(st_msg, sizeof st_msg, "%s", ws_export(st_list[st_sel - 1].id, f, err, sizeof err) ? "Exported." : err);
	}
	else if (h == 803 && st_sel > 0) { ws_delete(st_list[st_sel - 1].id); st_load_list(); st_dirty = true; snprintf(st_msg, sizeof st_msg, "Style deleted."); }
	else if (h >= 810 && h < 817) {
		const struct st_elem *e = &st_elems[h - 810]; char f[900], cmd[500];
		if (e->dir) snprintf(cmd, sizeof cmd, "zenity --file-selection --directory --title='Choose the folder to use for %s' 2>/dev/null", e->label);
		else snprintf(cmd, sizeof cmd, "zenity --file-selection --title='Choose the file to use for %s' 2>/dev/null", e->label);
		if (st_zenity(cmd, f, sizeof f)) { if (ws_custom_set(e->rel, f)) { st_dirty = true; st_preview_load(); snprintf(st_msg, sizeof st_msg, "%s changed. Press Apply.", e->label); } else snprintf(st_msg, sizeof st_msg, "Could not use that."); }
	}
	else if (h >= 830 && h < 837) { ws_custom_reset(st_elems[h - 830].rel); st_dirty = true; st_preview_load(); }
	else if (h == 840) {
		char name[80] = "", id[96];
		if (st_zenity("zenity --entry --title='Save style' --text='Style name:' 2>/dev/null", name, sizeof name) && name[0]) {
			ws_save_current(name, id, sizeof id); ws_custom_clear(); ws_set_active(id); st_load_list();
			for (int i = 0; i < st_n; i++) if (!strcmp(st_list[i].id, id)) st_sel = i + 1;
			st_dirty = true; st_preview_load(); snprintf(st_msg, sizeof st_msg, "Saved as \"%s\". Press Apply.", id);
		}
	}
	else if (h == 841) { ws_custom_clear(); st_dirty = true; st_preview_load(); snprintf(st_msg, sizeof st_msg, "Your changes are undone. Press Apply."); }
	else if (h == 507) { if (st_dirty) st_apply(); G.running = false; }
	else if (h == 508) G.running = false;
	else if (h == 509 && st_dirty) st_apply();
}

static void run(const char *cmd);
static void draw_sound(cairo_t *cr);
static int sound_hit(double x, double y);
static void sound_click(int h);
static void goto_sound(void);
static int dpi_pct = 100, dpi_saved = 100;
static void dpi_save(void);
static void draw_ease(cairo_t *cr);
static int ease_hit(double x, double y);
static void ease_click(int h);
static void goto_ease(void);
static void draw_dpi(cairo_t *cr);
static void goto_dpi(void);
static void draw_icons(cairo_t *cr);
static void draw_display(cairo_t *cr);
static int small_hit(double x, double y);
static void small_click(int h);
static void goto_icons(void);
static void goto_display(void);
static void draw_mouse(cairo_t *cr);
static int mouse_hit(double x, double y);
static void mouse_click(int h);
static void goto_mouse(void);
static void draw(cairo_t *cr) {
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_paint(cr);
	if (page == PAGE_MAIN) draw_main(cr); else if (page == PAGE_WALL) draw_wall(cr); else if (page == PAGE_COLOR) draw_color(cr); else if (page == PAGE_SAVER) draw_saver(cr); else if (page == PAGE_SOUND) draw_sound(cr); else if (page == PAGE_MOUSE) draw_mouse(cr); else if (page == PAGE_ICONS) draw_icons(cr); else if (page == PAGE_DISPLAY) draw_display(cr); else if (page == PAGE_DPI) draw_dpi(cr); else if (page == PAGE_EASE) draw_ease(cr); else if (page == PAGE_STYLE) draw_style(cr); else if (page == PAGE_APPEAR) draw_appear(cr); else if (page == PAGE_EFFECTS) draw_effects(cr); else if (page == PAGE_DISPKEEP) draw_displaykeep(cr); else if (page == PAGE_DISPADV) draw_displayadv(cr); else if (page == PAGE_GLASS) draw_glass(cr); else draw_theme(cr);
	if (page <= PAGE_COLOR || page == PAGE_EASE) draw_top(cr);
	if (dd_for >= 0) dd_draw(cr);
}


/* ---------- Sound (Personalization > Sounds): Playback, Recording and Sounds tabs, laid out from the real dialog ---------- */

/* ---------- Sound > Sounds: Vista's event list (Windows, Windows Explorer), the schemes (Windows Default, No Sounds and, when
 * tools/extract-ultimate-sounds.sh has installed them, the Ultimate Extras Glass and Pearl), schemes of your own (Save As),
 * and the file of each event. ui.c plays them from the same ~/.config/wayhorn/sounds. Positions measured in a Vista VM. ---------- */
#define SND_MAX_EV 48
static const struct ui_sound_event *sev; static int n_sev;
static char sch_cur[160] = "default";        /* default, none, glass, pearl, or a saved scheme's name */
static bool sch_mod;                          /* changed event by event: "(modified)" */
static char ov[SND_MAX_EV][600]; static bool ov_set[SND_MAX_EV];
struct snd_dev { char name[200], desc[160]; bool def; };
static struct snd_dev sdev[2][12];
static int n_sdev[2], sdev_sel[2] = { -1, -1 };
static int snd_tab = 2, snd_row, snd_scroll;  /* snd_row: the selected row of the tree (0 is "Windows") */
static bool snd_startup = true, snd_dirty, snd_focus;
static int snd_dd, snd_dd_scroll;             /* the open drop-down: 0 none, 1 Sound Scheme, 2 Sounds */
#define SND_ROWS 6                            /* rows the list shows */
#define SND_ROW_H 16
#define SND_DD_ROW 13
static char dd_keys[40][160], dd_names[40][200]; static int n_dd;     /* the Sound Scheme list */
static char wav_paths[220][600]; static int n_wav;                    /* the Sounds list: [0] is (None) */
static cairo_surface_t *snd_icons, *snd_play;                         /* mmsys.cpl's tree icons (group, speaker) and the Test arrow */

static int snd_rows(void) { return n_sev + 2; }
static int row_ev(int r, int *group) {                                /* -1: the row is a group heading */
	int k = 0;
	for (int g = 0; g < 2; g++) {
		if (r == k) { if (group) *group = g; return -1; }
		k++;
		for (int i = 0; i < n_sev; i++) if (sev[i].group == g) { if (r == k) { if (group) *group = g; return i; } k++; }
	}
	return -1;
}
static bool sch_builtin(const char *k) { return !strcmp(k, "default") || !strcmp(k, "none") || !strcmp(k, "glass") || !strcmp(k, "pearl"); }
static void sch_display(const char *k, char *out, size_t n) {
	snprintf(out, n, "%s", !strcmp(k, "default") ? "Windows Default" : !strcmp(k, "none") ? "No Sounds" : !strcmp(k, "glass") ? "Ultimate Extras Glass" : !strcmp(k, "pearl") ? "Ultimate Extras Pearl" : k);
}
static void ev_file(int i, char *out, size_t n) {                     /* what the event plays with the choices on screen */
	if (ov_set[i]) { snprintf(out, n, "%s", ov[i]); return; }
	ui_sound_scheme_file(sch_cur, &sev[i], out, n);
}
static void snd_cfg(char *out, size_t n) { const char *h = getenv("HOME"); snprintf(out, n, "%s/.config/wayhorn/sounds", h ? h : "."); }
static void snd_load(void) {
	sev = ui_sound_events(&n_sev); if (n_sev > SND_MAX_EV) n_sev = SND_MAX_EV;
	memset(ov_set, 0, sizeof ov_set); sch_mod = false; snd_startup = true; snprintf(sch_cur, sizeof sch_cur, "default");
	char p[600], l[800];
	snd_cfg(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (fgets(l, sizeof l, f)) {
		l[strcspn(l, "\r\n")] = 0;
		if (!strncmp(l, "scheme=", 7)) snprintf(sch_cur, sizeof sch_cur, "%s", l + 7);
		else if (!strcmp(l, "startup=0")) snd_startup = false;
		else if (!strcmp(l, "modified=1")) sch_mod = true;
		else if (!strncmp(l, "ev.", 3)) {
			char *eq = strchr(l, '='); if (!eq) continue; *eq = 0;
			for (int i = 0; i < n_sev; i++) if (!strcmp(sev[i].key, l + 3)) { snprintf(ov[i], sizeof ov[i], "%s", eq + 1); ov_set[i] = true; }
		}
	}
	fclose(f);
}
static void snd_save(void) {
	char p[600], d[600];
	snd_cfg(p, sizeof p);
	snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "scheme=%s\nstartup=%d\nmodified=%d\n", sch_cur, snd_startup, sch_mod);
	for (int i = 0; i < n_sev; i++) if (ov_set[i]) fprintf(f, "ev.%s=%s\n", sev[i].key, ov[i]);
	fclose(f);
	snd_dirty = false;
}
static void snd_devices(int kind) {                  /* kind 0 sinks (Playback), 1 sources (Recording) */
	n_sdev[kind] = 0;
	char defn[200] = "", line[400];
	FILE *f = popen(kind ? "pactl get-default-source 2>/dev/null" : "pactl get-default-sink 2>/dev/null", "r");
	if (f) { if (fgets(defn, sizeof defn, f)) defn[strcspn(defn, "\r\n")] = 0; pclose(f); }
	f = popen(kind ? "pactl list sources 2>/dev/null" : "pactl list sinks 2>/dev/null", "r");
	if (!f) return;
	struct snd_dev *d = NULL;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		const char *t = line; while (*t == ' ' || *t == '\t') t++;
		if (!strncmp(t, "Name: ", 6)) {
			if (n_sdev[kind] >= 12) break;
			d = &sdev[kind][n_sdev[kind]++]; memset(d, 0, sizeof *d);
			snprintf(d->name, sizeof d->name, "%s", t + 6);
			d->def = !strcmp(d->name, defn);
			if (kind && strstr(d->name, ".monitor")) { n_sdev[kind]--; d = NULL; }          /* monitors are not microphones */
		} else if (d && !strncmp(t, "Description: ", 13)) snprintf(d->desc, sizeof d->desc, "%s", t + 13);
	}
	pclose(f);
	if (sdev_sel[kind] < 0 || sdev_sel[kind] >= n_sdev[kind]) { sdev_sel[kind] = -1; for (int i = 0; i < n_sdev[kind]; i++) if (sdev[kind][i].def) sdev_sel[kind] = i; }
}
static cairo_surface_t *png_asset(const char *rel) {
	char p[700]; snprintf(p, sizeof p, "%s/%s", ui_assets_dir(), rel);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
	return s;
}
static void goto_sound(void) {
	page = PAGE_SOUND; snd_tab = 2; snd_row = 0; snd_scroll = 0; snd_dd = 0;
	snd_load(); snd_devices(0); snd_devices(1);
	if (!snd_icons) snd_icons = png_asset("personalize/snd_tree.png");
	if (!snd_play) snd_play = png_asset("personalize/snd_play.png");
	xdg_toplevel_set_title(G.top, "Sound");
}

/* the drop-down lists */
static int cmp_ci(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }
static void fill_schemes(void) {
	struct { char name[200], key[160]; } it[40]; int n = 0;
	static const char *bi[4] = { "none", "glass", "pearl", "default" };
	for (int i = 0; i < 4; i++) {
		if ((!strcmp(bi[i], "glass") || !strcmp(bi[i], "pearl")) && !ui_sound_scheme_installed(bi[i])) continue;
		snprintf(it[n].key, sizeof it[n].key, "%s", bi[i]); sch_display(bi[i], it[n].name, sizeof it[n].name); n++;
	}
	char d[600]; const char *h = getenv("HOME"); snprintf(d, sizeof d, "%s/.config/wayhorn/sound-schemes", h ? h : ".");
	DIR *dir = opendir(d); struct dirent *de;
	while (dir && (de = readdir(dir)) && n < 38) {
		if (de->d_name[0] == '.' || sch_builtin(de->d_name)) continue;
		snprintf(it[n].key, sizeof it[n].key, "%s", de->d_name); snprintf(it[n].name, sizeof it[n].name, "%s", de->d_name); n++;
	}
	if (dir) closedir(dir);
	if (sch_mod) { char dn[180]; sch_display(sch_cur, dn, sizeof dn); snprintf(it[n].key, sizeof it[n].key, "@modified"); snprintf(it[n].name, sizeof it[n].name, "%s (modified)", dn); n++; }
	qsort(it, n, sizeof *it, cmp_ci);                                    /* Vista sorts them by name */
	n_dd = n;
	for (int i = 0; i < n; i++) { snprintf(dd_keys[i], sizeof dd_keys[i], "%s", it[i].key); snprintf(dd_names[i], sizeof dd_names[i], "%s", it[i].name); }
}
static int cmp_path_base(const void *a, const void *b) { const char *x = strrchr(a, '/'), *y = strrchr(b, '/'); return strcasecmp(x ? x + 1 : a, y ? y + 1 : b); }
static void fill_wavs(int ev) {                                       /* (None), the event's file when it is elsewhere, the files of win/Media */
	n_wav = 0; snprintf(wav_paths[n_wav++], sizeof wav_paths[0], "%s", "");
	char m[1100], cur[600]; ev_file(ev, cur, sizeof cur);
	int first = n_wav;
	if (ui_media_dir(m, sizeof m)) {
		DIR *dir = opendir(m); struct dirent *de;
		while (dir && (de = readdir(dir)) && n_wav < 218) {
			size_t l = strlen(de->d_name);
			if (l > 4 && !strcasecmp(de->d_name + l - 4, ".wav")) snprintf(wav_paths[n_wav++], sizeof wav_paths[0], "%s/%s", m, de->d_name);
		}
		if (dir) closedir(dir);
	}
	qsort(wav_paths[first], n_wav - first, sizeof wav_paths[0], cmp_path_base);
	bool have = !cur[0];
	for (int i = 1; i < n_wav; i++) if (!strcmp(wav_paths[i], cur)) have = true;
	if (!have && n_wav < 220) { memmove(wav_paths[2], wav_paths[1], (n_wav - 1) * sizeof wav_paths[0]); snprintf(wav_paths[1], sizeof wav_paths[1], "%s", cur); n_wav++; }
}
static const char *base_of(const char *p) { const char *b = strrchr(p, '/'); return p[0] ? (b ? b + 1 : p) : "(None)"; }

static void snd_tabs(cairo_t *cr) {
	static const char *names[3] = { "Playback", "Recording", "Sounds" };
	double x = 7;
	for (int i = 0; i < 3; i++) {
		double w = round(ui_text_width(PFONT, names[i]) + 18);
		if (i != snd_tab) {
			ui_tab_unselected(cr, x, 10, w, i != snd_tab + 1, i != snd_tab - 1);
			ctext(cr, names[i], x, 12, w, 0x000000);
		}
		x += w;
	}
	ui_tab_page(cr, 6, 27, W - 12, 359);                                  /* the page: from y 27 to 385, as Vista */
	x = 7;
	for (int i = 0; i < 3; i++) {
		double w = round(ui_text_width(PFONT, names[i]) + 18);
		if (i == snd_tab) {            /* two pixels higher than the others, the panel border breaks under it */
			ui_tab_selected(cr, x, 8, w, 27);
			ctext(cr, names[i], x, 10, w, 0x000000);
		}
		x += w;
	}
}
static double snd_tab_x(int i) { static const char *n[3] = { "Playback", "Recording", "Sounds" }; double x = 7; for (int k = 0; k < i; k++) x += round(ui_text_width(PFONT, n[k]) + 18); return x; }
static double snd_tab_w(int i) { static const char *n[3] = { "Playback", "Recording", "Sounds" }; return round(ui_text_width(PFONT, n[i]) + 18); }

static void snd_listbox(cairo_t *cr, double x, double y, double w, double h) {
	ui_list_box(cr, x, y, w, h);
}
static void sbutton(cairo_t *cr, double x, double y, double w, const char *label, bool hot, bool enabled, cairo_surface_t *icon) {   /* Vista's 21 px buttons of this page */
	ui_button_frame(cr, x, y, w, 21, ui_button_state(enabled, hot, hot && pressed_btn, false));
	double g = enabled ? 0.0 : 0.55;
	if (icon) {
		double tw = ui_text_width(PFONT, label), x0 = x + (w - tw - 18) / 2;
		cairo_set_source_surface(cr, icon, x0, y + 3); cairo_paint_with_alpha(cr, enabled ? 1 : 0.45);
		ui_text_mn(cr, PFONT, label, x0 + 18, y + 3, tw + 4, 0, g, g, g, 1, false);
	} else ui_text_mn(cr, PFONT, label, x, y + 3, w, 1, g, g, g, 1, false);
}
static void dotted(cairo_t *cr, double x0, double y0, double x1, double y1) {   /* the tree's lines: every other pixel */
	cairo_set_source_rgb(cr, 0.63, 0.63, 0.63);
	if (y0 == y1) for (double x = x0; x <= x1; x += 2) { cairo_rectangle(cr, x, y0, 1, 1); cairo_fill(cr); }
	else for (double y = y0; y <= y1; y += 2) { cairo_rectangle(cr, x0, y, 1, 1); cairo_fill(cr); }
}
static void snd_icon(cairo_t *cr, int frame, double x, double y) {
	if (!snd_icons) return;
	cairo_save(cr); cairo_rectangle(cr, x, y, 16, 16); cairo_clip(cr);
	cairo_set_source_surface(cr, snd_icons, x - frame * 16, y); cairo_paint(cr); cairo_restore(cr);
}

#define LX 25      /* the list box */
#define LY 196
#define LW 348
#define LH 98
static void draw_sound(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	snd_tabs(cr);
	if (snd_tab == 2) {
		para2(cr, "A sound theme is a set of sounds applied to events in Windows and programs.  You can select an existing scheme or save one you have modified.", 25, 39, W - 54, 0x000000, 13);
		ui_text_mn(cr, PFONT, "Sound Sc&heme:", 25, 85, 160, 0, 0, 0, 0, 1, false);
		char dn[220], d0[180]; sch_display(sch_cur, d0, sizeof d0); snprintf(dn, sizeof dn, sch_mod ? "%s (modified)" : "%s", d0);
		ui_combo_frame(cr, 25, 105, 187, 21, true, hover == 710, snd_dd == 1); text(cr, dn, 30, 107, 160, 0x000000);
		sbutton(cr, 222, 105, 72, "Sa&ve As...", hover == 711, true, NULL);
		sbutton(cr, 299, 105, 72, "&Delete", hover == 712, !sch_builtin(sch_cur), NULL);
		para2(cr, "To change sounds, click a program event in the following list and then select a sound to apply.  You can save the changes as a new sound scheme.", 25, 132, W - 54, 0x000000, 13);
		text(cr, "Program", 25, 176, 80, 0x000000);
		snd_listbox(cr, LX, LY, LW, LH);
		cairo_save(cr); cairo_rectangle(cr, LX + 1, LY + 1, LW - 19, LH - 2); cairo_clip(cr);
		int nr = snd_rows();
		for (int k = 0; k < SND_ROWS + 1; k++) {
			int r = snd_scroll + k; if (r >= nr) break;
			double y = LY + 2 + k * SND_ROW_H;
			int g; int e = row_ev(r, &g);
			const char *label = e < 0 ? ui_sound_groups[g] : sev[e].label;
			double tx = e < 0 ? LX + 26 : LX + 45, tw = ui_text_width(PFONT, label);
			if (e < 0) snd_icon(cr, 0, LX + 5, y);
			else {
				bool last = r + 1 >= nr || row_ev(r + 1, NULL) < 0;      /* the vertical line stops at a group's last event */
				dotted(cr, LX + 13, y, LX + 13, last ? y + 8 : y + SND_ROW_H - 1);
				dotted(cr, LX + 15, y + 8, LX + 23, y + 8);
				char f[600]; ev_file(e, f, sizeof f);
				if (f[0]) snd_icon(cr, 2, LX + 25, y);
			}
			if (r == snd_row) {                                          /* blue when the list has the focus, else a grey frame */
				if (snd_focus) { cairo_rectangle(cr, tx - 2, y, tw + 4, SND_ROW_H); ui_set_highlight(cr); cairo_fill(cr); }
				else { cairo_rectangle(cr, tx - 1.5, y + 0.5, tw + 3, SND_ROW_H - 1); ui_set_face(cr); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.85, 0.85, 0.85); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
			}
			text(cr, label, tx, y, LW - (tx - LX) - 20, r == snd_row && snd_focus ? 0xffffff : 0x000000);
		}
		cairo_restore(cr);
		{ double room = LH - 2 - 32, th = fmax(room * SND_ROWS / nr, 14); ui_scrollbar_v(cr, LX + LW - 18, LY + 1, LH - 2, (room - th) * snd_scroll / (double)(nr - SND_ROWS), th, false); }
		draw_checkbox_sound(cr, 27, 304, snd_startup, hover == 730);
		ui_text_mn(cr, PFONT, "&Play Windows Startup sound", 44, 303, 300, 0, 0, 0, 0, 1, false);
		int ev = row_ev(snd_row, NULL);
		ui_text_mn(cr, PFONT, "&Sounds:", 25, 329, 80, 0, ev >= 0 ? 0 : 0.55, ev >= 0 ? 0 : 0.55, ev >= 0 ? 0 : 0.55, 1, false);
		char f[600] = ""; if (ev >= 0) ev_file(ev, f, sizeof f);
		ui_combo_frame(cr, 25, 344, 187, 21, ev >= 0, ev >= 0 && hover == 731, snd_dd == 2);
		text(cr, base_of(f), 30, 346, 160, ev >= 0 ? 0x000000 : 0x8a8a8a);
		sbutton(cr, 222, 344, 72, "&Test", hover == 732, ev >= 0 && f[0], snd_play);
		sbutton(cr, 299, 344, 72, "&Browse...", hover == 733, ev >= 0, NULL);
		if (snd_dd) {                                                    /* the open list, under its box */
			double x = 25, y = snd_dd == 1 ? 126 : 365, w = 187; int n = snd_dd == 1 ? n_dd : n_wav, vis = n < 12 ? n : 12;
			if (snd_dd == 2 && y + vis * SND_DD_ROW + 2 > H) y = 344 - vis * SND_DD_ROW - 2;
			cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, vis * SND_DD_ROW + 1); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
			cairo_set_source_rgb(cr, 0.39, 0.39, 0.39); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			for (int k = 0; k < vis; k++) {
				int i = snd_dd_scroll + k; if (i >= n) break;
				double yy = y + 1 + k * SND_DD_ROW;
				bool hot = hover == 800 + k;
				const char *lab = snd_dd == 1 ? dd_names[i] : base_of(wav_paths[i]);
				if (hot) { cairo_rectangle(cr, x + 1, yy, w - 2, SND_DD_ROW); ui_set_highlight(cr); cairo_fill(cr); }
				ui_text(cr, PFONT, lab, x + 3, yy - 1, w - 8, 0, hot ? 1 : 0, hot ? 1 : 0, hot ? 1 : 0, 1, false);
			}
		}
	} else {
		int k = snd_tab;
		text(cr, k ? "Select a recording device below to modify its settings:" : "Select a playback device below to modify its settings:", 25, 39, W - 40, 0x000000);
		snd_listbox(cr, 25, 60, 348, 220);
		for (int i = 0; i < n_sdev[k]; i++) {
			double y = 62 + i * 38;
			if (y > 270) break;
			if (i == sdev_sel[k]) { cairo_rectangle(cr, 27, y, 344, 36); cairo_set_source_rgba(cr, 0.55, 0.72, 0.95, 0.35); cairo_fill(cr); }
			cairo_rectangle(cr, 34, y + 5, 26, 26); cairo_set_source_rgb(cr, 0.42, 0.46, 0.52); cairo_fill(cr);
			text(cr, sdev[k][i].desc[0] ? sdev[k][i].desc : sdev[k][i].name, 68, y + 3, 290, 0x000000);
			text(cr, sdev[k][i].def ? "Default Device" : "Ready", 68, y + 19, 290, 0x707070);
		}
		if (!n_sdev[k]) text(cr, "No audio devices were found.", 40, 76, 300, 0x707070);
		sbutton(cr, 25, 344, 100, "&Configure", false, false, NULL);
		sbutton(cr, 194, 344, 90, "&Set Default", hover == 750, sdev_sel[k] >= 0 && !sdev[k][sdev_sel[k]].def, NULL);
		sbutton(cr, 289, 344, 82, "&Properties", false, false, NULL);
	}
	dlg_button(cr, W - 238, 394, 73, "OK", hover == 507, true, true);           /* the dialog's buttons, 6 px from its bottom */
	dlg_button(cr, W - 159, 394, 73, "Cancel", hover == 508, false, true);
	dlg_button(cr, W - 80, 394, 73, "Apply", hover == 509, false, snd_dirty);
}

static int sound_hit(double x, double y) {
	if (snd_dd) {
		double dx = 25, dy = snd_dd == 1 ? 126 : 365, w = 187; int n = snd_dd == 1 ? n_dd : n_wav, vis = n < 12 ? n : 12;
		if (snd_dd == 2 && dy + vis * SND_DD_ROW + 2 > H) dy = 344 - vis * SND_DD_ROW - 2;
		if (inr(x, y, dx, dy, w, vis * SND_DD_ROW + 2)) { int k = (int)((y - dy - 1) / SND_DD_ROW); return k >= 0 && k < vis ? 800 + k : 799; }
		return 799;
	}
	if (inr(x, y, W - 238, 394, 73, 23)) return 507;
	if (inr(x, y, W - 159, 394, 73, 23)) return 508;
	if (inr(x, y, W - 80, 394, 73, 23)) return 509;
	for (int i = 0; i < 3; i++) if (inr(x, y, snd_tab_x(i), 8, snd_tab_w(i), 20)) return 700 + i;
	if (snd_tab == 2) {
		if (inr(x, y, 25, 105, 187, 21)) return 710;
		if (inr(x, y, 222, 105, 72, 21)) return 711;
		if (inr(x, y, 299, 105, 72, 21) && !sch_builtin(sch_cur)) return 712;
		if (inr(x, y, LX + 1, LY + 1, LW - 19, LH - 2)) { int k = (int)((y - LY - 2) / SND_ROW_H); if (k >= 0 && k <= SND_ROWS) return 720 + k; }
		if (inr(x, y, LX + LW - 18, LY + 1, 17, LH - 2)) return y < LY + 17 ? 728 : y > LY + LH - 18 ? 729 : 727;
		if (inr(x, y, 25, 302, 230, 16)) return 730;
		int ev = row_ev(snd_row, NULL);
		if (ev >= 0 && inr(x, y, 25, 344, 187, 21)) return 731;
		if (ev >= 0 && inr(x, y, 222, 344, 72, 21)) return 732;
		if (ev >= 0 && inr(x, y, 299, 344, 72, 21)) return 733;
	} else {
		for (int i = 0; i < 12; i++) if (inr(x, y, 27, 62 + i * 38, 344, 36)) return 740 + i;
		if (inr(x, y, 194, 344, 90, 21)) return 750;
	}
	return -1;
}

static void snd_pick_scheme(const char *key) {
	if (!strcmp(key, "@modified")) return;                               /* already the one on screen */
	snprintf(sch_cur, sizeof sch_cur, "%s", key);
	memset(ov_set, 0, sizeof ov_set); sch_mod = false; snd_dirty = true;
}
static void snd_set_event(int ev, const char *path) {
	snprintf(ov[ev], sizeof ov[ev], "%s", path); ov_set[ev] = true; sch_mod = true; snd_dirty = true;
}
static void snd_scroll_by(int d) { int mx = snd_rows() - SND_ROWS; snd_scroll += d; if (snd_scroll > mx) snd_scroll = mx; if (snd_scroll < 0) snd_scroll = 0; }
static void snd_select_row(int r) {
	if (r >= snd_rows()) r = snd_rows() - 1;
	if (r < 0) r = 0;
	snd_row = r;
	if (snd_row < snd_scroll) snd_scroll = snd_row;
	if (snd_row >= snd_scroll + SND_ROWS) snd_scroll = snd_row - SND_ROWS + 1;
}
static void snd_test(void) {
	int ev = row_ev(snd_row, NULL); char f[600];
	if (ev < 0) return;
	ev_file(ev, f, sizeof f);
	if (f[0] && fork() == 0) { setsid(); execlp("paplay", "paplay", f, (char *)NULL); _exit(127); }
}
static void snd_save_as(void) {
	FILE *pp = popen("zenity --entry --title='Save Scheme As' --text='Save this sound scheme as:' --entry-text='Windows Default (modified)' 2>/dev/null", "r");
	char name[160] = "";
	if (pp) { if (fgets(name, sizeof name, pp)) name[strcspn(name, "\r\n")] = 0; pclose(pp); }
	for (char *c = name; *c; c++) if (*c == '/') *c = '-';
	if (!name[0] || name[0] == '.' || sch_builtin(name)) return;
	char d[600], p[800]; const char *h = getenv("HOME");
	snprintf(d, sizeof d, "%s/.config/wayhorn/sound-schemes", h ? h : "."); mkdir(d, 0755);
	snprintf(p, sizeof p, "%s/%s", d, name);
	FILE *f = fopen(p, "w"); if (!f) return;
	for (int i = 0; i < n_sev; i++) { char ef[600]; ev_file(i, ef, sizeof ef); fprintf(f, "ev.%s=%s\n", sev[i].key, ef); }
	fclose(f);
	snd_pick_scheme(name);
}
static void snd_delete(void) {
	if (sch_builtin(sch_cur)) return;
	if (system("zenity --question --title='Windows' --text='Are you sure you want to delete this sound scheme?' 2>/dev/null") != 0) return;
	char p[800]; const char *h = getenv("HOME");
	snprintf(p, sizeof p, "%s/.config/wayhorn/sound-schemes/%s", h ? h : ".", sch_cur);
	unlink(p);
	snd_pick_scheme("default");
}

static void sound_click(int h) {
	if (snd_dd) {
		if (h >= 800) {
			int i = snd_dd_scroll + h - 800, ev = row_ev(snd_row, NULL);
			if (snd_dd == 1 && i < n_dd) snd_pick_scheme(dd_keys[i]);
			else if (snd_dd == 2 && i < n_wav && ev >= 0) { snd_set_event(ev, wav_paths[i]); if (wav_paths[i][0]) snd_test(); }
		}
		snd_dd = 0; return;
	}
	if (h >= 700 && h <= 702) { snd_tab = h - 700; return; }
	if (h == 710) { fill_schemes(); snd_dd = 1; snd_dd_scroll = 0; snd_focus = false; }
	else if (h == 711) snd_save_as();
	else if (h == 712) snd_delete();
	else if (h >= 720 && h <= 720 + SND_ROWS) { int r = snd_scroll + h - 720; if (r < snd_rows()) snd_select_row(r); snd_focus = true; }
	else if (h == 727 || h == 728 || h == 729) { snd_scroll_by(h == 728 ? -1 : h == 729 ? 1 : py < LY + LH / 2 ? -SND_ROWS : SND_ROWS); }
	else if (h == 730) { snd_startup = !snd_startup; snd_dirty = true; }
	else if (h == 731) { int ev = row_ev(snd_row, NULL); if (ev >= 0) { fill_wavs(ev); snd_dd = 2; snd_dd_scroll = 0; char f[600]; ev_file(ev, f, sizeof f); for (int i = 0; i < n_wav; i++) if (!strcmp(wav_paths[i], f)) snd_dd_scroll = i > 5 ? i - 5 : 0; } }
	else if (h == 732) snd_test();
	else if (h == 733) {
		int ev = row_ev(snd_row, NULL); if (ev < 0) return;
		char m[1100], cmd[1400] = "zenity --file-selection --title='Browse for New Sound' --file-filter='Wave Files (*.wav) | *.wav' 2>/dev/null";
		if (ui_media_dir(m, sizeof m)) snprintf(cmd, sizeof cmd, "zenity --file-selection --title='Browse for New Sound' --filename='%s/' --file-filter='Wave Files (*.wav) | *.wav' 2>/dev/null", m);
		FILE *pp = popen(cmd, "r");
		char path[600] = "";
		if (pp) { if (fgets(path, sizeof path, pp)) path[strcspn(path, "\r\n")] = 0; pclose(pp); }
		if (path[0]) snd_set_event(ev, path);
	}
	else if (h >= 740 && h < 752 && snd_tab < 2) { if (h - 740 < n_sdev[snd_tab]) sdev_sel[snd_tab] = h - 740; }
	else if (h == 750 && snd_tab < 2 && sdev_sel[snd_tab] >= 0) {
		char c[400];
		snprintf(c, sizeof c, "pactl set-default-%s '%s'", snd_tab ? "source" : "sink", sdev[snd_tab][sdev_sel[snd_tab]].name);
		if (system(c) == 0) snd_devices(snd_tab);
	}
	else if (h == 507) { snd_save(); G.running = false; }
	else if (h == 508) G.running = false;
	else if (h == 509 && snd_dirty) snd_save();
	else snd_focus = false;
}
/* the keyboard in the event list: arrows, Home / End */
static bool sound_key(xkb_keysym_t sym) {
	if (page != PAGE_SOUND || snd_tab != 2) return false;
	if (snd_dd) { if (sym == XKB_KEY_Escape) { snd_dd = 0; return true; } return false; }
	if (!snd_focus) return false;
	switch (sym) {
	case XKB_KEY_Up: snd_select_row(snd_row - 1); return true;
	case XKB_KEY_Down: snd_select_row(snd_row + 1); return true;
	case XKB_KEY_Page_Up: snd_select_row(snd_row - SND_ROWS); return true;
	case XKB_KEY_Page_Down: snd_select_row(snd_row + SND_ROWS); return true;
	case XKB_KEY_Home: snd_select_row(0); return true;
	case XKB_KEY_End: snd_select_row(snd_rows() - 1); return true;
	default: return false;
	}
}
static bool sound_wheel(double v) {
	if (page != PAGE_SOUND || snd_tab != 2) return false;
	if (snd_dd) { int n = snd_dd == 1 ? n_dd : n_wav, vis = n < 12 ? n : 12; snd_dd_scroll += v > 0 ? 1 : -1; if (snd_dd_scroll > n - vis) snd_dd_scroll = n - vis; if (snd_dd_scroll < 0) snd_dd_scroll = 0; return true; }
	if (inr(px, py, LX, LY, LW, LH)) { snd_scroll_by(v > 0 ? 3 : -3); return true; }
	return false;
}


/* ---------- Mouse Properties: the Pointers tab picks an installed cursor theme (drawn from the theme's real pointers),
 * Pointer Options picks the size. Apply writes ~/.config/wayhorn/cursor and tells the compositor. ---------- */

struct ptr_role { const char *label, *name, *alt; };
static const struct ptr_role roles[] = {
	{ "Normal Select", "left_ptr", "default" }, { "Help Select", "help", "question_arrow" }, { "Working In Background", "progress", "left_ptr_watch" },
	{ "Busy", "wait", "watch" }, { "Precision Select", "crosshair", "cross" }, { "Text Select", "text", "xterm" },
	{ "Handwriting", "pencil", "draft" }, { "Unavailable", "not-allowed", "crossed_circle" }, { "Vertical Resize", "ns-resize", "sb_v_double_arrow" },
	{ "Horizontal Resize", "ew-resize", "sb_h_double_arrow" }, { "Diagonal Resize 1", "nwse-resize", "bd_double_arrow" },
	{ "Diagonal Resize 2", "nesw-resize", "fd_double_arrow" }, { "Move", "move", "fleur" }, { "Alternate Select", "up_arrow", "center_ptr" },
	{ "Link Select", "pointer", "hand2" },
};
#define N_ROLE ((int)(sizeof roles / sizeof *roles))
/* ---------- Mouse Properties: Buttons, Pointers, Pointer Options, Wheel, Hardware, as Vista's main.cpl (measured in the VM).
 * Pointers lists Vista's own schemes first (tools/extract-cursor-schemes.py makes them from the DVD), then the cursor themes
 * installed on the system. The settings go to ~/.config/wayhorn/input, which the compositor reads ("input reload"), and to
 * ~/.config/wayhorn/cursor (the scheme); the double-click time also reaches GTK. ---------- */
struct cth { char id[96], name[128], dir[700]; bool vista; };
static struct cth cths[48];
static int n_cth, cth_sel, mo_tab = 1, mo_scroll, mo_role, mo_drag = -1;
static bool mo_dirty, mo_menu;
static int mo_menu_scroll;
static cairo_surface_t *role_img[48][15];                       /* per theme and role, NULL when the theme has none */
static bool role_tried[48][15];
static cairo_surface_t *mo_img[16];
enum { MI_MOUSE, MI_SPEED, MI_SNAP, MI_TRAILS, MI_HIDE, MI_LOCATE, MI_WHEELV, MI_WHEELH, MI_FOLDER, MI_FOLDER_OPEN, MI_DEVICE, MI_THUMB, MI_TRACK, MI_SPINUP, MI_SPINDOWN, MI_N };
/* the settings */
static bool mo_swap, mo_clicklock, mo_precision = true, mo_snapto, mo_trails, mo_hidetype = true, mo_locate, mo_shadow = true, mo_screen;
static double mo_dbl = 400 / 700.0, mo_speed = 0.5, mo_trail_len = 1.0;   /* sliders, 0..1 */
static int mo_lines = 3, mo_chars = 3, mo_focus_spin = -1;
static bool mo_folder_open; static long mo_folder_t;
struct mdev { char name[160], type[48], maker[96], where[96]; };
static struct mdev mdevs[8]; static int n_mdev, mdev_sel;

static void cursor_scan(const char *root) {
	DIR *d = opendir(root);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d)) && n_cth < 48) {
		if (e->d_name[0] == '.' || !strncmp(e->d_name, "wayhorn-", 8)) continue;          /* Vista's schemes are listed from the assets */
		char cd[800];
		snprintf(cd, sizeof cd, "%s/%s/cursors", root, e->d_name);
		if (access(cd, R_OK) != 0) continue;
		bool dup = false;
		for (int i = 0; i < n_cth; i++) if (!strcmp(cths[i].id, e->d_name)) dup = true;
		if (dup) continue;
		struct cth *c = &cths[n_cth++]; memset(c, 0, sizeof *c);
		snprintf(c->id, sizeof c->id, "%s", e->d_name); snprintf(c->name, sizeof c->name, "%s", e->d_name); snprintf(c->dir, sizeof c->dir, "%s/%s", root, e->d_name);
	}
	closedir(d);
}
static int cmp_cth(const void *a, const void *b) {
	const struct cth *x = a, *y = b;
	if (x->vista != y->vista) return x->vista ? -1 : 1;                 /* Vista's schemes first, (None) at the very top */
	if (x->vista && !strcmp(x->id, "wayhorn-none")) return -1;
	if (y->vista && !strcmp(y->id, "wayhorn-none")) return 1;
	return strcasecmp(x->name, y->name);
}
static void schemes_load(void) {
	n_cth = 0;
	char p[700], l[300];
	snprintf(p, sizeof p, "%s/cursors/schemes.txt", ui_assets_dir());
	FILE *f = fopen(p, "r");
	while (f && fgets(l, sizeof l, f) && n_cth < 48) {
		l[strcspn(l, "\r\n")] = 0;
		char *tab = strchr(l, '\t'); if (!tab) continue; *tab = 0;
		struct cth *c = &cths[n_cth++]; memset(c, 0, sizeof *c); c->vista = true;
		snprintf(c->id, sizeof c->id, "%s", l);
		snprintf(c->name, sizeof c->name, strcmp(l, "wayhorn-none") ? "%s (system scheme)" : "%s", tab + 1);   /* as Vista lists them */
		snprintf(c->dir, sizeof c->dir, "%s/cursors/%s", ui_assets_dir(), l);
	}
	if (f) fclose(f);
	cursor_scan("/usr/share/icons"); cursor_scan("/usr/local/share/icons");
	const char *h = getenv("HOME");
	if (h) { snprintf(p, sizeof p, "%s/.icons", h); cursor_scan(p); snprintf(p, sizeof p, "%s/.local/share/icons", h); cursor_scan(p); }
	qsort(cths, n_cth, sizeof *cths, cmp_cth);
	memset(role_tried, 0, sizeof role_tried);
}
static cairo_surface_t *cursor_image(int th, int role) {
	if (th < 0 || th >= n_cth) return NULL;
	if (role_tried[th][role]) return role_img[th][role];
	role_tried[th][role] = true;
	char p[900]; XcursorImage *im = NULL;
	for (int k = 0; k < 2 && !im; k++) { snprintf(p, sizeof p, "%s/cursors/%s", cths[th].dir, k ? roles[role].alt : roles[role].name); im = XcursorFilenameLoadImage(p, 32); }
	if (!im) return NULL;
	cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, im->width, im->height);
	unsigned char *dst = cairo_image_surface_get_data(sf);
	int st = cairo_image_surface_get_stride(sf);
	for (unsigned y = 0; y < im->height; y++) memcpy(dst + y * st, im->pixels + y * im->width, im->width * 4);
	cairo_surface_mark_dirty(sf);
	XcursorImageDestroy(im);
	return role_img[th][role] = sf;
}
static void mouse_cfg(char *out, size_t n) { const char *h = getenv("HOME"); snprintf(out, n, "%s/.config/wayhorn/cursor", h ? h : "."); }
static void input_cfg(char *out, size_t n) { const char *h = getenv("HOME"); snprintf(out, n, "%s/.config/wayhorn/input", h ? h : "."); }
static void mdev_load(void) {                                            /* Hardware: the mice and touchpads the kernel knows */
	n_mdev = 0; mdev_sel = 0;
	FILE *f = fopen("/proc/bus/input/devices", "r"); char l[400]; struct mdev cur = { "", "", "", "" }; bool mouse = false;
	while (f && fgets(l, sizeof l, f)) {
		l[strcspn(l, "\n")] = 0;
		if (!strncmp(l, "N: Name=", 8)) { char *q = l + 8; if (*q == '"') q++; q[strcspn(q, "\"")] = 0; snprintf(cur.name, sizeof cur.name, "%s", q); }
		else if (!strncmp(l, "P: Phys=", 8)) snprintf(cur.where, sizeof cur.where, "%s", strstr(l, "usb") ? "on USB" : strstr(l, "isa0060") ? "plugged into PS/2 mouse port" : strstr(l, "i2c") ? "on I2C" : strstr(l, "bluetooth") || strchr(l + 8, ':') ? "on Bluetooth" : "on the computer");
		else if (!strncmp(l, "H: Handlers=", 12)) mouse = strstr(l, "mouse") != NULL;
		else if (!l[0]) {
			if (mouse && cur.name[0] && n_mdev < 8) {
				struct mdev *d = &mdevs[n_mdev++]; *d = cur;
				snprintf(d->type, sizeof d->type, "%s", strcasestr(cur.name, "touchpad") ? "Mice and other pointing devices" : "Mice and other pointing devices");
				char mk[96]; snprintf(mk, sizeof mk, "%s", cur.name); char *sp = strchr(mk, ' '); if (sp) *sp = 0;
				snprintf(d->maker, sizeof d->maker, "%s", mk);
			}
			memset(&cur, 0, sizeof cur); mouse = false;
		}
	}
	if (f) fclose(f);
}
static void goto_mouse_rest(void);
static void goto_mouse(void) {
	page = PAGE_MOUSE;
	goto_mouse_images();
	goto_mouse_rest();
}
static void goto_mouse_images(void) {
	static const char *im[MI_N] = { "mouse_buttons", "mo_speed", "mo_snap", "mo_trails", "mo_hide", "mo_locate", "mo_wheel_v", "mo_wheel_h", "mo_folder", "mo_folder_open", "mo_device", "trk_thumb", "trk_track", "spin_up", "spin_down" };
	for (int i = 0; i < MI_N; i++) if (!mo_img[i]) { char p[700]; snprintf(p, sizeof p, "%s/personalize/%s.png", ui_assets_dir(), im[i]); cairo_surface_t *s = cairo_image_surface_create_from_png(p); if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) mo_img[i] = s; else cairo_surface_destroy(s); }
	if (mo_img[MI_MOUSE]) {                                              /* the mouse picture: cyan is the background, magenta / yellow the two buttons */
		cairo_surface_flush(mo_img[MI_MOUSE]);
		unsigned char *d = cairo_image_surface_get_data(mo_img[MI_MOUSE]); int st = cairo_image_surface_get_stride(mo_img[MI_MOUSE]);
		for (int y = 0; y < cairo_image_surface_get_height(mo_img[MI_MOUSE]); y++) for (int x = 0; x < cairo_image_surface_get_width(mo_img[MI_MOUSE]); x++) {
			uint32_t *p = (uint32_t *)(d + y * st + x * 4); uint32_t c = *p & 0xffffff;
			if (c == 0x00ffff) *p = 0;
			else if (c == 0xff00ff) *p = 0xfe000001;                     /* marked: left button (alpha 254, see draw) */
			else if (c == 0xffff00) *p = 0xfe000002;                     /* right button */
		}
		cairo_surface_mark_dirty(mo_img[MI_MOUSE]);
	}
}
static void goto_mouse_rest(void) {
	schemes_load(); mdev_load();
	char p[600], l[200], want[96] = "";
	mouse_cfg(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (f) { while (fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; if (!strncmp(l, "theme=", 6)) snprintf(want, sizeof want, "%s", l + 6); } fclose(f); }
	if (!want[0] && getenv("XCURSOR_THEME")) snprintf(want, sizeof want, "%s", getenv("XCURSOR_THEME"));
	cth_sel = -1;
	for (int i = 0; i < n_cth; i++) if (!strcmp(cths[i].id, want)) cth_sel = i;
	if (cth_sel < 0) for (int i = 0; i < n_cth; i++) if (!strcmp(cths[i].id, "wayhorn-windows-aero")) cth_sel = i;   /* Vista's own default */
	if (cth_sel < 0) cth_sel = 0;
	input_cfg(p, sizeof p);
	if ((f = fopen(p, "r"))) {
		while (fgets(l, sizeof l, f)) {
			l[strcspn(l, "\r\n")] = 0; char *eq = strchr(l, '='); if (!eq) continue; *eq = 0; const char *v = eq + 1; int iv = atoi(v); double dv = atof(v);
			if (!strcmp(l, "left_handed")) mo_swap = iv; else if (!strcmp(l, "click_lock")) mo_clicklock = iv;
			else if (!strcmp(l, "double_click")) mo_dbl = fmin(1, fmax(0, (900 - iv) / 700.0));
			else if (!strcmp(l, "accel")) mo_speed = fmin(1, fmax(0, (dv + 1) / 2)); else if (!strcmp(l, "accel_profile")) mo_precision = strcmp(v, "flat") != 0;
			else if (!strcmp(l, "snap_to")) mo_snapto = iv; else if (!strcmp(l, "trails")) mo_trails = iv; else if (!strcmp(l, "trails_length")) mo_trail_len = dv;
			else if (!strcmp(l, "hide_typing")) mo_hidetype = iv; else if (!strcmp(l, "ctrl_locate")) mo_locate = iv; else if (!strcmp(l, "pointer_shadow")) mo_shadow = iv;
			else if (!strcmp(l, "wheel_lines")) { if (iv < 0) mo_screen = true; else { mo_screen = false; mo_lines = iv; } } else if (!strcmp(l, "wheel_chars")) mo_chars = iv;
		}
		fclose(f);
	}
	xdg_toplevel_set_title(G.top, "Mouse Properties");
}
/* key=value files: change some keys, keep the others */
static void kv_update(const char *path, const char *const *keys, char vals[][64], int n) {
	char *lines[200]; int nl = 0; char l[400];
	FILE *f = fopen(path, "r");
	while (f && fgets(l, sizeof l, f) && nl < 200) {
		bool ours = false;
		for (int i = 0; i < n; i++) { size_t kl = strlen(keys[i]); if (!strncmp(l, keys[i], kl) && l[kl] == '=') ours = true; }
		if (!ours) lines[nl++] = strdup(l);
	}
	if (f) fclose(f);
	char d[700]; snprintf(d, sizeof d, "%s", path); *strrchr(d, '/') = 0; mkdir(d, 0755);
	if (!(f = fopen(path, "w"))) return;
	for (int i = 0; i < nl; i++) { fputs(lines[i], f); free(lines[i]); }
	for (int i = 0; i < n; i++) fprintf(f, "%s=%s\n", keys[i], vals[i]);
	fclose(f);
}
static void ini_set(const char *path, const char *key, const char *val) {   /* a key of [Settings] in GTK's settings.ini */
	char *lines[200]; int nl = 0; char l[400]; bool done = false, insec = false;
	FILE *f = fopen(path, "r");
	while (f && fgets(l, sizeof l, f) && nl < 198) {
		if (l[0] == '[') insec = !strncmp(l, "[Settings]", 10);
		size_t kl = strlen(key);
		if (insec && !strncmp(l, key, kl) && (l[kl] == '=' || l[kl] == ' ')) { char b[300]; snprintf(b, sizeof b, "%s=%s\n", key, val); lines[nl++] = strdup(b); done = true; continue; }
		lines[nl++] = strdup(l);
		if (!strncmp(l, "[Settings]", 10) && !done) { char b[300]; snprintf(b, sizeof b, "%s=%s\n", key, val); lines[nl++] = strdup(b); done = true; }
	}
	if (f) fclose(f);
	char d[700]; snprintf(d, sizeof d, "%s", path); *strrchr(d, '/') = 0; mkdir(d, 0755);
	if (!(f = fopen(path, "w"))) return;
	if (!done) fprintf(f, "[Settings]\n%s=%s\n", key, val);
	for (int i = 0; i < nl; i++) { fputs(lines[i], f); free(lines[i]); }
	fclose(f);
}
static int mo_dbl_ms(void) { return (int)lround(900 - mo_dbl * 700); }
static void mouse_apply(void) {
	char p[700];
	const char *h = getenv("HOME");
	struct cth *c = n_cth ? &cths[cth_sel] : NULL;
	if (c && c->vista) {                                                 /* a Vista scheme: linked where every program looks for cursors */
		char link[800], dir[700], real[PATH_MAX];
		snprintf(dir, sizeof dir, "%s/.local/share/icons", h ? h : "."); mkdir(dir, 0755);
		snprintf(link, sizeof link, "%s/%s", dir, c->id);
		if (realpath(c->dir, real)) { unlink(link); if (symlink(real, link) != 0) { } }
	}
	mouse_cfg(p, sizeof p);
	{ static const char *k[2] = { "theme", "size" }; char v[2][64]; snprintf(v[0], 64, "%s", c ? c->id : ""); snprintf(v[1], 64, "%d", c && c->vista ? 32 : 24); kv_update(p, k, v, 2); }
	input_cfg(p, sizeof p);
	static const char *k[13] = { "left_handed", "click_lock", "double_click", "accel", "accel_profile", "snap_to", "trails", "trails_length", "hide_typing", "ctrl_locate", "pointer_shadow", "wheel_lines", "wheel_chars" };
	char v[13][64];
	snprintf(v[0], 64, "%d", mo_swap); snprintf(v[1], 64, "%d", mo_clicklock); snprintf(v[2], 64, "%d", mo_dbl_ms());
	snprintf(v[3], 64, "%.2f", mo_speed * 2 - 1); snprintf(v[4], 64, "%s", mo_precision ? "adaptive" : "flat");
	snprintf(v[5], 64, "%d", mo_snapto); snprintf(v[6], 64, "%d", mo_trails); snprintf(v[7], 64, "%.2f", mo_trail_len);
	snprintf(v[8], 64, "%d", mo_hidetype); snprintf(v[9], 64, "%d", mo_locate); snprintf(v[10], 64, "%d", mo_shadow);
	snprintf(v[11], 64, "%d", mo_screen ? -1 : mo_lines); snprintf(v[12], 64, "%d", mo_chars);
	kv_update(p, k, v, 13);
	char ms[16]; snprintf(ms, sizeof ms, "%d", mo_dbl_ms());                 /* GTK programs: settings.ini and GSettings */
	snprintf(p, sizeof p, "%s/.config/gtk-3.0/settings.ini", h ? h : "."); ini_set(p, "gtk-double-click-time", ms);
	snprintf(p, sizeof p, "%s/.config/gtk-4.0/settings.ini", h ? h : "."); ini_set(p, "gtk-double-click-time", ms);
	char cmd[600];
	snprintf(cmd, sizeof cmd, "gsettings set org.gnome.desktop.peripherals.mouse double-click %s 2>/dev/null; gsettings set org.gnome.desktop.interface cursor-theme '%s' 2>/dev/null; true", ms, c ? c->id : "default");
	run(cmd);
	mo_dirty = false;
	run("python3 -c \"import os,socket;s=socket.socket(socket.AF_UNIX,socket.SOCK_DGRAM);p='%s/wayhorn-compositor.%s.sock'%(os.environ['XDG_RUNTIME_DIR'],os.environ.get('WAYLAND_DISPLAY','0'));s.sendto(b'cursor reload',p);s.sendto(b'input reload',p)\"");
}

/* ---- drawing ---- */
static void mo_icon(cairo_t *cr, int i, double x, double y) { if (mo_img[i]) { cairo_set_source_surface(cr, mo_img[i], x, y); cairo_paint(cr); } }
/* Vista's track bar: the theme's groove, ticks under it and the pointed thumb (5 states of 19 px) */
static void trackbar(cairo_t *cr, double x, double y, double w, double val, int ticks, bool enabled, int id) {
	cairo_rectangle(cr, x + 0.5, y + 8.5, w - 1, 3); cairo_set_source_rgb(cr, 0.91, 0.91, 0.92); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.69, 0.69, 0.70); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_set_source_rgb(cr, enabled ? 0.55 : 0.75, enabled ? 0.55 : 0.75, enabled ? 0.55 : 0.75);
	for (int i = 0; i < ticks; i++) { double tx = round(x + 5 + i * (w - 10) / (ticks - 1)); cairo_rectangle(cr, tx, y + 22, 1, 1); cairo_fill(cr); }
	double tx = round(x + 5 + val * (w - 10)) - 5;
	int st = !enabled ? 4 : mo_drag == id ? 2 : hover == id ? 1 : 0;
	if (mo_img[MI_THUMB]) { cairo_save(cr); cairo_rectangle(cr, tx, y + 1, 11, 19); cairo_clip(cr); cairo_set_source_surface(cr, mo_img[MI_THUMB], tx, y + 1 - st * 19); cairo_paint(cr); cairo_restore(cr); }
}
static void spinbox(cairo_t *cr, double x, double y, int v, bool enabled, int id) {   /* a number box with its up / down buttons */
	cairo_rectangle(cr, x + 0.5, y + 0.5, 74, 21); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.67, 0.68, 0.70); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	char b[16]; snprintf(b, sizeof b, "%d", v);
	double g = enabled ? 0 : 0.55;
	ui_text(cr, PFONT, b, x + 2, y + 3, 56, 1, g, g, g, 1, false);
	if (enabled && mo_focus_spin == id) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, x + 31 + ui_text_width(PFONT, b) / 2.0, y + 4, 1, 14); cairo_fill(cr); }
	for (int k = 0; k < 2; k++) {
		double by = y + 1 + k * 10;
		bool hot = enabled && hover == id + 1 + k;
		ui_button_frame(cr, x + 58, by, 16, 10, ui_button_state(enabled, hot, hot && pressed_btn, false));
		cairo_surface_t *gl = mo_img[k ? MI_SPINDOWN : MI_SPINUP];
		if (gl) { cairo_save(cr); cairo_rectangle(cr, x + 62, by + 2, 7, 6); cairo_clip(cr); cairo_set_source_surface(cr, gl, x + 62, by + 2 - (enabled ? 0 : 18)); cairo_paint(cr); cairo_restore(cr); }
	}
}
static void mo_check(cairo_t *cr, double x, double y, bool on, const char *label, int id, bool enabled) {
	ui_checkbox(cr, x, y, on, enabled, enabled && hover == id, enabled && hover == id && pressed_btn);
	double g = enabled ? 0 : 0.55;
	ui_text_mn(cr, PFONT, label, x + 17, y - 1, 300, 0, g, g, g, 1, false);
}

static const char *mo_tabs[5] = { "Buttons", "Pointers", "Pointer Options", "Wheel", "Hardware" };
static double mo_tab_w(int i) { return round(ui_text_width(PFONT, mo_tabs[i]) + 14); }
static double mo_tab_x(int i) { double x = 7; for (int k = 0; k < i; k++) x += mo_tab_w(k); return x; }
static void draw_mouse(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	for (int i = 0; i < 5; i++) if (i != mo_tab) { ui_tab_unselected(cr, mo_tab_x(i), 10, mo_tab_w(i), i != mo_tab + 1, i != mo_tab - 1); ctext(cr, mo_tabs[i], mo_tab_x(i), 12, mo_tab_w(i), 0x000000); }
	ui_tab_page(cr, 6, 27, W - 12, 359);
	{ double x = mo_tab_x(mo_tab), w = mo_tab_w(mo_tab);
	  ui_tab_selected(cr, x, 8, w, 27);
	  ctext(cr, mo_tabs[mo_tab], x, 10, w, 0x000000); }
	if (mo_tab == 0) {
		dlg_group(cr, 21, 39, 357, 114, "Button configuration");
		mo_check(cr, 32, 63, mo_swap, "&Switch primary and secondary buttons", 860, true);
		para2(cr, "Select this check box to make the button on the right the one you use for primary functions such as selecting and dragging.", 30, 84, 236, 0x000000, 13);
		cairo_rectangle(cr, 270, 50, 98, 101); ui_set_face(cr); cairo_fill(cr);
		if (mo_img[MI_MOUSE]) {                                          /* the primary button in the selection blue, the other grey */
			cairo_surface_t *m = mo_img[MI_MOUSE]; int mw = cairo_image_surface_get_width(m), mh = cairo_image_surface_get_height(m);
			cairo_surface_t *t = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, mw, mh);
			unsigned char *sd = cairo_image_surface_get_data(m), *td = cairo_image_surface_get_data(t); int ss = cairo_image_surface_get_stride(m), ts = cairo_image_surface_get_stride(t);
			for (int y = 0; y < mh; y++) for (int x = 0; x < mw; x++) {
				uint32_t c = *(uint32_t *)(sd + y * ss + x * 4), o = c;
				if (c == 0xfe000001) o = mo_swap ? 0xffbcbcbc : 0xff3399ff; else if (c == 0xfe000002) o = mo_swap ? 0xff3399ff : 0xffbcbcbc;
				*(uint32_t *)(td + y * ts + x * 4) = o;
			}
			cairo_surface_mark_dirty(t); cairo_set_source_surface(cr, t, 277, 60); cairo_paint(cr); cairo_surface_destroy(t);
		}
		dlg_group(cr, 21, 156, 357, 106, "Double-click speed");
		para2(cr, "Double-click the folder to test your setting. If the folder does not open or close, try using a slower setting.", 30, 171, 260, 0x000000, 13);
		ui_text_mn(cr, PFONT, "Spee&d:", 30, 222, 60, 0, 0, 0, 0, 1, false);
		text(cr, "Slow", 79, 222, 40, 0x000000); text(cr, "Fast", 223, 222, 40, 0x000000);
		trackbar(cr, 112, 216, 104, mo_dbl, 11, true, 870);
		cairo_rectangle(cr, 307.5, 191.5, 58, 59); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 0.85, 0.85, 0.85); cairo_stroke(cr);
		mo_icon(cr, mo_folder_open ? MI_FOLDER_OPEN : MI_FOLDER, 320, 205);
		dlg_group(cr, 21, 265, 357, 105, "ClickLock");
		mo_check(cr, 32, 288, mo_clicklock, "&Turn on ClickLock", 862, true);
		dlg_button(cr, 272, 284, 93, "S&ettings...", false, false, false);
		para2(cr, "Enables you to highlight or drag without holding down the mouse button. To set, briefly press the mouse button. To release, click the mouse button again.", 30, 311, 336, 0x000000, 13);
	} else if (mo_tab == 1) {
		dlg_group(cr, 21, 39, 267, 85, "Scheme");
		ui_combo_frame(cr, 30, 64, 247, 21, true, hover == 810, mo_menu);
		text(cr, n_cth ? cths[cth_sel].name : "(None)", 35, 66, 220, 0x000000);
		dlg_button(cr, 122, 94, 73, "Sa&ve As...", false, false, false);
		dlg_button(cr, 203, 94, 73, "&Delete", false, false, false);
		ui_list_box(cr, 297, 46, 79, 79);
		cairo_surface_t *pv = cursor_image(cth_sel, mo_role);
		if (pv) { cairo_set_source_surface(cr, pv, 297 + (78 - cairo_image_surface_get_width(pv)) / 2.0, 46 + (78 - cairo_image_surface_get_height(pv)) / 2.0); cairo_paint(cr); }
		ui_text_mn(cr, PFONT, "&Customize:", 21, 136, 100, 0, 0, 0, 0, 1, false);
		ui_list_box(cr, 21, 154, 356, 184);
		cairo_save(cr); cairo_rectangle(cr, 22, 155, 337, 182); cairo_clip(cr);
		for (int r = 0; r < 6; r++) {
			int i = mo_scroll + r;
			if (i >= N_ROLE) break;
			double y = 156 + r * 34;
			bool sel = i == mo_role;
			if (sel) { cairo_rectangle(cr, 23, y, 336, 34); ui_set_highlight(cr); cairo_fill(cr); }
			text(cr, roles[i].label, 30, y + 9, 230, sel ? 0xffffff : 0x000000);
			cairo_surface_t *im = cursor_image(cth_sel, i);
			if (im) { cairo_set_source_surface(cr, im, 302, y + 1); cairo_paint(cr); }
		}
		cairo_restore(cr);
		{ double room = 181 - 32, th = fmax(room * 6 / N_ROLE, 20); ui_scrollbar_v(cr, 359, 155, 181, (room - th) * mo_scroll / (double)(N_ROLE - 6), th, false); }
		mo_check(cr, 22, 347, mo_shadow, "&Enable pointer shadow", 841, true);
		dlg_button(cr, 222, 350, 73, "Use De&fault", hover == 840, false, true);
		dlg_button(cr, 303, 350, 73, "&Browse...", false, false, false);
		if (mo_menu) {                                                    /* the scheme list, 13 px rows like Vista's */
			int vis = n_cth < 22 ? n_cth : 22;
			cairo_rectangle(cr, 30.5, 85.5, 247, vis * 13 + 2); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.39, 0.39, 0.39); cairo_stroke(cr);
			for (int k = 0; k < vis; k++) {
				int i = mo_menu_scroll + k; if (i >= n_cth) break;
				bool hot = hover == 900 + k || (hover < 900 && i == cth_sel);
				if (hot) { cairo_rectangle(cr, 31, 86 + k * 13, 246, 13); ui_set_highlight(cr); cairo_fill(cr); }
				ui_text(cr, PFONT, cths[i].name, 33, 85 + k * 13, 240, 0, hot ? 1 : 0, hot ? 1 : 0, hot ? 1 : 0, 1, false);
			}
		}
	} else if (mo_tab == 2) {
		dlg_group(cr, 21, 38, 357, 98, "Motion");
		mo_icon(cr, MI_SPEED, 31, 65);
		ui_text_mn(cr, PFONT, "Sele&ct a pointer speed:", 73, 59, 200, 0, 0, 0, 0, 1, false);
		text(cr, "Slow", 76, 86, 40, 0x000000); text(cr, "Fast", 225, 86, 40, 0x000000);
		trackbar(cr, 107, 79, 108, mo_speed, 11, true, 871);
		mo_check(cr, 75, 117, mo_precision, "E&nhance pointer precision", 863, true);
		dlg_group(cr, 21, 143, 357, 61, "Snap To");
		mo_icon(cr, MI_SNAP, 31, 162);
		ui_checkbox(cr, 75, 165, mo_snapto, true, hover == 864, hover == 864 && pressed_btn);
		ui_text_mn(cr, PFONT, "A&utomatically move pointer to the default button in a", 92, 163, 280, 0, 0, 0, 0, 1, false);
		text(cr, "dialog box", 92, 177, 200, 0x000000);
		dlg_group(cr, 21, 212, 357, 158, "Visibility");
		mo_icon(cr, MI_TRAILS, 31, 241);
		mo_check(cr, 75, 238, mo_trails, "Dis&play pointer trails", 865, true);
		text(cr, "Short", 73, 260, 40, mo_trails ? 0x000000 : 0x8a8a8a); text(cr, "Long", 225, 260, 40, mo_trails ? 0x000000 : 0x8a8a8a);
		trackbar(cr, 107, 254, 108, mo_trail_len, 6, mo_trails, 872);
		mo_icon(cr, MI_HIDE, 31, 294);
		mo_check(cr, 75, 299, mo_hidetype, "&Hide pointer while typing", 866, true);
		mo_icon(cr, MI_LOCATE, 31, 335);
		mo_check(cr, 75, 340, mo_locate, "&Show location of pointer when I press the CTRL key", 867, true);
	} else if (mo_tab == 3) {
		dlg_group(cr, 21, 39, 357, 126, "Vertical Scrolling");
		mo_icon(cr, MI_WHEELV, 30, 61);
		text(cr, "Roll the wheel one notch to scroll:", 73, 65, 280, 0x000000);
		ui_radio(cr, 79, 92, !mo_screen, true, hover == 880, false);
		ui_text_mn(cr, PFONT, "&The following number of lines at a time:", 96, 89, 270, 0, 0, 0, 0, 1, false);
		spinbox(cr, 114, 110, mo_lines, !mo_screen, 882);
		ui_radio(cr, 79, 143, mo_screen, true, hover == 881, false);
		ui_text_mn(cr, PFONT, "&One screen at a time", 96, 140, 270, 0, 0, 0, 0, 1, false);
		dlg_group(cr, 21, 171, 357, 126, "Horizontal Scrolling");
		mo_icon(cr, MI_WHEELH, 30, 193);
		ui_text_mn(cr, PFONT, "Tilt the wheel to scroll the following number", 73, 195, 280, 0, 0, 0, 0, 1, false);
		text(cr, "of characters at a time:", 73, 209, 280, 0x000000);
		spinbox(cr, 114, 242, mo_chars, true, 885);
	} else {
		ui_text_mn(cr, PFONT, "D&evices:", 21, 38, 100, 0, 0, 0, 0, 1, false);
		ui_list_box(cr, 21, 59, 357, 76);
		cairo_rectangle(cr, 22, 60, 355, 18); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.84, 0.84, 0.84); cairo_rectangle(cr, 22, 77, 355, 1); cairo_fill(cr); cairo_rectangle(cr, 273, 61, 1, 16); cairo_fill(cr);
		text(cr, "Name", 27, 62, 200, 0x000000); text(cr, "Type", 280, 62, 90, 0x000000);
		for (int i = 0; i < n_mdev && i < 3; i++) {
			double y = 79 + i * 18;
			if (i == mdev_sel) { cairo_rectangle(cr, 40, y, 233, 17); ui_set_highlight(cr); cairo_fill(cr); cairo_rectangle(cr, 274, y, 103, 17); ui_set_face(cr); cairo_fill(cr); }
			mo_icon(cr, MI_DEVICE, 24, y);
			text(cr, mdevs[i].name, 43, y + 1, 226, i == mdev_sel ? 0xffffff : 0x000000);
			text(cr, mdevs[i].type, 280, y + 1, 94, 0x000000);
		}
		dlg_group(cr, 21, 146, 357, 224, "Device Properties");
		if (n_mdev) {
			char b[300];
			snprintf(b, sizeof b, "Manufacturer: %s", mdevs[mdev_sel].maker); text(cr, b, 29, 169, 340, 0x000000);
			snprintf(b, sizeof b, "Location: %s", mdevs[mdev_sel].where); text(cr, b, 29, 189, 340, 0x000000);
			text(cr, "Device Status: This device is working properly.", 29, 209, 340, 0x000000);
		}
		dlg_button(cr, 278, 340, 87, "P&roperties", hover == 890, false, n_mdev > 0);
	}
	dlg_button(cr, W - 238, 394, 73, "OK", hover == 507, true, true);
	dlg_button(cr, W - 159, 394, 73, "Cancel", hover == 508, false, true);
	dlg_button(cr, W - 80, 394, 73, "Apply", hover == 509, false, mo_dirty);
}
static int mouse_hit(double x, double y) {
	if (mo_menu) { int vis = n_cth < 22 ? n_cth : 22; if (inr(x, y, 31, 86, 246, vis * 13)) return 900 + (int)((y - 86) / 13); return 899; }
	if (inr(x, y, W - 238, 394, 73, 23)) return 507;
	if (inr(x, y, W - 159, 394, 73, 23)) return 508;
	if (inr(x, y, W - 80, 394, 73, 23)) return 509;
	for (int i = 0; i < 5; i++) if (inr(x, y, mo_tab_x(i), 8, mo_tab_w(i), 20)) return 800 + i;
	if (mo_tab == 0) {
		if (inr(x, y, 30, 61, 240, 16)) return 860;
		if (inr(x, y, 108, 213, 112, 26)) return 870;
		if (inr(x, y, 308, 192, 57, 58)) return 869;
		if (inr(x, y, 30, 286, 160, 16)) return 862;
	} else if (mo_tab == 1) {
		if (inr(x, y, 30, 64, 247, 21)) return 810;
		for (int r = 0; r < 6; r++) if (inr(x, y, 23, 156 + r * 34, 336, 34)) return 830 + r;
		if (inr(x, y, 359, 155, 17, 181)) return 836;
		if (inr(x, y, 21, 345, 180, 16)) return 841;
		if (inr(x, y, 222, 350, 73, 23)) return 840;
	} else if (mo_tab == 2) {
		if (inr(x, y, 103, 76, 116, 26)) return 871;
		if (inr(x, y, 73, 115, 200, 16)) return 863;
		if (inr(x, y, 73, 163, 290, 30)) return 864;
		if (inr(x, y, 73, 236, 180, 16)) return 865;
		if (mo_trails && inr(x, y, 103, 251, 116, 26)) return 872;
		if (inr(x, y, 73, 297, 200, 16)) return 866;
		if (inr(x, y, 73, 338, 300, 16)) return 867;
	} else if (mo_tab == 3) {
		if (inr(x, y, 77, 90, 280, 18)) return 880;
		if (inr(x, y, 77, 141, 200, 18)) return 881;
		if (!mo_screen && inr(x, y, 172, 111, 16, 10)) return 883;
		if (!mo_screen && inr(x, y, 172, 121, 16, 10)) return 884;
		if (!mo_screen && inr(x, y, 114, 110, 58, 22)) return 882;
		if (inr(x, y, 172, 243, 16, 10)) return 886;
		if (inr(x, y, 172, 253, 16, 10)) return 887;
		if (inr(x, y, 114, 242, 58, 22)) return 885;
	} else {
		for (int i = 0; i < n_mdev && i < 3; i++) if (inr(x, y, 22, 79 + i * 18, 355, 18)) return 850 + i;
		if (n_mdev && inr(x, y, 278, 340, 87, 23)) return 890;
	}
	return -1;
}
static void mo_slider_at(int id, double x) {
	double x0 = id == 870 ? 112 : 107, w = id == 870 ? 104 : 108, v = fmin(1, fmax(0, (x - x0 - 5) / (w - 10)));
	int ticks = id == 872 ? 5 : 10; v = round(v * ticks) / ticks;          /* Vista's sliders stop on their ticks */
	if (id == 870) mo_dbl = v; else if (id == 871) mo_speed = v; else mo_trail_len = v;
	mo_dirty = true;
}
static void mouse_click(int h) {
	if (mo_menu) { mo_menu = false; if (h >= 900 && mo_menu_scroll + h - 900 < n_cth) { cth_sel = mo_menu_scroll + h - 900; mo_dirty = true; } return; }
	mo_focus_spin = -1;
	if (h >= 800 && h <= 804) { mo_tab = h - 800; if (mo_tab == 4) mdev_load(); }
	else if (h == 810) { mo_menu = true; mo_menu_scroll = 0; }
	else if (h >= 830 && h < 836) { int i = mo_scroll + h - 830; if (i < N_ROLE) mo_role = i; }
	else if (h == 836) { mo_scroll = py < 155 + 90 ? 0 : N_ROLE - 6; }
	else if (h == 840) { for (int i = 0; i < n_cth; i++) if (!strcmp(cths[i].id, "wayhorn-windows-aero")) cth_sel = i; mo_dirty = true; }   /* Use Default: Windows Aero */
	else if (h == 841) { mo_shadow = !mo_shadow; mo_dirty = true; }
	else if (h == 860) { mo_swap = !mo_swap; mo_dirty = true; }
	else if (h == 862) { mo_clicklock = !mo_clicklock; mo_dirty = true; }
	else if (h == 869) {                                                 /* the test folder opens and closes on a double click at the chosen speed */
		long t = (long)(g_get_monotonic_time() / 1000);
		if (t - mo_folder_t < mo_dbl_ms()) { mo_folder_open = !mo_folder_open; mo_folder_t = 0; } else mo_folder_t = t;
	}
	else if (h >= 870 && h <= 872) { mo_drag = h; mo_slider_at(h, px); }
	else if (h == 863) { mo_precision = !mo_precision; mo_dirty = true; }
	else if (h == 864) { mo_snapto = !mo_snapto; mo_dirty = true; }
	else if (h == 865) { mo_trails = !mo_trails; mo_dirty = true; }
	else if (h == 866) { mo_hidetype = !mo_hidetype; mo_dirty = true; }
	else if (h == 867) { mo_locate = !mo_locate; mo_dirty = true; }
	else if (h == 880) { mo_screen = false; mo_dirty = true; }
	else if (h == 881) { mo_screen = true; mo_dirty = true; }
	else if (h == 882 || h == 885) mo_focus_spin = h;
	else if (h == 883 || h == 884) { mo_lines = mo_lines + (h == 883 ? 1 : -1); if (mo_lines < 1) mo_lines = 1; if (mo_lines > 100) mo_lines = 100; mo_dirty = true; mo_focus_spin = 882; }
	else if (h == 886 || h == 887) { mo_chars = mo_chars + (h == 886 ? 1 : -1); if (mo_chars < 1) mo_chars = 1; if (mo_chars > 100) mo_chars = 100; mo_dirty = true; mo_focus_spin = 885; }
	else if (h >= 850 && h < 853) mdev_sel = h - 850;
	else if (h == 890) run("wayhorn-explorer --devices");
	else if (h == 507) { if (mo_dirty) mouse_apply(); G.running = false; }
	else if (h == 508) G.running = false;
	else if (h == 509 && mo_dirty) mouse_apply();
}
/* dragging a slider, the wheel over the lists, digits in the number boxes */
static bool mouse_motion(double x) { if (page != PAGE_MOUSE || mo_drag < 0) return false; if (!pressed_btn) { mo_drag = -1; return false; } mo_slider_at(mo_drag, x); return true; }
static bool mouse_wheel(double v) {
	if (page != PAGE_MOUSE) return false;
	if (mo_menu) { int vis = n_cth < 22 ? n_cth : 22; mo_menu_scroll += v > 0 ? 1 : -1; if (mo_menu_scroll > n_cth - vis) mo_menu_scroll = n_cth - vis; if (mo_menu_scroll < 0) mo_menu_scroll = 0; return true; }
	if (mo_tab == 1 && inr(px, py, 21, 154, 356, 183)) { mo_scroll += v > 0 ? 1 : -1; if (mo_scroll > N_ROLE - 6) mo_scroll = N_ROLE - 6; if (mo_scroll < 0) mo_scroll = 0; return true; }
	return false;
}
static bool mouse_key(xkb_keysym_t sym) {
	if (page != PAGE_MOUSE) return false;
	if (mo_menu && sym == XKB_KEY_Escape) { mo_menu = false; return true; }
	if (mo_focus_spin < 0) return false;
	int *v = mo_focus_spin == 882 ? &mo_lines : &mo_chars;
	if (sym >= XKB_KEY_0 && sym <= XKB_KEY_9) { *v = (*v * 10 + (int)(sym - XKB_KEY_0)) % 1000; if (*v > 100) *v = (int)(sym - XKB_KEY_0); }
	else if (sym == XKB_KEY_BackSpace) *v /= 10;
	else if (sym == XKB_KEY_Up) (*v)++; else if (sym == XKB_KEY_Down && *v > 1) (*v)--;
	else return false;
	if (*v < 1 && sym != XKB_KEY_BackSpace) *v = 1;
	mo_dirty = true; return true;
}



/* ---------- Display Settings (desk.cpl), measured in the VM: client 461 x 444. The monitors come from the compositor through
 * wlr-output-management (shell/outman.c, the protocol wlr-randr uses); Apply sends the new layout and opens Vista's
 * "Do you want to keep these display settings?" box, which puts the old layout back after 15 seconds unless Yes is pressed.
 * Advanced Settings... is the Monitor tab with the refresh rate. ---------- */
static struct om_head dh[OM_MAX_HEADS], dh0[OM_MAX_HEADS];        /* being edited, and as the compositor has it */
static int dn, dsel, d_order[OM_MAX_HEADS];                       /* d_order: the monitor numbers (the main monitor is 1) */
static char d_primary[64], d_primary0[64];
static int d_drag = -1, d_res_drag = -1; static double d_grab_x, d_grab_y; static bool d_moved;
static bool d_list_open;
static pid_t d_keep_pid; static bool d_close_after;
static struct { double x, y, s, ox, oy; } d_map;                   /* desktop -> preview */

static void d_primary_read(char *out, size_t n) {
	out[0] = 0;
	const char *home = getenv("HOME"); char p[600];
	snprintf(p, sizeof p, "%s/.config/wayhorn/primary-output", home ? home : ".");
	FILE *f = fopen(p, "r");
	if (!f) {
		const char *rt = getenv("XDG_RUNTIME_DIR"), *wd = getenv("WAYLAND_DISPLAY");
		snprintf(p, sizeof p, "%s/wayhorn-primary-output.%s", rt ? rt : "/tmp", wd ? wd : "wayland-0");
		f = fopen(p, "r");
	}
	if (f) { if (fgets(out, (int)n, f)) out[strcspn(out, "\r\n")] = 0; fclose(f); }
}
static int d_lw(const struct om_head *h) {                          /* the size on the desktop: the mode, rotated and scaled */
	int w = h->cur >= 0 ? h->modes[h->cur].w : 1024, hh = h->cur >= 0 ? h->modes[h->cur].h : 768;
	if (h->transform & 1) { int t = w; w = hh; hh = t; }
	return (int)lround(w / (h->scale > 0 ? h->scale : 1));
}
static int d_lh(const struct om_head *h) {
	int w = h->cur >= 0 ? h->modes[h->cur].w : 1024, hh = h->cur >= 0 ? h->modes[h->cur].h : 768;
	if (h->transform & 1) { int t = w; w = hh; hh = t; }
	return (int)lround(hh / (h->scale > 0 ? h->scale : 1));
}
static void d_number(void) {                                       /* the main monitor first, then left to right */
	for (int i = 0; i < dn; i++) d_order[i] = i;
	for (int i = 0; i < dn; i++) for (int j = i + 1; j < dn; j++) {
		const struct om_head *a = &dh[d_order[i]], *b = &dh[d_order[j]];
		bool swap = !strcmp(b->name, d_primary) || (strcmp(a->name, d_primary) && (b->x < a->x || (b->x == a->x && b->y < a->y)));
		if (swap) { int t = d_order[i]; d_order[i] = d_order[j]; d_order[j] = t; }
	}
}
static int d_num_of(int head) { for (int i = 0; i < dn; i++) if (d_order[i] == head) return i + 1; return head + 1; }
static void d_load(void) {
	dn = om_read(dh, OM_MAX_HEADS);
	memcpy(dh0, dh, sizeof dh);
	d_primary_read(d_primary, sizeof d_primary);
	if (!d_primary[0] && dn) snprintf(d_primary, sizeof d_primary, "%s", dh[0].name);
	snprintf(d_primary0, sizeof d_primary0, "%s", d_primary);
	d_number();
	if (dsel >= dn) dsel = 0;
	if (dn) dsel = d_order[0];
}
static bool d_changed(void) {
	if (strcmp(d_primary, d_primary0)) return true;
	for (int i = 0; i < dn; i++) if (dh[i].enabled != dh0[i].enabled || dh[i].cur != dh0[i].cur || dh[i].x != dh0[i].x || dh[i].y != dh0[i].y) return true;
	return false;
}
static void goto_display(void) {
	page = PAGE_DISPLAY;
	goto_mouse_images();
	d_load();
	xdg_toplevel_set_title(G.top, "Display Settings");
}
/* the resolutions a monitor offers, smallest first (each size once) */
static int d_sizes(const struct om_head *h, int sz[][2], int max) {
	int n = 0;
	for (int i = 0; i < h->n_modes; i++) {
		bool seen = false;
		for (int k = 0; k < n; k++) if (sz[k][0] == h->modes[i].w && sz[k][1] == h->modes[i].h) seen = true;
		if (!seen && n < max) { sz[n][0] = h->modes[i].w; sz[n][1] = h->modes[i].h; n++; }
	}
	for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++)
		if ((long)sz[j][0] * sz[j][1] < (long)sz[i][0] * sz[i][1] || ((long)sz[j][0] * sz[j][1] == (long)sz[i][0] * sz[i][1] && sz[j][0] < sz[i][0])) { int a = sz[i][0], b = sz[i][1]; sz[i][0] = sz[j][0]; sz[i][1] = sz[j][1]; sz[j][0] = a; sz[j][1] = b; }
	return n;
}
static void d_set_size(struct om_head *h, int w, int hh) {        /* that size at the current refresh rate if it has it, else its highest */
	int want = h->cur >= 0 ? h->modes[h->cur].refresh : 0, best = -1;
	for (int i = 0; i < h->n_modes; i++) {
		if (h->modes[i].w != w || h->modes[i].h != hh) continue;
		if (best < 0 || (h->modes[i].refresh == want) || (h->modes[best].refresh != want && h->modes[i].refresh > h->modes[best].refresh)) best = i;
	}
	if (best >= 0) h->cur = best;
}
/* place a monitor that was dragged next to the nearest one, edges touching, so the desktop has no gaps or overlaps */
static void d_snap(int k) {
	struct om_head *a = &dh[k];
	int aw = d_lw(a), ah = d_lh(a), best = -1; double bd = 1e18; int bx = a->x, by = a->y;
	for (int i = 0; i < dn; i++) {
		if (i == k || !dh[i].enabled) continue;
		const struct om_head *b = &dh[i]; int bw = d_lw(b), bh = d_lh(b);
		int cand[4][2] = { { b->x - aw, a->y }, { b->x + bw, a->y }, { a->x, b->y - ah }, { a->x, b->y + bh } };
		for (int c = 0; c < 4; c++) {
			int cx = cand[c][0], cy = cand[c][1];
			if (c < 2) { if (cy > b->y + bh - 1) cy = b->y + bh - 1; if (cy + ah < b->y + 1) cy = b->y - ah + 1; }   /* keep some edge shared */
			else { if (cx > b->x + bw - 1) cx = b->x + bw - 1; if (cx + aw < b->x + 1) cx = b->x - aw + 1; }
			double d = (cx - a->x) * (double)(cx - a->x) + (cy - a->y) * (double)(cy - a->y);
			bool clash = false;                                      /* never on top of another monitor */
			for (int j = 0; j < dn; j++) { if (j == k || !dh[j].enabled) continue; if (cx < dh[j].x + d_lw(&dh[j]) && cx + aw > dh[j].x && cy < dh[j].y + d_lh(&dh[j]) && cy + ah > dh[j].y) clash = true; }
			if (!clash && d < bd) { bd = d; bx = cx; by = cy; best = i; }
		}
	}
	if (best >= 0) { a->x = bx; a->y = by; }
	int minx = 1 << 30, miny = 1 << 30;                             /* the desktop starts at 0,0 */
	for (int i = 0; i < dn; i++) if (dh[i].enabled) { if (dh[i].x < minx) minx = dh[i].x; if (dh[i].y < miny) miny = dh[i].y; }
	if (minx != 1 << 30) for (int i = 0; i < dn; i++) { dh[i].x -= minx; dh[i].y -= miny; }
}
/* the preview: 417 x 141 at (22, 67); one monitor is Vista's fixed 103 x 83 box, several are drawn to scale */
#define DPX 22
#define DPY 67
#define DPW 417
#define DPH 141
static struct rect d_box(int i) {
	if (dn <= 1) return (struct rect){ DPX + (DPW - 103) / 2.0, DPY + (DPH - 83) / 2.0, 103, 83 };
	const struct om_head *h = &dh[i];
	return (struct rect){ d_map.ox + (h->x - d_map.x) * d_map.s, d_map.oy + (h->y - d_map.y) * d_map.s, d_lw(h) * d_map.s, d_lh(h) * d_map.s };
}
static void d_layout_map(void) {
	int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
	for (int i = 0; i < dn; i++) {                                 /* a monitor that is off sits to the right of the others */
		struct om_head *h = &dh[i];
		if (!h->enabled && d_drag != i) { int r = 0; for (int j = 0; j < dn; j++) if (dh[j].enabled && dh[j].x + d_lw(&dh[j]) > r) r = dh[j].x + d_lw(&dh[j]); h->x = r + 200; h->y = 0; }
		if (h->x < x0) x0 = h->x; if (h->y < y0) y0 = h->y;
		if (h->x + d_lw(h) > x1) x1 = h->x + d_lw(h); if (h->y + d_lh(h) > y1) y1 = h->y + d_lh(h);
	}
	double s = fmin((DPW - 40.0) / fmax(1, x1 - x0), (DPH - 30.0) / fmax(1, y1 - y0));
	d_map.s = s; d_map.x = x0; d_map.y = y0;
	d_map.ox = DPX + (DPW - (x1 - x0) * s) / 2; d_map.oy = DPY + (DPH - (y1 - y0) * s) / 2;
}
static void d_label(char *out, size_t n, int i, bool numbered) {
	const struct om_head *h = &dh[i];
	char mon[200];
	if (h->make[0] || h->model[0]) snprintf(mon, sizeof mon, "%s%s%s", h->make, h->make[0] && h->model[0] ? " " : "", h->model);
	else snprintf(mon, sizeof mon, "%s", h->description[0] ? h->description : "Generic Monitor");
	if (numbered) snprintf(out, n, "%d. %s on %s%s", d_num_of(i), mon, h->name, !strcmp(h->name, d_primary) ? " (Default Monitor)" : "");
	else snprintf(out, n, "%s on %s", mon, h->name);
}
static void draw_display(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	{ double tw = round(ui_text_width(PFONT, "Monitor") + 18);           /* the tab page runs from y 27 to 406, as the VM's */
	  ui_tab_page(cr, 6, 27, W - 14, H - 64);
	  ui_tab_selected(cr, 6, 8, tw, 27);
	  ctext(cr, "Monitor", 6, 10, tw, 0x000000); }
	if (!dn) {
		text(cr, "The compositor does not report its monitors (wlr-output-management).", 22, 80, W - 44, 0x000000);
		dlg_button(cr, W - 242, H - 29, 73, "OK", hover == 507, true, true);
		dlg_button(cr, W - 161, H - 29, 73, "Cancel", hover == 508, false, true);
		return;
	}
	if (ui_classic()) { ui_set_face(cr); cairo_rectangle(cr, DPX, DPY, DPW, DPH); cairo_fill(cr); ui_classic_field(cr, DPX - 2, DPY - 2, DPW + 4, DPH + 4, false); }
	else { cairo_set_source_rgb(cr, 240 / 255.0, 240 / 255.0, 240 / 255.0); cairo_rectangle(cr, DPX, DPY, DPW, DPH); cairo_fill(cr); }
	if (dn > 1) text(cr, "Drag the icons to match your monitors.", DPX + 4, DPY - 20, 300, 0x000000);
	if (dn > 1) d_layout_map();
	for (int k = 0; k <= dn; k++) {                                /* the others, then the selected one on top */
		int i = k < dn ? k : dsel;
		if ((k < dn && i == dsel) || i >= dn) continue;
		struct rect b = d_box(i);
		bool sel = i == dsel, on = dh[i].enabled;
		if (sel) { ui_set_highlight(cr); if (!ui_classic()) cairo_set_source_rgb(cr, 51 / 255.0, 153 / 255.0, 1); cairo_rectangle(cr, b.x, b.y, b.w, b.h); cairo_fill(cr); }
		else { cairo_set_source_rgb(cr, 0.55, 0.55, 0.55); cairo_rectangle(cr, b.x, b.y, b.w, b.h); cairo_fill(cr); }
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, b.x + 4, b.y + 4, b.w - 8, b.h - 8); cairo_fill(cr);
		if (on) cairo_set_source_rgb(cr, 0, 0, 0); else cairo_set_source_rgb(cr, 0.75, 0.75, 0.75);   /* a monitor that is off is pale */
		cairo_rectangle(cr, b.x + 5, b.y + 5, b.w - 10, b.h - 10); cairo_fill(cr);
		char nb[4]; snprintf(nb, sizeof nb, "%d", d_num_of(i));
		int fs = (int)fmax(10, fmin(48, (b.h - 10) * 0.62));
		char font[48]; snprintf(font, sizeof font, "Segoe UI Bold %dpx", fs);
		ui_text(cr, font, nb, b.x, b.y + (b.h - fs * 1.35) / 2, b.w, 1, on ? 1 : 0.45, on ? 1 : 0.45, on ? 1 : 0.45, 1, false);
	}
	char lab[300];
	double y = 217;
	if (dn > 1) {                                                  /* the monitor list, then its two check boxes */
		d_label(lab, sizeof lab, dsel, true);
		ui_combo_frame(cr, 22, y - 3, W - 44, 23, true, hover == 945, d_list_open);
		text(cr, lab, 28, y + 1, W - 80, 0x000000);
		bool prim = !strcmp(dh[dsel].name, d_primary);
		ui_checkbox(cr, 24, y + 31, prim, !prim && dh[dsel].enabled, hover == 946, false);
		ui_text_mn(cr, PFONT, "This is my &main monitor", 42, y + 29, 300, 0, prim || !dh[dsel].enabled ? 0.55 : 0, prim || !dh[dsel].enabled ? 0.55 : 0, prim || !dh[dsel].enabled ? 0.55 : 0, 1, false);
		ui_checkbox(cr, 24, y + 52, dh[dsel].enabled, !prim, hover == 947, false);
		ui_text_mn(cr, PFONT, "&Extend the desktop onto this monitor", 42, y + 50, 300, 0, prim ? 0.55 : 0, prim ? 0.55 : 0, prim ? 0.55 : 0, 1, false);
	} else { d_label(lab, sizeof lab, dsel, false); text(cr, lab, 22, y, W - 44, 0x000000); }
	/* Resolution */
	const struct om_head *h = &dh[dsel];
	int sz[OM_MAX_MODES][2], ns = d_sizes(h, sz, OM_MAX_MODES), ci = 0;
	for (int i = 0; i < ns; i++) if (h->cur >= 0 && sz[i][0] == h->modes[h->cur].w && sz[i][1] == h->modes[h->cur].h) ci = i;
	ui_text_mn(cr, PFONT, "&Resolution:", 22, 294, 120, 0, 0, 0, 0, 1, false);
	text(cr, "Low", 22, 316, 40, 0x000000); text(cr, "High", 257, 316, 40, 0x000000);
	mo_drag = d_res_drag >= 0 ? 873 : -1;
	trackbar(cr, 55, 313, 189, ns > 1 ? ci / (double)(ns - 1) : 0, ns > 1 ? (ns < 12 ? ns : 12) : 2, h->enabled && ns > 1, 873);
	mo_drag = -1;
	char res[64]; if (h->cur >= 0) snprintf(res, sizeof res, "%d by %d pixels", h->modes[h->cur].w, h->modes[h->cur].h); else snprintf(res, sizeof res, "(off)");
	ui_text(cr, PFONT, res, 22, 352, 248, 1, 0, 0, 0, 1, false);
	text(cr, "Colors:", 316, 294, 90, 0x000000);
	ui_combo_frame(cr, 315, 311, 124, 22, true, false, false);
	text(cr, "Highest (32 bit)", 320, 314, 96, 0x000000);
	dlg_button(cr, 316, 375, 122, "Ad&vanced Settings...", hover == 948, false, dh[dsel].enabled);
	{ const char *lk = "How do I get the best display?"; int lw = ui_text_width(PFONT, lk);
	  if (ui_classic()) ui_text(cr, PFONT, lk, 22, 383, 260, 0, 0, 0, 0.5, 1, false); else ui_text(cr, PFONT, lk, 22, 383, 260, 0, 0, 0.4, 0.8, 1, false);
	  cairo_rectangle(cr, 22, 398, lw, 1); if (ui_classic()) cairo_set_source_rgb(cr, 0, 0, 0.5); else cairo_set_source_rgb(cr, 0, 0.4, 0.8); cairo_fill(cr); }
	dlg_button(cr, W - 242, H - 29, 73, "OK", hover == 507, true, !d_keep_pid);
	dlg_button(cr, W - 161, H - 29, 73, "Cancel", hover == 508, false, !d_keep_pid);
	dlg_button(cr, W - 80, H - 29, 73, "&Apply", hover == 509, false, d_changed() && !d_keep_pid);
	if (d_list_open) {                                             /* the monitor list, open */
		ui_list_box(cr, 22, y + 20, W - 44, dn * 17 + 4);
		for (int k = 0; k < dn; k++) {
			int i = d_order[k]; bool hv = hover == 950 + k;
			if (hv) { ui_set_highlight(cr); cairo_rectangle(cr, 24, y + 22 + k * 17, W - 48, 17); cairo_fill(cr); }
			d_label(lab, sizeof lab, i, true);
			ui_text(cr, PFONT, lab, 28, y + 23 + k * 17, W - 60, 0, hv, hv, hv, 1, false);
		}
	}
}
static int display_hit(double x, double y) {
	if (d_list_open) { for (int k = 0; k < dn; k++) if (inr(x, y, 22, 237 + k * 17, W - 44, 17)) return 950 + k; return 999; }
	if (inr(x, y, W - 242, H - 29, 73, 23)) return 507;
	if (inr(x, y, W - 161, H - 29, 73, 23)) return 508;
	if (inr(x, y, W - 80, H - 29, 73, 23)) return 509;
	if (!dn) return -1;
	for (int i = 0; i < dn; i++) { struct rect b = d_box(i); if (inr(x, y, b.x, b.y, b.w, b.h)) return 930 + i; }
	if (dn > 1 && inr(x, y, 22, 214, W - 44, 23)) return 945;
	if (dn > 1 && inr(x, y, 22, 245, 260, 18)) return 946;
	if (dn > 1 && inr(x, y, 22, 266, 260, 18)) return 947;
	if (inr(x, y, 316, 375, 122, 23)) return 948;
	if (inr(x, y, 22, 381, ui_text_width(PFONT, "How do I get the best display?"), 18)) return 949;
	if (inr(x, y, 50, 310, 199, 28)) return 873;
	return -1;
}
static void d_res_at(double x) {
	struct om_head *h = &dh[dsel];
	int sz[OM_MAX_MODES][2], ns = d_sizes(h, sz, OM_MAX_MODES);
	if (ns < 2) return;
	double v = fmin(1, fmax(0, (x - 55 - 5) / (189 - 10)));
	int k = (int)lround(v * (ns - 1));
	d_set_size(h, sz[k][0], sz[k][1]);
}
static const char *d_revert_path(void) {
	static char p[600]; const char *rt = getenv("XDG_RUNTIME_DIR"), *wd = getenv("WAYLAND_DISPLAY");
	snprintf(p, sizeof p, "%s/wayhorn-display-revert.%s", rt ? rt : "/tmp", wd ? wd : "wayland-0");
	return p;
}
static void d_primary_write(const char *name) {
	const char *home = getenv("HOME"); char p[600], d[600];
	snprintf(p, sizeof p, "%s/.config/wayhorn/primary-output", home ? home : ".");
	snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%s\n", name); fclose(f); }
	st_ipc("shell sync");                                          /* the taskbar, sidebar and icons move to it */
}
static void d_apply(bool then_close) {
	if (strcmp(d_primary, d_primary0)) { d_primary_write(d_primary); snprintf(d_primary0, sizeof d_primary0, "%s", d_primary); d_number(); }
	bool layout = false;
	for (int i = 0; i < dn; i++) if (dh[i].enabled != dh0[i].enabled || dh[i].cur != dh0[i].cur || dh[i].x != dh0[i].x || dh[i].y != dh0[i].y) layout = true;
	if (!layout) { if (then_close) G.running = false; return; }
	FILE *f = fopen(d_revert_path(), "w");                         /* what the keep box puts back */
	if (f) {
		for (int i = 0; i < dn; i++) { const struct om_head *o = &dh0[i]; const struct om_mode *m = o->cur >= 0 ? &o->modes[o->cur] : NULL;
			fprintf(f, "%s %d %d %d %d %d %d %.4f %d\n", o->name, o->enabled, m ? m->w : 0, m ? m->h : 0, m ? m->refresh : 0, o->x, o->y, o->scale, o->transform); }
		fclose(f);
	}
	if (!om_apply(dh, dn, true) || !om_apply(dh, dn, false)) {      /* the monitor refuses it: nothing has changed */
		run("zenity --error --title='Display Settings' --text='The display settings could not be applied.' 2>/dev/null");
		memcpy(dh, dh0, sizeof dh);
		return;
	}
	d_close_after = then_close;
	char self[512]; ssize_t sn = readlink("/proc/self/exe", self, sizeof self - 1);
	if (sn <= 0) return;
	self[sn] = 0;
	pid_t pid = fork();
	if (pid == 0) { execl(self, self, "--page", "displaykeep", (char *)NULL); _exit(127); }
	d_keep_pid = pid;
}
static void display_click(int h) {
	if (d_list_open) { if (h >= 950 && h < 950 + dn) dsel = d_order[h - 950]; d_list_open = false; return; }
	if (d_keep_pid) return;                                        /* waiting for the keep box */
	if (h >= 930 && h < 930 + dn) {                                /* select, and maybe drag */
		dsel = h - 930;
		if (dn > 1) { struct rect b = d_box(dsel); d_drag = dsel; d_grab_x = px - b.x; d_grab_y = py - b.y; d_moved = false; }
	}
	else if (h == 945) d_list_open = true;
	else if (h == 946 && dh[dsel].enabled) snprintf(d_primary, sizeof d_primary, "%s", dh[dsel].name);
	else if (h == 947 && strcmp(dh[dsel].name, d_primary)) {
		struct om_head *s = &dh[dsel];
		s->enabled = !s->enabled;
		if (s->enabled) { if (s->cur < 0) { for (int i = 0; i < s->n_modes; i++) if (s->modes[i].preferred) s->cur = i; if (s->cur < 0 && s->n_modes) s->cur = 0; } d_snap(dsel); }
	}
	else if (h == 873 && dh[dsel].enabled) { d_res_drag = 873; d_res_at(px); }
	else if (h == 948 && dh[dsel].enabled) { char c[200]; snprintf(c, sizeof c, "wayhorn-personalize --page displayadv %s", dh[dsel].name); run(c); }
	else if (h == 949) run("wayhorn-help");
	else if (h == 508) G.running = false;
	else if (h == 507) { if (d_changed()) d_apply(true); else G.running = false; }
	else if (h == 509 && d_changed()) d_apply(false);
}
static bool display_motion(double x, double y) {
	if (page != PAGE_DISPLAY) return false;
	if (!pressed_btn) { if (d_drag >= 0 && d_moved) d_snap(d_drag); d_drag = -1; d_res_drag = -1; return false; }
	if (d_res_drag >= 0) { d_res_at(x); return true; }
	if (d_drag >= 0 && dn > 1) {                                   /* move the monitor; it snaps to the others when let go */
		struct om_head *h = &dh[d_drag];
		h->x = (int)lround(d_map.x + (x - d_grab_x - d_map.ox) / d_map.s);
		h->y = (int)lround(d_map.y + (y - d_grab_y - d_map.oy) / d_map.s);
		d_moved = true;
		return true;
	}
	return false;
}
static void display_release(void) {
	if (page != PAGE_DISPLAY) return;
	if (d_drag >= 0 && d_moved) d_snap(d_drag);
	d_drag = -1; d_res_drag = -1;
}
static void display_tick(void) {                                   /* the keep box has closed: read what is in force now */
	if (!d_keep_pid) return;
	int st; if (waitpid(d_keep_pid, &st, WNOHANG) != d_keep_pid) return;
	d_keep_pid = 0;
	bool kept = WIFEXITED(st) && WEXITSTATUS(st) == 0;
	int sel = dsel; d_load(); if (sel < dn) dsel = sel;
	if (kept && d_close_after) G.running = false;
	d_close_after = false;
}

/* ---- "Do you want to keep these display settings?" (the VM: client 350 x 137) ---- */
static int k_left = 15; static double k_t0;
static void goto_displaykeep(void) {
	page = PAGE_DISPKEEP;
	k_t0 = mono();
	xdg_toplevel_set_title(G.top, "Display Settings");
}
static void k_revert(void) {                                        /* put the layout from before Apply back */
	struct om_head cur[OM_MAX_HEADS]; int n = om_read(cur, OM_MAX_HEADS);
	FILE *f = fopen(d_revert_path(), "r"); char line[300];
	while (f && fgets(line, sizeof line, f)) {
		char nm[64]; int en, w, h, r, x, y, tr; double sc;
		if (sscanf(line, "%63s %d %d %d %d %d %d %lf %d", nm, &en, &w, &h, &r, &x, &y, &sc, &tr) != 9) continue;
		for (int i = 0; i < n; i++) {
			if (strcmp(cur[i].name, nm)) continue;
			cur[i].enabled = en; cur[i].x = x; cur[i].y = y; cur[i].scale = sc; cur[i].transform = tr;
			for (int k = 0; k < cur[i].n_modes; k++) if (cur[i].modes[k].w == w && cur[i].modes[k].h == h && cur[i].modes[k].refresh == r) cur[i].cur = k;
		}
	}
	if (f) fclose(f);
	om_apply(cur, n, false);
}
static void draw_displaykeep(cairo_t *cr) {
	k_left = 15 - (int)(mono() - k_t0);
	if (k_left < 0) k_left = 0;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	ui_set_face(cr); cairo_rectangle(cr, 0, 62, W, H - 62); cairo_fill(cr);
	cairo_set_source_rgb(cr, 223 / 255.0, 223 / 255.0, 223 / 255.0); cairo_rectangle(cr, 0, 61, W, 1); cairo_rectangle(cr, 0, 102, W, 1); cairo_fill(cr);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, 103, W, 1); cairo_fill(cr);
	if (ui_classic()) ui_text(cr, "Segoe UI 12", "Do you want to keep these display settings?", 9, 12, W - 18, 0, 0, 0, 0, 1, false);
	else ui_text(cr, "Segoe UI 12", "Do you want to keep these display settings?", 9, 12, W - 18, 0, 0, 51 / 255.0, 153 / 255.0, 1, false);
	dlg_button(cr, 199, 70, 66, "&Yes", hover == 961, false, true);
	dlg_button(cr, 273, 70, 66, "&No", hover == 962, true, true);
	char b[120]; snprintf(b, sizeof b, "Reverting to previous display settings in %d second%s.", k_left, k_left == 1 ? "" : "s");
	text(cr, b, 9, 112, W - 18, 0x000000);
}
static int displaykeep_hit(double x, double y) {
	if (inr(x, y, 199, 70, 66, 23)) return 961;
	if (inr(x, y, 273, 70, 66, 23)) return 962;
	return -1;
}
static void displaykeep_click(int h) {
	if (h == 961) { exit_code = 0; G.running = false; }
	else if (h == 962) { k_revert(); exit_code = 1; G.running = false; }
}
static void displaykeep_tick(void) {
	if (mono() - k_t0 >= 15) { k_revert(); exit_code = 1; G.running = false; }
}

/* ---- Advanced Settings: the Monitor tab (the VM's: Monitor Type, then Monitor Settings with the screen refresh rate) ---- */
static char adv_name[64]; static struct om_head adv_h[OM_MAX_HEADS]; static int adv_n, adv_i = -1, adv_rate; static bool adv_open;
static int adv_rates[OM_MAX_MODES], adv_nr;
static void goto_displayadv(const char *name) {
	page = PAGE_DISPADV;
	snprintf(adv_name, sizeof adv_name, "%s", name ? name : "");
	adv_n = om_read(adv_h, OM_MAX_HEADS);
	adv_i = -1;
	for (int i = 0; i < adv_n; i++) if (!strcmp(adv_h[i].name, adv_name) || adv_i < 0) adv_i = i;
	adv_nr = 0;
	if (adv_i >= 0 && adv_h[adv_i].cur >= 0) {
		const struct om_head *h = &adv_h[adv_i]; const struct om_mode *c = &h->modes[h->cur];
		for (int i = 0; i < h->n_modes; i++) if (h->modes[i].w == c->w && h->modes[i].h == c->h) adv_rates[adv_nr++] = i;
		for (int i = 0; i < adv_nr; i++) for (int j = i + 1; j < adv_nr; j++) if (h->modes[adv_rates[j]].refresh < h->modes[adv_rates[i]].refresh) { int t = adv_rates[i]; adv_rates[i] = adv_rates[j]; adv_rates[j] = t; }
		for (int i = 0; i < adv_nr; i++) if (adv_rates[i] == h->cur) adv_rate = i;
	}
	char t[200];
	if (adv_i >= 0) { const struct om_head *h = &adv_h[adv_i]; snprintf(t, sizeof t, "%s%s%s and %s", h->make, h->make[0] ? " " : "", h->model[0] ? h->model : "Monitor", h->name); }
	else snprintf(t, sizeof t, "Monitor");
	xdg_toplevel_set_title(G.top, t);
}
static void adv_rate_label(int i, char *out, size_t n) {
	const struct om_head *h = &adv_h[adv_i];
	int r = h->modes[adv_rates[i]].refresh;
	if (r <= 0) snprintf(out, n, "Default"); else if (r % 1000) snprintf(out, n, "%.2f Hertz", r / 1000.0); else snprintf(out, n, "%d Hertz", r / 1000);
}
static void draw_displayadv(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	static const char *tabs[4] = { "Adapter", "Monitor", "Troubleshoot", "Color Management" };
	double tx = 7, tw[4];
	for (int i = 0; i < 4; i++) tw[i] = round(ui_text_width(PFONT, tabs[i]) + 14);
	for (int i = 0; i < 4; i++) { if (i != 1) { ui_tab_unselected(cr, tx, 10, tw[i], i != 2, i != 0); ctext(cr, tabs[i], tx, 12, tw[i], 0x000000); } tx += tw[i]; }
	ui_tab_page(cr, 6, 27, W - 12, H - 66);
	ui_tab_selected(cr, 7 + tw[0], 8, tw[1], 27);
	ctext(cr, tabs[1], 7 + tw[0], 10, tw[1], 0x000000);
	if (adv_i < 0) { dlg_bottom(cr, false); return; }
	const struct om_head *h = &adv_h[adv_i];
	dlg_group(cr, 16, 33, W - 34, 82, "Monitor Type");
	char ip[700]; snprintf(ip, sizeof ip, "%s/icons/computer.png", ui_assets_dir());
	cairo_surface_t *ic = ui_icon(ip, 32); if (ic) { cairo_set_source_surface(cr, ic, 28, 50); cairo_paint(cr); }
	char mon[200]; snprintf(mon, sizeof mon, "%s%s%s", h->make, h->make[0] ? " " : "", h->model[0] ? h->model : (h->description[0] ? h->description : "Generic Monitor"));
	text(cr, mon, 68, 58, W - 110, 0x000000);
	dlg_button(cr, W - 158, 87, 110, "&Properties", false, false, false);
	dlg_group(cr, 16, 129, W - 34, 150, "Monitor Settings");
	ui_text_mn(cr, PFONT, "&Screen refresh rate:", 26, 149, 200, 0, 0, 0, 0, 1, false);
	char rl[40]; if (adv_nr) adv_rate_label(adv_rate, rl, sizeof rl); else snprintf(rl, sizeof rl, "Default");
	ui_combo_frame(cr, 26, 167, 322, 22, adv_nr > 1, hover == 971, adv_open);
	text(cr, rl, 31, 170, 280, 0x000000);
	ui_checkbox(cr, 26, 199, true, false, false, false);
	ui_text_mn(cr, PFONT, "&Hide modes that this monitor cannot display", 44, 197, 330, 0, 0.55, 0.55, 0.55, 1, false);
	para2(cr, "Clearing this check box allows you to select display modes that this monitor cannot display correctly. This may lead to an unusable display and/or damaged hardware.", 26, 216, 320, 0x8c8c8c, 13);
	bool changed = adv_nr && adv_rates[adv_rate] != h->cur;
	dlg_button(cr, W - 249, H - 34, 73, "OK", hover == 507, true, true);
	dlg_button(cr, W - 169, H - 34, 73, "Cancel", hover == 508, false, true);
	dlg_button(cr, W - 89, H - 34, 73, "&Apply", hover == 509, false, changed);
	if (adv_open) {
		ui_list_box(cr, 26, 189, 322, adv_nr * 17 + 4);
		for (int i = 0; i < adv_nr; i++) {
			bool hv = hover == 980 + i;
			if (hv) { ui_set_highlight(cr); cairo_rectangle(cr, 28, 191 + i * 17, 318, 17); cairo_fill(cr); }
			adv_rate_label(i, rl, sizeof rl);
			ui_text(cr, PFONT, rl, 31, 192 + i * 17, 300, 0, hv, hv, hv, 1, false);
		}
	}
}
static int displayadv_hit(double x, double y) {
	if (adv_open) { for (int i = 0; i < adv_nr; i++) if (inr(x, y, 26, 191 + i * 17, 322, 17)) return 980 + i; return 999; }
	if (inr(x, y, W - 249, H - 34, 73, 23)) return 507;
	if (inr(x, y, W - 169, H - 34, 73, 23)) return 508;
	if (inr(x, y, W - 89, H - 34, 73, 23)) return 509;
	if (adv_nr > 1 && inr(x, y, 26, 167, 322, 22)) return 971;
	return -1;
}
static void adv_apply(void) {
	if (adv_i < 0 || !adv_nr) return;
	struct om_head *h = &adv_h[adv_i];
	if (adv_rates[adv_rate] == h->cur) return;
	h->cur = adv_rates[adv_rate];
	om_apply(adv_h, adv_n, false);
	adv_n = om_read(adv_h, OM_MAX_HEADS);
}
static void displayadv_click(int h) {
	if (adv_open) { if (h >= 980 && h < 980 + adv_nr) adv_rate = h - 980; adv_open = false; return; }
	if (h == 971) adv_open = true;
	else if (h == 508) G.running = false;
	else if (h == 507) { adv_apply(); G.running = false; }
	else if (h == 509) adv_apply();
}

/* ---------- Desktop Icon Settings and Display Settings ---------- */

static bool ic_on[5];                       /* computer, user's files, network, recycle bin, control panel */
static bool ic_dirty;
static const char *ic_id[5] = { "computer", "user", "network", "recycle", "control" };
static const char *ic_lab[5] = { "Computer", "User's Files", "Network", "Recycle Bin", "Control Panel" };

static void ic_path(char *o, size_t n) { const char *h = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/desktop-builtin", h ? h : "."); }
static void goto_icons(void) {
	page = PAGE_ICONS;
	char p[600], l[64];
	ic_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	for (int i = 0; i < 5; i++) ic_on[i] = !f && i == 3;
	if (f) { while (fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; for (int i = 0; i < 5; i++) if (!strcmp(l, ic_id[i])) ic_on[i] = true; } fclose(f); }
	xdg_toplevel_set_title(G.top, "Desktop Icon Settings");
}
static void ic_save(void) {
	char p[600], d[600];
	ic_path(p, sizeof p);
	snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	FILE *f = fopen(p, "w");
	if (!f) return;
	for (int i = 0; i < 5; i++) if (ic_on[i]) fprintf(f, "%s\n", ic_id[i]);
	fclose(f);
	ic_dirty = false;
}
static void draw_icons(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	dlg_tab(cr, "Desktop");
	dlg_group(cr, 21, 40, 355, 82, "Desktop icons");
	static const int ord[5] = { 0, 3, 1, 4, 2 };              /* the VM's order: Computer / Recycle Bin, User's Files / Control Panel, Network */
	for (int k = 0; k < 5; k++) {
		int i = ord[k];
		double x = 32 + (k % 2) * 160, y = 62 + (k / 2) * 22;
		draw_checkbox_sound(cr, x, y, ic_on[i], hover == 900 + i);
		text(cr, ic_lab[i], x + 17, y - 3, 130, 0x000000);
	}
	ui_list_box(cr, 21, 138, 356, 145);
	static const char *pic[5] = { "computer.png", "folder.png", "network.png", "recycle-bin.png", "recycle-bin.png" };
	static const char *nm[5] = { "Computer", "User", "Network", "Recycle Bin (full)", "Recycle Bin (empty)" };
	for (int i = 0; i < 5; i++) {
		double x = 30 + (i % 4) * 85, y = 146 + (i / 4) * 68;
		char ip[700]; snprintf(ip, sizeof ip, "%s/icons/%s", ui_assets_dir(), pic[i]);
		cairo_surface_t *ic = ui_icon(ip, 32);
		if (ic) { cairo_set_source_surface(cr, ic, x + 24, y); cairo_paint(cr); }
		const char *label = i == 1 && getenv("USER") ? getenv("USER") : nm[i];
		char l1[40], *par = strchr(nm[i], '(');
		if (i >= 3 && par) { snprintf(l1, sizeof l1, "%.*s", (int)(par - nm[i] - 1), nm[i]); ui_text(cr, PFONT, l1, x - 4, y + 38, 82, 1, 0, 0, 0, 1, false); ui_text(cr, PFONT, par, x - 4, y + 52, 82, 1, 0, 0, 0, 1, false); }
		else ui_text(cr, PFONT, label, x - 4, y + 38, 82, 1, 0, 0, 0, 1, false);
	}
	dlg_button(cr, 192, 290, 88, "Change Icon...", false, false, false);
	dlg_button(cr, 288, 290, 88, "Restore Default", false, false, false);
	dlg_bottom(cr, ic_dirty);
}
static int small_hit(double x, double y) {
	if (inr(x, y, W - 249, H - 34, 73, 23)) return 507;
	if (inr(x, y, W - 169, H - 34, 73, 23)) return 508;
	if (inr(x, y, W - 89, H - 34, 73, 23)) return 509;
	if (page == PAGE_DPI) for (int i = 0; i < 3; i++) if (inr(x, y, 24, 96 + i * 36, 300, 22)) return 920 + i;
	if (page == PAGE_ICONS) { static const int ord[5] = { 0, 3, 1, 4, 2 }; for (int k = 0; k < 5; k++) if (inr(x, y, 30 + (k % 2) * 160, 59 + (k / 2) * 22, 145, 20)) return 900 + ord[k]; }
	return -1;
}
static void small_click(int h) {
	if (h >= 920 && h < 923) { static const int pc[3] = { 100, 125, 150 }; dpi_pct = pc[h - 920]; }
	else if (h >= 900 && h < 905) { ic_on[h - 900] = !ic_on[h - 900]; ic_dirty = true; }
	else if (h == 507) { if (page == PAGE_ICONS && ic_dirty) ic_save(); if (page == PAGE_DPI && dpi_pct != dpi_saved) dpi_save(); G.running = false; }
	else if (h == 508) G.running = false;
	else if (h == 509 && page == PAGE_ICONS && ic_dirty) ic_save();
	else if (h == 509 && page == PAGE_DPI && dpi_pct != dpi_saved) dpi_save();
}


/* ---------- DPI Scaling: ~/.config/wayhorn/scale (percent); new programs start with GDK_SCALE/QT_SCALE_FACTOR from it ---------- */
static void dpi_path(char *o, size_t n) { const char *h = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/scale", h ? h : "."); }
static void goto_dpi(void) {
	page = PAGE_DPI;
	char p[600]; dpi_path(p, sizeof p);
	FILE *f = fopen(p, "r"); int v;
	if (f) { if (fscanf(f, "%d", &v) == 1) dpi_pct = dpi_saved = v; fclose(f); }
	xdg_toplevel_set_title(G.top, "DPI Scaling");
}
static void dpi_save(void) {
	char p[600], d[600]; dpi_path(p, sizeof p);
	snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%d\n", dpi_pct); fclose(f); }
	dpi_saved = dpi_pct;
}
static void draw_dpi(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	ui_text(cr, "Segoe UI 12", "Choose a DPI scaling level", 21, 16, 350, 0, 0, 0.2, 0.6, 1, false);
	para(cr, "Make text and other items on the screen larger or smaller. Programs you open from now on use this size.", 21, 46, W - 44, 0x000000);
	static const int pc[3] = { 100, 125, 150 };
	static const char *lb[3] = { "Default scale (96 DPI)", "Larger scale (120 DPI)", "Custom (144 DPI)" };
	for (int i = 0; i < 3; i++) {
		double y = 100 + i * 36;
		ui_radio(cr, 27.5, y - 0.5, dpi_pct == pc[i], true, false, false);
		char t[64]; snprintf(t, sizeof t, "%d%% - %s", pc[i], lb[i]);
		text(cr, t, 50, y - 2, 300, 0x000000);
	}
	para(cr, "You must log off for this change to apply to programs already running.", 21, 212, W - 44, 0x707070);
	dlg_bottom(cr, dpi_pct != dpi_saved);
}


/* ---------- Ease of Access Center ---------- */

/* The seven settings pages (their wording follows Vista's). Choices are kept in ~/.config/wayhorn/ease as name=0|1. */
struct eopt { const char *key, *label; };
static const struct epage { const char *title, *intro; struct eopt opt[9]; } epages[7] = {
	{ "Use the computer without a display", "Set up your computer to work without a display, using sound and text instead.",
	  { { "narrator", "Turn on Narrator" }, { "audiodesc", "Turn on Audio Description" }, { "noanim", "Turn off all unnecessary animations (when possible)" }, { "timeout", "Turn off automatic dialog time limits" } } },
	{ "Make the computer easier to see", "Choose the settings that give you the most comfortable view of the screen.",
	  { { "contrast", "Choose a High Contrast theme" }, { "narrator", "Turn on Narrator" }, { "audiodesc", "Turn on Audio Description" }, { "magnifier", "Turn on Magnifier" },
	    { "thickfocus", "Make the focus rectangle thicker" }, { "noanim", "Turn off all unnecessary animations (when possible)" }, { "nobg", "Remove background images (where available)" } } },
	{ "Use the computer without a mouse or keyboard", "Set up other ways to give commands and enter text.",
	  { { "osk", "Use the On-Screen Keyboard" }, { "speech", "Use Speech Recognition" } } },
	{ "Make the mouse easier to use", "Choose pointer size and color, and ways to control the mouse with the keyboard.",
	  { { "bigptr", "Use larger mouse pointers" }, { "mousekeys", "Turn on Mouse Keys (use the numeric keypad to move the pointer)" }, { "hoverfocus", "Activate a window by hovering over it with the mouse" }, { "noarrange", "Prevent windows from being automatically arranged when moved to the edge of the screen" } } },
	{ "Make the keyboard easier to use", "Choose settings that make typing easier.",
	  { { "mousekeys", "Turn on Mouse Keys" }, { "sticky", "Turn on Sticky Keys" }, { "toggle", "Turn on Toggle Keys" }, { "filter", "Turn on Filter Keys" }, { "underline", "Underline keyboard shortcuts and access keys" } } },
	{ "Use text or visual alternatives for sounds", "Choose how your computer tells you about sounds.",
	  { { "captions", "Turn on text captions for spoken dialog (when available)" }, { "visualnotif", "Turn on visual notifications for sounds (Sound Sentry)" } } },
	{ "Make it easier to focus on tasks", "Choose settings that make reading and typing easier.",
	  { { "narrator", "Turn on Narrator" }, { "magnifier", "Turn on Magnifier" }, { "sticky", "Turn on Sticky Keys" }, { "toggle", "Turn on Toggle Keys" }, { "filter", "Turn on Filter Keys" },
	    { "underline", "Underline keyboard shortcuts and access keys" }, { "noanim", "Turn off all unnecessary animations (when possible)" }, { "nobg", "Remove background images (where available)" }, { "noarrange", "Prevent windows from being automatically arranged" } } },
};
static bool ease_val[7][9];
static bool ease_dirty;
static void ease_path(char *o, size_t n) { const char *h = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/ease", h ? h : "."); }
static bool ease_get(const char *key) { char p[600], l[96]; ease_path(p, sizeof p); FILE *f = fopen(p, "r"); bool on = false; while (f && fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; if (!strncmp(l, key, strlen(key)) && l[strlen(key)] == '=') on = l[strlen(key) + 1] == '1'; } if (f) fclose(f); return on; }
static void ease_load_page(int pg) { for (int i = 0; i < 9 && epages[pg].opt[i].key; i++) ease_val[pg][i] = ease_get(epages[pg].opt[i].key); ease_dirty = false; }
static void ease_save_page(int pg) {
	char p[600], d[600], keep[4096] = "", l[96];
	ease_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	while (f && fgets(l, sizeof l, f)) { bool mine = false; for (int i = 0; i < 9 && epages[pg].opt[i].key; i++) if (!strncmp(l, epages[pg].opt[i].key, strlen(epages[pg].opt[i].key)) && l[strlen(epages[pg].opt[i].key)] == '=') mine = true; if (!mine && strlen(keep) + strlen(l) < sizeof keep) strcat(keep, l); }
	if (f) fclose(f);
	snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	f = fopen(p, "w"); if (!f) return;
	fputs(keep, f);
	for (int i = 0; i < 9 && epages[pg].opt[i].key; i++) fprintf(f, "%s=%d\n", epages[pg].opt[i].key, ease_val[pg][i]);
	fclose(f); ease_dirty = false;
}
static void draw_ease_page(cairo_t *cr) {
	const struct epage *pg = &epages[ease_page];
	double cx = NAV_W + 23;
	ui_text(cr, "Segoe UI 12", pg->title, cx, TOP_H + 21, 560, 0, 0, 0.2, 0.6, 1, false);
	text(cr, pg->intro, cx, TOP_H + 56, 560, 0x000000);
	ui_text(cr, "Segoe UI 11", "Explore all settings", cx, TOP_H + 96, 300, 0, 0, 0.2, 0.6, 1, false);
	cairo_rectangle(cr, cx, TOP_H + 120, 560, 1); col(cr, 0xd5dfe5, 1); cairo_fill(cr);
	for (int i = 0; i < 9 && pg->opt[i].key; i++) {
		double y = TOP_H + 140 + i * 30;
		draw_checkbox_sound(cr, cx + 4, y + 3, ease_val[ease_page][i], hover == 960 + i);
		text(cr, pg->opt[i].label, cx + 26, y, 530, 0x000000);
	}
	/* OK / Cancel / Apply strip */
	cairo_rectangle(cr, NAV_W, H - 44, W - NAV_W, 44); ui_set_face(cr); cairo_fill(cr);
	cairo_rectangle(cr, NAV_W, H - 44, W - NAV_W, 1); cairo_set_source_rgb(cr, 0.84, 0.84, 0.84); cairo_fill(cr);
	dlg_button(cr, W - 249, H - 34, 73, "OK", hover == 507, true, true);
	dlg_button(cr, W - 169, H - 34, 73, "Cancel", hover == 508, false, true);
	dlg_button(cr, W - 89, H - 34, 73, "Apply", hover == 509, false, ease_dirty);
}
static bool ease_read = true, ease_scan = true;
static double ease_off;                 /* how far the right pane is scrolled */
#define EASE_MAX 230
static const struct { const char *icon, *title, *sub; } ease_list[] = {
	{ "nodisplay", "Use the computer without a display", "Optimize for blindness" },
	{ "see", "Make the computer easier to see", "Optimize visual display" },
	{ "nomouse", "Use the computer without a mouse or keyboard", "Set up alternative input devices" },
	{ "mouse", "Make the mouse easier to use", "Adjust settings for the mouse or other pointing devices" },
	{ "keyboard", "Make the keyboard easier to use", "Adjust settings for the keyboard" },
	{ "sounds", "Use text or visual alternatives for sounds", "Set up alternatives for sounds" },
	{ "focus", "Make it easier to focus on tasks", "Adjust settings for reading and typing" },
};
static void goto_ease(void) { page = PAGE_EASE; ease_page = -1; if (getenv("WAYHORN_EASE_OFF")) ease_off = atof(getenv("WAYHORN_EASE_OFF")); xdg_toplevel_set_title(G.top, "Ease of Access Center"); nav_push(); }
static void ease_img(cairo_t *cr, const char *n, double x, double y, int sz) {
	char ip[700]; snprintf(ip, sizeof ip, "%s/ease/%s.png", ui_assets_dir(), n);
	cairo_surface_t *im = ui_icon(ip, sz);
	if (im) { cairo_set_source_surface(cr, im, x, y); cairo_paint(cr); }
}
static void draw_ease(cairo_t *cr) {
	/* left pane */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, TOP_H, 0, H);
	cairo_pattern_add_color_stop_rgb(g, 0, 65 / 255.0, 111 / 255.0, 165 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 88 / 255.0, 151 / 255.0, 135 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 111 / 255.0, 186 / 255.0, 114 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, TOP_H, NAV_W, H - TOP_H); cairo_fill(cr); cairo_pattern_destroy(g);
	pane_swoosh(cr);
	ui_text(cr, PFONT, "Tasks", 28, TOP_H + 15, 160, 0, 1, 1, 1, 1, false);
	{ char sp[700]; snprintf(sp, sizeof sp, "%s/personalize/shield16.png", ui_assets_dir()); cairo_surface_t *sh = ui_icon(sp, 16); if (sh) { cairo_set_source_surface(cr, sh, 8, TOP_H + 38); cairo_paint(cr); } }
	ui_text(cr, PFONT, "Change administrative settings", 28, TOP_H + 40, 165, 0, 1, 1, 1, 1, false);
	cairo_rectangle(cr, NAV_W, TOP_H, W - NAV_W, H - TOP_H); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	if (ease_page >= 0) { draw_ease_page(cr); return; }
	cairo_save(cr);
	cairo_rectangle(cr, NAV_W, TOP_H, W - NAV_W, H - TOP_H); cairo_clip(cr);
	cairo_translate(cr, 0, -ease_off);
	double cx = NAV_W + 23;
	ui_text(cr, "Segoe UI 12", "Make your computer easier to use", cx, TOP_H + 21, 520, 0, 0, 0.2, 0.6, 1, false);
	/* the quick access box */
	double bx = cx, by = TOP_H + 52, bw = 532;
	cairo_rectangle(cr, bx + 0.5, by + 0.5, bw, 224); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); col(cr, 0xc5c9d6, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_pattern_t *hg = cairo_pattern_create_linear(0, by, 0, by + 124);
	cairo_pattern_add_color_stop_rgb(hg, 0, 0.93, 0.94, 0.97); cairo_pattern_add_color_stop_rgb(hg, 1, 0.86, 0.88, 0.94);
	cairo_set_source(cr, hg); cairo_rectangle(cr, bx + 1, by + 1, bw - 1, 123); cairo_fill(cr); cairo_pattern_destroy(hg);
	ui_text(cr, "Segoe UI 11", "Quick access to common tools", bx + 10, by + 8, 400, 0, 0, 0, 0, 1, false);
	text(cr, "You can use the tools in this section to help you get started.", bx + 10, by + 33, 500, 0x000000);
	text(cr, "Windows can read and scan this list automatically.  Press the SPACEBAR to select the", bx + 10, by + 55, 520, 0x000000);
	text(cr, "highlighted tool.", bx + 10, by + 70, 300, 0x000000);
	draw_checkbox_sound(cr, bx + 10, by + 93, ease_read, hover == 940); ui_text_mn(cr, PFONT, "Always &read this section aloud", bx + 27, by + 90, 200, 0, 0, 0, 0, 1, false);
	draw_checkbox_sound(cr, bx + 218, by + 93, ease_scan, hover == 941); ui_text_mn(cr, PFONT, "Always &scan this section", bx + 235, by + 90, 200, 0, 0, 0, 0, 1, false);
	static const char *tn[4] = { "Start &Magnifier", "Start &Narrator", "Start On-Screen &Keyboard", "Set u&p High Contrast" };
	static const char *ti[4] = { "magnifier", "narrator", "osk", "contrast" };
	for (int i = 0; i < 4; i++) {
		double tx = bx + 22 + (i % 2) * 288, ty = by + 140 + (i / 2) * 40;
		ease_img(cr, ti[i], tx, ty - 4, 32);
		ui_text_mn(cr, "Segoe UI 11", tn[i], tx + 38, ty, 240, 0, hover == 942 + i ? 0.0 : 0, hover == 942 + i ? 0.4 : 0, hover == 942 + i ? 0.8 : 0, 1, false);
	}
	cairo_rectangle(cr, bx + 1, by + 124, bw - 1, 1); col(cr, 0xdddddd, 1); cairo_fill(cr);
	/* recommendation strip */
	cairo_rectangle(cr, bx, by + 238, bw + 1, 26); cairo_set_source_rgb(cr, 1, 1, 0.88); cairo_fill(cr);
	ease_img(cr, "bulb", bx + 8, by + 242, 16);
	text(cr, "Not sure where to start?", bx + 30, by + 243, 170, 0x000000);
	text(cr, "Get recommendations to make your computer easier to use", bx + 168, by + 243, 360, 0x0033cc);
	/* the settings list */
	ui_text(cr, "Segoe UI 11", "Explore all settings", bx, by + 286, 300, 0, 0, 0.2, 0.6, 1, false);
	text(cr, "When you select these settings, they will automatically start each time you log on.", bx, by + 308, 540, 0x000000);
	for (int i = 0; i < 7; i++) {
		double y = by + 336 + i * 49;
		ease_img(cr, ease_list[i].icon, bx + 6, y - 3, 32);
		text(cr, ease_list[i].title, bx + 52, y, 480, hover == 950 + i ? 0x0066cc : 0x0033cc);
		text(cr, ease_list[i].sub, bx + 52, y + 18, 480, 0x000000);
	}
	cairo_restore(cr);
	{ /* the scroll bar */
		double room = (H - TOP_H) - 32, th = fmax(room * (H - TOP_H) / (double)(H - TOP_H + EASE_MAX), 24);
		ui_scrollbar_v(cr, W - 17, TOP_H, H - TOP_H, (room - th) * ease_off / EASE_MAX, th, false);
	}
}
static int ease_hit(double x, double y) {
	if (ease_page >= 0) {
		if (inr(x, y, W - 249, H - 34, 73, 23)) return 507;
		if (inr(x, y, W - 169, H - 34, 73, 23)) return 508;
		if (inr(x, y, W - 89, H - 34, 73, 23)) return 509;
		for (int i = 0; i < 9 && epages[ease_page].opt[i].key; i++) if (inr(x, y, NAV_W + 25, TOP_H + 138 + i * 30, 560, 24)) return 960 + i;
		return -1;
	}
	y += ease_off;
	double bx = NAV_W + 23, by = TOP_H + 52;
	if (inr(x, y, bx + 10, by + 90, 200, 18)) return 940;
	if (inr(x, y, bx + 218, by + 90, 210, 18)) return 941;
	for (int i = 0; i < 4; i++) if (inr(x, y, bx + 22 + (i % 2) * 288, by + 136 + (i / 2) * 40, 260, 34)) return 942 + i;
	for (int i = 0; i < 7; i++) if (inr(x, y, bx + 52, by + 336 + i * 49, 420, 18)) return 950 + i;
	return -1;
}
static void ease_click(int h) {
	if (ease_page >= 0) {
		if (h >= 960 && h < 969) { ease_val[ease_page][h - 960] = !ease_val[ease_page][h - 960]; ease_dirty = true; }
		else if (h == 507) { if (ease_dirty) ease_save_page(ease_page); nav_back(); }
		else if (h == 508) { nav_back(); }
		else if (h == 509 && ease_dirty) ease_save_page(ease_page);
		return;
	}
	if (h >= 950 && h < 957) { ease_page = h - 950; ease_load_page(ease_page); nav_push(); return; }
	if (h == 940) ease_read = !ease_read;
	else if (h == 941) ease_scan = !ease_scan;
	else if (h == 942) run("kmag || kmagnifier || xzoom");
	else if (h == 943) run("orca || espeak-ng \"Narrator is not available\"");
	else if (h == 944) run("onboard || squeekboard || wvkbd-mobintl || florence");
	else if (h == 945) snprintf(note, sizeof note, "High Contrast: pick a high-contrast theme in Window Color and Appearance.");
}

static bool has_bar(void) { return page <= PAGE_COLOR || page == PAGE_EASE; }
static void nav_show(int pg, int ep) {
	page = pg; ease_page = ep;
	if (pg == PAGE_MAIN) xdg_toplevel_set_title(G.top, "Personalization");
	else if (pg == PAGE_WALL) xdg_toplevel_set_title(G.top, "Desktop Background");
	else if (pg == PAGE_COLOR) xdg_toplevel_set_title(G.top, "Window Color and Appearance");
	else if (pg == PAGE_EASE) { if (ep >= 0) ease_load_page(ep); xdg_toplevel_set_title(G.top, "Ease of Access Center"); }
	hover = -1;
	redraw();
}

/* ---------- hit testing ---------- */

static int hit(double x, double y) {
	if (has_bar() && y < TOP_H) {
		if (inr(x, y, 2, 1, 27, 27)) return 970;
		if (inr(x, y, 29, 1, 27, 27)) return 971;
		if (crumb_home.w > 0 && inr(x, y, crumb_home.x, crumb_home.y, crumb_home.w, crumb_home.h)) return 972;
	}
	if (page == PAGE_SOUND) return sound_hit(x, y);
	if (page == PAGE_APPEAR) return appear_hit(x, y);
	if (page == PAGE_EFFECTS) return effects_hit(x, y);
	if (page == PAGE_GLASS) return glass_hit(x, y);
	if (page == PAGE_MOUSE) return mouse_hit(x, y);
	if (page == PAGE_DISPLAY) return display_hit(x, y);
	if (page == PAGE_DISPKEEP) return displaykeep_hit(x, y);
	if (page == PAGE_DISPADV) return displayadv_hit(x, y);
	if (page == PAGE_ICONS || page == PAGE_DPI) return small_hit(x, y);
	if (page == PAGE_EASE) return ease_hit(x, y);
	if (page == PAGE_STYLE) return style_hit(x, y);
	if (page == PAGE_SAVER || page == PAGE_THEME) {
		if (inr(x, y, W - 249, H - 34, 73, 23)) return 507;
		if (inr(x, y, W - 169, H - 34, 73, 23)) return 508;
		if (inr(x, y, W - 89, H - 34, 73, 23)) return 509;
		if (page == PAGE_SAVER) {
			if (s_menu) { for (int i = 0; i < n_savers; i++) if (inr(x, y, 24, SV_COMBO_Y + 30 + i * 17, 199, 17)) return 520 + i; return s_menu ? 599 : -1; }
			if (inr(x, y, 24, SV_COMBO_Y + 6, 199, 23)) return 500;
			if (inr(x, y, 331, SV_COMBO_Y + 6, 86, 23)) return 502;
			if (inr(x, y, 97, SV_COMBO_Y + 39, 14, 10)) return 503;
			if (inr(x, y, 97, SV_COMBO_Y + 49.5, 14, 10)) return 504;
			if (inr(x, y, 188, SV_COMBO_Y + 40, 220, 18)) return 505;
			if (inr(x, y, 28, SV_COMBO_Y + 136, 160, 18)) return 506;
			return -1;
		}
		if (s_menu) { for (int i = 0; i < n_themes; i++) if (inr(x, y, 21, 114 + i * 17, 191, 17)) return 520 + i; return 599; }
		if (inr(x, y, 21, 90, 191, 23)) return 600;
		if (inr(x, y, 219, 90, 74, 23)) return 601;
		if (inr(x, y, 302, 90, 72, 23)) return 602;
		return -1;
	}
	if (page == PAGE_MAIN) {
		if (inr(x, y, 24, TOP_H + 36, 165, 20)) return 100;
		if (inr(x, y, 24, TOP_H + 61, 165, 20)) return 101;
		if (inr(x, y, 24, TOP_H + 86, 165, 20)) return 104;
		if (inr(x, y, 24, H - 70, 165, 20)) return 102;
		if (inr(x, y, 24, H - 45, 165, 20)) return 103;
		for (int i = 0; i < N_LINKS; i++)
			if (inr(x, y, NAV_W + 57, TOP_H + 54 + link_y(i), 360, 20)) return i;
		return -1;
	}
	if (page == PAGE_COLOR) {
		if (inr(x, y, W - 169, H - 34, 73, 23)) return 201;
		if (inr(x, y, W - 89, H - 34, 73, 23)) return 202;
		for (int i = 0; i < 8; i++) if (inr(x, y, CX + i * SW_PITCH, SW_Y - 4, 66, 94)) return 400 + i;
		if (inr(x, y, CX, TOP_H + 194, 200, 18)) return 420;
		if (inr(x, y, TRK_X - 8, int_y() - 12, TRK_W + 16, 24)) return 430;
		if (inr(x, y, CX, mix_y(), 200, 20)) return 410;
		if (inr(x, y, CX, (c_mixer ? slider_y(2) : mix_y()) + 40, 330, 18)) return 411;   /* Open classic appearance properties */
		if (inr(x, y, CX, (c_mixer ? slider_y(2) : mix_y()) + 62, 230, 18)) return 412;   /* Advanced glass and taskbar settings */
		if (c_mixer) for (int i = 0; i < 3; i++) if (inr(x, y, TRK_X - 8, slider_y(i) - 12, TRK_W + 16, 24)) return 431 + i;
		return -1;
	}
	double bx = GRID_X + 57, by = TOP_H + 92;
	if (inr(x, y, bx, by, 248, 22)) return 199;
	if (inr(x, y, bx + 260, by - 1, 77, 23)) return 200;
	if (inr(x, y, W - 169, H - 34, 73, 23)) return 201;
	if (inr(x, y, W - 89, H - 34, 73, 23)) return 202;
	if (loc_open) { for (int k = 0; k < 8; k++) if (inr(x, y, bx, by + 22 + k * 17, 248, 17)) return 700 + k; return 799; }
	for (int i = 0; i < 5; i++) if (inr(x, y, GRID_X + i * 113 - 4, GRID_Y + GRID_H + 36, 100, 56)) return 210 + i;
	if (inr(x, y, GRID_X, GRID_Y, GRID_W - 18, GRID_H)) {
		double ly = y - GRID_Y + scroll_px;
		for (int r_ = 0; r_ < n_prows; r_++) if (!prows[r_].hdr && ly >= prows[r_].y && ly < prows[r_].y + prows[r_].h) { int c = (int)((x - GRID_X - 4) / CELL_PW); if (c >= 0 && c < prows[r_].n) return 300 + prows[r_].first + c; }
	}
	return -1;
}

/* ---------- buffers ---------- */

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) {
	struct buf *buf = data;
	wl_buffer_destroy(b);
	munmap(buf->data, buf->size);
	free(buf);
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void redraw(void) {
	if (!G.configured) return;
	int stride = W * 4;
	size_t size = (size_t)stride * H;
	int fd = memfd_create("wayhorn-personalize", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, W, H, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	struct buf *buf = calloc(1, sizeof *buf);
	buf->data = data; buf->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, buf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, W, H, stride);
	cairo_t *cr = cairo_create(cs);
	draw(cr);
	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);
	wl_surface_attach(G.surface, wb, 0, 0);
	wl_surface_damage_buffer(G.surface, 0, 0, W, H);
	wl_surface_commit(G.surface);
}

/* ---------- actions ---------- */

static void run(const char *cmd) {
	if (fork() == 0) { setsid(); execlp("sh", "sh", "-c", cmd, (char *)NULL); _exit(127); }
}

static void goto_wall(void) {
	page = PAGE_WALL;
	read_old();
	load_location();
	xdg_toplevel_set_title(G.top, "Desktop Background");
	nav_push();
}

static void goto_color(void) {
	page = PAGE_COLOR;
	app_read();
	xdg_toplevel_set_title(G.top, "Window Color and Appearance");
	nav_push();
}

static void slider_set(int id, double x) {
	double v = page == PAGE_GLASS ? (x - GL_TRK_X) / GL_TRK_W : (id >= 434 ? (x - TRK2_X) / TRK2_W : (x - TRK_X) / TRK_W);
	v = v < 0 ? 0 : v > 1 ? 1 : v;
	if (id == 434) c_wop = v; else if (id == 435) c_refl = v; else if (id == 436) c_sop = v; else if (id == 437) c_blur = v; else if (id == 438) c_sblur = v; else if (id == 439) c_bar = v;
	else if (id == 430) c_int = v;
	else { if (id == 431) c_h = v; else if (id == 432) c_s = v; else c_v = v; c_sel = -1; }
	app_write();
}

static void choose(int i) {
	selected = i;
	write_cfg(wps[i].path, pos_mode);          /* live preview: the wallpaper client reloads within a second */
}

static void browse(void) {
	FILE *p = popen("zenity --file-selection --title='Browse' --file-filter='Pictures | *.jpg *.jpeg *.png' 2>/dev/null", "r");
	if (!p) return;
	char path[900] = "";
	if (fgets(path, sizeof path, p)) {
		path[strcspn(path, "\r\n")] = 0;
		if (path[0]) { add_wp(path); if (n_wps) choose(n_wps - 1); }
	}
	pclose(p);
}

/* ---------- the address bar's drop-downs ----------
 * As in Vista the arrow before a crumb lists what is below the crumb to its left; the first one lists the top level. */
struct ddi { char label[96], cmd[300]; int link; bool en, cur; };
static struct ddi dd[40];
static void dd_add(const char *label, const char *cmd, int link, bool en) {
	if (dd_n >= 40) return;
	struct ddi *d = &dd[dd_n++]; snprintf(d->label, sizeof d->label, "%s", label); snprintf(d->cmd, sizeof d->cmd, "%s", cmd); d->link = link; d->en = en; d->cur = false;
}
static void dd_open(int ai) {
	dd_n = 0; dd_scroll = 0;
	if (ai == 0) {
		struct passwd *pw = getpwuid(getuid()); char nm[64] = "Home"; if (pw) { snprintf(nm, sizeof nm, "%s", pw->pw_name); nm[0] = toupper((unsigned char)nm[0]); }
		dd_add("Desktop", "wayhorn-explorer ~/Desktop", -1, true); dd_add(nm, "wayhorn-explorer ~", -1, true); dd_add("Computer", "wayhorn-explorer computer:", -1, true);
		dd_add("Control Panel", "wayhorn-explorer --controlpanel", -1, true); dd_add("Recycle Bin", "wayhorn-explorer ~/.local/share/Trash/files", -1, true);
	} else if (ai <= pc_np) {
		const char *pl = pc_parts[ai - 1];
		if (!strcmp(pl, "Control Panel")) { for (int i = 0; i < N_CPAPPS; i++) dd_add(cpapps[i].label, cpapps[i].cmd ? cpapps[i].cmd : "", -1, cpapps[i].cmd != NULL); }
		else if (!strcmp(pl, "Personalization")) { for (int i = 0; i < N_LINKS; i++) dd_add(links[i].title, "", i, links[i].cmd != NULL); }
		else if (!strcmp(pl, "Ease of Access")) dd_add("Ease of Access Center", "wayhorn-personalize --page ease", -1, true);
	}
	for (int i = 0; i < dd_n; i++) dd[i].cur = ai < pc_np && !strcmp(dd[i].label, pc_parts[ai]);
	dd_for = dd_n ? ai : -1;
}
static struct rect dd_rect(int *vis) {
	struct rect a = pc_arrow[dd_for >= 0 ? dd_for : 0];
	double w = 130; for (int i = 0; i < dd_n; i++) w = fmax(w, ui_text_width(dd[i].cur ? ui_font_bold : PFONT, dd[i].label) + 66);
	double y = a.y + a.h + 1; int fit = (int)((H - y - 8) / 22); if (fit < 1) fit = 1;
	*vis = dd_n < fit ? dd_n : fit;
	return (struct rect){ fmin(a.x, W - w - 4), y, w, *vis * 22 + 6 };
}
static void dd_draw(cairo_t *cr) {
	int vis; struct rect r = dd_rect(&vis);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.18); cairo_rectangle(cr, r.x + 2, r.y + 2, r.w, r.h); cairo_fill(cr);
	cairo_set_source_rgb(cr, 150 / 255.0, 150 / 255.0, 150 / 255.0); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr);
	ui_set_face(cr); cairo_rectangle(cr, r.x + 1, r.y + 1, r.w - 2, r.h - 2); cairo_fill(cr);
	cairo_set_source_rgb(cr, 227 / 255.0, 227 / 255.0, 227 / 255.0); cairo_rectangle(cr, r.x + 28, r.y + 2, 1, r.h - 4); cairo_fill(cr);          /* the gutter line */
	for (int k = 0; k < vis; k++) {
		int i = dd_scroll + k; double ry = r.y + 3 + k * 22;
		bool hot = dd[i].en && inr(px, py, r.x + 2, ry, r.w - 4, 22);
		if (hot) ui_glass_hover(cr, r.x + 2, ry, r.w - 4, 22, 2, 0);
		double g = dd[i].en ? 0 : 0.55;
		ui_text(cr, dd[i].cur ? ui_font_bold : PFONT, dd[i].label, r.x + 36, ry + 3, r.w - 44, 0, g, g, g, 1, false);
	}
	if (dd_scroll > 0) { cairo_set_source_rgb(cr, 0.3, 0.3, 0.3); cairo_move_to(cr, r.x + r.w - 14, r.y + 8); cairo_line_to(cr, r.x + r.w - 8, r.y + 8); cairo_line_to(cr, r.x + r.w - 11, r.y + 4); cairo_fill(cr); }
	if (dd_scroll + vis < dd_n) { cairo_set_source_rgb(cr, 0.3, 0.3, 0.3); cairo_move_to(cr, r.x + r.w - 14, r.y + r.h - 8); cairo_line_to(cr, r.x + r.w - 8, r.y + r.h - 8); cairo_line_to(cr, r.x + r.w - 11, r.y + r.h - 4); cairo_fill(cr); }
}
static void activate_link(int h) {
	if (!links[h].cmd) snprintf(note, sizeof note, "%s is not available yet.", links[h].title);
	else if (!strcmp(links[h].cmd, "@wall")) goto_wall();
	else if (!strcmp(links[h].cmd, "@color")) goto_color();
	else { note[0] = 0; run(links[h].cmd); }
}
static void dd_click(void) {
	int vis; struct rect r = dd_rect(&vis);
	int pick = -1;
	if (inr(px, py, r.x, r.y, r.w, r.h)) { int k = (int)((py - r.y - 3) / 22); if (k >= 0 && k < vis && dd[dd_scroll + k].en) pick = dd_scroll + k; }
	if (pick < 0 && inr(px, py, r.x, r.y, r.w, r.h)) return;           /* a click on a disabled row or the border keeps the menu open */
	dd_for = -1;
	if (pick < 0) return;
	if (dd[pick].link >= 0) activate_link(dd[pick].link);
	else if (!strcmp(dd[pick].cmd, "@system")) run("wayhorn-explorer --system");
	else if (dd[pick].cmd[0]) run(dd[pick].cmd);
}

static void click(void) {
	if (dd_for >= 0) { dd_click(); return; }
	if (has_bar() && py < TOP_H) {
		for (int i = 0; i < 6; i++) if (pc_arrow[i].w > 0 && inr(px, py, pc_arrow[i].x, pc_arrow[i].y, pc_arrow[i].w, pc_arrow[i].h)) { dd_open(i); return; }
		if (pc_cp.w > 0 && inr(px, py, pc_cp.x, pc_cp.y, pc_cp.w, pc_cp.h)) { run("wayhorn-explorer --controlpanel"); return; }          /* "Control Panel" leads to the Control Panel */
	}
	int h = hit(px, py);
	if (h == 970) { nav_back(); return; }
	if (h == 971) { nav_fwd(); return; }
	if (h == 972) { nav_home(); return; }
	if (page == PAGE_SAVER) {
		if (s_menu) {
			s_menu = false;
			if (h >= 520 && h < 520 + n_savers) { snprintf(s_saver, sizeof s_saver, "%s", savers[h - 520].id); s_dirty = true; s_t0 = mono(); }
			return;
		}
		if (h == 500) s_menu = true;
		else if (h == 502) { char c[96]; snprintf(c, sizeof c, "wayhorn-screensaver --preview %s", s_saver); run(c); }
		else if (h == 503 && s_wait < 999) { s_wait++; s_dirty = true; }
		else if (h == 504 && s_wait > 1) { s_wait--; s_dirty = true; }
		else if (h == 505) { s_logon = !s_logon; s_dirty = true; }
		else if (h == 506) run("kcmshell6 kcm_powerdevilprofilesconfig || systemsettings kcm_powerdevilprofilesconfig || gnome-control-center power");
		else if (h == 507) { ss_write(); G.running = false; }
		else if (h == 508) G.running = false;
		else if (h == 509 && s_dirty) ss_write();
		return;
	}
	if (page == PAGE_SOUND) { sound_click(h); return; }
	if (page == PAGE_APPEAR) { appear_click(h); return; }
	if (page == PAGE_EFFECTS) { effects_click(h); return; }
	if (page == PAGE_GLASS) { glass_click(h, px); return; }
	if (page == PAGE_MOUSE) { mouse_click(h); return; }
	if (page == PAGE_DISPLAY) { display_click(h); return; }
	if (page == PAGE_DISPKEEP) { displaykeep_click(h); return; }
	if (page == PAGE_DISPADV) { displayadv_click(h); return; }
	if (page == PAGE_ICONS || page == PAGE_DPI) { small_click(h); return; }
	if (page == PAGE_EASE) { ease_click(h); return; }
	if (page == PAGE_STYLE) { style_click(h); return; }
	if (page == PAGE_THEME) {
		if (s_menu) {
			s_menu = false;
			if (h >= 520 && h < 520 + n_themes) { t_sel = h - 520; theme_preview_load(); t_msg[0] = 0; }
			return;
		}
		if (h == 600) s_menu = true;
		else if (h == 601) { /* Save As: ask for a name, then save what is in force now */
			FILE *pp = popen("zenity --entry --title='Save Theme As' --text='Theme name:' 2>/dev/null", "r");
			char name[80] = "";
			if (pp) { if (fgets(name, sizeof name, pp)) name[strcspn(name, "\r\n/")] = 0; pclose(pp); }
			if (name[0]) { struct theme t; theme_capture(&t, name); theme_save_file(&t); themes_load(); for (int i = 0; i < n_themes; i++) if (!strcmp(themes[i].name, name)) t_sel = i; theme_preview_load(); snprintf(t_msg, sizeof t_msg, "Saved the theme \"%s\".", name); }
		}
		else if (h == 602 && t_sel >= 3) {
			char d[600], p[800];
			theme_dir(d, sizeof d);
			snprintf(p, sizeof p, "%s/%s.theme", d, themes[t_sel].name);
			unlink(p);
			themes_load(); t_sel = 0; theme_preview_load(); snprintf(t_msg, sizeof t_msg, "Theme deleted.");
		}
		else if (h == 507 || h == 509) { theme_apply(&themes[t_sel]); snprintf(t_msg, sizeof t_msg, "Applied \"%s\".", themes[t_sel].name); if (h == 507) G.running = false; }
		else if (h == 508) G.running = false;
		return;
	}
	if (page == PAGE_MAIN) {
		if (h == 100) run("wayhorn-personalize --page icons");
		else if (h == 101) run("wayhorn-uac --message 'DPI Scaling Control Panel' --program 'Microsoft Windows' | grep -q OK && wayhorn-personalize --page dpi");
		else if (h == 102) run("wayhorn-taskprops");
		else if (h == 103) run("wayhorn-personalize --page ease");
		else if (h == 104) run("wayhorn-personalize --page style");
		else if (h >= 0 && h < N_LINKS) {
			activate_link(h);
		}
		return;
	}
	if (page == PAGE_COLOR) {
		if (h >= 400 && h < 408) { c_sel = h - 400; c_h = presets[c_sel].h; c_s = presets[c_sel].s; c_v = presets[c_sel].v; app_write(); }
		else if (h == 420) { c_transp = !c_transp; app_write(); }
		else if (h == 410) c_mixer = !c_mixer;
		else if (h == 411) run("wayhorn-personalize --page appearance");
		else if (h == 412) run("wayhorn-personalize --page glass");
		else if (h >= 430 && h <= 433) { c_drag = h; slider_set(h, px); }
		else if (h == 201) G.running = false;
		else if (h == 202) { app_restore(); G.running = false; }
		return;
	}
	if (loc_open) { loc_open = false; if (h >= 700 && h < 708) { static const int map[8] = { 0, 4, 4, 4, 1, 1, 1, 3 }; loc_pick = h - 700; int nl = map[h - 700]; if (nl != location || nl > 1) { location = nl == 3 ? 2 : nl; load_location(); } } return; }
	if (h == 199) { loc_open = true; loc_hover = -1; }
	else if (h == 200) browse();
	else if (h == 201) G.running = false;                       /* OK keeps what the preview already applied */
	else if (h == 202) { restore_old(); G.running = false; }
	else if (h >= 210 && h <= 214) { pos_mode = h - 210; if (selected >= 0) write_cfg(wps[selected].path, pos_mode); }
	else if (h >= 300) choose(h - 300);
}

/* ---------- input ---------- */

static struct xkb_context *xkb_ctx;
static struct xkb_keymap *xkb_map;
static struct xkb_state *xkb_st;

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) {
			if (xkb_st) xkb_state_unref(xkb_st);
			if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
			xkb_st = xkb_map ? xkb_state_new(xkb_map) : NULL;
			munmap(map, size);
		}
	}
	close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)sf; (void)keys; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
	(void)d; (void)k; (void)s;
	if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp);
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; (void)r; (void)del; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	if (has_bar() && (sym == XKB_KEY_BackSpace || (sym == XKB_KEY_Left && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0))) { nav_back(); return; }
	if (has_bar() && sym == XKB_KEY_Right && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0) { nav_fwd(); return; }
	if (dd_for >= 0) { if (sym == XKB_KEY_Escape) dd_for = -1; redraw(); return; }
	if (sound_key(sym)) { redraw(); return; }
	if (mouse_key(sym)) { redraw(); return; }
	if (sym == XKB_KEY_Escape && s_menu) { s_menu = false; redraw(); return; }
	if (page == PAGE_SAVER && (sym == XKB_KEY_Up || sym == XKB_KEY_Down)) { s_wait += sym == XKB_KEY_Up ? 1 : -1; if (s_wait < 1) s_wait = 1; if (s_wait > 999) s_wait = 999; s_dirty = true; redraw(); return; }
	if (sym == XKB_KEY_Escape) {
		if (page == PAGE_WALL) restore_old();
		if (page == PAGE_COLOR) app_restore();
		G.running = false;
	} else if (page == PAGE_WALL && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter)) G.running = false;
}
static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key,
	.modifiers = kb_mods, .repeat_info = kb_repeat,
};

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; px = py = -1; hover = -1; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (c_drag >= 0) { slider_set(c_drag, px); redraw(); return; }
	if (mouse_motion(px)) { redraw(); return; }
	if (display_motion(px, py)) { redraw(); return; }
	if (dd_for >= 0) { redraw(); return; }
	int h = hit(px, py);
	if (h != hover) { hover = h; redraw(); }
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button == BTN_LEFT) pressed_btn = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED) { c_drag = -1; mo_drag = -1; display_release(); redraw(); return; }
	if (button != BTN_LEFT || state != WL_POINTER_BUTTON_STATE_PRESSED) return;
	click();
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && sound_wheel(wl_fixed_to_double(v))) { redraw(); return; }
	if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && mouse_wheel(wl_fixed_to_double(v))) { redraw(); return; }
	if (dd_for >= 0 && axis == WL_POINTER_AXIS_VERTICAL_SCROLL) { int vis; dd_rect(&vis); dd_scroll += wl_fixed_to_double(v) > 0 ? 1 : -1; if (dd_scroll > dd_n - vis) dd_scroll = dd_n - vis; if (dd_scroll < 0) dd_scroll = 0; redraw(); return; }
	if (page == PAGE_SAVER && axis == WL_POINTER_AXIS_VERTICAL_SCROLL) { s_wait += wl_fixed_to_double(v) > 0 ? -1 : 1; if (s_wait < 1) s_wait = 1; if (s_wait > 999) s_wait = 999; s_dirty = true; redraw(); return; }
	if (page == PAGE_EASE && axis == WL_POINTER_AXIS_VERTICAL_SCROLL) { ease_off += wl_fixed_to_double(v) > 0 ? 40 : -40; if (ease_off < 0) ease_off = 0; if (ease_off > EASE_MAX) ease_off = EASE_MAX; redraw(); return; }
	if (page != PAGE_WALL || axis != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
	scroll_px += wl_fixed_to_double(v) > 0 ? 44 : -44; double mx_ = list_h > GRID_H ? list_h - GRID_H : 0; if (scroll_px > mx_) scroll_px = mx_; if (scroll_px < 0) scroll_px = 0;
	redraw();
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button, .axis = ptr_axis,
	.frame = ptr_frame, .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete,
};

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) { G.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(G.pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) { G.keyboard = wl_seat_get_keyboard(seat); wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
	(void)d;
	xdg_surface_ack_configure(xs, serial);
	G.configured = true;
	redraw();
}
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) { (void)d; (void)t; (void)w; (void)h; (void)s; }
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; if (page == PAGE_WALL) restore_old(); if (page == PAGE_COLOR) app_restore(); G.running = false; }
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) {
		G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5);
		wl_seat_add_listener(G.seat, &seat_listener, NULL);
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int main(int argc, char **argv) {
	ui_init();
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);

	G.surface = wl_compositor_create_surface(G.compositor);
	G.xsurf = xdg_wm_base_get_xdg_surface(G.wm, G.surface);
	xdg_surface_add_listener(G.xsurf, &xs_listener, NULL);
	G.top = xdg_surface_get_toplevel(G.xsurf);
	xdg_toplevel_add_listener(G.top, &top_listener, NULL);
	xdg_toplevel_set_title(G.top, "Personalization");
	xdg_toplevel_set_app_id(G.top, "wayhorn-personalize");
	xdg_toplevel_set_min_size(G.top, W, H);
	xdg_toplevel_set_max_size(G.top, W, H);
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "screensaver")) { W = 450; H = 472; goto_saver(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "style")) { W = 460; H = 520; goto_style(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "theme")) { W = 392; H = 420; goto_theme(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "sound")) { W = 395; H = 423; goto_sound(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "appearance")) { W = 395; H = 423; goto_appear(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "effects")) { W = 402; H = 141; goto_effects(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "glass")) { W = 404; H = 352; goto_glass(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "mouse")) { W = 395; H = 423; goto_mouse(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "icons")) { W = 395; H = 372; goto_icons(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "dpi")) { W = 392; H = 330; goto_dpi(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "ease")) { W = 806; H = 595; goto_ease(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "display")) { W = 461; H = 444; goto_display(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "displaykeep")) { W = 350; H = 137; goto_displaykeep(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "displayadv")) { W = 402; H = 421; goto_displayadv(argc > 3 ? argv[3] : ""); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "wallpaper")) goto_wall();
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "color")) goto_color();
	wl_surface_commit(G.surface);

	G.running = true;
	while (G.running) {    /* the screen saver preview moves: that page repaints every 60 ms */
		wl_display_flush(G.display);
		while (wl_display_prepare_read(G.display) != 0) wl_display_dispatch_pending(G.display);
		struct pollfd pfd = { wl_display_get_fd(G.display), POLLIN, 0 };
		bool ticking = page == PAGE_DISPKEEP || (page == PAGE_DISPLAY && d_keep_pid);   /* the keep box counts down; Display Settings waits for it */
		if (poll(&pfd, 1, page == PAGE_SAVER ? 60 : ticking ? 250 : -1) > 0) { if (wl_display_read_events(G.display) < 0) break; }
		else { wl_display_cancel_read(G.display); if (page == PAGE_SAVER) redraw(); }
		if (page == PAGE_DISPKEEP) { displaykeep_tick(); redraw(); }
		else if (page == PAGE_DISPLAY && d_keep_pid) { display_tick(); redraw(); }
		if (wl_display_dispatch_pending(G.display) < 0) break;
	}
	return exit_code;
}
