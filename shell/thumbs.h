#ifndef WAYHORN_THUMBS_H
#define WAYHORN_THUMBS_H

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <stdbool.h>
#include <time.h>

/* Thumbnails for the file windows and the desktop: pictures are loaded directly; everything else (videos, PDFs, documents, SVG, ...) goes
 * through the thumbnailers installed on the system (/usr/share/thumbnailers/*.thumbnailer, the freedesktop standard) and is kept in the
 * shared cache ~/.cache/thumbnails/large, so other programs reuse the same files. Videos fall back to an ffmpeg frame. */

/* a thumbnail can be made for this content type (cheap, cached per type) */
bool vt_thumb_can(const char *content_type);
/* make it (slow: call from a worker thread). size is the longest side; NULL when it cannot be made. */
GdkPixbuf *vt_thumb_make(const char *path, const char *content_type, time_t mtime, int size);

/* a pixbuf as a cairo surface (premultiplied ARGB) */
cairo_surface_t *vt_surface_from_pixbuf(GdkPixbuf *pb);
/* draw a thumbnail the way Vista does: a white frame with a soft shadow, the picture fitted inside a box x box cell (bottom aligned);
 * film = a video: a film strip on both sides and the orange play button */
void vt_draw_thumb(cairo_t *cr, cairo_surface_t *s, double x, double y, int box, bool film);

#endif
