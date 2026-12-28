/* Wayhorn Media Center: playback. One libmpv player (software rendering into a cairo surface) for music, radio,
 * videos, DVDs and live TV; the queue; the now playing and queue pages and the small cover on the other pages; the
 * full-screen video page with its seek bar or TV info bar; the picture viewer and the slide show. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <glib.h>
#include <linux/cdrom.h>
#include <locale.h>
#include <math.h>
#include <mpv/client.h>
#include <mpv/render.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "mc.h"
#include "mclib.h"

/* ---------- the player ---------- */
static mpv_handle *MPV;
static mpv_render_context *RC;
static cairo_surface_t *frame; static int fw, fh; static bool have_frame;
static double pos, dur; static bool paused, idle = true, eof_flag;
static enum { PM_NONE, PM_MUSIC, PM_RADIO, PM_VIDEO, PM_TV } mode;
static char cur_title[512], cur_sub[512];
static struct mlist queue; static int qpos = -1; static bool shuffle_on, repeat_on;
static void (*tv_chan)(int); static void (*tv_guide)(void);

struct vpic { cairo_surface_t *s; int w, h; };
static struct { pthread_t th; pthread_mutex_t mx; pthread_cond_t cv; bool on, wake, ready; unsigned gen; int w, h; struct vpic made, fresh; } vr = { .mx = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };
static void video_forget(void); static void *video_thread(void *d); static void video_wake(void *d);
static bool player_init(void) {
	if (MPV) return true;
	setlocale(LC_NUMERIC, "C");                                     /* libmpv refuses to start otherwise */
	MPV = mpv_create(); if (!MPV) return false;
	mpv_set_option_string(MPV, "config", "no");
	mpv_set_option_string(MPV, "terminal", "no");
	mpv_set_option_string(MPV, "osc", "no");
	mpv_set_option_string(MPV, "input-default-bindings", "no");
	mpv_set_option_string(MPV, "input-vo-keyboard", "no");
	mpv_set_option_string(MPV, "vo", "libmpv");
	mpv_set_option_string(MPV, "hwdec", "auto-copy-safe");
	mpv_set_option_string(MPV, "sws-scaler", "bilinear"); mpv_set_option_string(MPV, "sws-fast", "yes");   /* mpv's own sw-fast profile */
	mpv_set_option_string(MPV, "audio-client-name", "Wayhorn Media Center");
	{ const char *ao = getenv("WAYHORN_MC_AO"); if (ao && *ao) mpv_set_option_string(MPV, "ao", ao); }   /* tests: WAYHORN_MC_AO=null */
	mpv_set_option_string(MPV, "idle", "yes");
	mpv_set_option_string(MPV, "keep-open", "no");
	mpv_set_option_string(MPV, "ytdl", "no");
	mpv_set_option_string(MPV, "load-scripts", "no");
	mpv_set_option_string(MPV, "audio-display", "no");
	mpv_set_option_string(MPV, "cache", "yes");
	mpv_set_option_string(MPV, "demuxer-max-bytes", "64MiB");
	mpv_set_option_string(MPV, "network-timeout", "15");
	mpv_set_option_string(MPV, "dvd-device", "/dev/sr0");
	if (mpv_initialize(MPV) < 0) { mpv_destroy(MPV); MPV = NULL; return false; }
	mpv_render_param par[] = { { MPV_RENDER_PARAM_API_TYPE, (void *)MPV_RENDER_API_TYPE_SW }, { 0, NULL } };
	if (mpv_render_context_create(&RC, MPV, par) < 0) RC = NULL;
	if (RC) { mpv_render_context_set_update_callback(RC, video_wake, NULL); if (pthread_create(&vr.th, NULL, video_thread, NULL) != 0) { mpv_render_context_free(RC); RC = NULL; } }
	mpv_observe_property(MPV, 6, "video-params/dw", MPV_FORMAT_INT64);
	mpv_observe_property(MPV, 7, "video-params/dh", MPV_FORMAT_INT64);
	mpv_observe_property(MPV, 1, "time-pos", MPV_FORMAT_DOUBLE);
	mpv_observe_property(MPV, 2, "duration", MPV_FORMAT_DOUBLE);
	mpv_observe_property(MPV, 3, "pause", MPV_FORMAT_FLAG);
	mpv_observe_property(MPV, 4, "idle-active", MPV_FORMAT_FLAG);
	mpv_observe_property(MPV, 5, "media-title", MPV_FORMAT_STRING);
	return true;
}
static double load_start;
/* what plays from a Jellyfin server: its id, so that the server hears where it was left (mcjelly.c's hook) */
void (*remote_report)(const char *id, int event, double pos, bool paused);   /* event 0 started, 1 progress, 2 stopped */
static char cur_remote[80]; static double report_t, remote_start;
static void remote_end(double at) {
	if (!cur_remote[0]) return;
	if (at < 0) at = pos > 1 ? pos : remote_start;              /* left before it started: keep where it was, never 0 */
	if (remote_report) remote_report(cur_remote, 2, at, false);
	cur_remote[0] = 0;
}
static void remote_begin(const char *id, double at) {
	snprintf(cur_remote, sizeof cur_remote, "%s", id); report_t = now_s(); remote_start = at;
	if (remote_report) remote_report(cur_remote, 0, at, false);
}
static void player_load(const char *uri) {
	remote_end(-1);
	if (!player_init()) { sound("error_a"); return; }
	char opt[64]; snprintf(opt, sizeof opt, "start=%.1f", load_start);
	const char *cmd[] = { "loadfile", uri, "replace", "-1", load_start > 0 ? opt : "", NULL };
	load_start = 0;
	mpv_command(MPV, cmd);
	int no = 0; mpv_set_property(MPV, "pause", MPV_FORMAT_FLAG, &no);
	pos = dur = 0; idle = false; video_forget(); eof_flag = false;
}
static void player_stop(void) {
	remote_end(-1);
	if (MPV) { const char *cmd[] = { "stop", NULL }; mpv_command(MPV, cmd); }
	mode = PM_NONE; qpos = -1; idle = true; video_forget();
}
bool play_active(void) { return (mode == PM_MUSIC || mode == PM_RADIO) && !idle; }
const char *now_playing_title(void) { return cur_title; }

static void queue_play(int i) {
	if (i < 0 || i >= queue.n) { player_stop(); return; }
	qpos = i; mode = PM_MUSIC;
	struct mitem *s = queue.v[i];
	snprintf(cur_title, sizeof cur_title, "%s", s->title); snprintf(cur_sub, sizeof cur_sub, "%s", s->artist);
	player_load(s->path);
	if (s->id && s->kind == MK_SONG) remote_begin(s->id, 0);
	lib_thumb(s);
}
static void queue_next(int d) {
	if (mode != PM_MUSIC || !queue.n) return;
	int n = qpos + d;
	if (shuffle_on && d > 0 && queue.n > 1) { n = qpos; while (n == qpos) n = g_random_int_range(0, queue.n); }
	if (n >= queue.n) { if (repeat_on) n = 0; else { player_stop(); return; } }
	if (n < 0) n = 0;
	queue_play(n);
}
void play_songs(struct mitem **v, int n, int start, bool add) {
	if (!n) return;
	if (!add || mode != PM_MUSIC) { mlist_free(&queue); for (int i = 0; i < n; i++) mlist_add(&queue, v[i]); queue_play(start); return; }
	for (int i = 0; i < n; i++) mlist_add(&queue, v[i]);
}
void play_stream_audio(const char *url, const char *title, const char *sub) {
	mode = PM_RADIO; qpos = -1;
	snprintf(cur_title, sizeof cur_title, "%s", title ? title : ""); snprintf(cur_sub, sizeof cur_sub, "%s", sub ? sub : "");
	player_load(url);
}

/* the transport toolbar, the media keys */
bool transport_enabled(int c) {
	if (c == -1) return !idle && !paused && mode != PM_NONE;       /* the play button shows "pause" */
	if (mode == PM_NONE || idle) return c == T_PLAYPAUSE && queue.n > 0 && qpos < 0 ? true : false;
	switch (c) {
	case T_CHUP: case T_CHDN: case T_REC: return mode == PM_TV;
	case T_PREV: case T_NEXT: return mode == PM_MUSIC || mode == PM_TV;
	case T_REW: case T_FF: return mode == PM_MUSIC || mode == PM_VIDEO;
	default: return true;
	}
}
void transport(int c) {
	if (!MPV && c != T_PLAYPAUSE) return;
	double now = now_s(); (void)now;
	switch (c) {
	case T_PLAYPAUSE:
		if ((idle || mode == PM_NONE) && queue.n) { queue_play(qpos >= 0 ? qpos : 0); return; }
		if (MPV) { int p = !paused; mpv_set_property(MPV, "pause", MPV_FORMAT_FLAG, &p); }
		break;
	case T_STOP: player_stop(); if (page_top() && page_top()->media) page_pop(); break;
	case T_NEXT: if (mode == PM_TV && tv_chan) tv_chan(1); else queue_next(1); break;
	case T_PREV: if (mode == PM_TV && tv_chan) tv_chan(-1); else if (pos > 4 && mode == PM_MUSIC) { double z = 0; mpv_set_property(MPV, "time-pos", MPV_FORMAT_DOUBLE, &z); } else queue_next(-1); break;
	case T_REW: { const char *cmd[] = { "seek", "-7", "relative", NULL }; mpv_command(MPV, cmd); break; }   /* Media Center's skip back */
	case T_FF: { const char *cmd[] = { "seek", "30", "relative", NULL }; mpv_command(MPV, cmd); break; }   /* and skip forward */
	case T_CHUP: if (tv_chan) tv_chan(1); break;
	case T_CHDN: if (tv_chan) tv_chan(-1); break;
	case T_REC: { extern void tv_record_toggle(void); tv_record_toggle(); break; }
	}
	request_redraw();
}

bool video_fresh;                             /* a picture of the film not drawn yet */
/* The film's pictures are converted by a thread of their own: it is the heaviest work here (and mpv makes it wait for the picture's
 * moment), so the menus and the controls stay quick meanwhile. Three pictures: the one shown, the newest one ready, the one being made.
 * That thread calls nothing of mpv but its render functions; the sizes come from the main one (mpv's rule, else both could wait for ever). */
static void video_wake(void *d) { (void)d; pthread_mutex_lock(&vr.mx); vr.wake = true; pthread_cond_signal(&vr.cv); pthread_mutex_unlock(&vr.mx); }
static void *video_thread(void *d) {
	(void)d; bool due = false;
	for (;;) {
		pthread_mutex_lock(&vr.mx);
		while (!vr.wake) pthread_cond_wait(&vr.cv, &vr.mx);
		vr.wake = false; int w = vr.w, h = vr.h; unsigned gen = vr.gen; pthread_mutex_unlock(&vr.mx);
		if (mpv_render_context_update(RC) & MPV_RENDER_UPDATE_FRAME) due = true;
		if (!due || w < 16 || h < 16) continue;               /* the size comes a moment after the first picture */
		struct vpic *m = &vr.made;
		if (!m->s || m->w != w || m->h != h) { if (m->s) cairo_surface_destroy(m->s); m->s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h); m->w = w; m->h = h; }
		if (cairo_surface_status(m->s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(m->s); m->s = NULL; continue; }
		cairo_surface_flush(m->s);
		int sz[2] = { w, h }; size_t stride = (size_t)cairo_image_surface_get_stride(m->s);
		mpv_render_param rp[] = { { MPV_RENDER_PARAM_SW_SIZE, sz }, { MPV_RENDER_PARAM_SW_FORMAT, (void *)"bgr0" }, { MPV_RENDER_PARAM_SW_STRIDE, &stride }, { MPV_RENDER_PARAM_SW_POINTER, cairo_image_surface_get_data(m->s) }, { 0, NULL } };
		int ok = mpv_render_context_render(RC, rp); cairo_surface_mark_dirty(m->s); due = false;
		if (ok < 0) continue;
		pthread_mutex_lock(&vr.mx);
		if (gen == vr.gen) { struct vpic t = vr.fresh; vr.fresh = vr.made; vr.made = t; vr.ready = true; }
		pthread_mutex_unlock(&vr.mx);
	}
	return NULL;
}
static int64_t vid_w, vid_h;                  /* the film's own size, as mpv tells it */
static void video_size(void) {                /* no larger than it is shown: a 4K film on a smaller screen is made at the screen's size */
	int w = 0, h = 0;
	if (vid_w >= 16 && vid_h >= 16 && vid_w <= 8192 && vid_h <= 8192) {
		double sc = fmin(1, fmin((double)W / vid_w, (double)H / vid_h)); w = (int)lround(vid_w * sc); h = (int)lround(vid_h * sc);
	}
	pthread_mutex_lock(&vr.mx);
	if (w != vr.w || h != vr.h) { vr.w = w; vr.h = h; vr.wake = true; pthread_cond_signal(&vr.cv); }
	pthread_mutex_unlock(&vr.mx);
}
static void video_take(void) {                /* the newest picture, if there is one */
	pthread_mutex_lock(&vr.mx);
	if (vr.ready) { struct vpic t = { frame, fw, fh }; frame = vr.fresh.s; fw = vr.fresh.w; fh = vr.fresh.h; vr.fresh = t; vr.ready = false; have_frame = video_fresh = true; }
	pthread_mutex_unlock(&vr.mx);
}
static void video_forget(void) { pthread_mutex_lock(&vr.mx); vr.gen++; vr.ready = false; pthread_mutex_unlock(&vr.mx); have_frame = false; }
bool video_running(void) { return !idle && !paused && (mode == PM_VIDEO || mode == PM_TV); }
static double err_t0 = -10; static char err_text[200];
void play_tick(double now) {
	(void)now;
	if (!MPV) return;
	for (;;) {
		mpv_event *e = mpv_wait_event(MPV, 0);
		if (e->event_id == MPV_EVENT_NONE) break;
		if (e->event_id == MPV_EVENT_END_FILE) {
			mpv_event_end_file *ef = e->data;
			if (ef->reason == MPV_END_FILE_REASON_EOF) { if (mode == PM_MUSIC) { remote_end(dur > 0 ? dur : pos); queue_next(1); } else { remote_end(dur > 0 ? dur : pos); eof_flag = true; } }
			else if (ef->reason == MPV_END_FILE_REASON_ERROR) {
				eof_flag = true; err_t0 = now_s();
				snprintf(err_text, sizeof err_text, "%s", mode == PM_TV || mode == PM_RADIO ? "This channel cannot be played right now." : "This file cannot be played.");
				if (mode == PM_MUSIC) queue_next(1);
			}
		} else if (e->event_id == MPV_EVENT_PROPERTY_CHANGE) {
			mpv_event_property *p = e->data;
			if (!strcmp(p->name, "time-pos")) pos = p->format == MPV_FORMAT_DOUBLE ? *(double *)p->data : 0;
			else if (!strcmp(p->name, "video-params/dw")) vid_w = p->format == MPV_FORMAT_INT64 ? *(int64_t *)p->data : 0;
			else if (!strcmp(p->name, "video-params/dh")) vid_h = p->format == MPV_FORMAT_INT64 ? *(int64_t *)p->data : 0;
			else if (!strcmp(p->name, "duration")) dur = p->format == MPV_FORMAT_DOUBLE ? *(double *)p->data : 0;
			else if (!strcmp(p->name, "pause")) { if (p->format == MPV_FORMAT_FLAG) paused = *(int *)p->data; }
			else if (!strcmp(p->name, "idle-active")) { if (p->format == MPV_FORMAT_FLAG) idle = *(int *)p->data; }
			else if (!strcmp(p->name, "media-title") && mode == PM_RADIO && p->format == MPV_FORMAT_STRING && p->data) {
				const char *t = *(char **)p->data; char *icy = NULL; mpv_get_property(MPV, "metadata/by-key/icy-title", MPV_FORMAT_STRING, &icy);
				if (icy && *icy) snprintf(cur_sub, sizeof cur_sub, "%s", icy); else if (t && strncmp(t, "http", 4)) snprintf(cur_sub, sizeof cur_sub, "%s", t);
				if (icy) mpv_free(icy);
			}
		}
	}
	if (RC) { video_size(); video_take(); }
	if (cur_remote[0] && !idle && pos > 1 && now_s() - report_t > 10) { report_t = now_s(); if (remote_report) remote_report(cur_remote, 1, pos, paused); }   /* every 10 s */
	extern bool tv_recording(void); tv_recording();                /* notices a recording that has ended */
}
void play_init(void) { }

/* ---------- now playing: the inset on the other pages ---------- */
void draw_now_playing_inset(cairo_t *cr, double now) {
	(void)now;
	if (!play_active()) return;
	struct page *tp = page_top(); if (tp && (!strcmp(tp->title, "now playing") || tp->overlay)) return;
	cairo_surface_t *t = qpos >= 0 && qpos < queue.n ? lib_thumb(queue.v[qpos]) : NULL;
	double x = 55, y = 620, s = 98;                               /* measured on the VM */
	if (t) draw_img_fit(cr, t, x, y, s, s, 1, true); else draw_img(cr, img(mode == PM_RADIO ? "StartMenu.QuickLink.Radio.Focus" : "Browse.Audio.NoImage"), x, y, s, s, 1);
	if (!paused) { cairo_surface_t *pl = img("Audio.Icon.NowPlaying"); draw_img(cr, pl, x + s - iw(pl) / 2.0, y + s / 2 - ih(pl) / 4.0, iw(pl) / 2.0, ih(pl) / 2.0, 1); }
	add_hit(x, y, s, s, HIT_PAGE + 990);
}

/* ---------- the now playing page ---------- */
struct np { int focus; };
static const char *np_actions[] = { "View Queue", "Visualize", "Play Slide Show", "Shuffle", "Repeat" };
static void np_draw(cairo_t *cr, struct page *p, double now) {
	struct np *n = p->d;
	(void)now;
	cairo_surface_t *bg = img("Audio.NowPlaying.Background"); draw_img(cr, bg, 0, 0, DW, 768, 1);
	draw_corner_title(cr, "now playing", 1);
	char sh[32], rp[32]; snprintf(sh, sizeof sh, "Shuffle%s", shuffle_on ? " (on)" : ""); snprintf(rp, sizeof rp, "Repeat%s", repeat_on ? " (on)" : "");
	const char *acts[5] = { np_actions[0], np_actions[1], np_actions[2], sh, rp };
	int na = mode == PM_RADIO ? 2 : 5;
	draw_button_list(cr, acts, na, n->focus, true, 52, 207, 268, 54, HIT_PAGE + 800, 1);
	if (mode == PM_NONE || idle) { draw_text_w(cr, F_REG, 24, "Nothing is playing.", 423, 300, 600, 0, offwhite, 1); return; }
	struct mitem *s = qpos >= 0 && qpos < queue.n ? queue.v[qpos] : NULL;
	cairo_surface_t *t = s ? lib_thumb(s) : NULL;
	if (t) { draw_shadow(cr, 423 - 8, 103 - 8, 374 + 16, 371 + 16, 0.8); draw_img_fit(cr, t, 423, 103, 374, 371, 1, true); }
	else draw_img(cr, img(mode == PM_RADIO ? "StartMenu.QuickLink.Radio.Focus" : "Audio.NoCover"), 423, 103, 374, 371, 1);
	if (!paused) { cairo_surface_t *pl = img("Audio.Icon.NowPlaying"); draw_img(cr, pl, 797 - iw(pl) / 2.0, 423 - ih(pl) / 2.0, iw(pl), ih(pl), 1); }
	double y = 495;
	if (s && s->track) { char tn[16]; snprintf(tn, sizeof tn, "%02d", s->track); draw_text_w(cr, F_SEMI, 24, tn, 423, y, 0, 0, offwhite, 1); y += 37; }
	y += draw_text_box(cr, F_SEMI, 24, cur_title, 423, y, DW - 480, 2, offwhite, 1);
	if (cur_sub[0]) { draw_text_w(cr, F_REG, 24, cur_sub, 423, y + 4, DW - 480, 0, lightblue, 1); y += 37; }
	if (s && s->album[0]) { draw_text_w(cr, F_REG, 24, s->album, 423, y + 4, DW - 480, 0, lightblue, 1); y += 37; }
	if (dur > 0) { char l[32], t2[48]; lib_fmt_length((int)dur, l, sizeof l); snprintf(t2, sizeof t2, "Track Time   %s", l); draw_text_w(cr, F_REG, 18, t2, 423, y + 12, 0, 0, lightblue, 1); }
	char el[32]; lib_fmt_length((int)pos, el, sizeof el);
	draw_text_w(cr, F_LIGHT, 100, el, DW - 40, 600, 0, 2, mediumblue, 0.3);   /* the elapsed time, large and faint at the bottom right (VM) */
}
static void np_run(struct np *n) {
	sound("select_a");
	switch (n->focus) {
	case 0: open_queue(); break;
	case 1: open_visualizer(); break;
	case 2: { struct mlist pics = { 0 }; for (int k = 0; k < lib_pictures.n; k++) if (lib_pictures.v[k]->kind == MK_PICTURE) mlist_add(&pics, lib_pictures.v[k]); if (pics.n) play_pictures(pics.v, pics.n, g_random_int_range(0, pics.n), true); else sound("error_a"); mlist_free(&pics); break; }
	case 3: shuffle_on = !shuffle_on; break;
	case 4: repeat_on = !repeat_on; break;
	}
}
static bool np_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct np *n = p->d; if (!down) return false; int na = mode == PM_RADIO ? 2 : 5;
	if (sym == XKB_KEY_Up && n->focus > 0) { n->focus--; sound("focus_a"); return true; }
	if (sym == XKB_KEY_Down && n->focus < na - 1) { n->focus++; sound("focus_a"); return true; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { np_run(n); return true; }
	if (sym == XKB_KEY_space) { transport(T_PLAYPAUSE); return true; }
	return false;
}
static void np_motion(struct page *p, int hit, double x, double y, double now) { (void)x; (void)y; (void)now; struct np *n = p->d; if (hit >= HIT_PAGE + 800 && hit < HIT_PAGE + 805) n->focus = hit - HIT_PAGE - 800; }
static bool np_click(struct page *p, int hit, double x, double y, double now) { np_motion(p, hit, x, y, now); if (hit >= HIT_PAGE + 800 && hit < HIT_PAGE + 805) { np_run(p->d); return true; } return false; }
static void np_free(struct page *p) { free(p->d); }
static const struct page_ops np_ops = { .draw = np_draw, .key = np_key, .motion = np_motion, .click = np_click, .free = np_free };
void open_now_playing(void) {
	struct page *tp = page_top(); if (tp && !strcmp(tp->title, "now playing")) return;
	page_push(page_new(&np_ops, calloc(1, sizeof(struct np)), "now playing"));
}

/* ---------- the queue (and its editing: move up, down, remove) ---------- */
struct qp { int focus, area, sfocus, scroll, edit_btn; bool editing; };
static void qp_draw(cairo_t *cr, struct page *p, double now) {
	(void)now; struct qp *q = p->d;
	draw_corner_title(cr, q->editing ? "edit queue" : "queue", 1);
	const char *acts[] = { "Edit Queue", "Clear Queue", "Shuffle", "Repeat" }, *done[] = { "Done" };
	if (q->editing) draw_button_list(cr, done, 1, 0, q->area == 0, 52, 186, 268, 54, HIT_PAGE + 800, 1);
	else draw_button_list(cr, acts, 4, q->focus, q->area == 0, 52, 186, 268, 54, HIT_PAGE + 800, 1);
	if (q->sfocus < q->scroll) q->scroll = q->sfocus; if (q->sfocus >= q->scroll + 9) q->scroll = q->sfocus - 8;
	for (int i = q->scroll; i < queue.n && i < q->scroll + 9; i++) {
		double y = 186 + (i - q->scroll) * 50; bool f = q->area == 1 && q->sfocus == i;
		struct mitem *s = queue.v[i];
		double tw = q->editing ? 300 : 420;
		if (f && !q->editing) draw_btn(cr, 1, 365, y - 22, 560, 44, 1);
		draw_text_w(cr, f ? F_SEMI : F_REG, 21, s->title, 375, y - 14, tw, 0, i == qpos ? offwhite : lightblue, 1);
		char l[32]; lib_fmt_length(s->length, l, sizeof l); draw_text_w(cr, F_REG, 18, l, q->editing ? 790 : 900, y - 12, 0, 2, lightblue, 1);
		if (i == qpos && !q->editing) { cairo_surface_t *bar = img("Audio.TrackPlaying.Bar"); draw_img(cr, bar, 910, y - 14, 9, 30, 1); }
		if (q->editing) {
			static const char *glyph[3] = { "\u2227", "\u2228", "\u2715" };
			for (int b = 0; b < 3; b++) {
				double bx = 810 + b * 52; bool bf = f && q->edit_btn == b;
				draw_btn(cr, bf ? 1 : 0, bx, y - 19, 38, 38, 1);
				draw_text_w(cr, F_SEMI, 18, glyph[b], bx + 19, y - 13, 0, 1, offwhite, 1);
				add_hit(bx, y - 19, 38, 38, HIT_PAGE + 2000 + i * 4 + b);
			}
		} else add_hit(365, y - 24, 560, 48, HIT_PAGE + i);
	}
	char c[48]; snprintf(c, sizeof c, "%d of %d", queue.n ? (q->area == 1 ? q->sfocus + 1 : qpos + 1) : 0, queue.n); draw_text_w(cr, F_REG, 21, c, 880, 643, 0, 2, lightblue, 0.8);
}
static void qp_edit(struct qp *q, int i, int b) {
	if (i < 0 || i >= queue.n) return;
	if (b == 2) {
		memmove(queue.v + i, queue.v + i + 1, (queue.n - i - 1) * sizeof *queue.v); queue.n--;
		if (i == qpos) { if (queue.n) queue_play(i < queue.n ? i : 0); else player_stop(); } else if (i < qpos) qpos--;
		if (q->sfocus >= queue.n) q->sfocus = queue.n - 1;
		if (!queue.n) { q->area = 0; q->sfocus = 0; }
	} else {
		int j = b == 0 ? i - 1 : i + 1; if (j < 0 || j >= queue.n) return;
		struct mitem *t = queue.v[i]; queue.v[i] = queue.v[j]; queue.v[j] = t;
		if (qpos == i) qpos = j; else if (qpos == j) qpos = i;
		q->sfocus = j;
	}
	sound("select_a");
}
static void qp_run(struct qp *q) {
	if (q->area == 1) { if (q->editing) qp_edit(q, q->sfocus, q->edit_btn); else { sound("select_a"); queue_play(q->sfocus); } return; }
	sound("select_a");
	if (q->editing) { q->editing = false; return; }
	switch (q->focus) {
	case 0: q->editing = true; q->area = queue.n ? 1 : 0; q->sfocus = qpos > 0 ? qpos : 0; q->edit_btn = 0; break;
	case 1: mlist_free(&queue); player_stop(); break;
	case 2: shuffle_on = !shuffle_on; break;
	case 3: repeat_on = !repeat_on; break;
	}
}
static bool qp_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct qp *q = p->d; if (!down) return false;
	if ((sym == XKB_KEY_Escape || sym == XKB_KEY_BackSpace) && q->editing) { q->editing = false; q->area = 0; sound("select_a"); return true; }
	int *f = q->area == 0 ? &q->focus : &q->sfocus; int n = q->area == 0 ? (q->editing ? 1 : 4) : queue.n;
	switch (sym) {
	case XKB_KEY_Up: if (*f > 0) { (*f)--; sound("focus_a"); } return true;
	case XKB_KEY_Down: if (*f < n - 1) { (*f)++; sound("focus_a"); } return true;
	case XKB_KEY_Right: if (q->area == 0 && queue.n) { q->area = 1; if (q->sfocus >= queue.n) q->sfocus = 0; sound("focus_a"); } else if (q->editing && q->edit_btn < 2) { q->edit_btn++; sound("focus_a"); } return true;
	case XKB_KEY_Left: if (q->editing && q->area == 1 && q->edit_btn > 0) { q->edit_btn--; sound("focus_a"); } else if (q->area == 1) { q->area = 0; sound("focus_a"); } return true;
	case XKB_KEY_Delete: if (q->area == 1) qp_edit(q, q->sfocus, 2); return true;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: qp_run(q); return true;
	default: return false;
	}
}
static void qp_motion(struct page *p, int hit, double x, double y, double now) {
	(void)x; (void)y; (void)now; struct qp *q = p->d;
	if (hit >= HIT_PAGE + 2000) { int v = hit - HIT_PAGE - 2000; q->area = 1; q->sfocus = v / 4; q->edit_btn = v % 4; }
	else if (hit >= HIT_PAGE + 800) { q->area = 0; q->focus = hit - HIT_PAGE - 800; }
	else if (hit >= HIT_PAGE) { q->area = 1; q->sfocus = hit - HIT_PAGE; }
}
static bool qp_click(struct page *p, int hit, double x, double y, double now) { qp_motion(p, hit, x, y, now); if (hit >= HIT_PAGE && hit < HIT_PAGE + 990) { qp_run(p->d); return true; } if (hit >= HIT_PAGE + 2000) { qp_run(p->d); return true; } return false; }
static void qp_free(struct page *p) { free(p->d); }
static const struct page_ops qp_ops = { .draw = qp_draw, .key = qp_key, .motion = qp_motion, .click = qp_click, .free = qp_free };
void open_queue(void) { page_push(page_new(&qp_ops, calloc(1, sizeof(struct qp)), "queue")); }

/* ---------- the video page: the frame, the seek bar (video) or the info bar (TV) on activity ---------- */
struct vp { double activity; bool tv; char title[512], sub[512]; double opened; char num[4]; double num_t; };
static void fmt_clock(double s, char *b, size_t n) { int t = (int)s; if (t >= 3600) snprintf(b, n, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60); else snprintf(b, n, "%d:%02d", t / 60, t % 60); }
static void vp_draw_body(cairo_t *cr, struct page *p, double now) {
	struct vp *v = p->d;
	if (v->num[0] && (now - v->num_t > 1.5 || strlen(v->num) >= 3)) {   /* the digits typed: tune when they stop */
		int n = atoi(v->num); v->num[0] = 0;
		if (!tv_tune_number(n)) sound("error_a");
	}
	if (have_frame && frame) {
		cairo_save(cr); cairo_identity_matrix(cr);
		double sc = fmin((double)W / fw, (double)H / fh), dw = fw * sc, dh = fh * sc;
		if (paint_parallel(cr, frame, (W - dw) / 2, (H - dh) / 2, sc, sc, CAIRO_FILTER_BILINEAR)) cairo_new_path(cr);   /* scaled by bands in threads */
		else {
		cairo_translate(cr, (W - dw) / 2, (H - dh) / 2); cairo_scale(cr, sc, sc);
		cairo_set_source_surface(cr, frame, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR); cairo_paint(cr);
		}
		cairo_restore(cr);
	} else if (now - v->opened > 0.6 && !eof_flag) {
		cairo_surface_t *w = img(v->tv ? "Video.Tuning.Spinner" : "WaitCursor"); (void)w;
		draw_text_w(cr, F_REG, 24, v->tv ? "Tuning..." : "Loading...", DW / 2, 360, 0, 1, offwhite, 0.8);
	}
	if (eof_flag && now - err_t0 < 6 && err_t0 > v->opened) draw_text_w(cr, F_SEMI, 22, err_text, DW / 2, 360, 0, 1, offwhite, 1);
	double a = now - v->activity < 4 ? 1 : 1 - clamp01((now - v->activity - 4) / 0.4);
	if (chrome_alpha(now) > a) a = chrome_alpha(now);
	if (paused && !v->tv) a = 1;
	if (a <= 0.01) return;
	if (v->tv) {
		/* the TV info bar: the channel, its name and the group, at the bottom left (InfoBar.Background) */
		cairo_surface_t *ib = img("TV.InfoBar.BackgroundLong");
		double x = 48, y = 768 - 60 - ih(ib);
		draw_img(cr, ib, x, y, iw(ib), ih(ib), a * 0.95);
		char pt[300], pm[400]; double pr = 0;
		extern bool tv_recording(void); extern const char *tv_recording_title(void);
		bool rec = tv_recording(); (void)tv_recording_title;
		if (rec) {                                                /* a recording: the red mark and "Recording" at the bar's top right */
			double rx = x + iw(ib) - 150, ry = y + 22;
			cairo_set_source_rgba(cr, 0.85, 0.1, 0.1, a); cairo_arc(cr, rx, ry, 7, 0, 2 * M_PI); cairo_fill(cr);
			draw_text_w(cr, F_SEMI, 17, "Recording", rx + 14, ry - 11, 120, 0, offwhite, a);
		}
		if (!strcmp(p->title, "live tv") && tv_now(pt, sizeof pt, pm, sizeof pm, &pr)) {   /* the channel and what is on */
			double cw = draw_text_w(cr, F_SEMI, 24, v->title, x + 24, y + 12, iw(ib) / 2.0, 0, offwhite, a);
			draw_text_w(cr, F_REG, 22, pt, x + 24 + cw + 24, y + 14, iw(ib) - cw - (rec ? 250 : 96), 0, offwhite, a);
			draw_text_w(cr, F_REG, 17, pm, x + 24, y + 50, iw(ib) - 200, 0, lightblue, a);
			double bx = x + iw(ib) - 160, by = y + 58;
			cairo_set_source_rgba(cr, 1, 1, 1, 0.25 * a); cairo_rectangle(cr, bx, by, 130, 5); cairo_fill(cr);
			cairo_set_source_rgba(cr, C_LIGHTBLUE, a); cairo_rectangle(cr, bx, by, 130 * pr, 5); cairo_fill(cr);
			return;
		}
		draw_text_w(cr, F_SEMI, 24, v->title, x + 24, y + 14, iw(ib) - 48, 0, offwhite, a);
		draw_text_w(cr, F_REG, 18, v->sub, x + 24, y + 48, iw(ib) - 48, 0, lightblue, a);
		return;
	}
	/* the seek bar: the title above, the elapsed and total times, the progress (SeekBar.*) */
	cairo_surface_t *bg = img("SeekBar.Background");
	double bw = fmin(iw(bg), DW - 120), x = (DW - bw) / 2, y = 768 - 52 - ih(bg);
	draw_text_w(cr, F_SEMI, 22, v->title, x + 18, y - 40, bw - 36, 0, offwhite, a);
	draw_img(cr, bg, x, y, bw, ih(bg), a * 0.95);
	char t1[32], t2[32]; fmt_clock(pos, t1, sizeof t1); fmt_clock(dur, t2, sizeof t2);
	double tx = x + 20; tx += draw_text_w(cr, F_REG, 16, t1, tx, y + 12, 0, 0, offwhite, a) + 14;
	double t2w = 0; { int w, h; text_size(cr, F_REG, 16, t2, &w, &h); t2w = w; }
	draw_text_w(cr, F_REG, 16, t2, x + bw - 20, y + 12, 0, 2, offwhite, a);
	double px0 = tx, px1 = x + bw - 34 - t2w; cairo_surface_t *tr = img("SeekBar.Progress.Background"), *past = img("SeekBar.Past");
	draw_img(cr, tr, px0, y + 12, px1 - px0, 20, a);
	double f = dur > 0 ? clamp01(pos / dur) : 0; if (f > 0) draw_img(cr, past, px0, y + 12, (px1 - px0) * f, 20, a);
	cairo_surface_t *g = img(paused ? "SeekBar.TC.Pause" : "SeekBar.TC.Play"); draw_img(cr, g, px0 + (px1 - px0) * f - iw(g) / 2.0, y - ih(g) + 10, iw(g), ih(g), a);
	add_hit(px0, y + 6, px1 - px0, 32, HIT_PAGE + 700);
}
static void vp_draw_num(cairo_t *cr, struct vp *v) {           /* the channel number being typed, top right */
	if (!v->num[0]) return;
	char b[8]; snprintf(b, sizeof b, "%s-", v->num); b[strlen(v->num) < 3 ? strlen(b) : strlen(v->num)] = 0;
	cairo_set_source_rgba(cr, 0, 0, 0, 0.55); cairo_rectangle(cr, DW - 220, 40, 170, 90); cairo_fill(cr);
	draw_text_w(cr, F_SEMI, 48, b, DW - 135, 52, 0, 1, offwhite, 1);
}
static void vp_draw(cairo_t *cr, struct page *p, double now) { vp_draw_body(cr, p, now); vp_draw_num(cr, p->d); }
static bool vp_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	struct vp *v = p->d; if (!down) return false;
	v->activity = now;
	if (v->tv && mode == PM_TV && ((sym >= XKB_KEY_0 && sym <= XKB_KEY_9) || (sym >= XKB_KEY_KP_0 && sym <= XKB_KEY_KP_9))) {
		size_t l = strlen(v->num); if (l < 3) { v->num[l] = (char)('0' + (sym >= XKB_KEY_KP_0 ? sym - XKB_KEY_KP_0 : sym - XKB_KEY_0)); v->num[l + 1] = 0; }
		v->num_t = now; return true;
	}
	switch (sym) {
	case XKB_KEY_space: case XKB_KEY_Return: case XKB_KEY_KP_Enter: if (v->tv && tv_guide && sym != XKB_KEY_space) { tv_guide(); return true; } transport(T_PLAYPAUSE); return true;
	case XKB_KEY_Right: if (!v->tv) transport(T_FF); return true;
	case XKB_KEY_Left: if (!v->tv) transport(T_REW); return true;
	case XKB_KEY_Page_Up: case XKB_KEY_Up: if (v->tv) transport(T_CHUP); return true;
	case XKB_KEY_Page_Down: case XKB_KEY_Down: if (v->tv) transport(T_CHDN); return true;
	case XKB_KEY_g: case XKB_KEY_G: if (v->tv && tv_guide) tv_guide(); return true;
	case XKB_KEY_r: case XKB_KEY_R: if (v->tv && mode == PM_TV) transport(T_REC); return true;   /* Ctrl+R / R: record, as Media Center */
	default: return false;
	}
}
static void vp_motion(struct page *p, int hit, double x, double y, double now) { (void)hit; (void)x; (void)y; ((struct vp *)p->d)->activity = now; }
static bool vp_click(struct page *p, int hit, double x, double y, double now) {
	(void)y; struct vp *v = p->d; v->activity = now;
	if (hit == HIT_PAGE + 700 && dur > 0) {                      /* a click on the seek bar jumps there */
		cairo_surface_t *bg = img("SeekBar.Background"); double bw = fmin(iw(bg), DW - 120), bx = (DW - bw) / 2;
		double f = clamp01((x - (bx + 80)) / (bw - 180)); double t = f * dur; mpv_set_property(MPV, "time-pos", MPV_FORMAT_DOUBLE, &t); return true;
	}
	if (v->tv && mode == PM_TV && tv_guide && hit == 0) { sound("select_a"); tv_guide(); return true; }   /* live TV: a click on the picture opens the guide */
	return false;
}
static void vp_context(struct page *p, int hit, double now) {   /* right click, Ctrl+D, Menu: the guide on live TV */
	(void)hit; struct vp *v = p->d; v->activity = now;
	if (v->tv && mode == PM_TV && tv_guide) { sound("select_a"); tv_guide(); }
}
static void vp_free(struct page *p) {
	struct vp *v = p->d;
	if (mode == PM_VIDEO || mode == PM_TV) player_stop();         /* leaving the video stops it */
	(void)v; free(p->d);
}
static const struct page_ops vp_ops = { .draw = vp_draw, .key = vp_key, .motion = vp_motion, .click = vp_click, .free = vp_free, .context = vp_context };
bool video_page(struct page *p) { return p && p->ops == &vp_ops; }
static void vp_push(const char *title, const char *sub, bool tv) {
	struct vp *v = calloc(1, sizeof *v); snprintf(v->title, sizeof v->title, "%s", title ? title : ""); snprintf(v->sub, sizeof v->sub, "%s", sub ? sub : "");
	v->tv = tv; v->activity = v->opened = now_s();
	struct page *tp = page_top();
	struct page *p = page_new(&vp_ops, v, tv ? "live tv" : "video"); p->media = true;
	if (tp && tp->media && tp->ops == &vp_ops) { struct vp *old = tp->d; old->tv = false; page_replace(p); } else page_push(p);
}
void play_video(const char *path, const char *title) {
	mode = PM_VIDEO; qpos = -1; tv_chan = NULL; tv_guide = NULL;
	snprintf(cur_title, sizeof cur_title, "%s", title ? title : ""); cur_sub[0] = 0;
	player_load(path); vp_push(title, NULL, false);
}
void play_video_tv(const char *url, const char *title, const char *sub, void (*chan)(int), void (*guide)(void)) {
	struct page *tp = page_top(); bool already = tp && tp->ops == &vp_ops && mode == PM_TV;
	mode = PM_TV; qpos = -1; tv_chan = chan; tv_guide = guide;
	snprintf(cur_title, sizeof cur_title, "%s", title ? title : ""); snprintf(cur_sub, sizeof cur_sub, "%s", sub ? sub : "");
	player_load(url);
	if (already) { struct vp *v = tp->d; snprintf(v->title, sizeof v->title, "%s", title); snprintf(v->sub, sizeof v->sub, "%s", sub ? sub : ""); v->activity = v->opened = now_s(); }
	else vp_push(title, sub, true);
}
/* DVD: the drive must hold a disc */
static bool disc_in_drive(void) {
	int fd = open("/dev/sr0", O_RDONLY | O_NONBLOCK); if (fd < 0) return false;
	int st = ioctl(fd, CDROM_DRIVE_STATUS, CDSL_CURRENT); close(fd);
	return st == CDS_DISC_OK;
}
void play_dvd(void) {
	if (!disc_in_drive()) { dialog_show("PLAY DVD", "Wayhorn Media Center cannot detect a video DVD in the DVD-ROM drive. Insert a video DVD into the drive.", "OK", NULL, NULL, NULL); return; }
	play_video("dvd://", "DVD");
}

/* ---------- pictures: the viewer and the slide show ---------- */
struct pv {
	struct mlist items; int cur; bool slide;
	cairo_surface_t *img_cur, *img_prev; int prev_idx;
	double shown_t, trans_t0, activity;
	struct kb { double sx, sy, ex, ey, s0, s1; } kb, kb_prev;   /* pan and zoom of the current and the previous picture */
	/* the next picture, loaded by a thread */
	pthread_t th; bool loading; int want; cairo_surface_t *ready; int ready_idx;
};
static pthread_mutex_t pv_mu = PTHREAD_MUTEX_INITIALIZER;
static struct pv *pv_cur;
static void *pv_loader(void *a) {
	struct pv *v = a;
	pthread_mutex_lock(&pv_mu); int idx = v->want; char *path = strdup(v->items.v[idx]->path); pthread_mutex_unlock(&pv_mu);
	cairo_surface_t *s = lib_load_picture(path, W > 0 ? W : 1920, H > 0 ? H : 1080); free(path);
	pthread_mutex_lock(&pv_mu); if (v->ready) cairo_surface_destroy(v->ready); v->ready = s; v->ready_idx = idx; v->loading = false; pthread_mutex_unlock(&pv_mu);
	request_redraw(); return NULL;
}
static void pv_request(struct pv *v, int idx) {
	pthread_mutex_lock(&pv_mu);
	if (v->loading || (v->ready && v->ready_idx == idx)) { pthread_mutex_unlock(&pv_mu); return; }
	v->want = idx; v->loading = true; pthread_mutex_unlock(&pv_mu);
	pthread_create(&v->th, NULL, pv_loader, v); pthread_detach(v->th);
}
static int ss_seconds(void) { return cfg_int("ss_seconds", 8); }
static void kb_new(struct pv *v) {
	v->kb_prev = v->kb;
	bool pz = !strcmp(cfg_get("ss_transition", "fade"), "panzoom") || !strcmp(cfg_get("ss_transition", "fade"), "animated");
	if (!v->slide || !pz) { v->kb.s0 = v->kb.s1 = 1; v->kb.sx = v->kb.sy = v->kb.ex = v->kb.ey = 0; return; }
	v->kb.s0 = 1.0 + g_random_double_range(0, 0.08); v->kb.s1 = 1.12 + g_random_double_range(0, 0.1);
	if (g_random_boolean()) { double t = v->kb.s0; v->kb.s0 = v->kb.s1; v->kb.s1 = t; }
	v->kb.sx = g_random_double_range(-0.5, 0.5); v->kb.sy = g_random_double_range(-0.5, 0.5); v->kb.ex = g_random_double_range(-0.5, 0.5); v->kb.ey = g_random_double_range(-0.5, 0.5);
}
static void pv_show(struct pv *v, int idx, bool transition) {
	if (idx < 0) idx = v->items.n - 1; if (idx >= v->items.n) idx = 0;
	cairo_surface_t *s = NULL;
	pthread_mutex_lock(&pv_mu); if (v->ready && v->ready_idx == idx) { s = v->ready; v->ready = NULL; } pthread_mutex_unlock(&pv_mu);
	if (!s) s = lib_load_picture(v->items.v[idx]->path, W, H);
	if (v->img_prev) cairo_surface_destroy(v->img_prev);
	v->img_prev = transition ? v->img_cur : NULL; if (!transition && v->img_cur) cairo_surface_destroy(v->img_cur);
	v->img_cur = s; v->prev_idx = v->cur; v->cur = idx; v->shown_t = v->trans_t0 = now_s();
	if (!transition) v->trans_t0 = -10;
	kb_new(v);
	pv_request(v, (idx + 1) % v->items.n);
}
static void draw_picture(cairo_t *cr, cairo_surface_t *s, double alpha, double t, struct kb *kb) {
	if (!s || alpha <= 0.001) return;
	double sc = fmin((double)W / iw(s), (double)H / ih(s));
	double z = lerp(kb->s0, kb->s1, clamp01(t)), ox = lerp(kb->sx, kb->ex, clamp01(t)), oy = lerp(kb->sy, kb->ey, clamp01(t));
	double dw = iw(s) * sc * z, dh = ih(s) * sc * z;
	double x = (W - dw) / 2 + ox * fmax(0, dw - W), y = (H - dh) / 2 + oy * fmax(0, dh - H);
	cairo_save(cr); cairo_identity_matrix(cr); cairo_translate(cr, x, y); cairo_scale(cr, sc * z, sc * z);
	cairo_set_source_surface(cr, s, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD); cairo_paint_with_alpha(cr, alpha); cairo_restore(cr);
}
static void pv_draw(cairo_t *cr, struct page *p, double now) {
	struct pv *v = p->d;
	if (v->slide && now - v->shown_t > ss_seconds()) {
		int nx = v->cur + 1;
		if (cfg_int("ss_shuffle", 0) && v->items.n > 2) { nx = v->cur; while (nx == v->cur) nx = g_random_int_range(0, v->items.n); }
		pv_show(v, nx, true);
	}
	double life = ss_seconds() + 1.0, tf = seg(now, v->trans_t0, 1.0);   /* a one second cross-fade */
	if (v->img_prev && tf < 1) draw_picture(cr, v->img_prev, 1, (now - v->trans_t0 + ss_seconds()) / life, &v->kb_prev);
	draw_picture(cr, v->img_cur, v->img_prev ? scurve(tf) : 1, (now - v->shown_t) / life, &v->kb);
	if (v->img_prev && tf >= 1) { cairo_surface_destroy(v->img_prev); v->img_prev = NULL; }
	/* the name and the date, a moment after each move (and while the mouse is used) */
	double a = now - v->activity < 3 ? 1 : 1 - clamp01((now - v->activity - 3) / 0.4);
	if (cfg_int("ss_captions", 0) && v->slide) a = fmax(a, 0.85);
	if (a > 0.01 && v->cur < v->items.n) {
		struct mitem *it = v->items.v[v->cur];
		cairo_pattern_t *g = cairo_pattern_create_linear(0, 640, 0, 768); cairo_pattern_add_color_stop_rgba(g, 0, 0, 0, 0, 0); cairo_pattern_add_color_stop_rgba(g, 1, 0, 0, 0, 0.6 * a);
		cairo_set_source(cr, g); cairo_rectangle(cr, 0, 640, DW, 128); cairo_fill(cr); cairo_pattern_destroy(g);
		draw_text_w(cr, F_SEMI, 20, it->name, 48, 690, DW / 2, 0, offwhite, a);
		struct tm tm; localtime_r(&it->date, &tm); char d[64]; strftime(d, sizeof d, "%x", &tm);
		char c[96]; snprintf(c, sizeof c, "%s     %d of %d", d, v->cur + 1, v->items.n);
		draw_text_w(cr, F_REG, 18, c, 48, 722, DW / 2, 0, lightblue, a);
	}
}
static bool pv_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	struct pv *v = p->d; if (!down) return false;
	v->activity = now;
	switch (sym) {
	case XKB_KEY_Right: case XKB_KEY_Down: case XKB_KEY_Page_Down: pv_show(v, v->cur + 1, v->slide); return true;
	case XKB_KEY_Left: case XKB_KEY_Up: case XKB_KEY_Page_Up: pv_show(v, v->cur - 1, v->slide); return true;
	case XKB_KEY_space: case XKB_KEY_Return: case XKB_KEY_KP_Enter: v->slide = !v->slide; v->shown_t = now; kb_new(v); return true;   /* Enter / play starts and stops the slide show */
	default: return false;
	}
}
static void pv_motion(struct page *p, int hit, double x, double y, double now) { (void)hit; (void)x; (void)y; ((struct pv *)p->d)->activity = now; }
static bool pv_click(struct page *p, int hit, double x, double y, double now) { (void)hit; (void)y; struct pv *v = p->d; v->activity = now; pv_show(v, x < DW / 3 ? v->cur - 1 : v->cur + 1, v->slide); return true; }
static void pv_free(struct page *p) {
	struct pv *v = p->d;
	pthread_mutex_lock(&pv_mu); bool busy = v->loading; pthread_mutex_unlock(&pv_mu);
	while (busy) { usleep(5000); pthread_mutex_lock(&pv_mu); busy = v->loading; pthread_mutex_unlock(&pv_mu); }
	if (v->img_cur) cairo_surface_destroy(v->img_cur); if (v->img_prev) cairo_surface_destroy(v->img_prev); if (v->ready) cairo_surface_destroy(v->ready);
	mlist_free(&v->items); if (pv_cur == v) pv_cur = NULL; free(v);
}
static const struct page_ops pv_ops = { .draw = pv_draw, .key = pv_key, .motion = pv_motion, .click = pv_click, .free = pv_free };
void play_pictures(struct mitem **items, int n, int start, bool slideshow) {
	if (!n) return;
	struct pv *v = calloc(1, sizeof *v);
	for (int i = 0; i < n; i++) mlist_add(&v->items, items[i]);
	if (slideshow && cfg_int("ss_shuffle", 0)) start = g_random_int_range(0, n);
	v->slide = slideshow; v->cur = start; v->activity = now_s(); v->ready_idx = -1;
	pv_show(v, start, false);
	struct page *pg = page_new(&pv_ops, v, slideshow ? "slide show" : "picture"); pg->media = true;
	pv_cur = v; page_push(pg);
}

/* for the Start menu's Now Playing + Queue */
cairo_surface_t *np_cover(void) { return qpos >= 0 && qpos < queue.n ? lib_thumb(queue.v[qpos]) : NULL; }
const char *now_playing_sub(void) { return cur_sub; }

void play_video_from(const char *path, const char *title, double start) { load_start = start; play_video(path, title); }
void play_video_remote(const char *path, const char *title, double start, const char *id) { load_start = start; play_video(path, title); if (id) remote_begin(id, start); }
