/* ftr.c : reads and draws Vista's file-operation animations, see ftr.h */
#include "ftr.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct cx { float mul[4], add[4]; };
struct fill { int type, n; float rgba[16][4], at[16]; cairo_matrix_t m; };
struct line { float rgba[4], w; };
struct path { int n; float *xy; uint8_t *t; };
struct op { int fill, line, path; };
struct cmd { uint8_t kind, has_cx, has_m, has_id, move, clip; uint16_t depth, id, cdepth; cairo_matrix_t m; struct cx cx; };      /* kind: 'P' place, 'R' remove, 'F' the frame ends */
struct chr { bool sprite, shape; int nf, nl, np, no; struct fill *f; struct line *l; struct path *p; struct op *o; int nc, frames; struct cmd *c; };
struct ftr { struct chr main, *ch; int nch; double w, h; };
struct rd { const uint8_t *d; size_t n, o; bool bad; };

static void get(struct rd *r, void *to, size_t n) { if (r->bad || n > r->n - r->o) { r->bad = true; memset(to, 0, n); return; } memcpy(to, r->d + r->o, n); r->o += n; }
static uint32_t u32(struct rd *r) { uint32_t v; get(r, &v, 4); return v; }
static uint16_t u16(struct rd *r) { uint16_t v; get(r, &v, 2); return v; }
static uint8_t u8(struct rd *r) { uint8_t v; get(r, &v, 1); return v; }
static float f32(struct rd *r) { float v; get(r, &v, 4); if (!isfinite(v)) { r->bad = true; v = 0; } return v; }
static int count(struct rd *r, size_t each) { uint32_t n = u32(r); if (n > (r->n - r->o) / each) { r->bad = true; return 0; } return (int)n; }
static void *many(struct rd *r, int n, size_t each) { void *p = calloc(n ? n : 1, each); if (!p) r->bad = true; return p; }
static void rgba(struct rd *r, float *c) { for (int i = 0; i < 4; i++) c[i] = u8(r) / 255.0f; }
static cairo_matrix_t matrix(struct rd *r) { float v[6]; for (int i = 0; i < 6; i++) v[i] = f32(r); return (cairo_matrix_t){ v[0], v[1], v[2], v[3], v[4], v[5] }; }

static void read_shape(struct rd *r, struct chr *c) {
	c->shape = true;
	int n = count(r, 8); c->l = many(r, n, sizeof *c->l); if (r->bad) return; c->nl = n;
	for (int i = 0; i < n; i++) { rgba(r, c->l[i].rgba); c->l[i].w = f32(r); }
	n = count(r, 8); c->f = many(r, n, sizeof *c->f); if (r->bad) return; c->nf = n;
	for (int i = 0; i < n && !r->bad; i++) {
		struct fill *f = &c->f[i]; f->type = (int)u32(r);
		if (f->type == 0) { rgba(r, f->rgba[0]); f->n = 1; continue; }
		if (f->type != 3 && f->type != 4) { r->bad = true; return; }
		f->n = (int)u32(r); if (f->n < 1 || f->n > 16) { f->n = 0; r->bad = true; return; }
		for (int k = 0; k < f->n; k++) { rgba(r, f->rgba[k]); f->at[k] = f32(r); }
		f->m = matrix(r);
	}
	n = count(r, 4); c->p = many(r, n, sizeof *c->p); if (r->bad) return; c->np = n;
	for (int i = 0; i < n && !r->bad; i++) {
		int k = count(r, 9); struct path *p = &c->p[i]; p->xy = many(r, k * 2, sizeof(float)); p->t = many(r, k, 1); if (r->bad) return; p->n = k;
		for (int j = 0; j < k; j++) { p->xy[j * 2] = f32(r); p->xy[j * 2 + 1] = f32(r); p->t[j] = u8(r); }
	}
	n = count(r, 8); c->o = many(r, n, sizeof *c->o); int fill = -1, line = -1;
	for (int i = 0; i < n && !r->bad; i++) {
		uint32_t k = u32(r);
		if (k == 1) fill = (int)u32(r);
		else if (k == 0) line = (int)u32(r);
		else if (k == 2) { int p = (int)u32(r); if (p < 0 || p >= c->np || fill >= c->nf || line >= c->nl) { r->bad = true; return; } c->o[c->no++] = (struct op){ fill, line, p }; }
		else r->bad = true;
	}
}

static void read_timeline(struct rd *r, struct ftr *f, struct chr *c, int tags, int deep);
static struct chr *new_chr(struct rd *r, struct ftr *f, int id) {
	if (id >= f->nch) { struct chr *g = realloc(f->ch, (id + 1) * sizeof *g); if (!g) { r->bad = true; return NULL; } memset(g + f->nch, 0, (id + 1 - f->nch) * sizeof *g); f->ch = g; f->nch = id + 1; }
	if (f->ch[id].sprite || f->ch[id].shape) { r->bad = true; return NULL; }
	return &f->ch[id];
}
static void read_timeline(struct rd *r, struct ftr *f, struct chr *c, int tags, int deep) {
	int cap = 0; if (deep > 1) { r->bad = true; return; }
	while (!r->bad && tags-- > 0) {
		uint32_t t = u32(r); struct cmd k = { 0 };
		if (t == 9) { u32(r); continue; }
		if (t == 32 || t == 2 || t == 22) { int id = u16(r); struct chr tmp = { 0 }; read_shape(r, &tmp); struct chr *n = new_chr(r, f, id); if (n) *n = tmp; continue; }
		if (t == 39) { int id = u16(r), tg = (int)u32(r); struct chr tmp = { .sprite = true }; read_timeline(r, f, &tmp, tg, deep + 1); struct chr *n = new_chr(r, f, id); if (n) *n = tmp; continue; }
		if (t == 1) { k.kind = 'F'; c->frames++; }
		else if (t == 28) { k.kind = 'R'; k.depth = u16(r); }
		else if (t == 26) {
			k.kind = 'P'; k.clip = u8(r); k.has_cx = u8(r); k.has_m = u8(r); k.has_id = u8(r); k.move = u8(r); k.depth = u16(r); k.id = u16(r); k.cdepth = u16(r);
			if (k.has_m) k.m = matrix(r);
			if (k.has_cx) for (int i = 0; i < 4; i++) { k.cx.mul[i] = f32(r); k.cx.add[i] = f32(r); }
		} else { if (getenv("FTR_DEBUG")) fprintf(stderr, "ftr: tag %u at %zx\n", t, r->o - 4); r->bad = true; break; }
		if (c->nc == cap) { cap = cap ? cap * 2 : 256; struct cmd *g = realloc(c->c, cap * sizeof *g); if (!g) { r->bad = true; break; } c->c = g; }
		c->c[c->nc++] = k;
	}
}

struct ftr *ftr_load(const char *path) {
	FILE *fp = fopen(path, "rb"); if (!fp) return NULL;
	uint8_t *d = NULL; long n = 0; if (!fseek(fp, 0, SEEK_END) && (n = ftell(fp)) > 28 && n < (8 << 20) && !fseek(fp, 0, SEEK_SET) && (d = malloc(n)) && fread(d, 1, n, fp) != (size_t)n) { free(d); d = NULL; }
	fclose(fp); if (!d) return NULL;
	struct ftr *f = calloc(1, sizeof *f); struct rd r = { d, (size_t)n, 8, false };
	f->w = u32(&r) / 20.0; f->h = u32(&r) / 20.0; double fps; get(&r, &fps, 8); int tags = (int)u32(&r);
	if (f->w != 400 || f->h != 40  || tags < 1 || tags > 1000000) r.bad = true;
	f->main.sprite = true; read_timeline(&r, f, &f->main, tags, 0); if (!f->main.frames) r.bad = true;
	if (getenv("FTR_DEBUG")) fprintf(stderr, "ftr: %s %d frames, %d characters, read %zu of %zu%s\n", path, f->main.frames, f->nch, r.o, r.n, r.bad ? " BAD" : "");
	free(d); if (r.bad) { ftr_free(f); return NULL; }
	return f;
}
int ftr_frames(struct ftr *f) { return f->main.frames; }

static void free_chr(struct chr *c) { for (int i = 0; i < c->np; i++) { free(c->p[i].xy); free(c->p[i].t); } free(c->p); free(c->f); free(c->l); free(c->o); free(c->c); }
void ftr_free(struct ftr *f) { if (!f) return; for (int i = 0; i < f->nch; i++) free_chr(&f->ch[i]); free(f->ch); free_chr(&f->main); free(f); }

static void tint(const float *c, const struct cx *x, double *o) { for (int i = 0; i < 4; i++) o[i] = fmin(1, fmax(0, c[i] * x->mul[i] + x->add[i])); }
static void trace(cairo_t *cr, const struct path *p) {
	for (int i = 0; i < p->n; i++) {
		float *q = p->xy + i * 2; int t = p->t[i] & 7;
		if (t == 0) cairo_move_to(cr, q[0], q[1]);
		else if (t == 3 && i + 2 < p->n) { cairo_curve_to(cr, q[0], q[1], q[2], q[3], q[4], q[5]); i += 2; }
		else cairo_line_to(cr, q[0], q[1]);
	}
}
static void add_stop(cairo_pattern_t *g, const struct fill *f, double at, const double *q) { cairo_pattern_add_color_stop_rgba(g, f->type == 3 ? 1 - at : at, q[0], q[1], q[2], q[3]); }
static void draw_shape(cairo_t *cr, const struct chr *c, const struct cx *x) {
	for (int i = 0; i < c->no; i++) {
		const struct op *o = &c->o[i]; cairo_new_path(cr); trace(cr, &c->p[o->path]); double q[4];
		if (o->fill >= 0) {
			const struct fill *f = &c->f[o->fill]; cairo_pattern_t *g = NULL;
			if (f->type == 0) { tint(f->rgba[0], x, q); cairo_set_source_rgba(cr, q[0], q[1], q[2], q[3]); }
			else {                                               /* Flash's gradient square is 32768 units wide; radial ones run from the rim to the centre, as GDI+ has them */
				g = f->type == 4 ? cairo_pattern_create_linear(-16384, 0, 16384, 0) : cairo_pattern_create_radial(0, 0, 0, 0, 0, 16384);
				double a[4], b[4]; tint(f->rgba[0], x, a); add_stop(g, f, f->at[0], a);
				for (int k = 1; k < f->n; k++) {                 /* GDI+ blends premultiplied colours, cairo plain ones: more stops in between */
					tint(f->rgba[k], x, b);
					for (int z = 1; z <= 12; z++) {
						double t = z / 12.0, al = a[3] + (b[3] - a[3]) * t; q[3] = al;
						for (int j = 0; j < 3; j++) q[j] = al > 1e-6 ? (a[j] * a[3] * (1 - t) + b[j] * b[3] * t) / al : b[j];
						add_stop(g, f, f->at[k - 1] + (f->at[k] - f->at[k - 1]) * t, q);
					}
					memcpy(a, b, sizeof a);
				}
				cairo_matrix_t inv = f->m; if (cairo_matrix_invert(&inv)) { cairo_pattern_destroy(g); continue; }
				cairo_pattern_set_matrix(g, &inv); cairo_pattern_set_extend(g, CAIRO_EXTEND_PAD); cairo_set_source(cr, g);
			}
			cairo_fill_preserve(cr); if (g) cairo_pattern_destroy(g);
		}
		if (o->line >= 0) { const struct line *l = &c->l[o->line]; tint(l->rgba, x, q); cairo_set_source_rgba(cr, q[0], q[1], q[2], q[3]); cairo_set_line_width(cr, fmax(l->w, 1)); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND); cairo_stroke(cr); }
		cairo_new_path(cr);
	}
}

struct inst { int id, depth, born, cdepth; cairo_matrix_t m; struct cx cx; };
#define MAXI 256
static int display_list(const struct chr *c, int frame, struct inst *s) {          /* the display list as it is at this frame, sorted by depth */
	int n = 0, at = 0; if (c->frames < 1) return 0;
	frame %= c->frames;
	for (int i = 0; i < c->nc; i++) {
		const struct cmd *k = &c->c[i]; if (k->kind == 'F') { if (at++ == frame) break; continue; }
		int j = 0; while (j < n && s[j].depth < k->depth) j++;
		bool there = j < n && s[j].depth == k->depth;
		if (k->kind == 'R') { if (there) { memmove(s + j, s + j + 1, (n - j - 1) * sizeof *s); n--; } continue; }
		if (!there) { if (!k->has_id || n == MAXI) continue; memmove(s + j + 1, s + j, (n - j) * sizeof *s); n++; }
		if (!there || !k->move) { s[j] = (struct inst){ .id = -1, .depth = k->depth, .born = at, .cx = { { 1, 1, 1, 1 }, { 0 } } }; cairo_matrix_init_identity(&s[j].m); }
		if (k->has_id && s[j].id != k->id) { s[j].id = k->id; s[j].born = at; }
		if (k->has_m) s[j].m = k->m;
		if (k->has_cx) s[j].cx = k->cx;
		if (k->clip) s[j].cdepth = k->cdepth;
	}
	return n;
}
/* the outline of a mask, a shape or a sprite of shapes, added to the path */
static void outline(cairo_t *cr, struct ftr *f, const struct inst *i, int frame, int deep) {
	if (i->id < 0 || i->id >= f->nch || deep > 8 || fabs(i->m.xx * i->m.yy - i->m.xy * i->m.yx) < 1e-9) return;
	const struct chr *k = &f->ch[i->id]; cairo_matrix_t was; cairo_get_matrix(cr, &was); cairo_transform(cr, &i->m);
	if (k->shape) for (int j = 0; j < k->no; j++) { if (k->o[j].fill >= 0) trace(cr, &k->p[k->o[j].path]); }
	else if (k->sprite) { struct inst s[MAXI]; int n = display_list(k, frame - i->born, s); for (int j = 0; j < n; j++) outline(cr, f, &s[j], frame - i->born, deep + 1); }
	cairo_set_matrix(cr, &was);
}
static void draw_timeline(cairo_t *cr, struct ftr *f, const struct chr *c, int frame, const struct cx *x, int deep) {
	struct inst s[MAXI]; if (deep > 8) return;
	int n = display_list(c, frame, s), until[16], masks = 0; if (c->frames > 0) frame %= c->frames;
	for (int j = 0; j < n; j++) {
		while (masks && s[j].depth > until[masks - 1]) { cairo_restore(cr); masks--; }
		if (s[j].cdepth) {                                           /* a mask: the layers above it, up to that depth, show only inside */
			if (masks < 16) { cairo_save(cr); cairo_new_path(cr); outline(cr, f, &s[j], frame, deep); cairo_clip(cr); until[masks++] = s[j].cdepth; }
			continue;
		}
		if (s[j].id < 0 || s[j].id >= f->nch) continue;
		const struct chr *k = &f->ch[s[j].id]; struct cx y;
		for (int i = 0; i < 4; i++) { y.mul[i] = x->mul[i] * s[j].cx.mul[i]; y.add[i] = x->add[i] + x->mul[i] * s[j].cx.add[i]; }
		double det = s[j].m.xx * s[j].m.yy - s[j].m.xy * s[j].m.yx; if (!isfinite(det) || fabs(det) < 1e-9 || y.mul[3] + y.add[3] <= 0.001) continue;
		cairo_save(cr); cairo_transform(cr, &s[j].m);
		if (k->shape) draw_shape(cr, k, &y); else if (k->sprite) draw_timeline(cr, f, k, frame - s[j].born, &y, deep + 1);
		cairo_restore(cr);
	}
	while (masks--) cairo_restore(cr);
}
void ftr_draw(struct ftr *f, cairo_t *cr, int frame) {
	struct cx x = { { 1, 1, 1, 1 }, { 0 } }; if (frame < 0) frame = 0;
	cairo_save(cr); cairo_rectangle(cr, 0, 0, f->w, f->h); cairo_clip(cr); cairo_scale(cr, 1 / 20.0, 1 / 20.0); draw_timeline(cr, f, &f->main, frame, &x, 0); cairo_restore(cr);
}
