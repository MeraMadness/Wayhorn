/* wayhorn-mixer: the Volume Mixer ("Mixer" in the speaker flyout, or sndvol.exe on Vista). A Device group with the default
 * speaker and microphone, and an Applications group with one strip per playing stream. Sliders and mute buttons act on
 * PipeWire / PulseAudio through wpctl and pactl. */
#define _GNU_SOURCE
#include <cairo.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#define W 480
#define H 328
#define MENU_H 22
#define TRK_Y 142                 /* slider track: top y and length */
#define TRK_L 112
#define MAX_APPS 6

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
} G;

/* what a strip controls */
enum { T_SINK = -1, T_SOURCE = -2 };       /* anything >= 0 is a sink input id */
struct strip {
	int target;
	char name[80];
	int vol;                                 /* percent */
	bool mute, wedge;
	double cx;                               /* column centre */
};
static struct strip dev[2];
static struct strip apps[MAX_APPS];
static int n_apps;
static struct strip *drag;
static long last_apply_ms;
static double px = -1, py = -1;
static bool mouse_down;
static cairo_surface_t *img_spk, *img_on, *img_off, *img_app;

static bool in(double x, double y, double rx, double ry, double rw, double rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }

/* ---------- audio through wpctl / pactl: every call runs in a child, nothing blocks the window ---------- */

static void run(const char *cmd) {
	pid_t pid = fork();
	if (pid == 0) {
		int nul = open("/dev/null", O_RDWR);
		if (nul >= 0) { dup2(nul, 1); dup2(nul, 2); }
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
}

/* ---------- choosing the device: the label under the speaker or the microphone opens a list of outputs / inputs ---------- */
struct adev { char name[160], desc[96]; };
static struct adev devs[2][16]; static int n_devs[2];                     /* [0] outputs (sinks), [1] inputs (sources, no monitors) */
static char def_dev[2][160];
static int dd_kind = -1, dd_hot = -1;                                     /* the open drop-down list, -1 when none */
#define DD_W 210
#define DD_ROW 22

static void load_devices(int kind) {
	FILE *f = popen(kind ? "pactl list sources 2>/dev/null; echo @DEF; pactl get-default-source 2>/dev/null"
	                     : "pactl list sinks 2>/dev/null; echo @DEF; pactl get-default-sink 2>/dev/null", "r");
	if (!f) return;
	char l[512]; struct adev *cur = NULL; bool def = false;
	n_devs[kind] = 0;
	while (fgets(l, sizeof l, f)) {
		l[strcspn(l, "\n")] = 0;
		if (def) { snprintf(def_dev[kind], sizeof def_dev[kind], "%s", l); def = false; continue; }
		if (!strcmp(l, "@DEF")) { def = true; continue; }
		char *t = l; while (*t == ' ' || *t == '\t') t++;
		if (!strncmp(t, "Name: ", 6)) {
			cur = NULL;
			size_t nl = strlen(t + 6);
			if (kind && nl > 8 && !strcmp(t + 6 + nl - 8, ".monitor")) continue;   /* a speaker's monitor is not a microphone */
			if (n_devs[kind] < 16) { cur = &devs[kind][n_devs[kind]++]; snprintf(cur->name, sizeof cur->name, "%s", t + 6); snprintf(cur->desc, sizeof cur->desc, "%s", t + 6); }
		} else if (cur && !strncmp(t, "Description: ", 13)) snprintf(cur->desc, sizeof cur->desc, "%s", t + 13);
	}
	pclose(f);
}
static const char *dev_label(int kind) {                                 /* the default device's name, as Vista labels the strip */
	for (int i = 0; i < n_devs[kind]; i++) if (!strcmp(devs[kind][i].name, def_dev[kind])) return devs[kind][i].desc;
	return kind ? "Microphone" : "Speakers";
}
static void dd_rect(int kind, double *x, double *y, double *w, double *h) {
	double cx = kind ? 177 : 77;
	double tw = 0; for (int i = 0; i < n_devs[kind]; i++) tw = fmax(tw, ui_text_width(ui_font, devs[kind][i].desc));
	*w = fmin(fmax(DD_W, tw + 50), W - 8); *h = n_devs[kind] * DD_ROW + 6; *y = 125;
	*x = cx - 44; if (*x + *w > W - 4) *x = W - 4 - *w; if (*x < 4) *x = 4;
}
static void set_default(int kind, int i) {
	char cmd[400];
	snprintf(cmd, sizeof cmd, "pactl %s '%s'", kind ? "set-default-source" : "set-default-sink", devs[kind][i].name);
	run(cmd);
	snprintf(def_dev[kind], sizeof def_dev[kind], "%s", devs[kind][i].name);
}

static void parse_device(struct strip *s, const char *line) {
	double v;
	if (sscanf(line, "Volume: %lf", &v) == 1) s->vol = (int)(v * 100 + 0.5);
	s->mute = strstr(line, "[MUTED]") != NULL;
}

/* one shell command prints all three: "S" + sink line, "M" + source line, then the sink inputs */
static int poll_fd = -1;
static pid_t poll_pid;
static char poll_buf[32768];
static size_t poll_len;

static void refresh_start(void) {
	if (poll_fd >= 0 || drag) return;
	int p[2];
	if (pipe2(p, O_CLOEXEC) < 0) return;
	poll_pid = fork();
	if (poll_pid == 0) {
		dup2(p[1], 1);
		int nul = open("/dev/null", O_WRONLY); if (nul >= 0) dup2(nul, 2);
		execl("/bin/sh", "sh", "-c",
			"echo S; wpctl get-volume @DEFAULT_AUDIO_SINK@; echo M; wpctl get-volume @DEFAULT_AUDIO_SOURCE@; echo A; pactl list sink-inputs",
			(char *)NULL);
		_exit(127);
	}
	close(p[1]);
	if (poll_pid < 0) { close(p[0]); return; }
	poll_fd = p[0]; poll_len = 0;
}

static void parse_all(void) {
	poll_buf[poll_len] = 0;
	struct strip *cur = NULL;
	int section = 0;
	int old_n = n_apps;
	n_apps = 0;
	for (char *line = strtok(poll_buf, "\n"); line; line = strtok(NULL, "\n")) {
		if (!strcmp(line, "S")) { section = 1; continue; }
		if (!strcmp(line, "M")) { section = 2; continue; }
		if (!strcmp(line, "A")) { section = 3; continue; }
		if (section == 1) { parse_device(&dev[0], line); continue; }
		if (section == 2) { parse_device(&dev[1], line); continue; }
		int id;
		if (sscanf(line, "Sink Input #%d", &id) == 1) {
			cur = n_apps < MAX_APPS ? &apps[n_apps++] : NULL;
			if (cur) { memset(cur, 0, sizeof *cur); cur->target = id; snprintf(cur->name, sizeof cur->name, "Stream %d", id); }
			continue;
		}
		if (!cur) continue;
		char *t = line;
		while (*t == ' ' || *t == '\t') t++;
		if (!strncmp(t, "Mute: ", 6)) cur->mute = !strncmp(t + 6, "yes", 3);
		else if (!strncmp(t, "Volume:", 7)) { char *pc = strchr(t, '%'); if (pc) { char *q = pc; while (q > t && q[-1] >= '0' && q[-1] <= '9') q--; cur->vol = atoi(q); } }
		else if (!strncmp(t, "application.name = \"", 20)) { snprintf(cur->name, sizeof cur->name, "%s", t + 20); char *e = strrchr(cur->name, '"'); if (e) *e = 0; }
	}
	(void)old_n;
}

/* returns true when new state arrived */
static bool refresh_read(void) {
	char tmp[4096];
	ssize_t n = read(poll_fd, tmp, sizeof tmp);
	if (n > 0) { size_t room = sizeof poll_buf - 1 - poll_len; if ((size_t)n > room) n = room; memcpy(poll_buf + poll_len, tmp, n); poll_len += n; return false; }
	close(poll_fd); poll_fd = -1;
	waitpid(poll_pid, NULL, 0);
	if (!drag) parse_all();
	return !drag;
}

static void refresh(void) { refresh_start(); }

static void apply_volume(struct strip *s) {
	char cmd[200];
	if (s->target == T_SINK) snprintf(cmd, sizeof cmd, "wpctl set-volume -l 1.0 @DEFAULT_AUDIO_SINK@ %d%%", s->vol);
	else if (s->target == T_SOURCE) snprintf(cmd, sizeof cmd, "wpctl set-volume -l 1.0 @DEFAULT_AUDIO_SOURCE@ %d%%", s->vol);
	else snprintf(cmd, sizeof cmd, "pactl set-sink-input-volume %d %d%%", s->target, s->vol);
	run(cmd);
	last_apply_ms = now_ms();
}

static void toggle_mute(struct strip *s) {
	char cmd[200];
	if (s->target == T_SINK) snprintf(cmd, sizeof cmd, "wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle");
	else if (s->target == T_SOURCE) snprintf(cmd, sizeof cmd, "wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle");
	else snprintf(cmd, sizeof cmd, "pactl set-sink-input-mute %d toggle", s->target);
	run(cmd);
	s->mute = !s->mute;
}

/* ---------- drawing ---------- */

static cairo_surface_t *load_png(const char *name) {
	char p[700]; snprintf(p, sizeof p, "%s/%s", ui_assets_dir(), name);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
	return s;
}

static void blit(cairo_t *cr, cairo_surface_t *s, double cx, double y, double size, double alpha) {
	if (!s) return;
	double sc = size / cairo_image_surface_get_width(s);
	cairo_save(cr);
	cairo_translate(cr, cx - size / 2, y);
	cairo_scale(cr, sc, sc);
	cairo_set_source_surface(cr, s, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
	cairo_paint_with_alpha(cr, alpha);
	cairo_restore(cr);
}

static void group(cairo_t *cr, double x, double y, double w, double h, const char *title) {
	cairo_set_line_width(cr, 1);
	if (ui_classic()) {                                                          /* classic (the VM): etched, the title on the face */
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 1.5, y + 1.5, w - 1, h - 1); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_stroke(cr);
		int tw = ui_text_width(ui_font, title);
		ui_set_face(cr); cairo_rectangle(cr, x + 6, y - 4, tw + 6, 9); cairo_fill(cr);
		ui_text(cr, ui_font, title, x + 9, y - 9, tw + 4, 0, 0, 0, 0, 1, false);
		return;
	}
	if (!ui_vstyle_control(cr, "controls/groupbox", 0, x, y, w, h)) {
	cairo_set_source_rgb(cr, 0.84, 0.87, 0.91);
	cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1);
	cairo_stroke(cr);
	}
	int tw = ui_text_width(ui_font, title);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 6, y - 4, tw + 6, 9); cairo_fill(cr);
	ui_text(cr, ui_font, title, x + 9, y - 9, tw + 4, 0, 0, 0, 0, 1, false);
}

static void microphone(cairo_t *cr, double cx, double y, double alpha) {
	cairo_save(cr);
	cairo_push_group(cr);
	cairo_set_source_rgb(cr, 0.32, 0.34, 0.37);                                  /* base and stand */
	cairo_save(cr); cairo_translate(cr, cx - 1, y + 30); cairo_scale(cr, 1, 0.35); cairo_arc(cr, 0, 0, 12, 0, 2 * M_PI); cairo_restore(cr); cairo_fill(cr);
	cairo_set_line_width(cr, 2.4); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_move_to(cr, cx - 1, y + 30); cairo_line_to(cr, cx - 1, y + 18); cairo_line_to(cr, cx + 2, y + 11); cairo_stroke(cr);
	cairo_save(cr);                                                              /* the capsule, tilted */
	cairo_translate(cr, cx + 5, y + 6); cairo_rotate(cr, -0.55);
	cairo_pattern_t *g = cairo_pattern_create_linear(-6, 0, 6, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, 0.78, 0.80, 0.84); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.40, 0.42, 0.46); cairo_pattern_add_color_stop_rgb(g, 1, 0.20, 0.21, 0.24);
	cairo_set_source(cr, g);
	cairo_move_to(cr, -6, -6); cairo_arc(cr, 0, -6, 6, M_PI, 2 * M_PI); cairo_line_to(cr, 6, 6); cairo_arc(cr, 0, 6, 6, 0, M_PI); cairo_close_path(cr);
	cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_restore(cr);
	cairo_pop_group_to_source(cr);
	cairo_paint_with_alpha(cr, alpha);
	cairo_restore(cr);
}

static void slider(cairo_t *cr, const struct strip *s) {
	double c = s->cx, y0 = TRK_Y, y1 = TRK_Y + TRK_L;
	if (ui_classic()) {                                                          /* classic (the VM): pale wedge, sunken channel, raised thumb pointing right */
		double tx = c - 8, ty = y0 + TRK_L * (1.0 - s->vol / 100.0);
		if (s->wedge) { cairo_move_to(cr, tx + 4, y0); cairo_line_to(cr, tx + 18, y0); cairo_line_to(cr, tx + 18, y1); cairo_line_to(cr, tx + 6, y1); cairo_close_path(cr); cairo_set_source_rgb(cr, 0.93, 0.93, 0.93); cairo_fill(cr); }
		ui_classic_field(cr, tx, y0 - 4, 4, TRK_L + 8, false);
		double f[3]; ui_classic_face(f);
		cairo_move_to(cr, tx - 6, ty - 5); cairo_line_to(cr, tx + 12, ty - 5); cairo_line_to(cr, tx + 17, ty); cairo_line_to(cr, tx + 12, ty + 5); cairo_line_to(cr, tx - 6, ty + 5); cairo_close_path(cr);
		cairo_set_source_rgb(cr, f[0], f[1], f[2]); cairo_fill(cr);
		cairo_set_line_width(cr, 1);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_move_to(cr, tx - 5.5, ty + 4.5); cairo_line_to(cr, tx - 5.5, ty - 4.5); cairo_line_to(cr, tx + 11.5, ty - 4.5); cairo_line_to(cr, tx + 16, ty); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_move_to(cr, tx - 6, ty + 5.5); cairo_line_to(cr, tx + 12, ty + 5.5); cairo_line_to(cr, tx + 17.5, ty); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_move_to(cr, tx - 5, ty + 4.5); cairo_line_to(cr, tx + 11.5, ty + 4.5); cairo_line_to(cr, tx + 16, ty); cairo_stroke(cr);
		return;
	}
	cairo_new_path(cr);
	if (s->wedge) { cairo_move_to(cr, c - 9, y0); cairo_line_to(cr, c + 9, y0); cairo_line_to(cr, c + 9, y1); cairo_line_to(cr, c + 5, y1); }
	else cairo_rectangle(cr, c - 6, y0, 12, TRK_L);
	if (s->wedge) { cairo_close_path(cr); }
	cairo_pattern_t *g = cairo_pattern_create_linear(c - 9, 0, c + 9, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, 0.78, 0.82, 0.87); cairo_pattern_add_color_stop_rgb(g, 1, 0.93, 0.95, 0.97);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, 0.66, 0.70, 0.75); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.9);                                    /* the middle mark */
	cairo_rectangle(cr, c - 9, y0 + TRK_L / 2.0, 18, 1); cairo_fill(cr);
	double ty = y0 + TRK_L * (1.0 - s->vol / 100.0);
	cairo_new_path(cr);                                                         /* the tab handle, pointing left */
	cairo_move_to(cr, c - 12, ty); cairo_line_to(cr, c - 6, ty - 6.5); cairo_line_to(cr, c + 8, ty - 6.5); cairo_line_to(cr, c + 8, ty + 6.5); cairo_line_to(cr, c - 6, ty + 6.5); cairo_close_path(cr);
	cairo_pattern_t *t = cairo_pattern_create_linear(0, ty - 6, 0, ty + 7);
	cairo_pattern_add_color_stop_rgb(t, 0, 0.99, 0.99, 1); cairo_pattern_add_color_stop_rgb(t, 1, 0.80, 0.84, 0.89);
	cairo_set_source(cr, t); cairo_fill_preserve(cr); cairo_pattern_destroy(t);
	cairo_set_source_rgb(cr, 0.47, 0.52, 0.58); cairo_stroke(cr);
}

static void mute_btn_rect(const struct strip *s, double *x, double *y) { *x = s->cx - 14; *y = 272; }

static void draw_strip(cairo_t *cr, const struct strip *s, const char *label, bool arrow) {
	if (arrow) {                                                         /* a device: its name (shortened if long) and the drop-down arrow */
		double aw = ui_text_width(ui_font, " \xe2\x96\xbe"), tw = fmin(ui_text_width(ui_font, label), 88 - aw);
		double x0 = s->cx - (tw + aw) / 2;
		ui_text(cr, ui_font, label, x0, 107, tw, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, " \xe2\x96\xbe", x0 + tw, 107, aw + 2, 0, 0, 0, 0, 1, false);
	} else ui_text(cr, ui_font, label, s->cx - 44, 107, 88, 1, 0, 0, 0, 1, false);
	slider(cr, s);
	double bx, by; mute_btn_rect(s, &bx, &by);
	bool hot = in(px, py, bx, by, 28, 24);
	ui_button_frame(cr, bx, by, 28, 24, hot ? (mouse_down ? 2 : 1) : 0);
	blit(cr, s->mute ? img_off : img_on, bx + 14, by + 2, 20, 1.0);
}

static void draw(cairo_t *cr) {
	bool xc = ui_classic();
	if (xc) ui_set_face(cr); else cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_paint(cr);
	cairo_pattern_t *mg = cairo_pattern_create_linear(0, 0, 0, MENU_H);
	cairo_pattern_add_color_stop_rgb(mg, 0, 252 / 255.0, 253 / 255.0, 254 / 255.0);
	cairo_pattern_add_color_stop_rgb(mg, 0.30, 239 / 255.0, 242 / 255.0, 249 / 255.0);
	cairo_pattern_add_color_stop_rgb(mg, 0.55, 212 / 255.0, 219 / 255.0, 237 / 255.0);
	cairo_pattern_add_color_stop_rgb(mg, 1, 224 / 255.0, 229 / 255.0, 245 / 255.0);
	cairo_set_source(cr, mg); cairo_rectangle(cr, 0, 0, W, MENU_H); cairo_fill(cr); cairo_pattern_destroy(mg);
	if (xc) { ui_set_face(cr); cairo_rectangle(cr, 0, 0, W, MENU_H); cairo_fill(cr); }   /* classic: a plain face menu bar */
	ui_text(cr, ui_font, "Options", 4, 2, 60, 1, 0, 0, 0, 1, false);

	group(cr, 25, 50, 214, 268, "Device");
	group(cr, 242, 50, 222, 268, "Applications");
	if (xc) { cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, 127, 62, 1, 236); cairo_fill(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 128, 62, 1, 236); cairo_fill(cr); }
	else {
	cairo_set_source_rgb(cr, 0.84, 0.87, 0.91);                                  /* the divider between the two devices */
	cairo_rectangle(cr, 127, 62, 1, 236); cairo_fill(cr);
	}

	blit(cr, img_spk, dev[0].cx, 62, 40, dev[0].mute ? 0.55 : 1.0);
	microphone(cr, dev[1].cx, 62, dev[1].mute ? 0.55 : 1.0);
	draw_strip(cr, &dev[0], dev_label(0), true);
	draw_strip(cr, &dev[1], dev_label(1), true);
	for (int i = 0; i < n_apps; i++) {
		blit(cr, img_app, apps[i].cx, 64, 32, apps[i].mute ? 0.5 : 1.0);
		draw_strip(cr, &apps[i], apps[i].name, false);
	}
	if (dd_kind >= 0) {                                                  /* the device list, drawn as a Vista menu */
		double x, y, w, h; dd_rect(dd_kind, &x, &y, &w, &h);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.18); cairo_rectangle(cr, x + 3, y + 3, w, h); cairo_fill(cr);
		ui_set_face(cr); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
		cairo_set_source_rgb(cr, 151 / 255.0, 151 / 255.0, 151 / 255.0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 226 / 255.0, 227 / 255.0, 227 / 255.0); cairo_rectangle(cr, x + 27, y + 2, 1, h - 4); cairo_fill(cr);   /* the gutter line */
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 28, y + 2, 1, h - 4); cairo_fill(cr);
		for (int i = 0; i < n_devs[dd_kind]; i++) {
			double ry = y + 3 + i * DD_ROW;
			if (i == dd_hot) ui_glass_hover(cr, x + 3, ry, w - 6, DD_ROW, 3, 0);
			if (!strcmp(devs[dd_kind][i].name, def_dev[dd_kind])) { cairo_set_source_rgb(cr, 0.1, 0.1, 0.1); cairo_new_path(cr); cairo_arc(cr, x + 14, ry + 11, 3.2, 0, 2 * M_PI); cairo_fill(cr); }
			ui_text(cr, ui_font, devs[dd_kind][i].desc, x + 35, ry + 3, w - 42, 0, 0, 0, 0, 1, false);
		}
	}
}

/* ---------- buffer ---------- */

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) {
	struct buf *buf = data;
	wl_buffer_destroy(b); munmap(buf->data, buf->size); free(buf);
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void redraw(void) {
	if (!G.configured) return;
	int stride = W * 4;
	size_t size = (size_t)stride * H;
	int fd = memfd_create("wayhorn-mixer", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, W, H, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	struct buf *buf = calloc(1, sizeof *buf);
	buf->data = data; buf->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, buf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, W, H, stride);
	cairo_t *cr = cairo_create(cs);
	draw(cr);
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(G.surface, wb, 0, 0);
	wl_surface_damage_buffer(G.surface, 0, 0, W, H);
	wl_surface_commit(G.surface);
}

/* ---------- input ---------- */

static void layout(void) {
	dev[0].cx = 77;  dev[0].target = T_SINK;   dev[0].wedge = true;
	dev[1].cx = 177; dev[1].target = T_SOURCE; dev[1].wedge = false;
	for (int i = 0; i < n_apps; i++) apps[i].cx = 242 + 38 + i * 70;
}

static struct strip *strip_at(double x, double y, bool *on_slider, bool *on_mute) {
	struct strip *all[2 + MAX_APPS]; int n = 0;
	all[n++] = &dev[0]; all[n++] = &dev[1];
	for (int i = 0; i < n_apps; i++) all[n++] = &apps[i];
	*on_slider = *on_mute = false;
	for (int i = 0; i < n; i++) {
		struct strip *s = all[i];
		double bx, by; mute_btn_rect(s, &bx, &by);
		if (in(x, y, bx, by, 28, 24)) { *on_mute = true; return s; }
		if (in(x, y, s->cx - 16, TRK_Y - 10, 32, TRK_L + 20)) { *on_slider = true; return s; }
	}
	return NULL;
}

static void drag_to(double y) {
	if (!drag) return;
	int v = (int)lround((1.0 - (y - TRK_Y) / TRK_L) * 100.0);
	drag->vol = v < 0 ? 0 : v > 100 ? 100 : v;
	if (now_ms() - last_apply_ms > 60) apply_volume(drag);
}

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
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)sf; (void)keys; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
	(void)d; (void)k; (void)s;
	if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp);
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; (void)r; (void)del; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	if (xkb_state_key_get_one_sym(xkb_st, key + 8) == XKB_KEY_Escape) { if (dd_kind >= 0) { dd_kind = -1; redraw(); } else G.running = false; }
}
static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat,
};

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); redraw();
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; px = py = -1; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (drag) drag_to(py);
	if (dd_kind >= 0) { double dx, dy, dw, dh; dd_rect(dd_kind, &dx, &dy, &dw, &dh); dd_hot = in(px, py, dx, dy + 3, dw, dh - 6) ? (int)((py - dy - 3) / DD_ROW) : -1; }
	redraw();
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button != BTN_LEFT) return;
	bool down = state == WL_POINTER_BUTTON_STATE_PRESSED, sl, mu;
	mouse_down = down;
	if (dd_kind >= 0) {                                                  /* the list takes the click; a press outside it closes it */
		double dx, dy, dw, dh; dd_rect(dd_kind, &dx, &dy, &dw, &dh);
		bool inside = in(px, py, dx, dy, dw, dh);
		if (!down && inside && dd_hot >= 0 && dd_hot < n_devs[dd_kind]) { set_default(dd_kind, dd_hot); dd_kind = -1; refresh_start(); }
		else if (down && !inside) dd_kind = -1;
		redraw(); return;
	}
	for (int k = 0; k < 2; k++)                                          /* the device's name under its icon opens the list */
		if (!down && in(px, py, dev[k].cx - 46, 104, 92, 20)) { load_devices(k); if (n_devs[k] > 0) { dd_kind = k; dd_hot = -1; } redraw(); return; }
	struct strip *s = strip_at(px, py, &sl, &mu);
	if (down) {
		if (s && sl) { drag = s; drag_to(py); ui_play_sound("Ding"); }
	} else {
		if (drag) { apply_volume(drag); drag = NULL; }
		else if (s && mu) toggle_mute(s);
	}
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (a != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
	bool sl, mu;
	struct strip *s = strip_at(px, py, &sl, &mu);
	if (!s) return;
	int nv = s->vol + (wl_fixed_to_double(v) > 0 ? -5 : 5);
	s->vol = nv < 0 ? 0 : nv > 100 ? 100 : nv;
	apply_volume(s);
	redraw();
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
	.axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete,
};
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

int main(void) {
	ui_init();
	ui_dark_text(true);
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	img_spk = load_png("mixer/speaker.png");
	img_on = load_png("mixer/vol_on.png");
	img_off = load_png("mixer/vol_off.png");
	img_app = load_png("icons/app.png");
	layout();
	load_devices(0); load_devices(1);
	refresh();
	layout();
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
	xdg_toplevel_set_title(G.top, "Volume Mixer");
	xdg_toplevel_set_app_id(G.top, "wayhorn-mixer");
	xdg_toplevel_set_min_size(G.top, W, H);
	xdg_toplevel_set_max_size(G.top, W, H);
	wl_surface_commit(G.surface);
	G.running = true;
	signal(SIGCHLD, SIG_DFL);
	/* dispatch Wayland events, read the audio poll as it arrives, and start a new poll every second */
	long next_poll = now_ms() + 1000;
	while (G.running) {
		while (wl_display_prepare_read(G.display) != 0) wl_display_dispatch_pending(G.display);
		wl_display_flush(G.display);
		struct pollfd pf[2] = { { wl_display_get_fd(G.display), POLLIN, 0 }, { poll_fd, POLLIN, 0 } };
		long wait = next_poll - now_ms(); if (wait < 0) wait = 0;
		int r = poll(pf, poll_fd >= 0 ? 2 : 1, (int)wait);
		if (r > 0 && (pf[0].revents & POLLIN)) { if (wl_display_read_events(G.display) < 0) break; }
		else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		if (poll_fd >= 0 && r > 0 && (pf[1].revents & (POLLIN | POLLHUP)) && refresh_read()) { layout(); redraw(); }
		if (now_ms() >= next_poll) { next_poll = now_ms() + 1000; refresh_start(); }
	}
	return 0;
}
