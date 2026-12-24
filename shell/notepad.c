/* wayhorn-notepad: Vista's Notepad, native (Vista's own under Wine shows Linux's LF-only files on one line and guesses
 * UTF-8 badly). Measured in the VM (docs/reference-notepad-cmd.md in the dev tree):
 *   the menu bar (19 px, white to (225,230,246), a (182,188,204) line, a grey row, the edit box's border), Vista's menus,
 *   Lucida Console 10 pt, the status bar (22 px, "Ln 1, Col 1" in a pane 207 px from the right; only with Word Wrap off),
 *   Find (354x101), Replace (344x152) and Go To (270x93) as Vista lays them out. The title is "<name> - Notepad".
 *
 * Files: line endings (LF, CRLF or CR) and the encoding (UTF-8 with or without BOM, UTF-16 LE/BE with BOM, else ANSI read
 * as Windows-1252) are found on open and kept on save; a new file is UTF-8 without BOM, LF. A file whose first line is .LOG
 * gets the time and date appended when it opens, as in Vista.
 * Font (431x319: every font family, its styles, the sizes, the sample), Page Setup (534x319: paper, orientation, margins
 * in millimetres, header and footer with Notepad's &f &p &d &t &l &c &r codes, the preview) and Print (458x391: the
 * printers CUPS knows from lpstat plus "Print to PDF", Print to file, the page range, copies and collate) as in the VM;
 * printing lays the text out with Pango on a cairo PDF and hands it to lp.
 * Settings (~/.config/wayhorn/notepad): wrap=, statusbar=, font=, w=, h=, find=, matchcase=, paper=, landscape=,
 * margins=, header=, footer=, printer=. */
#define _GNU_SOURCE
#include <cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <locale.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "xdg-shell-client-protocol.h"

static bool inr(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
static void col(cairo_t *cr, uint32_t rgb) {      /* in the dark mode: light colours dark, black and the greys light, the selection blue kept */
	double r = ((rgb >> 16) & 255) / 255.0, g = ((rgb >> 8) & 255) / 255.0, b = (rgb & 255) / 255.0;
	if (ui_dark() && rgb != 0x3399ff) {
		double l = 0.2126 * r + 0.7152 * g + 0.0722 * b, mx = fmax(r, fmax(g, b)), mn = fmin(r, fmin(g, b));
		if (l > 0.6) ui_dark_bg_rgb(&r, &g, &b); else if (mx - mn < 0.08) ui_dark_rgb(&r, &g, &b);
	}
	cairo_set_source_rgb(cr, r, g, b);
}
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }

/* ---------- Wayland ---------- */

struct win {                                  /* the main window and each dialog */
	struct wl_surface *surf;
	struct xdg_surface *xs;
	struct xdg_toplevel *top;
	int w, h, kind;
	bool configured, dirty;
};
enum { W_MAIN, W_FIND, W_REPLACE, W_GOTO, W_MSG, W_FONT, W_PAGESETUP, W_PRINT };
static void paint_more(cairo_t *cr); static void more_click(void); static void more_key(unsigned int sym, const char *u); static void more_activate(int i); static void more_wheel(double dv);
static struct {
	struct wl_display *dpy;
	struct wl_compositor *comp;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *ptr;
	struct wl_keyboard *kbd;
	struct xdg_wm_base *wm;
	struct wl_data_device_manager *ddm;
	struct wl_data_device *ddev;
	bool running;
} G;
static struct win M;                          /* the Notepad window */
static struct win D;                          /* the dialog shown, if any (one at a time, as Notepad's are) */
static uint32_t last_serial;

/* ---------- the text ---------- */

static char *T; static size_t TN, TCAP;       /* UTF-8, lines end with '\n' */
static size_t cur, anc;                       /* the caret and the selection's other end (bytes) */
static size_t *ls; static size_t nls;         /* where each line starts */
struct vrow { size_t a, b; };                 /* a row on screen: [a, b) without its '\n' */
static struct vrow *vr; static size_t nvr, vrcap;
static bool modified;
static char path[4096];                       /* empty: Untitled */
enum { ENC_UTF8, ENC_UTF8BOM, ENC_UTF16LE, ENC_UTF16BE, ENC_ANSI };
static int enc = ENC_UTF8;
static const char *eol = "\n";

/* settings */
static bool wrap, statusbar;
static char fontname[128] = "Lucida Console,monospace 10";   /* a monospace font where Lucida Console is missing */
static char find_text[512]; static bool match_case, find_down = true;
static int start_w = 744, start_h = 539;
static int paper_idx = -1, landscape, m_left = 20, m_right = 20, m_top = 25, m_bottom = 25;   /* Page Setup (millimetres) */
static char header_fmt[128] = "&f", footer_fmt[128] = "Page &p", printer_last[128];

static void cfg_path(char *o, size_t n) { snprintf(o, n, "%s/.config/wayhorn/notepad", g_get_home_dir()); }
static void cfg_load(void) {
	char p[600], l[700]; cfg_path(p, sizeof p); FILE *f = fopen(p, "r"); if (!f) return;
	while (fgets(l, sizeof l, f)) {
		l[strcspn(l, "\r\n")] = 0; int v;
		if (sscanf(l, "wrap=%d", &v) == 1) wrap = v;
		else if (sscanf(l, "statusbar=%d", &v) == 1) statusbar = v;
		else if (!strncmp(l, "font=", 5) && l[5]) snprintf(fontname, sizeof fontname, "%s", l + 5);
		else if (sscanf(l, "w=%d", &v) == 1 && v >= 200) start_w = v;
		else if (sscanf(l, "h=%d", &v) == 1 && v >= 150) start_h = v;
		else if (!strncmp(l, "find=", 5)) snprintf(find_text, sizeof find_text, "%s", l + 5);
		else if (sscanf(l, "matchcase=%d", &v) == 1) match_case = v;
		else if (sscanf(l, "paper=%d", &v) == 1) paper_idx = v;
		else if (sscanf(l, "landscape=%d", &v) == 1) landscape = v;
		else if (sscanf(l, "margins=%d,%d,%d,%d", &m_left, &m_right, &m_top, &m_bottom) == 4) {}
		else if (!strncmp(l, "header=", 7)) snprintf(header_fmt, sizeof header_fmt, "%s", l + 7);
		else if (!strncmp(l, "footer=", 7)) snprintf(footer_fmt, sizeof footer_fmt, "%s", l + 7);
		else if (!strncmp(l, "printer=", 8)) snprintf(printer_last, sizeof printer_last, "%s", l + 8);
	}
	fclose(f);
}
static void cfg_save(void) {
	char p[600]; cfg_path(p, sizeof p); char *d = g_path_get_dirname(p); g_mkdir_with_parents(d, 0755); g_free(d);
	FILE *f = fopen(p, "w"); if (!f) return;
	fprintf(f, "wrap=%d\nstatusbar=%d\nfont=%s\nw=%d\nh=%d\nfind=%s\nmatchcase=%d\n", wrap, statusbar, fontname, M.w, M.h, find_text, match_case);
	fprintf(f, "paper=%d\nlandscape=%d\nmargins=%d,%d,%d,%d\nheader=%s\nfooter=%s\nprinter=%s\n", paper_idx, landscape, m_left, m_right, m_top, m_bottom, header_fmt, footer_fmt, printer_last);
	fclose(f);
}

/* ---------- layout ---------- */

#define MB_H 19                               /* the menu bar */
#define SB_W 17                               /* scroll bars */
#define ST_H 22                               /* the status bar */
static PangoFontDescription *fdesc;
static int line_h = 13, char_w = 8, ascent = 11;
static double yscroll;                        /* first row shown */
static double xscroll;                        /* pixels */
static bool show_status(void) { return statusbar && !wrap; }
static struct rect edit_rect(void) {          /* the edit box, border included */
	return (struct rect){ 0, MB_H + 1, M.w, M.h - MB_H - 1 - (show_status() ? ST_H : 0) };
}
static struct rect text_rect(void) {          /* where the text is drawn */
	struct rect e = edit_rect();
	return (struct rect){ e.x + 1, e.y + 1, e.w - 2 - SB_W, e.h - 2 - (wrap ? 0 : SB_W) };
}
static int vis_rows(void) { int n = (int)(text_rect().h / line_h); return n < 1 ? 1 : n; }

static PangoLayout *mk_layout(cairo_t *cr, const char *s, int n) {
	static cairo_surface_t *dummy; static cairo_t *dcr;
	if (!cr) { if (!dcr) { dummy = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4); dcr = cairo_create(dummy); } cr = dcr; }
	PangoLayout *l = pango_cairo_create_layout(cr);
	pango_layout_set_font_description(l, fdesc);
	PangoTabArray *tabs = pango_tab_array_new_with_positions(1, TRUE, PANGO_TAB_LEFT, char_w * 8);   /* tabs every 8 characters */
	pango_layout_set_tabs(l, tabs); pango_tab_array_free(tabs);
	pango_layout_set_text(l, s, n);
	return l;
}
static void font_setup(void) {
	if (fdesc) pango_font_description_free(fdesc);
	fdesc = pango_font_description_from_string(fontname);
	PangoLayout *l = mk_layout(NULL, "M", 1);
	PangoContext *ctx = pango_layout_get_context(l);
	PangoFontMetrics *m = pango_context_get_metrics(ctx, fdesc, NULL);
	ascent = PANGO_PIXELS_CEIL(pango_font_metrics_get_ascent(m));
	line_h = ascent + PANGO_PIXELS_CEIL(pango_font_metrics_get_descent(m));
	char_w = PANGO_PIXELS(pango_font_metrics_get_approximate_char_width(m));
	if (char_w < 1) char_w = 8;
	pango_font_metrics_unref(m); g_object_unref(l);
}

static void index_lines(void) {
	nls = 0; size_t cap = 64; ls = realloc(ls, cap * sizeof *ls); ls[nls++] = 0;
	for (size_t i = 0; i < TN; i++) if (T[i] == '\n') { if (nls == cap) { cap *= 2; ls = realloc(ls, cap * sizeof *ls); } ls[nls++] = i + 1; }
}
static size_t line_end(size_t l) { return l + 1 < nls ? ls[l + 1] - 1 : TN; }
static size_t line_of(size_t off) { size_t lo = 0, hi = nls; while (hi - lo > 1) { size_t m = (lo + hi) / 2; if (ls[m] <= off) lo = m; else hi = m; } return lo; }
static void vr_push(size_t a, size_t b) { if (nvr == vrcap) { vrcap = vrcap ? vrcap * 2 : 256; vr = realloc(vr, vrcap * sizeof *vr); } vr[nvr++] = (struct vrow){ a, b }; }
static int max_cols;
/* the rows: a line each, or with Word Wrap the pieces Pango breaks it into at the box's width */
static void build_rows(void) {
	nvr = 0; max_cols = 0;
	int width = (int)text_rect().w - 4;
	for (size_t l = 0; l < nls; l++) {
		size_t a = ls[l], b = line_end(l);
		int cols = 0; for (size_t i = a; i < b; i++) { unsigned char c = (unsigned char)T[i]; if (c == '\t') cols = (cols / 8 + 1) * 8; else if ((c & 0xC0) != 0x80) cols++; }
		if (cols > max_cols) max_cols = cols;
		if (!wrap || (long)cols * char_w <= width || width < char_w) { vr_push(a, b); continue; }
		PangoLayout *ly = mk_layout(NULL, T + a, (int)(b - a));
		pango_layout_set_width(ly, width * PANGO_SCALE); pango_layout_set_wrap(ly, PANGO_WRAP_WORD_CHAR);
		int n = pango_layout_get_line_count(ly);
		for (int k = 0; k < n; k++) { PangoLayoutLine *pl = pango_layout_get_line_readonly(ly, k); vr_push(a + pl->start_index, a + pl->start_index + pl->length); }
		g_object_unref(ly);
	}
	if (!nvr) vr_push(0, 0);
}
static size_t row_of(size_t off) {            /* the row the caret sits on (at a wrap point: the next row) */
	size_t lo = 0, hi = nvr;
	while (hi - lo > 1) { size_t m = (lo + hi) / 2; if (vr[m].a <= off) lo = m; else hi = m; }
	return lo;
}
static void text_changed(void) { index_lines(); build_rows(); }

/* x of a byte offset in its row, and the offset under an x */
static double x_of(size_t row, size_t off) {
	PangoLayout *ly = mk_layout(NULL, T + vr[row].a, (int)(vr[row].b - vr[row].a));
	PangoRectangle r; pango_layout_index_to_pos(ly, (int)(off - vr[row].a), &r); g_object_unref(ly);
	return r.x / (double)PANGO_SCALE;
}
static size_t off_at(size_t row, double x) {
	if (row >= nvr) row = nvr - 1;
	PangoLayout *ly = mk_layout(NULL, T + vr[row].a, (int)(vr[row].b - vr[row].a));
	int idx, tr; pango_layout_xy_to_index(ly, (int)(x * PANGO_SCALE), 0, &idx, &tr); g_object_unref(ly);
	size_t o = vr[row].a + (size_t)idx;
	while (tr-- > 0 && o < vr[row].b) o = (size_t)(g_utf8_next_char(T + o) - T);
	return o > vr[row].b ? vr[row].b : o;
}

/* ---------- editing ---------- */

static void ensure(size_t n) { if (n + 1 > TCAP) { TCAP = (n + 1) * 2; T = realloc(T, TCAP); } }
struct op { size_t at; char *del, *ins; bool typing; };       /* Notepad's undo: one step, and Undo undoes itself */
static struct op undo; static bool have_undo;
static void raw_replace(size_t a, size_t b, const char *s, size_t n) {
	ensure(TN - (b - a) + n);
	memmove(T + a + n, T + b, TN - b); memcpy(T + a, s, n); TN = TN - (b - a) + n; T[TN] = 0;
}
static void replace(size_t a, size_t b, const char *s, size_t n, bool typing) {
	if (a > b) { size_t t = a; a = b; b = t; }
	if (typing && have_undo && undo.typing && !undo.del[0] && undo.at + strlen(undo.ins) == a && a == b) {
		char *x = g_strconcat(undo.ins, "", NULL); g_free(undo.ins); undo.ins = g_strdup_printf("%s%.*s", x, (int)n, s); g_free(x);   /* a run of typing is one step */
	} else {
		if (have_undo) { g_free(undo.del); g_free(undo.ins); }
		undo = (struct op){ a, g_strndup(T + a, b - a), g_strndup(s, n), typing }; have_undo = true;
	}
	raw_replace(a, b, s, n);
	cur = anc = a + n; modified = true;
	text_changed();
}
static void do_undo(void) {
	if (!have_undo) return;
	size_t a = undo.at, li = strlen(undo.ins), ld = strlen(undo.del);
	char *old = g_strndup(T + a, li);
	raw_replace(a, a + li, undo.del, ld);
	g_free(undo.ins); undo.ins = g_strdup(undo.del); g_free(undo.del); undo.del = old; undo.typing = false;
	anc = a; cur = a + ld; modified = true;
	text_changed();
}
static size_t sel_a(void) { return cur < anc ? cur : anc; }
static size_t sel_b(void) { return cur < anc ? anc : cur; }
static bool has_sel(void) { return cur != anc; }
static size_t prev_char(size_t o) { return o ? (size_t)(g_utf8_prev_char(T + o) - T) : 0; }
static size_t next_char(size_t o) { return o < TN ? (size_t)(g_utf8_next_char(T + o) - T) : TN; }
static bool is_word(size_t o) { gunichar c = g_utf8_get_char(T + o); return g_unichar_isalnum(c) || c == '_'; }
static size_t word_left(size_t o) { while (o > 0 && !is_word(prev_char(o))) o = prev_char(o); while (o > 0 && is_word(prev_char(o))) o = prev_char(o); return o; }
static size_t word_right(size_t o) { while (o < TN && is_word(o)) o = next_char(o); while (o < TN && !is_word(o) && T[o] != '\n') o = next_char(o); return o; }

/* ---------- scrolling ---------- */

static void clamp_scroll(void) {
	double maxy = (double)nvr - vis_rows(); if (maxy < 0) maxy = 0;
	if (yscroll > maxy) yscroll = maxy;
	if (yscroll < 0) yscroll = 0;
	double maxx = (double)max_cols * char_w + char_w - text_rect().w; if (maxx < 0 || wrap) maxx = 0;
	if (xscroll > maxx) xscroll = maxx;
	if (xscroll < 0) xscroll = 0;
}
static void caret_into_view(void) {
	size_t r = row_of(cur);
	if (r < yscroll) yscroll = (double)r;
	if (r >= yscroll + vis_rows()) yscroll = (double)r - vis_rows() + 1;
	if (!wrap) {
		double x = x_of(r, cur), w = text_rect().w;
		if (x < xscroll) xscroll = x - w / 4 < 0 ? 0 : x - w / 4;
		if (x > xscroll + w - char_w) xscroll = x - w * 3 / 4;
	}
	clamp_scroll();
}

/* ---------- drawing helpers ---------- */

struct buf { void *data; size_t size; struct wl_buffer *wb; };
static void buf_release(void *d, struct wl_buffer *b) { struct buf *bf = d; munmap(bf->data, bf->size); wl_buffer_destroy(b); free(bf); }
static const struct wl_buffer_listener buf_listener = { buf_release };
static cairo_t *begin_paint(struct win *w, cairo_surface_t **cs, struct buf **bf) {
	int stride = w->w * 4; size_t size = (size_t)stride * w->h;
	int fd = memfd_create("wayhorn-notepad", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) { if (fd >= 0) close(fd); return NULL; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w->w, w->h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	*bf = calloc(1, sizeof **bf); (*bf)->data = data; (*bf)->size = size; (*bf)->wb = wb;
	wl_buffer_add_listener(wb, &buf_listener, *bf);
	*cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w->w, w->h, stride);
	return cairo_create(*cs);
}
static void end_paint(struct win *w, cairo_t *cr, cairo_surface_t *cs, struct buf *bf) {
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(w->surf, bf->wb, 0, 0); wl_surface_damage_buffer(w->surf, 0, 0, w->w, w->h); wl_surface_commit(w->surf);
}
static void hscrollbar(cairo_t *cr, double x, double y, double w, double tx, double tw, bool hot) {   /* the vertical one, mirrored on the diagonal */
	cairo_save(cr);
	cairo_translate(cr, x, y); cairo_matrix_t sw = { 0, 1, 1, 0, 0, 0 }; cairo_transform(cr, &sw);   /* swap x and y: the arrows point left and right */
	ui_scrollbar_v(cr, 0, 0, w, tx, tw, hot);
	cairo_restore(cr);
}

/* ---------- menus ---------- */

enum { A_NONE, A_NEW, A_OPEN, A_SAVE, A_SAVEAS, A_PAGESETUP, A_PRINT, A_EXIT, A_UNDO, A_CUT, A_COPY, A_PASTE, A_DELETE, A_FIND, A_FINDNEXT,
	A_REPLACE, A_GOTO, A_SELALL, A_TIMEDATE, A_WRAP, A_FONT, A_STATUS, A_HELP, A_ABOUT, A_DROP };
struct mitem { const char *label, *key; int act; bool enabled, check, sep_before; };
static const char *menu_names[5] = { "&File", "&Edit", "F&ormat", "&View", "&Help" };
static struct rect menu_title_r[5];
static int open_menu = -1, hot_title = -1;
static bool cues;                             /* the underlined letters show once Alt is pressed, as in Vista */
static int mn_text(cairo_t *cr, const char *t, double x, double y, double w, int align, double g) {
	if (cues) return ui_text_mn(cr, ui_font, t, x, y, w, align, g, g, g, 1, false);
	char pl[128]; return ui_text(cr, ui_font, ui_strip_mn(t, pl, sizeof pl), x, y, w, align, g, g, g, 1, false);
}
static bool clip_has_text(void);
static int build_menu(int m, struct mitem *it) {
	int n = 0; bool sel = has_sel();
#define IT(...) it[n++] = (struct mitem){ __VA_ARGS__ }
	switch (m) {
	case 0: IT("&New", "Ctrl+N", A_NEW, 1, 0, 0); IT("&Open...", "Ctrl+O", A_OPEN, 1, 0, 0); IT("&Save", "Ctrl+S", A_SAVE, 1, 0, 0); IT("Save &As...", NULL, A_SAVEAS, 1, 0, 0);
		IT("Page Set&up...", NULL, A_PAGESETUP, 1, 0, 1); IT("&Print...", "Ctrl+P", A_PRINT, 1, 0, 0); IT("E&xit", NULL, A_EXIT, 1, 0, 1); break;
	case 1: IT("&Undo", "Ctrl+Z", A_UNDO, have_undo, 0, 0); IT("Cu&t", "Ctrl+X", A_CUT, sel, 0, 1); IT("&Copy", "Ctrl+C", A_COPY, sel, 0, 0); IT("&Paste", "Ctrl+V", A_PASTE, clip_has_text(), 0, 0);
		IT("De&lete", "Del", A_DELETE, sel, 0, 0); IT("&Find...", "Ctrl+F", A_FIND, TN > 0, 0, 1); IT("Find &Next", "F3", A_FINDNEXT, TN > 0, 0, 0); IT("&Replace...", "Ctrl+H", A_REPLACE, 1, 0, 0);
		IT("&Go To...", "Ctrl+G", A_GOTO, !wrap, 0, 0); IT("Select &All", "Ctrl+A", A_SELALL, 1, 0, 1); IT("Time/&Date", "F5", A_TIMEDATE, 1, 0, 0); break;
	case 2: IT("&Word Wrap", NULL, A_WRAP, 1, wrap, 0); IT("&Font...", NULL, A_FONT, 1, 0, 0); break;
	case 3: IT("&Status Bar", NULL, A_STATUS, !wrap, show_status(), 0); break;
	case 4: IT("View &Help", NULL, A_HELP, 1, 0, 0); IT("&About Notepad", NULL, A_ABOUT, 1, 0, 1); break;
	case 9: IT("&Undo", NULL, A_UNDO, have_undo, 0, 0); IT("Cu&t", NULL, A_CUT, sel, 0, 1); IT("&Copy", NULL, A_COPY, sel, 0, 0); IT("&Paste", NULL, A_PASTE, clip_has_text(), 0, 0);
		IT("&Delete", NULL, A_DELETE, sel, 0, 0); IT("Select &All", NULL, A_SELALL, 1, 0, 1); break;   /* the right-click menu */
	}
#undef IT
	return n;
}
struct pop { struct wl_surface *surf; struct xdg_surface *xs; struct xdg_popup *xp; struct mitem it[16]; int n, w, h, hover, menu; bool configured; };
static struct pop P;
static bool pop_open(void) { return P.surf != NULL; }
#define ROW_H 22
static double prow_y(int i) { double y = 3; for (int k = 0; k <= i; k++) { if (P.it[k].sep_before) y += 8; if (k < i) y += ROW_H; } return y; }
static void paint_pop(void) {
	if (!P.configured) return;
	struct win w = { .surf = P.surf, .w = P.w, .h = P.h }; cairo_surface_t *cs; struct buf *bf;
	cairo_t *cr = begin_paint(&w, &cs, &bf); if (!cr) return;
	col(cr, 0x979797); cairo_paint(cr);
	col(cr, 0xf5f5f5); cairo_rectangle(cr, 1, 1, w.w - 2, w.h - 2); cairo_fill(cr);   /* Vista's plain menu: no gutter */
	for (int i = 0; i < P.n; i++) {
		struct mitem *m = &P.it[i]; double y = prow_y(i);
		if (m->sep_before) { col(cr, 0xe0e0e0); cairo_rectangle(cr, 3, y - 5, w.w - 6, 1); cairo_fill(cr); col(cr, 0xffffff); cairo_rectangle(cr, 3, y - 4, w.w - 6, 1); cairo_fill(cr); }
		if (i == P.hover) ui_glass_hover(cr, 3, y, w.w - 6, ROW_H, 3, 0);
		double g = m->enabled ? 0 : 0.55;
		if (m->check) { cairo_set_source_rgb(cr, g, g, g); cairo_set_line_width(cr, 1.6); cairo_move_to(cr, 9, y + 11); cairo_line_to(cr, 12, y + 14); cairo_line_to(cr, 18, y + 7); cairo_stroke(cr); }
		mn_text(cr, m->label, 32, y + 3, w.w - 40, 0, g);
		if (m->key) ui_text(cr, ui_font, m->key, 32, y + 3, w.w - 32 - 22, 2, g, g, g, 1, false);
	}
	end_paint(&w, cr, cs, bf);
}
static void close_pop(void) {
	if (!P.surf) return;
	xdg_popup_destroy(P.xp); xdg_surface_destroy(P.xs); wl_surface_destroy(P.surf);
	memset(&P, 0, sizeof P); open_menu = -1; M.dirty = true;
}
static void pop_configure(void *d, struct xdg_popup *x, int32_t a, int32_t b, int32_t c, int32_t e) { (void)d; (void)x; (void)a; (void)b; (void)c; (void)e; }
static void pop_done(void *d, struct xdg_popup *x) { (void)d; (void)x; close_pop(); }
static const struct xdg_popup_listener pop_l = { pop_configure, pop_done, NULL };
static void pxs_configure(void *d, struct xdg_surface *xs, uint32_t s) { (void)d; xdg_surface_ack_configure(xs, s); P.configured = true; paint_pop(); }
static const struct xdg_surface_listener pxs_l = { pxs_configure };
static void open_pop(int menu, struct rect anchor) {
	close_pop();
	P.n = build_menu(menu, P.it); P.menu = menu; P.hover = -1;
	int mw = 120;
	for (int i = 0; i < P.n; i++) { char pl[96]; int t = ui_text_width(ui_font, ui_strip_mn(P.it[i].label, pl, sizeof pl)) + (P.it[i].key ? ui_text_width(ui_font, P.it[i].key) + 40 : 0); if (t + 64 > mw) mw = t + 64; }
	P.w = mw; P.h = (int)(prow_y(P.n - 1) + ROW_H + 3);
	P.surf = wl_compositor_create_surface(G.comp);
	P.xs = xdg_wm_base_get_xdg_surface(G.wm, P.surf); xdg_surface_add_listener(P.xs, &pxs_l, NULL);
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(G.wm);
	xdg_positioner_set_size(pos, P.w, P.h);
	xdg_positioner_set_anchor_rect(pos, (int)anchor.x, (int)anchor.y, (int)fmax(1, anchor.w), (int)fmax(1, anchor.h));
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
	P.xp = xdg_surface_get_popup(P.xs, M.xs, pos); xdg_positioner_destroy(pos);
	xdg_popup_add_listener(P.xp, &pop_l, NULL);
	xdg_popup_grab(P.xp, G.seat, last_serial);
	wl_surface_commit(P.surf);
	if (menu < 5) open_menu = menu;
	M.dirty = true;
}
static int pop_row_at(double y) { for (int i = 0; i < P.n; i++) { double ry = prow_y(i); if (y >= ry && y < ry + ROW_H) return i; } return -1; }

/* ---------- clipboard ---------- */

static struct wl_data_offer *sel_offer; static bool sel_text;
static struct wl_data_source *clip_src; static char *clip_own;
static void offer_mime(void *d, struct wl_data_offer *o, const char *m) {   /* user data: bool[2], text and a file list */
	(void)d; bool *t = wl_data_offer_get_user_data(o); if (!t) return;
	if (!strcmp(m, "text/plain;charset=utf-8") || !strcmp(m, "UTF8_STRING") || !strcmp(m, "text/plain") || !strcmp(m, "TEXT") || !strcmp(m, "STRING")) t[0] = true;
	if (!strcmp(m, "text/uri-list")) t[1] = true;
}
static void offer_src(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static void offer_act(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener offer_l = { offer_mime, offer_src, offer_act };
static void dd_offer(void *d, struct wl_data_device *dv, struct wl_data_offer *o) { (void)d; (void)dv; bool *t = calloc(2, sizeof *t); wl_data_offer_add_listener(o, &offer_l, t); }   /* the listener's data is the offer's user data: t, not NULL */
/* a file dragged onto the window (from Explorer, the desktop, a file manager) is opened, as in Vista: a file list is accepted
 * over the main window, and on the drop the first file is opened after "Do you want to save the changes?" */
static struct wl_data_offer *drag_offer; static char drop_path[PATH_MAX];
static void run_pending(int a); static void ask_save(int a);
static void dd_enter(void *d, struct wl_data_device *dv, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o) {
	(void)d; (void)dv; (void)x; (void)y;
	bool *t = o ? wl_data_offer_get_user_data(o) : NULL;
	drag_offer = (o && t && t[1] && sf == M.surf) ? o : NULL;
	if (!o) return;
	wl_data_offer_accept(o, s, drag_offer ? "text/uri-list" : NULL);
	if (wl_data_offer_get_version(o) >= 3) wl_data_offer_set_actions(o, drag_offer ? WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY : 0, drag_offer ? WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY : 0);
}
static void dd_leave(void *d, struct wl_data_device *dv) { (void)d; (void)dv; drag_offer = NULL; }
static void dd_motion(void *d, struct wl_data_device *dv, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)dv; (void)t; (void)x; (void)y; }
static void dd_drop(void *d, struct wl_data_device *dv) {
	(void)d; (void)dv;
	struct wl_data_offer *o = drag_offer; drag_offer = NULL;
	if (!o) return;
	int fds[2]; if (pipe2(fds, O_CLOEXEC) < 0) return;
	wl_data_offer_receive(o, "text/uri-list", fds[1]); close(fds[1]); wl_display_flush(G.dpy);
	GString *out = g_string_new(NULL); long until = now_ms() + 1500;
	for (;;) { struct pollfd pf = { fds[0], POLLIN, 0 }; long left = until - now_ms(); if (left <= 0 || poll(&pf, 1, (int)left) <= 0) break; char b[4096]; ssize_t n = read(fds[0], b, sizeof b); if (n <= 0) break; g_string_append_len(out, b, n); }
	close(fds[0]);
	if (wl_data_offer_get_version(o) >= 3) wl_data_offer_finish(o);
	char *line = out->str, *file = NULL;
	for (char *l = strtok(line, "\r\n"); l && !file; l = strtok(NULL, "\r\n")) if (l[0] && l[0] != '#') file = g_filename_from_uri(l, NULL, NULL);
	g_string_free(out, TRUE);
	if (!file) return;
	snprintf(drop_path, sizeof drop_path, "%s", file); g_free(file);
	ask_save(A_DROP);                                  /* as Open: "Do you want to save the changes?" first */
}
static void dd_selection(void *d, struct wl_data_device *dv, struct wl_data_offer *o) {
	(void)d; (void)dv;
	if (sel_offer && sel_offer != o) { free(wl_data_offer_get_user_data(sel_offer)); wl_data_offer_destroy(sel_offer); }
	sel_offer = o; bool *t = o ? wl_data_offer_get_user_data(o) : NULL; sel_text = t && *t;
}
static const struct wl_data_device_listener dd_l = { dd_offer, dd_enter, dd_leave, dd_motion, dd_drop, dd_selection };
static void src_target(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void src_send(void *d, struct wl_data_source *s, const char *m, int fd) {
	(void)d; (void)s; (void)m;
	if (clip_own) { size_t n = strlen(clip_own), off = 0; while (off < n) { ssize_t w = write(fd, clip_own + off, n - off); if (w <= 0) break; off += (size_t)w; } }
	close(fd);
}
static void src_cancelled(void *d, struct wl_data_source *s) { (void)d; if (s == clip_src) clip_src = NULL; wl_data_source_destroy(s); }
static void src_noop(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void src_action(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }
static const struct wl_data_source_listener src_l = { src_target, src_send, src_cancelled, src_noop, src_noop, src_action };
static bool clip_has_text(void) { return (clip_src && clip_own) || (sel_offer && sel_text); }
static void clip_copy(void) {
	if (!has_sel() || !G.ddm || !G.ddev) return;
	g_free(clip_own); clip_own = g_strndup(T + sel_a(), sel_b() - sel_a());
	clip_src = wl_data_device_manager_create_data_source(G.ddm); wl_data_source_add_listener(clip_src, &src_l, NULL);
	static const char *mimes[] = { "text/plain;charset=utf-8", "UTF8_STRING", "text/plain", "TEXT", "STRING" };
	for (size_t i = 0; i < 5; i++) wl_data_source_offer(clip_src, mimes[i]);
	wl_data_device_set_selection(G.ddev, clip_src, last_serial);
}
static char *clip_read(void) {
	if (clip_src && clip_own) return g_strdup(clip_own);
	if (!sel_offer) return NULL;
	int fds[2]; if (pipe2(fds, O_CLOEXEC) < 0) return NULL;
	wl_data_offer_receive(sel_offer, "text/plain;charset=utf-8", fds[1]); close(fds[1]); wl_display_flush(G.dpy);
	GString *out = g_string_new(NULL); long until = now_ms() + 1500;
	for (;;) { struct pollfd pf = { fds[0], POLLIN, 0 }; long left = until - now_ms(); if (left <= 0 || poll(&pf, 1, (int)left) <= 0) break; char b[4096]; ssize_t n = read(fds[0], b, sizeof b); if (n <= 0) break; g_string_append_len(out, b, n); }
	close(fds[0]);
	return g_string_free(out, FALSE);
}
static char *normalize_eol(const char *s, size_t n, size_t *outn) {   /* CRLF and CR become LF */
	char *o = malloc(n + 1); size_t j = 0;
	for (size_t i = 0; i < n; i++) { if (s[i] == '\r') { o[j++] = '\n'; if (i + 1 < n && s[i + 1] == '\n') i++; } else if (s[i]) o[j++] = s[i]; }
	o[j] = 0; *outn = j; return o;
}

/* ---------- files ---------- */

static void set_title(void) {
	char t[600]; const char *b = path[0] ? strrchr(path, '/') : NULL;
	snprintf(t, sizeof t, "%s - Notepad", path[0] ? (b ? b + 1 : path) : "Untitled");
	if (M.top) xdg_toplevel_set_title(M.top, t);
}
static void insert_timedate(void);
static bool load_file(const char *p, char *err, size_t errn) {
	gchar *raw = NULL; gsize n = 0; GError *e = NULL;
	if (!g_file_get_contents(p, &raw, &n, &e)) { snprintf(err, errn, "%s", e ? e->message : "The file cannot be opened."); if (e) g_error_free(e); return false; }
	char *utf = NULL; gsize un = 0; int en = ENC_UTF8;
	if (n >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF) { en = ENC_UTF8BOM; utf = g_strndup(raw + 3, n - 3); un = n - 3; }
	else if (n >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) { en = ENC_UTF16LE; utf = g_convert(raw + 2, n - 2, "UTF-8", "UTF-16LE", NULL, &un, NULL); }
	else if (n >= 2 && (unsigned char)raw[0] == 0xFE && (unsigned char)raw[1] == 0xFF) { en = ENC_UTF16BE; utf = g_convert(raw + 2, n - 2, "UTF-8", "UTF-16BE", NULL, &un, NULL); }
	else if (g_utf8_validate(raw, (gssize)n, NULL)) { utf = g_strndup(raw, n); un = n; }
	else { en = ENC_ANSI; utf = g_convert(raw, n, "UTF-8", "WINDOWS-1252", NULL, &un, NULL); }
	if (!utf) { utf = g_utf8_make_valid(raw, (gssize)n); un = strlen(utf); en = ENC_UTF8; }
	size_t crlf = 0, lf = 0, cr = 0;
	for (size_t i = 0; i < un; i++) { if (utf[i] == '\r') { if (i + 1 < un && utf[i + 1] == '\n') { crlf++; i++; } else cr++; } else if (utf[i] == '\n') lf++; }
	eol = crlf >= lf && crlf >= cr && crlf ? "\r\n" : cr > lf ? "\r" : "\n";
	size_t nn; char *norm = normalize_eol(utf, un, &nn);
	free(T); T = norm; TN = nn; TCAP = nn + 1;
	g_free(utf); g_free(raw);
	enc = en; cur = anc = 0; yscroll = xscroll = 0; modified = false;
	if (have_undo) { g_free(undo.del); g_free(undo.ins); have_undo = false; }
	if (p != path) snprintf(path, sizeof path, "%s", p);
	text_changed(); set_title();
	if (TN >= 4 && !strncmp(T, ".LOG", 4) && (TN == 4 || T[4] == '\n')) {   /* Vista's log files: the time and date at the end, on a new line */
		cur = anc = TN; replace(TN, TN, "\n", 1, false); insert_timedate(); replace(TN, TN, "\n", 1, false); caret_into_view();
	}
	return true;
}
static bool save_file(const char *p, char *err, size_t errn) {
	GString *s = g_string_new(NULL);
	for (size_t i = 0; i < TN; i++) { if (T[i] == '\n') g_string_append(s, eol); else g_string_append_c(s, T[i]); }
	char *out = NULL; gsize on = 0;
	if (enc == ENC_UTF16LE || enc == ENC_UTF16BE) {
		char *c = g_convert(s->str, (gssize)s->len, enc == ENC_UTF16LE ? "UTF-16LE" : "UTF-16BE", "UTF-8", NULL, &on, NULL);
		if (c) { out = g_malloc(on + 2); memcpy(out + 2, c, on); out[0] = enc == ENC_UTF16LE ? (char)0xFF : (char)0xFE; out[1] = enc == ENC_UTF16LE ? (char)0xFE : (char)0xFF; on += 2; g_free(c); }
	} else if (enc == ENC_ANSI) {
		out = g_convert_with_fallback(s->str, (gssize)s->len, "WINDOWS-1252", "UTF-8", "?", NULL, &on, NULL);
	} else if (enc == ENC_UTF8BOM) {
		out = g_malloc(s->len + 3); out[0] = (char)0xEF; out[1] = (char)0xBB; out[2] = (char)0xBF; memcpy(out + 3, s->str, s->len); on = s->len + 3;
	}
	if (!out) { out = g_strndup(s->str, s->len); on = s->len; }
	g_string_free(s, TRUE);
	FILE *f = fopen(p, "wb");                        /* written in place: the file keeps its owner and permissions */
	bool ok = f && fwrite(out, 1, on, f) == on;
	if (f && fclose(f) != 0) ok = false;
	if (!ok) snprintf(err, errn, "%s", strerror(errno));
	g_free(out);
	if (ok) { if (p != path) snprintf(path, sizeof path, "%s", p); modified = false; set_title(); }
	return ok;
}
static void new_file(void) {
	free(T); T = calloc(1, 64); TN = 0; TCAP = 64; cur = anc = 0; yscroll = xscroll = 0; modified = false; path[0] = 0;
	enc = ENC_UTF8; eol = "\n";
	if (have_undo) { g_free(undo.del); g_free(undo.ins); have_undo = false; }
	text_changed(); set_title();
}

/* ---------- dialogs (Find, Replace, Go To, message boxes) ---------- */

struct field { char s[512]; size_t c, a; struct rect r; };            /* a one-line edit box */
static struct field F1, F2;                   /* Find what / Line Number; Replace with */
static int dfocus;                            /* 0 the first field, 1 the second */
static int msg_kind;                          /* the message box: 0 save changes? (Yes/No/Cancel), 1 information (OK), 2 error (OK), 3 create? */
static char msg_text[1024];
static int pending;                           /* what waits behind "save changes?": an action */
static int reopen_kind;                       /* Find or Replace, shown again when the message box over it closes */
static struct rect dbtn[4]; static int n_dbtn, dbtn_def;
static const char *dbtn_lab[4];
static double dpx = -1, dpy = -1; static bool dbtn_down;
static struct rect chk_r, up_r, down_r;
static void dialog_close(void) {
	if (!D.surf) return;
	xdg_toplevel_destroy(D.top); xdg_surface_destroy(D.xs); wl_surface_destroy(D.surf);
	memset(&D, 0, sizeof D); M.dirty = true;
}
static void d_top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) { (void)d; (void)t; (void)w; (void)h; (void)s; }
static void action(int a);
static void d_top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; if (D.kind == W_MSG && msg_kind == 0) pending = 0; dialog_close(); }
static const struct xdg_toplevel_listener d_top_l = { .configure = d_top_configure, .close = d_top_close };
static void paint_dialog(void);
static void d_xs_configure(void *d, struct xdg_surface *xs, uint32_t s) { (void)d; xdg_surface_ack_configure(xs, s); D.configured = true; paint_dialog(); }
static const struct xdg_surface_listener d_xs_l = { d_xs_configure };
static void dialog_open(int kind, int w, int h, const char *title) {
	dialog_close();
	D.kind = kind; D.w = w; D.h = h;
	D.surf = wl_compositor_create_surface(G.comp);
	D.xs = xdg_wm_base_get_xdg_surface(G.wm, D.surf); xdg_surface_add_listener(D.xs, &d_xs_l, NULL);
	D.top = xdg_surface_get_toplevel(D.xs); xdg_toplevel_add_listener(D.top, &d_top_l, NULL);
	xdg_toplevel_set_parent(D.top, M.top);
	xdg_toplevel_set_title(D.top, title);
	xdg_toplevel_set_app_id(D.top, "wayhorn-notepad");
	xdg_toplevel_set_min_size(D.top, w, h); xdg_toplevel_set_max_size(D.top, w, h);
	wl_surface_commit(D.surf);
	dfocus = 0; dpx = dpy = -1;
}
static void field_draw(cairo_t *cr, struct field *f, bool focus) {
	struct rect r = f->r;
	col(cr, 0xffffff); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr);
	cairo_set_line_width(cr, 1);
	col(cr, focus ? 0x3d7bad : 0xabadb3); cairo_move_to(cr, r.x + 0.5, r.y + r.h); cairo_line_to(cr, r.x + 0.5, r.y + 0.5); cairo_line_to(cr, r.x + r.w - 0.5, r.y + 0.5); cairo_stroke(cr);
	col(cr, focus ? 0xb7d9ed : 0xe3e9ef); cairo_move_to(cr, r.x + r.w - 0.5, r.y + 1); cairo_line_to(cr, r.x + r.w - 0.5, r.y + r.h - 0.5); cairo_line_to(cr, r.x + 1, r.y + r.h - 0.5); cairo_stroke(cr);
	cairo_save(cr); cairo_rectangle(cr, r.x + 2, r.y + 1, r.w - 4, r.h - 2); cairo_clip(cr);
	size_t a = f->a < f->c ? f->a : f->c, b = f->a < f->c ? f->c : f->a;
	if (focus && a != b) {
		char t[512]; snprintf(t, sizeof t, "%.*s", (int)a, f->s); int x0 = ui_text_width(ui_font, t); snprintf(t, sizeof t, "%.*s", (int)b, f->s); int x1 = ui_text_width(ui_font, t);
		col(cr, 0x3399ff); cairo_rectangle(cr, r.x + 3 + x0, r.y + 2, x1 - x0, r.h - 4); cairo_fill(cr);
	}
	ui_text(cr, ui_font, f->s, r.x + 3, r.y + 2, 1000, 0, 0, 0, 0, 1, false);
	if (focus && a != b) {                       /* the selected part again, in white */
		char t[512]; snprintf(t, sizeof t, "%.*s", (int)a, f->s); int x0 = ui_text_width(ui_font, t); snprintf(t, sizeof t, "%.*s", (int)(b - a), f->s + a);
		ui_text(cr, ui_font, t, r.x + 3 + x0, r.y + 2, 1000, 0, 1, 1, 1, 1, false);
	}
	if (focus) { char t[512]; snprintf(t, sizeof t, "%.*s", (int)f->c, f->s); col(cr, 0x000000); cairo_rectangle(cr, r.x + 3 + ui_text_width(ui_font, t), r.y + 3, 1, r.h - 6); cairo_fill(cr); }
	cairo_restore(cr);
}
static void d_button(cairo_t *cr, int i, struct rect r, const char *lab, bool en, bool def) {
	dbtn[i] = r; dbtn_lab[i] = lab; if (i >= n_dbtn) n_dbtn = i + 1;
	bool hot = en && inr(r, dpx, dpy);
	ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(en, hot, hot && dbtn_down, def));
	double g = en ? 0 : 0.55; mn_text(cr, lab, r.x, r.y + 3, r.w, 1, g);
}
static cairo_surface_t *np_icon(const char *name) {
	static cairo_surface_t *c[4]; static const char *names[4] = { "warning", "info" }; int i = !strcmp(name, "info");
	if (!c[i]) { char p[700]; snprintf(p, sizeof p, "%s/notepad/%s.png", ui_assets_dir(), names[i]); c[i] = cairo_image_surface_create_from_png(p); }
	return cairo_surface_status(c[i]) == CAIRO_STATUS_SUCCESS ? c[i] : NULL;
}
static void paint_dialog(void) {
	if (!D.surf || !D.configured) return;
	cairo_surface_t *cs; struct buf *bf; cairo_t *cr = begin_paint(&D, &cs, &bf); if (!cr) return;
	ui_set_face(cr); cairo_paint(cr); n_dbtn = 0;
	if (D.kind == W_FIND || D.kind == W_REPLACE) {
		bool rep = D.kind == W_REPLACE; double ty = rep ? 21 : 11;
		mn_text(cr, "Fi&nd what:", 6, rep ? ty - 4 : ty, 80, 0, 0);
		F1.r = rep ? (struct rect){ 82, 11, 170, 20 } : (struct rect){ 71, 11, 192, 20 };
		field_draw(cr, &F1, dfocus == 0);
		bool en = F1.s[0] != 0;
		if (rep) {
			mn_text(cr, "Re&place with:", 6, 45, 80, 0, 0);
			F2.r = (struct rect){ 82, 39, 170, 20 }; field_draw(cr, &F2, dfocus == 1);
			d_button(cr, 0, (struct rect){ 262, 9, 73, 21 }, "&Find Next", en, en && dbtn_def == 0);
			d_button(cr, 1, (struct rect){ 262, 36, 73, 21 }, "&Replace", en, false);
			d_button(cr, 2, (struct rect){ 262, 64, 73, 21 }, "Replace &All", en, false);
			d_button(cr, 3, (struct rect){ 262, 91, 73, 21 }, "Cancel", true, false);
			chk_r = (struct rect){ 6, 103, 90, 17 };
			ui_checkbox(cr, 8, 105, match_case, true, inr(chk_r, dpx, dpy), false); mn_text(cr, "Match &case", 24, 102, 90, 0, 0);
		} else {
			d_button(cr, 0, (struct rect){ 273, 8, 75, 23 }, "&Find Next", en, en);      /* measured in the VM: borders at 274..346 x 9..29 */
			d_button(cr, 1, (struct rect){ 273, 37, 75, 23 }, "Cancel", true, false);
			chk_r = (struct rect){ 4, 69, 90, 17 };
			ui_checkbox(cr, 6, 71, match_case, true, inr(chk_r, dpx, dpy), false); mn_text(cr, "Match &case", 22, 68, 90, 0, 0);
			col(cr, 0xd5dfe5);              /* the Direction box: Vista's group lines (161..262 x 48..86), corners cut */
			cairo_rectangle(cr, 163, 48, 98, 1); cairo_rectangle(cr, 163, 86, 98, 1); cairo_rectangle(cr, 161, 50, 1, 35); cairo_rectangle(cr, 262, 50, 1, 35);
			cairo_rectangle(cr, 162, 49, 1, 1); cairo_rectangle(cr, 261, 49, 1, 1); cairo_rectangle(cr, 162, 85, 1, 1); cairo_rectangle(cr, 261, 85, 1, 1); cairo_fill(cr);
			ui_set_face(cr); cairo_rectangle(cr, 167, 43, ui_text_width(ui_font, "Direction") + 6, 12); cairo_fill(cr);
			ui_text(cr, ui_font, "Direction", 170, 41, 80, 0, 0, 0, 0, 1, false);
			up_r = (struct rect){ 165, 62, 36, 17 }; down_r = (struct rect){ 205, 62, 52, 17 };
			ui_radio(cr, 167, 65, !find_down, true, inr(up_r, dpx, dpy), false); mn_text(cr, "&Up", 182, 62, 30, 0, 0);
			ui_radio(cr, 207, 65, find_down, true, inr(down_r, dpx, dpy), false); mn_text(cr, "&Down", 222, 62, 40, 0, 0);
		}
	} else if (D.kind == W_GOTO) {
		mn_text(cr, "&Line Number:", 11, 15, 80, 0, 0);
		F1.r = (struct rect){ 83, 11, 86, 20 }; field_draw(cr, &F1, true);
		d_button(cr, 0, (struct rect){ 12, 57, 73, 21 }, "OK", true, true);
		d_button(cr, 1, (struct rect){ 118, 57, 73, 21 }, "Cancel", true, false);
	} else if (D.kind == W_MSG) {                 /* Vista's message box: white above, the buttons on grey below */
		col(cr, 0xffffff); cairo_rectangle(cr, 0, 0, D.w, D.h - 42); cairo_fill(cr);
		col(cr, 0xdfdfdf); cairo_rectangle(cr, 0, D.h - 42, D.w, 1); cairo_fill(cr);
		cairo_surface_t *ic = np_icon(msg_kind == 1 ? "info" : "warning");
		if (ic) { double s = 32.0 / cairo_image_surface_get_width(ic); cairo_save(cr); cairo_translate(cr, 26, 26); cairo_scale(cr, s, s); cairo_set_source_surface(cr, ic, 0, 0); cairo_paint(cr); cairo_restore(cr); }
		PangoLayout *ly = mk_layout(cr, "", 0); PangoFontDescription *fd = pango_font_description_from_string(ui_font);
		pango_layout_set_font_description(ly, fd); pango_layout_set_tabs(ly, NULL); pango_layout_set_text(ly, msg_text, -1);
		pango_layout_set_width(ly, (D.w - 80) * PANGO_SCALE); pango_layout_set_wrap(ly, PANGO_WRAP_WORD_CHAR);
		col(cr, 0x000000); cairo_move_to(cr, 68, 27); pango_cairo_show_layout(cr, ly); g_object_unref(ly); pango_font_description_free(fd);
		if (msg_kind == 0 || msg_kind == 3) {
			d_button(cr, 0, (struct rect){ D.w - 3 * 81 - 4, D.h - 32, 73, 21 }, "&Yes", true, true);
			d_button(cr, 1, (struct rect){ D.w - 2 * 81 - 4, D.h - 32, 73, 21 }, "&No", true, false);
			d_button(cr, 2, (struct rect){ D.w - 81 - 4, D.h - 32, 73, 21 }, "Cancel", true, false);
		} else d_button(cr, 0, (struct rect){ D.w - 81 - 4, D.h - 32, 73, 21 }, "OK", true, true);
	} else paint_more(cr);
	end_paint(&D, cr, cs, bf);
}
static void message(int kind, const char *text, const char *title) {
	reopen_kind = D.surf && (D.kind == W_FIND || D.kind == W_REPLACE || D.kind == W_GOTO) ? D.kind : 0;
	snprintf(msg_text, sizeof msg_text, "%s", text); msg_kind = kind;
	PangoLayout *ly = mk_layout(NULL, "", 0); PangoFontDescription *fd = pango_font_description_from_string(ui_font);
	pango_layout_set_font_description(ly, fd); pango_layout_set_tabs(ly, NULL); pango_layout_set_text(ly, text, -1);
	pango_layout_set_width(ly, 320 * PANGO_SCALE); pango_layout_set_wrap(ly, PANGO_WRAP_WORD_CHAR);
	int tw, th; pango_layout_get_pixel_size(ly, &tw, &th); g_object_unref(ly); pango_font_description_free(fd);
	int w = tw + 100 < 260 ? 260 : tw + 100, h = (th > 32 ? th : 32) + 26 + 26 + 42;
	if ((kind == 0 || kind == 3) && w < 3 * 81 + 20) w = 3 * 81 + 20;
	dialog_open(W_MSG, w, h, title);
}

/* ---------- find ---------- */

static bool find_from(size_t start, bool down, size_t *fa, size_t *fb) {
	size_t n = strlen(find_text); if (!n) return false;
	if (match_case) {
		if (down) { char *p = start <= TN ? memmem(T + start, TN - start, find_text, n) : NULL; if (p) { *fa = (size_t)(p - T); *fb = *fa + n; return true; } }
		else for (size_t i = start >= n ? start - n + 1 : 0; i-- > 0;) if (!memcmp(T + i, find_text, n)) { *fa = i; *fb = i + n; return true; }
		return false;
	}
	char *needle = g_utf8_casefold(find_text, -1);
	size_t nn = strlen(needle);
	if (down) {
		for (size_t i = start; i < TN; i = next_char(i)) { char *h = g_utf8_casefold(T + i, (gssize)(TN - i < nn * 2 + 8 ? TN - i : nn * 2 + 8)); bool m = !strncmp(h, needle, nn); g_free(h);
			if (m) { size_t e = i; size_t k = 0; while (e < TN && (glong)k < g_utf8_strlen(find_text, -1)) { e = next_char(e); k++; } *fa = i; *fb = e; g_free(needle); return true; } }
	} else {
		for (size_t i = start; i > 0;) { i = prev_char(i); char *h = g_utf8_casefold(T + i, (gssize)(TN - i < nn * 2 + 8 ? TN - i : nn * 2 + 8)); bool m = !strncmp(h, needle, nn); g_free(h);
			if (m) { size_t e = i; size_t k = 0; while (e < TN && (glong)k < g_utf8_strlen(find_text, -1)) { e = next_char(e); k++; } if (e <= start) { *fa = i; *fb = e; g_free(needle); return true; } } }
	}
	g_free(needle); return false;
}
static bool find_next(bool show_msg) {
	if (!find_text[0]) { action(A_FIND); return false; }
	size_t fa, fb;
	if (find_from(find_down ? sel_b() : sel_a(), find_down, &fa, &fb)) { anc = fa; cur = fb; caret_into_view(); M.dirty = true; return true; }
	if (show_msg) { char t[700]; snprintf(t, sizeof t, "Cannot find \"%s\"", find_text); message(1, t, "Notepad"); }
	return false;
}

/* ---------- actions ---------- */

static pid_t chooser_pid; static int chooser_fd = -1; static int chooser_for;   /* A_OPEN or A_SAVEAS */
static int print_pdf(const char *file, int from, int to);
static int pr_from = 1, pr_to = 1 << 30;
static bool mod(const char *m);
struct field;
static void field_key(struct field *f, xkb_keysym_t sym, const char *u, bool ctrl, bool shift);
static GString *chooser_out;
static void run_chooser(bool save) {
	if (chooser_pid) return;
	int fds[2]; if (pipe2(fds, O_CLOEXEC) < 0) return;
	char dir[4096] = "", name[512] = "*.txt";
	if (path[0]) { char *d = g_path_get_dirname(path), *b = g_path_get_basename(path); snprintf(dir, sizeof dir, "%s", d); snprintf(name, sizeof name, "%s", b); g_free(d); g_free(b); }
	else if (save) snprintf(name, sizeof name, "Untitled.txt");
	pid_t p = fork();
	if (p == 0) {
		dup2(fds[1], 1);
		if (save) execlp("wayhorn-explorer", "wayhorn-explorer", "--save", "--title", "Save As", "--name", name, dir[0] ? dir : g_get_home_dir(), (char *)NULL);
		else execlp("wayhorn-explorer", "wayhorn-explorer", "--open", "--title", "Open", dir[0] ? dir : g_get_home_dir(), (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	if (p < 0) { close(fds[0]); return; }
	chooser_pid = p; chooser_fd = fds[0]; chooser_for = save ? A_SAVEAS : A_OPEN; chooser_out = g_string_new(NULL);
}
static void after_pending(void);
static bool do_save(bool as) {
	if (as || !path[0]) { run_chooser(true); return false; }
	char err[300];
	if (!save_file(path, err, sizeof err)) { char t[1200]; snprintf(t, sizeof t, "Cannot save %s:\n%s", path, err); message(2, t, "Notepad"); return false; }
	return true;
}
static void chooser_done(void) {
	char *line = chooser_out->str; line[strcspn(line, "\r\n")] = 0;
	char *file = line[0] ? g_filename_from_uri(line, NULL, NULL) : NULL;
	if (!file && line[0] == '/') file = g_strdup(line);
	g_string_free(chooser_out, TRUE); chooser_out = NULL;
	if (!file) { pending = 0; return; }
	char err[300];
	if (chooser_for == A_PRINT) {                    /* Print to PDF / Print to file */
		int pages = print_pdf(file, pr_from, pr_to);
		if (!pages) message(1, "There is nothing to print in that page range.", "Print");
		g_free(file); M.dirty = true; return;
	}
	if (chooser_for == A_OPEN) {
		if (!load_file(file, err, sizeof err)) { char t[1200]; snprintf(t, sizeof t, "Cannot open %s:\n%s", file, err); message(2, t, "Notepad"); }
	} else {
		if (!save_file(file, err, sizeof err)) { char t[1200]; snprintf(t, sizeof t, "Cannot save %s:\n%s", file, err); message(2, t, "Notepad"); pending = 0; }
		else after_pending();
	}
	g_free(file); M.dirty = true;
}
static void spawn(const char *cmd) { if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); } }
static void insert_timedate(void) {
	char t[64]; time_t now = time(NULL); strftime(t, sizeof t, "%H:%M %x", localtime(&now));
	replace(sel_a(), sel_b(), t, strlen(t), false);
}
/* New, Open and Exit ask first when the text changed */
static void run_pending(int a) {
	if (a == A_NEW) new_file();
	else if (a == A_OPEN) run_chooser(false);
	else if (a == A_DROP && drop_path[0]) { char err[300]; if (!load_file(drop_path, err, sizeof err)) { char t[1200]; snprintf(t, sizeof t, "Cannot open %s:\n%s", drop_path, err); message(2, t, "Notepad"); } drop_path[0] = 0; }
	else if (a == A_EXIT) G.running = false;
	M.dirty = true;
}
static void after_pending(void) { int a = pending; pending = 0; if (a) run_pending(a); }
static void ask_save(int a) {
	if (!modified) { run_pending(a); return; }
	pending = a;
	char t[700]; snprintf(t, sizeof t, "The text in the %s file has changed.\n\nDo you want to save the changes?", path[0] ? path : "Untitled");
	message(0, t, "Notepad");
}
static void more_open(int a);
static void action(int a) {
	switch (a) {
	case A_NEW: case A_OPEN: case A_EXIT: ask_save(a); break;
	case A_SAVE: do_save(false); break;
	case A_SAVEAS: do_save(true); break;
	case A_UNDO: do_undo(); caret_into_view(); break;
	case A_CUT: if (has_sel()) { clip_copy(); replace(sel_a(), sel_b(), "", 0, false); caret_into_view(); } break;
	case A_COPY: clip_copy(); break;
	case A_PASTE: { char *s = clip_read(); if (s) { size_t n; char *t = normalize_eol(s, strlen(s), &n); replace(sel_a(), sel_b(), t, n, false); free(t); g_free(s); caret_into_view(); } break; }
	case A_DELETE: if (has_sel()) replace(sel_a(), sel_b(), "", 0, false); break;
	case A_SELALL: anc = 0; cur = TN; break;
	case A_TIMEDATE: insert_timedate(); caret_into_view(); break;
	case A_FIND: case A_REPLACE: {
		if (has_sel() && sel_b() - sel_a() < sizeof F1.s && !memchr(T + sel_a(), '\n', sel_b() - sel_a())) snprintf(find_text, sizeof find_text, "%.*s", (int)(sel_b() - sel_a()), T + sel_a());
		snprintf(F1.s, sizeof F1.s, "%s", find_text); F1.a = 0; F1.c = strlen(F1.s);
		if (a == A_REPLACE) { F2.c = F2.a = strlen(F2.s); dialog_open(W_REPLACE, 344, 152, "Replace"); }
		else dialog_open(W_FIND, 354, 101, "Find");
		dbtn_def = 0; break;
	}
	case A_FINDNEXT: find_next(true); break;
	case A_GOTO: if (!wrap) { snprintf(F1.s, sizeof F1.s, "%zu", line_of(cur) + 1); F1.a = 0; F1.c = strlen(F1.s); dialog_open(W_GOTO, 270, 93, "Goto line"); } break;
	case A_FONT: case A_PAGESETUP: case A_PRINT: more_open(a); break;
	case A_WRAP: wrap = !wrap; xscroll = 0; build_rows(); caret_into_view(); cfg_save(); break;
	case A_STATUS: statusbar = !statusbar; build_rows(); clamp_scroll(); cfg_save(); break;
	case A_HELP: spawn("wayhorn-help >/dev/null 2>&1"); break;
	case A_ABOUT: spawn("wayhorn-winver >/dev/null 2>&1 || wayhorn-explorer --system"); break;
	}
	M.dirty = true;
}

/* ---------- Font, Page Setup and Print (measured in the VM: 431x319, 534x319, 458x391) ---------- */

#include <cairo-pdf.h>
static struct field fx[8]; static int dfx = -1;           /* the edit boxes of these three; the one with the caret */
struct lst { struct rect r; int n, sel, top, rowh; char **items; bool border; };
static void lst_draw(cairo_t *cr, struct lst *l, bool icons) {
	struct rect r = l->r;
	col(cr, 0xffffff); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr);
	if (l->border) { col(cr, 0x828790); cairo_set_line_width(cr, 1); cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1); cairo_stroke(cr); }
	int vis = (int)((r.h - 2) / l->rowh); bool sb = l->n > vis;
	if (l->top > l->n - vis) l->top = l->n - vis;
	if (l->top < 0) l->top = 0;
	double w = r.w - 2 - (sb ? SB_W : 0);
	cairo_save(cr); cairo_rectangle(cr, r.x + 1, r.y + 1, w, r.h - 2); cairo_clip(cr);
	static cairo_surface_t *ot; if (icons && !ot) { char p[700]; snprintf(p, sizeof p, "%s/notepad/fonttype_o.png", ui_assets_dir()); ot = cairo_image_surface_create_from_png(p); }
	for (int k = 0; k <= vis && l->top + k < l->n; k++) {
		int i = l->top + k; double y = r.y + 1 + k * l->rowh;
		double tx = r.x + 3 + (icons ? 19 : 0);
		if (icons && ot && cairo_surface_status(ot) == CAIRO_STATUS_SUCCESS) { cairo_set_source_surface(cr, ot, r.x + 2, y + (l->rowh - 12) / 2.0); cairo_paint(cr); }
		bool sel = i == l->sel;
		if (sel) { double tw = fmin(ui_text_width(ui_font, l->items[i]) + 3, w - (tx - r.x - 1)); col(cr, 0x3399ff); cairo_rectangle(cr, tx - 2, y, tw + 1, l->rowh); cairo_fill(cr); }
		ui_text(cr, ui_font, l->items[i], tx, y + (l->rowh - 15) / 2.0, w - (tx - r.x), 0, sel ? 1 : 0, sel ? 1 : 0, sel ? 1 : 0, 1, false);
	}
	cairo_restore(cr);
	if (sb) { double track = r.h - 2 - 2 * SB_W, th = fmax(17, track * vis / l->n), ty = (track - th) * l->top / fmax(1, l->n - vis); ui_scrollbar_v(cr, r.x + r.w - 1 - SB_W, r.y + 1, r.h - 2, ty, th, inr(r, dpx, dpy)); }
}
static int lst_click(struct lst *l, double x, double y) {   /* the row clicked, or -1 (the scroll bar scrolls) */
	struct rect r = l->r; if (!inr(r, x, y)) return -1;
	int vis = (int)((r.h - 2) / l->rowh);
	if (l->n > vis && x >= r.x + r.w - 1 - SB_W) {
		if (y < r.y + 1 + SB_W) l->top--; else if (y >= r.y + r.h - 1 - SB_W) l->top++; else l->top += y < r.y + r.h / 2 ? -vis : vis;
		if (l->top > l->n - vis) l->top = l->n - vis;
		if (l->top < 0) l->top = 0;
		return -1;
	}
	int i = l->top + (int)((y - r.y - 1) / l->rowh); if (i < 0 || i >= l->n) return -1;
	l->sel = i; return i;
}
static void lst_reveal(struct lst *l) { int vis = (int)((l->r.h - 2) / l->rowh); if (l->sel < l->top) l->top = l->sel; if (l->sel >= l->top + vis) l->top = l->sel - vis + 1; if (l->top < 0) l->top = 0; }
static void field_set(struct field *f, const char *s) { snprintf(f->s, sizeof f->s, "%s", s); f->a = 0; f->c = strlen(f->s); }
static void group(cairo_t *cr, double x, double y, double w, double h, const char *t, bool white) {   /* Vista's group box: a light line, the title on it */
	if (white) { col(cr, 0xffffff); cairo_rectangle(cr, x, y + 7, w, h - 7); cairo_fill(cr); }
	if (!ui_vstyle_control(cr, "controls/groupbox", 0, x, y + 7, w, h - 7)) { cairo_set_line_width(cr, 1); col(cr, 0xd5dfe5); cairo_rectangle(cr, x + 0.5, y + 7.5, w - 1, h - 8); cairo_stroke(cr); }
	if (t) { double tw = ui_text_width(ui_font, t) + 4; ui_set_face(cr); if (white) col(cr, 0xffffff); cairo_rectangle(cr, x + 7, y + 1, tw, 13); ui_set_face(cr); cairo_fill(cr); mn_text(cr, t, x + 9, y - 1, tw + 10, 0, 0); }
}
/* a drop-down list inside the dialog: under its box, or over it when there is no room */
struct combo { struct rect r; int n, sel; const char **items; bool open; };
static void combo_draw(cairo_t *cr, struct combo *c, bool en) {
	ui_combo_frame(cr, c->r.x, c->r.y, c->r.w, c->r.h, en, en && inr(c->r, dpx, dpy), c->open);
	double g = en ? 0 : 0.55; ui_text(cr, ui_font, c->sel >= 0 && c->sel < c->n ? c->items[c->sel] : "", c->r.x + 4, c->r.y + 3, c->r.w - 24, 0, g, g, g, 1, false);
}
static struct rect combo_list_r(struct combo *c) { double h = c->n * 15 + 2; return (struct rect){ c->r.x, c->r.y + c->r.h + h <= D.h ? c->r.y + c->r.h : c->r.y - h, c->r.w, h }; }
static void combo_list_draw(cairo_t *cr, struct combo *c) {
	if (!c->open) return;
	struct rect l = combo_list_r(c);
	col(cr, 0xffffff); cairo_rectangle(cr, l.x, l.y, l.w, l.h); cairo_fill(cr);
	for (int i = 0; i < c->n; i++) {
		bool hot = inr((struct rect){ l.x, l.y + 1 + i * 15, l.w, 15 }, dpx, dpy) || (!inr(l, dpx, dpy) && i == c->sel);
		if (hot) { col(cr, 0x3399ff); cairo_rectangle(cr, l.x + 1, l.y + 1 + i * 15, l.w - 2, 15); cairo_fill(cr); }
		ui_text(cr, ui_font, c->items[i], l.x + 4, l.y + i * 15, l.w - 8, 0, hot ? 1 : 0, hot ? 1 : 0, hot ? 1 : 0, 1, false);
	}
	col(cr, 0x646464); cairo_set_line_width(cr, 1); cairo_rectangle(cr, l.x + 0.5, l.y + 0.5, l.w - 1, l.h - 1); cairo_stroke(cr);
}
static bool combo_click(struct combo *c) {           /* true when the click was the combo's */
	if (c->open) { struct rect l = combo_list_r(c); if (inr(l, dpx, dpy)) c->sel = (int)((dpy - l.y - 1) / 15); if (c->sel >= c->n) c->sel = c->n - 1; c->open = false; return true; }
	if (inr(c->r, dpx, dpy)) { c->open = true; return true; }
	return false;
}

/* ----- Font ----- */
static PangoFontFamily **fams; static int n_fams; static char **fam_names;
static PangoFontFace **faces; static int n_faces; static char **face_names;
static char *size_names[16] = { "8", "9", "10", "11", "12", "14", "16", "18", "20", "22", "24", "26", "28", "36", "48", "72" };
static struct lst L_font, L_style, L_size; static struct combo C_script;
static const char *script_names[1] = { "Western" };
static int fam_cmp(const void *a, const void *b) { return g_utf8_collate(pango_font_family_get_name(*(PangoFontFamily *const *)a), pango_font_family_get_name(*(PangoFontFamily *const *)b)); }
static void font_faces(int fi) {
	g_free(faces); g_free(face_names); faces = NULL; face_names = NULL; n_faces = 0;
	if (fi < 0 || fi >= n_fams) return;
	pango_font_family_list_faces(fams[fi], &faces, &n_faces);
	face_names = g_new0(char *, n_faces + 1);
	for (int i = 0; i < n_faces; i++) face_names[i] = (char *)pango_font_face_get_face_name(faces[i]);
	L_style.items = face_names; L_style.n = n_faces; L_style.top = 0;
}
static int find_prefix(char **items, int n, const char *s) {
	if (!s[0]) return -1;
	char *k = g_utf8_casefold(s, -1); int best = -1;
	for (int i = 0; i < n && best < 0; i++) { char *x = g_utf8_casefold(items[i], -1); if (!strcmp(x, k)) best = i; g_free(x); }
	for (int i = 0; i < n && best < 0; i++) { char *x = g_utf8_casefold(items[i], -1); if (g_str_has_prefix(x, k)) best = i; g_free(x); }
	g_free(k); return best;
}
static void font_open(void) {
	if (!fams) {
		PangoFontMap *fm = pango_cairo_font_map_get_default();
		pango_font_map_list_families(fm, &fams, &n_fams);
		qsort(fams, n_fams, sizeof *fams, fam_cmp);
		fam_names = g_new0(char *, n_fams + 1);
		for (int i = 0; i < n_fams; i++) fam_names[i] = (char *)pango_font_family_get_name(fams[i]);
	}
	L_font = (struct lst){ { 11, 46, 148, 96 }, n_fams, -1, 0, 13, fam_names, true };
	L_style = (struct lst){ { 164, 46, 113, 96 }, 0, -1, 0, 13, NULL, true };
	L_size = (struct lst){ { 284, 46, 56, 96 }, 16, -1, 0, 13, size_names, true };
	C_script = (struct combo){ { 165, 256, 174, 21 }, 1, 0, script_names, false };
	const char *fam = pango_font_description_get_family(fdesc); char first[128]; snprintf(first, sizeof first, "%s", fam ? fam : "Lucida Console"); first[strcspn(first, ",")] = 0;
	L_font.sel = find_prefix(fam_names, n_fams, first); L_font.top = L_font.sel; lst_reveal(&L_font);   /* Vista shows the chosen font at the top */ field_set(&fx[0], L_font.sel >= 0 ? fam_names[L_font.sel] : first);
	font_faces(L_font.sel);
	PangoStyle st = pango_font_description_get_style(fdesc); PangoWeight wt = pango_font_description_get_weight(fdesc);
	for (int i = 0; i < n_faces; i++) { PangoFontDescription *d = pango_font_face_describe(faces[i]); if (pango_font_description_get_style(d) == st && pango_font_description_get_weight(d) == wt) L_style.sel = i; pango_font_description_free(d); }
	if (L_style.sel < 0 && n_faces) L_style.sel = 0;
	field_set(&fx[1], L_style.sel >= 0 ? face_names[L_style.sel] : "Regular");
	char sz[16]; snprintf(sz, sizeof sz, "%d", pango_font_description_get_size(fdesc) / PANGO_SCALE); field_set(&fx[2], sz);
	L_size.sel = -1; for (int i = 0; i < 16; i++) if (!strcmp(size_names[i], sz)) L_size.sel = i; L_size.top = L_size.sel; lst_reveal(&L_size);
	dfx = 0; dialog_open(W_FONT, 431, 319, "Font");
}
static PangoFontDescription *font_chosen(void) {
	PangoFontDescription *d = L_style.sel >= 0 && L_style.sel < n_faces ? pango_font_face_describe(faces[L_style.sel]) : pango_font_description_new();
	if (L_font.sel >= 0) pango_font_description_set_family(d, fam_names[L_font.sel]); else pango_font_description_set_family(d, fx[0].s);
	int sz = atoi(fx[2].s); if (sz < 1) sz = 10; if (sz > 400) sz = 400;
	pango_font_description_set_size(d, sz * PANGO_SCALE);
	return d;
}
static void paint_font(cairo_t *cr) {
	mn_text(cr, "&Font:", 11, 6, 100, 0, 0); mn_text(cr, "Font st&yle:", 164, 6, 100, 0, 0); mn_text(cr, "&Size:", 284, 6, 60, 0, 0);
	fx[0].r = (struct rect){ 11, 26, 148, 21 }; fx[1].r = (struct rect){ 164, 26, 113, 21 }; fx[2].r = (struct rect){ 284, 26, 56, 21 };
	for (int i = 0; i < 3; i++) field_draw(cr, &fx[i], dfx == i);
	lst_draw(cr, &L_font, true); lst_draw(cr, &L_style, false); lst_draw(cr, &L_size, false);
	d_button(cr, 0, (struct rect){ 348, 27, 66, 21 }, "OK", true, true);
	d_button(cr, 1, (struct rect){ 348, 54, 66, 21 }, "Cancel", true, false);
	group(cr, 165, 157, 174, 70, "Sample", false);
	cairo_set_line_width(cr, 1); col(cr, 0xa0a0a0); cairo_move_to(cr, 177.5, 216); cairo_line_to(cr, 177.5, 180.5); cairo_line_to(cr, 326, 180.5); cairo_stroke(cr);
	col(cr, 0xffffff); cairo_move_to(cr, 178, 216.5); cairo_line_to(cr, 326.5, 216.5); cairo_line_to(cr, 326.5, 181); cairo_stroke(cr);
	PangoFontDescription *d = font_chosen(); PangoLayout *ly = pango_cairo_create_layout(cr); pango_layout_set_font_description(ly, d); pango_layout_set_text(ly, "AaBbYyZz", -1);
	int tw, th; pango_layout_get_pixel_size(ly, &tw, &th);
	cairo_save(cr); cairo_rectangle(cr, 179, 182, 146, 33); cairo_clip(cr); col(cr, 0x000000); cairo_move_to(cr, 178 + (149 - tw) / 2.0, 181 + (36 - th) / 2.0); pango_cairo_show_layout(cr, ly); cairo_restore(cr);
	g_object_unref(ly); pango_font_description_free(d);
	mn_text(cr, "Sc&ript:", 165, 238, 100, 0, 0);
	combo_draw(cr, &C_script, true); combo_list_draw(cr, &C_script);
}
static void font_apply(void) {
	PangoFontDescription *d = font_chosen(); char *s = pango_font_description_to_string(d);
	snprintf(fontname, sizeof fontname, "%s", s); g_free(s); pango_font_description_free(d);
	font_setup(); build_rows(); caret_into_view(); cfg_save(); M.dirty = true;
}

/* ----- Page Setup ----- */
static const char *paper_names[7] = { "Letter", "Legal", "A3", "A4", "A5", "B5 (JIS)", "Executive" };
static const double paper_mm[7][2] = { { 215.9, 279.4 }, { 215.9, 355.6 }, { 297, 420 }, { 210, 297 }, { 148, 210 }, { 182, 257 }, { 184.15, 266.7 } };
static const char *source_names[1] = { "Automatically Select" };
static struct combo C_paper, C_source; static int ps_land;
static int default_paper(void) { const char *l = getenv("LC_PAPER"); if (!l || !*l) l = getenv("LANG"); return l && (!strncmp(l, "en_US", 5) || !strncmp(l, "en_CA", 5) || !strncmp(l, "es_MX", 5)) ? 0 : 3; }
static void pagesetup_open(void) {
	if (paper_idx < 0 || paper_idx > 6) paper_idx = default_paper();
	C_paper = (struct combo){ { 96, 37, 239, 21 }, 7, paper_idx, paper_names, false };
	C_source = (struct combo){ { 96, 68, 239, 21 }, 1, 0, source_names, false };
	ps_land = landscape;
	char b[16]; snprintf(b, sizeof b, "%d", m_left); field_set(&fx[0], b); snprintf(b, sizeof b, "%d", m_right); field_set(&fx[1], b);
	snprintf(b, sizeof b, "%d", m_top); field_set(&fx[2], b); snprintf(b, sizeof b, "%d", m_bottom); field_set(&fx[3], b);
	field_set(&fx[4], header_fmt); field_set(&fx[5], footer_fmt);
	dfx = -1; dialog_open(W_PAGESETUP, 534, 319, "Page Setup");
}
static struct rect r_portrait, r_landscape;
static void paint_pagesetup(cairo_t *cr) {
	group(cr, 12, 12, 335, 91, "Paper", true);
	mn_text(cr, "Si&ze:", 24, 40, 60, 0, 0); mn_text(cr, "&Source:", 24, 71, 60, 0, 0);
	group(cr, 12, 111, 96, 91, "Orientation", true);
	r_portrait = (struct rect){ 28, 138, 74, 17 }; r_landscape = (struct rect){ 28, 172, 78, 17 };
	ui_radio(cr, 30, 141, !ps_land, true, inr(r_portrait, dpx, dpy), false); mn_text(cr, "P&ortrait", 47, 138, 60, 0, 0);
	ui_radio(cr, 30, 175, ps_land, true, inr(r_landscape, dpx, dpy), false); mn_text(cr, "L&andscape", 47, 172, 60, 0, 0);
	group(cr, 120, 111, 227, 91, "Margins (millimeters)", true);
	static const char *ml[4] = { "&Left:", "&Right:", "&Top:", "&Bottom:" };
	static const double mx[4] = { 132, 246, 132, 246 }, fxx[4] = { 182, 294, 182, 294 }, my[4] = { 136, 136, 170, 170 };
	for (int i = 0; i < 4; i++) { mn_text(cr, ml[i], mx[i], my[i] + 2, 50, 0, 0); fx[i].r = (struct rect){ fxx[i], my[i] - 3, 39, 20 }; field_draw(cr, &fx[i], dfx == i); }
	mn_text(cr, "&Header:", 12, 220, 70, 0, 0); fx[4].r = (struct rect){ 85, 218, 260, 20 }; field_draw(cr, &fx[4], dfx == 4);
	mn_text(cr, "&Footer:", 12, 251, 70, 0, 0); fx[5].r = (struct rect){ 85, 249, 260, 20 }; field_draw(cr, &fx[5], dfx == 5);
	group(cr, 360, 12, 162, 257, "Preview", false);
	/* the page, to scale, with its margins dashed and a few lines of text */
	int pi = C_paper.sel < 0 ? 3 : C_paper.sel; double pw = paper_mm[pi][ps_land], ph = paper_mm[pi][!ps_land];
	double sc = fmin(88 / pw, 120 / ph), w = pw * sc, h = ph * sc, x = 436 - w / 2, y = 128 - h / 2;   /* as small as the VM draws it */
	col(cr, 0x808080); cairo_rectangle(cr, x + 6, y + 6, w, h); cairo_fill(cr);
	col(cr, 0xffffff); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); col(cr, 0x000000); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_stroke(cr);
	double l = atof(fx[0].s) * sc, r = atof(fx[1].s) * sc, t = atof(fx[2].s) * sc, b = atof(fx[3].s) * sc;
	double dash[1] = { 2 }; cairo_set_dash(cr, dash, 1, 0); col(cr, 0x606060);
	cairo_rectangle(cr, floor(x + l) + 0.5, floor(y + t) + 0.5, fmax(2, w - l - r), fmax(2, h - t - b)); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0);
	col(cr, 0x404040);
	for (double ly = y + t + 3; ly < y + h - b - 3; ly += 3.5) { double lw = (w - l - r - 6) * (0.45 + 0.5 * fabs(sin(ly * 1.7))); cairo_rectangle(cr, x + l + 3, ly, fmax(1, lw), 1); }
	cairo_fill(cr);
	d_button(cr, 0, (struct rect){ 367, 284, 73, 21 }, "OK", true, true);
	d_button(cr, 1, (struct rect){ 448, 284, 73, 21 }, "Cancel", true, false);
	combo_draw(cr, &C_paper, true); combo_draw(cr, &C_source, true);
	combo_list_draw(cr, &C_paper); combo_list_draw(cr, &C_source);
}
static void pagesetup_apply(void) {
	paper_idx = C_paper.sel; landscape = ps_land;
	m_left = atoi(fx[0].s); m_right = atoi(fx[1].s); m_top = atoi(fx[2].s); m_bottom = atoi(fx[3].s);
	snprintf(header_fmt, sizeof header_fmt, "%s", fx[4].s); snprintf(footer_fmt, sizeof footer_fmt, "%s", fx[5].s);
	cfg_save();
}

/* ----- Print: the printers CUPS knows (lpstat), and Wayhorn's own "Print to PDF" ----- */
struct printer { char name[128], status[64], location[128], comment[128]; bool def; };
static struct printer prs[16]; static int n_prs; static char *pr_names[17];
static struct lst L_pr; static int pr_range, pr_copies = 1; static bool pr_tofile, pr_collate = true;
static struct rect r_tofile, r_all, r_selection, r_pages, r_collate, r_cup, r_cdown;
static void printers_load(void) {
	n_prs = 0; char def[128] = "", line[512];
	FILE *p = popen("LC_ALL=C lpstat -d 2>/dev/null", "r");
	if (p) { while (fgets(line, sizeof line, p)) if (sscanf(line, "system default destination: %127s", def) == 1) {} pclose(p); }
	p = popen("LC_ALL=C lpstat -l -p 2>/dev/null", "r");
	while (p && fgets(line, sizeof line, p) && n_prs < 15) {
		char name[128], st[64];
		if (sscanf(line, "printer %127s is %63s", name, st) == 2 || sscanf(line, "printer %127s now %63s", name, st) == 2) {
			struct printer *q = &prs[n_prs++]; memset(q, 0, sizeof *q);
			snprintf(q->name, sizeof q->name, "%s", name); st[strcspn(st, ".")] = 0;
			snprintf(q->status, sizeof q->status, "%s", !strcmp(st, "idle") ? "Ready" : !strcmp(st, "printing") ? "Printing" : strstr(line, "disabled") ? "Offline" : st);
			q->def = !strcmp(name, def);
		} else if (n_prs) {
			char *v;
			if ((v = strstr(line, "Location:"))) { v += 9; while (*v == ' ') v++; v[strcspn(v, "\n")] = 0; snprintf(prs[n_prs - 1].location, sizeof prs[0].location, "%s", v); }
			else if ((v = strstr(line, "Description:"))) { v += 12; while (*v == ' ') v++; v[strcspn(v, "\n")] = 0; snprintf(prs[n_prs - 1].comment, sizeof prs[0].comment, "%s", v); }
		}
	}
	if (p) pclose(p);
	struct printer *q = &prs[n_prs++]; memset(q, 0, sizeof *q);
	snprintf(q->name, sizeof q->name, "Print to PDF"); snprintf(q->status, sizeof q->status, "Ready"); snprintf(q->comment, sizeof q->comment, "Saves the pages as a PDF file");
	for (int i = 0; i < n_prs; i++) pr_names[i] = prs[i].name;
}
static void print_open(void) {
	printers_load();
	L_pr = (struct lst){ { 31, 58, 260, 70 }, n_prs, 0, 0, 16, pr_names, false };
	for (int i = 0; i < n_prs; i++) if (prs[i].def) L_pr.sel = i;
	for (int i = 0; i < n_prs; i++) if (printer_last[0] && !strcmp(prs[i].name, printer_last)) L_pr.sel = i;
	pr_range = 0; pr_copies = 1; pr_tofile = false;
	field_set(&fx[0], ""); char b[8]; snprintf(b, sizeof b, "%d", pr_copies); field_set(&fx[1], b);
	dfx = -1; dialog_open(W_PRINT, 458, 391, "Print");
}
static cairo_surface_t *printer_icon(void) {
	static cairo_surface_t *c; if (!c) { char p[700]; snprintf(p, sizeof p, "%s/explorer/printer_16.png", ui_assets_dir()); c = cairo_image_surface_create_from_png(p); }
	return cairo_surface_status(c) == CAIRO_STATUS_SUCCESS ? c : NULL;
}
static void page_stack(cairo_t *cr, double x, double y, const char *a, const char *b) {   /* the Collate picture: two sheets, the second behind */
	for (int k = 1; k >= 0; k--) {
		double px0 = x + k * 10, py0 = y - k * 6;
		col(cr, 0xffffff); cairo_rectangle(cr, px0, py0, 17, 21); cairo_fill(cr);
		col(cr, 0x808080); cairo_set_line_width(cr, 1); cairo_rectangle(cr, px0 + 0.5, py0 + 0.5, 16, 20); cairo_stroke(cr);
		ui_text(cr, "Segoe UI 11", k ? b : a, px0 + 5, py0 + 3, 14, 0, 0, 0, 0, 1, false);
	}
}
static void paint_print(cairo_t *cr) {
	/* the General tab and its page */
	double tw = ui_text_width(ui_font, "General") + 14;
	col(cr, 0xffffff); cairo_rectangle(cr, 6, 27, 444, 327); cairo_fill(cr);
	cairo_set_line_width(cr, 1); col(cr, 0x898c95); cairo_rectangle(cr, 6.5, 27.5, 443, 326); cairo_stroke(cr);
	col(cr, 0xffffff); cairo_rectangle(cr, 5, 5, tw, 23); cairo_fill(cr); col(cr, 0x898c95); cairo_move_to(cr, 5.5, 28); cairo_line_to(cr, 5.5, 5.5); cairo_line_to(cr, 5.5 + tw, 5.5); cairo_line_to(cr, 5.5 + tw, 28); cairo_stroke(cr);
	ui_text(cr, ui_font, "General", 12, 8, tw, 0, 0, 0, 0, 1, false);
	group(cr, 21, 39, 417, 169, "Select Printer", true);
	/* the printers: an icon and a name a row, the chosen one in Vista's list selection */
	cairo_surface_t *ic = printer_icon();
	for (int i = 0; i < n_prs; i++) {
		double y = L_pr.r.y + i * 16; bool sel = i == L_pr.sel, hot = inr((struct rect){ L_pr.r.x, y, L_pr.r.w, 16 }, dpx, dpy);
		double w = ui_text_width(ui_font, prs[i].name) + 26;
		if (sel || hot) ui_glass_hover(cr, L_pr.r.x, y, fmin(w, L_pr.r.w), 16, 2, sel ? 1 : 0);
		if (ic) { cairo_set_source_surface(cr, ic, L_pr.r.x + 3, y); cairo_paint(cr); }
		if (prs[i].def) { col(cr, 0x2a9d2a); cairo_set_line_width(cr, 1.6); cairo_move_to(cr, L_pr.r.x + 4, y + 12); cairo_line_to(cr, L_pr.r.x + 7, y + 15); cairo_line_to(cr, L_pr.r.x + 12, y + 9); cairo_stroke(cr); }
		ui_text(cr, ui_font, prs[i].name, L_pr.r.x + 22, y, L_pr.r.w - 24, 0, 0, 0, 0, 1, false);
	}
	struct printer *q = L_pr.sel >= 0 ? &prs[L_pr.sel] : NULL;
	ui_text(cr, ui_font, "Status:", 31, 153, 60, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, q ? q->status : "", 89, 153, 180, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Location:", 31, 169, 60, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, q ? q->location : "", 89, 169, 180, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Comment:", 31, 188, 60, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, q ? q->comment : "", 89, 188, 260, 0, 0, 0, 0, 1, false);
	bool pdf = q && !strcmp(q->name, "Print to PDF");
	r_tofile = (struct rect){ 275, 152, 76, 17 };
	ui_checkbox(cr, 277, 155, pr_tofile, !pdf, !pdf && inr(r_tofile, dpx, dpy), false); { double g = pdf ? 0.55 : 0; mn_text(cr, "Print to fi&le", 293, 152, 70, 0, g); }
	static int scp = -1; if (scp < 0) { char *x = g_find_program_in_path("system-config-printer"); scp = x != NULL; g_free(x); }
	d_button(cr, 2, (struct rect){ 353, 151, 73, 21 }, "P&references", scp && !pdf, false);
	d_button(cr, 3, (struct rect){ 353, 181, 73, 21 }, "Fin&d Printer...", false, false);
	group(cr, 21, 220, 223, 119, "Page Range", true);
	r_all = (struct rect){ 36, 240, 60, 17 }; r_selection = (struct rect){ 36, 262, 70, 17 }; r_pages = (struct rect){ 36, 284, 60, 17 };
	ui_radio(cr, 38, 243, pr_range == 0, true, inr(r_all, dpx, dpy), false); mn_text(cr, "A&ll", 54, 240, 40, 0, 0);
	ui_radio(cr, 38, 265, pr_range == 1, has_sel(), has_sel() && inr(r_selection, dpx, dpy), false); mn_text(cr, "Selec&tion", 54, 262, 60, 0, has_sel() ? 0 : 0.55);
	ui_radio(cr, 113, 265, false, false, false, false); mn_text(cr, "Current Pa&ge", 129, 262, 90, 0, 0.55);
	ui_radio(cr, 38, 287, pr_range == 2, true, inr(r_pages, dpx, dpy), false); mn_text(cr, "Pa&ges:", 54, 284, 50, 0, 0);
	fx[0].r = (struct rect){ 108, 281, 129, 20 }; field_draw(cr, &fx[0], dfx == 0);
	group(cr, 260, 220, 177, 119, NULL, true);
	mn_text(cr, "Number of &copies:", 267, 242, 120, 0, 0);
	fx[1].r = (struct rect){ 366, 239, 49, 20 }; field_draw(cr, &fx[1], dfx == 1);
	r_cup = (struct rect){ 398, 240, 16, 9 }; r_cdown = (struct rect){ 398, 249, 16, 9 };   /* the spin buttons sit inside the box, as Vista's */
	for (int b = 0; b < 2; b++) { struct rect r = b ? r_cdown : r_cup; bool hot = inr(r, dpx, dpy); ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(true, hot, hot && dbtn_down, false));
		cairo_new_path(cr); col(cr, 0x3c3c3c); double cx = r.x + 8.5, cy = r.y + 5; if (!b) { cairo_move_to(cr, cx - 3, cy + 1.5); cairo_line_to(cr, cx, cy - 1.5); cairo_line_to(cr, cx + 3, cy + 1.5); } else { cairo_move_to(cr, cx - 3, cy - 1.5); cairo_line_to(cr, cx, cy + 1.5); cairo_line_to(cr, cx + 3, cy - 1.5); } cairo_close_path(cr); cairo_fill(cr); }
	bool coll_en = atoi(fx[1].s) > 1;
	r_collate = (struct rect){ 268, 283, 60, 17 };
	ui_checkbox(cr, 270, 286, pr_collate && coll_en, coll_en, coll_en && inr(r_collate, dpx, dpy), false); mn_text(cr, "C&ollate", 286, 283, 50, 0, coll_en ? 0 : 0.55);
	if (pr_collate && coll_en) { page_stack(cr, 332, 296, "1", "2"); page_stack(cr, 368, 296, "1", "2"); page_stack(cr, 404, 296, "1", "2"); }
	else { page_stack(cr, 332, 296, "1", "1"); page_stack(cr, 368, 296, "2", "2"); page_stack(cr, 404, 296, "3", "3"); }
	d_button(cr, 0, (struct rect){ 216, 362, 73, 21 }, "&Print", L_pr.sel >= 0, true);
	d_button(cr, 1, (struct rect){ 297, 362, 73, 21 }, "Cancel", true, false);
	d_button(cr, 4, (struct rect){ 378, 362, 73, 21 }, "&Apply", false, false);
}
/* the header and footer codes of Notepad: &f the file name, &p the page, &d the date, &t the time, &l &c &r the alignment, && an & */
static void hf_expand(const char *fmt, int page, char out[3][256]) {
	out[0][0] = out[1][0] = out[2][0] = 0; int al = 1;
	const char *base = path[0] ? strrchr(path, '/') : NULL; const char *name = path[0] ? (base ? base + 1 : path) : "Untitled";
	char t[64]; time_t now = time(NULL);
	for (const char *c = fmt; *c; c++) {
		char add[300] = "";
		if (*c == '&' && c[1]) {
			c++;
			switch (g_ascii_tolower(*c)) {
			case 'f': snprintf(add, sizeof add, "%s", name); break;
			case 'p': snprintf(add, sizeof add, "%d", page); break;
			case 'd': strftime(t, sizeof t, "%x", localtime(&now)); snprintf(add, sizeof add, "%s", t); break;
			case 't': strftime(t, sizeof t, "%X", localtime(&now)); snprintf(add, sizeof add, "%s", t); break;
			case 'l': al = 0; break; case 'c': al = 1; break; case 'r': al = 2; break;
			case '&': snprintf(add, sizeof add, "&"); break;
			}
		} else { add[0] = *c; add[1] = 0; }
		size_t l = strlen(out[al]); snprintf(out[al] + l, 256 - l, "%s", add);
	}
}
static int print_pdf(const char *file, int from, int to) {   /* the pages, as Notepad lays them out; returns how many */
	int pi = paper_idx < 0 || paper_idx > 6 ? default_paper() : paper_idx;
	double pw = paper_mm[pi][landscape] / 25.4 * 72, ph = paper_mm[pi][!landscape] / 25.4 * 72, mm = 72 / 25.4;
	cairo_surface_t *s = cairo_pdf_surface_create(file, pw, ph); cairo_t *cr = cairo_create(s);
	double x0 = m_left * mm, x1 = pw - m_right * mm, y0 = m_top * mm, y1 = ph - m_bottom * mm;
	if (x1 - x0 < 72) x1 = x0 + 72;
	PangoFontDescription *fd = pango_font_description_copy(fdesc);
	const char *txt = T; size_t n = TN;
	if (pr_range == 1 && has_sel()) { txt = T + sel_a(); n = sel_b() - sel_a(); }
	PangoLayout *ly = pango_cairo_create_layout(cr); pango_layout_set_font_description(ly, fd);
	pango_layout_set_width(ly, (int)((x1 - x0) * PANGO_SCALE)); pango_layout_set_wrap(ly, PANGO_WRAP_WORD_CHAR);
	pango_layout_set_text(ly, txt, (int)n);
	PangoLayout *hl = pango_cairo_create_layout(cr); pango_layout_set_font_description(hl, fd);
	int page = 1, printed = 0; double y = y0; bool started = false;
	PangoLayoutIter *it = pango_layout_get_iter(ly);
	do {
		PangoRectangle lr; pango_layout_iter_get_line_extents(it, NULL, &lr);
		double lh = lr.height / (double)PANGO_SCALE;
		if (started && y + lh > y1) {
			if (page >= from && page <= to) {
				char hf[3][256]; for (int k = 0; k < 2; k++) { hf_expand(k ? footer_fmt : header_fmt, page, hf); for (int a = 0; a < 3; a++) if (hf[a][0]) {
					pango_layout_set_text(hl, hf[a], -1); int w, h; pango_layout_get_size(hl, &w, &h); double tx = a == 0 ? x0 : a == 2 ? x1 - w / (double)PANGO_SCALE : (x0 + x1 - w / (double)PANGO_SCALE) / 2;
					cairo_move_to(cr, tx, k ? ph - m_bottom * mm / 2 - h / 2.0 / PANGO_SCALE : m_top * mm / 2 - h / 2.0 / PANGO_SCALE); pango_cairo_show_layout(cr, hl); } }
				cairo_show_page(cr); printed++;
			}
			page++; y = y0;
		}
		started = true;
		if (page >= from && page <= to) {
			PangoLayoutLine *line = pango_layout_iter_get_line_readonly(it);
			int base = pango_layout_iter_get_baseline(it);
			cairo_set_source_rgb(cr, 0, 0, 0); cairo_move_to(cr, x0 + lr.x / (double)PANGO_SCALE, y + (base - lr.y) / (double)PANGO_SCALE);
			pango_cairo_show_layout_line(cr, line);
		}
		y += lh;
	} while (pango_layout_iter_next_line(it));
	pango_layout_iter_free(it);
	if (page >= from && page <= to) {
		char hf[3][256]; for (int k = 0; k < 2; k++) { hf_expand(k ? footer_fmt : header_fmt, page, hf); for (int a = 0; a < 3; a++) if (hf[a][0]) {
			pango_layout_set_text(hl, hf[a], -1); int w, h; pango_layout_get_size(hl, &w, &h); double tx = a == 0 ? x0 : a == 2 ? x1 - w / (double)PANGO_SCALE : (x0 + x1 - w / (double)PANGO_SCALE) / 2;
			cairo_move_to(cr, tx, k ? ph - m_bottom * mm / 2 - h / 2.0 / PANGO_SCALE : m_top * mm / 2 - h / 2.0 / PANGO_SCALE); pango_cairo_show_layout(cr, hl); } }
		cairo_show_page(cr); printed++;
	}
	g_object_unref(hl); g_object_unref(ly); pango_font_description_free(fd);
	cairo_destroy(cr); cairo_surface_finish(s); cairo_surface_destroy(s);
	return printed;
}
static char print_tmp[600];
static void print_go(void) {
	struct printer *q = L_pr.sel >= 0 ? &prs[L_pr.sel] : NULL; if (!q) return;
	pr_copies = atoi(fx[1].s); if (pr_copies < 1) pr_copies = 1; if (pr_copies > 999) pr_copies = 999;
	pr_from = 1; pr_to = 1 << 30;
	if (pr_range == 2) { int a = 0, b = 0; if (sscanf(fx[0].s, "%d-%d", &a, &b) == 2) { pr_from = a; pr_to = b; } else if (sscanf(fx[0].s, "%d", &a) == 1) pr_from = pr_to = a; if (pr_from < 1 || pr_to < pr_from) { message(1, "Enter a page number or a page range, for example 2-5.", "Print"); return; } }
	snprintf(printer_last, sizeof printer_last, "%s", q->name); cfg_save();
	bool pdf = !strcmp(q->name, "Print to PDF");
	dialog_close();
	if (pdf || pr_tofile) {                         /* a file: where it goes is asked first */
		if (chooser_pid) return;
		int fds[2]; if (pipe2(fds, O_CLOEXEC) < 0) return;
		char name[512]; const char *b = path[0] ? strrchr(path, '/') : NULL; snprintf(name, sizeof name, "%s", path[0] ? (b ? b + 1 : path) : "Untitled"); char *dot = strrchr(name, '.'); if (dot) *dot = 0; strncat(name, ".pdf", sizeof name - strlen(name) - 1);
		pid_t p = fork();
		if (p == 0) { dup2(fds[1], 1); execlp("wayhorn-explorer", "wayhorn-explorer", "--save", "--title", "Save the Printer Output As", "--name", name, g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS) ? g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS) : g_get_home_dir(), (char *)NULL); _exit(127); }
		close(fds[1]); if (p < 0) { close(fds[0]); return; }
		chooser_pid = p; chooser_fd = fds[0]; chooser_for = A_PRINT; chooser_out = g_string_new(NULL);
		return;
	}
	snprintf(print_tmp, sizeof print_tmp, "%s/wayhorn-notepad-%d.pdf", g_get_tmp_dir(), (int)getpid());
	int pages = print_pdf(print_tmp, pr_from, pr_to);
	if (!pages) { unlink(print_tmp); message(1, "There is nothing to print in that page range.", "Print"); return; }
	char *qn = g_shell_quote(q->name), *qf = g_shell_quote(print_tmp), *title = g_shell_quote(path[0] ? path : "Untitled");
	char cmd[2000]; snprintf(cmd, sizeof cmd, "lp -d %s -n %d %s -t %s %s >/dev/null 2>&1; rm -f %s", qn, pr_copies, pr_copies > 1 && pr_collate ? "-o collate=true" : "", title, qf, qf);
	spawn(cmd);
	g_free(qn); g_free(qf); g_free(title);
}

/* ----- the three, wired in ----- */
static void more_open(int a) {
	if (a == A_FONT) font_open();
	else if (a == A_PAGESETUP) pagesetup_open();
	else if (a == A_PRINT) print_open();
}
static void paint_more(cairo_t *cr) {
	if (D.kind == W_FONT) paint_font(cr);
	else if (D.kind == W_PAGESETUP) paint_pagesetup(cr);
	else if (D.kind == W_PRINT) paint_print(cr);
}
static void more_activate(int i) {
	if (D.kind == W_FONT) { if (i == 0) { font_apply(); } dialog_close(); }
	else if (D.kind == W_PAGESETUP) { if (i == 0) pagesetup_apply(); dialog_close(); }
	else if (D.kind == W_PRINT) { if (i == 0) print_go(); else if (i == 1) dialog_close(); else if (i == 2) spawn("system-config-printer >/dev/null 2>&1"); }
}
static void more_click(void) {
	for (int i = 0; i < n_dbtn; i++) if (inr(dbtn[i], dpx, dpy)) {
		if (D.kind == W_PRINT && (i == 3 || i == 4)) return;   /* Find Printer, Apply: nothing to do here */
		more_activate(i); return;
	}
	for (int i = 0; i < 8; i++) if (fx[i].r.w > 0 && inr(fx[i].r, dpx, dpy)) {
		if (D.kind == W_FONT && i >= 3) break;
		if (D.kind == W_PAGESETUP && i >= 6) break;
		if (D.kind == W_PRINT && i >= 2) break;
		dfx = i; if (D.kind == W_PRINT && i == 0) pr_range = 2; D.dirty = true; return;
	}
	if (D.kind == W_FONT) {
		if (combo_click(&C_script)) { D.dirty = true; return; }
		int k;
		if ((k = lst_click(&L_font, dpx, dpy)) >= 0) { field_set(&fx[0], fam_names[k]); font_faces(k); L_style.sel = find_prefix(face_names, n_faces, fx[1].s); if (L_style.sel < 0 && n_faces) L_style.sel = 0; if (L_style.sel >= 0) field_set(&fx[1], face_names[L_style.sel]); }
		else if ((k = lst_click(&L_style, dpx, dpy)) >= 0) field_set(&fx[1], face_names[k]);
		else if ((k = lst_click(&L_size, dpx, dpy)) >= 0) field_set(&fx[2], size_names[k]);
	} else if (D.kind == W_PAGESETUP) {
		if (combo_click(&C_paper) || combo_click(&C_source)) { D.dirty = true; return; }
		if (inr(r_portrait, dpx, dpy)) ps_land = 0; else if (inr(r_landscape, dpx, dpy)) ps_land = 1;
	} else if (D.kind == W_PRINT) {
		for (int i = 0; i < n_prs; i++) if (inr((struct rect){ L_pr.r.x, L_pr.r.y + i * 16, L_pr.r.w, 16 }, dpx, dpy)) L_pr.sel = i;
		bool pdf = L_pr.sel >= 0 && !strcmp(prs[L_pr.sel].name, "Print to PDF");
		if (!pdf && inr(r_tofile, dpx, dpy)) pr_tofile = !pr_tofile;
		if (inr(r_all, dpx, dpy)) pr_range = 0; else if (has_sel() && inr(r_selection, dpx, dpy)) pr_range = 1; else if (inr(r_pages, dpx, dpy)) { pr_range = 2; dfx = 0; }
		if (atoi(fx[1].s) > 1 && inr(r_collate, dpx, dpy)) pr_collate = !pr_collate;
		if (inr(r_cup, dpx, dpy) || inr(r_cdown, dpx, dpy)) { int c = atoi(fx[1].s) + (inr(r_cup, dpx, dpy) ? 1 : -1); if (c < 1) c = 1; if (c > 999) c = 999; char b[8]; snprintf(b, sizeof b, "%d", c); field_set(&fx[1], b); }
	}
	D.dirty = true;
}
static void more_key(unsigned int sym, const char *u) {
	bool ctrl = mod(XKB_MOD_NAME_CTRL), shift = mod(XKB_MOD_NAME_SHIFT);
	if (sym == XKB_KEY_Tab) { int n = D.kind == W_FONT ? 3 : D.kind == W_PAGESETUP ? 6 : 2; dfx = (dfx + (shift ? n - 1 : 1) + n) % n; return; }
	if (D.kind == W_FONT && (sym == XKB_KEY_Up || sym == XKB_KEY_Down) && dfx >= 0) {   /* the arrows walk the list under the box */
		struct lst *l = dfx == 0 ? &L_font : dfx == 1 ? &L_style : &L_size;
		l->sel += sym == XKB_KEY_Down ? 1 : -1; if (l->sel < 0) l->sel = 0; if (l->sel >= l->n) l->sel = l->n - 1; lst_reveal(l);
		if (l->sel >= 0) { field_set(&fx[dfx], l->items[l->sel]); if (l == &L_font) { font_faces(l->sel); if (n_faces) { L_style.sel = 0; field_set(&fx[1], face_names[0]); } } }
		return;
	}
	if (dfx < 0) return;
	if (D.kind == W_PRINT && dfx == 1 && u[0] && !g_ascii_isdigit(u[0]) && (unsigned char)u[0] >= 0x20) return;
	if (D.kind == W_PAGESETUP && dfx < 4 && u[0] && !g_ascii_isdigit(u[0]) && u[0] != '.' && (unsigned char)u[0] >= 0x20) return;
	field_key(&fx[dfx], sym, u, ctrl, shift);
	if (D.kind == W_FONT) {                         /* typing in a box picks the first item that starts so */
		struct lst *l = dfx == 0 ? &L_font : dfx == 1 ? &L_style : &L_size;
		int k = find_prefix(l->items, l->n, fx[dfx].s); if (k >= 0) { l->sel = k; lst_reveal(l); if (l == &L_font) font_faces(k); }
	}
}
static void more_wheel(double dv) {
	struct lst *ls3[3] = { &L_font, &L_style, &L_size };
	if (D.kind == W_FONT) for (int i = 0; i < 3; i++) if (inr(ls3[i]->r, dpx, dpy)) { ls3[i]->top += dv > 0 ? 3 : -3; if (ls3[i]->top < 0) ls3[i]->top = 0; D.dirty = true; }
}

/* ---------- the main window ---------- */

static double px = -1, py = -1; static bool lbtn; static int drag;   /* drag: 1 selecting, 2 the vertical thumb, 3 the horizontal one */
static double drag_from, drag_scroll;
static bool caret_on = true; static long caret_t;
static struct rect vthumb, hthumb;
static void paint_main(void) {
	if (!M.configured) return;
	cairo_surface_t *cs; struct buf *bf; cairo_t *cr = begin_paint(&M, &cs, &bf); if (!cr) return;
	ui_set_face(cr); cairo_paint(cr);
	/* the menu bar */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, MB_H - 1);
	if (ui_dark()) { cairo_pattern_add_color_stop_rgb(g, 0, 0.17, 0.17, 0.18); cairo_pattern_add_color_stop_rgb(g, 1, 0.10, 0.10, 0.12); }   /* dark: a black menu bar */
	else { cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, 225 / 255.0, 230 / 255.0, 246 / 255.0); }
	cairo_rectangle(cr, 0, 0, M.w, MB_H - 1); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	col(cr, 0xb6bccc); cairo_rectangle(cr, 0, MB_H - 1, M.w, 1); cairo_fill(cr);
	double mx = 3;
	for (int i = 0; i < 5; i++) {
		char pl[32]; int tw = ui_text_width(ui_font, ui_strip_mn(menu_names[i], pl, sizeof pl));
		menu_title_r[i] = (struct rect){ mx, 1, tw + 12, MB_H - 3 };
		if (open_menu == i || (hot_title == i && !pop_open())) ui_glass_hover(cr, mx, 1, tw + 12, MB_H - 3, 2, open_menu == i ? 1 : 0);
		mn_text(cr, menu_names[i], mx + 6, 1, tw + 4, 0, 0);
		mx += tw + 12;
	}
	/* the edit box */
	struct rect e = edit_rect(), tr = text_rect();
	col(cr, 0x3d7bad); cairo_rectangle(cr, e.x, e.y, e.w, 1); cairo_fill(cr);
	col(cr, 0xb5cfe7); cairo_rectangle(cr, e.x, e.y + 1, 1, e.h - 1); cairo_rectangle(cr, e.x + e.w - 1, e.y + 1, 1, e.h - 1); cairo_fill(cr);
	col(cr, 0xb7d9ed); cairo_rectangle(cr, e.x, e.y + e.h - 1, e.w, 1); cairo_fill(cr);
	col(cr, 0xffffff); cairo_rectangle(cr, e.x + 1, e.y + 1, e.w - 2, e.h - 2); cairo_fill(cr);
	cairo_save(cr); cairo_rectangle(cr, tr.x, tr.y, tr.w, tr.h); cairo_clip(cr);
	size_t first = (size_t)yscroll, sa = sel_a(), sb = sel_b();
	for (size_t r = first; r < nvr && r < first + (size_t)vis_rows() + 1; r++) {
		double y = tr.y + (double)(r - first) * line_h, x0 = tr.x + 1 - xscroll;
		size_t a = vr[r].a, b = vr[r].b;
		PangoLayout *ly = mk_layout(cr, T + a, (int)(b - a));
		bool rowsel = sb > a && sa <= b && has_sel();
		if (rowsel) {
			size_t s0 = sa > a ? sa : a, s1 = sb < b ? sb : b;
			PangoRectangle p0, p1; pango_layout_index_to_pos(ly, (int)(s0 - a), &p0); pango_layout_index_to_pos(ly, (int)(s1 - a), &p1);
			double xa = x0 + p0.x / (double)PANGO_SCALE, xb = x0 + p1.x / (double)PANGO_SCALE;
			if (sb > b && b < TN && T[b] == '\n') xb += char_w / 2.0;   /* the line break selected too */
			col(cr, 0x3399ff); cairo_rectangle(cr, xa, y, xb - xa, line_h); cairo_fill(cr);
		}
		col(cr, 0x000000); cairo_move_to(cr, x0, y); pango_cairo_show_layout(cr, ly);
		if (rowsel) {                               /* the selected text in white */
			size_t s0 = sa > a ? sa : a, s1 = sb < b ? sb : b;
			PangoRectangle p0, p1; pango_layout_index_to_pos(ly, (int)(s0 - a), &p0); pango_layout_index_to_pos(ly, (int)(s1 - a), &p1);
			cairo_save(cr); cairo_rectangle(cr, x0 + p0.x / (double)PANGO_SCALE, y, (p1.x - p0.x) / (double)PANGO_SCALE, line_h); cairo_clip(cr);
			cairo_set_source_rgb(cr, 1, 1, 1); cairo_move_to(cr, x0, y); pango_cairo_show_layout(cr, ly); cairo_restore(cr);   /* white in the dark too */
		}
		g_object_unref(ly);
	}
	if (caret_on && !D.surf) {
		size_t r = row_of(cur);
		if (r >= first && r < first + (size_t)vis_rows() + 1) { double x = tr.x + 1 - xscroll + x_of(r, cur), y = tr.y + (double)(r - first) * line_h; col(cr, 0x000000); cairo_rectangle(cr, floor(x), y, 1, line_h); cairo_fill(cr); }
	}
	cairo_restore(cr);
	/* scroll bars */
	{
		double vx = e.x + e.w - 1 - SB_W, vy = e.y + 1, vh = tr.h, track = vh - 2 * SB_W;
		double total = (double)nvr, vis = vis_rows(), th = total > vis ? fmax(17, track * vis / total) : 0, tpos = total > vis ? (track - th) * yscroll / (total - vis) : 0;
		ui_scrollbar_v(cr, vx, vy, vh, tpos, th, inr((struct rect){ vx, vy, SB_W, vh }, px, py));
		vthumb = (struct rect){ vx, vy + SB_W + tpos, SB_W, th };
		if (!wrap) {
			double hx = e.x + 1, hy = e.y + e.h - 1 - SB_W, hw = tr.w, htrack = hw - 2 * SB_W, cw = (double)max_cols * char_w + char_w, vw = tr.w;
			double hth = cw > vw ? fmax(17, htrack * vw / cw) : 0, hpos = cw > vw ? (htrack - hth) * xscroll / (cw - vw) : 0;
			hscrollbar(cr, hx, hy, hw, hpos, hth, inr((struct rect){ hx, hy, hw, SB_W }, px, py));
			hthumb = (struct rect){ hx + SB_W + hpos, hy, hth, SB_W };
			ui_set_face(cr); cairo_rectangle(cr, vx, hy, SB_W, SB_W); cairo_fill(cr);   /* the corner */
		}
	}
	/* the status bar */
	if (show_status()) {
		double sy = M.h - ST_H;
		col(cr, 0x919191); cairo_rectangle(cr, 0, sy, M.w, 1); cairo_fill(cr);
		col(cr, 0xffffff); cairo_rectangle(cr, 0, sy + 1, M.w, 1); cairo_fill(cr);
		col(cr, 0xf1eded); cairo_rectangle(cr, 0, sy + 2, M.w, ST_H - 2); cairo_fill(cr);
		col(cr, 0xd7d7d7); cairo_rectangle(cr, M.w - 207, sy + 3, 1, ST_H - 5); cairo_fill(cr);
		size_t l = line_of(cur); long c = (long)g_utf8_strlen(T + ls[l], (gssize)(cur - ls[l])) + 1;
		char t[64]; snprintf(t, sizeof t, "Ln %zu, Col %ld", l + 1, c);
		ui_text(cr, ui_font, t, M.w - 207 + 14, sy + 4, 180, 0, 0, 0, 0, 1, false);
	}
	end_paint(&M, cr, cs, bf);
	M.dirty = false;
}

/* ---------- input ---------- */

static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static struct wl_surface *kb_surf, *ptr_surf;
static int rep_fd = -1, rep_rate = 30, rep_delay = 400; static uint32_t rep_key;
static bool mod(const char *m) { return xkb_st && xkb_state_mod_name_is_active(xkb_st, m, XKB_STATE_MODS_EFFECTIVE) > 0; }
static void move_to(size_t o, bool extend) { cur = o; if (!extend) anc = o; caret_on = true; caret_t = now_ms(); caret_into_view(); M.dirty = true; }
static double goal_x = -1;
static void field_key(struct field *f, xkb_keysym_t sym, const char *u, bool ctrl, bool shift) {
	size_t n = strlen(f->s), a = f->a < f->c ? f->a : f->c, b = f->a < f->c ? f->c : f->a;
	if (ctrl && (sym == XKB_KEY_a || sym == XKB_KEY_A)) { f->a = 0; f->c = n; return; }
	if (ctrl && (sym == XKB_KEY_v || sym == XKB_KEY_V)) { char *s = clip_read(); if (s) { s[strcspn(s, "\r\n")] = 0; size_t ln = strlen(s); if (n - (b - a) + ln < sizeof f->s) { memmove(f->s + a + ln, f->s + b, n - b + 1); memcpy(f->s + a, s, ln); f->c = f->a = a + ln; } g_free(s); } return; }
	switch (sym) {
	case XKB_KEY_Left: f->c = f->c ? (size_t)(g_utf8_prev_char(f->s + f->c) - f->s) : 0; if (!shift) f->a = f->c; return;
	case XKB_KEY_Right: f->c = f->c < n ? (size_t)(g_utf8_next_char(f->s + f->c) - f->s) : n; if (!shift) f->a = f->c; return;
	case XKB_KEY_Home: f->c = 0; if (!shift) f->a = 0; return;
	case XKB_KEY_End: f->c = n; if (!shift) f->a = n; return;
	case XKB_KEY_BackSpace: if (a != b) { memmove(f->s + a, f->s + b, n - b + 1); f->c = f->a = a; } else if (f->c) { size_t p = (size_t)(g_utf8_prev_char(f->s + f->c) - f->s); memmove(f->s + p, f->s + f->c, n - f->c + 1); f->c = f->a = p; } return;
	case XKB_KEY_Delete: if (a != b) { memmove(f->s + a, f->s + b, n - b + 1); f->c = f->a = a; } else if (f->c < n) { size_t q = (size_t)(g_utf8_next_char(f->s + f->c) - f->s); memmove(f->s + f->c, f->s + q, n - q + 1); } return;
	}
	if (u[0] && (unsigned char)u[0] >= 0x20 && u[0] != 0x7f && !ctrl) {
		size_t ln = strlen(u);
		if (n - (b - a) + ln < sizeof f->s - 1) { memmove(f->s + a + ln, f->s + b, n - b + 1); memcpy(f->s + a, u, ln); f->c = f->a = a + ln; }
	}
}
static void dialog_activate(int i);
static void dialog_key(xkb_keysym_t sym, const char *u) {
	bool ctrl = mod(XKB_MOD_NAME_CTRL), shift = mod(XKB_MOD_NAME_SHIFT), alt = mod(XKB_MOD_NAME_ALT);
	if (sym == XKB_KEY_Escape) { if (D.kind == W_MSG && (msg_kind == 0 || msg_kind == 3)) dialog_activate(2); else dialog_close(); return; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { dialog_activate(D.kind == W_MSG ? 0 : 0); return; }
	if (D.kind >= W_FONT) { more_key(sym, u); D.dirty = true; return; }
	if (sym == XKB_KEY_Tab && (D.kind == W_REPLACE)) { dfocus = !dfocus; D.dirty = true; return; }
	if (alt && D.kind != W_MSG) {                     /* the underlined letters */
		gunichar c = g_unichar_tolower(xkb_keysym_to_utf32(sym));
		if (c == 'f') dialog_activate(0); else if (c == 'c') match_case = !match_case; else if (c == 'n') dfocus = 0; else if (c == 'p' && D.kind == W_REPLACE) dfocus = 1;
		else if (c == 'r' && D.kind == W_REPLACE) dialog_activate(1); else if (c == 'a' && D.kind == W_REPLACE) dialog_activate(2);
		else if (c == 'u' && D.kind == W_FIND) find_down = false; else if (c == 'd' && D.kind == W_FIND) find_down = true;
		D.dirty = true; return;
	}
	if (alt && D.kind == W_MSG) { gunichar c = g_unichar_tolower(xkb_keysym_to_utf32(sym)); if (c == 'y') dialog_activate(0); else if (c == 'n') dialog_activate(1); return; }
	if (D.kind == W_MSG) return;
	struct field *f = dfocus ? &F2 : &F1;
	if (D.kind == W_GOTO && u[0] && !g_ascii_isdigit(u[0]) && (unsigned char)u[0] >= 0x20) return;   /* numbers only */
	field_key(f, sym, u, ctrl, shift);
	if (f == &F1 && D.kind != W_GOTO) snprintf(find_text, sizeof find_text, "%s", F1.s);
	D.dirty = true;
}
static void dialog_activate(int i) {
	if (D.kind >= W_FONT) { more_activate(i); return; }
	if (D.kind == W_MSG) {
		int k = msg_kind, rk = reopen_kind; dialog_close(); reopen_kind = 0;
		if (rk == W_FIND) dialog_open(W_FIND, 354, 101, "Find");
		else if (rk == W_REPLACE) dialog_open(W_REPLACE, 344, 152, "Replace");
		else if (rk == W_GOTO) { F1.a = 0; F1.c = strlen(F1.s); dialog_open(W_GOTO, 270, 93, "Goto line"); }
		if (k == 0) {                                 /* save changes? Yes / No / Cancel */
			if (i == 0) { if (do_save(false)) after_pending(); }
			else if (i == 1) after_pending();
			else pending = 0;
		}
		return;
	}
	if (D.kind == W_GOTO) {
		if (i == 0) {
			long l = atol(F1.s);
			if (l < 1 || (size_t)l > nls) { message(1, "The line number is beyond the total number of lines", "Notepad - Goto Line"); return; }
			dialog_close(); move_to(ls[l - 1], false);
		} else dialog_close();
		return;
	}
	snprintf(find_text, sizeof find_text, "%s", F1.s);
	if (D.kind == W_FIND) { if (i == 0) find_next(true); else dialog_close(); return; }
	/* Replace */
	if (i == 0) find_next(true);
	else if (i == 1) {                                /* the selection if it is the text found, then the next one */
		size_t fa, fb;
		if (has_sel() && find_from(sel_a(), true, &fa, &fb) && fa == sel_a() && fb == sel_b()) replace(fa, fb, F2.s, strlen(F2.s), false);
		find_next(true);
	} else if (i == 2) {                              /* Replace All, from the top, without wrapping */
		size_t at = 0, fa, fb; bool any = false, old_down = find_down; find_down = true;
		while (find_from(at, true, &fa, &fb)) { raw_replace(fa, fb, F2.s, strlen(F2.s)); at = fa + strlen(F2.s); any = true; }
		find_down = old_down;
		if (any) { modified = true; if (have_undo) { g_free(undo.del); g_free(undo.ins); have_undo = false; } cur = anc = at; text_changed(); caret_into_view(); }
	} else dialog_close();
	M.dirty = true;
}
static void key_press(uint32_t key) {
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	char u[16] = ""; xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
	if (kb_surf && D.surf && kb_surf == D.surf) { dialog_key(sym, u); paint_dialog(); return; }
	if (D.surf && D.kind == W_MSG) return;            /* a message box is modal */
	bool ctrl = mod(XKB_MOD_NAME_CTRL), shift = mod(XKB_MOD_NAME_SHIFT), alt = mod(XKB_MOD_NAME_ALT);
	if (alt && !ctrl) {                                  /* Alt+F, Alt+E...: the menus */
		gunichar c = g_unichar_tolower(xkb_keysym_to_utf32(sym)); const char *keys = "feovh";
		const char *p = c ? strchr(keys, (int)c) : NULL; if (p) open_pop((int)(p - keys), menu_title_r[p - keys]);
		return;
	}
	if (ctrl) {
		switch (sym) {
		case XKB_KEY_n: case XKB_KEY_N: action(A_NEW); return;
		case XKB_KEY_o: case XKB_KEY_O: action(A_OPEN); return;
		case XKB_KEY_s: case XKB_KEY_S: action(A_SAVE); return;
		case XKB_KEY_z: case XKB_KEY_Z: action(A_UNDO); return;
		case XKB_KEY_x: case XKB_KEY_X: action(A_CUT); return;
		case XKB_KEY_c: case XKB_KEY_C: action(A_COPY); return;
		case XKB_KEY_v: case XKB_KEY_V: action(A_PASTE); return;
		case XKB_KEY_a: case XKB_KEY_A: action(A_SELALL); return;
		case XKB_KEY_f: case XKB_KEY_F: action(A_FIND); return;
		case XKB_KEY_h: case XKB_KEY_H: action(A_REPLACE); return;
		case XKB_KEY_g: case XKB_KEY_G: action(A_GOTO); return;
		case XKB_KEY_p: case XKB_KEY_P: action(A_PRINT); return;
		case XKB_KEY_Insert: action(A_COPY); return;
		}
	}
	if (shift && sym == XKB_KEY_Insert) { action(A_PASTE); return; }
	if (shift && sym == XKB_KEY_Delete) { action(A_CUT); return; }
	size_t r = row_of(cur);
	if (sym != XKB_KEY_Up && sym != XKB_KEY_Down && sym != XKB_KEY_Page_Up && sym != XKB_KEY_Page_Down) goal_x = -1;
	switch (sym) {
	case XKB_KEY_F3: action(A_FINDNEXT); return;
	case XKB_KEY_F5: action(A_TIMEDATE); return;
	case XKB_KEY_Left: if (has_sel() && !shift) move_to(sel_a(), false); else move_to(ctrl ? word_left(cur) : prev_char(cur), shift); return;
	case XKB_KEY_Right: if (has_sel() && !shift) move_to(sel_b(), false); else move_to(ctrl ? word_right(cur) : next_char(cur), shift); return;
	case XKB_KEY_Up: case XKB_KEY_Down: case XKB_KEY_Page_Up: case XKB_KEY_Page_Down: {
		if (goal_x < 0) goal_x = x_of(r, cur);
		long step = sym == XKB_KEY_Up ? -1 : sym == XKB_KEY_Down ? 1 : sym == XKB_KEY_Page_Up ? -(vis_rows() - 1) : vis_rows() - 1;
		long nr = (long)r + step; if (nr < 0) nr = 0; if (nr >= (long)nvr) nr = (long)nvr - 1;
		if (sym == XKB_KEY_Page_Up || sym == XKB_KEY_Page_Down) { yscroll += (double)(nr - (long)r); clamp_scroll(); }
		double gx = goal_x; move_to(off_at((size_t)nr, gx), shift); goal_x = gx; return;
	}
	case XKB_KEY_Home: move_to(ctrl ? 0 : vr[r].a, shift); return;
	case XKB_KEY_End: move_to(ctrl ? TN : vr[r].b, shift); return;
	case XKB_KEY_BackSpace: if (has_sel()) replace(sel_a(), sel_b(), "", 0, false); else if (cur) replace(prev_char(cur), cur, "", 0, false); caret_into_view(); return;
	case XKB_KEY_Delete: if (has_sel()) replace(sel_a(), sel_b(), "", 0, false); else if (cur < TN) replace(cur, next_char(cur), "", 0, false); caret_into_view(); return;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: replace(sel_a(), sel_b(), "\n", 1, true); caret_into_view(); return;
	case XKB_KEY_Tab: replace(sel_a(), sel_b(), "\t", 1, true); caret_into_view(); return;
	case XKB_KEY_Escape: return;
	}
	if (u[0] && (unsigned char)u[0] >= 0x20 && u[0] != 0x7f && !ctrl) { replace(sel_a(), sel_b(), u, strlen(u), true); caret_into_view(); }
}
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
static void rep_stop(void) { if (rep_fd >= 0) { struct itimerspec z = { 0 }; timerfd_settime(rep_fd, 0, &z, NULL); } rep_key = 0; }
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)keys; last_serial = s; kb_surf = sf; caret_on = true; M.dirty = true; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; kb_surf = NULL; rep_stop(); M.dirty = true; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
	(void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp);
	if (!cues && mod(XKB_MOD_NAME_ALT)) { cues = true; M.dirty = true; D.dirty = true; }
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) { (void)d; (void)k; rep_rate = rate; rep_delay = delay; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t t, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)t; last_serial = serial;
	if (!xkb_st) return;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) { if (key == rep_key) rep_stop(); return; }
	if (pop_open()) {                                  /* the open menu: arrows, Enter, Esc */
		xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
		if (sym == XKB_KEY_Escape) close_pop();
		else if (sym == XKB_KEY_Down || sym == XKB_KEY_Up) { int h = P.hover; for (int k2 = 0; k2 < P.n; k2++) { h = (h + (sym == XKB_KEY_Down ? 1 : P.n - 1) + P.n) % P.n; if (P.it[h].enabled) break; } P.hover = h; paint_pop(); }
		else if ((sym == XKB_KEY_Left || sym == XKB_KEY_Right) && P.menu < 5) { int m = (P.menu + (sym == XKB_KEY_Right ? 1 : 4)) % 5; open_pop(m, menu_title_r[m]); }
		else if (sym == XKB_KEY_Return && P.hover >= 0 && P.it[P.hover].enabled) { int a = P.it[P.hover].act; close_pop(); action(a); }
		return;
	}
	key_press(key);
	if (xkb_keymap_key_repeats(xkb_map, key + 8) && rep_rate > 0 && rep_fd >= 0) {
		rep_key = key; struct itimerspec it = { { 0, 1000000000L / rep_rate }, { rep_delay / 1000, (rep_delay % 1000) * 1000000L } };
		timerfd_settime(rep_fd, 0, &it, NULL);
	}
}
static const struct wl_keyboard_listener kb_l = { kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat };

static long last_click; static int click_count; static double click_x, click_y;
static size_t hit_text(double x, double y) {
	struct rect tr = text_rect();
	long r = (long)floor((y - tr.y) / line_h) + (long)yscroll; if (r < 0) r = 0; if (r >= (long)nvr) r = (long)nvr - 1;
	return off_at((size_t)r, x - tr.x - 1 + xscroll);
}
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; last_serial = s; ptr_surf = sf;
	double fx = wl_fixed_to_double(x), fy = wl_fixed_to_double(y);
	if (sf == P.surf) { P.hover = pop_row_at(fy); paint_pop(); }
	else if (sf == D.surf) { dpx = fx; dpy = fy; D.dirty = true; }
	else { px = fx; py = fy; }
	(void)p;
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; if (sf == M.surf) { px = py = -1; hot_title = -1; M.dirty = true; } if (sf == D.surf) { dpx = dpy = -1; D.dirty = true; } ptr_surf = NULL; }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	double fx = wl_fixed_to_double(x), fy = wl_fixed_to_double(y);
	if (ptr_surf == P.surf && P.surf) { int h = pop_row_at(fy); if (h != P.hover) { P.hover = h; paint_pop(); } return; }
	if (ptr_surf == D.surf && D.surf) { dpx = fx; dpy = fy; D.dirty = true; return; }
	px = fx; py = fy;
	int ht = -1; for (int i = 0; i < 5; i++) if (inr(menu_title_r[i], px, py)) ht = i;
	if (ht != hot_title) { hot_title = ht; M.dirty = true; }
	if (pop_open() && P.menu < 5 && ht >= 0 && ht != P.menu) open_pop(ht, menu_title_r[ht]);   /* sliding along the bar */
	if (lbtn && drag == 1) { size_t o = hit_text(px, py); if (o != cur) move_to(o, true); }
	else if (lbtn && drag == 2) { double track = text_rect().h - 2 * SB_W - vthumb.h, total = (double)nvr - vis_rows(); if (track > 0) { yscroll = drag_scroll + (py - drag_from) / track * total; clamp_scroll(); M.dirty = true; } }
	else if (lbtn && drag == 3) { double track = text_rect().w - 2 * SB_W - hthumb.w, total = (double)max_cols * char_w + char_w - text_rect().w; if (track > 0) { xscroll = drag_scroll + (px - drag_from) / track * total; clamp_scroll(); M.dirty = true; } }
	else if (hot_title >= 0 || inr((struct rect){ M.w - SB_W - 2, 0, SB_W + 2, M.h }, px, py)) M.dirty = true;
}
static void dialog_click(void) {
	if (D.kind >= W_FONT) { more_click(); return; }
	for (int i = 0; i < n_dbtn; i++) if (inr(dbtn[i], dpx, dpy)) { bool en = true; if ((D.kind == W_FIND || D.kind == W_REPLACE) && i < (D.kind == W_FIND ? 1 : 3) && !F1.s[0]) en = false; if (en) dialog_activate(i); return; }
	if (D.kind == W_FIND || D.kind == W_REPLACE) {
		if (inr(chk_r, dpx, dpy)) { match_case = !match_case; D.dirty = true; return; }
		if (D.kind == W_FIND && inr(up_r, dpx, dpy)) { find_down = false; D.dirty = true; return; }
		if (D.kind == W_FIND && inr(down_r, dpx, dpy)) { find_down = true; D.dirty = true; return; }
		if (inr(F1.r, dpx, dpy)) { dfocus = 0; D.dirty = true; return; }
		if (D.kind == W_REPLACE && inr(F2.r, dpx, dpy)) { dfocus = 1; D.dirty = true; return; }
	}
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)t; last_serial = serial;
	bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (ptr_surf == P.surf && P.surf) {
		if (!down && P.hover >= 0 && P.it[P.hover].enabled) { int a = P.it[P.hover].act; close_pop(); action(a); }
		return;
	}
	if (ptr_surf == D.surf && D.surf) { if (button == BTN_LEFT) { dbtn_down = down; if (!down) dialog_click(); D.dirty = true; } return; }
	if (D.surf && D.kind == W_MSG) return;
	if (button == BTN_LEFT) lbtn = down;
	if (!down) { drag = 0; return; }
	for (int i = 0; i < 5; i++) if (inr(menu_title_r[i], px, py)) { if (open_menu == i) close_pop(); else open_pop(i, menu_title_r[i]); return; }
	struct rect tr = text_rect(), e = edit_rect();
	if (button == BTN_RIGHT && inr(tr, px, py)) { open_pop(9, (struct rect){ px, py, 1, 1 }); return; }
	if (button != BTN_LEFT) return;
	/* the vertical scroll bar */
	double vx = e.x + e.w - 1 - SB_W;
	if (px >= vx && px < vx + SB_W && py >= tr.y && py < tr.y + tr.h) {
		if (inr(vthumb, px, py)) { drag = 2; drag_from = py; drag_scroll = yscroll; }
		else if (py < tr.y + SB_W) yscroll -= 1; else if (py >= tr.y + tr.h - SB_W) yscroll += 1;
		else yscroll += py < vthumb.y ? -(vis_rows() - 1) : vis_rows() - 1;
		clamp_scroll(); M.dirty = true; return;
	}
	if (!wrap) {
		double hy = e.y + e.h - 1 - SB_W;
		if (py >= hy && py < hy + SB_W && px < tr.x + tr.w) {
			if (inr(hthumb, px, py)) { drag = 3; drag_from = px; drag_scroll = xscroll; }
			else if (px < tr.x + SB_W) xscroll -= char_w * 3; else if (px >= tr.x + tr.w - SB_W) xscroll += char_w * 3;
			else xscroll += px < hthumb.x ? -tr.w : tr.w;
			clamp_scroll(); M.dirty = true; return;
		}
	}
	if (!inr(tr, px, py)) return;
	long now = now_ms();
	if (now - last_click < 500 && fabs(px - click_x) < 4 && fabs(py - click_y) < 4) click_count++; else click_count = 1;
	last_click = now; click_x = px; click_y = py;
	size_t o = hit_text(px, py);
	if (click_count == 2) {                            /* a word */
		size_t a = o, b = o;
		if (o < TN && is_word(o)) { while (a > 0 && is_word(prev_char(a))) a = prev_char(a); while (b < TN && is_word(b)) b = next_char(b); }
		else if (o < TN && T[o] != '\n') b = next_char(o);
		anc = a; cur = b; M.dirty = true; return;
	}
	move_to(o, mod(XKB_MOD_NAME_SHIFT)); drag = 1;
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	double dv = wl_fixed_to_double(v);
	if (D.surf && ptr_surf == D.surf) { if (a == WL_POINTER_AXIS_VERTICAL_SCROLL) more_wheel(dv); return; }
	if (ptr_surf != M.surf) return;
	if (a == WL_POINTER_AXIS_VERTICAL_SCROLL && !mod(XKB_MOD_NAME_SHIFT)) yscroll += dv > 0 ? 3 : -3;
	else xscroll += dv > 0 ? char_w * 6 : -char_w * 6;
	clamp_scroll(); M.dirty = true;
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_l = { .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button, .axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete };

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.ptr) { G.ptr = wl_seat_get_pointer(s); wl_pointer_add_listener(G.ptr, &ptr_l, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.kbd) { G.kbd = wl_seat_get_keyboard(s); wl_keyboard_add_listener(G.kbd, &kb_l, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_l = { seat_caps, seat_name };
static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t s) { (void)d; xdg_wm_base_pong(wm, s); }
static const struct xdg_wm_base_listener wm_l = { wm_ping };
static void m_xs_configure(void *d, struct xdg_surface *xs, uint32_t s) { (void)d; xdg_surface_ack_configure(xs, s); M.configured = true; M.dirty = true; }
static const struct xdg_surface_listener m_xs_l = { m_xs_configure };
static void m_top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) {
	(void)d; (void)t; (void)s;
	if (w > 0 && h > 0 && (w != M.w || h != M.h)) { M.w = w; M.h = h; build_rows(); clamp_scroll(); }
}
static void m_top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; action(A_EXIT); }
static const struct xdg_toplevel_listener m_top_l = { .configure = m_top_configure, .close = m_top_close };
static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) { G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1); xdg_wm_base_add_listener(G.wm, &wm_l, NULL); }
	else if (!strcmp(iface, wl_seat_interface.name)) { G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(G.seat, &seat_l, NULL); }
	else if (!strcmp(iface, wl_data_device_manager_interface.name)) G.ddm = wl_registry_bind(r, name, &wl_data_device_manager_interface, ver < 3 ? ver : 3);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_l = { reg_global, reg_remove };

int main(int argc, char **argv) {
	signal(SIGPIPE, SIG_IGN);
	setlocale(LC_ALL, "");
	ui_init();
	ui_dark_text(true);                             /* Notepad follows the dark mode (Personalization): its dark text is drawn light */
	cfg_load();
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	font_setup();
	G.dpy = wl_display_connect(NULL);
	if (!G.dpy) { fprintf(stderr, "wayhorn-notepad: no Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.dpy); wl_registry_add_listener(reg, &reg_l, NULL);
	wl_display_roundtrip(G.dpy);
	if (!G.comp || !G.shm || !G.wm) { fprintf(stderr, "wayhorn-notepad: missing Wayland globals\n"); return 1; }
	if (G.ddm && G.seat) { G.ddev = wl_data_device_manager_get_data_device(G.ddm, G.seat); wl_data_device_add_listener(G.ddev, &dd_l, NULL); }
	M.kind = W_MAIN; M.w = start_w; M.h = start_h;
	new_file();
	char err[300];
	if (argc > 1) {
		char *p = argv[1][0] == '/' ? g_strdup(argv[1]) : g_build_filename(g_get_current_dir(), argv[1], NULL);
		if (!strncmp(argv[1], "file://", 7)) { g_free(p); p = g_filename_from_uri(argv[1], NULL, NULL); }
		if (p && access(p, F_OK) == 0) { if (!load_file(p, err, sizeof err)) fprintf(stderr, "wayhorn-notepad: %s: %s\n", p, err); }
		else if (p) { snprintf(path, sizeof path, "%s", p); set_title(); }      /* a new file by that name: Save writes it */
		g_free(p);
	}
	M.surf = wl_compositor_create_surface(G.comp);
	M.xs = xdg_wm_base_get_xdg_surface(G.wm, M.surf); xdg_surface_add_listener(M.xs, &m_xs_l, NULL);
	M.top = xdg_surface_get_toplevel(M.xs); xdg_toplevel_add_listener(M.top, &m_top_l, NULL);
	xdg_toplevel_set_app_id(M.top, "wayhorn-notepad");
	xdg_toplevel_set_min_size(M.top, 200, 150);
	set_title();
	wl_surface_commit(M.surf);
	rep_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
	G.running = true; caret_t = now_ms();
	while (G.running) {
		while (wl_display_prepare_read(G.dpy) != 0) wl_display_dispatch_pending(G.dpy);
		wl_display_flush(G.dpy);
		struct pollfd pf[3] = { { wl_display_get_fd(G.dpy), POLLIN, 0 }, { rep_fd, POLLIN, 0 }, { chooser_fd, POLLIN, 0 } };
		long blink = 530 - (now_ms() - caret_t); if (blink < 0) blink = 0;
		int timeout = M.dirty || D.dirty ? 0 : (int)blink;
		if (poll(pf, chooser_fd >= 0 ? 3 : 2, timeout) < 0 && errno != EINTR) { wl_display_cancel_read(G.dpy); break; }
		if (pf[0].revents & POLLIN) wl_display_read_events(G.dpy); else wl_display_cancel_read(G.dpy);
		wl_display_dispatch_pending(G.dpy);
		if (pf[1].revents & POLLIN) { uint64_t n; if (read(rep_fd, &n, sizeof n) > 0 && rep_key) key_press(rep_key); }
		if (chooser_fd >= 0 && (pf[2].revents & (POLLIN | POLLHUP))) {
			char b[4096]; ssize_t n = read(chooser_fd, b, sizeof b);
			if (n > 0) g_string_append_len(chooser_out, b, n);
			else { close(chooser_fd); chooser_fd = -1; waitpid(chooser_pid, NULL, 0); chooser_pid = 0; chooser_done(); }
		}
		if (now_ms() - caret_t >= 530) { caret_on = !caret_on; caret_t = now_ms(); M.dirty = true; }
		if (M.dirty) paint_main();
		if (D.dirty) { D.dirty = false; paint_dialog(); }
	}
	cfg_save();
	return 0;
}
