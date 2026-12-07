/* wayhorn-wallpaper (Dreamhorn): draws an image, or a looping silent video (a "Dream", like Vista Ultimate's DreamScene), on the
 * layer-shell background layer, scaled to cover the output. ~/.config/wayhorn/dream holds "paused" while the Dream is paused. Namespace "wallpaper" (no "wayhorn-" prefix, so
 * the compositor does not blur it). */
#define _GNU_SOURCE
#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <poll.h>
#include <sys/stat.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>

#include "outsel.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

struct app {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_output *output;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	cairo_surface_t *image;
	bool running;
	int mode;                 /* 0 fill (cover), 1 fit, 2 stretch, 3 tile, 4 centre */
	double bg[3];             /* the colour behind (and instead of) the picture: color=r,g,b, path=none for colour only */
	int w, h;                 /* the current size, for repainting after a change */
	/* Dreamhorn: a video wallpaper */
	GstElement *pipe, *sink;
	char vpath[1000];
	bool paused;
	cairo_surface_t *vframe;  /* the newest decoded frame */
	bool dirty;               /* a frame arrived that is not on screen yet */
};
static bool is_video(const char *p) {
	static const char *ext[] = { ".mp4", ".m4v", ".mkv", ".webm", ".mov", ".avi", ".wmv", ".mpg", ".mpeg", ".ogv", ".flv", ".asf" };
	size_t n = strlen(p);
	for (unsigned i = 0; i < sizeof ext / sizeof *ext; i++) { size_t l = strlen(ext[i]); if (n > l && !strcasecmp(p + n - l, ext[i])) return true; }
	return false;
}
static char dream_path_buf[600];
static long long dream_mtime(void) { struct stat st; return stat(dream_path_buf, &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0; }
static bool dream_paused(void) { char l[64] = ""; FILE *f = fopen(dream_path_buf, "r"); if (f) { if (fgets(l, sizeof l, f)) {} fclose(f); } return !strncmp(l, "paused", 6); }
static void dream_stop(struct app *a) {
	if (a->pipe) { gst_element_set_state(a->pipe, GST_STATE_NULL); gst_object_unref(a->pipe); a->pipe = NULL; a->sink = NULL; }
	if (a->vframe) { cairo_surface_destroy(a->vframe); a->vframe = NULL; }
	a->vpath[0] = 0;
}
static void dream_apply(struct app *a) {
	if (!a->pipe) return;
	gst_element_set_state(a->pipe, a->paused ? GST_STATE_PAUSED : GST_STATE_PLAYING);
}
static void dream_start(struct app *a, const char *path) {
	if (a->pipe && !strcmp(a->vpath, path)) return;
	dream_stop(a);
	a->pipe = gst_element_factory_make("playbin", "dream");
	a->sink = gst_element_factory_make("appsink", "dreamvideo");
	if (!a->pipe || !a->sink) { fprintf(stderr, "dreamhorn: GStreamer playbin/appsink missing\n"); dream_stop(a); return; }
	GstCaps *caps = gst_caps_from_string("video/x-raw,format=BGRx");
	g_object_set(a->sink, "caps", caps, "sync", TRUE, "max-buffers", 2, "drop", TRUE, "enable-last-sample", FALSE, NULL);
	gst_caps_unref(caps);
	gchar *uri = gst_filename_to_uri(path, NULL);
	g_object_set(a->pipe, "uri", uri, "video-sink", a->sink, "mute", TRUE, NULL);
	g_free(uri);
	gst_util_set_object_arg(G_OBJECT(a->pipe), "flags", "video");      /* a Dream is silent: decode no audio at all */
	snprintf(a->vpath, sizeof a->vpath, "%s", path);
	dream_apply(a);
}
/* pull the newest frame; loop at the end of the clip; true when there is something new to draw */
static bool dream_poll(struct app *a) {
	if (!a->pipe) return false;
	GstBus *bus = gst_element_get_bus(a->pipe); GstMessage *m;
	while ((m = gst_bus_pop_filtered(bus, GST_MESSAGE_EOS | GST_MESSAGE_ERROR))) {
		if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_EOS) gst_element_seek_simple(a->pipe, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT, 0);
		else { GError *e = NULL; gst_message_parse_error(m, &e, NULL); fprintf(stderr, "dreamhorn: %s\n", e ? e->message : "error"); if (e) g_error_free(e); }
		gst_message_unref(m);
	}
	gst_object_unref(bus);
	bool got = false; GstSample *sm;
	while ((sm = gst_app_sink_try_pull_sample(GST_APP_SINK(a->sink), 0))) {
		GstCaps *c = gst_sample_get_caps(sm); GstVideoInfo vi; GstBuffer *b = gst_sample_get_buffer(sm); GstMapInfo mi;
		if (c && b && gst_video_info_from_caps(&vi, c) && gst_buffer_map(b, &mi, GST_MAP_READ)) {
			int w = GST_VIDEO_INFO_WIDTH(&vi), h = GST_VIDEO_INFO_HEIGHT(&vi), st = GST_VIDEO_INFO_PLANE_STRIDE(&vi, 0);
			if (!a->vframe || cairo_image_surface_get_width(a->vframe) != w || cairo_image_surface_get_height(a->vframe) != h) {
				if (a->vframe) cairo_surface_destroy(a->vframe);
				a->vframe = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
			}
			unsigned char *dst = cairo_image_surface_get_data(a->vframe); int ds = cairo_image_surface_get_stride(a->vframe);
			cairo_surface_flush(a->vframe);
			for (int y = 0; y < h && (size_t)(y * st + w * 4) <= mi.size; y++) memcpy(dst + y * ds, mi.data + y * st, (size_t)w * 4);
			cairo_surface_mark_dirty(a->vframe); gst_buffer_unmap(b, &mi); got = true;
		}
		gst_sample_unref(sm);
	}
	return got;
}

/* ~/.config/wayhorn/wallpaper: path=<image>|none  mode=fill|fit|stretch|tile|center  color=r,g,b  (Desktop Background and the themes write it) */
static char cfg_path_buf[600];
static long long cfg_mtime(void) {
	struct stat st;
	return stat(cfg_path_buf, &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
}

/* any image gdk-pixbuf reads (JPEG, PNG, ...) as a cairo surface; NULL if it cannot be read */
static cairo_surface_t *load_image(const char *path) {
	GdkPixbuf *pb = gdk_pixbuf_new_from_file(path, NULL);
	if (!pb) return NULL;
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	const guchar *src = gdk_pixbuf_get_pixels(pb);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	uint32_t *dst = (uint32_t *)cairo_image_surface_get_data(s);
	int ds = cairo_image_surface_get_stride(s) / 4;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			const guchar *p = src + (size_t)y * rs + (size_t)x * n;
			dst[y * ds + x] = 0xff000000u | p[0] << 16 | p[1] << 8 | p[2];
		}
	cairo_surface_mark_dirty(s);
	g_object_unref(pb);
	return s;
}

/* returns true when something changed */
static bool load_config(struct app *a, const char *forced) {
	char path[1000] = "", line[1100];
	int mode = a->mode, cr_, cg_, cb_;
	a->bg[0] = 0.05; a->bg[1] = 0.1; a->bg[2] = 0.15;
	FILE *f = fopen(cfg_path_buf, "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			line[strcspn(line, "\r\n")] = 0;
			if (sscanf(line, "color=%d,%d,%d", &cr_, &cg_, &cb_) == 3) { a->bg[0] = cr_ / 255.0; a->bg[1] = cg_ / 255.0; a->bg[2] = cb_ / 255.0; }
			else if (!strncmp(line, "path=", 5)) snprintf(path, sizeof path, "%s", line + 5);
			else if (!strncmp(line, "mode=", 5)) mode = !strcmp(line + 5, "fit") ? 1 : !strcmp(line + 5, "stretch") ? 2 : !strcmp(line + 5, "tile") ? 3 : !strcmp(line + 5, "center") ? 4 : 0;
		}
		fclose(f);
	}
	if (!strcmp(path, "none")) {                                        /* a colour only (the Windows Classic theme) */
		dream_stop(a);
		if (a->image) { cairo_surface_destroy(a->image); a->image = NULL; }
		return true;
	}
	if (!path[0] && forced) snprintf(path, sizeof path, "%s", forced);
	if (path[0] && is_video(path)) {                                    /* a Dream: the video plays, the still image is only a placeholder */
		if (a->image) { cairo_surface_destroy(a->image); a->image = NULL; }
		a->mode = mode == 3 ? 0 : mode;
		dream_start(a, path);
		return true;
	}
	dream_stop(a);
	cairo_surface_t *img = path[0] ? load_image(path) : NULL;
	if (!img && !path[0]) return false;
	if (!img) { fprintf(stderr, "wallpaper: cannot load %s\n", path); return false; }
	if (a->image) cairo_surface_destroy(a->image);
	a->image = img;
	a->mode = mode;
	return true;
}

struct buf { struct wl_buffer *wb; void *data; size_t size; int w, h; bool busy, dead; };
static struct buf bufs[3];

static void buffer_release(void *data, struct wl_buffer *b) {
	struct buf *buf = data;
	buf->busy = false;
	if (buf->dead) { wl_buffer_destroy(b); munmap(buf->data, buf->size); memset(buf, 0, sizeof *buf); }
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static struct buf *buf_get(struct app *a, int w, int h) {
	struct buf *free_ = NULL;
	for (int i = 0; i < 3; i++) {
		struct buf *b = &bufs[i];
		if (b->wb && !b->busy && (b->w != w || b->h != h)) { wl_buffer_destroy(b->wb); munmap(b->data, b->size); memset(b, 0, sizeof *b); }
		if (b->wb && !b->busy && b->w == w && b->h == h) return b;
		if (!b->wb && !free_) free_ = b;
	}
	if (!free_) return NULL;                                           /* all three are still held by the compositor: skip this frame */
	int stride = w * 4; size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-wallpaper", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) { perror("shm"); return NULL; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(a->shm, fd, size);
	free_->wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	free_->data = data; free_->size = size; free_->w = w; free_->h = h; free_->busy = false; free_->dead = false;
	wl_buffer_add_listener(free_->wb, &buffer_listener, free_);
	return free_;
}

static void draw(struct app *a, int w, int h) {
	struct buf *buf = buf_get(a, w, h);
	if (!buf) return;
	int stride = w * 4;
	cairo_surface_t *cs = cairo_image_surface_create_for_data(buf->data, CAIRO_FORMAT_RGB24, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	cairo_set_source_rgb(cr, a->bg[0], a->bg[1], a->bg[2]);
	cairo_paint(cr);
	cairo_surface_t *img = a->pipe ? a->vframe : a->image;
	if (img) {
		double iw = cairo_image_surface_get_width(img);
		double ih = cairo_image_surface_get_height(img);
		double sx = (double)w / iw, sy = (double)h / ih;
		if (a->mode == 3 && !a->pipe) {                       /* tile */
			cairo_set_source_surface(cr, img, 0, 0);
			cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_REPEAT);
			cairo_paint(cr);
		} else {
			if (a->mode == 2) { /* stretch: both axes independently */ }
			else if (a->mode == 4) sx = sy = 1;                   /* centre at its own size */
			else sx = sy = (a->mode == 1) ? (sx < sy ? sx : sy) : (sx > sy ? sx : sy);   /* fit / fill */
			cairo_translate(cr, (w - iw * sx) / 2, (h - ih * sy) / 2);
			cairo_scale(cr, sx, sy);
			cairo_set_source_surface(cr, img, 0, 0);
			cairo_pattern_set_filter(cairo_get_source(cr), a->pipe ? CAIRO_FILTER_BILINEAR : CAIRO_FILTER_BEST);
			cairo_paint(cr);
		}
	}
	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);

	buf->busy = true;
	wl_surface_attach(a->surface, buf->wb, 0, 0);
	wl_surface_damage_buffer(a->surface, 0, 0, w, h);
	wl_surface_commit(a->surface);
}

static void ls_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial,
		uint32_t w, uint32_t h) {
	struct app *a = d;
	static uint32_t last_w, last_h;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	/* the compositor re-sends configures after any layer change: repainting (and re-uploading) a full-screen
	 * image for an unchanged size is what made the session stutter */
	if (w == last_w && h == last_h && w) { wl_surface_commit(a->surface); return; }
	last_w = w; last_h = h;
	a->w = w; a->h = h;
	if (w && h) draw(a, w, h);
}
static void ls_closed(void *d, struct zwlr_layer_surface_v1 *ls) {
	(void)ls;
	((struct app *)d)->running = false;
}
static const struct zwlr_layer_surface_v1_listener ls_listener = {
	.configure = ls_configure, .closed = ls_closed,
};

static void reg_global(void *d, struct wl_registry *r, uint32_t name,
		const char *iface, uint32_t ver) {
	struct app *a = d;
	if (!strcmp(iface, wl_compositor_interface.name))
		a->compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		a->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, wl_output_interface.name))
		ui_output_bind(r, name, ver);
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
		a->layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int main(int argc, char **argv) {
	struct app app = { .running = true };
	gst_init(NULL, NULL);
	const char *path = argc > 1 ? argv[1] : getenv("WAYHORN_WALLPAPER");
	char def[1100];
	if (!path) {
		const char *assets = getenv("WAYHORN_ASSETS");
		snprintf(def, sizeof def, "%s/wallpaper.png", assets ? assets : "local-assets/wayhorn");
		path = def;
	}
	{
		const char *home = getenv("HOME");
		snprintf(cfg_path_buf, sizeof cfg_path_buf, "%s/.config/wayhorn/wallpaper", home ? home : ".");
	}
	{ const char *home = getenv("HOME"); snprintf(dream_path_buf, sizeof dream_path_buf, "%s/.config/wayhorn/dream", home ? home : "."); }
	long long seen = cfg_mtime(), dseen = dream_mtime();
	app.paused = dream_paused();
	if (!(seen && load_config(&app, path))) {   /* the chosen wallpaper, else the default one */
		app.image = load_image(path);
		if (!app.image) fprintf(stderr, "wallpaper: cannot load %s, using a plain background\n", path);
	}

	app.display = wl_display_connect(NULL);
	if (!app.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(app.display);
	wl_registry_add_listener(reg, &reg_listener, &app);
	wl_display_roundtrip(app.display);
	if (!app.compositor || !app.shm || !app.layer_shell) {
		fprintf(stderr, "compositor lacks wl_compositor/wl_shm/wlr-layer-shell\n");
		return 1;
	}

	app.output = ui_output_pick(app.display, false); /* $WAYHORN_OUTPUT: one wallpaper per monitor */
	app.surface = wl_compositor_create_surface(app.compositor);
	app.layer_surface = zwlr_layer_shell_v1_get_layer_surface(app.layer_shell,
		app.surface, app.output, ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "wallpaper");
	zwlr_layer_surface_v1_set_size(app.layer_surface, 0, 0);
	zwlr_layer_surface_v1_set_anchor(app.layer_surface,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_exclusive_zone(app.layer_surface, -1);
	zwlr_layer_surface_v1_add_listener(app.layer_surface, &ls_listener, &app);
	wl_surface_commit(app.surface);

	while (app.running) {      /* the Wayland fd, and once a second a look at the settings file (Desktop Background) */
		wl_display_flush(app.display);
		while (wl_display_prepare_read(app.display) != 0) wl_display_dispatch_pending(app.display);
		struct pollfd pfd = { wl_display_get_fd(app.display), POLLIN, 0 };
		if (poll(&pfd, 1, app.pipe && !app.paused ? 12 : 250) > 0 && (pfd.revents & POLLIN)) { if (wl_display_read_events(app.display) < 0) break; }
		else wl_display_cancel_read(app.display);
		if (wl_display_dispatch_pending(app.display) < 0) break;
		long long dm = dream_mtime();
		if (dm != dseen) { dseen = dm; app.paused = dream_paused(); dream_apply(&app); }
		if (app.pipe && dream_poll(&app) && app.w && app.h) draw(&app, app.w, app.h);
		long long m = cfg_mtime();
		if (m != seen) {
			seen = m;
			if (load_config(&app, path) && app.w && app.h) draw(&app, app.w, app.h);
		}
	}
	return 0;
}
