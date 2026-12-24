/* wayhorn-explorer: inline rename, the Properties window, the delete confirmation, dialogs as windows of their own.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- inline rename ---------- */


static long rn_due; static int rn_due_row = -1;                  /* a click on the selected item's name: rename once the double-click time has passed */
static void rename_begin(void) {
	if (in_arc()) { arc_readonly(); return; }
	struct entry *e = only_selected();
	if (!e) return;
	rn_idx = (int)(e - ents);
	snprintf(rn_buf, sizeof rn_buf, "%s", shown_name(e));          /* a hidden extension stays out of the box (rename_commit puts it back) */
	const char *dot = strrchr(rn_buf, '.');
	rn_sel_end = (!e->dir && dot && dot != rn_buf) ? (size_t)(dot - rn_buf) : strlen(rn_buf);   /* the name is selected, the extension is not */
	rn_sel = true; rn_caret = rn_sel_end;
	int v = 0; for (int i = 0; i < n_vis; i++) if (vis[i] == rn_idx) v = i;
	ensure_visible(v);
}

static void rename_commit(void) {
	if (rn_idx < 0 || rn_idx >= n_ents) { rn_idx = -1; return; }
	struct entry *e = &ents[rn_idx];
	rn_idx = -1;
	size_t hx = ext_hidden_at(e);
	if (hx && rn_buf[0]) { char t[256]; snprintf(t, sizeof t, "%s%s", rn_buf, e->name + hx); snprintf(rn_buf, sizeof rn_buf, "%s", t); }
	if (!rn_buf[0] || !strcmp(rn_buf, e->name)) return;
	if (strchr(rn_buf, '/')) { show_error("Rename", "A file name can't contain any of the following characters:\n/"); return; }
	char *np = g_build_filename(cwd, rn_buf, NULL);
	if (g_file_test(np, G_FILE_TEST_EXISTS)) { show_error("Rename", "A file with the name you specified already exists. Specify a different file name."); g_free(np); return; }
	GFile *a = g_file_new_for_path(e->path), *b = g_file_new_for_path(np);
	GError *err = NULL;
	if (g_file_move(a, b, G_FILE_COPY_NONE, NULL, NULL, NULL, &err)) { undo_group++; undo_push(U_RENAME, np, e->path); }
	else { show_error("Rename", err ? err->message : "Could not rename."); if (err) g_error_free(err); }
	g_object_unref(a); g_object_unref(b);
	char keep[256]; snprintf(keep, sizeof keep, "%s", rn_buf);
	g_free(np);
	load_dir(true);
	GPtrArray *one = g_ptr_array_new_with_free_func(g_free); g_ptr_array_add(one, g_build_filename(cwd, keep, NULL));
	select_names(one); g_ptr_array_unref(one);
}

/* A text field with a caret, as Vista's: the name part starts selected (typing replaces it and the extension stays), the arrows,
   Home and End move, Backspace and Delete erase around the caret, a character goes in at the caret */
static size_t rn_prev(size_t i) { if (i == 0) return 0; i--; while (i > 0 && (rn_buf[i] & 0xC0) == 0x80) i--; return i; }
static size_t rn_next(size_t i) { size_t n = strlen(rn_buf); if (i >= n) return n; i++; while (i < n && (rn_buf[i] & 0xC0) == 0x80) i++; return i; }
static void rn_cut_sel(void) { memmove(rn_buf, rn_buf + rn_sel_end, strlen(rn_buf + rn_sel_end) + 1); rn_caret = 0; rn_sel = false; }
static void rename_key(xkb_keysym_t sym, uint32_t key) {
	if (sym == XKB_KEY_Escape) { rn_idx = -1; return; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { rename_commit(); return; }
	size_t len = strlen(rn_buf);
	if (rn_caret > len) rn_caret = len;
	switch (sym) {
	case XKB_KEY_Left:  if (rn_sel) { rn_caret = 0; rn_sel = false; } else rn_caret = rn_prev(rn_caret); return;
	case XKB_KEY_Right: if (rn_sel) { rn_caret = rn_sel_end; rn_sel = false; } else rn_caret = rn_next(rn_caret); return;
	case XKB_KEY_Home: case XKB_KEY_KP_Home: rn_caret = 0; rn_sel = false; return;
	case XKB_KEY_End: case XKB_KEY_KP_End: rn_caret = len; rn_sel = false; return;
	case XKB_KEY_BackSpace:
		if (rn_sel) { rn_cut_sel(); return; }
		if (rn_caret > 0) { size_t a = rn_prev(rn_caret); memmove(rn_buf + a, rn_buf + rn_caret, len - rn_caret + 1); rn_caret = a; }
		return;
	case XKB_KEY_Delete: case XKB_KEY_KP_Delete:
		if (rn_sel) { rn_cut_sel(); return; }
		if (rn_caret < len) { size_t b = rn_next(rn_caret); memmove(rn_buf + rn_caret, rn_buf + b, len - b + 1); }
		return;
	}
	char u[16];
	int n = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
	if (n > 0 && (unsigned char)u[0] >= 0x20 && u[0] != 0x7f) {
		if (rn_sel) { rn_cut_sel(); len = strlen(rn_buf); }
		if (len + n < sizeof rn_buf) {   /* at the caret: with the name selected that is before the extension */
			memmove(rn_buf + rn_caret + n, rn_buf + rn_caret, len - rn_caret + 1);
			memcpy(rn_buf + rn_caret, u, n);
			rn_caret += n;
		}
	}
}

static void new_item(int what) {                    /* 0 folder, 1 shortcut, 2 text document, 3 rich text document */
	if (in_arc()) { arc_readonly(); return; }
	static const char *names[4] = { "New Folder", "New Shortcut", "New Text Document.txt", "New Rich Text Document.rtf" };
	char *p = unique_name(cwd, names[what], "");
	if (what == 0) { if (g_mkdir(p, 0755) != 0) { show_error("New Folder", "Could not create the folder."); g_free(p); return; } }
	else if (what == 1) { struct entry *e = only_selected(); if (!e || symlink(e->path, p) != 0) { show_error("Create Shortcut", "Select an item first, then create its shortcut."); g_free(p); return; } }
	else { FILE *f = fopen(p, "w"); if (!f) { show_error("New", "Could not create the file."); g_free(p); return; } if (what == 3) fputs("{\\rtf1\\ansi\n}\n", f); fclose(f); }
	undo_group++; undo_push(U_NEWDIR, p, NULL);
	load_dir(true);
	GPtrArray *one = g_ptr_array_new_with_free_func(g_free); g_ptr_array_add(one, g_strdup(p));
	select_names(one); g_ptr_array_unref(one);
	g_free(p);
	rename_begin();
}

/* New > one of the Vista list (shell/newitems.h); a Shortcut with an item selected links to it, otherwise asks which item (Browse) */
static void new_item_idx(int idx) {
	if (in_arc()) { arc_readonly(); return; }
	if (new_items[idx].kind == NEW_SHORTCUT) { if (only_selected()) new_item(1); else g_free(newitem_make(cwd, idx)); return; }
	char *p = newitem_make(cwd, idx);
	if (!p) { show_error("New", "Could not create the item."); return; }
	undo_group++; undo_push(U_NEWDIR, p, NULL);
	load_dir(true);
	GPtrArray *one = g_ptr_array_new_with_free_func(g_free); g_ptr_array_add(one, g_strdup(p));
	select_names(one); g_ptr_array_unref(one);
	g_free(p);
	rename_begin();
}

static void create_shortcut(void) {
	struct entry *e = only_selected();
	if (!e) return;
	char *p = unique_name(cwd, e->name, " - Shortcut");
	if (symlink(e->path, p) != 0) show_error("Create Shortcut", "Windows can't create a shortcut here.");
	else { undo_group++; undo_push(U_NEWDIR, p, NULL); load_dir(true); }
	g_free(p);
}

static void select_names(GPtrArray *paths) {
	for (int i = 0; i < n_ents; i++) {
		ents[i].sel = false;
		for (guint k = 0; k < paths->len; k++) {
			char *b = g_path_get_basename(g_ptr_array_index(paths, k));
			if (!strcmp(b, ents[i].name)) ents[i].sel = true;
			g_free(b);
		}
	}
	for (int v = 0; v < n_vis; v++) if (ents[vis[v]].sel) { anchor = v; ensure_visible(v); break; }
}
static void reload_after_job(void) { if (!confirm_mode) load_dir(true); }

/* ---- the Properties window, laid out as Vista's (measured on the VM): General / Details tabs, name field, Type, Location, sizes, dates, attributes, OK / Cancel / Apply ---- */
static struct {
	char path[PATH_MAX], name[256], type[96], loc[PATH_MAX], opens[96], size[96], disk[96], contains[64], created[96], modified[96], accessed[96];
	bool isdir, ro, hidden, ro0, hidden0, name_focus;
	int tab; struct rect tab_r[2], name_r, ro_r, hid_r;
} pr;
static void edit_key(char *buf, size_t cap, xkb_keysym_t sym, uint32_t key);

static void fmt_when(time_t t, char *out, size_t n) { struct tm tm; localtime_r(&t, &tm); strftime(out, n, "%A, %B %-d, %Y, %-I:%M:%S %p", &tm); }
static void count_tree(const char *path, long long *bytes, long long *blocks, int *files, int *dirs, int *budget) {
	DIR *d = opendir(path); if (!d) return;
	struct dirent *de;
	while ((de = readdir(d)) && *budget > 0) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
		(*budget)--;
		char *c = g_build_filename(path, de->d_name, NULL); struct stat st;
		if (lstat(c, &st) == 0) {
			if (S_ISDIR(st.st_mode)) { (*dirs)++; *blocks += st.st_blocks * 512LL; count_tree(c, bytes, blocks, files, dirs, budget); }
			else { (*files)++; *bytes += st.st_size; *blocks += st.st_blocks * 512LL; }
		}
		g_free(c);
	}
	closedir(d);
}

static void show_props_path(const char *path) {
	dlg_close();
	dlg.kind = D_PROPS;
	memset(&pr, 0, sizeof pr);
	struct stat st;
	struct entry fake = { 0 }, *e = NULL;
	{ gboolean unc = FALSE; char *ct0 = g_content_type_guess(path, NULL, 0, &unc); char *desc = ct0 ? g_content_type_get_description(ct0) : NULL;
	  bool isd = stat(path, &st) == 0 && S_ISDIR(st.st_mode);
	  if (!isd) { fake.type = desc ? desc : strdup("File"); fake.icon = icon_for_type(ct0); e = &fake; }
	  g_free(ct0); }
	if (stat(path, &st) != 0) memset(&st, 0, sizeof st);
	snprintf(pr.path, sizeof pr.path, "%s", path);
	pr.isdir = S_ISDIR(st.st_mode);
	dlg.icon = e ? e->icon : "folder";
	char *bn = g_path_get_basename(path);
	snprintf(pr.name, sizeof pr.name, "%s", bn);
	snprintf(dlg.title, sizeof dlg.title, "%s Properties", bn);
	g_free(bn);
	snprintf(pr.type, sizeof pr.type, "%s", e ? (e->type ? e->type : "File") : "File Folder");
	char *dir = g_path_get_dirname(path); snprintf(pr.loc, sizeof pr.loc, "%s", dir); g_free(dir);
	char a[48], b2[48];
	if (!pr.isdir) {
		fmt_bytes(st.st_size, a, sizeof a); snprintf(pr.size, sizeof pr.size, "%s (%lld bytes)", a, (long long)st.st_size);
		fmt_bytes((long long)st.st_blocks * 512, a, sizeof a); snprintf(pr.disk, sizeof pr.disk, "%s (%lld bytes)", a, (long long)st.st_blocks * 512);
		char *ct = g_content_type_guess(pr.name, NULL, 0, NULL); GAppInfo *ai = ct ? g_app_info_get_default_for_type(ct, FALSE) : NULL;
		snprintf(pr.opens, sizeof pr.opens, "%s", ai ? g_app_info_get_display_name(ai) : "Unknown application");
		if (ai) g_object_unref(ai); g_free(ct);
	} else {
		long long bytes = 0, blocks = st.st_blocks * 512LL; int files = 0, dirs = 0, budget = 30000;
		count_tree(path, &bytes, &blocks, &files, &dirs, &budget);
		fmt_bytes(bytes, a, sizeof a); fmt_bytes(blocks, b2, sizeof b2);
		snprintf(pr.size, sizeof pr.size, "%s (%lld bytes)", a, bytes); snprintf(pr.disk, sizeof pr.disk, "%s (%lld bytes)", b2, blocks);
		snprintf(pr.contains, sizeof pr.contains, "%d Files, %d Folders", files, dirs);
	}
	struct statx sx; time_t born = st.st_ctime;
	if (statx(AT_FDCWD, path, 0, STATX_BTIME, &sx) == 0 && (sx.stx_mask & STATX_BTIME)) born = sx.stx_btime.tv_sec;
	fmt_when(born, pr.created, sizeof pr.created); fmt_when(st.st_mtime, pr.modified, sizeof pr.modified); fmt_when(st.st_atime, pr.accessed, sizeof pr.accessed);
	pr.ro = pr.ro0 = !(st.st_mode & S_IWUSR);
	pr.hidden = pr.hidden0 = pr.name[0] == '.';
	/* the Details tab: a Property / Value list */
	int k = 0; struct tm tm; char t[64];
#define KV2(a, ...) do { snprintf(dlg.key2[k], 48, "%s", a); snprintf(dlg.val2[k], 200, __VA_ARGS__); k++; } while (0)
	KV2("Name", "%s", pr.name); KV2("Type", "%s", pr.type); KV2("Folder path", "%s", pr.loc);
	KV2("Size", "%s", pr.size);
	localtime_r(&st.st_ctime, &tm); strftime(t, sizeof t, "%x %H:%M", &tm); KV2("Date changed", "%s", t);
	localtime_r(&st.st_mtime, &tm); strftime(t, sizeof t, "%x %H:%M", &tm); KV2("Date modified", "%s", t);
	struct passwd *pw = getpwuid(st.st_uid); KV2("Owner", "%s", pw ? pw->pw_name : "?");
	KV2("Permissions", "%c%c%c%c%c%c%c%c%c", st.st_mode & S_IRUSR ? 'r' : '-', st.st_mode & S_IWUSR ? 'w' : '-', st.st_mode & S_IXUSR ? 'x' : '-', st.st_mode & S_IRGRP ? 'r' : '-', st.st_mode & S_IWGRP ? 'w' : '-', st.st_mode & S_IXGRP ? 'x' : '-', st.st_mode & S_IROTH ? 'r' : '-', st.st_mode & S_IWOTH ? 'w' : '-', st.st_mode & S_IXOTH ? 'x' : '-');
	if (e && !e->dir && !strcmp(e->icon, "image")) { gint iw = 0, ih = 0; if (gdk_pixbuf_get_file_info(path, &iw, &ih)) KV2("Dimensions", "%d x %d", iw, ih); }
#undef KV2
	dlg.nkv2 = k; dlg.nkv = 0;
	dlg_buttons(3, 0, "OK", "Cancel", "Apply");
}
static char props_arg[PATH_MAX];
static void show_props(void) {
	/* Properties is its own window, so it has the Vista frame and can be moved */
	if (in_arc()) return;
	struct entry *e = only_selected();
	const char *path = e ? e->path : cwd;
	if (fork() == 0) { setsid(); char self[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n > 0) { self[n] = 0; execl(self, self, "--props", path, (char *)NULL); } _exit(127); }
}

/* what OK and Apply do: rename, the Hidden flag (a leading dot) and the read-only bit */
static void props_apply(void) {
	char cur[PATH_MAX]; snprintf(cur, sizeof cur, "%s", pr.path);
	struct stat st;
	if (stat(cur, &st) == 0 && pr.ro != pr.ro0) {
		mode_t m = st.st_mode;
		if (pr.ro) m &= ~(S_IWUSR | S_IWGRP | S_IWOTH); else m |= S_IWUSR;
		if (!pr.isdir || true) chmod(cur, m);
		pr.ro0 = pr.ro;
	}
	char want[256]; snprintf(want, sizeof want, "%s", pr.name);
	if (pr.hidden != pr.hidden0) {
		if (pr.hidden && want[0] != '.') { char t2[256]; snprintf(t2, sizeof t2, ".%s", want); snprintf(want, sizeof want, "%s", t2); }
		else if (!pr.hidden && want[0] == '.') memmove(want, want + 1, strlen(want));
		snprintf(pr.name, sizeof pr.name, "%s", want); pr.hidden0 = pr.hidden;
	}
	char *old = g_path_get_basename(cur);
	if (want[0] && strcmp(want, old) && !strchr(want, '/')) {
		char *dir = g_path_get_dirname(cur), *np = g_build_filename(dir, want, NULL);
		if (access(np, F_OK) != 0 && rename(cur, np) == 0) { snprintf(pr.path, sizeof pr.path, "%s", np); snprintf(dlg.title, sizeof dlg.title, "%s Properties", want); }
		g_free(dir); g_free(np);
	}
	g_free(old);
	load_dir(true);
}

static void chooser_finish(bool ok, GPtrArray *paths);
static void arc_dialog_click(int kind, int b);
static bool dlg_extra_click(double px, double py);
static void dlg_click(int b) {
	int kind = dlg.kind;
	if (kind == D_TRASH || kind == D_DELETE) { bool yes = b == 0; dlg_close(); if (yes) { if (kind == D_TRASH || in_trash()) ui_play_sound("EmptyRecycleBin"); do_delete(kind == D_DELETE); } return; }
	if (kind == D_PROPS) { if (b == 0) { props_apply(); dlg_close(); } else if (b == 1) dlg_close(); else props_apply(); return; }
	if (kind == D_ERROR) { dlg_close(); return; }
	if (kind == D_MMDEL || kind == D_MMPROG || kind == D_MMPROPS || kind == D_MMREN || kind == D_MMADD) { mm_dlg_click(kind, b); return; }
	if (kind == D_BURNDEL) { bool yes = b == 0; const char *dv = bn_view_dev(); char dev[16]; snprintf(dev, sizeof dev, "%s", dv ? dv : ""); dlg_close(); if (yes && dev[0]) bn_delete_temp(dev); return; }
	if (kind == D_EXTRACT || kind == D_PASSWORD || kind == D_XPROGRESS) { arc_dialog_click(kind, b); return; }
	if (kind == D_OVERWRITE) {
		bool yes = b == 0; dlg_close();
		if (yes) { GPtrArray *o = g_ptr_array_new_with_free_func(g_free); g_ptr_array_add(o, g_strdup(ch_pending)); chooser_finish(true, o); g_ptr_array_unref(o); }
		return;
	}
	if (kind == D_PROGRESS) { if (job) { job->cancelled = true; g_cancellable_cancel(job->cancel); pthread_mutex_lock(&job->m); pthread_cond_broadcast(&job->c); pthread_mutex_unlock(&job->m); } return; }
	if (kind == D_CONFLICT && job && b == 3) {                                   /* Cancel: stop the whole copy */
		job->cancelled = true; g_cancellable_cancel(job->cancel);
		pthread_mutex_lock(&job->m); pthread_cond_broadcast(&job->c); pthread_mutex_unlock(&job->m);
		dlg.kind = D_PROGRESS; dlg_buttons(1, 0, "Cancel", NULL, NULL);
		return;
	}
	if (kind == D_CONFLICT && job) {
		pthread_mutex_lock(&job->m); job->answer = b; if (dlg.chk && job->items_total > 1) { job->all_set = 1; job->all_ans = b; } job->conflict = 2; pthread_cond_broadcast(&job->c); pthread_mutex_unlock(&job->m);
		dlg.kind = D_PROGRESS; dlg_buttons(1, 0, "Cancel", NULL, NULL); snprintf(dlg.title, sizeof dlg.title, "%s", job->kind == J_MOVE ? "Moving..." : "Copying...");
	}
}

static void draw_props(cairo_t *cr, double x, double y, int w, int h) {
		ui_set_face(cr); cairo_rectangle(cr, x + 6, y + 28, w - 12, h - 34); cairo_fill(cr);       /* the dialog face */
		/* the tab page */
		double px0 = x + 14.5, py0 = y + 55.5, pw = w - 29, ph = h - 99;
		set_page(cr); cairo_rectangle(cr, px0, py0, pw, ph); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		/* the tabs */
		static const char *tabn[2] = { "General", "Details" };
		double tx = x + 16;
		for (int i = 0; i < 2; i++) {
			int tw = ui_text_width(ui_font, tabn[i]) + 16;
			bool act = pr.tab == i;
			pr.tab_r[i] = (struct rect){ tx, y + (act ? 34 : 37), tw, act ? 22 : 19 };
			cairo_pattern_t *tg = cairo_pattern_create_linear(0, pr.tab_r[i].y, 0, pr.tab_r[i].y + pr.tab_r[i].h);
			if (ui_dark()) { double a = act ? 0.10 : 0.20, b = act ? 0.10 : 0.15; cairo_pattern_add_color_stop_rgb(tg, 0, a, a, a + 0.01); cairo_pattern_add_color_stop_rgb(tg, 1, b, b, b + 0.01); }
			else if (act) { cairo_pattern_add_color_stop_rgb(tg, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(tg, 1, 1, 1, 1); }
			else { cairo_pattern_add_color_stop_rgb(tg, 0, 244 / 255.0, 244 / 255.0, 244 / 255.0); cairo_pattern_add_color_stop_rgb(tg, 1, 222 / 255.0, 222 / 255.0, 222 / 255.0); }
			cairo_set_source(cr, tg); cairo_rectangle(cr, tx + 0.5, pr.tab_r[i].y + 0.5, tw - 1, pr.tab_r[i].h + (act ? 1 : 0)); cairo_fill_preserve(cr); cairo_pattern_destroy(tg);
			cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_stroke(cr);
			if (act) { set_page(cr); cairo_rectangle(cr, tx + 1, y + 55.5, tw - 2, 1.5); cairo_fill(cr); }
			ui_text(cr, ui_font, tabn[i], tx + 8, pr.tab_r[i].y + 3, tw - 16, 0, 0, 0, 0, 1, false);
			tx += tw + 2;
		}
		double lx = x + 28, vx = x + 102, ty = y + 122;
		if (pr.tab == 0) {
			draw_icon(cr, dlg.icon, 32, x + 30, y + 66);
			pr.name_r = (struct rect){ vx, y + 75, 245, 22 };
			set_page(cr); cairo_rectangle(cr, vx + 0.5, y + 75.5, 244, 21); cairo_fill_preserve(cr);
			cairo_set_source_rgb(cr, pr.name_focus ? 0.34 : 0.67, pr.name_focus ? 0.55 : 0.68, pr.name_focus ? 0.85 : 0.70); cairo_stroke(cr);
			edit_text(cr, (struct rect){ vx - 2, y + 75, 245, 22 }, pr.name, pr.name_focus, 1);
			#define SEP(yy) do { if (ui_dark()) cairo_set_source_rgb(cr, DK_LINE); else cairo_set_source_rgb(cr, 0.80, 0.80, 0.82); cairo_rectangle(cr, x + 28, y + (yy), 318, 1); cairo_fill(cr); } while (0)
			#define ROW(l, v) do { ui_text(cr, ui_font, l, lx, ty, 74, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, v, vx, ty, w - 130, 0, 0, 0, 0, 1, false); ty += 26; } while (0)
			SEP(109);
			ROW(pr.isdir ? "Type:" : "Type of file:", pr.type);
			if (!pr.isdir) ROW("Opens with:", pr.opens);
			ROW("Location:", pr.loc); ROW("Size:", pr.size); ROW("Size on disk:", pr.disk);
			if (pr.isdir) ROW("Contains:", pr.contains);
			double sy = ty; SEP(sy - y);
			ty = sy + 12;
			ROW("Created:", pr.created);
			if (!pr.isdir) { ROW("Modified:", pr.modified); ROW("Accessed:", pr.accessed); }
			sy = ty + 1; SEP(sy - y);
			ty = sy + 13;
			ui_text(cr, ui_font, "Attributes:", lx, ty, 74, 0, 0, 0, 0, 1, false);
			pr.ro_r = (struct rect){ vx, ty - 1, 240, 18 }; pr.hid_r = (struct rect){ vx, ty + 23, 90, 18 };
			ui_checkbox(cr, vx, ty + 1, pr.ro, true, inr(pr.ro_r, px - 0, py - 0), false);
			ui_text(cr, ui_font, pr.isdir ? "Read-only (Only applies to files in folder)" : "Read-only", vx + 18, ty, 240, 0, 0, 0, 0, 1, false);
			ui_checkbox(cr, vx, ty + 25, pr.hidden, true, false, false);
			ui_text(cr, ui_font, "Hidden", vx + 18, ty + 24, 60, 0, 0, 0, 0, 1, false);
			ui_button_frame(cr, x + 243, ty + 14, 103, 22, ui_button_state(false, false, false, false));
			ui_text(cr, ui_font, "Advanced...", x + 243, ty + 18, 103, 1, 0.55, 0.55, 0.55, 1, false);
			#undef SEP
			#undef ROW
		} else {
			double hy = y + 64;
			cairo_set_source_rgb(cr, 0.93, 0.95, 0.97); cairo_rectangle(cr, x + 16, hy, w - 32, 22); cairo_fill(cr);
			ui_text(cr, ui_font, "Property", x + 24, hy + 3, 100, 0, 0.2, 0.2, 0.2, 1, false);
			ui_text(cr, ui_font, "Value", x + 150, hy + 3, 100, 0, 0.2, 0.2, 0.2, 1, false);
			for (int i = 0; i < dlg.nkv2; i++) {
				ui_text(cr, ui_font, dlg.key2[i], x + 24, hy + 30 + i * 22, 120, 0, 0.3, 0.3, 0.3, 1, false);
				ui_text(cr, ui_font, dlg.val2[i], x + 150, hy + 30 + i * 22, w - 180, 0, 0, 0, 0, 1, false);
			}
		}
}

/* Vista's flying papers (shell32 AVI 165, 31 frames, 10 per second), drawn above the text of a copy or extract box */
static void draw_papers(cairo_t *cr, double x, double y) {
	static cairo_surface_t *fr[31]; static bool tried;
	if (!tried) { tried = true; for (int k = 0; k < 31; k++) { char ap[800]; snprintf(ap, sizeof ap, "%s/anim/copy_%02d.png", ui_assets_dir(), k); cairo_surface_t *im = cairo_image_surface_create_from_png(ap); if (cairo_surface_status(im) == CAIRO_STATUS_SUCCESS) fr[k] = im; else cairo_surface_destroy(im); } }
	cairo_surface_t *im = fr[(now_ms() / 100) % 31];
	if (im) { cairo_set_source_surface(cr, im, x + 8 + 14, y + 27 + 8); cairo_paint(cr); }
}

static bool dlg_in_win;                                                /* drawn into its own window: the compositor supplies the frame */
static void dlg_draw_page(cairo_t *cr);
static void dlg_draw(cairo_t *cr) {                                    /* the dialogs follow the dark mode: their dark text is drawn light */
	ui_dark_text(ui_dark()); dlg_draw_page(cr); ui_dark_text(false);
}
static void dlg_draw_page(cairo_t *cr) {
	if (dlg.kind == D_NONE) return;
	if (!dlg_in_win) { cairo_set_source_rgba(cr, 0, 0, 0, 0.10); cairo_rectangle(cr, 0, 0, G.w, G.h); cairo_fill(cr); }      /* a faint veil: the window behind is inactive */
	int w = dlg.kind == D_CONFLICT ? 472 : dlg.kind == D_PROPS ? 376 : 460, h = dlg.kind == D_PROPS ? 484 : dlg.kind == D_PROGRESS || dlg.kind == D_XPROGRESS ? 252 : dlg.kind == D_EXTRACT ? 206 : dlg.kind == D_PASSWORD ? 176 : dlg.kind == D_CONFLICT ? 473 : 150;
	bool vdel = dlg.kind == D_TRASH || dlg.kind == D_DELETE || dlg.kind == D_BURNDEL;                    /* the real Vista delete confirmation: 480x213 client */
	if (vdel) { w = 496; h = dlg.l2[0] ? 248 : 150; }
	if (dlg.kind == D_BURNDEL) { w = 434; h = 138; }                    /* Delete temporary files, as measured in the VM */
	if (dlg.kind == D_MMDEL) { w = 496; h = 214; } else if (dlg.kind == D_MMPROG) { w = 460; h = 252; } else if (dlg.kind == D_MMPROPS) { w = 376; h = 484; } else if (dlg.kind == D_MMREN) { w = 400; h = 150; } else if (dlg.kind == D_MMADD) { w = 500; h = mm_add_h(); }
	double x = dlg_in_win ? 0 : (G.w - w) / 2.0, y = dlg_in_win ? 0 : (G.h - h) / 2.0 - 20;
	dlg.box = (struct rect){ x, y, w, h };
	/* shadow, the frame (a glass title), the white page and the button bar */
	if (!dlg_in_win) for (int i = 6; i >= 1; i--) { cairo_set_source_rgba(cr, 0, 0, 0, 0.05); rrect(cr, x - i + 3, y - i + 5, w + 2 * i, h + 2 * i, 6 + i); cairo_fill(cr); }
	if (!dlg_in_win) {
	rrect(cr, x, y, w, h, 6);
	cairo_pattern_t *fg = cairo_pattern_create_linear(0, y, 0, y + 30);
	{ double gc[3] = { 0.216, 0.282, 0.349 }, ga = 0.45;                           /* the window glass colour (Window Color and Appearance), laid over a mid wallpaper tone */
	  char ap[600], ln[128]; snprintf(ap, sizeof ap, "%s/wayhorn/appearance", g_get_user_config_dir()); FILE *af = fopen(ap, "r"); double hh = -1, sa = 0.44, vv = 0.89, in = 0.4, wo = -1; int tr = 1;
	  if (af) { while (fgets(ln, sizeof ln, af)) { double x; int i; if (sscanf(ln, "hue=%lf", &x) == 1) hh = x; else if (sscanf(ln, "sat=%lf", &x) == 1) sa = x; else if (sscanf(ln, "bri=%lf", &x) == 1) vv = x; else if (sscanf(ln, "intensity=%lf", &x) == 1) in = x; else if (sscanf(ln, "transparency=%d", &i) == 1) tr = i; else if (sscanf(ln, "opacity=%lf", &x) == 1) wo = x; } fclose(af); }
	  if (hh >= 0) { double h6 = (hh - floor(hh)) * 6, f = h6 - (int)h6, pp = vv * (1 - sa), q = vv * (1 - sa * f), t = vv * (1 - sa * (1 - f)); switch ((int)h6 % 6) { case 0: gc[0] = vv; gc[1] = t; gc[2] = pp; break; case 1: gc[0] = q; gc[1] = vv; gc[2] = pp; break; case 2: gc[0] = pp; gc[1] = vv; gc[2] = t; break; case 3: gc[0] = pp; gc[1] = q; gc[2] = vv; break; case 4: gc[0] = t; gc[1] = pp; gc[2] = vv; break; default: gc[0] = vv; gc[1] = pp; gc[2] = q; } ga = tr ? 0.25 + 0.75 * in : 1; if (wo >= 0) ga = wo; }
	  double ba = ga * 0.8, bg3[3] = { 0.52, 0.70, 0.74 };
	  cairo_pattern_add_color_stop_rgb(fg, 0, bg3[0] * (1 - ba) + gc[0] * ba + 0.10, bg3[1] * (1 - ba) + gc[1] * ba + 0.10, bg3[2] * (1 - ba) + gc[2] * ba + 0.10);
	  cairo_pattern_add_color_stop_rgb(fg, 1, bg3[0] * (1 - ba) + gc[0] * ba, bg3[1] * (1 - ba) + gc[1] * ba, bg3[2] * (1 - ba) + gc[2] * ba); }
	cairo_set_source(cr, fg); cairo_fill(cr); cairo_pattern_destroy(fg);
	rrect(cr, x + 0.5, y + 0.5, w - 1, h - 1, 6); cairo_set_source_rgba(cr, 0, 0, 0, 0.55); cairo_set_line_width(cr, 1); cairo_stroke(cr);            /* the dark outer line and the light inner one */
	rrect(cr, x + 1.5, y + 1.5, w - 3, h - 3, 5); cairo_set_source_rgba(cr, 1, 1, 1, 0.45); cairo_stroke(cr);
	}
	if (vdel) ui_set_face(cr); else set_page(cr);
	cairo_rectangle(cr, vdel ? x + 8 : x + 6, y + (vdel ? 27 : 28), vdel ? w - 16 : w - 12, vdel ? h - 35 : h - 34); cairo_fill(cr);
	if (!dlg_in_win) ui_text(cr, ui_font, dlg.title, x + 12, y + 6, w - 60, 0, 0, 0, 0, 1, false);
	if (!dlg_in_win) { static cairo_surface_t *cb, *cg; char pp[800]; if (!cb) { snprintf(pp, sizeof pp, "%s/caption/focused_close_normal.png", ui_assets_dir()); cb = cairo_image_surface_create_from_png(pp); snprintf(pp, sizeof pp, "%s/caption/glyph_close_normal.png", ui_assets_dir()); cg = cairo_image_surface_create_from_png(pp); }
	  if (cairo_surface_status(cb) == CAIRO_STATUS_SUCCESS) { double bx = x + w - 49 - 6, by0 = y + 1; cairo_set_source_surface(cr, cb, bx, by0); cairo_paint(cr); if (cairo_surface_status(cg) == CAIRO_STATUS_SUCCESS) { cairo_set_source_surface(cr, cg, bx + floor((49 - 11) / 2.0), by0 + 5); cairo_paint(cr); } } }
	double by = y + h - 46;
	if (!vdel) { ui_set_face(cr); cairo_rectangle(cr, x + 6, by, w - 12, 40); cairo_fill(cr);
	if (ui_dark()) cairo_set_source_rgb(cr, DK_LINE); else cairo_set_source_rgb(cr, 0.87, 0.87, 0.87); cairo_rectangle(cr, x + 6, by, w - 12, 1); cairo_fill(cr); }

	double cx = x + 20, cy = y + 40;
	if (vdel) { draw_icon(cr, "recycle", 32, x + 8 + 15, y + 27 + 12); }
	else if (dlg.icon) { if (dlg.kind != D_PROPS) draw_icon(cr, dlg.icon, 32, cx, cy); cx += 46; }
	if (dlg.kind == D_PROPS) {
		draw_props(cr, x, y, w, h);
	} else if (dlg.kind == D_MMDEL || dlg.kind == D_MMPROG || dlg.kind == D_MMPROPS || dlg.kind == D_MMREN || dlg.kind == D_MMADD) {
		mm_dlg_draw(cr, x, y, w, h);
	} else if (dlg.kind == D_PROGRESS && job) {
		char buf[200];
		draw_papers(cr, x, y);
		cairo_translate(cr, 0, 56);
		pthread_mutex_lock(&job->m); char cur[256]; snprintf(cur, sizeof cur, "%s", job->cur); pthread_mutex_unlock(&job->m);
		snprintf(buf, sizeof buf, "%s %d item%s%s%s", job->kind == J_MOVE ? "Moving" : job->kind == J_COPY ? "Copying" : job->kind == J_TRASH ? "Deleting" : "Deleting", job->items_total, job->items_total == 1 ? "" : "s",
			job->dest_dir ? " to " : "", job->dest_dir ? job->dest_dir : "");
		ui_text(cr, ui_font, buf, x + 20, y + 40, w - 40, 0, 0, 0, 0, 1, false);
		double frac = job->total > 0 ? (double)__atomic_load_n(&job->done, __ATOMIC_RELAXED) / job->total : (job->items_total ? (double)job->items_done / job->items_total : 0);
		if (frac > 1) frac = 1;
		ui_text(cr, ui_font, cur[0] ? cur : "Discovering...", x + 20, y + 66, w - 40, 0, 0.3, 0.3, 0.3, 1, false);
		if (ui_vstyle_control(cr, "controls/progress_bar", 0, x + 20, y + 92, w - 40, 19)) {      /* an imported visual style's bar */
			if (frac > 0.002) ui_vstyle_control(cr, "controls/progress_fill", 0, x + 22, y + 94, (w - 44) * frac, 15);
		} else {
		rrect(cr, x + 20.5, y + 92.5, w - 41, 18, 3);                                              /* the green progress bar */
		cairo_set_source_rgb(cr, 0.93, 0.93, 0.93); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.55, 0.60, 0.65); cairo_stroke(cr);
		if (frac > 0.002) {
			rrect(cr, x + 22, y + 94, (w - 44) * frac, 15, 2);
			cairo_pattern_t *pg = cairo_pattern_create_linear(0, y + 94, 0, y + 109);
			cairo_pattern_add_color_stop_rgb(pg, 0, 0.55, 0.90, 0.55); cairo_pattern_add_color_stop_rgb(pg, 0.5, 0.15, 0.72, 0.18); cairo_pattern_add_color_stop_rgb(pg, 1, 0.35, 0.82, 0.35);
			cairo_set_source(cr, pg); cairo_fill(cr); cairo_pattern_destroy(pg);
			{ /* the light that runs along the bar */
				double bw = (w - 44) * frac, gx = fmod(now_ms() / 1000.0 * 120.0, bw + 60) - 60;
				cairo_save(cr); rrect(cr, x + 22, y + 94, bw, 15, 2); cairo_clip(cr);
				cairo_pattern_t *gl = cairo_pattern_create_linear(x + 22 + gx, 0, x + 22 + gx + 60, 0);
				cairo_pattern_add_color_stop_rgba(gl, 0, 1, 1, 1, 0); cairo_pattern_add_color_stop_rgba(gl, 0.5, 1, 1, 1, 0.45); cairo_pattern_add_color_stop_rgba(gl, 1, 1, 1, 1, 0);
				cairo_set_source(cr, gl); cairo_rectangle(cr, x + 22, y + 94, bw, 15); cairo_fill(cr); cairo_pattern_destroy(gl); cairo_restore(cr);
			}
		}
		}
		char a[48], b[48]; fmt_bytes(__atomic_load_n(&job->done, __ATOMIC_RELAXED), a, sizeof a); fmt_bytes(job->total, b, sizeof b);
		snprintf(buf, sizeof buf, "%s of %s", a, b);
		ui_text(cr, ui_font, buf, x + 20, y + 118, w - 40, 0, 0.3, 0.3, 0.3, 1, false);
		cairo_translate(cr, 0, -56);
	} else if (dlg.kind == D_XPROGRESS && xj) {
		char buf[PATH_MAX + 64];
		draw_papers(cr, x, y);
		cairo_translate(cr, 0, 56); char *bn = g_path_get_basename(xj->req.file);
		snprintf(buf, sizeof buf, "Extracting from '%s'", bn); g_free(bn);
		ui_text(cr, ui_font, buf, x + 20, y + 40, w - 40, 0, 0, 0, 0, 1, false);
		snprintf(buf, sizeof buf, "To: %s", xj->req.dest);
		ui_text(cr, ui_font, buf, x + 20, y + 66, w - 40, 0, 0.3, 0.3, 0.3, 1, false);
		double frac = __atomic_load_n(&xj->pct, __ATOMIC_RELAXED) / 100.0;
		rrect(cr, x + 20.5, y + 92.5, w - 41, 18, 3);
		cairo_set_source_rgb(cr, 0.93, 0.93, 0.93); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.55, 0.60, 0.65); cairo_stroke(cr);
		if (frac > 0.002) {
			rrect(cr, x + 22, y + 94, (w - 44) * frac, 15, 2);
			cairo_pattern_t *pg = cairo_pattern_create_linear(0, y + 94, 0, y + 109);
			cairo_pattern_add_color_stop_rgb(pg, 0, 0.55, 0.90, 0.55); cairo_pattern_add_color_stop_rgb(pg, 0.5, 0.15, 0.72, 0.18); cairo_pattern_add_color_stop_rgb(pg, 1, 0.35, 0.82, 0.35);
			cairo_set_source(cr, pg); cairo_fill(cr); cairo_pattern_destroy(pg);
		}
		snprintf(buf, sizeof buf, "%d%% complete", (int)(frac * 100));
		ui_text(cr, ui_font, buf, x + 20, y + 118, w - 40, 0, 0.3, 0.3, 0.3, 1, false);
		cairo_translate(cr, 0, -56);
	} else if (dlg.kind == D_EXTRACT || dlg.kind == D_PASSWORD) {
		bool ex = dlg.kind == D_EXTRACT;
		ui_text(cr, ex ? ui_font_bold : ui_font, dlg.l1, x + 20, y + 38, w - 40, 0, ex ? 0.0 : 0, ex ? 0.2 : 0, ex ? 0.6 : 0, 1, false);
		ui_text(cr, ui_font, dlg.l2, x + 20, y + 64, w - 40, 0, 0, 0, 0, 1, false);
		if (dlg.l3[0]) ui_text(cr, ui_font, dlg.l3, x + 20, y + 112, w - 40, 0, 0.75, 0.1, 0.1, 1, false);
		double ew = ex ? w - 40 - 90 : w - 40;
		dlg.edit_r = (struct rect){ x + 20, y + (ex ? 88 : 84), ew, 22 };
		set_page(cr); cairo_rectangle(cr, dlg.edit_r.x + 0.5, dlg.edit_r.y + 0.5, ew - 1, 21); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		char shown[PATH_MAX]; 
		if (dlg.mask) { int k = 0; for (const char *q = dlg.edit; *q; q++) if (((unsigned char)*q & 0xC0) != 0x80 && k < 60) { memcpy(shown + k * 3, "\xE2\x97\x8F", 3); k++; } shown[k * 3] = 0; }
		else snprintf(shown, sizeof shown, "%s", dlg.edit);
		int tw = ui_text_width(ui_font, shown); double tx = dlg.edit_r.x + 4;
		if (tw > ew - 12) { const char *q = shown; while (*q && ui_text_width(ui_font, q) > ew - 12) q++; snprintf(shown, sizeof shown, "%s", q); tw = ui_text_width(ui_font, shown); }
		ui_text(cr, ui_font, shown, tx, dlg.edit_r.y + 3, ew - 8, 0, 0, 0, 0, 1, false);
		if ((now_ms() / 500) % 2 == 0) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, tx + tw + 1, dlg.edit_r.y + 4, 1, 14); cairo_fill(cr); }
		if (ex) {
			dlg.browse_r = (struct rect){ x + w - 20 - 80, y + 87, 80, 24 };
			ui_button_frame(cr, dlg.browse_r.x, dlg.browse_r.y, dlg.browse_r.w, dlg.browse_r.h, ui_button_state(true, inr(dlg.browse_r, px, py), false, false));
			ui_text_mn(cr, ui_font, "B&rowse...", dlg.browse_r.x, dlg.browse_r.y + 4, dlg.browse_r.w, 1, 0, 0, 0, 1, false);
			dlg.chk_r = (struct rect){ x + 20, y + 124, 260, 16 };
			ui_checkbox(cr, x + 20, y + 125, dlg.chk, true, inr(dlg.chk_r, px, py), false);
			ui_text(cr, ui_font, "Show extracted files when complete", x + 38, y + 123, 380, 0, 0, 0, 0, 1, false);
		}
	} else if (dlg.kind == D_CONFLICT && job) {
		/* Vista's "Copy File" box: three big choices, the two files shown under the first two (measured from the real one) */
		double ox = x + 8, oy = y + 27;
		const bool mv = job->kind == J_MOVE;
		char name[256], nn[256], dir[256], src[1024], sz[2][64], dt[2][64]; goffset csz[2]; time_t cmt[2];
		pthread_mutex_lock(&job->m);
		snprintf(name, sizeof name, "%s", job->conflict_name); snprintf(nn, sizeof nn, "%s", job->conflict_new);
		snprintf(dir, sizeof dir, "%s", job->conflict_dir); snprintf(src, sizeof src, "%s", job->conflict_src);
		csz[0] = job->csize[0]; csz[1] = job->csize[1]; cmt[0] = job->cmtime[0]; cmt[1] = job->cmtime[1];
		pthread_mutex_unlock(&job->m);
		for (int k = 0; k < 2; k++) { fmt_bytes(csz[k], sz[k], sizeof sz[k]); struct tm tm; localtime_r(&cmt[k], &tm); strftime(dt[k], sizeof dt[k], "%x %H:%M", &tm); }
		char *sdir = g_path_get_dirname(src);
		char stem[256]; { const char *dot = strrchr(name, '.'); snprintf(stem, sizeof stem, "%.*s", dot && dot != name ? (int)(dot - name) : (int)strlen(name), name); }   /* "a (C:\t1)": the name without its extension, and the folder */
		char *loc[2] = { g_strdup_printf("%s (%s)", stem, sdir), g_strdup_printf("%s (%s)", stem, dir) };
		const char *ct = g_content_type_guess(name, NULL, 0, NULL);
		const char *ic = icon_for_type(ct);
		const char *tl[3] = { mv ? "Move and Replace" : "Copy and Replace", mv ? "Don't move" : "Don't copy", mv ? "Move, but keep both files" : "Copy, but keep both files" };
		char d0[200], d2[300];
		snprintf(d0, sizeof d0, "Replace the file in the destination folder with the file you are %s:", mv ? "moving" : "copying");
		snprintf(d2, sizeof d2, "The file you are %s will be renamed \"%s\"", mv ? "moving" : "copying", nn);
		const char *ds[3] = { d0, "No files will be changed. Leave this file in the destination folder:", d2 };
		ui_text(cr, "Segoe UI 12", "There is already a file with the same name in this location.", ox + 16, oy + 17, 430, 0, HDG, 1, false);
		ui_text(cr, ui_font, "Click the file you want to keep", ox + 16, oy + 40, 430, 0, 0, 0, 0, 1, false);
		for (int k = 0; k < 3; k++) {
			double y0 = oy + 71 + k * 128;
			dlg.br[k] = (struct rect){ ox + 14, y0 - 7, 428, k < 2 ? 118 : 52 };
			if (dlg.hover == k) { rrect(cr, dlg.br[k].x + 0.5, dlg.br[k].y + 0.5, dlg.br[k].w - 1, dlg.br[k].h - 1, 3); cairo_set_source_rgba(cr, 0.80, 0.90, 0.99, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.49, 0.69, 0.93); cairo_stroke(cr); }
			cairo_new_path(cr); cairo_set_source_rgb(cr, 0.10, 0.62, 0.15);               /* the green arrow before the choice */
			cairo_move_to(cr, ox + 24, y0 + 7); cairo_line_to(cr, ox + 31, y0 + 7); cairo_line_to(cr, ox + 31, y0 + 3); cairo_line_to(cr, ox + 37, y0 + 9);
			cairo_line_to(cr, ox + 31, y0 + 15); cairo_line_to(cr, ox + 31, y0 + 11); cairo_line_to(cr, ox + 24, y0 + 11); cairo_close_path(cr); cairo_fill(cr);
			ui_text(cr, "Segoe UI 11", tl[k], ox + 41, y0, 400, 0, HDG, 1, false);
			ui_text(cr, ui_font, ds[k], ox + 41, y0 + 19, 400, 0, HDG, 1, false);
			if (k < 2) {
				draw_icon(cr, ic, 48, ox + 43, y0 + 42);
				ui_text(cr, ui_font, name, ox + 111, y0 + 38, 330, 0, 0, 0, 0, 1, false);
				ui_text(cr, ui_font, loc[k], ox + 111, y0 + 53, 330, 0, HDG, 1, false);
				char l[160]; snprintf(l, sizeof l, "Size: %s", sz[k]); ui_text(cr, ui_font, l, ox + 111, y0 + 68, 330, 0, 0, 0, 0, 1, false);
				snprintf(l, sizeof l, "Date modified: %s", dt[k]); ui_text(cr, ui_font, l, ox + 111, y0 + 82, 330, 0, 0, 0, 0, 1, false);
			}
		}
		g_free(sdir); g_free(loc[0]); g_free(loc[1]);
		if (job->items_total > 1) {            /* in the button bar, left */
			dlg.chk_r = (struct rect){ ox + 16, oy + 412, 220, 18 };
			ui_checkbox(cr, ox + 16, oy + 413, dlg.chk, true, inr(dlg.chk_r, px, py), false);
			ui_text(cr, ui_font, "Do this for all current items", ox + 35, oy + 411, 300, 0, 0, 0, 0, 1, false);
		} else dlg.chk_r = (struct rect){ 0, 0, 0, 0 };
	} else if (vdel) {
		double ox = x + 8, oy = y + 27;
		{ char l1[300]; snprintf(l1, sizeof l1, "%s", dlg.l1); int ln = 0; char *sv = NULL;      /* one line per "\n" */
		  for (char *q = strtok_r(l1, "\n", &sv); q; q = strtok_r(NULL, "\n", &sv)) ui_text(cr, ui_font, q, ox + 60, oy + 16 + 15 * ln++, w - 72, 0, 0, 0, 0, 1, false); }
		if (dlg.l2[0]) {
			cairo_surface_t *big = icon(dlg.icon, 256);
			if (big) { cairo_save(cr); cairo_translate(cr, ox + 66, oy + 42); cairo_scale(cr, 96.0 / cairo_image_surface_get_width(big), 96.0 / cairo_image_surface_get_height(big)); cairo_set_source_surface(cr, big, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr); }
			ui_text(cr, ui_font, dlg.l2, ox + 191, oy + 41, w - 220, 0, 0, 0, 0, 1, false);
			char l3[300]; snprintf(l3, sizeof l3, "%s", dlg.l3); int ln = 0; for (char *q = strtok(l3, "|"); q; q = strtok(NULL, "|")) ui_text(cr, ui_font, q, ox + 191, oy + 58 + 16 * ln++, w - 220, 0, 0, 0, 0, 1, false);
		}
	} else {
		ui_text(cr, ui_font_bold, dlg.l1, cx, cy - 2, w - cx + x - 20, 0, HDG, 1, false);
		if (dlg.l2[0]) ui_text(cr, ui_font, dlg.l2, cx, cy + 26, w - cx + x - 20, 0, 0, 0, 0, 1, false);
		if (dlg.l3[0]) ui_text(cr, ui_font, dlg.l3, cx, cy + 44, w - cx + x - 20, 0, 0.35, 0.35, 0.35, 1, false);
	}
	/* the buttons, right-aligned */
	double bx = x + w - 14;
	for (int i = dlg.nbtn - 1; i >= 0; i--) {
		int bw = dlg.kind == D_CONFLICT ? 190 : vdel ? 86 : 76;
		if (dlg.kind == D_CONFLICT) { if (i == 3) dlg.br[3] = (struct rect){ x + 8 + 456 - 23 - 73, y + 27 + 409, 73, 23 }; }
		else if (vdel) { if (i == dlg.nbtn - 1) bx = x + w - 23; bx -= bw; dlg.br[i] = (struct rect){ bx, y + h - 8 - 36, bw, 24 }; bx -= 8; }
		else { bx -= bw; dlg.br[i] = (struct rect){ bx, by + 9, bw, 23 }; bx -= 8; }
		bool hot = dlg.hover == i;
		if (dlg.kind == D_CONFLICT && i < 3) {
			/* drawn with the choices above */
		} else {
			ui_button_frame(cr, dlg.br[i].x, dlg.br[i].y, dlg.br[i].w, dlg.br[i].h, ui_button_state(true, hot, hot && mouse_down, i == dlg.def));
			ui_text_mn(cr, ui_font, dlg.btn[i], dlg.br[i].x, dlg.br[i].y + 4, dlg.br[i].w, 1, 0, 0, 0, 1, false);
		}
	}
	if (dlg.kind == D_CONFLICT) dlg.hover = dlg.hover;
}

/* ---- wayhorn-explorer --confirm-delete [--permanent] PATH...: just Vista's delete dialog, for the desktop and other shell parts ---- */
static char *confirm_args[4096]; static int n_confirm; static char confirm_dest[PATH_MAX]; static bool confirm_cut;
static void confirm_setup(void) {
	if (confirm_dest[0]) {                                              /* --copy-to: the copy / move engine with its progress and conflict windows */
		GPtrArray *src = g_ptr_array_new_with_free_func(g_free);
		for (int i = 0; i < n_confirm; i++) g_ptr_array_add(src, g_strdup(confirm_args[i]));
		if (!src->len) { g_ptr_array_unref(src); return; }
		undo_group++; job_start(confirm_cut ? J_MOVE : J_COPY, src, confirm_dest); confirm_started = true; redraw(); return;
	}
	free_entries(); ents = calloc(n_confirm + 1, sizeof *ents); vis = calloc(n_confirm + 1, sizeof *vis);
	for (int i = 0; i < n_confirm; i++) {
		struct entry *e = &ents[n_ents]; struct stat st; if (stat(confirm_args[i], &st) != 0 && lstat(confirm_args[i], &st) != 0) continue;
		memset(e, 0, sizeof *e); e->path = strdup(confirm_args[i]); char *bn = g_path_get_basename(e->path); e->name = strdup(bn); g_free(bn);
		e->dir = S_ISDIR(st.st_mode); e->size = st.st_size; e->mtime = st.st_mtime; e->sel = true;
		if (e->dir) { e->type = strdup("File Folder"); e->icon = "folder"; }
		else { gboolean unc = FALSE; char *ct = g_content_type_guess(e->name, NULL, 0, &unc), *desc = g_content_type_get_description(ct); e->type = desc ? strdup(desc) : strdup("File"); e->icon = icon_for_type(ct); e->thumb = vt_thumb_can(ct); g_free(desc); g_free(ct); }
		n_ents++;
	}
	if (n_ents) { ask_delete(confirm_perm); confirm_started = true; }
	redraw();
}

/* ---- dialogs as windows of their own (the compositor draws the real glass frame, buttons, shadow and taskbar entry) ---- */
static struct { struct wl_surface *surf; struct xdg_surface *xs; struct xdg_toplevel *top; bool conf; int cw, ch; } DW;
static void dlgw_geom(int *w, int *h) {
	int ww = dlg.kind == D_CONFLICT ? 472 : dlg.kind == D_PROPS ? 376 : 460, hh = dlg.kind == D_PROPS ? 484 : dlg.kind == D_PROGRESS || dlg.kind == D_XPROGRESS ? 252 : dlg.kind == D_EXTRACT ? 206 : dlg.kind == D_PASSWORD ? 176 : dlg.kind == D_CONFLICT ? 473 : 150;
	if (dlg.kind == D_TRASH || dlg.kind == D_DELETE) { ww = 496; hh = dlg.l2[0] ? 248 : 150; }
	if (dlg.kind == D_BURNDEL) { ww = 434; hh = 138; }
	if (dlg.kind == D_MMDEL) { ww = 496; hh = 214; } else if (dlg.kind == D_MMPROG) { ww = 460; hh = 252; } else if (dlg.kind == D_MMPROPS) { ww = 376; hh = 484; } else if (dlg.kind == D_MMREN) { ww = 400; hh = 150; } else if (dlg.kind == D_MMADD) { ww = 500; hh = mm_add_h(); }
	*w = ww; *h = hh;
}
static void dlgw_xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); DW.conf = true; redraw(); }
static const struct xdg_surface_listener dlgw_xs_listener = { dlgw_xs_configure };
static void dlgw_top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st) { (void)d; (void)t; (void)w; (void)h; (void)st; }
static void dlgw_top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; if (dlg.nbtn > 0) dlg_click(dlg.kind == D_CONFLICT ? 3 : dlg.nbtn - 1); else dlg_close(); redraw(); }
static const struct xdg_toplevel_listener dlgw_top_listener = { .configure = dlgw_top_configure, .close = dlgw_top_close };
static void dlgw_destroy(void) {
	if (!DW.surf) return;
	xdg_toplevel_destroy(DW.top); xdg_surface_destroy(DW.xs); wl_surface_destroy(DW.surf);
	memset(&DW, 0, sizeof DW);
}
static void dlgw_sync(void) {
	if (!dlg.kind || props_mode || dlg.kind == D_PROPS) { dlgw_destroy(); return; }
	int w, h; dlgw_geom(&w, &h);
	if (!DW.surf) {
		DW.cw = w - 16; DW.ch = h - 35;
		DW.surf = wl_compositor_create_surface(G.compositor);
		DW.xs = xdg_wm_base_get_xdg_surface(G.wm, DW.surf);
		xdg_surface_add_listener(DW.xs, &dlgw_xs_listener, NULL);
		DW.top = xdg_surface_get_toplevel(DW.xs);
		xdg_toplevel_add_listener(DW.top, &dlgw_top_listener, NULL);
		xdg_toplevel_set_title(DW.top, dlg.title); xdg_toplevel_set_app_id(DW.top, "wayhorn-dialog");
		if (!confirm_mode) xdg_toplevel_set_parent(DW.top, G.top);
		xdg_toplevel_set_min_size(DW.top, DW.cw, DW.ch); xdg_toplevel_set_max_size(DW.top, DW.cw, DW.ch);
		wl_surface_commit(DW.surf);
		return;
	}
	if (!DW.conf) return;
	{ static char last_title[64]; if (strcmp(last_title, dlg.title)) { snprintf(last_title, sizeof last_title, "%s", dlg.title); xdg_toplevel_set_title(DW.top, dlg.title); } }
	int cw = w - 16, ch = h - 35;
	if (cw != DW.cw || ch != DW.ch) { DW.cw = cw; DW.ch = ch; xdg_toplevel_set_min_size(DW.top, cw, ch); xdg_toplevel_set_max_size(DW.top, cw, ch); }
	int stride = cw * 4; size_t size = (size_t)stride * ch;
	int fd = memfd_create("wayhorn-explorer-dlg", MFD_CLOEXEC); if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, cw, ch, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buffer_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, cw, ch, stride);
	cairo_t *cr = cairo_create(cs);
	cairo_translate(cr, -8, -27);                                       /* dialog coordinates: the client area starts at (8, 27) of the frame */
	dlg_in_win = true; dlg_draw(cr); dlg_in_win = false;
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(DW.surf, wb, 0, 0); wl_surface_damage_buffer(DW.surf, 0, 0, cw, ch); wl_surface_commit(DW.surf);
}

static bool dlgw_active(void) { return DW.surf != NULL; }
static void dlg_motion(double x, double y) {
	int h = -1;
	for (int i = 0; i < dlg.nbtn; i++) if (inr(dlg.br[i], x, y)) h = i;
	dlg.hover = h;
}

static void dlg_key(xkb_keysym_t sym, uint32_t key) {
	if ((dlg.kind == D_EXTRACT || dlg.kind == D_PASSWORD || dlg.kind == D_MMREN) && sym != XKB_KEY_Return && sym != XKB_KEY_KP_Enter && sym != XKB_KEY_Escape && sym != XKB_KEY_Tab) { edit_key(dlg.edit, sizeof dlg.edit, sym, key); return; }
	if (dlg.kind == D_MMPROPS && mm_props_key(sym, key)) return;
	if (dlg.kind == D_PROPS && pr.name_focus && sym != XKB_KEY_Return && sym != XKB_KEY_KP_Enter && sym != XKB_KEY_Escape && sym != XKB_KEY_Tab) { edit_key(pr.name, sizeof pr.name, sym, key); return; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) dlg_click(dlg.def);
	else if (sym == XKB_KEY_Escape) {
		if (dlg.kind == D_TRASH || dlg.kind == D_DELETE || dlg.kind == D_BURNDEL || dlg.kind == D_MMDEL) dlg_click(1);
		else if (dlg.kind == D_PROGRESS || dlg.kind == D_XPROGRESS || dlg.kind == D_MMPROG) dlg_click(0);
		else if (dlg.kind == D_EXTRACT || dlg.kind == D_PASSWORD) dlg_click(1);
		else if (dlg.kind == D_CONFLICT) dlg_click(3);
		else dlg_close();
	} else if (sym == XKB_KEY_y && (dlg.kind == D_TRASH || dlg.kind == D_DELETE || dlg.kind == D_BURNDEL || dlg.kind == D_MMDEL)) dlg_click(0);
	else if (sym == XKB_KEY_n && (dlg.kind == D_TRASH || dlg.kind == D_DELETE || dlg.kind == D_BURNDEL || dlg.kind == D_MMDEL)) dlg_click(1);
}

