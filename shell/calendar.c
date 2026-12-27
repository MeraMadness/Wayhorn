/* wayhorn-calendar: Windows Calendar, native. The window is Vista's (measured in the VM: the panes, the day grid, the month,
 * the Details pane and the dialogs of WinCal.exe); the data are plain iCalendar files, see calstore.h.
 *   wayhorn-calendar [FILE.ics | webcal://... ] [--date YYYY-MM-DD] [--view day|work|week|month] [--show UID OCC]
 *   wayhorn-calendar --reminders     the Reminder window, opened by wayhorn-notifyd when next-reminder is due
 * One window for each user: a second start hands its arguments to the first. Subscriptions and publishing use curl, mail
 * goes through xdg-email, printing through lp. Settings: ~/.config/wayhorn/calendar */
#define _GNU_SOURCE
#include <cairo-pdf.h>
#include <cairo.h>
#include <ctype.h>
#include <errno.h>
#include <gio/gio.h>
#include <langinfo.h>
#include <linux/input-event-codes.h>
#include <locale.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <xkbcommon/xkbcommon.h>

#include "calstore.h"
#include "ui.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"

#define APP "Wayhorn Calendar"
#define S(b, ...) snprintf(b, sizeof b, __VA_ARGS__)
static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }

/* ---------- settings ---------- */
enum { V_DAY, V_WORK, V_WEEK, V_MONTH };
static struct { int view, first, work, d0, d1, away, sound, len, rem, hide, trem, nav, det, sort, w, h; double over[3]; } C = { V_DAY, 1, 1, 8, 17, 1, 1, 60, -1, 0, -1, 1, 1, 0, 996, 659, { 1, 0, 0 } };
static const struct { const char *k; int *v, lo, hi; } cfgk[] = { { "view", &C.view, 0, 3 }, { "first_day", &C.first, 0, 6 }, { "work_week", &C.work, 0, 6 }, { "day_start", &C.d0, 0, 23 }, { "day_end", &C.d1, 1, 24 }, { "remind_when_closed", &C.away, 0, 1 }, { "sound", &C.sound, 0, 1 },
	{ "length", &C.len, 15, 1440 }, { "reminder", &C.rem, -1, 40320 }, { "hide_done", &C.hide, 0, 60 }, { "task_reminder", &C.trem, -1, 1439 }, { "navigation", &C.nav, 0, 1 }, { "details", &C.det, 0, 1 }, { "sort", &C.sort, 0, 3 }, { "w", &C.w, 640, 8000 }, { "h", &C.h, 420, 8000 } };
static char *cfg_path(void) { return g_build_filename(g_get_user_config_dir(), "wayhorn", "calendar", NULL); }
static void cfg_load(void) {
	char *p = cfg_path(), l[200]; FILE *f = fopen(p, "r"); g_free(p); if (!f) return;
	while (fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; char *e = strchr(l, '='); if (!e) continue; *e++ = 0; if (!strcmp(l, "overdue")) hex_rgb(e, C.over); for (unsigned i = 0; i < G_N_ELEMENTS(cfgk); i++) if (!strcmp(l, cfgk[i].k)) { int v = atoi(e); if (v >= cfgk[i].lo && v <= cfgk[i].hi) *cfgk[i].v = v; } }
	fclose(f); if (C.d1 <= C.d0) { C.d0 = 8; C.d1 = 17; }
}
static void cfg_save(void) {
	GString *s = g_string_new(NULL); for (unsigned i = 0; i < G_N_ELEMENTS(cfgk); i++) g_string_append_printf(s, "%s=%d\n", cfgk[i].k, *cfgk[i].v);
	g_string_append_printf(s, "overdue=#%02X%02X%02X\n", (int)(C.over[0] * 255), (int)(C.over[1] * 255), (int)(C.over[2] * 255));
	char *p = cfg_path(), *d = g_path_get_dirname(p); g_mkdir_with_parents(d, 0755); put_file(p, s->str); g_free(d); g_free(p); g_string_free(s, TRUE);
}

/* ---------- what is shown and chosen ---------- */
static int64_t cur_day, mini_month;                     /* the day of the view; a day of the small calendar's month */
static struct calr *sc; static struct item *si; static cmin so;   /* the chosen item, its calendar, its occurrence (own zone) */
static struct calr *sel_cal; static bool series;        /* a calendar is chosen; the edits go to the whole series */
static cmin slot = -1; static bool slot_all;            /* an empty half hour of the grid */
static double grid_scroll = -1, det_scroll, task_scroll, cal_scroll, find_scroll;
struct occ { struct calr *c; struct item *it; cmin occ, a, b; int col, ncol; };
static GArray *finds; static char *clip_item;           /* search results; what Copy took, as iCalendar */
static double save_at; static bool rem_dirty;
static void mark(struct calr *c) { if (c) c->dirty = true; save_at = ms() + 700; rem_dirty = true; }
static bool ro(void) { return sc && sc->url; }

/* ---------- windows ---------- */
struct win { struct wl_surface *s; struct xdg_surface *xs; struct xdg_toplevel *top; int w, h; bool configured, open, fixed, dirty; void (*draw)(cairo_t *); };
static struct { struct wl_display *dpy; struct wl_compositor *comp; struct wl_shm *shm; struct wl_seat *seat; struct wl_pointer *ptr; struct wl_keyboard *kb; struct xdg_wm_base *wm; struct wl_data_device_manager *ddm; struct wl_data_device *ddev; struct zwlr_foreign_toplevel_manager_v1 *ftm; bool running; } G;
static struct win M, D, Q; static struct win *wins[] = { &M, &D, &Q };
static struct wl_surface *ptr_surf, *kb_surf; static double px = -1, py = -1; static bool mdown; static uint32_t last_serial;
static bool rem_mode;
struct buf { void *d; size_t n; };
static void buf_rel(void *d, struct wl_buffer *b) { struct buf *f = d; wl_buffer_destroy(b); munmap(f->d, f->n); free(f); }
static const struct wl_buffer_listener buf_l = { buf_rel };
static void paint_to(struct wl_surface *s, int w, int h, void (*fn)(cairo_t *)) {
	size_t n = (size_t)w * 4 * h; int fd = memfd_create("wayhorn-calendar", MFD_CLOEXEC); if (fd < 0 || ftruncate(fd, n) < 0) { if (fd >= 0) close(fd); return; }
	void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); if (p == MAP_FAILED) { close(fd); return; }
	struct wl_shm_pool *pl = wl_shm_create_pool(G.shm, fd, n); struct wl_buffer *b = wl_shm_pool_create_buffer(pl, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888); wl_shm_pool_destroy(pl); close(fd);
	struct buf *f = calloc(1, sizeof *f); f->d = p; f->n = n; wl_buffer_add_listener(b, &buf_l, f);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(p, CAIRO_FORMAT_ARGB32, w, h, w * 4); cairo_t *cr = cairo_create(cs); fn(cr); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(s, b, 0, 0); wl_surface_damage_buffer(s, 0, 0, w, h); wl_surface_commit(s);
}
static void redraw(void) { for (int i = 0; i < 3; i++) wins[i]->dirty = true; }
static void xs_conf(void *d, struct xdg_surface *xs, uint32_t s) { struct win *w = d; xdg_surface_ack_configure(xs, s); w->configured = w->dirty = true; }
static const struct xdg_surface_listener xs_l = { xs_conf };
static void top_conf(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st) { (void)t; (void)st; struct win *n = d; if (!n->fixed && w > 0 && h > 0) { n->w = w < 640 ? 640 : w; n->h = h < 420 ? 420 : h; } }
static void close_pop(void); static struct win *pop_win(void);
static int foc; static struct win *foc_win;             /* the field with the keyboard */
static void win_close(struct win *w) { if (!w->open) return; if (pop_win() == w) close_pop(); xdg_toplevel_destroy(w->top); xdg_surface_destroy(w->xs); wl_surface_destroy(w->s); if (ptr_surf == w->s) ptr_surf = NULL; if (kb_surf == w->s) kb_surf = NULL; w->open = w->configured = false; w->s = NULL; if (foc_win == w) { foc = 0; foc_win = NULL; } redraw(); }
static void dlg_cancel(struct win *w);
static void top_close(void *d, struct xdg_toplevel *t) { (void)t; struct win *w = d; if (w == &M) G.running = false; else dlg_cancel(w); }
static const struct xdg_toplevel_listener top_l = { .configure = top_conf, .close = top_close };
static void win_open(struct win *w, const char *title, int W, int H, bool fixed, struct win *parent, void (*draw)(cairo_t *)) {
	win_close(w); *w = (struct win){ .w = W, .h = H, .fixed = fixed, .open = true, .draw = draw }; w->s = wl_compositor_create_surface(G.comp); w->xs = xdg_wm_base_get_xdg_surface(G.wm, w->s); xdg_surface_add_listener(w->xs, &xs_l, w); w->top = xdg_surface_get_toplevel(w->xs); xdg_toplevel_add_listener(w->top, &top_l, w);
	xdg_toplevel_set_title(w->top, title); xdg_toplevel_set_app_id(w->top, "wayhorn-calendar"); xdg_toplevel_set_min_size(w->top, fixed ? W : 640, fixed ? H : 420); if (fixed) xdg_toplevel_set_max_size(w->top, W, H);
	if (parent && parent->open) xdg_toplevel_set_parent(w->top, parent->top);
	wl_surface_commit(w->s);
}

/* ---------- drawing helpers ---------- */
static bool in(double x, double y, double w, double h) { return px >= x && px < x + w && py >= y && py < y + h; }
static int text(cairo_t *cr, const char *t, double x, double y, double w, int al) { return ui_text(cr, ui_font, t, x, y, w, al, 0, 0, 0, 1, false); }
static void textg(cairo_t *cr, const char *f, const char *t, double x, double y, double w, int al, double g) { ui_text(cr, f, t, x, y, w, al, g, g, g, 1, false); }
static void rgb(cairo_t *cr, double x, double y, double w, double h, int r, int g, int b) { cairo_set_source_rgb(cr, r / 255.0, g / 255.0, b / 255.0); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); }
static void grad(cairo_t *cr, double x, double y, double w, double h, const int (*c)[4], int n) { cairo_pattern_t *p = cairo_pattern_create_linear(0, y, 0, y + h); for (int i = 0; i < n; i++) cairo_pattern_add_color_stop_rgb(p, c[i][0] / 100.0, c[i][1] / 255.0, c[i][2] / 255.0, c[i][3] / 255.0); cairo_set_source(cr, p); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); cairo_pattern_destroy(p); }
static void icon(cairo_t *cr, cairo_surface_t *s, double x, double y) { if (s) { cairo_set_source_surface(cr, s, x, y); cairo_paint(cr); } }
static void box(cairo_t *cr, double x, double y, double w, double h, double r, double g, double b) { cairo_set_source_rgb(cr, r, g, b); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + .5, y + .5, w - 1, h - 1); cairo_stroke(cr); }
static void tri(cairo_t *cr, double x, double y, int dir, double g) { cairo_new_path(cr); if (dir == 0) { cairo_move_to(cr, x + 5, y); cairo_line_to(cr, x, y + 4); cairo_line_to(cr, x + 5, y + 8); } else if (dir == 1) { cairo_move_to(cr, x, y); cairo_line_to(cr, x + 5, y + 4); cairo_line_to(cr, x, y + 8); } else if (dir == 2) { cairo_move_to(cr, x, y); cairo_line_to(cr, x + 7, y); cairo_line_to(cr, x + 3.5, y + 4); } else { cairo_move_to(cr, x, y + 4); cairo_line_to(cr, x + 7, y + 4); cairo_line_to(cr, x + 3.5, y); } cairo_close_path(cr); dk_text_src(cr, g, g, g); cairo_fill(cr); }
static cairo_surface_t *png(const char *rel) { char p[1200]; cairo_surface_t *s = cairo_image_surface_create_from_png(ui_asset(rel, p, sizeof p)); if (cairo_surface_status(s)) { cairo_surface_destroy(s); return NULL; } return s; }
static cairo_surface_t *cut16(cairo_surface_t *st, int i) { if (!st || cairo_image_surface_get_width(st) < 16 * (i + 1)) return NULL; cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 16, 16); cairo_t *c = cairo_create(o); cairo_set_source_surface(c, st, -16 * i, 0); cairo_paint(c); cairo_destroy(c); return o; }
enum { I_APPT, I_TASK, I_DEL, I_NEWCAL, I_NEWGROUP, I_TODAY, I_VDAY, I_VWORK, I_VWEEK, I_VMONTH, I_CONTACTS, I_SYNC, I_PRINT, I_HELP, I_SUB, I_PUB, I_CAL, I_N };
static cairo_surface_t *ic[I_N], *ic_cal32, *ic_appt32, *ic_task32, *ic_file32;
static void pastel(const double *c, double *o, double *bar) {   /* an appointment's fill and left bar: pale enough for black text (and for the dark mode's tint) */
	double mx = fmax(c[0], fmax(c[1], c[2])), mn = fmin(c[0], fmin(c[1], c[2])), k = mx - mn > 0.2 ? 0.2 / (mx - mn) : 1; if ((1 - mn) * k > 0.25) k = 0.25 / (1 - mn);
	for (int i = 0; i < 3; i++) { o[i] = 1 - (1 - c[i]) * k; if (bar) bar[i] = fmax(0, 0.894 - (1 - o[i]) * 1.78); }
}
static void tint(const double *c, double *o, double *bar) { double b[3]; pastel(c, o, b); if (ui_dark()) for (int i = 0; i < 3; i++) o[i] = b[i] * 0.42; if (bar) memcpy(bar, b, sizeof b); }   /* the same in the dark mode: a deep shade, under light text */
static void flat(cairo_t *cr, const double *c, double x, double y, double w, double h) { ui_dark_disable(true); cairo_set_source_rgb(cr, c[0], c[1], c[2]); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); ui_dark_disable(false); }

/* ---------- dates in words, as the locale says ---------- */
static bool h12, md_order, ymd_order;
static void fmt(cmin c, const char *f, char *b, size_t n) { struct tm t = tm_of(c); if (!strftime(b, n, f, &t)) *b = 0; }
static void f_time(cmin c, char *b, size_t n) { struct tm t = tm_of(c); if (h12) snprintf(b, n, "%d:%02d %s", (t.tm_hour + 11) % 12 + 1, t.tm_min, t.tm_hour < 12 ? "AM" : "PM"); else snprintf(b, n, "%02d:%02d", t.tm_hour, t.tm_min); }
static void f_date(cmin c, char *b, size_t n) { struct tm t = tm_of(c); int y = t.tm_year + 1900, m = t.tm_mon + 1, d = t.tm_mday; if (ymd_order) snprintf(b, n, "%04d-%02d-%02d", y, m, d); else snprintf(b, n, "%02d/%02d/%04d", md_order ? m : d, md_order ? d : m, y); }
static void f_long(cmin c, char *b, size_t n) { fmt(c, md_order ? "%A, %B %-d, %Y" : "%A %-d %B %Y", b, n); }
static void locale_order(void) { const char *d = nl_langinfo(D_FMT), *t = nl_langinfo(T_FMT); const char *m = strstr(d, "%m"), *y = strcasestr(d, "%y"), *a = strpbrk(d, "de"); if (strstr(d, "%D")) md_order = true; else if (strstr(d, "%F") || (y && m && y < m)) ymd_order = true; else md_order = m && a && m < a; h12 = strstr(t, "%r") || strstr(t, "%I") || strstr(t, "%p") || strstr(t, "%l"); }
static void f_dur(int m, char *b, size_t n) { if (m < 0) snprintf(b, n, "None"); else { int q = m % (7 * DAY) == 0 && m ? 7 * DAY : m % DAY == 0 && m ? DAY : m % 60 == 0 && m ? 60 : 1; const char *u = q == 7 * DAY ? "week" : q == DAY ? "day" : q == 60 ? "hour" : "minute"; snprintf(b, n, "%d %s%s", m / q, u, m / q == 1 ? "" : "s"); } }

/* ---------- a text box (pango: lines, selection, any script) ---------- */
struct ed { char *s; int cur, anc; bool multi, ro; double sx, sy; const char *hint; };
static struct ed e_title, e_loc, e_url, e_notes = { .multi = true }, e_att, e_find, e_a, e_b, e_n; static bool ed_drag;
static void ed_set(struct ed *e, const char *t) { g_free(e->s); e->s = g_strdup(t ? t : ""); if (!e->multi) for (char *p = e->s; *p; p++) if (*p == '\n') *p = ' '; e->cur = e->anc = strlen(e->s); e->sx = e->sy = 0; }
static PangoLayout *ed_lay(struct ed *e, double w) {
	static cairo_t *mc; if (!mc) { cairo_surface_t *x = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1); mc = cairo_create(x); }
	PangoLayout *l = pango_cairo_create_layout(mc); static PangoFontDescription *fd; if (!fd) fd = pango_font_description_from_string(ui_font); pango_layout_set_font_description(l, fd); pango_layout_set_text(l, e->s ? e->s : "", -1);
	if (e->multi) { pango_layout_set_width(l, w * PANGO_SCALE); pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR); } else pango_layout_set_single_paragraph_mode(l, TRUE);
	return l;
}
static void ed_view(struct ed *e, double w, double h) { PangoLayout *l = ed_lay(e, w); PangoRectangle r; pango_layout_get_cursor_pos(l, e->cur, &r, NULL); double x = r.x / 1024.0, y = r.y / 1024.0, lh = r.height / 1024.0; if (e->multi) { if (y < e->sy) e->sy = y; if (y + lh > e->sy + h) e->sy = y + lh - h; } else { if (x < e->sx) e->sx = fmax(0, x - 20); if (x > e->sx + w - 2) e->sx = x - w + 2; } g_object_unref(l); }
static void ed_draw(cairo_t *cr, struct ed *e, double x, double y, double w, double h, bool focus, double g) {
	cairo_save(cr); cairo_rectangle(cr, x, y, w, h); cairo_clip(cr); PangoLayout *l = ed_lay(e, w);
	if (!e->s || !*e->s) { if (e->hint && !focus) textg(cr, ui_font, e->hint, x, y, w, 0, 0.45); }
	double ox = x - e->sx, oy = y - e->sy; int a = MIN(e->cur, e->anc), b = MAX(e->cur, e->anc);
	dk_text_src(cr, g, g, g); cairo_move_to(cr, ox, oy); pango_cairo_show_layout(cr, l);
	if (focus && a != b) {
		PangoLayoutIter *it = pango_layout_get_iter(l); cairo_region_t *rg = cairo_region_create();
		do { PangoLayoutLine *ln = pango_layout_iter_get_line_readonly(it); int *r, n, y0, y1; if (ln->start_index + ln->length < a || ln->start_index > b) continue; pango_layout_iter_get_line_yrange(it, &y0, &y1); pango_layout_line_get_x_ranges(ln, MAX(a, ln->start_index), MIN(b, ln->start_index + ln->length), &r, &n); for (int i = 0; i < n; i++) { cairo_rectangle_int_t q = { r[2 * i] / 1024, y0 / 1024, (r[2 * i + 1] - r[2 * i]) / 1024 + 1, (y1 - y0) / 1024 + 1 }; cairo_region_union_rectangle(rg, &q); } g_free(r); } while (pango_layout_iter_next_line(it));
		pango_layout_iter_free(it); int n = cairo_region_num_rectangles(rg); for (int i = 0; i < n; i++) { cairo_rectangle_int_t q; cairo_region_get_rectangle(rg, i, &q); cairo_rectangle(cr, ox + q.x, oy + q.y, q.width, q.height); } cairo_clip(cr); cairo_region_destroy(rg);
		cairo_set_source_rgb(cr, 0.2, 0.6, 1); cairo_paint(cr); ui_dark_disable(true); cairo_set_source_rgb(cr, 1, 1, 1); ui_dark_disable(false); cairo_move_to(cr, ox, oy); pango_cairo_show_layout(cr, l);
	} else if (focus && !e->ro) { PangoRectangle r; pango_layout_get_cursor_pos(l, MIN(e->cur, (int)strlen(e->s ? e->s : "")), &r, NULL); dk_text_src(cr, 0, 0, 0); cairo_rectangle(cr, ox + r.x / 1024, oy + r.y / 1024, 1, r.height / 1024); cairo_fill(cr); }
	g_object_unref(l); cairo_restore(cr);
}
static int ed_at(struct ed *e, double x, double y, double w) { PangoLayout *l = ed_lay(e, w); int i, t; pango_layout_xy_to_index(l, (x + e->sx) * 1024, (y + e->sy) * 1024, &i, &t); const char *p = (e->s ? e->s : "") + i; while (t-- > 0 && *p) p = g_utf8_next_char(p); g_object_unref(l); return p - (e->s ? e->s : ""); }
static bool ed_ins(struct ed *e, const char *t) { if (e->ro) return false; char *c = g_strdup(t); if (!e->multi) { c[strcspn(c, "\r\n")] = 0; } char *v = g_utf8_make_valid(c, -1); g_free(c); int a = MIN(e->cur, e->anc), b = MAX(e->cur, e->anc); if (strlen(e->s) + strlen(v) > 100000) { g_free(v); return false; } char *n = g_strdup_printf("%.*s%s%s", a, e->s, v, e->s + b); e->cur = e->anc = a + strlen(v); g_free(v); g_free(e->s); e->s = n; return true; }
static char *clip_get(void); static void clip_put(const char *s, int n);
static bool word(const char *p) { gunichar c = g_utf8_get_char(p); return g_unichar_isalnum(c) || c == '_'; }
/* true: the text changed */
static bool ed_key(struct ed *e, xkb_keysym_t k, const char *u, bool ctrl, bool shift, double w) {
	if (!e->s) ed_set(e, ""); int n = strlen(e->s), a = MIN(e->cur, e->anc), b = MAX(e->cur, e->anc), to = -1; const char *s = e->s; xkb_keysym_t lk = xkb_keysym_to_lower(k);
	if (ctrl && lk == XKB_KEY_a) { e->anc = 0; e->cur = n; return false; }
	if (ctrl && (lk == XKB_KEY_c || lk == XKB_KEY_x)) { if (a != b) clip_put(s + a, b - a); return lk == XKB_KEY_x && a != b && ed_ins(e, ""); }
	if (ctrl && lk == XKB_KEY_v) { char *c = clip_get(); bool r = c && ed_ins(e, c); g_free(c); return r; }
	if (ctrl && lk == XKB_KEY_u) { e->anc = 0; e->cur = n; return n && ed_ins(e, ""); }
	if (k == XKB_KEY_Left) { if (a != b && !shift) to = a; else { to = e->cur; if (ctrl) { while (to > 0 && !word(g_utf8_prev_char(s + to))) to = g_utf8_prev_char(s + to) - s; while (to > 0 && word(g_utf8_prev_char(s + to))) to = g_utf8_prev_char(s + to) - s; } else if (to > 0) to = g_utf8_prev_char(s + to) - s; } }
	else if (k == XKB_KEY_Right) { if (a != b && !shift) to = b; else { to = e->cur; if (ctrl) { while (to < n && word(s + to)) to = g_utf8_next_char(s + to) - s; while (to < n && !word(s + to)) to = g_utf8_next_char(s + to) - s; } else if (to < n) to = g_utf8_next_char(s + to) - s; } }
	else if (k == XKB_KEY_Home) { to = e->cur; if (ctrl || !e->multi) to = 0; else while (to > 0 && s[to - 1] != '\n') to--; } else if (k == XKB_KEY_End) { to = e->cur; if (ctrl || !e->multi) to = n; else while (to < n && s[to] != '\n') to++; }
	else if ((k == XKB_KEY_Up || k == XKB_KEY_Down) && e->multi) { PangoLayout *l = ed_lay(e, w); PangoRectangle r; pango_layout_get_cursor_pos(l, e->cur, &r, NULL); g_object_unref(l); double y = (k == XKB_KEY_Up ? r.y - r.height / 2 : r.y + r.height * 3 / 2) / 1024.0; to = y < 0 ? 0 : ed_at(e, r.x / 1024.0 - e->sx, y - e->sy, w); }
	if (to >= 0) { e->cur = to; if (!shift) e->anc = to; return false; }
	if (e->ro) return false;
	if (k == XKB_KEY_BackSpace || k == XKB_KEY_Delete) { if (a == b) { int o = e->cur; bool back = k == XKB_KEY_BackSpace; ed_key(e, back ? XKB_KEY_Left : XKB_KEY_Right, "", ctrl, true, w); if (e->cur == o) return false; } return ed_ins(e, ""); }
	if ((k == XKB_KEY_Return || k == XKB_KEY_KP_Enter) && e->multi) return ed_ins(e, "\n");
	if (!ctrl && u && (unsigned char)*u >= 0x20 && *u != 0x7f) return ed_ins(e, u);
	return false;
}

/* ---------- clipboard ---------- */
static struct wl_data_offer *sel_offer; static struct wl_data_source *clip_src; static char *clip_own;
static void of_mime(void *d, struct wl_data_offer *o, const char *m) { (void)d; (void)o; (void)m; }
static void of_u32(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener of_l = { of_mime, of_u32, of_u32 };
static void dd_offer(void *d, struct wl_data_device *v, struct wl_data_offer *o) { (void)d; (void)v; wl_data_offer_add_listener(o, &of_l, NULL); }
static void dd_enter(void *d, struct wl_data_device *v, uint32_t s, struct wl_surface *f, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o) { (void)d; (void)v; (void)s; (void)f; (void)x; (void)y; if (o) wl_data_offer_destroy(o); }
static void dd_leave(void *d, struct wl_data_device *v) { (void)d; (void)v; }
static void dd_motion(void *d, struct wl_data_device *v, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)v; (void)t; (void)x; (void)y; }
static void dd_sel(void *d, struct wl_data_device *v, struct wl_data_offer *o) { (void)d; (void)v; if (sel_offer && sel_offer != o) wl_data_offer_destroy(sel_offer); sel_offer = o; }
static const struct wl_data_device_listener dd_l = { dd_offer, dd_enter, dd_leave, dd_motion, dd_leave, dd_sel };
static void src_target(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void src_send(void *d, struct wl_data_source *s, const char *m, int fd) { (void)d; (void)s; (void)m; size_t n = clip_own ? strlen(clip_own) : 0, k = 0; while (k < n) { ssize_t w = write(fd, clip_own + k, n - k); if (w <= 0) break; k += w; } close(fd); }
static void src_cancel(void *d, struct wl_data_source *s) { (void)d; if (s == clip_src) clip_src = NULL; wl_data_source_destroy(s); }
static void src_nop(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void src_act(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }
static const struct wl_data_source_listener src_l = { src_target, src_send, src_cancel, src_nop, src_nop, src_act };
static void clip_put(const char *s, int n) { g_free(clip_own); clip_own = g_strndup(s, n); if (!G.ddev) return; clip_src = wl_data_device_manager_create_data_source(G.ddm); wl_data_source_add_listener(clip_src, &src_l, NULL); static const char *mt[] = { "text/plain;charset=utf-8", "text/plain", "UTF8_STRING", "STRING", "TEXT" }; for (int i = 0; i < 5; i++) wl_data_source_offer(clip_src, mt[i]); if (g_str_has_prefix(clip_own, "BEGIN:VCALENDAR")) wl_data_source_offer(clip_src, "text/calendar"); wl_data_device_set_selection(G.ddev, clip_src, last_serial); }
static char *clip_get(void) {
	if (clip_src) return g_strdup(clip_own); if (!sel_offer) return NULL; int fd[2]; if (pipe2(fd, O_CLOEXEC) < 0) return NULL;
	wl_data_offer_receive(sel_offer, "text/plain;charset=utf-8", fd[1]); close(fd[1]); wl_display_flush(G.dpy); GString *o = g_string_new(NULL); char b[4096]; double end = ms() + 1500;
	for (;;) { struct pollfd p = { fd[0], POLLIN, 0 }; int t = end - ms(); if (t <= 0 || poll(&p, 1, t) <= 0) break; ssize_t n = read(fd[0], b, sizeof b); if (n <= 0 || o->len > 4000000) break; g_string_append_len(o, b, n); }
	close(fd[0]); return g_string_free(o, FALSE);
}

/* ---------- running other programs ---------- */
static void spawn(const char *const av[]) { char **e = g_get_environ(); GPid p; if (g_spawn_async(NULL, (char **)av, e, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &p, NULL)) (void)p; g_strfreev(e); }
static char *ask_out(const char *const av[]) { char *o = NULL; int st; if (!g_spawn_sync(NULL, (char **)av, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &o, NULL, &st, NULL) || st) { g_free(o); return NULL; } g_strchomp(o); if (!*o) { g_free(o); return NULL; } return o; }
static char *ask_file(bool save, const char *title, const char *name) { char *t = g_strconcat("--title=", title, NULL), *n = g_strdup_printf("--filename=%s/%s", g_get_home_dir(), name ? name : ""); const char *av[] = { "wayhorn-dialog", "--file-selection", t, n, "--file-filter=Calendar Files (*.ics)|*.ics", "--file-filter=All Files (*.*)|*", save ? "--save" : NULL, "--confirm-overwrite", NULL }; char *r = ask_out(av); g_free(t); g_free(n); return r; }
static void say(const char *title, const char *t);
static void mail_items(GPtrArray *v, const char *subj, const char *to) {
	char *d = g_strdup_printf("%s/wayhorn-calendar-%d", g_get_user_runtime_dir(), (int)getpid()); g_mkdir_with_parents(d, 0700); char *f = g_build_filename(d, "CalendarItem.ics", NULL), *s = ics_write(NULL, v, true, false, true); put_file(f, s);
	const char *av[12] = { "xdg-email", "--subject", subj, "--attach", f, to, NULL }; char *x = g_find_program_in_path("xdg-email"); if (x) spawn(av); else say(APP, "There is no program to send e-mail with (xdg-email)."); g_free(x); g_free(s); g_free(f); g_free(d);
}

/* ---------- popups: menus, lists, the small calendar ---------- */
struct mi { char t[140], key[24]; int act, arg; bool sep, off, chk; cairo_surface_t *ic; const double *rgb; };
static struct { struct wl_surface *s; struct xdg_surface *xs; struct xdg_popup *xp; struct win *win; struct mi it[64]; int n, w, h, hov, kind, id; bool conf, open; int64_t month, day; } P;   /* kind 0 menu, 1 list, 2 calendar */
static int bar_menu = -1;
static struct win *pop_win(void) { return P.open ? P.win : NULL; }
static struct mi *add(int act, int arg, const char *t, const char *key) { if (P.n >= 64) return &P.it[63]; struct mi *m = &P.it[P.n++]; memset(m, 0, sizeof *m); m->act = act; m->arg = arg; S(m->t, "%s", t); if (key) S(m->key, "%s", key); return m; }
static double it_h(void) { return P.kind ? 19 : 22; }
static double it_y(int i) { double y = P.kind ? 1 : 3; for (int k = 0; k <= i; k++) y += (P.it[k].sep ? 8 : 0) + (k < i ? it_h() : 0); return y; }
static void mini(cairo_t *cr, double x, double y, int64_t mon, int64_t sel, bool bold); static int64_t mini_hit(double x, double y, int64_t mon, int *arrow);
static void draw_pop(cairo_t *cr) {
	cairo_set_source_rgb(cr, .59, .59, .59); cairo_paint(cr);
	if (P.kind == 2) { rgb(cr, 1, 1, P.w - 2, P.h - 2, 255, 255, 255); mini(cr, 12, 6, P.month, P.day, false); return; }
	if (P.kind) rgb(cr, 1, 1, P.w - 2, P.h - 2, 255, 255, 255); else { ui_set_face(cr); cairo_rectangle(cr, 1, 1, P.w - 2, P.h - 2); cairo_fill(cr); rgb(cr, 28, 1, 1, P.h - 2, 227, 227, 227); }
	for (int i = 0; i < P.n; i++) {
		struct mi *m = &P.it[i]; double y = it_y(i), g = m->off ? .55 : 0; bool hot = i == P.hov && !m->off;
		if (P.kind) { if (hot) rgb(cr, 1, y, P.w - 2, 19, 51, 153, 255); double x = 5; if (m->rgb) { double f[3]; tint(m->rgb, f, NULL); flat(cr, f, 4, y + 3, 16, 13); x = 26; } ui_text(cr, ui_font, m->t, x, y + 2, P.w - x - 4, 0, hot, hot, hot, 1, false); continue; }
		if (m->sep) rgb(cr, 30, y - 5, P.w - 34, 1, 220, 220, 220); if (hot) ui_glass_hover(cr, 3, y, P.w - 6, 22, 3, 0);
		if (m->chk) { cairo_new_path(cr); dk_text_src(cr, .1, .14, .48); cairo_set_line_width(cr, 1.7); cairo_move_to(cr, 10, y + 11); cairo_line_to(cr, 13, y + 15); cairo_line_to(cr, 19, y + 6); cairo_stroke(cr); } else if (m->ic) icon(cr, m->ic, 7, y + 3);
		ui_text_mn(cr, ui_font, m->t, 36, y + 3, P.w - 50, 0, g, g, g, 1, false); if (*m->key) textg(cr, ui_font, m->key, 36, y + 3, P.w - 55, 2, g);
	}
}
static void close_pop(void) { if (!P.open) return; xdg_popup_destroy(P.xp); xdg_surface_destroy(P.xs); wl_surface_destroy(P.s); if (ptr_surf == P.s) ptr_surf = NULL; P.open = false; bar_menu = -1; redraw(); }
static void pp_conf(void *d, struct xdg_popup *x, int32_t a, int32_t b, int32_t c, int32_t e) { (void)d; (void)x; (void)a; (void)b; (void)c; (void)e; }
static void pp_done(void *d, struct xdg_popup *x) { (void)d; (void)x; close_pop(); }
static const struct xdg_popup_listener pp_l = { .configure = pp_conf, .popup_done = pp_done };
static void pxs_conf(void *d, struct xdg_surface *xs, uint32_t s) { (void)d; xdg_surface_ack_configure(xs, s); P.conf = true; paint_to(P.s, P.w, P.h, draw_pop); }
static const struct xdg_surface_listener pxs_l = { pxs_conf };
static void pop_begin(int kind, int id) { close_pop(); memset(&P, 0, sizeof P); P.kind = kind; P.id = id; P.hov = -1; }
static void pop_show(struct win *w, double x, double y, double aw, double ah) {
	if (P.kind == 2) { P.w = 186; P.h = 146; } else { if (!P.n) return; double m = P.kind ? aw : 120; for (int i = 0; i < P.n; i++) { char b[160]; double t = ui_text_width(ui_font, ui_strip_mn(P.it[i].t, b, sizeof b)) + (P.kind ? P.it[i].rgb ? 34 : 14 : 62) + (*P.it[i].key ? ui_text_width(ui_font, P.it[i].key) + 30 : 0); if (t > m) m = t; } P.w = m; P.h = it_y(P.n - 1) + it_h() + (P.kind ? 1 : 3); }
	P.win = w; P.s = wl_compositor_create_surface(G.comp); P.xs = xdg_wm_base_get_xdg_surface(G.wm, P.s); xdg_surface_add_listener(P.xs, &pxs_l, NULL); struct xdg_positioner *o = xdg_wm_base_create_positioner(G.wm);
	xdg_positioner_set_size(o, P.w, P.h); xdg_positioner_set_anchor_rect(o, x, y, fmax(1, aw), fmax(1, ah)); xdg_positioner_set_anchor(o, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT); xdg_positioner_set_gravity(o, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT); xdg_positioner_set_constraint_adjustment(o, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
	P.xp = xdg_surface_get_popup(P.xs, w->xs, o); xdg_positioner_destroy(o); xdg_popup_add_listener(P.xp, &pp_l, NULL); xdg_popup_grab(P.xp, G.seat, last_serial); wl_surface_commit(P.s); P.open = true; redraw();
}

/* ---------- the fields of the Details pane and of the dialogs ---------- */
enum { T_LABEL, T_SEC, T_EDIT, T_COMBO, T_CHECK, T_RADIO, T_DATE, T_TIME, T_BTN, T_LINE, T_ICON, T_LIST, T_BAR };
struct fld { int id, type, al; double x, y, w, h; char t[300]; struct ed *e; bool on, off, box, def; cmin v; const double *rgb; cairo_surface_t *ic; };
static struct fld FL[2][72]; static int nF[2];            /* 0: the Details pane, 1: the dialog on top */
static struct fld *field(int f, int id, int type, double x, double y, double w, double h, const char *t) { struct fld *q = &FL[f][nF[f] < 71 ? nF[f]++ : 71]; memset(q, 0, sizeof *q); q->id = id; q->type = type; q->x = x; q->y = y; q->w = w; q->h = h; if (t) S(q->t, "%s", t); return q; }
static int hot_f, press_f; static int seg, typed; static struct win *hot_win;
static int segs(const struct fld *f, int s, char *b, size_t n, const char **sep) {   /* the parts of a date or time box, in their order */
	struct tm t = tm_of(f->v); *sep = "";
	if (f->type == T_TIME) { if (s == 0) { snprintf(b, n, "%02d", h12 ? (t.tm_hour + 11) % 12 + 1 : t.tm_hour); *sep = ":"; return 'H'; } if (s == 1) { snprintf(b, n, "%02d", t.tm_min); *sep = h12 ? " " : ""; return 'M'; } if (s == 2 && h12) { snprintf(b, n, t.tm_hour < 12 ? "AM" : "PM"); return 'p'; } return 0; }
	if (s > 2) return 0;
	int k = ymd_order ? "ymd"[s] : md_order ? "mdy"[s] : "dmy"[s]; snprintf(b, n, k == 'y' ? "%04d" : "%02d", k == 'y' ? t.tm_year + 1900 : k == 'm' ? t.tm_mon + 1 : t.tm_mday); if (s < 2) *sep = ymd_order ? "-" : "/"; return k;
}
static cmin seg_step(cmin v, int k, int by, int set) {     /* by: one up or down; set >= 0: a typed value */
	struct tm t = tm_of(v); int y = t.tm_year + 1900, m = t.tm_mon + 1, d = t.tm_mday, h = t.tm_hour, i = t.tm_min;
	if (k == 'H') { if (set >= 0) h = h12 ? (set % 12) + (h >= 12 ? 12 : 0) : MIN(set, 23); else h = (h + by + 24) % 24; } else if (k == 'M') { if (set >= 0) i = MIN(set, 59); else i = by > 0 ? (i / 5 * 5 + 5) % 60 : ((i + 4) / 5 * 5 + 55) % 60; } else if (k == 'p') h = (h + 12) % 24;
	else if (k == 'y') { y = set >= 0 ? set : y + by; if (y < 1900) y = 1900; if (y > 2199) y = 2199; } else if (k == 'm') m = set >= 0 ? CLAMP(set, 1, 12) : (m + by + 11) % 12 + 1; else if (k == 'd') { int n = mdays(y, m); d = set >= 0 ? CLAMP(set, 1, n) : (d + by - 1 + n) % n + 1; }
	if (d > mdays(y, m)) d = mdays(y, m); return days_civil(y, m, d) * DAY + h * 60 + i;
}
static void draw_fields(cairo_t *cr, int fi, struct win *w) {
	for (int i = 0; i < nF[fi]; i++) {
		struct fld *f = &FL[fi][i]; bool hot = hot_win == w && f->id && hot_f == f->id && !f->off, dn = hot && press_f == f->id && mdown, fc = foc_win == w && f->id && foc == f->id; double g = f->off ? .5 : 0, ty = f->y + (f->h - 15) / 2;
		switch (f->type) {
		case T_LABEL: if (f->h > 30) { char *s = f->t; double y = f->y; while (*s && y + 14 <= f->y + f->h) { char ln[300]; int n = 0, br = 0; while (s[n] && s[n] != '\n') { ln[n] = s[n]; ln[n + 1] = 0; if (s[n] == ' ') br = n; if (ui_text_width(ui_font, ln) > f->w) { if (br) n = br; break; } n++; } ln[n] = 0; textg(cr, ui_font, ln, f->x, y, f->w + 4, f->al, g); s += n; while (*s == ' ' || *s == '\n') { if (*s++ == '\n') break; } y += 15; } }
			else if (f->on) textg(cr, ui_font_bold, f->t, f->x, ty, f->w, f->al, g); else if (f->id) ui_text(cr, ui_font, f->t, f->x, ty, f->w, f->al, 0, hot ? .6 : .4, hot ? 1 : .8, 1, false); else textg(cr, ui_font, f->t, f->x, ty, f->w, f->al, g); break;
		case T_SEC: { textg(cr, f->on ? ui_font_bold : ui_font, f->t, f->x, ty, f->w, 0, 0); double tw = ui_text_width(f->on ? ui_font_bold : ui_font, f->t); rgb(cr, f->x + tw + 5, f->y + f->h / 2, f->w - tw - 5, 1, 160, 170, 185); break; }
		case T_EDIT: if (f->al) box(cr, f->x, f->y, f->w, f->h, .67, .68, .7); else ui_list_box(cr, f->x, f->y, f->w, f->h); ed_draw(cr, f->e, f->x + 4, f->y + (f->e->multi || f->h > 40 ? 4 : ty - f->y), f->w - 8, f->e->multi ? f->h - 7 : 17, fc, g); break;
		case T_COMBO: ui_combo_frame(cr, f->x, f->y, f->w, f->h, !f->off, hot, P.open && P.win == w && P.id == f->id); { double x = f->x + 5; if (f->rgb) { double c[3]; tint(f->rgb, c, NULL); flat(cr, c, f->x + 4, f->y + 4, 15, f->h - 8); x += 18; } textg(cr, ui_font, f->t, x, ty, f->w - (x - f->x) - 20, 0, g); } break;
		case T_CHECK: ui_checkbox(cr, f->x, f->y + (f->h - 13) / 2, f->on, !f->off, hot, dn); textg(cr, ui_font, f->t, f->x + 17, ty, f->w - 17, 0, g); break;
		case T_RADIO: ui_radio(cr, f->x, f->y + (f->h - 13) / 2, f->on, !f->off, hot, dn); textg(cr, ui_font, f->t, f->x + 17, ty, f->w - 17, 0, g); break;
		case T_BTN: ui_button_frame(cr, f->x, f->y, f->w, f->h, ui_button_state(!f->off, hot, dn, f->def)); textg(cr, ui_font, f->t, f->x, ty, f->w, 1, g); break;
		case T_LINE: rgb(cr, f->x, f->y, f->w, 1, 213, 223, 229); break;
		case T_ICON: icon(cr, f->ic, f->x, f->y); break;
		case T_BAR: ui_list_box(cr, f->x, f->y, f->w, f->h); { double t = fmod(ms() / 1500, 1) * (f->w + 80) - 80, a = fmax(0, t), b = fmin(f->w, t + 80); if (b > a + 2) rgb(cr, f->x + a + 1, f->y + 1, b - a - 2, f->h - 2, 60, 190, 80); } break;
		case T_DATE: case T_TIME: {
			box(cr, f->x, f->y, f->w, f->h, .89, .89, .92); rgb(cr, f->x + 1, f->y + 1, f->w - 2, f->h - 2, 255, 255, 255); double x = f->x + 3; if (f->box) { ui_checkbox(cr, f->x + 4, f->y + (f->h - 13) / 2, f->on, !f->off, hot, dn); x += 19; } bool en = !f->off && (!f->box || f->on); char b[16]; const char *sp; double gg = en ? 0 : .55;
			for (int s = 0, k; (k = segs(f, s, b, sizeof b, &sp)); s++) { double tw = ui_text_width(ui_font, b); bool cur = fc && en && seg == s; if (cur) rgb(cr, x - 1, ty, tw + 2, 15, 51, 153, 255); ui_text(cr, ui_font, b, x, ty, tw + 6, 0, cur ? 1 : gg, cur ? 1 : gg, cur ? 1 : gg, 1, false); x += tw + 1; textg(cr, ui_font, sp, x, ty, 10, 0, gg); x += ui_text_width(ui_font, sp) + (*sp ? 1 : 0); }
			if (f->type == T_DATE) { if (hot && en) ui_glass_hover(cr, f->x + f->w - 30, f->y + 1, 29, f->h - 2, 2, 0); double cx = f->x + f->w - 26, cy = f->y + (f->h - 11) / 2; box(cr, cx, cy, 11, 11, .45, .5, .6); rgb(cr, cx + 1, cy + 1, 9, 2, 120, 140, 180); for (int q = 0; q < 9; q++) rgb(cr, cx + 2 + q % 3 * 3, cy + 4 + q / 3 * 2, 1, 1, 110, 120, 140); tri(cr, f->x + f->w - 11, f->y + f->h / 2 - 2, 2, .3); }
			else { for (int q = 0; q < 2; q++) { double by = f->y + 2 + q * (f->h - 4) / 2; ui_button_frame(cr, f->x + f->w - 17, by, 15, (f->h - 4) / 2, ui_button_state(en, hot && in(f->x + f->w - 17, by, 15, (f->h - 4) / 2), false, false)); tri(cr, f->x + f->w - 13, by + 3, q ? 2 : 3, .2); } }
			break; }
		}
	}
}
static struct fld *fget(int fi, int id) { for (int i = 0; i < nF[fi]; i++) if (FL[fi][i].id == id) return &FL[fi][i]; return NULL; }
static int fhit(int fi) { for (int i = nF[fi]; i-- > 0;) { struct fld *f = &FL[fi][i]; if (f->id && in(f->x, f->y, f->w, f->h)) return f->id; } return 0; }

/* ---------- the chosen item ---------- */
enum { F_TITLE = 1, F_LOC, F_CAL, F_URL, F_URLGO, F_ALL, F_SD, F_ST, F_ED, F_ET, F_REC, F_REM, F_ATTB, F_ATT, F_INV, F_NOTES, F_DONE, F_PRIO, F_TSD, F_TDD, F_TREM, F_RD, F_RT, F_NAME, F_COLOR, F_EVERY, F_KREM, F_KTASK, F_SYNC, F_PAUTO, F_STOP, F_PUB, F_ATT0 = 40, F_FIND = 60,
	K_OK = 100, K_CANCEL, K_1, K_2, K_3, K_4, K_5, K_6, K_7, K_8, K_9, K_10, K_11, K_12, K_13, K_14, K_DAY0 = 130, K_ROW0 = 140 };
static bool recurring(void) { return si && si->rrule && !si->has_recid; }
static cmin cur_a(void) { return si && si->has_start ? loc_of(si, recurring() ? so : si->start) : 0; }
static cmin cur_b(void) { return si->task ? si->end : cur_a() + (si->end - si->start); }
static void bind_ed(void) { ed_set(&e_title, sel_cal ? sel_cal->name : si ? si->title : ""); ed_set(&e_loc, si ? si->loc : ""); ed_set(&e_url, si ? si->url : ""); ed_set(&e_notes, si ? si->notes : ""); ed_set(&e_att, ""); e_notes.cur = e_notes.anc = 0; det_scroll = 0; }
static void set_title(void) { char t[300]; S(t, APP "%s%s", sel_cal || sc ? " - " : "", sel_cal ? sel_cal->name : sc ? sc->name : ""); if (M.top) xdg_toplevel_set_title(M.top, t); }
static void choose(struct calr *c, struct item *it, cmin occ) { if (foc_win == &M) { foc = 0; foc_win = NULL; } sc = c; si = it; so = occ; sel_cal = NULL; series = false; slot = -1; bind_ed(); set_title(); redraw(); }
static void choose_cal(struct calr *c) { choose(NULL, NULL, 0); sel_cal = c; bind_ed(); set_title(); }
static void to_local_zone(struct item *it) { if (it->allday || !zone(it->tzid)) return; cmin a = loc_of(it, it->start), d = it->end - it->start; it->start = a; it->end = a + d; if (it->has_recid) it->recid = loc_of(it, it->recid); set_str(&it->tzid, g_strdup(local_id)); }
static void detach_occ(void) {                            /* this occurrence becomes an item of its own */
	struct item *n = item_copy(si); set_str(&n->rrule, NULL); g_array_set_size(n->ex, 0); cmin d = n->end - n->start; n->has_recid = true; n->recid = so; n->start = so; n->end = so + d; g_ptr_array_add(sc->items, n); mark(sc); struct calr *c = sc; choose(c, n, so);
}
static void rule_follow(struct item *it, cmin old) {      /* a series moved to another day keeps its rule in step: MO becomes TU */
	int64_t a = day_of(old), b = day_of(it->start); if (a == b || !it->rrule) return; static const char *wn[] = { "SU", "MO", "TU", "WE", "TH", "FR", "SA" }; int y, m, d, y1, m1, d1; civil_days(a, &y1, &m1, &d1); civil_days(b, &y, &m, &d);
	char **p = g_strsplit(it->rrule, ";", -1);
	for (int i = 0; p[i]; i++) {
		if (!g_ascii_strncasecmp(p[i], "BYDAY=", 6) && !strpbrk(p[i] + 6, ",")) { char *q; long n = strtol(p[i] + 6, &q, 10); if (wd_code(q) == wday_of(a)) { char t[24]; if (n > 0) n = (d - 1) / 7 + 1; if (n) S(t, "BYDAY=%ld%s", n, wn[wday_of(b)]); else S(t, "BYDAY=%s", wn[wday_of(b)]); g_free(p[i]); p[i] = g_strdup(t); } }
		else if (!g_ascii_strncasecmp(p[i], "BYDAY=", 6) && !strpbrk(p[i] + 6, "0123456789")) { GString *g = g_string_new("BYDAY="); char **e = g_strsplit(p[i] + 6, ",", -1); for (int j = 0; e[j]; j++) { int w = wd_code(e[j]); if (w >= 0) g_string_append_printf(g, "%s%s", g->len > 6 ? "," : "", wn[((w + b - a) % 7 + 7) % 7]); } g_strfreev(e); g_free(p[i]); p[i] = g_string_free(g, FALSE); }
		else if (!g_ascii_strncasecmp(p[i], "BYMONTHDAY=", 11) && atoi(p[i] + 11) == d1) { g_free(p[i]); p[i] = g_strdup_printf("BYMONTHDAY=%d", d); } else if (!g_ascii_strncasecmp(p[i], "BYMONTH=", 8) && atoi(p[i] + 8) == m1 && !strchr(p[i], ',')) { g_free(p[i]); p[i] = g_strdup_printf("BYMONTH=%d", m); }
	}
	set_str(&it->rrule, g_strjoinv(";", p)); g_strfreev(p);
}
static void move_to(cmin a, cmin b) {                     /* the chosen appointment, or its series, now from a to b (local) */
	if (b < a) b = a + (si->allday ? DAY : 0);
	if (!recurring()) { if (zone(si->tzid)) to_local_zone(si); si->start = a; si->end = b; so = a; } else {
		cmin old = si->start, ns = own_of(si, a), dl = ns - so; si->start += dl; si->end = si->start + (b - a); so = ns; rule_follow(si, old);
		for (guint i = 0; i < si->ex->len; i++) g_array_index(si->ex, cmin, i) += dl; for (guint i = 0; i < sc->items->len; i++) { struct item *o = sc->items->pdata[i]; if (o != si && o->has_recid && !strcmp(o->uid, si->uid)) o->recid += dl; }
	}
	mark(sc); redraw();
}
static struct calr *write_cal(void) { if (sel_cal && !sel_cal->url) return sel_cal; if (sc && !sc->url) return sc; for (guint i = 0; i < cals->len; i++) { struct calr *c = cals->pdata[i]; if (!c->url && c->on) return c; } for (guint i = 0; i < cals->len; i++) { struct calr *c = cals->pdata[i]; if (!c->url) { c->on = true; return c; } } char n[200]; struct passwd *pw = getpwuid(getuid()); char *g = pw && pw->pw_gecos ? g_strndup(pw->pw_gecos, strcspn(pw->pw_gecos, ",")) : g_strdup(""); if (!*g) { g_free(g); g = g_strdup(pw ? pw->pw_name : "My"); } char *u = g_utf8_strup(g, g_utf8_next_char(g) - g); S(n, "%s%s's Calendar", u, *g ? g_utf8_next_char(g) : ""); g_free(u); g_free(g); struct calr *c = cal_new(n); g_ptr_array_add(cals, c); mark(c); return c; }
static void focus_title(void) { C.det = 1; foc = F_TITLE; foc_win = &M; e_title.anc = 0; e_title.cur = strlen(e_title.s); }
static void new_appt(cmin a, bool all) { struct calr *c = write_cal(); struct item *it = item_new(false); it->uid = new_uid(); set_str(&it->title, g_strdup("New Appointment")); it->has_start = it->has_end = true; it->allday = all; it->start = all ? day_of(a) * DAY : a; it->end = it->start + (all ? DAY : C.len); if (!all) it->tzid = g_strdup(local_id); it->remind = C.rem; g_ptr_array_add(c->items, it); c->on = true; mark(c); choose(c, it, it->start); focus_title(); }
static void new_task(void) { struct calr *c = write_cal(); struct item *it = item_new(true); it->uid = new_uid(); set_str(&it->title, g_strdup("New Task")); it->allday = true; g_ptr_array_add(c->items, it); c->on = true; mark(c); choose(c, it, 0); focus_title(); }
static cmin default_time(void) { if (slot >= 0) return slot; cmin n = now_local(); return cur_day * DAY + ((n - day_of(n) * DAY) + 29) / 30 * 30 % DAY; }

/* the scope of a change to one of a series: asked once, then kept while the item stays chosen */
enum { ASK_EDIT, ASK_DROP, ASK_DEL, ASK_DELCAL, ASK_SAY, ASK_RULE }; static int ask_kind; static char ask_text[500]; static int ask_field; static double ask_px, ask_py; static cmin drop_a, drop_b;
static void open_ask(int kind, const char *title, const char *t); static void press_details(int id);
static bool need_scope(int id) { if (!recurring() || series || ro()) return false; ask_field = id; ask_px = px; ask_py = py; open_ask(ASK_EDIT, APP, "Do you want to change the entire series of the recurring appointment, or only change this occurrence?"); return true; }
static void del_item(bool all) {
	if (!si || ro()) return; struct calr *c = sc; struct item *it = si;
	if (all) { char *u = g_strdup(it->uid); bool one = it->has_recid; choose(NULL, NULL, 0); for (guint i = c->items->len; i-- > 0;) { struct item *o = c->items->pdata[i]; if (one ? o == it : !strcmp(o->uid, u)) g_ptr_array_remove_index(c->items, i); } g_free(u); }
	else if (it->has_recid) { cmin l = loc_of(it, it->recid); for (guint i = 0; i < c->items->len; i++) { struct item *o = c->items->pdata[i]; if (!o->has_recid && o->rrule && !strcmp(o->uid, it->uid)) { cmin x = own_of(o, l); g_array_append_val(o->ex, x); } } choose(NULL, NULL, 0); g_ptr_array_remove(c->items, it); }
	else { g_array_append_val(it->ex, so); choose(NULL, NULL, 0); }
	mark(c); redraw();
}
static bool in_series(void) { if (!si->has_recid) return false; for (guint i = 0; i < sc->items->len; i++) { struct item *o = sc->items->pdata[i]; if (o->rrule && !o->has_recid && !strcmp(o->uid, si->uid)) return true; } return false; }
static void delete_sel(void) {
	char t[500];
	if (sel_cal) { S(t, "Do you want to delete the calendar '%s'?", sel_cal->name); open_ask(ASK_DELCAL, APP, t); return; }
	if (!si || ro()) return;
	if (recurring()) { S(t, "Do you want to delete the entire series of the recurring appointment '%s', or only delete this occurrence?", si->title); open_ask(ASK_DEL, APP, t); } else del_item(!in_series());
}
static void copy_sel(void) { if (!si) return; GPtrArray *v = g_ptr_array_new(); struct item *n = item_copy(si); set_str(&n->rrule, NULL); g_array_set_size(n->ex, 0); if (recurring()) { cmin d = n->end - n->start; n->start = so; n->end = so + d; } n->has_recid = false; g_ptr_array_add(v, n); g_free(clip_item); clip_item = ics_write(NULL, v, true, true, true); clip_put(clip_item, strlen(clip_item)); g_ptr_array_free(v, TRUE); item_free(n); }
static void paste(void) {
	char *t = clip_get(); struct calr *tmp = cal_new("x"); struct calr *c = write_cal(); if (t && ics_read(tmp, t, NULL)) for (guint i = 0; i < tmp->items->len; i++) { struct item *n = item_copy(tmp->items->pdata[i]); set_str(&n->uid, new_uid()); n->has_recid = false;
		if (!n->task) { to_local_zone(n); cmin d = n->end - n->start, dl = (slot >= 0 && !n->allday ? slot : (slot >= 0 ? day_of(slot) : cur_day) * DAY + (n->start - day_of(n->start) * DAY)) - n->start; n->start += dl; n->end = n->start + d; for (guint j = 0; j < n->ex->len; j++) g_array_index(n->ex, cmin, j) += dl; }
		g_ptr_array_add(c->items, n); mark(c); choose(c, n, n->start); }
	cal_free(tmp); g_free(t);
}

/* ---------- the views ---------- */
#define TOP 51                                          /* below the menu bar (20) and the toolbar (31) */
#define NAVW 228
#define HR 40
static double detw(void) { return C.det ? 306 : 0; }
static double cx(void) { return C.nav ? NAVW : 0; }
static double cw(void) { return M.w - cx() - detw(); }
static double finding(void) { return e_find.s && *e_find.s ? 150 : 0; }
static int64_t week0(int64_t d, int first) { return d - (wday_of(d) - first + 7) % 7; }
static int64_t view0(int *n) { if (C.view == V_DAY) { *n = 1; return cur_day; } if (C.view == V_WORK) { *n = 5; return week0(cur_day, C.work); } *n = 7; return week0(cur_day, C.first); }
static bool col_occ(struct calr *c, struct item *it, cmin o, cmin a, cmin b, void *u) { struct occ x = { c, it, o, a, b, 0, 1 }; g_array_append_val((GArray *)u, x); return ((GArray *)u)->len < 20000; }
static int occ_cmp(const void *p, const void *q) { const struct occ *a = p, *b = q; bool x = a->it->allday || a->b - a->a >= DAY, y = b->it->allday || b->b - b->a >= DAY; if (x != y) return y - x; if (a->a != b->a) return a->a < b->a ? -1 : 1; if (a->b != b->b) return a->b > b->b ? -1 : 1; return g_utf8_collate(a->it->title, b->it->title); }
static GArray *collect(int64_t d0, int64_t d1) { GArray *g = g_array_new(FALSE, FALSE, sizeof(struct occ)); for (guint i = 0; i < cals->len; i++) { struct calr *c = cals->pdata[i]; if (c->on) for (guint j = 0; j < c->items->len; j++) expand(c, c->items->pdata[j], d0 * DAY, d1 * DAY, col_occ, g); } if (g->len > 1) qsort(g->data, g->len, sizeof(struct occ), occ_cmp); return g; }
struct hot { double x, y, w, h; struct occ o; int part; }; static struct hot hots[1500]; static int n_hot;   /* what the pointer can meet: part 0 body, 1 top edge, 2 bottom edge */
static void hot_add(double x, double y, double w, double h, const struct occ *o, int part) { if (n_hot < 1500) hots[n_hot++] = (struct hot){ x, y, w, h, *o, part }; }
static struct { bool on, moved; int part; struct occ o; cmin grab, a, b; double x, y; } dg;   /* an appointment being dragged */
static bool is_sel(const struct occ *o) { return si == o->it && (!recurring() || so == o->occ); }
static void draw_ev(cairo_t *cr, const struct occ *o, double x, double y, double w, double h, bool sel, bool time) {
	double f[3], b[3]; bool dk = ui_dark(); tint(o->c->rgb, f, b); if (w < 4) w = 4;
	if (sel) for (int i = 5; i > 0; i--) { cairo_set_source_rgba(cr, 0, 0, 0, .1); cairo_rectangle(cr, x + i, y + i, w, h); cairo_fill(cr); }
	cairo_pattern_t *p = cairo_pattern_create_linear(0, y, 0, y + h); cairo_pattern_add_color_stop_rgb(p, 0, f[0] * .3 + .7, f[1] * .3 + .7, f[2] * .3 + .7); cairo_pattern_add_color_stop_rgb(p, 1, f[0], f[1], f[2]); if (dk) flat(cr, f, x, y, w, h); else { if (sel) cairo_set_source_rgb(cr, f[0], f[1], f[2]); else cairo_set_source(cr, p); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); } cairo_pattern_destroy(p);
	if (!time) { cairo_set_source_rgb(cr, b[0], b[1], b[2]); cairo_rectangle(cr, x + 1, y + 1, 8, h - 2); cairo_fill(cr); }
	if (sel && dk) { flat(cr, (double[3]){ 1, 1, 1 }, x, y, w, 1); flat(cr, (double[3]){ 1, 1, 1 }, x, y + h - 1, w, 1); flat(cr, (double[3]){ 1, 1, 1 }, x, y, 1, h); flat(cr, (double[3]){ 1, 1, 1 }, x + w - 1, y, 1, h); } else if (sel) box(cr, x, y, w, h, .1, .1, .1); else box(cr, x, y, w, h, .5, .5, .5);
	double tx = x + (time ? 4 : 13), tw = w - (time ? 6 : 16); if (tw < 6) return; cairo_save(cr); cairo_rectangle(cr, x, y, w, h); cairo_clip(cr);
	char t[400], a[24]; const char *ti = *o->it->title ? o->it->title : "Unnamed item"; if (time && !o->it->allday && w > 100) { f_time(o->a, a, sizeof a); S(t, "%s %s", a, ti); } else S(t, "%s", ti);
	text(cr, t, tx, y + (h < 19 ? (h - 15) / 2 : 2), tw, 0); if (!time && h > 36 && *o->it->loc) textg(cr, ui_font, o->it->loc, tx, y + 18, tw, 0, .35); cairo_restore(cr);
}
static double strip_h(GArray *g, int64_t d0, int n, int *rows) {   /* the all-day strip: 25, and more when several fall on one day; rows: each one's line */
	int64_t busy[12] = { 0 }; int mx = 0; for (guint i = 0; i < g->len; i++) { struct occ *o = &g_array_index(g, struct occ, i); if (rows) rows[i] = -1; if (!o->it->allday && o->b - o->a < DAY) continue; int64_t a = MAX(day_of(o->a), d0) - d0, b = MIN(day_of(MAX(o->b - 1, o->a)), d0 + n - 1) - d0; if (b < a) continue; int64_t m = ((1LL << (b + 1)) - 1) & ~((1LL << a) - 1); int r = 0; while (r < 11 && (busy[r] & m)) r++; busy[r] |= m; if (rows) rows[i] = r; if (r + 1 > mx) mx = r + 1; }
	return mx < 1 ? 25 : MIN(mx, 6) * 20 + 5;
}
static double grid_y, grid_x, grid_cw, strip_y; static int64_t grid_d0; static int grid_n;   /* where the grid was drawn: for the pointer */
static double grid_h(void) { return M.h - grid_y; }
static void draw_days(cairo_t *cr, double X, double Y, double W, double H, int64_t d0, int n, double scroll, bool prn) {
	GArray *g = collect(d0, d0 + n); int *rows = g_new(int, g->len + 1); double sh = strip_h(g, d0, n, rows), gx = X + 26, sbw = prn ? 0 : 17, w = (W - 26 - sbw) / n, gy = Y + 26 + sh; char t[120]; int64_t today = day_of(now_local());
	if (!prn) { grid_y = gy; grid_x = gx; grid_cw = w; strip_y = Y + 25; grid_d0 = d0; grid_n = n; }
	rgb(cr, X, Y, W, H, 255, 255, 255); rgb(cr, X, Y + 25, W, sh, 234, 245, 254);
	if (n == 1) { f_long(d0 * DAY, t, sizeof t); textg(cr, "Segoe UI 11", t, X, Y + 3, W, 1, 0); }
	else for (int i = 0; i < n; i++) { if (d0 + i == today && !prn) rgb(cr, gx + i * w, Y, w, 25, 240, 240, 240); fmt((d0 + i) * DAY, w > 90 ? md_order ? "%a, %b %-d" : "%a %-d %b" : "%a %-d", t, sizeof t); textg(cr, "Segoe UI 11", t, gx + i * w, Y + 3, w, 1, 0); }
	cairo_save(cr); cairo_rectangle(cr, X, gy, W - sbw, H - (gy - Y)); cairo_clip(cr); double hr = prn ? (H - (gy - Y)) / 24.0 : HR, y0 = gy - scroll;
	rgb(cr, gx, y0, w * n, C.d0 * hr, 240, 240, 240); rgb(cr, gx, y0 + C.d1 * hr, w * n, (24 - C.d1) * hr, 240, 240, 240);
	if (slot >= 0 && !slot_all && !prn && day_of(slot) >= d0 && day_of(slot) < d0 + n) rgb(cr, gx + (day_of(slot) - d0) * w, y0 + (slot % DAY) * hr / 60, w, hr / 2, 205, 228, 250);
	for (int h = 0; h < 24; h++) { double y = y0 + h * hr; rgb(cr, X + 3, y, W - sbw - 4, 1, 213, 216, 220); rgb(cr, gx, y + hr / 2, w * n, 1, 232, 234, 237); if (h12) S(t, "%d %s", (h + 11) % 12 + 1, h < 12 ? "a" : "p"); else S(t, "%d", h); textg(cr, h12 ? ui_font : ui_font_bold, t, X, y + 1, 24, 2, .6); }
	for (int d = 0; d < n; d++) {
		int col_end[24], nc = 0, first = 0; struct occ *v[600]; int nv = 0; cmin a0 = (d0 + d) * DAY, gend = 0;
		for (guint i = 0; i < g->len && nv < 600; i++) { struct occ *o = &g_array_index(g, struct occ, i); if (rows[i] >= 0 || o->a >= a0 + DAY || (o->b <= a0 && o->a < a0)) continue; v[nv++] = o; }
		#define FLUSH for (int k = first; k < nv0; k++) v[k]->ncol = nc;
		int nv0 = 0; for (; nv0 < nv; nv0++) { struct occ *o = v[nv0]; int a = MAX(o->a - a0, 0), b = MAX(MIN(o->b - a0, DAY), a + 30); if (a >= gend) { FLUSH; first = nv0; nc = 0; gend = 0; } int c = 0; while (c < nc && col_end[c] > a) c++; if (c == nc) { if (nc < 23) nc++; else c = 23; } col_end[c] = b; o->col = c; if (b > gend) gend = b; }
		FLUSH;
		for (int pass = 0; pass < 2; pass++) for (int k = 0; k < nv; k++) {
			struct occ *o = v[k]; bool s = !prn && is_sel(o); if (s != (pass == 1)) continue; if (s && dg.on && dg.moved) continue;
			double a = MAX(o->a - a0, 0), b = MIN(o->b - a0, DAY), ew = (w - (n == 1 ? 16 : 8)) / o->ncol, x = gx + d * w + (n == 1 ? 5 : 3) + o->col * ew, y = y0 + a * hr / 60, h = fmax((b - a) * hr / 60, hr / 2 - 1);
			draw_ev(cr, o, x, y, ew - (o->ncol > 1 ? 2 : 0), h, s, prn && h < 14); if (!prn) { hot_add(x, y, ew, h, o, 0); if (h > 18) { hot_add(x, y, ew, 4, o, 1); hot_add(x, y + h - 4, ew, 5, o, 2); } }
		}
	}
	if (dg.on && dg.moved && !dg.o.it->allday && !prn) for (int d = 0; d < n; d++) { cmin a0 = (d0 + d) * DAY; if (dg.a < a0 + DAY && (dg.b > a0 || dg.a == a0)) { struct occ o = dg.o; double a = MAX(dg.a - a0, 0), b = MIN(dg.b - a0, DAY); draw_ev(cr, &o, gx + d * w + 3, y0 + a * hr / 60, w - 6, fmax((b - a) * hr / 60, 19), true, false); } }
	if (today >= d0 && today < d0 + n && !prn) { cmin nw = now_local(); double y = y0 + (nw % DAY) * hr / 60; cairo_set_source_rgb(cr, .85, .2, .1); cairo_rectangle(cr, gx + (today - d0) * w, y, w, 1); cairo_fill(cr); }
	cairo_restore(cr);
	if (n > 1) for (int i = 0; i <= n; i++) { bool t0 = !prn && (d0 + i == today || d0 + i - 1 == today); if (t0) rgb(cr, gx + i * w - 1, Y, 2, H, 51, 153, 255); else rgb(cr, gx + i * w, Y, 1, H, 180, 180, 180); } else rgb(cr, gx - 1, gy, 1, H - (gy - Y), 213, 216, 220);
	rgb(cr, X, gy - 1, W, 1, 213, 216, 220);
	if (slot >= 0 && slot_all && !prn && day_of(slot) >= d0 && day_of(slot) < d0 + n) rgb(cr, gx + (day_of(slot) - d0) * w + 2, Y + 27, w - 4, sh - 4, 205, 228, 250);
	for (guint i = 0; i < g->len; i++) { if (rows[i] < 0 || rows[i] > 5) continue; struct occ *o = &g_array_index(g, struct occ, i); int64_t a = MAX(day_of(o->a), d0) - d0, b = MIN(day_of(MAX(o->b - 1, o->a)), d0 + n - 1) - d0; double x = gx + a * w + 3, ew = (b - a + 1) * w - 6, y = Y + 27 + rows[i] * 20; draw_ev(cr, o, x, y, ew, 19, !prn && is_sel(o), false); if (!prn) hot_add(x, y, ew, 19, o, 0); }
	if (!prn) { double vh = H - (gy - Y), th = fmax(30, (vh - 34) * vh / (24 * HR)), mx = 24 * HR - vh; ui_scrollbar_v(cr, X + W - 17, gy, vh, mx > 0 ? (vh - 34 - th) * scroll / mx : 0, th, in(X + W - 17, gy, 17, vh)); }
	g_free(rows); g_array_free(g, TRUE);
}
static double mon_x, mon_y, mon_w, mon_h; static int64_t mon_d0;
static void draw_month(cairo_t *cr, double X, double Y, double W, double H, int64_t day, bool prn) {
	int y, m, d; char t[120]; civil_days(day, &y, &m, &d); int64_t f = days_civil(y, m, 1), d0 = week0(f, C.first), today = day_of(now_local()); double w = W / 7, h = (H - 49) / 6;
	if (!prn) { mon_x = X; mon_y = Y + 49; mon_w = w; mon_h = h; mon_d0 = d0; }
	GArray *g = collect(d0, d0 + 42); rgb(cr, X, Y, W, H, 255, 255, 255); fmt(f * DAY, "%B %Y", t, sizeof t); textg(cr, "Segoe UI 11", t, X, Y + 2, W, 1, 0); rgb(cr, X, Y + 25, W, 24, 240, 240, 240);
	for (int i = 0; i < 7; i++) { fmt((d0 + i) * DAY, w > 95 ? "%A" : "%a", t, sizeof t); textg(cr, "Segoe UI 11", t, X + i * w, Y + 27, w, 1, 0); }
	for (int i = 0; i < 42; i++) {
		double x = X + i % 7 * w, yy = Y + 49 + i / 7 * h; int64_t q = d0 + i; int yy1, mm, dd; civil_days(q, &yy1, &mm, &dd); if (mm != m) rgb(cr, x, yy, w + 1, h + 1, 240, 240, 240);
		rgb(cr, x, yy, w, 1, 213, 216, 220); rgb(cr, x + w - 1, yy, 1, h, 213, 216, 220); S(t, "%d", dd); if (q == today && !prn) box(cr, x + w - 27, yy + 1, 26, 15, .9, 0, 0); textg(cr, ui_font, t, x, yy + 1, w - 7, 2, 0);
		int k = 0, tot = 0, room = fmax(1, (h - 20) / 21); for (guint j = 0; j < g->len; j++) { struct occ *o = &g_array_index(g, struct occ, j); if (o->a < (q + 1) * DAY && (o->b > q * DAY || o->a >= q * DAY)) tot++; }
		for (guint j = 0; j < g->len; j++) { struct occ *o = &g_array_index(g, struct occ, j); if (!(o->a < (q + 1) * DAY && (o->b > q * DAY || o->a >= q * DAY))) continue; if (k == room - (tot > room) && tot > room) { S(t, "+%d more", tot - k); textg(cr, ui_font, t, x + 6, yy + 19 + k * 21, w - 10, 0, .35); break; } if (k >= room) break; draw_ev(cr, o, x + 5, yy + 18 + k * 21, w - 11, 19, !prn && is_sel(o), true); if (!prn) hot_add(x + 5, yy + 18 + k * 21, w - 11, 19, o, 0); k++; }
		if (!prn && q == (dg.on && dg.moved ? day_of(dg.a) : cur_day)) { box(cr, x - 1, yy, w + 1, h + 1, .2, .6, 1); box(cr, x, yy + 1, w - 1, h - 1, .2, .6, 1); }
	}
	g_array_free(g, TRUE);
}

/* the small calendar: 23 x 15 cells */
static void mini(cairo_t *cr, double x, double y, int64_t mon, int64_t sel, bool bold) {
	int Y, m, d; char t[80]; civil_days(mon, &Y, &m, &d); int64_t f = days_civil(Y, m, 1), d0 = week0(f, C.first), today = day_of(now_local()); if (d0 == f) d0 -= 7; fmt(f * DAY, "%B %Y", t, sizeof t); text(cr, t, x + 14, y + 2, 133, 1); tri(cr, x + 5, y + 5, 0, 0); tri(cr, x + 152, y + 5, 1, 0);
	bool has[42] = { 0 }; if (bold) { GArray *g = collect(d0, d0 + 42); for (guint i = 0; i < g->len; i++) { struct occ *o = &g_array_index(g, struct occ, i); for (int64_t q = MAX(day_of(o->a), d0); q <= day_of(MAX(o->b - 1, o->a)) && q < d0 + 42; q++) has[q - d0] = true; } g_array_free(g, TRUE); }
	for (int i = 0; i < 7; i++) { fmt((d0 + i) * DAY, "%a", t, sizeof t); char *e = t; for (int k = 0; k < 2 && *e; k++) e = g_utf8_next_char(e); *e = 0; text(cr, t, x + i * 23, y + 24, 21, 2); }
	for (int i = 0; i < 42; i++) { int yy, mm, dd; civil_days(d0 + i, &yy, &mm, &dd); double X = x + i % 7 * 23, Z = y + 40 + i / 7 * 15; if (d0 + i == sel) { ui_glass_hover(cr, X, Z, 23, 15, 2, 1); } if (d0 + i == today) box(cr, X, Z, 23, 15, 0, .4, .8); S(t, "%d", dd); textg(cr, has[i] ? ui_font_bold : ui_font, t, X, Z, 21, 2, mm == m ? 0 : .45); }
}
static int64_t mini_hit(double x, double y, int64_t mon, int *ar) { *ar = 0; if (in(x - 2, y - 2, 20, 22)) { *ar = -1; return -1; } if (in(x + 143, y - 2, 20, 22)) { *ar = 1; return -1; } if (!in(x, y + 40, 161, 90)) return -1; int Y, m, d; civil_days(mon, &Y, &m, &d); int64_t f = days_civil(Y, m, 1), d0 = week0(f, C.first); if (d0 == f) d0 -= 7; return d0 + (int)((py - y - 40) / 15) * 7 + (int)((px - x) / 23); }
static int64_t add_months(int64_t day, int n) { int y, m, d; civil_days(day, &y, &m, &d); int t = y * 12 + m - 1 + n; y = t / 12; m = t % 12 + 1; if (d > mdays(y, m)) d = mdays(y, m); return days_civil(y, m, d); }
static void go_day(int64_t d) { cur_day = CLAMP(d, days_civil(1900, 1, 1), days_civil(2199, 12, 31)); mini_month = cur_day; slot = -1; redraw(); }

/* ---------- the left pane ---------- */
#define CAL_Y (TOP + 170)
#define TASK_Y (TOP + 322)
static void head(cairo_t *cr, double x, double y, double w, const char *t) { static const int c[4][4] = { { 0, 254, 254, 255 }, { 35, 229, 234, 245 }, { 36, 212, 219, 237 }, { 100, 225, 230, 246 } }; grad(cr, x, y, w, 24, c, 4); rgb(cr, x, y + 24, w, 1, 182, 188, 204); text(cr, t, x + 10, y + 5, w - 14, 0); }
static GPtrArray *tasks; struct tk { struct calr *c; struct item *it; };
static int tk_cmp(const void *p, const void *q) { const struct tk *a = *(struct tk *const *)p, *b = *(struct tk *const *)q; if (a->it->done != b->it->done) return a->it->done - b->it->done; int r = 0;
	if (C.sort == 1) r = (a->it->prio ? a->it->prio : 10) - (b->it->prio ? b->it->prio : 10); else if (C.sort == 3) r = g_utf8_collate(a->c->name, b->c->name); else if (C.sort == 0) { cmin x = a->it->has_end ? a->it->end : INT64_MAX, y = b->it->has_end ? b->it->end : INT64_MAX; r = x < y ? -1 : x > y; } return r ? r : g_utf8_collate(a->it->title, b->it->title); }
static void find_tasks(void) { if (!tasks) tasks = g_ptr_array_new_with_free_func(g_free); g_ptr_array_set_size(tasks, 0); cmin n = now_local(); for (guint i = 0; i < cals->len; i++) { struct calr *c = cals->pdata[i]; if (c->on) for (guint j = 0; j < c->items->len; j++) { struct item *it = c->items->pdata[j]; if (!it->task || (it->done && C.hide && it->done_at && n - it->done_at > (cmin)C.hide * DAY)) continue; struct tk *t = g_new(struct tk, 1); t->c = c; t->it = it; g_ptr_array_add(tasks, t); } } g_ptr_array_sort(tasks, tk_cmp); }
static void draw_nav(cairo_t *cr) {
	rgb(cr, 0, TOP, NAVW, M.h - TOP, 248, 250, 253); rgb(cr, 0, TOP + 25, NAVW, CAL_Y - TOP - 25, 255, 255, 255); head(cr, 0, TOP, NAVW, "Date"); mini(cr, 33, TOP + 34, mini_month, cur_day, true); head(cr, 0, CAL_Y, NAVW, "Calendars");
	cairo_save(cr); cairo_rectangle(cr, 0, CAL_Y + 25, NAVW, TASK_Y - CAL_Y - 25); cairo_clip(cr);
	for (guint i = 0; i < cals->len; i++) { struct calr *c = cals->pdata[i]; double y = CAL_Y + 26 + i * 20 - cal_scroll, tw = MIN(ui_text_width(ui_font, c->name), 158); if (c == sel_cal) ui_glass_hover(cr, 39, y, tw + 26, 18, 2, 1); double f[3], b[3]; pastel(c->rgb, f, b); rgb(cr, 22, y + 2, 15, 15, b[0] * 255, b[1] * 255, b[2] * 255); ui_checkbox(cr, 23, y + 3, c->on, true, in(20, y, 19, 19), false); icon(cr, c->url ? ic[I_SUB] : c->pub ? ic[I_PUB] : ic[I_CAL], 40, y + 1); if (c->error) ui_text(cr, ui_font, c->name, 59, y + 2, 160, 0, .75, 0, 0, 1, false); else text(cr, c->name, 59, y + 2, 160, 0); }
	cairo_restore(cr); head(cr, 0, TASK_Y, NAVW, "Tasks"); find_tasks(); cairo_save(cr); cairo_rectangle(cr, 0, TASK_Y + 25, NAVW, M.h - TASK_Y - 25); cairo_clip(cr); cmin n = now_local();
	for (guint i = 0; i < tasks->len; i++) { struct tk *t = tasks->pdata[i]; double y = TASK_Y + 28 + i * 21 - task_scroll, f[3], b[3]; if (y > M.h || y < TASK_Y) continue; if (t->it == si) ui_glass_hover(cr, 7, y, 200, 19, 2, 1); pastel(t->c->rgb, f, b); rgb(cr, 7, y + 2, 15, 15, b[0] * 255, b[1] * 255, b[2] * 255); ui_checkbox(cr, 8, y + 3, t->it->done, !t->c->url, in(6, y, 17, 19), false);
		bool late = !t->it->done && t->it->has_end && (t->it->allday ? t->it->end + DAY : loc_of(t->it, t->it->end)) <= n; const char *ti = *t->it->title ? t->it->title : "Unnamed item"; double tw = MIN(ui_text_width(ui_font, ti), 176); if (late) ui_text(cr, ui_font, ti, 26, y + 2, 178, 0, C.over[0], C.over[1], C.over[2], 1, false); else textg(cr, ui_font, ti, 26, y + 2, 178, 0, t->it->done ? .5 : 0); if (t->it->done) rgb(cr, 26, y + 10, tw, 1, 128, 128, 128); }
	cairo_restore(cr); rgb(cr, NAVW - 1, TOP, 1, M.h - TOP, 192, 192, 192);
}

/* ---------- the Details pane ---------- */
static const struct { const char *n; double c[3]; } pal[] = { { "Red", { 1, .8, .8 } }, { "Pink", { 1, .8, .93 } }, { "Purple", { .9, .8, 1 } }, { "Blue", { .8, .85, 1 } }, { "Light blue", { .8, .94, 1 } }, { "Blue green", { .8, .97, .94 } }, { "Green", { .8, 1, .8 } }, { "Lime green", { .91, 1, .8 } }, { "Yellow", { 1, 1, .8 } }, { "Orange", { 1, .9, .8 } }, { "Gray", { .84, .84, .84 } }, { "Light gray", { .93, .93, .93 } } };
static void fresh_color(double *o) {                      /* one no calendar has yet */
	static const int ord[] = { 6, 3, 9, 2, 1, 8, 5, 0, 7, 4 }; for (int k = 0; k < 10; k++) { const double *c = pal[ord[k]].c; bool used = false; for (guint i = 0; i < cals->len; i++) { double *q = ((struct calr *)cals->pdata[i])->rgb; used |= fabs(q[0] - c[0]) + fabs(q[1] - c[1]) + fabs(q[2] - c[2]) < .02; } if (!used || k == 9) { memcpy(o, c, 3 * sizeof *o); return; } }
}
static const int rem_v[] = { -1, 0, 5, 10, 15, 30, 60, 120, 240, DAY, 2 * DAY, 7 * DAY, 14 * DAY }, every_v[] = { 0, 15, 60, DAY, 7 * DAY }; static const char *every_n[] = { "No update", "Every 15 minutes", "Every hour", "Every day", "Every week" };
static const char *rec_name(const struct item *it) { if (!it->rrule) return "None"; static const char *a[] = { "FREQ=DAILY", "FREQ=WEEKLY", "FREQ=MONTHLY", "FREQ=YEARLY" }, *b[] = { "Every day", "Weekly", "Monthly", "Yearly" }; for (int i = 0; i < 4; i++) if (!g_ascii_strcasecmp(it->rrule, a[i])) return b[i]; return "Advanced"; }
static void rem_name(int m, char *b, size_t n) { if (m == 0) snprintf(b, n, "On start"); else f_dur(m, b, n); }
static void att_name(const char *l, char *b, size_t n) { const char *q = strstr(l, "CN="); if (q) { q += 3; bool qt = *q == '"'; q += qt; snprintf(b, n, "%.*s", (int)strcspn(q, qt ? "\"" : ";:"), q); } else { const char *m = strrchr(l, ':'); snprintf(b, n, "%s", m ? m + 1 : l); } }
static const char *no_pw(const char *u) {                 /* an address for the screen: without the name and password in it */
	static char b[600]; const char *p = u ? strstr(u, "://") : NULL, *a = p ? strchr(p + 3, '@') : NULL, *e = p ? p + 3 + strcspn(p + 3, "/?#") : NULL; if (a && a < e) { for (const char *q = a; (q = strchr(q + 1, '@')) && q < e;) a = q; S(b, "%.*s%s", (int)(p + 3 - u), u, a + 1); } else S(b, "%s", u ? u : ""); return b;
}
static double det_h;
static void build_details(void) {
	nF[0] = 0; if (!C.det) return; double X = M.w - detw() + 1, W = 275, x = X + 7, fx = X + 83, fw = W - 76, y = TOP + 33 - det_scroll; struct fld *f; bool r = ro(); char t[200];
	#define LAB(yy, s) (f = field(0, 0, T_LABEL, x - 6, yy, 78, 24, s), f->al = 2)
	#define EDT(id, yy, hh, ed) (f = field(0, id, T_EDIT, fx, yy, fw, hh, NULL), f->e = &ed, ed.ro = r)
	if (sel_cal) {
		struct calr *c = sel_cal; f = field(0, F_NAME, T_EDIT, x, y, W, 24, NULL); f->e = &e_title; e_title.ro = false; y += 34; LAB(y, "Color:"); f = field(0, F_COLOR, T_COMBO, fx, y, 120, 24, "Custom"); f->rgb = c->rgb; for (unsigned i = 0; i < G_N_ELEMENTS(pal); i++) if (fabs(pal[i].c[0] - c->rgb[0]) + fabs(pal[i].c[1] - c->rgb[1]) + fabs(pal[i].c[2] - c->rgb[2]) < .02) S(f->t, "%s", pal[i].n);
		y += 36; f = field(0, 0, T_SEC, x, y, W, 20, "Sharing Information"); f->on = true; y += 28;
		if (c->url) { LAB(y, "Subscribed:"); field(0, 0, T_LABEL, fx, y, fw, 24, no_pw(c->url)); y += 28; LAB(y, "Update:"); int k = 0; for (int i = 0; i < 5; i++) if (every_v[i] == c->every) k = i; field(0, F_EVERY, T_COMBO, fx, y, 130, 24, every_n[k]); y += 30; LAB(y, "Include:"); f = field(0, F_KREM, T_CHECK, fx, y, 100, 24, "Reminders"); f->on = c->keep_rem; y += 22; f = field(0, F_KTASK, T_CHECK, fx, y, 100, 24, "Tasks"); f->on = c->keep_tasks; y += 30; if (c->fetched) { char a[40], b[24]; cmin l = from_unix(c->fetched, NULL); f_date(l, a, sizeof a); f_time(l, b, sizeof b); S(t, "Last updated %s %s", a, b); field(0, 0, T_LABEL, fx, y, fw, 20, t); y += 24; } field(0, F_SYNC, T_BTN, fx, y, 90, 23, "Sync"); y += 32; }
		else if (c->pub) { LAB(y, "Published:"); field(0, 0, T_LABEL, fx, y, fw, 24, no_pw(c->pub)); y += 28; f = field(0, F_PAUTO, T_CHECK, x + 6, y, W - 6, 24, "Automatically publish changes"); f->on = c->pub_auto; y += 32; field(0, F_SYNC, T_BTN, fx, y, 90, 23, "Sync"); field(0, F_STOP, T_BTN, fx + 96, y, 102, 23, "Stop Publishing"); y += 32; }
		else { field(0, F_PUB, T_LABEL, fx, y, 150, 20, "Click here to publish"); y += 24; }
		if (c->error) field(0, 0, T_LABEL, x, y, W, 90, c->error); det_h = 0; return;
	}
	if (!si) { det_h = 0; return; }
	f = field(0, F_TITLE, T_EDIT, x, y, W, 58, NULL); f->e = &e_title; e_title.ro = r; y += 62;
	if (!si->task) { LAB(y, "Location:"); EDT(F_LOC, y, 60, e_loc); y += 64; }
	LAB(y, "Calendar:"); f = field(0, F_CAL, T_COMBO, fx, y, fw, 24, sc->name); f->rgb = sc->rgb; f->off = r; y += 28; if (*si->url) field(0, F_URLGO, T_LABEL, x + 48, y, 28, 24, "URL:"); else LAB(y, "URL:"); EDT(F_URL, y, 24, e_url); y += 32;
	f = field(0, 0, T_SEC, x, y, W, 20, si->task ? "Task Information" : "Appointment Information"); f->on = true; y += 28;
	if (!si->task) {
		cmin a = cur_a(), b = cur_b(); f = field(0, F_ALL, T_CHECK, fx, y, 150, 20, "All-day appointment"); f->on = si->allday; f->off = r; y += 24;
		LAB(y, "Start:"); f = field(0, F_SD, T_DATE, fx, y, 104, 24, NULL); f->v = a; f->off = r; if (!si->allday) { f = field(0, F_ST, T_TIME, fx + 107, y, 90, 24, NULL); f->v = a; f->off = r; } y += 28;
		LAB(y, "End:"); f = field(0, F_ED, T_DATE, fx, y, 104, 24, NULL); f->v = si->allday ? b - DAY : b; f->off = r; if (!si->allday) { f = field(0, F_ET, T_TIME, fx + 107, y, 90, 24, NULL); f->v = b; f->off = r; } y += 28;
		LAB(y, "Recurrence:"); f = field(0, F_REC, T_COMBO, fx, y, 104, 24, si->has_recid ? "None" : rec_name(si)); f->off = r || si->has_recid; y += 32;
	} else {
		f = field(0, F_DONE, T_CHECK, fx, y, 100, 20, "Completed"); f->on = si->done; f->off = r; y += 24; LAB(y, "Priority:"); f = field(0, F_PRIO, T_COMBO, fx, y, 104, 24, si->prio == 1 ? "High" : si->prio == 5 ? "Medium" : si->prio == 9 ? "Low" : "None"); f->off = r; y += 28;
		LAB(y, "Start:"); f = field(0, F_TSD, T_DATE, fx, y, 120, 24, NULL); f->box = true; f->on = si->has_start; f->v = si->has_start ? loc_of(si, si->start) : day_of(now_local()) * DAY; f->off = r; y += 28; LAB(y, "Due date:"); f = field(0, F_TDD, T_DATE, fx, y, 120, 24, NULL); f->box = true; f->on = si->has_end; f->v = si->has_end ? loc_of(si, si->end) : day_of(now_local()) * DAY; f->off = r; y += 32;
	}
	f = field(0, 0, T_SEC, x, y, W, 20, "Reminder"); f->on = true; y += 24; LAB(y, "Reminder:");
	if (si->task) { f = field(0, F_TREM, T_COMBO, fx, y, 104, 24, si->has_remat ? "On date" : "None"); f->off = r; y += 28; if (si->has_remat) { f = field(0, F_RD, T_DATE, fx, y, 104, 24, NULL); f->v = si->remat; f->off = r; f = field(0, F_RT, T_TIME, fx + 107, y, 90, 24, NULL); f->v = si->remat; f->off = r; } y += 28; }
	else { rem_name(si->remind, t, sizeof t); f = field(0, F_REM, T_COMBO, fx, y, 104, 24, t); f->off = r; y += 36; f = field(0, 0, T_SEC, x, y, W, 20, "Participants"); f->on = true; y += 26; f = field(0, F_ATTB, T_BTN, x, y, 70, 23, "Attendees:"); f->off = r || !e_att.s || !*e_att.s; EDT(F_ATT, y, 24, e_att); e_att.hint = r ? NULL : "Select to enter attendees"; y += 28; f = field(0, F_INV, T_BTN, x, y, 70, 23, "Invite"); f->off = !si->att->len;
		for (guint i = 0; i < si->att->len && i < 12; i++) { att_name(si->att->pdata[i], t, sizeof t); field(0, 0, T_LABEL, fx + 4, y + i * 18, fw - 24, 18, t); if (!r) { f = field(0, F_ATT0 + i, T_LABEL, fx + fw - 18, y + i * 18, 16, 18, "✕"); f->al = 1; } } y += MAX(36, (double)si->att->len * 18 + 8); }
	f = field(0, 0, T_SEC, x, y, W, 20, "Notes"); f->on = true; y += 28; f = field(0, F_NOTES, T_EDIT, x, y, W, MAX(118, M.h - y - 12 - (det_scroll > 0 ? 0 : 0)), NULL); if (det_scroll > 0) f->h = 118; f->e = &e_notes; e_notes.ro = r; y += 118 + 12; det_h = y + det_scroll - TOP - 25; double mx = det_h - (M.h - TOP - 25); if (det_scroll > fmax(0, mx)) { det_scroll = fmax(0, mx); build_details(); }
}
static double det_max(void) { return fmax(0, det_h - (M.h - TOP - 25)); }

/* ---------- the main window ---------- */
static const char *menus[] = { "&File", "&Edit", "&View", "&Share", "&Help" }; static double menu_x[6];
enum { A_NONE, A_APPT, A_NTASK, A_NCAL, A_IMPORT, A_EXPORT, A_PRINT, A_OPTIONS, A_EXIT, A_CUT, A_COPY, A_PASTE, A_DELETE, A_VIEW, A_TODAY, A_GOTO, A_NAV, A_DET, A_PUBLISH, A_STOPPUB, A_PUBMAIL, A_SUBSCRIBE, A_MAIL, A_SYNC, A_SYNCALL, A_HELP, A_ABOUT, A_VMENU, A_SORT, A_PICK };
static struct { const char *t; int act, ic; double x, w; } tb[] = { { "New Appointment", A_APPT, I_APPT, 0, 0 }, { "New Task", A_NTASK, I_TASK, 0, 0 }, { "Delete", A_DELETE, I_DEL, 0, 0 }, { "Today", A_TODAY, I_TODAY, 0, 0 }, { "View", A_VMENU, I_VDAY, 0, 0 }, { "Subscribe", A_SUBSCRIBE, I_SUB, 0, 0 }, { "Print", A_PRINT, I_PRINT, 0, 0 }, { "", A_HELP, I_HELP, 0, 0 } };
#define NTB 8
static double find_x(void) { return M.w - 238; }
static bool find_hit(struct item *it, const char *q) { const char *v[] = { it->title, it->loc, it->notes, it->url }; for (int i = 0; i < 4; i++) { char *l = g_utf8_casefold(v[i], -1); bool r = strstr(l, q); g_free(l); if (r) return true; } return false; }
static bool first_occ(struct calr *c, struct item *it, cmin o, cmin a, cmin b, void *u) { struct occ x = { c, it, o, a, b, 0, 1 }; *(struct occ *)u = x; return false; }
static void do_find(void) {
	if (!finds) finds = g_array_new(FALSE, FALSE, sizeof(struct occ)); g_array_set_size(finds, 0); find_scroll = 0; if (!finding()) return; char *q = g_utf8_casefold(e_find.s, -1); cmin n = now_local();
	for (guint i = 0; i < cals->len; i++) { struct calr *c = cals->pdata[i]; if (c->on) for (guint j = 0; j < c->items->len; j++) { struct item *it = c->items->pdata[j]; if (!find_hit(it, q)) continue; struct occ o = { c, it, it->start, it->task ? (it->has_end ? it->end : 0) : loc_of(it, it->start), it->task ? 0 : loc_of(it, it->start) + it->end - it->start, 0, 1 }; if (it->rrule && !it->has_recid) expand(c, it, n, n + 800 * DAY, first_occ, &o); g_array_append_val(finds, o); } }   /* a series: its next one */
	g_free(q); for (guint i = 1; i < finds->len; i++) { struct occ k = g_array_index(finds, struct occ, i); int j = i - 1; while (j >= 0 && g_array_index(finds, struct occ, j).a < k.a) { g_array_index(finds, struct occ, j + 1) = g_array_index(finds, struct occ, j); j--; } g_array_index(finds, struct occ, j + 1) = k; }
}
static void draw_finds(cairo_t *cr) {
	double x = cx(), w = cw(); char t[100], b[40]; rgb(cr, x, TOP, w, 150, 255, 255, 255); S(t, "Search Results - %u item%s", finds->len, finds->len == 1 ? "" : "s"); head(cr, x, TOP, w, t); double c1 = w * .5, c2 = w * .76; rgb(cr, x, TOP + 25, w, 20, 244, 246, 250); text(cr, "Summary", x + 8, TOP + 27, c1, 0); text(cr, "Date", x + c1, TOP + 27, 90, 0); text(cr, "Duration", x + c2, TOP + 27, 90, 0);
	cairo_save(cr); cairo_rectangle(cr, x, TOP + 45, w, 103); cairo_clip(cr);
	for (guint i = 0; i < finds->len; i++) { struct occ *o = &g_array_index(finds, struct occ, i); double y = TOP + 46 + i * 19 - find_scroll; if (y < TOP + 20 || y > TOP + 150) continue; if (is_sel(o)) ui_glass_hover(cr, x + 2, y, w - 4, 19, 2, 1); else if (in(x, y, w, 19) && py > TOP + 45 && py < TOP + 148) ui_glass_hover(cr, x + 2, y, w - 4, 19, 2, 0); icon(cr, o->it->task ? ic[I_TASK] : ic[I_CAL], x + 6, y + 1); text(cr, o->it->title, x + 26, y + 2, c1 - 32, 0); if (o->a) { f_date(o->a, t, sizeof t); text(cr, t, x + c1, y + 2, c2 - c1, 0); } if (!o->it->task) { f_dur(o->b - o->a, b, sizeof b); text(cr, b, x + c2, y + 2, w - c2, 0); } }
	cairo_restore(cr); rgb(cr, x, TOP + 149, w, 1, 192, 192, 192);
}
static void draw_main(cairo_t *cr) {
	static const int mb[5][4] = { { 0, 254, 254, 255 }, { 30, 239, 242, 249 }, { 36, 229, 234, 245 }, { 37, 212, 219, 237 }, { 100, 225, 230, 246 } }, tb0[6][4] = { { 0, 75, 144, 223 }, { 25, 61, 119, 190 }, { 45, 41, 85, 145 }, { 47, 24, 61, 118 }, { 65, 26, 64, 126 }, { 100, 52, 97, 163 } };
	n_hot = 0; ui_set_face(cr); cairo_paint(cr); grad(cr, 0, 0, M.w, 19, mb, 5); double x = 7; for (int i = 0; i < 5; i++) { char b[20]; double w = ui_text_width(ui_font, ui_strip_mn(menus[i], b, sizeof b)); menu_x[i] = x - 6; if (bar_menu == i || in(x - 6, 0, w + 12, 19)) ui_glass_hover(cr, x - 6, 0, w + 12, 19, 2, bar_menu == i); ui_text_mn(cr, ui_font, menus[i], x, 1, w + 8, 0, 0, 0, 0, 1, false); x += w + 14; } menu_x[5] = x - 6;
	grad(cr, 0, 20, M.w, 31, tb0, 6); rgb(cr, 0, 20, M.w, 1, 143, 187, 237); x = 3; tb[4].ic = I_VDAY + C.view;
	for (int i = 0; i < NTB; i++) { double w = *tb[i].t ? ui_text_width(ui_font, tb[i].t) + 28 + (i == 4 ? 15 : 0) : 24; tb[i].x = x; tb[i].w = w; if (x + w > find_x() - 6) { tb[i].w = 0; continue; } bool off = i == 2 && !sel_cal && (!si || ro()); if (!off && in(x, 22, w, 26)) ui_glass_hover(cr, x, 22, w, 26, 3, 2); if (off) { cairo_push_group(cr); icon(cr, ic[tb[i].ic], x + 2, 27); cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, .4); } else icon(cr, ic[tb[i].ic], x + 2, 27); ui_dark_text(false); ui_text(cr, ui_font, tb[i].t, x + 23, 27, w, 0, 1, 1, 1, off ? .5 : 1, false); ui_dark_text(true); if (i == 4) { cairo_new_path(cr); cairo_move_to(cr, x + w - 12, 34); cairo_line_to(cr, x + w - 5, 34); cairo_line_to(cr, x + w - 8.5, 38); cairo_close_path(cr); ui_dark_disable(true); cairo_set_source_rgb(cr, 1, 1, 1); ui_dark_disable(false); cairo_fill(cr); } x += w + 3; }
	double fx = find_x(); bool ff = foc == F_FIND && foc_win == &M; rgb(cr, fx, 24, 232, 23, 255, 255, 255); if (!ff && !finding()) { cairo_set_source_rgba(cr, .55, .67, .82, .55); cairo_rectangle(cr, fx, 24, 232, 23); cairo_fill(cr); textg(cr, "Segoe UI Italic 9", "Search...", fx + 5, 28, 180, 0, .25); } else ed_draw(cr, &e_find, fx + 5, 28, 200, 17, ff, 0); box(cr, fx, 24, 232, 23, .3, .42, .6);
	if (finding()) { cairo_new_path(cr); cairo_set_line_width(cr, 1.6); dk_text_src(cr, .3, .3, .3); cairo_move_to(cr, fx + 214, 32); cairo_line_to(cr, fx + 221, 39); cairo_move_to(cr, fx + 221, 32); cairo_line_to(cr, fx + 214, 39); cairo_stroke(cr); } else { cairo_new_path(cr); cairo_set_line_width(cr, 1.8); cairo_set_source_rgb(cr, .16, .38, .75); cairo_arc(cr, fx + 218, 33, 4, 0, 2 * M_PI); cairo_stroke(cr); cairo_move_to(cr, fx + 215, 36); cairo_line_to(cr, fx + 210, 41); cairo_stroke(cr); }
	if (C.nav) draw_nav(cr); double fh = finding(), vy = TOP + fh; int n; int64_t d0 = view0(&n); if (C.view == V_MONTH) draw_month(cr, cx(), vy, cw(), M.h - vy, cur_day, false); else { double mx = 24 * HR - (M.h - vy - 51); if (grid_scroll < 0) grid_scroll = fmax(0, C.d0 - 1) * HR; if (grid_scroll > mx) grid_scroll = fmax(0, mx); draw_days(cr, cx(), vy, cw(), M.h - vy, d0, n, grid_scroll, false); } if (fh) draw_finds(cr);
	if (C.det) { double X = M.w - detw(); rgb(cr, X, TOP, detw(), M.h - TOP, 248, 250, 253); build_details(); cairo_save(cr); cairo_rectangle(cr, X, TOP + 25, detw(), M.h - TOP - 25); cairo_clip(cr); draw_fields(cr, 0, &M); cairo_restore(cr); if (det_max() > 0) { double vh = M.h - TOP - 25, th = fmax(30, (vh - 34) * vh / det_h); ui_scrollbar_v(cr, M.w - 17, TOP + 25, vh, (vh - 34 - th) * det_scroll / det_max(), th, in(M.w - 17, TOP + 25, 17, vh)); } head(cr, X, TOP, detw(), "Details"); rgb(cr, X, TOP, 1, M.h - TOP, 192, 192, 192); }
}

/* ---------- the network: curl on a thread, its result taken in the main loop ---------- */
struct job { bool pub; char id[64], *url, *text, *err; int done; GThread *th; }; static struct job *jobs[16]; static int n_jobs; static char wiz_id[] = "?";
static char *curl_q(const char *s) { GString *g = g_string_new("\""); for (; *s; s++) { if (*s == '"' || *s == '\\') g_string_append_c(g, '\\'); if ((unsigned char)*s >= 0x20) g_string_append_c(g, *s); } g_string_append_c(g, '"'); return g_string_free(g, FALSE); }
static gpointer job_run(gpointer p) {                      /* the address goes in on stdin: it may hold a password, and arguments can be seen by everyone */
	struct job *j = p; bool web = g_str_has_prefix(j->url, "http://") || g_str_has_prefix(j->url, "https://");
	if (!web) { GError *e = NULL; if (j->pub) { if (!put_file(j->url, j->text)) j->err = g_strdup_printf("The file %s cannot be written.", j->url); } else if (!g_file_get_contents(j->url, &j->text, NULL, &e)) { j->err = g_strdup(e->message); g_error_free(e); } }
	else {
		GError *e = NULL; GSubprocess *s = NULL; GString *cfg = g_string_new(NULL); char *q = curl_q(j->url), *tmp = NULL; g_string_append_printf(cfg, "url = %s\n", q); g_free(q);
		if (j->pub) { tmp = g_strdup_printf("%s/.upload-%p", cal_dir, (void *)j); put_file(tmp, j->text); q = curl_q(tmp); g_string_append_printf(cfg, "upload-file = %s\nheader = \"Content-Type: text/calendar; charset=utf-8\"\n", q); g_free(q); }
		s = g_subprocess_new(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE, &e, "curl", "-fsSL", "--proto", "=http,https", "--proto-redir", "=http,https", "--max-time", "90", "--connect-timeout", "20", "--max-filesize", "52428800", "-K", "-", NULL);
		if (!s) { j->err = g_strdup(e->message); g_error_free(e); } else { GBytes *in_ = g_bytes_new(cfg->str, cfg->len), *o = NULL, *er = NULL; if (!g_subprocess_communicate(s, in_, NULL, &o, &er, &e)) { j->err = g_strdup(e->message); g_error_free(e); } else if (!g_subprocess_get_successful(s)) { gsize n; const char *m = g_bytes_get_data(er, &n); char *u = g_strndup(m ? m : "", n); char *c = strstr(u, ") "); j->err = g_strdup(c ? g_strchomp(c + 2) : *u ? g_strchomp(u) : "The server could not be reached."); g_free(u); } else if (!j->pub) { gsize n; const char *m = g_bytes_get_data(o, &n); j->text = g_strndup(m ? m : "", n); } g_bytes_unref(in_); if (o) g_bytes_unref(o); if (er) g_bytes_unref(er); g_object_unref(s); }
		if (tmp) { unlink(tmp); g_free(tmp); } g_string_free(cfg, TRUE);
	}
	__atomic_store_n(&j->done, 1, __ATOMIC_RELEASE); return NULL;
}
static bool job_start(bool pub, const char *id, const char *url, char *text_) { for (int i = 0; i < n_jobs; i++) if (!strcmp(jobs[i]->id, id)) { g_free(text_); return false; } if (n_jobs == 16) { g_free(text_); return false; } struct job *j = g_new0(struct job, 1); j->pub = pub; S(j->id, "%s", id); j->url = g_strdup(url); j->text = text_; jobs[n_jobs++] = j; j->th = g_thread_new("calendar-net", job_run, j); return true; }
static char *norm_url(const char *u, bool pub, const char *name) {
	char *s = g_strstrip(g_strdup(u)), *r; if (!g_ascii_strncasecmp(s, "webcals://", 10)) r = g_strconcat("https://", s + 10, NULL); else if (!g_ascii_strncasecmp(s, "webcal://", 9)) r = g_strconcat("https://", s + 9, NULL); else if (g_str_has_prefix(s, "file://")) { r = g_filename_from_uri(s, NULL, NULL); if (!r) r = g_strdup(""); } else if (g_str_has_prefix(s, "~/")) r = g_build_filename(g_get_home_dir(), s + 2, NULL); else if (!strstr(s, "://") && *s && *s != '/') r = g_strconcat("https://", s, NULL); else r = g_strdup(s);
	g_free(s); if (pub && *r && !g_str_has_suffix(r, ".ics")) { bool w = strstr(r, "://"); char *n = g_strdup(name); for (char *c = n; *c; c++) if (*c == '/') *c = '-'; char *e = w ? g_uri_escape_string(n, NULL, FALSE) : g_strdup(n), *t = g_strdup_printf("%s%s%s.ics", r, g_str_has_suffix(r, "/") ? "" : "/", e); g_free(e); g_free(n); g_free(r); r = t; }
	return r;
}
static void sync_cal(struct calr *c) { if (c->url) job_start(false, c->id, c->url, NULL); else if (c->pub) job_start(true, c->id, c->pub, ics_write(c->name, c->items, true, true, true)); }
static void flush_save(void) {
	save_at = 0; bool ok = cals_save_index(); for (guint i = 0; i < cals->len; i++) { struct calr *c = cals->pdata[i]; if (c->dirty) { ok &= cal_save(c); if (c->pub && c->pub_auto) sync_cal(c); } }
	if (rem_dirty) { rem_plan(C.away); rem_dirty = false; } if (!ok) { static double last; if (ms() - last > 30000) { last = ms(); say(APP, "The calendars cannot be saved. Check that the disk is not full."); } save_at = ms() + 5000; }
}

/* ---------- the dialogs ---------- */
enum { DL_NONE, DL_OPT, DL_GOTO, DL_IMPORT, DL_SUB, DL_PUB, DL_REC, DL_PRINT, DL_ABOUT, DL_REM }; static int dlg, page;
#define X_(v) ((v) * 1.5)
#define Y_(v) ((v) * 1.625)
static struct { int first, work, d0, d1, away, sound, len, rem, hide, trem; double over[3]; } O; static cmin dt_a, dt_b; static int pick_a, pick_b; static bool ck_a, ck_b; static char *wiz_text, *wiz_err, *wiz_url; static struct calr *wiz_cal;
static struct { int freq, end, mode; bool wd[7]; cmin until; } R;   /* the Recurrence dialog */
static GPtrArray *printers; static const int len_v[] = { 15, 30, 60, 90, 120, 180, 240, 480 }, hide_v[] = { 0, 1, 2, 3, 5, 7, 14, 30 };
static const char *ordn(int n) { static char b[8]; S(b, "%d%s", n, n / 10 == 1 ? "th" : n % 10 == 1 ? "st" : n % 10 == 2 ? "nd" : n % 10 == 3 ? "rd" : "th"); return b; }
static void hour_name(int h, char *b, size_t n) { f_time(h % 24 * 60, b, n); }
static GArray *dues; static int due_sel; static int snooze = 5; static const int sn_v[] = { 5, 10, 15, 30, 60, 120, 240, 480, DAY, 2 * DAY, 7 * DAY };
static void due_in(const struct due *d, char *b, size_t n) { int64_t m = (to_unix(d->when, NULL) - time(NULL)) / 60; if (m == 0) { snprintf(b, n, "Now"); return; } int64_t a = llabs(m); int q = a >= 7 * DAY ? 7 * DAY : a >= DAY ? DAY : a >= 60 ? 60 : 1; a = (a + q / 2) / q; char t[40]; f_dur(a * q, t, sizeof t); snprintf(b, n, "%s%s", t, m < 0 ? " overdue" : ""); }
static void build_dlg(void) {
	nF[1] = 0; struct fld *f; char t[300], b[80]; double W = D.w, H = D.h;
	#define DL_(x, y, w, h, s) field(1, 0, T_LABEL, x, y, w, h, s)
	#define DC(id, x, y, w, s) field(1, id, T_COMBO, x, y, w, 23, s)
	#define DB(id, x, y, w, s) field(1, id, T_BTN, x, y, w, 23, s)
	switch (dlg) {
	case DL_OPT:
		field(1, 0, T_SEC, 18, 8, W - 36, 18, "Calendar"); f = field(1, 0, T_ICON, 18, 32, 32, 32, NULL); f->ic = ic_cal32; DL_(64, 32, 105, 23, "First day of week:"); fmt((3 + O.first) * DAY, "%A", b, sizeof b); DC(K_1, 171, 32, 99, b); DL_(290, 32, 60, 23, "Day start:"); hour_name(O.d0, b, sizeof b); DC(K_2, 351, 32, 99, b); DL_(64, 62, 105, 23, "Start of work week:"); fmt((3 + O.work) * DAY, "%A", b, sizeof b); DC(K_3, 171, 62, 99, b); DL_(290, 62, 60, 23, "Day end:"); hour_name(O.d1, b, sizeof b); DC(K_4, 351, 62, 99, b);
		S(t, "Reminders should show when %s is not running", APP); f = field(1, K_5, T_CHECK, 72, 94, 378, 18, t); f->on = O.away; f = field(1, K_6, T_CHECK, 72, 120, 378, 18, "Play sound for reminders"); f->on = O.sound;
		field(1, 0, T_SEC, 18, 152, W - 36, 18, "Appointments"); f = field(1, 0, T_ICON, 18, 176, 32, 32, NULL); f->ic = ic_appt32; DL_(72, 176, 95, 23, "Default length:"); f_dur(O.len, b, sizeof b); DC(K_7, 171, 176, 99, b); DL_(72, 206, 95, 23, "Default reminder:"); rem_name(O.rem, b, sizeof b); DC(K_8, 171, 206, 99, b);
		field(1, 0, T_SEC, 18, 240, W - 36, 18, "Tasks"); f = field(1, 0, T_ICON, 18, 264, 32, 32, NULL); f->ic = ic_task32; DL_(72, 264, 270, 23, "Number of days before hiding completed tasks:"); if (O.hide) S(b, "%d", O.hide); else S(b, "Never"); DC(K_9, 351, 264, 99, b); DL_(72, 294, 95, 23, "Reminder time:"); if (O.trem < 0) S(b, "None"); else f_time(O.trem, b, sizeof b); DC(K_10, 171, 294, 99, b); DL_(72, 324, 95, 23, "Overdue color:"); field(1, K_11, T_BTN, 171, 324, 99, 23, "");
		field(1, 0, T_LINE, 18, H - 48, W - 36, 1, NULL); f = DB(K_OK, W - 190, H - 34, 81, "OK"); f->def = true; DB(K_CANCEL, W - 101, H - 34, 81, "Cancel"); break;
	case DL_GOTO: DL_(22, 22, 50, 24, "Date:"); f = field(1, K_1, T_DATE, 72, 22, 150, 24, NULL); f->v = dt_a; DL_(22, 51, 50, 23, "Show In:"); { static const char *v[] = { "Day View", "Work Week View", "Week View", "Month View" }; DC(K_2, 72, 51, 150, v[pick_a]); } f = DB(K_OK, W - 87, 18, 75, "OK"); f->def = true; DB(K_CANCEL, W - 87, 46, 75, "Cancel"); break;
	case DL_IMPORT: f = field(1, 0, T_ICON, 18, 20, 32, 32, NULL); f->ic = ic_file32; DL_(63, 19, W - 81, 34, "Imported calendars can be created as a new calendar or merged into an existing calendar."); DL_(12, 68, 74, 23, "Import File:"); f = field(1, K_1, T_EDIT, 88, 68, W - 191, 23, NULL); f->e = &e_a; DB(K_2, W - 95, 68, 77, "Browse..."); DL_(12, 98, 74, 23, "Destination:"); { int k = 0; const char *n = "Create new calendar"; for (guint i = 0; i < cals->len; i++) { struct calr *c = cals->pdata[i]; if (!c->url && ++k == pick_a) n = c->name; } DC(K_3, 88, 98, W - 106, n); } if (wiz_err) DL_(81, 126, W - 99, 32, wiz_err); f = DB(K_OK, W - 168, H - 34, 72, "Import"); f->def = true; f->off = !*e_a.s; DB(K_CANCEL, W - 90, H - 34, 72, "Cancel"); break;
	case DL_SUB: case DL_PUB: {
		bool sub = dlg == DL_SUB; const char *h = sub ? page == 0 ? "Subscribe to a Calendar" : page == 1 ? "Subscribing" : page == 2 ? "Calendar subscription settings" : "Error subscribing to calendar" : page == 0 ? "Enter publishing information" : page == 1 ? "Publishing your calendar" : page == 2 ? "Your calendar has been successfully published" : "There was an error publishing your calendar"; S(ask_text, "%s", h);
		if (sub && page == 0) { DL_(38, 82, 400, 18, "Calendar to subscribe to:"); f = field(1, K_1, T_EDIT, 38, 104, W - 76, 24, NULL); f->e = &e_a; DL_(38, 134, 400, 18, "For example: https://servername/calendar.ics"); DL_(38, 154, W - 56, 18, "A calendar with a password: https://name:password@servername/calendar.ics"); }
		else if (page == 1) { f = DL_(38, 90, W - 76, 34, sub ? "Subscribing to:" : "Wayhorn is publishing your calendar. This may take a few minutes."); if (sub) DL_(38, 110, W - 76, 18, no_pw(wiz_url)); field(1, 0, T_BAR, 38, 150, W - 76, 16, NULL); }
		else if (sub && page == 2) { DL_(38, 72, 200, 18, "Calendar name:"); f = field(1, K_1, T_EDIT, 52, 92, 351, 24, NULL); f->e = &e_n; DL_(38, 124, 200, 18, "Update interval:"); DC(K_2, 52, 144, 216, every_n[pick_a]); f = field(1, K_3, T_CHECK, 45, 176, 300, 18, "Include reminders"); f->on = ck_a; f = field(1, K_4, T_CHECK, 45, 200, 300, 18, "Include tasks"); f->on = ck_b; }
		else if (page == 3) { DL_(38, 82, W - 76, 18, sub ? "An error occurred during the subscription process:" : "An error occurred during the publishing process:"); DL_(38, 106, W - 76, 64, wiz_err ? wiz_err : ""); DL_(38, 184, W - 76, 18, "Click Back to change the information provided."); }
		else if (page == 0) { DL_(38, 66, W - 76, 34, "Publish a calendar to the Internet, a network location, or to your computer. People who use compatible calendars can then subscribe to it."); DL_(38, 110, 150, 23, "Calendar name:"); f = field(1, K_1, T_EDIT, 204, 110, 226, 24, NULL); f->e = &e_n; DL_(38, 140, 164, 23, "Location to publish calendar:"); f = field(1, K_2, T_EDIT, 204, 140, 226, 24, NULL); f->e = &e_a; DB(K_3, 436, 140, 72, "Browse..."); DL_(204, 166, 306, 18, "For example: https://servername/webdav"); f = field(1, K_4, T_CHECK, 204, 190, 320, 18, "Automatically publish changes made to this calendar"); f->on = ck_a; }
		else { DL_(38, 80, 70, 18, "Calendar:"); DL_(110, 80, W - 148, 18, wiz_cal ? wiz_cal->name : ""); DL_(38, 102, 70, 18, "Location:"); DL_(110, 102, W - 148, 18, no_pw(wiz_url)); DL_(38, 134, W - 76, 50, "Announce opens an e-mail message with the information people need to use this calendar. If you do not wish to send it, click Finish."); }
		if (page == 3) DB(K_5, W - 268, H - 34, 78, "Back"); if (page == 2 && !sub) DB(K_6, W - 268, H - 34, 78, "Announce"); f = DB(K_OK, W - 184, H - 34, 78, page == 2 || (sub && page == 2) ? "Finish" : !sub && page == 0 ? "Publish" : "Next"); f->def = true; f->off = page == 1 || page == 3 || (page == 0 && !*e_a.s) || (!sub && page == 0 && !*e_n.s); DB(K_CANCEL, W - 98, H - 34, 78, "Cancel"); break; }
	case DL_REC: {
		static const char *un[] = { "Days", "Weeks", "Months", "Years" }; DL_(18, 18, 78, 23, "Repeat every:"); f = field(1, K_1, T_EDIT, 99, 18, 48, 23, NULL); f->e = &e_a; DC(K_2, 156, 18, 111, un[R.freq]); f = field(1, K_3, T_RADIO, 18, 48, 100, 18, "Forever"); f->on = R.end == 0; f = field(1, K_4, T_RADIO, 18, 70, 115, 20, "Number of times:"); f->on = R.end == 1; f = field(1, K_5, T_EDIT, 138, 68, 129, 23, NULL); f->e = &e_b; f->off = R.end != 1; f = field(1, K_6, T_RADIO, 18, 96, 60, 20, "Until:"); f->on = R.end == 2; f = field(1, K_7, T_DATE, 138, 95, 129, 23, NULL); f->v = R.until; f->off = R.end != 2;
		struct tm q = tm_of(so); int nth = (q.tm_mday - 1) / 7 + 1, last = mdays(q.tm_year + 1900, q.tm_mon + 1); if (R.freq == 1) for (int i = 0; i < 7; i++) { int w = (C.first + i) % 7; fmt((3 + w) * DAY, "%a", b, sizeof b); *g_utf8_next_char(b) = 0; f = field(1, K_DAY0 + w, T_BTN, 18 + i * 36, 134, 36, 29, b); f->on = R.wd[w]; }
		else if (R.freq == 2) { fmt(so, "%A", b, sizeof b); S(t, "%s day of the month", ordn(q.tm_mday)); f = field(1, K_8, T_RADIO, 18, 126, 250, 18, t); f->on = R.mode == 0; S(t, last == q.tm_mday ? "last day of the month" : "%s last day of the month", ordn(last - q.tm_mday + 1)); f = field(1, K_9, T_RADIO, 18, 146, 250, 18, t); f->on = R.mode == 1; S(t, "%s %s of the month", ordn(nth), b); f = field(1, K_10, T_RADIO, 18, 166, 250, 18, t); f->on = R.mode == 2; int l = (last - q.tm_mday) / 7 + 1; if (l == 1) S(t, "last %s of the month", b); else S(t, "%s last %s of the month", ordn(l), b); f = field(1, K_11, T_RADIO, 18, 186, 250, 18, t); f->on = R.mode == 3; }
		f = DB(K_OK, W - 168, H - 34, 75, "OK"); f->def = true; f->off = atoi(e_a.s) < 1 || (R.end == 1 && atoi(e_b.s) < 1); DB(K_CANCEL, W - 87, H - 34, 75, "Cancel"); break; }
	case DL_PRINT: { static const char *v[] = { "Day", "Work Week", "Week", "Month" }; field(1, 0, T_SEC, 12, 8, W - 24, 18, "Printer"); DL_(24, 32, 60, 23, "Name:"); DC(K_1, 84, 32, W - 108, printers->pdata[pick_b]); field(1, 0, T_SEC, 12, 68, 250, 18, "Print Style"); for (int i = 0; i < 4; i++) { f = field(1, K_2 + i, T_RADIO, 24, 92 + i * 21, 200, 18, v[i]); f->on = pick_a == i; } field(1, 0, T_SEC, 278, 68, W - 290, 18, "Print Range"); DL_(290, 92, 45, 24, "Start:"); f = field(1, K_6, T_DATE, 336, 92, 120, 24, NULL); f->v = dt_a; DL_(290, 122, 45, 24, "End:"); f = field(1, K_7, T_DATE, 336, 122, 120, 24, NULL); f->v = dt_b; DL_(290, 154, 100, 23, "Number of copies:"); f = field(1, K_8, T_EDIT, 408, 154, 48, 23, NULL); f->e = &e_a; f = DB(K_OK, W - 168, H - 34, 75, "OK"); f->def = true; DB(K_CANCEL, W - 87, H - 34, 75, "Cancel"); break; }
	case DL_ABOUT: f = field(1, 0, T_ICON, 18, 18, 32, 32, NULL); f->ic = ic_cal32; f = DL_(64, 16, 300, 18, APP); f->on = true; DL_(64, 38, W - 80, 66, "Manage appointments and tasks by creating personal calendars, publishing them, and subscribing to other users' calendars. After Windows Calendar, for Wayhorn. Your calendars are iCalendar files in:"); DL_(64, 104, W - 80, 18, cal_dir); f = DB(K_OK, W - 90, H - 34, 75, "OK"); f->def = true; break;
	}
}
static void draw_dlg(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); build_dlg();
	if (dlg == DL_SUB || dlg == DL_PUB) { rgb(cr, 0, 0, D.w, D.h - 46, 255, 255, 255); rgb(cr, 0, D.h - 46, D.w, 1, 223, 223, 223); if (ui_dark()) ui_text(cr, "Segoe UI 12", ask_text, 38, 24, D.w - 60, 0, .1, .1, .1, 1, false); else ui_text(cr, "Segoe UI 12", ask_text, 38, 24, D.w - 60, 0, 0, .2, .6, 1, false); }
	draw_fields(cr, 1, &D); if (dlg == DL_OPT) rgb(cr, 176, 329, 89, 13, O.over[0] * 255, O.over[1] * 255, O.over[2] * 255);
	if (dlg == DL_REC && R.freq == 1) for (int i = 0; i < 7; i++) { struct fld *f = fget(1, K_DAY0 + i); if (f && f->on) { ui_glass_hover(cr, f->x + 2, f->y + 2, f->w - 4, f->h - 4, 2, 1); textg(cr, ui_font_bold, f->t, f->x, f->y + 7, f->w, 1, 0); } }
}
static void open_dlg(int kind, const char *title, int w, int h) { dlg = kind; page = 0; g_clear_pointer(&wiz_err, g_free); win_open(&D, title, w, h, true, &M, draw_dlg); foc = 0; foc_win = &D; build_dlg(); }
static void draw_ask(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); rgb(cr, 0, 0, Q.w, Q.h - 42, 255, 255, 255); int sv = nF[1]; struct fld keep[16]; (void)sv; memcpy(keep, FL[1], sizeof keep); nF[1] = 0; field(1, 0, T_LABEL, 20, 20, Q.w - 40, Q.h - 70, ask_text); struct fld *f; bool s2 = ask_kind == ASK_EDIT || ask_kind == ASK_DROP || ask_kind == ASK_DEL; double y = Q.h - 33;
	if (s2) { f = field(1, K_1, T_BTN, 14, y, 130, 24, ask_kind == ASK_DEL ? "Delete the series" : "Change the series"); f = field(1, K_2, T_BTN, 150, y, 150, 24, ask_kind == ASK_DEL ? "Delete this occurrence" : "Change this occurrence"); f->def = true; field(1, K_CANCEL, T_BTN, Q.w - 88, y, 75, 24, "Cancel"); }
	else if (ask_kind == ASK_SAY) { f = field(1, K_CANCEL, T_BTN, Q.w - 88, y, 75, 24, "OK"); f->def = true; } else { field(1, K_1, T_BTN, Q.w - 169, y, 75, 24, "Yes"); f = field(1, K_CANCEL, T_BTN, Q.w - 88, y, 75, 24, "No"); f->def = true; }
	draw_fields(cr, 1, &Q); if (D.open) D.dirty = false; (void)keep;
}
static void open_ask(int kind, const char *title, const char *t) { ask_kind = kind; S(ask_text, "%s", t); win_open(&Q, title, 410, 130, true, D.open ? &D : &M, draw_ask); }
static void say(const char *title, const char *t) { if (G.comp && M.open) open_ask(ASK_SAY, title, t); else fprintf(stderr, "%s\n", t); }

/* ---------- printing: the views themselves, on a PDF ---------- */
static bool print_to(const char *path) {
	cairo_surface_t *ps = cairo_pdf_surface_create(path, 595, 842); if (cairo_surface_status(ps)) { cairo_surface_destroy(ps); return false; } cairo_t *cr = cairo_create(ps); int64_t d = day_of(dt_a), e = MAX(day_of(dt_b), d); ui_dark_disable(true); int v = pick_a, n = v == 0 ? 1 : v == 1 ? 5 : 7;
	for (int pg = 0; d <= e && pg < 400; pg++) { bool land = v != 0; double pw = land ? 842 : 595, ph = land ? 595 : 842, sc_ = .75; cairo_pdf_surface_set_size(ps, pw, ph); cairo_save(cr); cairo_translate(cr, 36, 36); cairo_scale(cr, sc_, sc_); double W = (pw - 72) / sc_, H = (ph - 72) / sc_; int64_t s = v == 0 ? d : week0(d, v == 1 ? C.work : C.first); if (v == 3) draw_month(cr, 0, 0, W, H, d, true); else draw_days(cr, 0, 0, W, H, s, n, 0, true); box(cr, 0, 0, W, H, .6, .6, .6); cairo_restore(cr); cairo_show_page(cr); if (v == 3) { int y, m, q; civil_days(d, &y, &m, &q); d = add_months(days_civil(y, m, 1), 1); } else d = v == 0 ? d + 1 : s + 7; }
	ui_dark_disable(false); cairo_destroy(cr); cairo_surface_finish(ps); bool ok = !cairo_surface_status(ps); cairo_surface_destroy(ps); return ok;
}
static void do_print(void) {
	const char *pr = printers->pdata[pick_b]; if (pick_b == 0) { char *f = ask_file(true, "Print to PDF", "Calendar.pdf"); if (f && !print_to(f)) say(APP, "The file cannot be written."); g_free(f); return; }
	char *f = g_strdup_printf("%s/wayhorn-calendar-print-%d.pdf", g_get_user_runtime_dir(), (int)getpid()), c[16]; S(c, "%d", CLAMP(atoi(e_a.s), 1, 99)); if (print_to(f)) { const char *av[] = { "lp", "-s", "-d", pr, "-n", c, "-t", "Calendar", f, NULL }; int st = 1; if (!g_spawn_sync(NULL, (char **)av, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL | G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL, NULL, &st, NULL) || st) say(APP, "The printer did not accept the document."); } unlink(f); g_free(f);
}

/* ---------- import, subscribe, publish ---------- */
static int import_text(const char *t, struct calr *into, const char *name) {   /* how many items; -1: not a calendar. An item with a known UID replaces the old one */
	struct calr *n = cal_new(name); char *nm = NULL; if (!ics_read(n, t, &nm)) { cal_free(n); return -1; } int k = n->items->len;
	if (!into) { if (nm && *nm) { set_str(&n->name, nm); nm = NULL; } fresh_color(n->rgb); g_ptr_array_add(cals, n); mark(n); choose_cal(n); }
	else { choose(NULL, NULL, 0); for (guint i = 0; i < n->items->len; i++) { struct item *it = n->items->pdata[i]; for (guint j = into->items->len; j-- > 0;) { struct item *o = into->items->pdata[j]; if (!strcmp(o->uid, it->uid) && o->has_recid == it->has_recid && (!o->has_recid || loc_of(o, o->recid) == loc_of(it, it->recid))) g_ptr_array_remove_index(into->items, j); } g_ptr_array_add(into->items, item_copy(it)); } cal_free(n); mark(into); }
	g_free(nm); return k;
}
static void job_done(struct job *j) {
	bool wiz = !strcmp(j->id, wiz_id); struct calr *c = NULL; for (guint i = 0; i < cals->len; i++) if (!strcmp(((struct calr *)cals->pdata[i])->id, j->id)) c = cals->pdata[i];
	if (!j->err && !j->pub) { struct calr *n = cal_new("x"); char *nm = NULL; if (!ics_read(n, j->text, &nm)) j->err = g_strdup("What the address gives is not a calendar."); else if (c) { char uid[300] = ""; cmin o = so; if (sc == c && si) { S(uid, "%s", si->uid); choose(NULL, NULL, 0); } dg.on = false; g_ptr_array_free(c->items, TRUE); c->items = n->items; n->items = g_ptr_array_new_with_free_func(item_free); cal_strip(c); c->fetched = time(NULL); mark(c); if (*uid) for (guint i = 0; i < c->items->len; i++) { struct item *it = c->items->pdata[i]; if (!strcmp(it->uid, uid)) { choose(c, it, o); break; } } } else if (wiz) { g_free(wiz_text); wiz_text = j->text; j->text = NULL; char *b = g_path_get_basename(j->url); b[strcspn(b, "?#")] = 0; if (g_str_has_suffix(b, ".ics")) b[strlen(b) - 4] = 0; ed_set(&e_n, nm && *nm ? nm : *b && strcmp(b, "/") && !strstr(b, "@") ? b : "New Calendar"); g_free(b); } g_free(nm); cal_free(n); }
	if (c) { set_str(&c->error, j->err ? g_strdup(j->err) : NULL); if (j->err) c->fetched = time(NULL); }
	if (wiz && D.open && page == 1) { if (j->err) { set_str(&wiz_err, g_strdup(j->err)); page = 3; } else { page = 2; if (j->pub && wiz_cal) { set_str(&wiz_cal->pub, g_strdup(j->url)); set_str(&wiz_cal->error, NULL); wiz_cal->pub_auto = ck_a; mark(NULL); } } foc = page == 2 && !j->pub ? K_1 : 0; foc_win = &D; }
	do_find(); redraw();
}
static void open_import(const char *f) { ed_set(&e_a, f); pick_a = 0; open_dlg(DL_IMPORT, "Import", 402, 205); foc = K_1; }
static void open_sub(const char *u) { ed_set(&e_a, u); pick_a = 3; ck_a = false; ck_b = true; open_dlg(DL_SUB, "Subscribe to a Calendar", 520, 300); foc = K_1; }
static struct calr *own_cal(void) { struct calr *c = sel_cal ? sel_cal : sc; if (c && !c->url) return c; return write_cal(); }
static void open_pub(void) { wiz_cal = own_cal(); ed_set(&e_n, wiz_cal->name); ed_set(&e_a, wiz_cal->pub); ck_a = true; open_dlg(DL_PUB, "Publish Calendar", 530, 300); foc = K_2; }

/* ---------- commands ---------- */
static void open_opts(void) { memcpy(&O, &C.first, 0); O.first = C.first; O.work = C.work; O.d0 = C.d0; O.d1 = C.d1; O.away = C.away; O.sound = C.sound; O.len = C.len; O.rem = C.rem; O.hide = C.hide; O.trem = C.trem; memcpy(O.over, C.over, sizeof O.over); open_dlg(DL_OPT, "Options", 470, 418); }
static void menu_fill(int m) {
	struct mi *i; bool own = si && !ro();
	switch (m) {
	case 0: add(A_APPT, 0, "New &Appointment", "Ctrl+N")->ic = ic[I_APPT]; add(A_NTASK, 0, "New &Task", "Ctrl+T")->ic = ic[I_TASK]; i = add(A_NCAL, 0, "New &Calendar", NULL); i->sep = true; i->ic = ic[I_NEWCAL]; add(A_IMPORT, 0, "&Import...", NULL)->sep = true; i = add(A_EXPORT, 0, "&Export...", NULL); i = add(A_PRINT, 0, "&Print...", "Ctrl+P"); i->sep = true; i->ic = ic[I_PRINT]; add(A_OPTIONS, 0, "&Options...", NULL)->sep = true; add(A_EXIT, 0, "E&xit", NULL)->sep = true; break;
	case 1: add(A_CUT, 0, "Cu&t", "Ctrl+X")->off = !own; add(A_COPY, 0, "&Copy", "Ctrl+C")->off = !si; add(A_PASTE, 0, "&Paste", "Ctrl+V"); i = add(A_DELETE, 0, "&Delete", "Del"); i->sep = true; i->ic = ic[I_DEL]; i->off = !own && !sel_cal; break;
	case 2: case 5: { static const char *v[] = { "&Day", "Work &Week", "W&eek", "&Month" }; for (int k = 0; k < 4; k++) { char s[20]; S(s, "Ctrl+Shift+%d", k + 1); i = add(A_VIEW, k, v[k], s); i->chk = C.view == k; } if (m == 5) break; add(A_TODAY, 0, "T&oday", NULL)->sep = true; add(A_GOTO, 0, "&Go to Date...", "Ctrl+G"); i = add(A_NAV, 0, "Na&vigation Pane", "Ctrl+I"); i->sep = true; i->chk = C.nav; add(A_DET, 0, "De&tails Pane", "Ctrl+D")->chk = C.det; break; }
	case 3: { struct calr *c = sel_cal ? sel_cal : sc; add(A_PUBLISH, 0, "&Publish...", NULL)->ic = ic[I_PUB]; add(A_STOPPUB, 0, "S&top Publishing", NULL)->off = !c || !c->pub; add(A_PUBMAIL, 0, "Send Publish &E-mail...", NULL)->off = !c || !c->pub; i = add(A_SUBSCRIBE, 0, "&Subscribe...", NULL); i->sep = true; i->ic = ic[I_SUB]; add(A_MAIL, 0, "Send via E-&mail...", NULL)->off = !si; i = add(A_SYNC, 0, "S&ync", NULL); i->sep = true; i->off = !c || (!c->url && !c->pub); bool any = false; for (guint k = 0; k < cals->len; k++) { struct calr *q = cals->pdata[k]; any |= q->url || q->pub; } add(A_SYNCALL, 0, "Sync &All", NULL)->off = !any; break; }
	case 4: add(A_HELP, 0, "&View Help", "F1")->ic = ic[I_HELP]; add(A_ABOUT, 0, "&About " APP, NULL)->sep = true; break;
	case 6: add(A_CUT, 0, "Cu&t", NULL)->off = !own; add(A_COPY, 0, "&Copy", NULL); add(A_PASTE, 0, "&Paste", NULL); add(A_DELETE, 0, "&Delete", NULL)->off = !own; add(A_MAIL, 0, "Send via E-&mail...", NULL)->sep = true; break;
	case 7: add(A_APPT, 0, "New &Appointment", NULL)->ic = ic[I_APPT]; add(A_NTASK, 0, "New &Task", NULL)->ic = ic[I_TASK]; add(A_PASTE, 0, "&Paste", NULL)->sep = true; break;
	case 8: add(A_DELETE, 0, "&Delete", NULL)->ic = ic[I_DEL]; i = add(A_SYNC, 0, "S&ync", NULL); i->off = !sel_cal || (!sel_cal->url && !sel_cal->pub); add(A_EXPORT, 0, "&Export...", NULL)->sep = true; add(A_NCAL, 0, "New &Calendar", NULL)->sep = true; break;
	case 9: { static const char *v[] = { "&Due Date", "&Priority", "&Title", "&Calendar" }; add(A_NTASK, 0, "New &Task", NULL)->ic = ic[I_TASK]; add(A_DELETE, 0, "De&lete", NULL)->off = !own; for (int k = 0; k < 4; k++) { char s[60]; S(s, "Sort by %s", v[k]); i = add(A_SORT, k, s, NULL); i->chk = C.sort == k; i->sep = k == 0; } break; }
	}
}
static void menu_open(int m, double x, double y, double w, double h) { pop_begin(0, 0); menu_fill(m); pop_show(&M, x, y, w, h); }
static void open_bar(int m) { menu_open(m, menu_x[m], 0, 40, 19); bar_menu = m; }
static void do_action(int a, int arg) {
	switch (a) {
	case A_APPT: new_appt(default_time(), slot >= 0 && slot_all); break; case A_NTASK: new_task(); break;
	case A_NCAL: { struct calr *c = cal_new("New Calendar"); fresh_color(c->rgb); g_ptr_array_add(cals, c); mark(c); choose_cal(c); C.det = 1; foc = F_NAME; foc_win = &M; e_title.anc = 0; break; }
	case A_IMPORT: open_import(""); break;
	case A_EXPORT: { struct calr *c = sel_cal ? sel_cal : sc ? sc : cals->len ? cals->pdata[0] : NULL; if (!c) break; char *n = g_strdup_printf("%s.ics", c->name); for (char *p = n; *p; p++) if (*p == '/') *p = '-'; char *f = ask_file(true, "Export", n); g_free(n); if (f) { char *s = ics_write(c->name, c->items, true, true, true); if (!put_file(f, s)) say("Export", "The file cannot be written."); g_free(s); } g_free(f); break; }
	case A_PRINT: { if (!printers) printers = g_ptr_array_new_with_free_func(g_free); g_ptr_array_set_size(printers, 0); g_ptr_array_add(printers, g_strdup("Print to PDF")); const char *av[] = { "lpstat", "-e", NULL }; char *o = ask_out(av); char **l = g_strsplit(o ? o : "", "\n", -1); for (int i = 0; l[i]; i++) if (*l[i]) g_ptr_array_add(printers, g_strdup(l[i])); g_strfreev(l); g_free(o); pick_b = 0; pick_a = C.view; int n; int64_t d = view0(&n); dt_a = d * DAY; dt_b = (d + n - 1) * DAY; if (C.view == V_MONTH) { int y, m, q; civil_days(cur_day, &y, &m, &q); dt_a = days_civil(y, m, 1) * DAY; dt_b = dt_a + (mdays(y, m) - 1) * DAY; } ed_set(&e_a, "1"); open_dlg(DL_PRINT, "Print", 480, 232); break; }
	case A_OPTIONS: open_opts(); break; case A_EXIT: G.running = false; break; case A_CUT: copy_sel(); delete_sel(); break; case A_COPY: copy_sel(); break; case A_PASTE: paste(); break; case A_DELETE: delete_sel(); break;
	case A_VIEW: C.view = arg; slot = -1; break; case A_TODAY: go_day(day_of(now_local())); break; case A_GOTO: dt_a = cur_day * DAY; pick_a = C.view; open_dlg(DL_GOTO, "Go to Date", 335, 96); foc = K_1; seg = typed = 0; break; case A_NAV: C.nav ^= 1; break; case A_DET: C.det ^= 1; if (foc_win == &M && foc != F_FIND) foc = 0; break;
	case A_PUBLISH: open_pub(); break; case A_STOPPUB: { struct calr *c = sel_cal ? sel_cal : sc; if (c) { set_str(&c->pub, NULL); set_str(&c->error, NULL); mark(NULL); } break; }
	case A_PUBMAIL: { struct calr *c = sel_cal ? sel_cal : sc; if (!c || !c->pub) break; GUri *u = g_uri_parse(c->pub, G_URI_FLAGS_HAS_PASSWORD, NULL); char *s = u ? g_uri_to_string_partial(u, G_URI_HIDE_USERINFO) : g_strdup(c->pub), *b = g_strdup_printf("You can subscribe to my calendar at: %s", s); const char *av[] = { "xdg-email", "--subject", "Subscribe to my calendar", "--body", b, NULL }; spawn(av); g_free(b); g_free(s); if (u) g_uri_unref(u); break; }   /* never the password */
	case A_SUBSCRIBE: open_sub(""); break; case A_MAIL: if (si) { GPtrArray *v = g_ptr_array_new(); g_ptr_array_add(v, si); char *s = g_strconcat("FW: ", si->title, NULL); mail_items(v, s, NULL); g_free(s); g_ptr_array_free(v, TRUE); } break;
	case A_SYNC: { struct calr *c = sel_cal ? sel_cal : sc; if (c) sync_cal(c); break; } case A_SYNCALL: for (guint i = 0; i < cals->len; i++) sync_cal(cals->pdata[i]); break;
	case A_HELP: { const char *av[] = { "wayhorn-help", NULL }; spawn(av); break; } case A_ABOUT: open_dlg(DL_ABOUT, "About " APP, 420, 172); break; case A_SORT: C.sort = arg; break;
	}
	redraw();
}

/* a new value in a field of the Details pane */
static void changed(int id, cmin v) {
	if (si && !ro() && !sel_cal) switch (id) {
	case F_SD: case F_ST: { cmin a = cur_a(), d = cur_b() - a, n = id == F_SD ? day_of(v) * DAY + (a - day_of(a) * DAY) : v; move_to(n, n + d); break; }
	case F_ED: { cmin b = cur_b(), n = si->allday ? (day_of(v) + 1) * DAY : day_of(v) * DAY + (b - day_of(b) * DAY), a = cur_a(); if (n < a) n = si->allday ? a + DAY : a; move_to(a, n); break; }
	case F_ET: { cmin a = cur_a(); if (v < a) v = a; move_to(a, v); break; }
	case F_TSD: si->start = own_of(si, v); si->has_start = true; if (si->has_end && si->end < si->start) si->end = si->start; mark(sc); break; case F_TDD: si->end = own_of(si, v); si->has_end = true; if (si->has_start && si->start > si->end) si->start = si->end; mark(sc); break; case F_RD: si->remat = day_of(v) * DAY + (si->remat - day_of(si->remat) * DAY); mark(sc); break; case F_RT: si->remat = v; mark(sc); break;
	}
	if (dlg == DL_GOTO && id == K_1) dt_a = v; else if (dlg == DL_REC && id == K_7) R.until = v; else if (dlg == DL_PRINT && id == K_6) { dt_a = v; if (dt_b < v) dt_b = v; } else if (dlg == DL_PRINT && id == K_7) dt_b = v;
	redraw();
}
static void text_changed(void) {                          /* the focused text box */
	if (foc_win == &M) switch (foc) {
	case F_NAME: set_str(&sel_cal->name, g_strdup(e_title.s)); mark(sel_cal); set_title(); break; case F_TITLE: set_str(&si->title, g_strdup(e_title.s)); mark(sc); break; case F_LOC: set_str(&si->loc, g_strdup(e_loc.s)); mark(sc); break; case F_URL: set_str(&si->url, g_strstrip(g_strdup(e_url.s))); mark(sc); break; case F_NOTES: set_str(&si->notes, g_strdup(e_notes.s)); mark(sc); break; case F_FIND: do_find(); break;
	}
	redraw();
}
static void add_att(void) { if (!si || ro() || !e_att.s) return; char *a = g_strstrip(g_strdup(e_att.s)); if (*a) { for (char *p = a; *p; p++) if (strchr("\r\n\"", *p)) *p = ' '; char *l = strchr(a, '@') && !strchr(a, ' ') ? g_strconcat("ATTENDEE:mailto:", a, NULL) : g_strdup_printf("ATTENDEE;CN=\"%s\":invalid:nomail", a); g_ptr_array_add(si->att, l); mark(sc); ed_set(&e_att, ""); } g_free(a); redraw(); }
static void open_rec(void) {
	struct rule r; memset(&R, 0, sizeof R); R.until = so + 30 * DAY; struct tm q = tm_of(so); R.wd[q.tm_wday] = true; ed_set(&e_a, "1"); ed_set(&e_b, "10"); R.freq = 1;
	if (rule_parse(si, &r)) { char b[20]; R.freq = r.freq; S(b, "%d", r.interval); ed_set(&e_a, b); if (r.count) { R.end = 1; S(b, "%d", r.count); ed_set(&e_b, b); } if (r.until) { R.end = 2; R.until = day_of(r.until_c) * DAY; } if (r.freq == 1 && r.nday) { memset(R.wd, 0, sizeof R.wd); for (int i = 0; i < r.nday; i++) R.wd[r.dw[i]] = true; } if (r.freq == 2) R.mode = r.nday ? (r.dn[0] < 0 ? 3 : 2) : r.nmd && r.md[0] < 0 ? 1 : 0; }
	open_dlg(DL_REC, "Recurrence", 285, 248); foc = K_1;
}
static void apply_rec(void) {
	static const char *fn[] = { "DAILY", "WEEKLY", "MONTHLY", "YEARLY" }, *wn[] = { "SU", "MO", "TU", "WE", "TH", "FR", "SA" }; GString *g = g_string_new(NULL); g_string_printf(g, "FREQ=%s", fn[R.freq]); int iv = CLAMP(atoi(e_a.s), 1, 999); if (iv > 1) g_string_append_printf(g, ";INTERVAL=%d", iv); struct tm q = tm_of(so); int last = mdays(q.tm_year + 1900, q.tm_mon + 1);
	if (R.freq == 1) { bool one = true; for (int i = 0; i < 7; i++) if (R.wd[i] != (i == q.tm_wday)) one = false; if (!one) { int k = 0, fd = -1; for (int i = 0; i < 7; i++) { int w = (q.tm_wday + i) % 7; if (R.wd[w] && fd < 0) fd = i; } if (fd >= 0) { for (int i = 0; i < 7; i++) { int w = (C.first + i) % 7; if (R.wd[w]) g_string_append_printf(g, "%s%s", k++ ? "," : ";BYDAY=", wn[w]); } if (fd > 0) { si->start += fd * DAY; si->end += fd * DAY; so = si->start; } } } if (iv > 1 || !one) g_string_append_printf(g, ";WKST=%s", wn[C.first]); }
	if (R.freq == 2) { if (R.mode == 1) g_string_append_printf(g, ";BYMONTHDAY=%d", q.tm_mday - last - 1); else if (R.mode == 2) g_string_append_printf(g, ";BYDAY=%d%s", (q.tm_mday - 1) / 7 + 1, wn[q.tm_wday]); else if (R.mode == 3) g_string_append_printf(g, ";BYDAY=-%d%s", (last - q.tm_mday) / 7 + 1, wn[q.tm_wday]); }
	if (R.end == 1) g_string_append_printf(g, ";COUNT=%d", CLAMP(atoi(e_b.s), 1, 9999)); else if (R.end == 2) { char b[40]; if (si->allday) stamp(R.until, true, false, b, sizeof b); else stamp(floordiv(to_unix(day_of(R.until) * DAY + DAY - 1, NULL), 60), false, true, b, sizeof b); g_string_append_printf(g, ";UNTIL=%s", b); }
	set_str(&si->rrule, g_string_free(g, FALSE)); series = true; mark(sc); go_day(day_of(cur_a()));
}
static void set_simple_rule(int k) { static const char *a[] = { NULL, "FREQ=DAILY", "FREQ=WEEKLY", "FREQ=MONTHLY", "FREQ=YEARLY" }; if (k == 0) { cmin d = si->end - si->start; if (recurring()) { si->start = so; si->end = so + d; } for (guint i = sc->items->len; i-- > 0;) { struct item *o = sc->items->pdata[i]; if (o != si && o->has_recid && !strcmp(o->uid, si->uid)) g_ptr_array_remove_index(sc->items, i); } g_array_set_size(si->ex, 0); } set_str(&si->rrule, g_strdup(a[k])); if (k) { so = si->start; series = true; } mark(sc); }
/* a choice in the open list */
static void picked(int id, int k) {
	if (P.win == &M) switch (id) {
	case F_CAL: { struct calr *c = NULL; int n = 0; for (guint i = 0; i < cals->len; i++) { struct calr *q = cals->pdata[i]; if (!q->url && n++ == k) c = q; } if (!c || c == sc) break; char *u = g_strdup(si->uid); struct item *me = si; struct calr *old = sc; cmin o = so; for (guint i = 0; i < old->items->len;) { struct item *it = old->items->pdata[i]; if (!strcmp(it->uid, u)) { g_ptr_array_add(c->items, item_copy(it)); if (it == me) me = c->items->pdata[c->items->len - 1]; g_ptr_array_remove_index(old->items, i); } else i++; } g_free(u); c->on = true; mark(old); mark(c); bool s = series; choose(c, me, o); series = s; break; }
	case F_REC: if (k == 5) open_rec(); else set_simple_rule(k); break; case F_REM: si->remind = rem_v[k]; mark(sc); break; case F_PRIO: { static const int v[] = { 0, 9, 5, 1 }; si->prio = v[k]; mark(sc); break; }
	case F_TREM: si->has_remat = k == 1; if (k) { cmin d = si->has_end ? day_of(si->end) : day_of(now_local()) + 1; si->remat = d * DAY + (C.trem >= 0 ? C.trem : C.d0 * 60); } mark(sc); break;
	case F_COLOR: if (k < 12) memcpy(sel_cal->rgb, pal[k].c, sizeof sel_cal->rgb); else { const char *av[] = { "wayhorn-dialog", "--color-selection", NULL }; char *o = ask_out(av); int r, g, b; if (o && sscanf(o, "%*[^(](%d,%d,%d", &r, &g, &b) == 3) { sel_cal->rgb[0] = r / 255.0; sel_cal->rgb[1] = g / 255.0; sel_cal->rgb[2] = b / 255.0; } g_free(o); } mark(NULL); break; case F_EVERY: sel_cal->every = every_v[k]; mark(NULL); break;
	} else switch (dlg) {
	case DL_OPT: if (id == K_1) O.first = k; else if (id == K_2) { O.d0 = k; if (O.d1 <= k) O.d1 = k + 1; } else if (id == K_3) O.work = k; else if (id == K_4) { O.d1 = k + 1; if (O.d0 > k) O.d0 = k; } else if (id == K_7) O.len = len_v[k]; else if (id == K_8) O.rem = rem_v[k]; else if (id == K_9) O.hide = hide_v[k]; else if (id == K_10) O.trem = k ? (k - 1) * 60 : -1; break;
	case DL_GOTO: pick_a = k; break; case DL_IMPORT: pick_a = k; break; case DL_SUB: pick_a = k; break; case DL_REC: R.freq = k; break; case DL_PRINT: pick_b = k; break; case DL_REM: snooze = sn_v[k]; break;
	}
	redraw();
}
static void open_list(struct win *w, struct fld *f) {
	pop_begin(1, f->id); char b[80]; int id = f->id;
	#define L(...) do { S(b, __VA_ARGS__); add(A_PICK, P.n, b, NULL); } while (0)
	if (w == &M) switch (id) {
	case F_CAL: for (guint i = 0; i < cals->len; i++) { struct calr *c = cals->pdata[i]; if (!c->url) add(A_PICK, P.n, c->name, NULL)->rgb = c->rgb; } break; case F_REC: L("None"); L("Every day"); L("Weekly"); L("Monthly"); L("Yearly"); L("Advanced..."); break; case F_REM: for (unsigned i = 0; i < G_N_ELEMENTS(rem_v); i++) { rem_name(rem_v[i], b, sizeof b); add(A_PICK, i, b, NULL); } break; case F_PRIO: L("None"); L("Low"); L("Medium"); L("High"); break; case F_TREM: L("None"); L("On date"); break; case F_COLOR: for (int i = 0; i < 12; i++) add(A_PICK, i, pal[i].n, NULL)->rgb = pal[i].c; L("More colors..."); break; case F_EVERY: for (int i = 0; i < 5; i++) L("%s", every_n[i]); break;
	} else switch (dlg) {
	case DL_OPT: if (id == K_1 || id == K_3) for (int i = 0; i < 7; i++) { fmt((3 + i) * DAY, "%A", b, sizeof b); add(A_PICK, i, b, NULL); } else if (id == K_2 || id == K_4) for (int i = 0; i < 24; i++) { hour_name(i + (id == K_4), b, sizeof b); add(A_PICK, i, b, NULL); } else if (id == K_7) for (unsigned i = 0; i < G_N_ELEMENTS(len_v); i++) { f_dur(len_v[i], b, sizeof b); add(A_PICK, i, b, NULL); } else if (id == K_8) for (unsigned i = 0; i < G_N_ELEMENTS(rem_v); i++) { rem_name(rem_v[i], b, sizeof b); add(A_PICK, i, b, NULL); } else if (id == K_9) for (unsigned i = 0; i < G_N_ELEMENTS(hide_v); i++) { if (hide_v[i]) L("%d", hide_v[i]); else L("Never"); } else if (id == K_10) { L("None"); for (int i = 0; i < 24; i++) { hour_name(i, b, sizeof b); add(A_PICK, i + 1, b, NULL); } } break;
	case DL_GOTO: L("Day View"); L("Work Week View"); L("Week View"); L("Month View"); break; case DL_IMPORT: L("Create new calendar"); for (guint i = 0; i < cals->len; i++) { struct calr *c = cals->pdata[i]; if (!c->url) add(A_PICK, P.n, c->name, NULL); } break; case DL_SUB: for (int i = 0; i < 5; i++) L("%s", every_n[i]); break; case DL_REC: L("Days"); L("Weeks"); L("Months"); L("Years"); break; case DL_PRINT: for (guint i = 0; i < printers->len; i++) add(A_PICK, i, printers->pdata[i], NULL); break; case DL_REM: for (unsigned i = 0; i < G_N_ELEMENTS(sn_v); i++) { f_dur(sn_v[i], b, sizeof b); add(A_PICK, i, b, NULL); } break;
	}
	pop_show(w, f->x, f->y, f->w, f->h);
}
static void open_datecal(struct win *w, struct fld *f) { pop_begin(2, f->id); P.month = P.day = day_of(f->v); pop_show(w, f->x, f->y, f->w, f->h); }

/* ---------- a click on a field ---------- */
static void dlg_cancel(struct win *w) { if (rem_mode && w == &M) { G.running = false; return; } if (w == &Q) { win_close(&Q); if (ask_kind == ASK_DROP) dg.on = false; return; } win_close(&D); dlg = DL_NONE; g_clear_pointer(&wiz_text, g_free); }
static void rem_act(int id);
static void dlg_ok(void) {
	switch (dlg) {
	case DL_OPT: C.first = O.first; C.work = O.work; C.d0 = O.d0; C.d1 = O.d1; C.away = O.away; C.sound = O.sound; C.len = O.len; C.rem = O.rem; C.hide = O.hide; C.trem = O.trem; memcpy(C.over, O.over, sizeof C.over); cfg_save(); rem_dirty = true; save_at = ms(); dlg_cancel(&D); break;
	case DL_GOTO: { int64_t d = day_of(dt_a); int v = pick_a; dlg_cancel(&D); C.view = v; go_day(d); break; }
	case DL_IMPORT: { char *u = norm_url(e_a.s, false, NULL), *t = NULL; if (strstr(u, "://")) { char *p = g_strstrip(g_strdup(e_a.s)); g_free(u); u = p; } struct calr *into = NULL; int k = 0; for (guint i = 0; i < cals->len; i++) { struct calr *c = cals->pdata[i]; if (!c->url && ++k == pick_a) into = c; } if (!g_file_get_contents(u, &t, NULL, NULL)) set_str(&wiz_err, g_strdup("The file cannot be opened.")); else { char *b = g_path_get_basename(u); if (g_str_has_suffix(b, ".ics")) b[strlen(b) - 4] = 0; if (import_text(t, into, b) < 0) set_str(&wiz_err, g_strdup("The file is not a calendar.")); else dlg_cancel(&D); g_free(b); } g_free(t); g_free(u); break; }
	case DL_SUB: if (page == 0) { set_str(&wiz_url, norm_url(e_a.s, false, NULL)); page = 1; if (!job_start(false, wiz_id, wiz_url, NULL)) page = 0; } else if (page == 2) { struct calr *c = cal_new(*e_n.s ? e_n.s : "New Calendar"); c->url = g_strdup(wiz_url); c->every = every_v[pick_a]; c->keep_rem = ck_a; c->keep_tasks = ck_b; c->fetched = time(NULL); fresh_color(c->rgb); ics_read(c, wiz_text ? wiz_text : "", NULL); cal_strip(c); g_ptr_array_add(cals, c); mark(c); dlg_cancel(&D); choose_cal(c); } break;
	case DL_PUB: if (page == 0) { set_str(&wiz_url, norm_url(e_a.s, true, e_n.s)); if (strcmp(e_n.s, wiz_cal->name)) { set_str(&wiz_cal->name, g_strdup(e_n.s)); mark(wiz_cal); } page = 1; if (!job_start(true, wiz_id, wiz_url, ics_write(wiz_cal->name, wiz_cal->items, true, true, true))) page = 0; } else if (page == 2) { struct calr *c = wiz_cal; dlg_cancel(&D); choose_cal(c); } break;
	case DL_REC: apply_rec(); dlg_cancel(&D); break; case DL_PRINT: { dlg_cancel(&D); do_print(); break; } case DL_ABOUT: dlg_cancel(&D); break;
	}
	redraw();
}
static void click_field(struct win *w, int id) {           /* a button, a check box: released over it */
	if (w == &Q) { int k = ask_kind; if (id == K_CANCEL) { dlg_cancel(&Q); redraw(); return; } win_close(&Q);
		if (k == ASK_DELCAL) { struct calr *c = sel_cal; choose(NULL, NULL, 0); char *n = g_strconcat(c->id, ".ics", NULL), *p = cal_path(n), *b = cal_path("deleted.ics"); rename(p, b); g_free(b); g_free(p); g_free(n); g_ptr_array_remove(cals, c); mark(NULL); do_find(); }   /* the last one deleted stays as deleted.ics */
		else if (k == ASK_DEL) del_item(id == K_1); else if (k == ASK_EDIT) { if (id == K_1) series = true; else detach_occ(); px = ask_px; py = ask_py; press_details(ask_field); } else if (k == ASK_DROP) { if (id == K_1) series = true; else detach_occ(); move_to(drop_a, drop_b); }
		redraw(); return; }
	if (rem_mode) { rem_act(id); return; }
	if (w == &D) {
		if (id == K_CANCEL) { dlg_cancel(&D); redraw(); return; } if (id == K_OK) { dlg_ok(); return; }
		switch (dlg) {
		case DL_OPT: if (id == K_5) O.away ^= 1; else if (id == K_6) O.sound ^= 1; else if (id == K_11) { const char *av[] = { "wayhorn-dialog", "--color-selection", NULL }; char *o = ask_out(av); int r, g, b; if (o && sscanf(o, "%*[^(](%d,%d,%d", &r, &g, &b) == 3) { O.over[0] = r / 255.0; O.over[1] = g / 255.0; O.over[2] = b / 255.0; } g_free(o); } break;
		case DL_IMPORT: if (id == K_2) { char *f = ask_file(false, "Import", NULL); if (f) ed_set(&e_a, f); g_free(f); } break; case DL_SUB: if (id == K_3) ck_a ^= 1; else if (id == K_4) ck_b ^= 1; else if (id == K_5) { page = 0; foc = K_1; } break;
		case DL_PUB: if (id == K_3) { char *n = g_strdup_printf("%s.ics", e_n.s), *f = ask_file(true, "Select location to publish calendar", n); if (f) ed_set(&e_a, f); g_free(f); g_free(n); } else if (id == K_4) ck_a ^= 1; else if (id == K_5) page = 0; else if (id == K_6) { choose_cal(wiz_cal); do_action(A_PUBMAIL, 0); dlg_cancel(&D); } break;
		case DL_REC: if (id == K_3 || id == K_4 || id == K_6) { R.end = id == K_3 ? 0 : id == K_4 ? 1 : 2; foc = id == K_4 ? K_5 : id == K_6 ? K_7 : 0; foc_win = &D; } else if (id >= K_8 && id <= K_11) R.mode = id - K_8; else if (id >= K_DAY0 && id < K_DAY0 + 7) R.wd[id - K_DAY0] ^= 1; break; case DL_PRINT: if (id >= K_2 && id <= K_5) pick_a = id - K_2; break;
		}
		redraw(); return;
	}
	switch (id) {
	case F_ALL: { cmin a = cur_a(), b = cur_b(); cmin d0 = day_of(a); bool rc = recurring(); cmin own0 = day_of(so); if (!si->allday) { cmin e = day_of(MAX(b - 1, a)); set_str(&si->tzid, NULL); si->allday = true; if (rc) { cmin n = e - d0 + 1; si->start = day_of(si->start) * DAY; si->end = si->start + n * DAY; so = own0 * DAY; for (guint i = 0; i < si->ex->len; i++) { cmin *x = &g_array_index(si->ex, cmin, i); *x = day_of(*x) * DAY; } } else { si->start = d0 * DAY; si->end = (e + 1) * DAY; so = si->start; } } else { cmin t = C.d0 * 60; si->allday = false; set_str(&si->tzid, g_strdup(local_id)); si->start = day_of(si->start) * DAY + t; si->end = si->start + C.len; so = day_of(so) * DAY + t; for (guint i = 0; i < si->ex->len; i++) g_array_index(si->ex, cmin, i) += t; } mark(sc); break; }
	case F_DONE: si->done ^= 1; si->done_at = si->done ? now_local() : 0; mark(sc); break; case F_ATTB: add_att(); break; case F_INV: { GString *to = g_string_new(NULL); for (guint i = 0; i < si->att->len; i++) { const char *m = strcasestr(si->att->pdata[i], "mailto:"); if (m) g_string_append_printf(to, "%s%s", to->len ? "," : "", m + 7); } GPtrArray *v = g_ptr_array_new(); g_ptr_array_add(v, si); char *s = g_strconcat("INVITE: ", si->title, NULL); mail_items(v, s, to->len ? to->str : NULL); g_free(s); g_ptr_array_free(v, TRUE); g_string_free(to, TRUE); break; }
	case F_URLGO: { char *u = strstr(si->url, "://") ? g_strdup(si->url) : g_strconcat("https://", si->url, NULL); if (!g_ascii_strncasecmp(u, "http://", 7) || !g_ascii_strncasecmp(u, "https://", 8)) { const char *av[] = { "xdg-open", u, NULL }; spawn(av); } g_free(u); break; }
	case F_KREM: sel_cal->keep_rem ^= 1; cal_strip(sel_cal); mark(sel_cal); if (sel_cal->keep_rem) sync_cal(sel_cal); break; case F_KTASK: sel_cal->keep_tasks ^= 1; cal_strip(sel_cal); mark(sel_cal); if (sel_cal->keep_tasks) sync_cal(sel_cal); break; case F_SYNC: sync_cal(sel_cal); break; case F_PAUTO: sel_cal->pub_auto ^= 1; mark(sel_cal); break; case F_STOP: do_action(A_STOPPUB, 0); break; case F_PUB: open_pub(); break;
	default: if (id >= F_ATT0 && id < F_ATT0 + 12 && si && (guint)(id - F_ATT0) < si->att->len) { g_ptr_array_remove_index(si->att, id - F_ATT0); mark(sc); }
	}
	redraw();
}
static double click_t; static int clicks; static double click_x, click_y;
static void press_field(struct win *w, int fi, int id) {   /* the button went down on it */
	struct fld *f = fget(fi, id); press_f = 0; if (!f || f->off) return; if (f->type != T_LABEL) { foc = id; foc_win = w; typed = 0; }
	switch (f->type) {
	case T_EDIT: { struct ed *e = f->e; if (!e->s) ed_set(e, ""); int at = ed_at(e, px - f->x - 4, e->multi ? py - f->y - 4 : 5, f->w - 8); e->cur = e->anc = at; if (clicks == 2) { while (e->anc > 0 && word(g_utf8_prev_char(e->s + e->anc))) e->anc = g_utf8_prev_char(e->s + e->anc) - e->s; while (e->s[e->cur] && word(e->s + e->cur)) e->cur = g_utf8_next_char(e->s + e->cur) - e->s; } else if (clicks == 3) { e->anc = 0; e->cur = strlen(e->s); } ed_drag = true; break; }
	case T_COMBO: open_list(w, f); break;
	case T_DATE: if (f->box && px < f->x + 21) { if (id == F_TSD) { si->has_start ^= 1; if (si->has_start) si->start = own_of(si, f->v); } else { si->has_end ^= 1; if (si->has_end) si->end = own_of(si, f->v); } mark(sc); break; } if (f->box && !f->on) break; if (px > f->x + f->w - 31) { open_datecal(w, f); break; } /* fall through */
	case T_TIME: { if (f->type == T_TIME && px > f->x + f->w - 18) { char b[16]; const char *sp; int k = segs(f, seg, b, sizeof b, &sp); if (!k) k = 'H'; changed(id, seg_step(f->v, k, py < f->y + f->h / 2 ? 1 : -1, -1)); break; } double x = f->x + 3 + (f->box ? 19 : 0); char b[16]; const char *sp; for (int s = 0; segs(f, s, b, sizeof b, &sp); s++) { double tw = ui_text_width(ui_font, b) + 1; if (px < x + tw + 4 || !*sp) { seg = s; break; } x += tw + ui_text_width(ui_font, sp) + 1; } break; }
	default: press_f = id;
	}
	redraw();
}
static void press_details(int id) { build_details(); if (id == F_ATTB || id == F_INV || id == F_URLGO || !si || sel_cal) { press_field(&M, 0, id); return; } if (need_scope(id)) { press_f = 0; return; } struct fld *f = fget(0, id); if (!f || f->off) return; if (f->type == T_CHECK && !mdown) click_field(&M, id); else press_field(&M, 0, id); }

/* ---------- the pointer on the main window ---------- */
static int drag_sb; static double sb_off;                  /* 1 the grid's scroll bar, 2 the Details pane's */
static cmin at_time(bool *all) { double w = grid_cw; int64_t d = grid_d0 + CLAMP((int)((px - grid_x) / w), 0, grid_n - 1); *all = py < grid_y; double m = (py - grid_y + grid_scroll) * 60 / HR; return d * DAY + CLAMP((int)m, 0, DAY - 1); }
static int64_t month_at(void) { int c = CLAMP((int)((px - mon_x) / mon_w), 0, 6), r = CLAMP((int)((py - mon_y) / mon_h), 0, 5); return mon_d0 + r * 7 + c; }
static struct hot *hot_at(void) { for (int i = n_hot; i-- > 0;) if (in(hots[i].x, hots[i].y, hots[i].w, hots[i].h)) return &hots[i]; return NULL; }
static bool sb_press(double x, double y, double vh, double th, double *scroll, double mx, double pg, int id) { if (!in(x, y, 17, vh) || mx <= 0) return false; double ty = y + 17 + (vh - 34 - th) * *scroll / mx; if (py < y + 17) *scroll -= 20; else if (py > y + vh - 17) *scroll += 20; else if (py < ty) *scroll -= pg; else if (py > ty + th) *scroll += pg; else { drag_sb = id; sb_off = py - ty; } *scroll = CLAMP(*scroll, 0, mx); redraw(); return true; }
static void press_main(bool right) {
	if (!right) { for (int i = 0; i < 5; i++) if (py < 19 && px >= menu_x[i] && px < menu_x[i + 1]) { if (bar_menu == i) close_pop(); else open_bar(i); return; }
		if (py >= 20 && py < TOP) { if (in(find_x(), 24, 232, 23)) { if (finding() && px > find_x() + 206) { ed_set(&e_find, ""); do_find(); foc = 0; } else { foc = F_FIND; foc_win = &M; if (!e_find.s) ed_set(&e_find, ""); e_find.cur = e_find.anc = ed_at(&e_find, px - find_x() - 5, 5, 200); if (clicks > 1) e_find.anc = 0; } redraw(); return; } for (int i = 0; i < NTB; i++) if (tb[i].w && in(tb[i].x, 22, tb[i].w, 26)) { if (tb[i].act == A_VMENU) menu_open(5, tb[i].x, 22, tb[i].w, 26); else do_action(tb[i].act, 0); return; } return; } }
	if (py < TOP) return;
	if (C.nav && px < NAVW) {
		if (foc_win == &M) foc = 0; int ar; int64_t d = mini_hit(33, TOP + 34, mini_month, &ar); if (py < CAL_Y) { if (ar) mini_month = add_months(mini_month, ar); else if (d >= 0) go_day(d); redraw(); return; }
		if (py < TASK_Y) { int i = floor((py - CAL_Y - 26 + cal_scroll) / 20); if (py > CAL_Y + 25 && i >= 0 && i < (int)cals->len) { struct calr *c = cals->pdata[i]; if (!right && px >= 20 && px < 39) { c->on ^= 1; if (!c->on && sc == c) choose(NULL, NULL, 0); mark(NULL); do_find(); } else { choose_cal(c); if (clicks == 2 && !right) { C.det = 1; foc = F_NAME; foc_win = &M; e_title.anc = 0; } if (right) menu_open(8, px, py, 1, 1); } } else { choose(NULL, NULL, 0); if (right) { pop_begin(0, 0); add(A_NCAL, 0, "New &Calendar", NULL)->ic = ic[I_NEWCAL]; pop_show(&M, px, py, 1, 1); } } redraw(); return; }
		int i = floor((py - TASK_Y - 28 + task_scroll) / 21); if (py > TASK_Y + 25 && i >= 0 && i < (int)tasks->len) { struct tk t = *(struct tk *)tasks->pdata[i]; choose(t.c, t.it, 0); if (!right && px >= 6 && px < 23) { if (!t.c->url) click_field(&M, F_DONE); } else if (!right && clicks == 2) focus_title(); if (right) menu_open(9, px, py, 1, 1); } else { choose(NULL, NULL, 0); if (right) menu_open(9, px, py, 1, 1); else if (clicks == 2 && py > TASK_Y + 25) new_task(); } redraw(); return;
	}
	if (C.det && px >= M.w - detw()) { if (right) return; double vh = M.h - TOP - 25; if (det_max() > 0 && sb_press(M.w - 17, TOP + 25, vh, fmax(30, (vh - 34) * vh / det_h), &det_scroll, det_max(), vh - 40, 2)) return; build_details(); int id = py > TOP + 25 ? fhit(0) : 0; if (id) press_details(id); else { foc = 0; redraw(); } return; }
	if (foc_win == &M) foc = 0;
	if (finding() && py < TOP + 150) { int i = floor((py - TOP - 46 + find_scroll) / 19); if (py > TOP + 45 && i >= 0 && i < (int)finds->len) { struct occ o = g_array_index(finds, struct occ, i); choose(o.c, o.it, o.occ); if (o.a && !o.it->task) { go_day(day_of(o.a)); if (C.view != V_MONTH && !o.it->allday) grid_scroll = fmax(0, (o.a - day_of(o.a) * DAY) / 60.0 * HR - 60); } C.det = 1; } redraw(); return; }
	double vh = grid_h(); if (C.view != V_MONTH && !right && sb_press(cx() + cw() - 17, grid_y, vh, fmax(30, (vh - 34) * vh / (24 * HR)), &grid_scroll, fmax(0, 24 * HR - vh), vh - 40, 1)) return;
	struct hot *h = hot_at(); if (h && (C.view == V_MONTH || py >= grid_y || h->y < grid_y - 5)) {
		struct occ o = h->o; int part = h->part; bool same = si == o.it && (!recurring() || so == o.occ); if (!same) choose(o.c, o.it, o.occ); if (C.view == V_MONTH) cur_day = mini_month = month_at(); if (right) { menu_open(6, px, py, 1, 1); return; } if (clicks == 2) { if (!ro()) { focus_title(); need_scope(F_TITLE); } redraw(); return; }
		if (!o.c->url) { dg.on = true; dg.moved = false; dg.part = o.it->allday ? 0 : part; dg.o = o; dg.a = o.a; dg.b = o.b; dg.x = px; dg.y = py; bool all; dg.grab = C.view == V_MONTH ? month_at() * DAY : at_time(&all); } redraw(); return; }
	choose(NULL, NULL, 0); if (C.view == V_MONTH) { if (py < mon_y) return; int64_t d = month_at(); go_day(d); if (clicks == 2 && !right) new_appt(d * DAY + C.d0 * 60, false); }
	else { if (px < grid_x || py < strip_y) return; bool all; cmin t = at_time(&all); slot = all ? day_of(t) * DAY : t / 30 * 30; slot_all = all; cur_day = C.view == V_DAY ? cur_day : day_of(slot); mini_month = cur_day; if (clicks == 2 && !right) new_appt(slot, all); }
	if (right) menu_open(7, px, py, 1, 1); redraw();
}
static void drag_move(void) {
	if (drag_sb == 1) { double vh = grid_h(), th = fmax(30, (vh - 34) * vh / (24 * HR)), mx = fmax(0, 24 * HR - vh); grid_scroll = CLAMP((py - sb_off - grid_y - 17) * mx / (vh - 34 - th), 0, mx); redraw(); return; } if (drag_sb == 2) { double vh = M.h - TOP - 25, th = fmax(30, (vh - 34) * vh / det_h); det_scroll = CLAMP((py - sb_off - TOP - 42) * det_max() / (vh - 34 - th), 0, det_max()); redraw(); return; }
	if (!dg.on) return; if (!dg.moved && hypot(px - dg.x, py - dg.y) < 5) return; dg.moved = true;
	if (C.view == V_MONTH) { cmin d = month_at() * DAY - dg.grab; dg.a = dg.o.a + d; dg.b = dg.o.b + d; } else { bool all; cmin t = at_time(&all), d = t - dg.grab; if (dg.o.it->allday || dg.o.b - dg.o.a >= DAY) d = (day_of(t) - day_of(dg.grab)) * DAY; else { if (py < grid_y + 12) grid_scroll = fmax(0, grid_scroll - 10); else if (py > M.h - 12) grid_scroll = fmin(fmax(0, 24 * HR - grid_h()), grid_scroll + 10); }
		#define SNAP(v) floordiv((v) + 7, 15) * 15
		if (dg.part == 1) { dg.a = MIN(SNAP(dg.o.a + d), dg.o.b - 15); } else if (dg.part == 2) dg.b = MAX(SNAP(dg.o.b + d), dg.o.a + 15); else { cmin l = dg.o.b - dg.o.a; dg.a = dg.o.it->allday ? dg.o.a + d : dg.o.a + SNAP(d); dg.b = dg.a + l; } }
	redraw();
}
static void drag_end(void) { drag_sb = 0; if (!dg.on) return; dg.on = false; if (!dg.moved || si != dg.o.it) return; if (dg.a == dg.o.a && dg.b == dg.o.b) { redraw(); return; } if (recurring() && !series) { drop_a = dg.a; drop_b = dg.b; open_ask(ASK_DROP, APP, "Do you want to change the entire series of the recurring appointment, or only change this occurrence?"); return; } move_to(dg.a, dg.b); if (C.view == V_MONTH) go_day(day_of(dg.a)); }

/* ---------- the Reminder window ---------- */
static void rem_load(void) { char keep[400] = ""; if (dues && due_sel < (int)dues->len) S(keep, "%s", g_array_index(dues, struct due, due_sel).key); cals_load(); if (dues) g_array_free(dues, TRUE); dues = g_array_new(FALSE, FALSE, sizeof(struct due)); rem_scan(dues); if (due_sel >= (int)dues->len) due_sel = MAX(0, (int)dues->len - 1); for (guint i = 0; i < dues->len; i++) if (!strcmp(keep, g_array_index(dues, struct due, i).key)) due_sel = i; }
static void draw_rem(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); nF[1] = 0; dlg = DL_REM; struct fld *f; char t[400], a[60], b[24]; if (!dues->len) return; struct due *d = &g_array_index(dues, struct due, due_sel); icon(cr, d->it->task ? ic[I_TASK] : ic[I_CAL], 11, 11); textg(cr, ui_font_bold, *d->it->title ? d->it->title : "Unnamed item", 32, 12, M.w - 44, 0, 0); f_long(d->when, a, sizeof a); f_time(d->when, b, sizeof b);
	if (d->it->allday) S(t, d->it->task ? "Due: %s" : "Start time: %s", a); else S(t, d->it->task ? "Due: %s %s" : "Start time: %s %s", a, b); text(cr, t, 32, 34, M.w - 44, 0); if (*d->it->loc) { S(t, "Location: %s", d->it->loc); text(cr, t, 32, 52, M.w - 44, 0); }
	double w = M.w - 22; ui_list_box(cr, 11, 78, w, 127); rgb(cr, 12, 79, w - 2, 20, 244, 246, 250); text(cr, "Subject", 18, 81, 200, 0); text(cr, "Due in", 11 + w - 130, 81, 120, 0); for (guint i = 0; i < dues->len && i < 5; i++) { int k = i + MAX(0, due_sel - 4); if (k >= (int)dues->len) break; struct due *q = &g_array_index(dues, struct due, k); double y = 101 + i * 20; if (k == due_sel) ui_glass_hover(cr, 13, y, w - 4, 19, 2, 1); icon(cr, q->it->task ? ic[I_TASK] : ic[I_CAL], 16, y + 1); text(cr, *q->it->title ? q->it->title : "Unnamed item", 36, y + 2, w - 170, 0); due_in(q, t, sizeof t); text(cr, t, 11 + w - 130, y + 2, 120, 0); field(1, K_ROW0 + k, T_LIST, 12, y, w - 2, 20, NULL); }
	field(1, K_1, T_BTN, 11, 213, 90, 23, "Dismiss All"); field(1, K_2, T_BTN, M.w - 198, 213, 90, 23, "View Item"); field(1, K_3, T_BTN, M.w - 101, 213, 90, 23, "Dismiss"); field(1, 0, T_LABEL, 11, 242, 400, 18, "Click Snooze to be reminded again in:"); f_dur(snooze, t, sizeof t); field(1, K_4, T_COMBO, 11, 264, M.w - 121, 23, t); f = field(1, K_OK, T_BTN, M.w - 101, 264, 90, 23, "Snooze"); f->def = true; draw_fields(cr, 1, &M);
}
static char *self;
static void rem_title(void) { char t[60]; S(t, "%u Reminder%s", dues->len, dues->len == 1 ? "" : "s"); xdg_toplevel_set_title(M.top, t); }
static void rem_act(int id) {
	if (id >= K_ROW0 && id < K_ROW0 + 2000) { due_sel = id - K_ROW0; redraw(); return; } if (!dues->len) return; struct due *d = &g_array_index(dues, struct due, due_sel);
	if (id == K_1) for (guint i = 0; i < dues->len; i++) rem_set(g_array_index(dues, struct due, i).key, 0); else if (id == K_3) rem_set(d->key, 0); else if (id == K_OK) rem_set(d->key, time(NULL) + snooze * 60); else if (id == K_2) { char o[32]; S(o, "%lld", (long long)d->occ); const char *av[] = { self, "--show", d->it->uid, o, NULL }; spawn(av); return; } else return;
	rem_load(); rem_plan(C.away); if (!dues->len) G.running = false; else { rem_title(); redraw(); }
}

/* ---------- input ---------- */
static struct xkb_context *xc; static struct xkb_keymap *xm; static struct xkb_state *xs_; static int rp_rate = 25, rp_delay = 500; static uint32_t rp_key; static double rp_at;
static void kb_map(void *d, struct wl_keyboard *k, uint32_t f, int fd, uint32_t n) { (void)d; (void)k; if (f == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { char *m = mmap(NULL, n, PROT_READ, MAP_PRIVATE, fd, 0); if (m != MAP_FAILED) { if (xs_) xkb_state_unref(xs_); if (xm) xkb_keymap_unref(xm); xm = xkb_keymap_new_from_string(xc, m, XKB_KEYMAP_FORMAT_TEXT_V1, 0); xs_ = xkb_state_new(xm); munmap(m, n); } } close(fd); }
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *f, struct wl_array *a) { (void)d; (void)k; (void)a; last_serial = s; kb_surf = f; redraw(); }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *f) { (void)d; (void)k; (void)s; (void)f; kb_surf = NULL; rp_key = 0; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t a, uint32_t b, uint32_t c, uint32_t g) { (void)d; (void)k; (void)s; if (xs_) xkb_state_update_mask(xs_, a, b, c, 0, 0, g); }
static void kb_rep(void *d, struct wl_keyboard *k, int32_t r, int32_t l) { (void)d; (void)k; rp_rate = r; rp_delay = l; }
static void step_view(int dir) { int64_t d = cur_day; go_day(C.view == V_DAY ? d + dir : C.view == V_MONTH ? add_months(d, dir) : d + 7 * dir); }
static void next_field(int fi, struct win *w, int dir) { int n = nF[fi], at = -1; for (int i = 0; i < n; i++) if (FL[fi][i].id == foc && foc_win == w) at = i; for (int k = 1; k <= n; k++) { int i = ((at + dir * k) % n + n) % n; if (at < 0 && dir < 0) i = n - k; struct fld *f = &FL[fi][i]; if (f->id && !f->off && f->type != T_LABEL && f->type != T_LIST) { foc = f->id; foc_win = w; seg = typed = 0; if (f->type == T_EDIT) { if (!f->e->s) ed_set(f->e, ""); f->e->anc = 0; f->e->cur = strlen(f->e->s); } if (w == &M) { if (f->y + f->h > M.h) det_scroll = fmin(det_max(), det_scroll + f->y + f->h - M.h + 10); if (f->y < TOP + 30) det_scroll = fmax(0, det_scroll - (TOP + 40 - f->y)); } return; } } }
static void key(xkb_keysym_t s, const char *u, bool ctrl, bool shift, bool alt) {
	xkb_keysym_t l = xkb_keysym_to_lower(s); if (P.open) { if (s == XKB_KEY_Escape) close_pop(); else if (P.kind != 2 && (s == XKB_KEY_Down || s == XKB_KEY_Up)) { for (int k = 0, i = P.hov; k < P.n; k++) { i = i < 0 ? (s == XKB_KEY_Down ? 0 : P.n - 1) : (i + (s == XKB_KEY_Down ? 1 : P.n - 1)) % P.n; if (!P.it[i].off) { P.hov = i; break; } } paint_to(P.s, P.w, P.h, draw_pop); } else if (bar_menu >= 0 && (s == XKB_KEY_Left || s == XKB_KEY_Right)) open_bar((bar_menu + (s == XKB_KEY_Right ? 1 : 4)) % 5); else if (s == XKB_KEY_Return && P.hov >= 0 && P.kind != 2) { struct mi m = P.it[P.hov]; int id = P.id; close_pop(); if (m.act == A_PICK) picked(id, m.arg); else do_action(m.act, m.arg); }
		else if (P.kind == 0) for (int i = 0; i < P.n; i++) { const char *a = strchr(P.it[i].t, '&'); if (a && !P.it[i].off && l == (xkb_keysym_t)g_ascii_tolower(a[1])) { struct mi m = P.it[i]; close_pop(); do_action(m.act, m.arg); break; } }
		return; }
	if (Q.open) { if (s == XKB_KEY_Escape) dlg_cancel(&Q); else if (s == XKB_KEY_Return) click_field(&Q, ask_kind == ASK_EDIT || ask_kind == ASK_DROP || ask_kind == ASK_DEL ? K_2 : K_CANCEL); return; }
	struct win *w = D.open ? &D : &M; int fi = D.open || rem_mode; if (!fi) build_details();
	if (rem_mode) { if (s == XKB_KEY_Up && due_sel > 0) due_sel--; else if (s == XKB_KEY_Down && due_sel + 1 < (int)dues->len) due_sel++; else if (s == XKB_KEY_Return) rem_act(foc && foc != K_4 ? foc : K_OK); else if (s == XKB_KEY_Tab) next_field(1, &M, shift ? -1 : 1); else if (s == XKB_KEY_Escape) G.running = false; redraw(); return; }
	if (alt && s == XKB_KEY_F4) { if (D.open) dlg_cancel(&D); else G.running = false; return; }
	if (!D.open) { if (alt) { static const char mk[] = "fevsh"; for (int i = 0; i < 5; i++) if (l == (xkb_keysym_t)mk[i]) { open_bar(i); return; } } if (s == XKB_KEY_F10) { open_bar(0); return; } if (s == XKB_KEY_F1) { do_action(A_HELP, 0); return; } if (s == XKB_KEY_F5) { do_action(A_SYNCALL, 0); return; }
		if (ctrl && shift && rp_key >= 2 && rp_key <= 5) { do_action(A_VIEW, rp_key - 2); return; } if (ctrl) { static const struct { char k; int a; } ck[] = { { 'n', A_APPT }, { 't', A_NTASK }, { 'p', A_PRINT }, { 'g', A_GOTO }, { 'i', A_NAV }, { 'd', A_DET } }; for (int i = 0; i < 6; i++) if (l == (xkb_keysym_t)ck[i].k) { do_action(ck[i].a, 0); return; } if (l == 'f' || l == 'e') { foc = F_FIND; foc_win = &M; if (!e_find.s) ed_set(&e_find, ""); e_find.anc = 0; redraw(); return; } } }
	if (s == XKB_KEY_Tab || s == XKB_KEY_ISO_Left_Tab) { next_field(fi, w, shift || s == XKB_KEY_ISO_Left_Tab ? -1 : 1); redraw(); return; }
	struct fld *f = foc_win == w && foc ? fget(fi, foc) : NULL; struct fld tmp = { .type = T_EDIT, .e = &e_find, .w = 208 }; if (foc == F_FIND && w == &M && foc_win == &M) f = &tmp;
	if (s == XKB_KEY_Escape) { if (D.open) dlg_cancel(&D); else if (foc == F_FIND) { ed_set(&e_find, ""); do_find(); foc = 0; } else if (dg.on) dg.on = false; else foc = 0; redraw(); return; }
	if (f && f->type == T_EDIT) {
		struct ed *e = f->e; if (s == XKB_KEY_Return || s == XKB_KEY_KP_Enter) { if (D.open) { struct fld *o = fget(1, K_OK); if (o && !o->off) dlg_ok(); return; } if (foc == F_ATT) { add_att(); return; } if (!e->multi) { foc = 0; redraw(); return; } }
		if (!D.open && w == &M && si && !ro() && f->id && !(ctrl && (l == 'c' || l == 'a')) && !(s >= XKB_KEY_Home && s <= XKB_KEY_End) && need_scope(foc)) return;
		if (ed_key(e, s, u, ctrl, shift, f->w - 8)) text_changed(); ed_view(e, f->w - 8 - (f == &tmp ? 0 : 0), e->multi ? f->h - 7 : 17); redraw(); return;
	}
	if (f && (f->type == T_DATE || f->type == T_TIME) && !f->off) {
		char b[16]; const char *sp; int k = segs(f, seg, b, sizeof b, &sp); if (!k) { seg = 0; k = segs(f, 0, b, sizeof b, &sp); } bool dig = s >= XKB_KEY_0 && s <= XKB_KEY_9, kp = s >= XKB_KEY_KP_0 && s <= XKB_KEY_KP_9, mine = dig || kp || s == XKB_KEY_Up || s == XKB_KEY_Down || s == XKB_KEY_Left || s == XKB_KEY_Right || (k == 'p' && (l == 'a' || l == 'p'));
		if (mine && !D.open && need_scope(foc)) return; if (s == XKB_KEY_Left) { if (seg > 0) seg--; typed = 0; } else if (s == XKB_KEY_Right) { if (segs(f, seg + 1, b, sizeof b, &sp)) seg++; typed = 0; } else if (s == XKB_KEY_Up || s == XKB_KEY_Down) { typed = 0; changed(foc, seg_step(f->v, k, s == XKB_KEY_Up ? 1 : -1, -1)); }
		else if (dig || kp) { typed = (typed % (k == 'y' ? 1000 : 10)) * 10 + (kp ? s - XKB_KEY_KP_0 : s - XKB_KEY_0); if (k == 'y' ? typed >= 1000 : typed > 0 || k == 'H' || k == 'M') changed(foc, seg_step(f->v, k, 0, typed)); if (k != 'y' && typed * 10 > (k == 'M' ? 59 : k == 'H' ? h12 ? 12 : 23 : k == 'm' ? 12 : 31) && segs(f, seg + 1, b, sizeof b, &sp)) { seg++; typed = 0; } } else if (k == 'p' && (l == 'a' || l == 'p')) { if ((tm_of(f->v).tm_hour >= 12) != (l == 'p')) changed(foc, seg_step(f->v, 'p', 0, -1)); }
		if (mine) { redraw(); return; }
	}
	if (f && s == XKB_KEY_space && (f->type == T_CHECK || f->type == T_RADIO || f->type == T_BTN)) { if (D.open || !need_scope(foc)) click_field(w, foc); return; } if (f && f->type == T_COMBO && (s == XKB_KEY_space || s == XKB_KEY_Down || s == XKB_KEY_Up)) { if (D.open || !need_scope(foc)) open_list(w, f); return; }
	if (D.open) { if (s == XKB_KEY_Return) { struct fld *o = fget(1, K_OK); if (f && f->type == T_BTN) click_field(&D, foc); else if (o && !o->off) dlg_ok(); } return; }
	if (ctrl && l == 'c') do_action(A_COPY, 0); else if (ctrl && l == 'x') { if (si && !ro()) do_action(A_CUT, 0); } else if (ctrl && l == 'v') do_action(A_PASTE, 0); else if (s == XKB_KEY_Delete) delete_sel(); else if (s == XKB_KEY_Return && si && !ro()) focus_title();
	else if (s == XKB_KEY_Left || s == XKB_KEY_Right) go_day(cur_day + (s == XKB_KEY_Right ? 1 : -1)); else if (s == XKB_KEY_Up || s == XKB_KEY_Down) { int d = s == XKB_KEY_Down ? 1 : -1; if (C.view == V_MONTH) go_day(cur_day + 7 * d); else { grid_scroll = CLAMP(grid_scroll + d * 20, 0, fmax(0, 24 * HR - grid_h())); redraw(); } } else if (s == XKB_KEY_Prior || s == XKB_KEY_Next) step_view(s == XKB_KEY_Next ? 1 : -1); else if (s == XKB_KEY_Home) do_action(A_TODAY, 0);
}
static void key_code(uint32_t k) { if (!xs_) return; char u[32] = ""; xkb_state_key_get_utf8(xs_, k + 8, u, sizeof u); xkb_keysym_t s = xkb_state_key_get_one_sym(xs_, k + 8); bool c = xkb_state_mod_name_is_active(xs_, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0, sh = xkb_state_mod_name_is_active(xs_, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0, a = xkb_state_mod_name_is_active(xs_, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0; key(s, a ? "" : u, c, sh, a); }
static void kb_key(void *d, struct wl_keyboard *kb, uint32_t s, uint32_t t, uint32_t k, uint32_t st) { (void)d; (void)kb; (void)t; last_serial = s; if (st != WL_KEYBOARD_KEY_STATE_PRESSED) { if (k == rp_key) rp_key = 0; return; } rp_key = k; rp_at = ms() + rp_delay; key_code(k); if (!xm || !xkb_keymap_key_repeats(xm, k + 8) || rp_rate <= 0) rp_key = 0; }
static const struct wl_keyboard_listener kb_l = { kb_map, kb_enter, kb_leave, kb_key, kb_mods, kb_rep };
static struct win *under(void) { for (int i = 0; i < 3; i++) if (wins[i]->open && wins[i]->s == ptr_surf) return wins[i]; return NULL; }
static void hover(void) { struct win *w = under(); int h = 0; if (w == &M && !rem_mode) { build_details(); if (px > M.w - detw() && py > TOP + 25) h = fhit(0); } else if (w) h = fhit(1); hot_f = h; hot_win = w; redraw(); }
static void pop_move(void) { if (P.kind == 2) return; int r = -1; for (int i = 0; i < P.n; i++) { double y = it_y(i); if (py >= y && py < y + it_h()) r = i; } if (r != P.hov) { P.hov = r; paint_to(P.s, P.w, P.h, draw_pop); } }
static void p_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *f, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; last_serial = s; ptr_surf = f; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); if (P.open && f == P.s) pop_move(); else hover(); }
static void p_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *f) { (void)d; (void)p; (void)s; if (f == ptr_surf) ptr_surf = NULL; px = py = -1; hot_f = 0; redraw(); }
static void p_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); if (P.open && ptr_surf == P.s) { pop_move(); return; }
	if (P.open && bar_menu >= 0 && ptr_surf == M.s && py < 19) for (int i = 0; i < 5; i++) if (px >= menu_x[i] && px < menu_x[i + 1] && i != bar_menu) { open_bar(i); return; }
	if (mdown && ed_drag) { struct win *w = under(); struct fld *f = w && foc_win == w ? fget(w != &M, foc) : NULL; if (f && f->type == T_EDIT) { f->e->cur = ed_at(f->e, px - f->x - 4, f->e->multi ? py - f->y - 4 : 5, f->w - 8); redraw(); } else if (foc == F_FIND) { e_find.cur = ed_at(&e_find, px - find_x() - 5, 5, 200); redraw(); } return; }
	if (mdown && (dg.on || drag_sb)) { drag_move(); return; } hover();
}
static void p_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t st) {
	(void)d; (void)p; (void)t; last_serial = s; bool dn = st == WL_POINTER_BUTTON_STATE_PRESSED;
	if (P.open && ptr_surf == P.s) { if (P.kind == 2) { if (!dn) return; int ar; int64_t q = mini_hit(12, 6, P.month, &ar); if (ar) { P.month = add_months(P.month, ar); paint_to(P.s, P.w, P.h, draw_pop); } else if (q >= 0) { int id = P.id; struct fld *f = fget(P.win != &M, id); cmin v = f ? q * DAY + (f->v - day_of(f->v) * DAY) : q * DAY; close_pop(); changed(id, v); } return; } if (!dn && P.hov >= 0 && !P.it[P.hov].off) { struct mi m = P.it[P.hov]; int id = P.id; close_pop(); if (m.act == A_PICK) picked(id, m.arg); else do_action(m.act, m.arg); } return; }
	struct win *w = under(); if (!w) return; if ((Q.open && w != &Q) || (D.open && w == &M)) return;
	if (b == BTN_LEFT) mdown = dn; if (dn) { if (P.open && !(bar_menu >= 0 && py < 19)) { close_pop(); } double n = ms(); clicks = b == BTN_LEFT && n - click_t < ui_double_click_ms() && hypot(px - click_x, py - click_y) < 5 ? clicks % 3 + 1 : 1; click_t = n; click_x = px; click_y = py; }
	if (b == BTN_RIGHT) { if (dn && w == &M && !rem_mode) press_main(true); return; } if (b == BTN_SIDE || b == BTN_EXTRA) { if (dn && w == &M && !rem_mode) step_view(b == BTN_EXTRA ? 1 : -1); return; } if (b != BTN_LEFT) return;
	if (dn) { if (w == &M && !rem_mode) press_main(false); else { int id = fhit(1); if (id) press_field(w, 1, id); else { foc = 0; redraw(); } if (rem_mode && id >= K_ROW0 && clicks == 2) rem_act(K_2); } }
	else { ed_drag = false; if (dg.on || drag_sb) { drag_end(); return; } int id = press_f; press_f = 0; if (id && w == hot_win && (w == &M && !rem_mode ? (build_details(), fhit(0)) : fhit(1)) == id) click_field(w, id); redraw(); }
}
static void p_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
	(void)d; (void)p; (void)t; if (a || ptr_surf != M.s || rem_mode || P.open) return; double y = wl_fixed_to_double(v) * 4; if (C.det && px > M.w - detw()) det_scroll = CLAMP(det_scroll + y, 0, det_max()); else if (C.nav && px < NAVW) { if (py < CAL_Y) mini_month = add_months(mini_month, y > 0 ? 1 : -1); else if (py < TASK_Y) cal_scroll = CLAMP(cal_scroll + y, 0, fmax(0, cals->len * 20.0 - (TASK_Y - CAL_Y - 28))); else task_scroll = CLAMP(task_scroll + y, 0, fmax(0, tasks->len * 21.0 - (M.h - TASK_Y - 30))); }
	else if (finding() && py < TOP + 150) find_scroll = CLAMP(find_scroll + y, 0, fmax(0, finds->len * 19.0 - 100)); else if (C.view == V_MONTH) { static double acc; acc += y; if (fabs(acc) >= 40) { step_view(acc > 0 ? 1 : -1); acc = 0; } } else grid_scroll = CLAMP(grid_scroll + y, 0, fmax(0, 24 * HR - grid_h())); redraw();
}
static void p_n1(void *d, struct wl_pointer *p) { (void)d; (void)p; } static void p_n2(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; } static void p_n3(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; } static void p_n4(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_l = { .enter = p_enter, .leave = p_leave, .motion = p_motion, .button = p_button, .axis = p_axis, .frame = p_n1, .axis_source = p_n2, .axis_stop = p_n3, .axis_discrete = p_n4 };
static void seat_caps(void *d, struct wl_seat *s, uint32_t c) { (void)d; if ((c & WL_SEAT_CAPABILITY_POINTER) && !G.ptr) { G.ptr = wl_seat_get_pointer(s); wl_pointer_add_listener(G.ptr, &ptr_l, NULL); } if ((c & WL_SEAT_CAPABILITY_KEYBOARD) && !G.kb) { G.kb = wl_seat_get_keyboard(s); wl_keyboard_add_listener(G.kb, &kb_l, NULL); } }
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_l = { seat_caps, seat_name };
static void wm_ping(void *d, struct xdg_wm_base *w, uint32_t s) { (void)d; xdg_wm_base_pong(w, s); } static const struct xdg_wm_base_listener wm_l = { wm_ping };
/* a second start: bring the first one's window to the front */
static void ft_title(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *t) { (void)d; (void)h; (void)t; }
static void ft_app(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *a) { (void)d; if (!strcmp(a, "wayhorn-calendar") && G.seat) zwlr_foreign_toplevel_handle_v1_activate(h, G.seat); }
static void ft_out(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) { (void)d; (void)h; (void)o; } static void ft_state(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *a) { (void)d; (void)h; (void)a; } static void ft_nop(void *d, struct zwlr_foreign_toplevel_handle_v1 *h) { (void)d; (void)h; } static void ft_par(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct zwlr_foreign_toplevel_handle_v1 *p) { (void)d; (void)h; (void)p; }
static const struct zwlr_foreign_toplevel_handle_v1_listener ft_l = { .title = ft_title, .app_id = ft_app, .output_enter = ft_out, .output_leave = ft_out, .state = ft_state, .done = ft_nop, .closed = ft_nop, .parent = ft_par };
static void fm_top(void *d, struct zwlr_foreign_toplevel_manager_v1 *m, struct zwlr_foreign_toplevel_handle_v1 *h) { (void)d; (void)m; zwlr_foreign_toplevel_handle_v1_add_listener(h, &ft_l, NULL); } static void fm_fin(void *d, struct zwlr_foreign_toplevel_manager_v1 *m) { (void)d; (void)m; }
static const struct zwlr_foreign_toplevel_manager_v1_listener fm_l = { fm_top, fm_fin }; static bool second;
static void reg_g(void *d, struct wl_registry *r, uint32_t n, const char *i, uint32_t v) {
	(void)d; if (!strcmp(i, wl_compositor_interface.name)) G.comp = wl_registry_bind(r, n, &wl_compositor_interface, 4); else if (!strcmp(i, wl_shm_interface.name)) G.shm = wl_registry_bind(r, n, &wl_shm_interface, 1); else if (!strcmp(i, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, n, &xdg_wm_base_interface, 1); else if (!strcmp(i, wl_seat_interface.name)) { G.seat = wl_registry_bind(r, n, &wl_seat_interface, MIN(v, 5)); wl_seat_add_listener(G.seat, &seat_l, NULL); } else if (!strcmp(i, wl_data_device_manager_interface.name)) G.ddm = wl_registry_bind(r, n, &wl_data_device_manager_interface, MIN(v, 3));
	else if (second && !strcmp(i, zwlr_foreign_toplevel_manager_v1_interface.name)) { G.ftm = wl_registry_bind(r, n, &zwlr_foreign_toplevel_manager_v1_interface, MIN(v, 3)); zwlr_foreign_toplevel_manager_v1_add_listener(G.ftm, &fm_l, NULL); }
}
static void reg_r(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; } static const struct wl_registry_listener reg_l = { reg_g, reg_r };

/* ---------- start ---------- */
static volatile sig_atomic_t asked; static void on_usr1(int s) { (void)s; asked = 1; }
static void run_args(char **v) {
	for (int i = 0; v[i]; i++) {
		if (!strcmp(v[i], "--date") && v[i + 1]) { int y, m, d; if (sscanf(v[++i], "%d-%d-%d", &y, &m, &d) == 3 && y >= 1900 && y < 2200 && m >= 1 && m <= 12 && d >= 1 && d <= mdays(y, m)) go_day(days_civil(y, m, d)); }
		else if (!strcmp(v[i], "--view") && v[i + 1]) { static const char *n[] = { "day", "work", "week", "month" }; i++; for (int k = 0; k < 4; k++) if (!strcmp(v[i], n[k])) C.view = k; }
		else if (!strcmp(v[i], "--show") && v[i + 1] && v[i + 2]) { const char *u = v[i + 1]; cmin o = atoll(v[i + 2]); i += 2; for (guint a = 0; a < cals->len; a++) { struct calr *c = cals->pdata[a]; for (guint b = 0; b < c->items->len; b++) { struct item *it = c->items->pdata[b]; if (strcmp(it->uid, u) || (!it->task && !it->rrule && it->start != o) || (it->rrule && it->has_recid)) continue; c->on = true; cmin l = it->task ? 0 : loc_of(it, o); if (!it->task) { go_day(day_of(l)); grid_scroll = fmax(0, (l - day_of(l) * DAY) / 60.0 * HR - 80); } choose(c, it, o); C.det = 1; } } }
		else if (!g_ascii_strncasecmp(v[i], "webcal", 6) || !g_ascii_strncasecmp(v[i], "http", 4)) open_sub(v[i]); else if (*v[i] && strncmp(v[i], "--", 2)) { char *p = g_str_has_prefix(v[i], "file://") ? g_filename_from_uri(v[i], NULL, NULL) : g_strdup(v[i]); if (p) open_import(p); g_free(p); }
	}
	redraw();
}
static int hand_over(int fd, char **v) {                   /* the arguments, for the program that holds the lock */
	char b[32] = ""; if (pread(fd, b, sizeof b - 1, 0) <= 0) return 1; GString *s = g_string_new(NULL); for (int i = 0; v[i]; i++) { char *a = *v[i] != '-' && *v[i] != '/' && !strstr(v[i], "://") && g_file_test(v[i], G_FILE_TEST_EXISTS) ? g_canonicalize_filename(v[i], NULL) : g_strdup(v[i]); for (char *p = a; *p; p++) if (*p == '\n') *p = ' '; g_string_append_printf(s, "%s\n", a); g_free(a); } char *p = cal_path("open-request"); put_file(p, s->str); g_free(p); g_string_free(s, TRUE); pid_t pid = atoi(b); if (pid > 1) kill(pid, SIGUSR1);
	second = true; G.dpy = wl_display_connect(NULL); if (!G.dpy) return 0; struct wl_registry *r = wl_display_get_registry(G.dpy); wl_registry_add_listener(r, &reg_l, NULL); for (int i = 0; i < 4; i++) wl_display_roundtrip(G.dpy); wl_display_disconnect(G.dpy); return 0;
}
int main(int argc, char **argv) {
	setlocale(LC_ALL, ""); setlocale(LC_NUMERIC, "C"); locale_order(); signal(SIGPIPE, SIG_IGN); self = argv[0]; rem_mode = argc > 1 && !strcmp(argv[1], "--reminders"); xc = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	find_local(); cal_dir = g_build_filename(g_get_user_data_dir(), "wayhorn", "calendar", NULL); g_mkdir_with_parents(cal_dir, 0700); char *lk = cal_path(rem_mode ? "reminders.lock" : "lock"); int lf = open(lk, O_RDWR | O_CREAT | O_CLOEXEC, 0600); g_free(lk);
	if (lf >= 0 && flock(lf, LOCK_EX | LOCK_NB) != 0) return rem_mode ? 0 : hand_over(lf, argv + 1);
	struct sigaction sa = { .sa_handler = on_usr1 }; sigaction(SIGUSR1, &sa, NULL); struct sigaction ch = { .sa_handler = SIG_DFL, .sa_flags = 0 }; sigaction(SIGCHLD, &ch, NULL); if (lf >= 0 && ftruncate(lf, 0) == 0) { char b[32]; int n = S(b, "%d\n", (int)getpid()); if (pwrite(lf, b, n, 0) != n) fprintf(stderr, "wayhorn-calendar: the lock file cannot be written\n"); }
	cfg_load(); if (rem_mode) { rem_load(); if (!dues->len) { rem_plan(C.away); return 0; } } else { cals_load(); if (!cals->len) write_cal(); }
	ui_init(); ui_dark_text(true); cairo_surface_t *a = png("calendar/toolbar.png"), *b = png("calendar/views.png"), *c = png("calendar/share.png"), *e = png("calendar/calendars.png"); static const int m[] = { 0, 1, 2, 3, 4, 5, -1, -1, -1, -1, 10, 11, 12, 13 }; for (int i = 0; i < 14; i++) if (m[i] >= 0) ic[i] = cut16(a, m[i]); for (int i = 0; i < 4; i++) ic[I_VDAY + i] = cut16(b, i); ic[I_SUB] = cut16(e, 1); ic[I_PUB] = cut16(e, 5); ic[I_CAL] = cut16(e, 0); (void)c; ic_cal32 = png("calendar/calendar_32.png"); ic_appt32 = png("calendar/appointment_32.png"); ic_task32 = png("calendar/task_32.png"); ic_file32 = png("calendar/file_32.png");
	G.dpy = wl_display_connect(NULL); if (!G.dpy) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; } struct wl_registry *r = wl_display_get_registry(G.dpy); wl_registry_add_listener(r, &reg_l, NULL); wl_display_roundtrip(G.dpy); if (!G.comp || !G.shm || !G.wm || !G.seat) { fprintf(stderr, "missing globals\n"); return 1; } xdg_wm_base_add_listener(G.wm, &wm_l, NULL); if (G.ddm) { G.ddev = wl_data_device_manager_get_data_device(G.ddm, G.seat); wl_data_device_add_listener(G.ddev, &dd_l, NULL); }
	cur_day = mini_month = day_of(now_local()); ed_set(&e_find, ""); ed_set(&e_a, ""); ed_set(&e_b, ""); ed_set(&e_n, ""); bind_ed();
	if (rem_mode) { win_open(&M, "Reminder", 456, 298, true, NULL, draw_rem); rem_title(); if (C.sound) ui_play_sound("SystemNotification"); } else { win_open(&M, APP, C.w, C.h, false, NULL, draw_main); if (cals->len) { sel_cal = NULL; } set_title(); do_find(); run_args(argv + 1); rem_dirty = true; if (!save_at) save_at = ms() + 1000; }
	G.running = true; double tick = 0, spawned = 0; time_t minute = 0;
	while (G.running) {
		for (int i = 0; i < 3; i++) { struct win *w = wins[i]; if (w->open && w->configured && w->dirty) { w->dirty = false; paint_to(w->s, w->w, w->h, w->draw); } }
		wl_display_flush(G.dpy); double n = ms(); int to = rem_mode ? 5000 : 10000; if (save_at) to = MIN(to, MAX(0, (int)(save_at - n) + 1)); if (rp_key) to = MIN(to, MAX(0, (int)(rp_at - n) + 1)); if (n_jobs) to = MIN(to, 60);
		if (!wl_loop_prepare(G.dpy)) break; struct pollfd pf = { wl_display_get_fd(G.dpy), POLLIN, 0 }; if (asked) to = 0; int pr = poll(&pf, 1, to); if (pr > 0) { if (wl_display_read_events(G.dpy) < 0) break; } else wl_display_cancel_read(G.dpy); if (wl_display_dispatch_pending(G.dpy) < 0) break;
		n = ms(); if (rp_key && n >= rp_at) { rp_at = n + 1000.0 / rp_rate; key_code(rp_key); } for (int i = 0; i < n_jobs; i++) if (__atomic_load_n(&jobs[i]->done, __ATOMIC_ACQUIRE)) { struct job *j = jobs[i]; g_thread_join(j->th); jobs[i--] = jobs[--n_jobs]; job_done(j); g_free(j->url); g_free(j->text); g_free(j->err); g_free(j); } if (n_jobs && D.open && page == 1) D.dirty = true;
		if (asked) { asked = 0; char *p = cal_path("open-request"), *t = NULL; if (g_file_get_contents(p, &t, NULL, NULL)) { unlink(p); g_strchomp(t); char **v = g_strsplit(t, "\n", -1); run_args(v); g_strfreev(v); } g_free(t); g_free(p); }
		if (save_at && n >= save_at && !dg.on) flush_save();
		if (n - tick > 15000) { tick = n; while (waitpid(-1, NULL, WNOHANG) > 0) ; if (rem_mode) { rem_load(); if (!dues->len) break; rem_title(); redraw(); } else { time_t q = time(NULL); for (guint i = 0; i < cals->len; i++) { struct calr *k = cals->pdata[i]; if (k->url && k->every && q - k->fetched >= k->every * 60) sync_cal(k); } if (!C.away && n - spawned > 60000) { GArray *g = g_array_new(FALSE, FALSE, sizeof(struct due)); rem_scan(g); if (g->len) { spawned = n; const char *av[] = { self, "--reminders", NULL }; spawn(av); } g_array_free(g, TRUE); } if (q / 60 != minute) { minute = q / 60; redraw(); } } }
	}
	if (!rem_mode) { flush_save(); C.w = M.w; C.h = M.h; cfg_save(); for (int i = 0; i < n_jobs; i++) if (jobs[i]->pub) g_thread_join(jobs[i]->th); }
	else { if (dues->len) for (guint i = 0; i < dues->len; i++) rem_set(g_array_index(dues, struct due, i).key, time(NULL) + 300); rem_plan(C.away); }   /* closed without an answer: again in five minutes */
	return 0;
}
