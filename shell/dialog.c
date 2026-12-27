/* wayhorn-dialog: the message boxes, questions, small text boxes and "About" boxes of Wayhorn's programs, in Vista's look. It takes the
 * options of zenity the programs already used, prints the same answers and exits with the same codes, so a program (or a script of
 * yours) can call the one or the other:
 *
 *   --info | --warning | --error | --question     --title T --text T [--ok-label L] [--cancel-label L] [--extra-button L]
 *   --entry            --title T --text T [--entry-text T]                     prints the text
 *   --file-selection   [--save] [--directory] [--multiple] [--separator S] [--filename F] [--file-filter "Name | *.a *.b"]
 *                      Explorer's own Open, Save As and folder boxes           prints the paths
 *   --color-selection  [--color C]                                             prints rgb(r,g,b)
 *   --about NAME       --text T [--icon I]     "About <program>": the band of Vista's box (a Longhorn build's own in its theme)
 *
 * Exit 0: OK / Yes; 1: Cancel, No or closed (an extra button prints its label). */
#define _GNU_SOURCE
#include <fcntl.h>
#include <glib.h>
#include <sys/wait.h>
#include "miniwin.h"

#ifndef WH_VERSION
#define WH_VERSION ""
#endif
enum { K_INFO, K_WARNING, K_ERROR, K_QUESTION, K_ENTRY, K_FILE, K_COLOR, K_ABOUT };
enum { B_OK = 1, B_CANCEL, B_EXTRA, B_FIELD, B_HUE, B_COL0 = 20 };
static int kind = K_INFO, answer = 1;
static const char *title = "Wayhorn", *msg = "", *ok_l, *cancel_l, *extra_l, *icon_name, *about;
static char entry[2048]; static bool entry_all; static size_t caret;
static double text_h; static int TW = 330;

/* ---------- the file boxes: Explorer's ---------- */
static bool f_save, f_dir, f_multi; static const char *f_sep = "|", *f_name, *f_filter;
static int file_box(void) {
	GPtrArray *a = g_ptr_array_new();
	g_ptr_array_add(a, "wayhorn-explorer"); g_ptr_array_add(a, f_dir ? "--folder" : f_save ? "--save" : "--open");
	if (f_multi) g_ptr_array_add(a, "--multiple");
	g_ptr_array_add(a, "--title"); g_ptr_array_add(a, (char *)title);
	if (f_filter && !f_dir) {                                     /* "Pictures | *.png *.jpg" */
		const char *bar = strchr(f_filter, '|'); char *lab = bar ? g_strstrip(g_strndup(f_filter, bar - f_filter)) : g_strdup(f_filter), *pat = g_strstrip(g_strdup(bar ? bar + 1 : f_filter));
		g_strdelimit(pat, " ", ';'); g_ptr_array_add(a, "--filter"); g_ptr_array_add(a, pat); g_ptr_array_add(a, "--filter-label"); g_ptr_array_add(a, lab);
	}
	const char *start = NULL;
	if (f_name && *f_name) {
		size_t n = strlen(f_name);
		if (f_name[n - 1] == '/' || g_file_test(f_name, G_FILE_TEST_IS_DIR)) start = f_name;
		else { char *d = g_path_get_dirname(f_name), *b = g_path_get_basename(f_name); if (strcmp(d, ".")) start = d; if (f_save) { g_ptr_array_add(a, "--name"); g_ptr_array_add(a, b); } }
	}
	g_ptr_array_add(a, (char *)(start ? start : g_get_home_dir())); g_ptr_array_add(a, NULL);
	char *out = NULL; int st = 1;
	if (!g_spawn_sync(NULL, (char **)a->pdata, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, &out, NULL, &st, NULL)) return -1;   /* no Explorer: zenity then */
	char **l = g_strsplit(out ? out : "", "\n", -1); int n = 0;
	for (int i = 0; l[i]; i++) { char *p = g_str_has_prefix(l[i], "file://") ? g_filename_from_uri(l[i], NULL, NULL) : NULL; if (!p) continue; printf("%s%s", n++ ? f_sep : "", p); g_free(p); }
	if (n) printf("\n");
	return n ? 0 : 1;
}

/* ---------- the colour box: Vista's 48 basic colours, and the mixer ---------- */
static const unsigned basic[48] = {
	0xff8080, 0xffff80, 0x80ff80, 0x00ff80, 0x80ffff, 0x0080ff, 0xff80c0, 0xff80ff, 0xff0000, 0xffff00, 0x80ff00, 0x00ff40, 0x00ffff, 0x0080c0, 0x8080c0, 0xff00ff,
	0x804040, 0xff8040, 0x00ff00, 0x008080, 0x004080, 0x8080ff, 0x800040, 0xff0080, 0x800000, 0xff8000, 0x008000, 0x008040, 0x0000ff, 0x0000a0, 0x800080, 0x8000ff,
	0x400000, 0x804000, 0x004000, 0x004040, 0x000080, 0x000040, 0x400040, 0x400080, 0x000000, 0x808000, 0x808040, 0x808080, 0x408080, 0xc0c0c0, 0x400040, 0xffffff };
static double col[3] = { 0, 0.5, 1 }, c_h = 0.58, c_s = 1, c_l = 0.5;
static void hsl(double h, double s, double l, double *o) {
	for (int i = 0; i < 3; i++) { double k = fmod(h * 12 + (i == 0 ? 0 : i == 1 ? 8 : 4), 12), a = s * fmin(l, 1 - l); o[i] = l - a * fmax(-1, fmin(fmin(k - 3, 9 - k), 1)); }
}
static void to_hsl(void) {
	double mx = fmax(col[0], fmax(col[1], col[2])), mn = fmin(col[0], fmin(col[1], col[2])), d = mx - mn; c_l = (mx + mn) / 2;
	if (d < 1e-6) { c_s = 0; return; }
	c_s = d / (1 - fabs(2 * c_l - 1)); c_h = mx == col[0] ? fmod((col[1] - col[2]) / d + 6, 6) / 6 : mx == col[1] ? ((col[2] - col[0]) / d + 2) / 6 : ((col[0] - col[1]) / d + 4) / 6;
}
static const struct rect mix_r = { 238, 12, 175, 187 }, lum_r = { 424, 12, 12, 187 };
#include "darken_pale_off.h"
static void draw_colours(cairo_t *cr) {
	for (int i = 0; i < 48; i++) {
		double x = 13 + i % 8 * 26, y = 34 + i / 8 * 22; unsigned c = basic[i];
		cairo_set_source_rgb(cr, (c >> 16) / 255.0, (c >> 8 & 255) / 255.0, (c & 255) / 255.0); cairo_rectangle(cr, x, y, 20, 16); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.35, 0.35, 0.35); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, 19, 15); cairo_stroke(cr);
		add_hit((struct rect){ x, y, 20, 16 }, B_COL0 + i); if (focus_id == B_COL0 + i) focus_dots(cr, x - 4, y - 4, 28, 24);
	}
	for (int x = 0; x < (int)mix_r.w; x++) {
		cairo_pattern_t *g = cairo_pattern_create_linear(0, mix_r.y, 0, mix_r.y + mix_r.h); double o[3]; hsl(x / mix_r.w, 1, 0.5, o);
		cairo_pattern_add_color_stop_rgb(g, 0, o[0], o[1], o[2]); cairo_pattern_add_color_stop_rgb(g, 1, 0.5, 0.5, 0.5);
		cairo_set_source(cr, g); cairo_rectangle(cr, mix_r.x + x, mix_r.y, 1, mix_r.h); cairo_fill(cr); cairo_pattern_destroy(g);
	}
	double mx = mix_r.x + c_h * mix_r.w, my = mix_r.y + (1 - c_s) * mix_r.h, o[3]; cairo_set_source_rgb(cr, 0, 0, 0); cairo_set_line_width(cr, 2);
	cairo_move_to(cr, mx - 7, my); cairo_line_to(cr, mx - 3, my); cairo_move_to(cr, mx + 3, my); cairo_line_to(cr, mx + 7, my); cairo_move_to(cr, mx, my - 7); cairo_line_to(cr, mx, my - 3); cairo_move_to(cr, mx, my + 3); cairo_line_to(cr, mx, my + 7); cairo_stroke(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, lum_r.y, 0, lum_r.y + lum_r.h);
	for (int k = 0; k <= 4; k++) { hsl(c_h, c_s, 1 - k / 4.0, o); cairo_pattern_add_color_stop_rgb(g, k / 4.0, o[0], o[1], o[2]); }
	cairo_set_source(cr, g); cairo_rectangle(cr, lum_r.x, lum_r.y, lum_r.w, lum_r.h); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, col[0], col[1], col[2]); cairo_rectangle(cr, mix_r.x, 210, 60, 38); cairo_fill(cr); cairo_set_source_rgb(cr, 0.45, 0.45, 0.45); cairo_set_line_width(cr, 1); cairo_rectangle(cr, mix_r.x + 0.5, 210.5, 59, 37); cairo_stroke(cr);
}
/* Vista's "About" band, drawn: the dark blue-green sky with the light from below, and the name */
static void draw_band(cairo_t *cr, double w, double h) {
	char p[1200]; const char *b = ui_longhorn() ? ui_asset("branding/banner.png", p, sizeof p) : "";
	cairo_surface_t *s = *b ? cairo_image_surface_create_from_png(b) : NULL;
	if (s && cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) { cairo_set_source_surface(cr, s, 0, 0); cairo_paint(cr); cairo_surface_destroy(s); return; }
	if (s) cairo_surface_destroy(s);
	cairo_save(cr); cairo_rectangle(cr, 0, 0, w, h); cairo_clip(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, w, h * 0.6); cairo_pattern_add_color_stop_rgb(g, 0, 0.02, 0.13, 0.22); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.03, 0.34, 0.42); cairo_pattern_add_color_stop_rgb(g, 1, 0.10, 0.52, 0.40);
	cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g);
	static const double gl[3][5] = { { 0.72, 1.35, 0.42, 0.55, 0.70 }, { 0.30, 1.50, 0.40, 0.30, 0.35 }, { 0.98, 0.10, 0.30, 0.85, 0.28 } };
	for (int i = 0; i < 3; i++) { double r = gl[i][2] * w; g = cairo_pattern_create_radial(gl[i][0] * w, gl[i][1] * h, 0, gl[i][0] * w, gl[i][1] * h, r); cairo_pattern_add_color_stop_rgba(g, 0, 0.75, 1, 0.62, gl[i][4]); cairo_pattern_add_color_stop_rgba(g, 1, 0.45, 0.95, 0.85, 0); cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g); }
	for (int i = 0; i < 4; i++) {                                 /* ribbons of light */
		double y = h * (0.95 - i * 0.13); cairo_new_path(cr); cairo_move_to(cr, -5, y); cairo_curve_to(cr, w * 0.3, y - h * (0.75 - i * 0.1), w * 0.6, y + h * 0.35, w + 5, y - h * (0.55 + i * 0.08));
		cairo_set_line_width(cr, 5.0 - i); cairo_set_source_rgba(cr, 0.8, 1, 0.92, 0.07 + i * 0.035); cairo_stroke(cr);
	}
	g = cairo_pattern_create_linear(0, 0, 0, h * 0.5); cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.22); cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0.04); cairo_set_source(cr, g); cairo_rectangle(cr, 0, 0, w, h * 0.5); cairo_fill(cr); cairo_pattern_destroy(g);
	int tw = ui_text_width("Segoe UI 23", "Wayhorn"); ui_dark_text(false);
	ui_text(cr, "Segoe UI 23", "Wayhorn", (w - tw) / 2 + 1, h / 2 - 21, tw + 10, 0, 0, 0.1, 0.12, 0.5, false); ui_text(cr, "Segoe UI 23", "Wayhorn", (w - tw) / 2, h / 2 - 22, tw + 10, 0, 1, 1, 1, 1, false);
	ui_dark_text(true); cairo_restore(cr);
}
#include "darken_pale_on.h"

/* ---------- drawing ---------- */
static cairo_surface_t *box_icon(int size) {
	static const char *const nm[] = { "dialog-information", "dialog-warning", "dialog-error", "dialog-question", "dialog-question" };
	cairo_surface_t *s = icon_name ? ui_icon_or_app(icon_name, size) : NULL;
	return s ? s : kind <= K_ENTRY ? ui_icon_or_app(nm[kind], size) : NULL;
}
static double foot_y(void) { return G.h - 41; }
static void draw(cairo_t *cr) {
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	if (kind == K_COLOR) { cairo_set_source_rgb(cr, 0.94, 0.94, 0.94); cairo_paint(cr); ui_text(cr, ui_font, "Basic colors:", 13, 12, 150, 0, 0, 0, 0, 1, false); draw_colours(cr);
		static const char *const cn[3] = { "Red:", "Green:", "Blue:" };
		for (int i = 0; i < 3; i++) { char t[12]; snprintf(t, sizeof t, "%d", (int)lround(col[i] * 255)); ui_text(cr, ui_font, cn[i], 312, 207 + i * 15, 50, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, t, 360, 207 + i * 15, 40, 0, 0, 0, 0, 1, false); }
		button(cr, B_OK, "OK", 13, G.h - 34, 75, true); button(cr, B_CANCEL, "Cancel", 94, G.h - 34, 75, true); return; }
	if (kind == K_ABOUT) {
		cairo_set_source_rgb(cr, 0.94, 0.94, 0.94); cairo_paint(cr); draw_band(cr, G.w, 72);
		cairo_set_source_rgb(cr, 0.66, 0.69, 0.72); cairo_rectangle(cr, 0, 72, G.w, 1); cairo_fill(cr);
		cairo_surface_t *ic = box_icon(32); if (ic) { cairo_set_source_surface(cr, ic, 12, 88); cairo_paint(cr); }
		double y = 88; ui_text(cr, ui_font, about, 56, y, G.w - 70, 0, 0, 0, 0, 1, false); y += 17;
		ui_text(cr, ui_font, "Part of Wayhorn " WH_VERSION, 56, y, G.w - 70, 0, 0, 0, 0, 1, false); y += 28;
		wrapped(cr, ui_font, msg, 56, y, G.w - 76, 0, 0, 0);
		cairo_set_source_rgb(cr, 0.66, 0.69, 0.72); cairo_rectangle(cr, 56, G.h - 66, G.w - 68, 1); cairo_fill(cr);
		ui_text(cr, ui_font, "Free software: see its LICENSE file.", 56, G.h - 58, 250, 0, 0, 0, 0, 1, false);
		button(cr, B_OK, "OK", G.w - 87, G.h - 34, 75, true); return;
	}
	double tx = 14;
	if (kind != K_ENTRY) { cairo_surface_t *ic = box_icon(32); if (ic) { cairo_set_source_surface(cr, ic, 14, 22); cairo_paint(cr); } tx = 56; }
	double ty = kind == K_ENTRY ? 16 : 22 + fmax(0, (32 - text_h) / 2);
	wrapped(cr, ui_font, msg, tx, ty, TW, 0, 0, 0);
	if (kind == K_ENTRY) {
		struct rect r = { 14, ty + text_h + 8, G.w - 28, 23 }; ui_list_box(cr, r.x, r.y, r.w, r.h); add_hit(r, B_FIELD);
		char head[2048]; memcpy(head, entry, caret); head[caret] = 0;
		int cw = ui_text_width(ui_font, head), all = ui_text_width(ui_font, entry); double off = fmax(0, cw - (r.w - 12));
		cairo_save(cr); cairo_rectangle(cr, r.x + 2, r.y + 2, r.w - 4, r.h - 4); cairo_clip(cr);
		if (entry_all && entry[0]) { ui_set_highlight(cr); cairo_rectangle(cr, r.x + 5 - off, r.y + 4, all + 1, 15); cairo_fill(cr); ui_dark_text(false); ui_text(cr, ui_font, entry, r.x + 5 - off, r.y + 4, all + 10, 0, 1, 1, 1, 1, false); ui_dark_text(true); }
		else { ui_text(cr, ui_font, entry, r.x + 5 - off, r.y + 4, all + 10, 0, 0, 0, 0, 1, false); if (focus_id == B_OK || focus_id == B_FIELD) { dk_text_src(cr, 0, 0, 0); cairo_rectangle(cr, floor(r.x + 5 - off + cw) + 1, r.y + 4, 1, 15); cairo_fill(cr); } }
		cairo_restore(cr);
	}
	double fy = foot_y(), x = G.w - 12;
	cairo_set_source_rgb(cr, 0.94, 0.94, 0.94); cairo_rectangle(cr, 0, fy, G.w, 41); cairo_fill(cr); cairo_set_source_rgb(cr, 0.87, 0.87, 0.87); cairo_rectangle(cr, 0, fy, G.w, 1); cairo_fill(cr);
	const char *lb[3] = { extra_l, cancel_l, ok_l }; static const int id[3] = { B_EXTRA, B_CANCEL, B_OK }; double at[3], bw[3];
	for (int i = 0; i < 3; i++) { bw[i] = lb[i] ? fmax(75, ui_text_width(ui_font, lb[i]) + 22) : 0; if (lb[i]) { x -= bw[i]; at[i] = x; x -= 8; } }
	for (int i = 2; i >= 0; i--) if (lb[i]) button(cr, id[i], lb[i], at[i], fy + 9, bw[i], true);      /* left to right, as Tab goes */
}

/* ---------- answers ---------- */
static void on_hit(int id) {
	if (id >= B_COL0) { unsigned c = basic[id - B_COL0]; col[0] = (c >> 16) / 255.0; col[1] = (c >> 8 & 255) / 255.0; col[2] = (c & 255) / 255.0; to_hsl(); return; }
	if (id == B_FIELD) { entry_all = false; focus_id = B_OK; return; }
	if (id == B_OK) { answer = 0; if (kind == K_ENTRY) printf("%s\n", entry); if (kind == K_COLOR) printf("rgb(%d,%d,%d)\n", (int)lround(col[0] * 255), (int)lround(col[1] * 255), (int)lround(col[2] * 255)); }
	else { answer = 1; if (id == B_EXTRA) printf("%s\n", extra_l); }
	G.running = false;
}
static void clip_paste(void) {
	char *av[] = { "wl-paste", "-n", NULL }, *out = NULL;
	if (!g_spawn_sync(NULL, av, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, NULL, NULL) || !out || !g_utf8_validate(out, -1, NULL)) { g_free(out); return; }
	out[strcspn(out, "\r\n")] = 0; if (entry_all) { entry[0] = 0; caret = 0; entry_all = false; }
	size_t n = strlen(out); if (strlen(entry) + n < sizeof entry) { memmove(entry + caret + n, entry + caret, strlen(entry + caret) + 1); memcpy(entry + caret, out, n); caret += n; }
	g_free(out);
}
static bool on_key(xkb_keysym_t sym, const char *t, bool ctrl) {
	if (sym == XKB_KEY_Escape) { answer = 1; if (kind == K_ABOUT || kind == K_INFO) answer = 0; G.running = false; return true; }
	if (ctrl && sym == XKB_KEY_c && kind < K_ENTRY && *msg) { char *av[] = { "wl-copy", "--", (char *)msg, NULL }; g_spawn_async(NULL, av, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL); return true; }   /* as in Windows, Ctrl+C copies a message */
	if (kind != K_ENTRY || sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab) return false;
	if (focus_id != B_OK && focus_id != B_FIELD) { if (sym == XKB_KEY_space || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) return false; focus_id = B_OK; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { on_hit(B_OK); return true; }
	size_t n = strlen(entry);
	if (ctrl && sym == XKB_KEY_a) { entry_all = true; caret = n; return true; }
	if (ctrl && sym == XKB_KEY_u) { entry[0] = 0; caret = 0; entry_all = false; return true; }
	if (ctrl && sym == XKB_KEY_v) { clip_paste(); return true; }
	if (sym == XKB_KEY_Home) { caret = 0; entry_all = false; return true; }
	if (sym == XKB_KEY_End) { caret = n; entry_all = false; return true; }
	if (sym == XKB_KEY_Left) { if (entry_all) caret = 0; else if (caret) caret = g_utf8_find_prev_char(entry, entry + caret) - entry; entry_all = false; return true; }
	if (sym == XKB_KEY_Right) { if (entry_all) caret = n; else if (caret < n) caret = g_utf8_next_char(entry + caret) - entry; entry_all = false; return true; }
	if (sym == XKB_KEY_BackSpace || sym == XKB_KEY_Delete) {
		if (entry_all) { entry[0] = 0; caret = 0; entry_all = false; }
		else if (sym == XKB_KEY_BackSpace && caret) { size_t p = g_utf8_find_prev_char(entry, entry + caret) - entry; memmove(entry + p, entry + caret, n - caret + 1); caret = p; }
		else if (sym == XKB_KEY_Delete && caret < n) { size_t q = g_utf8_next_char(entry + caret) - entry; memmove(entry + caret, entry + q, n - q + 1); }
		return true;
	}
	if (!ctrl && t[0] && (unsigned char)t[0] >= 32 && t[0] != 127) {
		if (entry_all) { entry[0] = 0; caret = n = 0; entry_all = false; }
		size_t k = strlen(t); if (n + k < sizeof entry) { memmove(entry + caret + k, entry + caret, n - caret + 1); memcpy(entry + caret, t, k); caret += k; }
	}
	return true;
}

int main(int argc, char **argv) {
	bool known = false; const char *color = NULL, *etext = "";
	for (int i = 1; i < argc; i++) {
		char *o = argv[i], *v = NULL, *eq = strncmp(o, "--", 2) ? NULL : strchr(o, '=');
		if (eq) { o = g_strndup(o, eq - o); v = eq + 1; }
		#define IS(s) (!strcmp(o, s))
		#define VAL (v ? v : i + 1 < argc ? argv[++i] : "")
		if (IS("--info")) { kind = K_INFO; known = true; } else if (IS("--warning")) { kind = K_WARNING; known = true; } else if (IS("--error")) { kind = K_ERROR; known = true; }
		else if (IS("--question")) { kind = K_QUESTION; known = true; } else if (IS("--entry")) { kind = K_ENTRY; known = true; } else if (IS("--file-selection")) { kind = K_FILE; known = true; }
		else if (IS("--color-selection")) { kind = K_COLOR; known = true; } else if (IS("--about")) { kind = K_ABOUT; known = true; about = VAL; }
		else if (IS("--title")) title = VAL; else if (IS("--text")) msg = VAL; else if (IS("--ok-label")) ok_l = VAL; else if (IS("--cancel-label")) cancel_l = VAL; else if (IS("--extra-button")) extra_l = VAL;
		else if (IS("--entry-text")) etext = VAL; else if (IS("--icon") || IS("--icon-name") || IS("--window-icon")) icon_name = VAL; else if (IS("--color")) color = VAL;
		else if (IS("--save")) f_save = true; else if (IS("--directory")) f_dir = true; else if (IS("--multiple")) f_multi = true; else if (IS("--separator")) f_sep = VAL;
		else if (IS("--filename")) f_name = VAL; else if (IS("--file-filter")) { const char *f = VAL; if (!f_filter) f_filter = f; }
		else if (IS("--width") || IS("--height")) (void)VAL;
		else if (IS("--no-wrap") || IS("--confirm-overwrite") || IS("--modal") || IS("--no-markup")) {}
		else if (!strncmp(o, "--", 2)) { known = false; break; }                /* something only the real one does */
	}
	int fr = known && kind == K_FILE ? file_box() : -1; if (fr >= 0) return fr;
	if (!known || kind == K_FILE) { argv[0] = "zenity"; execvp("zenity", argv); fprintf(stderr, "wayhorn-dialog: an option it does not know, and no zenity\n"); return 2; }
	{ char *pt = NULL; if (pango_parse_markup(msg, -1, 0, NULL, &pt, NULL, NULL) && pt) msg = pt; }      /* and reads markup: only its text is wanted */
	char *m = g_strcompress(msg); msg = m;                                  /* zenity turns \n into a new line */
	if (kind == K_ABOUT) { char *t = g_strdup_printf("About %s", about); title = t; }
	snprintf(entry, sizeof entry, "%s", etext); caret = strlen(entry); entry_all = caret > 0;
	if (color) { GString *s = g_string_new(color); int r, g, b; if (sscanf(s->str, "rgb(%d,%d,%d)", &r, &g, &b) == 3 || sscanf(s->str, "#%2x%2x%2x", (unsigned *)&r, (unsigned *)&g, (unsigned *)&b) == 3) { col[0] = r / 255.0; col[1] = g / 255.0; col[2] = b / 255.0; } }
	to_hsl();
	if (kind == K_COLOR && !strcmp(title, "Wayhorn")) title = "Color";
	if (!ok_l) ok_l = kind == K_QUESTION ? "Yes" : "OK";
	if (!cancel_l && kind == K_QUESTION) cancel_l = "No";
	if (!cancel_l && kind == K_ENTRY) cancel_l = "Cancel";
	if (kind < K_QUESTION) cancel_l = NULL;
	ui_init(); ui_dark_text(true); focus_id = B_OK;
	if (!mw_connect()) return 1;
	cairo_surface_t *ms = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8); cairo_t *mc = cairo_create(ms);
	int w, h;
	if (kind == K_COLOR) { w = 450; h = 292; }
	else if (kind == K_ABOUT) { w = 413; text_h = wrapped(mc, ui_font, msg, 0, 0, w - 76, -1, 0, 0); h = 133 + (int)text_h + 22 + 66; if (h < 250) h = 250; }
	else {
		int lw = 0; char **l = g_strsplit(msg, "\n", -1); for (int i = 0; l[i]; i++) lw = MAX(lw, ui_text_width(ui_font, l[i])); g_strfreev(l);
		TW = CLAMP(lw + 6, kind == K_ENTRY ? 320 : 200, 400); double bt = 24; const char *lb[3] = { ok_l, cancel_l, extra_l };
		for (int i = 0; i < 3; i++) if (lb[i]) bt += fmax(75, ui_text_width(ui_font, lb[i]) + 22) + 8;
		text_h = wrapped(mc, ui_font, msg, 0, 0, TW, -1, 0, 0);
		w = (kind == K_ENTRY ? 28 : 56 + 20) + TW; int tw = ui_text_width(ui_font, title) + 90; if (w < tw) w = tw > 480 ? 480 : tw; if (w < bt) w = (int)bt;
		h = kind == K_ENTRY ? 16 + (int)text_h + 8 + 23 + 18 + 41 : 22 + (int)fmax(32, text_h) + 24 + 41;
	}
	cairo_destroy(mc); cairo_surface_destroy(ms);
	mw_open("wayhorn-dialog", title, w, h);
	if (kind < K_ENTRY) ui_play_sound(kind == K_ERROR ? "SystemHand" : kind == K_WARNING ? "SystemExclamation" : kind == K_INFO ? "SystemAsterisk" : "SystemQuestion");
	while (G.running) {
		mw_turn(-1, -1);
		if (kind == K_COLOR && mouse_down && !pressed) {                   /* the mixer and the light bar follow the pointer */
			if (inr(mix_r, px, py)) { c_h = fmin(0.999, (px - mix_r.x) / mix_r.w); c_s = 1 - (py - mix_r.y) / mix_r.h; if (c_l < 0.02 || c_l > 0.98) c_l = 0.5; hsl(c_h, c_s, c_l, col); redraw(); }
			else if (inr((struct rect){ lum_r.x - 4, lum_r.y, lum_r.w + 12, lum_r.h }, px, py)) { c_l = 1 - (py - lum_r.y) / lum_r.h; hsl(c_h, c_s, c_l, col); redraw(); }
		}
	}
	fflush(stdout); return answer;
}
