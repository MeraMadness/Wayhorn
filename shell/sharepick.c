/* wayhorn-sharepick: "Share your screen", the chooser xdg-desktop-portal-wlr runs when OBS, a browser or a video call asks
 * to capture the screen (tools/portal/xdpw-config: chooser_type=dmenu). The portal writes the choices on stdin, one per
 * line ("Monitor: DP-1", "Window: title (app.id)"), and reads the chosen line back on stdout; nothing on stdout cancels.
 * Vista had no such dialog: it is drawn as a Vista dialog, a list box with the screens and the open windows in groups
 * (as Explorer groups its items), the app icon beside each window, Share and Cancel under it. */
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

#define W 440
#define H 400
#define ROW 30                              /* a choice: 24 px icon, title, the app's name in grey */
#define HDR 24                              /* a group heading */
#define LX 12
#define LY 38
#define LW (W - 24)
#define LH (H - 38 - 50)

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

struct item { char *line; char title[256], sub[128], icon[128]; bool window; };
static struct item items[128];
static int n_items, sel = -1, hover = -1, scroll;
static double px = -1, py = -1;
static bool mouse_down;
static long last_click_ms; static int last_click_item = -1;
static bool shared;

static const struct rect b_share = { W - 12 - 73 - 8 - 73, H - 35, 73, 23 }, b_cancel = { W - 12 - 73, H - 35, 73, 23 };
static bool in(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }

/* ---------- the choices ---------- */

static void read_choices(void) {
	char *line = NULL; size_t cap = 0; ssize_t n;
	/* screens first, then windows, each in the order the portal gave */
	struct item tmp[128]; int nt = 0;
	while ((n = getline(&line, &cap, stdin)) > 0 && nt < 128) {
		line[strcspn(line, "\r\n")] = 0;
		if (!*line) continue;
		struct item *it = &tmp[nt]; memset(it, 0, sizeof *it);
		it->line = strdup(line);
		if (!strncmp(line, "Monitor: ", 9)) {
			snprintf(it->title, sizeof it->title, "%s", line + 9);
			snprintf(it->sub, sizeof it->sub, "Entire screen");
			snprintf(it->icon, sizeof it->icon, "video-display");
		} else if (!strncmp(line, "Window: ", 8)) {
			it->window = true;
			const char *s = line + 8; size_t len = strlen(s);
			const char *open = len && s[len - 1] == ')' ? strrchr(s, '(') : NULL;
			if (open && open > s && open[-1] == ' ') {          /* "title (app.id)" */
				snprintf(it->title, sizeof it->title, "%.*s", (int)(open - 1 - s), s);
				snprintf(it->sub, sizeof it->sub, "%.*s", (int)(len - (size_t)(open - s) - 2), open + 1);
			} else snprintf(it->title, sizeof it->title, "%s", s);
			snprintf(it->icon, sizeof it->icon, "%s", it->sub[0] ? it->sub : "application-x-executable");
			if (!it->title[0]) snprintf(it->title, sizeof it->title, "%s", it->sub[0] ? it->sub : "(untitled)");
		} else {
			snprintf(it->title, sizeof it->title, "%s", line);
			snprintf(it->icon, sizeof it->icon, "video-display");
		}
		nt++;
	}
	free(line);
	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; i < nt; i++) if (tmp[i].window == (pass == 1)) items[n_items++] = tmp[i];
	if (n_items) sel = 0;
}

static void choose(void) {
	if (sel < 0 || sel >= n_items) return;
	printf("%s\n", items[sel].line);
	fflush(stdout);
	shared = true;
	G.running = false;
}

/* ---------- layout: the list's rows, with a heading before each group ---------- */

static int item_y(int i) {                  /* in list coordinates, before scrolling */
	int y = 0;
	for (int k = 0; k <= i; k++) {
		if (k == 0 || items[k].window != items[k - 1].window) y += HDR;
		if (k < i) y += ROW;
	}
	return y;
}
static int content_h(void) { return n_items ? item_y(n_items - 1) + ROW + 4 : 0; }
static void clamp_scroll(void) { int m = content_h() - (LH - 2); if (scroll > m) scroll = m; if (scroll < 0) scroll = 0; }
static int item_at(double x, double y) {
	if (x < LX + 1 || x >= LX + LW - 1 || y < LY + 1 || y >= LY + LH - 1) return -1;
	double ly = y - LY - 1 + scroll;
	for (int i = 0; i < n_items; i++) { int iy = item_y(i); if (ly >= iy && ly < iy + ROW) return i; }
	return -1;
}
static void show_sel(void) {
	if (sel < 0) return;
	int iy = item_y(sel);
	if (sel == 0 || items[sel].window != items[sel - 1].window) iy -= HDR;   /* keep its heading in view */
	if (iy < scroll) scroll = iy;
	if (item_y(sel) + ROW > scroll + LH - 2) scroll = item_y(sel) + ROW - (LH - 2);
	clamp_scroll();
}

/* ---------- drawing ---------- */

static void draw(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	ui_text(cr, "Segoe UI 12", "Choose what to share", 12, 8, W - 24, 0, 0 / 255.0, 51 / 255.0, 153 / 255.0, 1, false);   /* the main instruction blue */
	ui_list_box(cr, LX, LY, LW, LH);
	cairo_save(cr);
	cairo_rectangle(cr, LX + 1, LY + 1, LW - 2, LH - 2); cairo_clip(cr);
	cairo_translate(cr, LX + 1, LY + 1 - scroll);
	double rw = LW - 2;
	if (!n_items) ui_text(cr, ui_font, "Nothing can be shared right now.", 10, 10, rw - 20, 0, 0.43, 0.43, 0.43, 1, false);
	for (int i = 0; i < n_items; i++) {
		int y = item_y(i);
		if (i == 0 || items[i].window != items[i - 1].window) {          /* the group heading, Explorer's: dark blue, a line after it */
			const char *h = items[i].window ? "Windows" : "Screens";
			int tw = ui_text_width(ui_font, h);
			ui_text(cr, ui_font, h, 10, y - HDR + 5, rw - 20, 0, 30 / 255.0, 57 / 255.0, 91 / 255.0, 1, false);
			cairo_pattern_t *g = cairo_pattern_create_linear(18 + tw, 0, rw - 8, 0);
			cairo_pattern_add_color_stop_rgba(g, 0, 0.62, 0.73, 0.84, 1); cairo_pattern_add_color_stop_rgba(g, 1, 0.62, 0.73, 0.84, 0);
			cairo_rectangle(cr, 18 + tw, y - HDR + 13, rw - 26 - tw, 1); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
		}
		bool on = i == sel, hot = i == hover;
		if (on || hot) ui_glass_hover(cr, 4, y, rw - 8, ROW - 2, 3, on ? 1 : 0);
		cairo_surface_t *ic = items[i].window ? ui_window_icon(items[i].icon, items[i].title, 24) : ui_icon_or_app(items[i].icon, 24);
		if (!ic && items[i].window) ic = ui_icon_or_app("application-x-executable", 24);
		if (!ic && !items[i].window) ic = ui_icon_or_app("computer", 24);
		if (ic) { cairo_set_source_surface(cr, ic, 10, y + 2); cairo_paint(cr); }
		ui_text(cr, ui_font, items[i].title, 42, y + 1, rw - 52, 0, 0, 0, 0, 1, false);
		if (items[i].sub[0]) ui_text(cr, ui_font, items[i].sub, 42, y + 14, rw - 52, 0, 0.43, 0.43, 0.43, 1, false);
	}
	cairo_restore(cr);
	int ch = content_h();
	if (ch > LH - 2) {                                                      /* a scroll bar when the list is long */
		double th = (LH - 2) * (double)(LH - 2) / ch; if (th < 20) th = 20;
		double ty = LY + 1 + (LH - 2 - th) * scroll / (double)(ch - (LH - 2));
		ui_scrollbar_v(cr, LX + LW - 18, LY + 1, LH - 2, ty, th, false);
	}
	bool can = sel >= 0;
	bool hs = in(b_share, px, py), hc = in(b_cancel, px, py);
	ui_button_frame(cr, b_share.x, b_share.y, b_share.w, b_share.h, ui_button_state(can, hs, hs && mouse_down, true));
	ui_text_mn(cr, ui_font, "&Share", b_share.x, b_share.y + 4, b_share.w, 1, can ? 0 : 0.55, can ? 0 : 0.55, can ? 0 : 0.55, 1, false);
	ui_button_frame(cr, b_cancel.x, b_cancel.y, b_cancel.w, b_cancel.h, ui_button_state(true, hc, hc && mouse_down, false));
	ui_text(cr, ui_font, "Cancel", b_cancel.x, b_cancel.y + 4, b_cancel.w, 1, 0, 0, 0, 1, false);
}

/* ---------- buffer ---------- */

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) { struct buf *buf = data; wl_buffer_destroy(b); munmap(buf->data, buf->size); free(buf); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };
static void redraw(void) {
	if (!G.configured) return;
	int stride = W * 4; size_t size = (size_t)stride * H;
	int fd = memfd_create("wayhorn-sharepick", MFD_CLOEXEC);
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
	if (sym == XKB_KEY_Escape) { G.running = false; return; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { choose(); return; }
	if (sym == XKB_KEY_Up && sel > 0) sel--;
	else if (sym == XKB_KEY_Down && sel < n_items - 1) sel++;
	else if (sym == XKB_KEY_Home && n_items) sel = 0;
	else if (sym == XKB_KEY_End && n_items) sel = n_items - 1;
	else if (sym == XKB_KEY_s || sym == XKB_KEY_S) { if (xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE)) { choose(); return; } }
	show_sel();
	redraw();
}
static const struct wl_keyboard_listener kb_listener = { .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat };

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); hover = item_at(px, py); redraw(); }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; px = py = -1; hover = -1; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	int h = item_at(px, py); bool was = in(b_share, px, py) || in(b_cancel, px, py);
	if (h != hover || was || mouse_down) { hover = h; redraw(); }
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button != BTN_LEFT) return;
	mouse_down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (mouse_down) {
		int i = item_at(px, py);
		if (i >= 0) {
			long now = now_ms();
			bool dbl = i == last_click_item && now - last_click_ms <= ui_double_click_ms();
			sel = i; last_click_item = i; last_click_ms = now;
			if (dbl) { choose(); return; }                  /* a double click shares at once */
		}
		redraw(); return;
	}
	if (in(b_share, px, py)) { choose(); return; }
	if (in(b_cancel, px, py)) { G.running = false; return; }
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (a != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
	scroll += (int)(wl_fixed_to_double(v) * 2); clamp_scroll(); hover = item_at(px, py); redraw();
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

int main(void) {
	read_choices();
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
	xdg_toplevel_set_title(G.top, "Share your screen");
	xdg_toplevel_set_app_id(G.top, "wayhorn-sharepick");
	xdg_toplevel_set_min_size(G.top, W, H);
	xdg_toplevel_set_max_size(G.top, W, H);
	wl_surface_commit(G.surface);
	G.running = true;
	while (G.running && wl_display_dispatch(G.display) != -1) {}
	return shared ? 0 : 1;
}
