/* The volume / brightness OSD: what the laptop keys show (src/mediakeys.c reads the level the helper script prints).
 * Vista had none of its own (laptop makers added theirs): a window-glass panel, bottom centre of the screen with the pointer,
 * a speaker or a sun and a bar of 16 segments (shell art in frame_osd_content), gone 1.5 s after the last key. It takes the
 * window frames' glass, like Alt+Tab: their blur strength, tint (Window Color and Appearance), reflection and outline. */
#include <stdlib.h>

#include "wayhorn.h"

#define OSD_W 280
#define OSD_H 64
#define OSD_ABOVE 110          /* its bottom, above the screen's bottom (the taskbar is 30) */

static struct { struct wlr_scene_tree *tree; struct wlr_scene_buffer *content; struct wl_event_source *timer; struct wh_server *s; int px, py; } O;

static void osd_close(void) {
	if (O.tree) wlr_scene_node_destroy(&O.tree->node);
	O.tree = NULL; O.content = NULL;
}
static int on_timer(void *data) { (void)data; osd_close(); return 0; }

static void osd_build(struct wh_server *s) {
	struct wlr_output *wo = wlr_output_layout_output_at(s->output_layout, s->cursor->x, s->cursor->y);
	if (!wo) return;
	struct wlr_box ob; wlr_output_layout_get_box(s->output_layout, wo, &ob);
	O.px = ob.x + (ob.width - OSD_W) / 2; O.py = ob.y + ob.height - OSD_ABOVE - OSD_H;
	O.tree = wlr_scene_tree_create(s->layers[LAYER_OVERLAY]);
	wlr_scene_node_set_position(&O.tree->node, O.px, O.py);
	float tint[4], dark[4], light[4], texture, blur_k;
	glass_style(tint, dark, light, &texture, &blur_k);
	const int R = FRAME_RADIUS;
	struct wlr_scene_blur *blur = wlr_scene_blur_create(O.tree, OSD_W, OSD_H);
	wlr_scene_blur_set_corner_radius(blur, R);
	wlr_scene_blur_set_alpha(blur, blur_k);
	struct wlr_scene_rect *bg = wlr_scene_rect_create(O.tree, OSD_W, OSD_H, tint);
	wlr_scene_rect_set_corner_radius(bg, R);
	struct wlr_scene_buffer *refl = wlr_scene_buffer_create(O.tree, frame_reflection_buffer());
	wlr_scene_buffer_set_corner_radius(refl, R);
	glass_reflection_place(s, refl, O.px, O.py, OSD_W, OSD_H, texture);
	struct { int x, y, w, h; } d[4] = { { R, 0, OSD_W - 2 * R, 1 }, { R, OSD_H - 1, OSD_W - 2 * R, 1 }, { 0, R, 1, OSD_H - 2 * R }, { OSD_W - 1, R, 1, OSD_H - 2 * R } };
	struct { int x, y, w, h; } l[4] = { { R, 1, OSD_W - 2 * R, 1 }, { R, OSD_H - 2, OSD_W - 2 * R, 1 }, { 1, R, 1, OSD_H - 2 * R }, { OSD_W - 2, R, 1, OSD_H - 2 * R } };
	for (int i = 0; i < 4; i++) {
		struct wlr_scene_rect *e = wlr_scene_rect_create(O.tree, d[i].w, d[i].h, dark); wlr_scene_node_set_position(&e->node, d[i].x, d[i].y);
		e = wlr_scene_rect_create(O.tree, l[i].w, l[i].h, light); wlr_scene_node_set_position(&e->node, l[i].x, l[i].y);
		struct wlr_buffer *cb = frame_corner_buffer(i, R, dark, light);
		if (cb) { struct wlr_scene_buffer *c = wlr_scene_buffer_create(O.tree, cb); wlr_buffer_drop(cb);
			wlr_scene_node_set_position(&c->node, (i & 1) ? OSD_W - R : 0, (i & 2) ? OSD_H - R : 0); }
	}
	O.content = wlr_scene_buffer_create(O.tree, NULL);
}

/* kind 0 volume, 1 brightness; value 0..100 */
void osd_show(struct wh_server *s, int kind, int value, bool muted) {
	O.s = s;
	if (!O.timer) O.timer = wl_event_loop_add_timer(wl_display_get_event_loop(s->display), on_timer, NULL);
	if (!O.tree) osd_build(s);
	if (!O.tree) return;
	if (value < 0) value = 0;
	if (value > 100) value = 100;
	struct wlr_buffer *b = frame_osd_content(OSD_W, OSD_H, kind, value, muted);
	wlr_scene_buffer_set_buffer(O.content, b);
	wlr_buffer_drop(b);
	wl_event_source_timer_update(O.timer, 1500);
}
