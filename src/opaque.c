/* Which parts of a window are solid. A program may tell (wl_surface.set_opaque_region); most small ones, ours included, never do, and then the
 * scene has to draw, tint and blur everything that lies under the window although none of it can be seen. On an old laptop that is the
 * difference between 20 and 60 frames a second. So we look for ourselves: when such a program hands over a new picture (shared memory, with
 * alpha) the alpha bytes are read once, in bands of 16 lines, only where the picture changed.
 *
 * The pixels are ours to read only while the commit is being handled (client_commit): afterwards the program may draw in them again. */
#include "wayhorn.h"
#include <drm_fourcc.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>

#define BAND 16
#define MINRUN 48        /* narrower solid pieces are not worth a rectangle */
#define RUNS 6           /* per band */
#define RIM 12           /* the blur of the glass around reads this far under the solid part (2^(passes+1) * radius): it must be drawn there */

struct opaque {
	struct wlr_surface *surface;
	struct wl_listener commit, destroy;
	bool own;            /* the program describes itself: leave it alone */
	int w, h, nb;
	struct { short x[RUNS], w[RUNS]; int n; } *band;
	uint32_t *acc; int acc_n;
};

static void scan_band(struct opaque *o, const uint8_t *data, size_t stride, int b) {
	int y0 = b * BAND, y1 = y0 + BAND > o->h ? o->h : y0 + BAND, w = o->w;
	uint32_t *acc = o->acc;
	memset(acc, 0xff, (size_t)w * 4);
	for (int y = y0; y < y1; y++) {
		const uint32_t *p = (const uint32_t *)(data + (size_t)y * stride);
		for (int x = 0; x < w; x++) acc[x] &= p[x];             /* a plain loop: the compiler does it 4 or 8 pixels at a time */
	}
	int n = 0;
	for (int x = 0; x < w && n < RUNS;) {
		while (x < w && acc[x] < 0xff000000u) x++;
		int s = x;
		while (x < w && acc[x] >= 0xff000000u) x++;
		if (x - s >= MINRUN) { o->band[b].x[n] = (short)s; o->band[b].w[n++] = (short)(x - s); }
	}
	o->band[b].n = n;
}

static void forget(struct opaque *o) { free(o->band); o->band = NULL; o->w = o->h = o->nb = 0; }

static void on_commit(struct wl_listener *l, void *data) {
	(void)data;
	struct opaque *o = wl_container_of(l, o, commit);
	struct wlr_surface *sf = o->surface;
	struct wlr_surface_state *p = &sf->pending;
	if (p->committed & WLR_SURFACE_STATE_OPAQUE_REGION) o->own = true;
	if (o->own || !(p->committed & WLR_SURFACE_STATE_BUFFER) || !p->buffer) return;
	void *px; uint32_t fmt; size_t stride;
	int w = p->buffer->width, h = p->buffer->height;
	bool plain = p->scale == 1 && p->transform == WL_OUTPUT_TRANSFORM_NORMAL && !p->viewport.has_src && !p->viewport.has_dst && w < 32000;
	bool got = plain && wlr_buffer_begin_data_ptr_access(p->buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ, &px, &fmt, &stride);
	if (got && fmt != DRM_FORMAT_ARGB8888) { wlr_buffer_end_data_ptr_access(p->buffer); got = false; }
	if (!got) {                          /* a GPU picture, no alpha, or scaled: say nothing, as before */
		if (o->band) { forget(o); pixman_region32_clear(&p->opaque); p->committed |= WLR_SURFACE_STATE_OPAQUE_REGION; }
		return;
	}
	int y0 = 0, y1 = h;
	if (o->band && w == o->w && h == o->h) {
		y0 = h; y1 = 0;                  /* only the changed lines */
		const pixman_region32_t *d[2] = { &p->surface_damage, &p->buffer_damage };
		for (int i = 0; i < 2; i++) if (pixman_region32_not_empty(d[i])) {
			const pixman_box32_t *e = pixman_region32_extents(d[i]);
			if (e->y1 < y0) y0 = e->y1;
			if (e->y2 > y1) y1 = e->y2;
		}
		if (y0 < 0) y0 = 0;
		if (y1 > h) y1 = h;
	} else {
		forget(o);
		o->w = w; o->h = h; o->nb = (h + BAND - 1) / BAND;
		o->band = calloc(o->nb, sizeof *o->band);
		if (o->acc_n < w) { free(o->acc); o->acc = malloc((size_t)w * 4); o->acc_n = o->acc ? w : 0; }
		if (!o->band || !o->acc) { wlr_buffer_end_data_ptr_access(p->buffer); forget(o); return; }
	}
	if (y1 > y0) for (int b = y0 / BAND; b <= (y1 - 1) / BAND; b++) scan_band(o, px, stride, b);
	wlr_buffer_end_data_ptr_access(p->buffer);
	if (y1 <= y0) return;
	pixman_region32_clear(&p->opaque);
	for (int b = 0; b < o->nb; b++) for (int i = 0; i < o->band[b].n; i++) {
		int y = b * BAND, bh = y + BAND > h ? h - y : BAND;
		pixman_region32_union_rect(&p->opaque, &p->opaque, o->band[b].x[i], y, o->band[b].w[i], bh);
	}
	pixman_region32_t all, moved; pixman_region32_init(&all); pixman_region32_init(&moved);
	pixman_region32_copy(&all, &p->opaque);
	static const int dx[8] = { -RIM, RIM, 0, 0, -RIM, RIM, -RIM, RIM }, dy[8] = { 0, 0, -RIM, RIM, -RIM, -RIM, RIM, RIM };
	for (int i = 0; i < 8; i++) {
		pixman_region32_copy(&moved, &all); pixman_region32_translate(&moved, dx[i], dy[i]);
		pixman_region32_intersect(&p->opaque, &p->opaque, &moved);
	}
	pixman_region32_fini(&all); pixman_region32_fini(&moved);
	p->committed |= WLR_SURFACE_STATE_OPAQUE_REGION;
}

static void on_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct opaque *o = wl_container_of(l, o, destroy);
	wl_list_remove(&o->commit.link); wl_list_remove(&o->destroy.link);
	free(o->band); free(o->acc); free(o);
}

void opaque_watch(struct wlr_surface *surface) {
	struct opaque *o = calloc(1, sizeof *o);
	if (!o) return;
	o->surface = surface;
	o->commit.notify = on_commit; wl_signal_add(&surface->events.client_commit, &o->commit);
	o->destroy.notify = on_destroy; wl_signal_add(&surface->events.destroy, &o->destroy);
}
