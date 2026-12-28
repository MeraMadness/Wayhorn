/* The window menu: right-click a title bar (or Alt/Super+Space). Restore, Minimize,
 * Maximize, Close, drawn like a Vista context menu. Acts on click; any click elsewhere closes it. */
#include <stdlib.h>

#include "wayhorn.h"

#define MENU_W 168
#define N_ITEMS 7

static struct {
	struct wlr_scene_buffer *sb;
	struct wh_view *view;
	int x, y, w, h;
	int hover;
	const char *labels[N_ITEMS], *keys[N_ITEMS];
	int glyph[N_ITEMS];
	bool enabled[N_ITEMS], sep[N_ITEMS];
	bool fixed;   /* a dialog: only Move and Close, like Vista */
	int n, act[N_ITEMS];   /* shown rows and the action of the full list) each stands for */
} M;

bool sysmenu_active(void) { return M.sb != NULL; }

void sysmenu_close(void) {
	if (!M.sb) return;
	wlr_scene_node_destroy(&M.sb->node);
	M.sb = NULL;
	M.view = NULL;
}

static void redraw(void) {
	int h;
	struct wlr_buffer *b = frame_menu_buffer(M.labels, M.keys, M.glyph, M.n - 1, M.enabled, M.sep, M.n, M.hover, MENU_W, &h);
	wlr_scene_buffer_set_buffer(M.sb, b);
	wlr_scene_buffer_set_dest_size(M.sb, MENU_W, h);
	wlr_buffer_drop(b);
	M.h = h;
}

void sysmenu_open(struct wh_server *s, struct wh_view *view, int x, int y) {
	sysmenu_close();
	M.view = view;
	/* Vista's list. Move and Size are shown but unavailable: they need a keyboard-driven grab the compositor lacks */
	static const char *lab[N_ITEMS] = { "&Restore", "&Move", "&Size", "Mi&nimize", "Ma&ximize", "Always on &Top", "&Close" };
	for (int i = 0; i < N_ITEMS; i++) { M.labels[i] = lab[i]; M.keys[i] = NULL; M.glyph[i] = 0; M.sep[i] = false; M.enabled[i] = true; }
	M.enabled[0] = view->maximized || view->snapped;
	M.enabled[1] = !view->maximized;                              /* Move: the window follows the pointer until a click */
	M.enabled[2] = !view->maximized && !view_is_fixed(view);
	M.enabled[4] = !view->maximized;
	M.fixed = view_is_fixed(view);
	M.glyph[0] = 1; M.glyph[3] = 2; M.glyph[4] = 3; M.glyph[5] = view->ontop ? 5 : 0; M.glyph[6] = 4;
	M.sep[5] = true;                                              /* not in Vista: kept apart from its own */
	M.keys[6] = "Alt+F4"; M.sep[6] = true;
	M.n = N_ITEMS;
	for (int i = 0; i < N_ITEMS; i++) M.act[i] = i;
	if (M.fixed) { /* Vista's dialogs: Move and Close only, and ours */
		const char *l1 = M.labels[1], *l5 = M.labels[5], *l6 = M.labels[6], *k6 = M.keys[6];
		bool e1 = M.enabled[1];
		M.labels[0] = l1; M.keys[0] = NULL; M.glyph[0] = 0; M.sep[0] = false; M.enabled[0] = e1; M.act[0] = 1;
		M.labels[1] = l5; M.keys[1] = NULL; M.glyph[1] = M.glyph[5]; M.sep[1] = true; M.enabled[1] = true; M.act[1] = 5;
		M.labels[2] = l6; M.keys[2] = k6; M.glyph[2] = 4; M.sep[2] = true; M.enabled[2] = true; M.act[2] = 6;
		M.n = 3;
	}
	M.hover = -1;
	M.w = MENU_W;
	M.sb = wlr_scene_buffer_create(s->layers[LAYER_OVERLAY], NULL);
	redraw();
	/* keep it on the output the click was on */
	struct wlr_box area;
	if (usable_area_at(s, x, y, &area)) {
		if (x + M.w > area.x + area.width) x = area.x + area.width - M.w;
		if (y + M.h > area.y + area.height) y = area.y + area.height - M.h;
	}
	M.x = x; M.y = y;
	wlr_scene_node_set_position(&M.sb->node, x, y);
}

static int item_at(double x, double y) {
	if (x < M.x || x >= M.x + M.w || y < M.y || y >= M.y + M.h) return -1;
	double yy = M.y + 3;
	for (int i = 0; i < M.n; i++) {
		if (M.sep[i]) yy += 6;
		if (y >= yy && y < yy + MENU_ROW_H) return i;
		yy += MENU_ROW_H;
	}
	return -1;
}

void sysmenu_motion(struct wh_server *s, double x, double y) {
	(void)s;
	if (!M.sb) return;
	int i = item_at(x, y);
	if (i != M.hover) { M.hover = i; redraw(); }
}

void sysmenu_press(struct wh_server *s, double x, double y) {
	if (!M.sb) return;
	int i = item_at(x, y);
	struct wh_view *v = M.view;
	bool ok = i >= 0 && M.enabled[i];
	sysmenu_close();
	if (!ok || !v) return;
	/* the view may have gone while the menu was open */
	struct wh_view *it;
	bool alive = false;
	wl_list_for_each(it, &s->views, link) if (it == v) alive = true;
	if (!alive) return;
	int act = M.act[i];
	switch (act) {
	case 0:
		if (v->maximized) view_set_maximized(v, false);
		else if (v->snapped) view_unsnap(v);
		break;
	case 1: case 2: { /* the pointer jumps to the title bar (Move) or the bottom-right corner (Size) and the window follows it */
		int fw = v->width + 2 * FRAME_BORDER;
		if (act == 1) {
			wlr_cursor_warp(s->cursor, NULL, v->tree->node.x + fw / 2, v->tree->node.y + FRAME_TITLE / 2);
			begin_move(v);
		} else {
			wlr_cursor_warp(s->cursor, NULL, v->tree->node.x + fw - FRAME_BORDER, v->tree->node.y + FRAME_TITLE + v->height);
			begin_resize(v, WLR_EDGE_RIGHT | WLR_EDGE_BOTTOM);
		}
		s->grab_sticky = true;
		break;
	}
	case 3: view_set_minimized(v, true); break;
	case 4: view_set_maximized(v, true); break;
	case 5: view_set_ontop(v, !v->ontop); break;
	case 6: view_close(v); break;
	}
}

/* dev: press the centre of item i exactly as a click would */
void sysmenu_pick(struct wh_server *s, int i) {
	if (!M.sb || i < 0 || i >= M.n) return;
	double y = M.y + 3;
	for (int k = 0; k < i; k++) y += MENU_ROW_H + (M.sep[k + 1] ? 6 : 0);
	sysmenu_press(s, M.x + M.w / 2.0, y + MENU_ROW_H / 2.0);
}
