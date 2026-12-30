/* wayhorn-wmp: the Wayhorn Media Player, a Windows Media Player 11 clone (see docs/wmp11-design.md).
 *
 * Phase 1: the WMP11 window (glossy navigation bar, breadcrumb, navigation pane, grouped details pane, transport bar),
 * the local library (~/Music scanned with TagLib in a thread), search, and GStreamer playback with a queue.
 * Artwork comes from local-assets/wayhorn/wmp (tools/extract-wmp-assets.sh). Tabs other than Library are placeholders.
 *
 *   keys: type to search, Esc clears, Space play/pause (when the search box is not focused), Left/Right previous/next track,
 *         Up/Down move the selection, Enter plays the selection, Ctrl+Left/Right seek 10 s. */
#define _GNU_SOURCE
#include <cairo.h>
#include <dirent.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <json-glib/json-glib.h>
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/video/video.h>
#include <gst/pbutils/pbutils.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sqlite3.h>
#include <taglib/tag_c.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "tbprogress.h"
#include "wmpdisc.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

/* ---------- layout (client coordinates) ---------- */
#define NAV_H 36
#define CRUMB_Y 36
#define CRUMB_H 28
#define HEAD_Y 64
#define HEAD_H 25
#define LIST_Y 89
static int tree_w = 154;                      /* the navigation pane's width: drag the divider to change it */
#define TREE_W tree_w
static bool split_drag;
#define TR_H 64
#define SB_W 17
#define ROW_H 20
#define ART 96

/* ---------- state ---------- */
struct track {
	char *path, *title, *artist, *album, *genre;
	int year, no, len, rating;
	time_t added, mtime;
	bool video;
};
static struct track *trk; static int n_trk, cap_trk;
#ifdef PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP
static pthread_mutex_t lib_mx = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;   /* recursive: painting holds it and may rebuild the view */
static void lib_mx_init(void) {}
#else                                          /* musl has no static recursive initializer: made recursive at the start of main */
static pthread_mutex_t lib_mx;
static void lib_mx_init(void) { pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE); pthread_mutex_init(&lib_mx, &a); pthread_mutexattr_destroy(&a); }
#endif
static int scan_fd = -1;                       /* eventfd: the scanner thread says "new tracks" */
static volatile bool scanning;

enum { V_RECENT, V_ARTIST, V_ALBUM, V_SONGS, V_GENRE, V_YEAR, V_RATING, V_VIDEO, N_VIEWS, V_PLAYLIST = 100 };
static const char *view_names[N_VIEWS] = { "Recently Added", "Artist", "Album", "Songs", "Genre", "Year", "Rating", "Videos" };
static int view = V_SONGS;
static const char *tab_names[6] = { "Now Playing", "Library", "Rip", "Burn", "Sync", "YouTube Music" };
static int tab = 1;
static char search[128]; static bool search_focus;

/* the list model: groups (a header), inside them album blocks, inside those track rows */
struct blk { int first, n; double y, h; };     /* tracks idx[first..first+n) form one album block */
struct grp { char *name; int blk0, nblk; double y; };
static int *idx, n_idx;                         /* track indexes in display order */
static struct blk *blks; static int n_blks;
static struct grp *grps; static int n_grps;
static double total_h;
/* playlists: ~/.local/share/wayhorn/wmp/playlists/*.m3u, tracks are matched to the library by path */
struct plist { char name[96]; char path[900]; int *tr; int n, cap; };
static struct plist pls[64]; static int n_pls, cur_pl = -1;
static void mkdir_p(const char *path);
static void pl_dir(char *out, size_t n) { const char *h = getenv("HOME"), *xd = getenv("XDG_DATA_HOME"); if (xd && *xd) snprintf(out, n, "%s/wayhorn/wmp/playlists", xd); else snprintf(out, n, "%s/.local/share/wayhorn/wmp/playlists", h ? h : "."); }
static GHashTable *path_idx;
static void pl_resolve(struct plist *p) {
	p->n = 0; FILE *f = fopen(p->path, "r"); if (!f) return; char l[4096];
	while (fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; if (!l[0] || l[0] == '#') continue;
		gpointer v = path_idx ? g_hash_table_lookup(path_idx, l) : NULL; if (!v) continue;
		if (p->n == p->cap) { p->cap = p->cap ? p->cap * 2 : 64; p->tr = realloc(p->tr, sizeof(int) * p->cap); } p->tr[p->n++] = GPOINTER_TO_INT(v) - 1; }
	fclose(f);
}
static int pl_cmp(const void *a, const void *b) { return strcasecmp(((const struct plist *)a)->name, ((const struct plist *)b)->name); }
static void pl_scan(void) {
	char d[1000]; pl_dir(d, sizeof d); for (int i = 0; i < n_pls; i++) free(pls[i].tr); n_pls = 0; memset(pls, 0, sizeof pls);
	DIR *dd = opendir(d); if (!dd) return; struct dirent *e;
	while ((e = readdir(dd)) && n_pls < 64) { size_t l = strlen(e->d_name); if (l < 5 || strcmp(e->d_name + l - 4, ".m3u")) continue;
		struct plist *p = &pls[n_pls++]; snprintf(p->path, sizeof p->path, "%s/%s", d, e->d_name); snprintf(p->name, sizeof p->name, "%.*s", (int)(l - 4), e->d_name); }
	closedir(dd); qsort(pls, n_pls, sizeof pls[0], pl_cmp);
	for (int i = 0; i < n_pls; i++) pl_resolve(&pls[i]);
}
static void pl_write(struct plist *p) { FILE *f = fopen(p->path, "w"); if (!f) return; fprintf(f, "#EXTM3U\n"); for (int i = 0; i < p->n; i++) fprintf(f, "%s\n", trk[p->tr[i]].path); fclose(f); }
static int pl_create(const char *name) {
	char d[1000]; pl_dir(d, sizeof d); mkdir_p(d); char nm[100]; snprintf(nm, sizeof nm, "%s", name);
	for (int k = 2;; k++) { char p[1100]; snprintf(p, sizeof p, "%s/%s.m3u", d, nm); if (access(p, F_OK) != 0) break; snprintf(nm, sizeof nm, "%s %d", name, k); }
	char p[1100]; snprintf(p, sizeof p, "%s/%s.m3u", d, nm); FILE *f = fopen(p, "w"); if (!f) return -1; fprintf(f, "#EXTM3U\n"); fclose(f);
	pl_scan(); for (int i = 0; i < n_pls; i++) if (!strcmp(pls[i].name, nm)) return i; return -1;
}
static void pl_add(int pi, int ti) { if (pi < 0 || pi >= n_pls || ti < 0 || ti >= n_trk) return; struct plist *p = &pls[pi]; if (p->n == p->cap) { p->cap = p->cap ? p->cap * 2 : 64; p->tr = realloc(p->tr, sizeof(int) * p->cap); } p->tr[p->n++] = ti; pl_write(p); }
static char drill[160];                        /* Artist/Album views: the tile that was opened */
struct tile { char *name, *sub; int count, secs, first; };
static struct tile *tiles; static int n_tiles;
#define TILE_W 259
#define TILE_H 117
#define BP_W 178                                   /* the Burn / Sync list pane */
static int libw(void);
static int tile_cols(void) { int w = libw() - TREE_W - SB_W - 12; return w >= TILE_W ? w / TILE_W : 1; }
static bool view_details;                       /* View options > Details: Artist/Album as the list, not the tile grid */
static bool tile_mode(void) { return (view == V_ARTIST || view == V_ALBUM) && !drill[0] && !view_details; }
static double scroll_y; static int sel = -1;    /* index into idx */

struct G {
	struct wl_display *display; struct wl_compositor *compositor; struct wl_shm *shm; struct xdg_wm_base *wm;
	struct wl_seat *seat; struct wl_pointer *pointer; struct wl_keyboard *keyboard;
	struct wl_surface *surface; struct xdg_surface *xsurf; struct xdg_toplevel *top;
	int w, h; bool configured, running;
} G = { .w = 896, .h = 640 };
static bool seeking, voldrag;
static bool skin_on; static int save_w, save_h;      /* Skin Mode: just the transport in a small window */
static int hover_row = -1, hover_yt = -1, hover_np = -1, np_sel = -1, sel_blk = -1;   /* hover / selection: the Now Playing list, the album block picked in the library */                       /* the library row under the pointer */
static int drag_kind, drag_id; static bool drag_on; static double drag_x0, drag_y0; static char drag_label[120];   /* dragging a song or a tile onto the Burn / Sync list */
static double play_rate = 1.0; static char last_path[1024]; static bool work_offline, about_open;
static uint64_t fs_ui_until;                    /* the full-screen control bar shows for a few seconds after the pointer moves */
static int libw(void) { return (tab == 3 || tab == 4) ? G.w - BP_W : G.w; }                 /* the library is narrower beside the Burn / Sync pane */
static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static double px, py; static bool ptr_in;
static uint64_t hover_since;                  /* when the pointer came to rest on the current hover id (transport tooltips) */
static int n_mo;                              /* open menu levels (defined with the menus below) */
static int fwd_tab = -1; static char fwd_drill[128];   /* where the forward orb goes after a Back */
static int btn_dn = -1;                        /* the transport button (200..206) the left button is held on */
static bool orb_down;                         /* the left button is held on the play orb */
static int hover = -1;                          /* nav / transport hover id */

static void mkdir_p(const char *path) {
	char t[1100]; snprintf(t, sizeof t, "%s", path);
	for (char *c = t + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(t, 0755); *c = '/'; }
	mkdir(t, 0755);
}

/* ---------- YouTube Music (yt-dlp subprocesses) ---------- */
static GstElement *pipe_;
#define YT_BASE 1000000
struct yt { char id[16]; char *title, *artist, *album; int len; bool asked; cairo_surface_t *thumb; char tstate; };
static struct yt *yt; static int n_yt;
static int yt_sel = -1; static double yt_scroll; static char yq[128]; static char yt_status[200] = "Type what you want to hear and press Enter.";
static int playing_yt = -1; static bool yt_busy;
enum { P_SEARCH, P_DETAIL, P_RESOLVE, P_DOWNLOAD, P_DRIVE, P_CONV, P_BURN, P_TOC, P_RIP, P_ENC, P_SYNC, P_MB, P_DIALOG, P_ART, P_THUMB };
static bool spawn_merge_err;                    /* burn and rip tools report progress on stderr */
struct proc { bool used; pid_t pid; int fd, kind, arg; char buf[8192]; int n; };
static struct proc procs[8];
static bool dirty;
static void rescan_dir(const char *dir);
static void yt_clear(void) { for (int i = 0; i < n_yt; i++) { if (yt[i].thumb) cairo_surface_destroy(yt[i].thumb); free(yt[i].title); free(yt[i].artist); free(yt[i].album); } free(yt); yt = NULL; n_yt = 0; yt_sel = -1; yt_scroll = 0; }
/* the browser whose YouTube login yt-dlp borrows: WAYHORN_WMP_COOKIES, or "cookies=firefox" in ~/.config/wayhorn/wmp ("none" turns it off).
 * Without either, the first browser that really has a cookie store on this machine (a laptop without Firefox must not make every song fail with
 * "could not find firefox cookies database"); none found: no cookies, songs still play, only the personal library and likes are missing. */
static bool file_exists(const char *p) { return access(p, R_OK) == 0; }
static bool glob_has(const char *dir, const char *sub) {            /* is there <dir>/<anything>/<sub> ? */
	DIR *d = opendir(dir); if (!d) return false; struct dirent *e; bool found = false; char p[1200];
	while (!found && (e = readdir(d))) { if (e->d_name[0] == '.') continue; snprintf(p, sizeof p, "%s/%s/%s", dir, e->d_name, sub); found = file_exists(p); }
	closedir(d); return found;
}
static const char *detect_cookie_browser(void) {
	const char *h = getenv("HOME"); if (!h) return NULL; char p[1000];
	static const char *ff[] = { "%s/.mozilla/firefox", "%s/.config/mozilla/firefox", "%s/.var/app/org.mozilla.firefox/.mozilla/firefox", "%s/snap/firefox/common/.mozilla/firefox" };
	for (size_t i = 0; i < sizeof ff / sizeof *ff; i++) { snprintf(p, sizeof p, ff[i], h); if (glob_has(p, "cookies.sqlite")) return "firefox"; }
	static const struct { const char *name, *dir; } cr[] = { { "chromium", "%s/.config/chromium" }, { "chrome", "%s/.config/google-chrome" }, { "brave", "%s/.config/BraveSoftware/Brave-Browser" },
		{ "vivaldi", "%s/.config/vivaldi" }, { "edge", "%s/.config/microsoft-edge" }, { "opera", "%s/.config/opera" } };
	for (size_t i = 0; i < sizeof cr / sizeof *cr; i++) {
		char d[900]; snprintf(d, sizeof d, cr[i].dir, h);
		snprintf(p, sizeof p, "%s/Default/Cookies", d); if (file_exists(p)) return cr[i].name;
		snprintf(p, sizeof p, "%s/Default/Network/Cookies", d); if (file_exists(p)) return cr[i].name;
	}
	return NULL;
}
static const char *cookie_browser(void) {
	static char b[40]; static bool done;
	if (done) return b[0] ? b : NULL;
	done = true; b[0] = 0;
	const char *e = getenv("WAYHORN_WMP_COOKIES"); bool set = false;
	if (e) { snprintf(b, sizeof b, "%s", e); set = true; }
	else { const char *h = getenv("HOME"), *xc = getenv("XDG_CONFIG_HOME"); char f[900]; if (xc && *xc) snprintf(f, sizeof f, "%s/wayhorn/wmp", xc); else snprintf(f, sizeof f, "%s/.config/wayhorn/wmp", h ? h : ".");
		FILE *fp = fopen(f, "r"); char l[100]; while (fp && fgets(l, sizeof l, fp)) if (!strncmp(l, "cookies=", 8)) { l[strcspn(l, "\r\n")] = 0; snprintf(b, sizeof b, "%s", l + 8); set = true; } if (fp) fclose(fp); }
	if (!set) { const char *d = detect_cookie_browser(); if (d) snprintf(b, sizeof b, "%s", d); }
	if (!strcmp(b, "none") || !strcmp(b, "off")) b[0] = 0;
	return b[0] ? b : NULL;
}
/* the navigation pane's width is kept in ~/.config/wayhorn/wmp as "navwidth=N" (the other lines stay) */
static void wmp_cfg_path(char *f, size_t n) { const char *h = getenv("HOME"), *xc = getenv("XDG_CONFIG_HOME"); if (xc && *xc) snprintf(f, n, "%s/wayhorn/wmp", xc); else snprintf(f, n, "%s/.config/wayhorn/wmp", h ? h : "."); }
static void navwidth_load(void) { char f[900], l[100]; wmp_cfg_path(f, sizeof f); FILE *fp = fopen(f, "r"); while (fp && fgets(l, sizeof l, fp)) if (!strncmp(l, "navwidth=", 9)) { int v = atoi(l + 9); if (v >= 110 && v <= 700) tree_w = v; } if (fp) fclose(fp); }
static void navwidth_save(void) {
	char f[900], l[200], keep[4000] = ""; wmp_cfg_path(f, sizeof f);
	FILE *fp = fopen(f, "r"); while (fp && fgets(l, sizeof l, fp)) if (strncmp(l, "navwidth=", 9) && strlen(keep) + strlen(l) < sizeof keep - 1) strcat(keep, l); if (fp) fclose(fp);
	char d[900]; snprintf(d, sizeof d, "%s", f); char *sl = strrchr(d, '/'); if (sl) { *sl = 0; mkdir(d, 0755); }
	fp = fopen(f, "w"); if (!fp) return; fputs(keep, fp); fprintf(fp, "navwidth=%d\n", tree_w); fclose(fp);
}
static struct proc *spawn_raw(int kind, int arg, char *const argv[]);
/* What to leave out when yt-dlp cannot get a song: 1 = the user's own yt-dlp configuration (a line such as --no-js-runtimes there makes every
 * song fail with the browser's login), 2 = the browser's login too. What worked is kept for the songs after it. */
static int yt_level;
static void yt_add_to_library(int i);
static void play_idx(int ti);
static struct proc *spawn(int kind, int arg, char *const argv[]) {
	if (kind <= P_DOWNLOAD && !strcmp(argv[0], "yt-dlp") && (yt_level || cookie_browser())) {       /* the user's own account: library, likes, no age/region walls */
		char *v[64]; int n = 0; v[n++] = argv[0]; if (yt_level) v[n++] = "--ignore-config";
		if (cookie_browser() && (yt_level < 2 || kind == P_SEARCH)) { v[n++] = "--cookies-from-browser"; v[n++] = (char *)cookie_browser(); }
		for (int i = 1; argv[i] && n < 62; i++) v[n++] = argv[i];
		v[n] = NULL; return spawn_raw(kind, arg, v);
	}
	return spawn_raw(kind, arg, argv);
}
static struct proc *spawn_raw(int kind, int arg, char *const argv[]) {
	struct proc *pr = NULL;
	for (int i = 0; i < 8; i++) if (!procs[i].used) { pr = &procs[i]; break; }
	if (!pr) return NULL;
	int fd[2]; if (pipe(fd) < 0) return NULL;
	pid_t pid = fork();
	if (pid < 0) { close(fd[0]); close(fd[1]); return NULL; }
	if (pid == 0) {
		setenv("PYTHONUNBUFFERED", "1", 1);
		dup2(fd[1], 1); if (spawn_merge_err) dup2(fd[1], 2); else { int nul = open("/dev/null", O_WRONLY); dup2(nul, 2); } close(fd[0]); close(fd[1]);
		execvp(argv[0], argv); _exit(127);
	}
	close(fd[1]); fcntl(fd[0], F_SETFL, O_NONBLOCK); fcntl(fd[0], F_SETFD, FD_CLOEXEC);
	*pr = (struct proc){ .used = true, .pid = pid, .fd = fd[0], .kind = kind, .arg = arg };
	return pr;
}
static void kill_kind(int kind) { for (int i = 0; i < 8; i++) if (procs[i].used && procs[i].kind == kind) { kill(procs[i].pid, SIGTERM); } }
static void yt_url(char *out, size_t n, const char *id) { snprintf(out, n, "https://music.youtube.com/watch?v=%s", id); }
static void yt_search(const char *q) {
	kill_kind(P_SEARCH); kill_kind(P_DETAIL);
	yt_clear(); yt_busy = true; snprintf(yt_status, sizeof yt_status, "Searching YouTube Music for \"%s\"...", q);
	char *esc = g_uri_escape_string(q, NULL, FALSE), url[600]; snprintf(url, sizeof url, "https://music.youtube.com/search?q=%s", esc); g_free(esc);
	char *argv[] = { "yt-dlp", "--flat-playlist", "--playlist-end", "30", "--print", "%(id)s\t%(title)s", url, NULL };
	if (!spawn(P_SEARCH, 0, argv)) { yt_busy = false; snprintf(yt_status, sizeof yt_status, "Could not run yt-dlp."); }
}
static void yt_load_url(const char *url, const char *label) {
	kill_kind(P_SEARCH); kill_kind(P_DETAIL);
	yt_clear(); yt_busy = true; snprintf(yt_status, sizeof yt_status, "Loading %s...", label);
	char *argv[] = { "yt-dlp", "--flat-playlist", "--playlist-end", "200", "--print", "%(id)s\t%(title)s", (char *)url, NULL };
	if (!spawn(P_SEARCH, 0, argv)) { yt_busy = false; snprintf(yt_status, sizeof yt_status, "Could not run yt-dlp."); }
}
static void yt_details(int from) {
	char *argv[40]; int a = 0; char urls[32][80];
	argv[a++] = "yt-dlp"; argv[a++] = "--skip-download"; argv[a++] = "--ignore-errors"; argv[a++] = "--no-warnings"; argv[a++] = "--print";
	argv[a++] = "%(id)s\t%(artist,creator,uploader)s\t%(album)s\t%(duration)s"; argv[a++] = "--";
	int k = 0;
	for (int i = from; i < n_yt && k < 12; i++) if (!yt[i].asked) { yt[i].asked = true; yt_url(urls[k], sizeof urls[k], yt[i].id); argv[a++] = urls[k++]; }
	argv[a] = NULL;
	if (a > 7) spawn(P_DETAIL, 0, argv);
}
static bool item_info(int ti, const char **title, const char **artist, int *len);
static void open_paths(char **paths, int n);
static void apply_vis(void);
static void yt_load_url(const char *url, const char *label);
static void art_done(int idx);
static void thumb_done(int idx);
static void disc_line(struct proc *pr, char *line);
static void disc_done(struct proc *pr, int status);
static void yt_line(struct proc *pr, char *line) {
	if (pr->kind == P_SEARCH) {
		char *tab = strchr(line, '\t'); if (!tab) return; *tab = 0; char *title = tab + 1;
		if (strlen(line) != 11 || !strcmp(title, "NA")) return;                 /* artist/channel results are not tracks */
		for (int i = 0; i < n_yt; i++) if (!strcmp(yt[i].id, line)) return;
		yt = realloc(yt, sizeof *yt * (n_yt + 1)); struct yt *y = &yt[n_yt++]; memset(y, 0, sizeof *y);
		snprintf(y->id, sizeof y->id, "%s", line); y->title = strdup(title); y->artist = strdup(""); y->album = strdup("");
		snprintf(yt_status, sizeof yt_status, "%d results", n_yt);
	} else if (pr->kind == P_DETAIL) {
		char *f[4] = { line, NULL, NULL, NULL }; int k = 0;
		for (char *c = line; *c && k < 3; c++) if (*c == '\t') { *c = 0; f[++k] = c + 1; }
		if (k < 3) return;
		for (int i = 0; i < n_yt; i++) if (!strcmp(yt[i].id, f[0])) {
			free(yt[i].artist); free(yt[i].album);
			yt[i].artist = strdup(strcmp(f[1], "NA") ? f[1] : ""); yt[i].album = strdup(strcmp(f[2], "NA") ? f[2] : ""); yt[i].len = atoi(f[3]);
		}
	} else if (pr->kind == P_RESOLVE) {
		if (pr->arg != playing_yt || !pipe_) return;
		if (!strncmp(line, "http", 4)) { gst_element_set_state(pipe_, GST_STATE_NULL); apply_vis(); g_object_set(pipe_, "uri", line, NULL); gst_element_set_state(pipe_, GST_STATE_PLAYING); snprintf(yt_status, sizeof yt_status, "%d results", n_yt); }
		else if (line[0] == '/') {
			char *uri = g_filename_to_uri(line, NULL, NULL);
			if (uri) { apply_vis(); gst_element_set_state(pipe_, GST_STATE_NULL); g_object_set(pipe_, "uri", uri, NULL); gst_element_set_state(pipe_, GST_STATE_PLAYING); g_free(uri); snprintf(yt_status, sizeof yt_status, "%d results", n_yt); }
		} else if (strstr(line, "[download]")) {
			char *pc = strchr(line, '%'); if (pc) { char *q = pc; while (q > line && (q[-1] == '.' || (q[-1] >= '0' && q[-1] <= '9'))) q--; snprintf(yt_status, sizeof yt_status, "Buffering %s... %.*s%%", yt[pr->arg].title, (int)(pc - q), q); }
		}
	} else if (pr->kind >= P_DRIVE) {
		disc_line(pr, line);
	} else if (pr->kind == P_DOWNLOAD) {
		char *pc = strstr(line, "%"); if (strstr(line, "[download]") && pc) { char *s = pc; while (s > line && (s[-1] == '.' || (s[-1] >= '0' && s[-1] <= '9'))) s--; snprintf(yt_status, sizeof yt_status, "Adding to library... %.*s%%", (int)(pc - s), s); }
	}
}
static void proc_read(struct proc *pr) {
	for (;;) {
		ssize_t n = read(pr->fd, pr->buf + pr->n, sizeof pr->buf - 1 - pr->n);
		if (n > 0) pr->n += (int)n;
		else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
			if (pr->n) { pr->buf[pr->n] = 0; yt_line(pr, pr->buf); pr->n = 0; }
			close(pr->fd); int st; waitpid(pr->pid, &st, 0); pr->used = false;
			if (pr->kind == P_SEARCH) { yt_busy = false; if (n_yt) { snprintf(yt_status, sizeof yt_status, "%d results", n_yt); yt_details(0); } else snprintf(yt_status, sizeof yt_status, "No results (is yt-dlp installed and online?)."); }
			else if (pr->kind == P_DOWNLOAD && yt_level < 2 && WIFEXITED(st) && WEXITSTATUS(st) != 0 && WEXITSTATUS(st) != 127) { yt_level++; yt_add_to_library(pr->arg); }
			else if (pr->kind == P_DOWNLOAD) { snprintf(yt_status, sizeof yt_status, WIFEXITED(st) && WEXITSTATUS(st) == 0 ? "Added to your library." : "Could not add that track."); const char *h = getenv("HOME"); char d[1024]; snprintf(d, sizeof d, "%s/Music/YouTube Music", h ? h : "."); rescan_dir(d); }
			else if (pr->kind == P_RESOLVE && pr->arg == playing_yt && (!WIFEXITED(st) || WEXITSTATUS(st) != 0)) {
				if (yt_level < 2 && WIFEXITED(st) && WEXITSTATUS(st) != 127) { yt_level++; fprintf(stderr, "wayhorn-wmp: yt-dlp could not get the song, trying without %s\n", yt_level == 1 ? "your yt-dlp configuration" : "the browser's login"); play_idx(YT_BASE + pr->arg); }
				else { yt_level = 0; snprintf(yt_status, sizeof yt_status, "Could not stream that track."); }
			}
			if (pr->kind >= P_DRIVE) disc_done(pr, st);
			dirty = true; return;
		}
		if (n <= 0) break;
		char *nl;
		while ((nl = memchr(pr->buf, '\n', pr->n))) { *nl = 0; yt_line(pr, pr->buf); int rest = pr->n - (int)(nl + 1 - pr->buf); memmove(pr->buf, nl + 1, rest); pr->n = rest; }
		dirty = true;
		if (pr->n >= (int)sizeof pr->buf - 1) pr->n = 0;
	}
}
static void yt_add_to_library(int i) {
	if (i < 0 || i >= n_yt) return;
	const char *h = getenv("HOME"); char out[1200], url[100]; snprintf(out, sizeof out, "%s/Music/YouTube Music/%%(artist,uploader)s/%%(title)s.%%(ext)s", h ? h : ".");
	yt_url(url, sizeof url, yt[i].id);
	char *argv[] = { "yt-dlp", "-x", "--audio-format", "opus", "--embed-metadata", "--no-playlist", "--newline", "-o", out, url, NULL };
	snprintf(yt_status, sizeof yt_status, "Adding \"%s\" to your library...", yt[i].title);
	spawn(P_DOWNLOAD, i, argv);
}


/* ---------- discs: drive detection, Burn and Rip ---------- */
struct drive { char dev[64], name[96], mtype[24], mstate[16], label[96], sig[200]; bool present, media; int audio_tracks; int kind; };   /* kind: 0 nothing playable (blank, unknown), 1 audio CD, 2 DVD-Video, 3 Blu-ray, 4 data */
static struct drive drv;
static char disc_status[240] = "";
static double disc_pct = -1;                    /* progress bar, -1 = none */
static bool burn_eject = true, burn_level = true;      /* Burn menu: eject after burning, volume leveling on audio CDs */
static bool burn_audio = true;                  /* Audio CD, or a data CD / DVD */
static int burn_list[512], burn_n, burn_sel = -1; static double burn_scroll, src_scroll;
static long long burn_size[512];
static int burn_stage = -1; static char burn_tmp[200];
static int rip_n, rip_len[100], rip_sect[100], rip_off[100]; static bool rip_on[100]; static int rip_sel = -1;
static char rip_title[100][160], rip_album[160], rip_artist[160], rip_year[8]; static char mb_file[200];
static int rip_fmt;                               /* 0 FLAC, 1 Opus */
static int rip_cur = -1; static char rip_dir[600];
static uint64_t drive_next;
static bool disc_play;                           /* a DVD or Blu-ray is playing through libmpv (wmpdisc.c) */
static char disc_name[120];
static int disc_pk;                              /* what plays: 1 audio CD, 2 DVD, 3 Blu-ray */
static double cd_st[100]; static int cd_nc, disc_cur; static double cd_end;   /* audio CD: where each track starts, how many, which plays, where the last one ends */
static bool drv_fresh;                           /* the next udev line starts a new reading of the drive */
static void drive_classify(void);
static void player_stop(void);
static void ap_go(void);
static int ap_req;                                  /* AutoPlay asked for the disc: 1 play it, 2 the Rip tab, 3 the Burn tab */

static void drive_probe(void) {
	const char *fake = getenv("WAYHORN_WMP_DRIVE_FAKE");      /* tests: "blank-cd", "blank-dvd" or "audio" with WAYHORN_WMP_DRIVE=/some/image */
	if (fake) {
		const char *dv = getenv("WAYHORN_WMP_DRIVE");
		snprintf(drv.dev, sizeof drv.dev, "%s", dv ? dv : "/tmp/wmp-test.iso"); snprintf(drv.name, sizeof drv.name, "Test drive");
		drv.present = drv.media = true; drv.audio_tracks = !strcmp(fake, "audio") ? 4 : 0;
		snprintf(drv.mtype, sizeof drv.mtype, "%s", !strcmp(fake, "blank-dvd") ? "DVD-R" : "CD-R"); snprintf(drv.mstate, sizeof drv.mstate, "%s", !strcmp(fake, "audio") ? "complete" : "blank");
		drv.kind = !strcmp(fake, "audio") ? 1 : 0; drv.label[0] = 0;
		if (!strcmp(fake, "dvd") || !strcmp(fake, "bluray")) {          /* tests: WAYHORN_WMP_DRIVE=/some/disc.iso (or a folder with BDMV) */
			const char *lb = getenv("WAYHORN_WMP_DRIVE_LABEL"); snprintf(drv.label, sizeof drv.label, "%s", lb ? lb : "TEST_DISC");
			snprintf(drv.mtype, sizeof drv.mtype, "%s", !strcmp(fake, "dvd") ? "DVD" : "BD"); snprintf(drv.mstate, sizeof drv.mstate, "complete"); drv.kind = !strcmp(fake, "dvd") ? 2 : 3;
		}
		if (ap_req) { drive_classify(); ap_go(); }                      /* tests: AutoPlay's request, as a real drive does after udevadm */
		return;
	}
	DIR *d = opendir("/sys/class/block"); struct dirent *e; char dev[64] = "";
	if (d) { while ((e = readdir(d))) if (!strncmp(e->d_name, "sr", 2)) { snprintf(dev, sizeof dev, "/dev/%s", e->d_name); break; } closedir(d); }
	if (!dev[0]) { memset(&drv, 0, sizeof drv); return; }
	snprintf(drv.dev, sizeof drv.dev, "%s", dev); drv.present = true;
	char *argv[] = { "udevadm", "info", "--query=property", "--name", drv.dev, NULL };
	for (int i = 0; i < 8; i++) if (procs[i].used && procs[i].kind == P_DRIVE) return;
	drv_fresh = true;
	spawn(P_DRIVE, 0, argv);
}
static char dlg_lines[64][1024]; static int dlg_n;
static void dlg_done(int what, bool ok) {
	if (ok && dlg_n > 0) {
		if (what == 0) { char *pp[64]; for (int i = 0; i < dlg_n; i++) pp[i] = dlg_lines[i]; open_paths(pp, dlg_n); }
		else if (what == 1) { yt_load_url(dlg_lines[0], "that address"); tab = 5; }
		else if (what == 2) rescan_dir(dlg_lines[0]);
	}
	dlg_n = 0; dirty = true;
}
static void open_dialog(int what) {
	char *zen = g_find_program_in_path("wayhorn-dialog"); if (!zen) { snprintf(disc_status, sizeof disc_status, "wayhorn-dialog is missing."); return; } g_free(zen);
	dlg_n = 0; spawn_merge_err = false;
	char *a0[] = { "wayhorn-dialog", "--file-selection", "--multiple", "--separator=\n", "--title=Open", NULL };
	char *a1[] = { "wayhorn-dialog", "--entry", "--title=Open URL", "--text=Type the address of a song or video (YouTube Music, YouTube, ...):", "--width=480", NULL };
	char *a2[] = { "wayhorn-dialog", "--file-selection", "--directory", "--title=Add to Library", NULL };
	spawn(P_DIALOG, what, what == 0 ? a0 : what == 1 ? a1 : a2);
}
static void disc_line(struct proc *pr, char *line) {
	if (pr->kind == P_DIALOG) { if (line[0] && dlg_n < 64) snprintf(dlg_lines[dlg_n++], sizeof dlg_lines[0], "%s", line); return; }
	if (pr->kind == P_DRIVE) {
		if (drv_fresh) { drv_fresh = false; drv.label[0] = 0; drv.audio_tracks = 0; drv.mtype[0] = 0; drv.mstate[0] = 0; drv.media = false; }
		if (!strncmp(line, "ID_MODEL=", 9)) snprintf(drv.name, sizeof drv.name, "%s", line + 9);
		else if (!strncmp(line, "ID_FS_LABEL=", 12)) snprintf(drv.label, sizeof drv.label, "%s", line + 12);
		else if (!strncmp(line, "ID_CDROM_MEDIA=", 15)) drv.media = line[15] == '1';
		else if (!strncmp(line, "ID_CDROM_MEDIA_STATE=", 21)) snprintf(drv.mstate, sizeof drv.mstate, "%s", line + 21);
		else if (!strncmp(line, "ID_CDROM_MEDIA_TRACK_COUNT_AUDIO=", 33)) drv.audio_tracks = atoi(line + 33);
		else if (!strncmp(line, "ID_CDROM_MEDIA_", 15) && strlen(line) > 3 && !strcmp(line + strlen(line) - 2, "=1")) {
			static const char *k[] = { "CD_RW", "CD_R", "CD", "DVD_PLUS_RW", "DVD_PLUS_R", "DVD_RW", "DVD_R", "DVD_RAM", "DVD", "BD_R", "BD" };
			for (unsigned i = 0; i < sizeof k / sizeof *k; i++) { char want[48]; snprintf(want, sizeof want, "ID_CDROM_MEDIA_%s=1", k[i]); if (!strcmp(line, want)) { char t[24]; snprintf(t, sizeof t, "%s", k[i]); for (char *c = t; *c; c++) if (*c == '_') *c = '-'; if (!drv.mtype[0] || strlen(t) > strlen(drv.mtype)) snprintf(drv.mtype, sizeof drv.mtype, "%s", t); } }
		}
	} else if (pr->kind == P_BURN) {
		{ int tn = 0, mb = 0, tot = 0; if (sscanf(line, "Track %d: %d of %d MB", &tn, &mb, &tot) == 3 && tot > 0 && burn_n > 0) disc_pct = 0.25 + 0.75 * ((tn - 1) + (double)mb / tot) / burn_n; }
		char *pc = strchr(line, '%'); const char *w = strstr(line, "Writing:");
		if (w && pc) { char *q = pc; while (q > line && (q[-1] == '.' || (q[-1] >= '0' && q[-1] <= '9'))) q--; disc_pct = atof(q) / 100.0; }
		char *t = line; while (*t == ' ') t++;
		if (*t) { snprintf(disc_status, sizeof disc_status, "%s", t); }
	} else if (pr->kind == P_TOC) {         /* cdparanoia -Q:  "  1.    16789 [03:43.64]        0 [00:00.00]    no   no  2" */
		int n, sect, beg = 0; if (sscanf(line, " %d. %d [%*[^]]] %d", &n, &sect, &beg) >= 2 && n > 0 && n < 100) { rip_len[n - 1] = sect / 75; rip_sect[n - 1] = sect; rip_off[n - 1] = beg; rip_on[n - 1] = true; if (n > rip_n) rip_n = n; }
	} else if (pr->kind == P_RIP || pr->kind == P_ENC) {
		char *t = line; while (*t == ' ') t++; if (*t && pr->kind == P_RIP && strstr(t, "%")) {} (void)t;
	}
}
static void burn_start_burn(void);
static void rip_next(void);
static void disc_cleanup_tmp(void) { if (burn_tmp[0]) { char *argv[] = { "rm", "-rf", burn_tmp, NULL }; spawn_merge_err = false; spawn(P_ENC, -1, argv); burn_tmp[0] = 0; } }
static void burn_convert_next(void) {          /* audio CD: every track becomes a 44.1 kHz 16-bit stereo WAV first */
	if (burn_stage >= burn_n) { burn_start_burn(); return; }
	char out[300]; snprintf(out, sizeof out, "%s/%02d.wav", burn_tmp, burn_stage + 1);
	snprintf(disc_status, sizeof disc_status, "Preparing track %d of %d...", burn_stage + 1, burn_n); disc_pct = (double)burn_stage / burn_n * 0.25;
	char *argv[24]; int a = 0; argv[a++] = "ffmpeg"; argv[a++] = "-y"; argv[a++] = "-v"; argv[a++] = "error"; argv[a++] = "-i"; argv[a++] = trk[burn_list[burn_stage]].path; argv[a++] = "-vn";
	if (burn_level) { argv[a++] = "-af"; argv[a++] = "loudnorm=I=-16:TP=-1.5:LRA=11"; }           /* Apply Volume Leveling Across Tracks on Audio CDs */
	argv[a++] = "-ar"; argv[a++] = "44100"; argv[a++] = "-ac"; argv[a++] = "2"; argv[a++] = "-sample_fmt"; argv[a++] = "s16"; argv[a++] = "-f"; argv[a++] = "wav"; argv[a++] = out; argv[a] = NULL;
	spawn_merge_err = true; spawn(P_CONV, burn_stage, argv); spawn_merge_err = false;
}
static void burn_start_burn(void) {
	char *argv[1100]; int a = 0; char devarg[100], vol[60] = "Wayhorn", paths[600][300];
	snprintf(devarg, sizeof devarg, "dev=%s", drv.dev);
	if (burn_audio) {
		argv[a++] = "cdrecord"; argv[a++] = "-v"; argv[a++] = "-dao"; argv[a++] = "gracetime=2"; argv[a++] = devarg; if (burn_eject) argv[a++] = "-eject"; argv[a++] = "-audio";    /* cdrtools: xorriso's cdrecord mode has no -audio */
		for (int i = 0; i < burn_n && i < 99; i++) { snprintf(paths[i], sizeof paths[i], "%s/%02d.wav", burn_tmp, i + 1); argv[a++] = paths[i]; }
	} else {
		argv[a++] = "xorriso"; argv[a++] = "-outdev"; argv[a++] = drv.dev; argv[a++] = "-blank"; argv[a++] = "as_needed"; argv[a++] = "-joliet"; argv[a++] = "on";
		argv[a++] = "-volid"; argv[a++] = vol;
		for (int i = 0; i < burn_n && i < 500; i++) { snprintf(paths[i], sizeof paths[i], "%s", trk[burn_list[i]].path); const char *b = strrchr(paths[i], '/'); static char dst[500][320]; snprintf(dst[i], sizeof dst[i], "/%s", b ? b + 1 : paths[i]); argv[a++] = "-map"; argv[a++] = paths[i]; argv[a++] = dst[i]; if (a > 1090) break; }
		argv[a++] = "-commit"; if (burn_eject) { argv[a++] = "-eject"; argv[a++] = "all"; }
	}
	argv[a] = NULL; burn_stage = -2;
	snprintf(disc_status, sizeof disc_status, "Burning..."); disc_pct = 0.25;
	spawn_merge_err = true; if (!spawn(P_BURN, 0, argv)) { snprintf(disc_status, sizeof disc_status, "Could not start the burn."); burn_stage = -1; disc_pct = -1; } spawn_merge_err = false;
}
static void burn_begin(void) {
	if (burn_n <= 0) { snprintf(disc_status, sizeof disc_status, "Add songs to the burn list first."); return; }
	if (!drv.present || !drv.dev[0]) { snprintf(disc_status, sizeof disc_status, "No disc drive found. Connect a CD/DVD writer."); return; }
	if (burn_stage != -1) return;
	if (burn_audio) {
		snprintf(burn_tmp, sizeof burn_tmp, "/tmp/wayhorn-burn-XXXXXX"); if (!mkdtemp(burn_tmp)) { snprintf(disc_status, sizeof disc_status, "Could not create a work folder."); burn_tmp[0] = 0; return; }
		burn_stage = 0; burn_convert_next();
	} else { burn_stage = -2; burn_start_burn(); }
}
/* the MusicBrainz disc ID: SHA-1 of the first/last track and the 100 frame offsets (+150), written in MusicBrainz's own base64 */
static char *mb_discid(void) {
	if (rip_n < 1) return NULL; char hex[1100]; int o = 0;
	o += snprintf(hex + o, sizeof hex - o, "%02X%02X", 1, rip_n); int leadout = rip_off[rip_n - 1] + rip_sect[rip_n - 1] + 150;
	o += snprintf(hex + o, sizeof hex - o, "%08X", leadout);
	for (int i = 1; i <= 99; i++) o += snprintf(hex + o, sizeof hex - o, "%08X", i <= rip_n ? rip_off[i - 1] + 150 : 0);
	GChecksum *cs = g_checksum_new(G_CHECKSUM_SHA1); g_checksum_update(cs, (const guchar *)hex, o); guint8 dg[20]; gsize dl = 20; g_checksum_get_digest(cs, dg, &dl); g_checksum_free(cs);
	char *b = g_base64_encode(dg, 20); for (char *c = b; *c; c++) *c = *c == '+' ? '.' : *c == '/' ? '_' : *c == '=' ? '-' : *c; return b;
}
static void mb_lookup(void) {
	if (getenv("WAYHORN_WMP_NO_MB")) return; char *id = mb_discid(); if (!id) return;
	snprintf(mb_file, sizeof mb_file, "/tmp/wayhorn-mb-%d.json", (int)getpid()); char url[300]; snprintf(url, sizeof url, "https://musicbrainz.org/ws/2/discid/%s?fmt=json&inc=recordings+artist-credits", id);
	char *argv[] = { "curl", "-s", "-m", "15", "-A", "Wayhorn/1.0", "-o", mb_file, url, NULL }; spawn_merge_err = false; spawn(P_MB, 0, argv); g_free(id);
}
static void mb_apply(void) {                    /* disc title, artist, year and track names from the first matching release */
	JsonParser *jp = json_parser_new(); if (!json_parser_load_from_file(jp, mb_file, NULL)) { g_object_unref(jp); return; }
	JsonObject *root = json_node_get_object(json_parser_get_root(jp)); JsonArray *rel = root && json_object_has_member(root, "releases") ? json_object_get_array_member(root, "releases") : NULL;
	if (rel && json_array_get_length(rel) > 0) {
		JsonObject *r0 = json_array_get_object_element(rel, 0);
		snprintf(rip_album, sizeof rip_album, "%s", json_object_has_member(r0, "title") ? json_object_get_string_member(r0, "title") : "");
		if (json_object_has_member(r0, "date")) snprintf(rip_year, sizeof rip_year, "%.4s", json_object_get_string_member(r0, "date"));
		if (json_object_has_member(r0, "artist-credit")) { JsonArray *ac = json_object_get_array_member(r0, "artist-credit"); if (json_array_get_length(ac)) { JsonObject *a0 = json_array_get_object_element(ac, 0); if (json_object_has_member(a0, "name")) snprintf(rip_artist, sizeof rip_artist, "%s", json_object_get_string_member(a0, "name")); } }
		if (json_object_has_member(r0, "media")) { JsonArray *md = json_object_get_array_member(r0, "media"); if (json_array_get_length(md)) { JsonObject *m0 = json_array_get_object_element(md, 0); if (json_object_has_member(m0, "tracks")) { JsonArray *tr = json_object_get_array_member(m0, "tracks");
			for (guint i = 0; i < json_array_get_length(tr) && i < 99; i++) { JsonObject *t = json_array_get_object_element(tr, i); if (json_object_has_member(t, "title")) snprintf(rip_title[i], sizeof rip_title[i], "%s", json_object_get_string_member(t, "title")); } } } }
		snprintf(disc_status, sizeof disc_status, "%d tracks: %s - %s", rip_n, rip_artist, rip_album);
	}
	g_object_unref(jp); unlink(mb_file);
}
static void rip_start(void) {
	if (!drv.present) { snprintf(disc_status, sizeof disc_status, "No disc drive found."); return; }
	rip_n = 0; memset(rip_len, 0, sizeof rip_len); memset(rip_on, 0, sizeof rip_on); rip_sel = -1; rip_cur = -1;
	char *argv[] = { "cdparanoia", "-Q", "-d", drv.dev, NULL };
	snprintf(disc_status, sizeof disc_status, "Reading the disc..."); spawn_merge_err = true; spawn(P_TOC, 0, argv); spawn_merge_err = false;
}
static void rip_begin(void) {
	if (rip_cur >= 0) return;
	const char *h = getenv("HOME"); time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm);
	if (rip_album[0]) { char ar[160], al[160]; snprintf(ar, sizeof ar, "%s", rip_artist[0] ? rip_artist : "Unknown Artist"); snprintf(al, sizeof al, "%s", rip_album); for (char *c = ar; *c; c++) if (*c == '/') *c = '_'; for (char *c = al; *c; c++) if (*c == '/') *c = '_';
		snprintf(rip_dir, sizeof rip_dir, "%s/Music/Ripped CDs/%s/%s", h ? h : ".", ar, al); }
	else snprintf(rip_dir, sizeof rip_dir, "%s/Music/Ripped CDs/Audio CD %04d-%02d-%02d %02d%02d", h ? h : ".", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
	mkdir_p(rip_dir); rip_cur = -1; rip_next();
}
static int rip_after(int from) { for (int i = from; i < rip_n; i++) if (rip_on[i]) return i; return -1; }
static void rip_next(void) {                     /* cdparanoia reads one track to a WAV, ffmpeg encodes it, then the next */
	int n = rip_after(rip_cur + 1);
	if (n < 0) { snprintf(disc_status, sizeof disc_status, "Ripping finished. Saved in %s", rip_dir); rip_cur = -1; disc_pct = -1; rescan_dir(rip_dir); return; }
	rip_cur = n; char wav[700], num[8]; snprintf(wav, sizeof wav, "%s/.track%02d.wav", rip_dir, n + 1); snprintf(num, sizeof num, "%d", n + 1);
	int total = 0; for (int i = 0; i < rip_n; i++) total += rip_on[i]; int done = 0; for (int i = 0; i < n; i++) done += rip_on[i];
	snprintf(disc_status, sizeof disc_status, "Ripping track %d (%d of %d)...", n + 1, done + 1, total); disc_pct = total ? (double)done / total : 0;
	char *argv[] = { "cdparanoia", "-q", "-d", drv.dev, num, wav, NULL };
	spawn(P_RIP, n, argv);
}
/* what is in the drive: an audio CD, a DVD-Video, a Blu-ray or plain data (looked at again only when the disc changes) */
static void drive_classify(void) {
	char sig[200]; snprintf(sig, sizeof sig, "%d|%s|%s|%d|%s", drv.media, drv.mtype, drv.label, drv.audio_tracks, drv.mstate);
	if (!strcmp(sig, drv.sig)) return;
	snprintf(drv.sig, sizeof drv.sig, "%s", sig);
	int was = drv.kind; drv.kind = 0;
	if (!drv.media) { if (disc_play && was >= 2) player_stop(); return; }                 /* the disc was taken out while it played */
	if (drv.audio_tracks > 0) drv.kind = 1;
	else if (!strncmp(drv.mtype, "BD", 2)) drv.kind = 3;
	else if (!strcmp(drv.mstate, "blank")) drv.kind = 0;
	else { char cmd[300]; snprintf(cmd, sizeof cmd, "timeout 4 isoinfo -l -i '%s' 2>/dev/null | grep -qE 'VIDEO_TS|BDMV'", drv.dev); drv.kind = system(cmd) == 0 ? 2 : 4; }
}
static void disc_done(struct proc *pr, int st) {
	bool ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
	if (pr->kind == P_DRIVE) { drive_classify(); ap_go(); return; }
	if (pr->kind == P_CONV) { if (!ok) { snprintf(disc_status, sizeof disc_status, "Could not prepare track %d.", pr->arg + 1); burn_stage = -1; disc_pct = -1; disc_cleanup_tmp(); return; } burn_stage = pr->arg + 1; burn_convert_next(); }
	else if (pr->kind == P_BURN) {
		burn_stage = -1; disc_pct = -1;
		{ char last[240]; snprintf(last, sizeof last, "%s", disc_status); snprintf(disc_status, sizeof disc_status, ok ? "Burn complete. The disc was ejected." : "The burn failed: %s", last); }
		if (ok) { burn_n = 0; burn_sel = -1; }
		disc_cleanup_tmp();
	} else if (pr->kind == P_TOC) {
		if (rip_n) { snprintf(disc_status, sizeof disc_status, "%d tracks on the disc. Looking it up on MusicBrainz...", rip_n); rip_album[0] = rip_artist[0] = rip_year[0] = 0; memset(rip_title, 0, sizeof rip_title); mb_lookup(); } else snprintf(disc_status, sizeof disc_status, "No audio CD found in the drive.");
	} else if (pr->kind == P_RIP) {
		if (!ok) { snprintf(disc_status, sizeof disc_status, "Ripping track %d failed.", pr->arg + 1); rip_cur = -1; disc_pct = -1; return; }
		char wav[700], out[900], tt[200], ta[200], tl[200], td[40], tn[40], name[200];
		snprintf(wav, sizeof wav, "%s/.track%02d.wav", rip_dir, pr->arg + 1);
		if (rip_title[pr->arg][0]) { snprintf(name, sizeof name, "%s", rip_title[pr->arg]); for (char *c = name; *c; c++) if (*c == '/') *c = '_'; } else snprintf(name, sizeof name, "Track %d", pr->arg + 1);
		snprintf(out, sizeof out, "%s/%02d %s.%s", rip_dir, pr->arg + 1, name, rip_fmt ? "opus" : "flac");
		snprintf(tt, sizeof tt, "title=%s", rip_title[pr->arg][0] ? rip_title[pr->arg] : name); snprintf(ta, sizeof ta, "artist=%s", rip_artist); snprintf(tl, sizeof tl, "album=%s", rip_album[0] ? rip_album : "Audio CD");
		snprintf(td, sizeof td, "date=%s", rip_year); snprintf(tn, sizeof tn, "track=%d", pr->arg + 1);
		static char *argv[32]; int a2 = 0;
		argv[a2++] = "ffmpeg"; argv[a2++] = "-y"; argv[a2++] = "-v"; argv[a2++] = "error"; argv[a2++] = "-i"; argv[a2++] = wav;
		argv[a2++] = "-metadata"; argv[a2++] = tt; argv[a2++] = "-metadata"; argv[a2++] = ta; argv[a2++] = "-metadata"; argv[a2++] = tl; argv[a2++] = "-metadata"; argv[a2++] = tn;
		if (rip_year[0]) { argv[a2++] = "-metadata"; argv[a2++] = td; }
		if (rip_fmt) { argv[a2++] = "-c:a"; argv[a2++] = "libopus"; argv[a2++] = "-b:a"; argv[a2++] = "192k"; } else { argv[a2++] = "-c:a"; argv[a2++] = "flac"; argv[a2++] = "-compression_level"; argv[a2++] = "8"; }
		argv[a2++] = out; argv[a2] = NULL;
		spawn(P_ENC, pr->arg, argv);
	} else if (pr->kind == P_THUMB) { thumb_done(pr->arg); dirty = true;
	} else if (pr->kind == P_ART) { art_done(pr->arg); dirty = true;
	} else if (pr->kind == P_DIALOG) { dlg_done(pr->arg, ok);
	} else if (pr->kind == P_MB) {
		if (ok) mb_apply(); if (!rip_album[0]) snprintf(disc_status, sizeof disc_status, "%d tracks on the disc (not found on MusicBrainz, they will be named Track N).", rip_n);
	} else if (pr->kind == P_SYNC) {
		snprintf(disc_status, sizeof disc_status, ok ? "Sync finished." : "Sync failed (is the device full or read-only?)."); disc_pct = -1;
	} else if (pr->kind == P_ENC && pr->arg >= 0) {
		char wav[700]; snprintf(wav, sizeof wav, "%s/.track%02d.wav", rip_dir, pr->arg + 1); unlink(wav); rip_next();
	}
}

/* ---------- playback ---------- */
static GstElement *pipe_; static GstBus *bus;
static int playing_trk = -1;                    /* index into trk[] */
static bool is_playing, is_paused, muted, shuffle_on, repeat_on;
static double volume = 0.8;
static gint64 pos_ns, dur_ns;
static int *queue; static int n_queue, q_pos = -1;

static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

static void play_idx(int ti);
static void queue_from_view(int start_row);

static GstElement *vsink;
static cairo_surface_t *vframe; static int vw, vh;
static bool stream_video;                       /* the current item really has a video stream (not just a visualisation) */
static int vis_mode;                            /* index into vis_names: 0 off, 1..5 our own shaders (drawn here), 6.. GStreamer's scopes */
#define NVIS 10                                 /* GStreamer's own scopes crashed inside libgstaudiovisualizers, so only our own are offered */
#define VIS_CUSTOM_MAX 9
static const char *vis_names[NVIS] = { "Off", "Bars", "Waves", "Ambience", "Tunnel", "Particles", "Ocean Mist", "Spikes", "Battery", "Plenoptic" };
static const char *vis_elems[NVIS] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
static gint64 pending_seek_ns;
static bool want_video, fs_on;
static bool live_ok = true;                    /* YouTube refuses some direct stream requests (HTTP 403): then the cache download path is used for good */                  /* YouTube video playback / full screen */
static GstElement *vissink, *wavesink;
/* the visualiser is our own branch on playbin's audio-filter: audio carries on, a copy feeds the scope whose picture lands in a second appsink */
static void apply_vis(void) {
	if (!pipe_) return;
	vissink = NULL;
	wavesink = NULL;
	if (!vis_mode) { g_object_set(pipe_, "audio-filter", NULL, NULL); return; }
	if (vis_mode <= VIS_CUSTOM_MAX) {                          /* our own shaders: a copy of the audio as mono floats for the analyser */
		GError *e2 = NULL; GstElement *bin = gst_parse_bin_from_description("tee name=t t. ! queue ! audioconvert name=o t. ! queue leaky=downstream max-size-buffers=6 ! audioconvert ! audioresample ! audio/x-raw,format=F32LE,channels=1,rate=22050 ! appsink name=wave sync=true max-buffers=6 drop=true", FALSE, &e2);
		if (!bin) { if (e2) g_error_free(e2); return; }
		GstElement *o = gst_bin_get_by_name(GST_BIN(bin), "t"), *oc = gst_bin_get_by_name(GST_BIN(bin), "o");
		GstPad *sp = gst_element_get_static_pad(o, "sink"), *op = gst_element_get_static_pad(oc, "src");
		gst_element_add_pad(bin, gst_ghost_pad_new("sink", sp)); gst_element_add_pad(bin, gst_ghost_pad_new("src", op));
		gst_object_unref(sp); gst_object_unref(op); gst_object_unref(o); gst_object_unref(oc);
		wavesink = gst_bin_get_by_name(GST_BIN(bin), "wave"); g_object_set(pipe_, "audio-filter", bin, NULL); return;
	}
	char d[700]; snprintf(d, sizeof d, "tee name=t t. ! queue ! audioconvert name=o t. ! queue leaky=downstream max-size-buffers=4 ! audioconvert ! %s ! videoconvert ! appsink name=vis sync=true max-buffers=2 drop=true caps=\"video/x-raw,format=BGRx,width=640,height=360,framerate=30/1\"", vis_elems[vis_mode]);
	GError *err = NULL; GstElement *bin = gst_parse_bin_from_description(d, FALSE, &err);
	if (!bin) { if (getenv("WAYHORN_WMP_DEBUG")) fprintf(stderr, "vis bin: %s\n", err ? err->message : "?"); if (err) g_error_free(err); return; }
	GstElement *o = gst_bin_get_by_name(GST_BIN(bin), "t"), *oc = gst_bin_get_by_name(GST_BIN(bin), "o");
	GstPad *sp = gst_element_get_static_pad(o, "sink"), *op = gst_element_get_static_pad(oc, "src");
	gst_element_add_pad(bin, gst_ghost_pad_new("sink", sp)); gst_element_add_pad(bin, gst_ghost_pad_new("src", op));
	gst_object_unref(sp); gst_object_unref(op); gst_object_unref(o); gst_object_unref(oc);
	vissink = gst_bin_get_by_name(GST_BIN(bin), "vis"); if (getenv("WAYHORN_WMP_DEBUG")) fprintf(stderr, "vis ok %p\n", (void *)vissink);
	g_object_set(pipe_, "audio-filter", bin, NULL);
}
static void player_init(void) {
	gst_init(NULL, NULL);
	pipe_ = gst_element_factory_make("playbin", "wmp");
	if (!pipe_) return;
	vsink = gst_element_factory_make("appsink", "wmpvideo");              /* video and visualisation frames come to us as BGRx and are drawn by Cairo */
	if (vsink) {
		GstCaps *caps = gst_caps_from_string("video/x-raw,format=BGRx");
		g_object_set(vsink, "caps", caps, "sync", TRUE, "max-buffers", 2, "drop", TRUE, "enable-last-sample", FALSE, NULL); gst_caps_unref(caps);
		g_object_set(pipe_, "video-sink", vsink, NULL);
	}
	if (getenv("WAYHORN_WMP_FAKE")) { GstElement *fs = gst_element_factory_make("fakesink", NULL); g_object_set(fs, "sync", TRUE, NULL); g_object_set(pipe_, "audio-sink", fs, NULL); }   /* tests without a sound card */
	g_object_set(pipe_, "volume", volume, NULL);
	bus = gst_element_get_bus(pipe_);
}
static void player_stop(void) {
	if (disc_play) { wd_close(); disc_play = false; disc_pk = 0; cd_nc = 0; is_playing = is_paused = false; pos_ns = dur_ns = 0; stream_video = false; return; }
	if (!pipe_) return;
	gst_element_set_state(pipe_, GST_STATE_NULL);
	is_playing = is_paused = false; pos_ns = dur_ns = 0; stream_video = false; if (vframe) { cairo_surface_destroy(vframe); vframe = NULL; }
}
static void play_idx(int ti) {
	if (!pipe_ || ti < 0) return;
	if (ti >= YT_BASE) {                                        /* a YouTube Music track: yt-dlp finds the stream, then playbin plays it */
		int yi = ti - YT_BASE; if (yi >= n_yt) return;
		gst_element_set_state(pipe_, GST_STATE_NULL); kill_kind(P_RESOLVE);
		playing_trk = -1; playing_yt = yi; is_playing = true; is_paused = false; pos_ns = 0; dur_ns = (gint64)yt[yi].len * GST_SECOND;
		char url[100], outt[1100]; yt_url(url, sizeof url, yt[yi].id);
		const char *h = getenv("HOME"), *xc = getenv("XDG_CACHE_HOME"); char cd[900];
		if (xc && *xc) snprintf(cd, sizeof cd, "%s/wayhorn/wmp", xc); else snprintf(cd, sizeof cd, "%s/.cache/wayhorn/wmp", h ? h : ".");
		mkdir_p(cd);
		snprintf(outt, sizeof outt, "%s/%%(id)s.%%(ext)s", cd);
		snprintf(yt_status, sizeof yt_status, "Connecting to %s...", yt[yi].title);
		static GstElementFactory *soup; static int soup_known;
		if (!soup_known) { soup = gst_element_factory_find("souphttpsrc"); soup_known = 1; }
		if (soup && live_ok && !want_video) {                              /* an HTTPS source exists: stream the audio live */
			char *argv[] = { "yt-dlp", "-q", "--no-warnings", "-f", "bestaudio/best", "-g", "--no-playlist", url, NULL };
			spawn(P_RESOLVE, yi, argv); return;
		}
		/* otherwise (and for video, which comes as separate picture and sound streams) yt-dlp fetches and merges into a cache file, which playbin plays and can seek */
		char *argv[] = { "yt-dlp", "-q", "--progress", "--newline", "--no-warnings", "-f", want_video ? "bv*[height<=1080]+ba/b[height<=1080]/b" : "bestaudio/best", "--merge-output-format", "mp4", "--no-playlist", "-o", outt, "--print", "after_move:filepath", url, NULL };
		spawn(P_RESOLVE, yi, argv); return;
	}
	if (ti >= n_trk) return;
	snprintf(last_path, sizeof last_path, "%s", trk[ti].path);
	playing_yt = -1; want_video = false;
	gst_element_set_state(pipe_, GST_STATE_NULL); apply_vis();
	char *uri = g_filename_to_uri(trk[ti].path, NULL, NULL);
	if (!uri) return;
	g_object_set(pipe_, "uri", uri, NULL);
	g_free(uri);
	gst_element_set_state(pipe_, GST_STATE_PLAYING);
	playing_trk = ti; is_playing = true; is_paused = false; pos_ns = 0; dur_ns = (gint64)trk[ti].len * GST_SECOND;
}
static void play_disc(void) {                       /* DVD-Video (menus and all) or Blu-ray, through libmpv */
	if (getenv("WAYHORN_WMP_DEBUG")) fprintf(stderr, "play_disc: present=%d kind=%d dev=%s\n", drv.present, drv.kind, drv.dev);
	if (!drv.present || drv.kind < 2 || drv.kind > 3) return;
	if (pipe_) gst_element_set_state(pipe_, GST_STATE_NULL);
	if (vframe) { cairo_surface_destroy(vframe); vframe = NULL; }
	if (!wd_open(drv.kind == 3 ? "bd://" : "dvdnav://menu", drv.dev, drv.kind, muted ? 0.0 : volume)) { snprintf(disc_status, sizeof disc_status, "Could not play the disc."); return; }
	n_queue = 0; q_pos = -1;                         /* a disc replaces whatever was queued */
	disc_play = true; disc_pk = drv.kind; playing_trk = -1; playing_yt = -1; want_video = false;
	is_playing = true; is_paused = false; pos_ns = dur_ns = 0; stream_video = true; tab = 0; dirty = true;
	snprintf(disc_name, sizeof disc_name, "%s", drv.label[0] ? drv.label : drv.kind == 3 ? "Blu-ray Disc" : "DVD");
}
static void play_audio_cd(int track) {              /* an audio CD: mpv plays the whole disc, every track is a chapter */
	if (!drv.present || drv.kind != 1) return;
	if (pipe_) gst_element_set_state(pipe_, GST_STATE_NULL);
	if (vframe) { cairo_surface_destroy(vframe); vframe = NULL; }
	if (!wd_open("cdda://", drv.dev, WD_CD, muted ? 0.0 : volume)) { snprintf(disc_status, sizeof disc_status, "Could not play the disc."); return; }
	wd_start_at(track);
	n_queue = 0; q_pos = -1;                         /* a disc replaces whatever was queued */
	disc_play = true; disc_pk = 1; cd_nc = 0; disc_cur = track > 0 ? track : 0; playing_trk = -1; playing_yt = -1; want_video = false;
	is_playing = true; is_paused = false; pos_ns = dur_ns = 0; stream_video = false; tab = 0; dirty = true;
	snprintf(disc_name, sizeof disc_name, "Audio CD");
}
static void next_track(int dir) {
	if (disc_play) { wd_chapter(dir); return; }
	if (n_queue <= 0) return;
	int p = q_pos + dir;
	if (shuffle_on && dir > 0) p = rand() % n_queue;
	if (p >= n_queue) { if (repeat_on) p = 0; else { player_stop(); return; } }
	if (p < 0) p = 0;
	q_pos = p; play_idx(queue[p]);
}
static void toggle_pause(void) {
	if (disc_play) { is_paused = !is_paused; wd_pause(is_paused); return; }
	if (!is_playing && tab == 2 && drv.kind == 1) { play_audio_cd(rip_sel > 0 ? rip_sel : 0); return; }
	if (!pipe_) return;
	if (!is_playing) { if (sel >= 0 && sel < n_idx) { queue_from_view(sel); } else if (n_idx) { queue_from_view(0); } return; }
	is_paused = !is_paused;
	gst_element_set_state(pipe_, is_paused ? GST_STATE_PAUSED : GST_STATE_PLAYING);
}
static void set_volume(double v) { volume = v < 0 ? 0 : v > 1 ? 1 : v; if (pipe_) g_object_set(pipe_, "volume", muted ? 0.0 : volume, NULL); if (disc_play) wd_volume(muted ? 0.0 : volume); }
static void seek_to(double frac) {
	if (disc_play) { if (disc_pk == 1 && cd_nc > 0) { double t0 = cd_st[disc_cur], t1 = disc_cur + 1 < cd_nc ? cd_st[disc_cur + 1] : cd_end; wd_seek_abs(t0 + frac * (t1 - t0)); } else wd_seek(frac); return; }
	if (!pipe_ || !is_playing || dur_ns <= 0) return;
	gst_element_seek_simple(pipe_, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT, (gint64)(frac * dur_ns));
}
/* ---- the visualisations drawn here: a little FFT of the audio feeds "shaders" that run per pixel (or per particle) on a small buffer ---- */
static float wring[4096]; static int wpos; static float bands[64], bpeak[64], an_wave[256], an_bass, an_mid, an_treb, an_level;
static void fft(float *re, float *im, int n) {
	for (int i = 1, j = 0; i < n; i++) { int bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; } }
	for (int len = 2; len <= n; len <<= 1) { float ang = -2 * (float)M_PI / len, wr = cosf(ang), wi = sinf(ang);
		for (int i = 0; i < n; i += len) { float cr_ = 1, ci_ = 0; for (int k = 0; k < len / 2; k++) { int a = i + k, b = i + k + len / 2; float tr = re[b] * cr_ - im[b] * ci_, ti = re[b] * ci_ + im[b] * cr_; re[b] = re[a] - tr; im[b] = im[a] - ti; re[a] += tr; im[a] += ti; float nr = cr_ * wr - ci_ * wi; ci_ = cr_ * wi + ci_ * wr; cr_ = nr; } } }
}
static void analyse(void) {
	float re[1024], im[1024]; for (int i = 0; i < 1024; i++) { int k = (wpos - 1024 + i + 4096) & 4095; float w = 0.5f - 0.5f * cosf(2 * (float)M_PI * i / 1023); re[i] = wring[k] * w; im[i] = 0; }
	fft(re, im, 1024); float tot = 0;
	for (int b = 0; b < 64; b++) {
		int lo = (int)(1 + 380.0 * pow(b / 64.0, 2.0)), hi = (int)(1 + 380.0 * pow((b + 1) / 64.0, 2.0)); if (hi <= lo) hi = lo + 1; float m = 0;
		for (int k = lo; k < hi && k < 512; k++) m = fmaxf(m, sqrtf(re[k] * re[k] + im[k] * im[k]));
		float db = 20 * log10f(m / 40.0f + 1e-6f), v = fminf(1, fmaxf(0, (db + 60) / 60)); bands[b] = bands[b] * 0.55f + v * 0.45f; if (bands[b] > bpeak[b]) bpeak[b] = bands[b]; else bpeak[b] = fmaxf(0, bpeak[b] - 0.012f); tot += bands[b];
	}
	an_bass = 0; an_mid = 0; an_treb = 0; for (int b = 0; b < 8; b++) an_bass += bands[b] / 8; for (int b = 8; b < 28; b++) an_mid += bands[b] / 20; for (int b = 28; b < 64; b++) an_treb += bands[b] / 36; an_level = tot / 64;
	for (int i = 0; i < 256; i++) an_wave[i] = wring[(wpos - 256 + i + 4096) & 4095];
}
static void hsv(float h, float s_, float v, float *r, float *g, float *b) { h -= floorf(h); float c = v * s_, x = c * (1 - fabsf(fmodf(h * 6, 2) - 1)), m = v - c; int i = (int)(h * 6) % 6; float R[] = { c, x, 0, 0, x, c }, G_[] = { x, c, c, x, 0, 0 }, B[] = { 0, 0, x, c, c, x }; *r = R[i] + m; *g = G_[i] + m; *b = B[i] + m; }
struct part { float x, y, vx, vy, life, hue; };
static void vis_render(int mode) {
	const int W = 320, H = 180; if (!vframe || vw != W || vh != H) { if (vframe) cairo_surface_destroy(vframe); vframe = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H); vw = W; vh = H; }
	float t = (float)(now_ms() % 3600000) / 1000.0f; cairo_t *c = cairo_create(vframe);
	if (mode == 3 || mode == 4 || mode == 6 || mode == 9) {            /* fragment shaders: evaluated for every pixel of a small buffer, then scaled up */
		unsigned char *d = cairo_image_surface_get_data(vframe); int st = cairo_image_surface_get_stride(vframe); cairo_surface_flush(vframe);
		for (int y = 0; y < H; y++) { uint32_t *row = (uint32_t *)(d + y * st);
			for (int x = 0; x < W; x++) {
				float u = (x - W / 2) / (float)H, v = (y - H / 2) / (float)H, r_, g_, b_;
				if (mode == 3) {                                            /* Ambience: a slow plasma that swells with the bass */
					float k = 3.0f + an_bass * 4, p = sinf(u * k + t * 0.7f) + sinf(v * k * 1.3f - t * 0.9f) + sinf((u + v) * k * 0.8f + t * 0.5f + an_mid * 3) + sinf(sqrtf(u * u + v * v) * (6 + an_treb * 10) - t * 1.4f);
					hsv(0.55f + p * 0.07f + t * 0.01f, 0.75f, fminf(1, 0.35f + 0.25f * (p * 0.5f + 0.5f) + an_level * 0.7f), &r_, &g_, &b_);
				} else if (mode == 6) {                                     /* Ocean Mist: layered swells with a foam line, deep blue to turquoise */
					float sx = u * 3.2f, depth = v + 0.5f, w1 = sinf(sx * 2.0f + t * 0.8f + an_bass * 4) * 0.06f * (1 + an_bass * 3), w2 = sinf(sx * 4.3f - t * 1.3f) * 0.03f * (1 + an_mid * 3), w3 = sinf(sx * 9.0f + t * 2.1f) * 0.012f * (1 + an_treb * 4);
					float surf = 0.38f + w1 + w2 + w3, d = depth - surf, mist = expf(-fabsf(d) * 22) * (0.6f + an_level * 2), body = d > 0 ? expf(-d * 2.2f) : 0;
					r_ = 0.02f + mist * 0.85f + body * 0.05f; g_ = 0.12f + mist * 0.95f + body * (0.35f + an_mid); b_ = 0.25f + mist * 1.0f + body * (0.55f + an_bass * 0.4f); if (d < 0) { r_ *= 0.25f; g_ *= 0.3f; b_ *= 0.45f + 0.2f * (1 + sinf(sx * 3 + t * 0.2f)); }
				} else if (mode == 9) {                                      /* Plenoptic: a six-fold kaleidoscope of drifting lattices */
					float rr = sqrtf(u * u + v * v), a = atan2f(v, u), seg = 2 * (float)M_PI / 6; a = fabsf(fmodf(a + 20, seg) - seg / 2);
					float x2 = cosf(a) * rr * 6, y2 = sinf(a) * rr * 6, pat = sinf(x2 * 3 + t) * cosf(y2 * 3 - t * 0.7f + an_mid * 5) + sinf((x2 + y2) * 2 + t * 1.3f);
					hsv(0.08f + pat * 0.1f + rr * 0.4f + t * 0.03f, 0.85f, fminf(1, (0.25f + 0.5f * (pat * 0.5f + 0.5f)) * (1.1f - rr) * (0.6f + an_level * 2.2f)), &r_, &g_, &b_);
				} else {                                                    /* Tunnel: flying down a pipe, rings pulsing with the music */
					float rr = sqrtf(u * u + v * v) + 1e-3f, an = atan2f(v, u) / (2 * (float)M_PI), z = 0.25f / rr + t * (0.6f + an_bass * 1.5f);
					float pat = sinf(z * 14) * sinf(an * 37.699f + z * 2) * 0.5f + 0.5f, glow = fminf(1, 0.12f / rr);
					hsv(0.62f + an_mid * 0.3f + z * 0.02f, 0.8f, fminf(1, (0.15f + pat * 0.8f) * (0.25f + glow) * (0.6f + an_level * 1.2f)), &r_, &g_, &b_);
				}
				row[x] = 0xff000000u | ((unsigned)(fminf(1, r_) * 255) << 16) | ((unsigned)(fminf(1, g_) * 255) << 8) | (unsigned)(fminf(1, b_) * 255);
			} }
		cairo_surface_mark_dirty(vframe);
	} else {
		cairo_set_source_rgb(c, 0, 0, 0); cairo_paint(c);
		if (mode == 1) {                                               /* Bars: 64 bands with falling peak caps and a reflection */
			float bw = (float)W / 64; for (int b = 0; b < 64; b++) { float h = bands[b] * H * 0.78f, x = b * bw; float rr, gg, bb; hsv(0.58f - b / 64.0f * 0.5f, 0.85f, 1, &rr, &gg, &bb);
				cairo_pattern_t *g = cairo_pattern_create_linear(0, H * 0.82f - h, 0, H * 0.82f); cairo_pattern_add_color_stop_rgb(g, 0, rr, gg, bb); cairo_pattern_add_color_stop_rgb(g, 1, rr * 0.25f, gg * 0.25f, bb * 0.35f);
				cairo_set_source(c, g); cairo_rectangle(c, x + 1, H * 0.82f - h, bw - 2, h); cairo_fill(c); cairo_pattern_destroy(g);
				cairo_set_source_rgb(c, 1, 1, 1); cairo_rectangle(c, x + 1, H * 0.82f - bpeak[b] * H * 0.78f - 3, bw - 2, 2); cairo_fill(c);
				cairo_set_source_rgba(c, rr, gg, bb, 0.22); cairo_rectangle(c, x + 1, H * 0.82f + 2, bw - 2, h * 0.32f); cairo_fill(c); }
		} else if (mode == 2) {                                         /* Waves: three glowing curves riding the waveform */
			cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
			for (int l = 0; l < 3; l++) { float rr, gg, bb; hsv(0.55f + l * 0.14f + t * 0.02f, 0.8f, 1, &rr, &gg, &bb);
				for (int pass = 0; pass < 2; pass++) { cairo_set_line_width(c, pass ? 1.6 : 6); cairo_set_source_rgba(c, rr, gg, bb, pass ? 1 : 0.18);
					for (int i = 0; i < 256; i++) { float x = i * (W / 255.0f), amp = (l == 0 ? 1.0f : l == 1 ? 0.6f : 0.35f), ph = l * 0.9f + t * (0.4f + l * 0.3f);
						float y = H / 2 + (an_wave[i] * 2.4f * H * 0.4f) * amp + sinf(i * 0.06f * (l + 1) + ph) * H * 0.07f * (0.4f + an_level * 3);
						if (i == 0) cairo_move_to(c, x, y); else cairo_line_to(c, x, y); }
					cairo_stroke(c); } }
		} else if (mode == 7) {                                         /* Spikes: a ring of neon needles, one per band, trailing off */
			static bool init7; if (!init7) { cairo_set_source_rgb(c, 0, 0, 0); cairo_paint(c); init7 = true; }
			cairo_set_source_rgba(c, 0, 0, 0, 0.28); cairo_paint(c); cairo_set_line_width(c, 2); cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
			float cx = W / 2.0f, cy = H / 2.0f, r0 = 22 + an_bass * 14;
			for (int b = 0; b < 64; b++) { float a = b / 64.0f * 2 * (float)M_PI + t * 0.25f, len = 6 + bands[b] * 70, rr, gg, bb; hsv(b / 64.0f + t * 0.05f, 0.85f, 1, &rr, &gg, &bb);
				cairo_set_source_rgb(c, rr, gg, bb); cairo_move_to(c, cx + cosf(a) * r0, cy + sinf(a) * r0); cairo_line_to(c, cx + cosf(a) * (r0 + len), cy + sinf(a) * (r0 + len)); cairo_stroke(c); }
		} else if (mode == 8) {                                         /* Battery: concentric energy rings that charge with the music */
			for (int k = 0; k < 8; k++) { float rad = 14 + k * 11, e = bands[k * 8 + 2] * 0.7f + bands[k * 8 + 5] * 0.3f, rr, gg, bb; hsv(0.33f - e * 0.33f, 0.9f, 1, &rr, &gg, &bb);
				cairo_set_line_width(c, 6); cairo_set_source_rgba(c, 1, 1, 1, 0.08); cairo_arc(c, W / 2.0, H / 2.0, rad, 0, 2 * M_PI); cairo_stroke(c);
				cairo_set_source_rgb(c, rr, gg, bb); cairo_arc(c, W / 2.0, H / 2.0, rad, -M_PI / 2, -M_PI / 2 + e * 2 * M_PI * (0.15 + 0.85)); cairo_stroke(c); }
		} else if (mode == 5) {                                         /* Particles: sparks thrown out of the centre by the beat */
			static struct part ps[360]; static float last_bass; static bool init;
			if (!init) { memset(ps, 0, sizeof ps); init = true; }
			int spawn = (int)(an_bass * 14 + (an_bass - last_bass > 0.08f ? 18 : 0)); last_bass = an_bass;
			for (int i = 0; i < 360 && spawn > 0; i++) if (ps[i].life <= 0) { float a = (float)rand() / RAND_MAX * 2 * (float)M_PI, sp = 40 + (float)rand() / RAND_MAX * (60 + an_level * 200); ps[i] = (struct part){ W / 2.0f, H / 2.0f, cosf(a) * sp, sinf(a) * sp, 1, fmodf(t * 0.1f + (float)rand() / RAND_MAX * 0.2f, 1) }; spawn--; }
			cairo_set_source_rgba(c, 0, 0, 0, 1); cairo_paint(c);
			for (int i = 0; i < 360; i++) if (ps[i].life > 0) { ps[i].x += ps[i].vx * 0.033f; ps[i].y += ps[i].vy * 0.033f; ps[i].vx *= 0.985f; ps[i].vy *= 0.985f; ps[i].life -= 0.016f; float rr, gg, bb; hsv(ps[i].hue, 0.7f, 1, &rr, &gg, &bb);
				cairo_set_source_rgba(c, rr, gg, bb, fmaxf(0, ps[i].life)); cairo_arc(c, ps[i].x, ps[i].y, 1.2 + ps[i].life * 2.4 + an_level * 3, 0, 2 * M_PI); cairo_fill(c); }
		}
	}
	cairo_destroy(c);
}
static bool vis_tick(void) {                                            /* pull what the audio branch collected, analyse it and draw the next frame */
	if (!wavesink) return false; GstSample *sm; bool got = false;
	while ((sm = gst_app_sink_try_pull_sample(GST_APP_SINK(wavesink), 0))) {
		GstBuffer *b = gst_sample_get_buffer(sm); GstMapInfo mi; if (b && gst_buffer_map(b, &mi, GST_MAP_READ)) { const float *f = (const float *)mi.data; for (gsize i = 0; i < mi.size / 4; i++) { wring[wpos] = f[i]; wpos = (wpos + 1) & 4095; } gst_buffer_unmap(b, &mi); got = true; }
		gst_sample_unref(sm);
	}
	analyse(); vis_render(vis_mode); return true || got;
}
static bool pull_from(GstElement *sink) {
	bool got = false; GstSample *sm;
	while (sink && (sm = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 0))) {
		GstCaps *c = gst_sample_get_caps(sm); GstVideoInfo vi; GstBuffer *b = gst_sample_get_buffer(sm); GstMapInfo mi;
		if (getenv("WAYHORN_WMP_DEBUG")) fprintf(stderr, "sample from %s\n", sink == vsink ? "video" : "vis");
		if (c && b && gst_video_info_from_caps(&vi, c) && gst_buffer_map(b, &mi, GST_MAP_READ)) {
			int w = GST_VIDEO_INFO_WIDTH(&vi), h = GST_VIDEO_INFO_HEIGHT(&vi), st = GST_VIDEO_INFO_PLANE_STRIDE(&vi, 0);
			if (!vframe || vw != w || vh != h) { if (vframe) cairo_surface_destroy(vframe); vframe = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h); vw = w; vh = h; }
			unsigned char *dst = cairo_image_surface_get_data(vframe); int ds = cairo_image_surface_get_stride(vframe);
			cairo_surface_flush(vframe);
			for (int y = 0; y < h && (size_t)(y * st + w * 4) <= mi.size; y++) memcpy(dst + y * ds, mi.data + y * st, (size_t)w * 4);
			cairo_surface_mark_dirty(vframe); gst_buffer_unmap(b, &mi); got = true;
		}
		gst_sample_unref(sm);
	}
	return got;
}
static bool pull_frames(void) { bool g = pull_from(vsink); if (!stream_video && pull_from(vissink)) g = true; return g; }
static void player_poll(void) {
	if (!bus) return;
	if (getenv("WAYHORN_WMP_DEBUG") && is_playing) { fprintf(stderr, "dbg vissink=%p nv=%d\n", (void *)vissink, stream_video); }
	GstMessage *m;
	while ((m = gst_bus_pop(bus))) {
		if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_EOS) next_track(1);
		else if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_ERROR) {
			GError *e; gst_message_parse_error(m, &e, NULL); fprintf(stderr, "wayhorn-wmp: %s\n", e->message); g_error_free(e);
			if (playing_yt >= 0 && live_ok && !want_video) { live_ok = false; int yi = playing_yt; play_idx(YT_BASE + yi); }   /* retry through the cache */
			else next_track(1);
		}
		gst_message_unref(m);
	}
	if (is_playing && !is_paused && pipe_) {
		int nv = 0; g_object_get(pipe_, "n-video", &nv, NULL);
		if (nv > 0 && !stream_video) { stream_video = true; if (tab != 0 && !fs_on) tab = 0; }
		if (pending_seek_ns > 0) { gint64 pp; if (gst_element_query_position(pipe_, GST_FORMAT_TIME, &pp) && pp >= 0) { gst_element_seek_simple(pipe_, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT, pending_seek_ns); pending_seek_ns = 0; } }
	}
	if (is_playing && !is_paused) {
		gint64 p = 0, d = 0;
		if (gst_element_query_position(pipe_, GST_FORMAT_TIME, &p)) pos_ns = p;
		if (gst_element_query_duration(pipe_, GST_FORMAT_TIME, &d) && d > 0) dur_ns = d;
	}
}

/* ---------- library (SQLite cache + TagLib scanner) ---------- */
static char *dupn(const char *s) { return strdup(s && *s ? s : ""); }

static __thread sqlite3 *tdb; static __thread sqlite3_stmt *st_up;
static char *music_dir(void) {
	const char *h = getenv("HOME"), *xm = getenv("XDG_MUSIC_DIR"); char d[1024];
	if (xm && *xm) snprintf(d, sizeof d, "%s", xm); else snprintf(d, sizeof d, "%s/Music", h ? h : ".");
	return strdup(d);
}
static sqlite3 *db_open(void) {
	const char *h = getenv("HOME"), *xd = getenv("XDG_DATA_HOME"); char d[1024], f[1100];
	if (xd && *xd) snprintf(d, sizeof d, "%s/wayhorn/wmp", xd); else snprintf(d, sizeof d, "%s/.local/share/wayhorn/wmp", h ? h : ".");
	mkdir_p(d);
	snprintf(f, sizeof f, "%s/library.db", d);
	sqlite3 *db; if (sqlite3_open(f, &db) != SQLITE_OK) return NULL;
	sqlite3_busy_timeout(db, 3000);
	{ sqlite3_stmt *uv; int ver = 0; if (sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &uv, NULL) == SQLITE_OK) { if (sqlite3_step(uv) == SQLITE_ROW) ver = sqlite3_column_int(uv, 0); sqlite3_finalize(uv); }
	  if (ver < 2) { sqlite3_exec(db, "DROP TABLE IF EXISTS tracks", NULL, NULL, NULL); sqlite3_exec(db, "PRAGMA user_version=2", NULL, NULL, NULL); } }          /* the cache is rebuilt when its layout changes */
	sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS tracks(path TEXT PRIMARY KEY, mtime INTEGER, title TEXT, artist TEXT, album TEXT, genre TEXT, year INTEGER, no INTEGER, len INTEGER, rating INTEGER DEFAULT 0, added INTEGER, video INTEGER DEFAULT 0)", NULL, NULL, NULL);
	return db;
}
static struct track *new_slot(void) {         /* trk[] never moves: the UI reads it while the scanner appends */
	if (!trk) trk = calloc(cap_trk = 1 << 20, sizeof *trk);
	return n_trk < cap_trk ? &trk[n_trk] : NULL;
}
static void lib_load(void) {                      /* the cached library shows at once, the scanner then only looks at what changed */
	path_idx = g_hash_table_new(g_str_hash, g_str_equal);
	sqlite3 *db = db_open(); if (!db) return;
	sqlite3_stmt *q; if (sqlite3_prepare_v2(db, "SELECT path,mtime,title,artist,album,genre,year,no,len,rating,added,video FROM tracks", -1, &q, NULL) == SQLITE_OK) {
		while (sqlite3_step(q) == SQLITE_ROW) {
			struct track *t = new_slot(); if (!t) break;
			*t = (struct track){ .path = strdup((const char *)sqlite3_column_text(q, 0)), .mtime = sqlite3_column_int64(q, 1),
				.title = dupn((const char *)sqlite3_column_text(q, 2)), .artist = dupn((const char *)sqlite3_column_text(q, 3)),
				.album = dupn((const char *)sqlite3_column_text(q, 4)), .genre = dupn((const char *)sqlite3_column_text(q, 5)),
				.year = sqlite3_column_int(q, 6), .no = sqlite3_column_int(q, 7), .len = sqlite3_column_int(q, 8), .rating = sqlite3_column_int(q, 9), .added = sqlite3_column_int64(q, 10), .video = sqlite3_column_int(q, 11) != 0 };
			g_hash_table_insert(path_idx, t->path, GINT_TO_POINTER(++n_trk));
		}
		sqlite3_finalize(q);
	}
	sqlite3_close(db);
}
static void rating_save(const char *path, int r) {
	sqlite3 *db = db_open(); if (!db) return; sqlite3_stmt *q;
	if (sqlite3_prepare_v2(db, "UPDATE tracks SET rating=? WHERE path=?", -1, &q, NULL) == SQLITE_OK) { sqlite3_bind_int(q, 1, r); sqlite3_bind_text(q, 2, path, -1, SQLITE_STATIC); sqlite3_step(q); sqlite3_finalize(q); }
	sqlite3_close(db);
}
static void db_save(const struct track *t) {
	if (!tdb) { tdb = db_open(); if (!tdb) return; sqlite3_prepare_v2(tdb, "INSERT OR REPLACE INTO tracks VALUES(?,?,?,?,?,?,?,?,?,?,?,?)", -1, &st_up, NULL); sqlite3_exec(tdb, "BEGIN", NULL, NULL, NULL); }
	sqlite3_bind_text(st_up, 1, t->path, -1, SQLITE_STATIC); sqlite3_bind_int64(st_up, 2, t->mtime); sqlite3_bind_text(st_up, 3, t->title, -1, SQLITE_STATIC);
	sqlite3_bind_text(st_up, 4, t->artist, -1, SQLITE_STATIC); sqlite3_bind_text(st_up, 5, t->album, -1, SQLITE_STATIC); sqlite3_bind_text(st_up, 6, t->genre, -1, SQLITE_STATIC);
	sqlite3_bind_int(st_up, 7, t->year); sqlite3_bind_int(st_up, 8, t->no); sqlite3_bind_int(st_up, 9, t->len); sqlite3_bind_int(st_up, 10, t->rating); sqlite3_bind_int64(st_up, 11, t->added); sqlite3_bind_int(st_up, 12, t->video);
	if (sqlite3_step(st_up) != SQLITE_DONE) fprintf(stderr, "wayhorn-wmp: db: %s\n", sqlite3_errmsg(tdb)); sqlite3_reset(st_up);
}
static void db_commit(void) { if (tdb) { sqlite3_exec(tdb, "COMMIT; BEGIN", NULL, NULL, NULL); } }
static void db_close(void) { if (tdb) { sqlite3_exec(tdb, "COMMIT", NULL, NULL, NULL); sqlite3_finalize(st_up); sqlite3_close(tdb); tdb = NULL; st_up = NULL; } }
static bool *seen;
static int media_kind(const char *n) {            /* 1 audio, 2 video, 0 neither */
	const char *e = strrchr(n, '.'); if (!e) return 0;
	static const char *au[] = { ".mp3", ".flac", ".ogg", ".opus", ".m4a", ".wav", ".wma", ".aac", ".oga", NULL };
	static const char *vi[] = { ".mp4", ".mkv", ".webm", ".avi", ".mov", ".m4v", ".wmv", ".flv", ".mpg", ".mpeg", ".ogv", ".ts", NULL };
	for (int i = 0; au[i]; i++) if (!strcasecmp(e, au[i])) return 1;
	for (int i = 0; vi[i]; i++) if (!strcasecmp(e, vi[i])) return 2;
	return 0;
}
static void store_track(struct track tr, int at) {
	db_save(&tr);
	pthread_mutex_lock(&lib_mx);
	if (at >= 0) { free(trk[at].path); free(trk[at].title); free(trk[at].artist); free(trk[at].album); free(trk[at].genre); trk[at] = tr; g_hash_table_insert(path_idx, trk[at].path, GINT_TO_POINTER(at + 1)); if (seen) seen[at] = true; }
	else { struct track *slot = new_slot(); if (slot) { *slot = tr; g_hash_table_insert(path_idx, slot->path, GINT_TO_POINTER(++n_trk)); if (seen) seen[n_trk - 1] = true; } }
	pthread_mutex_unlock(&lib_mx);
}
static void add_video(const char *path, time_t mt, int at) {   /* a video file: GStreamer's discoverer gives the length, the folder is the "album" */
	static __thread GstDiscoverer *disc; if (!disc) { disc = gst_discoverer_new(8 * GST_SECOND, NULL); if (!disc) return; }
	char *uri = g_filename_to_uri(path, NULL, NULL); if (!uri) return;
	GstDiscovererInfo *inf = gst_discoverer_discover_uri(disc, uri, NULL); g_free(uri);
	int len = 0; char *tt = NULL;
	if (inf) { len = (int)(gst_discoverer_info_get_duration(inf) / GST_SECOND); const GstTagList *tl = gst_discoverer_info_get_tags(inf); if (tl) gst_tag_list_get_string(tl, GST_TAG_TITLE, &tt); }
	const char *base = strrchr(path, '/'); base = base ? base + 1 : path;
	struct track tr = { .path = strdup(path), .mtime = mt, .added = at >= 0 ? trk[at].added : time(NULL), .rating = at >= 0 ? trk[at].rating : 0, .video = true, .len = len };
	char *d = strdup(base); char *dot = strrchr(d, '.'); if (dot) *dot = 0; tr.title = tt && *tt ? strdup(tt) : d; if (tr.title != d) free(d);
	char dir[600]; snprintf(dir, sizeof dir, "%s", path); char *sl = strrchr(dir, '/'); if (sl) *sl = 0; const char *fold = strrchr(dir, '/'); fold = fold ? fold + 1 : dir;
	tr.artist = strdup(""); tr.album = strdup(fold); tr.genre = strdup("");
	g_free(tt); if (inf) g_object_unref(inf);
	store_track(tr, at);
}
static void add_track(const char *path, time_t mt) {
	pthread_mutex_lock(&lib_mx);
	gpointer v = g_hash_table_lookup(path_idx, path); int at = GPOINTER_TO_INT(v) - 1;
	if (at >= 0 && trk[at].mtime == mt) { if (seen) seen[at] = true; pthread_mutex_unlock(&lib_mx); return; }
	pthread_mutex_unlock(&lib_mx);
	if (media_kind(path) == 2) { add_video(path, mt, at); return; }
	TagLib_File *f = taglib_file_new(path);
	if (!f) return;
	if (!taglib_file_is_valid(f)) { taglib_file_free(f); return; }
	TagLib_Tag *t = taglib_file_tag(f);
	const TagLib_AudioProperties *ap = taglib_file_audioproperties(f);
	struct track tr = { .path = strdup(path), .mtime = mt, .added = at >= 0 ? trk[at].added : time(NULL), .rating = at >= 0 ? trk[at].rating : 0 };
	const char *base = strrchr(path, '/'); base = base ? base + 1 : path;
	tr.title = dupn(t ? taglib_tag_title(t) : ""); tr.artist = dupn(t ? taglib_tag_artist(t) : "");
	tr.album = dupn(t ? taglib_tag_album(t) : ""); tr.genre = dupn(t ? taglib_tag_genre(t) : "");
	if (!tr.title[0]) { free(tr.title); char *d = strdup(base); char *dot = strrchr(d, '.'); if (dot) *dot = 0; tr.title = d; }
	if (!tr.artist[0]) { free(tr.artist); tr.artist = strdup("Unknown Artist"); }
	if (!tr.album[0]) { free(tr.album); tr.album = strdup("Unknown Album"); }
	tr.year = t ? (int)taglib_tag_year(t) : 0; tr.no = t ? (int)taglib_tag_track(t) : 0;
	tr.len = ap ? taglib_audioproperties_length(ap) : 0;
	taglib_tag_free_strings(); taglib_file_free(f);
	store_track(tr, at);
}
static void scan_dir(const char *dir, int depth) {
	DIR *d = opendir(dir); if (!d) return;
	struct dirent *e; int batch = 0;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[4096]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		struct stat st; if (stat(p, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) { if (depth < 8) scan_dir(p, depth + 1); }
		else if (media_kind(e->d_name)) { add_track(p, st.st_mtime); if (++batch % 25 == 0) { db_commit(); uint64_t one = 1; if (write(scan_fd, &one, 8)) {} } }
	}
	closedir(d);
}
static void prune_unseen(void) {                  /* files that were deleted since the last run; skipped while something plays (indexes must stay put) */
	if (is_playing) return;
	pthread_mutex_lock(&lib_mx);
	int j = 0;
	if (!tdb) { tdb = db_open(); if (tdb) { sqlite3_prepare_v2(tdb, "INSERT OR REPLACE INTO tracks VALUES(?,?,?,?,?,?,?,?,?,?,?,?)", -1, &st_up, NULL); sqlite3_exec(tdb, "BEGIN", NULL, NULL, NULL); } }
	sqlite3_stmt *del = NULL; if (tdb) sqlite3_prepare_v2(tdb, "DELETE FROM tracks WHERE path=?", -1, &del, NULL);
	for (int i = 0; i < n_trk; i++) {
		if (seen[i]) { if (i != j) trk[j] = trk[i]; j++; }
		else { if (del) { sqlite3_bind_text(del, 1, trk[i].path, -1, SQLITE_STATIC); sqlite3_step(del); sqlite3_reset(del); } free(trk[i].path); free(trk[i].title); free(trk[i].artist); free(trk[i].album); free(trk[i].genre); }
	}
	if (del) sqlite3_finalize(del);
	for (int i = j; i < n_trk; i++) memset(&trk[i], 0, sizeof trk[i]);
	n_trk = j;
	g_hash_table_remove_all(path_idx); for (int i = 0; i < n_trk; i++) g_hash_table_insert(path_idx, trk[i].path, GINT_TO_POINTER(i + 1));
	pthread_mutex_unlock(&lib_mx);
}
static void *rescan_thread(void *arg) {
	char *dir = arg; taglib_set_strings_unicode(1); scanning = true;
	scan_dir(dir, 0); free(dir); db_close(); scanning = false;
	uint64_t one = 1; if (write(scan_fd, &one, 8)) {}
	return NULL;
}
static void rescan_dir(const char *dir) { pthread_t th; if (scanning) return; if (pthread_create(&th, NULL, rescan_thread, strdup(dir)) == 0) pthread_detach(th); }
static void *scan_thread(void *arg) {
	(void)arg;
	taglib_set_strings_unicode(1);
	char *dir = music_dir();
	seen = calloc(1 << 20, sizeof *seen);
	scan_dir(dir, 0); free(dir);
	scanning = false;                                /* the deleted files are pruned on the UI thread, right before the view is rebuilt: */
	                                                 /* pruning here once left the list pointing at emptied tracks (path NULL, a crash in strcmp) */
	uint64_t one = 1; if (write(scan_fd, &one, 8)) {}
	return NULL;
}

/* ---------- list model ---------- */
static const char *grp_key(const struct track *t, char *buf, size_t n) {
	switch (view) {
	case V_ARTIST: case V_SONGS: return t->artist;
	case V_ALBUM: case V_VIDEO: return t->album;
	case V_GENRE: return t->genre[0] ? t->genre : "Unknown Genre";
	case V_YEAR: if (t->year) { snprintf(buf, n, "%d", t->year); return buf; } return "Unknown Year";
	case V_RATING: snprintf(buf, n, "%d stars", t->rating); return buf;
	default: { struct tm tm; localtime_r(&t->added, &tm); strftime(buf, n, "%B %Y", &tm); return buf; }
	}
}
static int cmp_view(const void *a, const void *b) {
	const struct track *x = &trk[*(const int *)a], *y = &trk[*(const int *)b];
	char b1[64], b2[64];
	if (view == V_RECENT) { if (x->added != y->added) return x->added < y->added ? 1 : -1; }
	else { int c = strcasecmp(grp_key(x, b1, sizeof b1), grp_key(y, b2, sizeof b2)); if (c) return c; }
	int c = strcasecmp(x->album, y->album); if (c) return c;
	if (x->no != y->no) return x->no - y->no;
	return strcasecmp(x->title, y->title);
}
static bool matches(const struct track *t) {
	if (view != V_PLAYLIST && (view == V_VIDEO) != t->video) return false;               /* Videos shows only videos, every other view only music */
	if (drill[0] && strcmp(view == V_ARTIST ? t->artist : t->album, drill)) return false;
	if (!search[0]) return true;
	return strcasestr(t->title, search) || strcasestr(t->artist, search) || strcasestr(t->album, search) || strcasestr(t->genre, search);
}
static void rebuild(void) {
	pthread_mutex_lock(&lib_mx);
	free(idx); free(blks); for (int i = 0; i < n_grps; i++) free(grps[i].name); free(grps);
	idx = malloc(sizeof(int) * (n_trk + 1 + (cur_pl >= 0 && cur_pl < n_pls ? pls[cur_pl].n : 0))); n_idx = 0;
	if (view == V_PLAYLIST && cur_pl >= 0 && cur_pl < n_pls) {               /* a playlist keeps its own order: one group, one block */
		struct plist *pp = &pls[cur_pl];
		for (int i = 0; i < pp->n; i++) if (matches(&trk[pp->tr[i]])) idx[n_idx++] = pp->tr[i];
		blks = calloc(2, sizeof *blks); grps = calloc(2, sizeof *grps); n_blks = n_grps = 0;
		for (int i = 0; i < n_tiles; i++) { free(tiles[i].name); free(tiles[i].sub); } free(tiles); tiles = NULL; n_tiles = 0;
		if (n_idx) { grps[0] = (struct grp){ strdup(pp->name), 0, 1, 6 }; n_grps = 1; blks[0] = (struct blk){ 0, n_idx, 30, fmax(ART + 8, n_idx * ROW_H + 8) }; n_blks = 1; total_h = 30 + blks[0].h + 20; } else total_h = 40;
		pthread_mutex_unlock(&lib_mx); return;
	}
	for (int i = 0; i < n_trk; i++) if (matches(&trk[i])) idx[n_idx++] = i;
	qsort(idx, n_idx, sizeof(int), cmp_view);
	for (int i = 0; i < n_tiles; i++) { free(tiles[i].name); free(tiles[i].sub); } free(tiles); tiles = NULL; n_tiles = 0;
	blks = calloc(n_idx + 1, sizeof *blks); grps = calloc(n_idx + 1, sizeof *grps); n_blks = n_grps = 0;
	if (tile_mode()) {                                           /* Artist and Album are tile grids: one tile per distinct name */
		tiles = calloc(n_idx + 1, sizeof *tiles);
		for (int i = 0; i < n_idx; i++) {
			const struct track *t = &trk[idx[i]]; const char *k = view == V_ARTIST ? t->artist : t->album;
			if (n_tiles && !strcasecmp(tiles[n_tiles - 1].name, k)) { tiles[n_tiles - 1].count++; tiles[n_tiles - 1].secs += t->len; continue; }
			tiles[n_tiles++] = (struct tile){ strdup(k), strdup(view == V_ARTIST ? "" : t->artist), 1, t->len, idx[i] };
		}
		int cols = tile_cols();
		total_h = ((n_tiles + cols - 1) / cols) * (TILE_H + 12) + 24;
		pthread_mutex_unlock(&lib_mx);
		double vis = G.h - LIST_Y - TR_H; if (scroll_y > total_h - vis) scroll_y = fmax(0, total_h - vis);
		return;
	}
	double y = 2; char b1[64], b2[64];
	for (int i = 0; i < n_idx;) {
		const struct track *t = &trk[idx[i]];
		const char *k = grp_key(t, b1, sizeof b1);
		struct grp *g = &grps[n_grps++]; g->name = strdup(k); g->blk0 = n_blks; g->y = y; y += 19;
		while (i < n_idx && !strcasecmp(grp_key(&trk[idx[i]], b2, sizeof b2), k)) {
			int j = i; while (j < n_idx && !strcasecmp(grp_key(&trk[idx[j]], b2, sizeof b2), k) && !strcmp(trk[idx[j]].album, trk[idx[i]].album)) j++;
			struct blk *b = &blks[n_blks++]; b->first = i; b->n = j - i; b->y = y;
			b->h = fmax(ART + 8, b->n * ROW_H + 8); y += b->h + 6; g->nblk++; i = j;
		}
		y += 8;
	}
	total_h = y;
	pthread_mutex_unlock(&lib_mx);
	double vis = G.h - LIST_Y - TR_H; if (scroll_y > total_h - vis) scroll_y = fmax(0, total_h - vis);
	if (sel >= n_idx) sel = -1;
}
static void queue_from_yt(int start) {
	free(queue); queue = malloc(sizeof(int) * (n_yt + 1)); n_queue = n_yt;
	for (int i = 0; i < n_yt; i++) queue[i] = YT_BASE + i;
	q_pos = start; play_idx(queue[start]);
}
static void queue_from_view(int start_row) {
	free(queue); queue = malloc(sizeof(int) * (n_idx + 1)); n_queue = n_idx;
	for (int i = 0; i < n_idx; i++) queue[i] = idx[i];
	q_pos = start_row; play_idx(queue[start_row]);
}

/* ---------- art ---------- */
static cairo_surface_t *png(const char *dir, const char *name) {
	static struct { char key[64]; cairo_surface_t *s; } cache[160]; static int nc;
	char key[64]; snprintf(key, sizeof key, "%s/%s", dir, name);
	for (int i = 0; i < nc; i++) if (!strcmp(cache[i].key, key)) return cache[i].s;
	char p[900]; snprintf(p, sizeof p, "%s/wmp/%s/%s.png", ui_assets_dir(), dir, name);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (nc < 160) { snprintf(cache[nc].key, sizeof cache[nc].key, "%s", key); cache[nc++].s = s; }
	return s;
}
static void blit(cairo_t *cr, cairo_surface_t *s, double x, double y) {
	if (!s) return; cairo_set_source_surface(cr, s, floor(x), floor(y)); cairo_paint(cr);
}
static void blit_c(cairo_t *cr, cairo_surface_t *s, double cx, double cy) {
	if (!s) return; blit(cr, s, cx - cairo_image_surface_get_width(s) / 2.0, cy - cairo_image_surface_get_height(s) / 2.0);
}
/* album art: folder.jpg/cover.jpg beside the files; the WMP placeholder otherwise */
static cairo_surface_t *folder_art(const char *path) {
	static struct { char dir[512]; cairo_surface_t *s; } cache[64]; static int nc;
	char dir[512]; snprintf(dir, sizeof dir, "%s", path); char *sl = strrchr(dir, '/'); if (sl) *sl = 0;
	for (int i = 0; i < nc; i++) if (!strcmp(cache[i].dir, dir)) return cache[i].s;
	cairo_surface_t *out = NULL;
	static const char *names[] = { "folder.jpg", "cover.jpg", "Folder.jpg", "Cover.jpg", "folder.png", "cover.png", "front.jpg", NULL };
	for (int i = 0; names[i] && !out; i++) {
		char p[600]; snprintf(p, sizeof p, "%s/%s", dir, names[i]);
		GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_size(p, ART, ART, NULL);
		if (!pb) continue;
		int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), ch = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
		const guchar *src = gdk_pixbuf_get_pixels(pb);
		out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
		uint32_t *dst = (uint32_t *)cairo_image_surface_get_data(out); int ds = cairo_image_surface_get_stride(out) / 4;
		for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
			const guchar *s = src + y * rs + x * ch; dst[y * ds + x] = 0xff000000u | (s[0] << 16) | (s[1] << 8) | s[2];
		}
		cairo_surface_mark_dirty(out); g_object_unref(pb);
	}
	if (nc < 64) { snprintf(cache[nc].dir, sizeof cache[nc].dir, "%s", dir); cache[nc++].s = out; }
	return out;
}

/* covers inside the files (tags of mp3/flac/m4a/wma/opus): ffmpeg pulls the picture out into a cache folder, one background job per album */
static void art_dir(char *out, size_t n);
static cairo_surface_t *load_cover(const char *file);
static void thumb_path(const char *id, char *out, size_t n) { char d[900]; art_dir(d, sizeof d); snprintf(out, n, "%s/yt-%s.jpg", d, id); }
static void thumb_done(int idx) {
	if (idx < 0 || idx >= n_yt) return; char f[1000]; thumb_path(yt[idx].id, f, sizeof f); yt[idx].tstate = 2;
	if (access(f, R_OK) == 0) yt[idx].thumb = load_cover(f);
}
static cairo_surface_t *yt_thumb(int i) {
	struct yt *y = &yt[i]; if (y->thumb || y->tstate == 2) return y->thumb;
	char f[1000]; thumb_path(y->id, f, sizeof f); if (access(f, R_OK) == 0) { thumb_done(i); return y->thumb; }
	if (y->tstate == 1) return NULL; int busy = 0; for (int k = 0; k < 8; k++) busy += procs[k].used && procs[k].kind == P_THUMB; if (busy >= 3) return NULL;
	char d[900]; art_dir(d, sizeof d); mkdir_p(d); char url[200]; snprintf(url, sizeof url, "https://i.ytimg.com/vi/%s/mqdefault.jpg", y->id);
	char *argv[] = { "curl", "-s", "-m", "15", "-o", f, url, NULL }; spawn_merge_err = false; if (spawn(P_THUMB, i, argv)) y->tstate = 1; return NULL;
}
struct eart { char path[600]; cairo_surface_t *s; bool pending, done; char key[40]; };
static struct eart earts[256]; static int n_earts;
static void art_dir(char *out, size_t n) { const char *h = getenv("HOME"), *xc = getenv("XDG_CACHE_HOME"); if (xc && *xc) snprintf(out, n, "%s/wayhorn/wmp/art", xc); else snprintf(out, n, "%s/.cache/wayhorn/wmp/art", h ? h : "."); }
static cairo_surface_t *load_cover(const char *file) {
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_size(file, ART, ART, NULL); if (!pb) return NULL;
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), ch = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb); const guchar *src = gdk_pixbuf_get_pixels(pb);
	cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); uint32_t *dst = (uint32_t *)cairo_image_surface_get_data(out); int ds = cairo_image_surface_get_stride(out) / 4;
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { const guchar *p = src + y * rs + x * ch; dst[y * ds + x] = 0xff000000u | (p[0] << 16) | (p[1] << 8) | p[2]; }
	cairo_surface_mark_dirty(out); g_object_unref(pb); return out;
}
static struct eart *eart_get(const char *path) {
	for (int i = 0; i < n_earts; i++) if (!strcmp(earts[i].path, path)) return &earts[i];
	if (n_earts >= 256) return NULL; struct eart *e = &earts[n_earts++]; memset(e, 0, sizeof *e); snprintf(e->path, sizeof e->path, "%s", path);
	char *k = g_compute_checksum_for_string(G_CHECKSUM_MD5, path, -1); snprintf(e->key, sizeof e->key, "%s", k); g_free(k); return e;
}
static void eart_finish(struct eart *e) {
	char d[900], f[1000]; art_dir(d, sizeof d); snprintf(f, sizeof f, "%s/%s.jpg", d, e->key); e->pending = false; e->done = true;
	if (access(f, R_OK) == 0) e->s = load_cover(f); else { snprintf(f, sizeof f, "%s/%s.none", d, e->key); FILE *m = fopen(f, "w"); if (m) fclose(m); }
}
static void art_done(int idx) { if (idx >= 0 && idx < n_earts) eart_finish(&earts[idx]); }
static cairo_surface_t *embedded_art(const char *path) {
	struct eart *e = eart_get(path); if (!e) return NULL; if (e->s || e->done) return e->s; if (e->pending) return NULL;
	char d[900], f[1000]; art_dir(d, sizeof d); snprintf(f, sizeof f, "%s/%s.jpg", d, e->key);
	if (access(f, R_OK) == 0) { eart_finish(e); return e->s; }
	snprintf(f, sizeof f, "%s/%s.none", d, e->key); if (access(f, R_OK) == 0) { e->done = true; return NULL; }
	int busy = 0; for (int i = 0; i < n_earts; i++) busy += earts[i].pending; if (busy >= 2) return NULL;
	mkdir_p(d); snprintf(f, sizeof f, "%s/%s.jpg", d, e->key);
	char *argv[] = { "ffmpeg", "-y", "-v", "error", "-i", (char *)path, "-an", "-frames:v", "1", "-vf", "scale='min(220,iw)':-2", f, NULL };
	spawn_merge_err = false; if (spawn(P_ART, (int)(e - earts), argv)) e->pending = true; return NULL;
}
static cairo_surface_t *album_art(const char *path) { if (!path) return NULL; cairo_surface_t *s = folder_art(path); return s ? s : embedded_art(path); }

/* ---------- drawing ---------- */
static const char *F = "Segoe UI 9";
static void col(cairo_t *cr, int r, int g, int b, double a) { cairo_set_source_rgba(cr, r / 255., g / 255., b / 255., a); }
static void rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_path(cr); cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 1.5 * M_PI); cairo_close_path(cr);
}
static void text(cairo_t *cr, const char *t, double x, double y, double w, int al, int r, int g, int b) {
	ui_text(cr, F, t ? t : "", x, y, w, al, r / 255., g / 255., b / 255., 1, false);
}
static const double tab_cx[6] = { 161, 278, 378, 478, 579, 735 };
static double tab_shift(void) { return floor((G.w - 886) / 2.0); }                     /* WMP11 keeps its tab group centred in the window (measured on the VM maximised and not) */
static struct rect tab_rect(int i) { double w = i == 5 ? 112 : 98; return (struct rect){ tab_cx[i] + tab_shift() - w / 2, 3, w, 32 }; }
static int crumb_right(void) { return libw(); }
static struct rect search_rect(void) { return (struct rect){ crumb_right() - 271, CRUMB_Y + 3, 236, 23 }; }
static struct rect arrow_btn(void) { return (struct rect){ crumb_right() - 34, CRUMB_Y + 2, 31, 25 }; }
static struct rect view_btn(int i) { return (struct rect){ crumb_right() - (tab == 2 ? 70 : 352) + i * 36, CRUMB_Y + 3, 36, 23 }; }
static struct rect add_rect(void) { return (struct rect){ G.w - 400, CRUMB_Y + 3, 118, 23 }; }
static struct rect video_rect(void) { return (struct rect){ G.w - 652, CRUMB_Y + 3, 118, 23 }; }
static struct rect liked_rect(void) { return (struct rect){ G.w - 526, CRUMB_Y + 3, 118, 23 }; }
static char *sbuf(void) { return tab == 5 ? yq : search; }

static const unsigned char nav_rows[36][3] = {{122,130,149},{98,108,136},{97,107,135},{96,106,133},{94,104,130},{92,102,127},{90,99,124},{87,96,120},{84,93,116},{81,90,112},{78,87,107},{74,83,103},{71,80,98},{68,76,93},{65,73,89},{63,71,86},{57,63,77},{21,21,22},{17,17,17},{18,18,18},{18,18,18},{18,18,18},{18,18,18},{18,18,18},{18,18,18},{18,18,22},{18,19,29},{18,23,39},{24,30,49},{31,39,63},{41,49,77},{49,59,91},{57,66,103},{60,71,111},{100,108,137},{34,34,34}};
static const unsigned char tab_rows[32][3] = {{117,125,149},{0,0,0},{70,92,133},{117,155,225},{113,151,223},{110,147,218},{108,143,214},{104,140,211},{101,134,206},{98,131,203},{96,128,200},{93,122,195},{91,119,192},{89,116,189},{25,58,157},{24,56,158},{24,56,157},{24,56,159},{26,57,162},{27,61,167},{29,68,173},{36,71,178},{27,62,155},{40,82,189},{35,87,193},{36,99,197},{38,118,204},{36,134,204},{41,150,213},{45,165,214},{51,176,221},{33,109,130}};

/* the navigation bar, from the real WMP11: its row-by-row colours were sampled off the VM, the orbs and the flag are cut from it */
/* a hovered / pressed tab (measured on the VM): a glass plate with a lighter top half, a dark band, a thin rule and a blue glow below, the small arrow under the label */
static void tab_plate(cairo_t *cr, struct rect r, bool down) {
	static const unsigned char hot[32][3] = {{0,0,0}, {191,196,205}, {145,152,169}, {140,147,164}, {134,142,160}, {128,137,156}, {121,130,149}, {115,123,141}, {107,117,137}, {100,110,129}, {93,105,125}, {88,99,118}, {80,91,114}, {49,56,68}, {20,29,44}, {22,32,48}, {23,33,50}, {22,34,52}, {21,35,55}, {21,36,58}, {93,103,118}, {2,4,7}, {56,72,99}, {26,47,88}, {29,53,97}, {36,62,108}, {50,76,128}, {51,83,138}, {57,93,154}, {59,98,161}, {110,156,203}, {0,0,0}};
	static const unsigned char dn[32][3] = {{0,0,0}, {56,58,65}, {83,87,96}, {80,84,92}, {77,80,90}, {72,77,88}, {66,73,85}, {62,68,79}, {58,64,74}, {52,61,74}, {48,56,71}, {45,54,69}, {40,48,64}, {14,21,35}, {13,22,36}, {13,23,38}, {13,25,41}, {13,26,44}, {13,27,47}, {13,28,49}, {10,19,34}, {2,4,7}, {56,72,99}, {26,47,88}, {29,53,97}, {36,62,108}, {50,76,128}, {51,83,138}, {57,93,154}, {59,98,161}, {110,156,203}, {0,0,0}};
	const unsigned char (*t)[3] = down ? dn : hot;
	cairo_save(cr); rrect(cr, r.x, r.y, r.w, r.h, 3); cairo_clip(cr);
	for (int k = 0; k < 32; k++) { col(cr, t[k][0], t[k][1], t[k][2], 1); cairo_rectangle(cr, r.x, r.y + k, r.w, 1); cairo_fill(cr); }
	cairo_restore(cr);
	cairo_save(cr); cairo_rectangle(cr, r.x, r.y, r.w, 21); cairo_clip(cr); rrect(cr, r.x + 1.5, r.y + 1.5, r.w - 3, r.h - 3, 2.5); col(cr, 255, 255, 255, down ? 0.12 : 0.38); cairo_set_line_width(cr, 1); cairo_stroke(cr); cairo_restore(cr);
	cairo_save(cr); cairo_rectangle(cr, r.x, r.y + 21, r.w, 11); cairo_clip(cr); rrect(cr, r.x + 1.5, r.y + 1.5, r.w - 3, r.h - 3, 2.5); col(cr, 255, 255, 255, 0.12); cairo_stroke(cr); cairo_restore(cr);
	rrect(cr, r.x + .5, r.y + .5, r.w - 1, r.h - 1, 3); col(cr, 0, 0, 0, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	rrect(cr, r.x - .5, r.y - .5, r.w + 1, r.h + 1, 4); col(cr, 255, 255, 255, 0.13); cairo_stroke(cr);
	cairo_move_to(cr, r.x + r.w / 2 - 3, r.y + 26); cairo_rel_line_to(cr, 6, 0); cairo_rel_line_to(cr, -3, 3); cairo_close_path(cr); col(cr, 255, 255, 255, 1); cairo_fill(cr);
}
static void draw_nav(cairo_t *cr) {
	for (int y = 0; y < NAV_H; y++) { cairo_set_source_rgb(cr, nav_rows[y][0] / 255., nav_rows[y][1] / 255., nav_rows[y][2] / 255.); cairo_rectangle(cr, 0, y, G.w, 1); cairo_fill(cr); }
	cairo_surface_t *bk = png("vm", "nav_back"), *fw = png("vm", "nav_fwd");
	bool can_back = tab != 1 || drill[0] || view == V_PLAYLIST;
	if (can_back && bk) { cairo_surface_t *bs = hover == 400 ? png("vm", btn_dn == 400 ? "nav_back_d" : "nav_back_h") : NULL; blit_c(cr, bs ? bs : bk, 23, 17); }
	else if (fw) { cairo_save(cr); cairo_translate(cr, 23, 17); cairo_scale(cr, -1, 1); blit_c(cr, fw, 0, 0); cairo_restore(cr); }       /* disabled back: the grey orb, mirrored */
	if (fwd_tab >= 0) { cairo_surface_t *fo = png("vm", hover == 401 ? (btn_dn == 401 ? "nav_fwd_d" : "nav_fwd_h") : "nav_fwd_on"); if (fo) blit_c(cr, fo, 51, 17); else if (fw) blit_c(cr, fw, 51, 17); }
	else if (fw) blit_c(cr, fw, 51, 17);
	for (int i = 0; i < 6; i++) {
		struct rect r = tab_rect(i);
		if (i == tab) {
			cairo_save(cr); rrect(cr, r.x + .5, r.y + .5, r.w - 1, r.h - 1, 3); cairo_clip(cr);
			for (int y = 0; y < 32; y++) { cairo_set_source_rgb(cr, tab_rows[y][0] / 255., tab_rows[y][1] / 255., tab_rows[y][2] / 255.); cairo_rectangle(cr, r.x, r.y + y, r.w, 1); cairo_fill(cr); }
			cairo_restore(cr);
			rrect(cr, r.x - .5, r.y - .5, r.w + 1, r.h + 1, 4); cairo_set_source_rgba(cr, 0.19, 0.19, 0.2, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			rrect(cr, r.x + .5, r.y + .5, r.w - 1, r.h - 1, 3); cairo_set_source_rgba(cr, 0, 0, 0, 1); cairo_stroke(cr);
			cairo_move_to(cr, r.x + r.w / 2 - 3, r.y + 26); cairo_rel_line_to(cr, 6, 0); cairo_rel_line_to(cr, -3, 3); cairo_close_path(cr); col(cr, 255, 255, 255, 1); cairo_fill(cr);
		} else if (hover == 100 + i) tab_plate(cr, r, btn_dn == 100 + i);
		text(cr, tab_names[i], r.x + (i == 5 ? 4 : 0), r.y + 6, r.w - (i == 5 ? 4 : 0), 1, 255, 255, 255);
	}
	col(cr, 36, 39, 45, 1); cairo_rectangle(cr, 220 + tab_shift(), 6, 1, 26); cairo_fill(cr); cairo_rectangle(cr, 636 + tab_shift(), 6, 1, 26); cairo_fill(cr);
	blit(cr, png("vm", "flag"), 641 + tab_shift(), 3);
}

static void tri_right(cairo_t *cr, double x, double y) { cairo_move_to(cr, x, y); cairo_rel_line_to(cr, 0, 9); cairo_rel_line_to(cr, 5, -4.5); cairo_close_path(cr); col(cr, 20, 20, 20, 1); cairo_fill(cr); }
static void tri_down(cairo_t *cr, double x, double y, int r, int g, int b) { cairo_move_to(cr, x, y); cairo_rel_line_to(cr, 7, 0); cairo_rel_line_to(cr, -3.5, 4); cairo_close_path(cr); col(cr, r, g, b, 1); cairo_fill(cr); }
static void aero_button(cairo_t *cr, struct rect r, const char *label, bool en, bool hot);
/* the light-blue toolbar button of Vista's Aero controls (measured on the VM): a thin blue border, a white inner line, a lighter top half; pressed it is deeper */
static void aero_toolbtn(cairo_t *cr, double x, double y, double w, double h, bool down) {
	rrect(cr, x + .5, y + .5, w - 1, h - 1, 3);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	if (down) { cairo_pattern_add_color_stop_rgb(g, 0, 161 / 255., 202 / 255., 227 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.45, 181 / 255., 221 / 255., 242 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.46, 156 / 255., 208 / 255., 238 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 149 / 255., 204 / 255., 235 / 255.); }
	else { cairo_pattern_add_color_stop_rgb(g, 0, 232 / 255., 244 / 255., 252 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.46, 222 / 255., 239 / 255., 250 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.47, 205 / 255., 232 / 255., 249 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 194 / 255., 228 / 255., 247 / 255.); }
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	if (down) col(cr, 61, 127, 177, 1); else col(cr, 106, 167, 209, 1);
	cairo_set_line_width(cr, 1); cairo_stroke(cr);
	rrect(cr, x + 1.5, y + 1.5, w - 3, h - 3, 2); if (down) col(cr, 116, 161, 193, 0.8); else col(cr, 240, 248, 253, 1); cairo_stroke(cr);
}
static void draw_crumb(cairo_t *cr) {
	col(cr, 238, 243, 250, 1); cairo_rectangle(cr, 0, CRUMB_Y, G.w, G.h - CRUMB_Y); cairo_fill(cr);
	blit(cr, png("ui", "note"), 12, CRUMB_Y + 6);
	const char *parts[5]; int np = 0; char dl[120];
	parts[np++] = "Music";
	if (tab == 2) { snprintf(dl, sizeof dl, "%s", drv.present ? (drv.name[0] ? drv.name : drv.dev) : "No drive"); parts[np++] = dl; }
	else if (tab == 5) { parts[np++] = "YouTube Music"; parts[np++] = "Search"; }
	else if (view == V_PLAYLIST && cur_pl >= 0 && cur_pl < n_pls) { parts[np++] = "Playlists"; parts[np++] = pls[cur_pl].name; }
	else { parts[np++] = "Library"; parts[np++] = view_names[view]; if (drill[0]) parts[np++] = drill; }
	double x = 36;
	for (int i = 0; i < np; i++) { tri_right(cr, x - 1, CRUMB_Y + 8); x += 12; text(cr, parts[i], x, CRUMB_Y + 5, 300, 0, 0, 0, 0); x += ui_text_width(F, parts[i]) + 10; }
	if (tab == 1 || tab == 3 || tab == 4) tri_right(cr, x - 1, CRUMB_Y + 8);
	if (tab != 5) for (int i = 0; i < 2; i++) {                    /* the two view-option buttons (the real icons) with their drop-down arrows */
		struct rect v = view_btn(i);
		if (hover == 330 + i) aero_toolbtn(cr, v.x, v.y, v.w, v.h, btn_dn == 330 + i);
		blit(cr, png("vm", i ? "viewbtn2" : "viewbtn1"), v.x + 2, v.y + 1);
		tri_down(cr, v.x + v.w - 11, v.y + 8, 40, 40, 50);
	}
	if (tab == 1 || tab == 3 || tab == 4) { struct rect ab = arrow_btn(); cairo_surface_t *ai = hover == 335 ? png("vm", btn_dn == 335 ? "back_down" : "back_hover") : png("vm", "back_arrow"); if (ai) blit_c(cr, ai, ab.x + ab.w / 2, ab.y + ab.h / 2); }
	if (tab == 2) return;
	struct rect sr = search_rect();
	bool sh = hover == 336;
	rrect(cr, sr.x + .5, sr.y + .5, sr.w, sr.h, 2); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, search_focus ? 60 : sh ? 100 : 150, search_focus ? 110 : sh ? 160 : 160, search_focus ? 190 : sh ? 225 : 180, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	if (search_focus && (now_ms() / 500) % 2 == 0) { double cx2 = sr.x + 6 + (sbuf()[0] ? ui_text_width(F, sbuf()) : 0); col(cr, 0, 0, 0, 1); cairo_rectangle(cr, cx2 + 1, sr.y + 4, 1, sr.h - 7); cairo_fill(cr); }
	if (sbuf()[0]) text(cr, sbuf(), sr.x + 6, sr.y + 3, sr.w - 56, 0, 0, 0, 0); else if (!search_focus) text(cr, tab == 5 ? "Search YouTube Music" : "Search", sr.x + 6, sr.y + 3, sr.w - 56, 0, 120, 125, 135);
	col(cr, 215, 222, 235, 1); cairo_rectangle(cr, sr.x + sr.w - 14, sr.y + 2, 1, sr.h - 3); cairo_fill(cr); tri_down(cr, sr.x + sr.w - 11, sr.y + 10, 70, 75, 90);
	cairo_new_path(cr); cairo_arc(cr, sr.x + sr.w - 29, sr.y + 10, 4.2, 0, 2 * M_PI); col(cr, 30, 100, 220, 1); cairo_set_line_width(cr, 1.7); cairo_stroke(cr); cairo_new_path(cr);
	cairo_move_to(cr, sr.x + sr.w - 26, sr.y + 13); cairo_rel_line_to(cr, 4.5, 4.5); cairo_stroke(cr); cairo_new_path(cr);
	if (tab == 5) {
		bool en = yt_sel >= 0; aero_button(cr, add_rect(), "Add to Library", en, hover == 300); aero_button(cr, video_rect(), "Play video", en, hover == 302); aero_button(cr, liked_rect(), "Liked songs", cookie_browser() != NULL, hover == 301);
	}
}

#define TREE_Y0 (LIST_Y - 22)
static double tree_views_y(void) { return TREE_Y0 + 36 + 18 * n_pls + 18 + 4 + 18; }
static void tree_tri(cairo_t *cr, double x, double y) { cairo_move_to(cr, x + .5, y + 8.5); cairo_rel_line_to(cr, 7, 0); cairo_rel_line_to(cr, 0, -7); cairo_close_path(cr); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, 110, 120, 140, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); }   /* Vista's hollow expander   /* the expanded-node triangle */
static void draw_tree(cairo_t *cr) {
	double y = TREE_Y0;
	tree_tri(cr, 9, y + 2); blit(cr, png("ui", "playlist"), 23, y); text(cr, "Playlists", 44, y, 110, 0, 0, 0, 0); y += 18;
	if (hover == 3100) { rrect(cr, 44, y - 1, 112, 18, 2); col(cr, 222, 235, 250, 1); cairo_fill(cr); }
	blit(cr, png("ui", "playlist"), 41, y); ui_text(cr, "Segoe UI Italic 9", "Create Playlist", 63, y, 100, 0, 0, 0, 0, 1, false);
	{ double sx = 52, sy = y + 3; cairo_move_to(cr, sx, sy - 4); for (int k = 1; k < 10; k++) { double a = -M_PI / 2 + k * M_PI / 5, rr = k % 2 ? 1.8 : 4.2; cairo_line_to(cr, sx + cos(a) * rr, sy + sin(a) * rr); } cairo_close_path(cr); col(cr, 255, 170, 20, 1); cairo_fill_preserve(cr); col(cr, 200, 110, 0, 1); cairo_set_line_width(cr, 0.6); cairo_stroke(cr); }
	y += 18;
	for (int i = 0; i < n_pls; i++, y += 18) {
		bool on = view == V_PLAYLIST && cur_pl == i;
		if (on) { rrect(cr, 38, y - 1, 114, 18, 2); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, 170, 183, 201, 1); cairo_stroke(cr); }
		else if (hover == 3000 + i) { rrect(cr, 38, y - 1, 114, 18, 2); col(cr, 222, 235, 250, 1); cairo_fill(cr); }
		blit(cr, png("ui", "playlist"), 41, y); text(cr, pls[i].name, 63, y, 92, 0, 0, 0, 0);
	}
	if (hover == 3200) { rrect(cr, 24, y - 1, 132, 18, 2); col(cr, 222, 235, 250, 1); cairo_fill(cr); }
	cairo_move_to(cr, 27, y + 1); cairo_rel_line_to(cr, 0, 12); cairo_rel_line_to(cr, 10, -6); cairo_close_path(cr); col(cr, 40, 110, 220, 1); cairo_fill(cr); text(cr, "Now Playing", 47, y, 110, 0, 0, 0, 0); y += 18;
	y += 4;
	tree_tri(cr, 9, y + 2); blit(cr, png("ui", "note"), 23, y); text(cr, "Library", 44, y, 110, 0, 0, 0, 0); y += 18;
	static const char *ic[N_VIEWS] = { "recent", "artist", "album", "songs", "genre", "year", "", "video" };
	for (int i = 0; i < N_VIEWS; i++, y += 18) {
		if (i == view) { rrect(cr, 38, y - 1, 114, 18, 2); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, 170, 183, 201, 1); cairo_stroke(cr); }
		else if (hover == 10 + i) { rrect(cr, 38, y - 1, 114, 18, 2); col(cr, 222, 235, 250, 1); cairo_fill(cr); }
		if (ic[i][0]) blit(cr, png("ui", ic[i]), 41, y); else blit(cr, png("png", "5524"), 42, y + 1);          /* Rating has the star */
		text(cr, view_names[i], 63, y, 90, 0, 0, 0, 0);
	}
	if (drv.present && drv.media && drv.kind >= 1) {                 /* the disc in the drive, below the library like WMP11 lists it */
		y += 8; const char *base = strrchr(drv.dev, '/'); base = base ? base + 1 : drv.dev; char nb[140];
		if (drv.kind == 1) snprintf(nb, sizeof nb, "Audio CD (%s)", base); else snprintf(nb, sizeof nb, "%s (%s)", drv.label[0] ? drv.label : drv.kind == 3 ? "Blu-ray" : drv.kind == 2 ? "DVD" : "Disc", base);
		bool on = disc_play || (drv.kind == 1 && tab == 2);
		if (on) { rrect(cr, 22, y - 1, 134, 18, 2); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, 170, 183, 201, 1); cairo_stroke(cr); }
		else if (hover == 3300) { rrect(cr, 22, y - 1, 134, 18, 2); col(cr, 222, 235, 250, 1); cairo_fill(cr); }
		blit(cr, png("ui", "disc"), 24, y); text(cr, nb, 44, y, 110, 0, 0, 0, 0);
	}
	col(cr, 169, 183, 201, 1); cairo_rectangle(cr, TREE_W - 1, HEAD_Y, 1, G.h - HEAD_Y - TR_H); cairo_fill(cr);
}

static void stars(cairo_t *cr, double x, double y, int n) {
	for (int i = 0; i < 5; i++) {
		cairo_surface_t *s = png("png", i < n ? "5530" : "5524");
		if (s) blit(cr, s, x + i * 14, y);
		else { col(cr, i < n ? 240 : 200, i < n ? 190 : 205, i < n ? 40 : 215, 1); cairo_arc(cr, x + i * 14 + 7, y + 7, 5, 0, 2 * M_PI); cairo_fill(cr); }
	}
}
static void fmt_len(char *b, size_t n, int s) { snprintf(b, n, "%d.%02d", s / 60, s % 60); }

struct sbg { double x, y0, h, track, ty, th; };
static bool sbdrag; static double sbdrag_off;
static void clamp_scroll(void);
static struct sbg sb_geom(void) {
	int W = libw(); double bot = G.h - TR_H, y0 = HEAD_Y + HEAD_H, h = bot - 17 - y0, track = h - 34, vis = bot - 17 - LIST_Y, th = 0, ty = 0;
	if (total_h > vis && track > 20) { th = fmax(26, track * vis / total_h); ty = (track - th) * (scroll_y / (total_h - vis)); }
	return (struct sbg){ W - SB_W, y0, h, track, ty, th };
}
/* WMP's scroll bars: light track, arrow buttons at both ends, a rounded thumb with a grip */
static void tri_dir(cairo_t *cr, double cx, double cy, int dir) {            /* 0 up, 1 down, 2 left, 3 right */
	double d = 3; cairo_new_path(cr);
	if (dir == 0) { cairo_move_to(cr, cx - d, cy + 2); cairo_line_to(cr, cx + d, cy + 2); cairo_line_to(cr, cx, cy - 2); } else if (dir == 1) { cairo_move_to(cr, cx - d, cy - 2); cairo_line_to(cr, cx + d, cy - 2); cairo_line_to(cr, cx, cy + 2); }
	else if (dir == 2) { cairo_move_to(cr, cx + 2, cy - d); cairo_line_to(cr, cx + 2, cy + d); cairo_line_to(cr, cx - 2, cy); } else { cairo_move_to(cr, cx - 2, cy - d); cairo_line_to(cr, cx - 2, cy + d); cairo_line_to(cr, cx + 2, cy); }
	cairo_close_path(cr); col(cr, 60, 65, 75, 1); cairo_fill(cr);
}
static void wmp_scroll(cairo_t *cr, bool vert, double x, double y, double len, double th_pos, double th_len, bool hot, int hv) {
	double w = 17; col(cr, 241, 243, 247, 1); if (vert) cairo_rectangle(cr, x, y, w, len); else cairo_rectangle(cr, x, y, len, w); cairo_fill(cr);
	for (int e = 0; e < 2; e++) {                                                  /* the two arrow buttons */
		double bx = vert ? x : x + (e ? len - w : 0), by = vert ? y + (e ? len - w : 0) : y; rrect(cr, bx + 1.5, by + 1.5, w - 3, w - 3, 3);
		cairo_pattern_t *g = cairo_pattern_create_linear(0, by, 0, by + w); bool ah = hv == 1 + e; if (ah) { cairo_pattern_add_color_stop_rgb(g, 0, 0.85, 0.93, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.66, 0.8, 0.96); } else { cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.86, 0.88, 0.92); } cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
		col(cr, 160, 168, 182, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); tri_dir(cr, bx + w / 2, by + w / 2, vert ? e : 2 + e);
	}
	if (th_len < 12) return; double tx = vert ? x + 2 : x + w + th_pos, ty = vert ? y + w + th_pos : y + 2, tw = vert ? w - 4 : th_len, thh = vert ? th_len : w - 4;
	rrect(cr, tx + .5, ty + .5, tw - 1, thh - 1, 4);
	cairo_pattern_t *g = vert ? cairo_pattern_create_linear(tx, 0, tx + tw, 0) : cairo_pattern_create_linear(0, ty, 0, ty + thh);
	if (hot) { cairo_pattern_add_color_stop_rgb(g, 0, 0.82, 0.91, 0.99); cairo_pattern_add_color_stop_rgb(g, 1, 0.62, 0.78, 0.96); } else { cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.93, 0.95, 0.97); cairo_pattern_add_color_stop_rgb(g, 1, 0.82, 0.85, 0.9); }
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); col(cr, hot ? 70 : 130, hot ? 120 : 140, hot ? 190 : 158, 1); cairo_stroke(cr);
	col(cr, 110, 118, 135, 0.9); for (int k = -1; k <= 1; k++) { if (vert) cairo_rectangle(cr, tx + 4, ty + thh / 2 + k * 3, tw - 8, 1); else cairo_rectangle(cr, tx + tw / 2 + k * 3, ty + 4, 1, thh - 8); cairo_fill(cr); }
}
static void list_scrollbar(cairo_t *cr, int W, double bot) {
	struct sbg g = sb_geom(); int hv = hover == 338 ? 1 : hover == 339 ? 2 : 0;
	wmp_scroll(cr, true, g.x, g.y0, g.h, g.ty, g.th, hover == 337 || sbdrag, hv);
	double hx = TREE_W; wmp_scroll(cr, false, hx, bot - 17, W - SB_W - hx, 0, (W - SB_W - hx - 34) * 0.97, false, 0);                 /* the horizontal bar under the list (not scrollable yet) */
	col(cr, 241, 243, 247, 1); cairo_rectangle(cr, W - SB_W, bot - 17, SB_W, 17); cairo_fill(cr);
}
static void draw_tiles(cairo_t *cr) {
	int W = libw(); double top = LIST_Y, bot = G.h - TR_H;
	col(cr, 240, 244, 250, 1); cairo_rectangle(cr, TREE_W, HEAD_Y, W - TREE_W, HEAD_H); cairo_fill(cr);
	col(cr, 205, 214, 228, 1); cairo_rectangle(cr, TREE_W, HEAD_Y + HEAD_H - 1, W - TREE_W, 1); cairo_fill(cr);
	static const double cw[4] = { 135, 73, 75, 75 }; double x = TREE_W;
	const char *hn[4] = { view == V_ARTIST ? "Album Artist" : "Album", "Count", "Length", "Rating" };
	for (int i = 0; i < 4; i++) { text(cr, hn[i], x + 8, HEAD_Y + 4, cw[i] - 10, 0, 130, 138, 155); x += cw[i]; col(cr, 205, 214, 228, 1); cairo_rectangle(cr, x, HEAD_Y + 3, 1, HEAD_H - 6); cairo_fill(cr); }
	int cols = tile_cols();
	cairo_save(cr); cairo_rectangle(cr, TREE_W, top, W - TREE_W, bot - top); cairo_clip(cr);
	for (int i = 0; i < n_tiles; i++) {
		double tx0 = TREE_W + 22 + (i % cols) * TILE_W, y = top + 14 + (i / cols) * (TILE_H + 12) - scroll_y;
		if (y > bot || y + TILE_H < top) continue;
		if (hover == 1000 + i) { rrect(cr, tx0 - 8, y - 8, TILE_W - 12, TILE_H + 16, 3); col(cr, 228, 238, 252, 1); cairo_fill_preserve(cr); col(cr, 175, 195, 225, 1); cairo_stroke(cr); }
		const struct track *t = &trk[tiles[i].first];
		cairo_surface_t *art = album_art(t->path); if (!art) art = png("png", "ART.PNG");
		if (art) {
			double aw = cairo_image_surface_get_width(art), ah = cairo_image_surface_get_height(art), sc = 88.0 / fmax(aw, ah);
			col(cr, 0, 0, 0, 0.16); cairo_rectangle(cr, tx0 + 2, y + 3, aw * sc, ah * sc); cairo_fill(cr); col(cr, 0, 0, 0, 0.09); cairo_rectangle(cr, tx0 + 4, y + 5, aw * sc, ah * sc); cairo_fill(cr);
			cairo_save(cr); cairo_translate(cr, tx0, y); cairo_scale(cr, sc, sc); cairo_set_source_surface(cr, art, 0, 0); cairo_paint(cr); cairo_restore(cr);
		}
		double tx = tx0 + 111; char b[48];
		text(cr, tiles[i].name, tx, y + 14, TILE_W - 125, 0, 0, 0, 0);
		int line = 1; if (tiles[i].sub[0]) { text(cr, tiles[i].sub, tx, y + 14 + 15 * line++, TILE_W - 125, 0, 120, 125, 135); }
		snprintf(b, sizeof b, "%d Song%s", tiles[i].count, tiles[i].count == 1 ? "" : "s"); text(cr, b, tx, y + 14 + 15 * line++, 140, 0, 120, 125, 135);
		int mins = (tiles[i].secs + 30) / 60; snprintf(b, sizeof b, "%d minute%s", mins, mins == 1 ? "" : "s"); text(cr, b, tx, y + 14 + 15 * line++, 140, 0, 120, 125, 135);
		if (line < 5) stars(cr, tx, y + 14 + 15 * line + 2, 0);
	}
	cairo_restore(cr);
	list_scrollbar(cr, W, bot);
}
static void draw_list(cairo_t *cr) {
	if (tile_mode()) { draw_tiles(cr); return; }
	double lx = TREE_W, lw = libw() - TREE_W - SB_W, top = LIST_Y, bot = G.h - TR_H;
	/* column headers */
	col(cr, 240, 244, 250, 1); cairo_rectangle(cr, lx, HEAD_Y, lw + SB_W, HEAD_H); cairo_fill(cr);
	col(cr, 205, 214, 228, 1); cairo_rectangle(cr, lx, HEAD_Y + HEAD_H - 1, lw + SB_W, 1); cairo_fill(cr);
	double c_title = lx + 282, c_len = lx + 432, c_rate = lx + 490, c_art = lx + 566;
	text(cr, view == V_ALBUM ? "Album" : "Album", lx + 4, HEAD_Y + 4, 200, 0, 130, 138, 155);
	text(cr, "Title", c_title + 4, HEAD_Y + 4, 120, 0, 130, 138, 155); text(cr, "Length", c_len + 4, HEAD_Y + 4, 60, 0, 130, 138, 155);
	text(cr, "Rating", c_rate + 4, HEAD_Y + 4, 70, 0, 130, 138, 155); text(cr, "Contributing Artist", c_art + 4, HEAD_Y + 4, 150, 0, 130, 138, 155);
	double seps[4] = { c_title, c_len, c_rate, c_art };
	for (int i = 0; i < 4; i++) { col(cr, 200, 210, 225, 1); cairo_rectangle(cr, seps[i], HEAD_Y + 4, 1, 17); cairo_fill(cr); }
	cairo_save(cr); cairo_rectangle(cr, lx, top, lw + SB_W, bot - top); cairo_clip(cr);
	if (!n_idx) {
		text(cr, scanning ? "Searching your Music folder..." : search[0] ? "No items match your search." : "No music found in your Music folder.", lx + 20, top + 20, lw - 40, 0, 90, 100, 120);
	}
	for (int g = 0; g < n_grps; g++) {
		struct grp *gp = &grps[g];
		double gy = top + gp->y - scroll_y;
		if (gy > bot) break;
		const struct blk *lastb = &blks[gp->blk0 + gp->nblk - 1];
		if (top + lastb->y + lastb->h - scroll_y < top) continue;
		text(cr, gp->name, lx + 4, gy, 360, 0, 30, 60, 190);
		double tw = ui_text_width(F, gp->name) + 14; col(cr, 169, 183, 201, 1); cairo_rectangle(cr, lx + 4 + tw, gy + 10, lw - 16 - tw, 1); cairo_fill(cr);
		for (int b = 0; b < gp->nblk; b++) {
			const struct blk *bk = &blks[gp->blk0 + b];
			double by = top + bk->y - scroll_y;
			if (by > bot || by + bk->h < top) continue;
			const struct track *t0 = &trk[idx[bk->first]];
			cairo_surface_t *art = album_art(t0->path);
			if (!art) art = png("png", "ART.PNG");
			if (art) {
				double aw = cairo_image_surface_get_width(art), ah = cairo_image_surface_get_height(art), s = fmin(1.0, ART / fmax(aw, ah));
				col(cr, 0, 0, 0, 0.18); cairo_rectangle(cr, lx + 7, by + 3, aw * s, ah * s); cairo_fill(cr);
				cairo_save(cr); cairo_translate(cr, lx + 4, by); cairo_scale(cr, s, s); cairo_set_source_surface(cr, art, 0, 0); cairo_paint(cr); cairo_restore(cr);
			}
			double tx = lx + 4 + ART + 10, yy = by + 2; char yb[16] = "";
			if (t0->year) snprintf(yb, sizeof yb, "%d", t0->year);
			text(cr, t0->album, tx, yy, 150, 0, 0, 0, 0); text(cr, t0->artist, tx, yy + 20, 150, 0, 0, 0, 0);
			text(cr, t0->genre, tx, yy + 40, 150, 0, 0, 0, 0); text(cr, yb, tx, yy + 60, 150, 0, 0, 0, 0);
			for (int k = 0; k < bk->n; k++) {
				int row = bk->first + k; const struct track *t = &trk[idx[row]];
				double ry = by + k * ROW_H;
				bool cur = idx[row] == playing_trk && is_playing;
				if (b + gp->blk0 == sel_blk && row != sel && !cur) { rrect(cr, c_title - 2, ry, c_art + 150 - c_title, ROW_H - 1, 2); col(cr, 224, 235, 250, 1); cairo_fill_preserve(cr); col(cr, 170, 190, 220, 1); cairo_stroke(cr); }
				if (row == hover_row && row != sel && !cur) { rrect(cr, c_title - 2, ry, c_art + 150 - c_title, ROW_H - 1, 2); col(cr, 229, 236, 247, 1); cairo_fill_preserve(cr); col(cr, 200, 214, 234, 1); cairo_stroke(cr); }
				if (row == sel || cur) { rrect(cr, c_title - 2, ry, c_art + 150 - c_title, ROW_H - 1, 2); if (cur) col(cr, 205, 226, 250, 1); else col(cr, 224, 235, 250, 1); cairo_fill_preserve(cr); col(cr, 150, 175, 215, 1); cairo_stroke(cr); }
				char nb[16] = "", lb[16]; if (t->no) snprintf(nb, sizeof nb, "%d", t->no);
				int tr_ = cur ? 20 : 0, tg_ = cur ? 90 : 0, tb_ = cur ? 220 : 0;                        /* the song that plays is blue, with a marker before its number */
				if (cur) { cairo_move_to(cr, c_title - 66, ry + 5); cairo_rel_line_to(cr, 0, 8); cairo_rel_line_to(cr, 4, -4); cairo_close_path(cr); col(cr, 30, 110, 230, 1); cairo_fill(cr); }
				text(cr, nb, c_title - 58, ry + 1, 26, 2, tr_, tg_, tb_);
				text(cr, t->title, c_title + 4, ry + 1, c_len - c_title - 8, 0, tr_, tg_, tb_);
				fmt_len(lb, sizeof lb, t->len); text(cr, lb, c_len + 4, ry + 1, 50, 0, tr_, tg_, tb_);
				stars(cr, c_rate + 4, ry + 3, t->rating);
				text(cr, t->artist, c_art + 4, ry + 1, 140, 0, 110, 110, 120);
			}
		}
	}
	cairo_restore(cr);
	list_scrollbar(cr, libw(), bot);
}

/* transport: the glass capsule of the real WMP11 (the bar behind it is transparent, so the window glass shows through) */
static void tr_buttons(struct rect out[8]) { /* shuffle repeat stop prev play next mute volume */
	double c = G.w / 2.0, cy = G.h - TR_H + 33;
	out[0] = (struct rect){ c - 183, cy - 13, 26, 26 }; out[1] = (struct rect){ c - 152, cy - 13, 26, 26 }; out[2] = (struct rect){ c - 107, cy - 13, 26, 26 };
	out[3] = (struct rect){ c - 80, cy - 14, 58, 28 }; out[4] = (struct rect){ c - 22, cy - 22, 44, 44 }; out[5] = (struct rect){ c + 22, cy - 14, 58, 28 };
	out[6] = (struct rect){ c + 82, cy - 13, 26, 26 }; out[7] = (struct rect){ c + 112, cy - 8, 68, 16 };
	if (skin_on) { out[0] = out[1] = (struct rect){ 0, 0, 0, 0 }; out[7] = (struct rect){ c + 112, cy - 8, 20, 16 }; }
}
static void metal_pill(cairo_t *cr, double x, double y, double w, double h) {      /* the pills are translucent: light over a light glass, smoky over a dark one */
	rrect(cr, x + .5, y + .5, w - 1, h - 1, 7);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	cairo_pattern_add_color_stop_rgba(g, 0, 200 / 255., 210 / 255., 225 / 255., 0.62); cairo_pattern_add_color_stop_rgba(g, 0.2, 235 / 255., 240 / 255., 248 / 255., 0.80);
	cairo_pattern_add_color_stop_rgba(g, 0.36, 150 / 255., 160 / 255., 178 / 255., 0.62); cairo_pattern_add_color_stop_rgba(g, 0.58, 120 / 255., 130 / 255., 150 / 255., 0.58);
	cairo_pattern_add_color_stop_rgba(g, 0.7, 70 / 255., 80 / 255., 100 / 255., 0.62); cairo_pattern_add_color_stop_rgba(g, 1, 110 / 255., 125 / 255., 150 / 255., 0.58);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); col(cr, 15, 22, 40, 0.85); cairo_set_line_width(cr, 1); cairo_stroke(cr);
}
static void glow_text(cairo_t *cr, const char *t, double x, double y, double w, int al) {      /* white text with a soft dark halo, readable over any glass */
	for (int k = 0; k < 8; k++) { double a = k * M_PI / 4; ui_text(cr, F, t, x + cos(a) * 1.2, y + sin(a) * 1.2, w, al, 0, 0, 0, 0.30, false); }
	ui_text(cr, F, t, x, y, w, al, 1, 1, 1, 1, false);
}
static void draw_transport(cairo_t *cr) {
	double y = G.h - TR_H, c = G.w / 2.0, cy = y + 33;
	/* the bar is see-through: clear it, then the rim line the real one has along its top */
	if (fs_on) { col(cr, 0, 0, 0, 0.62); cairo_rectangle(cr, 0, y, G.w, TR_H); cairo_fill(cr); }          /* full screen: a dark veil over the picture */
	else { cairo_save(cr); cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_rectangle(cr, 0, y, G.w, TR_H); cairo_fill(cr); cairo_restore(cr); }
	col(cr, 255, 255, 255, 0.55); cairo_rectangle(cr, 8, y + 1, G.w - 16, 1); cairo_fill(cr); col(cr, 40, 60, 45, 0.35); cairo_rectangle(cr, 8, y, G.w - 16, 1); cairo_fill(cr);
	if ((is_playing && dur_ns > 0) || (is_playing && playing_yt >= 0)) {          /* seek bar */
		double sx = 24, sw = G.w - 48, sy = y + 3, f = dur_ns > 0 ? fmin(1.0, (double)pos_ns / dur_ns) : 0; bool sh = hover == 345 || seeking;
		if (sh) {                                                         /* hovering the bar: a darker band with dotted edges, a thick blue line and the glass pill */
			rrect(cr, sx, y + 4, fmax(4, sw * f), 4, 2); col(cr, 20, 70, 220, 1); cairo_fill(cr); col(cr, 120, 200, 255, 0.9); cairo_rectangle(cr, sx + 2, y + 5, fmax(0, sw * f - 4), 1.5); cairo_fill(cr);
			double kx = sx + sw * f; rrect(cr, kx - 8, y + 2.5, 16, 9, 4.5); cairo_pattern_t *kg = cairo_pattern_create_linear(0, y + 2, 0, y + 12); cairo_pattern_add_color_stop_rgb(kg, 0, 0.75, 0.92, 1); cairo_pattern_add_color_stop_rgb(kg, 0.5, 0.3, 0.7, 0.98); cairo_pattern_add_color_stop_rgb(kg, 0.52, 0.1, 0.5, 0.9); cairo_pattern_add_color_stop_rgb(kg, 1, 0.4, 0.85, 1);
			cairo_set_source(cr, kg); cairo_fill_preserve(cr); cairo_pattern_destroy(kg); col(cr, 20, 80, 170, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		} else {
			rrect(cr, sx, sy, sw, 3, 1.5); col(cr, 255, 255, 255, 0.55); cairo_fill(cr);
			rrect(cr, sx, sy, fmax(3, sw * f), 3, 1.5); col(cr, 20, 90, 220, 1); cairo_fill(cr);
			cairo_surface_t *kn = png("vm", "knob"); if (kn) blit_c(cr, kn, sx + sw * f, sy + 1.5); else { cairo_arc(cr, sx + sw * f, sy + 1.5, 5, 0, 2 * M_PI); col(cr, 40, 100, 210, 1); cairo_fill(cr); }
		}
		if (!skin_on) {
		/* the left side, as in the real player: the cover, the title in glowing white and the time */
		const char *tt = NULL, *ar = NULL; int ln; bool hv = playing_trk >= 0 ? item_info(playing_trk, &tt, &ar, &ln) : playing_yt >= 0 ? item_info(YT_BASE + playing_yt, &tt, &ar, &ln) : false;
		double tx0 = 12;
		if (playing_trk >= 0) { cairo_surface_t *art = album_art(trk[playing_trk].path); if (art) { double sc = 32.0 / fmax(cairo_image_surface_get_width(art), cairo_image_surface_get_height(art)); cairo_save(cr); cairo_translate(cr, 12, y + 22); cairo_scale(cr, sc, sc); cairo_set_source_surface(cr, art, 0, 0); cairo_paint(cr); cairo_restore(cr); tx0 = 52; } }
		if (hv) glow_text(cr, tt, tx0, y + 29, c - 300 - tx0, 0);
		if (hv) { char a[16]; int ps = (int)(pos_ns / GST_SECOND); snprintf(a, sizeof a, "%02d.%02d", ps / 60, ps % 60); glow_text(cr, a, c - 275, y + 29, 60, 2); }
		}
	}
	/* the capsule: a light veil over the glass with a darker line just inside its rim */
	double cx0 = skin_on ? c - 125 : c - 200, cw = skin_on ? 262 : 400, ch = 31, cyy = cy - ch / 2;
	rrect(cr, cx0 + .5, cyy + .5, cw - 1, ch - 1, 15);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, cyy, 0, cyy + ch);
	cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.44); cairo_pattern_add_color_stop_rgba(g, 0.5, 1, 1, 1, 0.30); cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0.2);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); col(cr, 20, 30, 25, 0.7); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	rrect(cr, cx0 + 1.5, cyy + 1.5, cw - 3, ch - 3, 14); col(cr, 255, 255, 255, 0.35); cairo_stroke(cr);
	if (!skin_on) { col(cr, 80, 100, 90, 0.5); cairo_rectangle(cr, c - 116, cy - 11, 1, 22); cairo_fill(cr); }        /* the thin divider after repeat */
	struct rect b[8]; tr_buttons(b);
	{ bool off = !is_playing;                                                                                 /* stopped: the pills and their glyphs are lighter and dimmer, as in WMP11 */
	  metal_pill(cr, c - 80, cy - 14, 62, 28); metal_pill(cr, c + 18, cy - 14, 62, 28);
	  (void)off; }
	for (int k = 0; k < 2; k++) if (hover == 203 + k * 2) {                                                     /* a hovered pill glows from the inside: aqua rising from its lower edge, a blue rim */
		bool dn = btn_dn == 203 + k * 2;                                                                    /* held: the body darkens and the glow is stronger, no rim */
		double px2 = k ? c + 18 : c - 80; cairo_save(cr); rrect(cr, px2 + .5, cy - 13.5, 61, 27, 7); cairo_clip(cr);
		if (dn) { col(cr, 8, 16, 40, 0.38); cairo_paint(cr); }
		cairo_pattern_t *ig = cairo_pattern_create_linear(0, cy + 14, 0, cy - 9); cairo_pattern_add_color_stop_rgba(ig, 0, 0.18, 0.72, 1, dn ? 1.0 : 0.85); cairo_pattern_add_color_stop_rgba(ig, 0.35, 0.15, 0.55, 0.95, dn ? 0.6 : 0.35); cairo_pattern_add_color_stop_rgba(ig, 1, 0.2, 0.5, 0.9, 0);
		cairo_set_source(cr, ig); cairo_rectangle(cr, px2, cy - 14, 62, 28); cairo_fill(cr); cairo_pattern_destroy(ig); cairo_restore(cr);
		if (!dn) { rrect(cr, px2 + .5, cy - 13.5, 61, 27, 7); col(cr, 40, 100, 210, 0.9); cairo_set_line_width(cr, 1); cairo_stroke(cr); } }
	static const char *gl[8] = { "4175", "4177", "4179", "4168", "", "4166", "4723", "" };
	for (int i = 0; i < 8; i++) {
		if (i == 4 || i == 7 || (skin_on && i < 2)) continue;
		const char *n = gl[i];
		if (i == 0 && shuffle_on) n = "4174"; if (i == 1 && repeat_on) n = "4176";
		if (i == 2 && !is_playing) n = "4180";
		if (i == 6 && muted) n = "4621";
		cairo_surface_t *im = i == 6 ? png("png", muted ? "5244" : volume < 0.08 ? "5248" : volume < 0.28 ? "5245" : volume < 0.55 ? "5246" : "5247") : png("png", n);        /* the speaker shows the volume: cone, one, two, three arcs (measured on the VM) */
		if (hover == 200 + i && i != 3 && i != 5 && (i != 2 || is_playing)) {                                       /* a hovered button gets its glass plate (resources 4725 hot, 4724 pressed), as in WMP11 */
			cairo_surface_t *pl = png("png", btn_dn == 200 + i ? "4724" : "4725"); if (pl) blit_c(cr, pl, b[i].x + b[i].w / 2, b[i].y + b[i].h / 2); }
		if ((i == 3 || i == 5) && !is_playing && im) { cairo_save(cr); cairo_translate(cr, b[i].x + b[i].w / 2 + (i == 3 ? 4 : -4) - cairo_image_surface_get_width(im) / 2.0, b[i].y + b[i].h / 2 - cairo_image_surface_get_height(im) / 2.0); cairo_set_source_surface(cr, im, 0, 0); cairo_paint_with_alpha(cr, 0.42); cairo_restore(cr); }
		else blit_c(cr, im, b[i].x + b[i].w / 2 + (i == 3 ? 4 : i == 5 ? -4 : 0), b[i].y + b[i].h / 2);
		if (false) { cairo_set_line_width(cr, 2.2); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); col(cr, 210, 40, 40, 1); cairo_move_to(cr, b[i].x + 6, b[i].y + 5); cairo_line_to(cr, b[i].x + b[i].w - 5, b[i].y + b[i].h - 5); cairo_stroke(cr); }
	}
	{ cairo_surface_t *cn = png("png", "4606"), *ch = png("png", "4607"); if (cn) blit(cr, cn, G.w - 30, y + 8);
	  if (ch && (hover == 340 || hover == 341)) { cairo_save(cr); cairo_rectangle(cr, G.w - 30, hover == 340 ? y + 8 : y + 8 + 21, 22, hover == 340 ? 21 : 22); cairo_clip(cr); blit(cr, ch, G.w - 30, y + 8); cairo_restore(cr); } }      /* each corner button lights up on its own */          /* the two small corner buttons: Now Playing, full screen */
	if (skin_on) { tri_down(cr, b[7].x + 4, b[7].y + 6, 40, 80, 200); }                                        /* the volume drop-down of the small player */
	else {
	/* volume slider: a blue line and the glass knob */
	double vx = b[7].x, vw = b[7].w, vy = b[7].y + b[7].h / 2;
	bool vh = hover == 207 || voldrag;
	col(cr, vh ? 175 : 150, vh ? 195 : 170, 225, 0.9); cairo_rectangle(cr, vx, vy - 0.5, vw, 1.5); cairo_fill(cr); col(cr, 255, 255, 255, 0.3); cairo_rectangle(cr, vx, vy + 1, vw, 1); cairo_fill(cr); col(cr, 25, 85, 215, 1); cairo_rectangle(cr, vx, vy - 0.5, vw * volume, 1.5); cairo_fill(cr);
	cairo_surface_t *kn = png("vm", "knob"); if (kn) { cairo_save(cr); cairo_translate(cr, vx + vw * volume, vy); cairo_scale(cr, 0.78, 0.78); cairo_set_source_surface(cr, kn, -cairo_image_surface_get_width(kn) / 2.0, -cairo_image_surface_get_height(kn) / 2.0); cairo_paint(cr); if (vh) { cairo_set_operator(cr, CAIRO_OPERATOR_SCREEN); cairo_arc(cr, 0, 0, 7, 0, 2 * M_PI); col(cr, 60, 90, 120, 1); cairo_fill(cr); } cairo_restore(cr); } else { cairo_arc(cr, vx + vw * volume, vy, 6, 0, 2 * M_PI); col(cr, 40, 100, 210, 1); cairo_fill(cr); }
	}
	/* the orb with its ring */
	double ox = b[4].x + b[4].w / 2, oy = b[4].y + b[4].h / 2;
	if (hover != 204) { cairo_arc(cr, ox, oy, 24.4, 0, 2 * M_PI); col(cr, 100, 115, 160, 0.2); cairo_fill_preserve(cr); col(cr, 70, 85, 125, 0.5); cairo_set_line_width(cr, 1); cairo_stroke(cr);
 }
	cairo_surface_t *orb = png("vm", is_playing && !is_paused ? "orb_pause" : "orb_play"); if (orb) blit_c(cr, orb, ox, oy);
	if (orb_down) {                                                   /* pressed: no aqua ring, the orb sinks and its glyph dims to lavender */
		cairo_save(cr); cairo_arc(cr, ox, oy, 21.5, 0, 2 * M_PI); cairo_clip(cr); col(cr, 20, 30, 120, 0.22); cairo_paint(cr);
		cairo_arc(cr, ox, oy, 9, 0, 2 * M_PI); col(cr, 120, 130, 215, 0.45); cairo_fill(cr); cairo_restore(cr);
		cairo_arc(cr, ox, oy, 26.5, 0, 2 * M_PI); col(cr, 170, 185, 225, 0.35); cairo_set_line_width(cr, 2); cairo_stroke(cr);
	}
	if (hover == 204 && !orb_down) {                                                                             /* hover: the real aqua ring (resource 4160) around the orb */
		cairo_surface_t *rg = png("png", "4160");
		{ cairo_save(cr); cairo_arc(cr, ox, oy, 21.5, 0, 2 * M_PI); cairo_clip(cr); cairo_set_operator(cr, CAIRO_OPERATOR_SCREEN);      /* the lit orb: brighter sky blue on top, aqua below */
		  cairo_pattern_t *lg = cairo_pattern_create_linear(0, oy - 22, 0, oy + 22); cairo_pattern_add_color_stop_rgb(lg, 0, 0.30, 0.42, 0.60); cairo_pattern_add_color_stop_rgb(lg, 0.5, 0.02, 0.10, 0.30); cairo_pattern_add_color_stop_rgb(lg, 1, 0.10, 0.50, 0.55);
		  cairo_set_source(cr, lg); cairo_paint(cr); cairo_pattern_destroy(lg); cairo_restore(cr); }
		if (rg) blit_c(cr, rg, ox, oy);
		else { cairo_arc(cr, ox, oy, 22.2, 0, 2 * M_PI); col(cr, 95, 215, 235, 1); cairo_set_line_width(cr, 2); cairo_stroke(cr); }
	}
	{ const char *tn = NULL; char vb[16]; double tcx = 0, tty = 0; bool tshow = false, tleft = false;      /* tleft: the box starts at tcx (WMP11 puts a button's tip just above the pointer, its left edge on it) */
	  if (hover >= 200 && hover <= 206 && !orb_down && !n_mo && now_ms() - hover_since > 500) {                       /* the little label WMP11 shows under a resting pointer */
		tn = hover == 200 ? (shuffle_on ? "Turn shuffle off" : "Turn shuffle on") : hover == 201 ? (repeat_on ? "Turn repeat off" : "Turn repeat on") : hover == 202 ? "Stop" : hover == 203 ? "Previous" : hover == 204 ? (is_playing && !is_paused ? "Pause" : "Play") : hover == 205 ? "Next (press and hold to fast forward)" : (muted ? "Unmute" : "Mute");
		tcx = px - 1; tty = py - 22; tshow = true; tleft = true;
	  } else if (hover == 345 && !seeking && !n_mo && now_ms() - hover_since > 500) { tn = "Seek"; tcx = px; tty = py + 18; tshow = true; }
	  else if ((hover == 207 || voldrag) && !skin_on && !n_mo && (voldrag || now_ms() - hover_since > 350)) { snprintf(vb, sizeof vb, "%d", (int)(volume * 100 + 0.5)); tn = vb; tcx = b[7].x + b[7].w * volume; tty = b[7].y + b[7].h + 10; tshow = true; }
	  if (tshow) {
		double tw = ui_text_width(F, tn) + 14, tx = tleft ? fmin(fmax(4, tcx), G.w - tw - 6) : fmin(fmax(4, tcx - tw / 2), G.w - tw - 4), ty = tty;
		if (ty + 22 > G.h - 2) ty = G.h - 24;                       /* as in WMP11: low in the bar, over its bottom edge */
		rrect(cr, tx + 2.5, ty + 2.5, tw, 20, 2); col(cr, 0, 0, 0, 0.18); cairo_fill(cr);
		rrect(cr, tx + .5, ty + .5, tw, 20, 2);
		{ cairo_pattern_t *tg = cairo_pattern_create_linear(0, ty, 0, ty + 20);                          /* Vista's tip: white fading to pale grey above the middle, a lavender step below it */
		  cairo_pattern_add_color_stop_rgb(tg, 0.0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(tg, 0.46, 0.965, 0.965, 0.98); cairo_pattern_add_color_stop_rgb(tg, 0.47, 0.906, 0.91, 0.949); cairo_pattern_add_color_stop_rgb(tg, 1.0, 0.894, 0.898, 0.941);
		  cairo_set_source(cr, tg); cairo_fill_preserve(cr); cairo_pattern_destroy(tg); } col(cr, 118, 118, 118, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		text(cr, tn, tx + 7, ty + 3, tw, 0, 40, 40, 40);
	  } }
}

/* Frutiger Aero: glossy aqua buttons, glass cards, soft bubbles */
static void aero_button(cairo_t *cr, struct rect r, const char *label, bool en, bool hot) {
	rrect(cr, r.x + .5, r.y + .5, r.w - 1, r.h - 1, r.h / 2 - 1);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, r.y, 0, r.y + r.h);
	if (en) { cairo_pattern_add_color_stop_rgb(g, 0, hot ? 0.74 : 0.62, hot ? 0.94 : 0.88, 1); cairo_pattern_add_color_stop_rgb(g, 0.5, hot ? 0.32 : 0.22, hot ? 0.74 : 0.66, hot ? 0.95 : 0.9); cairo_pattern_add_color_stop_rgb(g, 0.52, 0.12, 0.55, 0.82); cairo_pattern_add_color_stop_rgb(g, 1, 0.35, 0.82, 0.95); }
	else { cairo_pattern_add_color_stop_rgb(g, 0, 0.93, 0.95, 0.97); cairo_pattern_add_color_stop_rgb(g, 1, 0.8, 0.84, 0.88); }
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); col(cr, en ? 20 : 150, en ? 100 : 160, en ? 160 : 170, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	if (en) { rrect(cr, r.x + 3, r.y + 2, r.w - 6, r.h / 2 - 2, r.h / 4); col(cr, 255, 255, 255, 0.35); cairo_fill(cr); glow_text(cr, label, r.x, r.y + 4, r.w, 1); }
	else text(cr, label, r.x, r.y + 4, r.w, 1, 140, 148, 158);
}
static void draw_yt(cairo_t *cr) {
	double top = LIST_Y, bot = G.h - TR_H;
	cairo_pattern_t *bg = cairo_pattern_create_linear(0, HEAD_Y, 0, bot); cairo_pattern_add_color_stop_rgb(bg, 0, 0.84, 0.94, 0.99); cairo_pattern_add_color_stop_rgb(bg, 0.55, 0.93, 0.98, 1); cairo_pattern_add_color_stop_rgb(bg, 1, 0.82, 0.95, 0.9);
	cairo_set_source(cr, bg); cairo_rectangle(cr, 0, HEAD_Y, G.w, bot - HEAD_Y); cairo_fill(cr); cairo_pattern_destroy(bg);
	static const double bub[7][3] = { { 0.12, 0.7, 70 }, { 0.3, 0.35, 34 }, { 0.55, 0.85, 90 }, { 0.78, 0.45, 48 }, { 0.9, 0.8, 60 }, { 0.2, 0.15, 26 }, { 0.68, 0.2, 38 } };
	for (int i = 0; i < 7; i++) { double bx = bub[i][0] * G.w, by = HEAD_Y + bub[i][1] * (bot - HEAD_Y), br = bub[i][2];                           /* translucent bubbles */
		cairo_pattern_t *rg = cairo_pattern_create_radial(bx - br * 0.3, by - br * 0.35, br * 0.05, bx, by, br); cairo_pattern_add_color_stop_rgba(rg, 0, 1, 1, 1, 0.55); cairo_pattern_add_color_stop_rgba(rg, 0.7, 0.7, 0.92, 1, 0.12); cairo_pattern_add_color_stop_rgba(rg, 1, 0.5, 0.8, 0.95, 0.30);
		cairo_set_source(cr, rg); cairo_arc(cr, bx, by, br, 0, 2 * M_PI); cairo_fill(cr); cairo_pattern_destroy(rg); }
	/* the glossy banner */
	cairo_pattern_t *bn = cairo_pattern_create_linear(0, HEAD_Y, 0, HEAD_Y + HEAD_H); cairo_pattern_add_color_stop_rgb(bn, 0, 0.55, 0.82, 0.96); cairo_pattern_add_color_stop_rgb(bn, 0.5, 0.35, 0.68, 0.9); cairo_pattern_add_color_stop_rgb(bn, 0.52, 0.2, 0.55, 0.82); cairo_pattern_add_color_stop_rgb(bn, 1, 0.4, 0.75, 0.93);
	cairo_set_source(cr, bn); cairo_rectangle(cr, 0, HEAD_Y, G.w, HEAD_H); cairo_fill(cr); cairo_pattern_destroy(bn);
	ui_text(cr, ui_font_bold, "YouTube Music", 14, HEAD_Y + 4, 200, 0, 1, 1, 1, 1, false); glow_text(cr, yt_status, 150, HEAD_Y + 4, G.w - 170, 0);
	cairo_save(cr); cairo_rectangle(cr, 0, top, G.w, bot - top); cairo_clip(cr);
	for (int i = 0; i < n_yt; i++) {
		double ry = top + 10 + i * 62 - yt_scroll; if (ry > bot || ry < top - 62) continue; double rx = 14, rw = G.w - 28 - SB_W;
		bool cur = i == playing_yt && is_playing, selr = i == yt_sel, hov = hover_yt == i;
		rrect(cr, rx + .5, ry + .5, rw - 1, 55, 8);
		cairo_pattern_t *cg = cairo_pattern_create_linear(0, ry, 0, ry + 56);
		if (cur) { cairo_pattern_add_color_stop_rgba(cg, 0, 0.7, 0.9, 1, 0.95); cairo_pattern_add_color_stop_rgba(cg, 1, 0.45, 0.78, 0.97, 0.9); } else if (selr || hov) { cairo_pattern_add_color_stop_rgba(cg, 0, 1, 1, 1, 0.95); cairo_pattern_add_color_stop_rgba(cg, 1, 0.8, 0.93, 1, 0.9); } else { cairo_pattern_add_color_stop_rgba(cg, 0, 1, 1, 1, 0.72); cairo_pattern_add_color_stop_rgba(cg, 1, 0.9, 0.96, 1, 0.6); }
		cairo_set_source(cr, cg); cairo_fill_preserve(cr); cairo_pattern_destroy(cg); col(cr, selr || cur ? 40 : 160, selr || cur ? 130 : 200, selr || cur ? 210 : 230, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		rrect(cr, rx + 3, ry + 2, rw - 6, 18, 6); col(cr, 255, 255, 255, 0.35); cairo_fill(cr);                                                              /* the gloss */
		cairo_surface_t *th = yt_thumb(i); double tx = rx + 8, ty = ry + 5;
		rrect(cr, tx, ty, 80, 45, 4); if (th) { cairo_save(cr); cairo_clip_preserve(cr); double sc = fmax(80.0 / cairo_image_surface_get_width(th), 45.0 / cairo_image_surface_get_height(th)); cairo_translate(cr, tx, ty); cairo_scale(cr, sc, sc); cairo_set_source_surface(cr, th, 0, 0); cairo_paint(cr); cairo_restore(cr); } else { col(cr, 190, 220, 240, 1); cairo_fill_preserve(cr); }
		rrect(cr, tx, ty, 80, 45, 4); col(cr, 60, 120, 170, 0.8); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		if (cur) { cairo_move_to(cr, tx + 34, ty + 14); cairo_rel_line_to(cr, 0, 17); cairo_rel_line_to(cr, 14, -8.5); cairo_close_path(cr); col(cr, 255, 255, 255, 0.9); cairo_fill(cr); }
		double xx = tx + 92; ui_text(cr, ui_font_bold, yt[i].title, xx, ry + 8, rw - 230, 0, cur ? 0.05 : 0.1, cur ? 0.25 : 0.2, cur ? 0.7 : 0.35, 1, false);
		char sub[400]; snprintf(sub, sizeof sub, "%s%s%s", yt[i].artist, yt[i].artist[0] && yt[i].album[0] ? "  \xc2\xb7  " : "", yt[i].album); text(cr, sub, xx, ry + 30, rw - 230, 0, 80, 100, 125);
		if (yt[i].len) { char lb[16]; fmt_len(lb, sizeof lb, yt[i].len); rrect(cr, rx + rw - 64, ry + 17, 54, 22, 11); col(cr, 255, 255, 255, 0.8); cairo_fill_preserve(cr); col(cr, 130, 180, 215, 1); cairo_stroke(cr); text(cr, lb, rx + rw - 64, ry + 20, 54, 1, 30, 70, 110); }
	}
	cairo_restore(cr);
}

/* ---------- Burn, Sync and Rip tabs: the library beside a list pane, and the tab drop-down menus ---------- */
/* ---------- Sync: copy a list to a removable player or card ---------- */
struct dev { char mnt[300]; double free_gb; };
static struct dev devs[8]; static int n_devs, dev_sel = -1;
static void devs_scan(void) {
	n_devs = 0; FILE *f = fopen("/proc/mounts", "r"); if (!f) return; char l[1200];
	while (fgets(l, sizeof l, f) && n_devs < 8) {
		char dv[300], mp[300]; if (sscanf(l, "%299s %299s", dv, mp) != 2) continue;
		if (strncmp(mp, "/run/media/", 11) && strncmp(mp, "/media/", 7)) continue;
		for (char *c = mp; *c; c++) if (!strncmp(c, "\\040", 4)) { *c = ' '; memmove(c + 1, c + 4, strlen(c + 4) + 1); }
		struct statvfs sv; struct dev *d = &devs[n_devs++]; snprintf(d->mnt, sizeof d->mnt, "%s", mp); d->free_gb = statvfs(mp, &sv) == 0 ? (double)sv.f_bavail * sv.f_frsize / 1e9 : 0;
	}
	fclose(f); if (dev_sel >= n_devs) dev_sel = n_devs - 1; if (dev_sel < 0 && n_devs) dev_sel = 0;
}
static void set_fullscreen(bool on);
static void set_skin(bool on);
static void restart_for_vis(void);
static uint64_t vis_hint_until;
static long long sync_size[512]; static int sync_it[512], sync_n, sync_sel = -1;
static void wbutton(cairo_t *cr, struct rect r, const char *label, bool en, int id) {
	ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(en, hover == id, false, false));
	text(cr, label, r.x, r.y + 3, r.w, 1, en ? 0 : 130, en ? 0 : 130, en ? 0 : 130);
}
static void drive_line(char *b, size_t n) {
	if (!drv.present) { snprintf(b, n, "No disc drive found."); return; }
	if (!drv.media) { snprintf(b, n, "%s: no disc inserted.", drv.name[0] ? drv.name : drv.dev); return; }
	snprintf(b, n, "%s: %s%s%s", drv.name[0] ? drv.name : drv.dev, drv.mtype[0] ? drv.mtype : "disc", drv.mstate[0] ? ", " : "", drv.mstate);
}
static void progress_bar(cairo_t *cr, double x, double y, double w) {
	if (disc_pct < 0) return;
	rrect(cr, x, y, w, 10, 3); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, 120, 140, 175, 1); cairo_stroke(cr);
	rrect(cr, x + 1, y + 1, fmax(6, (w - 2) * disc_pct), 8, 3); col(cr, 60, 190, 80, 1); cairo_fill(cr);
}
static void burn_add(int ti) { if (ti < 0 || ti >= n_trk || trk[ti].video || burn_n >= 500 || burn_stage != -1) return; struct stat st; burn_list[burn_n] = ti; burn_size[burn_n] = stat(trk[ti].path, &st) == 0 ? st.st_size : 0; burn_n++; }
static void sync_add(int ti) { if (ti < 0 || ti >= n_trk || sync_n >= 500) return; struct stat st; sync_it[sync_n] = ti; sync_size[sync_n] = stat(trk[ti].path, &st) == 0 ? st.st_size : 0; sync_n++; }
static void pane_add(int ti) { if (tab == 3) burn_add(ti); else sync_add(ti); }
static void pane_add_tile(int i) { for (int k = 0; k < n_trk; k++) if (!trk[k].video && !strcasecmp(view == V_ARTIST ? trk[k].artist : trk[k].album, tiles[i].name)) pane_add(k); }
static struct rect pane_start(void) { return (struct rect){ G.w - BP_W + 45, G.h - TR_H - 40, 90, 27 }; }
static struct rect pane_x(void) { return (struct rect){ G.w - 26, NAV_H + 160, 18, 18 }; }
static struct rect pane_link(void) { return (struct rect){ G.w - BP_W + 8, NAV_H + 282, 160, 18 }; }
static void draw_pane(cairo_t *cr) {
	bool burn = tab == 3; double x0 = G.w - BP_W, bot = G.h - TR_H; int n = burn ? burn_n : sync_n, selr = burn ? burn_sel : sync_sel;
	col(cr, 238, 243, 250, 1); cairo_rectangle(cr, x0, NAV_H, BP_W, bot - NAV_H); cairo_fill(cr);
	col(cr, 169, 183, 201, 1); cairo_rectangle(cr, x0, NAV_H, 1, bot - NAV_H); cairo_fill(cr);
	blit_c(cr, png("png", burn ? "5514" : "5547"), x0 + BP_W / 2.0 - 2, NAV_H + 62);
	char dl[200]; if (burn) { if (drv.present) drive_line(dl, sizeof dl); else snprintf(dl, sizeof dl, "Connect a burner and restart the player"); } else { if (n_devs) snprintf(dl, sizeof dl, "%s", devs[dev_sel >= 0 ? dev_sel : 0].mnt); else snprintf(dl, sizeof dl, "Connect a device"); }
	text(cr, dl, x0 + 6, NAV_H + 128, BP_W - 12, 1, 70, 75, 90);
	col(cr, 205, 215, 230, 1); cairo_rectangle(cr, x0 + 1, NAV_H + 152, BP_W - 1, 1); cairo_fill(cr);
	text(cr, burn ? "Burn List" : "Sync List", x0 + 10, NAV_H + 161, 100, 0, 0, 0, 0); tri_down(cr, x0 + 18 + ui_text_width(F, burn ? "Burn List" : "Sync List"), NAV_H + 168, 20, 20, 20);
	struct rect xr = pane_x(); cairo_set_line_width(cr, 2.4); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); col(cr, n ? 220 : 150, n ? 40 : 150, n ? 30 : 150, 1);
	cairo_move_to(cr, xr.x + 3, xr.y + 4); cairo_line_to(cr, xr.x + 14, xr.y + 15); cairo_move_to(cr, xr.x + 14, xr.y + 4); cairo_line_to(cr, xr.x + 3, xr.y + 15); cairo_stroke(cr);
	double l0 = NAV_H + 184, l1 = bot - 100;
	if (!n) {
		ui_text(cr, ui_font_bold, "Drag items here", x0, NAV_H + 222, BP_W, 1, 0, 0, 0, 1, false);
		text(cr, burn ? "to create a burn list" : "to create a list to sync.", x0, NAV_H + 240, BP_W, 1, 20, 20, 20); if (burn) text(cr, "or", x0, NAV_H + 262, BP_W, 1, 20, 20, 20);
		if (burn) { const char *lk = "Burn 'Now Playing'."; double lw2 = ui_text_width(F, lk);
		text(cr, lk, x0, NAV_H + 282, BP_W, 1, 10, 60, 210); col(cr, 10, 60, 210, 1); cairo_rectangle(cr, x0 + (BP_W - lw2) / 2, NAV_H + 298, lw2, 1); cairo_fill(cr); }
	} else {
		cairo_save(cr); cairo_rectangle(cr, x0 + 1, l0, BP_W - 1, l1 - l0); cairo_clip(cr);
		for (int i = 0; i < n; i++) {
			double ry = l0 + i * 19 - burn_scroll; if (ry > l1 || ry < l0 - 19) continue; int ti = burn ? burn_list[i] : sync_it[i];
			if (i == selr) { rrect(cr, x0 + 5, ry, BP_W - 10, 18, 2); col(cr, 205, 226, 250, 1); cairo_fill(cr); }
			char nb[8], lb[16]; snprintf(nb, sizeof nb, "%d", i + 1); fmt_len(lb, sizeof lb, trk[ti].len);
			text(cr, nb, x0 + 6, ry + 1, 18, 2, 100, 100, 110); text(cr, trk[ti].title, x0 + 28, ry + 1, BP_W - 28 - 44, 0, 0, 0, 0); text(cr, lb, x0 + BP_W - 44, ry + 1, 38, 2, 0, 0, 0);
		}
		cairo_restore(cr);
		if (burn) {
			long long secs = 0, bytes = 0; for (int i = 0; i < burn_n; i++) { secs += trk[burn_list[i]].len; bytes += burn_size[i]; }
			bool dvd = !burn_audio && (!strncmp(drv.mtype, "DVD", 3) || !drv.media); double cap = burn_audio ? 4737.0 : (dvd ? 4.7e9 : 7.0e8), used = burn_audio ? (double)secs : (double)bytes; char cb[80];
			if (burn_audio) snprintf(cb, sizeof cb, "%lld:%02lld of 79:57", secs / 60, secs % 60); else snprintf(cb, sizeof cb, "%.0f MB of %.0f MB", bytes / 1e6, cap / 1e6);
			text(cr, cb, x0 + 10, bot - 96, BP_W - 20, 0, used > cap ? 190 : 0, used > cap ? 30 : 0, used > cap ? 30 : 0);
			rrect(cr, x0 + 10, bot - 78, BP_W - 20, 8, 3); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, 120, 140, 175, 1); cairo_stroke(cr);
			if (used > 0) { rrect(cr, x0 + 11, bot - 77, fmax(5, (BP_W - 22) * fmin(1, used / cap)), 6, 2); if (used > cap) col(cr, 210, 60, 50, 1); else col(cr, 70, 130, 230, 1); cairo_fill(cr); }
		}
	}
	text(cr, disc_status, x0 + 8, bot - 64, BP_W - 16, 0, 60, 70, 90); progress_bar(cr, x0 + 10, bot - 50, BP_W - 20);
	struct rect st = pane_start(); bool en = n > 0 && (burn ? burn_stage == -1 : true);
	ui_button_frame(cr, st.x, st.y, st.w, st.h, ui_button_state(en, hover == 501, false, false));
	blit(cr, png("png", "5255"), st.x + 6, st.y + 3); text(cr, burn ? "Start Burn" : "Start Sync", st.x + 20, st.y + 4, st.w - 20, 1, en ? 0 : 130, en ? 0 : 130, en ? 0 : 130);
}
static void sync_start(void) {
	if (dev_sel < 0 || dev_sel >= n_devs) { snprintf(disc_status, sizeof disc_status, "Connect a device first."); return; }
	static char dest[400], *argv[1100]; int a = 0; static char paths[500][1000];
	snprintf(dest, sizeof dest, "%s/Music", devs[dev_sel].mnt); mkdir_p(dest);
	argv[a++] = "cp"; argv[a++] = "-n"; argv[a++] = "-t"; argv[a++] = dest;
	for (int i = 0; i < sync_n && a < 1090; i++) { snprintf(paths[i % 500], sizeof paths[0], "%s", trk[sync_it[i]].path); argv[a++] = paths[i % 500]; }
	argv[a] = NULL; if (a <= 4) return;
	snprintf(disc_status, sizeof disc_status, "Copying %d files...", a - 4); disc_pct = 0.5;
	spawn_merge_err = false; if (!spawn(P_SYNC, 0, argv)) { snprintf(disc_status, sizeof disc_status, "Could not start the copy."); disc_pct = -1; } 
}
static struct rect rip_btn(void) { return (struct rect){ G.w - 130, G.h - TR_H - 36, 112, 26 }; }
static void draw_rip(cairo_t *cr) {
	double top = LIST_Y, bot = G.h - TR_H;
	/* the drive in the left column, selected */
	rrect(cr, 24, HEAD_Y + 2, 138, 22, 3); col(cr, 232, 238, 247, 1); cairo_fill_preserve(cr); col(cr, 200, 210, 225, 1); cairo_stroke(cr);
	blit(cr, png("png", "5251"), 30, HEAD_Y + 3); { char dn[100]; snprintf(dn, sizeof dn, "%s", drv.present ? (drv.name[0] ? drv.name : "CD Drive") : "No drive"); text(cr, dn, 54, HEAD_Y + 5, 106, 0, 0, 0, 0); }
	double hx = TREE_W + 4; static const double cx[7] = { 0, 40, 190, 255, 330, 480, 630 }; const char *hn[7] = { "", "Title", "Length", "Rating", "Contributing Artist", "Album", "Genre" };
	col(cr, 240, 244, 250, 1); cairo_rectangle(cr, TREE_W, HEAD_Y, G.w - TREE_W, HEAD_H); cairo_fill(cr); col(cr, 205, 214, 228, 1); cairo_rectangle(cr, TREE_W, HEAD_Y + HEAD_H - 1, G.w - TREE_W, 1); cairo_fill(cr);
	col(cr, 205, 214, 228, 1); cairo_rectangle(cr, TREE_W, HEAD_Y, 1, G.h - HEAD_Y - TR_H); cairo_fill(cr);
	ui_checkbox(cr, hx + 3, HEAD_Y + 6, rip_n > 0, rip_n > 0, false, false);
	for (int i = 1; i < 7; i++) { text(cr, hn[i], hx + cx[i] + 4, HEAD_Y + 4, 140, 0, 130, 138, 155); col(cr, 205, 214, 228, 1); cairo_rectangle(cr, hx + cx[i] - 1, HEAD_Y + 3, 1, HEAD_H - 6); cairo_fill(cr); }
	if (!rip_n) text(cr, "To begin, insert an audio CD into the CD drive.", TREE_W, top + 70, G.w - TREE_W, 1, 0, 0, 0);
	for (int i = 0; i < rip_n; i++) {
		double ry = top + i * 22; if (ry > bot - 50) break;
		if (i == rip_sel) { rrect(cr, TREE_W + 4, ry, G.w - TREE_W - 8, 21, 2); col(cr, 224, 235, 250, 1); cairo_fill(cr); }
		ui_checkbox(cr, hx + 3, ry + 4, rip_on[i], true, false, false);
		char tb[32], lb[16]; snprintf(tb, sizeof tb, "Track %d", i + 1); fmt_len(lb, sizeof lb, rip_len[i]);
		text(cr, rip_title[i][0] ? rip_title[i] : tb, hx + cx[1] + 4, ry + 2, cx[2] - cx[1] - 8, 0, 0, 0, 0); text(cr, lb, hx + cx[2] + 4, ry + 2, 60, 0, 0, 0, 0);
		text(cr, rip_artist, hx + cx[4] + 4, ry + 2, cx[5] - cx[4] - 8, 0, 90, 90, 100); text(cr, rip_album, hx + cx[5] + 4, ry + 2, cx[6] - cx[5] - 8, 0, 90, 90, 100);
	}
	text(cr, disc_status, 172, bot - 62, G.w - 320, 0, 60, 70, 90); progress_bar(cr, 172, bot - 44, G.w - 320);
	struct rect b = rip_btn(); ui_button_frame(cr, b.x, b.y, b.w, b.h, ui_button_state(rip_n > 0 && rip_cur < 0, hover == 510, false, false));
	blit(cr, png("png", "5255"), b.x + 8, b.y + 3); text(cr, "Start Rip", b.x + 22, b.y + 4, b.w - 22, 1, rip_n > 0 ? 0 : 130, rip_n > 0 ? 0 : 130, rip_n > 0 ? 0 : 130);
}

/* ---- menus: the tab drop-downs and WMP's own menus (right-click anywhere, or File/View/Play/Tools/Help), with sub-menus ---- */
struct mitem { const char *label; const char *sc; int kind; bool en, on; int id; int sub; };      /* kind: 0 command, 1 radio, 2 check, 3 separator; sub: a menu to open */
enum { MN_NONE, MN_TAB0, MN_TAB1, MN_TAB2, MN_TAB3, MN_TAB4, MN_TAB5, MN_ROOT, MN_FILE, MN_VIEW, MN_PLAY, MN_TOOLS, MN_HELP, MN_DOWNLOAD, MN_PLUGINS, MN_VISUAL, MN_SPEED,
	MN_VOLUME, MN_VIDSIZE, MN_ONLINE, MN_ENH, MN_DISABLED, MN_NPCTX, MN_VIEWBTN1, MN_VIEWBTN2, MN_DVDFEAT, MN_AUDIOTRK, MN_SUBTRK };
#define MI(l, sc_, k, en_, on_, id_, sub_) (struct mitem){ l, sc_, k, en_, on_, id_, sub_ }
#define SEP MI(NULL, NULL, 3, 0, 0, 0, 0)
static int mn_aud_id[16], mn_sub_id[16];                    /* the track ids the Audio / Subtitles menus were built from (disc playback) */
static const char *lang_name(const char *c) {
	static const struct { const char *c, *n; } L[] = { { "eng", "English" }, { "ita", "Italian" }, { "fra", "French" }, { "fre", "French" }, { "deu", "German" }, { "ger", "German" }, { "spa", "Spanish" }, { "por", "Portuguese" },
		{ "jpn", "Japanese" }, { "rus", "Russian" }, { "zho", "Chinese" }, { "chi", "Chinese" }, { "nld", "Dutch" }, { "dut", "Dutch" }, { "pol", "Polish" }, { "kor", "Korean" }, { "swe", "Swedish" }, { "tur", "Turkish" } };
	for (unsigned i = 0; i < sizeof L / sizeof *L; i++) if (!strcmp(c, L[i].c)) return L[i].n;
	return c;
}
static int mn_build(int mn, struct mitem *m) {
	int n = 0; bool playing = is_playing;
	switch (mn) {
	case MN_TAB3: m[n++] = MI("Audio CD", NULL, 1, 1, burn_audio, 1000, 0); m[n++] = MI("Data CD or DVD", NULL, 1, 1, !burn_audio, 1001, 0); m[n++] = SEP;
		m[n++] = MI("Eject Disc After Burning", NULL, 2, 1, burn_eject, 1002, 0); m[n++] = MI("Apply Volume Leveling Across Tracks on Audio CDs", NULL, 2, 1, burn_level, 1003, 0); m[n++] = SEP;
		m[n++] = MI("More Options...", NULL, 0, 1, 0, 1004, 0); m[n++] = MI("Help with Burning", NULL, 0, 1, 0, 1005, 0); break;
	case MN_TAB4: m[n++] = MI("Refresh Devices", NULL, 0, 1, 0, 1010, 0); m[n++] = MI("More Options...", NULL, 0, 1, 0, 1011, 0); m[n++] = MI("Help with Sync", NULL, 0, 1, 0, 1012, 0); break;
	case MN_TAB2: m[n++] = MI("Rip to FLAC (lossless)", NULL, 1, 1, !rip_fmt, 1020, 0); m[n++] = MI("Rip to Opus (192 kbps)", NULL, 1, 1, rip_fmt, 1021, 0); m[n++] = SEP;
		m[n++] = MI("Refresh Disc", NULL, 0, 1, 0, 1022, 0); m[n++] = MI("More Options...", NULL, 0, 1, 0, 1023, 0); m[n++] = MI("Help with Ripping", NULL, 0, 1, 0, 1024, 0); break;
	case MN_TAB0: m[n++] = MI("Visualizations", NULL, 0, 1, 0, 0, MN_VISUAL); m[n++] = MI("Full Screen", "Alt+Enter", 0, 1, 0, 2026, 0); break;
	case MN_VIEWBTN1: m[n++] = MI("Hide Navigation Pane", NULL, 0, 1, 0, 2100, 0); m[n++] = MI("Show List Pane", NULL, 0, 1, 0, 2101, 0); m[n++] = SEP; m[n++] = MI("Show Classic Menus", NULL, 0, 1, 0, 2056, 0); m[n++] = MI("Choose Columns...", NULL, 0, 1, 0, 2025, 0); break;
	case MN_VIEWBTN2: m[n++] = MI("Icon", NULL, 0, 0, 0, 2102, 0); m[n++] = MI("Expanded Tile", NULL, 5 * 0 + 5, 1, !view_details, 2103, 0); m[n++] = MI("Details", NULL, 0, 1, view_details, 2104, 0); break;
	case MN_VISUAL: for (int i = 0; i < NVIS; i++) m[n++] = MI(vis_names[i], NULL, 1, 1, vis_mode == i, 1030 + i, 0); break;
	case MN_ROOT: m[n++] = MI("File", NULL, 0, 1, 0, 0, MN_FILE); m[n++] = MI("View", NULL, 0, 1, 0, 0, MN_VIEW); m[n++] = MI("Play", NULL, 0, 1, 0, 0, MN_PLAY); m[n++] = MI("Tools", NULL, 0, 1, 0, 0, MN_TOOLS); m[n++] = MI("Help", NULL, 0, 1, 0, 0, MN_HELP); m[n++] = SEP; m[n++] = MI("Show Classic Menus", NULL, 0, 1, 0, 2056, 0); break;
	case MN_NPCTX: m[n++] = MI("Visualizations", NULL, 0, 1, 0, 0, MN_VISUAL); m[n++] = MI("Full Screen", "Alt+Enter", 0, 1, 0, 2026, 0); m[n++] = MI("Video Size", NULL, 0, 1, 0, 0, MN_VIDSIZE); m[n++] = SEP;
		m[n++] = MI("File", NULL, 0, 1, 0, 0, MN_FILE); m[n++] = MI("View", NULL, 0, 1, 0, 0, MN_VIEW); m[n++] = MI("Play", NULL, 0, 1, 0, 0, MN_PLAY); m[n++] = MI("Tools", NULL, 0, 1, 0, 0, MN_TOOLS); m[n++] = MI("Help", NULL, 0, 1, 0, 0, MN_HELP); break;
	case MN_FILE: { static char rec[200]; { const char *b = strrchr(last_path, '/'); snprintf(rec, sizeof rec, "%s", last_path[0] ? last_path : "(no recent files)"); if (last_path[0] && b) snprintf(rec, sizeof rec, "...%s", b); }
		m[n++] = MI("Open...", "Ctrl+O", 0, 1, 0, 2001, 0); m[n++] = MI("Open URL...", "Ctrl+U", 0, 1, 0, 2002, 0); m[n++] = MI("Save As...", NULL, 0, 0, 0, 2003, 0); m[n++] = MI("Close", "Ctrl+W", 0, 1, 0, 2004, 0); m[n++] = SEP;
		m[n++] = MI("Create Playlist", "Ctrl+N", 0, 1, 0, 2005, 0); m[n++] = MI("Create Auto Playlist", NULL, 0, 1, 0, 2006, 0); m[n++] = MI("Save Now Playing List", NULL, 0, 0, 0, 2007, 0); m[n++] = MI("Save Now Playing List As...", NULL, 0, n_queue > 0, 0, 2008, 0); m[n++] = SEP;
		m[n++] = MI("Add to Library...", "F3", 0, 1, 0, 2009, 0); m[n++] = SEP; m[n++] = MI("Properties", NULL, 0, 1, 0, 2010, 0); m[n++] = MI("Work Offline", NULL, 2, 1, work_offline, 2011, 0); m[n++] = SEP;
		m[n++] = MI(rec, NULL, 0, last_path[0] != 0, 0, 2012, 0); m[n++] = SEP; m[n++] = MI("Exit", NULL, 0, 1, 0, 2013, 0); break; }
	case MN_VIEW: m[n++] = MI("Full Mode", "Ctrl+1", 1, 1, 1, 2020, 0); m[n++] = MI("Skin Mode", "Ctrl+2", 0, 1, 0, 2021, 0); m[n++] = MI("Skin Chooser", NULL, 0, 1, 0, 2022, 0); m[n++] = MI("Classic Menus", "Ctrl+M", 0, 1, 0, 2023, 0);
		m[n++] = MI("Online Stores", NULL, 0, 1, 0, 0, MN_ONLINE); m[n++] = SEP; m[n++] = MI("Plug-ins", NULL, 0, 1, 0, 0, MN_PLUGINS); m[n++] = MI("Enhancements", NULL, 0, 1, 0, 0, MN_ENH);
		m[n++] = MI("DVD Features", NULL, 0, disc_play && drv.kind == 2, 0, 0, MN_DVDFEAT); m[n++] = MI("Switch to Other Program", NULL, 0, 0, 0, 0, MN_DISABLED); m[n++] = MI("File Markers", NULL, 0, 0, 0, 0, MN_DISABLED); m[n++] = MI("Statistics", NULL, 0, 1, 0, 2024, 0); m[n++] = MI("Choose Columns...", NULL, 0, 1, 0, 2025, 0); m[n++] = SEP;
		m[n++] = MI("Full Screen", "Alt+Enter", 0, playing || tab == 0, 0, 2026, 0); m[n++] = MI("Refresh", "F5", 0, 1, 0, 2027, 0); m[n++] = MI("Video Size", NULL, 0, 1, 0, 0, MN_VIDSIZE); break;
	case MN_PLAY: m[n++] = MI("Play/Pause", "Ctrl+P", 0, 1, 0, 2030, 0); m[n++] = MI("Stop", "Ctrl+S", 0, playing, 0, 2031, 0); m[n++] = MI("Play Speed", NULL, 0, 1, 0, 0, MN_SPEED); m[n++] = SEP;
		m[n++] = MI("DVD, VCD or CD Audio", NULL, 0, drv.present && drv.media && drv.kind >= 1 && drv.kind <= 3, 0, 2110, 0); m[n++] = SEP; m[n++] = MI("Previous", "Ctrl+B", 0, playing, 0, 2032, 0); m[n++] = MI("Next", "Ctrl+F", 0, playing, 0, 2033, 0);
		m[n++] = MI("Rewind", "Ctrl+Shift+B", 0, playing, 0, 2034, 0); m[n++] = MI("Fast Forward", "Ctrl+Shift+F", 0, playing, 0, 2035, 0); m[n++] = SEP;
		m[n++] = MI("Shuffle", "Ctrl+H", 2, 1, shuffle_on, 2036, 0); m[n++] = MI("Repeat", "Ctrl+T", 2, 1, repeat_on, 2037, 0); m[n++] = SEP;
		m[n++] = MI("Audio and Language Tracks", NULL, 0, disc_play, 0, 0, MN_AUDIOTRK); m[n++] = MI("Lyrics, Captions, and Subtitles", NULL, 0, disc_play, 0, 0, MN_SUBTRK); m[n++] = MI("Volume", NULL, 0, 1, 0, 0, MN_VOLUME); m[n++] = SEP; m[n++] = MI("Eject", "Ctrl+J", 0, 1, 0, 2038, 0); break;
	case MN_TOOLS: m[n++] = MI("Download", NULL, 0, 1, 0, 0, MN_DOWNLOAD); m[n++] = MI("Apply Media Information Changes", NULL, 0, 1, 0, 2043, 0); m[n++] = SEP; m[n++] = MI("Plug-ins", NULL, 0, 1, 0, 0, MN_PLUGINS); m[n++] = SEP; m[n++] = MI("Options...", NULL, 0, 1, 0, 2044, 0); break;
	case MN_DOWNLOAD: m[n++] = MI("Visualizations", NULL, 0, 1, 0, 2040, 0); m[n++] = MI("Plug-ins", NULL, 0, 1, 0, 2041, 0); m[n++] = MI("Skins", NULL, 0, 1, 0, 2042, 0); break;
	case MN_PLUGINS: m[n++] = MI("Download Plug-ins", NULL, 0, 1, 0, 2041, 0); m[n++] = MI("Options...", NULL, 0, 1, 0, 2044, 0); break;
	case MN_HELP: m[n++] = MI("Wayhorn Media Player Help", "F1", 0, 1, 0, 2050, 0); m[n++] = SEP; m[n++] = MI("Wayhorn Media Player Online", NULL, 0, 1, 0, 2051, 0); m[n++] = MI("Check for Updates...", NULL, 0, 1, 0, 2052, 0);
		m[n++] = MI("Privacy Statement Online", NULL, 0, 1, 0, 2053, 0); m[n++] = MI("Troubleshooting Online", NULL, 0, 1, 0, 2054, 0); m[n++] = MI("About Wayhorn Media Player", NULL, 0, 1, 0, 2055, 0); break;
	case MN_SPEED: m[n++] = MI("Fast", NULL, 1, 1, play_rate > 1.2, 2060, 0); m[n++] = MI("Normal", NULL, 1, 1, play_rate == 1.0, 2061, 0); m[n++] = MI("Slow", NULL, 1, 1, play_rate < 0.9, 2062, 0); break;
	case MN_DVDFEAT: m[n++] = MI("Title Menu", NULL, 0, 1, 0, 2111, 0); m[n++] = MI("DVD Menu", NULL, 0, 1, 0, 2112, 0); m[n++] = SEP;
		m[n++] = MI("Audio Menu", NULL, 0, 1, 0, 2113, 0); m[n++] = MI("Subtitle Menu", NULL, 0, 1, 0, 2114, 0); m[n++] = MI("Angle Menu", NULL, 0, 1, 0, 2115, 0); m[n++] = SEP; m[n++] = MI("Resume", NULL, 0, 1, 0, 2116, 0); break;
	case MN_AUDIOTRK: case MN_SUBTRK: { static struct wd_track tk[16]; static char lb[16][110]; bool au = mn == MN_AUDIOTRK; int nt = disc_play ? wd_tracks(au ? "audio" : "sub", tk, 16) : 0; bool any = false;
		for (int i = 0; i < nt; i++) if (tk[i].selected) any = true;
		if (!au) m[n++] = MI("Off", NULL, 1, 1, !any, 2159, 0);
		for (int i = 0; i < nt; i++) {
			const char *ln = tk[i].lang[0] ? lang_name(tk[i].lang) : "Track"; snprintf(lb[i], sizeof lb[i], "%s%s%s%s%s%s", ln, tk[i].title[0] ? " - " : "", tk[i].title, tk[i].codec[0] ? " (" : "", tk[i].codec, tk[i].codec[0] ? ")" : "");
			(au ? mn_aud_id : mn_sub_id)[i] = tk[i].id; m[n++] = MI(lb[i], NULL, 1, 1, tk[i].selected, (au ? 2120 : 2160) + i, 0);
		}
		if (!nt) m[n++] = MI(au ? "No audio tracks" : "No subtitles", NULL, 0, 0, 0, 0, 0);
		break; }
	case MN_VOLUME: m[n++] = MI("Up", NULL, 0, 1, 0, 2070, 0); m[n++] = MI("Down", NULL, 0, 1, 0, 2071, 0); m[n++] = MI("Mute", "F7", 2, 1, muted, 2072, 0); break;
	case MN_VIDSIZE: m[n++] = MI("Fit to Player on Playback", NULL, 2, 1, 1, 2080, 0); m[n++] = MI("Full Screen", "Alt+Enter", 0, 1, 0, 2026, 0); break;
	case MN_ONLINE: m[n++] = MI("Browse All Online Stores", NULL, 0, 1, 0, 2090, 0); break;
	case MN_ENH: m[n++] = MI("Show Enhancements", NULL, 0, 1, 0, 2091, 0); m[n++] = MI("Graphic Equalizer", NULL, 0, 1, 0, 2092, 0); m[n++] = MI("Quiet Mode", NULL, 0, 1, 0, 2093, 0); break;
	default: break;
	}
	return n;
}
struct mopen { int mn; double x, y, w, h; int hover; };
static struct mopen mo[4]; static int n_mo;
static void mn_size(struct mopen *o) {
	struct mitem m[32]; int n = mn_build(o->mn, m); double w = 150, h = 6;
	for (int i = 0; i < n; i++) { if (m[i].kind == 3) { h += 7; continue; } h += 23; double tw = ui_text_width(F, m[i].label) + 74 + (m[i].sc ? ui_text_width(F, m[i].sc) + 28 : 0); if (tw > w) w = tw; }
	o->w = w; o->h = h;
}
static void menu_open_at(int mn, double x, double y) {
	n_mo = 1; mo[0] = (struct mopen){ mn, x, y, 0, 0, -1 }; mn_size(&mo[0]);
	if (mo[0].x + mo[0].w > G.w - 4) mo[0].x = G.w - mo[0].w - 4; if (mo[0].y + mo[0].h > G.h - 4) mo[0].y = G.h - mo[0].h - 4; if (mo[0].x < 2) mo[0].x = 2; if (mo[0].y < 2) mo[0].y = 2;
}
static void menu_close(void) { n_mo = 0; }
static double mn_item_y(struct mopen *o, int idx) { struct mitem m[32]; mn_build(o->mn, m); double y = o->y + 4; for (int i = 0; i < idx; i++) y += m[i].kind == 3 ? 7 : 23; return y; }
static void menu_push_sub(int level, int idx, int sub) {
	if (level >= 3) return; struct mopen *p = &mo[level]; struct mopen o = { sub, 0, mn_item_y(p, idx) - 3, 0, 0, -1 }; mn_size(&o);
	o.x = p->x + p->w - 3; if (o.x + o.w > G.w - 2) o.x = p->x - o.w + 3; if (o.y + o.h > G.h - 4) o.y = G.h - o.h - 4; if (o.y < 2) o.y = 2;
	mo[level + 1] = o; n_mo = level + 2;
}
static void draw_menus(cairo_t *cr) {
	for (int k = 0; k < n_mo; k++) {
		struct mopen *r = &mo[k]; struct mitem m[32]; int n = mn_build(r->mn, m); if (!n) continue;
		for (int i = 3; i >= 1; i--) { rrect(cr, r->x + i, r->y + i + 1, r->w, r->h, 3); col(cr, 0, 0, 0, 0.06); cairo_fill(cr); }          /* the soft drop shadow */
		rrect(cr, r->x + .5, r->y + .5, r->w - 1, r->h - 1, 3); col(cr, 250, 250, 252, 1); cairo_fill_preserve(cr); col(cr, 140, 145, 155, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		col(cr, 227, 229, 233, 1); cairo_rectangle(cr, r->x + 27, r->y + 2, 1, r->h - 4); cairo_fill(cr);
		double y = r->y + 4;
		for (int i = 0; i < n; i++) {
			if (m[i].kind == 3) { col(cr, 215, 218, 224, 1); cairo_rectangle(cr, r->x + 30, y + 3, r->w - 36, 1); cairo_fill(cr); y += 7; continue; }
			double tc = m[i].en ? 0 : 140;
			if (r->hover == i && m[i].en) { rrect(cr, r->x + 3, y, r->w - 6, 22, 3); cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + 22); cairo_pattern_add_color_stop_rgb(g, 0, 238 / 255., 245 / 255., 253 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 205 / 255., 224 / 255., 247 / 255.); cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); col(cr, 160, 190, 230, 1); cairo_stroke(cr); }
			if (m[i].kind == 1 && m[i].on) { cairo_arc(cr, r->x + 14, y + 11, 3.6, 0, 2 * M_PI); dk_text_src(cr, 0.12, 0.24, 0.63); cairo_fill(cr); }
			if (m[i].kind == 2 && m[i].on) { cairo_move_to(cr, r->x + 8, y + 11); cairo_rel_line_to(cr, 3.5, 4); cairo_rel_line_to(cr, 7, -9); dk_text_src(cr, 0.10, 0.29, 0.75); cairo_set_line_width(cr, 2.2); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); cairo_stroke(cr); }
			if (m[i].kind == 5 || (m[i].id == 2104 && m[i].on)) ui_text(cr, ui_font_bold, m[i].label, r->x + 34, y + 3, r->w - 40, 0, tc / 255., tc / 255., tc / 255., 1, false); else
			text(cr, m[i].label, r->x + 34, y + 3, r->w - 40, 0, tc, tc, tc);
			if (m[i].sc) text(cr, m[i].sc, r->x, y + 3, r->w - 28, 2, tc, tc, tc);
			if (m[i].sub) { cairo_move_to(cr, r->x + r->w - 14, y + 7); cairo_rel_line_to(cr, 0, 9); cairo_rel_line_to(cr, 5, -4.5); cairo_close_path(cr); { double v = m[i].en ? 0.08 : 0.59; dk_text_src(cr, v, v, v); }; cairo_fill(cr); }
			y += 23;
		}
	}
}
static int menu_hit(double x, double y) {                                    /* 5000 + level*100 + item; 5999 on a separator or the margin; -1 outside every menu */
	for (int k = n_mo - 1; k >= 0; k--) {
		struct mopen *r = &mo[k]; if (x < r->x || x >= r->x + r->w || y < r->y || y >= r->y + r->h) continue;
		struct mitem m[32]; int n = mn_build(r->mn, m); double yy = r->y + 4;
		for (int i = 0; i < n; i++) { double h = m[i].kind == 3 ? 7 : 23; if (y >= yy && y < yy + h) return m[i].kind == 3 ? 5999 : 5000 + k * 100 + i; yy += h; }
		return 5999;
	}
	return -1;
}
static void menu_action(int id) {
	switch (id) {
	case 1000: burn_audio = true; break; case 1001: burn_audio = false; break; case 1002: burn_eject = !burn_eject; break; case 1003: burn_level = !burn_level; break;
	case 1010: devs_scan(); break; case 1020: rip_fmt = 0; break; case 1021: rip_fmt = 1; break; case 1022: drive_probe(); rip_start(); break;
	case 1004: case 1005: case 1011: case 1012: case 1023: case 1024: case 2003: case 2006: case 2007: case 2010: case 2022: case 2023: case 2024: case 2025: case 2040: case 2041: case 2042: case 2043: case 2044:
	case 2050: case 2051: case 2052: case 2053: case 2054: case 2056: case 2080: case 2090: case 2091: case 2092: case 2093:
		snprintf(disc_status, sizeof disc_status, "That page is not available in Wayhorn yet."); snprintf(yt_status, sizeof yt_status, "That page is not available in Wayhorn yet."); break;
	case 2001: open_dialog(0); break; case 2002: open_dialog(1); break; case 2009: open_dialog(2); break;
	case 2004: player_stop(); n_queue = 0; q_pos = -1; break;
	case 2005: { int ni = pl_create("Untitled playlist"); if (ni >= 0) { cur_pl = ni; view = V_PLAYLIST; drill[0] = 0; scroll_y = 0; sel = -1; tab = 1; rebuild(); } break; }
	case 2008: { time_t tn = time(NULL); struct tm tm; localtime_r(&tn, &tm); char nm[100]; strftime(nm, sizeof nm, "Now Playing %Y-%m-%d %H.%M", &tm); int ni = pl_create(nm); if (ni >= 0) { for (int i = 0; i < n_queue; i++) if (queue[i] >= 0 && queue[i] < YT_BASE) pl_add(ni, queue[i]); cur_pl = ni; } break; }
	case 2011: work_offline = !work_offline; break;
	case 2012: if (last_path[0]) { char *a1[1] = { last_path }; open_paths(a1, 1); } break;
	case 2013: G.running = false; break;
	case 2020: set_skin(false); break; case 2021: set_skin(true); break;
	case 2100: case 2101: snprintf(disc_status, sizeof disc_status, "That page is not available in Wayhorn yet."); break;
	case 2103: view_details = false; scroll_y = 0; rebuild(); break; case 2104: view_details = true; scroll_y = 0; rebuild(); break;
	case 2026: if (tab != 0) tab = 0; set_fullscreen(!fs_on); break;
	case 2027: rescan_dir(music_dir()); rebuild(); break;
	case 2030: toggle_pause(); break; case 2031: player_stop(); break;
	case 2110: if (drv.kind >= 2 && drv.kind <= 3) play_disc(); else if (drv.kind == 1) play_audio_cd(0); break;
	case 2111: wd_dvd_menu("title-menu"); break; case 2112: wd_dvd_menu("root"); break; case 2113: wd_dvd_menu("audio-menu"); break;
	case 2114: wd_dvd_menu("sub-menu"); break; case 2115: wd_dvd_menu("angle-menu"); break; case 2116: wd_nav("prev"); break;
	case 2159: wd_set_track("sub", 0); break;
	case 2120 ... 2135: wd_set_track("audio", mn_aud_id[id - 2120]); break;
	case 2160 ... 2175: wd_set_track("sub", mn_sub_id[id - 2160]); break;
	case 2032: if (is_playing) next_track(-1); break; case 2033: if (is_playing) next_track(1); break;
	case 2034: if (is_playing && dur_ns > 0) { pos_ns = fmax(0, pos_ns - 10 * GST_SECOND); seek_to((double)pos_ns / dur_ns); } break;
	case 2035: if (is_playing && dur_ns > 0) { pos_ns = fmin(dur_ns, pos_ns + 10 * GST_SECOND); seek_to((double)pos_ns / dur_ns); } break;
	case 2036: shuffle_on = !shuffle_on; break; case 2037: repeat_on = !repeat_on; break;
	case 2038: { if (disc_play) player_stop(); char *argv[] = { "eject", NULL }; spawn_merge_err = false; spawn(P_ENC, -1, argv); break; }
	case 2055: about_open = true; break;
	case 2060: case 2061: case 2062: { play_rate = id == 2060 ? 1.5 : id == 2062 ? 0.75 : 1.0; if (pipe_ && is_playing) gst_element_seek(pipe_, play_rate, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE, GST_SEEK_TYPE_SET, pos_ns, GST_SEEK_TYPE_NONE, 0); break; }
	case 2070: set_volume(volume + 0.1); break; case 2071: set_volume(volume - 0.1); break; case 2072: muted = !muted; set_volume(volume); break;
	default: if (id >= 1030 && id < 1030 + NVIS) { vis_mode = id - 1030; vis_hint_until = now_ms() + 2500; if (is_playing && pipe_) restart_for_vis(); } break;
	}
}


/* ---------- Now Playing: the video (or visualisation, or album art) and the play queue ---------- */
#define NP_W 178
static double np_scroll;
static bool item_info(int ti, const char **title, const char **artist, int *len) {
	if (ti >= YT_BASE) { int i = ti - YT_BASE; if (i >= n_yt) return false; *title = yt[i].title; *artist = yt[i].artist; *len = yt[i].len; return true; }
	if (ti < 0 || ti >= n_trk) return false; *title = trk[ti].title; *artist = trk[ti].artist; *len = trk[ti].len; return true;
}
static double vr_x, vr_y, vr_sc = 1;                 /* where the video was last drawn: the DVD menu follows the pointer through it */
static void draw_frame_fit(cairo_t *cr, cairo_surface_t *f, double x, double y, double w, double h) {
	double fw = cairo_image_surface_get_width(f), fh = cairo_image_surface_get_height(f), sc = fmin(w / fw, h / fh);
	vr_x = x + (w - fw * sc) / 2; vr_y = y + (h - fh * sc) / 2; vr_sc = sc;
	cairo_save(cr); cairo_translate(cr, x + (w - fw * sc) / 2, y + (h - fh * sc) / 2); cairo_scale(cr, sc, sc);
	cairo_set_source_surface(cr, f, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR); cairo_paint(cr); cairo_restore(cr);
}
static struct rect np_clear_rect(void) { return (struct rect){ G.w - 24, NAV_H + 207, 18, 18 }; }
static struct rect np_save_rect(void) { return (struct rect){ G.w - NP_W + 4, NAV_H + 203, 100, 24 }; }
static void draw_np(cairo_t *cr) {
	double ax = 0, ay = NAV_H, aw = fs_on ? G.w : G.w - NP_W, ah = (fs_on ? G.h : G.h - TR_H) - ay;
	if (fs_on) { ay = 0; ah = G.h; }
	col(cr, 0, 0, 0, 1); cairo_rectangle(cr, ax, ay, aw, ah); cairo_fill(cr);                 /* the stage is plain black, as in WMP11 */
	const char *tt = NULL, *ar = NULL; int ln = 0; bool have = playing_trk >= 0 ? item_info(playing_trk, &tt, &ar, &ln) : playing_yt >= 0 ? item_info(YT_BASE + playing_yt, &tt, &ar, &ln) : false;
	cairo_surface_t *vf = disc_play ? wd_frame() : vframe;
	if (is_playing && vf) {
		draw_frame_fit(cr, vf, ax, ay, aw, ah);
	} else if (disc_play && disc_pk == 1) {                    /* an audio CD: the cover and the track */
		cairo_surface_t *art = png("png", "ART.PNG");
		if (art) { double s2 = fmin(1.6, fmin(aw - 120, ah - 120) / fmax(cairo_image_surface_get_width(art), cairo_image_surface_get_height(art))); cairo_save(cr); cairo_translate(cr, ax + aw / 2 - cairo_image_surface_get_width(art) * s2 / 2, ay + ah / 2 - cairo_image_surface_get_height(art) * s2 / 2); cairo_scale(cr, s2, s2); cairo_set_source_surface(cr, art, 0, 0); cairo_paint(cr); cairo_restore(cr); }
		char tn[160]; if (rip_n == cd_nc && disc_cur < rip_n && rip_title[disc_cur][0]) snprintf(tn, sizeof tn, "%s", rip_title[disc_cur]); else snprintf(tn, sizeof tn, "Track %d", disc_cur + 1);
		if (!fs_on) { text(cr, tn, ax + 16, ay + ah - 44, aw - 32, 0, 235, 240, 250); text(cr, rip_n == cd_nc && rip_artist[0] ? rip_artist : "Audio CD", ax + 16, ay + ah - 26, aw - 32, 0, 150, 165, 200); }
	} else if (have) {                                         /* audio without a visualisation: the cover and the title */
		cairo_surface_t *art = playing_trk >= 0 ? album_art(trk[playing_trk].path) : NULL; if (!art) art = png("png", "ART.PNG");
		if (art) { double s = fmin(1.6, fmin(aw - 120, ah - 120) / fmax(cairo_image_surface_get_width(art), cairo_image_surface_get_height(art))); cairo_save(cr); cairo_translate(cr, ax + aw / 2 - cairo_image_surface_get_width(art) * s / 2, ay + ah / 2 - cairo_image_surface_get_height(art) * s / 2 - 20); cairo_scale(cr, s, s); cairo_set_source_surface(cr, art, 0, 0); cairo_paint(cr); cairo_restore(cr); }
		if (!fs_on) { text(cr, tt, ax + 16, ay + ah - 44, aw - 32, 0, 235, 240, 250); text(cr, ar, ax + 16, ay + ah - 26, aw - 32, 0, 150, 165, 200); }
	}
	if (!fs_on && now_ms() < vis_hint_until) { char vb[80]; snprintf(vb, sizeof vb, "Visualization: %s", vis_names[vis_mode]); text(cr, vb, ax + 12, ay + 8, aw - 24, 0, 200, 210, 235); }
	if (fs_on) return;
	/* the list pane: the item's icon and totals, then the Now Playing list */
	double px0 = G.w - NP_W, bot = G.h - TR_H;
	col(cr, 238, 243, 250, 1); cairo_rectangle(cr, px0, NAV_H, NP_W, bot - NAV_H); cairo_fill(cr);
	col(cr, 169, 183, 201, 1); cairo_rectangle(cr, px0, NAV_H, 1, bot - NAV_H); cairo_fill(cr);
	cairo_move_to(cr, px0 + NP_W - 22, NAV_H + 12); cairo_rel_line_to(cr, 8, 0); cairo_rel_line_to(cr, 0, -4); cairo_rel_line_to(cr, 8, 7); cairo_rel_line_to(cr, -8, 7); cairo_rel_line_to(cr, 0, -4); cairo_rel_line_to(cr, -8, 0); cairo_close_path(cr); col(cr, 30, 150, 230, 1); cairo_fill(cr);   /* the way back to the Library */
	if (playing_trk >= 0 && is_playing) {                          /* the cover of what plays, its stars and its title, as the real pane shows them */
		cairo_surface_t *art = album_art(trk[playing_trk].path); if (!art) art = png("png", "ART.PNG");
		if (art) { double aw = cairo_image_surface_get_width(art), ah = cairo_image_surface_get_height(art), sc = 96.0 / fmax(aw, ah), ax2 = px0 + (NP_W - aw * sc) / 2, ay2 = NAV_H + 14;
			col(cr, 0, 0, 0, 0.16); cairo_rectangle(cr, ax2 + 2, ay2 + 3, aw * sc, ah * sc); cairo_fill(cr); col(cr, 0, 0, 0, 0.08); cairo_rectangle(cr, ax2 + 4, ay2 + 5, aw * sc, ah * sc); cairo_fill(cr);
			cairo_save(cr); cairo_translate(cr, ax2, ay2); cairo_scale(cr, sc, sc); cairo_set_source_surface(cr, art, 0, 0); cairo_paint(cr); cairo_restore(cr); }
		stars(cr, px0 + NP_W / 2.0 - 35, NAV_H + 124, trk[playing_trk].rating);
		text(cr, trk[playing_trk].title, px0 + 6, NAV_H + 146, NP_W - 12, 1, 20, 110, 225);
	} else {
		cairo_surface_t *ic = png("png", "5513"); if (ic) blit_c(cr, ic, px0 + NP_W / 2.0, NAV_H + 64);
		int secs = 0; for (int i = 0; i < n_queue; i++) { const char *t2, *a2; int l2; if (item_info(queue[i], &t2, &a2, &l2)) secs += l2; }
		char b1[40], b2[40]; snprintf(b1, sizeof b1, "%d item%s", n_queue, n_queue == 1 ? "" : "s"); int mins = (secs + 30) / 60; snprintf(b2, sizeof b2, "%d minute%s", mins, mins == 1 ? "" : "s");
		if (disc_play && disc_pk == 1) { snprintf(b1, sizeof b1, "Audio CD"); snprintf(b2, sizeof b2, "%d track%s", cd_nc, cd_nc == 1 ? "" : "s"); }
		else if (disc_play) { snprintf(b1, sizeof b1, "%s", drv.kind == 3 ? "Blu-ray Disc" : "DVD"); if (dur_ns > 0) { int m2 = (int)(dur_ns / GST_SECOND / 60); snprintf(b2, sizeof b2, "%d minute%s", m2, m2 == 1 ? "" : "s"); } else b2[0] = 0; }
		text(cr, b1, px0, NAV_H + 128, NP_W, 1, 80, 85, 95); text(cr, b2, px0, NAV_H + 146, NP_W, 1, 80, 85, 95);
	}
	col(cr, 205, 215, 230, 1); cairo_rectangle(cr, px0 + 1, NAV_H + 200, NP_W - 1, 1); cairo_fill(cr);
	text(cr, "Now Playing", px0 + 10, NAV_H + 208, 100, 0, 0, 0, 0); { double ax2 = px0 + 10 + ui_text_width(F, "Now Playing") + 8; cairo_move_to(cr, ax2, NAV_H + 215); cairo_rel_line_to(cr, 7, 0); cairo_rel_line_to(cr, -3.5, 4); cairo_close_path(cr); col(cr, 20, 20, 20, 1); cairo_fill(cr); }
	struct rect cl = np_clear_rect(); cairo_set_line_width(cr, 2.4); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); col(cr, n_queue ? 220 : 200, n_queue ? 40 : 160, n_queue ? 30 : 160, 1);
	cairo_move_to(cr, cl.x + 3, cl.y + 4); cairo_line_to(cr, cl.x + 14, cl.y + 15); cairo_move_to(cr, cl.x + 14, cl.y + 4); cairo_line_to(cr, cl.x + 3, cl.y + 15); cairo_stroke(cr);
	cairo_save(cr); cairo_rectangle(cr, px0 + 1, NAV_H + 228, NP_W - 1, bot - NAV_H - 228); cairo_clip(cr);
	for (int i = 0; i < n_queue; i++) {
		double ry = NAV_H + 232 + i * 19 - np_scroll; if (ry > bot || ry < NAV_H + 220) continue;
		const char *t2, *a2; int l2; if (!item_info(queue[i], &t2, &a2, &l2)) continue;
		if (i == np_sel || i == hover_np) { rrect(cr, px0 + 3, ry - 1, NP_W - 6, 19, 3); if (i == np_sel) col(cr, 205, 226, 250, 1); else col(cr, 226, 235, 248, 1); cairo_fill_preserve(cr); col(cr, i == np_sel ? 150 : 195, i == np_sel ? 175 : 210, i == np_sel ? 215 : 232, 1); cairo_stroke(cr); }
		if (i == q_pos && is_playing) { cairo_move_to(cr, px0 + 4, ry + 5); cairo_rel_line_to(cr, 0, 7); cairo_rel_line_to(cr, 4, -3.5); cairo_close_path(cr); col(cr, 30, 120, 230, 1); cairo_fill(cr); }
		text(cr, t2, px0 + 12, ry, NP_W - 18, 0, 20, 110, 225);
	}
	if (disc_play && disc_pk == 1 && !n_queue) {
		for (int i = 0; i < cd_nc; i++) { double ry = NAV_H + 232 + i * 19; if (ry > bot) break; char tn[160], ln[16]; if (rip_n == cd_nc && rip_title[i][0]) snprintf(tn, sizeof tn, "%s", rip_title[i]); else snprintf(tn, sizeof tn, "Track %d", i + 1);
			if (hover == 2500 + i) { rrect(cr, px0 + 3, ry - 1, NP_W - 6, 19, 3); col(cr, 226, 235, 248, 1); cairo_fill(cr); }
			if (i == disc_cur) { cairo_move_to(cr, px0 + 4, ry + 5); cairo_rel_line_to(cr, 0, 7); cairo_rel_line_to(cr, 4, -3.5); cairo_close_path(cr); col(cr, 30, 120, 230, 1); cairo_fill(cr); }
			double t1 = i + 1 < cd_nc ? cd_st[i + 1] : cd_end; fmt_len(ln, sizeof ln, (int)(t1 - cd_st[i] + 0.5)); text(cr, tn, px0 + 12, ry, NP_W - 62, 0, 20, 110, 225); text(cr, ln, px0 + NP_W - 46, ry, 40, 2, 90, 100, 120); }
	} else if (disc_play && !n_queue) { double ry = NAV_H + 232; cairo_move_to(cr, px0 + 4, ry + 5); cairo_rel_line_to(cr, 0, 7); cairo_rel_line_to(cr, 4, -3.5); cairo_close_path(cr); col(cr, 30, 120, 230, 1); cairo_fill(cr); text(cr, disc_name, px0 + 12, ry, NP_W - 18, 0, 20, 110, 225); }
	else if (!n_queue) text(cr, "The list is empty.", px0 + 12, NAV_H + 236, NP_W - 20, 0, 110, 120, 140);
	cairo_restore(cr);
}

/* ---------- MPRIS: the taskbar's Windows Media Player toolbar and media keys talk to us over D-Bus ---------- */
static GDBusConnection *mpris_bus; static guint mpris_own;
static const char *mpris_xml =
"<node>"
" <interface name='org.mpris.MediaPlayer2'>"
"  <method name='Raise'/><method name='Quit'/>"
"  <property name='CanQuit' type='b' access='read'/><property name='CanRaise' type='b' access='read'/><property name='HasTrackList' type='b' access='read'/>"
"  <property name='Identity' type='s' access='read'/><property name='DesktopEntry' type='s' access='read'/>"
"  <property name='SupportedUriSchemes' type='as' access='read'/><property name='SupportedMimeTypes' type='as' access='read'/>"
" </interface>"
" <interface name='org.mpris.MediaPlayer2.Player'>"
"  <method name='Next'/><method name='Previous'/><method name='Pause'/><method name='PlayPause'/><method name='Stop'/><method name='Play'/>"
"  <method name='Seek'><arg type='x' direction='in'/></method><method name='SetPosition'><arg type='o' direction='in'/><arg type='x' direction='in'/></method>"
"  <property name='PlaybackStatus' type='s' access='read'/><property name='Metadata' type='a{sv}' access='read'/>"
"  <property name='Position' type='x' access='read'/><property name='Volume' type='d' access='readwrite'/>"
"  <property name='CanGoNext' type='b' access='read'/><property name='CanGoPrevious' type='b' access='read'/><property name='CanPlay' type='b' access='read'/>"
"  <property name='CanPause' type='b' access='read'/><property name='CanSeek' type='b' access='read'/><property name='CanControl' type='b' access='read'/>"
" </interface></node>";
static GVariant *mpris_metadata(void) {
	GVariantBuilder b; g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
	const char *tt = NULL, *ar = NULL; int ln = 0; bool have = playing_trk >= 0 ? item_info(playing_trk, &tt, &ar, &ln) : playing_yt >= 0 ? item_info(YT_BASE + playing_yt, &tt, &ar, &ln) : false;
	g_variant_builder_add(&b, "{sv}", "mpris:trackid", g_variant_new_object_path("/org/mpris/MediaPlayer2/Track/current"));
	if (have) {
		g_variant_builder_add(&b, "{sv}", "xesam:title", g_variant_new_string(tt ? tt : ""));
		const char *aa[2] = { ar ? ar : "", NULL }; g_variant_builder_add(&b, "{sv}", "xesam:artist", g_variant_new_strv(aa, 1));
		g_variant_builder_add(&b, "{sv}", "mpris:length", g_variant_new_int64((gint64)ln * 1000000));
		if (playing_trk >= 0) { g_variant_builder_add(&b, "{sv}", "xesam:album", g_variant_new_string(trk[playing_trk].album)); char *u = g_filename_to_uri(trk[playing_trk].path, NULL, NULL); if (u) { g_variant_builder_add(&b, "{sv}", "xesam:url", g_variant_new_string(u)); g_free(u); } }
	}
	return g_variant_builder_end(&b);
}
static const char *mpris_status(void) { return !is_playing ? "Stopped" : is_paused ? "Paused" : "Playing"; }
static void mpris_call(GDBusConnection *c, const char *snd, const char *path, const char *iface, const char *m, GVariant *par, GDBusMethodInvocation *inv, gpointer ud) {
	(void)c; (void)snd; (void)path; (void)ud;
	if (!strcmp(iface, "org.mpris.MediaPlayer2")) { if (!strcmp(m, "Quit")) G.running = false; }
	else if (!strcmp(m, "Next")) { if (is_playing) next_track(1); } else if (!strcmp(m, "Previous")) { if (is_playing) next_track(-1); }
	else if (!strcmp(m, "Pause")) { if (is_playing && !is_paused) toggle_pause(); } else if (!strcmp(m, "Play")) { if (!is_playing || is_paused) toggle_pause(); }
	else if (!strcmp(m, "PlayPause")) toggle_pause(); else if (!strcmp(m, "Stop")) player_stop();
	else if (!strcmp(m, "Seek")) { gint64 off; g_variant_get(par, "(x)", &off); if (is_playing && dur_ns > 0) seek_to(fmin(1, fmax(0, ((double)pos_ns + off * 1000.0) / dur_ns))); }
	else if (!strcmp(m, "SetPosition")) { const char *o; gint64 pos; g_variant_get(par, "(&ox)", &o, &pos); if (is_playing && dur_ns > 0) seek_to(fmin(1, fmax(0, pos * 1000.0 / dur_ns))); }
	dirty = true; g_dbus_method_invocation_return_value(inv, NULL);
}
static GVariant *mpris_get(GDBusConnection *c, const char *snd, const char *path, const char *iface, const char *prop, GError **err, gpointer ud) {
	(void)c; (void)snd; (void)path; (void)err; (void)ud;
	if (!strcmp(iface, "org.mpris.MediaPlayer2")) {
		if (!strcmp(prop, "Identity")) return g_variant_new_string("Wayhorn Media Player"); if (!strcmp(prop, "DesktopEntry")) return g_variant_new_string("wayhorn-wmp");
		if (!strcmp(prop, "SupportedUriSchemes")) { const char *x[] = { "file", NULL }; return g_variant_new_strv(x, -1); } if (!strcmp(prop, "SupportedMimeTypes")) { const char *x[] = { "audio/mpeg", "audio/flac", "video/mp4", NULL }; return g_variant_new_strv(x, -1); }
		return g_variant_new_boolean(!strcmp(prop, "CanQuit") || !strcmp(prop, "CanRaise") ? TRUE : FALSE);
	}
	if (!strcmp(prop, "PlaybackStatus")) return g_variant_new_string(mpris_status()); if (!strcmp(prop, "Metadata")) return mpris_metadata();
	if (!strcmp(prop, "Position")) return g_variant_new_int64(pos_ns / 1000); if (!strcmp(prop, "Volume")) return g_variant_new_double(volume);
	return g_variant_new_boolean(TRUE);
}
static gboolean mpris_set(GDBusConnection *c, const char *snd, const char *path, const char *iface, const char *prop, GVariant *v, GError **err, gpointer ud) {
	(void)c; (void)snd; (void)path; (void)iface; (void)err; (void)ud; if (!strcmp(prop, "Volume")) { set_volume(g_variant_get_double(v)); dirty = true; return TRUE; } return FALSE;
}
static const GDBusInterfaceVTable mpris_vt = { mpris_call, mpris_get, mpris_set, { 0 } };
static void mpris_bus_acquired(GDBusConnection *c, const char *name, gpointer ud) {
	(void)name; (void)ud; mpris_bus = c;
	GDBusNodeInfo *ni = g_dbus_node_info_new_for_xml(mpris_xml, NULL); if (!ni) return;
	for (int i = 0; i < 2; i++) g_dbus_connection_register_object(c, "/org/mpris/MediaPlayer2", ni->interfaces[i], &mpris_vt, NULL, NULL, NULL);
}
static void mpris_init(void) { mpris_own = g_bus_own_name(G_BUS_TYPE_SESSION, "org.mpris.MediaPlayer2.wayhorn-wmp", G_BUS_NAME_OWNER_FLAGS_NONE, mpris_bus_acquired, NULL, NULL, NULL, NULL); }
static void mpris_notify(void) {                  /* tell listeners (the taskbar) when the status or the track changed */
	static char last_status[16]; static int last_trk = -2, last_yt = -2; if (!mpris_bus) return;
	const char *st = mpris_status(); if (!strcmp(st, last_status) && playing_trk == last_trk && playing_yt == last_yt) return;
	snprintf(last_status, sizeof last_status, "%s", st); last_trk = playing_trk; last_yt = playing_yt;
	GVariantBuilder b; g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&b, "{sv}", "PlaybackStatus", g_variant_new_string(st)); g_variant_builder_add(&b, "{sv}", "Metadata", mpris_metadata());
	g_dbus_connection_emit_signal(mpris_bus, NULL, "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "PropertiesChanged", g_variant_new("(sa{sv}as)", "org.mpris.MediaPlayer2.Player", &b, NULL), NULL);
}

static void restart_for_vis(void) {                    /* the visualiser can only change in READY: restart the item and come back to where we were */
	if (disc_play) return;                                 /* a disc plays through mpv, not through this pipeline */
	char *uri = NULL; g_object_get(pipe_, "current-uri", &uri, NULL); if (getenv("WAYHORN_WMP_DEBUG")) fprintf(stderr, "restart uri=%s mode=%d\n", uri ? uri : "(null)", vis_mode); if (!uri) return;
	pending_seek_ns = pos_ns; gst_element_set_state(pipe_, GST_STATE_NULL); apply_vis(); g_object_set(pipe_, "uri", uri, NULL); g_free(uri);
	gst_element_set_state(pipe_, is_paused ? GST_STATE_PAUSED : GST_STATE_PLAYING);
}
static void set_skin(bool on) {
	if (on == skin_on) return; if (fs_on) set_fullscreen(false);
	skin_on = on;
	if (on) { save_w = G.w; save_h = G.h; G.w = 420; G.h = 86; xdg_toplevel_set_min_size(G.top, 300, 80); tab = 0; }
	else { G.w = save_w > 0 ? save_w : 896; G.h = save_h > 0 ? save_h : 640; xdg_toplevel_set_min_size(G.top, 720, 420); }
	menu_close(); dirty = true;
}
static void set_fullscreen(bool on) { if (on == fs_on) return; fs_on = on; if (on) xdg_toplevel_set_fullscreen(G.top, NULL); else xdg_toplevel_unset_fullscreen(G.top); dirty = true; }

static void draw_about(cairo_t *cr) {
	if (!about_open) return; double W = 387, H = 393, x = (G.w - W) / 2, y = (G.h - H) / 2;
	col(cr, 0, 0, 0, 0.35); cairo_rectangle(cr, 0, 0, G.w, G.h); cairo_fill(cr);
	for (int i = 4; i >= 1; i--) { rrect(cr, x + i, y + i + 1, W, H, 5); col(cr, 0, 0, 0, 0.07); cairo_fill(cr); }
	rrect(cr, x, y, W, H, 5); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, 60, 90, 130, 1); cairo_stroke(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + 30); cairo_pattern_add_color_stop_rgb(g, 0, 185 / 255., 209 / 255., 234 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 150 / 255., 180 / 255., 210 / 255.);
	cairo_save(cr); rrect(cr, x, y, W, H, 5); cairo_clip(cr); cairo_set_source(cr, g); cairo_rectangle(cr, x, y, W, 30); cairo_fill(cr); cairo_restore(cr); cairo_pattern_destroy(g);
	text(cr, "About Wayhorn Media Player", x + 12, y + 7, W - 60, 0, 0, 0, 0);
	rrect(cr, x + W - 48, y + 1, 44, 20, 3); col(cr, 200, 80, 60, 1); cairo_fill(cr); cairo_set_line_width(cr, 2); col(cr, 255, 255, 255, 1); cairo_move_to(cr, x + W - 31, y + 6); cairo_rel_line_to(cr, 10, 9); cairo_move_to(cr, x + W - 21, y + 6); cairo_rel_line_to(cr, -10, 9); cairo_stroke(cr);
	cairo_surface_t *ic = png("ico", "wmploc.DLL_14_102_11_256x256x32"); if (ic) { cairo_save(cr); cairo_translate(cr, x + 24, y + 48); double sc = 96.0 / cairo_image_surface_get_width(ic); cairo_scale(cr, sc, sc); cairo_set_source_surface(cr, ic, 0, 0); cairo_paint(cr); cairo_restore(cr); }
	text(cr, "Wayhorn Media Player", x + 140, y + 52, 230, 0, 0, 0, 0); text(cr, "Wayhorn: a WMP 11 clone", x + 140, y + 70, 240, 0, 0, 0, 0); text(cr, "Not affiliated with Microsoft.", x + 140, y + 88, 240, 0, 0, 0, 0);
	text(cr, "Version:", x + 140, y + 118, 60, 0, 0, 0, 0); text(cr, "Wayhorn 0.1", x + 215, y + 118, 150, 0, 0, 0, 0);
	static const char *ln[] = { "Plays your music and videos, searches YouTube", "Music through yt-dlp, and burns and rips discs.", "", "The artwork comes from your own Windows Vista", "installation and is not part of this program's", "source. Do not share it.", "", "Portions: GStreamer, TagLib, SQLite, yt-dlp,", "ffmpeg, cdrtools and xorriso." };
	for (unsigned i = 0; i < sizeof ln / sizeof *ln; i++) text(cr, ln[i], x + 24, y + 168 + i * 18, W - 40, 0, 0, 0, 0);
	text(cr, "Technical Support Information", x + 20, y + H - 38, 220, 0, 20, 70, 200); col(cr, 20, 70, 200, 1); cairo_rectangle(cr, x + 20, y + H - 21, ui_text_width(F, "Technical Support Information"), 1); cairo_fill(cr);
	struct rect ok = { G.w / 2.0 + 60, G.h / 2.0 + 150, 76, 24 }; ui_button_frame(cr, ok.x, ok.y, ok.w, ok.h, ui_button_state(true, hover == 6001, false, true)); text(cr, "OK", ok.x, ok.y + 4, ok.w, 1, 0, 0, 0);
}

static void draw(cairo_t *cr) {
	if (skin_on) { cairo_save(cr); cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_paint(cr); cairo_restore(cr); draw_transport(cr); draw_menus(cr); return; }
	if (fs_on && tab == 0) { draw_np(cr); if (now_ms() < fs_ui_until || n_mo) { draw_transport(cr); } draw_menus(cr); return; }
	col(cr, 238, 243, 250, 1); cairo_paint(cr);
	if (tab != 0) draw_crumb(cr);
	if (tab == 1 || tab == 3 || tab == 4) { draw_tree(cr); draw_list(cr); if (tab != 1) draw_pane(cr); }
	else if (tab == 0) draw_np(cr);
	else if (tab == 5) draw_yt(cr);
	else if (tab == 2) draw_rip(cr);
	else { char b[64]; snprintf(b, sizeof b, "%s is not available yet.", tab_names[tab]); text(cr, b, 40, HEAD_Y + 30, 400, 0, 90, 100, 120); }
	draw_nav(cr);
	draw_transport(cr);
	draw_menus(cr); draw_about(cr);
	if (drag_on) { double w2 = ui_text_width(F, drag_label) + 24; rrect(cr, px + 12, py + 4, w2, 22, 3); col(cr, 255, 255, 255, 0.92); cairo_fill_preserve(cr); col(cr, 120, 150, 200, 1); cairo_stroke(cr); text(cr, drag_label, px + 24, py + 7, w2 - 18, 0, 0, 0, 0); }
}

/* ---------- Wayland plumbing ---------- */
struct buf { void *data; size_t size; };
static void buf_release(void *d, struct wl_buffer *b) { struct buf *x = d; wl_buffer_destroy(b); munmap(x->data, x->size); free(x); }
static const struct wl_buffer_listener buf_listener = { buf_release };
static void redraw(void) {
	if (!G.configured) return;
	int w = G.w, h = G.h, stride = w * 4; size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-wmp", MFD_CLOEXEC); if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buf_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	pthread_mutex_lock(&lib_mx); draw(cr); pthread_mutex_unlock(&lib_mx);   /* the scan thread must not replace a track (and free its strings) mid-paint */
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(G.surface, wb, 0, 0); wl_surface_damage_buffer(G.surface, 0, 0, w, h); wl_surface_commit(G.surface);
	dirty = false;
}

static bool inr(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
static int hit(double x, double y) {
	{ int mh = menu_hit(x, y); if (mh >= 0) return mh; }
	if (about_open) { return inr((struct rect){ G.w / 2.0 + 60, G.h / 2.0 + 150, 76, 24 }, x, y) ? 6001 : 5999; }
	if (skin_on) { struct rect b[8]; tr_buttons(b); for (int i = 0; i < 8; i++) if (b[i].w > 0 && inr(b[i], x, y)) return 200 + i; if (x >= G.w - 30 && x < G.w - 8 && y >= G.h - TR_H + 8 && y < G.h - TR_H + 51) return y < G.h - TR_H + 29 ? 340 : 341; if (is_playing && dur_ns > 0 && y >= G.h - TR_H && y < G.h - TR_H + 16) return 345; return -1; }
	if (fs_on) { struct rect b[8]; tr_buttons(b); for (int i = 0; i < 8; i++) if (inr(b[i], x, y)) return 200 + i; if (x >= G.w - 30 && x < G.w - 8 && y >= G.h - TR_H + 8 && y < G.h - TR_H + 51) return y < G.h - TR_H + 29 ? 340 : 341; return -1; }
	for (int i = 0; i < 6; i++) if (inr(tab_rect(i), x, y)) return 100 + i;
	struct rect b[8]; tr_buttons(b);
	if ((tab == 1 || tab == 3 || tab == 4) && x >= tree_w - 3 && x <= tree_w + 3 && y >= HEAD_Y && y < G.h - TR_H) return 420;
	for (int i = 0; i < 8; i++) if (inr(b[i], x, y)) return 200 + i;
	if ((tab == 1 || tab == 3 || tab == 4)) { struct sbg g = sb_geom(); if (x >= g.x && x < g.x + SB_W && y >= g.y0 && y < g.y0 + g.h) {
		if (y < g.y0 + 17) return 338; if (y >= g.y0 + g.h - 17) return 339; if (g.th > 0 && y >= g.y0 + 17 + g.ty && y < g.y0 + 17 + g.ty + g.th) return 337; return y < g.y0 + 17 + g.ty ? 342 : 343; } }
	if (is_playing && dur_ns > 0 && y >= G.h - TR_H && y < G.h - TR_H + 16 && x >= 8 && x <= G.w - 8 && !n_mo) { struct rect bb[8]; tr_buttons(bb); bool onb = false; for (int i = 0; i < 8; i++) if (inr(bb[i], x, y)) onb = true; if (!onb && !(x >= G.w - 30)) return 345; }
	if (tab == 5 && inr(add_rect(), x, y)) return 300;
	if (tab == 5 && inr(liked_rect(), x, y)) return 301;
	if (tab == 5 && inr(video_rect(), x, y)) return 302;
	if (tab == 0 && disc_play && disc_pk == 1 && x >= G.w - NP_W && y >= NAV_H + 230 && y < G.h - TR_H) { int i = (int)((y - NAV_H - 232) / 19); if (i >= 0 && i < cd_nc) return 2500 + i; }
	if (tab == 0 && x >= G.w - NP_W && y >= NAV_H + 230 && y < G.h - TR_H) { int i = (int)((y - NAV_H - 232 + np_scroll) / 19); if (i >= 0 && i < n_queue) return 2000 + i; }
	if ((tab == 1 || tab == 3 || tab == 4) && tile_mode() && x >= TREE_W && x < libw() - SB_W && y >= LIST_Y && y < G.h - TR_H) {
		int cols = tile_cols();
		int c = (int)((x - TREE_W - 17) / TILE_W), rw = (int)((y - LIST_Y - 6 + scroll_y) / (TILE_H + 12)), i = rw * cols + c;
		if (c >= 0 && c < cols && i >= 0 && i < n_tiles) return 1000 + i;
	}
	if (x < 44 && y < NAV_H) return 400;
	if (x >= 44 && x < 72 && y < NAV_H && fwd_tab >= 0) return 401;
	if (x >= G.w - 30 && x < G.w - 8 && y >= G.h - TR_H + 8 && y < G.h - TR_H + 51) return y < G.h - TR_H + 29 ? 340 : 341;
	if (tab == 0 && !fs_on && playing_trk >= 0 && is_playing && x >= G.w - NP_W / 2.0 - 35 && x < G.w - NP_W / 2.0 + 35 && y >= NAV_H + 122 && y < NAV_H + 140) return 650 + (int)((x - (G.w - NP_W / 2.0 - 35)) / 14);
	if (tab == 0 && !fs_on) { if (inr(np_save_rect(), x, y)) return 600; if (inr(np_clear_rect(), x, y)) return 601; if (inr((struct rect){ G.w - NP_W + NP_W - 26, NAV_H + 2, 24, 20 }, x, y)) return 602; }
	if (tab == 3 || tab == 4) {
		if (inr(pane_start(), x, y)) return 501; if (inr(pane_x(), x, y)) return 502; if ((tab == 3 ? burn_n : sync_n) == 0 && inr(pane_link(), x, y)) return 503;
		if (x >= G.w - BP_W && y >= NAV_H + 184 && y < G.h - TR_H - 100) { int i = (int)((y - NAV_H - 184 + burn_scroll) / 19); if (i >= 0 && i < (tab == 3 ? burn_n : sync_n)) return 4000 + i; }
	}
	if (tab == 2) { if (inr(rip_btn(), x, y)) return 510; if (x < TREE_W && y >= HEAD_Y && y < HEAD_Y + 26) return 512; }
	if ((tab == 1 || tab == 3 || tab == 4) && y >= CRUMB_Y && y < CRUMB_Y + 28 && tab != 5) { if (inr(view_btn(0), x, y)) return 330; if (inr(view_btn(1), x, y)) return 331; if (inr(arrow_btn(), x, y)) return 335; }
	if (tab != 0 && tab != 2 && inr(search_rect(), x, y)) return 336;
	if ((tab == 1 || tab == 3 || tab == 4) && drv.present && drv.media && drv.kind >= 1 && x >= 22 && x < TREE_W) { double dy = tree_views_y() + 18 * N_VIEWS + 8; if (y >= dy - 1 && y < dy + 18) return 3300; }
	if ((tab == 1 || tab == 3 || tab == 4) && x >= 44 && x < TREE_W) {
		if (y >= TREE_Y0 + 17 && y < TREE_Y0 + 35) return 3100;
		if (y >= TREE_Y0 + 35 && y < TREE_Y0 + 35 + 18 * n_pls) return 3000 + (int)((y - TREE_Y0 - 35) / 18);
		if (y >= TREE_Y0 + 35 + 18 * n_pls && y < TREE_Y0 + 35 + 18 * n_pls + 18) return 3200;
		double y0 = tree_views_y(); if (y >= y0 - 1 && y < y0 + 18 * N_VIEWS) return 10 + (int)((y - y0 + 1) / 18);
	}
	return -1;
}
static int blk_at(double x, double y) {                                  /* the album block under (x, y) in its cover/text column, or -1 */
	if (x < TREE_W || x > TREE_W + 4 + ART + 160 || y < LIST_Y || y > G.h - TR_H - 17) return -1; double ly = y - LIST_Y + scroll_y;
	for (int b = 0; b < n_blks; b++) if (ly >= blks[b].y && ly < blks[b].y + blks[b].h) return b; return -1;
}
static void queue_from_block(int b) {
	free(queue); queue = malloc(sizeof(int) * (blks[b].n + 1)); n_queue = blks[b].n; for (int i = 0; i < n_queue; i++) queue[i] = idx[blks[b].first + i]; q_pos = 0; play_idx(queue[0]);
}
static int row_at(double x, double y) { /* the track row under (x, y), or -1 */
	if (x < TREE_W || x > libw() - SB_W || y < LIST_Y || y > G.h - TR_H) return -1;
	double ly = y - LIST_Y + scroll_y;
	for (int b = 0; b < n_blks; b++) if (ly >= blks[b].y && ly < blks[b].y + blks[b].h) { int k = (int)((ly - blks[b].y) / ROW_H); if (k < blks[b].n && x > TREE_W + 270) return blks[b].first + k; }
	return -1;
}
static void clamp_scroll(void) { double vis = G.h - LIST_Y - TR_H - 17; double mx = fmax(0, total_h - vis); if (scroll_y > mx) scroll_y = mx; if (scroll_y < 0) scroll_y = 0; }
static bool disc_mouse(bool click) {                /* a DVD menu button under the pointer: highlight it, or play it */
	if (!disc_play || tab != 0 || n_mo) return false;
	cairo_surface_t *f = wd_frame(); if (!f || vr_sc <= 0) return false;
	double vx = (px - vr_x) / vr_sc, vy = (py - vr_y) / vr_sc;
	if (vx < 0 || vy < 0 || vx >= cairo_image_surface_get_width(f) || vy >= cairo_image_surface_get_height(f)) return false;
	wd_mouse(vx, vy, click); return true;
}
static void tr_click(int id) {
	switch (id - 200) {
	case 0: shuffle_on = !shuffle_on; break; case 1: repeat_on = !repeat_on; break; case 2: player_stop(); break;
	case 3: if (is_playing) next_track(-1); break; case 4: toggle_pause(); break; case 5: if (is_playing) next_track(1); break;
	case 6: muted = !muted; set_volume(volume); break; default: break;
	}
}
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); ptr_in = true; }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; ptr_in = false; hover = -1; dirty = true; }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	struct rect b[8]; tr_buttons(b);
	if (split_drag) { int nw = (int)px; if (nw < 110) nw = 110; if (nw > G.w / 2) nw = G.w / 2; if (nw != tree_w) { tree_w = nw; dirty = true; } return; }
	if (voldrag) { set_volume((px - b[7].x) / b[7].w); dirty = true; return; }
	if (seeking && dur_ns > 0) { double f = fmin(1, fmax(0, (px - 24) / (G.w - 48.0))); pos_ns = (gint64)(f * dur_ns); seek_to(f); dirty = true; return; }
	if (fs_on) { fs_ui_until = now_ms() + 3000; dirty = true; }
	disc_mouse(false);
	if (drag_kind && !drag_on && hypot(px - drag_x0, py - drag_y0) > 6) drag_on = true;
	if (drag_on) dirty = true;
	{ int nr = (tab == 0 && !fs_on && !n_mo && px >= G.w - NP_W && py >= NAV_H + 230 && py < G.h - TR_H) ? (int)((py - NAV_H - 232 + np_scroll) / 19) : -1; if (nr >= n_queue) nr = -1; if (nr != hover_np) { hover_np = nr; dirty = true; } }
	if (tab == 5 && !n_mo) { int yr = (py >= LIST_Y && py < G.h - TR_H) ? (int)((py - LIST_Y - 10 + yt_scroll) / 62) : -1; if (yr >= n_yt || (px < 14)) yr = -1; if (yr != hover_yt) { hover_yt = yr; dirty = true; } }
	{ int hr = ((tab == 1 || tab == 3 || tab == 4) && !tile_mode() && !n_mo) ? row_at(px, py) : -1; if (hr != hover_row) { hover_row = hr; dirty = true; } }
	if (sbdrag) { struct sbg g = sb_geom(); double vis = G.h - TR_H - 17 - LIST_Y; if (g.th > 0 && total_h > vis) { scroll_y = (py - sbdrag_off - (g.y0 + 17)) / (g.track - g.th) * (total_h - vis); clamp_scroll(); dirty = true; } return; }
	int h = hit(px, py);
	if (h >= 5000 && h < 5999) { int k = (h - 5000) / 100, i = (h - 5000) % 100; if (mo[k].hover != i || n_mo != k + 1 + (0)) { struct mitem m[32]; mn_build(mo[k].mn, m); if (mo[k].hover != i) { mo[k].hover = i; n_mo = k + 1; if (m[i].sub && m[i].en) menu_push_sub(k, i, m[i].sub); else if (m[i].sub) menu_push_sub(k, i, m[i].sub); dirty = true; } } }
	if (h != hover) { hover = h; hover_since = now_ms(); dirty = true; }
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial;
	static uint32_t last_t; static int last_row = -2;
	if (button == BTN_RIGHT && state == WL_POINTER_BUTTON_STATE_PRESSED) {      /* the context menu: the visualisations on Now Playing, WMP's menus elsewhere */
		about_open = false; menu_open_at(tab == 0 ? MN_NPCTX : MN_ROOT, px, py); dirty = true; return;
	}
	if (button != BTN_LEFT) return;
	if (state == WL_POINTER_BUTTON_STATE_PRESSED && disc_mouse(true)) return;
	static int defer_h = -1;                                       /* a tab or transport button acts when the button is let go over it, as in WMP11; held, it shows its pressed look */
	if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
		int hh = hit(px, py); orb_down = hh == 204 && !n_mo; btn_dn = (hh >= 200 && hh <= 206 || hh >= 100 && hh <= 105 || hh == 400 || hh == 401 || hh == 330 || hh == 331 || hh == 335) && !n_mo ? hh : -1; dirty = true;
		if (btn_dn >= 0 && !about_open) { defer_h = btn_dn; return; }
	} else if (orb_down || btn_dn >= 0) { orb_down = false; btn_dn = -1; dirty = true; }
	if (state == WL_POINTER_BUTTON_STATE_RELEASED) {
		seeking = voldrag = false; sbdrag = false; if (split_drag) navwidth_save(); split_drag = false;
		if (drag_kind) {
			bool over = px >= G.w - BP_W && py >= NAV_H && py < G.h - TR_H;
			if (drag_on && over) { if (drag_kind == 1) pane_add(drag_id); else pane_add_tile(drag_id); }
			else if (!drag_on && drag_kind == 2) { snprintf(drill, sizeof drill, "%s", tiles[drag_id].name); scroll_y = 0; sel = -1; rebuild(); hover = -1; }    /* a click on a tile opens it */
			drag_kind = 0; drag_on = false; dirty = true;
		}
		if (defer_h < 0) return;
		{ int dh = defer_h; defer_h = -1; if (hit(px, py) != dh) return; }          /* let go away from the button: nothing happens */
	}
	int h = hit(px, py);
	if (about_open) { if (h == 6001) about_open = false; dirty = true; return; }
	if (n_mo) {                                                    /* an open menu takes the click */
		if (h >= 5000 && h < 5999) { int k = (h - 5000) / 100, i = (h - 5000) % 100; struct mitem m[32]; mn_build(mo[k].mn, m); if (m[i].sub) { dirty = true; return; } if (m[i].en) { menu_action(m[i].id); menu_close(); } dirty = true; return; }
		if (h == 5999) return;
		menu_close(); dirty = true; if (!(h >= 100 && h < 106)) return;
	}
	if (h >= 100 && h < 106) {
		{ struct mitem mm[32]; if (tab == h - 100 && mn_build(MN_TAB0 + h - 100, mm) > 0) { struct rect tr = tab_rect(h - 100); menu_open_at(MN_TAB0 + h - 100, tr.x, NAV_H - 1); dirty = true; return; } }       /* the selected tab opens its drop-down */
		menu_close(); fwd_tab = -1; tab = h - 100; if (tab == 2 || tab == 3) { drive_probe(); drive_next = now_ms() + 4000; } if (tab == 4) devs_scan(); if (tab == 2 && !rip_n && drv.present) rip_start(); dirty = true; return; }
	if (h >= 200 && h < 208) { if (h == 207 && skin_on) { struct rect b[8]; tr_buttons(b); menu_open_at(MN_VOLUME, b[7].x, b[7].y - 70); dirty = true; return; } if (h == 207) { struct rect b[8]; tr_buttons(b); voldrag = true; set_volume((px - b[7].x) / b[7].w); } else tr_click(h); dirty = true; return; }
	if (h == 420) { split_drag = true; return; }
	if (h == 337) { struct sbg g = sb_geom(); sbdrag = true; sbdrag_off = py - (g.y0 + 17 + g.ty); dirty = true; return; }
	if (h == 338 || h == 339 || h == 342 || h == 343) { double vis = G.h - TR_H - 17 - LIST_Y; scroll_y += h == 338 ? -40 : h == 339 ? 40 : h == 342 ? -vis * 0.9 : vis * 0.9; clamp_scroll(); dirty = true; return; }
	if (h == 340) { if (skin_on) set_skin(false); else { tab = 0; set_fullscreen(!fs_on); } dirty = true; return; }        /* top corner button: full screen (or back from the small player) */
	if (h == 341) { set_skin(!skin_on); dirty = true; return; }
	if (h == 3200) { tab = 0; dirty = true; return; }
	if (h == 3300) { if (drv.kind == 1) { tab = 2; rip_start(); } else play_disc(); dirty = true; return; }
	if (h >= 2500 && h < 2600) { if (disc_play && disc_pk == 1) { wd_set_chapter(h - 2500); is_paused = false; wd_pause(false); } dirty = true; return; }
	if (h == 3100) { int ni = pl_create("Untitled playlist"); if (ni >= 0) { cur_pl = ni; view = V_PLAYLIST; drill[0] = 0; scroll_y = 0; sel = -1; rebuild(); } dirty = true; return; }
	if (h >= 3000 && h < 3100) { cur_pl = h - 3000; view = V_PLAYLIST; drill[0] = 0; scroll_y = 0; sel = -1; rebuild(); dirty = true; return; }
	if (h >= 10 && h < 10 + N_VIEWS) { view = h - 10; drill[0] = 0; scroll_y = 0; sel = -1; rebuild(); dirty = true; return; }
	if (h >= 1000 && h < 2000 && (tab == 3 || tab == 4)) { drag_kind = 2; drag_id = h - 1000; drag_on = false; drag_x0 = px; drag_y0 = py; snprintf(drag_label, sizeof drag_label, "%s", tiles[drag_id].name); return; }
	if (h >= 1000 && h < 2000) { snprintf(drill, sizeof drill, "%s", tiles[h - 1000].name); scroll_y = 0; sel = -1; rebuild(); hover = -1; dirty = true; return; }
	if (h == 400) { fwd_tab = tab; snprintf(fwd_drill, sizeof fwd_drill, "%s", drill); if (drill[0]) { drill[0] = 0; scroll_y = 0; sel = -1; rebuild(); } else if (tab != 1) tab = 1; dirty = true; return; }
	if (h == 401) { tab = fwd_tab; snprintf(drill, sizeof drill, "%s", fwd_drill); fwd_tab = -1; scroll_y = 0; sel = -1; rebuild(); dirty = true; return; }
	struct rect s = search_rect();
	search_focus = inr(s, px, py);
	if (is_playing && dur_ns > 0 && py >= G.h - TR_H && py < G.h - TR_H + 16 && px >= 8 && px <= G.w - 8) { seeking = true; double f = fmin(1, fmax(0, (px - 24) / (G.w - 48.0))); pos_ns = (gint64)(f * dur_ns); seek_to(f); dirty = true; return; }
	if ((tab == 1 || tab == 3 || tab == 4) && px > libw() - SB_W && px <= libw() && py > LIST_Y && py < G.h - TR_H && total_h > G.h - LIST_Y - TR_H) {
		double vis = G.h - LIST_Y - TR_H; scroll_y = (py - LIST_Y) / vis * total_h - vis / 2; clamp_scroll(); dirty = true; return;
	}
	if (h == 300) { yt_add_to_library(yt_sel); dirty = true; return; }
	if (h == 302) { if (yt_sel >= 0) { want_video = true; queue_from_yt(yt_sel); want_video = true; tab = 0; } dirty = true; return; }
	if (h >= 2000 && h < 3000) { int qi = h - 2000; if (qi == np_sel && t - last_t < (uint32_t)ui_double_click_ms()) { q_pos = qi; play_idx(queue[q_pos]); } np_sel = qi; last_t = t; dirty = true; return; }
	if (tab == 0 && (fs_on || (px < G.w - NP_W && py > NAV_H && py < G.h - TR_H)) && t - last_t < (uint32_t)ui_double_click_ms()) { set_fullscreen(!fs_on); last_t = 0; return; }
	if (tab == 0 && (fs_on || px < G.w - NP_W)) { last_t = t; }
	if (h == 501) { if (tab == 3) burn_begin(); else sync_start(); dirty = true; return; }
	if (h == 502) { if (tab == 3) { if (burn_stage == -1) { burn_n = 0; burn_sel = -1; } } else { sync_n = 0; sync_sel = -1; } dirty = true; return; }
	if (h == 503) { for (int i = 0; i < n_queue; i++) if (queue[i] >= 0 && queue[i] < YT_BASE) pane_add(queue[i]); dirty = true; return; }
	if (h >= 4000 && h < 4600) { if (tab == 3) burn_sel = h - 4000; else sync_sel = h - 4000; dirty = true; return; }
	if (h == 330 || h == 331) { struct rect v = view_btn(h - 330); menu_open_at(h == 330 ? MN_VIEWBTN1 : MN_VIEWBTN2, v.x, v.y + v.h + 1); dirty = true; return; }
	if (h == 335) { tab = 0; dirty = true; return; }
	if (h == 301) { if (cookie_browser()) yt_load_url("https://music.youtube.com/playlist?list=LM", "your liked songs"); dirty = true; return; }
	if (h == 600) {                                                         /* save the Now Playing list as a playlist */
		time_t tn = time(NULL); struct tm tm; localtime_r(&tn, &tm); char nm[100]; strftime(nm, sizeof nm, "Now Playing %Y-%m-%d %H.%M", &tm);
		int ni = pl_create(nm); if (ni >= 0) { for (int i = 0; i < n_queue; i++) if (queue[i] >= 0 && queue[i] < YT_BASE) pl_add(ni, queue[i]); cur_pl = ni; }
		dirty = true; return;
	}
	if (h >= 650 && h < 655) { int n = h - 650 + 1; struct track *t = &trk[playing_trk]; t->rating = t->rating == n ? 0 : n; rating_save(t->path, t->rating); dirty = true; return; }
	if (h == 602) { tab = 1; dirty = true; return; }
	if (h == 601) { n_queue = 0; q_pos = -1; np_scroll = 0; dirty = true; return; }
	if (h == 510) { rip_begin(); dirty = true; return; }
	if (h == 512) { drive_probe(); rip_start(); dirty = true; return; }
	if (tab == 2) {
		if (py >= HEAD_Y && py < HEAD_Y + HEAD_H && px >= TREE_W && px < TREE_W + 26) { bool all = true; for (int i = 0; i < rip_n; i++) if (!rip_on[i]) all = false; for (int i = 0; i < rip_n; i++) rip_on[i] = !all; }
		else if (py >= LIST_Y && py < G.h - TR_H - 70) { int r2 = (int)((py - LIST_Y) / 22); if (r2 >= 0 && r2 < rip_n) { static uint64_t ct; static int cr2 = -1; if (px < TREE_W + 26) rip_on[r2] = !rip_on[r2]; else if (r2 == cr2 && now_ms() - ct < 450 && drv.kind == 1) { rip_sel = r2; play_audio_cd(r2); dirty = true; return; } ct = now_ms(); cr2 = r2; rip_sel = r2; } }
		dirty = true; return;
	}
	if (tab == 5) {
		if (py >= LIST_Y && py < G.h - TR_H) {
			int r2 = (int)((py - LIST_Y - 10 + yt_scroll) / 62);
			if (r2 >= 0 && r2 < n_yt) { yt_sel = r2; if (r2 == last_row && t - last_t < (uint32_t)ui_double_click_ms()) { want_video = false; queue_from_yt(r2); } last_row = r2; last_t = t; } else yt_sel = -1;
		}
		dirty = true; return;
	}
	int row = row_at(px, py);
	if (row >= 0 && tab == 1 && !tile_mode() && px >= TREE_W + 494 && px < TREE_W + 494 + 70) {        /* a click on the stars rates the song (the same star again clears it) */
		int n = (int)((px - TREE_W - 494) / 14) + 1; struct track *t = &trk[idx[row]]; t->rating = t->rating == n ? 0 : n; rating_save(t->path, t->rating);
		if (view == V_RATING) rebuild(); sel = row; dirty = true; return;
	}
	{ int bk = row < 0 ? blk_at(px, py) : -1;                      /* a click on an album (its cover or its text) picks the whole album; a double-click plays only that album */
	  if (bk >= 0 && !tile_mode()) { if (bk == sel_blk && t - last_t < (uint32_t)ui_double_click_ms()) queue_from_block(bk); sel_blk = bk; sel = blks[bk].first; last_t = t; dirty = true; return; } }
	if (row >= 0 && (tab == 3 || tab == 4)) { drag_kind = 1; drag_id = idx[row]; drag_on = false; drag_x0 = px; drag_y0 = py; snprintf(drag_label, sizeof drag_label, "%s", trk[idx[row]].title); }
	sel_blk = -1;
	if (row >= 0) {
		sel = row;
		if (row == last_row && t - last_t < (uint32_t)ui_double_click_ms()) queue_from_view(row);
		last_row = row; last_t = t;
	} else sel = -1;
	dirty = true;
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v) {
	(void)d; (void)p; (void)t; if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
	if ((tab == 3 || tab == 4) && px >= G.w - BP_W) { burn_scroll += wl_fixed_to_double(v) * 3; int n = tab == 3 ? burn_n : sync_n; double mx = fmax(0, n * 19 - (G.h - TR_H - 100 - NAV_H - 184)); if (burn_scroll > mx) burn_scroll = mx; if (burn_scroll < 0) burn_scroll = 0; dirty = true; return; }
	if (tab == 5) {
		yt_scroll += wl_fixed_to_double(v) * 3; double mx = fmax(0, 10 + n_yt * 62 - (G.h - LIST_Y - TR_H)); if (yt_scroll > mx) yt_scroll = mx; if (yt_scroll < 0) yt_scroll = 0; dirty = true;
		bool running = false; for (int i = 0; i < 8; i++) if (procs[i].used && procs[i].kind == P_DETAIL) running = true;
		if (!running) yt_details((int)(yt_scroll / 22));                /* artist/album/length for the rows now on screen */
		return;
	}
	scroll_y += wl_fixed_to_double(v) * 3; clamp_scroll(); dirty = true;
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis, ptr_frame, ptr_axis_source, ptr_axis_stop, ptr_axis_discrete };

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) {
			if (xkb_st) xkb_state_unref(xkb_st); if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
			xkb_st = xkb_map ? xkb_state_new(xkb_map) : NULL; munmap(map, size);
		}
	}
	close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)sf; (void)keys; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp); }
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; (void)r; (void)del; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	bool ctrl = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
	if (disc_play && tab == 0 && !ctrl && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) <= 0 && !n_mo) {     /* the DVD menu: arrows move, Enter plays, M is the menu */
		const char *nv = sym == XKB_KEY_Up ? "up" : sym == XKB_KEY_Down ? "down" : sym == XKB_KEY_Left ? "left" : sym == XKB_KEY_Right ? "right" : (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) ? "select" : (sym == XKB_KEY_m || sym == XKB_KEY_M) ? "menu" : NULL;
		if (nv) { wd_nav(nv); return; }
	}
	{ bool alt = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0, shift = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
	  xkb_keysym_t lo = xkb_keysym_to_lower(sym);
	  if (alt && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter)) { menu_action(2026); dirty = true; return; }
	  if (sym == XKB_KEY_F1) { about_open = true; dirty = true; return; }
	  if (sym == XKB_KEY_F3) { open_dialog(2); return; }
	  if (sym == XKB_KEY_F5) { menu_action(2027); return; }
	  if (sym == XKB_KEY_F7) { menu_action(2072); dirty = true; return; }
	  if (ctrl) {
		  int id = 0;
		  switch (lo) { case 'p': id = 2030; break; case 's': id = 2031; break; case 'b': id = shift ? 2034 : 2032; break; case 'f': id = shift ? 2035 : 2033; break; case 'h': id = 2036; break; case 't': id = 2037; break;
			  case 'w': id = 2004; break; case 'n': id = 2005; break; case 'o': id = 2001; break; case '1': id = 2020; break; case '2': id = 2021; break; case 'u': id = 2002; break; case 'j': id = 2038; break; default: break; }
		  if (id) { menu_action(id); dirty = true; return; }
	  } }
	if (sym == XKB_KEY_F11) { if (tab == 0) set_fullscreen(!fs_on); return; }
	if (sym == XKB_KEY_Escape && (n_mo || about_open)) { menu_close(); about_open = false; dirty = true; return; }
	if (sym == XKB_KEY_Escape && fs_on) { set_fullscreen(false); return; }
	if ((sym == XKB_KEY_v || sym == XKB_KEY_V) && !search_focus && !ctrl && tab == 0 && !disc_play) { vis_mode = (vis_mode + 1) % NVIS; vis_hint_until = now_ms() + 2500; if (is_playing && pipe_) { restart_for_vis(); } dirty = true; return; }
	if (sym == XKB_KEY_Escape) { if (sbuf()[0]) { sbuf()[0] = 0; if (tab != 5) rebuild(); } search_focus = false; dirty = true; return; }
	if (sym == XKB_KEY_Left && ctrl) { if (is_playing && dur_ns > 0) { pos_ns = fmax(0, pos_ns - 10 * GST_SECOND); seek_to((double)pos_ns / dur_ns); } return; }
	if (sym == XKB_KEY_Right && ctrl) { if (is_playing && dur_ns > 0) { pos_ns = fmin(dur_ns, pos_ns + 10 * GST_SECOND); seek_to((double)pos_ns / dur_ns); } return; }
	if (sym == XKB_KEY_Delete && tab == 1 && view == V_PLAYLIST && cur_pl >= 0 && cur_pl < n_pls && sel >= 0 && sel < n_idx) {
		struct plist *pp = &pls[cur_pl]; int ti = idx[sel], at = -1; int seen_n = 0; for (int i = 0; i < pp->n; i++) if (pp->tr[i] == ti) { if (seen_n++ == 0) at = i; }
		int nth = 0; for (int i = 0; i < sel; i++) if (idx[i] == ti) nth++; int cnt = 0; at = -1; for (int i = 0; i < pp->n; i++) if (pp->tr[i] == ti) { if (cnt++ == nth) { at = i; break; } }
		if (at >= 0) { memmove(&pp->tr[at], &pp->tr[at + 1], sizeof(int) * (pp->n - at - 1)); pp->n--; pl_write(pp); rebuild(); if (sel >= n_idx) sel = n_idx - 1; } dirty = true; return;
	}
	if ((sym == XKB_KEY_p || sym == XKB_KEY_P) && !search_focus && !ctrl && tab == 1 && view != V_PLAYLIST && sel >= 0 && sel < n_idx) {
		if (cur_pl < 0 || cur_pl >= n_pls) { cur_pl = pl_create("Untitled playlist"); }
		pl_add(cur_pl, idx[sel]); dirty = true; return;
	}
	if (sym == XKB_KEY_Delete && tab == 3 && burn_sel >= 0 && burn_sel < burn_n && burn_stage == -1) { for (int i = burn_sel; i < burn_n - 1; i++) { burn_list[i] = burn_list[i + 1]; burn_size[i] = burn_size[i + 1]; } burn_n--; if (burn_sel >= burn_n) burn_sel = burn_n - 1; dirty = true; return; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		if (tab == 5) { if (search_focus && yq[0]) yt_search(yq); else if (yt_sel >= 0) { want_video = false; queue_from_yt(yt_sel); } else if (yq[0]) yt_search(yq); }
		else if (sel >= 0) queue_from_view(sel);
		dirty = true; return;
	}
	if ((sym == XKB_KEY_Down || sym == XKB_KEY_Up) && tab == 5) { if (n_yt) { yt_sel += sym == XKB_KEY_Down ? 1 : -1; if (yt_sel < 0) yt_sel = 0; if (yt_sel >= n_yt) yt_sel = n_yt - 1; search_focus = false; dirty = true; } return; }
	if (sym == XKB_KEY_Down || sym == XKB_KEY_Up) { if (n_idx) { sel = sel < 0 ? 0 : sel + (sym == XKB_KEY_Down ? 1 : -1); if (sel < 0) sel = 0; if (sel >= n_idx) sel = n_idx - 1; dirty = true; } return; }
	if (!search_focus && !(tab == 5 && !n_yt && !is_playing)) {
		if (sym == XKB_KEY_space) { toggle_pause(); dirty = true; return; }
		if (sym == XKB_KEY_Left) { if (is_playing) next_track(-1); return; }
		if (sym == XKB_KEY_Right) { if (is_playing) next_track(1); return; }
	}
	char *sb = sbuf(); size_t sbn = tab == 5 ? sizeof yq : sizeof search; size_t n = strlen(sb);
	if (sym == XKB_KEY_BackSpace) { if (n) { while (n && ((unsigned char)sb[n - 1] & 0xC0) == 0x80) n--; if (n) n--; sb[n] = 0; if (tab != 5) rebuild(); dirty = true; } return; }
	char u[8]; int l = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
	if (l > 0 && (unsigned char)u[0] >= 32 && u[0] != 127 && !ctrl && n + l < sbn - 1) { memcpy(sb + n, u, l); sb[n + l] = 0; search_focus = true; if (tab != 5) { scroll_y = 0; rebuild(); } dirty = true; }
}
static const struct wl_keyboard_listener kb_listener = { kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat };

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) { G.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(G.pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) { G.keyboard = wl_seat_get_keyboard(seat); wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };
static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); G.configured = true; clamp_scroll(); redraw(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st) { (void)d; (void)t; (void)st; if (w > 0) G.w = w; if (h > 0) G.h = h; }
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; G.running = false; }
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };
static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) { G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(G.seat, &seat_listener, NULL); }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static void cache_trim(void) {                 /* streamed tracks live in the cache for a week */
	const char *h = getenv("HOME"), *xc = getenv("XDG_CACHE_HOME"); char cd[900];
	if (xc && *xc) snprintf(cd, sizeof cd, "%s/wayhorn/wmp", xc); else snprintf(cd, sizeof cd, "%s/.cache/wayhorn/wmp", h ? h : ".");
	DIR *d = opendir(cd); if (!d) return; struct dirent *e;
	while ((e = readdir(d))) { char p[1100]; struct stat st; snprintf(p, sizeof p, "%s/%s", cd, e->d_name); if (e->d_name[0] != '.' && stat(p, &st) == 0 && time(NULL) - st.st_mtime > 7 * 86400) unlink(p); }
	closedir(d);
}

/* a second "wayhorn-wmp FILE..." hands its files to the running player and exits */
static int sock_srv = -1;
static void sock_path(struct sockaddr_un *a) { const char *rt = getenv("XDG_RUNTIME_DIR"); memset(a, 0, sizeof *a); a->sun_family = AF_UNIX; snprintf(a->sun_path, sizeof a->sun_path, "%s/wayhorn-wmp.sock", rt ? rt : "/tmp"); }
static bool hand_over(int argc, char **argv) {
	struct sockaddr_un a; sock_path(&a); int c = socket(AF_UNIX, SOCK_STREAM, 0); if (c < 0) return false;
	if (connect(c, (struct sockaddr *)&a, sizeof a) != 0) { close(c); return false; }
	for (int i = 1; i < argc; i++) {
		if (!strncmp(argv[i], "--disc=", 7)) { char l[64]; int n = snprintf(l, sizeof l, "@disc %s\n", argv[i] + 7); if (write(c, l, n) < 0) break; continue; }
		char rp[4096]; if (!realpath(argv[i], rp)) continue; if (write(c, rp, strlen(rp)) < 0 || write(c, "\n", 1) < 0) break; }
	close(c); return true;
}
static void sock_listen(void) {
	struct sockaddr_un a; sock_path(&a); unlink(a.sun_path); sock_srv = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (sock_srv < 0) return; if (bind(sock_srv, (struct sockaddr *)&a, sizeof a) != 0 || listen(sock_srv, 4) != 0) { close(sock_srv); sock_srv = -1; }
}
static void open_paths(char **paths, int n) {
	int start[64], ns = 0; taglib_set_strings_unicode(1);
	for (int i = 0; i < n && ns < 64; i++) {
		struct stat st; if (stat(paths[i], &st) != 0 || !media_kind(paths[i])) continue;
		add_track(paths[i], st.st_mtime); gpointer v = g_hash_table_lookup(path_idx, paths[i]); if (v) start[ns++] = GPOINTER_TO_INT(v) - 1;
	}
	db_close(); if (!ns) return; rebuild();
	free(queue); queue = malloc(sizeof(int) * ns); memcpy(queue, start, sizeof(int) * ns); n_queue = ns; q_pos = 0; play_idx(queue[0]); if (trk[queue[0]].video) tab = 0; dirty = true;
}
static void sock_accept(void) {
	int c; while ((c = accept(sock_srv, NULL, NULL)) >= 0) {
		char buf[16384]; int n = 0, r; struct pollfd pf = { c, POLLIN, 0 }; while (n < (int)sizeof buf - 1 && poll(&pf, 1, 150) > 0 && (r = read(c, buf + n, sizeof buf - 1 - n)) > 0) n += r;
		close(c); buf[n] = 0; char *paths[64]; int np = 0; for (char *l = strtok(buf, "\n"); l && np < 64; l = strtok(NULL, "\n")) {
			if (!strncmp(l, "@disc ", 6)) { ap_req = !strcmp(l + 6, "play") ? 1 : !strcmp(l + 6, "rip") ? 2 : !strcmp(l + 6, "burn") ? 3 : 0; if (ap_req) drive_probe(); continue; }
			paths[np++] = l; }
		if (np) open_paths(paths, np);
	}
}

/* AutoPlay's "Play audio CD", "Rip music from CD", "Burn ... using Windows Media Player": once the drive has been read */
static void ap_go(void) {
	if (!ap_req) return;
	int r = ap_req; ap_req = 0;
	if (r == 1) { if (drv.kind == 1) play_audio_cd(0); else if (drv.kind == 2 || drv.kind == 3) play_disc(); }
	else { fwd_tab = -1; tab = r == 2 ? 2 : 3; if (tab == 2 && !rip_n && drv.present) rip_start(); }
	dirty = true;
}
int main(int argc, char **argv) {
	lib_mx_init();
	navwidth_load();
	if (hand_over(argc, argv)) return 0;                          /* already running: it takes the files */
	ui_init(); ui_dark_text(true); cache_trim();
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display);
	wl_registry_add_listener(reg, &reg_listener, NULL); wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);
	player_init();
	scan_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	lib_load(); pl_scan(); mpris_init(); sock_listen();
	for (int i = 1; i < argc; i++) if (!strncmp(argv[i], "--disc=", 7)) { ap_req = !strcmp(argv[i] + 7, "play") ? 1 : !strcmp(argv[i] + 7, "rip") ? 2 : !strcmp(argv[i] + 7, "burn") ? 3 : 0; if (ap_req) drive_probe(); }
	scanning = true; pthread_t th; pthread_create(&th, NULL, scan_thread, NULL); pthread_detach(th);
	rebuild();
	{ char *ap[64]; static char rps[64][4096]; int na = 0; for (int i = 1; i < argc && na < 64; i++) if (realpath(argv[i], rps[na])) ap[na] = rps[na], na++; if (na) open_paths(ap, na); }   /* files given on the command line play right away */
	G.surface = wl_compositor_create_surface(G.compositor);
	G.xsurf = xdg_wm_base_get_xdg_surface(G.wm, G.surface); xdg_surface_add_listener(G.xsurf, &xs_listener, NULL);
	G.top = xdg_surface_get_toplevel(G.xsurf); xdg_toplevel_add_listener(G.top, &top_listener, NULL);
	xdg_toplevel_set_title(G.top, "Wayhorn Media Player"); xdg_toplevel_set_app_id(G.top, "wayhorn-wmp");
	xdg_toplevel_set_min_size(G.top, 720, 420);
	wl_surface_commit(G.surface);
	G.running = true;
	uint64_t next = now_ms() + 250;
	while (G.running) {
		wl_display_flush(G.display);
		if (!wl_loop_prepare(G.display)) break;
		int wait = (int)(next - now_ms()); if (wait < 0) wait = 0;
		if (((tab == 0 && is_playing) || disc_play) && wait > 30) wait = 30;
		struct pollfd pf[11] = { { wl_display_get_fd(G.display), POLLIN, 0 }, { scan_fd, POLLIN, 0 } };
		pf[10].fd = sock_srv; pf[10].events = POLLIN; pf[10].revents = 0;
		for (int i = 0; i < 8; i++) { pf[2 + i].fd = procs[i].used ? procs[i].fd : -1; pf[2 + i].events = POLLIN; pf[2 + i].revents = 0; }
		if (poll(pf, 11, wait) > 0 && (pf[0].revents & POLLIN)) { if (wl_display_read_events(G.display) < 0) break; } else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		for (int i = 0; i < 8; i++) if (procs[i].used && (pf[2 + i].revents & (POLLIN | POLLHUP))) proc_read(&procs[i]);
		if (sock_srv >= 0 && (pf[10].revents & POLLIN)) sock_accept();
		if (pf[1].revents & POLLIN) { uint64_t v; if (read(scan_fd, &v, 8)) {} if (!scanning && seen) { prune_unseen(); free(seen); seen = NULL; db_close(); } if (!scanning) pl_scan(); rebuild(); dirty = true; }
		while (g_main_context_iteration(NULL, FALSE)) {}
		mpris_notify(); tb_progress("wayhorn-wmp", "", disc_pct);
		if (now_ms() >= drive_next) { drive_next = now_ms() + 4000; if (burn_stage == -1 && rip_cur < 0) drive_probe(); }
		if (disc_play) {
			if (wd_poll()) dirty = true;
			is_paused = wd_paused();
			if (disc_pk == 1) {                                          /* audio CD: time and length are those of the track, not of the disc */
				if (cd_nc == 0) { cd_nc = wd_chapters(cd_st, 100); cd_end = wd_dur(); }
				int c = wd_cur_chapter(); if (c >= cd_nc) c = cd_nc - 1; if (c < 0) c = 0; disc_cur = c;
				if (cd_nc > 0) { double t0 = cd_st[c], t1 = c + 1 < cd_nc ? cd_st[c + 1] : (wd_dur() > 0 ? wd_dur() : cd_end); pos_ns = (gint64)(fmax(0, wd_pos() - t0) * GST_SECOND); dur_ns = (gint64)(fmax(0, t1 - t0) * GST_SECOND); }
			} else { pos_ns = (gint64)(wd_pos() * GST_SECOND); dur_ns = (gint64)(wd_dur() * GST_SECOND); }
			if (wd_ended()) { player_stop(); dirty = true; }
		}
		if (tab == 0 && is_playing && !stream_video && vis_mode >= 1 && vis_mode <= VIS_CUSTOM_MAX) { if (!is_paused && vis_tick()) dirty = true; }
		else if (tab == 0 && is_playing && pull_frames()) dirty = true;
		if (now_ms() >= next) { next = now_ms() + 250; if ((hover >= 200 && hover <= 207) || hover == 345) dirty = true; player_poll(); if (is_playing || scanning || search_focus) dirty = true; }
		if (dirty) redraw();
	}
	player_stop();
	return 0;
}
