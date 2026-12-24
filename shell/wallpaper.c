/* wayhorn-wallpaper (Dreamhorn): draws an image, or a looping silent video (a "Dream", like Vista Ultimate's DreamScene), on the
 * layer-shell background layer, scaled to cover the output. One process serves every monitor ($WAYHORN_OUTPUT "*" or unset): a Dream is
 * decoded once and each frame drawn on all of them (a process per monitor decoded the same 4K video twice, about 1 GB each);
 * a named $WAYHORN_OUTPUT keeps the old one-monitor behaviour. ~/.config/wayhorn/dream holds "paused" while the Dream is paused. Namespace "wallpaper" (no "wayhorn-" prefix, so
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
#include <time.h>
#include <wayland-client.h>
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>

#include "outsel.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

struct buf { struct wl_buffer *wb; void *data; size_t size; int w, h; bool busy, dead; };
struct app;
struct mon {                                     /* one monitor: its surface and its three buffers */
	struct app *a;
	struct wl_output *output; uint32_t gname;    /* gname: the wl_output global (0 for the picked one) */
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	int w, h; uint32_t last_w, last_h;
	struct buf bufs[3];
	bool used;
	struct wl_callback *frame_cb; long long cb_since;   /* waiting for the compositor to show the last frame (since, ms) */
	bool hidden;                                       /* no frame shown for a while: covered (a fullscreen game) */
};
#define MAXMON 8
struct app {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct mon mons[MAXMON];
	bool all;                 /* every monitor (else only $WAYHORN_OUTPUT's) */
	cairo_surface_t *image;
	bool running;
	int mode;                 /* 0 fill (cover), 1 fit, 2 stretch, 3 tile, 4 centre */
	double bg[3];             /* the colour behind (and instead of) the picture: color=r,g,b, path=none for colour only */
	/* Dreamhorn: a video wallpaper */
	GstElement *pipe, *sink;
	char vpath[1000];
	bool paused;
	bool covered;             /* every monitor's wallpaper is covered: the Dream is paused too, until one shows again */
	cairo_surface_t *vframe;  /* the newest decoded frame */
	GstSample *vsample; GstMapInfo vmap;      /* the decoded frame vframe is drawn from */
	int sw, sh, tw, th;       /* the clip's own size, and the smaller size the decoder is asked to deliver (0: its own) */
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
static void vframe_drop(struct app *a) {
	if (a->vframe) { cairo_surface_destroy(a->vframe); a->vframe = NULL; }
	if (a->vsample) { gst_buffer_unmap(gst_sample_get_buffer(a->vsample), &a->vmap); gst_sample_unref(a->vsample); a->vsample = NULL; }
}
static void dream_stop(struct app *a) {
	vframe_drop(a);
	if (a->pipe) { gst_element_set_state(a->pipe, GST_STATE_NULL); gst_object_unref(a->pipe); a->pipe = NULL; a->sink = NULL; }
	a->vpath[0] = 0;
}
static void dream_apply(struct app *a) {
	if (!a->pipe) return;
	gst_element_set_state(a->pipe, a->paused || a->covered ? GST_STATE_PAUSED : GST_STATE_PLAYING);
}
/* a software video decoder gets 4 threads: libav's "auto" took one per CPU thread, each holding its own 4K frames, so one
   4K VP9 Dream kept about 1 GB (measured in the wallpaper: auto 961 MB at 62% of a core, 4 threads 481 MB at 63%, 2 threads 402 MB at 79%) */
static void dream_element_setup(GstElement *pipe, GstElement *e, gpointer d) {
	(void)pipe; (void)d;
	GstElementFactory *f = gst_element_get_factory(e); if (!f) return;
	const char *n = gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(f));
	if (n && g_str_has_prefix(n, "avdec_") && g_object_class_find_property(G_OBJECT_GET_CLASS(e), "max-threads")) { const char *t = getenv("WAYHORN_DREAM_THREADS"); g_object_set(e, "max-threads", t ? atoi(t) : 4, NULL); }
}
static bool software_only;                       /* a hardware decoder failed here: software from now on */
/* hardware video decoders first, for this process only: several (gstreamer-vaapi's) are installed with rank "none" and never
   picked. Measured with the 4K VP9 Dream: VA-API 222 MB at 35% of a core, libav with 4 threads 481 MB at 63% */
static void dream_prefer_hardware(void) {
	static bool done; if (done || software_only) return; done = true;
	GList *fs = gst_element_factory_list_get_elements(GST_ELEMENT_FACTORY_TYPE_DECODER | GST_ELEMENT_FACTORY_TYPE_MEDIA_VIDEO, GST_RANK_NONE);
	for (GList *l = fs; l; l = l->next) { const char *k = gst_element_factory_get_metadata(l->data, GST_ELEMENT_METADATA_KLASS); if (k && strstr(k, "Hardware")) gst_plugin_feature_set_rank(GST_PLUGIN_FEATURE(l->data), GST_RANK_PRIMARY + 1); }
	gst_plugin_feature_list_free(fs);
}
static void dream_start(struct app *a, const char *path) {
	if (a->pipe && !strcmp(a->vpath, path)) return;
	if (!getenv("WAYHORN_DREAM_SOFTWARE")) dream_prefer_hardware();
	dream_stop(a);
	a->pipe = gst_element_factory_make("playbin", "dream");
	if (a->pipe) g_signal_connect(a->pipe, "element-setup", G_CALLBACK(dream_element_setup), NULL);
	a->sink = gst_element_factory_make("appsink", "dreamvideo");
	if (!a->pipe || !a->sink) { fprintf(stderr, "dreamhorn: GStreamer playbin/appsink missing\n"); dream_stop(a); return; }
	GstCaps *caps = gst_caps_from_string("video/x-raw,format=BGRx");
	if (a->tw > 0) gst_caps_set_simple(caps, "width", G_TYPE_INT, a->tw, "height", G_TYPE_INT, a->th, NULL);
	g_object_set(a->sink, "caps", caps, "sync", TRUE, "max-buffers", 2, "drop", TRUE, "enable-last-sample", FALSE, NULL);
	gst_caps_unref(caps);
	gchar *uri = gst_filename_to_uri(path, NULL);
	g_object_set(a->pipe, "uri", uri, "video-sink", a->sink, "mute", TRUE, NULL);
	g_free(uri);
	gst_util_set_object_arg(G_OBJECT(a->pipe), "flags", "video");      /* a Dream is silent: decode no audio at all */
	snprintf(a->vpath, sizeof a->vpath, "%s", path);
	dream_apply(a);
}
/* the size the monitors need of the clip: a 4K Dream on a 3440 or 1920 wide monitor is scaled down by the decoder's own
   hardware pass (VA-API's postprocessing) instead of by cairo, frame after frame, on the CPU */
static void dream_target(struct app *a, int *tw, int *th) {
	*tw = *th = 0;
	if (a->sw <= 0 || a->sh <= 0 || a->mode == 4) return;
	double kx = 0, ky = 0;
	for (int i = 0; i < MAXMON; i++) { struct mon *m = &a->mons[i]; if (!m->used || m->w <= 0 || m->h <= 0) continue;
		double x = (double)m->w / a->sw, y = (double)m->h / a->sh;
		if (a->mode != 2) x = y = a->mode == 1 ? fmin(x, y) : fmax(x, y);
		kx = fmax(kx, x); ky = fmax(ky, y); }
	if (kx <= 0 || ky <= 0 || kx > 1 || ky > 1 || kx * ky > 0.9) return;      /* no monitor yet, or too little to gain */
	*tw = ((int)ceil(a->sw * kx - 1e-6) + 1) & ~1; *th = ((int)ceil(a->sh * ky - 1e-6) + 1) & ~1;
}
static void dream_fit(struct app *a) {                               /* the clip's size is known, or a monitor changed: ask for the right size */
	int tw, th; if (!a->pipe || !a->sw) return;
	dream_target(a, &tw, &th);
	if (tw == a->tw && th == a->th) return;
	a->tw = tw; a->th = th;
	char path[1000]; snprintf(path, sizeof path, "%s", a->vpath);
	dream_stop(a); dream_start(a, path);
}
/* pull the newest frame; loop at the end of the clip; true when there is something new to draw */
static bool dream_poll(struct app *a) {
	if (!a->pipe) return false;
	GstBus *bus = gst_element_get_bus(a->pipe); GstMessage *m; bool failed = false;
	while ((m = gst_bus_pop_filtered(bus, GST_MESSAGE_EOS | GST_MESSAGE_ERROR))) {
		if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_EOS) gst_element_seek_simple(a->pipe, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT, 0);
		else { GError *e = NULL; gst_message_parse_error(m, &e, NULL); fprintf(stderr, "dreamhorn: %s\n", e ? e->message : "error"); if (e) g_error_free(e); failed = true; }
		gst_message_unref(m);
	}
	gst_object_unref(bus);
	if (failed) {                                                      /* a hardware decoder (VA, NVDEC, V4L2...) that fails on this machine: */
		char path[1000]; snprintf(path, sizeof path, "%s", a->vpath);
		dream_stop(a);
		if (!software_only) {
			software_only = true;
			GList *fs = gst_element_factory_list_get_elements(GST_ELEMENT_FACTORY_TYPE_DECODER | GST_ELEMENT_FACTORY_TYPE_MEDIA_VIDEO, GST_RANK_NONE);
			for (GList *l = fs; l; l = l->next) { const char *k = gst_element_factory_get_metadata(l->data, GST_ELEMENT_METADATA_KLASS); if (k && strstr(k, "Hardware")) gst_plugin_feature_set_rank(GST_PLUGIN_FEATURE(l->data), GST_RANK_NONE); }
			gst_plugin_feature_list_free(fs);
			fprintf(stderr, "dreamhorn: trying again without hardware decoders\n");
			dream_start(a, path);
		}
		return true;                                                   /* redraw: the last frame, or the colour */
	}
	bool got = false; GstSample *sm;
	while ((sm = gst_app_sink_try_pull_sample(GST_APP_SINK(a->sink), 0))) {
		GstCaps *c = gst_sample_get_caps(sm); GstVideoInfo vi; GstBuffer *b = gst_sample_get_buffer(sm); GstMapInfo mi;
		if (c && b && gst_video_info_from_caps(&vi, c) && gst_buffer_map(b, &mi, GST_MAP_READ)) {
			int w = GST_VIDEO_INFO_WIDTH(&vi), h = GST_VIDEO_INFO_HEIGHT(&vi), st = GST_VIDEO_INFO_PLANE_STRIDE(&vi, 0);
			if (st >= w * 4 && (size_t)st * (h - 1) + (size_t)w * 4 <= mi.size) {
				/* drawn from the decoder's own frame, kept until the next one: no 33 MB copy of each 4K frame */
				vframe_drop(a);
				a->vsample = gst_sample_ref(sm); a->vmap = mi;
				a->vframe = cairo_image_surface_create_for_data(mi.data, CAIRO_FORMAT_RGB24, w, h, st);
				if (!a->tw) { a->sw = w; a->sh = h; }
				got = true;
			} else gst_buffer_unmap(b, &mi);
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
		if (strcmp(a->vpath, path)) a->sw = a->sh = a->tw = a->th = 0;   /* another clip: its size is not known yet */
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


static void buffer_release(void *data, struct wl_buffer *b) {
	struct buf *buf = data;
	buf->busy = false;
	if (buf->dead) { wl_buffer_destroy(b); munmap(buf->data, buf->size); memset(buf, 0, sizeof *buf); }
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static struct buf *buf_get(struct app *a, struct mon *m, int w, int h) {
	struct buf *free_ = NULL;
	for (int i = 0; i < 3; i++) {
		struct buf *b = &m->bufs[i];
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

static long long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }
/* the compositor shows the frame: the monitor's wallpaper is visible. wlroots sends no "done" to a fully covered surface,
   so a callback still waiting after 300 ms means covered (Vista's DreamScene pauses under a fullscreen program too) */
static void dream_cover_check(struct app *a);
static void frame_done(void *d, struct wl_callback *cb, uint32_t t) {
	(void)t; struct mon *m = d; wl_callback_destroy(cb); m->frame_cb = NULL;
	bool was = m->hidden; m->hidden = false;
	if (was) dream_cover_check(m->a);
}
static const struct wl_callback_listener frame_listener = { frame_done };
static void dream_cover_check(struct app *a) {
	bool any = false, all_hidden = true;
	for (int i = 0; i < MAXMON; i++) { struct mon *m = &a->mons[i]; if (!m->used || !m->surface) continue; any = true;
		if (m->frame_cb && !m->hidden && now_ms() - m->cb_since > 300) m->hidden = true;
		if (!m->hidden) all_hidden = false; }
	bool cov = any && all_hidden;
	if (cov != a->covered) { a->covered = cov; dream_apply(a); }
}
static void draw(struct app *a, struct mon *m) {
	int w = m->w, h = m->h; if (!m->used || !m->surface || w <= 0 || h <= 0) return;
	if (a->pipe && m->frame_cb) return;                 /* a video frame waits to be shown (or the monitor is covered): skip this one */
	struct buf *buf = buf_get(a, m, w, h);
	if (!buf) return;
	int stride = w * 4;
	cairo_surface_t *cs = cairo_image_surface_create_for_data(buf->data, CAIRO_FORMAT_RGB24, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	cairo_surface_t *img = a->pipe ? a->vframe : a->image;
	if (!(a->pipe && img && (a->mode == 0 || a->mode == 2))) { cairo_set_source_rgb(cr, a->bg[0], a->bg[1], a->bg[2]); cairo_paint(cr); }   /* a video that covers it all needs no colour under it */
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
			double ox = (w - iw * sx) / 2, oy = (h - ih * sy) / 2;
			if (a->pipe && sx == 1 && sy == 1) { ox = floor(ox); oy = floor(oy); cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE); }   /* whole pixels: a plain copy */
			cairo_translate(cr, ox, oy);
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
	wl_surface_attach(m->surface, buf->wb, 0, 0);
	wl_surface_damage_buffer(m->surface, 0, 0, w, h);
	if (a->pipe && !m->frame_cb) { m->frame_cb = wl_surface_frame(m->surface); wl_callback_add_listener(m->frame_cb, &frame_listener, m); m->cb_since = now_ms(); }
	wl_surface_commit(m->surface);
}
static void draw_all(struct app *a) { for (int i = 0; i < MAXMON; i++) draw(a, &a->mons[i]); }

static void ls_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial,
		uint32_t w, uint32_t h) {
	struct mon *m = d;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	/* the compositor re-sends configures after any layer change: repainting (and re-uploading) a full-screen
	 * image for an unchanged size is what made the session stutter */
	if (w == m->last_w && h == m->last_h && w) { wl_surface_commit(m->surface); return; }
	m->last_w = w; m->last_h = h;
	m->w = w; m->h = h;
	if (w && h) draw(m->a, m);
}
static void mon_drop(struct mon *m) {            /* the monitor went away */
	if (!m->used) return;
	for (int i = 0; i < 3; i++) { struct buf *b = &m->bufs[i]; if (!b->wb) continue; if (b->busy) b->dead = true; else { wl_buffer_destroy(b->wb); munmap(b->data, b->size); memset(b, 0, sizeof *b); } }
	if (m->frame_cb) { wl_callback_destroy(m->frame_cb); m->frame_cb = NULL; } m->hidden = false;
	if (m->layer_surface) zwlr_layer_surface_v1_destroy(m->layer_surface);
	if (m->surface) wl_surface_destroy(m->surface);
	m->layer_surface = NULL; m->surface = NULL; m->used = false; m->w = m->h = 0; m->last_w = m->last_h = 0;
}
static void ls_closed(void *d, struct zwlr_layer_surface_v1 *ls) {
	(void)ls;
	struct mon *m = d;
	if (!m->a->all) { m->a->running = false; return; }
	mon_drop(m);
}
static const struct zwlr_layer_surface_v1_listener ls_listener = {
	.configure = ls_configure, .closed = ls_closed,
};

static void mon_surface(struct app *a, struct mon *m) {   /* the layer surface on the background, covering the monitor */
	m->a = a; m->used = true;
	m->surface = wl_compositor_create_surface(a->compositor);
	m->layer_surface = zwlr_layer_shell_v1_get_layer_surface(a->layer_shell, m->surface, m->output, ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "wallpaper");
	zwlr_layer_surface_v1_set_size(m->layer_surface, 0, 0);
	zwlr_layer_surface_v1_set_anchor(m->layer_surface,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_exclusive_zone(m->layer_surface, -1);
	zwlr_layer_surface_v1_add_listener(m->layer_surface, &ls_listener, m);
	wl_surface_commit(m->surface);
}
static bool reg_ready;                           /* after the first roundtrip: new monitors get a surface at once */
static void reg_global(void *d, struct wl_registry *r, uint32_t name,
		const char *iface, uint32_t ver) {
	struct app *a = d;
	if (!strcmp(iface, wl_compositor_interface.name))
		a->compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		a->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, wl_output_interface.name)) {
		struct wl_output *o = ui_output_bind(r, name, ver);
		if (a->all && o) for (int i = 0; i < MAXMON; i++) if (!a->mons[i].used && !a->mons[i].output) {
			a->mons[i].output = o; a->mons[i].gname = name;
			if (reg_ready) mon_surface(a, &a->mons[i]);
			break;
		}
	}
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
		a->layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) {
	(void)r; struct app *a = d;
	for (int i = 0; i < MAXMON; i++) if (a->mons[i].gname == n && a->mons[i].output) { mon_drop(&a->mons[i]); a->mons[i].output = NULL; a->mons[i].gname = 0; }
	ui_output_unbind(n);
}
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int main(int argc, char **argv) {
	struct app app = { .running = true };
	{ const char *o = getenv("WAYHORN_OUTPUT"); app.all = !o || !*o || !strcmp(o, "*"); }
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

	if (app.all) { for (int i = 0; i < MAXMON; i++) if (app.mons[i].output) mon_surface(&app, &app.mons[i]); }
	else { app.mons[0].output = ui_output_pick(app.display, false); mon_surface(&app, &app.mons[0]); }   /* $WAYHORN_OUTPUT: that monitor only */
	reg_ready = true;

	while (app.running) {      /* the Wayland fd, and once a second a look at the settings file (Desktop Background) */
		wl_display_flush(app.display);
		while (wl_display_prepare_read(app.display) != 0) wl_display_dispatch_pending(app.display);
		struct pollfd pfd = { wl_display_get_fd(app.display), POLLIN, 0 };
		if (poll(&pfd, 1, app.pipe && !app.paused ? 12 : 250) > 0 && (pfd.revents & POLLIN)) { if (wl_display_read_events(app.display) < 0) break; }
		else wl_display_cancel_read(app.display);
		if (wl_display_dispatch_pending(app.display) < 0) break;
		long long dm = dream_mtime();
		if (dm != dseen) { dseen = dm; app.paused = dream_paused(); dream_apply(&app); }
		if (app.pipe) dream_cover_check(&app);
		if (app.pipe && dream_poll(&app)) draw_all(&app);   /* one decoded frame, every monitor */
		if (app.pipe) dream_fit(&app);
		long long m = cfg_mtime();
		if (m != seen) {
			seen = m;
			if (load_config(&app, path)) draw_all(&app);
		}
	}
	return 0;
}
