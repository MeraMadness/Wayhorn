/* Three dialogs of the system, one source (meson builds it three times):
 *
 *   wayhorn-winver   "About Windows": the banner of the Longhorn build whose theme is on (its own basebrd.dll, imported by
 *                    tools/setup-longhorn.sh) over what this computer really runs. With Vista's look: Vista's
 *                    own box (shell32.dll's dialog 14352, measured in the VM) under the banner of your own copy.
 *   wayhorn-sysdm    System Properties (sysdm.cpl): General (only in the Longhorn themes: Vista moved it to the System page),
 *                    Computer Name, Hardware, Advanced.      wayhorn-sysdm [--tab general|name|hardware|advanced]
 *
 *   wayhorn-winsat   "Rating this computer ...": measures the Windows Experience Index (shell/winsat.c) in a child process.
 *                    wayhorn-winsat --text: no window, the scores on the terminal
 *
 * Laid out from the dialog templates of the builds and from their windows in the VMs. */
#define _GNU_SOURCE
#include <cairo.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <pango/pangocairo.h>
#include <pwd.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#ifdef WINSAT
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include "winsat.h"
#endif
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#ifndef WH_VERSION
#define WH_VERSION ""
#endif
#ifdef SYSDM
#define W 404
#define H 420
#define APP "wayhorn-sysdm"
#elif defined WINSAT
#define W 378
#define H 166
#define APP "wayhorn-winsat"
#else
#define W 413
static int H = 322;
#define APP "wayhorn-winver"
#endif

static struct {
	struct wl_display *display; struct wl_compositor *compositor; struct wl_shm *shm; struct wl_seat *seat;
	struct wl_pointer *pointer; struct wl_keyboard *keyboard; struct xdg_wm_base *wm;
	struct wl_surface *surface; struct xdg_surface *xsurf; struct xdg_toplevel *top;
	bool configured, running;
} G;
static double px = -1, py = -1;
static bool mouse_down;
static const char *FN = "Segoe UI 9";
static char os_name[96] = "Linux", kernel[96], cpu[128], ghz[24], mem[32], mem_kb[40], host[72], user[96];

static bool inr(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

static void load(void) {
	char l[512]; FILE *f = fopen("/etc/os-release", "r");
	while (f && fgets(l, sizeof l, f)) if (!strncmp(l, "PRETTY_NAME=", 12)) {
		char *v = l + 12; v[strcspn(v, "\n")] = 0;
		if (*v == '"' || *v == '\'') { v++; if (*v) v[strlen(v) - 1] = 0; }
		snprintf(os_name, sizeof os_name, "%s", v);
	}
	if (f) fclose(f);
	struct utsname un; if (uname(&un) == 0) { snprintf(kernel, sizeof kernel, "Linux %s", un.release); snprintf(host, sizeof host, "%s", un.nodename); }
	f = fopen("/proc/cpuinfo", "r");
	while (f && fgets(l, sizeof l, f)) if (!strncmp(l, "model name", 10)) { char *c = strchr(l, ':'); if (c) { c++; while (*c == ' ') c++; c[strcspn(c, "\n")] = 0; snprintf(cpu, sizeof cpu, "%s", c); } break; }
	if (f) fclose(f);
	f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq", "r"); double khz = 0;
	if (f) { if (fscanf(f, "%lf", &khz) == 1) snprintf(ghz, sizeof ghz, "%.2f GHz", khz / 1e6); fclose(f); }
	f = fopen("/proc/meminfo", "r");
	while (f && fgets(l, sizeof l, f)) if (!strncmp(l, "MemTotal:", 9)) {
		long kb = atol(l + 9); snprintf(mem, sizeof mem, "%.2f GB of RAM", kb / 1048576.0);
		char d[24]; snprintf(d, sizeof d, "%ld", kb); size_t n = strlen(d), o = 0;            /* 32,123,456 KB */
		for (size_t i = 0; i < n; i++) { if (i && (n - i) % 3 == 0) mem_kb[o++] = ','; mem_kb[o++] = d[i]; }
		snprintf(mem_kb + o, sizeof mem_kb - o, " KB"); break;
	}
	if (f) fclose(f);
	struct passwd *pw = getpwuid(getuid());
	if (pw) { snprintf(user, sizeof user, "%s", pw->pw_gecos && pw->pw_gecos[0] ? pw->pw_gecos : pw->pw_name); user[strcspn(user, ",")] = 0; if (!user[0]) snprintf(user, sizeof user, "%s", pw->pw_name); }
}

#if !defined SYSDM && !defined WINSAT
/* a style that looks like Vista everywhere else, but brings a banner of its own (build 5259) */
static bool own_banner(void) { char p[1200]; return strstr(ui_asset("branding/banner.png", p, sizeof p), "/assets/branding/") != NULL; }
#endif

/* ---------- drawing ---------- */

static double wrapped(cairo_t *cr, const char *s, double x, double y, double w) {
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(FN); pango_layout_set_font_description(l, fd); pango_font_description_free(fd);
	pango_layout_set_width(l, (int)(w * PANGO_SCALE)); pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR); pango_layout_set_text(l, s, -1);
	cairo_move_to(cr, x, y); dk_text_src(cr, 0, 0, 0); pango_cairo_show_layout(cr, l);
	int lw, lh; pango_layout_get_pixel_size(l, &lw, &lh); g_object_unref(l); return lh;
}
static void line(cairo_t *cr, const char *s, double x, double y, double w) { ui_text(cr, FN, s, x, y, w, 0, 0, 0, 0, 1, false); }
static cairo_surface_t *pic(const char *rel) {
	static struct { char n[48]; cairo_surface_t *s; } c[8]; static int n;
	for (int i = 0; i < n; i++) if (!strcmp(c[i].n, rel)) return c[i].s;
	char p[1200]; cairo_surface_t *s = cairo_image_surface_create_from_png(ui_asset(rel, p, sizeof p));
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (n < 8) { snprintf(c[n].n, sizeof c[n].n, "%s", rel); c[n++].s = s; }
	return s;
}
static void put(cairo_t *cr, cairo_surface_t *s, double x, double y) { if (s) { cairo_set_source_surface(cr, s, x, y); cairo_paint(cr); } }

enum { B_OK = 1, B_CANCEL, B_APPLY, B_TAB0, B_DEVMGR = 20, B_PERF, B_USERS, B_STICKER, B_LICENSE };
static struct { struct rect r; int id; } hits[16]; static int n_hits, focus_btn = B_OK, pressed;
static void button(cairo_t *cr, int id, const char *t, double x, double y, double w, bool en) {
	struct rect r = { x, y, w, 23 }; bool hot = en && inr(r, px, py);
	ui_button_frame(cr, x, y, w, 23, ui_button_state(en, hot, hot && mouse_down, id == focus_btn));
	double g = en ? 0 : 0.55; ui_text(cr, FN, t, x, y + 4, w, 1, g, g, g, 1, false);
	if (en && n_hits < 16) { hits[n_hits].r = r; hits[n_hits++].id = id; }
}

#ifdef SYSDM
#include <math.h>
#include "sticker.h"
static int build_of_theme(void) {                                     /* for the sticker: the build the theme's style comes from */
	char v[1200]; ui_asset("branding/banner.png", v, sizeof v);
	return strstr(v, "plex") ? 4029 : strstr(v, "4053") ? 4053 : strstr(v, "4066") ? 4066 : strstr(v, "beta1") ? 5112 : strstr(v, "longhorn-5048") ? 5048 : strstr(v, "slate") ? 4074 : 4075;
}
static const char *const tab_id[4] = { "general", "name", "hardware", "advanced" }, *const tab_name[4] = { "General", "Computer Name", "Hardware", "Advanced" };
static int tab = -1, first_tab;
#define PY 28.0
static void group(cairo_t *cr, const char *t, double x, double y, double w, double h) {
	int tw = ui_text_width(FN, t);
	cairo_set_source_rgb(cr, 0.82, 0.84, 0.86); cairo_set_line_width(cr, 1);
	cairo_new_path(cr); cairo_move_to(cr, x + 7, y + 7.5); cairo_line_to(cr, x + 0.5, y + 7.5); cairo_line_to(cr, x + 0.5, y + h - 0.5); cairo_line_to(cr, x + w - 0.5, y + h - 0.5);
	cairo_line_to(cr, x + w - 0.5, y + 7.5); cairo_line_to(cr, x + 13 + tw, y + 7.5); cairo_stroke(cr);
	line(cr, t, x + 10, y, w - 20);
}
static void draw(cairo_t *cr) {
	n_hits = 0;
	cairo_set_source_rgb(cr, 0.94, 0.94, 0.94); cairo_paint(cr);
	ui_tab_page(cr, 6, PY, W - 12, H - PY - 38);
	double tx = 8;
	for (int i = first_tab; i < 4; i++) {
		int tw = ui_text_width(FN, tab_name[i]) + 14;
		if (i == tab) ui_tab_selected(cr, tx - 2, PY - 20, tw + 4, PY); else ui_tab_unselected(cr, tx, PY - 18, tw, i == first_tab, i != tab - 1);
		ui_text(cr, FN, tab_name[i], tx, PY - 16 - (i == tab ? 1 : 0), tw, 1, 0, 0, 0, 1, false);
		hits[n_hits].r = (struct rect){ tx, PY - 20, tw, 20 }; hits[n_hits++].id = B_TAB0 + i; tx += tw;
	}
	const double X = 6 + 193, TW = W - X - 16;
	if (tab == 0) {
		cairo_surface_t *mon = pic("branding/monitor.png"); if (!mon) mon = pic("explorer/computer_256.png");
		if (mon) { int mw = cairo_image_surface_get_width(mon); double k = mw > 128 ? 118.0 / mw : 1; cairo_save(cr); cairo_translate(cr, 60, PY + 42); cairo_scale(cr, k, k); ui_paint_best(cr, mon, 1); cairo_restore(cr); }
		line(cr, "System:", X, PY + 18, TW);
		double y = PY + 36; y += wrapped(cr, os_name, X + 9, y, TW - 9) + 5; y += wrapped(cr, kernel, X + 9, y, TW - 9) + 5;
		line(cr, "Wayhorn " WH_VERSION, X + 9, y, TW - 9);
		line(cr, "Registered to:", X, PY + 124, TW); line(cr, user, X + 9, PY + 142, TW - 9); line(cr, host, X + 9, PY + 160, TW - 9);
		line(cr, "Computer:", X, PY + 205, TW);
		y = PY + 223; if (cpu[0]) y += wrapped(cr, cpu, X + 18, y, TW - 18) + 8;
		if (ghz[0]) { line(cr, ghz, X + 18, y, TW - 18); y += 22; }
		line(cr, mem, X + 18, y, TW - 18);
		draw_longhorn_sticker(cr, 14, PY + 216, build_of_theme());
		hits[n_hits].r = (struct rect){ 14, PY + 216, 176, 78 }; hits[n_hits++].id = B_STICKER;
	} else if (tab == 1) {
		put(cr, pic("explorer/computer_32.png"), 20, PY + 18);
		wrapped(cr, "This is the name that identifies your computer on the network.", 64, PY + 20, W - 90);
		line(cr, "Full computer name:", 20, PY + 76, 130); line(cr, host, 150, PY + 76, W - 170);
		line(cr, "Kernel:", 20, PY + 100, 130); line(cr, kernel, 150, PY + 100, W - 170);
	} else if (tab == 2) {
		group(cr, "Device Manager", 16, PY + 14, W - 32, 112); put(cr, pic("controlpanel/c_devmgr.png") ? pic("explorer/computer_32.png") : NULL, 28, PY + 36);
		wrapped(cr, "The Device Manager lists all the hardware devices installed on your computer. Use the Device Manager to see the properties of any device.", 72, PY + 36, W - 110);
		button(cr, B_DEVMGR, "Device Manager", W - 28 - 160, PY + 92, 160, true);
	} else {
		group(cr, "Performance", 16, PY + 14, W - 32, 92); wrapped(cr, "Visual effects: animations, shadows, transparency and smooth fonts", 28, PY + 34, W - 60);
		button(cr, B_PERF, "Settings", W - 28 - 75, PY + 72, 75, true);
		group(cr, "User Profiles", 16, PY + 116, W - 32, 92); wrapped(cr, "The user accounts of this computer", 28, PY + 136, W - 60);
		button(cr, B_USERS, "Settings", W - 28 - 75, PY + 174, 75, true);
	}
	button(cr, B_OK, "OK", W - 6 - 75 * 3 - 12, H - 30, 75, true); button(cr, B_CANCEL, "Cancel", W - 6 - 75 * 2 - 6, H - 30, 75, true); button(cr, B_APPLY, "Apply", W - 6 - 75, H - 30, 75, false);
}
#elif defined WINSAT
static int ws_step = -1, ws_failed;
static double ws_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }
static void draw(cairo_t *cr) {
	n_hits = 0;
	cairo_set_source_rgb(cr, 0.94, 0.94, 0.94); cairo_paint(cr);
	static const char *const what[WS_N] = { "Assessing the processor...", "Assessing the memory...", "Assessing the graphics of the desktop...", "Assessing the gaming graphics...", "Assessing the hard disk..." };
	line(cr, ws_failed ? "Windows was unable to calculate the Windows Experience Index." : "Rating this computer ...", 12, 12, W - 24);
	if (!ws_failed) { line(cr, "This might take a few minutes. Your screen might flash", 12, 34, W - 24); line(cr, "during the rating.", 12, 49, W - 24); line(cr, ws_step >= 0 && ws_step < WS_N ? what[ws_step] : "", 12, 74, W - 24); }
	double bx = 12, by = 95, bw = W - 24, bh = 16;
	if (!ws_failed) {
		if (!ui_vstyle_control(cr, "controls/progress_bar", 0, bx, by, bw, bh)) {
			cairo_set_source_rgb(cr, 0.70, 0.70, 0.70); cairo_set_line_width(cr, 1); cairo_rectangle(cr, bx + 0.5, by + 0.5, bw - 1, bh - 1); cairo_stroke(cr);
			cairo_set_source_rgb(cr, 0.90, 0.90, 0.90); cairo_rectangle(cr, bx + 1, by + 1, bw - 2, bh - 2); cairo_fill(cr);
		}
		double mw = 90, mx = bx - mw + fmod(ws_now() / 1600.0, 1.0) * (bw + mw);
		cairo_save(cr); cairo_rectangle(cr, bx + 1, by + 1, bw - 2, bh - 2); cairo_clip(cr);
		if (!ui_vstyle_control(cr, "controls/progress_fill", 0, mx, by + 1, mw, bh - 2)) {
			cairo_pattern_t *g = cairo_pattern_create_linear(0, by, 0, by + bh);
			cairo_pattern_add_color_stop_rgb(g, 0, 0.80, 0.95, 0.78); cairo_pattern_add_color_stop_rgb(g, 0.45, 0.30, 0.82, 0.28); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.10, 0.70, 0.10); cairo_pattern_add_color_stop_rgb(g, 1, 0.30, 0.90, 0.35);
			cairo_set_source(cr, g); cairo_rectangle(cr, mx, by + 1, mw, bh - 2); cairo_fill(cr); cairo_pattern_destroy(g);
		}
		cairo_restore(cr);
	}
	button(cr, B_CANCEL, ws_failed ? "Close" : "Cancel", W - 12 - 75, H - 34, 75, true);
}
#else
static bool vista;
static void draw_vista(cairo_t *cr) {
	cairo_set_source_rgb(cr, 0.94, 0.94, 0.94); cairo_paint(cr);
	cairo_surface_t *b = pic("branding/vista_banner.png");
	if (b) { put(cr, b, 0, 0); put(cr, pic("branding/vista_strip.png"), 0, 72); }
	else {                                                            /* no artwork of Vista here: a band of the same colours, with our name */
		cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, W, 0); cairo_pattern_add_color_stop_rgb(g, 0, 0.02, 0.27, 0.43); cairo_pattern_add_color_stop_rgb(g, 0.6, 0.14, 0.47, 0.54); cairo_pattern_add_color_stop_rgb(g, 1, 0.08, 0.46, 0.44);
		cairo_set_source(cr, g); cairo_rectangle(cr, 0, 0, W, 72); cairo_fill(cr); cairo_pattern_destroy(g);
		cairo_set_source_rgb(cr, 1, 0.70, 0); cairo_rectangle(cr, 0, 72, W, 5); cairo_fill(cr);
		ui_dark_text(false); ui_text(cr, "Segoe UI 24", "Wayhorn", 0, 14, W, 1, 1, 1, 1, 1, false); ui_dark_text(true);
	}
	line(cr, "Wayhorn", 53, 89, 340); line(cr, "Version " WH_VERSION, 53, 105, 340); char v[220]; snprintf(v, sizeof v, "%s (%s)", os_name, kernel); line(cr, v, 53, 122, 350);
	wrapped(cr, "The Wayhorn desktop and its user interface are free software, made by fans and not by Microsoft. Windows Vista, its name and its artwork are trademarks and property of Microsoft Corporation.", 53, 138, 315);
	line(cr, "This product is licensed under the", 53, 236, 300); int tw = ui_text_width(FN, "This product is licensed under the ");
	const char *l1 = "GNU General Public", *l2 = "License"; int w1 = ui_text_width(FN, l1), w2 = ui_text_width(FN, l2); struct rect a = { 53 + tw, 235, w1, 15 }, c = { 53, 249, w2, 15 }; bool hot = inr(a, px, py) || inr(c, px, py);
	double lr = hot ? 0.2 : 0, lg = hot ? 0.6 : 0.4, lb = hot ? 1 : 0.8;
	ui_text(cr, FN, l1, a.x, 236, w1 + 4, 0, lr, lg, lb, 1, false); ui_text(cr, FN, l2, 53, 249, w2 + 4, 0, lr, lg, lb, 1, false); line(cr, "to:", 53 + w2 + 4, 249, 40);
	double ur = lr, ug = lg, ub = lb; ui_dark_rgb(&ur, &ug, &ub); cairo_set_source_rgb(cr, ur, ug, ub);
	cairo_rectangle(cr, a.x, 249, w1, 1); cairo_rectangle(cr, 53, 262, w2, 1); cairo_fill(cr);
	hits[n_hits].r = a; hits[n_hits++].id = B_LICENSE; hits[n_hits].r = c; hits[n_hits++].id = B_LICENSE;
	line(cr, user, 68, 268, 300);
	cairo_set_source_rgb(cr, 0.63, 0.63, 0.63); cairo_rectangle(cr, 53, 304, 350, 1); cairo_fill(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 53, 305, 350, 1); cairo_fill(cr);
	char m[90]; snprintf(m, sizeof m, "Physical memory available to Wayhorn: %s", mem_kb); line(cr, m, 53, 312, 350);
	button(cr, B_OK, "OK", 332, 355, 73, true);
}
static void draw(cairo_t *cr) {
	if (vista) { n_hits = 0; draw_vista(cr); return; }
	n_hits = 0;
	cairo_set_source_rgb(cr, 0.94, 0.94, 0.94); cairo_paint(cr);
	cairo_surface_t *b = pic("branding/banner.png");
	if (b) { put(cr, b, 0, 0); put(cr, pic("branding/strip.png"), 0, 72); }
	else {                                                            /* no build's artwork here: a plain blue band */
		cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, W, 0); cairo_pattern_add_color_stop_rgb(g, 0, 0.10, 0.22, 0.45); cairo_pattern_add_color_stop_rgb(g, 1, 0.35, 0.60, 0.85);
		cairo_set_source(cr, g); cairo_rectangle(cr, 0, 0, W, 72); cairo_fill(cr); cairo_pattern_destroy(g);
		ui_text(cr, "Segoe UI 24", "Wayhorn", 24, 12, 300, 0, 1, 1, 1, 1, false);
	}
	/* the real computer: nothing here pretends to be Windows */
	const char *look = "";
	if (ui_longhorn()) { char p[1200]; ui_asset("branding/banner.png", p, sizeof p); look = strstr(p, "longhorn-plex") ? "4029" : strstr(p, "slate-4053") ? "4053" : strstr(p, "slate-4066") ? "4066" : strstr(p, "beta1") ? "5112" : strstr(p, "longhorn-5048") ? "5048" : strstr(p, "/styles/longhorn-") ? "4074" : ""; }
	else if (own_banner()) look = "5259";
	char v[160]; snprintf(v, sizeof v, *look ? "Version %s (the look of build %s)" : "Version %s", WH_VERSION, look);
	line(cr, "Wayhorn", 52, 89, 340); line(cr, v, 52, 105, 340); line(cr, os_name, 52, 121, 340); line(cr, kernel, 52, 137, 340);
	line(cr, "Free software: see its LICENSE file. In use by:", 52, 170, 340); line(cr, user, 67, 190, 320);
	cairo_set_source_rgb(cr, 0.66, 0.69, 0.72); cairo_rectangle(cr, 52, 239, W - 52 - 9, 1); cairo_fill(cr);
	char m[90]; snprintf(m, sizeof m, "Physical memory available:   %s", mem_kb); line(cr, m, 52, 247, 340);
	button(cr, B_OK, "OK", 330, 289, 74, true);
}
#endif

/* ---------- buffer ---------- */

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) { struct buf *buf = data; wl_buffer_destroy(b); munmap(buf->data, buf->size); free(buf); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };
static void redraw(void) {
	if (!G.configured) return;
	int stride = W * 4; size_t size = (size_t)stride * H;
	int fd = memfd_create(APP, MFD_CLOEXEC);
	if (fd < 0) return;
	if (ftruncate(fd, size) < 0) { close(fd); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) { close(fd); return; }
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, W, H, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *buf = calloc(1, sizeof *buf); buf->data = data; buf->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, buf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, W, H, stride);
	cairo_t *cr = cairo_create(cs); draw(cr); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(G.surface, wb, 0, 0); wl_surface_damage_buffer(G.surface, 0, 0, W, H); wl_surface_commit(G.surface);
}
static void act(int id) {
#ifdef SYSDM
	const char *cmd = id == B_DEVMGR ? "wayhorn-explorer --devices" : id == B_PERF ? "wayhorn-personalize --page effects" : id == B_USERS ? "wayhorn-explorer --users" : NULL;
	if (cmd) { if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); } return; }
	if (id == B_STICKER) { sticker_n++; redraw(); return; }
	if (id >= B_TAB0 && id < B_TAB0 + 4) { tab = id - B_TAB0; redraw(); return; }
#endif
	if (id == B_LICENSE) { if (fork() == 0) { setsid(); execlp("xdg-open", "xdg-open", "https://www.gnu.org/licenses/gpl-3.0.html", (char *)NULL); _exit(127); } return; }
	if (id == B_OK || id == B_CANCEL) G.running = false;
}
static int hit(void) { for (int i = 0; i < n_hits; i++) if (inr(hits[i].r, px, py)) return hits[i].id; return 0; }

/* ---------- input ---------- */

static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) {
			if (xkb_st) xkb_state_unref(xkb_st);
			if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0); xkb_st = xkb_map ? xkb_state_new(xkb_map) : NULL;
			munmap(map, size);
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
	if (sym == XKB_KEY_Escape || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) G.running = false;
#ifdef SYSDM
	int n = 4 - first_tab;                                            /* Ctrl+Tab, Left and Right: the next page */
	if (sym == XKB_KEY_Right || sym == XKB_KEY_Tab) { tab = first_tab + (tab - first_tab + 1) % n; redraw(); }
	if (sym == XKB_KEY_Left || sym == XKB_KEY_ISO_Left_Tab) { tab = first_tab + (tab - first_tab + n - 1) % n; redraw(); }
#endif
}
static const struct wl_keyboard_listener kb_listener = { .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat };
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); redraw(); }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; px = py = -1; mouse_down = false; pressed = 0; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)t; int was = hit(); px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); if (hit() != was) redraw(); }
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button != BTN_LEFT) return;
	mouse_down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	int h = hit(); if (mouse_down) pressed = h; else if (h && h == pressed) { act(h); if (!G.running) return; }
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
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

/* ---------- window ---------- */

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); G.configured = true; redraw(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) { (void)d; (void)t; (void)w; (void)h; (void)s; }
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

int main(int argc, char **argv) {
#ifdef WINSAT
	if (argc > 1 && !strcmp(argv[1], "--text")) {
		if (winsat_run(-1)) return 1;
		static const char *const unit[WS_N] = { "million steps/s", "GB/s", "Gtexel/s", "frames/s", "MB/s" };
		struct winsat w; winsat_load(&w); for (int i = 0; i < WS_N; i++) printf("%-9s %.1f  (%.2f %s)\n", winsat_key[i], w.score[i], w.raw[i], unit[i]);
		printf("base      %.1f\n", w.base); return 0;
	}
	int pfd[2]; if (pipe2(pfd, O_CLOEXEC)) return 1;                      /* the child is made before anything of the window exists */
	pid_t kid = fork(); if (kid == 0) { close(pfd[0]); setpgid(0, 0); _exit(winsat_run(pfd[1])); }
	close(pfd[1]);
#endif
	ui_init(); ui_dark_text(true);
	int lh = ui_longhorn();
	if (lh) FN = "Tahoma 8"; else FN = ui_font;
#ifdef SYSDM
	first_tab = lh ? 0 : 1;
	for (int i = 1; i + 1 < argc; i++) if (!strcmp(argv[i], "--tab")) for (int k = 0; k < 4; k++) if (!strcmp(argv[i + 1], tab_id[k])) tab = k;
	if (tab < first_tab) tab = first_tab;
	const char *title = "System Properties";
#elif defined WINSAT
	const char *title = "Windows Experience Index";
#else
	(void)argc; (void)argv;
	if (!lh && !own_banner()) { vista = true; H = 387; FN = "Tahoma 8"; }
	const char *title = "About Wayhorn";
#endif
	load();
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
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
	xdg_toplevel_set_title(G.top, title);
	xdg_toplevel_set_app_id(G.top, APP);
	xdg_toplevel_set_min_size(G.top, W, H);
	xdg_toplevel_set_max_size(G.top, W, H);
	wl_surface_commit(G.surface);
	G.running = true;
#ifdef WINSAT
	int ret = 1; bool over = kid < 0; if (over) ws_failed = 1;
	while (G.running) {
		if (!wl_loop_prepare(G.display)) break;
		wl_display_flush(G.display);
		struct pollfd pf[2] = { { wl_display_get_fd(G.display), POLLIN, 0 }, { over ? -1 : pfd[0], POLLIN, 0 } };
		int n = poll(pf, 2, over ? -1 : 33);
		if (n > 0 && (pf[0].revents & POLLIN)) { if (wl_display_read_events(G.display) < 0) break; } else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		if (n > 0 && pf[1].revents) {
			char c; if (read(pfd[0], &c, 1) == 1) ws_step = c - '0';
			else { int st = 1; waitpid(kid, &st, 0); over = true; if (WIFEXITED(st) && WEXITSTATUS(st) == 0) { ret = 0; break; } ws_failed = 1; }
		}
		if (!over || ws_failed) redraw();
	}
	if (!over) { kill(kid, SIGKILL); waitpid(kid, NULL, 0); }                /* Cancel: the old scores stay */
	return ret;
#else
	while (G.running && wl_display_dispatch(G.display) != -1) {}
	return 0;
#endif
}
