/* wayhorn-explorer: navigation (history, the address) and the left pane.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- navigation ---------- */

static bool page_window(void);
static void set_title(void) {
	static bool named; if (named && !games_mode && page_window()) return;  /* Wayhorn Update and the like keep their name (the first call is the window's start) */
	named = true;
	if (!G.top || welcome_mode || cp_mode || system_mode) return;      /* pages with a title of their own, whatever folder is behind them */
	const char *b = strrchr(cwd, '/');
	if (games_mode) { xdg_toplevel_set_title(G.top, mm_mode ? "Wayhorn Memento" : "Games"); return; }
	{ const char *bn = bn_view_name(); if (bn) { xdg_toplevel_set_title(G.top, bn); return; } }
	if (ch_title[0]) { xdg_toplevel_set_title(G.top, ch_title); return; }
	if (printers) { xdg_toplevel_set_title(G.top, "Printers"); return; }
	if (computer) { xdg_toplevel_set_title(G.top, "Computer"); return; }
	if (recent) { xdg_toplevel_set_title(G.top, "Recently Changed"); return; }
	{ char tp[PATH_MAX]; snprintf(tp, sizeof tp, "%s/Trash/files", g_get_user_data_dir()); if (!strcmp(cwd, tp)) { xdg_toplevel_set_title(G.top, "Recycle Bin"); return; } }
	{ int dr = drive_of(cwd); if (dr >= 0 && !strcmp(drives[dr].mount, cwd)) { xdg_toplevel_set_title(G.top, drives[dr].name); return; } }   /* a drive's top: its name */
	xdg_toplevel_set_title(G.top, !strcmp(cwd, "/") ? "Computer" : (b && b[1] ? b + 1 : cwd));
}

static bool nav_to(const char *path, bool push) {
	char real[PATH_MAX];
	if (strcmp(path, cwd)) ui_play_sound("Navigating");                   /* Vista's click: Start Navigation */
	{ char af[PATH_MAX], sb[PATH_MAX]; if (!chooser && strncmp(path, "computer:", 9) && arc_split(path, af, sb)) return arc_nav(af, sb, push); }
	arc_drop();
	if (!strncmp(path, "burn:", 5) || !strncmp(path, "nodisc:", 7) || !strncmp(path, "mount:", 6)) return bn_nav(path, push);   /* disc drives */
	if (!strncmp(path, "gvol:", 5) || !strncmp(path, "nomedia:", 8)) return vm_open(path, push);   /* a volume to mount first, an empty card slot */
	if (!strcmp(path, "printers:")) {
		recent = computer = false; printers = true; view_mode = V_TILES;
		if (push) { if (hn > 0 && hpos < hn - 1) hn = hpos + 1; if (hn == HMAX) { memmove(hist[0], hist[1], (HMAX - 1) * PATH_MAX); hn--; } snprintf(hist[hn++], PATH_MAX, "printers:"); hpos = hn - 1; }
		search[0] = 0; anchor = -1; load_dir(false); set_title(); return true;
	}
	if (!strcmp(path, "computer:")) {
		recent = printers = false; computer = true;
		if (push) { if (hn > 0 && hpos < hn - 1) hn = hpos + 1; if (hn == HMAX) { memmove(hist[0], hist[1], (HMAX - 1) * PATH_MAX); hn--; } snprintf(hist[hn++], PATH_MAX, "computer:"); hpos = hn - 1; }
		search[0] = 0; anchor = -1; load_dir(false); set_title(); return true;
	}
	if (!strcmp(path, "recent:")) {
		computer = printers = false; recent = true;
		if (push) { if (hn > 0 && hpos < hn - 1) hn = hpos + 1; if (hn == HMAX) { memmove(hist[0], hist[1], (HMAX - 1) * PATH_MAX); hn--; } snprintf(hist[hn++], PATH_MAX, "recent:"); hpos = hn - 1; }
		search[0] = 0; anchor = -1; load_dir(false); set_title(); return true;
	}
	if (!realpath(path, real)) return false;
	struct stat st;
	if (stat(real, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
	if (access(real, R_OK | X_OK) != 0) { snprintf(status_msg, sizeof status_msg, "Access is denied: %s", real); return false; }
	if (push) {
		if (hn > 0 && hpos < hn - 1) hn = hpos + 1;                    /* a new place drops the forward history */
		if (hn == HMAX) { memmove(hist[0], hist[1], (HMAX - 1) * PATH_MAX); hn--; }
		snprintf(hist[hn++], PATH_MAX, "%s", real);
		hpos = hn - 1;
	}
	snprintf(cwd, sizeof cwd, "%s", real);
	if (recent) { recent = false; sort_col = 0; sort_asc = true; }
	computer = printers = false;
	search[0] = 0; anchor = -1;
	load_dir(false);
	set_title();
	return true;
}
static bool arc_nav(const char *file, const char *sub, bool push) {
	if (!arc_cur || strcmp(arc_file, file)) {
		int st; struct arc *a = arcfs_load(file, arc_pw(file), &st);
		if (st == ARC_NEED_PASSWORD) {
			snprintf(pw_nav.file, PATH_MAX, "%s", file); snprintf(pw_nav.sub, PATH_MAX, "%s", sub); pw_nav.push = push; pw_nav.on = true;
			bool retry = pw_file[0] && !strcmp(pw_file, file);
			arcfs_free(a); ask_password(file, retry); return true;
		}
		if (st != ARC_OK) { arc_open_dialog_error(a); arcfs_free(a); return false; }
		arc_drop(); arc_cur = a; snprintf(arc_file, sizeof arc_file, "%s", file);
		{ char *c = g_strdup_printf("%s/wayhorn/arc", g_get_user_cache_dir()); g_mkdir_with_parents(c, 0755); char *cmd = g_strdup_printf("find '%s' -mindepth 1 -maxdepth 1 -mtime +2 -exec rm -rf {} +", c); g_spawn_command_line_async(cmd, NULL); g_free(cmd); g_free(c); }   /* old extracted copies */
	}
	snprintf(arc_sub, sizeof arc_sub, "%s", sub);
	char target[PATH_MAX]; if (sub[0]) snprintf(target, sizeof target, "%s/%s", file, sub); else snprintf(target, sizeof target, "%s", file);
	if (push) {
		if (hn > 0 && hpos < hn - 1) hn = hpos + 1;
		if (hn == HMAX) { memmove(hist[0], hist[1], (HMAX - 1) * PATH_MAX); hn--; }
		snprintf(hist[hn++], PATH_MAX, "%s", target); hpos = hn - 1;
	}
	snprintf(cwd, sizeof cwd, "%s", target);
	if (recent) { recent = false; sort_col = 0; sort_asc = true; }
	computer = printers = false;
	search[0] = 0; anchor = -1;
	load_dir(false); set_title();
	return true;
}
static bool ua_can_back(void); static bool ua_go_back(void);
static int ua_page_now(void); static const char *ua_crumb_now(void); static void draw_ua_page(cairo_t *cr);
static int pw_page_now(void); static const char *pw_crumb_now(void); static void draw_pw_page(cairo_t *cr); static bool pw_can_back(void); static bool pw_go_back(void); static void pw_load(void);
struct pwplan; static int pw_plan_count(void); static const char *pw_plan_name(int i); static int pw_plan_base(int i); static int pw_active_plan(void);
static void ua_frame(cairo_t *cr, cairo_surface_t *pic, double x, double y, double size); static cairo_surface_t *ua_user_pic(const char *login); static const char *ua_me(void);
static bool perf_can_back(void); static bool perf_go_back(void); static void draw_perf(cairo_t *cr); static const char *perf_crumb(void);
static bool can_back(void) { return perf_can_back() || ua_can_back() || pw_can_back() || (dfp_mode && dfp_sp > 0) || hpos > 0; }
static bool can_fwd(void) { return hpos < hn - 1; }
static void go_back(void) { if (perf_go_back() || ua_go_back() || pw_go_back() || (dfp_mode && dfp_back())) return; if (hpos > 0) { hpos--; nav_to(hist[hpos], false); } }
static void go_fwd(void) { if (can_fwd()) { hpos++; nav_to(hist[hpos], false); } }
static void go_up(void) {
	if (!strcmp(cwd, "/")) return;
	char up[PATH_MAX];
	snprintf(up, sizeof up, "%s", cwd);
	char *s = strrchr(up, '/');
	if (s == up) up[1] = 0; else if (s) *s = 0;
	nav_to(up, true);
}

/* Open a file with its default application. GIO reads the launcher the way the spec says (a quoted Exec= path, Terminal=,
 * %f/%U); xdg-open's generic mode, the one it uses on any desktop it does not know, runs a quoted path with the quotes
 * still on and so opened nothing. xdg-open stays as the fallback for a type GIO has no application for. */
/* a file opened from here goes in the desktop's list of recent files (recently-used.xbel), under the program that opens it:
 * the Start menu's Recent Items and the taskbar's jump lists read it. Not when "Store ... recently opened files" is off. */
static void note_recent(const char *path, GAppInfo *app) {
	if (!path || path[0] != '/' || access(path, F_OK) != 0) return;
	const char *cache = g_get_user_cache_dir(); if (!strncmp(path, cache, strlen(cache)) || (!strncmp(path, "/tmp/", 5) && strncmp(path, g_get_home_dir(), strlen(g_get_home_dir())))) return;     /* a file out of an archive */
	char *cp = g_build_filename(g_get_home_dir(), ".config", "wayhorn", "startmenu", NULL), *cs = NULL; bool on = true;
	if (g_file_get_contents(cp, &cs, NULL, NULL)) on = strncmp(cs, "store_files=0", 13) && !strstr(cs, "\nstore_files=0");
	g_free(cs); g_free(cp); if (!on) return;
	char *xp = g_build_filename(g_get_user_data_dir(), "recently-used.xbel", NULL), *uri = g_filename_to_uri(path, NULL, NULL); GBookmarkFile *b = g_bookmark_file_new(); GError *err = NULL;
	if (uri && (g_bookmark_file_load_from_file(b, xp, &err) || g_error_matches(err, G_FILE_ERROR, G_FILE_ERROR_NOENT))) {     /* a list that cannot be read is left alone */
		char *mime = g_content_type_guess(path, NULL, 0, NULL), *id = g_strdup(app && g_app_info_get_id(app) ? g_app_info_get_id(app) : "wayhorn-explorer");
		if (g_str_has_suffix(id, ".desktop")) id[strlen(id) - 8] = 0;
		const char *ex = app ? g_app_info_get_executable(app) : NULL; char *cmd = g_strdup_printf("%s %%u", ex ? ex : "xdg-open"); GDateTime *now = g_date_time_new_now_utc();
		g_bookmark_file_set_mime_type(b, uri, mime); g_bookmark_file_add_application(b, uri, id, cmd); g_bookmark_file_set_modified_date_time(b, uri, now); g_bookmark_file_set_visited_date_time(b, uri, now);
		g_bookmark_file_to_file(b, xp, NULL); if (chmod(xp, 0600)) {}
		g_date_time_unref(now); g_free(cmd); g_free(id); g_free(mime);
	}
	if (err) g_error_free(err);
	g_bookmark_file_free(b); g_free(uri); g_free(xp);
}
static void open_default(const char *path) {
	{ char *ty = g_content_type_guess(path, NULL, 0, NULL); GAppInfo *ai = g_app_info_get_default_for_type(ty, FALSE); note_recent(path, ai); if (ai) g_object_unref(ai); g_free(ty); }
	GFile *f = g_file_new_for_path(path);
	char *uri = g_file_get_uri(f);
	g_object_unref(f);
	GError *err = NULL;
	bool ok = uri && g_app_info_launch_default_for_uri(uri, NULL, &err);
	if (!ok) {
		if (err) { fprintf(stderr, "explorer: open %s: %s\n", path, err->message); g_error_free(err); }
		if (fork() == 0) { setsid(); execlp("xdg-open", "xdg-open", path, (char *)NULL); _exit(127); }
	}
	g_free(uri);
}

static void chooser_accept_fwd(void);
static void arc_open_member(struct entry *e);
static void open_entry(struct entry *e) {
	if (e->dir) { nav_to(e->path, true); return; }
	if (chooser) { snprintf(ch_name, sizeof ch_name, "%s", e->name); chooser_accept_fwd(); return; }
	if (arc_cur) { arc_open_member(e); return; }
	if (arc_browse_on_open(e->name)) { nav_to(e->path, true); return; }
	open_default(e->path);
}

/* ---------- left pane ---------- */

struct fav { char label[64]; char path[PATH_MAX]; const char *icon; };
static struct fav favs[14]; static int n_favs;
struct tnode { char path[PATH_MAX], label[96]; int depth; bool expanded, loaded, has_kids; };
static struct tnode *tree; static int n_tree, tree_cap;
static bool folders_open;
static double tree_scroll;
static void tree_reveal(void);

static char *user_title(void) {
	static char u[64];
	const char *n = g_get_user_name();
	snprintf(u, sizeof u, "%s", n ? n : "User");
	if (u[0] >= 'a' && u[0] <= 'z') u[0] -= 32;
	return u;
}

static void add_fav(const char *label, const char *path, const char *icon) {
	if (!path || access(path, R_OK) != 0 || n_favs >= 14) return;
	snprintf(favs[n_favs].label, sizeof favs[n_favs].label, "%s", label);
	snprintf(favs[n_favs].path, sizeof favs[n_favs].path, "%s", path);
	favs[n_favs++].icon = icon;
}

static void init_favs(void) {
	add_fav("Documents", g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS), "documents");
	add_fav("Pictures", g_get_user_special_dir(G_USER_DIRECTORY_PICTURES), "pictures");
	add_fav("Music", g_get_user_special_dir(G_USER_DIRECTORY_MUSIC), "music");
	snprintf(favs[n_favs].label, sizeof favs[n_favs].label, "Recently Changed"); snprintf(favs[n_favs].path, sizeof favs[n_favs].path, "recent:"); favs[n_favs++].icon = "recent";
	{ char *sp = g_build_filename(g_get_home_dir(), "Searches", NULL); mkdir(sp, 0755); add_fav("Searches", sp, "searches"); g_free(sp); }
	{ const char *pb = g_get_user_special_dir(G_USER_DIRECTORY_PUBLIC_SHARE); char *fb = g_build_filename(g_get_home_dir(), "Public", NULL); add_fav("Public", pb ? pb : fb, "folder"); g_free(fb); }
	/* exactly Vista's six links: the other places are in the Folders tree below */
}

static struct tnode *tree_add(const char *path, const char *label, int depth) {
	if (n_tree == tree_cap) { tree_cap = tree_cap ? tree_cap * 2 : 64; tree = realloc(tree, tree_cap * sizeof *tree); }
	struct tnode *t = &tree[n_tree++];
	memset(t, 0, sizeof *t);
	snprintf(t->path, sizeof t->path, "%s", path);
	snprintf(t->label, sizeof t->label, "%s", label);
	t->depth = depth; t->has_kids = true;
	return t;
}

static int cmp_names(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }
static bool has_subdir(const char *path) {                             /* the tree shows a triangle only on folders that hold folders */
	DIR *d = opendir(path); if (!d) return false;
	struct dirent *de; bool yes = false; int n = 0;
	while (!yes && n++ < 4000 && (de = readdir(d))) {
		if (de->d_name[0] == '.') continue;
		if (de->d_type == DT_DIR) yes = true;
		else if (de->d_type == DT_UNKNOWN || de->d_type == DT_LNK) { char *p = g_build_filename(path, de->d_name, NULL); struct stat st; yes = stat(p, &st) == 0 && S_ISDIR(st.st_mode); g_free(p); }
	}
	closedir(d);
	return yes;
}

struct drive;
static int drives_for_tree(char labels[][128], char paths[][PATH_MAX], int max);
/* open or close a tree node: its sub-folders appear right under it */
static void tree_toggle(int i) {
	struct tnode t = tree[i];
	if (t.expanded) {
		int j = i + 1;
		while (j < n_tree && tree[j].depth > t.depth) j++;
		memmove(&tree[i + 1], &tree[j], (n_tree - j) * sizeof *tree);
		n_tree -= j - (i + 1);
		tree[i].expanded = false;
		return;
	}
	bool is_desktop = t.depth == 0 && !strcmp(t.label, "Desktop");
	bool is_computer = !strcmp(t.path, "computer:") || is_desktop;                    /* nodes whose children are not a directory listing */
	static char dl[40][128], dp[40][PATH_MAX]; int ndr = 0;
	if (is_desktop) {                                                               /* Vista's tree: Desktop holds your folder, Public, Computer, Recycle Bin */
		const char *pub = g_get_user_special_dir(G_USER_DIRECTORY_PUBLIC_SHARE);
		snprintf(dl[0], 128, "%s", user_title()); snprintf(dp[0], PATH_MAX, "%s", g_get_home_dir());
		snprintf(dl[1], 128, "Public"); snprintf(dp[1], PATH_MAX, "%s/Public", pub ? "" : g_get_home_dir()); if (pub) snprintf(dp[1], PATH_MAX, "%s", pub);
		snprintf(dl[2], 128, "Computer"); snprintf(dp[2], PATH_MAX, "computer:");
		snprintf(dl[3], 128, "Control Panel"); snprintf(dp[3], PATH_MAX, "controlpanel:");      /* Network is left out: Wayhorn has no network browsing */
		snprintf(dl[4], 128, "Recycle Bin"); snprintf(dp[4], PATH_MAX, "%s/Trash/files", g_get_user_data_dir());
		ndr = 5;
	} else if (is_computer) ndr = drives_for_tree(dl, dp, 40);
	DIR *d = is_computer ? NULL : opendir(t.path);
	GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
	for (int k = 0; k < ndr; k++) g_ptr_array_add(names, g_strdup(dl[k]));
	struct dirent *de;
	while (d && (de = readdir(d))) {
		if (de->d_name[0] == '.') continue;
		char *p = g_build_filename(t.path, de->d_name, NULL);
		struct stat st;
		if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) g_ptr_array_add(names, g_strdup(de->d_name));
		g_free(p);
	}
	if (d) closedir(d);
	if (!is_computer) g_ptr_array_sort(names, (GCompareFunc)cmp_names);
	tree[i].expanded = true; tree[i].loaded = true; tree[i].has_kids = names->len > 0;
	int need = names->len;
	while (n_tree + need > tree_cap) { tree_cap = tree_cap ? tree_cap * 2 : 64; tree = realloc(tree, tree_cap * sizeof *tree); }
	memmove(&tree[i + 1 + need], &tree[i + 1], (n_tree - i - 1) * sizeof *tree);
	n_tree += need;
	for (int k = 0; k < need; k++) {
		struct tnode *c = &tree[i + 1 + k];
		memset(c, 0, sizeof *c);
		snprintf(c->label, sizeof c->label, "%s", (char *)g_ptr_array_index(names, k));
		if (is_computer) snprintf(c->path, sizeof c->path, "%s", dp[k]);
		else { char *p = g_build_filename(t.path, c->label, NULL); snprintf(c->path, sizeof c->path, "%s", p); g_free(p); }
		c->depth = t.depth + 1;
		c->has_kids = (c->path[0] != '/' && strcmp(c->path, "controlpanel:")) || (c->path[0] == '/' && has_subdir(c->path));
	}
	g_ptr_array_free(names, TRUE);
}

static void init_tree(void) {
	tree_add(g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP) ? g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP) : g_get_home_dir(), "Desktop", 0);
	tree_toggle(0);                                                      /* Desktop starts open, as in Vista */
	for (int i = 0; i < n_tree; i++) if (!strcmp(tree[i].path, "computer:")) { tree_toggle(i); break; }
}

