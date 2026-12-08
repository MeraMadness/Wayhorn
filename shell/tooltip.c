#define _GNU_SOURCE
#include <cairo.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "tooltip.h"
#include "ui.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

static struct {
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *ls;
	struct wl_shm *shm;
	char *text;
	int w, h;
} T;

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) {
	struct buf *buf = data;
	wl_buffer_destroy(b);
	munmap(buf->data, buf->size);
	free(buf);
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void paint(void) {
	int w = T.w, h = T.h, stride = w * 4;
	size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-tooltip", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(T.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	struct buf *buf = calloc(1, sizeof *buf);
	buf->data = data; buf->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, buf);

	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	/* soft shadow, then the light body with a thin dark border (Vista tooltip) */
	for (int i = 3; i >= 1; i--) {
		cairo_rectangle(cr, 3 - i + 1, 3 - i + 2, w - 6 + 2 * i - 2, h - 6 + 2 * i - 2);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.06);
		cairo_fill(cr);
	}
	double bx = 3, by = 3, bw = w - 7, bh = h - 7;
	cairo_pattern_t *g = cairo_pattern_create_linear(0, by, 0, by + bh);
	cairo_pattern_add_color_stop_rgb(g, 0, 1.0, 1.0, 1.0);
	cairo_pattern_add_color_stop_rgb(g, 1, 0.894, 0.898, 0.941);
	cairo_rectangle(cr, bx, by, bw, bh);
	cairo_set_source(cr, g);
	cairo_fill(cr);
	cairo_pattern_destroy(g);
	cairo_rectangle(cr, bx + 0.5, by + 0.5, bw - 1, bh - 1);
	cairo_set_source_rgb(cr, 0.463, 0.463, 0.463);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	{ char *buf = strdup(T.text), *save = NULL; double ty = by + 4;      /* one line per "\n" (the clock lists the additional clocks) */
	  for (char *l = strtok_r(buf, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) { ui_text(cr, ui_font, l, bx + 7, ty, bw - 14, 0, 0.1, 0.1, 0.1, 1, false); ty += 15; }
	  free(buf); }

	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);
	wl_surface_attach(T.surface, wb, 0, 0);
	wl_surface_damage_buffer(T.surface, 0, 0, w, h);
	wl_surface_commit(T.surface);
}

static void ls_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
	(void)d; (void)w; (void)h;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	paint();
}
static void ls_closed(void *d, struct zwlr_layer_surface_v1 *ls) { (void)d; (void)ls; tooltip_hide(); }
static const struct zwlr_layer_surface_v1_listener ls_listener = { ls_configure, ls_closed };

void tooltip_hide(void) {
	if (T.ls) zwlr_layer_surface_v1_destroy(T.ls);
	if (T.surface) wl_surface_destroy(T.surface);
	free(T.text);
	memset(&T, 0, sizeof T);
}

void tooltip_show(const struct menu_ctx *ctx, const char *text, double anchor_x, int screen_w) {
	tooltip_hide();
	if (!text || !*text) return;
	T.shm = ctx->shm;
	T.text = strdup(text);
	{ int lines = 0, mw = 0; char *buf = strdup(text), *save = NULL;
	  for (char *l = strtok_r(buf, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) { int w = ui_text_width(ui_font, l); if (w > mw) mw = w; lines++; }
	  free(buf); if (lines < 1) lines = 1;
	  T.w = mw + 14 + 7;
	  T.h = 22 + 15 * (lines - 1) + 7; }

	T.surface = wl_compositor_create_surface(ctx->compositor);
	T.ls = zwlr_layer_shell_v1_get_layer_surface(ctx->layer_shell, T.surface, ctx->output,
		ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "tooltip");
	zwlr_layer_surface_v1_set_size(T.ls, T.w, T.h);
	zwlr_layer_surface_v1_set_anchor(T.ls, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
	int left = (int)(anchor_x - T.w / 2.0);
	if (left > screen_w - T.w - 2) left = screen_w - T.w - 2;
	if (left < 2) left = 2;
	zwlr_layer_surface_v1_set_margin(T.ls, 0, 0, ctx->bar_height + 2, left);
	zwlr_layer_surface_v1_set_exclusive_zone(T.ls, -1);
	zwlr_layer_surface_v1_add_listener(T.ls, &ls_listener, NULL);

	/* click-through: an empty input region */
	struct wl_region *empty = wl_compositor_create_region(ctx->compositor);
	wl_surface_set_input_region(T.surface, empty);
	wl_region_destroy(empty);
	wl_surface_commit(T.surface);
}
