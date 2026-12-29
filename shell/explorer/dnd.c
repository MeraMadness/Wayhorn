/* wayhorn-explorer: dragging out of the window, chooser mode (the file dialogs), the Properties window as a program.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
/* ---- drag and drop: this window as the source ---- */
static bool arc_extract_sync(GPtrArray *out);
static void start_drag(uint32_t serial) {
	if (!ddev || !ddm || dnd_src || !n_selected()) return;
	if (dnd_paths) g_ptr_array_free(dnd_paths, TRUE);
	dnd_paths = g_ptr_array_new_with_free_func(g_free);
	if (in_arc()) { if (!arc_extract_sync(dnd_paths)) return; }          /* what is dragged out must exist as real files */
	else selected_paths(dnd_paths);
	build_payload(&dnd_pay, dnd_paths, false);
	dnd_src = wl_data_device_manager_create_data_source(ddm);
	wl_data_source_add_listener(dnd_src, &src_listener, &dnd_pay);
	offer_formats(dnd_src);
	wl_data_source_set_actions(dnd_src, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY | WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);
	/* the picture that follows the pointer: the item's icon, with a count for several */
	int n = n_selected(), sz = 44;
	dnd_icon = wl_compositor_create_surface(G.compositor);
	int stride = sz * 4; size_t size = (size_t)stride * sz;
	int fd = memfd_create("wayhorn-explorer-drag", MFD_CLOEXEC);
	if (fd >= 0 && ftruncate(fd, size) == 0) {
		void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
		struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, sz, sz, stride, WL_SHM_FORMAT_ARGB8888);
		wl_shm_pool_destroy(pool);
		struct buf *buf = calloc(1, sizeof *buf); buf->data = data; buf->size = size;
		wl_buffer_add_listener(wb, &buffer_listener, buf);
		cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, sz, sz, stride);
		cairo_t *cr = cairo_create(cs);
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_paint(cr); cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		struct entry *e = only_selected(); const char *ic = e ? e->icon : "folder";
		blit_icon(cr, ic, 6, 6, 32);
		if (n > 1) { char b[8]; snprintf(b, sizeof b, "%d", n); cairo_arc(cr, 34, 10, 9, 0, 2 * M_PI); cairo_set_source_rgb(cr, 0.20, 0.45, 0.85); cairo_fill(cr); ui_text(cr, "Segoe UI Bold 8", b, 25, 3, 18, 1, 1, 1, 1, 1, false); }
		cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
		wl_surface_attach(dnd_icon, wb, 0, 0); wl_surface_damage_buffer(dnd_icon, 0, 0, sz, sz); wl_surface_commit(dnd_icon);
	}
	if (fd >= 0) close(fd);
	wl_data_device_start_drag(ddev, dnd_src, G.surface, dnd_icon, serial);
	mouse_down = false;                                                  /* the release will go to the drag, not to us */
}

static struct pop *pop_of(struct wl_surface *sf) { for (int i = 0; i < n_pops; i++) if (pops[i].surf == sf) return &pops[i]; return NULL; }
/* the Views menu is Vista's: a vertical slider on the left, the seven views with their icons on the right */
static int pop_row_at(const struct pop *p, double y) {
	if (p->menu_id == M_VIEW) { int best = 0; for (int i = 1; i < 7; i++) if (fabs(y - view_row_c[i]) < fabs(y - view_row_c[best])) best = i; return y >= 0 && y < p->h ? best : -1; }
	for (int i = 0; i < p->n; i++) { double ry = row_y(p, i); if (y >= ry && y < ry + ITEM_H) return i; }
	return -1;
}
static void pop_live_view(struct pop *p, int row);
static void pop_hover(struct pop *p, int row) {
	if (row == p->hover) return;
	p->hover = row;
	if (p->menu_id == M_VIEW && mouse_down && row >= 0) pop_live_view(p, row);
	paint_pop(p);
	int idx = (int)(p - pops);
	if (row >= 0 && p->items[row].sub && p->items[row].enabled && p->items[row].sub_id) {   /* a hovered submenu entry opens beside it */
		if (n_pops <= idx + 1 || pops[idx + 1].row_of_parent != row) {
			close_pops(idx + 1);
			open_pop(p->items[row].sub_id, p->xs, (struct rect){ 0, row_y(p, row), p->w, ITEM_H }, true, row);
		}
	} else if (n_pops > idx + 1) close_pops(idx + 1);
}
static void pop_live_view(struct pop *p, int row) {      /* dragging the Views slider changes the folder at once */
	if (row < 0 || row >= p->n || view_mode == row) return;
	do_action(p->items[row].act); redraw();
}
static void pop_click(struct pop *p) {
	if (p->hover < 0) return;
	struct mitem m = p->items[p->hover];
	if (!m.enabled || m.sub) return;
	close_pops(0);
	ui_play_sound("MenuCommand");
	do_action(m.act);
	redraw();
}
static void pop_key(xkb_keysym_t sym) {
	if (!n_pops) return;
	struct pop *p = &pops[n_pops - 1];
	if (sym == XKB_KEY_Escape) { close_pops(n_pops - 1); redraw(); return; }
	if (sym == XKB_KEY_Down || sym == XKB_KEY_Up) {
		int d = sym == XKB_KEY_Down ? 1 : -1, i = p->hover;
		for (int k = 0; k < p->n; k++) { i = (i + d + p->n) % p->n; if (p->items[i].enabled) break; }
		pop_hover(p, i);
	} else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) pop_click(p);
	else if (sym == XKB_KEY_Right && p->hover >= 0 && p->items[p->hover].sub) pop_hover(p, p->hover);
	else if (sym == XKB_KEY_Left && n_pops > 1) close_pops(n_pops - 1);
	else { /* a mnemonic letter */
		for (int i = 0; i < p->n; i++) {
			const char *amp = strchr(p->items[i].label, '&');
			if (amp && amp[1] && g_ascii_tolower(amp[1]) == g_ascii_tolower((int)sym) && p->items[i].enabled) { pop_hover(p, i); if (!p->items[i].sub) pop_click(p); return; }
		}
	}
}

static size_t tf_prev(const char *b, size_t i) { if (i == 0) return 0; i--; while (i > 0 && (b[i] & 0xC0) == 0x80) i--; return i; }
static size_t tf_next(const char *b, size_t i) { size_t n = strlen(b); if (i >= n) return n; i++; while (i < n && (b[i] & 0xC0) == 0x80) i++; return i; }
static size_t tf_word(const char *b, size_t i, int dir) {       /* Ctrl+arrow: to the start of the previous / next word */
	size_t n = strlen(b);
	if (dir < 0) { while (i > 0 && b[i - 1] == ' ') i--; while (i > 0 && b[i - 1] != ' ') i--; }
	else { while (i < n && b[i] != ' ') i++; while (i < n && b[i] == ' ') i++; }
	return i;
}
static void tf_text_to_clipboard(const char *t, size_t n);
static char *tf_clipboard_text(void);
static void edit_key(char *buf, size_t cap, xkb_keysym_t sym, uint32_t key) {
	tf_sync(buf);
	bool shift = raw_shift || xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
	bool ctrl = raw_ctrl || xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
	size_t len = strlen(buf), a = TF.anchor < TF.caret ? TF.anchor : TF.caret, b = TF.anchor < TF.caret ? TF.caret : TF.anchor;
	bool sel = a != b;
	#define TF_MOVE(to) do { size_t to_ = (to); TF.caret = to_; if (!shift) TF.anchor = to_; } while (0)
	#define TF_CUT() do { memmove(buf + a, buf + b, len - b + 1); len -= b - a; TF.caret = TF.anchor = a; } while (0)
	switch (sym) {
	case XKB_KEY_Left: case XKB_KEY_KP_Left:
		if (sel && !shift) { TF.caret = TF.anchor = a; return; }
		TF_MOVE(ctrl ? tf_word(buf, TF.caret, -1) : tf_prev(buf, TF.caret)); return;
	case XKB_KEY_Right: case XKB_KEY_KP_Right:
		if (sel && !shift) { TF.caret = TF.anchor = b; return; }
		TF_MOVE(ctrl ? tf_word(buf, TF.caret, 1) : tf_next(buf, TF.caret)); return;
	case XKB_KEY_Home: case XKB_KEY_KP_Home: TF_MOVE(0); return;
	case XKB_KEY_End: case XKB_KEY_KP_End: TF_MOVE(len); return;
	case XKB_KEY_BackSpace:
		if (sel) { TF_CUT(); return; }
		if (TF.caret > 0) { size_t p = ctrl ? tf_word(buf, TF.caret, -1) : tf_prev(buf, TF.caret); memmove(buf + p, buf + TF.caret, len - TF.caret + 1); TF.caret = TF.anchor = p; }
		return;
	case XKB_KEY_Delete: case XKB_KEY_KP_Delete:
		if (shift && sel) { tf_text_to_clipboard(buf + a, b - a); TF_CUT(); return; }
		if (sel) { TF_CUT(); return; }
		if (TF.caret < len) { size_t q = ctrl ? tf_word(buf, TF.caret, 1) : tf_next(buf, TF.caret); memmove(buf + TF.caret, buf + q, len - q + 1); }
		return;
	}
	if (ctrl && (sym == XKB_KEY_a || sym == XKB_KEY_A)) { TF.anchor = 0; TF.caret = len; return; }
	if (ctrl && (sym == XKB_KEY_c || sym == XKB_KEY_C || sym == XKB_KEY_Insert)) { if (sel) tf_text_to_clipboard(buf + a, b - a); return; }
	if (ctrl && (sym == XKB_KEY_x || sym == XKB_KEY_X)) { if (sel) { tf_text_to_clipboard(buf + a, b - a); TF_CUT(); } return; }
	char *paste = NULL; const char *ins = NULL; char u[16]; int n = 0;
	if ((ctrl && (sym == XKB_KEY_v || sym == XKB_KEY_V)) || (shift && sym == XKB_KEY_Insert)) {
		paste = tf_clipboard_text();
		if (!paste) return;
		for (char *c = paste; *c; c++) if (*c == '\n' || *c == '\r' || *c == '\t') { *c = 0; break; }   /* one line, as an edit box takes it */
		ins = paste; n = (int)strlen(paste);
	} else if (!ctrl) {
		n = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
		if (n > 0 && (unsigned char)u[0] >= 0x20 && u[0] != 0x7f) ins = u; else n = 0;
	}
	if (ins && n > 0) {
		if (sel) TF_CUT();
		if (len + n < cap) {
			memmove(buf + TF.caret + n, buf + TF.caret, len - TF.caret + 1);
			memcpy(buf + TF.caret, ins, n);
			TF.caret += n; TF.anchor = TF.caret;
		}
	}
	g_free(paste);
	#undef TF_MOVE
	#undef TF_CUT
}

/* Not a place: a program, as in Vista, started in the folder shown ("cmd" opens the Command Prompt there). true if started. */
static bool addr_run(const char *text) {
	int argc = 0; char **argv = NULL;
	if (!g_shell_parse_argv(text, &argc, &argv, NULL) || argc < 1) { g_strfreev(argv); return false; }
	const char *dir = cwd[0] == '/' && g_file_test(cwd, G_FILE_TEST_IS_DIR) ? cwd : g_get_home_dir();   /* Computer, the Recycle Bin...: home */
	char w[256]; snprintf(w, sizeof w, "%s", argv[0]);
	size_t n = strlen(w); if (n > 4 && !g_ascii_strcasecmp(w + n - 4, ".exe")) w[n - 4] = 0;
	bool ok = false;
	if (!g_ascii_strcasecmp(w, "cmd") || !g_ascii_strcasecmp(w, "command")) {
		char *av[] = { "wayhorn-cmd", "--cwd", (char *)dir, NULL };
		ok = g_spawn_async(dir, av, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
	} else if (!g_ascii_strcasecmp(w, "explorer")) {
		char *av[] = { "wayhorn-explorer", argc > 1 ? argv[1] : (char *)dir, NULL };
		ok = g_spawn_async(dir, av, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
	} else {
		char *prog = strchr(argv[0], '/') ? NULL : g_find_program_in_path(argv[0]);
		if (prog) { g_free(argv[0]); argv[0] = prog; ok = g_spawn_async(dir, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL); }
	}
	g_strfreev(argv);
	return ok;
}

static void commit_addr(void) {
	char p[PATH_MAX];
	if (addr[0] == '~') snprintf(p, sizeof p, "%s%s", g_get_home_dir(), addr + 1);
	else if (addr[0] == 'C' && addr[1] == ':') snprintf(p, sizeof p, "%s", addr + 2);   /* a Windows-style path: C:\Users\x -> /Users/x, whatever exists */
	else if (addr[0] != '/' && strchr(addr, ':') == NULL && cwd[0] == '/') snprintf(p, sizeof p, "%s/%s", cwd, addr);   /* a name in this folder */
	else snprintf(p, sizeof p, "%s", addr);
	for (char *c = p; *c; c++) if (*c == '\\') *c = '/';
	if (g_file_test(p, G_FILE_TEST_IS_REGULAR)) {                     /* a file: it opens, as a double-click would */
		GFile *f = g_file_new_for_path(p); char *u = g_file_get_uri(f); g_app_info_launch_default_for_uri(u, NULL, NULL); g_free(u); g_object_unref(f);
		typed_add(addr); snprintf(addr, sizeof addr, "%s", cwd); focus = F_LIST; return;
	}
	char typed[PATH_MAX]; snprintf(typed, sizeof typed, "%s", addr);
	if (page_window() && (g_file_test(p, G_FILE_TEST_IS_DIR) || strchr(addr, ':'))) {      /* a page stays what it is: the place opens in a window of its own */
		char *q = g_shell_quote(g_file_test(p, G_FILE_TEST_IS_DIR) ? p : addr), *c = g_strdup_printf("wayhorn-explorer %s", q);
		wc_activate(c); g_free(c); g_free(q); typed_add(typed); snprintf(addr, sizeof addr, "%s", cwd); focus = F_LIST; return;
	}
	if ((g_file_test(p, G_FILE_TEST_IS_DIR) || strchr(addr, ':')) && nav_to(p, true)) { typed_add(typed); focus = F_LIST; return; }
	if (nav_to(addr[0] == '/' || addr[0] == '~' ? p : addr, true)) { typed_add(typed); focus = F_LIST; return; }   /* the pages: Control Panel, Computer... */
	if (addr_run(addr)) { typed_add(typed); snprintf(addr, sizeof addr, "%s", cwd); focus = F_LIST; return; }
	snprintf(status_msg, sizeof status_msg, "Windows can't find '%s'. Check the spelling and try again.", addr);
}

/* ---- chooser mode ---- */
static struct rect r_ch_name, r_ch_ok, r_ch_cancel;
static void chooser_finish(bool ok, GPtrArray *paths) {
	if (ok && paths) {
		for (guint i = 0; i < paths->len; i++) { char *u = g_filename_to_uri(g_ptr_array_index(paths, i), NULL, NULL); if (u) { printf("%s\n", u); g_free(u); } }
		fflush(stdout); ch_accepted = true;
	}
	G.running = false;
}
static void chooser_overwrite_ask(const char *path);
static void chooser_accept(void) {
	GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
	if (chooser == 3) {                                            /* a folder: the selected one, or the one we are in */
		struct entry *e = only_selected();
		g_ptr_array_add(out, g_strdup(e && e->dir ? e->path : cwd));
		chooser_finish(true, out); g_ptr_array_unref(out); return;
	}
	if (chooser == 1 && ch_multi && n_selected() > 1) {
		for (int i = 0; i < n_ents; i++) if (ents[i].sel && !ents[i].dir) g_ptr_array_add(out, g_strdup(ents[i].path));
		if (out->len) { chooser_finish(true, out); g_ptr_array_unref(out); return; }
	}
	if (!ch_name[0]) { g_ptr_array_unref(out); return; }
	char *full = ch_name[0] == '/' ? g_strdup(ch_name) : ch_name[0] == '~' ? g_build_filename(g_get_home_dir(), ch_name + (ch_name[1] == '/' ? 2 : 1), NULL) : g_build_filename(cwd, ch_name, NULL);
	struct stat st; bool exists = stat(full, &st) == 0;
	if (exists && S_ISDIR(st.st_mode)) { nav_to(full, true); ch_name[0] = 0; g_free(full); g_ptr_array_unref(out); return; }   /* typing a folder goes there */
	if (chooser == 1 && !exists) { snprintf(status_msg, sizeof status_msg, "%s", "That file was not found. Check the file name and try again."); g_free(full); g_ptr_array_unref(out); return; }
	if (chooser == 2 && exists) { chooser_overwrite_ask(full); g_free(full); g_ptr_array_unref(out); return; }
	g_ptr_array_add(out, full);
	chooser_finish(true, out); g_ptr_array_unref(out);
}
static void chooser_accept_fwd(void) { chooser_accept(); }
static void chooser_overwrite_ask(const char *path) {
	snprintf(ch_pending, sizeof ch_pending, "%s", path);
	dlg_close(); dlg.kind = D_OVERWRITE;
	char *bn = g_path_get_basename(path);
	snprintf(dlg.title, sizeof dlg.title, "Confirm Save As");
	snprintf(dlg.l1, sizeof dlg.l1, "%s already exists.", bn);
	snprintf(dlg.l2, sizeof dlg.l2, "Do you want to replace it?");
	dlg.l3[0] = 0; dlg.icon = "file"; g_free(bn);
	dlg_buttons(2, 1, "Yes", "No", NULL);
}
static void chooser_sync_name(void) {
	static int last_sig = -2;
	int sig = -1; struct entry *first = NULL;
	for (int i = 0; i < n_vis; i++) if (ents[vis[i]].sel) { if (sig < 0) sig = i; if (!first && !ents[vis[i]].dir) first = &ents[vis[i]]; }
	if (sig == last_sig) return;
	last_sig = sig;
	if (first) { snprintf(ch_name, sizeof ch_name, "%s", first->name); tf_select_base(ch_name); }
}
static void draw_chooser(cairo_t *cr) {
	double y = G.h - CH_BAR;
	ui_set_face(cr); cairo_rectangle(cr, 0, y, G.w, CH_BAR); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.80, 0.80, 0.80); cairo_rectangle(cr, 0, y, G.w, 1); cairo_fill(cr);
	const char *lbl = chooser == 3 ? "Folder:" : "File name:";
	ui_text(cr, ui_font, lbl, 16, y + 12, 80, 0, 0, 0, 0, 1, false);
	r_ch_name = (struct rect){ 96, y + 8, G.w - 96 - 230, 24 };
	rrect(cr, r_ch_name.x + 0.5, r_ch_name.y + 0.5, r_ch_name.w - 1, r_ch_name.h - 1, 2);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, focus == F_NAME ? 0.34 : 0.55, focus == F_NAME ? 0.55 : 0.60, focus == F_NAME ? 0.85 : 0.66); cairo_stroke(cr);
	if (chooser == 3) { struct entry *e = only_selected(); edit_text(cr, r_ch_name, e && e->dir ? e->name : cwd, false, 1); }
	else edit_text(cr, r_ch_name, ch_name, focus == F_NAME, 1);
	ui_text(cr, ui_font, ch_filter_label[0] ? ch_filter_label : "All files", G.w - 224, y + 12, 130, 0, 0.2, 0.2, 0.2, 1, false);
	const char *ok = chooser == 2 ? "Save" : chooser == 3 ? "Select Folder" : "Open";
	r_ch_ok = (struct rect){ G.w - 96, y + 8, 82, 24 }; r_ch_cancel = (struct rect){ G.w - 96, y + 38, 82, 24 };
	bool h1 = inr(r_ch_ok, px, py), h2 = inr(r_ch_cancel, px, py);
	ui_button_frame(cr, r_ch_ok.x, r_ch_ok.y, r_ch_ok.w, r_ch_ok.h, ui_button_state(true, h1, h1 && mouse_down, true));
	ui_text(cr, ui_font, ok, r_ch_ok.x, r_ch_ok.y + 4, r_ch_ok.w, 1, 0, 0, 0, 1, false);
	ui_button_frame(cr, r_ch_cancel.x, r_ch_cancel.y, r_ch_cancel.w, r_ch_cancel.h, ui_button_state(true, h2, h2 && mouse_down, false));
	ui_text(cr, ui_font, "Cancel", r_ch_cancel.x, r_ch_cancel.y + 4, r_ch_cancel.w, 1, 0, 0, 0, 1, false);
	if (status_msg[0]) ui_text(cr, ui_font, status_msg, 16, y + 44, G.w - 130, 0, 0.7, 0.1, 0.1, 1, false);
}

/* ---- the Properties window (wayhorn-explorer --props PATH): a window of its own, Vista frame from the compositor, movable ---- */
#define PW_W 364
#define PW_H 450
static void props_window_layout(void) {
	static const char *lab[3] = { "OK", "Cancel", "Apply" };
	for (int i = 0; i < 3; i++) { dlg.br[i] = (struct rect){ 121 + i * 81, 421, 72, 22 }; snprintf(dlg.btn[i], 40, "%s", lab[i]); }
	dlg.nbtn = 3;
}
static void draw_props_window(cairo_t *cr) {
	if (dk_mode) draw_drive_props(cr, -6, -28, 376, 484); else draw_props(cr, -6, -28, 376, 484);
	props_window_layout();
	for (int i = 0; i < 3; i++) {
		bool en = !(dk_mode && i == 2 && !dk_dirty());               /* a drive's Apply: only after a change */
		bool hot = en && dlg.hover == i;
		ui_button_frame(cr, dlg.br[i].x, dlg.br[i].y, dlg.br[i].w, dlg.br[i].h, ui_button_state(en, hot, hot && mouse_down, i == 0));
		double fg = en ? 0 : 0.55;
		ui_text_mn(cr, ui_font, dlg.btn[i], dlg.br[i].x, dlg.br[i].y + 3, dlg.br[i].w, 1, fg, fg, fg, 1, false);
	}
}
static void props_window_click(double x, double y) {
	if (dk_mode) {
		if (dk_click(x, y)) return;
		for (int i = 0; i < 3; i++) if (inr(dlg.br[i], x, y)) { if (i == 0) { dk_save(); G.running = false; } else if (i == 1) G.running = false; else if (dk_dirty()) dk_save(); }
		return;
	}
	for (int i = 0; i < 2; i++) if (inr(pr.tab_r[i], x, y)) { pr.tab = i; return; }
	if (pr.tab == 0) {
		pr.name_focus = inr(pr.name_r, x, y);
		if (inr(pr.ro_r, x, y)) { pr.ro = !pr.ro; return; }
		if (inr(pr.hid_r, x, y)) { pr.hidden = !pr.hidden; return; }
	}
	for (int i = 0; i < 3; i++) if (inr(dlg.br[i], x, y)) {
		if (i == 0) { props_apply(); G.running = false; } else if (i == 1) G.running = false; else props_apply();
	}
}
static void props_window_key(xkb_keysym_t sym, uint32_t key) {
	if (sym == XKB_KEY_Escape) { G.running = false; return; }
	if (dk_mode) { if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { dk_save(); G.running = false; } return; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { props_apply(); G.running = false; return; }
	if (pr.tab == 0 && pr.name_focus) edit_key(pr.name, sizeof pr.name, sym, key);
}

static void dm_key(xkb_keysym_t sym, bool alt);
