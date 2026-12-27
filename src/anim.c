#define _DEFAULT_SOURCE
/* Window animations. The scene graph can't scale or fade a whole subtree, so an
 * animation records every node under a window's tree (position, size, colour)
 * and then, each frame, re-applies them scaled and faded about the window centre.
 *   open      : fade + grow in
 *   close     : the window is already gone, so a ghost (frame + last buffer) fades out
 *   minimize  : shrink toward the taskbar button while fading
 *   restore   : the reverse
 * WAYHORN_NO_ANIM=1 turns them off; WAYHORN_ANIM_SLOW=<n> stretches them n times. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "wayhorn.h"

#define MAXN 320

enum akind { A_OPEN, A_CLOSE, A_MIN, A_RESTORE };

struct anode {
	struct wlr_scene_node *node;      /* NULL once wlroots destroyed it (the content subtree is wlroots' to free) */
	struct wl_listener destroy;
	int bx, by, bw, bh;
	float bc[4];
};

struct anim {
	struct wl_list link;
	struct wh_view *view;       /* NULL for a ghost */
	struct wlr_scene_tree *tree;   /* NULL once something destroyed it under us */
	struct wl_listener tree_destroy;
	enum akind kind;
	int64_t t0;
	int dur;
	int n;
	struct anode nodes[MAXN];
	int rootx, rooty;
	double W, H;
	double tx, ty;                 /* minimize target centre (layout coords) */
	struct wlr_buffer *snap;       /* ghost: locked last buffer */
};

struct fade {
	struct wl_list link;
	struct wh_view *view;
	double from, to;
	int64_t t0;
	int dur;
};

struct slide {
	struct wl_list link;
	struct wh_view *view;
	int fx, fy, tx, ty;
	int fw, fh, tw, th;          /* content size from / to */
	int64_t t0, deadline;
	bool finishing;              /* animation done, waiting for the client's commit at the target size */
	int dur;
};

static struct {
	struct wh_server *s;
	struct wl_list slides;
	struct wl_list list;
	struct wl_list fades;
	struct wl_event_source *timer;
	double slow;
	bool off;
} A;

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---------- recording and applying ---------- */

static void anode_destroyed(struct wl_listener *l, void *data) {
	(void)data;
	struct anode *n = wl_container_of(l, n, destroy);
	wl_list_remove(&n->destroy.link);
	n->node = NULL;
}

static void tree_destroyed(struct wl_listener *l, void *data) {
	(void)data;
	struct anim *a = wl_container_of(l, a, tree_destroy);
	wl_list_remove(&a->tree_destroy.link);
	a->tree = NULL;
}

static void collect(struct anim *a, struct wlr_scene_node *node) {
	if (a->n >= MAXN) return;
	struct anode *n = &a->nodes[a->n++];
	memset(n, 0, sizeof *n);
	n->node = node;
	n->destroy.notify = anode_destroyed;
	wl_signal_add(&node->events.destroy, &n->destroy);
	n->bx = node->x;
	n->by = node->y;
	switch (node->type) {
	case WLR_SCENE_NODE_RECT: {
		struct wlr_scene_rect *r = wlr_scene_rect_from_node(node);
		n->bw = r->width; n->bh = r->height;
#ifdef SCENEFX_RECT_HAS_FILL
		memcpy(n->bc, r->fill.solid_color, sizeof n->bc);
#else
		memcpy(n->bc, r->color, sizeof n->bc);
#endif
		break;
	}
	case WLR_SCENE_NODE_SHADOW: {
		struct wlr_scene_shadow *s = wlr_scene_shadow_from_node(node);
		n->bw = s->width; n->bh = s->height;
		memcpy(n->bc, s->color, sizeof n->bc);
		break;
	}
	case WLR_SCENE_NODE_BLUR: {
		struct wlr_scene_blur *b = wlr_scene_blur_from_node(node);
		n->bw = b->width; n->bh = b->height;
		break;
	}
	case WLR_SCENE_NODE_BUFFER: {
		struct wlr_scene_buffer *sb = wlr_scene_buffer_from_node(node);
		n->bw = sb->dst_width; n->bh = sb->dst_height;
		break;
	}
	case WLR_SCENE_NODE_TREE: {
		struct wlr_scene_tree *t = wlr_scene_tree_from_node(node);
		struct wlr_scene_node *child;
		wl_list_for_each(child, &t->children, link) collect(a, child);
		break;
	}
	default: break;
	}
}

static int sz(int base, double s) {
	int v = (int)lround(base * s);
	return v < 1 ? 1 : v;
}

/* scale s and opacity op about the centre (cx, cy) */
static void apply(struct anim *a, double s, double op, double cx, double cy) {
	if (!a->tree) return;               /* the tree was destroyed under us: nothing left to move */
	wlr_scene_node_set_position(&a->tree->node, (int)lround(cx - s * a->W / 2), (int)lround(cy - s * a->H / 2));
	for (int i = 0; i < a->n; i++) {
		struct anode *n = &a->nodes[i];
		if (!n->node) continue;
		wlr_scene_node_set_position(n->node, (int)lround(n->bx * s), (int)lround(n->by * s));
		float col[4] = { n->bc[0] * (float)op, n->bc[1] * (float)op, n->bc[2] * (float)op, n->bc[3] * (float)op };
		switch (n->node->type) {
		case WLR_SCENE_NODE_RECT: {
			struct wlr_scene_rect *r = wlr_scene_rect_from_node(n->node);
			wlr_scene_rect_set_size(r, sz(n->bw, s), sz(n->bh, s));
			wlr_scene_rect_set_color(r, col);
			break;
		}
		case WLR_SCENE_NODE_SHADOW: {
			struct wlr_scene_shadow *sh = wlr_scene_shadow_from_node(n->node);
			wlr_scene_shadow_set_size(sh, sz(n->bw, s), sz(n->bh, s));
			wlr_scene_shadow_set_color(sh, col);
			break;
		}
		case WLR_SCENE_NODE_BLUR: {
			struct wlr_scene_blur *b = wlr_scene_blur_from_node(n->node);
			wlr_scene_blur_set_size(b, sz(n->bw, s), sz(n->bh, s));
			wlr_scene_blur_set_alpha(b, (float)op);
			break;
		}
		case WLR_SCENE_NODE_BUFFER: {
			struct wlr_scene_buffer *sb = wlr_scene_buffer_from_node(n->node);
			if (n->bw > 0 && n->bh > 0) wlr_scene_buffer_set_dest_size(sb, sz(n->bw, s), sz(n->bh, s));
			wlr_scene_buffer_set_opacity(sb, (float)op);
			break;
		}
		default: break;
		}
	}
}

/* ---------- lifecycle ---------- */

static void rearm(void) {
	if (A.timer && (!wl_list_empty(&A.list) || !wl_list_empty(&A.fades) || !wl_list_empty(&A.slides)))
		wl_event_source_timer_update(A.timer, output_frame_interval_ms());
}

static void free_anim(struct anim *a) {
	if (a->tree) wl_list_remove(&a->tree_destroy.link);
	for (int i = 0; i < a->n; i++) if (a->nodes[i].node) wl_list_remove(&a->nodes[i].destroy.link);
	wl_list_remove(&a->link);
	if (a->view) a->view->anim = NULL;
	if (a->snap) wlr_buffer_unlock(a->snap);
	free(a);
}

static void finish(struct anim *a) {
	/* back to the exact base state first */
	apply(a, 1.0, 1.0, a->rootx + a->W / 2, a->rooty + a->H / 2);
	switch (a->kind) {
	case A_OPEN: case A_RESTORE:
		if (a->view) view_frame_update(a->view); /* refresh colours/sizes that may have changed */
		break;
	case A_MIN:
		if (a->tree) wlr_scene_node_set_enabled(&a->tree->node, false);
		break;
	case A_CLOSE:
		if (a->tree) wlr_scene_node_destroy(&a->tree->node);   /* (destroying it frees the listener, which a->tree = NULL then skips) */
		break;
	}
	free_anim(a);
}

static struct anim *start(struct wh_view *v, struct wlr_scene_tree *tree, enum akind k, int dur,
		double W, double H, const struct wlr_scene_node *skip) {
	struct anim *a = calloc(1, sizeof *a);
	a->view = v;
	a->tree = tree;
	a->kind = k;
	a->dur = (int)(dur * A.slow);
	if (a->dur < 1) a->dur = 1;
	a->W = W; a->H = H;
	a->rootx = tree->node.x; a->rooty = tree->node.y;
	a->tree_destroy.notify = tree_destroyed;
	wl_signal_add(&tree->node.events.destroy, &a->tree_destroy);
	struct wlr_scene_node *child;
	/* `skip` is compared by address only; it may be about to be freed by wlroots */
	wl_list_for_each(child, &tree->children, link) if (child != skip) collect(a, child);
	a->t0 = now_ms();
	wl_list_insert(&A.list, &a->link);
	if (v) v->anim = a;
	rearm();
	return a;
}

static void frame_size(struct wh_view *v, double *W, double *H) {
	*W = v->width + 2 * FRAME_BORDER;
	*H = v->height + FRAME_TITLE + FRAME_BORDER;
}

void anim_cancel(struct wh_view *v) {
	if (!v || !v->anim) return;
	struct anim *a = v->anim;
	apply(a, 1.0, 1.0, a->rootx + a->W / 2, a->rooty + a->H / 2);
	free_anim(a);
}

/* ---------- easing ---------- */

static double ease_out(double t) { double u = 1 - t; return 1 - u * u * u; }

static void slide_finish(struct slide *sl) {
	struct wh_view *v = sl->view;
	wl_list_remove(&sl->link);
	free(sl);
	if (!v->tree) return;
	v->fw_ov = v->fh_ov = 0;
	wlr_scene_subsurface_tree_set_clip(&v->content->node, NULL);
	view_frame_update(v);
}

static int on_tick(void *data) {
	(void)data;
	int64_t now = now_ms();
	struct anim *a, *tmp;
	wl_list_for_each_safe(a, tmp, &A.list, link) {
		if (!a->tree) { free_anim(a); continue; }
		double t = (double)(now - a->t0) / a->dur;
		if (t >= 1.0) { finish(a); continue; }
		double cx0 = a->rootx + a->W / 2, cy0 = a->rooty + a->H / 2;
		switch (a->kind) {
		case A_OPEN: {
			double e = ease_out(t);
			apply(a, 0.92 + 0.08 * e, e, cx0, cy0);
			break;
		}
		case A_CLOSE:
			apply(a, 1.0 - 0.07 * t, 1.0 - t * t, cx0, cy0);
			break;
		case A_MIN: case A_RESTORE: {
			/* p: how "minimized" the window looks. 0 = normal, 1 = at the button, gone */
			double p = a->kind == A_MIN ? t * t : (1 - t) * (1 - t);
			apply(a, 1.0 - 0.88 * p, 1.0 - p, cx0 + (a->tx - cx0) * p, cy0 + (a->ty - cy0) * p);
			break;
		}
		}
	}
	struct slide *sl, *stmp;
	wl_list_for_each_safe(sl, stmp, &A.slides, link) {
		struct wh_view *v = sl->view;
		if (!v->tree) { wl_list_remove(&sl->link); free(sl); continue; }
		double t = (double)(now - sl->t0) / sl->dur;
		if (t >= 1.0) t = 1.0;
		double e = ease_out(t);
		wlr_scene_node_set_position(&v->tree->node, sl->fx + (int)lround((sl->tx - sl->fx) * e),
			sl->fy + (int)lround((sl->ty - sl->fy) * e));
		int w = sl->fw + (int)lround((sl->tw - sl->fw) * e), h = sl->fh + (int)lround((sl->th - sl->fh) * e);
		if (t >= 1.0) {
			w = sl->tw; h = sl->th;
			if (!sl->finishing) { sl->finishing = true; sl->deadline = now + 400; }
			/* hold the target frame until the client has caught up (or give up after 400 ms) */
			if ((v->width == sl->tw && v->height == sl->th) || now >= sl->deadline) {
				slide_finish(sl);
				continue;
			}
		}
		v->fw_ov = w < 1 ? 1 : w; v->fh_ov = h < 1 ? 1 : h;
		struct wlr_box clip = { 0, 0, v->fw_ov, v->fh_ov };
		wlr_scene_subsurface_tree_set_clip(&v->content->node, &clip);
		view_frame_update(v);
	}
	/* Aero Peek fades */
	struct fade *f, *ftmp;
	wl_list_for_each_safe(f, ftmp, &A.fades, link) {
		double t = (double)(now - f->t0) / f->dur;
		if (t >= 1.0) t = 1.0;
		f->view->peek = f->from + (f->to - f->from) * ease_out(t);
		view_apply_peek(f->view);
		if (t >= 1.0) { wl_list_remove(&f->link); free(f); }
	}
	rearm();
	return 0;
}

/* ---------- public API ---------- */

void anim_init(struct wh_server *s) {
	A.s = s;
	wl_list_init(&A.list);
	wl_list_init(&A.fades);
	wl_list_init(&A.slides);
	const char *off = getenv("WAYHORN_NO_ANIM");
	A.off = off && *off ? strcmp(off, "0") != 0 : gpu_light();     /* WAYHORN_NO_ANIM=0 keeps them on slow graphics */
	const char *slow = getenv("WAYHORN_ANIM_SLOW");
	A.slow = slow ? atof(slow) : 1.0;
	if (A.slow < 0.1) A.slow = 1.0;
	A.timer = wl_event_loop_add_timer(wl_display_get_event_loop(s->display), on_tick, NULL);
}

void anim_open(struct wh_view *v) {
	if (A.off || !v->tree) return;
	anim_cancel(v);
	double W, H;
	frame_size(v, &W, &H);
	struct anim *a = start(v, v->tree, A_OPEN, 190, W, H, NULL);
	apply(a, 0.92, 0.0, a->rootx + W / 2, a->rooty + H / 2); /* no one-frame flash at full size */
}

static void minimize_target(struct wh_view *v, struct anim *a) {
	if (v->has_min_box) {
		a->tx = v->min_box.x + v->min_box.width / 2.0;
		a->ty = v->min_box.y + v->min_box.height / 2.0;
	} else { /* no taskbar button known: sink toward the bottom centre of the screen */
		struct wlr_box area;
		if (usable_area_at(v->server, a->rootx, a->rooty, &area)) {
			a->tx = area.x + area.width / 2.0;
			a->ty = area.y + area.height + 20;
		} else { a->tx = a->rootx + a->W / 2; a->ty = a->rooty + a->H + 200; }
	}
}

/* returns true if an animation took over hiding the window */
bool anim_minimize(struct wh_view *v) {
	if (A.off || !v->tree) return false;
	anim_cancel(v);
	double W, H;
	frame_size(v, &W, &H);
	struct anim *a = start(v, v->tree, A_MIN, 230, W, H, NULL);
	minimize_target(v, a);
	return true;
}

void anim_restore(struct wh_view *v) {
	if (A.off || !v->tree) return;
	anim_cancel(v);
	double W, H;
	frame_size(v, &W, &H);
	struct anim *a = start(v, v->tree, A_RESTORE, 230, W, H, NULL);
	minimize_target(v, a);
	apply(a, 0.12, 0.0, a->tx, a->ty); /* start at the button, invisible */
}

/* The window's toplevel is being destroyed: keep its frame tree alive as a fading
 * ghost, with a snapshot of the last buffer where the content was. */
bool anim_ghost(struct wh_view *v) {
	anim_cancel(v);                      /* always: the view is about to be freed, and a running animation points into it */
	anim_forget_view(v);
	if (A.off || !v->tree || v->minimized || v->width < 1) return false;
	struct wlr_scene_tree *tree = v->tree;
	if (!tree->node.enabled) return false;
	struct wlr_buffer *snap = NULL;
	if (v->last_buf) {
		snap = wlr_buffer_lock(v->last_buf);
		struct wlr_scene_buffer *sb = wlr_scene_buffer_create(tree, snap);
		wlr_scene_buffer_set_dest_size(sb, v->width, v->height);
		wlr_scene_node_set_position(&sb->node, FRAME_BORDER, FRAME_TITLE);
	}
	double W, H;
	frame_size(v, &W, &H);
	/* the content subtree belongs to wlroots and is destroyed with the surface: leave it
	 * out of the ghost, the snapshot buffer stands in for it */
	struct anim *a = start(NULL, tree, A_CLOSE, 160, W, H, v->content ? &v->content->node : NULL);
	a->snap = snap;
	v->tree = NULL; /* now owned by the ghost */
	/* the view is freed right after this; a stale node.data would make view_at() (hit-testing
	 * the ghost while it fades) dereference freed memory when the pointer is over it */
	tree->node.data = NULL;
	return true;
}

/* a window that was just moved/resized to its final place slides and grows there from (fx, fy, fw x fh) */
void anim_slide(struct wh_view *v, int fx, int fy, int fw, int fh, int tw, int th) {
	anim_slide_end(v);
	if (A.off || !v->tree) return;
	int tx = v->tree->node.x, ty = v->tree->node.y;
	if (fx == tx && fy == ty && fw == tw && fh == th) return;
	struct slide *sl = calloc(1, sizeof *sl);
	sl->view = v;
	sl->fx = fx; sl->fy = fy; sl->tx = tx; sl->ty = ty;
	sl->fw = fw; sl->fh = fh; sl->tw = tw; sl->th = th;
	sl->dur = (int)(180 * A.slow);
	sl->t0 = now_ms();
	wlr_scene_node_set_position(&v->tree->node, fx, fy);
	v->fw_ov = fw; v->fh_ov = fh;
	wl_list_insert(&A.slides, &sl->link);
	rearm();
}

/* stop a slide, leaving the window at its destination */
void anim_slide_end(struct wh_view *v) {
	struct slide *sl, *tmp;
	wl_list_for_each_safe(sl, tmp, &A.slides, link)
		if (sl->view == v) {
			if (v->tree) wlr_scene_node_set_position(&v->tree->node, sl->tx, sl->ty);
			slide_finish(sl);
		}
}

static void forget_fades(struct wh_view *v) {
	struct fade *f, *tmp;
	wl_list_for_each_safe(f, tmp, &A.fades, link)
		if (f->view == v) { wl_list_remove(&f->link); free(f); }
}

void anim_forget_view(struct wh_view *v) {
	struct slide *sl, *stmp;
	wl_list_for_each_safe(sl, stmp, &A.slides, link)
		if (sl->view == v) { wl_list_remove(&sl->link); free(sl); }
	forget_fades(v);
}

/* animate view->peek toward target (0 = normal, 1 = glass outline) */
void anim_fade_peek(struct wh_view *v, double target) {
	forget_fades(v);
	if (A.off || fabs(v->peek - target) < 0.001) {
		v->peek = target;
		view_apply_peek(v);
		return;
	}
	struct fade *f = calloc(1, sizeof *f);
	f->view = v;
	f->from = v->peek;
	f->to = target;
	f->dur = (int)(160 * A.slow);
	f->t0 = now_ms();
	wl_list_insert(&A.fades, &f->link);
	rearm();
}
