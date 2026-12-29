#include <time.h>
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#else                                    /* musl (Alpine) has no execinfo: no stack traces there */
static inline int backtrace(void **b, int n) { (void)b; (void)n; return 0; }
static inline void backtrace_symbols_fd(void *const *b, int n, int fd) { (void)b; (void)n; (void)fd; }
#endif
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include <linux/input-event-codes.h>

#include <wlr/interfaces/wlr_keyboard.h>

#include "wayhorn.h"
#include "../shell/ui.h"

#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>

/* ---- drag and drop (files into Telegram, Firefox tabs, ...), primary selection, cursor shapes ---- */
static struct wh_server *g_in;
static struct wlr_scene_tree *drag_icon_tree;
static struct wl_listener l_req_drag, l_start_drag, l_icon_destroy, l_req_primary, l_shape;

static void drag_icon_move(void) {
	if (drag_icon_tree) wlr_scene_node_set_position(&drag_icon_tree->node, (int)g_in->cursor->x, (int)g_in->cursor->y);
}

static void on_icon_destroy(struct wl_listener *l, void *data) {
	(void)l; (void)data;
	drag_icon_tree = NULL;   /* the scene node was destroyed with the icon by wlroots itself: do not touch it */
	wl_list_remove(&l_icon_destroy.link);
}

static void on_req_start_drag(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_seat_request_start_drag_event *e = data;
	if (wlr_seat_validate_pointer_grab_serial(g_in->seat, e->origin, e->serial))
		wlr_seat_start_pointer_drag(g_in->seat, e->drag, e->serial);
	else if (e->drag->source)
		wlr_data_source_destroy(e->drag->source);
}

static void on_start_drag(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_drag *drag = data;
	if (!drag->icon) return;
	drag_icon_tree = wlr_scene_drag_icon_create(g_in->layers[LAYER_OVERLAY], drag->icon);
	l_icon_destroy.notify = on_icon_destroy;
	wl_signal_add(&drag->icon->events.destroy, &l_icon_destroy);
	drag_icon_move();
}

static void on_req_primary(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_seat_request_set_primary_selection_event *e = data;
	wlr_seat_set_primary_selection(g_in->seat, e->source, e->serial);
}

static void on_shape(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_cursor_shape_manager_v1_request_set_shape_event *e = data;
	if (e->seat_client == g_in->seat->pointer_state.focused_client)
		wlr_cursor_set_xcursor(g_in->cursor, g_in->xcursor_mgr, wlr_cursor_shape_v1_name(e->shape));
}

/* ---- games: relative pointer motion and pointer lock / confinement ---- */
static struct wlr_pointer_constraints_v1 *constraints;
static struct wlr_relative_pointer_manager_v1 *relative_mgr;
static struct wlr_pointer_constraint_v1 *active_constraint;
static struct wl_listener l_new_constraint;
struct wh_constraint { struct wlr_pointer_constraint_v1 *c; struct wl_listener destroy; };

static void constraint_set(struct wlr_pointer_constraint_v1 *c) {
	if (active_constraint == c) return;
	if (active_constraint) wlr_pointer_constraint_v1_send_deactivated(active_constraint);
	active_constraint = c;
	if (c) wlr_pointer_constraint_v1_send_activated(c);
}

static void on_constraint_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_constraint *vc = wl_container_of(l, vc, destroy);
	if (active_constraint == vc->c) active_constraint = NULL;
	wl_list_remove(&vc->destroy.link);
	free(vc);
}

static void on_new_constraint(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_pointer_constraint_v1 *c = data;
	struct wh_constraint *vc = calloc(1, sizeof *vc);
	vc->c = c;
	vc->destroy.notify = on_constraint_destroy;
	wl_signal_add(&c->events.destroy, &vc->destroy);
	if (g_in->seat->pointer_state.focused_surface == c->surface) constraint_set(c);   /* a game asks while the pointer is on it */
}

/* the constraint that goes with the surface under the pointer (a lock only holds while the pointer is there) */
static void constraint_follow(struct wlr_surface *surface) {
	struct wlr_pointer_constraint_v1 *c = surface && constraints ?
		wlr_pointer_constraints_v1_constraint_for_surface(constraints, surface, g_in->seat) : NULL;
	constraint_set(c);
}

/* relative motion for the clients that asked for it, and what the cursor itself may do under a constraint */
static void pointer_motion_filter(struct wlr_pointer_motion_event *e, double *dx, double *dy) {
	if (relative_mgr)
		wlr_relative_pointer_manager_v1_send_relative_motion(relative_mgr, g_in->seat, (uint64_t)e->time_msec * 1000,
			e->delta_x, e->delta_y, e->unaccel_dx, e->unaccel_dy);
	*dx = e->delta_x; *dy = e->delta_y;
	if (!active_constraint) return;
	if (active_constraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED) { *dx = *dy = 0; return; }
	struct wh_view *v;      /* confined: stay inside the window's content */
	wl_list_for_each(v, &g_in->views, link) {
		if (view_surface(v) != active_constraint->surface || !v->tree) continue;
		double x0 = v->tree->node.x + VOFF_X(v), y0 = v->tree->node.y + VOFF_Y(v);
		double nx = g_in->cursor->x + *dx, ny = g_in->cursor->y + *dy;
		if (nx < x0) nx = x0;
		if (ny < y0) ny = y0;
		if (nx > x0 + v->width - 1) nx = x0 + v->width - 1;
		if (ny > y0 + v->height - 1) ny = y0 + v->height - 1;
		*dx = nx - g_in->cursor->x; *dy = ny - g_in->cursor->y;
		break;
	}
}

static void input_extras_init(struct wh_server *s) {
	g_in = s;
	wlr_primary_selection_v1_device_manager_create(s->display);
	struct wlr_cursor_shape_manager_v1 *shape = wlr_cursor_shape_manager_v1_create(s->display, 1);
	l_req_drag.notify = on_req_start_drag;
	wl_signal_add(&s->seat->events.request_start_drag, &l_req_drag);
	l_start_drag.notify = on_start_drag;
	wl_signal_add(&s->seat->events.start_drag, &l_start_drag);
	constraints = wlr_pointer_constraints_v1_create(s->display);
	relative_mgr = wlr_relative_pointer_manager_v1_create(s->display);
	if (constraints) { l_new_constraint.notify = on_new_constraint; wl_signal_add(&constraints->events.new_constraint, &l_new_constraint); }
	l_req_primary.notify = on_req_primary;
	wl_signal_add(&s->seat->events.request_set_primary_selection, &l_req_primary);
	if (shape) { l_shape.notify = on_shape; wl_signal_add(&shape->events.request_set_shape, &l_shape); }
}

static struct wl_listener l_kb_focus;          /* the focus-change logger (defined with its handler below) */
void input_extras_fini(void) {
	wl_list_remove(&l_req_drag.link);
	wl_list_remove(&l_start_drag.link);
	wl_list_remove(&l_req_primary.link);
	if (constraints) wl_list_remove(&l_new_constraint.link);
	if (l_shape.notify) wl_list_remove(&l_shape.link);
	if (l_kb_focus.notify) wl_list_remove(&l_kb_focus.link);   /* wlr_seat_destroy asserts nothing still listens */
}


/* Shortcut modifier: Alt while nested inside another compositor (the host owns
 * Super there), the Windows key on a real session. WAYHORN_MOD=alt|super overrides. */
static uint32_t pick_modifier(void) {
	const char *m = getenv("WAYHORN_MOD");
	if (m) return !strcasecmp(m, "super") || !strcasecmp(m, "logo") ? WLR_MODIFIER_LOGO : WLR_MODIFIER_ALT;
	return getenv("WAYLAND_DISPLAY") || getenv("DISPLAY") ? WLR_MODIFIER_ALT : WLR_MODIFIER_LOGO;
}

/* dragging a maximized or snapped window restores its old size under the pointer, once it has really been dragged */
static void move_restore_now(struct wh_server *s, struct wh_view *view) {
	s->move_pending = false;
	if (view->maximized || view->snapped) {
		double fw = view->width + 2 * FRAME_BORDER;
		double rel = (s->cursor->x - view->tree->node.x) / fw;
		if (rel < 0.1) rel = 0.1;
		if (rel > 0.9) rel = 0.9;
		int rw = view->restore.width > 0 ? view->restore.width : 600;
		int rh = view->restore.height > 0 ? view->restore.height : 400;
		wlr_scene_node_set_position(&view->tree->node, (int)(s->cursor->x - rel * (rw + 2 * FRAME_BORDER)),
			view->tree->node.y);
		view_resize(view, rw, rh);
		if (view->maximized) {
			view->maximized = false;
			view_set_max_state(view, false);
			if (view->ftl) wlr_foreign_toplevel_handle_v1_set_maximized(view->ftl, false);
		}
		if (view->snapped) { view->snapped = 0; view_set_tiled(view, 0); }
	}
	s->grab_x = s->cursor->x - view->tree->node.x;
	s->grab_y = s->cursor->y - view->tree->node.y;
}

/* Aero Shake (Windows 7): shaking a window by its title bar minimizes every other window shown; shaking it again brings
 * them back. A shake = the pointer turning back left/right 3 times within 700 ms, each leg at least 20 px (chosen by eye,
 * not measured on Windows 7). The shaken window's own dialogs stay. */
static struct { double last_x, leg; int dir, turns; uint32_t t0, last_fire; } shake = { .last_fire = 0 };
static void shake_reset(double x) { shake.last_x = x; shake.leg = 0; shake.dir = 0; shake.turns = 0; }
static void shake_fire(struct wh_server *s, struct wh_view *g) {
	struct wh_view *v, *list[128]; int n = 0; bool back = false;   /* view_set_minimized / view_focus reorder s->views: collect first */
	wl_list_for_each(v, &s->views, link) if (v->shake_min && v->minimized) back = true;
	if (back) {
		wl_list_for_each_reverse(v, &s->views, link) if (v->shake_min && v->minimized && n < 128) list[n++] = v;
		for (int i = 0; i < n; i++) view_set_minimized(list[i], false);
		view_focus(g);                                            /* the shaken window stays in front */
		return;
	}
	wl_list_for_each(v, &s->views, link) { v->shake_min = false; if (v != g && !v->minimized && wm_visible(v) && !view_owned_by(v, g) && n < 128) list[n++] = v; }
	if (!n) return;
	view_min_quiet = true;
	for (int i = 0; i < n; i++) { list[i]->shake_min = true; view_set_minimized(list[i], true); }
	view_min_quiet = false;
	ui_play_sound("Minimize");
}
static void shake_track(struct wh_server *s) {
	struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
	uint32_t time = (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);   /* not the event's: the test pointer's are all 0 */
	double x = s->cursor->x, dx = x - shake.last_x; shake.last_x = x;
	if (dx == 0) return;
	int d = dx > 0 ? 1 : -1;
	if (shake.turns && time - shake.t0 > 700) shake.turns = 0;              /* too slow: start over */
	if (d == shake.dir) shake.leg += fabs(dx);
	else {
		if (shake.dir && shake.leg >= 20) { if (!shake.turns) shake.t0 = time; shake.turns++; }
		shake.dir = d; shake.leg = fabs(dx);
	}
	if (shake.turns >= 3 && time - shake.last_fire > 600) { shake.last_fire = time; shake.turns = 0; shake_fire(s, s->grabbed_view); }
}

void begin_move(struct wh_view *view) {
	struct wh_server *s = view->server;
	wm_grab_begin(view, true);
	anim_slide_end(view);
	s->grabbed_view = view;
	s->grab = GRAB_MOVE;
	shake_reset(s->cursor->x);
	if (view->maximized || view->snapped) { /* a plain click (or the first click of a double click) must not restore it */
		s->move_pending = true;
		s->pend_x = s->cursor->x; s->pend_y = s->cursor->y;
		s->grab_x = s->cursor->x - view->tree->node.x;
		s->grab_y = s->cursor->y - view->tree->node.y;
		return;
	}
	s->move_pending = false;
	s->grab_x = s->cursor->x - view->tree->node.x;
	s->grab_y = s->cursor->y - view->tree->node.y;
}

static const char *const *edge_cursor_names(uint32_t e);
static void set_cursor_from(struct wh_server *s, const char *const *names);
void begin_resize(struct wh_view *view, uint32_t edges) {
	struct wh_server *s = view->server;
	if (wm_tile_resize_begin(s, view, edges)) return;   /* a tile's edge moves the divider and the tiling stays */
	wm_grab_begin(view, false);
	anim_slide_end(view);
	if (view->snapped) { view->snapped = 0; view_set_tiled(view, 0); }
	s->grabbed_view = view;
	s->grab = GRAB_RESIZE;
	s->resize_edges = edges;
	set_cursor_from(s, edge_cursor_names(edges));

	/* content box in layout coordinates */
	s->grab_box.x = view->tree->node.x + VOFF_X(view);
	s->grab_box.y = view->tree->node.y + VOFF_Y(view);
	s->grab_box.width = view->width + (view_nf(view) ? 2 * FRAME_BORDER : 0);       /* a window with its own frame: the box is the whole window */
	s->grab_box.height = view->height + (view_nf(view) ? FRAME_TITLE + FRAME_BORDER : 0);

	double bx = s->grab_box.x + ((edges & WLR_EDGE_RIGHT) ? s->grab_box.width : 0);
	double by = s->grab_box.y + ((edges & WLR_EDGE_BOTTOM) ? s->grab_box.height : 0);
	s->grab_x = s->cursor->x - bx;
	s->grab_y = s->cursor->y - by;
}

static void process_cursor_resize(struct wh_server *s) {
	struct wh_view *view = s->grabbed_view;
	double bx = s->cursor->x - s->grab_x;
	double by = s->cursor->y - s->grab_y;
	int left = s->grab_box.x, right = s->grab_box.x + s->grab_box.width;
	int top = s->grab_box.y, bottom = s->grab_box.y + s->grab_box.height;

	if (s->resize_edges & WLR_EDGE_TOP) {
		top = by;
		if (top >= bottom) top = bottom - 1;
	} else if (s->resize_edges & WLR_EDGE_BOTTOM) {
		bottom = by;
		if (bottom <= top) bottom = top + 1;
	}
	if (s->resize_edges & WLR_EDGE_LEFT) {
		left = bx;
		if (left >= right) left = right - 1;
	} else if (s->resize_edges & WLR_EDGE_RIGHT) {
		right = bx;
		if (right <= left) right = left + 1;
	}
	wlr_scene_node_set_position(&view->tree->node,
		left - VOFF_X(view), top - VOFF_Y(view));
	view_resize(view, right - left - (view_nf(view) ? 2 * FRAME_BORDER : 0), bottom - top - (view_nf(view) ? FRAME_TITLE + FRAME_BORDER : 0));
}

static int btn_held;   /* pointer buttons currently down: a layer surface that was pressed keeps the pointer until the release */

/* ---- resize cursors: the theme's own names first, the common aliases after ---- */
static const char *const *edge_cursor_names(uint32_t e) {
	static const char *const nw[] = { "nw-resize", "top_left_corner", "size_fdiag", "fd_double_arrow", NULL }, *const ne[] = { "ne-resize", "top_right_corner", "size_bdiag", "bd_double_arrow", NULL };
	static const char *const sw[] = { "sw-resize", "bottom_left_corner", "size_bdiag", "bd_double_arrow", NULL }, *const se[] = { "se-resize", "bottom_right_corner", "size_fdiag", "fd_double_arrow", NULL };
	static const char *const n[] = { "n-resize", "top_side", "size_ver", "sb_v_double_arrow", NULL }, *const so[] = { "s-resize", "bottom_side", "size_ver", "sb_v_double_arrow", NULL };
	static const char *const w[] = { "w-resize", "left_side", "size_hor", "sb_h_double_arrow", NULL }, *const ea[] = { "e-resize", "right_side", "size_hor", "sb_h_double_arrow", NULL };
	bool t = e & WLR_EDGE_TOP, b = e & WLR_EDGE_BOTTOM, l = e & WLR_EDGE_LEFT, r = e & WLR_EDGE_RIGHT;
	if (t && l) return nw; if (t && r) return ne; if (b && l) return sw; if (b && r) return se; if (t) return n; if (b) return so; if (l) return w; if (r) return ea; return NULL;
}
static void set_cursor_from(struct wh_server *s, const char *const *names) {
	for (; names && *names; names++) if (wlr_xcursor_manager_get_xcursor(s->xcursor_mgr, *names, 1)) { if (getenv("WAYHORN_DEBUG_CURSOR")) fprintf(stderr, "cursor: %s\n", *names); wlr_cursor_set_xcursor(s->cursor, s->xcursor_mgr, *names); return; }
	wlr_cursor_set_xcursor(s->cursor, s->xcursor_mgr, "default");
}
/* a press on a client surface keeps the pointer on it until the last button is released, wherever the pointer goes (the Wayland implicit grab):
 * drags that leave the window, text selection, and starting a drag-and-drop from the edge of a window all rely on it */
static struct wlr_surface *pgrab_surf; static double pgrab_sx, pgrab_sy, pgrab_cx, pgrab_cy;

static void process_cursor_motion(struct wh_server *s, uint32_t time) {
	drag_icon_move();
	thumb_motion(s, s->cursor->x, s->cursor->y);
	if (sysmenu_active()) { sysmenu_motion(s, s->cursor->x, s->cursor->y); return; }
	if (flip3d_active(s)) return; /* the cards are not clients */
	alttab_pointer(s, s->cursor->x, s->cursor->y, false);   /* Alt+Tab: the item under the pointer lights up */
	if (s->grab == GRAB_MOVE) {
		if (s->move_pending) {
			if (hypot(s->cursor->x - s->pend_x, s->cursor->y - s->pend_y) < 5) return;   /* not dragged yet */
			move_restore_now(s, s->grabbed_view);
		}
		double nx = s->cursor->x - s->grab_x, ny = s->cursor->y - s->grab_y;
		struct wlr_box area;
		/* keep the title bar reachable: never above the usable area, and
		 * never fully behind the taskbar */
		if (usable_area_at(s, s->cursor->x, s->cursor->y, &area)) {
			if (ny < area.y) ny = area.y;
			if (ny > area.y + area.height - FRAME_TITLE)
				ny = area.y + area.height - FRAME_TITLE;
		}
		wlr_scene_node_set_position(&s->grabbed_view->tree->node, nx, ny);
		snap_drag_update(s);
		wm_drag_update(s);
		shake_track(s);
		return;
	}
	if (s->grab == GRAB_RESIZE) {
		process_cursor_resize(s);
		return;
	}
	if (s->grab == GRAB_TILE) {
		wm_tile_drag(s, s->cursor->x - s->grab_x, s->cursor->y - s->grab_y);
		s->grab_x = s->cursor->x; s->grab_y = s->cursor->y;
		return;
	}

	double sx, sy;
	struct wlr_surface *surface = NULL;
	enum wh_hit hit;
	uint32_t edges;
	struct wh_view *view = view_at(s, s->cursor->x, s->cursor->y,
		&surface, &sx, &sy, &hit, &edges);
	view_set_hover(s, view, hit);
	if (wm.follow && view && hit == HIT_CONTENT && !view->focused && !s->locked) view_focus_hover(view);
	/* over the desktop / a shell surface: the default arrow, once per surface so that a client that asks for its own
	 * cursor (the Snipping Tool's crosshair) keeps it while the pointer stays on its surface */
	static struct wlr_surface *last_bare;
	if (!view && surface != last_bare) wlr_cursor_set_xcursor(s->cursor, s->xcursor_mgr, "default");
	last_bare = view ? NULL : surface;
	/* entering a window's content: start from the arrow (a client that wants another cursor asks for it right after the enter);
	 * without this a client that never sets one (the Explorer) kept whatever cursor the border or the desktop had left, an X */
	static struct wlr_surface *last_content;
	struct wlr_surface *content = (view && hit == HIT_CONTENT) ? surface : NULL;
	if (content && content != last_content) wlr_cursor_set_xcursor(s->cursor, s->xcursor_mgr, "default");
	last_content = content;
	{ /* the window frame: the resize arrows on a border, the arrow on the title bar and its buttons (a client's own cursor takes over on its content) */
		static const char *const *last_frame;
		static const char *const arrow[] = { "default", NULL };
		const char *const *want = NULL;
		if (view && hit == HIT_BORDER) want = edge_cursor_names(edges); else if (view && hit != HIT_CONTENT) want = arrow;
		if (want && want != last_frame) set_cursor_from(s, want);
		last_frame = want;
	}
	constraint_follow(surface);
	{ struct wlr_surface *fs = s->seat->pointer_state.focused_surface;
		if (btn_held > 0 && pgrab_surf && fs == pgrab_surf && surface != pgrab_surf && !s->seat->drag) {
			wlr_seat_pointer_notify_motion(s->seat, time, pgrab_sx + (s->cursor->x - pgrab_cx), pgrab_sy + (s->cursor->y - pgrab_cy));
			return;
		}
	}
	{ /* implicit grab: while a button is down the pressed layer surface (the sidebar being dragged from) keeps getting the motion */
		struct wlr_surface *fs = s->seat->pointer_state.focused_surface;
		int ox, oy;
		if (btn_held > 0 && fs && fs != surface && layer_surface_origin(fs, &ox, &oy)) {
			wlr_seat_pointer_notify_motion(s->seat, time, s->cursor->x - ox, s->cursor->y - oy);
			return;
		}
	}
	if (surface) {
		wlr_seat_pointer_notify_enter(s->seat, surface, sx, sy);
		wlr_seat_pointer_notify_motion(s->seat, time, sx, sy);
	} else {
		wlr_seat_pointer_clear_focus(s->seat);
	}
}

/* dev IPC: drive the pointer/keyboard of a nested test compositor without touching the host's input */
static void cursor_button(struct wl_listener *l, void *data);
void input_dev_motion(struct wh_server *s, double lx, double ly) {
	wlr_cursor_warp(s->cursor, NULL, lx, ly);
	process_cursor_motion(s, 0);
	wlr_seat_pointer_notify_frame(s->seat); /* GTK4 only processes pointer events at a frame boundary */
}
static uint32_t dev_ms(void) {   /* injected events carry the real time, so a client can tell two slow clicks from a double-click */
	struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}
void input_dev_button(struct wh_server *s, bool pressed, uint32_t button) {
	struct wlr_pointer_button_event e = { .time_msec = dev_ms(), .button = button, /* 0x110 left, 0x111 right */
		.state = pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED };
	cursor_button(&s->cursor_button, &e);
	wlr_seat_pointer_notify_frame(s->seat);
}
static void cursor_axis(struct wl_listener *l, void *data);
void input_dev_axis(struct wh_server *s, double delta) { /* dev/test IPC: vertical wheel notch(es), through the same path as a real wheel */
	struct wlr_pointer_axis_event e = { .time_msec = dev_ms(), .source = WL_POINTER_AXIS_SOURCE_WHEEL, .orientation = WL_POINTER_AXIS_VERTICAL_SCROLL,
		.relative_direction = WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL, .delta = delta, .delta_discrete = (int32_t)(delta / 15.0 * 120) };
	cursor_axis(&s->cursor_axis, &e);
	wlr_seat_pointer_notify_frame(s->seat);
}
/* show the desktop (minimize every window) or bring the windows back */
void input_toggle_show_desktop(struct wh_server *s) {
	/* view_set_minimized / view_focus reorder s->views, so the windows are collected first */
	struct wh_view *v, *list[128]; int n = 0;
	if (!s->desktop_shown) {
		wl_list_for_each(v, &s->views, link) if (!v->minimized && n < 128) list[n++] = v;
		for (int i = 0; i < n; i++) { list[i]->desk_min = true; view_set_minimized(list[i], true); }
		s->desktop_shown = true;
	} else {
		wl_list_for_each_reverse(v, &s->views, link) if (v->desk_min && n < 128) list[n++] = v;
		for (int i = 0; i < n; i++) { list[i]->desk_min = false; view_set_minimized(list[i], false); }
		s->desktop_shown = false;
	}
}

static bool handle_keybinding(struct wh_server *s, xkb_keysym_t sym, uint32_t mods);
/* a three- or four-finger swipe on the touchpad (src/inputdev.c) */
void input_gesture(struct wh_server *s, int dir) {
	if (s->locked || endsession_active()) return;
	switch (dir) {
	case GESTURE_LEFT: case GESTURE_RIGHT: {                                      /* the next or previous workspace of the monitor under the pointer */
		struct wlr_output *wo = wlr_output_layout_output_at(s->output_layout, s->cursor->x, s->cursor->y);
		struct wh_output *o;
		wl_list_for_each(o, &s->outputs, link) if (o->wlr_output == wo) { wm_ws_switch(s, wo, (o->ws + (dir == GESTURE_RIGHT ? 1 : 8)) % 9); break; }
		break;
	}
	case GESTURE_UP: flip3d_toggle(s); break;
	case GESTURE_DOWN: handle_keybinding(s, XKB_KEY_d, s->mod); break;               /* show the desktop */
	}
}
static void keyboard_key(struct wl_listener *l, void *data);
static void pointer_unhide(struct wh_server *s);
/* three fingers on the touchpad take hold of the window under the pointer, anywhere on it, and move it without a click: the same
 * move as a drag of the title bar (snapping, shaking, restoring a maximized window), dropped when the fingers leave */
bool input_swipe_move_begin(struct wh_server *s) {
	if (s->locked || endsession_active() || s->grab != GRAB_NONE || s->grab_sticky || btn_held > 0 || s->seat->drag) return false;
	if (sysmenu_active() || flip3d_active(s) || alttab_active(s) || active_constraint) return false;
	double sx, sy; struct wlr_surface *surface = NULL; enum wh_hit hit; uint32_t edges;
	struct wh_view *view = view_at(s, s->cursor->x, s->cursor->y, &surface, &sx, &sy, &hit, &edges);
	if (!view || !view->tree || view->fullscreen) return false;
	pointer_unhide(s);
	view_popups_press(s, surface);
	view_focus(view);
	begin_move(view);
	return true;
}
void input_swipe_move(struct wh_server *s, double dx, double dy) {
	if (s->grab != GRAB_MOVE) return;                                    /* the window went away, or a click dropped it */
	wlr_cursor_move(s->cursor, NULL, dx, dy);
	process_cursor_motion(s, 0);
}
void input_swipe_move_end(struct wh_server *s) {
	if (s->grab != GRAB_MOVE) return;
	wm_drag_end(s); snap_drag_end(s);
	s->grab = GRAB_NONE;
	process_cursor_motion(s, dev_ms());                                  /* the pointer is over its content again */
}
/* Pointer Options > Hide pointer while typing (see pointer_unhide) */
static struct { bool hidden; struct wlr_seat_client *client; struct wlr_surface *surface; int hx, hy; struct wl_listener gone; } HT;
/* dev IPC "ckey": a key that goes through the compositor's own handler (shortcuts, media keys), as one from the first keyboard would */
static void keyboard_modifiers(struct wl_listener *l, void *data);
void input_dev_ckey(struct wh_server *s, uint32_t code, bool pressed) {
	struct wh_keyboard *kb = NULL, *it;
	wl_list_for_each(it, &s->keyboards, link) { kb = it; break; }
	static struct wh_keyboard fake; static struct wlr_keyboard fake_wk;
	if (!kb) {                                    /* a headless test session has no keyboard: make a stand-in with a plain keymap */
		if (!fake.wlr_keyboard) {
			struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
			struct xkb_keymap *km = xkb_keymap_new_from_names(ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
			wlr_keyboard_init(&fake_wk, NULL, "dev-ckey"); wlr_keyboard_set_keymap(&fake_wk, km);
			xkb_keymap_unref(km); xkb_context_unref(ctx);
			fake.server = s; fake.wlr_keyboard = &fake_wk;
		}
		kb = &fake;
	}
	struct wlr_keyboard_key_event ev = { .time_msec = dev_ms(), .keycode = code, .update_state = true, .state = pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED };
	if (kb == &fake) {   /* the stand-in has no listeners: keep its xkb state (Alt, Shift, ...) as a real keyboard's would be */
		uint32_t before = wlr_keyboard_get_modifiers(&fake_wk);
		wlr_keyboard_notify_key(&fake_wk, &ev);
		keyboard_key(&kb->key, &ev);
		if (wlr_keyboard_get_modifiers(&fake_wk) != before) keyboard_modifiers(&kb->modifiers, NULL);
		return;
	}
	keyboard_key(&kb->key, &ev);
}
void input_dev_key(struct wh_server *s, uint32_t code, bool pressed) {
	static struct wlr_keyboard_modifiers m;                          /* Shift, Ctrl and Alt too, for the shortcuts */
	uint32_t bit = code == 42 ? 1 : code == 29 ? 4 : code == 56 ? 8 : 0;
	if (bit) { if (pressed) m.depressed |= bit; else m.depressed &= ~bit; wlr_seat_keyboard_notify_modifiers(s->seat, &m); }
	wlr_seat_keyboard_notify_key(s->seat, 0, code,
		pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
}

static void cursor_motion(struct wl_listener *l, void *data) {
	struct wh_server *s = wl_container_of(l, s, cursor_motion);
	power_activity(s);
	struct wlr_pointer_motion_event *e = data;
	double dx, dy;
	pointer_motion_filter(e, &dx, &dy);
	/* a game holding the pointer still (locked) only wants the relative motion sent above: with a 1000-8000 Hz mouse,
	 * hit-testing the scene and re-sending the same position on every event only takes time away from its frames */
	if (active_constraint && active_constraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED && s->grab == GRAB_NONE) return;
	wlr_cursor_move(s->cursor, &e->pointer->base, dx, dy);
	pointer_unhide(s);
	process_cursor_motion(s, e->time_msec);
}

static void cursor_motion_abs(struct wl_listener *l, void *data) {
	struct wh_server *s = wl_container_of(l, s, cursor_motion_abs);
	power_activity(s);
	struct wlr_pointer_motion_absolute_event *e = data;
	wlr_cursor_warp_absolute(s->cursor, &e->pointer->base, e->x, e->y);
	pointer_unhide(s);
	process_cursor_motion(s, e->time_msec);
}

static void cursor_button(struct wl_listener *l, void *data) {
	struct wh_server *s = wl_container_of(l, s, cursor_button);
	power_activity(s);
	if (endsession_active()) return;                                     /* "Logging off...": nothing to click */
	struct wlr_pointer_button_event *e = data;
	if (e->state == WL_POINTER_BUTTON_STATE_PRESSED) btn_held++; else if (btn_held > 0) btn_held--;
	if (btn_held == 0) pgrab_surf = NULL;

	if (sysmenu_active()) { /* the menu swallows the click that picks an item or dismisses it */
		if (e->state == WL_POINTER_BUTTON_STATE_PRESSED) sysmenu_press(s, s->cursor->x, s->cursor->y);
		return;
	}

	if (flip3d_active(s)) {
		if (e->state == WL_POINTER_BUTTON_STATE_PRESSED) flip3d_click(s, s->cursor->x, s->cursor->y);
		return;
	}
	if (alttab_active(s)) {   /* Alt+Tab: a click picks a window (or cancels outside the glass) */
		if (e->state == WL_POINTER_BUTTON_STATE_PRESSED) alttab_pointer(s, s->cursor->x, s->cursor->y, true);
		return;
	}

	if (e->state == WL_POINTER_BUTTON_STATE_PRESSED && thumb_press(s, s->cursor->x, s->cursor->y)) return;   /* the media toolbar on a thumbnail */

	if (s->grab_sticky) { /* Move / Size from the window menu: the release that opened it is ignored, the next press drops the window */
		if (e->state == WL_POINTER_BUTTON_STATE_PRESSED) {
			s->grab_sticky = false;
			if (s->grab == GRAB_MOVE) { wm_drag_end(s); snap_drag_end(s); }
			s->grab = GRAB_NONE;
		}
		return;
	}
	if (e->state == WL_POINTER_BUTTON_STATE_RELEASED) {
		if (s->grab == GRAB_MOVE) { wm_drag_end(s); snap_drag_end(s); }
		s->grab = GRAB_NONE;
		if (s->press_view) {
			double rsx, rsy;
			struct wlr_surface *rsurf = NULL;
			enum wh_hit rhit;
			uint32_t redges;
			struct wh_view *rv = view_at(s, s->cursor->x, s->cursor->y,
				&rsurf, &rsx, &rsy, &rhit, &redges);
			view_button_release(s, rv, rhit);
		}
		wlr_seat_pointer_notify_button(s->seat, e->time_msec, e->button, e->state);
		return;
	}

	double sx, sy;
	struct wlr_surface *surface = NULL;
	enum wh_hit hit;
	uint32_t edges;
	struct wh_view *view = view_at(s, s->cursor->x, s->cursor->y,
		&surface, &sx, &sy, &hit, &edges);
	if (s->locked && surface) {
		struct wlr_keyboard *kbd = wlr_seat_get_keyboard(s->seat);
		if (kbd) wlr_seat_keyboard_notify_enter(s->seat, surface, kbd->keycodes, kbd->num_keycodes, &kbd->modifiers);
	}
	struct wlr_keyboard *mk = wlr_seat_get_keyboard(s->seat);
	if (view && mk && (wlr_keyboard_get_modifiers(mk) & s->mod) && !view->fullscreen &&
			(e->button == BTN_LEFT || e->button == BTN_RIGHT)) { /* Mod+drag, like a tiling WM */
		view_focus(view);
		if (e->button == BTN_LEFT) begin_move(view);
		else if (wm.tiling && wm_tileable(view)) {   /* Mod+right-drag on a tile moves the divider instead of floating it */
			s->grab = GRAB_TILE;
			s->tile_axis = -1;
			s->grabbed_view = view;
			s->grab_x = s->cursor->x; s->grab_y = s->cursor->y;
		} else {
			double rx = (s->cursor->x - view->tree->node.x) / (view->width + 2 * FRAME_BORDER);
			double ry = (s->cursor->y - view->tree->node.y) / (view->height + FRAME_TITLE + FRAME_BORDER);
			begin_resize(view, (rx < 0.5 ? WLR_EDGE_LEFT : WLR_EDGE_RIGHT) | (ry < 0.5 ? WLR_EDGE_TOP : WLR_EDGE_BOTTOM));
		}
		return;
	}
	view_popups_press(s, surface);
	if (view) view_focus(view);
	else if (surface) layer_focus_if_interactive(s, surface);

	switch (hit) {
	case HIT_CLOSE:
	case HIT_MIN:
	case HIT_MAX:
		/* acted on at release, if still over the same button */
		s->press_view = view;
		s->press_hit = hit;
		view_update_buttons(view);
		break;
	case HIT_TITLE:
		if (e->button == BTN_RIGHT) { sysmenu_open(s, view, s->cursor->x, s->cursor->y); break; }
		if (s->last_click_view == view && e->time_msec - s->last_click_time < 400) {
			s->last_click_view = NULL;
			view_set_maximized(view, !view->maximized);
		} else {
			s->last_click_view = view;
			s->last_click_time = e->time_msec;
			begin_move(view);
		}
		break;
	case HIT_BORDER:
		begin_resize(view, edges);
		break;
	default:
		/* IE9's About dialog is Firefox's, restyled (shell/ie9/userChrome.css): CSS cannot make its OK button close it,
		   so the compositor does. The button is 69x20 at (279, 253) in the 368x296 dialog (measured in IE9) */
		if (view && e->button == BTN_LEFT && e->state == WL_POINTER_BUTTON_STATE_PRESSED && view_ie9_about(view)) {
			/* from the frame, not from sx/sy: Firefox draws into a subsurface */
			double cx = s->cursor->x - view->tree->node.x - VOFF_X(view), cy = s->cursor->y - view->tree->node.y - VOFF_Y(view);
			double bx = cx - 279, by = cy - 253;
			if (bx >= 0 && bx < 69 && by >= 0 && by < 20) { view_close(view); break; }
		}
		if (e->state == WL_POINTER_BUTTON_STATE_PRESSED && surface && !s->seat->drag) { pgrab_surf = surface; pgrab_sx = sx; pgrab_sy = sy; pgrab_cx = s->cursor->x; pgrab_cy = s->cursor->y; }
		wlr_seat_pointer_notify_button(s->seat, e->time_msec, e->button, e->state);
		break;
	}
}

static void cursor_axis(struct wl_listener *l, void *data) {
	struct wh_server *s = wl_container_of(l, s, cursor_axis);
	power_activity(s);
	if (endsession_active()) return;
	struct wlr_pointer_axis_event *e = data;
	if (flip3d_active(s)) {   /* Flip 3D: the wheel turns the stack, one window a notch (down: the next one), as in Vista */
		static double acc;
		if (e->orientation != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
		acc += e->source == WL_POINTER_AXIS_SOURCE_WHEEL && e->delta_discrete ? e->delta_discrete / 120.0 : e->delta / 15.0;
		while (acc >= 1) { flip3d_key(s, XKB_KEY_Tab, 0); acc -= 1; }
		while (acc <= -1) { flip3d_key(s, XKB_KEY_Tab, WLR_MODIFIER_SHIFT); acc += 1; }
		return;
	}
	double k = inputdev_scroll_factor(e->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL);   /* Mouse Properties > Wheel */
	if (e->source != WL_POINTER_AXIS_SOURCE_WHEEL) k = 1;                 /* a touchpad scrolls as it is */
	wlr_seat_pointer_notify_axis(s->seat, e->time_msec, e->orientation,
		e->delta * k, (int32_t)lround(e->delta_discrete * k), e->source, e->relative_direction);
}

static void cursor_frame(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_server *s = wl_container_of(l, s, cursor_frame);
	wlr_seat_pointer_notify_frame(s->seat);
}

static bool handle_keybinding(struct wh_server *s, xkb_keysym_t sym, uint32_t mods) {
	/* window-manager keys */
	int adx = 0, ady = 0;
	switch (sym) {
	case XKB_KEY_Left: adx = -1; break;
	case XKB_KEY_Right: adx = 1; break;
	case XKB_KEY_Up: ady = -1; break;
	case XKB_KEY_Down: ady = 1; break;
	case XKB_KEY_h: case XKB_KEY_H: if (wm.tiling) adx = -1; break;
	case XKB_KEY_j: case XKB_KEY_J: if (wm.tiling) ady = 1; break;
	case XKB_KEY_k: case XKB_KEY_K: if (wm.tiling) ady = -1; break;
	default: break;
	}
	if (adx || ady) {
		struct wh_view *fv = view_focused(s);
		if ((mods & WLR_MODIFIER_CTRL) && adx && fv) { view_move_to_monitor(fv, adx); return true; }   /* Mod+Ctrl+Left/Right */
		if (wm.tiling && (mods & WLR_MODIFIER_ALT) && s->mod != WLR_MODIFIER_ALT) { wm_resize_dir(s, adx, ady); return true; }   /* Mod+Alt+arrows: move the divider */
		if (wm.tiling) {                                                                               /* Mod+arrows / H J K, +Shift swaps */
			if (mods & WLR_MODIFIER_SHIFT) wm_swap_dir(s, adx, ady); else wm_focus_dir(s, adx, ady);
			return true;
		}
	}
	switch (sym) {
	case XKB_KEY_t: case XKB_KEY_T:
		if (mods & WLR_MODIFIER_CTRL) { struct wh_view *fv = view_focused(s); if (fv) view_set_ontop(fv, !fv->ontop); return true; }   /* always on top */
		wm_toggle_tiling(s); return true;      /* tiling on / off */
	case XKB_KEY_g: case XKB_KEY_G: wm_toggle_follow(s); return true;      /* focus follows the mouse on / off */
	case XKB_KEY_v: case XKB_KEY_V: { struct wh_view *fv = view_focused(s); if (fv) wm_toggle_floating(fv); return true; }
	case XKB_KEY_q: case XKB_KEY_Q: { struct wh_view *fv = view_focused(s); if (fv) view_close(fv); return true; }
	case XKB_KEY_s: case XKB_KEY_S: {                                     /* scratchpad: Mod+S shows / hides, Mod+Shift+S sends the window */
		if (mods & WLR_MODIFIER_SHIFT) wm_scratch_send(view_focused(s)); else wm_scratch_toggle(s);
		return true;
	}
	default: break;
	}
	switch (sym) {
	case XKB_KEY_Escape:
		wl_display_terminate(s->display);
		return true;
	case XKB_KEY_space: {
		struct wh_view *v = view_focused(s);
		if (v && v->tree) sysmenu_open(s, v, v->tree->node.x + 4, v->tree->node.y + FRAME_TITLE);
		return true;
	}
	case XKB_KEY_Tab:
		flip3d_open_by_key(s);
		return true;
	case XKB_KEY_Return: {
		/* your terminal; the Command Prompt when neither $TERMINAL nor kitty is installed, or when they cannot start: kitty wants a newer
		 * OpenGL than old graphics have (a Core i3-330) and ends with an error at once. That is remembered until you log off. */
		spawn("for t in \"$TERMINAL\" kitty; do p=${t%% *}; command -v \"$p\" >/dev/null 2>&1 || continue; "
			"no=\"$XDG_RUNTIME_DIR/wayhorn-noterm-${p##*/}\"; [ -e \"$no\" ] && continue; "
			"s=$(date +%s); $t && exit; [ $(($(date +%s) - s)) -lt 5 ] || exit; : > \"$no\"; done; exec wayhorn-cmd");
		return true;
	}
	case XKB_KEY_d: case XKB_KEY_D: /* show desktop: minimize all / restore them */
		input_toggle_show_desktop(s);
		return true;
	case XKB_KEY_e: case XKB_KEY_E:
		spawn("wayhorn-explorer ~ || xdg-open ~");
		return true;
	case XKB_KEY_f: case XKB_KEY_F: { /* fullscreen on/off for the focused window (games, video) */
		struct wh_view *v = view_focused(s);
		if (v) view_set_fullscreen(v, !v->fullscreen);
		return true;
	}
	case XKB_KEY_Left: case XKB_KEY_Right: {
		struct wh_view *v = view_focused(s);
		if (v && (mods & WLR_MODIFIER_SHIFT)) { view_move_to_monitor(v, sym == XKB_KEY_Left ? -1 : 1); return true; }
		if (v) {
			int side = sym == XKB_KEY_Left ? 1 : 2;
			if (v->snapped == side) { if (!view_snap_neighbor(v, sym == XKB_KEY_Left ? -1 : 1)) view_unsnap(v); }
			else view_snap(v, side);
		}
		return true;
	}
	case XKB_KEY_Up: {
		struct wh_view *v = view_focused(s);
		if (v) view_set_maximized(v, true);
		return true;
	}
	case XKB_KEY_Down: {
		struct wh_view *v = view_focused(s);
		if (v) {
			if (v->maximized) view_set_maximized(v, false);
			else if (v->snapped) view_unsnap(v);
			else view_set_minimized(v, true);
		}
		return true;
	}
	case XKB_KEY_l: case XKB_KEY_L:
		spawn_sibling("wayhorn-lock");
		return true;
	case XKB_KEY_r: case XKB_KEY_R: /* Run */
		spawn_sibling("wayhorn-run");
		return true;
	default:
		return false;
	}
}

static char kb_layout[64], kb_variant[64], kb_options[128], kb_model[64];

/* The active layout for the taskbar's "IT" indicator: $XDG_RUNTIME_DIR/wayhorn-layout.<display> holds
 * "<CODE>\n<number of layouts>\n<xkb name>\n", rewritten (atomically) whenever the layout changes. */
static bool layout_ready;   /* $WAYLAND_DISPLAY is ours (it is not yet when the keyboard first appears) */

static void publish_layout(struct wlr_keyboard *wk) {
	if (!layout_ready || !wk->keymap) return;
	uint32_t n = xkb_keymap_num_layouts(wk->keymap), g = wk->modifiers.group;
	if (g >= n) g = 0;
	const char *list = kb_layout[0] ? kb_layout : getenv("XKB_DEFAULT_LAYOUT");
	char code[8] = "US";
	if (list && *list) {
		uint32_t idx = 0;
		const char *p = list;
		while (idx < g && (p = strchr(p, ','))) { p++; idx++; }
		if (p) {
			size_t i = 0;
			while (p[i] && p[i] != ',' && i < 3) { code[i] = (char)toupper((unsigned char)p[i]); i++; }
			code[i] = 0;
		}
	}
	char text[128];
	const char *name = xkb_keymap_layout_get_name(wk->keymap, g);
	snprintf(text, sizeof text, "%s\n%u\n%s\n", code, n, name ? name : code);
	static char last[128];
	if (!strcmp(text, last)) return;
	snprintf(last, sizeof last, "%s", text);
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	char path[512], tmp[540];
	snprintf(path, sizeof path, "%s/wayhorn-layout.%s", rt ? rt : "/tmp", disp ? disp : "0");
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	fputs(text, f);
	fclose(f);
	rename(tmp, path);
}

void input_layout_ready(struct wh_server *s) {
	layout_ready = true;
	struct wh_keyboard *kb;
	wl_list_for_each(kb, &s->keyboards, link) { publish_layout(kb->wlr_keyboard); break; }
}

/* dev/shell IPC "layout next": the taskbar's indicator switches layout when clicked */
void input_layout_next(struct wh_server *s) {
	struct wh_keyboard *kb;
	wl_list_for_each(kb, &s->keyboards, link) {
		struct wlr_keyboard *wk = kb->wlr_keyboard;
		if (!wk->keymap) continue;
		uint32_t n = xkb_keymap_num_layouts(wk->keymap);
		if (n < 2) return;
		wlr_keyboard_notify_modifiers(wk, wk->modifiers.depressed, wk->modifiers.latched, wk->modifiers.locked,
			(wk->modifiers.group + 1) % n);
	}
}

static void keyboard_modifiers(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_keyboard *kb = wl_container_of(l, kb, modifiers);
	publish_layout(kb->wlr_keyboard);
	if (flip3d_active(kb->server) && !(wlr_keyboard_get_modifiers(kb->wlr_keyboard) & kb->server->mod))
		flip3d_modifiers_released(kb->server);
	if (alttab_active(kb->server) && alttab_mod() && !(wlr_keyboard_get_modifiers(kb->wlr_keyboard) & alttab_mod()))
		alttab_alt_released(kb->server);
	wlr_seat_set_keyboard(kb->server->seat, kb->wlr_keyboard);
	wlr_seat_keyboard_notify_modifiers(kb->server->seat, &kb->wlr_keyboard->modifiers);
}

static void keyboard_key(struct wl_listener *l, void *data) {
	struct wh_keyboard *kb = wl_container_of(l, kb, key);
	struct wh_server *s = kb->server;
	struct wlr_keyboard_key_event *e = data;
	struct wlr_seat *seat = s->seat;
	power_activity(s);
	if (endsession_active()) return;                                     /* the session is ending: keys go nowhere */

	uint32_t keycode = e->keycode + 8;
	const xkb_keysym_t *syms;
	int n = xkb_state_key_get_syms(kb->wlr_keyboard->xkb_state, keycode, &syms);

	bool handled = false;
	uint32_t mods = wlr_keyboard_get_modifiers(kb->wlr_keyboard);
	{ /* Pointer Options: the pointer hides while you type, and CTRL pressed and released alone shows where it is */
		static bool ctrl_alone;
		bool is_ctrl = n > 0 && (syms[0] == XKB_KEY_Control_L || syms[0] == XKB_KEY_Control_R);
		bool is_mod = n > 0 && (is_ctrl || (syms[0] >= XKB_KEY_Shift_L && syms[0] <= XKB_KEY_Hyper_R) || syms[0] == XKB_KEY_ISO_Level3_Shift);
		if (e->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
			ctrl_alone = is_ctrl;
			if (!is_mod && !(mods & (WLR_MODIFIER_CTRL | WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO)) && inputdev_hide_typing() && !HT.hidden && s->seat->keyboard_state.focused_surface) {
				HT.hidden = true; wlr_cursor_unset_image(s->cursor);
			}
		} else if (is_ctrl && ctrl_alone) { ctrl_alone = false; if (inputdev_ctrl_locate()) input_locate_pointer(s); }
	}

	/* Ctrl+Alt+F1..F12 (xkb gives XF86Switch_VT_n): to a text console and back, always, even from a VM's window */
	if (s->session && e->state == WL_KEYBOARD_KEY_STATE_PRESSED)
		for (int i = 0; i < n; i++)
			if (syms[i] >= XKB_KEY_XF86Switch_VT_1 && syms[i] <= XKB_KEY_XF86Switch_VT_12) { wlr_session_change_vt(s->session, syms[i] - XKB_KEY_XF86Switch_VT_1 + 1); return; }

	if (s->locked || s->kiosk || protocols_shortcuts_inhibited(s)) { /* locked / greeter / a VM that asked for every key: no shortcuts, keys go straight to the focused client */
		if (!s->locked && !s->kiosk) s->super_tap = false;
		wlr_seat_set_keyboard(seat, kb->wlr_keyboard);
		wlr_seat_keyboard_notify_key(seat, e->time_msec, e->keycode, e->state);
		return;
	}

	if (flip3d_active(s)) { /* Flip 3D owns the keyboard while it is up */
		if (e->state == WL_KEYBOARD_KEY_STATE_PRESSED)
			for (int i = 0; i < n; i++) {
				/* Mod+Tab again moves on, plain Tab too */
				flip3d_key(s, syms[i], mods);
			}
		return;
	}

	if (alttab_active(s)) {   /* Alt+Tab owns the keyboard while it is up (letting go of Alt is seen in keyboard_modifiers) */
		if (e->state == WL_KEYBOARD_KEY_STATE_PRESSED)
			for (int i = 0; i < n; i++) alttab_key(s, syms[i], mods);
		return;
	}
	/* Alt+Tab / Alt+Shift+Tab: the Windows 7 switcher (unless Alt is the shortcut key, as in a nested session: then Alt+Tab is Flip 3D) */
	if (e->state == WL_KEYBOARD_KEY_STATE_PRESSED && s->mod != WLR_MODIFIER_ALT && (mods & WLR_MODIFIER_ALT) && !(mods & (WLR_MODIFIER_CTRL | WLR_MODIFIER_LOGO))) {
		for (int i = 0; i < n; i++)
			if (syms[i] == XKB_KEY_Tab || syms[i] == XKB_KEY_ISO_Left_Tab) {
				alttab_open(s, (mods & WLR_MODIFIER_SHIFT) || syms[i] == XKB_KEY_ISO_Left_Tab);
				return;
			}
	}

	if (mediakeys_key(s, syms, n, e->state == WL_KEYBOARD_KEY_STATE_PRESSED)) return;      /* volume, brightness and player keys */

	/* a lone tap of the Windows key opens the Start menu on release */
	if (s->mod == WLR_MODIFIER_LOGO) {
		bool is_super = false;
		for (int i = 0; i < n; i++)
			if (syms[i] == XKB_KEY_Super_L || syms[i] == XKB_KEY_Super_R) is_super = true;
		if (is_super && e->state == WL_KEYBOARD_KEY_STATE_PRESSED) s->super_tap = true;
		else if (is_super && e->state == WL_KEYBOARD_KEY_STATE_RELEASED) {
			if (s->super_tap) spawn_sibling("wayhorn-startmenu");
			s->super_tap = false;
		} else if (e->state == WL_KEYBOARD_KEY_STATE_PRESSED) s->super_tap = false;
	}

	if (e->state == WL_KEYBOARD_KEY_STATE_PRESSED) {                    /* the Snipping Tool, straight into a snip: Mod+Shift+S or Print = region, Ctrl+Print = whole screen, Alt+Print = a window */
		uint32_t m2 = mods & ~(WLR_MODIFIER_MOD2 | WLR_MODIFIER_CAPS);
		for (int i = 0; i < n; i++) {
			if (syms[i] == XKB_KEY_Print) {
				if (!m2) { spawn_sibling("wayhorn-snip --mode rect"); handled = true; }
				else if (m2 == WLR_MODIFIER_CTRL) { spawn_sibling("wayhorn-snip --mode full"); handled = true; }
				else if (m2 == WLR_MODIFIER_ALT) { spawn_sibling("wayhorn-snip --mode window"); handled = true; }
			} else if ((syms[i] == XKB_KEY_s || syms[i] == XKB_KEY_S) && (mods & s->mod) && (mods & WLR_MODIFIER_SHIFT)) { spawn_sibling("wayhorn-snip --mode rect"); handled = true; }
		}
	}
	if (e->state == WL_KEYBOARD_KEY_STATE_PRESSED && (mods & WLR_MODIFIER_CTRL) && (mods & WLR_MODIFIER_SHIFT)) {
		for (int i = 0; i < n; i++)
			if (syms[i] == XKB_KEY_Escape) { spawn_sibling("wayhorn-taskmgr"); handled = true; } /* Ctrl+Shift+Esc */
	}
	/* Mod+1..9 the taskbar's programs and Mod+Ctrl+1..9 the workspaces (numapps=0 in the wm file swaps them), Mod+Shift+1..9 send the focused window there (by key position, so any layout works) */
	if (!handled && e->state == WL_KEYBOARD_KEY_STATE_PRESSED && (mods & s->mod) && e->keycode >= KEY_1 && e->keycode <= KEY_9) {
		int ws = e->keycode - KEY_1;
		if (mods & WLR_MODIFIER_SHIFT) wm_ws_move(view_focused(s), ws);
		else if (wm.numapps == !(mods & WLR_MODIFIER_CTRL)) { char m[16]; snprintf(m, sizeof m, "num %d", ws + 1); taskbar_send(m); }
		else wm_ws_switch(s, NULL, ws);
		handled = true;
	}
	/* Alt+F4, as Windows does it: close the active window (the same request as its X), or on the desktop "Shut Down" */
	if (!handled && e->state == WL_KEYBOARD_KEY_STATE_PRESSED && (mods & WLR_MODIFIER_ALT) && !(mods & ~(WLR_MODIFIER_ALT | WLR_MODIFIER_MOD2 | WLR_MODIFIER_CAPS))) {
		for (int i = 0; i < n && !handled; i++)
			if (syms[i] == XKB_KEY_F4) {
				struct wh_view *fv = view_focused(s);
				if (fv && wm_visible(fv) && !fv->minimized) view_close(fv); else spawn_sibling("wayhorn-shutdown");
				handled = true;
			}
	}
	/* Alt+Enter: fullscreen for X11 windows (games), whether or not the game handles it itself */
	if (!handled && e->state == WL_KEYBOARD_KEY_STATE_PRESSED && (mods & WLR_MODIFIER_ALT) && !(mods & ~(WLR_MODIFIER_ALT | WLR_MODIFIER_MOD2 | WLR_MODIFIER_CAPS))) {
		struct wh_view *fv = view_focused(s);
		for (int i = 0; fv && fv->xsurf && i < n; i++)
			if (syms[i] == XKB_KEY_Return || syms[i] == XKB_KEY_KP_Enter) { view_set_fullscreen(fv, !fv->fullscreen); handled = true; }
	}
	if (!handled && (mods & s->mod) && e->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		for (int i = 0; i < n; i++) handled |= handle_keybinding(s, syms[i], mods);
	}
	if (!handled) {
		wlr_seat_set_keyboard(seat, kb->wlr_keyboard);
		wlr_seat_keyboard_notify_key(seat, e->time_msec, e->keycode, e->state);
	}
}

static void keyboard_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_keyboard *kb = wl_container_of(l, kb, destroy);
	wl_list_remove(&kb->modifiers.link);
	wl_list_remove(&kb->key.link);
	wl_list_remove(&kb->destroy.link);
	wl_list_remove(&kb->link);
	free(kb);
}

/* Keyboard layouts. ~/.config/wayhorn/keyboard, one `key=value` per line (xkb names):
 *     layout=it,us
 *     variant=
 *     options=grp:alt_shift_toggle
 *     numlock=0            (Num Lock is on at start unless this says 0)
 * Without a layout line the system's own keyboard is used (system_layout), then US, toggled with Alt+Shift (as in Vista); Win+Space is taken by the window menu. $XKB_DEFAULT_*
 * set in the environment still win for anything the file leaves out. */
/* Keyboard Properties: ~/.config/wayhorn/keyboard "repeat_delay=<ms>", "repeat_rate=<keys a second>" (Vista's 25 / 600 when absent) */
/* Num Lock: on when a keyboard appears (the session starts, one is plugged in), unless ~/.config/wayhorn/keyboard says "numlock=0" */
static bool keyboard_numlock(void) {
	const char *h = getenv("HOME"); char p[600], l[128]; snprintf(p, sizeof p, "%s/.config/wayhorn/keyboard", h ? h : ".");
	FILE *f = fopen(p, "r"); if (!f) return true;
	bool on = true; int v;
	while (fgets(l, sizeof l, f)) if (sscanf(l, "numlock=%d", &v) == 1) on = v != 0;
	fclose(f);
	return on;
}
static void keyboard_set_numlock(struct wlr_keyboard *wk) {
	if (!wk->keymap || !keyboard_numlock()) return;
	xkb_mod_index_t num = xkb_keymap_mod_get_index(wk->keymap, XKB_MOD_NAME_NUM);
	if (num == XKB_MOD_INVALID) return;
	struct wlr_keyboard_modifiers m = wk->modifiers;
	wlr_keyboard_notify_modifiers(wk, m.depressed, m.latched, m.locked | (1u << num), m.group);   /* the LED follows */
}
static void keyboard_repeat(int *rate, int *delay) {
	*rate = 25; *delay = 600;
	const char *h = getenv("HOME"); char p[600], l[128]; snprintf(p, sizeof p, "%s/.config/wayhorn/keyboard", h ? h : ".");
	FILE *f = fopen(p, "r"); if (!f) return;
	while (fgets(l, sizeof l, f)) { int v; if (sscanf(l, "repeat_delay=%d", &v) == 1) *delay = v; else if (sscanf(l, "repeat_rate=%d", &v) == 1) *rate = v; }
	fclose(f);
	if (*rate < 1) *rate = 1; if (*rate > 60) *rate = 60; if (*delay < 100) *delay = 100; if (*delay > 2000) *delay = 2000;
}
void input_keyboard_reload(struct wh_server *s) {                    /* IPC "keyboard reload": Keyboard Properties pressed OK or Apply */
	int rate, delay; keyboard_repeat(&rate, &delay);
	struct wh_keyboard *kb; wl_list_for_each(kb, &s->keyboards, link) wlr_keyboard_set_repeat_info(kb->wlr_keyboard, rate, delay);
}
/* The keyboard this computer is set up for, as an XKB layout: the console keymap of OpenRC, systemd, Debian, Void or Alpine, else the
 * country of the language, else (a US console in Italy: people leave it at the default) Italian, else US. */
static bool layout_from(const char *v, char *out, size_t n) {
	static const char *const map[][2] = { { "uk", "gb" }, { "sg", "ch" }, { "sf", "ch" }, { "cf", "ca" }, { "sv", "se" }, { "jp106", "jp" }, { "cz", "cz" }, { "slovene", "si" }, { "croat", "hr" }, { "trq", "tr" }, { "trf", "tr" }, { "pl2", "pl" }, { "it2", "it" }, { "gr", "gr" }, { "dvorak", "us" } };
	static const char *const known[] = { "us", "it", "de", "fr", "es", "pt", "gb", "ch", "at", "be", "nl", "dk", "no", "se", "fi", "is", "pl", "cz", "sk", "hu", "si", "hr", "ro", "gr", "tr", "ru", "ua", "bg", "ee", "lt", "lv", "br", "ca", "jp", "kr", "il", "latam", "ie" };
	const char *b = strrchr(v, '/'); b = b ? b + 1 : v; while (*b == '"' || *b == '\'' || *b == ' ') b++;
	char w[24]; size_t k = 0; while (b[k] && k < sizeof w - 1 && (isalnum((unsigned char)b[k]))) { w[k] = (char)tolower((unsigned char)b[k]); k++; } w[k] = 0;
	const char *r = w; if (!strcmp(w, "la")) r = "latam";
	for (size_t i = 0; i < sizeof map / sizeof *map; i++) if (!strcmp(w, map[i][0])) r = map[i][1];
	for (size_t i = 0; i < sizeof known / sizeof *known; i++) if (!strcmp(r, known[i])) { snprintf(out, n, "%s", r); return true; }
	return false;
}
static void system_layout(char *out, size_t n) {
	static const char *const files[][2] = { { "/etc/default/keyboard", "XKBLAYOUT=" }, { "/etc/vconsole.conf", "XKBLAYOUT=" }, { "/etc/vconsole.conf", "KEYMAP=" }, { "/etc/conf.d/keymaps", "keymap=" }, { "/etc/conf.d/loadkmap", "KEYMAP=" }, { "/etc/rc.conf", "KEYMAP=" } };
	char l[256]; snprintf(out, n, "us");
	for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
		FILE *f = fopen(files[i][0], "r"); if (!f) continue;
		size_t k = strlen(files[i][1]); bool got = false;
		while (!got && fgets(l, sizeof l, f)) if (!strncmp(l, files[i][1], k)) got = layout_from(l + k, out, n);
		fclose(f);
		if (got && strcmp(out, "us")) return;
		if (got) break;
	}
	const char *lang = getenv("LC_ALL"); if (!lang || !*lang) lang = getenv("LANG");
	if (lang && strncmp(lang, "en", 2) && strlen(lang) >= 5 && lang[2] == '_') {
		if (!strncmp(lang, "es_", 3) && strncmp(lang, "es_ES", 5)) { snprintf(out, n, "latam"); return; }
		char cc[3] = { lang[3], lang[4], 0 }; if (layout_from(cc, out, n) && strcmp(out, "us")) return;
	}
	ssize_t k = readlink("/etc/localtime", l, sizeof l - 1);
	if (k > 0) { l[k] = 0; if (strstr(l, "/Europe/Rome")) snprintf(out, n, "it"); }
}
static struct xkb_rule_names keyboard_names(void) {
	static bool loaded;
	if (!loaded) {
		loaded = true;
		const char *home = getenv("HOME");
		char path[512], line[256];
		bool file = false;
		if (home) {
			snprintf(path, sizeof path, "%s/.config/wayhorn/keyboard", home);
			FILE *f = fopen(path, "r");
			if (f) {
				file = true;
				while (fgets(line, sizeof line, f)) {
					line[strcspn(line, "\r\n")] = 0;
					char *eq = strchr(line, '=');
					if (!eq || line[0] == '#') continue;
					*eq = 0;
					if (!strcmp(line, "layout")) snprintf(kb_layout, sizeof kb_layout, "%s", eq + 1);
					else if (!strcmp(line, "variant")) snprintf(kb_variant, sizeof kb_variant, "%s", eq + 1);
					else if (!strcmp(line, "options")) snprintf(kb_options, sizeof kb_options, "%s", eq + 1);
					else if (!strcmp(line, "model")) snprintf(kb_model, sizeof kb_model, "%s", eq + 1);
				}
				fclose(f);
			}
		}
		/* per line, not per file: a file with only "numlock=0" or the repeat settings keeps the default layouts */
		if (!kb_layout[0] && !getenv("XKB_DEFAULT_LAYOUT")) {
			char sys[16]; system_layout(sys, sizeof sys);
			snprintf(kb_layout, sizeof kb_layout, "%s%s", sys, strcmp(sys, "us") ? ",us" : "");
			if (strcmp(sys, "us") && !kb_options[0] && !getenv("XKB_DEFAULT_OPTIONS"))
				snprintf(kb_options, sizeof kb_options, "grp:alt_shift_toggle");
		}
		(void)file;
	}
	struct xkb_rule_names n = { 0 };
	if (kb_layout[0]) n.layout = kb_layout;
	if (kb_variant[0]) n.variant = kb_variant;
	if (kb_options[0]) n.options = kb_options;
	if (kb_model[0]) n.model = kb_model;
	return n;
}

static void server_new_keyboard(struct wh_server *s, struct wlr_input_device *dev) {
	struct wlr_keyboard *wk = wlr_keyboard_from_input_device(dev);
	struct wh_keyboard *kb = calloc(1, sizeof(*kb));
	kb->server = s;
	kb->wlr_keyboard = wk;

	struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_rule_names names = keyboard_names();
	struct xkb_keymap *km = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
	if (!km) km = xkb_keymap_new_from_names(ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS); /* a bad config must not leave no keyboard */
	wlr_keyboard_set_keymap(wk, km);
	xkb_keymap_unref(km);
	xkb_context_unref(ctx);
	{ int rate, delay; keyboard_repeat(&rate, &delay); wlr_keyboard_set_repeat_info(wk, rate, delay); }
	publish_layout(wk);
	keyboard_set_numlock(wk);

	kb->modifiers.notify = keyboard_modifiers;
	wl_signal_add(&wk->events.modifiers, &kb->modifiers);
	kb->key.notify = keyboard_key;
	wl_signal_add(&wk->events.key, &kb->key);
	kb->destroy.notify = keyboard_destroy;
	wl_signal_add(&dev->events.destroy, &kb->destroy);

	wlr_seat_set_keyboard(s->seat, wk);
	wl_list_insert(&s->keyboards, &kb->link);
}

bool input_quiet;                                                       /* the compositor is closing: its devices go away silently */
static void input_gone_sound(struct wl_listener *l, void *data) {     /* Device Disconnect: a keyboard or mouse unplugged */
	(void)data; wl_list_remove(&l->link); free(l);
	if (!input_quiet) ui_play_sound("DeviceDisconnect");
}
static void server_new_input(struct wl_listener *l, void *data) {
	struct wh_server *s = wl_container_of(l, s, new_input);
	struct wlr_input_device *dev = data;
	{ /* Device Connect: a keyboard or mouse plugged in once the session is up (not the ones found at start) */
		static struct timespec t0; struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
		if (!t0.tv_sec) t0 = now;
		if (now.tv_sec - t0.tv_sec > 10 && (dev->type == WLR_INPUT_DEVICE_KEYBOARD || dev->type == WLR_INPUT_DEVICE_POINTER)) ui_play_sound("DeviceConnect");
		struct wl_listener *gone = calloc(1, sizeof *gone);
		if (gone && (dev->type == WLR_INPUT_DEVICE_KEYBOARD || dev->type == WLR_INPUT_DEVICE_POINTER)) { gone->notify = input_gone_sound; wl_signal_add(&dev->events.destroy, gone); }
		else free(gone);
	}
	switch (dev->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		server_new_keyboard(s, dev);
		break;
	case WLR_INPUT_DEVICE_POINTER:
		wlr_cursor_attach_input_device(s->cursor, dev);
		inputdev_new_device(s, dev);
		break;
	case WLR_INPUT_DEVICE_TOUCH:
		inputdev_new_device(s, dev);                 /* a touchscreen: attached there (when enabled) and used as a pointer */
		break;
	default:
		break;
	}
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&s->keyboards)) caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	wlr_seat_set_capabilities(s->seat, caps);
}

/* Pointer Options > "Hide pointer while typing": the program's last pointer is kept, to bring it back at the next move */
static void ht_surface_gone(struct wl_listener *l, void *data) { (void)data; wl_list_remove(&l->link); HT.surface = NULL; HT.client = NULL; }
static void ht_remember(struct wlr_seat_client *c, struct wlr_surface *sf, int hx, int hy) {
	if (HT.surface) { wl_list_remove(&HT.gone.link); HT.surface = NULL; }
	HT.client = c; HT.hx = hx; HT.hy = hy;
	if (sf) { HT.surface = sf; HT.gone.notify = ht_surface_gone; wl_signal_add(&sf->events.destroy, &HT.gone); }
}
static void pointer_unhide(struct wh_server *s) {
	if (!HT.hidden) return;
	HT.hidden = false;
	if (HT.client && s->seat->pointer_state.focused_client == HT.client) wlr_cursor_set_surface(s->cursor, HT.surface, HT.hx, HT.hy);
	else wlr_cursor_set_xcursor(s->cursor, s->xcursor_mgr, "default");
}
static void seat_request_cursor(struct wl_listener *l, void *data) {
	struct wh_server *s = wl_container_of(l, s, request_cursor);
	struct wlr_seat_pointer_request_set_cursor_event *e = data;
	struct wlr_seat_client *focused = s->seat->pointer_state.focused_client;
	if (focused == e->seat_client) {
		ht_remember(e->seat_client, e->surface, e->hotspot_x, e->hotspot_y);
		if (!HT.hidden) wlr_cursor_set_surface(s->cursor, e->surface, e->hotspot_x, e->hotspot_y);
	}
}

/* Pointer Options > "Show location of pointer when I press the CTRL key" */
static struct { struct wlr_scene_buffer *sb; struct wl_event_source *timer; int64_t t0; struct wh_server *s; } LOC;
#define LOC_SIZE 120
#define LOC_MS 600
static int64_t loc_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static int loc_tick(void *data) {
	(void)data;
	double t = (loc_now() - LOC.t0) / (double)LOC_MS;
	if (t >= 1 || !LOC.sb) { if (LOC.sb) wlr_scene_node_destroy(&LOC.sb->node); LOC.sb = NULL; return 0; }
	struct wlr_buffer *b = frame_locate_buffer(t, LOC_SIZE);
	wlr_scene_buffer_set_buffer(LOC.sb, b); wlr_buffer_drop(b);
	wlr_scene_node_set_position(&LOC.sb->node, (int)LOC.s->cursor->x - LOC_SIZE / 2, (int)LOC.s->cursor->y - LOC_SIZE / 2);
	wl_event_source_timer_update(LOC.timer, output_frame_interval_ms());
	return 0;
}
void input_locate_pointer(struct wh_server *s) {
	LOC.s = s; LOC.t0 = loc_now();
	if (!LOC.sb) LOC.sb = wlr_scene_buffer_create(s->layers[LAYER_OVERLAY], NULL);
	if (!LOC.timer) LOC.timer = wl_event_loop_add_timer(wl_display_get_event_loop(s->display), loc_tick, NULL);
	loc_tick(NULL);
}

static void seat_request_set_selection(struct wl_listener *l, void *data) {
	struct wh_server *s = wl_container_of(l, s, request_set_selection);
	struct wlr_seat_request_set_selection_event *e = data;
	wlr_seat_set_selection(s->seat, e->source, e->serial);
}

/* ~/.config/wayhorn/cursor: theme=<xcursor theme> size=<pixels> (Mouse Properties > Pointers writes it) */
void input_cursor_reload(struct wh_server *s) {
	char theme[96] = "", line[160];
	int size = 24;
	const char *home = getenv("HOME");
	char p[600];
	snprintf(p, sizeof p, "%s/.config/wayhorn/cursor", home ? home : ".");
	FILE *f = fopen(p, "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			int v;
			line[strcspn(line, "\r\n")] = 0;
			if (!strncmp(line, "theme=", 6)) snprintf(theme, sizeof theme, "%s", line + 6);
			else if (sscanf(line, "size=%d", &v) == 1 && v >= 12 && v <= 128) size = v;
		}
		fclose(f);
	}
	{ /* ~/.config/wayhorn/scale (percent, from Adjust font size): programs started from now on are scaled */
		char sp[600]; int pct = 100;
		snprintf(sp, sizeof sp, "%s/.config/wayhorn/scale", home ? home : ".");
		FILE *sf = fopen(sp, "r");
		if (sf) { if (fscanf(sf, "%d", &pct) != 1) pct = 100; fclose(sf); }
		char v[16];
		snprintf(v, sizeof v, "%d", pct >= 150 ? 2 : 1); setenv("GDK_SCALE", v, 1);
		snprintf(v, sizeof v, "%.2f", pct / 100.0); setenv("QT_SCALE_FACTOR", v, 1);
	}
	if (theme[0]) setenv("XCURSOR_THEME", theme, 1);          /* programs started from now on follow it too */
	char sz[16]; snprintf(sz, sizeof sz, "%d", size); setenv("XCURSOR_SIZE", sz, 1);
	struct wlr_xcursor_manager *old = s->xcursor_mgr;
	s->xcursor_mgr = wlr_xcursor_manager_create(theme[0] ? theme : NULL, size);
	if (old) wlr_xcursor_manager_destroy(old);
	if (s->cursor) wlr_cursor_set_xcursor(s->cursor, s->xcursor_mgr, "default");
}

/* diagnostics: every keyboard-focus change goes to the log with the caller chain (WAYHORN_FOCUS_LOG=0 turns it off) */
static struct wl_listener l_kb_focus;
static const char *surface_name(struct wlr_surface *sf, char *buf, size_t n) {
	if (!sf) return "(none)";
	struct wlr_layer_surface_v1 *ls = wlr_layer_surface_v1_try_from_wlr_surface(wlr_surface_get_root_surface(sf));
	if (ls) { snprintf(buf, n, "layer:%s", ls->namespace ? ls->namespace : "?"); return buf; }
	struct wlr_xdg_toplevel *tl = wlr_xdg_toplevel_try_from_wlr_surface(sf);
	if (tl) { snprintf(buf, n, "xdg:%s", tl->app_id ? tl->app_id : "?"); return buf; }
	return "other";
}
static void kb_focus_changed(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_seat_keyboard_focus_change_event *e = data;
	char a[96], b[96];
	fprintf(stderr, "[focus] keyboard %s -> %s\n", surface_name(e->old_surface, a, sizeof a), surface_name(e->new_surface, b, sizeof b));
	void *bt[10]; int n = backtrace(bt, 10);
	backtrace_symbols_fd(bt, n, 2);
}

void server_init_input(struct wh_server *s) {
	s->mod = pick_modifier();
	s->cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(s->cursor, s->output_layout);
	s->xcursor_mgr = NULL;
	input_cursor_reload(s);

	inputdev_init(s);
	s->cursor_motion.notify = cursor_motion;
	wl_signal_add(&s->cursor->events.motion, &s->cursor_motion);
	s->cursor_motion_abs.notify = cursor_motion_abs;
	wl_signal_add(&s->cursor->events.motion_absolute, &s->cursor_motion_abs);
	s->cursor_button.notify = cursor_button;
	wl_signal_add(&s->cursor->events.button, &s->cursor_button);
	s->cursor_axis.notify = cursor_axis;
	wl_signal_add(&s->cursor->events.axis, &s->cursor_axis);
	s->cursor_frame.notify = cursor_frame;
	wl_signal_add(&s->cursor->events.frame, &s->cursor_frame);

	wl_list_init(&s->keyboards);
	s->new_input.notify = server_new_input;
	wl_signal_add(&s->backend->events.new_input, &s->new_input);
	s->seat = wlr_seat_create(s->display, "seat0");
	if (!getenv("WAYHORN_FOCUS_LOG") || strcmp(getenv("WAYHORN_FOCUS_LOG"), "0")) { l_kb_focus.notify = kb_focus_changed; wl_signal_add(&s->seat->keyboard_state.events.focus_change, &l_kb_focus); }
	s->request_cursor.notify = seat_request_cursor;
	wl_signal_add(&s->seat->events.request_set_cursor, &s->request_cursor);
	s->request_set_selection.notify = seat_request_set_selection;
	wl_signal_add(&s->seat->events.request_set_selection, &s->request_set_selection);
	input_extras_init(s);

	/* headless test runs have no input devices, so no client would ever get a wl_pointer or wl_keyboard:
	 * WAYHORN_FAKE_INPUT=1 gives the seat both (driven through the dev IPC: ptr / btn / key) */
	if (getenv("WAYHORN_FAKE_INPUT")) {
		static struct wlr_keyboard fake_kb;
		wlr_keyboard_init(&fake_kb, NULL, "wayhorn-fake-keyboard");
		struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
		struct xkb_keymap *km = xkb_keymap_new_from_names(ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
		wlr_keyboard_set_keymap(&fake_kb, km);
		xkb_keymap_unref(km);
		xkb_context_unref(ctx);
		wlr_seat_set_keyboard(s->seat, &fake_kb);
		wlr_seat_set_capabilities(s->seat, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
	}
}
