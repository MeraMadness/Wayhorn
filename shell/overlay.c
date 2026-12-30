#define _GNU_SOURCE
#include <time.h>
#include <errno.h>
#include <math.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"

#include "outsel.h"
#include "keyrep.h"
#include "overlay.h"
#include "paintbuf.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

static struct {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct wl_output *output;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *ls;
	int w, h;
	bool configured, running;
	const struct overlay_ops *ops;
	void *user;
	double px, py;
	struct xkb_context *xkb_ctx;
	struct xkb_keymap *xkb_map;
	struct xkb_state *xkb_st;
} O;

void overlay_quit(void) { O.running = false; }

/* 1 = Ctrl, 2 = Shift, 4 = Alt currently held (from the keyboard events the compositor sent) */
static bool raw_ctrl, raw_shift, raw_alt;                         /* also taken from the key events themselves: a compositor that sends no modifier state still works */
int overlay_mods(void) {
	int raw = (raw_ctrl ? 1 : 0) | (raw_shift ? 2 : 0) | (raw_alt ? 4 : 0);
	if (!O.xkb_st) return raw;
	return raw | (xkb_state_mod_name_is_active(O.xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0 ? 1 : 0) | (xkb_state_mod_name_is_active(O.xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0 ? 2 : 0) | (xkb_state_mod_name_is_active(O.xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0 ? 4 : 0);
}

void overlay_set_keyboard(bool wanted) {
	if (!O.ls) return;
	zwlr_layer_surface_v1_set_keyboard_interactivity(O.ls, wanted ? 1 : 0);
	if (O.surface) wl_surface_commit(O.surface);
	wl_display_flush(O.display);
}

/* ---------- drawing ---------- */

static struct paintbuf PB;   /* repainting: see paintbuf.h */

static bool hidden;                 /* the sidebar was closed from its tray icon: nothing is drawn */
static int full_exclusive;
static void overlay_draw(cairo_t *cr, int w, int h, void *user) {
	(void)user;
	if (!hidden && O.ops->draw) O.ops->draw(cr, w, h, O.user);
}

bool overlay_start_hidden;
int overlay_extra_fd = -1;
void (*overlay_extra_cb)(void);

void overlay_redraw(void) {
	if (!O.configured) return;
	PB.display = O.display; PB.shm = O.shm; PB.surface = O.surface;
	PB.draw = overlay_draw;
	PB.w = O.w; PB.h = O.h;
	pb_request(&PB);
}

/* ---------- input ---------- */

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) {
			if (O.xkb_st) xkb_state_unref(O.xkb_st);
			if (O.xkb_map) xkb_keymap_unref(O.xkb_map);
			O.xkb_map = xkb_keymap_new_from_string(O.xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0);
			O.xkb_st = xkb_state_new(O.xkb_map);
			munmap(map, size);
		}
	}
	close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) {
	(void)d; (void)k; (void)s; (void)sf; (void)keys;
}
void (*overlay_kb_leave_hook)(void);
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) {
	(void)d; (void)k; (void)s;
	kr_stop();
	if (sf != O.surface) return;      /* the popup menu (gone already: NULL) handing the keyboard back is not the user leaving */
	if (overlay_kb_leave_hook) overlay_kb_leave_hook();     /* the user went to another window: a surface that asked for the keyboard gives it back */
}
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
	(void)d; (void)k; (void)s;
	if (O.xkb_st) xkb_state_update_mask(O.xkb_st, dep, lat, lock, 0, 0, grp);
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; kr_info(r, del); }
bool overlay_repeat_delete;
static void key_to_program(uint32_t key) {
	xkb_keysym_t sym = xkb_state_key_get_one_sym(O.xkb_st, key + 8);
	char utf8[8] = "";
	int n = xkb_state_key_get_utf8(O.xkb_st, key + 8, utf8, sizeof utf8);
	if (n <= 0) utf8[0] = 0;
	O.ops->key(sym, utf8, O.user);
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	{ bool dn = state == WL_KEYBOARD_KEY_STATE_PRESSED; if (key == 29 || key == 97) raw_ctrl = dn; else if (key == 42 || key == 54) raw_shift = dn; else if (key == 56 || key == 100) raw_alt = dn; }
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) { kr_up(key); return; }
	if (!O.xkb_st || !O.ops->key) return;
	kr_press(O.xkb_map, O.xkb_st, key);                       /* held down it comes again; Delete only where it deletes text, not files */
	xkb_keysym_t sym = xkb_state_key_get_one_sym(O.xkb_st, key + 8);
	key_to_program(key);
	if ((sym == XKB_KEY_Delete || sym == XKB_KEY_KP_Delete) && !overlay_repeat_delete) kr_up(key);
}
static const struct wl_keyboard_listener kb_listener = {
	kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat,
};

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)s; (void)sf;
	O.px = wl_fixed_to_double(x); O.py = wl_fixed_to_double(y);
	if (O.ops->motion) O.ops->motion(O.px, O.py, O.user);
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {
	(void)d; (void)p; (void)s; (void)sf;
	O.px = O.py = -1;
	if (O.ops->motion) O.ops->motion(-1, -1, O.user);
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	O.px = wl_fixed_to_double(x); O.py = wl_fixed_to_double(y);
	if (O.ops->motion) O.ops->motion(O.px, O.py, O.user);
}
static uint32_t press_serial;
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)t;
	if (state == WL_POINTER_BUTTON_STATE_PRESSED) press_serial = serial;
	if (O.ops->button)
		O.ops->button(state == WL_POINTER_BUTTON_STATE_PRESSED, button, O.px, O.py, O.user);
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && O.ops->axis) O.ops->axis(wl_fixed_to_double(v), O.user);
}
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
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !O.pointer) {
		O.pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(O.pointer, &ptr_listener, NULL);
	}
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !O.keyboard) {
		O.keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(O.keyboard, &kb_listener, NULL);
	}
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

/* ---------- layer surface + registry ---------- */

static void ls_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
	(void)d;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	bool same = O.configured && O.w == (int)w && O.h == (int)h;
	O.w = w; O.h = h;
	O.configured = true;
	if (same) { wl_surface_commit(O.surface); return; } /* a re-sent configure: nothing to repaint */
	overlay_redraw();
}
static void ls_closed(void *d, struct zwlr_layer_surface_v1 *ls) { (void)d; (void)ls; O.running = false; }
static const struct zwlr_layer_surface_v1_listener ls_listener = { ls_configure, ls_closed };

/* ---------- a popup above the windows ----------
 * The desktop lives on the background layer, under every window: its context menu would open under them too. The menu
 * gets a second surface of the same size on the top layer, so the pointer coordinates match the main surface's and the
 * same input callbacks serve both; a click outside the menu lands on the popup and closes it, as in Windows. */
static struct { struct wl_surface *s; struct zwlr_layer_surface_v1 *ls; int w, h; bool configured; struct paintbuf pb; } P;
void (*overlay_popup_draw)(cairo_t *cr, int w, int h);
static void popup_paint(cairo_t *cr, int w, int h, void *u) { (void)u; if (overlay_popup_draw) overlay_popup_draw(cr, w, h); }
bool overlay_popup_shown(void) { return P.s != NULL; }
void overlay_popup_redraw(void) {
	if (!P.s || !P.configured) return;
	P.pb.display = O.display; P.pb.shm = O.shm; P.pb.surface = P.s; P.pb.draw = popup_paint;
	P.pb.w = P.w; P.pb.h = P.h;
	pb_request(&P.pb);
}
static void popup_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
	(void)d;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	bool same = P.configured && P.w == (int)w && P.h == (int)h;
	P.w = w; P.h = h; P.configured = true;
	if (same) { wl_surface_commit(P.s); return; }
	overlay_popup_redraw();
}
static void popup_closed(void *d, struct zwlr_layer_surface_v1 *ls) { (void)d; (void)ls; overlay_popup_close(); }
static const struct zwlr_layer_surface_v1_listener popup_listener = { popup_configure, popup_closed };
void overlay_popup_open(void) {
	if (P.s || !O.layer_shell || !O.compositor) return;
	P.s = wl_compositor_create_surface(O.compositor);
	P.ls = zwlr_layer_shell_v1_get_layer_surface(O.layer_shell, P.s, O.output, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "wayhorn-popup");
	zwlr_layer_surface_v1_set_anchor(P.ls, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_exclusive_zone(P.ls, 0);                 /* the same area as the desktop: above the taskbar */
	zwlr_layer_surface_v1_set_keyboard_interactivity(P.ls, 1);         /* Esc and the arrows reach the menu */
	zwlr_layer_surface_v1_add_listener(P.ls, &popup_listener, NULL);
	wl_surface_commit(P.s);
	wl_display_flush(O.display);
}
void overlay_popup_close(void) {
	if (!P.s) return;
	pb_free(&P.pb);
	memset(&P.pb, 0, sizeof P.pb);
	zwlr_layer_surface_v1_destroy(P.ls);
	wl_surface_destroy(P.s);
	P.s = NULL; P.ls = NULL; P.configured = false;
	wl_display_flush(O.display);
}

/* ---------- drag and drop (a drop target for the sidebar) ---------- */

#define DND_MIME "application/x-wayhorn-gadget"
static struct wl_data_device_manager *ddm;
static struct wl_data_device *ddev;
static struct wl_data_offer *pending_offer, *cur_offer;
static bool pending_ok, cur_ok, pending_uri, cur_uri;
static double dnd_x, dnd_y;

/* ---- a drag that starts here (the desktop's files going to another application) ---- */
void (*overlay_drag_motion_cb)(double x, double y);   /* our own drag is over this surface */
void (*overlay_drag_drop_cb)(double x, double y);     /* ... and was dropped on it */
void (*overlay_drag_end_cb)(void);                    /* the drag is over (dropped elsewhere, or cancelled) */
static struct wl_data_source *drag_src; static char *drag_payload; static bool drag_self;
static void ds_target(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void ds_send(void *d, struct wl_data_source *s, const char *mime, int32_t fd) {
	(void)d; (void)s;
	if (drag_payload) {
		if (!strcmp(mime, "text/uri-list")) { ssize_t w = write(fd, drag_payload, strlen(drag_payload)); (void)w; }
		else { char *g = NULL; if (asprintf(&g, "copy\n%s", drag_payload) > 0) { ssize_t w = write(fd, g, strlen(g)); (void)w; free(g); } }
	}
	close(fd);
}
static void drag_done(void) {
	if (drag_src) { wl_data_source_destroy(drag_src); drag_src = NULL; }
	free(drag_payload); drag_payload = NULL; drag_self = false;
	if (overlay_drag_end_cb) overlay_drag_end_cb();
}
static void ds_cancelled(void *d, struct wl_data_source *s) { (void)d; (void)s; drag_done(); }
static void ds_performed(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void ds_finished(void *d, struct wl_data_source *s) { (void)d; (void)s; drag_done(); }
static void ds_action(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }
static const struct wl_data_source_listener ds_listener = { ds_target, ds_send, ds_cancelled, ds_performed, ds_finished, ds_action };
bool overlay_drag_active(void) { return drag_src != NULL; }
static struct wl_data_device_manager *ddm;
static struct wl_data_device *ddev;
bool overlay_start_drag(const char *uris, cairo_surface_t *icon, int w, int h) {
	if (!ddm || !ddev || drag_src || !press_serial) return false;
	drag_payload = strdup(uris);
	drag_src = wl_data_device_manager_create_data_source(ddm);
	wl_data_source_add_listener(drag_src, &ds_listener, NULL);
	wl_data_source_offer(drag_src, "text/uri-list"); wl_data_source_offer(drag_src, "x-special/gnome-copied-files");
	wl_data_source_set_actions(drag_src, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY | WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);
	struct wl_surface *is = NULL;
	if (icon && w > 0 && h > 0) {
		int stride = w * 4; size_t size = (size_t)stride * h; int fd = memfd_create("wayhorn-overlay-drag", MFD_CLOEXEC);
		if (fd >= 0 && ftruncate(fd, size) == 0) {
			void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
			struct wl_shm_pool *pool = wl_shm_create_pool(O.shm, fd, size);
			struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
			wl_shm_pool_destroy(pool);
			cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride);
			cairo_t *cr = cairo_create(cs); cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_paint(cr); cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
			cairo_set_source_surface(cr, icon, 0, 0); cairo_paint_with_alpha(cr, 0.85); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
			is = wl_compositor_create_surface(O.compositor);
			wl_surface_attach(is, wb, -w / 2, -h / 2); wl_surface_damage_buffer(is, 0, 0, w, h); wl_surface_commit(is);
		}
		if (fd >= 0) close(fd);
	}
	wl_data_device_start_drag(ddev, drag_src, O.surface, is, press_serial);
	wl_display_flush(O.display);
	return true;
}

static void offer_mime(void *d, struct wl_data_offer *o, const char *mime) {
	(void)d;
	if (o != pending_offer) return;
	if (!strcmp(mime, DND_MIME)) pending_ok = true;
	else if (!strcmp(mime, "text/uri-list") && O.ops && O.ops->dnd_drop_uris) pending_uri = true;
}
static void offer_source_actions(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static void offer_action(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener offer_listener = { offer_mime, offer_source_actions, offer_action };

static void dd_data_offer(void *d, struct wl_data_device *dev, struct wl_data_offer *o) {
	(void)d; (void)dev;
	pending_offer = o; pending_ok = false; pending_uri = false;
	wl_data_offer_add_listener(o, &offer_listener, NULL);
}
static void dd_enter(void *d, struct wl_data_device *dev, uint32_t serial, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o) {
	(void)d; (void)dev; (void)sf;
	if (drag_src && o) {                                                   /* our own drag came back over us: it is a move inside this surface */
		cur_offer = o; drag_self = true; dnd_x = wl_fixed_to_double(x); dnd_y = wl_fixed_to_double(y);
		if (wl_proxy_get_version((struct wl_proxy *)o) >= 3) wl_data_offer_set_actions(o, WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE, WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);
		wl_data_offer_accept(o, serial, "text/uri-list");
		if (overlay_drag_motion_cb) overlay_drag_motion_cb(dnd_x, dnd_y);
		return;
	}
	cur_offer = o; cur_uri = o && o == pending_offer && !pending_ok && pending_uri;
	cur_ok = o && o == pending_offer && (pending_ok || pending_uri);
	dnd_x = wl_fixed_to_double(x); dnd_y = wl_fixed_to_double(y);
	if (!cur_ok) return;
	if (wl_proxy_get_version((struct wl_proxy *)o) >= 3) wl_data_offer_set_actions(o, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
	wl_data_offer_accept(o, serial, cur_uri ? "text/uri-list" : DND_MIME);
	if (!cur_uri && O.ops->dnd_motion) O.ops->dnd_motion(dnd_x, dnd_y, O.user);
}
static void dd_leave(void *d, struct wl_data_device *dev) {
	(void)d; (void)dev;
	if (drag_self) { drag_self = false; if (cur_offer) wl_data_offer_destroy(cur_offer); cur_offer = NULL; cur_ok = false; pending_offer = NULL; return; }
	if (cur_ok && !cur_uri && O.ops->dnd_leave) O.ops->dnd_leave(O.user);
	if (cur_offer) wl_data_offer_destroy(cur_offer);
	cur_offer = NULL; cur_ok = false; pending_offer = NULL;
}
static void dd_motion(void *d, struct wl_data_device *dev, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)dev; (void)t;
	dnd_x = wl_fixed_to_double(x); dnd_y = wl_fixed_to_double(y);
	if (drag_self) { if (overlay_drag_motion_cb) overlay_drag_motion_cb(dnd_x, dnd_y); return; }
	if (cur_ok && !cur_uri && O.ops->dnd_motion) O.ops->dnd_motion(dnd_x, dnd_y, O.user);
}
static void dd_drop(void *d, struct wl_data_device *dev) {
	(void)d; (void)dev;
	if (drag_self && cur_offer) {
		if (overlay_drag_drop_cb) overlay_drag_drop_cb(dnd_x, dnd_y);
		if (wl_proxy_get_version((struct wl_proxy *)cur_offer) >= 3) wl_data_offer_finish(cur_offer);
		wl_data_offer_destroy(cur_offer); cur_offer = NULL; drag_self = false; pending_offer = NULL; return;
	}
	if (!cur_offer || !cur_ok) return;
	int fds[2];
	if (pipe(fds) < 0) return;
	wl_data_offer_receive(cur_offer, cur_uri ? "text/uri-list" : DND_MIME, fds[1]);
	close(fds[1]);
	wl_display_flush(O.display);
	char buf[8192];
	size_t n = 0;
	struct pollfd p = { fds[0], POLLIN, 0 };
	while (n < sizeof buf - 1 && poll(&p, 1, 400) > 0) {      /* the source writes the gadget's id and closes */
		ssize_t r = read(fds[0], buf + n, sizeof buf - 1 - n);
		if (r <= 0) break;
		n += (size_t)r;
	}
	close(fds[0]);
	buf[n] = 0;
	if (n && cur_uri) { if (O.ops->dnd_drop_uris) O.ops->dnd_drop_uris(buf, dnd_x, dnd_y, O.user); }
	else if (n && O.ops->dnd_drop) O.ops->dnd_drop(buf, dnd_x, dnd_y, O.user);
	if (wl_proxy_get_version((struct wl_proxy *)cur_offer) >= 3) wl_data_offer_finish(cur_offer);
	if (!cur_uri && O.ops->dnd_leave) O.ops->dnd_leave(O.user);
	wl_data_offer_destroy(cur_offer);
	cur_offer = NULL; cur_ok = false; pending_offer = NULL;
}
static void dd_selection(void *d, struct wl_data_device *dev, struct wl_data_offer *o) {
	(void)d; (void)dev;
	if (o) { if (o == pending_offer) pending_offer = NULL; wl_data_offer_destroy(o); }   /* clipboard offers are not ours */
}
static const struct wl_data_device_listener dd_listener = { dd_data_offer, dd_enter, dd_leave, dd_motion, dd_drop, dd_selection };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_data_device_manager_interface.name))
		ddm = wl_registry_bind(r, name, &wl_data_device_manager_interface, ver < 3 ? ver : 3);
	else if (!strcmp(iface, wl_compositor_interface.name))
		O.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		O.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) {
		O.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5);
		wl_seat_add_listener(O.seat, &seat_listener, NULL);
	} else if (!strcmp(iface, wl_output_interface.name))
		ui_output_bind(r, name, ver);
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
		O.layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, ver >= 2 ? 2 : 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

/* ---------- toggle via pid file ---------- */

static char pid_path[512];
/* only our own pid file: a replacement may already have written its own while we were shutting down */
static void remove_pid(void) {
	if (!*pid_path) return;
	FILE *f = fopen(pid_path, "r");
	int pid = 0;
	if (f) { if (fscanf(f, "%d", &pid) != 1) pid = 0; fclose(f); }
	if (pid == getpid()) unlink(pid_path);
}
static void on_term(int s) { (void)s; O.running = false; }

static void read_comm(int pid, char *out, size_t n) {
	char p[64];
	snprintf(p, sizeof p, "/proc/%d/comm", pid);
	out[0] = 0;
	FILE *c = fopen(p, "r");
	if (c) { if (fgets(out, n, c)) out[strcspn(out, "\n")] = 0; fclose(c); }
}

static bool toggle_existing(const char *name) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	/* named after the display: a test compositor's clients must not toggle a running session's */
	snprintf(pid_path, sizeof pid_path, "%s/wayhorn-%s.%s.pid", rt ? rt : "/tmp", name, disp ? disp : "0");
	FILE *f = fopen(pid_path, "r");
	if (f) {
		int pid = 0;
		if (fscanf(f, "%d", &pid) == 1 && pid > 1 && kill(pid, 0) == 0) {
			char mine[64], theirs[64];
			read_comm(getpid(), mine, sizeof mine);
			read_comm(pid, theirs, sizeof theirs);
			if (*mine && !strcmp(mine, theirs)) { fclose(f); kill(pid, SIGTERM); return true; }
		}
		fclose(f);
	}
	f = fopen(pid_path, "w");
	if (f) { fprintf(f, "%d\n", getpid()); fclose(f); }
	atexit(remove_pid);
	return false;
}

bool overlay_secondary;
int overlay_tick_ms = 1000;
bool overlay_tick_skip;                    /* a tick sets this when nothing changed, so the surface is not redrawn and recommitted for nothing */

int overlay_main(const char *name, const char *ns, int layer,
		const struct overlay_ops *ops, void *user) {
	return overlay_main_cfg(name, ns, layer, ops, user, NULL);
}

static long tick_clock(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }
int overlay_main_cfg(const char *name, const char *ns, int layer,
		const struct overlay_ops *ops, void *user, const struct overlay_cfg *cfg) {
	if (toggle_existing(name)) return 0; /* it was open: we just closed it */
	/* no SA_RESTART: the poll below must return when SIGTERM arrives */
	struct sigaction sa = { .sa_handler = on_term };
	sigemptyset(&sa.sa_mask);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);

	O.ops = ops; O.user = user;
	O.xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	O.px = O.py = -1;
	O.display = wl_display_connect(NULL);
	if (!O.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(O.display);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(O.display);
	if (ddm && O.seat && (ops->dnd_drop || ops->dnd_drop_uris)) {
		ddev = wl_data_device_manager_get_data_device(ddm, O.seat);
		wl_data_device_add_listener(ddev, &dd_listener, NULL);
	}
	if (!O.compositor || !O.shm || !O.layer_shell) { fprintf(stderr, "missing globals\n"); return 1; }

	O.output = ui_output_pick(O.display, !overlay_secondary);
	O.surface = wl_compositor_create_surface(O.compositor);
	O.ls = zwlr_layer_shell_v1_get_layer_surface(O.layer_shell, O.surface, O.output, layer, ns);
	uint32_t all = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
	zwlr_layer_surface_v1_set_size(O.ls, cfg ? cfg->width : 0, cfg ? cfg->height : 0);
	zwlr_layer_surface_v1_set_anchor(O.ls, cfg && cfg->anchor ? cfg->anchor : all);
	if (cfg && (cfg->margin_t || cfg->margin_r || cfg->margin_b || cfg->margin_l))
		zwlr_layer_surface_v1_set_margin(O.ls, cfg->margin_t, cfg->margin_r, cfg->margin_b, cfg->margin_l);
	full_exclusive = cfg ? cfg->exclusive : -1;
	zwlr_layer_surface_v1_set_exclusive_zone(O.ls, overlay_start_hidden ? 0 : full_exclusive);
	if (overlay_start_hidden) {
		hidden = true;
		struct wl_region *none = wl_compositor_create_region(O.compositor);
		wl_surface_set_input_region(O.surface, none);
		wl_region_destroy(none);
	}
	zwlr_layer_surface_v1_set_keyboard_interactivity(O.ls, cfg ? cfg->keyboard : 1);
	zwlr_layer_surface_v1_add_listener(O.ls, &ls_listener, NULL);
	wl_surface_commit(O.surface);

	O.running = true;
	while (O.running) {
		if (!wl_loop_prepare(O.display)) break;
		if (wl_display_flush(O.display) < 0 && errno != EAGAIN) { wl_display_cancel_read(O.display); break; }
		struct pollfd pfd[2] = { { wl_display_get_fd(O.display), POLLIN, 0 }, { overlay_extra_fd, POLLIN, 0 } };
		/* the next tick is due by the clock, not after a silence: a moving pointer sends events all the time, and an animation (the
		 * circle beside "Welcome") stood still until it stopped */
		static long due; static int every = -1; int wait = -1;
		if (ops->tick) {
			long now = tick_clock(); if (overlay_tick_ms != every) { every = overlay_tick_ms; due = now + every; }
			wait = due > now ? (int)(due - now) : 0;
		}
		int r = poll(pfd, overlay_extra_fd >= 0 ? 2 : 1, kr_wait(wait));
		if (r > 0 && (pfd[0].revents & POLLIN)) {
			if (wl_display_read_events(O.display) < 0) break;
			if (wl_display_dispatch_pending(O.display) < 0) break;
			if (overlay_extra_fd >= 0 && (pfd[1].revents & POLLIN) && overlay_extra_cb) overlay_extra_cb();
		} else if (r > 0) {
			wl_display_cancel_read(O.display);
			if (overlay_extra_fd >= 0 && (pfd[1].revents & POLLIN) && overlay_extra_cb) overlay_extra_cb();
		} else {
			wl_display_cancel_read(O.display);
		}
		uint32_t held = O.running && O.xkb_st && O.ops->key ? kr_due() : 0;
		if (held) key_to_program(held);
		if (ops->tick && O.running && overlay_tick_ms == every) {
			long now = tick_clock();
			if (now >= due) { due += every; if (due <= now) due = now + every; overlay_tick_skip = false; ops->tick(user); if (!overlay_tick_skip) overlay_redraw(); }
		}
	}
	return 0;
}

/* only this rectangle takes input (a pinned flyout: clicks elsewhere reach the windows below); w <= 0 restores the whole surface */
void overlay_set_input_rect(int x, int y, int w, int h) {
	if (!O.surface || !O.compositor) return;
	if (w <= 0) wl_surface_set_input_region(O.surface, NULL);
	else {
		struct wl_region *r = wl_compositor_create_region(O.compositor);
		wl_region_add(r, x, y, w, h);
		wl_surface_set_input_region(O.surface, r);
		wl_region_destroy(r);
	}
	wl_surface_commit(O.surface);
	wl_display_flush(O.display);
}

/* "Close Sidebar": the surface stays mapped (unmapping races the paint in flight) but is empty, reserves no space and takes no input */
void overlay_set_hidden(bool hide) {
	if (!O.surface || !O.ls || hide == hidden) return;
	hidden = hide;
	zwlr_layer_surface_v1_set_exclusive_zone(O.ls, hide ? 0 : full_exclusive);
	if (hide) {
		struct wl_region *none = wl_compositor_create_region(O.compositor);   /* an empty input region: clicks go through */
		wl_surface_set_input_region(O.surface, none);
		wl_region_destroy(none);
	} else wl_surface_set_input_region(O.surface, NULL);
	wl_surface_commit(O.surface);
	overlay_redraw();
}
void overlay_set_layer(int layer) {
	if (!O.ls || wl_proxy_get_version((struct wl_proxy *)O.layer_shell) < 2) return;   /* set_layer is layer-shell v2 */
	zwlr_layer_surface_v1_set_layer(O.ls, layer);
	wl_surface_commit(O.surface);
}

void overlay_set_anchor(uint32_t anchor) {
	if (!O.ls) return;
	zwlr_layer_surface_v1_set_anchor(O.ls, anchor);
	wl_surface_commit(O.surface);
}
void overlay_set_margin(int top, int right, int bottom, int left) {
	if (!O.ls) return;
	zwlr_layer_surface_v1_set_margin(O.ls, top, right, bottom, left);
	wl_surface_commit(O.surface);
	wl_display_flush(O.display);
}
void overlay_prepare_exec(void) { if (*pid_path) unlink(pid_path); }
