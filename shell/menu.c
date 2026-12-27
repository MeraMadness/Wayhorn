#define _GNU_SOURCE
#include <cairo.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "menu.h"
#include "paintbuf.h"
#include "ui.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode: the menu grey and its lines become dark */

#define ITEM_H  22
#define SEP_H   7
#define PAD     3
#define GUTTER  26
#define MAX_LEVELS 5

struct level { struct tmenu *node; double x, y, w, h; int hover; };

static struct {
	bool open, configured;
	struct menu_ctx ctx;
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *ls;
	int W, H;
	struct tmenu *root;
	double anchor_x, px, py;
	bool left;                    /* first level starts AT anchor_x instead of being centred on it */
	struct level lv[MAX_LEVELS];
	int n;
	menu_activate_cb cb;
	void *user;
} M;

static struct wl_display *display_for_flush;
static void flush_display(void) { if (display_for_flush) wl_display_flush(display_for_flush); }

static struct svgfile svg_item;
static bool have_svg;

void menu_init(struct wl_display *display) {
	display_for_flush = display;
	have_svg = svg_open(&svg_item, "start/menuitem.svg");
}

bool menu_is_open(void) { return M.open; }
struct wl_surface *menu_surface(void) { return M.surface; }

/* ---------- geometry ---------- */

static bool shown(const struct tmenu *k) { return k->visible; }

static bool has_shown_kids(const struct tmenu *m) {
	if (!m->kids) return false;
	for (guint i = 0; i < m->kids->len; i++)
		if (shown(g_ptr_array_index(m->kids, i))) return true;
	return false;
}

static bool left_next;
void menu_align_left_next(void) { left_next = true; }

#define PIN_W 24
static void measure(struct level *lv) {
	double w = 0, h = PAD * 2;
	for (guint i = 0; i < lv->node->kids->len; i++) {
		struct tmenu *k = g_ptr_array_index(lv->node->kids, i);
		if (!shown(k)) continue;
		if (k->separator) { h += SEP_H; continue; }
		char plainl[256];
		double tw = k->label ? ui_text_width(ui_font, ui_strip_mn(k->label, plainl, sizeof plainl)) : 0;
		if (k->pin) tw += 14;
		if (k->shortcut) tw += 30 + ui_text_width(ui_font, k->shortcut);
		if (tw > w) w = tw;
		h += ITEM_H;
	}
	lv->w = fmax(150, w + GUTTER + 36);
	lv->h = h;
}

static double item_top(const struct level *lv, int idx) {
	double y = PAD;
	for (int i = 0; i < idx; i++) {
		struct tmenu *k = g_ptr_array_index(lv->node->kids, i);
		if (!shown(k)) continue;
		y += k->separator ? SEP_H : ITEM_H;
	}
	return y;
}

static double item_height(const struct tmenu *k) { return k->separator ? SEP_H : ITEM_H; }

static bool in_level(const struct level *lv, double x, double y) {
	return x >= lv->x && x < lv->x + lv->w && y >= lv->y && y < lv->y + lv->h;
}

/* item index under the pointer, or -1 (padding / separators / hidden) */
static int hit_item(const struct level *lv, double x, double y) {
	if (!in_level(lv, x, y)) return -1;
	double ty = lv->y + PAD;
	for (guint i = 0; i < lv->node->kids->len; i++) {
		struct tmenu *k = g_ptr_array_index(lv->node->kids, i);
		if (!shown(k)) continue;
		double h = item_height(k);
		if (y >= ty && y < ty + h) return k->separator || k->heading ? -1 : (int)i;
		ty += h;
	}
	return -1;
}

static void place_level(int k, int item_idx_in_parent) {
	struct level *lv = &M.lv[k];
	measure(lv);
	if (k == 0) {
		lv->x = fmin(fmax(M.left ? M.anchor_x : M.anchor_x - lv->w / 2, 2), M.W - lv->w - 2);
		lv->y = fmax(2, M.H - M.ctx.bar_height - 6 - lv->h);
	} else {
		struct level *p = &M.lv[k - 1];
		lv->x = p->x + p->w - 2;
		if (lv->x + lv->w > M.W - 2) lv->x = p->x - lv->w + 2;
		lv->y = p->y + item_top(p, item_idx_in_parent) - PAD;
		if (lv->y + lv->h > M.H - 2) lv->y = M.H - 2 - lv->h;
		if (lv->y < 2) lv->y = 2;
	}
	lv->hover = -1;
}

/* ---------- drawing ---------- */

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

static void draw_check(cairo_t *cr, double x, double y, bool radio) {
	if (ui_classic()) {                                  /* classic: the bare mark in the text colour */
		cairo_new_path(cr); cairo_set_source_rgb(cr, 0, 0, 0);
		if (radio) { cairo_arc(cr, x + 6, y + 6, 3, 0, 2 * M_PI); cairo_fill(cr); }
		else { cairo_set_line_width(cr, 2); cairo_move_to(cr, x + 2, y + 6); cairo_line_to(cr, x + 5, y + 9); cairo_line_to(cr, x + 10, y + 3); cairo_stroke(cr); }
		return;
	}
	cairo_new_path(cr);          /* the mark sits in a pale blue rounded box, like Vista's */
	rounded(cr, x - 3.5, y - 3, 21, 21, 3);
	cairo_set_source_rgb(cr, 0.90, 0.94, 0.99); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.78, 0.86, 0.96); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_new_path(cr);
	cairo_set_source_rgba(cr, 0.10, 0.20, 0.45, 1);
	if (radio) {
		cairo_arc(cr, x + 6, y + 6, 3.2, 0, 2 * M_PI);
		cairo_fill(cr);
	} else {
		cairo_set_line_width(cr, 1.8);
		cairo_move_to(cr, x + 1.5, y + 6.5);
		cairo_line_to(cr, x + 5, y + 10);
		cairo_line_to(cr, x + 11, y + 2);
		cairo_stroke(cr);
	}
}

static void draw_level_body(cairo_t *cr, int k);
static void draw_level(cairo_t *cr, int k) {      /* the menus follow the dark mode: their dark text drawn light */
	ui_dark_text(true); draw_level_body(cr, k); ui_dark_text(false);
}

/* A style's menu part. Longhorn styles imported before the parts were told apart have the submenu's arrow (two states) as the
 * borders: those menus are drawn as Vista's until the style is imported again. */
static cairo_surface_t *menu_part(const char *name, int m[4], int *n) {
	int bn = 1;
	if (ui_vstyle_part("menu/borders", NULL, &bn) && bn > 1) return NULL;
	return ui_vstyle_part(name, m, n);
}
static void draw_level_body(cairo_t *cr, int k) {
	struct level *lv = &M.lv[k];
	bool xc = ui_classic();
	if (xc) {                                            /* classic (the VM): a raised face box, no shadow, no icon gutter */
		ui_classic_edge(cr, lv->x, lv->y, lv->w, lv->h, 0, true);
		goto items;
	}
	/* soft shadow (Effects: "Show shadows under menus") */
	for (int i = 6; i >= 1 && ui_menu_shadows(); i--) {
		rounded(cr, lv->x - i + 2, lv->y - i + 4, lv->w + 2 * i, lv->h + 2 * i, 3 + i);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.035);
		cairo_fill(cr);
	}
	{   /* an imported visual style: its menu background, borders and icon gutter */
		int m1[4], n1, m2[4], n2, m3[4], n3;
		cairo_surface_t *bg = menu_part("menu/background", m1, &n1), *bd = menu_part("menu/borders", m2, &n2), *gt = menu_part("menu/gutter", m3, &n3);
		if (bg && bd) {
			ui_vstyle_draw(cr, bg, m1, n1, 0, lv->x, lv->y, lv->w, lv->h, 1);
			ui_vstyle_draw(cr, bd, m2, n2, 0, lv->x, lv->y, lv->w, lv->h, 1);
			if (gt) ui_vstyle_draw(cr, gt, m3, n3, 0, lv->x + 2, lv->y + 2, GUTTER, lv->h - 4, 1);
			goto items;
		}
	}
	rounded(cr, lv->x, lv->y, lv->w, lv->h, 1);
	cairo_set_source_rgb(cr, 0.941, 0.941, 0.941);      /* Vista's menu grey and its thin grey border, from the VM */
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.59, 0.59, 0.59, 1);
	cairo_set_line_width(cr, 1);
	cairo_save(cr);
	cairo_translate(cr, 0.5, 0.5);
	rounded(cr, lv->x, lv->y, lv->w - 1, lv->h - 1, 1);
	cairo_stroke(cr);
	cairo_restore(cr);
	/* icon gutter separator */
	cairo_set_source_rgba(cr, 0.89, 0.89, 0.89, 1);
	cairo_rectangle(cr, lv->x + GUTTER, lv->y + 2, 1, lv->h - 4);
	cairo_fill(cr);

items:;
	double y = lv->y + PAD;
	for (guint i = 0; i < lv->node->kids->len; i++) {
		struct tmenu *kid = g_ptr_array_index(lv->node->kids, i);
		if (!shown(kid)) continue;
		if (kid->separator && xc) {                      /* classic: etched, grey over white, across the menu */
			cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, lv->x + 4, y + 3, lv->w - 8, 1); cairo_fill(cr);
			cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, lv->x + 4, y + 4, lv->w - 8, 1); cairo_fill(cr);
			y += SEP_H;
			continue;
		}
		if (kid->separator) {
			int ms[4], ns; cairo_surface_t *sp = menu_part("menu/separator", ms, &ns);
			if (sp) {                                /* Longhorn's line is 2 px high: not stretched */
				double sh = cairo_image_surface_get_height(sp) / (ns > 0 ? ns : 1); if (sh > SEP_H - 2) sh = SEP_H - 2;
				ui_vstyle_draw(cr, sp, ms, ns, 0, lv->x + GUTTER + 2, y + (int)((SEP_H - sh) / 2), lv->w - GUTTER - 6, sh, 1); y += SEP_H; continue; }
			cairo_set_source_rgba(cr, 0.72, 0.75, 0.80, 1);
			cairo_rectangle(cr, lv->x + GUTTER + 6, y + 3, lv->w - GUTTER - 10, 1);
			cairo_fill(cr);
			y += SEP_H;
			continue;
		}
		if (kid->heading) {                              /* a group's name and a line, as Vista's lists have them */
			double hw = ui_text_width(ui_font, kid->label), hx = lv->x + (xc ? 6 : 8);
			if (!xc && !menu_part("menu/background", NULL, NULL)) { cairo_set_source_rgb(cr, 0.941, 0.941, 0.941); cairo_rectangle(cr, lv->x + GUTTER, y, 1, ITEM_H); cairo_fill(cr); }
			ui_text(cr, ui_font, kid->label, hx, y + 3, lv->w - 16, 0, 0, xc ? 0 : 0.2, xc ? 0 : 0.6, 1, false);
			cairo_set_source_rgba(cr, 0.55, 0.62, 0.72, 0.8); cairo_rectangle(cr, hx + hw + 6, y + 11, lv->x + lv->w - 8 - (hx + hw + 6), 1); cairo_fill(cr);
			y += ITEM_H;
			continue;
		}
		bool opens = M.n > k + 1 && M.lv[k + 1].node == kid;
		bool hl = (lv->hover == (int)i && kid->enabled) || opens;
		if (hl && xc) { ui_set_highlight(cr); cairo_rectangle(cr, lv->x + 3, y, lv->w - 6, ITEM_H); cairo_fill(cr); }
		else if (hl && menu_part("menu/item", NULL, NULL)) {   /* the style's hot item (its states: normal, hot, disabled, disabled hot) */
			int mi[4], ni; cairo_surface_t *it = menu_part("menu/item", mi, &ni);
			ui_vstyle_draw(cr, it, mi, ni, 1, lv->x + 3, y, lv->w - 6, ITEM_H, 1);
		}
		else if (hl && ui_dark()) ui_glass_hover(cr, lv->x + 2, y, lv->w - 4, ITEM_H, 3, 2);   /* light text: no pale glass under it */
		else if (hl) {
			cairo_surface_t *f = have_svg ? svg_frame(&svg_item, "hover", (int)lv->w - 4, ITEM_H) : NULL;
			if (f) { cairo_set_source_surface(cr, f, lv->x + 2, y); cairo_paint(cr); }
			else {
				rounded(cr, lv->x + 2, y, lv->w - 4, ITEM_H, 3);
				cairo_set_source_rgba(cr, 0.65, 0.80, 0.96, 1);
				cairo_fill(cr);
			}
		}
		if (kid->toggle && kid->state == 1) draw_check(cr, lv->x + 7, y + 5, kid->toggle == 2);
		else if (kid->glyph) { /* the window menu's little caption-button pictures */
			double gx = lv->x + 14.5, gy = y + ITEM_H / 2.0, gc = ui_dark() ? (kid->enabled ? 0.8 : 0.4) : kid->enabled ? 0.2 : 0.6;
			cairo_set_source_rgb(cr, gc, gc, gc);
			cairo_set_line_width(cr, 1.5);
			switch (kid->glyph) {
			case 1: cairo_rectangle(cr, gx - 3.5, gy - 1.5, 5, 5); cairo_rectangle(cr, gx - 1.5, gy - 3.5, 5, 5); cairo_set_line_width(cr, 1.2); cairo_stroke(cr); break;
			case 2: cairo_rectangle(cr, gx - 3, gy + 1.5, 6, 2); cairo_fill(cr); break;
			case 3: cairo_rectangle(cr, gx - 3.5, gy - 3, 7, 6); cairo_set_line_width(cr, 1.6); cairo_stroke(cr); break;
			case 4: cairo_move_to(cr, gx - 2.3, gy - 2.3); cairo_line_to(cr, gx + 2.3, gy + 2.3); cairo_move_to(cr, gx + 2.3, gy - 2.3); cairo_line_to(cr, gx - 2.3, gy + 2.3); cairo_set_line_width(cr, 1.6); cairo_stroke(cr); break;
			}
		}
		else if (kid->icon) {
			cairo_surface_t *ic = ui_icon(kid->icon, 16);
			if (ic) {
				cairo_set_source_surface(cr, ic, lv->x + 5, y + 3);
				cairo_paint_with_alpha(cr, kid->enabled ? 1.0 : 0.5);
			}
		}
		double c = kid->enabled ? 0.06 : 0.50;
		if (xc) {                                        /* white on the selection; disabled is embossed grey */
			c = hl ? 1 : kid->enabled ? 0 : 0.5;
			if (!kid->enabled && !hl) ui_text_mn(cr, ui_font, kid->label ? kid->label : "", lv->x + 21, y + 4, lv->w - GUTTER - 30, 0, 1, 1, 1, 1, kid->bold);
		}
		ui_text_mn(cr, ui_font, kid->label ? kid->label : "", lv->x + (xc ? 20 : GUTTER + 8), y + 3,
			lv->w - GUTTER - 30, 0, c, c, c, 1, kid->bold);
		if (kid->shortcut) ui_text_mn(cr, ui_font, kid->shortcut, lv->x + lv->w - 16 - ui_text_width(ui_font, kid->shortcut), y + 3,
			ui_text_width(ui_font, kid->shortcut) + 4, 0, c, c, c, 1, kid->bold);
		if (kid->pin && (kid->pin == 2 || hl)) {         /* the pin: upright when pinned, lying down on the item under the pointer */
			bool on = M.px >= lv->x + lv->w - PIN_W && lv->hover == (int)i;
			double qx = lv->x + lv->w - PIN_W / 2.0 - 2, qy = y + ITEM_H / 2.0;
			cairo_save(cr); cairo_new_path(cr); cairo_translate(cr, qx, qy); if (kid->pin == 1) cairo_rotate(cr, M_PI / 2);
			double sc = ui_dark() ? 1 - c : c; cairo_set_source_rgba(cr, sc, sc, sc, on ? 1 : 0.55); cairo_set_line_width(cr, 1.2);
			cairo_rectangle(cr, -2, -5, 4, 5); cairo_move_to(cr, -4, 0.6); cairo_line_to(cr, 4, 0.6); cairo_move_to(cr, 0, 0.6); cairo_line_to(cr, 0, 5.5);
			cairo_stroke(cr); cairo_restore(cr);
		}
		if (has_shown_kids(kid)) {
			cairo_new_path(cr);
			double sc = ui_dark() ? 1 - c : c; cairo_set_source_rgba(cr, sc, sc, sc, 1);
			double ax = lv->x + lv->w - 14, ay = y + ITEM_H / 2.0;
			cairo_move_to(cr, ax, ay - 4); cairo_line_to(cr, ax + 5, ay); cairo_line_to(cr, ax, ay + 4);
			cairo_close_path(cr);
			cairo_fill(cr);
		}
		y += ITEM_H;
	}
}

static struct paintbuf PB;   /* repainting: see paintbuf.h */

static void menu_draw(cairo_t *cr, int w, int h, void *user) {
	(void)w; (void)h; (void)user;
	for (int k = 0; k < M.n; k++) draw_level(cr, k);
}

static void redraw(void) {
	if (!M.open || !M.configured) return;
	PB.display = display_for_flush; PB.shm = M.ctx.shm; PB.surface = M.surface;
	PB.draw = menu_draw;
	PB.w = M.W; PB.h = M.H;
	pb_request(&PB);
}

/* ---------- layer surface ---------- */

static void ls_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
	(void)d;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	M.W = w; M.H = h;
	M.configured = true;
	place_level(0, 0);
	M.n = 1;
	redraw();
}
static void ls_closed(void *d, struct zwlr_layer_surface_v1 *ls) { (void)d; (void)ls; menu_close(); }
static const struct zwlr_layer_surface_v1_listener ls_listener = { ls_configure, ls_closed };

void menu_open(const struct menu_ctx *ctx, struct tmenu *root, double anchor_x,
		menu_activate_cb cb, void *user) {
	if (M.open) menu_close();
	if (!root || !root->kids || !has_shown_kids(root)) { tmenu_free(root); return; }
	memset(&M, 0, sizeof M);
	M.ctx = *ctx;
	M.root = root;
	M.anchor_x = anchor_x;
	M.left = left_next; left_next = false;
	M.cb = cb; M.user = user;
	M.lv[0].node = root;
	M.open = true;

	M.surface = wl_compositor_create_surface(ctx->compositor);
	M.ls = zwlr_layer_shell_v1_get_layer_surface(ctx->layer_shell, M.surface, ctx->output,
		ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "menu-popup");
	zwlr_layer_surface_v1_set_size(M.ls, 0, 0);
	zwlr_layer_surface_v1_set_anchor(M.ls, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_exclusive_zone(M.ls, -1);
	zwlr_layer_surface_v1_add_listener(M.ls, &ls_listener, NULL);
	wl_surface_commit(M.surface);
	flush_display();
}

void menu_close(void) {
	if (!M.open) return;
	pb_free(&PB);
	if (M.ls) zwlr_layer_surface_v1_destroy(M.ls);
	if (M.surface) wl_surface_destroy(M.surface);
	tmenu_free(M.root);
	memset(&M, 0, sizeof M);
}

/* ---------- pointer ---------- */

static int level_at(double x, double y) {
	for (int k = M.n - 1; k >= 0; k--) if (in_level(&M.lv[k], x, y)) return k;
	return -1;
}

void menu_pointer_motion(double x, double y) {
	if (!M.open || !M.configured) return;
	M.px = x; M.py = y;
	int k = level_at(x, y);
	int old_n = M.n, old_hover[MAX_LEVELS];
	for (int i = 0; i < MAX_LEVELS; i++) old_hover[i] = M.lv[i].hover;
	if (k >= 0) {
		struct level *lv = &M.lv[k];
		int idx = hit_item(lv, x, y);
		lv->hover = idx;
		struct tmenu *it = idx >= 0 ? g_ptr_array_index(lv->node->kids, idx) : NULL;
		if (it && it->enabled && has_shown_kids(it)) {
			if (!(M.n > k + 1 && M.lv[k + 1].node == it) && k + 1 < MAX_LEVELS) {
				M.n = k + 1;
				M.lv[k + 1].node = it;
				place_level(k + 1, idx);
				M.n = k + 2;
			}
		} else if (idx >= 0) {
			M.n = k + 1; /* hovering a leaf closes deeper submenus */
		}
	}
	bool changed = M.n != old_n;
	static bool was_pin; bool pin = k >= 0 && x >= M.lv[k].x + M.lv[k].w - PIN_W;   /* the pin lights up on its own */
	if (pin != was_pin) { was_pin = pin; changed = true; }
	for (int i = 0; i < MAX_LEVELS; i++) if (M.lv[i].hover != old_hover[i]) changed = true;
	if (changed) redraw();                 /* nothing to draw while the pointer stays on the same item */
}

void menu_pointer_button(bool pressed) {
	if (!M.open || !M.configured) return;
	int k = level_at(M.px, M.py);
	if (pressed) {
		if (k < 0) menu_close(); /* click outside dismisses */
		return;
	}
	if (k < 0) return;
	int idx = hit_item(&M.lv[k], M.px, M.py);
	if (idx < 0) return;
	struct tmenu *it = g_ptr_array_index(M.lv[k].node->kids, idx);
	if (!it->enabled || has_shown_kids(it)) return;
	menu_activate_cb cb = M.cb;
	void *user = M.user;
	int id = it->id;
	if (it->pin && M.px >= M.lv[k].x + M.lv[k].w - PIN_W) id |= MENU_PIN;
	menu_close();
	ui_play_sound("MenuCommand");
	if (cb) cb(id, user);
}

