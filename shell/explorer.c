/* wayhorn-explorer: the Windows Vista Explorer file manager, laid out from the real one (measured on the VM).
 * Step 1: browsing. A glass address row (back / forward, breadcrumbs you can type over, search that filters the folder),
 * the teal command bar, the Favorite Links / Folders pane, a Details list with sortable, resizable columns, and the details
 * pane at the bottom. Folders load with plain POSIX calls, file types come from GIO, a watch on the folder keeps it current.
 * Not here yet: file operations, other views, context menus, thumbnails, drag and drop. */
#define _GNU_SOURCE
#include <cairo.h>
#include <dirent.h>
#include <ctype.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/statvfs.h>
#include <fnmatch.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <gio/gdesktopappinfo.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <glib/gstdio.h>
#include <sys/eventfd.h>
#include <pwd.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "arcfs.h"
#include <sys/wait.h>
#include "logon.h"
#include "thumbs.h"
#include "newitems.h"
#include "xdg-shell-client-protocol.h"

#define TOP_H   32          /* the glass row: back / forward, address, search */
#define CB_H    31          /* the command bar */
static bool nav_pane = true, det_pane = true, prev_pane;        /* Organize > Layout */
#define PREV_W  260                 /* the Preview pane */
#define LIST_R  (G.w - (prev_pane ? PREV_W : 0))        /* the right edge of the file list */
#define NAV_W   (nav_pane ? 168 : 0)         /* the Favorite Links pane */
#define HDR_H   23          /* column headers */
/* chooser mode: this window is an Open / Save dialog for other programs (the file chooser portal starts it) */
static int chooser;                                    /* 0 = a normal window, 1 = open, 2 = save, 3 = pick a folder */
static bool ch_multi, ch_accepted; static char ch_name[256], ch_filter_label[80]; static char **ch_pats;
static char ch_title[120];
#define CH_BAR  70
#define DET_H   (chooser ? CH_BAR : (det_pane ? 70 : 0))          /* the details pane, or the chooser's bottom bar */
#define ROW_H   21
#define SB_W    17
#define PANE_ROW 22
#define FOLDERS_H 26        /* the "Folders" bar: 4 px groove, 21 px bar, 1 px line */
#define TREE_ROW 19         /* a row of the Folders tree */
#define TREE_IND 10         /* indent per tree level (measured in the VM) */

static struct {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct xdg_wm_base *wm;
	struct wl_surface *surface;
	struct xdg_surface *xsurf;
	struct xdg_toplevel *top;
	bool configured, running;
	int w, h;
} G = { .w = 800, .h = 560 };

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
static bool games_mode, system_mode, welcome_mode, cp_mode, dt_mode, power_mode, pf_mode, list_mode; static int list_kind;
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

/* ---------- navigation ---------- */

static void set_title(void) {
	if (!G.top) return;
	const char *b = strrchr(cwd, '/');
	if (games_mode) { xdg_toplevel_set_title(G.top, mm_mode ? "Memento" : "Games"); return; }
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
static bool can_back(void) { return ua_can_back() || pw_can_back() || (dfp_mode && dfp_sp > 0) || hpos > 0; }
static bool can_fwd(void) { return hpos < hn - 1; }
static void go_back(void) { if (ua_go_back() || pw_go_back() || (dfp_mode && dfp_back())) return; if (hpos > 0) { hpos--; nav_to(hist[hpos], false); } }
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
static void open_default(const char *path) {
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

/* ---------- drawing ---------- */

static double px = -1, py = -1;
static bool mouse_down;
static int hover_row = -1, hover_fav = -1, hover_hdr = -1, hover_tree = -1;
static enum { F_LIST, F_ADDR, F_SEARCH, F_NAME } focus = F_LIST;
static char addr[PATH_MAX];
static bool addr_sel;                                  /* the address text is selected: the next key replaces it all */
struct crumb { char label[64]; char path[PATH_MAX]; struct rect r; };
static struct crumb crumbs[64]; static int n_crumbs;
static struct rect crumb_arrow[64];              /* the arrow before each crumb: a menu of the folders / pages below the crumb before it */
static struct rect r_back, r_fwd, r_addr, r_refresh, r_search, r_org, r_views, r_help, r_recent, r_addr_drop;

static bool inr(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
static void rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

static cairo_surface_t *icon(const char *name, int size) {
	static struct { char key[48]; cairo_surface_t *s; } cache[160];
	static int n;
	char key[48]; snprintf(key, sizeof key, "%s_%d", name, size);
	for (int i = 0; i < n; i++) if (!strcmp(cache[i].key, key)) return cache[i].s;
	char p[700]; snprintf(p, sizeof p, "%s/explorer/%s.png", ui_assets_dir(), key);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (n < 160) { snprintf(cache[n].key, sizeof cache[n].key, "%s", key); cache[n++].s = s; }
	return s;
}
/* the picture a folder gets: Documents, Pictures, Music... have their own, like Vista's special folders */
static const char *folder_icon_for(const char *path) {
	static const GUserDirectory ds[] = { G_USER_DIRECTORY_DOCUMENTS, G_USER_DIRECTORY_PICTURES, G_USER_DIRECTORY_MUSIC, G_USER_DIRECTORY_VIDEOS, G_USER_DIRECTORY_DESKTOP, G_USER_DIRECTORY_DOWNLOAD, G_USER_DIRECTORY_PUBLIC_SHARE };
	static const char *ic[] = { "documents", "pictures", "music", "videos", "desktop", "downloads", "public" };
	for (size_t i = 0; i < sizeof ds / sizeof *ds; i++) { const char *d = g_get_user_special_dir(ds[i]); if (d && !strcmp(d, path) && strcmp(d, g_get_home_dir())) return ic[i]; }
	if (!strcmp(path, g_get_home_dir())) return "home";
	{ const char *bi = bn_view_icon(); if (bi && !strcmp(path, cwd)) return bi; }
	return "folder";
}
/* colours that change with the colour scheme: the white text of the blue-green task pane, Vista's link and heading blues;
   the classic schemes (the VM) make the pane white, the links navy and the headings black */
#define NAVH (ui_classic() ? 0.0 : 1.0), (ui_classic() ? 0.0 : 1.0), (ui_classic() ? 0.0 : 1.0)
#define NAVL (ui_classic() ? 0.0 : 1.0), (ui_classic() ? 0.0 : 1.0), (ui_classic() ? 0.5 : 1.0)
#define LNK1 (ui_classic() ? 0.0 : 0.0), (ui_classic() ? 0.0 : 102 / 255.0), (ui_classic() ? 0.5 : 204 / 255.0)
#define LNK2 (ui_classic() ? 0.0 : 0.0), (ui_classic() ? 0.0 : 51 / 255.0), (ui_classic() ? 0.5 : 153 / 255.0)
#define HDG (ui_classic() ? 0.0 : 0.0), (ui_classic() ? 0.0 : 0.2), (ui_classic() ? 0.0 : 0.6)
static void draw_icon(cairo_t *cr, const char *name, int size, double x, double y) {
	cairo_surface_t *s = icon(name, size);
	if (s) { cairo_set_source_surface(cr, s, x, y); cairo_paint(cr); }
}

/* the drive (other than /) a folder is on, or -1; a folder of a drive mounted since the last scan rescans */
static int drive_of(const char *path) {
	for (int pass = 0; pass < 2; pass++) {
		int dr = -1; size_t dl = 0;
		for (int i = 0; i < n_drives; i++) { size_t l = strlen(drives[i].mount); if (drives[i].mount[0] == '/' && l > 1 && l > dl && !strncmp(path, drives[i].mount, l) && (path[l] == 0 || path[l] == '/')) { dr = i; dl = l; } }
		if (dr >= 0 || pass || !(g_str_has_prefix(path, "/run/media/") || g_str_has_prefix(path, "/media/") || !n_drives)) return dr;
		scan_drives();
	}
	return -1;
}
static void build_crumbs(void) {
	n_crumbs = 0;
	if (list_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); { static const char *cn2[9] = { "Printers", "User Accounts", "Device Manager", "Bluetooth Devices", "Windows Update", "Windows Firewall", "Keyboard", "Regional and Language Options", "Game Controllers" }; snprintf(crumbs[1].label, sizeof crumbs[1].label, "%s", cn2[list_kind]); } crumbs[0].path[0] = crumbs[1].path[0] = 0; n_crumbs = 2;
		if (list_kind == 1 && ua_page_now() != 0) { snprintf(crumbs[2].label, sizeof crumbs[2].label, "%s", ua_crumb_now()); crumbs[2].path[0] = 0; n_crumbs = 3; }   /* User Accounts > Change Your Password */
		return; }
	if (pf_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); snprintf(crumbs[1].label, sizeof crumbs[1].label, "Programs and Features"); crumbs[0].path[0] = crumbs[1].path[0] = 0; n_crumbs = 2; return; }
	if (dfp_mode) { static const char *c[4] = { "Control Panel", "Programs", "Default Programs", "" }; for (int i = 0; i < 3; i++) { snprintf(crumbs[i].label, sizeof crumbs[i].label, "%s", c[i]); crumbs[i].path[0] = 0; } n_crumbs = 3;
		if (dfp_page != DFP_MAIN) { snprintf(crumbs[3].label, sizeof crumbs[3].label, "%s", dfp_crumb()); crumbs[3].path[0] = 0; n_crumbs = 4; } return; }
	if (ap_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); snprintf(crumbs[1].label, sizeof crumbs[1].label, "Hardware and Sound"); snprintf(crumbs[2].label, sizeof crumbs[2].label, "AutoPlay"); crumbs[0].path[0] = crumbs[1].path[0] = crumbs[2].path[0] = 0; n_crumbs = 3; return; }
	if (power_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); snprintf(crumbs[1].label, sizeof crumbs[1].label, "Power Options"); crumbs[0].path[0] = crumbs[1].path[0] = 0; n_crumbs = 2;
		if (pw_page_now() != 0) { snprintf(crumbs[2].label, sizeof crumbs[2].label, "%s", pw_crumb_now()); crumbs[2].path[0] = 0; n_crumbs = 3; }   /* Power Options > Edit Plan Settings */
		return; }
	if (cp_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); crumbs[0].path[0] = 0; n_crumbs = 1; return; }
	if (games_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "%s", mm_mode ? "Memento" : "Games"); crumbs[0].path[0] = 0; n_crumbs = 1;
		if (mm_mode && mm_connected()) { snprintf(crumbs[1].label, sizeof crumbs[1].label, "%s", mm_disk_name()); crumbs[1].path[0] = 0; n_crumbs = 2;
			for (int lv = 0; lv < 2 && mm_place_crumb(lv); lv++) { snprintf(crumbs[n_crumbs].label, sizeof crumbs[0].label, "%s", mm_place_crumb(lv)); crumbs[n_crumbs].path[0] = 0; n_crumbs++; } }
		return; }
	if (welcome_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Welcome Center"); crumbs[0].path[0] = 0; n_crumbs = 1; return; }
	if (system_mode) { static const char *c3[3] = { "Control Panel", "System and Maintenance", "System" }; for (int i = 0; i < 3; i++) { snprintf(crumbs[i].label, sizeof crumbs[i].label, "%s", c3[i]); crumbs[i].path[0] = 0; } n_crumbs = 3; return; }
	if (printers) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); snprintf(crumbs[1].label, sizeof crumbs[1].label, "Hardware and Sound"); snprintf(crumbs[2].label, sizeof crumbs[2].label, "Printers"); crumbs[0].path[0] = crumbs[1].path[0] = 0; snprintf(crumbs[2].path, sizeof crumbs[2].path, "printers:"); n_crumbs = 3; return; }
	if (bn_view_name()) {                                                /* a disc's waiting files: Computer > DVD RW Drive (sr0) [> folder...] */
		snprintf(crumbs[0].label, sizeof crumbs[0].label, "Computer"); snprintf(crumbs[0].path, sizeof crumbs[0].path, "computer:");
		snprintf(crumbs[1].label, sizeof crumbs[1].label, "%s", bn_view_name()); snprintf(crumbs[1].path, sizeof crumbs[1].path, "burn:%s", bn_view_dev()); n_crumbs = 2;
		char root[PATH_MAX]; snprintf(root, sizeof root, "%s/wayhorn/burn/%s", g_get_user_data_dir(), bn_view_dev());
		const char *rest = cwd + strlen(root); char acc[PATH_MAX]; snprintf(acc, sizeof acc, "%s", root);
		while (*rest == '/' && n_crumbs < 15) { rest++; size_t k = strcspn(rest, "/"); if (!k) break; snprintf(crumbs[n_crumbs].label, sizeof crumbs[n_crumbs].label, "%.*s", (int)k, rest);
			size_t al = strlen(acc); snprintf(acc + al, sizeof acc - al, "/%.*s", (int)k, rest); snprintf(crumbs[n_crumbs].path, sizeof crumbs[n_crumbs].path, "%s", acc); n_crumbs++; rest += k; }
		return;
	}
	if (in_trash()) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Recycle Bin"); snprintf(crumbs[0].path, sizeof crumbs[0].path, "%s", cwd); n_crumbs = 1; return; }
	if (computer) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Computer"); snprintf(crumbs[0].path, sizeof crumbs[0].path, "computer:"); n_crumbs = 1; return; }
	if (recent) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Recently Changed"); snprintf(crumbs[0].path, sizeof crumbs[0].path, "recent:"); n_crumbs = 1; return; }
	const char *home = g_get_home_dir();
	size_t hl = strlen(home);
	const char *rest;
	int dr = drive_of(cwd); size_t dl = dr >= 0 ? strlen(drives[dr].mount) : 0;   /* a drive other than / holds it: Computer > Removable Disk (sda1) > ... */
	if (dr >= 0 && !(dl < hl && !strncmp(cwd, home, hl) && (cwd[hl] == 0 || cwd[hl] == '/'))) {
		snprintf(crumbs[0].label, sizeof crumbs[0].label, "Computer"); snprintf(crumbs[0].path, sizeof crumbs[0].path, "computer:");
		snprintf(crumbs[1].label, sizeof crumbs[1].label, "%s", drives[dr].name); snprintf(crumbs[1].path, sizeof crumbs[1].path, "%s", drives[dr].mount);
		n_crumbs = 2; char acc[PATH_MAX]; snprintf(acc, sizeof acc, "%s", drives[dr].mount); rest = cwd + dl;
		while (*rest == '/' && n_crumbs < 64) {
			rest++; size_t l = strcspn(rest, "/"); if (!l) break;
			snprintf(crumbs[n_crumbs].label, sizeof crumbs[n_crumbs].label, "%.*s", (int)l, rest);
			size_t al = strlen(acc); snprintf(acc + al, sizeof acc - al, "/%.*s", (int)l, rest);
			snprintf(crumbs[n_crumbs].path, sizeof crumbs[n_crumbs].path, "%s", acc); n_crumbs++; rest += l;
		}
		return;
	}
	if (!strncmp(cwd, home, hl) && (cwd[hl] == 0 || cwd[hl] == '/')) {
		snprintf(crumbs[0].label, sizeof crumbs[0].label, "%s", user_title()); snprintf(crumbs[0].path, sizeof crumbs[0].path, "%s", home);
		rest = cwd + hl;
	} else {
		snprintf(crumbs[0].label, sizeof crumbs[0].label, "Computer"); snprintf(crumbs[0].path, sizeof crumbs[0].path, "/");
		rest = cwd;
	}
	n_crumbs = 1;
	char acc[PATH_MAX]; snprintf(acc, sizeof acc, "%s", crumbs[0].path);
	if (!strcmp(acc, "/")) acc[0] = 0;
	while (*rest == '/' && n_crumbs < 64) {
		rest++;
		const char *e = strchr(rest, '/');
		size_t l = e ? (size_t)(e - rest) : strlen(rest);
		if (!l) break;
		snprintf(crumbs[n_crumbs].label, sizeof crumbs[n_crumbs].label, "%.*s", (int)l, rest);
		size_t al = strlen(acc);
		snprintf(acc + al, sizeof acc - al, "/%.*s", (int)l, rest);
		snprintf(crumbs[n_crumbs].path, sizeof crumbs[n_crumbs].path, "%s", acc);
		n_crumbs++;
		rest += l;
	}
}

/* The text field being edited (File name, address, search, a dialog's box): one at a time, as there is one keyboard focus.
 * A caret and a selection (anchor..caret), as a Windows edit box: arrows, Shift to select, Home/End, Ctrl+A/C/X/V,
 * typing replaces the selection, a click places the caret. A field that is not this one shows its text and a caret at the end. */
static struct { const char *buf; size_t caret, anchor; double scroll; struct rect box; } TF;
static void tf_sync(const char *buf) {
	size_t n = strlen(buf);
	if (TF.buf != buf) { TF.buf = buf; TF.caret = TF.anchor = n; TF.scroll = 0; }
	if (TF.caret > n) TF.caret = n;
	if (TF.anchor > n) TF.anchor = n;
}
static void tf_set(const char *buf, size_t anchor, size_t caret) { TF.buf = buf; TF.anchor = anchor; TF.caret = caret; TF.scroll = 0; tf_sync(buf); }
static void tf_select_base(const char *buf) {                  /* Save: the name is selected, the extension is not (Vista) */
	const char *dot = strrchr(buf, '.');
	tf_set(buf, 0, dot && dot != buf ? (size_t)(dot - buf) : strlen(buf));
}
static int tf_width(const char *buf, size_t n) {
	char t[1024]; if (n >= sizeof t) n = sizeof t - 1;
	memcpy(t, buf, n); t[n] = 0;
	return n ? ui_text_width(ui_font, t) : 0;
}
static size_t tf_index_at(const char *buf, double x) {        /* the character boundary nearest to x (field coordinates) */
	size_t n = strlen(buf), best = 0; double bd = 1e9;
	for (size_t i = 0; i <= n; i++) {
		if (i < n && (buf[i] & 0xC0) == 0x80) continue;
		double d = fabs(tf_width(buf, i) - x);
		if (d < bd) { bd = d; best = i; }
	}
	return best;
}
static void edit_text(cairo_t *cr, struct rect box, const char *text, bool active, double alpha) {
	(void)alpha;
	if (!active) { ui_text(cr, ui_font, text, box.x + 6, box.y + 3, box.w - 12, 0, 0, 0, 0, 1, false); return; }
	tf_sync(text);
	TF.box = box;
	double inner = box.w - 12;
	int cx = tf_width(text, TF.caret);
	if (cx - TF.scroll > inner - 1) TF.scroll = cx - inner + 1;     /* keep the caret in view */
	if (cx - TF.scroll < 0) TF.scroll = cx;
	if (TF.scroll < 0) TF.scroll = 0;
	cairo_save(cr);
	cairo_rectangle(cr, box.x + 4, box.y + 1, box.w - 8, box.h - 2); cairo_clip(cr);
	double x0 = box.x + 6 - TF.scroll;
	size_t a = TF.anchor < TF.caret ? TF.anchor : TF.caret, b = TF.anchor < TF.caret ? TF.caret : TF.anchor;
	ui_text(cr, ui_font, text, x0, box.y + 3, 4000, 0, 0, 0, 0, 1, false);
	if (a != b) {                                                    /* the selection: white on the highlight colour */
		int xa = tf_width(text, a), xb = tf_width(text, b);
		cairo_set_source_rgb(cr, 0.20, 0.60, 1.0); cairo_rectangle(cr, x0 + xa, box.y + 3, xb - xa, 16); cairo_fill(cr);
		cairo_save(cr); cairo_rectangle(cr, x0 + xa, box.y + 3, xb - xa, 16); cairo_clip(cr);
		ui_text(cr, ui_font, text, x0, box.y + 3, 4000, 0, 1, 1, 1, 1, false);
		cairo_restore(cr);
	}
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, x0 + cx, box.y + 4, 1, 14); cairo_fill(cr);
	cairo_restore(cr);
}
static void tf_click(const char *buf, double x, bool shift) {   /* a click in the field being edited: place the caret */
	tf_sync(buf);
	if (TF.box.w <= 0) return;
	TF.caret = tf_index_at(buf, x - (TF.box.x + 6) + TF.scroll);
	if (!shift) TF.anchor = TF.caret;
}

static void draw_top(cairo_t *cr) {
	const int W = G.w;
	bool xc = ui_classic();
	if (xc) {                                                           /* classic: face, an etched line at the top and under the row */
		ui_set_face(cr); cairo_rectangle(cr, 0, 0, W, TOP_H); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, 0, 0, W, 1); cairo_rectangle(cr, 0, TOP_H - 2, W, 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, 1, W, 1); cairo_rectangle(cr, 0, TOP_H - 1, W, 1); cairo_fill(cr);
	} else {
	cairo_save(cr);                                                     /* the address row is glass: the frame shows through */
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_rectangle(cr, 0, 0, W, TOP_H); cairo_fill(cr);
	cairo_restore(cr);
	}
	for (int i = 0; i < 2; i++) { /* back / forward: the real Vista buttons, four stacked states */
		char ip[700]; snprintf(ip, sizeof ip, "%s/personalize/%s.png", ui_assets_dir(), i ? "nav_fwd" : "nav_back");
		cairo_surface_t *im = cairo_image_surface_create_from_png(ip);
		if (cairo_surface_status(im) == CAIRO_STATUS_SUCCESS) {
			int fh = cairo_image_surface_get_height(im) / 4, fw = cairo_image_surface_get_width(im);
			double bx = 2 + i * 27, by = 1;
			bool can = i ? can_fwd() : can_back(), hot = can && inr((struct rect){ bx, by, fw, fh }, px, py);
			int st = !can ? 3 : (hot && mouse_down) ? 2 : hot ? 1 : 0;
			(i ? &r_fwd : &r_back)[0] = (struct rect){ bx, by, fw, fh };
			cairo_save(cr); cairo_rectangle(cr, bx, by, fw, fh); cairo_clip(cr);
			if (xc) {                                                   /* classic: the same buttons in grey */
				cairo_push_group(cr); cairo_set_source_surface(cr, im, bx, by - st * fh); cairo_paint(cr); cairo_pattern_t *g = cairo_pop_group(cr);
				cairo_push_group(cr); cairo_set_source(cr, g); cairo_paint(cr);
				cairo_set_operator(cr, CAIRO_OPERATOR_HSL_SATURATION); cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_mask(cr, g);
				cairo_pop_group_to_source(cr); cairo_paint(cr); cairo_pattern_destroy(g);
			} else {
			cairo_set_source_surface(cr, im, bx, by - st * fh); cairo_paint(cr);
			}
			cairo_restore(cr);
		}
		cairo_surface_destroy(im);
	}
	cairo_set_source_rgba(cr, 0.1, 0.1, 0.1, 0.85);                    /* the history drop-down arrow */
	cairo_move_to(cr, 60, 14); cairo_line_to(cr, 66, 14); cairo_line_to(cr, 63, 18); cairo_close_path(cr); cairo_fill(cr);

	double bx = 72, bw = W - 72 - 274;
	r_addr = (struct rect){ bx, 4, bw, 22 };
	memset(crumb_arrow, 0, sizeof crumb_arrow);                         /* set again below, unless the address is being edited */
	if (xc) {                                                           /* classic: a thin sunken box, face (white while typing) */
		if (focus == F_ADDR) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, bx, 4, bw + 1, 22); cairo_fill(cr); }
		ui_classic_edge(cr, bx, 4, bw + 1, 22, 2, false);
	} else {
	rrect(cr, bx + 0.5, 4.5, bw, 21, 2);
	cairo_set_source_rgba(cr, 0.93, 0.97, 1, focus == F_ADDR ? 0.98 : 0.82); cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.15, 0.25, 0.38, 0.75); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	draw_icon(cr, games_mode ? "trophy" : cp_mode ? "cpi" : welcome_mode ? "welcomei" : system_mode ? "computer" : computer ? "computer" : recent ? "recent" : !strcmp(cwd, "/") ? "computer" : folder_icon_for(cwd), 16, bx + 6, 7);
	if (focus == F_ADDR) {
		if (addr_sel) { int tw = ui_text_width(ui_font, addr); cairo_set_source_rgba(cr, 0.20, 0.45, 0.80, 0.9); cairo_rectangle(cr, bx + 30, 7, fmin(tw + 2, bw - 52), 16); cairo_fill(cr); }
		if (addr_sel) ui_text(cr, ui_font, addr, bx + 30, 7, bw - 52, 0, 1, 1, 1, 1, false);
		else edit_text(cr, (struct rect){ bx + 24, 4, bw - 40, 22 }, addr, true, 1);
	}
	else {
		build_crumbs();
		double avail = bw - 24 - 22, total = 0;
		for (int i = 0; i < n_crumbs; i++) total += ui_text_width(ui_font, crumbs[i].label) + 22;
		int first = 0;
		while (first < n_crumbs - 1 && total > avail) { total -= ui_text_width(ui_font, crumbs[first].label) + 22; first++; }
		double tx = bx + 27;
		if (first) { ui_text(cr, ui_font, "\xc2\xab", tx, 8, 14, 0, 0, 0, 0, 1, false); tx += 16; }
		for (int i = 0; i < n_crumbs; i++) { crumbs[i].r = (struct rect){ 0, 0, 0, 0 }; crumb_arrow[i] = (struct rect){ 0, 0, 0, 0 }; }
		for (int i = first; i < n_crumbs; i++) {
			int tw = ui_text_width(ui_font, crumbs[i].label);
			crumb_arrow[i] = (struct rect){ tx - 2, 5, 12, 20 };                 /* Vista puts the arrow BEFORE a crumb: it lists what is inside the crumb to its left */
			if (inr(crumb_arrow[i], px, py)) { rrect(cr, tx - 1.5, 5.5, 11, 19, 2); cairo_set_source_rgba(cr, 1, 1, 1, 0.55); cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 0.4, 0.55, 0.75, 0.8); cairo_stroke(cr); }
			cairo_set_source_rgb(cr, 0.1, 0.1, 0.1);
			cairo_move_to(cr, tx + 2, 11); cairo_line_to(cr, tx + 6, 15); cairo_line_to(cr, tx + 2, 19); cairo_fill(cr);
			tx += 12;
			crumbs[i].r = (struct rect){ tx - 3, 5, tw + 8, 20 };
			if (inr(crumbs[i].r, px, py)) { rrect(cr, tx - 3.5, 5.5, tw + 8, 19, 2); cairo_set_source_rgba(cr, 1, 1, 1, 0.55); cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 0.4, 0.55, 0.75, 0.8); cairo_stroke(cr); }
			ui_text(cr, ui_font, crumbs[i].label, tx, 8, tw + 4, 0, 0, 0, 0, 1, false);
			tx += tw + 10;
		}
	}
	r_addr_drop = (struct rect){ bx + bw - 17, 5, 16, 20 };
	r_recent = (struct rect){ 56, 5, 14, 20 };
	cairo_set_source_rgb(cr, 0.1, 0.1, 0.1);                           /* the drop-down at the right end of the box */
	cairo_move_to(cr, bx + bw - 13, 13); cairo_line_to(cr, bx + bw - 7, 13); cairo_line_to(cr, bx + bw - 10, 17); cairo_close_path(cr); cairo_fill(cr);
	r_refresh = (struct rect){ bx + bw + 6, 4, 21, 22 };
	if (xc) { if (inr(r_refresh, px, py)) ui_classic_edge(cr, bx + bw + 6, 4, 21, 22, mouse_down ? 1 : 0, true); }
	else {
	rrect(cr, bx + bw + 6.5, 4.5, 20, 21, 2);
	cairo_set_source_rgba(cr, inr(r_refresh, px, py) ? 0.93 : 0.85, inr(r_refresh, px, py) ? 0.96 : 0.9, 0.98, 0.9); cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.25, 0.35, 0.5, 0.9); cairo_stroke(cr);
	}
	draw_icon(cr, "refresh_glyph", 0, bx + bw + 8, 7);                /* Vista's two blue arrows, cut from the real button */

	double sx = W - 239;
	r_search = (struct rect){ sx, 4, 237, 22 };
	if (xc) ui_classic_field(cr, sx, 4, 238, 22, true);                 /* classic: the white sunken field */
	else {
	rrect(cr, sx + 0.5, 4.5, 237, 21, 2);
	cairo_set_source_rgba(cr, 0.93, 0.97, 1, focus == F_SEARCH ? 0.98 : 0.78); cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.15, 0.25, 0.38, 0.75); cairo_stroke(cr);
	}
	if (search[0] || focus == F_SEARCH) edit_text(cr, (struct rect){ sx + 2, 4, 200, 22 }, search, focus == F_SEARCH, 1);
	else ui_text(cr, ui_font, "Search", sx + 8, 8, 160, 0, 0.5, 0.5, 0.5, 1, false);
	cairo_set_source_rgb(cr, 0.2, 0.35, 0.65); cairo_set_line_width(cr, 1.6);          /* the magnifier */
	cairo_new_path(cr); cairo_arc(cr, sx + 222, 13, 4, 0, 2 * M_PI); cairo_stroke(cr);
	cairo_move_to(cr, sx + 225, 16); cairo_line_to(cr, sx + 229, 20); cairo_stroke(cr);
}

enum { A_NONE, A_OPEN, A_CUT, A_COPY, A_PASTE, A_UNDO, A_SELALL, A_DELETE, A_RENAME, A_PROPS, A_REFRESH, A_NEWFOLDER, A_NEWSHORT, A_NEWTXT, A_NEWRTF,
	A_DM_EXIT, A_DM_HELP, A_DM_ABOUT, A_DM_UPDATE, A_DM_DISABLE, A_DM_SCAN, A_DM_PROPS, A_SORT_NAME, A_SORT_DATE, A_SORT_TYPE, A_SORT_SIZE, A_ASC, A_DESC, A_HIDDEN, A_NAVPANE, A_DETPANE, A_PREVPANE, A_SLIDE, A_EMPTYBIN, A_RESTORE, A_RESTORE_ALL, A_ADDPRINTER, A_CGROUP0, A_CGROUP1, A_CGROUP2, A_CGROUP3, A_CSORT0, A_CSORT1, A_CSORT2, A_CSORT3, A_PREVIEW, A_EDIT, A_PRINT, A_EMAIL, A_ROT_CW, A_ROT_CCW, A_SETWALL, A_SEND0, A_SEND1, A_SEND2, A_SEND3, A_SEND4, A_SEND5, A_SEND6, A_SEND7, A_DRV_OPEN, A_DRV_EJECT, A_DRV_COPY, A_DRV_PROPS, A_SYSPROPS, A_UNINSTALL, A_MAPDRIVE, A_COL0, A_COL1, A_COL2, A_COL3, A_COL4, A_COL5, A_BURN, A_BURN_SEL, A_BURN_DEL, A_DRV_AUTOPLAY, A_OPENWITH_CHOOSE, A_CLOSE, A_SHORTCUT, A_TERMINAL, A_FITCOL, A_FITALL, A_VIEW0, A_VIEW1, A_VIEW2, A_VIEW3, A_VIEW4, A_VIEW5, A_VIEW6, A_GROUP0, A_GROUP1, A_GROUP2, A_GROUP3, A_GROUP4, A_GM_PLAY, A_GM_TILES, A_GM_DETAILS, A_GM_CTRL, A_GM_FOLDEROPTS, A_GM_HIST, A_GM_CLEAR, A_GM_ONLY, A_MM_REFRESH, A_MM_DISCONNECT, A_MM_ADD, A_MM_EXPORT, A_MM_RENAME, A_MM_PLACE0, A_MM_PLACE1, A_MM_PLACE2, A_MM_REDUMP, A_MM_DELETE, A_EXTRACT_ALL, A_PRN_QUEUE, A_PRN_DEFAULT, A_PRN_PREFS, A_PRN_PAUSE, A_PRN_DELETE, A_PRN_PROPS, A_PRN_SHARE, A_PRN_REFRESH, A_ADDR_COPY, A_ADDR_TEXT, A_ADDR_EDIT, A_ADDR_DELHIST, A_OPENWITH0 };
static void do_action(int act);
static void ask_extract(const char *file);
static void draw_games(cairo_t *cr);
/* ---- the Slide Show: the pictures of this folder, full window, one every few seconds ---- */
static bool slide; static int slide_i; static long slide_next; static GPtrArray *slide_files; static cairo_surface_t *slide_img; static int slide_img_i = -1;
static struct rect r_ctx[6]; static int ctx_act[6]; static int n_ctx;
static int image_count(void) { int n = 0; for (int i = 0; i < n_vis; i++) if (!ents[vis[i]].dir && !strcmp(ents[vis[i]].icon, "image")) n++; return n; }
static void slide_load(void) {
	if (slide_img) { cairo_surface_destroy(slide_img); slide_img = NULL; }
	slide_img_i = slide_i;
	if (!slide_files || !slide_files->len) return;
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_size(g_ptr_array_index(slide_files, slide_i), G.w, G.h, NULL);
	if (!pb) return;
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), ch = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	const guchar *src = gdk_pixbuf_get_pixels(pb);
	slide_img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	unsigned char *dst = cairo_image_surface_get_data(slide_img); int ds = cairo_image_surface_get_stride(slide_img);
	cairo_surface_flush(slide_img);
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		const guchar *q = src + y * rs + x * ch; unsigned a = ch == 4 ? q[3] : 255;
		uint32_t *o = (uint32_t *)(dst + y * ds) + x;
		*o = (a << 24) | ((q[0] * a / 255) << 16) | ((q[1] * a / 255) << 8) | (q[2] * a / 255);
	}
	cairo_surface_mark_dirty(slide_img); g_object_unref(pb);
}
static void slide_start(void) {
	if (slide_files) g_ptr_array_free(slide_files, TRUE);
	slide_files = g_ptr_array_new_with_free_func(g_free);
	int sel0 = -1;
	for (int i = 0; i < n_vis; i++) {
		struct entry *e = &ents[vis[i]];
		if (e->dir || strcmp(e->icon, "image")) continue;
		if (e->sel && sel0 < 0) sel0 = slide_files->len;
		g_ptr_array_add(slide_files, g_strdup(e->path));
	}
	if (!slide_files->len) return;
	slide = true; slide_i = sel0 > 0 ? sel0 : 0; slide_next = now_ms() + 4000; slide_load();
}
static void slide_step(int d) {
	if (!slide_files || !slide_files->len) return;
	slide_i = (slide_i + d + (int)slide_files->len) % (int)slide_files->len; slide_next = now_ms() + 4000; slide_load();
}
static void draw_slide(cairo_t *cr) {
	if (!slide) return;
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr);
	if (slide_img) {
		double w = cairo_image_surface_get_width(slide_img), h = cairo_image_surface_get_height(slide_img);
		cairo_set_source_surface(cr, slide_img, (G.w - w) / 2, (G.h - h) / 2); cairo_paint(cr);
	}
	char b[160]; char *bn = g_path_get_basename(g_ptr_array_index(slide_files, slide_i));
	snprintf(b, sizeof b, "%s   (%d of %d)   Esc to exit, arrows to move", bn, slide_i + 1, (int)slide_files->len); g_free(bn);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.55); cairo_rectangle(cr, 0, G.h - 26, G.w, 26); cairo_fill(cr);
	ui_text(cr, ui_font, b, 12, G.h - 21, G.w - 24, 0, 1, 1, 1, 1, false);
}

static struct entry *only_selected_fwd(void);
static bool try_launch(const char *const *cmds) {
	for (int i = 0; cmds[i]; i++) {
		char **argv = NULL; if (!g_shell_parse_argv(cmds[i], NULL, &argv, NULL)) continue;
		char *exe = g_find_program_in_path(argv[0]);
		if (exe) { g_free(exe); if (fork() == 0) { setsid(); execvp(argv[0], argv); _exit(127); } g_strfreev(argv); return true; }
		g_strfreev(argv);
	}
	return false;
}
static const char *const sysprops_cmds[] = { "gnome-control-center about", "kcmshell6 kcm_about-distro", "systemsettings kcm_about-distro", NULL };
static const char *const uninstall_cmds[] = { "gnome-software", "pamac-manager", "plasma-discover", NULL };
static const char *const mapdrive_cmds[] = { "nautilus -c smb:///", "xdg-open smb:///", NULL };
static bool cmd_exists(const char *const *cmds) { for (int i = 0; cmds[i]; i++) { char **a = NULL; if (g_shell_parse_argv(cmds[i], NULL, &a, NULL)) { char *e = g_find_program_in_path(a[0]); g_strfreev(a); if (e) { g_free(e); return true; } } } return false; }

/* the command bar's text and hover: white with a shadow on Vista's teal glass; black, and a thin raised box, in the classic schemes */
static void cb_text(cairo_t *cr, const char *font, const char *t, double x, double y, double w, int align) {
	if (ui_classic()) ui_text(cr, font, t, x, y, w, align, 0, 0, 0, 1, false);
	else ui_text(cr, font, t, x, y, w, align, 1, 1, 1, 1, true);
}
static void cb_hover(cairo_t *cr, double x, double y, double w, double h) {
	if (!ui_classic()) { ui_glass_hover(cr, x, y, w, h, 3, 2); return; }
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x, y, w - 1, 1); cairo_rectangle(cr, x, y, 1, h - 1); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, x, y + h - 1, w, 1); cairo_rectangle(cr, x + w - 1, y, 1, h); cairo_fill(cr);
}
static void cb_fg(cairo_t *cr) { if (ui_classic()) cairo_set_source_rgb(cr, 0, 0, 0); else cairo_set_source_rgb(cr, 1, 1, 1); }
static void cmdbar_bg(cairo_t *cr) {
	double y = TOP_H, W = G.w;
	if (ui_classic()) { ui_set_face(cr); cairo_rectangle(cr, 0, y, W, 32); cairo_fill(cr); return; }   /* classic: plain face (measured in the VM) */
	/* the bar: the shell's horizontal teal gradient (shellstyle.dll) under a vertical glass sheen. Both were solved from the VM:
	 * each row is base*(1-a) + colour*a, fitted to under 1 level of error */
	{
		static const int sheen[31][4] = { {42,57,72,199}, {254,255,255,175}, {254,255,255,125}, {255,255,255,120}, {251,252,252,118}, {255,255,255,109}, {255,255,254,105}, {250,252,253,102}, {250,251,251,95}, {247,250,251,90}, {245,249,249,84}, {245,248,248,77}, {255,255,255,68}, {255,255,255,62}, {251,252,251,59}, {252,253,252,54}, {0,8,11,29}, {1,12,12,31}, {7,11,11,30}, {25,15,11,28}, {37,36,30,31}, {55,48,45,34}, {77,72,71,38}, {98,96,96,43}, {123,122,122,47}, {143,143,142,51}, {162,173,173,59}, {167,197,193,74}, {158,208,206,97}, {155,218,215,118}, {208,240,238,179} };
		cairo_pattern_t *bg = cairo_pattern_create_linear(0, 0, W, 0);
		cairo_pattern_add_color_stop_rgb(bg, 0, 4 / 255.0, 80 / 255.0, 130 / 255.0); cairo_pattern_add_color_stop_rgb(bg, 0.5, 17 / 255.0, 101 / 255.0, 132 / 255.0); cairo_pattern_add_color_stop_rgb(bg, 1, 29 / 255.0, 121 / 255.0, 134 / 255.0);
		cairo_set_source(cr, bg); cairo_rectangle(cr, 0, y, W, 31); cairo_fill(cr); cairo_pattern_destroy(bg);
		for (int i = 0; i < 31; i++) {
			cairo_set_source_rgba(cr, sheen[i][0] / 255.0, sheen[i][1] / 255.0, sheen[i][2] / 255.0, sheen[i][3] / 255.0);
			cairo_rectangle(cr, 0, y + i, W, 1); cairo_fill(cr);
		}
		cairo_set_source_rgb(cr, 9 / 255.0, 51 / 255.0, 66 / 255.0); cairo_rectangle(cr, 0, y + 31, W, 1); cairo_fill(cr);      /* the dark line under the bar */
	}
}

static void draw_cmdbar(cairo_t *cr) {
	double y = TOP_H, W = G.w;
	cmdbar_bg(cr);

	const char *labels[2] = { "Organize", "Views" };
	double x = 14;
	for (int i = 0; i < 2; i++) {
		int tw = ui_text_width(ui_font, labels[i]);
		struct rect r = { x - 6, y + 3, tw + 52, 26 };
		(i ? &r_views : &r_org)[0] = r;
		if (inr(r, px, py)) cb_hover(cr, r.x, r.y, r.w, r.h);
		draw_icon(cr, i ? "cb_views" : "cb_organize", 16, x + 1, y + 7);        /* Vista's own icons, from imageres.dll */
		cb_text(cr, ui_font, labels[i], x + 20, y + 6, tw + 8, 0);
		cb_fg(cr);
		double ax = x + 20 + tw + 8;
		cairo_move_to(cr, ax, y + 13); cairo_line_to(cr, ax + 7, y + 13); cairo_line_to(cr, ax + 3.5, y + 17); cairo_close_path(cr); cairo_fill(cr);
		x += tw + 52;
	}
	/* the buttons that depend on what is shown or selected */
	n_ctx = 0;
	{
		struct entry *one = only_selected_fwd();
		const char *cl[6]; int ca[6]; int nc = 0;
		if (printers) { cl[nc] = "Add a printer"; ca[nc++] = A_ADDPRINTER;              /* and with a printer selected, as the VM shows */
			struct prninfo *ps = prn_sel();
			if (ps) { cl[nc] = "See what's printing"; ca[nc++] = A_PRN_QUEUE; if (!ps->dflt) { cl[nc] = "Set as default"; ca[nc++] = A_PRN_DEFAULT; } cl[nc] = "Select printing preferences"; ca[nc++] = A_PRN_PREFS; if (ps->dflt) { cl[nc] = "Delete this printer"; ca[nc++] = A_PRN_DELETE; } } }
		else if (in_trash()) { cl[nc] = "Empty the Recycle Bin"; ca[nc++] = A_EMPTYBIN; if (n_ents) { if (n_selected()) { cl[nc] = one ? "Restore this item" : "Restore the selected items"; ca[nc++] = A_RESTORE; } cl[nc] = "Restore all items"; ca[nc++] = A_RESTORE_ALL; } }
		else if (computer) {
			if (drive_sel >= 0 && !strncmp(drives[drive_sel].mount, "burn:", 5)) {   /* a blank disc, as the VM: AutoPlay, Eject, Burn to disc */
				cl[nc] = "AutoPlay"; ca[nc++] = A_DRV_AUTOPLAY; cl[nc] = "Eject"; ca[nc++] = A_DRV_EJECT; cl[nc] = "Burn to disc"; ca[nc++] = A_BURN; }
			else if (drive_sel >= 0) { if (drives[drive_sel].removable) { cl[nc] = "Eject"; ca[nc++] = A_DRV_EJECT; } if (drives[drive_sel].mount[0] == '/') { cl[nc] = "Properties"; ca[nc++] = A_DRV_PROPS; } }
			{ cl[nc] = "System properties"; ca[nc++] = A_SYSPROPS; }
			if (cmd_exists(uninstall_cmds)) { cl[nc] = "Uninstall or change a program"; ca[nc++] = A_UNINSTALL; }
			if (cmd_exists(mapdrive_cmds)) { cl[nc] = "Map network drive"; ca[nc++] = A_MAPDRIVE; }
		}
		else if (bn_view_dev()) { cl[nc] = "Burn to disc"; ca[nc++] = A_BURN; if (n_ents) { cl[nc] = "Delete temporary files"; ca[nc++] = A_BURN_DEL; } }
		else if (one && !one->dir && !chooser && !strcmp(one->icon, "image")) { cl[nc] = "Preview"; ca[nc++] = A_PREVIEW; }
		else if (one && !one->dir && !chooser) { cl[nc] = "Open"; ca[nc++] = A_OPEN; }
		if (!chooser && !computer && !printers && !recent && (arc_cur || (one && !one->dir && arcfs_is_archive(one->name)))) { cl[nc] = "Extract all files"; ca[nc++] = A_EXTRACT_ALL; }
		if (image_count() > 0 && !chooser && !computer) { cl[nc] = "Slide Show"; ca[nc++] = A_SLIDE; }
		if (one && !one->dir && !chooser && !strcmp(one->icon, "image")) { cl[nc] = "Print"; ca[nc++] = A_PRINT; cl[nc] = "E-mail"; ca[nc++] = A_EMAIL; }
		if (!nc && chooser) { cl[nc] = "New Folder"; ca[nc++] = A_NEWFOLDER; }
		if (!chooser && !computer && !printers && !recent && !in_trash() && !bn_view_dev() && n_selected() && nc < 6 && bn_first_blank()) { cl[nc] = "Burn"; ca[nc++] = A_BURN_SEL; }   /* a blank disc waits: the selection can go to it */
		for (int i = 0; i < nc && n_ctx < 6; i++) {
			int tw = ui_text_width(ui_font, cl[i]);
			const char *ic = ca[i] == A_EMPTYBIN ? "recycle" : (ca[i] == A_RESTORE || ca[i] == A_RESTORE_ALL) ? "cb_restore" : ca[i] == A_ADDPRINTER ? "printer" : ca[i] == A_BURN || ca[i] == A_BURN_SEL ? "cb_burn" : ca[i] == A_BURN_DEL ? "cb_deltemp" : ca[i] == A_DRV_AUTOPLAY ? "cb_autoplay" : ca[i] == A_DRV_EJECT ? "cb_eject" : ca[i] == A_PRN_QUEUE ? "printer" : ca[i] == A_PRN_DEFAULT ? "printer" : ca[i] == A_PRN_PREFS ? "printer" : ca[i] == A_PRN_DELETE ? "cb_delete" : ca[i] == A_PREVIEW ? "cb_preview" : ca[i] == A_PRINT ? "cb_print" : ca[i] == A_EMAIL ? "cb_email" : ca[i] == A_SLIDE ? "cb_slideshow" : ca[i] == A_SYSPROPS ? "sysprops" : ca[i] == A_UNINSTALL ? "uninstall" : ca[i] == A_MAPDRIVE ? "mapdrive" : NULL;
			struct rect rr = { x - 2, y + 3, tw + (ic ? 36 : 14), 26 };
			r_ctx[n_ctx] = rr; ctx_act[n_ctx++] = ca[i];
			if (inr(rr, px, py)) cb_hover(cr, rr.x, rr.y, rr.w, rr.h);
			if (ic) draw_icon(cr, ic, 16, rr.x + 6, rr.y + 5);
			cb_text(cr, ui_font, cl[i], rr.x + (ic ? 24 : 7), y + 6, tw + 8, 0);
			x += rr.w + 2;
		}
	}
	r_help = (struct rect){ W - 26, y + 6, 18, 18 };                    /* the blue help button */
	cairo_new_path(cr);                                                  /* else a line is drawn from wherever the last path ended */
	cairo_arc(cr, W - 17, y + 15, 8, 0, 2 * M_PI);
	cairo_pattern_t *hg = cairo_pattern_create_radial(W - 18, y + 11, 1, W - 17, y + 15, 9);
	cairo_pattern_add_color_stop_rgb(hg, 0, 0.55, 0.78, 1); cairo_pattern_add_color_stop_rgb(hg, 1, 0.08, 0.30, 0.72);
	cairo_set_source(cr, hg); cairo_fill_preserve(cr); cairo_pattern_destroy(hg);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.85); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	ui_text(cr, "Segoe UI Bold 9", "?", W - 26, y + 6, 18, 1, 1, 1, 1, 1, false);
}

static int pane_h(void) { return G.h - TOP_H - CB_H - DET_H; }

/* The navigation pane, top to bottom: "Favorite Links" and its links, then the Folders bar. Closed, the bar sits at the bottom;
   open, it moves up under the links (the bar is a splitter: drag it) and the tree fills the rest, as in Vista. */
static double links_h = -1;                                             /* height of the links part while Folders is open */
struct navg { double top, links_bot, bar_y, tree_y, bot; };
static struct navg nav_geom(void) {
	struct navg g; g.top = TOP_H + CB_H; g.bot = g.top + pane_h();
	double natural = 31 + (n_favs > 4 ? 4 : n_favs) * PANE_ROW;           /* Vista opens it with three links and "More >>" */
	if (!folders_open) { g.bar_y = g.bot - FOLDERS_H; g.links_bot = g.bar_y; }
	else {
		double lh = links_h < 0 ? natural : links_h;
		lh = fmin(lh, g.bot - g.top - FOLDERS_H - 40); if (lh < 31) lh = 31;
		g.links_bot = g.top + lh; g.bar_y = g.links_bot;
	}
	g.tree_y = g.bar_y + FOLDERS_H;
	return g;
}

static double tree_max_scroll(void) { struct navg g = nav_geom(); return fmax(0, n_tree * TREE_ROW + 2 - (g.bot - g.tree_y)); }

/* list and tree item backgrounds and the tree's expand glyphs: the bitmaps of the Explorer::TreeView theme class
   (tools/assets-map.txt "theme" lines), drawn 9-slice with the theme's sizing margins 3 3 3 3 */
enum { TS_SEL, TS_HOT, TS_HOTSEL, TS_SELNF, TS_GLYPH, TS_GLYPH_HOT, TS_N };
static cairo_surface_t *tree_img[TS_N]; static bool tree_img_tried;
static void tree_img_load(void) {
	if (tree_img_tried) return;
	tree_img_tried = true;
	static const char *n[TS_N] = { "tree_sel", "tree_hot", "tree_hotsel", "tree_selnf", "tree_glyph", "tree_glyph_hot" };
	for (int i = 0; i < TS_N; i++) {
		char p[700]; snprintf(p, sizeof p, "%s/explorer/%s.png", ui_assets_dir(), n[i]);
		cairo_surface_t *s = cairo_image_surface_create_from_png(p);
		if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
		tree_img[i] = s;
	}
}
static void nine_slice(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double h, int m) {
	int iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s);
	double sx[4] = { 0, m, iw - m, iw }, sy[4] = { 0, m, ih - m, ih };
	double dx[4] = { x, x + m, x + w - m, x + w }, dy[4] = { y, y + m, y + h - m, y + h };
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 3; c++) {
			double sw = sx[c + 1] - sx[c], sh = sy[r + 1] - sy[r], dw = dx[c + 1] - dx[c], dh = dy[r + 1] - dy[r];
			if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) continue;
			cairo_save(cr);
			cairo_rectangle(cr, dx[c], dy[r], dw, dh); cairo_clip(cr);
			cairo_translate(cr, dx[c], dy[r]); cairo_scale(cr, dw / sw, dh / sh);
			cairo_set_source_surface(cr, s, -sx[c], -sy[r]);
			cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
			cairo_paint(cr);
			cairo_restore(cr);
		}
}
/* Vista's item states: hot (pointer over it), selected, selected but the pane has no focus (grey), hot and selected */
static void item_bg(cairo_t *cr, double x, double y, double w, double h, bool sel, bool hot, bool focused) {
	if (!sel && !hot) return;
	tree_img_load();
	cairo_surface_t *s = tree_img[sel ? (hot ? TS_HOTSEL : focused ? TS_SEL : TS_SELNF) : TS_HOT];
	if (!s) { ui_glass_hover(cr, x, y, w, h, 3, sel ? 1 : 0); return; }
	nine_slice(cr, s, x, y, w, h, 3);
}

/* how many links the links part shows, and whether the last row is "More >>" (the links that do not fit go in its menu) */
static int links_shown(const struct navg *g, bool *more) {
	int fit = (int)((g->links_bot - g->top - 31) / PANE_ROW); if (fit < 0) fit = 0;
	*more = n_favs > fit && fit > 0;
	return *more ? fit - 1 : (n_favs < fit ? n_favs : fit);
}
static bool nav_focus;                                                   /* the Folders tree has the keyboard (its selection is blue, else grey) */
static long glyph_t; static bool glyph_in;                               /* the expand triangles fade in while the pointer is over the pane */
static double glyph_alpha(void) {
	double k = fmin(1, (now_ms() - glyph_t) / 250.0);
	return glyph_in ? k : 1 - k;
}
static bool glyph_fading(void) { return now_ms() - glyph_t < 260; }
static int tree_cur(void) {                                              /* the tree row of the folder being shown, -1 if not in the tree */
	for (int i = 0; i < n_tree; i++) if (!strcmp(tree[i].path, computer ? "computer:" : cwd)) return i;
	return -1;
}
static int hover_more;
static bool tree_sb_drag; static double tree_sb_off;
static bool bar_press, bar_moved; static double bar_y0, bar_lh0;          /* pressing the Folders bar: a click toggles, a drag moves it */

static void draw_nav(cairo_t *cr) {
	if (!nav_pane) return;
	{ static char shown[PATH_MAX]; static bool was_open;                 /* follow navigation: the tree opens down to the folder shown */
	  if (folders_open && (!was_open || strcmp(shown, cwd))) tree_reveal();
	  snprintf(shown, sizeof shown, "%s", cwd); was_open = folders_open; }
	struct navg g = nav_geom();
	double top = g.top, h = g.bot - g.top;
	bool xc = ui_classic();
	if (xc) cairo_set_source_rgb(cr, 1, 1, 1); else cairo_set_source_rgb(cr, 252 / 255.0, 252 / 255.0, 252 / 255.0);
	cairo_rectangle(cr, 0, top, NAV_W, h); cairo_fill(cr);
	if (xc) { ui_set_face(cr); cairo_rectangle(cr, NAV_W, top, 2, h); cairo_fill(cr); }     /* classic: the splitter is face */
	else {
	cairo_set_source_rgb(cr, 167 / 255.0, 186 / 255.0, 197 / 255.0); cairo_rectangle(cr, NAV_W, top, 1, h); cairo_fill(cr);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, NAV_W + 1, top, 1, h); cairo_fill(cr);
	}
	/* Favorite Links */
	cairo_save(cr);
	cairo_rectangle(cr, 0, top, NAV_W, g.links_bot - top); cairo_clip(cr);
	{ double fc = xc ? 0 : 0.46; ui_text(cr, ui_font, "Favorite Links", 11, top + 8, 140, 0, fc, fc, fc, 1, false); }
	bool more; int ns = links_shown(&g, &more);
	for (int i = 0; i < ns; i++) {
		double y = top + 31 + i * PANE_ROW;
		bool cur = computer ? !strcmp(favs[i].path, "computer:") : recent ? !strcmp(favs[i].path, "recent:") : !strcmp(favs[i].path, cwd);
		item_bg(cr, 4, y, NAV_W - 8, PANE_ROW, cur, hover_fav == i, false);
		draw_icon(cr, favs[i].icon, 16, 9, y + 3);
		if (xc) ui_text(cr, ui_font, favs[i].label, 30, y + 3, NAV_W - 40, 0, 0, 0, 0, 1, false);
		else ui_text(cr, ui_font, favs[i].label, 30, y + 3, NAV_W - 40, 0, LNK1, 1, false);
	}
	if (more) {                                                          /* "More  >>" */
		double y = top + 31 + ns * PANE_ROW;
		item_bg(cr, 4, y, NAV_W - 8, PANE_ROW, false, hover_more, false);
		ui_text(cr, ui_font, "More", 30, y + 3, 60, 0, 0, xc ? 0 : 102 / 255.0, xc ? 0 : 204 / 255.0, 1, false);
		double mx = 30 + ui_text_width(ui_font, "More") + 7, my = y + 9;
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_set_line_width(cr, 1.3);
		for (int k = 0; k < 2; k++) { cairo_move_to(cr, mx + k * 4, my); cairo_line_to(cr, mx + k * 4 + 2.5, my + 2.5); cairo_line_to(cr, mx + k * 4, my + 5); }
		cairo_stroke(cr);
	}
	cairo_restore(cr);
	/* the Folders bar: a 4 px groove (white, two grey, white), 21 px of bar, a grey line under it */
	double by = g.bar_y;
	static const double groove[4] = { 1, 240 / 255.0, 240 / 255.0, 1 };
	for (int k = 0; k < 4; k++) { cairo_set_source_rgb(cr, groove[k], groove[k], groove[k]); cairo_rectangle(cr, 0, by + k, NAV_W, 1); cairo_fill(cr); }
	ui_text(cr, ui_font, "Folders", 11, by + 7, 100, 0, 0, xc ? 0 : 51 / 255.0, xc ? 0 : 153 / 255.0, 1, false);
	cairo_set_source_rgb(cr, LNK2); cairo_set_line_width(cr, 2);       /* the chevron: v when open, ^ when closed */
	double cx = NAV_W - 19, cy = by + 14;
	if (folders_open) { cairo_move_to(cr, cx - 4, cy - 2); cairo_line_to(cr, cx, cy + 2); cairo_line_to(cr, cx + 4, cy - 2); }
	else { cairo_move_to(cr, cx - 4, cy + 2); cairo_line_to(cr, cx, cy - 2); cairo_line_to(cr, cx + 4, cy + 2); }
	cairo_stroke(cr);
	if (!folders_open) return;
	cairo_set_source_rgb(cr, 233 / 255.0, 233 / 255.0, 233 / 255.0); cairo_rectangle(cr, 0, g.tree_y - 1, NAV_W, 1); cairo_fill(cr);
	/* the tree */
	double ty = g.tree_y, tb = g.bot;
	cairo_save(cr);
	cairo_rectangle(cr, 0, ty, NAV_W, tb - ty); cairo_clip(cr);
	tree_img_load();
	bool sb = tree_max_scroll() > 0;
	double ga = glyph_alpha();
	int cur = tree_cur();
	for (int i = 0; i < n_tree; i++) {
		double y = ty + 1 + i * TREE_ROW - tree_scroll;
		if (y + TREE_ROW < ty || y > tb) continue;
		struct tnode *t = &tree[i];
		double x = 1 + t->depth * TREE_IND;                              /* the glyph column; the icon follows it at x + 19 */
		double lw = fmin(ui_text_width(ui_font, t->label), NAV_W - x - 46 - (sb ? 17 : 0));
		item_bg(cr, x + 16, y, 3 + 16 + 5 + lw + 4, TREE_ROW, i == cur, hover_tree == i, nav_focus);   /* the highlight hugs icon and name, as in Vista */
		if (t->has_kids && ga > 0) {
			cairo_surface_t *gs = tree_img[hover_tree == i ? TS_GLYPH_HOT : TS_GLYPH];
			if (gs) {
				cairo_save(cr);
				cairo_rectangle(cr, x, y + 1.5, 16, 16); cairo_clip(cr);
				cairo_set_source_surface(cr, gs, x, y + 1.5 - (t->expanded ? 16 : 0));
				cairo_paint_with_alpha(cr, ga);
				cairo_restore(cr);
			}
		}
		draw_icon(cr, i == 0 && t->depth == 0 ? "desktoproot" : !strcmp(t->path, "computer:") ? "computer" : !strcmp(t->path, "controlpanel:") ? "controlpanel" : !strcmp(t->label, "Recycle Bin") ? "recycle" : !strcmp(t->path, "/") ? "drivesys" : tree_is_drive(t->path) ? "drive" : folder_icon_for(t->path), 16, x + 19, y + 1.5);
		ui_text(cr, ui_font, t->label, x + 40, y + 2, lw, 0, 0, 0, 0, 1, false);
	}
	cairo_restore(cr);
	if (sb) {                                                            /* the tree's own scroll bar */
		double vh = tb - ty, th = fmax(17, (vh - 32) * vh / (n_tree * TREE_ROW + 2));
		ui_scrollbar_v(cr, NAV_W - 17, ty, vh, (vh - 32 - th) * tree_scroll / tree_max_scroll(), th, tree_sb_drag);
	}
}

static char *fmt_size(off_t b, char *out, size_t n) {
	long long kb = (b + 1023) / 1024;
	if (!kb && b) kb = 1;
	char t[32]; snprintf(t, sizeof t, "%lld", kb);
	char r[48]; int l = strlen(t), o = 0;
	for (int i = 0; i < l; i++) { if (i && (l - i) % 3 == 0) r[o++] = ','; r[o++] = t[i]; }
	r[o] = 0;
	snprintf(out, n, "%s KB", r);
	return out;
}

/* ---------- views: a layout for every mode, thumbnails, grouping ---------- */

static void wake(void);

/* thumbnails of pictures, made one at a time on a worker thread and kept in a small cache */
#define TMAX 240
struct thumb { char *path; time_t mtime; cairo_surface_t *s; int state; long use; };      /* state: 0 queued or loading, 1 ready, 2 could not be read */
static struct thumb thumbs[TMAX]; static int n_thumbs; static long thumb_clock;
static pthread_mutex_t tmx = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t tcv = PTHREAD_COND_INITIALIZER;
static int tqueue[TMAX]; static int tq_n; static bool tth_up;

static void *thumb_worker(void *arg) {
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&tmx);
		while (!tq_n) pthread_cond_wait(&tcv, &tmx);
		int i = tqueue[--tq_n];                                         /* the newest request first: that is what is on screen */
		char *path = g_strdup(thumbs[i].path);
		pthread_mutex_unlock(&tmx);
		cairo_surface_t *s = NULL;
		char *ct = g_content_type_guess(path, NULL, 0, NULL);
		time_t mt = 0; { struct stat st; if (stat(path, &st) == 0) mt = st.st_mtime; }
		GdkPixbuf *pb = vt_thumb_make(path, ct, mt, 256);                  /* pictures directly; videos, PDFs, documents ... through the system thumbnailers and the shared cache */
		g_free(ct); g_free(path);
		if (pb) {
			int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
			const guchar *src = gdk_pixbuf_get_pixels(pb);
			s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
			unsigned char *dst = cairo_image_surface_get_data(s);
			int ds = cairo_image_surface_get_stride(s);
			for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
				const guchar *p = src + y * rs + x * n; unsigned a = n == 4 ? p[3] : 255;
				*((uint32_t *)(dst + y * ds) + x) = (a << 24) | ((p[0] * a / 255) << 16) | ((p[1] * a / 255) << 8) | (p[2] * a / 255);
			}
			cairo_surface_mark_dirty(s);
			g_object_unref(pb);
		}
		pthread_mutex_lock(&tmx);
		thumbs[i].s = s; thumbs[i].state = s ? 1 : 2;
		pthread_mutex_unlock(&tmx);
		wake();
	}
	return NULL;
}

static cairo_surface_t *thumb_get(const struct entry *e) {
	if (e->size > 64 * 1024 * 1024 && !strcmp(e->icon, "image")) return NULL;       /* (videos and documents are handled by their thumbnailer, however big) */
	cairo_surface_t *ret = NULL;
	pthread_mutex_lock(&tmx);
	int slot = -1;
	for (int i = 0; i < n_thumbs; i++) if (!strcmp(thumbs[i].path, e->path)) { slot = i; break; }
	if (slot >= 0) {
		thumbs[slot].use = ++thumb_clock;
		if (thumbs[slot].state != 0 && thumbs[slot].mtime != e->mtime) {                 /* the picture changed: make it again */
			if (thumbs[slot].s) cairo_surface_destroy(thumbs[slot].s);
			thumbs[slot].s = NULL; thumbs[slot].state = 0; thumbs[slot].mtime = e->mtime;
			tqueue[tq_n++] = slot; pthread_cond_signal(&tcv);
		} else if (thumbs[slot].state == 1) ret = thumbs[slot].s;
	} else {
		if (n_thumbs < TMAX) slot = n_thumbs++;
		else {                                                                             /* evict the least recently used one that is not being made */
			long best = -1;
			for (int i = 0; i < n_thumbs; i++) if (thumbs[i].state != 0 && (best < 0 || thumbs[i].use < thumbs[best].use)) best = i;
			slot = (int)best;
			if (slot >= 0) { g_free(thumbs[slot].path); if (thumbs[slot].s) cairo_surface_destroy(thumbs[slot].s); }
		}
		if (slot >= 0) {
			thumbs[slot] = (struct thumb){ g_strdup(e->path), e->mtime, NULL, 0, ++thumb_clock };
			tqueue[tq_n++] = slot;
			if (!tth_up) { tth_up = true; pthread_t t; pthread_create(&t, NULL, thumb_worker, NULL); pthread_detach(t); }
			pthread_cond_signal(&tcv);
		}
	}
	pthread_mutex_unlock(&tmx);
	return ret;
}

static void blit_icon(cairo_t *cr, const char *name, double x, double y, int box) {
	int src = box <= 16 ? 16 : box <= 32 ? 32 : box <= 48 ? 48 : 256;
	cairo_surface_t *s = icon(name, src);
	if (!s && src == 256) s = icon(name, 48);                           /* icons cut at 48 at most (the blank discs) */
	if (!s) return;
	double k = box / (double)cairo_image_surface_get_width(s);
	cairo_save(cr);
	cairo_translate(cr, x, y);
	if (k != 1) cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, s, 0, 0);
	if (k != 1) cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
	cairo_paint(cr);
	cairo_restore(cr);
}

/* a picture in a white frame with a soft shadow, as Vista shows thumbnails */
static void draw_thumb(cairo_t *cr, cairo_surface_t *s, double x, double y, int box, bool film) { vt_draw_thumb(cr, s, x, y, box, film); }

/* the picture or icon of an item inside a square `box` at (x, y) */
static void draw_glyph(cairo_t *cr, const struct entry *e, double x, double y, int box) {
	if (box >= 40 && (e->thumb || !strcmp(e->icon, "image"))) {
		cairo_surface_t *t = thumb_get(e);
		if (t) { draw_thumb(cr, t, x, y, box, !strcmp(e->icon, "video")); return; }
	}
	blit_icon(cr, e->icon, x, y, box);
}

/* ---- grouping ---- */

static void compute_groups(void) {
	time_t now = time(NULL);
	struct tm tn; localtime_r(&now, &tn);
	tn.tm_hour = tn.tm_min = tn.tm_sec = 0;
	time_t today = mktime(&tn);
	int wd = tn.tm_wday == 0 ? 6 : tn.tm_wday - 1;                              /* days since Monday */
	for (int i = 0; i < n_ents; i++) {
		struct entry *e = &ents[i];
		e->gkey[0] = 0; e->gord = 0;
		if (bn_view_dev()) { snprintf(e->gkey, sizeof e->gkey, "Files Ready to Be Written to the Disc"); continue; }   /* a disc's waiting files: one group */
		switch (group_by) {
		case 1: {
			unsigned char c = (unsigned char)e->name[0];
			if (c >= '0' && c <= '9') { snprintf(e->gkey, sizeof e->gkey, "0 - 9"); e->gord = 0; }
			else if (c < 128 && g_ascii_isalpha(c)) { snprintf(e->gkey, sizeof e->gkey, "%c", g_ascii_toupper(c)); e->gord = 1 + (g_ascii_toupper(c) - 'A'); }
			else { snprintf(e->gkey, sizeof e->gkey, "Other"); e->gord = 40; }
			break; }
		case 2: {
			struct tm tm; localtime_r(&e->mtime, &tm); tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
			time_t day = mktime(&tm);
			long d = (long)((today - day) / 86400);
			struct tm tt; localtime_r(&now, &tt);
			const char *k; int o;
			if (day >= today) { k = "Today"; o = 0; }
			else if (d == 1) { k = "Yesterday"; o = 1; }
			else if (d <= wd) { k = "Earlier this week"; o = 2; }
			else if (d <= wd + 7) { k = "Last week"; o = 3; }
			else if (tm.tm_year == tt.tm_year && tm.tm_mon == tt.tm_mon) { k = "Earlier this month"; o = 4; }
			else if ((tm.tm_year == tt.tm_year && tm.tm_mon == tt.tm_mon - 1) || (tt.tm_mon == 0 && tm.tm_year == tt.tm_year - 1 && tm.tm_mon == 11)) { k = "Last month"; o = 5; }
			else if (tm.tm_year == tt.tm_year) { k = "Earlier this year"; o = 6; }
			else { k = "A long time ago"; o = 7; }
			snprintf(e->gkey, sizeof e->gkey, "%s", k); e->gord = o;
			break; }
		case 3: snprintf(e->gkey, sizeof e->gkey, "%s", e->type ? e->type : "File"); e->gord = e->dir ? 0 : 1; break;
		case 4: {
			const char *k; int o;
			if (e->dir) { k = "Unspecified"; o = 0; }
			else if (e->size < 10 * 1024) { k = "Tiny (0 - 10 KB)"; o = 1; }
			else if (e->size < 100 * 1024) { k = "Small (10 - 100 KB)"; o = 2; }
			else if (e->size < 1024 * 1024) { k = "Medium (100 KB - 1 MB)"; o = 3; }
			else if (e->size < 16 * 1024 * 1024) { k = "Large (1 - 16 MB)"; o = 4; }
			else if (e->size < 128 * 1024 * 1024) { k = "Huge (16 - 128 MB)"; o = 5; }
			else { k = "Gigantic (> 128 MB)"; o = 6; }
			snprintf(e->gkey, sizeof e->gkey, "%s", k); e->gord = o;
			break; }
		}
	}
}

/* ---- the layout ---- */

#define GH 32
#define PADX 8
#define PADY 6
static const char *view_names[7] = { "Extra Large Icons", "Large Icons", "Medium Icons", "Small Icons", "List", "Details", "Tiles" };

static void mode_cell(double vw, int *cw, int *ch, int *isz) {
	switch (view_mode) {
	case V_XL: *isz = 256; *cw = 284; *ch = 316; break;
	case V_LARGE: *isz = 96; *cw = pic_folder ? 105 : 118; *ch = 148; break;
	case V_MEDIUM: *isz = 48; *cw = 84; *ch = 96; break;
	case V_SMALL: *isz = 16; *cw = 176; *ch = 22; break;
	case V_LIST: *isz = 16; *cw = 190; *ch = 22; break;
	case V_TILES: *isz = 48; *cw = 240; *ch = 58; break;
	default: *isz = 16; *cw = (int)vw; *ch = ROW_H; break;
	}
}

static void flow(struct rect L, double vw, double vh) {
	int cw, ch, isz;
	mode_cell(vw, &cw, &ch, &isz);
	free(lay); lay = calloc(n_vis ? n_vis : 1, sizeof *lay);
	free(glay); glay = calloc(n_vis + 2, sizeof *glay); n_glay = 0;
	bool grouped = (group_by || bn_view_dev()) && view_mode != V_LIST;
	double x = PADX, y = PADY;
	content_w = 0;
	int rows_per_col = view_mode == V_LIST ? (int)fmax(1, floor((vh - PADY) / ch)) : 0, list_i = 0;
	int v = 0;
	while (v < n_vis) {
		int gstart = v;
		if (grouped) {
			const char *key = ents[vis[v]].gkey;
			int cnt = 0; while (v + cnt < n_vis && !strcmp(ents[vis[v + cnt]].gkey, key)) cnt++;
			struct grp_lay *g = &glay[n_glay++];
			g->first = v; g->count = cnt; snprintf(g->label, sizeof g->label, "%s", key);
			g->r = (struct rect){ 0, y, vw, GH };
			y += GH; x = PADX;
		}
		int end = grouped ? glay[n_glay - 1].first + glay[n_glay - 1].count : n_vis;
		for (; v < end; v++) {
			if (view_mode == V_DETAILS) { lay[v].r = (struct rect){ 0, y, vw, ROW_H }; y += ROW_H; }
			else if (view_mode == V_LIST) {
				int col = list_i / rows_per_col, row = list_i % rows_per_col; list_i++;
				lay[v].r = (struct rect){ PADX + col * cw, PADY + row * ch, cw, ch };
				if (lay[v].r.x + cw + PADX > content_w) content_w = lay[v].r.x + cw + PADX;
			} else {
				if (x + cw > vw - PADX + 1 && x > PADX) { x = PADX; y += ch; }
				lay[v].r = (struct rect){ x, y, cw, ch }; x += cw;
			}
		}
		if (view_mode != V_DETAILS && view_mode != V_LIST) { if (x > PADX || v > gstart) y += ch; x = PADX; }
		(void)gstart;
		if (!grouped) break;
	}
	content_h_v = (view_mode == V_LIST ? PADY + rows_per_col * ch : y + PADY);
	if (view_mode == V_DETAILS) content_w = vw;
	(void)L;
}

static void layout_compute(void) {
	struct rect L = list_rect();
	flow(L, L.w, L.h);
	if (view_mode == V_LIST) {
		if (content_w > L.w) flow(L, L.w, L.h - SB_W);                    /* a horizontal scroll bar takes the bottom strip */
	} else if (content_h_v > L.h) flow(L, L.w - SB_W, L.h);               /* a vertical one takes the right strip */
	double maxy = fmax(0, content_h_v - L.h), maxx = fmax(0, content_w - L.w);
	if (view_mode == V_LIST) { maxy = 0; } else maxx = 0;
	if (scroll_y > maxy) scroll_y = maxy;
	if (scroll_x > maxx) scroll_x = maxx;
	if (scroll_y < 0) scroll_y = 0;
	if (scroll_x < 0) scroll_x = 0;
}

static struct rect sb_rect(void) {
	struct rect L = list_rect();
	return view_mode == V_LIST ? (struct rect){ L.x, L.y + L.h - SB_W, L.w, SB_W } : (struct rect){ LIST_R - SB_W, L.y, SB_W, L.h };
}
static bool need_sb(void) {
	struct rect L = list_rect();
	return view_mode == V_LIST ? content_w > L.w : content_h_v > L.h;
}
static double sb_content(void) { return view_mode == V_LIST ? content_w : content_h_v; }
static double sb_view(void) { struct rect L = list_rect(); return view_mode == V_LIST ? L.w : L.h; }
static double *sb_scroll(void) { return view_mode == V_LIST ? &scroll_x : &scroll_y; }
static double sb_track(void) { struct rect s = sb_rect(); return (view_mode == V_LIST ? s.w : s.h) - 32; }
static double sb_thumb(void) { return fmax(sb_track() * sb_view() / sb_content(), 14); }
static double sb_max(void) { return fmax(0, sb_content() - sb_view()); }
static double sb_thumb_pos(void) { double m = sb_max(); return m > 0 ? (sb_track() - sb_thumb()) * *sb_scroll() / m : 0; }
#define STEP 42

static GPtrArray *clip; static bool clip_cut;                   /* (defined again with the clipboard code below) */
/* an item's name; in the classic schemes a selected one sits on the selection colour in white (the VM) */
static void item_name(cairo_t *cr, const char *t, double x, double y, double w, int align, bool sel) {
	if (!(sel && ui_classic())) { ui_text(cr, ui_font, t, x, y, w, align, 0, 0, 0, 1, false); return; }
	double tw = fmin(ui_text_width(ui_font, t) + 4, w), tx = align == 1 ? x + (w - tw) / 2 : x - 2;
	ui_set_highlight(cr); cairo_rectangle(cr, tx, y, tw, 17); cairo_fill(cr);
	ui_text(cr, ui_font, t, x, y, w, align, 1, 1, 1, 1, false);
}
static void draw_item(cairo_t *cr, struct entry *e, struct rect r, int v) {
	bool hot = hover_row == v, editing = rn_idx == vis[v], xc = ui_classic();
	int cw, ch, isz; mode_cell(r.w, &cw, &ch, &isz);
	if ((e->sel || hot) && !xc) {
		ui_glass_hover(cr, r.x + 1, r.y, r.w - 2, r.h, 3, e->sel ? 1 : 0);
	}
	/* the name: shown, or being edited */
	struct rect nm;
	switch (view_mode) {
	case V_XL: case V_LARGE: case V_MEDIUM: nm = (struct rect){ r.x + 3, r.y + isz + 10, r.w - 6, 20 }; break;
	case V_TILES: nm = (struct rect){ r.x + 56, r.y + 6, r.w - 62, 18 }; break;
	case V_DETAILS: nm = (struct rect){ r.x + 24, r.y, col_w[0] - 28, ROW_H }; break;
	default: nm = (struct rect){ r.x + 24, r.y + 1, r.w - 28, r.h - 2 }; break;
	}
	bool icon_mode = view_mode <= V_MEDIUM;
	bool ghost = false;                                              /* Cut leaves the item in place, drawn half transparent until it is pasted */
	if (clip_cut && clip) for (guint k = 0; k < clip->len; k++) if (!strcmp(g_ptr_array_index(clip, k), e->path)) { ghost = true; break; }
	if (ghost) cairo_push_group(cr);
	bool tint = xc && e->sel;                                        /* classic: a selected icon is tinted with the selection colour */
	if (tint) cairo_push_group(cr);
	if (icon_mode) draw_glyph(cr, e, r.x + (r.w - isz) / 2.0, r.y + 6, isz);
	else if (view_mode == V_TILES) draw_glyph(cr, e, r.x + 4, r.y + 5, 48);
	else draw_glyph(cr, e, r.x + 5, r.y + 2.5, 16);
	if (printers) { struct prninfo *pi = prn_of(e->orig ? e->orig : "");          /* the default printer wears Vista's green check */
		if (pi && pi->dflt) { double bx = icon_mode ? r.x + (r.w + isz) / 2.0 - 14 : view_mode == V_TILES ? r.x + 38 : r.x + 13, by = icon_mode ? r.y + 6 + isz - 14 : view_mode == V_TILES ? r.y + 39 : r.y + 10, br = view_mode == V_TILES || icon_mode ? 7 : 4;
			cairo_new_path(cr); cairo_arc(cr, bx + br, by + br, br, 0, 2 * M_PI); cairo_set_source_rgb(cr, 0.13, 0.62, 0.13); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			cairo_set_line_width(cr, br > 5 ? 2 : 1.4); cairo_move_to(cr, bx + br * 0.5, by + br); cairo_line_to(cr, bx + br * 0.9, by + br * 1.45); cairo_line_to(cr, bx + br * 1.55, by + br * 0.55); cairo_stroke(cr); }
		if (pi && pi->paused) { }
	}
	if (bn_view_dev()) {                                                 /* waiting to be written: Vista's blue arrow, bottom left */
		if (icon_mode) blit_icon(cr, "burnovl", r.x + (r.w - isz) / 2.0, r.y + 6 + isz - 16, 16);
		else if (view_mode == V_TILES) blit_icon(cr, "burnovl", r.x + 4, r.y + 5 + 32, 16);
		else blit_icon(cr, "burnovl", r.x + 4, r.y + 9, 9);
	}
	if (tint) {
		cairo_pattern_t *g = cairo_pop_group(cr);
		cairo_set_source(cr, g); cairo_paint(cr);
		cairo_push_group(cr); ui_set_highlight(cr); cairo_mask(cr, g); cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, 0.5);
		cairo_pattern_destroy(g);
	}
	if (ghost) { cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, 0.5); }
	if (editing) {
		rrect(cr, nm.x + 0.5, nm.y + 0.5, nm.w, nm.h - 1 < 14 ? 18 : nm.h - 1, 2);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.35, 0.55, 0.80); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		int tw = ui_text_width(ui_font, rn_buf);
		double ty = nm.y + (nm.h - 18) / 2.0 + 2, tx = nm.x + 3;
		if (rn_sel) { char pre[256]; snprintf(pre, sizeof pre, "%.*s", (int)rn_sel_end, rn_buf); int sw = ui_text_width(ui_font, pre); cairo_set_source_rgb(cr, 0.20, 0.45, 0.80); cairo_rectangle(cr, tx, ty + 1, sw + 1, 16); cairo_fill(cr);
			ui_text(cr, ui_font, pre, tx, ty, sw + 4, 0, 1, 1, 1, 1, false);
			ui_text(cr, ui_font, rn_buf + rn_sel_end, tx + sw, ty, nm.w - 8 - sw, 0, 0, 0, 0, 1, false); }
		else { char pre[256]; snprintf(pre, sizeof pre, "%.*s", (int)fmin(rn_caret, strlen(rn_buf)), rn_buf); int cw = ui_text_width(ui_font, pre); (void)tw;
			ui_text(cr, ui_font, rn_buf, tx, ty, nm.w - 8, 0, 0, 0, 0, 1, false); cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, tx + 1 + fmin(cw, nm.w - 8), ty + 1, 1, 16); cairo_fill(cr); }
	} else if (icon_mode) item_name(cr, shown_name(e), nm.x, nm.y, nm.w, 1, e->sel);
	else if (view_mode == V_DETAILS || view_mode == V_SMALL || view_mode == V_LIST) item_name(cr, shown_name(e), nm.x + 2, nm.y + 2, nm.w, 0, e->sel);
	else item_name(cr, shown_name(e), nm.x, nm.y, nm.w, 0, e->sel);
	if (view_mode == V_TILES) {
		if (printers) { struct prninfo *pi = prn_of(e->orig ? e->orig : ""); char jb[16]; snprintf(jb, sizeof jb, "%d", pi ? pi->jobs : 0); ui_text(cr, ui_font, jb, r.x + 56, r.y + 22, r.w - 62, 0, 0.35, 0.35, 0.35, 1, false); ui_text(cr, ui_font, e->type, r.x + 56, r.y + 38, r.w - 62, 0, 0.35, 0.35, 0.35, 1, false); }
		else { ui_text(cr, ui_font, e->type ? e->type : "", r.x + 56, r.y + 22, r.w - 62, 0, 0.35, 0.35, 0.35, 1, false);
		if (!e->dir) { char b[64]; ui_text(cr, ui_font, fmt_size(e->size, b, sizeof b), r.x + 56, r.y + 38, r.w - 62, 0, 0.35, 0.35, 0.35, 1, false); } }
	}
	if (view_mode == V_DETAILS && bn_view_dev()) {           /* a disc's waiting files: Size, Type, Date modified, Location */
		double cx = r.x + col_w[0];
		char buf[PATH_MAX];
		if (col_show[1] && !e->dir) ui_text(cr, ui_font, fmt_size(e->size, buf, sizeof buf), cx + 2, r.y + 2, col_w[1] - 8, 2, 0.25, 0.25, 0.25, 1, false);
		cx += CW(1);
		if (col_show[2]) ui_text(cr, ui_font, e->type ? e->type : "", cx + 6, r.y + 2, col_w[2] - 10, 0, 0.25, 0.25, 0.25, 1, false);
		cx += CW(2);
		struct tm tm; localtime_r(&e->mtime, &tm); strftime(buf, sizeof buf, "%x %H:%M", &tm);
		if (col_show[3]) ui_text(cr, ui_font, buf, cx + 6, r.y + 2, col_w[3] - 10, 0, 0.25, 0.25, 0.25, 1, false);
		cx += CW(3);
		if (col_show[4]) { bn_location(e->path, buf, sizeof buf); ui_text(cr, ui_font, buf, cx + 6, r.y + 2, fmax(col_w[4], LIST_R - cx) - 10, 0, 0.25, 0.25, 0.25, 1, false); }
		return;
	}
	if (view_mode == V_DETAILS) {
		double cx = r.x + col_w[0];
		char buf[64];
		struct tm tm; localtime_r(&e->mtime, &tm);
		strftime(buf, sizeof buf, "%x %H:%M", &tm);
		if (printers) { struct prninfo *pi = prn_of(e->orig ? e->orig : ""); snprintf(buf, sizeof buf, "%d", pi ? pi->jobs : 0); }
		if (in_trash()) { struct tm td; localtime_r(&e->deleted, &td); strftime(buf, sizeof buf, "%x %H:%M", &td); if (col_show[1]) ui_text(cr, ui_font, e->orig ? e->orig : "", cx + 6, r.y + 2, col_w[1] - 10, 0, 0.25, 0.25, 0.25, 1, false); }
		if (pic_folder) { time_t tk = entry_taken(e); localtime_r(&tk, &tm); strftime(buf, sizeof buf, "%x %H:%M", &tm); }
		if (col_show[1] && !in_trash()) ui_text(cr, ui_font, buf, cx + 6, r.y + 2, col_w[1] - 10, 0, 0.25, 0.25, 0.25, 1, false);
		cx += CW(1);
		if (col_show[2] && in_trash()) ui_text(cr, ui_font, buf, cx + 6, r.y + 2, col_w[2] - 10, 0, 0.25, 0.25, 0.25, 1, false);
		if (col_show[2] && !pic_folder && !in_trash()) ui_text(cr, ui_font, e->type ? e->type : "", cx + 6, r.y + 2, col_w[2] - 10, 0, 0.25, 0.25, 0.25, 1, false);
		cx += CW(2);
		if (printers) { struct prninfo *pi = prn_of(e->orig ? e->orig : "");     /* Comments, Location */
			if (pi && col_show[3]) ui_text(cr, ui_font, pi->comment, cx + 6, r.y + 2, col_w[3] - 10, 0, 0.25, 0.25, 0.25, 1, false);
			if (pi && col_show[4]) ui_text(cr, ui_font, pi->location, cx + CW(3) + 6, r.y + 2, col_w[4] - 10, 0, 0.25, 0.25, 0.25, 1, false);
			if (pi && col_show[5]) ui_text(cr, ui_font, pi->model, cx + CW(3) + CW(4) + 6, r.y + 2, fmax(col_w[5], LIST_R - (cx + CW(3) + CW(4))) - 10, 0, 0.25, 0.25, 0.25, 1, false);
		} else
		if (col_show[3] && !e->dir) ui_text(cr, ui_font, fmt_size(e->size, buf, sizeof buf), cx + 2, r.y + 2, col_w[3] - 8, 2, 0.25, 0.25, 0.25, 1, false);
		cx += CW(3);
		if (col_show[4] && in_trash()) ui_text(cr, ui_font, e->type ? e->type : "", cx + 6, r.y + 2, col_w[4] - 10, 0, 0.25, 0.25, 0.25, 1, false);
	}
}

/* ---- the Computer folder, as Vista draws it: drives in groups, each with its free-space bar ---- */

/* sizes as Vista writes them in this view: three significant digits ("9.65 GB", "24.9 GB", "369 GB", "1.81 TB") */
static void fmt3(double b, char *out, size_t n) {
	static const char *u[] = { "bytes", "KB", "MB", "GB", "TB", "PB" };
	int k = 0; while (b >= 1000 && k < 5) { b /= 1024; k++; }
	if (k == 0) snprintf(out, n, "%.0f %s", b, u[0]);
	else snprintf(out, n, b < 10 ? "%.2f %s" : b < 100 ? "%.1f %s" : "%.0f %s", b, u[k]);
}
/* the drive's free-space bar, pixel for pixel from the VM: 13 rows, a grey frame, and a fill that is glossy teal and darkens towards its ends */
static void draw_space_bar(cairo_t *cr, double x, double y, double w, double used, bool red) {
	if (ui_classic()) {                                                  /* classic: the selection colour in a sunken box (the VM) */
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x, y, w, 13); cairo_fill(cr);
		double fw = floor((w - 2) * used);
		if (red) cairo_set_source_rgb(cr, 0.8, 0, 0); else ui_set_highlight(cr);
		cairo_rectangle(cr, x + 1, y + 1, fw, 11); cairo_fill(cr);
		ui_classic_edge(cr, x, y, w, 13, 2, false);
		return;
	}
	static const int cen[11][3] = { {96,217,246}, {119,226,248}, {113,222,244}, {97,212,235}, {88,207,229}, {86,206,228}, {1,149,174}, {3,152,177}, {6,156,179}, {10,159,181}, {15,136,165} };
	static const int edg[11][3] = { {63,190,226}, {63,192,229}, {58,184,220}, {52,174,212}, {46,164,200}, {45,162,198}, {1,83,109}, {1,87,115}, {2,90,122}, {3,94,129}, {12,100,135} };
	#define RGB255(a, b, c) ((a) / 255.0), ((b) / 255.0), ((c) / 255.0)
	cairo_set_source_rgb(cr, RGB255(178, 178, 178)); cairo_rectangle(cr, x, y, w, 1); cairo_fill(cr);              /* top edge */
	cairo_set_source_rgb(cr, RGB255(140, 140, 140)); cairo_rectangle(cr, x, y + 12, w, 1); cairo_fill(cr);         /* bottom edge */
	cairo_set_source_rgb(cr, RGB255(161, 161, 161)); cairo_rectangle(cr, x, y + 1, 1, 11); cairo_rectangle(cr, x + w - 1, y + 1, 1, 11); cairo_fill(cr);
	for (int r = 0; r < 11; r++) {                                                                                  /* the empty part */
		int v = r == 0 ? 243 : r == 10 ? 234 : 251;
		cairo_set_source_rgb(cr, RGB255(v, v, v)); cairo_rectangle(cr, x + 1, y + 1 + r, w - 2, 1); cairo_fill(cr);
	}
	double fw = floor((w - 2) * used);
	if (fw < 1) return;
	for (int r = 0; r < 11; r++) {
		for (double px_ = 0; px_ < fw; px_++) {
			double t = fw > 1 ? px_ / (fw - 1) : 0.5, b = pow(sin(M_PI * (0.04 + 0.92 * t)), 1.4);
			double cr_ = edg[r][0] + (cen[r][0] - edg[r][0]) * b, cg = edg[r][1] + (cen[r][1] - edg[r][1]) * b, cb = edg[r][2] + (cen[r][2] - edg[r][2]) * b;
			if (red) { cr_ = fmin(255, cr_ * 2.2 + 40); cg *= 0.35; cb *= 0.35; }
			cairo_set_source_rgb(cr, cr_ / 255.0, cg / 255.0, cb / 255.0); cairo_rectangle(cr, x + 1 + px_, y + 1 + r, 1, 1); cairo_fill(cr);
		}
	}
	#undef RGB255
}
/* a group heading in the classic schemes (measured in the VM): bold black, a rule under it fading from the caption blue to
   white over about 300 px, and an 11x11 box with a minus (plus when collapsed) at the right */
static void classic_group_head(cairo_t *cr, const char *title, double x, double y, double w, bool open) {
	ui_text(cr, ui_font_bold, title, x, y, w - 30, 0, 0, 0, 0, 1, false);
	double lw = fmin(320, w - 20);
	cairo_pattern_t *g = cairo_pattern_create_linear(x, 0, x + lw, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, 16 / 255.0, 132 / 255.0, 208 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 1, 1, 1);
	cairo_set_source(cr, g); cairo_rectangle(cr, x - 4, y + 19, lw, 1); cairo_fill(cr); cairo_pattern_destroy(g);
	double bx = x + w - 26, by = y + 2;
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, bx + 0.5, by + 0.5, 10, 10); cairo_stroke(cr);
	cairo_rectangle(cr, bx + 3, by + 5, 5, 1); if (!open) cairo_rectangle(cr, bx + 5, by + 3, 1, 5); cairo_fill(cr);
}
static void draw_computer_list(cairo_t *cr) {
	double hy = TOP_H + CB_H, x0 = NAV_W + 2, W = LIST_R - x0;
	if (ui_classic()) cairo_set_source_rgb(cr, 1, 1, 1); else cairo_set_source_rgb(cr, 252 / 255.0, 252 / 255.0, 252 / 255.0); cairo_rectangle(cr, x0, hy, W, G.h - hy - DET_H); cairo_fill(cr);
	/* the column header row */
	static const char *cn[4] = { "Name", "Type", "Total Size", "Free Space" };
	double hx = x0;
	for (int c = 0; c < 4; c++) {
		double w = cc_w[c]; bool sorted = c == cc_sort, hot = px >= hx && px < hx + w && py >= hy && py < hy + HDR_H;
		if (ui_classic()) ui_button_frame(cr, hx, hy, w, HDR_H, 0);   /* classic: raised header buttons */
		else {
		cairo_pattern_t *g = cairo_pattern_create_linear(0, hy, 0, hy + HDR_H);
		if (sorted) { cairo_pattern_add_color_stop_rgb(g, 0, 225 / 255.0, 241 / 255.0, 249 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 214 / 255.0, 234 / 255.0, 247 / 255.0); }
		else if (hot) { cairo_pattern_add_color_stop_rgb(g, 0, 235 / 255.0, 245 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 222 / 255.0, 237 / 255.0, 250 / 255.0); }
		else { cairo_pattern_add_color_stop_rgb(g, 0, 252 / 255.0, 252 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 241 / 255.0, 242 / 255.0, 244 / 255.0); }
		cairo_set_source(cr, g); cairo_rectangle(cr, hx, hy, w, HDR_H - 1); cairo_fill(cr); cairo_pattern_destroy(g);
		if (sorted) { cairo_set_source_rgb(cr, 0.62, 0.80, 0.93); cairo_rectangle(cr, hx, hy + HDR_H - 2, w, 1); cairo_fill(cr); }
		}
		ui_text(cr, ui_font, cn[c], hx + 6, hy + 3, w - 10, 0, 0, 0, 0, 1, false);
		if (sorted) {
			cairo_set_source_rgb(cr, 0.42, 0.55, 0.72); double ax = hx + w / 2;
			cairo_new_path(cr);
			if (cc_asc) { cairo_move_to(cr, ax - 3, hy + 4); cairo_line_to(cr, ax, hy + 1); cairo_line_to(cr, ax + 3, hy + 4); }
			else { cairo_move_to(cr, ax - 3, hy + 2); cairo_line_to(cr, ax, hy + 5); cairo_line_to(cr, ax + 3, hy + 2); }
			cairo_stroke(cr);
		}
		if (!ui_classic()) { cairo_set_source_rgb(cr, 229 / 255.0, 229 / 255.0, 229 / 255.0); cairo_rectangle(cr, hx + w - 1, hy + 2, 1, HDR_H - 5); cairo_fill(cr); }
		hx += w;
	}
	if (ui_classic() && hx < x0 + W) ui_button_frame(cr, hx, hy, x0 + W - hx, HDR_H, 0);   /* classic: the empty rest of the header is a button too */
	if (!ui_classic()) { cairo_set_source_rgb(cr, 213 / 255.0, 213 / 255.0, 213 / 255.0); cairo_rectangle(cr, x0, hy + HDR_H - 1, W, 1); cairo_fill(cr); }
	cairo_save(cr); cairo_rectangle(cr, x0, hy + HDR_H, W, G.h - hy - HDR_H - DET_H); cairo_clip(cr);
	double y = hy + HDR_H + 4;
	int counts[40] = { 0 }; for (int i = 0; i < n_drives; i++) counts[drives[i].group < 40 ? drives[i].group : 39]++;
	for (int gi = 0; gi < n_groups && gi < 40; gi++) {
		if (!counts[gi]) { group_r[gi] = (struct rect){ 0, 0, 0, 0 }; continue; }
		if (cgroup_mode == 0) { group_r[gi] = (struct rect){ 0, 0, 0, 0 }; goto items; }
		char title[96]; snprintf(title, sizeof title, "%s (%d)", gtitles[gi], counts[gi]);
		int tw = ui_text_width(ui_font, title);
		if (ui_classic()) classic_group_head(cr, title, x0 + 12, y, W - 8, group_open[gi]);
		else {
		ui_text(cr, ui_font, title, x0 + 12, y, tw + 4, 0, HDG, 1, false);
		cairo_set_source_rgb(cr, 0.72, 0.80, 0.92); cairo_rectangle(cr, x0 + 18 + tw, y + 8, W - 50 - tw, 1); cairo_fill(cr);        /* the rule after the title */
		double ax = x0 + W - 16, ay = y + 8;                                                                                        /* the collapse chevron */
		cairo_set_source_rgb(cr, 0.0, 0.25, 0.65); cairo_set_line_width(cr, 2);
		cairo_new_path(cr);
		if (group_open[gi]) { cairo_move_to(cr, ax - 4, ay + 2); cairo_line_to(cr, ax, ay - 2); cairo_line_to(cr, ax + 4, ay + 2); }
		else { cairo_move_to(cr, ax - 4, ay - 2); cairo_line_to(cr, ax, ay + 2); cairo_line_to(cr, ax + 4, ay - 2); }
		cairo_stroke(cr);
		}
		group_r[gi] = (struct rect){ x0, y - 2, W, 22 };
		y += 26;
		if (!group_open[gi]) { for (int i = 0; i < n_drives; i++) if (drives[i].group == gi) drive_r[i] = (struct rect){ 0, 0, 0, 0 }; continue; }
		items:
		for (int i = 0; i < n_drives; i++) {
			struct drive *d = &drives[i];
			if (d->group != gi) continue;
			double ih = 54;
			drive_r[i] = (struct rect){ x0 + 6, y - 2, W - 12, ih + 4 };
			bool xc = ui_classic(), dsel = i == drive_sel;
			if ((dsel || i == drive_hot) && !xc) ui_glass_hover(cr, drive_r[i].x, drive_r[i].y, drive_r[i].w, drive_r[i].h, 3, dsel ? 1 : 0);

			if (xc && dsel) {                                                       /* classic: the icon tinted with the selection colour */
				cairo_push_group(cr); blit_icon(cr, d->icon, x0 + 8, y, 48); cairo_pattern_t *g = cairo_pop_group(cr);
				cairo_set_source(cr, g); cairo_paint(cr);
				cairo_push_group(cr); ui_set_highlight(cr); cairo_mask(cr, g); cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, 0.5);
				cairo_pattern_destroy(g);
			} else blit_icon(cr, d->icon, x0 + 8, y, 48);
			if (d->locked) blit_icon(cr, "lock", x0 + 8, y + 32, 16);              /* an encrypted volume, still locked */
			double tx = x0 + 62;
			item_name(cr, d->name, tx, y + 2, W - 80, 0, xc && dsel);
			if (d->nosize) { y += ih + 8; continue; }                              /* not mounted (or no card): Vista shows the name alone */
			char a[48], b[48], line[128];
			if (strcmp(d->type, "CD Drive") || !strncmp(d->mount, "burn:", 5)) {      /* the free-space bar (a blank disc has one too) */
				double used = d->total > 0 ? (d->total - d->avail) / d->total : 0;
				draw_space_bar(cr, tx, y + 19, 156, used, used > 0.9);
			}
			fmt3(d->avail, a, sizeof a); fmt3(d->total, b, sizeof b);
			snprintf(line, sizeof line, "%s free of %s", a, b);
			if (xc && dsel) item_name(cr, line, tx, y + 35, W - 80, 0, true);
			else ui_text(cr, ui_font, line, tx, y + 35, W - 80, 0, 0.45, 0.45, 0.50, 1, false);
			y += ih + 8;
		}
	}
	cairo_restore(cr);
}

static void draw_drive_details(cairo_t *cr, double y, struct drive *d) {
	blit_icon(cr, d->icon, 14, y + 10, 48);
	if (d->locked) blit_icon(cr, "lock", 14, y + 42, 16);
	if (d->nosize) { ui_text(cr, ui_font, d->name, 84, y + 8, 300, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, d->type, 84, y + 26, 300, 0, 0.45, 0.45, 0.50, 1, false); return; }
	char a[48], b[48]; fmt3(d->avail, a, sizeof a); fmt3(d->total, b, sizeof b);
	ui_text(cr, ui_font, d->name, 84, y + 8, 220, 0, 0, 0, 0, 1, false);
	double o = fmax(0, 84 + fmin(220, ui_text_width(ui_font, d->name)) + 10 - (233 - 93 + 93 - ui_text_width(ui_font, "Space used:")));   /* a long name pushes the fields right */
	ui_text(cr, ui_font, "Space used:", 140 + o, y + 8, 93, 2, 0.45, 0.45, 0.50, 1, false);
	draw_space_bar(cr, 239 + o, y + 8, 132, d->total > 0 ? (d->total - d->avail) / d->total : 0, false);
	ui_text(cr, ui_font, "File system:", 380 + o, y + 8, 80, 2, 0.45, 0.45, 0.50, 1, false);
	char fs[24]; snprintf(fs, sizeof fs, "%s", d->fs); for (char *c = fs; *c; c++) *c = toupper((unsigned char)*c);
	ui_text(cr, ui_font, fs, 466 + o, y + 8, 100, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Space free:", 140 + o, y + 26, 93, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, a, 239 + o, y + 26, 150, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Total size:", 140 + o, y + 44, 93, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, b, 239 + o, y + 44, 150, 0, 0, 0, 0, 1, false);
}
static void draw_computer_details(cairo_t *cr, double y) {
	if (drive_sel >= 0 && drive_sel < n_drives) { draw_drive_details(cr, y, &drives[drive_sel]); return; }
	blit_icon(cr, "computer", 2, y + 3, 64);
	char mem[32]; snprintf(mem, sizeof mem, "%.2f GB", pc_mem);
	const char *lab[3] = { "", "Processor:", "Memory:" };
	ui_text(cr, ui_font, pc_host, 82, y + 8, 120, 0, 0, 0, 0, 1, false);
	int hw = ui_text_width(ui_font, pc_host);
	ui_text(cr, ui_font, "Workgroup:", 82 + hw + 8, y + 8, 80, 0, 0.45, 0.45, 0.50, 1, false);
	ui_text(cr, ui_font, "WORKGROUP", 82 + hw + 8 + 70, y + 8, 100, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, lab[1], 82, y + 25, 78, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, pc_cpu, 168, y + 25, G.w - 190, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, lab[2], 82, y + 42, 78, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, mem, 168, y + 42, 120, 0, 0, 0, 0, 1, false);
}

static void computer_open(int i) { if (i >= 0 && i < n_drives) nav_to(drives[i].mount, true); }
static bool computer_press(double x, double y, uint32_t t) {
	for (int gi = 0; gi < n_groups && gi < 40; gi++) if (group_r[gi].w > 0 && x >= group_r[gi].x && x < group_r[gi].x + group_r[gi].w && y >= group_r[gi].y && y < group_r[gi].y + group_r[gi].h) { group_open[gi] = !group_open[gi]; return true; }
	static uint32_t last_t; static int last_i = -1;
	for (int i = 0; i < n_drives; i++) if (drive_r[i].w > 0 && inr(drive_r[i], x, y)) {
		bool dbl = last_i == i && (t == 0 || t - last_t < (uint32_t)ui_double_click_ms());
		drive_sel = i; last_i = i; last_t = t;
		if (dbl) { last_i = -1; computer_open(i); }
		return true;
	}
	drive_sel = -1; last_i = -1; return true;
}

static void draw_list(cairo_t *cr) {
	if (computer) { draw_computer_list(cr); return; }
	struct rect L = list_rect();
	double hy = TOP_H + CB_H;
	if (ui_classic()) cairo_set_source_rgb(cr, 1, 1, 1); else cairo_set_source_rgb(cr, 252 / 255.0, 252 / 255.0, 252 / 255.0); cairo_rectangle(cr, NAV_W + 2, hy, LIST_R - NAV_W - 2, G.h - hy - DET_H); cairo_fill(cr);
	bool sb = need_sb();
	double right = LIST_R - (sb && view_mode != V_LIST ? SB_W : 0);
	/* column headers: in Details they size the columns; in the other views they only sort */
	double x = NAV_W + 2;
	for (int c = 0; c < NCOLS; c++) {
		if (!col_show[c]) continue;
		double w = c == LASTC ? fmax(col_w[c], right - x) : col_w[c];
		bool sorted = hdr_sortable(c) && hdr_sort(c) == sort_col, hot = hover_hdr == c;
		if (ui_classic()) ui_button_frame(cr, x, hy, w, HDR_H, 0);   /* classic: raised header buttons */
		else {
		cairo_pattern_t *g = cairo_pattern_create_linear(0, hy, 0, hy + HDR_H);
		if (sorted) { cairo_pattern_add_color_stop_rgb(g, 0, 225 / 255.0, 241 / 255.0, 249 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 214 / 255.0, 234 / 255.0, 247 / 255.0); }
		else if (hot) { cairo_pattern_add_color_stop_rgb(g, 0, 235 / 255.0, 245 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 222 / 255.0, 237 / 255.0, 250 / 255.0); }
		else { cairo_pattern_add_color_stop_rgb(g, 0, 252 / 255.0, 252 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 241 / 255.0, 242 / 255.0, 244 / 255.0); }
		cairo_set_source(cr, g); cairo_rectangle(cr, x, hy, w, HDR_H - 1); cairo_fill(cr); cairo_pattern_destroy(g);
		if (sorted) { cairo_set_source_rgb(cr, 0.62, 0.80, 0.93); cairo_rectangle(cr, x, hy + HDR_H - 2, w, 1); cairo_fill(cr); }
		}
		if (!ui_classic()) { cairo_set_source_rgb(cr, 229 / 255.0, 229 / 255.0, 229 / 255.0); cairo_rectangle(cr, x + w - 1, hy + 2, 1, HDR_H - 5); cairo_fill(cr); }
		ui_text(cr, ui_font, CNAME(c), x + 6, hy + 3, w - 12, 0, 0, 0, 0, 1, false);
		if (sorted) {
			cairo_set_source_rgb(cr, 0.42, 0.55, 0.72);
			double ax = x + w / 2;
			if (sort_asc) { cairo_move_to(cr, ax - 3, hy + 4); cairo_line_to(cr, ax + 3, hy + 4); cairo_line_to(cr, ax, hy + 1); }
			else { cairo_move_to(cr, ax - 3, hy + 2); cairo_line_to(cr, ax + 3, hy + 2); cairo_line_to(cr, ax, hy + 5); }
			cairo_close_path(cr); cairo_fill(cr);
		}
		x += w;
	}
	if (ui_classic() && x < LIST_R) ui_button_frame(cr, x, hy, LIST_R - x, HDR_H, 0);
	if (!ui_classic()) { cairo_set_source_rgb(cr, 213 / 255.0, 213 / 255.0, 213 / 255.0); cairo_rectangle(cr, NAV_W + 2, hy + HDR_H - 1, LIST_R - NAV_W - 2, 1); cairo_fill(cr); }
	/* the items */
	cairo_save(cr);
	cairo_rectangle(cr, L.x, L.y, right - L.x, L.h - (view_mode == V_LIST && sb ? SB_W : 0)); cairo_clip(cr);
	if (!n_vis) ui_text(cr, ui_font, status_msg[0] ? status_msg : search[0] ? "No items match your search." : bn_view_dev() ? "Drag files to this folder to add them to the disc." : "This folder is empty.", L.x, L.y + 12, right - L.x, 1, 0.15, 0.15, 0.15, 1, false);        /* centred, as in Vista */
	cairo_translate(cr, L.x - scroll_x, L.y - scroll_y);
	for (int gi = 0; gi < n_glay; gi++) {                                     /* group headers */
		struct grp_lay *g = &glay[gi];
		if (g->r.y + g->r.h < scroll_y || g->r.y > scroll_y + L.h) continue;
		char cnt[24]; snprintf(cnt, sizeof cnt, "(%d)", g->count);
		int tw = ui_text_width(ui_font_bold, g->label), cwid = ui_text_width(ui_font, cnt);
		if (ui_classic()) { char t[300]; snprintf(t, sizeof t, "%s %s", g->label, cnt); classic_group_head(cr, t, PADX + 2, g->r.y + 8, right - L.x - PADX, true); continue; }
		ui_text(cr, ui_font_bold, g->label, PADX + 2, g->r.y + 8, right - L.x - 20, 0, HDG, 1, false);
		ui_text(cr, ui_font, cnt, PADX + 8 + tw, g->r.y + 8, 60, 0, 0.45, 0.45, 0.45, 1, false);
		cairo_set_source_rgb(cr, 0.80, 0.85, 0.92); cairo_rectangle(cr, PADX + 16 + tw + cwid, g->r.y + 17, fmax(0, right - L.x - (PADX + 16 + tw + cwid) - 14), 1); cairo_fill(cr);
	}
	for (int v = 0; v < n_vis; v++) {
		struct rect r = lay[v].r;
		if (r.y + r.h < scroll_y || r.y > scroll_y + L.h || r.x + r.w < scroll_x || r.x > scroll_x + L.w) continue;
		draw_item(cr, &ents[vis[v]], r, v);
	}
	if (band) {
		double x0 = fmin(band_x0, band_x1), y0 = fmin(band_y0, band_y1), w = fabs(band_x1 - band_x0), h = fabs(band_y1 - band_y0);
		cairo_set_source_rgba(cr, 0.35, 0.60, 0.95, 0.25); cairo_rectangle(cr, x0, y0, w, h); cairo_fill(cr);
		cairo_set_source_rgba(cr, 0.20, 0.45, 0.85, 0.85); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x0 + 0.5, y0 + 0.5, w, h); cairo_stroke(cr);
	}
	cairo_restore(cr);
	if (view_mode == V_DETAILS) {                                             /* faint column dividers down the list */
		x = NAV_W + 2;
		for (int c = 0; c < 4; c++) { x += CW(c); cairo_set_source_rgba(cr, 240 / 255.0, 240 / 255.0, 240 / 255.0, 0.8); cairo_rectangle(cr, x - 1, L.y, 1, L.h); cairo_fill(cr); }
	}
	if (sb) {
		struct rect s = sb_rect();
		if (view_mode == V_LIST) {
			cairo_save(cr);
			cairo_translate(cr, s.x, s.y + SB_W); cairo_rotate(cr, -M_PI / 2);                   /* the vertical bar, turned on its side */
			ui_scrollbar_v(cr, 0, 0, s.w, sb_thumb_pos(), sb_thumb(), false);
			cairo_restore(cr);
		} else ui_scrollbar_v(cr, s.x, s.y, s.h, sb_thumb_pos(), sb_thumb(), false);
	}
}

static int n_selected(void);
static struct entry *only_selected(void);
/* the Preview pane: a picture, the start of a text file, or the big icon of whatever is selected */
static void draw_preview(cairo_t *cr) {
	if (!prev_pane) return;
	double x = LIST_R, y = TOP_H + CB_H, w = PREV_W, h = G.h - y - DET_H;
	cairo_set_source_rgb(cr, 252 / 255.0, 252 / 255.0, 252 / 255.0); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
	cairo_set_source_rgb(cr, 167 / 255.0, 186 / 255.0, 197 / 255.0); cairo_rectangle(cr, x, y, 1, h); cairo_fill(cr);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 1, y, 1, h); cairo_fill(cr);
	cairo_save(cr); cairo_rectangle(cr, x + 2, y, w - 2, h); cairo_clip(cr);
	int ns = n_selected();
	struct entry *e = only_selected();
	if (ns == 0) ui_text(cr, ui_font, "Select a file to preview.", x + 10, y + h / 2 - 8, w - 20, 1, 0.45, 0.45, 0.45, 1, false);
	else if (ns > 1) { char b[48]; snprintf(b, sizeof b, "%d items selected", ns); ui_text(cr, ui_font, b, x + 10, y + h / 2 - 8, w - 20, 1, 0.35, 0.35, 0.35, 1, false); }
	else if (e) {
		bool done = false;
		if (!e->dir && !strcmp(e->icon, "image")) {
			cairo_surface_t *t = thumb_get(e);
			if (t) {
				double sw = cairo_image_surface_get_width(t), sh = cairo_image_surface_get_height(t), k = fmin((w - 28) / sw, (h - 40) / sh);
				if (k > 1.6) k = 1.6;                                             /* the thumbnail is at most 256 px: do not stretch it far */
				cairo_save(cr); cairo_translate(cr, x + (w - sw * k) / 2, y + 14 + (h - 40 - sh * k) / 2); cairo_scale(cr, k, k);
				cairo_set_source_surface(cr, t, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr);
				done = true;
			}
		} else if (!e->dir && !strcmp(e->icon, "text") && e->size < 2 * 1024 * 1024) {
			static char *lines[40], *cached_path; static int n_lines;
			if (!cached_path || strcmp(cached_path, e->path)) {
				for (int i = 0; i < n_lines; i++) g_free(lines[i]);
				n_lines = 0; g_free(cached_path); cached_path = g_strdup(e->path);
				FILE *f = fopen(e->path, "r");
				char buf[256];
				while (f && n_lines < 40 && fgets(buf, sizeof buf, f)) { buf[strcspn(buf, "\r\n")] = 0; lines[n_lines++] = g_strdup(buf); }
				if (f) fclose(f);
			}
			for (int i = 0; i < n_lines && 14 + i * 16 < h - 20; i++) ui_text(cr, ui_font, lines[i], x + 12, y + 12 + i * 16, w - 24, 0, 0.15, 0.15, 0.15, 1, false);
			done = true;
		}
		if (!done) {
			blit_icon(cr, e->icon, x + (w - 96) / 2.0, y + h / 2 - 90, 96);
			ui_text(cr, ui_font_bold, shown_name(e), x + 10, y + h / 2 + 22, w - 20, 1, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, e->type ? e->type : "", x + 10, y + h / 2 + 42, w - 20, 1, 0.4, 0.4, 0.4, 1, false);
		}
	}
	cairo_restore(cr);
}

static void draw_chooser(cairo_t *cr);
/* the details pane: the shell's own horizontal gradient (shellstyle.dll), the top shadow (aero.msstyles) and the ribbons
   (measured on the VM); the classic schemes paint it plain face */
static void det_bg(cairo_t *cr, double y) {
	if (ui_classic()) { ui_set_face(cr); cairo_rectangle(cr, 0, y, G.w, DET_H); cairo_fill(cr); return; }
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, G.w, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, 244 / 255.0, 252 / 255.0, 1); cairo_pattern_add_color_stop_rgb(g, 0.5, 236 / 255.0, 251 / 255.0, 254 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 187 / 255.0, 217 / 255.0, 240 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, y, G.w, DET_H); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_surface_t *sh = icon("paneshadow", 0);
	if (sh) { cairo_save(cr); cairo_rectangle(cr, 0, y, G.w, DET_H); cairo_clip(cr); cairo_translate(cr, 0, y); cairo_scale(cr, G.w / (double)cairo_image_surface_get_width(sh), 1); cairo_set_source_surface(cr, sh, 0, 0); cairo_paint(cr); cairo_restore(cr); }
	cairo_surface_t *sw = icon("swoosh", 0);
	if (sw) { cairo_save(cr); cairo_rectangle(cr, 0, y, G.w, DET_H); cairo_clip(cr); cairo_set_source_surface(cr, sw, G.w - cairo_image_surface_get_width(sw), y); cairo_paint(cr); cairo_restore(cr); }
}
static void draw_details(cairo_t *cr) {
	if (chooser) { draw_chooser(cr); return; }
	if (!det_pane) return;
	bool computer_pane = computer;
	double y = G.h - DET_H;
	det_bg(cr, y);
	if (computer_pane) { draw_computer_details(cr, y); return; }
	int ns = 0; struct entry *one = NULL;
	for (int i = 0; i < n_ents; i++) if (ents[i].sel) { ns++; one = &ents[i]; }
	if (ns == 1 && one && !one->dir && !strcmp(one->icon, "image")) {                  /* a picture: its thumbnail and properties, as Vista lays them out */
		cairo_surface_t *t = thumb_get(one);
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, 11, y + 8, 72, 54); cairo_fill(cr);
		if (t) { double sw = cairo_image_surface_get_width(t), sh = cairo_image_surface_get_height(t), k = fmin(70 / sw, 52 / sh); cairo_save(cr); cairo_translate(cr, 11 + (72 - sw * k) / 2, y + 8 + (54 - sh * k) / 2); cairo_scale(cr, k, k); cairo_set_source_surface(cr, t, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr); }
		char *bn = g_path_get_basename(one->name); char *dot = strrchr(bn, '.'); if (dot) *dot = 0;
		ui_text(cr, ui_font, bn, 106, y + 6, 130, 0, 0, 0, 0, 1, false); g_free(bn);
		ui_text(cr, ui_font, one->type ? one->type : "", 106, y + 24, 130, 0, 0.3, 0.3, 0.3, 1, false);
		gint iw = 0, ih = 0; char dm[48] = "";
		if (gdk_pixbuf_get_file_info(one->path, &iw, &ih)) snprintf(dm, sizeof dm, "%d x %d", iw, ih);
		ui_text(cr, ui_font, "Dimensions:", 106, y + 42, 70, 0, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, dm, 106 + 70, y + 42, 100, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "Tags:", 130, y + 6, 108, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, "Add a tag", 243, y + 6, 150, 0, 0.5, 0.5, 0.55, 1, false);
		ui_text(cr, ui_font, "Rating:", 130, y + 24, 108, 2, 0.45, 0.45, 0.50, 1, false);
		for (int k = 0; k < 5; k++) {                                                   /* five empty stars */
			double sx = 249 + k * 16, sy = y + 31; cairo_new_path(cr);
			for (int v = 0; v < 10; v++) { double a = -M_PI / 2 + v * M_PI / 5, rr = v % 2 ? 3.2 : 7; double px2 = sx + cos(a) * rr, py2 = sy + sin(a) * rr; if (v) cairo_line_to(cr, px2, py2); else cairo_move_to(cr, px2, py2); }
			cairo_close_path(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.65, 0.65, 0.68); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		}
		ui_text(cr, ui_font, "Authors:", 340, y + 6, 107, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, "Add an author", 454, y + 6, 150, 0, 0.5, 0.5, 0.55, 1, false);
		char dc[64]; time_t tk = entry_taken(one); struct tm tm; localtime_r(&tk, &tm); strftime(dc, sizeof dc, "%x %H:%M", &tm);
		ui_text(cr, ui_font, "Date created:", 340, y + 24, 107, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, dc, 454, y + 24, 150, 0, 0, 0, 0, 1, false);
		return;
	}
	if (ns == 1) {
		blit_icon(cr, one->icon, 2, y + 3, 64);
		ui_text(cr, ui_font_bold, shown_name(one), 82, y + 6, G.w - 110, 0, 0, 0, 0, 1, false);
		char b[96], t[64]; struct tm tm; localtime_r(&one->mtime, &tm); strftime(t, sizeof t, "%x %H:%M", &tm);
		snprintf(b, sizeof b, "%s", one->type ? one->type : "");
		ui_text(cr, ui_font, b, 82, y + 24, G.w - 110, 0, 0.3, 0.3, 0.3, 1, false);
		char sz[48] = "";
		if (!one->dir) fmt_size(one->size, sz, sizeof sz);
		char line[200]; snprintf(line, sizeof line, "Date modified: %s%s%s", t, one->dir ? "" : "    Size: ", sz);
		ui_text(cr, ui_font, line, 82, y + 40, G.w - 110, 0, 0.3, 0.3, 0.3, 1, false);
	} else {
		blit_icon(cr, folder_icon_for(cwd), 2, y + 3, 64);
		char b[64];
		if (ns > 1) snprintf(b, sizeof b, "%d items selected", ns);
		else snprintf(b, sizeof b, "%d item%s", n_vis, n_vis == 1 ? "" : "s");
		ui_text(cr, ui_font, b, 82, y + 6, G.w - 110, 0, 0, 0, 0, 1, false);
	}
}

static void dlg_draw(cairo_t *cr);
static bool confirm_mode, confirm_perm, confirm_started;
static bool dlgw_active(void);
static void dlgw_sync(void);
static bool props_mode;                                  /* this process is a Properties window */
static void draw_props_window(cairo_t *cr);
/* ---- the System window (Control Panel > System and Maintenance > System), laid out from the VM and from systemcpl.dll's own definition ---- */
static double sys_scroll;
static struct { char edition[96], kernel[96], cpu[128], ghz[24], mem[24], type[40], host[64]; } si;
struct syslink { struct rect r; int act; };
static struct syslink sys_links[12]; static int n_sys_links;
static void load_sysinfo(void) {
	char line[512];
	snprintf(si.edition, sizeof si.edition, "Linux");
	FILE *f = fopen("/etc/os-release", "r");
	while (f && fgets(line, sizeof line, f)) if (!strncmp(line, "PRETTY_NAME=", 12)) { char *v = line + 12; v[strcspn(v, "\n")] = 0; if (*v == '"' || *v == '\'') { v++; v[strlen(v) - 1] = 0; } snprintf(si.edition, sizeof si.edition, "%s", v); }
	if (f) fclose(f);
	struct utsname un; if (uname(&un) == 0) { snprintf(si.kernel, sizeof si.kernel, "Linux %s", un.release); snprintf(si.type, sizeof si.type, "%s-bit Operating System", strstr(un.machine, "64") ? "64" : "32"); }
	f = fopen("/proc/cpuinfo", "r");
	while (f && fgets(line, sizeof line, f)) if (!strncmp(line, "model name", 10)) { char *c = strchr(line, ':'); if (c) { c++; while (*c == ' ') c++; c[strcspn(c, "\n")] = 0; snprintf(si.cpu, sizeof si.cpu, "%s", c); } break; }
	if (f) fclose(f);
	f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq", "r");
	if (f) { double khz = 0; if (fscanf(f, "%lf", &khz) == 1) snprintf(si.ghz, sizeof si.ghz, "%.2f GHz", khz / 1e6); fclose(f); }
	f = fopen("/proc/meminfo", "r");
	while (f && fgets(line, sizeof line, f)) if (!strncmp(line, "MemTotal:", 9)) { snprintf(si.mem, sizeof si.mem, "%.2f GB", atof(line + 9) / 1048576.0); break; }
	if (f) fclose(f);
	snprintf(si.host, sizeof si.host, "%s", g_get_host_name());
}
enum { SYS_DEVMGR = 1, SYS_REMOTE, SYS_PROTECT, SYS_ADVANCED, SYS_UPDATE, SYS_SECURITY, SYS_PERF, SYS_CHANGE };
static void wc_activate(const char *cmd);
static void sys_activate(int act) {
	static const char *const dev[] = { "kinfocenter", "gnome-control-center about", NULL };
	static const char *const adv[] = { "systemsettings", "gnome-control-center", NULL };
	static const char *const perf[] = { "wayhorn-taskmgr", "gnome-system-monitor", NULL };
	switch (act) {
	case SYS_DEVMGR: try_launch(dev); break;
	case SYS_ADVANCED: case SYS_CHANGE: case SYS_REMOTE: case SYS_PROTECT: try_launch(adv); break;
	case SYS_UPDATE: wc_activate("wayhorn-explorer --update"); break;             /* Wayhorn's own Windows Update, as the Control Panel opens it */
	case SYS_SECURITY: wc_activate("wayhorn-explorer --firewall"); break;
	case SYS_PERF: try_launch(perf); break;
	}
}
static void sys_text(cairo_t *cr, const char *font, const char *t, double x, double y, double r, double g, double b) { ui_text(cr, font, t, x, y, 520, 0, r, g, b, 1, false); }
static void draw_nav_panel(cairo_t *cr, double top, double H);
static void draw_system(cairo_t *cr) {
	double W = G.w, H = G.h, top = TOP_H;
	n_sys_links = 0;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	/* the navigation panel: aero.msstyles' blue-to-green gradient with the shell32 ribbons as its watermark */
	draw_nav_panel(cr, top, H);
	ui_text(cr, ui_font, "Tasks", 28, top + 20, 150, 0, NAVH, 1, false);
	static const char *tasks[4] = { "Device Manager", "Remote settings", "System protection", "Advanced system settings" };
	for (int i = 0; i < 4; i++) {
		double y = top + 46 + i * 26;
		draw_icon(cr, "shield", 16, 8, y);
		bool hot = inr((struct rect){ 6, y - 2, 190, 22 }, px, py);
		ui_text(cr, ui_font, tasks[i], 29, y + 1, 165, 0, NAVL, 1, false);
		sys_links[n_sys_links++] = (struct syslink){ { 6, y - 2, 190, 22 }, SYS_DEVMGR + i };
	}
	ui_text(cr, ui_font, "See also", 28, H - 150 + 0, 150, 0, NAVH, 1, false);
	static const char *also[3] = { "Windows Update", "Security Center", "Performance" };
	for (int i = 0; i < 3; i++) {
		double y = H - 124 + i * 25; bool hot = inr((struct rect){ 6, y - 2, 190, 22 }, px, py);
		ui_text(cr, ui_font, also[i], 29, y, 165, 0, NAVL, 1, false);
		sys_links[n_sys_links++] = (struct syslink){ { 6, y - 2, 190, 22 }, SYS_UPDATE + i };
	}
	/* the content */
	cairo_save(cr); cairo_rectangle(cr, 200, top, W - 200, H - top); cairo_clip(cr);
	cairo_translate(cr, 0, -sys_scroll);
	const double X = 224;
	ui_text(cr, ui_classic() ? ui_font_bold : "Segoe UI 12", "View basic information about your computer", X, top + 22, 520, 0, HDG, 1, false);
	#define HEAD(t, yy) do { int hw = ui_text_width(ui_font, t); ui_text(cr, ui_font, t, X, top + (yy), hw + 6, 0, 0, 0, 0, 1, false); cairo_set_source_rgb(cr, 0.78, 0.78, 0.80); cairo_rectangle(cr, X + hw + 8, top + (yy) + 9, W - X - hw - 44, 1); cairo_fill(cr); } while (0)
	#define ROW(l, v, yy) do { ui_text(cr, ui_font, l, X + 20, top + (yy), 150, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, v, X + 170, top + (yy), 420, 0, 0, 0, 0, 1, false); } while (0)
	HEAD("Windows edition", 54);
	ui_text(cr, ui_font, si.edition, X + 20, top + 79, 420, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Wayhorn desktop, a Windows Vista style shell for Wayland", X + 20, top + 102, 420, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, si.kernel, X + 20, top + 125, 420, 0, 0, 0, 0, 1, false);
	cairo_surface_t *orb = icon("orb_big", 0);
	if (orb) { cairo_set_source_surface(cr, orb, 680 - 77.5, top + 152 - 76.5 - 0); cairo_paint(cr); }
	HEAD("System", 240);
	ui_text(cr, ui_font, "Rating:", X + 20, top + 265, 150, 0, 0, 0, 0, 1, false);
	{ cairo_surface_t *bd = icon("weibadge", 0); if (bd) { cairo_set_source_surface(cr, bd, X + 170, top + 258); cairo_paint(cr); } }
	ui_text(cr, ui_font, "Performance rating : Unrated", X + 206, top + 265, 300, 0, 0.0, 0.33, 0.8, 1, false);
	ROW("Processor:", si.cpu, 296); ui_text(cr, ui_font, si.ghz, 639, top + 296, 90, 0, 0, 0, 0, 1, false);
	ROW("Memory (RAM):", si.mem, 318); ROW("System type:", si.type, 340);
	HEAD("Computer name, domain, and workgroup settings", 372);
	ROW("Computer name:", si.host, 397); ROW("Full computer name:", si.host, 420); ROW("Computer description:", "", 443); ROW("Workgroup:", "WORKGROUP", 466);
	{ double ly = top + 397; draw_icon(cr, "shield", 16, 640, ly - 1); bool hot = inr((struct rect){ 640, ly - 2, 120, 20 }, px, py - 0);
	  ui_text(cr, ui_font, "Change settings", 662, ly, 110, 0, 0.0, hot ? 0.45 : 0.33, 0.8, 1, false);
	  sys_links[n_sys_links++] = (struct syslink){ { 640, ly - 2 - sys_scroll * 0 + 0, 130, 20 }, SYS_CHANGE }; }
	HEAD("Windows activation", 499);
	ui_text(cr, ui_font, "This copy is free software; no activation is needed.", X + 20, top + 524, 480, 0, 0, 0, 0, 1, false);
	#undef HEAD
	#undef ROW
	cairo_restore(cr);
	draw_top(cr);
}

/* ---- the Welcome Center (Vista's oobefldr.dll): a teal header with the computer's details, then groups of "get started" tasks ---- */
struct wtask { const char *icon, *title, *cmd; int group; };
static const struct wtask wtasks[] = {
	{ "computer", "View computer details", "@system", 0 },
	{ "transfer", "Transfer files and settings", "wayhorn-explorer ~", 0 },
	{ "users", "Add new users", "wayhorn-explorer --users", 0 },
	{ "internet", "Connect to the Internet", "wayhorn-cmd nmtui", 0 },
	{ "extras", "Windows Ultimate Extras", "xdg-open https://github.com", 0 },
	{ "basics", "What's new in Windows Vista", "xdg-open https://en.wikipedia.org/wiki/Features_new_to_Windows_Vista", 0 },
	{ "live", "Personalize Windows", "wayhorn-personalize", 0 },
	{ "mail", "Windows Vista Demos", "xdg-open https://en.wikipedia.org/wiki/Windows_Vista", 0 },
	{ "users", "Add a printer", "xdg-open http://localhost:631/printers/", 0 },
	{ "media", "Windows Media Center", "xdg-open https://kodi.tv", 0 },
	{ "basics", "Windows Basics", "xdg-open https://en.wikipedia.org/wiki/Windows_Vista", 0 },
	{ "protect", "Back Up and Restore Center", "wayhorn-explorer ~", 0 },
	{ "computer", "Control Panel", "wayhorn-explorer --controlpanel", 0 },
	{ "live", "Go online to learn about Windows Live", "xdg-open https://www.microsoft.com", 1 },
	{ "find", "Go online to find it fast with Windows Live", "xdg-open https://www.microsoft.com", 1 },
	{ "protect", "Go online to help protect your PC with Windows Live", "xdg-open https://www.microsoft.com", 1 },
	{ "market", "Go online to Windows Marketplace", "xdg-open https://www.microsoft.com", 1 },
	{ "live", "Go online to connect and share with Windows Live", "xdg-open https://www.microsoft.com", 1 },
	{ "media", "Sign up online for technical support", "xdg-open https://www.microsoft.com", 1 },
	{ "mail", "Register Windows online", "xdg-open https://www.microsoft.com", 1 },
};
#define N_WTASKS ((int)(sizeof wtasks / sizeof *wtasks))
static bool wc_open[2] = { true, true }, wc_all[2];
static double wc_scroll;
struct wchit { struct rect r; int kind, idx; };
static struct wchit wc_hits[64]; static int n_wc_hits;       /* kind: 0 task, 1 group chevron, 2 show-all link, 3 details link, 4 checkbox */
static bool wc_startup = true;
static char wc_user[64];
static void wc_cfg_path(char *o, size_t n) { snprintf(o, n, "%s/.config/wayhorn/welcome-startup", g_get_home_dir()); }
static void wc_load(void) { char p[600]; wc_cfg_path(p, sizeof p); FILE *f = fopen(p, "r"); if (f) { int v = 1; if (fscanf(f, "%d", &v) == 1) wc_startup = v != 0; fclose(f); } snprintf(wc_user, sizeof wc_user, "%s", user_title()); }
static void wc_save(void) { char p[600]; wc_cfg_path(p, sizeof p); FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%d\n", wc_startup ? 1 : 0); fclose(f); } }
static int wc_count(int g) { int n = 0; for (int i = 0; i < N_WTASKS; i++) if (wtasks[i].group == g) n++; return n; }
static cairo_surface_t *wc_img(const char *name) {
	static struct { char n[24]; cairo_surface_t *s; } cache[24]; static int cnt;
	for (int i = 0; i < cnt; i++) if (!strcmp(cache[i].n, name)) return cache[i].s;
	char p[700]; snprintf(p, sizeof p, "%s/welcome/%s.png", ui_assets_dir(), name);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (cnt < 24) { snprintf(cache[cnt].n, sizeof cache[cnt].n, "%s", name); cache[cnt++].s = s; }
	return s;
}
static void wc_activate(const char *cmd) {
	if (!strcmp(cmd, "@system")) { char self[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n > 0) { self[n] = 0; if (fork() == 0) { setsid(); execl(self, self, "--system", (char *)NULL); _exit(127); } } return; }
	if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); }
}
static void draw_welcome(cairo_t *cr) {
	double W = G.w, H = G.h, hy = TOP_H + 2, hh = 196;
	n_wc_hits = 0;
	cairo_set_source_rgb(cr, 252 / 255.0, 252 / 255.0, 252 / 255.0); cairo_paint(cr);
	/* the header: the shell's teal-green picture */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, W, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, 4 / 255.0, 80 / 255.0, 130 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 17 / 255.0, 101 / 255.0, 132 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 28 / 255.0, 121 / 255.0, 132 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, hy, W, hh); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_surface_t *bg = wc_img("header");
	if (bg) { cairo_save(cr); cairo_rectangle(cr, 0, hy, W, hh); cairo_clip(cr); cairo_translate(cr, 0, hy); cairo_scale(cr, W / cairo_image_surface_get_width(bg), hh / (double)cairo_image_surface_get_height(bg)); cairo_set_source_surface(cr, bg, 0, 0); cairo_paint(cr); cairo_restore(cr); }
	cairo_surface_t *ub = wc_img("userbar");
	if (ub) { cairo_save(cr); cairo_translate(cr, 0, hy); cairo_scale(cr, W / cairo_image_surface_get_width(ub), 1); cairo_set_source_surface(cr, ub, 0, 0); cairo_paint(cr); cairo_restore(cr); }
	{                                                                                  /* the user's picture in a small glass frame, and the name */
		static cairo_surface_t *pic; static bool tried;
		if (!tried) { tried = true; char pp[600]; snprintf(pp, sizeof pp, "%s/.face", g_get_home_dir()); GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(pp, 28, 28, FALSE, NULL);
			if (!pb) { snprintf(pp, sizeof pp, "%s/logon/user.png", ui_assets_dir()); pb = gdk_pixbuf_new_from_file_at_scale(pp, 28, 28, FALSE, NULL); }
			if (pb) { int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb); pic = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); unsigned char *d = cairo_image_surface_get_data(pic); int ds = cairo_image_surface_get_stride(pic);
				for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { const guchar *q = gdk_pixbuf_get_pixels(pb) + y * rs + x * n; *((uint32_t *)(d + y * ds) + x) = 0xff000000u | (q[0] << 16) | (q[1] << 8) | q[2]; }
				cairo_surface_mark_dirty(pic); g_object_unref(pb); } }
		double fx = 3, fy = hy + 3;
		cairo_set_source_rgba(cr, 0.75, 0.90, 0.95, 0.9); cairo_rectangle(cr, fx - 1.5, fy - 1.5, 31, 31); cairo_set_line_width(cr, 2); cairo_stroke(cr);
		if (pic) { cairo_set_source_surface(cr, pic, fx, fy); cairo_paint(cr); }
		ui_text(cr, "Segoe UI 12", wc_user, 43, hy + 10, 300, 0, 1, 1, 1, 1, false);
	}
	/* the computer and what it is */
	{ cairo_surface_t *ci = icon("computer", 256); if (ci) { cairo_save(cr); cairo_translate(cr, 20, hy + 40); cairo_scale(cr, 120 / 256.0, 120 / 256.0); cairo_set_source_surface(cr, ci, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr); } }
	double tx = 162, ty = hy + 57;
	{ char m[48]; snprintf(m, sizeof m, "%s RAM", si.mem[0] ? si.mem : "?");
	  const char *lines[5] = { si.edition, si.cpu, m, si.kernel, NULL };
	  for (int i = 0; i < 4; i++) ui_text(cr, ui_font, lines[i], tx, ty + i * 17, W - tx - 20, 0, 0, 0, 0, 1, false);
	  char cn[96]; snprintf(cn, sizeof cn, "Computer Name: %s", si.host); ui_text(cr, ui_font, cn, tx, ty + 4 * 17, W - tx - 20, 0, 0, 0, 0, 1, false); }
	{ cairo_surface_t *ar = wc_img("arrow"); double ax = W - 180; if (ar) { cairo_set_source_surface(cr, ar, ax, hy + 58); cairo_paint(cr); }
	  struct rect r = { ax, hy + 56, 175, 22 }; bool hot = inr(r, px, py);
	  ui_text(cr, "Segoe UI 12", "Show more details", ax + 20, hy + 54, 170, 0, hot ? 0.85 : 1, 1, 1, 1, false);
	  wc_hits[n_wc_hits++] = (struct wchit){ r, 3, 0 }; }
	ui_text(cr, "Segoe UI Light 54", "welcome", 0, hy + hh - 78, W - 6, 2, 1, 1, 1, 0.30, false);
	/* the list */
	double top = hy + hh, bot = H - 26;
	cairo_save(cr); cairo_rectangle(cr, 0, top, W, bot - top); cairo_clip(cr);
	double y = top + 3 - wc_scroll;
	static const char *gt[2] = { "1. Get started with Windows", "2. Offers from Microsoft" };
	for (int gi = 0; gi < 2; gi++) {
		int total = wc_count(gi); char title[96]; snprintf(title, sizeof title, "%s (%d)", gt[gi], total);
		int tw = ui_text_width(ui_font, title);
		ui_text(cr, ui_font, title, 12, y, tw + 4, 0, HDG, 1, false);
		cairo_set_source_rgb(cr, 0.72, 0.78, 0.90); cairo_rectangle(cr, 18 + tw, y + 8, W - 50 - tw, 1); cairo_fill(cr);
		double ax = W - 36, ay = y + 8; cairo_set_source_rgb(cr, 0.0, 0.25, 0.65); cairo_set_line_width(cr, 2); cairo_new_path(cr);
		if (wc_open[gi]) { cairo_move_to(cr, ax - 4, ay + 2); cairo_line_to(cr, ax, ay - 2); cairo_line_to(cr, ax + 4, ay + 2); } else { cairo_move_to(cr, ax - 4, ay - 2); cairo_line_to(cr, ax, ay + 2); cairo_line_to(cr, ax + 4, ay - 2); }
		cairo_stroke(cr);
		if (n_wc_hits < 62) wc_hits[n_wc_hits++] = (struct wchit){ { 0, y - 2, W, 20 }, 1, gi };
		y += 21;
		if (!wc_open[gi]) continue;
		int shown = 0, col = 0; double rowy = y;
		for (int i = 0; i < N_WTASKS; i++) {
			if (wtasks[i].group != gi) continue;
			if (!wc_all[gi] && shown >= 4) break;
			double ix = 9 + col * 224;
			struct rect r = { ix, rowy - 2, 216, 52 };
			bool hot = inr(r, px, py - (-wc_scroll)) && py >= top && py < bot;
			if (hot) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 0);
			{ cairo_surface_t *wi = wc_img(wtasks[i].icon); if (!wi) wi = icon(wtasks[i].icon, 48); if (wi) { cairo_set_source_surface(cr, wi, ix + 4, rowy); cairo_paint(cr); } }
			{ char l1[160], l2[160]; snprintf(l1, sizeof l1, "%s", wtasks[i].title); l2[0] = 0;
			  if (ui_text_width(ui_font, l1) > 150) {                                              /* wrap at the last space that fits */
				  for (int k = (int)strlen(l1) - 1; k > 0; k--) if (l1[k] == ' ') { char t[160]; snprintf(t, sizeof t, "%.*s", k, l1); if (ui_text_width(ui_font, t) <= 150) { snprintf(l2, sizeof l2, "%s", l1 + k + 1); l1[k] = 0; break; } } }
			  double ty2 = l2[0] ? rowy + 8 : rowy + 17;
			  ui_text(cr, ui_font, l1, ix + 52, ty2, 160, 0, 0, 0, 0, 1, false); if (l2[0]) ui_text(cr, ui_font, l2, ix + 52, ty2 + 15, 160, 0, 0, 0, 0, 1, false); }
			if (n_wc_hits < 62) wc_hits[n_wc_hits++] = (struct wchit){ { r.x, r.y - wc_scroll, r.w, r.h }, 0, i };
			shown++; if (++col == 2) { col = 0; rowy += 52; }
		}
		if (col) rowy += 52;
		if (!wc_all[gi] && total > 4) {
			char lk[48]; snprintf(lk, sizeof lk, "Show all %d items...", total); int lw = ui_text_width(ui_font, lk);
			ui_text(cr, ui_font, lk, 14, rowy + 2, lw + 4, 0, 0.0, 0.33, 0.8, 1, false);
			cairo_set_source_rgb(cr, 0.0, 0.33, 0.8); cairo_rectangle(cr, 14, rowy + 18, lw, 1); cairo_fill(cr);
			if (n_wc_hits < 62) wc_hits[n_wc_hits++] = (struct wchit){ { 14, rowy - wc_scroll, lw, 20 }, 2, gi };
			rowy += 28;
		}
		y = rowy + 6;
	}
	double content = y + wc_scroll - top, view = bot - top;
	wc_scroll = fmin(wc_scroll, fmax(0, content - view));
	cairo_restore(cr);
	if (content > view) { double track = view - 32, th = fmax(track * view / content, 14), tp = (track - th) * wc_scroll / (content - view); ui_scrollbar_v(cr, W - 17, top, view, tp, th, false); }
	/* the footer */
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, bot, W, 26); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.86, 0.86, 0.88); cairo_rectangle(cr, 0, bot, W, 1); cairo_fill(cr);
	ui_checkbox(cr, 12, bot + 7, wc_startup, true, false, false);
	ui_text(cr, ui_font, "Run at startup (Welcome Center can be found in Control Panel, System and Maintenance)", 32, bot + 4, W - 40, 0, 0, 0, 0, 1, false);
	wc_hits[n_wc_hits++] = (struct wchit){ { 8, bot, W - 16, 26 }, 4, 0 };
	draw_top(cr);
}

/* ---- the Control Panel, category view (layout and colours measured on the VM; icons from shell32.dll and wscui.cpl) ---- */
struct cplink { const char *text, *cmd; bool shield; };
struct cpcat { const char *icon, *title, *cmd; struct cplink links[4]; };
static const struct cpcat cpcats[] = {
	{ "sys", "System and Maintenance", "@system", { { "Get started with Windows", "wayhorn-explorer --welcome", false }, { "Back up your computer", "wayhorn-explorer ~", false } } },
	{ "sec", "Security", "@system", { { "Check for updates", "wayhorn-explorer --update", false }, { "Check this computer's security status", "@system", false }, { "Allow a program through Windows Firewall", "wayhorn-explorer --firewall", true } } },
	{ "net", "Network and Internet", "wayhorn-cmd nmtui", { { "View network status and tasks", "wayhorn-network", false }, { "Set up file sharing", "wayhorn-explorer ~", false } } },
	{ "hw", "Hardware and Sound", "wayhorn-explorer --controlpanel", { { "Play CDs or other media automatically", "wayhorn-explorer --autoplay", false }, { "Printer", "wayhorn-explorer printers:", false }, { "Mouse", "wayhorn-personalize --page mouse", false } } },
	{ "prog", "Programs", "wayhorn-explorer ~", { { "Uninstall a program", "wayhorn-explorer --programs", false }, { "Change startup programs", "wayhorn-explorer ~/.config/autostart", false } } },
	{ "user", "User Accounts and Family Safety", "wayhorn-explorer --users", { { "Set up parental controls for any user", "wayhorn-explorer --users", true }, { "Add or remove user accounts", "wayhorn-explorer --users", true } } },
	{ "app", "Appearance and Personalization", "wayhorn-personalize", { { "Change desktop background", "wayhorn-personalize --page wallpaper", false }, { "Customize colors", "wayhorn-personalize --page color", false }, { "Adjust screen resolution", "wayhorn-personalize --page display", false } } },
	{ "clock", "Clock, Language, and Region", "wayhorn-explorer --regional", { { "Change keyboards or other input methods", "wayhorn-explorer --keyboard", false }, { "Change display language", "wayhorn-explorer --regional", false } } },
	{ "ease", "Ease of Access", "wayhorn-personalize --page ease", { { "Let Windows suggest settings", "wayhorn-personalize --page ease", false }, { "Optimize visual display", "wayhorn-personalize --page ease", false } } },
	{ "more", "Additional Options", "wayhorn-explorer --controlpanel", { { NULL, NULL, false } } },
};
#define N_CPCATS ((int)(sizeof cpcats / sizeof *cpcats))

/* ---- Classic View: every applet as an icon, in alphabetical order (as in the VM) ---- */
#include "cpapps.h"
static bool cp_classic; static double cp_scroll; static int cp_hot_app = -1;
static const char *const cp_desc[] = { "Add hardware to your computer.", "Configure administrative settings for your computer.", "Change default settings for media or devices.", "Back up your files, or restore them.", "Help protect your files and folders by encrypting your drives.", "Change settings for Bluetooth devices.", "Change color settings for your display and printer.", "Set the date, time and time zone for your computer.", "Choose the programs that Windows uses by default.", "View and update your hardware settings.", "Make your computer easier to see, hear, and use.", "Change settings for files and folders.", "Add, preview, or delete fonts.", "Change settings for game controllers.", "Change how Windows searches your computer.", "Change your Internet settings.", "Connect to iSCSI targets.", "Change your keyboard settings.", "Change your mouse settings.", "Check network status, change settings and set preferences for sharing files and printers.", "Change settings for offline files.", "Set up parental controls for any user.", "Change settings for pen and input devices.", "Set up people near you for collaboration.", "View and adjust your computer's performance.", "Change desktop background, colors, sounds and the screen saver.", "Change phone and modem settings.", "Choose power settings for your computer.", "View printers and printing settings.", "See problem reports and possible solutions.", "Uninstall or change programs on your computer.", "Change language, date, time and number formats.", "Add or change scanners and cameras.", "Check the security status of your computer.", "Change sound devices and system sounds.", "Change speech recognition settings.", "Synchronise files with other computers.", "View information about your computer.", "Change tablet and pen settings.", "Customize the taskbar and Start menu.", "Change text to speech settings.", "Change your account picture and settings.", "Open items in the 32-bit Control Panel.", "Learn about Windows features and start using them.", "Manage your digital identities.", "Help protect your computer against spyware.", "Help protect your computer with a firewall.", "Change settings for the Wayhorn Sidebar.", "Change settings for SideShow devices.", "Check for updates and install them." };
static int cp_vis[64], cp_nvis;
static void cp_filter(void) { cp_nvis = 0; for (int i = 0; i < N_CPAPPS; i++) if (!search[0] || strcasestr(cpapps[i].label, search)) cp_vis[cp_nvis++] = i; }
static void draw_cp_classic(cairo_t *cr, double top) {
	double W = G.w, H = G.h, x0 = 201, hy = top;
	cairo_save(cr); cairo_rectangle(cr, x0, hy, W - x0, H - hy); cairo_clip(cr);
	/* the Name / Category header, as in a list view */
	for (int c = 0; c < 2; c++) {
		double x = x0 + (c ? 80 : 0), w = c ? W - x0 - 80 : 80;
		cairo_pattern_t *g = cairo_pattern_create_linear(0, hy, 0, hy + 23);
		cairo_pattern_add_color_stop_rgb(g, 0, c == 0 ? 225 / 255.0 : 252 / 255.0, c == 0 ? 241 / 255.0 : 252 / 255.0, c == 0 ? 249 / 255.0 : 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, c == 0 ? 214 / 255.0 : 241 / 255.0, c == 0 ? 234 / 255.0 : 242 / 255.0, c == 0 ? 247 / 255.0 : 244 / 255.0);
		cairo_set_source(cr, g); cairo_rectangle(cr, x, hy, w, 22); cairo_fill(cr); cairo_pattern_destroy(g);
		ui_text(cr, ui_font, c ? "Category" : "Name", x + 6, hy + 3, 70, 0, 0, 0, 0, 1, false);
	}
	cairo_set_source_rgb(cr, 213 / 255.0, 213 / 255.0, 213 / 255.0); cairo_rectangle(cr, x0, hy + 22, W - x0, 1); cairo_fill(cr);
	int per = (int)((W - x0 - 4) / 75); if (per < 1) per = 1;
	double gy = hy + 24 - cp_scroll;
	cairo_rectangle(cr, x0, hy + 23, W - x0, H - hy - 23); cairo_clip(cr);
	cp_filter();
	for (int vi = 0; vi < cp_nvis; vi++) {
		int i = cp_vis[vi];
		double x = x0 + 2 + (vi % per) * 75, y = gy + 2 + (vi / per) * 98;
		struct rect r = { x, y, 75, 96 };
		if (cp_hot_app == i) ui_glass_hover(cr, x + 1, y, 73, 95, 3, 0);
		{ static cairo_surface_t *cache[64]; if (!cache[i]) { char p[700]; snprintf(p, sizeof p, "%s/controlpanel/c_%s.png", ui_assets_dir(), cpapps[i].icon); cache[i] = cairo_image_surface_create_from_png(p); }
		  if (cairo_surface_status(cache[i]) == CAIRO_STATUS_SUCCESS) { cairo_set_source_surface(cr, cache[i], x + 14, y + 8); cairo_paint(cr); } }
		/* two centred lines, the second cut with "..." */
		char a[100], b[100]; snprintf(a, sizeof a, "%s", cpapps[i].label); b[0] = 0;
		if (ui_text_width(ui_font, a) > 68) {
			int cut = -1; for (int k = (int)strlen(a) - 1; k > 0; k--) if (a[k] == ' ') { char t[100]; snprintf(t, sizeof t, "%.*s", k, a); if (ui_text_width(ui_font, t) <= 68) { cut = k; break; } }
			if (cut > 0) { snprintf(b, sizeof b, "%s", a + cut + 1); a[cut] = 0; }
			else { char t[100]; int k = (int)strlen(a); while (k > 1) { snprintf(t, sizeof t, "%.*s", k, a); if (ui_text_width(ui_font, t) <= 68) break; k--; } snprintf(b, sizeof b, "%s", a + k); a[k] = 0; }
		}
		ui_text(cr, ui_font, a, x + 2, y + 62, 72, 1, 0, 0, 0, 1, false);
		if (b[0]) ui_text(cr, ui_font, b, x + 2, y + 77, 72, 1, 0, 0, 0, 1, false);
		(void)r;
	}
	cairo_restore(cr);
}
static int cp_app_at(double x, double y) {
	double x0 = 201, top = TOP_H; int per = (int)((G.w - x0 - 4) / 75); if (per < 1) per = 1;
	if (x < x0 || y < top + 24) return -1;
	int c = (int)((x - x0 - 2) / 75), r = (int)((y - top - 24 - 2 + cp_scroll) / 98);
	if (c < 0 || c >= per || r < 0) return -1;
	int i = r * per + c; return i < cp_nvis ? cp_vis[i] : -1;
}
struct cphit { struct rect r; const char *cmd; bool is_title; int cat; };
static struct cphit cp_hits[64]; static int n_cp_hits, cp_hot_cat = -1, cp_hot_hit = -1; static struct rect cp_blocks[16];
static void cp_run(const char *cmd) { wc_activate(cmd); }
static void draw_cp_tip(cairo_t *cr) {                 /* Vista's yellow tooltip with the applet's description */
	static int last = -1; static long since;
	if (cp_hot_app != last) { last = cp_hot_app; since = now_ms(); }
	if (cp_hot_app < 0 || now_ms() - since < 500 || cp_hot_app >= (int)(sizeof cp_desc / sizeof *cp_desc)) return;
	const char *t = cp_desc[cp_hot_app]; char a[200], b[200]; snprintf(a, sizeof a, "%s", t); b[0] = 0;
	if (ui_text_width(ui_font, a) > 280) for (int k = (int)strlen(a) - 1; k > 0; k--) if (a[k] == ' ') { char q[200]; snprintf(q, sizeof q, "%.*s", k, a); if (ui_text_width(ui_font, q) <= 280) { snprintf(b, sizeof b, "%s", a + k + 1); a[k] = 0; break; } }
	double w = fmin(300, ui_text_width(ui_font, a) + 16) + 2, h = b[0] ? 40 : 24, x = fmin(px + 12, G.w - w - 4), y = py + 20;
	cairo_set_source_rgba(cr, 0, 0, 0, 0.2); cairo_rectangle(cr, x + 2, y + 2, w, h); cairo_fill(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h); cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, 228 / 255.0, 229 / 255.0, 240 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, 118 / 255.0, 118 / 255.0, 118 / 255.0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_stroke(cr);
	ui_text(cr, ui_font, a, x + 8, y + 4, w, 0, 0, 0, 0, 1, false); if (b[0]) ui_text(cr, ui_font, b, x + 8, y + 19, w, 0, 0, 0, 0, 1, false);
}
static void draw_controlpanel(cairo_t *cr) {
	double W = G.w, H = G.h, top = TOP_H;
	n_cp_hits = 0;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	draw_nav_panel(cr, top, H);
	bool xc = ui_classic();
	if (!xc) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_new_path(cr); cairo_arc(cr, 17, top + (cp_classic ? 46 : 24), 2.5, 0, 2 * M_PI); cairo_fill(cr); }
	if (xc) {                                                        /* classic (the VM): navy, the current view in bold, no bullet */
		ui_text(cr, cp_classic ? ui_font : ui_font_bold, "Control Panel Home", 30, top + 15, 165, 0, 0, 0, 0.5, 1, false);
		ui_text(cr, cp_classic ? ui_font_bold : ui_font, "Classic View", 30, top + 38, 165, 0, 0, 0, 0.5, 1, false);
	} else {
	{ struct rect r = { 28, top + 13, 165, 20 }; bool hot = inr(r, px, py); ui_text(cr, ui_font, "Control Panel Home", 30, top + 15, 165, 0, 1, 1, hot ? 0.85 : 1, 1, false); }
	{ struct rect r = { 28, top + 36, 160, 20 }; bool hot = inr(r, px, py); ui_text(cr, ui_font, "Classic View", 30, top + 38, 165, 0, 1, 1, hot ? 0.85 : 1, 1, false); }
	}
	if (cp_classic || search[0]) { draw_cp_classic(cr, top); draw_cp_tip(cr); draw_top(cr); return; }
	/* the categories, two columns */
	cairo_save(cr); cairo_rectangle(cr, 200, top, W - 200, H - top); cairo_clip(cr);
	double colw = 281, x0 = 214;
	int ncol = W - 200 >= 480 ? 2 : 1;
	double ys[2] = { top + 14, top + 14 };
	static const int colof[N_CPCATS] = { 0, 0, 0, 0, 0, 1, 1, 1, 1, 1 };
	for (int ci = 0; ci < N_CPCATS; ci++) {
		const struct cpcat *c = &cpcats[ci];
		int col = ncol == 2 ? colof[ci] : 0;
		double x = x0 + col * colw, y = ys[ncol == 2 ? col : 0];
		int nl = 0; while (nl < 4 && c->links[nl].text) nl++;
		double extra = 0;                                                      /* wrapped title and links make the block taller */
		if (ui_text_width("Segoe UI 11", c->title) > 200 && strchr(c->title, ' ')) extra += 19;
		for (int li = 0; li < nl; li++) { double av = 205 - (c->links[li].shield ? 16 : 0); if (ui_text_width(ui_font, c->links[li].text) > av && strchr(c->links[li].text, ' ')) extra += 15; }
		double h = 22 + nl * 17 + extra + 6;
		bool hot = cp_hot_cat == ci;
		cp_blocks[ci] = (struct rect){ x - 6, y - 6, colw - 12, fmax(h, 52) + 8 };
		if (hot) ui_glass_hover(cr, x - 6, y - 6, colw - 12, fmax(h, 52) + 8, 4, 0);
		cairo_surface_t *ic = ({ char nm[32]; snprintf(nm, sizeof nm, "controlpanel/%s", c->icon); (void)nm; (cairo_surface_t *)NULL; });
		(void)ic;
		{ char p[700]; snprintf(p, sizeof p, "%s/controlpanel/%s.png", ui_assets_dir(), c->icon); static cairo_surface_t *cache[N_CPCATS]; if (!cache[ci]) cache[ci] = cairo_image_surface_create_from_png(p); if (cairo_surface_status(cache[ci]) == CAIRO_STATUS_SUCCESS) { cairo_set_source_surface(cr, cache[ci], x, y - 2); cairo_paint(cr); } }
		struct rect tr = { x + 59, y - 3, 200, 20 };
		double tl = 0;
		{ char a[120], b[120]; snprintf(a, sizeof a, "%s", c->title); b[0] = 0;
		  if (ui_text_width("Segoe UI 11", a) > 200) for (int k = (int)strlen(a) - 1; k > 0; k--) if (a[k] == ' ') { char t[120]; snprintf(t, sizeof t, "%.*s", k, a); if (ui_text_width("Segoe UI 11", t) <= 200) { snprintf(b, sizeof b, "%s", a + k + 1); a[k] = 0; break; } }
		  if (xc) ui_text(cr, ui_font_bold, c->title, x + 59, y + 1, 230, 0, 0, 0, 0.5, 1, false);   /* classic: one bold navy line */
		  else {
		  ui_text(cr, "Segoe UI 11", a, x + 59, y - 2, 210, 0, 0, 110 / 255.0, 18 / 255.0, 1, false);
		  if (b[0]) { ui_text(cr, "Segoe UI 11", b, x + 59, y + 17, 210, 0, 0, 110 / 255.0, 18 / 255.0, 1, false); tl = 19; tr.h = 40; } } }
		if (n_cp_hits < 62) cp_hits[n_cp_hits++] = (struct cphit){ tr, c->cmd, true, ci };
		double ly = y + 22 + tl;
		for (int li = 0; li < nl; li++) {
			const struct cplink *l = &c->links[li];
			double lx = x + 59 + (l->shield ? 16 : 0);
			if (l->shield) draw_icon(cr, "shield", 16, x + 59, ly - 1);
			int lw = ui_text_width(ui_font, l->text);
			double avail = 205 - (l->shield ? 16 : 0);
			struct rect lr = { lx, ly, fmin(lw, avail), 16 };
			bool lhot = inr(lr, px, py);
			if (lw > avail) {                                                      /* wrap onto a second line, as Vista does */
				char a[160], b[160]; snprintf(a, sizeof a, "%s", l->text); b[0] = 0;
				for (int k = (int)strlen(a) - 1; k > 0; k--) if (a[k] == ' ') { char t[160]; snprintf(t, sizeof t, "%.*s", k, a); if (ui_text_width(ui_font, t) <= avail) { snprintf(b, sizeof b, "%s", a + k + 1); a[k] = 0; break; } }
				ui_text(cr, ui_font, a, lx, ly, avail + 4, 0, LNK1, 1, false); ui_text(cr, ui_font, b, lx, ly + 15, avail + 4, 0, LNK1, 1, false);
				lr.h = 31; ly += 15;
			} else ui_text(cr, ui_font, l->text, lx, ly, avail + 4, 0, LNK1, 1, false);
			if (lhot) { cairo_set_source_rgb(cr, LNK1); cairo_rectangle(cr, lx, ly + 15, fmin(lw, avail), 1); cairo_fill(cr); }
			if (n_cp_hits < 62) cp_hits[n_cp_hits++] = (struct cphit){ lr, l->cmd, false, ci };
			ly += 17;
		}
		ys[ncol == 2 ? col : 0] = ly + (nl ? 21 : 24);
	}
	cairo_restore(cr);
	draw_top(cr);
}

/* ---- Date and Time (timedate.cpl, laid out from the VM): the clock, the date, the time zone and the daylight saving note ---- */
#define DT_W 444
#define DT_H 428
static bool dt_dirty;                                               /* the Additional Clocks tab has changes (shell/dtcpl.c) */
static void draw_dt_clocks(cairo_t *cr); static void draw_dt_inet(cairo_t *cr);
static void draw_dtset(cairo_t *cr); static void draw_tzset(cairo_t *cr); static void draw_inetset(cairo_t *cr);
static int dt_tab; static struct rect dt_tabr[3], dt_ok, dt_cancel, dt_apply, dt_chg, dt_tz, dt_link; static bool dt_remind = true;
static struct svgfile dt_svg; static bool dt_have, dt_svg_tried;
static void dt_dst_text(char *out, size_t n) {
	time_t now = time(NULL); struct tm a; localtime_r(&now, &a);
	time_t t = now;
	for (int d = 0; d < 400; d++) {                                       /* the first day on which daylight saving changes, then the hour */
		struct tm b; time_t tt = now + (time_t)(d + 1) * 86400; localtime_r(&tt, &b);
		if (b.tm_isdst != a.tm_isdst) {
			for (time_t h = tt - 86400; h <= tt; h += 3600) { struct tm c; localtime_r(&h, &c); if (c.tm_isdst != a.tm_isdst) { t = h; break; } }
			struct tm c; localtime_r(&t, &c); char when[96]; if (c.tm_isdst > 0 && c.tm_hour > 0) c.tm_hour--;                 /* the wall clock jumps from this hour */
			strftime(when, sizeof when, "%A %d %B %Y at %-H.00", &c);
			snprintf(out, n, "Daylight Saving Time %s on %s. The clock is set to go %s 1 hour at this time.", c.tm_isdst > 0 ? "begins" : "ends", when, c.tm_isdst > 0 ? "forward" : "back");
			return;
		}
	}
	snprintf(out, n, "This time zone does not use Daylight Saving Time.");
}
static void draw_datetime(cairo_t *cr) {
	if (!dt_svg_tried) { dt_svg_tried = true; dt_have = svg_open(&dt_svg, "clock/clock.svg"); }
	ui_set_face(cr); cairo_paint(cr);
	time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
	/* tabs and the page */
	static const char *tn[3] = { "Date and Time", "Additional Clocks", "Internet Time" };
	double tx = 6;
	for (int i = 0; i < 3; i++) {
		int tw = ui_text_width(ui_font, tn[i]) + 14; bool act = i == dt_tab;
		dt_tabr[i] = (struct rect){ tx, act ? 8 : 10, tw, act ? 21 : 19 };
		if (act) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, tx + 0.5, 8.5, tw - 1, 21); cairo_fill_preserve(cr); }
		else { cairo_pattern_t *g = cairo_pattern_create_linear(0, 10, 0, 29); cairo_pattern_add_color_stop_rgb(g, 0, 244 / 255.0, 244 / 255.0, 244 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 222 / 255.0, 222 / 255.0, 222 / 255.0); cairo_rectangle(cr, tx + 0.5, 10.5, tw - 1, 19); cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); }
		cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		ui_text(cr, ui_font, tn[i], tx + 7, act ? 11 : 13, tw - 10, 0, 0, 0, 0, 1, false);
		tx += tw;
	}
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 6.5, 29.5, DT_W - 13, 359); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, dt_tabr[dt_tab].x + 1, 29, dt_tabr[dt_tab].w - 2, 2); cairo_fill(cr);
	if (dt_tab == 0) {
		ui_analog_clock(cr, &dt_svg, dt_have, 85, 113, 124, &tm);
		char b[128];
		ui_text(cr, ui_font, "Date:", 170, 75, 200, 0, 0, 0, 0, 1, false);
		strftime(b, sizeof b, "%A %d %B %Y", &tm); ui_text(cr, ui_font, b, 171, 94, 260, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "Time:", 170, 131, 200, 0, 0, 0, 0, 1, false);
		strftime(b, sizeof b, "%H.%M.%S", &tm); ui_text(cr, ui_font, b, 171, 150, 200, 0, 0, 0, 0, 1, false);
		dt_chg = (struct rect){ 256, 167, 165, 21 };
		{ bool hot = inr(dt_chg, px, py); ui_button_frame(cr, dt_chg.x, dt_chg.y, dt_chg.w, dt_chg.h, ui_button_state(true, hot, hot && mouse_down, false)); }
		draw_icon(cr, "shield", 16, dt_chg.x + 12, dt_chg.y + 2); ui_text_mn(cr, ui_font, "Change &date and time...", dt_chg.x + 14, dt_chg.y + 2, dt_chg.w - 14, 1, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "Time zone", 27, 203, 80, 0, 0, 0, 0, 1, false);
		cairo_set_source_rgb(cr, 0.80, 0.80, 0.82); cairo_rectangle(cr, 27 + ui_text_width(ui_font, "Time zone") + 8, 211, DT_W - 40 - 27 - ui_text_width(ui_font, "Time zone") - 8, 1); cairo_fill(cr);
		char zone[96] = "UTC"; { char lnk[PATH_MAX]; ssize_t n = readlink("/etc/localtime", lnk, sizeof lnk - 1); if (n > 0) { lnk[n] = 0; char *z = strstr(lnk, "zoneinfo/"); if (z) snprintf(zone, sizeof zone, "%s", z + 9); } }
		long off = tm.tm_gmtoff; char sign = off < 0 ? '-' : '+'; off = labs(off);
		snprintf(b, sizeof b, "(GMT%c%02ld:%02ld) %s", sign, off / 3600, (off % 3600) / 60, zone);
		ui_text(cr, ui_font, b, 27, 229, 400, 0, 0, 0, 0, 1, false);
		dt_tz = (struct rect){ 256, 251, 165, 21 };
		{ bool hot = inr(dt_tz, px, py); ui_button_frame(cr, dt_tz.x, dt_tz.y, dt_tz.w, dt_tz.h, ui_button_state(true, hot, hot && mouse_down, false)); }
		ui_text_mn(cr, ui_font, "Change time &zone...", dt_tz.x, dt_tz.y + 2, dt_tz.w, 1, 0, 0, 0, 1, false);
		char dst[300]; dt_dst_text(dst, sizeof dst);
		{ char l1[300], l2[300]; snprintf(l1, sizeof l1, "%s", dst); l2[0] = 0;
		  if (ui_text_width(ui_font, l1) > 395) for (int k = (int)strlen(l1) - 1; k > 0; k--) if (l1[k] == ' ') { char t[300]; snprintf(t, sizeof t, "%.*s", k, l1); if (ui_text_width(ui_font, t) <= 395) { snprintf(l2, sizeof l2, "%s", l1 + k + 1); l1[k] = 0; break; } }
		  ui_text(cr, ui_font, l1, 27, 292, 410, 0, 0, 0, 0, 1, false); if (l2[0]) ui_text(cr, ui_font, l2, 27, 307, 410, 0, 0, 0, 0, 1, false); }
		ui_checkbox(cr, 27, 340, dt_remind, true, false, false); ui_text(cr, ui_font, "Remind me one week before this change occurs", 46, 338, 380, 0, 0, 0, 0, 1, false);
		dt_link = (struct rect){ 27, 364, 200, 16 };
		int lw = ui_text_width(ui_font, "How do I set the clock and time zone?"); bool hot = inr(dt_link, px, py);
		ui_text(cr, ui_font, "How do I set the clock and time zone?", 27, 364, 300, 0, 0, hot ? 0.3 : 0.0, 0.8, 1, false);
		if (hot) { cairo_set_source_rgb(cr, 0, 0.33, 0.8); cairo_rectangle(cr, 27, 380, lw, 1); cairo_fill(cr); }
	} else {
		if (dt_tab == 1) draw_dt_clocks(cr); else draw_dt_inet(cr);
	}
	struct rect *bt[3] = { &dt_ok, &dt_cancel, &dt_apply }; static const char *bn[3] = { "OK", "Cancel", "Apply" };
	for (int i = 0; i < 3; i++) { bool en = i < 2 || dt_dirty; *bt[i] = (struct rect){ 205 + i * 80 + (i == 2 ? 1 : 0), 397, 72, 21 }; bool hot = inr(*bt[i], px, py) && en;
		ui_button_frame(cr, bt[i]->x, bt[i]->y, bt[i]->w, bt[i]->h, ui_button_state(en, hot, hot && mouse_down, i == 0));
		ui_text_mn(cr, ui_font, bn[i], bt[i]->x, bt[i]->y + 3, bt[i]->w, 1, en ? 0 : 0.55, en ? 0 : 0.55, en ? 0 : 0.55, 1, false); }
}

static void draw_nav_panel(cairo_t *cr, double top, double H) {
	if (ui_classic()) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, top, 200, H - top); cairo_fill(cr); return; }
	cairo_pattern_t *g = cairo_pattern_create_linear(0, top, 0, H);
	cairo_pattern_add_color_stop_rgb(g, 0, 65 / 255.0, 111 / 255.0, 166 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 108 / 255.0, 183 / 255.0, 114 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, top, 200, H - top); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_surface_t *wm = icon("navmark", 0);
	if (wm) { cairo_save(cr); cairo_rectangle(cr, 0, top, 200, H - top); cairo_clip(cr); cairo_set_source_surface(cr, wm, 0, H - cairo_image_surface_get_height(wm)); cairo_paint(cr); cairo_restore(cr); }
}
/* ---- Power Options (powercfg.cpl): the three plans; the active one is read from the CPU governor ---- */
static int pw_gov(void) {
	char g[64] = ""; FILE *f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", "r"); if (f) { if (fgets(g, sizeof g, f)) g[strcspn(g, "\n")] = 0; fclose(f); }
	return !strcmp(g, "powersave") ? 1 : !strcmp(g, "performance") ? 2 : 0;
}
static void pw_set(int plan) {
	static const char *const gov[3] = { "schedutil", "powersave", "performance" };
	for (int c = 0; c < 256; c++) { char p[128]; snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_governor", c); FILE *f = fopen(p, "w"); if (!f) { if (c == 0) return; break; } fputs(plan == 0 && pw_gov() == 0 ? "ondemand" : gov[plan], f); fclose(f); }
}
static struct rect pw_radio[3];
static void draw_dots(cairo_t *cr, double x, double y, int n, bool blue) {
	for (int i = 0; i < n; i++) {
		cairo_pattern_t *g = cairo_pattern_create_radial(x + i * 9 - 1, y - 1.5, 0.5, x + i * 9, y, 4.2);
		if (blue) { cairo_pattern_add_color_stop_rgb(g, 0, 0.75, 0.88, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.20, 0.45, 0.88); } else { cairo_pattern_add_color_stop_rgb(g, 0, 0.85, 0.75, 0.95); cairo_pattern_add_color_stop_rgb(g, 1, 0.55, 0.30, 0.75); }
		cairo_set_source(cr, g); cairo_new_path(cr); cairo_arc(cr, x + i * 9, y, 4, 0, 2 * M_PI); cairo_fill(cr); cairo_pattern_destroy(g);
	}
}
static void draw_nav_panel(cairo_t *cr, double top, double H);
static cairo_surface_t *cd_png(const char *n);
static void draw_power(cairo_t *cr) {
	if (pw_page_now() != 0) { draw_pw_page(cr); return; }
	{ static bool loaded; if (!loaded) { loaded = true; pw_load(); } }
	double top = TOP_H, H = G.h;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	draw_nav_panel(cr, top, H);
	ui_text(cr, ui_font, "Choose what the power", 28, top + 14, 170, 0, NAVL, 1, false); ui_text(cr, ui_font, "buttons do", 28, top + 29, 170, 0, NAVL, 1, false);
	ui_text(cr, ui_font, "Create a power plan", 28, top + 54, 170, 0, NAVL, 1, false);
	{ cairo_surface_t *pi = cd_png("pw_display"); if (pi) { cairo_set_source_surface(cr, pi, 10, top + 80); cairo_paint(cr); } }
	ui_text(cr, ui_font, "Choose when to turn off the", 28, top + 79, 170, 0, NAVL, 1, false); ui_text(cr, ui_font, "display", 28, top + 94, 170, 0, NAVL, 1, false);
	ui_text(cr, ui_font, "See also", 29, H - 83, 150, 0, NAVH, 1, false);
	{ struct rect r = { 28, H - 62, 160, 18 }; bool hot = inr(r, px, py); ui_text(cr, ui_font, "Personalization", 29, H - 58, 165, 0, hot ? 0.85 : 1, 1, 1, 1, false); }
	ui_text(cr, ui_font, "User Accounts", 29, H - 33, 165, 0, NAVL, 1, false);
	ui_text(cr, "Segoe UI 12", "Select a power plan", 223, top + 18, 500, 0, LNK2, 1, false);
	ui_text(cr, ui_font, "Power plans can help you maximize your computer's performance or conserve energy. Make a plan", 223, top + 46, 640, 0, 0, 0, 0, 1, false);
	{ const char *l2 = "active by selecting it, or choose a plan and customize it by changing its power settings. "; ui_text(cr, ui_font, l2, 223, top + 61, 640, 0, 0, 0, 0, 1, false); double lx = 223 + ui_text_width(ui_font, l2);
	  ui_text(cr, ui_font, "Tell me more", lx, top + 61, 120, 0, 0, 0.1, 0.5, 1, false); ui_text(cr, ui_font, "about power plans", 223, top + 76, 200, 0, 0, 0.1, 0.5, 1, false);
	  cairo_set_source_rgb(cr, 0, 0.3, 0.7); cairo_rectangle(cr, lx, top + 75, ui_text_width(ui_font, "Tell me more"), 1); cairo_rectangle(cr, 223, top + 90, ui_text_width(ui_font, "about power plans"), 1); cairo_fill(cr); }
	ui_text(cr, ui_font, "Preferred plans", 225, top + 105, 150, 0, 0, 0, 0, 1, false);
	cairo_set_source_rgb(cr, 0.80, 0.80, 0.82); cairo_rectangle(cr, 225 + ui_text_width(ui_font, "Preferred plans") + 8, top + 113, 780 - 225 - ui_text_width(ui_font, "Preferred plans") - 30, 1); cairo_fill(cr);
	static const int es[3] = { 3, 6, 2 }, pf[3] = { 3, 2, 6 };
	int act = pw_active_plan();
	for (int k = 0; k < pw_plan_count(); k++) {                     /* Vista's three plans, then the ones you created */
		int i = k, b = pw_plan_base(k); double y = top + 132 + k * 50;
		ui_radio(cr, 238, y, act == i, true, false, false);
		ui_text(cr, ui_font, pw_plan_name(i), 256, y - 2, 200, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "Change plan settings", 256, y + 15, 200, 0, LNK1, 1, false);
		ui_text(cr, ui_font, "Energy savings:", 478, y - 2, 120, 2, 0, 0, 0, 1, false); draw_dots(cr, 612, y + 7, es[b], true);
		ui_text(cr, ui_font, "Performance:", 478, y + 13, 120, 2, 0, 0, 0, 1, false); draw_dots(cr, 612, y + 22, pf[b], false);
	}
	draw_top(cr);
}

/* ---- Programs and Features (appwiz.cpl): the packages Portage has installed, read from /var/db/pkg ---- */
struct pkg { char name[96], ver[40], cat[48], atom[160]; time_t when; long long size; };
static struct pkg *pkgs; static int n_pkgs, pkg_sel = -1, pkg_hot = -1, pkg_sort = 0; static bool pkg_asc = true; static double pkg_scroll;
static const double pf_cw[5] = { 215, 105, 85, 70, 104 };
static int cmp_pkg(const void *a, const void *b) {
	const struct pkg *x = a, *y = b; int r = 0;
	switch (pkg_sort) { case 1: r = strcasecmp(x->cat, y->cat); break; case 2: r = (x->when > y->when) - (x->when < y->when); break; case 3: r = (x->size > y->size) - (x->size < y->size); break; case 4: r = strcmp(x->ver, y->ver); break; }
	if (!r) r = strcasecmp(x->name, y->name);
	return pkg_asc ? r : -r;
}
static void pf_load(void) {
	DIR *dc = opendir("/var/db/pkg"); struct dirent *ec; int cap = 256; pkgs = calloc(cap, sizeof *pkgs);
	while (dc && (ec = readdir(dc))) {
		if (ec->d_name[0] == '.') continue;
		char cp[PATH_MAX]; snprintf(cp, sizeof cp, "/var/db/pkg/%s", ec->d_name); DIR *dp = opendir(cp); struct dirent *ep;
		while (dp && (ep = readdir(dp))) {
			if (ep->d_name[0] == '.') continue;
			if (n_pkgs == cap) { cap *= 2; pkgs = realloc(pkgs, cap * sizeof *pkgs); }
			struct pkg *k = &pkgs[n_pkgs++]; memset(k, 0, sizeof *k);
			snprintf(k->cat, sizeof k->cat, "%s", ec->d_name); snprintf(k->atom, sizeof k->atom, "%s/%s", ec->d_name, ep->d_name);
			const char *d = ep->d_name; int cut = -1; for (int i = 1; d[i]; i++) if (d[i - 1] == '-' && isdigit((unsigned char)d[i])) cut = i - 1;
			if (cut > 0) { snprintf(k->name, sizeof k->name, "%.*s", cut, d); snprintf(k->ver, sizeof k->ver, "%s", d + cut + 1); } else snprintf(k->name, sizeof k->name, "%s", d);
			char fp[PATH_MAX + 64]; snprintf(fp, sizeof fp, "%s/%s/BUILD_TIME", cp, d); FILE *f = fopen(fp, "r"); if (f) { long long t = 0; if (fscanf(f, "%lld", &t) == 1) k->when = t; fclose(f); }
			snprintf(fp, sizeof fp, "%s/%s/SIZE", cp, d); f = fopen(fp, "r"); if (f) { if (fscanf(f, "%lld", &k->size) != 1) k->size = 0; fclose(f); }
		}
		if (dp) closedir(dp);
	}
	if (dc) closedir(dc);
	qsort(pkgs, n_pkgs, sizeof *pkgs, cmp_pkg);
}
static void draw_nav_panel(cairo_t *cr, double top, double H);
static void draw_pf(cairo_t *cr) {
	double top = TOP_H, W = G.w, H = G.h;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	draw_nav_panel(cr, top, H);
	ui_text(cr, ui_font, "Tasks", 28, top + 14, 150, 0, NAVH, 1, false);
	static const char *t1[5] = { "View installed updates", "Get new programs online at", "Windows Marketplace", "View purchased software", "(digital locker)" };
	double ty[5] = { 40, 66, 81, 107, 122 }; for (int i = 0; i < 5; i++) ui_text(cr, ui_font, t1[i], 28, top + ty[i], 170, 0, NAVL, 1, false);
	if (pkg_sel >= 0) { struct rect r = { 28, top + 150, 170, 18 }; bool hot = inr(r, px, py); ui_text(cr, ui_font, "Uninstall the selected program", 28, top + 150, 172, 0, hot ? 0.85 : 1, 1, 1, 1, false); }
	ui_text(cr, "Segoe UI 12", "Uninstall or change a program", 223, top + 20, 500, 0, LNK2, 1, false);
	ui_text(cr, ui_font, "To uninstall a program, select it from the list and then click \"Uninstall\".", 223, top + 54, 540, 0, 0, 0, 0, 1, false);
	/* the toolbar band */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, top + 86, 0, top + 112);
	cairo_pattern_add_color_stop_rgb(g, 0, 232 / 255.0, 236 / 255.0, 245 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 214 / 255.0, 220 / 255.0, 236 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 200, top + 86, W - 200, 26); cairo_fill(cr); cairo_pattern_destroy(g);
	{ struct rect bo = { 210, top + 88, 76, 22 }, bv = { 290, top + 88, 62, 22 }, bu = { 360, top + 88, 80, 22 };
	  if (inr(bo, px, py)) ui_glass_hover(cr, bo.x, bo.y, bo.w, bo.h, 3, 0); if (inr(bv, px, py)) ui_glass_hover(cr, bv.x, bv.y, bv.w, bv.h, 3, 0); if (pkg_sel >= 0 && inr(bu, px, py)) ui_glass_hover(cr, bu.x, bu.y, bu.w, bu.h, 3, 0);
	  ui_text(cr, ui_font, "Organize", 220, top + 92, 60, 0, 0.25, 0.25, 0.3, 1, false); ui_text(cr, ui_font, "Views", 300, top + 92, 50, 0, 0.25, 0.25, 0.3, 1, false);
	  if (pkg_sel >= 0) ui_text(cr, ui_font, "Uninstall", 370, top + 92, 70, 0, 0.1, 0.2, 0.5, 1, false); }
	/* header */
	double hy = top + 112, x = 200; static const char *cn[5] = { "Name", "Category", "Installed On", "Size", "Version" };
	for (int c = 0; c < 5; c++) {
		double w = c == 4 ? W - x : pf_cw[c]; bool sorted = c == pkg_sort;
		cairo_pattern_t *hg = cairo_pattern_create_linear(0, hy, 0, hy + 22);
		if (sorted) { cairo_pattern_add_color_stop_rgb(hg, 0, 225 / 255.0, 241 / 255.0, 249 / 255.0); cairo_pattern_add_color_stop_rgb(hg, 1, 214 / 255.0, 234 / 255.0, 247 / 255.0); } else { cairo_pattern_add_color_stop_rgb(hg, 0, 252 / 255.0, 252 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(hg, 1, 241 / 255.0, 242 / 255.0, 244 / 255.0); }
		cairo_set_source(cr, hg); cairo_rectangle(cr, x, hy, w, 22); cairo_fill(cr); cairo_pattern_destroy(hg);
		cairo_set_source_rgb(cr, 229 / 255.0, 229 / 255.0, 229 / 255.0); cairo_rectangle(cr, x + w - 1, hy + 2, 1, 18); cairo_fill(cr);
		ui_text(cr, ui_font, cn[c], x + 6, hy + 3, w - 10, 0, 0, 0, 0, 1, false); x += w;
	}
	cairo_save(cr); cairo_rectangle(cr, 200, hy + 22, W - 200, H - hy - 22); cairo_clip(cr);
	double ry = hy + 23 - pkg_scroll;
	for (int i = 0; i < n_pkgs; i++, ry += 20) {
		if (ry + 20 < hy + 22 || ry > H) continue;
		if (i == pkg_sel || i == pkg_hot) ui_glass_hover(cr, 202, ry, W - 204, 20, 3, i == pkg_sel ? 1 : 0);
		struct pkg *k = &pkgs[i]; char b[64]; struct tm tm; double cx = 200;
		ui_text(cr, ui_font, k->name, cx + 8, ry + 2, pf_cw[0] - 12, 0, 0, 0, 0, 1, false); cx += pf_cw[0];
		ui_text(cr, ui_font, k->cat, cx + 6, ry + 2, pf_cw[1] - 10, 0, 0.2, 0.2, 0.2, 1, false); cx += pf_cw[1];
		localtime_r(&k->when, &tm); strftime(b, sizeof b, "%d/%m/%Y", &tm); ui_text(cr, ui_font, b, cx + 6, ry + 2, pf_cw[2] - 10, 0, 0.2, 0.2, 0.2, 1, false); cx += pf_cw[2];
		fmt3((double)k->size, b, sizeof b); ui_text(cr, ui_font, b, cx + 2, ry + 2, pf_cw[3] - 8, 2, 0.2, 0.2, 0.2, 1, false); cx += pf_cw[3];
		ui_text(cr, ui_font, k->ver, cx + 8, ry + 2, pf_cw[4] - 8, 0, 0.2, 0.2, 0.2, 1, false);
	}
	cairo_restore(cr);
	draw_top(cr);
}
static void pf_load_again(void) { free(pkgs); pkgs = NULL; n_pkgs = 0; pkg_sel = -1; pf_load(); }
static int pf_row_at(double x, double y) { double hy = TOP_H + 112; if (x < 200 || y < hy + 23) return -1; int i = (int)((y - hy - 23 + pkg_scroll) / 20); return i >= 0 && i < n_pkgs ? i : -1; }

/* ---- Printers (from CUPS: lpstat) and User Accounts (from the passwd database), in the Control Panel's frame ---- */
struct litem { char name[120], sub[120]; };
static struct litem litems[200]; static int n_litems, lsel = -1; static bool list_pending, list_busy; static double list_scroll;
/* kinds 0 printers, 1 users; 2 device manager, 3 bluetooth, 4 windows update, 5 firewall, 6 keyboard, 7 regional, 8 game controllers */
static void lpush(const char *n, const char *sub) { if (n_litems < 200) { snprintf(litems[n_litems].name, sizeof litems[0].name, "%s", n); snprintf(litems[n_litems].sub, sizeof litems[0].sub, "%s", sub ? sub : ""); n_litems++; } }
static void list_load_extra(void) {
	char l[512];
	if (list_kind == 2) {                                                  /* lspci -mm: slot "class" "vendor" "device" */
		FILE *f = popen("lspci -mm 2>/dev/null", "r");
		while (f && fgets(l, sizeof l, f)) { char *q[8]; int n = 0; char *c = l; while (n < 7 && (c = strchr(c, '"'))) { q[n++] = ++c; c = strchr(c, '"'); if (!c) break; *c++ = 0; } if (n >= 3) { lpush(q[2][0] ? q[2] : q[1], q[1]); } }
		if (f) pclose(f);
	} else if (list_kind == 3) {
		FILE *f = popen("timeout 3 bluetoothctl devices 2>/dev/null", "r");
		while (f && fgets(l, sizeof l, f)) { char mac[40]; int off = 0; if (sscanf(l, "Device %39s %n", mac, &off) >= 1 && off > 0) { l[strcspn(l, "\n")] = 0; char cmd[128], st[16] = ""; snprintf(cmd, sizeof cmd, "timeout 3 bluetoothctl info %s 2>/dev/null | grep -c 'Connected: yes'", mac); FILE *g = popen(cmd, "r"); if (g) { if (fgets(st, sizeof st, g)) {} pclose(g); } lpush(l + off, atoi(st) ? "Connected" : mac); } }
		if (f) pclose(f);
	} else if (list_kind == 5) {
		FILE *f = popen("iptables -S 2>&1", "r"); int rules = 0; bool denied = false;
		while (f && fgets(l, sizeof l, f)) { if (strstr(l, "ermission") || strstr(l, "root")) denied = true; else rules++; }
		if (f) pclose(f);
		if (denied) lpush("Windows Firewall status", "needs administrator rights to read"); else { char b[64]; snprintf(b, sizeof b, "%d rules active", rules); lpush("Windows Firewall is on", b); }
	} else if (list_kind == 6) {
		char lay[64] = "US"; const char *rt = getenv("XDG_RUNTIME_DIR"), *d = getenv("WAYLAND_DISPLAY"); char p[512]; snprintf(p, sizeof p, "%s/wayhorn-layout.%s", rt ? rt : "/tmp", d ? d : "0"); FILE *f = fopen(p, "r"); if (f) { if (fgets(lay, sizeof lay, f)) lay[strcspn(lay, "\n")] = 0; fclose(f); }
		lpush("Keyboard layout", lay); lpush("Repeat delay", "600 ms"); lpush("Repeat rate", "25 characters per second");
	} else if (list_kind == 7) {
		const char *lang = getenv("LANG"); lpush("Format", lang ? lang : "C"); char z[96] = "UTC", lk[PATH_MAX]; ssize_t n = readlink("/etc/localtime", lk, sizeof lk - 1); if (n > 0) { lk[n] = 0; char *q = strstr(lk, "zoneinfo/"); if (q) snprintf(z, sizeof z, "%s", q + 9); } lpush("Time zone", z);
		char b[64]; time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm); strftime(b, sizeof b, "%x  %X", &tm); lpush("Short date and time", b);
	} else if (list_kind == 8) {
		FILE *f = popen("grep -A4 -i 'N: Name=.*\\(controller\\|gamepad\\|joystick\\)' /proc/bus/input/devices 2>/dev/null | grep 'N: Name'", "r");
		while (f && fgets(l, sizeof l, f)) { char *q = strchr(l, '"'); if (q) { q++; q[strcspn(q, "\"\n")] = 0; lpush(q, "OK"); } }
		if (f) pclose(f);
	}
}
static void list_load(void) {
	n_litems = 0;
	if (list_kind >= 2) { list_load_extra(); return; }
	if (list_kind == 0) {
		FILE *f = popen("lpstat -p 2>/dev/null", "r"); char l[300];
		while (f && fgets(l, sizeof l, f) && n_litems < 24) { char n[96]; if (sscanf(l, "printer %95s", n) == 1) { struct litem *it = &litems[n_litems++]; snprintf(it->name, sizeof it->name, "%s", n); for (char *c = it->name; *c; c++) if (*c == '_') *c = ' '; snprintf(it->sub, sizeof it->sub, "%s", strstr(l, "idle") ? "Ready" : strstr(l, "disabled") ? "Offline" : "Printing"); } }
		if (f) pclose(f);
	} else {
		setpwent(); struct passwd *pw; while ((pw = getpwent()) && n_litems < 24) if (pw->pw_uid >= 1000 && pw->pw_uid < 60000) { struct litem *it = &litems[n_litems++]; snprintf(it->name, sizeof it->name, "%s", pw->pw_name); if (it->name[0] >= 'a' && it->name[0] <= 'z') it->name[0] -= 32; snprintf(it->sub, sizeof it->sub, "%s", getuid() == pw->pw_uid ? "Administrator" : "Standard user"); }
		endpwent();
	}
}
/* ---- classic tabbed dialogs: Keyboard Properties, Regional and Language Options, Game Controllers (from the VM) ---- */
static bool cd_mode; static int cd_kind, cd_tab, cd_drag, cd_sel = -1; static bool cd_dirty;
static double cd_t[3] = { 0.667, 0.967, 0.636 };                       /* repeat delay, repeat rate, cursor blink */
static struct rect cd_tabr[8], cd_ok, cd_cancel, cd_apply, cd_btn1, cd_btn2;
static cairo_surface_t *cd_png(const char *n) { static char names[48][24]; static cairo_surface_t *c[48]; for (int i = 0; i < 48; i++) { if (!names[i][0]) { char p[700]; snprintf(p, sizeof p, "%s/controlpanel/%s.png", ui_assets_dir(), n); c[i] = cairo_image_surface_create_from_png(p); if (cairo_surface_status(c[i]) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(c[i]); c[i] = NULL; } snprintf(names[i], sizeof names[i], "%s", n); return c[i]; }   /* a missing picture is NULL: an error surface would stop all drawing */ if (!strcmp(names[i], n)) return c[i]; } return NULL; }
static void cd_group(cairo_t *cr, const char *t, double x, double y, double w, double h) {
	cairo_set_source_rgb(cr, 0.86, 0.86, 0.88); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w, h); cairo_stroke(cr);
	if (t) { int tw = ui_text_width(ui_font, t) + 6; cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 6, y - 3, tw, 8); cairo_fill(cr); ui_text(cr, ui_font, t, x + 8, y - 8, tw, 0, 0, 0, 0, 1, false); }
}
static void cd_slider(cairo_t *cr, double t, double y, int ticks, bool focus) {
	cairo_set_source_rgb(cr, 0.62, 0.64, 0.68); cairo_rectangle(cr, 129.5, y - 1.5, 184, 3); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 0.95, 0.95, 0.96); cairo_rectangle(cr, 130, y - 1, 183, 2); cairo_fill(cr);
	if (ticks) { cairo_set_source_rgb(cr, 0.6, 0.6, 0.62); for (int i = 0; i <= ticks; i++) { double x = 133 + i * 176.0 / ticks; cairo_rectangle(cr, floor(x), y + 11, 1, 3); cairo_fill(cr); } }
	double x = 133 + t * 176;
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y - 10, 0, y + 8); if (focus) { cairo_pattern_add_color_stop_rgb(g, 0, 0.78, 0.92, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.45, 0.72, 0.9); } else { cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.78, 0.8, 0.82); }
	cairo_move_to(cr, x - 5.5, y - 10.5); cairo_line_to(cr, x + 5.5, y - 10.5); cairo_line_to(cr, x + 5.5, y + 3.5); cairo_line_to(cr, x, y + 9); cairo_line_to(cr, x - 5.5, y + 3.5); cairo_close_path(cr);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); cairo_set_source_rgb(cr, focus ? 0.2 : 0.45, focus ? 0.5 : 0.47, focus ? 0.7 : 0.5); cairo_stroke(cr);
}
static void cd_tabs(cairo_t *cr, const char **tn, int n, double pw, double ph) {
	double tx = 5;
	for (int i = 0; i < n; i++) {
		int tw = ui_text_width(ui_font, tn[i]) + 14; bool act = i == cd_tab;
		cd_tabr[i] = (struct rect){ tx, act ? 6 : 8, tw, act ? 23 : 21 };
		cairo_set_source_rgb(cr, act ? 1 : 0.93, act ? 1 : 0.93, act ? 1 : 0.94); cairo_rectangle(cr, tx + 0.5, cd_tabr[i].y + 0.5, tw - 1, cd_tabr[i].h); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		ui_text(cr, ui_font, tn[i], tx + 7, act ? 9 : 11, tw - 10, 0, 0, 0, 0, 1, false); tx += tw;
	}
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 4.5, 28.5, pw, ph); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, cd_tabr[cd_tab].x + 1, 28, cd_tabr[cd_tab].w - 2, 2); cairo_fill(cr);
}
static void cd_buttons(cairo_t *cr, double x0, double y, int n) {
	struct rect *bt[3] = { &cd_ok, &cd_cancel, &cd_apply }; static const char *bn[3] = { "OK", "Cancel", "Apply" };
	for (int i = 0; i < n; i++) { *bt[i] = (struct rect){ x0 + i * 81, y, 72, 21 }; bool en = i < 2 || cd_dirty, hot = inr(*bt[i], px, py) && en;
		ui_button_frame(cr, bt[i]->x, bt[i]->y, bt[i]->w, bt[i]->h, ui_button_state(en, hot, hot && mouse_down, i == 0));
		ui_text_mn(cr, ui_font, bn[i], bt[i]->x, bt[i]->y + 3, bt[i]->w, 1, en ? 0 : 0.55, en ? 0 : 0.55, en ? 0 : 0.55, 1, false); }
}
static void cd_pushbtn(cairo_t *cr, struct rect r, const char *t, bool en) { bool hot = en && inr(r, px, py); ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(en, hot, hot && mouse_down, false)); ui_text_mn(cr, ui_font, t, r.x, r.y + 3, r.w, 1, en ? 0 : 0.55, en ? 0 : 0.55, en ? 0 : 0.55, 1, false); }
static const char *cd_locname(char *out, size_t n) {
	const char *l = getenv("LC_ALL"); if (!l || !*l) l = getenv("LANG"); if (!l || !*l) l = "C";
	static const struct { const char *k, *v; } m[] = { { "en_US", "English (United States)" }, { "en_GB", "English (United Kingdom)" }, { "it_IT", "Italian (Italy)" }, { "de_DE", "German (Germany)" }, { "fr_FR", "French (France)" }, { "es_ES", "Spanish (Spain)" }, { "pt_BR", "Portuguese (Brazil)" }, { "pt_PT", "Portuguese (Portugal)" }, { "nl_NL", "Dutch (Netherlands)" }, { "ru_RU", "Russian (Russia)" }, { "ja_JP", "Japanese (Japan)" } };
	for (size_t i = 0; i < sizeof m / sizeof *m; i++) if (!strncmp(l, m[i].k, 5)) { snprintf(out, n, "%s", m[i].v); return out; }
	snprintf(out, n, "%s", l); return out;
}
static void cd_group_digits(const char *dp, const char *ts, char *out, size_t n) { const char *d = "123456789"; size_t L = strlen(d); out[0] = 0; for (size_t i = 0; i < L; i++) { char c[2] = { d[i], 0 }; if (i && (L - i) % 3 == 0) strncat(out, ts, n - strlen(out) - 1); strncat(out, c, n - strlen(out) - 1); } strncat(out, dp, n - strlen(out) - 1); strncat(out, "00", n - strlen(out) - 1); }
/* ---- Bluetooth Devices (bthprops.cpl) and the Add Bluetooth Device Wizard, laid out from reference screenshots; real data via bluetoothctl ----
   every call that waits for an answer has a timeout: without bluetoothd, bluetoothctl waits for ever */
struct btdev { char mac[20], name[96], icon[32]; bool conn, paired; };
static struct btdev bt[32]; static int nbt, bt_sel = -1, bt_page, bt_front; static bool bt_ready, bt_scanning, bt_pairing, bt_failed, bt_paired_ok; static time_t bt_scan_t; static char bt_err[96];
static bool bt_row1;                                                   /* Devices tab rows: which row sits in front */
static bool bt_cmd_ok(const char *c) { return system(c) == 0; }
static void bt_load(bool unpaired_only) {
	nbt = 0; char l[320]; FILE *f = popen("timeout 3 bluetoothctl devices 2>/dev/null", "r");
	while (f && nbt < 24 && fgets(l, sizeof l, f)) {
		char mac[24]; int off = 0; if (sscanf(l, "Device %23s %n", mac, &off) < 1 || off <= 0) continue; l[strcspn(l, "\n")] = 0;
		struct btdev *d = &bt[nbt]; memset(d, 0, sizeof *d); snprintf(d->mac, sizeof d->mac, "%s", mac); snprintf(d->name, sizeof d->name, "%s", l + off);
		char c[96], q[160]; snprintf(c, sizeof c, "timeout 3 bluetoothctl info %s 2>/dev/null", mac); FILE *g = popen(c, "r");
		while (g && fgets(q, sizeof q, g)) { if (strstr(q, "Connected: yes")) d->conn = true; if (strstr(q, "Paired: yes")) d->paired = true; char *i = strstr(q, "Icon: "); if (i) { snprintf(d->icon, sizeof d->icon, "%s", i + 6); d->icon[strcspn(d->icon, "\n")] = 0; } }
		if (g) pclose(g);
		if (unpaired_only && d->paired) continue;
		nbt++;
	}
	if (f) pclose(f);
}
static const char *bt_iconname(const struct btdev *d) { const char *i = d->icon; return strstr(i, "mouse") ? "bt_mouse" : strstr(i, "keyboard") ? "bt_keyboard" : strstr(i, "gaming") ? "bt_gamepad" : strstr(i, "headset") ? "bt_headset" : (strstr(i, "headphone") || strstr(i, "audio")) ? "bt_headphones" : strstr(i, "phone") ? "bt_phone" : "bt_computer"; }
static int bt_group(const struct btdev *d) { const char *i = d->icon; return (strstr(i, "mouse") || strstr(i, "keyboard") || strstr(i, "gaming") || strstr(i, "input")) ? 0 : strstr(i, "phone") ? 1 : strstr(i, "audio") ? 2 : 3; }
static void bt_scan_start(void) { if (system("bluetoothctl --timeout 12 scan on >/dev/null 2>&1 &")) {} bt_scanning = true; bt_scan_t = time(NULL); nbt = 0; bt_sel = -1; }
static void bt_poll(void) {
	if (!(cd_mode && cd_kind == 4)) return; static time_t last; time_t n = time(NULL); if (n == last) return; last = n;
	if (bt_page == 1 && bt_scanning) { bt_load(false); if (n - bt_scan_t > 13) bt_scanning = false; }
	if (bt_page == 2 && bt_pairing) { char c[96]; snprintf(c, sizeof c, "timeout 3 bluetoothctl info %s 2>/dev/null | grep -q 'Paired: yes'", bt[bt_sel].mac); if (bt_cmd_ok(c)) { bt_pairing = false; bt_page = 3; } else if (n - bt_scan_t > 30) { bt_pairing = false; bt_failed = true; snprintf(bt_err, sizeof bt_err, "The device did not accept the connection."); } }
}
static void bt_title(cairo_t *cr, const char *t, double x, double y) { ui_text(cr, "Segoe UI Bold 11", t, x, y, 400, 0, 0, 0, 0, 1, false); }
static bool bt_unnamed(const struct btdev *d) { int dash = 0; for (const char *c = d->name; *c; c++) if (*c == '-' || *c == ':') dash++; return dash >= 5; }
static void bt_footer(cairo_t *cr, double W, double H, const char *next, bool backen, bool nexten, bool canen) {
	ui_set_face(cr); cairo_rectangle(cr, 0, H - 40, W, 40); cairo_fill(cr); cairo_set_source_rgb(cr, 0.84, 0.84, 0.86); cairo_rectangle(cr, 0, H - 40, W, 1); cairo_fill(cr);
	cd_btn1 = (struct rect){ W - 240, H - 31, 74, 22 }; cd_btn2 = (struct rect){ W - 160, H - 31, 74, 22 }; cd_cancel = (struct rect){ W - 80, H - 31, 74, 22 };
	cd_pushbtn(cr, cd_btn1, "< Back", backen); cd_pushbtn(cr, cd_btn2, next, nexten); cd_pushbtn(cr, cd_cancel, "Cancel", canen);
}
static void bt_logo(cairo_t *cr, double x, double y, double sz) { cairo_surface_t *l = cd_png("bt_logo"); if (!l) return; cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, sz / cairo_image_surface_get_width(l), sz / cairo_image_surface_get_height(l)); cairo_set_source_surface(cr, l, 0, 0); cairo_paint(cr); cairo_restore(cr); }
static void draw_bt_dialog(cairo_t *cr, double W, double H) {
	ui_set_face(cr); cairo_paint(cr);
	static const char *tn[8] = { "Devices", "Options", "COM Ports", "Hardware", "Share", "PIM Interface", "Audio", "Dial-up" };
	for (int row = 0; row < 2; row++) {
		bool front = (row == 0) == !bt_row1; double y = front ? 22 : 4, tx = 4; int idx0 = row * 4;
		for (int i = 0; i < 4; i++) { double tw = (W - 8) / 4.0; int t = idx0 + i; bool act = t == cd_tab; struct rect rr = { tx, y - (act ? 2 : 0), tw, 19 + (act ? 2 : 0) }; cd_tabr[t] = rr;
			cairo_set_source_rgb(cr, act ? 1 : 0.93, act ? 1 : 0.93, act ? 1 : 0.94); cairo_rectangle(cr, rr.x + 0.5, rr.y + 0.5, rr.w - 1, rr.h); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			ui_text(cr, ui_font, tn[t], rr.x, rr.y + 3 + (act ? 0 : 1), rr.w, 1, 0, 0, 0, 1, false); tx += tw; }
	}
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 4.5, 41.5, W - 9, 328); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_stroke(cr);
	if (cd_tab == 0) {
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 13.5, 50.5, W - 27, 308); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		static const char *gn[4] = { "Peripherals (keyboards, mice, joysticks)", "Phones and modems", "Audio devices", "Other devices" }; double y = 56;
		cairo_save(cr); cairo_rectangle(cr, 14, 51, W - 28, 307); cairo_clip(cr);
		int order[4] = { 1, 0, 2, 3 };
		for (int oi = 0; oi < 4; oi++) { int gi = order[oi]; int cnt = 0; for (int i = 0; i < nbt; i++) if (bt_group(&bt[i]) == gi) cnt++; if (!cnt) continue;
			ui_text(cr, ui_font, gn[gi], 20, y, 260, 0, 0, 0.2, 0.55, 1, false); cairo_set_source_rgb(cr, 0.8, 0.84, 0.9); cairo_rectangle(cr, 24 + ui_text_width(ui_font, gn[gi]), y + 8, W - 48 - ui_text_width(ui_font, gn[gi]), 1); cairo_fill(cr); y += 22;
			for (int i = 0; i < nbt; i++) { if (bt_group(&bt[i]) != gi) continue; struct rect rr = { 16, y, W - 32, 44 }; if (bt_sel == i) ui_glass_hover(cr, rr.x, rr.y, rr.w, rr.h, 3, 1); else if (inr(rr, px, py)) ui_glass_hover(cr, rr.x, rr.y, rr.w, rr.h, 3, 0);
				cairo_surface_t *ic = cd_png(bt_iconname(&bt[i])); if (ic) { cairo_set_source_surface(cr, ic, 22, y + 2); cairo_paint(cr); }
				ui_text(cr, ui_font, bt[i].name, 76, y + 4, W - 100, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, bt[i].paired ? "Paired" : "Not paired", 76, y + 17, 200, 0, 0.5, 0.5, 0.5, 1, false); ui_text(cr, ui_font, bt[i].conn ? "Connected" : "Not connected", 76, y + 30, 200, 0, 0.5, 0.5, 0.5, 1, false); y += 48; } }
		if (!nbt) ui_text(cr, ui_font, bt_ready ? "No Bluetooth devices have been added." : "Loading...", 20, 58, W - 40, 0, 0.3, 0.3, 0.3, 1, false);
		cairo_restore(cr);
		cd_btn1 = (struct rect){ 14, 364, 75, 22 }; cd_btn2 = (struct rect){ 97, 364, 72, 22 }; cd_cancel = (struct rect){ 0, 0, 0, 0 };
		cd_pushbtn(cr, cd_btn1, "Add...", true); cd_pushbtn(cr, cd_btn2, "Remove", bt_sel >= 0); cd_pushbtn(cr, (struct rect){ W - 100, 364, 72, 22 }, "Properties", false);
	}
	cd_ok = (struct rect){ W - 247, 394, 72, 21 }; struct rect cn = { W - 166, 394, 72, 21 }, ap = { W - 85, 394, 72, 21 }; cd_apply = ap; cd_cancel = cn;
	bool ho = inr(cd_ok, px, py), hc = inr(cn, px, py); ui_button_frame(cr, cd_ok.x, cd_ok.y, 72, 21, ui_button_state(true, ho, ho && mouse_down, true)); ui_text_mn(cr, ui_font, "OK", cd_ok.x, cd_ok.y + 3, 72, 1, 0, 0, 0, 1, false);
	ui_button_frame(cr, cn.x, cn.y, 72, 21, ui_button_state(true, hc, hc && mouse_down, false)); ui_text_mn(cr, ui_font, "Cancel", cn.x, cn.y + 3, 72, 1, 0, 0, 0, 1, false);
	ui_button_frame(cr, ap.x, ap.y, 72, 21, ui_button_state(false, false, false, false)); ui_text_mn(cr, ui_font, "Apply", ap.x, ap.y + 3, 72, 1, 0.55, 0.55, 0.55, 1, false);
	(void)H;
}
static bool bt_ck;
static void draw_bt_wizard(cairo_t *cr, double W, double H) {
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	if (bt_page == 0 || bt_page == 3) {
		cairo_set_source_rgb(cr, 0 / 255.0, 133 / 255.0, 150 / 255.0); cairo_rectangle(cr, 0, 0, 162, H - 40); cairo_fill(cr); bt_logo(cr, 8, 40, 146);
		if (bt_page == 0) {
			bt_title(cr, "Welcome to the Add Bluetooth", 176, 12); bt_title(cr, "Device Wizard", 176, 32);
			static const char *tx[4] = { "Before proceeding, refer to the \"Bluetooth\"", "section of the device documentation. Then set up", "your device so that your computer can find it:", "" }; for (int i = 0; i < 3; i++) ui_text(cr, ui_font, tx[i], 176, 64 + i * 15, 296, 0, 0, 0, 0, 1, false);
			static const char *bl[4] = { "- Turn it on", "- Make it discoverable (visible)", "- Give it a name (optional)", "- Press the button on the bottom of the device" }; for (int i = 0; i < 4; i++) ui_text(cr, ui_font, bl[i], 180, 120 + i * 16, 290, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "  (keyboards and mice only)", 180, 184, 290, 0, 0, 0, 0, 1, false);
			struct rect ck = { 176, 214, 290, 16 }; ui_checkbox(cr, 176, 215, bt_ck, true, inr(ck, px, py), false); ui_text(cr, ui_font, "My device is set up and ready to be found.", 196, 213, 270, 0, 0, 0, 0, 1, false);
			cairo_surface_t *sh = icon("shield", 16); (void)sh; draw_icon(cr, "shield", 16, 176, H - 66); ui_text(cr, ui_font, "Add only Bluetooth devices that you trust.", 198, H - 66, 270, 0, 0, 0.35, 0.75, 1, false);
			bt_footer(cr, W, H, "Next >", false, bt_ck, true);
		} else {
			bt_title(cr, "Completing the Add Bluetooth", 176, 12); bt_title(cr, "Device Wizard", 176, 32);
			ui_text(cr, ui_font, "The Bluetooth device was successfully connected to your", 176, 64, 290, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "computer. Your computer and the device can communicate", 176, 79, 290, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "whenever they are near each other.", 176, 94, 290, 0, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, "To close this wizard, click Finish.", 176, H - 62, 290, 0, 0, 0, 0, 1, false);
			bt_footer(cr, W, H, "Finish", false, true, false);
		}
		return;
	}
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, 0, W, 58); cairo_fill(cr); cairo_set_source_rgb(cr, 0.84, 0.84, 0.86); cairo_rectangle(cr, 0, 58, W, 1); cairo_fill(cr); bt_logo(cr, W - 58, 6, 46);
	if (bt_page == 1) {
		bt_title(cr, "Select the Bluetooth device that you want to add.", 12, 22);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 22.5, 69.5, W - 46, 157); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		int n = 0; for (int i = 0; i < nbt; i++) { if (bt[i].paired || bt_unnamed(&bt[i])) continue; int col = n % 2, row = n / 2; struct rect rr = { 30 + col * 205, 76 + row * 44, 195, 40 }; if (bt_sel == i) { cairo_set_source_rgb(cr, 0.2, 0.55, 0.95); cairo_rectangle(cr, rr.x + 36, rr.y + 1, rr.w - 36, 38); cairo_fill(cr); } cairo_surface_t *ic = cd_png(bt_iconname(&bt[i])); if (ic) { cairo_save(cr); cairo_translate(cr, rr.x + 2, rr.y + 2); cairo_scale(cr, 0.75, 0.75); cairo_set_source_surface(cr, ic, 0, 0); cairo_paint(cr); cairo_restore(cr); }
			bool sel = bt_sel == i; ui_text(cr, ui_font, bt[i].name, rr.x + 40, rr.y + 5, 150, 0, sel ? 1 : 0, sel ? 1 : 0, sel ? 1 : 0, 1, false); ui_text(cr, ui_font, "New device", rr.x + 40, rr.y + 20, 150, 0, sel ? 1 : 0.5, sel ? 1 : 0.5, sel ? 1 : 0.5, 1, false); n++; }
		if (!n) ui_text(cr, ui_font, bt_scanning ? "Searching for Bluetooth devices..." : "No new Bluetooth devices were found.", 140, 140, 260, 0, 0.3, 0.3, 0.3, 1, false);
		cairo_surface_t *inf = cd_png("bt_info"); if (inf) { cairo_set_source_surface(cr, inf, 22, 240); cairo_paint(cr); }
		ui_text(cr, ui_font, "If you don't see the device that you want to add, make sure", 46, 238, 310, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "that it is turned on. Follow the setup instructions that", 46, 253, 310, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "came with the device, and then click Search Again.", 46, 268, 310, 0, 0, 0, 0, 1, false);
		cd_apply = (struct rect){ W - 124, 255, 92, 22 }; cd_pushbtn(cr, cd_apply, "Search Again", !bt_scanning);
		bt_footer(cr, W, H, "Next >", true, bt_sel >= 0, true);
	} else {
		bt_title(cr, "Windows is exchanging passkeys.", 12, 22);
		ui_text(cr, ui_font, "When instructed below, enter the passkey using your Bluetooth device.", 12, 78, W - 24, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Some devices pair without a passkey; Windows connects automatically.", 12, 106, W - 24, 0, 0, 0, 0, 1, false);
		ui_text(cr, "Segoe UI Bold 9", bt_failed ? "Connecting failed" : bt_pairing ? "Connecting..." : "Connecting...", 12, 160, 300, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, bt_failed ? bt_err : "Please follow any prompt on your Bluetooth device now.", 28, 182, W - 40, 0, 0, 0, 0, 1, false);
		if (!bt_failed) ui_text(cr, ui_font, "Installing Bluetooth device...", 28, 220, W - 40, 0, 0, 0, 0, 1, false);
		bt_footer(cr, W, H, "Next >", bt_failed, false, true);
	}
}
static void draw_bt(cairo_t *cr) { double W = cd_kind == 3 ? 358 : 474, H = cd_kind == 3 ? 444 : 336; if (cd_kind == 3) draw_bt_dialog(cr, W, H); else draw_bt_wizard(cr, W, H); }
static void bt_click(bool down) {
	if (down) return;
	double W = cd_kind == 3 ? 358 : 474;
	if (cd_kind == 3) {
		for (int i = 0; i < 8; i++) if (inr(cd_tabr[i], px, py)) { cd_tab = i; bt_row1 = i >= 4; }
		if (inr(cd_ok, px, py) || inr(cd_cancel, px, py)) { G.running = false; return; }
		if (cd_tab == 0) {
			if (inr(cd_btn1, px, py)) { if (system("wayhorn-explorer --btadd &")) {} }
			else if (bt_sel >= 0 && inr(cd_btn2, px, py)) { char c[96]; snprintf(c, sizeof c, "timeout 3 bluetoothctl remove %s >/dev/null 2>&1", bt[bt_sel].mac); if (system(c)) {} bt_load(false); bt_sel = -1; }
			else { bt_sel = -1; double y = 56; static const int order[4] = { 1, 0, 2, 3 }; for (int oi = 0; oi < 4; oi++) { int gi = order[oi], cnt = 0; for (int i = 0; i < nbt; i++) if (bt_group(&bt[i]) == gi) cnt++; if (!cnt) continue; y += 22; for (int i = 0; i < nbt; i++) { if (bt_group(&bt[i]) != gi) continue; if (inr((struct rect){ 16, y, W - 32, 44 }, px, py)) bt_sel = i; y += 48; } } }
		}
		return;
	}
	if (inr(cd_cancel, px, py) && bt_page != 3) { G.running = false; return; }
	if (bt_page == 0) { if (inr((struct rect){ 176, 214, 290, 16 }, px, py)) bt_ck = !bt_ck; else if (bt_ck && inr(cd_btn2, px, py)) { bt_page = 1; bt_scan_start(); } }
	else if (bt_page == 1) {
		int n = 0; for (int i = 0; i < nbt; i++) { if (bt[i].paired || bt_unnamed(&bt[i])) continue; struct rect rr = { 30 + (n % 2) * 205, 76 + (n / 2) * 44, 195, 40 }; if (inr(rr, px, py)) bt_sel = i; n++; }
		if (!bt_scanning && inr(cd_apply, px, py)) bt_scan_start();
		else if (inr(cd_btn1, px, py)) bt_page = 0;
		else if (bt_sel >= 0 && inr(cd_btn2, px, py)) { char c[220]; snprintf(c, sizeof c, "(bluetoothctl pair %s; bluetoothctl trust %s; bluetoothctl connect %s) >/dev/null 2>&1 &", bt[bt_sel].mac, bt[bt_sel].mac, bt[bt_sel].mac); if (system(c)) {} bt_page = 2; bt_pairing = true; bt_failed = false; bt_scan_t = time(NULL); }
	} else if (bt_page == 2) { if (bt_failed && inr(cd_btn1, px, py)) { bt_page = 1; bt_scan_start(); } }
	else if (bt_page == 3 && inr(cd_btn2, px, py)) G.running = false;
}

static char dp_name[160], dp_cat[80], dp_icon[40], dp_mfr[100], dp_loc[120], dp_slot[32];
static char dp_drv[80], dp_ver[100], dp_date[40], dp_prov[120]; static struct { int kind; char val[96]; } dp_res[40]; static int n_dpres; static double dp_scroll;
static void draw_devprops(cairo_t *cr);
static void dp_load(void);
static void dp_click(void);
static struct rect du_auto, du_browse;
static void dd_load(void);
static void draw_drvdetails(cairo_t *cr);
static void draw_drvupdate(cairo_t *cr);
static void draw_classic(cairo_t *cr) {
	if (cd_kind == 6) { draw_devprops(cr); return; }
	if (cd_kind == 7) { draw_drvdetails(cr); return; }
	if (cd_kind == 8) { draw_drvupdate(cr); return; }
	if (cd_kind >= 3) { draw_bt(cr); return; }
	ui_set_face(cr); cairo_paint(cr);
	if (cd_kind == 0) {
		static const char *tn[2] = { "Speed", "Hardware" }; cd_tabs(cr, tn, 2, 383, 357);
		if (cd_tab == 0) {
			cd_group(cr, "Character repeat", 19, 46, 355, 230);
			cairo_surface_t *a = cd_png("kb_delay"), *b = cd_png("kb_rate");
			if (a) { cairo_set_source_surface(cr, a, 41, 62); cairo_paint(cr); } if (b) { cairo_set_source_surface(cr, b, 41, 137); cairo_paint(cr); }
			ui_text(cr, ui_font, "Repeat delay:", 92, 68, 200, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Long", 92, 91, 40, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Short", 322, 91, 50, 0, 0, 0, 0, 1, false);
			if (cd_drag == 1) { cairo_set_source_rgb(cr, 0.25, 0.25, 0.25); cairo_set_dash(cr, (double[]){ 1, 1 }, 2, 0); } else cairo_set_source_rgb(cr, 0.25, 0.25, 0.25);
			cairo_set_dash(cr, (double[]){ 1, 1 }, 2, 0); cairo_rectangle(cr, 121.5, 91.5, 199, 22); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0);
			cd_slider(cr, cd_t[0], 102, 0, true);
			ui_text(cr, ui_font, "Repeat rate:", 92, 143, 200, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Slow", 92, 166, 40, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Fast", 322, 166, 50, 0, 0, 0, 0, 1, false);
			cd_slider(cr, cd_t[1], 177, 30, false);
			ui_text(cr, ui_font, "Click here and hold down a key to test repeat rate:", 39, 216, 330, 0, 0, 0, 0, 1, false);
			cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 40.5, 232.5, 314, 23); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.8, 0.8, 0.82); cairo_stroke(cr);
			cd_group(cr, "Cursor blink rate", 19, 290, 355, 73);
			cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, 52, 318, 1, 14); cairo_fill(cr);
			ui_text(cr, ui_font, "None", 105, 314, 50, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Fast", 322, 314, 50, 0, 0, 0, 0, 1, false); cd_slider(cr, cd_t[2], 326, 11, false);
		} else {
			cd_group(cr, "Keyboards", 19, 46, 355, 120);
			static char kbs[4][96]; static int nk = -1;
			if (nk < 0) { nk = 0; FILE *f = popen("grep -i 'N: Name=.*keyboard' /proc/bus/input/devices 2>/dev/null", "r"); char l[256]; while (f && nk < 4 && fgets(l, sizeof l, f)) { char *q = strchr(l, '"'); if (q) { q++; q[strcspn(q, "\"\n")] = 0; snprintf(kbs[nk++], 96, "%s", q); } } if (f) pclose(f); }
			for (int i = 0; i < nk; i++) ui_text(cr, ui_font, kbs[i], 32, 62 + i * 20, 330, 0, 0, 0, 0, 1, false);
			if (!nk) ui_text(cr, ui_font, "No keyboard was detected.", 32, 62, 330, 0, 0, 0, 0, 1, false);
		}
		cd_buttons(cr, 154, 394, 3);
	} else if (cd_kind == 1) {
		static const char *tn[4] = { "Formats", "Location", "Keyboards and Languages", "Administrative" }; cd_tabs(cr, tn, 4, 447, 447);
		if (cd_tab == 0) {
			char nm[96]; cd_locname(nm, sizeof nm); static bool sl; if (!sl) { sl = true; setlocale(LC_ALL, ""); }
			struct lconv *lc = localeconv(); const char *dp = lc->decimal_point && *lc->decimal_point ? lc->decimal_point : ".", *ts = lc->thousands_sep && *lc->thousands_sep ? lc->thousands_sep : (strcmp(dp, ".") ? "." : ",");
			char num[48], cur[64], tm_[48], sd[48], ld[96]; cd_group_digits(dp, ts, num, sizeof num);
			const char *cs = lc->currency_symbol && *lc->currency_symbol ? lc->currency_symbol : "\xc2\xa4"; snprintf(cur, sizeof cur, "%s %s", cs, num);
			time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm); strftime(tm_, sizeof tm_, "%X", &tm); strftime(sd, sizeof sd, "%x", &tm); strftime(ld, sizeof ld, "%A %d %B %Y", &tm);
			ui_text(cr, ui_font, "To change the way your computer displays numbers, currencies, dates, and", 17, 40, 430, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "time, select an entry from the format list.", 17, 55, 430, 0, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, "Current format:", 17, 86, 200, 0, 0, 0, 0, 1, false);
			ui_combo_frame(cr, 17, 105, 410, 22, true, inr((struct rect){ 17, 105, 410, 22 }, px, py), false); ui_text(cr, ui_font, nm, 21, 108, 380, 0, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, "Examples of how data is displayed using this format:", 17, 177, 420, 0, 0, 0, 0, 1, false);
			static const char *lb[5] = { "Number:", "Currency:", "Time:", "Short date:", "Long date:" }; const char *vl[5] = { num, cur, tm_, sd, ld };
			for (int i = 0; i < 5; i++) { ui_text(cr, ui_font, lb[i], 17, 215 + i * 30, 80, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, vl[i], 93, 215 + i * 30, 340, 0, 0, 0, 0, 1, false); }
			cd_btn1 = (struct rect){ 270, 380, 157, 21 }; cd_pushbtn(cr, cd_btn1, "Customize this format...", true);
			ui_text(cr, ui_font, "For additional formats, keyboards, and tools, go to the", 20, 438, 330, 0, 0, 0, 0, 1, false);
			int w1 = ui_text_width(ui_font, "For additional formats, keyboards, and tools, go to the "); ui_text(cr, ui_font, "Gentoo wiki", 20 + w1, 438, 120, 0, 0, 0.4, 0.8, 1, false); ui_text(cr, ui_font, ".", 20 + w1 + ui_text_width(ui_font, "Gentoo wiki"), 438, 10, 0, 0, 0, 0, 1, false);
		} else {
			const char *tx[4][2] = { { "", "" }, { "Specify your location to get local information such as news and weather.", "Home location:" }, { "To change your keyboard layout or input method, use the Keyboard Properties", "in the Control Panel." }, { "These settings affect the whole system, not only your account.", "Changing them requires administrator rights." } };
			ui_text(cr, ui_font, tx[cd_tab][0], 17, 40, 430, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, tx[cd_tab][1], 17, 62, 430, 0, 0, 0, 0, 1, false);
			if (cd_tab == 1) { char z[96] = "UTC", lk[PATH_MAX]; ssize_t n = readlink("/etc/localtime", lk, sizeof lk - 1); if (n > 0) { lk[n] = 0; char *q = strstr(lk, "zoneinfo/"); if (q) snprintf(z, sizeof z, "%s", q + 9); } ui_combo_frame(cr, 17, 84, 300, 22, true, false, false); ui_text(cr, ui_font, z, 21, 87, 270, 0, 0, 0, 0, 1, false); }
		}
		cd_buttons(cr, 217, 483, 3);
	} else {
		cairo_surface_t *ic = cd_png("gamepad"); if (ic) { cairo_set_source_surface(cr, ic, 9, 14); cairo_paint(cr); }
		ui_text(cr, ui_font, "These settings help you configure the game controllers installed on", 45, 11, 345, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "your computer.", 45, 24, 325, 0, 0, 0, 0, 1, false);
		cd_group(cr, "Installed game controllers", 10, 62, 355, 184);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 20.5, 73.5, 334, 128); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		cairo_pattern_t *g = cairo_pattern_create_linear(0, 74, 0, 96); cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.93, 0.94, 0.95); cairo_set_source(cr, g); cairo_rectangle(cr, 21, 74, 333, 22); cairo_fill(cr); cairo_pattern_destroy(g);
		cairo_set_source_rgb(cr, 0.85, 0.85, 0.87); cairo_rectangle(cr, 269, 74, 1, 22); cairo_fill(cr); ui_text(cr, ui_font, "Controller", 27, 79, 200, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Status", 275, 79, 70, 0, 0, 0, 0, 1, false);
		for (int i = 0; i < n_litems && i < 6; i++) { struct rect rr = { 22, 97 + i * 18, 331, 18 }; if (cd_sel == i) ui_glass_hover(cr, rr.x, rr.y, rr.w, rr.h, 2, 1); ui_text(cr, ui_font, litems[i].name, 27, 99 + i * 18, 235, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, litems[i].sub, 275, 99 + i * 18, 75, 0, 0, 0, 0, 1, false); }
		cd_btn1 = (struct rect){ 155, 218, 96, 21 }; cd_btn2 = (struct rect){ 259, 218, 96, 21 };
		cd_pushbtn(cr, cd_btn1, "Advanced...", true); cd_pushbtn(cr, cd_btn2, "Properties", cd_sel >= 0);
		cd_ok = (struct rect){ 292, 262, 72, 21 }; bool hot = inr(cd_ok, px, py); ui_button_frame(cr, cd_ok.x, cd_ok.y, cd_ok.w, cd_ok.h, ui_button_state(true, hot, hot && mouse_down, true)); ui_text_mn(cr, ui_font, "OK", cd_ok.x, cd_ok.y + 3, cd_ok.w, 1, 0, 0, 0, 1, false);
	}
}
/* Keyboard Properties: repeat delay (Vista's four steps, 1000 to 250 ms) and rate (2.5 to 30 keys a second) go to
   ~/.config/wayhorn/keyboard, which the compositor reads again on "keyboard reload"; the cursor blink rate goes to GTK's settings */
static void kb_path(char *o, size_t n) { snprintf(o, n, "%s/.config/wayhorn/keyboard", g_get_home_dir()); }
static void cd_load_kb(void) {
	char p[600], l[128]; kb_path(p, sizeof p); FILE *f = fopen(p, "r"); if (!f) return;
	while (fgets(l, sizeof l, f)) {
		int v;
		if (sscanf(l, "repeat_delay=%d", &v) == 1) cd_t[0] = fmin(1, fmax(0, round((1000 - v) / 250.0) / 3));
		else if (sscanf(l, "repeat_rate=%d", &v) == 1) cd_t[1] = fmin(1, fmax(0, round((v - 2.5) / 27.5 * 30) / 30));
		else if (sscanf(l, "cursor_blink=%d", &v) == 1) cd_t[2] = fmin(1, fmax(0, v / 11.0));
	}
	fclose(f);
}
static void cd_ipc(const char *msg) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *wd = getenv("WAYLAND_DISPLAY"); if (!rt) return;
	int fd = socket(AF_UNIX, SOCK_DGRAM, 0); if (fd < 0) return;
	struct sockaddr_un a; memset(&a, 0, sizeof a); a.sun_family = AF_UNIX;
	snprintf(a.sun_path, sizeof a.sun_path, "%s/wayhorn-compositor.%s.sock", rt, wd ? wd : "wayland-0");
	if (sendto(fd, msg, strlen(msg), 0, (struct sockaddr *)&a, sizeof a) < 0) { }
	close(fd);
}
static void cd_apply_kb(void) {
	if (cd_kind != 0 || !cd_dirty) return;
	int delay = (int)lround(1000 - cd_t[0] * 750), rate = (int)lround(2.5 + cd_t[1] * 27.5), blink = (int)lround(cd_t[2] * 11);
	char p[600]; kb_path(p, sizeof p);
	{ char d[600]; snprintf(d, sizeof d, "%s/.config/wayhorn", g_get_home_dir()); g_mkdir_with_parents(d, 0755); }
	{ /* rewrite only our three lines: the layouts, numlock and anything else in the file stay as they were */
		GString *keep = g_string_new(NULL); char l[512];
		FILE *in = fopen(p, "r");
		if (in) { while (fgets(l, sizeof l, in)) if (strncmp(l, "repeat_delay=", 13) && strncmp(l, "repeat_rate=", 12) && strncmp(l, "cursor_blink=", 13)) g_string_append(keep, l); fclose(in); }
		FILE *f = fopen(p, "w");
		if (f) { fputs(keep->str, f); if (keep->len && keep->str[keep->len - 1] != '\n') fputc('\n', f); fprintf(f, "repeat_delay=%d\nrepeat_rate=%d\ncursor_blink=%d\n", delay, rate, blink); fclose(f); }
		g_string_free(keep, TRUE);
	}
	cd_ipc("keyboard reload");
	char *gs = g_find_program_in_path("gsettings"); bool have_gs = gs != NULL; g_free(gs);
	if (have_gs) {                        /* None turns blinking off; Fast is a 400 ms cycle, the slowest 2.2 s */
		char c[300]; snprintf(c, sizeof c, "gsettings set org.gnome.desktop.interface cursor-blink %s >/dev/null 2>&1 &&"
			" gsettings set org.gnome.desktop.interface cursor-blink-time %d >/dev/null 2>&1 &", blink ? "true" : "false", blink ? (int)(2 * (1200 - cd_t[2] * 1000)) : 1200);
		if (system(c)) {}
	}
	cd_dirty = false;
}
static void cd_slide_at(double x) { double t = fmin(1, fmax(0, (x - 133) / 176)); int steps[3] = { 3, 30, 11 }; if (cd_drag >= 1) { cd_t[cd_drag - 1] = round(t * steps[cd_drag - 1]) / steps[cd_drag - 1]; cd_dirty = true; } }
static bool cd_click(bool down) {
	if (cd_kind == 3 || cd_kind == 4) { bt_click(down); return true; }
	if (down) { if (cd_kind == 0 && cd_tab == 0) { static const double ys[3] = { 102, 177, 326 }; for (int i = 0; i < 3; i++) if (py > ys[i] - 12 && py < ys[i] + 14 && px > 120 && px < 322) { cd_drag = i + 1; cd_slide_at(px); } } return true; }
	cd_drag = 0;
	int nt = cd_kind == 0 ? 2 : cd_kind == 1 ? 4 : cd_kind == 6 ? 4 : 0; for (int i = 0; i < nt; i++) if (inr(cd_tabr[i], px, py)) cd_tab = i;
	if (cd_kind == 6) dp_click();
	if (cd_kind == 8) { if (inr(du_auto, px, py)) { if (system("wayhorn-explorer --update &")) {} G.running = false; return true; } if (inr(du_browse, px, py)) { FILE *z = popen("zenity --file-selection --directory --title='Browse for driver software' 2>/dev/null", "r"); char dir[600] = ""; if (z) { if (fgets(dir, sizeof dir, z)) dir[strcspn(dir, "\n")] = 0; pclose(z); } if (dir[0]) { char c2[900]; snprintf(c2, sizeof c2, "test -f '%s/dkms.conf' && wayhorn-cmd sh -c \"sudo dkms add '%s'; echo; echo Press Enter to close; read x\" || zenity --error --title='Device Manager' --text='The selected folder does not contain driver software (no dkms.conf).' &", dir, dir); if (system(c2)) {} } G.running = false; return true; } }
	if (inr(cd_ok, px, py)) { cd_apply_kb(); G.running = false; } else if (cd_kind != 2 && inr(cd_cancel, px, py)) G.running = false; else if (cd_kind == 0 && cd_dirty && inr(cd_apply, px, py)) cd_apply_kb();
	if (cd_kind == 2) { cd_sel = -1; for (int i = 0; i < n_litems && i < 6; i++) if (inr((struct rect){ 22, 97 + i * 18, 331, 18 }, px, py)) cd_sel = i; }
	return true;
}

/* ---- Device Manager (devmgmt.msc): the MMC tree of hardware classes, filled from lspci, sysfs and /proc ---- */
static bool dm_mode;
#define DM_CATS 19
static const struct { const char *name, *icon; } dm_cat[DM_CATS] = { { "Batteries", "dm_battery" }, { "Computer", "dm_computer" }, { "Disk drives", "dm_disk" }, { "Display adapters", "dm_display" }, { "DVD/CD-ROM drives", "dm_dvd" }, { "Human Interface Devices", "dm_hid" }, { "IDE ATA/ATAPI controllers", "dm_ide" }, { "Keyboards", "dm_keyboard" }, { "Mice and other pointing devices", "dm_mouse" }, { "Monitors", "dm_monitor" }, { "Network adapters", "dm_network" }, { "Processors", "dm_cpu" }, { "Sound, video and game controllers", "dm_sound" }, { "Storage controllers", "dm_storage" }, { "System devices", "dm_computer" }, { "Universal Serial Bus controllers", "dm_usb" }, { "Bluetooth Radios", "dm_bluetooth" }, { "Imaging devices", "dm_imaging" }, { "Universal Serial Bus devices", "dm_usb" } };
/* the order Vista lists them in (alphabetical) */
static const int dm_order[DM_CATS] = { 0, 16, 1, 2, 3, 4, 5, 6, 17, 7, 8, 9, 10, 11, 12, 13, 14, 15, 18 };
struct dmitem { char name[120]; int cat; char mfr[100], loc[120], slot[32]; };
static struct dmitem dmi[600]; static int n_dmi, dm_sel = -2, dm_root_open = 1; static bool dm_open[DM_CATS]; static double dm_scroll;
static void dm_push(int cat, const char *n) { if (n_dmi >= 600 || !n[0]) return; for (int i = 0; i < n_dmi; i++) if (dmi[i].cat == cat && !strcmp(dmi[i].name, n) && cat != 11) return; dmi[n_dmi].cat = cat; snprintf(dmi[n_dmi].name, sizeof dmi[0].name, "%s", n); dmi[n_dmi].mfr[0] = dmi[n_dmi].loc[0] = dmi[n_dmi].slot[0] = 0; n_dmi++; }
static void dm_meta(const char *mfr, const char *loc) { if (n_dmi <= 0) return; struct dmitem *d = &dmi[n_dmi - 1]; if (!d->mfr[0] && mfr) snprintf(d->mfr, sizeof d->mfr, "%s", mfr); if (!d->loc[0] && loc) snprintf(d->loc, sizeof d->loc, "%s", loc); }
static char *dm_rd(const char *path, char *buf, size_t n) { buf[0] = 0; FILE *f = fopen(path, "r"); if (f) { if (fgets(buf, n, f)) buf[strcspn(buf, "\n")] = 0; fclose(f); } while (*buf == ' ') memmove(buf, buf + 1, strlen(buf)); for (int i = strlen(buf) - 1; i >= 0 && buf[i] == ' '; i--) buf[i] = 0; return buf; }
static void dm_load(void) {
	n_dmi = 0; char l[512], b[200], pth[300];
	FILE *f = popen("lspci -mm 2>/dev/null", "r");
	while (f && fgets(l, sizeof l, f)) {
		char *q[8]; int n = 0; char *c = l; while (n < 7 && (c = strchr(c, '"'))) { q[n++] = ++c; c = strchr(c, '"'); if (!c) break; *c++ = 0; }
		if (n < 3) continue; const char *cl = q[0], *nm = q[2][0] ? q[2] : q[1]; int cat = 14;      /* lspci -mm: "class" "vendor" "device" */
		if (strstr(cl, "VGA") || strstr(cl, "3D controller") || strstr(cl, "Display controller")) cat = 3;
		else if (strstr(cl, "SATA") || strstr(cl, "IDE")) cat = 6;
		else if (strstr(cl, "Non-Volatile") || strstr(cl, "RAID") || strstr(cl, "SCSI") || strstr(cl, "Mass storage")) cat = 13;
		else if (strstr(cl, "Ethernet") || strstr(cl, "Network controller")) cat = 10;
		else if (strstr(cl, "Audio") || strstr(cl, "Multimedia")) cat = 12;
		else if (strstr(cl, "USB")) cat = 15;
		dm_push(cat, nm);
		{ unsigned bus = 0, dev = 0, fn = 0; char loc[100] = "PCI"; if (sscanf(l, "%x:%x.%x", &bus, &dev, &fn) == 3 || sscanf(l, "%*x:%x:%x.%x", &bus, &dev, &fn) == 3) snprintf(loc, sizeof loc, "PCI bus %u, device %u, function %u", bus, dev, fn); dm_meta(q[1], loc); { char sl[32]; int k = 0; while (l[k] && l[k] != ' ' && k < 20) k++; snprintf(sl, sizeof sl, "%s%.*s", strchr(l, ':') != strrchr(l, ':') && strchr(l, ':') < l + k && strchr(strchr(l, ':') + 1, ':') && strchr(strchr(l, ':') + 1, ':') < l + k ? "" : "0000:", k, l); if (n_dmi > 0) snprintf(dmi[n_dmi - 1].slot, sizeof dmi[0].slot, "%s", sl); } }
	}
	if (f) pclose(f);
	f = fopen("/proc/cpuinfo", "r"); char model[120] = "Processor";
	while (f && fgets(l, sizeof l, f)) { if (!strncmp(l, "model name", 10)) { char *c = strchr(l, ':'); if (c) { c++; while (*c == ' ') c++; c[strcspn(c, "\n")] = 0; snprintf(model, sizeof model, "%s", c); } } if (!strncmp(l, "processor", 9)) { dm_push(11, model); } }
	if (f) fclose(f);
	for (int i = 0; i < n_dmi; i++) if (dmi[i].cat == 11) snprintf(dmi[i].name, sizeof dmi[0].name, "%s", model);
	f = popen("grep -E 'N: Name=|H: Handlers=' /proc/bus/input/devices 2>/dev/null", "r"); char nm[120] = "";
	while (f && fgets(l, sizeof l, f)) {
		if (!strncmp(l, "N: Name=", 8)) { char *c = strchr(l, '"'); if (c) { c++; c[strcspn(c, "\"\n")] = 0; snprintf(nm, sizeof nm, "%s", c); } }
		else if (nm[0]) { bool kbd = strstr(l, "kbd") != NULL, mouse = strstr(l, "mouse") != NULL; char low[120]; snprintf(low, sizeof low, "%s", nm); for (char *c = low; *c; c++) *c = tolower(*c);
			int cat = (strstr(low, "system control") || strstr(low, "consumer control")) ? 5 : (strstr(low, "mouse") || strstr(low, "touchpad") || strstr(low, "trackpad") || strstr(low, "pointer")) ? 8 : (strstr(low, "keyboard") || (kbd && !mouse && strstr(low, "key"))) ? 7 : (strstr(low, "power button") || strstr(low, "sleep button") || strstr(low, "lid") || strstr(low, "pc speaker") || strstr(low, "video bus") || strstr(low, "hdmi") || strstr(low, "dp,")) ? -1 : 5;
			if (cat >= 0) dm_push(cat, nm); nm[0] = 0; }
	}
	if (f) pclose(f);
	DIR *d = opendir("/sys/block"); struct dirent *e;
	while (d && (e = readdir(d))) { if (e->d_name[0] == '.' || !strncmp(e->d_name, "loop", 4) || !strncmp(e->d_name, "ram", 3) || !strncmp(e->d_name, "zram", 4) || !strncmp(e->d_name, "dm-", 3)) continue;
		snprintf(pth, sizeof pth, "/sys/block/%s/device/model", e->d_name); dm_rd(pth, b, sizeof b); if (!b[0]) { snprintf(pth, sizeof pth, "/sys/block/%s/device/name", e->d_name); dm_rd(pth, b, sizeof b); } if (!b[0]) snprintf(b, sizeof b, "%s", e->d_name);
		dm_push(!strncmp(e->d_name, "sr", 2) ? 4 : 2, b); }
	if (d) closedir(d);
	d = opendir("/sys/class/power_supply");
	while (d && (e = readdir(d))) { if (e->d_name[0] == '.') continue; snprintf(pth, sizeof pth, "/sys/class/power_supply/%s/type", e->d_name); dm_rd(pth, b, sizeof b); if (strcmp(b, "Battery")) continue; snprintf(pth, sizeof pth, "/sys/class/power_supply/%s/model_name", e->d_name); dm_rd(pth, b, sizeof b); if (!b[0]) snprintf(b, sizeof b, "%s", e->d_name); dm_push(0, b); }
	if (d) closedir(d);
	d = opendir("/sys/class/drm");
	while (d && (e = readdir(d))) { char *dash = strchr(e->d_name, '-'); if (strncmp(e->d_name, "card", 4) || !dash) continue; snprintf(pth, sizeof pth, "/sys/class/drm/%s/status", e->d_name); dm_rd(pth, b, sizeof b); if (strcmp(b, "connected")) continue; char nmx[140]; snprintf(nmx, sizeof nmx, "Generic PnP Monitor (%s)", dash + 1); dm_push(9, nmx); }
	if (d) closedir(d);
	/* USB: root hubs and hubs under the controllers; every other device under the category Vista would put it in */
	d = opendir("/sys/bus/usb/devices");
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue; char prodn[160], cls[16], man[120];
		snprintf(pth, sizeof pth, "/sys/bus/usb/devices/%s/product", e->d_name); dm_rd(pth, prodn, sizeof prodn); if (!prodn[0]) continue;
		snprintf(pth, sizeof pth, "/sys/bus/usb/devices/%s/bDeviceClass", e->d_name); dm_rd(pth, cls, sizeof cls);
		snprintf(pth, sizeof pth, "/sys/bus/usb/devices/%s/manufacturer", e->d_name); dm_rd(pth, man, sizeof man);
		if (!strncmp(e->d_name, "usb", 3)) { dm_push(15, "USB Root Hub"); continue; }
		if (!strcmp(cls, "09")) { dm_push(15, "Generic USB Hub"); continue; }
		if (!strcmp(cls, "e0") || strstr(prodn, "Bluetooth")) { dm_push(16, prodn); continue; }
		if (strstr(prodn, "Keyboard") || strstr(prodn, "Mouse")) continue;                      /* already under Keyboards / Mice from the input list */
		char nm2[200]; snprintf(nm2, sizeof nm2, "%s", prodn); (void)man;
		dm_push(18, nm2); dm_meta(man, "on USB device");
	}
	if (d) closedir(d);
	d = opendir("/sys/class/bluetooth");
	while (d && (e = readdir(d))) { if (e->d_name[0] == '.') continue; bool have = false; for (int i = 0; i < n_dmi; i++) if (dmi[i].cat == 16) have = true; if (!have) dm_push(16, "Bluetooth Radio"); }
	if (d) closedir(d);
	d = opendir("/sys/class/video4linux");                                                    /* cameras and capture devices (each shows twice: video + metadata) */
	while (d && (e = readdir(d))) { if (e->d_name[0] == '.') continue; snprintf(pth, sizeof pth, "/sys/class/video4linux/%s/name", e->d_name); dm_rd(pth, b, sizeof b); dm_push(17, b); }
	if (d) closedir(d);
	f = fopen("/proc/asound/cards", "r");                                                      /* sound cards, USB ones included */
	while (f && fgets(l, sizeof l, f)) { char *c1 = strstr(l, "]: "); if (c1) { c1 += 3; c1[strcspn(c1, "\n")] = 0; char *dash = strstr(c1, " - "); dm_push(12, dash ? dash + 3 : c1); } }
	if (f) fclose(f);
	d = opendir("/sys/class/net");                                                             /* virtual network adapters (physical ones come from PCI) */
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.' || !strcmp(e->d_name, "lo")) continue; snprintf(pth, sizeof pth, "/sys/class/net/%s/device", e->d_name);
		if (access(pth, F_OK) == 0) continue; char nn[160]; snprintf(nn, sizeof nn, "Virtual Network Adapter (%s)", e->d_name); dm_push(10, nn);
	}
	if (d) closedir(d);
	char vend[100], prod[100]; dm_rd("/sys/class/dmi/id/sys_vendor", vend, sizeof vend); dm_rd("/sys/class/dmi/id/product_name", prod, sizeof prod); char cn[220]; snprintf(cn, sizeof cn, "%s", prod[0] ? prod : "ACPI x64-based PC"); dm_push(1, cn); (void)vend;
	if (!dm_open[0] && !dm_open[1]) {}
}
#define DM_ROW 18
static int dm_rows(int *kind, int *idx) { int r = 0; if (kind) { kind[r] = -1; idx[r] = 0; } r++; if (!dm_root_open) return r;
	for (int oc = 0; oc < DM_CATS; oc++) { int c = dm_order[oc]; int cnt = 0; for (int i = 0; i < n_dmi; i++) if (dmi[i].cat == c) cnt++; if (!cnt) continue; if (kind) { kind[r] = 0; idx[r] = c; } r++;
		if (dm_open[c]) for (int i = 0; i < n_dmi; i++) if (dmi[i].cat == c) { if (kind) { kind[r] = 1; idx[r] = i; } r++; } }
	return r; }
static void dm_expander(cairo_t *cr, double cx, double cy, bool open) {
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, cx - 4, cy - 4, 9, 9); cairo_fill(cr); cairo_set_source_rgb(cr, 0.55, 0.57, 0.6); cairo_set_line_width(cr, 1); cairo_rectangle(cr, cx - 3.5, cy - 3.5, 8, 8); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 0.1, 0.1, 0.1); cairo_rectangle(cr, cx - 2, cy, 5, 1); cairo_fill(cr); if (!open) cairo_rectangle(cr, cx, cy - 2, 1, 5), cairo_fill(cr);
}
static void draw_devmgr(cairo_t *cr) {
	double W = G.w, H = G.h, treeTop = 53, treeBot = H - 21;
	ui_set_face(cr); cairo_paint(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 2, 0, 22); cairo_pattern_add_color_stop_rgb(g, 0, 249 / 255.0, 250 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 211 / 255.0, 218 / 255.0, 237 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 211 / 255.0, 218 / 255.0, 237 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, 2, W, 21); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, 244 / 255.0, 247 / 255.0, 252 / 255.0); cairo_rectangle(cr, 0, 23, W, 1); cairo_fill(cr);
	g = cairo_pattern_create_linear(0, 24, 0, 46); cairo_pattern_add_color_stop_rgb(g, 0, 211 / 255.0, 218 / 255.0, 237 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 225 / 255.0, 230 / 255.0, 246 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, 24, W, 23); cairo_fill(cr); cairo_pattern_destroy(g);
	static const char *mn[4] = { "File", "Action", "View", "Help" }; static const double mx[4] = { 8, 42, 93, 133 };
	for (int i = 0; i < 4; i++) ui_text(cr, ui_font, mn[i], mx[i], 4, 60, 0, 0, 0, 0, 1, false);
	cairo_surface_t *tb = cd_png("dm_toolbar"); if (tb) { cairo_set_source_surface(cr, tb, 1, 26); cairo_paint(cr); }
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, treeTop, W, treeBot - treeTop); cairo_fill(cr);
	cairo_set_source_rgb(cr, 105 / 255.0, 105 / 255.0, 105 / 255.0); cairo_rectangle(cr, 0, treeTop - 1, W, 1); cairo_fill(cr);
	static int kind[700], idx[700]; int nr = dm_rows(kind, idx);
	cairo_save(cr); cairo_rectangle(cr, 0, treeTop, W, treeBot - treeTop); cairo_clip(cr);
	for (int r = 0; r < nr; r++) {
		double cy = 62 + r * DM_ROW - dm_scroll; if (cy < treeTop - 10 || cy > treeBot + 10) continue; double ty = cy - 8;
		bool sel = dm_sel == r;
		if (kind[r] == -1) {
			dm_expander(cr, 14, cy, dm_root_open); cairo_surface_t *ic = cd_png("dm_computer"); if (ic) { cairo_set_source_surface(cr, ic, 22, cy - 8); cairo_paint(cr); }
			char hn[100] = "localhost"; if (gethostname(hn, sizeof hn) != 0) snprintf(hn, sizeof hn, "localhost"); for (char *c = hn; *c; c++) *c = toupper(*c); int tw = ui_text_width(ui_font, hn);
			if (sel) { cairo_set_source_rgb(cr, 0.2, 0.55, 0.95); cairo_rectangle(cr, 42, ty + 1, tw + 4, 16); cairo_fill(cr); }
			ui_text(cr, ui_font, hn, 44, ty, 400, 0, sel ? 1 : 0, sel ? 1 : 0, sel ? 1 : 0, 1, false);
		} else if (kind[r] == 0) {
			int c = idx[r]; dm_expander(cr, 31, cy, dm_open[c]); cairo_surface_t *ic = cd_png(dm_cat[c].icon); if (ic) { cairo_set_source_surface(cr, ic, 40, cy - 8); cairo_paint(cr); }
			int tw = ui_text_width(ui_font, dm_cat[c].name); if (sel) { cairo_set_source_rgb(cr, 0.2, 0.55, 0.95); cairo_rectangle(cr, 60, ty + 1, tw + 4, 16); cairo_fill(cr); }
			ui_text(cr, ui_font, dm_cat[c].name, 62, ty, 500, 0, sel ? 1 : 0, sel ? 1 : 0, sel ? 1 : 0, 1, false);
		} else {
			int i = idx[r]; cairo_surface_t *ic = cd_png(dm_cat[dmi[i].cat].icon); if (ic) { cairo_set_source_surface(cr, ic, 58, cy - 8); cairo_paint(cr); }
			int tw = ui_text_width(ui_font, dmi[i].name); if (sel) { cairo_set_source_rgb(cr, 0.2, 0.55, 0.95); cairo_rectangle(cr, 78, ty + 1, tw + 4, 16); cairo_fill(cr); }
			ui_text(cr, ui_font, dmi[i].name, 80, ty, W - 100, 0, sel ? 1 : 0, sel ? 1 : 0, sel ? 1 : 0, 1, false);
		}
	}
	cairo_restore(cr);
	cairo_set_source_rgb(cr, 241 / 255.0, 237 / 255.0, 237 / 255.0); cairo_rectangle(cr, 0, treeBot, W, H - treeBot); cairo_fill(cr);
	cairo_set_source_rgb(cr, 215 / 255.0, 215 / 255.0, 215 / 255.0); cairo_rectangle(cr, W - 220, treeBot + 2, 1, 17); cairo_rectangle(cr, W - 87, treeBot + 2, 1, 17); cairo_fill(cr);
}
static void dm_open_props(int itemrow);
static void dm_click(uint32_t t) {
	static int kind[700], idx[700]; static uint32_t last_t; static int last_r = -1;
	if (py >= 26 && py < 46 && px > 100 && px < 160 && dm_sel >= 0) { dm_open_props(dm_sel); return; }       /* the toolbar's Properties button */
	if (py >= 26 && py < 46 && px > 62 && px < 85) { dm_load(); return; }                                     /* Scan for hardware changes */
	int nr = dm_rows(kind, idx); int r = (int)floor((py - 62 + DM_ROW / 2 + dm_scroll) / DM_ROW); if (py < 53 || r < 0 || r >= nr) return;
	if (r == last_r && t - last_t < (uint32_t)ui_double_click_ms() && kind[r] == 1) { dm_open_props(r); last_r = -1; return; }
	last_r = r; last_t = t;
	dm_sel = r;
	if (kind[r] == -1 && px >= 9 && px <= 19) dm_root_open = !dm_root_open; else if (kind[r] == 0 && px >= 26 && px <= 36) dm_open[idx[r]] = !dm_open[idx[r]];
}

/* a device's Properties (General / Driver / Details), opened as its own window: wayhorn-explorer --devprops NAME CATEGORY ICON MANUFACTURER LOCATION */
static void dp_load(void) {                                            /* the driver and resources of a PCI device, from sysfs and modinfo */
	struct utsname un; uname(&un); snprintf(dp_ver, sizeof dp_ver, "%s", un.release); snprintf(dp_date, sizeof dp_date, "Not available"); snprintf(dp_prov, sizeof dp_prov, "%s", dp_mfr[0] ? dp_mfr : "Linux kernel");
	if (!dp_slot[0]) return;
	char pth[300], lk[300]; snprintf(pth, sizeof pth, "/sys/bus/pci/devices/%s/driver", dp_slot);
	ssize_t n = readlink(pth, lk, sizeof lk - 1); if (n > 0) { lk[n] = 0; char *b = strrchr(lk, '/'); snprintf(dp_drv, sizeof dp_drv, "%s", b ? b + 1 : lk); }
	if (dp_drv[0]) {
		char cmd[200], l[300]; snprintf(cmd, sizeof cmd, "modinfo -F version %s 2>/dev/null; modinfo -F filename %s 2>/dev/null", dp_drv, dp_drv); FILE *f = popen(cmd, "r"); char v[100] = "", fn[300] = "";
		if (f) { char *l1 = fgets(l, sizeof l, f); if (l1) { l[strcspn(l, "\n")] = 0; if (l[0] == '/') snprintf(fn, sizeof fn, "%s", l); else { snprintf(v, sizeof v, "%s", l); if (fgets(l, sizeof l, f)) { l[strcspn(l, "\n")] = 0; snprintf(fn, sizeof fn, "%s", l); } } } pclose(f); }
		if (v[0]) snprintf(dp_ver, sizeof dp_ver, "%s", v);
		struct stat st; if (fn[0] && stat(fn, &st) == 0) { struct tm tm; localtime_r(&st.st_mtime, &tm); strftime(dp_date, sizeof dp_date, "%Y-%m-%d", &tm); }
	}
	char l[200]; snprintf(pth, sizeof pth, "/sys/bus/pci/devices/%s/irq", dp_slot); FILE *f = fopen(pth, "r");
	if (f) { if (fgets(l, sizeof l, f) && atoi(l) > 0 && n_dpres < 40) { dp_res[n_dpres].kind = 0; snprintf(dp_res[n_dpres++].val, 96, "%d", atoi(l)); } fclose(f); }
	snprintf(pth, sizeof pth, "/sys/bus/pci/devices/%s/resource", dp_slot); f = fopen(pth, "r");
	while (f && fgets(l, sizeof l, f) && n_dpres < 40) { unsigned long long a1, a2, fl; if (sscanf(l, "%llx %llx %llx", &a1, &a2, &fl) != 3 || (!a1 && !a2)) continue;
		dp_res[n_dpres].kind = (fl & 0x100) ? 1 : 2; if (fl & 0x100) snprintf(dp_res[n_dpres++].val, 96, "%04llX - %04llX", a1, a2); else snprintf(dp_res[n_dpres++].val, 96, "%08llX - %08llX", a1, a2); }
	if (f) fclose(f);
}
/* ---- Driver File Details, Update Driver Software, Disable / Enable (ideas from linux-devmgmt: modinfo, a block list of drivers that must stay on, a modprobe.d blacklist written with pkexec) ---- */
static char dd_field[48][40], dd_val[48][160]; static int n_dd;
static void dd_load(void) {
	n_dd = 0; char cmd[200], l[400]; if (!dp_drv[0] || strspn(dp_drv, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != strlen(dp_drv)) { snprintf(dd_field[0], 40, "module"); snprintf(dd_val[0], 160, "(built into the kernel)"); n_dd = 1; return; }
	snprintf(cmd, sizeof cmd, "modinfo -- %s 2>/dev/null", dp_drv); FILE *f = popen(cmd, "r");
	while (f && fgets(l, sizeof l, f) && n_dd < 48) { char *c = strchr(l, ':'); if (!c) continue; *c = 0; c++; while (*c == ' ') c++; c[strcspn(c, "\n")] = 0; if (!l[0]) continue; snprintf(dd_field[n_dd], 40, "%s", l); snprintf(dd_val[n_dd++], 160, "%s", c); }
	if (f) pclose(f);
	if (!n_dd) { snprintf(dd_field[0], 40, "module"); snprintf(dd_val[0], 160, "(built into the kernel)"); n_dd = 1; }
}
static void draw_drvdetails(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	ui_text(cr, ui_font, "The following driver files are installed for this device:", 14, 14, 390, 0, 0, 0, 0, 1, false);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 14.5, 38.5, 380, 320); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
	cairo_save(cr); cairo_rectangle(cr, 15, 39, 379, 319); cairo_clip(cr);
	for (int i = 0; i < n_dd; i++) { double y = 44 + i * 18 - dp_scroll; if (y < 30 || y > 360) continue; ui_text(cr, ui_font, dd_field[i], 22, y, 100, 0, 0.3, 0.3, 0.3, 1, false); ui_text(cr, ui_font, dd_val[i], 125, y, 262, 0, 0, 0, 0, 1, false); }
	cairo_restore(cr);
	cd_ok = (struct rect){ 322, 380, 75, 23 }; cd_cancel = (struct rect){ 0, 0, 0, 0 }; cd_pushbtn(cr, cd_ok, "OK", true);
}
static void draw_drvupdate(cairo_t *cr) {
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, 0, 560, 245); cairo_fill(cr);
	ui_set_face(cr); cairo_rectangle(cr, 0, 245, 560, 55); cairo_fill(cr); cairo_set_source_rgb(cr, 0.84, 0.84, 0.86); cairo_rectangle(cr, 0, 245, 560, 1); cairo_fill(cr);
	ui_text(cr, "Segoe UI 12", "How do you want to search for driver software?", 28, 24, 500, 0, LNK2, 1, false);
	static const char *t[2] = { "Search automatically for updated driver software", "Browse my computer for driver software" };
	static const char *d[2] = { "Windows will search your computer and the Internet for the latest driver software for your device.", "Locate and install driver software manually." };
	struct rect *rr[2] = { &du_auto, &du_browse };
	for (int i = 0; i < 2; i++) { *rr[i] = (struct rect){ 24, 70 + i * 82, 512, 68 }; if (inr(*rr[i], px, py)) ui_glass_hover(cr, rr[i]->x, rr[i]->y, rr[i]->w, rr[i]->h, 3, 0);
		cairo_set_source_rgb(cr, 0.1, 0.5, 0.2); cairo_move_to(cr, 40, rr[i]->y + 14); cairo_line_to(cr, 52, rr[i]->y + 21); cairo_line_to(cr, 40, rr[i]->y + 28); cairo_close_path(cr); cairo_fill(cr);
		ui_text(cr, "Segoe UI 11", t[i], 64, rr[i]->y + 10, 460, 0, 0, 51 / 255.0, 102 / 255.0, 1, false); ui_text(cr, ui_font, d[i], 64, rr[i]->y + 34, 460, 0, 0, 0, 0, 1, false); }
	cd_cancel = (struct rect){ 468, 262, 75, 23 }; cd_ok = (struct rect){ 0, 0, 0, 0 }; cd_pushbtn(cr, cd_cancel, "Cancel", true);
}
static bool drv_protected(const char *d) {
	static const char *b[] = { "amdgpu", "radeon", "nouveau", "i915", "xe", "nvidia", "nvidia_drm", "nvidia_modeset", "ast", "mgag200", "efifb", "vesafb", "simpledrm", "nvme", "ahci", "sd_mod", "usb_storage", "libata", "virtio_blk", "mmc_block", "xhci_hcd", "ehci_hcd", "ohci_hcd", "uhci_hcd", "i8042", "atkbd", "psmouse", "usbhid", "hid_generic", "acpi", "acpi_cpufreq", "battery", "ac", "thermal", "processor", "intel_pstate", "dm_mod", "md_mod", "virtio_net", "bluetooth", "snd_hda_intel", "r8169", "igc", "e1000e", "iwlwifi", "mt7921e", "rtw89_pci", "ath11k_pci" };
	for (unsigned i = 0; i < sizeof b / sizeof *b; i++) if (!strcmp(d, b[i])) return true; return false;
}
static bool drv_blacklisted(const char *d) { FILE *f = fopen("/etc/modprobe.d/wayhorn-devmgr.conf", "r"); char l[200], want[120]; snprintf(want, sizeof want, "blacklist %s", d); bool r = false; while (f && fgets(l, sizeof l, f)) { l[strcspn(l, "\n")] = 0; if (!strcmp(l, want)) r = true; } if (f) fclose(f); return r; }
static void drv_toggle(void) {
	if (!dp_drv[0] || strspn(dp_drv, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != strlen(dp_drv)) return;
	bool off = drv_blacklisted(dp_drv); char cmd[900];
	if (!off && drv_protected(dp_drv)) { snprintf(cmd, sizeof cmd, "zenity --warning --title='Device Manager' --text='Disabling this device could leave your computer without a display, disk, input or network, so it is not allowed.' 2>/dev/null"); if (system(cmd)) {} return; }
	snprintf(cmd, sizeof cmd, "zenity --question --title='Device Manager' --text='%s' 2>/dev/null", off ? "Enable this device?" : "Disabling this device will cause it to stop functioning. Do you really want to disable it? The change applies from the next start-up."); if (system(cmd) != 0) return;
	if (off) snprintf(cmd, sizeof cmd, "pkexec sh -c \"grep -vx 'blacklist %s' /etc/modprobe.d/wayhorn-devmgr.conf > /etc/modprobe.d/wayhorn-devmgr.conf.new; mv /etc/modprobe.d/wayhorn-devmgr.conf.new /etc/modprobe.d/wayhorn-devmgr.conf\"", dp_drv);
	else snprintf(cmd, sizeof cmd, "pkexec sh -c \"echo 'blacklist %s' >> /etc/modprobe.d/wayhorn-devmgr.conf\"", dp_drv);
	if (system(cmd)) {}
}
static void dp_click(void) {
	char cmd[300];
	if (cd_tab != 1) return;
	if (inr((struct rect){ 20, 214, 110, 23 }, px, py)) { snprintf(cmd, sizeof cmd, "wayhorn-explorer --drvdetails '%s' &", dp_drv[0] ? dp_drv : "(kernel)"); if (system(cmd)) {} }
	else if (inr((struct rect){ 20, 254, 110, 23 }, px, py)) { if (system("wayhorn-explorer --drvupdate &")) {} }
	else if (dp_drv[0] && inr((struct rect){ 20, 334, 110, 23 }, px, py)) drv_toggle();
}
static void draw_devprops(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	static const char *tn[4] = { "General", "Driver", "Details", "Resources" }; cd_tabs(cr, tn, 4, 367, 391);
	cairo_surface_t *ic = cd_png(dp_icon); if (ic) { cairo_set_source_surface(cr, ic, 20, 44); cairo_paint(cr); }
	ui_text(cr, ui_font, dp_name, 62, 50, 290, 0, 0, 0, 0, 1, false);
	cairo_set_source_rgb(cr, 0.82, 0.82, 0.84); cairo_rectangle(cr, 14, 80, 339, 1); cairo_fill(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 14, 81, 339, 1); cairo_fill(cr);
	if (cd_tab == 0) {
		static const char *lb[3] = { "Device type:", "Manufacturer:", "Location:" }; const char *vl[3] = { dp_cat, dp_mfr[0] ? dp_mfr : "Unknown", dp_loc[0] ? dp_loc : "Unknown" };
		for (int i = 0; i < 3; i++) { ui_text(cr, ui_font, lb[i], 20, 96 + i * 23, 90, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, vl[i], 120, 96 + i * 23, 230, 0, 0, 0, 0, 1, false); }
		cd_group(cr, "Device status", 14, 190, 339, 140);
		ui_text(cr, ui_font, "This device is working properly.", 24, 206, 320, 0, 0, 0, 0, 1, false);
		cd_pushbtn(cr, (struct rect){ 242, 296, 104, 23 }, "Troubleshoot...", false);
		ui_text(cr, ui_font, "Device usage:", 14, 350, 200, 0, 0, 0, 0, 1, false);
		ui_combo_frame(cr, 14, 368, 339, 22, true, false, false); ui_text(cr, ui_font, "Use this device (enable)", 20, 371, 300, 0, 0, 0, 0, 1, false);
	} else if (cd_tab == 1) {
		static const char *lb[4] = { "Driver Provider:", "Driver Date:", "Driver Version:", "Digital Signer:" };
		const char *vl[4] = { dp_prov, dp_date, dp_ver, "Linux Kernel" };
		for (int i = 0; i < 4; i++) { ui_text(cr, ui_font, lb[i], 20, 96 + i * 23, 110, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, vl[i], 140, 96 + i * 23, 212, 0, 0, 0, 0, 1, false); }
		if (dp_drv[0]) ui_text(cr, ui_font, dp_drv, 140, 96 + 4 * 23, 212, 0, 0.3, 0.3, 0.3, 1, false), ui_text(cr, ui_font, "Kernel module:", 20, 96 + 4 * 23, 110, 0, 0, 0, 0, 1, false);
		static const char *bn[5] = { "Driver Details", "Update Driver...", "Roll Back Driver", "Disable", "Uninstall" }; bool offd = dp_drv[0] && drv_blacklisted(dp_drv); bn[3] = offd ? "Enable" : "Disable";
		static const char *bd[5] = { "To view details about the driver files.", "To update the driver software for this device.", "If the device fails after updating the driver, roll back to the previously installed driver.", "Disables the selected device.", "To uninstall the driver (Advanced)." };
		for (int i = 0; i < 5; i++) { double y = 214 + i * 40; cd_pushbtn(cr, (struct rect){ 20, y, 110, 23 }, bn[i], i < 2 || (i == 3 && dp_drv[0])); ui_text(cr, ui_font, bd[i], 140, y + 3, 212, 0, 0, 0, 0, 1, false); }
	} else if (cd_tab == 2) {
		ui_text(cr, ui_font, "Property", 20, 96, 100, 0, 0, 0, 0, 1, false); ui_combo_frame(cr, 20, 114, 333, 22, true, false, false); ui_text(cr, ui_font, "Device Description", 26, 117, 300, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "Value", 20, 150, 100, 0, 0, 0, 0, 1, false);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 20.5, 168.5, 332, 200); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		ui_text(cr, ui_font, dp_name, 26, 174, 320, 0, 0, 0, 0, 1, false);
	} else {
		ui_text(cr, ui_font, "Resource settings:", 20, 96, 200, 0, 0, 0, 0, 1, false);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 20.5, 114.5, 332, 130); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		cairo_save(cr); cairo_rectangle(cr, 21, 115, 331, 129); cairo_clip(cr);
		ui_text(cr, ui_font, "Resource type", 28, 119, 120, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Setting", 150, 119, 120, 0, 0, 0, 0, 1, false); cairo_set_source_rgb(cr, 0.85, 0.85, 0.87); cairo_rectangle(cr, 21, 138, 331, 1); cairo_rectangle(cr, 142, 115, 1, 23); cairo_fill(cr);
		static const char *kn[3] = { "IRQ", "I/O Range", "Memory Range" }; static const double kc[3][3] = { { 0.86, 0.6, 0.1 }, { 0.15, 0.6, 0.2 }, { 0.4, 0.35, 0.75 } };
		for (int i = 0; i < n_dpres; i++) { double y = 142 + i * 18 - dp_scroll; if (y < 130 || y > 240) continue; cairo_set_source_rgb(cr, kc[dp_res[i].kind][0], kc[dp_res[i].kind][1], kc[dp_res[i].kind][2]); cairo_rectangle(cr, 26, y + 3, 9, 9); cairo_fill(cr);
			ui_text(cr, ui_font, kn[dp_res[i].kind], 40, y, 100, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, dp_res[i].val, 150, y, 200, 0, 0, 0, 0, 1, false); }
		if (!n_dpres) ui_text(cr, ui_font, "No resources are used by this device.", 28, 146, 300, 0, 0.3, 0.3, 0.3, 1, false);
		cairo_restore(cr);
		ui_text(cr, ui_font, "Setting based on:", 20, 262, 150, 0, 0.5, 0.5, 0.5, 1, false); ui_combo_frame(cr, 140, 258, 212, 22, false, false, false);
		cd_pushbtn(cr, (struct rect){ 242, 290, 110, 23 }, "Change Setting...", false);
		ui_text(cr, ui_font, "Conflicting device list:", 20, 326, 200, 0, 0, 0, 0, 1, false);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 20.5, 344.5, 332, 36); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		ui_text(cr, ui_font, "No conflicts.", 26, 350, 300, 0, 0, 0, 0, 1, false);
	}
	cd_ok = (struct rect){ 197, 428, 75, 23 }; cd_cancel = (struct rect){ 278, 428, 75, 23 };
	cd_pushbtn(cr, cd_ok, "OK", true); cd_pushbtn(cr, cd_cancel, "Cancel", true);
}
static void dm_open_props(int itemrow) {
	static int kind[700], idx[700]; int nr = dm_rows(kind, idx); if (itemrow < 0 || itemrow >= nr || kind[itemrow] != 1) return;
	struct dmitem *d = &dmi[idx[itemrow]]; char *argv2[] = { "wayhorn-explorer", "--devprops", d->name, (char *)dm_cat[d->cat].name, (char *)dm_cat[d->cat].icon, d->mfr, d->loc, d->slot, NULL };
	g_spawn_async(NULL, argv2, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
}

/* the kernel driver bound to the selected device (PCI ones; "" otherwise) */
static const char *dm_sel_driver(void) {
	static char drv[80]; drv[0] = 0; static int kind[700], idx[700]; int nr = dm_rows(kind, idx);
	if (dm_sel < 0 || dm_sel >= nr || kind[dm_sel] != 1 || !dmi[idx[dm_sel]].slot[0]) return drv;
	char pth[300], lk[300]; snprintf(pth, sizeof pth, "/sys/bus/pci/devices/%s/driver", dmi[idx[dm_sel]].slot);
	ssize_t n = readlink(pth, lk, sizeof lk - 1); if (n > 0) { lk[n] = 0; char *b = strrchr(lk, '/'); snprintf(drv, sizeof drv, "%s", b ? b + 1 : lk); }
	return drv;
}

/* ---- Folder Options (control folders): General, View and Search tabs from the VM; settings live in ~/.config/wayhorn/explorer.ini.
 * Honoured by Explorer: show_hidden (hidden files) and single_click (open on one click); the rest are stored only. ---- */
static const struct { const char *key; int def; } fo_keys[] = { { "classic_folders", 0 }, { "own_window", 0 }, { "single_click", 0 }, { "underline_always", 0 }, { "always_icons", 0 }, { "always_menus", 0 }, { "thumb_icon", 1 }, { "tip_size", 1 }, { "simple_nav", 1 }, { "full_path", 0 }, { "show_hidden", 0 }, { "hide_ext", 1 }, { "hide_system", 1 }, { "separate_process", 0 }, { "remember_views", 1 }, { "restore_windows", 0 }, { "drive_letters", 1 }, { "ntfs_color", 1 }, { "popup_desc", 1 }, { "preview_handlers", 1 }, { "check_boxes", 0 }, { "sharing_wizard", 1 }, { "what_search", 0 }, { "sub_folders", 1 }, { "partial", 1 }, { "natural", 0 }, { "no_index", 0 }, { "sys_dirs", 0 }, { "compressed", 0 }, { "folders_open", 0 }, { "links_h", -1 } };
#define FO_N ((int)(sizeof fo_keys / sizeof *fo_keys))
static int fo_val[FO_N]; static bool fo_loaded;
static int fo_idx(const char *k) { for (int i = 0; i < FO_N; i++) if (!strcmp(fo_keys[i].key, k)) return i; return 0; }
static void fo_path(char *o, size_t n) { snprintf(o, n, "%s/wayhorn/explorer.ini", g_get_user_config_dir()); }
static void fo_load(void) {
	for (int i = 0; i < FO_N; i++) fo_val[i] = fo_keys[i].def;
	char pth[600], l[128]; fo_path(pth, sizeof pth); FILE *f = fopen(pth, "r");
	while (f && fgets(l, sizeof l, f)) { char *eq = strchr(l, '='); if (!eq) continue; *eq = 0; for (int i = 0; i < FO_N; i++) if (!strcmp(fo_keys[i].key, l)) fo_val[i] = atoi(eq + 1); }
	if (f) fclose(f); fo_loaded = true;
}
static void fo_save(void) {
	char pth[600], dir[600]; snprintf(dir, sizeof dir, "%s/wayhorn", g_get_user_config_dir()); mkdir(dir, 0755); fo_path(pth, sizeof pth); FILE *f = fopen(pth, "w"); if (!f) return;
	for (int i = 0; i < FO_N; i++) fprintf(f, "%s=%d\n", fo_keys[i].key, fo_val[i]); fclose(f);
}
static int fo_get_int(const char *k) { if (!fo_loaded) fo_load(); return fo_val[fo_idx(k)]; }
/* Folder Options > "Hide extensions for known file types" (on by default, as in Vista): where an entry's extension starts
   when it is hidden, else 0. A type is known when the name alone gives a sure content type (not just "some data"). */
static size_t ext_hidden_at(const struct entry *e) {
	if (!e || e->dir || !e->name || !fo_get_int("hide_ext")) return 0;
	const char *dot = strrchr(e->name, '.');
	if (!dot || dot == e->name || !dot[1]) return 0;
	static GHashTable *known;                                    /* extension -> 1 known, 2 not */
	if (!known) known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	char *low = g_ascii_strdown(dot, -1);
	int k = GPOINTER_TO_INT(g_hash_table_lookup(known, low));
	if (!k) {
		gboolean unc = TRUE; char *ct = g_content_type_guess(e->name, NULL, 0, &unc);
		/* any registered extension counts, as in Vista: "uncertain" only means two types share it (.png: png and apng) */
		k = ct && strcmp(ct, "application/octet-stream") && !g_content_type_is_unknown(ct) ? 1 : 2; (void)unc;
		g_free(ct); g_hash_table_insert(known, low, GINT_TO_POINTER(k));
	} else g_free(low);
	return k == 1 ? (size_t)(dot - e->name) : 0;
}
static const char *shown_name(const struct entry *e) {        /* the name as the views show it */
	static char buf[4][256]; static int b;
	size_t at = ext_hidden_at(e);
	if (!at) return e->name;
	b = (b + 1) % 4; snprintf(buf[b], sizeof buf[b], "%.*s", (int)at, e->name);
	return buf[b];
}
static void nav_save(void) {                                             /* the Folders bar: open or not, and where it was dragged */
	fo_load(); fo_val[fo_idx("folders_open")] = folders_open; fo_val[fo_idx("links_h")] = (int)links_h; fo_save();
}
static int fo_tab; static double fo_scroll; static bool fo_dirty;
static struct fohit { struct rect r; int kind, key, val; } fo_hit[80]; static int n_fohit;
static struct rect fo_ok, fo_cancel, fo_apply;
static void fo_add(struct rect r, int kind, const char *key, int val) { if (n_fohit < 80) fo_hit[n_fohit++] = (struct fohit){ r, kind, fo_idx(key), val }; }
static void fo_radio(cairo_t *cr, double x, double y, const char *key, int val, const char *label, bool en) {
	bool on = fo_val[fo_idx(key)] == val; struct rect r = { x - 2, y - 1, ui_text_width(ui_font, label) + 26, 17 };
	ui_radio(cr, x, y, on, en, en && inr(r, px, py), false); ui_text(cr, ui_font, label, x + 15, y - 2, 330, 0, en ? 0 : 0.55, en ? 0 : 0.55, en ? 0 : 0.55, 1, false); if (en) fo_add(r, 1, key, val);
}
static void fo_check(cairo_t *cr, double x, double y, const char *key, const char *label) {
	bool on = fo_val[fo_idx(key)] != 0; struct rect r = { x - 2, y - 1, ui_text_width(ui_font, label) + 26, 17 };
	ui_checkbox(cr, x, y, on, true, inr(r, px, py), false); ui_text(cr, ui_font, label, x + 17, y - 2, 330, 0, 0, 0, 0, 1, false); fo_add(r, 2, key, 0);
}
static void fo_defaults(void) { for (int i = 0; i < FO_N; i++) { bool mine = fo_tab == 0 ? (i <= 3) : fo_tab == 1 ? (i >= 4 && i <= 21) : (i >= 22); if (mine) fo_val[i] = fo_keys[i].def; } fo_dirty = true; }
static struct rect fo_restore;
static void draw_pwadv(cairo_t *cr);
static void draw_folderopts(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); n_fohit = 0;
	static const char *tn[3] = { "General", "View", "Search" }; cd_tabs(cr, tn, 3, 364, 377);
	if (fo_tab == 0) {
		cd_group(cr, "Tasks", 19, 46, 338, 52); fo_radio(cr, 70, 58, "classic_folders", 0, "Show preview and filters", true); fo_radio(cr, 70, 77, "classic_folders", 1, "Use Windows classic folders", true);
		cd_group(cr, "Browse folders", 19, 118, 338, 54); fo_radio(cr, 70, 132, "own_window", 0, "Open each folder in the same window", true); fo_radio(cr, 70, 150, "own_window", 1, "Open each folder in its own window", true);
		cd_group(cr, "Click items as follows", 19, 191, 338, 90); bool sc = fo_val[fo_idx("single_click")];
		fo_radio(cr, 70, 206, "single_click", 1, "Single-click to open an item (point to select)", true); fo_radio(cr, 92, 223, "underline_always", 1, "Underline icon titles consistent with my browser", sc); fo_radio(cr, 92, 241, "underline_always", 0, "Underline icon titles only when I point at them", sc); fo_radio(cr, 70, 259, "single_click", 0, "Double-click to open an item (single-click to select)", true);
		fo_restore = (struct rect){ 251, 297, 106, 21 }; cd_pushbtn(cr, fo_restore, "Restore Defaults", true);
		ui_text(cr, ui_font, "How do I change folder options?", 19, 366, 250, 0, 0, 0.3, 0.7, 1, false); cairo_set_source_rgb(cr, 0, 0.3, 0.7); cairo_rectangle(cr, 19, 381, ui_text_width(ui_font, "How do I change folder options?"), 1); cairo_fill(cr);
	} else if (fo_tab == 1) {
		cd_group(cr, "Folder views", 25, 44, 329, 80);
		ui_text(cr, ui_font, "You can apply the view (such as Details or Icons) that", 92, 52, 260, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "you are using for this folder to all folders of this type.", 92, 65, 260, 0, 0, 0, 0, 1, false);
		cd_pushbtn(cr, (struct rect){ 93, 88, 113, 21 }, "Apply to Folders", false); cd_pushbtn(cr, (struct rect){ 224, 88, 113, 21 }, "Reset Folders", true);
		ui_text(cr, ui_font, "Advanced settings:", 24, 142, 200, 0, 0, 0, 0, 1, false);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 24.5, 160.5, 329, 194); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		struct { int t; const char *key; int val; const char *label; } rows[] = {
			{ 0, NULL, 0, "Files and Folders" }, { 1, "always_icons", 0, "Always show icons, never thumbnails" }, { 1, "always_menus", 0, "Always show menus" }, { 1, "thumb_icon", 0, "Display file icon on thumbnails" }, { 1, "tip_size", 0, "Display file size information in folder tips" }, { 1, "simple_nav", 0, "Display simple folder view in Navigation pane" }, { 1, "full_path", 0, "Display the full path in the title bar (Classic folders only)" },
			{ 3, NULL, 0, "Hidden files and folders" }, { 2, "show_hidden", 0, "Do not show hidden files and folders" }, { 2, "show_hidden", 1, "Show hidden files and folders" },
			{ 1, "hide_ext", 0, "Hide extensions for known file types" }, { 1, "hide_system", 0, "Hide protected operating system files (Recommended)" }, { 1, "separate_process", 0, "Launch folder windows in a separate process" }, { 1, "remember_views", 0, "Remember each folder's view settings" }, { 1, "restore_windows", 0, "Restore previous folder windows at logon" }, { 1, "drive_letters", 0, "Show drive letters" }, { 1, "ntfs_color", 0, "Show encrypted or compressed NTFS files in color" }, { 1, "popup_desc", 0, "Show pop-up description for folder and desktop items" }, { 1, "preview_handlers", 0, "Show preview handlers in preview pane" }, { 1, "check_boxes", 0, "Use check boxes to select items" }, { 1, "sharing_wizard", 0, "Use Sharing Wizard (Recommended)" } };
		int nrow = sizeof rows / sizeof *rows; cairo_save(cr); cairo_rectangle(cr, 25, 161, 312, 192); cairo_clip(cr);
		for (int i = 0; i < nrow; i++) { double y = 163 + i * 16 - fo_scroll; if (y < 150 || y > 360) continue;
			if (rows[i].t == 0 || rows[i].t == 3) { draw_icon(cr, "folder", 16, rows[i].t == 0 ? 28 : 45, y - 1); ui_text(cr, ui_font, rows[i].label, rows[i].t == 0 ? 47 : 64, y - 1, 280, 0, 0, 0, 0, 1, false); }
			else if (rows[i].t == 1) fo_check(cr, 49, y, rows[i].key, rows[i].label); else fo_radio(cr, 72, y, rows[i].key, rows[i].val, rows[i].label, true); }
		cairo_restore(cr);
		double mx = fmax(0, nrow * 16 - 190), sbH = 192, th = fmax(24, sbH * 190 / (nrow * 16)), ty = 161 + (mx > 0 ? fo_scroll / mx * (sbH - th) : 0);
		cairo_set_source_rgb(cr, 0.93, 0.93, 0.94); cairo_rectangle(cr, 338, 161, 15, 192); cairo_fill(cr); cairo_set_source_rgb(cr, 0.75, 0.78, 0.84); cairo_rectangle(cr, 339.5, ty + 0.5, 12, th); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.5, 0.55, 0.65); cairo_stroke(cr);
		fo_restore = (struct rect){ 249, 371, 105, 21 }; cd_pushbtn(cr, fo_restore, "Restore Defaults", true);
	} else {
		cd_group(cr, "What to search", 19, 46, 345, 86);
		fo_radio(cr, 37, 58, "what_search", 0, "In indexed locations, search filenames and contents", true); ui_text(cr, ui_font, "In non-indexed locations, search file names only", 52, 71, 300, 0, 0, 0, 0, 1, false);
		fo_radio(cr, 37, 90, "what_search", 1, "Always search file names and contents (might be slow)", true); fo_radio(cr, 37, 108, "what_search", 2, "Always search file names only", true);
		cd_group(cr, "How to search", 19, 152, 345, 103); fo_check(cr, 37, 164, "sub_folders", "Include subfolders when typing in the Search box"); fo_check(cr, 37, 182, "partial", "Find partial matches"); fo_check(cr, 37, 200, "natural", "Use natural language search"); fo_check(cr, 37, 217, "no_index", "Don't use the Index when searching the file system (might"); ui_text(cr, ui_font, "be slow)", 54, 231, 100, 0, 0, 0, 0, 1, false);
		cd_group(cr, "When searching non-indexed locations", 19, 276, 345, 54); fo_check(cr, 37, 287, "sys_dirs", "Include system directories"); fo_check(cr, 37, 305, "compressed", "Include compressed files (ZIP, CAB...)");
		fo_restore = (struct rect){ 250, 343, 105, 21 }; cd_pushbtn(cr, fo_restore, "Restore Defaults", true);
	}
	fo_ok = (struct rect){ 136, 414, 73, 21 }; fo_cancel = (struct rect){ 217, 414, 73, 21 }; fo_apply = (struct rect){ 297, 414, 73, 21 };
	bool ho = inr(fo_ok, px, py), hc = inr(fo_cancel, px, py), ha = fo_dirty && inr(fo_apply, px, py);
	ui_button_frame(cr, fo_ok.x, fo_ok.y, 73, 21, ui_button_state(true, ho, ho && mouse_down, true)); ui_text_mn(cr, ui_font, "OK", fo_ok.x, fo_ok.y + 3, 73, 1, 0, 0, 0, 1, false);
	ui_button_frame(cr, fo_cancel.x, fo_cancel.y, 73, 21, ui_button_state(true, hc, hc && mouse_down, false)); ui_text_mn(cr, ui_font, "Cancel", fo_cancel.x, fo_cancel.y + 3, 73, 1, 0, 0, 0, 1, false);
	ui_button_frame(cr, fo_apply.x, fo_apply.y, 73, 21, ui_button_state(fo_dirty, ha, ha && mouse_down, false)); ui_text_mn(cr, ui_font, "Apply", fo_apply.x, fo_apply.y + 3, 73, 1, fo_dirty ? 0 : 0.55, fo_dirty ? 0 : 0.55, fo_dirty ? 0 : 0.55, 1, false);
}
static void fo_click(void) {
	for (int i = 0; i < 3; i++) if (inr(cd_tabr[i], px, py)) { fo_tab = i; return; }
	if (inr(fo_ok, px, py)) { if (fo_dirty) fo_save(); G.running = false; return; }
	if (inr(fo_cancel, px, py)) { G.running = false; return; }
	if (fo_dirty && inr(fo_apply, px, py)) { fo_save(); fo_dirty = false; return; }
	if (inr(fo_restore, px, py)) { fo_defaults(); return; }
	for (int i = n_fohit - 1; i >= 0; i--) if (inr(fo_hit[i].r, px, py)) { if (fo_hit[i].kind == 1) fo_val[fo_hit[i].key] = fo_hit[i].val; else fo_val[fo_hit[i].key] = !fo_val[fo_hit[i].key]; fo_dirty = true; return; }
}

/* ---- Windows Update and Windows Firewall pages, laid out from the VM ---- */
/* ---------- Windows Update: your distribution's packages (and Flatpak apps) ----------
 * The distribution comes from /etc/os-release (ID, then ID_LIKE), not from which programs exist: Gentoo, for one, can have a
 * /usr/bin/apt that is not Debian's. Each check prints "name version" lines without root and without changing anything; the
 * check runs in a child, so the window keeps answering while emerge or dnf think. Install opens a terminal and asks for the rights
 * with pkexec, so polkit shows the UAC dialog (wayhorn-polkit-agent); sudo only where there is no pkexec. */
struct wu_pm { const char *id, *bin, *check, *install, *log, *tool; };
static const struct wu_pm wu_pms[] = {
	{ "gentoo", "emerge", "emerge -puDN @world 2>/dev/null | awk '/^\\[ebuild/ { sub(/^\\[[^]]*\\] */, \"\"); sub(/::.*/, \"\", $1); print $1 }'",
	  "emerge -auDN @world", "/var/log/emerge.log", "emerge" },
	{ "arch", "pacman", "{ checkupdates 2>/dev/null || pacman -Qu 2>/dev/null; } | awk 'NF >= 4 { print $1, $4 } NF == 2 { print $1, $2 }'",
	  "pacman -Syu", "/var/log/pacman.log", "pacman" },
	{ "fedora", "dnf", "dnf -q check-update 2>/dev/null | awk '/^Obsoleting/ { exit } NF == 3 && $1 ~ /\\./ { print $1, $2 }'",
	  "dnf upgrade", "/var/lib/dnf", "dnf" },
	{ "void", "xbps-install", "xbps-install -Mun 2>/dev/null | awk '$2 == \"update\" { print $1 }'",
	  "xbps-install -Su", "/var/db/xbps", "xbps-install" },
	{ "debian", "apt-get", "apt list --upgradable 2>/dev/null | awk -F'[/ ]' 'NR > 1 && NF > 1 { print $1, $3 }'",
	  "sh -c 'apt update && apt upgrade'", "/var/log/apt/history.log", "apt" },
	{ "suse", "zypper", "zypper -q --non-interactive list-updates 2>/dev/null | awk -F'|' 'NR > 2 && NF >= 5 { gsub(/ /, \"\", $3); gsub(/ /, \"\", $5); print $3, $5 }'",
	  "zypper update", "/var/log/zypp/history", "zypper" },
};
#define WU_NPM ((int)(sizeof wu_pms / sizeof *wu_pms))
static const struct wu_pm *wu_pm;             /* NULL: a distribution Windows Update does not know */
static bool wu_flatpak, wu_detected;
static char wu_distro[96] = "Linux";
static void wu_detect(void) {
	if (wu_detected) return;
	wu_detected = true;
	char id[64] = "", like[160] = "", l[256];
	FILE *f = fopen("/etc/os-release", "r");
	while (f && fgets(l, sizeof l, f)) {
		l[strcspn(l, "\n")] = 0;
		char *v = strchr(l, '='); if (!v) continue; *v++ = 0;
		if (*v == '"' || *v == '\'') { v++; v[strcspn(v, "\"'")] = 0; }
		if (!strcmp(l, "ID")) snprintf(id, sizeof id, "%s", v);
		else if (!strcmp(l, "ID_LIKE")) snprintf(like, sizeof like, "%s", v);
		else if (!strcmp(l, "NAME")) snprintf(wu_distro, sizeof wu_distro, "%s", v);
	}
	if (f) fclose(f);
	static const char *alias[][2] = { { "ubuntu", "debian" }, { "linuxmint", "debian" }, { "pop", "debian" }, { "manjaro", "arch" }, { "endeavouros", "arch" },
		{ "cachyos", "arch" }, { "garuda", "arch" }, { "artix", "arch" }, { "rhel", "fedora" }, { "centos", "fedora" }, { "rocky", "fedora" }, { "almalinux", "fedora" },
		{ "nobara", "fedora" }, { "opensuse-tumbleweed", "suse" }, { "opensuse-leap", "suse" }, { "opensuse", "suse" }, { "sles", "suse" } };
	char words[260]; snprintf(words, sizeof words, "%s %s", id, like);
	for (char *w = strtok(words, " "); w && !wu_pm; w = strtok(NULL, " ")) {
		const char *k = w;
		for (unsigned a = 0; a < sizeof alias / sizeof *alias; a++) if (!strcmp(w, alias[a][0])) k = alias[a][1];
		for (int i = 0; i < WU_NPM; i++) if (!strcmp(k, wu_pms[i].id)) wu_pm = &wu_pms[i];
	}
	for (int i = 0; i < WU_NPM && !wu_pm; i++) {                        /* an unknown name: the package manager that is there */
		char c[96]; snprintf(c, sizeof c, "command -v %s >/dev/null 2>&1", wu_pms[i].bin);
		if (system(c) == 0) wu_pm = &wu_pms[i];
	}
	wu_flatpak = system("command -v flatpak >/dev/null 2>&1") == 0;
}
static int wu_fd = -1; static pid_t wu_pid;
static char *wu_buf; static size_t wu_len, wu_cap;
static void wu_start(void) {
	wu_detect();
	if (wu_fd >= 0) return;
	char sh[2048] = "";
	if (wu_pm) snprintf(sh, sizeof sh, "( %s ) | sed 's/^/P /'; ", wu_pm->check);
	if (wu_flatpak) { size_t l = strlen(sh); snprintf(sh + l, sizeof sh - l, "flatpak remote-ls --updates --columns=application,version 2>/dev/null | awk 'NF { print \"F\", $1, $2 }'"); }
	if (!sh[0]) return;
	int p[2]; if (pipe2(p, O_CLOEXEC) < 0) return;
	wu_pid = fork();
	if (wu_pid == 0) {
		setpgid(0, 0);
		dup2(p[1], 1); int nul = open("/dev/null", O_RDWR); if (nul >= 0) { dup2(nul, 0); dup2(nul, 2); }
		execl("/bin/sh", "sh", "-c", sh, (char *)NULL); _exit(127);
	}
	close(p[1]);
	if (wu_pid < 0) { close(p[0]); return; }
	wu_fd = p[0]; fcntl(wu_fd, F_SETFL, O_NONBLOCK); wu_len = 0;
	n_litems = 0; list_busy = true;
}
static void wu_finish(void) {
	close(wu_fd); wu_fd = -1; waitpid(wu_pid, NULL, 0); wu_pid = 0;
	n_litems = 0;
	char *save = NULL;
	if (wu_buf) { wu_buf[wu_len] = 0;
		for (char *l = strtok_r(wu_buf, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
			char kind = l[0], name[200] = "", ver[100] = "";
			if (strlen(l) < 3) continue;
			sscanf(l + 2, "%199s %99s", name, ver);
			if (name[0]) lpush(name, kind == 'F' ? "Flatpak app" : ver[0] ? ver : "Important update");
		} }
	list_busy = false;
}
static void wu_read(void) {                                             /* called when the check's pipe has data or closed */
	for (;;) {
		if (wu_len + 4097 > wu_cap) { wu_cap = wu_cap ? wu_cap * 2 : 65536; wu_buf = realloc(wu_buf, wu_cap); }
		ssize_t n = read(wu_fd, wu_buf + wu_len, 4096);
		if (n > 0) { wu_len += n; continue; }
		if (n == 0) wu_finish();
		return;
	}
}
static void wu_install(void) {
	char c[1200], cmds[700] = "";
	if (wu_pm) snprintf(cmds, sizeof cmds, "R=pkexec; command -v pkexec >/dev/null || R=sudo; \\$R %s", wu_pm->install);   /* \\$: for the inner shell */
	if (wu_flatpak) { size_t l = strlen(cmds); snprintf(cmds + l, sizeof cmds - l, "%sflatpak update", cmds[0] ? "; " : ""); }
	if (!cmds[0]) return;
	snprintf(c, sizeof c, "wayhorn-cmd sh -c \"%s; echo; echo Press Enter to close; read x\"", cmds);
	wc_activate(c);
}
static bool wu_checked;
static struct rect wu_btn, wu_view, fw_chg;
static void ul(cairo_t *cr, const char *t, double x, double y, bool hot) { ui_text(cr, ui_font, t, x, y, 300, 0, 0, hot ? 0.45 : 0.33, 0.8, 1, false); if (hot) { cairo_set_source_rgb(cr, 0, 0.33, 0.8); cairo_rectangle(cr, x, y + 15, ui_text_width(ui_font, t), 1); cairo_fill(cr); } }
static void draw_update_page(cairo_t *cr) {
	double top = TOP_H, H = G.h, W = G.w;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr); draw_nav_panel(cr, top, H);
	static const char *nv[8] = { "Check for updates", "Change settings", "View update history", "Restore hidden updates", "Updates: frequently asked", "questions", "Learn about Windows Ultimate", "Extras" };
	static const double ny[8] = { 14, 40, 65, 90, 115, 130, 155, 170 };
	for (int i = 0; i < 8; i++) ui_text(cr, ui_font, nv[i], 28, top + ny[i], 170, 0, NAVL, 1, false);
	ui_text(cr, ui_font, "See also", 28, H - 87, 150, 0, NAVH, 1, false); ui_text(cr, ui_font, "Security Center", 28, H - 62, 165, 0, NAVL, 1, false); ui_text(cr, ui_font, "Installed Updates", 28, H - 37, 165, 0, NAVL, 1, false);
	ui_text(cr, "Segoe UI 12", "Windows Update", 236, top + 22, 520, 0, LNK2, 1, false);
	bool avail = wu_checked && n_litems > 0, ok = wu_checked && !n_litems && !list_busy;
	double bx = 236, by = top + 60, bw = W - 236 - 20, bh = 84;
	cairo_set_source_rgb(cr, 0.80, 0.80, 0.82); cairo_rectangle(cr, bx + 0.5, by + 0.5, bw, bh); cairo_stroke(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(bx, 0, bx + bw, 0);
	if (ok) { cairo_pattern_add_color_stop_rgb(g, 0, 0.84, 0.95, 0.84); cairo_pattern_add_color_stop_rgb(g, 1, 1, 1, 1); } else if (avail) { cairo_pattern_add_color_stop_rgb(g, 0, 1, 0.92, 0.65); cairo_pattern_add_color_stop_rgb(g, 1, 1, 1, 1); } else { cairo_pattern_add_color_stop_rgb(g, 0, 0.99, 0.72, 0.74); cairo_pattern_add_color_stop_rgb(g, 1, 1, 1, 1); }
	cairo_set_source(cr, g); cairo_rectangle(cr, bx + 1, by + 1, bw - 1, 33); cairo_fill(cr); cairo_pattern_destroy(g);
	draw_icon(cr, "shield", 16, bx + 8, by + 9);
	ui_text(cr, "Segoe UI 11", ok ? "Windows is up to date" : avail ? "Download and install updates for your computer" : "Check for updates for your computer", bx + 34, by + 7, bw - 40, 0, ok ? 0.1 : avail ? 0.4 : 0.62, ok ? 0.4 : avail ? 0.3 : 0.08, ok ? 0.1 : 0.15, 1, false);
	cairo_set_source_rgb(cr, 0.85, 0.85, 0.87); cairo_rectangle(cr, bx + 1, by + 34, bw - 1, 1); cairo_fill(cr);
	wu_detect();
	char msg[200];
	if (!wu_pm && !wu_flatpak) snprintf(msg, sizeof msg, "Windows Update cannot check %s for updates yet.", wu_distro);
	else if (list_busy) snprintf(msg, sizeof msg, "Checking for updates...");
	else if (avail) snprintf(msg, sizeof msg, n_litems == 1 ? "1 important update is available" : "%d important updates are available", n_litems);
	else snprintf(msg, sizeof msg, "%s", ok ? "There are no updates available for your computer." : "Always install the latest updates to enhance your computer's security and performance.");
	{ const char *fnt = avail ? ui_font_bold : ui_font; double mw = bw - 190;   /* two lines when it is long, as in Vista */
	  char a[200]; snprintf(a, sizeof a, "%s", msg); char *b = NULL;
	  /* the first line: drop words from its end until it fits (restoring the previous cut would find the same space
	     again, a loop without end whenever two or more words have to move) */
	  while (ui_text_width(fnt, a) > mw) { char *sp = strrchr(a, ' '); if (!sp) break; *sp = 0; b = sp + 1; }
	  ui_text(cr, fnt, a, bx + 34, by + 42, mw, 0, 0, 0, 0, 1, false);
	  if (b && !avail) ui_text(cr, fnt, msg + (b - a), bx + 34, by + 57, mw, 0, 0, 0, 0, 1, false); }
	wu_view = (struct rect){ 0, 0, 0, 0 };
	if (avail) { wu_view = (struct rect){ bx + 34, by + 60, ui_text_width(ui_font, "View available updates"), 16 }; ul(cr, "View available updates", wu_view.x, wu_view.y, inr(wu_view, px, py)); }
	wu_btn = (struct rect){ 0, 0, 0, 0 };
	if (!ok && (wu_pm || wu_flatpak)) {                                  /* Vista: Check for updates, then Install updates; none when up to date */
		wu_btn = (struct rect){ bx + bw - 146, by + 43, 125, 23 };
		ui_button_frame(cr, wu_btn.x, wu_btn.y, wu_btn.w, wu_btn.h, ui_button_state(!list_busy, inr(wu_btn, px, py), inr(wu_btn, px, py) && mouse_down, true));
		double tx = wu_btn.x;
		if (avail) { draw_icon(cr, "shield", 16, wu_btn.x + 10, wu_btn.y + 3); tx += 10; }
		ui_text(cr, ui_font, list_busy ? "Checking..." : avail ? "Install updates" : "Check for updates", tx, wu_btn.y + 4, wu_btn.w, 1, 0, 0, 0, 1, false);
	}
	char last[64] = "Never", inst[64] = "Never"; { struct stat st; char lp[PATH_MAX]; snprintf(lp, sizeof lp, "%s/.cache/wayhorn-update-check", g_get_home_dir()); if (stat(lp, &st) == 0) { struct tm tm; localtime_r(&st.st_mtime, &tm); strftime(last, sizeof last, "%d/%m/%Y at %H.%M", &tm); } if (wu_pm && stat(wu_pm->log, &st) == 0) { struct tm tm; localtime_r(&st.st_mtime, &tm); strftime(inst, sizeof inst, "%d/%m/%Y at %H.%M", &tm); } }
	char how[120], what[200];
	snprintf(how, sizeof how, "Install updates manually%s%s%s", wu_pm ? " (" : "", wu_pm ? wu_pm->tool : "", wu_pm ? ")" : "");
	snprintf(what, sizeof what, "For %s%s%s", wu_pm ? wu_distro : "", wu_pm ? " packages" : "", wu_flatpak ? (wu_pm ? " and Flatpak apps" : "Flatpak apps") : "");
	static const char *lb[4] = { "Most recent check for updates:", "Updates were installed:", "You have Windows set to:", "You receive updates:" };
	const char *vl[4] = { last, inst, how, what };
	for (int i = 0; i < 4; i++) { ui_text(cr, ui_font, lb[i], 236, top + 175 + i * 18, 190, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, vl[i], 411, top + 175 + i * 18, W - 430, 0, 0, 0, 0, 1, false); }
	cairo_set_source_rgb(cr, 1, 1, 0.88); cairo_rectangle(cr, 409, top + 250, 195, 24); cairo_fill(cr); cairo_set_source_rgb(cr, 0.85, 0.83, 0.6); cairo_rectangle(cr, 409.5, top + 250.5, 194, 23); cairo_stroke(cr);
	ul(cr, "Get updates for more products", 434, top + 254, false);
	if (avail) { cairo_save(cr); cairo_rectangle(cr, 200, top + 290, W - 200, H - top - 290); cairo_clip(cr); for (int i = 0; i < n_litems; i++) ui_text(cr, ui_font, litems[i].name, 246, top + 292 + i * 18 - list_scroll, W - 270, 0, 0, 0, 0, 1, false); cairo_restore(cr); }
	draw_top(cr);
}
static void draw_firewall_page(cairo_t *cr) {
	double H = G.h, W = G.w;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr); draw_nav_panel(cr, 0, H);
	draw_icon(cr, "shield", 16, 14, 29); ui_text(cr, ui_font, "Turn Windows Firewall on or", 28, 22, 170, 0, NAVL, 1, false); ui_text(cr, ui_font, "off", 28, 37, 170, 0, NAVL, 1, false);
	draw_icon(cr, "shield", 16, 14, 69); ui_text(cr, ui_font, "Allow a program through", 28, 62, 170, 0, NAVL, 1, false); ui_text(cr, ui_font, "Windows Firewall", 28, 77, 170, 0, NAVL, 1, false);
	ui_text(cr, ui_font, "See also", 28, H - 87, 150, 0, NAVH, 1, false); ui_text(cr, ui_font, "Security Center", 28, H - 61, 150, 0, NAVL, 1, false); ui_text(cr, ui_font, "Network Center", 28, H - 35, 150, 0, NAVL, 1, false);
	ui_text(cr, "Segoe UI 12", "Windows Firewall", 210, 27, 500, 0, LNK2, 1, false);
	ui_text(cr, ui_font, "Windows Firewall can help prevent hackers or malicious software from gaining access to your", 210, 53, W - 220, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "computer through the Internet or network.", 210, 68, W - 220, 0, 0, 0, 0, 1, false);
	ul(cr, "How does a firewall help protect my computer?", 210, 93, inr((struct rect){ 210, 93, 250, 16 }, px, py));
	bool known = n_litems > 0 && !strstr(litems[0].sub, "administrator"), on = known && strstr(litems[0].name, "is on");
	double bx = 210, by = 119, bw = W - 210 - 14, bh = 158;
	cairo_set_source_rgb(cr, 0.80, 0.80, 0.82); cairo_rectangle(cr, bx + 0.5, by + 0.5, bw, bh); cairo_stroke(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, by, 0, by + 30); if (on) { cairo_pattern_add_color_stop_rgb(g, 0, 0.82, 0.94, 0.82); cairo_pattern_add_color_stop_rgb(g, 1, 0.93, 0.98, 0.93); } else { cairo_pattern_add_color_stop_rgb(g, 0, 1, 0.92, 0.65); cairo_pattern_add_color_stop_rgb(g, 1, 1, 0.97, 0.85); }
	cairo_set_source(cr, g); cairo_rectangle(cr, bx + 1, by + 1, bw - 1, 30); cairo_fill(cr); cairo_pattern_destroy(g);
	draw_icon(cr, "shield", 16, bx + 8, by + 7); ui_text(cr, "Segoe UI 10", on ? "Windows Firewall is helping to protect your computer" : "Windows Firewall status could not be read", bx + 32, by + 7, bw - 40, 0, 0.1, 0.25, 0.1, 1, false);
	cairo_set_source_rgb(cr, 0.85, 0.85, 0.87); cairo_rectangle(cr, bx + 1, by + 31, bw - 1, 1); cairo_fill(cr);
	ui_text(cr, ui_font, on ? "Windows Firewall is on." : "Reading the firewall needs administrator rights.", bx + 8, by + 41, 340, 0, 0, 0, 0, 1, false);
	fw_chg = (struct rect){ bx + 338, by + 39, 130, 18 }; draw_icon(cr, "shield", 16, fw_chg.x, by + 40); ul(cr, "Change settings", fw_chg.x + 20, by + 41, inr(fw_chg, px, py));
	ui_text(cr, ui_font, "Inbound connections that do not have an exception are blocked.", bx + 8, by + 64, bw - 20, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Display a notification when a program is blocked:", bx + 8, by + 87, 340, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Yes", bx + 358, by + 87, 100, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Network location:", bx + 8, by + 110, 340, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Private network", bx + 358, by + 110, 140, 0, 0, 0, 0, 1, false);
	ul(cr, "What are network locations?", bx + 8, by + 133, inr((struct rect){ bx + 8, by + 133, 160, 16 }, px, py));
}

static void draw_list_page(cairo_t *cr) {
	if (list_kind == 4) { draw_update_page(cr); return; }
	if (list_kind == 5) { draw_firewall_page(cr); return; }
	double top = TOP_H, H = G.h;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	draw_nav_panel(cr, top, H);
	if (list_kind == 1 && ua_page_now() != 0) { draw_ua_page(cr); return; }
	if (list_kind == 1) {                                               /* User Accounts, as on the VM */
		static const char *nv[9] = { "Create a password reset disk", "Manage your network", "passwords", "Manage your file encryption", "certificates", "Configure advanced user", "profile properties", "Change my environment", "variables" };
		static const double ny[9] = { 39, 65, 80, 105, 120, 145, 160, 185, 200 };
		ui_text(cr, ui_font, "Tasks", 28, top + 14, 150, 0, NAVH, 1, false);
		for (int i = 0; i < 9; i++) ui_text(cr, ui_font, nv[i], 28, top + ny[i], 170, 0, NAVL, 1, false);
		ui_text(cr, ui_font, "See also", 30, H - 60, 150, 0, NAVH, 1, false); draw_icon(cr, "shield", 16, 6, H - 36); ui_text(cr, ui_font, "Parental Controls", 28, H - 35, 165, 0, NAVL, 1, false);
		ui_text(cr, "Segoe UI 12", "Make changes to your user account", 223, top + 22, 520, 0, LNK2, 1, false);
		static const char *lk[7] = { "Change your password", "Remove your password", "Change your picture", "Change your account name", "Change your account type", "Manage another account", "Turn User Account Control on or off" };
		static const double ly[7] = { 61, 83, 105, 127, 150, 202, 224 }; static const bool sh[7] = { 0, 0, 0, 1, 1, 1, 1 };   /* the VM's, with a password set */
		for (int i = 0; i < 7; i++) { double x = 245; if (sh[i]) draw_icon(cr, "shield", 16, 227, top + ly[i] - 1); bool hot = inr((struct rect){ x, top + ly[i], 260, 16 }, px, py);
			ui_text(cr, ui_font, lk[i], x, top + ly[i], 270, 0, 0, hot ? 0.45 : 0.4, 0.8, 1, false); if (hot) { cairo_set_source_rgb(cr, 0, 0.4, 0.8); cairo_rectangle(cr, x, top + ly[i] + 15, ui_text_width(ui_font, lk[i]), 1); cairo_fill(cr); } }
		double cw = G.w - 200 - 245 - 14, cx = 533 - 8 + (G.w > 779 ? G.w - 779 : 0); (void)cw;
		cairo_set_source_rgb(cr, 241 / 255.0, 248 / 255.0, 254 / 255.0); cairo_rectangle(cr, cx, top + 55, 240, 86); cairo_fill(cr);
		cairo_set_source_rgb(cr, 224 / 255.0, 236 / 255.0, 245 / 255.0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, cx + 0.5, top + 55.5, 239, 85); cairo_stroke(cr);
		ua_frame(cr, ua_user_pic(ua_me()), cx + 14, top + 66, 48);                     /* the account tile, as on the VM: framed picture, name, type, password */
		if (n_litems) { ui_text(cr, "Segoe UI 11", litems[0].name, cx + 88, top + 70, 140, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, litems[0].sub, cx + 88, top + 89, 140, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Password protected", cx + 88, top + 104, 140, 0, 0, 0, 0, 1, false); }
		draw_top(cr); return;
	}
	static const char *tasks[9] = { "Add a printer", "Add or remove user accounts", "Scan for hardware changes", "Add a device", "Check for updates", "Change settings", "Change keyboards", "Change formats", "Settings" };
	static const char *heads[9] = { "Printers", "Make changes to your user account", "Device Manager", "Bluetooth Devices", "Windows Update", "Windows Firewall", "Keyboard", "Regional and Language Options", "Game Controllers" };
	ui_text(cr, ui_font, tasks[list_kind], 28, top + 14, 170, 0, NAVH, 1, false);
	if (!list_kind) ui_text(cr, ui_font, "Open the print server", 28, top + 40, 170, 0, NAVL, 1, false);
	ui_text(cr, "Segoe UI 12", heads[list_kind], 223, top + 20, 520, 0, LNK2, 1, false);
	if (list_kind >= 2) {
		if (list_busy) { ui_text(cr, ui_font, list_kind == 4 ? "Checking for updates... this can take a while." : "Please wait...", 223, top + 60, 520, 0, 0.2, 0.2, 0.2, 1, false); draw_top(cr); return; }
		if (!n_litems) ui_text(cr, ui_font, list_kind == 4 ? "Windows is up to date. There are no updates to install." : list_kind == 3 ? "No Bluetooth devices were found." : "Nothing to show.", 223, top + 60, 520, 0, 0, 0, 0, 1, false);
		cairo_save(cr); cairo_rectangle(cr, 200, top + 50, G.w - 200, H - top - 50); cairo_clip(cr);
		for (int i = 0; i < n_litems; i++) {
			double y = top + 56 + i * 22 - list_scroll; struct rect r = { 210, y, G.w - 230, 22 };
			if (lsel == i) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 1); else if (inr(r, px, py)) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 0);
			ui_text(cr, ui_font, litems[i].name, 222, y + 3, G.w - 480, 0, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, litems[i].sub, G.w - 250, y + 3, 230, 0, 0.4, 0.4, 0.4, 1, false);
		}
		cairo_restore(cr); draw_top(cr); return;
	}
	if (!n_litems) ui_text(cr, ui_font, list_kind ? "No user accounts were found." : "No printers are installed. Click \"Add a printer\" to set one up.", 223, top + 60, 520, 0, 0, 0, 0, 1, false);
	for (int i = 0; i < n_litems; i++) {
		double x = 223 + (i % 2) * 270, y = top + 60 + (i / 2) * 76; struct rect r = { x - 6, y - 4, 262, 70 };
		if (lsel == i) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 1); else if (inr(r, px, py)) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 0);
		if (list_kind) { static cairo_surface_t *pic; static bool tried; if (!tried) { tried = true; pic = logon_user_picture(); } if (pic) { cairo_save(cr); cairo_translate(cr, x, y + 4); cairo_scale(cr, 52.0 / cairo_image_surface_get_width(pic), 52.0 / cairo_image_surface_get_height(pic)); cairo_set_source_surface(cr, pic, 0, 0); cairo_paint(cr); cairo_restore(cr); } }
		else { char pp[700]; static cairo_surface_t *ic; if (!ic) { snprintf(pp, sizeof pp, "%s/controlpanel/c_printers.png", ui_assets_dir()); ic = cairo_image_surface_create_from_png(pp); } if (cairo_surface_status(ic) == CAIRO_STATUS_SUCCESS) { cairo_set_source_surface(cr, ic, x + 2, y + 4); cairo_paint(cr); } }
		ui_text(cr, ui_font_bold, litems[i].name, x + 64, y + 10, 190, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, litems[i].sub, x + 64, y + 29, 190, 0, 0.4, 0.4, 0.4, 1, false);
	}
	draw_top(cr);
}

static void draw_ap_page(cairo_t *cr); static void draw_apd(cairo_t *cr); static void draw_dfp(cairo_t *cr); static void draw_ow(cairo_t *cr); static void draw_pr(cairo_t *cr);
static void draw(cairo_t *cr) {
	r_help = (struct rect){ 0, 0, 0, 0 };                               /* set again by the pages that draw the ? button */
	if (list_mode) { draw_list_page(cr); return; }
	if (pf_mode) { draw_pf(cr); return; }
	if (power_mode) { draw_power(cr); return; }
	if (ap_mode) { draw_ap_page(cr); return; }
	if (apd_mode) { draw_apd(cr); return; }
	if (srh_mode) { draw_srh(cr); return; }
	if (dfp_mode) { draw_dfp(cr); return; }
	if (ow_mode) { draw_ow(cr); return; }
	if (pr_mode) { draw_pr(cr); return; }
	if (bnp_mode) { draw_bnp(cr); return; }
	if (bnw_mode) { draw_bnw(cr); return; }
	if (dt_mode) { draw_datetime(cr); return; }
	if (dtset_mode) { draw_dtset(cr); return; }
	if (tzset_mode) { draw_tzset(cr); return; }
	if (inetset_mode) { draw_inetset(cr); return; }
	if (dm_mode) { draw_devmgr(cr); return; }
	if (cd_mode && cd_kind == 5) { draw_folderopts(cr); return; }
	if (cd_mode && cd_kind == 9) { draw_pwadv(cr); return; }
	if (cd_mode) { draw_classic(cr); return; }
	if (games_mode) { draw_games(cr); return; }
	if (cp_mode) { draw_controlpanel(cr); return; }
	if (welcome_mode) { draw_welcome(cr); return; }
	if (system_mode) { draw_system(cr); return; }
	if (props_mode) { draw_props_window(cr); return; }
	cairo_set_source_rgb(cr, 252 / 255.0, 252 / 255.0, 252 / 255.0); cairo_paint(cr);
	draw_nav(cr);
	draw_list(cr);
	draw_preview(cr);
	draw_details(cr);
	draw_cmdbar(cr);
	draw_top(cr);
	draw_slide(cr);
	if (!dlgw_active()) dlg_draw(cr);
}

/* ---------- buffer ---------- */

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) {
	struct buf *buf = data;
	wl_buffer_destroy(b); munmap(buf->data, buf->size); free(buf);
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void chooser_sync_name(void);
/* Drawing is coalesced: handlers only mark the window dirty, and the main loop paints at most once per compositor frame.
 * (A mouse sends hundreds of motion events a second; painting a full window for each made the whole window lag.) */
static bool dirty, frame_wait;
static void frame_done(void *d, struct wl_callback *cb, uint32_t t) { (void)d; (void)t; wl_callback_destroy(cb); frame_wait = false; }
static const struct wl_callback_listener frame_listener = { .done = frame_done };
static void paint(void);
static void redraw(void) { dirty = true; }
static void paint(void) {
	if (chooser) chooser_sync_name();
	if (confirm_mode) { dlgw_sync(); return; }
	if (!G.configured) return;
	dlgw_sync();
	frame_wait = true;
	struct wl_callback *fcb = wl_surface_frame(G.surface);
	wl_callback_add_listener(fcb, &frame_listener, NULL);
	int w = G.w, h = G.h, stride = w * 4;
	size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-explorer", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	struct buf *buf = calloc(1, sizeof *buf);
	buf->data = data; buf->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, buf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	draw(cr);
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(G.surface, wb, 0, 0);
	wl_surface_damage_buffer(G.surface, 0, 0, w, h);
	wl_surface_commit(G.surface);
}

static bool raw_ctrl, raw_shift, raw_alt;
static struct xkb_context *xkb_ctx;
static struct xkb_keymap *xkb_map;
static struct xkb_state *xkb_st;
static double lp_px, lp_py;                                         /* the pointer on a popup surface */

/* ---------- input (state shared with the operations below) ---------- */


static void select_only(int v) {
	for (int i = 0; i < n_ents; i++) ents[i].sel = false;
	if (v >= 0 && v < n_vis) { ents[vis[v]].sel = true; anchor = v; }
}
static void ensure_visible(int v) {
	if (v < 0 || v >= n_vis || !lay) return;
	struct rect L = list_rect(), r = lay[v].r;
	if (view_mode == V_LIST) {
		if (r.x < scroll_x) scroll_x = r.x - PADX; else if (r.x + r.w > scroll_x + L.w) scroll_x = r.x + r.w - L.w + PADX;
		scroll_x = fmin(fmax(0, content_w - L.w), fmax(0, scroll_x));
	} else {
		if (r.y < scroll_y) scroll_y = r.y - 4; else if (r.y + r.h > scroll_y + L.h) scroll_y = r.y + r.h - L.h + 4;
		scroll_y = fmin(fmax(0, content_h_v - L.h), fmax(0, scroll_y));
	}
}
static void set_view(int m) {
	view_mode = m; scroll_x = scroll_y = 0;
	layout_compute();
	int c = -1; for (int v = 0; v < n_vis; v++) if (ents[vis[v]].sel) { c = v; break; }
	if (c >= 0) ensure_visible(c);
}
static void zoom(int dir) {                                      /* Ctrl + wheel: the icons get bigger or smaller */
	static const int seq[6] = { V_DETAILS, V_LIST, V_SMALL, V_MEDIUM, V_LARGE, V_XL };
	int i = 0; for (int k = 0; k < 6; k++) if (seq[k] == view_mode) i = k;
	i += dir; if (i < 0) i = 0; if (i > 5) i = 5;
	set_view(seq[i]);
}
static int nav_dir(xkb_keysym_t sym, int cur) {                 /* an arrow key: the neighbour in that direction, by position */
	if (cur < 0) return 0;
	if (view_mode == V_DETAILS) return sym == XKB_KEY_Down ? cur + 1 : sym == XKB_KEY_Up ? cur - 1 : cur;
	struct rect c = lay[cur].r;
	double cx = c.x + c.w / 2, cy = c.y + c.h / 2, bs = 1e18;
	int best = -1;
	for (int v = 0; v < n_vis; v++) {
		if (v == cur) continue;
		struct rect r = lay[v].r; double dx = r.x + r.w / 2 - cx, dy = r.y + r.h / 2 - cy, sc = -1;
		if (sym == XKB_KEY_Down && dy > c.h * 0.5) sc = dy * 1000 + fabs(dx);
		else if (sym == XKB_KEY_Up && dy < -c.h * 0.5) sc = -dy * 1000 + fabs(dx);
		else if (sym == XKB_KEY_Right && dx > c.w * 0.5 && fabs(dy) < c.h * 0.5) sc = dx * 1000 + fabs(dy);
		else if (sym == XKB_KEY_Left && dx < -c.w * 0.5 && fabs(dy) < c.h * 0.5) sc = -dx * 1000 + fabs(dy);
		if (sc >= 0 && sc < bs) { bs = sc; best = v; }
	}
	if (best >= 0) return best;
	return sym == XKB_KEY_Right ? cur + 1 : sym == XKB_KEY_Left ? cur - 1 : cur;
}
static int cur_row(void) { for (int v = 0; v < n_vis; v++) if (ents[vis[v]].sel && (anchor < 0 || v == anchor)) return v; return anchor; }
static void move_sel(int v, bool extend) {
	if (!n_vis) return;
	if (v < 0) v = 0;
	if (v >= n_vis) v = n_vis - 1;
	if (extend && anchor >= 0) {                                         /* shift: select from the anchor to here */
		int a = anchor < v ? anchor : v, b = anchor < v ? v : anchor;
		for (int i = 0; i < n_ents; i++) ents[i].sel = false;
		for (int i = a; i <= b; i++) ents[vis[i]].sel = true;
	} else select_only(v);
	ensure_visible(v);
}

/* ====================================================================================================================
 * Step 2: file operations, dialogs and menus
 * ================================================================================================================== */

/* ---------- the clipboard and undo ---------- */

static GPtrArray *clip;                              /* paths that Copy or Cut put there */
static bool clip_cut;

/* ---- the system clipboard: what we copy is offered as text/uri-list and x-special/gnome-copied-files, and what other programs copied can be pasted ---- */
static struct wl_data_device_manager *ddm; static struct wl_data_device *ddev;
static struct wl_data_source *clip_src;
struct payload { char *uris, *gnome, *text; };
static struct payload clip_pay, dnd_pay;
static struct wl_data_source *dnd_src; static struct wl_surface *dnd_icon;
static GPtrArray *dnd_paths;                           /* what this window is dragging */
static struct wl_data_offer *sel_offer; static char sel_mime[24][80]; static int sel_nm;
static struct wl_data_offer *pending_offer; static char pend_mime[24][80]; static int pend_nm;
static uint32_t last_serial_for_clip;
static void clip_set_selection(void);
enum { U_RENAME, U_MOVE, U_COPY, U_NEWDIR, U_TRASH };
struct undo { int kind, group; char *a, *b; };       /* RENAME/MOVE: a = where it is now, b = where it was; COPY/NEWDIR: a = the new item; TRASH: a = the original path */
#define UMAX 64
static struct undo undos[UMAX]; static int n_undo, undo_group;
static const char *undo_label[] = { "Undo Rename", "Undo Move", "Undo Copy", "Undo New Folder", "Undo Delete" };

static void undo_push(int kind, const char *a, const char *b) {
	if (n_undo == UMAX) { free(undos[0].a); free(undos[0].b); memmove(&undos[0], &undos[1], (UMAX - 1) * sizeof *undos); n_undo--; }
	undos[n_undo++] = (struct undo){ kind, undo_group, g_strdup(a), b ? g_strdup(b) : NULL };
}

/* ---------- the worker that copies, moves and deletes ---------- */

enum { J_COPY, J_MOVE, J_TRASH, J_DELETE };
struct job {
	int kind;
	GPtrArray *src; char *dest_dir;
	goffset total, done; int items_total, items_done;        /* progress, read by the window */
	char cur[256];
	volatile bool finished, cancelled;
	GCancellable *cancel;
	pthread_mutex_t m; pthread_cond_t c;
	int conflict;                                           /* 0 none, 1 waiting for an answer, 2 answered */
	int answer;                                             /* 0 replace, 1 skip, 2 keep both */
	char conflict_name[256], conflict_dir[256], conflict_src[1024], conflict_new[256];
	int all_set, all_ans;                                   /* "Do this for all current items" was ticked: the answer for every later conflict */
	goffset csize[2]; time_t cmtime[2];                     /* [0] the file being copied, [1] the one already there */
	GPtrArray *made;                                        /* what a copy / move created (for Undo) and the originals of moves */
	GPtrArray *olds;
	char err[256];
	pthread_t th;
	long started;
};
static struct job *job;
static int wake_fd = -1;

static void wake(void) { uint64_t one = 1; if (wake_fd >= 0 && write(wake_fd, &one, sizeof one) < 0) { } }

static goffset count_bytes(GFile *f, int *items) {
	GFileInfo *i = g_file_query_info(f, "standard::type,standard::size", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
	if (!i) return 0;
	goffset total = g_file_info_get_size(i);
	(*items)++;
	if (g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY) {
		GFileEnumerator *en = g_file_enumerate_children(f, "standard::name", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
		GFileInfo *ci;
		while (en && (ci = g_file_enumerator_next_file(en, NULL, NULL))) {
			GFile *c = g_file_get_child(f, g_file_info_get_name(ci));
			total += count_bytes(c, items);
			g_object_unref(c); g_object_unref(ci);
		}
		if (en) g_object_unref(en);
	}
	g_object_unref(i);
	return total;
}

static char *unique_name(const char *dir, const char *name, const char *suffix) {   /* "Name - Copy.ext", "Name - Copy (2).ext" */
	const char *dot = strrchr(name, '.');
	if (dot == name) dot = NULL;
	char base[256]; snprintf(base, sizeof base, "%.*s", dot ? (int)(dot - name) : (int)strlen(name), name);
	for (int n = 1; n < 1000; n++) {
		char cand[600];
		if (n == 1) snprintf(cand, sizeof cand, "%s%s%s", base, suffix, dot ? dot : "");
		else snprintf(cand, sizeof cand, "%s%s (%d)%s", base, suffix, n, dot ? dot : "");
		char *p = g_build_filename(dir, cand, NULL);
		if (!g_file_test(p, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK)) return p;
		g_free(p);
	}
	return g_build_filename(dir, name, NULL);
}

struct progress_ctx { struct job *j; goffset last; };
static void on_progress(goffset cur, goffset total, gpointer d) {
	(void)total;
	struct progress_ctx *pc = d;
	__atomic_add_fetch(&pc->j->done, cur - pc->last, __ATOMIC_RELAXED);
	pc->last = cur;
	wake();
}

static void delete_tree(GFile *f) {
	GFileInfo *i = g_file_query_info(f, "standard::type", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
	if (i && g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY) {
		GFileEnumerator *en = g_file_enumerate_children(f, "standard::name", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
		GFileInfo *ci;
		while (en && (ci = g_file_enumerator_next_file(en, NULL, NULL))) {
			GFile *c = g_file_get_child(f, g_file_info_get_name(ci));
			delete_tree(c);
			g_object_unref(c); g_object_unref(ci);
		}
		if (en) g_object_unref(en);
	}
	if (i) g_object_unref(i);
	g_file_delete(f, NULL, NULL);
}

/* "a (2).ini": what Vista calls the copy kept next to the one already there */
static char *numbered_name(const char *dir, const char *name) {
	const char *dot = strrchr(name, '.');
	if (dot == name) dot = NULL;
	char base[256]; snprintf(base, sizeof base, "%.*s", dot ? (int)(dot - name) : (int)strlen(name), name);
	for (int n = 2; n < 1000; n++) {
		char cand[600]; snprintf(cand, sizeof cand, "%s (%d)%s", base, n, dot ? dot : "");
		char *p = g_build_filename(dir, cand, NULL);
		bool used = g_file_test(p, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK);
		g_free(p);
		if (!used) return g_strdup(cand);
	}
	return g_strdup(name);
}

/* 0 replace, 1 skip, 2 keep both: asks the window and waits for the answer */
static int ask_conflict(struct job *j, const char *name, const char *dir, const char *srcpath) {
	if (j->all_set) return j->all_ans;
	char *dp0 = g_build_filename(dir, name, NULL); struct stat s0, s1; memset(&s0, 0, sizeof s0); memset(&s1, 0, sizeof s1);
	if (stat(srcpath, &s0) != 0) memset(&s0, 0, sizeof s0);
	if (stat(dp0, &s1) != 0) memset(&s1, 0, sizeof s1);
	g_free(dp0);
	char *nn = numbered_name(dir, name);
	pthread_mutex_lock(&j->m);
	snprintf(j->conflict_src, sizeof j->conflict_src, "%s", srcpath);
	snprintf(j->conflict_new, sizeof j->conflict_new, "%s", nn); g_free(nn);
	j->csize[0] = s0.st_size; j->cmtime[0] = s0.st_mtime; j->csize[1] = s1.st_size; j->cmtime[1] = s1.st_mtime;
	snprintf(j->conflict_name, sizeof j->conflict_name, "%s", name);
	snprintf(j->conflict_dir, sizeof j->conflict_dir, "%s", dir);
	j->conflict = 1;
	wake();
	while (j->conflict == 1 && !j->cancelled) pthread_cond_wait(&j->c, &j->m);
	int a = j->conflict == 2 ? j->answer : 1;
	j->conflict = 0;
	pthread_mutex_unlock(&j->m);
	return a;
}

static bool copy_tree(struct job *j, GFile *src, const char *dst_path, bool move) {
	if (j->cancelled) return false;
	GFileInfo *i = g_file_query_info(src, "standard::type,standard::name", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
	if (!i) return false;
	bool is_dir = g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY;
	char *name = g_file_get_basename(src);
	pthread_mutex_lock(&j->m); snprintf(j->cur, sizeof j->cur, "%s", name); pthread_mutex_unlock(&j->m);
	GFile *dst = g_file_new_for_path(dst_path);
	bool ok = true;
	if (is_dir) {
		if (!g_file_query_exists(dst, NULL)) g_file_make_directory_with_parents(dst, NULL, NULL);
		GFileEnumerator *en = g_file_enumerate_children(src, "standard::name", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
		GFileInfo *ci;
		while (en && (ci = g_file_enumerator_next_file(en, NULL, NULL))) {
			GFile *c = g_file_get_child(src, g_file_info_get_name(ci));
			char *dp = g_build_filename(dst_path, g_file_info_get_name(ci), NULL);
			if (g_file_test(dp, G_FILE_TEST_EXISTS) && g_file_info_get_file_type(ci) != G_FILE_TYPE_DIRECTORY) {
				char *cpath = g_file_get_path(c);
				int a = ask_conflict(j, g_file_info_get_name(ci), dst_path, cpath ? cpath : "");
				g_free(cpath);
				if (a == 1) { int it = 0; __atomic_add_fetch(&j->done, count_bytes(c, &it), __ATOMIC_RELAXED); g_free(dp); g_object_unref(c); g_object_unref(ci); continue; }
				if (a == 2) { char *nn = numbered_name(dst_path, g_file_info_get_name(ci)); g_free(dp); dp = g_build_filename(dst_path, nn, NULL); g_free(nn); }
			}
			ok = copy_tree(j, c, dp, move) && ok;
			g_free(dp); g_object_unref(c); g_object_unref(ci);
		}
		if (en) g_object_unref(en);
		if (move && ok) g_file_delete(src, NULL, NULL);
	} else {
		struct progress_ctx pc = { j, 0 };
		GError *err = NULL;
		GFileCopyFlags fl = G_FILE_COPY_OVERWRITE | G_FILE_COPY_NOFOLLOW_SYMLINKS | G_FILE_COPY_ALL_METADATA;
		ok = move ? g_file_move(src, dst, fl, j->cancel, on_progress, &pc, &err) : g_file_copy(src, dst, fl, j->cancel, on_progress, &pc, &err);
		if (!ok && err && !g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
			pthread_mutex_lock(&j->m); snprintf(j->err, sizeof j->err, "%s: %s", name, err->message); pthread_mutex_unlock(&j->m);
		}
		if (err) g_error_free(err);
	}
	{ static int slow = -1; if (slow < 0) { const char *e = getenv("WAYHORN_EXPLORER_SLOW_MS"); slow = e ? atoi(e) : 0; } if (slow > 0) usleep(slow * 1000); }   /* a developer knob to watch the progress box */
	__atomic_add_fetch(&j->items_done, 1, __ATOMIC_RELAXED);
	g_object_unref(dst); g_free(name); g_object_unref(i);
	wake();
	return ok;
}

static void *job_main(void *arg) {
	struct job *j = arg;
	int items = 0;
	for (guint k = 0; k < j->src->len; k++) { GFile *f = g_file_new_for_path(g_ptr_array_index(j->src, k)); j->total += count_bytes(f, &items); g_object_unref(f); }
	j->items_total = items;
	wake();
	for (guint k = 0; k < j->src->len && !j->cancelled; k++) {
		const char *sp = g_ptr_array_index(j->src, k);
		GFile *src = g_file_new_for_path(sp);
		char *name = g_path_get_basename(sp);
		if (j->kind == J_TRASH) {
			pthread_mutex_lock(&j->m); snprintf(j->cur, sizeof j->cur, "%s", name); pthread_mutex_unlock(&j->m);
			GError *err = NULL;
			if (g_file_trash(src, NULL, &err)) { g_ptr_array_add(j->made, g_strdup(sp)); }
			else { snprintf(j->err, sizeof j->err, "%s: %s", name, err ? err->message : "could not move to the Recycle Bin"); }
			if (err) g_error_free(err);
			__atomic_add_fetch(&j->items_done, 1, __ATOMIC_RELAXED);
		} else if (j->kind == J_DELETE) {
			pthread_mutex_lock(&j->m); snprintf(j->cur, sizeof j->cur, "%s", name); pthread_mutex_unlock(&j->m);
			delete_tree(src);
			__atomic_add_fetch(&j->items_done, 1, __ATOMIC_RELAXED);
		} else {
			bool move = j->kind == J_MOVE;
			char *srcdir = g_path_get_dirname(sp);
			char *dp = g_build_filename(j->dest_dir, name, NULL);
			bool same = !strcmp(srcdir, j->dest_dir);
			g_free(srcdir);
			bool skip = false;
			if (g_file_test(dp, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK)) {
				if (same) { if (move) skip = true; else { g_free(dp); dp = unique_name(j->dest_dir, name, " - Copy"); } }
				else {
					struct stat st; bool dir = stat(dp, &st) == 0 && S_ISDIR(st.st_mode);
					if (!dir) {
						int a = ask_conflict(j, name, j->dest_dir, sp);
						if (a == 1) skip = true; else if (a == 2) { char *nn = numbered_name(j->dest_dir, name); g_free(dp); dp = g_build_filename(j->dest_dir, nn, NULL); g_free(nn); }
					}
				}
			}
			if (!skip && !j->cancelled) {
				if (copy_tree(j, src, dp, move)) { g_ptr_array_add(j->made, g_strdup(dp)); g_ptr_array_add(j->olds, g_strdup(sp)); }
			}
			g_free(dp);
		}
		g_free(name); g_object_unref(src);
	}
	j->finished = true;
	wake();
	return NULL;
}

static void select_names(GPtrArray *paths);
static void reload_after_job(void);

static void job_start(int kind, GPtrArray *src, const char *dest) {
	if (job) { g_ptr_array_unref(src); return; }
	job = calloc(1, sizeof *job);
	job->kind = kind; job->src = src; job->dest_dir = dest ? g_strdup(dest) : NULL;
	job->cancel = g_cancellable_new();
	job->made = g_ptr_array_new_with_free_func(g_free);
	job->olds = g_ptr_array_new_with_free_func(g_free);
	pthread_mutex_init(&job->m, NULL); pthread_cond_init(&job->c, NULL);
	job->started = now_ms();
	pthread_create(&job->th, NULL, job_main, job);
}

/* ---------- dialogs: a Vista-looking box in the middle of the window ---------- */

enum { D_NONE, D_TRASH, D_DELETE, D_PROGRESS, D_CONFLICT, D_ERROR, D_PROPS, D_OVERWRITE, D_EXTRACT, D_PASSWORD, D_XPROGRESS, D_BURNDEL, D_MMDEL, D_MMPROG, D_MMPROPS, D_MMREN, D_MMADD };   /* D_MM*: Memento's (shell/memento.c) */
static char ch_pending[PATH_MAX];
struct dlg { int kind; char title[64], l1[300], l2[300], l3[300]; const char *icon; int nbtn, def, hover; char btn[4][40]; struct rect br[4]; struct rect box;
	char key[10][48], val[10][200]; int nkv;
	char key2[12][48], val2[12][200]; int nkv2; int tab; struct rect tr[2];
	char edit[PATH_MAX]; bool mask, chk; struct rect edit_r, chk_r, browse_r; };
static struct dlg dlg;

static void dlg_close(void) { memset(&dlg, 0, sizeof dlg); }
static void dlg_buttons(int n, int def, const char *a, const char *b, const char *c) {
	dlg.nbtn = n; dlg.def = def;
	snprintf(dlg.btn[0], 40, "%s", a ? a : ""); snprintf(dlg.btn[1], 40, "%s", b ? b : ""); snprintf(dlg.btn[2], 40, "%s", c ? c : "");
}

static void fmt_bytes(goffset b, char *out, size_t n) {
	if (b < 1024) snprintf(out, n, "%lld bytes", (long long)b);
	else if (b < 1024 * 1024) snprintf(out, n, "%.1f KB", b / 1024.0);
	else if (b < 1024LL * 1024 * 1024) snprintf(out, n, "%.1f MB", b / 1048576.0);
	else snprintf(out, n, "%.2f GB", b / 1073741824.0);
}

static void selected_paths(GPtrArray *out) { for (int i = 0; i < n_ents; i++) if (ents[i].sel) g_ptr_array_add(out, g_strdup(ents[i].path)); }
static int n_selected(void) { int n = 0; for (int i = 0; i < n_ents; i++) if (ents[i].sel) n++; return n; }
static struct entry *only_selected(void) { struct entry *r = NULL; int n = 0; for (int i = 0; i < n_ents; i++) if (ents[i].sel) { r = &ents[i]; n++; } return n == 1 ? r : NULL; }
static struct entry *only_selected_fwd(void) { return only_selected(); }
static struct prninfo *prn_sel(void) { struct entry *e = printers ? only_selected() : NULL; return e && e->orig ? prn_of(e->orig) : NULL; }
/* the printer commands: CUPS's own tools; what needs an administrator goes through pkexec */
static void prn_cmd(int act) {
	struct prninfo *p = prn_sel(); char c[600];
	if (!p) return;
	switch (act) {
	case A_PRN_QUEUE: case A_PRN_PROPS: snprintf(c, sizeof c, "xdg-open 'http://localhost:631/printers/%s'", p->name); wc_activate(c); break;
	case A_PRN_PREFS: snprintf(c, sizeof c, "xdg-open 'http://localhost:631/printers/%s?op=set-printer-options'", p->name); wc_activate(c); break;   /* CUPS's options page */
	case A_PRN_SHARE: wc_activate("xdg-open http://localhost:631/admin"); break;
	case A_PRN_DEFAULT: snprintf(c, sizeof c, "lpoptions -d '%s' >/dev/null 2>&1", p->name); if (system(c) != 0) { } reload_pending = true; break;   /* the user's default: no password */
	case A_PRN_PAUSE: snprintf(c, sizeof c, "pkexec sh -c \"%s '%s'\"", p->paused ? "cupsenable" : "cupsdisable", p->name); wc_activate(c); reload_pending = true; break;
	case A_PRN_DELETE: snprintf(c, sizeof c, "zenity --question --title=Printers --text='Are you sure you want to delete this printer?' 2>/dev/null && pkexec lpadmin -x '%s'", p->name); wc_activate(c); reload_pending = true; break;
	case A_PRN_REFRESH: reload_pending = true; break;
	}
}

static void ask_delete(bool permanent) {
	if (in_arc()) { arc_readonly(); return; }
	int n = n_selected();
	if (!n) return;
	if (in_trash()) permanent = true;                              /* inside the Recycle Bin a delete is final, so Vista asks about deleting for good */
	struct entry *e = only_selected();
	dlg_close();
	dlg.kind = permanent ? D_DELETE : D_TRASH;
	snprintf(dlg.title, sizeof dlg.title, "%s", n == 1 ? (e->dir ? "Delete Folder" : "Delete File") : "Delete Multiple Items");
	if (n == 1) {
		snprintf(dlg.l1, sizeof dlg.l1, permanent ? "Are you sure you want to permanently delete this %s?" : "Are you sure you want to move this %s to the Recycle Bin?", e->dir ? "folder" : "file");
		snprintf(dlg.l2, sizeof dlg.l2, "%s", e->name);
		char sz[48] = ""; if (!e->dir) fmt_bytes(e->size, sz, sizeof sz);
		struct tm tm; localtime_r(&e->mtime, &tm); char t[48]; strftime(t, sizeof t, "%x %H:%M", &tm);
		if (sz[0]) snprintf(dlg.l3, sizeof dlg.l3, "Size: %s|Date modified: %s", sz, t); else snprintf(dlg.l3, sizeof dlg.l3, "Date modified: %s", t);
		dlg.icon = e->icon;
	} else {
		snprintf(dlg.l1, sizeof dlg.l1, permanent ? "Are you sure you want to permanently delete these %d items?" : "Are you sure you want to move these %d items to the Recycle Bin?", n);
		dlg.icon = "folder";
	}
	dlg_buttons(2, 0, "Yes", "No", NULL);
}

/* ---- the Recycle Bin (freedesktop Trash/files): Vista's "Empty the Recycle Bin" and "Restore" commands ---- */
static bool in_trash(void) { char tp[PATH_MAX]; snprintf(tp, sizeof tp, "%s/Trash/files", g_get_user_data_dir()); return !computer && !recent && !printers && !strcmp(cwd, tp); }
static void trash_restore(bool all) {
	char *info_dir = g_build_filename(g_get_user_data_dir(), "Trash", "info", NULL);
	for (int i = 0; i < n_ents; i++) {
		if (!all && !ents[i].sel) continue;
		char *ip = g_strdup_printf("%s/%s.trashinfo", info_dir, ents[i].name), *txt = NULL;
		if (g_file_get_contents(ip, &txt, NULL, NULL)) {
			char *pl = strstr(txt, "Path="); if (pl) { pl += 5; char *nl = strchr(pl, '\n'); if (nl) *nl = 0; char *orig = g_uri_unescape_string(pl, NULL);
				if (orig) { char *dir = g_path_get_dirname(orig); g_mkdir_with_parents(dir, 0755); if (!g_file_test(orig, G_FILE_TEST_EXISTS) && rename(ents[i].path, orig) == 0) unlink(ip); g_free(dir); g_free(orig); } }
			g_free(txt);
		}
		g_free(ip);
	}
	g_free(info_dir);
	load_dir(true);
}
static void trash_empty_info(void) { char *cmd = g_strdup_printf("rm -rf '%s/Trash/info/'* 2>/dev/null", g_get_user_data_dir()); if (system(cmd)) {} g_free(cmd); }

static void do_delete(bool permanent) {
	GPtrArray *src = g_ptr_array_new_with_free_func(g_free);
	selected_paths(src);
	undo_group++;
	if (permanent) {                                               /* items deleted for good from the bin also lose their .trashinfo record, wherever the dialog was started from */
		char *tf = g_build_filename(g_get_user_data_dir(), "Trash", "files", NULL);
		for (guint i = 0; i < src->len; i++) {
			char *d = g_path_get_dirname(g_ptr_array_index(src, i));
			if (!strcmp(d, tf)) { char *b = g_path_get_basename(g_ptr_array_index(src, i)), *ip = g_strdup_printf("%s/Trash/info/%s.trashinfo", g_get_user_data_dir(), b); unlink(ip); g_free(ip); g_free(b); }
			g_free(d);
		}
		g_free(tf);
	}
	job_start(permanent ? J_DELETE : J_TRASH, src, NULL);
}

static bool offer_has(const char *mime) { for (int i = 0; i < sel_nm; i++) if (!strcmp(sel_mime[i], mime)) return true; return false; }
static bool clip_available(void) {
	if (clip_src && clip && clip->len) return true;
	return sel_offer && (offer_has("x-special/gnome-copied-files") || offer_has("text/uri-list"));
}

/* read what another program put on the clipboard (a short blocking read: they answer from their own loop) */
static char *offer_read(const char *mime) {
	int fds[2];
	if (!sel_offer || pipe2(fds, O_CLOEXEC) < 0) return NULL;
	wl_data_offer_receive(sel_offer, mime, fds[1]);
	close(fds[1]);
	wl_display_flush(G.display);
	GString *out = g_string_new(NULL);
	long until = now_ms() + 1500;
	for (;;) {
		struct pollfd pf = { fds[0], POLLIN, 0 };
		long left = until - now_ms();
		if (left <= 0 || poll(&pf, 1, (int)left) <= 0) break;
		char buf[4096]; ssize_t n = read(fds[0], buf, sizeof buf);
		if (n <= 0) break;
		g_string_append_len(out, buf, n);
	}
	close(fds[0]);
	return g_string_free(out, FALSE);
}

static GPtrArray *paths_from_offer(bool *cut) {
	*cut = false;
	const char *mime = offer_has("x-special/gnome-copied-files") ? "x-special/gnome-copied-files" : offer_has("text/uri-list") ? "text/uri-list" : NULL;
	if (!mime) return NULL;
	char *data = offer_read(mime);
	if (!data) return NULL;
	GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
	char **lines = g_strsplit_set(data, "\r\n", -1);
	bool first = true;
	for (char **l = lines; *l; l++) {
		if (!**l) continue;
		if (first && !strcmp(mime, "x-special/gnome-copied-files")) { *cut = !strcmp(*l, "cut"); first = false; continue; }
		first = false;
		if (**l == '#') continue;
		char *p = g_str_has_prefix(*l, "file://") ? g_filename_from_uri(*l, NULL, NULL) : NULL;
		if (p) g_ptr_array_add(out, p);
	}
	g_strfreev(lines); g_free(data);
	return out;
}

static void do_paste(void) {
	if (in_arc()) { arc_readonly(); return; }
	if (job) return;
	GPtrArray *src = NULL; bool cut = false;
	if (clip_src && clip && clip->len) {
		src = g_ptr_array_new_with_free_func(g_free);
		for (guint i = 0; i < clip->len; i++) g_ptr_array_add(src, g_strdup(g_ptr_array_index(clip, i)));
		cut = clip_cut;
	} else src = paths_from_offer(&cut);
	if (!src || !src->len) { if (src) g_ptr_array_unref(src); return; }
	undo_group++;
	job_start(cut ? J_MOVE : J_COPY, src, cwd);
	if (cut && clip_src) {                                   /* what was cut is gone from the clipboard once it moves */
		if (clip) { g_ptr_array_free(clip, TRUE); clip = NULL; }
		if (ddev) wl_data_device_set_selection(ddev, NULL, last_serial_for_clip);
		if (clip_src) { wl_data_source_destroy(clip_src); clip_src = NULL; }
	}
}

static void src_target(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void src_send(void *d, struct wl_data_source *s, const char *mime, int32_t fd) {
	(void)s;
	struct payload *pl = d;
	const char *data = !strcmp(mime, "text/uri-list") ? pl->uris : !strcmp(mime, "x-special/gnome-copied-files") ? pl->gnome : pl->text;
	if (data) { size_t n = strlen(data); ssize_t w = write(fd, data, n); (void)w; }
	close(fd);
}
static void src_cancelled(void *d, struct wl_data_source *s) {
	(void)d;
	if (s == clip_src) clip_src = NULL;                      /* another program copied something: ours is no longer the clipboard */
	if (s == dnd_src) { dnd_src = NULL; if (dnd_paths) { g_ptr_array_free(dnd_paths, TRUE); dnd_paths = NULL; } if (dnd_icon) { wl_surface_destroy(dnd_icon); dnd_icon = NULL; } }
	wl_data_source_destroy(s);
}
static void src_dnd_drop(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void src_dnd_finished(void *d, struct wl_data_source *s) {
	(void)d;
	if (s == dnd_src) { dnd_src = NULL; if (dnd_paths) { g_ptr_array_free(dnd_paths, TRUE); dnd_paths = NULL; } if (dnd_icon) { wl_surface_destroy(dnd_icon); dnd_icon = NULL; } wl_data_source_destroy(s); }
}
static void src_action(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }
static const struct wl_data_source_listener src_listener = { src_target, src_send, src_cancelled, src_dnd_drop, src_dnd_finished, src_action };

static void build_payload(struct payload *pl, GPtrArray *paths, bool cut) {
	GString *uris = g_string_new(NULL), *gn = g_string_new(cut ? "cut" : "copy"), *tx = g_string_new(NULL);
	for (guint i = 0; i < paths->len; i++) {
		char *u = g_filename_to_uri(g_ptr_array_index(paths, i), NULL, NULL);
		if (!u) continue;
		g_string_append_printf(uris, "%s\r\n", u); g_string_append_printf(gn, "\n%s", u);
		g_string_append_printf(tx, "%s%s", tx->len ? "\n" : "", (char *)g_ptr_array_index(paths, i));
		g_free(u);
	}
	g_free(pl->uris); g_free(pl->gnome); g_free(pl->text);
	pl->uris = g_string_free(uris, FALSE); pl->gnome = g_string_free(gn, FALSE); pl->text = g_string_free(tx, FALSE);
}

static void offer_formats(struct wl_data_source *src) {
	wl_data_source_offer(src, "x-special/gnome-copied-files");
	wl_data_source_offer(src, "text/uri-list");
	wl_data_source_offer(src, "text/plain;charset=utf-8");
	wl_data_source_offer(src, "text/plain");
}

static void clip_set_selection(void) {
	if (!ddev || !ddm || !clip || !clip->len) return;
	build_payload(&clip_pay, clip, clip_cut);
	if (clip_src) { wl_data_source_destroy(clip_src); clip_src = NULL; }
	clip_src = wl_data_device_manager_create_data_source(ddm);
	wl_data_source_add_listener(clip_src, &src_listener, &clip_pay);
	offer_formats(clip_src);
	wl_data_device_set_selection(ddev, clip_src, last_serial_for_clip);
}

/* Ctrl+C / Ctrl+V in a text field: plain text on the clipboard. While we own the clipboard the text is ours (reading our
 * own offer would wait on this very loop), otherwise it is read from the other program's offer. */
static struct payload tf_pay;
static void tf_text_to_clipboard(const char *t, size_t n) {
	if (!ddev || !ddm || !n) return;
	g_free(tf_pay.text); tf_pay.text = g_strndup(t, n);
	if (clip) { g_ptr_array_free(clip, TRUE); clip = NULL; }       /* the files copied before are no longer on the clipboard */
	if (clip_src) { wl_data_source_destroy(clip_src); clip_src = NULL; }
	clip_src = wl_data_device_manager_create_data_source(ddm);
	wl_data_source_add_listener(clip_src, &src_listener, &tf_pay);
	wl_data_source_offer(clip_src, "text/plain;charset=utf-8");
	wl_data_source_offer(clip_src, "text/plain");
	wl_data_source_offer(clip_src, "UTF8_STRING");
	wl_data_device_set_selection(ddev, clip_src, last_serial_for_clip);
}
static char *tf_clipboard_text(void) {
	if (clip_src) {
		if (clip && clip->len) { build_payload(&clip_pay, clip, clip_cut); return g_strdup(clip_pay.text); }
		return tf_pay.text ? g_strdup(tf_pay.text) : NULL;
	}
	const char *m = offer_has("text/plain;charset=utf-8") ? "text/plain;charset=utf-8" : offer_has("UTF8_STRING") ? "UTF8_STRING" : offer_has("text/plain") ? "text/plain" : NULL;
	if (!m) return NULL;
	char *t = offer_read(m);
	if (t && !g_utf8_validate(t, -1, NULL)) { g_free(t); return NULL; }
	return t;
}

static void arc_copy_out(void);
static void do_copy_cut(bool cut) {
	if (!n_selected()) return;
	if (in_arc()) { arc_copy_out(); return; }
	if (clip) g_ptr_array_free(clip, TRUE);
	clip = g_ptr_array_new_with_free_func(g_free);
	selected_paths(clip);
	clip_cut = cut;
	clip_set_selection();
}

/* the data device: which formats the current clipboard offers */
static void off_offer(void *d, struct wl_data_offer *o, const char *mime) { (void)d; if (o == pending_offer && pend_nm < 24) snprintf(pend_mime[pend_nm++], 80, "%s", mime); }
/* ---- drag and drop: this window as a drop target ---- */
static struct wl_data_offer *dnd_offer; static char dnd_mime[24][80]; static int dnd_nm; static uint32_t dnd_serial, dnd_action;
static char dnd_target[PATH_MAX]; static bool dnd_over;
static void off_src_actions(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static void off_action(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; if (o == dnd_offer) dnd_action = a; }
static const struct wl_data_offer_listener off_listener = { off_offer, off_src_actions, off_action };
static void dd_data_offer(void *d, struct wl_data_device *dev, struct wl_data_offer *o) {
	(void)d; (void)dev;
	if (pending_offer && pending_offer != sel_offer && pending_offer != dnd_offer) wl_data_offer_destroy(pending_offer);
	pending_offer = o; pend_nm = 0;
	wl_data_offer_add_listener(o, &off_listener, NULL);
}
static void dd_selection(void *d, struct wl_data_device *dev, struct wl_data_offer *o) {
	(void)d; (void)dev;
	if (sel_offer && sel_offer != o) wl_data_offer_destroy(sel_offer);
	sel_offer = o; sel_nm = 0;
	if (o) { memcpy(sel_mime, pend_mime, sizeof sel_mime); sel_nm = pend_nm; }
	pending_offer = NULL;
}
static int row_at(double x, double y);
static int fav_at(double x, double y);
static int tree_at(double x, double y, bool *on_arrow);

/* where a drop at (x, y) would land: a folder row, a Favorite Link, a tree folder, or the folder being shown */
static bool dnd_resolve(double x, double y, char *out) {
	hover_row = hover_fav = hover_tree = -1;
	int v = row_at(x, y);
	if (v >= 0 && ents[vis[v]].dir) { hover_row = v; snprintf(out, PATH_MAX, "%s", ents[vis[v]].path); return true; }
	int fa = fav_at(x, y);
	if (fa >= 0) { hover_fav = fa; snprintf(out, PATH_MAX, "%s", favs[fa].path); return true; }
	bool arrow; int ti = tree_at(x, y, &arrow);
	if (ti >= 0) { hover_tree = ti; snprintf(out, PATH_MAX, "%s", tree[ti].path); return true; }
	if (inr(list_rect(), x, y)) { snprintf(out, PATH_MAX, "%s", cwd); return true; }
	return false;
}
static void dd_enter(void *d, struct wl_data_device *dev, uint32_t serial, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o) {
	(void)d; (void)dev;
	if (!o || sf != G.surface) return;
	dnd_offer = o; dnd_serial = serial; memcpy(dnd_mime, pend_mime, sizeof dnd_mime); dnd_nm = pend_nm; pending_offer = NULL; dnd_over = true; dnd_action = 0;
	bool uri = false; for (int i = 0; i < dnd_nm; i++) if (!strcmp(dnd_mime[i], "text/uri-list")) uri = true;
	bool ok = uri && (mm_mode ? mm_drop_ok() : dnd_resolve(wl_fixed_to_double(x), wl_fixed_to_double(y), dnd_target));
	wl_data_offer_accept(o, serial, ok ? "text/uri-list" : NULL);
	wl_data_offer_set_actions(o, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY | WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE,
		dnd_paths ? WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE : WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);   /* dragged within Explorer: move; from elsewhere: copy */
	redraw();
}
static void dd_leave(void *d, struct wl_data_device *dev) {
	(void)d; (void)dev;
	dnd_over = false; hover_row = hover_fav = hover_tree = -1;
	if (dnd_offer) { wl_data_offer_destroy(dnd_offer); dnd_offer = NULL; }
	redraw();
}
static void dd_motion(void *d, struct wl_data_device *dev, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)dev; (void)t;
	if (!dnd_offer) return;
	bool ok = mm_mode ? mm_drop_ok() : dnd_resolve(wl_fixed_to_double(x), wl_fixed_to_double(y), dnd_target);
	wl_data_offer_accept(dnd_offer, dnd_serial, ok ? "text/uri-list" : NULL);
	redraw();
}
static void dd_drop(void *d, struct wl_data_device *dev) {
	(void)d; (void)dev;
	if (!dnd_offer) return;
	struct wl_data_offer *o = dnd_offer;
	char *data = NULL;
	bool own = dnd_src != NULL && dnd_paths != NULL;
	if (!own) { int fds[2]; if (pipe2(fds, O_CLOEXEC) == 0) {
		wl_data_offer_receive(o, "text/uri-list", fds[1]); close(fds[1]); wl_display_flush(G.display);
		GString *out = g_string_new(NULL); long until = now_ms() + 1500;
		for (;;) { struct pollfd pf = { fds[0], POLLIN, 0 }; long left = until - now_ms(); if (left <= 0 || poll(&pf, 1, (int)left) <= 0) break; char buf[4096]; ssize_t n = read(fds[0], buf, sizeof buf); if (n <= 0) break; g_string_append_len(out, buf, n); }
		close(fds[0]); data = g_string_free(out, FALSE); } }
	bool move = own ? dnd_action != WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY : dnd_action == WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE;
	GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
	if (own) for (guint i = 0; i < dnd_paths->len; i++) g_ptr_array_add(paths, g_strdup(g_ptr_array_index(dnd_paths, i)));
	if (data) { char **lines = g_strsplit_set(data, "\r\n", -1); for (char **l = lines; *l; l++) { char *pth = **l && g_str_has_prefix(*l, "file://") ? g_filename_from_uri(*l, NULL, NULL) : NULL; if (pth) g_ptr_array_add(paths, pth); } g_strfreev(lines); g_free(data); }
	if (mm_mode) { wl_data_offer_finish(o); wl_data_offer_destroy(o); dnd_offer = NULL; dnd_over = false; mm_drop(paths); redraw(); return; }   /* Memento: install / import / add */
	/* a move onto the folder an item already sits in changes nothing */
	for (guint i = paths->len; i > 0; i--) {
		char *dir = g_path_get_dirname(g_ptr_array_index(paths, i - 1));
		bool same = move && !strcmp(dir, dnd_target);
		const char *src = g_ptr_array_index(paths, i - 1);
		bool into_self = !strcmp(src, dnd_target) || (g_str_has_prefix(dnd_target, src) && dnd_target[strlen(src)] == '/');
		g_free(dir);
		if (same || into_self) g_ptr_array_remove_index(paths, i - 1);
	}
	wl_data_offer_finish(o);
	wl_data_offer_destroy(o); dnd_offer = NULL; dnd_over = false; hover_row = hover_fav = hover_tree = -1;
	if (paths->len && !job && !in_arc()) { undo_group++; job_start(move ? J_MOVE : J_COPY, paths, dnd_target); } else g_ptr_array_unref(paths);
	redraw();
}
static const struct wl_data_device_listener dd_listener = { dd_data_offer, dd_enter, dd_leave, dd_motion, dd_drop, dd_selection };
static void try_data_device(void) {
	if (ddev || !ddm || !G.seat) return;
	ddev = wl_data_device_manager_get_data_device(ddm, G.seat);
	wl_data_device_add_listener(ddev, &dd_listener, NULL);
}

static void show_error(const char *title, const char *msg) {
	dlg_close();
	dlg.kind = D_ERROR; dlg.icon = "file";
	ui_play_sound("SystemHand");
	snprintf(dlg.title, sizeof dlg.title, "%s", title);
	snprintf(dlg.l1, sizeof dlg.l1, "%s", msg);
	dlg_buttons(1, 0, "OK", NULL, NULL);
}

/* the job finished or was cancelled: record Undo, refresh, select what arrived */
static void job_finish(void) {
	struct job *j = job;
	pthread_join(j->th, NULL);
	if (j->kind == J_TRASH) for (guint i = 0; i < j->made->len; i++) undo_push(U_TRASH, g_ptr_array_index(j->made, i), NULL);
	else if (j->kind == J_COPY) for (guint i = 0; i < j->made->len; i++) undo_push(U_COPY, g_ptr_array_index(j->made, i), NULL);
	else if (j->kind == J_MOVE) for (guint i = 0; i < j->made->len; i++) undo_push(U_MOVE, g_ptr_array_index(j->made, i), g_ptr_array_index(j->olds, i));
	char err[256]; snprintf(err, sizeof err, "%s", j->err);
	GPtrArray *made = j->kind == J_COPY || j->kind == J_MOVE ? j->made : NULL;
	if (made && made->len && j->dest_dir) bn_waiting_balloon(j->dest_dir);   /* files now wait for a disc: Vista's balloon */
	reload_after_job();
	if (made) select_names(made);
	g_cancellable_cancel(j->cancel); g_object_unref(j->cancel);
	g_ptr_array_unref(j->src); g_ptr_array_unref(j->made); g_ptr_array_unref(j->olds);
	g_free(j->dest_dir); free(j); job = NULL;
	if (dlg.kind == D_PROGRESS || dlg.kind == D_CONFLICT) dlg_close();
	if (err[0]) show_error("Error", err);
}

static void do_undo(void) {
	if (in_arc()) return;
	if (!n_undo || job) return;
	int g = undos[n_undo - 1].group;
	char errs[256] = "";
	while (n_undo && undos[n_undo - 1].group == g) {
		struct undo u = undos[--n_undo];
		GFile *a = g_file_new_for_path(u.a);
		GError *err = NULL;
		switch (u.kind) {
		case U_RENAME: case U_MOVE: { GFile *b = g_file_new_for_path(u.b); g_file_move(a, b, G_FILE_COPY_NONE, NULL, NULL, NULL, &err); g_object_unref(b); break; }
		case U_COPY: case U_NEWDIR: delete_tree(a); break;
		case U_TRASH: { /* find it in the trash by its original path (the freedesktop Trash/info files) and put it back */
			const char *dh = g_get_user_data_dir();
			char *info_dir = g_build_filename(dh, "Trash", "info", NULL), *files_dir = g_build_filename(dh, "Trash", "files", NULL);
			DIR *td = opendir(info_dir);
			struct dirent *de; bool done = false;
			while (td && !done && (de = readdir(td))) {
				size_t l = strlen(de->d_name);
				if (l < 11 || strcmp(de->d_name + l - 10, ".trashinfo")) continue;
				char *ip = g_build_filename(info_dir, de->d_name, NULL);
				gchar *content = NULL;
				if (g_file_get_contents(ip, &content, NULL, NULL)) {
					char *pl = strstr(content, "\nPath=");
					if (pl) {
						pl += 6; char *nl = strchr(pl, '\n'); if (nl) *nl = 0;
						char *orig = g_uri_unescape_string(pl, NULL);
						if (orig && !strcmp(orig, u.a)) {
							char nm[512]; snprintf(nm, sizeof nm, "%.*s", (int)(l - 10), de->d_name);
							char *tp = g_build_filename(files_dir, nm, NULL);
							GFile *t = g_file_new_for_path(tp);
							g_file_move(t, a, G_FILE_COPY_NONE, NULL, NULL, NULL, &err);
							if (!err) unlink(ip);
							g_object_unref(t); g_free(tp); done = true;
						}
						g_free(orig);
					}
					g_free(content);
				}
				g_free(ip);
			}
			if (td) closedir(td);
			g_free(info_dir); g_free(files_dir);
			break; }
		}
		if (err) { snprintf(errs, sizeof errs, "%s", err->message); g_error_free(err); }
		g_object_unref(a); free(u.a); free(u.b);
	}
	load_dir(true);
	if (errs[0]) show_error("Undo", errs);
}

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
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, px0, py0, pw, ph); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		/* the tabs */
		static const char *tabn[2] = { "General", "Details" };
		double tx = x + 16;
		for (int i = 0; i < 2; i++) {
			int tw = ui_text_width(ui_font, tabn[i]) + 16;
			bool act = pr.tab == i;
			pr.tab_r[i] = (struct rect){ tx, y + (act ? 34 : 37), tw, act ? 22 : 19 };
			cairo_pattern_t *tg = cairo_pattern_create_linear(0, pr.tab_r[i].y, 0, pr.tab_r[i].y + pr.tab_r[i].h);
			if (act) { cairo_pattern_add_color_stop_rgb(tg, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(tg, 1, 1, 1, 1); }
			else { cairo_pattern_add_color_stop_rgb(tg, 0, 244 / 255.0, 244 / 255.0, 244 / 255.0); cairo_pattern_add_color_stop_rgb(tg, 1, 222 / 255.0, 222 / 255.0, 222 / 255.0); }
			cairo_set_source(cr, tg); cairo_rectangle(cr, tx + 0.5, pr.tab_r[i].y + 0.5, tw - 1, pr.tab_r[i].h + (act ? 1 : 0)); cairo_fill_preserve(cr); cairo_pattern_destroy(tg);
			cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_stroke(cr);
			if (act) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, tx + 1, y + 55.5, tw - 2, 1.5); cairo_fill(cr); }
			ui_text(cr, ui_font, tabn[i], tx + 8, pr.tab_r[i].y + 3, tw - 16, 0, 0, 0, 0, 1, false);
			tx += tw + 2;
		}
		double lx = x + 28, vx = x + 102, ty = y + 122;
		if (pr.tab == 0) {
			draw_icon(cr, dlg.icon, 32, x + 30, y + 66);
			pr.name_r = (struct rect){ vx, y + 75, 245, 22 };
			cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, vx + 0.5, y + 75.5, 244, 21); cairo_fill_preserve(cr);
			cairo_set_source_rgb(cr, pr.name_focus ? 0.34 : 0.67, pr.name_focus ? 0.55 : 0.68, pr.name_focus ? 0.85 : 0.70); cairo_stroke(cr);
			edit_text(cr, (struct rect){ vx - 2, y + 75, 245, 22 }, pr.name, pr.name_focus, 1);
			#define SEP(yy) do { cairo_set_source_rgb(cr, 0.80, 0.80, 0.82); cairo_rectangle(cr, x + 28, y + (yy), 318, 1); cairo_fill(cr); } while (0)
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
static void dlg_draw(cairo_t *cr) {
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
	if (vdel) ui_set_face(cr); else cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_rectangle(cr, vdel ? x + 8 : x + 6, y + (vdel ? 27 : 28), vdel ? w - 16 : w - 12, vdel ? h - 35 : h - 34); cairo_fill(cr);
	if (!dlg_in_win) ui_text(cr, ui_font, dlg.title, x + 12, y + 6, w - 60, 0, 0, 0, 0, 1, false);
	if (!dlg_in_win) { static cairo_surface_t *cb, *cg; char pp[800]; if (!cb) { snprintf(pp, sizeof pp, "%s/caption/focused_close_normal.png", ui_assets_dir()); cb = cairo_image_surface_create_from_png(pp); snprintf(pp, sizeof pp, "%s/caption/glyph_close_normal.png", ui_assets_dir()); cg = cairo_image_surface_create_from_png(pp); }
	  if (cairo_surface_status(cb) == CAIRO_STATUS_SUCCESS) { double bx = x + w - 49 - 6, by0 = y + 1; cairo_set_source_surface(cr, cb, bx, by0); cairo_paint(cr); if (cairo_surface_status(cg) == CAIRO_STATUS_SUCCESS) { cairo_set_source_surface(cr, cg, bx + floor((49 - 11) / 2.0), by0 + 5); cairo_paint(cr); } } }
	double by = y + h - 46;
	if (!vdel) { ui_set_face(cr); cairo_rectangle(cr, x + 6, by, w - 12, 40); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.87, 0.87, 0.87); cairo_rectangle(cr, x + 6, by, w - 12, 1); cairo_fill(cr); }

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
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, dlg.edit_r.x + 0.5, dlg.edit_r.y + 0.5, ew - 1, 21); cairo_fill_preserve(cr);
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

/* ---------- archives: extracting, opening a file out of one, copying out, the destination and password boxes ---------- */
static void xreq_free(struct xreq *r) { if (!r) return; if (r->mem) g_ptr_array_unref(r->mem); free(r); }
static void xj_release_arc(struct arc *a) { if (xj && xj->a == a) xj->own = true; else arcfs_free(a); }
static void xj_progress(int pct, void *ud) { struct xjob *j = ud; j->pct = pct; wake(); }
static void *xj_main(void *arg) {
	struct xjob *j = arg;
	char **m = j->req.mem ? (char **)j->req.mem->pdata : NULL; int nm = j->req.mem ? (int)j->req.mem->len : 0;
	j->rc = arcfs_extract(j->a, j->req.dest, m, nm, &j->cancelled, xj_progress, j, j->err, sizeof j->err);
	j->finished = true; wake();
	return NULL;
}
static void xj_show_dialog(void) {
	dlg_close(); dlg.kind = D_XPROGRESS; dlg.icon = NULL;
	snprintf(dlg.title, sizeof dlg.title, "Extracting...");
	dlg_buttons(1, 0, "Cancel", NULL, NULL);
	if (xj) xj->shown = true;
}
static bool xreq_needs_password(struct arc *a, struct xreq *r) {
	if (!a->encrypted) return false;
	if (!r->mem) return true;
	for (guint i = 0; i < r->mem->len; i++) {
		const char *m = g_ptr_array_index(r->mem, i); size_t ml = strlen(m);
		for (int k = 0; k < a->n; k++) if (a->e[k].enc && !strncmp(a->e[k].path, m, ml) && (!a->e[k].path[ml] || a->e[k].path[ml] == '/')) return true;
	}
	return false;
}
static void xreq_run(struct xreq *r) {
	if (xj) { xreq_free(r); return; }
	struct arc *a; bool own = false;
	if (arc_cur && !strcmp(arc_file, r->file)) { a = arc_cur; snprintf(a->pass, sizeof a->pass, "%s", arc_pw(r->file)); }
	else {
		int st; a = arcfs_load(r->file, arc_pw(r->file), &st); own = true;
		if (st == ARC_NEED_PASSWORD) { bool retry = pw_file[0] && !strcmp(pw_file, r->file); arcfs_free(a); pw_req = r; ask_password(r->file, retry); return; }
		if (st != ARC_OK) { arc_open_dialog_error(a); arcfs_free(a); xreq_free(r); return; }
	}
	if (xreq_needs_password(a, r) && !arc_pw(r->file)[0]) { if (own) arcfs_free(a); pw_req = r; ask_password(r->file, false); return; }
	xj = calloc(1, sizeof *xj);
	xj->req = *r; free(r); xj->a = a; xj->own = own; xj->started = now_ms();
	pthread_create(&xj->th, NULL, xj_main, xj);
	if (xj->req.action == X_ALL) xj_show_dialog();
}
static void spawn_self(const char *arg) {
	if (fork() == 0) { setsid(); char self[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n > 0) { self[n] = 0; execl(self, self, arg, (char *)NULL); } _exit(127); }
}
static void xj_finish(void) {
	struct xjob *j = xj;
	pthread_join(j->th, NULL);
	if (dlg.kind == D_XPROGRESS) dlg_close();
	if (j->rc == 0) {
		if (j->req.action == X_OPEN) open_default(j->req.open);
		else if (j->req.action == X_COPY && j->req.mem) {
			if (clip) g_ptr_array_free(clip, TRUE);
			clip = g_ptr_array_new_with_free_func(g_free);
			for (guint i = 0; i < j->req.mem->len; i++) g_ptr_array_add(clip, g_build_filename(j->req.dest, g_ptr_array_index(j->req.mem, i), NULL));
			clip_cut = false; clip_set_selection();
		}
		else if (j->req.action == X_ALL && j->req.show) spawn_self(j->req.dest);
	} else if (j->rc != 2) {
		if (!strcmp(j->err, "The password is not correct.")) {
			struct xreq *r = calloc(1, sizeof *r); *r = j->req; j->req.mem = NULL;
			pw_file[0] = 0; pw_req = r; ask_password(r->file, true);
		} else show_error("Wayhorn Explorer", j->err[0] ? j->err : "The files could not be extracted.");
	}
	if (j->own) arcfs_free(j->a);
	if (j->req.mem) g_ptr_array_unref(j->req.mem);
	free(j); xj = NULL;
}
static void xj_tick(void) {
	if (xj) {
		if (xj->finished) xj_finish();
		else if (!xj->shown && dlg.kind == D_NONE && now_ms() - xj->started > 400) xj_show_dialog();      /* a quick one needs no box */
	}
	if (brw_pid) {
		int st; pid_t r = waitpid(brw_pid, &st, WNOHANG);
		if (r == brw_pid) {
			char buf[PATH_MAX + 16] = ""; ssize_t n = brw_fd >= 0 ? read(brw_fd, buf, sizeof buf - 1) : 0; if (n < 0) n = 0; buf[n] = 0;
			if (brw_fd >= 0) close(brw_fd);
			brw_fd = -1; brw_pid = 0;
			char *nl = strchr(buf, '\n'); if (nl) *nl = 0;
			if (dlg.kind == D_EXTRACT && WIFEXITED(st) && WEXITSTATUS(st) == 0 && g_str_has_prefix(buf, "file://")) { char *f = g_filename_from_uri(buf, NULL, NULL); if (f) { snprintf(dlg.edit, sizeof dlg.edit, "%s", f); g_free(f); } }
		}
	}
}
static void browse_start(void) {
	if (brw_pid) return;
	char self[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n <= 0) return; self[n] = 0;
	char *start = g_path_get_dirname(dlg.edit);
	char *argv[] = { self, "--folder", access(start, R_OK) == 0 ? start : (char *)g_get_home_dir(), NULL };
	GPid pid; gint fo = -1; GError *ge = NULL;
	if (g_spawn_async_with_pipes(NULL, argv, NULL, G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid, NULL, &fo, NULL, &ge)) { brw_pid = pid; brw_fd = fo; }
	if (ge) g_error_free(ge);
	g_free(start);
}
static void ask_password(const char *file, bool retry) {
	snprintf(pw_ask_file, sizeof pw_ask_file, "%s", file);
	dlg_close(); dlg.kind = D_PASSWORD; dlg.icon = NULL; dlg.mask = true;
	snprintf(dlg.title, sizeof dlg.title, "Password Needed");
	char *bn = g_path_get_basename(file);
	snprintf(dlg.l1, sizeof dlg.l1, "The file '%s' is password protected.", bn); g_free(bn);
	snprintf(dlg.l2, sizeof dlg.l2, "Type the password:");
	if (retry) snprintf(dlg.l3, sizeof dlg.l3, "The password is not correct. Try again.");
	dlg_buttons(2, 0, "OK", "Cancel", NULL);
}
static void ask_extract(const char *file) {
	if (xj || !arcfs_tool()) { if (!arcfs_tool()) show_error("Wayhorn Explorer", "7-Zip is not installed (the package is called p7zip, 7zip or p7zip-full), so this file cannot be extracted."); return; }
	xreq_free(pw_req); pw_req = calloc(1, sizeof *pw_req);
	snprintf(pw_req->file, sizeof pw_req->file, "%s", file); pw_req->action = X_ALL;
	dlg_close(); dlg.kind = D_EXTRACT; dlg.icon = NULL; dlg.chk = true;
	{ const char *x = strrchr(file, '.'); snprintf(dlg.title, sizeof dlg.title, "%s", x && !strcasecmp(x, ".zip") ? "Extract Compressed (Zipped) Folders" : "Extract Files"); }
	snprintf(dlg.l1, sizeof dlg.l1, "Select a Destination and Extract Files");
	snprintf(dlg.l2, sizeof dlg.l2, "Files will be extracted to this folder:");
	arc_default_dest(file, dlg.edit, sizeof dlg.edit);
	dlg_buttons(2, 0, "Extract", "Cancel", NULL);
}
static void arc_dialog_click(int kind, int b) {
	if (kind == D_XPROGRESS) { if (xj) xj->cancelled = true; return; }
	if (kind == D_PASSWORD && vm_pw_pending()) { vm_pw_answer(b == 0); dlg_close(); return; }   /* an encrypted drive's password (volumes.c) */
	if (kind == D_PASSWORD) {
		if (b == 0) {
			snprintf(pw_text, sizeof pw_text, "%s", dlg.edit); snprintf(pw_file, sizeof pw_file, "%s", pw_ask_file);
			dlg_close();
			if (pw_nav.on) { char nf[PATH_MAX], ns[PATH_MAX]; snprintf(nf, sizeof nf, "%s", pw_nav.file); snprintf(ns, sizeof ns, "%s", pw_nav.sub); bool np = pw_nav.push; pw_nav.on = false; arc_nav(nf, ns, np); }
			else if (pw_req) { struct xreq *r = pw_req; pw_req = NULL; xreq_run(r); }
		} else { dlg_close(); pw_nav.on = false; xreq_free(pw_req); pw_req = NULL; }
		return;
	}
	if (kind == D_EXTRACT) {
		if (b == 0 && pw_req && dlg.edit[0]) {
			struct xreq *r = pw_req; pw_req = NULL;
			snprintf(r->dest, sizeof r->dest, "%s", dlg.edit); r->show = dlg.chk;
			dlg_close(); xreq_run(r);
		} else if (b != 0) { dlg_close(); xreq_free(pw_req); pw_req = NULL; }
	}
}
static bool dlg_extra_click(double px, double py) {
	if (dlg.kind == D_CONFLICT && job && job->items_total > 1 && inr(dlg.chk_r, px, py)) { dlg.chk = !dlg.chk; return true; }
	if (dlg.kind == D_MMDEL && dlg.chk_r.w > 0 && inr(dlg.chk_r, px, py)) { dlg.chk = !dlg.chk; return true; }
	if (dlg.kind == D_MMPROPS) return mm_props_click(px, py);
	if (dlg.kind == D_MMADD) return mm_add_click(px, py);
	if (dlg.kind != D_EXTRACT) return false;
	if (inr(dlg.chk_r, px, py)) { dlg.chk = !dlg.chk; return true; }
	if (inr(dlg.browse_r, px, py)) { browse_start(); return true; }
	return false;
}
/* a file out of the archive, opened with its usual program */
static void arc_open_member(struct entry *e) {
	const char *member = e->path + strlen(arc_file) + 1;
	char cd[PATH_MAX], target[PATH_MAX]; arc_cache_dir(arc_file, cd, sizeof cd);
	snprintf(target, sizeof target, "%s/%s", cd, member);
	struct stat st;
	if (stat(target, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == e->size) { open_default(target); return; }
	struct xreq *r = calloc(1, sizeof *r);
	snprintf(r->file, sizeof r->file, "%s", arc_file); snprintf(r->dest, sizeof r->dest, "%s", cd); snprintf(r->open, sizeof r->open, "%s", target);
	r->action = X_OPEN; r->mem = g_ptr_array_new_with_free_func(g_free); g_ptr_array_add(r->mem, g_strdup(member));
	xreq_run(r);
}
/* Copy in an archive: extract the selection and put the real files on the clipboard, so Paste works anywhere */
static void arc_copy_out(void) {
	char cd[PATH_MAX]; arc_cache_dir(arc_file, cd, sizeof cd);
	struct xreq *r = calloc(1, sizeof *r);
	snprintf(r->file, sizeof r->file, "%s", arc_file); snprintf(r->dest, sizeof r->dest, "%s", cd); r->action = X_COPY;
	r->mem = g_ptr_array_new_with_free_func(g_free);
	for (int i = 0; i < n_ents; i++) if (ents[i].sel) g_ptr_array_add(r->mem, g_strdup(ents[i].path + strlen(arc_file) + 1));
	if (!r->mem->len) { xreq_free(r); return; }
	xreq_run(r);
}
/* dragging out of an archive has to have the files right now */
static bool arc_extract_sync(GPtrArray *out) {
	char cd[PATH_MAX]; arc_cache_dir(arc_file, cd, sizeof cd);
	GPtrArray *mem = g_ptr_array_new_with_free_func(g_free); long long total = 0;
	for (int i = 0; i < n_ents; i++) if (ents[i].sel) { g_ptr_array_add(mem, g_strdup(ents[i].path + strlen(arc_file) + 1)); total += ents[i].dir ? 0 : ents[i].size; }
	bool ok = mem->len && total < 512LL * 1024 * 1024;
	struct xreq tmp; memset(&tmp, 0, sizeof tmp); tmp.mem = mem;
	if (ok && xreq_needs_password(arc_cur, &tmp) && !arc_pw(arc_file)[0]) ok = false;
	if (ok) {
		char err[400]; snprintf(arc_cur->pass, sizeof arc_cur->pass, "%s", arc_pw(arc_file));
		ok = arcfs_extract(arc_cur, cd, (char **)mem->pdata, (int)mem->len, NULL, NULL, NULL, err, sizeof err) == 0;
		if (ok) for (guint i = 0; i < mem->len; i++) g_ptr_array_add(out, g_build_filename(cd, g_ptr_array_index(mem, i), NULL));
	}
	g_ptr_array_unref(mem);
	return ok;
}

/* the window calls this from its loop: show progress, ask about conflicts, finish */
static void job_tick(void) {
	if (!job) return;
	if (job->finished) { job_finish(); return; }
	if (dlg.kind == D_NONE && now_ms() - job->started > 400) {               /* a quick job needs no progress box */
		dlg.kind = D_PROGRESS; dlg.icon = NULL;
		snprintf(dlg.title, sizeof dlg.title, "%s", job->kind == J_MOVE ? "Moving..." : job->kind == J_COPY ? "Copying..." : "Deleting...");
		dlg_buttons(1, 0, "Cancel", NULL, NULL);
	}
	pthread_mutex_lock(&job->m);
	int c = job->conflict;
	pthread_mutex_unlock(&job->m);
	if (c == 1 && dlg.kind != D_CONFLICT) {
		dlg.kind = D_CONFLICT; dlg.icon = NULL;
		snprintf(dlg.title, sizeof dlg.title, "%s", job->kind == J_MOVE ? "Move File" : "Copy File");
		dlg_buttons(3, 3, "Copy and Replace", "Don't copy", "Copy, but keep both files");
		if (job->kind == J_MOVE) { snprintf(dlg.btn[0], 40, "Move and Replace"); snprintf(dlg.btn[1], 40, "Don't move"); snprintf(dlg.btn[2], 40, "Move, but keep both files"); }
		dlg.nbtn = 4; snprintf(dlg.btn[3], 40, "Cancel"); dlg.chk = false;
	}
}

/* ---------- menus: xdg popups, drawn like Vista's ---------- */

enum { M_NONE, M_EMPTY, M_ITEM, M_NEW, M_VIEW, M_SORT, M_ORGANIZE, M_LAYOUT, M_HEADER, M_OPENWITH, M_GROUP, M_DRIVE, M_SENDTO, M_DEVICE, M_DEVCAT, M_DMFILE, M_DMACTION, M_DMVIEW, M_DMHELP, M_CRUMB, M_ADDR, M_GM_ORG, M_GM_LAYOUT, M_GM_VIEW, M_GM_PLAY, M_GM_COMM, M_GM_OPTS, M_GM_TOOLS, M_GM_ADD, M_GM_EXPORT };
struct mitem { char label[80]; int act; bool check, radio, sep_before, enabled, sub, bold; int sub_id; const char *icon; };
struct pop {
	struct wl_surface *surf; struct xdg_surface *xs; struct xdg_popup *xp;
	struct mitem items[32]; int n, w, h, hover, row_of_parent, menu_id;
	bool configured;
};
static struct pop pops[3]; static int n_pops;
static struct wl_surface *ptr_surf;
static uint32_t last_serial;
static GList *open_with_apps;
#include "dtcpl.c"
#include "uacpl.c"
#include "pwcpl.c"
#include "apcpl.c"
#include "burn.c"
#include "volumes.c"
#include "saferemove.c"
#include "dpcpl.c"
#include "prcpl.c"
static int menu_shift;                               /* the right-click came with Shift held: extra commands */

#define ITEM_H 22
static double row_y(const struct pop *p, int i) {
	double y = 3;
	for (int k = 0; k < i; k++) y += ITEM_H + (p->items[k + 1].sep_before ? 8 : 0);      /* the gap of a separator sits above the item that has it */
	return y;
}

static void it(struct pop *p, const char *label, int act, bool en, bool sep) {
	struct mitem *m = &p->items[p->n++];
	memset(m, 0, sizeof *m);
	snprintf(m->label, sizeof m->label, "%s", label); m->act = act; m->enabled = en; m->sep_before = sep;
}
static void it_sub(struct pop *p, const char *label, int sub_id, bool en, bool sep) { it(p, label, A_NONE, en, sep); p->items[p->n - 1].sub = true; p->items[p->n - 1].sub_id = sub_id; }

static void close_pops(int from);
static void open_pop(int id, struct xdg_surface *parent, struct rect anchor, bool to_the_right, int parent_row);
/* ---------- the address bar's arrows ----------
 * As in Vista the arrow BEFORE a crumb opens a menu of what lies below the crumb to its left: the folders inside a folder, the drives
 * under Computer, the Control Panel items, ... and the first arrow lists the top level (Desktop, your folder, Computer, ...). */
struct cmitem { char label[96], arg[PATH_MAX]; int kind; bool en, cur; const char *icon; };           /* kind 0: a folder or place, 1: a command */
static struct cmitem cm_items[32]; static int cm_n;
static int pop_min_w;                                                    /* the next popup is at least this wide */
static void cm_add(const char *label, const char *arg, int kind, bool en) {
	if (cm_n >= 30) return;
	struct cmitem *c = &cm_items[cm_n++]; size_t o = 0;
	for (const char *q = label; *q && o + 3 < sizeof c->label; q++) { if (*q == '&') c->label[o++] = '&'; c->label[o++] = *q; }          /* '&' marks a mnemonic in menu labels */
	c->label[o] = 0; snprintf(c->arg, sizeof c->arg, "%s", arg); c->kind = kind; c->en = en; c->cur = false; c->icon = NULL;
}
static int cmp_cm(const void *a, const void *b) { return strcasecmp(((const struct cmitem *)a)->label, ((const struct cmitem *)b)->label); }
static bool page_window(void) { return dfp_mode || ow_mode || pr_mode || ap_mode || apd_mode || srh_mode || bnp_mode || bnw_mode || games_mode || system_mode || welcome_mode || cp_mode || dt_mode || dtset_mode || tzset_mode || inetset_mode || power_mode || pf_mode || list_mode || dm_mode || cd_mode; }
static void crumb_menu_fill(int ai);
static void crumb_menu_prepare(int ai) {                                 /* the current place is shown in bold, as Vista does */
	crumb_menu_fill(ai);
	for (int k = 0; k < cm_n; k++) cm_items[k].cur = ai < n_crumbs && ((crumbs[ai].path[0] && !strcmp(cm_items[k].arg, crumbs[ai].path)) || (!crumbs[ai].path[0] && !strcasecmp(cm_items[k].label, crumbs[ai].label)));
}
static void crumb_menu_fill(int ai) {
	cm_n = 0;
	if (ai == 0) {                                                       /* the top level, as the Desktop lists it */
		const char *dd = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP);
		if (dd) cm_add("Desktop", dd, 0, true);
		cm_add(user_title(), g_get_home_dir(), 0, true);
		cm_add("Computer", "computer:", 0, true);
		cm_add("Control Panel", "wayhorn-explorer --controlpanel", 1, true);
		{ char tp[PATH_MAX]; snprintf(tp, sizeof tp, "%s/Trash/files", g_get_user_data_dir()); cm_add("Recycle Bin", tp, 0, true); }
		return;
	}
	const char *pl = crumbs[ai - 1].label, *pp = crumbs[ai - 1].path;
	if (!strcmp(pl, "Control Panel") && !pp[0]) { for (int i = 0; i < N_CPAPPS; i++) cm_add(cpapps[i].label, cpapps[i].cmd ? cpapps[i].cmd : "", 1, cpapps[i].cmd != NULL); return; }
	if (!strcmp(pl, "System and Maintenance")) {
		cm_add("Welcome Center", "wayhorn-explorer --welcome", 1, true); cm_add("System", "@system", 1, true); cm_add("Windows Update", "wayhorn-explorer --update", 1, true);
		cm_add("Power Options", "wayhorn-explorer --power", 1, true); cm_add("Device Manager", "wayhorn-explorer --devices", 1, true);
		return;
	}
	if (!strcmp(pp, "computer:")) { for (int i = 0; i < n_drives; i++) if (drives[i].mount[0]) cm_add(drives[i].name[0] ? drives[i].name : drives[i].mount, drives[i].mount, 0, true); return; }
	if (!pp[0] || !strcmp(pp, "printers:") || !strcmp(pp, "recent:")) return;
	DIR *d = opendir(pp); if (!d) return;
	struct dirent *e;
	while ((e = readdir(d)) && cm_n < 30) {
		if (e->d_name[0] == '.' && !show_hidden) continue;
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		char full[PATH_MAX]; snprintf(full, sizeof full, "%s/%s", !strcmp(pp, "/") ? "" : pp, e->d_name);
		struct stat st; if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) cm_add(e->d_name, full, 0, true);
	}
	closedir(d);
	qsort(cm_items, cm_n, sizeof *cm_items, cmp_cm);
}
static void commit_addr(void);
static void crumb_pick(int k) {
	if (k < 0 || k >= cm_n || !cm_items[k].en) return;
	struct cmitem *c = &cm_items[k];
	if (c->kind == 1) { wc_activate(c->arg); return; }
	if (c->kind == 2) { snprintf(addr, sizeof addr, "%s", c->arg); commit_addr(); return; }                 /* something typed before */
	if (c->kind == 3) { int i = atoi(c->arg); if (i >= 0 && i < hn && i != hpos) { hpos = i; nav_to(hist[i], false); } return; }   /* Recent Pages */
	if (!page_window()) { nav_to(c->arg, true); return; }                  /* a folder window goes there; a page opens it in a new window */
	char *q = g_shell_quote(c->arg); char cmd[PATH_MAX * 2]; snprintf(cmd, sizeof cmd, "wayhorn-explorer %s", q); g_free(q); wc_activate(cmd);
}
/* What was typed in the address bar, newest first, as Vista keeps it (25 of them, Delete history empties it) */
#define TYPED_MAX 25
static void typed_path(char *out, size_t n) { snprintf(out, n, "%s/wayhorn/explorer-typed", g_get_user_config_dir()); }
static int typed_load(char t[][PATH_MAX], int max) {
	char p[PATH_MAX]; typed_path(p, sizeof p); FILE *f = fopen(p, "r"); int n = 0; char l[PATH_MAX];
	while (f && n < max && fgets(l, sizeof l, f)) { l[strcspn(l, "\n")] = 0; if (l[0]) snprintf(t[n++], PATH_MAX, "%s", l); }
	if (f) fclose(f);
	return n;
}
static void typed_add(const char *text) {
	static char t[TYPED_MAX][PATH_MAX]; int n = typed_load(t, TYPED_MAX);
	char p[PATH_MAX]; typed_path(p, sizeof p); char *dir = g_path_get_dirname(p); g_mkdir_with_parents(dir, 0755); g_free(dir);
	FILE *f = fopen(p, "w"); if (!f) return;
	fprintf(f, "%s\n", text);
	for (int i = 0, k = 1; i < n && k < TYPED_MAX; i++) if (strcmp(t[i], text)) { fprintf(f, "%s\n", t[i]); k++; }
	fclose(f);
}
static void place_label(const char *path, char *out, size_t n) {         /* how a place is named in Recent Pages */
	char tp[PATH_MAX]; snprintf(tp, sizeof tp, "%s/Trash/files", g_get_user_data_dir());
	if (!strncmp(path, "computer:", 9) || !strcmp(path, "/")) snprintf(out, n, "Computer");
	else if (!strcmp(path, tp)) snprintf(out, n, "Recycle Bin");
	else if (!strcmp(path, g_get_home_dir())) snprintf(out, n, "%s", user_title());
	else if (!strncmp(path, "recent:", 7)) snprintf(out, n, "Recently Changed");
	else if (!strncmp(path, "printers:", 9)) snprintf(out, n, "Printers");
	else { const char *b = strrchr(path, '/'); snprintf(out, n, "%s", b && b[1] ? b + 1 : path); }
}


/* clicks on the arrows (any window with this address bar) and on crumbs that are pages, not folders; true when handled */
static bool top_click(bool down, uint32_t button) {
	if (button != BTN_LEFT) return false;
	if (r_recent.w > 0 && inr(r_recent, px, py) && hn > 1) {           /* Recent Pages: the places of this window, the newest on top */
		if (!down) {
			cm_n = 0;
			for (int i = hn - 1; i >= 0 && cm_n < 30; i--) { char l[96], a[16]; place_label(hist[i], l, sizeof l); snprintf(a, sizeof a, "%d", i); cm_add(l, a, 3, true); cm_items[cm_n - 1].cur = i == hpos; }
			close_pops(0); menu_shift = 0; open_pop(M_CRUMB, G.xsurf, (struct rect){ 8, 4, 62, 22 }, false, -1);
		}
		return true;
	}
	if (r_addr_drop.w > 0 && inr(r_addr_drop, px, py)) {                /* the address bar's own list: what was typed before */
		if (!down) {
			static char t[TYPED_MAX][PATH_MAX]; int n = typed_load(t, TYPED_MAX);
			cm_n = 0; for (int i = 0; i < n; i++) cm_add(t[i], t[i], 2, true);
			if (cm_n) { close_pops(0); menu_shift = 0; pop_min_w = (int)r_addr.w; open_pop(M_CRUMB, G.xsurf, r_addr, false, -1); }
		}
		return true;
	}
	if (r_help.w > 0 && inr(r_help, px, py)) { if (!down) wc_activate("wayhorn-help"); return true; }   /* the blue ? : Help and Support */
	for (int i = 0; i < n_crumbs; i++) if (crumb_arrow[i].w > 0 && inr(crumb_arrow[i], px, py)) {
		if (!down) { crumb_menu_prepare(i); if (cm_n) { close_pops(0); menu_shift = 0; open_pop(M_CRUMB, G.xsurf, crumb_arrow[i], false, -1); } }
		return true;
	}
	for (int i = 0; i < n_crumbs; i++) if (focus != F_ADDR && crumbs[i].r.w > 0 && !crumbs[i].path[0] && inr(crumbs[i].r, px, py)) {
		if (!down && !strcmp(crumbs[i].label, "Control Panel") && !cp_mode) wc_activate("wayhorn-explorer --controlpanel");        /* "Control Panel" leads to the Control Panel */
		return true;
	}
	return false;
}

static void gm_build_menu(struct pop *p, int id);
static void gm_action(int act);
static void mm_build_menu(struct pop *p); static void mm_build_tools(struct pop *p);
static void build_menu(struct pop *p, int id) {
	p->n = 0; p->menu_id = id;
	if (id >= M_GM_ORG) { gm_build_menu(p, id); return; }
	bool has_sel = n_selected() > 0, one = n_selected() == 1;
	struct entry *e = only_selected();
	switch (id) {
	case M_DEVICE: {                                                  /* a device in Device Manager, as Vista lists them */
		bool has_drv = dm_sel_driver()[0] != 0, off = has_drv && drv_blacklisted(dm_sel_driver());
		it(p, "&Update Driver Software...", A_DM_UPDATE, true, false);
		it(p, off ? "&Enable" : "&Disable", A_DM_DISABLE, has_drv, false);
		it(p, "U&ninstall", A_NONE, false, false);
		it(p, "S&can for hardware changes", A_DM_SCAN, true, true);
		it(p, "P&roperties", A_DM_PROPS, true, true); p->items[p->n - 1].bold = true;
		break; }
	case M_CRUMB:
		for (int k = 0; k < cm_n; k++) { it(p, cm_items[k].label, 20000 + k, cm_items[k].en, false); p->items[p->n - 1].bold = cm_items[k].cur; p->items[p->n - 1].icon = cm_items[k].icon; }
		break;
	case M_DMFILE: it(p, "E&xit", A_DM_EXIT, true, false); break;
	case M_DMACTION: {
		bool has_drv = dm_sel_driver()[0] != 0, off = has_drv && drv_blacklisted(dm_sel_driver());
		it(p, "&Update Driver Software...", A_DM_UPDATE, has_drv || dm_sel >= 0, false);
		it(p, off ? "&Enable" : "&Disable", A_DM_DISABLE, has_drv, false);
		it(p, "U&ninstall", A_NONE, false, false);
		it(p, "S&can for hardware changes", A_DM_SCAN, true, true);
		it(p, "P&roperties", A_DM_PROPS, dm_sel >= 0, true);
		it(p, "&Help", A_DM_HELP, true, true);
		break; }
	case M_DMVIEW:
		it(p, "Devices by &type", A_NONE, true, false); p->items[p->n - 1].check = true;
		it(p, "Devices by &connection", A_NONE, false, false);
		it(p, "Resources by t&ype", A_NONE, false, false);
		it(p, "Resources by c&onnection", A_NONE, false, false);
		it(p, "Show &hidden devices", A_NONE, false, true);
		break;
	case M_DMHELP:
		it(p, "&Help Topics", A_DM_HELP, true, false);
		it(p, "&About Device Manager", A_DM_ABOUT, true, true);
		break;
	case M_DEVCAT:
		it(p, "S&can for hardware changes", A_DM_SCAN, true, false);
		it(p, "P&roperties", A_NONE, false, true);
		break;
	case M_DRIVE: {
		bool rem = drive_sel >= 0 && drives[drive_sel].removable, mnt = drive_sel >= 0 && drives[drive_sel].mount[0] == '/';
		it(p, "E&xplore", A_DRV_OPEN, true, false); p->items[0].bold = true;
		it(p, "&Open", A_DRV_OPEN, true, false);
		it(p, "Sh&are...", A_NONE, false, true);
		it(p, "E&ject", A_DRV_EJECT, rem, true);
		it(p, "&Copy", A_DRV_COPY, mnt, true);
		it(p, "Create &Shortcut", A_NONE, false, true);
		it(p, "P&roperties", A_DRV_PROPS, mnt, true);
		break; }
	case M_EMPTY:
		if (arc_cur) it(p, "Extract &All...", A_EXTRACT_ALL, true, false);
		it_sub(p, "Vie&w", M_VIEW, true, false); it_sub(p, "Sor&t By", M_SORT, true, false);
		it_sub(p, "&Group By", M_GROUP, true, false);
		it(p, "Stac&k By", A_NONE, false, false); p->items[p->n - 1].sub = true;
		it(p, "R&efresh", A_REFRESH, true, false);
		it(p, "Customi&ze This Folder...", A_NONE, false, true);
		it(p, "&Paste", A_PASTE, clip_available() && !job, true); it(p, "Paste &Shortcut", A_NONE, false, false);
		if (menu_shift) it(p, "Open Command &Window Here", A_TERMINAL, true, true);
		if (computer) { it(p, "Add a network &location", A_NONE, false, true); it(p, "P&roperties", A_SYSPROPS, true, true); }
		else { it_sub(p, "Ne&w", M_NEW, true, true); it(p, "P&roperties", A_PROPS, true, true); }
		break;
	case M_ITEM: {
		if (printers && one && e) {                                    /* a printer's menu, as on the VM */
			struct prninfo *pi = prn_sel();
			it(p, "&Open", A_PRN_QUEUE, true, false); p->items[p->n - 1].bold = true;
			if (pi && !pi->dflt) it(p, "Set as De&fault Printer", A_PRN_DEFAULT, true, true);
			it(p, "Printing Pr&eferences...", A_PRN_PREFS, true, !(pi && !pi->dflt));
			it(p, pi && pi->paused ? "Resume Printing" : "Pa&use Printing", A_PRN_PAUSE, true, true);
			it(p, "S&haring...", A_PRN_SHARE, true, true);
			it(p, "&Refresh", A_PRN_REFRESH, true, true);
			it(p, "Create &Shortcut", A_NONE, false, true);
			it(p, "&Delete", A_PRN_DELETE, true, false);
			it(p, "Rena&me", A_NONE, false, false);
			it(p, "P&roperties", A_PRN_PROPS, true, true);
			break;
		}
		bool img = one && e && !e->dir && !strcmp(e->icon, "image"), dir1 = one && e && e->dir;
		if (img) {
			it(p, "&Preview", A_PREVIEW, true, false); p->items[p->n - 1].bold = true;
			it(p, "&Edit", A_EDIT, true, false); it(p, "&Print", A_PRINT, true, false);
			it(p, "Rotate Cloc&kwise", A_ROT_CW, true, true); it(p, "Rotate Counterclock&wise", A_ROT_CCW, true, false);
			it(p, "Set as Desktop &Background", A_SETWALL, true, true);
		} else if (dir1) {
			it(p, "E&xplore", A_OPEN, true, false); p->items[p->n - 1].bold = true;
			it(p, "&Open", A_OPEN, true, false);
			it(p, "Sh&are...", A_NONE, false, true);
		} else { it(p, "&Open", A_OPEN, true, false); p->items[p->n - 1].bold = true; }
		if ((e && one && !e->dir && arcfs_is_archive(e->name)) || arc_cur) it(p, "Extract &All...", A_EXTRACT_ALL, true, false);
		if (one && e && !e->dir) { it_sub(p, "Open Wit&h", M_OPENWITH, true, img ? false : false); }
		if (menu_shift) it(p, "Open Command &Window Here", A_TERMINAL, dir1, false);
		it(p, "Restore previous &versions", A_NONE, false, false);
		it_sub(p, "Se&nd To", M_SENDTO, has_sel, true);
		it(p, "Cu&t", A_CUT, has_sel, true); it(p, "&Copy", A_COPY, has_sel, false);
		it(p, "Create &Shortcut", A_SHORTCUT, one, true);
		it(p, "&Delete", A_DELETE, has_sel, false); it(p, "Rena&me", A_RENAME, one, false);
		it(p, "P&roperties", A_PROPS, true, true);
		break; }
	case M_SENDTO: {
		int k = 0;
		char *zip = g_find_program_in_path("zip");
		if (zip) { it(p, "&Compressed (zipped) folder", A_SEND0 + k, true, false); k++; g_free(zip); }
		it(p, "&Desktop (create shortcut)", A_SEND0 + k, true, false); k++;
		it(p, "D&ocuments", A_SEND0 + k, true, false); k++;
		it(p, "&Mail recipient", A_SEND0 + k, true, false); k++;
		scan_drives();
		for (int i = 0; i < n_drives && k < 8; i++) if (drives[i].removable && drives[i].mount[0] == '/') { char lb[160]; snprintf(lb, sizeof lb, "%s", drives[i].name); it(p, lb, A_SEND0 + k, true, k == 3 ? false : false); k++; }
		break; }
	case M_NEW:
		for (int k = 0; k < N_NEWITEMS; k++) {
			static char ic[N_NEWITEMS][32];
			it(p, new_items[k].label, 21000 + k, true, new_items[k].sep_before);
			snprintf(ic[k], sizeof ic[k], "%.*s", (int)strlen(new_items[k].icon) - 4, new_items[k].icon);       /* "new_text.png" -> "new_text" (explorer/new_text_16.png) */
			p->items[p->n - 1].icon = ic[k];
		}
		(void)one;
		break;
	case M_VIEW: {
		static const char *lab[7] = { "E&xtra Large Icons", "&Large Icons", "&Medium Icons", "S&mall Icons", "&List", "&Details", "&Tiles" };
		static const char *ico[7] = { "viewi_xl", "viewi_large", "viewi_medium", "viewi_small", "viewi_list", "viewi_details", "viewi_tiles" };
		for (int k = 0; k < 7; k++) { it(p, lab[k], A_VIEW0 + k, true, false); p->items[k].icon = ico[k]; }
		break; }
	case M_GROUP: if (computer) {
		static const char *cl[4] = { "(&None)", "&Type", "&Total Size", "&Free Space" };
		for (int k = 0; k < 4; k++) { it(p, cl[k], A_CGROUP0 + k, true, k == 1); p->items[k].radio = cgroup_mode == k; }
		break; } else {
		static const char *lab[5] = { "(&None)", "&Name", "Date &modified", "&Type", "&Size" };
		for (int k = 0; k < 5; k++) { it(p, lab[k], A_GROUP0 + k, true, k == 1 ? true : false); p->items[k].radio = group_by == k; }
		break; }
	case M_SORT: if (computer) {
		static const char *cl[4] = { "&Name", "&Type", "Total &Size", "&Free Space" };
		for (int k = 0; k < 4; k++) { it(p, cl[k], A_CSORT0 + k, true, false); p->items[k].radio = cc_sort == k; }
		break; } else
		it(p, "&Name", A_SORT_NAME, true, false); p->items[0].radio = sort_col == 0;
		it(p, "Date &modified", A_SORT_DATE, true, false); p->items[1].radio = sort_col == 1;
		it(p, "&Type", A_SORT_TYPE, true, false); p->items[2].radio = sort_col == 2;
		it(p, "&Size", A_SORT_SIZE, true, false); p->items[3].radio = sort_col == 3;
		it(p, "&Ascending", A_ASC, true, true); p->items[4].radio = sort_asc;
		it(p, "D&escending", A_DESC, true, false); p->items[5].radio = !sort_asc;
		break;
	case M_ORGANIZE:
		it(p, "Cu&t", A_CUT, has_sel, false); it(p, "&Copy", A_COPY, has_sel, false); it(p, "&Paste", A_PASTE, clip_available() && !job, false);
		it(p, n_undo ? undo_label[undos[n_undo - 1].kind] : "&Undo", A_UNDO, n_undo > 0, true); it(p, "&Redo", A_NONE, false, false);
		it(p, "Select &All", A_SELALL, true, true);
		it_sub(p, "La&yout", M_LAYOUT, true, true);
		it(p, "Fo&lder and Search Options", A_HIDDEN, true, false); p->items[p->n - 1].check = show_hidden;
		it(p, "D&elete", A_DELETE, has_sel, true); it(p, "Rena&me", A_RENAME, one, false);
		it(p, "P&roperties", A_PROPS, true, true);
		it(p, "&Close", A_CLOSE, true, false);
		break;
	case M_LAYOUT:
		it(p, "&Details Pane", A_DETPANE, true, false); p->items[0].check = det_pane;
		it(p, "&Navigation Pane", A_NAVPANE, true, false); p->items[1].check = nav_pane;
		it(p, "&Preview Pane", A_PREVPANE, true, false); p->items[2].check = prev_pane;
		break;
	case M_ADDR:                                                       /* Vista's menu on the address bar */
		it(p, "&Copy address", A_ADDR_COPY, cwd[0] == '/', false);
		it(p, "Copy address as &text", A_ADDR_TEXT, true, false);
		it(p, "&Edit address", A_ADDR_EDIT, true, false);
		{ char tp[PATH_MAX]; typed_path(tp, sizeof tp); it(p, "&Delete history", A_ADDR_DELHIST, access(tp, F_OK) == 0, true); }
		break;
	case M_HEADER:
		for (int c = 0; c < NCOLS; c++) { it(p, CNAME(c), A_COL0 + c, c != 0, false); p->items[p->n - 1].check = col_show[c]; }
		it(p, "Size Column to &Fit", A_FITCOL, true, true); it(p, "Size &All Columns to Fit", A_FITALL, true, false);
		break;
	case M_OPENWITH: {
		struct entry *oe = only_selected();
		char *ct = oe ? g_content_type_guess(oe->name, NULL, 0, NULL) : NULL;
		if (open_with_apps) g_list_free_full(open_with_apps, g_object_unref);
		open_with_apps = ct ? g_app_info_get_all_for_type(ct) : NULL;
		int k = 0;
		for (GList *l = open_with_apps; l && k < 12; l = l->next, k++) { it(p, g_app_info_get_display_name(l->data), A_OPENWITH0 + k, true, false); }
		if (!k) it(p, "(No programs)", A_NONE, false, false);
		it(p, "Choose Default Program...", A_OPENWITH_CHOOSE, oe != NULL, true);   /* the Open With dialog */
		g_free(ct);
		break; }
	}
}

static const double view_row_c[7] = { 17, 59, 90, 132, 164, 199, 231 };
static void paint_view_menu(cairo_t *cr, struct pop *p) {
	int w = p->w, h = p->h;
	cairo_set_source_rgb(cr, 150 / 255.0, 150 / 255.0, 150 / 255.0); cairo_paint(cr);
	ui_set_face(cr); cairo_rectangle(cr, 1, 1, w - 2, h - 2); cairo_fill(cr);
	/* the slider track and its thumb at the current view */
	cairo_rectangle(cr, 21.5, 13.5, 4, h - 42); cairo_set_source_rgb(cr, 0.94, 0.95, 0.96); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.55, 0.58, 0.63); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	double ty = view_row_c[view_mode];
	rrect(cr, 13.5, ty - 5.5, 20, 10, 4.5); cairo_pattern_t *tg = cairo_pattern_create_linear(0, ty - 5, 0, ty + 6);
	cairo_pattern_add_color_stop_rgb(tg, 0, 0.55, 0.78, 0.95); cairo_pattern_add_color_stop_rgb(tg, 1, 0.20, 0.50, 0.85);
	cairo_set_source(cr, tg); cairo_fill_preserve(cr); cairo_pattern_destroy(tg); cairo_set_source_rgb(cr, 0.25, 0.42, 0.65); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 0.35, 0.35, 0.40); cairo_set_line_width(cr, 1); cairo_set_dash(cr, (double[]){ 1, 1 }, 2, 0);       /* the dotted focus box */
	cairo_rectangle(cr, 3.5, 3.5, 32, h - 8); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0);
	cairo_set_source_rgb(cr, 0.86, 0.87, 0.89);                                                  /* the light rules between the lower rows */
	for (int i = 4; i < 7; i++) { double ly = floor((view_row_c[i - 1] + view_row_c[i]) / 2) + 0.5; cairo_rectangle(cr, 40, ly, w - 46, 1); cairo_fill(cr); }
	for (int i = 0; i < 7; i++) {
		double cy = view_row_c[i], half = i == 0 ? 20 : 15;
		if (i == p->hover) {
			ui_glass_hover(cr, 40, cy - half, w - 44, 2 * half, 3, 0);
		}
		draw_icon(cr, p->items[i].icon, 16, 49, cy - 8);
		ui_text_mn(cr, view_mode == i ? ui_font_bold : ui_font, p->items[i].label, 70, cy - 8, w - 76, 0, 0, 0, 0, 1, false);
	}
}
static void paint_pop(struct pop *p) {
	if (!p->configured) return;
	int w = p->w, h = p->h, stride = w * 4;
	size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-explorer-menu", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	struct buf *buf = calloc(1, sizeof *buf);
	buf->data = data; buf->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, buf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	if (p->menu_id == M_VIEW) { paint_view_menu(cr, p); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs); wl_surface_attach(p->surf, wb, 0, 0); wl_surface_damage_buffer(p->surf, 0, 0, w, h); wl_surface_commit(p->surf); return; }
	bool xc = ui_classic();
	if (xc) ui_classic_edge(cr, 0, 0, w, h, 0, true);                  /* classic (the VM): raised face, no gutter */
	else {
	cairo_set_source_rgb(cr, 150 / 255.0, 150 / 255.0, 150 / 255.0); cairo_paint(cr);                  /* the thin grey border */
	ui_set_face(cr); cairo_rectangle(cr, 1, 1, w - 2, h - 2); cairo_fill(cr);
	cairo_set_source_rgb(cr, 227 / 255.0, 227 / 255.0, 227 / 255.0); cairo_rectangle(cr, 28, 1, 1, h - 2); cairo_fill(cr);   /* the gutter divider */
	}
	for (int i = 0; i < p->n; i++) {
		struct mitem *m = &p->items[i];
		double y = row_y(p, i);
		bool hl = i == p->hover && m->enabled;
		if (m->sep_before && xc) { cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, 4, y - 5, w - 8, 1); cairo_fill(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 4, y - 4, w - 8, 1); cairo_fill(cr); }
		else if (m->sep_before) { cairo_set_source_rgb(cr, 220 / 255.0, 220 / 255.0, 220 / 255.0); cairo_rectangle(cr, 30, y - 5, w - 34, 1); cairo_fill(cr); }
		if (hl && xc) { ui_set_highlight(cr); cairo_rectangle(cr, 3, y, w - 6, ITEM_H); cairo_fill(cr); }
		else if (hl) {
			ui_glass_hover(cr, 3, y, w - 6, ITEM_H, 3, 0);
		}
		if ((m->check || m->radio) && xc) {
			double v = hl ? 1 : 0; cairo_set_source_rgb(cr, v, v, v);
			if (m->radio) { cairo_new_path(cr); cairo_arc(cr, 10, y + 11, 3, 0, 2 * M_PI); cairo_fill(cr); }
			else { cairo_set_line_width(cr, 2); cairo_move_to(cr, 5, y + 11); cairo_line_to(cr, 8, y + 14); cairo_line_to(cr, 14, y + 7); cairo_stroke(cr); }
		} else if (m->check || m->radio) {
			rrect(cr, 3.5, y + 1.5, 21, 19, 3);
			cairo_set_source_rgb(cr, 230 / 255.0, 238 / 255.0, 251 / 255.0); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 199 / 255.0, 214 / 255.0, 238 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			cairo_set_source_rgb(cr, 26 / 255.0, 35 / 255.0, 122 / 255.0);
			if (m->radio) { cairo_new_path(cr); cairo_arc(cr, 14, y + 11, 3.2, 0, 2 * M_PI); cairo_fill(cr); }
			else { cairo_set_line_width(cr, 2); cairo_move_to(cr, 8.5, y + 11); cairo_line_to(cr, 12, y + 15); cairo_line_to(cr, 19, y + 6); cairo_stroke(cr); }
		} else if (m->icon) draw_icon(cr, m->icon, 16, xc ? 2 : 6, y + 3);
		double tc = m->enabled ? 0.0 : 0.54, tx = 36;
		if (xc) {                                                        /* classic: labels 20 px in, white on the selection, disabled embossed */
			tx = 20; tc = hl ? 1 : m->enabled ? 0 : 0.5;
			if (!m->enabled) ui_text_mn(cr, m->bold ? ui_font_bold : ui_font, m->label, tx + 1, y + 4, w - 34, 0, 1, 1, 1, 1, false);
		}
		ui_text_mn(cr, m->bold ? ui_font_bold : ui_font, m->label, tx, y + 3, w - 50, 0, tc, tc, tc, 1, false);
		if (m->sub) {
			if (xc) cairo_set_source_rgb(cr, tc, tc, tc); else
			cairo_set_source_rgb(cr, m->enabled ? 0.12 : 0.6, m->enabled ? 0.12 : 0.6, m->enabled ? 0.12 : 0.6); cairo_new_path(cr);
			cairo_move_to(cr, w - 14, y + 7); cairo_line_to(cr, w - 9, y + 11); cairo_line_to(cr, w - 14, y + 15); cairo_close_path(cr); cairo_fill(cr);
		}
	}
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(p->surf, wb, 0, 0);
	wl_surface_damage_buffer(p->surf, 0, 0, w, h);
	wl_surface_commit(p->surf);
}

static void close_pops(int keep) {
	while (n_pops > keep) {
		struct pop *p = &pops[--n_pops];
		xdg_popup_destroy(p->xp); xdg_surface_destroy(p->xs); wl_surface_destroy(p->surf);
		memset(p, 0, sizeof *p);
	}
	if (ptr_surf) { bool known = ptr_surf == G.surface; for (int i = 0; i < n_pops; i++) if (pops[i].surf == ptr_surf) known = true; if (!known) ptr_surf = NULL; }
}

static void popup_configure(void *d, struct xdg_popup *x, int32_t a, int32_t b, int32_t c, int32_t e) { (void)d; (void)x; (void)a; (void)b; (void)c; (void)e; }
static void popup_done(void *d, struct xdg_popup *x) { (void)d; (void)x; close_pops(0); redraw(); }
static const struct xdg_popup_listener popup_listener = { .configure = popup_configure, .popup_done = popup_done };
static void pxs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
	struct pop *p = d;
	xdg_surface_ack_configure(xs, serial);
	p->configured = true;
	paint_pop(p);
}
static const struct xdg_surface_listener pxs_listener = { pxs_configure };

/* open menu `id` as a popup of `parent`, next to the rectangle `anchor` (in the parent's coordinates) */

static void open_pop(int id, struct xdg_surface *parent, struct rect anchor, bool to_the_right, int parent_row) {
	struct pop *p = &pops[n_pops];
	memset(p, 0, sizeof *p);
	build_menu(p, id);
	if (arc_cur && (id == M_ITEM || id == M_EMPTY || id == M_ORGANIZE))
		for (int i = 0; i < p->n; i++) {
			struct mitem *m = &p->items[i];
			switch (m->act) { case A_CUT: case A_PASTE: case A_UNDO: case A_DELETE: case A_RENAME: case A_EDIT: case A_PRINT: case A_ROT_CW: case A_ROT_CCW: case A_SETWALL: case A_SHORTCUT: case A_PROPS: case A_TERMINAL: m->enabled = false; break; default: break; }
			if (m->sub && (m->sub_id == M_SENDTO || m->sub_id == M_OPENWITH || m->sub_id == M_NEW)) m->enabled = false;
		}
	if (!p->n) return;
	int mw = 130;
	for (int i = 0; i < p->n; i++) { char pl[96]; int t = ui_text_width(p->items[i].bold ? ui_font_bold : ui_font, ui_strip_mn(p->items[i].label, pl, sizeof pl)); if (t + 66 > mw) mw = t + 66; }
	if (pop_min_w > mw) mw = pop_min_w;                                  /* the address bar's list is as wide as the bar */
	pop_min_w = 0;
	p->w = mw;
	p->h = (int)(row_y(p, p->n - 1) + ITEM_H + 3);
	if (id == M_VIEW) { p->w = 180; p->h = 258; }
	p->hover = -1; p->row_of_parent = parent_row;
	p->surf = wl_compositor_create_surface(G.compositor);
	p->xs = xdg_wm_base_get_xdg_surface(G.wm, p->surf);
	xdg_surface_add_listener(p->xs, &pxs_listener, p);
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(G.wm);
	xdg_positioner_set_size(pos, p->w, p->h);
	xdg_positioner_set_anchor_rect(pos, (int)anchor.x, (int)anchor.y, (int)anchor.w, (int)anchor.h);
	xdg_positioner_set_anchor(pos, to_the_right ? XDG_POSITIONER_ANCHOR_TOP_RIGHT : XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X);
	p->xp = xdg_surface_get_popup(p->xs, parent, pos);
	xdg_positioner_destroy(pos);
	xdg_popup_add_listener(p->xp, &popup_listener, NULL);
	xdg_popup_grab(p->xp, G.seat, last_serial);
	wl_surface_commit(p->surf);
	n_pops++;
}

static void open_menu_at(int id, double x, double y) {
	close_pops(0);
	menu_shift = xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
	open_pop(id, G.xsurf, (struct rect){ x, y, 1, 1 }, false, -1);
}

static void run_app_info(GAppInfo *ai, const char *path) {
	GFile *f = g_file_new_for_path(path);
	GList *l = g_list_append(NULL, f);
	g_app_info_launch(ai, l, NULL, NULL);
	g_list_free(l); g_object_unref(f);
}

/* rotate a picture in place (what Rotate Clockwise / Counterclockwise do) */
static void rotate_image(const char *path, bool cw) {
	GError *err = NULL;
	GdkPixbuf *pb = gdk_pixbuf_new_from_file(path, &err);
	if (!pb) { show_error("Rotate", "This picture could not be rotated."); g_clear_error(&err); return; }
	GdkPixbuf *rot = gdk_pixbuf_rotate_simple(pb, cw ? GDK_PIXBUF_ROTATE_CLOCKWISE : GDK_PIXBUF_ROTATE_COUNTERCLOCKWISE);
	const char *dot = strrchr(path, '.'); const char *type = dot && (!strcasecmp(dot, ".png")) ? "png" : dot && (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg")) ? "jpeg" : dot && !strcasecmp(dot, ".bmp") ? "bmp" : dot && !strcasecmp(dot, ".tif") ? "tiff" : NULL;
	if (rot && type) { if (!strcmp(type, "jpeg")) gdk_pixbuf_save(rot, path, "jpeg", NULL, "quality", "95", NULL); else gdk_pixbuf_save(rot, path, type, NULL, NULL); }
	else show_error("Rotate", "This kind of picture cannot be rotated.");
	if (rot) g_object_unref(rot);
	g_object_unref(pb);
	load_dir(true);
}
/* Send To: the zipped folder, the Desktop, Documents and the removable drives */
static void send_to(int k) {
	GPtrArray *src = g_ptr_array_new_with_free_func(g_free); selected_paths(src);
	if (!src->len) { g_ptr_array_unref(src); return; }
	char *zip = g_find_program_in_path("zip"); int idx = 0;
	if (zip) { g_free(zip); if (k == idx) {
		char *first = g_path_get_basename(g_ptr_array_index(src, 0)); char out[PATH_MAX]; snprintf(out, sizeof out, "%s/%s.zip", cwd, src->len == 1 ? first : "Archive"); g_free(first);
		GString *cmd = g_string_new(NULL); g_string_printf(cmd, "cd '%s' && zip -qr '%s'", cwd, out);
		for (guint i = 0; i < src->len; i++) { char *b = g_path_get_basename(g_ptr_array_index(src, i)); g_string_append_printf(cmd, " '%s'", b); g_free(b); }
		if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd->str, (char *)NULL); _exit(127); }
		g_string_free(cmd, TRUE); g_ptr_array_unref(src); return; } idx++; }
	if (k == idx) {                                                      /* Desktop (create shortcut): a link on the desktop */
		const char *dd = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP); if (dd) for (guint i = 0; i < src->len; i++) { char *b = g_path_get_basename(g_ptr_array_index(src, i)); char *l = unique_name(dd, b, " - Shortcut"); if (symlink(g_ptr_array_index(src, i), l) != 0) { } g_free(b); g_free(l); }
		g_ptr_array_unref(src); return; }
	idx++;
	if (k == idx) { const char *d = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS); if (d) { undo_group++; job_start(J_COPY, src, d); return; } g_ptr_array_unref(src); return; }
	idx++;
	if (k == idx) {                                                      /* Mail recipient: a new message with the files attached */
		char *x = g_find_program_in_path("xdg-email");
		if (x) { g_free(x); GPtrArray *a = g_ptr_array_new(); g_ptr_array_add(a, "xdg-email"); for (guint i = 0; i < src->len; i++) { g_ptr_array_add(a, "--attach"); g_ptr_array_add(a, g_ptr_array_index(src, i)); } g_ptr_array_add(a, NULL);
			if (fork() == 0) { setsid(); execvp("xdg-email", (char *const *)a->pdata); _exit(127); } g_ptr_array_free(a, TRUE); }
		g_ptr_array_unref(src); return; }
	idx++;
	for (int i = 0; i < n_drives; i++) if (drives[i].removable && drives[i].mount[0] == '/') { if (k == idx) { undo_group++; job_start(J_COPY, src, drives[i].mount); return; } idx++; }
	g_ptr_array_unref(src);
}

static void do_action(int act) {
	struct entry *e = only_selected();
	if (arc_cur) {                                                      /* an archive is read-only: only looking, opening, copying out and extracting */
		if (act >= A_OPENWITH0) return;
		switch (act) {
		case A_CUT: act = A_COPY; break;
		case A_PREVIEW: act = A_OPEN; break;
		case A_PASTE: case A_DELETE: case A_RENAME: case A_NEWFOLDER: case A_NEWSHORT: case A_NEWTXT: case A_NEWRTF: arc_readonly(); return;
		case A_UNDO: case A_EDIT: case A_PRINT: case A_EMAIL: case A_ROT_CW: case A_ROT_CCW: case A_SETWALL: case A_SHORTCUT: case A_SLIDE: case A_PROPS: return;
		default: if ((act >= A_SEND0 && act <= A_SEND7) || (act >= 21000 && act < 21000 + N_NEWITEMS)) return;
		}
	}
	if (act >= 20000 && act < 20032) { crumb_pick(act - 20000); return; }
	if (act >= 21000 && act < 21000 + N_NEWITEMS) { new_item_idx(act - 21000); return; }
	if (act >= A_GM_PLAY && act <= A_MM_DELETE) { gm_action(act); return; }
	if (act >= A_OPENWITH0 && e) { GAppInfo *ai = g_list_nth_data(open_with_apps, act - A_OPENWITH0); if (ai) run_app_info(ai, e->path); return; }
	switch (act) {
	case A_OPEN: for (int i = 0; i < n_ents; i++) if (ents[i].sel) { open_entry(&ents[i]); if (ents[i].dir) break; } break;
	case A_CUT: do_copy_cut(true); break;
	case A_COPY: do_copy_cut(false); break;
	case A_PASTE: do_paste(); break;
	case A_UNDO: do_undo(); break;
	case A_SELALL: for (int i = 0; i < n_vis; i++) ents[vis[i]].sel = true; break;
	case A_DELETE: ask_delete(false); break;
	case A_RENAME: rename_begin(); break;
	case A_PROPS: show_props(); break;
	case A_REFRESH: load_dir(true); break;
	case A_EXTRACT_ALL: { const char *f = arc_cur ? arc_file : (e && !e->dir && arcfs_is_archive(e->name) ? e->path : NULL); if (f) ask_extract(f); break; }
	case A_NEWFOLDER: new_item(0); break;
	case A_NEWSHORT: new_item(1); break;
	case A_NEWTXT: new_item(2); break;
	case A_NEWRTF: new_item(3); break;
	case A_SHORTCUT: create_shortcut(); break;
	case A_VIEW0: case A_VIEW1: case A_VIEW2: case A_VIEW3: case A_VIEW4: case A_VIEW5: case A_VIEW6: set_view(act - A_VIEW0); break;
	case A_GROUP0: case A_GROUP1: case A_GROUP2: case A_GROUP3: case A_GROUP4: group_by = act - A_GROUP0; scroll_y = 0; sort_entries(); break;
	case A_SORT_NAME: sort_col = 0; sort_entries(); break;
	case A_SORT_DATE: sort_col = 1; sort_entries(); break;
	case A_SORT_TYPE: sort_col = 2; sort_entries(); break;
	case A_SORT_SIZE: sort_col = 3; sort_entries(); break;
	case A_ASC: sort_asc = 1; sort_entries(); break;
	case A_DESC: sort_asc = 0; sort_entries(); break;
	case A_HIDDEN: show_hidden = !show_hidden; load_dir(true); break;
	case A_NAVPANE: nav_pane = !nav_pane; break;
	case A_DETPANE: det_pane = !det_pane; break;
	case A_SLIDE: slide_start(); break;
	case A_EMPTYBIN: if (n_ents) { for (int i = 0; i < n_ents; i++) ents[i].sel = true; ask_delete(true); } break;
	case A_RESTORE: trash_restore(n_selected() == 0); break;
	case A_RESTORE_ALL: trash_restore(true); break;
	case A_ADDPRINTER: wc_activate("command -v system-config-printer >/dev/null && exec system-config-printer --setup-printer=\"\" 2>/dev/null || command -v system-config-printer >/dev/null && exec system-config-printer; xdg-open http://localhost:631/admin/?op=add-printer"); break;
	case A_PRN_QUEUE: case A_PRN_DEFAULT: case A_PRN_PREFS: case A_PRN_PAUSE: case A_PRN_DELETE: case A_PRN_PROPS: case A_PRN_SHARE: case A_PRN_REFRESH: prn_cmd(act); break;
	case A_CGROUP0: case A_CGROUP1: case A_CGROUP2: case A_CGROUP3: cgroup_mode = act - A_CGROUP0; sort_drives(); break;
	case A_CSORT0: case A_CSORT1: case A_CSORT2: case A_CSORT3: cc_sort = act - A_CSORT0; cc_asc = true; sort_drives(); break;
	case A_PREVIEW: if (e) open_entry(e); break;
	case A_EDIT: if (e) { static const char *const ed[] = { "gimp", "pinta", "krita", "kolourpaint", NULL }; char cmd[PATH_MAX + 32]; for (int i = 0; ed[i]; i++) { char *x = g_find_program_in_path(ed[i]); if (x) { g_free(x); snprintf(cmd, sizeof cmd, "%s '%s'", ed[i], e->path); if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); } break; } } } break;
	case A_PRINT: if (e) { char *x = g_find_program_in_path("lp"); if (x) { g_free(x); if (fork() == 0) { setsid(); execlp("lp", "lp", e->path, (char *)NULL); _exit(127); } } else show_error("Print", "No printing system was found (lp)."); } break;
	case A_EMAIL: if (e) { char *x = g_find_program_in_path("xdg-email"); if (x) { g_free(x); if (fork() == 0) { setsid(); execlp("xdg-email", "xdg-email", "--attach", e->path, (char *)NULL); _exit(127); } } } break;
	case A_ROT_CW: case A_ROT_CCW: if (e) rotate_image(e->path, act == A_ROT_CW); break;
	case A_SETWALL: if (e) { char cfg[PATH_MAX]; snprintf(cfg, sizeof cfg, "%s/.config/wayhorn/wallpaper", g_get_home_dir()); FILE *f = fopen(cfg, "w"); if (f) { fprintf(f, "path=%s\nmode=fill\n", e->path); fclose(f); } } break;
	case A_SEND0: case A_SEND1: case A_SEND2: case A_SEND3: case A_SEND4: case A_SEND5: case A_SEND6: case A_SEND7: send_to(act - A_SEND0); break;
	case A_DRV_OPEN: computer_open(drive_sel); break;
	case A_BURN:
		if (bn_view_dev()) { if (!bn_child) bn_spawn_self("--burn", bn_view_dev(), 2); }   /* the Burn to Disc wizard */
		else if (drive_sel >= 0) nav_to(drives[drive_sel].mount, true);
		break;
	case A_BURN_SEL: bn_burn_selection(); break;
	case A_ADDR_COPY: if (cwd[0] == '/') { if (clip) g_ptr_array_free(clip, TRUE); clip = g_ptr_array_new_with_free_func(g_free); g_ptr_array_add(clip, g_strdup(cwd)); clip_cut = false; clip_set_selection(); } break;   /* pasted in a folder: the folder is copied */
	case A_ADDR_TEXT: { const char *t = computer ? "Computer" : printers ? "Printers" : cwd; tf_text_to_clipboard(t, strlen(t)); break; }
	case A_ADDR_DELHIST: { char tp[PATH_MAX]; typed_path(tp, sizeof tp); unlink(tp); break; }
	case A_ADDR_EDIT: focus = F_ADDR; addr_sel = true; snprintf(addr, sizeof addr, "%s", cwd); break;
	case A_OPENWITH_CHOOSE: { struct entry *oe = only_selected(); if (oe) { char *av[] = { "wayhorn-explorer", "--openwith", oe->path, NULL }; g_spawn_async(NULL, av, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL); } break; }
	case A_BURN_DEL: if (bn_view_dev()) { dlg_close(); dlg.kind = D_BURNDEL; dlg.icon = "recycle"; snprintf(dlg.title, sizeof dlg.title, "Confirm Delete"); snprintf(dlg.l1, sizeof dlg.l1, "Are you sure you want to delete temporary files that have not been\nburned to disc?"); dlg_buttons(2, 0, "&Yes", "&No", NULL); } break;
	case A_DRV_AUTOPLAY: if (drive_sel >= 0) { char a[48]; snprintf(a, sizeof a, "%s", drives[drive_sel].dev); char *av[] = { "wayhorn-explorer", "--autoplay-insert", a, NULL }; g_spawn_async(NULL, av, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL); } break;
	case A_DRV_EJECT: if (drive_sel >= 0 && (drives[drive_sel].gd || drives[drive_sel].gv) && vm_eject(&drives[drive_sel])) break;   /* sticks, cards, external disks: through GIO */
		if (drive_sel >= 0 && strncmp(drives[drive_sel].mount, "/", 1)) { char *av[] = { "eject", drives[drive_sel].dev, NULL }; g_spawn_async(NULL, av, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL); reload_pending = true; break; }
		if (drive_sel >= 0) { char cmd[PATH_MAX + 32]; snprintf(cmd, sizeof cmd, "gio mount -e '%s' || umount '%s'", drives[drive_sel].mount, drives[drive_sel].mount); if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); } } break;
	case A_DRV_COPY: if (drive_sel >= 0 && drives[drive_sel].mount[0] == '/') { if (clip) g_ptr_array_free(clip, TRUE); clip = g_ptr_array_new_with_free_func(g_free); g_ptr_array_add(clip, g_strdup(drives[drive_sel].mount)); clip_cut = false; clip_set_selection(); } break;
	case A_DM_UPDATE: if (system("wayhorn-explorer --drvupdate &")) {} break;
	case A_DM_DISABLE: { snprintf(dp_drv, sizeof dp_drv, "%s", dm_sel_driver()); drv_toggle(); break; }
	case A_DM_SCAN: dm_load(); break;
	case A_DM_EXIT: G.running = false; break;
	case A_DM_HELP: if (system("xdg-open https://wiki.gentoo.org/wiki/Device_drivers >/dev/null 2>&1 &")) {} break;
	case A_DM_ABOUT: if (system("zenity --info --title='About Device Manager' --text='Device Manager\nPart of the Vista shell for Linux.\nHardware is read from lspci, sysfs and /proc.' >/dev/null 2>&1 &")) {} break;
	case A_DM_PROPS: dm_open_props(dm_sel); break;
	case A_DRV_PROPS: if (drive_sel >= 0 && drives[drive_sel].mount[0] == '/') { char self[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n > 0) { self[n] = 0; if (fork() == 0) { setsid(); execl(self, self, "--props", drives[drive_sel].mount, (char *)NULL); _exit(127); } } } break;
	case A_SYSPROPS: { char self[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n > 0) { self[n] = 0; if (fork() == 0) { setsid(); execl(self, self, "--system", (char *)NULL); _exit(127); } } break; }
	case A_UNINSTALL: try_launch(uninstall_cmds); break;
	case A_MAPDRIVE: try_launch(mapdrive_cmds); break;
	case A_COL0: case A_COL1: case A_COL2: case A_COL3: case A_COL4: case A_COL5: { int c = act - A_COL0; if (c) col_show[c] = !col_show[c]; if (sort_col == c && !col_show[c]) sort_col = 0; sort_entries(); break; }
	case A_PREVPANE: prev_pane = !prev_pane; layout_compute(); break;
	case A_CLOSE: G.running = false; break;
	case A_TERMINAL: { const char *dir = e && e->dir ? e->path : cwd; if (fork() == 0) { setsid(); execlp("wayhorn-cmd", "wayhorn-cmd", "--cwd", dir, (char *)NULL); _exit(127); } break; }
	case A_FITALL: { cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1); (void)s; cairo_surface_destroy(s);
		for (int c = 0; c < 4; c++) { double mx = ui_text_width(ui_font, CNAME(c)) + 20; for (int v = 0; v < n_vis && v < 400; v++) { const struct entry *en = &ents[vis[v]]; char b[64]; double w = 0;
			if (c == 0) w = ui_text_width(ui_font, shown_name(en)) + 36; else if (c == 1) w = 130; else if (c == 2) w = ui_text_width(ui_font, en->type ? en->type : "") + 18; else { fmt_size(en->size, b, sizeof b); w = ui_text_width(ui_font, b) + 14; }
			if (w > mx) mx = w; } col_w[c] = mx; } break; }
	case A_FITCOL: { int c = hover_hdr >= 0 && hover_hdr < 4 ? hover_hdr : 0; double mx = ui_text_width(ui_font, CNAME(c)) + 20;
		for (int v = 0; v < n_vis && v < 400; v++) { const struct entry *en = &ents[vis[v]]; char b[64]; double w = 0;
			if (c == 0) w = ui_text_width(ui_font, shown_name(en)) + 36; else if (c == 1) w = 130; else if (c == 2) w = ui_text_width(ui_font, en->type ? en->type : "") + 18; else { fmt_size(en->size, b, sizeof b); w = ui_text_width(ui_font, b) + 14; }
			if (w > mx) mx = w; }
		col_w[c] = mx; break; }
	}
}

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
/* ---------- Games Explorer (wayhorn-explorer --games) ----------
 * Vista's Games folder: big tiles for every installed game, the Performance Information panel / the selected game's picture
 * and ratings on the right, the game's publisher and version in the details pane. Laid out from the real one (measured on the VM).
 * The games are the .desktop launchers whose Categories include Game (Network ones, like Steam itself, are left out).
 * The details Vista keeps in each game's GDF file come from gm_meta below (read off the real Games Explorer); other games show what the
 * launcher says. "Last played" is kept in ~/.config/wayhorn/games-played. */
#define GM_MAX 1000
struct game {
	char id[96], name[96], exec[700], dir[300], icon[600], pub[48], dev[96], ver[24], genre[32], rel[16];
	bool pub_link, dev_link, norating;
	int pegi; double rec, req; time_t played;
	char plat[32], region[16], serial[24], disc[8]; unsigned long long bytes; int kind;   /* Memento: kind 1 is a disk to open (its device in exec) */
};
static struct game games[GM_MAX]; static int n_games;
static int gm_vis[GM_MAX], gm_nvis, gm_sel = -1, gm_hot = -1, gm_hdr_hot = -1, gm_scol;
static bool gm_asc = true, gm_details, gm_hist = true, gm_only;
static double gm_scroll, gm_drag_off; static int gm_drag;
static long gm_hot_since; static int gm_hot_last = -1;
static uint32_t gm_last_t; static int gm_last_i = -1;
static struct rect gm_btn_r[8]; static int gm_btn_act[8], gm_nbtn; static struct rect gm_play_arrow, gm_link_r[2];

#define GM_RP_W 203          /* the picture / ratings pane on the right */
#define GM_TW   105          /* tile pitch */
#define GM_TH   148
#define GM_ROW  24           /* a row of the Details view */

#define MS "Microsoft Corporation"
#define OG "Oberon Games"
#define OGM "Oberon Games and Microsoft Corporation"
#define FE "Family Entertainment"
static const struct gmeta { const char *id, *name, *pub, *dev, *ver, *genre, *rel; bool pl, dl; int pegi; double rec, req; bool norating; } gm_meta[] = {
	{ "wayhorn-chess",          "Chess Titans",           MS, OG,  "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-freecell",       "FreeCell",               MS, OGM, "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-hearts",         "Hearts",                 MS, OGM, "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-holdem",         "Hold 'Em",               MS, "Mobicore", "6.0.6000.17034", "", "", true, false, 12, 2, 1, false },
	{ "wayhorn-inkball",        "InkBall",                MS, MS,  "6.0.6000.16386", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-mahjong",        "Mahjong Titans",         MS, OG,  "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-minesweeper",    "Minesweeper",            MS, OGM, "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-purbleplace",    "Purble Place",           MS, OG,  "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-solitaire",      "Solitaire",              MS, OGM, "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-spidersolitaire", "Spider Solitaire",      MS, OGM, "6.0.6002.18005", FE, "", true, true,  3, 2, 1, false },
	{ "wayhorn-tinker",         "Microsoft\xc2\xae Tinker\xe2\x84\xa2", MS, "Razorblade", "1.0.0.0", "", "23/09/2008", true, true, 0, 2, 2, false },
	{ "wayhorn-tinker-editor",  "Microsoft\xc2\xae Tinker\xe2\x84\xa2 Editor", MS, "Razorblade", "1.0.0.0", "", "23/09/2008", true, true, 0, 2, 2, true },
};
#undef MS
#undef OG
#undef OGM
#undef FE

static void gm_cfg(const char *name, char *out, size_t n) { snprintf(out, n, "%s/.config/wayhorn/%s", g_get_home_dir(), name); }
static void gm_load_played(void) {
	char p[700]; gm_cfg("games-played", p, sizeof p);
	FILE *f = fopen(p, "r"); if (!f) return;
	char line[300]; while (fgets(line, sizeof line, f)) { char *tab = strchr(line, '\t'); if (!tab) continue; *tab = 0; for (int i = 0; i < n_games; i++) if (!strcmp(games[i].id, line)) games[i].played = (time_t)atol(tab + 1); }
	fclose(f);
}
static void gm_save_played(void) {
	char p[700]; gm_cfg("games-played", p, sizeof p);
	FILE *f = fopen(p, "w"); if (!f) return;
	for (int i = 0; i < n_games; i++) if (games[i].played) fprintf(f, "%s\t%ld\n", games[i].id, (long)games[i].played);
	fclose(f);
}
static void gm_clean_exec(const char *in, char *out, size_t n) {            /* drop the %f %u ... field codes of a .desktop Exec line */
	size_t o = 0;
	for (const char *c = in; *c && o + 2 < n; c++) {
		if (*c == '%' && c[1]) { c++; if (*c == '%') out[o++] = '%'; continue; }
		out[o++] = *c;
	}
	out[o] = 0;
}
static void gm_scan_dir(const char *dir) {
	GDir *d = g_dir_open(dir, 0, NULL); if (!d) return;
	const char *fn;
	while ((fn = g_dir_read_name(d)) && n_games < GM_MAX) {
		size_t L = strlen(fn); if (L < 9 || strcmp(fn + L - 8, ".desktop")) continue;
		char id[96]; snprintf(id, sizeof id, "%.*s", (int)(L - 8), fn);
		bool dup = false; for (int i = 0; i < n_games; i++) if (!strcmp(games[i].id, id)) dup = true;
		if (dup || (gm_only && strncmp(id, "wayhorn-", 8))) continue;
		char *path = g_build_filename(dir, fn, NULL);
		GKeyFile *kf = g_key_file_new();
		if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL) && !g_key_file_get_boolean(kf, "Desktop Entry", "NoDisplay", NULL) && !g_key_file_get_boolean(kf, "Desktop Entry", "Hidden", NULL)) {
			char *cats = g_key_file_get_string(kf, "Desktop Entry", "Categories", NULL), *exec = g_key_file_get_string(kf, "Desktop Entry", "Exec", NULL);
			bool is_game = false, net = false;
			if (cats) { char **c = g_strsplit(cats, ";", -1); for (int k = 0; c[k]; k++) { if (!strcmp(c[k], "Game")) is_game = true; if (!strcmp(c[k], "Network")) net = true; } g_strfreev(c); }
			if (is_game && !net && exec) {
				struct game *g = &games[n_games++]; memset(g, 0, sizeof *g);
				snprintf(g->id, sizeof g->id, "%s", id);
				char *nm = g_key_file_get_string(kf, "Desktop Entry", "Name", NULL), *ic = g_key_file_get_string(kf, "Desktop Entry", "Icon", NULL), *pa = g_key_file_get_string(kf, "Desktop Entry", "Path", NULL);
				snprintf(g->name, sizeof g->name, "%s", nm ? nm : id); snprintf(g->icon, sizeof g->icon, "%s", ic ? ic : "");
				snprintf(g->dir, sizeof g->dir, "%s", pa ? pa : ""); gm_clean_exec(exec, g->exec, sizeof g->exec);
				g->rec = 2; g->req = 1;
				for (size_t m = 0; m < sizeof gm_meta / sizeof *gm_meta; m++) if (!strcmp(gm_meta[m].id, id)) {
					const struct gmeta *k = &gm_meta[m];
					snprintf(g->name, sizeof g->name, "%s", k->name); snprintf(g->pub, sizeof g->pub, "%s", k->pub); snprintf(g->dev, sizeof g->dev, "%s", k->dev);
					snprintf(g->ver, sizeof g->ver, "%s", k->ver); snprintf(g->genre, sizeof g->genre, "%s", k->genre); snprintf(g->rel, sizeof g->rel, "%s", k->rel);
					g->pub_link = k->pl; g->dev_link = k->dl; g->pegi = k->pegi; g->rec = k->rec; g->req = k->req; g->norating = k->norating;
				}
				g_free(nm); g_free(ic); g_free(pa);
			}
			g_free(cats); g_free(exec);
		}
		g_key_file_free(kf); g_free(path);
	}
	g_dir_close(d);
}
static int gm_cmp(const void *a, const void *b) {
	const struct game *x = &games[*(const int *)a], *y = &games[*(const int *)b];
	int r = 0;
	if (mm_mode) r = mm_cmp(x, y, gm_scol);
	else switch (gm_scol) {
	case 1: r = x->played < y->played ? -1 : x->played > y->played; break;
	case 2: r = strcmp(x->ver, y->ver); break;
	case 3: r = strcasecmp(x->pub, y->pub); break;
	case 4: r = strcasecmp(x->dev, y->dev); break;
	case 5: r = x->pegi - y->pegi; break;
	}
	if (!r) r = strcasecmp(x->name, y->name);
	return gm_asc ? r : -r;
}
static void gm_refresh(void) {                                         /* the search filter, then the sort */
	const char *keep = gm_sel >= 0 && gm_sel < gm_nvis ? games[gm_vis[gm_sel]].id : NULL; char kid[96] = ""; if (keep) snprintf(kid, sizeof kid, "%s", keep);
	gm_nvis = 0;
	for (int i = 0; i < n_games; i++) if (!search[0] || strcasestr(games[i].name, search) || (mm_mode && strcasestr(games[i].serial, search))) gm_vis[gm_nvis++] = i;   /* Memento: the serial too */
	qsort(gm_vis, gm_nvis, sizeof *gm_vis, gm_cmp);
	gm_sel = -1; for (int v = 0; v < gm_nvis; v++) if (kid[0] && !strcmp(games[gm_vis[v]].id, kid)) gm_sel = v;
}
static void gm_load(void) {
	if (mm_mode) { mm_load(); return; }
	n_games = 0;
	{ char q[700]; gm_cfg("games-wayhorn-only", q, sizeof q); gm_only = access(q, F_OK) == 0; }
	{ char *ud = g_build_filename(g_get_user_data_dir(), "applications", NULL); gm_scan_dir(ud); g_free(ud); }
	for (const char *const *sd = g_get_system_data_dirs(); *sd; sd++) { char *ad = g_build_filename(*sd, "applications", NULL); gm_scan_dir(ad); g_free(ad); }
	char p[700]; gm_cfg("games-history-off", p, sizeof p); gm_hist = access(p, F_OK) != 0;
	gm_load_played(); gm_refresh();
}

static struct rect gm_area(void) { double top = TOP_H + CB_H + HDR_H; return (struct rect){ 0, top, G.w - GM_RP_W, G.h - top - DET_H }; }
static int gm_cols(void) { int c = (int)((gm_area().w - SB_W - 5) / GM_TW); return c < 1 ? 1 : c; }
static double gm_content(void) { if (gm_details) return gm_nvis * GM_ROW + 4; int c = gm_cols(); return ((gm_nvis + c - 1) / c) * GM_TH + 3; }
static double gm_maxscroll(void) { return fmax(0, gm_content() - gm_area().h); }
static struct rect gm_cell(int v) {                                     /* in list coordinates, before scrolling */
	if (gm_details) return (struct rect){ 0, 2 + v * GM_ROW, gm_area().w - SB_W, GM_ROW };
	int c = gm_cols(); return (struct rect){ 5 + (v % c) * GM_TW, 3 + (v / c) * GM_TH, 101, 128 };
}
static struct rect gm_sbr(void) { struct rect A = gm_area(); return (struct rect){ A.w - SB_W, TOP_H + CB_H, SB_W, A.h + HDR_H }; }
static double gm_sb_track(void) { return gm_sbr().h - 32; }
static double gm_sb_thumb(void) { return fmax(gm_sb_track() * (gm_area().h + HDR_H) / fmax(gm_content() + HDR_H, 1), 14); }
static double gm_sb_pos(void) { double m = gm_maxscroll(); return m > 0 ? (gm_sb_track() - gm_sb_thumb()) * gm_scroll / m : 0; }
static void gm_clamp(void) { gm_scroll = fmin(gm_maxscroll(), fmax(0, gm_scroll)); }
static int gm_at(double x, double y) {
	struct rect A = gm_area();
	if (x < A.x || x >= A.x + A.w - SB_W || y < A.y || y >= A.y + A.h) return -1;
	for (int v = 0; v < gm_nvis; v++) { struct rect r = gm_cell(v); if (inr((struct rect){ A.x + r.x, A.y + r.y - gm_scroll, r.w, gm_details ? r.h : 120 }, x, y)) return v; }
	return -1;
}
static void gm_show(int v) {                                            /* scroll the selected cell into view */
	if (v < 0 || v >= gm_nvis) return;
	struct rect r = gm_cell(v), A = gm_area();
	if (r.y < gm_scroll) gm_scroll = r.y - 2; else if (r.y + (gm_details ? r.h : 120) > gm_scroll + A.h) gm_scroll = r.y + (gm_details ? r.h : 120) - A.h + 2;
	gm_clamp();
}

static void gm_play(int gi) {
	if (mm_mode) { mm_play(gi); return; }
	struct game *g = &games[gi]; char cmd[1200];
	if (g->dir[0]) snprintf(cmd, sizeof cmd, "cd '%s' && exec %s", g->dir, g->exec); else snprintf(cmd, sizeof cmd, "exec %s", g->exec);
	wc_activate(cmd);
	if (gm_hist) { g->played = time(NULL); gm_save_played(); }
}
static const char *gm_when(time_t t, char *o, size_t n) {
	o[0] = 0; if (!t) return o;
	time_t now = time(NULL); struct tm a, b, c; localtime_r(&t, &a); localtime_r(&now, &b); time_t y = now - 86400; localtime_r(&y, &c);
	if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) snprintf(o, n, "Today");
	else if (a.tm_year == c.tm_year && a.tm_yday == c.tm_yday) snprintf(o, n, "Yesterday");
	else strftime(o, n, "%x", &a);
	return o;
}

static void gm_build_menu(struct pop *p, int id) {
	switch (id) {
	case M_GM_ORG:
		it_sub(p, "La&yout", M_GM_LAYOUT, true, false);
		it(p, "Fo&lder and Search Options", A_GM_FOLDEROPTS, true, false);
		it(p, "D&elete", mm_mode ? A_MM_DELETE : A_NONE, mm_mode && mm_game_selected(), true); it(p, "Rena&me", mm_mode ? A_MM_RENAME : A_NONE, mm_mode && mm_renamable(), false);
		it(p, "P&roperties", mm_mode ? A_GM_PLAY : A_NONE, mm_mode && mm_props_ok(), true);
		it(p, "&Close", A_CLOSE, true, true);
		break;
	case M_GM_LAYOUT: it(p, "&Details Pane", A_DETPANE, true, false); p->items[0].check = det_pane; break;
	case M_GM_VIEW:
		it(p, "&Tiles", A_GM_TILES, true, false); p->items[0].radio = !gm_details;
		it(p, "&Details", A_GM_DETAILS, true, false); p->items[1].radio = gm_details;
		break;
	case M_GM_PLAY:
		if (mm_mode) { mm_build_menu(p); break; }
		it(p, "&Play", A_GM_PLAY, gm_sel >= 0, false); p->items[0].bold = true; break;
	case M_GM_COMM: it(p, "Check for &updates", A_NONE, false, false); it(p, "&Support", A_NONE, false, false); break;
	case M_GM_OPTS:
		it(p, "&Keep a history of recently played games", A_GM_HIST, true, false); p->items[0].check = gm_hist;
		it(p, "&Delete history", A_GM_CLEAR, true, false);
		it(p, "Show only &Windows games", A_GM_ONLY, true, true); p->items[2].check = gm_only;
		break;
	case M_GM_TOOLS:
		if (mm_mode) { mm_build_tools(p); break; }
		it(p, "&Game Controllers", A_GM_CTRL, true, false); it(p, "Folder &Options...", A_GM_FOLDEROPTS, true, false); break;
	}
}
static void gm_action(int act) {
	switch (act) {
	case A_GM_PLAY: if (gm_sel >= 0 && gm_sel < gm_nvis) gm_play(gm_vis[gm_sel]); break;
	case A_GM_TILES: gm_details = false; gm_scroll = 0; break;
	case A_GM_DETAILS: gm_details = true; gm_scroll = 0; break;
	case A_GM_CTRL: wc_activate("wayhorn-explorer --gamectl"); break;
	case A_GM_FOLDEROPTS: wc_activate("wayhorn-explorer --folderopts"); break;
	case A_GM_HIST: { char p[700]; gm_cfg("games-history-off", p, sizeof p); gm_hist = !gm_hist; if (gm_hist) unlink(p); else { FILE *f = fopen(p, "w"); if (f) fclose(f); } break; }
	case A_GM_CLEAR: for (int i = 0; i < n_games; i++) games[i].played = 0; gm_save_played(); gm_refresh(); break;
	case A_GM_ONLY: { char p[700]; gm_cfg("games-wayhorn-only", p, sizeof p); if (gm_only) unlink(p); else { FILE *f = fopen(p, "w"); if (f) fclose(f); } gm_scroll = 0; gm_sel = -1; gm_load(); break; }
	case A_MM_REFRESH: gm_load(); break;
	case A_MM_DISCONNECT: mm_disconnect(); break;
	case A_MM_ADD: mm_add_games(); break;
	case A_MM_EXPORT: case A_MM_RENAME: case A_MM_PLACE0: case A_MM_PLACE1: case A_MM_PLACE2: case A_MM_REDUMP: mm_action(act); break;
	case A_MM_DELETE: mm_ask_delete(); break;
	}
}

/* ---- drawing ---- */
static void gm_navy(cairo_t *cr, const char *t, double x, double y, double w, int align) { ui_text(cr, ui_font, t, x, y, w, align, LNK2, 1, false); }
static int gm_link(cairo_t *cr, const char *t, double x, double y, double w) {          /* blue underlined text; returns its width */
	int tw = ui_text(cr, ui_font, t, x, y, w, 0, LNK1, 1, false);
	cairo_set_source_rgb(cr, LNK1); cairo_rectangle(cr, x, y + 15, tw, 1); cairo_fill(cr);
	return tw;
}
static void gm_badge(cairo_t *cr, double x, double y, double v) {                      /* the blue base-score box */
	char t[16]; snprintf(t, sizeof t, "%.1f", v);
	rrect(cr, x + 0.5, y + 0.5, 30, 23, 4);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + 24);
	cairo_pattern_add_color_stop_rgb(g, 0, 70 / 255.0, 120 / 255.0, 170 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 98 / 255.0, 154 / 255.0, 200 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 78 / 255.0, 140 / 255.0, 195 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 168 / 255.0, 214 / 255.0, 240 / 255.0);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, 52 / 255.0, 92 / 255.0, 130 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	ui_text(cr, ui_font_bold, t, x + 1, y + 4, 30, 1, 0.1, 0.2, 0.35, 1, false); ui_text(cr, ui_font_bold, t, x, y + 3, 30, 1, 1, 1, 1, 1, false);
}
static cairo_surface_t *gm_png(const char *path) {                                     /* covers, kept */
	static struct { char p[600]; cairo_surface_t *s; } c[64]; static int n, next;
	for (int i = 0; i < n; i++) if (!strcmp(c[i].p, path)) return c[i].s;
	GdkPixbuf *pb = gdk_pixbuf_new_from_file(path, NULL); if (!pb) return NULL;
	cairo_surface_t *s = vt_surface_from_pixbuf(pb); g_object_unref(pb);
	int k = n < 64 ? n++ : (next++ % 64); if (c[k].s) cairo_surface_destroy(c[k].s);
	snprintf(c[k].p, sizeof c[k].p, "%s", path); c[k].s = s; return s;
}
static void gm_picture(cairo_t *cr, const char *name, double x, double y, double box) {  /* a game's icon scaled into a box */
	if (name[0] == '@') { blit_icon(cr, name + 1, x, y, (int)box); return; }
	cairo_surface_t *s = name[0] == '/' ? gm_png(name) : name[0] ? ui_icon_or_app(name, (int)box) : NULL;
	if (s) { double w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), k = box / fmax(w, h); cairo_save(cr); cairo_translate(cr, x + (box - w * k) / 2, y + (box - h * k) / 2); cairo_scale(cr, k, k); cairo_set_source_surface(cr, s, 0, 0); cairo_paint(cr); cairo_restore(cr); }
}
static void gm_name_lines(const char *name, double w, char *a, char *b, size_t n) {        /* a tile name on at most two lines */
	snprintf(a, n, "%s", name); b[0] = 0;
	if (ui_text_width(ui_font, a) <= w) return;
	for (int k = (int)strlen(a) - 1; k > 0; k--) if (a[k] == ' ') { char q[200]; snprintf(q, sizeof q, "%.*s", k, a); if (ui_text_width(ui_font, q) <= w) { snprintf(b, n, "%s", a + k + 1); a[k] = 0; return; } }
}

/* the columns' widths: Games Explorer's (read off the VM), or Memento's, which fit beside the picture pane */
static const double *gm_widths(bool details) {
	static const double wt[6] = { 80, 87, 113, 79, 83, 79 }, wd[6] = { 210, 100, 110, 150, 170, 80 };
	static const double mt[6] = { 80, 87, 80, 79, 58, 70 }, md[6] = { 230, 105, 72, 100, 58, 80 };
	return mm_mode ? (details ? md : mt) : (details ? wd : wt);
}
static void gm_headers(cairo_t *cr) {
	static const char *gnames[6] = { "Name", "Last played", "Product version", "Publisher", "Developer", "Rating" };
	const char *const *names = mm_mode ? mm_columns() : gnames;
	const double *wt = gm_widths(false), *wd = gm_widths(true);
	struct rect A = gm_area(); double hy = TOP_H + CB_H, right = A.w - (gm_maxscroll() > 0 ? SB_W : 0), x = 0;
	cairo_save(cr); cairo_rectangle(cr, 0, hy, right, HDR_H); cairo_clip(cr);
	for (int c = 0; c <= 6; c++) {
		double w = c == 6 ? fmax(right - x, 0) : (gm_details ? wd : wt)[c];
		bool sorted = c == gm_scol && c < 6, hot = gm_hdr_hot == c;
		if (w <= 0) break;
		if (ui_classic()) ui_button_frame(cr, x, hy, w, HDR_H, 0);   /* classic: raised header buttons */
		else {
		cairo_pattern_t *g = cairo_pattern_create_linear(0, hy, 0, hy + HDR_H);
		if (sorted) { cairo_pattern_add_color_stop_rgb(g, 0, 225 / 255.0, 241 / 255.0, 249 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 214 / 255.0, 234 / 255.0, 247 / 255.0); }
		else if (hot) { cairo_pattern_add_color_stop_rgb(g, 0, 235 / 255.0, 245 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 222 / 255.0, 237 / 255.0, 250 / 255.0); }
		else { cairo_pattern_add_color_stop_rgb(g, 0, 252 / 255.0, 252 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 241 / 255.0, 242 / 255.0, 244 / 255.0); }
		cairo_set_source(cr, g); cairo_rectangle(cr, x, hy, w, HDR_H - 1); cairo_fill(cr); cairo_pattern_destroy(g);
		if (sorted) { cairo_set_source_rgb(cr, 0.62, 0.80, 0.93); cairo_rectangle(cr, x, hy + HDR_H - 2, w, 1); cairo_fill(cr); }
		}
		if (!ui_classic()) { cairo_set_source_rgb(cr, 229 / 255.0, 229 / 255.0, 229 / 255.0); cairo_rectangle(cr, x + w - 1, hy + 2, 1, HDR_H - 5); cairo_fill(cr); }
		if (c < 6) ui_text(cr, ui_font, names[c], x + 6, hy + 3, w - 12, 0, 0, 0, 0, 1, false);
		else ui_text(cr, ui_font, "\xc2\xbb", x, hy + 3, w, 1, 0, 0, 0, 1, false);
		if (sorted) {
			cairo_set_source_rgb(cr, 0.42, 0.55, 0.72); double ax = x + w / 2;
			if (gm_asc) { cairo_move_to(cr, ax - 3, hy + 4); cairo_line_to(cr, ax + 3, hy + 4); cairo_line_to(cr, ax, hy + 1); }
			else { cairo_move_to(cr, ax - 3, hy + 2); cairo_line_to(cr, ax + 3, hy + 2); cairo_line_to(cr, ax, hy + 5); }
			cairo_close_path(cr); cairo_fill(cr);
		}
		x += w;
	}
	cairo_restore(cr);
	if (!ui_classic()) { cairo_set_source_rgb(cr, 213 / 255.0, 213 / 255.0, 213 / 255.0); cairo_rectangle(cr, 0, hy + HDR_H - 1, right, 1); cairo_fill(cr); }
}
static int gm_hdr_at(double x, double y) {
	const double *wt = gm_widths(false), *wd = gm_widths(true);
	double hy = TOP_H + CB_H, cx = 0; struct rect A = gm_area();
	if (y < hy || y >= hy + HDR_H || x >= A.w - (gm_maxscroll() > 0 ? SB_W : 0)) return -1;
	for (int c = 0; c < 6; c++) { double w = (gm_details ? wd : wt)[c]; if (x >= cx && x < cx + w) return c; cx += w; }
	return -1;
}

static void gm_draw_cells(cairo_t *cr) {
	struct rect A = gm_area();
	cairo_save(cr); cairo_rectangle(cr, A.x, A.y, A.w - SB_W, A.h); cairo_clip(cr);
	if (!gm_nvis) ui_text(cr, ui_font, search[0] ? "No items match your search." : mm_mode ? mm_empty_text() : "No games are installed.", A.x, A.y + 12, A.w - SB_W, 1, 0.15, 0.15, 0.15, 1, false);
	cairo_translate(cr, A.x, A.y - gm_scroll);
	const double *wd = gm_widths(true);
	for (int v = 0; v < gm_nvis; v++) {
		struct rect r = gm_cell(v);
		if (r.y + r.h < gm_scroll || r.y > gm_scroll + A.h) continue;
		struct game *g = &games[gm_vis[v]]; bool sel = v == gm_sel, hot = v == gm_hot;
		if (gm_details) {
			if (sel || hot) ui_glass_hover(cr, r.x + 1, r.y, r.w - 2, r.h, 3, sel ? 1 : 0);
			gm_picture(cr, g->icon, 5, r.y + 4, 16);
			char pl[40], rt[16]; snprintf(rt, sizeof rt, "%s", g->pegi ? (g->pegi == 3 ? "3+" : g->pegi == 12 ? "12+" : "") : "");
			const char *col[6] = { g->name, gm_when(g->played, pl, sizeof pl), g->ver, g->pub, g->dev, rt };
			char mb[48]; if (mm_mode) mm_row(g, col, mb, sizeof mb);
			double x = 0;
			for (int c = 0; c < 6; c++) { ui_text(cr, ui_font, col[c], x + (c ? 6 : 28), r.y + 3, wd[c] - (c ? 12 : 32), 0, 0, 0, 0, 1, false); x += wd[c]; }
			continue;
		}
		char a[200], b[200]; gm_name_lines(g->name, 98, a, b, sizeof a);
		double th = b[0] ? 131 : 116;                                   /* a two-line name makes the tile taller */
		if (sel || hot) ui_glass_hover(cr, r.x, r.y, 101, th, 3, sel ? 1 : 0);
		gm_picture(cr, g->icon, r.x + 2.5, r.y + 4, 96);
		ui_text(cr, ui_font, a, r.x, r.y + 99, 101, 1, 0, 0, 0, 1, false);
		if (b[0]) ui_text(cr, ui_font, b, r.x, r.y + 114, 101, 1, 0, 0, 0, 1, false);
		if (sel) { cairo_set_source_rgba(cr, 0, 0, 0, 0.75); cairo_set_line_width(cr, 1); static const double dash[2] = { 1, 1 }; cairo_set_dash(cr, dash, 2, 0); cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, 100, th - 1); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0); }
	}
	cairo_restore(cr);
	if (gm_maxscroll() > 0) { struct rect s = gm_sbr(); ui_scrollbar_v(cr, s.x, s.y, s.h, gm_sb_pos(), gm_sb_thumb(), false); }
}

static void gm_draw_side(cairo_t *cr) {
	if (mm_mode) { mm_draw_side(cr); return; }
	double x0 = G.w - GM_RP_W, top = TOP_H + CB_H + 1, cx = x0 + GM_RP_W / 2.0, tx = x0 + 5, tw = GM_RP_W - 8;
	cairo_set_source_rgb(cr, 252 / 255.0, 252 / 255.0, 252 / 255.0); cairo_rectangle(cr, x0, top, GM_RP_W, G.h - top - DET_H); cairo_fill(cr);
	cairo_save(cr); cairo_rectangle(cr, x0, top, GM_RP_W, G.h - top - DET_H); cairo_clip(cr);
	gm_link_r[0] = gm_link_r[1] = (struct rect){ 0, 0, 0, 0 };
	double ly;
	struct game *g = gm_sel >= 0 && gm_sel < gm_nvis ? &games[gm_vis[gm_sel]] : NULL;
	if (!g) {
		cairo_surface_t *tr = icon("trophy", 256);
		if (tr) { cairo_save(cr); cairo_translate(cr, cx - 94.5, 125); cairo_scale(cr, 0.738, 0.738); cairo_set_source_surface(cr, tr, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr); }
		gm_navy(cr, "View your computer's Performance", tx, 379, tw, 0); gm_navy(cr, "Information:", tx, 394, tw, 0);
		ly = 412;
	} else {
		gm_picture(cr, g->icon, cx - 76, 68, 152);
		ui_text(cr, ui_font_bold, g->name, x0 + 4, 226, GM_RP_W - 8, 1, LNK1, 1, false);
		gm_navy(cr, "Check how well this game will", tx, 264, tw, 0); gm_navy(cr, "perform on your computer:", tx, 280, tw, 0);
		gm_navy(cr, "Game recommended rating:", tx, 305, 154, 2); gm_badge(cr, x0 + 164, 301, g->rec);
		gm_navy(cr, "Game required rating:", tx, 338, 150, 2); gm_badge(cr, x0 + 164, 335, g->req);
		ly = 364;
	}
	gm_navy(cr, "This computer's Performance", tx, ly, tw, 0); gm_navy(cr, "Information is not created.", tx, ly + 15, tw, 0);
	gm_navy(cr, "Create Performance Information for", tx, ly + 30, tw, 0);
	gm_navy(cr, "your computer with ", tx, ly + 45, tw, 0);
	{ int w1 = ui_text_width(ui_font, "your computer with "); int lw = gm_link(cr, "Performance", tx + w1, ly + 45, tw - w1);
	  gm_link_r[0] = (struct rect){ tx + w1, ly + 45, lw, 16 };
	  int l2 = gm_link(cr, "Information and Tools", tx, ly + 60, tw); gm_navy(cr, ".", tx + l2, ly + 60, 10, 0);
	  gm_link_r[1] = (struct rect){ tx, ly + 60, l2, 16 }; }
	if (g) {
		double by = ly + 80;
		if (g->pegi) {
			char nm[16]; snprintf(nm, sizeof nm, "pegi%d", g->pegi); cairo_surface_t *pg = icon(nm, 0);
			if (pg) { cairo_set_source_surface(cr, pg, x0 + 9, by); cairo_paint(cr); }
			char t[16]; snprintf(t, sizeof t, "%d+", g->pegi); ui_text(cr, ui_font, t, x0 + 59, by + 1, 60, 0, LNK1, 1, false);
		} else if (g->norating) ui_text(cr, ui_font_bold, "No Rating Provided", tx, by + 4, tw, 0, LNK1, 1, false);
	}
	cairo_restore(cr);
}

static void gm_draw_details(cairo_t *cr) {
	if (!det_pane) return;
	if (mm_mode) { mm_draw_details(cr); return; }
	double y = G.h - DET_H;
	det_bg(cr, y);
	struct game *g = gm_sel >= 0 && gm_sel < gm_nvis ? &games[gm_vis[gm_sel]] : NULL;
	if (!g) {
		draw_icon(cr, "trophy", 48, 5, y + 6);
		char t[40]; snprintf(t, sizeof t, "%d item%s", gm_nvis, gm_nvis == 1 ? "" : "s");
		ui_text(cr, ui_font, t, 82, y + 6, 300, 0, 0, 0, 0, 1, false);
		return;
	}
	gm_picture(cr, g->icon, 5, y + 6, 48);
	ui_text(cr, ui_font, g->name, 82, y + 6, 135, 0, 0, 0, 0, 1, false);
	const double lr = 217, vx = 223, vw = 120;
	struct { const char *label, *val; bool link; } rows[3] = { { "Publisher:", g->pub, g->pub_link }, { "Developer:", g->dev, g->dev_link }, { "Product version:", g->ver, false } };
	for (int i = 0; i < 3; i++) {
		if (!rows[i].val[0]) continue;
		ui_text(cr, ui_font, rows[i].label, lr - 140, y + 6 + 18 * i, 140, 2, 115 / 255.0, 115 / 255.0, 115 / 255.0, 1, false);
		if (rows[i].link) gm_link(cr, rows[i].val, vx, y + 6 + 18 * i, vw); else ui_text(cr, ui_font, rows[i].val, vx, y + 6 + 18 * i, vw, 0, 0, 0, 0, 1, false);
	}
	if (g->rel[0]) { ui_text(cr, ui_font, "Release date:", 330, y + 6, 100, 2, 115 / 255.0, 115 / 255.0, 115 / 255.0, 1, false); ui_text(cr, ui_font, g->rel, 436, y + 6, 100, 0, 0, 0, 0, 1, false); }
	else if (g->genre[0]) { ui_text(cr, ui_font, "Genre:", 393 - 80, y + 6, 80, 2, 115 / 255.0, 115 / 255.0, 115 / 255.0, 1, false); ui_text(cr, ui_font, g->genre, 399, y + 6, 160, 0, 0, 0, 0, 1, false); }
}

static void gm_draw_bar(cairo_t *cr) {
	double y = TOP_H; cmdbar_bg(cr);
	struct gbtn { const char *label, *icon; bool arrow; int act; } b[8]; int n = 0;
	b[n++] = (struct gbtn){ "Organize", "cb_organize", true, M_GM_ORG };
	b[n++] = (struct gbtn){ "Views", "cb_views", true, M_GM_VIEW };
	if (mm_mode) {                                                         /* Memento: Open (a disk), and Tools */
		if (mm_opens()) b[n++] = (struct gbtn){ "Open", "gm_play", false, M_GM_PLAY };
		if (mm_add_label()) b[n++] = (struct gbtn){ mm_add_label(), mm_add_icon(), false, M_GM_ADD };
		if (mm_exportable()) b[n++] = (struct gbtn){ "Export", "cb_email", false, M_GM_EXPORT };
		b[n++] = (struct gbtn){ "Tools", "gm_tools", true, M_GM_TOOLS };
	} else {
	if (gm_sel >= 0) { b[n++] = (struct gbtn){ "Play", "gm_play", true, M_GM_PLAY }; b[n++] = (struct gbtn){ "Community and Support", "gm_community", true, M_GM_COMM }; }
	b[n++] = (struct gbtn){ "Options", "gm_options", false, M_GM_OPTS };
	b[n++] = (struct gbtn){ "Tools", "gm_tools", true, M_GM_TOOLS };
	b[n++] = (struct gbtn){ "Parental Controls", "gm_parental", false, -1 };
	}
	double x = 14; gm_nbtn = 0; gm_play_arrow = (struct rect){ 0, 0, 0, 0 };
	for (int i = 0; i < n; i++) {
		char nm[40]; snprintf(nm, sizeof nm, "%s", b[i].icon);
		int tw = ui_text_width(ui_font, b[i].label);
		struct rect r = { x - 6, y + 3, tw + (b[i].arrow ? 52 : 34), 26 };
		gm_btn_r[gm_nbtn] = r; gm_btn_act[gm_nbtn++] = b[i].act;
		if (inr(r, px, py)) cb_hover(cr, r.x, r.y, r.w, r.h);
		draw_icon(cr, nm, 16, x + 1, y + 7);
		cb_text(cr, ui_font, b[i].label, x + 20, y + 6, tw + 8, 0);
		if (b[i].arrow) { cairo_set_source_rgb(cr, 1, 1, 1); double ax = x + 20 + tw + 8; cairo_move_to(cr, ax, y + 13); cairo_line_to(cr, ax + 7, y + 13); cairo_line_to(cr, ax + 3.5, y + 17); cairo_close_path(cr); cairo_fill(cr); }
		if (b[i].act == M_GM_PLAY) gm_play_arrow = (struct rect){ r.x + r.w - 24, r.y, 24, r.h };
		x += r.w;
	}
	r_help = (struct rect){ G.w - 26, y + 6, 18, 18 };
	cairo_new_path(cr); cairo_arc(cr, G.w - 17, y + 15, 8, 0, 2 * M_PI);
	cairo_pattern_t *hg = cairo_pattern_create_radial(G.w - 18, y + 11, 1, G.w - 17, y + 15, 9);
	cairo_pattern_add_color_stop_rgb(hg, 0, 0.55, 0.78, 1); cairo_pattern_add_color_stop_rgb(hg, 1, 0.08, 0.30, 0.72);
	cairo_set_source(cr, hg); cairo_fill_preserve(cr); cairo_pattern_destroy(hg);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.85); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	ui_text(cr, "Segoe UI Bold 9", "?", G.w - 26, y + 6, 18, 1, 1, 1, 1, 1, false);
}

static void gm_draw_tip(cairo_t *cr) {                                  /* the yellow-grey tooltip with the game's details */
	if (gm_hot != gm_hot_last) { gm_hot_last = gm_hot; gm_hot_since = now_ms(); }
	if (gm_hot < 0 || now_ms() - gm_hot_since < 600 || gm_hot >= gm_nvis) return;
	struct game *g = &games[gm_vis[gm_hot]]; char l[4][160]; int n = 0, mw = 0;
	if (mm_mode) n = mm_tip(g, l);
	else {
	if (g->pub[0]) snprintf(l[n++], sizeof l[0], "Publisher: %s", g->pub);
	if (g->dev[0]) snprintf(l[n++], sizeof l[0], "Developer: %s", g->dev);
	if (g->ver[0]) snprintf(l[n++], sizeof l[0], "Product version: %s", g->ver);
	if (g->genre[0]) snprintf(l[n++], sizeof l[0], "Genre: %s", g->genre);
	}
	if (!n) return;
	for (int i = 0; i < n; i++) mw = (int)fmax(mw, ui_text_width(ui_font, l[i]));
	double w = mw + 16, h = n * 15 + 9, x = fmin(px + 12, G.w - w - 4), y = fmin(py + 20, G.h - h - 4);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.2); cairo_rectangle(cr, x + 2, y + 2, w, h); cairo_fill(cr);
	cairo_pattern_t *gr = cairo_pattern_create_linear(0, y, 0, y + h); cairo_pattern_add_color_stop_rgb(gr, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(gr, 1, 228 / 255.0, 229 / 255.0, 240 / 255.0);
	cairo_set_source(cr, gr); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); cairo_pattern_destroy(gr);
	cairo_set_source_rgb(cr, 118 / 255.0, 118 / 255.0, 118 / 255.0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_stroke(cr);
	for (int i = 0; i < n; i++) ui_text(cr, ui_font, l[i], x + 8, y + 4 + i * 15, w, 0, 76 / 255.0, 76 / 255.0, 76 / 255.0, 1, false);
}

static void draw_games(cairo_t *cr) {
	gm_clamp();
	cairo_set_source_rgb(cr, 252 / 255.0, 252 / 255.0, 252 / 255.0); cairo_paint(cr);
	gm_draw_cells(cr);
	gm_headers(cr);
	gm_draw_side(cr);
	gm_draw_details(cr);
	gm_draw_bar(cr);
	draw_top(cr);
	gm_draw_tip(cr);
}

/* ---- input ---- */
static void gm_open_menu(int act, struct rect r) {
	if (act < 0) { wc_activate("wayhorn-explorer --users"); return; }                 /* Parental Controls: the accounts page */
	close_pops(0); menu_shift = 0; open_pop(act, G.xsurf, r, false, -1);
}
static void gm_motion(void) {
	if (gm_drag) {
		struct rect s = gm_sbr(); double m = gm_maxscroll();
		double pos = py - s.y - 16 - gm_drag_off; gm_scroll = fmin(m, fmax(0, pos / fmax(gm_sb_track() - gm_sb_thumb(), 1) * m)); return;
	}
	gm_hot = gm_at(px, py); gm_hdr_hot = gm_hdr_at(px, py);
}
static void gm_select(int v) { gm_sel = v; gm_show(v); }
static bool gm_button(uint32_t t, uint32_t button, bool down) {                     /* returns true when handled (always, in this mode) */
	if (button == BTN_RIGHT && down) {
		int v = gm_at(px, py); if (v >= 0) { gm_sel = v; if (!mm_mode || mm_connected() || games[gm_vis[v]].kind == 1) open_menu_at(M_GM_PLAY, px, py); } return true;
	}
	if (button != BTN_LEFT) return true;
	if (down) {
		focus = inr(r_search, px, py) ? F_SEARCH : F_LIST;
		struct rect s = gm_sbr();
		if (gm_maxscroll() > 0 && inr(s, px, py)) {
			double off = py - s.y, tp = 16 + gm_sb_pos(), th = gm_sb_thumb();
			if (off >= tp && off < tp + th) { gm_drag = 1; gm_drag_off = off - tp; }
			else if (off < 16) gm_scroll -= 40; else if (off >= s.h - 16) gm_scroll += 40;
			else gm_scroll += off < tp ? -(gm_area().h - 20) : gm_area().h - 20;
			gm_clamp(); return true;
		}
		int v = gm_at(px, py);
		if (v >= 0) {
			bool dbl = v == gm_last_i && t - gm_last_t < (uint32_t)ui_double_click_ms(); gm_last_i = v; gm_last_t = t;
			gm_sel = v;
			if (dbl) { gm_play(gm_vis[v]); gm_last_i = -1; }
		} else if (inr(gm_area(), px, py)) gm_sel = -1;
		return true;
	}
	gm_drag = 0;
	for (int i = 0; i < gm_nbtn; i++) if (inr(gm_btn_r[i], px, py)) {
		if (gm_btn_act[i] == M_GM_PLAY && (mm_mode || !inr(gm_play_arrow, px, py))) { gm_action(A_GM_PLAY); return true; }
		if (gm_btn_act[i] == M_GM_ADD) { gm_action(A_MM_ADD); return true; }
		if (gm_btn_act[i] == M_GM_EXPORT) { gm_action(A_MM_EXPORT); return true; }
		gm_open_menu(gm_btn_act[i], gm_btn_r[i]); return true;
	}
	if (inr(r_refresh, px, py)) { gm_load(); return true; }
	if (inr(gm_link_r[0], px, py) || inr(gm_link_r[1], px, py)) { wc_activate("@system"); return true; }
	int h = gm_hdr_at(px, py);
	if (h >= 0) { if (gm_scol == h) gm_asc = !gm_asc; else { gm_scol = h; gm_asc = true; } gm_refresh(); return true; }
	return true;
}
static bool gm_key(xkb_keysym_t sym, uint32_t key, bool ctrl) {
	if (ctrl && (sym == XKB_KEY_e || sym == XKB_KEY_f)) { focus = F_SEARCH; return true; }
	if (focus == F_SEARCH) {
		if (sym == XKB_KEY_Escape) { search[0] = 0; focus = F_LIST; gm_refresh(); }
		else if (sym == XKB_KEY_Return || sym == XKB_KEY_Down) focus = F_LIST;
		else { edit_key(search, sizeof search, sym, key); gm_refresh(); gm_scroll = 0; }
		return true;
	}
	int cur = gm_sel, c = gm_details ? 1 : gm_cols();
	switch (sym) {
	case XKB_KEY_Right: gm_select(cur < 0 ? 0 : fmin(gm_nvis - 1, cur + (gm_details ? 0 : 1))); break;
	case XKB_KEY_Left: gm_select(cur < 0 ? 0 : fmax(0, cur - (gm_details ? 0 : 1))); break;
	case XKB_KEY_Down: gm_select(cur < 0 ? 0 : fmin(gm_nvis - 1, cur + c)); break;
	case XKB_KEY_Up: gm_select(cur < 0 ? 0 : fmax(0, cur - c)); break;
	case XKB_KEY_Home: gm_select(0); break;
	case XKB_KEY_End: gm_select(gm_nvis - 1); break;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: if (cur >= 0 && cur < gm_nvis) gm_play(gm_vis[cur]); break;
	case XKB_KEY_Escape: gm_sel = -1; break;
	case XKB_KEY_F5: gm_load(); break;
	case XKB_KEY_Delete: if (mm_mode && mm_game_selected()) mm_ask_delete(); break;
	case XKB_KEY_BackSpace: if (mm_mode) mm_up(); break;
	case XKB_KEY_F2: if (mm_mode && mm_renamable()) mm_action(A_MM_RENAME); break;
	case XKB_KEY_Page_Down: gm_scroll += gm_area().h - 20; gm_clamp(); break;
	case XKB_KEY_Page_Up: gm_scroll -= gm_area().h - 20; gm_clamp(); break;
	default: break;
	}
	return true;
}

#include "memento.c"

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
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
	(void)d; (void)k; (void)s;
	if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp);
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; (void)r; (void)del; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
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
	if (x < 4 || x >= NAV_W - 4 || y < g.top + 31 || y >= g.links_bot) return -1;
	int i = (int)((y - g.top - 31) / PANE_ROW);
	return i < ns ? i : -1;
}
static struct rect more_rect(void) {                                    /* the "More >>" row, w = 0 when there is none */
	struct navg g = nav_geom(); bool more; int ns = links_shown(&g, &more);
	return more && nav_pane ? (struct rect){ 4, g.top + 31 + ns * PANE_ROW, NAV_W - 8, PANE_ROW } : (struct rect){ 0, 0, 0, 0 };
}
static struct rect folders_hdr(void) { struct navg g = nav_geom(); return nav_pane ? (struct rect){ 0, g.bar_y, NAV_W, FOLDERS_H } : (struct rect){ 0, 0, 0, 0 }; }
static int tree_at(double x, double y, bool *on_arrow) {
	*on_arrow = false;
	if (!folders_open || !nav_pane) return -1;
	struct navg g = nav_geom();
	if (x < 0 || x >= NAV_W || y < g.tree_y || y >= g.bot) return -1;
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
	if (dt_mode || power_mode || ap_mode) { redraw(); return; }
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
	if (bar_press && mouse_down && folders_open && (bar_moved || fabs(py - bar_y0) > 3)) {   /* the Folders bar is a splitter */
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
	bool in = nav_pane && px >= 0 && px < NAV_W && py >= TOP_H + CB_H && py < G.h - DET_H;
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
			if (px < 200 && py > TOP_H + 10 && py < TOP_H + 34) { cp_classic = false; search[0] = 0; }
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
	if (down && folders_open && nav_pane && px >= NAV_W - 17 && px < NAV_W && py >= nav_geom().tree_y && tree_max_scroll() > 0) {   /* the tree's scroll bar */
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
		struct entry *was = only_selected();
		if (!multi && rn_idx < 0 && was == &ents[vis[v]] && on_name(v, px, py)) { rn_due = now_ms() + ui_double_click_ms(); rn_due_row = v; }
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
	if (cd_mode && cd_kind == 5) { fo_scroll = fmin(fmax(0, 20 * 16 - 190), fmax(0, fo_scroll + (dy > 0 ? 32 : -32))); redraw(); return; }
	if (dm_mode) { static int k2[700], i2[700]; int nr = dm_rows(k2, i2); double mx = fmax(0, nr * DM_ROW - (G.h - 80)); dm_scroll = fmin(mx, fmax(0, dm_scroll + (dy > 0 ? 54 : -54))); redraw(); return; }
	if (list_mode && list_kind >= 2) { double mx = fmax(0, n_litems * 22 - (G.h - TOP_H - 80)); list_scroll = fmin(mx, fmax(0, list_scroll + (dy > 0 ? 66 : -66))); redraw(); return; }
	if (pf_mode) { double mx = fmax(0, n_pkgs * 20 - (G.h - TOP_H - 140)); pkg_scroll = fmin(mx, fmax(0, pkg_scroll + (dy > 0 ? 60 : -60))); redraw(); return; }
	if (cp_mode && cp_classic) { int per = (int)((G.w - 205) / 75); if (per < 1) per = 1; double mx = fmax(0, ((N_CPAPPS + per - 1) / per) * 98 + 30 - (G.h - TOP_H)); cp_scroll = fmin(mx, fmax(0, cp_scroll + (dy > 0 ? 49 : -49))); redraw(); return; }
	if (games_mode) { gm_scroll += dy > 0 ? 50 : -50; gm_clamp(); gm_motion(); redraw(); return; }
	if (welcome_mode) { wc_scroll = fmax(0, wc_scroll + (dy > 0 ? 40 : -40)); redraw(); return; }
	if (system_mode) { sys_scroll = fmin(fmax(0, 560 + TOP_H - G.h + 20), fmax(0, sys_scroll + (dy > 0 ? 40 : -40))); redraw(); return; }
	bool ctrl = raw_ctrl || (xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0);
	if (px < NAV_W && folders_open && nav_pane && py >= nav_geom().tree_y) {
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

/* ---------- window ---------- */

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); G.configured = true; rebuild_vis(); redraw(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) {
	(void)d; (void)t; (void)s;
	if (w > 0) G.w = w;
	if (h > 0) G.h = h;
}
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; G.running = false; }
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) { G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(G.seat, &seat_listener, NULL); try_data_device(); }
	else if (!strcmp(iface, wl_data_device_manager_interface.name)) { ddm = wl_registry_bind(r, name, &wl_data_device_manager_interface, ver < 3 ? ver : 3); try_data_device(); }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

#include <signal.h>
int main(int argc, char **argv) {
	show_hidden = fo_get_int("show_hidden"); single_click = fo_get_int("single_click");
	folders_open = fo_get_int("folders_open"); links_h = fo_get_int("links_h");
	setlocale(LC_ALL, "");
	signal(SIGPIPE, SIG_IGN);                                  /* a reader that went away must not kill us */
	ui_init();
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	init_favs();
	init_tree();
	{ const char *ev = getenv("WAYHORN_EXPLORER_VIEW"), *eg = getenv("WAYHORN_EXPLORER_GROUP"); if (ev) view_mode = atoi(ev) % 7; if (eg) group_by = atoi(eg) % 5; }   /* developer knobs */
	const char *arg_start = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--open")) chooser = 1;
		else if (!strcmp(argv[i], "--save")) chooser = 2;
		else if (!strcmp(argv[i], "--folder")) chooser = 3;
		else if (!strcmp(argv[i], "--multiple")) ch_multi = true;
		else if (!strcmp(argv[i], "--system")) system_mode = true;
		else if (!strcmp(argv[i], "--games")) games_mode = true;
		else if (!strcmp(argv[i], "--memento")) { games_mode = mm_mode = true; if (i + 1 < argc && argv[i + 1][0] != '-') mm_arg = argv[++i]; }   /* the Aero Memento, optionally straight on a disk */
		else if (!strcmp(argv[i], "--welcome")) welcome_mode = true;
		else if (!strcmp(argv[i], "--controlpanel")) cp_mode = true;
		else if (!strcmp(argv[i], "--datetime")) dt_mode = true;
		else if (!strcmp(argv[i], "--dtset")) { dtset_mode = true; dts_init(); }
		else if (!strcmp(argv[i], "--tzset")) tzset_mode = true;
		else if (!strcmp(argv[i], "--inetset")) inetset_mode = true;
		else if (!strcmp(argv[i], "--power")) power_mode = true;
		else if (!strcmp(argv[i], "--autoplay")) ap_mode = true;
		else if (!strcmp(argv[i], "--defaultprograms")) dfp_mode = true;
		else if (!strcmp(argv[i], "--problems")) pr_mode = true;
		else if (!strcmp(argv[i], "--openwith") && i + 1 < argc) { ow_mode = true; if (!realpath(argv[++i], ow_file)) snprintf(ow_file, sizeof ow_file, "%s", argv[i]); }
		else if (!strcmp(argv[i], "--openwith-type") && i + 2 < argc) { ow_mode = ow_fixed = true; snprintf(ow_mime, sizeof ow_mime, "%s", argv[++i]); snprintf(ow_label, sizeof ow_label, "%s", argv[++i]); }
		else if (!strcmp(argv[i], "--burnprep") && i + 1 < argc) { bnp_mode = true; snprintf(bn_arg, sizeof bn_arg, "%s", argv[++i]); }   /* "Burn a Disc" */
		else if (!strcmp(argv[i], "--burn") && i + 1 < argc) { bnw_mode = true; snprintf(bn_arg, sizeof bn_arg, "%s", argv[++i]); }       /* the Burn to Disc wizard */
		else if (!strcmp(argv[i], "--safe-remove")) { srh_mode = true; srh_load(); }   /* Safely Remove Hardware: the notification area's right-click */
		else if (!strcmp(argv[i], "--autoplay-insert") && i + 1 < argc) { if (!apd_prepare(argv[++i])) return 0; apd_mode = true; }   /* media came in: the default, or the dialog */
		else if (!strcmp(argv[i], "--programs")) pf_mode = true;
		else if (!strcmp(argv[i], "--printers")) arg_start = "printers:";   /* Vista: the Printers folder, in Explorer */
		else if (!strcmp(argv[i], "--users")) { list_mode = true; list_kind = 1; }
		else if (!strcmp(argv[i], "--devices")) { dm_mode = true; }
		else if (!strcmp(argv[i], "--bluetooth")) { cd_mode = true; cd_kind = 3; }
		else if (!strcmp(argv[i], "--btadd")) { cd_mode = true; cd_kind = 4; }
		else if (!strcmp(argv[i], "--update")) { list_mode = true; list_kind = 4; }
		else if (!strcmp(argv[i], "--firewall")) { list_mode = true; list_kind = 5; }
		else if (!strcmp(argv[i], "--keyboard")) { cd_mode = true; cd_kind = 0; }
		else if (!strcmp(argv[i], "--regional")) { cd_mode = true; cd_kind = 1; }
		else if (!strcmp(argv[i], "--gamectl")) { cd_mode = true; cd_kind = 2; }
		else if (!strcmp(argv[i], "--folderopts")) { cd_mode = true; cd_kind = 5; fo_load(); }
		else if (!strcmp(argv[i], "--power-advanced")) { cd_mode = true; cd_kind = 9; }
		else if (!strcmp(argv[i], "--drvdetails") && i + 1 < argc) { cd_mode = true; cd_kind = 7; snprintf(dp_drv, sizeof dp_drv, "%s", argv[++i]); dd_load(); }
		else if (!strcmp(argv[i], "--drvupdate")) { cd_mode = true; cd_kind = 8; }
		else if (!strcmp(argv[i], "--devprops") && i + 4 < argc) { cd_mode = true; cd_kind = 6; snprintf(dp_name, sizeof dp_name, "%s", argv[i + 1]); snprintf(dp_cat, sizeof dp_cat, "%s", argv[i + 2]); snprintf(dp_icon, sizeof dp_icon, "%s", argv[i + 3]); snprintf(dp_mfr, sizeof dp_mfr, "%s", argv[i + 4]); if (i + 5 < argc) snprintf(dp_loc, sizeof dp_loc, "%s", argv[i + 5]); if (i + 6 < argc) snprintf(dp_slot, sizeof dp_slot, "%s", argv[i + 6]); i += 6; dp_load(); }
		else if (!strcmp(argv[i], "--autostart")) welcome_auto = true;
		else if (!strcmp(argv[i], "--confirm-delete")) { confirm_mode = true; for (i++; i < argc; i++) { if (!strcmp(argv[i], "--permanent")) confirm_perm = true; else if (n_confirm < 4096) confirm_args[n_confirm++] = argv[i]; } }
		else if (!strcmp(argv[i], "--copy-to") && i + 1 < argc) { confirm_mode = true; snprintf(confirm_dest, sizeof confirm_dest, "%s", argv[++i]); for (i++; i < argc; i++) { if (!strcmp(argv[i], "--cut")) confirm_cut = true; else if (n_confirm < 4096) confirm_args[n_confirm++] = argv[i]; } }
		else if (!strcmp(argv[i], "--props") && i + 1 < argc) { props_mode = true; snprintf(props_arg, sizeof props_arg, "%s", argv[++i]); }
		else if (!strcmp(argv[i], "--name") && i + 1 < argc) snprintf(ch_name, sizeof ch_name, "%s", argv[++i]);
		else if (!strcmp(argv[i], "--title") && i + 1 < argc) snprintf(ch_title, sizeof ch_title, "%s", argv[++i]);
		else if (!strcmp(argv[i], "--filter") && i + 1 < argc) { const char *f = argv[++i]; ch_pats = g_strsplit(f, ";", -1); snprintf(ch_filter_label, sizeof ch_filter_label, "%s", f); }
		else if (!strcmp(argv[i], "--filter-label") && i + 1 < argc) snprintf(ch_filter_label, sizeof ch_filter_label, "%s", argv[++i]);
		else if (argv[i][0] != '-') arg_start = argv[i];
	}
	if (welcome_auto) { wc_load(); if (!wc_startup) return 0; }          /* started at login: only when "Run at startup" is on */
	if (chooser) { det_pane = false; prev_pane = false; if (chooser == 2) { focus = F_NAME; tf_select_base(ch_name); } }   /* Vista opens Save with the name selected, not the extension */
	const char *start = arg_start ? arg_start : (g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS) && access(g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS), R_OK) == 0 ? g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS) : g_get_home_dir());
	if (!nav_to(start, true) && !nav_to(g_get_home_dir(), true)) nav_to("/", true);
	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);
	G.surface = wl_compositor_create_surface(G.compositor);
	G.xsurf = xdg_wm_base_get_xdg_surface(G.wm, G.surface);
	xdg_surface_add_listener(G.xsurf, &xs_listener, NULL);
	G.top = xdg_surface_get_toplevel(G.xsurf);
	xdg_toplevel_add_listener(G.top, &top_listener, NULL);
	xdg_toplevel_set_app_id(G.top, "wayhorn-explorer");
	if (props_mode) { xdg_toplevel_set_min_size(G.top, PW_W, PW_H); xdg_toplevel_set_max_size(G.top, PW_W, PW_H); xdg_toplevel_set_app_id(G.top, "wayhorn-properties"); G.w = PW_W; G.h = PW_H; }
	else xdg_toplevel_set_min_size(G.top, 520, 360);
	set_title();
	if (system_mode) { load_sysinfo(); xdg_toplevel_set_title(G.top, "System"); }
	static const char *ltitle[9] = { "Printers", "User Accounts", "Device Manager", "Bluetooth Devices", "Windows Update", "Windows Firewall", "Keyboard", "Regional and Language Options", "Game Controllers" };
	if (list_mode) { if (list_kind == 5) { list_load(); } else if (list_kind == 4) { list_busy = false; n_litems = 0; } else if (list_kind >= 2) { list_busy = true; list_pending = true; } else list_load(); xdg_toplevel_set_title(G.top, ltitle[list_kind]); xdg_toplevel_set_app_id(G.top, "wayhorn-controlpanel"); G.w = list_kind == 5 ? 738 : 779; G.h = list_kind == 5 ? 566 : 560; if (list_kind == 5) xdg_toplevel_set_app_id(G.top, "wayhorn-firewall"); }
	if (pf_mode) { pf_load(); xdg_toplevel_set_title(G.top, "Programs and Features"); xdg_toplevel_set_app_id(G.top, "wayhorn-controlpanel"); G.w = 779; G.h = 560; }
	if (dfp_mode) { xdg_toplevel_set_title(G.top, "Default Programs"); xdg_toplevel_set_app_id(G.top, "wayhorn-controlpanel"); G.w = 784; G.h = 560; }
	if (ow_mode) { ow_init(); xdg_toplevel_set_title(G.top, "Open With"); xdg_toplevel_set_app_id(G.top, "wayhorn-datetime"); xdg_toplevel_set_min_size(G.top, OW_W, OW_H); xdg_toplevel_set_max_size(G.top, OW_W, OW_H); G.w = OW_W; G.h = OW_H; }
	if (pr_mode) { pr_load(); xdg_toplevel_set_title(G.top, "Problem Reports and Solutions"); xdg_toplevel_set_app_id(G.top, "wayhorn-wizard"); G.w = 784; G.h = 563; }
	if (bnp_mode) { bnp_init(); int h = bnp_height(); xdg_toplevel_set_title(G.top, "Burn a Disc"); xdg_toplevel_set_app_id(G.top, "wayhorn-datetime"); xdg_toplevel_set_min_size(G.top, BNP_W, h); xdg_toplevel_set_max_size(G.top, BNP_W, h); G.w = BNP_W; G.h = h; }
	if (bnw_mode) { bnw_init(); xdg_toplevel_set_title(G.top, "Burn to Disc"); xdg_toplevel_set_app_id(G.top, "wayhorn-wizard"); xdg_toplevel_set_min_size(G.top, BNW_W, BNW_H); xdg_toplevel_set_max_size(G.top, BNW_W, BNW_H); G.w = BNW_W; G.h = BNW_H; }
	if (ap_mode) { ap_page_init(); xdg_toplevel_set_title(G.top, "AutoPlay"); xdg_toplevel_set_app_id(G.top, "wayhorn-controlpanel"); G.w = AP_W; G.h = AP_H; }
	if (srh_mode) { xdg_toplevel_set_title(G.top, "Safely Remove Hardware"); xdg_toplevel_set_app_id(G.top, "wayhorn-datetime"); xdg_toplevel_set_min_size(G.top, SRH_W, SRH_H); xdg_toplevel_set_max_size(G.top, SRH_W, SRH_H); G.w = SRH_W; G.h = SRH_H; }
	if (apd_mode) { int h = apd_height(); xdg_toplevel_set_title(G.top, "AutoPlay"); xdg_toplevel_set_app_id(G.top, "wayhorn-datetime"); xdg_toplevel_set_min_size(G.top, APD_W, h); xdg_toplevel_set_max_size(G.top, APD_W, h); G.w = APD_W; G.h = h; }
	if (power_mode) { xdg_toplevel_set_title(G.top, "Power Options"); xdg_toplevel_set_app_id(G.top, "wayhorn-controlpanel"); G.w = 779; G.h = 560; }
	if (dm_mode) { dm_load(); xdg_toplevel_set_title(G.top, "Device Manager"); xdg_toplevel_set_app_id(G.top, "wayhorn-datetime"); xdg_toplevel_set_min_size(G.top, 400, 300); G.w = 776; G.h = 541; }
	if (cd_mode) { static const char *ct[10] = { "Keyboard Properties", "Regional and Language Options", "Game Controllers", "Bluetooth Devices", "Add Bluetooth Device Wizard", "Folder Options", "Properties", "Driver File Details", "Update Driver Software", "Power Options" }; static const int cw[10] = { 394, 458, 375, 358, 474, 376, 378, 420, 560, 402 }, ch[10] = { 421, 510, 292, 444, 336, 441, 455, 430, 300, 410 };
		if (cd_kind == 6) { static char tt[200]; snprintf(tt, sizeof tt, "%s Properties", dp_name); ct[6] = tt; }
		if (cd_kind == 0) cd_load_kb();
		if (cd_kind == 3) { bt_load(false); bt_ready = true; }
		if (cd_kind == 2) { list_kind = 8; list_load_extra(); } xdg_toplevel_set_title(G.top, ct[cd_kind]); xdg_toplevel_set_app_id(G.top, "wayhorn-datetime"); xdg_toplevel_set_min_size(G.top, cw[cd_kind], ch[cd_kind]); xdg_toplevel_set_max_size(G.top, cw[cd_kind], ch[cd_kind]); G.w = cw[cd_kind]; G.h = ch[cd_kind]; }
	if (dt_mode) { xdg_toplevel_set_title(G.top, "Date and Time"); xdg_toplevel_set_app_id(G.top, "wayhorn-datetime"); xdg_toplevel_set_min_size(G.top, DT_W, DT_H); xdg_toplevel_set_max_size(G.top, DT_W, DT_H); G.w = DT_W; G.h = DT_H; }
	{ const char *ti = dtset_mode ? "Date and Time Settings" : tzset_mode ? "Time Zone Settings" : inetset_mode ? "Internet Time Settings" : NULL;
	  int sw = dtset_mode ? DTS_W : tzset_mode ? TZS_W : ITS_W, sh = dtset_mode ? DTS_H : tzset_mode ? TZS_H : ITS_H;
	  if (ti) { xdg_toplevel_set_title(G.top, ti); xdg_toplevel_set_app_id(G.top, "wayhorn-datetime"); xdg_toplevel_set_min_size(G.top, sw, sh); xdg_toplevel_set_max_size(G.top, sw, sh); G.w = sw; G.h = sh; } }
	if (cp_mode) { xdg_toplevel_set_title(G.top, "Control Panel"); xdg_toplevel_set_app_id(G.top, "wayhorn-controlpanel"); G.w = 779; G.h = 560; }
	if (games_mode && mm_mode) { mm_start(); xdg_toplevel_set_title(G.top, "Memento"); xdg_toplevel_set_app_id(G.top, "wayhorn-memento"); G.w = 900; G.h = 600; }
	else if (games_mode) { gm_load(); xdg_toplevel_set_title(G.top, "Games"); xdg_toplevel_set_app_id(G.top, "wayhorn-games"); G.w = 781; G.h = 560; }
	if (welcome_mode) { load_sysinfo(); wc_load(); xdg_toplevel_set_title(G.top, "Welcome Center"); xdg_toplevel_set_app_id(G.top, "wayhorn-welcome"); G.w = 624; G.h = 533; }
	if (props_mode && (!strncmp(props_arg, "burn:", 5) || !strncmp(props_arg, "nodisc:", 7) || !strncmp(props_arg, "mount:", 6))) {   /* a disc drive */
		dk_mode = true; snprintf(dk_dev, sizeof dk_dev, "%s", strchr(props_arg, ':') + 1); dk_load();
		struct burner *b = bn_find(dk_dev); char tt[160]; snprintf(tt, sizeof tt, "%s (%s) Properties", b ? b->name : "CD Drive", dk_dev);
		xdg_toplevel_set_title(G.top, tt);
	}
	else if (props_mode) { show_props_path(props_arg); char *bn = g_path_get_basename(props_arg); char tt[300]; snprintf(tt, sizeof tt, "%s Properties", bn); xdg_toplevel_set_title(G.top, tt); g_free(bn); }
	if (confirm_mode) G.configured = true; else wl_surface_commit(G.surface);          /* the dialog-only mode never maps a folder window */
	G.running = true;
	if (confirm_mode) confirm_setup();
	wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	/* dispatch Wayland events; the folder watch (inotify) and the file-operation thread wake the loop */
	while (G.running) {
		while (wl_display_prepare_read(G.display) != 0) wl_display_dispatch_pending(G.display);
		wl_display_flush(G.display);
		struct pollfd pf[4] = { { wl_display_get_fd(G.display), POLLIN, 0 }, { in_fd, POLLIN, 0 }, { wake_fd, POLLIN, 0 }, { wu_fd, POLLIN, 0 } };
		int timeout = (list_pending && !dirty) ? 100 : dirty ? (frame_wait ? 50 : 0) : reload_pending ? 120 : (job || xj || mm_busy()) ? 100 : brw_pid ? 150 : (dlg.kind == D_EXTRACT || dlg.kind == D_PASSWORD) ? 400 : slide ? 500 : (dt_mode || dtset_mode) ? ms_to_next_second() : (cd_mode && cd_kind == 4) ? 1000 : (dt_job || ua_job || pw_job || bn_child || dfp_child || bnw_busy() || tzset_mode || inetset_mode) ? 250 : (cp_mode && cp_hot_app >= 0) ? 250 : (games_mode && gm_hot >= 0) ? 250 : (folders_open && glyph_fading()) ? 16 : (apd_mode && apd_fading()) ? 16 : (vm_busy || vm_pw_pending()) ? 50 : (computer || srh_mode) ? 500 : -1;
		if (in_fd < 0) pf[1].fd = -1;
		if (rn_due) { long left = rn_due - now_ms(); if (left < 0) left = 0; if (timeout < 0 || left < timeout) timeout = (int)left; }
		int r = poll(pf, 4, timeout);
		if (r > 0 && (pf[0].revents & POLLIN)) { if (wl_display_read_events(G.display) < 0) break; }
		else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		if (r > 0 && (pf[2].revents & POLLIN)) { uint64_t v; if (read(wake_fd, &v, sizeof v) < 0) { } redraw(); }   /* a thumbnail arrived, or the file operation moved on */
		if (r > 0 && wu_fd >= 0 && (pf[3].revents & (POLLIN | POLLHUP))) { wu_read(); redraw(); }   /* Windows Update's check */
		if (rn_due && now_ms() >= rn_due) {                            /* the click on the name was not the first half of a double-click */
			rn_due = 0;
			if (rn_idx < 0 && rn_due_row >= 0 && rn_due_row < n_vis && only_selected() == &ents[vis[rn_due_row]] && !DW.surf && !n_pops) { rename_begin(); redraw(); }
		}
		if (job) { job_tick(); redraw(); }
		if (xj || brw_pid || dlg.kind == D_EXTRACT || dlg.kind == D_PASSWORD) { xj_tick(); redraw(); }
		if (list_pending && !dirty && !frame_wait) { list_pending = false; list_load(); list_busy = false; redraw(); }
		if (cd_mode && cd_kind == 4) { bt_poll(); redraw(); }
		if (dt_mode || dtset_mode || tzset_mode || inetset_mode) {        /* the clocks tick once a second, as Vista's do (redrawing every frame cost a whole core) */
			static time_t dt_shown; time_t t = time(NULL); if (t != dt_shown && !dirty) { dt_shown = t; redraw(); } }
		if (dt_job_poll()) { dt_job_done(); redraw(); }                  /* a pkexec change has finished */
		if (ua_job) { ua_tick(); redraw(); }
		if (pw_job) { pw_tick(); redraw(); }
		if (bn_child) { bn_tick(); redraw(); }
		if (bn_probe_done) { bn_probe_done = 0; bn_when = 0; if (computer) load_dir(true); redraw(); }   /* a blank disc's real size came */
		if (mm_mode && mm_poll()) { set_title(); redraw(); }                  /* Memento: the disk was opened (or could not be) */
		if (dfp_child) { dfp_tick(); redraw(); }
		if (bnw_busy()) { bnw_tick(); redraw(); }
		if (cp_mode && cp_hot_app >= 0 && !dirty) redraw();
		if (games_mode && gm_hot >= 0 && !dirty && now_ms() - gm_hot_since < 1200) redraw();
		if (apd_mode && apd_fading() && !dirty) redraw();
		vm_tick();                                                        /* GIO: drives coming and going, mounts and ejects finishing */                 /* AutoPlay: the hover glass is fading */
		if (slide && now_ms() >= slide_next) { slide_step(1); redraw(); }
		if (r > 0 && in_fd >= 0 && (pf[1].revents & POLLIN)) {
			char tmp[4096];
			while (read(in_fd, tmp, sizeof tmp) > 0) {}
			reload_pending = true; reload_at = now_ms() + 100;
		}
		if (reload_pending && !confirm_mode && now_ms() >= reload_at) { reload_pending = false; load_dir(true); redraw(); }
		if (confirm_mode && confirm_started && !dlg.kind && !job) G.running = false;
		if (confirm_mode && !n_ents && !confirm_dest[0]) G.running = false;
		if (confirm_mode && confirm_dest[0] && !n_confirm) G.running = false;
		{ static long painted_at; long now = now_ms();
		  if (dirty && (!frame_wait || now - painted_at > 250)) { dirty = false; painted_at = now; paint(); } }
	}
	if (bnp_mode && !bnp_ok) return 1;                         /* Burn a Disc cancelled: the drive stays closed */
	if (chooser && !ch_accepted) return 1;                    /* cancelled: the caller sees a non-zero exit */
	return 0;
}
