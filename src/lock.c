/* ext-session-lock-v1: the screen locker (wayhorn-lock) asks us to lock. We cover
 * every output with black immediately, then show the client's lock surfaces on
 * top. While locked, keybindings are off and only lock surfaces get input. */
#include <stdlib.h>
#include <time.h>

#include "wayhorn.h"

struct lock_surface {
	struct wh_server *server;
	struct wlr_session_lock_surface_v1 *surface;
	struct wl_listener map, destroy;
};

static void lock_surface_map(struct wl_listener *l, void *data) {
	(void)data;
	struct lock_surface *ls = wl_container_of(l, ls, map);
	struct wh_server *s = ls->server;
	/* the lock UI takes the keyboard */
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(s->seat);
	if (kb)
		wlr_seat_keyboard_notify_enter(s->seat, ls->surface->surface, kb->keycodes,
			kb->num_keycodes, &kb->modifiers);
}

static void lock_surface_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct lock_surface *ls = wl_container_of(l, ls, destroy);
	wl_list_remove(&ls->map.link);
	wl_list_remove(&ls->destroy.link);
	free(ls);
}

static void lock_new_surface(struct wl_listener *l, void *data) {
	struct wh_server *s = wl_container_of(l, s, lock_new_surface);
	struct wlr_session_lock_surface_v1 *surf = data;
	struct wlr_output *out = surf->output;
	struct wlr_box box;
	wlr_output_layout_get_box(s->output_layout, out, &box);
	wlr_session_lock_surface_v1_configure(surf, box.width, box.height);

	struct lock_surface *ls = calloc(1, sizeof *ls);
	ls->server = s;
	ls->surface = surf;
	if (s->lock_tree) {
		struct wlr_scene_tree *t = wlr_scene_subsurface_tree_create(s->lock_tree, surf->surface);
		if (t) wlr_scene_node_set_position(&t->node, box.x, box.y);
	}
	ls->map.notify = lock_surface_map;
	wl_signal_add(&surf->surface->events.map, &ls->map);
	ls->destroy.notify = lock_surface_destroy;
	wl_signal_add(&surf->events.destroy, &ls->destroy);
}

static void lock_unlock(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_server *s = wl_container_of(l, s, lock_unlock);
	s->locked = false;
	power_lock_changed(s, false);
	if (s->lock_tree) { wlr_scene_node_destroy(&s->lock_tree->node); s->lock_tree = NULL; }
	view_focus_topmost(s);
}

static void lock_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_server *s = wl_container_of(l, s, lock_destroy);
	wl_list_remove(&s->lock_new_surface.link);
	wl_list_remove(&s->lock_unlock.link);
	wl_list_remove(&s->lock_destroy.link);
	s->lock = NULL;
	/* the client vanished without unlocking (it crashed, or lost its screens while the machine slept): we stay locked behind
	 * the cover, so start a new lock client or nobody could ever type a password. At most once a second, so a crash cannot loop. */
	if (s->locked) {
		static time_t last;
		time_t now = time(NULL);
		if (now != last) { last = now; wlr_log(WLR_INFO, "the lock client is gone while locked: starting another"); spawn_sibling("wayhorn-lock"); }
	}
}

static void new_lock(struct wl_listener *l, void *data) {
	struct wh_server *s = wl_container_of(l, s, new_lock);
	struct wlr_session_lock_v1 *lock = data;
	if (s->lock) { /* somebody else already holds the lock */
		wlr_session_lock_v1_destroy(lock);
		return;
	}
	s->lock = lock;
	s->locked = true;
	power_lock_changed(s, true);

	/* cover everything right away; the client's surfaces go on top of it */
	if (!s->lock_tree) {
		s->lock_tree = wlr_scene_tree_create(s->layers[LAYER_LOCK]);
		struct wlr_box all;
		wlr_output_layout_get_box(s->output_layout, NULL, &all);
		static const float black[4] = { 0, 0, 0, 1 };
		struct wlr_scene_rect *cover = wlr_scene_rect_create(s->lock_tree, all.width, all.height, black);
		wlr_scene_node_set_position(&cover->node, all.x, all.y);
	}
	wlr_seat_pointer_clear_focus(s->seat);
	wlr_seat_keyboard_notify_clear_focus(s->seat);

	s->lock_new_surface.notify = lock_new_surface;
	wl_signal_add(&lock->events.new_surface, &s->lock_new_surface);
	s->lock_unlock.notify = lock_unlock;
	wl_signal_add(&lock->events.unlock, &s->lock_unlock);
	s->lock_destroy.notify = lock_destroy;
	wl_signal_add(&lock->events.destroy, &s->lock_destroy);

	wlr_session_lock_v1_send_locked(lock);
}

void server_init_lock(struct wh_server *s) {
	s->lock_mgr = wlr_session_lock_manager_v1_create(s->display);
	s->new_lock.notify = new_lock;
	wl_signal_add(&s->lock_mgr->events.new_lock, &s->new_lock);
}
