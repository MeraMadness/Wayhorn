/* wayhorn-shutdown: Vista's "Shut Down Windows" dialog (the Classic Start menu's Shut Down..., Alt+F4 on
 * the desktop). Measured in the VM at 96 dpi: client 411 x 228; a banner 72 px high, a horizontal gradient from (4,69,110) by
 * (28,110,137) to (22,120,120), with a 5 px orange line under it ((247,112,0) at the ends, (253,208,0) in the middle); the
 * icon at (19,90), "What do you want the computer to do?" at (66,87), the drop-down at (66,110) 270 x 21, the description
 * of the choice at (66,143), OK / Cancel / Help 73 x 23 at y 190 (x 163, 244, 325). The banner is the one of the
 * disc or of the theme in use (branding/). Vista's choices and texts; Sleep and Hibernate are offered when the kernel can do them. The last choice is remembered
 * (~/.config/wayhorn/shutdown "last=<label>"), as Vista does. */
#define _GNU_SOURCE
#include <cairo.h>
#include <linux/input-event-codes.h>
#include <pango/pangocairo.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#define W 411
#define H 228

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

/* the commands are the Start menu's (shell/startmenu.c pmenu) */
struct choice { const char *label, *desc, *cmd; };
static const struct choice all[] = {
	{ "Switch User", "Lets another user log on while your programs and files remain open.", "loginctl lock-sessions" },
	{ "Log off", "Ends your session, leaving the computer running on full power.",
	  "wayhorn-endsession logoff" },
	{ "Sleep", "Maintains your session, keeping the computer running on low-power with data still in memory.",
	  "wayhorn-lock & sleep 2; loginctl suspend || systemctl suspend || pm-suspend" },
	{ "Hibernate", "Saves your session and turns off the computer. When you turn it on, Windows restores your session.",
	  "wayhorn-lock & sleep 2; loginctl hibernate || systemctl hibernate" },
	{ "Restart", "Closes all open programs, shuts down Windows, and then starts Windows again.",
	  "wayhorn-endsession restart" },
	{ "Shut Down", "Closes all open programs, shuts down Windows, and then turns off your computer.",
	  "wayhorn-endsession shutdown" },
};
static int opts[8], n_opts, cur;          /* the offered choices (indexes into all[]) and the one shown */
static bool dd_open; static int dd_hover = -1;
static double px = -1, py = -1;
static bool mouse_down;

enum { C_COMBO, B_OK, B_CANCEL, B_HELP, N_CTL };
static const struct rect ctl[N_CTL] = {
	[C_COMBO] = { 66, 110, 270, 21 }, [B_OK] = { 163, 190, 73, 23 }, [B_CANCEL] = { 244, 190, 73, 23 }, [B_HELP] = { 325, 190, 73, 23 },
};
#define DD_ROW 13                          /* the drop-down's rows (Vista: 13 px, Tahoma-sized) */
static bool in(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

/* ---------- the choices ---------- */

static bool can(const char *state) {                 /* /sys/power/state lists "mem" (sleep) and "disk" (hibernate) */
	char buf[128] = ""; FILE *f = fopen("/sys/power/state", "r");
	if (f) { if (!fgets(buf, sizeof buf, f)) buf[0] = 0; fclose(f); }
	return strstr(buf, state) != NULL;
}
static void cfg(char *o, size_t n) { const char *h = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/shutdown", h ? h : "."); }
static void load(void) {
	for (int i = 0; i < (int)(sizeof all / sizeof *all); i++) {
		if (!strcmp(all[i].label, "Sleep") && !can("mem")) continue;
		if (!strcmp(all[i].label, "Hibernate") && !can("disk")) continue;
		opts[n_opts++] = i;
	}
	cur = n_opts - 1;                               /* Shut Down, until something else was chosen */
	char p[600], line[128]; cfg(p, sizeof p);
	FILE *f = fopen(p, "r"); if (!f) return;
	while (fgets(line, sizeof line, f)) {
		if (strncmp(line, "last=", 5)) continue;
		line[strcspn(line, "\r\n")] = 0;
		for (int k = 0; k < n_opts; k++) if (!strcmp(all[opts[k]].label, line + 5)) cur = k;
	}
	fclose(f);
}
static void go(void) {
	char p[600]; cfg(p, sizeof p);
	FILE *f = fopen(p, "w"); if (f) { fprintf(f, "last=%s\n", all[opts[cur]].label); fclose(f); }
	const char *cmd = all[opts[cur]].cmd;
	if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); }
	G.running = false;
}

/* ---------- drawing ---------- */

static void label(cairo_t *cr, const char *s, double x, double y, double w, int align, double g) { ui_text_mn(cr, ui_font, s, x, y, w, align, g, g, g, 1, false); }
static void wrap(cairo_t *cr, const char *s, double x, double y, double w) {   /* the description, on as many lines as it needs */
	PangoLayout *pl = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(ui_font);
	pango_layout_set_font_description(pl, fd); pango_layout_set_width(pl, (int)(w * PANGO_SCALE)); pango_layout_set_wrap(pl, PANGO_WRAP_WORD);
	pango_layout_set_text(pl, s, -1);
	cairo_move_to(cr, x, y); cairo_set_source_rgb(cr, 0, 0, 0); pango_cairo_show_layout(cr, pl);
	pango_font_description_free(fd); g_object_unref(pl);
}
static cairo_surface_t *art(const char *rel) {
	char p[1200]; cairo_surface_t *s = cairo_image_surface_create_from_png(ui_asset(rel, p, sizeof p));
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	return s;
}
static void banner(cairo_t *cr) {
	/* the theme's own banner (a Longhorn build's, 5259's), else that of your copy of Vista: the same art as About Windows, 413 px wide */
	static cairo_surface_t *b, *st; static bool looked;
	if (!looked) { looked = true; b = art("branding/banner.png"); if (b) st = art("branding/strip.png"); else { b = art("branding/vista_banner.png"); st = art("branding/vista_strip.png"); } }
	if (b) {
		cairo_set_source_surface(cr, b, -1, 0); cairo_paint(cr);
		if (st) { cairo_set_source_surface(cr, st, -1, 72); cairo_paint(cr); }
		return;
	}
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, W, 0);
	cairo_pattern_add_color_stop_rgb(g, 0.00, 4 / 255.0, 69 / 255.0, 110 / 255.0);
	cairo_pattern_add_color_stop_rgb(g, 0.24, 14 / 255.0, 85 / 255.0, 122 / 255.0);
	cairo_pattern_add_color_stop_rgb(g, 0.49, 28 / 255.0, 110 / 255.0, 137 / 255.0);
	cairo_pattern_add_color_stop_rgb(g, 0.73, 31 / 255.0, 121 / 255.0, 138 / 255.0);
	cairo_pattern_add_color_stop_rgb(g, 1.00, 20 / 255.0, 119 / 255.0, 117 / 255.0);
	cairo_rectangle(cr, 0, 0, W, 72); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	g = cairo_pattern_create_linear(0, 0, W, 0);
	cairo_pattern_add_color_stop_rgb(g, 0.0, 247 / 255.0, 112 / 255.0, 0);
	cairo_pattern_add_color_stop_rgb(g, 0.5, 253 / 255.0, 208 / 255.0, 0);
	cairo_pattern_add_color_stop_rgb(g, 1.0, 247 / 255.0, 115 / 255.0, 0);
	cairo_rectangle(cr, 0, 72, W, 5); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	/* where Vista has its logo: the name, in the light white of the Vista wordmark */
	PangoLayout *pl = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string("Segoe UI Light 21");
	pango_layout_set_font_description(pl, fd);
	pango_layout_set_markup(pl, "Wayhorn <span size=\"60%\">Shell</span>", -1);
	int tw, th; pango_layout_get_pixel_size(pl, &tw, &th);
	cairo_move_to(cr, (W - tw) / 2.0, 34 - th / 2.0); cairo_set_source_rgb(cr, 1, 1, 1); pango_cairo_show_layout(cr, pl);
	pango_font_description_free(fd); g_object_unref(pl);
	ui_text(cr, "Segoe UI 6", "\xc2\xa9 2026 Wayhorn", W - 118, 57, 110, 2, 0.85, 0.92, 0.95, 1, false);
}
static void draw(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	banner(cr);
	static cairo_surface_t *ic; static bool tried;          /* Vista's own (shell32.dll 16778), else the theme's computer */
	if (!tried) { tried = true; char p[700]; snprintf(p, sizeof p, "%s/shutdown/icon.png", ui_assets_dir()); ic = cairo_image_surface_create_from_png(p);
		if (cairo_surface_status(ic) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(ic); ic = ui_icon_or_app("computer", 32); if (ic) cairo_surface_reference(ic); } }
	if (ic) { cairo_set_source_surface(cr, ic, 21, 90); cairo_paint(cr); }
	label(cr, "&What do you want the computer to do?", 66, 87, 330, 0, 0);
	bool hot = in(ctl[C_COMBO], px, py);
	ui_combo_frame(cr, ctl[C_COMBO].x, ctl[C_COMBO].y, ctl[C_COMBO].w, ctl[C_COMBO].h, true, hot, dd_open);
	label(cr, all[opts[cur]].label, 70, 112, 240, 0, 0);
	wrap(cr, all[opts[cur]].desc, 66, 143, 285);           /* at most three lines fit above the buttons */
	for (int i = B_OK; i <= B_HELP; i++) {
		bool h = in(ctl[i], px, py);
		ui_button_frame(cr, ctl[i].x, ctl[i].y, ctl[i].w, ctl[i].h, ui_button_state(true, h, h && mouse_down, i == B_OK));
		label(cr, i == B_OK ? "OK" : i == B_CANCEL ? "Cancel" : "&Help", ctl[i].x, ctl[i].y + 4, ctl[i].w, 1, 0);
	}
	if (dd_open) {                                  /* the list, under the box, the current choice highlighted */
		double x = ctl[C_COMBO].x, y = ctl[C_COMBO].y + ctl[C_COMBO].h, w = ctl[C_COMBO].w;
		ui_list_box(cr, x, y, w, n_opts * DD_ROW + 2);
		for (int k = 0; k < n_opts; k++) {
			bool on = dd_hover >= 0 ? dd_hover == k : cur == k;
			if (on) { ui_set_highlight(cr); cairo_rectangle(cr, x + 1, y + 1 + k * DD_ROW, w - 2, DD_ROW); cairo_fill(cr); }
			ui_text(cr, ui_font, all[opts[k]].label, x + 3, y + k * DD_ROW - 1, w - 6, 0, on, on, on, 1, false);
		}
	}
}

/* ---------- buffer ---------- */

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) { struct buf *buf = data; wl_buffer_destroy(b); munmap(buf->data, buf->size); free(buf); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };
static void redraw(void) {
	if (!G.configured) return;
	int stride = W * 4; size_t size = (size_t)stride * H;
	int fd = memfd_create("wayhorn-shutdown", MFD_CLOEXEC);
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
	if (sym == XKB_KEY_Escape) { if (dd_open) dd_open = false; else G.running = false; }
	else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { if (dd_open) dd_open = false; else go(); }
	else if (sym == XKB_KEY_Up || sym == XKB_KEY_Left) { if (cur > 0) cur--; dd_hover = -1; }
	else if (sym == XKB_KEY_Down || sym == XKB_KEY_Right) { if (cur < n_opts - 1) cur++; dd_hover = -1; }
	else if (sym == XKB_KEY_F4) dd_open = !dd_open;
	else {                                           /* a letter: the next choice starting with it */
		char u[8] = ""; xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
		if (u[0] >= 'A' && u[0] <= 'z') for (int i = 1; i <= n_opts; i++) { int k2 = (cur + i) % n_opts; if ((all[opts[k2]].label[0] | 32) == (u[0] | 32)) { cur = k2; break; } }
	}
	if (G.running) redraw();
}
static const struct wl_keyboard_listener kb_listener = { .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat };

static int dd_row_at(double x, double y) {
	if (!dd_open) return -1;
	double lx = ctl[C_COMBO].x, ly = ctl[C_COMBO].y + ctl[C_COMBO].h + 1;
	if (x < lx || x >= lx + ctl[C_COMBO].w || y < ly) return -1;
	int k = (int)((y - ly) / DD_ROW);
	return k >= 0 && k < n_opts ? k : -1;
}
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); redraw(); }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; px = py = -1; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); dd_hover = dd_row_at(px, py); redraw();
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button != BTN_LEFT) return;
	mouse_down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
		int k = dd_row_at(px, py);
		if (dd_open) { if (k >= 0) cur = k; dd_open = false; dd_hover = -1; }
		else if (in(ctl[C_COMBO], px, py)) dd_open = true;
		redraw(); return;
	}
	if (in(ctl[B_OK], px, py)) { go(); return; }
	if (in(ctl[B_CANCEL], px, py)) { G.running = false; return; }
	if (in(ctl[B_HELP], px, py)) { if (fork() == 0) { setsid(); execlp("wayhorn-help", "wayhorn-help", (char *)NULL); _exit(127); } }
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
	signal(SIGCHLD, SIG_IGN);
	ui_init();
	ui_dark_text(true);
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	load();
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
	xdg_toplevel_set_title(G.top, "Shut Down Windows");
	xdg_toplevel_set_app_id(G.top, "wayhorn-shutdown");
	xdg_toplevel_set_min_size(G.top, W, H);
	xdg_toplevel_set_max_size(G.top, W, H);        /* fixed size: the compositor gives it a close button only, as Vista's */
	wl_surface_commit(G.surface);
	G.running = true;
	while (G.running && wl_display_dispatch(G.display) != -1) {}
	return 0;
}
