/* wayhorn-explorer: the progress box of copying, moving, deleting, extracting and Memento's jobs, laid out as Vista's (400 x 163 px:
 * shell32's "ProgressDialog", measured in the VM). The header's film is Vista's own vector film, played by shell/ftr.c.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
#include "../ftr.h"

enum { FILM_WORK = 200, FILM_COPY, FILM_MOVE, FILM_APPLY, FILM_RECYCLE, FILM_DELETE };
struct pbox {
	int film; char head[300], line[700], state[200];         /* the title on the film; "from ... to ..."; the time left */
	int nk; const char *key[5]; char val[5][700];              /* what "More information" shows; none: no such button */
	double frac;                                              /* below 0: not known, the light runs along the whole bar */
};
static bool prog_kind(int k) { return k == D_PROGRESS || k == D_XPROGRESS || k == D_MMPROG; }

/* ---- "More information" stays as it was left ---- */
static bool prog_more(int set) {
	static int more = -1; char p[PATH_MAX]; snprintf(p, sizeof p, "%s/wayhorn/copybox", g_get_user_config_dir());
	if (set >= 0) { more = set; FILE *f = fopen(p, "w"); if (f) { fprintf(f, "details=%d\n", more); fclose(f); } }
	else if (more < 0) { more = 0; FILE *f = fopen(p, "r"); if (f) { if (fscanf(f, "details=%d", &more) != 1) more = 0; fclose(f); } }
	return more != 0;
}
static int prog_rows(void) {                                 /* lines of text above the bar */
	if (dlg.kind == D_MMPROG || !prog_more(-1)) return 2;
	return dlg.kind == D_XPROGRESS ? 3 : job && !job->dest_dir ? 3 : 5;
}
static void prog_geom(int *w, int *h) { *w = 400 + 16; *h = 163 + 15 * (prog_rows() - 2) + 35; }

/* ---- words ---- */
static void prog_bytes(double b, char *out, size_t n) {        /* three figures, as the shell writes sizes: 1.21 GB, 497 MB */
	static const char *u[] = { "bytes", "KB", "MB", "GB", "TB" }; int k = 0;
	while (b >= 1000 && k < 4) { b /= 1024; k++; }
	if (!k) snprintf(out, n, "%.0f bytes", b);
	else { int d = b >= 100 ? 0 : b >= 10 ? 1 : 2; double p = d == 0 ? 1 : d == 1 ? 10 : 100; snprintf(out, n, "%.*f %s", d, floor(b * p) / p, u[k]); }
}
static void prog_items(int items, double bytes, char *out, size_t n) {
	char b[48]; prog_bytes(bytes, b, sizeof b);
	if (items == 1) snprintf(out, n, "1 item (%s)", b); else snprintf(out, n, "%'d items (%s)", items, b);
}
static void prog_span(long s, char *out, size_t n) {
	long h = s / 3600, m = s % 3600 / 60;
	s = s < 600 ? (s % 60 + 2) / 5 * 5 : 0; if (s == 60) { s = 0; if (++m == 60) { m = 0; h++; } }
	if (h) { if (m) snprintf(out, n, "%ld Hour%s and %ld Minute%s", h, h == 1 ? "" : "s", m, m == 1 ? "" : "s"); else snprintf(out, n, "%ld Hour%s", h, h == 1 ? "" : "s"); }
	else if (m) { if (s) snprintf(out, n, "%ld Minute%s and %ld Seconds", m, m == 1 ? "" : "s", s); else snprintf(out, n, "%ld Minute%s", m, m == 1 ? "" : "s"); }
	else snprintf(out, n, "%ld Seconds", s);
}
/* "Documents (/home/me/Documents)"; how 1: "(/home/.../Documents)", 2: "(.../Documents)" */
static void prog_where(const char *dir, int how, char *out, size_t n) {
	char *b = g_path_get_basename(dir); const char *sl = strchr(dir + (dir[0] == '/'), '/');
	if (!strcmp(dir, "/")) snprintf(out, n, "/");
	else if (how == 0 || !sl || sl == strrchr(dir, '/')) snprintf(out, n, "%s (%s)", b, dir);
	else if (how == 1) snprintf(out, n, "%s (%.*s/.../%s)", b, (int)(sl - dir), dir, b);
	else snprintf(out, n, "%s (.../%s)", b, b);
	g_free(b);
}
static void prog_fromto(const char *from, const char *to, char *out, size_t n) {          /* as much of the folders as the line holds */
	static const int how[4][2] = { { 0, 0 }, { 1, 1 }, { 1, 2 }, { 2, 2 } }; char a[300], b[300];
	for (int i = 0; i < 4; i++) {
		prog_where(from, how[i][0], a, sizeof a);
		if (to) { prog_where(to, how[i][1], b, sizeof b); snprintf(out, n, "from %s to %s", a, b); } else snprintf(out, n, "from %s", a);
		if (ui_text_width(ui_font, out) <= 355) return;
	}
}

/* ---- how fast, how long: the speed of the last few seconds, the time left once a second ---- */
static struct { const void *who; long t0, at, said; double last, speed; long left; } PT;
static void prog_time(const void *who, double done, double total) {
	long now = now_ms();
	if (PT.who != who) { memset(&PT, 0, sizeof PT); PT.who = who; PT.t0 = PT.at = now; PT.last = done; PT.left = -1; }
	if (now - PT.at >= 250) {
		double v = (done - PT.last) * 1000 / (now - PT.at); if (v < 0) v = 0;
		PT.speed = PT.speed > 0 ? PT.speed * 0.85 + v * 0.15 : v; PT.at = now; PT.last = done;
	}
	if (now - PT.t0 >= 1500 && PT.speed > 0 && (!PT.said || now - PT.said >= 1000)) { PT.said = now; double l = (total - done) / PT.speed; PT.left = l < 0 ? 0 : l > 360000 ? 360000 : (long)l; }
}

static void prog_job(struct pbox *b) {
	static const char *verb[] = { "Copying", "Moving", "Recycling", "Deleting" }; static const int film[] = { FILM_COPY, FILM_MOVE, FILM_RECYCLE, FILM_DELETE };
	bool bytes = job->kind == J_COPY || job->kind == J_MOVE, counted = __atomic_load_n(&job->counted, __ATOMIC_ACQUIRE);
	double tot = __atomic_load_n(&job->total, __ATOMIC_RELAXED), dn = __atomic_load_n(&job->done, __ATOMIC_RELAXED);
	int it = __atomic_load_n(&job->items_total, __ATOMIC_RELAXED), id = __atomic_load_n(&job->items_done, __ATOMIC_RELAXED);
	if (id > it) id = it;
	if (dn > tot) dn = tot;
	b->film = film[job->kind]; char s[200], sp[96];
	prog_items(it, tot, s, sizeof s); snprintf(b->head, sizeof b->head, "%s %s", verb[job->kind], s);
	char *from = job->src->len ? g_path_get_dirname(g_ptr_array_index(job->src, 0)) : g_strdup("/"); bool bin = strstr(from, "/Trash/files") != NULL;
	if (bin && !job->dest_dir) snprintf(b->line, sizeof b->line, "from Recycle Bin"); else prog_fromto(from, job->dest_dir, b->line, sizeof b->line);
	double a = bytes && tot > 0 ? dn : id, z = bytes && tot > 0 ? tot : it;
	b->frac = counted && z > 0 ? a / z : 0;
	char span[96] = ""; if (counted) { prog_time(job, a, z); if (PT.left >= 0) prog_span(PT.left, span, sizeof span); }
	if (job->cancelled) snprintf(b->state, sizeof b->state, "Canceling...");
	else if (!counted) snprintf(b->state, sizeof b->state, "Discovered %s...", s);
	else if (span[0]) snprintf(b->state, sizeof b->state, "About %s remaining", span);
	else snprintf(b->state, sizeof b->state, "Calculating...");
	if (span[0] && !job->cancelled) snprintf(dlg.title, sizeof dlg.title, "%.50s remaining", span); else snprintf(dlg.title, sizeof dlg.title, "%.63s", b->head);
	int k = 0;
	b->key[k] = "From:"; if (bin) snprintf(b->val[k++], 700, "Recycle Bin"); else prog_where(from, 0, b->val[k++], 700);
	if (job->dest_dir) { b->key[k] = "To:"; prog_where(job->dest_dir, 0, b->val[k++], 700); }
	b->key[k] = "Time remaining:"; if (span[0] && !job->cancelled) snprintf(b->val[k++], 700, "About %s", span); else snprintf(b->val[k++], 700, "%s", b->state);
	b->key[k] = "Items remaining:"; if (bytes) { prog_bytes(tot - dn, sp, sizeof sp); snprintf(b->val[k++], 700, "%'d (%s)", it - id, sp); } else snprintf(b->val[k++], 700, "%'d", it - id);
	if (bytes) { b->key[k] = "Speed:"; if (PT.speed > 0) { prog_bytes(PT.speed, sp, sizeof sp); snprintf(b->val[k++], 700, "%s/sec", sp); } else snprintf(b->val[k++], 700, "Calculating..."); }
	b->nk = k; g_free(from);
}
static void prog_extract(struct pbox *b) {
	int n = xj->req.mem ? (int)xj->req.mem->len : xj->a ? xj->a->n : 0, pct = __atomic_load_n(&xj->pct, __ATOMIC_RELAXED);
	b->film = FILM_COPY; if (n == 1) snprintf(b->head, sizeof b->head, "Extracting 1 item"); else snprintf(b->head, sizeof b->head, "Extracting %'d items", n);
	prog_fromto(xj->req.file, xj->req.dest, b->line, sizeof b->line); b->frac = pct / 100.0;
	char span[96] = ""; prog_time(xj, pct, 100); if (PT.left >= 0 && pct > 0) prog_span(PT.left, span, sizeof span);
	if (xj->cancelled) snprintf(b->state, sizeof b->state, "Canceling..."); else if (span[0]) snprintf(b->state, sizeof b->state, "About %s remaining", span); else snprintf(b->state, sizeof b->state, "Calculating...");
	if (span[0] && !xj->cancelled) snprintf(dlg.title, sizeof dlg.title, "%.50s remaining", span); else snprintf(dlg.title, sizeof dlg.title, "%.63s", b->head);
	b->key[0] = "From:"; prog_where(xj->req.file, 0, b->val[0], 700); b->key[1] = "To:"; prog_where(xj->req.dest, 0, b->val[1], 700);
	b->key[2] = "Time remaining:"; if (span[0] && !xj->cancelled) snprintf(b->val[2], 700, "About %s", span); else snprintf(b->val[2], 700, "%s", b->state);
	b->nk = 3;
}

/* ---- drawing ---- */
static cairo_surface_t *prog_pic(int i) {
	static const char *nm[9] = { "bar", "fill", "light", "more_0", "more_1", "more_2", "less_0", "less_1", "less_2" }; static cairo_surface_t *s[9]; static bool tried[9];
	if (!tried[i]) { tried[i] = true; char p[900]; snprintf(p, sizeof p, "%s/copybox/%s.png", ui_assets_dir(), nm[i]); s[i] = cairo_image_surface_create_from_png(p); if (cairo_surface_status(s[i]) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s[i]); s[i] = NULL; } }
	return s[i];
}
/* a picture of the style stretched with its sizing margins (left, right, top, bottom); they shrink when the place is too small */
static void prog_stretch(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double h, const int *mg) {
	double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s), l = mg[0], r = mg[1], t = mg[2], b = mg[3];
	double kx = l + r > w ? w / (l + r) : 1, ky = t + b > h ? h / (t + b) : 1;
	double sx[4] = { 0, l, iw - r, iw }, sy[4] = { 0, t, ih - b, ih }, dx[4] = { x, x + floor(l * kx), x + w - floor(r * kx), x + w }, dy[4] = { y, y + floor(t * ky), y + h - floor(b * ky), y + h };
	for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) {
		double sw = sx[i + 1] - sx[i], sh = sy[j + 1] - sy[j], dw = dx[i + 1] - dx[i], dh = dy[j + 1] - dy[j]; if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) continue;
		cairo_surface_t *c = cairo_surface_create_for_rectangle(s, sx[i], sy[j], sw, sh);
		cairo_save(cr); cairo_rectangle(cr, dx[i], dy[j], dw, dh); cairo_clip(cr); cairo_translate(cr, dx[i], dy[j]); cairo_scale(cr, dw / sw, dh / sh);
		cairo_set_source_surface(cr, c, 0, 0); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);   /* as the theme engine does */ cairo_paint(cr); cairo_restore(cr); cairo_surface_destroy(c);
	}
}
static void prog_bar(cairo_t *cr, double x, double y, double w, double h, double frac) {
	if (frac > 1) frac = 1;
	bool run = frac < 0; double fw = run ? w : floor(w * frac + 0.5), fx = x;
	if (ui_vstyle_control(cr, "controls/progress_bar", 0, x, y, w, h)) {                 /* an imported visual style's bar */
		if (run) { double p = fmod(now_ms() / 1000.0 * 160, w + 80) - 80, a = fmax(p, 2), b = fmin(p + 80, w - 2); if (b > a) ui_vstyle_control(cr, "controls/progress_fill", 0, x + a, y + 2, b - a, h - 4); }
		else if (fw > 3) ui_vstyle_control(cr, "controls/progress_fill", 0, x + 2, y + 2, fw - 2, h - 4);
		return;
	}
	cairo_surface_t *bar = prog_pic(0), *fill = prog_pic(1), *light = prog_pic(2);
	static const int mb[4] = { 9, 9, 7, 6 }, mf[4] = { 25, 25, 7, 6 };
	if (!bar || !fill) {                                                                 /* no art: the same bar drawn by hand */
		rrect(cr, x + 0.5, y + 0.5, w - 1, h - 1, 2); cairo_set_source_rgb(cr, 0.85, 0.85, 0.85); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.62, 0.62, 0.62); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		if (run) { double p = fmod(now_ms() / 1000.0 * 160, w + 80) - 80; fx = x + fmax(p, 1); fw = fmin(p + 80, w - 1) - fmax(p, 1); }
		if (fw > 0) { cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h); cairo_pattern_add_color_stop_rgb(g, 0, 0.75, 0.97, 0.78); cairo_pattern_add_color_stop_rgb(g, 0.48, 0.50, 0.90, 0.54); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.06, 0.78, 0.16); cairo_pattern_add_color_stop_rgb(g, 1, 0.25, 0.85, 0.35);
			cairo_set_source(cr, g); cairo_rectangle(cr, fx, y + 1, fw, h - 2); cairo_fill(cr); cairo_pattern_destroy(g); }
		return;
	}
	prog_stretch(cr, bar, x, y, w, h, mb);
	if (run) { cairo_save(cr); cairo_rectangle(cr, x + 1, y + 1, w - 2, h - 2); cairo_clip(cr); double p = fmod(now_ms() / 1000.0 * 200, w + 120) - 120; prog_stretch(cr, fill, x + p, y, 120, h, mf); cairo_restore(cr); }
	else if (fw > 2) {
		prog_stretch(cr, fill, fx, y, fw, h, mf);
		if (light) {                                                                 /* 12 px every 1/30 s, a second between two runs */
			double lw = 127, cyc = (w + lw) / 360.0 + 1, p = fmod(now_ms() / 1000.0, cyc) * 360 - lw;
			cairo_save(cr); cairo_rectangle(cr, fx, y, fw, h); cairo_clip(cr); cairo_translate(cr, fx + p, y); cairo_scale(cr, 1, h / cairo_image_surface_get_height(light)); cairo_set_source_surface(cr, light, 0, 0); cairo_paint(cr); cairo_restore(cr);
		}
	}
}
static void prog_header(cairo_t *cr, double ox, double oy, int film, const char *head) {
	static struct ftr *f; static int have; static long t0;
	if (have != film) { have = film; t0 = now_ms(); if (f) ftr_free(f); char p[900]; snprintf(p, sizeof p, "%s/copybox/ftr%d.bin", ui_assets_dir(), film); f = ftr_load(p); }
	cairo_save(cr); cairo_rectangle(cr, ox, oy, 400, 40); cairo_clip(cr); cairo_translate(cr, ox, oy);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 400, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, 9 / 255., 74 / 255., 116 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.5, 32 / 255., 121 / 255., 140 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 5 / 255., 111 / 255., 90 / 255.);
	cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g);
	if (f) ftr_draw(f, cr, (int)((now_ms() - t0) * 24 / 1000));
	cairo_restore(cr);
	ui_text(cr, "Segoe UI 12", head, ox + 22, oy + 8, 356, 0, 1, 1, 1, 1, false);
}
static void prog_paint(cairo_t *cr, double x, double y, struct pbox *b) {
	double ox = x + 8, oy = y + 27; int rows = prog_rows(), ch = 163 + 15 * (rows - 2);
	set_page(cr); cairo_rectangle(cr, ox, oy, 400, ch); cairo_fill(cr);
	prog_header(cr, ox, oy, b->film, b->head);
	bool more = b->nk && prog_more(-1);
	if (more) for (int i = 0; i < b->nk && i < rows; i++) {
		ui_text(cr, ui_font, b->key[i], ox + 22, oy + 49 + 15 * i, 92, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, b->val[i], ox + 115, oy + 49 + 15 * i, 263, 0, 0, 0, 0, 1, false);
	} else { ui_text(cr, ui_font, b->line, ox + 22, oy + 49, 356, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, b->state, ox + 22, oy + 64, 356, 0, 0, 0, 0, 1, false); }
	double by = oy + 90 + 15 * (rows - 2);
	prog_bar(cr, ox + 22, by, 355, 15, b->frac);
	ui_set_face(cr); cairo_rectangle(cr, ox, by + 30, 400, ch - (by + 30 - oy)); cairo_fill(cr);
	if (ui_dark()) cairo_set_source_rgb(cr, DK_LINE); else cairo_set_source_rgb(cr, 223 / 255., 223 / 255., 223 / 255.);
	cairo_rectangle(cr, ox, by + 30, 400, 1); cairo_fill(cr);
	if (b->nk) {
		dlg.chk_r = (struct rect){ ox + 20, by + 38, 24 + ui_text_width(ui_font, more ? "Less information" : "More information") + 4, 23 };
		bool hot = inr(dlg.chk_r, px, py); cairo_surface_t *a = prog_pic((more ? 6 : 3) + (hot ? mouse_down ? 2 : 1 : 0));
		if (a) { cairo_set_source_surface(cr, a, ox + 22, by + 39); cairo_paint(cr); }
		else { double cx = ox + 31.5, cy = by + 48.5, s = more ? -1 : 1; cairo_new_path(cr); cairo_arc(cr, cx, cy, 8.5, 0, 2 * M_PI); cairo_set_source_rgb(cr, 0.95, 0.95, 0.95); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.55, 0.55, 0.55); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			cairo_move_to(cr, cx - 3.5, cy - 2 * s); cairo_line_to(cr, cx, cy + 1.5 * s); cairo_line_to(cr, cx + 3.5, cy - 2 * s); cairo_set_source_rgb(cr, 0.2, 0.2, 0.2); cairo_set_line_width(cr, 2); cairo_stroke(cr); }
		ui_text(cr, ui_font, more ? "Less information" : "More information", ox + 43, by + 44, 200, 0, 0, 0, 0, 1, false);
	} else dlg.chk_r = (struct rect){ 0, 0, 0, 0 };
	dlg.br[0] = (struct rect){ ox + 303, by + 39, 75, 24 };
	bool hot = dlg.hover == 0;
	ui_button_frame(cr, dlg.br[0].x, dlg.br[0].y, 75, 24, ui_button_state(true, hot, hot && mouse_down, true));
	ui_text(cr, ui_font, dlg.btn[0], dlg.br[0].x, dlg.br[0].y + 4, 75, 1, 0, 0, 0, 1, false);
}
static void prog_draw(cairo_t *cr, double x, double y) {
	struct pbox b; memset(&b, 0, sizeof b);
	if (dlg.kind == D_PROGRESS && job) prog_job(&b); else if (dlg.kind == D_XPROGRESS && xj) prog_extract(&b); else return;
	prog_paint(cr, x, y, &b);
}
static long prog_at;                                            /* when the box was last drawn: 24 pictures a second, only of the box */
static int prog_wait(int timeout) {
	if (!prog_kind(dlg.kind)) return timeout;
	long l = prog_at + 41 - now_ms(); if (l < 0) l = 0;
	return timeout < 0 || l < timeout ? (int)l : timeout;
}
