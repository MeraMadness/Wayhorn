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

#include "tbconf.h"
#include "ui.h"
#include "xdg-shell-client-protocol.h"

static int W = 394, H = 452;
static bool cust;                                  /* --customize-classic: the Customize Classic Start Menu dialog */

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
static bool changed(void) { return memcmp(&cur, &saved, sizeof cur) != 0 || sm_classic != sm_classic_saved; }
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
		else if (sscanf(line, "%63[^=]=%d", k, &v) == 2) for (int i = 0; i < N_COPTS; i++) if (!strcmp(k, copts[i].key)) copts[i].on = v != 0;
	}
	fclose(f); sm_classic_saved = sm_classic;
}
static void sm_save(void) {                         /* the whole file: the style and every option */
	char p[600]; sm_path(p, sizeof p);
	FILE *f = fopen(p, "w"); if (!f) return;
	fprintf(f, "classic=%d\n", sm_classic);
	for (int i = 0; i < N_COPTS; i++) fprintf(f, "%s=%d\n", copts[i].key, copts[i].on);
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

/* Choose...: a file dialog (zenity); only PNGs with a usable shape are taken */
static void orb_choose(void) {
	FILE *p = popen("zenity --file-selection --title='Choose orb texture' --file-filter='PNG images | *.png' 2>/dev/null", "r");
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
static bool sm_recent_files = true, sm_recent_progs = true;
static bool na_hide = true, na_sys[4] = { true, true, true, false };     /* clock, volume, network, power */
static bool tb_on[6] = { false, false, false, false, false, true };       /* Address ... Quick Launch (mirrors cur.ql) */
static const char *tb_names[6] = { "Address", "Wayhorn Media Player", "Links", "Tablet PC Input Panel", "Desktop", "Quick Launch" };

static void radio_dot(cairo_t *cr, double x, double y, bool on) { ui_radio(cr, x, y, on, true, inr(px, py, x, y, 160, 13), false); }
static void group_box(cairo_t *cr, double x, double y, double w, double h, const char *title) {
	rounded(cr, x + 0.5, y + 8.5, w - 1, h - 9, 3); tp_groupline(cr);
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
	small_btn(cr, W - 100, PANEL_Y + 20, 77, "Customize...", false);   /* the Start menu's own: not there yet (Vista enables it with that style) */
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
	draw_checkbox(cr, 28, PANEL_Y + 112, na_hide, true);
	text(cr, "Hide inactive icons", 48, PANEL_Y + 110, 180, 0, 0x000000);
	small_btn(cr, W - 107, PANEL_Y + 106, 77, "Customize...", true);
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
static void draw(cairo_t *cr, int w, int h, void *user) {
	(void)user; (void)w; (void)h;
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

/* ---------- actions ---------- */

static void apply(void) {
	tbconf_save(&cur);
	saved = cur;
	if (sm_classic != sm_classic_saved) sm_save();
}

static void press(void) {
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
		if (sm_classic && inr(px, py, W - 100, PANEL_Y + 85, 77, 23)) {    /* its Customize...: the classic style is applied first, as Vista does */
			if (sm_classic != sm_classic_saved) sm_save();
			if (system("wayhorn-taskprops --customize-classic >/dev/null 2>&1 &")) {}
			return;
		}
		if (inr(px, py, 24, PANEL_Y + 160, W - 50, 18)) { sm_recent_files = !sm_recent_files; return; }
		if (inr(px, py, 24, PANEL_Y + 178, W - 50, 18)) { sm_recent_progs = !sm_recent_progs; return; }
	}
	if (tab == 2) {
		if (inr(px, py, 24, PANEL_Y + 108, 200, 18)) { na_hide = !na_hide; return; }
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
	cust = argc > 1 && !strcmp(argv[1], "--customize-classic");
	if (cust) { W = 348; H = 390; }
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
	xdg_toplevel_set_title(G.top, cust ? "Customize Classic Start Menu" : "Taskbar and Start Menu Properties");
	xdg_toplevel_set_app_id(G.top, "wayhorn-taskprops");
	xdg_toplevel_set_min_size(G.top, W, H);   /* a fixed-size dialog: the frame shows only a close button */
	xdg_toplevel_set_max_size(G.top, W, H);
	wl_surface_commit(G.surface);

	G.running = true;
	while (G.running && wl_display_dispatch(G.display) != -1) {}
	return 0;
}
