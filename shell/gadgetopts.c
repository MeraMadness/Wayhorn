/* wayhorn-gadgetopts: the Options dialog behind a gadget's wrench. `wayhorn-gadgetopts weather|slideshow|clock`.
 * Settings are written to ~/.config/wayhorn/gadget-settings (key=value), which the running sidebar watches:
 *   weather.location  weather.fahrenheit  slide.dir  slide.seconds  clock.seconds
 * OK saves and closes, Cancel / Esc / the close button discard. */
#define _GNU_SOURCE
#include <cairo.h>
#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#define W 340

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
	else mine[n++] = "clock.seconds";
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
	else snprintf(add, sizeof add, "clock.seconds=%d\n", seconds_hand);
	f = fopen(p, "w");
	if (!f) return;
	fputs(out, f); fputs(add, f);
	fclose(f);
}

/* ---------- layout ---------- */

static struct rect_ box_loc = { 20, 62, 300, 22 }, box_dir = { 20, 62, 300, 22 };
static struct rect_ r_f = { 28, 130, 120, 18 }, r_c = { 28, 152, 120, 18 }, r_sec = { 20, 24, 280, 18 };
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
		ui_checkbox(cr, r_sec.x, r_sec.y + 1, seconds_hand, true, in(r_sec, px, py), mouse_down && in(r_sec, px, py));
		ui_text(cr, ui_font, "Show the second hand", r_sec.x + 20, r_sec.y, 250, 0, 0, 0, 0, 1, false);
	}
	cairo_set_source_rgb(cr, 0.875, 0.875, 0.875); cairo_rectangle(cr, 0, H - 48, W, 1); cairo_fill(cr);
	ui_button_frame(cr, b_ok.x, b_ok.y, b_ok.w, b_ok.h, ui_button_state(true, in(b_ok, px, py), mouse_down && in(b_ok, px, py), true));
	ui_text(cr, ui_font, "OK", b_ok.x, b_ok.y + 4, b_ok.w, 1, 0, 0, 0, 1, false);
	ui_button_frame(cr, b_cancel.x, b_cancel.y, b_cancel.w, b_cancel.h, ui_button_state(true, in(b_cancel, px, py), mouse_down && in(b_cancel, px, py), false));
	ui_text(cr, ui_font, "Cancel", b_cancel.x, b_cancel.y + 4, b_cancel.w, 1, 0, 0, 0, 1, false);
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
	redraw();
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button != BTN_LEFT) return;
	mouse_down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (mouse_down) { redraw(); return; }
	if (in(b_ok, px, py)) { save(); G.running = false; return; }
	if (in(b_cancel, px, py)) { G.running = false; return; }
	if (kind == K_WEATHER) {
		if (in(box_loc, px, py)) { editing = loc; edit_cap = sizeof loc; }
		else { editing = NULL; if (in(r_f, px, py)) fahrenheit = true; else if (in(r_c, px, py)) fahrenheit = false; }
	} else if (kind == K_SLIDE) {
		if (in(box_dir, px, py)) { editing = dir; edit_cap = sizeof dir; }
		else { editing = NULL; for (int i = 0; i < 4; i++) if (in(r_delay[i], px, py)) delay = delays[i]; }
	} else if (in(r_sec, px, py)) seconds_hand = !seconds_hand;
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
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
	H = kind == K_CLOCK ? 120 : kind == K_WEATHER ? 245 : 230;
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
