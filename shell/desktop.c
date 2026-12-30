/* wayhorn-desktop: the desktop icons. A transparent background-layer surface that fills the
 * usable area (so it never sits under the taskbar or sidebar) and draws Vista's default
 * icons (user folder, Computer, Network, Recycle Bin, Control Panel) followed by whatever
 * is in ~/Desktop. Click selects, double-click opens. */
#define _GNU_SOURCE
#include <cairo.h>
#include <sys/inotify.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <pthread.h>
#include "newitems.h"
#include "overlay.h"
#include "thumbs.h"
#include "ui.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#define MARGIN   0       /* Vista: the first cell is at the screen's corner */
#define ICON_TOP 2       /* the picture 2 px below the cell's top, the name 3 px under it, 15 px lines (the VM) */
static int cell_w = 78, cell_h = 92, icon_sz = 48;   /* Medium Icons; see apply_view_mode() */
#define MAX_ITEMS 96

struct item {
	char label[160];
	char *cmd;
	char icon[600];        /* a theme icon name or a path (tried first) */
	char fallback[600];    /* the extracted imageres.dll icon, used when the theme has none */
	double x, y;           /* top-left of the icon cell, in surface pixels (free placement) */
	bool placed;
	bool wh_only;       /* built-ins and generic file/folder icons: Vista theme, then fallback (never other themes) */
	char path[1100];       /* ~/Desktop entries: the file itself (empty for the built-in icons) */
	bool is_dir;
	bool is_link;          /* a launcher (.desktop) or a symbolic link: Vista draws its shortcut arrow on the icon */
	long long size;        /* for Sort By */
	time_t mtime;
};

static struct item items[MAX_ITEMS];
static int n_items, rows_per_col = 1;
static bool slots_dirty = true;
static int hover = -1, selected = -1;
static bool multi[MAX_ITEMS];                 /* the selected icons (a click selects one, a rubber band selects several) */
static bool banding;                          /* dragging a selection rectangle over the empty desktop */
static double band_x0, band_y0, band_x1, band_y1;
static int n_multi(void) { int n = 0; for (int i = 0; i < MAX_ITEMS; i++) if (multi[i]) n++; return n; }
static int rn_item = -1, rn_cur, rn_anchor; static char rn_buf[256];          /* the name being edited under an icon */
static int64_t hover_since;
static char ta_buf[48]; static int64_t ta_ms;                                  /* typing a name jumps to it */
static bool secondary;
static double mouse_x, mouse_y;
static bool os_drag;                                               /* the drag is a real Wayland drag, so other applications can take the files */
static int rename_pending = -1;                                   /* a slow second click: the name is edited when the button is released without a drag */
static int last_click_item = -1;
static int press_item = -1;
static double press_x, press_y, drag_x, drag_y, grab_dx, grab_dy;
static bool dragging;
static int64_t last_click_ms;

/* ---------- the context menu: Vista's look (measured on a real Vista), with submenus ---------- */
#define MENU_ROW   22
#define MENU_SEP   8       /* extra height of a separator */
#define MENU_GUT   30      /* icon / check column */
#define MENU_PAD_R 54
enum { SUB_NONE, SUB_VIEW, SUB_SORT, SUB_NEW, SUB_SENDTO, SUB_OPENWITH };
struct mrow {
	const char *label;
	int action;
	bool sep_before, disabled, bold;
	int sub;                 /* opens a submenu */
	int mark;                /* 0 none, 1 check, 2 radio */
	bool on;
	const char *icon;        /* file under the assets' icons/ directory */
};
enum { A_NONE, A_REFRESH, A_NEW_FOLDER, A_NEW_TEXT, A_PERSONALIZE, A_OPEN, A_DELETE,
	A_VIEW_LARGE, A_VIEW_MEDIUM, A_VIEW_CLASSIC, A_AUTO_ARRANGE, A_ALIGN_GRID, A_SHOW_ICONS,
	A_SORT_NAME, A_SORT_SIZE, A_SORT_TYPE, A_SORT_DATE, A_MANAGE, A_PROPS, A_EMPTY_BIN, A_DREAM, A_NEXTBG,
	A_SEND0, A_SEND1, A_SEND2, A_SEND3, A_SEND4, A_SEND5, A_SEND6, A_SEND7, A_PASTE, A_EXPLORE, A_COPY, A_CUT, A_SHORTCUT, A_RENAME, A_ITEM_PROPS, A_BIN_PROPS,
	A_SHOW_USER, A_SHOW_COMPUTER, A_SHOW_NETWORK, A_SHOW_BIN, A_SHOW_CPANEL, A_SHOW_FILES, A_CMDHERE, A_PASTE_LINK, A_OW_CHOOSE, A_OW0, A_OW7 = A_OW0 + 7, A_NEWBASE };      /* A_NEWBASE + i: new_items[i] */
static struct mrow mrows[2][16];
static int mcount[2], mhover[2] = { -1, -1 }, msub_row = -1, menu_for = -1;
static double mxp[2], myp[2], mwid[2];
static bool menu_open;
static int surf_w, surf_h;

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sort_items(void);

/* Folder Options > "Hide extensions for known file types" (Explorer's ~/.config/wayhorn/explorer.ini hide_ext, on by default):
   a file's label without its extension when the name gives a sure type, as Explorer shows it (launchers keep their own names) */
static const char *shown_label(const struct item *it) {
	if (!it->path[0] || it->is_dir || g_str_has_suffix(it->path, ".desktop")) return it->label;
	static int hide = -1; static time_t when;
	if (hide < 0 || time(NULL) - when > 2) {                  /* the option can change while the desktop runs */
		hide = 1; when = time(NULL);
		char p[600], l[128]; snprintf(p, sizeof p, "%s/wayhorn/explorer.ini", g_get_user_config_dir());
		FILE *f = fopen(p, "r"); while (f && fgets(l, sizeof l, f)) if (!strncmp(l, "hide_ext=", 9)) hide = atoi(l + 9) != 0;
		if (f) fclose(f);
	}
	const char *dot = strrchr(it->label, '.');
	if (!hide || !dot || dot == it->label || !dot[1]) return it->label;
	gboolean unc = TRUE; char *ct = g_content_type_guess(it->label, NULL, 0, &unc);
	bool known = ct && strcmp(ct, "application/octet-stream") && !g_content_type_is_unknown(ct); (void)unc;   /* any registered extension */
	g_free(ct);
	if (!known) return it->label;
	static char buf[4][256]; static int b; b = (b + 1) % 4;
	snprintf(buf[b], sizeof buf[b], "%.*s", (int)(dot - it->label), it->label);
	return buf[b];
}

static void free_items(void) {
	for (int i = 0; i < n_items; i++) free(items[i].cmd);
	n_items = 0;
}

static void add_item(const char *label, const char *cmd, const char *icon, const char *fallback, const char *path, bool wh_only) {
	if (n_items >= MAX_ITEMS) return;
	struct item *it = &items[n_items++];
	snprintf(it->label, sizeof it->label, "%s", label);
	it->cmd = strdup(cmd);
	snprintf(it->icon, sizeof it->icon, "%s", icon);
	snprintf(it->fallback, sizeof it->fallback, "%s", fallback ? fallback : "");
	snprintf(it->path, sizeof it->path, "%s", path ? path : "");
	it->wh_only = wh_only;
	{ struct stat ls; it->is_link = it->path[0] && (g_str_has_suffix(it->path, ".desktop") || (lstat(it->path, &ls) == 0 && S_ISLNK(ls.st_mode))); }
}

/* With a Vista icon theme installed its freedesktop-named icons are used; the icons extracted
 * from imageres.dll cover whatever the theme lacks (or everything, with no theme). */
static void add_builtin(const char *label, const char *cmd, const char *theme_name, const char *icon_file) {
	char png[700];
	char rel[80]; snprintf(rel, sizeof rel, "icons/%s", icon_file); ui_asset(rel, png, sizeof png);
	bool own = strncmp(png, ui_assets_dir(), strlen(ui_assets_dir())) != 0;      /* a Longhorn theme's own icon goes before the icon theme's */
	if (!own && !strcmp(label, "Control Panel")) {                        /* Vista's blue panel (icons/control-panel.png is another icon of Vista's, a cogwheel) */
		char pan[700]; ui_asset("start/frame_cpanel.png", pan, sizeof pan);
		if (access(pan, R_OK) == 0) { add_item(label, cmd, pan, pan, NULL, true); return; }
	}
	add_item(label, cmd, own ? png : theme_name, png, NULL, true);
}

/* names as Windows orders them: capitals like small letters, "file 2" before "file 10" */
static int name_order(const char *a, const char *b) {
	char *x = g_utf8_casefold(a, -1), *y = g_utf8_casefold(b, -1), *p = g_utf8_collate_key_for_filename(x, -1), *q = g_utf8_collate_key_for_filename(y, -1);
	int c = strcmp(p, q); g_free(x); g_free(y); g_free(p); g_free(q);
	return c ? c : strcmp(a, b);
}
static int cmp_names(const void *a, const void *b) { return name_order(*(char *const *)a, *(char *const *)b); }

/* "Exec=foo %U --bar" -> "foo  --bar" */
static char *clean_exec(const char *exec) {
	GString *s = g_string_new(NULL);
	for (const char *p = exec; *p; p++) {
		if (*p == '%' && p[1]) { if (p[1] == '%') g_string_append_c(s, '%'); p++; continue; }
		g_string_append_c(s, *p);
	}
	return g_string_free(s, FALSE);
}

/* ---------- thumbnails: pictures, videos and documents on the desktop show their picture (made on a worker thread, kept by path + date) ---------- */
struct dth { char path[1100]; time_t mtime; cairo_surface_t *s; int state; bool film; };      /* state: 0 being made, 1 ready, 2 none (not a picture) */
static struct dth dth[96]; static int n_dth, dth_rr; static int dq[96], dq_n;
static pthread_mutex_t dmx = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t dcv = PTHREAD_COND_INITIALIZER;
static volatile int dth_ready; static bool dth_up;
static void *dth_worker(void *arg) {
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&dmx);
		while (!dq_n) pthread_cond_wait(&dcv, &dmx);
		int i = dq[--dq_n]; char path[1100]; time_t mt = dth[i].mtime; snprintf(path, sizeof path, "%s", dth[i].path);
		pthread_mutex_unlock(&dmx);
		cairo_surface_t *sf = NULL; bool film = false;
		char *ct = g_content_type_guess(path, NULL, 0, NULL);
		if (ct && vt_thumb_can(ct)) {
			film = g_str_has_prefix(ct, "video/");
			GdkPixbuf *pb = vt_thumb_make(path, ct, mt, 256);
			if (pb) { sf = vt_surface_from_pixbuf(pb); g_object_unref(pb); }
		}
		g_free(ct);
		pthread_mutex_lock(&dmx);
		dth[i].s = sf; dth[i].film = film; dth[i].state = sf ? 1 : 2;
		pthread_mutex_unlock(&dmx);
		dth_ready = 1;                                                /* the one-second tick redraws */
	}
	return NULL;
}
static cairo_surface_t *dth_get(const char *path, time_t mtime, bool *film) {
	cairo_surface_t *ret = NULL;
	pthread_mutex_lock(&dmx);
	int slot = -1;
	for (int i = 0; i < n_dth; i++) if (!strcmp(dth[i].path, path)) { slot = i; break; }
	if (slot >= 0 && dth[slot].mtime == mtime) { if (dth[slot].state == 1) { ret = dth[slot].s; *film = dth[slot].film; } pthread_mutex_unlock(&dmx); return ret; }
	if (slot >= 0) { if (dth[slot].state == 0) { pthread_mutex_unlock(&dmx); return NULL; } if (dth[slot].s) cairo_surface_destroy(dth[slot].s); }      /* the file changed: make it again */
	else if (n_dth < 96) slot = n_dth++;
	else { for (int k = 0; k < 96; k++) { int c = (dth_rr + k) % 96; if (dth[c].state != 0) { slot = c; dth_rr = c + 1; if (dth[c].s) cairo_surface_destroy(dth[c].s); break; } } }
	if (slot < 0) { pthread_mutex_unlock(&dmx); return NULL; }
	snprintf(dth[slot].path, sizeof dth[slot].path, "%s", path); dth[slot].mtime = mtime; dth[slot].s = NULL; dth[slot].state = 0; dth[slot].film = false;
	dq[dq_n++] = slot;
	if (!dth_up) { dth_up = true; pthread_t t; pthread_create(&t, NULL, dth_worker, NULL); pthread_detach(t); }
	pthread_cond_signal(&dcv);
	pthread_mutex_unlock(&dmx);
	return NULL;
}

/* the same families as Explorer's icon_for_type() (explorer.c), drawn with the same imageres.dll icons */
static const char *type_kind(const char *ct) {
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

static void scan_desktop_dir(void) {
	const char *home = getenv("HOME");
	if (!home) return;
	char dir[512];
	snprintf(dir, sizeof dir, "%s/Desktop", home);
	DIR *d = opendir(dir);
	if (!d) return;
	char *names[MAX_ITEMS];
	int n = 0;
	struct dirent *e;
	while ((e = readdir(d)) && n < MAX_ITEMS) {
		if (e->d_name[0] == '.') continue;
		names[n++] = strdup(e->d_name);
	}
	closedir(d);
	qsort(names, n, sizeof *names, cmp_names);
	for (int pass = 0; pass < 2; pass++) { /* folders first, then files */
		for (int i = 0; i < n; i++) {
			char path[1100];
			snprintf(path, sizeof path, "%s/%s", dir, names[i]);
			struct stat st;
			if (stat(path, &st) != 0) continue;
			bool isdir = S_ISDIR(st.st_mode);
			if (isdir != (pass == 0)) continue;
			char *quoted = g_shell_quote(path);
			char cmd[1300];
			char icon[600];
			char label[160];
			snprintf(label, sizeof label, "%s", names[i]);
			if (isdir) snprintf(cmd, sizeof cmd, "wayhorn-explorer %s || xdg-open %s", quoted, quoted);   /* a folder opens in Explorer itself, as Computer and the Recycle Bin do */
			else snprintf(cmd, sizeof cmd, "xdg-open %s", quoted);
			char png[600];
			ui_asset(isdir ? "icons/folder.png" : "icons/file.png", png, sizeof png);
			bool own = strncmp(png, ui_assets_dir(), strlen(ui_assets_dir())) != 0;
			snprintf(icon, sizeof icon, "%s", own ? png : isdir ? "folder" : "text-x-generic");
			if (!isdir) {                                                  /* a file shows its type, as in Explorer: text, picture, archive... */
				char *ct = g_content_type_guess(path, NULL, 0, NULL);
				const char *kind = type_kind(ct);
				char p2[600], rel[80]; snprintf(rel, sizeof rel, own ? "explorer/%s_48.png" : "explorer/%s_256.png", kind); ui_asset(rel, p2, sizeof p2);
				if (access(p2, R_OK) == 0) { snprintf(png, sizeof png, "%s", p2); snprintf(icon, sizeof icon, "wayhorn-%s", kind); }   /* no theme name: the Vista icon itself */
				g_free(ct);
			}
			bool generic = true;
			g_free(quoted);
			size_t len = strlen(names[i]);
			if (len > 8 && !strcmp(names[i] + len - 8, ".desktop")) {
				GKeyFile *kf = g_key_file_new();
				if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
					if (g_key_file_get_boolean(kf, "Desktop Entry", "Hidden", NULL)) { g_key_file_free(kf); continue; }
					char *nm = g_key_file_get_locale_string(kf, "Desktop Entry", "Name", NULL, NULL);
					char *ic = g_key_file_get_string(kf, "Desktop Entry", "Icon", NULL);
					char *ex = g_key_file_get_string(kf, "Desktop Entry", "Exec", NULL);
					if (nm) snprintf(label, sizeof label, "%s", nm);
					else snprintf(label, sizeof label, "%.*s", (int)(len - 8), names[i]);
					generic = false;
					if (ic) snprintf(icon, sizeof icon, "%s", ic);
					else snprintf(icon, sizeof icon, "application-x-executable");
					char *wd = g_key_file_get_string(kf, "Desktop Entry", "Path", NULL);
					if (ex) {
						char *c = clean_exec(ex);
						if (wd && *wd) { char *q = g_shell_quote(wd); snprintf(cmd, sizeof cmd, "cd %s && %s", q, c); g_free(q); }   /* the launcher's working directory */
						else snprintf(cmd, sizeof cmd, "%s", c);
						g_free(c);
					}
					g_free(wd);
					g_free(nm); g_free(ic); g_free(ex);
				}
				g_key_file_free(kf);
			}
			int before = n_items;
			add_item(label, cmd, icon, png, path, generic);
			if (n_items > before) { items[before].is_dir = isdir; items[before].size = st.st_size; items[before].mtime = st.st_mtime; }
		}
	}
	for (int i = 0; i < n; i++) free(names[i]);
}

/* does the trash hold anything? (freedesktop trash: $XDG_DATA_HOME/Trash/files) */
static bool trash_full(void) {
	const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	char dir[600];
	if (xdg && *xdg) snprintf(dir, sizeof dir, "%s/Trash/files", xdg);
	else snprintf(dir, sizeof dir, "%s/.local/share/Trash/files", home ? home : ".");
	DIR *d = opendir(dir);
	if (!d) return false;
	struct dirent *e;
	bool full = false;
	while ((e = readdir(d))) if (e->d_name[0] != '.') { full = true; break; }
	closedir(d);
	return full;
}

/* Vista's "Change desktop icons": which of the system icons are on the desktop. ~/.config/wayhorn/desktop-builtin lists
 * them (user computer network recycle control); with no file only the Recycle Bin is shown. */
enum { BI_USER, BI_COMPUTER, BI_NETWORK, BI_BIN, BI_CPANEL, BI_FILES, N_BI };   /* BI_FILES: what is in ~/Desktop */
static const char *bi_id[N_BI] = { "user", "computer", "network", "recycle", "control", "files" };
static bool bi_on[N_BI];

static void bi_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/desktop-builtin", home ? home : ".");
}
static void bi_load(void) {
	char p[600], line[64];
	bi_path(p, sizeof p);
	for (int i = 0; i < N_BI; i++) bi_on[i] = i == BI_BIN || i == BI_FILES;
	FILE *f = fopen(p, "r");
	if (!f) return;
	for (int i = 0; i < N_BI; i++) bi_on[i] = false;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		for (int i = 0; i < N_BI; i++) if (!strcmp(line, bi_id[i])) bi_on[i] = true;
	}
	fclose(f);
}
static void bi_save(void) {
	char p[600], dir[600], parent[600];
	bi_path(p, sizeof p);
	snprintf(dir, sizeof dir, "%s", p); *strrchr(dir, '/') = 0;
	snprintf(parent, sizeof parent, "%s", dir); *strrchr(parent, '/') = 0;
	mkdir(parent, 0755); mkdir(dir, 0755);
	FILE *f = fopen(p, "w");
	if (!f) return;
	for (int i = 0; i < N_BI; i++) if (bi_on[i]) fprintf(f, "%s\n", bi_id[i]);
	fclose(f);
}

static void rescan(void) {
	free_items();
	const char *user = getenv("USER");
	if (bi_on[BI_USER]) add_builtin(user ? user : "Files", "wayhorn-explorer ~ || xdg-open ~", "user-home", "folder.png");
	if (bi_on[BI_COMPUTER]) add_builtin("Computer", "wayhorn-explorer computer: || xdg-open /", "computer", "computer.png");
	if (bi_on[BI_NETWORK]) add_builtin("Network", "wayhorn-explorer computer: || xdg-open network:///", "network-workgroup", "network.png");
	if (bi_on[BI_BIN]) add_builtin("Recycle Bin", "mkdir -p \"${XDG_DATA_HOME:-$HOME/.local/share}/Trash/files\"; wayhorn-explorer \"${XDG_DATA_HOME:-$HOME/.local/share}/Trash/files\" || xdg-open trash:///", trash_full() ? "user-trash-full" : "user-trash", trash_full() ? "recycle-bin-full.png" : "recycle-bin.png");
	if (bi_on[BI_CPANEL]) add_builtin("Control Panel", "wayhorn-explorer --controlpanel || systemsettings || gnome-control-center", "preferences-system", "control-panel.png");
	if (bi_on[BI_FILES]) scan_desktop_dir();
	sort_items();
	if (selected >= n_items) selected = -1;
	if (hover >= n_items) hover = -1;
	slots_dirty = true;
}

/* ---------- geometry ---------- */

/* Icon positions: free placement, in pixels, keyed by label, kept in ~/.config/wayhorn/desktop-icons.
 * (Older versions kept grid cells in desktop-layout; those are converted once.) */
#define MAX_COLS 64
static int cols_avail = 1;   /* columns that fit the surface (used when icons are flowed into free spots) */
struct saved_pos { char key[160]; int x, y; };
static struct saved_pos saved[MAX_ITEMS * 2];
static int n_saved;

static void layout_path(char *out, size_t n, const char *name) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/%s", home ? home : ".", name);
}

static void load_layout(void) {
	char path[600], line[256];
	bool legacy = false;
	layout_path(path, sizeof path, "desktop-icons");
	FILE *f = fopen(path, "r");
	if (!f) { layout_path(path, sizeof path, "desktop-layout"); f = fopen(path, "r"); legacy = true; }
	if (!f) return;
	while (fgets(line, sizeof line, f) && n_saved < (int)(sizeof saved / sizeof *saved)) {
		line[strcspn(line, "\r\n")] = 0;
		char *t2 = strrchr(line, '\t'), *t1 = t2 ? (*t2 = 0, strrchr(line, '\t')) : NULL;
		if (!t1) continue;
		*t1 = 0;
		struct saved_pos *sp = &saved[n_saved++];
		snprintf(sp->key, sizeof sp->key, "%.159s", line);
		int a = atoi(t1 + 1), b = atoi(t2 + 1);
		if (legacy) { sp->x = 6 + a * 78; sp->y = 6 + b * 92; }   /* grid cell -> pixels at Medium Icons */
		else { sp->x = a; sp->y = b; }
	}
	fclose(f);
}

static void save_layout(void) {
	char path[600], dir[600], parent[600];
	layout_path(path, sizeof path, "desktop-icons");
	snprintf(dir, sizeof dir, "%s", path);
	*strrchr(dir, '/') = 0;
	snprintf(parent, sizeof parent, "%s", dir);
	*strrchr(parent, '/') = 0;
	mkdir(parent, 0755); mkdir(dir, 0755);
	FILE *f = fopen(path, "w");
	if (!f) return;
	for (int i = 0; i < n_saved; i++) fprintf(f, "%s\t%d\t%d\n", saved[i].key, saved[i].x, saved[i].y);
	fclose(f);
}

static struct saved_pos *find_saved(const char *key) {
	for (int i = 0; i < n_saved; i++) if (!strcmp(saved[i].key, key)) return &saved[i];
	return NULL;
}

static void remember_pos(const char *key, int x, int y) {
	struct saved_pos *sp = find_saved(key);
	if (!sp && n_saved >= (int)(sizeof saved / sizeof *saved)) {      /* full: forget those that are gone */
		int n = 0;
		for (int k = 0; k < n_saved; k++) { bool here = false; for (int i = 0; i < n_items && !here; i++) here = !strcmp(items[i].label, saved[k].key) || (items[i].path[0] && strrchr(items[i].path, '/') && !strcmp(strrchr(items[i].path, '/') + 1, saved[k].key)); if (here) saved[n++] = saved[k]; }
		n_saved = n;
	}
	if (!sp && n_saved < (int)(sizeof saved / sizeof *saved)) {
		sp = &saved[n_saved++];
		snprintf(sp->key, sizeof sp->key, "%s", key);
	}
	if (sp) { sp->x = x; sp->y = y; }
}

/* ---------- view settings (View / Sort By menus), ~/.config/wayhorn/desktop-view ---------- */

static int view_mode = 1;             /* 0 large, 1 medium, 2 classic icons */
static bool auto_arrange, align_grid = true, show_icons = true;      /* as Vista comes */
static int sort_mode;                 /* 0 none, 1 name, 2 size, 3 type, 4 date modified */

static void set_cells(void) {
	if (view_mode == 0) { icon_sz = 72; cell_w = 100; cell_h = 118; }
	else if (view_mode == 2) { icon_sz = 32; cell_w = 68; cell_h = 76; }
	else { icon_sz = 48; cell_w = 76; cell_h = 100; }                  /* the VM's Medium Icons grid: 76 x 100 */
}

static void apply_view_mode(void) {                          /* other sizes, other cells: every icon keeps its row and column */
	static bool known; int ow = cell_w, oh = cell_h; set_cells();
	if (known && (ow != cell_w || oh != cell_h)) for (int i = 0; i < n_saved; i++) { saved[i].x = (int)((double)saved[i].x * cell_w / ow + 0.5); saved[i].y = (int)((double)saved[i].y * cell_h / oh + 0.5); }
	known = true;
}

static void view_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/desktop-view", home ? home : ".");
}

static void load_view(void) {
	char path[600], line[128];
	view_path(path, sizeof path);
	FILE *f = fopen(path, "r");
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		int v;
		if (sscanf(line, "view=%d", &v) == 1) view_mode = v < 0 || v > 2 ? 1 : v;
		else if (sscanf(line, "auto=%d", &v) == 1) auto_arrange = v;
		else if (sscanf(line, "snap=%d", &v) == 1) align_grid = v;
		else if (sscanf(line, "icons=%d", &v) == 1) show_icons = v;
		else if (sscanf(line, "sort=%d", &v) == 1) sort_mode = v < 0 || v > 4 ? 0 : v;
	}
	fclose(f);
	apply_view_mode();
}

static void save_view(void) {
	char path[600], dir[600], parent[600];
	view_path(path, sizeof path);
	snprintf(dir, sizeof dir, "%s", path);
	*strrchr(dir, '/') = 0;
	snprintf(parent, sizeof parent, "%s", dir);
	*strrchr(parent, '/') = 0;
	mkdir(parent, 0755); mkdir(dir, 0755);
	FILE *f = fopen(path, "w");
	if (!f) return;
	fprintf(f, "view=%d\nauto=%d\nsnap=%d\nicons=%d\nsort=%d\n", view_mode, auto_arrange, align_grid, show_icons, sort_mode);
	fclose(f);
}

static const char *ext_of(const char *path) {   /* of the file, not of the label: a launcher shows its Name ("Unreal Engine 5.4") */
	const char *b = strrchr(path, '/'), *dot = strrchr(b ? b : path, '.');
	return dot ? dot + 1 : "";
}

static int cmp_sort(const void *a, const void *b) {
	const struct item *x = a, *y = b;
	if (x->is_dir != y->is_dir) return x->is_dir ? -1 : 1;               /* folders first, as Windows does */
	switch (sort_mode) {
	case 2: if (x->size != y->size) return x->size < y->size ? -1 : 1; break;
	case 3: { int c = strcasecmp(ext_of(x->path), ext_of(y->path)); if (c) return c; break; }
	case 4: if (x->mtime != y->mtime) return x->mtime > y->mtime ? -1 : 1; break;
	}
	return name_order(x->label, y->label);
}

static void sort_items(void) {              /* the system icons shown (none to five of them) stay first, in their own order */
	int first = 0; while (first < n_items && !items[first].path[0]) first++;
	if (sort_mode && n_items - first > 1) qsort(items + first, n_items - first, sizeof *items, cmp_sort);
}

/* Where each icon sits. No two icons share a place: whoever comes second goes to the nearest free one. Three ways, as in Vista:
 *   free            an icon stays exactly where it was left
 *   Align to Grid   the same, on the cells of the grid
 *   Auto Arrange    the icons follow each other from the top left without gaps; dragging one changes the order
 * Positions are remembered by name (item_key); a new icon takes the first free cell and is remembered too. */
static const char *item_key(int i) {                         /* the name shown; for the second of two icons with the same name, its file's */
	const char *path = items[i].path, *b = strrchr(path, '/');
	if (path[0]) for (int j = 0; j < n_items; j++) if (j != i && !strcmp(items[j].label, items[i].label) && (!items[j].path[0] || strcmp(items[j].path, path) < 0)) return b ? b + 1 : path;
	return items[i].label;
}
static int grid_rows(void) { return rows_per_col < 1 ? 1 : rows_per_col; }
static int cell_of(double v, int cell, int n) { int c = (int)floor((v - MARGIN) / cell + 0.5); return c < 0 ? 0 : c >= n ? n - 1 : c; }
static void into_view(double *x, double *y) {                /* inside the screen, and on the grid when icons are aligned */
	if (align_grid) { *x = MARGIN + cell_of(*x, cell_w, cols_avail) * cell_w; *y = MARGIN + cell_of(*y, cell_h, grid_rows()) * cell_h; return; }
	*x = fmax(0, fmin(*x, surf_w - cell_w)); *y = fmax(0, fmin(*y, surf_h - cell_h));
}
static bool taken(double x, double y) {
	for (int j = 0; j < n_items; j++) if (items[j].placed && fabs(x - items[j].x) < cell_w - 2 && fabs(y - items[j].y) < cell_h - 2) return true;
	return false;
}
static void free_spot(double *x, double *y) {                /* x, y or the nearest place with nobody in it; on a full desktop it stays as it is */
	into_view(x, y); if (!taken(*x, *y)) return;
	double wx = *x, wy = *y, best = 1e18;
	#define TRY(cx, cy) do { double tx = (cx), ty = (cy), d = (tx - wx) * (tx - wx) + (ty - wy) * (ty - wy); if (d < best && tx >= 0 && ty >= 0 && (tx == 0 || tx <= surf_w - cell_w) && (ty == 0 || ty <= surf_h - cell_h) && !taken(tx, ty)) { best = d; *x = tx; *y = ty; } } while (0)
	for (int c = 0; c < cols_avail; c++) for (int r = 0; r < grid_rows(); r++) TRY(MARGIN + c * cell_w, MARGIN + r * cell_h);
	if (!align_grid) {                                       /* right beside the icons that are in the way */
		double xs[2 * MAX_ITEMS + 1], ys[2 * MAX_ITEMS + 1]; int n = 0; xs[n] = wx; ys[n++] = wy;
		for (int j = 0; j < n_items; j++) if (items[j].placed && fabs(items[j].x - wx) < 3 * cell_w && fabs(items[j].y - wy) < 3 * cell_h && n < 40) {
			xs[n] = items[j].x - cell_w; ys[n++] = items[j].y - cell_h; xs[n] = items[j].x + cell_w; ys[n++] = items[j].y + cell_h;
		}
		for (int a = 0; a < n; a++) for (int b = 0; b < n; b++) TRY(xs[a], ys[b]);
	}
	#undef TRY
}
static void put_item(int i, double x, double y) { items[i].x = x; items[i].y = y; items[i].placed = true; }
static bool keep_item(int i) {                               /* true: its place was not the one remembered */
	struct saved_pos *sp = find_saved(item_key(i)); int x = (int)items[i].x, y = (int)items[i].y;
	if (sp && sp->x == x && sp->y == y) return false;
	remember_pos(item_key(i), x, y); return true;
}
static void keep_all(void) { if (secondary) return; for (int i = 0; i < n_items; i++) if (items[i].placed) keep_item(i); save_layout(); }
static void flow(const int *order, int n) {                  /* one after the other, down and then to the right */
	bool changed = false;
	for (int k = 0; k < n; k++) { put_item(order[k], MARGIN + k / grid_rows() * cell_w, MARGIN + k % grid_rows() * cell_h); if (keep_item(order[k])) changed = true; }
	if (changed) save_layout();
}
static void arrange(void) {
	bool changed = false; slots_dirty = false;
	for (int i = 0; i < n_items; i++) items[i].placed = false;
	if (auto_arrange) {                                      /* in the order they were in; the new ones at the end */
		int order[MAX_ITEMS], n = 0; long long key[MAX_ITEMS];
		for (int i = 0; i < n_items; i++) {
			struct saved_pos *sp = find_saved(item_key(i)); long long k = sp ? (long long)floor((double)(sp->x - MARGIN) / cell_w + 0.5) * 100000 + sp->y : 1LL << 60; int a = n++;
			while (a > 0 && key[a - 1] > k) { key[a] = key[a - 1]; order[a] = order[a - 1]; a--; }
			key[a] = k; order[a] = i;
		}
		flow(order, n); return;
	}
	/* those with a place first, in the order they got it: a newcomer gives way */
	for (int k = 0; k < n_saved; k++) for (int i = 0; i < n_items; i++) if (!items[i].placed && !strcmp(item_key(i), saved[k].key)) { double x = saved[k].x, y = saved[k].y; free_spot(&x, &y); put_item(i, x, y); break; }
	int slot = 0;
	for (int i = 0; i < n_items; i++) {
		if (items[i].placed) continue;
		double x, y; do { x = MARGIN + slot / grid_rows() * cell_w; y = MARGIN + slot % grid_rows() * cell_h; slot++; } while (taken(x, y) && slot < 4096);
		put_item(i, x, y); if (keep_item(i)) changed = true;
	}
	if (changed) save_layout();
}
/* the dragged icons (all[], or the only one) are let go: moved by dx, dy; px, py is where the pointer is */
static void drop_items(const bool *moved, double dx, double dy, double px_, double py_) {
	if (auto_arrange) {
		int order[MAX_ITEMS], n = 0, rest[MAX_ITEMS], m = 0, rows = grid_rows();
		#define SLOT(i) (cell_of(items[i].x, cell_w, 4096) * rows + cell_of(items[i].y, cell_h, rows))
		for (int pass = 0; pass < 2; pass++) { int *l = pass ? order : rest, *c = pass ? &n : &m; for (int i = 0; i < n_items; i++) if (moved[i] == (pass == 1)) { int a = (*c)++; while (a > 0 && SLOT(l[a - 1]) > SLOT(i)) { l[a] = l[a - 1]; a--; } l[a] = i; } }
		#undef SLOT
		int row = (int)(py_ / cell_h), at = (int)(fmax(0, px_) / cell_w) * rows + (row < 0 ? 0 : row >= rows ? rows - 1 : row); if (at > m) at = m;
		int all[MAX_ITEMS], k = 0; for (int i = 0; i < at; i++) all[k++] = rest[i];
		for (int i = 0; i < n; i++) all[k++] = order[i];
		for (int i = at; i < m; i++) all[k++] = rest[i];
		flow(all, k);
	} else {
		for (int i = 0; i < n_items; i++) if (moved[i]) items[i].placed = false;
		for (int i = 0; i < n_items; i++) if (moved[i]) { double x = items[i].x + dx, y = items[i].y + dy; free_spot(&x, &y); put_item(i, x, y); }
		keep_all();
	}
	slots_dirty = true;
}

static struct rect cell_rect(int i) {
	return (struct rect){ items[i].x, items[i].y, cell_w, cell_h };
}

static int item_at(double x, double y) {
	if (!show_icons) return -1;
	for (int i = n_items - 1; i >= 0; i--) {     /* the icon drawn last is on top */
		struct rect r = cell_rect(i);
		if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return i;
	}
	return -1;
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

#define LABEL_LINE 15     /* Vista's name lines are 15 px apart */
static PangoLayout *label_layout(cairo_t *cr, const char *text, double w, bool selected_, PangoFontDescription **fdo) {
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(ui_font);
	pango_layout_set_font_description(layout, fd);
	pango_layout_set_width(layout, (int)(w * PANGO_SCALE));
	pango_layout_set_height(layout, selected_ ? -20 : -2); /* two lines, or the whole name when selected */
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
	pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
	pango_layout_set_text(layout, text, -1);
	{ static double nat;                                                /* the font's own line pitch, measured once: the factor scales it */
	  if (nat <= 0) { PangoLayout *t = pango_cairo_create_layout(cr); pango_layout_set_font_description(t, fd); pango_layout_set_text(t, "A\nA", -1);
	    PangoLayoutIter *it = pango_layout_get_iter(t); int b0 = pango_layout_iter_get_baseline(it); pango_layout_iter_next_line(it); int b1 = pango_layout_iter_get_baseline(it);
	    pango_layout_iter_free(it); g_object_unref(t); nat = (b1 - b0) / (double)PANGO_SCALE; if (nat <= 0) nat = LABEL_LINE; }
	  pango_layout_set_line_spacing(layout, (float)(LABEL_LINE / nat)); }
	*fdo = fd;
	return layout;
}
static int label_lines(const char *text, double w, bool selected_) {
	static cairo_surface_t *s; static cairo_t *cr; if (!cr) { s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1); cr = cairo_create(s); }
	PangoFontDescription *fd; PangoLayout *l = label_layout(cr, text, w, selected_, &fd);
	int n = pango_layout_get_line_count(l);
	pango_font_description_free(fd); g_object_unref(l);
	return n < 1 ? 1 : n;
}
/* Vista's desktop item states, measured on the VM against the wallpaper under them: a 1 px outer line, a 1 px inner line
 * and a fill that darkens downwards, 2 px corners. kind 0 hot, 1 selected, 2 selected and hot. */
static void draw_item_box(cairo_t *cr, double x, double y, double w, double h, int kind) {
	static const double k[3][3][3] = {                                 /* outer, inner, fill top; then fill bottom below */
		{ { 100, 200, 243 }, { 245, 250, 255 }, { 225, 245, 255 } },
		{ { 111, 209, 254 }, { 243, 250, 254 }, { 235, 247, 254 } },
		{ { 152, 221, 251 }, { 237, 247, 254 }, { 223, 243, 254 } } };
	static const double bot[3][3] = { { 184, 232, 255 }, { 196, 235, 252 }, { 174, 224, 249 } };
	static const double a_out[3] = { 0.24, 0.70, 0.70 }, a_in[3] = { 0.52, 0.70, 0.70 }, a_fill[3] = { 0.30, 0.70, 0.70 };
	cairo_save(cr);
	rounded(cr, x, y, w, h, 2);                                         /* the outer line */
	cairo_clip(cr);
	cairo_set_source_rgba(cr, k[kind][0][0] / 255, k[kind][0][1] / 255, k[kind][0][2] / 255, a_out[kind]);
	cairo_rectangle(cr, x, y, w, h); cairo_rectangle(cr, x + 1, y + 1, w - 2, h - 2); cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD); cairo_fill(cr);
	cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
	cairo_set_source_rgba(cr, k[kind][1][0] / 255, k[kind][1][1] / 255, k[kind][1][2] / 255, a_in[kind]);
	cairo_rectangle(cr, x + 1, y + 1, w - 2, h - 2); cairo_rectangle(cr, x + 2, y + 2, w - 4, h - 4); cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD); cairo_fill(cr);
	cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y + 2, 0, y + h - 2);
	cairo_pattern_add_color_stop_rgba(g, 0, k[kind][2][0] / 255, k[kind][2][1] / 255, k[kind][2][2] / 255, a_fill[kind]);
	cairo_pattern_add_color_stop_rgba(g, 1, bot[kind][0] / 255, bot[kind][1] / 255, bot[kind][2] / 255, a_fill[kind]);
	cairo_set_source(cr, g); cairo_rectangle(cr, x + 2, y + 2, w - 4, h - 4); cairo_fill(cr);
	cairo_pattern_destroy(g);
	cairo_restore(cr);
}

#include "darken_pale_off.h"               /* the names lie on the wallpaper: white in the dark mode too */
static void draw_label(cairo_t *cr, const char *text, double x, double y, double w, bool selected_) {
	PangoFontDescription *fd; PangoLayout *layout = label_layout(cr, text, w, selected_, &fd);
	for (int d = 1; d <= 2; d++) { /* soft dark glow so white text reads on any wallpaper */
		cairo_set_source_rgba(cr, 0, 0, 0, d == 1 ? 0.85 : 0.30);   /* Vista's shadow is near black right under the strokes (the VM) */
		cairo_move_to(cr, x + d, y + d);
		pango_cairo_show_layout(cr, layout);
	}
	cairo_set_source_rgba(cr, 1, 1, 1, 1);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, layout);
	pango_font_description_free(fd);
	g_object_unref(layout);
}
/* the name being edited, as Vista shows it: the whole name in a box under the icon, on as many lines as it needs */
static double rn_h = 20;                    /* how tall the box is now: a click inside it does not end the editing */
static void rn_draw(cairo_t *cr, double x, double y, double w) {
	PangoLayout *l = pango_cairo_create_layout(cr); PangoFontDescription *fd = pango_font_description_from_string(ui_font);
	pango_layout_set_font_description(l, fd); pango_font_description_free(fd);
	pango_layout_set_width(l, (int)((w - 6) * PANGO_SCALE)); pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR); pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
	pango_layout_set_text(l, rn_buf, -1);
	int ph; pango_layout_get_pixel_size(l, NULL, &ph); rn_h = ph + 4;
	double top = y; if (surf_h > 0 && top + rn_h > surf_h - 2) top = fmax(0, surf_h - 2 - rn_h);          /* the last row of icons: up over the icon rather than under the taskbar */
	bool dk = ui_dark();
	if (dk) cairo_set_source_rgb(cr, 0.13, 0.13, 0.14); else cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_rectangle(cr, x, top, w, rn_h); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.35, 0.45, 0.6); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, top + 0.5, w - 1, rn_h - 1); cairo_stroke(cr);
	double ink = dk ? 0.95 : 0, tx = x + 3, ty = top + 2;
	cairo_set_source_rgb(cr, ink, ink, ink); cairo_move_to(cr, tx, ty); pango_cairo_show_layout(cr, l);
	if (rn_anchor != rn_cur) {
		int lo = rn_anchor < rn_cur ? rn_anchor : rn_cur, hi = rn_anchor < rn_cur ? rn_cur : rn_anchor;
		cairo_save(cr); cairo_new_path(cr);
		PangoLayoutIter *it = pango_layout_get_iter(l);
		do {
			PangoLayoutLine *ln = pango_layout_iter_get_line_readonly(it); int st = ln->start_index, en = st + ln->length, *xr, n; if (hi <= st || lo >= en) continue;
			PangoRectangle lr; pango_layout_iter_get_line_extents(it, NULL, &lr);
			pango_layout_line_get_x_ranges(ln, lo > st ? lo : st, hi < en ? hi : en, &xr, &n);      /* from the layout's left edge */
			for (int k = 0; k < n; k++) cairo_rectangle(cr, tx + xr[2 * k] / (double)PANGO_SCALE, ty + lr.y / (double)PANGO_SCALE, (xr[2 * k + 1] - xr[2 * k]) / (double)PANGO_SCALE, lr.height / (double)PANGO_SCALE);
			g_free(xr);
		} while (pango_layout_iter_next_line(it));
		pango_layout_iter_free(it);
		cairo_clip(cr); ui_set_highlight(cr); cairo_paint(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_move_to(cr, tx, ty); pango_cairo_show_layout(cr, l); cairo_restore(cr);
	} else {
		PangoRectangle c; pango_layout_get_cursor_pos(l, rn_cur, &c, NULL);
		cairo_set_source_rgb(cr, ink, ink, ink); cairo_rectangle(cr, floor(tx + c.x / (double)PANGO_SCALE), ty + c.y / (double)PANGO_SCALE, 1, c.height / (double)PANGO_SCALE); cairo_fill(cr);
	}
	g_object_unref(l);
}
#include "darken_pale_on.h"

static double mlevel_h(int lv) {
	double h = 6;
	for (int i = 0; i < mcount[lv]; i++) h += MENU_ROW + (mrows[lv][i].sep_before ? MENU_SEP : 0);
	return h;
}

static double mrow_y(int lv, int idx) {
	double y = myp[lv] + 3;
	for (int i = 0; i < idx; i++) y += MENU_ROW + (mrows[lv][i].sep_before ? MENU_SEP : 0);
	if (mrows[lv][idx].sep_before) y += MENU_SEP;
	return y;
}

static void mlevel_measure(int lv) {
	int maxw = 0;
	for (int i = 0; i < mcount[lv]; i++) {
		char plainl[160]; int w = ui_text_width(mrows[lv][i].bold ? ui_font_bold : ui_font, ui_strip_mn(mrows[lv][i].label, plainl, sizeof plainl));
		if (w > maxw) maxw = w;
	}
	mwid[lv] = MENU_GUT + 5 + maxw + MENU_PAD_R;
	if (mwid[lv] < 165) mwid[lv] = 165;
}

static void draw_check(cairo_t *cr, double cx, double cy, bool radio) {
	/* a pale rounded box with the mark in it, in the icon column */
	double bx = cx - 11, by = cy - 10;
	if (ui_classic()) dk_text_src(cr, 0, 0, 0);      /* classic: the bare black mark */
	else {
	rounded(cr, bx + 0.5, by + 0.5, 22, 20, 3);
	cairo_set_source_rgb(cr, 0.88, 0.93, 0.99);
	cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.68, 0.80, 0.94);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	dk_text_src(cr, 0.10, 0.12, 0.48);
	}
	if (radio) {
		cairo_new_path(cr);
		cairo_arc(cr, cx, cy, 3.6, 0, 2 * M_PI);
		cairo_fill(cr);
	} else {
		cairo_set_line_width(cr, 2);
		cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
		cairo_new_path(cr);
		cairo_move_to(cr, cx - 4.5, cy + 0.5); cairo_line_to(cr, cx - 1.5, cy + 3.8); cairo_line_to(cr, cx + 4.8, cy - 4);
		cairo_stroke(cr);
	}
}

static void draw_mlevel(cairo_t *cr, int lv) {
	double x = mxp[lv], y0 = myp[lv], w = mwid[lv], h = mlevel_h(lv);
	bool xc = ui_classic();
	if (xc) { ui_classic_edge(cr, x, y0, w, h, 0, true); goto rows; }    /* classic (the VM): raised face, no shadow, no gutter */
	for (int i = 4; i >= 1 && ui_menu_shadows(); i--) { /* soft drop shadow (Effects: "Show shadows under menus") */
		cairo_new_path(cr);
		cairo_rectangle(cr, x + 1 + i, y0 + 1 + i, w, h);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.05);
		cairo_fill(cr);
	}
	cairo_new_path(cr);
	cairo_rectangle(cr, x, y0, w, h);
	cairo_set_source_rgb(cr, 0.50, 0.50, 0.52);
	cairo_fill(cr);
	cairo_rectangle(cr, x + 1, y0 + 1, w - 2, h - 2);
	cairo_set_source_rgb(cr, 0.99, 0.99, 0.99);
	cairo_fill(cr);
	cairo_rectangle(cr, x + 2, y0 + 2, w - 4, h - 4);
	cairo_set_source_rgb(cr, 0.941, 0.941, 0.941);
	cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.80, 0.80, 0.80);       /* the line between the icon column and the labels */
	cairo_rectangle(cr, x + MENU_GUT, y0 + 2, 1, h - 4);
	cairo_fill(cr);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_rectangle(cr, x + MENU_GUT + 1, y0 + 2, 1, h - 4);
	cairo_fill(cr);
	rows:
	for (int i = 0; i < mcount[lv]; i++) {
		struct mrow *r = &mrows[lv][i];
		double y = mrow_y(lv, i);
		if (r->sep_before) {
			double sx = xc ? x + 4 : x + MENU_GUT + 4, sw = xc ? w - 8 : w - MENU_GUT - 8;
			if (xc) cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); else cairo_set_source_rgb(cr, 0.84, 0.84, 0.84);
			cairo_new_path(cr);
			cairo_rectangle(cr, sx, y - MENU_SEP / 2.0, sw, 1);
			cairo_fill(cr);
			cairo_set_source_rgb(cr, 1, 1, 1);
			cairo_rectangle(cr, sx, y - MENU_SEP / 2.0 + 1, sw, 1);
			cairo_fill(cr);
		}
		bool hot = !r->disabled && (i == mhover[lv] || (lv == 0 && i == msub_row && mcount[1]));
		if (hot && xc) { ui_set_highlight(cr); cairo_rectangle(cr, x + 3, y, w - 6, MENU_ROW); cairo_fill(cr); }
		else if (hot) {
			rounded(cr, x + 3.5, y + 0.5, w - 7, MENU_ROW - 1, 3);
			cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + MENU_ROW);
			cairo_pattern_add_color_stop_rgb(g, 0, 0.93, 0.97, 1.0);
			cairo_pattern_add_color_stop_rgb(g, 0.5, 0.86, 0.93, 0.99);
			cairo_pattern_add_color_stop_rgb(g, 1, 0.80, 0.90, 0.99);
			cairo_set_source(cr, g);
			cairo_fill_preserve(cr);
			cairo_pattern_destroy(g);
			cairo_set_source_rgb(cr, 0.66, 0.80, 0.93);
			cairo_set_line_width(cr, 1);
			cairo_stroke(cr);
			rounded(cr, x + 4.5, y + 1.5, w - 9, MENU_ROW - 3, 2);
			cairo_set_source_rgba(cr, 1, 1, 1, 0.7);
			cairo_stroke(cr);
		}
		if (r->mark && r->on) draw_check(cr, xc ? x + 11 : x + MENU_GUT / 2.0 + 0.5, y + MENU_ROW / 2.0, r->mark == 2);
		if (r->icon) {
			char path[700];
			snprintf(path, sizeof path, "%s/icons/%s", ui_assets_dir(), r->icon);
			cairo_surface_t *ic = !strncmp(r->icon, "app:", 4) ? ui_icon_or_app(r->icon + 4, 16) : ui_icon(path, 16);   /* app: an application's own icon */
			if (ic) { cairo_set_source_surface(cr, ic, xc ? x + 3 : x + 7, y + (MENU_ROW - 16) / 2.0); cairo_paint(cr); }
		}
		double g = r->disabled ? 0.58 : 0;
		double tx = xc ? x + 20 : x + MENU_GUT + 5;                 /* classic: the labels 20 px in (the VM) */
		if (xc) { g = hot ? 1 : r->disabled ? 0.5 : 0; if (r->disabled) ui_text_mn(cr, r->bold ? ui_font_bold : ui_font, r->label, tx + 1, y + 4, w - MENU_GUT - 10, 0, 1, 1, 1, 1, false); }   /* classic: embossed when disabled */
		ui_text_mn(cr, r->bold ? ui_font_bold : ui_font, r->label, tx, y + 3, w - MENU_GUT - 10, 0, g, g, g, 1, false);
		if (r->sub) {
			if (xc) cairo_set_source_rgb(cr, g, g, g); else
			dk_text_src(cr, r->disabled ? 0.58 : 0.05, r->disabled ? 0.58 : 0.05, r->disabled ? 0.58 : 0.05);      /* light in the dark mode, as the words */
			cairo_new_path(cr);
			cairo_move_to(cr, x + w - 14, y + MENU_ROW / 2.0 - 4);
			cairo_line_to(cr, x + w - 10, y + MENU_ROW / 2.0);
			cairo_line_to(cr, x + w - 14, y + MENU_ROW / 2.0 + 4);
			cairo_close_path(cr);
			cairo_fill(cr);
		}
	}
}

static void draw_menu(cairo_t *cr) {
	draw_mlevel(cr, 0);
	if (mcount[1]) draw_mlevel(cr, 1);
}

static int mitem_at(int lv, double x, double y) {
	if (!mcount[lv] || x < mxp[lv] || x >= mxp[lv] + mwid[lv] || y < myp[lv] || y >= myp[lv] + mlevel_h(lv)) return -1;
	for (int i = 0; i < mcount[lv]; i++) {
		double ry = mrow_y(lv, i);
		if (y >= ry && y < ry + MENU_ROW) return i;
	}
	return -2;                                  /* on the menu, but between rows */
}

static void mrow_add(int lv, struct mrow r) { if (mcount[lv] < 16) mrows[lv][mcount[lv]++] = r; }

static char send_label[8][80], send_dest[8][512]; static int send_kind[8], n_send;     /* kind: 0 zip, 1 desktop shortcut, 2 copy to folder, 3 mail */
static void sendto_load(void) {
	n_send = 0; const char *home = getenv("HOME"), *user = getenv("USER"); char b[512];
	#define SEND(lbl, k, d) do { if (n_send < 8) { snprintf(send_label[n_send], 80, "%s", lbl); snprintf(send_dest[n_send], 512, "%s", d); send_kind[n_send++] = k; } } while (0)
	SEND("Compressed (zipped) Folder", 0, ""); SEND("Desktop (create shortcut)", 1, ""); snprintf(b, sizeof b, "%s/Documents", home ? home : "."); SEND("Documents", 2, b); SEND("Mail Recipient", 3, "");
	char root[300]; snprintf(root, sizeof root, "/run/media/%s", user ? user : "");
	DIR *d = opendir(root); struct dirent *e;
	while (d && (e = readdir(d))) { if (e->d_name[0] == '.') continue; char lbl[100]; snprintf(b, sizeof b, "%s/%s", root, e->d_name); snprintf(lbl, sizeof lbl, "%s", e->d_name); SEND(lbl, 2, b); }
	if (d) closedir(d);
	#undef SEND
}
static GList *ow_apps;                                                /* Open With: the programs listed (GAppInfo) */
static void build_sub(int sub) {
	mcount[1] = 0;
	if (sub == SUB_VIEW) {
		mrow_add(1, (struct mrow){ "Large Icons", A_VIEW_LARGE, false, false, false, 0, 2, view_mode == 0, NULL });
		mrow_add(1, (struct mrow){ "Medium Icons", A_VIEW_MEDIUM, false, false, false, 0, 2, view_mode == 1, NULL });
		mrow_add(1, (struct mrow){ "Classic Icons", A_VIEW_CLASSIC, false, false, false, 0, 2, view_mode == 2, NULL });
		mrow_add(1, (struct mrow){ "Auto Arrange", A_AUTO_ARRANGE, true, false, false, 0, 1, auto_arrange, NULL });
		mrow_add(1, (struct mrow){ "Align to Grid", A_ALIGN_GRID, false, false, false, 0, 1, align_grid, NULL });
		mrow_add(1, (struct mrow){ "Show Desktop Icons", A_SHOW_ICONS, true, false, false, 0, 1, show_icons, NULL });
		mrow_add(1, (struct mrow){ "Computer", A_SHOW_COMPUTER, true, false, false, 0, 1, bi_on[BI_COMPUTER], NULL });
		mrow_add(1, (struct mrow){ "User's Files", A_SHOW_USER, false, false, false, 0, 1, bi_on[BI_USER], NULL });
		mrow_add(1, (struct mrow){ "Network", A_SHOW_NETWORK, false, false, false, 0, 1, bi_on[BI_NETWORK], NULL });
		mrow_add(1, (struct mrow){ "Recycle Bin", A_SHOW_BIN, false, false, false, 0, 1, bi_on[BI_BIN], NULL });
		mrow_add(1, (struct mrow){ "Control Panel", A_SHOW_CPANEL, false, false, false, 0, 1, bi_on[BI_CPANEL], NULL });
		mrow_add(1, (struct mrow){ "Files in Desktop folder", A_SHOW_FILES, true, false, false, 0, 1, bi_on[BI_FILES], NULL });
	} else if (sub == SUB_SORT) {
		mrow_add(1, (struct mrow){ "Name", A_SORT_NAME, false, false, false, 0, 2, sort_mode == 1, NULL });
		mrow_add(1, (struct mrow){ "Size", A_SORT_SIZE, false, false, false, 0, 2, sort_mode == 2, NULL });
		mrow_add(1, (struct mrow){ "Type", A_SORT_TYPE, false, false, false, 0, 2, sort_mode == 3, NULL });
		mrow_add(1, (struct mrow){ "Date modified", A_SORT_DATE, false, false, false, 0, 2, sort_mode == 4, NULL });
	} else if (sub == SUB_SENDTO) {                                       /* Vista's Send To: Compressed folder, Desktop (shortcut), Documents, Mail recipient, removable drives */
		static char lab[8][80]; sendto_load();
		for (int i = 0; i < n_send && i < 8; i++) { snprintf(lab[i], sizeof lab[i], "%s", send_label[i]); mrow_add(1, (struct mrow){ lab[i], A_SEND0 + i, false, false, false, 0, 0, false, NULL }); }
	} else if (sub == SUB_OPENWITH) {                                     /* the programs that open this type, then the Open With dialog */
		static char ow_icon[8][200];
		if (ow_apps) { g_list_free_full(ow_apps, g_object_unref); ow_apps = NULL; }
		if (menu_for >= 0 && items[menu_for].path[0]) { char *ct = g_content_type_guess(items[menu_for].path, NULL, 0, NULL); if (ct) ow_apps = g_app_info_get_all_for_type(ct); g_free(ct); }
		int k = 0;
		for (GList *l = ow_apps; l && k < 8; l = l->next, k++) {
			GIcon *gi = g_app_info_get_icon(l->data); char *in = gi ? g_icon_to_string(gi) : NULL;
			snprintf(ow_icon[k], sizeof ow_icon[k], "app:%s", in ? in : "application-x-executable"); g_free(in);
			mrow_add(1, (struct mrow){ g_app_info_get_display_name(l->data), A_OW0 + k, false, false, false, 0, 0, false, ow_icon[k] });
		}
		mrow_add(1, (struct mrow){ "Choose Default Program...", A_OW_CHOOSE, k > 0, false, false, 0, 0, false, NULL });
	} else if (sub == SUB_NEW) {
		for (int i = 0; i < N_NEWITEMS; i++) mrow_add(1, (struct mrow){ new_items[i].label, A_NEWBASE + i, new_items[i].sep_before, false, false, 0, 0, false, new_items[i].icon });
	}
}

static void open_sub(int row) {
	build_sub(mrows[0][row].sub);
	msub_row = row;
	mlevel_measure(1);
	double x = mxp[0] + mwid[0] - 3, y = mrow_y(0, row) - 3;
	if (x + mwid[1] > surf_w) x = mxp[0] - mwid[1] + 3;       /* no room on the right: flip to the left */
	double h = mlevel_h(1);
	if (y + h > surf_h) y = surf_h - h;
	mxp[1] = x < 0 ? 0 : x;
	myp[1] = y < 0 ? 0 : y;
	mhover[1] = -1;
}

static void close_sub(void) { mcount[1] = 0; msub_row = -1; mhover[1] = -1; }

/* Dreamhorn (DreamScene): is the desktop background a video, and is it paused? ~/.config/wayhorn/{wallpaper,dream} */
static bool dream_active(void) {
	char p[700], l[1100]; const char *h = getenv("HOME"); snprintf(p, sizeof p, "%s/.config/wayhorn/wallpaper", h ? h : "."); FILE *f = fopen(p, "r"); bool v = false;
	while (f && fgets(l, sizeof l, f)) if (!strncmp(l, "path=", 5) || !strncmp(l, "monitor=", 8)) { l[strcspn(l, "\r\n")] = 0; size_t n = strlen(l); static const char *ext[] = { ".mp4", ".m4v", ".mkv", ".webm", ".mov", ".avi", ".wmv", ".mpg", ".mpeg", ".ogv", ".flv", ".asf" }; for (unsigned i = 0; i < sizeof ext / sizeof *ext; i++) { size_t e = strlen(ext[i]); if (n > e && !strcasecmp(l + n - e, ext[i])) v = true; } }
	if (f) fclose(f);
	return v;
}
/* a slide show on the desktop (two pictures or more): "Next Desktop Background" */
static bool slides_active(void) {
	char p[700], l[1100]; const char *h = getenv("HOME"); snprintf(p, sizeof p, "%s/.config/wayhorn/wallpaper", h ? h : "."); FILE *f = fopen(p, "r"); int n = 0;
	while (f && fgets(l, sizeof l, f)) if (!strncmp(l, "slide=", 6)) { l[strcspn(l, "\r\n")] = 0; n += l[strlen(l) - 1] == '/' ? 2 : 1; }      /* a line that ends in / is a whole folder */
	if (f) fclose(f);
	return n > 1;
}
static void slide_next(void) { char p[700]; const char *h = getenv("HOME"); snprintf(p, sizeof p, "%s/.config/wayhorn/slide-next", h ? h : "."); FILE *f = fopen(p, "w"); if (f) { fputs("next\n", f); fclose(f); } }
static bool dream_is_paused(void) { char p[700], l[64] = ""; const char *h = getenv("HOME"); snprintf(p, sizeof p, "%s/.config/wayhorn/dream", h ? h : "."); FILE *f = fopen(p, "r"); if (f) { if (fgets(l, sizeof l, f)) {} fclose(f); } return !strncmp(l, "paused", 6); }
static void dream_toggle(void) { char p[700]; const char *h = getenv("HOME"); snprintf(p, sizeof p, "%s/.config/wayhorn/dream", h ? h : "."); bool was = dream_is_paused(); FILE *f = fopen(p, "w"); if (f) { fputs(was ? "playing\n" : "paused\n", f); fclose(f); } }       /* read the state before fopen("w") empties the file */

static bool clip_has_files(void);
static double menu_x, menu_y;                                         /* where the menu was opened: New puts its item there */
static void open_menu(double x, double y, int item) {
	menu_x = x; menu_y = y;
	mcount[0] = 0;
	menu_for = item;
	close_sub();
	if (item >= 0) {
		bool bin = !strcmp(items[item].label, "Recycle Bin"), comp = !strcmp(items[item].label, "Computer"), file = items[item].path[0] != 0;
		mrow_add(0, (struct mrow){ "&Open", A_OPEN, false, false, true, 0, 0, false, NULL });
		if (!file) mrow_add(0, (struct mrow){ "E&xplore", A_OPEN, false, false, false, 0, 0, false, NULL });
		if (file && !items[item].is_dir && !g_str_has_suffix(items[item].path, ".desktop")) mrow_add(0, (struct mrow){ "Open Wit&h", A_NONE, false, false, false, SUB_OPENWITH, 0, false, NULL });
		if (bin) mrow_add(0, (struct mrow){ "Empty Recycle &Bin", A_EMPTY_BIN, true, !trash_full(), false, 0, 0, false, NULL });
		if (comp) mrow_add(0, (struct mrow){ "Mana&ge", A_MANAGE, true, false, false, 0, 0, false, NULL });
		if (file) {
			mrow_add(0, (struct mrow){ "Se&nd To", A_NONE, true, false, false, SUB_SENDTO, 0, false, NULL });
			mrow_add(0, (struct mrow){ "Cu&t", A_CUT, true, false, false, 0, 0, false, NULL });
			mrow_add(0, (struct mrow){ "&Copy", A_COPY, false, false, false, 0, 0, false, NULL });
			mrow_add(0, (struct mrow){ "Create &Shortcut", A_SHORTCUT, true, false, false, 0, 0, false, NULL });
			mrow_add(0, (struct mrow){ "&Delete", A_DELETE, false, false, false, 0, 0, false, NULL });
			mrow_add(0, (struct mrow){ "Rena&me", A_RENAME, false, false, false, 0, 0, false, NULL });
			mrow_add(0, (struct mrow){ "P&roperties", A_ITEM_PROPS, true, false, false, 0, 0, false, NULL });
		} else {
			mrow_add(0, (struct mrow){ "Create &Shortcut", A_NONE, true, true, false, 0, 0, false, NULL });
			mrow_add(0, (struct mrow){ "Rena&me", A_NONE, false, true, false, 0, 0, false, NULL });
			mrow_add(0, (struct mrow){ "P&roperties", comp ? A_PROPS : bin ? A_BIN_PROPS : A_NONE, true, false, false, 0, 0, false, NULL });
		}
	} else {
		mrow_add(0, (struct mrow){ "&View", A_NONE, false, false, false, SUB_VIEW, 0, false, NULL });
		mrow_add(0, (struct mrow){ "S&ort By", A_NONE, false, false, false, SUB_SORT, 0, false, NULL });
		mrow_add(0, (struct mrow){ "R&efresh", A_REFRESH, false, false, false, 0, 0, false, NULL });
		mrow_add(0, (struct mrow){ "&Paste", A_PASTE, true, !clip_has_files(), false, 0, 0, false, NULL });
		mrow_add(0, (struct mrow){ "Paste &Shortcut", A_PASTE_LINK, false, !clip_has_files(), false, 0, 0, false, NULL });
		if (dream_active()) mrow_add(0, (struct mrow){ dream_is_paused() ? "Pla&y DreamHorn" : "Pa&use DreamHorn", A_DREAM, true, false, false, 0, 0, false, "dream.png" });      /* Vista Ultimate's DreamScene entry */
		else if (slides_active()) mrow_add(0, (struct mrow){ "&Next Desktop Background", A_NEXTBG, true, false, false, 0, 0, false, NULL });
		mrow_add(0, (struct mrow){ "Ne&w", A_NONE, true, false, false, SUB_NEW, 0, false, NULL });
		mrow_add(0, (struct mrow){ "Command &Prompt Here", A_CMDHERE, true, false, false, 0, 0, false, NULL });
		mrow_add(0, (struct mrow){ "Pe&rsonalize", A_PERSONALIZE, true, false, false, 0, 0, false, "personalize.png" });
	}
	mlevel_measure(0);
	double h = mlevel_h(0);
	if (x + mwid[0] > surf_w) x = surf_w - mwid[0];
	if (y + h > surf_h) y = surf_h - h;
	mxp[0] = x < 0 ? 0 : x;
	myp[0] = y < 0 ? 0 : y;
	mhover[0] = -1;
	menu_open = true;
}

/* Vista's icon tooltip: what it is, how big, when it changed (after the pointer rests on an icon for a moment) */
static void draw_tooltip(cairo_t *cr) {
	if (hover < 0 || hover >= n_items || menu_open || dragging || banding || rn_item >= 0 || now_ms() - hover_since < 600) return;
	const struct item *it = &items[hover]; char lines[3][200]; int n = 0;
	if (it->path[0]) {
		gboolean unc = FALSE; char *ct = it->is_dir ? NULL : g_content_type_guess(it->path, NULL, 0, &unc), *desc = ct ? g_content_type_get_description(ct) : NULL;
		snprintf(lines[n++], 200, "Item type: %s", it->is_dir ? "File Folder" : desc ? desc : "File");
		if (!it->is_dir) { char *sz = g_format_size_full(it->size, G_FORMAT_SIZE_DEFAULT); snprintf(lines[n++], 200, "Size: %s", sz); g_free(sz); }
		struct tm tm; localtime_r(&it->mtime, &tm); char dt[64]; strftime(dt, sizeof dt, "%x %H:%M", &tm); snprintf(lines[n++], 200, "Date modified: %s", dt);
		g_free(desc); g_free(ct);
	} else if (!strcmp(it->label, "Recycle Bin")) snprintf(lines[n++], 200, "Contains deleted files and folders.");
	else if (!strcmp(it->label, "Computer")) snprintf(lines[n++], 200, "Displays the drives and other hardware connected to your computer.");
	else if (!strcmp(it->label, "Control Panel")) snprintf(lines[n++], 200, "Provides options to customize the appearance and functionality of your computer.");
	else if (!strcmp(it->label, "Network")) snprintf(lines[n++], 200, "Displays the computers and devices on your network.");
	else { snprintf(lines[n++], 200, "Contains your personal files and folders."); }
	double w = 0; for (int i = 0; i < n; i++) { double lw = ui_text_width(ui_font, lines[i]); if (lw > w) w = lw; }
	if (w > 300) w = 300; w += 16; double h = n * 17 + 10;
	double x = fmin(mouse_x + 14, surf_w - w - 4), y = fmin(mouse_y + 20, surf_h - h - 4);
	for (int d = 4; d >= 1; d--) { cairo_set_source_rgba(cr, 0, 0, 0, 0.05); rounded(cr, x - d + 2, y - d + 3, w + 2 * d, h + 2 * d, 3 + d); cairo_fill(cr); }
	rounded(cr, x, y, w, h, 3); cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.90, 0.91, 0.93);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); cairo_set_source_rgb(cr, 0.46, 0.46, 0.5); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	for (int i = 0; i < n; i++) ui_text(cr, ui_font, lines[i], x + 8, y + 5 + i * 17, w - 12, 0, 0, 0, 0, 1, false);
}

static void draw_desktop(cairo_t *cr, int W, int H, void *user) {
	(void)user;
	surf_w = W;
	surf_h = H;
	int old_rows = rows_per_col, old_cols = cols_avail;
	cols_avail = (W - MARGIN) / cell_w;
	if (cols_avail < 1) cols_avail = 1;
	rows_per_col = (H - 2 * MARGIN) / cell_h;
	if (rows_per_col < 1) rows_per_col = 1;
	if (slots_dirty || rows_per_col != old_rows || cols_avail != old_cols) arrange();
	for (int i = 0; i < n_items && show_icons; i++) {
		struct rect r = cell_rect(i);
		bool sel = i == selected || multi[i], hot = i == hover;
		if (sel || hot) {                                                   /* the box hugs the picture and the name's lines */
			int lines = label_lines(shown_label(&items[i]), r.w - 4, sel);
			draw_item_box(cr, r.x, r.y, r.w, ICON_TOP + icon_sz + 3 + lines * LABEL_LINE + 2, sel ? (hot ? 2 : 1) : 0);
		}
		bool lifted = dragging && (i == press_item || (press_item >= 0 && multi[press_item] && multi[i]));
		if (lifted) cairo_push_group(cr);
		cairo_surface_t *ic = items[i].wh_only ? ui_icon_wh(items[i].icon, icon_sz) : ui_icon(items[i].icon, icon_sz);
		if (!ic && items[i].fallback[0]) ic = ui_icon(items[i].fallback, icon_sz);
		if (!ic) ic = ui_icon_or_app("application-x-executable", icon_sz);
		bool tfilm = false; cairo_surface_t *th = NULL;
		if (items[i].path[0] && !items[i].is_dir && !items[i].is_link && icon_sz >= 32) th = dth_get(items[i].path, items[i].mtime, &tfilm);
		if (th) vt_draw_thumb(cr, th, r.x + (r.w - icon_sz) / 2.0, r.y + ICON_TOP, icon_sz, tfilm);
		else if (ic) {
			cairo_set_source_surface(cr, ic, r.x + (r.w - icon_sz) / 2.0, r.y + ICON_TOP);
			cairo_paint(cr);
		}
		if (i == rn_item) {
			rn_draw(cr, r.x + 2, r.y + ICON_TOP + icon_sz + 2, r.w - 4);
		} else
		draw_label(cr, shown_label(&items[i]), r.x + 2, r.y + ICON_TOP + icon_sz + 2, r.w - 4, sel);
		if (items[i].is_link) {
			static cairo_surface_t *ov; static bool tried; if (!tried) { tried = true; char pp[800]; snprintf(pp, sizeof pp, "%s/icons/shortcut-overlay.png", ui_assets_dir()); ov = cairo_image_surface_create_from_png(pp); if (cairo_surface_status(ov) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(ov); ov = NULL; } }
			if (ov) { double k = icon_sz * 0.72 / cairo_image_surface_get_width(ov); cairo_save(cr); cairo_translate(cr, r.x + (r.w - icon_sz) / 2.0 - icon_sz * 0.12, r.y + ICON_TOP + icon_sz - icon_sz * 0.72 + icon_sz * 0.10); cairo_scale(cr, k, k); ui_paint_best(cr, ov, 1); cairo_restore(cr); }
		}
		if (lifted) { cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, 0.35); }
	}
	if (dragging && press_item >= 0 && !os_drag) { /* the icon follows the pointer, exactly where it was grabbed */
		double gx = drag_x - grab_dx, gy = drag_y - grab_dy;
		if (align_grid) { /* show the cell it will snap to */
			into_view(&gx, &gy);
			rounded(cr, gx + 2, gy + 2, cell_w - 4, cell_h - 4, 4);
			cairo_set_source_rgba(cr, 1, 1, 1, 0.55);
			cairo_set_line_width(cr, 1);
			cairo_stroke(cr);
			gx = drag_x - grab_dx; gy = drag_y - grab_dy;
		}
		if (multi[press_item] && n_multi() > 1) {      /* the rest of the selection travels along */
			for (int j = 0; j < n_items; j++) {
				if (!multi[j] || j == press_item) continue;
				cairo_surface_t *jc = items[j].wh_only ? ui_icon_wh(items[j].icon, icon_sz) : ui_icon(items[j].icon, icon_sz);
				if (!jc && items[j].fallback[0]) jc = ui_icon(items[j].fallback, icon_sz);
				if (jc) { cairo_set_source_surface(cr, jc, items[j].x + (gx - items[press_item].x) + (cell_w - icon_sz) / 2.0, items[j].y + (gy - items[press_item].y) + 7); cairo_paint_with_alpha(cr, 0.8); }
			}
		}
		cairo_surface_t *ic = items[press_item].wh_only ? ui_icon_wh(items[press_item].icon, icon_sz) : ui_icon(items[press_item].icon, icon_sz);
		if (!ic && items[press_item].fallback[0]) ic = ui_icon(items[press_item].fallback, icon_sz);
		if (ic) {
			cairo_set_source_surface(cr, ic, gx + (cell_w - icon_sz) / 2.0, gy + 7);
			cairo_paint_with_alpha(cr, 0.8);
		}
		cairo_save(cr);
		cairo_push_group(cr);
		draw_label(cr, items[press_item].label, gx + 2, gy + ICON_TOP + icon_sz + 2, cell_w - 4, false);
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.8);
		cairo_restore(cr);
	}
	draw_tooltip(cr);
	if (banding) { /* the selection rectangle */
		double bx = fmin(band_x0, band_x1), by = fmin(band_y0, band_y1), bw = fabs(band_x1 - band_x0), bh = fabs(band_y1 - band_y0);
		cairo_set_source_rgba(cr, 0.45, 0.68, 0.98, 0.28);
		cairo_rectangle(cr, bx, by, bw, bh); cairo_fill(cr);
		cairo_set_source_rgba(cr, 0.30, 0.55, 0.90, 0.95); cairo_set_line_width(cr, 1);
		cairo_rectangle(cr, bx + 0.5, by + 0.5, bw, bh); cairo_stroke(cr);
	}
	/* the menu goes on the popup surface above the windows (the desktop is under them); here only if that failed */
	if (menu_open && !overlay_popup_shown()) overlay_popup_open();
	else if (!menu_open && overlay_popup_shown()) overlay_popup_close();
	if (menu_open) { if (overlay_popup_shown()) overlay_popup_redraw(); else draw_menu(cr); }
}
static void draw_popup(cairo_t *cr, int w, int h) { (void)w; (void)h; if (menu_open) draw_menu(cr); }

/* ---------- input ---------- */

static void run(const char *cmd);

static void desktop_dir(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/Desktop", home ? home : ".");
}

/* create "<base>", "<base> (2)", ... that doesn't exist yet */
static void new_entry(bool folder) {
	char dir[512], path[1100];
	desktop_dir(dir, sizeof dir);
	mkdir(dir, 0755);
	const char *base = folder ? "New Folder" : "New Text Document";
	const char *ext = folder ? "" : ".txt";
	for (int i = 1; i < 100; i++) {
		if (i == 1) snprintf(path, sizeof path, "%s/%s%s", dir, base, ext);
		else snprintf(path, sizeof path, "%s/%s (%d)%s", dir, base, i, ext);
		if (access(path, F_OK) == 0) continue;
		if (folder) mkdir(path, 0755);
		else { FILE *f = fopen(path, "w"); if (f) fclose(f); }
		return;
	}
}

static void forget_positions(void) {   /* Sort By and Auto Arrange start from a clean grid */
	n_saved = 0;
	save_layout();
	slots_dirty = true;
}

/* ---- Paste on the desktop: files copied in Explorer (or any file manager) arrive as x-special/gnome-copied-files or text/uri-list ---- */
static bool clip_has_files(void) {
	FILE *f = popen("wl-paste -l 2>/dev/null", "r"); char l[200]; bool yes = false;
	while (f && fgets(l, sizeof l, f)) if (strstr(l, "text/uri-list") || strstr(l, "gnome-copied-files")) yes = true;
	if (f) pclose(f);
	return yes;
}
/* Paste Shortcut: a link to each copied file on the desktop, "<name> - Shortcut" as Vista names them */
static void paste_links(void) {
	char dir[700]; desktop_dir(dir, sizeof dir); mkdir(dir, 0755);
	bool gnome = false; FILE *f = popen("wl-paste -l 2>/dev/null", "r"); char l[2048];      /* our own Copy offers GNOME's list ("copy" + URIs) */
	while (f && fgets(l, sizeof l, f)) if (strstr(l, "gnome-copied-files")) gnome = true;
	if (f) pclose(f);
	f = popen(gnome ? "wl-paste -t x-special/gnome-copied-files 2>/dev/null" : "wl-paste -t text/uri-list 2>/dev/null", "r");
	while (f && fgets(l, sizeof l, f)) {
		l[strcspn(l, "\r\n")] = 0;
		char *path = g_str_has_prefix(l, "file://") ? g_filename_from_uri(l, NULL, NULL) : NULL;
		if (!path) continue;
		char *base = g_path_get_basename(path), dst[1400];
		snprintf(dst, sizeof dst, "%s/%s - Shortcut", dir, base);
		for (int k = 2; access(dst, F_OK) == 0 || faccessat(AT_FDCWD, dst, F_OK, AT_SYMLINK_NOFOLLOW) == 0; k++) snprintf(dst, sizeof dst, "%s/%s - Shortcut (%d)", dir, base, k);
		if (symlink(path, dst) != 0) fprintf(stderr, "desktop: no shortcut %s: %s\n", dst, strerror(errno));
		g_free(base); g_free(path);
	}
	if (f) pclose(f);
}
static void paste_files(void) {                                         /* the copy / move runs in Explorer's engine: progress and conflict windows as in Vista */
	char dir[700]; desktop_dir(dir, sizeof dir); mkdir(dir, 0755);
	bool gnome = false; FILE *f = popen("wl-paste -l 2>/dev/null", "r"); char l[600];
	while (f && fgets(l, sizeof l, f)) if (strstr(l, "gnome-copied-files")) gnome = true;
	if (f) pclose(f);
	f = popen(gnome ? "wl-paste -t x-special/gnome-copied-files 2>/dev/null" : "wl-paste -t text/uri-list 2>/dev/null", "r");
	bool first = true, cut = false; GString *args = g_string_new(NULL); int n = 0;
	while (f && fgets(l, sizeof l, f)) {
		l[strcspn(l, "\r\n")] = 0; if (!l[0]) continue;
		if (first && gnome) { cut = !strcmp(l, "cut"); first = false; continue; }
		first = false;
		if (l[0] == '#' || strncmp(l, "file://", 7)) continue;
		char *src = g_filename_from_uri(l, NULL, NULL); if (!src) continue;
		char *q = g_shell_quote(src); g_string_append_printf(args, " %s", q); n++; g_free(q); g_free(src);
	}
	if (f) pclose(f);
	if (n) { char *qd = g_shell_quote(dir); char *cmd = g_strdup_printf("wayhorn-explorer --copy-to %s%s%s", qd, cut ? " --cut" : "", args->str); run(cmd); g_free(cmd); g_free(qd); if (cut) run("wl-copy --clear"); }
	g_string_free(args, TRUE);
}

/* ---------- the keyboard: Vista's desktop takes it when you click it ---------- */
static bool kb_on;

static void take_kb(void) { if (secondary || kb_on) return; kb_on = true; overlay_set_keyboard(true); }

static bool is_sel(int i) { return i == selected || (i >= 0 && multi[i]); }
static int sel_first(void) { for (int i = 0; i < n_items; i++) if (multi[i] && !(items[i].path[0] == 0 && 0)) return i; return selected; }

static void clip_copy(bool cut) {
	GString *g = g_string_new(cut ? "cut\n" : "copy\n"); int n = 0;
	for (int i = 0; i < n_items; i++) if (is_sel(i) && items[i].path[0]) { char *u = g_filename_to_uri(items[i].path, NULL, NULL); if (u) { g_string_append_printf(g, "%s\n", u); g_free(u); n++; } }
	if (n) { FILE *p = popen("wl-copy -t x-special/gnome-copied-files", "w"); if (p) { fwrite(g->str, 1, g->len, p); pclose(p); } }
	g_string_free(g, TRUE);
}

static void confirm_delete(bool permanent) {                                   /* Vista's own delete dialog (wayhorn-explorer --confirm-delete) */
	GString *cmd = g_string_new(permanent ? "wayhorn-explorer --confirm-delete --permanent" : "wayhorn-explorer --confirm-delete"); int n = 0;
	for (int i = 0; i < n_items; i++) if (is_sel(i) && items[i].path[0]) { char *q = g_shell_quote(items[i].path); g_string_append_printf(cmd, " %s", q); g_free(q); n++; }
	if (n) run(cmd->str);
	g_string_free(cmd, TRUE);
}

/* ---- inline rename (F2, or a second slow click on a selected icon) ---- */
static void rename_begin(int i) {
	if (i < 0 || secondary || !items[i].path[0]) return;
	rn_item = i; snprintf(rn_buf, sizeof rn_buf, "%s", shown_label(&items[i]));   /* a hidden extension stays out of the box */
	char *dot = strrchr(rn_buf, '.'); rn_anchor = 0; rn_cur = (!items[i].is_dir && dot && dot != rn_buf && !g_str_has_suffix(items[i].path, ".desktop")) ? (int)(dot - rn_buf) : (int)strlen(rn_buf);
	take_kb(); overlay_redraw();
}
static void rename_commit(void) {
	int i = rn_item; rn_item = -1;
	if (i >= 0 && i < n_items && rn_buf[0]) {                    /* put back the extension the label hid */
		const char *sh = shown_label(&items[i]); size_t sl = strlen(sh);
		if (sl < strlen(items[i].label) && !strncmp(sh, items[i].label, sl)) { char t[512]; snprintf(t, sizeof t, "%s%s", rn_buf, items[i].label + sl); snprintf(rn_buf, sizeof rn_buf, "%s", t); }
	}
	if (i < 0 || i >= n_items || !rn_buf[0] || !strcmp(rn_buf, items[i].label) || strchr(rn_buf, '/')) { overlay_redraw(); return; }
	char *path = items[i].path;
	if (g_str_has_suffix(path, ".desktop")) {                                  /* a launcher: its Name= is what the icon shows */
		char *txt = NULL; if (g_file_get_contents(path, &txt, NULL, NULL)) {
			GString *o = g_string_new(NULL); bool done = false; char **ls = g_strsplit(txt, "\n", -1);
			for (char **l = ls; *l; l++) { if (!done && g_str_has_prefix(*l, "Name=")) { g_string_append_printf(o, "Name=%s", rn_buf); done = true; } else g_string_append(o, *l); if (l[1]) g_string_append_c(o, '\n'); }
			if (done) g_file_set_contents(path, o->str, -1, NULL);
			g_string_free(o, TRUE); g_strfreev(ls); g_free(txt);
		}
	} else {
		char *dir = g_path_get_dirname(path), *dst = g_build_filename(dir, rn_buf, NULL);
		if (g_file_test(dst, G_FILE_TEST_EXISTS)) { run("wayhorn-dialog --error --title='Rename' --text='A file with the name you specified already exists. Specify a different filename.' 2>/dev/null"); }
		else if (rename(path, dst) == 0) { remember_pos(rn_buf, (int)items[i].x, (int)items[i].y); save_layout(); }
		g_free(dir); g_free(dst);
	}
	rescan(); overlay_redraw();
}
static void rn_del(int a, int b) { memmove(rn_buf + a, rn_buf + b, strlen(rn_buf + b) + 1); }
static int rn_prev(int c) { if (c <= 0) return 0; c--; while (c > 0 && (rn_buf[c] & 0xC0) == 0x80) c--; return c; }
static int rn_next(int c) { int n = (int)strlen(rn_buf); if (c >= n) return n; c++; while (c < n && (rn_buf[c] & 0xC0) == 0x80) c++; return c; }
static void rename_key(xkb_keysym_t sym, const char *utf8, bool ctrl) {
	int lo = rn_anchor < rn_cur ? rn_anchor : rn_cur, hi = rn_anchor < rn_cur ? rn_cur : rn_anchor;
	switch (sym) {
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: rename_commit(); return;
	case XKB_KEY_Escape: rn_item = -1; break;
	case XKB_KEY_BackSpace: if (lo != hi) { rn_del(lo, hi); rn_cur = rn_anchor = lo; } else if (rn_cur > 0) { int p = rn_prev(rn_cur); rn_del(p, rn_cur); rn_cur = rn_anchor = p; } break;
	case XKB_KEY_Delete: if (lo != hi) { rn_del(lo, hi); rn_cur = rn_anchor = lo; } else { int n = rn_next(rn_cur); rn_del(rn_cur, n); rn_anchor = rn_cur; } break;
	case XKB_KEY_Left: rn_cur = lo != hi ? lo : rn_prev(rn_cur); rn_anchor = rn_cur; break;
	case XKB_KEY_Right: rn_cur = lo != hi ? hi : rn_next(rn_cur); rn_anchor = rn_cur; break;
	case XKB_KEY_Home: rn_cur = rn_anchor = 0; break;
	case XKB_KEY_End: rn_cur = rn_anchor = (int)strlen(rn_buf); break;
	case XKB_KEY_a: case XKB_KEY_A: if (ctrl) { rn_anchor = 0; rn_cur = (int)strlen(rn_buf); break; } /* fall through */
	default:
		if (!ctrl && utf8 && utf8[0] && (unsigned char)utf8[0] >= 0x20 && utf8[0] != '/' && utf8[0] != 0x7f) {
			if (lo != hi) { rn_del(lo, hi); rn_cur = rn_anchor = lo; }
			size_t l = strlen(utf8), n = strlen(rn_buf);
			if (n + l < sizeof rn_buf - 1) { memmove(rn_buf + rn_cur + l, rn_buf + rn_cur, n - rn_cur + 1); memcpy(rn_buf + rn_cur, utf8, l); rn_cur += (int)l; rn_anchor = rn_cur; }
		}
	}
	overlay_redraw();
}

/* ---- moving the selection with the arrow keys: the nearest icon in that direction ---- */
static void select_only(int i) { memset(multi, 0, sizeof multi); selected = i; if (i >= 0) multi[i] = true; overlay_redraw(); }
static void nav_dir(int dx, int dy, bool extend) {
	if (!n_items) return;
	int cur = selected >= 0 ? selected : sel_first();
	if (cur < 0) { select_only(0); return; }
	double cx = items[cur].x + cell_w / 2.0, cy = items[cur].y + cell_h / 2.0, best = 1e18; int bi = -1;
	for (int i = 0; i < n_items; i++) {
		if (i == cur) continue;
		double ex = items[i].x + cell_w / 2.0 - cx, ey = items[i].y + cell_h / 2.0 - cy;
		double along = dx ? ex * dx : ey * dy, across = dx ? fabs(ey) : fabs(ex);
		if (along <= 4) continue;
		double sc = along + 3 * across;
		if (sc < best) { best = sc; bi = i; }
	}
	if (bi < 0) return;
	if (extend) { multi[bi] = true; selected = bi; overlay_redraw(); } else select_only(bi);
}

static void kb_left(void) { if (rn_item >= 0) rename_commit(); kb_on = false; overlay_set_keyboard(false); overlay_redraw(); }
static void on_key(xkb_keysym_t sym, const char *utf8, void *u) {
	(void)u;
	int m = overlay_mods(); bool ctrl = m & 1, shift = m & 2, alt = m & 4;
	if (rn_item >= 0) { rename_key(sym, utf8, ctrl); return; }
	if (menu_open) { if (sym == XKB_KEY_Escape) { menu_open = false; close_sub(); overlay_redraw(); } return; }
	int64_t now = now_ms();
	if (ctrl) {
		if (sym == XKB_KEY_a || sym == XKB_KEY_A) { for (int i = 0; i < n_items; i++) multi[i] = true; overlay_redraw(); }
		else if (sym == XKB_KEY_c || sym == XKB_KEY_C) clip_copy(false);
		else if (sym == XKB_KEY_x || sym == XKB_KEY_X) clip_copy(true);
		else if (sym == XKB_KEY_v || sym == XKB_KEY_V) paste_files();
		return;
	}
	switch (sym) {
	case XKB_KEY_Delete: confirm_delete(shift); return;
	case XKB_KEY_F2: rename_begin(selected >= 0 ? selected : sel_first()); return;
	case XKB_KEY_F5: rescan(); overlay_redraw(); return;
	case XKB_KEY_Escape: select_only(-1); return;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter:
		if (alt) { int i = selected >= 0 ? selected : sel_first(); if (i >= 0 && items[i].path[0]) { char *q = g_shell_quote(items[i].path), cmd[1300]; snprintf(cmd, sizeof cmd, "wayhorn-explorer --props %s", q); g_free(q); run(cmd); } return; }
		for (int i = 0; i < n_items; i++) if (is_sel(i)) run(items[i].cmd);
		return;
	case XKB_KEY_Left: nav_dir(-1, 0, shift); return;
	case XKB_KEY_Right: nav_dir(1, 0, shift); return;
	case XKB_KEY_Up: nav_dir(0, -1, shift); return;
	case XKB_KEY_Down: nav_dir(0, 1, shift); return;
	case XKB_KEY_Home: select_only(0); return;
	case XKB_KEY_End: select_only(n_items - 1); return;
	case XKB_KEY_Menu: { int i = selected >= 0 ? selected : sel_first(); double x = i >= 0 ? items[i].x + cell_w * 0.6 : 200, y = i >= 0 ? items[i].y + cell_h * 0.6 : 200; open_menu(x, y, i); overlay_redraw(); return; }
	default: break;
	}
	if (utf8 && utf8[0] && (unsigned char)utf8[0] >= 0x20 && utf8[0] != 0x7f && !alt) {            /* typing a name selects the icon that starts with it */
		if (now - ta_ms > 1000) ta_buf[0] = 0;
		ta_ms = now; size_t l = strlen(ta_buf); if (l + strlen(utf8) < sizeof ta_buf) strcat(ta_buf, utf8);
		for (int pass = 0; pass < 2; pass++) for (int i = 0; i < n_items; i++) {
			if (pass == 0 && (selected >= 0 && i < selected && strlen(ta_buf) == 1)) continue;
			if (!g_ascii_strncasecmp(items[i].label, ta_buf, strlen(ta_buf))) { select_only(i); return; }
		}
	}
}

static void do_action(int action, int item) {
	char dir[512], cmd[1400];
	desktop_dir(dir, sizeof dir);
	if (action >= A_NEWBASE) {                                          /* New > ...: where the menu was opened, its name ready to type, as in Vista */
		char *made = newitem_make(dir, action - A_NEWBASE);
		if (!made) return;
		rescan();
		for (int i = 0; i < n_items; i++) if (!strcmp(items[i].path, made)) {
			if (!auto_arrange) { remember_pos(items[i].label, (int)fmax(0, menu_x - cell_w / 2.0), (int)fmax(0, menu_y - icon_sz / 2.0)); save_layout(); slots_dirty = true; rescan(); }
			for (int j = 0; j < n_items; j++) if (!strcmp(items[j].path, made)) { select_only(j); rename_begin(j); break; }
			break;
		}
		g_free(made);
		return;
	}
	switch (action) {
	case A_REFRESH: break;
	case A_NEW_FOLDER: new_entry(true); break;
	case A_NEW_TEXT: new_entry(false); break;
	case A_OW_CHOOSE: if (item >= 0 && items[item].path[0]) { char *q = g_shell_quote(items[item].path); snprintf(cmd, sizeof cmd, "wayhorn-explorer --openwith %s", q); g_free(q); run(cmd); } break;
	case A_OW0: case A_OW0 + 1: case A_OW0 + 2: case A_OW0 + 3: case A_OW0 + 4: case A_OW0 + 5: case A_OW0 + 6: case A_OW7: {
		GAppInfo *ai = g_list_nth_data(ow_apps, action - A_OW0);
		if (ai && item >= 0) { GFile *f = g_file_new_for_path(items[item].path); GList *fl = g_list_append(NULL, f); g_app_info_launch(ai, fl, NULL, NULL); g_list_free(fl); g_object_unref(f); }
		break; }
	case A_CMDHERE: { char *q = g_shell_quote(dir); char c[1300]; snprintf(c, sizeof c, "wayhorn-cmd --cwd %s", q); g_free(q); run(c); break; }
	case A_PERSONALIZE: run("wayhorn-personalize || systemsettings || gnome-control-center"); break;
	case A_OPEN: if (item >= 0) run(items[item].cmd); break;
	case A_PASTE: paste_files(); break;
	case A_PASTE_LINK: paste_links(); break;
	case A_DREAM: dream_toggle(); break;
	case A_NEXTBG: slide_next(); break;
	case A_EMPTY_BIN: run("find \"${XDG_DATA_HOME:-$HOME/.local/share}/Trash/files\" -mindepth 1 -maxdepth 1 -print0 | xargs -0 -r wayhorn-explorer --confirm-delete --permanent"); break;
	case A_SHOW_USER: case A_SHOW_COMPUTER: case A_SHOW_NETWORK: case A_SHOW_BIN: case A_SHOW_CPANEL: case A_SHOW_FILES: {
		int b = action == A_SHOW_USER ? BI_USER : action == A_SHOW_COMPUTER ? BI_COMPUTER : action == A_SHOW_NETWORK ? BI_NETWORK
			: action == A_SHOW_BIN ? BI_BIN : action == A_SHOW_FILES ? BI_FILES : BI_CPANEL;
		bi_on[b] = !bi_on[b];
		bi_save();
		rescan();
		break;
	}
	case A_MANAGE: run("wayhorn-explorer --devices"); break;
	case A_PROPS: run("wayhorn-explorer --system || systemsettings kcm_about-distro"); break;
	case A_BIN_PROPS: run("wayhorn-explorer --props \"${XDG_DATA_HOME:-$HOME/.local/share}/Trash/files\""); break;
	case A_SEND0: case A_SEND1: case A_SEND2: case A_SEND3: case A_SEND4: case A_SEND5: case A_SEND6: case A_SEND7: {
		int k = action - A_SEND0; if (k >= n_send) break;
		GString *args = g_string_new(NULL); int n = 0;
		for (int i = 0; i < n_items; i++) if (is_sel(i) && items[i].path[0]) { char *q = g_shell_quote(items[i].path); g_string_append_printf(args, " %s", q); g_free(q); n++; }
		if (n) {
			char desk[700]; desktop_dir(desk, sizeof desk); char *qd = g_shell_quote(send_dest[k]), *qs = g_shell_quote(desk), cmd[6000];
			if (send_kind[k] == 0) { char *nm = g_path_get_basename(items[item >= 0 ? item : 0].path); { char *dot = strrchr(nm, '.'); if (dot && dot != nm && !items[item >= 0 ? item : 0].is_dir) *dot = 0; }   /* "nota.txt" -> nota.zip, as Vista names it */ char *qz = g_shell_quote(nm); snprintf(cmd, sizeof cmd, "cd %s && zip -rq %s.zip%s", qs, qz, args->str); g_free(qz); g_free(nm); run(cmd); }
			else if (send_kind[k] == 1) { snprintf(cmd, sizeof cmd, "for f in%s; do ln -s \"$f\" %s/\"$(basename \"$f\") - Shortcut\"; done", args->str, qs); run(cmd); }
			else if (send_kind[k] == 2) { snprintf(cmd, sizeof cmd, "wayhorn-explorer --copy-to %s%s", qd, args->str); run(cmd); }
			else { snprintf(cmd, sizeof cmd, "xdg-email --attach%s", args->str); run(cmd); }
			g_free(qd); g_free(qs);
		}
		g_string_free(args, TRUE); break; }
	case A_COPY: clip_copy(false); break;
	case A_CUT: clip_copy(true); break;
	case A_RENAME: rename_begin(item); break;
	case A_SHORTCUT: case A_ITEM_PROPS: {
		if (item < 0 || !items[item].path[0]) break;
		char *q = g_shell_quote(items[item].path);
		if (action == A_SHORTCUT) snprintf(cmd, sizeof cmd, "ln -s %s \"$(dirname %s)/$(basename %s) - Shortcut\"", q, q, q);
		else snprintf(cmd, sizeof cmd, "wayhorn-explorer --props %s", q);
		g_free(q); run(cmd); break;
	}
	case A_DELETE: confirm_delete(false); break;
	case A_VIEW_LARGE: case A_VIEW_MEDIUM: case A_VIEW_CLASSIC:
		view_mode = action == A_VIEW_LARGE ? 0 : action == A_VIEW_MEDIUM ? 1 : 2;
		apply_view_mode(); if (rows_per_col > 0) { cols_avail = fmax(1, (surf_w - MARGIN) / cell_w); rows_per_col = fmax(1, (surf_h - 2 * MARGIN) / cell_h); }
		arrange(); keep_all();                     /* the places kept are those of the new size */
		save_view();
		break;
	case A_AUTO_ARRANGE: auto_arrange = !auto_arrange; arrange(); keep_all();      /* off: they stay where they are now */
		 save_view(); break;
	case A_ALIGN_GRID:
		align_grid = !align_grid;
		arrange(); keep_all();                     /* on: those already there go to the grid at once */
		save_view();
		break;
	case A_SHOW_ICONS: show_icons = !show_icons; selected = hover = -1; save_view(); break;
	case A_SORT_NAME: sort_mode = 1; forget_positions(); save_view(); break;
	case A_SORT_SIZE: sort_mode = 2; forget_positions(); save_view(); break;
	case A_SORT_TYPE: sort_mode = 3; forget_positions(); save_view(); break;
	case A_SORT_DATE: sort_mode = 4; forget_positions(); save_view(); break;
	}
	rescan();
}

static void run(const char *cmd) {
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
}

/* dragging files out: the picture follows the pointer, the compositor offers text/uri-list to whatever is under it */
static cairo_surface_t *item_icon_surface(int i) {
	cairo_surface_t *ic = items[i].wh_only ? ui_icon_wh(items[i].icon, icon_sz) : ui_icon(items[i].icon, icon_sz);
	if (!ic && items[i].fallback[0]) ic = ui_icon(items[i].fallback, icon_sz);
	if (!ic) ic = ui_icon_or_app("application-x-executable", icon_sz);
	return ic;
}
static void drag_motion_cb(double x, double y) { drag_x = x; drag_y = y; overlay_redraw(); }
static void on_button(bool down, uint32_t button, double x, double y, void *u);
static void drag_drop_cb(double x, double y) { if (getenv("WAYHORN_DND_LOG")) fprintf(stderr, "desktop: own drop\n"); os_drag = false; on_button(false, BTN_LEFT, x, y, NULL); }
static void drag_end_cb(void) { if (getenv("WAYHORN_DND_LOG")) fprintf(stderr, "desktop: drag end\n"); hover = -1; if (os_drag || dragging) { os_drag = false; dragging = false; press_item = -1; overlay_redraw(); } }
static void try_os_drag(void) {
	if (secondary || press_item < 0 || !items[press_item].path[0]) return;
	GString *u = g_string_new(NULL);
	for (int i = 0; i < n_items; i++) if ((is_sel(i) || i == press_item) && items[i].path[0]) { char *uri = g_filename_to_uri(items[i].path, NULL, NULL); if (uri) { g_string_append_printf(u, "%s\r\n", uri); g_free(uri); } }
	if (u->len) os_drag = overlay_start_drag(u->str, item_icon_surface(press_item), icon_sz, icon_sz);
	if (getenv("WAYHORN_DND_LOG")) fprintf(stderr, "desktop: drag start -> %d\n", os_drag);
	g_string_free(u, TRUE);
}

static void on_motion(double x, double y, void *u) {
	(void)u;
	if (menu_open) {
		int old0 = mhover[0], old1 = mhover[1], oldsub = msub_row, oldn = mcount[1];
		int h1 = mcount[1] ? mitem_at(1, x, y) : -1;
		if (h1 >= 0) mhover[1] = h1;               /* in the submenu: the parent row stays lit */
		else {
			int h0 = mitem_at(0, x, y);
			if (h0 >= 0) {
				mhover[0] = h0;
				if (mrows[0][h0].sub && !mrows[0][h0].disabled) { if (msub_row != h0) open_sub(h0); }
				else close_sub();
			} else if (h0 == -1 && mcount[1] && mitem_at(1, x, y) == -1) { /* off both menus: keep what is open */ }
			mhover[1] = -1;
		}
		if (mhover[0] != old0 || mhover[1] != old1 || msub_row != oldsub || mcount[1] != oldn) overlay_redraw();
		return;
	}
	if (banding) {
		band_x1 = x; band_y1 = y;
		double bx = fmin(band_x0, band_x1), by = fmin(band_y0, band_y1), bw = fabs(band_x1 - band_x0), bh = fabs(band_y1 - band_y0);
		for (int i = 0; i < n_items; i++) {              /* an icon is picked when the rectangle touches the picture or name */
			struct rect r = cell_rect(i);
			multi[i] = bx < r.x + r.w - 6 && bx + bw > r.x + 6 && by < r.y + r.h - 6 && by + bh > r.y + 6;
		}
		overlay_redraw();
		return;
	}
	if (press_item >= 0 && !dragging && hypot(x - press_x, y - press_y) > 6) { dragging = true; try_os_drag(); }
	if (dragging) { drag_x = x; drag_y = y; overlay_redraw(); return; }
	mouse_x = x; mouse_y = y;
	int h = item_at(x, y);
	if (h != hover) { hover = h; hover_since = now_ms(); overlay_redraw(); }
}

/* Ctrl + drag copies: "name - Copy" appears where the icon is dropped */
static void copy_dragged(double nx, double ny) {
	char desk[700]; desktop_dir(desk, sizeof desk); int k = 0;
	for (int i = 0; i < n_items; i++) {
		if (!is_sel(i) || !items[i].path[0]) continue;
		char *base = g_path_get_basename(items[i].path), nm[700], num[16] = ""; char *dst = NULL; int n = 1;
		do { g_free(dst); if (n > 1) snprintf(num, sizeof num, " (%d)", n); char *dot = strrchr(base, '.');
			if (dot && dot != base && !g_str_has_suffix(base, ".desktop")) snprintf(nm, sizeof nm, "%.*s - Copy%s%s", (int)(dot - base), base, num, dot); else snprintf(nm, sizeof nm, "%s - Copy%s", base, num);
			dst = g_build_filename(desk, nm, NULL); n++; } while (g_file_test(dst, G_FILE_TEST_EXISTS) && n < 100);
		char *q1 = g_shell_quote(items[i].path), *q2 = g_shell_quote(dst), cmd[2400]; snprintf(cmd, sizeof cmd, "cp -a -- %s %s", q1, q2); run(cmd);
		double bx = i == press_item ? nx : nx + (items[i].x - items[press_item].x), by = i == press_item ? ny : ny + (items[i].y - items[press_item].y);
		remember_pos(nm, (int)fmax(0, fmin(bx, surf_w - cell_w)), (int)fmax(0, fmin(by + k * 0, surf_h - cell_h)));
		g_free(q1); g_free(q2); g_free(dst); g_free(base); k++;
	}
	save_layout();
}

static void on_button(bool down, uint32_t button, double x, double y, void *u) {
	(void)u;
	if (!down) {
		if (button == BTN_LEFT && banding) { banding = false; overlay_redraw(); return; }
		if (button == BTN_LEFT && dragging && press_item >= 0 && (overlay_mods() & 1) && items[press_item].path[0]) {          /* Ctrl held: the drop makes copies instead of moving */
			copy_dragged(x - grab_dx, y - grab_dy);
			dragging = false; press_item = -1; overlay_redraw(); return;
		}
		if (button == BTN_LEFT && dragging && press_item >= 0) {      /* a selection moves as one: every icon keeps its place relative to the others */
			bool moved[MAX_ITEMS] = { false }; bool many = multi[press_item] && n_multi() > 1;
			for (int j = 0; j < n_items; j++) moved[j] = many ? multi[j] : j == press_item;
			drop_items(moved, x - grab_dx - items[press_item].x, y - grab_dy - items[press_item].y, x, y);
		}
		if (!dragging && rename_pending >= 0 && rename_pending == press_item) rename_begin(rename_pending);
		rename_pending = -1;
		dragging = false;
		press_item = -1;
		overlay_redraw();
		return;
	}
	if (rn_item >= 0) { struct rect rr = cell_rect(rn_item); if (x >= rr.x && x < rr.x + rr.w && y >= rr.y + ICON_TOP + icon_sz && y < fmax(rr.y + rr.h, rr.y + ICON_TOP + icon_sz + 2 + rn_h)) return; rename_commit(); }
	rename_pending = -1;
	if (button == BTN_LEFT || button == BTN_RIGHT) take_kb();
	if (button == BTN_LEFT && !menu_open) {
		press_item = item_at(x, y);
		if (press_item < 0) { /* the empty desktop: start a selection rectangle */
			banding = true; band_x0 = band_x1 = x; band_y0 = band_y1 = y;
			memset(multi, 0, sizeof multi);
			selected = -1;
		} else if (!multi[press_item]) { memset(multi, 0, sizeof multi); multi[press_item] = true; }   /* pressing inside a selection keeps it */
		if (press_item >= 0) { grab_dx = x - items[press_item].x; grab_dy = y - items[press_item].y; }
		press_x = x; press_y = y;
		dragging = false;
	}
	if (menu_open) { /* a click picks an item, or dismisses the menu */
		int m1 = mcount[1] ? mitem_at(1, x, y) : -1, m0 = m1 >= 0 ? -1 : mitem_at(0, x, y);
		struct mrow *row = m1 >= 0 ? &mrows[1][m1] : m0 >= 0 ? &mrows[0][m0] : NULL;
		if (row && (row->disabled || row->sub)) return;      /* disabled rows and submenu parents keep the menu open */
		if (!row && (m0 == -2 || m1 == -2)) return;          /* a separator or the border */
		int action = row ? row->action : A_NONE, item = menu_for;
		menu_open = false;
		close_sub();
		if (action != A_NONE) do_action(action, item);
		overlay_redraw();
		return;
	}
	if (button == BTN_RIGHT) {
		int ri = item_at(x, y);
		if (ri < 0) memset(multi, 0, sizeof multi);
		else if (!multi[ri]) { memset(multi, 0, sizeof multi); multi[ri] = true; }     /* right-clicking inside a selection keeps it */
		selected = ri;
		open_menu(x, y, ri);
		overlay_redraw();
		return;
	}
	if (button != BTN_LEFT) return;
	int i = item_at(x, y);
	int64_t now = now_ms();
	if (i >= 0 && i == last_click_item && now - last_click_ms < ui_double_click_ms()) {
		run(items[i].cmd);
		last_click_item = -1;
	} else if (i >= 0 && i == last_click_item && selected == i && n_multi() == 1 && now - last_click_ms < 2000 && items[i].path[0]) {   /* a second, slower click on the selected icon edits its name */
		last_click_item = -1; rename_pending = i;
	} else {
		last_click_item = i;
		last_click_ms = now;
	}
	selected = i;
	overlay_redraw();
}


/* files dragged from a file manager and dropped on the desktop: they are copied into ~/Desktop and keep the spot where
 * they were released (several are stacked downwards from there) */
static void dnd_uris(const char *uris, double x, double y, void *u) {
	(void)u;
	if (secondary) return;
	const char *home = getenv("HOME");
	if (!home) return;
	char desk[512];
	snprintf(desk, sizeof desk, "%s/Desktop", home);
	mkdir(desk, 0755);
	gchar **lines = g_strsplit(uris, "\n", -1);
	int k = 0;
	for (int i = 0; lines[i]; i++) {
		g_strstrip(lines[i]);
		if (!*lines[i] || lines[i][0] == '#') continue;
		gchar *path = g_filename_from_uri(lines[i], NULL, NULL);
		if (!path) continue;
		gchar *dir = g_path_get_dirname(path), *base = g_path_get_basename(path);
		if (strcmp(dir, desk)) {                    /* from elsewhere: copy it in (never overwriting) */
			if (fork() == 0) { setsid(); execlp("cp", "cp", "-rn", "--", path, desk, (char *)NULL); _exit(127); }
		}
		if (!g_str_has_suffix(base, ".desktop")) {  /* a launcher's label is its Name=, which is not known here */
			double nx = fmax(0, fmin(x - cell_w / 2.0, surf_w - cell_w)), ny = fmax(0, fmin(y - icon_sz / 2.0 + k * cell_h, surf_h - cell_h));
			remember_pos(base, (int)nx, (int)ny);
			k++;
		}
		g_free(dir); g_free(base); g_free(path);
	}
	g_strfreev(lines);
	save_layout();
	slots_dirty = true;
	overlay_redraw();
}

static long long mtime_of(const char *name) {
	const char *home = getenv("HOME");
	char p[600];
	struct stat st;
	snprintf(p, sizeof p, "%s/.config/wayhorn/%s", home ? home : ".", name);
	return stat(p, &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
}

/* The view settings and icon positions are shared files: a change made from the menu of the desktop on the other
 * monitor (View, Sort By, Auto Arrange...) shows up here within a second. */
/* Vista updates the desktop the moment a file appears, disappears or changes: inotify on ~/Desktop and on the Recycle Bin
 * (the bin icon turns full / empty at once). The one-second tick stays as a fallback. */
static int ino_fd = -1;
static void ino_ready(void) {
	char buf[4096] __attribute__((aligned(8)));
	while (read(ino_fd, buf, sizeof buf) > 0) {}
	rescan();
	overlay_redraw();
}
static void ino_setup(void) {
	ino_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (ino_fd < 0) return;
	char dir[700]; desktop_dir(dir, sizeof dir);
	const uint32_t mask = IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_ATTRIB | IN_DELETE_SELF;
	inotify_add_watch(ino_fd, dir, mask);
	const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME"); char tr[700];
	if (xdg && *xdg) snprintf(tr, sizeof tr, "%s/Trash/files", xdg); else snprintf(tr, sizeof tr, "%s/.local/share/Trash/files", home ? home : ".");
	inotify_add_watch(ino_fd, tr, mask);
	overlay_extra_fd = ino_fd; overlay_extra_cb = ino_ready;
}

/* a cheap fingerprint of what the icons show, to redraw only when a rescan found something new */
static unsigned items_sig(void) {
	unsigned h = 2166136261u ^ (unsigned)n_items;
	for (int i = 0; i < n_items; i++) { for (const char *c = items[i].label; *c; c++) h = (h ^ (unsigned char)*c) * 16777619u; h = (h ^ 0xff) * 16777619u; }
	return h;
}
static void on_tick(void *u) {
	(void)u;
	overlay_tick_skip = true;                                            /* redraw below only when something changed */
	if (dth_ready) { dth_ready = 0; overlay_redraw(); }                  /* a thumbnail arrived */
	static long long seen_view = -1, seen_icons = -1;
	long long mv = mtime_of("desktop-view"), mi = mtime_of("desktop-icons");
	if (seen_view < 0) { seen_view = mv; seen_icons = mi; }
	if (mv != seen_view) { seen_view = mv; load_view(); if (!secondary) { cols_avail = fmax(1, (surf_w - MARGIN) / cell_w); rows_per_col = fmax(1, (surf_h - 2 * MARGIN) / cell_h); arrange(); keep_all(); } overlay_tick_skip = false; }
	if (secondary) return;
	{ static long long seen_bi = -1; long long mb = mtime_of("desktop-builtin"); if (seen_bi < 0) seen_bi = mb; if (mb != seen_bi) { seen_bi = mb; bi_load(); overlay_tick_skip = false; } }
	if (mi != seen_icons) { seen_icons = mi; n_saved = 0; load_layout(); slots_dirty = true; overlay_tick_skip = false; }
	{ static int n; if (++n % 20 == 0 && rn_item < 0) { unsigned before = items_sig(); rescan(); if (items_sig() != before) overlay_tick_skip = false; } }   /* a fallback every 5 s: inotify normally reports changes at once */
}

int main(int argc, char **argv) {
	secondary = argc > 1 && !strcmp(argv[1], "--secondary");
	ui_init(); ui_dark_text(true);
	load_view();
	bi_load();
	if (!secondary) load_layout();
	/* the wallpaper client has to be on screen first: same layer, and the later surface is drawn on top */
	usleep(500000);
	if (!secondary) {                                                /* a bare system (Void, Alpine) has no Desktop folder, and then nothing could be put on the desktop */
		const char *home = g_get_home_dir(), *dd = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP); char own[600]; snprintf(own, sizeof own, "%s/Desktop", home);
		if (!dd || !strcmp(dd, own)) mkdir(own, 0755);
	}
	if (!secondary) { rescan(); ino_setup(); }
	overlay_secondary = secondary;
	static const struct overlay_ops ops = {
		.draw = draw_desktop, .motion = on_motion, .button = on_button, .tick = on_tick, .key = on_key,
		.dnd_drop_uris = dnd_uris,
	};
	static const struct overlay_cfg cfg = { .anchor = 0, .width = 0, .height = 0, .exclusive = 0, .keyboard = 0 };
	static char name2[96];
	if (secondary) { const char *o = getenv("WAYHORN_OUTPUT"); snprintf(name2, sizeof name2, "desktop2-%s", o ? o : "x"); }
	overlay_kb_leave_hook = kb_left; overlay_tick_ms = 250;
	overlay_popup_draw = draw_popup;
	overlay_drag_motion_cb = drag_motion_cb; overlay_drag_drop_cb = drag_drop_cb; overlay_drag_end_cb = drag_end_cb;
	return overlay_main_cfg(secondary ? name2 : "desktop", "desktop", 0, &ops, NULL, &cfg);
}
