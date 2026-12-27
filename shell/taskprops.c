/* wayhorn-taskprops: "Taskbar and Start Menu Properties", as an ordinary window (xdg-toplevel).
 *
 * Only the Taskbar tab does anything. Its checkboxes edit ~/.config/wayhorn/taskbar (see tbconf.h) and the running
 * taskbar picks the change up at once: Lock the taskbar, Show Quick Launch, Show window previews. Auto-hide, Keep on
 * top and Group similar buttons are drawn greyed out because the taskbar does not implement them. The other tabs say
 * so too. OK applies and closes, Apply applies, Cancel / Esc closes.
 *
 * wayhorn-taskprops --customize-classic is "Customize Classic Start Menu" (the Start Menu tab's second Customize... button),
 * measured in the VM: 348 x 390, the Start menu group (Add..., Remove..., Advanced, Sort, Clear) and the 13 Advanced Start menu
 * options, kept in ~/.config/wayhorn/startmenu (c_* keys) for shell/smclassic.c. Add..., Remove... and Advanced open the
 * folder of your own launchers (~/.local/share/applications) in Explorer, Sort has nothing to do (the menu is always in
 * order of name), Clear empties the recent programs and recent files. */
#define _GNU_SOURCE
#include <cairo.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include <glib.h>

#include "tbconf.h"
#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

static int W = 394, H = 452;
static bool cust;                                  /* --customize-classic: the Customize Classic Start Menu dialog */
static bool ctray;                                 /* --customize-tray: Customize Notification Icons */
static bool cstart;                                /* --customize-start: Customize Start Menu (the Vista-style menu) */

static const char *tab_names[] = { "Taskbar", "Start Menu", "Notification Area", "Toolbars" };
static int tab_w[4];

/* this dialog is Segoe UI 8 pt on a real Vista (label widths measured), not the 9 pt of the other windows */
#define tp_font (strstr(ui_font, "Segoe") ? "Segoe UI 8" : "Sans 8")
struct opt { const char *label; bool *val; bool enabled; };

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

static struct tbconf cur, saved;
static int tab;
static double px = -1, py = -1;
static bool btn_down;
static cairo_surface_t *orb;

static struct opt opts[] = {
	{ "Lock the taskbar", &cur.lock, true },
	{ "Auto-hide the taskbar", &cur.autohide, true },
	{ "Keep the taskbar on top of other windows", &cur.ontop, true },
	{ "Group similar taskbar buttons", &cur.group, true },
	{ "Show Quick Launch", &cur.ql, true },
	{ "Show window previews (thumbnails)", &cur.thumbs, true },
};
#define N_OPTS ((int)(sizeof opts / sizeof *opts))

static bool sm_classic, sm_classic_saved;           /* Start Menu tab: ~/.config/wayhorn/startmenu "classic=" (the Start menu reads it when it opens) */
static bool sm_recent_files = true, sm_recent_progs = true, sm_rf_saved = true, sm_rp_saved = true;   /* store_files=, store_progs= in the same file */
static bool changed(void) { return sm_recent_files != sm_rf_saved || sm_recent_progs != sm_rp_saved || memcmp(&cur, &saved, sizeof cur) != 0 || sm_classic != sm_classic_saved; }
static void sm_path(char *o, size_t n) { const char *home = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/startmenu", home ? home : "."); }
/* Customize Classic Start Menu's options, as Vista lists them (and its defaults) */
static struct copt { const char *key, *label; bool def, on; } copts[] = {
	{ "c_admin", "Display administrative tools", false, false }, { "c_favorites", "Display favorites", false, false },
	{ "c_logoff", "Display log off", false, false }, { "c_run", "Display Run", true, false },
	{ "c_dragdrop", "Enable context menus and dragging and dropping", true, false }, { "c_expand_cpl", "Expand control panel", false, false },
	{ "c_expand_docs", "Expand documents", false, false }, { "c_expand_net", "Expand network connections", false, false },
	{ "c_expand_pics", "Expand pictures", false, false }, { "c_expand_printers", "Expand printers", false, false },
	{ "c_scroll", "Scroll programs", false, false }, { "c_small", "Show small icons in Start menu", false, false },
	{ "c_personalized", "Use personalized menus", true, false },
};
#define N_COPTS ((int)(sizeof copts / sizeof *copts))
static void sm_load(void) {
	for (int i = 0; i < N_COPTS; i++) copts[i].on = copts[i].def;
	char p[600], line[96], k[64]; int v; sm_path(p, sizeof p);
	FILE *f = fopen(p, "r"); if (!f) return;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, "classic=%d", &v) == 1) sm_classic = v != 0;
		else if (sscanf(line, "store_files=%d", &v) == 1) sm_recent_files = sm_rf_saved = v != 0;
		else if (sscanf(line, "store_progs=%d", &v) == 1) sm_recent_progs = sm_rp_saved = v != 0;
		else if (sscanf(line, "%63[^=]=%d", k, &v) == 2) for (int i = 0; i < N_COPTS; i++) if (!strcmp(k, copts[i].key)) copts[i].on = v != 0;
	}
	fclose(f); sm_classic_saved = sm_classic;
}
static void csm_write(FILE *f);
static void sm_save(void) {                         /* the style and every option; lines of other keys (power=...) are kept */
	char p[600], line[600], keep[8192] = ""; sm_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	while (f && fgets(line, sizeof line, f)) if (strncmp(line, "classic=", 8) && strncmp(line, "store_", 6) && strncmp(line, "c_", 2) && (!cstart || strncmp(line, "sm_", 3)) && strlen(keep) + strlen(line) < sizeof keep - 1) strcat(keep, line);
	if (f) fclose(f);
	f = fopen(p, "w"); if (!f) return;
	fputs(keep, f);
	fprintf(f, "classic=%d\nstore_files=%d\nstore_progs=%d\n", sm_classic, sm_recent_files, sm_recent_progs); sm_rf_saved = sm_recent_files; sm_rp_saved = sm_recent_progs;
	for (int i = 0; i < N_COPTS; i++) fprintf(f, "%s=%d\n", copts[i].key, copts[i].on);
	csm_write(f);
	fclose(f); sm_classic_saved = sm_classic;
}

/* ---------- Start Menu tab: the orb texture ---------- */

static char orb_choice[700];                   /* a texture picked with Choose... and not applied yet */
static bool orb_reset_req;                     /* Reset: go back to the Vista orb on Apply */
static int orb_size, orb_size_saved;           /* pixels across, 0 = the picture's own size */
static cairo_surface_t *orb_prev;              /* what the preview shows: the chosen or the current texture */
static bool orb_prev_default = true;

static void orb_cfg_path(char *out, size_t n, const char *name) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/%s", home ? home : ".", name);
}
static bool orb_dirty(void) { return orb_choice[0] || orb_reset_req || orb_size != orb_size_saved; }

static void orb_preview_load(const char *path) {
	if (orb_prev) { cairo_surface_destroy(orb_prev); orb_prev = NULL; }
	orb_prev_default = true;
	if (!path) return;
	cairo_surface_t *img = cairo_image_surface_create_from_png(path);
	if (cairo_surface_status(img) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(img); return; }
	orb_prev = img;
	orb_prev_default = false;
}

static void orb_init(void) {
	char p[700], line[128];
	orb_cfg_path(p, sizeof p, "orb.png");
	if (access(p, R_OK) == 0) orb_preview_load(p);
	orb_cfg_path(p, sizeof p, "orb-settings");
	FILE *f = fopen(p, "r");
	if (f) { while (fgets(line, sizeof line, f)) { int v; if (sscanf(line, "size=%d", &v) == 1) orb_size = v < 0 ? 0 : v > 64 ? 64 : v; } fclose(f); }
	orb_size_saved = orb_size;
}

static void orb_apply(void) {
	char dst[700], set[700];
	orb_cfg_path(dst, sizeof dst, "orb.png");
	orb_cfg_path(set, sizeof set, "orb-settings");
	char dir[700];
	snprintf(dir, sizeof dir, "%s", dst);
	*strrchr(dir, '/') = 0;
	mkdir(dir, 0755);
	if (orb_reset_req) unlink(dst);
	else if (orb_choice[0]) {                         /* keep our own copy: the original may move or go away */
		FILE *in = fopen(orb_choice, "rb"), *out = in ? fopen(dst, "wb") : NULL;
		if (in && out) { char buf[8192]; size_t n; while ((n = fread(buf, 1, sizeof buf, in)) > 0) fwrite(buf, 1, n, out); }
		if (in) fclose(in);
		if (out) fclose(out);
	}
	FILE *f = fopen(set, "w");
	if (f) { fprintf(f, "size=%d\n", orb_size); fclose(f); }
	orb_choice[0] = 0; orb_reset_req = false; orb_size_saved = orb_size;
}

/* Choose...: a file dialog (wayhorn-dialog); only PNGs with a usable shape are taken */
static void orb_choose(void) {
	FILE *p = popen("wayhorn-dialog --file-selection --title='Choose orb texture' --file-filter='PNG images | *.png' 2>/dev/null", "r");
	if (!p) return;
	char path[700] = "";
	if (fgets(path, sizeof path, p)) path[strcspn(path, "\r\n")] = 0;
	pclose(p);
	if (!path[0]) return;
	cairo_surface_t *img = cairo_image_surface_create_from_png(path);
	bool ok = cairo_surface_status(img) == CAIRO_STATUS_SUCCESS;
	cairo_surface_destroy(img);
	if (!ok) return;
	snprintf(orb_choice, sizeof orb_choice, "%s", path);
	orb_reset_req = false;
	orb_preview_load(path);
}

/* ---------- drawing ---------- */

static void col(cairo_t *cr, uint32_t rgb, double a) {
	cairo_set_source_rgba(cr, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, a);
}
/* the page colour, group-box lines and titles: Vista's, or the classic schemes' (face, etched grey and white, black) */
static void tp_panel(cairo_t *cr) { if (ui_classic()) ui_set_face(cr); else col(cr, 0xfcfcfc, 1); }
static int tp_title(void) { return ui_classic() ? 0x000000 : 0x0a2a6a; }
static void tp_groupline(cairo_t *cr) {
	cairo_set_line_width(cr, 1);
	if (!ui_classic()) { col(cr, 0xd5dfe5, 1); cairo_stroke(cr); return; }
	cairo_path_t *p = cairo_copy_path(cr); cairo_new_path(cr);
	cairo_save(cr); cairo_translate(cr, 1, 1); cairo_append_path(cr, p); cairo_set_source_rgb(cr, 1, 1, 1); cairo_stroke(cr); cairo_restore(cr);
	cairo_append_path(cr, p); cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_stroke(cr);
	cairo_path_destroy(p);
}
static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}
static void text(cairo_t *cr, const char *s, double x, double y, double w, int align, uint32_t rgb) {
	ui_text(cr, tp_font, s, x, y, w, align, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, 1, false);
}
static bool inr(double x, double y, double rx, double ry, double rw, double rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }

static void tab_geometry(void) {
	if (tab_w[0]) return;
	for (int i = 0; i < 4; i++) tab_w[i] = ui_text_width(tp_font, tab_names[i]) + 17;   /* Vista pads a tab by about 8 px a side */
}
static double tab_x(int i) { double x = 8; for (int k = 0; k < i; k++) x += tab_w[k]; return x; }

#define PANEL_Y 30
#define PANEL_H (H - 30 - 58)
#define OPT_Y0 (PANEL_Y + 82)
static double opt_y(int i) { return OPT_Y0 + i * 21; }

static void btn_rect(int i, double *x, double *y, double *w, double *h) { /* OK, Cancel, Apply */
	*w = 75; *h = 23; *y = H - 34;
	*x = W - 8 - (3 - i) * 81 + 6;
}

static void draw_checkbox(cairo_t *cr, double x, double y, bool on, bool enabled) { ui_checkbox(cr, x, y, on, enabled, enabled && inr(px, py, x, y, 150, 13), false); }

static void draw_button(cairo_t *cr, int i, const char *label, bool enabled, bool def) {
	double x, y, w, h;
	btn_rect(i, &x, &y, &w, &h);
	bool hot = enabled && inr(px, py, x, y, w, h);
	ui_button_frame(cr, x, y, w, h, ui_button_state(enabled, hot, hot && btn_down, def));
	text(cr, label, x, y + 4, w, 1, enabled ? 0x000000 : 0x8c8c8c);
}

static struct svgfile tp_svg; static int tp_svg_ok = -1;
/* the preview in the classic schemes: the classic bar, its Start button with the flag, a pressed task button */
static void draw_preview_classic(cairo_t *cr, double x, double y, double w, double h) {
	cairo_save(cr); cairo_rectangle(cr, x, y, w, h); cairo_clip(cr);
	ui_set_face(cr); cairo_paint(cr);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x, y + 1, w, 1); cairo_fill(cr);
	double by = y + (h - 22) / 2;
	ui_classic_edge(cr, x + 2, by, 54, 22, 0, true);
	static cairo_surface_t *flag; static bool tried;
	if (!tried) { tried = true; char p[700]; snprintf(p, sizeof p, "%s/classic/start_flag.png", ui_assets_dir()); flag = cairo_image_surface_create_from_png(p); if (cairo_surface_status(flag) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(flag); flag = NULL; } }
	if (flag) { cairo_set_source_surface(cr, flag, x + 4, by + 3); cairo_paint(cr); }
	ui_text(cr, ui_font_bold, "Start", x + 22, by + 3, 34, 0, 0, 0, 0, 1, false);
	double bx = x + 62 + (cur.ql ? 54 : 0);
	for (int i = 0; cur.ql && i < 2; i++) {
		char ip[700]; snprintf(ip, sizeof ip, "%s/icons/ql_%d.png", ui_assets_dir(), i ? 258 : 100);
		cairo_surface_t *im = cairo_image_surface_create_from_png(ip);
		if (cairo_surface_status(im) == CAIRO_STATUS_SUCCESS) { cairo_set_source_surface(cr, im, x + 66 + i * 24, y + h / 2 - 8); cairo_paint(cr); }
		cairo_surface_destroy(im);
	}
	double bw = w - (bx - x) - 6;
	ui_classic_edge(cr, bx, by, bw, 22, 1, true);
	cairo_surface_t *ic = ui_icon_or_app("folder", 16);
	if (ic) { cairo_set_source_surface(cr, ic, bx + 6, by + 4); cairo_paint(cr); }
	ui_text(cr, ui_font_bold, "7 Wayhorn Explorer", bx + 26, by + 3, bw - 46, 0, 0, 0, 0, 1, false);
	cairo_move_to(cr, bx + bw - 14, by + 9); cairo_rel_line_to(cr, 7, 0); cairo_rel_line_to(cr, -3.5, 4); cairo_close_path(cr);
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_fill(cr);
	cairo_restore(cr);
}
static void draw_preview(cairo_t *cr, double x, double y, double w, double h) {
	if (ui_classic()) { draw_preview_classic(cr, x, y, w, h); return; }
	cairo_save(cr);
	cairo_rectangle(cr, x, y, w, h); cairo_clip(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);   /* the taskbar's own glass: dark tint with the glossy sheen */
	cairo_pattern_add_color_stop_rgb(g, 0, 0.17, 0.18, 0.17);
	cairo_pattern_add_color_stop_rgb(g, 0.48, 0.07, 0.08, 0.07);
	cairo_pattern_add_color_stop_rgb(g, 0.5, 0.02, 0.03, 0.02);
	cairo_pattern_add_color_stop_rgb(g, 1, 0.07, 0.08, 0.07);
	cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g);
	g = cairo_pattern_create_linear(0, y, 0, y + h / 2);
	cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.30); cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0.05);
	cairo_set_source(cr, g); cairo_rectangle(cr, x, y, w, h / 2); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_restore(cr);
	if (tp_svg_ok < 0) tp_svg_ok = svg_open(&tp_svg, "tasks.svg") ? 1 : 0;
	double bx = x + 62 + (cur.ql ? 54 : 0);
	for (int i = 0; cur.ql && i < 2; i++) {
		char ip[700]; snprintf(ip, sizeof ip, "%s/icons/ql_%d.png", ui_assets_dir(), i ? 258 : 100);
		cairo_surface_t *im = cairo_image_surface_create_from_png(ip);
		if (cairo_surface_status(im) == CAIRO_STATUS_SUCCESS) { cairo_set_source_surface(cr, im, x + 66 + i * 24, y + h / 2 - 8); cairo_paint(cr); }
		cairo_surface_destroy(im);
	}
	int bw = (int)(w - (bx - x) - 6), bh = (int)h - 8;
	cairo_surface_t *fr = tp_svg_ok == 1 ? svg_frame(&tp_svg, "active", bw, bh) : NULL;
	if (fr) { cairo_set_source_surface(cr, fr, bx, y + 4); cairo_paint(cr); }
	cairo_surface_t *ic = ui_icon_or_app("folder", 16);
	if (ic) { cairo_set_source_surface(cr, ic, bx + 8, y + h / 2 - 8); cairo_paint(cr); }
	ui_text(cr, tp_font, "7 Wayhorn Explorer", bx + 30, y + h / 2 - 8, bw - 52, 0, 1, 1, 1, 1, false);
	cairo_move_to(cr, bx + bw - 14, y + h / 2 - 2); cairo_rel_line_to(cr, 8, 0); cairo_rel_line_to(cr, -4, 4); cairo_close_path(cr);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	if (orb) { /* the orb overhangs the bar's left end, drawn last as in the real bar */
		cairo_save(cr);
		double fh = cairo_image_surface_get_height(orb) / 3.0;
		double sc = (h + 6) / fh;
		cairo_translate(cr, x + 2, y - 3); cairo_scale(cr, sc, sc);
		cairo_rectangle(cr, 0, 0, cairo_image_surface_get_width(orb), fh); cairo_clip(cr);
		cairo_set_source_surface(cr, orb, 0, 0); cairo_paint(cr);
		cairo_restore(cr);
	}
}

static void plain_button(cairo_t *cr, double x, double y, double w, double h, const char *label) {
	bool hot = inr(px, py, x, y, w, h);
	ui_button_frame(cr, x, y, w, h, ui_button_state(true, hot, hot && btn_down, false));
	text(cr, label, x, y + 4, w, 1, 0x000000);
}

/* where the Start Menu tab's controls are (shared by drawing and clicking) */
#define OT_Y (PANEL_Y + 218)
static const double ot_choose[4] = { 28, OT_Y + 66, 80, 23 }, ot_reset[4] = { 114, OT_Y + 66, 72, 23 };
static const double ot_size_box[4] = { 262, OT_Y + 96, 38, 21 }, ot_up[4] = { 300, OT_Y + 96, 15, 10 }, ot_down[4] = { 300, OT_Y + 107, 15, 10 };

static void draw_orb_tab(cairo_t *cr) {
	double gw = W - 33, gh = 124;
	rounded(cr, 16.5, OT_Y + 0.5, gw, gh, 3);
	tp_groupline(cr);
	cairo_rectangle(cr, 24, OT_Y - 7, ui_text_width(tp_font, "Orb texture") + 8, 14);
	tp_panel(cr); cairo_fill(cr);
	text(cr, "Orb texture", 28, OT_Y - 8, 200, 0, tp_title());
	text(cr, "Use a Classic Shell / Open-Shell PNG as the Start orb", 28, OT_Y + 12, 270, 0, 0x000000);
	text(cr, "(three frames: normal, hover, pressed).", 28, OT_Y + 28, 270, 0, 0x000000);
	plain_button(cr, ot_choose[0], ot_choose[1], ot_choose[2], ot_choose[3], "Choose...");
	plain_button(cr, ot_reset[0], ot_reset[1], ot_reset[2], ot_reset[3], "Reset");
	/* the preview: the three states stacked in a dark frame, as the texture is laid out */
	double bx = W - 33 - 54, by = OT_Y + 8, bw = 56, bh = 100;
	rounded(cr, bx + 0.5, by + 0.5, bw, bh, 4);
	col(cr, 0x4a4a4a, 1); cairo_fill_preserve(cr); col(cr, 0x909090, 1); cairo_stroke(cr);
	cairo_surface_t *sheet = orb_prev ? orb_prev : orb;
	if (sheet && !orb_reset_req) {
		double sw = cairo_image_surface_get_width(sheet), sh = cairo_image_surface_get_height(sheet);
		bool horiz = sw >= 3 * sh - 3, vert = !horiz && sh > sw;       
		int n = vert || horiz ? 3 : 1;
		double fw = horiz ? sw / 3 : sw, fh = vert ? sh / 3 : sh;
		double sc = fmin(28.0 / fw, 28.0 / fh);
		for (int i = 0; i < n; i++) {
			cairo_save(cr);
			cairo_translate(cr, bx + (bw - fw * sc) / 2, by + 6 + i * 31 + (28 - fh * sc) / 2);
			cairo_scale(cr, sc, sc);
			cairo_rectangle(cr, 0, 0, fw, fh); cairo_clip(cr);
			cairo_set_source_surface(cr, sheet, horiz ? -i * fw : 0, vert ? -i * fh : 0);
			cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
			cairo_paint(cr);
			cairo_restore(cr);
		}
	} else if (!orb_reset_req || !orb) {
		text(cr, "default", bx, by + 40, bw, 1, 0xffffff);
	}
	text(cr, "Orb size (0 for default/no scaling):", 28, OT_Y + 98, 232, 0, 0x000000);
	rounded(cr, ot_size_box[0] + 0.5, ot_size_box[1] + 0.5, ot_size_box[2] - 1, ot_size_box[3] - 1, 2);
	col(cr, 0xffffff, 1); cairo_fill_preserve(cr); col(cr, 0x8e8f8f, 1); cairo_stroke(cr);
	char nb[8]; snprintf(nb, sizeof nb, "%d", orb_size);
	text(cr, nb, ot_size_box[0], ot_size_box[1] + 3, ot_size_box[2] - 6, 2, 0x000000);
	for (int k = 0; k < 2; k++) {                        /* the up / down arrows */
		const double *r2 = k ? ot_down : ot_up;
		rounded(cr, r2[0] + 0.5, r2[1] + 0.5, r2[2] - 1, r2[3] - 1, 2);
		col(cr, inr(px, py, r2[0], r2[1], r2[2], r2[3]) ? 0xdbe9f8 : 0xeeeeee, 1); cairo_fill_preserve(cr); col(cr, 0x8e8f8f, 1); cairo_stroke(cr);
		col(cr, 0x303030, 1);
		double cx2 = r2[0] + r2[2] / 2, cy2 = r2[1] + r2[3] / 2;
		if (k == 0) { cairo_move_to(cr, cx2 - 3, cy2 + 1.5); cairo_line_to(cr, cx2 + 3, cy2 + 1.5); cairo_line_to(cr, cx2, cy2 - 2); }
		else { cairo_move_to(cr, cx2 - 3, cy2 - 1.5); cairo_line_to(cr, cx2 + 3, cy2 - 1.5); cairo_line_to(cr, cx2, cy2 + 2); }
		cairo_fill(cr);
	}
}


/* ---------- the other tabs, laid out from the real dialog ---------- */
static bool na_sys[4] = { true, true, true, false };     /* clock, volume, network, power */
static bool tb_on[6] = { false, false, false, false, false, true };       /* Address ... Quick Launch (mirrors cur.ql) */
static const char *tb_names[6] = { "Address", "Wayhorn Media Player", "Links", "Tablet PC Input Panel", "Desktop", "Quick Launch" };

static void radio_dot(cairo_t *cr, double x, double y, bool on) { ui_radio(cr, x, y, on, true, inr(px, py, x, y, 160, 13), false); }
static void group_box(cairo_t *cr, double x, double y, double w, double h, const char *title) {
	if (!ui_vstyle_control(cr, "controls/groupbox", 0, x, y + 8, w, h - 8)) { rounded(cr, x + 0.5, y + 8.5, w - 1, h - 9, 3); tp_groupline(cr); }
	if (title) { cairo_rectangle(cr, x + 8, y + 1, ui_text_width(tp_font, title) + 8, 16); tp_panel(cr); cairo_fill(cr); text(cr, title, x + 12, y, 200, 0, tp_title()); }
}
static void small_btn(cairo_t *cr, double x, double y, double w, const char *lab, bool enabled) {
	bool hot = enabled && inr(px, py, x, y, w, 23);
	ui_button_frame(cr, x, y, w, 23, ui_button_state(enabled, hot, hot && btn_down, false));
	text(cr, lab, x, y + 4, w, 1, enabled ? 0x000000 : 0x8c8c8c);
}
static void draw_start_tab(cairo_t *cr) {
	radio_dot(cr, 28, PANEL_Y + 25, !sm_classic);
	text(cr, "Start menu", 48, PANEL_Y + 22, 200, 0, 0x000000);
	text(cr, "This menu style gives you easy access to your", 48, PANEL_Y + 40, 260, 0, 0x000000);
	text(cr, "folders, favorite programs, and search.", 48, PANEL_Y + 56, 260, 0, 0x000000);
	small_btn(cr, W - 100, PANEL_Y + 20, 77, "Customize...", !sm_classic);   /* Customize Start Menu: Vista enables it with that style */
	radio_dot(cr, 28, PANEL_Y + 90, sm_classic);
	text(cr, "Classic Start menu", 48, PANEL_Y + 87, 200, 0, 0x000000);
	text(cr, "This menu style gives you the look and", 48, PANEL_Y + 105, 260, 0, 0x000000);
	text(cr, "functionality of previous versions of Windows.", 48, PANEL_Y + 121, 260, 0, 0x000000);
	small_btn(cr, W - 100, PANEL_Y + 85, 77, "Customize...", sm_classic);   /* Customize Classic Start Menu, with that style chosen */
	group_box(cr, 16, PANEL_Y + 146, W - 33, 56, "Privacy");
	draw_checkbox(cr, 28, PANEL_Y + 164, sm_recent_files, true);
	text(cr, "Store and display a list of recently opened files", 48, PANEL_Y + 162, W - 80, 0, 0x000000);
	draw_checkbox(cr, 28, PANEL_Y + 182, sm_recent_progs, true);
	text(cr, "Store and display a list of recently opened programs", 48, PANEL_Y + 180, W - 80, 0, 0x000000);
}
static void draw_notif_tab(cairo_t *cr) {
	/* the tray strip preview with the real icons */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, PANEL_Y + 12, 0, PANEL_Y + 44);
	cairo_pattern_add_color_stop_rgb(g, 0, 0.30, 0.31, 0.30); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.12, 0.13, 0.12); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.06, 0.07, 0.06); cairo_pattern_add_color_stop_rgb(g, 1, 0.10, 0.11, 0.10);
	cairo_set_source(cr, g); cairo_rectangle(cr, 18, PANEL_Y + 12, W - 36, 32); cairo_fill(cr); cairo_pattern_destroy(g);
	static const char *ic[3] = { "tray/net_online.png", "tray/vol_2.png", "tray/net_online.png" };
	for (int i = 1; i < 3; i++) {
		char ip[700]; snprintf(ip, sizeof ip, "%s/%s", ui_assets_dir(), ic[i]);
		cairo_surface_t *im = cairo_image_surface_create_from_png(ip);
		if (cairo_surface_status(im) == CAIRO_STATUS_SUCCESS) { cairo_set_source_surface(cr, im, W - 150 + i * 22, PANEL_Y + 21); cairo_paint(cr); }
		cairo_surface_destroy(im);
	}
	ui_text(cr, tp_font, "12:55 AM", W - 90, PANEL_Y + 21, 70, 0, 1, 1, 1, 1, false);
	group_box(cr, 16, PANEL_Y + 56, W - 33, 80, "Icons");
	text(cr, "You can keep the notification area uncluttered by hiding icons", 28, PANEL_Y + 76, W - 50, 0, 0x000000);
	text(cr, "that you have not clicked recently.", 28, PANEL_Y + 92, W - 50, 0, 0x000000);
	draw_checkbox(cr, 28, PANEL_Y + 112, cur.hideinactive, true);
	text(cr, "Hide inactive icons", 48, PANEL_Y + 110, 180, 0, 0x000000);
	small_btn(cr, W - 107, PANEL_Y + 106, 77, "Customize...", cur.hideinactive);
	group_box(cr, 16, PANEL_Y + 144, W - 33, 124, "System icons");
	text(cr, "Select which system icons to always show.", 28, PANEL_Y + 164, W - 50, 0, 0x000000);
	static const char *nm[4] = { "Clock", "Volume", "Network", "Power" };
	for (int i = 0; i < 4; i++) {
		draw_checkbox(cr, 28, PANEL_Y + 188 + i * 21, na_sys[i], i < 3);
		text(cr, nm[i], 48, PANEL_Y + 186 + i * 21, 150, 0, i < 3 ? 0x000000 : 0x838383);
	}
}
static void draw_tools_tab(cairo_t *cr) {
	text(cr, "Select which toolbars to add to the taskbar.", 22, PANEL_Y + 14, W - 40, 0, 0x000000);
	cairo_rectangle(cr, 20.5, PANEL_Y + 36.5, W - 41, 137); col(cr, 0xffffff, 1); cairo_fill_preserve(cr); col(cr, 0x828790, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	for (int i = 0; i < 6; i++) {
		draw_checkbox(cr, 26, PANEL_Y + 44 + i * 16, i == 5 ? cur.ql : i == 1 ? cur.wmp : tb_on[i], true);
		text(cr, tb_names[i], 46, PANEL_Y + 41 + i * 16, 250, 0, 0x000000);
	}
}

static void draw_cust(cairo_t *cr);
static void press_cust(void);
static void cust_scroll(int d);
static void draw_ctray(cairo_t *cr);
static void draw_cstart(cairo_t *cr);
static void draw(cairo_t *cr, int w, int h, void *user) {
	(void)user; (void)w; (void)h;
	if (cstart) { draw_cstart(cr); return; }
	if (ctray) { draw_ctray(cr); return; }
	if (cust) { draw_cust(cr); return; }
	tab_geometry();
	ui_set_face(cr);
	cairo_paint(cr);
	/* panel */
	ui_tab_page(cr, 8, PANEL_Y, W - 16, PANEL_H + 1);
	/* tabs: the unselected first, the selected one in front and open at the bottom */
	for (int i = 0; i < 4; i++) {
		if (i == tab) continue;
		ui_tab_unselected(cr, tab_x(i), 12, tab_w[i], i != tab + 1, i != tab - 1);
		text(cr, tab_names[i], tab_x(i), 15, tab_w[i], 1, 0x000000);
	}
	ui_tab_selected(cr, tab_x(tab), 10, tab_w[tab], PANEL_Y);
	text(cr, tab_names[tab], tab_x(tab), 12, tab_w[tab], 1, 0x000000);

	if (tab == 0) {
		/* group box */
		rounded(cr, 16.5, PANEL_Y + 18.5, W - 33, 208, 3);
		tp_groupline(cr);
		cairo_rectangle(cr, 24, PANEL_Y + 12, ui_text_width(tp_font, "Taskbar appearance") + 8, 14);
		tp_panel(cr); cairo_fill(cr);
		text(cr, "Taskbar appearance", 28, PANEL_Y + 11, 200, 0, tp_title());
		draw_preview(cr, 27, PANEL_Y + 34, W - 54, 36);
		for (int i = 0; i < N_OPTS; i++) {
			double y = opt_y(i);
			draw_checkbox(cr, 26, y + 1, *opts[i].val, opts[i].enabled);
			text(cr, opts[i].label, 46, y - 1, W - 80, 0, opts[i].enabled ? 0x000000 : 0x838383);
		}
		text(cr, "How do I customize the taskbar?", 18, PANEL_Y + PANEL_H - 26, 260, 0, 0x0033cc);
		cairo_rectangle(cr, 18, PANEL_Y + PANEL_H - 10.5, ui_text_width(tp_font, "How do I customize the taskbar?"), 1);
		col(cr, 0x0033cc, 1); cairo_fill(cr);
	} else if (tab == 1) {
		draw_start_tab(cr);
		draw_orb_tab(cr);
	} else if (tab == 2) draw_notif_tab(cr);
	else draw_tools_tab(cr);
	draw_button(cr, 0, "OK", true, true);
	draw_button(cr, 1, "Cancel", true, false);
	draw_button(cr, 2, "Apply", changed() || orb_dirty(), false);
}

/* ---------- Customize Classic Start Menu (measured in the VM: 348 x 390 client) ---------- */

#define CL_X 12                       /* the options list */
#define CL_Y 226
#define CL_W 327
#define CL_H 117
#define CL_ROW 16
#define CL_VIS 7
static int cl_top;                    /* the first option shown */
static const char *cust_btn_label[5] = { "Add...", "Remove...", "Advanced", "Sort", "Clear" };
static const double cust_btn_y[5] = { 30, 55, 81, 107, 154 };
static cairo_surface_t *cust_icon(const char *name) {
	static cairo_surface_t *c[2]; int i = !strcmp(name, "cust_clear");
	if (!c[i]) { char p[700]; snprintf(p, sizeof p, "%s/startmenu/classic/%s.png", ui_assets_dir(), name); c[i] = cairo_image_surface_create_from_png(p); }
	return cairo_surface_status(c[i]) == CAIRO_STATUS_SUCCESS ? c[i] : NULL;
}
static void cust_button(cairo_t *cr, double x, double y, double w, const char *label, bool def) {
	bool hot = inr(px, py, x, y, w, 21);
	ui_button_frame(cr, x, y, w, 21, ui_button_state(true, hot, hot && btn_down, def));
	text(cr, label, x, y + 3, w, 1, 0x000000);
}
static void draw_cust(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	group_box(cr, 12, 9, 327, 186, "Start menu");
	cairo_surface_t *ic = cust_icon("cust_menu");
	if (ic) { cairo_set_source_surface(cr, ic, 29, 29); cairo_paint(cr); }
	text(cr, "You can customize your Start", 72, 27, 165, 0, 0x000000);
	text(cr, "menu by adding or removing", 72, 42, 165, 0, 0x000000);
	text(cr, "items.", 72, 57, 165, 0, 0x000000);
	if ((ic = cust_icon("cust_clear"))) { cairo_set_source_surface(cr, ic, 29, 139); cairo_paint(cr); }
	text(cr, "To remove records of recently", 72, 139, 165, 0, 0x000000);
	text(cr, "accessed documents, programs,", 72, 154, 165, 0, 0x000000);
	text(cr, "and Web sites, click Clear.", 72, 169, 165, 0, 0x000000);
	for (int i = 0; i < 5; i++) cust_button(cr, 244, cust_btn_y[i], 78, cust_btn_label[i], i == 0 && !inr(px, py, 184, 359, 154, 21));
	text(cr, "Advanced Start menu options:", 12, 208, 300, 0, 0x000000);
	/* the list: a white box with a grey border, a check box a row, the scroll bar on the right */
	cairo_rectangle(cr, CL_X, CL_Y, CL_W, CL_H); col(cr, 0xffffff, 1); cairo_fill(cr);
	cairo_rectangle(cr, CL_X + 0.5, CL_Y + 0.5, CL_W - 1, CL_H - 1); col(cr, 0x828790, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_save(cr); cairo_rectangle(cr, CL_X + 1, CL_Y + 1, CL_W - 19, CL_H - 2); cairo_clip(cr);
	for (int k = 0; k < CL_VIS + 1 && cl_top + k < N_COPTS; k++) {
		int i = cl_top + k; double ry = CL_Y + 1 + k * CL_ROW;
		ui_checkbox(cr, CL_X + 5, ry + 2, copts[i].on, true, inr(px, py, CL_X + 1, ry, CL_W - 19, CL_ROW), false);
		text(cr, copts[i].label, CL_X + 24, ry, CL_W - 50, 0, 0x000000);
	}
	cairo_restore(cr);
	double track = CL_H - 2 - 32, th = track * CL_VIS / N_COPTS, ty = (track - th) * cl_top / (N_COPTS - CL_VIS);   /* from below the up arrow */
	ui_scrollbar_v(cr, CL_X + CL_W - 18, CL_Y + 1, CL_H - 2, ty, th, inr(px, py, CL_X + CL_W - 18, CL_Y, 17, CL_H));
	cust_button(cr, 184, 359, 73, "OK", !inr(px, py, 244, 30, 78, 150));
	cust_button(cr, 265, 359, 73, "Cancel", false);
}
static void cust_scroll(int d) { cl_top += d; if (cl_top < 0) cl_top = 0; if (cl_top > N_COPTS - CL_VIS) cl_top = N_COPTS - CL_VIS; }
static void cust_clear(void) {                      /* Clear: the recent programs and the recent files */
	const char *home = getenv("HOME"); if (!home) return;
	char p[700];
	snprintf(p, sizeof p, "%s/.local/state/wayhorn/recent", home);
	FILE *f = fopen(p, "w"); if (f) fclose(f);
	const char *xdg = getenv("XDG_DATA_HOME");
	if (xdg && *xdg) snprintf(p, sizeof p, "%s/recently-used.xbel", xdg); else snprintf(p, sizeof p, "%s/.local/share/recently-used.xbel", home);
	if (access(p, F_OK) == 0 && (f = fopen(p, "w"))) {
		fputs("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<xbel version=\"1.0\"\n      xmlns:bookmark=\"http://www.freedesktop.org/standards/desktop-bookmarks\"\n"
		      "      xmlns:mime=\"http://www.freedesktop.org/standards/shared-mime-info\"\n>\n</xbel>\n", f);
		fclose(f);
	}
}
static void press_cust(void) {
	for (int i = 0; i < 5; i++) {
		if (!inr(px, py, 244, cust_btn_y[i], 78, 21)) continue;
		if (i == 3) return;                                    /* Sort: the menu is always in order of name */
		if (i == 4) { cust_clear(); return; }
		/* Add..., Remove..., Advanced: the folder of your own launchers, in Explorer (Vista opens its Start Menu folder) */
		const char *home = getenv("HOME"); char d[600], c[800];
		snprintf(d, sizeof d, "%s/.local/share/applications", home ? home : ".");
		mkdir(d, 0755);
		snprintf(c, sizeof c, "wayhorn-explorer '%s' >/dev/null 2>&1 &", d);
		if (system(c)) {}
		return;
	}
	if (inr(px, py, 184, 359, 73, 21)) { sm_save(); G.running = false; return; }
	if (inr(px, py, 265, 359, 73, 21)) { G.running = false; return; }
	if (inr(px, py, CL_X + CL_W - 18, CL_Y + 1, 17, 17)) { cust_scroll(-1); return; }
	if (inr(px, py, CL_X + CL_W - 18, CL_Y + CL_H - 18, 17, 17)) { cust_scroll(1); return; }
	if (inr(px, py, CL_X + CL_W - 18, CL_Y + 18, 17, CL_H - 36)) { cust_scroll(py < CL_Y + CL_H / 2.0 ? -CL_VIS : CL_VIS); return; }
	if (inr(px, py, CL_X + 1, CL_Y + 1, CL_W - 19, CL_H - 2)) {
		int i = cl_top + (int)((py - CL_Y - 1) / CL_ROW);
		if (i >= 0 && i < N_COPTS) copts[i].on = !copts[i].on;
	}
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
	int stride = W * 4;
	size_t size = (size_t)stride * H;
	int fd = memfd_create("wayhorn-taskprops", MFD_CLOEXEC);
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
	draw(cr, W, H, NULL);
	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);
	wl_surface_attach(G.surface, wb, 0, 0);
	wl_surface_damage_buffer(G.surface, 0, 0, W, H);
	wl_surface_commit(G.surface);
}

/* ---------- Customize Notification Icons (measured in the VM: 348 x 390 client) ----------
 * The items the taskbar shows now ("Current Items") and the ones it showed before ("Past Items"), from the files the taskbar
 * writes (shell/tray.c tray_publish), each with Vista's three behaviours: Hide when inactive (the default), Hide (always under
 * the arrow: ~/.config/wayhorn/tray-hidden) and Show (always in the bar: ~/.config/wayhorn/tray-shown). OK writes both files;
 * the taskbar reads them again at once. */
struct ci { char key[256], name[256]; int beh; bool current; cairo_surface_t *icon; };
static struct ci *cis; static int n_ci, ci_sel = -1, ci_scroll; static bool ci_drop;
static const char *beh_names[3] = { "Hide when inactive", "Hide", "Show" };
#define CI_TOP 62                     /* the list body, under its header */
#define CI_BOT 294
static char *ci_cfg(const char *f) { return g_build_filename(g_get_home_dir(), ".config", "wayhorn", f, NULL); }
static bool ci_in(char **lines, const char *k) { for (char **l = lines; l && *l; l++) if (!strcmp(*l, k)) return true; return false; }
static char **ci_lines(const char *f) { char *p = ci_cfg(f), *t = NULL; char **r = g_file_get_contents(p, &t, NULL, NULL) ? g_strsplit(t, "\n", -1) : g_new0(char *, 1); g_free(p); g_free(t); return r; }
static void ci_add(const char *key, const char *name, bool current, char **shown, char **hidden) {
	for (int i = 0; i < n_ci; i++) if (!strcmp(cis[i].key, key)) { if (current) cis[i].current = true; return; }
	cis = realloc(cis, (n_ci + 1) * sizeof *cis); struct ci *c = &cis[n_ci++]; memset(c, 0, sizeof *c);
	snprintf(c->key, sizeof c->key, "%s", key); snprintf(c->name, sizeof c->name, "%s", name); c->current = current;
	c->beh = ci_in(shown, key) ? 2 : ci_in(hidden, key) ? 1 : 0;
	char *md5 = g_compute_checksum_for_string(G_CHECKSUM_MD5, key, -1), *ip = g_strdup_printf("%s/wayhorn/tray-icons/%s.png", g_get_user_cache_dir(), md5);
	cairo_surface_t *im = cairo_image_surface_create_from_png(ip);
	if (cairo_surface_status(im) == CAIRO_STATUS_SUCCESS) c->icon = im; else cairo_surface_destroy(im);
	g_free(md5); g_free(ip);
}
static void ci_load(void) {
	char **shown = ci_lines("tray-shown"), **hidden = ci_lines("tray-hidden");
	char *cur = g_build_filename(g_get_user_cache_dir(), "wayhorn", "tray-items", NULL), *t = NULL;
	for (int pass = 0; pass < 2; pass++) {                 /* the items now, then the past ones not running */
		char *p = pass ? ci_cfg("tray-seen") : g_strdup(cur);
		if (g_file_get_contents(p, &t, NULL, NULL)) {
			char **ln = g_strsplit(t, "\n", -1);
			for (char **l = ln; *l; l++) { char *tab = strchr(*l, '\t'); if (!tab || tab == *l) continue; *tab = 0; ci_add(*l, tab + 1, !pass, shown, hidden); }
			g_strfreev(ln); g_free(t); t = NULL;
		}
		g_free(p);
	}
	g_free(cur); g_strfreev(shown); g_strfreev(hidden);
}
static void ci_save(void) {
	for (int f = 0; f < 2; f++) {                          /* keep the lines of ids this dialog does not list */
		char **old = ci_lines(f ? "tray-hidden" : "tray-shown"); GString *out = g_string_new(NULL);
		for (char **l = old; *l; l++) { if (!**l) continue; bool listed = false; for (int i = 0; i < n_ci; i++) if (!strcmp(cis[i].key, *l)) listed = true; if (!listed) g_string_append_printf(out, "%s\n", *l); }
		for (int i = 0; i < n_ci; i++) if (cis[i].beh == (f ? 1 : 2)) g_string_append_printf(out, "%s\n", cis[i].key);
		char *p = ci_cfg(f ? "tray-hidden" : "tray-shown"), *dir = g_path_get_dirname(p); g_mkdir_with_parents(dir, 0755);
		g_file_set_contents(p, out->str, -1, NULL);
		g_free(dir); g_free(p); g_string_free(out, TRUE); g_strfreev(old);
	}
}
/* the rows top to bottom: -1 Current Items heading, -2 Past Items heading, else an index into cis */
static int ci_rows(int *row, double *ry) {
	int n = 0; double y = CI_TOP;
	for (int pass = 0; pass < 2; pass++) {
		bool any = false; for (int i = 0; i < n_ci; i++) if (cis[i].current == !pass) any = true;
		if (!any) continue;
		row[n] = pass ? -2 : -1; ry[n++] = y; y += 22;
		for (int i = 0; i < n_ci; i++) if (cis[i].current == !pass) { row[n] = i; ry[n++] = y; y += 18; }
		y += 2;
	}
	return n;
}
static double ci_content_h(void) { int row[400]; double ry[400]; int n = n_ci < 190 ? ci_rows(row, ry) : 0; return n ? ry[n - 1] + 20 - CI_TOP : 0; }
static void ci_button(cairo_t *cr, double x, double y, double w, const char *label, bool def) {
	bool hot = inr(px, py, x, y, w, 21);
	ui_button_frame(cr, x, y, w, 21, ui_button_state(true, hot, hot && btn_down, def));
	ui_text(cr, ui_font, label, x, y + 3, w, 1, 0, 0, 0, 1, false);
}
static void draw_ctray(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	ui_text(cr, ui_font, "Click an icon behavior to change it.", 9, 9, 330, 0, 0, 0, 0, 1, false);
	/* the list: white, a grey border, Vista's header with Icon and Behavior */
	cairo_rectangle(cr, 9, 36, 330, 260); col(cr, 0xffffff, 1); cairo_fill(cr);
	cairo_rectangle(cr, 9.5, 36.5, 329, 259); col(cr, 0x828790, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_rectangle(cr, 10, 60, 328, 1); col(cr, 0xd5d5d5, 1); cairo_fill(cr);
	cairo_rectangle(cr, 195, 37, 1, 23); cairo_rectangle(cr, 319, 37, 1, 23); col(cr, 0xe3e8ee, 1); cairo_fill(cr);
	ui_text(cr, ui_font, "Icon", 16, 41, 170, 0, 0x4c / 255.0, 0x60 / 255.0, 0x7a / 255.0, 1, false);
	ui_text(cr, ui_font, "Behavior", 202, 41, 110, 0, 0x4c / 255.0, 0x60 / 255.0, 0x7a / 255.0, 1, false);
	int row[400]; double ry[400]; int n = n_ci < 190 ? ci_rows(row, ry) : 0;
	bool sb = ci_content_h() > CI_BOT - CI_TOP; double rw = sb ? 311 : 328;
	cairo_save(cr); cairo_rectangle(cr, 10, 61, rw, CI_BOT - 61 + 1); cairo_clip(cr);
	for (int k = 0; k < n; k++) {
		double y = ry[k] - ci_scroll;
		if (y > CI_BOT || y + 22 < CI_TOP) continue;
		if (row[k] < 0) {
			const char *h = row[k] == -1 ? "Current Items" : "Past Items";
			ui_text(cr, ui_font, h, 23, y + 2, 200, 0, 0, 0x33 / 255.0, 0xbc / 255.0, 1, false);
			double lx = 23 + ui_text_width(ui_font, h) + 6;
			cairo_rectangle(cr, lx, y + 9, 326 - lx, 1); col(cr, 0xb2c1e0, 1); cairo_fill(cr);
			continue;
		}
		struct ci *c = &cis[row[k]]; bool sel = row[k] == ci_sel;
		if (c->icon) { double s = 16.0 / cairo_image_surface_get_width(c->icon); cairo_save(cr); cairo_translate(cr, 16, y + 1); cairo_scale(cr, s, s); cairo_set_source_surface(cr, c->icon, 0, 0); cairo_paint(cr); cairo_restore(cr); }
		double nw = fmin(ui_text_width(ui_font, c->name), 158);
		if (sel) { cairo_rectangle(cr, 33, y + 1, nw + 3, 16); col(cr, 0x3399ff, 1); cairo_fill(cr); }
		ui_text(cr, ui_font, c->name, 34, y + 1, 158, 0, sel ? 1 : 0, sel ? 1 : 0, sel ? 1 : 0, 1, false);
		if (sel) {
			bool hot = inr(px, py, 196, y - 1, 128, 21);
			ui_combo_frame(cr, 196, y - 1, 128, 21, true, hot, ci_drop);
			ui_text(cr, ui_font, beh_names[c->beh], 201, y + 1, 104, 0, 0, 0, 0, 1, false);
		} else ui_text(cr, ui_font, beh_names[c->beh], 201, y + 1, 118, 0, 0, 0, 0, 1, false);
	}
	cairo_restore(cr);
	if (sb) {
		double vis = CI_BOT - 61, tot = ci_content_h(), track = vis - 32, th = fmax(17, track * vis / tot), ty = (track - th) * ci_scroll / fmax(1, tot - vis);
		ui_scrollbar_v(cr, 321, 61, vis, ty, th, inr(px, py, 321, 61, 17, vis));
	}
	/* the open drop-down: inside the dialog, under the combo box */
	if (ci_drop && ci_sel >= 0) {
		for (int k = 0; k < n; k++) if (row[k] == ci_sel) {
			double y = ry[k] - ci_scroll + 20;
			cairo_rectangle(cr, 196, y, 128, 3 * 13 + 2); col(cr, 0xffffff, 1); cairo_fill(cr);
			for (int b = 0; b < 3; b++) {
				bool hot = inr(px, py, 196, y + 1 + b * 13, 128, 13) || (!inr(px, py, 196, y, 128, 41) && b == cis[ci_sel].beh);
				if (hot) { cairo_rectangle(cr, 197, y + 1 + b * 13, 126, 13); col(cr, 0x3399ff, 1); cairo_fill(cr); }
				ui_text(cr, ui_font, beh_names[b], 199, y + b * 13 - 1, 120, 0, hot ? 1 : 0, hot ? 1 : 0, hot ? 1 : 0, 1, false);
			}
			cairo_rectangle(cr, 196.5, y + 0.5, 127, 3 * 13 + 1); col(cr, 0x646464, 1); cairo_stroke(cr);
		}
	}
	ci_button(cr, 247, 313, 91, "Default Settings", false);
	ci_button(cr, 184, 359, 73, "OK", true);
	ci_button(cr, 265, 359, 73, "Cancel", false);
}
static void ci_scroll_by(int d) { int mx = (int)fmax(0, ci_content_h() - (CI_BOT - 61)); ci_scroll += d; if (ci_scroll < 0) ci_scroll = 0; if (ci_scroll > mx) ci_scroll = mx; }
static void press_ctray(void) {
	int row[400]; double ry[400]; int n = n_ci < 190 ? ci_rows(row, ry) : 0;
	if (ci_drop && ci_sel >= 0) {
		for (int k = 0; k < n; k++) if (row[k] == ci_sel) {
			double y = ry[k] - ci_scroll + 20;
			for (int b = 0; b < 3; b++) if (inr(px, py, 196, y + 1 + b * 13, 128, 13)) cis[ci_sel].beh = b;
		}
		ci_drop = false; return;
	}
	if (inr(px, py, 247, 313, 91, 21)) { for (int i = 0; i < n_ci; i++) cis[i].beh = 0; return; }
	if (inr(px, py, 184, 359, 73, 21)) { ci_save(); G.running = false; return; }
	if (inr(px, py, 265, 359, 73, 21)) { G.running = false; return; }
	if (ci_content_h() > CI_BOT - CI_TOP && inr(px, py, 321, 61, 17, CI_BOT - 61)) { ci_scroll_by(py < 61 + 17 ? -18 : py > CI_BOT - 17 ? 18 : (py < 178 ? -120 : 120)); return; }
	if (!inr(px, py, 10, 61, 311, CI_BOT - 61)) return;
	for (int k = 0; k < n; k++) {
		double y = ry[k] - ci_scroll;
		if (row[k] < 0 || !inr(px, py, 10, y, 311, 18)) continue;
		if (row[k] == ci_sel && inr(px, py, 196, y - 1, 128, 21)) { ci_drop = true; return; }
		ci_sel = row[k]; ci_drop = inr(px, py, 196, y - 1, 128, 21); return;
	}
	ci_sel = -1;
}

/* ---------- Customize Start Menu (the Vista-style menu; measured in the VM: 377 x 445 client) ----------
 * Vista's list in its order, keeping what the Start menu can do (shell/startmenu.c reads the sm_* keys of
 * ~/.config/wayhorn/startmenu): the folders as a link, as a menu (a cascade of what they hold) or hidden, the other links
 * on or off, context menus, opening submenus on pause, large icons, how many recent programs, and the Internet and E-mail
 * links with their program. Left out, having nothing to act on here: Favorites menu, Highlight newly installed programs,
 * the Search options (the box searches programs), Sort All Programs menu by name (always sorted), System administrative tools. */
static struct csm { const char *key, *label, *icon; int kind, def, val; } csms[] = {     /* kind 0: link / menu / hidden, 1: on or off */
	{ "sm_computer", "Computer", "computer", 0, 0, 0 }, { "sm_connect", "Connect To", NULL, 1, 1, 0 },
	{ "sm_cpanel", "Control Panel", "controlpanel", 0, 0, 0 }, { "sm_defaults", "Default Programs", NULL, 1, 1, 0 },
	{ "sm_documents", "Documents", "documents", 0, 0, 0 }, { "sm_ctx", "Enable context menus and dragging and dropping", NULL, 1, 1, 0 },
	{ "sm_games", "Games", "games", 0, 0, 0 }, { "sm_help", "Help", NULL, 1, 1, 0 },
	{ "sm_music", "Music", "music", 0, 0, 0 }, { "sm_network", "Network", NULL, 1, 1, 0 },
	{ "sm_hoveropen", "Open submenus when I pause on them with the mouse pointer", NULL, 1, 1, 0 },
	{ "sm_personal", "Personal folder", "home", 0, 0, 0 }, { "sm_pictures", "Pictures", "pictures", 0, 0, 0 },
	{ "sm_printers", "Printers", NULL, 1, 0, 0 }, { "sm_run", "Run command", NULL, 1, 0, 0 },
	{ "sm_large", "Use large icons", NULL, 1, 1, 0 },
};
#define N_CSM ((int)(sizeof csms / sizeof *csms))
static int cs_recent = 9, cs_inet = 1, cs_mail = 1, cs_top, cs_sel = -1, cs_drop = -1;   /* cs_drop: 0 the Internet list open, 1 the E-mail list */
static char cs_app[2][256];                        /* the chosen program's desktop id; empty: the system's default */
struct csapp { char id[256], name[128]; };
static struct csapp cs_apps[2][40]; static int cs_napps[2], cs_def[2] = { -1, -1 };
static const char *tri_label[3] = { "Display as a link", "Display as a menu", "Don't display this item" };
static void csm_write(FILE *f) {
	if (!cstart) return;                           /* the other dialogs keep the sm_ lines as they are (sm_save copies them) */
	for (int i = 0; i < N_CSM; i++) fprintf(f, "%s=%d\n", csms[i].key, csms[i].val);
	fprintf(f, "sm_recent_n=%d\nsm_internet=%d\nsm_email=%d\nsm_internet_app=%s\nsm_email_app=%s\n", cs_recent, cs_inet, cs_mail, cs_app[0], cs_app[1]);
}
/* programs that open web pages / mailto: links, from the launchers' MimeType */
static void cs_scan_dir(const char *dir) {
	char d[700]; snprintf(d, sizeof d, "%s/applications", dir);
	GDir *gd = g_dir_open(d, 0, NULL); if (!gd) return;
	const char *n;
	while ((n = g_dir_read_name(gd))) {
		if (!g_str_has_suffix(n, ".desktop")) continue;
		char p[1200], *t = NULL; snprintf(p, sizeof p, "%s/%s", d, n);
		if (!g_file_get_contents(p, &t, NULL, NULL)) continue;
		char name[128] = "", mime[2048] = ""; bool hide = false, in_entry = false;
		char **ln = g_strsplit(t, "\n", -1);
		for (char **l = ln; *l; l++) {
			if ((*l)[0] == '[') { in_entry = !strcmp(*l, "[Desktop Entry]"); continue; }
			if (!in_entry) continue;
			if (!strncmp(*l, "Name=", 5) && !name[0]) snprintf(name, sizeof name, "%s", *l + 5);
			else if (!strncmp(*l, "MimeType=", 9)) snprintf(mime, sizeof mime, "%s", *l + 9);
			else if (!strcmp(*l, "NoDisplay=true") || !strcmp(*l, "Hidden=true")) hide = true;
		}
		g_strfreev(ln); g_free(t);
		if (hide || !name[0]) continue;
		for (int k = 0; k < 2; k++) {
			if (!strstr(mime, k ? "x-scheme-handler/mailto" : "x-scheme-handler/http")) continue;
			bool dup = false; for (int j = 0; j < cs_napps[k]; j++) if (!strcmp(cs_apps[k][j].id, n)) dup = true;
			if (dup || cs_napps[k] >= 40) continue;
			snprintf(cs_apps[k][cs_napps[k]].id, sizeof cs_apps[k][0].id, "%s", n); snprintf(cs_apps[k][cs_napps[k]].name, sizeof cs_apps[k][0].name, "%s", name); cs_napps[k]++;
		}
	}
	g_dir_close(gd);
}
static void cs_load(void) {
	for (int i = 0; i < N_CSM; i++) csms[i].val = csms[i].def;
	char p[600], line[600], k[64], v[512]; sm_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	while (f && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0; v[0] = 0;
		if (sscanf(line, "%63[^=]=%511[^\n]", k, v) < 1) continue;
		for (int i = 0; i < N_CSM; i++) if (!strcmp(k, csms[i].key)) csms[i].val = atoi(v);
		if (!strcmp(k, "sm_recent_n")) cs_recent = atoi(v);
		else if (!strcmp(k, "sm_internet")) cs_inet = atoi(v);
		else if (!strcmp(k, "sm_email")) cs_mail = atoi(v);
		else if (!strcmp(k, "sm_internet_app")) snprintf(cs_app[0], sizeof cs_app[0], "%s", v);
		else if (!strcmp(k, "sm_email_app")) snprintf(cs_app[1], sizeof cs_app[1], "%s", v);
	}
	if (f) fclose(f);
	cs_recent = cs_recent < 0 ? 0 : cs_recent > 30 ? 30 : cs_recent;
	const char *dh = g_get_user_data_dir(); cs_scan_dir(dh);
	const char *const *dd = g_get_system_data_dirs(); for (int i = 0; dd[i]; i++) cs_scan_dir(dd[i]);
	static const char *q[2] = { "xdg-settings get default-web-browser 2>/dev/null", "xdg-mime query default x-scheme-handler/mailto 2>/dev/null" };
	for (int k = 0; k < 2; k++) {
		char out[256] = ""; FILE *pp = popen(q[k], "r"); if (pp) { if (!fgets(out, sizeof out, pp)) out[0] = 0; pclose(pp); } out[strcspn(out, "\r\n")] = 0;
		for (int j = 0; j < cs_napps[k]; j++) if (!strcmp(cs_apps[k][j].id, out)) cs_def[k] = j;
	}
}
static int cs_current(int k) { for (int j = 0; j < cs_napps[k]; j++) if (cs_app[k][0] && !strcmp(cs_apps[k][j].id, cs_app[k])) return j; return cs_def[k] >= 0 ? cs_def[k] : cs_napps[k] ? 0 : -1; }
/* the list's rows: a folder is its heading and its three choices */
static int cs_rows(int *item, int *sub) { int n = 0; for (int i = 0; i < N_CSM; i++) { item[n] = i; sub[n++] = -1; if (csms[i].kind == 0) for (int r = 0; r < 3; r++) { item[n] = i; sub[n++] = r; } } return n; }
#define CS_X 11
#define CS_Y 42
#define CS_W 357
#define CS_H 202
#define CS_ROW 16
#define CS_VIS 12
static cairo_surface_t *cs_icon(const char *name) {
	static char names[8][32]; static cairo_surface_t *c[8];
	for (int i = 0; i < 8; i++) {
		if (!names[i][0]) { char p[700]; char rel[60]; snprintf(rel, sizeof rel, "explorer/%s_16.png", name); ui_asset(rel, p, sizeof p); c[i] = cairo_image_surface_create_from_png(p); if (cairo_surface_status(c[i]) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(c[i]); c[i] = NULL; } snprintf(names[i], sizeof names[i], "%s", name); return c[i]; }
		if (!strcmp(names[i], name)) return c[i];
	}
	return NULL;
}
static void cs_combo(cairo_t *cr, int k, double y, bool en) {
	bool hot = en && inr(px, py, 147, y, 210, 21);
	ui_combo_frame(cr, 147, y, 210, 21, en, hot, cs_drop == k);
	int c = cs_current(k); double g = en ? 0 : 0.55;
	ui_text(cr, tp_font, c >= 0 ? cs_apps[k][c].name : "", 152, y + 3, 180, 0, g, g, g, 1, false);
}
static void draw_cstart(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	text(cr, "You can customize how links, icons, and menus look and behave on the", 11, 10, 360, 0, 0x000000);
	text(cr, "Start menu.", 11, 25, 360, 0, 0x000000);
	cairo_rectangle(cr, CS_X, CS_Y, CS_W, CS_H); col(cr, 0xffffff, 1); cairo_fill(cr);
	cairo_rectangle(cr, CS_X + 0.5, CS_Y + 0.5, CS_W - 1, CS_H - 1); col(cr, 0x828790, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	int item[80], sub[80], n = cs_rows(item, sub);
	cairo_save(cr); cairo_rectangle(cr, CS_X + 1, CS_Y + 1, CS_W - 19, CS_H - 2); cairo_clip(cr);
	for (int k = 0; k < CS_VIS + 1 && cs_top + k < n; k++) {
		int r = cs_top + k, i = item[r]; double y = CS_Y + 2 + k * CS_ROW; struct csm *c = &csms[i];
		bool hot = inr(px, py, CS_X + 1, y, CS_W - 19, CS_ROW), sel = r == cs_sel;
		const char *lab; double lx;
		if (sub[r] < 0 && c->kind == 0) {
			cairo_surface_t *ic = cs_icon(c->icon); if (ic) { cairo_set_source_surface(cr, ic, 15, y); cairo_paint(cr); }
			lab = c->label; lx = 33;
		} else if (sub[r] < 0) { ui_checkbox(cr, 15, y + 2, c->val != 0, true, hot, false); lab = c->label; lx = 32; }
		else { ui_radio(cr, 36, y + 2, c->val == sub[r], true, hot, false); lab = tri_label[sub[r]]; lx = 53; }
		if (sel) { cairo_rectangle(cr, lx - 1, y + 1, ui_text_width(tp_font, lab) + 3, 14); col(cr, 0x3399ff, 1); cairo_fill(cr); }
		text(cr, lab, lx, y, CS_W - lx - 20, 0, sel ? 0xffffff : 0x000000);
	}
	cairo_restore(cr);
	double track = CS_H - 2 - 32, th = fmax(17, track * CS_VIS / n), ty = (track - th) * cs_top / fmax(1, n - CS_VIS);
	ui_scrollbar_v(cr, CS_X + CS_W - 18, CS_Y + 1, CS_H - 2, ty, th, inr(px, py, CS_X + CS_W - 18, CS_Y, 17, CS_H));
	rounded(cr, 11.5, 255.5, 355, 34, 3); col(cr, 0xffffff, 1); cairo_fill(cr);      /* Vista fills these two groups white */
	rounded(cr, 11.5, 329.5, 355, 83, 3); col(cr, 0xffffff, 1); cairo_fill(cr);
	group_box(cr, 11, 247, 356, 43, "Start menu size");
	text(cr, "Number of recent programs to display:", 24, 267, 210, 0, 0x000000);
	cairo_rectangle(cr, 230, 265, 25, 20); col(cr, 0xffffff, 1); cairo_fill(cr);
	cairo_rectangle(cr, 230.5, 265.5, 24, 19); col(cr, 0xabadb3, 1); cairo_stroke(cr);
	char nb[8]; snprintf(nb, sizeof nb, "%d", cs_recent); text(cr, nb, 232, 267, 20, 2, 0x000000);
	for (int b = 0; b < 2; b++) {                    /* the spin buttons */
		double by = 265 + b * 10; bool hot = inr(px, py, 254, by, 17, 10);
		ui_button_frame(cr, 254, by, 17, 10, ui_button_state(true, hot, hot && btn_down, false));
		cairo_new_path(cr); col(cr, 0x3c3c3c, 1);
		if (!b) { cairo_move_to(cr, 259.5, by + 6.5); cairo_line_to(cr, 262.5, by + 3.5); cairo_line_to(cr, 265.5, by + 6.5); }
		else { cairo_move_to(cr, 259.5, by + 3.5); cairo_line_to(cr, 262.5, by + 6.5); cairo_line_to(cr, 265.5, by + 3.5); }
		cairo_close_path(cr); cairo_fill(cr);
	}
	{ bool hot = inr(px, py, 11, 298, 121, 21); ui_button_frame(cr, 11, 298, 121, 21, ui_button_state(true, hot, hot && btn_down, false)); text(cr, "Use Default Settings", 11, 301, 121, 1, 0x000000); }
	group_box(cr, 11, 321, 356, 92, "Show on Start menu");
	ui_checkbox(cr, 22, 347, cs_inet != 0, true, inr(px, py, 20, 344, 120, 18), false); text(cr, "Internet link:", 40, 344, 100, 0, 0x000000);
	ui_checkbox(cr, 22, 375, cs_mail != 0, true, inr(px, py, 20, 372, 120, 18), false); text(cr, "E-mail link:", 40, 372, 100, 0, 0x000000);
	cs_combo(cr, 0, 343, cs_inet && cs_napps[0]); cs_combo(cr, 1, 371, cs_mail && cs_napps[1]);
	cust_button(cr, 198, 419, 73, "OK", true);
	cust_button(cr, 294, 419, 73, "Cancel", false);
	if (cs_drop >= 0) {                              /* the open list: above its box when it does not fit below */
		int k = cs_drop, nn = cs_napps[k] < 20 ? cs_napps[k] : 20; double cy = k ? 371 : 343, h = nn * 15 + 2;
		double ly = cy + 21 + h <= H ? cy + 21 : cy - h;
		cairo_rectangle(cr, 147, ly, 210, h); col(cr, 0xffffff, 1); cairo_fill(cr);
		for (int j = 0; j < nn; j++) {
			bool hot = inr(px, py, 147, ly + 1 + j * 15, 210, 15) || (!inr(px, py, 147, ly, 210, h) && j == cs_current(k));
			if (hot) { cairo_rectangle(cr, 148, ly + 1 + j * 15, 208, 15); col(cr, 0x3399ff, 1); cairo_fill(cr); }
			text(cr, cs_apps[k][j].name, 151, ly + j * 15, 200, 0, hot ? 0xffffff : 0x000000);
		}
		cairo_rectangle(cr, 147.5, ly + 0.5, 209, h - 1); col(cr, 0x646464, 1); cairo_stroke(cr);
	}
}
static void cs_scroll(int d) { int item[80], sub[80], n = cs_rows(item, sub); cs_top += d; if (cs_top > n - CS_VIS) cs_top = n - CS_VIS; if (cs_top < 0) cs_top = 0; }
static void press_cstart(void) {
	if (cs_drop >= 0) {
		int k = cs_drop, nn = cs_napps[k] < 20 ? cs_napps[k] : 20; double cy = k ? 371 : 343, h = nn * 15 + 2, ly = cy + 21 + h <= H ? cy + 21 : cy - h;
		for (int j = 0; j < nn; j++) if (inr(px, py, 147, ly + 1 + j * 15, 210, 15)) snprintf(cs_app[k], sizeof cs_app[k], "%s", cs_apps[k][j].id);
		cs_drop = -1; return;
	}
	if (inr(px, py, 198, 419, 73, 21)) { sm_save(); G.running = false; return; }
	if (inr(px, py, 294, 419, 73, 21)) { G.running = false; return; }
	if (inr(px, py, 11, 298, 121, 21)) { for (int i = 0; i < N_CSM; i++) csms[i].val = csms[i].def; cs_recent = 9; cs_inet = cs_mail = 1; cs_app[0][0] = cs_app[1][0] = 0; return; }
	if (inr(px, py, 254, 265, 17, 10)) { if (cs_recent < 30) cs_recent++; return; }
	if (inr(px, py, 254, 275, 17, 10)) { if (cs_recent > 0) cs_recent--; return; }
	if (inr(px, py, 20, 344, 120, 18)) { cs_inet = !cs_inet; return; }
	if (inr(px, py, 20, 372, 120, 18)) { cs_mail = !cs_mail; return; }
	if (cs_inet && cs_napps[0] && inr(px, py, 147, 343, 210, 21)) { cs_drop = 0; return; }
	if (cs_mail && cs_napps[1] && inr(px, py, 147, 371, 210, 21)) { cs_drop = 1; return; }
	if (inr(px, py, CS_X + CS_W - 18, CS_Y + 1, 17, 17)) { cs_scroll(-1); return; }
	if (inr(px, py, CS_X + CS_W - 18, CS_Y + CS_H - 18, 17, 17)) { cs_scroll(1); return; }
	if (inr(px, py, CS_X + CS_W - 18, CS_Y + 18, 17, CS_H - 36)) { cs_scroll(py < CS_Y + CS_H / 2.0 ? -CS_VIS : CS_VIS); return; }
	int item[80], sub[80], n = cs_rows(item, sub);
	for (int k = 0; k < CS_VIS + 1 && cs_top + k < n; k++) {
		int r = cs_top + k; double y = CS_Y + 2 + k * CS_ROW;
		if (!inr(px, py, CS_X + 1, y, CS_W - 19, CS_ROW) || py >= CS_Y + CS_H - 1) continue;
		cs_sel = r; struct csm *c = &csms[item[r]];
		if (sub[r] >= 0) c->val = sub[r]; else if (c->kind == 1) c->val = !c->val;
		return;
	}
}

/* ---------- actions ---------- */

static void apply(void) {
	tbconf_save(&cur);
	saved = cur;
	if (sm_classic != sm_classic_saved || sm_recent_files != sm_rf_saved || sm_recent_progs != sm_rp_saved) sm_save();
}

static void press(void) {
	if (cstart) { press_cstart(); return; }
	if (ctray) { press_ctray(); return; }
	if (cust) { press_cust(); return; }
	tab_geometry();
	for (int i = 0; i < 4; i++)
		if (inr(px, py, tab_x(i), 10, tab_w[i], 22)) { tab = i; return; }
	for (int i = 0; i < 3; i++) {
		double x, y, w, h;
		btn_rect(i, &x, &y, &w, &h);
		if (!inr(px, py, x, y, w, h)) continue;
		if (i == 0) { apply(); orb_apply(); G.running = false; }
		else if (i == 1) G.running = false;
		else { if (changed()) apply(); if (orb_dirty()) orb_apply(); }
		return;
	}
	if (tab == 1) {
		if (inr(px, py, 28, PANEL_Y + 21, 14, 14)) { sm_classic = false; return; }
		if (inr(px, py, 28, PANEL_Y + 86, 14, 14)) { sm_classic = true; return; }
		if (!sm_classic && inr(px, py, W - 100, PANEL_Y + 20, 77, 23)) { if (sm_classic != sm_classic_saved) sm_save(); if (system("wayhorn-taskprops --customize-start >/dev/null 2>&1 &")) {} return; }
		if (sm_classic && inr(px, py, W - 100, PANEL_Y + 85, 77, 23)) {    /* its Customize...: the classic style is applied first, as Vista does */
			if (sm_classic != sm_classic_saved) sm_save();
			if (system("wayhorn-taskprops --customize-classic >/dev/null 2>&1 &")) {}
			return;
		}
		if (inr(px, py, 24, PANEL_Y + 160, W - 50, 18)) { sm_recent_files = !sm_recent_files; return; }
		if (inr(px, py, 24, PANEL_Y + 178, W - 50, 18)) { sm_recent_progs = !sm_recent_progs; return; }
	}
	if (tab == 2) {
		if (inr(px, py, 24, PANEL_Y + 108, 200, 18)) { cur.hideinactive = !cur.hideinactive; return; }
		if (cur.hideinactive && inr(px, py, W - 107, PANEL_Y + 106, 77, 23)) { if (system("wayhorn-taskprops --customize-tray >/dev/null 2>&1 &")) {} return; }   /* Vista enables it with Hide inactive icons */
		for (int i = 0; i < 3; i++) if (inr(px, py, 24, PANEL_Y + 185 + i * 21, 150, 18)) { na_sys[i] = !na_sys[i]; return; }
	}
	if (tab == 3) {
		for (int i = 0; i < 6; i++) if (inr(px, py, 22, PANEL_Y + 41 + i * 16, 250, 16)) { if (i == 5) cur.ql = !cur.ql; else if (i == 1) cur.wmp = !cur.wmp; else tb_on[i] = !tb_on[i]; return; }
	}
	if (tab == 1) {
		if (inr(px, py, ot_choose[0], ot_choose[1], ot_choose[2], ot_choose[3])) { orb_choose(); return; }
		if (inr(px, py, ot_reset[0], ot_reset[1], ot_reset[2], ot_reset[3])) { orb_reset_req = true; orb_choice[0] = 0; orb_preview_load(NULL); orb_size = 0; return; }
		if (inr(px, py, ot_up[0], ot_up[1], ot_up[2], ot_up[3])) { if (orb_size < 64) orb_size += orb_size < 16 ? 16 - orb_size : 1; return; }
		if (inr(px, py, ot_down[0], ot_down[1], ot_down[2], ot_down[3])) { if (orb_size > 0) orb_size = orb_size <= 16 ? 0 : orb_size - 1; return; }
	}
	if (tab == 0)
		for (int i = 0; i < N_OPTS; i++)
			if (opts[i].enabled && inr(px, py, 24, opt_y(i) - 2, W - 48, 19)) { *opts[i].val = !*opts[i].val; return; }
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
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	if (sym == XKB_KEY_Escape) G.running = false;
	else if ((sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) && cstart) { sm_save(); G.running = false; }
	else if ((sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) && ctray) { ci_save(); G.running = false; }
	else if ((sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) && cust) { sm_save(); G.running = false; }
	else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { apply(); G.running = false; }
	else return;
}
static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key,
	.modifiers = kb_mods, .repeat_info = kb_repeat,
};

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; px = py = -1; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	redraw();
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button == BTN_LEFT) btn_down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED) { redraw(); return; }
	if (button != BTN_LEFT || state != WL_POINTER_BUTTON_STATE_PRESSED) return;
	press();
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (cust && a == WL_POINTER_AXIS_VERTICAL_SCROLL) { cust_scroll(wl_fixed_to_double(v) > 0 ? 3 : -3); redraw(); }
	if (cstart && a == WL_POINTER_AXIS_VERTICAL_SCROLL) { cs_drop = -1; cs_scroll(wl_fixed_to_double(v) > 0 ? 3 : -3); redraw(); }
	if (ctray && a == WL_POINTER_AXIS_VERTICAL_SCROLL) { ci_drop = false; ci_scroll_by(wl_fixed_to_double(v) > 0 ? 54 : -54); redraw(); }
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
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) { G.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(G.pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) { G.keyboard = wl_seat_get_keyboard(seat); wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
	(void)d;
	xdg_surface_ack_configure(xs, serial);
	G.configured = true;
	redraw();
}
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) { (void)d; (void)t; (void)w; (void)h; (void)s; }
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
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int main(int argc, char **argv) {
	ui_init();
	ui_dark_text(true);
	cust = argc > 1 && !strcmp(argv[1], "--customize-classic");
	ctray = argc > 1 && !strcmp(argv[1], "--customize-tray");
	cstart = argc > 1 && !strcmp(argv[1], "--customize-start");
	if (cust || ctray) { W = 348; H = 390; }
	if (cstart) { W = 377; H = 445; cs_load(); }
	if (ctray) ci_load();
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	tbconf_load(&cur);
	sm_load();
	saved = cur;
	char p[600];
	snprintf(p, sizeof p, "%s/orb.png", ui_assets_dir());
	orb_init();
	orb = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(orb) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(orb); orb = NULL; }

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
	xdg_toplevel_set_title(G.top, cstart ? "Customize Start Menu" : ctray ? "Customize Notification Icons" : cust ? "Customize Classic Start Menu" : "Taskbar and Start Menu Properties");
	xdg_toplevel_set_app_id(G.top, "wayhorn-taskprops");
	xdg_toplevel_set_min_size(G.top, W, H);   /* a fixed-size dialog: the frame shows only a close button */
	xdg_toplevel_set_max_size(G.top, W, H);
	wl_surface_commit(G.surface);

	G.running = true;
	while (G.running && wl_display_dispatch(G.display) != -1) {}
	return 0;
}
