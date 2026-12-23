/* wayhorn-gadgets: the Gadget Gallery, an ordinary window (xdg-toplevel) so the compositor gives it the
 * Aero glass frame and a taskbar button. The client area is transparent and the glass shows through,
 * like Vista's. Layout measured on a real Vista: 668x310 client area, a pager and search box on top,
 * a grid of 100x100 cells (104 px pitch, 6 per row) with the gadget icon and name, and a footer.
 *
 * Select with a click or the arrow keys; double-click or Enter adds the gadget to the sidebar by
 * writing ~/.config/wayhorn/sidebar, which the running sidebar picks up. Esc closes. */
#define _GNU_SOURCE
#include <cairo.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "gplugin.h"
#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#define W_CONTENT 668
#define H_CONTENT 310
#define CELL      100
#define PITCH     104
#define GRID_X    16
#define GRID_Y    51
#define COLS      6

struct item {
	const char *id;        /* name in the sidebar config; NULL: not implemented here */
	const char *label;
	const char *icon;      /* art file under sidebar/icons (built-in gadgets) */
	const char *ver, *desc;
	bool live;             /* Microsoft's "Windows Live" logo instead of "Windows" in the details */
	const char *maker, *copy, *url;
	char iconpath[600];    /* an add-on gadget's own icon */
};

/* Vista's gallery order (alphabetical); Contacts, Currency and Stocks are shown but cannot be added, because this sidebar does not implement
 * them. The texts are the ones Vista's gallery shows in its details pane. */
#define MS "Microsoft Corporation"
#define MSC "\xc2\xa9 2006"
#define MSU "www.gallery.microsoft.com"
static const struct item builtin[] = {
	{ "calendar", "Calendar", "calendar", "1.1.0.0", "Browse the days of the calendar.", false, MS, MSC, MSU, "" },
	{ "clock", "Clock", "clock", "1.0.0.0", "Watch the clock in your own time zone or any city in the world.", false, MS, MSC, MSU, "" },
	{ NULL, "Contacts", "contacts", "1.1.0.0", "See a list of Windows contacts, search for a contact, or select a contact to see e-mail address and phone numbers.", false, MS, MSC, MSU, "" },
	{ "cpu", "CPU Meter", "cpu", "1.0.0.0", "See the current computer CPU and system memory (RAM).", false, MS, MSC, MSU, "" },
	{ NULL, "Currency", "currency", "1.0.0.0", "Convert from one currency to another.", true, MS, MSC, MSU, "" },
	{ "disk", "Drive Meter", "drivemeter", "1.0.0.0", "See how full your disks are.", false, "Wayhorn", "\xc2\xa9 2026", "", "" },
	{ "feed", "Feed Headlines", "rssfeeds", "1.1.0.0", "Track the latest news, sports, and entertainment headlines.", false, MS, MSC, MSU, "" },
	{ "notes", "Notes", "notes", "1.0.0.0", "Capture ideas, notes, and reminders in a quick and easy way.", false, MS, MSC, MSU, "" },
	{ "puzzle", "Picture Puzzle", "picturepuzzle", "1.0.0.0", "Move the pieces of the puzzle and try to put them in order.", false, MS, MSC, MSU, "" },
	{ "slideshow", "Slide Show", "slideshow", "1.0.0.0", "Show a continuous slide show of your pictures.", false, MS, MSC, MSU, "" },
	{ NULL, "Stocks", "stocks", "1.1.0.0", "Monitor your favorite stocks.", true, MS, MSC, MSU, "" },
	{ "weather", "Weather", "weather", "1.1.0.0", "See what the weather looks like around the world.", false, MS, MSC, MSU, "" },
};
#define MAX_ITEMS 64
static struct item items[MAX_ITEMS];
static int n_items;
#define N_ITEMS n_items
#define PER_PAGE (COLS * 2)
static int page;
static struct gplug plugs[GPLUG_MAX];
static int cmp_items(const void *a, const void *b) { return strcasecmp(((const struct item *)a)->label, ((const struct item *)b)->label); }
static void items_init(void) {                       /* the built-in gadgets and every add-on found in the gadget folders, alphabetically */
	for (size_t i = 0; i < sizeof builtin / sizeof *builtin; i++) items[n_items++] = builtin[i];
	int np = gplug_scan(plugs, GPLUG_MAX);
	for (int i = 0; i < np && n_items < MAX_ITEMS; i++) {
		struct item *it = &items[n_items++]; memset(it, 0, sizeof *it);
		it->id = plugs[i].id; it->label = plugs[i].name; it->icon = ""; it->ver = plugs[i].version; it->desc = plugs[i].desc;
		it->maker = plugs[i].author; it->copy = plugs[i].copyright; it->url = plugs[i].url; snprintf(it->iconpath, sizeof it->iconpath, "%s", plugs[i].icon);
	}
	qsort(items, n_items, sizeof *items, cmp_items);
}
static int n_pages(void) { return (n_items + PER_PAGE - 1) / PER_PAGE; }

static struct {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_data_device_manager *ddm;
	struct wl_data_device *ddev;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct xdg_wm_base *wm;
	struct wl_surface *surface;
	struct xdg_surface *xsurf;
	struct xdg_toplevel *top;
	bool configured, running;
	int w, h;
} G;

static int selected = 0, hovered = -1;
static double px = -1, py = -1;
static uint32_t last_click_time;
static int last_click_item = -1;
static bool pressed;                 /* the left button is down on a gadget: moving far enough starts a drag */
static int press_item = -1;
static double press_x, press_y;
static uint32_t press_serial;
static struct wl_data_source *drag_src;
static char drag_id[64];
static bool details;        /* "Show details" (kept for the look; no detail pane yet) */

/* ---------- sidebar config ---------- */

static void config_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/sidebar", home ? home : ".");
}

static bool in_config(const char *id) {
	char path[512], line[128];
	config_path(path, sizeof path);
	FILE *f = fopen(path, "r");
	if (!f) return !strcmp(id, "clock") || !strcmp(id, "feed") || !strcmp(id, "slideshow"); /* the defaults */
	bool found = false;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strcmp(line, id)) found = true;
	}
	fclose(f);
	return found;
}

static void add_to_sidebar(const char *id) {
	if (in_config(id)) return;
	char path[512], dir[512], parent[512], line[128];
	config_path(path, sizeof path);
	char lines[16][128];
	int n = 0;
	FILE *f = fopen(path, "r");
	if (f) {
		while (n < 15 && fgets(line, sizeof line, f)) {
			line[strcspn(line, "\r\n")] = 0;
			if (*line) snprintf(lines[n++], sizeof lines[0], "%s", line);
		}
		fclose(f);
	} else {
		snprintf(lines[n++], sizeof lines[0], "clock");
		snprintf(lines[n++], sizeof lines[0], "feed");
		snprintf(lines[n++], sizeof lines[0], "slideshow");
	}
	snprintf(lines[n++], sizeof lines[0], "%s", id);
	snprintf(dir, sizeof dir, "%s", path);
	*strrchr(dir, '/') = 0;
	snprintf(parent, sizeof parent, "%s", dir);
	*strrchr(parent, '/') = 0;
	mkdir(parent, 0755);
	mkdir(dir, 0755);
	f = fopen(path, "w");
	if (!f) return;
	for (int i = 0; i < n; i++) fprintf(f, "%s\n", lines[i]);
	fclose(f);
}

/* ---------- drawing ---------- */

static cairo_surface_t *icon_art(const char *name) {
	static struct { char n[48]; cairo_surface_t *s; } cache[16];
	static int cnt;
	for (int i = 0; i < cnt; i++) if (!strcmp(cache[i].n, name)) return cache[i].s;
	char path[1100];
	snprintf(path, sizeof path, "%s/sidebar/icons/%s.png", ui_assets_dir(), name);
	cairo_surface_t *s = cairo_image_surface_create_from_png(path);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (cnt < 16) { snprintf(cache[cnt].n, sizeof cache[cnt].n, "%s", name); cache[cnt++].s = s; }
	return s;
}

static cairo_surface_t *icon_for(const struct item *it) {
	if (!it->iconpath[0]) return icon_art(it->icon);
	static struct { char p[600]; cairo_surface_t *s; } cache[GPLUG_MAX]; static int cnt;
	for (int i = 0; i < cnt; i++) if (!strcmp(cache[i].p, it->iconpath)) return cache[i].s;
	cairo_surface_t *s = cairo_image_surface_create_from_png(it->iconpath);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (cnt < GPLUG_MAX) { snprintf(cache[cnt].p, sizeof cache[cnt].p, "%s", it->iconpath); cache[cnt++].s = s; }
	return s;
}
static cairo_surface_t *gal_logo(bool live) {
	static cairo_surface_t *w, *l; static bool tried;
	if (!tried) { tried = true; char p[1100]; snprintf(p, sizeof p, "%s/sidebar/gal_logo_windows.png", ui_assets_dir()); w = cairo_image_surface_create_from_png(p); if (cairo_surface_status(w) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(w); w = NULL; }
		snprintf(p, sizeof p, "%s/sidebar/gal_logo_live.png", ui_assets_dir()); l = cairo_image_surface_create_from_png(p); if (cairo_surface_status(l) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(l); l = NULL; } }
	return live ? l : w;
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

static void cell_rect(int i, double *x, double *y) {
	int k = i - page * PER_PAGE;
	*x = GRID_X + (k % COLS) * PITCH;
	*y = GRID_Y + (k / COLS) * PITCH;
}

static int item_at(double x, double y) {
	for (int i = page * PER_PAGE; i < N_ITEMS && i < (page + 1) * PER_PAGE; i++) {
		double cx, cy;
		cell_rect(i, &cx, &cy);
		if (x >= cx && x < cx + CELL && y >= cy && y < cy + CELL) return i;
	}
	return -1;
}

/* a glassy round pager button */
static void round_button(cairo_t *cr, double cx, double cy, bool left, bool en) {
	cairo_pattern_t *g = cairo_pattern_create_linear(0, cy - 10, 0, cy + 10);
	cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.80);
	cairo_pattern_add_color_stop_rgba(g, 1, 0.72, 0.80, 0.88, 0.70);
	cairo_new_path(cr);
	cairo_arc(cr, cx, cy, 10, 0, 2 * M_PI);
	cairo_set_source(cr, g);
	cairo_fill_preserve(cr);
	cairo_pattern_destroy(g);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.9);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	if (en) cairo_set_source_rgba(cr, 0.12, 0.30, 0.65, 1); else cairo_set_source_rgba(cr, 0.55, 0.62, 0.70, 1);
	double d = left ? -1 : 1;
	cairo_move_to(cr, cx - d * 2.5, cy - 4.5);
	cairo_line_to(cr, cx + d * 3.0, cy);
	cairo_line_to(cr, cx - d * 2.5, cy + 4.5);
	cairo_close_path(cr);
	cairo_fill(cr);
}

/* the details pane (measured on Vista's gallery): the gadget's name and version in a large face, its description, and its maker at the right */
static void draw_details_impl(cairo_t *cr) {
	if (selected < 0 || selected >= N_ITEMS) return;
	const struct item *it = &items[selected];
	char head[160], font[96], base[80]; snprintf(head, sizeof head, "%s %s", it->label, it->ver);
	snprintf(base, sizeof base, "%s", ui_font); char *sp = strrchr(base, ' '); if (sp) *sp = 0; snprintf(font, sizeof font, "%s 12", base);
	ui_text(cr, font, head, 16, 288, 410, 0, 0.02, 0.04, 0.08, 1, false);
	ui_text(cr, ui_font, it->desc, 16, 308, 410, 0, 0.02, 0.04, 0.08, 1, false);
	cairo_surface_t *lg = it->maker && !strcmp(it->maker, MS) ? gal_logo(it->live) : NULL;
	if (lg) { cairo_set_source_surface(cr, lg, 448, 314); cairo_paint(cr); }
	char sz10[96]; snprintf(sz10, sizeof sz10, "%s 10", base);
	ui_text(cr, sz10, it->maker ? it->maker : "", lg ? 503 : 448, 309, 160, 0, 0.02, 0.04, 0.08, 1, false);
	ui_text(cr, ui_font, it->copy ? it->copy : "", lg ? 503 : 448, 324, 160, 0, 0.02, 0.04, 0.08, 1, false);
	if (it->url && *it->url) ui_text(cr, ui_font, it->url, lg ? 503 : 448, 340, 160, 0, 0.0, 0.40, 0.80, 1, false);
}

static void resize_window(void);
static int cur_h(void) { return details ? H_CONTENT + 100 : H_CONTENT; }
static void draw_details(cairo_t *cr) { draw_details_impl(cr); }
static void draw(cairo_t *cr) {
	double dy = details ? 100 : 0;
	/* the footer is a darker blue band in Vista's gallery */
	{
		cairo_pattern_t *fb = cairo_pattern_create_linear(0, 275 + dy, 0, 310 + dy);
		cairo_pattern_add_color_stop_rgba(fb, 0, 0.05, 0.22, 0.42, 0.10);
		cairo_pattern_add_color_stop_rgba(fb, 1, 0.03, 0.16, 0.34, 0.38);
		cairo_set_source(cr, fb);
		cairo_rectangle(cr, 0, 275 + dy, 684 - 16, 35);
		cairo_fill(cr);
		cairo_pattern_destroy(fb);
	}
	/* the two light lines of Vista's gallery: under the toolbar and above the footer */
	cairo_set_source_rgba(cr, 1, 1, 1, 0.55);
	cairo_rectangle(cr, 0, 40, 684 - 16, 1); cairo_fill(cr);
	cairo_set_source_rgba(cr, 0.45, 0.60, 0.65, 0.35);
	cairo_rectangle(cr, 0, 41, 684 - 16, 1); cairo_fill(cr);
	for (int k = 0; k < (details ? 2 : 1); k++) {
		cairo_set_source_rgba(cr, 1, 1, 1, 0.55);
		cairo_rectangle(cr, 0, 274 + k * dy, 684 - 16, 1); cairo_fill(cr);
		cairo_set_source_rgba(cr, 0.45, 0.60, 0.65, 0.35);
		cairo_rectangle(cr, 0, 275 + k * dy, 684 - 16, 1); cairo_fill(cr);
	}
	if (details) draw_details(cr);

	/* pager: the arrows and the text sit in a pill */
	rounded(cr, 1.5, 8.5, 134, 21, 10.5);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.28);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.75);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	round_button(cr, 12, 19, true, page > 0);
	{ char pg[32]; snprintf(pg, sizeof pg, "Page %d of %d", page + 1, n_pages()); ui_text(cr, ui_font, pg, 28, 11, 90, 1, 0.05, 0.08, 0.12, 1, false); }
	round_button(cr, 125, 19, false, page < n_pages() - 1);

	/* search box */
	cairo_set_source_rgba(cr, 1, 1, 1, 0.40);
	rounded(cr, 471.5, 8.5, 196, 21, 3);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.38, 0.52, 0.60, 0.95);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	static char italic[64];
	if (!italic[0]) {
		snprintf(italic, sizeof italic, "%s", ui_font);
		char *sp = strrchr(italic, ' ');
		if (sp) { char sz[16]; snprintf(sz, sizeof sz, "%s", sp + 1); *sp = 0; snprintf(sp, sizeof italic - (sp - italic), " Italic %s", sz); }
	}
	ui_text(cr, italic, "Search all gadgets", 478, 11, 140, 0, 0.35, 0.35, 0.35, 1, false);
	cairo_new_path(cr);
	cairo_set_source_rgba(cr, 0.12, 0.30, 0.65, 1);   /* magnifier */
	cairo_set_line_width(cr, 1.5);
	cairo_new_path(cr);
	cairo_arc(cr, 641, 17, 3.6, 0, 2 * M_PI);
	cairo_stroke(cr);
	cairo_move_to(cr, 643.5, 19.5); cairo_line_to(cr, 646.5, 22.5);
	cairo_stroke(cr);
	cairo_set_source_rgba(cr, 0.1, 0.1, 0.1, 1);      /* drop-down arrow */
	cairo_move_to(cr, 656, 17); cairo_line_to(cr, 662, 17); cairo_line_to(cr, 659, 20.5);
	cairo_close_path(cr);
	cairo_fill(cr);

	/* grid */
	for (int i = page * PER_PAGE; i < N_ITEMS && i < (page + 1) * PER_PAGE; i++) {
		double cx, cy;
		cell_rect(i, &cx, &cy);
		bool sel = i == selected, hov = i == hovered;
		if (sel || hov) {
			cairo_pattern_t *g = cairo_pattern_create_linear(0, cy, 0, cy + CELL);
			double a = sel ? 1.0 : 0.55;
			cairo_pattern_add_color_stop_rgba(g, 0, 1.00, 1.00, 1.00, 0.72 * a);
			cairo_pattern_add_color_stop_rgba(g, 1, 0.80, 0.90, 1.00, 0.58 * a);
			rounded(cr, cx + 0.5, cy + 0.5, CELL - 1, CELL - 1, 3);
			cairo_set_source(cr, g);
			cairo_fill_preserve(cr);
			cairo_pattern_destroy(g);
			cairo_set_source_rgba(cr, 0.55, 0.74, 0.92, 0.95 * a);
			cairo_set_line_width(cr, 1);
			cairo_stroke(cr);
			rounded(cr, cx + 1.5, cy + 1.5, CELL - 3, CELL - 3, 2);
			cairo_set_source_rgba(cr, 1, 1, 1, 0.75 * a);
			cairo_stroke(cr);
		}
		cairo_surface_t *ic = icon_for(&items[i]);
		bool usable = items[i].id != NULL;
		if (ic) {
			cairo_save(cr);
			double s = 64.0 / cairo_image_surface_get_width(ic);
			cairo_translate(cr, cx + (CELL - 64) / 2.0, cy + 6);
			cairo_scale(cr, s, s);
			cairo_set_source_surface(cr, ic, 0, 0);
			cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
			cairo_paint_with_alpha(cr, usable ? 1.0 : 0.5);
			cairo_restore(cr);
		}
		ui_text(cr, ui_font, items[i].label, cx, cy + 78, CELL, 1, 0.02, 0.04, 0.08, usable ? 1 : 0.55, false);
	}

	/* footer */
	cairo_save(cr); cairo_translate(cr, 0, dy);
	cairo_new_path(cr);
	cairo_arc(cr, 24, 293, 10, 0, 2 * M_PI);
	cairo_set_source_rgba(cr, 0.93, 0.95, 0.97, 0.9);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.45, 0.50, 0.58, 1);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	cairo_set_source_rgba(cr, 0.2, 0.25, 0.32, 1);
	cairo_set_line_width(cr, 1.8);
	cairo_move_to(cr, 20, details ? 295 : 291); cairo_line_to(cr, 24, details ? 291 : 295); cairo_line_to(cr, 28, details ? 295 : 291);
	cairo_stroke(cr);
	ui_text(cr, ui_font, details ? "Hide details" : "Show details", 40, 285, 120, 0, 0.02, 0.04, 0.08, 1, false);

	ui_text(cr, ui_font, "Get more gadgets online", 480, 285, 170, 2, 0.04, 0.22, 0.75, 1, false);
	{ /* the globe in front of the link */
		double gx = 506, gy = 293;
		cairo_pattern_t *gp = cairo_pattern_create_radial(gx - 2.5, gy - 3, 1, gx, gy, 8);
		cairo_pattern_add_color_stop_rgb(gp, 0, 0.62, 0.86, 1.0);
		cairo_pattern_add_color_stop_rgb(gp, 1, 0.06, 0.32, 0.72);
		cairo_new_path(cr); cairo_arc(cr, gx, gy, 7.5, 0, 2 * M_PI);
		cairo_set_source(cr, gp); cairo_fill_preserve(cr); cairo_pattern_destroy(gp);
		cairo_set_source_rgba(cr, 0.05, 0.2, 0.45, 0.9); cairo_set_line_width(cr, 0.8); cairo_stroke(cr);
		cairo_save(cr);
		cairo_new_path(cr); cairo_arc(cr, gx, gy, 7.2, 0, 2 * M_PI); cairo_clip(cr);
		cairo_set_source_rgba(cr, 0.35, 0.78, 0.30, 1);
		cairo_new_path(cr); cairo_arc(cr, gx - 2.5, gy - 1.5, 3.2, 0, 2 * M_PI); cairo_fill(cr);
		cairo_new_path(cr); cairo_arc(cr, gx + 3, gy + 2.5, 2.6, 0, 2 * M_PI); cairo_fill(cr);
		cairo_restore(cr);
	}
	cairo_restore(cr);
}

/* ---------- buffers ---------- */

static void resize_window(void) {                    /* the details pane makes the window 100 px taller, as in Vista */
	xdg_toplevel_set_min_size(G.top, W_CONTENT, cur_h());
	xdg_toplevel_set_max_size(G.top, W_CONTENT, cur_h());
}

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
	int w = W_CONTENT, h = cur_h(), stride = w * 4;
	size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-gadgets", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	struct buf *buf = calloc(1, sizeof *buf);
	buf->data = data; buf->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, buf);

	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	draw(cr);
	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);
	wl_surface_attach(G.surface, wb, 0, 0);
	wl_surface_damage_buffer(G.surface, 0, 0, w, h);
	wl_surface_commit(G.surface);
}

/* ---------- input ---------- */

static struct xkb_context *xkb_ctx;
static struct xkb_keymap *xkb_map;
static struct xkb_state *xkb_st;

static void activate(int i) {
	if (i < 0 || !items[i].id) return;
	add_to_sidebar(items[i].id);
	G.running = false;   /* Vista keeps the gallery open, but closing is friendlier with one click less */
}

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) {
			if (xkb_st) xkb_state_unref(xkb_st);
			if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0);
			xkb_st = xkb_state_new(xkb_map);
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
	switch (sym) {
	case XKB_KEY_Escape: G.running = false; break;
	case XKB_KEY_Left: if (selected > 0) selected--; break;
	case XKB_KEY_Right: if (selected < N_ITEMS - 1) selected++; break;
	case XKB_KEY_Up: if (selected >= COLS && (selected - COLS) / PER_PAGE == selected / PER_PAGE) selected -= COLS; break;
	case XKB_KEY_Down: if (selected + COLS < N_ITEMS && (selected + COLS) / PER_PAGE == selected / PER_PAGE) selected += COLS; break;
	case XKB_KEY_Page_Down: if (page < n_pages() - 1) selected = (page + 1) * PER_PAGE; break;
	case XKB_KEY_Page_Up: if (page > 0) selected = (page - 1) * PER_PAGE; break;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: activate(selected); break;
	default: return;
	}
	page = selected / PER_PAGE;
	redraw();
}
static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key,
	.modifiers = kb_mods, .repeat_info = kb_repeat,
};

/* ---------- dragging a gadget out of the gallery (onto the sidebar) ---------- */

static void src_target(void *d, struct wl_data_source *s, const char *mime) { (void)d; (void)s; (void)mime; }
static void src_send(void *d, struct wl_data_source *s, const char *mime, int32_t fd) {
	(void)d; (void)s; (void)mime;
	if (write(fd, drag_id, strlen(drag_id)) < 0) { }
	close(fd);
}
static void src_end(struct wl_data_source *s) {
	if (s == drag_src) drag_src = NULL;
	wl_data_source_destroy(s);
}
static void src_cancelled(void *d, struct wl_data_source *s) { (void)d; src_end(s); }
static void src_drop_performed(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void src_finished(void *d, struct wl_data_source *s) { (void)d; src_end(s); }
static void src_action(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }
static const struct wl_data_source_listener src_listener = {
	src_target, src_send, src_cancelled, src_drop_performed, src_finished, src_action,
};

/* the picture that follows the pointer: the gadget's icon, a little see-through */
static struct wl_surface *drag_icon(int item) {
	cairo_surface_t *ic = icon_for(&items[item]);
	if (!ic) return NULL;
	int w = 64, h = 64, stride = w * 4;
	size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-gadget-drag", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) return NULL;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	struct buf *buf = calloc(1, sizeof *buf);
	buf->data = data; buf->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, buf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_paint(cr); cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	double sc = 64.0 / cairo_image_surface_get_width(ic);
	cairo_scale(cr, sc, sc);
	cairo_set_source_surface(cr, ic, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
	cairo_paint_with_alpha(cr, 0.85);
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	struct wl_surface *sf = wl_compositor_create_surface(G.compositor);
	wl_surface_attach(sf, wb, 0, 0);
	wl_surface_damage_buffer(sf, 0, 0, w, h);
	wl_surface_commit(sf);
	return sf;
}

static void start_drag(int item) {
	if (!G.ddm || !G.ddev || drag_src || item < 0 || !items[item].id) return;
	snprintf(drag_id, sizeof drag_id, "%s", items[item].id);
	drag_src = wl_data_device_manager_create_data_source(G.ddm);
	wl_data_source_add_listener(drag_src, &src_listener, NULL);
	wl_data_source_offer(drag_src, "application/x-wayhorn-gadget");
	wl_data_source_offer(drag_src, "text/plain");
	if (wl_proxy_get_version((struct wl_proxy *)drag_src) >= 3) wl_data_source_set_actions(drag_src, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
	struct wl_surface *icon = drag_icon(item);
	wl_data_device_start_drag(G.ddev, drag_src, G.surface, icon, press_serial);
	pressed = false;
	selected = item;
}

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)s; (void)sf;
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {
	(void)d; (void)p; (void)s; (void)sf;
	if (hovered != -1) { hovered = -1; redraw(); }
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	int h = item_at(px, py);
	if (h != hovered) { hovered = h; redraw(); }
	if (pressed && press_item >= 0 && hypot(px - press_x, py - press_y) > 6) start_drag(press_item);
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p;
	if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED) { pressed = false; return; }
	if (button != BTN_LEFT || state != WL_POINTER_BUTTON_STATE_PRESSED) return;
	int i = item_at(px, py);
	pressed = i >= 0 && items[i].id; press_item = i; press_x = px; press_y = py; press_serial = serial;
	if (i < 0) {
		double dy = details ? 100 : 0;
		if (px >= 8 && px < 160 && py >= 280 + dy) { details = !details; resize_window(); redraw(); return; }     /* Show details / Hide details */
		if (py >= 8 && py < 31 && px >= 2 && px < 24 && page > 0) { page--; selected = page * PER_PAGE; redraw(); return; }       /* the pager */
		if (py >= 8 && py < 31 && px >= 114 && px < 136 && page < n_pages() - 1) { page++; selected = page * PER_PAGE; redraw(); return; }
		if (px >= 480 && px < 650 && py >= 280 + dy) {                                                                        /* "Get more gadgets online": the folder add-ons go in */
			char dir[600], cmd[1400]; gplug_user_dir(dir, sizeof dir); snprintf(cmd, sizeof cmd, "mkdir -p '%s'; wayhorn-explorer '%s' || xdg-open '%s'", dir, dir, dir);
			if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); }
			return;
		}
		return;
	}
	bool dbl = i == last_click_item && t - last_click_time < (uint32_t)ui_double_click_ms();
	last_click_item = i;
	last_click_time = t;
	selected = i;
	if (dbl) activate(i);
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
	.axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source,
	.axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete,
};

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) {
		G.pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(G.pointer, &ptr_listener, NULL);
	}
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) {
		G.keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL);
	}
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

/* ---------- window ---------- */

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };

static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
	(void)d;
	xdg_surface_ack_configure(xs, serial);
	G.configured = true;
	redraw();
}
static const struct xdg_surface_listener xs_listener = { xs_configure };

static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states) {
	(void)d; (void)t; (void)w; (void)h; (void)states;
}
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; G.running = false; }
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) {
		G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5);
		wl_seat_add_listener(G.seat, &seat_listener, NULL);
	} else if (!strcmp(iface, wl_data_device_manager_interface.name))
		G.ddm = wl_registry_bind(r, name, &wl_data_device_manager_interface, ver < 3 ? ver : 3);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static char pid_path[512];
static void remove_pid(void) { if (*pid_path) unlink(pid_path); }

/* only one gallery: a second run just exits */
static bool already_running(void) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	snprintf(pid_path, sizeof pid_path, "%s/wayhorn-gadgets.%s.pid", rt ? rt : "/tmp", disp ? disp : "0");
	FILE *f = fopen(pid_path, "r");
	if (f) {
		int pid = 0;
		if (fscanf(f, "%d", &pid) == 1 && pid > 1 && pid != getpid() && kill(pid, 0) == 0) {
			char comm[64] = "", p[64];
			snprintf(p, sizeof p, "/proc/%d/comm", pid);
			FILE *c = fopen(p, "r");
			if (c) { if (fgets(comm, sizeof comm, c)) comm[strcspn(comm, "\n")] = 0; fclose(c); }
			if (!strncmp(comm, "wayhorn-gadgets", 15)) { fclose(f); return true; }
		}
		fclose(f);
	}
	f = fopen(pid_path, "w");
	if (f) { fprintf(f, "%d\n", getpid()); fclose(f); }
	atexit(remove_pid);
	return false;
}

int main(void) {
	if (already_running()) return 0;
	ui_init(); ui_dark_text(true);
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);

	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(G.display);
	if (G.ddm && G.seat) G.ddev = wl_data_device_manager_get_data_device(G.ddm, G.seat);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);

	G.surface = wl_compositor_create_surface(G.compositor);
	G.xsurf = xdg_wm_base_get_xdg_surface(G.wm, G.surface);
	xdg_surface_add_listener(G.xsurf, &xs_listener, NULL);
	G.top = xdg_surface_get_toplevel(G.xsurf);
	xdg_toplevel_add_listener(G.top, &top_listener, NULL);
	items_init();
	xdg_toplevel_set_title(G.top, "Gadget Gallery");
	xdg_toplevel_set_app_id(G.top, "wayhorn-gadgets");
	xdg_toplevel_set_min_size(G.top, W_CONTENT, H_CONTENT);
	xdg_toplevel_set_max_size(G.top, W_CONTENT, H_CONTENT);
	wl_surface_commit(G.surface);

	G.running = true;
	while (G.running && wl_display_dispatch(G.display) != -1) {}
	return 0;
}
