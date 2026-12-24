/* The Command Prompt's Properties (370x436, the Options, Font, Layout and Colors tabs) and Find (354x101), as the VM draws
 * them; included by console.c. OK saves the settings (~/.config/wayhorn/cmd: every new window uses them, as Vista's
 * "Save properties for future windows") and applies them to this window. Command History's Buffer Size and Discard Old
 * Duplicates become the shell's own history settings in new windows; Number of Buffers, Insert Mode and the window
 * position have nothing to act on here and are shown as Vista shows them, unchangeable. */

/* the dark mode (Personalization): the dialogs' pale colours become dark ones of the same tint. Only here: console.c's col()
 * also paints the terminal, whose colours are the console's own. The 16 colours and the samples use (col)(), unmapped. */
static void dcol(cairo_t *cr, uint32_t rgb) {
	double r = ((rgb >> 16) & 255) / 255.0, g = ((rgb >> 8) & 255) / 255.0, b = (rgb & 255) / 255.0;
	if (ui_dark()) { double l = 0.2126 * r + 0.7152 * g + 0.0722 * b, mx = fmax(r, fmax(g, b)), mn = fmin(r, fmin(g, b)); if (l > 0.6 && mx - mn < 0.25) ui_dark_bg_rgb(&r, &g, &b); }
	cairo_set_source_rgb(cr, r, g, b);
}
#define col(cr, c) dcol(cr, c)
enum { K_PROPS = 1, K_FIND };
static struct { struct wl_surface *surf; struct xdg_surface *xs; struct xdg_toplevel *top; int w, h, kind; bool configured, dirty; } D;
static struct wl_surface *kb_surf;
static double dx = -1, dy = -1; static bool dbtn;
static struct conf E;                         /* the settings being edited */
static int tab, color_target;                 /* the tab; Screen Text / Screen Background / Popup Text / Popup Background */
struct fld { char s[64]; size_t c; struct rect r; };
static struct fld F[8]; static int ffocus = -1;
static char find_text[256]; static bool find_case, find_down = true;

static void dialog_close(void) { if (!D.surf) return; xdg_toplevel_destroy(D.top); xdg_surface_destroy(D.xs); wl_surface_destroy(D.surf); memset(&D, 0, sizeof D); G.dirty = true; }
static void d_top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) { (void)d; (void)t; (void)w; (void)h; (void)s; }
static void d_top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; dialog_close(); }
static const struct xdg_toplevel_listener d_top_l = { .configure = d_top_configure, .close = d_top_close };
static void paint_dialog(void);
static void d_xs_configure(void *d, struct xdg_surface *xs, uint32_t s) { (void)d; xdg_surface_ack_configure(xs, s); D.configured = true; paint_dialog(); }
static const struct xdg_surface_listener d_xs_l = { d_xs_configure };
static void dialog_open(int kind, int w, int h, const char *title) {
	dialog_close();
	D.kind = kind; D.w = w; D.h = h;
	D.surf = wl_compositor_create_surface(G.comp); D.xs = xdg_wm_base_get_xdg_surface(G.wm, D.surf); xdg_surface_add_listener(D.xs, &d_xs_l, NULL);
	D.top = xdg_surface_get_toplevel(D.xs); xdg_toplevel_add_listener(D.top, &d_top_l, NULL);
	xdg_toplevel_set_parent(D.top, G.top); xdg_toplevel_set_title(D.top, title); xdg_toplevel_set_app_id(D.top, "wayhorn-cmd");
	xdg_toplevel_set_min_size(D.top, w, h); xdg_toplevel_set_max_size(D.top, w, h);
	wl_surface_commit(D.surf); dx = dy = -1;
}

/* ---------- controls ---------- */

static void text(cairo_t *cr, const char *t, double x, double y, double w, double g) { ui_text_mn(cr, ui_font, t, x, y, w, 0, g, g, g, 1, false); }
static void fld_set(int i, const char *s) { snprintf(F[i].s, sizeof F[i].s, "%s", s); F[i].c = strlen(F[i].s); }
static void fld_int(int i, int v) { char b[16]; snprintf(b, sizeof b, "%d", v); fld_set(i, b); }
static void fld_draw(cairo_t *cr, int i, struct rect r, bool en) {
	F[i].r = r; bool focus = en && ffocus == i;
	col(cr, en ? 0xffffff : 0xf4f4f4); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr);
	cairo_set_line_width(cr, 1); col(cr, focus ? 0x3d7bad : 0xabadb3); cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1); cairo_stroke(cr);
	double g = en ? 0 : 0.55; ui_text(cr, ui_font, F[i].s, r.x + 4, r.y + 2, r.w - 8, 0, g, g, g, 1, false);
	if (focus) { char t[64]; snprintf(t, sizeof t, "%.*s", (int)F[i].c, F[i].s); col(cr, 0); cairo_rectangle(cr, r.x + 4 + ui_text_width(ui_font, t), r.y + 3, 1, r.h - 6); cairo_fill(cr); }
}
static void px1(cairo_t *cr, double x, double y, double w, uint32_t c) { col(cr, c); cairo_rectangle(cr, x, y, w, 1); cairo_fill(cr); }
static void spin_draw(cairo_t *cr, int i, double x, double y, double w, bool en) {   /* an edit box with Vista's up-down buttons inside, as measured */
	fld_draw(cr, i, (struct rect){ x, y, w, 20 }, en);
	static const uint32_t up_in[7] = { 0xfcfcfc, 0xf2f2f2, 0xefefef, 0xeeeeee, 0xe8e8e8, 0xd1d1d1, 0xf3f3f3 }, up_ed[7] = { 0xfcfcfc, 0xfcfcfc, 0xfbfbfb, 0xfbfbfb, 0xf9f9f9, 0xf3f3f3, 0xf3f3f3 };
	static const uint32_t dn_in[6] = { 0xfcfcfc, 0xf1f1f1, 0xefefef, 0xeeeeee, 0xe8e8e8, 0xf3f3f3 }, dn_ed[6] = { 0xfcfcfc, 0xfbfbfb, 0xfbfbfb, 0xfbfbfb, 0xf9f9f9, 0xf3f3f3 };
	double bx = x + w - 17;                         /* the buttons' left border; the right one is at bx + 14, then 1 px of the box */
	int hov = en && inr((struct rect){ bx, y, 15, 20 }, dx, dy) ? (dy < y + 10 ? 1 : 2) : 0;
	col(cr, 0xabadb3); cairo_rectangle(cr, bx, y + 2, 1, 16); cairo_rectangle(cr, bx + 14, y + 2, 1, 16); cairo_fill(cr);
	for (int r = 0; r < 7; r++) { px1(cr, bx + 1, y + 2 + r, 13, up_ed[r]); px1(cr, bx + 2, y + 2 + r, 11, hov == 1 ? (up_in[r] & 0xfefefe) - 0x0a0400 : up_in[r]); }
	px1(cr, bx + 1, y + 9, 13, 0xabadb3); px1(cr, bx + 1, y + 10, 13, 0xabadb3);
	for (int r = 0; r < 6; r++) { px1(cr, bx + 1, y + 11 + r, 13, dn_ed[r]); px1(cr, bx + 2, y + 11 + r, 11, hov == 2 ? (dn_in[r] & 0xfefefe) - 0x0a0400 : dn_in[r]); }
	px1(cr, bx + 1, y + 17, 13, 0xabadb3);
	uint32_t a1 = en ? 0x4d5678 : 0xb4b8c4, a2 = en ? 0x5f6ea5 : 0xbcc2d4, a3 = en ? 0x7085d1 : 0xc4cce4;   /* the arrows, darker at the tip */
	double cx = bx + 7;
	px1(cr, cx, y + 4, 1, a1); px1(cr, cx - 1, y + 5, 3, a2); px1(cr, cx - 2, y + 6, 5, a3);
	px1(cr, cx - 2, y + 12, 5, a3); px1(cr, cx - 1, y + 13, 3, a2); px1(cr, cx, y + 14, 1, a1);
}
static int spin_hit(int i) { struct rect r = F[i].r; if (inr((struct rect){ r.x + r.w - 17, r.y, 16, 10 }, dx, dy)) return 1; if (inr((struct rect){ r.x + r.w - 17, r.y + 10, 16, 10 }, dx, dy)) return -1; return 0; }
static struct rect btn_r[4]; static int n_btn;
static void button(cairo_t *cr, int i, struct rect r, const char *t, bool en, bool def) {
	btn_r[i] = r; if (i >= n_btn) n_btn = i + 1;
	bool hot = en && inr(r, dx, dy); ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(en, hot, hot && dbtn, def));
	double g = en ? 0 : 0.55; ui_text_mn(cr, ui_font, t, r.x, r.y + 3, r.w, 1, g, g, g, 1, false);
}
static void check(cairo_t *cr, double x, double y, bool on, const char *t, bool en) { ui_checkbox(cr, x, y, on, en, en && inr((struct rect){ x - 2, y - 2, 140, 17 }, dx, dy), false); text(cr, t, x + 17, y - 2, 200, en ? 0 : 0.55); }
static void radio(cairo_t *cr, double x, double y, bool on, const char *t) { ui_radio(cr, x, y, on, true, inr((struct rect){ x - 2, y - 2, 140, 17 }, dx, dy), false); text(cr, t, x + 17, y - 2, 200, 0); }
static bool hit(double x, double y, double w) { return inr((struct rect){ x - 2, y - 2, w, 17 }, dx, dy); }
static void group(cairo_t *cr, double x, double y, double w, double h, const char *t) {
	col(cr, 0xffffff); cairo_rectangle(cr, x, y + 7, w, h - 7); cairo_fill(cr);
	if (!ui_vstyle_control(cr, "controls/groupbox", 0, x, y + 7, w, h - 7)) {   /* an imported visual style's frame, else Vista's */
	col(cr, 0xd5dfe5);                              /* Vista's group box: 1 px lines, the corners cut by one diagonal pixel */
	cairo_rectangle(cr, x + 2, y + 7, w - 4, 1); cairo_rectangle(cr, x + 2, y + h - 1, w - 4, 1);
	cairo_rectangle(cr, x, y + 9, 1, h - 11); cairo_rectangle(cr, x + w - 1, y + 9, 1, h - 11);
	cairo_rectangle(cr, x + 1, y + 8, 1, 1); cairo_rectangle(cr, x + w - 2, y + 8, 1, 1); cairo_rectangle(cr, x + 1, y + h - 2, 1, 1); cairo_rectangle(cr, x + w - 2, y + h - 2, 1, 1);
	cairo_fill(cr);
	col(cr, 0xfcfcfc); cairo_rectangle(cr, x + w - 1, y + h - 2, 1, 1); cairo_rectangle(cr, x + w - 2, y + h - 1, 1, 1); cairo_fill(cr);
	}
	if (t) { double tw = ui_text_width(ui_font, t) + 4; col(cr, 0xffffff); cairo_rectangle(cr, x + 6, y + 1, tw, 13); cairo_fill(cr); text(cr, t, x + 9, y - 2, tw + 10, 0); }
}
struct lst { struct rect r; int n, sel, top, rowh; const char **items; };
static void lst_draw(cairo_t *cr, struct lst *l, bool tt_icon) {
	struct rect r = l->r; col(cr, 0xffffff); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr);
	cairo_set_line_width(cr, 1); col(cr, 0x828790); cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1); cairo_stroke(cr);
	int vis = (int)((r.h - 2) / l->rowh); bool sb = l->n > vis; if (l->top > l->n - vis) l->top = l->n - vis; if (l->top < 0) l->top = 0;
	double w = r.w - 2 - (sb ? SB_W : 0);
	static cairo_surface_t *tti; if (tt_icon && !tti) { char p[700]; snprintf(p, sizeof p, "%s/notepad/fonttype_tt.png", ui_assets_dir()); tti = cairo_image_surface_create_from_png(p); }
	cairo_save(cr); cairo_rectangle(cr, r.x + 1, r.y + 1, w, r.h - 2); cairo_clip(cr);
	for (int k = 0; k <= vis && l->top + k < l->n; k++) {
		int i = l->top + k; double y = r.y + 2 + k * l->rowh, tx = r.x + 3;   /* Vista: the rows 2 px in, the highlight 1 px short of the scroll bar */
		bool sel = i == l->sel; if (sel) { col(cr, 0x3399ff); cairo_rectangle(cr, r.x + 2, y, w - 2, l->rowh); cairo_fill(cr); }
		if (tt_icon && i == 0) { if (tti && cairo_surface_status(tti) == CAIRO_STATUS_SUCCESS) { cairo_set_source_surface(cr, tti, r.x + 2, y); cairo_paint(cr); } tx += 19; }
		ui_text(cr, ui_font, l->items[i], tx, y + (l->rowh - 15) / 2.0, w - 6, 0, sel, sel, sel, 1, false);
	}
	cairo_restore(cr);
	if (sb) { double track = r.h - 2 - 2 * SB_W, th = fmax(17, track * vis / l->n), ty = (track - th) * l->top / fmax(1, l->n - vis); ui_scrollbar_v(cr, r.x + r.w - 1 - SB_W, r.y + 1, r.h - 2, ty, th, false); }
}
static int lst_click(struct lst *l) {
	struct rect r = l->r; if (!inr(r, dx, dy)) return -1; int vis = (int)((r.h - 2) / l->rowh);
	if (l->n > vis && dx >= r.x + r.w - 1 - SB_W) { if (dy < r.y + SB_W) l->top--; else if (dy >= r.y + r.h - SB_W) l->top++; else l->top += dy < r.y + r.h / 2 ? -vis : vis; if (l->top > l->n - vis) l->top = l->n - vis; if (l->top < 0) l->top = 0; return -1; }
	int i = l->top + (int)((dy - r.y - 2) / l->rowh); if (i < 0 || i >= l->n) return -1; l->sel = i; return i;
}

/* ---------- Properties ---------- */

static const char *raster_sizes[10] = { "4 x  6", "6 x  8", "8 x  8", "16 x  8", "5 x 12", "7 x 12", "8 x 12", "16 x 12", "12 x 16", "10 x 18" };   /* as Vista writes them */
static const int raster_wh[10][2] = { { 4, 6 }, { 6, 8 }, { 8, 8 }, { 16, 8 }, { 5, 12 }, { 7, 12 }, { 8, 12 }, { 16, 12 }, { 12, 16 }, { 10, 18 } };
static const char *tt_sizes[14] = { "5", "6", "7", "8", "10", "12", "14", "16", "18", "20", "24", "28", "36", "72" };
static const char *font_names[2] = { "Lucida Console", "Raster Fonts" };
static struct lst L_size, L_font;
static void props_lists(void) {
	bool r = !strcmp(E.font, "raster");
	L_font = (struct lst){ { 18, 219, 164, 56 }, 2, r ? 1 : 0, 0, 13, font_names };
	if (r) { L_size = (struct lst){ { 187, 57, 75, 121 }, 10, 6, 0, 13, raster_sizes }; for (int i = 0; i < 10; i++) if (raster_wh[i][0] == E.rw && raster_wh[i][1] == E.rh) L_size.sel = i; }
	else { L_size = (struct lst){ { 187, 57, 75, 121 }, 14, 6, 0, 13, tt_sizes }; for (int i = 0; i < 14; i++) if (atoi(tt_sizes[i]) == E.tt_size) L_size.sel = i; }
	if (L_size.sel > 6) L_size.top = L_size.sel - 6;
}
static void props_fields(void) {                /* the boxes of the tab shown */
	ffocus = -1;
	if (tab == 0) { fld_int(0, E.hist_size); fld_int(1, E.hist_bufs); }
	else if (tab == 2) { fld_int(0, E.buf_w); fld_int(1, E.buf_h); fld_int(2, E.win_w); fld_int(3, E.win_h); fld_int(4, 184); fld_int(5, 184); }
	else if (tab == 3) { int ci = color_target == 0 ? E.scr_text : color_target == 1 ? E.scr_bg : color_target == 2 ? E.pop_text : E.pop_bg; fld_int(0, (E.pal[ci] >> 16) & 255); fld_int(1, (E.pal[ci] >> 8) & 255); fld_int(2, E.pal[ci] & 255); }
}
static void props_take(void) {                  /* what the boxes say, into E */
	if (tab == 0) { E.hist_size = atoi(F[0].s); if (E.hist_size < 1) E.hist_size = 1; if (E.hist_size > 999) E.hist_size = 999; }
	else if (tab == 2) {
		E.buf_w = atoi(F[0].s); E.buf_h = atoi(F[1].s); E.win_w = atoi(F[2].s); E.win_h = atoi(F[3].s);
		E.win_w = E.win_w < 14 ? 14 : E.win_w > 500 ? 500 : E.win_w; E.win_h = E.win_h < 3 ? 3 : E.win_h > 200 ? 200 : E.win_h;
		E.buf_h = E.buf_h < E.win_h ? E.win_h : E.buf_h > 9999 ? 9999 : E.buf_h; E.buf_w = E.buf_w < E.win_w ? E.win_w : E.buf_w;
	} else if (tab == 3) {
		int ci = color_target == 0 ? E.scr_text : color_target == 1 ? E.scr_bg : color_target == 2 ? E.pop_text : E.pop_bg;
		int r = atoi(F[0].s) & 255, g = atoi(F[1].s) & 255, b = atoi(F[2].s) & 255; if (atoi(F[0].s) > 255) r = 255; if (atoi(F[1].s) > 255) g = 255; if (atoi(F[2].s) > 255) b = 255;
		E.pal[ci] = (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
	}
}
static void props_open(void) {
	E = C; tab = 0; color_target = 1; props_lists(); props_fields();
	dialog_open(K_PROPS, 370, 436, "\"C:\\Windows\\system32\\cmd.exe\" Properties");
}
static void sunken(cairo_t *cr, double x, double y, double w, double h) {   /* Vista's sunken frame of the previews: x..x+w-1 */
	col(cr, 0xa0a0a0); cairo_rectangle(cr, x, y, w, 1); cairo_rectangle(cr, x, y, 1, h); cairo_fill(cr);
	col(cr, 0x696969); cairo_rectangle(cr, x + 1, y + 1, w - 2, 1); cairo_rectangle(cr, x + 1, y + 1, 1, h - 2); cairo_fill(cr);
	col(cr, 0xe3e3e3); cairo_rectangle(cr, x + w - 1, y + 1, 1, h - 1); cairo_rectangle(cr, x + 1, y + h - 1, w - 1, 1); cairo_fill(cr);
}
/* "C:\WINDOWS> dir" as Vista shows it: in a sunken frame, in the font chosen (the raster glyphs themselves, or the TrueType font) */
static void sample(cairo_t *cr, double x, double y, double w, double h, uint32_t fg, uint32_t bg) {
	static const char *lines[4] = { "C:\\WINDOWS> dir", "SYSTEM       <DIR>      10-01-99   5:00a", "SYSTEM32     <DIR>      10-01-99   5:00a", "README   TXT     26926  10-01-99   5:00a" };
	sunken(cr, x, y, w, h);
	(col)(cr, bg); cairo_rectangle(cr, x + 2, y + 2, w - 3, h - 3); cairo_fill(cr);
	cairo_save(cr); cairo_rectangle(cr, x + 2, y + 2, w - 3, h - 3); cairo_clip(cr); (col)(cr, fg);
	bool r = !strcmp(E.font, "raster");
	static cairo_surface_t *at; static int aw, ah;
	if (r && (!at || aw != E.rw || ah != E.rh)) { if (at) cairo_surface_destroy(at); at = fon_atlas(E.rw, E.rh, NULL, false); aw = E.rw; ah = E.rh; }
	if (r && at) {
		for (int k = 0; k < 4; k++) for (int c = 0; lines[k][c]; c++) {
			unsigned char ch = (unsigned char)lines[k][c]; if (ch == ' ') continue;
			double gx = x + 4 + c * E.rw, gy = y + 4 + k * E.rh;
			cairo_save(cr); cairo_rectangle(cr, gx, gy, E.rw, E.rh); cairo_clip(cr); cairo_mask_surface(cr, at, gx - ch * E.rw, gy); cairo_restore(cr);
		}
	} else {
		PangoLayout *l = pango_cairo_create_layout(cr); PangoFontDescription *fd = pango_font_description_from_string("Lucida Console");
		pango_font_description_set_absolute_size(fd, (E.tt_size > 4 ? E.tt_size : 12) * PANGO_SCALE);
		pango_layout_set_font_description(l, fd);
		char t[256]; snprintf(t, sizeof t, "%s\n%s\n%s\n%s", lines[0], lines[1], lines[2], lines[3]); pango_layout_set_text(l, t, -1);
		cairo_move_to(cr, x + 4, y + 2); pango_cairo_show_layout(cr, l);
		g_object_unref(l); pango_font_description_free(fd);
	}
	cairo_restore(cr);
}
static void window_preview(cairo_t *cr) {        /* the screen, black in a sunken frame, and the window on it (Vista's, measured) */
	col(cr, 0xa0a0a0); cairo_rectangle(cr, 18, 57, 163, 1); cairo_rectangle(cr, 18, 57, 1, 64); cairo_fill(cr);
	col(cr, 0x696969); cairo_rectangle(cr, 19, 58, 161, 1); cairo_rectangle(cr, 19, 58, 1, 62); cairo_fill(cr);
	col(cr, 0xe3e3e3); cairo_rectangle(cr, 180, 58, 1, 63); cairo_rectangle(cr, 19, 120, 162, 1); cairo_fill(cr);
	col(cr, 0x000000); cairo_rectangle(cr, 20, 59, 160, 61); cairo_fill(cr);
	int cw = strcmp(E.font, "raster") ? (int)lround(E.tt_size * 0.6) : E.rw, ch = strcmp(E.font, "raster") ? E.tt_size : E.rh;
	int iw = (int)lround(E.win_w * cw / 26.7), ih = (int)lround(E.win_h * ch / 37.5);   /* 80 x 25 of 8 x 12: 24 x 8, as Vista draws it */
	if (iw < 2) iw = 2; if (ih < 2) ih = 2; if (iw > 140) iw = 140; if (ih > 44) ih = 44;
	double x = 29, y = 68, w = iw + 7, h = ih + 7;  /* frame: dark, light, then the dark border with the title rows */
	col(cr, 0x646464); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
	col(cr, 0xb4b4b4); cairo_rectangle(cr, x + 1, y + 1, w - 2, h - 2); cairo_fill(cr);
	col(cr, 0x646464); cairo_rectangle(cr, x + 2, y + 2, w - 4, h - 4); cairo_fill(cr);
	col(cr, 0x000000); cairo_rectangle(cr, x + 3, y + 4, iw, ih); cairo_fill(cr);
	col(cr, 0xc8c8c8); cairo_rectangle(cr, x + 3 + iw, y + 4, 1, ih); cairo_fill(cr);   /* the scroll bar */
}
static const int tab_l[4] = { 8, 62, 104, 154 }, tab_r[4] = { 61, 103, 153, 198 };   /* Vista's tabs, measured */
static void paint_props(cairo_t *cr) {
	static const char *tn[4] = { "Options", "Font", "Layout", "Colors" };
	col(cr, 0xffffff); cairo_rectangle(cr, 6, 27, 356, 372); cairo_fill(cr);           /* the page: border 6..361 x 27..398 */
	cairo_set_line_width(cr, 1); col(cr, 0x898c95); cairo_rectangle(cr, 6.5, 27.5, 355, 371); cairo_stroke(cr);
	col(cr, 0xffffff); cairo_rectangle(cr, 362, 27, 2, 373); cairo_rectangle(cr, 6, 399, 358, 1); cairo_fill(cr);   /* and its white shadow */
	static const uint32_t grad[17] = { 0xfcfcfc, 0xf2f2f2, 0xf2f2f2, 0xf1f1f1, 0xf0f0f0, 0xefefef, 0xededed, 0xececec, 0xebebeb,
		0xdddddd, 0xdbdbdb, 0xdadada, 0xd8d8d8, 0xd4d4d4, 0xd2d2d2, 0xd1d1d1, 0xcfcfcf };
	for (int pass = 0; pass < 2; pass++)            /* the others first, the chosen one over them */
	for (int i = 0; i < 4; i++) {
		bool on = i == tab; if (on != (pass == 1)) continue;
		int l = tab_l[i] - (on ? 2 : 0), r = tab_r[i] + (on ? (i == 3 ? 4 : 2) : 0), y = on ? 7 : 9;
		bool hot = !on && inr((struct rect){ l, y, r - l + 1, 27 - y }, dx, dy);
		if (on) { col(cr, 0xffffff); cairo_rectangle(cr, l, y, r - l + 1, 28 - y); cairo_fill(cr); }
		else for (int k = 0; k < 17; k++) px1(cr, l + 1, y + 1 + k, r - l - 1, hot ? 0xe3f0fb - (grad[0] - grad[k]) / 0x010101 * 0x010100 : grad[k]);
		col(cr, 0x898c95); cairo_rectangle(cr, l, y, 1, 27 - y + (on ? 0 : 1)); cairo_rectangle(cr, r, y, 1, 27 - y + (on ? 0 : 1)); cairo_rectangle(cr, l + 1, y, r - l - 1, 1); cairo_fill(cr);
		if (on) px1(cr, l + 1, 27, r - l - 1, 0xffffff);
		int tw = ui_text_width(ui_font, tn[i]);
		ui_text(cr, ui_font, tn[i], l + (r - l + 1 - tw) / 2.0, y + 1, tw + 4, 0, 0, 0, 0, 1, false);
	}
	if (tab == 0) {
		group(cr, 25, 46, 180, 72, "Cursor Size");
		static const char *cs[3] = { "&Small", "&Medium", "&Large" };
		static const int ry[3] = { 67, 84, 100 };
		for (int i = 0; i < 3; i++) radio(cr, 31, ry[i], E.cursor == i, cs[i]);
		group(cr, 25, 121, 180, 96, "Command History");
		text(cr, "&Buffer Size:", 31, 142, 110, 0); spin_draw(cr, 0, 148, 141, 47, true);
		text(cr, "&Number of Buffers:", 31, 167, 110, 0); spin_draw(cr, 1, 148, 166, 47, false);
		check(cr, 31, 194, E.discard_dups, "&Discard Old Duplicates", true);
		group(cr, 222, 121, 129, 96, "Edit Options");
		check(cr, 229, 145, E.quickedit, "&QuickEdit Mode", true);
		check(cr, 229, 168, E.insert, "&Insert Mode", false);
	} else if (tab == 1) {
		text(cr, "Window Preview", 18, 34, 140, 0); window_preview(cr);
		text(cr, "Si&ze", 187, 34, 60, 0); lst_draw(cr, &L_size, false);
		text(cr, "&Font", 18, 195, 60, 0); check(cr, 100, 199, false, "&Bold fonts", false);
		lst_draw(cr, &L_font, true);
		bool r = !strcmp(E.font, "raster"); char t[64];
		snprintf(t, sizeof t, "Selected Font : %s", r ? "Terminal" : "Lucida Console");
		group(cr, 18, 303, 327, 75, t);
		int cw = r ? E.rw : (int)lround(E.tt_size * 0.6), ch = r ? E.rh : E.tt_size;
		sample(cr, 28, 320, 176, 48, 0xc0c0c0, 0x000000);
		text(cr, "Each character is:", 210, 318, 130, 0);
		snprintf(t, sizeof t, "%d screen pixels wide", cw); text(cr, t, 223, 334, 130, 0);
		snprintf(t, sizeof t, "%d screen pixels high", ch); text(cr, t, 223, 350, 130, 0);
	} else if (tab == 2) {
		text(cr, "Window Preview", 18, 34, 140, 0); window_preview(cr);
		group(cr, 187, 46, 165, 68, "Screen Buffer Size");
		text(cr, "&Width:", 193, 68, 60, 0); spin_draw(cr, 0, 289, 66, 54, true);
		text(cr, "&Height:", 193, 90, 60, 0); spin_draw(cr, 1, 289, 89, 54, true);
		group(cr, 187, 117, 165, 68, "Window Size");
		text(cr, "W&idth:", 193, 139, 60, 0); spin_draw(cr, 2, 289, 138, 54, true);
		text(cr, "H&eight:", 193, 162, 60, 0); spin_draw(cr, 3, 289, 161, 54, true);
		group(cr, 187, 189, 165, 93, "Window Position");
		text(cr, "&Left:", 193, 208, 60, 0.55); spin_draw(cr, 4, 289, 209, 54, false);
		text(cr, "&Top:", 193, 231, 60, 0.55); spin_draw(cr, 5, 289, 232, 54, false);
		check(cr, 193, 261, true, "Let system &position window", false);
	} else {
		static const char *ct[4] = { "Screen &Text", "Screen &Background", "&Popup Text", "Pop&up Background" };
		static const int ry[4] = { 48, 68, 87, 107 };
		for (int i = 0; i < 4; i++) radio(cr, 25, ry[i], color_target == i, ct[i]);
		group(cr, 190, 44, 141, 90, "Selected Color Values");
		text(cr, "&Red:", 196, 64, 50, 0); spin_draw(cr, 0, 261, 63, 45, true);
		text(cr, "&Green:", 196, 87, 50, 0); spin_draw(cr, 1, 261, 86, 45, true);
		text(cr, "B&lue:", 196, 110, 50, 0); spin_draw(cr, 2, 261, 109, 45, true);
		int cur = color_target == 0 ? E.scr_text : color_target == 1 ? E.scr_bg : color_target == 2 ? E.pop_text : E.pop_bg;
		for (int i = 0; i < 16; i++) {                 /* the 16 colours in sunken wells, 19.5 px apart; the others with a white ring inside */
			double x = 25 + ceil(i * 19.5);
			sunken(cr, x, 167, 19, 20);
			if (i == cur) { (col)(cr, E.pal[i]); cairo_rectangle(cr, x + 2, 169, 16, 17); cairo_fill(cr); }
			else { col(cr, 0xffffff); cairo_rectangle(cr, x + 2, 169, 16, 17); cairo_fill(cr); (col)(cr, E.pal[i]); cairo_rectangle(cr, x + 3, 170, 14, 15); cairo_fill(cr); }
		}
		group(cr, 25, 221, 320, 75, "Selected Screen Colors"); sample(cr, 33, 239, 305, 49, E.pal[E.scr_text], E.pal[E.scr_bg]);
		group(cr, 25, 303, 320, 75, "Selected Popup Colors"); sample(cr, 33, 321, 305, 49, E.pal[E.pop_text], E.pal[E.pop_bg]);
	}
	button(cr, 0, (struct rect){ 208, 406, 75, 23 }, "OK", true, true);
	button(cr, 1, (struct rect){ 289, 406, 75, 23 }, "Cancel", true, false);
}
static void apply_conf(void);
static void props_click(void) {
	for (int i = 0; i < 4; i++) if (inr((struct rect){ tab_l[i], 7, tab_r[i] - tab_l[i] + 1, 21 }, dx, dy)) { props_take(); tab = i; props_lists(); props_fields(); return; }
	if (inr(btn_r[0], dx, dy)) { props_take(); C = E; conf_save(); dialog_close(); apply_conf(); return; }
	if (inr(btn_r[1], dx, dy)) { dialog_close(); return; }
	int nf = tab == 0 ? 1 : tab == 2 ? 4 : tab == 3 ? 3 : 0;
	for (int i = 0; i < nf; i++) {
		int s = spin_hit(i);
		if (s) { props_take(); int v = atoi(F[i].s) + s; if (tab == 3) v = v < 0 ? 0 : v > 255 ? 255 : v; else if (v < 1) v = 1; fld_int(i, v); props_take(); return; }
		if (inr(F[i].r, dx, dy)) { ffocus = i; return; }
	}
	ffocus = -1;
	if (tab == 0) {
		static const int ry[3] = { 67, 84, 100 };
		for (int i = 0; i < 3; i++) if (hit(31, ry[i], 80)) E.cursor = i;
		if (hit(31, 194, 150)) E.discard_dups = !E.discard_dups;
		if (hit(229, 145, 110)) E.quickedit = !E.quickedit;
	} else if (tab == 1) {
		int k;
		if ((k = lst_click(&L_font)) >= 0) { snprintf(E.font, sizeof E.font, "%s", k == 1 ? "raster" : "Lucida Console"); props_lists(); }
		else if ((k = lst_click(&L_size)) >= 0) { if (!strcmp(E.font, "raster")) { E.rw = raster_wh[k][0]; E.rh = raster_wh[k][1]; } else E.tt_size = atoi(tt_sizes[k]); }
	} else if (tab == 3) {
		static const int ry[4] = { 48, 68, 87, 107 };
		for (int i = 0; i < 4; i++) if (hit(25, ry[i], 130)) { props_take(); color_target = i; props_fields(); return; }
		for (int i = 0; i < 16; i++) if (inr((struct rect){ 25 + ceil(i * 19.5), 167, 19, 20 }, dx, dy)) {
			if (color_target == 0) E.scr_text = i; else if (color_target == 1) E.scr_bg = i; else if (color_target == 2) E.pop_text = i; else E.pop_bg = i;
			props_fields(); return;
		}
	}
}

/* ---------- Find (the common Find box, as Notepad's) ---------- */

static void find_open(void) { snprintf(F[0].s, sizeof F[0].s, "%s", find_text); F[0].c = strlen(F[0].s); ffocus = 0; dialog_open(K_FIND, 354, 101, "Find"); }
static void paint_find(cairo_t *cr) {
	text(cr, "Fi&nd what:", 6, 11, 70, 0); fld_draw(cr, 0, (struct rect){ 71, 11, 192, 20 }, true);   /* Notepad's Find, as measured in the VM */
	bool en = F[0].s[0] != 0;
	button(cr, 0, (struct rect){ 273, 8, 75, 23 }, "&Find Next", en, en);
	button(cr, 1, (struct rect){ 273, 37, 75, 23 }, "Cancel", true, false);
	check(cr, 6, 71, find_case, "Match &case", true);
	col(cr, 0xd5dfe5);              /* the Direction box: Vista's group lines (161..262 x 48..86), corners cut */
	cairo_rectangle(cr, 163, 48, 98, 1); cairo_rectangle(cr, 163, 86, 98, 1); cairo_rectangle(cr, 161, 50, 1, 35); cairo_rectangle(cr, 262, 50, 1, 35);
	cairo_rectangle(cr, 162, 49, 1, 1); cairo_rectangle(cr, 261, 49, 1, 1); cairo_rectangle(cr, 162, 85, 1, 1); cairo_rectangle(cr, 261, 85, 1, 1); cairo_fill(cr);
	ui_set_face(cr); cairo_rectangle(cr, 167, 43, ui_text_width(ui_font, "Direction") + 6, 12); cairo_fill(cr); text(cr, "Direction", 170, 41, 80, 0);
	ui_radio(cr, 167, 65, !find_down, true, hit(167, 65, 36), false); text(cr, "&Up", 182, 62, 30, 0);
	ui_radio(cr, 207, 65, find_down, true, hit(207, 65, 52), false); text(cr, "&Down", 222, 62, 40, 0);
}
static bool line_text(int line, char *out, size_t n) {   /* a line of the view as text, a byte per column (others become '?') */
	if (line < 0 || line >= total_lines()) return false;
	size_t k = 0;
	for (int c = 0; c < cols && k + 1 < n; c++) { VTermScreenCell cell; cell_at(line, c, &cell); uint32_t u = cell.chars[0]; out[k++] = !u ? ' ' : u < 128 ? (char)u : '?'; }
	out[k] = 0; return true;
}
static void find_next(void) {
	snprintf(find_text, sizeof find_text, "%s", F[0].s);
	size_t n = strlen(find_text); if (!n) return;
	int start_l = sel_on ? (sel_l0 < sel_l1 ? sel_l0 : sel_l1) : total_lines() - rows - vofs, start_c = sel_on ? (sel_c0 < sel_c1 ? sel_c0 : sel_c1) + (find_down ? 1 : -1) : 0;
	char t[1024];
	for (int k = 0; k < total_lines(); k++) {
		int l = find_down ? start_l + k : start_l - k; if (l < 0 || l >= total_lines()) break;
		if (!line_text(l, t, sizeof t)) continue;
		int from = k == 0 ? start_c : find_down ? 0 : cols;
		for (int c = find_down ? (from < 0 ? 0 : from) : (from > cols - (int)n ? cols - (int)n : from); find_down ? c <= cols - (int)n : c >= 0; c += find_down ? 1 : -1) {
			if (find_case ? !strncmp(t + c, find_text, n) : !g_ascii_strncasecmp(t + c, find_text, n)) {
				sel_on = true; mode = 2; sel_l0 = sel_l1 = l; sel_c0 = c; sel_c1 = c + (int)n - 1; set_title();
				int first = total_lines() - rows - vofs;
				if (l < first) scroll_view(first - l); else if (l >= first + rows) scroll_view(-(l - first - rows + 1));
				G.dirty = true; return;
			}
		}
	}
}

/* ---------- the two, wired in ---------- */

static void paint_dialog(void) {
	if (!D.surf || !D.configured) return;
	int stride = D.w * 4; size_t size = (size_t)stride * D.h; int fd = memfd_create("wayhorn-cmd-dialog", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) { if (fd >= 0) close(fd); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size); struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, D.w, D.h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; bf->wb = wb; wl_buffer_add_listener(wb, &buf_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, D.w, D.h, stride); cairo_t *cr = cairo_create(cs);
	ui_dark_text(true);
	ui_set_face(cr); cairo_paint(cr); n_btn = 0;                                  /* the dialogs follow the dark mode */
	if (D.kind == K_PROPS) paint_props(cr); else paint_find(cr);
	ui_dark_text(false);
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(D.surf, wb, 0, 0); wl_surface_damage_buffer(D.surf, 0, 0, D.w, D.h); wl_surface_commit(D.surf);
	D.dirty = false;
}
static void dialog_click(void) {
	if (D.kind == K_PROPS) { props_click(); D.dirty = true; return; }
	if (inr(btn_r[0], dx, dy) && F[0].s[0]) { find_next(); return; }
	if (inr(btn_r[1], dx, dy)) { dialog_close(); return; }
	if (hit(6, 71, 90)) find_case = !find_case;
	else if (hit(167, 65, 36)) find_down = false;
	else if (hit(207, 65, 52)) find_down = true;
	else if (inr(F[0].r, dx, dy)) ffocus = 0;
	D.dirty = true;
}
static void dialog_key(xkb_keysym_t sym, const char *u) {
	if (sym == XKB_KEY_Escape) { dialog_close(); return; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		if (D.kind == K_FIND) { if (F[0].s[0]) find_next(); }
		else { props_take(); C = E; conf_save(); dialog_close(); apply_conf(); }
		return;
	}
	if (ffocus < 0) return;
	struct fld *f = &F[ffocus]; size_t n = strlen(f->s);
	if (sym == XKB_KEY_BackSpace) { if (f->c) { memmove(f->s + f->c - 1, f->s + f->c, n - f->c + 1); f->c--; } }
	else if (sym == XKB_KEY_Delete) { if (f->c < n) memmove(f->s + f->c, f->s + f->c + 1, n - f->c); }
	else if (sym == XKB_KEY_Left) { if (f->c) f->c--; }
	else if (sym == XKB_KEY_Right) { if (f->c < n) f->c++; }
	else if (sym == XKB_KEY_Home) f->c = 0;
	else if (sym == XKB_KEY_End) f->c = n;
	else if (u[0] && (unsigned char)u[0] >= 0x20 && u[0] != 0x7f && !u[1] && n + 1 < sizeof f->s) {   /* ASCII: the console's own search is byte-wide too */
		if (D.kind == K_PROPS && !g_ascii_isdigit(u[0])) return;
		memmove(f->s + f->c + 1, f->s + f->c, n - f->c + 1); f->s[f->c++] = u[0];
	}
	if (D.kind == K_PROPS) props_take();
	D.dirty = true;
}
/* the settings, applied to this window: the font (and so the cell size), the window and buffer sizes, the colours */
static void apply_conf(void) {
	font_apply(); colors_apply();
	int nmax = C.buf_h - C.win_h > 0 ? C.buf_h - C.win_h : 1;
	if (nmax != SB_MAX) {                         /* the screen buffer: keep the newest lines that fit */
		struct sbline *nb = calloc((size_t)nmax, sizeof *nb); int keep = sb_n < nmax ? sb_n : nmax;
		for (int i = 0; i < sb_n; i++) { struct sbline *l = sb_at(i); if (i >= sb_n - keep) nb[i - (sb_n - keep)] = *l; else free(l->c); }
		free(sb); sb = nb; sb_n = keep; sb_head = 0; SB_MAX = nmax; if (vofs > sb_n) vofs = sb_n;
	}
	G.w = C.win_w * CW + SB_W; G.h = C.win_h * CH;    /* the window takes the new size (the compositor follows the buffer) */
	term_resize(C.win_w, C.win_h);
	G.dirty = true;
}

#undef col
