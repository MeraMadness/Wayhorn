/* wayhorn-explorer: Games Explorer (wayhorn-explorer --games).
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- Games Explorer (wayhorn-explorer --games) ----------
 * Vista's Games folder: big tiles for every installed game, the Performance Information panel / the selected game's picture
 * and ratings on the right, the game's publisher and version in the details pane. Laid out from the real one (measured on the VM).
 * The games are the .desktop launchers whose Categories include Game (Network ones, like Steam itself, are left out).
 * The details Vista keeps in each game's GDF file come from gm_meta below (read off the real Games Explorer); other games show what the
 * launcher says. "Last played" is kept in ~/.config/wayhorn/games-played. */
#define GM_MAX 1000
struct game {
	char id[96], name[96], exec[700], dir[300], icon[600], pub[48], dev[96], ver[24], genre[32], rel[16];
	bool pub_link, dev_link, norating;
	int pegi; double rec, req; time_t played;
	char plat[32], region[16], serial[24], disc[8]; unsigned long long bytes; int kind;   /* Memento: kind 1 is a disk to open (its device in exec) */
};
static struct game games[GM_MAX]; static int n_games;
static int gm_vis[GM_MAX], gm_nvis, gm_sel = -1, gm_hot = -1, gm_hdr_hot = -1, gm_scol;
static bool gm_asc = true, gm_details, gm_hist = true, gm_only;
static double gm_scroll, gm_drag_off; static int gm_drag;
static long gm_hot_since; static int gm_hot_last = -1;
static uint32_t gm_last_t; static int gm_last_i = -1;
static struct rect gm_btn_r[8]; static int gm_btn_act[8], gm_nbtn; static struct rect gm_play_arrow, gm_link_r[2];

#define GM_RP_W 203          /* the picture / ratings pane on the right */
#define GM_TW   105          /* tile pitch */
#define GM_TH   148
#define GM_ROW  24           /* a row of the Details view */

#define MS "Microsoft Corporation"
#define OG "Oberon Games"
#define OGM "Oberon Games and Microsoft Corporation"
#define FE "Family Entertainment"
static const struct gmeta { const char *id, *name, *pub, *dev, *ver, *genre, *rel; bool pl, dl; int pegi; double rec, req; bool norating; } gm_meta[] = {
	{ "wayhorn-chess",          "Chess Titans",           MS, OG,  "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-freecell",       "FreeCell",               MS, OGM, "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-hearts",         "Hearts",                 MS, OGM, "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-holdem",         "Hold 'Em",               MS, "Mobicore", "6.0.6000.17034", "", "", true, false, 12, 2, 1, false },
	{ "wayhorn-inkball",        "InkBall",                MS, MS,  "6.0.6000.16386", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-mahjong",        "Mahjong Titans",         MS, OG,  "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-minesweeper",    "Minesweeper",            MS, OGM, "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-purbleplace",    "Purble Place",           MS, OG,  "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-solitaire",      "Solitaire",              MS, OGM, "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-spidersolitaire", "Spider Solitaire",      MS, OGM, "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-tinker",         "Microsoft\xc2\xae Tinker\xe2\x84\xa2", MS, "Razorblade", "1.0.0.0", "", "23/09/2008", true, true, 0, 2, 2, false },
	{ "wayhorn-tinker-editor",  "Microsoft\xc2\xae Tinker\xe2\x84\xa2 Editor", MS, "Razorblade", "1.0.0.0", "", "23/09/2008", true, true, 0, 2, 2, true },
};
#undef MS
#undef OG
#undef OGM
#undef FE

static void gm_cfg(const char *name, char *out, size_t n) { snprintf(out, n, "%s/.config/wayhorn/%s", g_get_home_dir(), name); }
static void gm_load_played(void) {
	char p[700]; gm_cfg("games-played", p, sizeof p);
	FILE *f = fopen(p, "r"); if (!f) return;
	char line[300]; while (fgets(line, sizeof line, f)) { char *tab = strchr(line, '\t'); if (!tab) continue; *tab = 0; for (int i = 0; i < n_games; i++) if (!strcmp(games[i].id, line)) games[i].played = (time_t)atol(tab + 1); }
	fclose(f);
}
static void gm_save_played(void) {
	char p[700]; gm_cfg("games-played", p, sizeof p);
	FILE *f = fopen(p, "w"); if (!f) return;
	for (int i = 0; i < n_games; i++) if (games[i].played) fprintf(f, "%s\t%ld\n", games[i].id, (long)games[i].played);
	fclose(f);
}
static void gm_clean_exec(const char *in, char *out, size_t n) {            /* drop the %f %u ... field codes of a .desktop Exec line */
	size_t o = 0;
	for (const char *c = in; *c && o + 2 < n; c++) {
		if (*c == '%' && c[1]) { c++; if (*c == '%') out[o++] = '%'; continue; }
		out[o++] = *c;
	}
	out[o] = 0;
}
static void gm_scan_dir(const char *dir) {
	GDir *d = g_dir_open(dir, 0, NULL); if (!d) return;
	const char *fn;
	while ((fn = g_dir_read_name(d)) && n_games < GM_MAX) {
		size_t L = strlen(fn); if (L < 9 || strcmp(fn + L - 8, ".desktop")) continue;
		char id[96]; snprintf(id, sizeof id, "%.*s", (int)(L - 8), fn);
		bool dup = false; for (int i = 0; i < n_games; i++) if (!strcmp(games[i].id, id)) dup = true;
		if (dup || (gm_only && strncmp(id, "wayhorn-", 8))) continue;
		char *path = g_build_filename(dir, fn, NULL);
		GKeyFile *kf = g_key_file_new();
		if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL) && !g_key_file_get_boolean(kf, "Desktop Entry", "NoDisplay", NULL) && !g_key_file_get_boolean(kf, "Desktop Entry", "Hidden", NULL)) {
			char *cats = g_key_file_get_string(kf, "Desktop Entry", "Categories", NULL), *exec = g_key_file_get_string(kf, "Desktop Entry", "Exec", NULL);
			bool is_game = false, net = false;
			if (cats) { char **c = g_strsplit(cats, ";", -1); for (int k = 0; c[k]; k++) { if (!strcmp(c[k], "Game")) is_game = true; if (!strcmp(c[k], "Network")) net = true; } g_strfreev(c); }
			if (is_game && !net && exec) {
				struct game *g = &games[n_games++]; memset(g, 0, sizeof *g);
				snprintf(g->id, sizeof g->id, "%s", id);
				char *nm = g_key_file_get_string(kf, "Desktop Entry", "Name", NULL), *ic = g_key_file_get_string(kf, "Desktop Entry", "Icon", NULL), *pa = g_key_file_get_string(kf, "Desktop Entry", "Path", NULL);
				snprintf(g->name, sizeof g->name, "%s", nm ? nm : id); snprintf(g->icon, sizeof g->icon, "%s", ic ? ic : "");
				snprintf(g->dir, sizeof g->dir, "%s", pa ? pa : ""); gm_clean_exec(exec, g->exec, sizeof g->exec);
				g->rec = 2; g->req = 1;
				for (size_t m = 0; m < sizeof gm_meta / sizeof *gm_meta; m++) if (!strcmp(gm_meta[m].id, id)) {
					const struct gmeta *k = &gm_meta[m];
					snprintf(g->name, sizeof g->name, "%s", k->name); snprintf(g->pub, sizeof g->pub, "%s", k->pub); snprintf(g->dev, sizeof g->dev, "%s", k->dev);
					snprintf(g->ver, sizeof g->ver, "%s", k->ver); snprintf(g->genre, sizeof g->genre, "%s", k->genre); snprintf(g->rel, sizeof g->rel, "%s", k->rel);
					g->pub_link = k->pl; g->dev_link = k->dl; g->pegi = k->pegi; g->rec = k->rec; g->req = k->req; g->norating = k->norating;
				}
				g_free(nm); g_free(ic); g_free(pa);
			}
			g_free(cats); g_free(exec);
		}
		g_key_file_free(kf); g_free(path);
	}
	g_dir_close(d);
}
static int gm_cmp(const void *a, const void *b) {
	const struct game *x = &games[*(const int *)a], *y = &games[*(const int *)b];
	int r = 0;
	if (mm_mode) r = mm_cmp(x, y, gm_scol);
	else switch (gm_scol) {
	case 1: r = x->played < y->played ? -1 : x->played > y->played; break;
	case 2: r = strcmp(x->ver, y->ver); break;
	case 3: r = strcasecmp(x->pub, y->pub); break;
	case 4: r = strcasecmp(x->dev, y->dev); break;
	case 5: r = x->pegi - y->pegi; break;
	}
	if (!r) r = strcasecmp(x->name, y->name);
	return gm_asc ? r : -r;
}
static void gm_refresh(void) {                                         /* the search filter, then the sort */
	const char *keep = gm_sel >= 0 && gm_sel < gm_nvis ? games[gm_vis[gm_sel]].id : NULL; char kid[96] = ""; if (keep) snprintf(kid, sizeof kid, "%s", keep);
	gm_nvis = 0;
	for (int i = 0; i < n_games; i++) if (!search[0] || strcasestr(games[i].name, search) || (mm_mode && strcasestr(games[i].serial, search))) gm_vis[gm_nvis++] = i;   /* Memento: the serial too */
	qsort(gm_vis, gm_nvis, sizeof *gm_vis, gm_cmp);
	gm_sel = -1; for (int v = 0; v < gm_nvis; v++) if (kid[0] && !strcmp(games[gm_vis[v]].id, kid)) gm_sel = v;
}
static void gm_load(void) {
	if (mm_mode) { mm_load(); return; }
	n_games = 0;
	{ char q[700]; gm_cfg("games-wayhorn-only", q, sizeof q); gm_only = access(q, F_OK) == 0; }
	{ char *ud = g_build_filename(g_get_user_data_dir(), "applications", NULL); gm_scan_dir(ud); g_free(ud); }
	for (const char *const *sd = g_get_system_data_dirs(); *sd; sd++) { char *ad = g_build_filename(*sd, "applications", NULL); gm_scan_dir(ad); g_free(ad); }
	char p[700]; gm_cfg("games-history-off", p, sizeof p); gm_hist = access(p, F_OK) != 0;
	gm_load_played(); gm_refresh();
}

static struct rect gm_area(void) { double top = TOP_H + CB_H + HDR_H; return (struct rect){ 0, top, G.w - GM_RP_W, G.h - top - DET_H }; }
static int gm_cols(void) { int c = (int)((gm_area().w - SB_W - 5) / GM_TW); return c < 1 ? 1 : c; }
static double gm_content(void) { if (gm_details) return gm_nvis * GM_ROW + 4; int c = gm_cols(); return ((gm_nvis + c - 1) / c) * GM_TH + 3; }
static double gm_maxscroll(void) { return fmax(0, gm_content() - gm_area().h); }
static struct rect gm_cell(int v) {                                     /* in list coordinates, before scrolling */
	if (gm_details) return (struct rect){ 0, 2 + v * GM_ROW, gm_area().w - SB_W, GM_ROW };
	int c = gm_cols(); return (struct rect){ 5 + (v % c) * GM_TW, 3 + (v / c) * GM_TH, 101, 128 };
}
static struct rect gm_sbr(void) { struct rect A = gm_area(); return (struct rect){ A.w - SB_W, TOP_H + CB_H, SB_W, A.h + HDR_H }; }
static double gm_sb_track(void) { return gm_sbr().h - 32; }
static double gm_sb_thumb(void) { return fmax(gm_sb_track() * (gm_area().h + HDR_H) / fmax(gm_content() + HDR_H, 1), 14); }
static double gm_sb_pos(void) { double m = gm_maxscroll(); return m > 0 ? (gm_sb_track() - gm_sb_thumb()) * gm_scroll / m : 0; }
static void gm_clamp(void) { gm_scroll = fmin(gm_maxscroll(), fmax(0, gm_scroll)); }
static int gm_at(double x, double y) {
	struct rect A = gm_area();
	if (x < A.x || x >= A.x + A.w - SB_W || y < A.y || y >= A.y + A.h) return -1;
	for (int v = 0; v < gm_nvis; v++) { struct rect r = gm_cell(v); if (inr((struct rect){ A.x + r.x, A.y + r.y - gm_scroll, r.w, gm_details ? r.h : 120 }, x, y)) return v; }
	return -1;
}
static void gm_show(int v) {                                            /* scroll the selected cell into view */
	if (v < 0 || v >= gm_nvis) return;
	struct rect r = gm_cell(v), A = gm_area();
	if (r.y < gm_scroll) gm_scroll = r.y - 2; else if (r.y + (gm_details ? r.h : 120) > gm_scroll + A.h) gm_scroll = r.y + (gm_details ? r.h : 120) - A.h + 2;
	gm_clamp();
}

static void gm_play(int gi) {
	if (mm_mode) { mm_play(gi); return; }
	struct game *g = &games[gi]; char cmd[1200];
	if (g->dir[0]) snprintf(cmd, sizeof cmd, "cd '%s' && exec %s", g->dir, g->exec); else snprintf(cmd, sizeof cmd, "exec %s", g->exec);
	wc_activate(cmd);
	if (gm_hist) { g->played = time(NULL); gm_save_played(); }
}
static const char *gm_when(time_t t, char *o, size_t n) {
	o[0] = 0; if (!t) return o;
	time_t now = time(NULL); struct tm a, b, c; localtime_r(&t, &a); localtime_r(&now, &b); time_t y = now - 86400; localtime_r(&y, &c);
	if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) snprintf(o, n, "Today");
	else if (a.tm_year == c.tm_year && a.tm_yday == c.tm_yday) snprintf(o, n, "Yesterday");
	else strftime(o, n, "%x", &a);
	return o;
}

static void gm_build_menu(struct pop *p, int id) {
	switch (id) {
	case M_GM_ORG:
		it_sub(p, "La&yout", M_GM_LAYOUT, true, false);
		it(p, "Fo&lder and Search Options", A_GM_FOLDEROPTS, true, false);
		it(p, "D&elete", mm_mode ? A_MM_DELETE : A_NONE, mm_mode && mm_game_selected(), true); it(p, "Rena&me", mm_mode ? A_MM_RENAME : A_NONE, mm_mode && mm_renamable(), false);
		it(p, "P&roperties", mm_mode ? A_GM_PLAY : A_NONE, mm_mode && mm_props_ok(), true);
		it(p, "&Close", A_CLOSE, true, true);
		break;
	case M_GM_LAYOUT: it(p, "&Details Pane", A_DETPANE, true, false); p->items[0].check = det_pane; break;
	case M_GM_VIEW:
		it(p, "&Tiles", A_GM_TILES, true, false); p->items[0].radio = !gm_details;
		it(p, "&Details", A_GM_DETAILS, true, false); p->items[1].radio = gm_details;
		break;
	case M_GM_PLAY:
		if (mm_mode) { mm_build_menu(p); break; }
		it(p, "&Play", A_GM_PLAY, gm_sel >= 0, false); p->items[0].bold = true; break;
	case M_GM_COMM: it(p, "Check for &updates", A_NONE, false, false); it(p, "&Support", A_NONE, false, false); break;
	case M_GM_OPTS:
		it(p, "&Keep a history of recently played games", A_GM_HIST, true, false); p->items[0].check = gm_hist;
		it(p, "&Delete history", A_GM_CLEAR, true, false);
		it(p, "Show only &Windows games", A_GM_ONLY, true, true); p->items[2].check = gm_only;
		break;
	case M_GM_TOOLS:
		if (mm_mode) { mm_build_tools(p); break; }
		it(p, "&Game Controllers", A_GM_CTRL, true, false); it(p, "Folder &Options...", A_GM_FOLDEROPTS, true, false); break;
	}
}
static void gm_action(int act) {
	switch (act) {
	case A_GM_PLAY: if (gm_sel >= 0 && gm_sel < gm_nvis) gm_play(gm_vis[gm_sel]); break;
	case A_GM_TILES: gm_details = false; gm_scroll = 0; break;
	case A_GM_DETAILS: gm_details = true; gm_scroll = 0; break;
	case A_GM_CTRL: wc_activate("wayhorn-explorer --gamectl"); break;
	case A_GM_FOLDEROPTS: wc_activate("wayhorn-explorer --folderopts"); break;
	case A_GM_HIST: { char p[700]; gm_cfg("games-history-off", p, sizeof p); gm_hist = !gm_hist; if (gm_hist) unlink(p); else { FILE *f = fopen(p, "w"); if (f) fclose(f); } break; }
	case A_GM_CLEAR: for (int i = 0; i < n_games; i++) games[i].played = 0; gm_save_played(); gm_refresh(); break;
	case A_GM_ONLY: { char p[700]; gm_cfg("games-wayhorn-only", p, sizeof p); if (gm_only) unlink(p); else { FILE *f = fopen(p, "w"); if (f) fclose(f); } gm_scroll = 0; gm_sel = -1; gm_load(); break; }
	case A_MM_REFRESH: gm_load(); break;
	case A_MM_DISCONNECT: mm_disconnect(); break;
	case A_MM_ADD: mm_add_games(); break;
	case A_MM_EXPORT: case A_MM_RENAME: case A_MM_PLACE0: case A_MM_PLACE1: case A_MM_PLACE2: case A_MM_REDUMP: mm_action(act); break;
	case A_MM_DELETE: mm_ask_delete(); break;
	}
}

/* ---- drawing ---- */
#include "darken_on.h"
static void gm_navy(cairo_t *cr, const char *t, double x, double y, double w, int align) { ui_text(cr, ui_font, t, x, y, w, align, LNK2, 1, false); }
static int gm_link(cairo_t *cr, const char *t, double x, double y, double w) {          /* blue underlined text; returns its width */
	int tw = ui_text(cr, ui_font, t, x, y, w, 0, LNK1, 1, false);
	cairo_set_source_rgb(cr, LNK1); cairo_rectangle(cr, x, y + 15, tw, 1); cairo_fill(cr);
	return tw;
}
static void gm_badge(cairo_t *cr, double x, double y, double v) {                      /* the blue base-score box */
	char t[16]; snprintf(t, sizeof t, "%.1f", v);
	rrect(cr, x + 0.5, y + 0.5, 30, 23, 4);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + 24);
	cairo_pattern_add_color_stop_rgb(g, 0, 70 / 255.0, 120 / 255.0, 170 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 98 / 255.0, 154 / 255.0, 200 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 78 / 255.0, 140 / 255.0, 195 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 168 / 255.0, 214 / 255.0, 240 / 255.0);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, 52 / 255.0, 92 / 255.0, 130 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	if (!ui_dark()) ui_text(cr, ui_font_bold, t, x + 1, y + 4, 30, 1, 0.1, 0.2, 0.35, 1, false); ui_text(cr, ui_font_bold, t, x, y + 3, 30, 1, 1, 1, 1, 1, false);
}
static cairo_surface_t *gm_png(const char *path) {                                     /* covers, kept */
	static struct { char p[600]; cairo_surface_t *s; } c[64]; static int n, next;
	for (int i = 0; i < n; i++) if (!strcmp(c[i].p, path)) return c[i].s;
	GdkPixbuf *pb = gdk_pixbuf_new_from_file(path, NULL); if (!pb) return NULL;
	cairo_surface_t *s = vt_surface_from_pixbuf(pb); g_object_unref(pb);
	int k = n < 64 ? n++ : (next++ % 64); if (c[k].s) cairo_surface_destroy(c[k].s);
	snprintf(c[k].p, sizeof c[k].p, "%s", path); c[k].s = s; return s;
}
static void gm_picture(cairo_t *cr, const char *name, double x, double y, double box) {  /* a game's icon scaled into a box */
	if (name[0] == '@') { blit_icon(cr, name + 1, x, y, (int)box); return; }
	cairo_surface_t *s = name[0] == '/' ? gm_png(name) : name[0] ? ui_icon_or_app(name, (int)box) : NULL;
	if (s) { double w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), k = box / fmax(w, h); cairo_save(cr); cairo_translate(cr, x + (box - w * k) / 2, y + (box - h * k) / 2); cairo_scale(cr, k, k); cairo_set_source_surface(cr, s, 0, 0); cairo_paint(cr); cairo_restore(cr); }
}
static void gm_name_lines(const char *name, double w, char *a, char *b, size_t n) {        /* a tile name on at most two lines */
	snprintf(a, n, "%s", name); b[0] = 0;
	if (ui_text_width(ui_font, a) <= w) return;
	for (int k = (int)strlen(a) - 1; k > 0; k--) if (a[k] == ' ') { char q[200]; snprintf(q, sizeof q, "%.*s", k, a); if (ui_text_width(ui_font, q) <= w) { snprintf(b, n, "%s", a + k + 1); a[k] = 0; return; } }
}

/* the columns' widths: Games Explorer's (read off the VM), or Memento's, which fit beside the picture pane */
static const double *gm_widths(bool details) {
	static const double wt[6] = { 80, 87, 113, 79, 83, 79 }, wd[6] = { 210, 100, 110, 150, 170, 80 };
	static const double mt[6] = { 80, 87, 80, 79, 58, 70 }, md[6] = { 230, 105, 72, 100, 58, 80 };
	return mm_mode ? (details ? md : mt) : (details ? wd : wt);
}
static void gm_headers(cairo_t *cr) {
	static const char *gnames[6] = { "Name", "Last played", "Product version", "Publisher", "Developer", "Rating" };
	const char *const *names = mm_mode ? mm_columns() : gnames;
	const double *wt = gm_widths(false), *wd = gm_widths(true);
	struct rect A = gm_area(); double hy = TOP_H + CB_H, right = A.w - (gm_maxscroll() > 0 ? SB_W : 0), x = 0;
	cairo_save(cr); cairo_rectangle(cr, 0, hy, right, HDR_H); cairo_clip(cr);
	for (int c = 0; c <= 6; c++) {
		double w = c == 6 ? fmax(right - x, 0) : (gm_details ? wd : wt)[c];
		bool sorted = c == gm_scol && c < 6, hot = gm_hdr_hot == c;
		if (w <= 0) break;
		if (ui_classic()) ui_button_frame(cr, x, hy, w, HDR_H, 0);   /* classic: raised header buttons */
		else {
		cairo_pattern_t *g = cairo_pattern_create_linear(0, hy, 0, hy + HDR_H);
		if (sorted) { cairo_pattern_add_color_stop_rgb(g, 0, 225 / 255.0, 241 / 255.0, 249 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 214 / 255.0, 234 / 255.0, 247 / 255.0); }
		else if (hot) { cairo_pattern_add_color_stop_rgb(g, 0, 235 / 255.0, 245 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 222 / 255.0, 237 / 255.0, 250 / 255.0); }
		else { cairo_pattern_add_color_stop_rgb(g, 0, 252 / 255.0, 252 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 241 / 255.0, 242 / 255.0, 244 / 255.0); }
		cairo_set_source(cr, g); cairo_rectangle(cr, x, hy, w, HDR_H - 1); cairo_fill(cr); cairo_pattern_destroy(g);
		if (sorted) { cairo_set_source_rgb(cr, 0.62, 0.80, 0.93); cairo_rectangle(cr, x, hy + HDR_H - 2, w, 1); cairo_fill(cr); }
		}
		if (!ui_classic()) { cairo_set_source_rgb(cr, 229 / 255.0, 229 / 255.0, 229 / 255.0); cairo_rectangle(cr, x + w - 1, hy + 2, 1, HDR_H - 5); cairo_fill(cr); }
		if (c < 6) ui_text(cr, ui_font, names[c], x + 6, hy + 3, w - 12, 0, 0, 0, 0, 1, false);
		else ui_text(cr, ui_font, "\xc2\xbb", x, hy + 3, w, 1, 0, 0, 0, 1, false);
		if (sorted) {
			cairo_set_source_rgb(cr, 0.42, 0.55, 0.72); double ax = x + w / 2;
			if (gm_asc) { cairo_move_to(cr, ax - 3, hy + 4); cairo_line_to(cr, ax + 3, hy + 4); cairo_line_to(cr, ax, hy + 1); }
			else { cairo_move_to(cr, ax - 3, hy + 2); cairo_line_to(cr, ax + 3, hy + 2); cairo_line_to(cr, ax, hy + 5); }
			cairo_close_path(cr); cairo_fill(cr);
		}
		x += w;
	}
	cairo_restore(cr);
	if (!ui_classic()) { cairo_set_source_rgb(cr, 213 / 255.0, 213 / 255.0, 213 / 255.0); cairo_rectangle(cr, 0, hy + HDR_H - 1, right, 1); cairo_fill(cr); }
}
static int gm_hdr_at(double x, double y) {
	const double *wt = gm_widths(false), *wd = gm_widths(true);
	double hy = TOP_H + CB_H, cx = 0; struct rect A = gm_area();
	if (y < hy || y >= hy + HDR_H || x >= A.w - (gm_maxscroll() > 0 ? SB_W : 0)) return -1;
	for (int c = 0; c < 6; c++) { double w = (gm_details ? wd : wt)[c]; if (x >= cx && x < cx + w) return c; cx += w; }
	return -1;
}

static void gm_draw_cells(cairo_t *cr) {
	struct rect A = gm_area();
	cairo_save(cr); cairo_rectangle(cr, A.x, A.y, A.w - SB_W, A.h); cairo_clip(cr);
	if (!gm_nvis) ui_text(cr, ui_font, search[0] ? "No items match your search." : mm_mode ? mm_empty_text() : "No games are installed.", A.x, A.y + 12, A.w - SB_W, 1, 0.15, 0.15, 0.15, 1, false);
	cairo_translate(cr, A.x, A.y - gm_scroll);
	const double *wd = gm_widths(true);
	for (int v = 0; v < gm_nvis; v++) {
		struct rect r = gm_cell(v);
		if (r.y + r.h < gm_scroll || r.y > gm_scroll + A.h) continue;
		struct game *g = &games[gm_vis[v]]; bool sel = v == gm_sel, hot = v == gm_hot;
		if (gm_details) {
			if (sel || hot) ui_glass_hover(cr, r.x + 1, r.y, r.w - 2, r.h, 3, sel ? 1 : 0);
			gm_picture(cr, g->icon, 5, r.y + 4, 16);
			char pl[40], rt[16]; snprintf(rt, sizeof rt, "%s", g->pegi ? (g->pegi == 3 ? "3+" : g->pegi == 12 ? "12+" : "") : "");
			const char *col[6] = { g->name, gm_when(g->played, pl, sizeof pl), g->ver, g->pub, g->dev, rt };
			char mb[48]; if (mm_mode) mm_row(g, col, mb, sizeof mb);
			double x = 0;
			for (int c = 0; c < 6; c++) { ui_text(cr, ui_font, col[c], x + (c ? 6 : 28), r.y + 3, wd[c] - (c ? 12 : 32), 0, 0, 0, 0, 1, false); x += wd[c]; }
			continue;
		}
		char a[200], b[200]; gm_name_lines(g->name, 98, a, b, sizeof a);
		double th = b[0] ? 131 : 116;                                   /* a two-line name makes the tile taller */
		if (sel || hot) ui_glass_hover(cr, r.x, r.y, 101, th, 3, sel ? 1 : 0);
		gm_picture(cr, g->icon, r.x + 2.5, r.y + 4, 96);
		ui_text(cr, ui_font, a, r.x, r.y + 99, 101, 1, 0, 0, 0, 1, false);
		if (b[0]) ui_text(cr, ui_font, b, r.x, r.y + 114, 101, 1, 0, 0, 0, 1, false);
		if (sel) { cairo_set_source_rgba(cr, 0, 0, 0, 0.75); cairo_set_line_width(cr, 1); static const double dash[2] = { 1, 1 }; cairo_set_dash(cr, dash, 2, 0); cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, 100, th - 1); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0); }
	}
	cairo_restore(cr);
	if (gm_maxscroll() > 0) { struct rect s = gm_sbr(); ui_scrollbar_v(cr, s.x, s.y, s.h, gm_sb_pos(), gm_sb_thumb(), false); }
}

static void gm_draw_side(cairo_t *cr) {
	if (mm_mode) { mm_draw_side(cr); return; }
	double x0 = G.w - GM_RP_W, top = TOP_H + CB_H + 1, cx = x0 + GM_RP_W / 2.0, tx = x0 + 5, tw = GM_RP_W - 8;
	set_light_bg(cr); cairo_rectangle(cr, x0, top, GM_RP_W, G.h - top - DET_H); cairo_fill(cr);
	cairo_save(cr); cairo_rectangle(cr, x0, top, GM_RP_W, G.h - top - DET_H); cairo_clip(cr);
	cairo_translate(cr, 0, TOP_H - 32);                              /* laid out for the 32 px address row */
	gm_link_r[0] = gm_link_r[1] = (struct rect){ 0, 0, 0, 0 };
	double ly, up;                                                   /* up: the text under the picture goes back up, a taller header must not push it out */
	struct game *g = gm_sel >= 0 && gm_sel < gm_nvis ? &games[gm_vis[gm_sel]] : NULL;
	if (!g) {
		cairo_surface_t *tr = icon("trophy", 256);
		if (tr) { cairo_save(cr); cairo_translate(cr, cx - 94.5, 125); cairo_scale(cr, 0.738, 0.738); ui_paint_best(cr, tr, 1); cairo_restore(cr); }
		up = TOP_H - 32; cairo_translate(cr, 0, -up);
		gm_navy(cr, "View your computer's Performance", tx, 379, tw, 0); gm_navy(cr, "Information:", tx, 394, tw, 0);
		ly = 412;
	} else {
		gm_picture(cr, g->icon, cx - 76, 68, 152);
		ui_text(cr, ui_font_bold, g->name, x0 + 4, 226, GM_RP_W - 8, 1, LNK1, 1, false);
		up = fmin(TOP_H - 32, 20); cairo_translate(cr, 0, -up);
		gm_navy(cr, "Check how well this game will", tx, 264, tw, 0); gm_navy(cr, "perform on your computer:", tx, 280, tw, 0);
		gm_navy(cr, "Game recommended rating:", tx, 305, 154, 2); gm_badge(cr, x0 + 164, 301, g->rec);
		gm_navy(cr, "Game required rating:", tx, 338, 150, 2); gm_badge(cr, x0 + 164, 335, g->req);
		ly = 364;
	}
	const struct winsat *ws = perf_ws();
	if (ws->ok) { gm_navy(cr, "Current system rating:", tx, ly + 4, 150, 0); gm_badge(cr, x0 + 164, ly, ws->base); gm_navy(cr, "For the subscores, open", tx, ly + 30, tw, 0); }
	else {
		gm_navy(cr, "This computer's Performance", tx, ly, tw, 0); gm_navy(cr, "Information is not created.", tx, ly + 15, tw, 0);
		gm_navy(cr, "Create Performance Information for", tx, ly + 30, tw, 0);
	}
	const char *before = ws->ok ? "" : "your computer with "; gm_navy(cr, before, tx, ly + 45, tw, 0);
	{ int w1 = ws->ok ? 0 : ui_text_width(ui_font, before); int lw = gm_link(cr, "Performance", tx + w1, ly + 45, tw - w1);
	  gm_link_r[0] = (struct rect){ tx + w1, ly + 45, lw, 16 };
	  int l2 = gm_link(cr, "Information and Tools", tx, ly + 60, tw); gm_navy(cr, ".", tx + l2, ly + 60, 10, 0);
	  gm_link_r[1] = (struct rect){ tx, ly + 60, l2, 16 }; }
	gm_link_r[0].y += TOP_H - 32 - up; gm_link_r[1].y += TOP_H - 32 - up;
	if (g) {
		double by = ly + 80;
		if (g->pegi) {
			char nm[16]; snprintf(nm, sizeof nm, "pegi%d", g->pegi); cairo_surface_t *pg = icon(nm, 0);
			if (pg) { cairo_set_source_surface(cr, pg, x0 + 9, by); cairo_paint(cr); }
			char t[16]; snprintf(t, sizeof t, "%d+", g->pegi); ui_text(cr, ui_font, t, x0 + 59, by + 1, 60, 0, LNK1, 1, false);
		} else if (g->norating) ui_text(cr, ui_font_bold, "No Rating Provided", tx, by + 4, tw, 0, LNK1, 1, false);
	}
	cairo_restore(cr);
}

static void gm_details_body(cairo_t *cr) {
	if (mm_mode) { mm_draw_details(cr); return; }
	double y = G.h - DET_H;
	det_bg(cr, y);
	struct game *g = gm_sel >= 0 && gm_sel < gm_nvis ? &games[gm_vis[gm_sel]] : NULL;
	if (!g) {
		draw_icon(cr, "trophy", 48, 5, y + 6);
		char t[40]; snprintf(t, sizeof t, "%d item%s", gm_nvis, gm_nvis == 1 ? "" : "s");
		ui_text(cr, ui_font, t, 82, y + 6, 300, 0, 0, 0, 0, 1, false);
		return;
	}
	gm_picture(cr, g->icon, 5, y + 6, 48);
	ui_text(cr, ui_font, g->name, 82, y + 6, 135, 0, 0, 0, 0, 1, false);
	const double lr = 217, vx = 223, vw = 120;
	struct { const char *label, *val; bool link; } rows[3] = { { "Publisher:", g->pub, g->pub_link }, { "Developer:", g->dev, g->dev_link }, { "Product version:", g->ver, false } };
	for (int i = 0; i < 3; i++) {
		if (!rows[i].val[0]) continue;
		ui_text(cr, ui_font, rows[i].label, lr - 140, y + 6 + 18 * i, 140, 2, 115 / 255.0, 115 / 255.0, 115 / 255.0, 1, false);
		if (rows[i].link) gm_link(cr, rows[i].val, vx, y + 6 + 18 * i, vw); else ui_text(cr, ui_font, rows[i].val, vx, y + 6 + 18 * i, vw, 0, 0, 0, 0, 1, false);
	}
	if (g->rel[0]) { ui_text(cr, ui_font, "Release date:", 330, y + 6, 100, 2, 115 / 255.0, 115 / 255.0, 115 / 255.0, 1, false); ui_text(cr, ui_font, g->rel, 436, y + 6, 100, 0, 0, 0, 0, 1, false); }
	else if (g->genre[0]) { ui_text(cr, ui_font, "Genre:", 393 - 80, y + 6, 80, 2, 115 / 255.0, 115 / 255.0, 115 / 255.0, 1, false); ui_text(cr, ui_font, g->genre, 399, y + 6, 160, 0, 0, 0, 0, 1, false); }
}
static void gm_draw_details(cairo_t *cr) {
	if (!det_pane) return;
	if (m48) ui_band_text(true);                                         /* build 5048: white on the band's colour */
	gm_details_body(cr);
	if (m48) ui_band_text(false);
}

#include "darken_off.h"
static void gm_draw_bar(cairo_t *cr) {
	double y = TOP_H; cmdbar_bg(cr);
	struct gbtn { const char *label, *icon; bool arrow; int act; } b[8]; int n = 0;
	b[n++] = (struct gbtn){ "Organize", "cb_organize", true, M_GM_ORG };
	b[n++] = (struct gbtn){ "Views", "cb_views", true, M_GM_VIEW };
	if (mm_mode) {                                                         /* Memento: Open (a disk), and Tools */
		if (mm_opens()) b[n++] = (struct gbtn){ "Open", "gm_play", false, M_GM_PLAY };
		if (mm_add_label()) b[n++] = (struct gbtn){ mm_add_label(), mm_add_icon(), false, M_GM_ADD };
		if (mm_exportable()) b[n++] = (struct gbtn){ "Export", "cb_email", false, M_GM_EXPORT };
		b[n++] = (struct gbtn){ "Tools", "gm_tools", true, M_GM_TOOLS };
	} else {
	if (gm_sel >= 0) { b[n++] = (struct gbtn){ "Play", "gm_play", true, M_GM_PLAY }; b[n++] = (struct gbtn){ "Community and Support", "gm_community", true, M_GM_COMM }; }
	b[n++] = (struct gbtn){ "Options", "gm_options", false, M_GM_OPTS };
	b[n++] = (struct gbtn){ "Tools", "gm_tools", true, M_GM_TOOLS };
	b[n++] = (struct gbtn){ "Parental Controls", "gm_parental", false, -1 };
	}
	double x = 14; gm_nbtn = 0; gm_play_arrow = (struct rect){ 0, 0, 0, 0 };
	for (int i = 0; i < n; i++) {
		char nm[40]; snprintf(nm, sizeof nm, "%s", b[i].icon);
		int tw = ui_text_width(ui_font, b[i].label);
		struct rect r = { x - 6, y + 3, tw + (b[i].arrow ? 52 : 34), 26 };
		gm_btn_r[gm_nbtn] = r; gm_btn_act[gm_nbtn++] = b[i].act;
		if (inr(r, px, py)) cb_hover(cr, r.x, r.y, r.w, r.h);
		draw_icon(cr, nm, 16, x + 1, y + 7);
		cb_text(cr, ui_font, b[i].label, x + 20, y + 6, tw + 8, 0);
		if (b[i].arrow) { cairo_set_source_rgb(cr, 1, 1, 1); double ax = x + 20 + tw + 8; cairo_move_to(cr, ax, y + 13); cairo_line_to(cr, ax + 7, y + 13); cairo_line_to(cr, ax + 3.5, y + 17); cairo_close_path(cr); cairo_fill(cr); }
		if (b[i].act == M_GM_PLAY) gm_play_arrow = (struct rect){ r.x + r.w - 24, r.y, 24, r.h };
		x += r.w;
	}
	r_help = (struct rect){ G.w - 26, y + 6, 18, 18 };
	cairo_new_path(cr); cairo_arc(cr, G.w - 17, y + 15, 8, 0, 2 * M_PI);
	cairo_pattern_t *hg = cairo_pattern_create_radial(G.w - 18, y + 11, 1, G.w - 17, y + 15, 9);
	cairo_pattern_add_color_stop_rgb(hg, 0, 0.55, 0.78, 1); cairo_pattern_add_color_stop_rgb(hg, 1, 0.08, 0.30, 0.72);
	cairo_set_source(cr, hg); cairo_fill_preserve(cr); cairo_pattern_destroy(hg);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.85); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	ui_text(cr, "Segoe UI Bold 9", "?", G.w - 26, y + 6, 18, 1, 1, 1, 1, 1, false);
}

#include "darken_on.h"
static void gm_draw_tip(cairo_t *cr) {                                  /* the yellow-grey tooltip with the game's details */
	if (gm_hot != gm_hot_last) { gm_hot_last = gm_hot; gm_hot_since = now_ms(); }
	if (gm_hot < 0 || now_ms() - gm_hot_since < 600 || gm_hot >= gm_nvis) return;
	struct game *g = &games[gm_vis[gm_hot]]; char l[4][160]; int n = 0, mw = 0;
	if (mm_mode) n = mm_tip(g, l);
	else {
	if (g->pub[0]) snprintf(l[n++], sizeof l[0], "Publisher: %s", g->pub);
	if (g->dev[0]) snprintf(l[n++], sizeof l[0], "Developer: %s", g->dev);
	if (g->ver[0]) snprintf(l[n++], sizeof l[0], "Product version: %s", g->ver);
	if (g->genre[0]) snprintf(l[n++], sizeof l[0], "Genre: %s", g->genre);
	}
	if (!n) return;
	for (int i = 0; i < n; i++) mw = (int)fmax(mw, ui_text_width(ui_font, l[i]));
	double w = mw + 16, h = n * 15 + 9, x = fmin(px + 12, G.w - w - 4), y = fmin(py + 20, G.h - h - 4);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.2); cairo_rectangle(cr, x + 2, y + 2, w, h); cairo_fill(cr);
	cairo_pattern_t *gr = cairo_pattern_create_linear(0, y, 0, y + h); cairo_pattern_add_color_stop_rgb(gr, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(gr, 1, 228 / 255.0, 229 / 255.0, 240 / 255.0);
	cairo_set_source(cr, gr); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); cairo_pattern_destroy(gr);
	cairo_set_source_rgb(cr, 118 / 255.0, 118 / 255.0, 118 / 255.0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_stroke(cr);
	for (int i = 0; i < n; i++) ui_text(cr, ui_font, l[i], x + 8, y + 4 + i * 15, w, 0, 76 / 255.0, 76 / 255.0, 76 / 255.0, 1, false);
}

static void draw_games(cairo_t *cr) {
	gm_clamp();
	set_light_bg(cr); cairo_paint(cr);
	gm_draw_cells(cr);
	gm_headers(cr);
	gm_draw_side(cr);
	gm_draw_details(cr);
	gm_draw_bar(cr);
	draw_top(cr);
	gm_draw_tip(cr);
}
#include "darken_off.h"

/* ---- input ---- */
static void gm_open_menu(int act, struct rect r) {
	if (act < 0) { wc_activate("wayhorn-explorer --users"); return; }                 /* Parental Controls: the accounts page */
	close_pops(0); menu_shift = 0; open_pop(act, G.xsurf, r, false, -1);
}
static void gm_motion(void) {
	if (gm_drag) {
		struct rect s = gm_sbr(); double m = gm_maxscroll();
		double pos = py - s.y - 16 - gm_drag_off; gm_scroll = fmin(m, fmax(0, pos / fmax(gm_sb_track() - gm_sb_thumb(), 1) * m)); return;
	}
	gm_hot = gm_at(px, py); gm_hdr_hot = gm_hdr_at(px, py);
}
static void gm_select(int v) { gm_sel = v; gm_show(v); }
static bool gm_button(uint32_t t, uint32_t button, bool down) {                     /* returns true when handled (always, in this mode) */
	if (button == BTN_RIGHT && down) {
		int v = gm_at(px, py); if (v >= 0) { gm_sel = v; if (!mm_mode || mm_connected() || games[gm_vis[v]].kind == 1) open_menu_at(M_GM_PLAY, px, py); } return true;
	}
	if (button != BTN_LEFT) return true;
	if (down) {
		focus = inr(r_search, px, py) ? F_SEARCH : F_LIST;
		struct rect s = gm_sbr();
		if (gm_maxscroll() > 0 && inr(s, px, py)) {
			double off = py - s.y, tp = 16 + gm_sb_pos(), th = gm_sb_thumb();
			if (off >= tp && off < tp + th) { gm_drag = 1; gm_drag_off = off - tp; }
			else if (off < 16) gm_scroll -= 40; else if (off >= s.h - 16) gm_scroll += 40;
			else gm_scroll += off < tp ? -(gm_area().h - 20) : gm_area().h - 20;
			gm_clamp(); return true;
		}
		int v = gm_at(px, py);
		if (v >= 0) {
			bool dbl = v == gm_last_i && t - gm_last_t < (uint32_t)ui_double_click_ms(); gm_last_i = v; gm_last_t = t;
			gm_sel = v;
			if (dbl) { gm_play(gm_vis[v]); gm_last_i = -1; }
		} else if (inr(gm_area(), px, py)) gm_sel = -1;
		return true;
	}
	gm_drag = 0;
	for (int i = 0; i < gm_nbtn; i++) if (inr(gm_btn_r[i], px, py)) {
		if (gm_btn_act[i] == M_GM_PLAY && (mm_mode || !inr(gm_play_arrow, px, py))) { gm_action(A_GM_PLAY); return true; }
		if (gm_btn_act[i] == M_GM_ADD) { gm_action(A_MM_ADD); return true; }
		if (gm_btn_act[i] == M_GM_EXPORT) { gm_action(A_MM_EXPORT); return true; }
		gm_open_menu(gm_btn_act[i], gm_btn_r[i]); return true;
	}
	if (inr(r_refresh, px, py)) { gm_load(); return true; }
	if (inr(gm_link_r[0], px, py) || inr(gm_link_r[1], px, py)) { wc_activate("wayhorn-explorer --performance"); return true; }
	int h = gm_hdr_at(px, py);
	if (h >= 0) { if (gm_scol == h) gm_asc = !gm_asc; else { gm_scol = h; gm_asc = true; } gm_refresh(); return true; }
	return true;
}
static bool gm_key(xkb_keysym_t sym, uint32_t key, bool ctrl) {
	if (ctrl && (sym == XKB_KEY_e || sym == XKB_KEY_f)) { focus = F_SEARCH; return true; }
	if (focus == F_SEARCH) {
		if (sym == XKB_KEY_Escape) { search[0] = 0; focus = F_LIST; gm_refresh(); }
		else if (sym == XKB_KEY_Return || sym == XKB_KEY_Down) focus = F_LIST;
		else { edit_key(search, sizeof search, sym, key); gm_refresh(); gm_scroll = 0; }
		return true;
	}
	int cur = gm_sel, c = gm_details ? 1 : gm_cols();
	switch (sym) {
	case XKB_KEY_Right: gm_select(cur < 0 ? 0 : fmin(gm_nvis - 1, cur + (gm_details ? 0 : 1))); break;
	case XKB_KEY_Left: gm_select(cur < 0 ? 0 : fmax(0, cur - (gm_details ? 0 : 1))); break;
	case XKB_KEY_Down: gm_select(cur < 0 ? 0 : fmin(gm_nvis - 1, cur + c)); break;
	case XKB_KEY_Up: gm_select(cur < 0 ? 0 : fmax(0, cur - c)); break;
	case XKB_KEY_Home: gm_select(0); break;
	case XKB_KEY_End: gm_select(gm_nvis - 1); break;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: if (cur >= 0 && cur < gm_nvis) gm_play(gm_vis[cur]); break;
	case XKB_KEY_Escape: gm_sel = -1; break;
	case XKB_KEY_F5: gm_load(); break;
	case XKB_KEY_Delete: if (mm_mode && mm_game_selected()) mm_ask_delete(); break;
	case XKB_KEY_BackSpace: if (mm_mode) mm_up(); break;
	case XKB_KEY_F2: if (mm_mode && mm_renamable()) mm_action(A_MM_RENAME); break;
	case XKB_KEY_Page_Down: gm_scroll += gm_area().h - 20; gm_clamp(); break;
	case XKB_KEY_Page_Up: gm_scroll -= gm_area().h - 20; gm_clamp(); break;
	default: break;
	}
	return true;
}

