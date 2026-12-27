/* wayhorn-wallpaper (Dreamhorn): draws an image, or a looping silent video (a "Dream", like Vista Ultimate's DreamScene), on the
 * layer-shell background layer, scaled to cover the output. One process serves every monitor ($WAYHORN_OUTPUT "*" or unset): a Dream is
 * decoded once and each frame drawn on all of them (a process per monitor decoded the same 4K video twice, about 1 GB each);
 * a named $WAYHORN_OUTPUT keeps the old one-monitor behaviour. ~/.config/wayhorn/dream holds "paused" while the Dream is paused. Namespace "wallpaper" (no "wayhorn-" prefix, so
 * the compositor does not blur it). */
#define _GNU_SOURCE
#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <poll.h>
#include <dirent.h>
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
#include "wlloop.h"
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <gst/video/video-info-dma.h>
#include <gst/allocators/gstdmabuf.h>

#include "outsel.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "linux-dmabuf-v1-client-protocol.h"
#include "viewporter-client-protocol.h"

#define MAXSLIDES 2000
#define MAXDIRS 20
struct buf { struct wl_buffer *wb; void *data; size_t size; int w, h; bool busy, dead; };
struct app;
struct mon {                                     /* one monitor: its surface and its three buffers */
	struct app *a;
	struct wl_output *output; uint32_t gname;    /* gname: the wl_output global (0 for the picked one) */
	struct wl_surface *surface; struct wp_viewport *vp; bool vp_on;
	struct zwlr_layer_surface_v1 *layer_surface;
	int w, h; uint32_t last_w, last_h;
	struct buf bufs[3];
	bool used;
	struct wl_callback *frame_cb; long long cb_since;   /* waiting for the compositor to show the last frame (since, ms) */
	cairo_surface_t *from, *to; bool fade_due;          /* a slide show's change: the two pictures at the monitor's size, faded on the CPU */
	bool hidden;                                       /* no frame shown for a while: covered (a fullscreen game) */
};
#define MAXMON 8
struct app {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct zwp_linux_dmabuf_v1 *dmabuf; struct wp_viewporter *viewporter;
	bool gpu;                 /* the running Dream delivers GPU buffers (gframe), not pictures in memory (vframe) */
	struct gframe *gframe;    /* the newest of them */
	bool loaded;              /* its picture or video is in memory (only while a monitor shows it) */
	char ipath[1000]; long long istamp;      /* the file the picture came from */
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
	/* a slide show: slide=<image> lines, interval=<seconds>, shuffle=0|1 */
	char *slides[MAXSLIDES]; bool shown[MAXSLIDES]; int n_slides, cur, interval; bool shuffle;
	char *lines[200]; int n_lines;                       /* the slide= lines themselves: one that ends in / is a folder, read again when it changes */
	bool folder; long long dirs_seen; time_t dirs_at;
	time_t since;             /* when the picture on screen came (the clock on the wall: a night's sleep counts) */
	long long fade0;          /* a fade is under way since (ms), else 0 */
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
/* What the monitors show. Scene 0 is the desktop background (path=, or the slide show); a monitor with a picture of its own
 * (monitor=NAME|mode|path in the settings file) has a scene for it, and monitors with the same one share it. */
static struct mon mons[MAXMON];
static struct app scenes[MAXMON + 1]; static int n_scenes = 1;
static struct { char name[64], path[1000]; int mode; } own[MAXMON]; static int n_own;
#define SHOWS(a, m) ((m)->used && (m)->a == (a))
/* ---- a Dream that never leaves the graphics card: the decoder's frame, scaled there by VA-API (GStreamer's "va" plugin), goes to the
   compositor as it is (linux-dmabuf) and is cropped by it (viewporter). Only when all three are there and the picture covers the
   monitor; anything that fails goes back to the frames in memory below, for good. $WAYHORN_DREAM_NOGPU: never ---- */
struct gframe { struct wl_buffer *wb; GstSample *sample; int w, h; bool busy, current; };
static bool gpu_off;                             /* it failed here */
static bool gpu_proven;                          /* the compositor took one of its buffers */
static uint64_t gpu_mods[64]; static int n_gpu_mods;      /* the layouts the compositor takes for XRGB8888 */
#define FMT_XR24 0x34325258u
static void dm_format(void *d, struct zwp_linux_dmabuf_v1 *b, uint32_t f) { (void)d; (void)b; (void)f; }
static void dm_modifier(void *d, struct zwp_linux_dmabuf_v1 *b, uint32_t f, uint32_t hi, uint32_t lo) {
	(void)d; (void)b; uint64_t m = (uint64_t)hi << 32 | lo;
	if (f == FMT_XR24 && m != 0x00ffffffffffffffULL && n_gpu_mods < 64) gpu_mods[n_gpu_mods++] = m;
}
static const struct zwp_linux_dmabuf_v1_listener dm_listener = { dm_format, dm_modifier };
static void gframe_free(struct gframe *g) { wl_buffer_destroy(g->wb); gst_sample_unref(g->sample); free(g); }
static void gframe_release(void *d, struct wl_buffer *b) { (void)b; struct gframe *g = d; g->busy = false; if (!g->current) gframe_free(g); }
static const struct wl_buffer_listener gframe_listener = { gframe_release };
static void gframe_drop(struct app *a) {
	struct gframe *g = a->gframe; a->gframe = NULL; if (!g) return;
	g->current = false; if (!g->busy) gframe_free(g);         /* else when the compositor gives it back */
}
struct gtry { struct wl_buffer *wb; bool done; };
static void par_created(void *d, struct zwp_linux_buffer_params_v1 *p, struct wl_buffer *b) { (void)p; struct gtry *t = d; t->wb = b; t->done = true; }
static void par_failed(void *d, struct zwp_linux_buffer_params_v1 *p) { (void)p; ((struct gtry *)d)->done = true; }
static const struct zwp_linux_buffer_params_v1_listener par_listener = { par_created, par_failed };
static bool gframe_take(struct app *a, GstSample *sm) {
	GstCaps *c = gst_sample_get_caps(sm); GstBuffer *b = gst_sample_get_buffer(sm); GstVideoInfoDmaDrm di; gst_video_info_dma_drm_init(&di);
	if (!c || !b || !gst_video_info_dma_drm_from_caps(&di, c) || di.drm_fourcc != FMT_XR24) return false;
	GstVideoMeta *vm = gst_buffer_get_video_meta(b); int w = GST_VIDEO_INFO_WIDTH(&di.vinfo), h = GST_VIDEO_INFO_HEIGHT(&di.vinfo);
	if (!vm || vm->n_planes < 1 || vm->n_planes > 4) return false;
	struct zwp_linux_buffer_params_v1 *p = zwp_linux_dmabuf_v1_create_params(a->dmabuf);
	for (unsigned i = 0; i < vm->n_planes; i++) {
		guint idx, len; gsize skip; GstMemory *mem = gst_buffer_find_memory(b, vm->offset[i], 1, &idx, &len, &skip) ? gst_buffer_peek_memory(b, idx) : NULL;
		if (!mem || !gst_is_dmabuf_memory(mem)) { zwp_linux_buffer_params_v1_destroy(p); return false; }
		zwp_linux_buffer_params_v1_add(p, gst_dmabuf_memory_get_fd(mem), i, (uint32_t)(mem->offset + skip), (uint32_t)vm->stride[i], (uint32_t)(di.drm_modifier >> 32), (uint32_t)di.drm_modifier);
	}
	struct wl_buffer *wb;
	if (gpu_proven) wb = zwp_linux_buffer_params_v1_create_immed(p, w, h, FMT_XR24, 0);
	else {                                                    /* the first one: ask, a refusal must not end the program. On a queue of its own */
		struct gtry t = { 0 }; struct wl_event_queue *q = wl_display_create_queue(a->display);
		wl_proxy_set_queue((struct wl_proxy *)p, q);
		zwp_linux_buffer_params_v1_add_listener(p, &par_listener, &t); zwp_linux_buffer_params_v1_create(p, w, h, FMT_XR24, 0);
		while (!t.done && wl_display_roundtrip_queue(a->display, q) >= 0) {}
		wb = t.wb; if (wb) { wl_proxy_set_queue((struct wl_proxy *)wb, NULL); gpu_proven = true; }
		zwp_linux_buffer_params_v1_destroy(p); p = NULL; wl_event_queue_destroy(q);
	}
	if (p) zwp_linux_buffer_params_v1_destroy(p);
	if (!wb) return false;
	gframe_drop(a);
	struct gframe *g = calloc(1, sizeof *g); g->wb = wb; g->sample = gst_sample_ref(sm); g->w = w; g->h = h; g->current = true;
	wl_buffer_add_listener(wb, &gframe_listener, g); a->gframe = g;
	return true;
}
/* the sink says it reads each buffer's own layout: without it VA-API will not give GPU buffers away */
static GstPadProbeReturn gpu_alloc(GstPad *pad, GstPadProbeInfo *i, gpointer d) {
	(void)pad; (void)d; GstQuery *q = GST_PAD_PROBE_INFO_QUERY(i);
	if (GST_QUERY_TYPE(q) != GST_QUERY_ALLOCATION || !(GST_PAD_PROBE_INFO_TYPE(i) & GST_PAD_PROBE_TYPE_PUSH)) return GST_PAD_PROBE_OK;
	if (!gst_query_find_allocation_meta(q, GST_VIDEO_META_API_TYPE, NULL)) gst_query_add_allocation_meta(q, GST_VIDEO_META_API_TYPE, NULL);
	return GST_PAD_PROBE_HANDLED;
}
static bool gpu_usable(struct app *a) { return !gpu_off && a->dmabuf && a->viewporter && n_gpu_mods && (a->mode == 0 || a->mode == 2) && !getenv("WAYHORN_DREAM_NOGPU") && !getenv("WAYHORN_DREAM_SOFTWARE"); }
/* vapostproc and the sink in one bin; NULL when the plugin is missing */
static GstElement *gpu_sink(struct app *a, GstElement *sink) {
	GstElement *pp = gst_element_factory_make("vapostproc", NULL); if (!pp) return NULL;
	GstCaps *caps = gst_caps_new_empty(); GValue l = G_VALUE_INIT; g_value_init(&l, GST_TYPE_LIST);
	for (int i = 0; i < n_gpu_mods; i++) { GValue v = G_VALUE_INIT; g_value_init(&v, G_TYPE_STRING); g_value_take_string(&v, gst_video_dma_drm_fourcc_to_string(FMT_XR24, gpu_mods[i])); gst_value_list_append_and_take_value(&l, &v); }
	GstStructure *st = gst_structure_new("video/x-raw", "format", G_TYPE_STRING, "DMA_DRM", NULL); gst_structure_take_value(st, "drm-format", &l);
	if (a->tw > 0) gst_structure_set(st, "width", G_TYPE_INT, a->tw, "height", G_TYPE_INT, a->th, NULL);
	gst_caps_append_structure_full(caps, st, gst_caps_features_new(GST_CAPS_FEATURE_MEMORY_DMABUF, NULL));
	g_object_set(sink, "caps", caps, NULL); gst_caps_unref(caps);
	GstPad *sp = gst_element_get_static_pad(sink, "sink"); gst_pad_add_probe(sp, GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM, gpu_alloc, NULL, NULL); gst_object_unref(sp);
	GstElement *bin = gst_bin_new("dreamgpu"); gst_bin_add_many(GST_BIN(bin), pp, sink, NULL);
	if (!gst_element_link(pp, sink)) { gst_object_ref(sink); gst_bin_remove(GST_BIN(bin), sink); gst_object_unref(bin); return NULL; }
	sp = gst_element_get_static_pad(pp, "sink"); gst_element_add_pad(bin, gst_ghost_pad_new("sink", sp)); gst_object_unref(sp);
	return bin;
}
static void vframe_drop(struct app *a) {
	gframe_drop(a);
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
	if (a->pipe && !strcmp(a->vpath, path) && a->gpu == gpu_usable(a)) return;
	if (!getenv("WAYHORN_DREAM_SOFTWARE")) dream_prefer_hardware();
	dream_stop(a);
	a->pipe = gst_element_factory_make("playbin", "dream");
	if (a->pipe) g_signal_connect(a->pipe, "element-setup", G_CALLBACK(dream_element_setup), NULL);
	a->sink = gst_element_factory_make("appsink", "dreamvideo");
	if (!a->pipe || !a->sink) { fprintf(stderr, "dreamhorn: GStreamer playbin/appsink missing\n"); dream_stop(a); return; }
	GstElement *gb = gpu_usable(a) ? gpu_sink(a, a->sink) : NULL; a->gpu = gb != NULL; if (!gb && gpu_usable(a)) gpu_off = true;      /* no "va" plugin */
	GstCaps *caps = gst_caps_from_string("video/x-raw,format=BGRx");
	if (a->tw > 0) gst_caps_set_simple(caps, "width", G_TYPE_INT, a->tw, "height", G_TYPE_INT, a->th, NULL);
	if (!gb) g_object_set(a->sink, "caps", caps, NULL);
	g_object_set(a->sink, "sync", TRUE, "max-buffers", 2, "drop", TRUE, "enable-last-sample", FALSE, NULL);
	gst_caps_unref(caps);
	gchar *uri = gst_filename_to_uri(path, NULL);
	g_object_set(a->pipe, "uri", uri, "video-sink", gb ? gb : a->sink, "mute", TRUE, NULL);
	g_free(uri);
	gst_util_set_object_arg(G_OBJECT(a->pipe), "flags", gb ? "video+native-video" : "video");      /* a Dream is silent: decode no audio at all */
	snprintf(a->vpath, sizeof a->vpath, "%s", path);
	dream_apply(a);
}
/* the size the monitors need of the clip: a 4K Dream on a 3440 or 1920 wide monitor is scaled down by the decoder's own
   hardware pass (VA-API's postprocessing) instead of by cairo, frame after frame, on the CPU */
static void dream_target(struct app *a, int *tw, int *th) {
	*tw = *th = 0;
	if (a->sw <= 0 || a->sh <= 0 || a->mode == 4) return;
	double kx = 0, ky = 0;
	for (int i = 0; i < MAXMON; i++) { struct mon *m = &mons[i]; if (!SHOWS(a, m) || m->w <= 0 || m->h <= 0) continue;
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
		bool g = a->gpu; dream_stop(a);
		if (g) { gpu_off = true; fprintf(stderr, "dreamhorn: not on the graphics card alone, trying again through memory\n"); dream_start(a, path); }
		else if (!software_only) {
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
		if (a->gpu) {
			if (gframe_take(a, sm)) { if (!a->tw) { a->sw = a->gframe->w; a->sh = a->gframe->h; } got = true; gst_sample_unref(sm); continue; }
			gst_sample_unref(sm); gpu_off = true; fprintf(stderr, "dreamhorn: the compositor does not take the decoder's frames, trying again through memory\n");
			char path[1000]; snprintf(path, sizeof path, "%s", a->vpath); dream_stop(a); dream_start(a, path); return false;
		}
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

/* ~/.config/wayhorn/wallpaper: path=<image>|none  mode=fill|fit|stretch|tile|center  color=r,g,b  [slide=<image or folder/>... interval=<s> shuffle=0|1] [monitor=NAME|mode|path ...]  (Desktop Background and the themes write it) */
static char cfg_path_buf[600];
static long long cfg_mtime(void) {
	struct stat st;
	return stat(cfg_path_buf, &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
}

/* the slide= lines with the folders' pictures in their place; *stamp: changes when something is put into or taken out of a folder */
static int cmp_name(const void *a, const void *b) { return strverscmp(*(char *const *)a, *(char *const *)b); }
static long long dirs_stamp(char **lines, int n) {
	long long s = 0; struct stat st;
	for (int i = 0; i < n; i++) if (lines[i][strlen(lines[i]) - 1] == '/') s = s * 31 + (stat(lines[i], &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 1);
	return s;
}
static int lines_open(char **lines, int n, char **out) {
	int k = 0;
	for (int i = 0; i < n; i++) {
		if (lines[i][strlen(lines[i]) - 1] != '/') { if (k < MAXSLIDES) out[k++] = strdup(lines[i]); continue; }
		DIR *d = opendir(lines[i]); if (!d) continue;
		int from = k; struct dirent *e;
		while ((e = readdir(d)) && k < MAXSLIDES) {
			size_t l = strlen(e->d_name); if (e->d_name[0] == '.' || l < 5) continue;
			const char *x = strrchr(e->d_name, '.'); if (!x || (strcasecmp(x, ".jpg") && strcasecmp(x, ".jpeg") && strcasecmp(x, ".png"))) continue;
			out[k] = malloc(strlen(lines[i]) + l + 1); if (out[k]) { strcpy(out[k], lines[i]); strcat(out[k], e->d_name); k++; }
		}
		closedir(d); qsort(out + from, k - from, sizeof *out, cmp_name);
	}
	return k;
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

/* ---- the slide show ----
 * ~/.config/wayhorn/slide-state holds the picture on screen and since when, so a logon goes on where it was; the desktop's
 * "Next Desktop Background" touches slide-next. */
static char slide_state_buf[600], slide_next_buf[600];
static long long slide_next_mtime(void) { struct stat st; return stat(slide_next_buf, &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0; }
static void slides_free(struct app *a) { for (int i = 0; i < a->n_slides; i++) free(a->slides[i]); a->n_slides = 0; memset(a->shown, 0, sizeof a->shown); }
static void slide_keep(struct app *a) {
	if (a->interval < 600) return;               /* a quick show is not worth a write to the disk each time */
	FILE *f = fopen(slide_state_buf, "w"); if (!f) return;
	fprintf(f, "%lld\n%s\n", (long long)a->since, a->slides[a->cur]); fclose(f);
}
static int slide_pick(struct app *a) {          /* the next one; shuffled: every picture once before any comes back */
	if (!a->shuffle) return (a->cur + 1) % a->n_slides;
	a->shown[a->cur] = true;
	int left = 0; for (int i = 0; i < a->n_slides; i++) left += !a->shown[i];
	if (!left) { memset(a->shown, 0, sizeof a->shown); a->shown[a->cur] = true; left = a->n_slides - 1; }
	int k = g_random_int_range(0, left);
	for (int i = 0; i < a->n_slides; i++) if (!a->shown[i] && k-- == 0) return i;
	return (a->cur + 1) % a->n_slides;
}
/* load the picture at a->cur, or the first after it that can still be read */
static cairo_surface_t *slide_load(struct app *a) {
	for (int k = 0; k < a->n_slides; k++) {
		cairo_surface_t *s = load_image(a->slides[a->cur]); if (s) return s;
		a->cur = (a->cur + 1) % a->n_slides;
	}
	return NULL;
}
static cairo_surface_t *slide_first(struct app *a) {
	a->cur = a->shuffle ? g_random_int_range(0, a->n_slides) : 0; a->since = time(NULL);
	char l[1100]; FILE *f = fopen(slide_state_buf, "r");
	if (f) {
		long long at = fgets(l, sizeof l, f) ? atoll(l) : 0;
		if (at > 0 && at <= a->since && fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0;
			for (int i = 0; i < a->n_slides; i++) if (!strcmp(a->slides[i], l)) { a->cur = i; if (a->since - at >= a->interval) a->cur = slide_pick(a); else a->since = at; break; } }
		fclose(f);
	}
	cairo_surface_t *s = slide_load(a);
	if (s) slide_keep(a);
	return s;
}
/* returns true when something changed */
static void fade_stop(struct app *a) {
	a->fade0 = 0;
	for (int i = 0; i < MAXMON; i++) { struct mon *m = &mons[i]; if (m->from) cairo_surface_destroy(m->from); if (m->to) cairo_surface_destroy(m->to); m->from = m->to = NULL; m->fade_due = false; }
}
static int mode_of(const char *s) { return !strcmp(s, "fit") ? 1 : !strcmp(s, "stretch") ? 2 : !strcmp(s, "tile") ? 3 : !strcmp(s, "center") ? 4 : 0; }
static void own_line(char *v) {                  /* NAME|mode|path */
	char *m = strchr(v, '|'), *q = m ? strchr(m + 1, '|') : NULL; if (!q || !q[1] || n_own >= MAXMON) return;
	*m = *q = 0; snprintf(own[n_own].name, sizeof own[0].name, "%s", v); snprintf(own[n_own].path, sizeof own[0].path, "%s", q + 1); own[n_own++].mode = mode_of(m + 1);
}
static void lines_keep(struct app *a, char **ln, int n) {
	for (int i = 0; i < a->n_lines; i++) free(a->lines[i]);
	a->folder = false; for (int i = 0; i < n; i++) { a->lines[i] = ln[i]; a->folder |= ln[i][strlen(ln[i]) - 1] == '/'; }
	a->n_lines = n; a->dirs_seen = dirs_stamp(a->lines, n); a->dirs_at = time(NULL);
}
/* a folder of the slide show changed: its pictures again; the one on screen stays, and so does which ones were shown */
static void dirs_again(struct app *a) {
	static char *sl[MAXSLIDES]; int ns = lines_open(a->lines, a->n_lines, sl); static bool was[MAXSLIDES]; memset(was, 0, sizeof was);
	if (ns < 1) return;                          /* emptied, or its disk is away: go on as we were */
	int cur = -1; const char *now = a->n_slides ? a->slides[a->cur] : a->ipath;
	for (int i = 0; i < ns; i++) { if (!strcmp(sl[i], now)) cur = i; for (int k = 0; k < a->n_slides; k++) if (a->shown[k] && !strcmp(sl[i], a->slides[k])) { was[i] = true; break; } }
	slides_free(a); memcpy(a->slides, sl, ns * sizeof *sl); memcpy(a->shown, was, sizeof was); a->n_slides = ns;
	a->cur = cur >= 0 ? cur : 0; if (cur < 0) a->since = 0;       /* the one on screen was taken away: the next comes at once */
}
static bool load_config(struct app *a, const char *forced) {
	char path[1000] = "", line[1100];
	int mode = a->mode, cr_, cg_, cb_;
	char *sl[MAXSLIDES], *ln[200]; int ns = 0, nl = 0, iv = 1800, sh = 0;
	a->bg[0] = 0.05; a->bg[1] = 0.1; a->bg[2] = 0.15;
	FILE *f = fopen(cfg_path_buf, "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			line[strcspn(line, "\r\n")] = 0;
			if (sscanf(line, "color=%d,%d,%d", &cr_, &cg_, &cb_) == 3) { a->bg[0] = cr_ / 255.0; a->bg[1] = cg_ / 255.0; a->bg[2] = cb_ / 255.0; }
			else if (!strncmp(line, "path=", 5)) snprintf(path, sizeof path, "%s", line + 5);
			else if (!strncmp(line, "slide=", 6)) { if (nl < 200 && line[6] && !is_video(line + 6)) ln[nl++] = strdup(line + 6); }
			else if (sscanf(line, "interval=%d", &iv) == 1 || sscanf(line, "shuffle=%d", &sh) == 1) { }
			else if (!strncmp(line, "mode=", 5)) mode = mode_of(line + 5);
		}
		fclose(f);
	}
	fade_stop(a);
	ns = lines_open(ln, nl, sl); lines_keep(a, ln, nl);
	bool same = ns > 1 && ns == a->n_slides && a->image; for (int i = 0; same && i < ns; i++) same = !strcmp(sl[i], a->slides[i]);
	slides_free(a); a->interval = iv < 5 ? 5 : iv; a->shuffle = sh != 0;
	if (ns > 1) {
		for (int i = 0; i < ns; i++) a->slides[i] = sl[i];
		a->n_slides = ns; a->mode = mode;
		if (same) return true;                                       /* only the mode or the interval changed: the picture stays */
		dream_stop(a);
		cairo_surface_t *img = slide_first(a);
		if (img) { if (a->image) cairo_surface_destroy(a->image); a->image = img; return true; }
		slides_free(a);
	} else for (int i = 0; i < ns; i++) free(sl[i]);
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


static void draw(struct app *a, struct mon *m);
static void draw_all(struct app *a);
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
	for (int i = 0; i < MAXMON; i++) { struct mon *m = &mons[i]; if (!SHOWS(a, m) || !m->surface) continue; any = true;
		if (m->frame_cb && !m->hidden && now_ms() - m->cb_since > 300) m->hidden = true;
		if (!m->hidden) all_hidden = false; }
	bool cov = any && all_hidden;
	if (cov != a->covered) { a->covered = cov; dream_apply(a); }
}
static void paint(struct app *a, cairo_t *cr, int w, int h);
static void vp_reset(struct mon *m) {                    /* back to a picture of the monitor's own size */
	if (!m->vp_on) return;
	wp_viewport_set_source(m->vp, wl_fixed_from_int(-1), wl_fixed_from_int(-1), wl_fixed_from_int(-1), wl_fixed_from_int(-1)); wp_viewport_set_destination(m->vp, -1, -1); m->vp_on = false;
}
/* one step of the fade on a monitor; false: no free buffer, try again */
static bool fade_step(struct app *a, struct mon *m, double t) {
	struct buf *buf = buf_get(a, m, m->w, m->h); if (!buf) return false;
	cairo_surface_t *cs = cairo_image_surface_create_for_data(buf->data, CAIRO_FORMAT_RGB24, m->w, m->h, m->w * 4);
	cairo_t *cr = cairo_create(cs);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE); cairo_set_source_surface(cr, t >= 1 ? m->to : m->from, 0, 0); cairo_paint(cr);
	if (t < 1) { cairo_set_operator(cr, CAIRO_OPERATOR_OVER); cairo_set_source_surface(cr, m->to, 0, 0); cairo_paint_with_alpha(cr, t * t * (3 - 2 * t)); }
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	buf->busy = true; vp_reset(m);
	wl_surface_attach(m->surface, buf->wb, 0, 0); wl_surface_damage_buffer(m->surface, 0, 0, m->w, m->h);
	if (t < 1 && !m->frame_cb) { m->frame_cb = wl_surface_frame(m->surface); wl_callback_add_listener(m->frame_cb, &frame_listener, m); m->cb_since = now_ms(); }
	wl_surface_commit(m->surface);
	return true;
}
#define FADE_MS 1200.0
static void fade_tick(struct app *a) {
	static long long last; long long n = now_ms(); double t = (n - a->fade0) / FADE_MS; bool left = false;
	if (t < 1 && n - last < 15) return;                /* 60 a second is plenty, whatever the monitor's rate */
	last = n;
	for (int i = 0; i < MAXMON; i++) { struct mon *m = &mons[i]; if (!m->fade_due) continue;
		if (t < 1) { left = true; if (!m->frame_cb) fade_step(a, m, t); }      /* covered: no steps, only the end */
		else if (fade_step(a, m, 1)) m->fade_due = false; else left = true; }
	if (!left) fade_stop(a);
}
static cairo_surface_t *painted(struct app *a, int w, int h) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h); cairo_t *cr = cairo_create(s); paint(a, cr, w, h); cairo_destroy(cr); return s;
}
static void slide_change(struct app *a) {
	fade_stop(a);
	a->cur = slide_pick(a);
	for (int i = 0; i < MAXMON; i++) { struct mon *m = &mons[i]; if (SHOWS(a, m) && m->surface && m->w > 0 && m->h > 0) m->from = painted(a, m->w, m->h); }
	cairo_surface_t *img = slide_load(a);
	a->since = time(NULL);
	if (!img) { fade_stop(a); return; }                 /* every picture is gone: the last one stays */
	if (a->image) cairo_surface_destroy(a->image);
	a->image = img; slide_keep(a);
	for (int i = 0; i < MAXMON; i++) { struct mon *m = &mons[i]; if (m->from) { m->to = painted(a, m->w, m->h); m->fade_due = true; } }
	a->fade0 = now_ms();
}
static void draw(struct app *a, struct mon *m) {
	int w = m->w, h = m->h; if (!m->used || !m->surface || w <= 0 || h <= 0) return;
	if (a->pipe && m->frame_cb) return;                 /* a video frame waits to be shown (or the monitor is covered): skip this one */
	if (a->pipe && a->gframe && a->viewporter) {         /* straight from the decoder: the compositor crops it to the monitor's shape */
		struct gframe *g = a->gframe; double cw = g->w, ch = g->h;
		if (a->mode != 2) { double k = fmax((double)w / g->w, (double)h / g->h); cw = fmin(g->w, w / k); ch = fmin(g->h, h / k); }
		if (!m->vp) m->vp = wp_viewporter_get_viewport(a->viewporter, m->surface);
		wp_viewport_set_source(m->vp, wl_fixed_from_double((g->w - cw) / 2), wl_fixed_from_double((g->h - ch) / 2), wl_fixed_from_double(cw), wl_fixed_from_double(ch));
		wp_viewport_set_destination(m->vp, w, h); m->vp_on = true;
		g->busy = true;
		wl_surface_attach(m->surface, g->wb, 0, 0); wl_surface_damage_buffer(m->surface, 0, 0, g->w, g->h);
		if (!m->frame_cb) { m->frame_cb = wl_surface_frame(m->surface); wl_callback_add_listener(m->frame_cb, &frame_listener, m); m->cb_since = now_ms(); }
		wl_surface_commit(m->surface);
		return;
	}
	struct buf *buf = buf_get(a, m, w, h);
	if (!buf) return;
	vp_reset(m);
	int stride = w * 4;
	cairo_surface_t *cs = cairo_image_surface_create_for_data(buf->data, CAIRO_FORMAT_RGB24, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	paint(a, cr, w, h);
	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);

	buf->busy = true;
	wl_surface_attach(m->surface, buf->wb, 0, 0);
	wl_surface_damage_buffer(m->surface, 0, 0, w, h);
	if (a->pipe && !m->frame_cb) { m->frame_cb = wl_surface_frame(m->surface); wl_callback_add_listener(m->frame_cb, &frame_listener, m); m->cb_since = now_ms(); }
	wl_surface_commit(m->surface);
}
static void paint(struct app *a, cairo_t *cr, int w, int h) {          /* the picture (or the Dream's frame) on w x h */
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
}
static void draw_all(struct app *a) { for (int i = 0; i < MAXMON; i++) if (SHOWS(a, &mons[i])) draw(a, &mons[i]); }

/* ---- the scenes ---- */
static const char *def_path;                     /* the background when nothing is chosen */
static struct app *scene_new(int k) {
	struct app *a = &scenes[k], *z = &scenes[0]; memset(a, 0, sizeof *a);
	a->display = z->display; a->compositor = z->compositor; a->shm = z->shm; a->layer_shell = z->layer_shell; a->dmabuf = z->dmabuf; a->viewporter = z->viewporter;
	a->paused = z->paused; a->running = true; a->interval = 1800; return a;
}
static void scene_unload(struct app *a) {
	fade_stop(a); dream_stop(a); a->sw = a->sh = a->tw = a->th = 0;
	if (a->image) cairo_surface_destroy(a->image);
	a->image = NULL; a->loaded = false; a->covered = false;
}
static void scene_choose(struct mon *m) {
	const char *n = scenes[0].all ? ui_output_name(m->output) : getenv("WAYHORN_OUTPUT"); struct app *to = &scenes[0];
	for (int i = 0; n && *n && i < n_own; i++) if (!strcmp(own[i].name, n)) for (int k = 1; k < n_scenes; k++) if (scenes[k].mode == own[i].mode && !strcmp(scenes[k].ipath, own[i].path)) to = &scenes[k];
	m->a = to;
}
/* load what a monitor shows and is not in memory, forget what none shows */
static void scenes_sync(void) {
	for (int k = 0; k < n_scenes; k++) {
		struct app *a = &scenes[k]; bool need = false; for (int i = 0; i < MAXMON; i++) need |= SHOWS(a, &mons[i]);
		if (need == a->loaded) continue;
		if (!need) { scene_unload(a); continue; }
		a->loaded = true;
		if (k == 0) { if (!(cfg_mtime() && load_config(a, def_path))) { if (a->image) cairo_surface_destroy(a->image); a->image = load_image(def_path); if (!a->image) fprintf(stderr, "wallpaper: cannot load %s, using a plain background\n", def_path); } }
		else if (is_video(a->ipath)) dream_start(a, a->ipath);
		else if (!(a->image = load_image(a->ipath))) fprintf(stderr, "wallpaper: cannot load %s\n", a->ipath);
	}
}
/* read the settings file: the monitors' own backgrounds. What stays the same keeps running */
static void scenes_read(void) {
	n_own = 0; char l[1200]; FILE *f = fopen(cfg_path_buf, "r"); int r, g, b; double bg[3] = { 0.05, 0.1, 0.15 };
	while (f && fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; if (!strncmp(l, "monitor=", 8)) own_line(l + 8); else if (sscanf(l, "color=%d,%d,%d", &r, &g, &b) == 3) { bg[0] = r / 255.0; bg[1] = g / 255.0; bg[2] = b / 255.0; } }
	if (f) fclose(f);
	bool keep[MAXMON + 1] = { true };
	for (int i = 0; i < n_own; i++) {
		struct stat st; if (stat(own[i].path, &st) != 0 || !S_ISREG(st.st_mode)) { own[i].name[0] = 0; continue; }      /* the file is gone: this monitor follows the others */
		if (is_video(own[i].path) && own[i].mode == 3) own[i].mode = 0;
		long long at = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec; int k, fr = 0;
		for (k = 1; k <= MAXMON; k++) { if (scenes[k].ipath[0] && scenes[k].mode == own[i].mode && scenes[k].istamp == at && !strcmp(scenes[k].ipath, own[i].path)) break; }
		if (k > MAXMON) {                                    /* a new one, in a place nothing uses */
			for (k = 1; k <= MAXMON; k++) if (!scenes[k].ipath[0]) { fr = k; break; }
			if (!fr) for (k = 1; k <= MAXMON; k++) if (!keep[k]) { fr = k; break; }
			if (!fr) { own[i].name[0] = 0; continue; }
			k = fr; scene_unload(&scenes[k]); struct app *a = scene_new(k); snprintf(a->ipath, sizeof a->ipath, "%s", own[i].path); a->istamp = at; a->mode = own[i].mode;
		}
		keep[k] = true; memcpy(scenes[k].bg, bg, sizeof bg);
	}
	n_scenes = 1;
	for (int k = 1; k <= MAXMON; k++) { if (!keep[k] && scenes[k].ipath[0]) { scene_unload(&scenes[k]); scenes[k].ipath[0] = 0; } if (scenes[k].ipath[0]) n_scenes = k + 1; }
	for (int i = 0; i < MAXMON; i++) if (mons[i].used) scene_choose(&mons[i]);
}
static void ls_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial,
		uint32_t w, uint32_t h) {
	struct mon *m = d;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	/* the compositor re-sends configures after any layer change: repainting (and re-uploading) a full-screen
	 * image for an unchanged size is what made the session stutter */
	if (w == m->last_w && h == m->last_h && w) { wl_surface_commit(m->surface); return; }
	m->last_w = w; m->last_h = h;
	scene_choose(m); scenes_sync();                  /* its name is known by now: which background it shows */
	if (m->a->fade0) fade_stop(m->a);                /* a new size in the middle of a fade: straight to the new picture */
	m->w = w; m->h = h;
	if (w && h) draw(m->a, m);
}
static void mon_drop(struct mon *m) {            /* the monitor went away */
	if (!m->used) return;
	for (int i = 0; i < 3; i++) { struct buf *b = &m->bufs[i]; if (!b->wb) continue; if (b->busy) b->dead = true; else { wl_buffer_destroy(b->wb); munmap(b->data, b->size); memset(b, 0, sizeof *b); } }
	if (m->frame_cb) { wl_callback_destroy(m->frame_cb); m->frame_cb = NULL; } m->hidden = false;
	if (m->from) cairo_surface_destroy(m->from); if (m->to) cairo_surface_destroy(m->to); m->from = m->to = NULL; m->fade_due = false;
	if (m->layer_surface) zwlr_layer_surface_v1_destroy(m->layer_surface);
	if (m->vp) wp_viewport_destroy(m->vp); m->vp = NULL; m->vp_on = false;
	if (m->surface) wl_surface_destroy(m->surface);
	m->layer_surface = NULL; m->surface = NULL; m->used = false; m->w = m->h = 0; m->last_w = m->last_h = 0;
}
static void ls_closed(void *d, struct zwlr_layer_surface_v1 *ls) {
	(void)ls;
	struct mon *m = d;
	if (!scenes[0].all) { scenes[0].running = false; return; }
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
	else if (!strcmp(iface, zwp_linux_dmabuf_v1_interface.name) && ver >= 3) { a->dmabuf = wl_registry_bind(r, name, &zwp_linux_dmabuf_v1_interface, 3); zwp_linux_dmabuf_v1_add_listener(a->dmabuf, &dm_listener, a); }
	else if (!strcmp(iface, wp_viewporter_interface.name)) a->viewporter = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
	else if (!strcmp(iface, wl_output_interface.name)) {
		struct wl_output *o = ui_output_bind(r, name, ver);
		if (a->all && o) for (int i = 0; i < MAXMON; i++) if (!mons[i].used && !mons[i].output) {
			mons[i].output = o; mons[i].gname = name;
			if (reg_ready) mon_surface(a, &mons[i]);
			break;
		}
	}
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
		a->layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) {
	(void)r; (void)d;
	for (int i = 0; i < MAXMON; i++) if (mons[i].gname == n && mons[i].output) { mon_drop(&mons[i]); mons[i].output = NULL; mons[i].gname = 0; }
	ui_output_unbind(n);
}
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int main(int argc, char **argv) {
	struct app *const z = &scenes[0]; z->running = true;
	{ const char *o = getenv("WAYHORN_OUTPUT"); z->all = !o || !*o || !strcmp(o, "*"); }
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
	{ const char *home = getenv("HOME"); if (!home) home = "."; snprintf(slide_state_buf, sizeof slide_state_buf, "%s/.config/wayhorn/slide-state", home); snprintf(slide_next_buf, sizeof slide_next_buf, "%s/.config/wayhorn/slide-next", home); }
	long long nseen = slide_next_mtime();
	long long seen = cfg_mtime(), dseen = dream_mtime();
	z->paused = dream_paused();

	z->display = wl_display_connect(NULL);
	if (!z->display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(z->display);
	wl_registry_add_listener(reg, &reg_listener, z);
	wl_display_roundtrip(z->display);
	if (!z->compositor || !z->shm || !z->layer_shell) {
		fprintf(stderr, "compositor lacks wl_compositor/wl_shm/wlr-layer-shell\n");
		return 1;
	}

	wl_display_roundtrip(z->display);                /* the monitors' names, and what buffers the compositor takes: before a Dream starts */
	def_path = path; scenes_read();                  /* each background is loaded when a monitor that shows it gets its size */
	if (z->all) { for (int i = 0; i < MAXMON; i++) if (mons[i].output) mon_surface(z, &mons[i]); }
	else { mons[0].output = ui_output_pick(z->display, false); mon_surface(z, &mons[0]); }   /* $WAYHORN_OUTPUT: that monitor only */
	reg_ready = true;

	while (z->running) {      /* the Wayland fd, and once a second a look at the settings file (Desktop Background) */
		wl_display_flush(z->display);
		if (!wl_loop_prepare(z->display)) break;
		struct pollfd pfd = { wl_display_get_fd(z->display), POLLIN, 0 };
		bool playing = false, video = false; for (int k = 0; k < n_scenes; k++) if (scenes[k].pipe) { video = true; playing |= !scenes[k].paused; }
		if (poll(&pfd, 1, playing ? 12 : z->fade0 ? 8 : 250) > 0 && (pfd.revents & POLLIN)) { if (wl_display_read_events(z->display) < 0) break; }
		else wl_display_cancel_read(z->display);
		if (wl_display_dispatch_pending(z->display) < 0) break;
		scenes_sync();                                   /* a monitor may have gone away */
		long long dm = dream_mtime();
		if (dm != dseen) { dseen = dm; bool pz = dream_paused(); for (int k = 0; k <= MAXMON; k++) { scenes[k].paused = pz; dream_apply(&scenes[k]); } }
		if (video) for (int k = 0; k < n_scenes; k++) { struct app *a = &scenes[k]; if (!a->pipe) continue;
			dream_cover_check(a);
			if (dream_poll(a)) draw_all(a);                  /* one decoded frame, every monitor that shows it */
			dream_fit(a); }
		if (z->fade0) fade_tick(z);
		long long nx = slide_next_mtime(); bool go = nx != nseen; nseen = nx;
		if (z->loaded && z->folder && !z->fade0) { time_t tn = time(NULL); if (tn < z->dirs_at || tn - z->dirs_at >= 5) { z->dirs_at = tn; long long ds = dirs_stamp(z->lines, z->n_lines); if (ds != z->dirs_seen) { z->dirs_seen = ds; dirs_again(z); } } }
		if (z->loaded && z->n_slides > 1 && !z->fade0) { time_t tn = time(NULL); if (tn < z->since) z->since = tn; if (go || tn - z->since >= z->interval) slide_change(z); }
		long long m = cfg_mtime();
		if (m != seen) {
			seen = m;
			struct app *was[MAXMON]; for (int i = 0; i < MAXMON; i++) was[i] = mons[i].a;
			bool had = z->loaded;
			scenes_read(); scenes_sync();
			if (had && z->loaded && load_config(z, path)) draw_all(z);
			for (int i = 0; i < MAXMON; i++) if (mons[i].used && (mons[i].a != z || was[i] != z)) draw(mons[i].a, &mons[i]);
		}
	}
	return 0;
}
