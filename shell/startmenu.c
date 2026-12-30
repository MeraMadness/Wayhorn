/* wayhorn-startmenu: the Start menu as a wlr-layer-shell client.
 *
 * It stays resident (started with --daemon by the compositor, or by the first request): the
 * application database, icons and SVG textures stay warm, and each request just toggles the menu
 * (SIGUSR1 to the running process). While open there is one menu-sized layer surface anchored
 * bottom-left above the taskbar, plus an invisible full-output "catcher" on every monitor so a
 * click anywhere else dismisses it. Only the menu rectangle is ever redrawn, at most once per
 * frame, and only when something visible changed. */
#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <xkbcommon/xkbcommon.h>

#include "outsel.h"
#include "ui.h"
#include "logon.h"
#include "startmenu.h"
#include "cpapps.h"
#include "single-pixel-buffer-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

/* ---------- metrics (px at 96 dpi, measured on a real Vista Start menu) ---------- */
#define BAR_H       30
#define MENU_W      406
#define MENU_H      506
#define LP_X        8           /* white programs panel inside the menu */
#define LP_W        251
#define LP_PAD_T    9
#define LP_H        461         /* the search field sits below the panel, not in it */
#define PIN_H       38
#define RECENT_H    38
#define N_RECENT    9
#define ALL_ROW_H   29          /* the "All Programs" / "Back" row at the bottom of the panel */
#define ALL_LIST_H  19          /* rows of the expanded program list */
#define SEP_H       8
#define RP_X        261         /* right column (links, power buttons) */
#define RP_W        139
#define LINK_H      35
#define LINK_SEP    3           /* extra space where a group of links starts */
#define LINK_TOP    43
#define SEARCH_Y    476         /* search field and power buttons, from the menu top */
#define SEARCH_H    25
#define MX0         2           /* menu origin inside its surface */
#define MY0         30          /* room for the user picture that overhangs the top edge, and for the 64 px place picture (5 px above the frame) */
#define FLY_W       262         /* room to the right for the Recent Items flyout */
#define SURF_W      (MENU_W + 2 * MX0 + FLY_W)
#define SURF_H      (MENU_H + MY0)
static int surf_w = SURF_W, surf_h = SURF_H;   /* the Classic menu's surface is taller (the whole height above the taskbar) */
static bool classic;                           /* this time the menu is the Classic Start menu */
/* the Longhorn Start menu (build 4074's, measured in the VM): a visual style imported from a Longhorn build (it has a
 * Start::Button, so tools/msstyles-import.py writes start/userpane and start/logoff) gets a 380 x 545 menu: the user pane
 * on top (64 px), the programs (white, 188 px) and the places (the style's cream) side by side, the Log Off / Shut down
 * bar at the bottom (40 px), orange #EDB078 behind the item under the pointer */
#define LH_W     380
/* a style without a user pane (Jade) has no header: the menu is 566 px, the places 36 px apart (VM) */
static int lh_h = 545, lh_head = 64;
static bool lh48;                              /* build 5048's: 567 px, 32 px pictures, All Programs with its arrow first, the search box, Log Off, Shut Down */
#define LH_H     lh_h
#define LH_HEAD  lh_head
static double lh_hl[3] = { 237 / 255.0, 176 / 255.0, 120 / 255.0 }, lh_hltext[3] = { 0, 0, 0 };   /* the style's MENUHILIGHT, HIGHLIGHTTEXT */
static void lh_metrics(void) {
	bool head = ui_vstyle_part("start/userpane", NULL, NULL) != NULL;
	lh_head = head ? 64 : 0; lh_h = head ? 545 : 566;
	lh48 = ui_vstyle_part("explorer/travel", NULL, NULL) != NULL; if (lh48) lh_h = 567;
	if (!ui_vstyle_color("menuhilight", lh_hl)) { lh_hl[0] = 237 / 255.0; lh_hl[1] = 176 / 255.0; lh_hl[2] = 120 / 255.0; }
	if (!ui_vstyle_color("highlighttext", lh_hltext)) lh_hltext[0] = lh_hltext[1] = lh_hltext[2] = 0;
}
#define LH_FOOT  40
#define LH_SPLIT 190
static bool lh;                                /* this time the menu is the Longhorn one */
static bool lh_all;                            /* its All Programs cascade is open */
static int lh_fold = -1;                       /* and the folder whose cascade is open beside it */
static struct rect lh_c1, lh_c2;               /* where the two cascades are */
static const char *lh_font = "Tahoma 8", *lh_font_bold = "Tahoma Bold 8";

/* ---------- application database ---------- */

/* All Programs groups the installed apps into folders by their desktop file's Categories, as Vista's has Accessories, Games...; an app with no
 * category we know stays at the top level */
const char *folder_name[F_COUNT] = { "Accessories", "Development", "Games", "Graphics", "Internet", "Multimedia", "Office", "System Tools" };
static bool folder_open[F_COUNT];
static int cat_of(const char *cats) {
	static const struct { const char *tok; int f; } map[] = {
		{ "Game", F_GAMES }, { "Development", F_DEV }, { "Office", F_OFFICE }, { "Graphics", F_GFX }, { "AudioVideo", F_MEDIA }, { "Audio", F_MEDIA }, { "Video", F_MEDIA },
		{ "Network", F_NET }, { "WebBrowser", F_NET }, { "System", F_SYS }, { "Settings", F_SYS }, { "Monitor", F_SYS }, { "PackageManager", F_SYS },
		{ "Utility", F_ACC }, { "TextEditor", F_ACC }, { "Accessibility", F_ACC }, { "Archiving", F_ACC }, { "Calculator", F_ACC } };
	for (size_t m = 0; m < sizeof map / sizeof *map; m++) {                 /* the first entry of the table that the app lists wins */
		const char *p = cats;
		while (p && *p) { size_t n = strcspn(p, ";"); if (n == strlen(map[m].tok) && !strncmp(p, map[m].tok, n)) return map[m].f; p += n; if (*p == ';') p++; }
	}
	return -1;
}

struct entry *apps;
int n_apps; static int cap_apps;

static char *dup_trim(const char *s) {
	while (*s == ' ' || *s == '\t') s++;
	char *d = strdup(s);
	size_t n = strlen(d);
	while (n && (d[n - 1] == '\n' || d[n - 1] == '\r' || d[n - 1] == ' ')) d[--n] = 0;
	return d;
}

static void add_desktop_file(const char *dir, const char *fname) {
	size_t fl = strlen(fname);
	if (fl < 9 || strcmp(fname + fl - 8, ".desktop")) return;
	char path[1024];
	snprintf(path, sizeof path, "%s/%s", dir, fname);
	FILE *f = fopen(path, "r");
	if (!f) return;
	char line[1024], *name = NULL, *exec = NULL, *icon = NULL, cats[300] = "";
	bool in = false, nodisplay = false, hidden = false, terminal = false, is_app = true;
	while (fgets(line, sizeof line, f)) {
		if (line[0] == '[') { in = !strncmp(line, "[Desktop Entry]", 15); continue; }
		if (!in) continue;
		if (!strncmp(line, "Name=", 5) && !name) name = dup_trim(line + 5);
		else if (!strncmp(line, "Exec=", 5) && !exec) exec = dup_trim(line + 5);
		else if (!strncmp(line, "Icon=", 5) && !icon) icon = dup_trim(line + 5);
		else if (!strncmp(line, "Categories=", 11)) { snprintf(cats, sizeof cats, "%s", line + 11); cats[strcspn(cats, "\r\n")] = 0; }
		else if (!strncmp(line, "NoDisplay=true", 14)) nodisplay = true;
		else if (!strncmp(line, "Hidden=true", 11)) hidden = true;
		else if (!strncmp(line, "Terminal=true", 13)) terminal = true;
		else if (!strncmp(line, "Type=", 5) && strncmp(line + 5, "Application", 11)) is_app = false;
	}
	fclose(f);
	char *id = strndup(fname, fl - 8);
	static char masked[64][160]; static int n_masked;           /* a hidden entry in an earlier data dir masks the same id in later ones */
	if (hidden || nodisplay) { bool have = false; for (int i = 0; i < n_masked; i++) if (!strcmp(masked[i], id)) have = true; if (!have && n_masked < 64) snprintf(masked[n_masked++], 160, "%s", id); free(id); free(name); free(exec); free(icon); return; }
	for (int i = 0; i < n_masked; i++) if (!strcmp(masked[i], id)) { free(id); free(name); free(exec); free(icon); return; }
	if (!name || !exec || !is_app) { free(id); free(name); free(exec); free(icon); return; }
	for (int i = 0; i < n_apps; i++)
		if (!strcmp(apps[i].id, id)) { free(id); free(name); free(exec); free(icon); return; }
	if (n_apps == cap_apps) apps = realloc(apps, (cap_apps = cap_apps ? cap_apps * 2 : 256) * sizeof *apps);
	apps[n_apps++] = (struct entry){ id, name, exec, icon, terminal, cat_of(cats) };
}

static void free_apps(void) {
	for (int i = 0; i < n_apps; i++) { free(apps[i].id); free(apps[i].name); free(apps[i].exec); free(apps[i].icon); }
	n_apps = 0;
}

static void scan_dir(const char *base) {
	char dir[1024];
	snprintf(dir, sizeof dir, "%s/applications", base);
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) add_desktop_file(dir, e->d_name);
	closedir(d);
}

static int cmp_entry(const void *a, const void *b) {
	return strcasecmp(((const struct entry *)a)->name, ((const struct entry *)b)->name);
}

/* the data directories whose applications/ subdirectory holds .desktop files, in priority order */
static char data_dirs[24][512];
static int n_data_dirs;

static void find_data_dirs(void) {
	n_data_dirs = 0;
	const char *home = getenv("HOME");
	if (getenv("XDG_DATA_HOME")) snprintf(data_dirs[n_data_dirs++], 512, "%s", getenv("XDG_DATA_HOME"));
	else if (home) snprintf(data_dirs[n_data_dirs++], 512, "%s/.local/share", home);
	const char *xdg = getenv("XDG_DATA_DIRS");
	char *dirs = strdup(xdg && *xdg ? xdg : "/usr/local/share:/usr/share");
	for (char *s = strtok(dirs, ":"); s && n_data_dirs < 24; s = strtok(NULL, ":"))
		snprintf(data_dirs[n_data_dirs++], 512, "%s", s);
	free(dirs);
}

/* changes whenever an applications/ directory gains or loses a file */
static unsigned long apps_signature(void) {
	unsigned long sig = 0;
	for (int i = 0; i < n_data_dirs; i++) {
		char p[1100];
		struct stat st;
		snprintf(p, sizeof p, "%s/applications", data_dirs[i]);
		if (stat(p, &st) == 0) sig = sig * 31 + (unsigned long)st.st_mtim.tv_sec * 1000003UL + st.st_mtim.tv_nsec;
	}
	return sig;
}

static void load_apps(void) {
	free_apps();
	for (int i = 0; i < n_data_dirs; i++) scan_dir(data_dirs[i]);
	qsort(apps, n_apps, sizeof *apps, cmp_entry);
}

static int find_app(const char *id) {
	if (!id) return -1;
	char want[256];
	snprintf(want, sizeof want, "%s", id);
	size_t n = strlen(want);
	while (n && (want[n - 1] == '\n' || want[n - 1] == '\r')) want[--n] = 0;
	if (n > 8 && !strcmp(want + n - 8, ".desktop")) want[n - 8] = 0;
	for (int i = 0; i < n_apps; i++) if (!strcmp(apps[i].id, want)) return i;
	return -1;
}

/* xdg-settings/xdg-mime are slow shell scripts: start them at launch, read the answer when the menu is
 * first opened (they are long finished by then) */
static FILE *default_cmd[2];

static void start_default_queries(void) {
	default_cmd[0] = popen("xdg-settings get default-web-browser 2>/dev/null", "r");
	default_cmd[1] = popen("xdg-mime query default x-scheme-handler/mailto 2>/dev/null", "r");
}

static char *finish_default_query(int i) {
	FILE *p = default_cmd[i];
	if (!p) return NULL;
	char buf[256] = "";
	if (!fgets(buf, sizeof buf, p)) buf[0] = 0;
	pclose(p);
	default_cmd[i] = NULL;
	buf[strcspn(buf, "\r\n")] = 0;
	return buf[0] ? strdup(buf) : NULL;
}

/* ---------- recent programs (most recently launched first) ---------- */

static char recent_path[512];
static char *recent_ids[32];
static int n_recent_ids;

static void load_recent(void) {
	for (int i = 0; i < n_recent_ids; i++) free(recent_ids[i]);
	n_recent_ids = 0;
	const char *home = getenv("HOME");
	if (!home) return;
	snprintf(recent_path, sizeof recent_path, "%s/.local/state/wayhorn/recent", home);
	FILE *f = fopen(recent_path, "r");
	if (!f) return;
	char line[256];
	while (n_recent_ids < 32 && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (*line) recent_ids[n_recent_ids++] = strdup(line);
	}
	fclose(f);
}

static bool keep_progs = true;                /* "Store and display a list of recently opened programs" */
static void remember_launch(const char *id) {
	if (!*recent_path || !keep_progs) return;
	char dir[512];
	snprintf(dir, sizeof dir, "%s", recent_path);
	*strrchr(dir, '/') = 0;
	char parent[512];
	snprintf(parent, sizeof parent, "%s", dir);
	*strrchr(parent, '/') = 0;
	mkdir(parent, 0755); mkdir(dir, 0755);
	FILE *f = fopen(recent_path, "w");
	if (!f) return;
	fprintf(f, "%s\n", id);
	int written = 1;
	for (int i = 0; i < n_recent_ids && written < 32; i++)
		if (strcmp(recent_ids[i], id)) { fprintf(f, "%s\n", recent_ids[i]); written++; }
	fclose(f);
}

/* ---------- recent files (for the Recent Items flyout) ---------- */

struct rfile rfiles[15];
int n_rfiles;

static void url_decode(char *dst, size_t n, const char *src, size_t len) {
	size_t j = 0;
	for (size_t i = 0; i < len && j + 1 < n; i++) {
		if (src[i] == '%' && i + 2 < len && isxdigit((unsigned char)src[i + 1]) && isxdigit((unsigned char)src[i + 2])) {
			char h[3] = { src[i + 1], src[i + 2], 0 };
			dst[j++] = (char)strtol(h, NULL, 16);
			i += 2;
		} else dst[j++] = src[i];
	}
	dst[j] = 0;
}

static int cmp_rfile(const void *a, const void *b) { return strcmp(((const struct rfile *)b)->when, ((const struct rfile *)a)->when); }

/* the desktop's recently-used.xbel: newest 15 local files */
static void load_recent_files(void) {
	n_rfiles = 0;
	const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	char path[512];
	if (xdg && *xdg) snprintf(path, sizeof path, "%s/recently-used.xbel", xdg);
	else snprintf(path, sizeof path, "%s/.local/share/recently-used.xbel", home ? home : ".");
	FILE *f = fopen(path, "r");
	if (!f) return;
	static struct rfile all[400];
	int n = 0;
	char line[2048];
	while (n < 400 && fgets(line, sizeof line, f)) {
		char *b = strstr(line, "<bookmark href=\"file://");
		if (!b) continue;
		b += strlen("<bookmark href=\"file://");
		char *q = strchr(b, '"');
		if (!q) continue;
		url_decode(all[n].path, sizeof all[n].path, b, (size_t)(q - b));
		char *m = strstr(q, "modified=\"");
		snprintf(all[n].when, sizeof all[n].when, "%.39s", m ? m + 10 : "");
		char *e = strchr(all[n].when, '"');
		if (e) *e = 0;
		const char *base = strrchr(all[n].path, '/');
		snprintf(all[n].name, sizeof all[n].name, "%.127s", base ? base + 1 : all[n].path);
		if (access(all[n].path, F_OK) == 0) n++;        /* only files that still exist */
	}
	fclose(f);
	qsort(all, n, sizeof all[0], cmp_rfile);
	for (int i = 0; i < n && n_rfiles < 15; i++) rfiles[n_rfiles++] = all[i];
}


/* ---------- launching ---------- */

/* a recent file, with the program that opens it */
void open_recent_file(int i) {
	if (i < 0 || i >= n_rfiles) return;
	char cmd[1200], q[1100];
	size_t j = 0;
	for (const char *c = rfiles[i].path; *c && j + 5 < sizeof q; c++) {
		if (*c == '\'') { memcpy(q + j, "'\\''", 4); j += 4; } else q[j++] = *c;
	}
	q[j] = 0;
	snprintf(cmd, sizeof cmd, "xdg-open '%s'", q);
	spawn_shell(cmd);
}

void spawn_shell(const char *cmd) {
	if (getenv("WAYHORN_START_DRY")) { fprintf(stderr, "start menu: %s\n", cmd); return; }       /* tests: say it, do not do it */
	/* double fork: the program is handed to init, so the daemon (which runs for the whole session) collects no zombies */
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		if (fork() != 0) _exit(0);
		signal(SIGPIPE, SIG_DFL);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	if (pid > 0) waitpid(pid, NULL, 0);
}

void launch_entry(const struct entry *e) {
	char cmd[4096], clean[1536];
	size_t j = 0;
	for (const char *s = e->exec; *s && j < sizeof clean - 1; s++) {
		if (*s == '%' && s[1]) {
			if (s[1] == '%') clean[j++] = '%';
			s++; /* drop field codes (%f %u %i ...) */
		} else clean[j++] = *s;
	}
	clean[j] = 0;
	if (e->terminal) {
		snprintf(cmd, sizeof cmd, "for t in \"$TERMINAL\" kitty; do command -v \"${t%%%% *}\" >/dev/null 2>&1 && exec $t -e %s; done; exec wayhorn-cmd %s", clean, clean);
	} else snprintf(cmd, sizeof cmd, "%s", clean);
	remember_launch(e->id);
	spawn_shell(cmd);
}

/* ---------- state ---------- */

enum mode { M_MAIN, M_ALL, M_SEARCH };

struct link { const char *label; const char *cmd; bool sep_before; };

char username[64];
static struct link links[] = {
	{ "@USER", "wayhorn-explorer ~ || xdg-open ~", false },
	{ "Documents", "wayhorn-explorer ~/Documents || xdg-open ~/Documents", false },
	{ "Pictures", "wayhorn-explorer ~/Pictures || xdg-open ~/Pictures", false },
	{ "Music", "wayhorn-explorer ~/Music || xdg-open ~/Music", false },
	{ "Games", "wayhorn-explorer --games", false },
	{ "Recent Items", "wayhorn-explorer recent: || xdg-open recent:///", true },
	{ "Computer", "wayhorn-explorer computer: || xdg-open /", false },
	{ "Network", "xdg-open network:///", false },
	{ "Connect To", "nm-connection-editor", false },
	{ "Control Panel", "wayhorn-explorer --controlpanel || systemsettings || gnome-control-center", true },
	{ "Default Programs", "wayhorn-explorer --defaultprograms", false },
	{ "Printers", "wayhorn-explorer printers:", false },
	{ "Help and Support", "wayhorn-help", false },
	{ "Run...", "wayhorn-run", false },
};
#define N_LINKS ((int)(sizeof links / sizeof *links))

/* Customize Start Menu (wayhorn-taskprops --customize-start) writes these to ~/.config/wayhorn/startmenu */
struct smopts { int computer, connect, cpanel, defaults, documents, ctx, games, help, music, network, hoveropen, personal, pictures, printers, run, large, recent_n, internet, email, store_files, store_progs; char internet_app[256], email_app[256]; };
static struct smopts SO;
static void so_load(void) {
	SO = (struct smopts){ 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 0, 0, 0, 1, 9, 1, 1, 1, 1, "", "" };
	const char *home = getenv("HOME"); char p[600], line[600], k[64], v[512];
	snprintf(p, sizeof p, "%s/.config/wayhorn/startmenu", home ? home : ".");
	FILE *f = fopen(p, "r");
	static const struct { const char *k; size_t off; } map[] = {
		{ "sm_computer", offsetof(struct smopts, computer) }, { "sm_connect", offsetof(struct smopts, connect) }, { "sm_cpanel", offsetof(struct smopts, cpanel) },
		{ "sm_defaults", offsetof(struct smopts, defaults) }, { "sm_documents", offsetof(struct smopts, documents) }, { "sm_ctx", offsetof(struct smopts, ctx) },
		{ "sm_games", offsetof(struct smopts, games) }, { "sm_help", offsetof(struct smopts, help) }, { "sm_music", offsetof(struct smopts, music) },
		{ "sm_network", offsetof(struct smopts, network) }, { "sm_hoveropen", offsetof(struct smopts, hoveropen) }, { "sm_personal", offsetof(struct smopts, personal) },
		{ "sm_pictures", offsetof(struct smopts, pictures) }, { "sm_printers", offsetof(struct smopts, printers) }, { "sm_run", offsetof(struct smopts, run) },
		{ "sm_large", offsetof(struct smopts, large) }, { "sm_recent_n", offsetof(struct smopts, recent_n) }, { "sm_internet", offsetof(struct smopts, internet) },
		{ "sm_email", offsetof(struct smopts, email) },
		{ "store_files", offsetof(struct smopts, store_files) }, { "store_progs", offsetof(struct smopts, store_progs) } };   /* the two boxes of the Start Menu tab */
	while (f && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0; v[0] = 0;
		if (sscanf(line, "%63[^=]=%511[^\n]", k, v) < 1) continue;
		for (size_t i = 0; i < sizeof map / sizeof *map; i++) if (!strcmp(k, map[i].k)) *(int *)((char *)&SO + map[i].off) = atoi(v);
		if (!strcmp(k, "sm_internet_app")) snprintf(SO.internet_app, sizeof SO.internet_app, "%s", v);
		if (!strcmp(k, "sm_email_app")) snprintf(SO.email_app, sizeof SO.email_app, "%s", v);
	}
	if (f) fclose(f);
	if (SO.recent_n < 0) SO.recent_n = 0;
	keep_progs = SO.store_progs;
	if (SO.recent_n > 30) SO.recent_n = 30;
}
/* a right-column link: 0 a link, 1 a menu (a cascade of what it holds), 2 not shown */
static int link_mode(int i) {
	const char *l = links[i].label;
	if (!strcmp(l, "Recent Items")) return 1;
	if (!strcmp(l, "@USER")) return SO.personal;
	if (!strcmp(l, "Documents")) return SO.documents;
	if (!strcmp(l, "Pictures")) return SO.pictures;
	if (!strcmp(l, "Music")) return SO.music;
	if (!strcmp(l, "Games")) return SO.games;
	if (!strcmp(l, "Computer")) return SO.computer;
	if (!strcmp(l, "Control Panel")) return SO.cpanel;
	if (!strcmp(l, "Network")) return SO.network ? 0 : 2;
	if (!strcmp(l, "Connect To")) return SO.connect ? 0 : 2;
	if (!strcmp(l, "Default Programs")) return SO.defaults ? 0 : 2;
	if (!strcmp(l, "Help and Support")) return SO.help ? 0 : 2;
	if (!strcmp(l, "Printers")) return SO.printers ? 0 : 2;
	if (!strcmp(l, "Run...")) return SO.run ? 0 : 2;
	return 0;
}

static bool flyout_open;
static int fly_link = -1;                     /* the link whose cascade is open */
struct flyitem { char name[128]; char cmd[2400]; int app; char icon[96]; };   /* icon: a picture under the assets folder */
static struct flyitem fly_items[40]; static int n_fly, fly_scroll;   /* fly_scroll: the first row shown of a long cascade */
static void fly_quote(char *out, size_t n, const char *path) {
	size_t j = 0;
	for (const char *c = path; *c && j + 5 < n; c++) { if (*c == '\'') { memcpy(out + j, "'\\''", 4); j += 4; } else out[j++] = *c; }
	out[j] = 0;
}
static int fly_cmp(const void *a, const void *b) {
	const struct flyitem *x = a, *y = b; bool dx = !strncmp(x->cmd, "wayhorn-explorer", 16), dy = !strncmp(y->cmd, "wayhorn-explorer", 16);
	if (dx != dy) return dx ? -1 : 1;
	return strcasecmp(x->name, y->name);
}
static const char *fly_icon_for(const char *name, bool dir) {     /* by kind, as Explorer shows them */
	if (dir) return "explorer/folder_16.png";
	const char *e = strrchr(name, '.'); if (!e) return "explorer/file_16.png"; e++;
	static const struct { const char *ext, *icon; } k[] = {
		{ "png", "image" }, { "jpg", "image" }, { "jpeg", "image" }, { "gif", "image" }, { "bmp", "image" }, { "webp", "image" }, { "svg", "image" },
		{ "mp3", "audio" }, { "ogg", "audio" }, { "flac", "audio" }, { "wav", "audio" }, { "m4a", "audio" }, { "opus", "audio" },
		{ "mp4", "video" }, { "mkv", "video" }, { "webm", "video" }, { "avi", "video" }, { "mov", "video" },
		{ "zip", "archive" }, { "7z", "archive" }, { "rar", "archive" }, { "gz", "archive" }, { "xz", "archive" }, { "tar", "archive" }, { "zst", "archive" },
		{ "exe", "exe" }, { "ttf", "font" }, { "otf", "font" }, { "txt", "text" }, { "md", "text" }, { "log", "text" }, { "conf", "text" }, { "ini", "text" } };
	static char out[96];
	for (size_t i = 0; i < sizeof k / sizeof *k; i++) if (!strcasecmp(e, k[i].ext)) { snprintf(out, sizeof out, "explorer/%s_16.png", k[i].icon); return out; }
	return "explorer/file_16.png";
}
static cairo_surface_t *fly_icon(const char *rel) {
	static char names[48][96]; static cairo_surface_t *c[48]; static int n;
	for (int i = 0; i < n; i++) if (!strcmp(names[i], rel)) return c[i];
	if (n >= 48) return NULL;
	char p[1100]; ui_asset(rel, p, sizeof p);
	cairo_surface_t *im = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(im) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(im); im = NULL; }
	snprintf(names[n], sizeof names[n], "%s", rel); c[n] = im; return c[n++];
}
static void fly_add(const char *name, const char *cmd, int app) {
	if (n_fly >= 40) return;
	fly_items[n_fly].icon[0] = 0;
	snprintf(fly_items[n_fly].name, sizeof fly_items[0].name, "%s", name); snprintf(fly_items[n_fly].cmd, sizeof fly_items[0].cmd, "%s", cmd ? cmd : ""); fly_items[n_fly++].app = app;
}
static void load_recent_files(void);
/* what a cascade lists: a folder's contents, the drives, the Control Panel's items, the games, or the recent files */
static void fly_build(int i) {
	n_fly = 0;
	const char *l = links[i].label, *home = getenv("HOME"); char q[1100], c[2400];
	if (!strcmp(l, "Recent Items")) {
		for (int k = 0; k < n_rfiles; k++) { fly_quote(q, sizeof q, rfiles[k].path); snprintf(c, sizeof c, "xdg-open '%s'", q); fly_add(rfiles[k].name, c, -1); snprintf(fly_items[n_fly - 1].icon, sizeof fly_items[0].icon, "%s", fly_icon_for(rfiles[k].name, false)); }
	} else if (!strcmp(l, "Games")) {
		for (int k = 0; k < n_apps; k++) if (apps[k].cat == F_GAMES) fly_add(apps[k].name, NULL, k);
	} else if (!strcmp(l, "Control Panel")) {
		for (size_t k = 0; k < sizeof cpapps / sizeof *cpapps; k++) if (cpapps[k].cmd && n_fly < 40) { fly_add(cpapps[k].label, !strcmp(cpapps[k].cmd, "@system") ? "wayhorn-explorer --system" : cpapps[k].cmd, -1); snprintf(fly_items[n_fly - 1].icon, sizeof fly_items[0].icon, "controlpanel/c_%s.png", cpapps[k].icon); }
	} else if (!strcmp(l, "Computer")) {
		fly_add("Local Disk (/)", "wayhorn-explorer / || xdg-open /", -1); snprintf(fly_items[0].icon, sizeof fly_items[0].icon, "explorer/drivesys_16.png");
		FILE *m = fopen("/proc/mounts", "r"); char line[1024], dev[512], dir[512];
		while (m && fgets(line, sizeof line, m)) {
			if (sscanf(line, "%511s %511s", dev, dir) != 2) continue;
			if (strncmp(dir, "/run/media/", 11) && strncmp(dir, "/media/", 7) && strncmp(dir, "/mnt/", 5)) continue;
			const char *b = strrchr(dir, '/'); fly_quote(q, sizeof q, dir); snprintf(c, sizeof c, "wayhorn-explorer '%s' || xdg-open '%s'", q, q); if (n_fly >= 40) break; fly_add(b ? b + 1 : dir, c, -1); snprintf(fly_items[n_fly - 1].icon, sizeof fly_items[0].icon, "explorer/driveusb_16.png");
		}
		if (m) fclose(m);
	} else {                                   /* a folder: its folders first, then its files */
		char dir[600];
		if (!strcmp(l, "@USER")) snprintf(dir, sizeof dir, "%s", home ? home : "/");
		else snprintf(dir, sizeof dir, "%s/%s", home ? home : ".", l);
		DIR *d = opendir(dir); struct dirent *de;
		while (d && (de = readdir(d)) && n_fly < 40) {
			if (de->d_name[0] == '.') continue;
			char p[1200]; snprintf(p, sizeof p, "%s/%s", dir, de->d_name); struct stat st; bool isdir = stat(p, &st) == 0 && S_ISDIR(st.st_mode);
			fly_quote(q, sizeof q, p);
			if (isdir) snprintf(c, sizeof c, "wayhorn-explorer '%s' || xdg-open '%s'", q, q); else snprintf(c, sizeof c, "xdg-open '%s'", q);
			fly_add(de->d_name, c, -1); snprintf(fly_items[n_fly - 1].icon, sizeof fly_items[0].icon, "%s", fly_icon_for(de->d_name, isdir));
		}
		if (d) closedir(d);
		qsort(fly_items, n_fly, sizeof *fly_items, fly_cmp);
	}
}
static void fly_set(int i) { if (i == fly_link) return; fly_link = i; flyout_open = i >= 0; fly_scroll = 0; if (i >= 0) fly_build(i); }

struct pmenu_item pmenu[] = {
	{ "Switch User", "loginctl lock-sessions" },
	{ "Log Off", "wayhorn-endsession logoff" },
	{ "Lock", "loginctl lock-session" },
	{ "Restart", "wayhorn-endsession restart" },
	{ "Sleep", "wayhorn-lock & sleep 2; loginctl suspend || systemctl suspend || pm-suspend" },
	{ "Hibernate", "wayhorn-lock & sleep 2; loginctl hibernate || systemctl hibernate" },
	{ "Shut Down", "wayhorn-endsession shutdown" },
};
#define N_PMENU ((int)(sizeof pmenu / sizeof *pmenu))
const int n_pmenu = N_PMENU;

#define MAX_CATCHERS 8

/* an invisible full-output surface under the menu: a click on it dismisses the menu */
struct catcher {
	struct wl_surface *s;
	struct zwlr_layer_surface_v1 *ls;
	struct wp_viewport *vp;
	struct wl_buffer *buf;
};

struct wl_state {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wp_viewporter *viewporter;
	struct wp_single_pixel_buffer_manager_v1 *spb;
	/* while the menu is open */
	bool open, configured;
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	struct wl_callback *frame_cb;
	struct wl_surface *ptr_surface;   /* surface the pointer is over */
	struct catcher catchers[MAX_CATCHERS];
	int n_catchers;
	bool quit;
};
static struct wl_state W;
static bool dirty; bool pending_hide;

#include "runcmd.h"
static enum mode mode = M_MAIN;
static char query[128];
static int sel = -1;          /* index among selectable app rows */
static int scroll_all;        /* All Programs scroll offset in rows */
/* ---- All Programs: the row list (loose apps, then the folders with the open ones expanded), its scrollbar and keyboard selection ---- */
static int *rapp, *rfold, rcap, all_nr, all_vis = 10, sel_all = -1;
static double sb_ty, sb_th, sb_thumb_y, sb_thumb_h; static bool sb_drag; static double sb_off;
static void build_all_rows(void) {
	if (rcap < n_apps + F_COUNT + 1) { rcap = n_apps + F_COUNT + 1; rapp = realloc(rapp, rcap * sizeof *rapp); rfold = realloc(rfold, rcap * sizeof *rfold); }
	int nr = 0;
	for (int i = 0; i < n_apps; i++) if (apps[i].cat < 0) { rapp[nr] = i; rfold[nr++] = -1; }
	for (int f = 0; f < F_COUNT; f++) {
		bool any = false; for (int i = 0; i < n_apps && !any; i++) any = apps[i].cat == f;
		if (!any) continue;
		rapp[nr] = -1; rfold[nr++] = f;
		if (folder_open[f]) for (int i = 0; i < n_apps; i++) if (apps[i].cat == f) { rapp[nr] = i; rfold[nr++] = -1; }
	}
	all_nr = nr;
}
static void folder_to_view(int f) {           /* opening a folder scrolls it up to the fourth row, so the apps it shows are in view (as in Vista) */
	build_all_rows();
	for (int k = 0; k < all_nr; k++) if (rfold[k] == f) { scroll_all = k - 3 > 0 ? k - 3 : 0; break; }
}
static void sel_visible(void) { if (sel_all < scroll_all) scroll_all = sel_all; if (sel_all >= scroll_all + all_vis) scroll_all = sel_all - all_vis + 1; if (scroll_all < 0) scroll_all = 0; }


static bool pmenu_open;
static struct hit hits[1024];
static int n_hits;
static struct hit kf; static int cur_layer;   /* the element the keyboard is on (HK_NONE: the search box); the layer being drawn (LAY_*) */
struct hit hov; static struct hit press;   /* hovered / pressed element (HK_NONE when none) */
static int pinned[2] = { -1, -1 };
static const char *pinned_sub[2] = { "Internet", "E-mail" };
#define MAX_RECENT 30
static int recents[MAX_RECENT], n_recents;
/* the right-click menu of a program (Vista: Open / Remove from this list) */
static bool ctx_open; static int ctx_app = -1, ctx_link = -1; static double ctx_x, ctx_y; static bool ctx_recent;
enum { CA_OPEN = 1, CA_EXPLORE, CA_REMOVE, CA_MAPDRIVE, CA_PROPS, CA_NONE };
struct citem { const char *label; bool bold, en, sep; int act; };
static struct citem ctx_items[12]; static int n_ctx_items;
static void ctx_add(const char *l, bool bold, bool en, bool sep, int act) { ctx_items[n_ctx_items++] = (struct citem){ l, bold, en, sep, act }; }
static double citem_y(const struct citem *it, int n, int i) { double y = 3; for (int k = 0; k < i; k++) y += 22 + (it[k + 1].sep ? 8 : 0); (void)n; return y; }
static char hidden_ids[64][160]; static int n_hidden;
static void hidden_path(char *o, size_t n) { const char *h = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/start-hidden", h ? h : "."); }
static void hidden_load(void) { char p[600], l[200]; hidden_path(p, sizeof p); FILE *f = fopen(p, "r"); n_hidden = 0; while (f && n_hidden < 64 && fgets(l, sizeof l, f)) { l[strcspn(l, "\n")] = 0; if (l[0]) snprintf(hidden_ids[n_hidden++], 160, "%s", l); } if (f) fclose(f); }
static bool is_hidden(const char *id) { for (int i = 0; i < n_hidden; i++) if (id && !strcmp(hidden_ids[i], id)) return true; return false; }
static void hidden_add(const char *id) { if (!id || n_hidden >= 64 || is_hidden(id)) return; snprintf(hidden_ids[n_hidden++], 160, "%s", id); char p[600]; hidden_path(p, sizeof p); FILE *f = fopen(p, "w"); if (f) { for (int i = 0; i < n_hidden; i++) fprintf(f, "%s\n", hidden_ids[i]); fclose(f); } }
static int results[64], n_results;
static double px, py;

static struct svgfile svg_dialog, svg_panel, svg_lineedit, svg_menuitem, svg_sidebar, svg_buttons;
static bool have_svg;

/* ---------- drawing helpers ---------- */

void add_hit(enum hit_kind k, int idx, struct rect r) {
	if (n_hits < 1024) hits[n_hits++] = (struct hit){ k, idx, r, cur_layer };
}

static bool inside(struct rect r, double x, double y) {
	return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

/* the skins are downloaded when the artwork is set up; without them (no network then) the menu must still show where you are and how to shut down */
static void plain_frame(cairo_t *cr, struct svgfile *s, const char *prefix, struct rect r) {
	bool btn = s == &svg_buttons, hot = strstr(prefix, "hover") || strstr(prefix, "pressed"), red = !strncmp(prefix, "shutdown", 8);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, r.y, 0, r.y + r.h);
	if (btn) {
		double a = hot ? 0.25 : 0; double c[3] = { red ? 0.62 : 0.25, red ? 0.12 : 0.30, red ? 0.08 : 0.34 };
		cairo_pattern_add_color_stop_rgb(g, 0, c[0] + a + 0.2, c[1] + a + 0.2, c[2] + a + 0.2); cairo_pattern_add_color_stop_rgb(g, 0.5, c[0] + a, c[1] + a, c[2] + a); cairo_pattern_add_color_stop_rgb(g, 1, c[0] + a, c[1] + a, c[2] + a);
	} else if (s == &svg_sidebar) { cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.32); cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0.12); }
	else { cairo_pattern_add_color_stop_rgb(g, 0, 0.90, 0.96, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.76, 0.90, 0.99); }
	rounded(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1, 3);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	if (btn) cairo_set_source_rgba(cr, 0, 0, 0, 0.6); else if (s == &svg_sidebar) cairo_set_source_rgba(cr, 1, 1, 1, 0.45); else cairo_set_source_rgb(cr, 0.55, 0.80, 0.93);
	cairo_set_line_width(cr, 1); cairo_stroke(cr);
}
static void plain_glyph(cairo_t *cr, enum hit_kind k, double x, double y) {      /* around x, y */
	cairo_new_path(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_set_line_width(cr, 2);
	if (k == HK_POWER) { cairo_arc(cr, x, y + 0.5, 5, -M_PI / 2 + 0.7, 1.5 * M_PI - 0.7); cairo_stroke(cr); cairo_move_to(cr, x, y - 6); cairo_line_to(cr, x, y); cairo_stroke(cr); }
	else if (k == HK_LOCK) { cairo_arc(cr, x, y - 1.5, 3, M_PI, 2 * M_PI); cairo_stroke(cr); cairo_rectangle(cr, x - 5, y - 1, 10, 7); cairo_fill(cr); }
	else { cairo_move_to(cr, x - 2, y - 4); cairo_line_to(cr, x + 2.5, y); cairo_line_to(cr, x - 2, y + 4); cairo_close_path(cr); cairo_fill(cr); }
}
static void draw_frame(cairo_t *cr, struct svgfile *s, const char *prefix, struct rect r) {
	if (!have_svg) { plain_frame(cr, s, prefix, r); return; }
	cairo_surface_t *f = svg_frame(s, prefix, (int)r.w, (int)r.h);
	cairo_set_source_surface(cr, f, r.x, r.y);
	cairo_paint(cr);
}

/* the selected row of the white programs panel: Vista's is lighter than the theme's frame (measured on the VM:
 * about 242,249,254 at the top to 216,240,253 at the bottom), so veil the frame with white inside its rounded outline */
static bool smcls;                          /* Windows Classic / Standard: a grey menu, navy selection with white text */
static void cls_highlight(cairo_t *cr) { if (ui_scheme() == UI_SCHEME_STANDARD) cairo_set_source_rgb(cr, 10 / 255.0, 36 / 255.0, 106 / 255.0); else cairo_set_source_rgb(cr, 0, 0, 128 / 255.0); }
static void draw_hl(cairo_t *cr, struct rect r) {
	if (lh) { cairo_set_source_rgb(cr, lh_hl[0], lh_hl[1], lh_hl[2]); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr); return; }
	if (smcls) { cls_highlight(cr); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr); return; }
	if (ui_dark()) { ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 1); return; }   /* white letters on the dark selection */
	draw_frame(cr, &svg_menuitem, "hover", r);
	cairo_save(cr);
	rounded(cr, r.x + 1, r.y + 1, r.w - 2, r.h - 2, 3);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.4);
	cairo_fill(cr);
	cairo_restore(cr);
}

/* the picture the frame shows while pointing at a place of the right column (imageres / gameux, see assets-map.txt) */
static cairo_surface_t *link_frame_icon(int i) {
	static const char *lab[] = { "Documents", "Pictures", "Music", "Games", "Recent Items", "Computer", "Network", "Connect To", "Control Panel", "Default Programs", "Help and Support" };
	static const char *file[] = { "documents", "pictures", "music", "games", "recent", "computer", "network", "connect", "cpanel", "defaults", "help" };
	static cairo_surface_t *cache[11]; static bool tried[11];
	if (i < 0 || i >= N_LINKS) return NULL;
	for (int k = 0; k < 11; k++) if (!strcmp(links[i].label, lab[k])) {
		if (!tried[k]) { tried[k] = true; char p[1024]; snprintf(p, sizeof p, "%s/start/frame_%s.png", ui_assets_dir(), file[k]);
			cairo_surface_t *s = cairo_image_surface_create_from_png(p); if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) cache[k] = s; else cairo_surface_destroy(s); }
		return cache[k];
	}
	return NULL;
}
static double now_ms(void);
static bool is_hover(enum hit_kind k, int idx) {
	if (kf.kind != HK_NONE) return kf.kind == k && kf.idx == idx && kf.layer == cur_layer;      /* the keyboard has it until the pointer moves */
	return hov.kind == k && hov.idx == idx;
}

static bool is_pressed(enum hit_kind k, int idx) {
	return press.kind == k && press.idx == idx && is_hover(k, idx);
}

/* a selectable application row on the white panel */
static int app_row_count;
static int row_indent;                      /* the apps inside an open All Programs folder sit 20 px further in, as in Vista */

static void draw_app_row(cairo_t *cr, struct rect r, int app, int icon_sz,
		const char *subtitle, bool bold) {
	int row = app_row_count++;
	bool hl = is_hover(HK_APP, app) || sel == row;
	if (hl) draw_hl(cr, (struct rect){ r.x + 2, r.y, r.w - 4, r.h });
	add_hit(HK_APP, app, r);
	cairo_surface_t *ic = ui_icon_or_app(apps[app].icon, icon_sz);
	double ix = r.x + (lh ? 6 : 5) + row_indent, iy = r.y + (r.h - icon_sz) / 2.0;
	if (ic) { cairo_set_source_surface(cr, ic, ix, iy); cairo_paint(cr); }
	double tx = ix + icon_sz + 5, tw = r.x + r.w - tx - 6;
	(void)bold;
	double tc = smcls && hl ? 1 : 0.08, sc = smcls && hl ? 1 : smcls ? 0.25 : 0.42;
	double t3[3] = { tc, tc, tc }, s3[3] = { sc, sc, sc };
	if (lh) {                                                      /* the style's: TEXTCOLOR, CAPTIONTEXT for the second line, HIGHLIGHTTEXT on the highlight */
		if (!ui_vstyle_color("start/proglist.text", t3)) t3[0] = t3[1] = t3[2] = 0.216;
		if (!ui_vstyle_color("start/proglist.caption", s3)) s3[0] = s3[1] = s3[2] = 0.42;
		if (hl) { memcpy(t3, lh_hltext, sizeof t3); memcpy(s3, lh_hltext, sizeof s3); }
	}
	const char *fn = lh ? lh_font : ui_font, *fb = lh ? lh_font_bold : ui_font_bold;
	if (subtitle) {
		ui_text(cr, fb, apps[app].name, tx, r.y + (lh ? 6 : 5), tw, 0, t3[0], t3[1], t3[2], 1, false);
		ui_text(cr, fn, subtitle, tx, r.y + (lh ? 19 : 20), tw, 0, s3[0], s3[1], s3[2], 1, false);
	} else {
		ui_text(cr, fn, apps[app].name, tx, r.y + (r.h - (lh ? 13 : 16)) / 2.0, tw, 0, t3[0], t3[1], t3[2], 1, false);
	}
}

/* a command of the search: its row works as a program's */
static void draw_cmd_row(cairo_t *cr, struct rect r, int k) {
	bool hl = is_hover(HK_CMD, k) || sel == app_row_count; app_row_count++;
	if (hl) draw_hl(cr, (struct rect){ r.x + 2, r.y, r.w - 4, r.h });
	add_hit(HK_CMD, k, r);
	char w[600]; rc_first(rc_list[k], w, sizeof w); const char *b = strrchr(w, '/'); b = b && b[1] ? b + 1 : w; struct stat st;
	const struct entry *a = rc_app(w); bool dir = strchr(w, '/') && !stat(w, &st) && S_ISDIR(st.st_mode);
	cairo_surface_t *ic = ui_icon_or_app(dir ? "folder" : a && a->icon ? a->icon : rc_url(w) ? "text-html" : b, 16);
	if (ic) { cairo_set_source_surface(cr, ic, r.x + (lh ? 6 : 5), r.y + (r.h - 16) / 2.0); cairo_paint(cr); }
	double tc = smcls && hl ? 1 : 0.08, t3[3] = { tc, tc, tc };
	if (lh) { if (!ui_vstyle_color("start/proglist.text", t3)) t3[0] = t3[1] = t3[2] = 0.216; if (hl) memcpy(t3, lh_hltext, sizeof t3); }
	double tx = r.x + (lh ? 6 : 5) + 21;
	ui_text(cr, lh ? lh_font : ui_font, rc_list[k], tx, r.y + (r.h - (lh ? 13 : 16)) / 2.0, r.x + r.w - tx - 6, 0, t3[0], t3[1], t3[2], 1, false);
}

static void draw_sep(cairo_t *cr, double x, double y, double w) {
	if (lh) { int m[4], n; cairo_surface_t *ps = ui_vstyle_part("start/progsep", m, &n);   /* the style's rule */
		if (ps) { ui_vstyle_draw(cr, ps, m, n, 0, x + 8, y, w - 16, cairo_image_surface_get_height(ps) / (n > 0 ? n : 1), 1); return; } }
	if (smcls) { cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, x + 8, y, w - 16, 1); cairo_fill(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 8, y + 1, w - 16, 1); cairo_fill(cr); return; }   /* Classic: etched */
	cairo_set_source_rgba(cr, 0.886, 0.886, 0.886, 1);
	cairo_rectangle(cr, x + 8, y, w - 16, 1);
	cairo_fill(cr);
}

static void draw_arrow(cairo_t *cr, double x, double y, bool left) {
	dk_text_src(cr, 0.06, 0.06, 0.06);   /* light on the dark panel */
	if (left) { cairo_move_to(cr, x + 6, y); cairo_line_to(cr, x, y + 5); cairo_line_to(cr, x + 6, y + 10); }
	else { cairo_move_to(cr, x, y); cairo_line_to(cr, x + 6, y + 5); cairo_line_to(cr, x, y + 10); }
	cairo_close_path(cr);
	cairo_fill(cr);
}

static void draw_search_icon(cairo_t *cr, double x, double y) {
	cairo_new_path(cr);
	cairo_set_source_rgba(cr, 0.35, 0.40, 0.48, 1);
	cairo_set_line_width(cr, 1.6);
	cairo_arc(cr, x + 5, y + 5, 4.2, 0, 2 * M_PI);
	cairo_stroke(cr);
	cairo_set_line_width(cr, 2.2);
	cairo_move_to(cr, x + 8.5, y + 8.5);
	cairo_line_to(cr, x + 12.5, y + 12.5);
	cairo_stroke(cr);
}

static void filter_results(void) {
	n_results = 0;
	if (!*query) return;
	char q[128];
	snprintf(q, sizeof q, "%s", query);
	for (char *p = q; *p; p++) *p = tolower((unsigned char)*p);
	/* prefix matches first, then substring matches */
	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; i < n_apps && n_results < 64; i++) {
			char nm[256];
			snprintf(nm, sizeof nm, "%s", apps[i].name);
			for (char *p = nm; *p; p++) *p = tolower((unsigned char)*p);
			char *m = strstr(nm, q);
			bool pre = m == nm;
			if ((pass == 0 && pre) || (pass == 1 && m && !pre)) results[n_results++] = i;
		}
}

static void build_lists(void) {
	n_recents = 0;
	int max_recent = SO.recent_n < MAX_RECENT ? SO.recent_n : MAX_RECENT;
	for (int i = 0; i < n_recent_ids && n_recents < max_recent; i++) {
		int a = find_app(recent_ids[i]);
		bool dup = a < 0 || a == pinned[0] || a == pinned[1] || is_hidden(apps[a].id);
		for (int j = 0; j < n_recents; j++) if (recents[j] == a) dup = true;
		if (!dup) recents[n_recents++] = a;
	}
	/* pad with alphabetical entries so a fresh install does not look empty */
	for (int i = 0; i < n_apps && n_recents < max_recent; i++) {
		bool dup = i == pinned[0] || i == pinned[1] || is_hidden(apps[i].id);
		for (int j = 0; j < n_recents; j++) if (recents[j] == i) dup = true;
		if (!dup && apps[i].icon) recents[n_recents++] = i;
	}
}

/* Vista's light context menu: grey rim, a gutter, a rule between groups; items are hit as `hk` with the item index */
static void draw_light_menu(cairo_t *cr, double x, double y, const struct citem *it, int n, int hk, double minw) {
	double w = minw, h = citem_y(it, n, n - 1) + 22 + 3;
	for (int i = 0; i < n; i++) { char pl[96]; double t = ui_text_width(it[i].bold ? ui_font_bold : ui_font, ui_strip_mn(it[i].label, pl, sizeof pl)) + 64; if (t > w) w = t; }
	if (x + w > SURF_W - 4) x = SURF_W - 4 - w;
	if (y + h > SURF_H - 4) y = SURF_H - 4 - h;
	cairo_set_source_rgba(cr, 0, 0, 0, 0.18); cairo_rectangle(cr, x + 2, y + 3, w, h); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.59, 0.59, 0.59); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
	ui_set_face(cr); cairo_rectangle(cr, x + 1, y + 1, w - 2, h - 2); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.89, 0.89, 0.89); cairo_rectangle(cr, x + 28, y + 1, 1, h - 2); cairo_fill(cr);
	cur_layer = hk == HK_CTX ? LAY_CTX : LAY_POWER;
	add_hit(HK_MENU, 2, (struct rect){ x, y, w, h });
	for (int i = 0; i < n; i++) {
		double iy = y + citem_y(it, n, i);
		if (it[i].sep) { cairo_set_source_rgb(cr, 0.85, 0.85, 0.85); cairo_rectangle(cr, x + 30, iy - 5, w - 34, 1); cairo_fill(cr); }
		struct rect ir = { x + 2, iy, w - 4, 22 };
		if (it[i].en && is_hover(hk, i)) ui_glass_hover(cr, ir.x, ir.y, ir.w, ir.h, 3, 0);
		add_hit(hk, i, ir);
		double tc = it[i].en ? 0 : 0.55;
		ui_text_mn(cr, it[i].bold ? ui_font_bold : ui_font, it[i].label, ir.x + 34, ir.y + 3, ir.w - 38, 0, tc, tc, tc, 1, false);
	}
	cur_layer = LAY_MENU;
}

/* the cascade of a place (Recent Items, or a place shown as a menu): a light panel at fx0, aligned with its row */
static void draw_flyout(cairo_t *cr, double fx0, double recent_y, double my, double mh) {
	int fit = (int)((mh - 12) / 24), shown = n_fly < fit ? n_fly : fit;
	if (fly_scroll > n_fly - shown) fly_scroll = n_fly - shown;
	if (fly_scroll < 0) fly_scroll = 0;
	int rows = shown ? shown : 1;
	double fw = FLY_W - 6, fh = rows * 24 + 12, fx = fx0, fy = recent_y - 6;
	if (fy + fh > my + mh) fy = my + mh - fh;
	struct rect fr = { fx, fy, fw, fh };
	if (ui_dark() && !lh) {                                               /* the dark mode: the programs panel's charcoal */
		rounded(cr, fx + 0.5, fy + 0.5, fw - 1, fh - 1, 4); cairo_set_source_rgb(cr, 0.10, 0.10, 0.11); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 0.30, 0.31, 0.34); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	else if (have_svg) draw_frame(cr, &svg_panel, "", fr);
	else { rounded(cr, fx, fy, fw, fh, 4); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr); }
	cur_layer = LAY_FLY;
	add_hit(HK_RECENT, -1, fr);                 /* the panel itself keeps the flyout open */
	if (!shown) ui_text(cr, ui_font, "(Empty)", fx + 14, fy + 12, fw - 28, 0, 0.45, 0.45, 0.45, 1, false);
	for (int i = 0; i < shown; i++) {
		struct rect ir = { fx + 4, fy + 6 + i * 24, fw - 8, 24 };
		int it = i + fly_scroll;                    /* a long cascade scrolls with the wheel */
		if (is_hover(HK_RECENT, it)) draw_hl(cr, ir);
		add_hit(HK_RECENT, it, ir);
		cairo_surface_t *fic = fly_items[it].app >= 0 ? ui_icon_or_app(apps[fly_items[it].app].icon, 16) : fly_items[it].icon[0] ? fly_icon(fly_items[it].icon) : NULL;
		if (fic) { double sc = 16.0 / cairo_image_surface_get_width(fic); cairo_save(cr); cairo_translate(cr, ir.x + 6, ir.y + 4); cairo_scale(cr, sc, sc); ui_paint_best(cr, fic, 1); cairo_restore(cr); }
		double fc = lh && is_hover(HK_RECENT, it) ? 1 : 0.08;
		ui_text(cr, lh ? lh_font : ui_font, fly_items[it].name, ir.x + 28, ir.y + (lh ? 5 : 4), ir.w - 34, 0, fc, fc, fc, 1, false);
	}
	cur_layer = LAY_MENU;
}

/* the left panel's lists: the pinned and recent programs, All Programs, or the search results; all_y is where the All
 * Programs row starts (the lists stop above it). Shared by Vista's menu and the Longhorn one. */
static void draw_lists(cairo_t *cr, struct rect lp, double all_y) {
	double y = lp.y;
	cairo_save(cr);
	cairo_rectangle(cr, lp.x, lp.y, lp.w, lp.h);
	cairo_clip(cr);

	if (mode == M_MAIN) {
		int np = 0;
		for (int i = 0; i < 2; i++)
			if (pinned[i] >= 0) {
				double ph = SO.large ? (lh ? 40 : PIN_H) : 22;   /* Use large icons off: 16 px icons, one line each */
				draw_app_row(cr, (struct rect){ lp.x, y, lp.w, ph }, pinned[i], SO.large ? 32 : 16, SO.large ? pinned_sub[i] : NULL, true);
				y += ph;
				np++;
			}
		if (np) { draw_sep(cr, lp.x, y + (lh ? 3 : 5), lp.w); y += lh ? 6 : SEP_H; }
		double rh = SO.large ? (lh ? 40 : RECENT_H) : 22;
		int fit = (int)((all_y - 2 - y) / rh);
		for (int i = 0; i < n_recents && i < fit; i++) {
			draw_app_row(cr, (struct rect){ lp.x, y, lp.w, rh }, recents[i], SO.large ? 32 : 16, NULL, false);
			y += rh;
		}
	} else if (mode == M_ALL) {
		y += 2;
		build_all_rows();
		int nr = all_nr, visible = (int)((all_y - 2 - y) / ALL_LIST_H);
		all_vis = visible;
		if (scroll_all > nr - visible) scroll_all = nr - visible;
		if (scroll_all < 0) scroll_all = 0;
		bool sbar = nr > visible; double rw = lp.w - (sbar ? 16 : 0), top_y = y;
		for (int k = scroll_all; k < nr && k < scroll_all + visible; k++) {
			struct rect fr = { lp.x, y, rw, ALL_LIST_H };
			if (k == sel_all) draw_hl(cr, (struct rect){ fr.x + 2, fr.y, fr.w - 4, fr.h });
			if (rfold[k] < 0) { row_indent = apps[rapp[k]].cat >= 0 ? 20 : 0; draw_app_row(cr, fr, rapp[k], 16, NULL, false); row_indent = 0; }
			else {
				int f = rfold[k];
				if (folder_open[f]) { cairo_set_source_rgba(cr, 0.99, 0.89, 0.58, 0.95); cairo_rectangle(cr, fr.x + 2, fr.y, fr.w - 4, fr.h); cairo_fill(cr); }
				else if (is_hover(HK_FOLDER, f)) draw_hl(cr, (struct rect){ fr.x + 2, fr.y, fr.w - 4, fr.h });
				add_hit(HK_FOLDER, f, fr);
				static cairo_surface_t *fic[2]; static bool ftried;      /* Vista's own folder icons (the open one while it is expanded) */
				if (!ftried) { ftried = true; char fp[1100]; const char *nm[2] = { "explorer/folder_16.png", "explorer/folder_open_16.png" }; for (int q = 0; q < 2; q++) { ui_asset(nm[q], fp, sizeof fp); fic[q] = cairo_image_surface_create_from_png(fp); if (cairo_surface_status(fic[q]) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(fic[q]); fic[q] = NULL; } } }
				cairo_surface_t *ic = fic[folder_open[f] ? 1 : 0]; if (!ic) ic = ui_icon_or_app("folder", 16);
				if (ic) { cairo_set_source_surface(cr, ic, fr.x + 5, fr.y + (fr.h - 16) / 2.0); cairo_paint(cr); }
				ui_text(cr, ui_font, folder_name[f], fr.x + 26, fr.y + (fr.h - 16) / 2.0, fr.w - 32, 0, 0.08, 0.08, 0.08, 1, false);
			}
			y += ALL_LIST_H;
		}
		if (sbar) {                                                       /* Vista's scrollbar: an arrow button at each end, the track, a thumb the size of what is shown */
			double sx = lp.x + lp.w - 15, st = top_y, sh = visible * ALL_LIST_H;
			cairo_set_source_rgba(cr, 0.92, 0.93, 0.95, 1); cairo_rectangle(cr, sx, st, 15, sh); cairo_fill(cr);
			cairo_set_source_rgba(cr, 0.80, 0.82, 0.86, 1); cairo_rectangle(cr, sx, st, 1, sh); cairo_fill(cr);
			sb_ty = st + 15; sb_th = sh - 30;
			sb_thumb_h = sb_th * visible / nr; if (sb_thumb_h < 24) sb_thumb_h = 24;
			sb_thumb_y = sb_ty + (sb_th - sb_thumb_h) * (nr > visible ? (double)scroll_all / (nr - visible) : 0);
			add_hit(HK_SCROLL, 3, (struct rect){ sx, sb_ty, 15, sb_thumb_y - sb_ty });
			add_hit(HK_SCROLL, 4, (struct rect){ sx, sb_thumb_y + sb_thumb_h, 15, sb_ty + sb_th - sb_thumb_y - sb_thumb_h });
			add_hit(HK_SCROLL, 2, (struct rect){ sx, sb_thumb_y, 15, sb_thumb_h });
			add_hit(HK_SCROLL, 0, (struct rect){ sx, st, 15, 15 }); add_hit(HK_SCROLL, 1, (struct rect){ sx, st + sh - 15, 15, 15 });
			bool th = is_hover(HK_SCROLL, 2) || sb_drag;
			rounded(cr, sx + 1.5, sb_thumb_y + .5, 12, sb_thumb_h - 1, 3);
			cairo_pattern_t *tg = cairo_pattern_create_linear(sx, 0, sx + 15, 0);
			cairo_pattern_add_color_stop_rgb(tg, 0, th ? 0.80 : 0.86, th ? 0.88 : 0.91, th ? 0.97 : 0.97); cairo_pattern_add_color_stop_rgb(tg, 1, th ? 0.60 : 0.68, th ? 0.74 : 0.79, th ? 0.94 : 0.92);
			cairo_set_source(cr, tg); cairo_fill_preserve(cr); cairo_pattern_destroy(tg); cairo_set_source_rgba(cr, 0.40, 0.50, 0.68, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			if (sb_thumb_h >= 24) { cairo_set_source_rgba(cr, 0.35, 0.42, 0.58, 0.9); for (int g = -1; g <= 1; g++) { cairo_rectangle(cr, sx + 4, sb_thumb_y + sb_thumb_h / 2 + g * 3 - 0.5, 7, 1); cairo_fill(cr); } }       /* the grip */
			for (int a = 0; a < 2; a++) {
				double ay = a ? st + sh - 15 : st; bool ah = is_hover(HK_SCROLL, a);
				if (ah) { cairo_set_source_rgba(cr, 0.72, 0.82, 0.95, 1); cairo_rectangle(cr, sx + 1, ay, 14, 15); cairo_fill(cr); }
				cairo_set_source_rgba(cr, 0.2, 0.22, 0.3, 1); double cx = sx + 8, cy = ay + 7.5;
				if (a) { cairo_move_to(cr, cx - 3.5, cy - 1.5); cairo_line_to(cr, cx + 3.5, cy - 1.5); cairo_line_to(cr, cx, cy + 2.5); } else { cairo_move_to(cr, cx - 3.5, cy + 1.5); cairo_line_to(cr, cx + 3.5, cy + 1.5); cairo_line_to(cr, cx, cy - 2.5); }
				cairo_close_path(cr); cairo_fill(cr);
			}
		}
	} else {
		filter_results(); rc_find(query, results, n_results);
		if (n_results || !rc_count || rc_exact) {
		/* Vista: a blue "Programs" header with a rule, small rows, then the two search links at the bottom */
		ui_text(cr, ui_font, "Programs", lp.x + 12, y + 2, 120, 0, 0.0, 0.2, 0.6, 1, false);
		cairo_set_source_rgba(cr, 0.80, 0.86, 0.94, 1);
		cairo_rectangle(cr, lp.x + 66, y + 10, lp.w - 74, 1);
		cairo_fill(cr);
		y += 20;
		}
		/* what is typed is a command: first, unless a program's name begins so ("cal": Calculator, Calendar, then cal) */
		char q0[128]; snprintf(q0, sizeof q0, "%s", query); bool pre = n_results && !strncasecmp(apps[results[0]].name, q0, strlen(q0));
		int more = rc_count - (rc_exact ? 1 : 0);
		if (!n_results && !rc_count)
			ui_text(cr, ui_font, "No items match your search.", lp.x + 12, y + 4, lp.w - 24, 0, 0.35, 0.35, 0.35, 1, false);
		int maxr = (int)((all_y - 24 - y) / 20), room = maxr - (rc_exact ? 1 : 0) - (more ? more + 1 : 0);
		if (rc_exact && !pre) { draw_cmd_row(cr, (struct rect){ lp.x, y, lp.w, 20 }, 0); y += 20; }
		for (int i = 0; i < n_results && i < room; i++) {
			draw_app_row(cr, (struct rect){ lp.x, y, lp.w, 20 }, results[i], 16, NULL, false);
			y += 20;
		}
		if (rc_exact && pre) { draw_cmd_row(cr, (struct rect){ lp.x, y, lp.w, 20 }, 0); y += 20; }
		if (more) {                                                /* the commands that begin with it */
			ui_text(cr, ui_font, "Commands", lp.x + 12, y + 2, 120, 0, 0.0, 0.2, 0.6, 1, false);
			cairo_set_source_rgba(cr, 0.80, 0.86, 0.94, 1); cairo_rectangle(cr, lp.x + 76, y + 10, lp.w - 84, 1); cairo_fill(cr);
			y += 20;
			for (int k = rc_exact ? 1 : 0; k < rc_count; k++) { draw_cmd_row(cr, (struct rect){ lp.x, y, lp.w, 20 }, k); y += 20; }
		}
		static const char *sl[2] = { "Search Everywhere", "Search the Internet" };
		for (int k = 0; k < 2; k++) {
			struct rect lr = { lp.x, all_y - 19 + k * 22, lp.w, 22 };
			if (is_hover(HK_SRCH, k)) draw_hl(cr, (struct rect){ lr.x + 2, lr.y, lr.w - 4, lr.h });
			add_hit(HK_SRCH, k, lr);
			draw_search_icon(cr, lr.x + 5, lr.y + 4);
			ui_text(cr, ui_font, sl[k], lr.x + 24, lr.y + 3, lr.w - 30, 0, 0.0, 0.2, 0.6, 1, false);
		}
	}
	cairo_restore(cr);
	if (sel >= app_row_count) sel = app_row_count - 1;
}

static void draw_menu(cairo_t *cr, double MX, double MY) {
	n_hits = 0;
	app_row_count = 0;
	struct rect menu = { MX, MY, MENU_W, MENU_H };
	add_hit(HK_MENU, 0, menu);

	/* glass: dark tint + the theme's border pieces */
	cairo_save(cr);
	rounded(cr, MX, MY, MENU_W, MENU_H, 8);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, MY, 0, MY + MENU_H);
	double bc[3];
	smcls = ui_scheme() >= UI_SCHEME_STANDARD;
	bool crystal = ui_scheme() == UI_SCHEME_AERO && ui_vstyle_color("crystal.band", (double[3]){ 0 });
	if (smcls) {                                                 /* Classic: the 3D face, square, raised */
		cairo_pattern_destroy(g); cairo_restore(cr);
		ui_classic_edge(cr, MX, MY, MENU_W, MENU_H, 0, true);
		cairo_save(cr); g = cairo_pattern_create_rgba(0, 0, 0, 0);
	} else if (ui_basic_theme(bc)) {                             /* Vista Basic: the same menu, opaque */
		(void)bc;                                                /* Basic's menu is neutral charcoal fading to black, whatever the colour */
		cairo_pattern_add_color_stop_rgb(g, 0, 50 / 255., 50 / 255., 50 / 255.);
		cairo_pattern_add_color_stop_rgb(g, 0.45, 30 / 255., 30 / 255., 30 / 255.);
		cairo_pattern_add_color_stop_rgb(g, 1, 3 / 255., 3 / 255., 3 / 255.);
	} else if (ui_vstyle_part("start/pane", NULL, NULL)) {       /* build 5259: its pictures have their own tint */
		cairo_pattern_add_color_stop_rgba(g, 0, 0, 0, 0, 0);
	} else if (crystal) {                                        /* Crystal: hardly any tint */
		cairo_new_path(cr); cairo_rectangle(cr, MX, MY, MENU_W, MENU_H);
		cairo_pattern_add_color_stop_rgba(g, 0, 0.02, 0.05, 0.06, 0.30); cairo_pattern_add_color_stop_rgba(g, 1, 0.02, 0.05, 0.06, 0.42);
	} else {
	cairo_pattern_add_color_stop_rgba(g, 0, 0.04, 0.045, 0.05, 0.55);
	cairo_pattern_add_color_stop_rgba(g, 1, 0.035, 0.04, 0.045, 0.62);
	}
	cairo_set_source(cr, g);
	cairo_fill(cr);
	cairo_pattern_destroy(g);
	cairo_restore(cr);
	int vsm[4], vsn; cairo_surface_t *vsbg = smcls ? NULL : ui_vstyle_part("start/background", vsm, &vsn);   /* an imported visual style */
	int spm[4], spn; cairo_surface_t *span = smcls ? NULL : ui_vstyle_part("start/pane", spm, &spn);       /* build 5259's left half, glass edge and all */
	if (span && vsbg) {
		double sw = LP_X + LP_W + 2;
		ui_vstyle_draw(cr, span, spm, spn, 0, MX, MY, sw, MENU_H, 1);
		ui_vstyle_draw(cr, vsbg, vsm, vsn, 0, MX + sw, MY, MENU_W - sw, MENU_H, 1);
	} else if (vsbg) ui_vstyle_draw(cr, vsbg, vsm, vsn, 0, MX, MY, MENU_W, MENU_H, 1);
	/* no dialog.svg fill here: its dark centre made a darker block next to the glass edge; the glass is the blur + one even tint */
	if (!smcls && !vsbg) {                                               /* the Aero sheen and rim, matched to the VM: lighter near the top, a pale inner edge and a dark outer one */
		cairo_set_line_width(cr, 1);
		if (crystal) {                                               /* square, a black line and a white one inside it */
			cairo_rectangle(cr, MX - 0.5, MY - 0.5, MENU_W + 1, MENU_H + 1); cairo_set_source_rgba(cr, 0, 0, 0, 0.8); cairo_stroke(cr);
			cairo_rectangle(cr, MX + 0.5, MY + 0.5, MENU_W - 1, MENU_H - 1); cairo_set_source_rgba(cr, 1, 1, 1, 0.65); cairo_stroke(cr);
		} else {
		rounded(cr, MX + 0.5, MY + 0.5, MENU_W - 1, MENU_H - 1, 8); cairo_set_source_rgba(cr, 0.62, 0.64, 0.66, 0.9); cairo_stroke(cr);
		rounded(cr, MX - 0.5, MY - 0.5, MENU_W + 1, MENU_H + 1, 8.5); cairo_set_source_rgba(cr, 0.15, 0.16, 0.18, 0.85); cairo_stroke(cr);
		}
	}

	/* left white panel */
	struct rect lp = { MX + LP_X, MY + LP_PAD_T, LP_W, LP_H };
	if (smcls) { double f[3]; ui_classic_face(f); cairo_set_source_rgb(cr, f[0], f[1], f[2]); cairo_rectangle(cr, lp.x, lp.y, lp.w, lp.h); cairo_fill(cr);   /* Classic: grey, an etched line on its right */
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, lp.x + lp.w + 1, lp.y, 1, lp.h); cairo_fill(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, lp.x + lp.w + 2, lp.y, 1, lp.h); cairo_fill(cr); }
	else if (span) { cairo_set_source_rgb(cr, 244 / 255., 244 / 255., 244 / 255.); cairo_rectangle(cr, lp.x + 2, lp.y + 2, lp.w - 4, lp.h); cairo_fill(cr); }
	else if (ui_vstyle_part("start/programs", NULL, NULL)) {           /* the style's programs pane */
		int pm[4], pn; cairo_surface_t *ps = ui_vstyle_part("start/programs", pm, &pn);
		ui_vstyle_draw(cr, ps, pm, pn, 0, lp.x, lp.y, lp.w, lp.h, 1);
	}
	else if (ui_dark()) {                                                /* the dark mode: Media Center's charcoal panel, a thin grey rim */
		rounded(cr, lp.x + 0.5, lp.y + 0.5, lp.w - 1, lp.h - 1, 3); cairo_set_source_rgb(cr, 0.10, 0.10, 0.11); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 0.30, 0.31, 0.34); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	else if (have_svg) draw_frame(cr, &svg_panel, "", lp);
	else { rounded(cr, lp.x, lp.y, lp.w, lp.h, 3); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr); }

	double all_y = lp.y + lp.h - ALL_ROW_H;
	draw_lists(cr, lp, all_y);

	/* All Programs / Back row */
	if (mode != M_SEARCH) draw_sep(cr, lp.x, all_y - 2, lp.w);
	struct rect ar = { lp.x, all_y, lp.w, ALL_ROW_H };
	if (mode != M_SEARCH) {
		{ int am[4], an; cairo_surface_t *as = smcls ? NULL : ui_vstyle_part("start/allprograms", am, &an);   /* the style's row: normal, hot, ... */
		  if (as) ui_vstyle_draw(cr, as, am, an, is_hover(HK_ALL, 0) ? 1 : 0, ar.x + 2, ar.y, ar.w - 4, ar.h, 1);
		  else if (is_hover(HK_ALL, 0)) draw_hl(cr, (struct rect){ ar.x + 2, ar.y, ar.w - 4, ar.h }); }
		add_hit(HK_ALL, 0, ar);
		draw_arrow(cr, ar.x + 10, ar.y + (ALL_ROW_H - 10) / 2.0, mode == M_ALL);
		{ double ac = smcls && is_hover(HK_ALL, 0) ? 1 : 0.08;
		ui_text(cr, ui_font, mode == M_ALL ? "Back" : "All Programs", ar.x + 41, ar.y + (ALL_ROW_H - 16) / 2.0,
			ar.w - 52, 0, ac, ac, ac, 1, false); }
	}

	/* search field */
	struct rect sr = { lp.x, MY + SEARCH_Y, LP_W, SEARCH_H };
	if (smcls) {                                                 /* Classic: a white box with the 2 px sunken edge */
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, sr.x, sr.y, sr.w, sr.h); cairo_fill(cr);
		ui_classic_edge(cr, sr.x, sr.y, sr.w, sr.h, 1, false);
	} else {
	rounded(cr, sr.x + 0.5, sr.y + 0.5, sr.w - 1, sr.h - 1, 4);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.35, 0.42, 0.52, 1);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	rounded(cr, sr.x + 1.5, sr.y + 1.5, sr.w - 3, sr.h - 3, 3);
	cairo_set_source_rgba(cr, 0.65, 0.72, 0.82, 0.55);
	cairo_stroke(cr);
	}
	add_hit(HK_SEARCH, 0, sr);
	/* the placeholder is italic in Vista */
	static char italic[64];
	if (!italic[0]) {
		snprintf(italic, sizeof italic, "%s", ui_font);
		char *sp = strrchr(italic, ' ');
		if (sp) { char sz[16]; snprintf(sz, sizeof sz, "%s", sp + 1); *sp = 0; snprintf(sp, sizeof italic - (sp - italic), " Italic %s", sz); }
	}
	double ty = sr.y + (SEARCH_H - 16) / 2.0;
	if (*query) ui_text(cr, ui_font, query, sr.x + 8, ty, sr.w - 34, 0, 0.05, 0.05, 0.05, 1, false);
	else ui_text(cr, italic, "Start Search", sr.x + 8, ty, sr.w - 34, 0, 0.45, 0.45, 0.45, 1, false);
	if (*query) { /* while typing, an x clears the field, like Vista */
		cairo_set_source_rgb(cr, 0.25, 0.45, 0.8); cairo_set_line_width(cr, 1.6);
		double cx = sr.x + sr.w - 14, cy = sr.y + SEARCH_H / 2.0;
		cairo_move_to(cr, cx - 3, cy - 3); cairo_line_to(cr, cx + 3, cy + 3); cairo_move_to(cr, cx + 3, cy - 3); cairo_line_to(cr, cx - 3, cy + 3);
		cairo_stroke(cr);
		add_hit(HK_SRCH, 2, (struct rect){ sr.x + sr.w - 24, sr.y, 24, sr.h });
	} else draw_search_icon(cr, sr.x + sr.w - 21, sr.y + (SEARCH_H - 13) / 2.0);

	/* right column */
	double ry = MY + LINK_TOP;
	double rx = MX + RP_X;
	double recent_y = -1; bool pend_sep = false;
	for (int i = 0; i < N_LINKS; i++) {
		int lm = link_mode(i);
		if (links[i].sep_before) pend_sep = true;
		if (lm == 2) continue;
		if (pend_sep && i > 0) {
			pend_sep = false;
			if (smcls) draw_sep(cr, rx - 2, ry + 1, RP_W + 4);
			else { cairo_set_source_rgba(cr, 1, 1, 1, 0.22); cairo_rectangle(cr, rx + 6, ry + 1, RP_W - 12, 1); cairo_fill(cr); }
			ry += LINK_SEP;
		}
		pend_sep = false;
		struct rect r = { rx, ry, RP_W, LINK_H };
		if (i == fly_link) recent_y = ry;
		bool lh = is_hover(HK_LINK, i) || (flyout_open && i == fly_link);
		if (lh) { if (smcls) draw_hl(cr, r); else draw_frame(cr, &svg_sidebar, "menuitem", r); }
		add_hit(HK_LINK, i, r);
		bool user = !strcmp(links[i].label, "@USER");
		double lc = smcls && !lh ? 0 : 1;                              /* white on the glass; Classic: black, white when selected */
		if (crystal) for (int k = 0; k < 4; k++)                       /* a dark edge: the clear menu may lie over a white window */
			ui_text(cr, ui_font, user ? username : links[i].label, rx + 12 + (k == 0) - (k == 1), ry + (LINK_H - 16) / 2.0 + (k == 2) - (k == 3), RP_W - 20, 0, 0, 0, 0, 0.55, false);
		ui_text(cr, ui_font, user ? username : links[i].label, rx + 12, ry + (LINK_H - 16) / 2.0, RP_W - 20, 0,
			lc, lc, lc, 1, false);
		if (lm == 1) {                                 /* a cascade's arrow, as in Vista */
			if (ui_dark() && !lh) dk_text_src(cr, 0, 0, 0); else cairo_set_source_rgba(cr, lc, lc, lc, 0.9);
			double ax = rx + RP_W - 14, ay = ry + LINK_H / 2.0;
			cairo_move_to(cr, ax, ay - 4); cairo_line_to(cr, ax + 4, ay); cairo_line_to(cr, ax, ay + 4);
			cairo_close_path(cr);
			cairo_fill(cr);
		}
		ry += LINK_H;
	}

	if (flyout_open && recent_y >= 0) draw_flyout(cr, MX + MENU_W - 6, recent_y, MY, MENU_H);

	/* user picture (overlaps the top edge of the menu); pointing at a place on the right shows its icon there instead,
	 * as Vista does: the 256 px picture drawn at 64 px, centred on the frame (measured on the VM), cross-faded */
	{
		static int shown = -2, prev = -2; static double fade_t;
		int at = kf.kind == HK_LINK ? kf.idx : kf.kind == HK_NONE && hov.kind == HK_LINK ? hov.idx : -1, want = at >= 0 && link_frame_icon(at) ? at : -1;
		if (want != shown) { prev = shown == -2 ? want : shown; shown = want; fade_t = now_ms(); }
		double k = fmin(1, (now_ms() - fade_t) / 200.0);
		if (k < 1) dirty = true;
		double fcx = MX + RP_X + RP_W / 2.0, fcy = MY - 22 + 27;
		for (int pass = 0; pass < 2; pass++) {
			int who = pass ? shown : prev; double a = pass ? k : 1 - k;
			if (a <= 0.01 || who < 0) continue;
			cairo_surface_t *ic = link_frame_icon(who);
			if (!ic) continue;
			double iw = cairo_image_surface_get_width(ic);
			cairo_save(cr); cairo_translate(cr, fcx - 32, fcy - 32); cairo_scale(cr, 64 / iw, 64 / iw);
			ui_paint_best(cr, ic, a); cairo_restore(cr);
		}
		double pa = (shown < 0 ? k : 1 - k); if (prev >= 0 && shown >= 0) pa = 0; if (prev < 0 && shown < 0) pa = 1;   /* the account picture's own share of the fade */
		if (pa > 0.01) {
		cairo_push_group(cr);
		static cairo_surface_t *frame;
		if (!frame) {
			char frame_path[1024];
			snprintf(frame_path, sizeof frame_path, "%s/start/user-frame.png", ui_assets_dir());
			frame = cairo_image_surface_create_from_png(frame_path);
		}
		double fw = 54, fh = 54, fx = MX + RP_X + RP_W / 2.0 - fw / 2.0, fy = MY - 22;
		add_hit(HK_USERPIC, 0, (struct rect){ fx, fy, fw, fh });   /* a click: another picture */
		/* the account picture inside the frame (~/.face, else Vista's default) */
		cairo_surface_t *pic = logon_user_picture();
		if (pic) {
			double pw = cairo_image_surface_get_width(pic), ph = cairo_image_surface_get_height(pic);
			cairo_save(cr);
			rounded(cr, fx + 3, fy + 3, fw - 6, fh - 6, 3);
			cairo_clip(cr);
			cairo_translate(cr, fx + 3, fy + 3); cairo_scale(cr, (fw - 6) / pw, (fh - 6) / ph);
			ui_paint_best(cr, pic, 1);
			cairo_restore(cr);
		}
		if (cairo_surface_status(frame) == CAIRO_STATUS_SUCCESS) {
			double iw = cairo_image_surface_get_width(frame), ih = cairo_image_surface_get_height(frame);
			cairo_save(cr);
			cairo_translate(cr, fx, fy);
			cairo_scale(cr, fw / iw, fh / ih);
			cairo_set_source_surface(cr, frame, 0, 0);
			cairo_paint(cr);
			cairo_restore(cr);
		}
		cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, pa);
		}
	}

	/* power / lock / more buttons */
	{
		double bx = MX + MENU_W - 12 - (54 + 53 + 24), by = MY + SEARCH_Y + 1;
		/* the first button follows the power button action of the real Vista: red for Shut Down (the default in the
		 * reference machine), amber for Sleep. ~/.config/wayhorn/startmenu: power=shutdown|sleep */
		static int pw = -1;
		if (pw < 0) {
			pw = 1;
			const char *home = getenv("HOME");
			char cp[600], ln[80];
			snprintf(cp, sizeof cp, "%s/.config/wayhorn/startmenu", home ? home : ".");
			FILE *cf = fopen(cp, "r");
			while (cf && fgets(ln, sizeof ln, cf)) if (!strncmp(ln, "power=sleep", 11)) pw = 0;
			if (cf) fclose(cf);
		}
		const struct { const char *p; int w; int gw, gh; enum hit_kind k; } b[3] = {
			{ pw ? "shutdown" : "sleep", 54, 16, 17, HK_POWER }, { "lock", 53, 15, 16, HK_LOCK }, { "more", 24, 20, 21, HK_MORE } };
		double x = bx;
		cairo_surface_t *foot = smcls ? NULL : ui_vstyle_part("start/footer", NULL, NULL), *fa = ui_vstyle_part("start/footerarrow", NULL, NULL), *fg = ui_vstyle_part("start/footerglyph", NULL, NULL);
		if (foot && fa && fg) {                                       /* build 5259: Lock with its arrow, then the red Shut Down; 32 px frames, the button in the middle */
			static const struct { enum hit_kind k; int sx, w, dx; } f[3] = { { HK_LOCK, 0, 54, 0 }, { HK_MORE, 0, 20, 54 }, { HK_POWER, 56, 56, 77 } };
			for (int i = 0; i < 3; i++) {
				int st = is_pressed(f[i].k, 0) ? 2 : is_hover(f[i].k, 0) ? 1 : 0; double dx = bx + f[i].dx, dy = by - 4;
				cairo_save(cr); cairo_rectangle(cr, dx, dy, f[i].w, 32); cairo_clip(cr);
				cairo_set_source_surface(cr, i == 1 ? fa : foot, dx - f[i].sx, dy - st * 32); cairo_paint(cr); cairo_restore(cr);
				if (i == 1) { cairo_save(cr); cairo_rectangle(cr, dx + 5, dy + 13, 9, 7); cairo_clip(cr); cairo_set_source_surface(cr, fg, dx + 5, dy + 13 - st * 7); cairo_paint(cr); cairo_restore(cr); }
				add_hit(f[i].k, 0, (struct rect){ dx, by, f[i].w - (i == 2 ? 6 : 0), 24 });
			}
		} else
		for (int i = 0; i < 3; i++) {
			struct rect r = { x, by, b[i].w, 24 };
			char pref[32];
			if (is_pressed(b[i].k, 0)) snprintf(pref, sizeof pref, "%s-pressed", b[i].p);
			else if (is_hover(b[i].k, 0)) snprintf(pref, sizeof pref, "%s-hover", b[i].p);
			else snprintf(pref, sizeof pref, "%s", b[i].p);
			int um[4], un; cairo_surface_t *us = i == 2 && !smcls ? ui_vstyle_part("start/powerarrow", um, &un) : NULL;
			if (smcls) ui_classic_edge(cr, r.x, r.y, r.w, r.h, is_pressed(b[i].k, 0) ? 1 : 0, true);
			else if (us) ui_vstyle_draw(cr, us, um, un, is_pressed(b[i].k, 0) ? 2 : is_hover(b[i].k, 0) ? 1 : 0, r.x, r.y, r.w, r.h, 1);   /* the style's arrow button */
			else draw_frame(cr, &svg_buttons, pref, r);
			char gid[40];
			snprintf(gid, sizeof gid, "#%s", b[i].p);
			struct rect src;
			if (have_svg && svg_element_rect(&svg_buttons, gid, &src)) {
				struct rect dst = { r.x + (r.w - b[i].gw) / 2, r.y + (r.h - b[i].gh) / 2, b[i].gw, b[i].gh };
				if (smcls) {                                     /* Classic: the same glyph in black */
					cairo_push_group(cr); svg_draw_element(cr, &svg_buttons, gid, src, dst); cairo_pattern_t *m = cairo_pop_group(cr);
					cairo_set_source_rgb(cr, 0, 0, 0); cairo_mask(cr, m); cairo_pattern_destroy(m);
				} else svg_draw_element(cr, &svg_buttons, gid, src, dst);
			} else if (!smcls) plain_glyph(cr, b[i].k, r.x + r.w / 2, r.y + r.h / 2);
			add_hit(b[i].k, 0, r);
			x += b[i].w;
		}
		/* flyout for the arrow button */
		if (pmenu_open) {                                              /* Vista's light power menu: Switch User, Log Off, Lock | Restart | Sleep, Shut Down */
			static struct citem pit[6]; static const int map[6] = { 0, 1, 2, 3, 4, 6 };
			for (int i = 0; i < 6; i++) pit[i] = (struct citem){ pmenu[map[i]].label, false, true, i == 3 || i == 4, map[i] };
			double pw = 120, ph = citem_y(pit, 6, 5) + 25;
			draw_light_menu(cr, bx + 54 + 53 + 24 - pw, by - ph - 4, pit, 6, HK_PMENU, pw);
		}
	}

	if (ctx_open) draw_light_menu(cr, ctx_x, ctx_y, ctx_items, n_ctx_items, HK_CTX, 120);
}


/* ---------- the Longhorn Start menu ---------- */

static bool lh_layout(void) {
	return !classic && ui_scheme() < UI_SCHEME_STANDARD && ui_vstyle_part("start/logoff", NULL, NULL) && ui_vstyle_part("taskbar/startbutton", NULL, NULL);
}
/* the style is Beta 1's (build 5112): the word on its Start button, and no Plex Sidebar */
static bool lh_beta1(void) { double c[3]; return ui_vstyle_color("taskbar/startbutton.label", c) && !ui_vstyle_part("sidebar/background", NULL, NULL); }
static void lh_part(cairo_t *cr, const char *part, int state, double x, double y, double w, double h) {
	int m[4], n; cairo_surface_t *ps = ui_vstyle_part(part, m, &n);
	if (ps) ui_vstyle_draw(cr, ps, m, n, state, x, y, w, h, 1);
}
/* one 24 px picture out of a strip of them (the Log Off bar's: [switch user] [log off] [shut down]), normal or hot */
static void lh_strip_icon(cairo_t *cr, const char *part, int idx, int state, double x, double y) {
	int m[4], n; cairo_surface_t *ps = ui_vstyle_part(part, m, &n);
	if (!ps) return;
	int fh = cairo_image_surface_get_height(ps) / (n > 0 ? n : 1); if (state >= n) state = n - 1;
	cairo_save(cr); cairo_rectangle(cr, x, y, fh, fh); cairo_clip(cr);
	cairo_set_source_surface(cr, ps, x - idx * fh, y - state * fh); cairo_paint(cr); cairo_restore(cr);
}
/* the place's picture at 24 px: Vista's own (imageres), else the icon theme's */
static cairo_surface_t *lh_link_icon(int i) {
	static cairo_surface_t *c[N_LINKS]; static bool tried[N_LINKS]; static int had;
	const int isz = lh48 ? 32 : 24;                              /* build 5048: 32 px */
	if (had != isz) { for (int k = 0; k < N_LINKS; k++) { if (c[k]) cairo_surface_destroy(c[k]); c[k] = NULL; tried[k] = false; } had = isz; }
	if (i < 0 || i >= N_LINKS) return NULL;
	if (!tried[i]) {
		tried[i] = true;
		static const struct { const char *l, *f; } own[] = { { "@USER", "home" }, { "Documents", "documents" }, { "Pictures", "pictures" }, { "Music", "music" }, { "Computer", "computer" }, { "Network", "network" }, { "Printers", "printer" } };
		cairo_surface_t *big = NULL; char p[1200], rel[80];                   /* the build's own icon first */
		for (size_t k = 0; k < sizeof own / sizeof *own; k++) if (!strcmp(links[i].label, own[k].l)) { snprintf(rel, sizeof rel, "explorer/%s_48.png", own[k].f); ui_asset(rel, p, sizeof p); if (strncmp(p, ui_assets_dir(), strlen(ui_assets_dir()))) big = cairo_image_surface_create_from_png(p); }
		if (!strcmp(links[i].label, "Control Panel")) { ui_asset("icons/control-panel.png", p, sizeof p); if (strncmp(p, ui_assets_dir(), strlen(ui_assets_dir()))) big = cairo_image_surface_create_from_png(p); }
		if (big && cairo_surface_status(big) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(big); big = NULL; }
		if (!big) big = link_frame_icon(i);
		if (big) {
			c[i] = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, isz, isz);
			cairo_t *t = cairo_create(c[i]); double sc = (double)isz / cairo_image_surface_get_width(big);
			cairo_scale(t, sc, sc); cairo_set_source_surface(t, big, 0, 0); cairo_pattern_set_filter(cairo_get_source(t), CAIRO_FILTER_BEST); cairo_paint(t); cairo_destroy(t);
		} else {
			const char *l = links[i].label;
			const char *nm = !strcmp(l, "@USER") ? "user-home" : !strcmp(l, "Printers") ? "printer" : !strcmp(l, "Run...") ? "system-run" : "folder";
			c[i] = ui_icon_or_app(nm, isz);
			if (c[i]) cairo_surface_reference(c[i]);
		}
	}
	return c[i];
}


/* a cascade of All Programs: its rows (a folder, f >= 0, or a program), bottom-aligned at `bottom` or top-aligned at
 * `top` (a folder's own), in columns when they do not fit; build 4074's: white, a grey rim, 22 px rows, the 16 px icon
 * 10 px in, the name at 38, an arrow for a folder (VM) */
struct lhrow { int f, app; };
static struct rect lh_cascade(cairo_t *cr, double x, double top, double bottom, double limit_top, const struct lhrow *it, int n) {
	if (n <= 0) return (struct rect){ 0, 0, 0, 0 };
	int maxr = (int)((bottom - limit_top - 4) / 22); if (maxr < 1) maxr = 1;
	int cols = (n + maxr - 1) / maxr, rows = n < maxr ? n : maxr;
	double w = 180;
	for (int i = 0; i < n; i++) { double t = ui_text_width(lh_font, it[i].f >= 0 ? folder_name[it[i].f] : apps[it[i].app].name) + 38 + 30; if (t > w) w = t; }
	if (w > 300) w = 300;
	double h = rows * 22 + 4, y = top >= 0 ? top : bottom - h;
	if (y + h > bottom) y = bottom - h;
	if (y < limit_top) y = limit_top;
	double W = cols * w;
	if (x + W > surf_w - 6) x = surf_w - 6 - W;
	struct rect box = { x, y, W, h };
	cairo_set_source_rgba(cr, 0, 0, 0, 0.22); cairo_rectangle(cr, x + 4, y + 4, W, h); cairo_fill(cr);   /* the shadow */
	cairo_set_source_rgb(cr, 116 / 255.0, 124 / 255.0, 126 / 255.0); cairo_rectangle(cr, x, y, W, h); cairo_fill(cr);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 1, y + 1, W - 2, h - 2); cairo_fill(cr);
	add_hit(HK_MENU, 3, box);
	static cairo_surface_t *fold16;
	if (!fold16) fold16 = fly_icon("explorer/folder_16.png");
	for (int i = 0; i < n; i++) {
		int c = i / maxr, r = i % maxr;
		struct rect rr = { x + c * w + 2, y + 2 + r * 22, w - 4, 22 };
		bool folder = it[i].f >= 0;
		bool on = folder ? (is_hover(HK_LHFOLD, it[i].f) || lh_fold == it[i].f) : is_hover(HK_APP, it[i].app);
		if (on) draw_hl(cr, rr);
		add_hit(folder ? HK_LHFOLD : HK_APP, folder ? it[i].f : it[i].app, rr);
		cairo_surface_t *ic = folder ? fold16 : ui_icon_or_app(apps[it[i].app].icon, 16);
		if (ic) { double sc = 16.0 / cairo_image_surface_get_width(ic); cairo_save(cr); cairo_translate(cr, rr.x + 8, rr.y + 3); cairo_scale(cr, sc, sc); ui_paint_best(cr, ic, 1); cairo_restore(cr); }
		double tc = on ? 1 : 0.216;
		ui_text(cr, lh_font, folder ? folder_name[it[i].f] : apps[it[i].app].name, rr.x + 36, rr.y + 4, rr.w - 36 - 18, 0, tc, tc, tc, 1, false);
		if (folder) { cairo_set_source_rgb(cr, tc, tc, tc); double ax = rr.x + rr.w - 9, ay = rr.y + 11;
			cairo_move_to(cr, ax, ay - 3.5); cairo_line_to(cr, ax + 3.5, ay); cairo_line_to(cr, ax, ay + 3.5); cairo_close_path(cr); cairo_fill(cr); }
	}
	return box;
}
static void lh_draw_all(cairo_t *cr, double MX, double MY) {
	static struct lhrow *rows; static int cap;
	if (cap < n_apps + F_COUNT) { cap = n_apps + F_COUNT; rows = realloc(rows, cap * sizeof *rows); }
	int n = 0;
	for (int f = 0; f < F_COUNT; f++) { bool any = false; for (int i = 0; i < n_apps && !any; i++) any = apps[i].cat == f; if (any) rows[n++] = (struct lhrow){ f, -1 }; }
	for (int i = 0; i < n_apps; i++) if (apps[i].cat < 0 && !is_hidden(apps[i].id)) rows[n++] = (struct lhrow){ -1, i };
	cur_layer = LAY_ALL; lh_c1 = lh_cascade(cr, MX + 145, -1, MY + 500, 0, rows, n); cur_layer = LAY_MENU;    /* VM: x 145, its bottom with the All Programs row's */
	lh_c2 = (struct rect){ 0, 0, 0, 0 };
	if (lh_fold < 0) return;
	double fy = -1;
	for (int k = 0; k < n_hits; k++) if (hits[k].kind == HK_LHFOLD && hits[k].idx == lh_fold) fy = hits[k].r.y - 2;
	int m = 0;
	for (int i = 0; i < n_apps; i++) if (apps[i].cat == lh_fold) rows[m++] = (struct lhrow){ -1, i };
	cur_layer = LAY_SUB; lh_c2 = lh_cascade(cr, lh_c1.x + lh_c1.w - 3, fy, MY + LH_H, 0, rows, m); cur_layer = LAY_MENU;
}

static void draw_menu_lh(cairo_t *cr, double MX, double MY) {
	n_hits = 0;
	app_row_count = 0;
	add_hit(HK_MENU, 0, (struct rect){ MX, MY, LH_W, LH_H });
	double white[3] = { 1, 1, 1 }, dark[3] = { 0.216, 0.216, 0.22 };

	/* the user pane: the style's picture, the account picture in its frame, the name in white */
	if (LH_HEAD) {
	lh_part(cr, "start/userpane", 0, MX, MY, LH_W, LH_HEAD);
	bool b1 = lh_beta1(); double ux = MX + (b1 ? 8 : 10), uy = MY + (b1 ? 8 : 9);   /* the 48 px picture (VM) */
	if (b1) lh_part(cr, "start/userpicture", 0, MX - 1, MY - 1, 65, 65);   /* Beta 1's glass frame: 9 px around it */
	else lh_part(cr, "start/userpicture", 0, MX + 1, MY, 58, 58);          /* the frame, 6 px of it transparent */
	add_hit(HK_USERPIC, 0, (struct rect){ ux, uy, 48, 48 });
	cairo_surface_t *pic = logon_user_picture();
	if (pic) {
		double pw = cairo_image_surface_get_width(pic), ph = cairo_image_surface_get_height(pic);
		cairo_save(cr); cairo_rectangle(cr, ux, uy, 48, 48); cairo_clip(cr);
		cairo_translate(cr, ux, uy); cairo_scale(cr, 48 / pw, 48 / ph);
		ui_paint_best(cr, pic, 1); cairo_restore(cr);
	}
	{ double c[3]; if (!ui_vstyle_color("start/userpane.text", c)) memcpy(c, white, sizeof c);
	  for (int k = 0; k < 2; k++) ui_text(cr, "Tahoma Bold 13", username, MX + 68 + 1.5 + k * 0.5, MY + 19 + 1.5 + k * 0.5, LH_W - 80, 0, 0, 0, 0, 0.45, false);   /* the style's shadow: black, 2 px down and right, soft */
	  ui_text(cr, "Tahoma Bold 13", username, MX + 68, MY + 19, LH_W - 80, 0, c[0], c[1], c[2], 1, false); }
	}

	/* the two lists: the programs on the left, the places on the right */
	double by = MY + LH_HEAD, bh = LH_H - LH_HEAD - LH_FOOT;
	lh_part(cr, "start/proglist", 0, MX, by, LH_SPLIT, bh);
	lh_part(cr, "start/placeslist", 0, MX + LH_SPLIT, by, LH_W - LH_SPLIT, bh);

	struct rect lp = { MX + 2, by + 6, LH_SPLIT - 2, bh - 6 };
	double all_y = MY + LH_H - 71;                                 /* the All Programs row, 71 px above the bottom (VM: 24 px, a rule 5 px above it) */
	draw_lists(cr, lp, all_y);
	if (mode != M_SEARCH) {
		draw_sep(cr, MX + 2, all_y - 5, LH_SPLIT - 2);
		struct rect ar = { MX + 8, all_y + 1, 137, 24 };
		bool ah = is_hover(HK_ALL, 0) || lh_all;
		if (ah) draw_hl(cr, ar);
		add_hit(HK_ALL, 0, (struct rect){ MX + 2, all_y, LH_SPLIT - 4, 26 });
		double c[3]; if (!ui_vstyle_color("start/moreprograms.text", c)) memcpy(c, dark, sizeof c);
		if (ah) memcpy(c, lh_hltext, sizeof c);
		ui_text_mn(cr, lh_font_bold, mode == M_ALL ? "&Back" : "All &Programs", MX + 47, all_y + 5, 80, 0, c[0], c[1], c[2], 1, false);
		if (lh48 && mode == M_ALL) { cairo_save(cr); cairo_translate(cr, MX + 34, 0); cairo_scale(cr, -1, 1); lh_strip_icon(cr, "start/moreprogramsarrow", 0, ah ? 1 : 0, 0, all_y); cairo_restore(cr); }   /* Back: the arrow turned round (VM) */
		else lh_strip_icon(cr, "start/moreprogramsarrow", 0, ah ? 1 : 0, MX + (lh48 ? 8 : 128), all_y);
	}

	/* the places: bold for your own folders and Computer (the first groups), then the system ones; 30 px rows,
	 * the style's rule between groups, a cascade's arrow on the right */
	double ry = by + 6, rx = MX + LH_SPLIT, recent_y = -1; bool pend_sep = false; int group = 0;
	double row_h = LH_HEAD ? 30 : 36;
	if (lh48) { int nr = 0, ng = 0; for (int i = 0; i < N_LINKS; i++) { if (links[i].sep_before && i > 0) ng++; if (link_mode(i) != 2) nr++; } row_h = floor(fmin(40, (bh - 10 - 6 * ng) / (nr ? nr : 1))); }
	double pc[3]; if (!ui_vstyle_color("start/placeslist.text", pc)) memcpy(pc, dark, sizeof pc);
	for (int i = 0; i < N_LINKS; i++) {
		int lm = link_mode(i);
		if (links[i].sep_before && i > 0) { pend_sep = true; group++; }
		if (lm == 2) continue;
		if (pend_sep) {
			pend_sep = false;
			int m[4], n; cairo_surface_t *ps = ui_vstyle_part("start/placessep", m, &n);
			if (ps) ui_vstyle_draw(cr, ps, m, n, 0, rx + 8, ry + 2, LH_W - LH_SPLIT - 16, cairo_image_surface_get_height(ps) / (n > 0 ? n : 1), 1);
			ry += 6;
		}
		double rh = row_h;
		struct rect r = { rx + 7, ry + 2, LH_W - LH_SPLIT - 13, rh - 4 };
		if (i == fly_link) recent_y = ry;
		bool on = is_hover(HK_LINK, i) || (flyout_open && i == fly_link);
		if (on) draw_hl(cr, r);
		add_hit(HK_LINK, i, (struct rect){ rx + 2, ry, LH_W - LH_SPLIT - 4, rh });
		cairo_surface_t *ic = lh_link_icon(i);
		if (ic) { cairo_set_source_surface(cr, ic, rx + 8, ry + (rh - (lh48 ? 32 : 24)) / 2.0); cairo_paint(cr); }
		const double *tc = on ? lh_hltext : pc;
		ui_text(cr, group < 2 ? lh_font_bold : lh_font, !strcmp(links[i].label, "@USER") ? username : links[i].label,
			rx + (lh48 ? 45 : 37), ry + (rh - 16) / 2.0, LH_W - LH_SPLIT - 60, 0, tc[0], tc[1], tc[2], 1, false);
		if (lm == 1) {
			cairo_set_source_rgb(cr, tc[0], tc[1], tc[2]);
			double ax = MX + 366, ay = ry + rh / 2.0;
			cairo_move_to(cr, ax, ay - 3.5); cairo_line_to(cr, ax + 3.5, ay); cairo_line_to(cr, ax, ay + 3.5); cairo_close_path(cr); cairo_fill(cr);
		}
		ry += row_h;
	}
	if (flyout_open && recent_y >= 0) draw_flyout(cr, MX + LH_W - 4, recent_y, MY, LH_H);

	/* the Log Off / Shut down bar */
	double fy = MY + LH_H - LH_FOOT;
	lh_part(cr, "start/logoff", 0, MX, fy, LH_W, LH_FOOT);
	double fc[3]; if (!ui_vstyle_color("start/logoff.text", fc)) memcpy(fc, white, sizeof fc);
	bool beta1 = lh_beta1();
	if (lh48) {                                                    /* build 5048 (VM): a plain search box, Log Off with its arrow, Shut Down */
		struct rect sr = { MX + 4, fy + 1, LH_SPLIT - 4, 24 };
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, sr.x, sr.y, sr.w, sr.h); cairo_fill(cr);
		cairo_save(cr); cairo_rectangle(cr, sr.x, sr.y, sr.w - 2, sr.h); cairo_clip(cr);
		int qw = *query ? ui_text_width(lh_font, query) : 0; double qx = sr.x + 3 - fmax(0, qw - (sr.w - 12));
		if (*query) ui_text(cr, lh_font, query, qx, sr.y + 5, qw + 10, 0, 0, 0, 0, 1, false);
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, floor(qx + qw + 1), sr.y + 4, 1, sr.h - 8); cairo_fill(cr); cairo_restore(cr);
		add_hit(HK_SEARCH, 0, sr);
		static const struct { const char *label; int act; double x, tx, w; } bb[2] = { { "Log Off", 1, 196, 226, 76 }, { "Shut Down", 5, 286, 315, 90 } };
		for (int k = 0; k < 2; k++) {
			struct rect r = { MX + bb[k].x - 2, fy + 4, bb[k].w, 32 };
			bool on = is_hover(HK_PMENU, bb[k].act) && !pmenu_open;
			if (on) draw_hl(cr, r);
			add_hit(HK_PMENU, bb[k].act, r);
			lh_strip_icon(cr, "start/logoffbuttons", k + 1, on ? 1 : 0, MX + bb[k].x, fy + 8);
			const double *bc = on ? lh_hltext : fc;
			ui_text(cr, lh_font, bb[k].label, MX + bb[k].tx, fy + 13, 62, 0, bc[0], bc[1], bc[2], 1, false);
		}
	} else if (beta1) {                                            /* Beta 1 (build 5112, VM): the search box, Lock, Shut Down */
		struct rect sr = { MX + 5, fy + 9, LH_SPLIT - 9, 23 };
		cairo_set_source_rgb(cr, 0.28, 0.28, 0.28); cairo_rectangle(cr, sr.x, sr.y, sr.w, sr.h); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.98, 0.99, 0.98); cairo_rectangle(cr, sr.x + 1, sr.y + 1, sr.w - 2, sr.h - 2); cairo_fill(cr);
		cairo_pattern_t *lg = cairo_pattern_create_linear(0, sr.y, 0, sr.y + sr.h);
		cairo_pattern_add_color_stop_rgb(lg, 0, 0.95, 0.97, 0.98); cairo_pattern_add_color_stop_rgb(lg, 1, 0.70, 0.75, 0.82);
		cairo_set_source(cr, lg); cairo_rectangle(cr, sr.x + sr.w - 24, sr.y + 1, 23, sr.h - 2); cairo_fill(cr); cairo_pattern_destroy(lg);
		cairo_set_source_rgb(cr, 0.22, 0.42, 0.68); cairo_set_line_width(cr, 1.8);
		cairo_new_path(cr); cairo_arc(cr, sr.x + sr.w - 10.5, sr.y + 9.5, 4, 0, 2 * M_PI); cairo_stroke(cr);
		cairo_set_line_width(cr, 2.4); cairo_move_to(cr, sr.x + sr.w - 13.5, sr.y + 12.5); cairo_line_to(cr, sr.x + sr.w - 18, sr.y + 17); cairo_stroke(cr);
		cairo_save(cr); cairo_rectangle(cr, sr.x + 3, sr.y, sr.w - 28, sr.h); cairo_clip(cr);
		int qw = *query ? ui_text_width(lh_font, query) : 0; double qx = sr.x + 5 - fmax(0, qw - (sr.w - 36));   /* a long search shows its end */
		if (*query) ui_text(cr, lh_font, query, qx, sr.y + 5, qw + 10, 0, 0, 0, 0, 1, false);
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, floor(qx + qw + 1), sr.y + 4, 1, sr.h - 8); cairo_fill(cr); cairo_restore(cr);
		add_hit(HK_SEARCH, 0, sr);
		static const struct { const char *label, *plain; double x, tx, w; } bb[2] = { { "Loc&k", "Lock", 194, 220, 58 }, { "Sh&ut Down", "Shut Down", 262, 289, 90 } };
		for (int k = 0; k < 2; k++) {
			struct rect r = { MX + bb[k].x - 2, fy + 4, bb[k].w, 32 };
			int hk = k ? HK_PMENU : HK_LOCK, act = k ? 5 : 0; bool on = is_hover(hk, act) && !pmenu_open;
			if (on) draw_hl(cr, r);
			add_hit(hk, act, r);
			lh_strip_icon(cr, "start/logoffbuttons", k, on ? 1 : 0, MX + bb[k].x, fy + 8);
			const double *bc = on ? lh_hltext : fc;
			ui_text_mn(cr, lh_font, bb[k].label, MX + bb[k].tx, fy + 13, 80, 0, bc[0], bc[1], bc[2], 1, false);
		}
	}
	static const struct { const char *label; int icon, act; double x, tx; } fb[2] = { { "&Log Off", 1, 1, 196, 225 }, { "Sh&ut down", 2, 5, 272, 301 } };
	for (int k = 0; k < 2 && !beta1 && !lh48; k++) {
		double tw = ui_text_width(lh_font, fb[k].label[0] == '&' ? fb[k].label + 1 : "Shut down");
		struct rect r = { MX + fb[k].x - 2, fy + 4, fb[k].tx - fb[k].x + tw + 8, 32 };
		bool on = is_hover(HK_PMENU, fb[k].act) && !pmenu_open;
		if (on) draw_hl(cr, r);
		add_hit(HK_PMENU, fb[k].act, r);
		lh_strip_icon(cr, "start/logoffbuttons", fb[k].icon, on ? 1 : 0, MX + fb[k].x, fy + 6);
		ui_text_mn(cr, lh_font, fb[k].label, MX + fb[k].tx, fy + 12, 80, 0, fc[0], fc[1], fc[2], 1, false);
	}
	{ double mx = MX + (lh48 ? 270 : 358); struct rect r = { mx, fy + 8, 15, 24 };                /* the arrow beside Shut down: the other choices */
	  if (is_hover(HK_MORE, 0) || pmenu_open) draw_hl(cr, r);
	  add_hit(HK_MORE, 0, r);
	  cairo_set_source_rgb(cr, fc[0], fc[1], fc[2]);
	  cairo_move_to(cr, mx + 4.5, fy + 18.5); cairo_line_to(cr, mx + 11.5, fy + 18.5); cairo_line_to(cr, mx + 8, fy + 22); cairo_close_path(cr); cairo_fill(cr); }
	if (lh_all) lh_draw_all(cr, MX, MY);
	if (pmenu_open) {
		static struct citem pit[6]; static const int map[6] = { 0, 1, 2, 3, 4, 6 };
		for (int i = 0; i < 6; i++) pit[i] = (struct citem){ pmenu[map[i]].label, false, true, i == 3 || i == 4, map[i] };
		double pw = 120, ph = citem_y(pit, 6, 5) + 25;
		draw_light_menu(cr, MX + LH_W - pw, fy - ph + 4, pit, 6, HK_PMENU, pw);
	}
	if (ctx_open) draw_light_menu(cr, ctx_x, ctx_y, ctx_items, n_ctx_items, HK_CTX, 120);
}

/* ---------- actions ---------- */

static int power_action_index(void) {
	const char *home = getenv("HOME");
	char cp[600], ln[80];
	snprintf(cp, sizeof cp, "%s/.config/wayhorn/startmenu", home ? home : ".");
	FILE *cf = fopen(cp, "r");
	int idx = 6;                                  /* Shut Down */
	while (cf && fgets(ln, sizeof ln, cf)) if (!strncmp(ln, "power=sleep", 11)) idx = 4;
	if (cf) fclose(cf);
	return idx;
}

static void activate(struct hit h) {
	switch (h.kind) {
	case HK_CTX:
		ctx_open = false;
		switch (ctx_items[h.idx].act) {
		case CA_OPEN: case CA_EXPLORE: if (ctx_app >= 0) launch_entry(&apps[ctx_app]); else if (ctx_link >= 0 && links[ctx_link].cmd) spawn_shell(links[ctx_link].cmd); pending_hide = true; break;
		case CA_REMOVE: if (ctx_app >= 0) { hidden_add(apps[ctx_app].id); build_lists(); } break;
		case CA_MAPDRIVE: spawn_shell("nautilus -c smb:///"); pending_hide = true; break;
		case CA_PROPS: { const char *l = ctx_link >= 0 ? links[ctx_link].label : ""; if (!strcmp(l, "Computer")) spawn_shell("wayhorn-explorer --system"); else if (!strcmp(l, "@USER")) spawn_shell("wayhorn-explorer --props ~"); else { char c[120]; snprintf(c, sizeof c, "wayhorn-explorer --props ~/%s", l); spawn_shell(c); } pending_hide = true; break; }
		}
		break;
	case HK_APP: launch_entry(&apps[h.idx]); pending_hide = true; break;
	case HK_CMD: if (h.idx < rc_count) rc_run(rc_list[h.idx]); pending_hide = true; break;
	case HK_USERPIC: spawn_shell("wayhorn-explorer --userpicture"); pending_hide = true; break;
	case HK_FOLDER: folder_open[h.idx] = !folder_open[h.idx]; if (folder_open[h.idx]) folder_to_view(h.idx); break;
	case HK_SCROLL: if (h.idx == 0) scroll_all -= 3; else if (h.idx == 1) scroll_all += 3; else if (h.idx == 3) scroll_all -= all_vis; else if (h.idx == 4) scroll_all += all_vis; if (scroll_all < 0) scroll_all = 0; break;
	case HK_ALL: if (lh && !lh48) { lh_all = !lh_all; lh_fold = -1; break; }   /* Longhorn: a cascade, as in build 4074 */
		mode = mode == M_ALL ? M_MAIN : M_ALL; scroll_all = 0; sel = -1; sel_all = -1; query[0] = 0; break;
	case HK_LHFOLD: lh_fold = h.idx; break;
	case HK_LINK:
		if (link_mode(h.idx) == 1) { fly_set(fly_link == h.idx ? -1 : h.idx); break; }   /* a cascade opens (or closes) on a click too */
		if (links[h.idx].cmd) { spawn_shell(links[h.idx].cmd); pending_hide = true; }
		break;
	case HK_POWER: spawn_shell(pmenu[power_action_index()].cmd); pending_hide = true; break;   /* Shut Down or Sleep, like the button looks */
	case HK_LOCK: spawn_shell(pmenu[2].cmd); pending_hide = true; break;
	case HK_MORE: pmenu_open = !pmenu_open; break;
	case HK_SRCH:
		if (h.idx == 2) { query[0] = 0; mode = M_MAIN; sel = -1; break; }
		if (h.idx == 1) { /* the web: the words go in the URL, spaces as + and the rest percent-encoded */
			char url[600] = "xdg-open 'https://duckduckgo.com/?q=", *o = url + strlen(url);
			for (const char *c = query; *c && o < url + 560; c++) {
				if (isalnum((unsigned char)*c)) *o++ = *c;
				else if (*c == ' ') *o++ = '+';
				else o += sprintf(o, "%%%02X", (unsigned char)*c);
			}
			strcpy(o, "'");
			spawn_shell(url);
		} else spawn_shell("nautilus --new-window \"$HOME\" || xdg-open \"$HOME\"");   /* no indexed search here: opens your files */
		pending_hide = true;
		break;
	case HK_PMENU: { static const int map[6] = { 0, 1, 2, 3, 4, 6 }; spawn_shell(pmenu[map[h.idx]].cmd); pending_hide = true; break; }
	case HK_RECENT:
		if (h.idx >= 0 && h.idx < n_fly) { if (fly_items[h.idx].app >= 0) launch_entry(&apps[fly_items[h.idx].app]); else spawn_shell(fly_items[h.idx].cmd); pending_hide = true; }
		break;
	case HK_CLASSIC: classic_activate(h.idx); break;
	default: break;
	}
}

/* the right-click menu of a program or a place, at x, y */
static void ctx_for(struct hit h, double x, double y) {
	n_ctx_items = 0; ctx_open = false;
	if (h.kind == HK_APP) {
		ctx_open = true; ctx_app = h.idx; ctx_link = -1; ctx_recent = false; for (int i = 0; i < n_recents; i++) if (recents[i] == h.idx) ctx_recent = true;
		ctx_add("Open", true, true, false, CA_OPEN); if (ctx_recent) ctx_add("Remove from this list", false, true, true, CA_REMOVE);
	} else if (h.kind == HK_LINK && strcmp(links[h.idx].label, "Recent Items")) {
		ctx_open = true; ctx_app = -1; ctx_link = h.idx; const char *l = links[h.idx].label;
		bool folder = !strcmp(l, "@USER") || !strcmp(l, "Documents") || !strcmp(l, "Pictures") || !strcmp(l, "Music") || !strcmp(l, "Games");
		if (folder) {
			ctx_add("Open", true, true, false, CA_OPEN); ctx_add("Explore", false, true, false, CA_EXPLORE);
			ctx_add("Share...", false, false, true, CA_NONE); ctx_add("Restore previous versions", false, false, false, CA_NONE);
			ctx_add("Send To", false, false, true, CA_NONE); ctx_add("Copy", false, false, true, CA_NONE);
			ctx_add("Rename", false, false, true, CA_NONE); ctx_add("Properties", false, true, true, CA_PROPS);
		} else if (!strcmp(l, "Computer")) {
			ctx_add("Open", true, true, false, CA_OPEN); ctx_add("Explore", false, true, false, CA_EXPLORE); ctx_add("Manage", false, false, false, CA_NONE);
			ctx_add("Map Network Drive...", false, true, true, CA_MAPDRIVE); ctx_add("Disconnect Network Drive...", false, false, false, CA_NONE);
			ctx_add("Show on Desktop", false, false, true, CA_NONE); ctx_add("Rename", false, false, false, CA_NONE); ctx_add("Properties", false, true, true, CA_PROPS);
		} else if (!strcmp(l, "Network")) {
			ctx_add("Open", true, true, false, CA_OPEN); ctx_add("Explore", false, true, false, CA_EXPLORE);
			ctx_add("Map Network Drive...", false, true, true, CA_MAPDRIVE); ctx_add("Disconnect Network Drive...", false, false, false, CA_NONE); ctx_add("Properties", false, false, true, CA_NONE);
		} else if (!strcmp(l, "Control Panel")) { ctx_add("Open", true, true, false, CA_OPEN); ctx_add("Show on Desktop", false, false, true, CA_NONE); }
		else ctx_add("Open", true, true, false, CA_OPEN);
	}
	ctx_x = x; ctx_y = y;
}

static void on_query_changed(void) {
	mode = *query ? M_SEARCH : M_MAIN;
	sel = *query ? 0 : -1;
}

/* ---------- shm buffers: two, kept across opens (the surface is menu-sized) ---------- */

struct sbuf { struct wl_buffer *b; void *data; bool busy; };
static struct sbuf sbufs[2];
static bool bufs_ready; static int bufs_w, bufs_h; static void *bufs_map; static size_t bufs_len;
static bool debug_timing;

static double now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static void paint(void);

static void sbuf_release(void *data, struct wl_buffer *b) {
	(void)b;
	((struct sbuf *)data)->busy = false;
	if (dirty) paint();
}
static const struct wl_buffer_listener sbuf_listener = { .release = sbuf_release };

static bool alloc_bufs(void) {
	if (bufs_ready && bufs_w == surf_w && bufs_h == surf_h) return true;
	if (bufs_ready) {                                    /* the other style's size: new buffers */
		for (int i = 0; i < 2; i++) if (sbufs[i].b) wl_buffer_destroy(sbufs[i].b);
		munmap(bufs_map, bufs_len); bufs_ready = false;
	}
	size_t stride = surf_w * 4, one = stride * surf_h;
	int fd = memfd_create("wayhorn-startmenu", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, one * 2) < 0) return false;
	char *data = mmap(NULL, one * 2, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) { close(fd); return false; }
	struct wl_shm_pool *pool = wl_shm_create_pool(W.shm, fd, one * 2);
	for (int i = 0; i < 2; i++) {
		sbufs[i].b = wl_shm_pool_create_buffer(pool, i * one, surf_w, surf_h, stride, WL_SHM_FORMAT_ARGB8888);
		sbufs[i].busy = false;
		sbufs[i].data = data + i * one;
		wl_buffer_add_listener(sbufs[i].b, &sbuf_listener, &sbufs[i]);
	}
	wl_shm_pool_destroy(pool);
	close(fd);
	bufs_w = surf_w; bufs_h = surf_h; bufs_map = data; bufs_len = one * 2;
	return bufs_ready = true;
}

/* the hovered element from the hit list of the last draw; true if it changed */
static bool update_hover(void) {
	struct hit nh = { .kind = HK_NONE };
	if (W.surface && W.ptr_surface == W.surface)
		for (int i = n_hits - 1; i >= 0; i--)
			if (inside(hits[i].r, px, py)) { nh = hits[i]; break; }
	bool changed = nh.kind != hov.kind || nh.idx != hov.idx;
	hov = nh;
	if (kf.kind != HK_NONE) return false;                            /* the keyboard is at work: what is under a resting pointer opens nothing */
	if (classic) { if (changed) classic_hover(); return changed; }   /* the Classic menu: pointing selects, and opens submenus */
	if (lh) {                                     /* Longhorn's All Programs: pointing opens it and its folders; pointing elsewhere closes them */
		bool a0 = lh_all; int f0 = lh_fold;
		if (nh.kind == HK_ALL) { if (SO.hoveropen && !lh48) lh_all = true; }
		else if (nh.kind == HK_LHFOLD) lh_fold = nh.idx;
		else if (lh_all && lh_fold >= 0 && inside(lh_c2, px, py)) ;
		else if (lh_all && inside(lh_c1, px, py)) lh_fold = -1;
		else if (nh.kind != HK_NONE && !(nh.kind == HK_MENU && nh.idx == 0)) { lh_all = false; lh_fold = -1; }
		if (a0 != lh_all || f0 != lh_fold) changed = true;
	}
	/* the flyout opens over its row and stays while the pointer is on it or crossing the menu to reach it */
	int want = fly_link;                          /* "Open submenus when I pause on them": pointing opens; else a click does */
	if (nh.kind == HK_LINK && link_mode(nh.idx) == 1) { if (SO.hoveropen) want = nh.idx; }
	else if (nh.kind == HK_LINK) want = -1;
	else if (nh.kind == HK_RECENT) ;
	else if (nh.kind != HK_MENU && nh.kind != HK_NONE) want = -1;
	if (want != fly_link) { fly_set(want); changed = true; }
	return changed;
}

static void frame_done(void *d, struct wl_callback *cb, uint32_t t) {
	(void)d; (void)t;
	wl_callback_destroy(cb);
	W.frame_cb = NULL;
	if (dirty) paint();
}
static const struct wl_callback_listener frame_listener = { .done = frame_done };

/* Draw the menu if something changed, at most once per compositor frame. */
static void paint(void) {
	if (!W.open || !W.configured || W.frame_cb || !alloc_bufs()) return;
	struct sbuf *sb = !sbufs[0].busy ? &sbufs[0] : !sbufs[1].busy ? &sbufs[1] : NULL;
	if (!sb) return; /* both still held by the compositor: the release event repaints */
	dirty = false;
	double t0 = debug_timing ? now_ms() : 0;

	cairo_surface_t *cs = cairo_image_surface_create_for_data(sb->data, CAIRO_FORMAT_ARGB32,
		surf_w, surf_h, surf_w * 4);
	cairo_t *cr = cairo_create(cs);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	if (classic) { n_hits = 0; classic_draw(cr, surf_w, surf_h); } else if (lh) draw_menu_lh(cr, 0, 0); else draw_menu(cr, MX0, MY0);   /* each draw lists its own hits */
	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);
	if (update_hover()) dirty = true; /* the layout moved under the pointer: one more pass */

	wl_surface_attach(W.surface, sb->b, 0, 0);
	wl_surface_damage_buffer(W.surface, 0, 0, surf_w, surf_h);
	W.frame_cb = wl_surface_frame(W.surface);
	wl_callback_add_listener(W.frame_cb, &frame_listener, NULL);
	wl_surface_commit(W.surface);
	sb->busy = true;
	wl_display_flush(W.display);
	if (debug_timing) fprintf(stderr, "startmenu: paint %.2f ms\n", now_ms() - t0);
}

static void request_redraw(void) {
	dirty = true;
	paint();
}

/* ---------- input ---------- */

static struct xkb_context *xkb_ctx;
static struct xkb_keymap *xkb_map;
static struct xkb_state *xkb_st;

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
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) {
	(void)d; (void)k; (void)s; (void)sf; (void)keys;
}
static uint32_t rep_key; static double rep_at; static int rep_rate = 25, rep_delay = 400;      /* the key held down, and when it comes again (main) */
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) {
	(void)d; (void)k; (void)s; rep_key = 0;
	if (W.open && sf && sf == W.surface) pending_hide = true;          /* another window took the keyboard (Win+E, a program that opened): the menu closes, as in Vista */
}
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
	(void)d; (void)k; (void)s;
	if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp);
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; rep_rate = r; rep_delay = del; }

#include "startkeys.h"

static void key_press(uint32_t key) {
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	bool ctrl = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0, shift = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
	if (classic) { classic_key(sym); request_redraw(); return; }
	if (nav_key(sym, shift)) { request_redraw(); return; }
	char buf[8]; int n = 0; bool edit = true;
	if (sym == XKB_KEY_BackSpace && !ctrl) {
		size_t q = strlen(query);
		while (q && (query[q - 1] & 0xC0) == 0x80) q--; /* utf-8 continuation */
		if (q) query[q - 1] = 0;
	} else if (ctrl && (sym == XKB_KEY_BackSpace || sym == XKB_KEY_u || sym == XKB_KEY_U)) query[0] = 0;
	else {
		n = xkb_state_key_get_utf8(xkb_st, key + 8, buf, sizeof buf);
		if (n > 0 && (unsigned char)buf[0] >= 0x20 && buf[0] != 0x7f && strlen(query) + n < sizeof query - 1) strcat(query, buf);
		else edit = false;
	}
	if (edit) { kf_none(); sel_all = -1; fly_set(-1); lh_all = false; lh_fold = -1; on_query_changed(); }   /* back to the search box */
	request_redraw();
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) { if (key == rep_key) rep_key = 0; return; }
	if (!xkb_st || !W.open) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	bool once = sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_Escape || sym == XKB_KEY_Menu;      /* held, these would open and close things */
	if (rep_rate > 0 && !once && xkb_keymap_key_repeats(xkb_map, key + 8)) { rep_key = key; rep_at = now_ms() + rep_delay; }
	else if (!xkb_keymap_key_repeats(xkb_map, key + 8)) ; else rep_key = 0;
	key_press(key);
}
static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key,
	.modifiers = kb_mods, .repeat_info = kb_repeat,
};

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)s;
	W.ptr_surface = sf;
	if (sf == W.surface) {
		px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
		if (update_hover()) request_redraw();
	}
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {
	(void)d; (void)p; (void)s; (void)sf;
	W.ptr_surface = NULL;
	px = py = -1;
	if (update_hover()) request_redraw();
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	if (!W.surface || W.ptr_surface != W.surface) return;
	double nx = wl_fixed_to_double(x), ny = wl_fixed_to_double(y); bool had = kf.kind != HK_NONE;
	if (had && fabs(nx - px) + fabs(ny - py) >= 1) { kf_none(); dirty = true; }                    /* a real movement: the pointer takes over */
	px = nx; py = ny;
	if (sb_drag && all_nr > all_vis && sb_th > sb_thumb_h) { double f = (py - sb_off - sb_ty) / (sb_th - sb_thumb_h); if (f < 0) f = 0; if (f > 1) f = 1; scroll_all = (int)(f * (all_nr - all_vis) + 0.5); request_redraw(); return; }
	if (update_hover() || (had && kf.kind == HK_NONE)) request_redraw(); /* nothing to draw while the pointer stays on the same element */
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (!W.open) return;
	if (button == BTN_RIGHT && state == WL_POINTER_BUTTON_STATE_PRESSED && W.ptr_surface == W.surface && !classic && SO.ctx) {   /* Enable context menus */
		kf_none(); ctx_for(hov, px, py);
		request_redraw(); return;
	}
	if (button != BTN_LEFT) return;
	if (state == WL_POINTER_BUTTON_STATE_PRESSED && ctx_open && hov.kind != HK_CTX) { ctx_open = false; request_redraw(); return; }
	if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
		if (W.ptr_surface != W.surface) { pending_hide = true; return; }   /* on a catcher: outside the menu */
		kf_none(); press = hov;
		if (press.kind == HK_SCROLL && press.idx == 2) { sb_drag = true; sb_off = py - sb_thumb_y; }
		if (press.kind == HK_NONE) { pending_hide = true; return; }        /* the transparent margin */
		request_redraw();
	} else {
		struct hit pr = press; sb_drag = false;
		press = (struct hit){ .kind = HK_NONE };
		if (W.ptr_surface == W.surface && pr.kind != HK_NONE && pr.kind != HK_MENU &&
				hov.kind == pr.kind && hov.idx == pr.idx) activate(pr);
		if (pr.kind == HK_MENU && pmenu_open && hov.kind == HK_MENU && hov.idx == 0)
			pmenu_open = false;
		request_redraw();
	}
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && classic) { if (classic_wheel(wl_fixed_to_double(v) > 0 ? 1 : -1)) request_redraw(); return; }
	if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && flyout_open && hov.kind == HK_RECENT) { fly_scroll += wl_fixed_to_double(v) > 0 ? 3 : -3; if (fly_scroll < 0) fly_scroll = 0; request_redraw(); return; }
	if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL || mode != M_ALL) return;
	scroll_all += wl_fixed_to_double(v) > 0 ? 3 : -3;
	if (scroll_all < 0) scroll_all = 0;
	request_redraw();
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
	.axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source,
	.axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete,
};

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !W.pointer) {
		W.pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(W.pointer, &ptr_listener, NULL);
	}
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !W.keyboard) {
		W.keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(W.keyboard, &kb_listener, NULL);
	}
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

/* ---------- surfaces ---------- */

static void ls_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
	(void)d; (void)w;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	if (classic && h > 0) surf_h = (int)h;                /* the Classic menu: all the height above the taskbar */
	W.configured = true;
	request_redraw();
}
static void ls_closed(void *d, struct zwlr_layer_surface_v1 *ls) { (void)d; (void)ls; pending_hide = true; }
static const struct zwlr_layer_surface_v1_listener ls_listener = { ls_configure, ls_closed };

static void catcher_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
	struct catcher *c = d;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	if (!w || !h) return;
	if (!c->buf) {
		if (W.viewporter && W.spb) {
			/* one transparent pixel stretched over the output: costs nothing */
			c->vp = wp_viewporter_get_viewport(W.viewporter, c->s);
			c->buf = wp_single_pixel_buffer_manager_v1_create_u32_rgba_buffer(W.spb, 0, 0, 0, 0);
		} else {
			/* a zeroed full-size buffer (sparse memfd, never mapped) */
			int fd = memfd_create("wayhorn-startmenu-catcher", MFD_CLOEXEC);
			size_t size = (size_t)w * h * 4;
			if (fd < 0) return;
			if (ftruncate(fd, size) < 0) { close(fd); return; }
			struct wl_shm_pool *pool = wl_shm_create_pool(W.shm, fd, size);
			c->buf = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888);
			wl_shm_pool_destroy(pool);
			close(fd);
		}
		wl_surface_attach(c->s, c->buf, 0, 0);
	}
	if (c->vp) wp_viewport_set_destination(c->vp, w, h);
	wl_surface_damage_buffer(c->s, 0, 0, INT32_MAX, INT32_MAX);
	wl_surface_commit(c->s);
}
static const struct zwlr_layer_surface_v1_listener catcher_listener = { catcher_configure, ls_closed };

static void make_catcher(struct wl_output *out) {
	if (W.n_catchers >= MAX_CATCHERS) return;
	struct catcher *c = &W.catchers[W.n_catchers++];
	memset(c, 0, sizeof *c);
	c->s = wl_compositor_create_surface(W.compositor);
	/* no "wayhorn-" prefix: no blur, no fade */
	c->ls = zwlr_layer_shell_v1_get_layer_surface(W.layer_shell, c->s, out,
		ZWLR_LAYER_SHELL_V1_LAYER_TOP, "startmenu-catcher");
	zwlr_layer_surface_v1_set_size(c->ls, 0, 0);
	zwlr_layer_surface_v1_set_anchor(c->ls,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_exclusive_zone(c->ls, -1);
	zwlr_layer_surface_v1_set_keyboard_interactivity(c->ls, 0);
	zwlr_layer_surface_v1_add_listener(c->ls, &catcher_listener, c);
	wl_surface_commit(c->s);
}

/* ---------- show / hide ---------- */

static unsigned long apps_sig;
static char *pinned_id[2];
static bool pinned_asked;
static int warm_idx;

static void refresh_state(void) {
	unsigned long sig = apps_signature();
	if (sig != apps_sig) { apps_sig = sig; load_apps(); warm_idx = 0; }
	so_load();
	load_recent(); if (!SO.store_progs) n_recent_ids = 0;
	if (SO.store_files) load_recent_files(); else n_rfiles = 0;
	flyout_open = false; fly_link = -1;
	if (!pinned_asked) {
		pinned_asked = true;
		for (int i = 0; i < 2; i++) pinned_id[i] = finish_default_query(i);
	}
	for (int i = 0; i < 2; i++) { const char *own = i ? SO.email_app : SO.internet_app; pinned[i] = find_app(own[0] ? own : pinned_id[i]); }
	if (pinned[1] == pinned[0]) pinned[1] = -1;
	if (!SO.internet) pinned[0] = -1;                  /* Show on Start menu: Internet link / E-mail link */
	if (!SO.email) pinned[1] = -1;
	build_lists();
	for (int i = 0; i < 2; i++) if (pinned[i] >= 0) ui_icon_or_app(apps[pinned[i]].icon, 32);
	for (int i = 0; i < n_recents; i++) ui_icon_or_app(apps[recents[i]].icon, 24);
	{   /* another account picture was chosen since */
		static struct timespec seen; char fp[600]; struct stat st; const char *home = getenv("HOME"); snprintf(fp, sizeof fp, "%s/.face", home ? home : ".");
		if (stat(fp, &st)) memset(&st, 0, sizeof st);
		if (st.st_mtim.tv_sec != seen.tv_sec || st.st_mtim.tv_nsec != seen.tv_nsec) { seen = st.st_mtim; logon_user_picture_reload(); }
	}
	classic = classic_enabled();
	if (classic) classic_open();
	mode = M_MAIN;
	query[0] = 0;
	sel = sel_all = -1;
	scroll_all = 0;
	pmenu_open = ctx_open = false; rep_key = 0;
	hov = press = kf = (struct hit){ .kind = HK_NONE };
	px = py = -1;
}

/* while the menu is open, $XDG_RUNTIME_DIR/wayhorn-startmenu-open.<display> exists: the taskbar shows its Start button
 * pressed then, as build 4074 does */
static void open_flag(bool on) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY"); char p[600];
	snprintf(p, sizeof p, "%s/wayhorn-startmenu-open.%s", rt ? rt : "/tmp", disp ? disp : "0");
	if (on) { FILE *f = fopen(p, "w"); if (f) fclose(f); } else unlink(p);
}

static void show(void) {
	if (W.open) return;
	lh = false; lh_all = false; lh_fold = -1;
	open_flag(true);
	double t0 = debug_timing ? now_ms() : 0;
	refresh_state();
	sbufs[0].busy = sbufs[1].busy = false; /* the previous surface is gone, nothing holds them */

	for (int i = 0; i < ui_output_count(); i++) make_catcher(ui_output_get(i));
	struct wl_output *out = ui_output_pick(W.display, true);
	W.surface = wl_compositor_create_surface(W.compositor);
	W.layer_surface = zwlr_layer_shell_v1_get_layer_surface(W.layer_shell, W.surface, out,
		ZWLR_LAYER_SHELL_V1_LAYER_TOP, "wayhorn-startmenu");
	if (classic) {                                       /* the Classic menu and its cascades: as tall as the room above the taskbar */
		surf_w = CLASSIC_SURF_W;
		zwlr_layer_surface_v1_set_size(W.layer_surface, surf_w, 0);
		zwlr_layer_surface_v1_set_anchor(W.layer_surface, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
		zwlr_layer_surface_v1_set_exclusive_zone(W.layer_surface, 0);
		zwlr_layer_surface_v1_set_margin(W.layer_surface, 0, 0, 0, 0);   /* it sits right on the taskbar */
	} else if ((lh = lh_layout())) {                      /* the Longhorn menu: 380 x 545 (566 without a user pane), right on the taskbar (VM) */
		lh_metrics();
		surf_w = SURF_W + 320; surf_h = LH_H;                 /* room for All Programs and a folder's cascade beside it */
		zwlr_layer_surface_v1_set_size(W.layer_surface, surf_w, LH_H);
		zwlr_layer_surface_v1_set_anchor(W.layer_surface, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
		zwlr_layer_surface_v1_set_exclusive_zone(W.layer_surface, 0);
		zwlr_layer_surface_v1_set_margin(W.layer_surface, 0, 0, 0, 0);
	} else {
		surf_w = SURF_W; surf_h = SURF_H;
		zwlr_layer_surface_v1_set_size(W.layer_surface, SURF_W, SURF_H);
		zwlr_layer_surface_v1_set_anchor(W.layer_surface,
			ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
		zwlr_layer_surface_v1_set_exclusive_zone(W.layer_surface, 0); /* sits in the area the taskbar leaves */
		zwlr_layer_surface_v1_set_margin(W.layer_surface, 0, 0, 2, 0); /* Vista leaves 2 px above the taskbar */
	}
	zwlr_layer_surface_v1_set_keyboard_interactivity(W.layer_surface, 1);
	zwlr_layer_surface_v1_add_listener(W.layer_surface, &ls_listener, NULL);
	wl_surface_commit(W.surface);
	wl_display_flush(W.display);
	W.open = true;
	W.configured = false;
	dirty = true;
	if (debug_timing) fprintf(stderr, "startmenu: show %.2f ms\n", now_ms() - t0);
}

static void hide(void) {
	ctx_open = false;
	if (!W.open) return;
	open_flag(false);
	if (W.frame_cb) { wl_callback_destroy(W.frame_cb); W.frame_cb = NULL; }
	zwlr_layer_surface_v1_destroy(W.layer_surface);
	wl_surface_destroy(W.surface);
	W.layer_surface = NULL;
	W.surface = NULL;
	for (int i = 0; i < W.n_catchers; i++) {
		struct catcher *c = &W.catchers[i];
		if (c->vp) wp_viewport_destroy(c->vp);
		zwlr_layer_surface_v1_destroy(c->ls);
		wl_surface_destroy(c->s);
		if (c->buf) wl_buffer_destroy(c->buf);
	}
	W.n_catchers = 0;
	W.open = W.configured = false;
	W.ptr_surface = NULL;
	hov = press = kf = (struct hit){ .kind = HK_NONE };
	pmenu_open = false;
	flyout_open = false;
	dirty = false;
	wl_display_flush(W.display);
}

/* ---------- registry ---------- */

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name))
		W.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		W.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) {
		W.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5);
		wl_seat_add_listener(W.seat, &seat_listener, NULL);
	} else if (!strcmp(iface, wl_output_interface.name))
		ui_output_bind(r, name, ver);
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
		W.layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 1);
	else if (!strcmp(iface, wp_viewporter_interface.name))
		W.viewporter = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
	else if (!strcmp(iface, wp_single_pixel_buffer_manager_v1_interface.name))
		W.spb = wl_registry_bind(r, name, &wp_single_pixel_buffer_manager_v1_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; ui_output_unbind(n); }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

/* ---------- single instance: later runs toggle the resident one ---------- */

static char pid_path[512];
static void open_flag(bool on);
static void remove_pid(void) { if (*pid_path) unlink(pid_path); open_flag(false); }

/* true if a resident menu process exists (it is signalled when `toggle`) */
static bool find_resident(bool toggle) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	snprintf(pid_path, sizeof pid_path, "%s/wayhorn-startmenu.%s.pid", rt ? rt : "/tmp", disp ? disp : "0");
	FILE *f = fopen(pid_path, "r");
	if (f) {
		int pid = 0;
		if (fscanf(f, "%d", &pid) == 1 && pid > 1 && pid != getpid() && kill(pid, 0) == 0) {
			char comm[64] = "", p[64];
			snprintf(p, sizeof p, "/proc/%d/comm", pid);
			FILE *c = fopen(p, "r");
			if (c) { if (fgets(comm, sizeof comm, c)) comm[strcspn(comm, "\n")] = 0; fclose(c); }
			if (!strncmp(comm, "wayhorn-startmenu", 15)) {      /* the kernel keeps 15 characters of a name */
				fclose(f);
				if (toggle) kill(pid, SIGUSR1);
				return true;
			}
		}
		fclose(f);
	}
	f = fopen(pid_path, "w");
	if (f) { fprintf(f, "%d\n", getpid()); fclose(f); }
	atexit(remove_pid);
	return false;
}

/* Lock / Switch User run wayhorn-lock (next to this binary), not loginctl */
static char lock_cmd[600];

int main(int argc, char **argv) {
	bool daemon_only = argc > 1 && !strcmp(argv[1], "--daemon");
	debug_timing = getenv("WAYHORN_SM_DEBUG") != NULL;
	{
		char self[512];
		ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
		if (n > 0) {
			self[n] = 0;
			char *slash = strrchr(self, '/');
			if (slash) *slash = 0;
			snprintf(lock_cmd, sizeof lock_cmd, "%s/wayhorn-lock", self);
			pmenu[0].cmd = lock_cmd; /* Switch User */
			pmenu[2].cmd = lock_cmd; /* Lock */
		}
	}
	if (find_resident(!daemon_only)) return 0; /* it is running: we just toggled it (or nothing to do) */

	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGUSR1);
	sigaddset(&mask, SIGTERM);
	sigaddset(&mask, SIGINT);
	sigprocmask(SIG_BLOCK, &mask, NULL);
	int sfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);

	struct passwd *pw = getpwuid(getuid());
	snprintf(username, sizeof username, "%s", pw ? pw->pw_name : "user");
	if (username[0]) username[0] = toupper((unsigned char)username[0]);

	ui_init(); ui_dark_text(true);
	find_data_dirs();
	apps_sig = apps_signature();
	load_apps();
	start_default_queries();
	hidden_load();
	have_svg = svg_open(&svg_dialog, "start/dialog.svg") && svg_open(&svg_panel, "start/panel.svg") &&
		svg_open(&svg_lineedit, "start/lineedit.svg") && svg_open(&svg_menuitem, "start/menuitem.svg") &&
		svg_open(&svg_sidebar, "start/sidebaritem.svg") && svg_open(&svg_buttons, "start/buttons.svg");
	if (!have_svg) fprintf(stderr, "start menu: textures missing under %s/start, using plain drawing\n", ui_assets_dir());

	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	px = py = -1;

	W.display = wl_display_connect(NULL);
	if (!W.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(W.display);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(W.display);
	if (!W.compositor || !W.shm || !W.layer_shell) { fprintf(stderr, "missing globals\n"); return 1; }
	ui_output_pick(W.display, true); /* collect the output names now, not on the first click */

	if (!daemon_only) show();

	while (!W.quit) {
		if (!wl_loop_prepare(W.display)) break;
		if (wl_display_flush(W.display) < 0 && errno != EAGAIN) { wl_display_cancel_read(W.display); break; }
		struct pollfd pfd[2] = { { wl_display_get_fd(W.display), POLLIN, 0 }, { sfd, POLLIN, 0 } };
		bool warming = warm_idx < n_apps;
		if (!W.open) rep_key = 0;
		int wait = warming ? 0 : -1; if (rep_key && !warming) { double left = ceil(rep_at - now_ms()); wait = left > 0 ? (int)left : 0; }
		int r = poll(pfd, 2, wait);
		if (r > 0 && (pfd[0].revents & POLLIN)) {
			if (wl_display_read_events(W.display) < 0) break;
		} else wl_display_cancel_read(W.display);
		if (wl_display_dispatch_pending(W.display) < 0) break;

		if (r > 0 && (pfd[1].revents & POLLIN)) {
			struct signalfd_siginfo si;
			while (read(sfd, &si, sizeof si) == sizeof si) {
				if (si.ssi_signo == SIGUSR1) { if (W.open) pending_hide = true; else show(); }
				else W.quit = true;
			}
		}
		if (rep_key && W.open && !pending_hide && now_ms() >= rep_at) { rep_at = now_ms() + 1000.0 / rep_rate; key_press(rep_key); }
		if (pending_hide) { pending_hide = false; hide(); }

		/* idle: look up the icons of every installed app in small slices, so scrolling All Programs
		 * never has to search the icon theme */
		if (r == 0 && warming) {
			double end = now_ms() + 6;
			while (warm_idx < n_apps && now_ms() < end) { ui_icon_or_app(apps[warm_idx].icon, 16); warm_idx++; }
		}
	}
	return 0;
}
