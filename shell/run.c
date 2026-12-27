/* wayhorn-run: the Run box (Win+R), written after the window of Vista (measured in the VM; its text and layout are shell32.dll's
 * dialog 1003). It runs what the Start menu's search box runs (runcmd.h): a command of the PATH, a Windows name such as
 * "services.msc", a folder, a document or an address.
 *
 *   The arrow, or Alt+Down     the last 26 commands (~/.config/wayhorn/run-history)
 *   Up, Down                   the same, one at a time
 *   while typing               what begins like it: old commands, files after a "/", the commands of the PATH
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <glib.h>
#include <signal.h>
#include <sys/wait.h>
#define MW_POINTER_HOOK
#include "miniwin.h"

/* ---------- what runcmd.h needs of the Start menu ---------- */
struct entry { char *exec; bool terminal; };
static struct entry *apps; static int n_apps;
static void spawn_shell(const char *cmd) {
	pid_t pid = fork();
	if (pid == 0) { setsid(); if (fork() != 0) _exit(0); signal(SIGPIPE, SIG_DFL); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); }
	if (pid > 0) waitpid(pid, NULL, 0);
}
#define RC_NO_SEARCH
#include "runcmd.h"

static void load_apps(void) {                                        /* only which programs want a terminal */
	const char *const *sys = g_get_system_data_dirs(); int cap = 0;
	for (int k = -1; k < 0 || sys[k]; k++) {
		char *dir = g_build_filename(k < 0 ? g_get_user_data_dir() : sys[k], "applications", NULL); GDir *d = g_dir_open(dir, 0, NULL); const char *n;
		while (d && (n = g_dir_read_name(d))) {
			if (!g_str_has_suffix(n, ".desktop")) continue;
			char *p = g_build_filename(dir, n, NULL), l[1024]; FILE *f = fopen(p, "r"); g_free(p); if (!f) continue;
			struct entry e = { 0 }; bool in = false;
			while (fgets(l, sizeof l, f)) {
				if (l[0] == '[') { in = !strncmp(l, "[Desktop Entry]", 15); continue; }
				if (in && !e.exec && !strncmp(l, "Exec=", 5)) e.exec = g_strdup(g_strstrip(l + 5));
				if (in && !strncmp(l, "Terminal=true", 13)) e.terminal = true;
			}
			fclose(f);
			if (!e.exec) continue;
			if (n_apps == cap) apps = realloc(apps, (cap = cap ? cap * 2 : 256) * sizeof *apps);
			apps[n_apps++] = e;
		}
		if (d) g_dir_close(d);
		g_free(dir);
	}
}

/* ---------- the commands used before ---------- */
#define HMAX 26
static char *hist[HMAX + 1]; static int n_hist, hist_at = -1;
static char *hist_path(void) { return g_build_filename(g_get_user_config_dir(), "wayhorn", "run-history", NULL); }
static void hist_append(const char *s) { if (*s && n_hist < HMAX) hist[n_hist++] = g_strdup(s); }
static void hist_load(void) {
	char *p = hist_path(), *t = NULL;
	if (g_file_get_contents(p, &t, NULL, NULL)) {
		char **l = g_strsplit(t, "\n", -1); for (int i = 0; l[i]; i++) if (g_utf8_validate(l[i], -1, NULL)) hist_append(l[i]);
		g_strfreev(l);
	} else {                                                         /* the first time: the list of ExecBin, the Run box Wayhorn had before (a QSettings list) */
		char *o = g_build_filename(g_get_user_config_dir(), "catpswin56", "execbin.conf", NULL);
		if (g_file_get_contents(o, &t, NULL, NULL)) {
			char *s = g_str_has_prefix(t, "history=") ? t : strstr(t, "\nhistory="); GString *w = g_string_new(NULL); bool q = false;
			if (s) for (s = strchr(s, '=') + 1;; s++) {
				if (!*s || *s == '\n' || (*s == ',' && !q)) { hist_append(g_strstrip(w->str)); g_string_truncate(w, 0); if (*s != ',') break; }
				else if (*s == '"') q = !q;
				else if (*s == '\\' && (s[1] == '"' || s[1] == '\\')) g_string_append_c(w, *++s);
				else g_string_append_c(w, *s);
			}
			g_string_free(w, TRUE);
			if (n_hist == 1 && g_str_has_prefix(hist[0], "@")) n_hist = 0;   /* "@Invalid()": an empty list */
		}
		g_free(o);
	}
	g_free(t); g_free(p);
}
static void hist_add(const char *s) {
	int k = 0; char *mine = g_strdup(s);
	for (int i = 0; i < n_hist; i++) if (!strcmp(hist[i], s)) g_free(hist[i]); else hist[k++] = hist[i];
	n_hist = k; memmove(hist + 1, hist, (size_t)n_hist * sizeof *hist); hist[0] = mine;
	if (++n_hist > HMAX) g_free(hist[--n_hist]);
	GString *o = g_string_new(NULL); for (int i = 0; i < n_hist; i++) g_string_append_printf(o, "%s\n", hist[i]);
	char *p = hist_path(), *d = g_path_get_dirname(p); g_mkdir_with_parents(d, 0755);
	g_file_set_contents_full(p, o->str, (gssize)o->len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);   /* only for the user: a command can hold a password */
	g_string_free(o, TRUE); g_free(p); g_free(d);
}

/* ---------- the text ---------- */
enum { B_OK = 1, B_CANCEL, B_BROWSE, B_FIELD, B_ARROW };
static const struct rect box = { 63, 69, 320, 23 };
static char text[2048]; static size_t caret, anchor; static double scroll_x; static bool dragging; static long last_click;
static size_t sel0(void) { return caret < anchor ? caret : anchor; }
static size_t sel1(void) { return caret > anchor ? caret : anchor; }
static void set_text(const char *s) { g_strlcpy(text, s, sizeof text); caret = strlen(text); anchor = 0; }
static void insert(const char *s) {
	size_t a = sel0(), b = sel1(), n = strlen(s), l = strlen(text);
	if (l - (b - a) + n >= sizeof text) return;
	memmove(text + a + n, text + b, l - b + 1); memcpy(text + a, s, n); caret = anchor = a + n;
}
static double width_to(size_t n) { char b[sizeof text]; memcpy(b, text, n); b[n] = 0; return n ? ui_text_width(ui_font, b) : 0; }
static size_t at_x(double x) {
	x -= box.x + 5 - scroll_x; size_t best = 0; double d = fabs(x);
	for (const char *p = text; *p;) { p = g_utf8_next_char(p); double e = fabs(width_to((size_t)(p - text)) - x); if (e < d) { d = e; best = (size_t)(p - text); } }
	return best;
}
static size_t word_l(size_t i) { while (i && text[i - 1] == ' ') i--; while (i && text[i - 1] != ' ' && (text[i - 1] != '/' || text[i] == 0)) { i--; if (i && text[i - 1] == '/') break; } return i; }
static size_t word_r(size_t i) { while (text[i] && text[i] != ' ') i++; while (text[i] == ' ') i++; return i; }
static void copy_sel(void) {
	if (sel0() == sel1()) return;
	char *s = g_strndup(text + sel0(), sel1() - sel0()), *av[] = { "wl-copy", "--", s, NULL };
	g_spawn_async(NULL, av, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL); g_free(s);
}
static void paste(void) {
	char *av[] = { "wl-paste", "-n", NULL }, *out = NULL;
	if (g_spawn_sync(NULL, av, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, NULL, NULL) && out && g_utf8_validate(out, -1, NULL)) { out[strcspn(out, "\r\n")] = 0; insert(out); }
	g_free(out);
}

/* ---------- the list: an xdg popup without a grab, so the keyboard stays with the text ---------- */
#define ROW 15
static struct { struct wl_surface *surf; struct xdg_surface *xs; struct xdg_popup *xp; char *it[HMAX]; int n, hov, h; bool open, configured, full; } P = { .hov = -1 };
static void pop_paint(void) {
	if (!P.open || !P.configured) return;
	int w = (int)box.w, st = w * 4; size_t size = (size_t)st * P.h; int fd = memfd_create("wayhorn-run-list", MFD_CLOEXEC);
	if (fd < 0) return;
	void *data = ftruncate(fd, (off_t)size) < 0 ? MAP_FAILED : mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) { close(fd); return; }
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, (int)size); struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, P.h, st, WL_SHM_FORMAT_ARGB8888); wl_shm_pool_destroy(pool); close(fd);
	struct mw_buf *b = calloc(1, sizeof *b); b->data = data; b->size = size; wl_buffer_add_listener(wb, &buffer_listener, b);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, P.h, st); cairo_t *cr = cairo_create(cs);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	for (int i = 0; i < P.n; i++) {
		double y = 1 + i * ROW; cairo_save(cr); cairo_rectangle(cr, 1, y, w - 2, ROW); cairo_clip(cr);
		if (i == P.hov) { ui_set_highlight(cr); cairo_paint(cr); ui_dark_text(false); ui_text(cr, ui_font, P.it[i], 3, y, w - 6, 0, 1, 1, 1, 1, false); ui_dark_text(true); }
		else ui_text(cr, ui_font, P.it[i], 3, y, w - 6, 0, 0, 0, 0, 1, false);
		cairo_restore(cr);
	}
	if (ui_dark()) cairo_set_source_rgb(cr, 0.45, 0.45, 0.45); else cairo_set_source_rgb(cr, 0, 0, 0);
	cairo_set_line_width(cr, 1); cairo_rectangle(cr, 0.5, 0.5, w - 1, P.h - 1); cairo_stroke(cr);
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(P.surf, wb, 0, 0); wl_surface_damage_buffer(P.surf, 0, 0, w, P.h); wl_surface_commit(P.surf);
}
static void pop_close(void) {
	if (!P.open) return;
	xdg_popup_destroy(P.xp); xdg_surface_destroy(P.xs); wl_surface_destroy(P.surf); P.open = P.configured = false; P.hov = -1;
	for (int i = 0; i < P.n; i++) g_free(P.it[i]);
	P.n = 0;
}
static void pxs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); P.configured = true; pop_paint(); }
static const struct xdg_surface_listener pxs_listener = { pxs_configure };
static void pp_configure(void *d, struct xdg_popup *x, int32_t a, int32_t b, int32_t c, int32_t e) { (void)d; (void)x; (void)a; (void)b; (void)c; (void)e; }
static void pp_done(void *d, struct xdg_popup *x) { (void)d; (void)x; pop_close(); redraw(); }
static const struct xdg_popup_listener pp_listener = { .configure = pp_configure, .popup_done = pp_done };
static void pop_show(char **it, int n, bool full) {                   /* takes the strings */
	if (P.open && P.n == n) {                                         /* as many rows as before: only their text */
		for (int i = 0; i < n; i++) { g_free(P.it[i]); P.it[i] = it[i]; }
		P.hov = -1; P.full = full; pop_paint(); return;
	}
	pop_close(); if (!n) return;
	memcpy(P.it, it, (size_t)n * sizeof *it); P.n = n; P.h = n * ROW + 2; P.full = full; P.hov = -1;
	P.surf = wl_compositor_create_surface(G.compositor); P.xs = xdg_wm_base_get_xdg_surface(G.wm, P.surf); xdg_surface_add_listener(P.xs, &pxs_listener, NULL);
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(G.wm);
	xdg_positioner_set_size(pos, (int)box.w, P.h); xdg_positioner_set_anchor_rect(pos, (int)box.x, (int)box.y, (int)box.w, (int)box.h);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT); xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y);
	P.xp = xdg_surface_get_popup(P.xs, G.xsurf, pos); xdg_positioner_destroy(pos);
	xdg_popup_add_listener(P.xp, &pp_listener, NULL); wl_surface_commit(P.surf); P.open = true;
}
static void pop_history(void) { char *it[HMAX]; for (int i = 0; i < n_hist; i++) it[i] = g_strdup(hist[i]); pop_show(it, n_hist, true); for (int i = 0; i < P.n; i++) if (!strcmp(P.it[i], text)) P.hov = i; pop_paint(); }

#define SMAX 10
static void sug_add(char **it, int *n, char *s) { for (int i = 0; i < *n; i++) if (!strcmp(it[i], s)) { g_free(s); return; } if (*n < SMAX) it[(*n)++] = s; else g_free(s); }
static int by_name(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }
static void suggest(void) {
	char *it[SMAX]; int n = 0; size_t l = strlen(text);
	if (!l || caret != l) { pop_close(); return; }
	for (int i = 0; i < n_hist; i++) if (!strncasecmp(hist[i], text, l)) sug_add(it, &n, g_strdup(hist[i]));
	char *sl = strrchr(text, '/');
	if (sl && !strstr(text, "://")) {                                 /* the files of that folder */
		char *typed = g_strndup(text, (gsize)(sl - text) + 1), *dir = typed[0] == '~' ? g_strconcat(g_get_home_dir(), typed + 1, NULL) : g_strdup(typed); GDir *d = g_dir_open(dir, 0, NULL);
		GPtrArray *a = g_ptr_array_new(); const char *e; size_t k = strlen(sl + 1);
		while (d && (e = g_dir_read_name(d))) if ((k || e[0] != '.') && !strncasecmp(e, sl + 1, k) && g_utf8_validate(e, -1, NULL)) { char *f = g_strconcat(typed, e, NULL); g_ptr_array_add(a, f); }
		if (d) g_dir_close(d);
		g_ptr_array_sort(a, by_name); for (guint i = 0; i < a->len; i++) sug_add(it, &n, a->pdata[i]);
		g_ptr_array_free(a, TRUE); g_free(typed); g_free(dir);
	} else if (!strchr(text, ' ') && l > 1) {
		for (size_t i = 0; i < sizeof rc_alias / sizeof *rc_alias; i++) if (!strncasecmp(rc_alias[i].win, text, l)) sug_add(it, &n, g_strdup(rc_alias[i].win));
		rc_scan(); for (int i = 0; i < rc_n && n < SMAX; i++) if (!strncasecmp(rc_names[i], text, l)) sug_add(it, &n, g_strdup(rc_names[i]));
	}
	if (n == 1 && !strcmp(it[0], text)) { g_free(it[0]); n = 0; }
	pop_show(it, n, false);
}
static void pop_take(int i) { if (i < 0 || i >= P.n) return; char *s = g_strdup(P.it[i]); set_text(s); anchor = P.full ? 0 : caret; g_free(s); }

/* ---------- drawing ---------- */
static void push(cairo_t *cr, int id, const char *t, double x) {
	struct rect r = { x, 132, 86, 24 }; bool hot = inr(r, px, py), def = id == B_OK ? focus_id == B_OK || focus_id == B_FIELD : focus_id == id;
	ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(true, hot, hot && mouse_down && pressed == id, def));
	ui_text_mn(cr, ui_font, t, r.x, r.y + 4, r.w, 1, 0, 0, 0, 1, false); if (focus_id == id) focus_dots(cr, r.x, r.y, r.w, r.h);
	add_hit(r, id);
}
static void draw(cairo_t *cr) {
	char p[1200]; bool plain = ui_classic() || ui_longhorn();            /* XP's and the early builds' box: one colour */
	cairo_set_source_rgb(cr, 0.941, 0.941, 0.941); if (ui_classic()) ui_set_face(cr);
	cairo_paint(cr);
	if (!plain) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, 0, G.w, 113); cairo_fill(cr); }
	cairo_surface_t *ic = ui_icon(ui_asset("appicons/run_32.png", p, sizeof p), 32); if (!ic) ic = ui_icon_or_app("system-run", 32);
	if (ic) { cairo_set_source_surface(cr, ic, 12, 21); cairo_paint(cr); }
	ui_text(cr, ui_font, "Type the name of a program, folder, document, or Internet", 63, 20, G.w - 66, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "resource, and Wayhorn will open it for you.", 63, 35, G.w - 66, 0, 0, 0, 0, 1, false);
	ui_text_mn(cr, ui_font, "&Open:", 12, 73, 50, 0, 0, 0, 0, 1, false);
	/* the box: an edit field with the arrow that opens the list */
	struct rect ar = { box.x + box.w - 18, box.y, 18, box.h }; bool hot = inr(ar, px, py);
	ui_list_box(cr, box.x, box.y, box.w, box.h);
	if (!plain && !ui_dark()) {                                       /* the edit's line: blue with the keyboard in it */
		static const double cl[2][3][3] = { { { 0.67, 0.68, 0.70 }, { 0.89, 0.89, 0.92 }, { 0.89, 0.91, 0.94 } }, { { 0.24, 0.48, 0.68 }, { 0.71, 0.81, 0.91 }, { 0.72, 0.85, 0.93 } } };
		const double (*k)[3] = cl[focus_id == B_FIELD]; double x = box.x, y = box.y, w = box.w, h = box.h;
		cairo_set_source_rgb(cr, k[1][0], k[1][1], k[1][2]); cairo_rectangle(cr, x, y, 1, h); cairo_rectangle(cr, x + w - 1, y, 1, h); cairo_fill(cr);
		cairo_set_source_rgb(cr, k[2][0], k[2][1], k[2][2]); cairo_rectangle(cr, x, y + h - 1, w, 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, k[0][0], k[0][1], k[0][2]); cairo_rectangle(cr, x, y, w, 1); cairo_fill(cr);
	}
	add_hit(box, B_FIELD); add_hit(ar, B_ARROW);
	if ((hot || (P.open && P.full)) && !ui_classic()) ui_glass_hover(cr, ar.x, ar.y + 1, ar.w - 1, ar.h - 2, 0, P.open && P.full);
	if (ui_classic()) ui_button_frame(cr, ar.x, ar.y + 2, ar.w - 2, ar.h - 4, 0);
	dk_text_src(cr, 0, 0, 0);
	cairo_move_to(cr, ar.x + 5, ar.y + 10); cairo_line_to(cr, ar.x + 12, ar.y + 10); cairo_line_to(cr, ar.x + 8.5, ar.y + 13.5); cairo_close_path(cr); cairo_fill(cr);
	double in = ar.x - box.x - 8, c = width_to(caret);
	if (c - scroll_x > in) scroll_x = c - in;
	if (c < scroll_x) scroll_x = c;
	if (width_to(strlen(text)) < in) scroll_x = 0;
	double x0 = box.x + 5 - scroll_x, y0 = box.y + 4;
	cairo_save(cr); cairo_rectangle(cr, box.x + 3, box.y + 2, in + 4, box.h - 4); cairo_clip(cr);
	ui_text(cr, ui_font, text, x0, y0, 20000, 0, 0, 0, 0, 1, false);
	bool foc = focus_id == B_FIELD;
	if (foc && sel0() != sel1()) {
		double a = width_to(sel0()), b = width_to(sel1()); cairo_save(cr); cairo_rectangle(cr, x0 + a, y0, b - a, 15); cairo_clip(cr); ui_set_highlight(cr); cairo_paint(cr);
		ui_dark_text(false); ui_text(cr, ui_font, text, x0, y0, 20000, 0, 1, 1, 1, 1, false); ui_dark_text(true); cairo_restore(cr);
	} else if (foc) { dk_text_src(cr, 0, 0, 0); cairo_rectangle(cr, floor(x0 + c), y0, 1, 15); cairo_fill(cr); }
	cairo_restore(cr);
	push(cr, B_OK, "OK", 110); push(cr, B_CANCEL, "Cancel", 204); push(cr, B_BROWSE, "&Browse...", 299);
}

/* ---------- running ---------- */
static bool scheme(const char *s) { size_t n = 0; while (isalnum((unsigned char)s[n]) || (n && strchr("+-.", s[n]) && s[n])) n++; return n > 1 && (!strncmp(s + n, "://", 3) || !strncasecmp(s, "mailto:", 7)); }
/* starts `line`; false: there is nothing by that name */
static bool run_line(const char *line) {
	char w[600], f[1200], q[2300], c[2400]; struct stat s; rc_first(line, w, sizeof w);
	if (scheme(line) && strncasecmp(line, "http", 4)) { rc_quote(q, sizeof q, line); snprintf(c, sizeof c, "xdg-open %s", q); spawn_shell(c); return true; }
	if (rc_win(w) || rc_url(w) || rc_file(w, f, sizeof f)) { rc_run(line); return true; }
	char *whole = g_strdup(line); size_t n = strlen(whole);                 /* a folder or a document, whose name may have spaces, with or without quotes */
	if (n > 1 && whole[0] == '"' && whole[n - 1] == '"') { whole[n - 1] = 0; memmove(whole, whole + 1, n - 1); }
	if (whole[0] == '~' && (whole[1] == '/' || !whole[1])) { char *t = g_strconcat(g_get_home_dir(), whole + 1, NULL); g_free(whole); whole = t; }
	bool ok = *whole && !stat(whole, &s);
	if (ok) {
		char *abs = g_canonicalize_filename(whole, NULL); rc_quote(q, sizeof q, abs); g_free(abs);
		if (S_ISREG(s.st_mode) && !access(whole, X_OK)) { if (rc_gui(whole, 0)) spawn_shell(q); else { char qq[2350]; rc_quote(qq, sizeof qq, q); snprintf(c, sizeof c, "wayhorn-cmd --run %s", qq); spawn_shell(c); } }
		else { snprintf(c, sizeof c, "%s %s", S_ISDIR(s.st_mode) ? "wayhorn-explorer" : "xdg-open", q); spawn_shell(c); }
	}
	g_free(whole);
	return ok;
}
static int child_fd = -1; static pid_t child; static int child_is; static char child_out[2048]; static size_t child_n;   /* a box of ours that is open: 1 Browse, 2 the error */
static void child_box(int what, char *const av[]) {
	int fd[2]; if (pipe2(fd, O_CLOEXEC)) return;
	child = fork();
	if (child == 0) { dup2(fd[1], 1); execvp(av[0], av); _exit(127); }
	close(fd[1]); child_fd = fd[0]; child_is = what; child_n = 0;
}
static void set_top(void) { xdg_toplevel_set_title(G.top, "Run"); xdg_toplevel_set_app_id(G.top, "wayhorn-run"); xdg_toplevel_set_min_size(G.top, G.w, G.h); xdg_toplevel_set_max_size(G.top, G.w, G.h); }
static void hide(void) { pop_close(); G.configured = false; wl_surface_attach(G.surface, NULL, 0, 0); wl_surface_commit(G.surface); }
static void show(void) { set_top(); wl_surface_commit(G.surface); }
static void child_done(void) {
	close(child_fd); child_fd = -1; int st; waitpid(child, &st, 0); child_out[child_n] = 0; child_out[strcspn(child_out, "\n")] = 0;
	if (child_is == 1 && child_out[0] && g_utf8_validate(child_out, -1, NULL)) { char *t = strchr(child_out, ' ') ? g_strdup_printf("\"%s\"", child_out) : g_strdup(child_out); set_text(t); g_free(t); focus_id = B_FIELD; }
	if (child_is == 2) { anchor = 0; caret = strlen(text); focus_id = B_FIELD; show(); }          /* as in Vista the box comes back with what was typed */
	redraw();
}
static void on_hit(int id) {
	if (child_fd >= 0) return;
	if (id == B_CANCEL) G.running = false;
	if (id == B_OK) {
		char *t = g_strstrip(g_strdup(text)); pop_close();
		if (!*t) { g_free(t); return; }
		if (run_line(t)) { hist_add(t); G.running = false; }
		else {
			char *m = g_strdup_printf("Windows cannot find '%s'. Make sure you typed the name correctly, and then try again.", t); hide();
			child_box(2, (char *[]){ "wayhorn-dialog", "--error", "--title", t, "--text", m, NULL }); g_free(m);
		}
		g_free(t);
	}
	if (id == B_BROWSE) { pop_close(); char *h = g_strconcat(g_get_home_dir(), "/", NULL); child_box(1, (char *[]){ "wayhorn-dialog", "--file-selection", "--title", "Browse", "--filename", h, NULL }); g_free(h); }
}

/* ---------- input ---------- */
static bool on_pointer(struct wl_surface *sf, int what, double v) {
	(void)v;
	if (P.open && sf == P.surf) {
		int i = py >= 1 && py < P.h - 1 ? (int)((py - 1) / ROW) : -1;
		if (what == MW_MOVE && i != P.hov) { P.hov = i; pop_paint(); }
		if (what == MW_RELEASE && i >= 0) { pop_take(i); pop_close(); focus_id = B_FIELD; redraw(); }
		return true;
	}
	if (what == MW_MOVE && dragging) { caret = at_x(px); redraw(); }
	if (what == MW_RELEASE) dragging = false;
	if (what == MW_PRESS) {
		int h = hit(); bool was = P.open && P.full; pop_close();
		if (h == B_ARROW) { focus_id = B_FIELD; anchor = 0; caret = strlen(text); if (!was) pop_history(); redraw(); return true; }
		if (h == B_FIELD) {
			long now = mw_now(); focus_id = B_FIELD; bool shift = xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
			caret = at_x(px); if (!shift) anchor = caret;
			if (now - last_click < 400) { anchor = 0; caret = strlen(text); last_click = 0; } else { dragging = true; last_click = now; }
			redraw(); return true;
		}
	}
	return false;
}
static void step(int d) {                                             /* Up, Down: in the open list, or the old commands one by one */
	if (P.open) { P.hov = P.hov < 0 ? (d > 0 ? 0 : P.n - 1) : (P.hov + d + P.n) % P.n; pop_take(P.hov); pop_paint(); return; }
	if (!n_hist) return;
	if (hist_at < 0 || strcmp(hist[hist_at], text)) { hist_at = -1; for (int i = 0; i < n_hist && hist_at < 0; i++) if (!strcmp(hist[i], text)) hist_at = i; }
	hist_at = CLAMP(hist_at + d, 0, n_hist - 1); set_text(hist[hist_at]);
}
static bool mod(const char *m) { return xkb_state_mod_name_is_active(xkb_st, m, XKB_STATE_MODS_EFFECTIVE) > 0; }
static bool on_key(xkb_keysym_t sym, const char *t, bool ctrl) {
	bool alt = mod(XKB_MOD_NAME_ALT), shift = mod(XKB_MOD_NAME_SHIFT); size_t n = strlen(text), to = caret;
	if (child_fd >= 0) return true;
	if (sym == XKB_KEY_Escape) { if (P.open) pop_close(); else G.running = false; return true; }
	if (alt) {
		if (sym == XKB_KEY_b) { focus_id = B_BROWSE; on_hit(B_BROWSE); }
		if (sym == XKB_KEY_o) { focus_id = B_FIELD; anchor = 0; caret = n; }
		if (sym == XKB_KEY_Down || sym == XKB_KEY_Up) { focus_id = B_FIELD; if (P.open) pop_close(); else pop_history(); }
		return true;
	}
	if (sym == XKB_KEY_F4) { if (P.open) pop_close(); else pop_history(); return true; }
	if (sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab) {
		static const int ord[4] = { B_FIELD, B_OK, B_CANCEL, B_BROWSE }; int at = 0; for (int i = 0; i < 4; i++) if (ord[i] == focus_id) at = i;
		pop_close(); focus_id = ord[(at + (sym == XKB_KEY_Tab ? 1 : 3)) % 4]; if (focus_id == B_FIELD) { anchor = 0; caret = n; } return true;
	}
	if (focus_id != B_FIELD) {                                        /* on a button: Enter and Space press it, the arrows go to the next */
		if (sym == XKB_KEY_Left || sym == XKB_KEY_Up) { focus_id = focus_id > B_OK ? focus_id - 1 : B_BROWSE; return true; }
		if (sym == XKB_KEY_Right || sym == XKB_KEY_Down) { focus_id = focus_id < B_BROWSE ? focus_id + 1 : B_OK; return true; }
		return false;
	}
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { on_hit(B_OK); return true; }
	if (sym == XKB_KEY_Up) { step(-1); return true; }
	if (sym == XKB_KEY_Down) { step(1); return true; }
	if (ctrl) {
		if (sym == XKB_KEY_a) { anchor = 0; caret = n; return true; }
		if (sym == XKB_KEY_c || sym == XKB_KEY_Insert) { copy_sel(); return true; }
		if (sym == XKB_KEY_x) { copy_sel(); insert(""); suggest(); return true; }
		if (sym == XKB_KEY_v) { paste(); suggest(); return true; }
		if (sym == XKB_KEY_u) { text[0] = 0; caret = anchor = 0; pop_close(); return true; }
	}
	bool nav = true;
	if (sym == XKB_KEY_Home) to = 0;
	else if (sym == XKB_KEY_End) to = n;
	else if (sym == XKB_KEY_Left) to = ctrl ? word_l(caret) : !shift && sel0() != sel1() ? sel0() : caret ? (size_t)(g_utf8_find_prev_char(text, text + caret) - text) : 0;
	else if (sym == XKB_KEY_Right) to = ctrl ? word_r(caret) : !shift && sel0() != sel1() ? sel1() : caret < n ? (size_t)(g_utf8_next_char(text + caret) - text) : n;
	else nav = false;
	if (nav) { caret = to; if (!shift) anchor = caret; return true; }
	if (sym == XKB_KEY_Insert && shift) { paste(); return true; }
	if (sym == XKB_KEY_BackSpace || sym == XKB_KEY_Delete) {
		if (sel0() == sel1()) { if (sym == XKB_KEY_BackSpace) anchor = ctrl ? word_l(caret) : caret ? (size_t)(g_utf8_find_prev_char(text, text + caret) - text) : 0; else anchor = ctrl ? word_r(caret) : caret < n ? (size_t)(g_utf8_next_char(text + caret) - text) : n; }
		insert(""); suggest(); return true;
	}
	if (!ctrl && (unsigned char)t[0] >= 32 && t[0] != 127) { insert(t); suggest(); }
	return true;
}
static void on_focus(bool in) { if (!in && P.open) { pop_close(); redraw(); } }

int main(int argc, char **argv) {
	ui_init(); ui_dark_text(true); hist_load();
	if (argc > 1) set_text(argv[1]); else if (n_hist) set_text(hist[0]);
	if (chdir(g_get_home_dir())) {}
	focus_id = B_FIELD;
	if (!mw_connect()) return 1;
	mw_open("wayhorn-run", "Run", 397, 174);
	load_apps();
	while (G.running) {
		if (!mw_turn(child_fd, -1)) continue;
		ssize_t k = read(child_fd, child_out + child_n, sizeof child_out - 1 - child_n);
		if (k > 0) child_n += (size_t)k; else child_done();
	}
	return 0;
}
