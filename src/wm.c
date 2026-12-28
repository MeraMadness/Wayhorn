/* Window-manager mode: tiling (Hyprland's "dwindle" layout with resizable splits), workspaces per monitor, a
 * scratchpad, window rules, focus follows the mouse, and the keyboard/mouse conveniences that go with them.
 * Everything is off by default, so the desktop stays a Vista desktop, and the switches are available at runtime
 * (Mod+T tiling, Mod+G focus follows mouse). The choices are kept in ~/.config/wayhorn/wm:
 *     tiling=0|1   follow=0|1   gap=<pixels>   numapps=0|1 (Mod+1..9: the taskbar's programs, or the workspaces)
 *
 * Workspaces: nine, and every monitor shows one of them (monitor 1 starts on 1, monitor 2 on 2, ...). A window
 * belongs to the monitor it is on; it is visible while that monitor shows the window's workspace. Windows of the
 * workspaces nobody shows live in a hidden scene tree. Moving a window onto another monitor makes it part of what
 * that monitor shows.
 *
 * Scratchpad: a special workspace (tag WM_SCRATCH) that each monitor can show on top of its own: floating windows
 * you want one key away. Mod+S shows or hides it, Mod+Shift+S sends the focused window there (or brings it back).
 *
 * Window rules: ~/.config/wayhorn/wm-rules, one rule per line, applied when a window appears:
 *     float|tile|center|scratch|fullscreen|maximize|csd|framed   class=REGEX  title=REGEX
 *     (csd: the program draws its own frame, ours is not shown; Steam, Discord, Vesktop and Spotify are csd by default, "framed" undoes that)
 *     workspace N | size WxH | move X,Y | monitor NAME  class=REGEX  title=REGEX
 * (REGEX is an extended regular expression, case-insensitive; class is the app id / X11 class.)
 *
 * Tiling: the visible, normal windows of a monitor fill its usable area, each taking a share of the space left by
 * the previous ones (default half: first window left half, next one the top right, ...). Dialogs, fixed-size windows
 * and the shell's own tool windows float. */
#define _GNU_SOURCE
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include "wayhorn.h"

struct wm_conf wm = { .tiling = false, .follow = false, .gap = 6, .numapps = true };

static long long conf_mtime, rules_mtime;
static struct wlr_scene_tree *ws_hidden;     /* windows of the workspaces nobody shows live in this disabled tree */

/* ---------- config files ---------- */

static void conf_path(char *out, size_t n, const char *name) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/%s", home ? home : ".", name);
}

static long long mtime_of(const char *name) {
	char p[600];
	struct stat st;
	conf_path(p, sizeof p, name);
	return stat(p, &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
}

static void wm_load(void) {
	char p[600], line[128];
	conf_path(p, sizeof p, "wm");
	FILE *f = fopen(p, "r");
	conf_mtime = mtime_of("wm");
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		int v;
		if (sscanf(line, "tiling=%d", &v) == 1) wm.tiling = v != 0;
		else if (sscanf(line, "follow=%d", &v) == 1) wm.follow = v != 0;
		else if (sscanf(line, "numapps=%d", &v) == 1) wm.numapps = v != 0;
		else if (sscanf(line, "gap=%d", &v) == 1 && v >= 0 && v <= 64) wm.gap = v;
	}
	fclose(f);
}

static void wm_save(void) {
	char p[600], d[600];
	conf_path(p, sizeof p, "wm");
	snprintf(d, sizeof d, "%s", p);
	*strrchr(d, '/') = 0;
	mkdir(d, 0755);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "tiling=%d\nfollow=%d\ngap=%d\nnumapps=%d\n", wm.tiling, wm.follow, wm.gap, wm.numapps);
	fclose(f);
	conf_mtime = mtime_of("wm");
}

/* ---------- monitors and workspaces ---------- */

static struct wh_output *vo_of(struct wh_server *s, struct wlr_output *wo) {
	struct wh_output *o;
	wl_list_for_each(o, &s->outputs, link) if (o->wlr_output == wo) return o;
	return NULL;
}

static struct wh_output *vo_at(struct wh_server *s, double x, double y) {
	struct wlr_output *wo = wlr_output_layout_output_at(s->output_layout, x, y);
	return wo ? vo_of(s, wo) : NULL;
}

static struct wh_output *vo_of_view(const struct wh_view *v) {
	int fw = v->width + 2 * FRAME_BORDER;
	return vo_at(v->server, v->tree->node.x + fw / 2.0, v->tree->node.y + FRAME_TITLE);
}

struct wlr_output *wm_active_output(struct wh_server *s) {
	struct wh_output *o = vo_at(s, s->cursor->x, s->cursor->y);
	return o ? o->wlr_output : primary_output(s);
}

bool wm_visible(const struct wh_view *v) {
	if (!v->tree) return false;
	if (v == v->server->grabbed_view && v->server->grab != GRAB_NONE) return true;   /* being dragged: visible wherever it goes */
	struct wh_output *o = vo_of_view(v);
	if (!o) return true;
	return v->ws == WM_SCRATCH ? o->scratch : v->ws == o->ws;
}

/* a new monitor takes the lowest workspace the others do not show */
void wm_output_added(struct wh_output *o) {
	int used = 0;
	struct wh_output *x;
	wl_list_for_each(x, &o->server->outputs, link) if (x != o) used |= 1 << x->ws;
	o->ws = 0;
	while (o->ws < 8 && (used & (1 << o->ws))) o->ws++;
}

void wm_publish(struct wh_server *s) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	if (!disp) return;                                       /* before the socket exists there is nobody to tell */
	char path[512], tmp[560];
	snprintf(path, sizeof path, "%s/wayhorn-workspace.%s", rt ? rt : "/tmp", disp);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	struct wh_output *o;
	wl_list_for_each(o, &s->outputs, link) {            /* "<monitor> <current workspace, 1-based> <bitmask of workspaces with windows here>" */
		int used = 0;
		struct wh_view *v;
		wl_list_for_each(v, &s->views, link)
			if (v->ftl && v->tree && v->ws < 9 && vo_of_view(v) == o) used |= 1 << v->ws;
		fprintf(f, "%s %d %d\n", o->wlr_output->name, o->ws + 1, used);
	}
	fclose(f);
	rename(tmp, path);
}

bool view_topmost(const struct wh_view *v) {
	if (v->ontop) return true;
	const char *id = view_app_id(v);
	if (id && !strcmp(id, "wayhorn-mixer")) return true;
	struct wh_view *g;                                     /* and the dialogs of such a window */
	wl_list_for_each(g, &v->server->views, link) if (g->ontop && g != v && view_owned_by((struct wh_view *)v, g)) return true;
	return false;
}

/* the monitor of v shows a fullscreen window, which lies over the taskbar */
static struct wlr_scene_tree *home_parent(struct wh_server *s, struct wh_view *v);
static bool under_fullscreen(struct wh_server *s, struct wh_view *v) {
	struct wh_view *f;
	wl_list_for_each(f, &s->views, link)
		if (f != v && f->fullscreen && !f->minimized && f->tree && vo_of_view(f) == vo_of_view(v) && home_parent(s, f) == s->layers[LAYER_OVERLAY]) return true;
	return false;
}

/* keep the topmost windows above the shell's TOP surfaces (the Sidebar), also after one of those moves layer or appears */
void wm_raise_topmost(struct wh_server *s) {
	struct wh_view *v;
	wl_list_for_each_reverse(v, &s->views, link) {         /* the front of the list is the topmost: it goes up last */
		if (!v->tree || v->fullscreen || !view_topmost(v)) continue;
		view_reparent(v);
		if (v->tree->node.parent != ws_hidden) wlr_scene_node_raise_to_top(&v->tree->node);
	}
	layers_raise_flyouts(s);
}

static struct wlr_scene_tree *home_parent(struct wh_server *s, struct wh_view *v) {
	if (!wm_visible(v)) return ws_hidden;
	if (!v->fullscreen && view_topmost(v)) return s->layers[under_fullscreen(s, v) ? LAYER_OVERLAY : LAYER_TOP];   /* the Volume Mixer opens over an always-on-top Sidebar */
	if (!v->fullscreen) return s->layers[LAYER_WINDOWS];
	/* a fullscreen window covers the taskbar of its own monitor until another window of that monitor takes the focus (Alt+Tab, a click):
	 * the pointer or the focus wandering to the other monitor, or to a shell popup, must not bring the taskbar back over a movie */
	struct wh_view *f = view_focused(s);
	bool other_here = f && f != v && !f->minimized && !f->fullscreen && !view_topmost(f) && wm_visible(f) && vo_of_view(f) == vo_of_view(v);
	return s->layers[other_here ? LAYER_WINDOWS : LAYER_OVERLAY];
}

void view_reparent(struct wh_view *v) {
	if (!v->tree || !ws_hidden) return;
	struct wlr_scene_tree *want = home_parent(v->server, v);
	if (v->tree->node.parent != want) wlr_scene_node_reparent(&v->tree->node, want);
}

void view_set_ontop(struct wh_view *v, bool on) {
	if (!v || v->ontop == on) return;
	v->ontop = on;
	struct wh_view *o;
	wl_list_for_each_reverse(o, &v->server->views, link) if (!o->fullscreen) view_reparent(o);      /* it, and its dialogs */
	if (!on && v->tree && !v->fullscreen) wlr_scene_node_raise_to_top(&v->tree->node);
	wm_raise_topmost(v->server);
}
static char ontop_app[128];                                /* asked before the window was there */
void wm_ontop_app(struct wh_server *s, const char *app_id, bool on) {
	struct wh_view *v;
	snprintf(ontop_app, sizeof ontop_app, "%s", on ? app_id : "");
	wl_list_for_each(v, &s->views, link) { const char *id = view_app_id(v); if (id && !strcmp(id, app_id)) { view_set_ontop(v, on); ontop_app[0] = 0; } }
}

static void reparent_all(struct wh_server *s) {
	struct wh_view *v;
	wl_list_for_each(v, &s->views, link) {
		view_reparent(v);
		if (!wm_visible(v)) {                              /* what is hidden cannot stay hovered or pressed */
			if (s->hover_view == v) s->hover_view = NULL;
			if (s->press_view == v) s->press_view = NULL;
		}
	}
}

static void refocus_on(struct wh_server *s, struct wh_output *vo) {
	struct wh_view *v;
	wl_list_for_each(v, &s->views, link)
		if (!v->minimized && wm_visible(v) && (!vo || vo_of_view(v) == vo)) { view_focus(v); return; }
	view_focus_topmost(s);
}

void wm_ws_switch(struct wh_server *s, struct wlr_output *wo, int n) {
	struct wh_output *vo = vo_of(s, wo ? wo : wm_active_output(s));
	if (!vo || n < 0 || n > 8 || vo->ws == n) return;
	vo->ws = n;
	reparent_all(s);
	refocus_on(s, vo);
	wm_retile(s);
	wm_publish(s);
	wlr_log(WLR_INFO, "%s: workspace %d", vo->wlr_output->name, n + 1);
}

/* a hidden window was asked for (taskbar click, activation): its monitor shows its workspace */
void wm_reveal(struct wh_view *v) {
	struct wh_server *s = v->server;
	struct wh_output *vo = vo_of_view(v);
	if (!vo) return;
	if (v->ws == WM_SCRATCH) vo->scratch = true;
	else vo->ws = v->ws;
	reparent_all(s);
	wm_retile(s);
	wm_publish(s);
}

/* a window became part of another monitor (dragged, sent, its monitor was unplugged) */
void wm_view_moved(struct wh_view *v) {
	struct wh_output *vo = vo_of_view(v);
	if (!vo) return;
	v->last_out = vo->wlr_output;
	v->ws = vo->ws;
	view_reparent(v);
}

void wm_assign_new(struct wh_view *v) {
	struct wh_output *vo = vo_of(v->server, wm_active_output(v->server));
	v->ws = vo ? vo->ws : 0;
	v->last_out = vo ? vo->wlr_output : NULL;
}

void wm_ws_move(struct wh_view *v, int n) {
	if (!v || !v->tree || n < 0 || n > 8) return;
	struct wh_server *s = v->server;
	v->ws = n;
	/* the workspace is on show on a monitor: the window goes there, so it stays visible */
	struct wh_output *o, *own = vo_of_view(v);
	wl_list_for_each(o, &s->outputs, link)
		if (o->ws == n && o != own && !v->floating) { view_move_to_output(v, o); break; }
	v->ws = n;
	view_reparent(v);
	if (!wm_visible(v)) refocus_on(s, own);
	wm_retile(s);
	wm_publish(s);
}

/* ---------- scratchpad ---------- */

void wm_scratch_toggle(struct wh_server *s) {
	struct wh_output *vo = vo_of(s, wm_active_output(s));
	if (!vo) return;
	vo->scratch = !vo->scratch;
	reparent_all(s);
	if (vo->scratch) {                                       /* focus the most recent scratchpad window here */
		struct wh_view *v;
		bool any = false;
		wl_list_for_each(v, &s->views, link)
			if (v->ws == WM_SCRATCH && !v->minimized && vo_of_view(v) == vo) { view_focus(v); any = true; break; }
		if (!any) vo->scratch = false, reparent_all(s);
	} else refocus_on(s, vo);
	wm_retile(s);
	wm_publish(s);
}

void wm_scratch_send(struct wh_view *v) {
	if (!v || !v->tree) return;
	struct wh_server *s = v->server;
	struct wh_output *vo = vo_of_view(v);
	if (!vo) return;
	if (v->ws == WM_SCRATCH) {                               /* back to the workspace this monitor shows */
		v->ws = vo->ws;
		v->floating = false;
		view_reparent(v);
		wm_retile(s);
		wm_publish(s);
		return;
	}
	struct wlr_box area = vo->usable;                        /* floating, 70% of the monitor, centred */
	int cw = area.width * 7 / 10 - 2 * FRAME_BORDER, ch = area.height * 7 / 10 - FRAME_TITLE - FRAME_BORDER;
	anim_slide_end(v);
	int ox = v->tree->node.x, oy = v->tree->node.y, ow = v->width, oh = v->height;
	v->floating = true;
	v->ws = WM_SCRATCH;
	wlr_scene_node_set_position(&v->tree->node, area.x + (area.width - cw - 2 * FRAME_BORDER) / 2,
		area.y + (area.height - ch - FRAME_TITLE - FRAME_BORDER) / 2);
	view_resize(v, cw, ch);
	anim_slide(v, ox, oy, ow, oh, cw, ch);
	if (!vo->scratch) {                                      /* sent away: it disappears until the scratchpad is shown */
		view_reparent(v);
		refocus_on(s, vo);
	}
	wm_retile(s);
	wm_publish(s);
}

/* ---------- which windows tile ---------- */

/* Wayhorn's own applications: real windows, tiled like any other program's (their dialogs are fixed-size or have a parent,
 * and stay floating by the rules below) */
static bool wayhorn_app(const char *id) {
	static const char *const apps[] = { "wayhorn-explorer", "wayhorn-controlpanel", "wayhorn-personalize", "wayhorn-wmp", "wayhorn-photos",
		"wayhorn-mail", "wayhorn-photobooth", "wayhorn-dvdmaker", "wayhorn-help", "wayhorn-cmd" };
	for (unsigned i = 0; i < sizeof apps / sizeof *apps; i++) if (!strcmp(id, apps[i])) return true;
	return false;
}

/* the shell's tools (Run, Shut Down, the taskbar's properties, the wizards...): floating, as small Vista dialogs */
static bool shell_tool(const char *id) {
	if (!id) return false;
	if (wayhorn_app(id)) return false;
	return !strncmp(id, "wayhorn-", 8);
}

bool wm_tileable(struct wh_view *v) {
	if (!wm.tiling || !v->tree || !v->ftl) return false;           /* ftl: mapped */
	if (v->floating || v->minimized || v->fullscreen || v->maximized || v->snapped || v->tile_dragging) return false;
	if (v->ws == WM_SCRATCH || !wm_visible(v)) return false;
	if (!v->force_tile) {
		if (view_is_fixed(v) || (shell_tool(view_app_id(v)) && !view_ie9_browser(v))) return false;   /* IE9 is a browser, not a shell tool */
		if (v->toplevel && v->toplevel->parent) return false;       /* a dialog of another window */
		if (v->xsurf && v->xsurf->parent) return false;
	}
	return true;
}

/* Hyprland's dwindle: window i takes its share of what is left, splitting the longer side */
#define RATIO(v) ((v)->ratio > 0.1 ? (v)->ratio : 0.5)

static void dwindle(struct wlr_box area, int n, struct wh_view **grp, struct wlr_box *out, int gap) {
	struct wlr_box r = { area.x + gap, area.y + gap, area.width - 2 * gap, area.height - 2 * gap };
	for (int i = 0; i < n; i++) {
		if (i == n - 1) { out[i] = r; grp[i]->split_len = 0; break; }
		struct wlr_box a = r, b = r;
		double ratio = RATIO(grp[i]);
		if (r.width >= r.height) {
			int w1 = (int)((r.width - gap) * ratio);
			a.width = w1; b.x = r.x + w1 + gap; b.width = r.width - w1 - gap;
			grp[i]->split_axis = 0; grp[i]->split_len = r.width;
		} else {
			int h1 = (int)((r.height - gap) * ratio);
			a.height = h1; b.y = r.y + h1 + gap; b.height = r.height - h1 - gap;
			grp[i]->split_axis = 1; grp[i]->split_len = r.height;
		}
		out[i] = a; r = b;
	}
}

static int by_order(const void *a, const void *b) {
	const struct wh_view *x = *(struct wh_view *const *)a, *y = *(struct wh_view *const *)b;
	return x->tile_order - y->tile_order;
}

/* the tiled windows that share a monitor with `f`, in layout order; returns their count */
static int group_of(struct wh_server *s, struct wh_view *f, struct wh_view **grp, struct wlr_box *area_out) {
	struct wlr_box area, a2;
	int cx = f->tree->node.x + (f->width + 2 * FRAME_BORDER) / 2, cy = f->tree->node.y + FRAME_TITLE;
	if (!usable_area_at(s, cx, cy, &area)) return 0;
	int gn = 0;
	struct wh_view *v;
	wl_list_for_each(v, &s->views, link) {
		if (!v->tile_order) v->tile_order = (int)v->seq;
		if (gn >= 64 || !wm_tileable(v)) continue;
		int x2 = v->tree->node.x + (v->width + 2 * FRAME_BORDER) / 2, y2 = v->tree->node.y + FRAME_TITLE;
		if (usable_area_at(s, x2, y2, &a2) && a2.x == area.x && a2.y == area.y) grp[gn++] = v;
	}
	qsort(grp, gn, sizeof *grp, by_order);
	if (area_out) *area_out = area;
	return gn;
}

static bool in_retile;

void wm_retile(struct wh_server *s) {
	if (!wm.tiling || in_retile) return;
	in_retile = true;
	struct wh_view *all[64], *v;
	int n = 0;
	wl_list_for_each(v, &s->views, link) {
		if (!v->tile_order) v->tile_order = (int)v->seq;
		if (n < 64 && wm_tileable(v)) all[n++] = v;
	}
	bool done[64] = { false };
	for (int i = 0; i < n; i++) {
		if (done[i]) continue;
		struct wh_view *grp[64];
		struct wlr_box area;
		int gn = group_of(s, all[i], grp, &area);
		for (int j = 0; j < n; j++) for (int k = 0; k < gn; k++) if (all[j] == grp[k]) done[j] = true;
		done[i] = true;
		if (!gn) continue;
		struct wlr_box cells[64];
		dwindle(area, gn, grp, cells, wm.gap);
		for (int k = 0; k < gn; k++) {
			struct wh_view *w = grp[k];
			int cw = cells[k].width - 2 * FRAME_BORDER, ch = cells[k].height - FRAME_TITLE - FRAME_BORDER;
			if (cw < 80) cw = 80;
			if (ch < 40) ch = 40;
			if (w->tree->node.x == cells[k].x && w->tree->node.y == cells[k].y && w->width == cw && w->height == ch) continue;
			anim_slide_end(w);
			int ox = w->tree->node.x, oy = w->tree->node.y, ow = w->width, oh = w->height;
			wlr_scene_node_set_position(&w->tree->node, cells[k].x, cells[k].y);
			view_resize(w, cw, ch);
			if (s->grab != GRAB_TILE) anim_slide(w, ox, oy, ow, oh, cw, ch);   /* while a divider is dragged the tiles follow the pointer at once */
		}
	}
	in_retile = false;
}

/* ---------- resizing tiles ---------- */

/* the split whose divider moves for a key / drag along `axis` (0 horizontal movement, 1 vertical) */
static struct wh_view *split_for(struct wh_server *s, struct wh_view *f, int axis) {
	struct wh_view *grp[64];
	int gn = group_of(s, f, grp, NULL), k = -1;
	for (int i = 0; i < gn; i++) if (grp[i] == f) k = i;
	if (k < 0) return NULL;
	/* the nearest divider along this axis among the splits that contain the window: its own, then the ones above */
	for (int j = k < gn - 1 ? k : gn - 2; j >= 0; j--)
		if (grp[j]->split_axis == axis) return grp[j];
	return NULL;
}

static void nudge(struct wh_view *split, double d) {
	double r = RATIO(split) + d;
	split->ratio = r < 0.15 ? 0.15 : r > 0.85 ? 0.85 : r;
}

void wm_resize_dir(struct wh_server *s, int dx, int dy) {
	struct wh_view *f = view_focused(s);
	if (!f || !wm_tileable(f)) return;
	struct wh_view *sp = split_for(s, f, dx ? 0 : 1);
	if (!sp) return;
	nudge(sp, 0.05 * (dx ? dx : dy));                        /* the divider moves the way the key points */
	wm_retile(s);
}

/* dragging a tile's edge or corner moves the divider along that side instead of turning the window into a floating one */
bool wm_tile_resize_begin(struct wh_server *s, struct wh_view *v, uint32_t edges) {
	if (!wm.tiling || !wm_tileable(v)) return false;
	bool horiz = edges & (WLR_EDGE_LEFT | WLR_EDGE_RIGHT), vert = edges & (WLR_EDGE_TOP | WLR_EDGE_BOTTOM);
	int axis = horiz && !vert ? 0 : vert && !horiz ? 1 : -1;
	if (axis >= 0) { if (!split_for(s, v, axis)) return false; }                 /* nothing on that side to move: resize it freely */
	else if (!split_for(s, v, 0) && !split_for(s, v, 1)) return false;
	s->grab = GRAB_TILE;
	s->tile_axis = axis;
	s->grabbed_view = v;
	s->grab_x = s->cursor->x; s->grab_y = s->cursor->y;
	return true;
}

void wm_tile_drag(struct wh_server *s, double dx, double dy) {
	struct wh_view *f = s->grabbed_view;
	if (!f) return;
	int axis = s->tile_axis >= 0 ? s->tile_axis : (dx < 0 ? -dx : dx) >= (dy < 0 ? -dy : dy) ? 0 : 1;
	struct wh_view *sp = split_for(s, f, axis);
	if (!sp || sp->split_len < 50) return;
	nudge(sp, (axis ? dy : dx) / sp->split_len);
	wm_retile(s);
}

/* ---------- toggles ---------- */

void wm_set_tiling(struct wh_server *s, bool on) {
	wm.tiling = on;
	wm_save();
	if (on) wm_retile(s);
	wlr_log(WLR_INFO, "tiling %s", on ? "on" : "off");
}

void wm_toggle_tiling(struct wh_server *s) { wm_set_tiling(s, !wm.tiling); }

void wm_toggle_follow(struct wh_server *s) {
	(void)s;
	wm.follow = !wm.follow;
	wm_save();
	wlr_log(WLR_INFO, "focus follows mouse %s", wm.follow ? "on" : "off");
}

void wm_toggle_floating(struct wh_view *v) {
	if (!v || !v->tree) return;
	v->floating = !v->floating;
	if (v->floating && wm.tiling) { /* floats at a modest size in the middle, so it reads as lifted off the layout */
		struct wlr_box area;
		int cx = v->tree->node.x + (v->width + 2 * FRAME_BORDER) / 2, cy = v->tree->node.y + FRAME_TITLE;
		if (usable_area_at(v->server, cx, cy, &area)) {
			int cw = area.width * 6 / 10 - 2 * FRAME_BORDER, ch = area.height * 6 / 10 - FRAME_TITLE - FRAME_BORDER;
			anim_slide_end(v);
			int ox = v->tree->node.x, oy = v->tree->node.y, ow = v->width, oh = v->height;
			wlr_scene_node_set_position(&v->tree->node, area.x + (area.width - cw - 2 * FRAME_BORDER) / 2,
				area.y + (area.height - ch - FRAME_TITLE - FRAME_BORDER) / 2);
			view_resize(v, cw, ch);
			anim_slide(v, ox, oy, ow, oh, cw, ch);
			wlr_scene_node_raise_to_top(&v->tree->node);
		}
	}
	wm_retile(v->server);
}

/* ---------- moving around ---------- */

/* the visible window nearest in a direction (dx,dy = -1/0/1) */
static struct wh_view *neighbour(struct wh_view *from, int dx, int dy, bool tiled_only) {
	struct wh_server *s = from->server;
	double fx = from->tree->node.x + (from->width + 2 * FRAME_BORDER) / 2.0, fy = from->tree->node.y + (from->height + FRAME_TITLE) / 2.0;
	struct wh_view *best = NULL, *v;
	double best_score = 1e18;
	wl_list_for_each(v, &s->views, link) {
		if (v == from || !v->tree || !v->ftl || v->minimized || !wm_visible(v)) continue;
		if (tiled_only && !wm_tileable(v)) continue;
		double cx = v->tree->node.x + (v->width + 2 * FRAME_BORDER) / 2.0, cy = v->tree->node.y + (v->height + FRAME_TITLE) / 2.0;
		double along = dx ? (cx - fx) * dx : (cy - fy) * dy, across = dx ? cy - fy : cx - fx;
		if (along <= 1) continue;
		double score = along + 2 * (across < 0 ? -across : across);
		if (score < best_score) { best_score = score; best = v; }
	}
	return best;
}

void wm_focus_dir(struct wh_server *s, int dx, int dy) {
	struct wh_view *f = view_focused(s);
	if (!f) return;
	struct wh_view *n = neighbour(f, dx, dy, false);
	if (n) view_focus(n);
}

void wm_swap_dir(struct wh_server *s, int dx, int dy) {
	struct wh_view *f = view_focused(s);
	if (!f || !wm_tileable(f)) return;
	struct wh_view *n = neighbour(f, dx, dy, true);
	if (!n) return;
	int t = f->tile_order; f->tile_order = n->tile_order; n->tile_order = t;
	wm_retile(s);
}

/* ---------- drag to swap (tiling) ---------- */

/* the tiled window under the pointer, other than the one being dragged */
static struct wh_view *tile_under(struct wh_server *s, struct wh_view *except) {
	struct wh_view *v;
	wl_list_for_each(v, &s->views, link) {
		if (v == except || !wm_tileable(v)) continue;
		int w = v->width + 2 * FRAME_BORDER, h = v->height + FRAME_TITLE + FRAME_BORDER;
		if (s->cursor->x >= v->tree->node.x && s->cursor->x < v->tree->node.x + w &&
				s->cursor->y >= v->tree->node.y && s->cursor->y < v->tree->node.y + h) return v;
	}
	return NULL;
}

void wm_grab_begin(struct wh_view *v, bool move) {
	if (!wm.tiling || !wm_tileable(v)) return;
	if (move) v->tile_dragging = true;              /* it follows the pointer; dropping on a tile swaps */
	else { v->floating = true; wm_retile(v->server); }   /* resizing by hand takes it out of the layout */
}

void wm_drag_update(struct wh_server *s) {
	struct wh_view *d = s->grabbed_view;
	if (!d || !d->tile_dragging) return;
	struct wh_view *t = tile_under(s, d);
	if (!t) { snap_cancel(s); return; }
	struct wlr_box b = { t->tree->node.x, t->tree->node.y, t->width + 2 * FRAME_BORDER, t->height + FRAME_TITLE + FRAME_BORDER };
	snap_preview_box(s, b);
}

void wm_drag_end(struct wh_server *s) {
	struct wh_view *d = s->grabbed_view;
	if (!d || !d->tile_dragging) return;
	d->tile_dragging = false;
	snap_cancel(s);
	struct wh_view *t = tile_under(s, d);
	if (t) { int o = d->tile_order; d->tile_order = t->tile_order; t->tile_order = o; }
	wm_view_moved(d);                                /* dropped on another monitor: it joins what that monitor shows */
	wm_retile(s);                                    /* dropped on a tile: they trade places; elsewhere: back into its slot */
}

/* ---------- window rules ---------- */

struct rule {
	char act[12];
	int a, b;                                        /* workspace; size / move numbers */
	char arg[64];                                    /* monitor name */
	regex_t cls, ttl;
	bool has_cls, has_ttl;
};
static struct rule rules[96];
static int n_rules;

static void rules_free(void) {
	for (int i = 0; i < n_rules; i++) {
		if (rules[i].has_cls) regfree(&rules[i].cls);
		if (rules[i].has_ttl) regfree(&rules[i].ttl);
	}
	n_rules = 0;
}

static bool rule_regex(const char *src, regex_t *out) {
	char buf[160];
	snprintf(buf, sizeof buf, "%s", src);
	buf[strcspn(buf, "\r\n")] = 0;
	for (int n = strlen(buf); n > 0 && buf[n - 1] == ' '; n--) buf[n - 1] = 0;
	return regcomp(out, buf, REG_EXTENDED | REG_ICASE | REG_NOSUB) == 0;
}

static void rules_load(void) {
	rules_free();
	rules_mtime = mtime_of("wm-rules");
	char p[600], line[320];
	conf_path(p, sizeof p, "wm-rules");
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (fgets(line, sizeof line, f) && n_rules < 96) {
		char *c = strchr(line, '#');
		if (c) *c = 0;
		struct rule r = {0};
		char *cls = strstr(line, "class="), *ttl = strstr(line, "title=");
		if (cls) { *cls = 0; cls += 6; }
		if (ttl) { *ttl = 0; ttl += 6; }
		char *cend = cls ? (ttl && ttl > cls ? ttl : NULL) : NULL;   /* a value runs up to the next key= (already cut) or the end */
		(void)cend;
		if (cls && !(r.has_cls = rule_regex(cls, &r.cls))) continue;
		if (ttl && !(r.has_ttl = rule_regex(ttl, &r.ttl))) { if (r.has_cls) regfree(&r.cls); continue; }
		if (!r.has_cls && !r.has_ttl) continue;
		/* the part before the first key= is "action [argument]" */
		char head[120];
		snprintf(head, sizeof head, "%s", line);
		char act[16] = "", arg[64] = "";
		if (sscanf(head, "%15s %63s", act, arg) < 1) { if (r.has_cls) regfree(&r.cls); if (r.has_ttl) regfree(&r.ttl); continue; }
		snprintf(r.act, sizeof r.act, "%s", act);
		if (!strcmp(act, "workspace")) r.a = atoi(arg) - 1;
		else if (!strcmp(act, "size")) { if (sscanf(arg, "%dx%d", &r.a, &r.b) != 2) r.a = 0; }
		else if (!strcmp(act, "move")) { if (sscanf(arg, "%d,%d", &r.a, &r.b) != 2) r.a = r.b = 0; }
		else if (!strcmp(act, "monitor")) snprintf(r.arg, sizeof r.arg, "%s", arg);
		rules[n_rules++] = r;
	}
	fclose(f);
}

/* Apply the rules to a window that is just being mapped (after view_place). True: it stays hidden (another workspace). */
bool wm_apply_rules(struct wh_view *v) {
	if (ontop_app[0] && view_app_id(v) && !strcmp(view_app_id(v), ontop_app)) { v->ontop = true; ontop_app[0] = 0; }
	struct wh_server *s = v->server;
	const char *cls = view_app_id(v) ? view_app_id(v) : "", *ttl = view_title(v) ? view_title(v) : "";
	int ws = -1, sw = 0, sh = 0, mx = 0, my = 0;
	bool center = false, has_move = false, scratch = false, fs = false, maxi = false, csd = false, framed = false;
	char mon[64] = "";
	for (int i = 0; i < n_rules; i++) {
		struct rule *r = &rules[i];
		if (r->has_cls && regexec(&r->cls, cls, 0, NULL, 0) != 0) continue;
		if (r->has_ttl && regexec(&r->ttl, ttl, 0, NULL, 0) != 0) continue;
		if (!strcmp(r->act, "float")) { v->floating = true; v->force_tile = false; }
		else if (!strcmp(r->act, "tile")) { v->floating = false; v->force_tile = true; }
		else if (!strcmp(r->act, "center")) center = true;
		else if (!strcmp(r->act, "scratch")) scratch = true;
		else if (!strcmp(r->act, "csd")) csd = true;                  /* the program draws its own frame: show only that one */
		else if (!strcmp(r->act, "framed")) framed = true;            /* ...or: give it our frame even if it is on the built-in list */
		else if (!strcmp(r->act, "fullscreen")) fs = true;
		else if (!strcmp(r->act, "maximize")) maxi = true;
		else if (!strcmp(r->act, "workspace") && r->a >= 0 && r->a <= 8) ws = r->a;
		else if (!strcmp(r->act, "size") && r->a > 0) { sw = r->a; sh = r->b; }
		else if (!strcmp(r->act, "move")) { has_move = true; mx = r->a; my = r->b; }
		else if (!strcmp(r->act, "monitor")) snprintf(mon, sizeof mon, "%s", r->arg);
	}
	{ /* programs known to draw their own title bar (Steam, Discord and Vesktop, Spotify) show only that, unless a rule says "framed" */
		static const char *own[] = { "steam", "vesktop", "discord", "spotify" };
		for (size_t i = 0; i < sizeof own / sizeof *own; i++) if (!strcasecmp(cls, own[i])) csd = true;
		if (!framed && view_firefox_own_frame(v)) csd = v->own_glass = true;
		if (csd && !framed && !view_is_fixed(v)) view_set_noframe(v, true);
	}
	struct wh_output *vo = NULL;
	if (mon[0]) {
		struct wh_output *o;
		wl_list_for_each(o, &s->outputs, link) if (!strcmp(o->wlr_output->name, mon)) vo = o;
		if (vo && vo != vo_of_view(v)) view_move_to_output(v, vo);
	}
	vo = vo_of_view(v);
	if (sw > 0 && vo) {
		v->width = sw; v->height = sh;
		view_resize(v, sw, sh);
		view_frame_update(v);
		center = center || !has_move;                         /* a sized window is centred unless told where */
	}
	if (vo && (center || has_move)) {
		struct wlr_box a = vo->usable;
		int fw = v->width + 2 * FRAME_BORDER, fh = v->height + FRAME_TITLE + FRAME_BORDER;
		int x = has_move ? a.x + mx : a.x + (a.width - fw) / 2, y = has_move ? a.y + my : a.y + (a.height - fh) / 2;
		wlr_scene_node_set_position(&v->tree->node, x, y);
	}
	if (ws >= 0) {                                            /* opens on that workspace; you stay where you are */
		v->ws = ws;
		struct wh_output *o, *show = NULL;
		wl_list_for_each(o, &s->outputs, link) if (o->ws == ws) show = o;
		if (show && show != vo_of_view(v)) view_move_to_output(v, show);
		v->ws = ws;
	}
	if (scratch) wm_scratch_send(v);
	if (maxi) view_set_maximized(v, true);
	if (fs) view_set_fullscreen(v, true);
	view_reparent(v);
	return !wm_visible(v);
}

/* ---------- housekeeping ---------- */

void wm_init(struct wh_server *s) {
	ws_hidden = wlr_scene_tree_create(&s->scene->tree);
	wlr_scene_node_set_enabled(&ws_hidden->node, false);
	wm_load();
	rules_load();
}

/* forced reload of the settings (the taskbar menu changes the file) */
void wm_reload(struct wh_server *s) {
	bool was = wm.tiling;
	wm_load();
	if (wm.tiling && !was) wm_retile(s);
}

/* picks up edits of the files made outside, and notices windows that moved to another monitor */
void wm_poll(struct wh_server *s) {
	static time_t last;
	time_t now = time(NULL);
	if (now != last) {
		last = now;
		if (mtime_of("wm") != conf_mtime) wm_reload(s);
		if (mtime_of("wm-rules") != rules_mtime) rules_load();
	}
	/* a window that ended up on another monitor (dragged there) belongs to what that monitor shows */
	bool changed = false;
	struct wh_view *v;
	wl_list_for_each(v, &s->views, link) {
		if (!v->tree || !v->ftl || v == s->grabbed_view || v->tile_dragging) continue;
		struct wh_output *vo = vo_of_view(v);
		if (!vo) continue;
		if (!v->last_out) v->last_out = vo->wlr_output;
		else if (v->last_out != vo->wlr_output) { wm_view_moved(v); changed = true; }
	}
	if (changed) { wm_retile(s); wm_publish(s); }
}
