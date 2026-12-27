/* Alt+Tab, as Windows 7 draws it: a sheet of glass in the middle of the screen, the selected window's title on top, a grid of
 * window thumbnails (most recently used first, minimized ones included) with each app's icon on the thumbnail's corner, and the
 * Desktop as the last item. Alt+Tab opens it on the previous window and moves on, Shift goes back, the arrows move in the grid,
 * letting go of Alt picks, Escape cancels; the pointer highlights and a click picks. Win+Tab is Flip 3D (flip3d.c).
 * The thumbnails are live (a window that draws updates its own, at most every 50 ms), and Aero Peek follows the selection: once it
 * rests for half a second only the selected window shows and the others turn to glass (on the Desktop item they all do).
 * Sizes are measured on Windows 7 at 96 dpi: 145 x 78 px cells, at most 7 a row. */
#include <math.h>
#include <time.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "wayhorn.h"

#define CELL_W   145
#define CELL_H    78
#define THUMB_W  120           /* a thumbnail fits in this box, keeping the window's shape */
#define THUMB_H   64
#define ICON      32           /* the app icon on the thumbnail's bottom-right corner */
#define PAD_X     16
#define TITLE_H   48           /* the title strip above the grid */
#define PAD_B     16
#define MAX_COLS   7
#define MAXI      64
#define PEEK_MS  500           /* how long the selection rests before Aero Peek shows it */
#define LIVE_MS   50           /* a thumbnail is refreshed at most this often */

struct item {
	struct wh_view *view;      /* NULL for the Desktop */
	int x, y;                  /* the cell, in panel coordinates */
	struct wlr_scene_buffer *pv, *icon;   /* the thumbnail and the app icon on its corner */
	int64_t last_ms;           /* the thumbnail's last refresh */
};

static struct {
	bool active;
	struct wh_server *s;
	struct wlr_scene_tree *tree, *boxes;   /* boxes: the selection and hover highlights, between the glass and the thumbnails */
	struct wlr_scene_buffer *sel, *hov, *title;
	struct item it[MAXI];
	int n, sel_i, hover_i, cols, px, py, pw, ph;
	struct wl_event_source *peek_timer;
	bool peeking;
} A;

static int64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

/* Aero Peek on the selected item */
static void peek_apply(void) {
	if (A.sel_i < 0 || A.sel_i >= A.n) return;
	struct wh_view *v = A.it[A.sel_i].view;
	if (!v) peek_desktop(A.s);
	else if (v->minimized) peek_clear(A.s);     /* nothing on screen to show */
	else peek_view(A.s, v);
	A.peeking = true;
}
static int on_peek_timer(void *data) { (void)data; if (A.active) peek_apply(); return 0; }
static void peek_restart(void) {
	if (A.peeking) { peek_apply(); return; }                      /* already peeking: follow the selection at once */
	if (!A.peek_timer) A.peek_timer = wl_event_loop_add_timer(wl_display_get_event_loop(A.s->display), on_peek_timer, NULL);
	wl_event_source_timer_update(A.peek_timer, PEEK_MS);
}
static void peek_stop(void) {
	if (A.peek_timer) wl_event_source_timer_update(A.peek_timer, 0);
	if (A.peeking) { A.peeking = false; peek_clear(A.s); }
}

bool alttab_active(struct wh_server *s) { (void)s; return A.active; }

static void close_alttab(void) {
	if (A.s) peek_stop();
	if (A.tree) wlr_scene_node_destroy(&A.tree->node);
	A.tree = A.boxes = NULL; A.sel = A.hov = A.title = NULL;
	A.active = false; A.n = 0;
}

static const char *item_title(int i) {
	if (!A.it[i].view) return "Desktop";
	const char *t = view_title(A.it[i].view);
	return t && *t ? t : (view_app_id(A.it[i].view) ? view_app_id(A.it[i].view) : "");
}

static void place_box(struct wlr_scene_buffer **node, int i, bool hover) {
	if (*node) { wlr_scene_node_destroy(&(*node)->node); *node = NULL; }
	if (i < 0 || i >= A.n) return;
	struct wlr_buffer *b = frame_alttab_selection(CELL_W - 4, CELL_H - 4, hover);
	if (!b) return;
	*node = wlr_scene_buffer_create(A.boxes, b);
	wlr_buffer_drop(b);
	wlr_scene_node_set_position(&(*node)->node, A.it[i].x + 2, A.it[i].y + 2);
}

static void update(void) {
	place_box(&A.sel, A.sel_i, false);
	place_box(&A.hov, A.hover_i != A.sel_i ? A.hover_i : -1, true);
	int tw = frame_label_update_glow(A.title, item_title(A.sel_i), 11, A.pw - 2 * PAD_X);   /* as Windows 7: black with the title glow */
	wlr_scene_node_set_position(&A.title->node, (A.pw - tw) / 2, (TITLE_H - 18) / 2 + 2);
}
static void select_item(int i) {
	if (i == A.sel_i) return;
	A.sel_i = i;
	update();
	peek_restart();
}

static void pick(void) {
	struct wh_server *s = A.s;
	struct wh_view *v = A.n ? A.it[A.sel_i].view : NULL;
	bool desk = A.n && !v;
	close_alttab();
	if (desk) { if (!s->desktop_shown) input_toggle_show_desktop(s); }
	else if (v) view_focus(v);                          /* also brings a minimized window back */
}

/* fit the thumbnail of a sw x sh image in its cell, and the icon on its corner */
static void place_thumb(struct item *it, int sw, int sh) {
	double sc = fmin((double)THUMB_W / sw, (double)THUMB_H / sh);
	int tw = (int)fmax(1, sw * sc), th = (int)fmax(1, sh * sc);
	int tx = it->x + (CELL_W - tw) / 2, ty = it->y + (CELL_H - th) / 2 - 2;
	wlr_scene_buffer_set_dest_size(it->pv, tw, th);
	wlr_scene_node_set_position(&it->pv->node, tx, ty);
	if (it->icon) wlr_scene_node_set_position(&it->icon->node, tx + tw - ICON + 6, ty + th - ICON + 6);   /* overhangs the corner a little */
}

static void add_thumb(int i, struct wlr_buffer *snap, int sw, int sh, const char *app_id, const char *title) {
	struct item *it = &A.it[i];
	it->pv = wlr_scene_buffer_create(A.tree, snap);
	struct wlr_buffer *ib = frame_app_icon(app_id, title, ICON);
	if (ib) { it->icon = wlr_scene_buffer_create(A.tree, ib); wlr_buffer_drop(ib); }
	it->last_ms = now_ms();
	place_thumb(it, sw, sh);
}

static void open_alttab(struct wh_server *s, bool reverse) {
	close_alttab();
	A.s = s;
	struct wh_view *v;
	wl_list_for_each(v, &s->views, link) {                /* front = most recently used */
		if (A.n >= MAXI - 1) break;
		if (!v->ftl || !(wm_visible(v) || v->minimized)) continue;
		A.it[A.n++].view = v;
	}
	if (A.n == 0) return;
	A.it[A.n++].view = NULL;                               /* the Desktop, last */

	/* the monitor with the focused window, else the pointer's */
	struct wh_view *fv = view_focused(s);
	struct wlr_output *wo = fv && fv->tree ? wlr_output_layout_output_at(s->output_layout, fv->tree->node.x + fv->width / 2.0, fv->tree->node.y + fv->height / 2.0) : NULL;
	if (!wo) wo = wlr_output_layout_output_at(s->output_layout, s->cursor->x, s->cursor->y);
	if (!wo) return;
	struct wlr_box ob;
	wlr_output_layout_get_box(s->output_layout, wo, &ob);

	int fit = (int)((ob.width * 0.92 - 2 * PAD_X) / CELL_W);
	A.cols = A.n < MAX_COLS ? A.n : MAX_COLS;
	if (A.cols > fit) A.cols = fit > 1 ? fit : 1;
	int rows = (A.n + A.cols - 1) / A.cols;
	A.pw = A.cols * CELL_W + 2 * PAD_X;
	A.ph = TITLE_H + rows * CELL_H + PAD_B;
	A.px = ob.x + (ob.width - A.pw) / 2;
	A.py = ob.y + (ob.height - A.ph) / 2;

	A.tree = wlr_scene_tree_create(s->layers[LAYER_OVERLAY]);
	wlr_scene_node_set_position(&A.tree->node, A.px, A.py);
	/* the same glass as a window frame (Windows 7 draws the switcher with it): the blur at the frames' strength, their tint
	   (Window Color and Appearance), the screen-fixed reflection streaks, the dark and light outline with rounded corners */
	float tint[4], dark[4], light[4], texture, blur_k;
	glass_style(tint, dark, light, &texture, &blur_k);
	const int R = FRAME_RADIUS;
	struct wlr_scene_blur *blur = wlr_scene_blur_create(A.tree, A.pw, A.ph);
	wlr_scene_blur_set_corner_radius(blur, R);
	wlr_scene_blur_set_alpha(blur, blur_k);
	struct wlr_scene_rect *bg = wlr_scene_rect_create(A.tree, A.pw, A.ph, tint);
	wlr_scene_rect_set_corner_radius(bg, R);
	struct wlr_scene_buffer *refl = wlr_scene_buffer_create(A.tree, frame_reflection_buffer());
	wlr_scene_buffer_set_corner_radius(refl, R);
	glass_reflection_place(s, refl, A.px, A.py, A.pw, A.ph, texture);
	{
		struct { int x, y, w, h; } d[4] = { { R, 0, A.pw - 2 * R, 1 }, { R, A.ph - 1, A.pw - 2 * R, 1 }, { 0, R, 1, A.ph - 2 * R }, { A.pw - 1, R, 1, A.ph - 2 * R } };
		struct { int x, y, w, h; } l[4] = { { R, 1, A.pw - 2 * R, 1 }, { R, A.ph - 2, A.pw - 2 * R, 1 }, { 1, R, 1, A.ph - 2 * R }, { A.pw - 2, R, 1, A.ph - 2 * R } };
		for (int i = 0; i < 4; i++) {
			struct wlr_scene_rect *e = wlr_scene_rect_create(A.tree, d[i].w, d[i].h, dark); wlr_scene_node_set_position(&e->node, d[i].x, d[i].y);
			e = wlr_scene_rect_create(A.tree, l[i].w, l[i].h, light); wlr_scene_node_set_position(&e->node, l[i].x, l[i].y);
			struct wlr_buffer *cb = frame_corner_buffer(i, R, dark, light);
			if (cb) { struct wlr_scene_buffer *c = wlr_scene_buffer_create(A.tree, cb); wlr_buffer_drop(cb);
				wlr_scene_node_set_position(&c->node, (i & 1) ? A.pw - R : 0, (i & 2) ? A.ph - R : 0); }
		}
	}
	A.boxes = wlr_scene_tree_create(A.tree);
	A.title = wlr_scene_buffer_create(A.tree, NULL);

	for (int i = 0; i < A.n; i++) {
		A.it[i].pv = A.it[i].icon = NULL;
		A.it[i].x = PAD_X + (i % A.cols) * CELL_W;
		A.it[i].y = TITLE_H + (i / A.cols) * CELL_H;
		int sw = 0, sh = 0;
		struct wlr_buffer *snap = A.it[i].view ? view_snapshot(A.it[i].view, &sw, &sh)
		                                       : desktop_snapshot(s, ob.x, ob.y, ob.width, ob.height);
		if (!A.it[i].view) { sw = ob.width; sh = ob.height; }
		if (snap && sw > 0 && sh > 0) add_thumb(i, snap, sw, sh, A.it[i].view ? view_app_id(A.it[i].view) : "wayhorn-showdesktop", A.it[i].view ? view_title(A.it[i].view) : NULL);
		else if (A.it[i].view) {                           /* nothing to show (never drawn yet): the icon, large */
			struct wlr_buffer *ib = frame_app_icon(view_app_id(A.it[i].view), view_title(A.it[i].view), 48);
			if (ib) { struct wlr_scene_buffer *ic = wlr_scene_buffer_create(A.tree, ib); wlr_buffer_drop(ib);
				wlr_scene_node_set_position(&ic->node, A.it[i].x + (CELL_W - 48) / 2, A.it[i].y + (CELL_H - 48) / 2); }
		}
		if (snap) wlr_buffer_drop(snap);                   /* the scene buffer keeps its own lock */
	}
	A.active = true;
	A.hover_i = -1;
	A.sel_i = A.n > 2 ? (reverse ? A.n - 2 : 1) : 0;      /* the previous window (the Desktop counts only when it is all there is) */
	A.peeking = false;
	update();
	peek_restart();
}

static uint32_t held = WLR_MODIFIER_ALT;
uint32_t alttab_mod(void) { return held; }
void alttab_open_held(struct wh_server *s, uint32_t mod) {
	bool was = A.active; alttab_open(s, false);
	if (!was) held = mod;
}
void alttab_open(struct wh_server *s, bool reverse) {
	if (s->locked || flip3d_active(s)) return;
	if (!A.active) { held = WLR_MODIFIER_ALT; open_alttab(s, reverse); return; }
	alttab_key(s, XKB_KEY_Tab, reverse ? WLR_MODIFIER_SHIFT : 0);
}

void alttab_key(struct wh_server *s, xkb_keysym_t sym, uint32_t mods) {
	(void)s;
	if (!A.active || A.n == 0) return;
	int i = A.sel_i;
	switch (sym) {
	case XKB_KEY_Escape: close_alttab(); return;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: case XKB_KEY_space: pick(); return;
	case XKB_KEY_Tab: i = (mods & WLR_MODIFIER_SHIFT) ? (i + A.n - 1) % A.n : (i + 1) % A.n; break;
	case XKB_KEY_ISO_Left_Tab: case XKB_KEY_Left: i = (i + A.n - 1) % A.n; break;
	case XKB_KEY_Right: i = (i + 1) % A.n; break;
	case XKB_KEY_Up: if (i - A.cols >= 0) i -= A.cols; break;
	case XKB_KEY_Down: if (i + A.cols < A.n) i += A.cols; break;
	case XKB_KEY_Home: i = 0; break;
	case XKB_KEY_End: i = A.n - 1; break;
	default: return;
	}
	select_item(i);
}

void alttab_alt_released(struct wh_server *s) {
	(void)s;
	if (A.active) pick();
}

static int item_at(double lx, double ly) {
	int x = (int)(lx - A.px), y = (int)(ly - A.py);
	for (int i = 0; i < A.n; i++)
		if (x >= A.it[i].x && x < A.it[i].x + CELL_W && y >= A.it[i].y && y < A.it[i].y + CELL_H) return i;
	return -1;
}

bool alttab_pointer(struct wh_server *s, double lx, double ly, bool click) {
	(void)s;
	if (!A.active) return false;
	int i = item_at(lx, ly);
	if (click) {
		if (i >= 0) { A.sel_i = i; pick(); }
		else if (lx < A.px || ly < A.py || lx >= A.px + A.pw || ly >= A.py + A.ph) close_alttab();   /* outside the glass cancels */
		return true;
	}
	if (i != A.hover_i) {                                      /* Windows 7: pointing at a thumbnail selects it (and peeks it) */
		A.hover_i = i;
		if (i >= 0) select_item(i); else update();
	}
	return false;                                             /* moving the pointer still moves the pointer */
}

void alttab_view_gone(struct wh_server *s, struct wh_view *v) {
	(void)s;
	if (!A.active) return;
	for (int i = 0; i < A.n; i++) if (A.it[i].view == v) { close_alttab(); return; }   /* its thumbnail would point at nothing */
}

/* a window drew something new: its thumbnail follows (at most every LIVE_MS) */
void alttab_view_committed(struct wh_view *v) {
	if (!A.active) return;
	for (int i = 0; i < A.n; i++) {
		struct item *it = &A.it[i];
		if (it->view != v || !it->pv) continue;
		int64_t t = now_ms();
		if (t - it->last_ms < LIVE_MS) return;
		int sw = 0, sh = 0;
		struct wlr_buffer *snap = view_snapshot(v, &sw, &sh);
		if (!snap) return;
		if (sw > 0 && sh > 0) { wlr_scene_buffer_set_buffer(it->pv, snap); place_thumb(it, sw, sh); it->last_ms = t; }
		wlr_buffer_drop(snap);
		return;
	}
}

