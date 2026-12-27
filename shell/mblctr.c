/* wayhorn-mblctr: Windows Mobility Center, as Vista's mblctr.exe shows it: a row of tiles (four to a row) on the window's
 * glass, each with its icon (a button: it opens the settings behind it), its state, a control and its name under a
 * rule; the help button on the glass below. Measured on the real one in the VM (a tile 146 x 119); strings from
 * mblctr.exe and batmeter.dll.
 *
 * The tiles, in Vista's order, as this computer has them (a tile whose hardware is missing is left out, as Vista does):
 *   Brightness             the backlight (wayhorn-brightness get / set), when there is one
 *   Volume                 the default output (wayhorn-volumectl get / set / mute)
 *   Battery Status         /sys/class/power_supply (batmeter.dll's levels and texts), the power plan (Power Options' plans,
 *                          activated through wayhorn-explorer --power-plan)
 *   Wireless Network       NetworkManager's radio (nmcli) or rfkill, the signal of the connection (/proc/net/wireless)
 *   External Display       the monitors the compositor has; Connect display opens Display Settings
 *   Presentation Settings  ~/.config/wayhorn/presentation: while presenting, the compositor runs no screen saver, lock,
 *                          screen off or sleep
 * Sync Center and Screen Orientation are left out: Linux has no sync partnerships, and the tablets' rotation is the
 * Display Settings' own.
 * Tests: WAYHORN_MBLCTR_SYS=<dir> reads <dir>/sys instead of /sys; WAYHORN_MBLCTR_TESTBIN=<dir> puts stand-ins for
 * wayhorn-volumectl, wayhorn-brightness, nmcli, wayhorn-explorer... first on PATH (ui.c puts the real ones there). */
#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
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
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

static double now_ms_d(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }

/* ---------- the state of the machine ---------- */
enum { T_BRIGHT, T_VOLUME, T_BATTERY, T_WIRELESS, T_DISPLAY, T_PRESENT, T_N };
static struct {
	bool has_backlight; int bright;
	bool has_audio; int vol; bool muted;
	bool has_battery, ac, charging; int pct, mins_left, mins_full;  /* -1 unknown */
	bool has_wifi, wifi_on, wifi_conn; int signal;          /* 0..100 */
	int outputs;
	bool presenting;
	char plans[12][64], plan_ids[12][32]; int n_plans, plan;
} S;
static int tiles[T_N], n_tiles;
static const char *tile_name[T_N] = { "&Brightness", "&Volume", "B&attery Status", "&Wireless Network", "E&xternal Display", "&Presentation Settings" };

static char *run_read(const char *const av[]) {           /* a short command's first line */
	int p[2]; if (pipe(p)) return NULL;
	pid_t c = fork();
	if (c == 0) { dup2(p[1], 1); close(p[0]); close(p[1]); int nf = open("/dev/null", O_RDWR); if (nf >= 0) { dup2(nf, 0); dup2(nf, 2); } execvp(av[0], (char *const *)av); _exit(127); }
	close(p[1]); if (c < 0) { close(p[0]); return NULL; }
	static char out[4096]; size_t n = 0; ssize_t k;
	while (n < sizeof out - 1 && (k = read(p[0], out + n, sizeof out - 1 - n)) > 0) n += k;
	out[n] = 0; close(p[0]); int st; waitpid(c, &st, 0);
	return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? out : NULL;
}
static void spawn(const char *const av[]) {                /* detached: the setters, the control panels */
	pid_t p = fork();
	if (p == 0) { setsid(); if (fork()) _exit(0); int fd = open("/dev/null", O_RDWR); if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); } execvp(av[0], (char *const *)av); _exit(127); }
	if (p > 0) waitpid(p, NULL, 0);
}
static bool have(const char *cmd) {
	const char *path = getenv("PATH"); if (!path) return false; char b[4096]; snprintf(b, sizeof b, "%s", path);
	for (char *d = strtok(b, ":"); d; d = strtok(NULL, ":")) { char p[600]; snprintf(p, sizeof p, "%s/%s", d, cmd); if (access(p, X_OK) == 0) return true; }
	return false;
}
static int read_int(const char *path, int def) { FILE *f = fopen(path, "r"); int v = def; if (f) { if (fscanf(f, "%d", &v) != 1) v = def; fclose(f); } return v; }
static void read_str(const char *path, char *o, size_t n) { FILE *f = fopen(path, "r"); o[0] = 0; if (f) { if (fgets(o, n, f)) o[strcspn(o, "\n")] = 0; fclose(f); } }
static const char *sysroot(void) { const char *r = getenv("WAYHORN_MBLCTR_SYS"); return r ? r : ""; }   /* tests: a fake /sys */

static void read_battery(void) {
	char d[600]; snprintf(d, sizeof d, "%s/sys/class/power_supply", sysroot());
	DIR *dd = opendir(d); S.has_battery = false; S.ac = false; S.pct = -1; S.mins_left = S.mins_full = -1; S.charging = false;
	long long e_now = 0, e_full = 0, p_now = 0; int nbat = 0; bool any_ac = false;
	if (dd) { struct dirent *de;
		while ((de = readdir(dd))) {
			if (de->d_name[0] == '.') continue;
			char p[900], type[32]; snprintf(p, sizeof p, "%s/%s/type", d, de->d_name); read_str(p, type, sizeof type);
			if (!strcmp(type, "Mains") || !strcmp(type, "USB")) { snprintf(p, sizeof p, "%s/%s/online", d, de->d_name); if (read_int(p, 0)) S.ac = true; any_ac = true; }
			else if (!strcmp(type, "Battery")) {
				snprintf(p, sizeof p, "%s/%s/scope", d, de->d_name); char scope[32]; read_str(p, scope, sizeof scope); if (!strcmp(scope, "Device")) continue;   /* a mouse's battery */
				nbat++; S.has_battery = true;
				char st[32]; snprintf(p, sizeof p, "%s/%s/status", d, de->d_name); read_str(p, st, sizeof st); if (!strcmp(st, "Charging")) S.charging = true;
				long long en = -1, ef = -1, pn = -1;
				snprintf(p, sizeof p, "%s/%s/energy_now", d, de->d_name); en = read_int(p, -1); if (en < 0) { snprintf(p, sizeof p, "%s/%s/charge_now", d, de->d_name); en = read_int(p, -1); }
				snprintf(p, sizeof p, "%s/%s/energy_full", d, de->d_name); ef = read_int(p, -1); if (ef < 0) { snprintf(p, sizeof p, "%s/%s/charge_full", d, de->d_name); ef = read_int(p, -1); }
				snprintf(p, sizeof p, "%s/%s/power_now", d, de->d_name); pn = read_int(p, -1); if (pn < 0) { snprintf(p, sizeof p, "%s/%s/current_now", d, de->d_name); pn = read_int(p, -1); }
				if (en >= 0 && ef > 0) { e_now += en; e_full += ef; } else { snprintf(p, sizeof p, "%s/%s/capacity", d, de->d_name); int c = read_int(p, -1); if (c >= 0) { e_now += c; e_full += 100; } }
				if (pn > 0) p_now += pn;
			}
		}
		closedir(dd); }
	if (!any_ac && !S.has_battery) S.ac = true;                 /* a desktop: always "plugged in" */
	if (S.has_battery && e_full > 0) {
		S.pct = (int)(e_now * 100 / e_full); if (S.pct > 100) S.pct = 100;
		if (p_now > 0) { if (S.charging) S.mins_full = (int)((e_full - e_now) * 60 / p_now); else if (!S.ac) S.mins_left = (int)(e_now * 60 / p_now); }
	}
	(void)nbat;
}
static void read_wifi(void) {
	char d[600]; snprintf(d, sizeof d, "%s/sys/class/net", sysroot());
	DIR *dd = opendir(d); S.has_wifi = false; char ifn[64] = "";
	if (dd) { struct dirent *de; while ((de = readdir(dd))) { char p[900]; snprintf(p, sizeof p, "%s/%s/wireless", d, de->d_name); struct stat st; if (de->d_name[0] != '.' && stat(p, &st) == 0) { S.has_wifi = true; snprintf(ifn, sizeof ifn, "%s", de->d_name); break; } } closedir(dd); }
	if (!S.has_wifi) return;
	S.wifi_on = true;
	if (have("nmcli")) { const char *av[] = { "nmcli", "-t", "-f", "WIFI", "radio", NULL }; char *r = run_read(av); if (r) S.wifi_on = !strncmp(r, "enabled", 7); }
	else if (have("rfkill")) { const char *av[] = { "rfkill", "list", "wifi", NULL }; char *r = run_read(av); if (r) S.wifi_on = !strstr(r, "blocked: yes"); }
	char p[900]; snprintf(p, sizeof p, "%s/sys/class/net/%s/operstate", sysroot(), ifn); char op[32]; read_str(p, op, sizeof op);
	S.wifi_conn = S.wifi_on && !strcmp(op, "up"); S.signal = 0;
	FILE *f = fopen("/proc/net/wireless", "r"); char l[256];
	while (f && fgets(l, sizeof l, f)) { char *c = strchr(l, ':'); if (!c) continue; *c = 0; char *nm = l; while (*nm == ' ') nm++;
		if (!strcmp(nm, ifn)) { float link = 0; if (sscanf(c + 1, "%*d %f", &link) == 1) S.signal = (int)(link * 100 / 70); } }
	if (f) fclose(f);
	if (S.signal > 100) S.signal = 100;
}
static void read_audio(void) {
	const char *av[] = { "wayhorn-volumectl", "get", NULL }; char *r = run_read(av); int v, m;
	S.has_audio = r && sscanf(r, "%d %d", &v, &m) == 2;
	if (S.has_audio) { S.vol = v > 100 ? 100 : v < 0 ? 0 : v; S.muted = m; }
}
static void read_backlight(void) {
	char d[600]; snprintf(d, sizeof d, "%s/sys/class/backlight", sysroot()); DIR *dd = opendir(d); S.has_backlight = false;
	if (dd) { struct dirent *de; while ((de = readdir(dd))) if (de->d_name[0] != '.') { char p[900], q[900]; snprintf(p, sizeof p, "%s/%s/brightness", d, de->d_name); snprintf(q, sizeof q, "%s/%s/max_brightness", d, de->d_name);
			int b = read_int(p, -1), mx = read_int(q, -1); if (b >= 0 && mx > 0) { S.has_backlight = true; S.bright = b * 100 / mx; break; } } closedir(dd); }
}
static void cfg_path(const char *name, char *o, size_t n) { const char *h = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/%s", h ? h : ".", name); }
static void read_presenting(void) { char p[600], l[64]; cfg_path("presentation", p, sizeof p); S.presenting = false; FILE *f = fopen(p, "r"); if (f) { while (fgets(l, sizeof l, f)) if (!strncmp(l, "presenting=1", 12)) S.presenting = true; fclose(f); } }
static void read_plans(void) {                            /* Power Options' plans (shell/pwcpl.c): the three of Vista and the user's */
	static const char *ids[3] = { "balanced", "saver", "high" }, *names[3] = { "Balanced", "Power saver", "High performance" };
	S.n_plans = 3; for (int i = 0; i < 3; i++) { snprintf(S.plan_ids[i], 32, "%s", ids[i]); snprintf(S.plans[i], 64, "%s", names[i]); }
	char p[600], l[300], act[32] = "balanced"; cfg_path("power-plans", p, sizeof p); FILE *f = fopen(p, "r");
	while (f && fgets(l, sizeof l, f)) {
		char id[32], nm[64];
		if (sscanf(l, "active=%31s", act) == 1) continue;
		if (sscanf(l, "plan=%31[^|]|%63[^|]|", id, nm) == 2) { int k = -1; for (int i = 0; i < S.n_plans; i++) if (!strcmp(S.plan_ids[i], id)) k = i; if (k < 0 && S.n_plans < 12) k = S.n_plans++; if (k >= 0) { snprintf(S.plan_ids[k], 32, "%s", id); snprintf(S.plans[k], 64, "%s", nm); } }
	}
	if (f) fclose(f);
	S.plan = 0; for (int i = 0; i < S.n_plans; i++) if (!strcmp(S.plan_ids[i], act)) S.plan = i;
}
static double drag_until;                                /* the slider being dragged: the machine is not read back meanwhile */
static void refresh(void) {
	read_battery(); read_wifi(); read_presenting(); read_plans();
	if (now_ms_d() > drag_until) { read_audio(); read_backlight(); }
}
static void build_tiles(void) {
	n_tiles = 0;
	if (S.has_backlight) tiles[n_tiles++] = T_BRIGHT;
	tiles[n_tiles++] = T_VOLUME;
	tiles[n_tiles++] = T_BATTERY;
	if (S.has_wifi) tiles[n_tiles++] = T_WIRELESS;
	tiles[n_tiles++] = T_DISPLAY;
	tiles[n_tiles++] = T_PRESENT;
}

/* ---------- windows ---------- */
static struct {
	struct wl_display *display; struct wl_compositor *compositor; struct wl_shm *shm; struct wl_seat *seat;
	struct wl_pointer *pointer; struct wl_keyboard *keyboard; struct xdg_wm_base *wm; bool running;
	struct wl_surface *s; struct xdg_surface *xs; struct xdg_toplevel *top; int w, h; bool configured;
} G;
static uint32_t outputs[16]; static int n_outputs;
static double px = -1, py = -1; static bool mouse_down; static int hover = -1, press = -1, focus = -1; static uint32_t last_serial; static bool ptr_in;
static cairo_surface_t *I_bright, *I_vol, *I_volmute, *I_disp0, *I_disp1, *I_pres0, *I_pres1, *I_wifi[10], *I_help, *I_battery, *I_thumb;
struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) { struct buf *bf = data; wl_buffer_destroy(b); munmap(bf->data, bf->size); free(bf); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };
static void draw(cairo_t *cr);
static void paint(void) {
	if (!G.configured || G.w <= 0 || G.h <= 0) return;
	int stride = G.w * 4; size_t size = (size_t)stride * G.h;
	int fd = memfd_create("wayhorn-mblctr", MFD_CLOEXEC); if (fd < 0 || ftruncate(fd, size) < 0) { if (fd >= 0) close(fd); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size); struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, G.w, G.h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buffer_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, G.w, G.h, stride);
	cairo_t *cr = cairo_create(cs); draw(cr); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(G.s, wb, 0, 0); wl_surface_damage_buffer(G.s, 0, 0, G.w, G.h); wl_surface_commit(G.s);
}

/* ---------- layout (measured, client coordinates): the tiles' panel at 10,8, a tile 146 x 119, the glass 25 below ---------- */
#define TW 146
#define TH 119
#define PX 10
#define PY 8
static int cols(void) { return n_tiles < 4 ? n_tiles : 4; }
static int rows(void) { return (n_tiles + 3) / 4; }
static int win_w(void) { return PX * 2 + cols() * TW; }
static int win_h(void) { return PY + rows() * TH + 25; }
static void tile_xy(int k, double *x, double *y) { *x = PX + (k % 4) * TW; *y = PY + (k / 4) * TH; }
/* what can be hit, per tile: its icon, its control (slider / combo / button / Mute) */
enum { H_ICON = 0, H_CTRL, H_MUTE, H_PER };
#define H_TILE(k, part) (100 + (k) * H_PER + (part))
#define H_HELP 90
#define H_PLAN0 200
static bool plan_open; static int plan_tile = -1;
static int drag_tile = -1;

static void grey(cairo_t *cr, double x, double y, double w, double h, int v) { cairo_set_source_rgb(cr, v / 255.0, v / 255.0, v / 255.0); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); }
static void icon(cairo_t *cr, cairo_surface_t *s, double x, double y) { if (s) { cairo_set_source_surface(cr, s, x, y); cairo_paint(cr); } }
static int wrap(cairo_t *cr, const char *t, double x, double y, double w, int maxl, double g) {
	char line[256] = ""; int n = 0; const char *p = t;
	while (*p && n < maxl) {
		const char *we = p; while (*we && *we != ' ') we++;
		char tryl[300]; snprintf(tryl, sizeof tryl, "%s%s%.*s", line, line[0] ? " " : "", (int)(we - p), p);
		if (line[0] && ui_text_width(ui_font, tryl) > w) { ui_text(cr, ui_font, line, x, y + 15 * n++, w, 0, g, g, g, 1, false); snprintf(line, sizeof line, "%.*s", (int)(we - p), p); }
		else snprintf(line, sizeof line, "%s", tryl);
		p = we; while (*p == ' ') p++;
	}
	if (line[0] && n < maxl) ui_text(cr, ui_font, line, x, y + 15 * n++, w, 0, g, g, g, 1, false);
	return n;
}
static void button(cairo_t *cr, int id, const char *label, double x, double y, double w, double h) {
	bool hot = hover == id;
	ui_button_frame(cr, x, y, w, h, ui_button_state(true, hot, hot && press == id && mouse_down, false));
	ui_text_mn(cr, ui_font, label, x, y + (h - 15) / 2, w, 1, 0, 0, 0, 1, false);
	if (focus == id) { cairo_set_source_rgba(cr, 0, 0, 0, 0.6); double d[] = { 1, 1 }; cairo_set_dash(cr, d, 2, 0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 3.5, y + 3.5, w - 7, h - 7); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0); }
}
/* the tile's slider: Vista's wedge (it widens to the right), three ticks, the theme's thumb */
static void slider(cairo_t *cr, int id, double x, double y, int val, bool enabled) {
	double w = 111;
	cairo_new_path(cr); cairo_move_to(cr, x, y + 15); cairo_line_to(cr, x + w, y + 1); cairo_line_to(cr, x + w, y + 15); cairo_close_path(cr);
	cairo_set_source_rgb(cr, 218 / 255.0, 225 / 255.0, 231 / 255.0); cairo_fill(cr);
	grey(cr, x, y + 15, w + 1, 1, 180); grey(cr, x, y + 16, w + 1, 1, 236);
	for (int i = 0; i < 3; i++) grey(cr, x + round(i * w / 2), y, 1, 15, 210);
	double tx = round(x + val * (w - 10) / 100.0);
	int st = !enabled ? 4 : drag_tile >= 0 && hover == id ? 2 : hover == id ? 1 : 0;
	if (ui_vstyle_glyph(cr, "controls/trackbar_thumb", st, tx, y - 1, 11, 19)) {}
	else if (I_thumb) { cairo_save(cr); cairo_rectangle(cr, tx, y - 1, 11, 19); cairo_clip(cr); cairo_set_source_surface(cr, I_thumb, tx, y - 1 - st * 19); cairo_paint(cr); cairo_restore(cr); }
}
static void battery_text(char *b, size_t n) {
	if (!S.has_battery) { snprintf(b, n, "%s", S.ac ? "Plugged in and not charging" : "No battery is detected"); return; }
	if (S.ac) {
		if (S.pct >= 100) snprintf(b, n, "Fully charged (100%%)");
		else if (S.charging) snprintf(b, n, "%d%% available (plugged in, charging)", S.pct);
		else snprintf(b, n, "%d%% available (plugged in, not charging)", S.pct);
	} else if (S.mins_left >= 60) snprintf(b, n, "%d hr %02d min (%d%%) remaining", S.mins_left / 60, S.mins_left % 60, S.pct);
	else if (S.mins_left >= 0) snprintf(b, n, "%d min (%d%%) remaining", S.mins_left, S.pct);
	else snprintf(b, n, "%d%% remaining", S.pct);
}
static void battery_icon(cairo_t *cr, double x, double y) {   /* batmeter.dll's 32 px strip: 0-9 green, 10-18 yellow, 19-25 red, 26 empty, 27 none, 30 the plug */
	int f;
	if (!S.has_battery) f = 26;
	else { int p = S.pct < 0 ? 100 : S.pct; if (p > 25) f = (p - 1) / 10; else if (p > 10) f = 10 + (p - 11) * 9 / 15; else f = 19 + p * 6 / 10; if (f > 25) f = 25; if (p > 25 && f > 9) f = 9; }
	if (!I_battery) return;
	cairo_save(cr); cairo_rectangle(cr, x, y, 32, 32); cairo_clip(cr); cairo_set_source_surface(cr, I_battery, x - 32 * f, y); cairo_paint(cr);
	if (S.ac) { cairo_set_source_surface(cr, I_battery, x - 32 * 30, y); cairo_paint(cr); }
	cairo_restore(cr);
}
static void draw_tile(cairo_t *cr, int k) {
	double x, y; tile_xy(k, &x, &y);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + 40);
	cairo_pattern_add_color_stop_rgb(g, 0, 240 / 255.0, 240 / 255.0, 240 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 1, 1, 1);
	cairo_set_source(cr, g); cairo_rectangle(cr, x, y, TW, TH); cairo_fill(cr); cairo_pattern_destroy(g);
	grey(cr, x, y, TW, 1, 220); grey(cr, x, y, 1, TH, 220); grey(cr, x + TW - 1, y, 1, TH, 180); grey(cr, x, y + TH - 1, TW, 1, 180);
	if (k >= n_tiles) return;                                     /* an empty place of the last row */
	int t = tiles[k];
	/* the icon: a button, as a toolbar's */
	int hi = H_TILE(k, H_ICON);
	if (hover == hi || focus == hi) ui_glass_hover(cr, x + 6, y + 8, 38, 38, 2, press == hi && mouse_down ? 1 : 0);
	if (focus == hi) { cairo_set_source_rgba(cr, 0.45, 0, 0, 0.7); double d[] = { 1, 1 }; cairo_set_dash(cr, d, 2, 0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 8.5, y + 10.5, 33, 33); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0); }
	double ix = x + 9, iy = y + 11, sx = x + 51, sy = y + 14, cx = x + 8, cy = y + 64; char b[160];
	const double sg = 0.43;                                      /* the state's grey */
	switch (t) {
	case T_BRIGHT:
		icon(cr, I_bright, ix, iy);
		slider(cr, H_TILE(k, H_CTRL), x + 17, y + 64, S.bright, true);
		break;
	case T_VOLUME:
		icon(cr, S.muted || !S.has_audio ? I_volmute : I_vol, ix, iy);
		if (!S.has_audio) { wrap(cr, "No audio devices available", sx, sy, TW - 58, 2, sg); break; }
		ui_checkbox(cr, x + 51, y + 22, S.muted, true, hover == H_TILE(k, H_MUTE), false); ui_text_mn(cr, ui_font, "&Mute", x + 69, y + 20, 70, 0, 0, 0, 0, 1, false);
		slider(cr, H_TILE(k, H_CTRL), x + 17, y + 64, S.vol, true);
		break;
	case T_BATTERY:
		battery_icon(cr, ix, iy); battery_text(b, sizeof b); wrap(cr, b, sx, sy, TW - 58, 3, sg);
		ui_combo_frame(cr, cx, cy, 130, 21, true, hover == H_TILE(k, H_CTRL), plan_open && plan_tile == k);
		ui_text(cr, ui_font, S.plans[S.plan], cx + 6, cy + 3, 100, 0, 0, 0, 0, 1, false);
		break;
	case T_WIRELESS: {
		int lvl = !S.wifi_on ? 0 : !S.wifi_conn ? 9 : S.signal >= 80 ? 6 : S.signal >= 60 ? 5 : S.signal >= 40 ? 4 : S.signal >= 20 ? 3 : S.signal > 0 ? 2 : 1;
		icon(cr, I_wifi[lvl], ix, iy);
		/* the strength is the bars of the icon: the sentence (mblctr.exe's "Connected and connection strength is ...") does not fit in three lines */
		if (!S.wifi_on) snprintf(b, sizeof b, "Wireless off"); else if (!S.wifi_conn) snprintf(b, sizeof b, "Not connected"); else snprintf(b, sizeof b, "Connected");
		wrap(cr, b, sx, sy, TW - 58, 3, sg);
		button(cr, H_TILE(k, H_CTRL), S.wifi_on ? "&Turn wireless off" : "&Turn wireless on", cx, cy, 130, 22);
		break; }
	case T_DISPLAY:
		icon(cr, n_outputs > 1 ? I_disp1 : I_disp0, ix, iy);
		if (n_outputs > 2) snprintf(b, sizeof b, "%d displays connected", n_outputs - 1); else snprintf(b, sizeof b, "%s", n_outputs > 1 ? "Display connected" : "No display connected");
		wrap(cr, b, sx, sy, TW - 58, 3, sg);
		button(cr, H_TILE(k, H_CTRL), "&Connect display", cx, cy, 130, 22);
		break;
	case T_PRESENT:
		icon(cr, S.presenting ? I_pres1 : I_pres0, ix, iy);
		wrap(cr, S.presenting ? "Presenting" : "Not presenting", sx, sy, TW - 58, 3, sg);
		button(cr, H_TILE(k, H_CTRL), S.presenting ? "T&urn off" : "T&urn on", cx, cy, 130, 22);
		break;
	}
	/* the rule, and the tile's name under it */
	cairo_pattern_t *r = cairo_pattern_create_linear(x + 12, 0, x + TW - 12, 0);
	cairo_pattern_add_color_stop_rgba(r, 0, 0.86, 0.86, 0.86, 0.2); cairo_pattern_add_color_stop_rgba(r, 0.15, 0.86, 0.86, 0.86, 1); cairo_pattern_add_color_stop_rgba(r, 0.85, 0.86, 0.86, 0.86, 1); cairo_pattern_add_color_stop_rgba(r, 1, 0.86, 0.86, 0.86, 0.2);
	cairo_set_source(cr, r); cairo_rectangle(cr, x + 12, y + 95, TW - 24, 1); cairo_fill(cr); cairo_pattern_destroy(r);
	ui_text_mn(cr, ui_font, tile_name[t], x, y + 99, TW, 1, 0, 0, 0, 1, false);
}
static void draw(cairo_t *cr) {
	cairo_save(cr); cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_paint(cr); cairo_restore(cr);   /* the frame's glass shows through */
	int nslots = rows() * cols();
	for (int k = 0; k < nslots; k++) draw_tile(cr, k);
	double hx = G.w - 25, hy = G.h - 21;
	if (hover == H_HELP) ui_glass_hover(cr, hx - 3, hy - 3, 22, 22, 3, 2);
	icon(cr, I_help, hx, hy);
	if (plan_open && plan_tile >= 0) {                           /* the power plans' list, under the combo */
		double x, y; tile_xy(plan_tile, &x, &y); x += 8; y += 64 + 21;
		double h = S.n_plans * 17 + 2;
		if (y + h > G.h) y = y - 21 - h;                          /* no room under it: over it */
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x, y, 130, h); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.39, 0.39, 0.39); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, 129, h - 1); cairo_stroke(cr);
		for (int i = 0; i < S.n_plans; i++) { bool hl = hover == H_PLAN0 + i; if (hl) { ui_set_highlight(cr); cairo_rectangle(cr, x + 1, y + 1 + i * 17, 128, 17); cairo_fill(cr); }
			ui_text(cr, ui_font, S.plans[i], x + 4, y + 1 + i * 17, 122, 0, hl, hl, hl, 1, false); }
	}
}
static bool inr(double x, double y, double w, double h) { return px >= x && px < x + w && py >= y && py < y + h; }
static int hit(void) {
	if (plan_open && plan_tile >= 0) {
		double x, y; tile_xy(plan_tile, &x, &y); x += 8; y += 64 + 21; double h = S.n_plans * 17 + 2; if (y + h > G.h) y = y - 21 - h;
		for (int i = 0; i < S.n_plans; i++) if (inr(x, y + 1 + i * 17, 130, 17)) return H_PLAN0 + i;
	}
	if (inr(G.w - 28, G.h - 24, 22, 22)) return H_HELP;
	for (int k = 0; k < n_tiles; k++) {
		double x, y; tile_xy(k, &x, &y); int t = tiles[k];
		if (inr(x + 6, y + 8, 38, 38)) return H_TILE(k, H_ICON);
		if (t == T_VOLUME && S.has_audio && inr(x + 49, y + 19, 60, 18)) return H_TILE(k, H_MUTE);
		if ((t == T_VOLUME && S.has_audio) || t == T_BRIGHT) { if (inr(x + 12, y + 58, 122, 26)) return H_TILE(k, H_CTRL); }
		else if (t != T_VOLUME && inr(x + 8, y + 64, 130, 22)) return H_TILE(k, H_CTRL);
	}
	return -1;
}

/* ---------- actions ---------- */
static double last_set; static int pending_val = -1, pending_tile = -1;
static void set_level(int t, int v, bool now) {            /* the slider's value, sent at most every 80 ms while dragging */
	if (t == T_VOLUME) S.vol = v; else S.bright = v < 1 ? 1 : v;
	pending_val = v; pending_tile = t;
	if (!now && now_ms_d() - last_set < 80) return;
	char b[16]; snprintf(b, sizeof b, "%d", t == T_BRIGHT && v < 1 ? 1 : v);
	if (t == T_VOLUME) { const char *av[] = { "wayhorn-volumectl", "set", b, NULL }; spawn(av); }
	else { const char *av[] = { "wayhorn-brightness", "set", b, NULL }; spawn(av); }
	last_set = now_ms_d(); pending_val = -1; drag_until = now_ms_d() + 1500;
}
static void slider_at(int k) {
	double x, y; tile_xy(k, &x, &y); double v = (px - (x + 17) - 5) * 100.0 / (111 - 10);
	set_level(tiles[k], (int)fmax(0, fmin(100, round(v))), false);
}
static void set_presenting(bool on) {
	char p[600], d[600]; cfg_path("presentation", p, sizeof p); snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	FILE *f = fopen(p, "w"); if (f) { fprintf(f, "presenting=%d\n", on); fclose(f); }
	S.presenting = on;
}
static void open_for(int t) {                              /* the icon: the settings behind the tile */
	if (t == T_BRIGHT || t == T_BATTERY) { const char *av[] = { "wayhorn-explorer", "--power", NULL }; spawn(av); }
	else if (t == T_VOLUME) { const char *av[] = { "wayhorn-sound", NULL }; spawn(av); }
	else if (t == T_WIRELESS) { const char *av[] = { "wayhorn-network", NULL }; spawn(av); }
	else if (t == T_DISPLAY) { const char *av[] = { "wayhorn-personalize", "--page", "display", NULL }; spawn(av); }
	else if (t == T_PRESENT) set_presenting(!S.presenting);
}
static void control(int k) {
	int t = tiles[k];
	if (t == T_BATTERY) { plan_open = !plan_open; plan_tile = k; }
	else if (t == T_WIRELESS) {
		bool on = !S.wifi_on;
		if (have("nmcli")) { const char *av[] = { "nmcli", "radio", "wifi", on ? "on" : "off", NULL }; spawn(av); }
		else { const char *av[] = { "rfkill", on ? "unblock" : "block", "wifi", NULL }; spawn(av); }
		S.wifi_on = on; if (!on) S.wifi_conn = false;
	}
	else if (t == T_DISPLAY) { const char *av[] = { "wayhorn-personalize", "--page", "display", NULL }; spawn(av); }
	else if (t == T_PRESENT) set_presenting(!S.presenting);
}
static void choose_plan(int i) {
	if (i < 0 || i >= S.n_plans) return; S.plan = i; plan_open = false;
	const char *av[] = { "wayhorn-explorer", "--power-plan", S.plan_ids[i], NULL }; spawn(av);
}
static void resize_to_tiles(void) {
	int w = win_w(), h = win_h();
	if (w != G.w || h != G.h) { G.w = w; G.h = h; xdg_toplevel_set_min_size(G.top, w, h); xdg_toplevel_set_max_size(G.top, w, h); }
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
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)sf; (void)keys; last_serial = s; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp); }
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; (void)r; (void)del; }
static int focusable(int *list) {                          /* the Tab order: each tile's icon, then its controls */
	int n = 0;
	for (int k = 0; k < n_tiles; k++) { int t = tiles[k]; list[n++] = H_TILE(k, H_ICON); if (t == T_VOLUME && S.has_audio) list[n++] = H_TILE(k, H_MUTE); if (t != T_VOLUME || S.has_audio) list[n++] = H_TILE(k, H_CTRL); }
	list[n++] = H_HELP; return n;
}
static void help(void) { const char *av[] = { "wayhorn-help", "Windows Mobility Center", NULL }; spawn(av); }
static void activate(int h) {
	if (h == H_HELP) { help(); return; }
	if (h >= H_PLAN0 && h < H_PLAN0 + 12) { choose_plan(h - H_PLAN0); return; }
	if (h < 100) return;
	int k = (h - 100) / H_PER, part = (h - 100) % H_PER; if (k >= n_tiles) return;
	if (part == H_ICON) open_for(tiles[k]);
	else if (part == H_MUTE) { const char *av[] = { "wayhorn-volumectl", "mute", NULL }; spawn(av); S.muted = !S.muted; drag_until = now_ms_d() + 1500; }
	else if (part == H_CTRL && tiles[k] != T_VOLUME && tiles[k] != T_BRIGHT) control(k);
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)time; last_serial = serial;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	bool alt = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;
	bool shift = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
	int list[40], n = focusable(list), cur = -1; for (int i = 0; i < n; i++) if (list[i] == focus) cur = i;
	if (plan_open) {
		if (sym == XKB_KEY_Escape) plan_open = false;
		else if (sym == XKB_KEY_Down) S.plan = (S.plan + 1) % S.n_plans; else if (sym == XKB_KEY_Up) S.plan = (S.plan + S.n_plans - 1) % S.n_plans;
		else if (sym == XKB_KEY_Return || sym == XKB_KEY_space) choose_plan(S.plan);
		paint(); return;
	}
	if (sym == XKB_KEY_Escape || (alt && sym == XKB_KEY_F4)) { G.running = false; return; }
	if (sym == XKB_KEY_Tab) focus = list[cur < 0 ? (shift ? n - 1 : 0) : (cur + (shift ? n - 1 : 1)) % n];
	else if (sym == XKB_KEY_F1) help();
	else if (sym == XKB_KEY_Return || sym == XKB_KEY_space) { if (focus >= 0) activate(focus); }
	else if ((sym == XKB_KEY_Left || sym == XKB_KEY_Right || sym == XKB_KEY_Up || sym == XKB_KEY_Down || sym == XKB_KEY_Prior || sym == XKB_KEY_Next) && focus >= 100) {
		int kk = (focus - 100) / H_PER, part = (focus - 100) % H_PER;
		if (kk < n_tiles && part == H_CTRL && (tiles[kk] == T_VOLUME || tiles[kk] == T_BRIGHT)) {
			int v = tiles[kk] == T_VOLUME ? S.vol : S.bright, step = sym == XKB_KEY_Prior || sym == XKB_KEY_Next ? 20 : 2;
			v += (sym == XKB_KEY_Right || sym == XKB_KEY_Up || sym == XKB_KEY_Prior) ? step : -step; set_level(tiles[kk], v < 0 ? 0 : v > 100 ? 100 : v, true);
		}
	} else if (alt) {                                        /* the tiles' mnemonics: Alt+V Volume, Alt+M Mute... */
		char c = (char)tolower((int)xkb_keysym_to_utf32(sym));
		for (int kk = 0; kk < n_tiles; kk++) { const char *m = strchr(tile_name[tiles[kk]], '&'); if (m && tolower(m[1]) == c) focus = H_TILE(kk, tiles[kk] == T_VOLUME || tiles[kk] == T_BRIGHT ? H_CTRL : H_ICON); }
		if (c == 'm') for (int kk = 0; kk < n_tiles; kk++) if (tiles[kk] == T_VOLUME) activate(H_TILE(kk, H_MUTE));
	}
	paint();
}
static const struct wl_keyboard_listener kb_listener = { .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat };
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)sf; last_serial = s; ptr_in = true; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); hover = hit(); paint(); }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; ptr_in = false; hover = -1; paint(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (drag_tile >= 0) { slider_at(drag_tile); paint(); return; }
	int h = hit(); if (h != hover) { hover = h; paint(); }
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)t; last_serial = serial;
	bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (button != BTN_LEFT) return;
	mouse_down = down; int h = hit();
	if (down) {
		press = h;
		if (plan_open && (h < H_PLAN0 || h >= H_PLAN0 + 12) && h != H_TILE(plan_tile, H_CTRL)) { plan_open = false; press = -1; }
		else if (h >= 100 && h < H_PLAN0) { int k = (h - 100) / H_PER, part = (h - 100) % H_PER;
			focus = h;
			if (part == H_CTRL && (tiles[k] == T_VOLUME || tiles[k] == T_BRIGHT)) { drag_tile = k; slider_at(k); press = -1; } }
	} else {
		if (drag_tile >= 0) { int t = tiles[drag_tile]; drag_tile = -1; if (pending_val >= 0 && pending_tile == t) set_level(t, pending_val, true); }
		else if (press >= 0 && press == h) activate(h);
		press = -1;
	}
	paint();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (a != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
	int h = hit(); if (h < 100 || h >= H_PLAN0) return;
	int k = (h - 100) / H_PER; if (tiles[k] != T_VOLUME && tiles[k] != T_BRIGHT) return;
	int cur = tiles[k] == T_VOLUME ? S.vol : S.bright; cur += wl_fixed_to_double(v) > 0 ? -2 : 2;
	set_level(tiles[k], cur < 0 ? 0 : cur > 100 ? 100 : cur, true); paint();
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
	else if (!strcmp(iface, wl_output_interface.name) && n_outputs < 16) outputs[n_outputs++] = name;   /* External Display counts them */
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; for (int i = 0; i < n_outputs; i++) if (outputs[i] == n) { outputs[i] = outputs[--n_outputs]; paint(); break; } }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); G.configured = true; paint(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) { (void)d; (void)t; (void)w; (void)h; (void)s; }
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; G.running = false; }
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };
static cairo_surface_t *png(const char *rel) {
	char p[1200]; snprintf(p, sizeof p, "%s/%s", ui_assets_dir(), rel);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
	return s;
}
int main(int argc, char **argv) {
	signal(SIGPIPE, SIG_IGN);
	if (argc > 1 && !strcmp(argv[1], "--dump")) {                /* tests: what the tiles would show */
		refresh(); build_tiles(); char b[160]; battery_text(b, sizeof b);
		printf("backlight %d (%d%%)  audio %d (%d%%, muted %d)  battery %d ac %d charging %d %d%% left %d full %d: %s\nwifi %d on %d conn %d signal %d  presenting %d  plan %s\ntiles:",
			S.has_backlight, S.bright, S.has_audio, S.vol, S.muted, S.has_battery, S.ac, S.charging, S.pct, S.mins_left, S.mins_full, b, S.has_wifi, S.wifi_on, S.wifi_conn, S.signal, S.presenting, S.plans[S.plan]);
		for (int k = 0; k < n_tiles; k++) { char nm[64]; printf(" [%s]", ui_strip_mn(tile_name[tiles[k]], nm, sizeof nm)); } printf("\n"); return 0;
	}
	ui_init(); ui_dark_text(true);
	const char *tb = getenv("WAYHORN_MBLCTR_TESTBIN");         /* tests: stand-ins for the setters, before ui.c's own PATH */
	if (tb) { char np[8192]; snprintf(np, sizeof np, "%s:%s", tb, getenv("PATH") ? getenv("PATH") : ""); setenv("PATH", np, 1); }
	I_bright = png("mblctr/brightness.png"); I_vol = png("mblctr/volume.png"); I_volmute = png("mblctr/volume_mute.png");
	I_disp0 = png("mblctr/display_none.png"); I_disp1 = png("mblctr/display_on.png"); I_pres0 = png("mblctr/present_off.png"); I_pres1 = png("mblctr/present_on.png");
	I_help = png("mblctr/help.png"); I_battery = png("mblctr/battery.png"); I_thumb = png("personalize/trk_thumb.png");
	for (int i = 0; i < 10; i++) { char p[64]; snprintf(p, sizeof p, "mblctr/wifi_%d.png", 150 + i); I_wifi[i] = png(p); }
	refresh(); build_tiles();
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display); wl_registry_add_listener(reg, &reg_listener, NULL); wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);
	G.w = win_w(); G.h = win_h();
	G.s = wl_compositor_create_surface(G.compositor); G.xs = xdg_wm_base_get_xdg_surface(G.wm, G.s); xdg_surface_add_listener(G.xs, &xs_listener, NULL);
	G.top = xdg_surface_get_toplevel(G.xs); xdg_toplevel_add_listener(G.top, &top_listener, NULL);
	xdg_toplevel_set_title(G.top, "Windows Mobility Center"); xdg_toplevel_set_app_id(G.top, "wayhorn-mblctr");
	xdg_toplevel_set_min_size(G.top, G.w, G.h); xdg_toplevel_set_max_size(G.top, G.w, G.h);
	wl_surface_commit(G.s);
	G.running = true; double next = now_ms_d() + 2000;
	while (G.running) {
		wl_display_flush(G.display);
		if (!wl_loop_prepare(G.display)) break;
		struct pollfd pf = { wl_display_get_fd(G.display), POLLIN, 0 };
		int wait = (int)fmax(0, next - now_ms_d()); if (pending_val >= 0) wait = 80;
		if (poll(&pf, 1, wait) > 0) wl_display_read_events(G.display); else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		if (pending_val >= 0 && drag_tile < 0) set_level(pending_tile, pending_val, true);
		if (now_ms_d() >= next) {                               /* the battery, the radio, the plan: as they change */
			next = now_ms_d() + 2000;
			int before = n_tiles; refresh(); build_tiles();
			if (n_tiles != before) resize_to_tiles();
			paint();
		}
	}
	return 0;
}
