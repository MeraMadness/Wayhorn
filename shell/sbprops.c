/* wayhorn-sbprops: "Wayhorn Sidebar Properties" (right-click the sidebar's tray icon > Properties), laid out from the
 * real Vista dialog. It edits ~/.config/wayhorn/sidebar-settings, which the running sidebar watches:
 *     autostart=1|0   show the sidebar at login (0: it starts closed, the tray icon opens it)
 *     ontop=0|1       keep the sidebar above windows
 *     side=right|left
 *     monitor=1|2     1 = the primary monitor
 * OK applies and closes, Apply applies, Cancel / Esc / the close button discard. */
#define _GNU_SOURCE
#include <cairo.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <signal.h>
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

#define W 384
#define H 405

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

struct settings { bool autostart, ontop, left; int monitor; };
static struct settings cur, saved;
static double px = -1, py = -1;
static bool mouse_down;

enum { C_START, C_TOP, C_RIGHT, C_LEFT, C_MON, B_VIEW, B_RESTORE, L_HELP, B_OK, B_CANCEL, B_APPLY, N_CTL };
static const struct rect ctl[N_CTL] = {
	[C_START] = { 20, 42, 260, 18 }, [C_TOP] = { 30, 102, 300, 18 },
	[C_RIGHT] = { 30, 148, 70, 18 }, [C_LEFT] = { 30, 171, 70, 18 }, [C_MON] = { 186, 194, 35, 20 },
	[B_VIEW] = { 31, 272, 238, 21 }, [B_RESTORE] = { 31, 302, 238, 21 }, [L_HELP] = { 21, 346, 190, 18 },
	[B_OK] = { 144, 378, 72, 21 }, [B_CANCEL] = { 224, 378, 72, 21 }, [B_APPLY] = { 304, 378, 73, 21 },
};

/* ---------- settings file ---------- */

static void cfg_path(char *out, size_t n, const char *name) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/%s", home ? home : ".", name);
}
static void load(void) {
	cur = (struct settings){ true, false, false, 1 };
	char p[600], line[128];
	cfg_path(p, sizeof p, "sidebar-settings");
	FILE *f = fopen(p, "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			int v;
			if (sscanf(line, "autostart=%d", &v) == 1) cur.autostart = v != 0;
			else if (sscanf(line, "ontop=%d", &v) == 1) cur.ontop = v != 0;
			else if (!strncmp(line, "side=left", 9)) cur.left = true;
			else if (sscanf(line, "monitor=%d", &v) == 1) cur.monitor = v == 2 ? 2 : 1;
		}
		fclose(f);
	}
	saved = cur;
}
static void save(void) {
	char p[600], dir[600];
	cfg_path(p, sizeof p, "sidebar-settings");
	snprintf(dir, sizeof dir, "%s", p);
	*strrchr(dir, '/') = 0;
	mkdir(dir, 0755);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "autostart=%d\nontop=%d\nside=%s\nmonitor=%d\n", cur.autostart, cur.ontop, cur.left ? "left" : "right", cur.monitor);
	fclose(f);
	saved = cur;
}
static bool dirty(void) {
	return cur.autostart != saved.autostart || cur.ontop != saved.ontop || cur.left != saved.left || cur.monitor != saved.monitor;
}

/* the sidebar's gadget list: one id per line */
static bool gadget_on(const char *id) {
	char p[600], line[128];
	cfg_path(p, sizeof p, "sidebar");
	FILE *f = fopen(p, "r");
	if (!f) return !strcmp(id, "clock") || !strcmp(id, "feed") || !strcmp(id, "slideshow");
	bool found = false;
	while (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; if (!strcmp(line, id)) found = true; }
	fclose(f);
	return found;
}
static bool defaults_missing(void) { return !gadget_on("clock") || !gadget_on("feed") || !gadget_on("slideshow"); }
static void restore_defaults(void) {
	char p[600], dir[600];
	cfg_path(p, sizeof p, "sidebar");
	snprintf(dir, sizeof dir, "%s", p);
	*strrchr(dir, '/') = 0;
	mkdir(dir, 0755);
	static const char *def[3] = { "clock", "feed", "slideshow" };
	FILE *f = fopen(p, "a");
	if (!f) return;
	for (int i = 0; i < 3; i++) if (!gadget_on(def[i])) fprintf(f, "%s\n", def[i]);
	fclose(f);
}
static void spawn(const char *a, const char *b, const char *c) {
	if (fork() == 0) { setsid(); execlp(a, a, b, c, (char *)NULL); _exit(127); }
}
static void list_running(void) {
	static const char *ids[] = { "clock", "feed", "slideshow", "calendar", "cpu", "notes", "weather" };
	static const char *names[] = { "Clock", "Feed Headlines", "Slide Show", "Calendar", "CPU Meter", "Notes", "Weather" };
	char msg[512] = "";
	for (int i = 0; i < 7; i++) if (gadget_on(ids[i])) { strncat(msg, names[i], sizeof msg - strlen(msg) - 2); strncat(msg, "\n", sizeof msg - strlen(msg) - 1); }
	if (!*msg) snprintf(msg, sizeof msg, "No gadgets are running.");
	spawn("notify-send", "Running gadgets", msg);
}

/* ---------- drawing ---------- */

static void col(cairo_t *cr, uint32_t rgb, double a) {
	cairo_set_source_rgba(cr, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, a);
}
static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}
static void label(cairo_t *cr, const char *s, double x, double y, double w, int align, uint32_t rgb) {
	ui_text_mn(cr, ui_font, s, x, y, w, align, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, 1, false);
}
static bool in(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

static void group(cairo_t *cr, double x, double y, double w, double h, const char *title) {
	if (!ui_vstyle_control(cr, "controls/groupbox", 0, x, y + 8, w, h - 8)) { rounded(cr, x + 0.5, y + 8.5, w - 1, h - 9, 3);
	col(cr, 0xd5dfe5, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
	int tw = ui_text_width(ui_font, title);
	col(cr, 0xffffff, 1); cairo_rectangle(cr, x + 7, y, tw + 6, 17); cairo_fill(cr);
	label(cr, title, x + 10, y, tw + 8, 0, 0x000000);
}
static void checkbox(cairo_t *cr, double x, double y, bool on, const char *text, bool hot) {
	ui_checkbox(cr, x, y, on, true, hot, hot && mouse_down);
	label(cr, text, x + 17, y - 3, 320, 0, 0x000000);
}
static void radio(cairo_t *cr, double x, double y, bool on, const char *text, bool hot) {
	ui_radio(cr, x, y, on, true, hot, hot && mouse_down);
	label(cr, text, x + 17, y - 3, 100, 0, 0x000000);
}
static void button(cairo_t *cr, struct rect r, const char *text, bool enabled, bool hot, bool def) {
	ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(enabled, hot, hot && enabled && mouse_down, def));
	label(cr, text, r.x, r.y + 3, r.w, 1, enabled ? 0x000000 : 0x8c8c8c);
}

static void draw(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	/* the tab and its page */
	col(cr, 0xffffff, 1); cairo_rectangle(cr, 4, 24, 376, 345); cairo_fill(cr);
	col(cr, 0x898c95, 1); cairo_set_line_width(cr, 1);
	cairo_rectangle(cr, 4.5, 24.5, 375, 344); cairo_stroke(cr);
	col(cr, 0xffffff, 1); cairo_rectangle(cr, 5, 3, 51, 22); cairo_fill(cr);
	col(cr, 0x898c95, 1);
	cairo_move_to(cr, 4.5, 24); cairo_line_to(cr, 4.5, 3.5); cairo_line_to(cr, 56.5, 3.5); cairo_line_to(cr, 56.5, 24); cairo_stroke(cr);
	label(cr, "Sidebar", 5, 7, 51, 1, 0x000000);

	checkbox(cr, ctl[C_START].x, ctl[C_START].y + 2, cur.autostart, "&Start Sidebar when Windows starts", in(ctl[C_START], px, py));
	group(cr, 20, 74, 344, 153, "Arrangement");
	checkbox(cr, ctl[C_TOP].x, ctl[C_TOP].y + 2, cur.ontop, "S&idebar is always on top of other windows", in(ctl[C_TOP], px, py));
	label(cr, "Display Sidebar on this side of screen:", 30, 127, 320, 0, 0x000000);
	radio(cr, ctl[C_RIGHT].x, ctl[C_RIGHT].y + 2, !cur.left, "&Right", in(ctl[C_RIGHT], px, py));
	radio(cr, ctl[C_LEFT].x, ctl[C_LEFT].y + 2, cur.left, "&Left", in(ctl[C_LEFT], px, py));
	label(cr, "Display Sidebar on &monitor:", 30, 197, 160, 0, 0x000000);
	{ /* the monitor drop-down */
		struct rect r = ctl[C_MON];
		bool hot = in(r, px, py);
		cairo_pattern_t *g = cairo_pattern_create_linear(0, r.y, 0, r.y + r.h);
		cairo_pattern_add_color_stop_rgb(g, 0, 0.97, 0.97, 0.97); cairo_pattern_add_color_stop_rgb(g, 1, 0.86, 0.86, 0.86);
		rounded(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1, 2);
		cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
		col(cr, hot ? 0x3c7fb1 : 0x707070, 1); cairo_stroke(cr);
		char m[4]; snprintf(m, sizeof m, "%d", cur.monitor);
		label(cr, m, r.x + 6, r.y + 2, 14, 0, 0x000000);
		col(cr, 0x202020, 1); cairo_move_to(cr, r.x + 21, r.y + 8); cairo_line_to(cr, r.x + 29, r.y + 8); cairo_line_to(cr, r.x + 25, r.y + 12.5); cairo_fill(cr);
	}
	group(cr, 20, 245, 344, 91, "Maintenance");
	button(cr, ctl[B_VIEW], "View list of running &gadgets", true, in(ctl[B_VIEW], px, py), false);
	button(cr, ctl[B_RESTORE], "Restore gadgets installed with &Windows", defaults_missing(), in(ctl[B_RESTORE], px, py), false);
	label(cr, "How do I customize Wayhorn Sidebar?", ctl[L_HELP].x, ctl[L_HELP].y, 230, 0, 0x0033cc);
	{ col(cr, 0x0033cc, 1); cairo_rectangle(cr, ctl[L_HELP].x, ctl[L_HELP].y + 16, ui_text_width(ui_font, "How do I customize Wayhorn Sidebar?"), 1); cairo_fill(cr); }
	button(cr, ctl[B_OK], "OK", true, in(ctl[B_OK], px, py), true);
	button(cr, ctl[B_CANCEL], "Cancel", true, in(ctl[B_CANCEL], px, py), false);
	button(cr, ctl[B_APPLY], "&Apply", dirty(), in(ctl[B_APPLY], px, py), false);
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
	int fd = memfd_create("wayhorn-sbprops", MFD_CLOEXEC);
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
	if (sym == XKB_KEY_Escape) G.running = false;
	else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { save(); G.running = false; }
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
	double ox = px, oy = py;
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	for (int i = 0; i < N_CTL; i++) if (in(ctl[i], ox, oy) != in(ctl[i], px, py)) { redraw(); break; }
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button == BTN_LEFT) mouse_down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_PRESSED) { redraw(); return; }
	if (button != BTN_LEFT || state != WL_POINTER_BUTTON_STATE_RELEASED) return;
	for (int i = 0; i < N_CTL; i++) {
		if (!in(ctl[i], px, py)) continue;
		switch (i) {
		case C_START: cur.autostart = !cur.autostart; break;
		case C_TOP: cur.ontop = !cur.ontop; break;
		case C_RIGHT: cur.left = false; break;
		case C_LEFT: cur.left = true; break;
		case C_MON: cur.monitor = cur.monitor == 1 ? 2 : 1; break;
		case B_VIEW: list_running(); break;
		case B_RESTORE: if (defaults_missing()) restore_defaults(); break;
		case L_HELP: spawn("xdg-open", "https://en.wikipedia.org/wiki/Windows_Sidebar", NULL); break;
		case B_OK: save(); G.running = false; return;
		case B_CANCEL: G.running = false; return;
		case B_APPLY: if (dirty()) save(); break;
		}
		redraw();
		return;
	}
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

int main(void) {
	ui_init(); ui_dark_text(true);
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
	xdg_toplevel_set_title(G.top, "Wayhorn Sidebar Properties");
	xdg_toplevel_set_app_id(G.top, "wayhorn-sbprops");
	xdg_toplevel_set_min_size(G.top, W, H);
	xdg_toplevel_set_max_size(G.top, W, H);
	wl_surface_commit(G.surface);
	G.running = true;
	while (G.running && wl_display_dispatch(G.display) != -1) {}
	return 0;
}
