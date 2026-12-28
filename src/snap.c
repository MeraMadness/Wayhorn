/* Aero Snap: drag a window to the left/right edge to tile it to that half, or to the
 * top edge to maximize it. A glass preview rectangle shows where it will land. */
#include <math.h>
#include <time.h>

#include "wayhorn.h"

/* the preview grows from where the dragged window is (or from the previous preview) to its target in ~130 ms */
static struct {
	struct wl_event_source *timer;
	struct wh_server *s;
	struct wlr_box from, to, cur;
	bool have_cur;
	int64_t t0;
	struct wlr_scene_blur *blur;
	struct wlr_scene_rect *rect, *rim;
} PV;

static int64_t pv_now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void pv_apply(struct wlr_box b) {
	if (!PV.s || !PV.s->snap_tree || b.width < 1 || b.height < 1) return;
	PV.cur = b; PV.have_cur = true;
	wlr_scene_node_set_position(&PV.s->snap_tree->node, b.x, b.y);
	if (PV.blur) wlr_scene_blur_set_size(PV.blur, b.width, b.height);
	if (PV.rect) wlr_scene_rect_set_size(PV.rect, b.width, b.height);
	if (PV.rim) wlr_scene_rect_set_size(PV.rim, b.width, 2);
}

static int pv_tick(void *data) {
	(void)data;
	double t = (pv_now() - PV.t0) / 130.0;
	if (t >= 1) { pv_apply(PV.to); return 0; }
	double e = 1 - pow(1 - t, 3);                       /* ease out */
#define LERP(f) (int)(PV.from.f + (PV.to.f - PV.from.f) * e)
	pv_apply((struct wlr_box){ LERP(x), LERP(y), LERP(width), LERP(height) });
#undef LERP
	wl_event_source_timer_update(PV.timer, output_frame_interval_ms());
	return 0;
}

/* the target frame box for a snap side (see view_snap) inside the usable area */
void snap_box(struct wlr_box area, int side, struct wlr_box *out) {
	int hw = area.width / 2, hh = area.height / 2;
	*out = area;
	switch (side) {
	case 1: out->width = hw; break;
	case 2: out->x += hw; out->width = area.width - hw; break;
	case 4: out->width = hw; out->height = hh; break;
	case 5: out->x += hw; out->width = area.width - hw; out->height = hh; break;
	case 6: out->width = hw; out->y += hh; out->height = area.height - hh; break;
	case 7: out->x += hw; out->width = area.width - hw; out->y += hh; out->height = area.height - hh; break;
	default: break; /* 3: whole area */
	}
}

static void hide_preview(struct wh_server *s) {
	if (PV.timer) wl_event_source_timer_update(PV.timer, 0);
	PV.blur = NULL; PV.rect = NULL; PV.rim = NULL; PV.have_cur = false;
	if (s->snap_tree) { wlr_scene_node_destroy(&s->snap_tree->node); s->snap_tree = NULL; }
	s->snap_side = 0;
}

static void show_preview(struct wh_server *s, int side, struct wlr_box area) {
	struct wlr_box start = { 0 };
	bool animate = false;
	if (PV.have_cur) { start = PV.cur; animate = true; }                         /* switching sides: slide from the last preview */
	else if (s->grabbed_view && s->grabbed_view->tree) {                         /* first one: grow out of the window */
		struct wh_view *gv = s->grabbed_view;
		start = (struct wlr_box){ gv->tree->node.x + 6, gv->tree->node.y + 6, gv->width + 2 * FRAME_BORDER - 12, gv->height + FRAME_TITLE + FRAME_BORDER - 12 };
		animate = true;
	}
	hide_preview(s);
	struct wlr_box b;
	snap_box(area, side, &b);
	b.x += 6; b.y += 6; b.width -= 12; b.height -= 12;

	/* in the window layer, directly under the dragged window (it stays visible on top) */
	s->snap_tree = wlr_scene_tree_create(s->layers[LAYER_WINDOWS]);
	wlr_scene_node_set_position(&s->snap_tree->node, b.x, b.y);
	struct wlr_scene_blur *blur = wlr_scene_blur_create(s->snap_tree, b.width, b.height);
	wlr_scene_blur_set_corner_radius(blur, 8);
	static const float tint[4] = { 0.16f, 0.30f, 0.48f, 0.38f };
	struct wlr_scene_rect *r = wlr_scene_rect_create(s->snap_tree, b.width, b.height, tint);
	wlr_scene_rect_set_corner_radius(r, 8);
	/* a brighter rim so the preview reads on any wallpaper */
	static const float rim[4] = { 0.55f, 0.75f, 1.0f, 0.55f };
	struct wlr_scene_rect *top = wlr_scene_rect_create(s->snap_tree, b.width, 2, rim);
	PV.s = s; PV.blur = blur; PV.rect = r; PV.rim = top;
	if (!PV.timer) PV.timer = wl_event_loop_add_timer(wl_display_get_event_loop(s->display), pv_tick, NULL);
	if (animate && start.width > 0 && start.height > 0) {
		PV.from = start; PV.to = b; PV.t0 = pv_now();
		pv_apply(start);
		wl_event_source_timer_update(PV.timer, 1);
	} else { PV.to = b; pv_apply(b); }
	if (s->grabbed_view && s->grabbed_view->tree) wlr_scene_node_reparent(&s->snap_tree->node, s->grabbed_view->tree->node.parent);   /* an always-on-top window lives in another layer */
	if (s->grabbed_view && s->grab == GRAB_MOVE && s->grabbed_view->tree)
		wlr_scene_node_place_below(&s->snap_tree->node, &s->grabbed_view->tree->node);
	s->snap_side = side;
}

/* the tiling drag-to-swap highlight: a glass rectangle over the tile that would trade places */
void snap_preview_box(struct wh_server *s, struct wlr_box b) {
	hide_preview(s);
	b.x += 6; b.y += 6; b.width -= 12; b.height -= 12;
	s->snap_tree = wlr_scene_tree_create(s->layers[LAYER_WINDOWS]);
	wlr_scene_node_set_position(&s->snap_tree->node, b.x, b.y);
	struct wlr_scene_blur *blur = wlr_scene_blur_create(s->snap_tree, b.width, b.height);
	wlr_scene_blur_set_corner_radius(blur, 8);
	static const float tint[4] = { 0.16f, 0.30f, 0.48f, 0.38f };
	struct wlr_scene_rect *r = wlr_scene_rect_create(s->snap_tree, b.width, b.height, tint);
	wlr_scene_rect_set_corner_radius(r, 8);
	if (s->grabbed_view && s->grabbed_view->tree) {
		wlr_scene_node_reparent(&s->snap_tree->node, s->grabbed_view->tree->node.parent);
		wlr_scene_node_place_below(&s->snap_tree->node, &s->grabbed_view->tree->node);
	}
	s->snap_side = 0;   /* not an Aero Snap target: releasing must not snap */
}

void snap_drag_update(struct wh_server *s) {
	if (s->grab != GRAB_MOVE || !s->grabbed_view) { hide_preview(s); return; }
	if (s->grabbed_view->tile_dragging) return;   /* tiling: the edges are not snap targets, the tiles are swap targets */
	struct wlr_box area;
	if (!usable_area_at(s, s->cursor->x, s->cursor->y, &area)) { hide_preview(s); return; }
	int side = 0;
	const int corner = 90; /* near a corner of the screen edge: quarter tile instead of half */
	bool at_l = s->cursor->x <= area.x + 3, at_r = s->cursor->x >= area.x + area.width - 4;
	bool at_t = s->cursor->y <= area.y + 3, at_b = s->cursor->y >= area.y + area.height - 4;
	/* an edge where another monitor continues is just the way across, not somewhere to snap */
	if (at_l && wlr_output_layout_output_at(s->output_layout, area.x - 2, s->cursor->y)) at_l = false;
	if (at_r && wlr_output_layout_output_at(s->output_layout, area.x + area.width + 1, s->cursor->y)) at_r = false;
	if (at_t && wlr_output_layout_output_at(s->output_layout, s->cursor->x, area.y - 2)) at_t = false;
	if (at_l || at_r) {
		bool top = s->cursor->y <= area.y + corner, bot = s->cursor->y >= area.y + area.height - corner;
		side = at_l ? (top ? 4 : bot ? 6 : 1) : (top ? 5 : bot ? 7 : 2);
	} else if (at_t || at_b) {
		bool left = s->cursor->x <= area.x + corner, right = s->cursor->x >= area.x + area.width - corner;
		if (at_t) side = left ? 4 : right ? 5 : 3;
		else side = left ? 6 : right ? 7 : 0; /* the bottom edge itself does nothing */
	}
	if (side == s->snap_side) return;
	if (side == 0) hide_preview(s);
	else show_preview(s, side, area);
}

void snap_cancel(struct wh_server *s) { hide_preview(s); }

void snap_drag_end(struct wh_server *s) {
	int side = s->snap_side;
	struct wh_view *v = s->grabbed_view;
	hide_preview(s);
	if (!v || !side) return;
	if (side == 3) view_set_maximized(v, true);
	else view_snap(v, side);
}

/* developer hook (compositor socket): show the preview for a side without dragging */
void snap_debug_preview(struct wh_server *s, int side) {
	struct wlr_box area;
	if (side == 0) { hide_preview(s); return; }
	if (usable_area_at(s, s->cursor->x, s->cursor->y, &area)) show_preview(s, side, area);
}
