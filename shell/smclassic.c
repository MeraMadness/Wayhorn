/* The Classic Start menu (Taskbar and Start Menu Properties > Start Menu > Classic Start menu), as Vista draws it with Aero:
 * a light menu with a blue banner down its left side (here "Wayhorn Shell" instead of "Windows Vista"), 32 px icons, and
 * cascading submenus with 16 px icons. Measured in the VM at 96 dpi:
 *   main menu 186 px wide, 1 px border (160,160,160), face (240,240,240), banner 21 px from (2,158,251) to (1,24,146),
 *   rows 32 px, icon at x 25, text at x 64, submenu arrow at x 177, separators 9 px;
 *   submenus: rows 20 px, icon at 5, text at 27, arrow 9 px from the right; the selection (51,153,255) with white text;
 *   a submenu opens level with its item and overlaps the parent's border.
 * Vista's items, kept where Linux has a meaning: Default Programs, Programs (the folders of the modern menu's All Programs),
 * Documents (the user folder, Documents, Pictures, the recent files), Settings (Control Panel, Network Connections, Printers,
 * Taskbar and Start Menu), Search (For Files or Folders...), Help and Support, Run..., Shut Down... (Windows Update and
 * Search > For People... have no counterpart). Shut Down... opens wayhorn-shutdown, Vista's "Shut Down Windows" dialog.
 * Customize Classic Start Menu (wayhorn-taskprops --customize-classic) writes its options to ~/.config/wayhorn/startmenu, read each
 * time the menu opens: Administrative Tools in Programs, Favorites (the file manager's bookmarks), Log Off, Run, the expanded
 * Control Panel / Documents / Pictures / Network Connections / Printers, Programs in one scrolling column, and small icons
 * (measured: 146 px wide, no banner, 20 px rows, 16 px icons at x 3, text at 27, one grey line for a separator). */
#define _GNU_SOURCE
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <dirent.h>
#include <stddef.h>
#include <limits.h>
#include <string.h>
#include <sys/stat.h>

#include <gio/gio.h>

#include "cpapps.h"
#include "startmenu.h"

#define MAIN_W   186
#define MAIN_W_SMALL 146
#define BANNER_W  21
#define ROW_MAIN  32
#define ROW_SUB   20
#define SEP_MAIN   9
#define SEP_SUB    8
#define MAX_ITEMS 160
#define MAX_LEVELS  4

enum { M_MAIN, M_PROGRAMS, M_DOCS, M_SETTINGS, M_SEARCH, M_POWER, M_ADMIN, M_FAVS, M_CPL, M_NET, M_PRN, M_DIR, M_FOLDER /* + folder */ };
enum { A_NONE, A_CMD, A_APP, A_RECENT, A_POWER, A_SHELL /* its own command, in s */ };
#define SCROLL_UP 900          /* the hit index of a scrolling column's arrows (level * 1000 + these) */
#define SCROLL_DOWN 901
#define ARROW_H 16

/* Customize Classic Start Menu's options */
struct copts { bool admin, favs, logoff, run, ctx, x_cpl, x_docs, x_net, x_pics, x_prn, scroll, small, pers; };
static struct copts CO;

struct item {
	char label[160];
	const char *icon;        /* an icon name, or an asset under startmenu/classic/ when it starts with '@' */
	int sub;                 /* the submenu it opens (M_*), -1: none */
	int act, arg; const char *cmd;
	bool sep, disabled;
	char s[600];             /* A_SHELL's command, or the folder an M_DIR item opens */
	char ic[300];            /* an icon chosen at run time (the item's icon points here) */
};
struct level {
	int menu, n, sel;
	struct item it[MAX_ITEMS];
	int x, y, w, h, cols, rows_per_col, col_w;   /* where it is drawn, in surface coordinates */
	char path[PATH_MAX];                        /* M_DIR: the folder shown */
	bool scrolls; int top, vis;                 /* one scrolling column: the first item shown, how many fit */
};
static struct level L[MAX_LEVELS];
static int depth;            /* how many levels are open (the main menu is level 0) */
static int sh;               /* the surface height of the last draw */

/* ---------- settings ---------- */

bool classic_enabled(void) {
	const char *home = getenv("HOME"); char p[600], line[64]; int v; bool on = false;
	snprintf(p, sizeof p, "%s/.config/wayhorn/startmenu", home ? home : ".");
	FILE *f = fopen(p, "r"); if (!f) return false;
	while (fgets(line, sizeof line, f)) if (sscanf(line, "classic=%d", &v) == 1) on = v != 0;
	fclose(f);
	return on;
}

static void load_options(void) {
	CO = (struct copts){ .run = true, .ctx = true, .pers = true };
	const char *home = getenv("HOME"); char p[600], line[96], k[64]; int v;
	snprintf(p, sizeof p, "%s/.config/wayhorn/startmenu", home ? home : ".");
	FILE *f = fopen(p, "r"); if (!f) return;
	const struct { const char *k; bool *v; } keys[] = {
		{ "c_admin", &CO.admin }, { "c_favorites", &CO.favs }, { "c_logoff", &CO.logoff }, { "c_run", &CO.run }, { "c_dragdrop", &CO.ctx },
		{ "c_expand_cpl", &CO.x_cpl }, { "c_expand_docs", &CO.x_docs }, { "c_expand_net", &CO.x_net }, { "c_expand_pics", &CO.x_pics },
		{ "c_expand_printers", &CO.x_prn }, { "c_scroll", &CO.scroll }, { "c_small", &CO.small }, { "c_personalized", &CO.pers } };
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "%63[^=]=%d", k, &v) == 2)
			for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) if (!strcmp(k, keys[i].k)) *keys[i].v = v != 0;
	fclose(f);
}

/* ---------- the menus ---------- */

static struct item *add(struct level *lv, const char *label, const char *icon, int sub, int act, int arg, const char *cmd) {
	if (lv->n >= MAX_ITEMS) return NULL;
	struct item *it = &lv->it[lv->n++];
	memset(it, 0, sizeof *it);
	snprintf(it->label, sizeof it->label, "%s", label);
	it->icon = icon; it->sub = sub; it->act = act; it->arg = arg; it->cmd = cmd;
	return it;
}
static void sep(struct level *lv) { struct item *it = add(lv, "", NULL, -1, A_NONE, 0, NULL); if (it) it->sep = true; }
static void quote(char *o, size_t n, const char *path) {          /* a path for sh, in single quotes */
	size_t j = 0; if (j + 1 < n) o[j++] = '\'';
	for (const char *c = path; *c && j + 5 < n; c++) { if (*c == '\'') { memcpy(o + j, "'\\''", 4); j += 4; } else o[j++] = *c; }
	if (j + 1 < n) o[j++] = '\'';
	o[j] = 0;
}
static struct item *add_shell(struct level *lv, const char *label, const char *icon, const char *cmd) {
	struct item *it = add(lv, label, NULL, -1, A_SHELL, 0, NULL);
	if (!it) return NULL;
	snprintf(it->s, sizeof it->s, "%s", cmd);
	if (icon) { snprintf(it->ic, sizeof it->ic, "%s", icon); it->icon = it->ic; }
	return it;
}
static void empty(struct level *lv) { if (!lv->n) { struct item *it = add(lv, "(Empty)", NULL, -1, A_NONE, 0, NULL); if (it) it->disabled = true; } }
static int cmp_item(const void *a, const void *b) {                 /* folders first, then by name, as Windows lists a folder */
	const struct item *x = a, *y = b;
	if ((x->sub == M_DIR) != (y->sub == M_DIR)) return x->sub == M_DIR ? -1 : 1;
	return strcasecmp(x->label, y->label);
}
/* an expanded folder: its subfolders cascade, its files open with their program */
static void build_dir(struct level *lv, const char *dir) {
	snprintf(lv->path, sizeof lv->path, "%s", dir);
	DIR *d = opendir(dir);
	if (d) {
		struct dirent *de;
		while ((de = readdir(d)) && lv->n < MAX_ITEMS) {
			if (de->d_name[0] == '.') continue;
			char full[PATH_MAX], q[700]; snprintf(full, sizeof full, "%s/%s", dir, de->d_name);
			struct stat st; if (stat(full, &st) != 0) continue;
			bool isdir = S_ISDIR(st.st_mode);
			struct item *it = add(lv, de->d_name, isdir ? "@folder16" : NULL, isdir ? M_DIR : -1, isdir ? A_NONE : A_SHELL, 0, NULL);
			if (!it) break;
			quote(q, sizeof q, full);
			if (isdir) snprintf(it->s, sizeof it->s, "%s", full);
			else {
				snprintf(it->s, sizeof it->s, "gio open %s || xdg-open %s", q, q);
				char *ct = g_content_type_guess(full, NULL, 0, NULL), *in = ct ? g_content_type_get_generic_icon_name(ct) : NULL;
				snprintf(it->ic, sizeof it->ic, "%s", in ? in : "text-x-generic"); it->icon = it->ic;
				g_free(ct); g_free(in);
			}
		}
		closedir(d);
	}
	qsort(lv->it, lv->n, sizeof *lv->it, cmp_item);
	for (int i = 0; i < lv->n; i++) if (lv->it[i].ic[0]) lv->it[i].icon = lv->it[i].ic;     /* (the sort moved them: point at their own copy) */
	empty(lv);
}
/* the lines of a command (nmcli, lpstat), each split at its first ':' when asked */
static void build_cmd(struct level *lv, const char *cmd, int kind) {
	FILE *f = popen(cmd, "r"); char line[512];
	while (f && fgets(line, sizeof line, f) && lv->n < MAX_ITEMS) {
		line[strcspn(line, "\n")] = 0; if (!line[0]) continue;
		if (kind == M_NET) {                         /* NAME:UUID: the connection's settings */
			char *c = strrchr(line, ':'); if (!c) continue; *c = 0;
			char e[200]; snprintf(e, sizeof e, "nm-connection-editor --edit=%s || wayhorn-network", c + 1);
			add_shell(lv, line, "network-wired", e);
		} else {                                     /* lpstat -e: a printer's name */
			add_shell(lv, line, "printer", "wayhorn-explorer printers:");
		}
	}
	if (f) pclose(f);
	empty(lv);
}
static const char *display_name(void) {               /* "Log Off Mera...": the user's name as the Start menu shows it */
	static char u[64]; snprintf(u, sizeof u, "%s", username[0] ? username : g_get_user_name());
	return u;
}

static void build(struct level *lv, int menu) {
	lv->menu = menu; lv->n = 0; lv->sel = -1;
	switch (menu) {
	case M_MAIN:
		add(lv, "Default Programs", "@defaults", -1, A_CMD, 0, "wayhorn-explorer --defaultprograms");
		sep(lv);
		add(lv, "Programs", "@programs", M_PROGRAMS, A_NONE, 0, NULL);
		if (CO.favs) add(lv, "Favorites", "@favorites", M_FAVS, A_NONE, 0, NULL);
		add(lv, "Documents", "@documents", M_DOCS, A_NONE, 0, NULL);
		add(lv, "Settings", "@settings", M_SETTINGS, A_NONE, 0, NULL);
		add(lv, "Search", "@search", M_SEARCH, A_NONE, 0, NULL);
		add(lv, "Help and Support", "@help", -1, A_CMD, 0, "wayhorn-help");
		if (CO.run) add(lv, "Run...", "@run", -1, A_CMD, 0, "execbin || wayhorn-startmenu");
		sep(lv);
		if (CO.logoff) {                                       /* Vista logs off at once from here, as from its own menu */
			char lab[100]; snprintf(lab, sizeof lab, "Log Off %s...", display_name());
			for (int i = 0; i < n_pmenu; i++) if (!strcmp(pmenu[i].label, "Log Off")) add(lv, lab, "@logoff", -1, A_POWER, i, NULL);
		}
		add(lv, "Shut Down...", "@shutdown", -1, A_CMD, 0, "wayhorn-shutdown");   /* Vista's "Shut Down Windows" dialog */
		break;
	case M_PROGRAMS:                                          /* the folders first, then the programs, as Vista lists them */
		for (int f = 0; f < F_COUNT; f++) {
			bool any = false; for (int i = 0; i < n_apps && !any; i++) any = apps[i].cat == f;
			if (any) add(lv, folder_name[f], "@folder16", M_FOLDER + f, A_NONE, 0, NULL);
			if (f == F_ACC && CO.admin) add(lv, "Administrative Tools", "@folder16", M_ADMIN, A_NONE, 0, NULL);   /* in its place by name */
		}
		for (int i = 0; i < n_apps; i++) if (apps[i].cat < 0) add(lv, apps[i].name, apps[i].icon, -1, A_APP, i, NULL);
		if (!lv->n) { struct item *it = add(lv, "(Empty)", NULL, -1, A_NONE, 0, NULL); if (it) it->disabled = true; }
		break;
	case M_DOCS:
		add(lv, username[0] ? username : "Home", "user-home", -1, A_CMD, 0, "wayhorn-explorer ~ || xdg-open ~");
		{ struct item *it = add(lv, "Documents", "folder-documents", CO.x_docs ? M_DIR : -1, A_CMD, 0, "wayhorn-explorer ~/Documents || xdg-open ~/Documents");
		  const char *d = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS); if (it) snprintf(it->s, sizeof it->s, "%s", d ? d : g_get_home_dir()); }
		{ struct item *it = add(lv, "Pictures", "folder-pictures", CO.x_pics ? M_DIR : -1, A_CMD, 0, "wayhorn-explorer ~/Pictures || xdg-open ~/Pictures");
		  const char *d = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES); if (it) snprintf(it->s, sizeof it->s, "%s", d ? d : g_get_home_dir()); }
		if (n_rfiles) sep(lv);
		for (int i = 0; i < n_rfiles; i++) add(lv, rfiles[i].name, "text-x-generic", -1, A_RECENT, i, NULL);
		break;
	case M_SETTINGS:
		add(lv, "Control Panel", "preferences-system", CO.x_cpl ? M_CPL : -1, A_CMD, 0, "wayhorn-explorer --controlpanel");
		sep(lv);
		add(lv, "Network Connections", "network-workgroup", CO.x_net ? M_NET : -1, A_CMD, 0, "nm-connection-editor || wayhorn-explorer --controlpanel");
		add(lv, "Printers", "printer", CO.x_prn ? M_PRN : -1, A_CMD, 0, "wayhorn-explorer --printers");
		add(lv, "Taskbar and Start Menu", "preferences-desktop", -1, A_CMD, 0, "wayhorn-taskprops");
		break;
	case M_SEARCH:
		add(lv, "For Files or Folders...", "system-search", -1, A_CMD, 0, "wayhorn-explorer ~");
		break;
	case M_POWER:
		for (int i = 0; i < n_pmenu; i++) add(lv, pmenu[i].label, NULL, -1, A_POWER, i, NULL);
		break;
	case M_ADMIN:                                             /* Wayhorn's administrative tools */
		add_shell(lv, "Device Manager", "%controlpanel/c_devmgr.png", "wayhorn-explorer --devices");
		add_shell(lv, "Task Manager", "utilities-system-monitor", "wayhorn-taskmgr");
		add_shell(lv, "Windows Firewall", "%controlpanel/c_firewall.png", "wayhorn-explorer --firewall");
		add_shell(lv, "Windows Update", "%controlpanel/c_update.png", "wayhorn-explorer --update");
		break;
	case M_FAVS: {                                            /* the bookmarks of the file manager (GTK's), as Explorer's places */
		char p[600], line[1200]; snprintf(p, sizeof p, "%s/gtk-3.0/bookmarks", g_get_user_config_dir());
		FILE *f = fopen(p, "r");
		while (f && fgets(line, sizeof line, f) && lv->n < MAX_ITEMS) {
			line[strcspn(line, "\n")] = 0;
			char *sp = strchr(line, ' '); if (sp) *sp = 0;
			char *path = g_filename_from_uri(line, NULL, NULL); if (!path) continue;
			char q[700]; quote(q, sizeof q, path);
			const char *name = sp && sp[1] ? sp + 1 : strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
			char e[1600]; snprintf(e, sizeof e, "wayhorn-explorer %s || xdg-open %s", q, q);
			add_shell(lv, name, "folder", e);
			g_free(path);
		}
		if (f) fclose(f);
		empty(lv);
		break; }
	case M_CPL:                                               /* the Control Panel's applets (those Wayhorn has) */
		for (int i = 0; i < N_CPAPPS; i++) {
			if (!cpapps[i].cmd || cpapps[i].cmd[0] == '@') continue;
			char ic[300]; snprintf(ic, sizeof ic, "%%controlpanel/c_%s.png", cpapps[i].icon);
			add_shell(lv, cpapps[i].label, ic, cpapps[i].cmd);
		}
		break;
	case M_NET: build_cmd(lv, "nmcli -t -f NAME,UUID connection show 2>/dev/null", M_NET); break;
	case M_PRN: build_cmd(lv, "lpstat -e 2>/dev/null", M_PRN); break;
	default:                                                   /* an All Programs folder */
		for (int i = 0; i < n_apps; i++) if (apps[i].cat == menu - M_FOLDER) add(lv, apps[i].name, apps[i].icon, -1, A_APP, i, NULL);
	}
}

/* ---------- geometry ---------- */

static int row_h(const struct level *lv, int i) {
	if (lv->it[i].sep) return lv->menu == M_MAIN ? SEP_MAIN : SEP_SUB;
	return lv->menu == M_MAIN && !CO.small ? ROW_MAIN : ROW_SUB;
}
static int main_w(void) { return CO.small ? MAIN_W_SMALL : MAIN_W; }
static bool scrolling_kind(int menu) { return CO.scroll && (menu == M_PROGRAMS || menu == M_ADMIN || menu >= M_FOLDER); }   /* "Scroll programs" */

static void measure_main(struct level *lv) {
	int h = 2; for (int i = 0; i < lv->n; i++) h += row_h(lv, i);
	lv->w = main_w(); lv->h = h; lv->x = 0; lv->y = sh - h; lv->cols = 1; lv->rows_per_col = lv->n; lv->col_w = main_w();
}
/* a submenu: as wide as its longest label; one column, or several side by side when it is taller than the room (as Windows does) */
static void measure_sub(struct level *lv, const struct level *parent, int pitem) {
	int tw = 0;
	for (int i = 0; i < lv->n; i++) if (!lv->it[i].sep) { int w = ui_text_width(ui_font, lv->it[i].label); if (w > tw) tw = w; }
	lv->col_w = 27 + tw + 30; if (lv->col_w < 140) lv->col_w = 140; if (lv->col_w > 360) lv->col_w = 360;
	int max_rows = (sh - 2) / ROW_SUB; if (max_rows < 1) max_rows = 1;
	lv->scrolls = false;
	if (scrolling_kind(lv->menu) && lv->n > max_rows) {              /* one column with an arrow above and below */
		lv->scrolls = true; lv->cols = 1; lv->rows_per_col = lv->n;
		lv->vis = (sh - 2 - 2 * ARROW_H) / ROW_SUB; if (lv->vis < 1) lv->vis = 1;
		if (lv->top > lv->n - lv->vis) lv->top = lv->n - lv->vis;
		if (lv->top < 0) lv->top = 0;
		lv->w = lv->col_w + 2; lv->h = 2 + 2 * ARROW_H + lv->vis * ROW_SUB;
	} else {
	lv->cols = (lv->n + max_rows - 1) / max_rows; if (lv->cols < 1) lv->cols = 1;
	lv->rows_per_col = (lv->n + lv->cols - 1) / lv->cols;
	int h = 2; for (int i = 0; i < lv->rows_per_col && i < lv->n; i++) h += row_h(lv, i);
	lv->w = lv->cols * lv->col_w + 2; lv->h = h;
	}
	int ry = parent->y + 1; for (int i = 0; i < pitem; i++) ry += row_h(parent, i);
	int pcol = parent->cols > 1 ? pitem / parent->rows_per_col : 0;
	if (parent->scrolls) ry = parent->y + 1 + ARROW_H + (pitem - parent->top) * ROW_SUB;
	if (parent->cols > 1) { ry = parent->y + 1; for (int i = pcol * parent->rows_per_col; i < pitem; i++) ry += row_h(parent, i); }
	/* it overlaps the parent's right border, as in Vista (the main menu's 186 px include its borders, a submenu's columns do not) */
	lv->x = parent->menu == M_MAIN ? parent->x + main_w() - 1 : parent->x + (pcol + 1) * parent->col_w + 1;
	lv->y = ry - 1;
	if (lv->y + lv->h > sh) lv->y = sh - lv->h;
	if (lv->y < 0) lv->y = 0;
}
static struct rect row_rect(const struct level *lv, int i) {
	if (lv->scrolls) {
		if (i < lv->top || i >= lv->top + lv->vis) return (struct rect){ 0, 0, 0, 0 };
		return (struct rect){ lv->x + 1, lv->y + 1 + ARROW_H + (i - lv->top) * ROW_SUB, lv->col_w, ROW_SUB };
	}
	int col = lv->cols > 1 ? i / lv->rows_per_col : 0, first = col * lv->rows_per_col;
	int y = lv->y + 1; for (int k = first; k < i; k++) y += row_h(lv, k);
	return (struct rect){ lv->x + 1 + col * lv->col_w, y, lv->col_w, row_h(lv, i) };
}

/* ---------- opening and closing levels ---------- */

static void open_sub(int lvl, int item) {          /* level lvl's item opens its submenu as level lvl+1 (closing what was deeper) */
	depth = lvl + 1;
	if (item < 0 || lvl + 1 >= MAX_LEVELS) return;
	const struct item *it = &L[lvl].it[item];
	if (it->sub < 0 || it->disabled) return;
	L[lvl + 1].top = 0;
	if (it->sub == M_DIR) { struct level *nl = &L[lvl + 1]; nl->menu = M_DIR; nl->n = 0; nl->sel = -1; build_dir(nl, it->s); }
	else build(&L[lvl + 1], it->sub);
	measure_sub(&L[lvl + 1], &L[lvl], item);
	depth = lvl + 2;
}

void classic_open(void) {
	load_options();
	build(&L[0], M_MAIN);
	depth = 1;
	sh = 0;                                         /* measured on the first draw, once the height is known */
}

/* ---------- drawing ---------- */

static cairo_surface_t *asset_icon(const char *name, int size) {
	static struct { char name[32]; cairo_surface_t *s; } cache[32]; static int n;
	for (int i = 0; i < n; i++) if (!strcmp(cache[i].name, name)) return cache[i].s;
	char p[700]; snprintf(p, sizeof p, "%s/startmenu/classic/%s.png", ui_assets_dir(), name);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (!s) {                                   /* the art is not extracted: a theme icon with a similar meaning */
		static const char *fb[][2] = { { "defaults", "preferences-desktop-default-applications" }, { "programs", "applications-other" },
			{ "documents", "folder-documents" }, { "settings", "preferences-system" }, { "search", "system-search" },
			{ "help", "help-browser" }, { "run", "system-run" }, { "shutdown", "system-shutdown" }, { "folder16", "folder" },
			{ "logoff", "system-log-out" }, { "favorites", "user-bookmarks" } };
		char base[32]; snprintf(base, sizeof base, "%s", name);
		size_t bl = strlen(base); if (bl > 2 && !strcmp(base + bl - 2, "16") && strcmp(base, "folder16")) base[bl - 2] = 0;   /* "run16": run's small one */
		for (size_t k = 0; k < sizeof fb / sizeof *fb; k++) if (!strcmp(fb[k][0], base)) s = ui_icon_or_app(fb[k][1], size);
		if (s) s = cairo_surface_reference(s);
	}
	if (n < 32) { snprintf(cache[n].name, sizeof cache[n].name, "%s", name); cache[n++].s = s; }
	return s;
}
static cairo_surface_t *asset_file(const char *rel) {    /* any picture of the assets (the Control Panel's icons) */
	static struct { char name[64]; cairo_surface_t *s; } cache[64]; static int n;
	for (int i = 0; i < n; i++) if (!strcmp(cache[i].name, rel)) return cache[i].s;
	char p[700]; snprintf(p, sizeof p, "%s/%s", ui_assets_dir(), rel);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (n < 64) { snprintf(cache[n].name, sizeof cache[n].name, "%s", rel); cache[n++].s = s; }
	return s;
}
static void draw_icon(cairo_t *cr, const char *icon, double x, double y, int size) {
	if (!icon) return;
	cairo_surface_t *s = icon[0] == '@' ? asset_icon(icon + 1, size) : icon[0] == '%' ? asset_file(icon + 1) : ui_icon_or_app(icon, size);
	if (!s) return;
	double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s);
	cairo_save(cr);
	cairo_translate(cr, x, y);
	if (iw > 0 && (iw != size || ih != size)) cairo_scale(cr, size / iw, size / ih);
	cairo_set_source_surface(cr, s, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_restore(cr);
}
static void draw_arrow(cairo_t *cr, double x, double y, bool white) {   /* the black (or, selected, white) submenu triangle */
	cairo_move_to(cr, x, y - 4); cairo_line_to(cr, x + 4, y); cairo_line_to(cr, x, y + 4); cairo_close_path(cr);
	if (white) cairo_set_source_rgb(cr, 1, 1, 1); else cairo_set_source_rgb(cr, 0, 0, 0);
	cairo_fill(cr);
}
/* the banner: Vista's blue gradient, and the name written upwards along it */
static void draw_banner(cairo_t *cr, double x, double y, double w, double h) {
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	cairo_pattern_add_color_stop_rgb(g, 0.00, 2 / 255.0, 158 / 255.0, 251 / 255.0);
	cairo_pattern_add_color_stop_rgb(g, 0.30, 2 / 255.0, 158 / 255.0, 251 / 255.0);
	cairo_pattern_add_color_stop_rgb(g, 1.00, 1 / 255.0, 24 / 255.0, 146 / 255.0);
	cairo_rectangle(cr, x, y, w, h); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	PangoLayout *pl = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string("Segoe UI 13");
	pango_layout_set_font_description(pl, fd);
	pango_layout_set_text(pl, "Wayhorn Shell", -1);           /* regular weight, as "Windows Vista" is */
	int tw, th; pango_layout_get_pixel_size(pl, &tw, &th);
	cairo_save(cr);
	cairo_translate(cr, x + (w - th) / 2.0 + 0.5, y + h - 6);     /* read bottom to top, 6 px above the bottom */
	cairo_rotate(cr, -M_PI / 2);
	cairo_set_source_rgb(cr, 1, 1, 1);
	pango_cairo_show_layout(cr, pl);
	cairo_restore(cr);
	pango_font_description_free(fd); g_object_unref(pl);
}
static void draw_level(cairo_t *cr, int lvl) {
	struct level *lv = &L[lvl];
	bool main = lv->menu == M_MAIN;
	cairo_rectangle(cr, lv->x, lv->y, lv->w, lv->h); cairo_set_source_rgb(cr, 240 / 255.0, 240 / 255.0, 240 / 255.0); cairo_fill(cr);
	cairo_rectangle(cr, lv->x + 0.5, lv->y + 0.5, lv->w - 1, lv->h - 1); cairo_set_source_rgb(cr, 160 / 255.0, 160 / 255.0, 160 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	bool small = main && CO.small;
	if (main && !small) draw_banner(cr, lv->x + 1, lv->y + 1, BANNER_W, lv->h - 2);
	if (lv->scrolls) {                                   /* the arrows of a scrolling column: grey when there is nothing more that way */
		for (int k = 0; k < 2; k++) {
			double ay = k ? lv->y + lv->h - 1 - ARROW_H : lv->y + 1;
			add_hit(HK_CLASSIC, lvl * 1000 + (k ? SCROLL_DOWN : SCROLL_UP), (struct rect){ lv->x + 1, ay, lv->w - 2, ARROW_H });
			bool more = k ? lv->top + lv->vis < lv->n : lv->top > 0;
			double cx = lv->x + lv->w / 2.0, cy = ay + ARROW_H / 2.0;
			if (k) { cairo_move_to(cr, cx - 4, cy - 2); cairo_line_to(cr, cx + 4, cy - 2); cairo_line_to(cr, cx, cy + 2); }
			else { cairo_move_to(cr, cx - 4, cy + 2); cairo_line_to(cr, cx + 4, cy + 2); cairo_line_to(cr, cx, cy - 2); }
			cairo_close_path(cr); cairo_set_source_rgb(cr, more ? 0 : 0.6, more ? 0 : 0.6, more ? 0 : 0.6); cairo_fill(cr);
		}
	}
	for (int i = 0; i < lv->n; i++) {
		struct item *it = &lv->it[i];
		struct rect r = row_rect(lv, i);
		if (r.w <= 0) continue;                          /* scrolled out of a scrolling column */
		if (main && !small) { r.x += BANNER_W; r.w -= BANNER_W + 2; }
		else if (small) r.w -= 2;
		if (it->sep && small) {                          /* small icons: one grey line across */
			cairo_rectangle(cr, lv->x + 1, r.y + 4, lv->w - 2, 1); cairo_set_source_rgb(cr, 160 / 255.0, 160 / 255.0, 160 / 255.0); cairo_fill(cr);
			continue;
		}
		if (it->sep) {                                   /* an etched line */
			double sx = main ? lv->x + 25 : r.x + 1, sw = main ? lv->w - 28 : r.w - 2, ly = r.y + r.h / 2.0;
			cairo_rectangle(cr, sx, floor(ly) - 1, sw, 1); cairo_set_source_rgb(cr, 160 / 255.0, 160 / 255.0, 160 / 255.0); cairo_fill(cr);
			cairo_rectangle(cr, sx, floor(ly), sw, 1); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
			continue;
		}
		bool selected = lv->sel == i;
		if (selected && !it->disabled) { cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_set_source_rgb(cr, 51 / 255.0, 153 / 255.0, 255 / 255.0); cairo_fill(cr); }
		add_hit(HK_CLASSIC, lvl * 1000 + i, r);
		double fg = it->disabled ? 0.55 : selected ? 1 : 0;
		if (small) {
			char ic[40]; const char *icn = it->icon;
			if (icn && icn[0] == '@') { snprintf(ic, sizeof ic, "%s16", icn); icn = ic; }
			draw_icon(cr, icn, lv->x + 3, r.y + 2, 16);
			ui_text(cr, ui_font, it->label, lv->x + 27, r.y + 2, lv->w - 27 - 18, 0, fg, fg, fg, 1, false);
			if (it->sub >= 0) draw_arrow(cr, lv->x + lv->w - 10, r.y + r.h / 2.0, selected);
		} else if (main) {
			draw_icon(cr, it->icon, lv->x + 25, r.y, 32);
			ui_text(cr, ui_font, it->label, lv->x + 64, r.y + (r.h - 16) / 2.0, lv->w - 64 - 18, 0, fg, fg, fg, 1, false);
			if (it->sub >= 0) draw_arrow(cr, lv->x + 177, r.y + r.h / 2.0, selected);
		} else {
			draw_icon(cr, it->icon, r.x + 4, r.y + 2, 16);
			ui_text(cr, ui_font, it->label, r.x + 26, r.y + 2, r.w - 26 - 18, 0, fg, fg, fg, 1, false);
			if (it->sub >= 0) draw_arrow(cr, r.x + r.w - 9, r.y + r.h / 2.0, selected);
		}
	}
}

void classic_draw(cairo_t *cr, int surf_w, int surf_h) {
	(void)surf_w;
	if (sh != surf_h) {                              /* the height is known (or changed): lay the open levels out again */
		sh = surf_h;
		measure_main(&L[0]);
		for (int l = 1; l < depth; l++) { int it = L[l - 1].sel; if (it < 0) { depth = l; break; } measure_sub(&L[l], &L[l - 1], it); }
	}
	for (int l = 0; l < depth; l++) draw_level(cr, l);
}

/* ---------- input ---------- */

static void run(int lvl, int i) {
	const struct item *it = &L[lvl].it[i];
	if (it->disabled || it->sep) return;
	if (it->sub >= 0) { L[lvl].sel = i; open_sub(lvl, i); if (depth > lvl + 1) L[lvl + 1].sel = -1; return; }
	switch (it->act) {
	case A_CMD: spawn_shell(it->cmd); break;
	case A_APP: if (it->arg >= 0 && it->arg < n_apps) launch_entry(&apps[it->arg]); break;
	case A_RECENT: open_recent_file(it->arg); break;
	case A_POWER: spawn_shell(pmenu[it->arg].cmd); break;
	case A_SHELL: spawn_shell(it->s); break;
	default: return;
	}
	pending_hide = true;
}

/* a scrolling column moves by n items; what was opened from it closes */
static void classic_scroll_level(int lvl, int n) {
	struct level *lv = &L[lvl];
	if (!lv->scrolls) return;
	int t = lv->top + n; if (t > lv->n - lv->vis) t = lv->n - lv->vis; if (t < 0) t = 0;
	if (t == lv->top) return;
	lv->top = t; depth = lvl + 1;
}
bool classic_wheel(int dir) {                     /* the wheel scrolls the deepest scrolling column */
	for (int l = depth - 1; l >= 0; l--) if (L[l].scrolls) { classic_scroll_level(l, dir * 3); return true; }
	return false;
}
void classic_hover(void) {                        /* pointing at an item selects it, and opens (or closes) the submenus after it */
	if (hov.kind != HK_CLASSIC) return;
	int lvl = hov.idx / 1000, i = hov.idx % 1000;
	if (lvl < depth && (i == SCROLL_UP || i == SCROLL_DOWN)) { classic_scroll_level(lvl, i == SCROLL_UP ? -1 : 1); return; }
	if (lvl >= depth || i >= L[lvl].n || L[lvl].it[i].sep) return;
	L[lvl].sel = i;
	open_sub(lvl, i);
	if (depth > lvl + 1) L[lvl + 1].sel = -1;
}

void classic_activate(int idx) {
	int lvl = idx / 1000, i = idx % 1000;
	if (lvl < depth && (i == SCROLL_UP || i == SCROLL_DOWN)) { classic_scroll_level(lvl, i == SCROLL_UP ? -1 : 1); return; }
	if (lvl < depth && i < L[lvl].n) run(lvl, i);
}

static int step(const struct level *lv, int from, int dir) {     /* the next item that is not a separator */
	if (lv->n == 0) return -1;
	int i = from;
	for (int k = 0; k < lv->n; k++) { i = (i + dir + lv->n) % lv->n; if (!lv->it[i].sep) return i; }
	return from;
}
static void keep_visible(struct level *lv) {
	if (!lv->scrolls || lv->sel < 0) return;
	if (lv->sel < lv->top) lv->top = lv->sel;
	if (lv->sel >= lv->top + lv->vis) lv->top = lv->sel - lv->vis + 1;
}
void classic_key(xkb_keysym_t sym) {
	int lvl = depth - 1;
	struct level *lv = &L[lvl];
	if (lvl > 0 && lv->sel < 0 && sym != XKB_KEY_Escape && sym != XKB_KEY_Left) { lvl--; lv = &L[lvl]; }   /* the open submenu has no selection yet */
	switch (sym) {
	case XKB_KEY_Escape: if (depth > 1) depth--; else pending_hide = true; return;
	case XKB_KEY_Down: lv->sel = step(lv, lv->sel < 0 ? -1 : lv->sel, 1); depth = lvl + 1; keep_visible(lv); return;
	case XKB_KEY_Up: lv->sel = step(lv, lv->sel < 0 ? 0 : lv->sel, -1); depth = lvl + 1; keep_visible(lv); return;
	case XKB_KEY_Right:
		if (lv->sel >= 0 && lv->it[lv->sel].sub >= 0) { open_sub(lvl, lv->sel); if (depth > lvl + 1) L[lvl + 1].sel = step(&L[lvl + 1], -1, 1); }
		return;
	case XKB_KEY_Left: if (depth > 1) { depth--; } return;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: case XKB_KEY_space:
		if (lv->sel >= 0) { run(lvl, lv->sel); if (depth > lvl + 1) L[lvl + 1].sel = step(&L[lvl + 1], -1, 1); }
		return;
	default: break;
	}
	/* a letter: the next item starting with it (Windows' menus also use the underlined letter; first letters are enough here) */
	char want = 0;
	if (sym >= XKB_KEY_a && sym <= XKB_KEY_z) want = (char)(sym - XKB_KEY_a + 'a');
	else if (sym >= XKB_KEY_A && sym <= XKB_KEY_Z) want = (char)(sym - XKB_KEY_A + 'a');
	if (!want) return;
	for (int k = 1; k <= lv->n; k++) {
		int i = (lv->sel + k + lv->n) % lv->n;
		if (lv->it[i].sep) continue;
		char c = lv->it[i].label[0]; if (c >= 'A' && c <= 'Z') c += 32;
		if (c == want) { lv->sel = i; depth = lvl + 1; return; }
	}
}
