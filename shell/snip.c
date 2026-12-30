/* wayhorn-snip: the Snipping Tool of Windows Vista.
 *
 *   wayhorn-snip                 the small window (New, Cancel, Options)
 *   wayhorn-snip --mode MODE     start a snip at once; MODE is free, rect, window or full (also bound to Print Screen)
 *
 * New freezes the screen under a white fog (the tool's own window steps aside), you drag around what you want (a
 * rectangle or a free-form shape), click a window, or take the whole screen; the snip opens in the editor with a red
 * selection outline, a pen, a highlighter and an eraser, and is copied to the clipboard. Save Snip writes a PNG.
 *
 * Capturing uses grim (wlr-screencopy); windows come from the compositor ("windows dump"); the clipboard is wl-copy;
 * the Save As dialog is wayhorn-dialog. The window art comes from your own Vista install (tools/extract-snip-assets.sh). */
#define _GNU_SOURCE
#include <cairo.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

enum { M_FREE, M_RECT, M_WINDOW, M_FULL };
static const char *mode_names[] = { "Free-form Snip", "Rectangular Snip", "Window Snip", "Full-screen Snip" };
enum { T_NONE, T_PEN, T_HILITE, T_ERASER };
enum { ST_IDLE, ST_SELECT, ST_EDIT };

#define MAX_OUT 8
#define MAX_WIN 64

struct out {
	struct wl_output *wo;
	uint32_t gname;
	char name[64];
	int lx, ly, lw, lh;                   /* layout rectangle (from the compositor) */
	struct wl_surface *surf;
	struct zwlr_layer_surface_v1 *ls;
	int w, h;
	bool configured;
	cairo_surface_t *bg;                  /* the frozen screen under the fog, built once */
	struct {                              /* two persistent buffers: only what changed is repainted */
		struct wl_buffer *b; void *data; size_t size; bool busy, init;
		int rx, ry, rw, rh;               /* where this buffer last drew the selection */
	} pb[2];
	struct wl_callback *frame_cb;
	bool want;
};
struct wrect { int x, y, w, h; char title[96]; };
struct stroke { double *p; int n, cap; int kind; /* 0 pen, 1 highlighter, 2 selection outline */ uint32_t rgb; bool closed; };

static struct {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct xdg_wm_base *wm;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct out outs[MAX_OUT];
	int n_outs;
	/* the tool window */
	struct wl_surface *surf;
	struct xdg_surface *xsurf;
	struct xdg_toplevel *top;
	int w, h;
	bool configured;
	/* a menu popup */
	struct wl_surface *psurf;
	struct xdg_surface *pxsurf;
	struct xdg_popup *popup;
	int pw, ph, pmenu, phover;
	bool pconfigured;
	/* state */
	int state, mode, tool;
	bool running, dirty, pdirty;
	struct wl_surface *ptr_surf;
	uint32_t ptr_serial;
	double px, py;                        /* pointer, in the surface it is over */
	uint32_t last_serial;
} G = { .mode = M_RECT, .tool = T_PEN, .state = ST_IDLE };

/* options (the Options dialog of the real tool, kept in ~/.config/wayhorn/snip) */
static struct { bool copy, overlay, show_ink, hide_text; int ink; } opt = { true, true, true, false, 0 };
static const uint32_t ink_rgb[] = { 0xff0000, 0x0000ff, 0x000000, 0x00a000 };
static const char *ink_names[] = { "Red Pen", "Blue Pen", "Black Pen", "Green Pen" };
static int pen_color = 1;                  /* Vista's default pen is blue */

/* the frozen screen and the snip */
static cairo_surface_t *shot;             /* every output, as grim captured it */
static int bx, by, bw, bh;                 /* its rectangle in layout coordinates */
static double sc = 1;                      /* screenshot pixels per layout unit */
static struct wrect wins[MAX_WIN];
static int n_wins, hover_win = -1;
static cairo_surface_t *snip;              /* the captured image */
static struct stroke *strokes;
static int n_strokes;
static bool dirty_snip;                    /* has ink/unsaved changes since the last save */
static double disp_scale = 1;              /* snip pixels -> editor pixels */
static int sel_out = -1;
static bool dragging;
static double sx0, sy0, sx1, sy1;          /* rectangle selection, layout coordinates */
static double *fpath; static int fn, fcap; /* free-form path, layout coordinates */
static char status_text[160];

/* assets */
static cairo_surface_t *a_main, *a_main_dis, *a_edit, *a_app;

static cairo_surface_t *load_png(const char *rel) {
	char path[600];
	snprintf(path, sizeof path, "%s/snip/%s", ui_assets_dir(), rel);
	cairo_surface_t *s = cairo_image_surface_create_from_png(path);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
	return s;
}

/* ---------- small helpers ---------- */

static void col(cairo_t *cr, uint32_t rgb, double a) {
	cairo_set_source_rgba(cr, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, a);
}
static void text(cairo_t *cr, const char *s, double x, double y, double w, int align, uint32_t rgb) {
	ui_text(cr, ui_font, s, x, y, w, align, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, 1, false);
}
static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}
static bool inr(double x, double y, double rx, double ry, double rw, double rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }

static void config_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/snip", home ? home : ".");
}
static void load_options(void) {
	char p[600], line[128];
	config_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		int v;
		if (sscanf(line, "copy=%d", &v) == 1) opt.copy = v;
		else if (sscanf(line, "overlay=%d", &v) == 1) opt.overlay = v;
		else if (sscanf(line, "showink=%d", &v) == 1) opt.show_ink = v;
		else if (sscanf(line, "hidetext=%d", &v) == 1) opt.hide_text = v;
		else if (sscanf(line, "ink=%d", &v) == 1 && v >= 0 && v < 4) opt.ink = v;
		else if (sscanf(line, "pen=%d", &v) == 1 && v >= 0 && v < 4) pen_color = v;
	}
	fclose(f);
}
static void save_options(void) {
	char p[600], d[600];
	config_path(p, sizeof p);
	snprintf(d, sizeof d, "%s", p);
	*strrchr(d, '/') = 0;
	mkdir(d, 0755);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "copy=%d\noverlay=%d\nshowink=%d\nhidetext=%d\nink=%d\npen=%d\n", opt.copy, opt.overlay, opt.show_ink, opt.hide_text, opt.ink, pen_color);
	fclose(f);
}

/* ---------- shm buffers ---------- */

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) {
	struct buf *buf = data;
	wl_buffer_destroy(b);
	munmap(buf->data, buf->size);
	free(buf);
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

typedef void (*draw_fn)(cairo_t *cr, int w, int h, void *user);
static void paint_surface(struct wl_surface *surf, int w, int h, bool clear, draw_fn draw, void *user) {
	if (w <= 0 || h <= 0) return;
	int stride = w * 4;
	size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-snip", MFD_CLOEXEC);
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
	if (clear) { cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_paint(cr); cairo_set_operator(cr, CAIRO_OPERATOR_OVER); }
	draw(cr, w, h, user);
	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);
	wl_surface_attach(surf, wb, 0, 0);
	wl_surface_damage_buffer(surf, 0, 0, w, h);
	wl_surface_commit(surf);
}

/* ---------- ink ---------- */

static struct stroke *stroke_new(int kind, uint32_t rgb) {
	strokes = realloc(strokes, sizeof *strokes * (n_strokes + 1));
	struct stroke *s = &strokes[n_strokes++];
	memset(s, 0, sizeof *s);
	s->kind = kind; s->rgb = rgb;
	return s;
}
static void stroke_add(struct stroke *s, double x, double y) {
	if (s->n >= s->cap) { s->cap = s->cap ? s->cap * 2 : 64; s->p = realloc(s->p, sizeof(double) * 2 * s->cap); }
	s->p[2 * s->n] = x; s->p[2 * s->n + 1] = y; s->n++;
}
static void strokes_clear(void) {
	for (int i = 0; i < n_strokes; i++) free(strokes[i].p);
	free(strokes); strokes = NULL; n_strokes = 0;
}
static void draw_strokes(cairo_t *cr, double scale) {
	cairo_save(cr);
	cairo_scale(cr, scale, scale);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	for (int i = 0; i < n_strokes; i++) {
		struct stroke *s = &strokes[i];
		if (s->n < 1) continue;
		cairo_new_path(cr);
		cairo_move_to(cr, s->p[0], s->p[1]);
		if (s->n == 1) cairo_line_to(cr, s->p[0] + 0.01, s->p[1]);
		for (int k = 1; k < s->n; k++) cairo_line_to(cr, s->p[2 * k], s->p[2 * k + 1]);
		if (s->closed) cairo_close_path(cr);
		if (s->kind == 1) { col(cr, s->rgb, 0.4); cairo_set_line_width(cr, 14 / scale); }
		else if (s->kind == 2) { col(cr, s->rgb, 1); cairo_set_line_width(cr, 1.5 / scale); }
		else { col(cr, s->rgb, 1); cairo_set_line_width(cr, 2.2 / scale); }
		cairo_stroke(cr);
	}
	cairo_restore(cr);
}
static void erase_at(double x, double y) { /* strokes (not the pixels) within reach disappear, like the real eraser */
	double r = 7 / disp_scale;
	for (int i = n_strokes - 1; i >= 0; i--) {
		struct stroke *s = &strokes[i];
		bool hit = false;
		for (int k = 0; k < s->n && !hit; k++) {
			double ax = s->p[2 * k], ay = s->p[2 * k + 1];
			double bx2 = s->p[2 * ((k + 1) % s->n)], by2 = s->p[2 * ((k + 1) % s->n) + 1];
			if (k + 1 == s->n && !s->closed) { bx2 = ax; by2 = ay; }
			double dx = bx2 - ax, dy = by2 - ay, l2 = dx * dx + dy * dy, t = l2 > 0 ? ((x - ax) * dx + (y - ay) * dy) / l2 : 0;
			t = t < 0 ? 0 : t > 1 ? 1 : t;
			double qx = ax + t * dx - x, qy = ay + t * dy - y;
			hit = qx * qx + qy * qy <= r * r;
		}
		if (hit) { free(s->p); memmove(s, s + 1, sizeof *s * (n_strokes - i - 1)); n_strokes--; dirty_snip = true; }
	}
}

/* ---------- capture ---------- */

static void send_cmd(const char *cmd) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	snprintf(addr.sun_path, sizeof addr.sun_path, "%s/wayhorn-compositor.%s.sock", rt ? rt : "/tmp", disp ? disp : "0");
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return;
	sendto(fd, cmd, strlen(cmd), 0, (struct sockaddr *)&addr, sizeof addr);
	close(fd);
}

/* the compositor's list of outputs and visible windows */
static void read_layout(void) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	char path[512], line[256];
	snprintf(path, sizeof path, "%s/wayhorn-windows.%s", rt ? rt : "/tmp", disp ? disp : "0");
	unlink(path);
	send_cmd("windows dump");
	FILE *f = NULL;
	for (int i = 0; i < 40 && !(f = fopen(path, "r")); i++) usleep(10000);
	n_wins = 0;
	int minx = 1 << 30, miny = 1 << 30, maxx = -(1 << 30), maxy = -(1 << 30);
	if (f) {
		while (fgets(line, sizeof line, f)) {
			char name[64];
			int x, y, w, h;
			if (sscanf(line, "O %63s %d %d %d %d", name, &x, &y, &w, &h) == 5) {
				for (int i = 0; i < G.n_outs; i++)
					if (!strcmp(G.outs[i].name, name)) { G.outs[i].lx = x; G.outs[i].ly = y; G.outs[i].lw = w; G.outs[i].lh = h; }
				if (x < minx) minx = x;
				if (y < miny) miny = y;
				if (x + w > maxx) maxx = x + w;
				if (y + h > maxy) maxy = y + h;
			} else if (sscanf(line, "W %d %d %d %d %n", &x, &y, &w, &h, &(int){0}) >= 4 && n_wins < MAX_WIN) {
				struct wrect *r = &wins[n_wins++];
				r->x = x; r->y = y; r->w = w; r->h = h;
				const char *t = line + 2;
				for (int k = 0; k < 4; k++) { while (*t == ' ') t++; while (*t && *t != ' ') t++; }
				while (*t == ' ') t++;
				snprintf(r->title, sizeof r->title, "%s", t);
				r->title[strcspn(r->title, "\n")] = 0;
			}
		}
		fclose(f);
	}
	if (minx > maxx) { minx = 0; miny = 0; maxx = G.outs[0].w; maxy = G.outs[0].h; }
	bx = minx; by = miny; bw = maxx - minx; bh = maxy - miny;
}

static bool grab_screen(void) {
	int p[2];
	if (pipe(p) < 0) return false;
	pid_t pid = fork();
	if (pid == 0) { /* PPM is raw pixels: no PNG compression on a multi-monitor screen */
		dup2(p[1], 1); close(p[0]); close(p[1]);
		execlp("grim", "grim", "-t", "ppm", "-", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	size_t cap = 1 << 24, len = 0;
	unsigned char *buf = malloc(cap);
	for (;;) {
		if (len == cap) { cap *= 2; buf = realloc(buf, cap); }
		ssize_t n = read(p[0], buf + len, cap - len);
		if (n <= 0) break;
		len += n;
	}
	close(p[0]);
	int st = 0;
	waitpid(pid, &st, 0);
	int w, h, off = 0;
	if (len < 16 || sscanf((char *)buf, "P6 %d %d 255%n", &w, &h, &off) < 2 || off <= 0) { free(buf); return false; }
	off++; /* the single whitespace after the maxval */
	if ((size_t)off + (size_t)w * h * 3 > len) { free(buf); return false; }
	if (shot) cairo_surface_destroy(shot);
	shot = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	uint32_t *dst = (uint32_t *)cairo_image_surface_get_data(shot);
	int stride = cairo_image_surface_get_stride(shot) / 4;
	const unsigned char *src = buf + off;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++, src += 3) dst[y * stride + x] = 0xff000000u | src[0] << 16 | src[1] << 8 | src[2];
	cairo_surface_mark_dirty(shot);
	free(buf);
	sc = bw > 0 ? (double)w / bw : 1;
	return true;
}

/* the window stands aside while the screen is captured */
static void win_close(void);
static void win_open(int w, int h);

/* ---------- the snip ---------- */

static void set_snip(cairo_surface_t *s) {
	if (snip) cairo_surface_destroy(snip);
	snip = s;
	strokes_clear();
	dirty_snip = false;
}

/* crop the screenshot to a rectangle (layout coordinates), optionally keeping only the inside of a polygon */
static cairo_surface_t *crop(double x, double y, double w, double h, const double *poly, int npoly) {
	/* the edges go to whole pixels of the capture: the pointer's positions have fractions, and a fractional offset made cairo
	   resample the whole snip (blurred text, soft edges) */
	double x0 = floor((x - bx) * sc + 0.5), y0 = floor((y - by) * sc + 0.5), x1 = floor((x + w - bx) * sc + 0.5), y1 = floor((y + h - by) * sc + 0.5);
	int iw = (int)(x1 - x0), ih = (int)(y1 - y0);
	if (iw < 1) iw = 1;
	if (ih < 1) ih = 1;
	x = bx + x0 / sc; y = by + y0 / sc;
	cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, iw, ih);
	cairo_t *cr = cairo_create(out);
	if (poly) { col(cr, 0xffffff, 1); cairo_paint(cr); }
	if (poly) {
		cairo_move_to(cr, (poly[0] - x) * sc, (poly[1] - y) * sc);
		for (int i = 1; i < npoly; i++) cairo_line_to(cr, (poly[2 * i] - x) * sc, (poly[2 * i + 1] - y) * sc);
		cairo_close_path(cr);
		cairo_clip(cr);
	}
	cairo_set_source_surface(cr, shot, -x0, -y0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);   /* a copy of the pixels, never a resample */
	cairo_paint(cr);
	cairo_destroy(cr);
	return out;
}

static void render_snip(cairo_t *cr, double scale) {
	cairo_save(cr);
	cairo_scale(cr, scale, scale);
	cairo_set_source_surface(cr, snip, 0, 0);
	cairo_paint(cr);
	cairo_restore(cr);
	draw_strokes(cr, scale);
}

static pid_t spawn_pipe_stdin(const char *file, char *const argv[]) {
	pid_t pid = fork();
	if (pid == 0) {
		int fd = open(file, O_RDONLY);
		if (fd >= 0) { dup2(fd, 0); close(fd); }
		int nul = open("/dev/null", O_WRONLY);
		if (nul >= 0) { dup2(nul, 1); dup2(nul, 2); }
		setsid();
		execvp(argv[0], argv);
		_exit(127);
	}
	return pid;
}

static bool write_png(const char *path) {
	if (!snip) return false;
	int w = cairo_image_surface_get_width(snip), h = cairo_image_surface_get_height(snip);
	cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	cairo_t *cr = cairo_create(out);
	render_snip(cr, 1);
	cairo_destroy(cr);
	bool ok = cairo_surface_write_to_png(out, path) == CAIRO_STATUS_SUCCESS;
	cairo_surface_destroy(out);
	return ok;
}

static void copy_to_clipboard(void) {
	const char *rt = getenv("XDG_RUNTIME_DIR");
	char path[512];
	snprintf(path, sizeof path, "%s/wayhorn-snip-clip-%d.png", rt ? rt : "/tmp", getpid());
	if (!write_png(path)) return;
	char *argv[] = { "wl-copy", "--type", "image/png", NULL };
	pid_t pid = spawn_pipe_stdin(path, argv);
	if (pid > 0) { int st; waitpid(pid, &st, 0); }
	unlink(path);
	snprintf(status_text, sizeof status_text, "Snip copied to the clipboard.");
}

/* Save As: wayhorn-dialog runs beside us; the path arrives on a pipe */
static pid_t save_pid;
static int save_fd = -1;
static char save_buf[1024];
static size_t save_len;
static void save_dialog(void) {
	if (save_pid) return;
	int p[2];
	if (pipe(p) < 0) return;
	const char *home = getenv("HOME");
	char def[600], stamp[64];
	time_t t = time(NULL);
	strftime(stamp, sizeof stamp, "Snip %Y-%m-%d %H%M%S.png", localtime(&t));
	snprintf(def, sizeof def, "--filename=%s/Pictures/%s", home ? home : ".", stamp);
	pid_t pid = fork();
	if (pid == 0) {
		dup2(p[1], 1); close(p[0]); close(p[1]);
		int nul = open("/dev/null", O_WRONLY); if (nul >= 0) dup2(nul, 2);
		execlp("wayhorn-dialog", "wayhorn-dialog", "--file-selection", "--save", "--confirm-overwrite", "--title=Save As", def,
			"--file-filter=PNG image (*.png) | *.png", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	save_pid = pid; save_fd = p[0]; save_len = 0;
}
static void save_finished(void) {
	save_buf[save_len] = 0;
	save_buf[strcspn(save_buf, "\n")] = 0;
	int st = 0;
	waitpid(save_pid, &st, 0);
	close(save_fd);
	save_pid = 0; save_fd = -1;
	if (!save_buf[0]) return;
	char path[1100];
	snprintf(path, sizeof path, "%s%s", save_buf, strlen(save_buf) > 4 && !strcasecmp(save_buf + strlen(save_buf) - 4, ".png") ? "" : ".png");
	if (write_png(path)) { dirty_snip = false; snprintf(status_text, sizeof status_text, "Saved %.120s", path); }
	else snprintf(status_text, sizeof status_text, "Could not save the snip.");
	G.dirty = true;
}

/* ---------- windows ---------- */

static void ov_free_buffers(struct out *o) {
	for (int i = 0; i < 2; i++) {
		if (o->pb[i].b) { wl_buffer_destroy(o->pb[i].b); munmap(o->pb[i].data, o->pb[i].size); }
		memset(&o->pb[i], 0, sizeof o->pb[i]);
	}
	if (o->bg) { cairo_surface_destroy(o->bg); o->bg = NULL; }
	if (o->frame_cb) { wl_callback_destroy(o->frame_cb); o->frame_cb = NULL; }
	o->want = false;
}

static void ov_destroy_all(void) {
	for (int i = 0; i < G.n_outs; i++) {
		struct out *o = &G.outs[i];
		ov_free_buffers(o);
		if (o->ls) { zwlr_layer_surface_v1_destroy(o->ls); o->ls = NULL; }
		if (o->surf) { wl_surface_destroy(o->surf); o->surf = NULL; }
		o->configured = false;
	}
	wl_display_flush(G.display);
}

static void begin_edit(cairo_surface_t *img, bool outline, const double *poly, int npoly, double ox, double oy, double w, double h) {
	ov_destroy_all();
	set_snip(img);
	G.state = ST_EDIT;
	if (outline && opt.show_ink) {
		struct stroke *s = stroke_new(2, ink_rgb[opt.ink]);
		s->closed = true;
		if (poly) for (int i = 0; i < npoly; i++) stroke_add(s, (poly[2 * i] - ox) * sc, (poly[2 * i + 1] - oy) * sc);
		else {
			double iw = cairo_image_surface_get_width(img), ih = cairo_image_surface_get_height(img);
			stroke_add(s, 0.75, 0.75); stroke_add(s, iw - 0.75, 0.75); stroke_add(s, iw - 0.75, ih - 0.75); stroke_add(s, 0.75, ih - 0.75);
		}
	}
	(void)w; (void)h;
	if (opt.copy) copy_to_clipboard();
	win_open(0, 0);
	G.dirty = true;
}

/* ---------- selection overlay ---------- */

/* the frozen screen with the fog and the instruction: built once per overlay */
static void ov_build_bg(struct out *o) {
	o->bg = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, o->w, o->h);
	cairo_t *cr = cairo_create(o->bg);
	cairo_save(cr);
	cairo_scale(cr, 1 / sc, 1 / sc);
	cairo_set_source_surface(cr, shot, -(o->lx - bx) * sc, -(o->ly - by) * sc);
	cairo_paint(cr);
	cairo_restore(cr);
	if (opt.overlay) { col(cr, 0xffffff, 0.5); cairo_paint(cr); }   /* the fog */
	if (!opt.hide_text && o == &G.outs[0]) {
		const char *msg = G.mode == M_WINDOW ? "Click the window you want to capture." : "Drag the cursor around the area you want to capture.";
		int tw = ui_text_width(ui_font, msg) + 28;
		double x = (o->w - tw) / 2.0, y = 14;
		rounded(cr, x, y, tw, 30, 4);
		col(cr, 0xf4f4f6, 0.96); cairo_fill_preserve(cr);
		col(cr, 0x6c7a89, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		text(cr, msg, x + 14, y + 7, tw - 20, 0, 0x000000);
		text(cr, "Esc cancels", x, y + 36, tw, 1, 0x1c2a39);
	}
	cairo_destroy(cr);
}

/* what the selection covers on this output (surface coordinates), 3 px larger for the outline */
static bool ov_sel_rect(struct out *o, double *x, double *y, double *w, double *h) {
	int oi = (int)(o - G.outs);
	double x0, y0, x1, y1;
	if (G.mode == M_RECT && dragging && sel_out == oi) {
		x0 = fmin(sx0, sx1) - o->lx; y0 = fmin(sy0, sy1) - o->ly; x1 = fmax(sx0, sx1) - o->lx; y1 = fmax(sy0, sy1) - o->ly;
	} else if (G.mode == M_WINDOW && hover_win >= 0) {
		x0 = wins[hover_win].x - o->lx; y0 = wins[hover_win].y - o->ly; x1 = x0 + wins[hover_win].w; y1 = y0 + wins[hover_win].h;
	} else if (G.mode == M_FREE && fn > 1 && sel_out == oi) {
		x0 = y0 = 1e9; x1 = y1 = -1e9;
		for (int i = 0; i < fn; i++) {
			x0 = fmin(x0, fpath[2 * i] - o->lx); x1 = fmax(x1, fpath[2 * i] - o->lx);
			y0 = fmin(y0, fpath[2 * i + 1] - o->ly); y1 = fmax(y1, fpath[2 * i + 1] - o->ly);
		}
	} else return false;
	*x = x0 - 3; *y = y0 - 3; *w = x1 - x0 + 6; *h = y1 - y0 + 6;
	return true;
}

static void ov_draw_sel(cairo_t *cr, struct out *o) {
	int oi = (int)(o - G.outs);
	cairo_save(cr);
	if (G.mode == M_FREE) {
		cairo_move_to(cr, fpath[0] - o->lx, fpath[1] - o->ly);
		for (int i = 1; i < fn; i++) cairo_line_to(cr, fpath[2 * i] - o->lx, fpath[2 * i + 1] - o->ly);
		if (!dragging) cairo_close_path(cr);
		cairo_save(cr);
		cairo_clip_preserve(cr);
		cairo_scale(cr, 1 / sc, 1 / sc);
		cairo_set_source_surface(cr, shot, -(o->lx - bx) * sc, -(o->ly - by) * sc);
		cairo_paint(cr);
		cairo_restore(cr);
		col(cr, ink_rgb[opt.ink], 1);
		cairo_set_line_width(cr, 1.5);
		cairo_stroke(cr);
	} else {
		double rx, ry, rw, rh;
		if (G.mode == M_RECT && dragging && sel_out == oi) {
			rx = fmin(sx0, sx1) - o->lx; ry = fmin(sy0, sy1) - o->ly; rw = fabs(sx1 - sx0); rh = fabs(sy1 - sy0);
		} else {
			rx = wins[hover_win].x - o->lx; ry = wins[hover_win].y - o->ly; rw = wins[hover_win].w; rh = wins[hover_win].h;
		}
		if (rw > 0 && rh > 0) {
			cairo_save(cr);
			cairo_rectangle(cr, rx, ry, rw, rh);
			cairo_clip(cr);
			cairo_scale(cr, 1 / sc, 1 / sc);
			cairo_set_source_surface(cr, shot, -(o->lx - bx) * sc, -(o->ly - by) * sc);
			cairo_paint(cr);
			cairo_restore(cr);
			col(cr, ink_rgb[opt.ink], 1);
			cairo_set_line_width(cr, G.mode == M_WINDOW ? 3 : 1.5);
			cairo_rectangle(cr, rx + 0.5, ry + 0.5, rw - 1, rh - 1);
			cairo_stroke(cr);
		}
	}
	cairo_restore(cr);
}

static void ov_render(struct out *o);
static void ov_frame_done(void *d, struct wl_callback *cb, uint32_t t) {
	(void)t;
	struct out *o = d;
	wl_callback_destroy(cb);
	o->frame_cb = NULL;
	if (o->want) { o->want = false; ov_render(o); }
}
static const struct wl_callback_listener ov_frame_listener = { ov_frame_done };

static void pb_release(void *d, struct wl_buffer *b) { (void)b; *(bool *)d = false; }
static const struct wl_buffer_listener pb_listener = { pb_release };

static void ov_render(struct out *o) {
	if (!o->surf || !o->configured || o->w <= 0 || o->h <= 0) return;
	if (!o->bg) ov_build_bg(o);
	int k = !o->pb[0].busy ? 0 : !o->pb[1].busy ? 1 : -1;
	if (k < 0) { o->want = true; return; }      /* both buffers are with the compositor: try on the next frame */
	__typeof__(o->pb[0]) *pb = &o->pb[k];
	int stride = o->w * 4;
	if (!pb->b) {
		pb->size = (size_t)stride * o->h;
		int fd = memfd_create("wayhorn-snip-ov", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, pb->size) < 0) return;
		pb->data = mmap(NULL, pb->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, pb->size);
		pb->b = wl_shm_pool_create_buffer(pool, 0, o->w, o->h, stride, WL_SHM_FORMAT_ARGB8888);
		wl_shm_pool_destroy(pool);
		close(fd);
		wl_buffer_add_listener(pb->b, &pb_listener, &pb->busy);
	}
	/* damage: what this buffer drew last time plus what the selection covers now (everything on its first use) */
	double nx, ny, nw, nh;
	bool have = ov_sel_rect(o, &nx, &ny, &nw, &nh);
	double dx0 = 0, dy0 = 0, dx1 = o->w, dy1 = o->h;
	if (pb->init) {
		dx0 = dy0 = 1e9; dx1 = dy1 = -1e9;
		if (pb->rw > 0) { dx0 = pb->rx; dy0 = pb->ry; dx1 = pb->rx + pb->rw; dy1 = pb->ry + pb->rh; }
		if (have) { dx0 = fmin(dx0, nx); dy0 = fmin(dy0, ny); dx1 = fmax(dx1, nx + nw); dy1 = fmax(dy1, ny + nh); }
		dx0 = fmax(0, floor(dx0)); dy0 = fmax(0, floor(dy0)); dx1 = fmin(o->w, ceil(dx1)); dy1 = fmin(o->h, ceil(dy1));
	}
	pb->init = true;
	pb->rw = have ? (int)ceil(nw) : 0; pb->rx = (int)floor(nx); pb->ry = (int)floor(ny); pb->rh = have ? (int)ceil(nh) : 0;
	if (dx1 > dx0 && dy1 > dy0) {
		cairo_surface_t *cs = cairo_image_surface_create_for_data(pb->data, CAIRO_FORMAT_ARGB32, o->w, o->h, stride);
		cairo_t *cr = cairo_create(cs);
		cairo_rectangle(cr, dx0, dy0, dx1 - dx0, dy1 - dy0);
		cairo_clip(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_surface(cr, o->bg, 0, 0);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		if (have) ov_draw_sel(cr, o);
		cairo_destroy(cr);
		cairo_surface_flush(cs);
		cairo_surface_destroy(cs);
		wl_surface_damage_buffer(o->surf, (int)dx0, (int)dy0, (int)(dx1 - dx0), (int)(dy1 - dy0));
	}
	pb->busy = true;
	o->frame_cb = wl_surface_frame(o->surf);
	wl_callback_add_listener(o->frame_cb, &ov_frame_listener, o);
	wl_surface_attach(o->surf, pb->b, 0, 0);
	wl_surface_commit(o->surf);
}

static void ov_paint(struct out *o) {
	if (!o->surf || !o->configured) return;
	if (o->frame_cb) { o->want = true; return; }    /* at most one repaint per frame */
	ov_render(o);
}
static void ov_paint_all(void) { for (int i = 0; i < G.n_outs; i++) ov_paint(&G.outs[i]); }

static void ls_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
	struct out *o = d;
	if ((int)w != o->w || (int)h != o->h) ov_free_buffers(o);
	o->w = w; o->h = h;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	o->configured = true;
	ov_paint(o);
}
static void ls_closed(void *d, struct zwlr_layer_surface_v1 *ls) { (void)d; (void)ls; }
static const struct zwlr_layer_surface_v1_listener ls_listener = { ls_configure, ls_closed };

static void ov_create_all(void) {
	for (int i = 0; i < G.n_outs; i++) {
		struct out *o = &G.outs[i];
		o->surf = wl_compositor_create_surface(G.compositor);
		o->ls = zwlr_layer_shell_v1_get_layer_surface(G.layer_shell, o->surf, o->wo, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "wayhorn-snip");
		zwlr_layer_surface_v1_set_anchor(o->ls, 15);
		zwlr_layer_surface_v1_set_exclusive_zone(o->ls, -1);
		zwlr_layer_surface_v1_set_keyboard_interactivity(o->ls, 1);
		zwlr_layer_surface_v1_add_listener(o->ls, &ls_listener, o);
		wl_surface_commit(o->surf);
	}
}

static void cancel_select(void);

/* start a snip of the chosen kind */
static void start_snip(int mode) {
	G.mode = mode;
	dragging = false; fn = 0; hover_win = -1; sel_out = -1;
	if (G.state == ST_EDIT || G.state == ST_IDLE) { if (G.surf) { win_close(); wl_display_roundtrip(G.display); usleep(220000); } }
	read_layout();
	if (!grab_screen()) { snprintf(status_text, sizeof status_text, "Could not capture the screen (is grim installed?)."); G.state = ST_IDLE; win_open(0, 0); return; }
	if (mode == M_FULL) {
		begin_edit(crop(bx, by, bw, bh, NULL, 0), true, NULL, 0, bx, by, bw, bh);
		return;
	}
	G.state = ST_SELECT;
	ov_create_all();
}

static void cancel_select(void) {
	ov_destroy_all();
	G.state = snip ? ST_EDIT : ST_IDLE;
	win_open(0, 0);
	G.dirty = true;
}

static void finish_rect(void) {
	double x = fmin(sx0, sx1), y = fmin(sy0, sy1), w = fabs(sx1 - sx0), h = fabs(sy1 - sy0);
	if (w < 3 || h < 3) { dragging = false; ov_paint_all(); return; }
	begin_edit(crop(x, y, w, h, NULL, 0), true, NULL, 0, x, y, w, h);
}
static void finish_free(void) {
	if (fn < 3) { dragging = false; fn = 0; ov_paint_all(); return; }
	double minx = 1e9, miny = 1e9, maxx = -1e9, maxy = -1e9;
	for (int i = 0; i < fn; i++) {
		minx = fmin(minx, fpath[2 * i]); maxx = fmax(maxx, fpath[2 * i]);
		miny = fmin(miny, fpath[2 * i + 1]); maxy = fmax(maxy, fpath[2 * i + 1]);
	}
	begin_edit(crop(minx, miny, maxx - minx, maxy - miny, fpath, fn), true, fpath, fn, minx, miny, maxx - minx, maxy - miny);
}

/* ---------- the tool window ---------- */

#define IDLE_W 282
#define IDLE_H 83
#define TB_H 36
#define PAD 6

struct btn { const char *label; int icon; double x, w; };
static int edit_w, edit_h;

static void edit_geometry(void) {
	int iw = cairo_image_surface_get_width(snip), ih = cairo_image_surface_get_height(snip);
	double maxw = 1100, maxh = 680;
	disp_scale = fmin(1.0, fmin(maxw / iw, maxh / ih));
	edit_w = (int)fmax(486, ceil(iw * disp_scale) + 2 * PAD);
	edit_h = TB_H + (int)ceil(ih * disp_scale) + 2 * PAD;
}

static void draw_toolbtn(cairo_t *cr, cairo_surface_t *strip, cairo_surface_t *dis, int idx, double x, double y, bool enabled, bool on, bool hot) {
	if (on || hot) {
		rounded(cr, x + 0.5, y + 0.5, 28, 28, 3);
		cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + 28);
		cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, on ? 0.95 : 0.8);
		cairo_pattern_add_color_stop_rgba(g, 1, 0.82, 0.88, 0.96, on ? 0.95 : 0.6);
		cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
		col(cr, on ? 0x5d7fa8 : 0x9fb4cc, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	cairo_surface_t *s = enabled ? strip : (dis ? dis : strip);
	if (s) {
		cairo_save(cr);
		cairo_set_source_surface(cr, s, x + 2 - idx * 24, y + 2);
		cairo_rectangle(cr, x + 2, y + 2, 24, 24);
		cairo_fill(cr);
		cairo_restore(cr);
	}
}

static void arrow(cairo_t *cr, double x, double y, uint32_t rgb) {
	dk_text_src(cr, (rgb >> 16 & 255) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0);
	cairo_new_path(cr);
	cairo_move_to(cr, x - 3.5, y); cairo_line_to(cr, x + 3.5, y); cairo_line_to(cr, x, y + 4);
	cairo_close_path(cr);
	cairo_fill(cr);
}

static void help_icon(cairo_t *cr, double cx, double cy) {
	cairo_pattern_t *g = cairo_pattern_create_radial(cx - 2, cy - 3, 1, cx, cy, 9);
	cairo_pattern_add_color_stop_rgb(g, 0, 0.55, 0.65, 0.95);
	cairo_pattern_add_color_stop_rgb(g, 1, 0.12, 0.20, 0.62);
	cairo_new_path(cr);
	cairo_arc(cr, cx, cy, 8, 0, 2 * M_PI);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	col(cr, 0xc7d0e8, 1); cairo_set_line_width(cr, 1.3); cairo_stroke(cr);
	ui_text(cr, ui_font_bold, "?", cx - 8, cy - 8, 16, 1, 1, 1, 1, 1, false);
}

/* idle layout (client coordinates) */
static const struct btn idle_btns[] = {
	{ "New", 0, 3, 66 }, { NULL, 0, 69, 14 }, { "Cancel", 1, 88, 76 }, { "Options", 2, 168, 82 },
};

static void draw_window(cairo_t *cr, int w, int h, void *user) {
	(void)user;
	ui_set_face(cr);
	cairo_paint(cr);
	if (G.state != ST_EDIT) {
		/* toolbar */
		ui_set_face(cr); cairo_rectangle(cr, 0, 0, w, TB_H + 4); cairo_fill(cr);
		for (int i = 0; i < 4; i++) {
			const struct btn *b = &idle_btns[i];
			bool hot = inr(G.px, G.py, b->x, 3, b->w, 32) && G.ptr_surf == G.surf;
			if (i == 1) { /* the arrow next to New */
				if (hot) { rounded(cr, b->x + 0.5, 3.5, b->w - 1, 29, 3); col(cr, 0xdbe8f7, 1); cairo_fill_preserve(cr); col(cr, 0x9fb4cc, 1); cairo_stroke(cr); }
				arrow(cr, b->x + b->w / 2.0, 17, 0x1c1c1c);
				continue;
			}
			bool en = !(i == 2 && G.state == ST_IDLE);
			if (hot && en) { rounded(cr, b->x + 0.5, 3.5, b->w - 1, 29, 3); col(cr, 0xdbe8f7, 0.9); cairo_fill_preserve(cr); col(cr, 0x9fb4cc, 1); cairo_stroke(cr); }
			if (a_main) {
				cairo_save(cr);
				cairo_set_source_surface(cr, en ? a_main : (a_main_dis ? a_main_dis : a_main), b->x + 4 - b->icon * 24, 7);
				cairo_rectangle(cr, b->x + 4, 7, 24, 24);
				cairo_fill(cr);
				cairo_restore(cr);
			}
			text(cr, b->label, b->x + 31, 10, b->w - 33, 0, en ? 0x000000 : 0x8a8a8a);
		}
		/* message */
		cairo_pattern_t *g = cairo_pattern_create_linear(0, TB_H + 4, 0, h);
		cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1);
		cairo_pattern_add_color_stop_rgb(g, 1, 0.92, 0.92, 0.97);
		cairo_set_source(cr, g);
		cairo_rectangle(cr, 0, TB_H + 4, w, h - TB_H - 4);
		cairo_fill(cr);
		cairo_pattern_destroy(g);
		if (!opt.hide_text) {
			const char *m1 = G.state == ST_IDLE ? "Select a snip type from the menu or click" : "Drag the cursor around the area you want";
			const char *m2 = G.state == ST_IDLE ? "the New button." : "to capture.";
			text(cr, status_text[0] ? status_text : m1, 8, TB_H + 8, w - 40, 0, 0x000000);
			if (!status_text[0]) text(cr, m2, 8, TB_H + 24, w - 40, 0, 0x000000);
			help_icon(cr, w - 18, TB_H + 22);
		}
		return;
	}
	/* editor: toolbar */
	ui_set_face(cr); cairo_rectangle(cr, 0, 0, w, TB_H); cairo_fill(cr);
	col(cr, 0xd9d9d9, 1); cairo_rectangle(cr, 0, TB_H - 1, w, 1); cairo_fill(cr);
	static const struct { const char *label; int icon; double x, w; } eb[] = {
		{ "New", 0, 2, 56 }, { NULL, 0, 58, 14 }, { "Save Snip", 1, 76, 86 }, { "Copy", 2, 164, 62 },
		{ "Pen", 4, 230, 56 }, { NULL, 0, 286, 14 }, { "Highlighter", 5, 304, 96 }, { "Eraser", 6, 404, 70 },
	};
	for (int i = 0; i < 8; i++) {
		bool arrow_only = !eb[i].label;
		bool hot = inr(G.px, G.py, eb[i].x, 3, eb[i].w, 30) && G.ptr_surf == G.surf;
		bool on = (i == 4 && G.tool == T_PEN) || (i == 6 && G.tool == T_HILITE) || (i == 7 && G.tool == T_ERASER);
		if (arrow_only) {
			if (hot) { rounded(cr, eb[i].x + 0.5, 3.5, eb[i].w - 1, 29, 3); col(cr, 0xdbe8f7, 1); cairo_fill_preserve(cr); col(cr, 0x9fb4cc, 1); cairo_stroke(cr); }
			arrow(cr, eb[i].x + eb[i].w / 2.0, 17, 0x1c1c1c);
			continue;
		}
		draw_toolbtn(cr, a_edit, NULL, eb[i].icon, eb[i].x + 1, 3, true, on, hot);
		text(cr, eb[i].label, eb[i].x + 31, 10, eb[i].w - 32, 0, 0x000000);
	}
	/* the image */
	cairo_save(cr);
	cairo_translate(cr, PAD, TB_H + PAD);
	render_snip(cr, disp_scale);
	cairo_restore(cr);
	(void)h;
}

/* an editor click on a toolbar button: which one */
static int edit_button_at(double x, double y) {
	static const struct { double x, w; } eb[] = { { 2, 56 }, { 58, 14 }, { 76, 86 }, { 164, 62 }, { 230, 56 }, { 286, 14 }, { 304, 96 }, { 404, 70 } };
	if (y < 3 || y >= TB_H) return -1;
	for (int i = 0; i < 8; i++) if (x >= eb[i].x && x < eb[i].x + eb[i].w) return i;
	return -1;
}

/* ---------- popup menus ---------- */

enum { PM_NEW, PM_PEN };
static void popup_close(void);
static int pm_count(int m) { (void)m; return 4; }
static const char *pm_label(int m, int i) { return m == PM_NEW ? mode_names[i] : ink_names[i]; }
static bool pm_checked(int m, int i) { return m == PM_NEW ? G.mode == i : pen_color == i; }

static void draw_popup(cairo_t *cr, int w, int h, void *user) {
	(void)user;
	col(cr, 0x979797, 1); cairo_paint(cr);
	col(cr, 0xf5f6f7, 1); cairo_rectangle(cr, 1, 1, w - 2, h - 2); cairo_fill(cr);
	for (int i = 0; i < pm_count(G.pmenu); i++) {
		double y = 3 + i * 24;
		if (i == G.phover) {
			ui_glass_hover(cr, 3, y, w - 6, 24, 3, 0);
		}
		if (pm_checked(G.pmenu, i)) {
			dk_text_src(cr, 0.11, 0.11, 0.11);
			cairo_set_line_width(cr, 1.8);
			cairo_move_to(cr, 8, y + 12); cairo_line_to(cr, 11.5, y + 16); cairo_line_to(cr, 17, y + 8);
			cairo_stroke(cr);
		}
		text(cr, pm_label(G.pmenu, i), 26, y + 4, w - 30, 0, 0x000000);
	}
	(void)h;
}

static void popup_configure(void *d, struct xdg_popup *p, int32_t x, int32_t y, int32_t w, int32_t h) { (void)d; (void)p; (void)x; (void)y; (void)w; (void)h; }
static void popup_done(void *d, struct xdg_popup *p) { (void)d; (void)p; popup_close(); }
static const struct xdg_popup_listener popup_listener = { .configure = popup_configure, .popup_done = popup_done };
static void pxs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
	(void)d;
	xdg_surface_ack_configure(xs, serial);
	G.pconfigured = true;
	paint_surface(G.psurf, G.pw, G.ph, false, draw_popup, NULL);
}
static const struct xdg_surface_listener pxs_listener = { pxs_configure };

static void popup_close(void) {
	if (!G.popup) return;
	xdg_popup_destroy(G.popup); G.popup = NULL;
	xdg_surface_destroy(G.pxsurf); G.pxsurf = NULL;
	wl_surface_destroy(G.psurf); G.psurf = NULL;
	G.pconfigured = false;
	if (G.ptr_surf == G.psurf) G.ptr_surf = NULL;
}

static void popup_open(int menu, int ax, int ay, int aw, int ah) {
	popup_close();
	if (!G.xsurf) return;
	G.pmenu = menu; G.phover = -1;
	int w = 0;
	for (int i = 0; i < pm_count(menu); i++) { int t = ui_text_width(ui_font, pm_label(menu, i)); if (t > w) w = t; }
	G.pw = w + 44; G.ph = pm_count(menu) * 24 + 6;
	G.psurf = wl_compositor_create_surface(G.compositor);
	G.pxsurf = xdg_wm_base_get_xdg_surface(G.wm, G.psurf);
	xdg_surface_add_listener(G.pxsurf, &pxs_listener, NULL);
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(G.wm);
	xdg_positioner_set_size(pos, G.pw, G.ph);
	xdg_positioner_set_anchor_rect(pos, ax, ay, aw, ah);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y);
	G.popup = xdg_surface_get_popup(G.pxsurf, G.xsurf, pos);
	xdg_positioner_destroy(pos);
	xdg_popup_add_listener(G.popup, &popup_listener, NULL);
	xdg_popup_grab(G.popup, G.seat, G.last_serial);
	wl_surface_commit(G.psurf);
}

static void apply_menu(int menu, int i) {
	if (menu == PM_NEW) { start_snip(i); }
	else { pen_color = i; G.tool = T_PEN; save_options(); }
}

/* ---------- window plumbing ---------- */

static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
	(void)d;
	xdg_surface_ack_configure(xs, serial);
	G.configured = true;
	G.dirty = true;
}
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) { (void)d; (void)t; (void)w; (void)h; (void)s; }
static void top_close(void *d, struct xdg_toplevel *t);
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };

static void win_open(int w, int h) {
	(void)w; (void)h;
	if (G.surf) return;
	if (G.state == ST_EDIT && snip) { edit_geometry(); G.w = edit_w; G.h = edit_h; }
	else { G.w = IDLE_W; G.h = IDLE_H; }
	G.surf = wl_compositor_create_surface(G.compositor);
	G.xsurf = xdg_wm_base_get_xdg_surface(G.wm, G.surf);
	xdg_surface_add_listener(G.xsurf, &xs_listener, NULL);
	G.top = xdg_surface_get_toplevel(G.xsurf);
	xdg_toplevel_add_listener(G.top, &top_listener, NULL);
	xdg_toplevel_set_title(G.top, "Snipping Tool");
	xdg_toplevel_set_app_id(G.top, "wayhorn-snip");
	xdg_toplevel_set_min_size(G.top, G.w, G.h);
	xdg_toplevel_set_max_size(G.top, G.w, G.h);
	G.configured = false;
	wl_surface_commit(G.surf);
}

static void win_close(void) {
	popup_close();
	if (!G.surf) return;
	xdg_toplevel_destroy(G.top); G.top = NULL;
	xdg_surface_destroy(G.xsurf); G.xsurf = NULL;
	wl_surface_destroy(G.surf); G.surf = NULL;
	G.configured = false;
	wl_display_flush(G.display);
}

static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; G.running = false; }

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
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)time;
	G.last_serial = serial;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	bool ctrl = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
	if (sym == XKB_KEY_Escape) {
		if (G.popup) popup_close();
		else if (G.state == ST_SELECT) { if (dragging) { dragging = false; fn = 0; ov_paint_all(); } else cancel_select(); }
		else G.running = false;
		return;
	}
	if (G.state == ST_EDIT) {
		if (ctrl && (sym == XKB_KEY_c || sym == XKB_KEY_C)) { copy_to_clipboard(); G.dirty = true; }
		else if (ctrl && (sym == XKB_KEY_s || sym == XKB_KEY_S)) save_dialog();
		else if (ctrl && (sym == XKB_KEY_n || sym == XKB_KEY_N)) start_snip(G.mode);
	} else if (G.state == ST_IDLE && ctrl && (sym == XKB_KEY_n || sym == XKB_KEY_N)) start_snip(G.mode);
	else if (G.state == ST_IDLE && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter)) start_snip(G.mode);
}
static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key,
	.modifiers = kb_mods, .repeat_info = kb_repeat,
};

static struct out *out_of(struct wl_surface *s) {
	for (int i = 0; i < G.n_outs; i++) if (G.outs[i].surf == s) return &G.outs[i];
	return NULL;
}

/* the crosshair, drawn for the selection overlay */
static struct wl_surface *cursor_surf;
static void draw_cursor(cairo_t *cr, int w, int h, void *user) {
	(void)user; (void)w; (void)h;
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
	for (int pass = 0; pass < 2; pass++) {
		if (pass == 0) { col(cr, 0xffffff, 1); cairo_set_line_width(cr, 3); } else { col(cr, 0x000000, 1); cairo_set_line_width(cr, 1); }
		cairo_move_to(cr, 1, 12.5); cairo_line_to(cr, 24, 12.5);
		cairo_move_to(cr, 12.5, 1); cairo_line_to(cr, 12.5, 24);
		cairo_stroke(cr);
	}
}
static void set_crosshair(uint32_t serial) {
	if (!cursor_surf) cursor_surf = wl_compositor_create_surface(G.compositor);
	paint_surface(cursor_surf, 25, 25, true, draw_cursor, NULL);
	wl_pointer_set_cursor(G.pointer, serial, cursor_surf, 12, 12);
}

static void window_hover_at(double lx, double ly);
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p;
	G.ptr_surf = sf; G.ptr_serial = serial; G.last_serial = serial;
	G.px = wl_fixed_to_double(x); G.py = wl_fixed_to_double(y);
	if (out_of(sf)) {
		struct out *o = out_of(sf);
		sel_out = (int)(o - G.outs); set_crosshair(serial);
		if (G.state == ST_SELECT && G.mode == M_WINDOW) window_hover_at(o->lx + G.px, o->ly + G.py);   /* the pointer was there already */
	}
	G.dirty = true;
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *sf) { (void)d; (void)p; (void)serial; if (G.ptr_surf == sf) G.ptr_surf = NULL; G.dirty = true; }

static void window_hover_at(double lx, double ly) {
	int old = hover_win;
	hover_win = -1;
	for (int i = 0; i < n_wins; i++)
		if (inr(lx, ly, wins[i].x, wins[i].y, wins[i].w, wins[i].h)) { hover_win = i; break; }
	if (old != hover_win) ov_paint_all();
}

static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	G.px = wl_fixed_to_double(x); G.py = wl_fixed_to_double(y);
	struct out *o = out_of(G.ptr_surf);
	if (o && G.state == ST_SELECT) {
		double lx = o->lx + G.px, ly = o->ly + G.py;
		if (G.mode == M_WINDOW) window_hover_at(lx, ly);
		else if (dragging && G.mode == M_RECT) { sx1 = lx; sy1 = ly; ov_paint_all(); }
		else if (dragging && G.mode == M_FREE) {
			if (fn >= fcap) { fcap = fcap ? fcap * 2 : 256; fpath = realloc(fpath, sizeof(double) * 2 * fcap); }
			fpath[2 * fn] = lx; fpath[2 * fn + 1] = ly; fn++;
			ov_paint(o);
		}
		return;
	}
	if (G.ptr_surf == G.psurf && G.popup) {
		int i = (int)((G.py - 3) / 24);
		if (i < 0 || i >= pm_count(G.pmenu)) i = -1;
		if (i != G.phover) { G.phover = i; G.pdirty = true; }
		return;
	}
	if (G.ptr_surf == G.surf && G.state == ST_EDIT && G.tool != T_NONE && dragging && snip) {
		double ix = (G.px - PAD) / disp_scale, iy = (G.py - TB_H - PAD) / disp_scale;
		if (G.tool == T_ERASER) erase_at(ix, iy);
		else if (n_strokes) stroke_add(&strokes[n_strokes - 1], ix, iy);
		dirty_snip = true;
	}
	G.dirty = true;
}

static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)t;
	G.last_serial = serial;
	bool pressed = state == WL_POINTER_BUTTON_STATE_PRESSED;
	struct out *o = out_of(G.ptr_surf);
	if (o && G.state == ST_SELECT) {
		if (button == BTN_RIGHT && pressed) { cancel_select(); return; }
		if (button != BTN_LEFT) return;
		double lx = o->lx + G.px, ly = o->ly + G.py;
		sel_out = (int)(o - G.outs);
		if (G.mode == M_WINDOW) {
			if (pressed && hover_win >= 0) {
				struct wrect w = wins[hover_win];
				begin_edit(crop(w.x, w.y, w.w, w.h, NULL, 0), true, NULL, 0, w.x, w.y, w.w, w.h);
			}
		} else if (pressed) {
			dragging = true;
			if (G.mode == M_RECT) { sx0 = sx1 = lx; sy0 = sy1 = ly; }
			else { fn = 0; if (fcap < 256) { fcap = 256; fpath = realloc(fpath, sizeof(double) * 2 * fcap); } fpath[0] = lx; fpath[1] = ly; fn = 1; }
		} else if (dragging) {
			dragging = false;
			if (G.mode == M_RECT) finish_rect(); else finish_free();
		}
		return;
	}
	if (G.ptr_surf == G.psurf && G.popup) {
		if (!pressed && G.phover >= 0) { int m = G.pmenu, i = G.phover; popup_close(); apply_menu(m, i); }
		else if (pressed && (G.px < 0 || G.py < 0 || G.px >= G.pw || G.py >= G.ph)) popup_close();
		return;
	}
	if (G.ptr_surf != G.surf || button != BTN_LEFT) return;
	if (G.popup && pressed) popup_close();
	if (G.state == ST_IDLE) {
		if (!pressed) return;
		for (int i = 0; i < 4; i++) {
			const struct btn *b = &idle_btns[i];
			if (!inr(G.px, G.py, b->x, 3, b->w, 32)) continue;
			if (i == 0) start_snip(G.mode);
			else if (i == 1) popup_open(PM_NEW, 3, 3, 80, 32);
			else if (i == 3) { /* Options: cycle the most used switches (the real dialog is a form) */
				opt.overlay = !opt.overlay; save_options();
				snprintf(status_text, sizeof status_text, "Screen overlay %s.", opt.overlay ? "on" : "off");
			}
		}
		G.dirty = true;
		return;
	}
	if (G.state == ST_EDIT) {
		if (pressed) {
			int b = edit_button_at(G.px, G.py);
			if (b == 0) { start_snip(G.mode); return; }
			if (b == 1) { popup_open(PM_NEW, 2, 3, 72, 32); return; }
			if (b == 2) { save_dialog(); return; }
			if (b == 3) { copy_to_clipboard(); G.dirty = true; return; }
			if (b == 4) { G.tool = T_PEN; G.dirty = true; return; }
			if (b == 5) { popup_open(PM_PEN, 230, 3, 70, 32); return; }
			if (b == 6) { G.tool = T_HILITE; G.dirty = true; return; }
			if (b == 7) { G.tool = T_ERASER; G.dirty = true; return; }
			if (G.py > TB_H && snip && G.tool != T_NONE) {
				double ix = (G.px - PAD) / disp_scale, iy = (G.py - TB_H - PAD) / disp_scale;
				dragging = true;
				if (G.tool == T_ERASER) erase_at(ix, iy);
				else { struct stroke *s = stroke_new(G.tool == T_HILITE ? 1 : 0, G.tool == T_HILITE ? 0xffee00 : ink_rgb[pen_color]); stroke_add(s, ix, iy); dirty_snip = true; }
				G.dirty = true;
			}
		} else if (dragging) { dragging = false; G.dirty = true; }
	}
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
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
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) { G.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(G.pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) { G.keyboard = wl_seat_get_keyboard(seat); wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

/* ---------- registry ---------- */

static void wo_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sp, const char *mk, const char *md, int32_t tr) { (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sp; (void)mk; (void)md; (void)tr; }
static void wo_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) { (void)d; (void)o; (void)f; (void)w; (void)h; (void)r; }
static void wo_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void wo_scale(void *d, struct wl_output *o, int32_t s) { (void)d; (void)o; (void)s; }
static void wo_name(void *d, struct wl_output *o, const char *n) { (void)o; snprintf(((struct out *)d)->name, sizeof ((struct out *)d)->name, "%s", n); }
static void wo_desc(void *d, struct wl_output *o, const char *n) { (void)d; (void)o; (void)n; }
static const struct wl_output_listener wo_listener = { wo_geometry, wo_mode, wo_done, wo_scale, wo_name, wo_desc };

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 2);
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name)) G.layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) {
		G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5);
		wl_seat_add_listener(G.seat, &seat_listener, NULL);
	} else if (!strcmp(iface, wl_output_interface.name) && G.n_outs < MAX_OUT) {
		struct out *o = &G.outs[G.n_outs++];
		o->gname = name;
		o->wo = wl_registry_bind(r, name, &wl_output_interface, ver < 4 ? ver : 4);
		wl_output_add_listener(o->wo, &wo_listener, o);
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static void sigchld(int s) { (void)s; }

int main(int argc, char **argv) {
	int start_mode = -1;
	for (int i = 1; i < argc; i++)
		if (!strcmp(argv[i], "--mode") && i + 1 < argc) {
			const char *m = argv[++i];
			start_mode = !strcmp(m, "free") ? M_FREE : !strcmp(m, "window") ? M_WINDOW : !strcmp(m, "full") ? M_FULL : M_RECT;
		}
	signal(SIGCHLD, sigchld);
	ui_init();
	ui_dark_text(true);
	load_options();
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	a_main = load_png("main.png");
	a_main_dis = load_png("main_dis.png");
	a_edit = load_png("edit.png");
	a_app = load_png("app256.png");
	(void)a_app;

	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(G.display);
	wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm || !G.layer_shell || !G.n_outs) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);

	G.running = true;
	if (start_mode >= 0) start_snip(start_mode);
	else win_open(0, 0);

	while (G.running) {
		wl_display_flush(G.display);
		if (!wl_loop_prepare(G.display)) break;
		struct pollfd pf[2] = { { wl_display_get_fd(G.display), POLLIN, 0 }, { save_fd, POLLIN, 0 } };
		if (poll(pf, save_fd >= 0 ? 2 : 1, 500) > 0 && (pf[0].revents & POLLIN)) {
			if (wl_display_read_events(G.display) < 0) break;
		} else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		if (save_fd >= 0 && (pf[1].revents & (POLLIN | POLLHUP))) {
			ssize_t n = read(save_fd, save_buf + save_len, sizeof save_buf - 1 - save_len);
			if (n > 0) save_len += n;
			else save_finished();
		}
		if (G.dirty && G.surf && G.configured) {
			G.dirty = false;
			paint_surface(G.surf, G.w, G.h, false, draw_window, NULL);
		}
		if (G.pdirty && G.popup && G.pconfigured) { G.pdirty = false; paint_surface(G.psurf, G.pw, G.ph, false, draw_popup, NULL); }
		if (!G.surf && G.state != ST_SELECT && start_mode >= 0 && !G.running) break;
	}
	return 0;
}
