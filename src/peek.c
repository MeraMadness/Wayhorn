/* Aero Peek: while the pointer rests on the taskbar's Show desktop button, every
 * window turns into faint glass; while it rests on a window's taskbar preview,
 * only that window shows and the others turn to glass. The taskbar asks for it
 * over the compositor's socket ("peek desktop" / "peek <task index>" / "peek off"). */
#include "vista.h"

void peek_desktop(struct vista_server *s) {
	struct vista_view *v;
	s->peek_active = true;
	wl_list_for_each(v, &s->views, link)
		if (!v->minimized) anim_fade_peek(v, 1.0);
}

void peek_view(struct vista_server *s, struct vista_view *target) {
	if (!target || target->minimized) return;
	struct vista_view *v;
	s->peek_active = true;
	wl_list_for_each(v, &s->views, link)
		if (!v->minimized) anim_fade_peek(v, v == target ? 0.0 : 1.0);
	wlr_scene_node_raise_to_top(&target->tree->node); /* temporarily on top */
}

void peek_clear(struct vista_server *s) {
	if (!s->peek_active) return;
	s->peek_active = false;
	struct vista_view *v;
	wl_list_for_each(v, &s->views, link) anim_fade_peek(v, 0.0);
	/* put the stacking order back (list front = topmost) */
	wl_list_for_each_reverse(v, &s->views, link) wlr_scene_node_raise_to_top(&v->tree->node);
}
