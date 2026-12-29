/* wayhorn-explorer: menus (xdg popups drawn like Vista's) and the address bar's arrows.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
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
#include "darken_on.h"                  /* the applets' pages were drawn for white */
#include "../dtcpl.c"
#include "../uacpl.c"
#include "../pwcpl.c"
#include "../apcpl.c"
#include "../burn.c"
#include "../volumes.c"
#include "../saferemove.c"
#include "../dpcpl.c"
#include "../prcpl.c"
#include "../wscpl.c"                    /* Wayhorn Settings */
#include "../perfcpl.c"                  /* Performance Information and Tools */
#include "darken_off.h"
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
static bool page_window(void) { return wset_mode || perf_mode || dfp_mode || ow_mode || pr_mode || ap_mode || apd_mode || srh_mode || bnp_mode || bnw_mode || games_mode || system_mode || welcome_mode || cp_mode || dt_mode || dtset_mode || tzset_mode || inetset_mode || power_mode || pf_mode || list_mode || dm_mode || cd_mode; }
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
/* "Open this folder as root": a second Explorer, started by pkexec (which shows our User Account Control box) through
 * tools/wayhorn-explorer-root.sh. Not offered to root itself, in a file dialog, or where pkexec is missing. */
static bool root_can(void) {
	static int can = -1;
	if (can < 0) { char *a = g_find_program_in_path("pkexec"), *b = g_find_program_in_path("wayhorn-explorer-root"); can = a && b && geteuid() != 0; g_free(a); g_free(b); }
	return can && !chooser && cwd[0] == '/';
}
static GPid root_kids[16]; static int n_root;
static void open_as_root(const char *dir) {
	for (int i = 0; i < 16; i++) if (root_kids[i] > 0 && waitpid(root_kids[i], NULL, WNOHANG)) root_kids[i] = 0;   /* those closed since */
	const char *rt = getenv("XDG_RUNTIME_DIR"), *wd = getenv("WAYLAND_DISPLAY"), *as = getenv("WAYHORN_ASSETS");
	char *h = g_find_program_in_path("wayhorn-explorer-root"); if (!wd) wd = "wayland-0";
	char *sock = wd[0] == '/' ? g_strdup(wd) : g_build_filename(rt ? rt : "/", wd, NULL), *look = g_build_filename(g_get_user_config_dir(), "wayhorn", "appearance", NULL);
	char *av[] = { "pkexec", h, sock, look, (char *)(as ? as : ""), (char *)dir, NULL };
	GPid pid;                                                            /* a child of ours, not an orphan (GLib's usual way): pkexec turns those away */
	if (h && g_spawn_async("/", av, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid, NULL)) root_kids[n_root++ % 16] = pid;
	g_free(h); g_free(sock); g_free(look);
}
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
		if (root_can()) { it(p, "Open this &folder as root", A_ASROOT, true, !menu_shift); p->items[p->n - 1].icon = "shield"; }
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
			if (root_can()) { it(p, "Open this &folder as root", A_ASROOT, true, false); p->items[p->n - 1].icon = "shield"; }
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
	int w = p->w, h = p->h; bool dk = ui_dark();
	ui_dark_text(dk);
	if (dk) cairo_set_source_rgb(cr, DKM_EDGE); else cairo_set_source_rgb(cr, 150 / 255.0, 150 / 255.0, 150 / 255.0); cairo_paint(cr);
	if (dk) cairo_set_source_rgb(cr, DKM_FACE); else ui_set_face(cr); cairo_rectangle(cr, 1, 1, w - 2, h - 2); cairo_fill(cr);
	/* the slider track and its thumb at the current view */
	cairo_rectangle(cr, 21.5, 13.5, 4, h - 42); if (dk) cairo_set_source_rgb(cr, 0.12, 0.12, 0.13); else cairo_set_source_rgb(cr, 0.94, 0.95, 0.96); cairo_fill_preserve(cr); if (dk) cairo_set_source_rgb(cr, 0.40, 0.42, 0.46); else cairo_set_source_rgb(cr, 0.55, 0.58, 0.63); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	double ty = view_row_c[view_mode];
	rrect(cr, 13.5, ty - 5.5, 20, 10, 4.5); cairo_pattern_t *tg = cairo_pattern_create_linear(0, ty - 5, 0, ty + 6);
	cairo_pattern_add_color_stop_rgb(tg, 0, 0.55, 0.78, 0.95); cairo_pattern_add_color_stop_rgb(tg, 1, 0.20, 0.50, 0.85);
	cairo_set_source(cr, tg); cairo_fill_preserve(cr); cairo_pattern_destroy(tg); cairo_set_source_rgb(cr, 0.25, 0.42, 0.65); cairo_stroke(cr);
	if (dk) cairo_set_source_rgb(cr, 0.6, 0.6, 0.65); else cairo_set_source_rgb(cr, 0.35, 0.35, 0.40); cairo_set_line_width(cr, 1); cairo_set_dash(cr, (double[]){ 1, 1 }, 2, 0);       /* the dotted focus box */
	cairo_rectangle(cr, 3.5, 3.5, 32, h - 8); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0);
	if (dk) cairo_set_source_rgb(cr, DKM_RULE); else cairo_set_source_rgb(cr, 0.86, 0.87, 0.89);    /* the light rules between the lower rows */
	for (int i = 4; i < 7; i++) { double ly = floor((view_row_c[i - 1] + view_row_c[i]) / 2) + 0.5; cairo_rectangle(cr, 40, ly, w - 46, 1); cairo_fill(cr); }
	for (int i = 0; i < 7; i++) {
		double cy = view_row_c[i], half = i == 0 ? 20 : 15;
		if (i == p->hover) {
			ui_glass_hover(cr, 40, cy - half, w - 44, 2 * half, 3, 0);
		}
		draw_icon(cr, p->items[i].icon, 16, 49, cy - 8);
		ui_text_mn(cr, view_mode == i ? ui_font_bold : ui_font, p->items[i].label, 70, cy - 8, w - 76, 0, 0, 0, 0, 1, false);
	}
	ui_dark_text(false);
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
	bool xc = ui_classic(), dk = !xc && ui_dark();
	ui_dark_text(dk);                                                   /* dark: Media Center's black menu, light text */
	if (xc) ui_classic_edge(cr, 0, 0, w, h, 0, true);                  /* classic (the VM): raised face, no gutter */
	else {
	if (dk) cairo_set_source_rgb(cr, DKM_EDGE); else cairo_set_source_rgb(cr, 150 / 255.0, 150 / 255.0, 150 / 255.0); cairo_paint(cr);   /* the thin grey border */
	if (dk) cairo_set_source_rgb(cr, DKM_FACE); else ui_set_face(cr); cairo_rectangle(cr, 1, 1, w - 2, h - 2); cairo_fill(cr);
	if (dk) cairo_set_source_rgb(cr, DKM_RULE); else cairo_set_source_rgb(cr, 227 / 255.0, 227 / 255.0, 227 / 255.0); cairo_rectangle(cr, 28, 1, 1, h - 2); cairo_fill(cr);   /* the gutter divider */
	}
	for (int i = 0; i < p->n; i++) {
		struct mitem *m = &p->items[i];
		double y = row_y(p, i);
		bool hl = i == p->hover && m->enabled;
		if (m->sep_before && xc) { cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, 4, y - 5, w - 8, 1); cairo_fill(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 4, y - 4, w - 8, 1); cairo_fill(cr); }
		else if (m->sep_before) { if (dk) cairo_set_source_rgb(cr, DKM_RULE); else cairo_set_source_rgb(cr, 220 / 255.0, 220 / 255.0, 220 / 255.0); cairo_rectangle(cr, 30, y - 5, w - 34, 1); cairo_fill(cr); }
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
			if (dk) cairo_set_source_rgb(cr, 0.13, 0.22, 0.35); else cairo_set_source_rgb(cr, 230 / 255.0, 238 / 255.0, 251 / 255.0); cairo_fill_preserve(cr);
			if (dk) cairo_set_source_rgb(cr, 0.30, 0.45, 0.68); else cairo_set_source_rgb(cr, 199 / 255.0, 214 / 255.0, 238 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			if (dk) cairo_set_source_rgb(cr, 0.75, 0.86, 1.0); else cairo_set_source_rgb(cr, 26 / 255.0, 35 / 255.0, 122 / 255.0);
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
			{ double av = m->enabled ? 0.12 : 0.6; double ar = av, ag = av, ab = av; if (dk) ui_dark_rgb(&ar, &ag, &ab); cairo_set_source_rgb(cr, ar, ag, ab); } cairo_new_path(cr);
			cairo_move_to(cr, w - 14, y + 7); cairo_line_to(cr, w - 9, y + 11); cairo_line_to(cr, w - 14, y + 15); cairo_close_path(cr); cairo_fill(cr);
		}
	}
	ui_dark_text(false);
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
			switch (m->act) { case A_CUT: case A_PASTE: case A_UNDO: case A_DELETE: case A_RENAME: case A_EDIT: case A_PRINT: case A_ROT_CW: case A_ROT_CCW: case A_SETWALL: case A_SHORTCUT: case A_PROPS: case A_TERMINAL: case A_ASROOT: m->enabled = false; break; default: break; }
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
	note_recent(path, ai);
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
		GString *cmd = g_string_new(NULL); { char *qc = g_shell_quote(cwd), *qo = g_shell_quote(out); g_string_printf(cmd, "cd %s && zip -qr %s --", qc, qo); g_free(qc); g_free(qo); }   /* quoted: names may hold apostrophes */
		for (guint i = 0; i < src->len; i++) { char *b = g_path_get_basename(g_ptr_array_index(src, i)), *qb = g_shell_quote(b); g_string_append_printf(cmd, " %s", qb); g_free(qb); g_free(b); }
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
	case A_EDIT: if (e) { static const char *const ed[] = { "gimp", "pinta", "krita", "kolourpaint", NULL }; char cmd[PATH_MAX + 32]; for (int i = 0; ed[i]; i++) { char *x = g_find_program_in_path(ed[i]); if (x) { g_free(x); char *qe = g_shell_quote(e->path); snprintf(cmd, sizeof cmd, "%s %s", ed[i], qe); g_free(qe); if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); } break; } } } break;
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
		if (drive_sel >= 0) { char cmd[2 * PATH_MAX + 64]; char *qm = g_shell_quote(drives[drive_sel].mount); snprintf(cmd, sizeof cmd, "gio mount -e %s || umount %s", qm, qm); g_free(qm); if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); } } break;
	case A_DRV_COPY: if (drive_sel >= 0 && drives[drive_sel].mount[0] == '/') { if (clip) g_ptr_array_free(clip, TRUE); clip = g_ptr_array_new_with_free_func(g_free); g_ptr_array_add(clip, g_strdup(drives[drive_sel].mount)); clip_cut = false; clip_set_selection(); } break;
	case A_DM_UPDATE: if (system("wayhorn-explorer --drvupdate &")) {} break;
	case A_DM_DISABLE: { snprintf(dp_drv, sizeof dp_drv, "%s", dm_sel_driver()); drv_toggle(); break; }
	case A_DM_SCAN: dm_load(); break;
	case A_DM_EXIT: G.running = false; break;
	case A_DM_HELP: if (system("xdg-open https://wiki.gentoo.org/wiki/Device_drivers >/dev/null 2>&1 &")) {} break;
	case A_DM_ABOUT: if (system("wayhorn-dialog --about 'Device Manager' --icon computer --text='The hardware of this computer, as lspci, sysfs and /proc describe it.' >/dev/null 2>&1 &")) {} break;
	case A_DM_PROPS: dm_open_props(dm_sel); break;
	case A_DRV_PROPS: if (drive_sel >= 0 && drives[drive_sel].mount[0] == '/') { char self[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n > 0) { self[n] = 0; if (fork() == 0) { setsid(); execl(self, self, "--props", drives[drive_sel].mount, (char *)NULL); _exit(127); } } } break;
	case A_SYSPROPS: { char self[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n > 0) { self[n] = 0; if (fork() == 0) { setsid(); execl(self, self, "--system", (char *)NULL); _exit(127); } } break; }
	case A_UNINSTALL: try_launch(uninstall_cmds); break;
	case A_MAPDRIVE: try_launch(mapdrive_cmds); break;
	case A_COL0: case A_COL1: case A_COL2: case A_COL3: case A_COL4: case A_COL5: { int c = act - A_COL0; if (c) col_show[c] = !col_show[c]; if (sort_col == c && !col_show[c]) sort_col = 0; sort_entries(); break; }
	case A_PREVPANE: prev_pane = !prev_pane; layout_compute(); break;
	case A_CLOSE: G.running = false; break;
	case A_ASROOT: open_as_root(e && e->dir ? e->path : cwd); break;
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

