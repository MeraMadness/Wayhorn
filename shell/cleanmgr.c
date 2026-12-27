/* wayhorn-cleanmgr: Disk Cleanup, as Vista's cleanmgr.exe. Its dialogs are laid out from cleanmgr.exe.mui's own
 * templates (1150 the options, 116 the drive selection, 102 calculating, 101 the Disk Cleanup page, 110 More Options,
 * 106 cleaning; 1 dialog unit = 1.5 px across, 1.625 px down) and measured against the real one in the VM.
 *
 * What it cleans is what Linux has in the place of Vista's handlers, under Vista's names:
 *   Downloaded Program Files   the packages your package managers keep (pip, npm, Cargo, Go, the AUR helpers; with
 *                              "Files from all users" also Portage, pacman, APT, DNF, XBPS, zypper and apk's caches)
 *   Temporary Internet Files   the browsers' caches          Recycle Bin   the freedesktop trash
 *   Temporary files            /tmp and /var/tmp files untouched for a week (yours; all users': everyone's)
 *   Thumbnails                 ~/.cache/thumbnails and Wayhorn's own thumbnail caches
 *   Per user archived error reports   Wayhorn's crash reports
 *   System error memory dump files    systemd-coredump's and /var/crash (all users)
 *   Old System Log Files              rotated logs in /var/log (all users)
 * Only the chosen drive: what lies on another file system is not counted and not touched.
 * "Files from all users" runs its scan and cleanup as root through pkexec (Wayhorn's UAC asks), as Vista elevates.
 *
 *   wayhorn-cleanmgr [/d <mount point>]          the options box first, then the drive (if more than one), ...
 *   wayhorn-cleanmgr --helper                   (as root, from pkexec) the all-users worker, commands on stdin
 * Tests: WAYHORN_CLEANMGR_SYSROOT=<dir> puts the system folders under <dir>; WAYHORN_CLEANMGR_NOPKEXEC=1 starts the
 * helper without pkexec. */
#define _GNU_SOURCE
#include <cairo.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "tbprogress.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#define DUX(d) ((d) * 1.5)                      /* dialog units of a top-level box */
#define DUY(d) ((d) * 1.625)
#define PX(d) (10.5 + (d) * 1.5)                /* dialog units of a page of the property sheet (measured) */
#define PY(d) (29.1 + (d) * 1.625)
#define BIGFONT "Segoe UI 12"

/* ---------- categories ---------- */
enum { C_DOWNLOAD, C_INTERNET, C_RECYCLE, C_TEMP, C_THUMBS, C_ERRORS, C_DUMPS, C_LOGS, N_CAT };
struct cat {
	const char *name, *desc, *desc_all, *icon, *view;
	bool def_on, system_only, has_view;
	long long size; bool checked, shown;
};
static struct cat cats[N_CAT] = {
	[C_DOWNLOAD] = { "Downloaded Program Files",
		"Downloaded Program Files are packages that your package managers (pip, npm, Cargo, Go, the AUR helpers) downloaded and keep so that they can install them again without downloading them. They are downloaded again when they are needed.",
		"Downloaded Program Files are packages that your package managers downloaded and keep so that they can install them again without downloading them: your system's (Portage, pacman, APT, DNF, XBPS, zypper or apk) and every user's (pip, npm, Cargo, Go, the AUR helpers). They are downloaded again when they are needed.",
		"download", NULL, true, false, true },
	[C_INTERNET] = { "Temporary Internet Files",
		"The Temporary Internet Files folders contain webpages that your browsers stored on your hard disk for quick viewing. Your personalized settings for webpages will be left intact.", NULL,
		"internet", NULL, true, false, true },
	[C_RECYCLE] = { "Recycle Bin",
		"The Recycle Bin contains files you have deleted from your computer. These files are not permanently removed until you empty the Recycle Bin.", NULL,
		"recycle", NULL, false, false, true },
	[C_TEMP] = { "Temporary files",
		"Programs sometimes store temporary information in a TEMP folder. Before a program closes, it usually deletes this information.\n\nYou can safely delete temporary files that have not been modified in over a week.", NULL,
		"temp", NULL, false, false, false },
	[C_THUMBS] = { "Thumbnails",
		"Your computer keeps a copy of all of your picture, video, and document thumbnails so they can be displayed quickly when you open a folder. If you delete these thumbnails, they will be automatically recreated as needed.", NULL,
		"thumbs", NULL, true, false, false },
	[C_ERRORS] = { "Per user archived error reports",
		"Files used for error reporting and solution checking.", NULL,
		"wer", NULL, false, false, false },
	[C_DUMPS] = { "System error memory dump files",
		"The memory of programs that stopped working, saved when they crashed (systemd-coredump, /var/crash) so that the problem can be studied. You can delete them if you do not need them.", NULL,
		"wer", NULL, false, true, false },
	[C_LOGS] = { "Old System Log Files",
		"Old copies of the system's log files, put aside (and usually compressed) when the logs were rotated. The logs in use are not touched.", NULL,
		"logs", NULL, false, true, false },
};

/* ---------- the walk: sizes and deletion on one file system ---------- */
struct ctx { uid_t uid; char home[1024]; dev_t dev; bool all; volatile bool *cancel; };
static long long walk(const char *path, const struct ctx *c, bool del, int older_days, bool own_only, int depth) {
	struct stat st;
	if (lstat(path, &st) != 0 || st.st_dev != c->dev || depth > 64) return 0;
	if (c->cancel && *c->cancel) return 0;
	long long n = 0;
	if (S_ISDIR(st.st_mode)) {
		DIR *d = opendir(path); if (!d) return 0;
		struct dirent *e;
		while ((e = readdir(d))) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
			if (older_days > 0 && depth == 0 && (!strncmp(e->d_name, "systemd-private-", 16) || !strcmp(e->d_name, ".X11-unix") || !strcmp(e->d_name, ".ICE-unix") ||
			    !strcmp(e->d_name, ".XIM-unix") || !strcmp(e->d_name, ".font-unix") || !strcmp(e->d_name, ".Test-unix") || !strncmp(e->d_name, "tmux-", 5)))
				continue;                                           /* the temp folders: never the services' private ones or the display's sockets */
			char p[PATH_MAX]; if (snprintf(p, sizeof p, "%s/%s", path, e->d_name) >= (int)sizeof p) continue;
			n += walk(p, c, del, older_days, own_only, depth + 1);
		}
		closedir(d);
		if (del && depth > 0) rmdir(path);                          /* emptied: gone (one still holding something stays) */
		return n;
	}
	if (!S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode)) return 0;      /* sockets, pipes, devices: never */
	if (own_only && st.st_uid != c->uid) return 0;
	if (older_days > 0 && time(NULL) - st.st_mtime < older_days * 86400L && time(NULL) - st.st_atime < older_days * 86400L) return 0;
	n = (long long)st.st_blocks * 512;
	if (del && unlink(path) != 0) n = 0;
	return n;
}
static const char *sysroot(void) { const char *r = getenv("WAYHORN_CLEANMGR_SYSROOT"); return r ? r : ""; }
/* the folders of a category (paths, NULL-ended; older_days / own_only for the temp folders) */
static int cat_paths(int id, const struct ctx *c, char out[][PATH_MAX], int max, int *older, bool *own) {
	int n = 0; *older = 0; *own = false;
	#define ADD(...) do { if (n < max) snprintf(out[n++], PATH_MAX, __VA_ARGS__); } while (0)
	const char *h = c->home, *r = sysroot();
	switch (id) {
	case C_DOWNLOAD: {
		static const char *u[] = { ".cache/pip", ".npm/_cacache", ".cache/yarn", ".cargo/registry/cache", ".cache/go-build", ".cache/yay", ".cache/paru/clone", ".cache/pnpm", ".gradle/caches/modules-2/files-2.1" };
		for (unsigned i = 0; i < sizeof u / sizeof *u; i++) ADD("%s/%s", h, u[i]);
		if (c->all) {
			static const char *s[] = { "/var/cache/distfiles", "/var/cache/binpkgs", "/usr/portage/distfiles", "/var/cache/pacman/pkg", "/var/cache/apt/archives",
			                           "/var/cache/dnf", "/var/cache/xbps", "/var/cache/zypp/packages", "/var/cache/apk" };
			for (unsigned i = 0; i < sizeof s / sizeof *s; i++) ADD("%s%s", r, s[i]);
		}
		break; }
	case C_INTERNET: {
		static const char *b[] = { ".cache/mozilla/firefox", ".cache/librewolf", ".cache/floorp", ".cache/chromium", ".cache/google-chrome", ".cache/google-chrome-beta",
		                           ".cache/BraveSoftware", ".cache/vivaldi", ".cache/microsoft-edge", ".cache/opera", ".cache/epiphany", ".cache/net.imput.helium",
		                           ".cache/thorium", ".cache/zen" };
		for (unsigned i = 0; i < sizeof b / sizeof *b; i++) ADD("%s/%s", h, b[i]);
		break; }
	case C_RECYCLE: ADD("%s/.local/share/Trash/files", h); ADD("%s/.local/share/Trash/info", h); ADD("%s/.local/share/Trash/expunged", h); break;
	case C_TEMP: ADD("%s/tmp", r); ADD("%s/var/tmp", r); *older = 7; *own = !c->all; break;
	case C_THUMBS: ADD("%s/.cache/thumbnails", h); ADD("%s/.cache/wayhorn/thumbs", h); ADD("%s/.cache/wayhorn/mediacenter/thumbs", h); ADD("%s/.cache/wayhorn/photos/thumbs", h); break;
	case C_ERRORS: ADD("%s/.local/state/wayhorn/crashes", h); ADD("%s/.cache/wayhorn/mediacenter/crashes", h); break;
	case C_DUMPS: if (c->all) { ADD("%s/var/lib/systemd/coredump", r); ADD("%s/var/crash", r); } break;
	case C_LOGS: break;                                              /* walked file by file below */
	}
	#undef ADD
	return n;
}
/* crash reports are files beside others (crash-*.txt): matched by name */
static long long crash_files(const char *dir, const struct ctx *c, bool del) {
	DIR *d = opendir(dir); if (!d) return 0; struct dirent *e; long long n = 0;
	while ((e = readdir(d))) {
		if (strncmp(e->d_name, "crash-", 6)) continue;
		char p[PATH_MAX]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		struct stat st; if (lstat(p, &st) || !S_ISREG(st.st_mode) || st.st_dev != c->dev) continue;
		long long s = (long long)st.st_blocks * 512; if (del && unlink(p) != 0) s = 0; n += s;
	}
	closedir(d); return n;
}
/* rotated logs: name.1, name.2.gz, name-20261201, *.old, *.gz under /var/log (never the live ones) */
static bool rotated(const char *n) {
	size_t l = strlen(n);
	if (l > 3 && (!strcmp(n + l - 3, ".gz") || !strcmp(n + l - 3, ".xz") || !strcmp(n + l - 4, ".bz2") || !strcmp(n + l - 4, ".zst") || !strcmp(n + l - 4, ".old"))) return true;
	const char *dot = strrchr(n, '.'); if (dot && dot[1] >= '0' && dot[1] <= '9' && strspn(dot + 1, "0123456789") == strlen(dot + 1)) return true;
	const char *dash = strrchr(n, '-'); if (dash && strlen(dash + 1) == 8 && strspn(dash + 1, "0123456789") == 8) return true;
	return false;
}
static long long old_logs(const char *dir, const struct ctx *c, bool del, int depth) {
	DIR *d = opendir(dir); if (!d || depth > 4) { if (d) closedir(d); return 0; }
	struct dirent *e; long long n = 0;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[PATH_MAX]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		struct stat st; if (lstat(p, &st) || st.st_dev != c->dev) continue;
		if (S_ISDIR(st.st_mode)) { if (strcmp(e->d_name, "journal")) n += old_logs(p, c, del, depth + 1); continue; }
		if (!S_ISREG(st.st_mode) || !rotated(e->d_name)) continue;
		long long s = (long long)st.st_blocks * 512; if (del && unlink(p) != 0) s = 0; n += s;
	}
	closedir(d); return n;
}
static long long cat_run(int id, const struct ctx *c, bool del) {
	char paths[24][PATH_MAX]; int older; bool own;
	int n = cat_paths(id, c, paths, 24, &older, &own);
	long long t = 0;
	for (int i = 0; i < n; i++) t += walk(paths[i], c, del, older, own, 0);
	if (id == C_ERRORS) { char d1[PATH_MAX]; snprintf(d1, sizeof d1, "%s/.local/state/wayhorn", c->home); t += crash_files(d1, c, del);
		snprintf(d1, sizeof d1, "%s/.cache/wayhorn/mediacenter", c->home); t += crash_files(d1, c, del); }
	if (id == C_LOGS && c->all) { char d1[PATH_MAX]; snprintf(d1, sizeof d1, "%s/var/log", sysroot()); t += old_logs(d1, c, del, 0); }
	return t;
}
/* the file systems the categories live on (for the drive selection) */
static bool cat_on_dev(int id, const struct ctx *c, dev_t *devs, int *nd, int max) {
	char paths[24][PATH_MAX]; int older; bool own; int n = cat_paths(id, c, paths, 24, &older, &own);
	if (id == C_LOGS && c->all) snprintf(paths[n++], PATH_MAX, "%s/var/log", sysroot());
	if (id == C_ERRORS) snprintf(paths[n++], PATH_MAX, "%s/.local/state/wayhorn", c->home);
	bool any = false;
	for (int i = 0; i < n; i++) {
		struct stat st; if (stat(paths[i], &st) != 0) continue; any = true;
		bool seen = false; for (int k = 0; k < *nd; k++) if (devs[k] == st.st_dev) seen = true;
		if (!seen && *nd < max) devs[(*nd)++] = st.st_dev;
	}
	return any;
}

/* ---------- the all-users helper (root, through pkexec): "ctx uid home dev" then "scan id" / "clean id" ---------- */
static int helper_main(void) {
	struct ctx c = { 0 }; c.all = true; char line[2048];
	setvbuf(stdout, NULL, _IOLBF, 0);
	while (fgets(line, sizeof line, stdin)) {
		unsigned uid; unsigned long long dev; int id;
		if (sscanf(line, "ctx %u %llu %1023s", &uid, &dev, c.home) == 3) { c.uid = uid; c.dev = (dev_t)dev; printf("ok\n"); }
		else if (sscanf(line, "scan %d", &id) == 1 && id >= 0 && id < N_CAT) printf("size %d %lld\n", id, cat_run(id, &c, false));
		else if (sscanf(line, "clean %d", &id) == 1 && id >= 0 && id < N_CAT) printf("cleaned %d %lld\n", id, cat_run(id, &c, true));
		else if (!strncmp(line, "quit", 4)) break;
	}
	return 0;
}
static pid_t hp_pid; static FILE *hp_in, *hp_out;
static bool helper_start(void) {
	int a[2], b[2]; if (pipe(a) || pipe(b)) return false;
	char self[PATH_MAX]; ssize_t k = readlink("/proc/self/exe", self, sizeof self - 1); if (k <= 0) return false; self[k] = 0;
	pid_t p = fork();
	if (p == 0) {
		dup2(a[0], 0); dup2(b[1], 1); close(a[0]); close(a[1]); close(b[0]); close(b[1]);
		if (getenv("WAYHORN_CLEANMGR_NOPKEXEC")) execl(self, self, "--helper", (char *)NULL);
		else execlp("pkexec", "pkexec", self, "--helper", (char *)NULL);
		_exit(127);
	}
	close(a[0]); close(b[1]);
	if (p < 0) return false;
	hp_pid = p; hp_in = fdopen(a[1], "w"); hp_out = fdopen(b[0], "r");
	return hp_in && hp_out;
}
static bool helper_cmd(const char *cmd, char *reply, size_t n) {
	if (!hp_in) return false;
	fprintf(hp_in, "%s\n", cmd); fflush(hp_in);
	return fgets(reply, (int)n, hp_out) != NULL;
}

/* ---------- state ---------- */
enum { ST_OPTIONS, ST_DRIVES, ST_CALC, ST_MAIN, ST_CLEAN, ST_QUIT };
static int stage = ST_OPTIONS;
static bool all_users, want_drive_arg;
static struct ctx C;
static char drive_mp[PATH_MAX] = "/";                   /* the mount point chosen */
static dev_t drives[16]; static char drive_name[16][PATH_MAX]; static int n_drives, drive_sel;
static int sel_cat = -1, list_top, tab;                 /* the list's selection and scroll, the property sheet's tab */
static volatile bool worker_cancel; static volatile int worker_done, worker_cur = -1; static volatile double worker_frac;
static int vis[N_CAT], n_vis;                           /* the categories shown, in order */
static bool confirm_open;
static long long total_size(bool checked_only) { long long t = 0; for (int i = 0; i < N_CAT; i++) if (cats[i].shown && (!checked_only || cats[i].checked)) t += cats[i].size; return t; }
static void fmt_size(long long b, char *o, size_t n) {
	if (b < 1024) { snprintf(o, n, "%lld bytes", b); return; }
	static const char *u[] = { "KB", "MB", "GB", "TB" }; double v = b / 1024.0; int k = 0;
	while (v >= 1000 && k < 3) { v /= 1024; k++; }
	if (v >= 100) snprintf(o, n, "%.0f %s", v, u[k]); else if (v >= 10) snprintf(o, n, "%.1f %s", v, u[k]); else snprintf(o, n, "%.2f %s", v, u[k]);
}
static void drive_label(char *o, size_t n) { snprintf(o, n, "(%s)", drive_mp); }

/* ---------- mounts ---------- */
static bool mount_of(dev_t dev, char *out, size_t n) {           /* the mount point of a device, from mountinfo */
	FILE *f = fopen("/proc/self/mountinfo", "r"); if (!f) return false;
	char line[4096]; bool ok = false; size_t best = SIZE_MAX;
	while (fgets(line, sizeof line, f)) {
		unsigned ma, mi; char mp[PATH_MAX];
		if (sscanf(line, "%*d %*d %u:%u %*s %4095s", &ma, &mi, mp) != 3) continue;
		if (makedev(ma, mi) != dev) continue;
		if (strlen(mp) < best) { best = strlen(mp); snprintf(out, n, "%s", mp); ok = true; }   /* the shortest (not a bind mount inside) */
	}
	fclose(f); return ok;
}

/* ---------- the worker: scanning, cleaning ---------- */
static void *scan_thread(void *a) {
	(void)a;
	for (int k = 0; k < n_vis && !worker_cancel; k++) {
		int i = vis[k]; worker_cur = i; worker_frac = (double)k / n_vis;
		if (all_users) { char cmd[64], r[256]; snprintf(cmd, sizeof cmd, "scan %d", i); long long s = 0; int id;
			if (helper_cmd(cmd, r, sizeof r)) sscanf(r, "size %d %lld", &id, &s); cats[i].size = s; }
		else cats[i].size = cat_run(i, &C, false);
	}
	worker_frac = 1; worker_done = 1; return NULL;
}
static void *clean_thread(void *a) {
	(void)a; long long all = total_size(true), done = 0;
	for (int k = 0; k < n_vis && !worker_cancel; k++) {
		int i = vis[k]; if (!cats[i].checked) continue;
		worker_cur = i;
		if (all_users) { char cmd[64], r[256]; snprintf(cmd, sizeof cmd, "clean %d", i); helper_cmd(cmd, r, sizeof r); }
		else cat_run(i, &C, true);
		done += cats[i].size; worker_frac = all > 0 ? (double)done / all : 1;
	}
	worker_frac = 1; worker_done = 1; return NULL;
}
static void start_worker(void *(*fn)(void *)) { worker_done = 0; worker_cancel = false; worker_frac = 0; pthread_t t; pthread_create(&t, NULL, fn, NULL); pthread_detach(t); }

/* ---------- windows: the stage's box, and the confirmation over it ---------- */
struct win { struct wl_surface *s; struct xdg_surface *xs; struct xdg_toplevel *top; int w, h; bool configured, open; };
static struct {
	struct wl_display *display; struct wl_compositor *compositor; struct wl_shm *shm; struct wl_seat *seat;
	struct wl_pointer *pointer; struct wl_keyboard *keyboard; struct xdg_wm_base *wm;
} G;
static struct win M, D;                                 /* the main box, the confirmation */
static struct wl_surface *ptr_surf, *kb_surf;
static double px = -1, py = -1; static bool mouse_down; static int hover = -1, press = -1;
static cairo_surface_t *ic_cat[N_CAT], *ic_app32, *ic_drive32, *ic_programs32, *ic_shield16;

static void draw_main(cairo_t *cr);
static void draw_confirm(cairo_t *cr);
static void draw_stage(cairo_t *cr);
struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) { struct buf *buf = data; wl_buffer_destroy(b); munmap(buf->data, buf->size); free(buf); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };
static void paint(struct win *w, void (*fn)(cairo_t *)) {
	if (!w->open || !w->configured) return;
	int stride = w->w * 4; size_t size = (size_t)stride * w->h;
	int fd = memfd_create("wayhorn-cleanmgr", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w->w, w->h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buffer_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w->w, w->h, stride);
	cairo_t *cr = cairo_create(cs); fn(cr); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(w->s, wb, 0, 0); wl_surface_damage_buffer(w->s, 0, 0, w->w, w->h); wl_surface_commit(w->s);
}
static void redraw(void) { paint(&M, draw_stage); if (confirm_open) paint(&D, draw_confirm); }
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { struct win *w = d; xdg_surface_ack_configure(xs, serial); w->configured = true; redraw(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) { (void)d; (void)t; (void)w; (void)h; (void)s; }
static void top_close(void *d, struct xdg_toplevel *t) {
	(void)t;
	if (d == &D) { confirm_open = false; struct win *w = &D; xdg_toplevel_destroy(w->top); xdg_surface_destroy(w->xs); wl_surface_destroy(w->s); w->open = false; return; }
	worker_cancel = true; stage = ST_QUIT;
}
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };
static void win_open(struct win *w, const char *title, int width, int height, struct win *parent) {
	w->w = width; w->h = height; w->configured = false; w->open = true;
	w->s = wl_compositor_create_surface(G.compositor);
	w->xs = xdg_wm_base_get_xdg_surface(G.wm, w->s); xdg_surface_add_listener(w->xs, &xs_listener, w);
	w->top = xdg_surface_get_toplevel(w->xs); xdg_toplevel_add_listener(w->top, &top_listener, w);
	xdg_toplevel_set_title(w->top, title); xdg_toplevel_set_app_id(w->top, "wayhorn-cleanmgr");
	xdg_toplevel_set_min_size(w->top, width, height); xdg_toplevel_set_max_size(w->top, width, height);
	if (parent && parent->open) xdg_toplevel_set_parent(w->top, parent->top);
	wl_surface_commit(w->s);
}
static void win_close(struct win *w) {
	if (!w->open) return;
	xdg_toplevel_destroy(w->top); xdg_surface_destroy(w->xs); wl_surface_destroy(w->s); w->open = false;
}
static void go(int st);

/* ---------- small drawing helpers ---------- */
static bool inr(double x, double y, double w, double h) { return px >= x && px < x + w && py >= y && py < y + h; }
static void face(cairo_t *cr, int w, int h) { ui_set_face(cr); cairo_rectangle(cr, 0, 0, w, h); cairo_fill(cr); }
static void text(cairo_t *cr, const char *t, double x, double y, double w, int align) { ui_text(cr, ui_font, t, x, y, w, align, 0, 0, 0, 1, false); }
static int wrap(cairo_t *cr, const char *font, const char *t, double x, double y, double w, double lh, double r, double g, double b) {
	/* word-wrapped lines of lh px (paragraphs at \n); returns the lines drawn */
	char buf[2048]; snprintf(buf, sizeof buf, "%s", t); int lines = 0;
	char *para = buf, *pe;
	do {
		pe = strchr(para, '\n'); if (pe) *pe = 0;
		char line[1024] = ""; char *sv = NULL, *wd = strtok_r(para, " ", &sv);
		if (!wd) lines++;
		while (wd) {
			char tryl[1100]; snprintf(tryl, sizeof tryl, "%s%s%s", line, line[0] ? " " : "", wd);
			if (line[0] && ui_text_width(font, tryl) > w) { ui_text(cr, font, line, x, y + lh * lines++, w, 0, r, g, b, 1, false); snprintf(line, sizeof line, "%s", wd); }
			else snprintf(line, sizeof line, "%s", tryl);
			wd = strtok_r(NULL, " ", &sv);
		}
		if (line[0]) ui_text(cr, font, line, x, y + lh * lines++, w, 0, r, g, b, 1, false);
		para = pe ? pe + 1 : NULL;
	} while (para);
	return lines;
}
static void button(cairo_t *cr, int id, const char *label, double x, double y, double w, double h, bool def, bool enabled) {
	bool hot = enabled && hover == id;
	ui_button_frame(cr, x, y, w, h, ui_button_state(enabled, hot, hot && press == id && mouse_down, def));
	double g = enabled ? 0 : 0.55; ui_text_mn(cr, ui_font, label, x, y + (h - 15) / 2, w, 1, g, g, g, 1, false);
}
static void icon(cairo_t *cr, cairo_surface_t *s, double x, double y) { if (s) { cairo_set_source_surface(cr, s, x, y); cairo_paint(cr); } }
static void groupbox(cairo_t *cr, const char *title, double x, double y, double w, double h) {
	if (!ui_vstyle_control(cr, "controls/groupbox", 0, x, y + 6, w, h - 6)) {
		cairo_set_source_rgb(cr, 0.835, 0.875, 0.898); cairo_set_line_width(cr, 1);
		double r = 3, X = x + 0.5, Y = y + 6.5, W = w - 1, H = h - 7;
		cairo_new_sub_path(cr); cairo_arc(cr, X + W - r, Y + r, r, -M_PI / 2, 0); cairo_arc(cr, X + W - r, Y + H - r, r, 0, M_PI / 2);
		cairo_arc(cr, X + r, Y + H - r, r, M_PI / 2, M_PI); cairo_arc(cr, X + r, Y + r, r, M_PI, 3 * M_PI / 2); cairo_close_path(cr); cairo_stroke(cr);
	}
	int tw = ui_text_width(ui_font, title);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 8, y, tw + 6, 14); cairo_fill(cr);
	text(cr, title, x + 11, y - 1, tw + 4, 0);
}
static void progress(cairo_t *cr, double x, double y, double w, double h, double f) {
	if (ui_vstyle_control(cr, "controls/progress_bar", 0, x, y, w, h)) { if (f > 0.002) ui_vstyle_control(cr, "controls/progress_fill", 0, x + 1, y + 1, (w - 2) * f, h - 2); return; }
	cairo_set_source_rgb(cr, 0.73, 0.73, 0.73); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_stroke(cr);
	cairo_pattern_t *bg = cairo_pattern_create_linear(0, y, 0, y + h); cairo_pattern_add_color_stop_rgb(bg, 0, 0.93, 0.93, 0.93); cairo_pattern_add_color_stop_rgb(bg, 1, 0.86, 0.86, 0.86);
	cairo_set_source(cr, bg); cairo_rectangle(cr, x + 1, y + 1, w - 2, h - 2); cairo_fill(cr); cairo_pattern_destroy(bg);
	double fw = (w - 2) * fmin(1, fmax(0, f)); if (fw < 1) return;
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	cairo_pattern_add_color_stop_rgb(g, 0, 0.80, 0.95, 0.78); cairo_pattern_add_color_stop_rgb(g, 0.45, 0.30, 0.82, 0.28); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.10, 0.70, 0.10); cairo_pattern_add_color_stop_rgb(g, 1, 0.35, 0.85, 0.30);
	cairo_set_source(cr, g); cairo_rectangle(cr, x + 1, y + 1, fw, h - 2); cairo_fill(cr); cairo_pattern_destroy(g);
}
static void cmdlink_arrow(cairo_t *cr, double x, double y, bool hot) {
	if (ui_vstyle_glyph(cr, "controls/commandlink_glyph", hot ? 1 : 0, x - 4, y - 4, 20, 20)) return;
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	cairo_set_source_rgb(cr, hot ? 0.09 : 0.13, hot ? 0.70 : 0.62, hot ? 0.09 : 0.13); cairo_set_line_width(cr, 2.4);
	cairo_move_to(cr, x + 1, y + 6); cairo_line_to(cr, x + 11, y + 6); cairo_stroke(cr);
	cairo_move_to(cr, x + 6.5, y + 1.5); cairo_line_to(cr, x + 11, y + 6); cairo_line_to(cr, x + 6.5, y + 10.5); cairo_stroke(cr);
}

/* ---------- 1150: Disk Cleanup Options (450 x 179) ---------- */
enum { H_MINE = 1, H_ALL, H_CANCEL, H_OK, H_EXIT, H_COMBO, H_VIEW, H_LINK, H_TAB0, H_TAB1, H_PROGRAMS, H_DELETE, H_DCANCEL, H_ROW = 100, H_CHECK = 200, H_SCROLL = 300 };
static int focus_link;                                  /* the options box's focused link (0 mine, 1 all) */
static void draw_options(cairo_t *cr) {
	face(cr, M.w, M.h);
	icon(cr, ic_app32, 15, 13);
	ui_text(cr, BIGFONT, "Choose which files to clean up", 54, 15, 380, 0, 0.10, 0.10, 0.10, 1, false);
	for (int k = 0; k < 2; k++) {
		double x = DUX(13), y = DUY(k ? 63 : 34), w = DUX(275), h = DUY(26); int id = k ? H_ALL : H_MINE;
		bool hot = hover == id;
		if (hot && !ui_vstyle_control(cr, "controls/commandlink", mouse_down && press == id ? 2 : 1, x, y, w, h)) ui_glass_hover(cr, x, y, w, h, 3, mouse_down && press == id ? 1 : 0);
		if (focus_link == k) { cairo_set_source_rgba(cr, 0.2, 0.2, 0.2, 0.8); cairo_set_line_width(cr, 1); double dsh[2] = { 1, 1 }; cairo_set_dash(cr, dsh, 2, 0);
			cairo_rectangle(cr, x + 1.5, y + 1.5, w - 3, h - 3); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0); }
		if (k == 0) cmdlink_arrow(cr, x + 10, y + h / 2 - 6, hot);
		else icon(cr, ic_shield16, x + 8, y + h / 2 - 8);
		double r = hot ? 7 / 255.0 : 21 / 255.0, g = hot ? 74 / 255.0 : 28 / 255.0, b = hot ? 229 / 255.0 : 85 / 255.0;
		ui_text_mn(cr, BIGFONT, k ? "&Files from all users on this computer" : "&My files only", x + (k ? 30 : 33), y + h / 2 - 11, w - 40, 0, r, g, b, 1, false);
		if (hot) { int tw = ui_text_width(BIGFONT, k ? "Files from all users on this computer" : "My files only"); cairo_set_source_rgb(cr, r, g, b); cairo_rectangle(cr, x + (k ? 30 : 33), y + h / 2 + 8, tw, 1); cairo_fill(cr); }
	}
	button(cr, H_CANCEL, "&Cancel", DUX(240), DUY(92), DUX(50), DUY(14), true, true);
}

/* ---------- 116: Drive Selection (306 x 133) ---------- */
static bool combo_open;
static void draw_drives(cairo_t *cr) {
	face(cr, M.w, M.h);
	text(cr, "Select the drive you want to clean up.", DUX(14), DUY(8), DUX(176), 0);
	ui_text_mn(cr, ui_font, "&Drives:", DUX(14), DUY(21), DUX(49), 0, 0, 0, 0, 1, false);
	double cx = DUX(13), cy = DUY(32), cw = DUX(174), ch = 21;
	ui_combo_frame(cr, cx, cy, cw, ch, true, hover == H_COMBO, combo_open);
	cairo_surface_t *d16 = ui_icon_or_app("drive-harddisk", 16);
	icon(cr, d16, cx + 4, cy + 2.5); text(cr, drive_name[drive_sel], cx + 24, cy + 3, cw - 46, 0);
	button(cr, H_OK, "OK", DUX(45), DUY(55), DUX(50), DUY(14), true, true);
	button(cr, H_EXIT, "E&xit", DUX(108), DUY(55), DUX(50), DUY(14), false, true);
	if (combo_open) {                                       /* the drop-down list under the box */
		double ly = cy + ch; cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, cx, ly, cw, 18 * n_drives + 2); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.39, 0.39, 0.39); cairo_set_line_width(cr, 1); cairo_rectangle(cr, cx + 0.5, ly + 0.5, cw - 1, 18 * n_drives + 1); cairo_stroke(cr);
		for (int i = 0; i < n_drives; i++) {
			bool hl = hover == H_ROW + i; if (hl) { ui_set_highlight(cr); cairo_rectangle(cr, cx + 1, ly + 1 + i * 18, cw - 2, 18); cairo_fill(cr); }
			icon(cr, d16, cx + 4, ly + 2 + i * 18);
			ui_text(cr, ui_font, drive_name[i], cx + 24, ly + 2 + i * 18, cw - 30, 0, hl ? 1 : 0, hl ? 1 : 0, hl ? 1 : 0, 1, false);
		}
	}
}

/* ---------- 102 / 106: Calculating, Cleaning (335 x 114) ---------- */
static void draw_progress_box(cairo_t *cr, bool cleaning) {
	face(cr, M.w, M.h);
	icon(cr, ic_app32, DUX(7), DUY(7));
	char dl[PATH_MAX + 4], t[600]; drive_label(dl, sizeof dl);
	if (cleaning) {
		wrap(cr, ui_font, "The Disk Cleanup utility is cleaning up unnecessary files on your machine.", DUX(34), DUY(7), DUX(182), 15, 0, 0, 0);
		snprintf(t, sizeof t, "Cleaning up drive %s.", dl); text(cr, t, DUX(7), DUY(38), DUX(152), 0);
		text(cr, "Cleaning:", DUX(7), DUY(59), DUX(32), 0);
	} else {
		snprintf(t, sizeof t, "Disk Cleanup is calculating how much space you can free on %s. This may take a few minutes to complete.", dl);
		wrap(cr, ui_font, t, DUX(33), DUY(7), DUX(183), 15, 0, 0, 0);
		text(cr, "Calculating...", DUX(7), DUY(37), DUX(102), 0);
		text(cr, "Scanning:", DUX(7), DUY(59), DUX(32), 0);
	}
	int cur = worker_cur; if (cur >= 0 && cur < N_CAT) text(cr, cats[cur].name, DUX(44), DUY(59), DUX(172), 0);
	progress(cr, DUX(7), DUY(48), DUX(151), DUY(8), worker_frac);
	button(cr, H_CANCEL, "Cancel", DUX(166), DUY(43), DUX(50), DUY(14), false, true);
}

/* ---------- 101 + 110: the property sheet (373 x 431) ---------- */
#define LX 21
#define LY 99
#define LW 331
#define LH 93
#define ROW 17
#define ROWS 5
static void draw_list(cairo_t *cr) {
	ui_list_box(cr, LX, LY, LW, LH);
	bool sb = n_vis > ROWS; double rw = LW - 2 - (sb ? 17 : 0);
	cairo_save(cr); cairo_rectangle(cr, LX + 1, LY + 1, LW - 2, LH - 2); cairo_clip(cr);
	for (int k = list_top; k < n_vis && k < list_top + ROWS + 1; k++) {
		int i = vis[k]; double y = LY + 2 + (k - list_top) * ROW;
		ui_checkbox(cr, LX + 6, y + 2, cats[i].checked, true, hover == H_CHECK + i, hover == H_CHECK + i && mouse_down);
		icon(cr, ic_cat[i], LX + 21, y);
		bool sel = sel_cat == i;
		char sz[32]; fmt_size(cats[i].size, sz, sizeof sz);
		if (sel) { ui_set_highlight(cr); cairo_rectangle(cr, LX + 38, y, rw - 38 - 1, ROW - 1); cairo_fill(cr); }
		double c = sel ? 1 : 0;
		ui_text(cr, ui_font, cats[i].name, LX + 40, y, rw - 40 - 80, 0, c, c, c, 1, false);
		ui_text(cr, ui_font, sz, LX + rw - 90, y, 84, 2, c, c, c, 1, false);
	}
	cairo_restore(cr);
	if (sb) {
		double track = LH - 2 - 32, th = fmax(track * ROWS / n_vis, 14), ty = (track - th) * list_top / (double)(n_vis - ROWS);
		ui_scrollbar_v(cr, LX + LW - 18, LY + 1, LH - 2, ty, th, hover == H_SCROLL);
	}
}
static void draw_main(cairo_t *cr) {
	face(cr, M.w, M.h);
	/* the tabs and the page */
	const char *tabs[2] = { "Disk Cleanup", "More Options" }; int ntab = all_users ? 2 : 1;
	double tx[2] = { 7, 0 }, tw[2]; for (int k = 0; k < 2; k++) tw[k] = ui_text_width(ui_font, tabs[k]) + 14;
	tx[1] = tx[0] + tw[0];
	ui_tab_page(cr, 6, 27, 359, 368);
	for (int k = 0; k < ntab; k++) if (k != tab) ui_tab_unselected(cr, tx[k], 9, tw[k], k == 0 || tab != k - 1, k == ntab - 1 || tab != k + 1);
	ui_tab_selected(cr, tx[tab] - 2, 7, tw[tab] + 4, 27);
	for (int k = 0; k < ntab; k++) text(cr, tabs[k], tx[k] + 7, k == tab ? 9 : 11, tw[k] - 8, 0);
	if (tab == 0) {
		icon(cr, ic_drive32, 20, 38);
		char t[600], s[32], dl[PATH_MAX + 4]; fmt_size(total_size(false), s, sizeof s); drive_label(dl, sizeof dl);
		snprintf(t, sizeof t, "You can use Disk Cleanup to free up to %s of disk space on %s.", s, dl);
		wrap(cr, ui_font, t, PX(35), PY(7), 268, 14, 0, 0, 0);
		ui_text_mn(cr, ui_font, "&Files to delete:", LX, 80, 200, 0, 0, 0, 0, 1, false);
		draw_list(cr);
		text(cr, "Total amount of disk space you gain:", LX, 203, 240, 0);
		fmt_size(total_size(true), s, sizeof s); text(cr, s, 245, 203, 100, 2);
		groupbox(cr, "Description", LX, 220, LW, 142);
		if (sel_cat >= 0) {
			const char *d = all_users && cats[sel_cat].desc_all ? cats[sel_cat].desc_all : cats[sel_cat].desc;
			wrap(cr, ui_font, d, 31, 241, 309, 13, 0, 0, 0);
			if (cats[sel_cat].has_view) button(cr, H_VIEW, "&View Files", 253, 332, 87, 21, false, true);
		}
		bool lh = hover == H_LINK; double lr = lh ? 0.20 : 0, lg = lh ? 0.40 : 0.40, lb = lh ? 0.80 : 0.80;
		int lw = ui_text(cr, ui_font, "How does Disk Cleanup work?", LX, 372, 300, 0, lr, lg * 0.5 + 0.2, lb, 1, false);
		cairo_set_source_rgb(cr, lr, lg * 0.5 + 0.2, lb); cairo_rectangle(cr, LX, 386, lw, 1); cairo_fill(cr);
	} else {
		groupbox(cr, "Programs and Features", PX(7), PY(7), DUX(221), DUY(62));
		icon(cr, ic_programs32, PX(13), PY(22));
		wrap(cr, ui_font, "You can free more disk space by removing programs that you do not use.", PX(44), PY(22), DUX(179), 14, 0, 0, 0);
		button(cr, H_PROGRAMS, "Cl&ean up...", PX(166), PY(48), DUX(55), DUY(14), false, true);
	}
	button(cr, H_OK, "OK", 213, 402, 72, 21, true, true);
	button(cr, H_CANCEL, "Cancel", 293, 402, 72, 21, false, true);
}
static void draw_stage(cairo_t *cr) {
	switch (stage) {
	case ST_OPTIONS: draw_options(cr); break;
	case ST_DRIVES: draw_drives(cr); break;
	case ST_CALC: draw_progress_box(cr, false); break;
	case ST_MAIN: draw_main(cr); break;
	case ST_CLEAN: draw_progress_box(cr, true); break;
	default: break;
	}
}
/* the confirmation (a task dialog: white with the blue main instruction, the buttons on the grey strip; 354 x 126) */
static void draw_confirm(cairo_t *cr) {
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	ui_set_face(cr); cairo_rectangle(cr, 0, 87, D.w, D.h - 87); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.87, 0.87, 0.87); cairo_rectangle(cr, 0, 87, D.w, 1); cairo_fill(cr);
	wrap(cr, BIGFONT, "Are you sure you want to permanently delete these files?", 16, 18, 320, 21, 0, 0.2, 0.6);
	bool hd = hover == H_DELETE, hc = hover == H_DCANCEL;
	ui_button_frame(cr, 182, 97, 88, 21, ui_button_state(true, hd, hd && mouse_down, true)); text(cr, "Delete Files", 182, 100, 88, 1);
	ui_button_frame(cr, 279, 97, 66, 21, ui_button_state(true, hc, hc && mouse_down, false)); text(cr, "Cancel", 279, 100, 66, 1);
}

/* ---------- hit testing ---------- */
static int hit_main(void) {
	if (stage == ST_OPTIONS) {
		if (inr(DUX(13), DUY(34), DUX(275), DUY(26))) return H_MINE;
		if (inr(DUX(13), DUY(63), DUX(275), DUY(26))) return H_ALL;
		if (inr(DUX(240), DUY(92), DUX(50), DUY(14))) return H_CANCEL;
	} else if (stage == ST_DRIVES) {
		double cx = DUX(13), cy = DUY(32), cw = DUX(174);
		if (combo_open) for (int i = 0; i < n_drives; i++) if (inr(cx, cy + 21 + 1 + i * 18, cw, 18)) return H_ROW + i;
		if (inr(cx, cy, cw, 21)) return H_COMBO;
		if (inr(DUX(45), DUY(55), DUX(50), DUY(14))) return H_OK;
		if (inr(DUX(108), DUY(55), DUX(50), DUY(14))) return H_EXIT;
	} else if (stage == ST_CALC || stage == ST_CLEAN) {
		if (inr(DUX(166), DUY(43), DUX(50), DUY(14))) return H_CANCEL;
	} else if (stage == ST_MAIN) {
		double tw0 = ui_text_width(ui_font, "Disk Cleanup") + 14, tw1 = ui_text_width(ui_font, "More Options") + 14;
		if (inr(7, 7, tw0, 20)) return H_TAB0;
		if (all_users && inr(7 + tw0, 7, tw1, 20)) return H_TAB1;
		if (inr(213, 402, 72, 21)) return H_OK;
		if (inr(293, 402, 72, 21)) return H_CANCEL;
		if (tab == 0) {
			bool sb = n_vis > ROWS;
			if (sb && inr(LX + LW - 18, LY + 1, 17, LH - 2)) return H_SCROLL;
			for (int k = list_top; k < n_vis && k < list_top + ROWS; k++) {
				double y = LY + 2 + (k - list_top) * ROW;
				if (inr(LX + 4, y, 16, ROW)) return H_CHECK + vis[k];
				if (inr(LX + 1, y, LW - 2 - (sb ? 17 : 0), ROW)) return H_ROW + vis[k];
			}
			if (sel_cat >= 0 && cats[sel_cat].has_view && inr(253, 332, 87, 21)) return H_VIEW;
			if (inr(LX, 372, ui_text_width(ui_font, "How does Disk Cleanup work?"), 15)) return H_LINK;
		} else if (inr(PX(166), PY(48), DUX(55), DUY(14))) return H_PROGRAMS;
	}
	return -1;
}
static int hit_confirm(void) {
	if (inr(182, 97, 88, 21)) return H_DELETE;
	if (inr(279, 97, 66, 21)) return H_DCANCEL;
	return -1;
}

/* ---------- actions ---------- */
static void spawn(const char *const argv[]) {
	pid_t p = fork();
	if (p == 0) { setsid(); if (fork() != 0) _exit(0); int fd = open("/dev/null", O_RDWR); if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); } execvp(argv[0], (char *const *)argv); _exit(127); }
	if (p > 0) waitpid(p, NULL, 0);
}
static void view_files(int id) {
	char p[PATH_MAX];
	if (id == C_RECYCLE) snprintf(p, sizeof p, "%s/.local/share/Trash/files", C.home);
	else if (id == C_DOWNLOAD && all_users) snprintf(p, sizeof p, "%s/var/cache", sysroot());
	else snprintf(p, sizeof p, "%s/.cache", C.home);
	const char *av[] = { "wayhorn-explorer", p, NULL }; spawn(av);
}
static void find_drives(void) {
	dev_t devs[16]; int nd = 0;
	for (int i = 0; i < N_CAT; i++) if (!cats[i].system_only || all_users) cat_on_dev(i, &C, devs, &nd, 16);
	n_drives = 0;
	for (int k = 0; k < nd; k++) { char mp[PATH_MAX]; if (!mount_of(devs[k], mp, sizeof mp)) continue; drives[n_drives] = devs[k]; snprintf(drive_name[n_drives], PATH_MAX, "(%s)", mp); n_drives++; }
	/* the system's drive first, as Vista lists C: */
	struct stat rs; if (stat("/", &rs) == 0) for (int k = 1; k < n_drives; k++) if (drives[k] == rs.st_dev) {
		dev_t t = drives[0]; drives[0] = drives[k]; drives[k] = t; char tn[PATH_MAX]; snprintf(tn, sizeof tn, "%s", drive_name[0]); snprintf(drive_name[0], PATH_MAX, "%s", drive_name[k]); snprintf(drive_name[k], PATH_MAX, "%s", tn); }
}
static void choose_drive(int k) {
	C.dev = drives[k]; snprintf(drive_mp, sizeof drive_mp, "%.*s", (int)strlen(drive_name[k]) - 2, drive_name[k] + 1);
	n_vis = 0;
	for (int i = 0; i < N_CAT; i++) {
		cats[i].shown = false; cats[i].checked = cats[i].def_on; cats[i].size = 0;
		if (cats[i].system_only && !all_users) continue;
		dev_t d[16]; int nd = 0; if (!cat_on_dev(i, &C, d, &nd, 16)) continue;
		bool here = false; for (int k2 = 0; k2 < nd; k2++) if (d[k2] == C.dev) here = true;
		if (!here) continue;
		cats[i].shown = true; vis[n_vis++] = i;
	}
	sel_cat = n_vis ? vis[0] : -1;
	if (all_users) { char cmd[PATH_MAX + 64], r[64]; snprintf(cmd, sizeof cmd, "ctx %u %llu %s", (unsigned)C.uid, (unsigned long long)C.dev, C.home); helper_cmd(cmd, r, sizeof r); }
	go(ST_CALC); start_worker(scan_thread);
}
static void after_options(bool all) {
	all_users = all; C.all = all;                           /* the system's folders too, for the drive and the list */
	if (all && !helper_start()) { stage = ST_QUIT; return; }
	if (all) { char r[64]; if (!helper_cmd("ctx 0 0 /", r, sizeof r)) { stage = ST_QUIT; return; } }   /* pkexec said no: nothing to do */
	find_drives();
	if (!n_drives) { stage = ST_QUIT; return; }
	if (want_drive_arg) { for (int k = 0; k < n_drives; k++) { char n[PATH_MAX + 4]; snprintf(n, sizeof n, "(%s)", drive_mp); if (!strcmp(n, drive_name[k])) { choose_drive(k); return; } } }
	if (n_drives == 1) { choose_drive(0); return; }
	drive_sel = 0; go(ST_DRIVES);
}
static void confirm_show(void) { confirm_open = true; win_open(&D, "Disk Cleanup", 354, 126, &M); }
static void confirm_close(void) { confirm_open = false; win_close(&D); }
static void activate(int h) {
	switch (h) {
	case H_MINE: after_options(false); break;
	case H_ALL: after_options(true); break;
	case H_CANCEL: if (stage == ST_CALC || stage == ST_CLEAN) worker_cancel = true; stage = ST_QUIT; break;
	case H_EXIT: stage = ST_QUIT; break;
	case H_COMBO: combo_open = !combo_open; break;
	case H_OK: if (stage == ST_DRIVES) choose_drive(drive_sel); else if (stage == ST_MAIN) { if (total_size(true) > 0 || n_vis) confirm_show(); } break;
	case H_TAB0: tab = 0; break;
	case H_TAB1: tab = 1; break;
	case H_VIEW: if (sel_cat >= 0) view_files(sel_cat); break;
	case H_LINK: { const char *av[] = { "wayhorn-help", "Disk Cleanup", NULL }; spawn(av); break; }
	case H_PROGRAMS: { const char *av[] = { "wayhorn-explorer", "--programs", NULL }; spawn(av); break; }
	case H_DELETE: confirm_close(); go(ST_CLEAN); start_worker(clean_thread); break;
	case H_DCANCEL: confirm_close(); break;
	default:
		if (h >= H_CHECK && h < H_CHECK + N_CAT) { cats[h - H_CHECK].checked = !cats[h - H_CHECK].checked; sel_cat = h - H_CHECK; }
		else if (h >= H_ROW && h < H_ROW + 16) { if (stage == ST_DRIVES) { drive_sel = h - H_ROW; combo_open = false; } else sel_cat = h - H_ROW; }
	}
}
static void go(int st) {
	stage = st; win_close(&M);
	switch (st) {
	case ST_OPTIONS: win_open(&M, "Disk Cleanup Options", 450, 179, NULL); break;
	case ST_DRIVES: win_open(&M, "Disk Cleanup : Drive Selection", 306, 133, NULL); break;
	case ST_CALC: case ST_CLEAN: win_open(&M, "Disk Cleanup", 335, 114, NULL); break;
	case ST_MAIN: { char t[PATH_MAX + 32], dl[PATH_MAX + 4]; drive_label(dl, sizeof dl); snprintf(t, sizeof t, "Disk Cleanup for %s", dl); win_open(&M, t, 373, 431, NULL); break; }
	default: break;
	}
}

/* ---------- input ---------- */
static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) { if (xkb_st) xkb_state_unref(xkb_st); if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0); xkb_st = xkb_state_new(xkb_map); munmap(map, size); } }
	close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)keys; kb_surf = sf; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp); }
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; (void)r; (void)del; }
static int vis_index(int cat) { for (int k = 0; k < n_vis; k++) if (vis[k] == cat) return k; return -1; }
static void list_show(int k) { if (k < list_top) list_top = k; if (k >= list_top + ROWS) list_top = k - ROWS + 1; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	bool alt = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;
	bool ctrl = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
	if (confirm_open) {
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) activate(H_DELETE); else if (sym == XKB_KEY_Escape) activate(H_DCANCEL);
		redraw(); return;
	}
	switch (stage) {
	case ST_OPTIONS:
		if (sym == XKB_KEY_Escape || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || (alt && (sym == XKB_KEY_c || sym == XKB_KEY_C))) activate(H_CANCEL);   /* Cancel is the default button, as in Vista */
		else if (sym == XKB_KEY_Up || sym == XKB_KEY_Down || sym == XKB_KEY_Tab) focus_link = !focus_link;
		else if (sym == XKB_KEY_space) activate(focus_link ? H_ALL : H_MINE);
		else if (sym == XKB_KEY_m || sym == XKB_KEY_M) activate(H_MINE);
		else if (sym == XKB_KEY_f || sym == XKB_KEY_F) activate(H_ALL);
		break;
	case ST_DRIVES:
		if (sym == XKB_KEY_Escape) { if (combo_open) combo_open = false; else activate(H_EXIT); }
		else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { if (combo_open) combo_open = false; else activate(H_OK); }
		else if (sym == XKB_KEY_Up && drive_sel > 0) drive_sel--;
		else if (sym == XKB_KEY_Down && drive_sel < n_drives - 1) drive_sel++;
		else if (alt && (sym == XKB_KEY_x || sym == XKB_KEY_X)) activate(H_EXIT);
		break;
	case ST_CALC: case ST_CLEAN: if (sym == XKB_KEY_Escape) activate(H_CANCEL); break;
	case ST_MAIN: {
		int vi = vis_index(sel_cat);
		if (sym == XKB_KEY_Escape) activate(H_CANCEL);
		else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) activate(H_OK);
		else if (ctrl && (sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab)) { if (all_users) tab = !tab; }
		else if (tab == 0 && sym == XKB_KEY_Up && vi > 0) { sel_cat = vis[vi - 1]; list_show(vi - 1); }
		else if (tab == 0 && sym == XKB_KEY_Down && vi < n_vis - 1) { sel_cat = vis[vi + 1]; list_show(vi + 1); }
		else if (tab == 0 && sym == XKB_KEY_space && sel_cat >= 0) cats[sel_cat].checked = !cats[sel_cat].checked;
		else if (tab == 0 && alt && (sym == XKB_KEY_v || sym == XKB_KEY_V) && sel_cat >= 0 && cats[sel_cat].has_view) activate(H_VIEW);
		break; }
	default: break;
	}
	redraw();
}
static const struct wl_keyboard_listener kb_listener = { .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat };
static void update_hover(void) {
	int h = ptr_surf == D.s && confirm_open ? hit_confirm() : ptr_surf == M.s ? hit_main() : -1;
	if (h != hover) { hover = h; redraw(); }
}
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; ptr_surf = sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); update_hover(); }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; ptr_surf = NULL; px = py = -1; hover = -1; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); update_hover(); }
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button != BTN_LEFT) return;
	mouse_down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (confirm_open && ptr_surf != D.s) return;                        /* modal: the box below waits */
	if (mouse_down) {
		press = hover;
		if (press >= H_CHECK || (press >= H_ROW && press < H_ROW + 16) || press == H_COMBO || press == H_TAB0 || press == H_TAB1) { activate(press); press = -1; }
		else if (press == H_SCROLL && n_vis > ROWS) { list_top = py < LY + LH / 2 ? 0 : n_vis - ROWS; }
	} else { if (press >= 0 && press == hover) activate(press); press = -1; }
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (a != WL_POINTER_AXIS_VERTICAL_SCROLL || stage != ST_MAIN || tab != 0) return;
	list_top += wl_fixed_to_double(v) > 0 ? 1 : -1;
	if (list_top > n_vis - ROWS) list_top = n_vis - ROWS; if (list_top < 0) list_top = 0;
	redraw();
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
	.axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete };
static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) { G.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(G.pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) { G.keyboard = wl_seat_get_keyboard(seat); wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };
static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) { G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(G.seat, &seat_listener, NULL); }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static cairo_surface_t *png(const char *rel) {
	char p[1200]; snprintf(p, sizeof p, "%s/%s", ui_assets_dir(), rel);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
	return s;
}
static cairo_surface_t *scaled(cairo_surface_t *s, int size) {
	if (!s) return NULL; cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size); cairo_t *c = cairo_create(o);
	cairo_scale(c, (double)size / cairo_image_surface_get_width(s), (double)size / cairo_image_surface_get_height(s));
	cairo_set_source_surface(c, s, 0, 0); cairo_pattern_set_filter(cairo_get_source(c), CAIRO_FILTER_BEST); cairo_paint(c); cairo_destroy(c); return o;
}
int main(int argc, char **argv) {
	if (argc > 1 && !strcmp(argv[1], "--helper")) return helper_main();
	signal(SIGPIPE, SIG_IGN);
	for (int i = 1; i + 1 < argc; i++) if (!strcmp(argv[i], "/d") || !strcmp(argv[i], "-d")) { snprintf(drive_mp, sizeof drive_mp, "%s", argv[i + 1]); want_drive_arg = true; }
	C.uid = getuid(); const char *h = getenv("HOME"); snprintf(C.home, sizeof C.home, "%s", h ? h : "/");
	C.cancel = &worker_cancel;
	ui_init(); ui_dark_text(true);
	for (int i = 0; i < N_CAT; i++) { char n[80]; snprintf(n, sizeof n, "cleanmgr/cat_%s.png", cats[i].icon); ic_cat[i] = png(n); }
	ic_app32 = png("cleanmgr/app_32.png"); ic_programs32 = png("cleanmgr/programs_32.png");
	ic_drive32 = scaled(png("explorer/drivesys_48.png"), 32); ic_shield16 = scaled(png("uac/shield.png"), 16);
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display); wl_registry_add_listener(reg, &reg_listener, NULL); wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);
	go(ST_OPTIONS);
	int last_stage = -1; double last_frac = -1; int last_cur = -2;
	while (stage != ST_QUIT) {
		wl_display_flush(G.display);
		struct pollfd pf = { wl_display_get_fd(G.display), POLLIN, 0 };
		if (!wl_loop_prepare(G.display)) break;
		if (poll(&pf, 1, 60) > 0) wl_display_read_events(G.display); else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		tb_progress("wayhorn-cleanmgr", "", stage == ST_CALC || stage == ST_CLEAN ? worker_frac : -1);
		/* the worker's progress, and the end of a scan / cleanup */
		if ((stage == ST_CALC || stage == ST_CLEAN) && (worker_frac != last_frac || worker_cur != last_cur)) { last_frac = worker_frac; last_cur = worker_cur; redraw(); }
		if (stage == ST_CALC && worker_done) { worker_done = 0; if (worker_cancel) stage = ST_QUIT; else go(ST_MAIN); }
		else if (stage == ST_CLEAN && worker_done) { worker_done = 0; stage = ST_QUIT; }
		if (stage != last_stage) { last_stage = stage; }
	}
	worker_cancel = true;
	if (hp_in) { fprintf(hp_in, "quit\n"); fflush(hp_in); fclose(hp_in); hp_in = NULL; if (hp_pid > 0) waitpid(hp_pid, NULL, 0); }
	return 0;
}
