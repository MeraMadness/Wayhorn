/* wayhorn-themes: "Install Themes", the easy way to the scripts that make themes out of your own media. An Aero wizard: what do you
 * have (a Longhorn disc image, a downloaded Vista theme, a .msstyles file), Explorer's Open box, the script at work, and the Theme page.
 *
 *   wayhorn-themes [file.iso | install.wim | file.msstyles | theme.zip | theme folder]
 *
 * The scripts are in ../tools (a checkout) or ../share/wayhorn/tools (installed); they need no root and write only in your home. */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <glib.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "miniwin.h"

#define WW 580
#define WH 504
#define HEAD 40
#define X0 38
enum { P_START, P_READY, P_WORK, P_DONE, P_APPS };
enum { S_NONE, S_LONGHORN, S_AEROVG, S_STYLE, S_VTHEME, S_APP };
enum { B_NEXT = 1, B_CANCEL, B_BACK, B_LH, B_AVG, B_VT, B_MS, B_APPS, B_AERO, B_THEME, B_AGAIN, B_YT, B_YTU, B_GIMP, B_GIMPU, B_QB, B_QBU, B_HE, B_HEU };
static int page, src_kind, from_page; static bool done_ok, picking_aero;
static char src[1024], aero[1024], tools[1100], status[300], result[1200], missing[300], tmpd[600];
static pid_t kid; static int kfd = -1; static bool kid_picks; static GString *out; static long t0;

static const struct { const char *dir, *name; } known[] = {
	{ "longhorn-plex", "Longhorn Plex (4029)" }, { "longhorn-slate-4053", "Longhorn Slate (4053)" }, { "longhorn-slate-4066", "Longhorn Server (4066)" }, { "longhorn-slate", "Longhorn Slate" }, { "longhorn-jade", "Longhorn Jade" },
	{ "longhorn-aero", "Longhorn Aero" }, { "longhorn-5048", "Longhorn (5048)" }, { "longhorn-aero-beta1", "Longhorn Aero (Beta 1)" }, { "vista-5259", "Windows Vista (5259)" }, { "aerovg", "AeroVG" } };
static bool have_style(const char *d) { char *p = g_build_filename(g_get_user_data_dir(), "wayhorn/styles", d, "style.ini", NULL); bool r = access(p, F_OK) == 0; g_free(p); return r; }
static char *style_name(const char *d) {                       /* what an imported Vista theme calls itself */
	char *p = g_build_filename(g_get_user_data_dir(), "wayhorn/styles", d, "style.ini", NULL), *t = NULL, *r = NULL;
	if (g_file_get_contents(p, &t, NULL, NULL)) { char *a = strstr(t, "\nvista.name="); if (a) { a += 12; r = g_strndup(a, strcspn(a, "\n")); } }
	g_free(t); g_free(p); return r;
}
static bool have(const char *prog) { char *p = g_find_program_in_path(prog); g_free(p); return p != NULL; }
static void find_tools(void) {
	char self[1000]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n <= 0) return;
	self[n] = 0; char *sl = strrchr(self, '/'); if (sl) *sl = 0;
	static const char *const at[] = { "%s/../share/wayhorn/tools", "%s/../tools" };
	for (int i = 0; i < 2; i++) { char t[1150]; snprintf(tools, sizeof tools, at[i], self); snprintf(t, sizeof t, "%s/setup-longhorn.sh", tools); if (access(t, R_OK) == 0) return; }
	tools[0] = 0;
}
static void check_missing(void) {                              /* said before the work, not after ten minutes of it */
	GString *s = g_string_new("");
	if (src_kind == S_LONGHORN && !have("7z")) g_string_append(s, ", 7z (p7zip or 7zip)");
	if (src_kind == S_VTHEME && !g_file_test(src, G_FILE_TEST_IS_DIR) && !have("7z") && !have("7zz") && !have("7za")) g_string_append(s, ", 7z (p7zip or 7zip)");
	if (!have("wrestool")) g_string_append(s, ", wrestool (icoutils)");
	if (!have("python3")) g_string_append(s, ", python3"); else if (system("python3 -c 'import PIL' 2>/dev/null") != 0) g_string_append(s, ", Pillow for Python");
	snprintf(missing, sizeof missing, "%s", s->len ? s->str + 2 : ""); g_string_free(s, TRUE);
}

/* ---------- the child: Explorer's Open box, or a script ---------- */
static bool start(char **av, bool picks) {
	int p[2]; if (pipe2(p, O_CLOEXEC)) return false;
	kid = fork();
	if (kid == 0) {
		setpgid(0, 0); dup2(p[1], 1); if (!picks) { dup2(p[1], 2); int n = open("/dev/null", O_RDONLY); if (n >= 0) dup2(n, 0); setenv("TMPDIR", tmpd, 1); setenv("PYTHONWARNINGS", "ignore", 1); }
		execvp(av[0], av); _exit(127);
	}
	close(p[1]); if (kid < 0) { close(p[0]); kid = 0; return false; }
	setpgid(kid, kid); kfd = p[0]; kid_picks = picks; g_string_truncate(out, 0); t0 = mw_now(); return true;
}
static void clean_tmp(void) { if (!tmpd[0]) return; char *av[] = { "rm", "-rf", "--", tmpd, NULL }; g_spawn_sync(NULL, av, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, NULL); tmpd[0] = 0; }
static void stop_kid(void) { if (!kid) return; kill(-kid, SIGTERM); int st; for (int i = 0; i < 20 && waitpid(kid, &st, WNOHANG) == 0; i++) { if (i == 19) { kill(-kid, SIGKILL); waitpid(kid, &st, 0); break; } usleep(50000); } kid = 0; if (kfd >= 0) close(kfd); kfd = -1; clean_tmp(); }
static void pick(const char *how, const char *title, const char *filter, const char *label) {
	if (kid) return;
	char *dl = (char *)g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD); if (!dl || access(dl, F_OK)) dl = (char *)g_get_home_dir();
	char *av[] = { "wayhorn-explorer", (char *)how, "--title", (char *)title, filter ? "--filter" : dl, (char *)filter, "--filter-label", (char *)label, dl, NULL };
	if (!filter) av[5] = NULL;
	start(av, true);
}
static void run_script(int kind, const char *a1, const char *a2) {
	if (kid) return;
	from_page = page; src_kind = kind; page = P_WORK; focus_id = B_CANCEL; snprintf(status, sizeof status, "%s", kind == S_LONGHORN ? "Opening the disc image..." : "Working...");
	char *c = g_build_filename(g_get_user_cache_dir(), "wayhorn", NULL); g_mkdir_with_parents(c, 0755); snprintf(tmpd, sizeof tmpd, "%s/themes.XXXXXX", c); g_free(c);   /* an install.wim is large: not in a /tmp that may be memory */
	if (!mkdtemp(tmpd)) { tmpd[0] = 0; page = P_DONE; done_ok = false; snprintf(result, sizeof result, "The temporary folder could not be made in %s.", g_get_user_cache_dir()); return; }
	char s[1200]; snprintf(s, sizeof s, "%s/%s", tools, kind == S_LONGHORN ? "setup-longhorn.sh" : kind == S_AEROVG ? "setup-aerovg.sh" : kind == S_STYLE ? "msstyles-import.py" : kind == S_VTHEME ? "vista-theme.py" : "app-themes.sh");
	char *av[] = { kind == S_STYLE || kind == S_VTHEME ? "python3" : "sh", s, (char *)a1, a2 && *a2 ? (char *)a2 : NULL, NULL };
	if (!start(av, false)) { page = P_DONE; done_ok = false; snprintf(result, sizeof result, "The script could not be started."); clean_tmp(); }
}
static bool is_archive(const char *p) { char *l = g_ascii_strdown(p, -1); bool r = g_str_has_suffix(l, ".zip") || g_str_has_suffix(l, ".rar") || g_str_has_suffix(l, ".7z"); g_free(l); return r; }
static bool is_aerovg(const char *dir, int depth) {             /* AeroVG has its own script; any other folder is a Vista theme */
	DIR *d = opendir(dir); struct dirent *e; bool r = false;
	while (d && !r && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		if (!strcasecmp(e->d_name, "aerovg.msstyles")) r = true;
		else if (depth < 3 && e->d_type == DT_DIR) { char *s = g_build_filename(dir, e->d_name, NULL); r = is_aerovg(s, depth + 1); g_free(s); }
	}
	if (d) closedir(d);
	return r;
}
static void take_source(const char *p) {
	struct stat st; if (stat(p, &st)) return;
	snprintf(src, sizeof src, "%s", p); aero[0] = 0;
	src_kind = S_ISDIR(st.st_mode) ? (is_aerovg(p, 0) ? S_AEROVG : S_VTHEME) : is_archive(p) ? S_VTHEME : g_str_has_suffix(p, ".msstyles") || g_str_has_suffix(p, ".MSSTYLES") ? S_STYLE : S_LONGHORN;
	check_missing(); page = P_READY; focus_id = missing[0] ? B_CANCEL : B_NEXT;
}
static void kid_line(char *l) {                                /* "== build 4029's Plex": what it is doing now */
	if (g_str_has_prefix(l, "== ")) { snprintf(status, sizeof status, "%s", !strcmp(l + 3, "the image out of the ISO") ? "Copying the Windows image out of the disc..." : g_str_has_prefix(l + 3, "a larger copy") ? "Making a larger copy of the wallpaper..." : l + 3); if (status[0] >= 'a' && status[0] <= 'z') status[0] -= 32; }
}
static void kid_over(void) {
	int st = 1; waitpid(kid, &st, 0); kid = 0; close(kfd); kfd = -1;
	bool ok = WIFEXITED(st) && WEXITSTATUS(st) == 0; char **l = g_strsplit(out->str, "\n", -1);
	if (kid_picks) {
		for (int i = 0; l[i]; i++) if (g_str_has_prefix(l[i], "file://")) { char *p = g_filename_from_uri(l[i], NULL, NULL); if (p) { if (picking_aero) snprintf(aero, sizeof aero, "%s", p); else take_source(p); g_free(p); } break; }
		picking_aero = false; g_strfreev(l); return;
	}
	clean_tmp(); page = P_DONE; done_ok = ok; GString *r = g_string_new("");
	if (ok) for (int i = 0; l[i]; i++) {
		char d[100]; if (sscanf(l[i], "imported \"%99[^\"]\"", d) == 1) { char *vn = style_name(d); const char *n = vn ? vn : d; for (unsigned k = 0; k < G_N_ELEMENTS(known); k++) if (!strcmp(known[k].dir, d)) n = known[k].name; g_string_append_printf(r, "%s%s", r->len ? "\n" : "", n); g_free(vn); }
		else if (src_kind == S_VTHEME && g_str_has_prefix(l[i], "with: ")) g_string_append_printf(r, "\nIt brought: %s.", l[i] + 6);
		else if (src_kind == S_APP && l[i][0]) g_string_append_printf(r, "%s%s", r->len ? "\n" : "", l[i]);
	} else {                                                      /* the last things it said */
		int n = g_strv_length(l), from = n; for (int k = 0; from > 0 && k < 3; from--) if (l[from - 1][0] && !g_str_has_prefix(l[from - 1], "== ")) k++;
		for (int i = from; i < n; i++) if (l[i][0] && !g_str_has_prefix(l[i], "== ")) g_string_append_printf(r, "%s%.300s", r->len ? "\n" : "", l[i]);
		if (!r->len) g_string_append(r, "The script stopped without saying why.");
	}
	snprintf(result, sizeof result, "%s", r->str); g_string_free(r, TRUE); g_strfreev(l);
	focus_id = done_ok && src_kind != S_APP ? B_THEME : B_NEXT; ui_play_sound(done_ok ? "SystemAsterisk" : "SystemHand");
}
static void kid_read(void) {
	char b[4096]; ssize_t n = read(kfd, b, sizeof b); if (n < 0 && errno == EINTR) return;
	if (n <= 0) { kid_over(); redraw(); return; }
	size_t was = out->len; g_string_append_len(out, b, n); if (out->len > 1 << 20) g_string_erase(out, 0, out->len - (1 << 19)), was = 0;
	while (was && out->str[was - 1] != '\n') was--;
	char **l = g_strsplit(out->str + was, "\n", -1); for (int i = 0; l[i]; i++) if (l[i][0]) kid_line(l[i]); g_strfreev(l); redraw();
}

/* ---------- drawing ---------- */
static void head(cairo_t *cr, bool back) {                      /* on the frame's glass, as in Vista's Aero wizards */
	if (ui_classic()) { ui_set_face(cr); cairo_rectangle(cr, 0, 0, G.w, HEAD); cairo_fill(cr); }
	else { cairo_save(cr); cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_rectangle(cr, 0, 0, G.w, HEAD); cairo_fill(cr); cairo_restore(cr); }
	static cairo_surface_t *im, *ic; char p[1200];
	if (!im) { im = cairo_image_surface_create_from_png(ui_asset("personalize/nav_back.png", p, sizeof p)); ic = ui_icon_or_app("wayhorn-themes", 16); }
	if (cairo_surface_status(im) == CAIRO_STATUS_SUCCESS) {
		int fw = cairo_image_surface_get_width(im), fh = cairo_image_surface_get_height(im) / 4; struct rect r = { 3, 6, fw, fh }; bool hot = back && inr(r, px, py); int st = !back ? 3 : hot && mouse_down ? 2 : hot ? 1 : 0;
		cairo_save(cr); cairo_rectangle(cr, 3, 6, fw, fh); cairo_clip(cr); cairo_set_source_surface(cr, im, 3, 6 - st * fh); cairo_paint(cr); cairo_restore(cr); if (back) add_hit(r, B_BACK);
	}
	if (cairo_surface_status(ic) == CAIRO_STATUS_SUCCESS) { double k = 16.0 / cairo_image_surface_get_width(ic); cairo_save(cr); cairo_translate(cr, 37, 11); cairo_scale(cr, k, k); ui_paint_best(cr, ic, 1); cairo_restore(cr); }
	bool dt = ui_dark(); if (dt) ui_dark_text(false);
	ui_text(cr, ui_font, "Install Themes", 60, 11, G.w - 90, 0, 0, 0, 0, 1, false); if (dt) ui_dark_text(true);
}
static void link_(cairo_t *cr, int id, const char *t, const char *sub, double y) {   /* a command link */
	double x = X0 - 10, w = G.w - 2 * x, h = 56; struct rect r = { x, y, w, h }; bool hot = inr(r, px, py);
	if (hot && !ui_vstyle_control(cr, "controls/commandlink", mouse_down ? 2 : 1, x, y, w, h)) ui_glass_hover(cr, x, y, w, h, 3, mouse_down ? 1 : 0); else if (!hot && focus_id == id) focus_dots(cr, x, y, w, h);
	if (!ui_vstyle_glyph(cr, "controls/commandlink_glyph", hot, x + 6, y + 10, 20, 20)) {
		double ax = x + 10, ay = y + 14; cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND); cairo_set_source_rgb(cr, hot ? 0.09 : 0.13, hot ? 0.70 : 0.62, hot ? 0.09 : 0.13); cairo_set_line_width(cr, 2.4);
		cairo_move_to(cr, ax + 1, ay + 6); cairo_line_to(cr, ax + 11, ay + 6); cairo_stroke(cr); cairo_move_to(cr, ax + 6.5, ay + 1.5); cairo_line_to(cr, ax + 11, ay + 6); cairo_line_to(cr, ax + 6.5, ay + 10.5); cairo_stroke(cr);
	}
	ui_text(cr, "Segoe UI 12", t, x + 32, y + 7, w - 40, 0, 0.08, hot ? 0.24 : 0.20, hot ? 0.55 : 0.44, 1, false);
	ui_text(cr, ui_font, sub, x + 32, y + 32, w - 40, 0, 0.08, 0.20, 0.44, 1, false); add_hit(r, id);
}
static void heading(cairo_t *cr, const char *t) { ui_text(cr, "Segoe UI 12", t, X0, HEAD + 17, G.w - 60, 0, 0, 0.2, 0.6, 1, false); }
static void bar(cairo_t *cr, double x, double y, double w, double h) {   /* no percentage to show: Vista's moving green piece */
	if (!ui_vstyle_control(cr, "controls/progress_bar", 0, x, y, w, h)) { cairo_set_source_rgb(cr, 0.70, 0.70, 0.70); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_stroke(cr); cairo_set_source_rgb(cr, 0.90, 0.90, 0.90); cairo_rectangle(cr, x + 1, y + 1, w - 2, h - 2); cairo_fill(cr); }
	double mw = 110, mx = x - mw + fmod((mw_now() - t0) / 2000.0, 1.0) * (w + mw); cairo_save(cr); cairo_rectangle(cr, x + 1, y + 1, w - 2, h - 2); cairo_clip(cr);
	if (!ui_vstyle_control(cr, "controls/progress_fill", 0, mx, y + 1, mw, h - 2)) { cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
		cairo_pattern_add_color_stop_rgb(g, 0, 0.80, 0.95, 0.78); cairo_pattern_add_color_stop_rgb(g, 0.45, 0.30, 0.82, 0.28); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.10, 0.70, 0.10); cairo_pattern_add_color_stop_rgb(g, 1, 0.35, 0.85, 0.30);
		cairo_set_source(cr, g); cairo_rectangle(cr, mx, y + 1, mw, h - 2); cairo_fill(cr); cairo_pattern_destroy(g); }
	cairo_restore(cr);
}
static void app_row(cairo_t *cr, const char *name, const char *sub, double y, int on, int undo) {
	ui_text(cr, "Segoe UI 12", name, X0, y, 300, 0, 0.08, 0.20, 0.44, 1, false); ui_text(cr, ui_font, sub, X0, y + 24, 330, 0, 0, 0, 0, 1, false);
	button(cr, on, "Apply", G.w - X0 - 166, y + 8, 80, true); button(cr, undo, "Undo", G.w - X0 - 80, y + 8, 80, true);
}
static void draw(cairo_t *cr) {
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr); head(cr, page == P_READY || page == P_APPS || page == P_DONE);
	double fy = G.h - 41, y = HEAD + 52;
	cairo_set_source_rgb(cr, 0.94, 0.94, 0.94); cairo_rectangle(cr, 0, fy, G.w, 41); cairo_fill(cr); cairo_set_source_rgb(cr, 0.87, 0.87, 0.87); cairo_rectangle(cr, 0, fy, G.w, 1); cairo_fill(cr);
	const char *b1 = NULL, *b2 = "Cancel"; bool en = true;
	if (page == P_START) {
		heading(cr, "What do you want to install?");
		link_(cr, B_LH, "Themes from a Windows Longhorn disc", "Builds 4029, 4053, 4066, 4074, 5048, 5112 and 5259. Choose the .iso file or its install.wim.", y);
		link_(cr, B_VT, "A Windows Vista theme", "A downloaded .zip, .rar or .7z, for example from DeviantArt.", y + 58);
		link_(cr, B_AVG, "A theme's folder", "An unpacked Windows Vista theme, AeroVG too.", y + 116);
		link_(cr, B_MS, "A visual style", "Only the .msstyles file.", y + 174);
		link_(cr, B_APPS, "The Wayhorn look for other programs", "YouTube Music, GIMP, qBittorrent and Heroic.", y + 232);
		GString *s = g_string_new(""); for (unsigned i = 0; i < G_N_ELEMENTS(known); i++) if (have_style(known[i].dir)) g_string_append_printf(s, "%s%s", s->len ? ", " : "Installed: ", known[i].name);
		{ char *sd = g_build_filename(g_get_user_data_dir(), "wayhorn/styles", NULL); DIR *d = opendir(sd); struct dirent *e; while (d && (e = readdir(d))) { char *n = e->d_name[0] == '.' ? NULL : style_name(e->d_name); if (n) g_string_append_printf(s, "%s%s", s->len ? ", " : "Installed: ", n); g_free(n); } if (d) closedir(d); g_free(sd); }
		if (!tools[0]) g_string_assign(s, "The theme scripts were not found: run tools/install.sh again.");
		if (s->len > 215) {                    /* three lines fit above the buttons: the rest is only counted */
			int more = 1; size_t cut = 200; while (cut && s->str[cut] != ',') cut--;
			for (char *q = s->str + cut + 1; (q = strchr(q, ',')); q++) more++;
			g_string_truncate(s, cut); g_string_append_printf(s, " and %d more.", more);
		}
		wrapped(cr, ui_font, s->len ? s->str : "The artwork comes from your own files and stays in your home folder.", X0, y + 302, G.w - 2 * X0, 0.35, 0.35, 0.35); g_string_free(s, TRUE);
	} else if (page == P_READY) {
		heading(cr, src_kind == S_LONGHORN ? "Install the themes of this disc?" : src_kind == S_AEROVG ? "Install AeroVG from this folder?" : src_kind == S_VTHEME ? "Install this Windows Vista theme?" : "Install this visual style?");
		y += wrapped(cr, ui_font, src, X0, y, G.w - 2 * X0, 0, 0, 0) + 16;
		y += wrapped(cr, ui_font, src_kind == S_LONGHORN ? "Wayhorn finds out which build it is, and copies its visual style, icons and wallpaper to your home folder. This can take a few minutes. Nothing on the disc is run." : src_kind == S_VTHEME ? "Wayhorn takes the parts it finds: window buttons, controls, Explorer, Control Panel, Welcome Center, Sidebar and wallpaper. They are copied to your home folder. Nothing in it is run." : "Its pictures are copied to your home folder. Nothing in it is run.", X0, y, G.w - 2 * X0, 0, 0, 0) + 18;
		if (missing[0]) { cairo_surface_t *w = ui_icon_or_app("dialog-warning", 32); if (w) { cairo_set_source_surface(cr, w, X0, y); cairo_paint(cr); }
			char m[500]; snprintf(m, sizeof m, "First install, with your package manager: %s.", missing); wrapped(cr, ui_font, m, X0 + 44, y + 6, G.w - 2 * X0 - 44, 0, 0, 0); en = false; }
		else if (src_kind == S_LONGHORN) { char *b = g_path_get_basename(aero), t[400]; snprintf(t, sizeof t, aero[0] ? "Also installs %s." : "Only for build 4074, and optional: choose its aero.msstyles file.", b); link_(cr, B_AERO, "Add the patched Aero style", t, fy - 76); g_free(b); }
		b1 = "Install";
	} else if (page == P_WORK) {
		heading(cr, src_kind == S_APP ? "Changing the look..." : "Installing the themes..."); ui_text(cr, ui_font, status, X0, y, G.w - 2 * X0, 0, 0, 0, 0, 1, false);
		bar(cr, X0, y + 26, G.w - 2 * X0, 15); int s = (int)((mw_now() - t0) / 1000); char t[60]; snprintf(t, sizeof t, "Time elapsed: %d:%02d", s / 60, s % 60); ui_text(cr, ui_font, t, X0, y + 50, 300, 0, 0.35, 0.35, 0.35, 1, false);
	} else if (page == P_DONE) {
		bool th = done_ok && src_kind != S_APP;
		heading(cr, th ? "The themes are installed" : done_ok ? "The look was changed" : "It did not work"); y += wrapped(cr, ui_font, result, X0, y, G.w - 2 * X0, 0, 0, 0) + 14;
		if (src_kind == S_APP && !done_ok) y += wrapped(cr, ui_font, "The program must be closed, and must have been started at least once.", X0, y, G.w - 2 * X0, 0.35, 0.35, 0.35);
		if (th) { wrapped(cr, ui_font, "If one of them is already in use, choose it again to see what changed.", X0, y, G.w - 2 * X0, 0.35, 0.35, 0.35);
			link_(cr, B_THEME, src_kind == S_STYLE ? "Open Window Color and Appearance" : "Choose a theme", src_kind == S_STYLE ? "The style is in the list of color schemes." : "Opens the Theme page of Personalization.", fy - 134); link_(cr, B_AGAIN, "Install something else", "Another disc or folder.", fy - 76); }
		b1 = "Close"; b2 = NULL;
	} else {
		heading(cr, "The Wayhorn look for other programs"); y += wrapped(cr, ui_font, "Close the program first. Undo brings back the look it had before.", X0, y, G.w - 2 * X0, 0, 0, 0) + 20;
		app_row(cr, "YouTube Music", "The desktop app (th-ch/youtube-music).", y, B_YT, B_YTU); app_row(cr, "GIMP 3", "Installed or Flatpak. PhotoGimp's layout stays.", y + 64, B_GIMP, B_GIMPU); app_row(cr, "qBittorrent", "Wayhorn Dark, the black glass.", y + 128, B_QB, B_QBU); app_row(cr, "Heroic Games Launcher", "Light or dark, as the desktop.", y + 192, B_HE, B_HEU); b2 = "Close";
	}
	if (b2) button(cr, B_CANCEL, b2, G.w - 87, fy + 9, 75, true);
	if (b1) button(cr, B_NEXT, b1, G.w - 87 - (b2 ? 83 : 0), fy + 9, 75, en);
}

static void go_start(void) { page = P_START; focus_id = B_LH; src[0] = aero[0] = 0; }
static void spawn(const char *cmd) { g_spawn_command_line_async(cmd, NULL); }
static void on_hit(int id) {
	switch (id) {
	case B_CANCEL: if (page == P_WORK) { stop_kid(); if (from_page == P_APPS) { page = P_APPS; focus_id = B_YT; } else { page = P_READY; focus_id = B_NEXT; } } else G.running = false; break;
	case B_BACK: if (page == P_DONE && src_kind == S_APP) { page = P_APPS; focus_id = B_YT; } else go_start(); break;
	case B_AGAIN: go_start(); break;
	case B_LH: if (tools[0]) pick("--open", "Choose the Longhorn disc", "*.iso;*.ISO;*.wim;*.WIM", "Disc images"); break;
	case B_AVG: if (tools[0]) pick("--folder", "Choose the theme's folder", NULL, NULL); break;
	case B_VT: if (tools[0]) pick("--open", "Choose the theme", "*.zip;*.rar;*.7z;*.ZIP;*.RAR;*.7Z", "Archives"); break;
	case B_MS: if (tools[0]) pick("--open", "Choose a visual style", "*.msstyles", "Visual styles"); break;
	case B_AERO: picking_aero = true; pick("--open", "Choose aero.msstyles", "*.msstyles", "Visual styles"); if (!kid) picking_aero = false; break;
	case B_APPS: page = P_APPS; focus_id = B_YT; break;
	case B_THEME: spawn(src_kind == S_STYLE ? "wayhorn-personalize --page appearance" : "wayhorn-personalize --page theme"); G.running = false; break;
	case B_YT: run_script(S_APP, "ytmusic", NULL); break; case B_YTU: run_script(S_APP, "--undo", "ytmusic"); break;
	case B_GIMP: run_script(S_APP, "gimp", NULL); break; case B_GIMPU: run_script(S_APP, "--undo", "gimp"); break;
	case B_QB: run_script(S_APP, "qbittorrent", NULL); break; case B_QBU: run_script(S_APP, "--undo", "qbittorrent"); break;
	case B_HE: run_script(S_APP, "heroic", NULL); break; case B_HEU: run_script(S_APP, "--undo", "heroic"); break;
	case B_NEXT:
		if (page == P_DONE) { G.running = false; break; }
		if (page != P_READY || missing[0]) break;
		if (src_kind == S_STYLE) {                                   /* the folder's name: the file's, plain */
			char *b = g_path_get_basename(src); char *dot = strrchr(b, '.'); if (dot) *dot = 0;
			for (char *c = b; *c; c++) *c = g_ascii_isalnum(*c) ? g_ascii_tolower(*c) : '-';
			for (unsigned k = 0; k < G_N_ELEMENTS(known); k++) if (!strcmp(known[k].dir, b)) { char *n = g_strdup_printf("%s-style", b); g_free(b); b = n; break; }   /* never over a theme that has more than the style */
			run_script(S_STYLE, src, b); g_free(b);
		} else run_script(src_kind, src, aero);
	}
}
static bool on_key(xkb_keysym_t sym, const char *t, bool ctrl) {
	(void)t; (void)ctrl;
	if (sym == XKB_KEY_Escape) { on_hit(B_CANCEL); return true; }
	if (sym == XKB_KEY_BackSpace && page != P_START && page != P_WORK) { on_hit(B_BACK); return true; }
	return false;
}
int main(int argc, char **argv) {
	ui_init(); ui_dark_text(true); out = g_string_new(""); find_tools(); go_start();
	if (argc > 1 && argv[1][0] != '-') { char *a = g_canonicalize_filename(argv[1], NULL); if (tools[0]) take_source(a); g_free(a); }
	if (!mw_connect()) return 1;
	mw_open("wayhorn-wizard", "Install Themes", WW, WH);
	while (G.running) { if (mw_turn(kfd, page == P_WORK ? 40 : -1) && kid) kid_read(); if (page == P_WORK) redraw(); }
	stop_kid(); return 0;
}
