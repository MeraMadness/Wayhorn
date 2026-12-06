/* wmpdisc: disc video playback for Wayhorn Media Player, through libmpv (see wmpdisc.h) */
#define _GNU_SOURCE
#include <mpv/client.h>
#include <mpv/render.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wmpdisc.h"

static mpv_handle *H;
static mpv_render_context *RC;
static cairo_surface_t *frame;
static int fw, fh;
static bool active, ended, paused;
static double pos, dur;
static char title[200];
static int cur_chapter, start_chapter = -1;
static bool restarted;

bool wd_active(void) { return active; }
cairo_surface_t *wd_frame(void) { return frame; }
double wd_pos(void) { return pos; }
double wd_dur(void) { return dur; }
bool wd_paused(void) { return paused; }
bool wd_ended(void) { return ended; }
const char *wd_title(void) { return title; }

void wd_close(void) {
	if (RC) { mpv_render_context_free(RC); RC = NULL; }       /* the render context must go before the player */
	if (H) { mpv_terminate_destroy(H); H = NULL; }
	if (frame) { cairo_surface_destroy(frame); frame = NULL; }
	active = ended = paused = false; pos = dur = 0; fw = fh = 0; title[0] = 0; cur_chapter = 0; start_chapter = -1; restarted = false;
}

static void cmd(const char *a, const char *b, const char *c) {
	if (!H) return;
	const char *args[4] = { a, b, c, NULL };
	if (!c) args[2] = NULL;
	mpv_command_async(H, 0, args);
}

bool wd_open(const char *uri, const char *device, int kind, double volume) {
	wd_close();
	H = mpv_create();
	if (!H) return false;
	mpv_set_option_string(H, "config", "no");
	mpv_set_option_string(H, "terminal", "no");
	mpv_set_option_string(H, "osc", "no");
	mpv_set_option_string(H, "input-default-bindings", "no");
	mpv_set_option_string(H, "input-vo-keyboard", "no");
	mpv_set_option_string(H, "vo", "libmpv");
	mpv_set_option_string(H, "hwdec", "no");
	mpv_set_option_string(H, "audio-client-name", "Wayhorn Media Player");
	{ const char *ao = getenv("WAYHORN_WMP_AO"); if (ao && *ao) mpv_set_option_string(H, "ao", ao); }          /* tests without a sound card: WAYHORN_WMP_AO=null */
	mpv_set_option_string(H, "keep-open", "no");
	mpv_set_option_string(H, "idle", "no");
	mpv_set_option_string(H, "force-window", "no");
	mpv_set_option_string(H, "ytdl", "no");
	mpv_set_option_string(H, "load-scripts", "no");
	mpv_set_option_string(H, "sub-ass", "yes");
	if (device && *device) mpv_set_option_string(H, kind == WD_BLURAY ? "bluray-device" : kind == WD_CD ? "cdda-device" : "dvd-device", device);
	if (mpv_initialize(H) < 0) { mpv_destroy(H); H = NULL; return false; }
	mpv_render_param par[] = { { MPV_RENDER_PARAM_API_TYPE, (void *)MPV_RENDER_API_TYPE_SW }, { 0, NULL } };
	if (mpv_render_context_create(&RC, H, par) < 0) { RC = NULL; mpv_terminate_destroy(H); H = NULL; return false; }
	mpv_observe_property(H, 1, "time-pos", MPV_FORMAT_DOUBLE);
	mpv_observe_property(H, 2, "duration", MPV_FORMAT_DOUBLE);
	mpv_observe_property(H, 3, "pause", MPV_FORMAT_FLAG);
	mpv_observe_property(H, 4, "media-title", MPV_FORMAT_STRING);
	mpv_observe_property(H, 5, "chapter", MPV_FORMAT_INT64);
	double v = (volume < 0 ? 0 : volume > 1 ? 1 : volume) * 100;
	mpv_set_property(H, "volume", MPV_FORMAT_DOUBLE, &v);
	const char *load[] = { "loadfile", uri, NULL };
	if (mpv_command(H, load) < 0) { wd_close(); return false; }
	active = true;
	return true;
}

static bool render_frame(void) {
	int64_t dw = 0, dh = 0;
	mpv_get_property(H, "video-params/dw", MPV_FORMAT_INT64, &dw);
	mpv_get_property(H, "video-params/dh", MPV_FORMAT_INT64, &dh);
	if (dw < 16 || dh < 16 || dw > 4096 || dh > 4096) { dw = 720; dh = 480; }
	if (!frame || fw != dw || fh != dh) {
		if (frame) cairo_surface_destroy(frame);
		frame = cairo_image_surface_create(CAIRO_FORMAT_RGB24, (int)dw, (int)dh);
		fw = (int)dw; fh = (int)dh;
	}
	cairo_surface_flush(frame);
	int sz[2] = { fw, fh };
	size_t stride = (size_t)cairo_image_surface_get_stride(frame);
	mpv_render_param rp[] = {
		{ MPV_RENDER_PARAM_SW_SIZE, sz }, { MPV_RENDER_PARAM_SW_FORMAT, (void *)"bgr0" },
		{ MPV_RENDER_PARAM_SW_STRIDE, &stride }, { MPV_RENDER_PARAM_SW_POINTER, cairo_image_surface_get_data(frame) }, { 0, NULL } };
	int r = mpv_render_context_render(RC, rp);
	cairo_surface_mark_dirty(frame);
	return r >= 0;
}

bool wd_poll(void) {
	if (!H) return false;
	bool redraw = false;
	for (;;) {
		mpv_event *e = mpv_wait_event(H, 0);
		if (e->event_id == MPV_EVENT_NONE) break;
		if (e->event_id == MPV_EVENT_SHUTDOWN) { ended = true; break; }
		if (e->event_id == MPV_EVENT_END_FILE) { ended = true; redraw = true; }
		else if (e->event_id == MPV_EVENT_PLAYBACK_RESTART && !restarted) { restarted = true; if (start_chapter > 0) { int64_t c = start_chapter; mpv_set_property_async(H, 0, "chapter", MPV_FORMAT_INT64, &c); } start_chapter = -1; }
		else if (e->event_id == MPV_EVENT_PROPERTY_CHANGE) {
			mpv_event_property *p = e->data;
			if (!strcmp(p->name, "time-pos")) { if (p->format == MPV_FORMAT_DOUBLE) pos = *(double *)p->data; }
			else if (!strcmp(p->name, "duration")) { dur = p->format == MPV_FORMAT_DOUBLE ? *(double *)p->data : 0; }
			else if (!strcmp(p->name, "pause")) { if (p->format == MPV_FORMAT_FLAG) paused = *(int *)p->data != 0; }
			else if (!strcmp(p->name, "chapter")) { if (p->format == MPV_FORMAT_INT64) cur_chapter = (int)*(int64_t *)p->data; }
			else if (!strcmp(p->name, "media-title")) { if (p->format == MPV_FORMAT_STRING && p->data) snprintf(title, sizeof title, "%s", *(char **)p->data); }
		}
	}
	if (RC && (mpv_render_context_update(RC) & MPV_RENDER_UPDATE_FRAME)) { if (render_frame()) redraw = true; }
	return redraw;
}

void wd_pause(bool p) { if (H) { int f = p; mpv_set_property_async(H, 0, "pause", MPV_FORMAT_FLAG, &f); paused = p; } }
void wd_volume(double v) { if (H) { double x = (v < 0 ? 0 : v > 1 ? 1 : v) * 100; mpv_set_property_async(H, 0, "volume", MPV_FORMAT_DOUBLE, &x); } }
void wd_speed(double s) { if (H) mpv_set_property_async(H, 0, "speed", MPV_FORMAT_DOUBLE, &s); }
void wd_seek(double frac) {
	if (!H || dur <= 0) return;
	char t[40]; snprintf(t, sizeof t, "%.3f", frac * dur);
	cmd("seek", t, "absolute");
}
void wd_chapter(int dir) { if (!H) return; cmd("add", "chapter", dir < 0 ? "-1" : "1"); }
void wd_nav(const char *what) { cmd("discnav", what, NULL); }
void wd_dvd_menu(const char *which) { cmd("discnav", !strcmp(which, "root") ? "menu" : which, NULL); }      /* menu, title-menu, audio-menu, sub-menu, angle-menu, popup, up-menu */
void wd_mouse(double x, double y, bool click) {          /* x, y in picture pixels: mpv wants them as 0..1 of the picture */
	if (!H || fw < 1 || fh < 1) return;
	char a[32], b[32]; snprintf(a, sizeof a, "%.5f", x / fw); snprintf(b, sizeof b, "%.5f", y / fh);
	const char *args[5] = { "discnav", click ? "mouse-click" : "mouse-move", a, b, NULL };
	mpv_command_async(H, 0, args);
}

int wd_tracks(const char *type, struct wd_track *out, int max) {
	if (!H) return 0;
	mpv_node list;
	if (mpv_get_property(H, "track-list", MPV_FORMAT_NODE, &list) < 0) return 0;
	int n = 0;
	if (list.format == MPV_FORMAT_NODE_ARRAY) {
		for (int i = 0; i < list.u.list->num && n < max; i++) {
			mpv_node *t = &list.u.list->values[i];
			if (t->format != MPV_FORMAT_NODE_MAP) continue;
			struct wd_track tr = { 0 }; bool ok = false;
			for (int k = 0; k < t->u.list->num; k++) {
				const char *key = t->u.list->keys[k]; mpv_node *v = &t->u.list->values[k];
				if (!strcmp(key, "type") && v->format == MPV_FORMAT_STRING) ok = !strcmp(v->u.string, type);
				else if (!strcmp(key, "id") && v->format == MPV_FORMAT_INT64) tr.id = (int)v->u.int64;
				else if (!strcmp(key, "selected") && v->format == MPV_FORMAT_FLAG) tr.selected = v->u.flag;
				else if (!strcmp(key, "lang") && v->format == MPV_FORMAT_STRING) snprintf(tr.lang, sizeof tr.lang, "%s", v->u.string);
				else if (!strcmp(key, "title") && v->format == MPV_FORMAT_STRING) snprintf(tr.title, sizeof tr.title, "%s", v->u.string);
				else if (!strcmp(key, "codec") && v->format == MPV_FORMAT_STRING) snprintf(tr.codec, sizeof tr.codec, "%s", v->u.string);
			}
			if (ok) out[n++] = tr;
		}
	}
	mpv_free_node_contents(&list);
	return n;
}

void wd_set_track(const char *type, int id) {
	if (!H) return;
	char v[16]; if (id <= 0) snprintf(v, sizeof v, "no"); else snprintf(v, sizeof v, "%d", id);
	mpv_set_property_string(H, !strcmp(type, "audio") ? "aid" : "sid", v);
}

int wd_cur_chapter(void) { return cur_chapter; }
void wd_start_at(int chapter) { start_chapter = chapter; }
void wd_set_chapter(int n) { if (H) { int64_t c = n; mpv_set_property_async(H, 0, "chapter", MPV_FORMAT_INT64, &c); } }
void wd_seek_abs(double secs) { if (!H) return; char t[40]; snprintf(t, sizeof t, "%.3f", secs); cmd("seek", t, "absolute"); }
int wd_chapters(double *start, int max) {
	if (!H) return 0;
	mpv_node list; int n = 0;
	if (mpv_get_property(H, "chapter-list", MPV_FORMAT_NODE, &list) < 0) return 0;
	if (list.format == MPV_FORMAT_NODE_ARRAY) {
		for (int i = 0; i < list.u.list->num && n < max; i++) {
			mpv_node *c = &list.u.list->values[i]; double t = 0;
			if (c->format != MPV_FORMAT_NODE_MAP) continue;
			for (int k = 0; k < c->u.list->num; k++) if (!strcmp(c->u.list->keys[k], "time") && c->u.list->values[k].format == MPV_FORMAT_DOUBLE) t = c->u.list->values[k].u.double_;
			start[n++] = t;
		}
	}
	mpv_free_node_contents(&list);
	return n;
}
