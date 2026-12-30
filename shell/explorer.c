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
#include "wlloop.h"
#include "keyrep.h"
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "glass.h"
#include "plexhdr.h"
#include "winbuf.h"
#include "arcfs.h"
#include "winsat.h"
#include <sys/wait.h>
#include "logon.h"
#include "bluetooth.h"
#include "thumbs.h"
#include "newitems.h"
#include "xdg-shell-client-protocol.h"
#include "tbprogress.h"

/* every window's title is noted: the taskbar shows an operation's progress on the button of the window it runs in */
static struct { void *top; char s[300]; } win_titles[2];
static void note_title(struct xdg_toplevel *t, const char *s) {
	int i = win_titles[0].top == t || !win_titles[0].top ? 0 : 1;
	win_titles[i].top = t; snprintf(win_titles[i].s, sizeof win_titles[i].s, "%s%s", getenv("WAYHORN_ROOT") ? "Administrator: " : "", s);   /* (as Vista marks an elevated window) */
	xdg_toplevel_set_title(t, win_titles[i].s);
}
#define xdg_toplevel_set_title note_title

/* with a Longhorn visual style (it has build 4074's round Back button) the window is the build's: a 52 px header (the round
 * Back / Forward, the folder's name and where it is, the search lens and the Favorites star) and an 84 px band with the
 * File Edit View Tools Help menus and "N items in this folder", in place of the glass row and the command bar (VM) */
static bool lhx;
static bool plx;                       /* and it is build 4029's (Plex): its own header and band (plexhdr.h) */
static bool m48;                       /* or build 5048's: silver, its own header, bands and details (lh5048.c); lhx is on too */
static bool crb;                       /* crx from a Vista theme (tools/vista-theme.py): the same tall band, no status bar */
static bool crx;                       /* the Crystal style in a folder window: the blue curtain holds the details, a status bar below */
static bool win_maxed;                 /* the compositor says the window is maximized */
static bool top_drawn;                 /* this frame drew the glass row (or build 4074's header): it is the window's glass */
#define TOP_H   (plx ? PLEX_TOP : m48 ? 30 : lhx ? 52 : 32) /* the glass row: back / forward, address, search */
#define CB_H    (games_mode ? 31 : plx ? 118 : m48 ? 47 : lhx ? 84 : crx && det_pane ? 101 : 31) /* the command bar */
static bool nav_pane = true, det_pane = true, prev_pane;        /* Organize > Layout */
#define PREV_W  260                 /* the Preview pane */
#define LIST_R  (G.w - (prev_pane ? PREV_W : 0))        /* the right edge of the file list */
static bool folders_open, games_mode;
/* the Longhorn builds have the Folders pane as a column of its own, from the header down, beside the band (VM); 4074 keeps the
 * links (and its "Filter by" box) in a second column, which a narrow window drops */
#define TREE_COL (lhx && nav_pane && folders_open ? (m48 ? 201 : 168) : 0)
#define LINKS_W (!TREE_COL ? 168 : plx || m48 || G.w < 660 ? 0 : 150)
#define NAV_W   (nav_pane ? TREE_COL + LINKS_W : 0)         /* the Favorite Links pane */
#define TREE_W  (TREE_COL ? TREE_COL : NAV_W)               /* how wide the Folders tree is */
#define TREE_HD 24                                          /* that column's title, with its close button */
#define LK_Y    (lhx && !plx && !m48 && !computer ? 60 : 31)        /* where the links start: under "Filter by" and their title */
#define HDR_H   23          /* column headers */
/* chooser mode: this window is an Open / Save dialog for other programs (the file chooser portal starts it) */
static int chooser;                                    /* 0 = a normal window, 1 = open, 2 = save, 3 = pick a folder */
static bool ch_multi, ch_accepted; static char ch_name[256], ch_filter_label[80]; static char **ch_pats;
static char ch_title[120];
#define CH_BAR  70
#define DET_H   (chooser ? CH_BAR : crx ? (crb ? 0 : 23) : (det_pane ? (m48 ? 68 : 70) : 0))          /* the details pane, or the chooser's bottom bar */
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

/* ---------- the parts, in order (shell/explorer/) ---------- */
#include "explorer/folder.c"
#include "explorer/nav.c"
#include "explorer/draw.c"
#include "explorer/views.c"
#include "explorer/computer.c"
#include "explorer/lh5048.c"
#include "explorer/cpanel.c"
#include "explorer/update.c"
#include "explorer/fileops.c"
#include "explorer/progbox.c"
#include "explorer/props.c"
#include "explorer/archive.c"
#include "explorer/menus.c"
#include "explorer/dnd.c"
#include "explorer/games.c"

#include "explorer/darken_on.h"
#include "memento.c"
#include "explorer/darken_off.h"

#include "explorer/input.c"

/* ---------- window ---------- */

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); G.configured = true; rebuild_vis(); redraw(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) {
	(void)d; (void)t;
	win_maxed = ui_states_maximized(s);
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
		else if (!strcmp(argv[i], "--system")) { if (ui_longhorn()) execlp("wayhorn-sysdm", "wayhorn-sysdm", (char *)NULL); system_mode = true; }   /* the Longhorn builds had no System page: System Properties */
		else if (!strcmp(argv[i], "--games")) games_mode = true;
		else if (!strcmp(argv[i], "--memento")) { games_mode = mm_mode = true; if (i + 1 < argc && argv[i + 1][0] != '-') mm_arg = argv[++i]; }   /* the Aero Memento, optionally straight on a disk */
		else if (!strcmp(argv[i], "--welcome")) welcome_mode = true;
		else if (!strcmp(argv[i], "--controlpanel")) cp_mode = true;
		else if (!strcmp(argv[i], "--datetime")) dt_mode = true;
		else if (!strcmp(argv[i], "--dtset")) { dtset_mode = true; dts_init(); }
		else if (!strcmp(argv[i], "--tzset")) tzset_mode = true;
		else if (!strcmp(argv[i], "--inetset")) inetset_mode = true;
		else if (!strcmp(argv[i], "--power")) power_mode = true;
		else if (!strcmp(argv[i], "--power-plan") && i + 1 < argc) {   /* Mobility Center's Battery Status: activate a plan, no window */
			pw_load(); for (int k = 0; k < pw_n; k++) if (!strcmp(pw_plans[k].id, argv[i + 1])) pw_activate(k);
			if (pw_job) waitpid(pw_job, NULL, 0);
			return 0;
		}
		else if (!strcmp(argv[i], "--settings")) wset_mode = true;
		else if (!strcmp(argv[i], "--performance")) perf_mode = true;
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
		else if (!strcmp(argv[i], "--userpicture")) { list_mode = true; list_kind = 1; ua_go(UA_PIC); }   /* the Start menu's picture, Personalization */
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
	if (perf_mode) { xdg_toplevel_set_title(G.top, "Performance Information and Tools"); xdg_toplevel_set_app_id(G.top, "wayhorn-controlpanel"); G.w = 787; G.h = 560; }
	if (wset_mode) { xdg_toplevel_set_title(G.top, "Wayhorn Settings"); xdg_toplevel_set_app_id(G.top, "wayhorn-controlpanel"); G.w = 779; G.h = 560; }
	if (power_mode) { xdg_toplevel_set_title(G.top, "Power Options"); xdg_toplevel_set_app_id(G.top, "wayhorn-controlpanel"); G.w = 779; G.h = 560; }
	if (dm_mode) { dm_load(); xdg_toplevel_set_title(G.top, "Device Manager"); xdg_toplevel_set_app_id(G.top, "wayhorn-datetime"); xdg_toplevel_set_min_size(G.top, 400, 300); G.w = 776; G.h = 541; }
	if (cd_mode) { static const char *ct[10] = { "Keyboard Properties", "Regional and Language Options", "Game Controllers", "Bluetooth Devices", "Add Bluetooth Device Wizard", "Folder Options", "Properties", "Driver File Details", "Update Driver Software", "Power Options" }; static const int cw[10] = { 394, 458, 375, 358, 474, 376, 378, 420, 560, 402 }, ch[10] = { 421, 510, 292, 444, 336, 441, 455, 430, 300, 410 };
		if (cd_kind == 6) { static char tt[200]; snprintf(tt, sizeof tt, "%s Properties", dp_name); ct[6] = tt; }
		if (cd_kind == 0) cd_load_kb();
		if (cd_kind == 3 || cd_kind == 4) bt_init(btw_changed, NULL);
		if (cd_kind == 2) { list_kind = 8; list_load_extra(); } xdg_toplevel_set_title(G.top, ct[cd_kind]); xdg_toplevel_set_app_id(G.top, "wayhorn-datetime"); xdg_toplevel_set_min_size(G.top, cw[cd_kind], ch[cd_kind]); xdg_toplevel_set_max_size(G.top, cw[cd_kind], ch[cd_kind]); G.w = cw[cd_kind]; G.h = ch[cd_kind]; }
	if (dt_mode) { xdg_toplevel_set_title(G.top, "Date and Time"); xdg_toplevel_set_app_id(G.top, "wayhorn-datetime"); xdg_toplevel_set_min_size(G.top, DT_W, DT_H); xdg_toplevel_set_max_size(G.top, DT_W, DT_H); G.w = DT_W; G.h = DT_H; }
	{ const char *ti = dtset_mode ? "Date and Time Settings" : tzset_mode ? "Time Zone Settings" : inetset_mode ? "Internet Time Settings" : NULL;
	  int sw = dtset_mode ? DTS_W : tzset_mode ? TZS_W : ITS_W, sh = dtset_mode ? DTS_H : tzset_mode ? TZS_H : ITS_H;
	  if (ti) { xdg_toplevel_set_title(G.top, ti); xdg_toplevel_set_app_id(G.top, "wayhorn-datetime"); xdg_toplevel_set_min_size(G.top, sw, sh); xdg_toplevel_set_max_size(G.top, sw, sh); G.w = sw; G.h = sh; } }
	if (cp_mode) { xdg_toplevel_set_title(G.top, "Control Panel"); xdg_toplevel_set_app_id(G.top, "wayhorn-controlpanel"); G.w = 779; G.h = 560; }
	if (games_mode && mm_mode) { mm_start(); xdg_toplevel_set_title(G.top, "Wayhorn Memento"); xdg_toplevel_set_app_id(G.top, "wayhorn-memento"); G.w = 900; G.h = 600; }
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
	bool wake_pending = false;
	while (G.running) {
		if (!wl_loop_prepare(G.display)) break;
		wl_display_flush(G.display);
		struct pollfd pf[4] = { { wl_display_get_fd(G.display), POLLIN, 0 }, { in_fd, POLLIN, 0 }, { wake_fd, POLLIN, 0 }, { wu_fd, POLLIN, 0 } };
		int timeout = (list_pending && !dirty) ? 100 : dirty ? (frame_wait ? 50 : 0) : reload_pending ? 120 : (job || xj || mm_busy()) ? 100 : brw_pid ? 150 : (dlg.kind == D_EXTRACT || dlg.kind == D_PASSWORD) ? 400 : slide ? 500 : (dt_mode || dtset_mode) ? ms_to_next_second() : (cd_mode && (cd_kind == 3 || cd_kind == 4)) ? 50 : (dt_job || ua_job || pw_job || bn_child || dfp_child || bnw_busy() || tzset_mode || inetset_mode) ? 250 : (cp_mode && cp_hot_app >= 0) ? 250 : (games_mode && gm_hot >= 0) ? 250 : (folders_open && glyph_fading()) ? 16 : (apd_mode && apd_fading()) ? 16 : (vm_busy || vm_pw_pending()) ? 50 : (computer || srh_mode || perf_mode) ? 500 : -1;
		if (in_fd < 0) pf[1].fd = -1;
		timeout = prog_wait(timeout); if (wake_pending && timeout > 40) timeout = 40;
		if (rn_due) { long left = rn_due - now_ms(); if (left < 0) left = 0; if (timeout < 0 || left < timeout) timeout = (int)left; }
		timeout = kr_wait(timeout);
		int r = poll(pf, 4, timeout);
		if (r > 0 && (pf[0].revents & POLLIN)) { if (wl_display_read_events(G.display) < 0) break; }
		else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		key_again();
		if (r > 0 && (pf[2].revents & POLLIN)) { uint64_t v; if (read(wake_fd, &v, sizeof v) < 0) { } wake_pending = true; }   /* a thumbnail arrived, or the file operation moved on */
		if (r > 0 && wu_fd >= 0 && (pf[3].revents & (POLLIN | POLLHUP))) { wu_read(); redraw(); }   /* Windows Update's check */
		{ static long at; if (wake_pending && (!prog_kind(dlg.kind) || now_ms() - at >= 250)) { wake_pending = false; at = now_ms(); redraw(); } }   /* under a progress box the folder need not follow every file */
		if (rn_due && now_ms() >= rn_due) {                            /* the click on the name was not the first half of a double-click */
			rn_due = 0;
			if (rn_idx < 0 && rn_due_row >= 0 && rn_due_row < n_vis && only_selected() == &ents[vis[rn_due_row]] && !DW.surf && !n_pops) { rename_begin(); redraw(); }
		}
		{ double f = -1;                                                 /* the taskbar button's progress */
		  if (job && dlg.kind == D_PROGRESS) f = !job->counted ? 0 : job->total > 0 && job->dest_dir ? (double)__atomic_load_n(&job->done, __ATOMIC_RELAXED) / job->total : job->items_total ? (double)job->items_done / job->items_total : 0;
		  else if (xj && dlg.kind == D_XPROGRESS) f = __atomic_load_n(&xj->pct, __ATOMIC_RELAXED) / 100.0;
		  else if (bnw_busy()) f = bnw_pct / 100.0;
		  if (confirm_mode) tb_progress("wayhorn-progress", dlg.title, f);
		  else tb_progress(bnw_mode ? "wayhorn-wizard" : "wayhorn-explorer", win_titles[0].s, f); }
		if (job) { struct job *j0 = job; int k0 = dlg.kind; job_tick(); if (job != j0 || dlg.kind != k0) redraw(); }
		if (xj || brw_pid || dlg.kind == D_EXTRACT || dlg.kind == D_PASSWORD) { int k0 = dlg.kind; xj_tick(); if (!prog_kind(k0) || dlg.kind != k0) redraw(); }
		if (prog_kind(dlg.kind) && dlgw_active() && now_ms() - prog_at >= 41) dlgw_sync();   /* the film */
		if (list_pending && !dirty && !frame_wait) { list_pending = false; list_load(); list_busy = false; redraw(); }
		if (cd_mode && (cd_kind == 3 || cd_kind == 4) && btw_tick()) redraw();
		if (dt_mode || dtset_mode || tzset_mode || inetset_mode) {        /* the clocks tick once a second, as Vista's do (redrawing every frame cost a whole core) */
			static time_t dt_shown; time_t t = time(NULL); if (t != dt_shown && !dirty) { dt_shown = t; redraw(); } }
		if (dt_job_poll()) { dt_job_done(); redraw(); }                  /* a pkexec change has finished */
		if (ua_job) { ua_tick(); redraw(); }
		if (pw_job) { pw_tick(); redraw(); }
		if (perf_mode && perf_changed()) redraw();                       /* wayhorn-winsat saved a new rating */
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
