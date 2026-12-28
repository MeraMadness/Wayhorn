/* wlr-layer-shell: backgrounds, panels (taskbar, sidebar), menus, overlays.
 * Surfaces whose namespace starts with "wayhorn-" get an Aero backdrop blur,
 * masked to the painted (non-transparent) part of the surface. */
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "wayhorn.h"

struct wh_layer {
	struct wl_list link;
	struct wh_server *server;
	struct wlr_layer_surface_v1 *ls;
	struct wlr_scene_tree *root;          /* holds blur + surface */
	struct wlr_scene_layer_surface_v1 *scene;
	struct wlr_scene_blur *blur;          /* NULL unless glass */
	struct wlr_scene_buffer *refl;        /* the Aero reflection streaks (Start menu) */
	bool mapped;
	bool fade_ns;                         /* opens with a short fade + rise (the Start menu) */
	int64_t fade_t0;                      /* 0 = not fading */
	struct wl_listener commit, map, unmap, destroy;
};

/* The taskbar gets its own scene layer above other TOP surfaces so the Start
 * orb stays visible on top of an open Start menu. */
static enum wh_layer_idx layer_index(const struct wlr_layer_surface_v1 *ls,
		enum zwlr_layer_shell_v1_layer l) {
	if (l == ZWLR_LAYER_SHELL_V1_LAYER_TOP && ls->namespace &&
			!strcmp(ls->namespace, "wayhorn-taskbar"))
		return LAYER_PANEL;
	switch (l) {
	case ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND: return LAYER_BG;
	case ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM:     return LAYER_BOTTOM;
	case ZWLR_LAYER_SHELL_V1_LAYER_TOP:        return LAYER_TOP;
	default:                                   return LAYER_OVERLAY;
	}
}

/* the tray flyouts (volume, network, clock) stay above an always-on-top Sidebar, which shares their layer */
void layers_raise_flyouts(struct wh_server *s) {
	struct wh_layer *l;
	wl_list_for_each(l, &s->layer_surfaces, link) {
		const char *ns = l->ls->namespace; size_t n = ns ? strlen(ns) : 0;
		if (l->root && n > 7 && !strcmp(ns + n - 7, "-flyout")) wlr_scene_node_raise_to_top(&l->root->node);
	}
}

static struct wlr_scene_buffer *find_buffer(struct wlr_scene_tree *tree) {
	struct wlr_scene_node *child;
	wl_list_for_each(child, &tree->children, link) {
		if (child->type == WLR_SCENE_NODE_BUFFER)
			return wlr_scene_buffer_from_node(child);
		if (child->type == WLR_SCENE_NODE_TREE) {
			struct wlr_scene_buffer *b = find_buffer(wlr_scene_tree_from_node(child));
			if (b) return b;
		}
	}
	return NULL;
}

/* the same screen-fixed reflection texture the window frames use: the menu shows the part of it that lies under it */
static void layer_update_reflection(struct wh_layer *l) {
	if (!l->refl) return;
	struct wh_server *s = l->server;
	int w = l->ls->surface->current.width, h = l->ls->surface->current.height;
	if (w < 2 || h < 2) { wlr_scene_node_set_enabled(&l->refl->node, false); return; }
	/* the Start menu surface also holds the room for its flyout and the overhanging picture: the glass is only the menu itself */
	const int bx = 2, by = 24, bw = 406, bh = 506;
	/* only Vista's menu is glass: the Classic Start menu (as tall as the screen, its menu at the bottom) has no streaks */
	if (w < bx + bw || h != by + bh) { wlr_scene_node_set_enabled(&l->refl->node, false); return; }
	w = bw; h = bh;
	int lx, ly;
	wlr_scene_node_coords(&l->scene->tree->node, &lx, &ly);
	lx += bx; ly += by;
	struct wlr_output *wo = wlr_output_layout_output_at(s->output_layout, lx + w / 2.0, ly + h / 2.0);
	struct wlr_box ob = { 0, 0, 1720, 720 };
	if (wo) wlr_output_layout_get_box(s->output_layout, wo, &ob);
	if (ob.width < 1 || ob.height < 1) return;
	double sx = 1720.0 / ob.width, sy = 720.0 / ob.height;
	struct wlr_fbox src = { (lx - ob.x) * sx, (ly - ob.y) * sy, w * sx, h * sy };
	if (src.x < 0) { src.width += src.x; src.x = 0; } if (src.y < 0) { src.height += src.y; src.y = 0; }
	if (src.x + src.width > 1720) src.width = 1720 - src.x; if (src.y + src.height > 720) src.height = 720 - src.y;
	if (src.width < 1 || src.height < 1) { wlr_scene_node_set_enabled(&l->refl->node, false); return; }
	wlr_scene_node_set_enabled(&l->refl->node, true);
	wlr_scene_buffer_set_source_box(l->refl, &src);
	wlr_scene_buffer_set_dest_size(l->refl, (int)(src.width / sx), (int)(src.height / sy));
	wlr_scene_node_set_position(&l->refl->node, l->scene->tree->node.x + bx + (int)(src.x / sx) - (lx - ob.x), l->scene->tree->node.y + by + (int)(src.y / sy) - (ly - ob.y));
	wlr_scene_buffer_set_corner_radius(l->refl, 8);
	wlr_scene_buffer_set_opacity(l->refl, 0.85f * g_refl / 0.75f > 1 ? 1 : 0.85f * g_refl / 0.75f);
}

static void layer_update_blur(struct wh_layer *l) {
	layer_update_reflection(l);
	if (!l->blur) return;
	struct wlr_scene_tree *t = l->scene->tree;
	int w = l->ls->surface->current.width, h = l->ls->surface->current.height;
	wlr_scene_node_set_position(&l->blur->node, t->node.x, t->node.y);
	wlr_scene_blur_set_size(l->blur, w > 0 ? w : 1, h > 0 ? h : 1);

	if (!wlr_scene_blur_get_transparency_mask_source(l->blur)) {
		struct wlr_scene_buffer *buf = find_buffer(t);
		if (buf) wlr_scene_blur_set_transparency_mask_source(l->blur, buf);
	}
}

/* ---------- open fade ---------- */

#define FADE_MS   150
#define FADE_RISE 8

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void set_tree_opacity(struct wlr_scene_tree *tree, float op) {
	struct wlr_scene_node *child;
	wl_list_for_each(child, &tree->children, link) {
		if (child->type == WLR_SCENE_NODE_BUFFER)
			wlr_scene_buffer_set_opacity(wlr_scene_buffer_from_node(child), op);
		else if (child->type == WLR_SCENE_NODE_TREE)
			set_tree_opacity(wlr_scene_tree_from_node(child), op);
	}
}

/* Per output frame: step the open fade of fading layer surfaces. A client commit may reset the
 * buffer opacity, so it is re-applied every frame until the fade ends. */
void layers_animate(struct wh_server *s) {
	struct wh_layer *l;
	int64_t now = 0;
	wl_list_for_each(l, &s->layer_surfaces, link) {
		/* the sidebar's glass pane: its blur is masked by the surface alpha, so with the gadgets' soft drop shadows it would
		 * leave dark blurred halos around them. Blur exists only while the pointer is over the sidebar (the pane is showing). */
		if (l->blur && l->ls->namespace && !strcmp(l->ls->namespace, "wayhorn-sidebar")) {
			bool in = false;
			if (l->mapped && s->cursor) {
				int lx, ly; wlr_scene_node_coords(&l->scene->tree->node, &lx, &ly);
				int w = l->ls->surface->current.width, h = l->ls->surface->current.height;
				in = s->cursor->x >= lx && s->cursor->x < lx + w && s->cursor->y >= ly && s->cursor->y < ly + h;
			}
			if (g_lhglass && g_scheme == SCHEME_AERO) in = l->mapped;     /* 4074's Sidebar is always a pane */
			wlr_scene_node_set_enabled(&l->blur->node, in && g_sblur > 0.01f);
			wlr_scene_blur_set_alpha(l->blur, g_sblur);
		}
		else if (l->blur && l->mapped) wlr_scene_node_set_enabled(&l->blur->node, !(g_crystal && g_scheme == SCHEME_AERO));   /* Crystal: clear, never blurred */
		if (!l->fade_t0) continue;
		if (!now) now = now_ms();
		double t = (double)(now - l->fade_t0) / FADE_MS;
		if (t > 1) t = 1;
		double u = 1 - t, e = 1 - u * u * u;
		set_tree_opacity(l->scene->tree, (float)e);
		if (l->blur) wlr_scene_blur_set_alpha(l->blur, (float)e);
		wlr_scene_node_set_position(&l->root->node, 0, (int)((1 - e) * FADE_RISE + 0.5));
		if (t >= 1) l->fade_t0 = 0;
	}
}

void layers_arrange(struct wh_server *s) {
	struct wh_output *out;
	wl_list_for_each(out, &s->outputs, link) {
		struct wlr_box full;
		wlr_output_layout_get_box(s->output_layout, out->wlr_output, &full);
		struct wlr_box usable = full;

		/* exclusive-zone surfaces first so they carve space for the rest;
		 * higher layers first within each pass */
		/* build 4074 (a Longhorn style): the Sidebar runs the whole height of the screen and the taskbar stops at it, so the
		 * Sidebar carves its space first */
		extern bool g_lh_style;
		struct wh_layer *sb = NULL;
		if (g_lh_style) {
			struct wh_layer *l;
			wl_list_for_each(l, &s->layer_surfaces, link)
				if (l->ls->output == out->wlr_output && l->ls->initialized && l->ls->current.exclusive_zone > 0 && l->ls->namespace && !strcmp(l->ls->namespace, "wayhorn-sidebar")) sb = l;
			if (sb) { wlr_scene_layer_surface_v1_configure(sb->scene, &full, &usable); layer_update_blur(sb); }
		}
		for (int pass = 0; pass < 2; pass++) {
			for (int z = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY; z >= 0; z--) {
				struct wh_layer *l;
				wl_list_for_each(l, &s->layer_surfaces, link) {
					if (l == sb) continue;
					if (l->ls->output != out->wlr_output) continue;
					if (!l->ls->initialized) continue;
					if ((int)l->ls->current.layer != z) continue;
					bool excl = l->ls->current.exclusive_zone > 0;
					if ((pass == 0) != excl) continue;
					wlr_scene_layer_surface_v1_configure(l->scene, &full, &usable);
					layer_update_blur(l);
				}
			}
		}
		out->usable = usable;
	}
	wm_retile(s);   /* the taskbar or a monitor changed: tiled windows re-fit */
}

/* a surface may switch keyboard interactivity while open (the sidebar's notes gadget) */
static void layer_sync_keyboard(struct wh_layer *l) {
	struct wh_server *s = l->server;
	struct wlr_layer_surface_v1 *ls = l->ls;
	if (!ls->surface->mapped) return;
	bool excl = ls->current.keyboard_interactive == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;
	bool focused = s->seat->keyboard_state.focused_surface == ls->surface;
	if (excl && !focused) {
		struct wlr_keyboard *kb = wlr_seat_get_keyboard(s->seat);
		if (kb) wlr_seat_keyboard_notify_enter(s->seat, ls->surface, kb->keycodes, kb->num_keycodes, &kb->modifiers);
	} else if (!excl && focused) {
		view_focus_topmost(s);
	}
}

static void layer_commit(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_layer *l = wl_container_of(listener, l, commit);
	struct wlr_layer_surface_v1 *ls = l->ls;
	if (!ls->output || !ls->initialized) return;
	layer_sync_keyboard(l);

	if (ls->current.committed & WLR_LAYER_SURFACE_V1_STATE_LAYER) {
		wlr_scene_node_reparent(&l->root->node,
			l->server->layers[layer_index(ls, ls->current.layer)]);
		wm_raise_topmost(l->server);
	}
	if (ls->initial_commit || ls->current.committed != 0 ||
			l->mapped != ls->surface->mapped) {
		l->mapped = ls->surface->mapped;
		layers_arrange(l->server);
	} else {
		layer_update_blur(l);
	}
}

static void layer_map(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_layer *l = wl_container_of(listener, l, map);
	l->mapped = true;
	if (l->blur) wlr_scene_node_set_enabled(&l->blur->node, true);
	if (l->fade_ns) {
		l->fade_t0 = now_ms();
		set_tree_opacity(l->scene->tree, 0);
		if (l->blur) wlr_scene_blur_set_alpha(l->blur, 0);
	}
	layers_arrange(l->server);
	if (l->ls->current.keyboard_interactive ==
			ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE) {
		struct wlr_keyboard *kb = wlr_seat_get_keyboard(l->server->seat);
		if (kb) wlr_seat_keyboard_notify_enter(l->server->seat, l->ls->surface,
			kb->keycodes, kb->num_keycodes, &kb->modifiers);
	}
}

static void layer_unmap(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_layer *l = wl_container_of(listener, l, unmap);
	l->mapped = false;
	l->fade_t0 = 0;
	if (l->blur) wlr_scene_node_set_enabled(&l->blur->node, false);
	layers_arrange(l->server);
	/* hand keyboard focus back to the topmost window */
	if (l->server->seat->keyboard_state.focused_surface == l->ls->surface)
		view_focus_topmost(l->server);
}

static void layer_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_layer *l = wl_container_of(listener, l, destroy);
	struct wh_server *s = l->server;
	wl_list_remove(&l->commit.link);
	wl_list_remove(&l->map.link);
	wl_list_remove(&l->unmap.link);
	wl_list_remove(&l->destroy.link);
	wl_list_remove(&l->link);
	wlr_scene_node_destroy(&l->root->node);
	free(l);
	layers_arrange(s);
}

static void server_new_layer_surface(struct wl_listener *listener, void *data) {
	struct wh_server *s = wl_container_of(listener, s, new_layer_surface);
	struct wlr_layer_surface_v1 *ls = data;

	if (!ls->output) {
		ls->output = primary_output(s);
		if (!ls->output) {
			wlr_layer_surface_v1_destroy(ls);
			return;
		}
	}

	struct wh_layer *l = calloc(1, sizeof(*l));
	l->server = s;
	l->ls = ls;
	l->root = wlr_scene_tree_create(s->layers[layer_index(ls, ls->pending.layer)]);
	/* the wallpaper and the desktop's icons share a layer: on a slow computer the wallpaper comes last, and must not cover them */
	if (ls->namespace && !strcmp(ls->namespace, "wallpaper")) wlr_scene_node_lower_to_bottom(&l->root->node);
	if (ls->namespace && strncmp(ls->namespace, "wayhorn-", 8) == 0) {
		l->blur = wlr_scene_blur_create(l->root, 1, 1);
		wlr_scene_node_set_enabled(&l->blur->node, false);
		if (!strcmp(ls->namespace, "wayhorn-startmenu")) {                  /* the menu gets the window glass's reflection streaks too */
			l->refl = wlr_scene_buffer_create(l->root, frame_reflection_buffer());
			wlr_scene_node_set_enabled(&l->refl->node, false);
		}
	}
	l->scene = wlr_scene_layer_surface_v1_create(l->root, ls);
	ls->data = l;
	l->fade_ns = ls->namespace && !strcmp(ls->namespace, "wayhorn-startmenu");

	l->commit.notify = layer_commit;
	wl_signal_add(&ls->surface->events.commit, &l->commit);
	l->map.notify = layer_map;
	wl_signal_add(&ls->surface->events.map, &l->map);
	l->unmap.notify = layer_unmap;
	wl_signal_add(&ls->surface->events.unmap, &l->unmap);
	l->destroy.notify = layer_destroy;
	wl_signal_add(&ls->events.destroy, &l->destroy);
	wl_list_insert(&s->layer_surfaces, &l->link);
	wm_raise_topmost(s);                  /* a new TOP surface (the Sidebar coming back) must not cover the mixer or a flyout */
}

void layer_focus_if_interactive(struct wh_server *s, struct wlr_surface *surface) {
	struct wlr_layer_surface_v1 *ls = wlr_layer_surface_v1_try_from_wlr_surface(
		wlr_surface_get_root_surface(surface));
	if (!ls || ls->current.keyboard_interactive ==
			ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) return;
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(s->seat);
	if (!kb) return;
	wlr_seat_keyboard_notify_enter(s->seat, ls->surface, kb->keycodes,
		kb->num_keycodes, &kb->modifiers);
}

void server_init_layers(struct wh_server *s) {
	for (int i = 0; i < LAYER_COUNT; i++)
		s->layers[i] = wlr_scene_tree_create(&s->scene->tree);
	wl_list_init(&s->layer_surfaces);
	s->layer_shell = wlr_layer_shell_v1_create(s->display, 4);
	s->new_layer_surface.notify = server_new_layer_surface;
	wl_signal_add(&s->layer_shell->events.new_surface, &s->new_layer_surface);
}

/* Where a layer surface sits in layout coordinates (for taskbar button rectangles). */
bool layer_surface_origin(struct wlr_surface *surface, int *x, int *y) {
	struct wlr_layer_surface_v1 *ls = wlr_layer_surface_v1_try_from_wlr_surface(
		wlr_surface_get_root_surface(surface));
	if (!ls || !ls->data) return false;
	struct wh_layer *l = ls->data;
	*x = l->scene->tree->node.x + l->root->node.x;
	*y = l->scene->tree->node.y + l->root->node.y;
	return true;
}
