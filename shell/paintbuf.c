#define _GNU_SOURCE
#include <math.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "paintbuf.h"

static void paint(struct paintbuf *p);

static void buf_release(void *data, struct wl_buffer *b) {
	(void)b;
	struct pb_buf *pb = data;
	pb->busy = false;
	if (pb->owner->want) paint(pb->owner);
}
static const struct wl_buffer_listener buf_listener = { .release = buf_release };

void pb_free(struct paintbuf *p) {
	if (p->frame_cb) { wl_callback_destroy(p->frame_cb); p->frame_cb = NULL; }
	for (int i = 0; i < 2; i++) {
		if (p->bufs[i].b) wl_buffer_destroy(p->bufs[i].b);
		memset(&p->bufs[i], 0, sizeof p->bufs[i]);
	}
	if (p->map) { munmap(p->map, p->size * 2); p->map = NULL; }
	p->bw = p->bh = 0; p->last = NULL;
	p->want = false;
}

static bool alloc_bufs(struct paintbuf *p) {
	pb_free(p);
	size_t stride = (size_t)p->w * 4;
	p->size = stride * p->h;
	int fd = memfd_create("wayhorn-paintbuf", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, p->size * 2) < 0) return false;
	p->map = mmap(NULL, p->size * 2, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p->map == MAP_FAILED) { p->map = NULL; close(fd); return false; }
	struct wl_shm_pool *pool = wl_shm_create_pool(p->shm, fd, p->size * 2);
	for (int i = 0; i < 2; i++) {
		p->bufs[i].b = wl_shm_pool_create_buffer(pool, i * p->size, p->w, p->h, stride, WL_SHM_FORMAT_ARGB8888);
		p->bufs[i].data = p->map + i * p->size;
		p->bufs[i].owner = p;
		wl_buffer_add_listener(p->bufs[i].b, &buf_listener, &p->bufs[i]);
	}
	wl_shm_pool_destroy(pool);
	close(fd);
	p->bw = p->w; p->bh = p->h;
	p->p_x0 = p->p_y0 = p->p_x1 = p->p_y1 = 0;
	return true;
}

static void frame_done(void *d, struct wl_callback *cb, uint32_t t) {
	(void)t;
	struct paintbuf *p = d;
	wl_callback_destroy(cb);
	p->frame_cb = NULL;
	if (p->want) paint(p);
}
static const struct wl_callback_listener frame_listener = { .done = frame_done };

/* shrink the box to the pixels that differ between two frames; false: they are the same */
static bool changed_box(const struct paintbuf *p, const uint32_t *a, const uint32_t *b, int *x0, int *y0, int *x1, int *y1) {
	int l = *x0, t = *y0, r = *x1, m = *y1;
	#define ROW(d, y) ((d) + (size_t)(y) * p->w)
	while (t < m && !memcmp(ROW(a, t) + l, ROW(b, t) + l, (size_t)(r - l) * 4)) t++;
	if (t >= m) return false;
	while (m > t + 1 && !memcmp(ROW(a, m - 1) + l, ROW(b, m - 1) + l, (size_t)(r - l) * 4)) m--;
	int nl = r, nr = l;
	for (int y = t; y < m; y++) {
		const uint32_t *u = ROW(a, y), *v = ROW(b, y);
		for (int x = l; x < nl; x++) if (u[x] != v[x]) { nl = x; break; }
		for (int x = r; x > nr; x--) if (u[x - 1] != v[x - 1]) { nr = x; break; }
	}
	#undef ROW
	*x0 = nl; *y0 = t; *x1 = nr; *y1 = m;
	return true;
}

static void paint(struct paintbuf *p) {
	if (!p->surface || p->w <= 0 || p->h <= 0 || p->frame_cb) return;
	if (p->bw != p->w || p->bh != p->h || !p->bufs[0].b) { if (!alloc_bufs(p)) return; }
	struct pb_buf *ob = !p->bufs[0].busy ? &p->bufs[0] : !p->bufs[1].busy ? &p->bufs[1] : NULL;
	if (ob && ob == p->last && !p->bufs[ob == p->bufs].busy) ob = &p->bufs[ob == p->bufs];      /* keep the last frame to compare with */
	if (!ob) return; /* both still held by the compositor: the release event paints */
	p->want = false;
	/* bounded to the surface: an unbounded one answers nonsense (no ink) as soon as something paints with the SOURCE operator, and the
	   logon screen, whose background does, stayed black */
	cairo_rectangle_t all = { 0, 0, p->w, p->h };
	cairo_surface_t *rec = cairo_recording_surface_create(CAIRO_CONTENT_COLOR_ALPHA, &all);
	cairo_t *rc = cairo_create(rec);
	if (p->draw) p->draw(rc, p->w, p->h, p->user);
	cairo_destroy(rc);
	double ix, iy, iw, ih;
	cairo_recording_surface_ink_extents(rec, &ix, &iy, &iw, &ih);
	int nx0 = 0, ny0 = 0, nx1 = 0, ny1 = 0;
	if (iw > 0 && ih > 0) {
		nx0 = (int)floor(ix) - 2; ny0 = (int)floor(iy) - 2;
		nx1 = (int)ceil(ix + iw) + 2; ny1 = (int)ceil(iy + ih) + 2;
		if (nx0 < 0) nx0 = 0;
		if (ny0 < 0) ny0 = 0;
		if (nx1 > p->w) nx1 = p->w;
		if (ny1 > p->h) ny1 = p->h;
	}

	cairo_surface_t *cs = cairo_image_surface_create_for_data(ob->data, CAIRO_FORMAT_ARGB32, p->w, p->h, p->w * 4);
	cairo_t *cr = cairo_create(cs);
	if (ob->x1 > ob->x0 && ob->y1 > ob->y0) { /* what this buffer showed two frames ago must go */
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		cairo_rectangle(cr, ob->x0, ob->y0, ob->x1 - ob->x0, ob->y1 - ob->y0);
		cairo_fill(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	}
	if (nx1 > nx0 && ny1 > ny0) {
		cairo_rectangle(cr, nx0, ny0, nx1 - nx0, ny1 - ny0);
		cairo_clip(cr);
		cairo_set_source_surface(cr, rec, 0, 0);
		cairo_paint(cr);
	}
	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);
	cairo_surface_destroy(rec);
	ob->x0 = nx0; ob->y0 = ny0; ob->x1 = nx1; ob->y1 = ny1;

	int dx0 = nx0, dy0 = ny0, dx1 = nx1, dy1 = ny1; /* damage: now plus what the previous frame had */
	if (p->p_x1 > p->p_x0 && p->p_y1 > p->p_y0) {
		if (dx1 <= dx0 || dy1 <= dy0) { dx0 = p->p_x0; dy0 = p->p_y0; dx1 = p->p_x1; dy1 = p->p_y1; }
		else {
			if (p->p_x0 < dx0) dx0 = p->p_x0;
			if (p->p_y0 < dy0) dy0 = p->p_y0;
			if (p->p_x1 > dx1) dx1 = p->p_x1;
			if (p->p_y1 > dy1) dy1 = p->p_y1;
		}
	}
	p->p_x0 = nx0; p->p_y0 = ny0; p->p_x1 = nx1; p->p_y1 = ny1;

	wl_surface_attach(p->surface, ob->b, 0, 0);
	/* only what is different: a second hand must not make the compositor redraw (and blur the glass under) the whole Sidebar */
	bool cmp = p->last && p->last != ob;
	if (dx1 > dx0 && dy1 > dy0) {
		if (!cmp || changed_box(p, ob->data, p->last->data, &dx0, &dy0, &dx1, &dy1)) wl_surface_damage_buffer(p->surface, dx0, dy0, dx1 - dx0, dy1 - dy0);
	} else if (!cmp) wl_surface_damage_buffer(p->surface, 0, 0, 1, 1);
	p->last = ob;
	p->frame_cb = wl_surface_frame(p->surface);
	wl_callback_add_listener(p->frame_cb, &frame_listener, p);
	wl_surface_commit(p->surface);
	ob->busy = true;
	if (p->display) wl_display_flush(p->display);
}

void pb_request(struct paintbuf *p) {
	p->want = true;
	paint(p);
}
