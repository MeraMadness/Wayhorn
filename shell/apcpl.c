/* AutoPlay (autoplay.cpl): the Control Panel page "Choose what happens when you insert each type of media or device", and the
   AutoPlay dialog shown when a disc or a drive comes in; included by explorer.c. Measured in the VM (2026-12-08): the page is
   784 x 560 with the content from y 32; the dialog's client is 318 wide. The primary taskbar (tray.c) notices the media and
   runs "wayhorn-explorer --autoplay-insert <mount point or /dev/srN>", which reads what is on it, then does the default the
   user chose or shows the dialog. Settings: ~/.config/wayhorn/autoplay ("enabled=1", "<type>=<action>"; absent = ask). */

enum { AT_AUDIOCD, AT_ENHCD, AT_DVD, AT_ENHDVD, AT_SOFTWARE, AT_PICTURES, AT_VIDEO, AT_AUDIO, AT_BLANKCD, AT_BLANKDVD, AT_MIXED,
       AT_HDDVD, AT_BLURAY, AT_DVDAUDIO, AT_VCD, AT_SVCD, AT_N };
/* key, label, 16 px icon, the dialog's "Always do this for ...", the actions of its list (Vista's order; Media Center's are left
   out: there is no Media Center), the row's centre on the page (content y) */
static const struct { const char *key, *label, *icon, *plural, *acts; int y; } ap_t[AT_N] = {
	{ "audiocd",  "Audio CD",          "audiocd",  "audio CDs",           "wmpcd wmprip folder none ask",          100 },
	{ "enhcd",    "Enhanced audio CD", "audiocd",  "enhanced audio CDs",  "runenh wmpcd wmprip folder none ask",   130 },
	{ "dvd",      "DVD movie",         "dvd",      "DVD movies",          "wmpdvd folder none ask",                179 },
	{ "enhdvd",   "Enhanced DVD movie","dvd",      "enhanced DVD movies", "runenh wmpdvd folder none ask",         209 },
	{ "software", "Software and games","software", "software and games",  "install folder none ask",               258 },
	{ "pictures", "Pictures",          "pictures", "pictures",            "import view folder none ask",           307 },
	{ "video",    "Video files",       "video",    "video files",         "import wmpfiles folder none ask",       337 },
	{ "audio",    "Audio files",       "audio",    "audio files",         "wmpfiles folder none ask",              367 },
	{ "blankcd",  "Blank CD",          "blankcd",  "blank CDs",           "wmpburncd burnfiles none ask",          416 },
	{ "blankdvd", "Blank DVD",         "blankdvd", "blank DVDs",          "wmpburndvd burnfiles dvdmaker none ask", 446 },
	{ "mixed",    "Mixed content",     "mixed",    "mixed content",       "folder none ask",                       476 },
	{ "hddvd",    "HD DVD movie",      "hddvd",    "HD DVD movies",       "folder none ask",                       525 },
	{ "bluray",   "Blu-ray Disc movie","bluray",   "Blu-ray Disc movies", "folder none ask",                       555 },
	{ "dvdaudio", "DVD-Audio",         "dvdaudio", "DVD-Audio discs",     "folder none ask",                       585 },
	{ "vcd",      "Video CD",          "vcd",      "Video CDs",           "wmpvcd folder none ask",                615 },
	{ "svcd",     "Super Video CD",    "svcd",     "Super Video CDs",     "wmpsvcd folder none ask",               645 },
};
/* an action: key, the two lines of the dialog, the 16 and 32 px icons (controlpanel/... or a path under the assets) */
static const struct { const char *key, *l1, *l2, *ic16, *ic32; } ap_a[] = {
	{ "wmpcd",      "Play audio CD",          "using Windows Media Player", "wmp/ico/wmploc.DLL_14_102_16_16x16x32.png", "wmp/ico/wmploc.DLL_14_102_14_32x32x32.png" },
	{ "wmprip",     "Rip music from CD",      "using Windows Media Player", "wmp/ico/wmploc.DLL_14_102_16_16x16x32.png", "wmp/ico/wmploc.DLL_14_102_14_32x32x32.png" },
	{ "wmpdvd",     "Play DVD movie",         "using Windows Media Player", "wmp/ico/wmploc.DLL_14_102_16_16x16x32.png", "wmp/ico/wmploc.DLL_14_102_14_32x32x32.png" },
	{ "wmpvcd",     "Play Video CD",          "using Windows Media Player", "wmp/ico/wmploc.DLL_14_102_16_16x16x32.png", "wmp/ico/wmploc.DLL_14_102_14_32x32x32.png" },
	{ "wmpsvcd",    "Play Super Video CD",    "using Windows Media Player", "wmp/ico/wmploc.DLL_14_102_16_16x16x32.png", "wmp/ico/wmploc.DLL_14_102_14_32x32x32.png" },
	{ "wmpfiles",   "Play",                   "using Windows Media Player", "wmp/ico/wmploc.DLL_14_102_16_16x16x32.png", "wmp/ico/wmploc.DLL_14_102_14_32x32x32.png" },
	{ "wmpburncd",  "Burn an audio CD",       "using Windows Media Player", "wmp/ico/wmploc.DLL_14_102_16_16x16x32.png", "wmp/ico/wmploc.DLL_14_102_14_32x32x32.png" },
	{ "wmpburndvd", "Burn a DVD data disc",   "using Windows Media Player", "wmp/ico/wmploc.DLL_14_102_16_16x16x32.png", "wmp/ico/wmploc.DLL_14_102_14_32x32x32.png" },
	{ "burnfiles",  "Burn files to disc",     "using Windows",              "controlpanel/ap_blankcd.png",  "controlpanel/ap32_disc.png" },
	{ "dvdmaker",   "Burn a DVD video disc",  "using Windows DVD Maker",    "dvd/icon16.png",               "dvd/icon48.png" },
	{ "import",     "Import pictures",        "using Windows",              "controlpanel/ap_camera.png",   "controlpanel/ap32_camera.png" },
	{ "view",       "View pictures",          "using Windows",              "photos/ico/WindowsPhotoGallery.exe_14_102_15_16x16x32.png", "photos/ico/WindowsPhotoGallery.exe_14_102_18_32x32x32.png" },
	{ "install",    "Install or run program", "",                           "controlpanel/ap_program.png",  "controlpanel/ap32_program.png" },
	{ "runenh",     "Run enhanced content",   "",                           "controlpanel/ap_program.png",  "controlpanel/ap32_program.png" },
	{ "folder",     "Open folder to view files", "using Windows Explorer",  "controlpanel/ap_folder.png",   "controlpanel/ap32_folder.png" },
	{ "none",       "Take no action",         "",                           "controlpanel/ap_none.png",     NULL },
	{ "ask",        "Ask me every time",      "",                           "controlpanel/ap_ask.png",      NULL },
};
#define AP_NA (int)(sizeof ap_a / sizeof *ap_a)
static int ap_act(const char *k) { for (int i = 0; i < AP_NA; i++) if (!strcmp(ap_a[i].key, k)) return i; return -1; }
static bool ap_have(const char *prog) { char *p = g_find_program_in_path(prog); bool ok = p != NULL; g_free(p); return ok; }
/* the actions a type offers here: those whose program exists */
static int ap_list(int t, int *out) {
	int n = 0; char buf[120]; snprintf(buf, sizeof buf, "%s", ap_t[t].acts);
	for (char *s = strtok(buf, " "); s; s = strtok(NULL, " ")) {
		if ((!strcmp(s, "install") || !strcmp(s, "runenh")) && !ap_have("wine")) continue;
		if (!strcmp(s, "burnfiles") && !ap_have("xorriso")) continue;     /* Explorer burns, through xorriso */
		int a = ap_act(s); if (a >= 0) out[n++] = a;
	}
	return n;
}
static cairo_surface_t *ap_icon(const char *rel) {                    /* cached by path; NULL when the file is missing */
	static GHashTable *h; if (!h) h = g_hash_table_new(g_str_hash, g_str_equal);
	if (!rel) return NULL;
	gpointer v; if (g_hash_table_lookup_extended(h, rel, NULL, &v)) return v;
	char p[PATH_MAX]; snprintf(p, sizeof p, "%s/%s", ui_assets_dir(), rel);
	cairo_surface_t *s = NULL;
	if (access(p, R_OK) == 0) { s = cairo_image_surface_create_from_png(p); if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; } }
	g_hash_table_insert(h, g_strdup(rel), s);
	return s;
}
static void ap_paint_icon(cairo_t *cr, const char *rel, double x, double y, double size) {
	cairo_surface_t *s = ap_icon(rel); if (!s) return;
	double w = cairo_image_surface_get_width(s);
	cairo_save(cr); cairo_translate(cr, x, y); if (w != size) cairo_scale(cr, size / w, size / w);
	cairo_set_source_surface(cr, s, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD); cairo_paint(cr); cairo_restore(cr);
}

/* ---- settings ---- */
static char ap_cfg[AT_N][16]; static bool ap_enabled = true;
static void ap_cfg_path(char *o, size_t n) { const char *h = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/autoplay", h ? h : "."); }
static void ap_load(void) {
	memset(ap_cfg, 0, sizeof ap_cfg); ap_enabled = true;
	char p[600], l[128]; ap_cfg_path(p, sizeof p); FILE *f = fopen(p, "r"); if (!f) return;
	while (fgets(l, sizeof l, f)) {
		l[strcspn(l, "\r\n")] = 0; char *eq = strchr(l, '='); if (!eq) continue; *eq = 0;
		if (!strcmp(l, "enabled")) { ap_enabled = atoi(eq + 1) != 0; continue; }
		for (int t = 0; t < AT_N; t++) if (!strcmp(l, ap_t[t].key) && ap_act(eq + 1) >= 0) snprintf(ap_cfg[t], sizeof ap_cfg[t], "%s", eq + 1);
	}
	fclose(f);
}
static void ap_save(void) {
	char p[600]; ap_cfg_path(p, sizeof p);
	{ char d[600]; snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; g_mkdir_with_parents(d, 0755); }
	char tmp[620]; snprintf(tmp, sizeof tmp, "%s.new", p);
	FILE *f = fopen(tmp, "w"); if (!f) return;
	fprintf(f, "enabled=%d\n", ap_enabled ? 1 : 0);
	for (int t = 0; t < AT_N; t++) if (ap_cfg[t][0]) fprintf(f, "%s=%s\n", ap_t[t].key, ap_cfg[t]);
	fclose(f); rename(tmp, p);
}

/* ---- what is on the medium ---- */
static char ap_dev[128], ap_mnt[PATH_MAX], ap_label[128], ap_drive[64];
static int ap_type = -1;
static bool ap_udev(const char *dev, const char *key, char *out, size_t n) {   /* one property of the device, from udev */
	char c[300]; snprintf(c, sizeof c, "timeout 3 udevadm info --query=property --name='%s' 2>/dev/null", dev);
	FILE *f = popen(c, "r"); bool ok = false; char l[400]; size_t kl = strlen(key);
	while (f && fgets(l, sizeof l, f)) if (!strncmp(l, key, kl) && l[kl] == '=') { l[strcspn(l, "\n")] = 0; snprintf(out, n, "%s", l + kl + 1); ok = true; }
	if (f) pclose(f);
	return ok;
}
static int ap_udev_int(const char *dev, const char *key) { char v[32]; return ap_udev(dev, key, v, sizeof v) ? atoi(v) : 0; }
static void ap_unescape(char *s) { char *o = s; for (char *p = s; *p; p++) { if (p[0] == '\\' && p[1] >= '0' && p[1] <= '3' && p[2] && p[3]) { *o++ = (char)((p[1] - '0') * 64 + (p[2] - '0') * 8 + (p[3] - '0')); p += 3; } else *o++ = *p; } *o = 0; }
static void ap_find_mount(void) {                                      /* /proc/mounts: the device's mount point, or the mount's device */
	FILE *f = fopen("/proc/mounts", "r"); char l[1200];
	while (f && fgets(l, sizeof l, f)) {
		char d[600], m[600]; if (sscanf(l, "%599s %599s", d, m) != 2) continue; ap_unescape(d); ap_unescape(m);
		if (ap_mnt[0] && !strcmp(m, ap_mnt)) { snprintf(ap_dev, sizeof ap_dev, "%s", d); break; }
		if (!ap_mnt[0] && ap_dev[0] && !strcmp(d, ap_dev)) { snprintf(ap_mnt, sizeof ap_mnt, "%s", m); break; }
	}
	if (f) fclose(f);
}
static bool ap_try_mount(void) {                                       /* udisks, as the user (no password for removable media in the active session) */
	if (ap_mnt[0] || !ap_dev[0]) return ap_mnt[0];
	char c[300], l[600]; snprintf(c, sizeof c, "timeout 15 udisksctl mount --no-user-interaction -b '%s' 2>/dev/null", ap_dev);
	FILE *f = popen(c, "r"); if (f) { while (fgets(l, sizeof l, f)) {} pclose(f); }
	ap_find_mount();
	return ap_mnt[0];
}
static bool ap_ci(const char *dir, const char *name, char *found, size_t n) {   /* a name in the folder, case not minded */
	DIR *d = opendir(dir); struct dirent *e; bool ok = false;
	while (d && (e = readdir(d))) if (!strcasecmp(e->d_name, name)) { if (found) snprintf(found, n, "%s/%s", dir, e->d_name); ok = true; break; }
	if (d) closedir(d);
	return ok;
}
static bool ap_nonempty(const char *path) { DIR *d = opendir(path); struct dirent *e; int n = 0; while (d && (e = readdir(d))) if (e->d_name[0] != '.') n++; if (d) closedir(d); return n > 0; }
static int ap_kind_of(const char *name) {                              /* 1 picture, 2 video, 3 audio, 0 anything else */
	const char *x = strrchr(name, '.'); if (!x) return 0; x++;
	static const char *pic[] = { "jpg", "jpeg", "png", "gif", "bmp", "tif", "tiff", "heic", "webp", "raw", "cr2", "nef", "arw", "dng", NULL };
	static const char *vid[] = { "mp4", "m4v", "mkv", "avi", "mov", "wmv", "mpg", "mpeg", "webm", "3gp", "mts", "m2ts", "vob", "flv", NULL };
	static const char *aud[] = { "mp3", "flac", "ogg", "oga", "opus", "wav", "wma", "m4a", "aac", "aiff", "ape", NULL };
	for (int i = 0; pic[i]; i++) if (!strcasecmp(x, pic[i])) return 1;
	for (int i = 0; vid[i]; i++) if (!strcasecmp(x, vid[i])) return 2;
	for (int i = 0; aud[i]; i++) if (!strcasecmp(x, aud[i])) return 3;
	return 0;
}
static void ap_count(const char *dir, int depth, int c[4], int *seen) {
	if (depth > 4 || *seen > 3000) return;
	DIR *d = opendir(dir); struct dirent *e; if (!d) return;
	while ((e = readdir(d)) && *seen <= 3000) {
		if (e->d_name[0] == '.' || !strcasecmp(e->d_name, "System Volume Information") || !strcasecmp(e->d_name, "$RECYCLE.BIN")) continue;
		char p[PATH_MAX]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name); struct stat st; if (lstat(p, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) ap_count(p, depth + 1, c, seen);
		else if (S_ISREG(st.st_mode)) { (*seen)++; if (!strcasecmp(e->d_name, "desktop.ini") || !strcasecmp(e->d_name, "thumbs.db")) continue; c[ap_kind_of(e->d_name)]++; }
	}
	closedir(d);
}
static int ap_classify(void) {
	bool optical = !strncmp(ap_dev, "/dev/sr", 7);
	if (optical) {
		char st[32] = ""; ap_udev(ap_dev, "ID_CDROM_MEDIA_STATE", st, sizeof st);
		bool dvd = ap_udev_int(ap_dev, "ID_CDROM_MEDIA_DVD") || ap_udev_int(ap_dev, "ID_CDROM_MEDIA_DVD_R") || ap_udev_int(ap_dev, "ID_CDROM_MEDIA_DVD_RW") || ap_udev_int(ap_dev, "ID_CDROM_MEDIA_DVD_PLUS_R")
			|| ap_udev_int(ap_dev, "ID_CDROM_MEDIA_DVD_PLUS_RW") || ap_udev_int(ap_dev, "ID_CDROM_MEDIA_BD_R") || ap_udev_int(ap_dev, "ID_CDROM_MEDIA_BD_RE");
		if (!strcmp(st, "blank")) return dvd ? AT_BLANKDVD : AT_BLANKCD;
		int au = ap_udev_int(ap_dev, "ID_CDROM_MEDIA_TRACK_COUNT_AUDIO"), da = ap_udev_int(ap_dev, "ID_CDROM_MEDIA_TRACK_COUNT_DATA");
		if (au > 0) return da > 0 ? AT_ENHCD : AT_AUDIOCD;
		ap_try_mount();
	}
	if (!ap_mnt[0]) return -1;
	char p[PATH_MAX]; bool autorun = ap_ci(ap_mnt, "autorun.inf", NULL, 0);
	if (ap_ci(ap_mnt, "VIDEO_TS", p, sizeof p) && ap_nonempty(p)) return autorun ? AT_ENHDVD : AT_DVD;
	if (ap_ci(ap_mnt, "BDMV", NULL, 0)) return AT_BLURAY;
	if (ap_ci(ap_mnt, "HVDVD_TS", NULL, 0)) return AT_HDDVD;
	if (ap_ci(ap_mnt, "AUDIO_TS", p, sizeof p) && ap_nonempty(p)) return AT_DVDAUDIO;
	if (ap_ci(ap_mnt, "SVCD", NULL, 0) && ap_ci(ap_mnt, "MPEG2", NULL, 0)) return AT_SVCD;
	if (ap_ci(ap_mnt, "VCD", NULL, 0) && ap_ci(ap_mnt, "MPEGAV", NULL, 0)) return AT_VCD;
	if (autorun) return AT_SOFTWARE;
	if (ap_ci(ap_mnt, "DCIM", NULL, 0)) return AT_PICTURES;           /* a camera's card */
	int c[4] = { 0 }, seen = 0; ap_count(ap_mnt, 0, c, &seen);
	int kinds = (c[1] > 0) + (c[2] > 0) + (c[3] > 0), media = c[1] + c[2] + c[3];
	if (kinds == 1 && c[0] * 10 <= media) return c[1] ? AT_PICTURES : c[2] ? AT_VIDEO : AT_AUDIO;
	return AT_MIXED;
}
static void ap_describe(void) {                                        /* "CD Drive (sr0) PHOTOS", "Removable Disk (sdb1) STICK" */
	const char *b = strrchr(ap_dev, '/'); b = b ? b + 1 : ap_dev;
	if (!strncmp(b, "sr", 2)) snprintf(ap_drive, sizeof ap_drive, "%s", ap_udev_int(ap_dev, "ID_CDROM_BD") ? "BD-ROM Drive" : ap_udev_int(ap_dev, "ID_CDROM_DVD_RW") || ap_udev_int(ap_dev, "ID_CDROM_DVD_PLUS_RW") ? "DVD RW Drive" : ap_udev_int(ap_dev, "ID_CDROM_DVD") ? "DVD Drive" : "CD Drive");
	else snprintf(ap_drive, sizeof ap_drive, "Removable Disk");
	if (!ap_label[0]) ap_udev(ap_dev, "ID_FS_LABEL", ap_label, sizeof ap_label);
	if (!ap_label[0] && ap_mnt[0]) { const char *m = strrchr(ap_mnt, '/'); snprintf(ap_label, sizeof ap_label, "%s", m ? m + 1 : ap_mnt); }
	for (char *c = ap_label; *c; c++) if (*c == '_') *c = ' ';
	if (*b) { char t[64]; snprintf(t, sizeof t, "%s (%s)", ap_drive, b); snprintf(ap_drive, sizeof ap_drive, "%s", t); }
}

/* ---- doing it ---- */
static void ap_spawn(char **argv) { GError *e = NULL; if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, &e)) { if (e) g_error_free(e); } }
static gint ap_name_cmp(gconstpointer a, gconstpointer b) { return g_strcmp0(*(char *const *)a, *(char *const *)b); }
static void ap_files(const char *dir, int depth, int kind, GPtrArray *a) {   /* media files to hand to Windows Media Player */
	if (depth > 4 || a->len >= 60) return;
	DIR *d = opendir(dir); struct dirent *e; if (!d) return;
	GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
	while ((e = readdir(d))) if (e->d_name[0] != '.') g_ptr_array_add(names, g_strdup(e->d_name));
	closedir(d);
	g_ptr_array_sort(names, ap_name_cmp);                              /* the order on the disc: track 1 first */
	for (guint i = 0; i < names->len && a->len < 60; i++) {
		const char *n = g_ptr_array_index(names, i);
		char p[PATH_MAX]; snprintf(p, sizeof p, "%s/%s", dir, n); struct stat st; if (stat(p, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) ap_files(p, depth + 1, kind, a);
		else if (kind < 0 ? strcasestr(n, ".dat") || strcasestr(n, ".mpg") : ap_kind_of(n) == kind || (kind == 2 && ap_kind_of(n) == 3)) g_ptr_array_add(a, g_strdup(p));
	}
	g_ptr_array_free(names, TRUE);
}
static void ap_run(int a, int t) {
	const char *k = ap_a[a].key;
	if (!strcmp(k, "none") || !strcmp(k, "ask")) return;
	if (!strncmp(k, "wmp", 3)) {
		const char *disc = !strcmp(k, "wmpcd") || !strcmp(k, "wmpdvd") ? "--disc=play" : !strcmp(k, "wmprip") ? "--disc=rip" : !strcmp(k, "wmpburncd") || !strcmp(k, "wmpburndvd") ? "--disc=burn" : NULL;
		if (disc) { char *av[] = { "wayhorn-wmp", (char *)disc, NULL }; ap_spawn(av); return; }
		if (!ap_try_mount()) return;
		GPtrArray *f = g_ptr_array_new_with_free_func(g_free); g_ptr_array_add(f, g_strdup("wayhorn-wmp"));
		if (!strcmp(k, "wmpvcd") || !strcmp(k, "wmpsvcd")) { char d[PATH_MAX]; if (ap_ci(ap_mnt, !strcmp(k, "wmpvcd") ? "MPEGAV" : "MPEG2", d, sizeof d)) ap_files(d, 0, -1, f); }
		else ap_files(ap_mnt, 0, t == AT_AUDIO ? 3 : 2, f);
		g_ptr_array_add(f, NULL); ap_spawn((char **)f->pdata); g_ptr_array_free(f, TRUE); return;
	}
	if (!strcmp(k, "dvdmaker")) { char *av[] = { "wayhorn-dvdmaker", NULL }; ap_spawn(av); return; }
	if (!strcmp(k, "burnfiles")) { const char *b = strrchr(ap_dev, '/'); char a[48]; snprintf(a, sizeof a, "burn:%s", b ? b + 1 : ap_dev); char *av[] = { "wayhorn-explorer", a, NULL }; ap_spawn(av); return; }   /* the disc in Explorer: Burn a Disc */
	if (!ap_try_mount()) return;
	if (!strcmp(k, "folder")) { char *av[] = { "wayhorn-explorer", ap_mnt, NULL }; ap_spawn(av); }
	else if (!strcmp(k, "import")) { char *av[] = { "wayhorn-photos", "--import", ap_mnt, NULL }; ap_spawn(av); }
	else if (!strcmp(k, "view")) { char *av[] = { "wayhorn-photos", ap_mnt, NULL }; ap_spawn(av); }
	else if (!strcmp(k, "install") || !strcmp(k, "runenh")) {          /* autorun.inf's open= (or setup.exe), through Wine */
		char inf[PATH_MAX], l[600], exe[400] = "";
		if (ap_ci(ap_mnt, "autorun.inf", inf, sizeof inf)) { FILE *f = fopen(inf, "r"); while (f && fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; if (!strncasecmp(l, "open=", 5)) { snprintf(exe, sizeof exe, "%s", l + 5); break; } } if (f) fclose(f); }
		if (!exe[0]) snprintf(exe, sizeof exe, "setup.exe");
		char *sp = strchr(exe, ' '); if (sp) *sp = 0;                   /* the program, without its arguments */
		for (char *c = exe; *c; c++) if (*c == '\\') *c = '/';
		char path[PATH_MAX]; snprintf(path, sizeof path, "%s/%s", ap_mnt, exe);
		char *av[] = { "wine", path, NULL }; ap_spawn(av);
	}
}

/* ---- the Control Panel page ---- */
static char ap_ed[AT_N][16]; static bool ap_ed_enabled; static double ap_scroll; static int ap_pick_t;
static struct rect ap_combo_r[AT_N], ap_check_r, ap_reset_r, ap_save_r, ap_cancel_r;
#define AP_W 784
#define AP_H 560
#define AP_CONTENT 763                                               /* the page's height: Reset all defaults ends at 762 */
static double ap_view_h(void) { return G.h - 42 - TOP_H; }
static double ap_max_scroll(void) { return fmax(0, AP_CONTENT - ap_view_h()); }
static void ap_page_init(void) { ap_load(); memcpy(ap_ed, ap_cfg, sizeof ap_ed); ap_ed_enabled = ap_enabled; ap_scroll = 0; }
static const char *ap_items[24]; static cairo_surface_t *ap_item_icons[24]; static int ap_item_act[24], ap_n_items;
static void ap_pick(int i) { if (i >= 0 && i < ap_n_items) snprintf(ap_ed[ap_pick_t], sizeof ap_ed[ap_pick_t], "%s", ap_a[ap_item_act[i]].key); }
static const char *ap_combo_text(int a) {                              /* "Play audio CD using Windows Media Player" */
	static char b[24][96]; static int k; k = (k + 1) % 24;
	snprintf(b[k], sizeof b[k], "%s%s%s", ap_a[a].l1, ap_a[a].l2[0] ? " " : "", ap_a[a].l2); return b[k];
}
static void draw_ap_page(cairo_t *cr) {
	double top = TOP_H, vb = G.h - 42;                                 /* the content scrolls between the address row and the bottom band */
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	cairo_save(cr); cairo_rectangle(cr, 0, top, G.w, vb - top); cairo_clip(cr);
	double y0 = top - ap_scroll, right = G.w - 27;
	ui_text(cr, "Segoe UI 12", "Choose what happens when you insert each type of media or device", 61, y0 + 9, right - 61 - 30, 0, HDG, 1, false);
	{ /* the blue ? : Help and Support */
		double hx = G.w - 44, hy = y0 + 11;
		r_help = (struct rect){ hx, hy, 16, 16 };
		cairo_new_path(cr); cairo_arc(cr, hx + 8, hy + 8, 7.5, 0, 2 * M_PI);
		cairo_pattern_t *hg = cairo_pattern_create_radial(hx + 7, hy + 4, 1, hx + 8, hy + 8, 9);
		cairo_pattern_add_color_stop_rgb(hg, 0, 0.55, 0.78, 1); cairo_pattern_add_color_stop_rgb(hg, 1, 0.08, 0.30, 0.72);
		cairo_set_source(cr, hg); cairo_fill_preserve(cr); cairo_pattern_destroy(hg);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.85); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		ui_text(cr, "Segoe UI Bold 9", "?", hx - 1, hy - 1, 18, 1, 1, 1, 1, 1, false);
	}
	ap_check_r = (struct rect){ 60, y0 + 38, 13 + 8 + ui_text_width(ui_font, "Use AutoPlay for all media and devices"), 15 };
	ui_checkbox(cr, 60, y0 + 38, ap_ed_enabled, true, inr(ap_check_r, px, py), false);
	ui_text_mn(cr, ui_font, "&Use AutoPlay for all media and devices", 75, y0 + 36, 300, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Media", 61, y0 + 62, 100, 0, 0, 0, 0, 1, false);
	{ double lx = 61 + ui_text_width(ui_font, "Media") + 6; cairo_set_source_rgb(cr, 0.84, 0.86, 0.89); cairo_rectangle(cr, lx, y0 + 70, right - lx, 1); cairo_fill(cr); }
	for (int t = 0; t < AT_N; t++) {
		double rc = y0 + ap_t[t].y + 1, cy = rc - 12;
		char ic[64]; snprintf(ic, sizeof ic, "controlpanel/ap_%s.png", ap_t[t].icon); ap_paint_icon(cr, ic, 60, rc - 8, 16);
		ui_text(cr, ui_font, ap_t[t].label, 81, cy + 3, 195, 0, 0, 0, 0, 1, false);
		ap_combo_r[t] = (struct rect){ 281, cy, 350, 24 };
		bool en = ap_ed_enabled, hot = en && inr(ap_combo_r[t], px, py) && py >= top && py < vb;
		ui_combo_frame(cr, 281, cy, 350, 24, en, hot, false);
		int a = ap_ed[t][0] ? ap_act(ap_ed[t]) : -1;
		if (a < 0) { cairo_save(cr); ui_text(cr, "Segoe UI Italic 9", "Choose a default", 287, cy + 4, 300, 0, 0.43, 0.43, 0.43, 1, false); cairo_restore(cr); }
		else { ap_paint_icon(cr, ap_a[a].ic16, 286, cy + 4, 16); ui_text(cr, ui_font, ap_combo_text(a), 306, cy + 4, 300, 0, en ? 0 : 0.55, en ? 0 : 0.55, en ? 0 : 0.55, 1, false); }
	}
	ui_text(cr, ui_font, "Devices", 61, y0 + 679, 100, 0, 0, 0, 0, 1, false);
	{ double lx = 61 + ui_text_width(ui_font, "Devices") + 6; cairo_set_source_rgb(cr, 0.84, 0.86, 0.89); cairo_rectangle(cr, lx, y0 + 687, right - lx, 1); cairo_fill(cr); }
	ui_text(cr, ui_font, "Devices that you connect to your computer will be listed here.", 61, y0 + 714, right - 61, 1, 0, 0, 0, 1, false);
	ap_reset_r = (struct rect){ 61, y0 + 741, 118, 21 };
	{ bool hot = inr(ap_reset_r, px, py) && py < vb; ui_button_frame(cr, 61, y0 + 741, 118, 21, ui_button_state(true, hot, hot && mouse_down, false)); ui_text_mn(cr, ui_font, "&Reset all defaults", 61, y0 + 744, 118, 1, 0, 0, 0, 1, false); }
	cairo_restore(cr);
	if (ap_max_scroll() > 0) { double vh = vb - top, track = vh - 32, th = fmax(track * vh / AP_CONTENT, 14); ui_scrollbar_v(cr, G.w - 17, top, vh, (track - th) * ap_scroll / ap_max_scroll(), th, false); }
	/* the bottom band: Save, Cancel */
	cairo_set_source_rgb(cr, 204 / 255.0, 204 / 255.0, 204 / 255.0); cairo_rectangle(cr, 0, vb, G.w, 1); cairo_fill(cr);
	cairo_set_source_rgb(cr, 240 / 255.0, 240 / 255.0, 240 / 255.0); cairo_rectangle(cr, 0, vb + 1, G.w, G.h - vb - 1); cairo_fill(cr);
	ap_save_r = (struct rect){ G.w - 187, G.h - 31, 74, 21 }; ap_cancel_r = (struct rect){ G.w - 105, G.h - 31, 74, 21 };
	for (int k = 0; k < 2; k++) { struct rect r = k ? ap_cancel_r : ap_save_r; bool hot = inr(r, px, py); ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(true, hot, hot && mouse_down, !k)); ui_text_mn(cr, ui_font, k ? "&Cancel" : "&Save", r.x, r.y + 3, r.w, 1, 0, 0, 0, 1, false); }
	draw_top(cr);
}
static bool ap_page_click(bool down) {
	double vb = G.h - 42;
	if (down) return true;
	if (inr(ap_save_r, px, py)) { memcpy(ap_cfg, ap_ed, sizeof ap_cfg); ap_enabled = ap_ed_enabled; ap_save(); G.running = false; return true; }
	if (inr(ap_cancel_r, px, py)) { G.running = false; return true; }
	if (py < TOP_H || py >= vb) return false;
	if (inr(ap_check_r, px, py)) { ap_ed_enabled = !ap_ed_enabled; return true; }
	if (inr(ap_reset_r, px, py)) { memset(ap_ed, 0, sizeof ap_ed); return true; }
	for (int t = 0; t < AT_N && ap_ed_enabled; t++) if (inr(ap_combo_r[t], px, py)) {
		int acts[16]; int n = ap_list(t, acts), sel = 0; ap_n_items = 0;
		for (int i = 0; i < n; i++) { ap_item_act[ap_n_items] = acts[i]; ap_items[ap_n_items] = ap_combo_text(acts[i]); ap_item_icons[ap_n_items] = ap_icon(ap_a[acts[i]].ic16); if (!strcmp(ap_ed[t], ap_a[acts[i]].key)) sel = ap_n_items; ap_n_items++; }
		ap_pick_t = t; lp_next_icons = ap_item_icons;
		lp_open(ap_combo_r[t], (int)ap_combo_r[t].w, ap_items, ap_n_items, ap_ed[t][0] ? sel : -1, ap_pick);
		return true;
	}
	return false;
}
static void ap_page_axis(double dy) { ap_scroll = fmin(ap_max_scroll(), fmax(0, ap_scroll + (dy > 0 ? 45 : -45))); }

/* ---- the AutoPlay dialog ---- */
#define APD_W 318
static int apd_acts[16], apd_n, apd_general = -1, apd_focus = -1, apd_hover = -1; static bool apd_always;
static struct rect apd_item_r[16], apd_check_r, apd_link_r;
/* the glass under the pointer fades in quickly and out slowly, as Vista's command links do (times by eye, not measured) */
#define APD_FADE_IN 120.0
#define APD_FADE_OUT 350.0
static double apd_lvl[16]; static long apd_fade_t;
static bool apd_fading(void) { for (int i = 0; i < apd_n; i++) if (apd_lvl[i] != (i == apd_hover ? 1 : 0)) return true; return false; }
static void apd_fade_step(void) {
	long now = now_ms(); double dt = apd_fade_t ? fmin(33, (double)(now - apd_fade_t)) : 0; apd_fade_t = now;   /* after an idle spell the step starts small */
	for (int i = 0; i < apd_n; i++) {
		if (i == apd_hover) apd_lvl[i] = fmin(1, apd_lvl[i] + dt / APD_FADE_IN);
		else apd_lvl[i] = fmax(0, apd_lvl[i] - dt / APD_FADE_OUT);
	}
}
static int apd_height(void) {
	double y = 102; int nt = apd_general >= 0 ? apd_general : apd_n;
	if (nt > 0) y += 21 + nt * 36;
	if (apd_general >= 0) y += 21 + (apd_n - apd_general) * 36;
	return (int)(y + 8 + 29);
}
/* called from main before the window exists: false = nothing to show (AutoPlay off, or a default was chosen and done) */
static bool apd_prepare(const char *arg) {
	if (!strncmp(arg, "/dev/", 5)) snprintf(ap_dev, sizeof ap_dev, "%s", arg); else snprintf(ap_mnt, sizeof ap_mnt, "%s", arg);
	ap_find_mount();
	ap_load();
	if (!ap_enabled) return false;
	ap_type = ap_classify();
	if (ap_type < 0) return false;
	int d = ap_cfg[ap_type][0] ? ap_act(ap_cfg[ap_type]) : -1;
	if (d >= 0 && strcmp(ap_a[d].key, "ask")) { ap_run(d, ap_type); return false; }
	ap_describe();
	int acts[16], n = ap_list(ap_type, acts); apd_n = 0; apd_general = -1; int folder = -1;
	for (int i = 0; i < n; i++) { const char *k = ap_a[acts[i]].key; if (!strcmp(k, "none") || !strcmp(k, "ask")) continue; if (!strcmp(k, "folder")) { folder = acts[i]; continue; } apd_acts[apd_n++] = acts[i]; }
	if (folder >= 0) { apd_general = apd_n; apd_acts[apd_n++] = folder; }
	apd_focus = apd_general >= 0 ? apd_general : apd_n ? 0 : -1;      /* the VM's dialog came up on "Open folder to view files" */
	return true;
}
static void draw_apd(cairo_t *cr) {
	apd_fade_step();
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	ap_paint_icon(cr, "controlpanel/ap32_drive.png", 17, 8, 32);
	char t[260]; snprintf(t, sizeof t, "%s %s", ap_drive, ap_label); ui_text(cr, "Segoe UI 12", t, 54, 13, G.w - 64, 0, HDG, 1, false);
	char ck[120]; snprintf(ck, sizeof ck, "Always do this for %s:", ap_t[ap_type].plural);
	apd_check_r = (struct rect){ 19, 70, 13 + 6 + ui_text_width(ui_font, ck), 15 };
	ui_checkbox(cr, 19, 71, apd_always, true, inr(apd_check_r, px, py), false);
	ui_text(cr, ui_font, ck, 34.5, 69, G.w - 40, 0, 0, 0, 0, 1, false);
	double y = 102;
	for (int g = 0; g < 2; g++) {
		int a0 = g ? apd_general : 0, a1 = g ? apd_n : apd_general >= 0 ? apd_general : apd_n;
		if (a0 < 0 || a1 <= a0) continue;
		double band = apd_focus >= a0 && apd_focus < a1 ? 1 : 0;
		for (int i = a0; i < a1; i++) band = fmax(band, apd_lvl[i]);
		if (band > 0) {                                                /* the group of the item in focus: a pale band behind its title */
			cairo_push_group(cr);
			cairo_pattern_t *bg = cairo_pattern_create_linear(0, y - 1, 0, y + 18);
			cairo_pattern_add_color_stop_rgb(bg, 0, 0.94, 0.97, 1); cairo_pattern_add_color_stop_rgb(bg, 1, 0.89, 0.94, 0.99);
			cairo_set_source(cr, bg); cairo_rectangle(cr, 18, y - 1, G.w - 36, 19); cairo_fill(cr); cairo_pattern_destroy(bg);
			cairo_set_source_rgb(cr, 0.85, 0.91, 0.97); cairo_set_line_width(cr, 1); cairo_rectangle(cr, 18.5, y - 0.5, G.w - 37, 18); cairo_stroke(cr);
			cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, band);
		}
		char gt[120]; if (g) snprintf(gt, sizeof gt, "General options"); else snprintf(gt, sizeof gt, "%s options", ap_t[ap_type].label);
		ui_text(cr, ui_font, gt, 30.5, y, 200, 0, 0.12, 0.25, 0.62, 1, false);
		double lx = 30.5 + ui_text_width(ui_font, gt) + 6; cairo_set_source_rgb(cr, 0.70, 0.78, 0.90); cairo_rectangle(cr, lx, y + 8, G.w - 29 - lx, 1); cairo_fill(cr);
		y += 21;
		for (int i = a0; i < a1; i++) {
			int a = apd_acts[i]; apd_item_r[i] = (struct rect){ 21, y - 2, G.w - 43, 34 };
			struct rect r = apd_item_r[i]; double lv = apd_lvl[i];
			if (i == apd_focus && lv < 1) { cairo_push_group(cr); ui_glass_hover(cr, r.x, r.y, r.w, r.h, 2, 1); cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, 1 - lv); }   /* the focus look, under the hover glass as it comes */
			if (lv > 0) { cairo_push_group(cr); ui_glass_hover(cr, r.x, r.y, r.w, r.h, 2, 0); cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, lv); }
			ap_paint_icon(cr, ap_a[a].ic32, 22, y, 32);
			ui_text(cr, ui_font, ap_a[a].l1, 57.5, y + 1, G.w - 70, 0, 0, 0, 0, 1, false);
			if (ap_a[a].l2[0]) ui_text(cr, ui_font, ap_a[a].l2, 57.5, y + 14, G.w - 70, 0, 0.5, 0.5, 0.5, 1, false);
			else if (!strcmp(ap_a[a].key, "install") || !strcmp(ap_a[a].key, "runenh")) ui_text(cr, ui_font, "Publisher not specified", 57.5, y + 14, G.w - 70, 0, 0.5, 0.5, 0.5, 1, false);
			y += 36;
		}
	}
	apd_link_r = (struct rect){ 18, y + 8, ui_text_width(ui_font, "Set AutoPlay defaults in Control Panel"), 17 };
	ul(cr, "Set AutoPlay defaults in Control Panel", 18, y + 8, inr(apd_link_r, px, py));
}
static void apd_choose(int i) {
	if (i < 0 || i >= apd_n) return;
	if (apd_always) { ap_load(); snprintf(ap_cfg[ap_type], sizeof ap_cfg[ap_type], "%s", ap_a[apd_acts[i]].key); ap_save(); }
	ap_run(apd_acts[i], ap_type); G.running = false;
}
static void apd_motion(void) { int h = -1; for (int i = 0; i < apd_n; i++) if (inr(apd_item_r[i], px, py)) h = i; apd_hover = h; }
static void apd_click(bool down) {
	if (down) return;
	if (inr(apd_check_r, px, py)) { apd_always = !apd_always; return; }
	if (inr(apd_link_r, px, py)) { char *av[] = { "wayhorn-explorer", "--autoplay", NULL }; ap_spawn(av); G.running = false; return; }
	for (int i = 0; i < apd_n; i++) if (inr(apd_item_r[i], px, py)) { apd_choose(i); return; }
}
static bool apd_key(xkb_keysym_t sym) {
	if (!apd_mode) return false;
	if (sym == XKB_KEY_Escape) { G.running = false; return true; }
	if (sym == XKB_KEY_Down || sym == XKB_KEY_Tab) { if (apd_n) apd_focus = (apd_focus + 1) % apd_n; return true; }
	if (sym == XKB_KEY_Up) { if (apd_n) apd_focus = (apd_focus + apd_n - 1) % apd_n; return true; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space) { apd_choose(apd_focus); return true; }
	return false;
}
