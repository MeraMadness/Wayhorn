#ifndef WAYHORN_PAINTBUF_H
#define WAYHORN_PAINTBUF_H

#include <cairo.h>
#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>

/* Efficient repainting of a (usually full-output) transparent shm surface that only draws a small part of itself,
 * like a flyout or a popup menu: two persistent buffers, at most one repaint per frame callback, and every frame is
 * recorded first so that only the region with ink (plus what the previous frame covered) is cleared, painted and
 * damaged. A client that repaints slowly gets disconnected by the compositor once its event queue overflows, so
 * repaints must stay cheap even under a 1000 Hz mouse. */

typedef void (*pb_draw_fn)(cairo_t *cr, int w, int h, void *user);

struct pb_buf {
	struct wl_buffer *b;
	void *data;
	bool busy;
	int x0, y0, x1, y1;                   /* the part of this buffer that holds ink from its last frame */
	struct paintbuf *owner;
};

struct paintbuf {
	/* set by the user before the first pb_request */
	struct wl_display *display;
	struct wl_shm *shm;
	struct wl_surface *surface;
	pb_draw_fn draw;
	void *user;
	int w, h;                             /* current surface size; 0 until configured */
	/* private */
	struct pb_buf bufs[2];
	char *map;
	size_t size;
	int bw, bh;
	struct wl_callback *frame_cb;
	bool want;
	struct pb_buf *last;                  /* the one the compositor was given last */
	int p_x0, p_y0, p_x1, p_y1;           /* ink bounds of the last committed frame */
};

void pb_request(struct paintbuf *p);      /* repaint soon (coalesced) */
void pb_free(struct paintbuf *p);         /* call before the surface is destroyed */

#endif
