/* miniwin.h: what a small dialog program needs around its drawing: one window of a fixed size, the pointer, the keyboard (with
 * repeat), buttons that are hit on release, and a loop that can also wait for a pipe. Included once, by the program itself, which
 * defines draw(), on_hit() and on_key(). Used by dialog.c and themesetup.c. */
#pragma once
#include <cairo.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include "wlloop.h"
#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

static struct {
	struct wl_display *display; struct wl_compositor *compositor; struct wl_shm *shm; struct wl_seat *seat;
	struct wl_pointer *pointer; struct wl_keyboard *keyboard; struct xdg_wm_base *wm;
	struct wl_surface *surface; struct xdg_surface *xsurf; struct xdg_toplevel *top;
	bool configured, running, dirty; int w, h;
} G;
static double px = -1, py = -1;
static bool mouse_down;
static struct { struct rect r; int id; } hits[80]; static int n_hits, focus_id, pressed;

static void draw(cairo_t *cr);
static void on_hit(int id);                                  /* a button (or link) was clicked, or Enter / Space pressed on it */
static bool on_key(xkb_keysym_t sym, const char *text, bool ctrl);   /* false: not used, the keys of every dialog apply */

#ifdef MW_POINTER_HOOK                                       /* a program with a popup of its own: sees the pointer first; true: used */
enum { MW_MOVE, MW_PRESS, MW_RELEASE, MW_WHEEL };
static bool on_pointer(struct wl_surface *sf, int what, double v);
static void on_focus(bool in);                               /* the window got or lost the keyboard */
static struct wl_surface *ptr_surf;
#endif

static bool inr(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
static int hit(void) { for (int i = n_hits - 1; i >= 0; i--) if (inr(hits[i].r, px, py)) return hits[i].id; return 0; }
static void add_hit(struct rect r, int id) { if (n_hits < 80) { hits[n_hits].r = r; hits[n_hits++].id = id; } }
static long mw_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }

/* ---------- drawing ---------- */

static double wrapped(cairo_t *cr, const char *font, const char *s, double x, double y, double w, double r, double g, double b) {   /* word-wrapped text (only measured without cr's position): its height */
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(font); pango_layout_set_font_description(l, fd); pango_font_description_free(fd);
	pango_layout_set_width(l, (int)(w * PANGO_SCALE)); pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR); pango_layout_set_text(l, s, -1);
	if (r >= 0) { cairo_move_to(cr, x, y); dk_text_src(cr, r, g, b); pango_cairo_show_layout(cr, l); }
	int lw, lh; pango_layout_get_pixel_size(l, &lw, &lh); g_object_unref(l); return lh;
}
static void button(cairo_t *cr, int id, const char *t, double x, double y, double w, bool en) {
	struct rect r = { x, y, w, 23 }; bool hot = en && inr(r, px, py);
	ui_button_frame(cr, x, y, w, 23, ui_button_state(en, hot, hot && mouse_down && pressed == id, id == focus_id));
	double g = en ? 0 : 0.55; ui_text(cr, ui_font, t, x, y + 4, w, 1, g, g, g, 1, false);
	if (en) add_hit(r, id);
}
static void focus_dots(cairo_t *cr, double x, double y, double w, double h) {
	cairo_set_source_rgba(cr, 0.4, 0.5, 0.6, 0.6); cairo_set_line_width(cr, 1); double d[2] = { 1, 1 }; cairo_set_dash(cr, d, 2, 0);
	cairo_rectangle(cr, x + 2.5, y + 2.5, w - 5, h - 5); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0);
}

/* ---------- buffer ---------- */

struct mw_buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) { struct mw_buf *buf = data; wl_buffer_destroy(b); munmap(buf->data, buf->size); free(buf); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };
static void redraw(void) { G.dirty = true; }
#ifdef MW_OWN_PAINT                                          /* a program that shows video paints for itself, and its window can be resized */
static void mw_paint(void);
static void on_resize(int w, int h);
static void on_wheel(double v);
static bool on_outside(void);                               /* a press where nothing is: true when used */
#else
static void mw_paint(void) {
	if (!G.configured) return;
	G.dirty = false;
	int stride = G.w * 4; size_t size = (size_t)stride * G.h;
	int fd = memfd_create("wayhorn-dialog", MFD_CLOEXEC);
	if (fd < 0) return;
	if (ftruncate(fd, size) < 0) { close(fd); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) { close(fd); return; }
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, G.w, G.h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct mw_buf *buf = calloc(1, sizeof *buf); buf->data = data; buf->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, buf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, G.w, G.h, stride);
	cairo_t *cr = cairo_create(cs); n_hits = 0; draw(cr); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(G.surface, wb, 0, 0); wl_surface_damage_buffer(G.surface, 0, 0, G.w, G.h); wl_surface_commit(G.surface);
}
#endif

/* ---------- input ---------- */

static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static uint32_t rep_key; static long rep_at; static int rep_rate = 25, rep_delay = 500;
static void mw_key(uint32_t key) {
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8); char t[16] = "";
	bool ctrl = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
	xkb_state_key_get_utf8(xkb_st, key + 8, t, sizeof t);
	if (!on_key(sym, t, ctrl)) {
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space) { if (focus_id) on_hit(focus_id); }
		else if (n_hits && (sym == XKB_KEY_Tab || sym == XKB_KEY_Right || sym == XKB_KEY_Down || sym == XKB_KEY_ISO_Left_Tab || sym == XKB_KEY_Left || sym == XKB_KEY_Up)) {
			bool back = sym == XKB_KEY_ISO_Left_Tab || sym == XKB_KEY_Left || sym == XKB_KEY_Up; int at = 0;
			for (int i = 0; i < n_hits; i++) if (hits[i].id == focus_id) at = i;
			focus_id = hits[(at + (back ? n_hits - 1 : 1)) % n_hits].id;
		}
	}
	redraw();
}
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) {
			if (xkb_st) xkb_state_unref(xkb_st);
			if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0); xkb_st = xkb_map ? xkb_state_new(xkb_map) : NULL;
			munmap(map, size);
		}
	}
	close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)sf; (void)keys; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; rep_key = 0;
#ifdef MW_POINTER_HOOK
	on_focus(false);
#endif
}
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp); }
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; rep_rate = r; rep_delay = del; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) { if (key == rep_key) rep_key = 0; return; }
	if (!xkb_st) return;
	rep_key = 0;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	if (rep_rate > 0 && xkb_keymap_key_repeats(xkb_map, key + 8) && sym != XKB_KEY_Return && sym != XKB_KEY_KP_Enter && sym != XKB_KEY_Escape) { rep_key = key; rep_at = mw_now() + rep_delay; }   /* a held Enter must not answer the next question too */
	mw_key(key);
}
static const struct wl_keyboard_listener kb_listener = { .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat };
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
#ifdef MW_POINTER_HOOK
	ptr_surf = sf;
#endif
	(void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
#ifdef MW_POINTER_HOOK
	on_pointer(sf, MW_MOVE, 0);
#endif
	redraw();
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; px = py = -1; mouse_down = false; pressed = 0; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)t; int was = hit(); px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
#ifdef MW_POINTER_HOOK
	if (on_pointer(ptr_surf, MW_MOVE, 0)) return;
#endif
	 if (hit() != was || mouse_down) redraw(); }
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button != BTN_LEFT) return;
	mouse_down = state == WL_POINTER_BUTTON_STATE_PRESSED;
#ifdef MW_POINTER_HOOK
	if (on_pointer(ptr_surf, mouse_down ? MW_PRESS : MW_RELEASE, 0)) { pressed = 0; return; }
#endif
#ifdef MW_OWN_PAINT
	if (mouse_down && !hit() && on_outside()) return;
#endif
	int h = hit(); if (mouse_down) { pressed = h; if (h) focus_id = h; } else { int was = pressed; pressed = 0; if (h && h == was) on_hit(h); }
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v;
#ifdef MW_OWN_PAINT
	on_wheel(wl_fixed_to_double(v));
#endif
}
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
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); G.configured = true; mw_paint(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) { (void)d; (void)t; (void)w; (void)h; (void)s;
#ifdef MW_OWN_PAINT
	if (w > 0 && h > 0 && (w != G.w || h != G.h)) on_resize(w, h);
#endif
}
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

static bool mw_connect(void) {
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return false; }
	wl_registry_add_listener(wl_display_get_registry(G.display), &reg_listener, NULL);
	wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return false; }
	return true;
}
static void mw_open(const char *app_id, const char *title, int w, int h) {
	G.w = w; G.h = h;
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);
	G.surface = wl_compositor_create_surface(G.compositor);
	G.xsurf = xdg_wm_base_get_xdg_surface(G.wm, G.surface); xdg_surface_add_listener(G.xsurf, &xs_listener, NULL);
	G.top = xdg_surface_get_toplevel(G.xsurf); xdg_toplevel_add_listener(G.top, &top_listener, NULL);
	xdg_toplevel_set_title(G.top, title); xdg_toplevel_set_app_id(G.top, app_id);
	xdg_toplevel_set_min_size(G.top, w, h); xdg_toplevel_set_max_size(G.top, w, h);
	wl_surface_commit(G.surface); G.running = true;
}
/* one turn of the loop: waits for the compositor, for `fd` (-1: none) or `ms`; true when fd has something. Sets G.running to false at the end */
static bool mw_turn(int fd, int ms) {
	if (G.dirty) mw_paint();
	if (!wl_loop_prepare(G.display)) { G.running = false; return false; }
	wl_display_flush(G.display);
	if (rep_key) { long left = rep_at - mw_now(); if (left < 0) left = 0; if (ms < 0 || left < ms) ms = (int)left; }
	struct pollfd pf[2] = { { wl_display_get_fd(G.display), POLLIN, 0 }, { fd, POLLIN, 0 } };
	int n = poll(pf, 2, ms);
	if (n > 0 && (pf[0].revents & (POLLIN | POLLHUP | POLLERR))) { if (wl_display_read_events(G.display) < 0) { G.running = false; return false; } } else wl_display_cancel_read(G.display);
	if (wl_display_dispatch_pending(G.display) < 0) { G.running = false; return false; }
	if (rep_key && xkb_st && mw_now() >= rep_at) { rep_at = mw_now() + 1000 / (rep_rate > 0 ? rep_rate : 25); mw_key(rep_key); }
	return n > 0 && fd >= 0 && pf[1].revents;
}
