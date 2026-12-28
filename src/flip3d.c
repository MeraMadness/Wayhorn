#define _DEFAULT_SOURCE /* M_PI */
/* Flip 3D: Win+Tab window switcher. Every window becomes a card: two textured quads
 * (the rendered window frame, and the live window content on top of it) drawn with real
 * perspective by gl3d.c into an offscreen buffer, which the scene graph shows above the
 * windows and below the taskbar. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <drm_fourcc.h>
#include <wlr/render/swapchain.h>
#include <wlr/render/allocator.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/util/transform.h>
#include <wlr/render/drm_format_set.h>

#include "wayhorn.h"

#define MAXC    12
#define NSTRIP  96            /* samples along a card's width (hit testing) */

/* Layout measured on a real Vista (1904x971 VM, Win+Tab with Computer, Computer, Welcome Center and the Desktop): a pinhole camera
 * looking at cards that are turned `angle` degrees. The cards stand on a floor line (their bottom edges recede, the left edges are
 * lined up in the receding row), each step back is a fraction of the one before, and every card has the same scale (windows 0.545 of
 * their size at 1726 px reference width), capped at max_w of the reference width for big ones such as the desktop. */
static const struct {
	double card_k;          /* card size relative to the real window size (at the reference width) */
	double max_w, max_h;    /* biggest card, as a fraction of the reference width / the screen height */
	double angle;           /* degrees each card is turned */
	double step_x, step_y;  /* first step back: fraction of the front card width (left edge) / height (bottom edge) */
	double step_z;          /* ... and depth, fraction of the front card width */
	double fall_x, fall_y, fall_z; /* each further step is this much of the previous one */
	double focal;           /* focal length, in reference widths */
	double front_x, front_y;/* the front card's left edge / bottom edge (fractions of the reference width / screen height) */
	double vanish_x, vanish_y;
} L = { 0.545, 0.50, 0.62, 23.3, 0.875, 0.454, 0.892, 0.88, 0.74, 0.93, 0.995, 0.450, 0.778, 0.50, 0.50 };

struct card {
	uint64_t seq;               /* of its surfaces' last commits (on_live) */
	struct wh_view *view;       /* NULL for the desktop card */
	bool desktop;               /* the wallpaper and icons, the last card of the ring (the real Flip 3D has one) */
	struct wlr_texture *frame_tex;   /* rendered window frame (glass, title, buttons) */
	int fw, fh;                 /* frame size incl. title bar + borders */
	int cw, ch;                 /* content size */
	struct wlr_buffer *buf;     /* the window's current buffer (locked) */
	struct wlr_texture *tex;    /* its texture, owned by the client buffer */
	struct g3_mip mip_c, mip_f; /* mipmapped copies of tex and frame_tex */
	double sx[NSTRIP + 1];      /* screen x of sample edges (hit testing) */
	double ytop[NSTRIP + 1];
	double hgt[NSTRIP + 1];
	/* the card's plane in the camera: set by layout_card, used by project() */
	double gx, gy, gz, gcw, gch, vx, vy, ca, sa, focal;
	double p;                   /* position in the stack: 0 = front */
	int64_t last_live_ms;       /* rate limit for live content refreshes */
	bool was_enabled;           /* the real window is hidden while Flip is up */
};

static struct {
	bool active, by_key;
	struct wh_server *s;
	struct wlr_scene_tree *tree;
	struct wlr_scene_rect *dim;
	struct wlr_scene_buffer *label;
	struct wlr_scene_buffer *canvas;  /* the GL-rendered cards */
	struct wlr_swapchain *swap;
	struct card cards[MAXC];
	int n, sel;
	double phase;
	struct wl_event_source *timer, *live;
	double ox, oy, ow, oh;      /* output box */
	double cx, cy;              /* projection centre */
} F;

bool flip3d_active(struct wh_server *s) { (void)s; return F.active; }

/* ---------- the desktop card ---------- */

struct dsnap { struct wlr_render_pass *pass; int ox, oy; };

/* draws the surfaces of the wallpaper and the desktop icons (not the sidebar, taskbar or menus) */
static void desk_buffer(struct wlr_scene_buffer *sb, int sx, int sy, void *data) {
	(void)sx; (void)sy;
	struct dsnap *d = data;
	struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(sb);
	if (!ss) return;
	struct wlr_layer_surface_v1 *ls = wlr_layer_surface_v1_try_from_wlr_surface(wlr_surface_get_root_surface(ss->surface));
	if (!ls || !ls->namespace || (strcmp(ls->namespace, "wallpaper") && strncmp(ls->namespace, "desktop", 7))) return;
	struct wlr_texture *tex = wlr_surface_get_texture(ss->surface);
	if (!tex) return;
	int lx, ly;
	wlr_scene_node_coords(&sb->node, &lx, &ly);
	struct wlr_fbox src;
	wlr_surface_get_buffer_source_box(ss->surface, &src);
	struct wlr_render_texture_options o = {
		.texture = tex, .src_box = src,
		.dst_box = { lx - d->ox, ly - d->oy, ss->surface->current.width, ss->surface->current.height },
		.transform = wlr_output_transform_invert(ss->surface->current.transform),
	};
	wlr_render_pass_add_texture(d->pass, &o);
}

struct wlr_buffer *desktop_snapshot(struct wh_server *s, int ox, int oy, int w, int h) {   /* also Alt+Tab's Desktop item */
	struct wlr_drm_format_set fset = {0};
	wlr_drm_format_set_add(&fset, DRM_FORMAT_ARGB8888, DRM_FORMAT_MOD_INVALID);
	const struct wlr_drm_format *fmt = wlr_drm_format_set_get(&fset, DRM_FORMAT_ARGB8888);
	struct wlr_buffer *buf = fmt ? wlr_allocator_create_buffer(s->allocator, w, h, fmt) : NULL;
	wlr_drm_format_set_finish(&fset);
	if (!buf) return NULL;
	struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(s->renderer, buf, NULL);
	if (!pass) { wlr_buffer_drop(buf); return NULL; }
	struct wlr_render_rect_options clear = { .box = { 0, 0, w, h }, .color = { 0, 0, 0, 1 }, .blend_mode = WLR_RENDER_BLEND_MODE_NONE };
	wlr_render_pass_add_rect(pass, &clear);
	struct dsnap d = { pass, ox, oy };
	wlr_scene_node_for_each_buffer(&s->layers[LAYER_BG]->node, desk_buffer, &d);
	wlr_scene_node_for_each_buffer(&s->layers[LAYER_BOTTOM]->node, desk_buffer, &d);
	if (!wlr_render_pass_submit(pass)) { wlr_buffer_drop(buf); return NULL; }
	return buf;
}

/* ---------- projection ---------- */

/* the layout is made for a 16:9 screen: on a wider one (3440x1440) it stays 16:9 in the middle instead of stretching */
static double ref_w(void) { return fmin(F.ow, F.oh * 16.0 / 9.0); }

static void card_dims(const struct card *c, double *w, double *h) {
	double k = L.card_k * ref_w() / 1726.0;
	double fit = fmin(1.0, fmin(ref_w() * L.max_w / (c->fw * k), F.oh * L.max_h / (c->fh * k)));
	*w = c->fw * k * fit;
	*h = c->fh * k * fit;
}

/* p = position in the stack (0 = front). Every strip edge is a point on the card's top
 * edge, projected as: rotate about Y, move into place, divide by the perspective term. */
static void layout_card(struct card *c, double p) {
	c->p = p;
	double W = ref_w(), H = F.oh, X0 = (F.ow - W) / 2.0;
	double cw, ch, fw, fh;
	card_dims(c, &cw, &ch);
	card_dims(&F.cards[F.sel], &fw, &fh); /* steps are relative to the front card */
	double vx = X0 + W * L.vanish_x, vy = H * L.vanish_y;
	double A = L.angle * M_PI / 180.0, ca = cos(A), sa = sin(A);
	double cum_x = p >= 0 ? (1.0 - pow(L.fall_x, p)) / (1.0 - L.fall_x) : p;
	double cum_y = p >= 0 ? (1.0 - pow(L.fall_y, p)) / (1.0 - L.fall_y) : p;
	double cum_z = p >= 0 ? (1.0 - pow(L.fall_z, p)) / (1.0 - L.fall_z) : p;
	double xl, yb, z;       /* the card's left edge, its bottom edge, and the depth of its centre */
	if (p >= 0) {
		xl = X0 + W * L.front_x - cum_x * fw * L.step_x;
		yb = H * L.front_y - cum_y * fh * L.step_y;
		z = -cum_z * fw * L.step_z;
	} else { /* a card that is leaving drifts right/down (and fades) */
		xl = X0 + W * L.front_x - p * W * 0.18;
		yb = H * L.front_y - p * H * 0.10;
		z = 0;
	}
	double x = xl + cw / 2.0 * ca, y = yb - ch / 2.0;      /* the plane's centre */
	double focal = W * L.focal;
	c->gx = x; c->gy = y; c->gz = z; c->gcw = cw; c->gch = ch;
	c->vx = vx; c->vy = vy; c->ca = ca; c->sa = sa; c->focal = focal;
	for (int i = 0; i <= NSTRIP; i++) {
		double lx = ((double)i / NSTRIP - 0.5) * cw;
		double X = lx * ca + (x - vx);
		double Z = -lx * sa + z;
		double pw = 1.0 - Z / focal;
		if (pw < 0.05) pw = 0.05;
		c->sx[i] = vx + X / pw;
		c->hgt[i] = ch / pw;
		c->ytop[i] = vy + (y - vy - ch / 2) / pw;
	}
}

static double wrap_pos(double p) {
	while (p < -0.5) p += F.n;
	while (p >= F.n - 0.5) p -= F.n;
	return p;
}

static float fade_for(double p) {
	if (p >= 0) return 1.0f;
	double a = 1.0 + p * 2.0; /* gone by p = -0.5 */
	return a < 0 ? 0 : (float)a;
}

/* Card-plane coordinates (u across, v down; both 0..1) to the screen. pw is the perspective divisor. */
static void project(const struct card *c, double u, double v, double *sx, double *sy, double *pw) {
	double lx = (u - 0.5) * c->gcw;
	double X = lx * c->ca + (c->gx - c->vx);
	double Z = -lx * c->sa + c->gz;
	double w = 1.0 - Z / c->focal;
	if (w < 0.05) w = 0.05;
	*sx = c->vx + X / w;
	*sy = c->vy + (c->gy - c->vy - c->gch / 2 + v * c->gch) / w;
	*pw = w;
}

static void quad_for(const struct card *c, double u0, double v0, double u1, double v1,
		double sx[4], double sy[4], double pw[4]) {
	static const int cu[4] = { 0, 1, 0, 1 }, cv[4] = { 0, 0, 1, 1 }; /* TL TR BL BR */
	for (int i = 0; i < 4; i++)
		project(c, cu[i] ? u1 : u0, cv[i] ? v1 : v0, &sx[i], &sy[i], &pw[i]);
}

/* draw every card, farthest first, into a fresh swapchain buffer and show it */
static void render(void) {
	if (!F.swap || !F.canvas) return;
	struct wlr_buffer *buf = wlr_swapchain_acquire(F.swap);
	if (!buf) return;
	struct wlr_render_pass *pass = g3_begin(F.s->renderer, buf);
	if (!pass) { wlr_buffer_unlock(buf); return; }
	int order[MAXC];
	for (int i = 0; i < F.n; i++) order[i] = i;
	for (int i = 0; i < F.n; i++)
		for (int j = i + 1; j < F.n; j++)
			if (F.cards[order[j]].p > F.cards[order[i]].p) { int t = order[i]; order[i] = order[j]; order[j] = t; }
	for (int k = 0; k < F.n; k++) {
		struct card *c = &F.cards[order[k]];
		float op = fade_for(c->p);
		if (op <= 0.01f) continue;
		double sx[4], sy[4], pw[4];
		quad_for(c, 0, 0, 1, 1, sx, sy, pw);
		g3_quad(c->frame_tex, &c->mip_f, sx, sy, pw, op, true);
		if (c->tex) {
			quad_for(c, (double)FRAME_BORDER / c->fw, (double)FRAME_TITLE / c->fh,
				(double)(FRAME_BORDER + c->cw) / c->fw, (double)(FRAME_TITLE + c->ch) / c->fh, sx, sy, pw);
			g3_quad(c->tex, &c->mip_c, sx, sy, pw, op, false);
		}
	}
	g3_end(pass);
	wlr_scene_buffer_set_buffer(F.canvas, buf);
	wlr_scene_buffer_set_dest_size(F.canvas, (int)F.ow, (int)F.oh);
	wlr_buffer_unlock(buf);
}

static void relayout_all(void) {
	for (int i = 0; i < F.n; i++) layout_card(&F.cards[i], wrap_pos(i - F.phase));
	render();
}

static void update_label(void) {
	return;   /* the real Flip 3D (measured on the VM, 4 s after opening) shows no title under the cards */
	const char *title = F.cards[F.sel].desktop ? "Desktop" : view_title(F.cards[F.sel].view);
	int w = frame_label_update(F.label, title ? title : "");
	wlr_scene_node_set_position(&F.label->node, (int)(F.ox + F.cx - w / 2.0), (int)(F.oy + F.oh - 130));
}

/* ---------- animation ---------- */

static int on_timer(void *data) {
	(void)data;
	if (!F.active) return 0;
	double target = F.sel, d = target - F.phase;
	/* take the short way round the ring */
	if (d > F.n / 2.0) d -= F.n;
	if (d < -F.n / 2.0) d += F.n;
	if (fabs(d) < 0.01) {
		F.phase = target;
		relayout_all();
		return 0; /* done: no re-arm */
	}
	{ /* the same speed at any refresh: 0.32 of the way per 16 ms, as it was tuned at 60 Hz */
	  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); double now = ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
	  static double last; double dt = last > 0 && now - last < 100 ? now - last : 16; last = now;
	  F.phase += d * (1 - pow(1 - 0.32, dt / 16.0)); }
	relayout_all();
	wl_event_source_timer_update(F.timer, output_frame_interval_ms());
	return 0;
}

static void render(void);
/* Live previews, part two: apps that draw into subsurfaces (video, Firefox, Qt) never commit their toplevel, so every card is also
 * re-snapshotted a few times a second while Flip 3D is up */
static void add_seq(struct wlr_surface *sf, int sx, int sy, void *data) { (void)sx; (void)sy; *(uint64_t *)data = *(uint64_t *)data * 31 + sf->current.seq + (uintptr_t)sf; }
static int on_live(void *data) {
	(void)data;
	if (!F.active) return 0;
	bool any = false;
	for (int i = 0; i < F.n; i++) {
		struct card *c = &F.cards[i];
		if (c->desktop) continue;
		uint64_t seq = 1; struct wlr_surface *sf = view_surface(c->view);      /* nothing new in any of its surfaces: the picture we have is right */
		if (sf) wlr_surface_for_each_surface(sf, add_seq, &seq);
		if (sf && seq == c->seq) continue;
		c->seq = seq;
		struct wlr_buffer *nb = view_snapshot(c->view, NULL, NULL);
		if (!nb) continue;
		struct wlr_texture *nt = wlr_texture_from_buffer(F.s->renderer, nb);
		if (!nt) { wlr_buffer_drop(nb); continue; }
		if (c->tex) wlr_texture_destroy(c->tex);
		if (c->buf) wlr_buffer_drop(c->buf);
		c->buf = nb; c->tex = nt; g3_mip_dirty(&c->mip_c); any = true;
	}
	if (any) render();
	wl_event_source_timer_update(F.live, 66);
	return 0;
}

static void kick(void) {
	if (F.timer) wl_event_source_timer_update(F.timer, 1);
}

/* ---------- open / close ---------- */

static void close_flip(void) {
	if (!F.active) return;
	F.active = false;
	if (F.timer) { wl_event_source_remove(F.timer); F.timer = NULL; }
	if (F.live) { wl_event_source_remove(F.live); F.live = NULL; }
	for (int i = 0; i < F.n; i++) {
		if (F.cards[i].view) { F.cards[i].view->peek = 0; view_apply_peek(F.cards[i].view); }
		if (F.cards[i].tex) wlr_texture_destroy(F.cards[i].tex);
		if (F.cards[i].buf) wlr_buffer_drop(F.cards[i].buf);
		if (F.cards[i].frame_tex) wlr_texture_destroy(F.cards[i].frame_tex);
		g3_mip_free(&F.cards[i].mip_c); g3_mip_free(&F.cards[i].mip_f);
	}
	if (F.swap) { wlr_swapchain_destroy(F.swap); F.swap = NULL; }
	if (F.tree) { wlr_scene_node_destroy(&F.tree->node); F.tree = NULL; }
	F.n = 0;
}

static void open_flip(struct wh_server *s, bool by_key) {
	if (F.active) return;
	memset(&F, 0, sizeof F);
	F.s = s;
	F.by_key = by_key;

	struct wlr_output *wo = wlr_output_layout_output_at(s->output_layout, s->cursor->x, s->cursor->y);
	struct wlr_box ob;
	if (!wo) return;
	wlr_output_layout_get_box(s->output_layout, wo, &ob);
	struct wlr_box area = ob;
	usable_area_at(s, s->cursor->x, s->cursor->y, &area);
	F.ox = ob.x; F.oy = ob.y; F.ow = ob.width; F.oh = ob.height;
	F.cx = area.x - ob.x + area.width * 0.5;
	F.cy = area.y - ob.y + area.height * 0.5 - 10;

	F.tree = wlr_scene_tree_create(s->layers[LAYER_FLIP]);
	wlr_scene_node_set_position(&F.tree->node, ob.x, ob.y);
	static const float dim[4] = { 0.0f, 0.0f, 0.0f, 0.50f };          /* the real Flip 3D does not blur the desktop: it halves its brightness (measured on the VM: every channel x0.50) */
	F.dim = wlr_scene_rect_create(F.tree, ob.width, ob.height, dim);
	/* an implicit modifier lets the allocator pick whatever layout is renderable */
	struct wlr_drm_format_set fset = {0};
	wlr_drm_format_set_add(&fset, DRM_FORMAT_ARGB8888, DRM_FORMAT_MOD_INVALID);
	const struct wlr_drm_format *fmt = wlr_drm_format_set_get(&fset, DRM_FORMAT_ARGB8888);
	F.swap = fmt ? wlr_swapchain_create(s->allocator, ob.width, ob.height, fmt) : NULL;
	wlr_drm_format_set_finish(&fset);
	if (!F.swap) {
		wlr_log(WLR_ERROR, "flip3d: no render target available");
		wlr_scene_node_destroy(&F.tree->node);
		F.tree = NULL;
		return;
	}
	F.canvas = wlr_scene_buffer_create(F.tree, NULL);

	struct wh_view *v;
	wl_list_for_each(v, &s->views, link) {
		if (v->minimized || !wm_visible(v) || F.n >= MAXC) continue;   /* this workspace's windows only */
		struct wlr_buffer *snap = view_snapshot(v, NULL, NULL);   /* all the window's surfaces (Firefox draws into a subsurface) */
		if (!snap) continue;
		struct card *c = &F.cards[F.n];
		c->view = v;
		c->cw = v->width > 0 ? v->width : 1;
		c->ch = v->height > 0 ? v->height : 1;
		c->fw = c->cw + 2 * FRAME_BORDER;
		c->fh = c->ch + FRAME_TITLE + FRAME_BORDER;
		c->buf = snap;
		c->was_enabled = v->tree->node.enabled;
		v->peek = 2.0; view_apply_peek(v);                                 /* the real window disappears (still running, so its card stays live) */
		c->tex = wlr_texture_from_buffer(s->renderer, snap);
		struct wlr_buffer *frame = frame_card_buffer(v);
		c->frame_tex = wlr_texture_from_buffer(s->renderer, frame);
		c->mip_c.dirty = c->mip_f.dirty = true;
		wlr_buffer_drop(frame);
		F.n++;
	}
	if (F.n > 0 && F.n < MAXC) {     /* the desktop is the last card of the ring */
		struct wlr_buffer *db = desktop_snapshot(s, ob.x, ob.y, ob.width, ob.height);
		if (db) {
			struct card *c = &F.cards[F.n];
			c->desktop = true;
			c->cw = c->fw = ob.width; c->ch = c->fh = ob.height;
			c->buf = db;
			c->tex = wlr_texture_from_buffer(s->renderer, db);
			c->mip_c.dirty = true;
			if (c->tex) F.n++; else { wlr_buffer_drop(db); c->buf = NULL; memset(c, 0, sizeof *c); }
		}
	}
	if (F.n == 0) {
		if (F.swap) { wlr_swapchain_destroy(F.swap); F.swap = NULL; }
		wlr_scene_node_destroy(&F.tree->node);
		F.tree = NULL;
		return;
	}

	F.label = wlr_scene_buffer_create(F.tree, NULL);
	F.active = true;
	F.sel = 0;
	F.phase = 0;
	/* a mouse pointer over a window must not keep client focus while we're up */
	wlr_seat_pointer_clear_focus(s->seat);
	F.timer = wl_event_loop_add_timer(wl_display_get_event_loop(s->display), on_timer, NULL);
	F.live = wl_event_loop_add_timer(wl_display_get_event_loop(s->display), on_live, NULL);
	wl_event_source_timer_update(F.live, 200);
	relayout_all();
	update_label();
}

static void select_current(void) {
	struct wh_server *s = F.s;
	struct wh_view *v = F.cards[F.sel].view;
	bool desk = F.cards[F.sel].desktop;
	close_flip();
	if (desk) { if (!s->desktop_shown) input_toggle_show_desktop(s); }
	else view_focus(v);
	(void)s;
}

/* ---------- public API ---------- */

void flip3d_toggle(struct wh_server *s) {
	if (gpu_old_gl()) { if (alttab_active(s)) alttab_key(s, XKB_KEY_Escape, 0); else alttab_open_held(s, 0); return; }
	if (F.active) close_flip();
	else open_flip(s, false);
}

void flip3d_open_by_key(struct wh_server *s) {
	if (gpu_old_gl()) { alttab_open_held(s, s->mod); return; }
	if (!F.active) { open_flip(s, true); if (F.active && F.n > 1) { F.sel = 1; update_label(); kick(); } }
	else { F.sel = (F.sel + 1) % F.n; update_label(); kick(); }
}

void flip3d_key(struct wh_server *s, xkb_keysym_t sym, uint32_t mods) {
	(void)s;
	if (!F.active) return;
	switch (sym) {
	case XKB_KEY_Escape: close_flip(); return;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: case XKB_KEY_space: select_current(); return;
	case XKB_KEY_Tab:
		F.sel = (mods & WLR_MODIFIER_SHIFT) ? (F.sel + F.n - 1) % F.n : (F.sel + 1) % F.n;
		break;
	case XKB_KEY_ISO_Left_Tab: case XKB_KEY_Left: case XKB_KEY_Up:
		F.sel = (F.sel + F.n - 1) % F.n; break;
	case XKB_KEY_Right: case XKB_KEY_Down:
		F.sel = (F.sel + 1) % F.n; break;
	default: return;
	}
	update_label();
	kick();
}

void flip3d_modifiers_released(struct wh_server *s) {
	(void)s;
	if (F.active && F.by_key) select_current();
}

void flip3d_view_gone(struct wh_server *s) {
	(void)s;
	if (F.active) close_flip(); /* a card's window vanished: simplest safe thing */
}

/* Which card is under the pointer? Front cards first. */
bool flip3d_click(struct wh_server *s, double lx, double ly) {
	(void)s;
	if (!F.active) return false;
	double x = lx - F.ox, y = ly - F.oy;
	int best = -1;
	double best_p = 1e9;
	for (int i = 0; i < F.n; i++) {
		struct card *c = &F.cards[i];
		if (c->p < -0.4) continue;
		for (int k = 0; k < NSTRIP; k++) {
			if (x < c->sx[k] || x >= c->sx[k + 1]) continue;
			double yt = (c->ytop[k] + c->ytop[k + 1]) / 2, ht = (c->hgt[k] + c->hgt[k + 1]) / 2;
			if (y >= yt && y < yt + ht && c->p < best_p) { best = i; best_p = c->p; }
			break;
		}
	}
	if (best >= 0) { F.sel = best; select_current(); }
	else close_flip(); /* click on the backdrop cancels */
	return true;
}

/* SIGUSR2: advance to the next card (also handy for scripted testing) */
void flip3d_next(struct wh_server *s) {
	if (gpu_old_gl()) { alttab_open_held(s, 0); return; }
	flip3d_key(s, XKB_KEY_Tab, 0);
}

/* Live previews: when a window commits a new buffer while Flip 3D is up, swap it into the
 * card (at most every 50 ms per card), so videos and terminals keep updating. */
void flip3d_view_committed(struct wh_view *v) {
	if (!F.active) return;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	int64_t now = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	for (int i = 0; i < F.n; i++) {
		struct card *c = &F.cards[i];
		if (c->view != v || now - c->last_live_ms < 50) continue;
		struct wlr_buffer *nb = view_snapshot(v, NULL, NULL);
		if (!nb) return;
		c->last_live_ms = now;
		struct wlr_texture *nt = wlr_texture_from_buffer(F.s->renderer, nb);
		if (!nt) { wlr_buffer_drop(nb); return; }
		if (c->tex) wlr_texture_destroy(c->tex);
		if (c->buf) wlr_buffer_drop(c->buf);
		c->buf = nb;
		c->tex = nt;
		g3_mip_dirty(&c->mip_c);
		render();
		return;
	}
}
