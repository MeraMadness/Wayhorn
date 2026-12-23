/* wayhorn-explorer: the views: a layout for every mode, thumbnails, grouping.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- views: a layout for every mode, thumbnails, grouping ---------- */

static void wake(void);

/* thumbnails of pictures, made one at a time on a worker thread and kept in a small cache */
#define TMAX 240
struct thumb { char *path; time_t mtime; cairo_surface_t *s; int state; long use; };      /* state: 0 queued or loading, 1 ready, 2 could not be read */
static struct thumb thumbs[TMAX]; static int n_thumbs; static long thumb_clock;
static pthread_mutex_t tmx = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t tcv = PTHREAD_COND_INITIALIZER;
static int tqueue[TMAX]; static int tq_n; static bool tth_up;

static void *thumb_worker(void *arg) {
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&tmx);
		while (!tq_n) pthread_cond_wait(&tcv, &tmx);
		int i = tqueue[--tq_n];                                         /* the newest request first: that is what is on screen */
		char *path = g_strdup(thumbs[i].path);
		pthread_mutex_unlock(&tmx);
		cairo_surface_t *s = NULL;
		char *ct = g_content_type_guess(path, NULL, 0, NULL);
		time_t mt = 0; { struct stat st; if (stat(path, &st) == 0) mt = st.st_mtime; }
		GdkPixbuf *pb = vt_thumb_make(path, ct, mt, 256);                  /* pictures directly; videos, PDFs, documents ... through the system thumbnailers and the shared cache */
		g_free(ct); g_free(path);
		if (pb) {
			int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
			const guchar *src = gdk_pixbuf_get_pixels(pb);
			s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
			unsigned char *dst = cairo_image_surface_get_data(s);
			int ds = cairo_image_surface_get_stride(s);
			for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
				const guchar *p = src + y * rs + x * n; unsigned a = n == 4 ? p[3] : 255;
				*((uint32_t *)(dst + y * ds) + x) = (a << 24) | ((p[0] * a / 255) << 16) | ((p[1] * a / 255) << 8) | (p[2] * a / 255);
			}
			cairo_surface_mark_dirty(s);
			g_object_unref(pb);
		}
		pthread_mutex_lock(&tmx);
		thumbs[i].s = s; thumbs[i].state = s ? 1 : 2;
		pthread_mutex_unlock(&tmx);
		wake();
	}
	return NULL;
}

static cairo_surface_t *thumb_get(const struct entry *e) {
	if (e->size > 64 * 1024 * 1024 && !strcmp(e->icon, "image")) return NULL;       /* (videos and documents are handled by their thumbnailer, however big) */
	cairo_surface_t *ret = NULL;
	pthread_mutex_lock(&tmx);
	int slot = -1;
	for (int i = 0; i < n_thumbs; i++) if (!strcmp(thumbs[i].path, e->path)) { slot = i; break; }
	if (slot >= 0) {
		thumbs[slot].use = ++thumb_clock;
		if (thumbs[slot].state != 0 && thumbs[slot].mtime != e->mtime) {                 /* the picture changed: make it again */
			if (thumbs[slot].s) cairo_surface_destroy(thumbs[slot].s);
			thumbs[slot].s = NULL; thumbs[slot].state = 0; thumbs[slot].mtime = e->mtime;
			tqueue[tq_n++] = slot; pthread_cond_signal(&tcv);
		} else if (thumbs[slot].state == 1) ret = thumbs[slot].s;
	} else {
		if (n_thumbs < TMAX) slot = n_thumbs++;
		else {                                                                             /* evict the least recently used one that is not being made */
			long best = -1;
			for (int i = 0; i < n_thumbs; i++) if (thumbs[i].state != 0 && (best < 0 || thumbs[i].use < thumbs[best].use)) best = i;
			slot = (int)best;
			if (slot >= 0) { g_free(thumbs[slot].path); if (thumbs[slot].s) cairo_surface_destroy(thumbs[slot].s); }
		}
		if (slot >= 0) {
			thumbs[slot] = (struct thumb){ g_strdup(e->path), e->mtime, NULL, 0, ++thumb_clock };
			tqueue[tq_n++] = slot;
			if (!tth_up) { tth_up = true; pthread_t t; pthread_create(&t, NULL, thumb_worker, NULL); pthread_detach(t); }
			pthread_cond_signal(&tcv);
		}
	}
	pthread_mutex_unlock(&tmx);
	return ret;
}

static void blit_icon(cairo_t *cr, const char *name, double x, double y, int box) {
	int src = box <= 16 ? 16 : box <= 32 ? 32 : box <= 48 ? 48 : 256;
	cairo_surface_t *s = icon(name, src);
	if (!s && src == 256) s = icon(name, 48);                           /* icons cut at 48 at most (the blank discs) */
	if (!s) return;
	double k = box / (double)cairo_image_surface_get_width(s);
	cairo_save(cr);
	cairo_translate(cr, x, y);
	if (k != 1) cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, s, 0, 0);
	if (k != 1) cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
	cairo_paint(cr);
	cairo_restore(cr);
}

/* a picture in a white frame with a soft shadow, as Vista shows thumbnails */
static void draw_thumb(cairo_t *cr, cairo_surface_t *s, double x, double y, int box, bool film) { vt_draw_thumb(cr, s, x, y, box, film); }

/* the picture or icon of an item inside a square `box` at (x, y) */
static void draw_glyph(cairo_t *cr, const struct entry *e, double x, double y, int box) {
	if (box >= 40 && (e->thumb || !strcmp(e->icon, "image"))) {
		cairo_surface_t *t = thumb_get(e);
		if (t) { draw_thumb(cr, t, x, y, box, !strcmp(e->icon, "video")); return; }
	}
	blit_icon(cr, e->icon, x, y, box);
}

/* ---- grouping ---- */

static void compute_groups(void) {
	time_t now = time(NULL);
	struct tm tn; localtime_r(&now, &tn);
	tn.tm_hour = tn.tm_min = tn.tm_sec = 0;
	time_t today = mktime(&tn);
	int wd = tn.tm_wday == 0 ? 6 : tn.tm_wday - 1;                              /* days since Monday */
	for (int i = 0; i < n_ents; i++) {
		struct entry *e = &ents[i];
		e->gkey[0] = 0; e->gord = 0;
		if (bn_view_dev()) { snprintf(e->gkey, sizeof e->gkey, "Files Ready to Be Written to the Disc"); continue; }   /* a disc's waiting files: one group */
		switch (group_by) {
		case 1: {
			unsigned char c = (unsigned char)e->name[0];
			if (c >= '0' && c <= '9') { snprintf(e->gkey, sizeof e->gkey, "0 - 9"); e->gord = 0; }
			else if (c < 128 && g_ascii_isalpha(c)) { snprintf(e->gkey, sizeof e->gkey, "%c", g_ascii_toupper(c)); e->gord = 1 + (g_ascii_toupper(c) - 'A'); }
			else { snprintf(e->gkey, sizeof e->gkey, "Other"); e->gord = 40; }
			break; }
		case 2: {
			struct tm tm; localtime_r(&e->mtime, &tm); tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
			time_t day = mktime(&tm);
			long d = (long)((today - day) / 86400);
			struct tm tt; localtime_r(&now, &tt);
			const char *k; int o;
			if (day >= today) { k = "Today"; o = 0; }
			else if (d == 1) { k = "Yesterday"; o = 1; }
			else if (d <= wd) { k = "Earlier this week"; o = 2; }
			else if (d <= wd + 7) { k = "Last week"; o = 3; }
			else if (tm.tm_year == tt.tm_year && tm.tm_mon == tt.tm_mon) { k = "Earlier this month"; o = 4; }
			else if ((tm.tm_year == tt.tm_year && tm.tm_mon == tt.tm_mon - 1) || (tt.tm_mon == 0 && tm.tm_year == tt.tm_year - 1 && tm.tm_mon == 11)) { k = "Last month"; o = 5; }
			else if (tm.tm_year == tt.tm_year) { k = "Earlier this year"; o = 6; }
			else { k = "A long time ago"; o = 7; }
			snprintf(e->gkey, sizeof e->gkey, "%s", k); e->gord = o;
			break; }
		case 3: snprintf(e->gkey, sizeof e->gkey, "%s", e->type ? e->type : "File"); e->gord = e->dir ? 0 : 1; break;
		case 4: {
			const char *k; int o;
			if (e->dir) { k = "Unspecified"; o = 0; }
			else if (e->size < 10 * 1024) { k = "Tiny (0 - 10 KB)"; o = 1; }
			else if (e->size < 100 * 1024) { k = "Small (10 - 100 KB)"; o = 2; }
			else if (e->size < 1024 * 1024) { k = "Medium (100 KB - 1 MB)"; o = 3; }
			else if (e->size < 16 * 1024 * 1024) { k = "Large (1 - 16 MB)"; o = 4; }
			else if (e->size < 128 * 1024 * 1024) { k = "Huge (16 - 128 MB)"; o = 5; }
			else { k = "Gigantic (> 128 MB)"; o = 6; }
			snprintf(e->gkey, sizeof e->gkey, "%s", k); e->gord = o;
			break; }
		}
	}
}

/* ---- the layout ---- */

#define GH 32
#define PADX 8
#define PADY 6
static const char *view_names[7] = { "Extra Large Icons", "Large Icons", "Medium Icons", "Small Icons", "List", "Details", "Tiles" };

static void mode_cell(double vw, int *cw, int *ch, int *isz) {
	switch (view_mode) {
	case V_XL: *isz = 256; *cw = 284; *ch = 316; break;
	case V_LARGE: *isz = 96; *cw = pic_folder ? 105 : 118; *ch = 148; break;
	case V_MEDIUM: *isz = 48; *cw = 84; *ch = 96; break;
	case V_SMALL: *isz = 16; *cw = 176; *ch = 22; break;
	case V_LIST: *isz = 16; *cw = 190; *ch = 22; break;
	case V_TILES: *isz = 48; *cw = 240; *ch = 58; break;
	default: *isz = 16; *cw = (int)vw; *ch = ROW_H; break;
	}
}

static void flow(struct rect L, double vw, double vh) {
	int cw, ch, isz;
	mode_cell(vw, &cw, &ch, &isz);
	free(lay); lay = calloc(n_vis ? n_vis : 1, sizeof *lay);
	free(glay); glay = calloc(n_vis + 2, sizeof *glay); n_glay = 0;
	bool grouped = (group_by || bn_view_dev()) && view_mode != V_LIST;
	double x = PADX, y = PADY;
	content_w = 0;
	int rows_per_col = view_mode == V_LIST ? (int)fmax(1, floor((vh - PADY) / ch)) : 0, list_i = 0;
	int v = 0;
	while (v < n_vis) {
		int gstart = v;
		if (grouped) {
			const char *key = ents[vis[v]].gkey;
			int cnt = 0; while (v + cnt < n_vis && !strcmp(ents[vis[v + cnt]].gkey, key)) cnt++;
			struct grp_lay *g = &glay[n_glay++];
			g->first = v; g->count = cnt; snprintf(g->label, sizeof g->label, "%s", key);
			g->r = (struct rect){ 0, y, vw, GH };
			y += GH; x = PADX;
		}
		int end = grouped ? glay[n_glay - 1].first + glay[n_glay - 1].count : n_vis;
		for (; v < end; v++) {
			if (view_mode == V_DETAILS) { lay[v].r = (struct rect){ 0, y, vw, ROW_H }; y += ROW_H; }
			else if (view_mode == V_LIST) {
				int col = list_i / rows_per_col, row = list_i % rows_per_col; list_i++;
				lay[v].r = (struct rect){ PADX + col * cw, PADY + row * ch, cw, ch };
				if (lay[v].r.x + cw + PADX > content_w) content_w = lay[v].r.x + cw + PADX;
			} else {
				if (x + cw > vw - PADX + 1 && x > PADX) { x = PADX; y += ch; }
				lay[v].r = (struct rect){ x, y, cw, ch }; x += cw;
			}
		}
		if (view_mode != V_DETAILS && view_mode != V_LIST) { if (x > PADX || v > gstart) y += ch; x = PADX; }
		(void)gstart;
		if (!grouped) break;
	}
	content_h_v = (view_mode == V_LIST ? PADY + rows_per_col * ch : y + PADY);
	if (view_mode == V_DETAILS) content_w = vw;
	(void)L;
}

static void layout_compute(void) {
	struct rect L = list_rect();
	flow(L, L.w, L.h);
	if (view_mode == V_LIST) {
		if (content_w > L.w) flow(L, L.w, L.h - SB_W);                    /* a horizontal scroll bar takes the bottom strip */
	} else if (content_h_v > L.h) flow(L, L.w - SB_W, L.h);               /* a vertical one takes the right strip */
	double maxy = fmax(0, content_h_v - L.h), maxx = fmax(0, content_w - L.w);
	if (view_mode == V_LIST) { maxy = 0; } else maxx = 0;
	if (scroll_y > maxy) scroll_y = maxy;
	if (scroll_x > maxx) scroll_x = maxx;
	if (scroll_y < 0) scroll_y = 0;
	if (scroll_x < 0) scroll_x = 0;
}

static struct rect sb_rect(void) {
	struct rect L = list_rect();
	return view_mode == V_LIST ? (struct rect){ L.x, L.y + L.h - SB_W, L.w, SB_W } : (struct rect){ LIST_R - SB_W, L.y, SB_W, L.h };
}
static bool need_sb(void) {
	struct rect L = list_rect();
	return view_mode == V_LIST ? content_w > L.w : content_h_v > L.h;
}
static double sb_content(void) { return view_mode == V_LIST ? content_w : content_h_v; }
static double sb_view(void) { struct rect L = list_rect(); return view_mode == V_LIST ? L.w : L.h; }
static double *sb_scroll(void) { return view_mode == V_LIST ? &scroll_x : &scroll_y; }
static double sb_track(void) { struct rect s = sb_rect(); return (view_mode == V_LIST ? s.w : s.h) - 32; }
static double sb_thumb(void) { return fmax(sb_track() * sb_view() / sb_content(), 14); }
static double sb_max(void) { return fmax(0, sb_content() - sb_view()); }
static double sb_thumb_pos(void) { double m = sb_max(); return m > 0 ? (sb_track() - sb_thumb()) * *sb_scroll() / m : 0; }
#define STEP 42

static GPtrArray *clip; static bool clip_cut;                   /* (defined again with the clipboard code below) */
/* an item's name; in the classic schemes a selected one sits on the selection colour in white (the VM) */
static void item_name(cairo_t *cr, const char *t, double x, double y, double w, int align, bool sel) {
	if (!(sel && ui_classic())) { ui_text(cr, ui_font, t, x, y, w, align, 0, 0, 0, 1, false); return; }
	double tw = fmin(ui_text_width(ui_font, t) + 4, w), tx = align == 1 ? x + (w - tw) / 2 : x - 2;
	ui_set_highlight(cr); cairo_rectangle(cr, tx, y, tw, 17); cairo_fill(cr);
	ui_text(cr, ui_font, t, x, y, w, align, 1, 1, 1, 1, false);
}
static void draw_item(cairo_t *cr, struct entry *e, struct rect r, int v) {
	bool hot = hover_row == v, editing = rn_idx == vis[v], xc = ui_classic();
	int cw, ch, isz; mode_cell(r.w, &cw, &ch, &isz);
	if ((e->sel || hot) && !xc) {
		ui_glass_hover(cr, r.x + 1, r.y, r.w - 2, r.h, 3, e->sel ? 1 : 0);
	}
	/* the name: shown, or being edited */
	struct rect nm;
	switch (view_mode) {
	case V_XL: case V_LARGE: case V_MEDIUM: nm = (struct rect){ r.x + 3, r.y + isz + 10, r.w - 6, 20 }; break;
	case V_TILES: nm = (struct rect){ r.x + 56, r.y + 6, r.w - 62, 18 }; break;
	case V_DETAILS: nm = (struct rect){ r.x + 24, r.y, col_w[0] - 28, ROW_H }; break;
	default: nm = (struct rect){ r.x + 24, r.y + 1, r.w - 28, r.h - 2 }; break;
	}
	bool icon_mode = view_mode <= V_MEDIUM;
	bool ghost = false;                                              /* Cut leaves the item in place, drawn half transparent until it is pasted */
	if (clip_cut && clip) for (guint k = 0; k < clip->len; k++) if (!strcmp(g_ptr_array_index(clip, k), e->path)) { ghost = true; break; }
	if (ghost) cairo_push_group(cr);
	bool tint = xc && e->sel;                                        /* classic: a selected icon is tinted with the selection colour */
	if (tint) cairo_push_group(cr);
	if (icon_mode) draw_glyph(cr, e, r.x + (r.w - isz) / 2.0, r.y + 6, isz);
	else if (view_mode == V_TILES) draw_glyph(cr, e, r.x + 4, r.y + 5, 48);
	else draw_glyph(cr, e, r.x + 5, r.y + 2.5, 16);
	if (printers) { struct prninfo *pi = prn_of(e->orig ? e->orig : "");          /* the default printer wears Vista's green check */
		if (pi && pi->dflt) { double bx = icon_mode ? r.x + (r.w + isz) / 2.0 - 14 : view_mode == V_TILES ? r.x + 38 : r.x + 13, by = icon_mode ? r.y + 6 + isz - 14 : view_mode == V_TILES ? r.y + 39 : r.y + 10, br = view_mode == V_TILES || icon_mode ? 7 : 4;
			cairo_new_path(cr); cairo_arc(cr, bx + br, by + br, br, 0, 2 * M_PI); cairo_set_source_rgb(cr, 0.13, 0.62, 0.13); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			cairo_set_line_width(cr, br > 5 ? 2 : 1.4); cairo_move_to(cr, bx + br * 0.5, by + br); cairo_line_to(cr, bx + br * 0.9, by + br * 1.45); cairo_line_to(cr, bx + br * 1.55, by + br * 0.55); cairo_stroke(cr); }
		if (pi && pi->paused) { }
	}
	if (bn_view_dev()) {                                                 /* waiting to be written: Vista's blue arrow, bottom left */
		if (icon_mode) blit_icon(cr, "burnovl", r.x + (r.w - isz) / 2.0, r.y + 6 + isz - 16, 16);
		else if (view_mode == V_TILES) blit_icon(cr, "burnovl", r.x + 4, r.y + 5 + 32, 16);
		else blit_icon(cr, "burnovl", r.x + 4, r.y + 9, 9);
	}
	if (tint) {
		cairo_pattern_t *g = cairo_pop_group(cr);
		cairo_set_source(cr, g); cairo_paint(cr);
		cairo_push_group(cr); ui_set_highlight(cr); cairo_mask(cr, g); cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, 0.5);
		cairo_pattern_destroy(g);
	}
	if (ghost) { cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, 0.5); }
	if (editing) {
		rrect(cr, nm.x + 0.5, nm.y + 0.5, nm.w, nm.h - 1 < 14 ? 18 : nm.h - 1, 2);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.35, 0.55, 0.80); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		int tw = ui_text_width(ui_font, rn_buf);
		double ty = nm.y + (nm.h - 18) / 2.0 + 2, tx = nm.x + 3;
		if (rn_sel) { char pre[256]; snprintf(pre, sizeof pre, "%.*s", (int)rn_sel_end, rn_buf); int sw = ui_text_width(ui_font, pre); cairo_set_source_rgb(cr, 0.20, 0.45, 0.80); cairo_rectangle(cr, tx, ty + 1, sw + 1, 16); cairo_fill(cr);
			ui_text(cr, ui_font, pre, tx, ty, sw + 4, 0, 1, 1, 1, 1, false);
			ui_text(cr, ui_font, rn_buf + rn_sel_end, tx + sw, ty, nm.w - 8 - sw, 0, 0, 0, 0, 1, false); }
		else { char pre[256]; snprintf(pre, sizeof pre, "%.*s", (int)fmin(rn_caret, strlen(rn_buf)), rn_buf); int cw = ui_text_width(ui_font, pre); (void)tw;
			ui_text(cr, ui_font, rn_buf, tx, ty, nm.w - 8, 0, 0, 0, 0, 1, false); cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, tx + 1 + fmin(cw, nm.w - 8), ty + 1, 1, 16); cairo_fill(cr); }
	} else if (icon_mode) item_name(cr, shown_name(e), nm.x, nm.y, nm.w, 1, e->sel);
	else if (view_mode == V_DETAILS || view_mode == V_SMALL || view_mode == V_LIST) item_name(cr, shown_name(e), nm.x + 2, nm.y + 2, nm.w, 0, e->sel);
	else item_name(cr, shown_name(e), nm.x, nm.y, nm.w, 0, e->sel);
	if (view_mode == V_TILES) {
		if (printers) { struct prninfo *pi = prn_of(e->orig ? e->orig : ""); char jb[16]; snprintf(jb, sizeof jb, "%d", pi ? pi->jobs : 0); ui_text(cr, ui_font, jb, r.x + 56, r.y + 22, r.w - 62, 0, 0.35, 0.35, 0.35, 1, false); ui_text(cr, ui_font, e->type, r.x + 56, r.y + 38, r.w - 62, 0, 0.35, 0.35, 0.35, 1, false); }
		else { ui_text(cr, ui_font, e->type ? e->type : "", r.x + 56, r.y + 22, r.w - 62, 0, 0.35, 0.35, 0.35, 1, false);
		if (!e->dir) { char b[64]; ui_text(cr, ui_font, fmt_size(e->size, b, sizeof b), r.x + 56, r.y + 38, r.w - 62, 0, 0.35, 0.35, 0.35, 1, false); } }
	}
	if (view_mode == V_DETAILS && bn_view_dev()) {           /* a disc's waiting files: Size, Type, Date modified, Location */
		double cx = r.x + col_w[0];
		char buf[PATH_MAX];
		if (col_show[1] && !e->dir) ui_text(cr, ui_font, fmt_size(e->size, buf, sizeof buf), cx + 2, r.y + 2, col_w[1] - 8, 2, 0.25, 0.25, 0.25, 1, false);
		cx += CW(1);
		if (col_show[2]) ui_text(cr, ui_font, e->type ? e->type : "", cx + 6, r.y + 2, col_w[2] - 10, 0, 0.25, 0.25, 0.25, 1, false);
		cx += CW(2);
		struct tm tm; localtime_r(&e->mtime, &tm); strftime(buf, sizeof buf, "%x %H:%M", &tm);
		if (col_show[3]) ui_text(cr, ui_font, buf, cx + 6, r.y + 2, col_w[3] - 10, 0, 0.25, 0.25, 0.25, 1, false);
		cx += CW(3);
		if (col_show[4]) { bn_location(e->path, buf, sizeof buf); ui_text(cr, ui_font, buf, cx + 6, r.y + 2, fmax(col_w[4], LIST_R - cx) - 10, 0, 0.25, 0.25, 0.25, 1, false); }
		return;
	}
	if (view_mode == V_DETAILS) {
		double cx = r.x + col_w[0];
		char buf[64];
		struct tm tm; localtime_r(&e->mtime, &tm);
		strftime(buf, sizeof buf, "%x %H:%M", &tm);
		if (printers) { struct prninfo *pi = prn_of(e->orig ? e->orig : ""); snprintf(buf, sizeof buf, "%d", pi ? pi->jobs : 0); }
		if (in_trash()) { struct tm td; localtime_r(&e->deleted, &td); strftime(buf, sizeof buf, "%x %H:%M", &td); if (col_show[1]) ui_text(cr, ui_font, e->orig ? e->orig : "", cx + 6, r.y + 2, col_w[1] - 10, 0, 0.25, 0.25, 0.25, 1, false); }
		if (pic_folder) { time_t tk = entry_taken(e); localtime_r(&tk, &tm); strftime(buf, sizeof buf, "%x %H:%M", &tm); }
		if (col_show[1] && !in_trash()) ui_text(cr, ui_font, buf, cx + 6, r.y + 2, col_w[1] - 10, 0, 0.25, 0.25, 0.25, 1, false);
		cx += CW(1);
		if (col_show[2] && in_trash()) ui_text(cr, ui_font, buf, cx + 6, r.y + 2, col_w[2] - 10, 0, 0.25, 0.25, 0.25, 1, false);
		if (col_show[2] && !pic_folder && !in_trash()) ui_text(cr, ui_font, e->type ? e->type : "", cx + 6, r.y + 2, col_w[2] - 10, 0, 0.25, 0.25, 0.25, 1, false);
		cx += CW(2);
		if (printers) { struct prninfo *pi = prn_of(e->orig ? e->orig : "");     /* Comments, Location */
			if (pi && col_show[3]) ui_text(cr, ui_font, pi->comment, cx + 6, r.y + 2, col_w[3] - 10, 0, 0.25, 0.25, 0.25, 1, false);
			if (pi && col_show[4]) ui_text(cr, ui_font, pi->location, cx + CW(3) + 6, r.y + 2, col_w[4] - 10, 0, 0.25, 0.25, 0.25, 1, false);
			if (pi && col_show[5]) ui_text(cr, ui_font, pi->model, cx + CW(3) + CW(4) + 6, r.y + 2, fmax(col_w[5], LIST_R - (cx + CW(3) + CW(4))) - 10, 0, 0.25, 0.25, 0.25, 1, false);
		} else
		if (col_show[3] && !e->dir) ui_text(cr, ui_font, fmt_size(e->size, buf, sizeof buf), cx + 2, r.y + 2, col_w[3] - 8, 2, 0.25, 0.25, 0.25, 1, false);
		cx += CW(3);
		if (col_show[4] && in_trash()) ui_text(cr, ui_font, e->type ? e->type : "", cx + 6, r.y + 2, col_w[4] - 10, 0, 0.25, 0.25, 0.25, 1, false);
	}
}

