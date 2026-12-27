/* wayhorn-explorer: the folder: reading a directory, archives and disc images shown as folders, the Printers folder.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- the folder ---------- */

struct entry { char *name, *path, *type; const char *icon; bool dir, sel, thumb; off_t size; time_t mtime, taken; int gord; char gkey[48]; char *orig; time_t deleted; };
static char cwd[PATH_MAX];
static struct entry *ents; static int n_ents;
static int *vis; static int n_vis;
/* the selection box dragged over empty space */
static bool band; static double band_x0, band_y0, band_x1, band_y1; static bool band_ctrl; static bool *band_base;

static int rn_idx = -1;                              /* index into ents while a name is being edited */
static char rn_buf[256]; static bool rn_sel; static size_t rn_sel_end, rn_caret;   /* the selection is [0, rn_sel_end); rn_caret is a byte offset */
enum { V_XL, V_LARGE, V_MEDIUM, V_SMALL, V_LIST, V_DETAILS, V_TILES };
static int view_mode = V_DETAILS, group_by;            /* group_by: 0 none, 1 name, 2 date modified, 3 type, 4 size */
static double scroll_x, content_w, content_h_v;
struct item_lay { struct rect r; };
struct grp_lay { int first, count; char label[80]; struct rect r; };
static struct item_lay *lay; static struct grp_lay *glay; static int n_glay;
static void layout_compute(void);
static void compute_groups(void);
static int sort_col, sort_asc = 1;                 /* 0 name, 1 date, 2 type, 3 size */
static int anchor = -1;                            /* the row (in vis) a shift-click extends from */
static char search[128];
static double scroll_y;
static bool show_hidden, single_click;
static const char *col_names[6] = { "Name", "Date modified", "Type", "Size", "Tags", "" };
static const char *col_names_pic[6] = { "Name", "Date taken", "Tags", "Size", "Rating", "" };      /* the Pictures folder template */
static const char *col_names_prn[6] = { "Name", "Documents", "Status", "Comments", "Location", "Model" };   /* the VM's Printers folder has six */
static const char *col_names_bin[6] = { "Name", "Original Location", "Date Deleted", "Size", "Type", "" };
static const char *col_names_burn[6] = { "Name", "Size", "Type", "Date modified", "Location", "" };   /* a disc's waiting files (the VM) */
static const char *bn_view_dev(void);
/* the burn folder's headers in sort terms (sort_col is 0 name, 1 date, 2 type, 3 size): Name, Size, Type, Date modified */
static void bn_location(const char *path, char *out, size_t n);
static void bn_waiting_balloon(const char *dest);
static const char *shown_name(const struct entry *e);
static int hdr_sort(int h) { static const int m[4] = { 0, 3, 2, 1 }; return bn_view_dev() && h >= 0 && h < 4 ? m[h] : h; }
/* sort_col 4 is the burn folder's Location, which Vista sorts by when the folder opens (the VM) */
static bool hdr_sortable(int h) { return (h >= 0 && h < 4) || (h == 4 && bn_view_dev()); }
static bool pic_folder, g_virtual;                      /* g_virtual: the Computer or Recently Changed pseudo-folders */

#define CNAME(c) (in_trash() ? col_names_bin[c] : bn_view_dev() ? col_names_burn[c] : printers ? col_names_prn[c] : pic_folder ? col_names_pic[c] : col_names[c])

/* the date a picture was taken: EXIF DateTimeOriginal of a JPEG, else the file's modification time */
static time_t exif_taken(const char *path, time_t fallback) {
	FILE *f = fopen(path, "rb"); if (!f) return fallback;
	unsigned char buf[65536]; size_t n = fread(buf, 1, sizeof buf, f); fclose(f);
	if (n < 12 || buf[0] != 0xFF || buf[1] != 0xD8) return fallback;
	size_t i = 2;
	while (i + 4 < n && buf[i] == 0xFF) {
		int m = buf[i + 1]; size_t len = (buf[i + 2] << 8) | buf[i + 3];
		if (m == 0xE1 && i + 10 < n && !memcmp(buf + i + 4, "Exif\0\0", 6)) {
			const unsigned char *t = buf + i + 10; size_t tl = n - (i + 10);
			bool le = t[0] == 'I';
			#define R16(o) (le ? (t[o] | t[(o) + 1] << 8) : (t[o] << 8 | t[(o) + 1]))
			#define R32(o) (le ? (t[o] | t[(o)+1] << 8 | t[(o)+2] << 16 | (unsigned)t[(o)+3] << 24) : ((unsigned)t[o] << 24 | t[(o)+1] << 16 | t[(o)+2] << 8 | t[(o)+3]))
			if (tl < 16) return fallback;
			size_t ifd = R32(4);
			for (int pass = 0; pass < 2 && ifd + 2 < tl; pass++) {
				int cnt = R16(ifd); size_t sub = 0;
				for (int k = 0; k < cnt && ifd + 2 + k * 12 + 12 <= tl; k++) {
					size_t e = ifd + 2 + k * 12; int tag = R16(e);
					if (tag == 0x8769) sub = R32(e + 8);
					if (tag == 0x9003 || (tag == 0x0132 && pass == 0)) {
						size_t off = R32(e + 8);
						if (off + 19 <= tl) { struct tm tm = { 0 }; if (sscanf((const char *)t + off, "%d:%d:%d %d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) == 6) { tm.tm_year -= 1900; tm.tm_mon -= 1; tm.tm_isdst = -1; time_t r = mktime(&tm); if (r > 0) return r; } }
					}
				}
				if (!sub) break; ifd = sub;
			}
			#undef R16
			#undef R32
			return fallback;
		}
		i += 2 + len;
	}
	return fallback;
}
static time_t entry_taken(const struct entry *e);
static double col_w[6] = { 160, 120, 120, 80, 80, 140 };
static bool col_show[6] = { true, true, true, true, true, true };      /* Name is always shown */
#define CW(c) (col_show[c] ? col_w[c] : 0)
#define NCOLS (printers ? 6 : 5)                                  /* columns of the folder shown; the last one fills the width */
#define LASTC (NCOLS - 1)
static char status_msg[160];

/* history */
#define HMAX 64
static char hist[HMAX][PATH_MAX]; static int hn, hpos;

static int in_fd = -1, in_wd = -1;
static bool reload_pending; static long reload_at;

static int ms_to_next_second(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return (int)(1000 - t.tv_nsec / 1000000L) + 2; }   /* the wall clock's next tick */
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }

static void free_entries(void) {
	for (int i = 0; i < n_ents; i++) { free(ents[i].name); free(ents[i].path); free(ents[i].type); free(ents[i].orig); }
	free(ents); free(vis); ents = NULL; vis = NULL; n_ents = n_vis = 0;
}

static const char *icon_for_type(const char *ct) {
	if (!ct) return "file";
	if (g_str_has_prefix(ct, "image/")) return "image";
	if (g_str_has_prefix(ct, "audio/")) return "audio";
	if (g_str_has_prefix(ct, "video/")) return "video";
	if (g_str_has_prefix(ct, "text/")) return "text";
	if (g_str_has_prefix(ct, "font/") || strstr(ct, "font")) return "font";
	if (strstr(ct, "zip") || strstr(ct, "tar") || strstr(ct, "compress") || strstr(ct, "7z") || strstr(ct, "rar") || strstr(ct, "gzip") || strstr(ct, "xz")) return "archive";
	if (strstr(ct, "executable") || strstr(ct, "msdownload") || strstr(ct, "shellscript") || strstr(ct, "msdos-program")) return "exe";
	return "file";
}

static struct rect list_rect(void) { return (struct rect){ NAV_W + 2, TOP_H + CB_H + HDR_H, LIST_R - NAV_W - 2, G.h - TOP_H - CB_H - HDR_H - DET_H }; }

static int cmp_entries(const void *a, const void *b) {
	const struct entry *x = a, *y = b;
	if (group_by) {
		if (x->gord != y->gord) return sort_asc ? x->gord - y->gord : y->gord - x->gord;
		if (group_by == 3) { int g = strcasecmp(x->gkey, y->gkey); if (g) return sort_asc ? g : -g; }
	}
	if (x->dir != y->dir) return x->dir ? -1 : 1;                      /* folders first, whatever the column */
	int r = 0;
	switch (sort_col) {
	case 1: { time_t a = pic_folder ? entry_taken(x) : x->mtime, b = pic_folder ? entry_taken(y) : y->mtime; r = (a > b) - (a < b); break; }
	case 2: r = strcasecmp(x->type ? x->type : "", y->type ? y->type : ""); break;
	case 3: r = (x->size > y->size) - (x->size < y->size); break;
	case 4: if (bn_view_dev()) { char lx[PATH_MAX], ly[PATH_MAX]; bn_location(x->path, lx, sizeof lx); bn_location(y->path, ly, sizeof ly); r = strcasecmp(lx, ly); } break;
	}
	if (!r) r = strcasecmp(x->name, y->name);
	if (!r) r = strcmp(x->name, y->name);
	return sort_asc ? r : -r;
}

static time_t entry_taken(const struct entry *e) { struct entry *m = (struct entry *)e; if (!m->taken) m->taken = (!strcmp(m->icon, "image") ? exif_taken(m->path, m->mtime) : m->mtime); return m->taken; }
static void rebuild_vis(void) {
	{ int imgs = 0; for (int i = 0; i < n_ents; i++) if (!ents[i].dir && ents[i].icon && !strcmp(ents[i].icon, "image")) imgs++; pic_folder = n_ents > 0 && imgs * 2 > n_ents && !g_virtual; }
	free(vis);
	vis = calloc(n_ents ? n_ents : 1, sizeof *vis);
	n_vis = 0;
	for (int i = 0; i < n_ents; i++) {
		if (search[0] && !strcasestr(ents[i].name, search)) continue;
		if (ch_pats && !ents[i].dir) { bool ok = false; for (char **q = ch_pats; *q && !ok; q++) ok = fnmatch(*q, ents[i].name, FNM_CASEFOLD) == 0; if (!ok) continue; }
		if (chooser == 3 && !ents[i].dir) continue;                                         /* a folder picker only lists folders */
		vis[n_vis++] = i;
	}
	layout_compute();
}

static void sort_entries(void) {
	char *keep = NULL;                                                    /* keep the selection through the re-sort */
	GPtrArray *sel = g_ptr_array_new();
	for (int i = 0; i < n_ents; i++) if (ents[i].sel) g_ptr_array_add(sel, g_strdup(ents[i].name));
	compute_groups();
	qsort(ents, n_ents, sizeof *ents, cmp_entries);
	for (int i = 0; i < n_ents; i++) {
		ents[i].sel = false;
		for (guint k = 0; k < sel->len; k++) if (!strcmp(g_ptr_array_index(sel, k), ents[i].name)) ents[i].sel = true;
	}
	g_ptr_array_free(sel, TRUE);
	(void)keep;
	rebuild_vis();
}

static bool welcome_auto;
/* Memento (shell/memento.c) is the Games page with another source: the games of a PS2 disk, or the disks to open */
struct game;
static bool mm_mode; static const char *mm_arg;
static void mm_load(void); static void mm_play(int gi); static void mm_draw_side(cairo_t *cr); static void mm_draw_details(cairo_t *cr);
static int mm_tip(const struct game *g, char l[][160]); static int mm_cmp(const struct game *x, const struct game *y, int col);
static const char *const *mm_columns(void); static void mm_row(const struct game *g, const char *col[6], char *buf, size_t n);
static bool mm_connected(void); static void mm_disconnect(void); static const char *mm_disk_name(void); static void mm_start(void); static bool mm_poll(void);
static void mm_dlg_draw(cairo_t *cr, double x, double y, int w, int h); static void mm_dlg_click(int kind, int b); static bool mm_busy(void);
static void mm_add_games(void); static void mm_ask_delete(void); static bool mm_game_selected(void);
static bool mm_props_click(double x, double y); static bool mm_props_key(xkb_keysym_t sym, uint32_t key); static void mm_props_axis(double dy);
static bool mm_opens(void); static const char *mm_add_label(void); static const char *mm_add_icon(void); static bool mm_exportable(void); static bool mm_renamable(void); static bool mm_props_ok(void);
static void mm_action(int act); static const char *mm_place_crumb(int level); static void mm_up(void); static const char *mm_empty_text(void);
static int mm_add_h(void); static bool mm_add_click(double x, double y); static void mm_drop(GPtrArray *paths); static bool mm_drop_ok(void);
static bool games_mode, system_mode, welcome_mode, cp_mode, dt_mode, power_mode, wset_mode, perf_mode, pf_mode, list_mode; static int list_kind;
static bool ap_mode, apd_mode;                                       /* AutoPlay: the Control Panel page, the dialog when media comes in */
static bool dfp_mode, ow_mode, pr_mode;                             /* Default Programs, the Open With dialog, Problem Reports (dpcpl.c, prcpl.c) */
enum { DFP_MAIN, DFP_PROGRAMS, DFP_PROGASSOC, DFP_FILEASSOC };
static int dfp_page = DFP_MAIN, dfp_sp; static bool dfp_back(void); static const char *dfp_crumb(void);
struct burner;
static bool bnp_mode, bnw_mode; static char bn_arg[16];              /* burning: "Burn a Disc" and the "Burn to Disc" wizard (shell/burn.c) */
static void bn_add_drives(void); static const char *bn_view_dev(void); static const char *bn_view_name(void); static const char *bn_view_icon(void);
static bool bn_nav(const char *path, bool push); static void bn_tick(void); static void bn_burn_selection(void); static void bn_delete_temp(const char *dev);
static void draw_bnp(cairo_t *cr); static void draw_bnw(cairo_t *cr); static void bnw_tick(void); static bool bnw_busy(void); static struct burner *bn_first_blank(void);
static void bn_spawn_self(const char *flag, const char *dev, int kind);
static bool dtset_mode, tzset_mode, inetset_mode;                   /* Date and Time's three sub-dialogs */   /* list_kind 0 printers, 1 user accounts */
static bool recent, printers;                               /* the virtual "Recently Changed" and Control Panel > Printers folders */
static bool computer;                                       /* the virtual "Computer" folder: the drives, as Vista shows them */
struct drive { char name[128], type[40], mount[PATH_MAX], dev[128], fs[24], gtitle[48]; double total, avail; int group, tgroup, gkey; bool removable, nosize, locked; const char *icon; void *gv, *gd; };   /* gv/gd: GIO's GVolume/GDrive (volumes.c); nosize: not mounted, so no space bar */
static struct drive drives[40]; static int n_drives, drive_sel = -1, drive_hot = -1;
static int cgroup_mode = 1;                                   /* Computer: 0 none, 1 type, 2 total size, 3 free space */
static int n_groups; static char gtitles[40][48];
static bool group_open[40] = { true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true };
static const char *group_names[4] = { "Hard Disk Drives", "Devices with Removable Storage", "Network Location", "Portable Devices" };
static void vm_add_drives(void); static bool vm_open(const char *path, bool push); static bool vm_eject(struct drive *d); static void vm_tick(void);
static void vm_pw_answer(bool ok); static bool vm_pw_pending(void); static int vm_busy;
static int drive_of(const char *path);
static bool srh_mode; static void srh_load(void); static void draw_srh(cairo_t *cr);   /* Safely Remove Hardware (saferemove.c) */
static struct rect drive_r[40], group_r[40];
static char pc_host[64], pc_cpu[128]; static double pc_mem;

/* the device a device-mapper one (an unlocked LUKS volume) sits on: /dev/mapper/luks-... or /dev/dm-0 -> "sdb1" */
static bool dev_under(const char *dev, char *out, size_t n) {
	char rp[PATH_MAX]; out[0] = 0;
	if (!dev || !realpath(dev, rp) || !g_str_has_prefix(rp, "/dev/dm-")) return false;
	char sl[96]; snprintf(sl, sizeof sl, "/sys/class/block/%s/slaves", rp + 5);
	DIR *sd = opendir(sl); struct dirent *se;
	while (sd && (se = readdir(sd))) if (se->d_name[0] != '.') { snprintf(out, n, "%s", se->d_name); break; }
	if (sd) closedir(sd);
	return out[0] != 0;
}
static void scan_drives(void) {
	n_drives = 0; drive_sel = -1;
	FILE *f = fopen("/proc/mounts", "r");
	char dev[256], mp[PATH_MAX], fs[32], line[1024];
	static const char *skip_fs[] = { "proc", "sysfs", "devtmpfs", "tmpfs", "cgroup", "cgroup2", "devpts", "mqueue", "securityfs", "debugfs", "tracefs", "configfs", "bpf", "pstore", "fusectl", "autofs", "hugetlbfs", "binfmt_misc", "efivarfs", "overlay", "squashfs", "ramfs", "rpc_pipefs", "nsfs", "fuse.portal", "fuse.gvfsd-fuse", "fuse.xwayland", "binder", "selinuxfs", NULL };
	while (f && fgets(line, sizeof line, f) && n_drives < 40) {
		if (sscanf(line, "%255s %4095s %31s", dev, mp, fs) != 3) continue;
		bool skip = false; for (int i = 0; skip_fs[i]; i++) if (!strcmp(fs, skip_fs[i])) skip = true;
		if (skip) continue;
		/* octal escapes in the mount point (a space is \040) */
		char clean[PATH_MAX]; size_t j = 0;
		for (size_t i = 0; mp[i] && j + 1 < sizeof clean; i++) { if (mp[i] == '\\' && isdigit((unsigned char)mp[i + 1])) { clean[j++] = (char)strtol((char[]){ mp[i + 1], mp[i + 2], mp[i + 3], 0 }, NULL, 8); i += 3; } else clean[j++] = mp[i]; }
		clean[j] = 0;
		if (g_str_has_prefix(clean, "/sys") || g_str_has_prefix(clean, "/proc") || g_str_has_prefix(clean, "/dev") || g_str_has_prefix(clean, "/snap") || g_str_has_prefix(clean, "/var/lib") || (g_str_has_prefix(clean, "/run") && !g_str_has_prefix(clean, "/run/media")) || !strcmp(clean, "/boot") || g_str_has_prefix(clean, "/boot/") || !strcmp(clean, "/efi") || g_str_has_prefix(clean, "/efi/")) continue;     /* system partitions are not drives to a user */
		bool dup = false; for (int i = 0; i < n_drives; i++) if (!strcmp(drives[i].mount, clean) || (g_str_has_prefix(dev, "/dev/") && !strcmp(drives[i].dev, dev))) dup = true;     /* btrfs subvolumes mount one disk several times */
		if (dup) continue;
		struct statvfs sv; if (statvfs(clean, &sv) != 0 || !sv.f_blocks) continue;
		bool net = g_str_has_prefix(fs, "nfs") || !strcmp(fs, "cifs") || !strcmp(fs, "smb3") || g_str_has_prefix(fs, "fuse.sshfs") || !strcmp(fs, "davfs") || !strcmp(fs, "9p");
		bool optical = !strcmp(fs, "iso9660") || !strcmp(fs, "udf");
		bool removable = g_str_has_prefix(clean, "/run/media/") || g_str_has_prefix(clean, "/media/") || optical;
		if (!net && !removable && strncmp(dev, "/dev/", 5) != 0) continue;
		struct drive *d = &drives[n_drives++]; memset(d, 0, sizeof *d);
		snprintf(d->mount, sizeof d->mount, "%s", clean); snprintf(d->dev, sizeof d->dev, "%s", dev); snprintf(d->fs, sizeof d->fs, "%s", fs); d->removable = removable;
		d->total = (double)sv.f_blocks * sv.f_frsize; d->avail = (double)sv.f_bavail * sv.f_frsize;
		d->tgroup = d->group = net ? 2 : removable ? 1 : 0;
		const char *base = strrchr(clean, '/'); base = base && base[1] ? base + 1 : "";
		if (!strcmp(clean, "/")) { snprintf(d->name, sizeof d->name, "Local Disk (/)"); d->icon = "drivesys"; }
		else if (net) { snprintf(d->name, sizeof d->name, "%s (%s)", base[0] ? base : dev, clean); d->icon = "drivenet"; }
		else if (optical) { snprintf(d->name, sizeof d->name, "CD Drive (%s)", base[0] ? base : clean); d->icon = "drivecd"; }
		else if (removable) { const char *db = g_str_has_prefix(dev, "/dev/") ? dev + 5 : clean;     /* Vista: "Ventoy (E:)", here the device: "Ventoy (sda1)" */
			char under[64]; if (dev_under(dev, under, sizeof under)) db = under;   /* an unlocked LUKS volume: the device under it (dm-0 -> sdb1) */
			snprintf(d->name, sizeof d->name, "%s (%s)", base[0] ? base : "Removable Disk", db); d->icon = "driveusb"; }
		else { snprintf(d->name, sizeof d->name, "Local Disk (%s)", clean); d->icon = "drive"; }
		snprintf(d->type, sizeof d->type, "%s", net ? "Network Drive" : optical ? "CD Drive" : removable ? "Removable Disk" : "Local Disk");
	}
	if (f) fclose(f);
	bn_add_drives();                                                     /* blank, empty or unmounted disc drives */
	vm_add_drives();                                                     /* USB sticks, cards, external disks, phones (volumes.c) */
	/* the machine: name, processor and memory, shown in the details pane */
	snprintf(pc_host, sizeof pc_host, "%s", g_get_host_name());
	for (char *c = pc_host; *c; c++) *c = toupper((unsigned char)*c);
	pc_cpu[0] = 0; pc_mem = 0;
	FILE *ci = fopen("/proc/cpuinfo", "r");
	while (ci && fgets(line, sizeof line, ci)) if (!strncmp(line, "model name", 10)) { char *c = strchr(line, ':'); if (c) { c++; while (*c == ' ') c++; line[strcspn(line, "\n")] = 0; snprintf(pc_cpu, sizeof pc_cpu, "%s", c); } break; }
	if (ci) fclose(ci);
	FILE *mi = fopen("/proc/meminfo", "r");
	while (mi && fgets(line, sizeof line, mi)) if (!strncmp(line, "MemTotal:", 9)) { pc_mem = atof(line + 9) / 1048576.0; break; }
	if (mi) fclose(mi);
}
static void scan_recent(void) {
	static const GUserDirectory dirs[] = { G_USER_DIRECTORY_DOCUMENTS, G_USER_DIRECTORY_PICTURES, G_USER_DIRECTORY_MUSIC, G_USER_DIRECTORY_VIDEOS, G_USER_DIRECTORY_DESKTOP, G_USER_DIRECTORY_DOWNLOAD };
	time_t limit = time(NULL) - 14 * 86400; int cap = 64;
	ents = calloc(cap, sizeof *ents);
	GPtrArray *todo = g_ptr_array_new_with_free_func(g_free); GArray *depth = g_array_new(FALSE, FALSE, sizeof(int));
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) { const char *d = g_get_user_special_dir(dirs[i]); if (d && strcmp(d, g_get_home_dir())) { g_ptr_array_add(todo, g_strdup(d)); int z = 0; g_array_append_val(depth, z); } }
	for (guint t = 0; t < todo->len && n_ents < 400; t++) {
		char *dir = g_ptr_array_index(todo, t); int dp = g_array_index(depth, int, t);
		DIR *d = opendir(dir); if (!d) continue;
		struct dirent *de;
		while ((de = readdir(d)) && n_ents < 400) {
			if (de->d_name[0] == '.') continue;
			char *path = g_build_filename(dir, de->d_name, NULL); struct stat st;
			if (stat(path, &st) != 0) { g_free(path); continue; }
			if (S_ISDIR(st.st_mode)) { if (dp < 3 && todo->len < 300) { g_ptr_array_add(todo, path); int z = dp + 1; g_array_append_val(depth, z); } else g_free(path); continue; }
			if (st.st_mtime < limit) { g_free(path); continue; }
			if (n_ents == cap) { cap *= 2; ents = realloc(ents, cap * sizeof *ents); }
			struct entry *e = &ents[n_ents++]; memset(e, 0, sizeof *e);
			e->name = strdup(de->d_name); e->path = path; e->size = st.st_size; e->mtime = st.st_mtime;
			char *ct = g_content_type_guess(e->name, NULL, 0, NULL); char *desc = g_content_type_get_description(ct);
			e->type = desc ? strdup(desc) : strdup("File"); e->icon = icon_for_type(ct); e->thumb = vt_thumb_can(ct); g_free(desc); g_free(ct);
		}
		closedir(d);
	}
	g_ptr_array_free(todo, TRUE); g_array_free(depth, TRUE);
}
static int drives_for_tree(char labels[][128], char paths[][PATH_MAX], int max) {
	scan_drives(); int n = 0;
	for (int i = 0; i < n_drives && n < max; i++) { snprintf(labels[n], 128, "%s", drives[i].name); snprintf(paths[n], PATH_MAX, "%s", drives[i].mount); n++; }
	return n;
}
static bool tree_is_drive(const char *path) { for (int i = 0; i < n_drives; i++) if (!strcmp(drives[i].mount, path)) return true; return false; }
static int cc_sort = 0; static bool cc_asc = true; static double cc_w[4] = { 81, 80, 81, 85 };
static int cc_drag = -1; static double cc_drag_x, cc_drag_w0;
static int cmp_drives(const void *pa, const void *pb) {
	const struct drive *a = pa, *b = pb;
	if (a->gkey != b->gkey) return a->gkey - b->gkey;
	int r = 0;
	switch (cc_sort) {
	case 0: r = strcasecmp(a->name, b->name); break;
	case 1: r = strcasecmp(a->type, b->type); break;
	case 2: r = a->total < b->total ? -1 : a->total > b->total; break;
	default: r = a->avail < b->avail ? -1 : a->avail > b->avail; break;
	}
	return cc_asc ? r : -r;
}
static void sort_drives(void) {
	char keep[PATH_MAX] = ""; if (drive_sel >= 0) snprintf(keep, sizeof keep, "%s", drives[drive_sel].mount);
	static const char *szname[6] = { "Tiny (0 - 10 KB)", "Small (10 - 100 KB)", "Medium (100 KB - 1 MB)", "Large (1 - 16 MB)", "Huge (16 - 128 MB)", "Gigantic (> 128 MB)" };
	for (int i = 0; i < n_drives; i++) {                                         /* the group each drive falls into */
		struct drive *d = &drives[i];
		switch (cgroup_mode) {
		case 0: d->gkey = 0; d->gtitle[0] = 0; break;
		case 1: d->gkey = d->tgroup == 3 ? 2 : d->tgroup == 2 ? 3 : d->tgroup; snprintf(d->gtitle, sizeof d->gtitle, "%s", group_names[d->tgroup]); break;
		case 2: { double t = d->total; int b = t < 10240 ? 0 : t < 102400 ? 1 : t < 1048576 ? 2 : t < 16777216 ? 3 : t < 134217728 ? 4 : 5; d->gkey = 5 - b; snprintf(d->gtitle, sizeof d->gtitle, "%s", szname[b]); break; }
		default:
			if (!strcmp(d->type, "CD Drive") && strncmp(d->mount, "burn:", 5)) { d->gkey = -1; snprintf(d->gtitle, sizeof d->gtitle, "Unspecified"); }
			else { int pct = d->total > 0 ? (int)(d->avail / d->total * 10 + 0.5) * 10 : 0; d->gkey = 100 - pct; snprintf(d->gtitle, sizeof d->gtitle, "%d%% free", pct); }
		}
	}
	qsort(drives, n_drives, sizeof *drives, cmp_drives);
	n_groups = 0;
	for (int i = 0; i < n_drives; i++) {
		if (i == 0 || drives[i].gkey != drives[i - 1].gkey) { snprintf(gtitles[n_groups < 40 ? n_groups : 39], 48, "%s", drives[i].gtitle); n_groups++; }
		drives[i].group = n_groups - 1;
	}
	drive_sel = -1; for (int i = 0; i < n_drives; i++) if (!strcmp(drives[i].mount, keep)) drive_sel = i;
}
static bool in_trash(void);

/* ---------- archives and disc images, shown as folders ----------
 * cwd is "<archive file>/<folder inside>"; the listing comes from 7-Zip, nothing is mounted or extracted until it is needed. */
static struct arc *arc_cur;
static char arc_file[PATH_MAX], arc_sub[PATH_MAX];                    /* the archive, and the folder inside it ("" = its top) */
static char pw_file[PATH_MAX], pw_text[128];                           /* the password typed for the last archive that needed one */
static struct { char file[PATH_MAX], sub[PATH_MAX]; bool push, on; } pw_nav;
enum { X_OPEN, X_ALL, X_COPY };
struct xreq { char file[PATH_MAX], dest[PATH_MAX], open[PATH_MAX]; GPtrArray *mem; int action; bool show; };   /* an extraction somebody asked for */
struct xjob { struct xreq req; struct arc *a; bool own, shown; volatile bool cancelled, finished; volatile int pct; int rc; char err[400]; pthread_t th; long started; };
static struct xjob *xj;                                                /* the running extraction (one at a time) */
static struct xreq *pw_req;                                            /* an extraction waiting for a password or a destination */
static char pw_ask_file[PATH_MAX];
static pid_t brw_pid; static int brw_fd = -1;                          /* the folder chooser started by the Browse button */
static bool in_arc(void) { return arc_cur != NULL; }
static void ask_password(const char *file, bool retry);
static void show_error(const char *title, const char *msg);
static void xj_release_arc(struct arc *a);
static const char *arc_pw(const char *file) { return pw_file[0] && !strcmp(pw_file, file) ? pw_text : ""; }
static void arc_drop(void) { if (arc_cur) { xj_release_arc(arc_cur); arc_cur = NULL; } arc_file[0] = arc_sub[0] = 0; }
static void arc_readonly(void) { show_error("Wayhorn Explorer", "This folder is read-only. Copy the files out of it (Copy, then Paste in another folder) or use Extract All to change them."); }
static bool arc_browse_on_open(const char *name) {                    /* a double click opens these as folders; .jar, .deb and .rpm keep their own programs */
	static const char *const no[] = { "jar", "war", "ear", "deb", "rpm", NULL };
	if (!arcfs_is_archive(name)) return false;
	const char *x = strrchr(name, '.'); x = x ? x + 1 : "";
	for (int i = 0; no[i]; i++) if (!strcasecmp(x, no[i])) return false;
	return true;
}
/* "/a/b/c.zip/d/e" -> file "/a/b/c.zip", sub "d/e" */
static bool arc_split(const char *path, char *file, char *sub) {
	if (path[0] != '/') return false;
	char buf[PATH_MAX]; snprintf(buf, sizeof buf, "%s", path);
	for (char *p = buf + 1;; p++) {
		if (*p != '/' && *p) continue;
		char save = *p; *p = 0;
		struct stat st;
		if (stat(buf, &st) != 0) return false;
		if (S_ISREG(st.st_mode)) {
			const char *bn = strrchr(buf, '/'); bn = bn ? bn + 1 : buf;
			if (!arcfs_is_archive(bn) || !realpath(buf, file)) return false;
			if (save) { snprintf(sub, PATH_MAX, "%s", p + 1); size_t n = strlen(sub); while (n && sub[n - 1] == '/') sub[--n] = 0; } else sub[0] = 0;
			return true;
		}
		if (!save) return false;
		*p = save;
	}
}
static void arc_cache_dir(const char *file, char *out, size_t n) {
	struct stat st; if (stat(file, &st) != 0) memset(&st, 0, sizeof st);
	char *key = g_strdup_printf("%s|%ld|%lld", file, (long)st.st_mtime, (long long)st.st_size), *h = g_compute_checksum_for_string(G_CHECKSUM_SHA1, key, -1);
	snprintf(out, n, "%s/wayhorn/arc/%.16s", g_get_user_cache_dir(), h);
	g_free(key); g_free(h);
}
static void arc_default_dest(const char *file, char *out, size_t n) {   /* next to the archive, in a folder named like it */
	char base[PATH_MAX]; snprintf(base, sizeof base, "%s", file);
	size_t len = strlen(base);
	static const char *const two[] = { ".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst", ".tar.lz4", ".tar.lzma", ".tar.z", NULL };
	bool cut = false;
	for (int i = 0; two[i] && !cut; i++) { size_t k = strlen(two[i]); if (len > k && !strcasecmp(base + len - k, two[i])) { base[len - k] = 0; cut = true; } }
	if (!cut) { char *dot = strrchr(base, '.'), *sl = strrchr(base, '/'); if (dot && sl && dot > sl + 1) *dot = 0; }
	snprintf(out, n, "%s", base);
	for (int k = 2; access(out, F_OK) == 0 && k < 100; k++) snprintf(out, n, "%s (%d)", base, k);
}
static void arc_open_dialog_error(struct arc *a) { show_error("Wayhorn Explorer", a->err[0] ? a->err : "This file could not be opened."); }

static int n_selected(void);
static void load_arc_dir(GPtrArray *keep, double sy, bool keep_scroll) {
	if (in_fd >= 0 && in_wd >= 0) { inotify_rm_watch(in_fd, in_wd); in_wd = -1; }
	size_t pl = arc_sub[0] ? strlen(arc_sub) + 1 : 0;
	GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	int cap = 64; ents = calloc(cap, sizeof *ents);
	for (int i = 0; i < arc_cur->n; i++) {
		const struct arc_ent *a = &arc_cur->e[i];
		if (pl && (strncmp(a->path, arc_sub, pl - 1) || a->path[pl - 1] != '/')) continue;
		const char *rest = a->path + pl;
		if (!*rest) continue;
		const char *sl = strchr(rest, '/');
		char *name = sl ? g_strndup(rest, sl - rest) : g_strdup(rest);
		bool dir = sl || a->dir;
		if (name[0] == '.' && !show_hidden) { g_free(name); continue; }
		if (g_hash_table_contains(seen, name)) {
			if (dir && !sl) for (int k = 0; k < n_ents; k++) if (!strcmp(ents[k].name, name)) { ents[k].dir = true; ents[k].mtime = a->mtime; }
			g_free(name); continue;
		}
		g_hash_table_add(seen, g_strdup(name));
		if (n_ents == cap) { cap *= 2; ents = realloc(ents, cap * sizeof *ents); }
		struct entry *e = &ents[n_ents++];
		memset(e, 0, sizeof *e);
		e->name = strdup(name); e->path = g_build_filename(cwd, name, NULL);
		e->dir = dir; e->size = dir ? 0 : a->size; e->mtime = a->mtime;
		if (dir) { e->type = strdup("File Folder"); e->icon = "folder"; }
		else {
			gboolean unc = FALSE;
			char *ct = g_content_type_guess(name, NULL, 0, &unc), *desc = g_content_type_get_description(ct);
			e->type = desc ? strdup(desc) : strdup("File"); e->icon = icon_for_type(ct);
			g_free(desc); g_free(ct);
		}
		g_free(name);
	}
	g_hash_table_destroy(seen);
	for (int i = 0; i < n_ents; i++) for (guint k = 0; k < keep->len; k++) if (!strcmp(g_ptr_array_index(keep, k), ents[i].name)) ents[i].sel = true;
	g_ptr_array_free(keep, TRUE);
	sort_entries();
	scroll_y = keep_scroll ? sy : 0;
	rebuild_vis();
}

static bool arc_nav(const char *file, const char *sub, bool push);

/* ---- the Printers folder: what CUPS says about each printer (lpstat, lpoptions) ---- */
struct prninfo { char name[96], comment[128], location[128], model[128]; int jobs; bool dflt, paused; };
static struct prninfo prn[32]; static int n_prn;
static struct prninfo *prn_of(const char *raw) { for (int i = 0; i < n_prn; i++) if (!strcmp(prn[i].name, raw)) return &prn[i]; return NULL; }
static void prn_load(void) {
	n_prn = 0; char l[400], dflt[96] = "";
	FILE *f = popen("lpstat -d 2>/dev/null", "r"); if (f) { if (fgets(l, sizeof l, f)) { char *c = strrchr(l, ':'); if (c) sscanf(c + 1, "%95s", dflt); } pclose(f); }
	f = popen("lpstat -l -p 2>/dev/null", "r");                       /* "printer NAME is idle..." then "\tDescription: ...", "\tLocation: ..." */
	struct prninfo *cur = NULL;
	while (f && fgets(l, sizeof l, f)) {
		l[strcspn(l, "\n")] = 0; char n[96];
		if (sscanf(l, "printer %95s", n) == 1 && n_prn < 32) { cur = &prn[n_prn++]; memset(cur, 0, sizeof *cur); snprintf(cur->name, sizeof cur->name, "%s", n); cur->dflt = !strcmp(n, dflt); cur->paused = strstr(l, "disabled") != NULL; continue; }
		if (!cur) continue;
		char *v;
		if ((v = strstr(l, "Description: "))) snprintf(cur->comment, sizeof cur->comment, "%s", v + 13);
		else if ((v = strstr(l, "Location: "))) snprintf(cur->location, sizeof cur->location, "%s", v + 10);
	}
	if (f) pclose(f);
	f = popen("lpstat -o 2>/dev/null", "r");                          /* "NAME-123 user size date": one line per document */
	while (f && fgets(l, sizeof l, f)) { char j[128]; if (sscanf(l, "%127s", j) != 1) continue; char *d = strrchr(j, '-'); if (!d) continue; *d = 0; struct prninfo *q = prn_of(j); if (q) q->jobs++; }
	if (f) pclose(f);
	for (int i = 0; i < n_prn; i++) {                                 /* the model: lpoptions' printer-make-and-model */
		char c[200]; snprintf(c, sizeof c, "lpoptions -p '%s' 2>/dev/null", prn[i].name);
		f = popen(c, "r"); if (!f) continue;
		if (fgets(l, sizeof l, f)) { char *m = strstr(l, "printer-make-and-model="); if (m) { m += 23; char q = *m == '\'' ? '\'' : 0; if (q) m++; char *e = q ? strchr(m, q) : strchr(m, ' '); if (e) *e = 0; char *dr = strstr(m, ", "); if (dr) *dr = 0; size_t ml = strlen(m); while (ml && m[ml - 1] == ' ') m[--ml] = 0; snprintf(prn[i].model, sizeof prn[i].model, "%s", m); }   /* "HP ... Series, hpcups": the driver's name goes */ }
		pclose(f);
	}
}
static struct prninfo *prn_sel(void);
static void load_dir(bool keep_scroll) {
	{ static bool trash_cols; if (in_trash() && !trash_cols) { trash_cols = true; col_w[1] = 200; col_w[2] = 130; col_w[3] = 70; } }
	if (sort_col == 4 && !bn_view_dev()) { sort_col = 0; sort_asc = 1; }   /* Location sorts only a disc's waiting files */
	{ static bool burn_cols; if (bn_view_dev() && !burn_cols) { burn_cols = true; col_w[1] = 81; col_w[2] = 79; col_w[3] = 105; col_w[4] = 120; } }   /* the VM's widths */   /* the Recycle Bin needs wider Original Location / Date Deleted columns */
	double sy = scroll_y;
	GPtrArray *keep = g_ptr_array_new();
	for (int i = 0; i < n_ents; i++) if (ents[i].sel) g_ptr_array_add(keep, g_strdup(ents[i].name));
	free_entries();
	status_msg[0] = 0;
	g_virtual = computer || recent || printers;
	if (printers) {
		free_entries(); ents = calloc(8, sizeof *ents); int cap = 8; char l[300]; FILE *f = popen("lpstat -p 2>/dev/null", "r");
		while (f && fgets(l, sizeof l, f)) { char n[96]; if (sscanf(l, "printer %95s", n) != 1) continue; if (n_ents == cap) { cap *= 2; ents = realloc(ents, cap * sizeof *ents); } struct entry *e = &ents[n_ents++]; memset(e, 0, sizeof *e); for (char *c = n; *c; c++) if (*c == '_') *c = ' '; e->name = strdup(n); e->path = strdup(n); e->icon = "printer"; e->type = strdup(strstr(l, "idle") ? "Ready" : strstr(l, "disabled") ? "Paused" : "Printing"); e->orig = strdup(l + 8); { char *sp = strchr(e->orig, ' '); if (sp) *sp = 0; } }
		if (f) pclose(f);
		prn_load(); g_ptr_array_free(keep, TRUE); sort_entries(); rebuild_vis(); return;
	}
	if (computer) { scan_drives(); sort_drives(); n_ents = 0; ents = calloc(1, sizeof *ents); g_ptr_array_free(keep, TRUE); sort_entries(); rebuild_vis(); return; }
	if (recent) {
		scan_recent(); g_ptr_array_free(keep, TRUE);
		sort_col = 1; sort_asc = false; sort_entries(); scroll_y = 0; rebuild_vis(); return;
	}
	if (arc_cur) { load_arc_dir(keep, sy, keep_scroll); return; }
	DIR *d = opendir(cwd);
	if (!d) { snprintf(status_msg, sizeof status_msg, "%s", strerror(errno)); g_ptr_array_free(keep, TRUE); return; }
	int cap = 64;
	ents = calloc(cap, sizeof *ents);
	struct dirent *de;
	while ((de = readdir(d))) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
		if (de->d_name[0] == '.' && !show_hidden) continue;
		if (n_ents == cap) { cap *= 2; ents = realloc(ents, cap * sizeof *ents); }
		struct entry *e = &ents[n_ents++];
		memset(e, 0, sizeof *e);
		e->name = strdup(de->d_name);
		e->path = g_build_filename(cwd, de->d_name, NULL);
		struct stat st;
		if (stat(e->path, &st) != 0 && lstat(e->path, &st) != 0) memset(&st, 0, sizeof st);
		e->dir = S_ISDIR(st.st_mode);
		e->size = st.st_size; e->mtime = st.st_mtime;
		if (e->dir) { e->type = strdup("File Folder"); e->icon = "folder"; }
		else {
			gboolean unc = FALSE;
			char *ct = g_content_type_guess(e->name, NULL, 0, &unc);
			char *desc = g_content_type_get_description(ct);
			e->type = desc ? strdup(desc) : strdup("File");
			e->icon = icon_for_type(ct); e->thumb = vt_thumb_can(ct);
			if (arcfs_is_archive(e->name)) { if (arcfs_is_disc_image(e->name)) { free(e->type); e->type = strdup(arcfs_type_label(e->name)); e->icon = "archive"; } else if (!strcmp(e->icon, "file")) e->icon = "archive"; }
			g_free(desc); g_free(ct);
		}
		if (in_trash()) {                                              /* where it came from and when it was deleted: the .trashinfo record */
			char *ip = g_strdup_printf("%s/Trash/info/%s.trashinfo", g_get_user_data_dir(), e->name), *txt = NULL;
			if (g_file_get_contents(ip, &txt, NULL, NULL)) {
				char *pl = strstr(txt, "Path="); if (pl) { pl += 5; char *nl = strchr(pl, '\n'); if (nl) *nl = 0; char *o = g_uri_unescape_string(pl, NULL); if (o) { char *dir = g_path_get_dirname(o); e->orig = strdup(dir); g_free(dir); g_free(o); } }
				g_free(txt); txt = NULL; g_file_get_contents(ip, &txt, NULL, NULL);
				char *dl = txt ? strstr(txt, "DeletionDate=") : NULL; if (dl) { struct tm tm; memset(&tm, 0, sizeof tm); if (strptime(dl + 13, "%Y-%m-%dT%H:%M:%S", &tm)) { tm.tm_isdst = -1; e->deleted = mktime(&tm); } }
				g_free(txt);
			}
			g_free(ip);
		}
		for (guint k = 0; k < keep->len; k++) if (!strcmp(g_ptr_array_index(keep, k), e->name)) e->sel = true;
	}
	closedir(d);
	g_ptr_array_free(keep, TRUE);
	sort_entries();
	scroll_y = keep_scroll ? sy : 0;
	rebuild_vis();
	/* watch the folder so changes show up by themselves */
	if (in_fd < 0) in_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (in_fd >= 0) {
		if (in_wd >= 0) inotify_rm_watch(in_fd, in_wd);
		in_wd = inotify_add_watch(in_fd, cwd, IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_MODIFY | IN_ATTRIB | IN_DELETE_SELF);
	}
}

