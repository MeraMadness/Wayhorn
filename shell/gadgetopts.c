/* wayhorn-gadgetopts: the Options dialog behind a gadget's wrench. `wayhorn-gadgetopts weather|slideshow|clock`.
 * Settings are written to ~/.config/wayhorn/gadget-settings (key=value), which the running sidebar watches:
 *   weather.location  weather.fahrenheit  slide.dir  slide.seconds  clock.skin  clock.name  clock.zone  clock.seconds
 * The clock's page is laid out as Vista's own settings.html (278 px wide: the face with < 1 of 8 >, name, zone, second hand).
 * OK saves and closes, Cancel / Esc / the close button discard. */
#define _GNU_SOURCE
#include <cairo.h>
#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "tzlist.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

static int W = 340;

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

enum { K_WEATHER, K_SLIDE, K_CLOCK } kind;
static int H;
static char loc[128], dir[512];
static bool fahrenheit, seconds_hand;
static int delay = 5;
static const char *const skins[8] = { "trad", "system", "cronometer", "diner", "flower", "modern", "square", "novelty" };
static int skin;
static char cname[48];
static int zone_i = -1;                /* in tzs; -1: the computer's own time */
static bool zopen;                     /* the zones' list is down */
static int zscroll, zhot = -2;
#define ZROWS 12
static char *editing;                  /* the text box taking keys */
static size_t edit_cap;
static double px = -1, py = -1;
static bool mouse_down;

static const int delays[4] = { 3, 5, 10, 30 };

struct rect_ { double x, y, w, h; };
static bool in(struct rect_ r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

/* ---------- settings file ---------- */

static void cfg_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/gadget-settings", home ? home : ".");
}

static void load(void) {
	char p[600], line[700];
	cfg_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		char *eq = strchr(line, '=');
		if (!eq) continue;
		*eq = 0;
		const char *k = line, *v = eq + 1;
		if (!strcmp(k, "weather.location")) snprintf(loc, sizeof loc, "%s", v);
		else if (!strcmp(k, "weather.fahrenheit")) fahrenheit = atoi(v) != 0;
		else if (!strcmp(k, "clock.seconds")) seconds_hand = atoi(v) != 0;
		else if (!strcmp(k, "clock.name")) snprintf(cname, sizeof cname, "%s", v);
		else if (!strcmp(k, "clock.skin")) { for (int i = 0; i < 8; i++) if (!strcmp(v, skins[i])) skin = i; }
		else if (!strcmp(k, "clock.zone") && kind == K_CLOCK) zone_i = tz_index(v);
		else if (!strcmp(k, "slide.dir")) snprintf(dir, sizeof dir, "%s", v);
		else if (!strcmp(k, "slide.seconds")) delay = atoi(v) < 1 ? 5 : atoi(v);
	}
	fclose(f);
}

/* rewrite the file with this dialog's keys replaced and every other line kept */
static void save(void) {
	char p[600], d[600], line[700], out[8192] = "";
	cfg_path(p, sizeof p);
	snprintf(d, sizeof d, "%s", p);
	*strrchr(d, '/') = 0;
	mkdir(d, 0755);
	const char *mine[5];
	int n = 0;
	if (kind == K_WEATHER) { mine[n++] = "weather.location"; mine[n++] = "weather.fahrenheit"; }
	else if (kind == K_SLIDE) { mine[n++] = "slide.dir"; mine[n++] = "slide.seconds"; }
	else { mine[n++] = "clock.seconds"; mine[n++] = "clock.skin"; mine[n++] = "clock.name"; mine[n++] = "clock.zone"; }
	FILE *f = fopen(p, "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			bool drop = false;
			for (int i = 0; i < n; i++) if (!strncmp(line, mine[i], strlen(mine[i])) && line[strlen(mine[i])] == '=') drop = true;
			if (!drop && strlen(out) + strlen(line) < sizeof out - 1) strcat(out, line);
		}
		fclose(f);
	}
	char add[1400];
	if (kind == K_WEATHER) snprintf(add, sizeof add, "weather.location=%s\nweather.fahrenheit=%d\n", loc, fahrenheit);
	else if (kind == K_SLIDE) snprintf(add, sizeof add, "slide.dir=%s\nslide.seconds=%d\n", dir, delay);
	else snprintf(add, sizeof add, "clock.skin=%s\nclock.name=%s\nclock.zone=%s\nclock.seconds=%d\n", skins[skin], cname, zone_i >= 0 ? tzs[zone_i].id : "", seconds_hand);
	f = fopen(p, "w");
	if (!f) return;
	fputs(out, f); fputs(add, f);
	fclose(f);
}

/* ---------- layout ---------- */

static struct rect_ box_loc = { 20, 62, 300, 22 }, box_dir = { 20, 62, 300, 22 };
static struct rect_ r_f = { 28, 130, 120, 18 }, r_c = { 28, 152, 120, 18 }, r_sec = { 11, 326, 278, 18 };
static struct rect_ box_name = { 11, 246, 278, 22 }, box_zone = { 11, 294, 278, 22 }, r_prev = { 103, 187, 19, 19 }, r_next = { 178, 187, 19, 19 }, r_date = { 11, 350, 200, 17 }, r_list = { 11, 74, 278, ZROWS * 18 + 2 };
static struct rect_ r_delay[4];
static struct rect_ b_ok, b_cancel;

static void layout(void) {
	b_ok = (struct rect_){ W - 169, H - 36, 73, 23 };
	b_cancel = (struct rect_){ W - 89, H - 36, 73, 23 };
	for (int i = 0; i < 4; i++) r_delay[i] = (struct rect_){ 28 + (i % 2) * 130, 120 + (i / 2) * 22, 120, 18 };
}

static const char *title_text(void) { return kind == K_WEATHER ? "Weather" : kind == K_SLIDE ? "Slide Show" : "Clock"; }

static void textbox(cairo_t *cr, struct rect_ r, const char *text, bool active) {
	cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
	if (active) cairo_set_source_rgb(cr, 0.24, 0.56, 0.84); else cairo_set_source_rgb(cr, 0.67, 0.72, 0.78);
	cairo_set_line_width(cr, 1); cairo_stroke(cr);
	int tw = ui_text(cr, ui_font, text, r.x + 5, r.y + 3, r.w - 10, 0, 0, 0, 0, 1, false);
	if (active) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, r.x + 6 + (tw > r.w - 12 ? r.w - 12 : tw), r.y + 4, 1, r.h - 8); cairo_fill(cr); }
}

static const char *zone_label(int i) { return i < 0 ? "Current computer time" : tzs[i].label; }

static cairo_surface_t *clock_pic(const char *name) {
	static struct { char n[40]; cairo_surface_t *s; } c[24]; static int nc;
	for (int i = 0; i < nc; i++) if (!strcmp(c[i].n, name)) return c[i].s;
	char p[1100]; snprintf(p, sizeof p, "%s/sidebar/clock/%s.png", ui_assets_dir(), name);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (nc < 24) { snprintf(c[nc].n, sizeof c[nc].n, "%s", name); c[nc++].s = s; }
	return s;
}

/* the box with the face and, under a line, < 1 of 8 > */
static void draw_skin(cairo_t *cr) {
	cairo_rectangle(cr, 11.5, 11.5, 277, 205); cairo_set_source_rgb(cr, 0.957, 0.957, 0.957); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.80, 0.80, 0.80); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_rectangle(cr, 12, 12, 276, 166); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	cairo_rectangle(cr, 12, 178, 276, 1); cairo_set_source_rgb(cr, 0.86, 0.86, 0.86); cairo_fill(cr);
	char n[40]; snprintf(n, sizeof n, "%s_settings", skins[skin]);
	cairo_surface_t *s = clock_pic(n);
	if (s) { cairo_set_source_surface(cr, s, 150 - cairo_image_surface_get_width(s) / 2, 18); cairo_paint(cr); }
	else ui_text(cr, ui_font, "Run tools/setup-assets.sh again for this face's pictures.", 30, 84, 240, 1, 0.4, 0.4, 0.4, 1, false);
	for (int i = 0; i < 2; i++) {
		struct rect_ r = i ? r_next : r_prev; bool hot = !zopen && in(r, px, py);
		snprintf(n, sizeof n, "settings_%s_%s", i ? "right" : "left", hot && mouse_down ? "pressed" : hot ? "hover" : "rest");
		if ((s = clock_pic(n))) { cairo_set_source_surface(cr, s, r.x, r.y); cairo_paint(cr); }
		else ui_text(cr, ui_font_bold, i ? ">" : "<", r.x, r.y + 1, r.w, 1, 0, 0.4, 0.8, 1, false);
	}
	snprintf(n, sizeof n, "%d of 8", skin + 1);
	ui_text(cr, ui_font, n, 122, 188, 56, 1, 0, 0, 0, 1, false);
}

static void draw_zones(cairo_t *cr) {
	struct rect_ r = r_list; int total = n_tz + 1;
	cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.4, 0.4, 0.4); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	for (int k = 0; k < ZROWS && zscroll + k < total; k++) {
		int i = zscroll + k - 1; bool sel = i == zhot; double y = r.y + 1 + k * 18;
		if (sel) { cairo_set_source_rgb(cr, 0.2, 0.6, 1); cairo_rectangle(cr, r.x + 1, y, r.w - 19, 18); cairo_fill(cr); }
		ui_text(cr, ui_font, zone_label(i), r.x + 5, y + 1, r.w - 26, 0, sel, sel, sel, 1, false);
	}
	double th = (r.h - 36) * ZROWS / total; if (th < 20) th = 20;
	ui_scrollbar_v(cr, r.x + r.w - 18, r.y + 1, r.h - 2, (r.h - 36 - th) * zscroll / (total - ZROWS), th, false);
}

static void zones_scroll(int to) { int m = n_tz + 1 - ZROWS; zscroll = to > m ? m : to; if (zscroll < 0) zscroll = 0; }
static void zones_show(int i) { zhot = i; if (i + 1 < zscroll) zones_scroll(i + 1); else if (i + 1 >= zscroll + ZROWS) zones_scroll(i + 2 - ZROWS); }

/* typing in the open list goes to the next zone with those letters: "tok" finds Asia/Tokyo */
static void zones_find(const char *u) {
	static char typed[32]; static struct timespec last; struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
	if (now.tv_sec - last.tv_sec > 1) typed[0] = 0;
	last = now;
	if (strlen(typed) + strlen(u) < sizeof typed) strcat(typed, u);
	for (int i = 0; i < n_tz; i++) { const char *c = strrchr(tzs[i].label, '/'); if (c && !strncasecmp(c + 1, typed, strlen(typed))) { zones_show(i); return; } }      /* the city first */
	for (int i = 0; i < n_tz; i++) if (strcasestr(tzs[i].label, typed)) { zones_show(i); return; }
}

/* true: the open list took the key */
static bool zones_key(xkb_keysym_t sym, const char *u) {
	if (!zopen) return false;
	if (sym == XKB_KEY_Escape) zopen = false;
	else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { zone_i = zhot < -1 ? -1 : zhot; zopen = false; }
	else if (sym == XKB_KEY_Up || sym == XKB_KEY_Page_Up) { int i = zhot - (sym == XKB_KEY_Up ? 1 : ZROWS); zones_show(i < -1 ? -1 : i); }
	else if (sym == XKB_KEY_Down || sym == XKB_KEY_Page_Down) { int i = zhot + (sym == XKB_KEY_Down ? 1 : ZROWS); zones_show(i > n_tz - 1 ? n_tz - 1 : i); }
	else if ((unsigned char)u[0] > 0x20) zones_find(u);
	return true;
}

static void draw(cairo_t *cr) {
	cairo_set_source_rgb(cr, 0.941, 0.941, 0.941); cairo_paint(cr);
	if (kind == K_WEATHER) {
		ui_text(cr, ui_font, "Current location:", 20, 38, 300, 0, 0, 0, 0, 1, false);
		textbox(cr, box_loc, loc, editing == loc);
		ui_text(cr, ui_font, "Type a city or place name, for example \"Rome\" or \"Seattle, WA\".", 20, 90, 305, 0, 0.35, 0.35, 0.35, 1, false);
		ui_text(cr, ui_font, "Show temperature in:", 20, 110, 300, 0, 0, 0, 0, 1, false);
		ui_radio(cr, r_f.x, r_f.y + 1, fahrenheit, true, in(r_f, px, py), mouse_down && in(r_f, px, py));
		ui_text(cr, ui_font, "Fahrenheit", r_f.x + 20, r_f.y, 100, 0, 0, 0, 0, 1, false);
		ui_radio(cr, r_c.x, r_c.y + 1, !fahrenheit, true, in(r_c, px, py), mouse_down && in(r_c, px, py));
		ui_text(cr, ui_font, "Celsius", r_c.x + 20, r_c.y, 100, 0, 0, 0, 0, 1, false);
	} else if (kind == K_SLIDE) {
		ui_text(cr, ui_font, "Picture folder:", 20, 38, 300, 0, 0, 0, 0, 1, false);
		textbox(cr, box_dir, dir[0] ? dir : "", editing == dir);
		if (!dir[0]) ui_text(cr, ui_font, "(Pictures)", box_dir.x + 5, box_dir.y + 3, 200, 0, 0.5, 0.5, 0.5, 1, false);
		ui_text(cr, ui_font, "Show each picture for:", 20, 98, 300, 0, 0, 0, 0, 1, false);
		for (int i = 0; i < 4; i++) {
			char t[24]; snprintf(t, sizeof t, "%d seconds", delays[i]);
			ui_radio(cr, r_delay[i].x, r_delay[i].y + 1, delay == delays[i], true, in(r_delay[i], px, py), mouse_down && in(r_delay[i], px, py));
			ui_text(cr, ui_font, t, r_delay[i].x + 20, r_delay[i].y, 100, 0, 0, 0, 0, 1, false);
		}
	} else {
		draw_skin(cr);
		ui_text(cr, ui_font, "Clock name:", 11, 227, 278, 0, 0, 0, 0, 1, false);
		textbox(cr, box_name, cname, editing == cname);
		ui_text(cr, ui_font, "Time zone:", 11, 275, 278, 0, 0, 0, 0, 1, false);
		ui_combo_frame(cr, box_zone.x, box_zone.y, box_zone.w, box_zone.h, true, in(box_zone, px, py), zopen);
		ui_text(cr, ui_font, zone_label(zone_i), box_zone.x + 6, box_zone.y + 3, box_zone.w - 28, 0, 0, 0, 0, 1, false);
		bool dh = !zopen && in(r_date, px, py);
		int lw = ui_text(cr, ui_font, "Change computer date and time", r_date.x, r_date.y, 270, 0, dh ? 0.2 : 0, dh ? 0.6 : 0.4, dh ? 1 : 0.8, 1, false);
		if (dh) { cairo_set_source_rgb(cr, 0.2, 0.6, 1); cairo_rectangle(cr, r_date.x, r_date.y + 14, lw, 1); cairo_fill(cr); }
		ui_checkbox(cr, r_sec.x, r_sec.y + 1, seconds_hand, true, in(r_sec, px, py), mouse_down && in(r_sec, px, py));
		ui_text(cr, ui_font, "Show the second hand", r_sec.x + 20, r_sec.y, 250, 0, 0, 0, 0, 1, false);
	}
	cairo_set_source_rgb(cr, 0.875, 0.875, 0.875); cairo_rectangle(cr, 0, H - 48, W, 1); cairo_fill(cr);
	ui_button_frame(cr, b_ok.x, b_ok.y, b_ok.w, b_ok.h, ui_button_state(true, in(b_ok, px, py), mouse_down && in(b_ok, px, py), true));
	ui_text(cr, ui_font, "OK", b_ok.x, b_ok.y + 4, b_ok.w, 1, 0, 0, 0, 1, false);
	ui_button_frame(cr, b_cancel.x, b_cancel.y, b_cancel.w, b_cancel.h, ui_button_state(true, in(b_cancel, px, py), mouse_down && in(b_cancel, px, py), false));
	ui_text(cr, ui_font, "Cancel", b_cancel.x, b_cancel.y + 4, b_cancel.w, 1, 0, 0, 0, 1, false);
	if (zopen) draw_zones(cr);
}

/* ---------- buffer ---------- */

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) {
	struct buf *buf = data;
	wl_buffer_destroy(b); munmap(buf->data, buf->size); free(buf);
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void redraw(void) {
	if (!G.configured) return;
	int stride = W * 4;
	size_t size = (size_t)stride * H;
	int fd = memfd_create("wayhorn-gadgetopts", MFD_CLOEXEC);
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
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(G.surface, wb, 0, 0);
	wl_surface_damage_buffer(G.surface, 0, 0, W, H);
	wl_surface_commit(G.surface);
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
	{ char u[16] = ""; if (zopen) xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u); if (zones_key(sym, u)) { redraw(); return; } }
	if (kind == K_CLOCK && !editing && (sym == XKB_KEY_Left || sym == XKB_KEY_Right)) { skin = (skin + (sym == XKB_KEY_Left ? 7 : 1)) % 8; redraw(); return; }
	if (sym == XKB_KEY_Escape) { G.running = false; return; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { save(); G.running = false; return; }
	if (editing) {
		size_t len = strlen(editing);
		if (sym == XKB_KEY_BackSpace) {
			while (len > 0 && (editing[len - 1] & 0xC0) == 0x80) len--;      /* a UTF-8 character at a time */
			if (len > 0) editing[len - 1] = 0;
		} else {
			char u[16];
			int n = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
			if (n > 0 && (unsigned char)u[0] >= 0x20 && u[0] != 0x7f && len + n < edit_cap) memcpy(editing + len, u, n + 1);
		}
		redraw();
	}
}
static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat,
};

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); redraw();
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; px = py = -1; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (zopen) {
		if (mouse_down && px >= r_list.x + r_list.w - 18) zones_scroll((int)((py - r_list.y - 18) / (r_list.h - 36) * (n_tz + 1 - ZROWS)));
		else if (in(r_list, px, py) && px < r_list.x + r_list.w - 18) { int k = (int)((py - r_list.y - 1) / 18); if (k >= 0 && k < ZROWS && zscroll + k <= n_tz) zhot = zscroll + k - 1; }
	}
	redraw();
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button != BTN_LEFT) return;
	mouse_down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (mouse_down) { redraw(); return; }
	if (zopen) {                                   /* the list: a row chooses, anywhere else closes it */
		if (in(r_list, px, py)) { if (px >= r_list.x + r_list.w - 18) { zones_scroll((int)((py - r_list.y - 18) / (r_list.h - 36) * (n_tz + 1 - ZROWS))); redraw(); return; } if (zhot >= -1) zone_i = zhot; }
		zopen = false; redraw(); return;
	}
	if (in(b_ok, px, py)) { save(); G.running = false; return; }
	if (in(b_cancel, px, py)) { G.running = false; return; }
	if (kind == K_WEATHER) {
		if (in(box_loc, px, py)) { editing = loc; edit_cap = sizeof loc; }
		else { editing = NULL; if (in(r_f, px, py)) fahrenheit = true; else if (in(r_c, px, py)) fahrenheit = false; }
	} else if (kind == K_SLIDE) {
		if (in(box_dir, px, py)) { editing = dir; edit_cap = sizeof dir; }
		else { editing = NULL; for (int i = 0; i < 4; i++) if (in(r_delay[i], px, py)) delay = delays[i]; }
	} else {
		editing = NULL;
		if (in(r_sec, px, py)) seconds_hand = !seconds_hand;
		else if (in(r_prev, px, py)) skin = (skin + 7) % 8;
		else if (in(r_next, px, py)) skin = (skin + 1) % 8;
		else if (in(box_name, px, py)) { editing = cname; edit_cap = sizeof cname; }
		else if (in(box_zone, px, py)) { tz_load(); zopen = true; zones_scroll(zone_i + 1 - ZROWS / 2); zhot = zone_i; }
		else if (in(r_date, px, py) && fork() == 0) { setsid(); execlp("wayhorn-explorer", "wayhorn-explorer", "--datetime", (char *)NULL); _exit(127); }
	}
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; if (a == 0 && zopen) { zones_scroll(zscroll + (wl_fixed_to_double(v) > 0 ? 3 : -3)); redraw(); } }
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
	.axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete,
};
static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) { G.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(G.pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) { G.keyboard = wl_seat_get_keyboard(seat); wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

/* ---------- window ---------- */

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); G.configured = true; redraw(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) { (void)d; (void)t; (void)w; (void)h; (void)s; }
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; G.running = false; }
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) { G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(G.seat, &seat_listener, NULL); }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int main(int argc, char **argv) {
	const char *id = argc > 1 ? argv[1] : "weather";
	kind = !strcmp(id, "slideshow") ? K_SLIDE : !strcmp(id, "clock") ? K_CLOCK : K_WEATHER;
	if (kind == K_CLOCK) W = 300;
	H = kind == K_CLOCK ? 424 : kind == K_WEATHER ? 245 : 230;
	ui_init(); ui_dark_text(true);
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	load();
	layout();
	if (kind == K_WEATHER) { editing = loc; edit_cap = sizeof loc; }
	else if (kind == K_SLIDE) { editing = dir; edit_cap = sizeof dir; }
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
	xdg_toplevel_set_title(G.top, title_text());
	xdg_toplevel_set_app_id(G.top, "wayhorn-gadgetopts");
	xdg_toplevel_set_min_size(G.top, W, H);
	xdg_toplevel_set_max_size(G.top, W, H);
	wl_surface_commit(G.surface);
	G.running = true;
	while (G.running && wl_display_dispatch(G.display) != -1) {}
	return 0;
}
