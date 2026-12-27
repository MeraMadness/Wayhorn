/* wayhorn-personalize: hit testing, buffers, actions and the address bar's drop-downs.
 * Part of shell/personalize.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- hit testing ---------- */

static int hit(double x, double y) {
	if (has_bar() && y < TOP_H) {
		if (plp) for (int i = 0; i < 2; i++) { struct rect r = plex_btn(i); if (inr(x, y, r.x, r.y, r.w, r.h)) return 970 + i; }
		if (!plp && inr(x, y, 2, 1, plh ? 38 : 27, plh ? 49 : 27)) return 970;
		if (!plp && inr(x, y, plh ? 42 : 29, 1, 27, plh ? 49 : 27)) return 971;
		if (crumb_home.w > 0 && inr(x, y, crumb_home.x, crumb_home.y, crumb_home.w, crumb_home.h)) return 972;
	}
	if (page == PAGE_SOUND) return sound_hit(x, y);
	if (page == PAGE_APPEAR) return appear_hit(x, y);
	if (page == PAGE_EFFECTS) return effects_hit(x, y);
	if (page == PAGE_GLASS) return glass_hit(x, y);
	if (page == PAGE_MOUSE) return mouse_hit(x, y);
	if (page == PAGE_DISPLAY) return display_hit(x, y);
	if (page == PAGE_DISPKEEP) return displaykeep_hit(x, y);
	if (page == PAGE_DISPADV) return displayadv_hit(x, y);
	if (page == PAGE_ICONS || page == PAGE_DPI) return small_hit(x, y);
	if (page == PAGE_EASE) return ease_hit(x, y);
	if (page == PAGE_STYLE) return style_hit(x, y);
	if (page == PAGE_SAVER) {
		if (inr(x, y, W - 249, H - 34, 73, 23)) return 507;
		if (inr(x, y, W - 169, H - 34, 73, 23)) return 508;
		if (inr(x, y, W - 89, H - 34, 73, 23)) return 509;
		if (s_menu) { for (int i = 0; i < n_savers; i++) if (inr(x, y, 24, SV_COMBO_Y + 30 + i * 17, 199, 17)) return 520 + i; return s_menu ? 599 : -1; }
		if (inr(x, y, 24, SV_COMBO_Y + 6, 199, 23)) return 500;
		if (inr(x, y, 331, SV_COMBO_Y + 6, 86, 23)) return 502;
		if (inr(x, y, 97, SV_COMBO_Y + 39, 14, 10)) return 503;
		if (inr(x, y, 97, SV_COMBO_Y + 49.5, 14, 10)) return 504;
		if (inr(x, y, 188, SV_COMBO_Y + 40, 220, 18)) return 505;
		if (inr(x, y, 28, SV_COMBO_Y + 136, 160, 18)) return 506;
		return -1;
	}
	if (page == PAGE_TGRID && x >= NAV_W) return tgrid_hit(x, y);
	if (page == PAGE_MAIN || page == PAGE_TGRID) {
		if (page == PAGE_TGRID && tg_menu >= 0) return -1;
		if (inr(x, y, 24, TOP_H + 36, 165, 20)) return 100;
		if (inr(x, y, 24, TOP_H + 61, 165, 20)) return 101;
		if (inr(x, y, 24, TOP_H + 86, 165, 20)) return 104;
		if (inr(x, y, 24, TOP_H + 111, 165, 20)) return 105;
		if (inr(x, y, 24, H - 70, 165, 20)) return 102;
		if (inr(x, y, 24, H - 45, 165, 20)) return 103;
		for (int i = 0; page == PAGE_MAIN && i < N_LINKS; i++)
			if (inr(x, y, NAV_W + 57, TOP_H + 54 + link_y(i), 360, 20)) return i;
		return -1;
	}
	if (page == PAGE_COLOR) {
		if (inr(x, y, W - 169, H - 34, 73, 23)) return 201;
		if (inr(x, y, W - 89, H - 34, 73, 23)) return 202;
		for (int i = 0; i < 8; i++) if (inr(x, y, CX + i * SW_PITCH, SW_Y - 4, 66, 94)) return 400 + i;
		if (inr(x, y, CX, TOP_H + 194, 200, 18)) return 420;
		if (inr(x, y, TRK_X - 8, int_y() - 12, TRK_W + 16, 24)) return 430;
		if (inr(x, y, CX, mix_y(), 200, 20)) return 410;
		if (inr(x, y, CX, (c_mixer ? slider_y(2) : mix_y()) + 40, 330, 18)) return 411;   /* Open classic appearance properties */
		if (inr(x, y, CX, (c_mixer ? slider_y(2) : mix_y()) + 62, 230, 18)) return 412;   /* Advanced glass and taskbar settings */
		{ static const double dx[3] = { 0, 70, 140 }, dw[3] = { 60, 60, 190 };              /* dark mode: Light, Dark, Automatic */
		  for (int i = 0; i < 3; i++) if (inr(x, y, CX + 170 + dx[i], (c_mixer ? slider_y(2) : mix_y()) + 94, dw[i], 20)) return 413 + i; }
		if (c_mixer) for (int i = 0; i < 3; i++) if (inr(x, y, TRK_X - 8, slider_y(i) - 12, TRK_W + 16, 24)) return 431 + i;
		return -1;
	}
	if (page == PAGE_WALL && wm_menu >= 0) return wm_hit(x, y);
	double bx = GRID_X + 57, by = TOP_H + 92;
	if (inr(x, y, bx, by, 248, 22)) return 199;
	if (inr(x, y, bx + 260, by - 1, 77, 23)) return 200;
	if (!loc_open && location != 4 && location != 2) { if (inr(x, y, SA_X, by, 73, 23)) return 750; if (is_show(picks) && inr(x, y, SA_X + 79, by, 73, 23)) return 751; }
	if (inr(x, y, W - 169, H - 34, 73, 23)) return 201;
	if (inr(x, y, W - 89, H - 34, 73, 23)) return 202;
	if (every_open) { for (int k = 0; k < N_EVERY; k++) if (inr(x, y, EV_X, EV_Y - N_EVERY * 17 - 2 + k * 17, EV_W, 17)) return 720 + k; return 799; }
	if (is_show(picks)) { if (inr(x, y, EV_X, EV_Y, EV_W, 22)) return 740; if (inr(x, y, EV_X + EV_W + 12, EV_Y + 2, 70, 18)) return 741; }
	if (loc_open) { for (int k = 0; k < LOC_N; k++) if (inr(x, y, bx, by + 22 + k * 17, 248, 17)) return k >= 8 && k < 8 + n_folds && x > bx + 226 ? 760 + k : 700 + k; return 799; }
	for (int i = 0; i < 5; i++) if (inr(x, y, GRID_X + i * 113 - 4, GRID_Y + GRID_H + 36, 100, 56)) return 210 + i;
	if (inr(x, y, GRID_X, GRID_Y, GRID_W - 18, GRID_H)) {
		double ly = y - GRID_Y + scroll_px;
		for (int r_ = 0; r_ < n_prows; r_++) if (!prows[r_].hdr && ly >= prows[r_].y && ly < prows[r_].y + prows[r_].h) { int c = (int)((x - GRID_X - 4) / CELL_PW); if (c >= 0 && c < prows[r_].n) return 300 + prows[r_].first + c; }
	}
	return -1;
}

/* ---------- buffers ---------- */

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) {
	struct buf *buf = data;
	wl_buffer_destroy(b);
	munmap(buf->data, buf->size);
	free(buf);
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void redraw(void) {
	plp = plex_style();
	plh = plp || (!ui_classic() && !ui_dark() && ui_vstyle_part("explorer/back", NULL, NULL) != NULL);
	if (!G.configured) return;
	int stride = W * 4;
	size_t size = (size_t)stride * H;
	struct winbuf *kept = winbuf_get(G.shm, "wayhorn-personalize", W, H);
	void *data; struct wl_buffer *wb;
	if (kept) { data = kept->data; wb = kept->wb; }
	else {                                                              /* all three still held by the compositor: a one-off */
		int fd = memfd_create("wayhorn-personalize", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, size) < 0) return;
		data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
		wb = wl_shm_pool_create_buffer(pool, 0, W, H, stride, WL_SHM_FORMAT_ARGB8888);
		wl_shm_pool_destroy(pool);
		close(fd);
		struct buf *buf = calloc(1, sizeof *buf);
		buf->data = data; buf->size = size;
		wl_buffer_add_listener(wb, &buffer_listener, buf);
	}
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, W, H, stride);
	cairo_t *cr = cairo_create(cs);
	draw(cr);
	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);
	ui_glass_top(G.display, G.surface, has_bar() ? TOP_H : 0);       /* wayhorn-glass-v1: the address row (or 4074's header) is glass */
	wl_surface_attach(G.surface, wb, 0, 0);
	wl_surface_damage_buffer(G.surface, 0, 0, W, H);
	wl_surface_commit(G.surface);
}

/* ---------- actions ---------- */

static void run(const char *cmd) {
	if (fork() == 0) { setsid(); execlp("sh", "sh", "-c", cmd, (char *)NULL); _exit(127); }
}

/* the page opens on the folder of yours that the desktop's picture is in */
static void loc_from_picks(void) {
	char p[1000]; if (loc_open || !show_pic(picks, 0, p, sizeof p) || !strrchr(p, '/')) return;
	*strrchr(p, '/') = 0; int k = fold_find(p); if (k < 0) return;
	location = 5; loc_pick = 8 + k; snprintf(loc_dir, sizeof loc_dir, "%s", folds[k]);
}
static void goto_wall(void) {
	page = PAGE_WALL; every_open = false;
	picks[0] = 0; own_mons[0] = 0; wm_menu = -1; read_old(); d_load(); folds_read();
	loc_from_picks(); load_location();
	xdg_toplevel_set_title(G.top, "Desktop Background");
	nav_push();
}

static void goto_color(void) {
	page = PAGE_COLOR;
	app_read();
	xdg_toplevel_set_title(G.top, "Window Color and Appearance");
	nav_push();
}

static void slider_set(int id, double x) {
	double v = page == PAGE_GLASS ? (x - GL_TRK_X) / GL_TRK_W : (id >= 434 ? (x - TRK2_X) / TRK2_W : (x - TRK_X) / TRK_W);
	v = v < 0 ? 0 : v > 1 ? 1 : v;
	if (id == 434) c_wop = v; else if (id == 435) c_refl = v; else if (id == 436) c_sop = v; else if (id == 437) c_blur = v; else if (id == 438) c_sblur = v; else if (id == 439) c_bar = v;
	else if (id == 430) c_int = v;
	else { if (id == 431) c_h = v; else if (id == 432) c_s = v; else c_v = v; c_sel = -1; }
	app_write();
}

static void choose(int i) {                      /* for every monitor */
	selected = i; own_mons[0] = 0; pos_for = -1;
	picks[0] = 0; if (!vid_ext(wps[i].path)) lines_add(picks, wps[i].path);
	write_cfg(wps[i].path, pos_mode);          /* live preview: the wallpaper client reloads within a second */
}
static void pick_toggle(int i) {                 /* in or out of the slide show */
	if (vid_ext(wps[i].path)) { choose(i); return; }
	char *at = folder_line(picks, wps[i].path);
	if (at) {                                    /* out of a whole folder: its other pictures, one by one */
		char d[1000]; if (!lines_get(at, 0, d, sizeof d)) return;
		line_cut(at); char *nm[600]; int m = dir_pics(d, nm, 600);
		for (int k = 0; k < m; k++) { char p[1700]; snprintf(p, sizeof p, "%s%s", d, nm[k]); if (strcmp(p, wps[i].path) && strlen(p) < 1000 && !lines_find(picks, p)) lines_add(picks, p); free(nm[k]); }
		if (!picks[0]) lines_add(picks, wps[i].path);
	}
	else if ((at = lines_find(picks, wps[i].path))) { if (lines_n(picks) < 2) return; line_cut(at); }
	else if (!lines_add(picks, wps[i].path)) return;
	write_picks(pos_mode);
	selected = -1; char one[1000]; if (lines_n(picks) == 1 && lines_get(picks, 0, one, sizeof one)) for (int k = 0; k < n_wps; k++) if (!strcmp(wps[k].path, one)) selected = k;
}

static void pick_all(void) {                     /* the whole folder, with what comes into it later */
	char d[2][700], keep[SLIDES_LEN]; int n = loc_dirs(d); bool any = false; memcpy(keep, picks, sizeof keep);
	for (int i = 0; i < n_wps; i++) { char *at = lines_find(picks, wps[i].path); if (at) line_cut(at); }      /* the folder has them */
	for (int i = 0; i < n; i++) {
		char l[704], *one[1]; if (dir_pics(d[i], one, 1) < 1) continue;
		free(one[0]); snprintf(l, sizeof l, "%s/", d[i]);
		if (lines_find(picks, l) || lines_add(picks, l)) any = true;
	}
	if (!any) { memcpy(picks, keep, sizeof keep); return; }
	selected = -1; own_mons[0] = 0; pos_for = -1; write_picks(pos_mode);
}
static void pick_none(void) {                    /* back to one picture: the first of the show */
	char p[1000]; if (!show_pic(picks, 0, p, sizeof p)) return;
	picks[0] = 0; lines_add(picks, p); write_cfg(p, pos_mode);
	selected = -1; for (int k = 0; k < n_wps; k++) if (!strcmp(wps[k].path, p)) selected = k;
}
static void add_folder(void) {
	FILE *p = popen("wayhorn-dialog --file-selection --directory --title='Add a folder of pictures' 2>/dev/null", "r"); if (!p) return;
	char d[700] = ""; if (!fgets(d, sizeof d, p)) d[0] = 0;
	pclose(p); d[strcspn(d, "\r\n")] = 0;
	for (size_t n = strlen(d); n > 1 && d[n - 1] == '/'; ) d[--n] = 0;
	if (d[0] != '/' || !d[1]) return;
	int k = fold_find(d);
	if (k < 0) { if (n_folds >= MAXFOLD) return; k = n_folds++; snprintf(folds[k], sizeof folds[k], "%s", d); folds_write(); }
	location = 5; loc_pick = 8 + k; snprintf(loc_dir, sizeof loc_dir, "%s", d); load_location();
}
static void drop_folder(int k) {                 /* off the list; the folder itself is not touched */
	bool shown = location == 5 && !strcmp(loc_dir, folds[k]);
	for (int i = k; i + 1 < n_folds; i++) memcpy(folds[i], folds[i + 1], sizeof folds[i]);
	n_folds--; folds_write();
	if (shown) { location = loc_pick = 0; load_location(); } else if (loc_pick > 8 + k) loc_pick--;
}
static void browse(void) {
	FILE *p = popen("wayhorn-dialog --file-selection --title='Browse' --file-filter='Pictures | *.jpg *.jpeg *.png' 2>/dev/null", "r");
	if (!p) return;
	char path[900] = "";
	if (fgets(path, sizeof path, p)) {
		path[strcspn(path, "\r\n")] = 0;
		if (path[0]) { add_wp(path); if (n_wps) choose(n_wps - 1); }
	}
	pclose(p);
}

/* ---------- the address bar's drop-downs ----------
 * As in Vista the arrow before a crumb lists what is below the crumb to its left; the first one lists the top level. */
struct ddi { char label[96], cmd[300]; int link; bool en, cur; };
static struct ddi dd[40];
static void dd_add(const char *label, const char *cmd, int link, bool en) {
	if (dd_n >= 40) return;
	struct ddi *d = &dd[dd_n++]; snprintf(d->label, sizeof d->label, "%s", label); snprintf(d->cmd, sizeof d->cmd, "%s", cmd); d->link = link; d->en = en; d->cur = false;
}
static void dd_open(int ai) {
	dd_n = 0; dd_scroll = 0;
	if (ai == 0) {
		struct passwd *pw = getpwuid(getuid()); char nm[64] = "Home"; if (pw) { snprintf(nm, sizeof nm, "%s", pw->pw_name); nm[0] = toupper((unsigned char)nm[0]); }
		dd_add("Desktop", "wayhorn-explorer ~/Desktop", -1, true); dd_add(nm, "wayhorn-explorer ~", -1, true); dd_add("Computer", "wayhorn-explorer computer:", -1, true);
		dd_add("Control Panel", "wayhorn-explorer --controlpanel", -1, true); dd_add("Recycle Bin", "wayhorn-explorer ~/.local/share/Trash/files", -1, true);
	} else if (ai <= pc_np) {
		const char *pl = pc_parts[ai - 1];
		if (!strcmp(pl, "Control Panel")) { for (int i = 0; i < N_CPAPPS; i++) dd_add(cpapps[i].label, cpapps[i].cmd ? cpapps[i].cmd : "", -1, cpapps[i].cmd != NULL); }
		else if (!strcmp(pl, "Personalization")) { for (int i = 0; i < N_LINKS; i++) dd_add(links[i].title, "", i, links[i].cmd != NULL); }
		else if (!strcmp(pl, "Ease of Access")) dd_add("Ease of Access Center", "wayhorn-personalize --page ease", -1, true);
	}
	for (int i = 0; i < dd_n; i++) dd[i].cur = ai < pc_np && !strcmp(dd[i].label, pc_parts[ai]);
	dd_for = dd_n ? ai : -1;
}
static struct rect dd_rect(int *vis) {
	struct rect a = pc_arrow[dd_for >= 0 ? dd_for : 0];
	double w = 130; for (int i = 0; i < dd_n; i++) w = fmax(w, ui_text_width(dd[i].cur ? ui_font_bold : PFONT, dd[i].label) + 66);
	double y = a.y + a.h + 1; int fit = (int)((H - y - 8) / 22); if (fit < 1) fit = 1;
	*vis = dd_n < fit ? dd_n : fit;
	return (struct rect){ fmin(a.x, W - w - 4), y, w, *vis * 22 + 6 };
}
static void dd_draw(cairo_t *cr) {
	int vis; struct rect r = dd_rect(&vis);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.18); cairo_rectangle(cr, r.x + 2, r.y + 2, r.w, r.h); cairo_fill(cr);
	cairo_set_source_rgb(cr, 150 / 255.0, 150 / 255.0, 150 / 255.0); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr);
	ui_set_face(cr); cairo_rectangle(cr, r.x + 1, r.y + 1, r.w - 2, r.h - 2); cairo_fill(cr);
	cairo_set_source_rgb(cr, 227 / 255.0, 227 / 255.0, 227 / 255.0); cairo_rectangle(cr, r.x + 28, r.y + 2, 1, r.h - 4); cairo_fill(cr);          /* the gutter line */
	for (int k = 0; k < vis; k++) {
		int i = dd_scroll + k; double ry = r.y + 3 + k * 22;
		bool hot = dd[i].en && inr(px, py, r.x + 2, ry, r.w - 4, 22);
		if (hot) ui_glass_hover(cr, r.x + 2, ry, r.w - 4, 22, 2, 0);
		double g = dd[i].en ? 0 : 0.55;
		ui_text(cr, dd[i].cur ? ui_font_bold : PFONT, dd[i].label, r.x + 36, ry + 3, r.w - 44, 0, g, g, g, 1, false);
	}
	if (dd_scroll > 0) { cairo_set_source_rgb(cr, 0.3, 0.3, 0.3); cairo_move_to(cr, r.x + r.w - 14, r.y + 8); cairo_line_to(cr, r.x + r.w - 8, r.y + 8); cairo_line_to(cr, r.x + r.w - 11, r.y + 4); cairo_fill(cr); }
	if (dd_scroll + vis < dd_n) { cairo_set_source_rgb(cr, 0.3, 0.3, 0.3); cairo_move_to(cr, r.x + r.w - 14, r.y + r.h - 8); cairo_line_to(cr, r.x + r.w - 8, r.y + r.h - 8); cairo_line_to(cr, r.x + r.w - 11, r.y + r.h - 4); cairo_fill(cr); }
}
static void activate_link(int h) {
	if (!links[h].cmd) snprintf(note, sizeof note, "%s is not available yet.", links[h].title);
	else if (!strcmp(links[h].cmd, "@wall")) goto_wall();
	else if (!strcmp(links[h].cmd, "@color")) goto_color();
	else if (!strcmp(links[h].cmd, "@theme")) goto_tgrid();
	else { note[0] = 0; run(links[h].cmd); }
}
static void dd_click(void) {
	int vis; struct rect r = dd_rect(&vis);
	int pick = -1;
	if (inr(px, py, r.x, r.y, r.w, r.h)) { int k = (int)((py - r.y - 3) / 22); if (k >= 0 && k < vis && dd[dd_scroll + k].en) pick = dd_scroll + k; }
	if (pick < 0 && inr(px, py, r.x, r.y, r.w, r.h)) return;           /* a click on a disabled row or the border keeps the menu open */
	dd_for = -1;
	if (pick < 0) return;
	if (dd[pick].link >= 0) activate_link(dd[pick].link);
	else if (!strcmp(dd[pick].cmd, "@system")) run("wayhorn-explorer --system");
	else if (dd[pick].cmd[0]) run(dd[pick].cmd);
}

/* OK and Cancel of a page: back to the Theme page when it was opened there, else the window closes */
static void page_done(void) { if (nav_can_back() && nav_pg[nav_pos - 1] == PAGE_TGRID) nav_back(); else G.running = false; }
static void click(void) {
	if (dd_for >= 0) { dd_click(); return; }
	if (has_bar() && py < TOP_H) {
		for (int i = 0; i < 6; i++) if (pc_arrow[i].w > 0 && inr(px, py, pc_arrow[i].x, pc_arrow[i].y, pc_arrow[i].w, pc_arrow[i].h)) { dd_open(i); return; }
		if (pc_cp.w > 0 && inr(px, py, pc_cp.x, pc_cp.y, pc_cp.w, pc_cp.h)) { run("wayhorn-explorer --controlpanel"); return; }          /* "Control Panel" leads to the Control Panel */
	}
	int h = hit(px, py);
	if (h == 970) { nav_back(); return; }
	if (h == 971) { nav_fwd(); return; }
	if (h == 972) { nav_home(); return; }
	if (page == PAGE_SAVER) {
		if (s_menu) {
			s_menu = false;
			if (h >= 520 && h < 520 + n_savers) { snprintf(s_saver, sizeof s_saver, "%s", savers[h - 520].id); s_dirty = true; s_t0 = mono(); }
			return;
		}
		if (h == 500) s_menu = true;
		else if (h == 502) { char c[96]; snprintf(c, sizeof c, "wayhorn-screensaver --preview %s", s_saver); run(c); }
		else if (h == 503 && s_wait < 999) { s_wait++; s_dirty = true; }
		else if (h == 504 && s_wait > 1) { s_wait--; s_dirty = true; }
		else if (h == 505) { s_logon = !s_logon; s_dirty = true; }
		else if (h == 506) run("kcmshell6 kcm_powerdevilprofilesconfig || systemsettings kcm_powerdevilprofilesconfig || gnome-control-center power");
		else if (h == 507) { ss_write(); G.running = false; }
		else if (h == 508) G.running = false;
		else if (h == 509 && s_dirty) ss_write();
		return;
	}
	if (page == PAGE_SOUND) { sound_click(h); return; }
	if (page == PAGE_APPEAR) { appear_click(h); return; }
	if (page == PAGE_EFFECTS) { effects_click(h); return; }
	if (page == PAGE_GLASS) { glass_click(h, px); return; }
	if (page == PAGE_MOUSE) { mouse_click(h); return; }
	if (page == PAGE_DISPLAY) { display_click(h); return; }
	if (page == PAGE_DISPKEEP) { displaykeep_click(h); return; }
	if (page == PAGE_DISPADV) { displayadv_click(h); return; }
	if (page == PAGE_ICONS || page == PAGE_DPI) { small_click(h); return; }
	if (page == PAGE_EASE) { ease_click(h); return; }
	if (page == PAGE_STYLE) { style_click(h); return; }
	if (page == PAGE_TGRID && (h < 100 || h > 105)) { tgrid_click(h); return; }
	if (page == PAGE_MAIN || page == PAGE_TGRID) {
		if (h == 100) run("wayhorn-personalize --page icons");
		else if (h == 101) run("wayhorn-uac --message 'DPI Scaling Control Panel' --program 'Microsoft Windows' | grep -q OK && wayhorn-personalize --page dpi");
		else if (h == 102) run("wayhorn-taskprops");
		else if (h == 103) run("wayhorn-personalize --page ease");
		else if (h == 104) run("wayhorn-personalize --page style");
		else if (h == 105) run("wayhorn-explorer --userpicture");
		else if (h >= 0 && h < N_LINKS) {
			activate_link(h);
		}
		return;
	}
	if (page == PAGE_COLOR) {
		if (h >= 400 && h < 408) { c_sel = h - 400; c_h = presets[c_sel].h; c_s = presets[c_sel].s; c_v = presets[c_sel].v; app_write(); }
		else if (h == 420) { c_transp = !c_transp; app_write(); }
		else if (h == 410) c_mixer = !c_mixer;
		else if (h == 411) run("wayhorn-personalize --page appearance");
		else if (h == 412) run("wayhorn-personalize --page glass");
		else if (h >= 413 && h <= 415) { c_dark = h - 413; app_write(); }   /* at once: Explorer redraws in the new mode */
		else if (h >= 430 && h <= 433) { c_drag = h; slider_set(h, px); }
		else if (h == 201) page_done();
		else if (h == 202) { app_restore(); page_done(); }
		return;
	}
	if (wm_menu >= 0) { wm_click(h); return; }
	if (every_open) { every_open = false; if (h >= 720 && h < 720 + N_EVERY) { pick_every = every[h - 720].s; write_picks(pos_mode); } return; }
	if (h == 740) { every_open = true; return; }
	if (h == 741) { pick_shuffle = !pick_shuffle; write_picks(pos_mode); return; }
	if (h == 750) { pick_all(); return; }
	if (h == 751) { pick_none(); return; }
	if (loc_open && h >= 768 && h < 768 + n_folds) { loc_open = false; drop_folder(h - 768); return; }
	if (loc_open && h >= 708 && h < 708 + n_folds) { loc_open = false; loc_pick = h - 700; location = 5; snprintf(loc_dir, sizeof loc_dir, "%s", folds[h - 708]); load_location(); return; }
	if (loc_open && h == 708 + n_folds && n_folds < MAXFOLD) { loc_open = false; add_folder(); return; }
	if (loc_open) { loc_open = false; if (h >= 700 && h < 708) { static const int map[8] = { 0, 4, 4, 4, 1, 1, 1, 3 }; loc_pick = h - 700; int nl = map[h - 700]; if (nl != location || nl > 1) { location = nl == 3 ? 2 : nl; load_location(); } } return; }
	if (h == 199) { loc_open = true; loc_hover = -1; }
	else if (h == 200) browse();
	else if (h == 201) page_done();                             /* OK keeps what the preview already applied */
	else if (h == 202) { restore_old(); page_done(); }
	else if (h >= 210 && h <= 214 && pos_for >= 0) wm_position(h - 210);
	else if (h >= 210 && h <= 214) { pos_mode = h - 210; if (is_show(picks)) write_picks(pos_mode); else if (selected >= 0) write_cfg(wps[selected].path, pos_mode); }
	else if (h >= 300) { if (ctrl_held() || wp_tick_hit(h - 300, px, py)) pick_toggle(h - 300); else choose(h - 300); }
}

