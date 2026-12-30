#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

#include <wlr/backend/headless.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_output_power_management_v1.h>

#include "wayhorn.h"

static bool fps_log;

/* Variable refresh (FreeSync / G-Sync) and tearing, for games. ~/.config/wayhorn/compositor:
 *   vrr=fullscreen (default: while a window fills the monitor) | on (always) | off
 *   tearing=on (default: a fullscreen game that asks for it presents at once, as Windows' fullscreen flip does) | off */
static int vrr_mode = 1, tearing_ok = 1;                             /* vrr: 0 off, 1 fullscreen, 2 on */
static bool frame_stats;
static int64_t usec_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000; }
/* ~/.config/wayhorn/compositor: vrr=, tearing=, frame_stats=on. Read again when it changes (looked at once a second) */
static void game_config(void) {
	static int64_t checked = -1, seen = -1;
	int64_t now = usec_now();
	if (checked >= 0 && now - checked < 1000000) return;
	checked = now;
	const char *home = getenv("HOME"); char path[600], line[160]; snprintf(path, sizeof path, "%s/.config/wayhorn/compositor", home ? home : ".");
	struct stat st;
	int64_t m = stat(path, &st) == 0 ? (int64_t)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
	if (m == seen) return;
	seen = m;
	vrr_mode = 1; tearing_ok = 1; frame_stats = fps_log;
	FILE *f = fopen(path, "r");
	while (f && fgets(line, sizeof line, f)) {
		if (!strncmp(line, "vrr=", 4)) vrr_mode = !strncmp(line + 4, "off", 3) ? 0 : !strncmp(line + 4, "on", 2) ? 2 : 1;
		else if (!strncmp(line, "tearing=", 8)) tearing_ok = strncmp(line + 8, "off", 3) != 0;
		else if (!strncmp(line, "frame_stats=", 12)) frame_stats = fps_log || !strncmp(line + 12, "on", 2) || line[12] == '1';
	}
	if (f) fclose(f);
	wlr_log(WLR_INFO, "games: vrr=%s tearing=%s frame_stats=%s", vrr_mode == 0 ? "off" : vrr_mode == 2 ? "on" : "fullscreen",
		tearing_ok ? "allowed" : "off", frame_stats ? "on" : "off");
}
/* the window filling this monitor, if any */
static struct wh_view *fullscreen_on(struct wh_output *o) {
	struct wh_view *v;
	wl_list_for_each(v, &o->server->views, link) if (v->fullscreen && !v->minimized && v->ftl_output == o->wlr_output && wm_visible(v)) return v;
	return NULL;
}

static void output_frame(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_output *output = wl_container_of(listener, output, frame);
	struct wlr_scene *scene = output->server->scene;
	struct wlr_scene_output *scene_output =
		wlr_scene_get_scene_output(scene, output->wlr_output);
	int64_t t_in = usec_now();
	game_config();
	struct wlr_output *wo = output->wlr_output;
	struct wh_view *fs = fullscreen_on(output);
	/* a fullscreen window hides everything else on this monitor: the glass bookkeeping of the windows behind it can wait */
	struct wh_view *pv;
	if (!fs) wl_list_for_each(pv, &output->server->views, link) { view_apply_content_opacity(pv); view_update_reflection(pv); }
	layers_animate(output->server);
	views_track_outputs(output->server);
	/* wlr_scene_output_commit, in its two steps, so the frame can carry VRR and a tearing flip */
	bool vrr = wo->adaptive_sync_supported && (vrr_mode == 2 || (vrr_mode == 1 && fs));
	bool vrr_now = wo->adaptive_sync_status == WLR_OUTPUT_ADAPTIVE_SYNC_ENABLED;
	if (!wo->adaptive_sync_supported) vrr = vrr_now;          /* cannot be changed: nested in another session it is on for good */
	bool committed = false;
	struct wlr_surface *fss = fs ? view_surface(fs) : NULL;
	if (fss != output->tear_surface) { output->tear_surface = fss; output->tear_tested = false; }
	if (vrr != vrr_now || wlr_scene_output_needs_frame(scene_output)) {
		struct wlr_output_state st; wlr_output_state_init(&st);
		if (wlr_scene_output_build_state(scene_output, &st, NULL)) {
			if (vrr != vrr_now) wlr_output_state_set_adaptive_sync_enabled(&st, vrr);
			bool tear = tearing_ok && fss && protocols_wants_tearing(fss);
			if (tear) {
				st.tearing_page_flip = true;
				if (!output->tear_tested) {              /* ask the driver once per game window, not on every frame */
					output->tear_ok = wlr_output_test_state(wo, &st);
					output->tear_tested = true;
					wlr_log(WLR_INFO, "games: %s asks to tear: the driver %s", wo->name, output->tear_ok ? "allows it" : "refuses (normal flips)");
				}
				if (!output->tear_ok) st.tearing_page_flip = false;
			}
			if (st.committed & WLR_OUTPUT_STATE_BUFFER) gpu_finish_frame(output->server, st.buffer);
			committed = wlr_output_commit_state(wo, &st);
			if (!committed && st.tearing_page_flip) {    /* refused after all: a normal flip, and no more asking for this window */
				output->tear_ok = false; st.tearing_page_flip = false;
				committed = wlr_output_commit_state(wo, &st);
			}
			if (!committed && (st.committed & WLR_OUTPUT_STATE_ADAPTIVE_SYNC_ENABLED)) {   /* VRR refused: never ask again for this monitor */
				wo->adaptive_sync_supported = false;
				wlr_log(WLR_INFO, "games: %s refused VRR: not asking again", wo->name);
				st.committed &= ~WLR_OUTPUT_STATE_ADAPTIVE_SYNC_ENABLED;
				committed = wlr_output_commit_state(wo, &st);          /* the picture itself was fine: show it */
			}
			if (committed && (st.committed & WLR_OUTPUT_STATE_ADAPTIVE_SYNC_ENABLED))
				wlr_log(WLR_INFO, "games: %s VRR %s", wo->name, vrr ? "on" : "off");
			bool tearing = committed && st.tearing_page_flip;
			if (committed && tearing != output->tearing) { output->tearing = tearing; wlr_log(WLR_INFO, "games: %s tearing flips %s", wo->name, tearing ? "on" : "off"); }
			if (committed && scene_output->WLR_PRIVATE.prev_scanout != output->scanout) {
				output->scanout = scene_output->WLR_PRIVATE.prev_scanout;
				wlr_log(WLR_INFO, "games: %s direct scan-out %s", wo->name, output->scanout ? "on (the game goes straight to the screen)" : "off (composited)");
			}
		}
		wlr_output_state_finish(&st);
	}
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	if (frame_stats) {      /* once a second: frames asked for, frames shown, the longest gap between frames and the longest time spent here */
		int64_t t = usec_now();
		if (!output->st_t0) output->st_t0 = t;
		if (output->st_last && t - output->st_last > output->st_max_gap) output->st_max_gap = t - output->st_last;
		output->st_last = t;
		if (t - t_in > output->st_max_cost) output->st_max_cost = t - t_in;
		output->st_frames++; if (committed) output->st_commits++;
		if (t - output->st_t0 >= 1000000) {
			wlr_log(WLR_INFO, "[frames] %s: %ld frame events, %ld shown; longest gap %.1f ms, longest frame work %.2f ms; scan-out %s, VRR %s, tearing %s",
				wo->name, (long)output->st_frames, (long)output->st_commits, output->st_max_gap / 1000.0, output->st_max_cost / 1000.0,
				output->scanout ? "on" : "off", wo->adaptive_sync_status == WLR_OUTPUT_ADAPTIVE_SYNC_ENABLED ? "on" : "off", output->tearing ? "on" : "off");
			output->st_t0 = t; output->st_frames = output->st_commits = output->st_max_gap = output->st_max_cost = 0;
		}
	} else output->st_last = output->st_t0 = 0;
	wlr_scene_output_send_frame_done(scene_output, &now);
}

static void output_request_state(struct wl_listener *listener, void *data) {
	struct wh_output *output = wl_container_of(listener, output, request_state);
	const struct wlr_output_event_request_state *event = data;
	wlr_output_commit_state(output->wlr_output, event->state);
}

static void output_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_output *output = wl_container_of(listener, output, destroy);
	struct wh_server *server = output->server;
	struct wlr_output *gone = output->wlr_output;
	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->request_state.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	free(output);
	struct wh_view *tv;
	wl_list_for_each(tv, &server->views, link) if (tv->ftl_output == gone) tv->ftl_output = NULL;
	/* windows on the unplugged monitor move to one that is left, and the shell follows */
	views_evacuate(server, gone);
	shell_sync(server);
	output_manager_update(server);
}

/* ~/.config/wayhorn/monitors: one line per output,
 *   DP-1 mode=3440x1440@180 pos=0,0
 *   DP-2 mode=1920x1080@165 pos=3440,0
 * Both keys are optional. Without a line the output uses its native resolution at the highest
 * refresh rate and is placed to the right of the previous ones. */
/* wayland counts a scale in 1/120, and the protocols round it on the way: 1.1 comes as 1.1016 */
static double scale_step(double s) { return round(round(s * 100) / 100 * 120) / 120; }

struct moncfg { bool found, has_mode, has_pos, disabled; int w, h, x, y; double hz, scale; int transform; };

static struct moncfg monitor_config(const char *name) {
	struct moncfg c = {0};
	const char *home = getenv("HOME");
	if (!home) return c;
	char path[512], line[256];
	snprintf(path, sizeof path, "%s/.config/wayhorn/monitors", home);
	FILE *f = fopen(path, "r");
	if (!f) return c;
	while (fgets(line, sizeof line, f)) {
		char *save = NULL, *tok = strtok_r(line, " \t\r\n", &save);
		if (!tok || tok[0] == '#' || strcmp(tok, name)) continue;
		c.found = true;
		while ((tok = strtok_r(NULL, " \t\r\n", &save))) {
			double hz = 0;
			int a, b;
			double sc;
			if (sscanf(tok, "mode=%dx%d@%lf", &a, &b, &hz) >= 2) { c.has_mode = true; c.w = a; c.h = b; c.hz = hz; }
			else if (sscanf(tok, "pos=%d,%d", &a, &b) == 2) { c.has_pos = true; c.x = a; c.y = b; }
			else if (sscanf(tok, "scale=%lf", &sc) == 1 && sc > 0.2 && sc < 8) c.scale = scale_step(sc);
			else if (!strncmp(tok, "transform=", 10)) {
				static const char *n[8] = { "normal", "90", "180", "270", "flipped", "flipped-90", "flipped-180", "flipped-270" };
				for (int k = 0; k < 8; k++) if (!strcmp(tok + 10, n[k])) c.transform = k;
			}
			else if (!strcmp(tok, "disabled")) c.disabled = true;
		}
		break;
	}
	fclose(f);
	return c;
}

/* the requested mode, else the preferred resolution at its highest refresh rate */
static struct wlr_output_mode *pick_mode(struct wlr_output *o, const struct moncfg *c) {
	struct wlr_output_mode *pref = wlr_output_preferred_mode(o), *best = NULL, *m;
	if (!pref) return NULL;
	int w = pref->width, h = pref->height;
	double want_hz = 0;
	if (c->has_mode) { w = c->w; h = c->h; want_hz = c->hz; }
	wl_list_for_each(m, &o->modes, link) {
		if (m->width != w || m->height != h) continue;
		if (want_hz > 0) {
			if (!best || fabs(m->refresh / 1000.0 - want_hz) < fabs(best->refresh / 1000.0 - want_hz)) best = m;
		} else if (!best || m->refresh > best->refresh) best = m;
	}
	return best ? best : pref;
}

void server_new_output(struct wl_listener *listener, void *data) {
	struct wh_server *server = wl_container_of(listener, server, new_output);
	struct wlr_output *wlr_output = data;

	wlr_output_init_render(wlr_output, server->allocator, server->renderer);

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	struct moncfg cfg = monitor_config(wlr_output->name);
	wlr_output_state_set_enabled(&state, !cfg.disabled || wl_list_empty(&server->outputs));   /* never switch off the only monitor */
	if (cfg.scale > 0) wlr_output_state_set_scale(&state, (float)cfg.scale);
	if (cfg.transform) wlr_output_state_set_transform(&state, (enum wl_output_transform)cfg.transform);
	struct wlr_output_mode *mode = pick_mode(wlr_output, &cfg);
	if (mode) wlr_output_state_set_mode(&state, mode);
	else if (wlr_output_is_headless(wlr_output)) { /* tests: WAYHORN_HEADLESS_SIZE=1920x1080, or one size per output: 3440x1440,1920x1080 */
		int hw = 1920, hh = 1080;
		const char *sz = getenv("WAYHORN_HEADLESS_SIZE");
		for (int k = wl_list_length(&server->outputs); sz && k > 0; k--) { const char *n = strchr(sz, ','); if (!n) break; sz = n + 1; }
		if (sz) sscanf(sz, "%dx%d", &hw, &hh);
		wlr_output_state_set_custom_mode(&state, hw, hh, 0);
	}
	if (!wlr_output_commit_state(wlr_output, &state) && mode) {
		/* the display refused that mode (bandwidth, cable): fall back to its preferred one */
		struct wlr_output_mode *pref = wlr_output_preferred_mode(wlr_output);
		if (pref && pref != mode) {
			wlr_output_state_set_mode(&state, pref);
			wlr_output_commit_state(wlr_output, &state);
		}
	}
	wlr_output_state_finish(&state);
	if (wlr_output->current_mode)
		wlr_log(WLR_INFO, "output %s: %dx%d@%.2f", wlr_output->name, wlr_output->width,
			wlr_output->height, wlr_output->refresh / 1000.0);

	struct wh_output *output = calloc(1, sizeof(*output));
	output->wlr_output = wlr_output;
	output->server = server;
	fps_log = getenv("WAYHORN_FPS") != NULL;
	output->frame.notify = output_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);
	output->request_state.notify = output_request_state;
	wl_signal_add(&wlr_output->events.request_state, &output->request_state);
	output->destroy.notify = output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);
	wl_list_insert(&server->outputs, &output->link);
	wm_output_added(output);

	struct wlr_scene_output *scene_output =
		wlr_scene_output_create(server->scene, wlr_output);
	if (wlr_output->enabled) {                                         /* a monitor switched off in Display Settings stays out of the layout */
		struct wlr_output_layout_output *l_output = cfg.has_pos ?
			wlr_output_layout_add(server->output_layout, wlr_output, cfg.x, cfg.y) :
			wlr_output_layout_add_auto(server->output_layout, wlr_output);
		wlr_scene_output_layout_add_output(server->scene_layout, l_output, scene_output);
	}
	{
		struct wlr_box b;
		wlr_output_layout_get_box(server->output_layout, wlr_output, &b);
		wlr_log(WLR_INFO, "output %s: %dx%d at %d,%d", wlr_output->name, b.width, b.height, b.x, b.y);
	}
	layers_arrange(server);
	shell_sync(server);
	output_manager_update(server);
}

/* ---- wlr-output-management (wlr-randr, kanshi, Display Settings) and wlr-output-power-management (wlopm) ----
 * Clients see every monitor with its modes, position, scale and transform, and can change them; an applied configuration
 * is written back to ~/.config/wayhorn/monitors so it is there at the next login. */
static struct wlr_output_manager_v1 *om;
static struct wlr_output_power_manager_v1 *opm;
static struct wl_listener om_apply_l, om_test_l, layout_change_l, opm_mode_l;
static struct wh_server *om_server;
/* the compositor's own animations step at the fastest enabled monitor's refresh, not at a fixed 60 Hz (a 180 Hz panel
   showed them at a third of its rate) */
int output_frame_interval_ms(void) {
	int best = 0; struct wh_output *o;
	if (om_server) wl_list_for_each(o, &om_server->outputs, link) if (o->wlr_output->enabled && o->wlr_output->refresh > best) best = o->wlr_output->refresh;
	if (best <= 0) return 16;
	int ms = 1000000 / best;                                          /* refresh is in mHz */
	return ms < 4 ? 4 : ms > 16 ? 16 : ms;
}

void output_manager_update(struct wh_server *s) {
	if (!om) return;
	struct wlr_output_configuration_v1 *cfg = wlr_output_configuration_v1_create();
	if (!cfg) return;
	struct wh_output *o;
	wl_list_for_each(o, &s->outputs, link) {
		struct wlr_output_configuration_head_v1 *h = wlr_output_configuration_head_v1_create(cfg, o->wlr_output);
		if (!h) continue;
		struct wlr_box b;
		wlr_output_layout_get_box(s->output_layout, o->wlr_output, &b);
		h->state.enabled = o->wlr_output->enabled && !wlr_box_empty(&b);
		h->state.x = b.x; h->state.y = b.y;
	}
	wlr_output_manager_v1_set_configuration(om, cfg);
}

static const char *transform_name(enum wl_output_transform t) {
	static const char *n[8] = { "normal", "90", "180", "270", "flipped", "flipped-90", "flipped-180", "flipped-270" };
	return t >= 0 && t < 8 ? n[t] : "normal";
}

/* the monitors file, rewritten from what is in force now (lines for monitors not connected are kept) */
void output_config_save(struct wh_server *s) {
	const char *home = getenv("HOME");
	if (!home) return;
	char path[512], tmp[540], line[256];
	snprintf(path, sizeof path, "%s/.config/wayhorn/monitors", home);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *old = fopen(path, "r"), *f = fopen(tmp, "w");
	if (!f) { if (old) fclose(old); return; }
	fprintf(f, "# written by the compositor (Display Settings, wlr-randr): name mode=WxH@Hz pos=X,Y scale=S transform=T | name disabled\n");
	while (old && fgets(line, sizeof line, old)) {                   /* keep the monitors that are not plugged in */
		char nm[64] = "";
		if (line[0] == '#' || sscanf(line, "%63s", nm) != 1) continue;
		bool here = false; struct wh_output *o;
		wl_list_for_each(o, &s->outputs, link) if (!strcmp(o->wlr_output->name, nm)) here = true;
		if (!here) fputs(line, f);
	}
	if (old) fclose(old);
	struct wh_output *o;
	wl_list_for_each_reverse(o, &s->outputs, link) {
		struct wlr_output *w = o->wlr_output;
		struct wlr_box b;
		wlr_output_layout_get_box(s->output_layout, w, &b);
		if (!w->enabled || wlr_box_empty(&b)) { fprintf(f, "%s disabled\n", w->name); continue; }
		fprintf(f, "%s", w->name);
		if (w->current_mode) fprintf(f, " mode=%dx%d@%.3f", w->current_mode->width, w->current_mode->height, w->current_mode->refresh / 1000.0);
		fprintf(f, " pos=%d,%d", b.x, b.y);
		if (w->scale != 1.0f) fprintf(f, " scale=%.3g", w->scale);
		if (w->transform != WL_OUTPUT_TRANSFORM_NORMAL) fprintf(f, " transform=%s", transform_name(w->transform));
		fputc('\n', f);
	}
	fclose(f);
	rename(tmp, path);
}

/* put an enabled output at (x, y) in the layout, linking it to its scene output the first time */
static void layout_place(struct wh_server *s, struct wlr_output *w, int x, int y) {
	bool was = wlr_output_layout_get(s->output_layout, w) != NULL;
	struct wlr_output_layout_output *lo = wlr_output_layout_add(s->output_layout, w, x, y);
	if (!was && lo) {
		struct wlr_scene_output *so = wlr_scene_get_scene_output(s->scene, w);
		if (!so) so = wlr_scene_output_create(s->scene, w);
		wlr_scene_output_layout_add_output(s->scene_layout, lo, so);
	}
}

static bool om_do(struct wh_server *s, struct wlr_output_configuration_v1 *cfg, bool test) {
	struct wlr_output_configuration_head_v1 *h;
	bool ok = true;
	wl_list_for_each(h, &cfg->heads, link) h->state.scale = (float)scale_step(h->state.scale);
	wl_list_for_each(h, &cfg->heads, link) {                         /* test every head first: nothing changes unless all can */
		/* an output without a mode list (headless, nested, some virtual ones) is not switched off: wlroots would then
		   announce a mode on re-enabling that the clients connected meanwhile never got, and abort (head_send_state) */
		if (!h->state.enabled && h->state.output->enabled && wl_list_empty(&h->state.output->modes)) { ok = false; continue; }
		struct wlr_output_state st;
		wlr_output_state_init(&st);
		wlr_output_head_v1_state_apply(&h->state, &st);
		if (!wlr_output_test_state(h->state.output, &st)) ok = false;
		wlr_output_state_finish(&st);
	}
	if (!ok || test) return ok;
	struct wh_output *o;
	wl_list_for_each(o, &s->outputs, link) wlr_output_layout_get_box(s->output_layout, o->wlr_output, &o->was);
	views_refit(s, false);
	wl_list_for_each(h, &cfg->heads, link) {
		struct wlr_output *w = h->state.output;
		if (!h->state.enabled && wlr_output_layout_get(s->output_layout, w)) {
			views_evacuate(s, w);                                     /* windows leave a monitor that is switched off */
			wlr_output_layout_remove(s->output_layout, w);
		}
		struct wlr_output_state st;
		wlr_output_state_init(&st);
		wlr_output_head_v1_state_apply(&h->state, &st);
		if (!wlr_output_commit_state(w, &st)) ok = false;
		wlr_output_state_finish(&st);
		if (h->state.enabled) layout_place(s, w, h->state.x, h->state.y);
	}
	layers_arrange(s);
	views_refit(s, true);                                            /* maximized windows fill the new size, the others stay on the screen */
	shell_sync(s);
	output_manager_update(s);
	if (ok) output_config_save(s);
	return ok;
}
static void om_apply(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_output_configuration_v1 *cfg = data;
	if (om_do(om_server, cfg, false)) wlr_output_configuration_v1_send_succeeded(cfg); else wlr_output_configuration_v1_send_failed(cfg);
	wlr_output_configuration_v1_destroy(cfg);
}
static void om_test(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_output_configuration_v1 *cfg = data;
	if (om_do(om_server, cfg, true)) wlr_output_configuration_v1_send_succeeded(cfg); else wlr_output_configuration_v1_send_failed(cfg);
	wlr_output_configuration_v1_destroy(cfg);
}
static void layout_change(struct wl_listener *l, void *data) { (void)l; (void)data; output_manager_update(om_server); }
static void opm_set_mode(struct wl_listener *l, void *data) {          /* a monitor put in standby, or woken */
	(void)l;
	struct wlr_output_power_v1_set_mode_event *e = data;
	struct wlr_output_state st;
	wlr_output_state_init(&st);
	wlr_output_state_set_enabled(&st, e->mode == ZWLR_OUTPUT_POWER_V1_MODE_ON);
	wlr_output_commit_state(e->output, &st);
	wlr_output_state_finish(&st);
}

void output_manager_init(struct wh_server *s) {
	om_server = s;
	om = wlr_output_manager_v1_create(s->display);
	om_apply_l.notify = om_apply; wl_signal_add(&om->events.apply, &om_apply_l);
	om_test_l.notify = om_test; wl_signal_add(&om->events.test, &om_test_l);
	layout_change_l.notify = layout_change; wl_signal_add(&s->output_layout->events.change, &layout_change_l);
	opm = wlr_output_power_manager_v1_create(s->display);
	opm_mode_l.notify = opm_set_mode; wl_signal_add(&opm->events.set_mode, &opm_mode_l);
}
void output_manager_fini(void) {
	if (!om) return;
	wl_list_remove(&om_apply_l.link); wl_list_remove(&om_test_l.link); wl_list_remove(&layout_change_l.link); wl_list_remove(&opm_mode_l.link);
	om = NULL; opm = NULL;
}
