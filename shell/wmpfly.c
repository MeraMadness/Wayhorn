#define _GNU_SOURCE
#include <cairo.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "ui.h"
#include "wmpfly.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#define FW 176
#define FH 104
#define PW 170          /* the panel inside the frame */
#define PH 98

static struct {
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *ls;
	struct wl_shm *shm;
	char *art, *artist, *title, *album, *name;
	int idx, count; double len, pos;
	bool configured;
} F;

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) {
	struct buf *buf = data;
	wl_buffer_destroy(b);
	munmap(buf->data, buf->size);
	free(buf);
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void paint(void) {
	if (!F.surface || !F.configured) return;
	int w = FW, h = FH, stride = w * 4;
	size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-wmpfly", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(F.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	struct buf *buf = calloc(1, sizeof *buf);
	buf->data = data; buf->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, buf);

	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_paint(cr); cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	/* the dark frame round the panel, as the player's own window has */
	cairo_rectangle(cr, 0, 0, w, h); cairo_set_source_rgb(cr, 0.03, 0.03, 0.04); cairo_fill(cr);
	cairo_rectangle(cr, 0.5, 0.5, w - 1, h - 1); cairo_set_source_rgb(cr, 0.30, 0.30, 0.33); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	double px = 3, py = 3;
	cairo_surface_t *img = F.art && *F.art ? cairo_image_surface_create_from_png(F.art) : NULL;
	if (img && cairo_surface_status(img) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(img); img = NULL; }
	if (img) {                                                       /* the cover (or video) fills the panel, bright */
		double iw = cairo_image_surface_get_width(img), ih = cairo_image_surface_get_height(img), k = fmax(PW / iw, PH / ih);
		cairo_save(cr); cairo_rectangle(cr, px, py, PW, PH); cairo_clip(cr);
		cairo_translate(cr, px + (PW - iw * k) / 2, py + (PH - ih * k) / 2); cairo_scale(cr, k, k);
		cairo_set_source_surface(cr, img, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr);
		cairo_restore(cr); cairo_surface_destroy(img);
	} else {                                                         /* no picture: the lines of text and the seek bar on the dark panel */
		cairo_pattern_t *g = cairo_pattern_create_linear(px, py, px + PW, py + PH);
		cairo_pattern_add_color_stop_rgb(g, 0, 0.17, 0.17, 0.18); cairo_pattern_add_color_stop_rgb(g, 0.55, 0.05, 0.05, 0.06); cairo_pattern_add_color_stop_rgb(g, 1, 0, 0, 0);
		cairo_rectangle(cr, px, py, PW, PH); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
		const char *ln[3] = { F.title, F.artist, F.album }; double y = 9;
		for (int i = 0; i < 3; i++) if (ln[i] && *ln[i]) { ui_text(cr, ui_font, ln[i], px + 8, y, PW - 16, 0, 1, 1, 1, 1, false); y += 18; }
		if (F.len > 0) {                                             /* the seek bar: a blue line to a glossy thumb */
			double bx = px + 6, bw = PW - 12, by = py + PH - 14, f = F.pos / F.len; if (f < 0) f = 0; if (f > 1) f = 1;
			double tx = bx + 10 + (bw - 20) * f;
			cairo_set_line_width(cr, 3); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
			cairo_set_source_rgba(cr, 0.45, 0.50, 0.62, 0.55); cairo_move_to(cr, bx + 2, by); cairo_line_to(cr, bx + bw - 2, by); cairo_stroke(cr);
			cairo_set_source_rgb(cr, 0.35, 0.58, 1); cairo_move_to(cr, bx + 2, by); cairo_line_to(cr, tx, by); cairo_stroke(cr);
			cairo_new_sub_path(cr); cairo_move_to(cr, tx - 10 + 4.5, by - 4.5); cairo_arc(cr, tx + 10 - 4.5, by, 4.5, -M_PI / 2, M_PI / 2); cairo_arc(cr, tx - 10 + 4.5, by, 4.5, M_PI / 2, 3 * M_PI / 2); cairo_close_path(cr);
			cairo_pattern_t *tg = cairo_pattern_create_linear(0, by - 4.5, 0, by + 4.5);
			cairo_pattern_add_color_stop_rgb(tg, 0, 0.62, 0.80, 1); cairo_pattern_add_color_stop_rgb(tg, 0.5, 0.25, 0.50, 0.95); cairo_pattern_add_color_stop_rgb(tg, 1, 0.12, 0.30, 0.78);
			cairo_set_source(cr, tg); cairo_fill_preserve(cr); cairo_pattern_destroy(tg);
			cairo_set_source_rgba(cr, 0.80, 0.90, 1, 0.9); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		}
	}
	if (F.count > 1 && F.name && *F.name) {                          /* several players: which one this is */
		char lab[120]; snprintf(lab, sizeof lab, "%s  %d/%d", F.name, F.idx + 1, F.count);
		int tw = ui_text_width(ui_font, lab);
		double lw = tw + 12, lx = px + PW - lw - 4, ly = F.art && *F.art ? py + 4 : py + PH - 38;           /* over a cover: at the top; over text: just above the seek bar */
		cairo_new_sub_path(cr); cairo_arc(cr, lx + lw - 8, ly + 8, 8, -M_PI / 2, M_PI / 2); cairo_arc(cr, lx + 8, ly + 8, 8, M_PI / 2, 3 * M_PI / 2); cairo_close_path(cr);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.62); cairo_fill(cr);
		ui_text(cr, ui_font, lab, lx + 6, ly + 1, tw + 4, 0, 1, 1, 1, 1, false);
	}
	cairo_rectangle(cr, px + 0.5, py + 0.5, PW - 1, PH - 1); cairo_set_source_rgb(cr, 0.16, 0.16, 0.17); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);
	wl_surface_attach(F.surface, wb, 0, 0);
	wl_surface_damage_buffer(F.surface, 0, 0, w, h);
	wl_surface_commit(F.surface);
}

static void ls_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
	(void)d; (void)w; (void)h;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	F.configured = true;
	paint();
}
static void ls_closed(void *d, struct zwlr_layer_surface_v1 *ls) { (void)d; (void)ls; wmpfly_hide(); }
static const struct zwlr_layer_surface_v1_listener ls_listener = { ls_configure, ls_closed };

bool wmpfly_visible(void) { return F.surface != NULL; }

static void take(const struct wmpfly_info *i) {
	free(F.art); free(F.artist); free(F.title); free(F.album); free(F.name);
	F.art = strdup(i->art ? i->art : ""); F.artist = strdup(i->artist ? i->artist : ""); F.title = strdup(i->title ? i->title : "");
	F.album = strdup(i->album ? i->album : ""); F.name = strdup(i->name ? i->name : "");
	F.idx = i->idx; F.count = i->count; F.len = i->len; F.pos = i->pos;
}

void wmpfly_hide(void) {
	if (F.ls) zwlr_layer_surface_v1_destroy(F.ls);
	if (F.surface) wl_surface_destroy(F.surface);
	free(F.art); free(F.artist); free(F.title); free(F.album); free(F.name);
	memset(&F, 0, sizeof F);
}

void wmpfly_update(const struct wmpfly_info *i) {
	if (!F.surface) return;
	if (!strcmp(F.art ? F.art : "", i->art ? i->art : "") && !strcmp(F.artist ? F.artist : "", i->artist ? i->artist : "") &&
			!strcmp(F.title ? F.title : "", i->title ? i->title : "") && !strcmp(F.album ? F.album : "", i->album ? i->album : "") &&
			!strcmp(F.name ? F.name : "", i->name ? i->name : "") && F.idx == i->idx && F.count == i->count && (int)F.pos == (int)i->pos && F.len == i->len) return;
	take(i);
	paint();
}

void wmpfly_show(const struct menu_ctx *ctx, double left, int screen_w, const struct wmpfly_info *i) {
	wmpfly_hide();
	F.shm = ctx->shm;
	take(i);
	F.surface = wl_compositor_create_surface(ctx->compositor);
	F.ls = zwlr_layer_shell_v1_get_layer_surface(ctx->layer_shell, F.surface, ctx->output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "wmp-flyout");
	zwlr_layer_surface_v1_set_size(F.ls, FW, FH);
	zwlr_layer_surface_v1_set_anchor(F.ls, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
	int l = (int)(left + (169 - FW) / 2.0);
	if (l > screen_w - FW - 2) l = screen_w - FW - 2;
	if (l < 2) l = 2;
	zwlr_layer_surface_v1_set_margin(F.ls, 0, 0, ctx->bar_height - 3, l);   /* its bottom edge meets the toolbar's top edge */
	zwlr_layer_surface_v1_set_exclusive_zone(F.ls, -1);
	zwlr_layer_surface_v1_add_listener(F.ls, &ls_listener, NULL);
	struct wl_region *empty = wl_compositor_create_region(ctx->compositor);    /* click-through */
	wl_surface_set_input_region(F.surface, empty);
	wl_region_destroy(empty);
	wl_surface_commit(F.surface);
}
