/* wayhorn-explorer: keyboard and pointer input.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) {
			if (xkb_st) xkb_state_unref(xkb_st);
			if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0);
			xkb_st = xkb_state_new(xkb_map);
			munmap(map, size);
		}
	}
	close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)sf; (void)keys; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; kr_stop(); }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
	(void)d; (void)k; (void)s;
	if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp);
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; kr_info(r, del); }
static void key_one(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)time;
	{ /* the modifiers also come from the key events themselves: a compositor that does not send them still works */
		bool dn = state == WL_KEYBOARD_KEY_STATE_PRESSED;
		if (key == KEY_LEFTCTRL || key == KEY_RIGHTCTRL) raw_ctrl = dn;
		else if (key == KEY_LEFTSHIFT || key == KEY_RIGHTSHIFT) raw_shift = dn;
		else if (key == KEY_LEFTALT || key == KEY_RIGHTALT) raw_alt = dn;
	}
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	last_serial = serial; last_serial_for_clip = serial;
	rn_due = 0;
	if (props_mode) { props_window_key(xkb_state_key_get_one_sym(xkb_st, key + 8), key); redraw(); return; }
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	if (slide) {
		if (sym == XKB_KEY_Escape) slide = false;
		else if (sym == XKB_KEY_Right || sym == XKB_KEY_Down || sym == XKB_KEY_space || sym == XKB_KEY_Next) slide_step(1);
		else if (sym == XKB_KEY_Left || sym == XKB_KEY_Up || sym == XKB_KEY_Prior) slide_step(-1);
		redraw(); return;
	}
	if (dlg.kind != D_NONE) { dlg_key(sym, key); redraw(); return; }
	if (n_pops) { pop_key(sym); redraw(); return; }
	if (LP.surf && sym == XKB_KEY_Escape) { lp_close(); redraw(); return; }
	if (dt_edit_key(sym, key)) { redraw(); return; }
	if (ua_key(sym, key)) { redraw(); return; }
	if (cd_mode && cd_kind == 4) { btw_key(sym); redraw(); return; }
	if (pw_key(sym, key)) { redraw(); return; }
	if (apd_key(sym)) { redraw(); return; }
	if (srh_key(sym)) { redraw(); return; }
	if (bnp_key(sym, key) || bnw_key(sym, key)) { redraw(); return; }
	if (dfp_key(sym) || ow_key(sym) || pr_key(sym)) { redraw(); return; }
	if (dtset_mode && dtset_key(sym)) { redraw(); return; }
	if ((tzset_mode || inetset_mode || dtset_mode) && sym == XKB_KEY_Escape) { G.running = false; return; }
	if (dm_mode) { dm_key(sym, raw_alt); redraw(); return; }
	if (games_mode) { bool gc = raw_ctrl || xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0; gm_key(sym, key, gc); redraw(); return; }
	if (rn_idx >= 0) { rename_key(sym, key); redraw(); return; }
	bool ctrl = raw_ctrl || xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
	bool alt = raw_alt || xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;
	bool shift = raw_shift || xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
	if (page_window() && (focus == F_LIST || (ctrl && shift))) {            /* Wayhorn Update, Programs and Features...: there is a folder behind them that nobody sees. No key may reach it */
		if ((alt && sym == XKB_KEY_Left) || sym == XKB_KEY_BackSpace) go_back();
		else if (sym == XKB_KEY_F1) wc_activate("wayhorn-help explorer");
		redraw(); return;
	}
	if (ctrl && shift && key >= KEY_1 && key <= KEY_7) { set_view(key - KEY_1); redraw(); return; }          /* Ctrl+Shift+1..7: Extra Large Icons ... Tiles */
	if (sym == XKB_KEY_F2 && focus == F_LIST) { rename_begin(); redraw(); return; }
	if (focus == F_LIST && sym == XKB_KEY_Delete) { ask_delete(shift); redraw(); return; }
	if (focus == F_LIST && ctrl && (sym == XKB_KEY_c || sym == XKB_KEY_C)) { do_copy_cut(false); redraw(); return; }
	if (focus == F_LIST && ctrl && (sym == XKB_KEY_x || sym == XKB_KEY_X)) { do_copy_cut(true); redraw(); return; }
	if (focus == F_LIST && ctrl && (sym == XKB_KEY_v || sym == XKB_KEY_V)) { do_paste(); redraw(); return; }
	if (focus == F_LIST && ctrl && (sym == XKB_KEY_z || sym == XKB_KEY_Z)) { do_undo(); redraw(); return; }
	if (ctrl && shift && (sym == XKB_KEY_N || sym == XKB_KEY_n)) { new_item(0); redraw(); return; }
	if (focus == F_LIST && (sym == XKB_KEY_Menu || (shift && sym == XKB_KEY_F10))) {
		int v = cur_row(); double yy = TOP_H + CB_H + HDR_H + 8, xx = NAV_W + 80;
		if (v >= 0 && v < n_vis) { yy = list_rect().y + v * ROW_H - scroll_y + ROW_H; xx = list_rect().x + 60; }
		open_menu_at(n_selected() ? M_ITEM : M_EMPTY, xx, yy); redraw(); return;
	}
	if (alt && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) && focus == F_LIST) { do_action(A_PROPS); redraw(); return; }
	if (alt && (sym == XKB_KEY_p || sym == XKB_KEY_P)) { prev_pane = !prev_pane; layout_compute(); redraw(); return; }
	if (alt && sym == XKB_KEY_Left) { go_back(); redraw(); return; }
	if (alt && sym == XKB_KEY_Right) { go_fwd(); redraw(); return; }
	if (alt && sym == XKB_KEY_Up) { go_up(); redraw(); return; }
	if (alt && sym == XKB_KEY_d) { focus = F_ADDR; addr_sel = true; snprintf(addr, sizeof addr, "%s", cwd); redraw(); return; }
	if (ctrl && sym == XKB_KEY_l) { focus = F_ADDR; addr_sel = true; snprintf(addr, sizeof addr, "%s", cwd); redraw(); return; }
	if (ctrl && (sym == XKB_KEY_e || sym == XKB_KEY_f)) { focus = F_SEARCH; redraw(); return; }
	if (sym == XKB_KEY_F4 && focus != F_ADDR) { focus = F_ADDR; addr_sel = true; snprintf(addr, sizeof addr, "%s", cwd); redraw(); return; }
	if (sym == XKB_KEY_F5) { load_dir(true); redraw(); return; }
	if (sym == XKB_KEY_F1) { wc_activate("wayhorn-help explorer"); return; }
	if (ctrl && sym == XKB_KEY_h) { show_hidden = !show_hidden; load_dir(true); redraw(); return; }
	if (chooser && sym == XKB_KEY_Escape && focus == F_LIST) { chooser_finish(false, NULL); return; }
	if (chooser && focus == F_NAME) {
		if (sym == XKB_KEY_Escape) focus = F_LIST;
		else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) chooser_accept();
		else edit_key(ch_name, sizeof ch_name, sym, key);
		redraw(); return;
	}
	if (focus == F_ADDR) {
		if (sym == XKB_KEY_Escape) focus = F_LIST;
		else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) commit_addr();
		else { if (addr_sel) { tf_set(addr, 0, strlen(addr)); addr_sel = false; } edit_key(addr, sizeof addr, sym, key); }   /* all selected: typing replaces it, an arrow keeps it */
		redraw(); return;
	}
	if (focus == F_SEARCH) {
		if (sym == XKB_KEY_Escape) { search[0] = 0; focus = F_LIST; rebuild_vis(); }
		else if (sym == XKB_KEY_Return || sym == XKB_KEY_Down) focus = F_LIST;
		else { edit_key(search, sizeof search, sym, key); rebuild_vis(); scroll_y = 0; }
		redraw(); return;
	}
	if (nav_focus && folders_open && nav_pane && n_tree > 0) {          /* the Folders tree: arrows walk it, Left/Right close and open */
		int c = tree_cur(), to = -1;
		if (c < 0) c = 0;
		switch (sym) {
		case XKB_KEY_Up: to = c > 0 ? c - 1 : 0; break;
		case XKB_KEY_Down: to = c + 1 < n_tree ? c + 1 : c; break;
		case XKB_KEY_Home: to = 0; break;
		case XKB_KEY_End: to = n_tree - 1; break;
		case XKB_KEY_Right:
			if (tree[c].has_kids && !tree[c].expanded) tree_toggle(c);
			else if (tree[c].expanded && c + 1 < n_tree && tree[c + 1].depth > tree[c].depth) to = c + 1;
			break;
		case XKB_KEY_Left:
			if (tree[c].expanded) tree_toggle(c);
			else for (int k = c - 1; k >= 0; k--) if (tree[k].depth < tree[c].depth) { to = k; break; }
			break;
		case XKB_KEY_Tab: case XKB_KEY_Escape: nav_focus = false; break;
		default: goto not_tree;
		}
		if (to >= 0 && to < n_tree && !strcmp(tree[to].path, "controlpanel:")) {   /* opens its own window: the arrow keys step over it */
			int cur = tree_cur(), step = to > cur ? 1 : -1;
			to = to + step >= 0 && to + step < n_tree ? to + step : cur;
		}
		if (to >= 0 && to != tree_cur()) nav_to(tree[to].path, true);
		tree_reveal(); redraw(); return;
	}
not_tree:
	if (computer) {
		if (sym == XKB_KEY_Down || sym == XKB_KEY_Right) { int n = drive_sel < 0 ? -1 : drive_sel; for (int i = n + 1; i < n_drives; i++) if (drive_r[i].w > 0) { drive_sel = i; break; } }
		else if (sym == XKB_KEY_Up || sym == XKB_KEY_Left) { for (int i = (drive_sel < 0 ? n_drives : drive_sel) - 1; i >= 0; i--) if (drive_r[i].w > 0) { drive_sel = i; break; } }
		else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) computer_open(drive_sel);
		else if (sym == XKB_KEY_BackSpace) go_back();
		redraw(); return;
	}
	struct rect L = list_rect();
	int page = (int)(L.h / ROW_H) - 1, cur = cur_row();
	if (focus == F_LIST && !ctrl && !alt && n_vis > 0) {            /* type the start of a name: the first match is selected, like Vista */
		char u[8]; int un = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
		static char ta[64]; static long ta_t;
		if (un > 0 && (unsigned char)u[0] >= 32 && u[0] != 127 && (u[0] != ' ' || ta[0])) {
			long now = now_ms();
			if (now - ta_t > 1000) ta[0] = 0;
			ta_t = now;
			size_t l = strlen(ta);
			if (l + un < sizeof ta) { memcpy(ta + l, u, un); ta[l + un] = 0; }
			l = strlen(ta);
			bool same = l > 1; for (size_t i = 1; i < l; i++) if (strncasecmp(ta + i, ta, 1)) same = false;     /* "ttt": go on to the next name with T */
			size_t ml = same ? 1 : l;
			int from = cur < 0 ? 0 : (l == 1 || same) ? cur + 1 : cur, hit = -1;
			for (int k = 0; k < n_vis && hit < 0; k++) { int v = (from + k) % n_vis; if (!strncasecmp(ents[vis[v]].name, ta, ml)) hit = v; }
			if (hit >= 0) move_sel(hit, false);
			redraw(); return;
		}
	}
	switch (sym) {
	case XKB_KEY_Down: case XKB_KEY_Up: case XKB_KEY_Left: case XKB_KEY_Right: move_sel(nav_dir(sym, cur), shift); break;
	case XKB_KEY_Home: move_sel(0, shift); break;
	case XKB_KEY_End: move_sel(n_vis - 1, shift); break;
	case XKB_KEY_Page_Down: case XKB_KEY_Page_Up: { int c2 = cur < 0 ? 0 : cur, n = view_mode == V_DETAILS ? page : (int)fmax(1, L.h / 100);
		for (int k = 0; k < n; k++) c2 = nav_dir(sym == XKB_KEY_Page_Down ? XKB_KEY_Down : XKB_KEY_Up, c2);
		move_sel(c2, shift); break; }
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: if (chooser && cur >= 0 && cur < n_vis && !ents[vis[cur]].dir) chooser_accept(); else if (cur >= 0 && cur < n_vis) open_entry(&ents[vis[cur]]); break;
	case XKB_KEY_BackSpace: go_up(); break;
	case XKB_KEY_a: if (ctrl) { for (int i = 0; i < n_vis; i++) ents[vis[i]].sel = true; } break;
	case XKB_KEY_KP_Delete: ask_delete(shift); break;
	case XKB_KEY_Escape: select_only(-1); break;
	default: break;
	}
	redraw();
}
/* what the keys go to: a key that changed it (Backspace went up a folder, Delete asked) does not come again */
struct key_place { int dlg, focus, rn, pops, page; char dir[PATH_MAX]; };
static void key_where(struct key_place *p) { memset(p, 0, sizeof *p); p->dlg = dlg.kind; p->focus = focus; p->rn = rn_idx; p->pops = n_pops; p->page = 0; snprintf(p->dir, sizeof p->dir, "%s", cwd); }
static void key_twice(uint32_t serial, uint32_t key, bool first) {
	struct key_place a, b; key_where(&a); key_one(NULL, NULL, serial, 0, key, WL_KEYBOARD_KEY_STATE_PRESSED); key_where(&b);
	xkb_keysym_t sym = xkb_st ? xkb_state_key_get_one_sym(xkb_st, key + 8) : 0; bool arrow = sym >= XKB_KEY_Left && sym <= XKB_KEY_Down, text = focus == F_NAME || focus == F_ADDR || focus == F_SEARCH || rn_idx >= 0;
	if (arrow) snprintf(b.dir, sizeof b.dir, "%s", a.dir);                    /* in the Folders tree every step is a folder */
	if (memcmp(&a, &b, sizeof a) || (sym == XKB_KEY_space && !text)) { kr_stop(); return; }      /* the space bar ticks a box once */
	if (first) kr_press(xkb_map, xkb_st, key);
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	if (state == WL_KEYBOARD_KEY_STATE_PRESSED) { key_twice(serial, key, true); return; }
	kr_up(key); key_one(d, k, serial, time, key, state);
}
static void key_again(void) { uint32_t k = kr_due(); if (k) key_twice(last_serial, k, false); }
static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat,
};

static int row_at(double x, double y) {
	struct rect L = list_rect();
	bool sb = need_sb();
	double rr = L.x + L.w - (sb && view_mode != V_LIST ? SB_W : 0), bb = L.y + L.h - (sb && view_mode == V_LIST ? SB_W : 0);
	if (x < L.x || x >= rr || y < L.y || y >= bb || !lay) return -1;
	double cx = x - L.x + scroll_x, cy = y - L.y + scroll_y;
	for (int v = 0; v < n_vis; v++) { struct rect r = lay[v].r; if (cx >= r.x && cx < r.x + r.w && cy >= r.y && cy < r.y + r.h) return v; }
	return -1;
}
/* Is (x, y) on the item's name? Vista starts a rename when you click the name of the item that is already selected */
static bool on_name(int v, double x, double y) {
	if (v < 0 || v >= n_vis || !lay) return false;
	struct rect L = list_rect(), r = lay[v].r;
	double cx = x - L.x + scroll_x, cy = y - L.y + scroll_y;
	int cw, ch, isz; mode_cell(r.w, &cw, &ch, &isz);
	struct rect nm;
	switch (view_mode) {
	case V_XL: case V_LARGE: case V_MEDIUM: nm = (struct rect){ r.x + 3, r.y + isz + 10, r.w - 6, 20 }; break;
	case V_TILES: nm = (struct rect){ r.x + 56, r.y + 6, r.w - 62, 18 }; break;
	case V_DETAILS: nm = (struct rect){ r.x + 24, r.y, col_w[0] - 28, ROW_H }; break;
	default: nm = (struct rect){ r.x + 24, r.y + 1, r.w - 28, r.h - 2 }; break;
	}
	return cx >= nm.x && cx < nm.x + nm.w && cy >= nm.y && cy < nm.y + nm.h;
}
static int hdr_at(double x, double y, int *edge) {
	double hy = TOP_H + CB_H;
	*edge = -1;
	if (y < hy || y >= hy + HDR_H) return -1;
	double cx = NAV_W + 2;
	for (int c = 0; c < NCOLS; c++) {
		if (!col_show[c]) continue;
		double w = c == LASTC ? LIST_R - cx : col_w[c];
		if (c < LASTC && fabs(x - (cx + w)) <= 3) { *edge = c; return c; }
		if (x >= cx && x < cx + w) return c;
		cx += w;
	}
	return -1;
}
static int fav_at(double x, double y) {
	if (!nav_pane) return -1;
	struct navg g = nav_geom(); bool more; int ns = links_shown(&g, &more);
	if (x < TREE_COL + 4 || x >= NAV_W - 4 || y < g.top + LK_Y || y >= g.links_bot) return -1;
	int i = (int)((y - g.top - LK_Y) / PANE_ROW);
	return i < ns ? i : -1;
}
static struct rect more_rect(void) {                                    /* the "More >>" row, w = 0 when there is none */
	struct navg g = nav_geom(); bool more; int ns = links_shown(&g, &more);
	return more && nav_pane ? (struct rect){ TREE_COL + 4, g.top + LK_Y + ns * PANE_ROW, NAV_W - TREE_COL - 8, PANE_ROW } : (struct rect){ 0, 0, 0, 0 };
}
static struct rect folders_hdr(void) { struct navg g = nav_geom(); if (TREE_COL) return (struct rect){ TREE_COL - 24, TOP_H + 3, 18, 17 }; return nav_pane ? (struct rect){ 0, g.bar_y, NAV_W, FOLDERS_H } : (struct rect){ 0, 0, 0, 0 }; }
static int tree_at(double x, double y, bool *on_arrow) {
	*on_arrow = false;
	if (!folders_open || !nav_pane) return -1;
	struct navg g = nav_geom();
	if (x < 0 || x >= TREE_W || y < g.tree_y || y >= g.bot) return -1;
	int i = (int)floor((y - g.tree_y - 1 + tree_scroll) / TREE_ROW);
	if (i < 0 || i >= n_tree) return -1;
	double ax = 1 + tree[i].depth * TREE_IND;
	*on_arrow = x >= ax && x < ax + 16;
	return i;
}
/* the More >> menu: the links that did not fit, through the address bar's menu (it navigates to the picked place) */
static void more_menu(void) {
	struct navg g = nav_geom(); bool more; int ns = links_shown(&g, &more);
	if (!more) return;
	cm_n = 0;
	for (int i = ns; i < n_favs; i++) { cm_add(favs[i].label, favs[i].path, 0, true); cm_items[cm_n - 1].icon = favs[i].icon; }
	close_pops(0); menu_shift = 0;
	struct rect r = more_rect(); r.w = 60;
	open_pop(M_CRUMB, G.xsurf, r, true, -1);
}
/* make the tree show where we are: open the folders above it, as Vista's tree follows navigation */
static void tree_reveal(void) {
	if (!folders_open || computer || recent || printers) return;
	for (int guard = 0; guard < 64 && tree_cur() < 0; guard++) {
		int best = -1; size_t bl = 0;                                    /* the deepest shown node that holds cwd */
		for (int i = 0; i < n_tree; i++) {
			size_t l = strlen(tree[i].path);
			if (tree[i].path[0] != '/' || tree[i].expanded) continue;
			if (l > bl && !strncmp(cwd, tree[i].path, l) && (cwd[l] == '/' || (l == 1 && cwd[1]))) { best = i; bl = l; }
		}
		if (best < 0) {                                                  /* under a drive that sits inside Computer: open Computer */
			int c = -1; for (int i = 0; i < n_tree; i++) if (!strcmp(tree[i].path, "computer:")) c = i;
			if (c < 0 || tree[c].expanded) break;
			best = c;
		}
		tree_toggle(best);
	}
	int c = tree_cur();
	if (c >= 0) {                                                        /* and scroll it into view */
		struct navg g = nav_geom(); double vh = g.bot - g.tree_y, y = c * TREE_ROW;
		if (y < tree_scroll) tree_scroll = y;
		else if (y + TREE_ROW + 2 > tree_scroll + vh) tree_scroll = y + TREE_ROW + 2 - vh;
		tree_scroll = fmin(tree_max_scroll(), fmax(0, tree_scroll));
	}
}

static bool drag_pending; static double drag_x0, drag_y0; static uint32_t press_serial;
static int drag_sb, drag_col = -1; static double drag_off, drag_x, drag_w0;
static uint32_t last_click_t; static int last_click_row = -1;

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; last_serial = s; ptr_surf = sf;
	if (DW.surf && sf == DW.surf) { px = wl_fixed_to_double(x) + 8; py = wl_fixed_to_double(y) + 27; dlg_motion(px, py); redraw(); return; }
	if (LP.surf && sf == LP.surf) { lp_motion(wl_fixed_to_double(x), wl_fixed_to_double(y)); return; }   /* the row under the pointer, even before it moves */
	if (sf != G.surface) { struct pop *pp = pop_of(sf); if (pp) pop_hover(pp, pop_row_at(pp, wl_fixed_to_double(y))); return; }
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (apd_mode) apd_motion();                                           /* the pointer came in right over an AutoPlay choice */
	redraw();
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {
	(void)d; (void)p; (void)s;
	if (DW.surf && sf == DW.surf) { dlg.hover = -1; redraw(); return; }
	if (sf != G.surface) { struct pop *pp = pop_of(sf); if (pp && pp->hover >= 0 && !(pp->items[pp->hover].sub)) pop_hover(pp, -1); return; }
	px = py = -1; hover_row = hover_fav = hover_hdr = hover_tree = -1; hover_more = 0;
	if (glyph_in) { glyph_in = false; glyph_t = now_ms(); }
	apd_hover = -1;                                                       /* AutoPlay: the item left behind fades out */
	redraw();
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	lp_px = wl_fixed_to_double(x); lp_py = wl_fixed_to_double(y);
	if (DW.surf && ptr_surf == DW.surf) { px = wl_fixed_to_double(x) + 8; py = wl_fixed_to_double(y) + 27; dlg_motion(px, py); redraw(); return; }
	if (DW.surf) return;
	if (lp_motion(wl_fixed_to_double(x), wl_fixed_to_double(y))) return;
	if (ptr_surf != G.surface && ptr_surf) { struct pop *pp = pop_of(ptr_surf); if (pp) pop_hover(pp, pop_row_at(pp, wl_fixed_to_double(y))); return; }
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (list_mode) { redraw(); return; }
	if (pf_mode) { int h = pf_row_at(px, py); if (h != pkg_hot) pkg_hot = h; redraw(); return; }
	if (cd_mode) { if (cd_drag) cd_slide_at(px); redraw(); return; }
	if (dt_mode || power_mode || wset_mode || perf_mode || ap_mode) { redraw(); return; }
	if (apd_mode) { apd_motion(); redraw(); return; }
	if (srh_mode) { redraw(); return; }
	if (bnp_mode || bnw_mode || dfp_mode || ow_mode || pr_mode) { redraw(); return; }
	if (cp_mode && (cp_classic || search[0])) { int a = cp_app_at(px, py); if (a != cp_hot_app) cp_hot_app = a; redraw(); return; }
	if (cp_mode) {                                                     /* the category under the pointer gets the glass highlight */
		int hc = -1; for (int i = 0; i < n_cp_hits; i++) if (inr(cp_hits[i].r, px, py)) hc = cp_hits[i].cat;
		if (hc < 0) /* inside a category's block but between its lines */ for (int i = 0; i < N_CPCATS; i++) if (inr(cp_blocks[i], px, py)) hc = i;
		cp_hot_cat = hc; redraw(); return;
	}
	if (system_mode || welcome_mode) { redraw(); return; }
	if (games_mode) { gm_motion(); redraw(); return; }
	if (dlg.kind != D_NONE) { dlg_motion(px, py); redraw(); return; }
	if (computer && cc_drag >= 0) { cc_w[cc_drag] = fmax(40, cc_drag_w0 + (px - cc_drag_x)); redraw(); return; }
	if (computer) { int hot = -1; for (int i = 0; i < n_drives; i++) if (drive_r[i].w > 0 && inr(drive_r[i], px, py)) hot = i; if (hot != drive_hot) { drive_hot = hot; redraw(); } }
	if (drag_sb) {
		struct rect sr = sb_rect();
		double pos = (view_mode == V_LIST ? px - sr.x : py - sr.y) - 16 - drag_off, m = sb_max();
		*sb_scroll() = fmin(m, fmax(0, pos / fmax(sb_track() - sb_thumb(), 1) * m));
	} else if (drag_col >= 0) {
		col_w[drag_col] = fmax(40, drag_w0 + (px - drag_x));
	} else if (drag_pending && mouse_down && hypot(px - drag_x0, py - drag_y0) > 6) {
		drag_pending = false;
		start_drag(press_serial);
		return;
	} else if (band) {
		struct rect L = list_rect();
		band_x1 = px - L.x + scroll_x; band_y1 = py - L.y + scroll_y;
		double x0 = fmin(band_x0, band_x1), x1 = fmax(band_x0, band_x1), y0 = fmin(band_y0, band_y1), y1 = fmax(band_y0, band_y1);
		for (int v = 0; v < n_vis; v++) {
			struct rect rr = lay[v].r;
			bool hit = rr.x < x1 && rr.x + rr.w > x0 && rr.y < y1 && rr.y + rr.h > y0;
			ents[vis[v]].sel = hit || (band_ctrl && band_base && band_base[vis[v]]);
		}
		/* near the top or bottom edge the list scrolls along */
		if (py < L.y + 14) { scroll_y = fmax(0, scroll_y - 18); } else if (py > L.y + L.h - 14) { scroll_y = fmin(fmax(0, content_h_v - L.h), scroll_y + 18); }
	}
	if (bar_press && mouse_down && folders_open && !TREE_COL && (bar_moved || fabs(py - bar_y0) > 3)) {   /* the Folders bar is a splitter */
		bar_moved = true; links_h = fmax(31, bar_lh0 + (py - bar_y0));
	}
	if (tree_sb_drag) {
		struct navg g = nav_geom(); double vh = g.bot - g.tree_y, th = fmax(17, (vh - 32) * vh / (n_tree * TREE_ROW + 2));
		tree_scroll = fmin(tree_max_scroll(), fmax(0, (py - tree_sb_off - g.tree_y - 16) / fmax(1, vh - 32 - th) * tree_max_scroll()));
	}
	int edge;
	hover_row = row_at(px, py); hover_fav = fav_at(px, py); hover_hdr = hdr_at(px, py, &edge);
	bool arrow; hover_tree = tree_at(px, py, &arrow);
	{ struct rect mr = more_rect(); hover_more = mr.w > 0 && inr(mr, px, py); }
	bool in = nav_pane && px >= 0 && px < NAV_W && py >= (px < TREE_COL ? TOP_H : TOP_H + CB_H) && py < G.h - (m48 && px < TREE_COL ? 0 : DET_H);
	if (in != glyph_in) { long now = now_ms(), el = now - glyph_t; glyph_in = in; glyph_t = el < 250 ? now - (250 - el) : now; }   /* a fade reversed midway starts from where it was */
	redraw();
}
static void dm_right_click(void) {
	static int kind[700], idx[700]; int nr = dm_rows(kind, idx); int r = (int)floor((py - 62 + DM_ROW / 2 + dm_scroll) / DM_ROW);
	if (py < 53 || r < 0 || r >= nr) return;
	dm_sel = r; redraw(); open_menu_at(kind[r] == 1 ? M_DEVICE : M_DEVCAT, px, py);
}

static void dm_menubar_click(void) {
	static const double mx[4] = { 6, 40, 91, 131 }, mw[4] = { 30, 46, 36, 34 }; static const int mid[4] = { M_DMFILE, M_DMACTION, M_DMVIEW, M_DMHELP };
	for (int i = 0; i < 4; i++) if (px >= mx[i] && px < mx[i] + mw[i] && py < 24) { open_menu_at(mid[i], mx[i], 24); return; }
}
static void dm_key(xkb_keysym_t sym, bool alt) {
	static int kind[700], idx[700]; int nr = dm_rows(kind, idx);
	if (alt) { int m = (sym == XKB_KEY_f || sym == XKB_KEY_F) ? 0 : (sym == XKB_KEY_a || sym == XKB_KEY_A) ? 1 : (sym == XKB_KEY_v || sym == XKB_KEY_V) ? 2 : (sym == XKB_KEY_h || sym == XKB_KEY_H) ? 3 : -1;
		if (m >= 0) { static const double mx[4] = { 6, 40, 91, 131 }; static const int mid[4] = { M_DMFILE, M_DMACTION, M_DMVIEW, M_DMHELP }; open_menu_at(mid[m], mx[m], 24); return; } }
	if (dm_sel < 0 || dm_sel >= nr) { if (sym == XKB_KEY_Down || sym == XKB_KEY_Up || sym == XKB_KEY_Home) dm_sel = 0; return; }
	int k = kind[dm_sel], id = idx[dm_sel];
	switch (sym) {
	case XKB_KEY_Down: if (dm_sel < nr - 1) dm_sel++; break;
	case XKB_KEY_Up: if (dm_sel > 0) dm_sel--; break;
	case XKB_KEY_Home: dm_sel = 0; break;
	case XKB_KEY_End: dm_sel = nr - 1; break;
	case XKB_KEY_Right: if (k == -1) { if (!dm_root_open) dm_root_open = 1; else if (dm_sel < nr - 1) dm_sel++; } else if (k == 0) { if (!dm_open[id]) dm_open[id] = true; else if (dm_sel < nr - 1) dm_sel++; } break;
	case XKB_KEY_Left: if (k == -1) dm_root_open = 0; else if (k == 0) { if (dm_open[id]) dm_open[id] = false; else dm_sel = 0; } else { while (dm_sel > 0 && kind[dm_sel] != 0) dm_sel--; } break;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: if (k == 1) dm_open_props(dm_sel); else if (k == 0) dm_open[id] = !dm_open[id]; else dm_root_open = !dm_root_open; break;
	case XKB_KEY_F5: dm_load(); break;
	case XKB_KEY_Menu: open_menu_at(k == 1 ? M_DEVICE : M_DEVCAT, 120, 62 + dm_sel * DM_ROW - dm_scroll + 10); break;
	case XKB_KEY_Delete: if (k == 1 && dm_sel_driver()[0]) { snprintf(dp_drv, sizeof dp_drv, "%s", dm_sel_driver()); drv_toggle(); } break;
	default: break;
	}
	nr = dm_rows(kind, idx); if (dm_sel >= nr) dm_sel = nr - 1;
	double y = 62 + dm_sel * DM_ROW - dm_scroll, vis = G.h - 53 - 21;                    /* keep the selection in view */
	if (y < 62) dm_scroll -= 62 - y; else if (y > 53 + vis - 14) dm_scroll += y - (53 + vis - 14);
	if (dm_scroll < 0) dm_scroll = 0;
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p;
	last_serial = serial; last_serial_for_clip = serial;
	bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (down) rn_due = 0;                                                /* another click: no pending rename (the item click sets it again) */
	if (DW.surf && ptr_surf == DW.surf) { if (!down && button == BTN_LEFT && dlg_extra_click(px, py)) { redraw(); return; } if (!down && button == BTN_LEFT) { for (int i = 0; i < dlg.nbtn; i++) if (inr(dlg.br[i], px, py)) { dlg_click(i); break; } } redraw(); return; }
	if (DW.surf) return;                                                 /* the dialog is modal: the folder window ignores the mouse */
	if (lp_button(down, lp_px, lp_py)) return;
	if (ptr_surf != G.surface && ptr_surf) { struct pop *pp = pop_of(ptr_surf); if (pp && down && button == BTN_LEFT && pp->menu_id == M_VIEW) { mouse_down = true; pop_live_view(pp, pp->hover); paint_pop(pp); } else if (pp && !down && button == BTN_LEFT) { mouse_down = false; pop_click(pp); } return; }
	if (button == BTN_LEFT) mouse_down = down;
	if (button == BTN_RIGHT && focus != F_ADDR && r_addr.w > 0 && inr(r_addr, px, py) && !games_mode) { if (down) open_menu_at(M_ADDR, px, py); redraw(); return; }   /* Copy address...; the release must not reach the bar */
	if (down && button == BTN_LEFT && top_drawn && py >= 0 && py < TOP_H && focus != F_ADDR) {   /* the glass row, off its controls: the caption */
		bool on = inr(r_back, px, py) || inr(r_fwd, px, py) || inr(r_addr, px, py) || inr(r_refresh, px, py) || inr(r_search, px, py) || inr(r_recent, px, py) || inr(r_addr_drop, px, py) || inr(r_lhstar, px, py) || (lhx && !plx && inr(r_lens, px, py));
		for (int i = 0; i < n_crumbs && !on; i++) on = inr(crumbs[i].r, px, py) || inr(crumb_arrow[i], px, py);
		if (!on) { mouse_down = false; ui_glass_press(G.top, G.seat, serial, t, px, py, win_maxed); return; }
	}
	if (top_click(down, button)) { redraw(); return; }
	if (games_mode) { gm_button(t, button, down); redraw(); return; }
	if (list_mode && list_kind == 4) {
		bool avail = wu_checked && n_litems > 0 && !list_busy;
		if (!down && button == BTN_LEFT && avail && (inr(wu_btn, px, py) || inr(wu_view, px, py))) { if (inr(wu_btn, px, py)) wu_install(); else list_scroll = 0; }
		else if (!down && button == BTN_LEFT && (inr(wu_btn, px, py) || inr((struct rect){ 28, TOP_H + 12, 170, 20 }, px, py)) && !list_busy) { wu_checked = true; wu_start(); char lp[PATH_MAX]; snprintf(lp, sizeof lp, "%s/.cache", g_get_home_dir()); mkdir(lp, 0755); snprintf(lp, sizeof lp, "%s/.cache/wayhorn-update-check", g_get_home_dir()); FILE *f = fopen(lp, "w"); if (f) fclose(f); }
		redraw(); return;
	}
	if (list_mode && list_kind >= 2) {
		if (!down && button == BTN_LEFT) {
			if (inr((struct rect){ 28, TOP_H + 12, 175, 20 }, px, py)) { if (list_kind == 2) { list_busy = true; list_pending = true; n_litems = 0; } else if (list_kind == 3) wc_activate("wayhorn-cmd bluetoothctl"); else if (list_kind == 5) wc_activate("wayhorn-explorer --firewall"); }
			else { lsel = -1; for (int i = 0; i < n_litems; i++) if (inr((struct rect){ 210, TOP_H + 56 + i * 22 - list_scroll, G.w - 230, 22 }, px, py)) lsel = i; }
		}
		redraw(); return;
	}
	if (list_mode) {
		if (!down && button == BTN_LEFT && inr(r_back, px, py) && ua_can_back()) { ua_go_back(); redraw(); return; }
		if (!down && button == BTN_LEFT && ua_click()) { redraw(); return; }
		if (!down && button == BTN_LEFT) {
			if (inr((struct rect){ 28, TOP_H + 12, 175, 20 }, px, py)) wc_activate(list_kind ? "wayhorn-cmd sh -c \"echo Use useradd / passwd from a root shell to manage accounts.; echo; echo Press Enter to close; read x\"" : "xdg-open http://localhost:631/admin");
			else if (!list_kind && inr((struct rect){ 28, TOP_H + 38, 175, 20 }, px, py)) wc_activate("xdg-open http://localhost:631/printers/");
			else { lsel = -1; for (int i = 0; i < n_litems; i++) if (inr((struct rect){ 217 + (i % 2) * 270, TOP_H + 56 + (i / 2) * 76, 262, 70 }, px, py)) lsel = i; }
		}
		redraw(); return;
	}
	if (pf_mode) {
		if (!down && button == BTN_LEFT) {
			double hy = TOP_H + 112;
			if (inr((struct rect){ 210, TOP_H + 88, 76, 22 }, px, py)) { pf_load_again(); }
			else if (inr((struct rect){ 290, TOP_H + 88, 62, 22 }, px, py)) { pkg_asc = !pkg_asc; qsort(pkgs, n_pkgs, sizeof *pkgs, cmp_pkg); pkg_sel = -1; }
			else if (pkg_sel >= 0 && inr((struct rect){ 360, TOP_H + 88, 80, 22 }, px, py)) { char c[300]; snprintf(c, sizeof c, "wayhorn-cmd sh -c \"R=pkexec; command -v pkexec >/dev/null || R=sudo; \\$R emerge -aC =%s; echo; echo Press Enter to close; read x\"", pkgs[pkg_sel].atom); wc_activate(c); }
			else if (py >= hy && py < hy + 22 && px >= 200) { double x = 200; for (int c = 0; c < 5; c++) { double w = c == 4 ? G.w - x : pf_cw[c]; if (px >= x && px < x + w) { if (pkg_sort == c) pkg_asc = !pkg_asc; else { pkg_sort = c; pkg_asc = true; } qsort(pkgs, n_pkgs, sizeof *pkgs, cmp_pkg); pkg_sel = -1; } x += w; } }
			else if (pkg_sel >= 0 && inr((struct rect){ 28, TOP_H + 150, 170, 18 }, px, py)) { char c[300]; snprintf(c, sizeof c, "wayhorn-cmd sh -c \"R=pkexec; command -v pkexec >/dev/null || R=sudo; \\$R emerge -aC =%s; echo; echo Press Enter to close; read x\"", pkgs[pkg_sel].atom); wc_activate(c); }
			else pkg_sel = pf_row_at(px, py);
		}
		redraw(); return;
	}
	if (ap_mode) { if (button == BTN_LEFT) ap_page_click(down); redraw(); return; }
	if (apd_mode) { if (button == BTN_LEFT) apd_click(down); redraw(); return; }
	if (srh_mode) { if (button == BTN_LEFT) srh_click(down); redraw(); return; }
	if (dfp_mode) { if (button == BTN_LEFT) dfp_click(down); redraw(); return; }
	if (ow_mode) { if (button == BTN_LEFT) ow_click(down); redraw(); return; }
	if (pr_mode) { if (button == BTN_LEFT) pr_click(down); redraw(); return; }
	if (bnp_mode) { if (button == BTN_LEFT) bnp_click(down); redraw(); return; }
	if (bnw_mode) { if (button == BTN_LEFT) bnw_click(down); redraw(); return; }
	if (wset_mode) { if (!down && button == BTN_LEFT) ws_click(); redraw(); return; }
	if (perf_mode) { if (button == BTN_LEFT) perf_click(down); redraw(); return; }
	if (power_mode) {
		if (!down && button == BTN_LEFT && pw_click()) { redraw(); return; }
		if (!down && button == BTN_LEFT && inr((struct rect){ 28, G.h - 62, 160, 18 }, px, py)) wc_activate("wayhorn-personalize");
		if (!down && button == BTN_LEFT && inr((struct rect){ 28, G.h - 37, 160, 18 }, px, py)) wc_activate("wayhorn-explorer --users");
		redraw(); return;
	}
	if (dm_mode) { if (down && button == BTN_LEFT && py < 24) dm_menubar_click(); else if (!down && button == BTN_LEFT) dm_click(t); if (down && button == BTN_RIGHT) dm_right_click(); redraw(); return; }
	if (cd_mode && cd_kind == 5) { if (!down && button == BTN_LEFT) fo_click(); redraw(); return; }
	if (cd_mode && cd_kind == 9) { if (!down && button == BTN_LEFT) pa_click(); redraw(); return; }
	if (cd_mode) { if (button == BTN_LEFT) cd_click(down); redraw(); return; }
	if (dt_mode) {
		if (!down && button == BTN_LEFT) {
			for (int i = 0; i < 3; i++) if (inr(dt_tabr[i], px, py)) { dt_tab = i; dt_edit = -1; }
			if (inr(dt_ok, px, py)) { dt_save_clocks(); G.running = false; }
			else if (inr(dt_cancel, px, py)) G.running = false;
			else if (inr(dt_apply, px, py)) dt_save_clocks();
			else if (dt_tabs_click()) { }
			else if (dt_tab == 0 && inr(dt_chg, px, py)) dt_spawn("--dtset");
			else if (dt_tab == 0 && inr(dt_tz, px, py)) dt_spawn("--tzset");
			else if (dt_tab == 0 && inr(dt_link, px, py)) wc_activate("wayhorn-help");
			if (dt_tab == 0 && inr((struct rect){ 27, 338, 400, 18 }, px, py)) dt_remind = !dt_remind;
		}
		redraw(); return;
	}
	if (dtset_mode) { if (button == BTN_LEFT) dtset_click(down); redraw(); return; }
	if (tzset_mode) { if (button == BTN_LEFT) tzset_click(down); redraw(); return; }
	if (inetset_mode) { if (button == BTN_LEFT) inetset_click(down); redraw(); return; }
	if (cp_mode) {
		if (down && button == BTN_LEFT) focus = inr(r_search, px, py) ? F_SEARCH : F_LIST;
		if (!down && button == BTN_LEFT) {
			if (cp_lh() && px < 196 && py >= TOP_H + 8 && py < TOP_H + 52) { cp_classic = !(cp_classic || search[0]); search[0] = 0; }
			else if (cp_lh() && px < 196) { }
			else if (px < 200 && py > TOP_H + 10 && py < TOP_H + 34) { cp_classic = false; search[0] = 0; }
			else if (px < 200 && py >= TOP_H + 34 && py < TOP_H + 58) cp_classic = true;
			else if (cp_classic || search[0]) { int a = cp_app_at(px, py); if (a >= 0 && cpapps[a].cmd) cp_run(cpapps[a].cmd); }
			else for (int i = n_cp_hits - 1; i >= 0; i--) if (inr(cp_hits[i].r, px, py)) { if (cp_hits[i].cmd) cp_run(cp_hits[i].cmd); break; }
		}
		redraw(); return;
	}
	if (welcome_mode) {
		if (!down && button == BTN_LEFT) for (int i = n_wc_hits - 1; i >= 0; i--) if (inr(wc_hits[i].r, px, py)) {
			int k = wc_hits[i].kind, ix = wc_hits[i].idx;
			if (k == 0) wc_activate(wtasks[ix].cmd); else if (k == 1) wc_open[ix] = !wc_open[ix]; else if (k == 2) wc_all[ix] = true; else if (k == 3) wc_activate("@system"); else if (k == 4) { wc_startup = !wc_startup; wc_save(); }
			break;
		}
		redraw(); return;
	}
	if (system_mode) {
		if (!down && button == BTN_LEFT) {
			for (int i = 0; i < n_sys_links; i++) { double yy = sys_links[i].act == SYS_CHANGE ? py + sys_scroll : py; if (inr(sys_links[i].r, px, yy)) { sys_activate(sys_links[i].act); break; } }
		}
		redraw(); return;
	}
	if (props_mode) { if (!down && button == BTN_LEFT) props_window_click(px, py); redraw(); return; }
	if (slide) { if (down) { if (button == BTN_LEFT) slide_step(1); else slide = false; redraw(); } return; }
	if (dlg.kind != D_NONE) {                                           /* a dialog takes every click */
		if (!down && button == BTN_LEFT && dlg.kind == D_PROPS) {
			for (int i = 0; i < 2; i++) if (inr(pr.tab_r[i], px, py)) { pr.tab = i; redraw(); return; }
			if (pr.tab == 0) {
				pr.name_focus = inr(pr.name_r, px, py);
				if (inr(pr.ro_r, px, py)) { pr.ro = !pr.ro; redraw(); return; }
				if (inr(pr.hid_r, px, py)) { pr.hidden = !pr.hidden; redraw(); return; }
			}
		}
		if (!down && button == BTN_LEFT && dlg_extra_click(px, py)) { redraw(); return; }
		if (!down && button == BTN_LEFT) { dlg_motion(px, py); for (int i = 0; i < dlg.nbtn; i++) if (inr(dlg.br[i], px, py)) { dlg_click(i); break; } }
		redraw(); return;
	}
	if (chooser && down && button == BTN_LEFT) {
		if (inr(r_ch_ok, px, py)) { chooser_accept(); redraw(); return; }
		if (inr(r_ch_cancel, px, py)) { chooser_finish(false, NULL); return; }
		if (chooser != 3 && inr(r_ch_name, px, py)) {
			bool sh = raw_shift || (xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0);
			if (focus == F_NAME || TF.buf == ch_name) { TF.box = r_ch_name; tf_click(ch_name, px, sh && focus == F_NAME); }
			focus = F_NAME; redraw(); return;
		}
	}
	if (computer && down && button == BTN_LEFT && px > NAV_W + 2 && py >= TOP_H + CB_H && py < TOP_H + CB_H + HDR_H) {      /* the column headers: sort, or start sizing */
		double hx = NAV_W + 2; for (int c = 0; c < 4; c++) { hx += cc_w[c]; if (fabs(px - hx) <= 3) { cc_drag = c; cc_drag_x = px; cc_drag_w0 = cc_w[c]; return; } }
		hx = NAV_W + 2; for (int c = 0; c < 4; c++) { if (px >= hx && px < hx + cc_w[c]) { if (cc_sort == c) cc_asc = !cc_asc; else { cc_sort = c; cc_asc = true; } sort_drives(); redraw(); return; } hx += cc_w[c]; }
	}
	if (computer && down && button == BTN_LEFT && px > NAV_W + 2 && py > TOP_H + CB_H + HDR_H && py < G.h - DET_H) { focus = F_LIST; computer_press(px, py, t); redraw(); return; }
	if (rn_idx >= 0 && down) { int v = row_at(px, py); if (v < 0 || vis[v] != rn_idx) rename_commit(); }   /* clicking away commits the new name */
	if (button == BTN_MIDDLE) return;
	if (button == BTN_RIGHT) {
		if (!down) return;
		if (computer) { bool hit = false; for (int i = 0; i < n_drives; i++) if (drive_r[i].w > 0 && inr(drive_r[i], px, py)) { drive_sel = i; open_menu_at(M_DRIVE, px, py); hit = true; break; } if (!hit && px > NAV_W + 2 && py > TOP_H + CB_H + HDR_H && py < G.h - DET_H) { drive_sel = -1; open_menu_at(M_EMPTY, px, py); } redraw(); return; }
		int v = row_at(px, py);
		if (v >= 0) { if (!ents[vis[v]].sel) select_only(v); open_menu_at(M_ITEM, px, py); }
		else if (inr(list_rect(), px, py)) { select_only(-1); open_menu_at(M_EMPTY, px, py); }
		else { int edge; if (hdr_at(px, py, &edge) >= 0) { hover_hdr = hdr_at(px, py, &edge); open_menu_at(M_HEADER, px, py); } }
		redraw(); return;
	}
	struct rect L = list_rect();
	if (down && button == BTN_LEFT) { bool a; nav_focus = tree_at(px, py, &a) >= 0; }   /* the tree takes the keyboard when clicked */
	if (down && inr(folders_hdr(), px, py)) {
		struct navg g = nav_geom();
		bar_press = true; bar_moved = false; bar_y0 = py; bar_lh0 = g.links_bot - g.top;
		return;
	}
	if (down && folders_open && nav_pane && px >= TREE_W - (TREE_COL ? 20 : 17) && px < TREE_W && py >= nav_geom().tree_y && tree_max_scroll() > 0) {   /* the tree's scroll bar */
		struct navg g = nav_geom(); double vh = g.bot - g.tree_y, th = fmax(17, (vh - 32) * vh / (n_tree * TREE_ROW + 2));
		double tp = g.tree_y + 16 + (vh - 32 - th) * tree_scroll / tree_max_scroll();
		if (py < g.tree_y + 16) tree_scroll -= TREE_ROW; else if (py >= g.bot - 16) tree_scroll += TREE_ROW;
		else if (py < tp) tree_scroll -= vh - TREE_ROW; else if (py >= tp + th) tree_scroll += vh - TREE_ROW;
		else { tree_sb_drag = true; tree_sb_off = py - tp; }
		tree_scroll = fmin(tree_max_scroll(), fmax(0, tree_scroll)); redraw(); return;
	}
	if (down) {
		int edge; hdr_at(px, py, &edge);
		if (edge >= 0) { drag_col = edge; drag_x = px; drag_w0 = col_w[edge]; redraw(); return; }
		if (need_sb() && inr(sb_rect(), px, py)) {
			struct rect sr = sb_rect(); double m = sb_max(), *sc = sb_scroll();
			double off = view_mode == V_LIST ? px - sr.x : py - sr.y, len = view_mode == V_LIST ? sr.w : sr.h;
			double tp = 16 + sb_thumb_pos(), th = sb_thumb();
			if (off >= tp && off < tp + th) { drag_sb = 1; drag_off = off - tp; }
			else if (off < 16) *sc = fmax(0, *sc - STEP);
			else if (off >= len - 16) *sc = fmin(m, *sc + STEP);
			else *sc = off < tp ? fmax(0, *sc - sb_view() + 20) : fmin(m, *sc + sb_view() - 20);
			redraw(); return;
		}
		int v = row_at(px, py);
		if (v >= 0) {
			bool ctrl = raw_ctrl || (xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0);
			bool shift = raw_shift || (xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0);
			focus = F_LIST;
			rn_was = !shift && !ctrl && only_selected() == &ents[vis[v]];           /* only a click on what was already selected renames */
			if (shift) move_sel(v, true);
			else if (ctrl) { ents[vis[v]].sel = !ents[vis[v]].sel; anchor = v; }
			else if (!ents[vis[v]].sel) select_only(v);
			else anchor = v;
			if (ents[vis[v]].sel) { drag_pending = true; drag_x0 = px; drag_y0 = py; press_serial = serial; }     /* dragging it picks the selection up */
			redraw(); return;
		}
		if (inr(L, px, py) && !(need_sb() && inr(sb_rect(), px, py))) {
			bool ctrl = raw_ctrl || (xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0);
			free(band_base); band_base = calloc(n_ents ? n_ents : 1, sizeof *band_base);
			for (int i = 0; i < n_ents; i++) band_base[i] = ents[i].sel;
			if (!ctrl) select_only(-1);
			band = true; band_ctrl = ctrl; focus = F_LIST;
			band_x0 = band_x1 = px - L.x + scroll_x; band_y0 = band_y1 = py - L.y + scroll_y;
			redraw();
		}
		return;
	}
	drag_pending = false; cc_drag = -1;
	if (tree_sb_drag) { tree_sb_drag = false; return; }
	if (bar_press) {
		bar_press = false;
		if (!bar_moved && inr(folders_hdr(), px, py)) { folders_open = !folders_open; tree_reveal(); }
		nav_save(); redraw(); return;
	}
	if (band) { band = false; free(band_base); band_base = NULL; redraw(); return; }
	if (drag_sb) { drag_sb = 0; return; }
	if (drag_col >= 0) { drag_col = -1; redraw(); return; }
	if (button != BTN_LEFT) return;
	/* releases: the buttons and links */
	for (int i = 0; i < n_ctx; i++) if (inr(r_ctx[i], px, py)) { do_action(ctx_act[i]); redraw(); return; }
	if (lhx) {                                                          /* the Longhorn band's menus and the header's star */
		static const int mm[5] = { M_ORGANIZE, M_EMPTY, M_VIEW, M_LAYOUT, -1 };
		for (int i = 0; i < 5; i++) if (inr(r_lhmenu[i], px, py)) {
			if (mm[i] < 0) { if (system("wayhorn-help >/dev/null 2>&1 &")) {} return; }
			close_pops(0); menu_shift = 0; open_pop(mm[i], G.xsurf, r_lhmenu[i], false, -1); redraw(); return;
		}
		if (inr(r_lhstar, px, py)) { do_action(A_NAVPANE); redraw(); return; }
		if (!plx && inr(r_lens, px, py)) { if (computer) return; focus = F_SEARCH; redraw(); return; }
		if (plx) for (int i = 0; i < 5; i++) if (r_plx[i].w > 0 && inr(r_plx[i], px, py)) {   /* Plex's toolbar */
			if (i == 0) focus = F_SEARCH;
			else if (i == 1) { if (nav_pane && folders_open) folders_open = false; else { nav_pane = folders_open = true; tree_reveal(); } nav_save(); }
			else if (i == 2) go_up();
			else if (i == 3) { close_pops(0); menu_shift = 0; open_pop(M_VIEW, G.xsurf, r_plx[i], false, -1); }
			else do_action(A_DETPANE);
			redraw(); return;
		}
	}
	if (inr(r_org, px, py)) { close_pops(0); menu_shift = 0; open_pop(M_ORGANIZE, G.xsurf, r_org, false, -1); redraw(); return; }
	if (inr(r_views, px, py)) {
		if (px < r_views.x + r_views.w - 24) { static const int order[7] = { V_DETAILS, V_TILES, V_LARGE, V_MEDIUM, V_SMALL, V_LIST, V_XL }; int i = 0; for (int k = 0; k < 7; k++) if (order[k] == view_mode) i = k; set_view(order[(i + 1) % 7]); }
		else { close_pops(0); menu_shift = 0; open_pop(M_VIEW, G.xsurf, r_views, false, -1); }
		redraw(); return;
	}
	if (inr(r_back, px, py) && can_back()) { go_back(); redraw(); return; }
	if (inr(r_fwd, px, py) && can_fwd()) { go_fwd(); redraw(); return; }
	if (inr(r_refresh, px, py)) { load_dir(true); redraw(); return; }
	if (inr(r_search, px, py)) { if (focus == F_SEARCH && TF.buf == search) tf_click(search, px, false); focus = F_SEARCH; redraw(); return; }
	if (inr(r_addr, px, py)) {
		for (int i = 0; focus != F_ADDR && i < n_crumbs; i++)
			if (crumbs[i].r.w > 0 && inr(crumbs[i].r, px, py)) { nav_to(crumbs[i].path, true); redraw(); return; }
		focus = F_ADDR; addr_sel = true; snprintf(addr, sizeof addr, "%s", cwd); redraw(); return;
	}
	int fa = fav_at(px, py);
	if (fa >= 0) { nav_to(favs[fa].path, true); redraw(); return; }
	if (more_rect().w > 0 && inr(more_rect(), px, py)) { more_menu(); redraw(); return; }
	bool arrow; int ti = tree_at(px, py, &arrow);
	if (ti >= 0) { nav_focus = true; if (arrow && tree[ti].has_kids) tree_toggle(ti); else if (!strcmp(tree[ti].path, "controlpanel:")) wc_activate("wayhorn-explorer --controlpanel"); else nav_to(tree[ti].path, true); redraw(); return; }
	int edge, h = hdr_at(px, py, &edge);
	if (hdr_sortable(h) && edge < 0) { int sc = hdr_sort(h); if (sort_col == sc) sort_asc = !sort_asc; else { sort_col = sc; sort_asc = 1; } sort_entries(); redraw(); return; }
	int v = row_at(px, py);
	if (v >= 0) {
		bool multi = xkb_st && (xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0 || xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0);
		if (!multi && single_click) { select_only(v); open_entry(&ents[vis[v]]); last_click_row = -1; redraw(); return; }
		if (!multi && last_click_row == v && t - last_click_t < (uint32_t)ui_double_click_ms()) { rn_due = 0; open_entry(&ents[vis[v]]); last_click_row = -1; redraw(); return; }
		if (!multi && rn_idx < 0 && rn_was && only_selected() == &ents[vis[v]] && on_name(v, px, py)) { rn_due = now_ms() + ui_double_click_ms(); rn_due_row = v; }
		if (!multi) select_only(v);
		last_click_row = v; last_click_t = t;
		redraw();
	}
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
	(void)d; (void)p; (void)t; (void)a;
	double dy = wl_fixed_to_double(v);
	if (DW.surf && ptr_surf == DW.surf && dlg.kind == D_MMPROPS) { mm_props_axis(dy); redraw(); return; }
	if (lp_axis(dy)) return;
	if (ap_mode) { ap_page_axis(dy); redraw(); return; }
	if (dfp_mode) { dfp_axis(dy); redraw(); return; }
	if (ow_mode) { ow_axis(dy); redraw(); return; }
	if (pr_mode) { pr_axis(dy); redraw(); return; }
	if (cd_mode && (cd_kind == 3 || cd_kind == 4)) { btw_scroll += dy > 0 ? 44 : -44; redraw(); return; }
	if (cd_mode && cd_kind == 5) { fo_scroll = fmin(fmax(0, 20 * 16 - 190), fmax(0, fo_scroll + (dy > 0 ? 32 : -32))); redraw(); return; }
	if (dm_mode) { static int k2[700], i2[700]; int nr = dm_rows(k2, i2); double mx = fmax(0, nr * DM_ROW - (G.h - 80)); dm_scroll = fmin(mx, fmax(0, dm_scroll + (dy > 0 ? 54 : -54))); redraw(); return; }
	if (list_mode && list_kind >= 2) { double mx = fmax(0, n_litems * 22 - (G.h - TOP_H - 80)); list_scroll = fmin(mx, fmax(0, list_scroll + (dy > 0 ? 66 : -66))); redraw(); return; }
	if (pf_mode) { double mx = fmax(0, n_pkgs * 20 - (G.h - TOP_H - 140)); pkg_scroll = fmin(mx, fmax(0, pkg_scroll + (dy > 0 ? 60 : -60))); redraw(); return; }
	if (perf_mode) { pf_scroll = fmax(0, pf_scroll + (dy > 0 ? 40 : -40)); redraw(); return; }
	if (wset_mode) { ws_scroll = fmax(0, ws_scroll + (dy > 0 ? 40 : -40)); redraw(); return; }   /* draw_wset clamps it */
	if (cp_mode && cp_classic) { int per = (int)((G.w - 205) / 75); if (per < 1) per = 1; double mx = fmax(0, ((N_CPAPPS + per - 1) / per) * 98 + 30 - (G.h - TOP_H)); cp_scroll = fmin(mx, fmax(0, cp_scroll + (dy > 0 ? 49 : -49))); redraw(); return; }
	if (games_mode) { gm_scroll += dy > 0 ? 50 : -50; gm_clamp(); gm_motion(); redraw(); return; }
	if (welcome_mode) { wc_scroll = fmax(0, wc_scroll + (dy > 0 ? 40 : -40)); redraw(); return; }
	if (system_mode) { sys_scroll = fmin(fmax(0, 600 + TOP_H - G.h + 20), fmax(0, sys_scroll + (dy > 0 ? 40 : -40))); redraw(); return; }
	bool ctrl = raw_ctrl || (xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0);
	if (px < TREE_W && folders_open && nav_pane && py >= nav_geom().tree_y) {
		tree_scroll = fmin(tree_max_scroll(), fmax(0, tree_scroll + (dy > 0 ? 3 : -3) * TREE_ROW));
	} else if (ctrl) zoom(dy > 0 ? -1 : 1);
	else { double *sc = sb_scroll(), m = sb_max(); *sc = fmin(m, fmax(0, *sc + (dy > 0 ? 1 : -1) * STEP * 2)); }
	redraw();
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
	.axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete,
};
static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) { G.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(G.pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) { G.keyboard = wl_seat_get_keyboard(seat); wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

