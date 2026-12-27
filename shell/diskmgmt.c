/* wayhorn-diskmgmt: Disk Management (diskmgmt.msc) as Vista's MMC snap-in shows it (the volume list, the disks with their coloured
 * bars, the legend, the New Simple Volume wizard, the Shrink, Format and Initialize boxes), measured on the real one in the VM, with
 * wording from dmdskres.dll. What Vista's cannot do comes from GParted: every change is put in a queue that is shown
 * at the bottom and can be undone; nothing is written until Apply; Resize/Move has a bar to drag; Linux's file systems.
 *
 * The program itself has no rights. Reading needs none (lsblk); the first thing that does (Apply, or asking how far a volume can
 * shrink) starts this same program through pkexec as `--helper`, which carries out single checked operations (diskops.h).
 *
 * Tests: WAYHORN_DISKMGMT_HELPER="command" talks to that instead of pkexec, and shows the disks it lists (the test machine's);
 * WAYHORN_DISKMGMT_DRYRUN=1 makes a helper only say what it would run. */
#define _GNU_SOURCE
#include <cairo.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <xkbcommon/xkbcommon.h>

#include "diskops.h"
#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

static double now_ms_d(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }

/* ---------- the disks, and the queue of changes ---------- */
static struct model real_m, cur;                         /* as they are; as they will be after the queue */
struct op { char verb[12], disk[64], text[256]; ll start, size, a, b; char kind[12], fs[32], label[128], au[16], type[64]; ll es, ez; bool quick; };
#define MAXOPS 64
static struct op ops[MAXOPS]; static int n_ops;
static struct part *part_at(struct disk *d, ll start, ll size) { for (int i = 0; i < d->np; i++) if (d->p[i].start == start && d->p[i].size == size) return &d->p[i]; return NULL; }
static void add_part(struct disk *d, int kind, ll start, ll size, const char *fs, const char *label) {
	static int serial; if (d->np == MAXP) return;
	struct part *p = &d->p[d->np++]; memset(p, 0, sizeof *p); p->kind = kind; p->start = start; p->size = size; p->pending = true; p->avail = p->fssize = -1;
	snprintf(p->name, sizeof p->name, "new #%d", ++serial); snprintf(p->fs, sizeof p->fs, "%s", fs); snprintf(p->label, sizeof p->label, "%s", label);
	qsort(d->p, d->np, sizeof *d->p, part_cmp);
}
static void apply_op(struct model *m, const struct op *o) {          /* on the picture, not on the disk */
	struct disk *d = find_disk(m, o->disk); if (!d) return;
	if (!strcmp(o->verb, "mktable")) { snprintf(d->pt, sizeof d->pt, "%s", o->type); d->np = 0; return; }
	if (!strcmp(o->verb, "create")) {
		if (!strcmp(o->kind, "newext")) add_part(d, K_EXTENDED, o->es, o->ez, "", "");
		add_part(d, !strcmp(o->kind, "extended") ? K_EXTENDED : !strcmp(o->kind, "primary") ? K_PRIMARY : K_LOGICAL, o->start, o->size, o->fs, o->label); return;
	}
	struct part *p = part_at(d, o->start, o->size); if (!p) return;
	if (!strcmp(o->verb, "delete")) { *p = d->p[--d->np]; qsort(d->p, d->np, sizeof *d->p, part_cmp); }
	else if (!strcmp(o->verb, "change")) { p->start = o->a; p->size = o->b; if (p->avail >= 0) { p->avail += (o->b - o->size) * 512; p->fssize += (o->b - o->size) * 512; if (p->avail < 0) p->avail = 0; } qsort(d->p, d->np, sizeof *d->p, part_cmp); }
	else if (!strcmp(o->verb, "format")) { snprintf(p->fs, sizeof p->fs, "%s", o->fs); snprintf(p->label, sizeof p->label, "%s", o->label); p->pending = true; p->avail = p->fssize = -1; }
	else if (!strcmp(o->verb, "label")) snprintf(p->label, sizeof p->label, "%s", o->label);
	else if (!strcmp(o->verb, "type")) { snprintf(p->type, sizeof p->type, "%s", o->type); p->tname[0] = 0; }
	else if (!strcmp(o->verb, "active")) for (int i = 0; i < d->np; i++) d->p[i].active = &d->p[i] == p;
}
static void rebuild(void) { cur = real_m; for (int i = 0; i < n_ops; i++) apply_op(&cur, &ops[i]); }
static void op_request(const struct op *o, char *out, size_t n) {     /* the helper's line for it */
	int k = snprintf(out, n, "%s\t%s\t%lld\t%lld", o->verb, o->disk, o->start, o->size); if (k < 0 || (size_t)k >= n) return;
	char *t = out + k; n -= (size_t)k; const char *v = o->verb;
	if (!strcmp(v, "mktable") || !strcmp(v, "type")) snprintf(t, n, "\t%s", o->type);
	else if (!strcmp(v, "create")) snprintf(t, n, "\t%s\t%lld\t%lld\t%s\t%s\t%s\t%d", o->kind, o->es, o->ez, o->fs, o->label, o->au, o->quick);
	else if (!strcmp(v, "change")) snprintf(t, n, "\t%lld\t%lld", o->a, o->b);
	else if (!strcmp(v, "format")) snprintf(t, n, "\t%s\t%s\t%s\t%d", o->fs, o->label, o->au, o->quick);
	else if (!strcmp(v, "label")) snprintf(t, n, "\t%s", o->label);
}
static bool op_erases(const struct op *o) { return !strcmp(o->verb, "mktable") || !strcmp(o->verb, "delete") || !strcmp(o->verb, "format"); }
static const char *size_str(ll sectors, char *b, size_t n) {
	double g = sectors / 2097152.0;
	if (g >= 1024) snprintf(b, n, "%.2f TB", g / 1024); else if (g >= 1) snprintf(b, n, "%.2f GB", g); else snprintf(b, n, "%lld MB", sectors / MIB);
	return b;
}
static const char *vol_name(const struct part *p, char *b, size_t n) {
	if (p->label[0]) snprintf(b, n, "%s (%s)", p->label, p->name); else snprintf(b, n, "(%s)", p->name);
	return b;
}
static const char *vol_status(const struct disk *d, const struct part *p, char *b, size_t n) {
	size_t k = (size_t)snprintf(b, n, "%s (", p->pending ? "Pending" : "Healthy");
#define ADD(...) do { if (k < n) k += (size_t)snprintf(b + k, n - k, __VA_ARGS__); } while (0)
	if (!strcmp(p->mount, "/")) ADD("Boot, "); else if (!strcmp(p->mount, "/boot") || !strcmp(p->mount, "/efi") || !strcmp(p->mount, "/boot/efi")) ADD("System, "); else if (!strcmp(p->mount, "[SWAP]")) ADD("Page File, ");
	if (p->active) ADD("Active, ");
	if (!strcmp(d->pt, "gpt") && !strcasecmp(p->type, T_ESP)) ADD("EFI System Partition)");
	else ADD("%s)", p->kind == K_LOGICAL ? "Logical Drive" : p->kind == K_EXTENDED ? "Extended Partition" : p->kind == K_WHOLE ? "Whole Disk" : "Primary Partition");
#undef ADD
	return b;
}

/* ---------- the helper, and the work done through it (in a thread: the password box may stay open a while) ---------- */
static pid_t hp_pid; static FILE *hp_in, *hp_out;
static bool helper_start(void) {
	if (hp_in) return true;
	int a[2], b[2]; if (pipe2(a, O_CLOEXEC) || pipe2(b, O_CLOEXEC)) return false;
	char self[1024]; ssize_t k = readlink("/proc/self/exe", self, sizeof self - 1); if (k <= 0) return false; self[k] = 0;
	const char *t = getenv("WAYHORN_DISKMGMT_HELPER"); pid_t p = fork();
	if (p == 0) {
		dup2(a[0], 0); dup2(b[1], 1);
		if (t) execl("/bin/sh", "sh", "-c", t, (char *)NULL); else execlp("pkexec", "pkexec", self, "--helper", (char *)NULL);
		_exit(127);
	}
	close(a[0]); close(b[1]); if (p < 0) { close(a[1]); close(b[0]); return false; }
	FILE *in = fdopen(a[1], "w"), *out = fdopen(b[0], "r"); char r[64];
	fprintf(in, "hello\n"); fflush(in);
	if (!fgets(r, sizeof r, out) || strncmp(r, "ok", 2)) { fclose(in); fclose(out); waitpid(p, NULL, 0); return false; }
	hp_pid = p; hp_in = in; hp_out = out; return true;
}
enum { J_NONE, J_APPLY, J_MIN, J_SCAN, J_MOUNT };
#define LOGN 400
static struct {
	pthread_mutex_t mu; int kind, at, pct; bool done, ok, stop, denied; ll min; char err[2300], arg[300], arg2[300]; struct model m;
	char log[LOGN][300]; int nlog; double t0;
} J = { .mu = PTHREAD_MUTEX_INITIALIZER };
static void job_log(const char *t) { pthread_mutex_lock(&J.mu); if (J.nlog == LOGN) { memmove(J.log[0], J.log[1], sizeof J.log[0] * (LOGN - 1)); J.nlog--; } snprintf(J.log[J.nlog++], sizeof J.log[0], "%s", t); pthread_mutex_unlock(&J.mu); }
static bool ask_helper(const char *req, struct model *into) {         /* one request; true for ok, else J.err */
	char l[2600]; fprintf(hp_in, "%s\n", req); fflush(hp_in);
	while (fgets(l, sizeof l, hp_out)) {
		l[strcspn(l, "\r\n")] = 0;
		if (!strcmp(l, "ok")) return true;
		if (!strncmp(l, "err ", 4)) { snprintf(J.err, sizeof J.err, "%.2200s", l + 4); return false; }
		if (!strncmp(l, "log ", 4)) job_log(l + 4); else if (!strncmp(l, "pct ", 4)) J.pct = atoi(l + 4); else if (!strncmp(l, "min ", 4)) J.min = atoll(l + 4);
		else if (into) scan_line(into, l);
	}
	snprintf(J.err, sizeof J.err, "The part of Disk Management that runs as administrator has stopped."); fclose(hp_in); fclose(hp_out); hp_in = hp_out = NULL; if (hp_pid > 0) waitpid(hp_pid, NULL, 0); return false;
}
static bool via_helper;                                  /* the list comes from the helper: no udev here, or a test */
static bool load(struct model *m) {
	if (via_helper) { memset(m, 0, sizeof *m); return hp_in && ask_helper("list", m); }
	return scan(m);
}
static void *job_thread(void *x) {
	(void)x; bool ok = true;
	if ((J.kind == J_APPLY || J.kind == J_MIN) && !helper_start()) { J.denied = true; ok = false; }
	else if (J.kind == J_APPLY) {
		ask_helper("begin", NULL);
		for (int i = 0; ok && i < n_ops && !J.stop; i++) { char r[900]; J.at = i; J.pct = -1; op_request(&ops[i], r, sizeof r); job_log(ops[i].text); ok = ask_helper(r, NULL); if (ok) J.at = i + 1; }
		char keep[sizeof J.err]; memcpy(keep, J.err, sizeof keep); if (hp_in) ask_helper("end", NULL); memcpy(J.err, keep, sizeof keep);
	} else if (J.kind == J_MIN) ok = ask_helper(J.arg, NULL);
	else if (J.kind == J_MOUNT) { char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", J.arg2); char *av[] = { "udisksctl", J.arg, "-b", dev, NULL }; ok = run_in(NULL, J.err, sizeof J.err, av) == 0; }
	if (!J.denied && J.kind != J_MIN) { char keep[sizeof J.err]; memcpy(keep, J.err, sizeof keep); if (!load(&J.m)) J.m = real_m; memcpy(J.err, keep, sizeof keep); }
	J.ok = ok; __sync_synchronize(); J.done = true; return NULL;
}
static bool job_start(int kind) {
	if (J.kind) return false;
	J.kind = kind; J.done = J.ok = J.stop = J.denied = false; J.at = 0; J.pct = -1; J.min = -1; J.err[0] = 0; J.nlog = 0; J.t0 = now_ms_d();
	pthread_t t; if (pthread_create(&t, NULL, job_thread, NULL)) { J.kind = J_NONE; return false; } pthread_detach(t); return true;
}

/* ---------- windows ---------- */
struct hit { double x, y, w, h; int id; };
struct win { struct wl_surface *s; struct xdg_surface *xs; struct xdg_toplevel *top; int w, h; bool configured, open, fixed; void (*draw)(cairo_t *); struct hit hits[200]; int n; };
static struct {
	struct wl_display *display; struct wl_compositor *compositor; struct wl_shm *shm; struct wl_seat *seat;
	struct wl_pointer *pointer; struct wl_keyboard *keyboard; struct xdg_wm_base *wm; bool running;
} G;
static struct win M, D, X;                               /* the console, a dialog, a message over either */
static struct win *cw;                                   /* the window being drawn */
static struct wl_surface *ptr_surf;
static double px = -1, py = -1; static bool mouse_down; static int hover = -1, press = -1; static uint32_t last_serial;
static cairo_surface_t *ic_mmc[19], *ic_mmc_g[19], *ic_task[6], *ic_task_g[6], *ic_obj[13], *ic_app, *ic_wizard;
struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) { struct buf *bf = data; wl_buffer_destroy(b); munmap(bf->data, bf->size); free(bf); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };
static void paint(struct win *w) {
	if (!w->open || !w->configured || w->w <= 0 || w->h <= 0) return;
	int stride = w->w * 4; size_t size = (size_t)stride * w->h;
	int fd = memfd_create("wayhorn-diskmgmt", MFD_CLOEXEC);
	if (fd < 0) return;
	if (ftruncate(fd, size) < 0) { close(fd); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); if (data == MAP_FAILED) { close(fd); return; }
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w->w, w->h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buffer_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w->w, w->h, stride);
	cairo_t *cr = cairo_create(cs); cw = w; w->n = 0; w->draw(cr); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(w->s, wb, 0, 0); wl_surface_damage_buffer(w->s, 0, 0, w->w, w->h); wl_surface_commit(w->s);
}
static void redraw(void) { paint(&M); paint(&D); paint(&X); }
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { struct win *w = d; xdg_surface_ack_configure(xs, serial); w->configured = true; paint(w); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) {
	(void)t; (void)s; struct win *wn = d;
	if (!wn->fixed && w > 0 && h > 0) { wn->w = w < 420 ? 420 : w; wn->h = h < 330 ? 330 : h; }
}
static void win_close(struct win *w) { if (!w->open) return; if (ptr_surf == w->s) ptr_surf = NULL; xdg_toplevel_destroy(w->top); xdg_surface_destroy(w->xs); wl_surface_destroy(w->s); w->open = w->configured = false; w->s = NULL; hover = press = -1; }
static void close_request(struct win *w);
static void top_close(void *d, struct xdg_toplevel *t) { (void)t; close_request(d); redraw(); }
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };
static void win_open(struct win *w, void (*draw)(cairo_t *), const char *title, int width, int height, bool fixed, struct win *parent) {
	win_close(w); w->w = width; w->h = height; w->fixed = fixed; w->open = true; w->draw = draw;
	w->s = wl_compositor_create_surface(G.compositor);
	w->xs = xdg_wm_base_get_xdg_surface(G.wm, w->s); xdg_surface_add_listener(w->xs, &xs_listener, w);
	w->top = xdg_surface_get_toplevel(w->xs); xdg_toplevel_add_listener(w->top, &top_listener, w);
	xdg_toplevel_set_title(w->top, title); xdg_toplevel_set_app_id(w->top, "wayhorn-diskmgmt");
	if (fixed) { xdg_toplevel_set_min_size(w->top, width, height); xdg_toplevel_set_max_size(w->top, width, height); } else xdg_toplevel_set_min_size(w->top, 420, 330);
	if (parent && parent->open) xdg_toplevel_set_parent(w->top, parent->top);
	wl_surface_commit(w->s);
}

/* ---------- drawing helpers ---------- */
static bool in_box(double x, double y, double w, double h) { return ptr_surf == cw->s && px >= x && px < x + w && py >= y && py < y + h; }
static void hit(double x, double y, double w, double h, int id) { if (cw->n < 200) cw->hits[cw->n++] = (struct hit){ x, y, w, h, id }; }
static int hit_at(struct win *w) { for (int i = w->n - 1; i >= 0; i--) { struct hit *h = &w->hits[i]; if (px >= h->x && px < h->x + h->w && py >= h->y && py < h->y + h->h) return h->id; } return -1; }
static struct win *win_of(struct wl_surface *s) { return !s ? NULL : X.open && s == X.s ? &X : D.open && s == D.s ? &D : s == M.s ? &M : NULL; }
static void text(cairo_t *cr, const char *t, double x, double y, double w, int align) { ui_text(cr, ui_font, t, x, y, w, align, 0, 0, 0, 1, false); }
static void bold(cairo_t *cr, const char *t, double x, double y, double w) { ui_text(cr, ui_font_bold, t, x, y, w, 0, 0, 0, 0, 1, false); }
static void textc(cairo_t *cr, const char *t, double x, double y, double w, int align, double g) { ui_text(cr, ui_font, t, x, y, w, align, g, g, g, 1, false); }
static void icon(cairo_t *cr, cairo_surface_t *s, double x, double y) { if (s) { cairo_set_source_surface(cr, s, x, y); cairo_paint(cr); } }
static void fill(cairo_t *cr, double x, double y, double w, double h, double r, double g, double b) { cairo_set_source_rgb(cr, r, g, b); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); }
static cairo_surface_t *greyed(cairo_surface_t *s) {      /* a disabled toolbar picture: its luminance, faded, its own alpha kept */
	if (!s) return NULL; int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
	cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); cairo_t *c = cairo_create(o); cairo_set_source_surface(c, s, 0, 0); cairo_paint(c); cairo_destroy(c);
	cairo_surface_flush(o); unsigned char *d = cairo_image_surface_get_data(o); int st = cairo_image_surface_get_stride(o);
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		uint32_t *px = (uint32_t *)(d + y * st) + x; unsigned a = *px >> 24; if (!a) continue;
		unsigned r = (*px >> 16) & 255, g = (*px >> 8) & 255, b = *px & 255, l = (r * 30 + g * 59 + b * 11) / 100;
		unsigned na = a * 55 / 100, nl = (l + 255 * a / 255 * 0 + 60 * a / 255) * na / (a ? a : 1); if (nl > na) nl = na;   /* premultiplied */
		*px = (na << 24) | (nl << 16) | (nl << 8) | nl;
	}
	cairo_surface_mark_dirty(o); return o;
}
static int wrap(cairo_t *cr, const char *font, const char *t, double x, double y, double w, double lh, int maxl, double r, double g, double b) {
	char buf[2048]; snprintf(buf, sizeof buf, "%s", t); int lines = 0; char line[1024] = ""; char *sv = NULL;
	for (char *wd = strtok_r(buf, " \n", &sv); wd && lines < maxl; wd = strtok_r(NULL, " \n", &sv)) {
		char tryl[1100]; snprintf(tryl, sizeof tryl, "%s%s%s", line, line[0] ? " " : "", wd);
		if (line[0] && ui_text_width(font, tryl) > w) { ui_text(cr, font, line, x, y + lh * lines++, w, 0, r, g, b, 1, false); snprintf(line, sizeof line, "%s", wd); }
		else snprintf(line, sizeof line, "%s", tryl);
	}
	if (line[0] && lines < maxl) ui_text(cr, font, line, x, y + lh * lines++, w, 0, r, g, b, 1, false);
	return lines;
}
static void button(cairo_t *cr, int id, const char *label, double x, double y, double w, bool def, bool en) {
	bool hot = en && in_box(x, y, w, 23); char b[64]; ui_strip_mn(label, b, sizeof b);
	ui_button_frame(cr, x, y, w, 23, ui_button_state(en, hot, hot && press == id && mouse_down, def));
	textc(cr, b, x, y + 4, w, 1, en ? 0 : 0.55); if (en) hit(x, y, w, 23, id);
}
static void rule(cairo_t *cr, double x, double y, double w) { fill(cr, x, y, w, 1, 0.63, 0.63, 0.63); fill(cr, x, y + 1, w, 1, 1, 1, 1); }
static void spawn_cmd(const char *const av[]) {
	pid_t p = fork();
	if (p == 0) { setsid(); if (fork()) _exit(0); int fd = open("/dev/null", O_RDWR); if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); } execvp(av[0], (char *const *)av); _exit(127); }
	if (p > 0) waitpid(p, NULL, 0);
}

/* ---------- the console (measured: the menu 20, the toolbar to 49, the header 53..72, rows of 17, a disk 82 tall, its label 104
 * wide, the bar 13, the legend 22 and the status bar 22) ---------- */
enum { H_MENU0 = 1, H_TB0 = 10, H_SPLIT = 40, H_PEND_APPLY, H_PEND_UNDO, H_PEND_CLEAR, H_LSCROLL, H_GSCROLL, H_COL0 = 60, H_DISK0 = 100, H_ROW0 = 1000, H_SEG0 = 5000,
       H_D0 = 200, H_OK = 200, H_CANCEL, H_NEXT, H_BACK, H_YES, H_NO, H_STOP, H_QUICK, H_X_OK, H_X_YES, H_X_NO, H_BAR_L, H_BAR_R, H_BAR_M, H_F0 = 230, H_COMBO0 = 240, H_ITEM0 = 250, H_RADIO0 = 280 };
#define MENU_H 20
#define TB_Y 21
#define BODY_Y 51
#define COLH 20
#define ROW 17
#define DISK_H 82
#define LABEL_W 104
#define LEGEND_H 22
#define STATUS_H 22
static const char *menus[4] = { "&File", "&Action", "&View", "&Help" };
static double menu_x[5];
#define NCOL 10
static const char *cols[NCOL] = { "Volume", "Layout", "Type", "File System", "Status", "Capacity", "Free Space", "% Free", "Device", "Mounted At" };
static double col_w[NCOL] = { 150, 62, 60, 86, 220, 82, 82, 60, 86, 140 };
static struct { int d; ll start; bool free, disk; } sel = { .d = -1 };
static int list_top, graph_top, split_y = 210, menu_open = -1; static bool show_list = true, show_graph = true; static char status_text[256];
struct tbtn { int x, img, act, sep_after; };             /* img < 100: mmc.exe's strip; from 100 the snap-in's own */
enum { A_NONE, A_EXIT, A_REFRESH, A_HELP, A_ABOUT, A_OPEN, A_ACTIVE, A_LABEL, A_TYPE, A_FORMAT, A_RESIZE, A_EXTEND, A_SHRINK, A_DELETE, A_MOUNT, A_UNMOUNT, A_CHECK, A_PROPS,
       A_NEW, A_NEWEXT, A_INIT, A_GPT, A_MBR, A_APPLY, A_UNDO, A_CLEAR, A_VIEW_BOTH, A_VIEW_LIST, A_VIEW_GRAPH };
static const struct tbtn tb[] = { { 5, 0, A_NONE, 0 }, { 28, 1, A_NONE, 1 }, { 59, 13, A_HELP, 1 }, { 90, 100, A_REFRESH, 0 }, { 113, 101, A_DELETE, 0 }, { 136, 102, A_PROPS, 0 }, { 159, 103, A_OPEN, 0 }, { 182, 104, A_RESIZE, 1 }, { 213, 200, A_UNDO, 0 }, { 236, 201, A_APPLY, 0 } };
#define NTB ((int)(sizeof tb / sizeof *tb))
static struct disk *sel_disk(void) { return sel.d >= 0 && sel.d < cur.nd ? &cur.d[sel.d] : NULL; }
static struct part *sel_part(void) { struct disk *d = sel_disk(); if (!d || sel.free || sel.disk) return NULL; for (int i = 0; i < d->np; i++) if (d->p[i].start == sel.start) { if (d->p[i].kind == K_EXTENDED) for (int k = 0; k < d->np; k++) if (k != i && d->p[k].start == sel.start) return &d->p[k]; return &d->p[i]; } return NULL; }
static bool sel_free(struct seg *out) { struct disk *d = sel_disk(); if (!d || !sel.free) return false; struct seg s[160]; int n = segments(d, s, 160); for (int i = 0; i < n; i++) if (s[i].free && s[i].start == sel.start) { *out = s[i]; return true; } return false; }
static ll free_after(struct disk *d, struct part *p, ll *before) {     /* the unallocated space right after (and before) a partition */
	struct seg s[160]; int n = segments(d, s, 160); ll a = 0; if (before) *before = 0;
	for (int i = 0; i < n; i++) if (s[i].free && s[i].in_ext == (p->kind == K_LOGICAL)) {
		if (s[i].start >= p->start + p->size && s[i].start - (p->start + p->size) < MIB) a = s[i].start + s[i].size - (p->start + p->size);
		if (before && s[i].start + s[i].size <= p->start && p->start - (s[i].start + s[i].size) < MIB) *before = p->start - s[i].start;
	}
	return a;
}
static const struct part *real_part(const struct part *p) { for (int i = 0; i < real_m.nd; i++) for (int k = 0; k < real_m.d[i].np; k++) if (!strcmp(real_m.d[i].p[k].name, p->name)) return &real_m.d[i].p[k]; return NULL; }
static bool online_fs(const struct part *p) { return p->mount[0] && (!strncmp(p->fs, "ext", 3) || !strcmp(p->fs, "xfs") || !strcmp(p->fs, "btrfs")); }
static bool writable(const struct disk *d) { return d && !d->rom && !d->ro && d->media; }
static bool table_ok(const struct disk *d) { return !strcmp(d->pt, "gpt") || !strcmp(d->pt, "dos"); }
static bool can(int a) {
	struct disk *d = sel_disk(); struct part *p = sel_part(); struct seg f; const bool idle = !J.kind, w = idle && writable(d), pw = w && p && (p->kind == K_WHOLE || table_ok(d)), out = pw && !p->used && p->kind != K_EXTENDED;
	switch (a) {
	case A_NONE: return false;
	case A_REFRESH: return idle;
	case A_APPLY: case A_UNDO: case A_CLEAR: return idle && n_ops > 0;
	case A_OPEN: return p && (p->mount[0] == '/' || (idle && !n_ops && !p->pending && !p->used && fs_of(p->fs) && strcmp(p->fs, "swap")));
	case A_ACTIVE: return pw && !strcmp(d->pt, "dos") && p->kind == K_PRIMARY && !p->active;
	case A_LABEL: return pw && fs_of(p->fs) && (out || !strncmp(p->fs, "ext", 3));
	case A_TYPE: return pw && p->kind != K_WHOLE && p->kind != K_EXTENDED;
	case A_FORMAT: return out;
	case A_CHECK: return out && fs_of(p->fs) && strcmp(p->fs, "swap");
	case A_EXTEND: return pw && p->kind <= K_LOGICAL && p->kind != K_EXTENDED && (out || online_fs(p)) && fs_can(p->fs, true) && free_after(d, p, NULL) >= MIB;
	case A_SHRINK: return out && p->kind != K_WHOLE && fs_can(p->fs, false) && p->size > 2 * MIB;
	case A_RESIZE: { ll b = 0; return (can(A_EXTEND) || can(A_SHRINK)) || (out && p->kind == K_PRIMARY && (free_after(d, p, &b) >= MIB || b >= MIB)); }
	case A_DELETE: if (!pw || p->kind == K_WHOLE || p->used) return false; if (p->kind == K_EXTENDED) for (int i = 0; i < d->np; i++) if (d->p[i].kind == K_LOGICAL) return false; return true;
	case A_MOUNT: return idle && !n_ops && p && !p->pending && !p->used && fs_of(p->fs) && strcmp(p->fs, "swap");
	case A_UNMOUNT: return idle && !n_ops && p && p->mount[0] == '/' && strcmp(p->mount, "/");
	case A_PROPS: return p || (sel.disk && d);
	case A_NEW: return w && sel_free(&f);
	case A_NEWEXT: if (!w || strcmp(d->pt, "dos") || !sel_free(&f) || f.in_ext) return false; { int n = 0; for (int i = 0; i < d->np; i++) { if (d->p[i].kind == K_EXTENDED) return false; n += d->p[i].kind == K_PRIMARY; } return n < 4; }
	case A_INIT: return w && sel.disk && !d->pt[0];
	case A_GPT: case A_MBR: if (!w || !sel.disk || !d->pt[0]) return false; for (int i = 0; i < d->np; i++) if (d->p[i].used) return false; return strcmp(d->pt, a == A_GPT ? "gpt" : "dos") || d->np;
	default: return true;
	}
}
static double graph_y(void) { return show_list ? (show_graph ? split_y + 4 : M.h) : BODY_Y; }
static int pend_rows(void) { return n_ops > 4 ? 4 : n_ops; }
static double pend_h(void) { return n_ops ? 27 + pend_rows() * ROW : 0; }
static double graph_bottom(void) { return M.h - STATUS_H - LEGEND_H - pend_h(); }
static double list_bottom(void) { return show_graph ? split_y - 2 : graph_bottom(); }
static int list_rows(void) { int n = 0; for (int i = 0; i < cur.nd; i++) for (int k = 0; k < cur.d[i].np; k++) n += cur.d[i].p[k].kind != K_EXTENDED; return n; }
static void clamp_scroll(void) {
	if (split_y > graph_bottom() - 60) split_y = (int)graph_bottom() - 60; if (split_y < BODY_Y + 60) split_y = BODY_Y + 60;
	int nv = (int)((list_bottom() - BODY_Y - COLH - 4) / ROW), mx = list_rows() - nv; if (list_top > mx) list_top = mx; if (list_top < 0) list_top = 0;
	mx = cur.nd * DISK_H + 6 - (int)(graph_bottom() - graph_y()); if (graph_top > mx) graph_top = mx; if (graph_top < 0) graph_top = 0;
}
static void kind_rgb(const struct disk *d, const struct seg *s, double c[3]) {
	const struct part *p = s->p >= 0 ? &d->p[s->p] : NULL;
	double v[3] = { 0, 0, 0 }; if (s->free) { if (s->in_ext) { v[0] = 0; v[1] = 1; } } else if (p->kind == K_LOGICAL) { v[1] = 0.5; v[2] = 1; } else if (p->kind == K_EXTENDED) v[1] = 0.5; else v[2] = 0.5;
	memcpy(c, v, sizeof v);
}
static void draw_seg(cairo_t *cr, struct disk *d, struct seg *s, double x, double y, double w, double h, bool on, int id) {
	double c[3]; kind_rgb(d, s, c); const struct part *p = s->p >= 0 ? &d->p[s->p] : NULL;
	fill(cr, x, y, w, 13, c[0], c[1], c[2]);
	if (s->free && ui_dark()) { cairo_set_source_rgb(cr, 0.45, 0.45, 0.47); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, 12); cairo_stroke(cr); }   /* black on a dark page */
	fill(cr, x, y + 13, w, h - 13, 0.627, 0.627, 0.627);
	const double e = on ? 4 : 1; if (on) fill(cr, x, y + 14, w, h - 14, 0.737, 0.737, 0.737);
	double ix = x + e, iy = y + 13 + e, iw = w - 2 * e, ih = h - 13 - 2 * e; if (iw < 1) iw = 1;
	if (on) fill(cr, ix - 1, iy - 1, iw + 2, ih + 2, 0.627, 0.627, 0.627);
	fill(cr, ix, iy, iw, ih, 1, 1, 1);
	cairo_save(cr); cairo_rectangle(cr, ix, iy, iw, ih); cairo_clip(cr);
	char a[220], b[80], t[200], z[32];
	if (p) { vol_name(p, a, sizeof a); snprintf(b, sizeof b, "%s %s", size_str(p->size, z, sizeof z), p->fs[0] ? fs_name(p->fs) : "RAW"); vol_status(d, p, t, sizeof t); }
	else { a[0] = 0; size_str(s->size, b, sizeof b); snprintf(t, sizeof t, "%s", s->in_ext ? "Free space" : "Unallocated"); }
	if (on) {                                            /* the hatching of the selection, clear of the words */
		cairo_set_source_rgb(cr, 0.627, 0.627, 0.627); cairo_set_line_width(cr, 1); for (double q = -ih; q < iw; q += 8) { cairo_move_to(cr, ix + q, iy + ih); cairo_line_to(cr, ix + q + ih, iy); } cairo_stroke(cr);
		double tw[3] = { a[0] ? ui_text_width(ui_font_bold, a) + 8 : 0, ui_text_width(ui_font, b) + 4, ui_text_width(ui_font, t) + 4 };
		for (int i = 0; i < 3; i++) if (tw[i]) fill(cr, ix + (i ? 1 : 5), iy + 2 + i * 15, fmin(tw[i], iw - 2), 15, 1, 1, 1);
	}
	if (iw > 14) { bold(cr, a, ix + 8, iy + 2, iw - 10); text(cr, b, ix + 3, iy + 17, iw - 5, 0); text(cr, t, ix + 3, iy + 32, iw - 5, 0); }
	cairo_restore(cr); hit(x, y, w, h, id);
}
static void seg_widths(const struct seg *s, int n, double total, double *w, double gap) {     /* Vista's "according to capacity, using logarithmic scaling" */
	double sum = 0, v[160]; for (int i = 0; i < n; i++) { v[i] = log2(2 + s[i].size / (double)(64 * MIB)); if (v[i] < 1.5) v[i] = 1.5; sum += v[i]; }
	double room = total - gap * (n - 1); for (int i = 0; i < n; i++) w[i] = floor(room * v[i] / sum); double used = 0; for (int i = 0; i < n; i++) used += w[i]; if (n) w[n - 1] += room - used;
}
static void draw_disk(cairo_t *cr, int di, double y, double W) {
	struct disk *d = &cur.d[di]; char t[200], z[32]; const bool on = sel.disk && sel.d == di;
	fill(cr, 0, y, LABEL_W, 1, 1, 1, 1); if (on) fill(cr, 1, y + 1, LABEL_W - 2, DISK_H - 3, 0.80, 0.80, 0.80);
	fill(cr, 0, y + DISK_H - 1, W, 1, 0.627, 0.627, 0.627); fill(cr, LABEL_W + 1, y, 1, DISK_H - 1, 0.627, 0.627, 0.627);
	int nd = 0; for (int i = 0; i < di; i++) nd += cur.d[i].rom == d->rom;
	icon(cr, ic_obj[d->rom ? 2 : d->media ? 0 : 3], 11, y + 6); snprintf(t, sizeof t, "%s %d", d->rom ? "CD-ROM" : "Disk", nd); bold(cr, t, 29, y + 7, LABEL_W - 32);
	text(cr, d->rom ? "CD-ROM" : d->rm || !strcmp(d->tran, "usb") ? "Removable" : !d->pt[0] && !d->np ? "Unknown" : "Basic", 11, y + 22, LABEL_W - 14, 0);
	if (d->media) text(cr, size_str(d->size, z, sizeof z), 11, y + 37, LABEL_W - 14, 0);
	text(cr, !d->media ? "No Media" : d->ro ? "Read Only" : !d->rom && !d->pt[0] && !d->np ? "Not Initialized" : "Online", 11, y + 52, LABEL_W - 14, 0); hit(0, y, LABEL_W, DISK_H - 1, H_DISK0 + di);
	if (!d->media) return;
	struct seg s[160]; int n = segments(d, s, 160); double x0 = LABEL_W + 3, tw = W - x0 - 5, top = y + 6, h = 70, w[160];
	if (!n) return;
	struct seg outer[160]; int oi[160], no = 0; for (int i = 0; i < n; i++) if (!s[i].in_ext) { oi[no] = i; outer[no++] = s[i]; }
	for (int i = 0; i < no; i++) if (outer[i].p >= 0 && d->p[outer[i].p].kind == K_EXTENDED) { int k = 0; while (oi[i] + 1 + k < n && s[oi[i] + 1 + k].in_ext) k++; if (k > 1) outer[i].size += (k - 1) * 4096 * MIB; }   /* room for what is inside */
	seg_widths(outer, no, tw, w, 2); double x = x0;
	for (int i = 0; i < no; i++) {
		struct seg *o = &s[oi[i]]; const struct part *p = o->p >= 0 ? &d->p[o->p] : NULL;
#define ON(q) (sel.d == di && !sel.disk && sel.start == (q)->start && sel.free == (q)->free)
		if (p && p->kind == K_EXTENDED) {
			int a = oi[i] + 1, k = 0; while (a + k < n && s[a + k].in_ext) k++;
			fill(cr, x, top, w[i], h, 0, 0.5, 0); hit(x, top, w[i], h, H_SEG0 + di * 200 + oi[i]);
			if (ON(o)) { cairo_set_source_rgb(cr, 0.2, 0.8, 0.2); cairo_set_line_width(cr, 2); cairo_rectangle(cr, x + 1, top + 1, w[i] - 2, h - 2); cairo_stroke(cr); }
			double iw[160], ix = x + 3; if (k) { seg_widths(s + a, k, w[i] - 6, iw, 2); for (int j = 0; j < k; j++) { draw_seg(cr, d, &s[a + j], ix, top + 3, iw[j], h - 6, ON(&s[a + j]), H_SEG0 + di * 200 + a + j); ix += iw[j] + 2; } }
		} else draw_seg(cr, d, o, x, top, w[i], h, ON(o), H_SEG0 + di * 200 + oi[i]);
		x += w[i] + 2;
	}
}
static void col_text(const struct disk *d, const struct part *p, int c, char *b, size_t n) {
	b[0] = 0; const ll cap = p->size;
	switch (c) {
	case 0: snprintf(b, n, "%s", p->label[0] ? p->label : p->name); break;
	case 1: snprintf(b, n, "Simple"); break; case 2: snprintf(b, n, "Basic"); break;
	case 3: snprintf(b, n, "%s", p->fs[0] ? fs_name(p->fs) : "RAW"); break; case 4: vol_status(d, p, b, n); break;
	case 5: size_str(cap, b, n); break; case 6: if (p->avail >= 0) size_str(p->avail / 512, b, n); break;
	case 7: if (p->avail >= 0 && p->fssize > 0) snprintf(b, n, "%lld %%", (p->avail * 100 + p->fssize / 2) / p->fssize); break;
	case 8: snprintf(b, n, "%s", p->name); break; case 9: snprintf(b, n, "%s", p->mount); break;
	}
}
static void draw_main(cairo_t *cr) {
	int W = M.w, H = M.h; clamp_scroll();
	ui_set_face(cr); cairo_paint(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, BODY_Y - 2);
	cairo_pattern_add_color_stop_rgb(g, 0, 254 / 255.0, 254 / 255.0, 1); cairo_pattern_add_color_stop_rgb(g, 0.4, 232 / 255.0, 236 / 255.0, 246 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 221 / 255.0, 227 / 255.0, 241 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, 0, W, BODY_Y - 2); cairo_fill(cr); cairo_pattern_destroy(g);
	fill(cr, 0, MENU_H, W, 1, 0.78, 0.80, 0.86); fill(cr, 0, BODY_Y - 3, W, 1, 0.78, 0.80, 0.86);
	double x = 7;
	for (int i = 0; i < 4; i++) {
		char pl[32]; int tw = ui_text_width(ui_font, ui_strip_mn(menus[i], pl, sizeof pl)); menu_x[i] = x;
		if (menu_open == i || in_box(x - 2, 1, tw + 14, MENU_H - 2)) ui_glass_hover(cr, x - 2, 1, tw + 14, MENU_H - 2, 2, menu_open == i);
		hit(x - 2, 1, tw + 14, MENU_H - 2, H_MENU0 + i); ui_text_mn(cr, ui_font, menus[i], x + 5, 2, tw + 10, 0, 0, 0, 0, 1, false); x += tw + 21;
	}
	menu_x[4] = x;
	for (int k = 0; k < NTB; k++) {
		const struct tbtn *b = &tb[k]; const bool en = can(b->act);
		if (en && in_box(b->x - 3, TB_Y + 2, 22, 22)) ui_glass_hover(cr, b->x - 3, TB_Y + 2, 22, 22, 2, 0);
		if (en) hit(b->x - 3, TB_Y + 2, 22, 22, H_TB0 + k);
		if (b->img == 200) {                               /* Undo and Apply, which Vista's has not: a bent arrow, a tick */
			double c = en ? 0 : 0.6; cairo_set_source_rgb(cr, en ? 0.13 : c, en ? 0.35 : c, en ? 0.75 : c); cairo_set_line_width(cr, 2.2); cairo_new_path(cr); cairo_arc_negative(cr, b->x + 8, TB_Y + 14, 5, 0.35 * M_PI, 1.05 * M_PI); cairo_stroke(cr);
			cairo_move_to(cr, b->x, TB_Y + 13); cairo_line_to(cr, b->x + 7, TB_Y + 13); cairo_line_to(cr, b->x + 2, TB_Y + 19); cairo_close_path(cr); cairo_fill(cr);
		} else if (b->img == 201) {
			double c = 0.6; cairo_set_source_rgb(cr, en ? 0.10 : c, en ? 0.58 : c, en ? 0.15 : c); cairo_set_line_width(cr, 3); cairo_new_path(cr); cairo_move_to(cr, b->x + 2, TB_Y + 13); cairo_line_to(cr, b->x + 6.5, TB_Y + 17.5); cairo_line_to(cr, b->x + 14, TB_Y + 8); cairo_stroke(cr);
		} else icon(cr, b->img >= 100 ? (en ? ic_task : ic_task_g)[b->img - 100] : (en ? ic_mmc : ic_mmc_g)[b->img], b->x, TB_Y + 5);
		if (b->sep_after) fill(cr, b->x + 21, TB_Y + 4, 1, 18, 0.65, 0.68, 0.74);
	}
	/* the volume list */
	if (show_list) {
		double ly = BODY_Y, lb = list_bottom(); int nr = list_rows(), nv = (int)((lb - ly - COLH - 4) / ROW); const bool sb = nr > nv;
		fill(cr, 0, ly, W, lb - ly, 1, 1, 1); ui_set_face(cr); cairo_rectangle(cr, 0, ly, W, COLH + 2); cairo_fill(cr);
		cairo_save(cr); cairo_rectangle(cr, 0, ly, W - (sb ? 17 : 0), lb - ly); cairo_clip(cr); double cx = 0;
		for (int c = 0; c < NCOL; c++) { double w = col_w[c]; fill(cr, cx, ly, w - 1, 1, 1, 1, 1); fill(cr, cx, ly, 1, COLH, 1, 1, 1); fill(cr, cx + w - 1, ly, 1, COLH + 1, 0.41, 0.41, 0.41); fill(cr, cx + w - 2, ly + 1, 1, COLH, 0.627, 0.627, 0.627); text(cr, cols[c], cx + 7, ly + 3, w - 10, 0); cx += w; }
		fill(cr, 0, ly + COLH + 1, W, 1, 0.41, 0.41, 0.41); fill(cr, 0, ly + COLH, W, 1, 0.627, 0.627, 0.627);
		int r = 0;
		for (int i = 0; i < cur.nd; i++) for (int k = 0; k < cur.d[i].np; k++) {
			struct disk *d = &cur.d[i]; struct part *p = &d->p[k]; if (p->kind == K_EXTENDED) continue;
			int at = r++ - list_top; double y = ly + COLH + 2 + at * ROW; if (at < 0 || y >= lb) continue;
			const bool on = sel_part() == p; char b[260]; cx = 0; icon(cr, ic_obj[0], 3, y);
			for (int c = 0; c < NCOL; c++) {
				col_text(d, p, c, b, sizeof b); double tx = c ? cx + 7 : 24, tw = c ? col_w[c] - 9 : col_w[0] - 28;
				if (!c && on) { ui_set_highlight(cr); cairo_rectangle(cr, 20, y, fmin(ui_text_width(ui_font, b) + 9, tw + 4), ROW); cairo_fill(cr); }
				double v = !c && on ? 1 : 0; ui_text(cr, ui_font, b, tx, y + 1, tw, 0, v, v, v, 1, false); cx += col_w[c];
			}
			hit(0, y, W, ROW, H_ROW0 + i * MAXP + k);
		}
		cairo_restore(cr);
		if (sb) { double tr = lb - ly - 34, th = fmax(tr * nv / nr, 14); ui_scrollbar_v(cr, W - 17, ly, lb - ly, (tr - th) * list_top / (double)(nr - nv), th, hover == H_LSCROLL); hit(W - 17, ly, 17, lb - ly, H_LSCROLL); }
	}
	if (show_list && show_graph) { ui_set_face(cr); cairo_rectangle(cr, 0, split_y - 2, W, 6); cairo_fill(cr); fill(cr, 0, split_y, W, 1, 0.627, 0.627, 0.627); fill(cr, 0, split_y + 1, W, 1, 0.41, 0.41, 0.41); hit(0, split_y - 3, W, 7, H_SPLIT); }
	/* the disks */
	double gb = graph_bottom();
	if (show_graph) {
		double gy = graph_y(); const int all = cur.nd * DISK_H + 6; const bool sb = all > gb - gy; double w = W - (sb ? 17 : 0);
		cairo_save(cr); cairo_rectangle(cr, 0, gy, w, gb - gy); cairo_clip(cr);
		for (int i = 0; i < cur.nd; i++) { double y = gy + 2 + i * DISK_H - graph_top; if (y + DISK_H > gy && y < gb) draw_disk(cr, i, y, w); }
		cairo_restore(cr);
		if (sb) { double tr = gb - gy - 34, th = fmax(tr * (gb - gy) / all, 14); ui_scrollbar_v(cr, W - 17, gy, gb - gy, (tr - th) * graph_top / (all - (gb - gy)), th, hover == H_GSCROLL); hit(W - 17, gy, 17, gb - gy, H_GSCROLL); }
		/* nothing of a disk that scrolled under the strips below may be hit there */
		hit(0, gb, W, H - gb, -1);
	}
	/* the queue */
	if (n_ops) {
		char t[80]; fill(cr, 0, gb, W, pend_h(), 1, 1, 0.92); fill(cr, 0, gb, W, 1, 0.627, 0.627, 0.627);
		snprintf(t, sizeof t, "%d operation%s pending", n_ops, n_ops == 1 ? "" : "s"); bold(cr, t, 8, gb + 6, 200);
		button(cr, H_PEND_CLEAR, "Clear", W - 80, gb + 3, 74, false, can(A_CLEAR)); button(cr, H_PEND_UNDO, "Undo", W - 158, gb + 3, 74, false, can(A_UNDO)); button(cr, H_PEND_APPLY, "Apply...", W - 236, gb + 3, 74, true, can(A_APPLY));
		int from = n_ops - pend_rows(); for (int i = from; i < n_ops; i++) { char l[300]; snprintf(l, sizeof l, "%d.  %s", i + 1, ops[i].text); text(cr, l, 20, gb + 27 + (i - from) * ROW, W - 30, 0); }
	}
	/* the legend: only the colours in use, as the real one */
	double y = H - STATUS_H - LEGEND_H; x = 7; bool used[5] = { true };
	for (int i = 0; i < cur.nd; i++) { struct seg s[160]; int n = segments(&cur.d[i], s, 160); for (int k = 0; k < n; k++) if (s[k].free) used[s[k].in_ext ? 3 : 0] = true; else { int q = cur.d[i].p[s[k].p].kind; used[q == K_EXTENDED ? 2 : q == K_LOGICAL ? 4 : 1] = true; } }
	static const struct { const char *t; double c[3]; } lg[5] = { { "Unallocated", { 0, 0, 0 } }, { "Primary partition", { 0, 0, 0.5 } }, { "Extended partition", { 0, 0.5, 0 } }, { "Free space", { 0, 1, 0 } }, { "Logical drive", { 0, 0.5, 1 } } };
	fill(cr, 0, y, W, 1, 1, 1, 1);
	for (int i = 0; i < 5; i++) if (used[i]) { fill(cr, x, y + 6, 11, 11, ui_dark() && !i ? 0.45 : 0, ui_dark() && !i ? 0.45 : 0, ui_dark() && !i ? 0.47 : 0); fill(cr, x + 0.5, y + 6.5, 10, 10, lg[i].c[0], lg[i].c[1], lg[i].c[2]); x += 16 + ui_text(cr, ui_font, lg[i].t, x + 16, y + 4, 200, 0, 0, 0, 0, 1, false) + 7; }
	fill(cr, 0, H - STATUS_H, W, 1, 0.84, 0.84, 0.84); text(cr, status_text, 4, H - STATUS_H + 4, W - 10, 0);
}

/* ---------- the queue's operations ---------- */
static void show_box(const char *t, int kind);           /* 0 information, 1 error, 2 a question (then: box_yes) */
static int box_kind, box_act; static char box_text[2600];
static struct op *op_new(const char *verb, const struct disk *d, ll start, ll size) {
	if (n_ops == MAXOPS) { show_box("The queue is full. Apply these operations first.", 0); return NULL; }
	struct op *o = &ops[n_ops]; memset(o, 0, sizeof *o); snprintf(o->verb, sizeof o->verb, "%s", verb); snprintf(o->disk, sizeof o->disk, "%s", d->name); o->start = start; o->size = size; snprintf(o->au, sizeof o->au, "0"); return o;
}
static void op_done(void) { n_ops++; rebuild(); }

/* ---------- the dialogs ---------- */
enum { DK_NONE, DK_WIZ, DK_FORMAT, DK_SHRINK, DK_EXTEND, DK_RESIZE, DK_LABEL, DK_TYPE, DK_INIT, DK_PROPS, DK_APPLY, DK_WAIT };
static int dk, page, focus_f, combo = -1; static bool f_sel, quick = true, want_ext;
static struct { char t[132]; bool num; } F[3]; static int nf;
static struct disk DD; static struct part DP; static struct seg DS;       /* what the dialog is about: copies, the queue may not change under it */
static int fsl[NFS + 1], nfsl, fs_i, au_i, type_i; static ll r_lo, r_hi, r_min, r_start, r_size; static bool r_move, r_left; static double r_grab;
static const int aus[] = { 0, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536 };
static const struct { const char *t, *gpt, *mbr; } types[] = { { "Linux file system", T_LINUX, "83" }, { "Windows data (NTFS, exFAT)", T_BASIC, "7" }, { "FAT32", NULL, "c" }, { "Linux swap", T_SWAP, "82" }, { "EFI System Partition", T_ESP, "ef" },
	{ "BIOS boot", "21686148-6449-6E6F-744E-656564454649", NULL }, { "Linux LVM", "E6D6D379-F507-44C2-A23C-238F2A3DF928", "8e" }, { "Linux RAID", "A19D880F-05FC-4D3B-A006-743F0F84911E", "fd" } };
#define NTYPES ((int)(sizeof types / sizeof *types))
static const char *cur_fs(void) { return fsl[fs_i] < 0 ? "" : fss[fsl[fs_i]].id; }
static bool au_ok(int a) {
	const char *f = cur_fs(); if (!a) return true;
	if (!strncmp(f, "ext", 3)) return a >= 1024 && a <= 4096; if (!strcmp(f, "xfs")) return a >= 1024 && a <= 4096;
	if (!strcmp(f, "ntfs")) return a >= 512; if (!strcmp(f, "vfat")) return a <= 32768; if (!strcmp(f, "exfat")) return a >= 512; return false;
}
static void fs_list(bool none, ll size) {
	nfsl = 0; for (int i = 0; i < NFS; i++) if (have(fss[i].mk) && size >= fs_min(fss[i].id)) fsl[nfsl++] = i;
	if (none || !nfsl) fsl[nfsl++] = -1; fs_i = au_i = 0;
}
static ll fnum(int i) { return atoll(F[i].t); }
static void fset(int i, ll v) { snprintf(F[i].t, sizeof F[i].t, "%lld", v); }
static void field_draw(cairo_t *cr, int i, double x, double y, double w, bool en) {
	ui_list_box(cr, x, y, w, 22); hit(x, y, w, 22, H_F0 + i); const bool on = focus_f == i && en; int tw = ui_text_width(ui_font, F[i].t); double tx = x + 4; if (tw > w - 10) tx = x + w - 6 - tw;
	cairo_save(cr); cairo_rectangle(cr, x + 2, y + 2, w - 4, 18); cairo_clip(cr);
	if (on && f_sel && tw) { ui_set_highlight(cr); cairo_rectangle(cr, tx, y + 3, tw, 16); cairo_fill(cr); ui_text(cr, ui_font, F[i].t, tx, y + 3, tw + 20, 0, 1, 1, 1, 1, false); }
	else { textc(cr, F[i].t, tx, y + 3, tw + 20, 0, en ? 0 : 0.5); if (on) { double k = ui_dark() ? 1 : 0; cairo_set_source_rgb(cr, k, k, k); cairo_rectangle(cr, tx + tw + 1, y + 4, 1, 14); cairo_fill(cr); } }
	cairo_restore(cr);
}
static void combo_draw(cairo_t *cr, int i, const char *t, double x, double y, double w) { ui_combo_frame(cr, x, y, w, 21, true, in_box(x, y, w, 21), combo == i); text(cr, t, x + 5, y + 3, w - 26, 0); hit(x, y, w, 21, H_COMBO0 + i); }
static const char *au_str(int a, char *b, size_t n) { if (!a) snprintf(b, n, "Default"); else if (a < 1024) snprintf(b, n, "%d", a); else snprintf(b, n, "%dK", a / 1024); return b; }
static double cb_x, cb_y, cb_w;
static void combo_pop(cairo_t *cr) {                     /* the open list, over everything else of the dialog */
	if (combo < 0) return; int n = 0, idx[16]; char b[40];
	if (combo == 0) { for (int i = 0; i < nfsl; i++) idx[n++] = i; } else for (int i = 0; i < 9; i++) if (au_ok(aus[i])) idx[n++] = i;
	fill(cr, cb_x, cb_y, cb_w, n * 17 + 2, 1, 1, 1); cairo_set_source_rgb(cr, 0.39, 0.39, 0.39); cairo_set_line_width(cr, 1); cairo_rectangle(cr, cb_x + 0.5, cb_y + 0.5, cb_w - 1, n * 17 + 1); cairo_stroke(cr);
	for (int i = 0; i < n; i++) { double y = cb_y + 1 + i * 17; const bool hl = in_box(cb_x, y, cb_w, 17); if (hl) { ui_set_highlight(cr); cairo_rectangle(cr, cb_x + 1, y, cb_w - 2, 17); cairo_fill(cr); }
		const char *t = combo ? au_str(aus[idx[i]], b, sizeof b) : fsl[idx[i]] < 0 ? "None (unformatted)" : fss[fsl[idx[i]]].name; double v = hl ? 1 : 0; ui_text(cr, ui_font, t, cb_x + 4, y + 1, cb_w - 8, 0, v, v, v, 1, false); hit(cb_x, y, cb_w, 17, H_ITEM0 + idx[i]); }
}
static void check_draw(cairo_t *cr, int id, const char *t, double x, double y, bool on) { ui_checkbox(cr, x, y, on, true, in_box(x, y - 2, 300, 17), false); text(cr, t, x + 18, y - 2, 300, 0); hit(x, y - 2, 20 + ui_text_width(ui_font, t), 17, id); }
static void radio_draw(cairo_t *cr, int id, const char *t, double x, double y, bool on) { ui_radio(cr, x, y, on, true, in_box(x, y - 2, 300, 17), false); text(cr, t, x + 18, y - 2, 300, 0); hit(x, y - 2, 20 + ui_text_width(ui_font, t), 17, id); }
static void format_fields(cairo_t *cr, double lx, double fx, double y, double fw) {       /* file system, allocation unit, label: shared by Format and the wizard */
	char b[40];
	text(cr, "File system:", lx, y + 3, fx - lx - 4, 0); combo_draw(cr, 0, fsl[fs_i] < 0 ? "None (unformatted)" : fss[fsl[fs_i]].name, fx, y, fw); if (combo == 0) { cb_x = fx; cb_y = y + 20; cb_w = fw; }
	text(cr, "Allocation unit size:", lx, y + 31, fx - lx - 4, 0); combo_draw(cr, 1, au_str(aus[au_i], b, sizeof b), fx, y + 28, fw); if (combo == 1) { cb_x = fx; cb_y = y + 48; cb_w = fw; }
	text(cr, "Volume label:", lx, y + 59, fx - lx - 4, 0);
}
static void ok_cancel(cairo_t *cr, bool en) { button(cr, H_OK, "OK", D.w - 170, D.h - 34, 75, true, en); button(cr, H_CANCEL, "Cancel", D.w - 87, D.h - 34, 75, false, true); }
static bool label_valid(int i) { return label_ok(cur_fs(), F[i].t); }
static void draw_format(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); format_fields(cr, 11, 132, 12, 175); field_draw(cr, 0, 132, 68, 175, true);
	check_draw(cr, H_QUICK, "Perform a quick format", 11, 106, quick);
	if (!label_valid(0)) wrap(cr, ui_font, "This label is too long, or has characters this file system does not take.", 11, 128, 296, 15, 2, 0.7, 0, 0);
	ok_cancel(cr, label_valid(0)); combo_pop(cr);
}
static void num_row(cairo_t *cr, const char *t, double y, int f, ll v) { char b[32]; text(cr, t, 16, y + 3, 290, 0); if (f >= 0) field_draw(cr, f, 316, y, 84, true); else { snprintf(b, sizeof b, "%lld", v); text(cr, b, 320, y + 3, 80, 0); } }
static void draw_shrink(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); const ll tot = DP.size / MIB, av = (DP.size - r_min) / MIB, v = fnum(0);
	num_row(cr, "Total size before shrink in MB:", 14, -1, tot); num_row(cr, "Size of available shrink space in MB:", 42, -1, av); num_row(cr, "Enter the amount of space to shrink in MB:", 70, 0, 0); num_row(cr, "Total size after shrink in MB:", 98, -1, tot - v);
	wrap(cr, ui_font, "The space that is freed becomes unallocated, right after the volume. Its files are kept.", 16, 134, 384, 15, 3, 0.2, 0.2, 0.2);
	button(cr, H_OK, "Shrink", D.w - 170, D.h - 34, 75, true, v > 0 && v <= av); button(cr, H_CANCEL, "Cancel", D.w - 87, D.h - 34, 75, false, true);
}
static void draw_extend(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); const ll tot = DP.size / MIB, av = (r_hi - DP.start - DP.size) / MIB, v = fnum(0);
	num_row(cr, "Total size before extending in MB:", 14, -1, tot); num_row(cr, "Maximum available space in MB:", 42, -1, av); num_row(cr, "Select the amount of space in MB:", 70, 0, 0); num_row(cr, "Total volume size in MB:", 98, -1, tot + v);
	wrap(cr, ui_font, "The volume grows into the unallocated space right after it. Its files are kept.", 16, 134, 384, 15, 3, 0.2, 0.2, 0.2);
	button(cr, H_OK, "Extend", D.w - 170, D.h - 34, 75, true, v > 0 && v <= av); button(cr, H_CANCEL, "Cancel", D.w - 87, D.h - 34, 75, false, true);
}
#define BAR_X 24.0
#define BAR_W (D.w - 48.0)
static double r_px(ll v) { return BAR_X + BAR_W * (double)(v - r_lo) / (double)(r_hi - r_lo); }
static void r_fields(void) { fset(0, (r_start - r_lo) / MIB); fset(1, r_size / MIB); fset(2, (r_hi - r_start - r_size) / MIB); }
static void draw_resize(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); char t[300], z[32];
	snprintf(t, sizeof t, "Drag the volume or its edges, or type the sizes. It has %s to stay inside.", size_str(r_hi - r_lo, z, sizeof z)); text(cr, t, 16, 12, D.w - 32, 0);
	double a = r_px(r_start), b = r_px(r_start + r_size), y = 40, h = 58; if (b - a < 6) b = a + 6;
	fill(cr, BAR_X - 1, y - 1, BAR_W + 2, h + 2, 0.627, 0.627, 0.627); fill(cr, BAR_X, y, BAR_W, h, 1, 1, 1); fill(cr, BAR_X, y, BAR_W, 13, ui_dark() ? 0.45 : 0, ui_dark() ? 0.45 : 0, ui_dark() ? 0.45 : 0);
	fill(cr, a, y, b - a, h, 0.85, 0.90, 0.97); double um = fmin(r_px(r_start + r_min), b); if (DP.fs[0] && um > a && !DP.pending) fill(cr, a, y + 13, um - a, h - 13, 1, 0.96, 0.72);       /* what its files need */
	fill(cr, a, y, b - a, 13, 0, DP.kind == K_LOGICAL ? 0.5 : 0, DP.kind == K_LOGICAL ? 1 : 0.5);
	cairo_set_source_rgb(cr, 0.3, 0.3, 0.35); cairo_set_line_width(cr, 1); cairo_rectangle(cr, a + 0.5, y + 0.5, b - a - 1, h - 1); cairo_stroke(cr);
	cairo_save(cr); cairo_rectangle(cr, a + 9, y, fmax(b - a - 18, 0), h); cairo_clip(cr); char n[220]; bold(cr, vol_name(&DP, n, sizeof n), a + 12, y + 18, b - a - 22); snprintf(t, sizeof t, "%s %s", size_str(r_size, z, sizeof z), DP.fs[0] ? fs_name(DP.fs) : "RAW"); text(cr, t, a + 12, y + 34, b - a - 22, 0); cairo_restore(cr);
	for (int k = 0; k < 2; k++) { if (!k && !r_left) continue; double gx = k ? b - 6 : a + 1; const bool hot = hover == (k ? H_BAR_R : H_BAR_L); fill(cr, gx, y + 1, 5, h - 2, hot ? 0.24 : 0.45, hot ? 0.55 : 0.5, hot ? 0.85 : 0.6); fill(cr, gx + 2, y + h / 2 - 6, 1, 12, 1, 1, 1); }
	if (r_move) hit(a, y, b - a, h, H_BAR_M);
	if (r_left) hit(a - 5, y, 12, h, H_BAR_L);
	hit(b - 7, y, 12, h, H_BAR_R);
	text(cr, "Free space before the volume in MB:", 16, 117, 290, 0); field_draw(cr, 0, 316, 114, 84, r_move); text(cr, "New size in MB:", 16, 145, 290, 0); field_draw(cr, 1, 316, 142, 84, true); text(cr, "Free space after the volume in MB:", 16, 173, 290, 0); field_draw(cr, 2, 316, 170, 84, true);
	const char *w = r_start != DP.start ? "Moving copies the whole volume to its new place. It can take long, and must not be interrupted: a power cut meanwhile can lose its files. If a system starts from this volume, its boot loader may have to be installed again."
	              : DP.used ? "This volume is in use: it can only grow while it is mounted." : !r_move && DP.kind == K_LOGICAL ? "A logical drive can change its size, but not its beginning." : "The files are kept. The change is made when you choose Apply.";
	const bool warn = r_start != DP.start; wrap(cr, ui_font, w, 16, 203, D.w - 32, 15, 4, warn ? 0.7 : 0.2, warn ? 0.1 : 0.2, warn ? 0 : 0.2);
	button(cr, H_OK, "Resize/Move", D.w - 190, D.h - 34, 95, true, r_start != DP.start || r_size != DP.size); button(cr, H_CANCEL, "Cancel", D.w - 87, D.h - 34, 75, false, true);
}
static void draw_label(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); char n[220], t[300]; snprintf(t, sizeof t, "New label for %s:", vol_name(&DP, n, sizeof n)); text(cr, t, 12, 12, D.w - 24, 0); field_draw(cr, 0, 12, 34, D.w - 24, true);
	const bool ok = label_ok(DP.fs, F[0].t); if (!ok) { snprintf(t, sizeof t, "%s takes at most %d characters, and not every one of them.", fs_name(DP.fs), fs_of(DP.fs)->label_max); text(cr, t, 12, 62, D.w - 24, 0); }
	ok_cancel(cr, ok);
}
static bool type_has(int i) { return !strcmp(DD.pt, "gpt") ? types[i].gpt != NULL : types[i].mbr != NULL; }
static void draw_type(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); wrap(cr, ui_font, "The type only says what the partition is for. Nothing in it is changed.", 12, 10, D.w - 24, 15, 2, 0, 0, 0); double y = 48;
	for (int i = 0; i < NTYPES; i++) if (type_has(i)) { radio_draw(cr, H_RADIO0 + i, types[i].t, 20, y, type_i == i); y += 21; }
	ok_cancel(cr, type_i >= 0);
}
static void draw_init(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); char t[200], z[32]; const bool old = DD.np || DD.pt[0];
	text(cr, old ? "A new partition table erases everything on this disk." : "You must initialize a disk before partitions can be made on it.", 11, 9, D.w - 22, 0);
	text(cr, "Selected disk:", 11, 31, 200, 0); ui_list_box(cr, 11, 48, D.w - 22, 62); ui_checkbox(cr, 16, 53, true, false, false, false); snprintf(t, sizeof t, "%s  (%s, %s)", DD.name, DD.model[0] ? DD.model : "Disk", size_str(DD.size, z, sizeof z)); text(cr, t, 35, 51, D.w - 60, 0);
	text(cr, "Use the following partition style for the selected disk:", 11, 124, D.w - 22, 0); radio_draw(cr, H_RADIO0, "MBR (Master Boot Record)", 14, 147, !type_i); radio_draw(cr, H_RADIO0 + 1, "GPT (GUID Partition Table)", 14, 167, type_i == 1);
	wrap(cr, ui_font, "Note: GPT is recommended for disks larger than 2TB and for computers with UEFI. MBR is understood by old computers and devices as well.", 11, 194, D.w - 22, 15, 3, 0, 0, 0); ok_cancel(cr, true);
}
static void draw_props(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); ui_tab_page(cr, 6, 27, D.w - 12, D.h - 27 - 42); int tw = ui_text_width(ui_font, "General") + 18; ui_tab_selected(cr, 6, 7, tw, 27); text(cr, "General", 15, 9, tw, 0);
	char v[12][300], z[40]; const char *k[12]; int n = 0; const struct part *p = page ? NULL : &DP;
#define R(key, ...) do { k[n] = key; snprintf(v[n++], sizeof v[0], __VA_ARGS__); } while (0)
	if (p) { R("Volume:", "%s", p->label[0] ? p->label : "(no label)"); R("Device:", "/dev/%s", p->name); R("File system:", "%s", p->fs[0] ? fs_name(p->fs) : "RAW"); char s[200]; R("Status:", "%s", vol_status(&DD, p, s, sizeof s));
		const char *ty = p->tname[0] ? p->tname : p->type[0] ? p->type : "-"; for (int i = 0; i < NTYPES && !p->tname[0]; i++) { const char *g = type_has(i) ? !strcmp(DD.pt, "gpt") ? types[i].gpt : types[i].mbr : NULL; if (g && !strcasecmp(g, p->type + (strncmp(p->type, "0x", 2) ? 0 : 2))) ty = types[i].t; }
		R("Partition type:", "%s", ty); R("Mounted at:", "%s", p->mount[0] ? p->mount : "Not mounted"); R("Capacity:", "%s (%lld bytes)", size_str(p->size, z, sizeof z), p->size * 512); R("First sector:", "%lld", p->start / (DD.lsec / 512)); }
	else { R("Disk:", "%s", DD.name); R("Model:", "%s", DD.model[0] ? DD.model : "-"); R("Type:", "%s", DD.rom ? "CD-ROM" : DD.rm ? "Removable" : "Basic"); R("Status:", "%s", !DD.media ? "No Media" : DD.ro ? "Read Only" : "Online"); R("Partition style:", "%s", !strcmp(DD.pt, "gpt") ? "GUID Partition Table (GPT)" : !strcmp(DD.pt, "dos") ? "Master Boot Record (MBR)" : DD.pt[0] ? DD.pt : "Not Initialized");
		R("Capacity:", "%s", size_str(DD.size, z, sizeof z)); struct seg s[160]; int q = segments(&DD, s, 160); ll u = 0; for (int i = 0; i < q; i++) if (s[i].free) u += s[i].size; R("Unallocated space:", "%s", size_str(u, z, sizeof z)); R("Connection:", "%s", DD.tran[0] ? DD.tran : "-"); R("Sector size:", "%d bytes", DD.lsec); }
#undef R
	icon(cr, ic_obj[p ? 0 : DD.rom ? 2 : 0], 20, 40); bold(cr, p ? v[0] : (DD.model[0] ? DD.model : DD.name), 44, 40, D.w - 70); rule(cr, 18, 64, D.w - 36);
	for (int i = 0; i < n; i++) { text(cr, k[i], 20, 74 + i * 20, 110, 0); text(cr, v[i], 132, 74 + i * 20, D.w - 152, 0); }
	if (p && p->avail >= 0 && p->fssize > 0) { double y = 84 + n * 20, f = 1 - (double)p->avail / (double)p->fssize; char a[60], b[60], t[160]; fill(cr, 20, y, D.w - 40, 16, 0.6, 0.6, 0.6); fill(cr, 21, y + 1, D.w - 42, 14, 0.98, 0.45, 0.98); fill(cr, 21, y + 1, (D.w - 42) * f, 14, 0.1, 0.1, 0.95);
		snprintf(t, sizeof t, "Used space: %s        Free space: %s", size_str((p->fssize - p->avail) / 512, a, sizeof a), size_str(p->avail / 512, b, sizeof b)); text(cr, t, 20, y + 21, D.w - 40, 0); }
	button(cr, H_CANCEL, "OK", D.w - 87, D.h - 34, 75, true, true);
}
static bool wiz_ok(void) { return page == 1 ? fnum(0) >= 8 && fnum(0) <= DS.size / MIB : page == 2 ? label_valid(1) : true; }
static void draw_wiz(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); const double bh = 314; char t[300], z[40];
	if (page == 0 || page == 3) {
		fill(cr, 0, 0, D.w, bh, 1, 1, 1); if (ic_wizard) { cairo_save(cr); cairo_rectangle(cr, 0, 0, 164, bh); cairo_clip(cr); icon(cr, ic_wizard, 0, 0); cairo_restore(cr); }
		wrap(cr, "Segoe UI Bold 12", page ? "Completing the New Simple Volume Wizard" : "Welcome to the New Simple Volume Wizard", 176, 12, 300, 21, 2, 0, 0, 0);
		if (!page) { wrap(cr, ui_font, "This wizard helps you create a simple volume on a disk.", 176, 70, 290, 15, 3, 0, 0, 0); wrap(cr, ui_font, "A simple volume can only be on a single disk.", 176, 100, 290, 15, 3, 0, 0, 0); text(cr, "To continue, click Next.", 176, bh - 30, 290, 0); }
		else {
			text(cr, "The wizard is ready. You selected the following settings:", 176, 70, 292, 0); ui_list_box(cr, 176, 92, 288, 118); int y = 96; char au[24];
			const char *f = cur_fs(); snprintf(t, sizeof t, "Volume type: %s", want_ext ? "Extended Partition" : DS.in_ext ? "Logical Drive" : "Simple Volume"); text(cr, t, 180, y, 280, 0); snprintf(t, sizeof t, "Disk selected: %s", DD.name); text(cr, t, 180, y += 16, 280, 0); snprintf(t, sizeof t, "Volume size: %s MB", F[0].t); text(cr, t, 180, y += 16, 280, 0);
			snprintf(t, sizeof t, "File system: %s", f[0] ? fs_name(f) : "None"); text(cr, t, 180, y += 16, 280, 0);
			if (f[0]) { snprintf(t, sizeof t, "Allocation unit size: %s", au_str(aus[au_i], au, sizeof au)); text(cr, t, 180, y += 16, 280, 0); snprintf(t, sizeof t, "Volume label: %s", F[1].t[0] ? F[1].t : "(none)"); text(cr, t, 180, y += 16, 280, 0); snprintf(t, sizeof t, "Quick format: %s", quick ? "Yes" : "No"); text(cr, t, 180, y += 16, 280, 0); }
			wrap(cr, ui_font, "Finish puts the volume in the queue. It is made when you choose Apply.", 176, 222, 290, 15, 3, 0, 0, 0); text(cr, "To close this wizard, click Finish.", 176, bh - 30, 290, 0);
		}
	} else {
		fill(cr, 0, 0, D.w, 58, 1, 1, 1); rule(cr, 0, 58, D.w); bold(cr, page == 1 ? "Specify Volume Size" : "Format Partition", 22, 10, 300); text(cr, page == 1 ? "Choose a volume size between the maximum and minimum sizes." : "To store data on this partition, you must format it first.", 44, 27, 370, 0); if (ic_app) icon(cr, ic_app, D.w - 45, 13);
		if (page == 1) { snprintf(z, sizeof z, "%lld", DS.size / MIB); text(cr, "Maximum disk space in MB:", 42, 104, 200, 0); text(cr, z, 256, 104, 90, 0); text(cr, "Minimum disk space in MB:", 42, 132, 200, 0); text(cr, "8", 256, 132, 90, 0); text(cr, "Simple volume size in MB:", 42, 161, 200, 0); field_draw(cr, 0, 252, 158, 80, true); }
		else { text(cr, "Choose the settings you want to use for this volume.", 42, 76, 400, 0); format_fields(cr, 62, 220, 106, 170); field_draw(cr, 1, 220, 162, 170, true); check_draw(cr, H_QUICK, "Perform a quick format", 62, 202, quick); if (!label_valid(1)) wrap(cr, ui_font, "This label is too long, or has characters this file system does not take.", 62, 226, 340, 15, 2, 0.7, 0, 0); }
	}
	rule(cr, 0, bh, D.w); double by = bh + 12;
	button(cr, H_BACK, "< Back", D.w - 247, by, 75, false, page > 0); button(cr, H_NEXT, page == 3 ? "Finish" : "Next >", D.w - 172, by, 75, true, wiz_ok()); button(cr, H_CANCEL, "Cancel", D.w - 87, by, 75, false, true); if (page == 2) combo_pop(cr);
}
static void green_bar(cairo_t *cr, double x, double y, double w, double h, int pct) {       /* pct < 0: a block running along, as Vista's marquee */
	if (!ui_vstyle_control(cr, "controls/progress_bar", 0, x, y, w, h)) { fill(cr, x, y, w, h, 0.70, 0.70, 0.70); fill(cr, x + 1, y + 1, w - 2, h - 2, 0.92, 0.92, 0.92); }
	double bw = pct < 0 ? 90 : (w - 2) * pct / 100.0, bx = pct < 0 ? x - 90 + fmod((now_ms_d() - J.t0) / 1600, 1) * (w + 90) : x + 1; cairo_save(cr); cairo_rectangle(cr, x + 1, y + 1, w - 2, h - 2); cairo_clip(cr);
	if (bw > 0 && !ui_vstyle_control(cr, "controls/progress_fill", 0, bx, y + 1, bw, h - 2)) { cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h); cairo_pattern_add_color_stop_rgb(g, 0, 0.66, 0.90, 0.64); cairo_pattern_add_color_stop_rgb(g, 0.45, 0.30, 0.82, 0.28); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.10, 0.70, 0.10); cairo_pattern_add_color_stop_rgb(g, 1, 0.35, 0.85, 0.30); cairo_set_source(cr, g); cairo_rectangle(cr, bx, y + 1, bw, h - 2); cairo_fill(cr); cairo_pattern_destroy(g); }
	cairo_restore(cr);
}
static int ap_state;                                     /* 0 asking, 1 working, 2 finished */
static void draw_apply(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); fill(cr, 0, 0, D.w, 58, 1, 1, 1); rule(cr, 0, 58, D.w); if (ic_app) icon(cr, ic_app, 14, 13); char t[400]; int er = 0; for (int i = 0; i < n_ops; i++) er += op_erases(&ops[i]);
	bold(cr, ap_state == 0 ? "Apply these operations?" : ap_state == 1 ? "Applying the operations" : J.ok ? "All operations were completed" : J.denied ? "Nothing was changed" : J.at < n_ops && J.err[0] ? "An operation could not be completed" : "Stopped", 60, 12, D.w - 70);
	if (ap_state == 0 && er) ui_text(cr, ui_font, "Some of them erase data. Erased data cannot be brought back.", 60, 30, D.w - 70, 0, 0.7, 0, 0, 1, false); else text(cr, ap_state == 0 ? "They are carried out in this order. Have a backup of what matters." : ap_state == 1 ? "Do not turn off the computer or remove the disk." : J.denied ? "Permission was not given." : J.ok ? "" : "The operations after it were not started.", 60, 30, D.w - 70, 0);
	ui_list_box(cr, 12, 70, D.w - 24, 140); int from = 0; if (n_ops > 7) { from = ap_state ? J.at - 3 : 0; if (from > n_ops - 7) from = n_ops - 7; if (from < 0) from = 0; }
	for (int i = from; i < n_ops && i < from + 7; i++) { double y = 74 + (i - from) * 19; const bool dn = ap_state && i < J.at, bad = ap_state == 2 && i == J.at && !J.ok && !J.denied && J.err[0];
		if (dn) { cairo_set_source_rgb(cr, 0.1, 0.6, 0.15); cairo_set_line_width(cr, 2.4); cairo_new_path(cr); cairo_move_to(cr, 20, y + 8); cairo_line_to(cr, 24, y + 12); cairo_line_to(cr, 31, y + 3); cairo_stroke(cr); } else if (bad) { cairo_set_source_rgb(cr, 0.8, 0.1, 0.1); cairo_set_line_width(cr, 2.4); cairo_new_path(cr); cairo_move_to(cr, 21, y + 4); cairo_line_to(cr, 30, y + 13); cairo_move_to(cr, 30, y + 4); cairo_line_to(cr, 21, y + 13); cairo_stroke(cr); } else if (ap_state == 1 && i == J.at) { cairo_set_source_rgb(cr, 0.15, 0.4, 0.8); cairo_new_path(cr); cairo_move_to(cr, 21, y + 3); cairo_line_to(cr, 30, y + 8); cairo_line_to(cr, 21, y + 13); cairo_fill(cr); }
		const bool red = ap_state == 0 && op_erases(&ops[i]); ui_text(cr, ui_font, ops[i].text, 38, y + 1, D.w - 60, 0, red ? 0.7 : 0, 0, 0, 1, false); }
	if (ap_state) {
		if (ap_state == 1) green_bar(cr, 12, 220, D.w - 24, 18, J.pct); else if (J.err[0]) wrap(cr, ui_font, J.err, 12, 218, D.w - 24, 15, 4, 0.6, 0, 0);
		double y = ap_state == 1 ? 248 : J.err[0] ? 282 : 220; text(cr, "Details:", 12, y, 100, 0); ui_list_box(cr, 12, y + 17, D.w - 24, D.h - 44 - y - 17); pthread_mutex_lock(&J.mu);
		int rows = (int)((D.h - 44 - y - 23) / 14), a = J.nlog - rows; if (a < 0) a = 0; for (int i = a; i < J.nlog; i++) { snprintf(t, sizeof t, "%s", J.log[i]); textc(cr, t, 17, y + 20 + (i - a) * 14, D.w - 40, 0, 0.25); } pthread_mutex_unlock(&J.mu);
	}
	if (ap_state == 0) { button(cr, H_OK, "&Apply", D.w - 170, D.h - 34, 75, false, true); button(cr, H_CANCEL, "Cancel", D.w - 87, D.h - 34, 75, true, true); }
	else if (ap_state == 1) { snprintf(t, sizeof t, "%s", J.stop ? "Stopping..." : "Stop After This One"); button(cr, H_STOP, t, D.w - 147, D.h - 34, 135, false, !J.stop && J.at < n_ops - 1); } else button(cr, H_CANCEL, "Close", D.w - 87, D.h - 34, 75, true, true);
}
static void draw_wait(cairo_t *cr) { ui_set_face(cr); cairo_paint(cr); wrap(cr, ui_font, J.kind == J_MOUNT ? "Please wait..." : "Querying volume for available shrink space, please wait...", 66, 18, D.w - 80, 15, 2, 0, 0, 0); if (ic_app) icon(cr, ic_app, 18, 14); green_bar(cr, 66, 52, D.w - 84, 12, -1); }
static void draw_box(cairo_t *cr) {
	fill(cr, 0, 0, X.w, X.h - 42, 1, 1, 1); ui_set_face(cr); cairo_rectangle(cr, 0, X.h - 42, X.w, 42); cairo_fill(cr);
	icon(cr, ui_icon_or_app(box_kind == 1 ? "dialog-error" : box_kind == 2 ? "dialog-warning" : "dialog-information", 32), 12, 14); wrap(cr, ui_font, box_text, 54, 14, X.w - 66, 15, 9, 0, 0, 0);
	if (box_kind == 2) { button(cr, H_X_YES, "Yes", X.w - 170, X.h - 32, 75, false, true); button(cr, H_X_NO, "No", X.w - 87, X.h - 32, 75, true, true); } else button(cr, H_X_OK, "OK", X.w - 87, X.h - 32, 75, true, true);
}
static void show_box(const char *t, int kind) { snprintf(box_text, sizeof box_text, "%s", t); box_kind = kind; int lines = 1 + (int)(ui_text_width(ui_font, t) / 330); if (lines > 9) lines = 9; win_open(&X, draw_box, "Disk Management", 420, 88 + lines * 15, true, D.open ? &D : &M); }

static void dlg_open(int k, void (*draw)(cairo_t *), const char *title, int w, int h) { dk = k; combo = -1; focus_f = 0; f_sel = true; win_open(&D, draw, title, w, h, true, &M); }
static void dlg_close(void) {
	if (dk == DK_APPLY && ap_state == 2 && !J.denied) { n_ops = 0; rebuild(); }
	win_close(&D); dk = DK_NONE;
}
static void take(void) { struct disk *d = sel_disk(); struct part *p = sel_part(); if (d) DD = *d; if (p) DP = *p; }
static void sized_open(int a, ll min) {                  /* Shrink, Extend, Resize/Move, once the smallest size is known */
	char t[260], n[220]; vol_name(&DP, n, sizeof n); ll before = 0, after = free_after(&DD, &DP, &before); r_min = up_mib(min); if (r_min > DP.size) r_min = DP.size;
	r_move = !DP.used && DP.kind == K_PRIMARY && (!DP.fs[0] || fs_of(DP.fs)); r_left = r_move && (fs_can(DP.fs, true) || fs_can(DP.fs, false)); r_lo = r_move ? DP.start - before : DP.start; r_hi = DP.start + DP.size + after; r_start = DP.start; r_size = DP.size; if (a == A_EXTEND) r_hi = DP.start + DP.size + after / MIB * MIB;
	memset(F, 0, sizeof F); F[0].num = F[1].num = F[2].num = true; nf = 1;
	if (a == A_SHRINK) { if (DP.size - r_min < MIB) { show_box("You cannot shrink this volume: its files need all the space it has.", 0); return; } fset(0, (DP.size - r_min) / MIB); snprintf(t, sizeof t, "Shrink %s", n); dlg_open(DK_SHRINK, draw_shrink, t, 416, 216); }
	else if (a == A_EXTEND) { fset(0, (r_hi - DP.start - DP.size) / MIB); snprintf(t, sizeof t, "Extend %s", n); dlg_open(DK_EXTEND, draw_extend, t, 416, 216); }
	else { nf = 3; r_fields(); snprintf(t, sizeof t, "Resize/Move %s", n); dlg_open(DK_RESIZE, draw_resize, t, 520, 310); focus_f = 1; }
}
static int wait_act;
static void sized(int a) {
	take(); wait_act = a; const struct part *q = real_part(&DP);
	if (a == A_EXTEND || DP.used || !fs_can(DP.fs, false)) { sized_open(a, DP.size); return; }
	if (!q || DP.pending || !DP.fs[0] || !strcmp(DP.fs, "swap")) { sized_open(a, DP.fs[0] ? fs_min(DP.fs) : MIB); return; }
	snprintf(J.arg, sizeof J.arg, "min\t%s\t%lld\t%lld", DD.name, q->start, q->size); if (job_start(J_MIN)) dlg_open(DK_WAIT, draw_wait, "Querying Shrink Space", 375, 84);
}
static void new_volume(bool ext) {
	take(); if (!sel_free(&DS)) return; int prim = 0; bool has_ext = false; for (int i = 0; i < DD.np; i++) { prim += DD.p[i].kind != K_LOGICAL; has_ext |= DD.p[i].kind == K_EXTENDED; }
	want_ext = ext; const bool dos = !strcmp(DD.pt, "dos");
	if (dos && !DS.in_ext && prim >= 4) { show_box("You cannot create a new volume in this unallocated space because the disk already contains the maximum number of partitions. Delete one, or use the free space of the extended partition.", 0); return; }
	if (ext) { struct op *o = op_new("create", &DD, DS.start, DS.size); char z[32]; if (!o) return; snprintf(o->kind, sizeof o->kind, "extended"); o->quick = true; snprintf(o->text, sizeof o->text, "Create an extended partition of %s on %s", size_str(DS.size, z, sizeof z), DD.name); op_done(); return; }
	memset(F, 0, sizeof F); F[0].num = true; nf = 2; if (dos && !DS.in_ext && prim == 3 && !has_ext) DS.size -= MIB;             /* the fourth: an extended partition, with this drive in it */
	if (DS.size < 8 * MIB) { show_box("This unallocated space is too small for a volume.", 0); return; }
	fset(0, DS.size / MIB); snprintf(F[1].t, sizeof F[1].t, "New Volume"); fs_list(true, DS.size); page = 0; quick = true; dlg_open(DK_WIZ, draw_wiz, "New Simple Volume Wizard", 475, 361);
}
static void wiz_finish(void) {
	char z[32]; const bool dos = !strcmp(DD.pt, "dos"); int prim = 0; bool has_ext = false; for (int i = 0; i < DD.np; i++) { prim += DD.p[i].kind != K_LOGICAL; has_ext |= DD.p[i].kind == K_EXTENDED; }
	const bool fourth = dos && !DS.in_ext && prim == 3 && !has_ext; ll at = DS.start + (fourth ? MIB : 0), sz = fnum(0) * MIB; struct op *o = op_new("create", &DD, at, sz); if (!o) return;
	snprintf(o->kind, sizeof o->kind, "%s", fourth ? "newext" : DS.in_ext ? "logical" : "primary"); if (fourth) { o->es = DS.start; o->ez = DS.size + MIB; }
	snprintf(o->fs, sizeof o->fs, "%s", cur_fs()); if (o->fs[0]) snprintf(o->label, sizeof o->label, "%s", F[1].t); snprintf(o->au, sizeof o->au, "%d", aus[au_i]); o->quick = quick;
	snprintf(o->text, sizeof o->text, "Create %s%s%s of %s on %s", o->fs[0] ? "a volume with " : "an unformatted partition", o->fs[0] ? fs_name(o->fs) : "", o->label[0] ? "" : "", size_str(sz, z, sizeof z), DD.name); if (o->label[0]) { size_t k = strlen(o->text); snprintf(o->text + k, sizeof o->text - k, " (%s)", o->label); }
	op_done(); sel.free = false; sel.start = at; dlg_close();
}
static void dlg_ok(void) {
	char n[220], a[32], b[32]; vol_name(&DP, n, sizeof n); struct op *o = NULL;
	switch (dk) {
	case DK_FORMAT: if (!label_valid(0) || !(o = op_new("format", &DD, DP.start, DP.size))) return; snprintf(o->fs, sizeof o->fs, "%s", cur_fs()); snprintf(o->label, sizeof o->label, "%s", F[0].t); snprintf(o->au, sizeof o->au, "%d", aus[au_i]); o->quick = quick; snprintf(o->text, sizeof o->text, "Format %s as %s", n, fs_name(o->fs)); break;
	case DK_SHRINK: case DK_EXTEND: { ll v = fnum(0) * MIB, z = dk == DK_SHRINK ? DP.size - v : DP.size + v; if (v <= 0 || (dk == DK_SHRINK ? z < r_min : DP.start + z > r_hi) || !(o = op_new("change", &DD, DP.start, DP.size))) return; if (z < MIB) z = MIB; o->a = DP.start; o->b = z; snprintf(o->text, sizeof o->text, "%s %s from %s to %s", dk == DK_SHRINK ? "Shrink" : "Extend", n, size_str(DP.size, a, sizeof a), size_str(z, b, sizeof b)); break; }
	case DK_RESIZE: if (!(o = op_new("change", &DD, DP.start, DP.size))) return; o->a = r_start; o->b = r_size; snprintf(o->text, sizeof o->text, "%s %s", r_start == DP.start ? "Resize" : r_size == DP.size ? "Move" : "Move and resize", n);
		{ size_t k = strlen(o->text); if (r_start != DP.start) { k += (size_t)snprintf(o->text + k, sizeof o->text - k, " %s by %s", r_start > DP.start ? "right" : "left", size_str(llabs(r_start - DP.start), a, sizeof a)); } if (k < sizeof o->text && r_size != DP.size) snprintf(o->text + k, sizeof o->text - k, " from %s to %s", size_str(DP.size, a, sizeof a), size_str(r_size, b, sizeof b)); } sel.start = r_start; break;
	case DK_LABEL: if (!label_ok(DP.fs, F[0].t) || !(o = op_new("label", &DD, DP.start, DP.size))) return; snprintf(o->label, sizeof o->label, "%s", F[0].t); snprintf(o->text, sizeof o->text, "Label %s \"%s\"", n, F[0].t); break;
	case DK_TYPE: if (type_i < 0 || !(o = op_new("type", &DD, DP.start, DP.size))) return; snprintf(o->type, sizeof o->type, "%s", !strcmp(DD.pt, "gpt") ? types[type_i].gpt : types[type_i].mbr); snprintf(o->text, sizeof o->text, "Set the type of %s to %s", n, types[type_i].t); break;
	case DK_INIT: if (!(o = op_new("mktable", &DD, 0, DD.size))) return; snprintf(o->type, sizeof o->type, "%s", type_i ? "gpt" : "dos"); snprintf(o->text, sizeof o->text, "%s %s (%s) with %s", DD.np || DD.pt[0] ? "Erase the disk" : "Initialize the disk", DD.name, DD.model[0] ? DD.model : size_str(DD.size, a, sizeof a), type_i ? "GPT" : "MBR"); break;
	case DK_APPLY: ap_state = 1; job_start(J_APPLY); return;
	default: dlg_close(); return;
	}
	op_done(); dlg_close();
}
static void refresh(void) { static struct model m; if (J.kind) return; if (load(&m)) { real_m = m; rebuild(); } else show_box(via_helper ? "The disks could not be read." : "The disks could not be read: lsblk (util-linux) is missing or failed.", 1); }
static void do_action(int a) {
	if (!can(a)) return; struct disk *d = sel_disk(); struct part *p = sel_part(); char n[220]; if (p) vol_name(p, n, sizeof n);
	if (D.open || X.open) return;
	switch (a) {
	case A_EXIT: close_request(&M); break;
	case A_REFRESH: if (n_ops) { box_act = A_REFRESH; show_box("Reading the disks again clears the pending operations. Do you want to continue?", 2); } else refresh(); break;
	case A_HELP: { const char *av[] = { "wayhorn-help", "Disk Management", NULL }; spawn_cmd(av); break; }
	case A_ABOUT: { const char *av[] = { "wayhorn-dialog", "--about", "Disk Management", "--icon", "wayhorn-diskmgmt", "--text=A recreation of the Disk Management console of Windows Vista (diskmgmt.msc), with GParted's queue of operations and its Resize/Move, for the disks and file systems of Linux.", NULL }; spawn_cmd(av); break; }
	case A_OPEN: if (p->mount[0]) { const char *av[] = { "wayhorn-explorer", p->mount, NULL }; spawn_cmd(av); break; } /* fall through */
	case A_MOUNT: case A_UNMOUNT: snprintf(J.arg, sizeof J.arg, "%s", a == A_UNMOUNT ? "unmount" : "mount"); snprintf(J.arg2, sizeof J.arg2, "%s", p->name); wait_act = a; if (job_start(J_MOUNT)) dlg_open(DK_WAIT, draw_wait, "Disk Management", 375, 84); break;
	case A_ACTIVE: { struct op *o = op_new("active", d, p->start, p->size); if (o) { snprintf(o->text, sizeof o->text, "Mark %s as active", n); op_done(); } break; }
	case A_CHECK: { struct op *o = op_new("check", d, p->start, p->size); if (o) { snprintf(o->text, sizeof o->text, "Check %s for errors", n); op_done(); } break; }
	case A_DELETE: { struct op *o = op_new("delete", d, p->start, p->size); if (o) { snprintf(o->text, sizeof o->text, "Delete %s", n); op_done(); sel.d = -1; } break; }
	case A_LABEL: take(); memset(F, 0, sizeof F); nf = 1; snprintf(F[0].t, sizeof F[0].t, "%s", DP.label); dlg_open(DK_LABEL, draw_label, "Change Volume Label", 380, 124); break;
	case A_TYPE: take(); nf = 0; type_i = -1; { int k = 0; for (int i = 0; i < NTYPES; i++) { if (!type_has(i)) continue; k++; const char *t = !strcmp(DD.pt, "gpt") ? types[i].gpt : types[i].mbr; if (!strcasecmp(t, DP.type + (strncmp(DP.type, "0x", 2) ? 0 : 2))) type_i = i; } dlg_open(DK_TYPE, draw_type, "Change Partition Type", 320, 100 + k * 21); } break;
	case A_FORMAT: { take(); memset(F, 0, sizeof F); nf = 1; snprintf(F[0].t, sizeof F[0].t, "%s", DP.label); fs_list(false, DP.size); for (int i = 0; i < nfsl; i++) if (fsl[i] >= 0 && !strcmp(fss[fsl[i]].id, DP.fs)) fs_i = i; if (fsl[0] < 0) { show_box("No program that makes file systems is installed, or the volume is too small.", 1); break; } quick = true; char t[240]; snprintf(t, sizeof t, "Format %s", n); dlg_open(DK_FORMAT, draw_format, t, 318, 200); break; }
	case A_EXTEND: case A_SHRINK: case A_RESIZE: sized(a); break;
	case A_NEW: new_volume(false); break; case A_NEWEXT: new_volume(true); break;
	case A_INIT: case A_GPT: case A_MBR: take(); nf = 0; type_i = a == A_GPT || (a == A_INIT && (DD.size > 4294967296LL || access("/sys/firmware/efi", F_OK) == 0)); dlg_open(DK_INIT, draw_init, a == A_INIT ? "Initialize Disk" : "New Partition Table", 400, 290); break;
	case A_PROPS: take(); nf = 0; page = p ? 0 : 1; { char t[260]; snprintf(t, sizeof t, "%s Properties", p ? n : DD.model[0] ? DD.model : DD.name); dlg_open(DK_PROPS, draw_props, t, 420, 372); } break;
	case A_APPLY: nf = 0; ap_state = 0; dlg_open(DK_APPLY, draw_apply, "Apply Pending Operations", 520, 440); break;
	case A_UNDO: n_ops--; rebuild(); break;
	case A_CLEAR: n_ops = 0; rebuild(); break;
	case A_VIEW_BOTH: show_list = show_graph = true; break; case A_VIEW_LIST: show_list = true; show_graph = false; break; case A_VIEW_GRAPH: show_graph = true; show_list = false; break;
	}
}
static void close_request(struct win *w) {
	if (w == &X) { win_close(&X); return; }
	if (w == &D) { if (dk == DK_WAIT || (dk == DK_APPLY && ap_state == 1)) return; dlg_close(); return; }
	if (J.kind == J_APPLY) { show_box("The operations are still being carried out. Closing now could damage the disk.", 0); return; }
	if (n_ops) { box_act = A_EXIT; show_box("There are pending operations that have not been applied. Close Disk Management without applying them?", 2); return; }
	G.running = false;
}
static void job_poll(void) {
	if (!J.kind || !J.done) return; __sync_synchronize(); const int k = J.kind; J.kind = J_NONE;
	if (k != J_MIN && !J.denied) real_m = J.m;
	if (k == J_APPLY) { ap_state = 2; if (!J.denied) cur = real_m; }          /* the queue stays in the box as a record until it is closed */
	else { dlg_close(); if (k == J_MIN) { if (J.ok) sized_open(wait_act, J.min); else if (!J.denied) show_box(J.err, 1); }
		else { rebuild(); if (!J.ok) show_box(J.err[0] ? J.err : "The volume could not be mounted or unmounted.", 1); else if (wait_act == A_OPEN) { struct part *p = sel_part(); if (p && p->mount[0]) do_action(A_OPEN); } } }
	redraw();
}

/* ---------- menus: xdg popups as Vista's ---------- */
struct mitem { const char *label; int act; bool sep_before, enabled, bold, radio; };
struct pop { struct wl_surface *surf; struct xdg_surface *xs; struct xdg_popup *xp; struct mitem items[28]; int n, w, h, hov; bool configured; };
static struct pop pop; static bool pop_open;
#define ITEM_H 22
static int tasks(struct mitem *it, int n, bool first_sep) {
	struct disk *d = sel_disk(); struct part *p = sel_part(); struct seg f; bool s = first_sep;
#define IT(l, a, sep) do { it[n++] = (struct mitem){ l, a, sep, can(a), false, false }; } while (0)
	if (sel.disk && d) { if (!d->pt[0]) IT("&Initialize Disk...", A_INIT, s); else { IT("New &GPT Partition Table...", A_GPT, s); IT("New &MBR Partition Table...", A_MBR, 0); } IT("&Properties", A_PROPS, 1); }
	else if (sel_free(&f)) { IT("New S&imple Volume...", A_NEW, s); if (d && !strcmp(d->pt, "dos")) IT("New &Extended Partition", A_NEWEXT, 0); }
	else if (p) {
		IT("&Open", A_OPEN, s); if (p->mount[0]) IT("&Unmount", A_UNMOUNT, 0); else IT("Moun&t", A_MOUNT, 0);
		if (d && !strcmp(d->pt, "dos")) IT("&Mark Partition as Active", A_ACTIVE, 1);
		IT("&Change Volume Label...", A_LABEL, !(d && !strcmp(d->pt, "dos"))); IT("Change Partition T&ype...", A_TYPE, 0); IT("&Format...", A_FORMAT, 0);
		IT("&Resize/Move Volume...", A_RESIZE, 1); IT("E&xtend Volume...", A_EXTEND, 0); IT("S&hrink Volume...", A_SHRINK, 0); IT("&Delete Volume...", A_DELETE, 0); IT("Chec&k for Errors", A_CHECK, 1); IT("&Properties", A_PROPS, 1);
	}
	return n;
}
static int build(int menu, struct mitem *it) {
	int n = 0;
	switch (menu) {
	case 0: IT("E&xit", A_EXIT, 0); break;
	case 1: IT("Re&fresh", A_REFRESH, 0); IT("&Apply All Operations...", A_APPLY, 1); IT("U&ndo Last Operation", A_UNDO, 0); IT("C&lear All Operations", A_CLEAR, 0); n = tasks(it, n, true); break;
	case 2: IT("Volume List and &Graphical View", A_VIEW_BOTH, 0); it[n - 1].radio = show_list && show_graph; IT("&Volume List", A_VIEW_LIST, 0); it[n - 1].radio = !show_graph; IT("G&raphical View", A_VIEW_GRAPH, 0); it[n - 1].radio = !show_list; break;
	case 3: IT("&Help Topics", A_HELP, 0); IT("&About Disk Management...", A_ABOUT, 1); break;
	case 9: n = tasks(it, 0, false); break;
	}
#undef IT
	return n;
}
static double row_y(const struct pop *p, int i) { double y = 3; for (int k = 0; k <= i; k++) y += (k ? ITEM_H : 0) + (k && p->items[k].sep_before ? 8 : 0); return y; }

/* ---------- input ---------- */
static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) { if (xkb_st) xkb_state_unref(xkb_st); if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0); xkb_st = xkb_state_new(xkb_map); munmap(map, size); } }
	close(fd);
}
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp); }
static struct wl_surface *kb_surf; static uint32_t rep_key; static double rep_at; static int rep_rate = 25, rep_delay = 500;
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)keys; last_serial = s; kb_surf = sf; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; rep_key = 0; }
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; rep_rate = r; rep_delay = del; }
static void r_clamp(void) {                              /* inside the space, whole MiB, never smaller than its files */
	const bool gr = fs_can(DP.fs, true), sh = fs_can(DP.fs, false) && !DP.used;
	if (!gr && r_size > DP.size) r_size = DP.size; if (!sh && r_size < DP.size) r_size = DP.size; if (r_size < r_min) r_size = r_min; if (r_size < MIB) r_size = MIB;
	if (r_size > r_hi - r_lo) r_size = r_hi - r_lo; if (!r_move) r_start = DP.start; if (r_start < r_lo) r_start = r_lo; if (r_start + r_size > r_hi) { if (r_move) r_start = r_hi - r_size; else r_size = r_hi - r_start; }
	if (r_start != DP.start) { r_start = r_start / MIB * MIB; if (r_start < r_lo) r_start = r_lo; }
}
static void field_changed(int f) {
	if (dk != DK_RESIZE) return; ll v = fnum(f) * MIB;
	if (f == 0) r_start = r_lo + v; else if (f == 1) r_size = v == DP.size / MIB * MIB ? DP.size : v; else r_size = r_hi - r_start - v;
	r_clamp();
	char keep[132]; snprintf(keep, sizeof keep, "%s", F[f].t); r_fields(); snprintf(F[f].t, sizeof F[f].t, "%s", keep);      /* what is being typed is left alone until the focus goes */
}
static void field_leave(void) { if (dk == DK_RESIZE) r_fields(); }
static void dlg_default(void) {
	if (dk == DK_WIZ) { if (!wiz_ok()) return; if (page == 3) wiz_finish(); else { page = page == 1 && want_ext ? 3 : page + 1; combo = -1; f_sel = true; focus_f = page == 2 ? 1 : 0; } }
	else if (dk == DK_PROPS || (dk == DK_APPLY && ap_state == 2)) dlg_close();
	else if (dk == DK_APPLY || dk == DK_WAIT) {}         /* Apply is never the default button */
	else { if (dk == DK_RESIZE && r_start == DP.start && r_size == DP.size) return; dlg_ok(); }
}
static void box_yes(void) { win_close(&X); if (box_act == A_EXIT) G.running = false; else if (box_act == A_REFRESH) { n_ops = 0; refresh(); } }
static void paint_pop(struct pop *p) {
	if (!p->configured) return;
	int w = p->w, h = p->h, stride = w * 4; size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-diskmgmt-menu", MFD_CLOEXEC); if (fd < 0) return;
	if (ftruncate(fd, size) < 0) { close(fd); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); if (data == MAP_FAILED) { close(fd); return; }
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size); struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buffer_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride); cairo_t *cr = cairo_create(cs);
	cairo_set_source_rgb(cr, 0.59, 0.59, 0.59); cairo_paint(cr); ui_set_face(cr); cairo_rectangle(cr, 1, 1, w - 2, h - 2); cairo_fill(cr); fill(cr, 28, 1, 1, h - 2, 0.89, 0.89, 0.89);
	for (int i = 0; i < p->n; i++) {
		struct mitem *m = &p->items[i]; double y = row_y(p, i);
		if (m->sep_before && i) fill(cr, 30, y - 4, w - 34, 1, 0.86, 0.86, 0.86);
		if (i == p->hov && m->enabled) ui_glass_hover(cr, 3, y, w - 6, ITEM_H, 3, 0);
		if (m->radio) { cairo_set_source_rgb(cr, ui_dark() ? 0.7 : 0.10, ui_dark() ? 0.75 : 0.14, ui_dark() ? 0.95 : 0.48); cairo_new_path(cr); cairo_arc(cr, 14, y + 11, 3.2, 0, 2 * M_PI); cairo_fill(cr); }
		double tc = m->enabled ? 0 : 0.54; ui_text_mn(cr, ui_font, m->label, 36, y + 3, w - 50, 0, tc, tc, tc, 1, false);
	}
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(p->surf, wb, 0, 0); wl_surface_damage_buffer(p->surf, 0, 0, w, h); wl_surface_commit(p->surf);
}
static void close_pop(void) { if (!pop_open) return; xdg_popup_destroy(pop.xp); xdg_surface_destroy(pop.xs); wl_surface_destroy(pop.surf); pop_open = false; menu_open = -1; if (ptr_surf == pop.surf) ptr_surf = NULL; }
static void popup_configure(void *d, struct xdg_popup *x, int32_t a, int32_t b, int32_t c, int32_t e) { (void)d; (void)x; (void)a; (void)b; (void)c; (void)e; }
static void popup_done(void *d, struct xdg_popup *x) { (void)d; (void)x; close_pop(); redraw(); }
static const struct xdg_popup_listener popup_listener = { .configure = popup_configure, .popup_done = popup_done };
static void pxs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { struct pop *p = d; xdg_surface_ack_configure(xs, serial); p->configured = true; paint_pop(p); }
static const struct xdg_surface_listener pxs_listener = { pxs_configure };
static void open_pop(int menu, int ax, int ay, int aw, int ah) {
	close_pop(); memset(&pop, 0, sizeof pop);
	pop.n = build(menu, pop.items); if (!pop.n) return;
	pop.items[0].sep_before = false;
	int mw = 120; for (int i = 0; i < pop.n; i++) { char pl[96]; int t = ui_text_width(ui_font, ui_strip_mn(pop.items[i].label, pl, sizeof pl)); if (t + 66 > mw) mw = t + 66; }
	pop.w = mw; pop.h = (int)(row_y(&pop, pop.n - 1) + ITEM_H + 3); pop.hov = -1;
	pop.surf = wl_compositor_create_surface(G.compositor); pop.xs = xdg_wm_base_get_xdg_surface(G.wm, pop.surf); xdg_surface_add_listener(pop.xs, &pxs_listener, &pop);
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(G.wm);
	xdg_positioner_set_size(pos, pop.w, pop.h); xdg_positioner_set_anchor_rect(pos, ax, ay, aw > 0 ? aw : 1, ah > 0 ? ah : 1);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT); xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
	pop.xp = xdg_surface_get_popup(pop.xs, M.xs, pos); xdg_positioner_destroy(pos);
	xdg_popup_add_listener(pop.xp, &popup_listener, NULL); xdg_popup_grab(pop.xp, G.seat, last_serial);
	wl_surface_commit(pop.surf); pop_open = true; menu_open = menu;
}
static void open_menu(int m) { open_pop(m, (int)menu_x[m] - 2, 1, 40, MENU_H - 2); }
static void step_sel(int by) {                           /* the arrows go through the volumes, the free spaces and back, from disk to disk */
	struct { int d; ll s; bool f; } all[600]; int n = 0, at = -1; static struct seg s[160];
	for (int i = 0; i < cur.nd; i++) { int k = segments(&cur.d[i], s, 160); for (int j = 0; j < k && n < 600; j++) { if (s[j].p >= 0 && cur.d[i].p[s[j].p].kind == K_EXTENDED) continue; if (sel.d == i && !sel.disk && sel.start == s[j].start && sel.free == s[j].free) at = n; all[n].d = i; all[n].s = s[j].start; all[n++].f = s[j].free; } }
	if (!n) return; at = at < 0 ? 0 : (at + by + n) % n; sel.d = all[at].d; sel.start = all[at].s; sel.free = all[at].f; sel.disk = false;
	int gh = (int)(graph_bottom() - graph_y()); if (sel.d * DISK_H < graph_top) graph_top = sel.d * DISK_H; if ((sel.d + 1) * DISK_H > graph_top + gh) graph_top = (sel.d + 1) * DISK_H - gh;
}
static void key_press(uint32_t key) {
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8); char u[16] = ""; xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
	const bool alt = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0, ctrl = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
	if (sym == XKB_KEY_KP_Enter) sym = XKB_KEY_Return;
	if (X.open) { if (sym == XKB_KEY_Escape || sym == XKB_KEY_Return) win_close(&X); else if (box_kind == 2 && (sym == XKB_KEY_y || sym == XKB_KEY_Y)) box_yes(); else if (sym == XKB_KEY_n) win_close(&X); redraw(); return; }
	if (D.open) {
		if (sym == XKB_KEY_Escape) { if (combo >= 0) combo = -1; else close_request(&D); }
		else if (dk == DK_APPLY && !ap_state && alt && (sym == XKB_KEY_a || sym == XKB_KEY_A)) dlg_ok();
		else if (sym == XKB_KEY_Return) { if (combo >= 0) combo = -1; else { field_leave(); dlg_default(); } }
		else if (nf && focus_f < nf && !(dk == DK_WIZ && page != 1 && page != 2) && !(dk == DK_WIZ && focus_f != page - 1)) {
			char *t = F[focus_f].t; size_t n = strlen(t);
			if (sym == XKB_KEY_Tab) { field_leave(); if (dk == DK_RESIZE) { focus_f = (focus_f + 1) % 3; if (!focus_f && !r_move) focus_f = 1; } f_sel = true; }
			else if (ctrl && (sym == XKB_KEY_a || sym == XKB_KEY_A)) f_sel = true;
			else if (sym == XKB_KEY_BackSpace || sym == XKB_KEY_Delete || (ctrl && sym == XKB_KEY_u)) { if (f_sel || ctrl) t[0] = 0; else if (n && sym == XKB_KEY_BackSpace) { do n--; while (n && ((unsigned char)t[n] & 0xc0) == 0x80); t[n] = 0; } f_sel = false; field_changed(focus_f); }
			else if (sym == XKB_KEY_End || sym == XKB_KEY_Right) f_sel = false;
			else if (!ctrl && !alt && (unsigned char)u[0] >= 32 && u[0] != 127 && (!F[focus_f].num || (u[0] >= '0' && u[0] <= '9'))) {
				if (f_sel) { t[0] = 0; n = 0; } f_sel = false; if (n + strlen(u) < (F[focus_f].num ? 11u : 65u)) strcat(t, u); field_changed(focus_f); }
		}
		redraw(); return;
	}
	if (pop_open) {
		if (sym == XKB_KEY_Escape) close_pop();
		else if (sym == XKB_KEY_Down || sym == XKB_KEY_Up) { int k = pop.hov; for (int i = 0; i < pop.n; i++) { k = sym == XKB_KEY_Down ? (k + 1) % pop.n : (k <= 0 ? pop.n : k) - 1; if (pop.items[k].enabled) break; } pop.hov = k; paint_pop(&pop); return; }
		else if ((sym == XKB_KEY_Left || sym == XKB_KEY_Right) && menu_open >= 0 && menu_open < 4) open_menu((menu_open + (sym == XKB_KEY_Right ? 1 : 3)) % 4);
		else if (sym == XKB_KEY_Return && pop.hov >= 0 && pop.items[pop.hov].enabled) { int a = pop.items[pop.hov].act; close_pop(); do_action(a); }
		redraw(); return;
	}
	if (alt && (sym == XKB_KEY_f || sym == XKB_KEY_F)) open_menu(0); else if (alt && (sym == XKB_KEY_a || sym == XKB_KEY_A)) open_menu(1); else if (alt && (sym == XKB_KEY_v || sym == XKB_KEY_V)) open_menu(2); else if (alt && (sym == XKB_KEY_h || sym == XKB_KEY_H)) open_menu(3);
	else if (alt && sym == XKB_KEY_F4) close_request(&M);
	else if (sym == XKB_KEY_F5) do_action(A_REFRESH); else if (sym == XKB_KEY_F1) do_action(A_HELP); else if (ctrl && sym == XKB_KEY_z) do_action(A_UNDO); else if (sym == XKB_KEY_Delete) do_action(A_DELETE);
	else if (alt && sym == XKB_KEY_Return) do_action(A_PROPS); else if (sym == XKB_KEY_Return) do_action(sel_free(&(struct seg){ 0 }) ? A_NEW : sel_part() ? A_OPEN : A_PROPS);
	else if (sym == XKB_KEY_Right || sym == XKB_KEY_Down) step_sel(1); else if (sym == XKB_KEY_Left || sym == XKB_KEY_Up) step_sel(-1);
	else if (sym == XKB_KEY_Menu) open_pop(9, LABEL_W + 40, (int)graph_y() + 40, 1, 1);
	redraw();
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)time; last_serial = serial; if (state != WL_KEYBOARD_KEY_STATE_PRESSED) { if (key == rep_key) rep_key = 0; return; }
	if (!xkb_st) return; rep_key = 0; xkb_keysym_t s = xkb_state_key_get_one_sym(xkb_st, key + 8);
	if (rep_rate > 0 && xkb_keymap_key_repeats(xkb_map, key + 8) && s != XKB_KEY_Return && s != XKB_KEY_Escape && s != XKB_KEY_Delete && s != XKB_KEY_F5) { rep_key = key; rep_at = now_ms_d() + rep_delay; }
	key_press(key);
}
static const struct wl_keyboard_listener kb_listener = { .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat };
static void pop_hover_at(double y) { int row = -1; for (int i = 0; i < pop.n; i++) { double ry = row_y(&pop, i); if (y >= ry && y < ry + ITEM_H) row = i; } if (row != pop.hov) { pop.hov = row; paint_pop(&pop); } }
static void status_for(int h) {
	static const char *tip[] = { [A_HELP] = "Help", [A_REFRESH] = "Read the disks again", [A_DELETE] = "Delete the selected volume", [A_PROPS] = "Properties of the selection", [A_OPEN] = "Open the selected volume", [A_RESIZE] = "Resize or move the selected volume", [A_UNDO] = "Undo the last operation", [A_APPLY] = "Carry out the pending operations" };
	status_text[0] = 0; if (h >= H_TB0 && h < H_TB0 + NTB) { int a = tb[h - H_TB0].act; if (a <= A_UNDO && a < (int)(sizeof tip / sizeof *tip) && tip[a]) snprintf(status_text, sizeof status_text, "%s", tip[a]); }
}
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; last_serial = s; ptr_surf = sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); if (pop_open && sf == pop.surf) pop_hover_at(py); else { struct win *w = win_of(sf); hover = w ? hit_at(w) : -1; redraw(); } }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; if (sf == ptr_surf) ptr_surf = NULL; hover = -1; redraw(); }
static void scroll_to(int id) {
	if (id == H_LSCROLL) { int n = list_rows(), nv = (int)((list_bottom() - BODY_Y - COLH - 4) / ROW); list_top = (int)((py - BODY_Y - 24) / (list_bottom() - BODY_Y - 48) * (n - nv) + 0.5); }
	else graph_top = (int)((py - graph_y() - 24) / (graph_bottom() - graph_y() - 48) * (cur.nd * DISK_H + 6 - (graph_bottom() - graph_y())));
	clamp_scroll();
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (pop_open && ptr_surf == pop.surf) { pop_hover_at(py); return; }
	struct win *w = win_of(ptr_surf); if (!w) return;
	if (mouse_down && w == &M && press == H_SPLIT) { split_y = (int)py; clamp_scroll(); paint(&M); return; }
	if (mouse_down && w == &M && (press == H_LSCROLL || press == H_GSCROLL)) { scroll_to(press); paint(&M); return; }
	if (mouse_down && w == &D && dk == DK_RESIZE && press >= H_BAR_L && press <= H_BAR_M) {
		ll v = r_lo + (ll)((px - r_grab - BAR_X) / BAR_W * (double)(r_hi - r_lo)); const ll end = r_start + r_size; v = (v + MIB / 2) / MIB * MIB;
		if (press == H_BAR_M) r_start = v; else if (press == H_BAR_R) r_size = v - r_start;
		else { if (v < r_lo) v = r_lo; ll z = end - v; const ll lim = r_min > MIB ? r_min : MIB; if (z < lim) z = lim; const bool gr = fs_can(DP.fs, true), sh = fs_can(DP.fs, false); if ((!gr && z > DP.size) || (!sh && z < DP.size)) z = DP.size; r_start = end - z; r_size = z; }
		r_clamp(); r_fields(); paint(&D); return;
	}
	int h = hit_at(w);
	if (pop_open && menu_open >= 0 && menu_open < 4 && w == &M && h >= H_MENU0 && h < H_MENU0 + 4 && h - H_MENU0 != menu_open) open_menu(h - H_MENU0);
	if (h != hover) { hover = h; if (w == &M) status_for(h); paint(w); }
}
static void sel_from(int h) {
	struct seg s[160];
	if (h >= H_SEG0) { sel.d = (h - H_SEG0) / 200; int i = (h - H_SEG0) % 200; if (sel.d < cur.nd && i < segments(&cur.d[sel.d], s, 160)) { sel.start = s[i].start; sel.free = s[i].free; sel.disk = false; } }
	else if (h >= H_ROW0) { sel.d = (h - H_ROW0) / MAXP; sel.start = cur.d[sel.d].p[(h - H_ROW0) % MAXP].start; sel.free = sel.disk = false; }
	else { sel.d = h - H_DISK0; sel.disk = true; sel.free = false; }
}
static void dlg_click(int h) {
	if (combo >= 0) { if (h >= H_ITEM0 && h < H_ITEM0 + 16) { if (combo) au_i = h - H_ITEM0; else { fs_i = h - H_ITEM0; if (!au_ok(aus[au_i])) au_i = 0; } combo = -1; return; } if (h != H_COMBO0 + combo) { combo = -1; return; } }
	switch (h) {
	case H_OK: field_leave(); dlg_ok(); return; case H_CANCEL: close_request(&D); return;
	case H_NEXT: dlg_default(); return; case H_BACK: page = page == 3 && want_ext ? 1 : page - 1; combo = -1; focus_f = page == 2 ? 1 : 0; f_sel = true; return;
	case H_STOP: J.stop = true; return; case H_QUICK: quick = !quick; return;
	}
	if (h >= H_COMBO0 && h < H_COMBO0 + 2) combo = combo == h - H_COMBO0 ? -1 : h - H_COMBO0;
	else if (h >= H_RADIO0 && h < H_RADIO0 + 12) type_i = h - H_RADIO0;
}
static double last_click; static int last_hit = -1;
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)t; last_serial = serial; const bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (pop_open && ptr_surf == pop.surf) { if (!down && pop.hov >= 0 && pop.items[pop.hov].enabled) { int a = pop.items[pop.hov].act; close_pop(); do_action(a); redraw(); } return; }
	struct win *w = win_of(ptr_surf); if (!w) return; if (button == BTN_LEFT) mouse_down = down;
	if ((X.open && w != &X) || (D.open && w == &M)) { press = -1; return; }                    /* a box waits for its answer */
	int h = hit_at(w);
	if (button == BTN_RIGHT && down && w == &M && h >= H_DISK0) { sel_from(h); redraw(); open_pop(9, (int)px, (int)py, 1, 1); return; }
	if (button != BTN_LEFT) return;
	if (down) {
		press = h; if (w == &M) {
			if (h >= H_MENU0 && h < H_MENU0 + 4) { if (menu_open == h - H_MENU0) close_pop(); else open_menu(h - H_MENU0); press = -1; }
			else if (h >= H_DISK0) { sel_from(h); double now = now_ms_d(); if (h == last_hit && now - last_click < ui_double_click_ms()) { last_hit = -1; do_action(sel.disk ? A_PROPS : sel.free ? A_NEW : can(A_OPEN) ? A_OPEN : A_PROPS); } else { last_hit = h; last_click = now; } press = -1; }
			else if (h == H_LSCROLL || h == H_GSCROLL) scroll_to(h);
		} else if (w == &D) {
			if (h >= H_F0 && h < H_F0 + 3) { field_leave(); combo = -1; if (dk != DK_RESIZE || h != H_F0 || r_move) { f_sel = focus_f != h - H_F0; focus_f = h - H_F0; } press = -1; }
			else if (h == H_BAR_L) r_grab = px - r_px(r_start); else if (h == H_BAR_R) r_grab = px - r_px(r_start + r_size); else if (h == H_BAR_M) r_grab = px - r_px(r_start);
		}
	} else {
		if (press >= 0 && press == h) {
			if (w == &X) { if (h == H_X_YES) box_yes(); else if (h == H_X_OK || h == H_X_NO) win_close(&X); }
			else if (w == &D) dlg_click(h);
			else if (h >= H_TB0 && h < H_TB0 + NTB) do_action(tb[h - H_TB0].act);
			else if (h == H_PEND_APPLY) do_action(A_APPLY); else if (h == H_PEND_UNDO) do_action(A_UNDO); else if (h == H_PEND_CLEAR) do_action(A_CLEAR);
		}
		press = -1;
	}
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
	(void)d; (void)p; (void)t; if (a != WL_POINTER_AXIS_VERTICAL_SCROLL || !M.open || ptr_surf != M.s) return; const int s = wl_fixed_to_double(v) > 0 ? 1 : -1;
	if (show_list && py < list_bottom()) list_top += s * 3; else graph_top += s * 41; clamp_scroll(); paint(&M);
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
static cairo_surface_t *cut(cairo_surface_t *strip, int i) {         /* one 16 px picture of a toolbar strip */
	if (!strip) return NULL; cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 16, 16); cairo_t *c = cairo_create(o);
	cairo_set_source_surface(c, strip, -16 * i, 0); cairo_paint(c); cairo_destroy(c); return o;
}
int main(int argc, char **argv) {
	if (argc > 1 && !strcmp(argv[1], "--helper")) return helper_main();
	signal(SIGPIPE, SIG_IGN); ui_init(); ui_dark_text(true);
	via_helper = getenv("WAYHORN_DISKMGMT_HELPER") || access("/run/udev/data", F_OK);      /* without udev only root sees what is on the disks */
	if (via_helper && !helper_start()) return 1;
	cairo_surface_t *strip = png("services/mmc_toolbar.png"), *tasks_png = png("diskmgmt/tasks.png"), *obj = png("diskmgmt/objects.png");
	for (int i = 0; i < 19; i++) { ic_mmc[i] = cut(strip, i); ic_mmc_g[i] = greyed(ic_mmc[i]); }
	for (int i = 0; i < 6; i++) { ic_task[i] = cut(tasks_png, i); ic_task_g[i] = greyed(ic_task[i]); }
	for (int i = 0; i < 13; i++) ic_obj[i] = cut(obj, i);
	ic_wizard = png("diskmgmt/wizard.png"); ic_app = ui_icon_or_app("wayhorn-diskmgmt", 32);
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS); G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display); wl_registry_add_listener(reg, &reg_listener, NULL); wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);
	win_open(&M, draw_main, "Disk Management", 860, 620, false, NULL); refresh();
	for (int i = 0; i < cur.nd && sel.d < 0; i++) if (cur.d[i].np) { sel.d = i; sel.start = cur.d[i].p[0].start; }
	G.running = true;
	while (G.running) {
		wl_display_flush(G.display); if (!wl_loop_prepare(G.display)) break;
		int ms = J.kind ? 40 : -1; if (rep_key) { double l = rep_at - now_ms_d(); if (l < 0) l = 0; if (ms < 0 || l < ms) ms = (int)l; }
		wl_display_flush(G.display); struct pollfd pf = { wl_display_get_fd(G.display), POLLIN, 0 };
		if (poll(&pf, 1, ms) > 0) wl_display_read_events(G.display); else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		if (rep_key && xkb_st && now_ms_d() >= rep_at) { rep_at = now_ms_d() + 1000.0 / (rep_rate > 0 ? rep_rate : 25); key_press(rep_key); }
		if (J.kind) { job_poll(); paint(&D); }
	}
	if (hp_in) { fclose(hp_in); hp_in = NULL; if (hp_pid > 0) waitpid(hp_pid, NULL, 0); }
	return 0;
}
