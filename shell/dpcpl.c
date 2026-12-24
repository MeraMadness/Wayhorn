/* Default Programs (Control Panel > Programs > Default Programs) and the Open With dialog; included by explorer.c.
   Measured in the VM (2026-12-08): the window is Explorer's 784 x 560 with the content from y 32; Set Default Programs,
   Set Program Associations and Set Associations end in a grey band (G.h - 42) holding OK / Save Cancel / Close.
   On Linux the defaults are the freedesktop ones (GIO: mimeapps.list in ~/.config), so nothing needs a password;
   "Set program access and computer defaults" is not recreated (per-user defaults leave it nothing of its own to do).
   Extensions come from the shared MIME database's globs (/usr/share/mime/globs2), protocols from x-scheme-handler/ types. */

static int dfp_stack[4];

/* ---- the MIME database: extension <-> type ---- */
struct dpext { char ext[40], mime[96]; };
static struct dpext *dfp_ext; static int n_dp_ext; static GHashTable *dfp_mime_ext;   /* mime -> ".ext" (the first glob) */
static int dpext_cmp(const void *a, const void *b) { return strcasecmp(((const struct dpext *)a)->ext, ((const struct dpext *)b)->ext); }
static void dfp_globs(void) {
	if (dfp_mime_ext) return;
	dfp_mime_ext = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL); int cap = 1024; dfp_ext = malloc(cap * sizeof *dfp_ext);
	char path[PATH_MAX]; const char *const *dirs = g_get_system_data_dirs();
	for (int pass = 0; pass < 2; pass++) for (int d = 0; pass ? dirs[d] != NULL : d == 0; d++) {
		snprintf(path, sizeof path, "%s/mime/globs2", pass ? dirs[d] : g_get_user_data_dir());
		FILE *f = fopen(path, "r"); char l[512];
		while (f && fgets(l, sizeof l, f)) {
			if (l[0] == '#') continue; l[strcspn(l, "\n")] = 0;
			char *a = strchr(l, ':'); if (!a) continue; char *b = strchr(a + 1, ':'); if (!b) continue; *b = 0; char *pat = b + 1; char *fl = strchr(pat, ':'); if (fl) *fl = 0;
			const char *mime = a + 1;
			if (strncmp(pat, "*.", 2) || strpbrk(pat + 2, "*?[]") || strlen(pat + 1) >= sizeof dfp_ext->ext) continue;   /* plain "*.ext" only */
			char ext[40]; snprintf(ext, sizeof ext, "%s", pat + 1); for (char *c = ext; *c; c++) *c = g_ascii_tolower(*c);
			if (!g_hash_table_contains(dfp_mime_ext, mime)) g_hash_table_insert(dfp_mime_ext, g_strdup(mime), g_strdup(ext));
			if (g_hash_table_contains(seen, ext)) continue;
			g_hash_table_add(seen, g_strdup(ext));
			if (n_dp_ext == cap) { cap *= 2; dfp_ext = realloc(dfp_ext, cap * sizeof *dfp_ext); }
			snprintf(dfp_ext[n_dp_ext].ext, sizeof dfp_ext->ext, "%s", ext); snprintf(dfp_ext[n_dp_ext].mime, sizeof dfp_ext->mime, "%s", mime); n_dp_ext++;
		}
		if (f) fclose(f);
	}
	g_hash_table_destroy(seen);
	qsort(dfp_ext, n_dp_ext, sizeof *dfp_ext, dpext_cmp);
}
static const char *dfp_app_icon(GAppInfo *ai) {                       /* the desktop file's Icon= (a theme name or a path) */
	static char buf[8][256]; static int k; k = (k + 1) % 8; buf[k][0] = 0;
	if (ai && G_IS_DESKTOP_APP_INFO(ai)) { char *s = g_desktop_app_info_get_string(G_DESKTOP_APP_INFO(ai), "Icon"); if (s) { snprintf(buf[k], sizeof buf[k], "%s", s); g_free(s); } }
	return buf[k];
}
static const char *dfp_app_maker(GAppInfo *ai) {                       /* Vista's publisher line: the desktop file's generic name */
	static char b[128]; b[0] = 0;
	if (ai && G_IS_DESKTOP_APP_INFO(ai)) { const char *g = g_desktop_app_info_get_generic_name(G_DESKTOP_APP_INFO(ai)); if (g) snprintf(b, sizeof b, "%s", g); }
	return b;
}
static void dfp_icon(cairo_t *cr, const char *name, double x, double y, int size) {
	cairo_surface_t *s = ui_icon_or_app(name && *name ? name : "application-x-executable", size); if (!s) return;
	double k = size / (double)cairo_image_surface_get_width(s);
	cairo_save(cr); cairo_translate(cr, x, y); if (k != 1) cairo_scale(cr, k, k); cairo_set_source_surface(cr, s, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD); cairo_paint(cr); cairo_restore(cr);
}
static void dfp_cp_icon(cairo_t *cr, const char *n, double x, double y, int size) {
	cairo_surface_t *s = cd_png(n); if (!s) return; double k = size / (double)cairo_image_surface_get_width(s);
	cairo_save(cr); cairo_translate(cr, x, y); if (k != 1) cairo_scale(cr, k, k); cairo_set_source_surface(cr, s, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD); cairo_paint(cr); cairo_restore(cr);
}
static bool dfp_same(GAppInfo *a, GAppInfo *b) { if (!a || !b) return false; const char *x = g_app_info_get_id(a), *y = g_app_info_get_id(b); return x && y ? !strcmp(x, y) : g_app_info_equal(a, b); }

/* ---- Set your default programs ---- */
struct dprog { GAppInfo *ai; char name[128]; };
static struct dprog *dpp; static int n_dpp, dfp_sel = -1, dfp_have, dfp_total; static double dfp_list_scroll;
static int dprog_cmp(const void *a, const void *b) { return g_utf8_collate(((const struct dprog *)a)->name, ((const struct dprog *)b)->name); }
static void dfp_load_programs(void) {
	if (dpp) return;
	GList *all = g_app_info_get_all(); int cap = 64; dpp = malloc(cap * sizeof *dpp);
	for (GList *l = all; l; l = l->next) {
		GAppInfo *ai = l->data; if (!g_app_info_should_show(ai)) continue;
		const char **t = g_app_info_get_supported_types(ai); if (!t || !t[0]) continue;
		if (n_dpp == cap) { cap *= 2; dpp = realloc(dpp, cap * sizeof *dpp); }
		dpp[n_dpp].ai = g_object_ref(ai); snprintf(dpp[n_dpp].name, sizeof dpp->name, "%s", g_app_info_get_display_name(ai)); n_dpp++;
	}
	g_list_free_full(all, g_object_unref);
	qsort(dpp, n_dpp, sizeof *dpp, dprog_cmp);
}
static void dfp_count(void) {                                         /* "This program has N out of M defaults" */
	dfp_have = dfp_total = 0; if (dfp_sel < 0) return;
	const char **t = g_app_info_get_supported_types(dpp[dfp_sel].ai);
	for (int i = 0; t && t[i]; i++) { dfp_total++; GAppInfo *d = g_app_info_get_default_for_type(t[i], FALSE); if (dfp_same(d, dpp[dfp_sel].ai)) dfp_have++; if (d) g_object_unref(d); }
}
static void dfp_set_all(void) {
	if (dfp_sel < 0) return; const char **t = g_app_info_get_supported_types(dpp[dfp_sel].ai);
	for (int i = 0; t && t[i]; i++) g_app_info_set_as_default_for_type(dpp[dfp_sel].ai, t[i], NULL);
	dfp_count();
}

/* ---- the association lists (one program's types, or every extension and protocol) ---- */
struct drow { char name[48], mime[96], desc[128], cur[128], curic[256]; GAppInfo *curai; bool proto, chk, chk0, loaded, group; };
static struct drow *dr; static int n_dr, dr_sel = -1; static double dr_scroll; static bool dr_all;
static void dr_free(void) { for (int i = 0; i < n_dr; i++) if (dr[i].curai) g_object_unref(dr[i].curai); free(dr); dr = NULL; n_dr = 0; dr_sel = -1; dr_scroll = 0; }
static void dr_fill(struct drow *r) {                                 /* the description and the current default, when the row shows */
	if (r->loaded || r->group) return; r->loaded = true;
	if (!r->desc[0]) { if (r->proto) snprintf(r->desc, sizeof r->desc, "URL:%s Protocol", r->name); else { char *d = g_content_type_get_description(r->mime); snprintf(r->desc, sizeof r->desc, "%s", d ? d : r->mime); g_free(d); } }
	if (r->curai) g_object_unref(r->curai);
	r->curai = g_app_info_get_default_for_type(r->mime, FALSE);
	snprintf(r->cur, sizeof r->cur, "%s", r->curai ? g_app_info_get_display_name(r->curai) : "Unknown application");
	snprintf(r->curic, sizeof r->curic, "%s", r->curai ? dfp_app_icon(r->curai) : "");
}
static struct drow *dr_add(void) { static int cap; if (!dr) cap = 0; if (n_dr == cap) { cap = cap ? cap * 2 : 256; dr = realloc(dr, cap * sizeof *dr); } struct drow *r = &dr[n_dr++]; memset(r, 0, sizeof *r); return r; }
static void dr_group(const char *t) { struct drow *r = dr_add(); r->group = true; snprintf(r->name, sizeof r->name, "%s", t); }
static void dr_load_program(GAppInfo *ai) {                          /* Set Program Associations: the program's own types */
	dr_free(); dfp_globs();
	const char **t = g_app_info_get_supported_types(ai); bool anyp = false;
	dr_group("Extensions");
	for (int i = 0; t && t[i]; i++) {
		if (!strncmp(t[i], "x-scheme-handler/", 17)) { anyp = true; continue; }
		struct drow *r = dr_add(); const char *e = g_hash_table_lookup(dfp_mime_ext, t[i]);
		snprintf(r->name, sizeof r->name, "%s", e ? e : t[i]); snprintf(r->mime, sizeof r->mime, "%s", t[i]); dr_fill(r);
		r->chk = r->chk0 = dfp_same(r->curai, ai);
	}
	if (anyp) { dr_group("Protocols"); for (int i = 0; t && t[i]; i++) if (!strncmp(t[i], "x-scheme-handler/", 17)) {
		struct drow *r = dr_add(); r->proto = true; snprintf(r->name, sizeof r->name, "%s", t[i] + 17); for (char *c = r->name; *c; c++) *c = g_ascii_toupper(*c);
		snprintf(r->mime, sizeof r->mime, "%s", t[i]); dr_fill(r); r->chk = r->chk0 = dfp_same(r->curai, ai); } }
}
static void dr_load_all(void) {                                       /* Set Associations: every extension, then the protocols */
	dr_free(); dfp_globs();
	dr_group("Extensions");
	for (int i = 0; i < n_dp_ext; i++) { struct drow *r = dr_add(); snprintf(r->name, sizeof r->name, "%s", dfp_ext[i].ext); snprintf(r->mime, sizeof r->mime, "%s", dfp_ext[i].mime); }
	GHashTable *sch = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL); GList *all = g_app_info_get_all();
	for (GList *l = all; l; l = l->next) { const char **t = g_app_info_get_supported_types(l->data); for (int i = 0; t && t[i]; i++) if (!strncmp(t[i], "x-scheme-handler/", 17)) g_hash_table_add(sch, g_strdup(t[i] + 17)); }
	g_list_free_full(all, g_object_unref);
	GList *keys = g_list_sort(g_hash_table_get_keys(sch), (GCompareFunc)strcmp);
	if (keys) dr_group("Protocols");
	for (GList *k = keys; k; k = k->next) { struct drow *r = dr_add(); r->proto = true; snprintf(r->name, sizeof r->name, "%s", (char *)k->data); for (char *c = r->name; *c; c++) *c = g_ascii_toupper(*c); snprintf(r->mime, sizeof r->mime, "x-scheme-handler/%s", (char *)k->data); }
	g_list_free(keys); g_hash_table_destroy(sch);
}

/* ---- drawing ---- */
static struct rect dfp_r[24];
static void dfp_title(cairo_t *cr, const char *t, double x) { ui_text(cr, "Segoe UI 12", t, x, TOP_H + 19, G.w - x - 40, 0, HDG, 1, false); }
static void dfp_help(cairo_t *cr) {                                    /* the blue ? at the top right, as the VM's Control Panel pages */
	double hx = G.w - 26, hy = TOP_H + 3; r_help = (struct rect){ hx, hy, 16, 16 };
	cairo_new_path(cr); cairo_arc(cr, hx + 8, hy + 8, 7.5, 0, 2 * M_PI);
	cairo_pattern_t *hg = cairo_pattern_create_radial(hx + 7, hy + 4, 1, hx + 8, hy + 8, 9); cairo_pattern_add_color_stop_rgb(hg, 0, 0.55, 0.78, 1); cairo_pattern_add_color_stop_rgb(hg, 1, 0.08, 0.30, 0.72);
	cairo_set_source(cr, hg); cairo_fill_preserve(cr); cairo_pattern_destroy(hg); cairo_set_source_rgba(cr, 1, 1, 1, 0.85); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	ui_text(cr, "Segoe UI Bold 9", "?", hx - 1, hy - 1, 18, 1, 1, 1, 1, 1, false);
}
static void dfp_band(cairo_t *cr, int nbtn, const char *b1, const char *b2) {   /* the grey band: one button (OK, Close) or two (Save, Cancel) */
	double vb = G.h - 42;
	cairo_set_source_rgb(cr, 240 / 255.0, 240 / 255.0, 240 / 255.0); cairo_rectangle(cr, 0, vb, G.w, G.h - vb); cairo_fill(cr);
	dfp_r[20] = (struct rect){ G.w - 85, G.h - 31, 74, 21 }; dfp_r[21] = (struct rect){ G.w - 167, G.h - 31, 74, 21 };
	for (int k = 0; k < nbtn; k++) { struct rect r = k ? dfp_r[21] : dfp_r[20]; const char *t = nbtn == 2 ? (k ? b1 : b2) : b1; bool hot = inr(r, px, py);
		ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(true, hot, hot && mouse_down, nbtn == 1 || k == 1)); ui_text_mn(cr, ui_font, t, r.x, r.y + 3, r.w, 1, 0, 0, 0, 1, false); }
	if (nbtn < 2) dfp_r[21] = (struct rect){ 0, 0, 0, 0 };
}
static void dfp_listbox(cairo_t *cr, struct rect b) { set_page(cr); cairo_rectangle(cr, b.x, b.y, b.w, b.h); cairo_fill(cr); cairo_set_source_rgb(cr, 0.51, 0.53, 0.56); cairo_set_line_width(cr, 1); cairo_rectangle(cr, b.x + 0.5, b.y + 0.5, b.w - 1, b.h - 1); cairo_stroke(cr); }
static void dfp_header(cairo_t *cr, double x, double y, double w, const char *const *names, const double *cw, int n) {   /* Vista's list header */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + 22); cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.95, 0.96, 0.97);
	cairo_set_source(cr, g); cairo_rectangle(cr, x, y, w, 22); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, 0.84, 0.84, 0.84); cairo_rectangle(cr, x, y + 21, w, 1); cairo_fill(cr);
	double cx = x; for (int i = 0; i < n; i++) { ui_text(cr, ui_font, names[i], cx + 7, y + 4, cw[i] - 10, 0, 0.1, 0.1, 0.1, 1, false); cx += cw[i]; cairo_set_source_rgb(cr, 0.90, 0.90, 0.90); cairo_rectangle(cr, cx - 1, y + 3, 1, 16); cairo_fill(cr); }
}
static void dfp_group_row(cairo_t *cr, double x, double y, double w, const char *t) {
	ui_text(cr, ui_font, t, x + 12, y + 2, 300, 0, 0.12, 0.25, 0.62, 1, false);
	double lx = x + 12 + ui_text_width(ui_font, t) + 6; cairo_set_source_rgb(cr, 0.70, 0.78, 0.90); cairo_rectangle(cr, lx, y + 10, x + w - 28 - lx, 1); cairo_fill(cr);
}
static void dfp_arrow(cairo_t *cr, double x, double y) {               /* the green arrow of a command link */
	if (ui_vstyle_glyph(cr, "controls/commandlink_glyph", 0, x - 4, y - 4, 20, 20)) return;   /* an imported visual style's arrow */
	cairo_set_source_rgb(cr, 0.13, 0.62, 0.13); cairo_set_line_width(cr, 2.2); cairo_move_to(cr, x + 1, y + 6); cairo_line_to(cr, x + 10, y + 6); cairo_stroke(cr);
	cairo_move_to(cr, x + 6, y + 1.5); cairo_line_to(cr, x + 11, y + 6); cairo_line_to(cr, x + 6, y + 10.5); cairo_stroke(cr);
}
static void dfp_wrap(cairo_t *cr, const char *t, double x, double y, double w, int maxl) {   /* words to lines of 15 px */
	char buf[1024]; snprintf(buf, sizeof buf, "%s", t); char line[1024] = ""; int n = 0; char *sv = NULL;
	for (char *wd = strtok_r(buf, " \n", &sv); wd && n < maxl; wd = strtok_r(NULL, " \n", &sv)) {
		char tryl[1100]; snprintf(tryl, sizeof tryl, "%s%s%s", line, line[0] ? " " : "", wd);
		if (line[0] && ui_text_width(ui_font, tryl) > w) { ui_text(cr, ui_font, line, x, y + 15 * n++, w, 0, 0, 0, 0, 1, false); snprintf(line, sizeof line, "%s", wd); }
		else snprintf(line, sizeof line, "%s", tryl);
	}
	if (line[0] && n < maxl) ui_text(cr, ui_font, line, x, y + 15 * n, w, 0, 0, 0, 0, 1, false);
}
static void dfp_scrollbar(cairo_t *cr, struct rect b, double content, double scroll) {
	if (content <= b.h) return; double track = b.h - 32, th = fmax(track * b.h / content, 14);
	ui_scrollbar_v(cr, b.x + b.w - 18, b.y + 1, b.h - 2, (track - th) * scroll / (content - b.h), th, false);
}
static void draw_dfp(cairo_t *cr) {
	double top = TOP_H, H = G.h;
	set_page(cr); cairo_paint(cr);
	memset(dfp_r, 0, sizeof dfp_r); r_help = (struct rect){ 0, 0, 0, 0 };
	if (dfp_page == DFP_MAIN) {
		draw_nav_panel(cr, top, H);
		ui_text(cr, ui_font, "See also", 28, H - 58, 150, 0, NAVH, 1, false);
		{ struct rect r = { 27, H - 35, 160, 18 }; bool hot = inr(r, px, py); ui_text(cr, ui_font, "Programs and Features", 28, H - 33, 165, 0, hot ? 0.85 : 1, 1, 1, 1, false); dfp_r[10] = r; }
		dfp_title(cr, "Choose the programs that Windows uses by default", 223); dfp_help(cr);
		static const char *lk[3] = { "Set your default programs", "Associate a file type or protocol with a program", "Change AutoPlay settings" };
		static const char *ds[3] = { "Make a program the default for all file types and protocols it can open.", "Make a file type or protocol (such as .mp3 or http://) always open in a specific program.", "Play CDs or other media automatically" };
		static const char *ic[3] = { "dp_defaults", "dp_assoc", "dp_autoplay" };
		for (int k = 0; k < 3; k++) {
			double y = top + 2 + 49 * k;
			dfp_cp_icon(cr, ic[k], 223, y + 54, 24);
			dfp_r[k] = (struct rect){ 257, y + 53, ui_text_width(ui_font, lk[k]), 17 }; ul(cr, lk[k], 257, y + 53, inr(dfp_r[k], px, py));
			ui_text(cr, ui_font, ds[k], 257, y + 73, G.w - 290, 0, 0, 0, 0, 1, false);
		}
		draw_top(cr); return;
	}
	dfp_help(cr);
	if (dfp_page == DFP_PROGRAMS) {
		dfp_title(cr, "Set your default programs", 21);
		ui_text(cr, ui_font, "To set a program as the default for all file types and protocols it can open, click the program and then click Set as default.", 20, top + 45, G.w - 40, 0, 0, 0, 0, 1, false);
		struct rect b = { 20, top + 81, 250, 385 }; dfp_r[11] = b; dfp_listbox(cr, b);
		{ static const char *hn[1] = { "Programs" }; double cw[1] = { 250 }; dfp_header(cr, b.x + 1, b.y + 1, b.w - 2, hn, cw, 1); }
		cairo_save(cr); cairo_rectangle(cr, b.x + 1, b.y + 23, b.w - 2, b.h - 24); cairo_clip(cr);
		for (int i = 0; i < n_dpp; i++) {
			double y = b.y + 24 + i * 19 - dfp_list_scroll; if (y + 19 < b.y + 23 || y > b.y + b.h) continue;
			if (i == dfp_sel) { ui_set_highlight(cr); cairo_rectangle(cr, b.x + 2, y, b.w - 4 - (n_dpp * 19 > b.h - 24 ? 17 : 0), 19); cairo_fill(cr); }
			dfp_icon(cr, dfp_app_icon(dpp[i].ai), b.x + 5, y + 1.5, 16);
			double g = i == dfp_sel ? 1 : 0; ui_text(cr, ui_font, dpp[i].name, b.x + 23, y + 2, b.w - 30, 0, g, g, g, 1, false);
		}
		cairo_restore(cr);
		dfp_scrollbar(cr, (struct rect){ b.x, b.y + 22, b.w, b.h - 22 }, n_dpp * 19 + 2, dfp_list_scroll);
		struct rect d = { 290, top + 131, 474, 152 };
		if (dfp_sel < 0) {
			dfp_listbox(cr, d); ui_text(cr, ui_font, "(Select a program for more information)", d.x + 6, d.y + 4, d.w - 30, 0, 0.45, 0.45, 0.45, 1, false);
		} else {
			GAppInfo *ai = dpp[dfp_sel].ai;
			dfp_icon(cr, dfp_app_icon(ai), 292, top + 82, 32);
			ui_text(cr, ui_font, dpp[dfp_sel].name, 327, top + 80, 400, 0, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, dfp_app_maker(ai), 327, top + 95, 400, 0, 0, 0, 0, 1, false);
			dfp_listbox(cr, d);
			const char *ds = g_app_info_get_description(ai); dfp_wrap(cr, ds ? ds : "", d.x + 6, d.y + 4, d.w - 30, 9);
			char st[96]; if (dfp_have == dfp_total) snprintf(st, sizeof st, "This program has all its defaults"); else snprintf(st, sizeof st, "This program has %d out of %d defaults", dfp_have, dfp_total);
			ui_text(cr, ui_font, st, 290, top + 301, 400, 0, 0, 0, 0, 1, false);
			static const char *lt[2] = { "&Set this program as default", "&Choose defaults for this program" };
			static const char *l1[2] = { "Use the selected program to open all file types and protocols it can open by", "Choose which file types and protocols the selected program opens by default." };
			for (int k = 0; k < 2; k++) {
				double y = top + 346 + k * 72; dfp_r[12 + k] = (struct rect){ 296, y - 4, 450, k ? 44 : 60 };
				bool hot = inr(dfp_r[12 + k], px, py);
				if (hot) ui_glass_hover(cr, dfp_r[12 + k].x, dfp_r[12 + k].y, dfp_r[12 + k].w, dfp_r[12 + k].h, 3, 0);
				dfp_arrow(cr, 303, y + 5);
				ui_text_mn(cr, "Segoe UI 12", lt[k], 323, y, 400, 0, 0.08, 0.20, 0.40, 1, false);
				ui_text(cr, ui_font, l1[k], 324, y + 22, 430, 0, 0.08, 0.20, 0.40, 1, false);
				if (!k) ui_text(cr, ui_font, "default.", 324, y + 37, 430, 0, 0.08, 0.20, 0.40, 1, false);
			}
		}
		dfp_band(cr, 1, "OK", NULL);
	} else {
		bool prog = dfp_page == DFP_PROGASSOC;
		dfp_title(cr, prog ? "Set associations for a program" : "Associate a file type or protocol with a specific program", 20);
		ui_text(cr, ui_font, prog ? "Select the extensions you want this program to open by default, and then click Save." : "Click on an extension to view the program that currently opens it by default. To change the default program, click Change program.", 20, top + 46, G.w - 40, 0, 0, 0, 0, 1, false);
		struct rect b;
		if (prog) {
			GAppInfo *ai = dfp_sel >= 0 ? dpp[dfp_sel].ai : NULL;
			dfp_icon(cr, dfp_app_icon(ai), 23, top + 77, 24);
			ui_text(cr, ui_font, ai ? dpp[dfp_sel].name : "", 57, top + 76, 400, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, dfp_app_maker(ai), 57, top + 91, 400, 0, 0, 0, 0, 1, false);
			bool all = true; for (int i = 0; i < n_dr; i++) if (!dr[i].group && !dr[i].chk) all = false;
			dfp_r[14] = (struct rect){ 21, top + 116, 18 + ui_text_width(ui_font, "Select All"), 15 };
			ui_checkbox(cr, 21, top + 116, all && n_dr > 1, true, inr(dfp_r[14], px, py), false); ui_text(cr, ui_font, "Select All", 36, top + 114, 200, 0, 0, 0, 0, 1, false);
			b = (struct rect){ 20, top + 142, 744, 313 };
		} else {
			struct drow *r = dr_sel >= 0 ? &dr[dr_sel] : NULL;
			if (r) { dr_fill(r); if (r->curai) dfp_icon(cr, r->curic, 27, top + 73, 32); else { cairo_surface_t *fi = icon("file", 32); if (fi) { cairo_set_source_surface(cr, fi, 27, top + 74); cairo_paint(cr); } } ui_text(cr, ui_font, r->cur, 62, top + 76, 400, 0, 0, 0, 0, 1, false); if (r->curai) ui_text(cr, ui_font, dfp_app_maker(r->curai), 62, top + 91, 400, 0, 0, 0, 0, 1, false); }
			else { cairo_surface_t *fi = icon("file", 32); if (fi) { cairo_set_source_surface(cr, fi, 27, top + 74); cairo_paint(cr); } ui_text(cr, ui_font, "No extension or protocol selected", 62, top + 80, 400, 0, 0, 0, 0, 1, false); }
			dfp_r[15] = (struct rect){ G.w - 150, top + 89, 129, 23 };
			{ bool en = r != NULL, hot = en && inr(dfp_r[15], px, py); ui_button_frame(cr, dfp_r[15].x, dfp_r[15].y, dfp_r[15].w, dfp_r[15].h, ui_button_state(en, hot, hot && mouse_down, false)); double g = en ? 0 : 0.55; ui_text(cr, ui_font, "Change program...", dfp_r[15].x, dfp_r[15].y + 4, dfp_r[15].w, 1, g, g, g, 1, false); }
			b = (struct rect){ 21, top + 131, 743, 334 };
		}
		dfp_r[11] = b; dfp_listbox(cr, b);
		static const char *hn[3] = { "Name", "Description", "Current Default" };
		double cw[3] = { prog ? 74 : 148, prog ? 236 : 253, prog ? 132 : 283 };
		dfp_header(cr, b.x + 1, b.y + 1, b.w - 2, hn, cw, 3);
		cairo_save(cr); cairo_rectangle(cr, b.x + 1, b.y + 23, b.w - 2, b.h - 24); cairo_clip(cr);
		bool sb = n_dr * 20 + 6 > b.h - 24;
		for (int i = 0; i < n_dr; i++) {
			double y = b.y + 26 + i * 20 - dr_scroll; if (y + 20 < b.y + 23 || y > b.y + b.h) continue;
			struct drow *r = &dr[i];
			if (r->group) { dfp_group_row(cr, b.x + 1, y, b.w - (sb ? 18 : 0), r->name); continue; }
			dr_fill(r);
			if (i == dr_sel) { ui_set_highlight(cr); cairo_rectangle(cr, b.x + 2, y, b.w - 4 - (sb ? 17 : 0), 20); cairo_fill(cr); }
			double g = i == dr_sel ? 1 : 0, x = b.x + 6;
			if (prog) { ui_checkbox(cr, x + 3, y + 3.5, r->chk, true, false, false); x += 20; }
			char *ct = r->proto ? NULL : g_strdup(r->mime); cairo_surface_t *fi = NULL;
			if (ct) { GIcon *gi = g_content_type_get_icon(ct); if (G_IS_THEMED_ICON(gi)) { const char *const *nm = g_themed_icon_get_names(G_THEMED_ICON(gi)); for (int k = 0; nm && nm[k] && !fi; k++) fi = ui_icon(nm[k], 16); } if (gi) g_object_unref(gi); g_free(ct); }
			if (!fi) fi = icon(r->proto ? "network" : "file", 16);
			if (fi) { double k = 16.0 / cairo_image_surface_get_width(fi); cairo_save(cr); cairo_translate(cr, x, y + 2); cairo_scale(cr, k, k); cairo_set_source_surface(cr, fi, 0, 0); cairo_paint(cr); cairo_restore(cr); }
			ui_text(cr, ui_font, r->name, x + 17, y + 3, cw[0] - (x + 17 - b.x), 0, g, g, g, 1, false);
			ui_text(cr, ui_font, r->desc, b.x + cw[0] + 6, y + 3, cw[1] - 10, 0, g, g, g, 1, false);
			ui_text(cr, ui_font, r->cur, b.x + cw[0] + cw[1] + 6, y + 3, cw[2] + (prog ? 200 : 0) - 10, 0, g, g, g, 1, false);
		}
		cairo_restore(cr);
		dfp_scrollbar(cr, (struct rect){ b.x, b.y + 22, b.w, b.h - 22 }, n_dr * 20 + 6, dr_scroll);
		if (prog) dfp_band(cr, 2, "&Save", "Cancel"); else dfp_band(cr, 1, "Close", NULL);
	}
	draw_top(cr);
}
static const char *dfp_crumb(void) { static const char *n[4] = { "Default Programs", "Set Default Programs", "Set Program Associations", "Set Associations" }; return n[dfp_page]; }
static void dfp_go(int page) {
	if (dfp_sp < 4) dfp_stack[dfp_sp++] = dfp_page; dfp_page = page;
	if (page == DFP_PROGRAMS) { dfp_load_programs(); dfp_count(); }
	if (page == DFP_PROGASSOC && dfp_sel >= 0) dr_load_program(dpp[dfp_sel].ai);
	if (page == DFP_FILEASSOC) dr_load_all();
	static const char *ti[4] = { "Default Programs", "Set Default Programs", "Set Program Associations", "Set Associations" }; xdg_toplevel_set_title(G.top, ti[page]);
}
static bool dfp_back(void) { if (dfp_sp <= 0) return false; dfp_page = dfp_stack[--dfp_sp]; if (dfp_page == DFP_PROGRAMS) dfp_count(); static const char *ti[4] = { "Default Programs", "Set Default Programs", "Set Program Associations", "Set Associations" }; xdg_toplevel_set_title(G.top, ti[dfp_page]); return true; }
static pid_t dfp_child;
static void dfp_change_program(void) {                                 /* Change program...: the Open With dialog, for this type */
	if (dr_sel < 0 || dfp_child) return;
	char self[PATH_MAX]; if (!self_exe(self, sizeof self)) return;
	pid_t p = fork(); if (p == 0) { execl(self, self, "--openwith-type", dr[dr_sel].mime, dr[dr_sel].name, (char *)NULL); _exit(127); }
	if (p > 0) dfp_child = p;
}
static void dfp_tick(void) {
	if (!dfp_child) return; int st; if (waitpid(dfp_child, &st, WNOHANG) != dfp_child) return;
	dfp_child = 0; for (int i = 0; i < n_dr; i++) dr[i].loaded = false;   /* the defaults may have changed */
}
static int dr_row_at(struct rect b) { if (!inr(b, px, py) || py < b.y + 23) return -1; int i = (int)floor((py - b.y - 26 + dr_scroll) / 20); return i >= 0 && i < n_dr && !dr[i].group ? i : -1; }
static bool dfp_click(bool down) {
	if (!dfp_mode) return false;
	if (inr(r_back, px, py) && dfp_sp > 0) { if (!down) dfp_back(); return true; }
	if (down) return py >= TOP_H;
	if (dfp_page == DFP_MAIN) {
		if (inr(dfp_r[0], px, py)) dfp_go(DFP_PROGRAMS);
		else if (inr(dfp_r[1], px, py)) dfp_go(DFP_FILEASSOC);
		else if (inr(dfp_r[2], px, py)) wc_activate("wayhorn-explorer --autoplay");
		else if (inr(dfp_r[10], px, py)) wc_activate("wayhorn-explorer --programs");
		return true;
	}
	if (dfp_page == DFP_PROGRAMS) {
		if (inr(dfp_r[20], px, py)) { if (!dfp_back()) G.running = false; return true; }
		struct rect b = dfp_r[11];
		if (inr(b, px, py) && py > b.y + 23) { int i = (int)floor((py - b.y - 24 + dfp_list_scroll) / 19); if (i >= 0 && i < n_dpp) { dfp_sel = i; dfp_count(); } return true; }
		if (dfp_sel >= 0 && inr(dfp_r[12], px, py)) { dfp_set_all(); return true; }
		if (dfp_sel >= 0 && inr(dfp_r[13], px, py)) { dfp_go(DFP_PROGASSOC); return true; }
		return true;
	}
	if (dfp_page == DFP_PROGASSOC) {
		if (inr(dfp_r[20], px, py)) { dfp_back(); return true; }        /* Cancel (on the right) */
		if (inr(dfp_r[21], px, py)) {                                    /* Save: the ticked types now open in this program */
			for (int i = 0; i < n_dr; i++) if (!dr[i].group && dr[i].chk && !dr[i].chk0) g_app_info_set_as_default_for_type(dpp[dfp_sel].ai, dr[i].mime, NULL);
			dfp_back(); return true;
		}
		if (inr(dfp_r[14], px, py)) { bool all = true; for (int i = 0; i < n_dr; i++) if (!dr[i].group && !dr[i].chk) all = false; for (int i = 0; i < n_dr; i++) if (!dr[i].group) dr[i].chk = !all || dr[i].chk0; return true; }
		int i = dr_row_at(dfp_r[11]); if (i >= 0) { dr_sel = i; if (px < dfp_r[11].x + 26) dr[i].chk = !dr[i].chk; }
		return true;
	}
	if (dfp_page == DFP_FILEASSOC) {
		if (inr(dfp_r[20], px, py)) { if (!dfp_back()) G.running = false; return true; }
		if (inr(dfp_r[15], px, py)) { dfp_change_program(); return true; }
		int i = dr_row_at(dfp_r[11]); if (i >= 0) { static long last; static int lasti = -1; long t = now_ms(); if (i == lasti && t - last < 400) dfp_change_program(); last = t; lasti = i; dr_sel = i; }
	}
	return true;
}
static void dfp_axis(double dy) {
	double d = dy > 0 ? 60 : -60;
	if (dfp_page == DFP_PROGRAMS && inr(dfp_r[11], px, py)) dfp_list_scroll = fmin(fmax(0, n_dpp * 19 + 2 - (dfp_r[11].h - 22)), fmax(0, dfp_list_scroll + d));
	else if (dfp_page == DFP_PROGASSOC || dfp_page == DFP_FILEASSOC) dr_scroll = fmin(fmax(0, n_dr * 20 + 6 - (dfp_r[11].h - 22)), fmax(0, dr_scroll + d));
}
static bool dfp_key(xkb_keysym_t sym) {
	if (!dfp_mode || dfp_page != DFP_FILEASSOC || n_dr == 0) return false;
	int d = sym == XKB_KEY_Down ? 1 : sym == XKB_KEY_Up ? -1 : sym == XKB_KEY_Page_Down ? 15 : sym == XKB_KEY_Page_Up ? -15 : 0;
	if (sym == XKB_KEY_Return && dr_sel >= 0) { dfp_change_program(); return true; }
	if (!d) return false;
	int i = dr_sel < 0 ? 0 : dr_sel + d; if (i < 0) i = 0; if (i >= n_dr) i = n_dr - 1;
	while (i < n_dr && dr[i].group) i += d > 0 ? 1 : -1; if (i < 0) i = 1; if (i >= n_dr) return true;
	dr_sel = i;
	double y = 26 + i * 20, vh = dfp_r[11].h - 30; if (y - dr_scroll < 26) dr_scroll = fmax(0, y - 26); else if (y + 20 - dr_scroll > vh) dr_scroll = y + 20 - vh;
	return true;
}

/* ---- the Open With dialog: --openwith <file> or --openwith-type <mime> <label> ---- */
#define OW_W 563
#define OW_H 440
static char ow_file[PATH_MAX], ow_mime[128], ow_label[128]; static bool ow_fixed, ow_always = true, ow_other_open;
static GList *ow_rec, *ow_oth; static GAppInfo *ow_pick; static double ow_scroll;
static struct rect ow_check_r, ow_browse_r, ow_ok_r, ow_cancel_r, ow_other_r, ow_box;
struct owtile { GAppInfo *ai; struct rect r; }; static struct owtile ow_t[400]; static int n_ow_t;
static gint ow_cmp(gconstpointer a, gconstpointer b) { return g_utf8_collate(g_app_info_get_display_name((GAppInfo *)a), g_app_info_get_display_name((GAppInfo *)b)); }
static void ow_init(void) {
	if (ow_file[0]) { char *ct = g_content_type_guess(ow_file, NULL, 0, NULL); snprintf(ow_mime, sizeof ow_mime, "%s", ct ? ct : "application/octet-stream"); g_free(ct); const char *b = strrchr(ow_file, '/'); snprintf(ow_label, sizeof ow_label, "%s", b ? b + 1 : ow_file); }
	ow_rec = g_app_info_get_recommended_for_type(ow_mime);
	GAppInfo *d = g_app_info_get_default_for_type(ow_mime, FALSE);
	if (d) { bool in = false; for (GList *l = ow_rec; l; l = l->next) if (dfp_same(l->data, d)) in = true; if (!in) ow_rec = g_list_prepend(ow_rec, g_object_ref(d)); ow_pick = d; }
	GList *all = g_app_info_get_all();
	for (GList *l = all; l; l = l->next) { if (!g_app_info_should_show(l->data)) continue; bool in = false; for (GList *r = ow_rec; r; r = r->next) if (dfp_same(r->data, l->data)) in = true; if (!in) ow_oth = g_list_prepend(ow_oth, g_object_ref(l->data)); }
	g_list_free_full(all, g_object_unref);
	ow_oth = g_list_sort(ow_oth, ow_cmp);                                /* the others by name */
	ow_other_open = ow_rec == NULL;
	if (!ow_pick && ow_rec) ow_pick = g_object_ref(ow_rec->data);
}
static void ow_tiles(cairo_t *cr, GList *apps, double *y) {             /* two columns of program tiles: the icon, the name, the "publisher" */
	int col = 0;
	for (GList *l = apps; l && n_ow_t < 400; l = l->next) {
		struct rect r = { ow_box.x + 4 + col * 266, *y - ow_scroll, 232, 41 };
		ow_t[n_ow_t].ai = l->data; ow_t[n_ow_t].r = r; n_ow_t++;
		bool sel = dfp_same(ow_pick, l->data), hot = inr(r, px, py) && inr(ow_box, px, py);
		if (sel || hot) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, sel ? 1 : 0);
		dfp_icon(cr, dfp_app_icon(l->data), r.x + 4, r.y + 4, 32);
		ui_text(cr, ui_font, g_app_info_get_display_name(l->data), r.x + 38, r.y + 5, r.w - 42, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, dfp_app_maker(l->data), r.x + 38, r.y + 18, r.w - 42, 0, 0.45, 0.45, 0.45, 1, false);
		if (++col == 2) { col = 0; *y += 44; }
	}
	if (col) *y += 44;
}
static void draw_ow(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	dfp_cp_icon(cr, "ow_icon", 12, 11, 32);
	ui_text(cr, ui_font, "Choose the program you want to use to open this file:", 54, 9, G.w - 70, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "File:", 54, 35, 40, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, ow_label, 91, 35, G.w - 110, 0, 0, 0, 0, 1, false);
	ow_box = (struct rect){ 9, 59, 542, 276 }; dfp_listbox(cr, ow_box);
	cairo_save(cr); cairo_rectangle(cr, ow_box.x + 1, ow_box.y + 1, ow_box.w - 2, ow_box.h - 2); cairo_clip(cr);
	n_ow_t = 0; double y = ow_box.y + 3;
	dfp_group_row(cr, ow_box.x + 3, y - ow_scroll, ow_box.w - 6, "Recommended Programs"); y += 21;
	ow_tiles(cr, ow_rec, &y);
	dfp_group_row(cr, ow_box.x + 3, y - ow_scroll, ow_box.w - 6, "Other Programs");
	ow_other_r = (struct rect){ ow_box.x + 3, y - ow_scroll, ow_box.w - 6, 18 };
	{ double cx = ow_box.x + ow_box.w - 16, cy = y - ow_scroll + 9; cairo_set_source_rgb(cr, 0.12, 0.25, 0.62); cairo_set_line_width(cr, 1.5);
	  if (ow_other_open) { cairo_move_to(cr, cx - 3, cy + 2); cairo_line_to(cr, cx, cy - 1); cairo_line_to(cr, cx + 3, cy + 2); } else { cairo_move_to(cr, cx - 3, cy - 1); cairo_line_to(cr, cx, cy + 2); cairo_line_to(cr, cx + 3, cy - 1); } cairo_stroke(cr); }
	y += 21;
	if (ow_other_open) ow_tiles(cr, ow_oth, &y);
	cairo_restore(cr);
	dfp_scrollbar(cr, ow_box, y - ow_box.y + 4, ow_scroll);
	ow_check_r = (struct rect){ 9, 344, 16 + ui_text_width(ui_font, "Always use the selected program to open this kind of file"), 15 };
	ui_checkbox(cr, 9, 344, ow_always, !ow_fixed, !ow_fixed && inr(ow_check_r, px, py), false);
	{ double g = ow_fixed ? 0.55 : 0; ui_text(cr, ui_font, "Always use the selected program to open this kind of file", 25, 342, 340, 0, g, g, g, 1, false); }
	ow_browse_r = (struct rect){ 478, 344, 73, 21 }; ow_ok_r = (struct rect){ 397, 409, 73, 21 }; ow_cancel_r = (struct rect){ 478, 409, 73, 21 };
	struct rect br[3] = { ow_browse_r, ow_ok_r, ow_cancel_r }; static const char *bt[3] = { "&Browse...", "OK", "Cancel" };
	for (int k = 0; k < 3; k++) { bool en = k != 1 || ow_pick, hot = en && inr(br[k], px, py); ui_button_frame(cr, br[k].x, br[k].y, br[k].w, br[k].h, ui_button_state(en, hot, hot && mouse_down, k == 1)); double g = en ? 0 : 0.55; ui_text_mn(cr, ui_font, bt[k], br[k].x, br[k].y + 3, br[k].w, 1, g, g, g, 1, false); }
}
static void ow_done(void) {
	if (!ow_pick) return;
	if (ow_always || ow_fixed) g_app_info_set_as_default_for_type(ow_pick, ow_mime, NULL);
	if (ow_file[0]) { GFile *f = g_file_new_for_path(ow_file); GList *one = g_list_prepend(NULL, f); g_app_info_launch(ow_pick, one, NULL, NULL); g_list_free(one); g_object_unref(f); }
	G.running = false;
}
static void ow_click(bool down) {
	if (down) return;
	if (inr(ow_cancel_r, px, py)) { G.running = false; return; }
	if (inr(ow_ok_r, px, py)) { ow_done(); return; }
	if (!ow_fixed && inr(ow_check_r, px, py)) { ow_always = !ow_always; return; }
	if (inr(ow_browse_r, px, py)) {                                    /* a program not listed: Browse... makes a desktop entry for it */
		FILE *f = popen("zenity --file-selection --title='Open With...' 2>/dev/null", "r"); char p[PATH_MAX] = "";
		if (f) { if (fgets(p, sizeof p, f)) p[strcspn(p, "\n")] = 0; pclose(f); }
		if (p[0]) { char cmd[PATH_MAX + 8]; snprintf(cmd, sizeof cmd, "'%s' %%f", p); const char *b = strrchr(p, '/'); GAppInfo *ai = g_app_info_create_from_commandline(cmd, b ? b + 1 : p, G_APP_INFO_CREATE_NONE, NULL);
			if (ai) { ow_rec = g_list_append(ow_rec, ai); if (ow_pick) g_object_unref(ow_pick); ow_pick = g_object_ref(ai); } }
		return;
	}
	if (!inr(ow_box, px, py)) return;
	if (inr(ow_other_r, px, py)) { ow_other_open = !ow_other_open; ow_scroll = 0; return; }
	for (int i = 0; i < n_ow_t; i++) if (inr(ow_t[i].r, px, py)) {
		static long last; static GAppInfo *lastai; long t = now_ms(); bool dbl = lastai == ow_t[i].ai && t - last < 400; last = t; lastai = ow_t[i].ai;
		if (ow_pick) g_object_unref(ow_pick); ow_pick = g_object_ref(ow_t[i].ai);
		if (dbl) ow_done();
		return;
	}
}
static void ow_axis(double dy) { ow_scroll = fmax(0, ow_scroll + (dy > 0 ? 44 : -44)); double last = 0; for (int i = 0; i < n_ow_t; i++) last = fmax(last, ow_t[i].r.y + ow_t[i].r.h + ow_scroll); double mx = fmax(0, last - ow_box.y - ow_box.h + 6); if (ow_scroll > mx) ow_scroll = mx; }
static bool ow_key(xkb_keysym_t sym) {
	if (!ow_mode) return false;
	if (sym == XKB_KEY_Escape) { G.running = false; return true; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { ow_done(); return true; }
	return false;
}
