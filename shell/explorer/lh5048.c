/* build 5048's Explorer (April 2005; measured in the VM): on the silver frame a pill with Back and Forward, the address box, "Type to
 * Search" and the lens; then a line of menus and a line of tasks, both the colour of what the folder holds (Rebar classes of the
 * style: steel, indigo for documents, blue for music...), and the details in the same colour at the bottom. The pictures come
 * from the style (tools/msstyles-import.py: explorer/travel, explorer/travel_glyph, explorer/band_*). */
static const char *band48_name(void) {
	if (games_mode) return "explorer/band_game";
	if (computer || cp_mode || system_mode || welcome_mode || printers || recent || in_trash()) return "explorer/band_default";
	static const struct { GUserDirectory d; const char *b; } k[] = { { G_USER_DIRECTORY_MUSIC, "explorer/band_music" }, { G_USER_DIRECTORY_PICTURES, "explorer/band_picture" }, { G_USER_DIRECTORY_VIDEOS, "explorer/band_video" } };
	for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
		const char *d = g_get_user_special_dir(k[i].d); size_t n = d ? strlen(d) : 0;
		if (n && strcmp(d, g_get_home_dir()) && !strncmp(cwd, d, n) && (!cwd[n] || cwd[n] == '/')) return k[i].b;
	}
	return "explorer/band_document";
}
static void band48(cairo_t *cr, double x, double y, double w, double h) {
	int m[4], n; cairo_surface_t *s = ui_vstyle_part(band48_name(), m, &n);
	if (!s) s = ui_vstyle_part("explorer/band_default", m, &n);
	if (!s) { cairo_set_source_rgb(cr, 110 / 255.0, 115 / 255.0, 124 / 255.0); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); return; }
	ui_vstyle_draw(cr, s, m, n, 0, x, y, w, h, 1);
}
static void half48(cairo_t *cr, const char *part, int state, int half, double x, double y) {      /* one of the two arrows of a state */
	int m[4], n; cairo_surface_t *s = ui_vstyle_part(part, m, &n); if (!s) return;
	int fh = cairo_image_surface_get_height(s) / (n > 0 ? n : 1), hw = cairo_image_surface_get_width(s) / 2; if (state >= n) state = 0;
	cairo_save(cr); cairo_rectangle(cr, x + half * hw, y, hw, fh); cairo_clip(cr); cairo_set_source_surface(cr, s, x, y - state * fh); cairo_paint(cr); cairo_restore(cr);
}
static void drop48(cairo_t *cr, double x, double y) { cairo_set_source_rgb(cr, 0, 2 / 255.0, 92 / 255.0); cairo_new_path(cr); cairo_move_to(cr, x, y); cairo_line_to(cr, x + 7, y); cairo_line_to(cr, x + 3.5, y + 4); cairo_close_path(cr); cairo_fill(cr); }
static void box48(cairo_t *cr, struct rect r, bool white) {
	if (white) cairo_set_source_rgb(cr, 1, 1, 1); else cairo_set_source_rgba(cr, 1, 1, 1, 0.12);
	cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr);
	cairo_set_source_rgb(cr, 130 / 255.0, 135 / 255.0, 144 / 255.0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1); cairo_stroke(cr);
}
static void hot48(cairo_t *cr, struct rect r) { cairo_set_source_rgba(cr, 1, 1, 1, 0.45); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr); }
static void draw_top_48(cairo_t *cr) {
	const int W = G.w; const double navy = 92 / 255.0;
	cairo_save(cr); cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_rectangle(cr, 0, 0, W, TOP_H); cairo_fill(cr); cairo_restore(cr);
	cairo_set_source_rgb(cr, 129 / 255.0, 131 / 255.0, 132 / 255.0); cairo_rectangle(cr, 0, TOP_H - 1, W, 1); cairo_fill(cr);
	r_refresh = r_lhstar = r_lens = (struct rect){ 0, 0, 0, 0 };
	memset(crumb_arrow, 0, sizeof crumb_arrow);
	/* the pill, with the arrows that have somewhere to go; the grey Back when there is none */
	r_back = (struct rect){ 5, 0, 23, 26 }; r_fwd = (struct rect){ 28, 0, 22, 26 }; r_recent = (struct rect){ 53, 2, 13, 22 };
	bool cb = can_back(), cf = can_fwd();
	lh_state_pic(cr, "explorer/travel", cb || cf ? (inr(r_recent, px, py) ? 1 : 0) : 2, 4, -1);
	{ bool h = cb && inr(r_back, px, py); half48(cr, "explorer/travel_glyph", !cb ? 2 : h && mouse_down ? 3 : h ? 1 : 0, 0, 9, 1); }
	if (cf) { bool h = inr(r_fwd, px, py); half48(cr, "explorer/travel_glyph", h && mouse_down ? 3 : h ? 1 : 0, 1, 9, 1); }
	/* the address: the folder's icon on white, the parts of the path, each with the arrow that lists what it holds */
	double bx = 84, sw = W > 620 ? 119 : 90, sx = W - 34 - sw, bw = sx - 17 - bx;
	r_addr = (struct rect){ bx, 1, bw, 24 };
	box48(cr, r_addr, focus == F_ADDR);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, bx + 1, 2, 19, 22); cairo_fill(cr);
	draw_icon(cr, getenv("WAYHORN_ROOT") ? "shield" : games_mode ? "trophy" : cp_mode ? "controlpanel" : welcome_mode ? "welcomei" : system_mode || computer || !strcmp(cwd, "/") ? "computer" : recent ? "recent" : folder_icon_for(cwd), 16, bx + 2, 5);
	r_addr_drop = (struct rect){ bx + bw - 17, 3, 15, 20 };
	if (focus == F_ADDR) {
		if (addr_sel) { int tw = ui_text_width(ui_font, addr); cairo_set_source_rgba(cr, 0.20, 0.45, 0.80, 0.9); cairo_rectangle(cr, bx + 30, 5, fmin(tw + 2, bw - 52), 16); cairo_fill(cr); ui_text(cr, ui_font, addr, bx + 30, 5, bw - 52, 0, 1, 1, 1, 1, false); }
		else edit_text(cr, (struct rect){ bx + 24, 2, bw - 44, 22 }, addr, true, 1);
	} else {
		build_crumbs();
		double avail = bw - 38 - 22, total = 0;
		for (int i = 0; i < n_crumbs; i++) { crumbs[i].r = crumb_arrow[i] = (struct rect){ 0, 0, 0, 0 }; total += ui_text_width(ui_font, crumbs[i].label) + 30; }
		int first = 0;
		while (first < n_crumbs - 1 && total > avail) { total -= ui_text_width(ui_font, crumbs[first].label) + 30; first++; }
		double tx = bx + 22;
		for (int i = first; i < n_crumbs; i++) {
			int tw = ui_text_width(ui_font, crumbs[i].label);
			crumb_arrow[i] = (struct rect){ tx, 2, 15, 22 };
			if (inr(crumb_arrow[i], px, py)) hot48(cr, crumb_arrow[i]);
			drop48(cr, tx + 4, 11);
			tx += 20;
			crumbs[i].r = (struct rect){ tx - 4, 2, fmin(tw + 8, bx + bw - 18 - tx), 22 };
			if (inr(crumbs[i].r, px, py)) hot48(cr, crumbs[i].r);
			ui_text(cr, ui_font, crumbs[i].label, tx, 5, fmax(10, fmin(tw + 4, bx + bw - 20 - tx)), 0, 0, 0, navy, 1, false);
			tx += tw + 6;
		}
	}
	{ struct rect r = r_addr_drop; bool h = inr(r, px, py);                      /* the button at the right end: a small V */
	  cairo_pattern_t *g = cairo_pattern_create_linear(0, r.y, 0, r.y + r.h); cairo_pattern_add_color_stop_rgb(g, 0, h ? 1 : 0.95, h ? 1 : 0.95, h ? 1 : 0.96); cairo_pattern_add_color_stop_rgb(g, 1, 0.80, 0.81, 0.83);
	  cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1); cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); cairo_set_source_rgb(cr, 0.51, 0.53, 0.56); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	  cairo_set_source_rgb(cr, 77 / 255.0, 97 / 255.0, 133 / 255.0); cairo_set_line_width(cr, 2); cairo_move_to(cr, r.x + 4, r.y + 8); cairo_line_to(cr, r.x + 7.5, r.y + 11.5); cairo_line_to(cr, r.x + 11, r.y + 8); cairo_stroke(cr); }
	/* the search box and its lens */
	r_search = (struct rect){ sx, 1, sw, 24 };
	box48(cr, r_search, true);
	if (search[0] || focus == F_SEARCH) edit_text(cr, (struct rect){ sx + 1, 2, sw - 2, 22 }, search, focus == F_SEARCH, 1);
	else ui_text(cr, ui_font, "Type to Search", sx + 6, 5, sw - 8, 0, 0, 0, navy, 1, false);
	r_lens = (struct rect){ W - 28, 1, 24, 24 };
	if (inr(r_lens, px, py)) hot48(cr, r_lens);
	cairo_new_path(cr); cairo_arc(cr, W - 18, 11, 5, 0, 2 * M_PI); cairo_set_source_rgb(cr, 0.86, 0.95, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0, 0.01, navy); cairo_set_line_width(cr, 1.4); cairo_stroke(cr);
	cairo_set_line_width(cr, 2.6); cairo_move_to(cr, W - 14, 15); cairo_line_to(cr, W - 9.5, 19.5); cairo_stroke(cr);
}

static void draw_cmdbar_48(cairo_t *cr) {
	double x0 = TREE_COL, y = TOP_H, W = G.w - x0;
	band48(cr, x0, y, W, 25); band48(cr, x0, y + 25, W, CB_H - 25);
	r_org = r_views = r_help = (struct rect){ 0, 0, 0, 0 };
	static const char *ml[5] = { "&File", "&Edit", "&View", "&Tools", "&Help" };
	double x = x0 + 14;
	for (int i = 0; i < 5; i++) {
		char pl[16]; int tw = ui_text_width(ui_font, ui_strip_mn(ml[i], pl, sizeof pl)), m[4], n;
		r_lhmenu[i] = (struct rect){ x - 9, y + 1, tw + 18, 23 };
		if (inr(r_lhmenu[i], px, py)) { cairo_surface_t *s = ui_vstyle_part("explorer/menubutton", m, &n); struct rect r = r_lhmenu[i]; if (s) ui_vstyle_draw(cr, s, m, n, mouse_down ? 3 : 1, r.x, r.y, r.w, r.h, 1); }
		ui_text_mn(cr, ui_font, ml[i], x, y + 4, tw + 8, 0, 1, 1, 1, 1, false);
		x += tw + 25;
	}
	/* the tasks: for the folder or what is selected */
	struct entry *one = only_selected_fwd(); const char *cl[5]; int ca[5], nc = 0; n_ctx = 0;
	if (in_trash()) { cl[nc] = "Empty the Recycle Bin"; ca[nc++] = A_EMPTYBIN; if (n_ents) { cl[nc] = "Restore all items"; ca[nc++] = A_RESTORE_ALL; } }
	else if (computer) {
		cl[nc] = "View system information"; ca[nc++] = A_SYSPROPS;
		if (cmd_exists(uninstall_cmds)) { cl[nc] = "Add or remove programs"; ca[nc++] = A_UNINSTALL; }
		if (drive_sel >= 0 && drives[drive_sel].removable) { cl[nc] = "Eject"; ca[nc++] = A_DRV_EJECT; }
	} else if (bn_view_dev()) { cl[nc] = "Burn to disc"; ca[nc++] = A_BURN; }
	else if (one && !one->dir && !chooser) { cl[nc] = "Open"; ca[nc++] = A_OPEN; if (arcfs_is_archive(one->name)) { cl[nc] = "Extract all files"; ca[nc++] = A_EXTRACT_ALL; } if (!strcmp(one->icon, "image")) { cl[nc] = "Print"; ca[nc++] = A_PRINT; } }
	if (image_count() > 0 && !chooser && !computer) { cl[nc] = "Slide Show"; ca[nc++] = A_SLIDE; }
	if (!nc && !printers && !recent) { cl[nc] = "New Folder"; ca[nc++] = A_NEWFOLDER; }
	x = x0 + 9;
	for (int i = 0; i < nc; i++) {
		int tw = ui_text_width("Segoe UI 8", cl[i]); struct rect r = { x - 4, y + 26, tw + 8, 20 };
		if (r.x + r.w > G.w) break;
		r_ctx[n_ctx] = r; ctx_act[n_ctx++] = ca[i];
		if (inr(r, px, py)) { cairo_set_source_rgba(cr, 1, 1, 1, 0.22); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr); }
		ui_text(cr, "Segoe UI 8", cl[i], x, y + 28, tw + 8, 0, 1, 1, 1, 1, false);
		x += tw + 18;
	}
}

static void draw_details_48(cairo_t *cr) {
	double y = G.h - DET_H; char name[300], v[3][120]; const char *l[3] = { "", "", "" }, *ic; int ns = 0, nl = 0; double bytes = 0; struct entry *one = NULL;
	const double x0 = TREE_COL;
	band48(cr, x0, y, G.w - x0, DET_H);
	for (int i = 0; i < n_ents && !computer; i++) if (ents[i].sel) { ns++; one = &ents[i]; if (!one->dir) bytes += one->size; }
	if (computer && drive_sel >= 0 && drive_sel < n_drives) {
		struct drive *d = &drives[drive_sel]; snprintf(name, sizeof name, "%s", d->name); ic = d->icon;
		l[nl] = "Type"; snprintf(v[nl++], sizeof v[0], "%s", d->type);
		if (!d->nosize) { l[nl] = "Free Space"; fmt_size(d->avail, v[nl++], sizeof v[0]); l[nl] = "Total Size"; fmt_size(d->total, v[nl++], sizeof v[0]); }
	} else if (ns == 1) {
		snprintf(name, sizeof name, "%s", shown_name(one)); ic = one->icon;
		l[nl] = "Type"; snprintf(v[nl++], sizeof v[0], "%s", one->type ? one->type : "");
		struct tm tm; localtime_r(&one->mtime, &tm); l[nl] = "Date Modified"; strftime(v[nl++], sizeof v[0], "%x %H:%M", &tm);
		if (!one->dir) { l[nl] = "Size"; fmt_size(one->size, v[nl++], sizeof v[0]); }
	} else {
		int all = computer ? n_drives : n_vis;
		if (ns) snprintf(name, sizeof name, "%d items selected", ns); else snprintf(name, sizeof name, "%d item%s", all, all == 1 ? "" : "s");
		if (!ns) for (int i = 0; i < n_ents && !computer; i++) if (!ents[i].dir) bytes += ents[i].size;
		ic = computer ? "computer" : folder_icon_for(cwd);
		if (computer) { l[nl] = "Computer Name"; snprintf(v[nl++], sizeof v[0], "%s", pc_host); l[nl] = "Memory"; snprintf(v[nl++], sizeof v[0], "%.2f GB", pc_mem); }
		else { l[nl] = "Number of Files"; snprintf(v[nl++], sizeof v[0], "%d", ns ? ns : all); l[nl] = "Size"; if (bytes > 0) fmt_size(bytes, v[nl++], sizeof v[0]); else snprintf(v[nl++], sizeof v[0], "Unknown"); }
	}
	blit_icon(cr, ic, x0 + 8, y + 6, 56);
	int nw = ui_text_width("Arial 11", name); double lx = x0 + fmin(fmax(84 + nw + 20, 170), (G.w - x0) * 0.5);
	ui_text(cr, "Arial 11", name, x0 + 84, y + 24, lx - x0 - 90, 0, 1, 1, 1, 1, false);
	for (int i = 0; i < nl; i++) {
		char t[60]; snprintf(t, sizeof t, "%s :", l[i]);
		ui_text(cr, "Arial 7", t, lx, y + 6 + i * 20, 90, 2, 0.93, 0.94, 0.96, 1, false);
		ui_text(cr, "Arial 7", v[i], lx + 97, y + 6 + i * 20, G.w - lx - 100, 0, 1, 1, 1, 1, false);
	}
}
