/* wayhorn-notresponding: "<program> is not responding", the Task Manager's question when End Task finds a window that
 * does not close. Vista's task dialog: the program's icon and the main instruction in blue, the line under it, and two
 * command links (the green arrow, the glass under the pointer): Close the program / Wait for the program to respond.
 *
 *   wayhorn-notresponding --program "Name" [--icon icon-name]
 *
 * Exit 0: close it (the Task Manager ends it); 1: wait. Enter takes the focused link, Esc waits, Up / Down / Tab move. */
#define _GNU_SOURCE
#include <cairo.h>
#include <linux/input-event-codes.h>
#include <pango/pangocairo.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#define W 420
#define LINK_X 22
#define LINK_W (W - 44)
#define LINK_H 40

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

static const char *program = "This program", *icon_name;
static int H = 210, hover = -1, focus = 0, answer = 1;
static double px = -1, py = -1;
static bool mouse_down;
static double main_h;                         /* the main instruction's height, as wrapped */
static const char *links[2] = { "Close the program", "Wait for the program to respond" };

static double link_y(int i) { return 74 + main_h - 22 + i * (LINK_H + 4); }
static int link_at(double x, double y) {
	for (int i = 0; i < 2; i++) if (x >= LINK_X && x < LINK_X + LINK_W && y >= link_y(i) && y < link_y(i) + LINK_H) return i;
	return -1;
}

/* ---------- drawing ---------- */

static double wrapped(cairo_t *cr, const char *font, const char *s, double x, double y, double w, double r, double g, double b) {   /* word-wrapped text: its height */
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(font); pango_layout_set_font_description(l, fd); pango_font_description_free(fd);
	pango_layout_set_width(l, (int)(w * PANGO_SCALE)); pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR); pango_layout_set_text(l, s, -1);
	cairo_move_to(cr, x, y); dk_text_src(cr, r, g, b); pango_cairo_show_layout(cr, l);
	int lw, lh; pango_layout_get_pixel_size(l, &lw, &lh); g_object_unref(l); return lh;
}

static void arrow(cairo_t *cr, double x, double y, bool hot) {       /* the command link's green arrow */
	if (ui_vstyle_glyph(cr, "controls/commandlink_glyph", hot ? 1 : 0, x - 4, y - 4, 20, 20)) return;   /* an imported visual style's arrow */
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	cairo_set_source_rgb(cr, hot ? 0.09 : 0.13, hot ? 0.70 : 0.62, hot ? 0.09 : 0.13); cairo_set_line_width(cr, 2.4);
	cairo_move_to(cr, x + 1, y + 6); cairo_line_to(cr, x + 11, y + 6); cairo_stroke(cr);
	cairo_move_to(cr, x + 6.5, y + 1.5); cairo_line_to(cr, x + 11, y + 6); cairo_line_to(cr, x + 6.5, y + 10.5); cairo_stroke(cr);
}
static void draw(cairo_t *cr) {
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	/* the program's icon, 32 px, beside the main instruction (the warning shield when it has none) */
	cairo_surface_t *ic = icon_name ? ui_window_icon(icon_name, NULL, 32) : NULL;
	if (!ic) ic = ui_icon_or_app("dialog-warning", 32);
	if (ic) { cairo_set_source_surface(cr, ic, 12, 12); cairo_paint(cr); }
	char mi[400]; snprintf(mi, sizeof mi, "%s is not responding", program);
	main_h = wrapped(cr, "Segoe UI 12", mi, 54, 14, W - 66, 0 / 255.0, 51 / 255.0, 153 / 255.0);   /* the main instruction blue */
	ui_text(cr, ui_font, "If you close the program, you might lose information.", 54, 22 + main_h, W - 66, 0, 0, 0, 0, 1, false);
	for (int i = 0; i < 2; i++) {
		double y = link_y(i); bool hot = hover == i, on = focus == i;
		if (hot && !ui_vstyle_control(cr, "controls/commandlink", mouse_down ? 2 : 1, LINK_X, y, LINK_W, LINK_H)) ui_glass_hover(cr, LINK_X, y, LINK_W, LINK_H, 3, mouse_down ? 1 : 0);
		else if (on) { cairo_set_source_rgba(cr, 0.4, 0.5, 0.6, 0.6); cairo_set_line_width(cr, 1); double d[2] = { 1, 1 }; cairo_set_dash(cr, d, 2, 0);
			cairo_rectangle(cr, LINK_X + 2.5, y + 2.5, LINK_W - 5, LINK_H - 5); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0); }
		arrow(cr, LINK_X + 10, y + 14, hot);
		ui_text(cr, "Segoe UI 11", links[i], LINK_X + 30, y + 9, LINK_W - 40, 0, hot ? 0.03 : 0.08, hot ? 0.24 : 0.20, hot ? 0.55 : 0.44, 1, false);
	}
}

/* ---------- buffer ---------- */

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) { struct buf *buf = data; wl_buffer_destroy(b); munmap(buf->data, buf->size); free(buf); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };
static void redraw(void) {
	if (!G.configured) return;
	int stride = W * 4; size_t size = (size_t)stride * H;
	int fd = memfd_create("wayhorn-notresponding", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, W, H, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *buf = calloc(1, sizeof *buf); buf->data = data; buf->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, buf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, W, H, stride);
	cairo_t *cr = cairo_create(cs); draw(cr); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(G.surface, wb, 0, 0); wl_surface_damage_buffer(G.surface, 0, 0, W, H); wl_surface_commit(G.surface);
}
static void choose(int i) { answer = i == 0 ? 0 : 1; G.running = false; }

/* ---------- input ---------- */

static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) {
			if (xkb_st) xkb_state_unref(xkb_st);
			if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0); xkb_st = xkb_state_new(xkb_map);
			munmap(map, size);
		}
	}
	close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)sf; (void)keys; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
	(void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp);
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; (void)r; (void)del; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	if (sym == XKB_KEY_Escape) { choose(1); return; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space) { choose(focus); return; }
	if (sym == XKB_KEY_Up || sym == XKB_KEY_Down || sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab) { focus = !focus; redraw(); }
}
static const struct wl_keyboard_listener kb_listener = { .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat };

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); hover = link_at(px, py); redraw(); }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; px = py = -1; hover = -1; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	int h = link_at(px, py); if (h != hover) { hover = h; if (h >= 0) focus = h; redraw(); }
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button != BTN_LEFT) return;
	mouse_down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (!mouse_down) { int i = link_at(px, py); if (i >= 0) { choose(i); return; } }
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
	.axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete };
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
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; choose(1); }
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
	for (int i = 1; i + 1 < argc; i += 2) {
		if (!strcmp(argv[i], "--program")) program = argv[i + 1];
		else if (!strcmp(argv[i], "--icon")) icon_name = argv[i + 1];
	}
	ui_init(); ui_dark_text(true);
	{   /* the height follows the main instruction's lines */
		cairo_surface_t *t = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1); cairo_t *c = cairo_create(t);
		char mi[400]; snprintf(mi, sizeof mi, "%s is not responding", program);
		main_h = wrapped(c, "Segoe UI 12", mi, 0, 0, W - 66, 0, 0, 0);
		cairo_destroy(c); cairo_surface_destroy(t);
		H = (int)(link_y(1) + LINK_H + 16);
	}
	ui_play_sound("SystemExclamation");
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
	xdg_toplevel_set_title(G.top, program);
	xdg_toplevel_set_app_id(G.top, "wayhorn-notresponding");
	xdg_toplevel_set_min_size(G.top, W, H);
	xdg_toplevel_set_max_size(G.top, W, H);
	wl_surface_commit(G.surface);
	G.running = true;
	while (G.running && wl_display_dispatch(G.display) != -1) {}
	return answer;
}
