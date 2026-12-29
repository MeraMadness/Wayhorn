/* The picture a window brings for itself: X11's _NET_WM_ICON (Wine, games, old programs) and xdg-toplevel-icon. It is used where no
 * launcher and no icon theme has one (ui_window_icon in shell/ui.c), and the taskbar needs it too: so it is kept as a PNG per app id in
 * $XDG_RUNTIME_DIR/wayhorn-icons, which goes away with the session. */
#include "wayhorn.h"
#include <drm_fourcc.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/types/wlr_xdg_toplevel_icon_v1.h>
#include <wlr/xwayland.h>
#include "../shell/ui.h"

#define MAX_SIDE 1024

/* pixels: ARGB32, not premultiplied (X11) or premultiplied (Wayland) */
static void keep(const char *app_id, const uint8_t *px, int w, int h, size_t stride, bool premultiplied) {
	char path[1200], dir[1200], tmp[1210];
	ui_given_icon_path(app_id, path, sizeof path);
	if (!path[0]) return;
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return; }
	uint8_t *d = cairo_image_surface_get_data(s); int ds = cairo_image_surface_get_stride(s); bool seen = false;
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		uint32_t p; memcpy(&p, px + y * stride + x * 4, 4);
		uint32_t a = p >> 24;
		if (a) seen = true;
		if (!premultiplied) p = a << 24 | ((p >> 16 & 255) * a / 255) << 16 | ((p >> 8 & 255) * a / 255) << 8 | (p & 255) * a / 255;
		memcpy(d + y * ds + x * 4, &p, 4);
	}
	cairo_surface_mark_dirty(s);
	snprintf(dir, sizeof dir, "%s", path); *strrchr(dir, '/') = 0;
	if (seen && (mkdir(dir, 0700) == 0 || errno == EEXIST)) {
		snprintf(tmp, sizeof tmp, "%s.new", path);                   /* never half a file */
		if (cairo_surface_write_to_png(s, tmp) == CAIRO_STATUS_SUCCESS) rename(tmp, path); else remove(tmp);
	}
	cairo_surface_destroy(s);
}

/* the smallest one of at least 48 px, or the largest there is */
static bool better(int side, int best) { return !best || (best < 48 ? side > best : side >= 48 && side < best); }

void winicon_x11(struct wh_view *v) {
	if (!v->xsurf || !view_app_id(v) || !*view_app_id(v)) return;
	ui_window_icon(view_app_id(v), view_title(v), 16);
	if (!ui_window_icon_generic) return;                                         /* it has one: nothing to ask the X server */
	xcb_ewmh_get_wm_icon_reply_t r = { 0 };
	if (!wlr_xwayland_surface_fetch_icon(v->xsurf, &r) || !r._reply) return;
	const uint32_t *d = xcb_get_property_value(r._reply), *pick = NULL;          /* width, height, pixels; again for each size */
	size_t n = xcb_get_property_value_length(r._reply) / 4, i = 0; int pw = 0, ph = 0;
	while (i + 2 <= n) {
		uint32_t w = d[i], h = d[i + 1]; i += 2;
		if (!w || !h || w > MAX_SIDE || h > MAX_SIDE || (size_t)w * h > n - i) break;
		if (better(w, pw)) { pick = d + i; pw = w; ph = h; }
		i += (size_t)w * h;
	}
	if (pick) keep(view_app_id(v), (const uint8_t *)pick, pw, ph, (size_t)pw * 4, false);
	free(r._reply);
}

/* xdg-toplevel-icon: may come before the window has its name, so it waits for the window to appear */
struct waiting { struct wl_list link; struct wlr_xdg_toplevel *tl; struct wlr_xdg_toplevel_icon_v1 *icon; struct wl_listener gone; };
static struct wl_list waits;
static struct wh_server *srv;
static struct wl_listener l_set, l_end;

static void drop(struct waiting *w) { wl_list_remove(&w->link); wl_list_remove(&w->gone.link); if (w->icon) wlr_xdg_toplevel_icon_v1_unref(w->icon); free(w); }
static void on_gone(struct wl_listener *l, void *data) { (void)data; struct waiting *w = wl_container_of(l, w, gone); drop(w); }

static void keep_xdg(const char *app_id, struct wlr_xdg_toplevel_icon_v1 *icon) {
	struct wlr_xdg_toplevel_icon_v1_buffer *b, *pick = NULL;
	wl_list_for_each(b, &icon->buffers, link) if (b->buffer->width <= MAX_SIDE && b->buffer->height <= MAX_SIDE && better(b->buffer->width, pick ? pick->buffer->width : 0)) pick = b;
	void *px; uint32_t fmt; size_t stride;
	if (!pick || !wlr_buffer_begin_data_ptr_access(pick->buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ, &px, &fmt, &stride)) return;
	if (fmt == DRM_FORMAT_ARGB8888) keep(app_id, px, pick->buffer->width, pick->buffer->height, stride, true);
	wlr_buffer_end_data_ptr_access(pick->buffer);
}
void winicon_map(struct wh_view *v) {
	if (v->xsurf) { winicon_x11(v); return; }
	struct waiting *w;
	if (waits.next) wl_list_for_each(w, &waits, link) if (w->tl == v->toplevel) {
		if (view_app_id(v) && *view_app_id(v)) { keep_xdg(view_app_id(v), w->icon); drop(w); }
		return;
	}
}
static void on_set(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_xdg_toplevel_icon_manager_v1_set_icon_event *e = data; struct waiting *w, *t;
	wl_list_for_each_safe(w, t, &waits, link) if (w->tl == e->toplevel) drop(w);
	if (!e->icon || wl_list_empty(&e->icon->buffers)) return;
	if (e->toplevel->base->surface->mapped && e->toplevel->app_id && *e->toplevel->app_id) {
		struct wh_view *v;
		keep_xdg(e->toplevel->app_id, e->icon);
		wl_list_for_each(v, &srv->views, link) if (v->toplevel == e->toplevel) { view_icon_changed(v); break; }
		return;
	}
	if (!(w = calloc(1, sizeof *w))) return;
	w->tl = e->toplevel; w->icon = wlr_xdg_toplevel_icon_v1_ref(e->icon);
	w->gone.notify = on_gone; wl_signal_add(&e->toplevel->events.destroy, &w->gone);
	wl_list_insert(&waits, &w->link);
}
static void on_end(struct wl_listener *l, void *data) { (void)l; (void)data; wl_list_remove(&l_set.link); wl_list_remove(&l_end.link); }

void winicon_init(struct wh_server *s) {
	wl_list_init(&waits); srv = s;
	struct wlr_xdg_toplevel_icon_manager_v1 *m = wlr_xdg_toplevel_icon_manager_v1_create(s->display, 1);
	if (!m) return;
	int sizes[] = { 48, 32, 16 }; wlr_xdg_toplevel_icon_manager_v1_set_sizes(m, sizes, 3);
	l_set.notify = on_set; wl_signal_add(&m->events.set_icon, &l_set);
	l_end.notify = on_end; wl_signal_add(&m->events.destroy, &l_end);
}
