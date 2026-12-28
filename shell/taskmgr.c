/* wayhorn-taskmgr: a Task Manager in the style of Vista's, as an ordinary window (xdg-toplevel) so the compositor
 * gives it the Aero frame and a taskbar button.
 *
 *   Applications  the open windows (wlr-foreign-toplevel): End Task, Switch To, New Task...
 *   Processes     every process from /proc: name, user, CPU %, memory (resident set); click a header to sort,
 *                 End Process (asks for a second click: it really kills)
 *   Performance   CPU and memory gauges with a 60 second history, plus totals
 * Refreshes once a second. Keys: Delete ends the selected task/process, Up/Down move, Esc closes. */
#define _GNU_SOURCE
#include <cairo.h>
#include <dirent.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define MAX_WINS 128
#define MAX_PROCS 4096
#define HIST 60
#define ROW_H 17
#define HEAD_H 23

enum { TAB_APPS, TAB_PROCS, TAB_SERV, TAB_PERF, TAB_NET, TAB_USERS, N_TABS };   /* Vista's six tabs; Services, Networking and Users are empty here */
static const char *tab_names[N_TABS] = { "Applications", "Processes", "Services", "Performance", "Networking", "Users" };
#define MB_H 22          /* the menu bar */
static const char *menu_names[] = { "File", "Options", "View", "Windows", "Help" };
static int open_menu = -1;            /* the menu bar entry whose menu is open */
static bool opt_aot = true, opt_mou = true, opt_hwm;     /* Options: Always On Top, Minimize On Use, Hide When Minimized (the last two kept, not acted on) */
/* Always On Top: the compositor keeps the window over the others; the choice is remembered */
static void aot_file(bool save) {
	char p[600]; snprintf(p, sizeof p, "%s/.config/wayhorn/taskmgr", getenv("HOME") ? getenv("HOME") : "/tmp");
	if (save) { char *sl = strrchr(p, '/'); *sl = 0; g_mkdir_with_parents(p, 0755); *sl = '/'; }
	FILE *f = fopen(p, save ? "w" : "r"); int v; if (!f) return;
	if (save) fprintf(f, "ontop=%d\n", opt_aot); else if (fscanf(f, "ontop=%d", &v) == 1) opt_aot = v != 0;
	fclose(f);
}
static void aot_send(void) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *dp = getenv("WAYLAND_DISPLAY"); if (!rt || !dp) return;
	struct sockaddr_un a = { .sun_family = AF_UNIX }; snprintf(a.sun_path, sizeof a.sun_path, "%s/wayhorn-compositor.%s.sock", rt, dp);
	char m[64]; int n = snprintf(m, sizeof m, "ontop %d wayhorn-taskmgr", opt_aot), fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd >= 0) { if (sendto(fd, m, (size_t)n, 0, (struct sockaddr *)&a, sizeof a) < 0) { /* another compositor */ } close(fd); }
}
static int speed = 1;                 /* Update Speed: 0 high, 1 normal, 2 low, 3 paused */
static bool cpu_per = true, show_kernel;
static bool menu_visible(int i);

struct win {
	struct zwlr_foreign_toplevel_handle_v1 *h;
	char title[256], app_id[128];
	bool active, minimized, done, used;
};
struct proc {
	int pid;
	char name[64], user[32];
	unsigned long long ticks;
	double cpu;
	long rss_kb;
	uid_t uid;
	char desc[72];      /* the command line, standing in for Vista's Description column */
};

static struct {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct xdg_wm_base *wm;
	struct zwlr_foreign_toplevel_manager_v1 *mgr;
	struct wl_surface *surface;
	struct xdg_surface *xsurf;
	struct xdg_toplevel *top;
	int w, h;
	bool configured, running;
} G = { .w = 400, .h = 424 };      /* Vista's client size, measured on the VM */

static struct win wins[MAX_WINS];
static struct zwlr_foreign_toplevel_handle_v1 *hung_h; static uint64_t hung_t;   /* End Task waiting for the window to go */
static struct proc procs[MAX_PROCS], old_procs[MAX_PROCS];
static int n_procs, n_old;
static int tab = TAB_APPS;
static int scroll[N_TABS];
static int sel_win = -1, sel_pid = -1;
static int sort_col = 0;            /* process column; 0 name, 1 user, 2 cpu, 3 memory, 4 description */
static bool show_all;               /* "Show processes from all users" was pressed */
static int vis[MAX_PROCS], n_vis;   /* the rows the Processes tab lists */
static bool proc_cols_hidden;
static bool sort_desc;
static bool kill_armed;             /* End Process was clicked once */

static double cpu_hist[HIST], mem_hist[HIST];
static double cpu_now, mem_now, kern_now;
static unsigned long long prev_busy, prev_total;
static long mem_total_kb, mem_free_kb, mem_avail_kb, mem_cached_kb, mem_slab_kb, mem_sreclaim_kb, mem_sunreclaim_kb, swap_total_kb, swap_free_kb;
#define MAXCPU 64
static double core_hist[MAXCPU][HIST], core_k[MAXCPU][HIST], kern_hist[HIST];
static unsigned long long core_prev_k[MAXCPU], prev_k;
static unsigned long long core_prev_busy[MAXCPU], core_prev_total[MAXCPU];
static int n_core_found;
static long handles;
static int ncpu = 1;
static long n_threads;
static double px, py;
static uint32_t last_click_time;
static int last_click_row = -2;

/* ---------- data ---------- */

static uint64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static const char *user_name(uid_t uid) {
	static struct { uid_t uid; char name[32]; } cache[32];
	static int n;
	for (int i = 0; i < n; i++) if (cache[i].uid == uid) return cache[i].name;
	struct passwd *pw = getpwuid(uid);
	if (n < 32) {
		cache[n].uid = uid;
		snprintf(cache[n].name, sizeof cache[n].name, "%s", pw ? pw->pw_name : "?");
		return cache[n++].name;
	}
	return pw ? pw->pw_name : "?";
}

static void read_net(void);
static void read_stats(void) {
	FILE *f = fopen("/proc/stat", "r");
	if (f) {
		unsigned long long u, n, s, id, io, irq, sirq, st;
		if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &u, &n, &s, &id, &io, &irq, &sirq, &st) == 8) {
			unsigned long long idle = id + io, busy = u + n + s + irq + sirq + st, total = busy + idle;
			{ unsigned long long k = s + irq + sirq; if (prev_total && total > prev_total) kern_now = 100.0 * (k - prev_k) / (total - prev_total); prev_k = k; }
			if (prev_total && total > prev_total) cpu_now = 100.0 * (busy - prev_busy) / (total - prev_total);
			prev_busy = busy; prev_total = total;
		}
		fclose(f);
	}
	f = fopen("/proc/meminfo", "r");
	if (f) {
		char line[128];
		while (fgets(line, sizeof line, f)) {
			long v;
			if (sscanf(line, "MemTotal: %ld", &v) == 1) mem_total_kb = v;
			else if (sscanf(line, "MemFree: %ld", &v) == 1) mem_free_kb = v;
			else if (sscanf(line, "MemAvailable: %ld", &v) == 1) mem_avail_kb = v;
			else if (sscanf(line, "Cached: %ld", &v) == 1) mem_cached_kb = v;
			else if (sscanf(line, "Slab: %ld", &v) == 1) mem_slab_kb = v;
			else if (sscanf(line, "SReclaimable: %ld", &v) == 1) mem_sreclaim_kb = v;
			else if (sscanf(line, "SUnreclaim: %ld", &v) == 1) mem_sunreclaim_kb = v;
			else if (sscanf(line, "SwapTotal: %ld", &v) == 1) swap_total_kb = v;
			else if (sscanf(line, "SwapFree: %ld", &v) == 1) swap_free_kb = v;
		}
		fclose(f);
	}
	if ((f = fopen("/proc/stat", "r"))) { /* one history per core */
		char line[256];
		int nf = 0;
		while (fgets(line, sizeof line, f)) {
			int c;
			unsigned long long u, n, sy, id, io, irq, sirq, st;
			if (strncmp(line, "cpu", 3) || line[3] < '0' || line[3] > '9') continue;
			if (sscanf(line, "cpu%d %llu %llu %llu %llu %llu %llu %llu %llu", &c, &u, &n, &sy, &id, &io, &irq, &sirq, &st) < 9 || c >= MAXCPU) continue;
			unsigned long long busy = u + n + sy + irq + sirq + st, total = busy + id + io;
			double pct = core_prev_total[c] && total > core_prev_total[c] ? 100.0 * (busy - core_prev_busy[c]) / (total - core_prev_total[c]) : 0;
			unsigned long long kk = sy + irq + sirq;
			double kp = core_prev_total[c] && total > core_prev_total[c] ? 100.0 * (kk - core_prev_k[c]) / (total - core_prev_total[c]) : 0;
			core_prev_k[c] = kk;
			memmove(core_k[c], core_k[c] + 1, sizeof(double) * (HIST - 1)); core_k[c][HIST - 1] = kp;
			core_prev_busy[c] = busy; core_prev_total[c] = total;
			memmove(core_hist[c], core_hist[c] + 1, sizeof(double) * (HIST - 1)); core_hist[c][HIST - 1] = pct;
			nf++;
		}
		n_core_found = nf;
		fclose(f);
	}
	read_net();
	if ((f = fopen("/proc/sys/fs/file-nr", "r"))) { if (fscanf(f, "%ld", &handles) != 1) handles = 0; fclose(f); }
	mem_now = mem_total_kb ? 100.0 * (mem_total_kb - mem_avail_kb) / mem_total_kb : 0;
	memmove(cpu_hist, cpu_hist + 1, sizeof(double) * (HIST - 1)); cpu_hist[HIST - 1] = cpu_now;
	memmove(kern_hist, kern_hist + 1, sizeof(double) * (HIST - 1)); kern_hist[HIST - 1] = kern_now;
	memmove(mem_hist, mem_hist + 1, sizeof(double) * (HIST - 1)); mem_hist[HIST - 1] = mem_now;
}

static int cmp_proc(const void *pa, const void *pb) {
	const struct proc *a = pa, *b = pb;
	int r = 0;
	switch (sort_col) {
	case 1: r = strcasecmp(a->user, b->user); break;
	case 2: r = a->cpu < b->cpu ? -1 : a->cpu > b->cpu; break;
	case 3: r = a->rss_kb < b->rss_kb ? -1 : a->rss_kb > b->rss_kb; break;
	case 4: r = strcasecmp(a->desc, b->desc); break;
	}
	if (!r) r = strcasecmp(a->name, b->name);
	if (!r) r = a->pid - b->pid;
	return sort_desc ? -r : r;
}

static void rebuild_vis(void) {   /* only your own processes, until "Show processes from all users" */
	n_vis = 0;
	for (int i = 0; i < n_procs; i++) if (show_all || procs[i].uid == getuid()) vis[n_vis++] = i;
}

static void scan_procs(void) {
	memcpy(old_procs, procs, sizeof(struct proc) * n_procs);
	n_old = n_procs;
	n_procs = 0;
	n_threads = 0;
	long page_kb = sysconf(_SC_PAGESIZE) / 1024;
	DIR *d = opendir("/proc");
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d)) && n_procs < MAX_PROCS) {
		if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
		int pid = atoi(e->d_name);
		char path[64], buf[1024];
		snprintf(path, sizeof path, "/proc/%d/stat", pid);
		FILE *f = fopen(path, "r");
		if (!f) continue;
		size_t n = fread(buf, 1, sizeof buf - 1, f);
		fclose(f);
		buf[n] = 0;
		char *lp = strchr(buf, '('), *rp = strrchr(buf, ')');
		if (!lp || !rp) continue;
		struct proc *p = &procs[n_procs];
		memset(p, 0, sizeof *p);
		p->pid = pid;
		snprintf(p->name, sizeof p->name, "%.*s", (int)fmin(rp - lp - 1, sizeof p->name - 1), lp + 1);
		unsigned long long ut = 0, st = 0;
		long threads = 1;
		/* after ") ": state ppid pgrp session tty tpgid flags minflt cminflt majflt cmajflt utime stime cutime cstime prio nice threads */
		if (sscanf(rp + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d %ld",
				&ut, &st, &threads) < 3) continue;
		p->ticks = ut + st;
		n_threads += threads;
		if (strlen(p->name) >= 15) { /* the kernel cuts the name at 15 characters: the command line has the whole thing */
			snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
			if ((f = fopen(path, "r"))) {
				char cl[256];
				size_t m = fread(cl, 1, sizeof cl - 1, f);
				fclose(f);
				cl[m] = 0;
				char *base = strrchr(cl, '/');
				base = base ? base + 1 : cl;
				if (!strncmp(base, p->name, 15)) snprintf(p->name, sizeof p->name, "%.63s", base);
			}
		}
		snprintf(path, sizeof path, "/proc/%d/statm", pid);
		if ((f = fopen(path, "r"))) {
			long size, rss;
			if (fscanf(f, "%ld %ld", &size, &rss) == 2) p->rss_kb = rss * page_kb;
			fclose(f);
		}
		snprintf(path, sizeof path, "/proc/%d/status", pid);
		uid_t uid = 0;
		if ((f = fopen(path, "r"))) {
			char line[128];
			while (fgets(line, sizeof line, f))
				if (!strncmp(line, "Uid:", 4)) { unsigned u; if (sscanf(line + 4, "%u", &u) == 1) uid = u; break; }
			fclose(f);
		}
		snprintf(p->user, sizeof p->user, "%s", user_name(uid));
		p->uid = uid;
		snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
		if ((f = fopen(path, "r"))) {
			char cl[160];
			size_t m = fread(cl, 1, sizeof cl - 1, f);
			fclose(f);
			for (size_t k = 0; k < m; k++) if (!cl[k]) cl[k] = ' ';
			cl[m] = 0;
			snprintf(p->desc, sizeof p->desc, "%s", cl);
		}
		for (int i = 0; i < n_old; i++)
			if (old_procs[i].pid == pid && p->ticks >= old_procs[i].ticks) {
				p->cpu = 100.0 * (p->ticks - old_procs[i].ticks) / sysconf(_SC_CLK_TCK) / ncpu;
				break;
			}
		n_procs++;
	}
	closedir(d);
	qsort(procs, n_procs, sizeof *procs, cmp_proc);
	rebuild_vis();
}

/* the Task Manager does not list itself, like Vista's */
static bool listed(const struct win *w) { return w->used && w->done && strcmp(w->title, "Wayhorn Task Manager") != 0; }
static int n_wins(void) {
	int n = 0;
	for (int i = 0; i < MAX_WINS; i++) if (listed(&wins[i])) n++;
	return n;
}
static struct win *nth_win(int k) {
	for (int i = 0; i < MAX_WINS; i++)
		if (listed(&wins[i]) && k-- == 0) return &wins[i];
	return NULL;
}

/* ---------- drawing ---------- */

static bool btn_is_down;
/* the menu bar, status bar and menus are Segoe UI 9 pt on a real Vista; the tabs and everything inside the panel 8 pt (measured) */
static bool use_small = true;
#define TM_FONT (use_small && strstr(ui_font, "Segoe") ? "Segoe UI 8" : ui_font)
/* the dark mode (Personalization): the light, pale colours (white, the greys, the pale blues of the bars) become dark ones of
 * the same tint; the bright ones (the graphs' green and blue) and the black of the graphs stay */
static void dkmap(double *r, double *g, double *b) {
	if (!ui_dark()) return;
	double l = 0.2126 * *r + 0.7152 * *g + 0.0722 * *b, mx = fmax(*r, fmax(*g, *b)), mn = fmin(*r, fmin(*g, *b));
	if (l > 0.6 && mx - mn < 0.25) ui_dark_bg_rgb(r, g, b);
}
static void col(cairo_t *cr, uint32_t rgb, double a) {
	double r = ((rgb >> 16) & 255) / 255.0, g = ((rgb >> 8) & 255) / 255.0, b = (rgb & 255) / 255.0;
	dkmap(&r, &g, &b);
	cairo_set_source_rgba(cr, r, g, b, a);
}
static void tm_stop(cairo_pattern_t *p, double o, double r, double g, double b) { dkmap(&r, &g, &b); cairo_pattern_add_color_stop_rgb(p, o, r, g, b); }
#define cairo_pattern_add_color_stop_rgb tm_stop
static void box(cairo_t *cr, double x, double y, double w, double h, uint32_t fill, uint32_t line) {
	if (fill != 0xffffffffu) { col(cr, fill, 1); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); }
	if (line != 0xffffffffu) { col(cr, line, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_stroke(cr); }
}
static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}
static void text(cairo_t *cr, const char *s, double x, double y, double w, int align, uint32_t rgb, bool bold) {
	ui_text(cr, bold ? ui_font_bold : TM_FONT, s, x, y, w, align,
		((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, 1, false);
}
static bool in(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

/* layout */
static bool menu_visible(int i) { return i != 3 || tab == TAB_APPS; }
static struct rect title_rect(int i) {      /* where menu bar entry i is, for hit testing and for anchoring its menu */
	double x = 10;
	for (int k = 0; k < i; k++) if (menu_visible(k)) x += ui_text_width(ui_font, menu_names[k]) + 13;
	return (struct rect){ x - 6.5, 1.5, ui_text_width(ui_font, menu_names[i]) + 13, MB_H - 3 };
}
static double tab_w(int i) {
	/* all six tabs have to fit the window; this font is wider than Vista's, so the padding gives way (16px, down to 6) */
	double sum = 0;
	for (int k = 0; k < N_TABS; k++) sum += ui_text_width(TM_FONT, tab_names[k]);
	double pad = (G.w - 16 - sum) / N_TABS;
	if (pad > 16) pad = 16;
	if (pad < 6) pad = 6;
	return ui_text_width(TM_FONT, tab_names[i]) + pad;
}
static struct rect tab_rect(int i) {
	double x = 8;
	for (int k = 0; k < i; k++) x += tab_w(k);
	return (struct rect){ x, MB_H + 3, tab_w(i), 20 };
}
static struct rect panel_rect(void) { return (struct rect){ 8, MB_H + 23, G.w - 16, G.h - (MB_H + 23) - 31 }; }
static struct rect list_rect(void) {
	struct rect p = panel_rect();
	return (struct rect){ p.x + 18, p.y + 19, p.w - 33, p.h - 62 };
}
static int n_buttons(void) { return tab == TAB_APPS ? 3 : tab == TAB_PROCS ? (show_all ? 1 : 2) : tab == TAB_PERF || tab == TAB_SERV ? 1 : 0; }
static struct rect button_rect(int i) {
	struct rect p = panel_rect(), l = list_rect();
	double y = p.y + p.h - 35, right = l.x + l.w;
	if (tab == TAB_PROCS) { /* End Process on the right, the wide "Show processes from all users" at the left */
		if (i == 0) return (struct rect){ right - 97, y, 97, 21 };
		return (struct rect){ l.x + 1, y, 178, 21 };
	}
	if (tab == TAB_SERV) return (struct rect){ right - 97, y, 97, 21 };      /* Services... */
	if (tab == TAB_PERF) return (struct rect){ p.x + 190.5, p.y + 309, 168, 21 };   /* Resource Monitor... */
	double w = 77, gap = 7, n = n_buttons();
	return (struct rect){ right - (n - i) * w - (n - i - 1) * gap, y, w, 21 };
}
static const char *button_label(int i) {
	if (tab == TAB_APPS) return i == 0 ? "End Task" : i == 1 ? "Switch To" : "New Task...";
	if (tab == TAB_PERF) return "Resource Monitor...";
	if (tab == TAB_SERV) return "Services...";
	if (i == 1) return "Show processes from all users";
	return kill_armed ? "Click again" : "End Process";
}
static bool button_enabled(int i) {
	if (tab == TAB_APPS || tab == TAB_PERF || tab == TAB_SERV) return true;     /* Vista leaves these enabled with nothing selected */
	return i == 1 || sel_pid > 0;
}
static int rows_visible(void) { struct rect l = list_rect(); return (int)((l.h - HEAD_H) / ROW_H); }
struct svc { char name[40], desc[72], status[10], group[24]; int pid; };
#define MAX_SVC 256
static struct svc svcs[MAX_SVC];
static int n_svc;
static bool svc_loaded;
static int row_count(void) { return tab == TAB_APPS ? n_wins() : tab == TAB_SERV ? n_svc : n_vis; }
static void clamp_scroll(void) {
	int max = row_count() - rows_visible();
	if (max < 0) max = 0;
	if (scroll[tab] > max) scroll[tab] = max;
	if (scroll[tab] < 0) scroll[tab] = 0;
}

static void draw_button(cairo_t *cr, struct rect r, const char *label, bool enabled, bool hot, bool def) {
	ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(enabled, hot && enabled, hot && enabled && btn_is_down, def));
	if ((tab == TAB_PROCS && !strncmp(label, "Show", 4)) || tab == TAB_PERF || tab == TAB_SERV) { /* the UAC shield, then the label */
		static cairo_surface_t *sh; static bool tried;
		if (!tried) { tried = true; char sp[700]; snprintf(sp, sizeof sp, "%s/uac/shield.png", ui_assets_dir()); sh = cairo_image_surface_create_from_png(sp); if (cairo_surface_status(sh) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(sh); sh = NULL; } }
		int tw = ui_text_width(TM_FONT, label);
		double bx = r.x + (r.w - tw - 18) / 2;
		if (sh) { double sc = 14.0 / cairo_image_surface_get_height(sh); cairo_save(cr); cairo_translate(cr, bx, r.y + 2.5); cairo_scale(cr, sc, sc); cairo_set_source_surface(cr, sh, 0, 0); cairo_paint(cr); cairo_restore(cr); }
		text(cr, label, bx + 18, r.y + 3, tw + 6, 0, enabled ? 0x000000 : 0x838383, false);
		return;
	}
	text(cr, label, r.x, r.y + 3, r.w, 1, enabled ? 0x000000 : 0x838383, false);
}

static void fmt_k(char *out, size_t n, long kb) {
	char t[32];
	snprintf(t, sizeof t, "%ld", kb);
	int len = strlen(t), o = 0;
	char r[48];
	for (int i = 0; i < len; i++) {
		if (i && (len - i) % 3 == 0) r[o++] = ',';
		r[o++] = t[i];
	}
	r[o] = 0;
	snprintf(out, n, "%s K", r);
}

static void draw_list(cairo_t *cr) {
	struct rect l = list_rect();
	if (ui_classic()) ui_classic_field(cr, l.x - 1, l.y - 1, l.w + 2, l.h + 2, true); else box(cr, l.x, l.y, l.w, l.h, 0xffffff, 0x828790);
	int cols = tab == TAB_APPS ? 2 : 5;
	double cw[5];
	if (tab == TAB_APPS) { cw[1] = 61; cw[0] = l.w - cw[1] - 17; }
	else if (tab == TAB_SERV) { cw[0] = 78; cw[1] = 40; cw[2] = 80; cw[3] = 52; cw[4] = l.w - 78 - 40 - 80 - 52 - 17; }
	else { cw[0] = 90; cw[1] = 64; cw[2] = 33; cw[3] = 70; cw[4] = l.w - 90 - 64 - 33 - 70 - 17; }
	const char *heads_a[] = { "Task", "Status" };
	const char *heads_s[] = { "Name", "PID", "Description", "Status", "Group" };
	const char *heads_p[] = { "Image Name", "User Name", "CPU", "Memory (Private Working Set)", "Description" };
	/* header: Vista's pale blue gradient, a darker blue line under the sorted column, dividers down the whole list */
	double x = l.x;
	for (int c = 0; c < cols; c++) {
		bool sorted = tab == TAB_APPS ? c == 0 : tab == TAB_SERV ? c == 4 : c == sort_col;
		cairo_pattern_t *g = cairo_pattern_create_linear(0, l.y, 0, l.y + HEAD_H);
		cairo_pattern_add_color_stop_rgb(g, 0, 242 / 255.0, 249 / 255.0, 252 / 255.0);
		cairo_pattern_add_color_stop_rgb(g, 0.45, 233 / 255.0, 245 / 255.0, 251 / 255.0);
		cairo_pattern_add_color_stop_rgb(g, 1, 217 / 255.0, 238 / 255.0, 247 / 255.0);
		cairo_set_source(cr, g);
		cairo_rectangle(cr, x, l.y, cw[c], HEAD_H);
		cairo_fill(cr);
		cairo_pattern_destroy(g);
		if (ui_classic()) ui_button_frame(cr, x, l.y, cw[c], HEAD_H, 0);         /* classic: raised header buttons */
		else {
		col(cr, sorted ? 0x96d9f9 : 0xd5d5d5, 1);
		cairo_rectangle(cr, x, l.y + HEAD_H - 1, cw[c], 1);
		cairo_fill(cr);
		col(cr, 0xededed, 1);
		cairo_rectangle(cr, x + cw[c] - 1, l.y + HEAD_H, 1, l.h - HEAD_H - 1);     /* the column divider continues down the list */
		cairo_fill(cr);
		col(cr, 0xe5e5e5, 1);
		cairo_rectangle(cr, x + cw[c] - 1, l.y + 2, 1, HEAD_H - 4);
		cairo_fill(cr);
		}
		const char *label = tab == TAB_APPS ? heads_a[c] : tab == TAB_SERV ? heads_s[c] : heads_p[c];
		text(cr, label, x + 6, l.y + 3, tab == TAB_PROCS && c == 2 ? cw[c] - 8 : cw[c] - 3, tab == TAB_PROCS && c == 2 ? 1 : 0, 0x000000, false);
		if (sorted) { /* the sort arrow sits at the top centre of the sorted header */
			bool desc = tab == TAB_PROCS && sort_desc;
			double ax = x + (tab == TAB_APPS ? cw[c] / 2 : cw[c] / 2), ay = l.y + 2;
			col(cr, 0x5d8bab, 1);
			cairo_new_path(cr);
			if (desc) { cairo_move_to(cr, ax - 3.5, ay); cairo_line_to(cr, ax + 3.5, ay); cairo_line_to(cr, ax, ay + 3.5); }
			else { cairo_move_to(cr, ax - 3.5, ay + 3.5); cairo_line_to(cr, ax + 3.5, ay + 3.5); cairo_line_to(cr, ax, ay); }
			cairo_close_path(cr);
			cairo_fill(cr);
		}
		x += cw[c];
	}
	{ /* the empty header piece at the right end, the scrollbar's place */
		cairo_pattern_t *g = cairo_pattern_create_linear(0, l.y, 0, l.y + HEAD_H);
		cairo_pattern_add_color_stop_rgb(g, 0, 242 / 255.0, 249 / 255.0, 252 / 255.0);
		cairo_pattern_add_color_stop_rgb(g, 1, 217 / 255.0, 238 / 255.0, 247 / 255.0);
		cairo_set_source(cr, g);
		cairo_rectangle(cr, x, l.y, l.x + l.w - x, HEAD_H);
		cairo_fill(cr);
		cairo_pattern_destroy(g);
		if (ui_classic() && l.x + l.w - x > 0) ui_button_frame(cr, x, l.y, l.x + l.w - x, HEAD_H, 0);
		if (!ui_classic()) { col(cr, 0xd5d5d5, 1);
		cairo_rectangle(cr, x, l.y + HEAD_H - 1, l.x + l.w - x, 1);
		cairo_fill(cr); }
	}

	cairo_save(cr);
	cairo_rectangle(cr, l.x + 1, l.y + HEAD_H, l.w - 2, l.h - HEAD_H - 1);
	cairo_clip(cr);
	clamp_scroll();
	int nrows = rows_visible() + 1;
	for (int k = 0; k < nrows; k++) {
		int i = scroll[tab] + k;
		if (i >= row_count()) break;
		double y = l.y + HEAD_H + k * ROW_H;
		bool sel;
		char c0[300], c1[64] = "", c2[32] = "", c3[48] = "", c4[72] = "";
		if (tab == TAB_APPS) {
			struct win *w = nth_win(i);
			sel = w && (w - wins) == sel_win;
			snprintf(c0, sizeof c0, "%s", w && w->title[0] ? w->title : "(untitled)");
			snprintf(c1, sizeof c1, "%s", w && w->minimized ? "Minimized" : "Running");
		} else if (tab == TAB_SERV) {
			struct svc *v = &svcs[i];
			sel = false;
			snprintf(c0, sizeof c0, "%s", v->name);
			if (v->pid) snprintf(c1, sizeof c1, "%d", v->pid);
			snprintf(c2, sizeof c2, "%s", v->desc);
			snprintf(c3, sizeof c3, "%s", v->status);
			snprintf(c4, sizeof c4, "%s", v->group);
		} else {
			struct proc *p = &procs[vis[i]];
			sel = p->pid == sel_pid;
			snprintf(c0, sizeof c0, "%s", p->name);
			snprintf(c1, sizeof c1, "%s", p->uid == 0 ? "root" : p->user);
			snprintf(c4, sizeof c4, "%s", p->desc);
			snprintf(c2, sizeof c2, "%02d", (int)lround(p->cpu > 99 ? 99 : p->cpu));
			fmt_k(c3, sizeof c3, p->rss_kb);
		}
		if (sel) {
			ui_glass_hover(cr, l.x + 2, y, l.w - 4, ROW_H, 3, 1);
		}
		x = l.x;
		text(cr, c0, x + 6, y + 1, cw[0] - 10, 0, 0x000000, false); x += cw[0];
		text(cr, c1, x + 6, y + 1, cw[1] - 10, 0, 0x000000, false); x += cw[1];
		if (tab == TAB_SERV) {
			text(cr, c2, x + 6, y + 1, cw[2] - 8, 0, 0x000000, false); x += cw[2];
			text(cr, c3, x + 6, y + 1, cw[3] - 8, 0, 0x000000, false); x += cw[3];
			text(cr, c4, x + 6, y + 1, cw[4] - 8, 0, 0x000000, false);
		}
		if (tab == TAB_PROCS) {
			text(cr, c2, x, y + 1, cw[2], 1, 0x000000, false); x += cw[2];
			text(cr, c3, x + 2, y + 1, cw[3] - 9, 2, 0x000000, false); x += cw[3];
			text(cr, c4, x + 6, y + 1, cw[4] - 8, 0, 0x000000, false);
		}
	}
	cairo_restore(cr);
	/* scrollbar */
	int total = row_count(), v = rows_visible();
	if (total > v) {
		double th = (l.h - HEAD_H - 4) * v / total, ty = l.y + HEAD_H + 2 + (l.h - HEAD_H - 4 - th) * scroll[tab] / (total - v);
		rounded(cr, l.x + l.w - 8, ty, 6, th, 3);
		col(cr, 0xb9c4cf, 1);
		cairo_fill(cr);
	}
}

/* ---- Performance tab: measured on the VM (panel-relative pixels) ---- */

static void group(cairo_t *cr, struct rect p, double x, double y, double w, double h, const char *title) {
	if (!ui_vstyle_control(cr, "controls/groupbox", 0, p.x + x, p.y + y + 3, w, h - 3)) {
	rounded(cr, p.x + x + 0.5, p.y + y + 3.5, w - 1, h - 4, 3);       /* y is the title's centre, the frame starts 3 below it */
	col(cr, 0xd5dfe5, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	int tw = ui_text_width(TM_FONT, title);
	ui_set_face(cr); cairo_rectangle(cr, p.x + x + 6, p.y + y - 8, tw + 8, 17); cairo_fill(cr);
	text(cr, title, p.x + x + 9, p.y + y - 8, tw + 10, 0, 0x000000, false);
}

static void graph(cairo_t *cr, double x, double y, double w, double h, const double *hist, const double *khist, bool blue) {
	col(cr, 0x000000, 1); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
	cairo_save(cr);
	cairo_rectangle(cr, x, y, w, h); cairo_clip(cr);
	col(cr, 0x008000, 1); cairo_set_line_width(cr, 1);
	for (double gx = x + 1.5; gx < x + w; gx += 12) { cairo_move_to(cr, gx, y); cairo_line_to(cr, gx, y + h); }
	for (double gy = y + h - 0.5; gy > y; gy -= 12) { cairo_move_to(cr, x, gy); cairo_line_to(cr, x + w, gy); }
	cairo_stroke(cr);
	double step = (w - 1) / (HIST - 1);
	cairo_new_path(cr);
	for (int i = 0; i < HIST; i++) {
		double px2 = x + i * step, py2 = y + h - 1.5 - (h - 3) * hist[i] / 100.0;
		if (i == 0) cairo_move_to(cr, px2, py2); else cairo_line_to(cr, px2, py2);
	}
	if (blue) col(cr, 0x0080ff, 1); else col(cr, 0x00ff00, 1);
	cairo_set_line_width(cr, 1.5); cairo_stroke(cr);
	if (khist && show_kernel) {          /* Show Kernel Times: the red line */
		cairo_new_path(cr);
		for (int i = 0; i < HIST; i++) {
			double px2 = x + i * step, py2 = y + h - 1.5 - (h - 3) * khist[i] / 100.0;
			if (i == 0) cairo_move_to(cr, px2, py2); else cairo_line_to(cr, px2, py2);
		}
		col(cr, 0xff0000, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	cairo_restore(cr);
	col(cr, 0x808080, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x - 0.5, y - 0.5, w + 1, h + 1); cairo_stroke(cr);   /* the sunken edge */
}

static void meter(cairo_t *cr, double x, double y, double pct, const char *label) {
	col(cr, 0x000000, 1); cairo_rectangle(cr, x, y, 70, 58); cairo_fill(cr);
	int total = 15, lit = (int)(total * pct / 100.0 + 0.5);
	if (lit < 1) lit = 1;                              /* the bottom bar is always lit, as on Vista's */
	for (int row = 0; row < total; row++) {            /* two columns of fine green bars, filled from the bottom */
		bool on = row >= total - lit;
		double by = y + 4 + row * 2;
		for (int c = 0; c < 2; c++) { col(cr, on ? 0x00ff00 : 0x007000, 1); cairo_rectangle(cr, x + 17 + c * 19, by, 17, on ? 1.6 : 1); cairo_fill(cr); }
	}
	ui_text(cr, TM_FONT, label, x, y + 40, 70, 1, 0, 1, 0, 1, false);
	col(cr, 0x808080, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x - 0.5, y - 0.5, 71, 59); cairo_stroke(cr);
}

static void kv(cairo_t *cr, struct rect p, double lx, double rx, double cy, const char *k, const char *v) {
	text(cr, k, p.x + lx, p.y + cy - 8, 120, 0, 0x000000, false);
	text(cr, v, p.x + rx - 90, p.y + cy - 8, 90, 2, 0x000000, false);
}

static void draw_perf(cairo_t *cr) {
	struct rect p = panel_rect();
	char b[64];
	group(cr, p, 15, 17, 90, 82, "CPU Usage");
	snprintf(b, sizeof b, "%d %%", (int)lround(cpu_now));
	meter(cr, p.x + 24, p.y + 31, cpu_now, b);
	group(cr, p, 120, 17, 248, 82, "CPU Usage History");
	int nc = n_core_found > 0 ? n_core_found : 1;
	if (cpu_per && nc <= 8) {                             /* a graph per core, like Vista with a few CPUs */
		double gw = (230.0 - (nc - 1) * 6.5) / nc;
		for (int i = 0; i < nc; i++) graph(cr, p.x + 128.5 + i * (gw + 6.5), p.y + 31, gw, 58, core_hist[i < MAXCPU ? i : 0], core_k[i < MAXCPU ? i : 0], false);
	} else if (cpu_per && nc <= MAXCPU) {                  /* many cores: the panels tile into a grid, as Vista does */
		int cols = (int)ceil(sqrt(nc * 230.0 / 58.0)), rows = (nc + cols - 1) / cols;
		double gw = (230.0 - (cols - 1) * 3.0) / cols, gh = (58.0 - (rows - 1) * 3.0) / rows;
		for (int i = 0; i < nc; i++) graph(cr, p.x + 128.5 + (i % cols) * (gw + 3), p.y + 31 + (i / cols) * (gh + 3), gw, gh, core_hist[i], core_k[i], false);
	} else graph(cr, p.x + 128.5, p.y + 31, 230, 58, cpu_hist, kern_hist, false);
	group(cr, p, 15, 109, 90, 82, "Memory");
	snprintf(b, sizeof b, "%ld MB", (mem_total_kb - mem_avail_kb) / 1024);
	meter(cr, p.x + 24, p.y + 124, mem_now, b);
	group(cr, p, 120, 109, 248, 82, "Physical Memory Usage History");
	graph(cr, p.x + 128.5, p.y + 124, 230, 58, mem_hist, NULL, true);
	group(cr, p, 15, 205, 170, 56, "Physical Memory (MB)");
	snprintf(b, sizeof b, "%ld", mem_total_kb / 1024); kv(cr, p, 23, 174.5, 221, "Total", b);
	snprintf(b, sizeof b, "%ld", mem_cached_kb / 1024); kv(cr, p, 23, 174.5, 236, "Cached", b);
	snprintf(b, sizeof b, "%ld", mem_avail_kb / 1024); kv(cr, p, 23, 174.5, 250, "Free", b);
	group(cr, p, 15, 276, 170, 55, "Kernel Memory (MB)");
	snprintf(b, sizeof b, "%ld", mem_slab_kb / 1024); kv(cr, p, 23, 174.5, 292, "Total", b);
	snprintf(b, sizeof b, "%ld", mem_sreclaim_kb / 1024); kv(cr, p, 23, 174.5, 307, "Paged", b);
	snprintf(b, sizeof b, "%ld", mem_sunreclaim_kb / 1024); kv(cr, p, 23, 174.5, 322, "Nonpaged", b);
	group(cr, p, 198.5, 205, 170, 89, "System");
	snprintf(b, sizeof b, "%ld", handles); kv(cr, p, 206.5, 359, 221, "Handles", b);
	snprintf(b, sizeof b, "%ld", n_threads); kv(cr, p, 206.5, 359, 236, "Threads", b);
	snprintf(b, sizeof b, "%d", n_procs); kv(cr, p, 206.5, 359, 250, "Processes", b);
	double up = 0;
	FILE *f = fopen("/proc/uptime", "r");
	if (f) { if (fscanf(f, "%lf", &up) != 1) up = 0; fclose(f); }
	long us = (long)up;
	snprintf(b, sizeof b, "%ld:%02ld:%02ld", us / 3600, us / 60 % 60, us % 60); kv(cr, p, 206.5, 359, 265, "Up Time", b);
	snprintf(b, sizeof b, "%ldM / %ldM", (swap_total_kb - swap_free_kb) / 1024, (swap_total_kb + mem_total_kb) / 1024); kv(cr, p, 206.5, 359, 279, "Page File", b);
}

/* ---- Networking and Users tabs (measured on the VM) ---- */


/* OpenRC's services stand in for Windows services: runlevel = group, started = Running */
static int cmp_svc(const void *a, const void *b) { return strcmp(((const struct svc *)a)->group, ((const struct svc *)b)->group); }
static void load_services(void) {
	FILE *f = popen("rc-status -a --nocolor 2>/dev/null", "r");
	n_svc = 0;
	if (!f) return;
	char line[256], group[24] = "";
	while (fgets(line, sizeof line, f) && n_svc < MAX_SVC) {
		if (!strncmp(line, "Runlevel:", 9)) { line[strcspn(line, "\n")] = 0; snprintf(group, sizeof group, "%s", line + 10); continue; }
		if (!strncmp(line, "Dynamic Runlevel", 16)) { snprintf(group, sizeof group, "dynamic"); continue; }
		char name[40], st[24];
		char *br = strchr(line, '[');
		if (line[0] != ' ' || !br || sscanf(line, " %39s", name) != 1) continue;
		if (sscanf(br, "[ %23[a-z] ]", st) != 1) st[0] = 0;
		struct svc *v = &svcs[n_svc++];
		memset(v, 0, sizeof *v);
		snprintf(v->name, sizeof v->name, "%s", name);
		snprintf(v->group, sizeof v->group, "%s", group);
		snprintf(v->status, sizeof v->status, "%s", !strcmp(st, "started") ? "Running" : "Stopped");
		char path[96], buf[160];
		snprintf(path, sizeof path, "/run/%s.pid", name);
		FILE *pf = fopen(path, "r"); if (pf) { if (fscanf(pf, "%d", &v->pid) != 1) v->pid = 0; fclose(pf); }
		snprintf(path, sizeof path, "/etc/init.d/%s", name);
		FILE *sf = fopen(path, "r");
		if (sf) {
			for (int i = 0; i < 40 && fgets(buf, sizeof buf, sf); i++)
				if (!strncmp(buf, "description=", 12)) { char *q = buf + 12; if (*q == '"' || *q == '\'') q++; q[strcspn(q, "\"'\n")] = 0; snprintf(v->desc, sizeof v->desc, "%s", q); break; }
			fclose(sf);
		}
		if (!v->desc[0]) snprintf(v->desc, sizeof v->desc, "%s", name);
	}
	pclose(f);
	qsort(svcs, n_svc, sizeof *svcs, cmp_svc);
}

static double net_hist[HIST];
static char net_if[32], net_state[16] = "Disconnected";
static long net_speed_mbit = 1000;
static unsigned long long net_prev_bytes;

static void read_net(void) {
	FILE *f = fopen("/proc/net/dev", "r");
	if (!f) return;
	char line[512], best[32] = "";
	unsigned long long bytes = 0, bestb = 0;
	bool have = false;
	while (fgets(line, sizeof line, f)) {
		char *c = strchr(line, ':');
		if (!c) continue;
		*c = 0;
		char *name = line; while (*name == ' ') name++;
		if (!strcmp(name, "lo")) continue;
		unsigned long long rx = 0, tx = 0, d[16];
		if (sscanf(c + 1, "%llu %llu %llu %llu %llu %llu %llu %llu %llu", &rx, &d[0], &d[1], &d[2], &d[3], &d[4], &d[5], &d[6], &tx) < 9) continue;
		char op[160], st[16] = "";
		snprintf(op, sizeof op, "/sys/class/net/%s/operstate", name);
		FILE *o = fopen(op, "r"); if (o) { if (fscanf(o, "%15s", st) != 1) st[0] = 0; fclose(o); }
		if (!have || (rx + tx > bestb && !strcmp(st, "up"))) { snprintf(best, sizeof best, "%s", name); bestb = rx + tx; bytes = rx + tx; have = true; snprintf(net_state, sizeof net_state, "%s", !strcmp(st, "up") ? "Connected" : "Disconnected"); }
	}
	fclose(f);
	if (!have) return;
	if (strcmp(best, net_if)) { snprintf(net_if, sizeof net_if, "%s", best); net_prev_bytes = 0; }
	char sp[160]; snprintf(sp, sizeof sp, "/sys/class/net/%s/speed", best);
	FILE *o = fopen(sp, "r"); long v = 0;
	if (o) { if (fscanf(o, "%ld", &v) != 1) v = 0; fclose(o); }
	net_speed_mbit = v > 0 ? v : 1000;
	double pct = 0;
	if (net_prev_bytes && bytes >= net_prev_bytes) pct = 100.0 * (double)(bytes - net_prev_bytes) * 8 / (net_speed_mbit * 1e6);
	net_prev_bytes = bytes;
	memmove(net_hist, net_hist + 1, sizeof(double) * (HIST - 1)); net_hist[HIST - 1] = pct;
}

static void header_cell(cairo_t *cr, double x, double y, double w, double h, const char *label, int align, bool sorted) {
	if (!ui_classic() && ui_vstyle_control(cr, "controls/header", sorted ? 3 : 0, x, y, w, h)) {   /* HEADERITEM: normal, hot, pressed, then sorted normal (3) */
		text(cr, label, x + 6, y + 3, w - 9, align, 0x000000, false); return;
	}
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	cairo_pattern_add_color_stop_rgb(g, 0, 242 / 255.0, 249 / 255.0, 252 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 217 / 255.0, 238 / 255.0, 247 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); cairo_pattern_destroy(g);
	if (ui_classic()) { ui_button_frame(cr, x, y, w, h, 0); text(cr, label, x + 6, y + 3, w - 9, align, 0x000000, false); return; }
	if (sorted) { col(cr, 0x96d9f9, 1); cairo_rectangle(cr, x, y + h - 1, w, 1); cairo_fill(cr); }
	col(cr, 0xededed, 1); cairo_rectangle(cr, x + w - 1, y, 1, h); cairo_fill(cr);
	text(cr, label, x + 6, y + 3, w - 9, align, 0x000000, false);
}

static void draw_net(cairo_t *cr) {
	struct rect p = panel_rect();
	group(cr, p, 15, 17, 354, 250, "Local Area Connection");
	double gx = p.x + 21, gy = p.y + 31, gw = 348, gh = 224;
	col(cr, 0x000000, 1); cairo_rectangle(cr, gx, gy, gw, gh); cairo_fill(cr);
	double lx = gx + 44;                       /* the scale column on the left, then the graph */
	cairo_save(cr); cairo_rectangle(cr, lx, gy, gw - 44, gh); cairo_clip(cr);
	col(cr, 0x008040, 1); cairo_set_line_width(cr, 1);
	for (double x = lx + 12; x < gx + gw; x += 17) { cairo_move_to(cr, x + 0.5, gy); cairo_line_to(cr, x + 0.5, gy + gh); }
	for (int i = 1; i < 6; i++) { double y = gy + gh * i / 6.0; cairo_move_to(cr, lx, y + 0.5); cairo_line_to(cr, gx + gw, y + 0.5); }
	cairo_stroke(cr);
	double mx = 1;
	for (int i = 0; i < HIST; i++) if (net_hist[i] > mx) mx = net_hist[i];
	double scale = mx <= 1 ? 1 : ceil(mx), step = (gw - 45) / (HIST - 1);
	cairo_new_path(cr);
	for (int i = 0; i < HIST; i++) { double x = lx + 1 + i * step, y = gy + gh - 1.5 - (gh - 3) * net_hist[i] / scale; if (i == 0) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y); }
	col(cr, 0x00ff00, 1); cairo_set_line_width(cr, 1.5); cairo_stroke(cr);
	cairo_restore(cr);
	col(cr, 0xffff00, 1); cairo_rectangle(cr, lx, gy, 1, gh); cairo_fill(cr);      /* the yellow divider */
	char b[32];
	snprintf(b, sizeof b, "%g %%", scale); ui_text(cr, TM_FONT, b, gx, gy + 2, 42, 2, 1, 1, 0, 1, false);
	snprintf(b, sizeof b, "%g %%", scale / 2); ui_text(cr, TM_FONT, b, gx, gy + gh / 2 - 8, 42, 2, 1, 1, 0, 1, false);
	ui_text(cr, TM_FONT, "0 %", gx, gy + gh - 17, 42, 2, 1, 1, 0, 1, false);
	/* the adapter list */
	double ly = p.y + 265, lw = 354, lxx = p.x + 15;
	col(cr, 0xffffff, 1); cairo_rectangle(cr, lxx, ly, lw, 78); cairo_fill(cr);
	col(cr, 0x828790, 1); cairo_rectangle(cr, lxx - 0.5, ly - 0.5, lw + 1, 79); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	static const double w[4] = { 100, 97, 60, 85 };
	static const char *hd[4] = { "Adapter Name", "Network Utilization", "Link Speed", "State" };
	double x = lxx;
	for (int i = 0; i < 4; i++) { header_cell(cr, x, ly, i == 3 ? lw - (x - lxx) : w[i], HEAD_H, hd[i], i == 3 ? 2 : 0, i == 0); x += w[i]; }
	double ry = ly + HEAD_H + 1;
	char u[24], sp[24];
	snprintf(u, sizeof u, "%d %%", (int)lround(net_hist[HIST - 1]));
	if (net_speed_mbit >= 1000) snprintf(sp, sizeof sp, "%ld Gbps", net_speed_mbit / 1000); else snprintf(sp, sizeof sp, "%ld Mbps", net_speed_mbit);
	text(cr, "Local Area Connection", lxx + 6, ry, w[0] - 8, 0, 0x000000, false);
	text(cr, u, lxx + w[0], ry, w[1] - 8, 2, 0x000000, false);
	text(cr, sp, lxx + w[0] + w[1], ry, w[2] - 8, 2, 0x000000, false);
	text(cr, net_state, lxx + w[0] + w[1] + w[2], ry, lw - w[0] - w[1] - w[2] - 8, 2, 0x000000, false);
}

static void draw_users(cairo_t *cr) {
	struct rect p = panel_rect(), l = list_rect();
	col(cr, 0xffffff, 1); cairo_rectangle(cr, l.x, l.y, l.w, l.h); cairo_fill(cr);
	col(cr, 0x828790, 1); cairo_rectangle(cr, l.x - 0.5, l.y - 0.5, l.w + 1, l.h + 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	static const double w[5] = { 77, 30, 80, 100, 60 };
	static const char *hd[5] = { "User", "ID", "Status", "Client Name", "Session" };
	double x = l.x;
	for (int i = 0; i < 5; i++) { header_cell(cr, x, l.y, w[i], HEAD_H, hd[i], i == 1 ? 2 : 0, i == 0); x += w[i]; }
	struct passwd *pw = getpwuid(getuid());
	char name[64] = "user";
	if (pw) { snprintf(name, sizeof name, "%s", pw->pw_name); if (name[0] >= 'a' && name[0] <= 'z') name[0] -= 32; }
	const char *sid = getenv("XDG_SESSION_ID");
	double ry = l.y + HEAD_H + 1;
	col(cr, 0xe8f0fa, 1); cairo_rectangle(cr, l.x + 1, ry, w[0] - 2, ROW_H - 1); cairo_fill(cr);   /* the user cell is shaded like a hovered cell */
	text(cr, name, l.x + 22, ry, w[0] - 24, 0, 0x000000, false);
	text(cr, sid ? sid : "1", l.x + w[0], ry, w[1] - 6, 2, 0x000000, false);
	text(cr, "Active", l.x + w[0] + w[1] + 6, ry, w[2] - 8, 0, 0x000000, false);
	text(cr, "Console", l.x + w[0] + w[1] + w[2] + w[3] + 6, ry, w[4], 0, 0x000000, false);
	static const char *bl[3] = { "Disconnect", "Logoff", "Send Message..." };
	static const double bw[3] = { 77, 77, 99 };
	double bx = l.x + l.w;
	for (int i = 2; i >= 0; i--) { bx -= bw[i]; struct rect b = { bx, p.y + p.h - 35, bw[i], 21 }; draw_button(cr, b, bl[i], false, false, false); bx -= 7; }
}

static void draw(cairo_t *cr) {
	ui_set_face(cr);
	cairo_paint(cr);
	struct rect p = panel_rect();
	use_small = false;
	{ /* the menu bar */
		cairo_pattern_t *mg = cairo_pattern_create_linear(0, 0, 0, MB_H);
		cairo_pattern_add_color_stop_rgb(mg, 0, 252 / 255.0, 253 / 255.0, 254 / 255.0);
		cairo_pattern_add_color_stop_rgb(mg, 0.30, 239 / 255.0, 242 / 255.0, 249 / 255.0);
		cairo_pattern_add_color_stop_rgb(mg, 0.55, 212 / 255.0, 219 / 255.0, 237 / 255.0);
		cairo_pattern_add_color_stop_rgb(mg, 1, 224 / 255.0, 229 / 255.0, 245 / 255.0);
		cairo_set_source(cr, mg);
		cairo_rectangle(cr, 0, 0, G.w, MB_H);
		cairo_fill(cr);
		cairo_pattern_destroy(mg);
		if (ui_classic()) { ui_set_face(cr); cairo_rectangle(cr, 0, 0, G.w, MB_H); cairo_fill(cr); }   /* classic: a plain face menu bar */
		double mx = 10;
		for (unsigned i = 0; i < sizeof menu_names / sizeof *menu_names; i++) {
			if (!menu_visible((int)i)) continue;           /* Vista has the Windows menu only with Applications */
			int mw = ui_text_width(ui_font, menu_names[i]);
			if ((int)i == open_menu) { /* the open menu's title looks pressed */
				rounded(cr, mx - 6.5, 1.5, mw + 13, MB_H - 3, 3);
				cairo_pattern_t *hg = cairo_pattern_create_linear(0, 0, 0, MB_H);
				cairo_pattern_add_color_stop_rgb(hg, 0, 0.93, 0.95, 0.99); cairo_pattern_add_color_stop_rgb(hg, 1, 0.80, 0.86, 0.96);
				cairo_set_source(cr, hg); cairo_fill_preserve(cr); cairo_pattern_destroy(hg);
				col(cr, 0x7b8499, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			}
			text(cr, menu_names[i], mx, 3, mw + 4, 0, 0x000000, false);
			mx += mw + 13;
		}
	}
	use_small = true;
	if (ui_classic()) ui_tab_page(cr, p.x, p.y, p.w, p.h); else box(cr, p.x, p.y, p.w, p.h, 0xf0f0f0, 0x898c95);
	for (int i = 0; i < N_TABS; i++) { /* unselected tabs first, the selected one in front, open at the bottom */
		if (i == tab) continue;
		struct rect r = tab_rect(i);
		ui_tab_unselected(cr, r.x, r.y + 2, r.w, i != tab + 1, i != tab - 1);
		text(cr, tab_names[i], r.x, r.y + 5, r.w, 1, 0x000000, false);
	}
	struct rect r = tab_rect(tab);
	if (ui_classic()) ui_tab_selected(cr, r.x, r.y, r.w, r.y + r.h);
	else {
	box(cr, r.x, r.y, r.w, r.h + 3, 0xf0f0f0, 0x898c95);
	ui_set_face(cr);
	cairo_rectangle(cr, r.x + 1, r.y + r.h, r.w - 2, 2);
	cairo_fill(cr);
	}
	text(cr, tab_names[tab], r.x, r.y + 3, r.w, 1, 0x000000, false);

	if (tab == TAB_PERF) {
		draw_perf(cr);
		struct rect rb = button_rect(0);
		draw_button(cr, rb, button_label(0), true, in(rb, px, py), false);
	}
	else if (tab == TAB_NET) draw_net(cr);
	else if (tab == TAB_SERV) {
		if (!svc_loaded) { svc_loaded = true; load_services(); }
		draw_list(cr);
		struct rect b = button_rect(0);
		draw_button(cr, b, button_label(0), true, in(b, px, py), false);
	}
	else if (tab == TAB_USERS) draw_users(cr);
	else if (tab != TAB_APPS && tab != TAB_PROCS) text(cr, "Not available in this Task Manager.", p.x + 16, p.y + 20, p.w - 32, 0, 0x555555, false);
	else {
		draw_list(cr);
		for (int i = 0; i < n_buttons(); i++) {
			struct rect b = button_rect(i);
			draw_button(cr, b, button_label(i), button_enabled(i), in(b, px, py), tab == TAB_APPS && i == 1);
		}
	}
	use_small = false;
	/* status bar: three panes with dividers, and the size grip */
	double sy = G.h - 22;
	ui_set_face(cr);
	cairo_rectangle(cr, 0, sy, G.w, 22);
	cairo_fill(cr);
	col(cr, 0xd5d5d5, 1);
	cairo_rectangle(cr, 0, sy, G.w, 1);
	cairo_fill(cr);
	static const double pane_x[3] = { 5, 104, 223 };
	for (int i = 1; i < 3; i++) { col(cr, 0xd0d0d0, 1); cairo_rectangle(cr, pane_x[i] - 5, sy + 2, 1, 18); cairo_fill(cr); col(cr, 0xffffff, 1); cairo_rectangle(cr, pane_x[i] - 4, sy + 2, 1, 18); cairo_fill(cr); }
	char s[128];
	snprintf(s, sizeof s, "Processes: %d", n_procs);
	text(cr, s, pane_x[0], sy + 3, 100, 0, 0x000000, false);
	snprintf(s, sizeof s, "CPU Usage: %d%%", (int)lround(cpu_now));
	text(cr, s, pane_x[1], sy + 3, 120, 0, 0x000000, false);
	snprintf(s, sizeof s, "Physical Memory: %d%%", (int)lround(mem_now));
	text(cr, s, pane_x[2], sy + 3, 170, 0, 0x000000, false);
	for (int i = 0; i < 3; i++) { /* the grip: three diagonal dots rows */
		for (int j = 0; j <= i; j++) { col(cr, 0xb0b0b0, 1); cairo_rectangle(cr, G.w - 4 - j * 3, sy + 16 - i * 3, 2, 2); cairo_fill(cr); }
	}
	use_small = true;               /* hit testing (tab widths) measures with the panel font */
}

/* ---------- buffers ---------- */

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) {
	struct buf *buf = data;
	wl_buffer_destroy(b);
	munmap(buf->data, buf->size);
	free(buf);
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void redraw(void) {
	if (!G.configured) return;
	int w = G.w, h = G.h, stride = w * 4;
	size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-taskmgr", MFD_CLOEXEC);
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
	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);
	wl_surface_attach(G.surface, wb, 0, 0);
	wl_surface_damage_buffer(G.surface, 0, 0, w, h);
	wl_surface_commit(G.surface);
}

static void redraw_main_hook(void) { redraw(); }

/* ---------- menus: xdg popups drawn like Vista's menus (the contents were read off the real Task Manager) ---------- */

enum { A_NONE, A_NEWTASK, A_EXIT, A_AOT, A_MOU, A_HWM, A_REFRESH, A_SPEED, A_CPUH, A_KERNEL, A_HELP, A_ABOUT,
	A_TILEH, A_TILEV, A_MIN, A_MAX, A_CASCADE, A_FRONT, A_SP_HIGH, A_SP_NORMAL, A_SP_LOW, A_SP_PAUSED, A_CPU_ALL, A_CPU_PER };
struct mitem { const char *label; int act; bool check, radio, sep_before, enabled, sub; };
struct pop {
	struct wl_surface *surf;
	struct xdg_surface *xs;
	struct xdg_popup *xp;
	struct mitem items[8];
	int n, w, h, hover, row_of_parent;
	bool configured;
};
static struct pop pops[2];
static int n_pops;
static struct wl_surface *ptr_surf;
static uint32_t last_serial;

static int build_items(int menu, struct mitem *it) {
	int n = 0;
#define IT(...) it[n++] = (struct mitem){ __VA_ARGS__ }
	switch (menu) {
	case 0: IT("&New Task (Run...)", A_NEWTASK, 0, 0, 0, 1, 0); IT("E&xit Task Manager", A_EXIT, 0, 0, 1, 1, 0); break;
	case 1: IT("&Always On Top", A_AOT, opt_aot, 0, 0, 1, 0); IT("&Minimize On Use", A_MOU, opt_mou, 0, 0, 1, 0); IT("&Hide When Minimized", A_HWM, opt_hwm, 0, 0, 1, 0); break;
	case 2:
		IT("&Refresh Now", A_REFRESH, 0, 0, 0, 1, 0);
		IT("&Update Speed", A_SPEED, 0, 0, 0, 1, 1);
		if (tab == TAB_PERF) { IT("&CPU History", A_CPUH, 0, 0, 1, 1, 1); IT("&Show Kernel Times", A_KERNEL, show_kernel, 0, 0, 1, 0); }
		break;
	case 3:
		IT("Tile &Horizontally", A_TILEH, 0, 0, 0, 1, 0); IT("Tile &Vertically", A_TILEV, 0, 0, 0, 1, 0);
		IT("Mi&nimize", A_MIN, 0, 0, 0, sel_win >= 0, 0); IT("Ma&ximize", A_MAX, 0, 0, 0, sel_win >= 0, 0);
		IT("&Cascade", A_CASCADE, 0, 0, 0, 1, 0); IT("&Bring To Front", A_FRONT, 0, 0, 1, sel_win >= 0, 0);
		break;
	case 4: IT("Task Manager &Help", A_HELP, 0, 0, 0, 1, 0); IT("&About Wayhorn Task Manager", A_ABOUT, 0, 0, 1, 1, 0); break;
	case 10: IT("&High", A_SP_HIGH, 0, speed == 0, 0, 1, 0); IT("&Normal", A_SP_NORMAL, 0, speed == 1, 0, 1, 0); IT("&Low", A_SP_LOW, 0, speed == 2, 0, 1, 0); IT("&Paused", A_SP_PAUSED, 0, speed == 3, 0, 1, 0); break;
	case 11: IT("One Graph &All CPUs", A_CPU_ALL, 0, !cpu_per, 0, 1, 0); IT("One Graph &Per CPU", A_CPU_PER, 0, cpu_per, 0, 1, 0); break;
	}
#undef IT
	return n;
}

#define ITEM_H 22
static double row_y(const struct pop *p, int i) {
	double y = 3;
	for (int k = 0; k < i; k++) y += ITEM_H + (p->items[k + 1].sep_before ? 8 : 0);
	return y + (p->items[i].sep_before ? 8 : 0);
}

static void paint_pop(struct pop *p) {
	if (!p->configured) return;
	bool saved_small = use_small; use_small = false;       /* menus are the 9 pt menu font */
	int w = p->w, h = p->h, stride = w * 4;
	size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-taskmgr-menu", MFD_CLOEXEC);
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
	col(cr, 0x969696, 1); cairo_paint(cr);                       /* the thin grey border */
	ui_set_face(cr); cairo_rectangle(cr, 1, 1, w - 2, h - 2); cairo_fill(cr);
	col(cr, 0xe3e3e3, 1); cairo_rectangle(cr, 28, 1, 1, h - 2); cairo_fill(cr);   /* the gutter divider */
	for (int i = 0; i < p->n; i++) {
		struct mitem *m = &p->items[i];
		double y = row_y(p, i);
		if (m->sep_before) { col(cr, 0xdcdcdc, 1); cairo_rectangle(cr, 30, y - 5, w - 34, 1); cairo_fill(cr); }
		if (i == p->hover && m->enabled) {
			ui_glass_hover(cr, 3, y, w - 6, ITEM_H, 3, 0);
		}
		if (m->check || m->radio) { /* the mark sits in a pale blue box */
			rounded(cr, 3.5, y + 1.5, 21, 19, 3);
			col(cr, 0xe6eefb, 1); cairo_fill_preserve(cr); col(cr, 0xc7d6ee, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			col(cr, 0x1a237a, 1);
			if (m->radio) { cairo_new_path(cr); cairo_arc(cr, 14, y + 11, 3.2, 0, 2 * M_PI); cairo_fill(cr); }
			else { cairo_set_line_width(cr, 2); cairo_move_to(cr, 8.5, y + 11); cairo_line_to(cr, 12, y + 15); cairo_line_to(cr, 19, y + 6); cairo_stroke(cr); }
		}
		{ double tc = m->enabled ? 0.0 : 0.54; ui_text_mn(cr, TM_FONT, m->label, 36, y + 3, w - 50, 0, tc, tc, tc, 1, false); }
		if (m->sub) {
			col(cr, 0x202020, 1); cairo_new_path(cr);
			cairo_move_to(cr, w - 14, y + 7); cairo_line_to(cr, w - 9, y + 11); cairo_line_to(cr, w - 14, y + 15); cairo_close_path(cr); cairo_fill(cr);
		}
	}
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(p->surf, wb, 0, 0);
	wl_surface_damage_buffer(p->surf, 0, 0, w, h);
	wl_surface_commit(p->surf);
	use_small = saved_small;
}

static void close_pops(int keep) {
	while (n_pops > keep) {
		struct pop *p = &pops[--n_pops];
		xdg_popup_destroy(p->xp); xdg_surface_destroy(p->xs); wl_surface_destroy(p->surf);
		memset(p, 0, sizeof *p);
	}
	if (n_pops == 0) open_menu = -1;
	if (ptr_surf) { bool known = false; for (int i = 0; i < n_pops; i++) if (pops[i].surf == ptr_surf) known = true; if (!known && ptr_surf != G.surface) ptr_surf = NULL; }
}

static void popup_configure(void *d, struct xdg_popup *x, int32_t a, int32_t b, int32_t c, int32_t e) { (void)d; (void)x; (void)a; (void)b; (void)c; (void)e; }
static void popup_done(void *d, struct xdg_popup *x) { (void)d; (void)x; close_pops(0); redraw_main_hook(); }
static const struct xdg_popup_listener popup_listener = { .configure = popup_configure, .popup_done = popup_done };
static void pxs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
	struct pop *p = d;
	xdg_surface_ack_configure(xs, serial);
	p->configured = true;
	paint_pop(p);
}
static const struct xdg_surface_listener pxs_listener = { pxs_configure };

/* open a menu (menu id) as a popup of `parent` (the main window's xdg_surface or the first popup's), anchored to a rectangle */
static void open_pop(int menu, struct xdg_surface *parent, struct rect anchor, bool to_the_right, int parent_row) {
	struct pop *p = &pops[n_pops];
	memset(p, 0, sizeof *p);
	p->n = build_items(menu, p->items);
	if (!p->n) return;
	int mw = 120;
	for (int i = 0; i < p->n; i++) { char pl[96]; int t = ui_text_width(TM_FONT, ui_strip_mn(p->items[i].label, pl, sizeof pl)); if (t + 66 > mw) mw = t + 66; }
	p->w = mw;
	p->h = (int)(row_y(p, p->n - 1) + ITEM_H + 3);
	p->hover = -1; p->row_of_parent = parent_row;
	p->surf = wl_compositor_create_surface(G.compositor);
	p->xs = xdg_wm_base_get_xdg_surface(G.wm, p->surf);
	xdg_surface_add_listener(p->xs, &pxs_listener, p);
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(G.wm);
	xdg_positioner_set_size(pos, p->w, p->h);
	xdg_positioner_set_anchor_rect(pos, (int)anchor.x, (int)anchor.y, (int)anchor.w, (int)anchor.h);
	xdg_positioner_set_anchor(pos, to_the_right ? XDG_POSITIONER_ANCHOR_TOP_RIGHT : XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y);
	p->xp = xdg_surface_get_popup(p->xs, parent, pos);
	xdg_positioner_destroy(pos);
	xdg_popup_add_listener(p->xp, &popup_listener, NULL);
	xdg_popup_grab(p->xp, G.seat, last_serial);
	wl_surface_commit(p->surf);
	n_pops++;
}

static void open_menu_bar(int i) {
	close_pops(0);
	open_menu = i;
	open_pop(i, G.xsurf, title_rect(i), false, -1);
	redraw();
}

static void send_compositor(const char *cmd) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	snprintf(addr.sun_path, sizeof addr.sun_path, "%s/wayhorn-compositor.%s.sock", rt ? rt : "/tmp", disp ? disp : "0");
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return;
	if (sendto(fd, cmd, strlen(cmd), 0, (struct sockaddr *)&addr, sizeof addr) < 0) { }
	close(fd);
}

static void run_cmd(const char *cmd) {
	if (fork() == 0) { setsid(); execlp("sh", "sh", "-c", cmd, (char *)NULL); _exit(127); }
}

static void refresh(void);
static void do_action(int act) {
	switch (act) {
	case A_NEWTASK: run_cmd("wayhorn-run"); break;
	case A_EXIT: G.running = false; break;
	case A_AOT: opt_aot = !opt_aot; aot_file(true); aot_send(); break;
	case A_MOU: opt_mou = !opt_mou; break;
	case A_HWM: opt_hwm = !opt_hwm; break;
	case A_REFRESH: svc_loaded = false; refresh(); break;
	case A_SP_HIGH: speed = 0; break;
	case A_SP_NORMAL: speed = 1; break;
	case A_SP_LOW: speed = 2; break;
	case A_SP_PAUSED: speed = 3; break;
	case A_CPU_ALL: cpu_per = false; break;
	case A_CPU_PER: cpu_per = true; break;
	case A_KERNEL: show_kernel = !show_kernel; break;
	case A_HELP: case A_ABOUT:
		run_cmd(act == A_ABOUT ? "wayhorn-dialog --about 'Wayhorn Task Manager' --icon utilities-system-monitor --text='A recreation of the Windows Vista Task Manager. It lists open windows and processes, and shows CPU and memory use.' 2>/dev/null"
		                       : "wayhorn-dialog --info --title='Task Manager Help' --text='Applications: End Task closes the selected window, Switch To brings it forward.\nProcesses: End Process ends the selected process (it asks twice).\nPerformance: CPU and memory use over the last minute.' 2>/dev/null");
		break;
	case A_TILEH: send_compositor("arrange stack"); break;
	case A_TILEV: send_compositor("arrange side"); break;
	case A_CASCADE: send_compositor("arrange cascade"); break;
	case A_MIN: case A_MAX: case A_FRONT:
		if (sel_win >= 0 && wins[sel_win].used) {
			if (act == A_MIN) zwlr_foreign_toplevel_handle_v1_set_minimized(wins[sel_win].h);
			else if (act == A_MAX) { zwlr_foreign_toplevel_handle_v1_set_maximized(wins[sel_win].h); zwlr_foreign_toplevel_handle_v1_activate(wins[sel_win].h, G.seat); }
			else zwlr_foreign_toplevel_handle_v1_activate(wins[sel_win].h, G.seat);
		}
		break;
	}
}

/* pointer inside a popup */
static struct pop *pop_of(struct wl_surface *sf) { for (int i = 0; i < n_pops; i++) if (pops[i].surf == sf) return &pops[i]; return NULL; }
static int pop_row_at(const struct pop *p, double y) {
	for (int i = 0; i < p->n; i++) { double ry = row_y(p, i); if (y >= ry && y < ry + ITEM_H) return i; }
	return -1;
}
static void pop_hover(struct pop *p, int row) {
	if (row == p->hover) return;
	p->hover = row;
	paint_pop(p);
	int idx = (int)(p - pops);
	if (idx == 0) { /* a hovered submenu entry opens its menu beside it; any other row closes it */
		if (row >= 0 && p->items[row].sub && p->items[row].enabled) {
			if (n_pops < 2 || pops[1].row_of_parent != row) {
				close_pops(1);
				open_pop(p->items[row].act == A_SPEED ? 10 : 11, p->xs, (struct rect){ 0, row_y(p, row), p->w, ITEM_H }, true, row);
			}
		} else if (n_pops > 1) close_pops(1);
	}
}
static void pop_click(struct pop *p) {
	if (p->hover < 0) return;
	struct mitem m = p->items[p->hover];
	if (!m.enabled || m.sub) return;
	close_pops(0);
	do_action(m.act);
	redraw();
}


/* ---------- actions ---------- */

static void do_button(int i) {
	if (!button_enabled(i)) return;
	if (tab == TAB_PERF) { /* Resource Monitor: a terminal system monitor is what there is */
		if (fork() == 0) { setsid(); execlp("sh", "sh", "-c", "kitty btop || foot btop || xterm -e btop || wayhorn-cmd btop || plasma-systemmonitor", (char *)NULL); _exit(127); }
		return;
	}
	if (tab == TAB_SERV) {
		if (fork() == 0) { setsid(); execlp("sh", "sh", "-c", "kitty --hold rc-status -a || foot -H rc-status -a || xterm -hold -e rc-status -a || wayhorn-cmd sh -c 'rc-status -a; read x'", (char *)NULL); _exit(127); }
		return;
	}
	if (tab == TAB_PROCS && i == 1) { show_all = true; rebuild_vis(); return; }
	if (tab == TAB_APPS) {
		if (i == 2) {
			if (fork() == 0) { setsid(); execlp("sh", "sh", "-c", "wayhorn-run", (char *)NULL); _exit(127); }
		} else if (sel_win >= 0 && wins[sel_win].used) {
			if (i == 0) {                                   /* End Task: ask the window to close; if it is still there in 5 s, it is not responding */
				zwlr_foreign_toplevel_handle_v1_close(wins[sel_win].h);
				hung_h = wins[sel_win].h; hung_t = now_ms() + 5000;
			}
			else zwlr_foreign_toplevel_handle_v1_activate(wins[sel_win].h, G.seat);
		}
	} else if (sel_pid > 0) {
		if (!kill_armed) { kill_armed = true; return; }
		kill_armed = false;
		if (sel_pid != getpid()) kill(sel_pid, SIGTERM);
	}
}

/* End Task on a window that does not close: as Windows, "<program> is not responding" and the choice to end it.
 * The program is found by the window's app id: the processes of yours whose name or executable is that id. */

static int pids_for_app(const char *app, pid_t *out, int max) {
	if (!app || !*app) return 0;
	const char *last = strrchr(app, '.'); char want[128]; snprintf(want, sizeof want, "%s", last && last[1] ? last + 1 : app);
	for (char *c = want; *c; c++) if (*c >= 'A' && *c <= 'Z') *c += 32;
	DIR *d = opendir("/proc"); if (!d) return 0; struct dirent *e; int n = 0;
	while ((e = readdir(d)) && n < max) {
		pid_t pid = (pid_t)atoi(e->d_name); if (pid <= 1 || pid == getpid()) continue;
		char f[64], exe[512] = "", comm[64] = ""; struct stat st;
		snprintf(f, sizeof f, "/proc/%d", pid); if (stat(f, &st) != 0 || st.st_uid != getuid()) continue;
		snprintf(f, sizeof f, "/proc/%d/exe", pid); ssize_t k = readlink(f, exe, sizeof exe - 1); if (k > 0) exe[k] = 0;
		snprintf(f, sizeof f, "/proc/%d/comm", pid); FILE *cf = fopen(f, "r"); if (cf) { if (fgets(comm, sizeof comm, cf)) comm[strcspn(comm, "\n")] = 0; fclose(cf); }
		const char *base = strrchr(exe, '/'); base = base ? base + 1 : exe;
		char lb[256]; snprintf(lb, sizeof lb, "%s", base); for (char *c = lb; *c; c++) if (*c >= 'A' && *c <= 'Z') *c += 32;
		for (char *c = comm; *c; c++) if (*c >= 'A' && *c <= 'Z') *c += 32;
		if (!strcmp(lb, want) || (comm[0] && !strncmp(want, comm, 15) && strlen(comm) >= (strlen(want) < 15 ? strlen(want) : 15))) out[n++] = pid;
	}
	closedir(d); return n;
}
static void hung_check(void) {
	if (!hung_h || now_ms() < hung_t) return;
	int w = -1; for (int i = 0; i < MAX_WINS; i++) if (wins[i].used && wins[i].h == hung_h) w = i;
	hung_h = NULL; if (w < 0) return;                       /* it closed */
	pid_t pids[32]; int n = pids_for_app(wins[w].app_id, pids, 32);
	char msg[600]; const char *t = wins[w].title[0] ? wins[w].title : wins[w].app_id;
	snprintf(msg, sizeof msg, "%s is not responding.\n\nIf you close the program, you might lose information.", t);
	if (n == 0) snprintf(msg + strlen(msg), sizeof msg - strlen(msg), "\n\n(Its process was not found: end it from the Processes tab.)");
	pid_t pid = fork();
	if (pid == 0) {                                         /* the question and the ending in a child, so the Task Manager goes on */
		setsid();
		pid_t z = fork();
		if (z == 0) {                                       /* Wayhorn's own task dialog; wayhorn-dialog only if it is missing */
			if (n) execlp("wayhorn-notresponding", "wayhorn-notresponding", "--program", t, "--icon", wins[w].app_id, (char *)NULL);
			if (n) execlp("wayhorn-dialog", "wayhorn-dialog", "--question", "--title", "Wayhorn Task Manager", "--text", msg, "--ok-label", "Close the program", "--cancel-label", "Wait for the program to respond", "--no-wrap", (char *)NULL);
			else execlp("wayhorn-dialog", "wayhorn-dialog", "--warning", "--title", "Wayhorn Task Manager", "--text", msg, "--no-wrap", (char *)NULL);   /* its process unknown: only say so */
			_exit(127);
		}
		int stz = 1; waitpid(z, &stz, 0);
		if (n && WIFEXITED(stz) && WEXITSTATUS(stz) == 0) for (int i = 0; i < n; i++) kill(pids[i], SIGKILL);
		_exit(0);
	}
	if (pid > 0) waitpid(pid, NULL, WNOHANG);
}

static void select_row(int i) {
	kill_armed = false;
	if (tab == TAB_APPS) { struct win *w = nth_win(i); sel_win = w ? (int)(w - wins) : -1; }
	else sel_pid = i >= 0 && i < n_vis ? procs[vis[i]].pid : -1;
}

static void move_sel(int d) {
	int cur = -1, n = row_count();
	if (tab == TAB_APPS) { for (int i = 0; i < n; i++) { struct win *w = nth_win(i); if (w && (w - wins) == sel_win) cur = i; } }
	else for (int i = 0; i < n; i++) if (procs[vis[i]].pid == sel_pid) cur = i;
	cur += d;
	if (cur < 0) cur = 0;
	if (cur >= n) cur = n - 1;
	if (n) select_row(cur);
	if (cur < scroll[tab]) scroll[tab] = cur;
	if (cur >= scroll[tab] + rows_visible()) scroll[tab] = cur - rows_visible() + 1;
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
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
			xkb_st = xkb_map ? xkb_state_new(xkb_map) : NULL;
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
#define mods_alt (xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0)
#define mods_ctrl (xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0)
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	if (n_pops) { /* an open menu: arrows, Enter, Left/Right between menus, and the underlined letters */
		struct pop *top = &pops[n_pops - 1];
		int h = top->hover, step = 0;
		if (sym == XKB_KEY_Down) step = 1; else if (sym == XKB_KEY_Up) step = -1;
		if (step) {
			for (int k = 1; k <= top->n; k++) {
				int c = h < 0 ? (step > 0 ? k - 1 : top->n - k) : ((h + step * k) % top->n + top->n) % top->n;
				if (top->items[c].enabled) { pop_hover(top, c); break; }
			}
			return;
		}
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			if (h >= 0 && top->items[h].sub && top->items[h].enabled && n_pops == 1) { /* open the submenu and enter it */
				pop_hover(top, h);
				if (n_pops > 1) pop_hover(&pops[1], 0);
			} else { top->hover = h; pop_click(top); }
			return;
		}
		if ((sym == XKB_KEY_Right || sym == XKB_KEY_Left) && open_menu >= 0 && n_pops == 1) {
			int next = open_menu;
			do { next = (next + (sym == XKB_KEY_Right ? 1 : 4)) % 5; } while (!menu_visible(next));
			open_menu_bar(next);
			return;
		}
		if (sym == XKB_KEY_Left && n_pops > 1) { close_pops(1); return; }
		xkb_keysym_t lo = xkb_keysym_to_lower(sym);
		for (int i = 0; i < top->n; i++) { /* the underlined letter picks its row */
			const char *l = top->items[i].label, *amp = strchr(l, '&');
			while (amp && amp[1] == '&') amp = strchr(amp + 2, '&');
			if (!amp || !top->items[i].enabled) continue;
			if (xkb_keysym_to_lower(xkb_utf32_to_keysym((unsigned char)amp[1])) != lo) continue;
			if (top->items[i].sub) { pop_hover(top, i); if (n_pops > 1) pop_hover(&pops[1], 0); }
			else { top->hover = i; pop_click(top); }
			return;
		}
	}
	if (mods_alt) { /* Alt+F / O / V / W / H open the menu bar entries */
		static const struct { xkb_keysym_t k; int m; } alt[] = { { XKB_KEY_f, 0 }, { XKB_KEY_o, 1 }, { XKB_KEY_v, 2 }, { XKB_KEY_w, 3 }, { XKB_KEY_h, 4 } };
		for (unsigned i = 0; i < 5; i++) if (alt[i].k == sym && menu_visible(alt[i].m)) { open_menu_bar(alt[i].m); return; }
	}
	if (mods_ctrl && sym == XKB_KEY_n) { do_action(A_NEWTASK); return; }
	if (sym == XKB_KEY_F5) { do_action(A_REFRESH); redraw(); return; }
	if (sym == XKB_KEY_F10) { open_menu_bar(0); return; }
	switch (sym) {
	case XKB_KEY_Escape: if (n_pops) { close_pops(0); break; } G.running = false; break;
	case XKB_KEY_Up: if (tab <= TAB_PROCS) move_sel(-1); break;
	case XKB_KEY_Down: if (tab <= TAB_PROCS) move_sel(1); break;
	case XKB_KEY_Delete: if (tab <= TAB_PROCS) do_button(0); break;
	case XKB_KEY_Tab: tab = (tab + 1) % N_TABS; kill_armed = false; break;
	default: return;
	}
	redraw();
}
static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key,
	.modifiers = kb_mods, .repeat_info = kb_repeat,
};

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; last_serial = s; ptr_surf = sf;
	if (sf == G.surface) { px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); }
	else { struct pop *pp = pop_of(sf); if (pp) pop_hover(pp, pop_row_at(pp, wl_fixed_to_double(y))); }
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {
	(void)d; (void)p; (void)s;
	struct pop *pp = pop_of(sf);
	if (pp) { if (pp->hover >= 0 && !(pp - pops == 0 && n_pops > 1 && pp->items[pp->hover].sub)) { pp->hover = -1; paint_pop(pp); } return; }
	px = py = -1; redraw();
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	if (ptr_surf != G.surface) { struct pop *pp = pop_of(ptr_surf); if (pp) pop_hover(pp, pop_row_at(pp, wl_fixed_to_double(y))); return; }
	double ox = px, oy = py;
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (open_menu >= 0 && py < MB_H) { /* sliding along the bar while a menu is open switches menus */
		for (int i = 0; i < 5; i++) if (menu_visible(i) && i != open_menu && in(title_rect(i), px, py)) { open_menu_bar(i); return; }
	}
	bool was = false, is = false;
	for (int i = 0; i < n_buttons(); i++) { struct rect b = button_rect(i); was |= in(b, ox, oy); is |= in(b, px, py); }
	if (was != is) redraw();
	else for (int i = 0; i < n_buttons(); i++) { struct rect b = button_rect(i); if (in(b, ox, oy) != in(b, px, py)) { redraw(); break; } }
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; last_serial = serial;
	if (button == BTN_LEFT) btn_is_down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED) { redraw(); return; }
	if (button != BTN_LEFT || state != WL_POINTER_BUTTON_STATE_PRESSED) return;
	if (ptr_surf != G.surface) { struct pop *pp = pop_of(ptr_surf); if (pp) pop_click(pp); return; }
	if (open_menu >= 0) { close_pops(0); redraw(); }
	if (py < MB_H) {
		for (int i = 0; i < 5; i++) if (menu_visible(i) && in(title_rect(i), px, py)) { open_menu_bar(i); return; }
	}
	for (int i = 0; i < N_TABS; i++)
		if (in(tab_rect(i), px, py)) { tab = i; kill_armed = false; redraw(); return; }
	for (int i = 0; i < n_buttons(); i++)
		if (in(button_rect(i), px, py)) { do_button(i); redraw(); return; }
	if (tab > TAB_PROCS) return;
	struct rect l = list_rect();
	if (!in(l, px, py)) return;
	if (py < l.y + HEAD_H) { /* a process column header sorts */
		if (tab != TAB_PROCS) return;
		static const double w5[4] = { 90, 64, 33, 70 };
		double x = px - l.x, edge = 0;
		int c = 4;
		for (int k = 0; k < 4; k++) { edge += w5[k]; if (x < edge) { c = k; break; } }
		if (c == sort_col) sort_desc = !sort_desc; else { sort_col = c; sort_desc = c >= 2 && c != 4; }
		qsort(procs, n_procs, sizeof *procs, cmp_proc);
		rebuild_vis();
		redraw();
		return;
	}
	int row = scroll[tab] + (int)((py - l.y - HEAD_H) / ROW_H);
	if (row >= row_count()) { select_row(-1); redraw(); return; }
	select_row(row);
	if (tab == TAB_APPS && row == last_click_row && t - last_click_time < (uint32_t)ui_double_click_ms()) do_button(1); /* double click: Switch To */
	last_click_row = row; last_click_time = t;
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL || tab > TAB_PROCS) return;
	scroll[tab] += wl_fixed_to_double(v) > 0 ? 3 : -3;
	clamp_scroll();
	redraw();
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button, .axis = ptr_axis,
	.frame = ptr_frame, .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete,
};

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) {
		G.pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(G.pointer, &ptr_listener, NULL);
	}
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) {
		G.keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL);
	}
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

/* ---------- windows list (foreign toplevel) ---------- */

static void h_title(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *t) { (void)h; snprintf(((struct win *)d)->title, sizeof ((struct win *)d)->title, "%s", t); }
static void h_app_id(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *t) {
	(void)d; for (int i = 0; i < MAX_WINS; i++) if (wins[i].used && wins[i].h == h) snprintf(wins[i].app_id, sizeof wins[i].app_id, "%s", t ? t : "");
}
static void h_output(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) { (void)d; (void)h; (void)o; }
static void h_state(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *st) {
	(void)h;
	struct win *w = d;
	w->active = w->minimized = false;
	uint32_t *s;
	wl_array_for_each(s, st) {
		if (*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED) w->active = true;
		if (*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED) w->minimized = true;
	}
}
static void h_done(void *d, struct zwlr_foreign_toplevel_handle_v1 *h) { (void)h; ((struct win *)d)->done = true; if (tab == TAB_APPS) redraw(); }
static void h_closed(void *d, struct zwlr_foreign_toplevel_handle_v1 *h) {
	struct win *w = d;
	if ((int)(w - wins) == sel_win) sel_win = -1;
	w->used = false;
	zwlr_foreign_toplevel_handle_v1_destroy(h);
	if (tab == TAB_APPS) redraw();
}
static void h_parent(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct zwlr_foreign_toplevel_handle_v1 *p) { (void)d; (void)h; (void)p; }
static const struct zwlr_foreign_toplevel_handle_v1_listener handle_listener = {
	.title = h_title, .app_id = h_app_id, .output_enter = h_output, .output_leave = h_output,
	.state = h_state, .done = h_done, .closed = h_closed, .parent = h_parent,
};
static void mgr_toplevel(void *d, struct zwlr_foreign_toplevel_manager_v1 *m, struct zwlr_foreign_toplevel_handle_v1 *h) {
	(void)d; (void)m;
	for (int i = 0; i < MAX_WINS; i++)
		if (!wins[i].used) {
			memset(&wins[i], 0, sizeof wins[i]);
			wins[i].used = true; wins[i].h = h;
			zwlr_foreign_toplevel_handle_v1_add_listener(h, &handle_listener, &wins[i]);
			return;
		}
	zwlr_foreign_toplevel_handle_v1_destroy(h);
}
static void mgr_finished(void *d, struct zwlr_foreign_toplevel_manager_v1 *m) { (void)d; (void)m; }
static const struct zwlr_foreign_toplevel_manager_v1_listener mgr_listener = { mgr_toplevel, mgr_finished };

/* ---------- window plumbing ---------- */

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
	(void)d;
	xdg_surface_ack_configure(xs, serial);
	G.configured = true;
	redraw();
}
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states) {
	(void)d; (void)t; (void)states;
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
	else if (!strcmp(iface, wl_seat_interface.name)) {
		G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5);
		wl_seat_add_listener(G.seat, &seat_listener, NULL);
	} else if (!strcmp(iface, zwlr_foreign_toplevel_manager_v1_interface.name)) {
		G.mgr = wl_registry_bind(r, name, &zwlr_foreign_toplevel_manager_v1_interface, ver < 3 ? ver : 3);
		zwlr_foreign_toplevel_manager_v1_add_listener(G.mgr, &mgr_listener, NULL);
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static void refresh(void) {
	read_stats();
	scan_procs();
	if (kill_armed) { bool found = false; for (int i = 0; i < n_procs; i++) if (procs[i].pid == sel_pid) found = true; if (!found) kill_armed = false; }
	redraw();
}

int main(void) {
	ui_init();
	ui_dark_text(true);                             /* Task Manager follows the dark mode: its dark text is drawn light */
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN);
	if (ncpu < 1) ncpu = 1;

	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);
	aot_file(false); if (opt_aot) aot_send();

	read_stats();
	scan_procs();

	G.surface = wl_compositor_create_surface(G.compositor);
	G.xsurf = xdg_wm_base_get_xdg_surface(G.wm, G.surface);
	xdg_surface_add_listener(G.xsurf, &xs_listener, NULL);
	G.top = xdg_surface_get_toplevel(G.xsurf);
	xdg_toplevel_add_listener(G.top, &top_listener, NULL);
	xdg_toplevel_set_title(G.top, "Wayhorn Task Manager");
	xdg_toplevel_set_app_id(G.top, "wayhorn-taskmgr");
	xdg_toplevel_set_min_size(G.top, 400, 424);
	wl_surface_commit(G.surface);

	G.running = true;
	uint64_t next = now_ms() + 1000;
	while (G.running) {
		wl_display_flush(G.display);
		if (!wl_loop_prepare(G.display)) break;
		int wait = (int)(next - now_ms());
		if (wait < 0) wait = 0;
		struct pollfd pfd = { wl_display_get_fd(G.display), POLLIN, 0 };
		if (poll(&pfd, 1, wait) > 0 && (pfd.revents & POLLIN)) {
			if (wl_display_read_events(G.display) < 0) break;
		} else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		if (now_ms() >= next) { next = now_ms() + (speed == 0 ? 500 : speed == 2 ? 4000 : 1000); if (speed != 3) refresh(); }
		hung_check();
		while (waitpid(-1, NULL, WNOHANG) > 0) {}             /* the not-responding helpers */
	}
	return 0;
}
