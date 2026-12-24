/* Wayland protocols that need little of the compositor beyond being offered:
 *  - xdg-activation: a program may bring a window forward (a link opened in a running Firefox, a notification clicked);
 *    as for X11 windows (view.c x_request_activate), the request is granted: the window is restored and focused.
 *  - presentation-time: video players learn when each frame was shown (wlroots' scene sends the feedback).
 *  - gamma-control: night-light tools (gammastep, wlsunset) and colour calibration (scenefx applies the ramps).
 *  - tearing-control: a fullscreen game that asks for "async" presentation may tear instead of waiting for vblank
 *    (output.c commits it as a tearing page flip, ~/.config/wayhorn/compositor tearing=off refuses it).
 *  - keyboard-shortcuts-inhibit: a virtual machine or remote desktop window that asks for it gets every key while it
 *    has the keyboard (the Windows key, Alt+Tab, Alt+F4...), except the VT switch (input.c). */
#include "wayhorn.h"
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_keyboard_shortcuts_inhibit_v1.h>
#include <wlr/types/wlr_tearing_control_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/xwayland.h>
#include "wayhorn-glass-v1-protocol.h"

static struct wh_server *P;
static struct wl_listener l_activate, l_new_inhibitor, l_activation_destroy, l_inhibit_destroy;
static struct wlr_keyboard_shortcuts_inhibit_manager_v1 *inhibit_mgr;
static struct wlr_tearing_control_manager_v1 *tearing_mgr;

bool protocols_wants_tearing(struct wlr_surface *sf) {
	return tearing_mgr && sf && wlr_tearing_control_manager_v1_surface_hint_from_surface(tearing_mgr, sf) == WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC;
}

static struct wh_view *view_of_surface(struct wlr_surface *sf) {
	if (!sf) return NULL;
	struct wlr_surface *root = wlr_surface_get_root_surface(sf);
	struct wlr_xdg_toplevel *tl = wlr_xdg_toplevel_try_from_wlr_surface(root);
	struct wlr_xwayland_surface *xs = tl ? NULL : wlr_xwayland_surface_try_from_wlr_surface(root);
	struct wh_view *v;
	wl_list_for_each(v, &P->views, link) if ((tl && v->toplevel == tl) || (xs && v->xsurf == xs)) return v;
	return NULL;
}

static void on_activate(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_xdg_activation_v1_request_activate_event *e = data;
	struct wh_view *v = view_of_surface(e->surface);
	if (!v || !v->tree || !e->surface->mapped) return;
	if (!wm_visible(v)) wm_ws_switch(P, NULL, v->ws);                   /* on another workspace: go there */
	view_focus(v);                                                      /* restores it if minimized */
}

/* the focused surface asked for every key (VirtualBox, virt-manager, a remote desktop): it gets them */
bool protocols_shortcuts_inhibited(struct wh_server *s) {
	if (!inhibit_mgr) return false;
	struct wlr_surface *f = s->seat->keyboard_state.focused_surface;
	if (!f) return false;
	struct wlr_keyboard_shortcuts_inhibitor_v1 *in;
	wl_list_for_each(in, &inhibit_mgr->inhibitors, link) {
		if (in->surface != f || in->seat != s->seat) continue;
		if (!in->active) wlr_keyboard_shortcuts_inhibitor_v1_activate(in);
		return true;
	}
	return false;
}
static void on_new_inhibitor(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_keyboard_shortcuts_inhibitor_v1 *in = data;
	if (in->surface == P->seat->keyboard_state.focused_surface) wlr_keyboard_shortcuts_inhibitor_v1_activate(in);
}

/* wlroots checks, as the display goes, that nobody still listens: let go first */
static void on_activation_destroy(struct wl_listener *l, void *data) { (void)l; (void)data; wl_list_remove(&l_activate.link); wl_list_remove(&l_activation_destroy.link); }
static void on_inhibit_destroy(struct wl_listener *l, void *data) { (void)l; (void)data; wl_list_remove(&l_new_inhibitor.link); wl_list_remove(&l_inhibit_destroy.link); inhibit_mgr = NULL; }

/* ---------- wayhorn-glass-v1: how far a window's glass reaches into it (protocols/wayhorn-glass-v1.xml) ---------- */
struct glass { struct wl_list link; struct wl_resource *res; struct wlr_surface *surface; struct wl_listener surface_destroy; int top; };
static struct wl_list glasses;                           /* struct glass */

int protocols_glass_top(struct wlr_surface *sf) {
	if (!sf || !glasses.next) return -1;
	struct glass *g;
	wl_list_for_each(g, &glasses, link) if (g->surface == sf) return g->top;
	return -1;
}
static void glass_refresh(struct glass *g) {
	struct wh_view *v = g->surface ? view_of_surface(g->surface) : NULL;
	if (v && v->tree) view_frame_update(v);
}
static void glass_surface_gone(struct wl_listener *l, void *data) {
	(void)data; struct glass *g = wl_container_of(l, g, surface_destroy);
	wl_list_remove(&g->surface_destroy.link); wl_list_init(&g->surface_destroy.link); g->surface = NULL;
}
static void glass_res_destroy(struct wl_resource *res) {
	struct glass *g = wl_resource_get_user_data(res);
	if (!g) return;
	struct wlr_surface *sf = g->surface;
	wl_list_remove(&g->link); wl_list_remove(&g->surface_destroy.link);
	g->top = -1; g->surface = NULL;
	if (sf) { struct wh_view *v = view_of_surface(sf); if (v && v->tree) view_frame_update(v); }   /* the compositor's own rules again */
	free(g);
}
static void glass_destroy(struct wl_client *c, struct wl_resource *res) { (void)c; wl_resource_destroy(res); }
static void glass_set_top(struct wl_client *c, struct wl_resource *res, int32_t h) {
	(void)c; struct glass *g = wl_resource_get_user_data(res);
	if (!g) return;
	if (h < 0) h = 0; if (h > 400) h = 400;
	if (g->top == h) return;
	g->top = h; glass_refresh(g);
}
static const struct wayhorn_glass_v1_interface glass_impl = { .destroy = glass_destroy, .set_top = glass_set_top };

static void gm_destroy(struct wl_client *c, struct wl_resource *res) { (void)c; wl_resource_destroy(res); }
static void gm_get_glass(struct wl_client *c, struct wl_resource *res, uint32_t id, struct wl_resource *surface_res) {
	struct wlr_surface *sf = wlr_surface_from_resource(surface_res);
	struct wl_resource *gr = wl_resource_create(c, &wayhorn_glass_v1_interface, wl_resource_get_version(res), id);
	if (!gr) { wl_client_post_no_memory(c); return; }
	struct glass *g = calloc(1, sizeof *g);
	if (!g) { wl_resource_destroy(gr); wl_client_post_no_memory(c); return; }
	g->res = gr; g->surface = sf; g->top = -1;
	g->surface_destroy.notify = glass_surface_gone; wl_signal_add(&sf->events.destroy, &g->surface_destroy);
	wl_list_insert(&glasses, &g->link);
	wl_resource_set_implementation(gr, &glass_impl, g, glass_res_destroy);
}
static const struct wayhorn_glass_manager_v1_interface gm_impl = { .destroy = gm_destroy, .get_glass = gm_get_glass };
static void gm_bind(struct wl_client *c, void *data, uint32_t version, uint32_t id) {
	(void)data;
	struct wl_resource *r = wl_resource_create(c, &wayhorn_glass_manager_v1_interface, version, id);
	if (!r) { wl_client_post_no_memory(c); return; }
	wl_resource_set_implementation(r, &gm_impl, NULL, NULL);
}

void protocols_init(struct wh_server *s) {
	P = s;
	wl_list_init(&glasses);
	wl_global_create(s->display, &wayhorn_glass_manager_v1_interface, 1, NULL, gm_bind);
	struct wlr_xdg_activation_v1 *act = wlr_xdg_activation_v1_create(s->display);
	if (act) { l_activate.notify = on_activate; wl_signal_add(&act->events.request_activate, &l_activate);
		l_activation_destroy.notify = on_activation_destroy; wl_signal_add(&act->events.destroy, &l_activation_destroy); }
	wlr_presentation_create(s->display, s->backend, 2);
	/* explicit sync: a game's frame is taken only once its GPU work is done, so the desktop's own frame never waits behind it
	 * (with implicit sync the compositor could latch an unfinished buffer and miss the vblank: a doubled frame time) */
	int drm_fd = wlr_renderer_get_drm_fd(s->renderer);
	if (drm_fd >= 0 && s->renderer->features.timeline && s->backend->features.timeline) {
		wlr_linux_drm_syncobj_manager_v1_create(s->display, 1, drm_fd);
		wlr_log(WLR_INFO, "explicit sync (linux-drm-syncobj-v1) enabled");
	} else wlr_log(WLR_INFO, "explicit sync not available (renderer %d, backend %d)", s->renderer->features.timeline, s->backend->features.timeline);
	struct wlr_gamma_control_manager_v1 *gamma = wlr_gamma_control_manager_v1_create(s->display);
	if (gamma) wlr_scene_set_gamma_control_manager_v1(s->scene, gamma);
	tearing_mgr = wlr_tearing_control_manager_v1_create(s->display, 1);   /* no listener: asked per frame (output.c) */
	inhibit_mgr = wlr_keyboard_shortcuts_inhibit_v1_create(s->display);
	if (inhibit_mgr) { l_new_inhibitor.notify = on_new_inhibitor; wl_signal_add(&inhibit_mgr->events.new_inhibitor, &l_new_inhibitor);
		l_inhibit_destroy.notify = on_inhibit_destroy; wl_signal_add(&inhibit_mgr->events.destroy, &l_inhibit_destroy); }
}
