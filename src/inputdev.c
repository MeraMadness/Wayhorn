/* Laptop and tablet input: touchpad settings (tap to click, scrolling, typing protection), touchscreens, and touchpad gestures.
 *
 * ~/.config/wayhorn/input (all optional; shown with their defaults):
 *     tap=1            a tap on the touchpad clicks (two fingers: right click, three: middle)
 *     tap_drag=1       tap, then tap and hold to drag
 *     drag_lock=1      while dragging that way, the finger may leave the touchpad for a moment and go on
 *     natural_scroll=0 content follows the fingers (the way phones do)
 *     dwt=1            the touchpad ignores your palm while you type
 *     scroll=two_finger   or edge
 *     accel=0.0        pointer speed, -1 (slow) .. 1 (fast)         accel_profile=adaptive|flat
 *     touchpad_accel=0.0  the same for touchpads alone; without this line they follow accel
 *     left_handed=0
 *     wheel_lines=3    lines one notch of the wheel scrolls (Mouse Properties > Wheel; -1: one screen); wheel_chars=3 sideways
 *     hide_typing=1    the pointer hides while you type (Pointer Options)
 *     ctrl_locate=0    pressing CTRL alone shows where the pointer is (Pointer Options)
 *     three_finger_drag=1  three fingers move the window under the pointer, without a click (without this line: as gestures)
 *     gestures=1       four-finger swipes: left/right change workspace, up opens Flip 3D, down shows the desktop; three fingers
 *                      do the same where there is no window to move, or everywhere with three_finger_drag=0
 *     touch=1          a touchscreen works as a pointer: tap = click, hold = right click, drag, two fingers = scroll
 * Pinch and hold gestures are handed on to the programs (zoom in a browser or a viewer). */
#define _GNU_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/input-event-codes.h>
#include <libinput.h>
#include <wlr/backend/libinput.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_pointer_gestures_v1.h>
#include <wlr/types/wlr_touch.h>

#include "wayhorn.h"

struct cfg {
	bool tap, tap_drag, natural, dwt, left_handed, gestures, touch, drag_lock;
	int drag3;              /* -1: not in the file */
	double accel, pad_accel; /* pad_accel -2: not in the file */ int profile; bool edge_scroll;
	int wheel_lines, wheel_chars; bool hide_typing, ctrl_locate;
};
static const struct cfg C0 = { true, true, false, true, false, true, true, true, -1, 0.0, -2, 0, false, 3, 3, true, false };
static struct cfg C = C0;

static struct wh_server *S;
static struct wlr_pointer_gestures_v1 *gest;

static void load_cfg(void) {
	const char *home = getenv("HOME"), *xc = getenv("XDG_CONFIG_HOME"); char path[700], line[200];
	if (xc && *xc) snprintf(path, sizeof path, "%s/wayhorn/input", xc); else snprintf(path, sizeof path, "%s/.config/wayhorn/input", home ? home : ".");
	C = C0;
	FILE *f = fopen(path, "r"); if (!f) { C.drag3 = C.gestures; return; }
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0; char *eq = strchr(line, '='); if (!eq || line[0] == '#') continue; *eq = 0; const char *v = eq + 1; bool on = atoi(v) != 0 || !strcmp(v, "yes") || !strcmp(v, "true");
		if (!strcmp(line, "tap")) C.tap = on; else if (!strcmp(line, "tap_drag")) C.tap_drag = on; else if (!strcmp(line, "natural_scroll")) C.natural = on;
		else if (!strcmp(line, "dwt")) C.dwt = on; else if (!strcmp(line, "left_handed")) C.left_handed = on; else if (!strcmp(line, "gestures")) C.gestures = on;
		else if (!strcmp(line, "touch")) C.touch = on; else if (!strcmp(line, "accel")) C.accel = fmax(-1, fmin(1, atof(v)));
		else if (!strcmp(line, "accel_profile")) C.profile = !strcmp(v, "flat") ? 1 : 0; else if (!strcmp(line, "scroll")) C.edge_scroll = !strcmp(v, "edge");
		else if (!strcmp(line, "wheel_lines")) C.wheel_lines = atoi(v); else if (!strcmp(line, "wheel_chars")) C.wheel_chars = atoi(v);
		else if (!strcmp(line, "drag_lock")) C.drag_lock = on; else if (!strcmp(line, "three_finger_drag")) C.drag3 = on;
		else if (!strcmp(line, "touchpad_accel")) C.pad_accel = fmax(-1, fmin(1, atof(v)));
		else if (!strcmp(line, "hide_typing")) C.hide_typing = on; else if (!strcmp(line, "ctrl_locate")) C.ctrl_locate = on;
	}
	fclose(f);
	if (C.drag3 < 0) C.drag3 = C.gestures;
}

/* ---- the devices ---- */
static void configure_pointer(struct wlr_input_device *dev) {
	if (!wlr_input_device_is_libinput(dev)) return;
	struct libinput_device *h = wlr_libinput_get_device_handle(dev); if (!h) return;
	bool pad = libinput_device_config_tap_get_finger_count(h) > 0;
	if (pad) {
		libinput_device_config_tap_set_enabled(h, C.tap ? LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED);
		libinput_device_config_tap_set_drag_enabled(h, C.tap_drag ? LIBINPUT_CONFIG_DRAG_ENABLED : LIBINPUT_CONFIG_DRAG_DISABLED);
		libinput_device_config_tap_set_drag_lock_enabled(h, C.drag_lock ? LIBINPUT_CONFIG_DRAG_LOCK_ENABLED : LIBINPUT_CONFIG_DRAG_LOCK_DISABLED);
		libinput_device_config_tap_set_button_map(h, LIBINPUT_CONFIG_TAP_MAP_LRM);
		if (libinput_device_config_dwt_is_available(h)) libinput_device_config_dwt_set_enabled(h, C.dwt ? LIBINPUT_CONFIG_DWT_ENABLED : LIBINPUT_CONFIG_DWT_DISABLED);
		uint32_t m = libinput_device_config_scroll_get_methods(h);
		if (C.edge_scroll && (m & LIBINPUT_CONFIG_SCROLL_EDGE)) libinput_device_config_scroll_set_method(h, LIBINPUT_CONFIG_SCROLL_EDGE);
		else if (m & LIBINPUT_CONFIG_SCROLL_2FG) libinput_device_config_scroll_set_method(h, LIBINPUT_CONFIG_SCROLL_2FG);
		uint32_t cm = libinput_device_config_click_get_methods(h);
		if (cm & LIBINPUT_CONFIG_CLICK_METHOD_CLICKFINGER) libinput_device_config_click_set_method(h, LIBINPUT_CONFIG_CLICK_METHOD_CLICKFINGER);   /* one finger: left, two: right (like a Mac or Windows Precision) */
	}
	if (libinput_device_config_scroll_has_natural_scroll(h)) libinput_device_config_scroll_set_natural_scroll_enabled(h, C.natural);
	if (libinput_device_config_accel_is_available(h)) {
		libinput_device_config_accel_set_profile(h, C.profile ? LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT : LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE);
		libinput_device_config_accel_set_speed(h, pad && C.pad_accel >= -1 ? C.pad_accel : C.accel);
	}
	if (libinput_device_config_left_handed_is_available(h)) libinput_device_config_left_handed_set(h, C.left_handed);
}

/* a touchscreen belongs to the monitor libinput says it is built into (the laptop panel); without that, the whole layout */
static void map_touch(struct wlr_input_device *dev) {
	if (!wlr_input_device_is_libinput(dev)) return;
	struct libinput_device *h = wlr_libinput_get_device_handle(dev); const char *name = h ? libinput_device_get_output_name(h) : NULL;
	struct wh_output *o;
	wl_list_for_each(o, &S->outputs, link) {
		if ((name && !strcmp(o->wlr_output->name, name)) || (!name && (!strncmp(o->wlr_output->name, "eDP", 3) || !strncmp(o->wlr_output->name, "LVDS", 4) || !strncmp(o->wlr_output->name, "DSI", 3)))) {
			wlr_cursor_map_input_to_output(S->cursor, dev, o->wlr_output); return; }
	}
}

/* the pointers, so Mouse Properties can change them while they are plugged in */
static struct pdev { struct wlr_input_device *dev; struct wl_listener gone; } *pdevs[32];
static void pdev_gone(struct wl_listener *l, void *data) {
	(void)data;
	for (int i = 0; i < 32; i++) if (pdevs[i] && &pdevs[i]->gone == l) { wl_list_remove(&l->link); free(pdevs[i]); pdevs[i] = NULL; }
}
void inputdev_reload(void) {                                            /* "input reload": ~/.config/wayhorn/input again, on every pointer */
	load_cfg();
	for (int i = 0; i < 32; i++) if (pdevs[i]) configure_pointer(pdevs[i]->dev);
}
/* how much one notch of the wheel scrolls, against libinput's three lines: Vista's "lines at a time" (one screen: about 8x) */
double inputdev_scroll_factor(bool vertical) {
	int n = vertical ? C.wheel_lines : C.wheel_chars;
	return n < 0 ? 8.0 : n == 0 ? 0.0 : n / 3.0;
}
bool inputdev_hide_typing(void) { return C.hide_typing; }
bool inputdev_ctrl_locate(void) { return C.ctrl_locate; }

void inputdev_new_device(struct wh_server *s, struct wlr_input_device *dev) {
	S = s;
	if (dev->type == WLR_INPUT_DEVICE_POINTER) {
		configure_pointer(dev);
		for (int i = 0; i < 32; i++) if (!pdevs[i]) { pdevs[i] = calloc(1, sizeof *pdevs[i]); pdevs[i]->dev = dev; pdevs[i]->gone.notify = pdev_gone; wl_signal_add(&dev->events.destroy, &pdevs[i]->gone); break; }
	}
	else if (dev->type == WLR_INPUT_DEVICE_TOUCH && C.touch) { wlr_cursor_attach_input_device(s->cursor, dev); map_touch(dev); }
}

/* ---- touchscreen as a pointer ---- */
enum { T_IDLE, T_PENDING, T_DRAG, T_SCROLL, T_DONE };
static struct { int state, fingers; double sx, sy, y1, y2; int id1, id2; struct wl_event_source *timer; double acc; } T;
static struct wl_listener l_down, l_up, l_motion, l_cancel;

static void touch_pos(struct wlr_touch *t, double x, double y, double *lx, double *ly) { wlr_cursor_absolute_to_layout_coords(S->cursor, t ? &t->base : NULL, x, y, lx, ly); }
static void release_all(void) { if (T.state == T_DRAG) input_dev_button(S, false, BTN_LEFT); T.state = T_IDLE; T.fingers = 0; if (T.timer) wl_event_source_timer_update(T.timer, 0); }
static int long_press(void *d) { (void)d; if (T.state == T_PENDING) { input_dev_button(S, true, BTN_RIGHT); input_dev_button(S, false, BTN_RIGHT); T.state = T_DONE; } return 0; }

static void touch_down(struct wl_listener *l, void *data) {
	(void)l; struct wlr_touch_down_event *e = data; double lx, ly; touch_pos(e->touch, e->x, e->y, &lx, &ly);
	power_activity(S);
	if (!T.timer) T.timer = wl_event_loop_add_timer(wl_display_get_event_loop(S->display), long_press, NULL);
	if (T.fingers == 0) {
		input_dev_motion(S, lx, ly); T.state = T_PENDING; T.sx = lx; T.sy = ly; T.id1 = e->touch_id; T.fingers = 1; T.y1 = ly;
		wl_event_source_timer_update(T.timer, 550);
	} else if (T.fingers == 1) {
		if (T.state == T_DRAG) input_dev_button(S, false, BTN_LEFT);
		T.state = T_SCROLL; T.fingers = 2; T.id2 = e->touch_id; T.y2 = ly; T.acc = 0; wl_event_source_timer_update(T.timer, 0);
	}
}
static void touch_motion(struct wl_listener *l, void *data) {
	(void)l; struct wlr_touch_motion_event *e = data; double lx, ly; touch_pos(e->touch, e->x, e->y, &lx, &ly);
	if (T.state == T_SCROLL) {
		double *y = e->touch_id == T.id1 ? &T.y1 : e->touch_id == T.id2 ? &T.y2 : NULL; if (!y) return;
		double d = ly - *y; *y = ly; T.acc += d / 2;                      /* two fingers move: their average is the scroll */
		if (fabs(T.acc) >= 1) { input_dev_axis(S, -T.acc); T.acc = 0; }
		return;
	}
	if (e->touch_id != T.id1) return;
	if (T.state == T_PENDING && hypot(lx - T.sx, ly - T.sy) > 10) { wl_event_source_timer_update(T.timer, 0); input_dev_motion(S, T.sx, T.sy); input_dev_button(S, true, BTN_LEFT); T.state = T_DRAG; }
	if (T.state == T_DRAG) input_dev_motion(S, lx, ly);
}
static void touch_up(struct wl_listener *l, void *data) {
	(void)l; struct wlr_touch_up_event *e = data;
	if (T.state == T_SCROLL) { if (--T.fingers <= 0) { T.state = T_IDLE; T.fingers = 0; } else if (e->touch_id == T.id1) T.id1 = T.id2; return; }
	if (e->touch_id != T.id1) return;
	if (T.state == T_PENDING) { input_dev_button(S, true, BTN_LEFT); input_dev_button(S, false, BTN_LEFT); }           /* a tap */
	release_all();
}
static void touch_cancel(struct wl_listener *l, void *data) { (void)l; (void)data; release_all(); }

/* ---- touchpad gestures ---- */
static struct { int fingers; double dx, dy; bool mine, move; } G;
static struct wl_listener l_sb, l_su, l_se, l_pb, l_pu, l_pe, l_hb, l_he;

static void swipe_begin(struct wl_listener *l, void *data) {
	(void)l; struct wlr_pointer_swipe_begin_event *e = data; power_activity(S);
	G.fingers = e->fingers; G.dx = G.dy = 0;
	G.move = C.drag3 && e->fingers == 3 && input_swipe_move_begin(S);     /* the window under the pointer goes with the fingers */
	G.mine = G.move || C.gestures;
	if (!G.mine && gest) wlr_pointer_gestures_v1_send_swipe_begin(gest, S->seat, e->time_msec, e->fingers);
}
static void swipe_update(struct wl_listener *l, void *data) {
	(void)l; struct wlr_pointer_swipe_update_event *e = data;
	if (G.move) { power_activity(S); input_swipe_move(S, e->dx, e->dy); }
	else if (G.mine) { G.dx += e->dx; G.dy += e->dy; }
	else if (gest) wlr_pointer_gestures_v1_send_swipe_update(gest, S->seat, e->time_msec, e->dx, e->dy);
}
static void swipe_end(struct wl_listener *l, void *data) {
	(void)l; struct wlr_pointer_swipe_end_event *e = data;
	if (G.move) { G.move = false; input_swipe_move_end(S); return; }      /* cancelled too: the fingers did not leave together */
	if (!G.mine) { if (gest) wlr_pointer_gestures_v1_send_swipe_end(gest, S->seat, e->time_msec, e->cancelled); return; }
	if (e->cancelled) return;
	double ax = fabs(G.dx), ay = fabs(G.dy);
	if (ax > ay && ax > 70) input_gesture(S, G.dx < 0 ? GESTURE_LEFT : GESTURE_RIGHT);
	else if (ay > ax && ay > 70) input_gesture(S, G.dy < 0 ? GESTURE_UP : GESTURE_DOWN);
}
static void pinch_begin(struct wl_listener *l, void *data) { (void)l; struct wlr_pointer_pinch_begin_event *e = data; if (gest) wlr_pointer_gestures_v1_send_pinch_begin(gest, S->seat, e->time_msec, e->fingers); }
static void pinch_update(struct wl_listener *l, void *data) { (void)l; struct wlr_pointer_pinch_update_event *e = data; if (gest) wlr_pointer_gestures_v1_send_pinch_update(gest, S->seat, e->time_msec, e->dx, e->dy, e->scale, e->rotation); }
static void pinch_end(struct wl_listener *l, void *data) { (void)l; struct wlr_pointer_pinch_end_event *e = data; if (gest) wlr_pointer_gestures_v1_send_pinch_end(gest, S->seat, e->time_msec, e->cancelled); }
static void hold_begin(struct wl_listener *l, void *data) { (void)l; struct wlr_pointer_hold_begin_event *e = data; if (gest) wlr_pointer_gestures_v1_send_hold_begin(gest, S->seat, e->time_msec, e->fingers); }
static void hold_end(struct wl_listener *l, void *data) { (void)l; struct wlr_pointer_hold_end_event *e = data; if (gest) wlr_pointer_gestures_v1_send_hold_end(gest, S->seat, e->time_msec, e->cancelled); }

void inputdev_init(struct wh_server *s) {
	S = s; load_cfg();
	gest = wlr_pointer_gestures_v1_create(s->display);
	struct wlr_cursor *c = s->cursor;
#define HOOK(sig, l, fn) do { (l).notify = fn; wl_signal_add(&c->events.sig, &(l)); } while (0)
	HOOK(touch_down, l_down, touch_down); HOOK(touch_up, l_up, touch_up); HOOK(touch_motion, l_motion, touch_motion); HOOK(touch_cancel, l_cancel, touch_cancel);
	HOOK(swipe_begin, l_sb, swipe_begin); HOOK(swipe_update, l_su, swipe_update); HOOK(swipe_end, l_se, swipe_end);
	HOOK(pinch_begin, l_pb, pinch_begin); HOOK(pinch_update, l_pu, pinch_update); HOOK(pinch_end, l_pe, pinch_end);
	HOOK(hold_begin, l_hb, hold_begin); HOOK(hold_end, l_he, hold_end);
#undef HOOK
}

void inputdev_fini(void) {
	struct wl_listener *all[] = { &l_down, &l_up, &l_motion, &l_cancel, &l_sb, &l_su, &l_se, &l_pb, &l_pu, &l_pe, &l_hb, &l_he };
	for (size_t i = 0; i < sizeof all / sizeof *all; i++) if (all[i]->link.next) wl_list_remove(&all[i]->link);
}

/* dev IPC "swipe begin N", "swipe move DX DY", "swipe end": fake fingers on a touchpad */
void inputdev_dev_swipe(struct wh_server *s, int kind, int fingers, double dx, double dy) {
	S = s;
	if (kind == 0) { struct wlr_pointer_swipe_begin_event e = { .fingers = fingers }; swipe_begin(NULL, &e); }
	else if (kind == 1) { struct wlr_pointer_swipe_update_event e = { .fingers = G.fingers, .dx = dx, .dy = dy }; swipe_update(NULL, &e); }
	else { struct wlr_pointer_swipe_end_event e = { 0 }; swipe_end(NULL, &e); }
}
/* dev IPC (tools/dev-ipc.py "tdown ID X Y" "tmove ID X Y" "tup ID", X and Y from 0 to 1): a fake touchscreen, to test the pointer emulation without one */
void inputdev_dev_touch(struct wh_server *s, int kind, int id, double x, double y) {
	S = s;
	if (kind == 0) { struct wlr_touch_down_event e = { .touch = NULL, .touch_id = id, .x = x, .y = y }; touch_down(NULL, &e); }
	else if (kind == 1) { struct wlr_touch_motion_event e = { .touch = NULL, .touch_id = id, .x = x, .y = y }; touch_motion(NULL, &e); }
	else { struct wlr_touch_up_event e = { .touch = NULL, .touch_id = id }; touch_up(NULL, &e); }
}
