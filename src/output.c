#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <wlr/backend/headless.h>

#include "vista.h"

static bool fps_log;
static void output_frame(struct wl_listener *listener, void *data) {
	(void)data;
	struct vista_output *output = wl_container_of(listener, output, frame);
	struct wlr_scene *scene = output->server->scene;
	struct wlr_scene_output *scene_output =
		wlr_scene_get_scene_output(scene, output->wlr_output);
	struct timespec ta, tb, now;
	if (fps_log) clock_gettime(CLOCK_MONOTONIC, &ta);
	struct vista_view *pv;
	wl_list_for_each(pv, &output->server->views, link) { view_apply_content_opacity(pv); view_update_reflection(pv); }
	layers_animate(output->server);
	views_track_outputs(output->server);
	if (fps_log) clock_gettime(CLOCK_MONOTONIC, &tb);
	bool committed = wlr_scene_output_commit(scene_output, NULL);
	clock_gettime(CLOCK_MONOTONIC, &now);
	if (fps_log) {                                                     /* VISTA_FPS=1: frames asked for and frames that really changed the screen, once a second */
		static struct { struct wlr_output *o; long frames, commits; double t0, pre, commit; } st[4];
		int k = 0; while (k < 3 && st[k].o && st[k].o != output->wlr_output) k++;
		if (!st[k].o) { st[k].o = output->wlr_output; st[k].t0 = now.tv_sec + now.tv_nsec / 1e9; }
		st[k].frames++; if (committed) st[k].commits++;
		st[k].pre += (tb.tv_sec - ta.tv_sec) * 1e3 + (tb.tv_nsec - ta.tv_nsec) / 1e6; st[k].commit += (now.tv_sec - tb.tv_sec) * 1e3 + (now.tv_nsec - tb.tv_nsec) / 1e6;
		double tn = now.tv_sec + now.tv_nsec / 1e9;
		if (tn - st[k].t0 >= 1.0) { fprintf(stderr, "[fps] %s: %ld frame events, %ld presented per second; per frame %.2f ms of our code, %.2f ms in the scene commit\n", output->wlr_output->name, st[k].frames, st[k].commits, st[k].pre / st[k].frames, st[k].commit / st[k].frames); st[k].frames = st[k].commits = 0; st[k].pre = st[k].commit = 0; st[k].t0 = tn; }
	}
	wlr_scene_output_send_frame_done(scene_output, &now);
}

static void output_request_state(struct wl_listener *listener, void *data) {
	struct vista_output *output = wl_container_of(listener, output, request_state);
	const struct wlr_output_event_request_state *event = data;
	wlr_output_commit_state(output->wlr_output, event->state);
}

static void output_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct vista_output *output = wl_container_of(listener, output, destroy);
	struct vista_server *server = output->server;
	struct wlr_output *gone = output->wlr_output;
	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->request_state.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	free(output);
	struct vista_view *tv;
	wl_list_for_each(tv, &server->views, link) if (tv->ftl_output == gone) tv->ftl_output = NULL;
	/* windows on the unplugged monitor move to one that is left, and the shell follows */
	views_evacuate(server, gone);
	shell_sync(server);
}

/* ~/.config/vista-shell/monitors: one line per output,
 *   DP-1 mode=3440x1440@180 pos=0,0
 *   DP-2 mode=1920x1080@165 pos=3440,0
 * Both keys are optional. Without a line the output uses its native resolution at the highest
 * refresh rate and is placed to the right of the previous ones. */
struct moncfg { bool found, has_mode, has_pos; int w, h, x, y; double hz; };

static struct moncfg monitor_config(const char *name) {
	struct moncfg c = {0};
	const char *home = getenv("HOME");
	if (!home) return c;
	char path[512], line[256];
	snprintf(path, sizeof path, "%s/.config/vista-shell/monitors", home);
	FILE *f = fopen(path, "r");
	if (!f) return c;
	while (fgets(line, sizeof line, f)) {
		char *save = NULL, *tok = strtok_r(line, " \t\r\n", &save);
		if (!tok || tok[0] == '#' || strcmp(tok, name)) continue;
		c.found = true;
		while ((tok = strtok_r(NULL, " \t\r\n", &save))) {
			double hz = 0;
			int a, b;
			if (sscanf(tok, "mode=%dx%d@%lf", &a, &b, &hz) >= 2) { c.has_mode = true; c.w = a; c.h = b; c.hz = hz; }
			else if (sscanf(tok, "pos=%d,%d", &a, &b) == 2) { c.has_pos = true; c.x = a; c.y = b; }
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
	struct vista_server *server = wl_container_of(listener, server, new_output);
	struct wlr_output *wlr_output = data;

	wlr_output_init_render(wlr_output, server->allocator, server->renderer);

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	struct moncfg cfg = monitor_config(wlr_output->name);
	struct wlr_output_mode *mode = pick_mode(wlr_output, &cfg);
	if (mode) wlr_output_state_set_mode(&state, mode);
	else if (wlr_output_is_headless(wlr_output)) { /* tests: VISTA_HEADLESS_SIZE=1920x1080 */
		int hw = 1920, hh = 1080;
		const char *sz = getenv("VISTA_HEADLESS_SIZE");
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

	struct vista_output *output = calloc(1, sizeof(*output));
	output->wlr_output = wlr_output;
	output->server = server;
	fps_log = getenv("VISTA_FPS") != NULL;
	output->frame.notify = output_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);
	output->request_state.notify = output_request_state;
	wl_signal_add(&wlr_output->events.request_state, &output->request_state);
	output->destroy.notify = output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);
	wl_list_insert(&server->outputs, &output->link);
	wm_output_added(output);

	struct wlr_output_layout_output *l_output = cfg.has_pos ?
		wlr_output_layout_add(server->output_layout, wlr_output, cfg.x, cfg.y) :
		wlr_output_layout_add_auto(server->output_layout, wlr_output);
	struct wlr_scene_output *scene_output =
		wlr_scene_output_create(server->scene, wlr_output);
	wlr_scene_output_layout_add_output(server->scene_layout, l_output, scene_output);
	{
		struct wlr_box b;
		wlr_output_layout_get_box(server->output_layout, wlr_output, &b);
		wlr_log(WLR_INFO, "output %s: %dx%d at %d,%d", wlr_output->name, b.width, b.height, b.x, b.y);
	}
	layers_arrange(server);
	shell_sync(server);
}
