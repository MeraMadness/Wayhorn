/* Burning discs from Explorer, Vista's "Mastered" way; included by explorer.c. Seen in the VM with a real blank CD-R through
   VirtualBox passthrough (2026-12-08): the blank disc is "DVD RW Drive (D:)" with a CD-R icon and "702 MB free of 702 MB";
   opening it asks "Burn a Disc / Prepare this blank disc" (371 wide; 134 high, 299 with the formatting options shown); then
   the drive is a folder, "Files Ready to Be Written to the Disc", where files are copied to wait (a blue arrow on each), with
   "Burn to disc" and "Delete temporary files" in the command bar; "Burn to disc" opens the "Burn to Disc" wizard (533 x 412,
   its glass header 40 high). The writing pages after Next were not seen (the disc was kept blank): they follow Vista's
   wizard pattern. Live File System (UDF packet writing) has no Linux counterpart, so it is shown but cannot be chosen.
   Files wait in $XDG_DATA_HOME/wayhorn/burn/<sr0>/, the title in <sr0>.title; xorriso writes them (ISO 9660 + Joliet + Rock Ridge).
   Seen again on 2026-12-14: the waiting files' columns (Name, Size, Type, Date modified, Location), the balloon "You have files
   waiting to be burned to disc.", and the drive's Properties (General, Hardware, Recording). */

/* this program's file, even after an update replaced it ("/proc/self/exe" then ends in " (deleted)") */
static bool self_exe(char *o, size_t n) {
	ssize_t k = readlink("/proc/self/exe", o, n - 1); if (k <= 0) return false; o[k] = 0;
	char *d = strstr(o, " (deleted)"); if (d && !d[10]) *d = 0;
	return true;
}
struct burner { char dev[16], name[40], media[16], label[64]; const char *icon; bool writer, has_media, blank, mounted; double cap; };
static struct burner bn[4]; static int n_bn; static long bn_when;
/* A blank disc's real capacity, as Vista shows it (a CD-R in the VM: 736,966,656 bytes, where the nominal 702 MB would be
   736,050,020): xorriso reads the writable blocks (2048 bytes each) once per disc, in a thread because it takes seconds.
   Kept in $XDG_RUNTIME_DIR/wayhorn-disc-<sr0> for the other windows (Properties, the wizard, which never ask themselves:
   xorriso holds the drive while it reads) until the disc goes. */
static volatile int bn_probe_running, bn_probe_done;
static void bn_cap_path(const char *dev, char *o, size_t n) { const char *rt = getenv("XDG_RUNTIME_DIR"); snprintf(o, n, "%s/wayhorn-disc-%s", rt ? rt : "/tmp", dev); }
static void *bn_probe_thread(void *arg) {
	char *dev = arg, c[160], l[300]; double blocks = 0;
	snprintf(c, sizeof c, "timeout 30 xorriso -outdev /dev/%s -toc 2>&1", dev);
	FILE *f = popen(c, "r");
	while (f && fgets(l, sizeof l, f)) { const char *m = strstr(l, "Media blocks :"); double w; if (m && sscanf(strchr(m, ',') ? strchr(m, ',') + 1 : "", " %lf writable", &w) == 1) blocks = w; }
	if (f) pclose(f);
	if (blocks > 0) {
		char p[600], tmp[620]; bn_cap_path(dev, p, sizeof p); snprintf(tmp, sizeof tmp, "%s.tmp", p);
		FILE *o = fopen(tmp, "w"); if (o) { fprintf(o, "%.0f\n", blocks * 2048); fclose(o); rename(tmp, p); }
	}
	free(dev); bn_probe_running = 0; bn_probe_done = 1; wake();
	return NULL;
}
static double bn_real_cap(const char *dev, bool blank, bool has_media) {
	char p[600]; bn_cap_path(dev, p, sizeof p);
	if (!has_media) { unlink(p); return 0; }
	if (!blank) return 0;
	double v = 0; FILE *f = fopen(p, "r"); if (f) { if (fscanf(f, "%lf", &v) != 1) v = 0; fclose(f); }
	if (v > 0) return v;
	if (!bnw_mode && !bnp_mode && !bn_probe_running) {
		bn_probe_running = 1; pthread_t th;
		if (pthread_create(&th, NULL, bn_probe_thread, strdup(dev)) == 0) pthread_detach(th); else bn_probe_running = 0;
	}
	return 0;
}
static void bn_props(const char *dev, GHashTable *h) {
	char c[200], l[400]; snprintf(c, sizeof c, "timeout 3 udevadm info --query=property --name=/dev/%s 2>/dev/null", dev);
	FILE *f = popen(c, "r");
	while (f && fgets(l, sizeof l, f)) { l[strcspn(l, "\n")] = 0; char *eq = strchr(l, '='); if (eq) { *eq = 0; g_hash_table_insert(h, g_strdup(l), g_strdup(eq + 1)); } }
	if (f) pclose(f);
}
static bool bn_on(GHashTable *h, const char *k) { const char *v = g_hash_table_lookup(h, k); return v && atoi(v) != 0; }
static void bn_scan(bool force) {
	long now = now_ms(); if (!force && bn_when && now - bn_when < 3000) return;
	bn_when = now; n_bn = 0;
	DIR *d = opendir("/sys/class/block"); struct dirent *e;
	while (d && (e = readdir(d)) && n_bn < 4) {
		if (strncmp(e->d_name, "sr", 2)) continue;
		GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free); bn_props(e->d_name, h);
		struct burner *b = &bn[n_bn++]; memset(b, 0, sizeof *b); snprintf(b->dev, sizeof b->dev, "%s", e->d_name);
		bool bd = bn_on(h, "ID_CDROM_BD_R") || bn_on(h, "ID_CDROM_BD_RE"), dvdw = bn_on(h, "ID_CDROM_DVD_R") || bn_on(h, "ID_CDROM_DVD_RW") || bn_on(h, "ID_CDROM_DVD_PLUS_R") || bn_on(h, "ID_CDROM_DVD_PLUS_RW"), cdw = bn_on(h, "ID_CDROM_CD_R") || bn_on(h, "ID_CDROM_CD_RW");
		b->writer = bd || dvdw || cdw;
		snprintf(b->name, sizeof b->name, "%s", bd ? "BD-RE Drive" : dvdw ? "DVD RW Drive" : cdw ? "CD-RW Drive" : bn_on(h, "ID_CDROM_DVD") ? "DVD Drive" : "CD Drive");
		b->has_media = bn_on(h, "ID_CDROM_MEDIA");
		const char *st = g_hash_table_lookup(h, "ID_CDROM_MEDIA_STATE"); b->blank = b->has_media && st && !strcmp(st, "blank");
		static const struct { const char *key, *name, *icon; double gb; } m[] = {
			{ "ID_CDROM_MEDIA_CD_R", "CD-R", "disccdr", 0.6855 }, { "ID_CDROM_MEDIA_CD_RW", "CD-RW", "disccdrw", 0.6855 },
			{ "ID_CDROM_MEDIA_DVD_PLUS_R_DL", "DVD+R DL", "discdvdr", 7.96 }, { "ID_CDROM_MEDIA_DVD_R", "DVD-R", "discdvdr", 4.37 },
			{ "ID_CDROM_MEDIA_DVD_RW", "DVD-RW", "discdvdrw", 4.37 }, { "ID_CDROM_MEDIA_DVD_PLUS_R", "DVD+R", "discdvdr", 4.37 },
			{ "ID_CDROM_MEDIA_DVD_PLUS_RW", "DVD+RW", "discdvdrw", 4.37 }, { "ID_CDROM_MEDIA_BD_R", "BD-R", "discblank", 23.3 }, { "ID_CDROM_MEDIA_BD_RE", "BD-RE", "discblank", 23.3 } };
		b->icon = "discblank"; b->cap = 0.6855 * 1073741824.0;                   /* 702 MB, as the VM showed for a CD-R */
		for (size_t i = 0; i < sizeof m / sizeof *m; i++) if (bn_on(h, m[i].key)) { snprintf(b->media, sizeof b->media, "%s", m[i].name); b->icon = m[i].icon; b->cap = m[i].gb * 1073741824.0; break; }
		if (b->writer) { double rc = bn_real_cap(b->dev, b->blank, b->has_media); if (rc > 0) b->cap = rc; }
		const char *lb = g_hash_table_lookup(h, "ID_FS_LABEL"); if (lb) snprintf(b->label, sizeof b->label, "%s", lb);
		g_hash_table_destroy(h);
	}
	if (d) closedir(d);
}
static struct burner *bn_find(const char *dev) { for (int i = 0; i < n_bn; i++) if (!strcmp(bn[i].dev, dev)) return &bn[i]; return NULL; }
/* the disc drive's Properties > Recording, kept in ~/.config/wayhorn/burn.conf: the default recorder, and eject after a burn */
static bool bn_conf(const char *key, char *val, size_t n) {
	char p[600], line[96]; snprintf(p, sizeof p, "%s/wayhorn/burn.conf", g_get_user_config_dir());
	FILE *f = fopen(p, "r"); bool found = false; size_t kl = strlen(key);
	while (f && fgets(line, sizeof line, f)) if (!strncmp(line, key, kl) && line[kl] == '=') { line[strcspn(line, "\n")] = 0; snprintf(val, n, "%s", line + kl + 1); found = true; }
	if (f) fclose(f);
	return found;
}
static struct burner *bn_first_blank(void) {           /* the default recorder when it holds a blank disc, else the first that does */
	bn_scan(false); char rec[16] = "";
	if (bn_conf("recorder", rec, sizeof rec)) for (int i = 0; i < n_bn; i++) if (!strcmp(bn[i].dev, rec) && bn[i].writer && bn[i].blank) return &bn[i];
	for (int i = 0; i < n_bn; i++) if (bn[i].writer && bn[i].blank) return &bn[i];
	return NULL;
}
static void bn_dir(const char *dev, char *o, size_t n) { snprintf(o, n, "%s/wayhorn/burn/%s", g_get_user_data_dir(), dev); }
static void bn_title_path(const char *dev, char *o, size_t n) { snprintf(o, n, "%s/wayhorn/burn/%s.title", g_get_user_data_dir(), dev); }
static bool bn_prepared(const char *dev) { char p[PATH_MAX]; bn_dir(dev, p, sizeof p); struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }
static void bn_read_title(const char *dev, char *o, size_t n) {
	char p[PATH_MAX]; bn_title_path(dev, p, sizeof p); o[0] = 0;
	FILE *f = fopen(p, "r"); if (f) { if (fgets(o, (int)n, f)) o[strcspn(o, "\n")] = 0; fclose(f); }
	if (!o[0]) { time_t t = time(NULL); strftime(o, n, "%b %d %Y", localtime(&t)); }   /* Vista's default: the date ("dic 08 2026" on an Italian VM) */
}
/* the device of the burn folder shown, or NULL (also for its subfolders) */
static const char *bn_view_dev(void) {
	static char dev[16]; char root[PATH_MAX]; snprintf(root, sizeof root, "%s/wayhorn/burn/", g_get_user_data_dir());
	size_t rl = strlen(root); if (strncmp(cwd, root, rl)) return NULL;
	const char *s = cwd + rl; size_t k = strcspn(s, "/"); if (!k || k >= sizeof dev) return NULL;
	memcpy(dev, s, k); dev[k] = 0; return dev;
}
static const char *bn_view_name(void) {                               /* "DVD RW Drive (sr0)" */
	static char n[64]; const char *dev = bn_view_dev(); if (!dev) return NULL;
	bn_scan(false); struct burner *b = bn_find(dev); snprintf(n, sizeof n, "%s (%s)", b ? b->name : "CD Drive", dev); return n;
}
/* files were copied into a disc's waiting folder: the notification area says so, as Vista does, and a click on the
   balloon opens that folder (wayhorn-notifyd runs the x-wayhorn-command hint) */
static void bn_waiting_balloon(const char *dest) {
	char root[PATH_MAX]; snprintf(root, sizeof root, "%s/wayhorn/burn/", g_get_user_data_dir());
	size_t rl = strlen(root);
	if (!dest || strncmp(dest, root, rl)) return;
	char dev[16]; snprintf(dev, sizeof dev, "%s", dest + rl); dev[strcspn(dev, "/")] = 0;
	if (!dev[0]) return;
	GDBusConnection *c = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL); if (!c) return;
	char cmd[64]; snprintf(cmd, sizeof cmd, "wayhorn-explorer burn:%s", dev);
	GVariantBuilder hints; g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&hints, "{sv}", "x-wayhorn-command", g_variant_new_string(cmd));
	const char *actions[] = { NULL };
	g_dbus_connection_call(c, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
		g_variant_new("(susss^as@a{sv}i)", "Windows Explorer", 0u, "dialog-information", "You have files waiting to be burned to disc.",
			"To see the files now, click this balloon.", actions, g_variant_builder_end(&hints), -1),
		NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
	g_object_unref(c);
}
/* the Location column of a waiting file: the disc, and the folder on it ("DVD RW Drive (sr0)\Photos") */
static void bn_location(const char *path, char *out, size_t n) {
	const char *dev = bn_view_dev(), *name = bn_view_name();
	char root[PATH_MAX]; snprintf(root, sizeof root, "%s/wayhorn/burn/%s", g_get_user_data_dir(), dev ? dev : "");
	size_t rl = strlen(root);
	const char *rel = path && !strncmp(path, root, rl) ? path + rl : "";
	char dir[PATH_MAX]; snprintf(dir, sizeof dir, "%s", rel);
	char *sl = strrchr(dir, '/'); if (sl) *sl = 0; else dir[0] = 0;
	for (char *c = dir; *c; c++) if (*c == '/') *c = '\\';
	snprintf(out, n, "%s%s", name ? name : "", dir);
}
static const char *bn_view_icon(void) { const char *dev = bn_view_dev(); if (!dev) return NULL; bn_scan(false); struct burner *b = bn_find(dev); return b ? b->icon : "discblank"; }

/* Computer: optical drives with nothing mounted (blank, empty, or not mounted yet) */
static void bn_add_drives(void) {
	bn_scan(true);
	for (int i = 0; i < n_bn && n_drives < 40; i++) {
		struct burner *b = &bn[i]; char devp[32]; snprintf(devp, sizeof devp, "/dev/%s", b->dev);
		bool mounted = false; for (int k = 0; k < n_drives; k++) if (!strcmp(drives[k].dev, devp)) { mounted = true; snprintf(drives[k].name, sizeof drives[k].name, "%s (%s) %s", b->name, b->dev, b->label[0] ? b->label : ""); }
		b->mounted = mounted; if (mounted) continue;
		struct drive *d = &drives[n_drives++]; memset(d, 0, sizeof *d);
		snprintf(d->dev, sizeof d->dev, "%s", devp); snprintf(d->type, sizeof d->type, "CD Drive"); d->removable = true; d->tgroup = d->group = 1;
		snprintf(d->name, sizeof d->name, "%s (%s)", b->name, b->dev);
		if (b->blank && b->writer) { snprintf(d->mount, sizeof d->mount, "burn:%s", b->dev); d->icon = b->icon; d->total = d->avail = b->cap; }
		else if (!b->has_media) { snprintf(d->mount, sizeof d->mount, "nodisc:%s", b->dev); d->icon = "drivecd"; }
		else { snprintf(d->mount, sizeof d->mount, "mount:%s", b->dev); d->icon = "drivecd"; if (b->label[0]) { char t[128]; snprintf(t, sizeof t, "%s %s", d->name, b->label); snprintf(d->name, sizeof d->name, "%s", t); } }
	}
}

/* ---- opening the drive, and the waiting files ---- */
static pid_t bn_child; static int bn_child_kind; static char bn_child_dev[16];   /* kind 1: Burn a Disc, 2: the Burn to Disc wizard */
static GPtrArray *bn_pending;                                          /* the Burn button's files, copied once the disc is prepared */
static void bn_spawn_self(const char *flag, const char *dev, int kind) {
	char self[PATH_MAX]; if (!self_exe(self, sizeof self)) return;
	pid_t p = fork();
	if (p == 0) { execl(self, self, flag, dev, (char *)NULL); _exit(127); }
	if (p > 0) { bn_child = p; bn_child_kind = kind; snprintf(bn_child_dev, sizeof bn_child_dev, "%s", dev); }
}
static bool bn_nav(const char *path, bool push) {
	if (!strncmp(path, "nodisc:", 7)) { bn_scan(true); struct burner *b = bn_find(path + 7); char m[160]; snprintf(m, sizeof m, "Please insert a disc into drive %s (%s).", b ? b->name : "CD Drive", path + 7); show_error("Insert disc", m); return false; }
	if (!strncmp(path, "mount:", 6)) {                                 /* a disc nobody mounted: udisks, then the folder */
		char c[200], l[600]; snprintf(c, sizeof c, "timeout 20 udisksctl mount --no-user-interaction -b /dev/%s 2>/dev/null", path + 6);
		FILE *f = popen(c, "r"); char *at = NULL; if (f) { while (fgets(l, sizeof l, f)) { char *a = strstr(l, " at "); if (a) { a += 4; a[strcspn(a, "\n")] = 0; size_t k = strlen(a); if (k && a[k - 1] == '.') a[k - 1] = 0; at = g_strdup(a); } } pclose(f); }
		bool ok = at && nav_to(at, push); g_free(at); if (!ok) show_error("Error", "The disc could not be read."); return ok;
	}
	const char *dev = path + 5;
	if (bn_prepared(dev)) { char p[PATH_MAX]; bn_dir(dev, p, sizeof p); view_mode = V_TILES; sort_col = 4; sort_asc = 1; return nav_to(p, push); }   /* by Location, as Vista opens it */
	if (!cwd[0]) nav_to("computer:", push);                              /* opened straight on the disc: Computer behind the dialog */
	if (!bn_child) bn_spawn_self("--burnprep", dev, 1);               /* "Burn a Disc"; the folder opens when it says Next */
	return true;
}
static void bn_tick(void) {
	if (!bn_child) return;
	int st; if (waitpid(bn_child, &st, WNOHANG) != bn_child) return;
	bn_child = 0; bool ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
	char p[PATH_MAX]; bn_dir(bn_child_dev, p, sizeof p);
	if (bn_child_kind == 1 && ok) {
		if (bn_pending && bn_pending->len) { if (!job) job_start(J_COPY, bn_pending, p); else g_ptr_array_unref(bn_pending); bn_pending = NULL; }
		else { view_mode = V_TILES; nav_to(p, true); }
	} else if (bn_child_kind == 1 && bn_pending) { g_ptr_array_unref(bn_pending); bn_pending = NULL; }
	if (bn_child_kind == 2) reload_pending = true;                  /* the waiting files are gone after a burn */
}
static void bn_burn_selection(void) {                                 /* the Burn button: the selection goes to the disc's waiting folder */
	struct burner *b = bn_first_blank(); if (!b) { show_error("Burn to Disc", "Please insert a writable disc into your CD or DVD burner."); return; }
	GPtrArray *src = g_ptr_array_new_with_free_func(g_free);
	for (int i = 0; i < n_ents; i++) if (ents[i].sel) g_ptr_array_add(src, g_strdup(ents[i].path));
	if (!src->len) { g_ptr_array_unref(src); return; }
	if (bn_prepared(b->dev)) { char p[PATH_MAX]; bn_dir(b->dev, p, sizeof p); if (!job) job_start(J_COPY, src, p); else g_ptr_array_unref(src); return; }
	if (bn_pending) g_ptr_array_unref(bn_pending);
	bn_pending = src; bn_spawn_self("--burnprep", b->dev, 1);
}
static void bn_delete_temp(const char *dev) {                         /* Delete temporary files: the waiting files go, the folder stays */
	char p[PATH_MAX]; bn_dir(dev, p, sizeof p);
	DIR *d = opendir(p); struct dirent *e; if (!d) return;
	while ((e = readdir(d))) { if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue; char q[PATH_MAX]; snprintf(q, sizeof q, "%s/%s", p, e->d_name); GFile *gf = g_file_new_for_path(q); GError *er = NULL;
		if (!g_file_delete(gf, NULL, &er)) { if (er) g_error_free(er); char *argv[] = { "rm", "-rf", "--", q, NULL }; g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL); }
		g_object_unref(gf); }
	closedir(d);
	reload_pending = true;
}

/* ---- "Burn a Disc": Prepare this blank disc ---- */
#define BNP_W 371
static char bnp_title[64]; static bool bnp_expanded, bnp_ok, bnp_focus_edit = true, bn_selall = true;   /* the title comes up selected, as in the VM */
static struct rect bnp_edit_r, bnp_exp_r, bnp_next_r, bnp_cancel_r, bnp_help_r;
static int bnp_height(void) { return bnp_expanded ? 299 : 134; }
static void bnp_init(void) { bn_scan(true); bn_read_title(bn_arg, bnp_title, sizeof bnp_title); }
static void bn_edit(cairo_t *cr, struct rect r, const char *t, bool focus) {
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, focus ? 0.24 : 0.67, focus ? 0.48 : 0.68, focus ? 0.74 : 0.70); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	if (focus && bn_selall && *t) { ui_set_highlight(cr); cairo_rectangle(cr, r.x + 3, r.y + 3, ui_text_width(ui_font, t) + 2, r.h - 6); cairo_fill(cr); ui_text(cr, ui_font, t, r.x + 4, r.y + 2, r.w - 8, 0, 1, 1, 1, 1, false); return; }
	ui_text(cr, ui_font, t, r.x + 4, r.y + 2, r.w - 8, 0, 0, 0, 0, 1, false);
	if (focus) { double tx = r.x + 4 + ui_text_width(ui_font, t); cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, tx + 1, r.y + 3, 1, r.h - 6); cairo_fill(cr); }
}
static void bn_expander(cairo_t *cr, double x, double y, bool up, bool hot) {   /* the round chevron button of "Show formatting options" */
	cairo_new_path(cr); cairo_arc(cr, x + 9.5, y + 9.5, 9, 0, 2 * M_PI);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + 19); cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, hot ? 0.84 : 0.90, hot ? 0.92 : 0.91, hot ? 0.99 : 0.92);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, 0.55, 0.57, 0.60); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 0.27, 0.30, 0.34); cairo_set_line_width(cr, 1.6);
	double cx = x + 9.5, cy = y + 9.5 + (up ? 1 : -1);
	cairo_move_to(cr, cx - 4, cy + (up ? 0 : -2)); cairo_line_to(cr, cx, cy + (up ? -4 : 2)); cairo_line_to(cr, cx + 4, cy + (up ? 0 : -2)); cairo_stroke(cr);
}
static void draw_bnp(cairo_t *cr) {
	double W = G.w, bar = bnp_expanded ? 257 : 92;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	ui_text(cr, "Segoe UI 12", "Prepare this blank disc", 10, 9, W - 20, 0, HDG, 1, false);
	ui_text(cr, ui_font, "Disc title:", 13, 47, 60, 0, 0, 0, 0, 1, false);
	bnp_edit_r = (struct rect){ 74, 46, 238, 20 }; bn_edit(cr, bnp_edit_r, bnp_title, bnp_focus_edit);
	if (bnp_expanded) {
		ui_radio(cr, 10, 92, false, false, false, false);
		static const char *l1[3] = { "Live File System - Allows you to add and erase files, like a USB", "flash drive. Might not be readable on operating systems before", "Windows XP." };
		for (int i = 0; i < 3; i++) ui_text(cr, ui_font, l1[i], 26, 88 + i * 15.5, W - 30, 0, 0.55, 0.55, 0.55, 1, false);   /* no packet writing on Linux: shown, not chosen */
		ui_text(cr, ui_font, "Change version", 25, 135, 120, 0, 0.55, 0.55, 0.55, 1, false);
		ui_radio(cr, 10, 164, true, true, false, false);
		static const char *l2[3] = { "Mastered - Readable on all computers and some CD/DVD", "players. Requires you to write all files at once, and individual", "files can't be erased afterwards." };
		for (int i = 0; i < 3; i++) ui_text(cr, ui_font, l2[i], 26, 160 + i * 15.5, W - 30, 0, 0, 0, 0, 1, false);
		bnp_help_r = (struct rect){ 10, 226, ui_text_width(ui_font, "Which CD or DVD format should I choose?"), 17 };
		ul(cr, "Which CD or DVD format should I choose?", 10, 226, inr(bnp_help_r, px, py));
	} else bnp_help_r = (struct rect){ 0, 0, 0, 0 };
	cairo_set_source_rgb(cr, 223 / 255.0, 223 / 255.0, 223 / 255.0); cairo_rectangle(cr, 0, bar, W, 1); cairo_fill(cr);
	cairo_set_source_rgb(cr, 240 / 255.0, 240 / 255.0, 240 / 255.0); cairo_rectangle(cr, 0, bar + 1, W, G.h - bar - 1); cairo_fill(cr);
	const char *et = bnp_expanded ? "Hide formatting &options" : "Show formatting &options";
	bnp_exp_r = (struct rect){ 10, bar + 11, 28 + ui_text_width(ui_font, "Show formatting options"), 19 };
	bn_expander(cr, 10, bar + 11, bnp_expanded, inr(bnp_exp_r, px, py)); ui_text_mn(cr, ui_font, et, 38, bar + 12, 200, 0, 0, 0, 0, 1, false);
	bnp_next_r = (struct rect){ 220, bar + 10, 66, 21 }; bnp_cancel_r = (struct rect){ 294, bar + 10, 66, 21 };
	for (int k = 0; k < 2; k++) { struct rect r = k ? bnp_cancel_r : bnp_next_r; bool hot = inr(r, px, py); ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(true, hot, hot && mouse_down, !k)); ui_text(cr, ui_font, k ? "Cancel" : "Next", r.x, r.y + 3, r.w, 1, 0, 0, 0, 1, false); }
}
static void bnp_resize(void) { int h = bnp_height(); xdg_toplevel_set_min_size(G.top, BNP_W, h); xdg_toplevel_set_max_size(G.top, BNP_W, h); G.h = h; }
static void bnp_finish(void) {
	char p[PATH_MAX]; bn_dir(bn_arg, p, sizeof p); g_mkdir_with_parents(p, 0700);
	char tp[PATH_MAX]; bn_title_path(bn_arg, tp, sizeof tp); FILE *f = fopen(tp, "w"); if (f) { fprintf(f, "%s\n", bnp_title); fclose(f); }
	bnp_ok = true; G.running = false;
}
static void bnp_click(bool down) {
	if (down) return;
	if (inr(bnp_next_r, px, py)) { bnp_finish(); return; }
	if (inr(bnp_cancel_r, px, py)) { G.running = false; return; }
	if (inr(bnp_exp_r, px, py)) { bnp_expanded = !bnp_expanded; bnp_resize(); return; }
	if (bnp_help_r.w > 0 && inr(bnp_help_r, px, py)) { char *av[] = { "wayhorn-help", NULL }; g_spawn_async(NULL, av, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL); return; }
	bnp_focus_edit = inr(bnp_edit_r, px, py) || bnp_focus_edit;
}
static bool bn_type(char *buf, size_t cap, xkb_keysym_t sym, uint32_t key) {   /* a one-line text field */
	if (bn_selall && (sym == XKB_KEY_BackSpace || sym == XKB_KEY_Delete)) { buf[0] = 0; bn_selall = false; return true; }
	if (sym == XKB_KEY_Left || sym == XKB_KEY_Right || sym == XKB_KEY_Home || sym == XKB_KEY_End) { bn_selall = false; return true; }
	{ char u0[8] = ""; xkb_state_key_get_utf8(xkb_st, key + 8, u0, sizeof u0); if (bn_selall && u0[0] && (unsigned char)u0[0] >= 0x20 && u0[0] != 0x7f) { buf[0] = 0; bn_selall = false; } }   /* typing replaces the selected title */
	size_t l = strlen(buf);
	if (sym == XKB_KEY_BackSpace) { while (l && (buf[l - 1] & 0xC0) == 0x80) l--; if (l) buf[--l] = 0; return true; }
	char u[8] = ""; xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
	if (u[0] && (unsigned char)u[0] >= 0x20 && u[0] != 0x7f && l + strlen(u) < cap - 1) { strcat(buf, u); return true; }
	return false;
}
static bool bnp_key(xkb_keysym_t sym, uint32_t key) {
	if (!bnp_mode) return false;
	if (sym == XKB_KEY_Escape) { G.running = false; return true; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { bnp_finish(); return true; }
	if (bnp_focus_edit) bn_type(bnp_title, 33, sym, key);           /* a volume name holds 32 characters */
	return true;
}

/* ---- the "Burn to Disc" wizard ---- */
#define BNW_W 533
#define BNW_H 412
#define BNW_HEAD 40
static char bnw_title[64]; static int bnw_page, bnw_speed; static bool bnw_close_after, bnw_again;
static char bnw_speeds[12][16]; static const char *bnw_speed_items[12]; static int bnw_nspeeds;
static struct rect bnw_edit_r, bnw_speed_r, bnw_check_r, bnw_next_r, bnw_cancel_r, bnw_back_r;
static pid_t bnw_pid; static int bnw_fd = -1; static double bnw_pct; static char bnw_status[160], bnw_err[200], bnw_buf[4096]; static int bnw_blen; static bool bnw_ok;
static void bnw_init(void) {
	bn_scan(true); bn_read_title(bn_arg, bnw_title, sizeof bnw_title);
	bnw_nspeeds = 0;                                                    /* the drive's write speeds, fastest first (24x, 16x, 10x on the VM) */
	char c[200], l[300]; snprintf(c, sizeof c, "timeout 12 xorriso -outdev /dev/%s -list_speeds 2>&1", bn_arg);
	FILE *f = popen(c, "r"); double seen[12]; int ns = 0;
	while (f && fgets(l, sizeof l, f)) { char *w = strstr(l, "Write speed"); if (!w || strstr(l, "Write speed L") || strstr(l, "Write speed H")) continue; char *x = strrchr(l, ','); double v; if (x && sscanf(x + 1, "%lf", &v) == 1 && ns < 12) { bool dup = false; for (int i = 0; i < ns; i++) if (fabs(seen[i] - v) < 0.5) dup = true; if (!dup) seen[ns++] = v; } }
	if (f) pclose(f);
	for (int i = 0; i < ns; i++) for (int j = i + 1; j < ns; j++) if (seen[j] > seen[i]) { double t = seen[i]; seen[i] = seen[j]; seen[j] = t; }
	for (int i = 0; i < ns; i++) { snprintf(bnw_speeds[i], sizeof bnw_speeds[i], "%.0fx", seen[i]); bnw_speed_items[i] = bnw_speeds[i]; }
	bnw_nspeeds = ns;
	if (!ns) { snprintf(bnw_speeds[0], sizeof bnw_speeds[0], "Fastest"); bnw_speed_items[0] = bnw_speeds[0]; bnw_nspeeds = 1; }
}
static void bnw_pick_speed(int i) { bnw_speed = i; }
/* the glass header of an Aero wizard or a wizard-style window (Burn to Disc, Problem Reports and Solutions): the back arrow
   (Vista's own, four states stacked: normal, hot, pressed, disabled), a 16 px icon and the title, on the frame's glass */
static struct rect wiz_back_r = { 3, 6, 25, 25 };
static void wiz_head(cairo_t *cr, const char *title, cairo_surface_t *ic, bool back) {
	if (ui_classic()) { ui_set_face(cr); cairo_rectangle(cr, 0, 0, G.w, 40); cairo_fill(cr); }
	else { cairo_save(cr); cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_rectangle(cr, 0, 0, G.w, 40); cairo_fill(cr); cairo_restore(cr); }
	char ip[700]; snprintf(ip, sizeof ip, "%s/personalize/nav_back.png", ui_assets_dir());
	cairo_surface_t *im = cairo_image_surface_create_from_png(ip);
	if (cairo_surface_status(im) == CAIRO_STATUS_SUCCESS) {
		int fh = cairo_image_surface_get_height(im) / 4, fw = cairo_image_surface_get_width(im);
		wiz_back_r = (struct rect){ 3, 6, fw, fh };
		bool hot = back && inr(wiz_back_r, px, py); int st = !back ? 3 : hot && mouse_down ? 2 : hot ? 1 : 0;
		cairo_save(cr); cairo_rectangle(cr, 3, 6, fw, fh); cairo_clip(cr); cairo_set_source_surface(cr, im, 3, 6 - st * fh); cairo_paint(cr); cairo_restore(cr);
	}
	cairo_surface_destroy(im);
	if (ic) { double k = 16.0 / cairo_image_surface_get_width(ic); cairo_save(cr); cairo_translate(cr, 37, 11); cairo_scale(cr, k, k); cairo_set_source_surface(cr, ic, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD); cairo_paint(cr); cairo_restore(cr); }
	ui_text(cr, ui_font, title, 72, 11, G.w - 90, 0, 0, 0, 0, 1, false);
}
static void bn_wizard_head(cairo_t *cr) { wiz_head(cr, "Burn to Disc", icon("burndrive", 16), false); }
static void bn_progress(cairo_t *cr, double x, double y, double w, double h, double f) {   /* Vista's green bar */
	if (ui_vstyle_control(cr, "controls/progress_bar", 0, x, y, w, h)) {                    /* an imported visual style's bar */
		double fw = (w - 2) * fmin(1, fmax(0, f)); if (fw >= 1) ui_vstyle_control(cr, "controls/progress_fill", 0, x + 1, y + 1, fw, h - 2);
		return;
	}
	cairo_set_source_rgb(cr, 0.73, 0.73, 0.73); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_stroke(cr);
	cairo_pattern_t *bg = cairo_pattern_create_linear(0, y, 0, y + h); cairo_pattern_add_color_stop_rgb(bg, 0, 0.93, 0.93, 0.93); cairo_pattern_add_color_stop_rgb(bg, 1, 0.86, 0.86, 0.86);
	cairo_set_source(cr, bg); cairo_rectangle(cr, x + 1, y + 1, w - 2, h - 2); cairo_fill(cr); cairo_pattern_destroy(bg);
	double fw = (w - 2) * fmin(1, fmax(0, f)); if (fw < 1) return;
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	cairo_pattern_add_color_stop_rgb(g, 0, 0.80, 0.95, 0.78); cairo_pattern_add_color_stop_rgb(g, 0.45, 0.30, 0.82, 0.28); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.10, 0.70, 0.10); cairo_pattern_add_color_stop_rgb(g, 1, 0.35, 0.85, 0.30);
	cairo_set_source(cr, g); cairo_rectangle(cr, x + 1, y + 1, fw, h - 2); cairo_fill(cr); cairo_pattern_destroy(g);
}
static void bnw_buttons(cairo_t *cr, const char *next, bool next_on, bool cancel_on) {
	double bar = BNW_H - 40;
	cairo_set_source_rgb(cr, 240 / 255.0, 240 / 255.0, 240 / 255.0); cairo_rectangle(cr, 0, bar, G.w, 40); cairo_fill(cr);
	bnw_next_r = (struct rect){ G.w - 152, bar + 9, 67, 21 }; bnw_cancel_r = (struct rect){ G.w - 75, bar + 9, 63, 21 };
	for (int k = 0; k < 2; k++) { struct rect r = k ? bnw_cancel_r : bnw_next_r; bool en = k ? cancel_on : next_on, hot = en && inr(r, px, py); ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(en, hot, hot && mouse_down, !k)); double g = en ? 0 : 0.55; ui_text_mn(cr, ui_font, k ? "Cancel" : next, r.x, r.y + 3, r.w, 1, g, g, g, 1, false); }
}
static void draw_bnw(cairo_t *cr) {
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	bn_wizard_head(cr);
	double y0 = BNW_HEAD;
	if (bnw_page == 0) {
		ui_text(cr, "Segoe UI 12", "Prepare this disc", 38, y0 + 17, G.w - 60, 0, HDG, 1, false);
		ui_text_mn(cr, ui_font, "&Disc title:", 38, y0 + 71, 200, 0, 0, 0, 0, 1, false);
		bnw_edit_r = (struct rect){ 38, y0 + 92, 210, 20 }; bn_edit(cr, bnw_edit_r, bnw_title, true);
		ui_text_mn(cr, ui_font, "&Recording speed:", 38, y0 + 130, 200, 0, 0, 0, 0, 1, false);
		bnw_speed_r = (struct rect){ 38, y0 + 154, 105, 21 };
		ui_combo_frame(cr, bnw_speed_r.x, bnw_speed_r.y, bnw_speed_r.w, bnw_speed_r.h, true, inr(bnw_speed_r, px, py), false);
		ui_text(cr, ui_font, bnw_speeds[bnw_speed], bnw_speed_r.x + 4, bnw_speed_r.y + 3, 80, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "New files being written to the disc will replace any files already on the disc if they have the", 38, y0 + 232, G.w - 60, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "same name.", 38, y0 + 245, G.w - 60, 0, 0, 0, 0, 1, false);
		bnw_check_r = (struct rect){ 39, y0 + 284, 15 + ui_text_width(ui_font, "Close the wizard after the files have been written"), 15 };
		ui_checkbox(cr, 39, y0 + 284, bnw_close_after, true, inr(bnw_check_r, px, py), false);
		ui_text_mn(cr, ui_font, "&Close the wizard after the files have been written", 53, y0 + 282, G.w - 70, 0, 0, 0, 0, 1, false);
		bnw_buttons(cr, "&Next", bnw_title[0] != 0, true);
	} else if (bnw_page == 1) {                                         /* writing (not seen in the VM: Vista's wizard pattern) */
		ui_text(cr, "Segoe UI 12", "Burning the files to the disc", 38, y0 + 17, G.w - 60, 0, HDG, 1, false);
		ui_text(cr, ui_font, bnw_status, 38, y0 + 71, G.w - 76, 0, 0, 0, 0, 1, false);
		double bx = 38, by = y0 + 96, bw = G.w - 76;
		bn_progress(cr, bx, by, bw, 15, bnw_pct / 100.0);
		char pc[32]; snprintf(pc, sizeof pc, "%d%% complete", (int)bnw_pct); ui_text(cr, ui_font, pc, 38, y0 + 118, 200, 0, 0.3, 0.3, 0.3, 1, false);
		bnw_buttons(cr, "&Next", false, true);
	} else if (bnw_page == 2) {
		ui_text(cr, "Segoe UI 12", bnw_ok ? "You have successfully burned your files to the disc" : "The disc could not be burned", 38, y0 + 17, G.w - 60, 0, HDG, 1, false);
		if (bnw_ok) {
			ui_text(cr, ui_font, "The disc has been ejected.", 38, y0 + 71, G.w - 76, 0, 0, 0, 0, 1, false);
			bnw_check_r = (struct rect){ 39, y0 + 108, 15 + ui_text_width(ui_font, "Yes, burn these files to another disc"), 15 };
			ui_checkbox(cr, 39, y0 + 108, bnw_again, true, inr(bnw_check_r, px, py), false);
			ui_text(cr, ui_font, "Yes, burn these files to another disc", 53, y0 + 106, G.w - 70, 0, 0, 0, 0, 1, false);
		} else { ui_text(cr, ui_font, "Check that the disc is blank and that it can be written by this drive.", 38, y0 + 71, G.w - 76, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, bnw_err, 38, y0 + 95, G.w - 76, 0, 0.6, 0, 0, 1, false); }
		bnw_buttons(cr, "&Finish", true, false);
	}
}
static void bnw_start(void) {
	char dir[PATH_MAX]; bn_dir(bn_arg, dir, sizeof dir);
	{ char tp[PATH_MAX]; bn_title_path(bn_arg, tp, sizeof tp); FILE *f = fopen(tp, "w"); if (f) { fprintf(f, "%s\n", bnw_title); fclose(f); } }
	char spd[24]; snprintf(spd, sizeof spd, "0");
	if (strcmp(bnw_speeds[bnw_speed], "Fastest")) {                     /* "24x" on a CD is xorriso's "24c" (DVD "d", BD "b") */
		bn_scan(false); struct burner *b = bn_find(bn_arg); const char *u = b && !strncmp(b->media, "DVD", 3) ? "d" : b && !strncmp(b->media, "BD", 2) ? "b" : "c";
		snprintf(spd, sizeof spd, "%d%s", atoi(bnw_speeds[bnw_speed]), u); }
	char devp[PATH_MAX]; snprintf(devp, sizeof devp, "/dev/%s", bn_arg);
	{ const char *t = getenv("WAYHORN_BURN_OUTDEV"); if (t && *t) snprintf(devp, sizeof devp, "%s", t); }   /* tests: "stdio:/some/file.iso" instead of the disc */
	char ej[8] = "1"; bn_conf("eject", ej, sizeof ej); bool bn_eject = atoi(ej) != 0;   /* Properties > Recording */
	int p[2]; if (pipe(p) < 0) return;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(p[1], 2); dup2(p[1], 1); close(p[0]); close(p[1]);
		execlp("xorriso", "xorriso", "-report_about", "UPDATE", "-abort_on", "FAILURE", "-outdev", devp, "-speed", spd, "-volid", bnw_title,
			"-joliet", "on", "-rockridge", "on", "-map", dir, "/", "-commit", "-eject", bn_eject ? "all" : "off", (char *)NULL);
		_exit(127);
	}
	close(p[1]); if (pid < 0) { close(p[0]); return; }
	bnw_pid = pid; bnw_fd = p[0]; fcntl(bnw_fd, F_SETFL, fcntl(bnw_fd, F_GETFL) | O_NONBLOCK);
	bnw_pct = 0; bnw_blen = 0; bnw_err[0] = 0; snprintf(bnw_status, sizeof bnw_status, "Preparing to write the files..."); bnw_page = 1;
}
static void bnw_line(char *l) {                                        /* xorriso's reports: "Writing: 12345s 34.5% fifo ...", "Closing track/session" */
	char *w = strstr(l, "Writing:");
	if (w) { char *pc = strchr(w, '%'); if (pc) { char *s = pc; while (s > w && (isdigit((unsigned char)s[-1]) || s[-1] == '.')) s--; bnw_pct = fmin(99, atof(s)); } snprintf(bnw_status, sizeof bnw_status, "Writing the files to the disc..."); }
	else if (strstr(l, "Closing track") || strstr(l, "Closing session") || strstr(l, "Fixating")) snprintf(bnw_status, sizeof bnw_status, "Closing the disc...");
	else if (strstr(l, "FAILURE") || strstr(l, "SORRY")) { char *c = strstr(l, ": "); snprintf(bnw_err, sizeof bnw_err, "%s", c ? c + 2 : l); }
}
static void bnw_tick(void) {
	if (bnw_fd >= 0) {
		ssize_t n; while ((n = read(bnw_fd, bnw_buf + bnw_blen, sizeof bnw_buf - 1 - bnw_blen)) > 0) {
			bnw_blen += (int)n; bnw_buf[bnw_blen] = 0; char *s = bnw_buf, *nl;
			while ((nl = strpbrk(s, "\r\n"))) { *nl = 0; bnw_line(s); s = nl + 1; }
			bnw_blen = (int)strlen(s); memmove(bnw_buf, s, bnw_blen + 1);
			if (bnw_blen >= (int)sizeof bnw_buf - 2) bnw_blen = 0;
		}
		if (n == 0) { close(bnw_fd); bnw_fd = -1; }
	}
	if (bnw_pid) {
		int st; if (waitpid(bnw_pid, &st, WNOHANG) != bnw_pid) return;
		bnw_pid = 0; bnw_ok = WIFEXITED(st) && WEXITSTATUS(st) == 0; bnw_pct = bnw_ok ? 100 : bnw_pct;
		if (!bnw_ok && !bnw_err[0]) snprintf(bnw_err, sizeof bnw_err, WIFEXITED(st) && WEXITSTATUS(st) == 127 ? "xorriso is not installed." : "The burner reported an error.");
		ui_play_sound(bnw_ok ? "SystemNotification" : "SystemHand");
		if (bnw_ok && bnw_close_after) { bn_delete_temp(bn_arg); char tp[PATH_MAX]; bn_title_path(bn_arg, tp, sizeof tp); unlink(tp); G.running = false; return; }
		bnw_page = 2;
	}
}
static bool bnw_busy(void) { return bnw_mode && (bnw_pid || bnw_fd >= 0); }
static void bnw_finish(void) {
	if (bnw_ok && !bnw_again) { bn_delete_temp(bn_arg); char tp[PATH_MAX]; bn_title_path(bn_arg, tp, sizeof tp); unlink(tp); }
	G.running = false;
}
static void bnw_click(bool down) {
	if (down) return;
	if (bnw_page == 0) {
		if (inr(bnw_cancel_r, px, py)) { G.running = false; return; }
		if (inr(bnw_next_r, px, py) && bnw_title[0]) { bnw_start(); return; }
		if (inr(bnw_check_r, px, py)) { bnw_close_after = !bnw_close_after; return; }
		if (inr(bnw_speed_r, px, py)) { lp_open(bnw_speed_r, (int)bnw_speed_r.w, bnw_speed_items, bnw_nspeeds, bnw_speed, bnw_pick_speed); return; }
	} else if (bnw_page == 1) {
		if (inr(bnw_cancel_r, px, py) && bnw_pid) { kill(bnw_pid, SIGINT); snprintf(bnw_err, sizeof bnw_err, "The burn was cancelled."); }
	} else {
		if (bnw_ok && inr(bnw_check_r, px, py)) { bnw_again = !bnw_again; return; }
		if (inr(bnw_next_r, px, py)) bnw_finish();
	}
}
static bool bnw_key(xkb_keysym_t sym, uint32_t key) {
	if (!bnw_mode) return false;
	if (bnw_page == 0) {
		if (sym == XKB_KEY_Escape) { G.running = false; return true; }
		if ((sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) && bnw_title[0]) { bnw_start(); return true; }
		bn_type(bnw_title, 33, sym, key); return true;
	}
	if (bnw_page == 2 && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_Escape)) { bnw_finish(); return true; }
	return true;
}

/* ---- a disc drive's Properties (wayhorn-explorer --props burn:sr0 | nodisc:sr0 | mount:sr0), laid out from the VM's
   "DVD RW Drive (D:) Properties" (2026-12-14, a blank CD-R through passthrough). Vista's General, Hardware and Recording
   tabs; Tools (error checking, defragmenting), Sharing and Customize have nothing to act on for a Linux disc drive.
   Coordinates are those of draw_props: the outer frame's corner at (x, y), the face from (x + 6, y + 28). ---- */
#define DKF (strstr(ui_font, "Segoe") ? "Segoe UI 8" : ui_font)   /* the property sheet's font, measured on the VM */
static bool dk_mode; static char dk_dev[16]; static int dk_tab;
static struct rect dk_tab_r[3], dk_eject_r, dk_rec_r, dk_hw_r[8], dk_hwprops_r;
static bool dk_eject = true, dk_eject0 = true, dk_rec_open; static int dk_rec, dk_rec0, dk_hw_sel;
struct dkdisk { char name[96], type[32], maker[64], loc[96]; char dev[16]; };
static struct dkdisk dk_disks[8]; static int dk_nd;
static void dk_cfg_path(char *o, size_t n) { snprintf(o, n, "%s/wayhorn/burn.conf", g_get_user_config_dir()); }
static void dk_load(void) {                         /* ~/.config/wayhorn/burn.conf: eject=, recorder= */
	char p[600], line[96]; dk_cfg_path(p, sizeof p);
	FILE *f = fopen(p, "r"); char rec[16] = "";
	while (f && fgets(line, sizeof line, f)) { int v; if (sscanf(line, "eject=%d", &v) == 1) dk_eject = v != 0; else if (sscanf(line, "recorder=%15s", rec) == 1) {} }
	if (f) fclose(f);
	bn_scan(true);
	dk_rec = 0; for (int i = 0; i < n_bn; i++) if (rec[0] ? !strcmp(bn[i].dev, rec) : !strcmp(bn[i].dev, dk_dev)) dk_rec = i;
	dk_eject0 = dk_eject; dk_rec0 = dk_rec;
	/* Hardware: every disk drive, as Device Manager lists them */
	dk_nd = 0; DIR *d = opendir("/sys/block"); struct dirent *e;
	while (d && (e = readdir(d)) && dk_nd < 8) {
		bool cd = !strncmp(e->d_name, "sr", 2), disk = !strncmp(e->d_name, "sd", 2) || !strncmp(e->d_name, "nvme", 4) || !strncmp(e->d_name, "vd", 2) || !strncmp(e->d_name, "mmcblk", 6);
		if (!cd && !disk) continue;
		struct dkdisk *k = &dk_disks[dk_nd++]; memset(k, 0, sizeof *k); snprintf(k->dev, sizeof k->dev, "%s", e->d_name);
		char p2[300], vendor[64] = "", model[96] = "";
		snprintf(p2, sizeof p2, "/sys/block/%s/device/vendor", e->d_name); FILE *g = fopen(p2, "r"); if (g) { if (fgets(vendor, sizeof vendor, g)) g_strstrip(vendor); fclose(g); }
		snprintf(p2, sizeof p2, "/sys/block/%s/device/model", e->d_name); g = fopen(p2, "r"); if (g) { if (fgets(model, sizeof model, g)) g_strstrip(model); fclose(g); }
		if (!strcmp(vendor, "ATA")) vendor[0] = 0;
		snprintf(k->name, sizeof k->name, "%s%s%s%s", vendor, vendor[0] ? " " : "", model[0] ? model : e->d_name, cd || !strncmp(e->d_name, "sd", 2) ? (cd ? " ATA Device" : " ATA Device") : "");
		snprintf(k->type, sizeof k->type, "%s", cd ? "DVD/CD-ROM drives" : "Disk drives");
		snprintf(k->maker, sizeof k->maker, "%s", cd ? "(Standard CD-ROM drives)" : "(Standard disk drives)");
		char lnk[PATH_MAX]; snprintf(p2, sizeof p2, "/sys/block/%s/device", e->d_name);
		int h, c, t, l; char *rp = realpath(p2, lnk); const char *base = rp ? strrchr(rp, '/') : NULL;
		if (base && sscanf(base + 1, "%d:%d:%d:%d", &h, &c, &t, &l) == 4) snprintf(k->loc, sizeof k->loc, "Location %d (Channel %d, Target %d, Lun %d)", h, c, t, l);
		else snprintf(k->loc, sizeof k->loc, "%s", disk && !strncmp(e->d_name, "nvme", 4) ? "PCI Express" : "On the system bus");
		if (cd && !strcmp(e->d_name, dk_dev)) dk_hw_sel = dk_nd - 1;
	}
	if (d) closedir(d);
	for (int i = 1; i < dk_nd; i++) for (int j = i; j > 0 && strcmp(dk_disks[j - 1].type, dk_disks[j].type) < 0; j--) {   /* Disk drives, then DVD/CD-ROM drives */
		struct dkdisk t = dk_disks[j]; dk_disks[j] = dk_disks[j - 1]; dk_disks[j - 1] = t; }
	dk_hw_sel = 0;                                                     /* the list opens on its first drive, as Vista's */
}
static void dk_save(void) {
	char p[600]; dk_cfg_path(p, sizeof p);
	FILE *f = fopen(p, "w"); if (!f) return;
	fprintf(f, "eject=%d\nrecorder=%s\n", dk_eject, dk_rec < n_bn ? bn[dk_rec].dev : dk_dev); fclose(f);
	dk_eject0 = dk_eject; dk_rec0 = dk_rec;
}
static bool dk_dirty(void) { return dk_eject != dk_eject0 || dk_rec != dk_rec0; }
/* "736,966,656 bytes", "702 MB" (three digits, cut rather than rounded, as Vista's) */
static void dk_bytes(double b, char *o, size_t n) {
	char t[40], r[60]; snprintf(t, sizeof t, "%.0f", b); int l = (int)strlen(t), j = 0;
	for (int i = 0; i < l; i++) { if (i && (l - i) % 3 == 0) r[j++] = ','; r[j++] = t[i]; } r[j] = 0;
	snprintf(o, n, "%s bytes", r);
}
static void dk_short(double b, char *o, size_t n) {
	static const char *u[] = { "bytes", "KB", "MB", "GB", "TB" }; int k = 0; while (b >= 1000 && k < 4) { b /= 1024; k++; }
	if (k == 0) snprintf(o, n, "%.0f bytes", b);
	else snprintf(o, n, b < 10 ? "%.2f %s" : b < 100 ? "%.1f %s" : "%.0f %s", b < 10 ? floor(b * 100) / 100 : b < 100 ? floor(b * 10) / 10 : floor(b), u[k]);
}
/* the used / free space of the disc: a blank one is all free; a written one is all used (it cannot be added to, Mastered) */
static void dk_space(double *used, double *freeb) {
	struct burner *b = bn_find(dk_dev); *used = *freeb = 0;
	if (!b || !b->has_media) return;
	double cap = b->cap;                                   /* bytes */
	if (b->blank) { *freeb = cap; return; }
	char line[600], dev[32]; snprintf(dev, sizeof dev, "/dev/%s", dk_dev);
	FILE *m = fopen("/proc/mounts", "r");
	while (m && fgets(line, sizeof line, m)) { char s[300], mp[300]; if (sscanf(line, "%299s %299s", s, mp) == 2 && !strcmp(s, dev)) { struct statvfs sv; if (statvfs(mp, &sv) == 0) *used = (double)sv.f_blocks * sv.f_frsize; } }
	if (m) fclose(m);
}
static void dk_icon(cairo_t *cr, const char *name, int size, double x, double y) {   /* drivecd exists at 48 only: scaled */
	cairo_surface_t *s = icon(name, size); double k = 1;
	if (!s) { s = icon(name, 48); k = size / 48.0; }
	if (!s) return;
	cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, k, k); cairo_set_source_surface(cr, s, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD); cairo_paint(cr); cairo_restore(cr);
}
static void dk_pie(cairo_t *cr, double cx, double cy, double rx, double ry, double depth, double usedf) {
	/* Vista's 3-D pie: the side first (dark), then the top; blue used, magenta free */
	cairo_save(cr);
	cairo_translate(cr, cx, cy); cairo_scale(cr, rx, ry);
	cairo_set_line_width(cr, 1.0 / rx);
	for (int pass = 0; pass < 2; pass++) {
		double dy = pass == 0 ? depth / ry : 0;
		/* free (magenta) is the whole disc, used (blue) a slice from 12 o'clock clockwise */
		cairo_new_path(cr); cairo_arc(cr, 0, dy, 1, 0, 2 * M_PI);
		if (pass == 0) { cairo_rectangle(cr, -1, 0, 2, dy); cairo_set_source_rgb(cr, 128 / 255.0, 0, 128 / 255.0); }
		else cairo_set_source_rgb(cr, 1, 0, 1);
		cairo_fill(cr);
		if (usedf > 0.001) {
			cairo_new_path(cr); cairo_move_to(cr, 0, dy); cairo_arc(cr, 0, dy, 1, -M_PI / 2, -M_PI / 2 + 2 * M_PI * usedf); cairo_close_path(cr);
			cairo_set_source_rgb(cr, 0, 0, pass == 0 ? 128 / 255.0 : 1); cairo_fill(cr);
		}
	}
	cairo_new_path(cr); cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI); cairo_set_source_rgba(cr, 0, 0, 0, 0.5); cairo_stroke(cr);
	cairo_new_path(cr); cairo_arc(cr, 0, depth / ry, 1, 0, M_PI); cairo_stroke(cr);
	cairo_move_to(cr, -1, 0); cairo_line_to(cr, -1, depth / ry); cairo_move_to(cr, 1, 0); cairo_line_to(cr, 1, depth / ry); cairo_stroke(cr);
	cairo_restore(cr);
}
static void draw_drive_props(cairo_t *cr, double x, double y, int w, int h) {
	ui_set_face(cr); cairo_rectangle(cr, x + 6, y + 28, w - 12, h - 34); cairo_fill(cr);
	double px0 = x + 14.5, py0 = y + 55.5, pw = w - 29, ph = h - 99;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, px0, py0, pw, ph); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	static const char *tabn[3] = { "General", "Hardware", "Recording" };
	double tx = x + 16;
	for (int i = 0; i < 3; i++) {
		int tw = ui_text_width(DKF, tabn[i]) + 16; bool act = dk_tab == i;
		dk_tab_r[i] = (struct rect){ tx, y + (act ? 34 : 37), tw, act ? 22 : 19 };
		cairo_pattern_t *tg = cairo_pattern_create_linear(0, dk_tab_r[i].y, 0, dk_tab_r[i].y + dk_tab_r[i].h);
		if (act) { cairo_pattern_add_color_stop_rgb(tg, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(tg, 1, 1, 1, 1); }
		else { cairo_pattern_add_color_stop_rgb(tg, 0, 244 / 255.0, 244 / 255.0, 244 / 255.0); cairo_pattern_add_color_stop_rgb(tg, 1, 222 / 255.0, 222 / 255.0, 222 / 255.0); }
		cairo_set_source(cr, tg); cairo_rectangle(cr, tx + 0.5, dk_tab_r[i].y + 0.5, tw - 1, dk_tab_r[i].h + (act ? 1 : 0)); cairo_fill_preserve(cr); cairo_pattern_destroy(tg);
		cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_stroke(cr);
		if (act) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, tx + 1, y + 55.5, tw - 2, 1.5); cairo_fill(cr); }
		ui_text(cr, DKF, tabn[i], tx + 8, dk_tab_r[i].y + 3, tw - 16, 0, 0, 0, 0, 1, false);
		tx += tw + 2;
	}
	struct burner *b = bn_find(dk_dev);
	#define DSEP(yy) do { cairo_set_source_rgb(cr, 160 / 255.0, 160 / 255.0, 160 / 255.0); cairo_rectangle(cr, x + 29, y + (yy), 318, 1); cairo_fill(cr); } while (0)
	if (dk_tab == 0) {
		dk_icon(cr, b && b->has_media ? b->icon : "drivecd", 32, x + 29, y + 68);
		ui_text(cr, DKF, "Type:", x + 29, y + 119, 70, 0, 0, 0, 0, 1, false);
		ui_text(cr, DKF, "CD Drive", x + 102, y + 119, 200, 0, 0, 0, 0, 1, false);
		ui_text(cr, DKF, "File system:", x + 29, y + 139, 70, 0, 0, 0, 0, 1, false);
		if (b && b->has_media && !b->blank) ui_text(cr, DKF, "ISO 9660", x + 102, y + 139, 200, 0, 0, 0, 0, 1, false);
		DSEP(161);
		double used, freeb; dk_space(&used, &freeb); char s1[64], s2[32];
		cairo_rectangle(cr, x + 29, y + 169, 15, 15); cairo_set_source_rgb(cr, 0, 0, 1); cairo_fill(cr);
		ui_text(cr, DKF, "Used space:", x + 50, y + 168, 100, 0, 0, 0, 0, 1, false);
		dk_bytes(used, s1, sizeof s1); dk_short(used, s2, sizeof s2);
		ui_text(cr, DKF, s1, x + 130, y + 168, 119, 2, 0, 0, 0, 1, false); ui_text(cr, DKF, s2, x + 252, y + 168, 60, 2, 0, 0, 0, 1, false);
		cairo_rectangle(cr, x + 29, y + 190, 15, 15); cairo_set_source_rgb(cr, 1, 0, 1); cairo_fill(cr);
		ui_text(cr, DKF, "Free space:", x + 50, y + 189, 100, 0, 0, 0, 0, 1, false);
		dk_bytes(freeb, s1, sizeof s1); dk_short(freeb, s2, sizeof s2);
		ui_text(cr, DKF, s1, x + 130, y + 189, 119, 2, 0, 0, 0, 1, false); ui_text(cr, DKF, s2, x + 252, y + 189, 60, 2, 0, 0, 0, 1, false);
		DSEP(215);
		ui_text(cr, DKF, "Capacity:", x + 50, y + 223, 100, 0, 0, 0, 0, 1, false);
		dk_bytes(used + freeb, s1, sizeof s1); dk_short(used + freeb, s2, sizeof s2);
		ui_text(cr, DKF, s1, x + 130, y + 223, 119, 2, 0, 0, 0, 1, false); ui_text(cr, DKF, s2, x + 252, y + 223, 60, 2, 0, 0, 0, 1, false);
		dk_pie(cr, x + 181, y + 271.5, 61, 25, 10, used + freeb > 0 ? used / (used + freeb) : 0);
		char dn[48]; snprintf(dn, sizeof dn, "Drive %s", dk_dev);
		ui_text(cr, DKF, dn, x + 29, y + 317, 318, 1, 0, 0, 0, 1, false);
		DSEP(335);
	} else if (dk_tab == 1) {
		ui_text(cr, DKF, "All disk drives:", x + 28, y + 66, 200, 0, 0, 0, 0, 1, false);
		double lx = x + 28, ly = y + 84, lw = 318, lh = 158;
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, lx + 0.5, ly + 0.5, lw - 1, lh - 1); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 130 / 255.0, 135 / 255.0, 144 / 255.0); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 0.96, 0.97, 0.98); cairo_rectangle(cr, lx + 1, ly + 1, lw - 2, 22); cairo_fill(cr);
		cairo_set_source_rgb(cr, 213 / 255.0, 213 / 255.0, 213 / 255.0); cairo_rectangle(cr, lx + 1, ly + 23, lw - 2, 1); cairo_fill(cr);
		cairo_rectangle(cr, lx + 224, ly + 1, 1, 22); cairo_fill(cr);
		ui_text(cr, DKF, "Name", lx + 7, ly + 4, 200, 0, 0.2, 0.2, 0.2, 1, false);
		ui_text(cr, DKF, "Type", lx + 231, ly + 4, 80, 0, 0.2, 0.2, 0.2, 1, false);
		for (int i = 0; i < dk_nd; i++) {
			double ry = ly + 25 + i * 18;
			dk_hw_r[i] = (struct rect){ lx + 1, ry, lw - 2, 18 };
			if (i == dk_hw_sel) { cairo_set_source_rgb(cr, 0.93, 0.93, 0.93); cairo_rectangle(cr, lx + 2, ry, lw - 4, 18); cairo_fill(cr); }
			dk_icon(cr, !strcmp(dk_disks[i].type, "Disk drives") ? "drive" : "drivecd", 16, lx + 4, ry + 1);
			ui_text(cr, DKF, dk_disks[i].name, lx + 24, ry + 1, 196, 0, 0, 0, 0, 1, false);
			ui_text(cr, DKF, dk_disks[i].type, lx + 231, ry + 1, 84, 0, 0, 0, 0, 1, false);
		}
		/* Device Properties */
		double gy = y + 256;
		cairo_set_source_rgb(cr, 213 / 255.0, 223 / 255.0, 229 / 255.0); cairo_rectangle(cr, x + 28.5, gy + 7.5, 318, 172); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 34, gy, ui_text_width(DKF, "Device Properties") + 8, 15); cairo_fill(cr);
		ui_text(cr, DKF, "Device Properties", x + 38, gy - 1, 200, 0, 0, 0, 0, 1, false);
		if (dk_hw_sel >= 0 && dk_hw_sel < dk_nd) {
			struct dkdisk *k = &dk_disks[dk_hw_sel]; char t[160];
			snprintf(t, sizeof t, "Manufacturer: %s", k->maker); ui_text(cr, DKF, t, x + 38, gy + 20, 300, 0, 0, 0, 0, 1, false);
			snprintf(t, sizeof t, "Location: %s", k->loc); ui_text(cr, DKF, t, x + 38, gy + 40, 300, 0, 0, 0, 0, 1, false);
			ui_text(cr, DKF, "Device Status: This device is working properly.", x + 38, gy + 60, 300, 0, 0, 0, 0, 1, false);
		}
		dk_hwprops_r = (struct rect){ x + 268, gy + 141, 69, 22 };
		bool hot = inr(dk_hwprops_r, px, py);
		ui_button_frame(cr, dk_hwprops_r.x, dk_hwprops_r.y, dk_hwprops_r.w, dk_hwprops_r.h, ui_button_state(true, hot, hot && mouse_down, false));
		ui_text(cr, DKF, "Properties", dk_hwprops_r.x, dk_hwprops_r.y + 3, dk_hwprops_r.w, 1, 0, 0, 0, 1, false);
	} else {
		dk_icon(cr, "drivecd", 32, x + 29, y + 68);
		ui_text(cr, DKF, "These settings determine how the Windows disc", x + 75, y + 73, 280, 0, 0, 0, 0, 1, false);
		ui_text(cr, DKF, "recording software writes files to this recordable drive.", x + 75, y + 86, 280, 0, 0, 0, 0, 1, false);
		double gy = y + 117;
		cairo_set_source_rgb(cr, 213 / 255.0, 223 / 255.0, 229 / 255.0); cairo_rectangle(cr, x + 27.5, gy + 7.5, 320, 239); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 33, gy, ui_text_width(DKF, "Desktop disc recording") + 8, 15); cairo_fill(cr);
		ui_text(cr, DKF, "Desktop disc recording", x + 37, gy - 1, 200, 0, 0, 0, 0, 1, false);
		ui_text(cr, DKF, "Select a drive that Windows can use as the default recorder", x + 38, gy + 21, 300, 0, 0, 0, 0, 1, false);
		ui_text(cr, DKF, "for your system.", x + 38, gy + 36, 300, 0, 0, 0, 0, 1, false);
		dk_rec_r = (struct rect){ x + 38, gy + 56, 180, 22 };
		ui_combo_frame(cr, dk_rec_r.x, dk_rec_r.y, dk_rec_r.w, dk_rec_r.h, true, inr(dk_rec_r, px, py), dk_rec_open);
		if (dk_rec < n_bn) { char t[64]; snprintf(t, sizeof t, "%s (%s)", bn[dk_rec].name, bn[dk_rec].dev); dk_icon(cr, "drivecd", 16, dk_rec_r.x + 4, dk_rec_r.y + 3); ui_text(cr, DKF, t, dk_rec_r.x + 24, dk_rec_r.y + 3, 135, 0, 0, 0, 0, 1, false); }
		ui_text(cr, DKF, "Choose a drive that has sufficient free space to burn a disc.", x + 38, gy + 90, 300, 0, 0, 0, 0, 1, false);
		ui_text(cr, DKF, "You might need as much space as the capacity of the disc you", x + 38, gy + 105, 300, 0, 0, 0, 0, 1, false);
		ui_text(cr, DKF, "are burning.", x + 38, gy + 120, 300, 0, 0, 0, 0, 1, false);
		ui_combo_frame(cr, x + 38, gy + 139, 180, 22, false, false, false);           /* the waiting files live in your home: one choice */
		dk_icon(cr, "drivesys", 16, x + 42, gy + 142); ui_text(cr, DKF, "Local Disk (/)", x + 62, gy + 142, 135, 0, 0, 0, 0, 1, false);
		dk_eject_r = (struct rect){ x + 38, gy + 177, 300, 18 };
		ui_checkbox(cr, x + 38, gy + 179, dk_eject, true, inr(dk_eject_r, px, py), false);
		ui_text(cr, DKF, "Automatically eject the disc after a Mastered burn", x + 56, gy + 178, 280, 0, 0, 0, 0, 1, false);
		ui_button_frame(cr, x + 38, gy + 214, 148, 23, ui_button_state(false, false, false, false));   /* Global Settings: Windows-wide burning options, not here */
		dk_icon(cr, "shield", 16, x + 70, gy + 217);
		ui_text(cr, DKF, "Global Settings", x + 88, gy + 218, 100, 0, 0.55, 0.55, 0.55, 1, false);
		if (dk_rec_open)                                                   /* the recorders */
			for (int i = 0; i < n_bn; i++) {
				struct rect r = { dk_rec_r.x, dk_rec_r.y + 22 + i * 18, dk_rec_r.w, 18 };
				cairo_set_source_rgb(cr, i == dk_rec ? 0.2 : 1, i == dk_rec ? 0.6 : 1, 1); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr);
				char t[64]; snprintf(t, sizeof t, "%s (%s)", bn[i].name, bn[i].dev);
				double fg = i == dk_rec ? 1 : 0; ui_text(cr, DKF, t, r.x + 24, r.y + 1, 150, 0, fg, fg, fg, 1, false);
			}
	}
	#undef DSEP
}
static bool dk_click(double x, double y) {           /* true: handled (the buttons are props_window_click's) */
	for (int i = 0; i < 3; i++) if (inr(dk_tab_r[i], x, y)) { dk_tab = i; dk_rec_open = false; return true; }
	if (dk_tab == 1) {
		for (int i = 0; i < dk_nd; i++) if (inr(dk_hw_r[i], x, y)) { dk_hw_sel = i; return true; }
		if (inr(dk_hwprops_r, x, y)) { if (system("wayhorn-explorer --devices >/dev/null 2>&1 &")) {} return true; }
	}
	if (dk_tab == 2) {
		if (dk_rec_open) { for (int i = 0; i < n_bn; i++) if (inr((struct rect){ dk_rec_r.x, dk_rec_r.y + 22 + i * 18, dk_rec_r.w, 18 }, x, y)) dk_rec = i; dk_rec_open = false; return true; }
		if (n_bn > 0 && inr(dk_rec_r, x, y)) { dk_rec_open = true; return true; }
		if (inr(dk_eject_r, x, y)) { dk_eject = !dk_eject; return true; }
	}
	return false;
}
