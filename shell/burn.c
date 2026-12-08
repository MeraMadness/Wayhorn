/* Burning discs from Explorer, Vista's "Mastered" way; included by explorer.c. Seen in the VM with a real blank CD-R through
   VirtualBox passthrough (2026-12-08): the blank disc is "DVD RW Drive (D:)" with a CD-R icon and "702 MB free of 702 MB";
   opening it asks "Burn a Disc / Prepare this blank disc" (371 wide; 134 high, 299 with the formatting options shown); then
   the drive is a folder, "Files Ready to Be Written to the Disc", where files are copied to wait (a blue arrow on each), with
   "Burn to disc" and "Delete temporary files" in the command bar; "Burn to disc" opens the "Burn to Disc" wizard (533 x 412,
   its glass header 40 high). The writing pages after Next were not seen (the disc was kept blank): they follow Vista's
   wizard pattern. Live File System (UDF packet writing) has no Linux counterpart, so it is shown but cannot be chosen.
   Files wait in $XDG_DATA_HOME/wayhorn/burn/<sr0>/, the title in <sr0>.title; xorriso writes them (ISO 9660 + Joliet + Rock Ridge). */

/* this program's file, even after an update replaced it ("/proc/self/exe" then ends in " (deleted)") */
static bool self_exe(char *o, size_t n) {
	ssize_t k = readlink("/proc/self/exe", o, n - 1); if (k <= 0) return false; o[k] = 0;
	char *d = strstr(o, " (deleted)"); if (d && !d[10]) *d = 0;
	return true;
}
struct burner { char dev[16], name[40], media[16], label[64]; const char *icon; bool writer, has_media, blank, mounted; double cap; };
static struct burner bn[4]; static int n_bn; static long bn_when;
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
		const char *lb = g_hash_table_lookup(h, "ID_FS_LABEL"); if (lb) snprintf(b->label, sizeof b->label, "%s", lb);
		g_hash_table_destroy(h);
	}
	if (d) closedir(d);
}
static struct burner *bn_find(const char *dev) { for (int i = 0; i < n_bn; i++) if (!strcmp(bn[i].dev, dev)) return &bn[i]; return NULL; }
static struct burner *bn_first_blank(void) { bn_scan(false); for (int i = 0; i < n_bn; i++) if (bn[i].writer && bn[i].blank) return &bn[i]; return NULL; }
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
	if (bn_prepared(dev)) { char p[PATH_MAX]; bn_dir(dev, p, sizeof p); view_mode = V_TILES; return nav_to(p, push); }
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
	int p[2]; if (pipe(p) < 0) return;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(p[1], 2); dup2(p[1], 1); close(p[0]); close(p[1]);
		execlp("xorriso", "xorriso", "-report_about", "UPDATE", "-abort_on", "FAILURE", "-outdev", devp, "-speed", spd, "-volid", bnw_title,
			"-joliet", "on", "-rockridge", "on", "-map", dir, "/", "-commit", "-eject", "all", (char *)NULL);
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
