/* wayhorn-glass-v1 for Wayhorn's programs: tell the compositor how many pixels at the top of a window are glass
 * (Explorer's address row, build 4074's header), so the line around the client area runs under them.
 * ui_glass_top(display, surface, px) binds the manager the first time and only sends a height that changed. */
#include <string.h>
#include <wayland-client.h>
#include "wayhorn-glass-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "glass.h"

static struct wayhorn_glass_manager_v1 *mgr;
static bool asked;
static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d; (void)ver;
	if (!strcmp(iface, wayhorn_glass_manager_v1_interface.name)) mgr = wl_registry_bind(r, name, &wayhorn_glass_manager_v1_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener reg_l = { reg_global, reg_remove };

void ui_glass_top(struct wl_display *dpy, struct wl_surface *sf, int px) {
	static struct { struct wl_surface *sf; struct wayhorn_glass_v1 *g; int px; } t[8];
	if (!dpy || !sf) return;
	if (!asked) {                                        /* once: a compositor without the protocol just gets nothing */
		asked = true;
		struct wl_registry *r = wl_display_get_registry(dpy);
		wl_registry_add_listener(r, &reg_l, NULL);
		wl_display_roundtrip(dpy);
		wl_registry_destroy(r);
	}
	if (!mgr) return;
	int k = -1;
	for (int i = 0; i < 8; i++) if (t[i].sf == sf) k = i;
	if (k < 0) { for (int i = 0; i < 8 && k < 0; i++) if (!t[i].sf) k = i; if (k < 0) return;
		t[k].sf = sf; t[k].g = wayhorn_glass_manager_v1_get_glass(mgr, sf); t[k].px = -1; }
	if (t[k].px == px) return;
	t[k].px = px;
	wayhorn_glass_v1_set_top(t[k].g, px);
}

/* a left press on the window's glass, not on one of its controls: it is the caption, as in Windows (a drag moves the window,
 * a double click maximizes it or restores it) */
void ui_glass_press(struct xdg_toplevel *top, struct wl_seat *seat, uint32_t serial, uint32_t time_ms, double x, double y, bool maximized) {
	static uint32_t last_t; static double lx, ly; static bool have;
	if (!top || !seat) return;
	if (have && time_ms - last_t < 500 && (x - lx) * (x - lx) + (y - ly) * (y - ly) < 25) {
		have = false;
		if (maximized) xdg_toplevel_unset_maximized(top); else xdg_toplevel_set_maximized(top);
		return;
	}
	have = true; last_t = time_ms; lx = x; ly = y;
	xdg_toplevel_move(top, seat, serial);
}
bool ui_states_maximized(struct wl_array *states) {
	uint32_t *st;
	if (!states) return false;
	wl_array_for_each(st, states) if (*st == XDG_TOPLEVEL_STATE_MAXIMIZED) return true;
	return false;
}
