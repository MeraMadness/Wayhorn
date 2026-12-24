/* Capturing a single window for OBS, browsers and video calls (ext-image-copy-capture-v1 with ext-foreign-toplevel-list-v1).
 *
 * xdg-desktop-portal-wlr 0.8 lists the windows it gets from ext-foreign-toplevel-list and asks for one of them through
 * ext-foreign-toplevel-image-capture-source. wlroots' own helper for this (a source made from a scene node) is built against
 * wlroots' scene, and Wayhorn's scene is scenefx's, whose structures differ: so the source is ours. On every commit of the
 * captured window its surface and subsurfaces are drawn into a buffer of the window's size, and that buffer is what the
 * client copies. Popups (menus) are not part of the capture, as on other compositors. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <drm_fourcc.h>
#include <wlr/interfaces/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_ext_foreign_toplevel_list_v1.h>
#include <wlr/render/swapchain.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/pass.h>
#include <wlr/render/interface.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/util/log.h>
#include "wayhorn.h"

struct wh_wincap {
	struct wlr_ext_image_capture_source_v1 base;
	struct wh_view *view;
	struct wlr_surface *surface;
	struct wlr_swapchain *swapchain;
	struct wlr_buffer *buffer;            /* the last frame drawn, locked */
	int width, height;
	int running;                          /* start() minus stop() */
	struct wl_event_source *idle;
	struct wl_event_source *tick;         /* while captured: a look at the window 60 times a second */
	uint64_t sig;                         /* what the window showed at the last frame (its surfaces' commit counters) */
	struct wl_listener commit;
};

static struct wlr_ext_foreign_toplevel_list_v1 *toplevel_list;
static struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1 *source_mgr;
static struct wl_listener new_request;
static struct wh_server *server;

static void draw_surface(struct wlr_surface *s, int sx, int sy, void *data) {
	struct wlr_render_pass *pass = data;
	struct wlr_texture *tex = wlr_surface_get_texture(s);
	if (!tex) return;
	struct wlr_fbox src;
	wlr_surface_get_buffer_source_box(s, &src);
	wlr_render_pass_add_texture(pass, &(struct wlr_render_texture_options){
		.texture = tex, .src_box = src,
		.dst_box = { .x = sx, .y = sy, .width = s->current.width, .height = s->current.height },
		.transform = s->current.transform,
		.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
	});
}

/* a buffer chain of the window's size, and the formats the clients may ask for */
static bool ensure_swapchain(struct wh_wincap *c, int w, int h) {
	if (c->swapchain && c->width == w && c->height == h) return true;
	const struct wlr_drm_format_set *fmts = server->renderer->WLR_PRIVATE.impl->get_render_formats ?
		server->renderer->WLR_PRIVATE.impl->get_render_formats(server->renderer) : NULL;
	const struct wlr_drm_format *fmt = fmts ? wlr_drm_format_set_get(fmts, DRM_FORMAT_ARGB8888) : NULL;
	if (!fmt && fmts) fmt = wlr_drm_format_set_get(fmts, DRM_FORMAT_XRGB8888);
	if (!fmt) { wlr_log(WLR_ERROR, "window capture: no render format"); return false; }
	struct wlr_swapchain *sc = wlr_swapchain_create(server->allocator, w, h, fmt);
	if (!sc) { wlr_log(WLR_ERROR, "window capture: no buffers for %dx%d", w, h); return false; }
	if (c->buffer) { wlr_buffer_unlock(c->buffer); c->buffer = NULL; }
	if (c->swapchain) wlr_swapchain_destroy(c->swapchain);
	c->swapchain = sc; c->width = w; c->height = h;
	c->base.width = w; c->base.height = h;
	wlr_ext_image_capture_source_v1_set_constraints_from_swapchain(&c->base, sc, server->renderer);
	return true;
}

/* draw the window as it is now and tell the sessions a frame is there */
static void produce_frame(struct wh_wincap *c) {
	if (!c->surface || c->running <= 0) return;
	int w = c->surface->current.width, h = c->surface->current.height;
	if (w <= 0 || h <= 0) return;
	if (!ensure_swapchain(c, w, h)) return;
	struct wlr_buffer *buf = wlr_swapchain_acquire(c->swapchain);
	if (!buf) return;
	struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(server->renderer, buf, NULL);
	if (!pass) { wlr_buffer_unlock(buf); return; }
	wlr_render_pass_add_rect(pass, &(struct wlr_render_rect_options){
		.box = { .width = w, .height = h }, .color = { 0, 0, 0, 0 }, .blend_mode = WLR_RENDER_BLEND_MODE_NONE });
	wlr_surface_for_each_surface(c->surface, draw_surface, pass);
	if (!wlr_render_pass_submit(pass)) { wlr_buffer_unlock(buf); return; }
	if (c->buffer) wlr_buffer_unlock(c->buffer);
	c->buffer = buf;
	pixman_region32_t damage;
	pixman_region32_init_rect(&damage, 0, 0, w, h);
	struct wlr_ext_image_capture_source_v1_frame_event ev = { .damage = &damage };
	wl_signal_emit_mutable(&c->base.events.frame, &ev);
	pixman_region32_fini(&damage);
}

/* A window draws in its surface and its subsurfaces, and a subsurface can change alone (a browser's video, a game's
 * view): so the whole tree is looked at, 60 times a second while a client captures it, and a frame is made when any
 * of its surfaces committed since the last one. */
static void sig_surface(struct wlr_surface *s, int sx, int sy, void *data) {
	uint64_t *h = data;
	*h = *h * 1099511628211ull ^ ((uint64_t)s->current.seq << 20 ^ (uint64_t)(uintptr_t)s ^ (uint64_t)(sx * 31 + sy));
}
static uint64_t tree_sig(struct wh_wincap *c) {
	uint64_t h = 14695981039346656037ull;
	wlr_surface_for_each_surface(c->surface, sig_surface, &h);
	return h ^ ((uint64_t)c->surface->current.width << 32 | (uint32_t)c->surface->current.height);
}
static int on_tick(void *data) {
	struct wh_wincap *c = data;
	if (c->running <= 0 || !c->surface) return 0;
	uint64_t sg = tree_sig(c);
	if (sg != c->sig) { c->sig = sg; produce_frame(c); }
	wl_event_source_timer_update(c->tick, 16);
	return 0;
}
static void on_commit(struct wl_listener *l, void *data) {     /* the main surface: at once, without waiting for the tick */
	(void)data;
	struct wh_wincap *c = wl_container_of(l, c, commit);
	if (c->running <= 0) return;
	c->sig = tree_sig(c);
	produce_frame(c);
}

static void on_idle(void *data) {
	struct wh_wincap *c = data;
	c->idle = NULL;
	produce_frame(c);
}

static void src_start(struct wlr_ext_image_capture_source_v1 *src, bool with_cursors) {
	(void)with_cursors;
	struct wh_wincap *c = wl_container_of(src, c, base);
	if (c->running++ == 0) {
		if (!c->tick) c->tick = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), on_tick, c);
		if (c->tick) wl_event_source_timer_update(c->tick, 16);
	}
}

static void src_stop(struct wlr_ext_image_capture_source_v1 *src) {
	struct wh_wincap *c = wl_container_of(src, c, base);
	if (c->running > 0) c->running--;
	if (c->running == 0 && c->tick) wl_event_source_timer_update(c->tick, 0);   /* nobody captures: stop looking */
}

/* a client is waiting for a frame: with nothing new from the window, the current picture is sent once (the first frame,
 * or a window that is not drawing) */
static void src_request_frame(struct wlr_ext_image_capture_source_v1 *src, bool schedule_frame) {
	struct wh_wincap *c = wl_container_of(src, c, base);
	if (schedule_frame && !c->idle)
		c->idle = wl_event_loop_add_idle(wl_display_get_event_loop(server->display), on_idle, c);
}

static void src_copy_frame(struct wlr_ext_image_capture_source_v1 *src, struct wlr_ext_image_copy_capture_frame_v1 *frame,
		struct wlr_ext_image_capture_source_v1_frame_event *ev) {
	(void)ev;
	struct wh_wincap *c = wl_container_of(src, c, base);
	if (!c->buffer || !wlr_ext_image_copy_capture_frame_v1_copy_buffer(frame, c->buffer, server->renderer)) {
		wlr_ext_image_copy_capture_frame_v1_fail(frame, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
		return;
	}
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_ext_image_copy_capture_frame_v1_ready(frame, WL_OUTPUT_TRANSFORM_NORMAL, &now);
}

static const struct wlr_ext_image_capture_source_v1_interface src_impl = {
	.start = src_start, .stop = src_stop, .request_frame = src_request_frame, .copy_frame = src_copy_frame,
};

static void wincap_destroy(struct wh_wincap *c) {
	if (!c) return;
	if (c->idle) wl_event_source_remove(c->idle);
	if (c->tick) wl_event_source_remove(c->tick);
	if (c->surface) wl_list_remove(&c->commit.link);
	wlr_ext_image_capture_source_v1_finish(&c->base);    /* the sessions on it end */
	if (c->buffer) wlr_buffer_unlock(c->buffer);
	if (c->swapchain) wlr_swapchain_destroy(c->swapchain);
	free(c);
}

static void handle_request(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request *req = data;
	struct wh_view *v = req->toplevel_handle ? req->toplevel_handle->data : NULL;
	struct wlr_surface *surf = v ? view_surface(v) : NULL;
	if (!v || !surf) return;              /* the window is gone: the client's source stays inert */
	if (!v->wincap) {
		struct wh_wincap *c = calloc(1, sizeof *c);
		if (!c) return;
		wlr_ext_image_capture_source_v1_init(&c->base, &src_impl);
		c->view = v; c->surface = surf;
		c->commit.notify = on_commit;
		wl_signal_add(&surf->events.commit, &c->commit);
		if (!ensure_swapchain(c, surf->current.width > 0 ? surf->current.width : 1, surf->current.height > 0 ? surf->current.height : 1)) {
			wincap_destroy(c); return;
		}
		v->wincap = c;
		wlr_log(WLR_INFO, "window capture: %s", view_title(v) ? view_title(v) : "(untitled)");
	}
	wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(req, &v->wincap->base);
}

void wincap_init(struct wh_server *s) {
	server = s;
	toplevel_list = wlr_ext_foreign_toplevel_list_v1_create(s->display, 1);
	source_mgr = wlr_ext_foreign_toplevel_image_capture_source_manager_v1_create(s->display, 1);
	new_request.notify = handle_request;
	wl_signal_add(&source_mgr->events.new_request, &new_request);
}

/* at exit, before the display goes: wlroots asserts that nobody still listens to the manager */
void wincap_fini(void) {
	if (source_mgr) { wl_list_remove(&new_request.link); source_mgr = NULL; }
}

static void fill_state(struct wh_view *v, struct wlr_ext_foreign_toplevel_handle_v1_state *st) {
	st->title = view_title(v) ? view_title(v) : "";
	st->app_id = view_app_id(v) ? view_app_id(v) : "";
}

void wincap_view_mapped(struct wh_view *v) {
	if (!toplevel_list || v->eftl) return;
	struct wlr_ext_foreign_toplevel_handle_v1_state st;
	fill_state(v, &st);
	v->eftl = wlr_ext_foreign_toplevel_handle_v1_create(toplevel_list, &st);
	if (v->eftl) { v->eftl->data = v; wlr_log(WLR_DEBUG, "capturable window %s: %s", v->eftl->identifier, st.title); }
}

void wincap_view_changed(struct wh_view *v) {
	if (!v->eftl) return;
	struct wlr_ext_foreign_toplevel_handle_v1_state st;
	fill_state(v, &st);
	wlr_ext_foreign_toplevel_handle_v1_update_state(v->eftl, &st);
}

void wincap_view_unmapped(struct wh_view *v) {
	if (v->wincap) { wincap_destroy(v->wincap); v->wincap = NULL; }
	if (v->eftl) { v->eftl->data = NULL; wlr_ext_foreign_toplevel_handle_v1_destroy(v->eftl); v->eftl = NULL; }
}
