/* wayhorn-explorer: the Control Panel pages: System, Welcome Center, category and classic views, the applets laid out from the VM, Device Manager, Folder Options.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
#include "darken_on.h"
/* ---- the System window (Control Panel > System and Maintenance > System), laid out from the VM and from systemcpl.dll's own definition ---- */
static double sys_scroll;
#include "../sticker.h"
static struct { char edition[96], kernel[96], cpu[128], ghz[24], mem[24], type[40], host[64]; } si;
struct syslink { struct rect r; int act; };
static struct syslink sys_links[16]; static int n_sys_links;
static void load_sysinfo(void) {
	char line[512];
	snprintf(si.edition, sizeof si.edition, "Linux");
	FILE *f = fopen("/etc/os-release", "r");
	while (f && fgets(line, sizeof line, f)) if (!strncmp(line, "PRETTY_NAME=", 12)) { char *v = line + 12; v[strcspn(v, "\n")] = 0; if (*v == '"' || *v == '\'') { v++; v[strlen(v) - 1] = 0; } snprintf(si.edition, sizeof si.edition, "%s", v); }
	if (f) fclose(f);
	struct utsname un; if (uname(&un) == 0) { snprintf(si.kernel, sizeof si.kernel, "Linux %s", un.release); snprintf(si.type, sizeof si.type, "%s-bit Operating System", strstr(un.machine, "64") ? "64" : "32"); }
	f = fopen("/proc/cpuinfo", "r");
	while (f && fgets(line, sizeof line, f)) if (!strncmp(line, "model name", 10)) { char *c = strchr(line, ':'); if (c) { c++; while (*c == ' ') c++; c[strcspn(c, "\n")] = 0; snprintf(si.cpu, sizeof si.cpu, "%s", c); } break; }
	if (f) fclose(f);
	f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq", "r");
	if (f) { double khz = 0; if (fscanf(f, "%lf", &khz) == 1) snprintf(si.ghz, sizeof si.ghz, "%.2f GHz", khz / 1e6); fclose(f); }
	f = fopen("/proc/meminfo", "r");
	while (f && fgets(line, sizeof line, f)) if (!strncmp(line, "MemTotal:", 9)) { snprintf(si.mem, sizeof si.mem, "%.2f GB", atof(line + 9) / 1048576.0); break; }
	if (f) fclose(f);
	snprintf(si.host, sizeof si.host, "%s", g_get_host_name());
}
enum { SYS_DEVMGR = 1, SYS_REMOTE, SYS_PROTECT, SYS_ADVANCED, SYS_UPDATE, SYS_SECURITY, SYS_PERF, SYS_CHANGE, SYS_STICKER };
static void wc_activate(const char *cmd); static void redraw(void);
static const struct winsat *perf_ws(void); static void perf_badge(cairo_t *cr, double x, double y, double v);   /* shell/perfcpl.c */
static void sys_activate(int act) {
	static const char *const dev[] = { "kinfocenter", "gnome-control-center about", NULL };
	static const char *const adv[] = { "systemsettings", "gnome-control-center", NULL };
	switch (act) {
	case SYS_DEVMGR: try_launch(dev); break;
	case SYS_ADVANCED: wc_activate("wayhorn-sysdm --tab advanced"); break;           /* System Properties, on its page */
	case SYS_CHANGE: wc_activate("wayhorn-sysdm --tab name"); break;
	case SYS_REMOTE: case SYS_PROTECT: try_launch(adv); break;
	case SYS_UPDATE: wc_activate("wayhorn-explorer --update"); break;             /* Wayhorn's own Windows Update, as the Control Panel opens it */
	case SYS_SECURITY: wc_activate("wayhorn-explorer --firewall"); break;
	case SYS_PERF: wc_activate("wayhorn-explorer --performance"); break;
	case SYS_STICKER: sticker_n++; redraw(); break;
	}
}
static void sys_text(cairo_t *cr, const char *font, const char *t, double x, double y, double r, double g, double b) { ui_text(cr, font, t, x, y, 520, 0, r, g, b, 1, false); }
static void draw_nav_panel(cairo_t *cr, double top, double H);
static void draw_system(cairo_t *cr) {
	double W = G.w, H = G.h, top = TOP_H;
	n_sys_links = 0;
	set_page(cr); cairo_paint(cr);
	/* the navigation panel: aero.msstyles' blue-to-green gradient with the shell32 ribbons as its watermark */
	draw_nav_panel(cr, top, H);
	ui_text(cr, ui_font, "Tasks", 28, top + 20, 150, 0, NAVH, 1, false);
	static const char *tasks[4] = { "Device Manager", "Remote settings", "System protection", "Advanced system settings" };
	for (int i = 0; i < 4; i++) {
		double y = top + 46 + i * 26;
		draw_icon(cr, "shield", 16, 8, y);
		bool hot = inr((struct rect){ 6, y - 2, 190, 22 }, px, py);
		ui_text(cr, ui_font, tasks[i], 29, y + 1, 165, 0, NAVL, 1, false);
		sys_links[n_sys_links++] = (struct syslink){ { 6, y - 2, 190, 22 }, SYS_DEVMGR + i };
	}
	ui_text(cr, ui_font, "See also", 28, H - 150 + 0, 150, 0, NAVH, 1, false);
	static const char *also[3] = { "Windows Update", "Security Center", "Performance" };
	for (int i = 0; i < 3; i++) {
		double y = H - 124 + i * 25; bool hot = inr((struct rect){ 6, y - 2, 190, 22 }, px, py);
		ui_text(cr, ui_font, also[i], 29, y, 165, 0, NAVL, 1, false);
		sys_links[n_sys_links++] = (struct syslink){ { 6, y - 2, 190, 22 }, SYS_UPDATE + i };
	}
	/* the content */
	cairo_save(cr); cairo_rectangle(cr, 200, top, W - 200, H - top); cairo_clip(cr);
	cairo_translate(cr, 0, -sys_scroll);
	const double X = 224;
	ui_text(cr, ui_classic() ? ui_font_bold : "Segoe UI 12", "View basic information about your computer", X, top + 22, 520, 0, HDG, 1, false);
	#define HEAD(t, yy) do { int hw = ui_text_width(ui_font, t); ui_text(cr, ui_font, t, X, top + (yy), hw + 6, 0, 0, 0, 0, 1, false); cairo_set_source_rgb(cr, 0.78, 0.78, 0.80); cairo_rectangle(cr, X + hw + 8, top + (yy) + 9, W - X - hw - 44, 1); cairo_fill(cr); } while (0)
	#define ROW(l, v, yy) do { ui_text(cr, ui_font, l, X + 20, top + (yy), 150, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, v, X + 170, top + (yy), 420, 0, 0, 0, 0, 1, false); } while (0)
	HEAD("Windows edition", 54);
	ui_text(cr, ui_font, si.edition, X + 20, top + 79, 420, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Wayhorn desktop, a Windows Vista style shell for Wayland", X + 20, top + 102, 420, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, si.kernel, X + 20, top + 125, 420, 0, 0, 0, 0, 1, false);
	cairo_surface_t *orb = icon("orb_big", 0);
	if (orb) { cairo_set_source_surface(cr, orb, 680 - 77.5, top + 152 - 76.5 - 0); cairo_paint(cr); }
	HEAD("System", 240);
	ui_text(cr, ui_font, "Rating:", X + 20, top + 265, 150, 0, 0, 0, 0, 1, false);
	{ const struct winsat *w = perf_ws(); const char *rt = w->ok ? "Windows Experience Index" : "Your Windows Experience Index has not been established yet";
	  cairo_surface_t *bd = w->ok ? NULL : icon("weibadge", 0); if (bd) { cairo_set_source_surface(cr, bd, X + 170, top + 258); cairo_paint(cr); } else perf_badge(cr, X + 172, top + 259, w->ok ? w->base : 0);
	  ui_text(cr, ui_font, rt, X + 206, top + 265, 340, 0, LNK1, 1, false);
	  sys_links[n_sys_links++] = (struct syslink){ { X + 206, top + 263 - sys_scroll, ui_text_width(ui_font, rt) + 2, 18 }, SYS_PERF }; }
	ROW("Processor:", si.cpu, 296); ui_text(cr, ui_font, si.ghz, 639, top + 296, 90, 0, 0, 0, 0, 1, false);
	ROW("Memory (RAM):", si.mem, 318); ROW("System type:", si.type, 340);
	HEAD("Computer name, domain, and workgroup settings", 372);
	ROW("Computer name:", si.host, 397); ROW("Full computer name:", si.host, 420); ROW("Computer description:", "", 443); ROW("Workgroup:", "WORKGROUP", 466);
	{ double ly = top + 397; draw_icon(cr, "shield", 16, 640, ly - 1); bool hot = inr((struct rect){ 640, ly - 2, 120, 20 }, px, py - 0);
	  ui_text(cr, ui_font, "Change settings", 662, ly, 110, 0, 0.0, hot ? 0.45 : 0.33, 0.8, 1, false);
	  sys_links[n_sys_links++] = (struct syslink){ { 640, ly - 2 - sys_scroll * 0 + 0, 130, 20 }, SYS_CHANGE }; }
	HEAD("Windows activation", 499);
	ui_text(cr, ui_font, "This copy is free software; no activation is needed.", X + 20, top + 524, 330, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Product ID: FREE-AS-IN-FREEDOM", X + 20, top + 547, 330, 0, 0, 0, 0, 1, false);
	draw_sticker(cr, X + 362, top + 520);
	sys_links[n_sys_links++] = (struct syslink){ { X + 362, top + 520 - sys_scroll, 176, 78 }, SYS_STICKER };
	#undef HEAD
	#undef ROW
	cairo_restore(cr);
	draw_top(cr);
}

/* ---- the Welcome Center (Vista's oobefldr.dll): a teal header with the computer's details, then groups of "get started" tasks ---- */
struct wtask { const char *icon, *title, *cmd; int group; };
static const struct wtask wtasks[] = {
	{ "computer", "View computer details", "@system", 0 },
	{ "transfer", "Transfer files and settings", "wayhorn-explorer ~", 0 },
	{ "users", "Add new users", "wayhorn-explorer --users", 0 },
	{ "internet", "Connect to the Internet", "wayhorn-cmd nmtui", 0 },
	{ "extras", "Windows Ultimate Extras", "xdg-open https://github.com", 0 },
	{ "basics", "What's new in Windows Vista", "xdg-open https://en.wikipedia.org/wiki/Features_new_to_Windows_Vista", 0 },
	{ "live", "Personalize Windows", "wayhorn-personalize", 0 },
	{ "mail", "Windows Vista Demos", "xdg-open https://en.wikipedia.org/wiki/Windows_Vista", 0 },
	{ "users", "Add a printer", "xdg-open http://localhost:631/printers/", 0 },
	{ "media", "Windows Media Center", "xdg-open https://kodi.tv", 0 },
	{ "basics", "Windows Basics", "xdg-open https://en.wikipedia.org/wiki/Windows_Vista", 0 },
	{ "protect", "Back Up and Restore Center", "wayhorn-explorer ~", 0 },
	{ "computer", "Control Panel", "wayhorn-explorer --controlpanel", 0 },
	{ "live", "Go online to learn about Windows Live", "xdg-open https://www.microsoft.com", 1 },
	{ "find", "Go online to find it fast with Windows Live", "xdg-open https://www.microsoft.com", 1 },
	{ "protect", "Go online to help protect your PC with Windows Live", "xdg-open https://www.microsoft.com", 1 },
	{ "market", "Go online to Windows Marketplace", "xdg-open https://www.microsoft.com", 1 },
	{ "live", "Go online to connect and share with Windows Live", "xdg-open https://www.microsoft.com", 1 },
	{ "media", "Sign up online for technical support", "xdg-open https://www.microsoft.com", 1 },
	{ "mail", "Register Windows online", "xdg-open https://www.microsoft.com", 1 },
};
#define N_WTASKS ((int)(sizeof wtasks / sizeof *wtasks))
static bool wc_open[2] = { true, true }, wc_all[2];
static double wc_scroll;
struct wchit { struct rect r; int kind, idx; };
static struct wchit wc_hits[64]; static int n_wc_hits;       /* kind: 0 task, 1 group chevron, 2 show-all link, 3 details link, 4 checkbox */
static bool wc_startup = true;
static char wc_user[64];
static void wc_cfg_path(char *o, size_t n) { snprintf(o, n, "%s/.config/wayhorn/welcome-startup", g_get_home_dir()); }
static void wc_load(void) { char p[600]; wc_cfg_path(p, sizeof p); FILE *f = fopen(p, "r"); if (f) { int v = 1; if (fscanf(f, "%d", &v) == 1) wc_startup = v != 0; fclose(f); } snprintf(wc_user, sizeof wc_user, "%s", user_title()); }
static void wc_save(void) { char p[600]; wc_cfg_path(p, sizeof p); FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%d\n", wc_startup ? 1 : 0); fclose(f); } }
static int wc_count(int g) { int n = 0; for (int i = 0; i < N_WTASKS; i++) if (wtasks[i].group == g) n++; return n; }
static cairo_surface_t *wc_img(const char *name) {
	static struct { char n[24]; cairo_surface_t *s; } cache[24]; static int cnt;
	for (int i = 0; i < cnt; i++) if (!strcmp(cache[i].n, name)) return cache[i].s;
	char p[1200], rel[64]; snprintf(rel, sizeof rel, "welcome/%s.png", name);
	cairo_surface_t *s = cairo_image_surface_create_from_png(ui_asset(rel, p, sizeof p));
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (cnt < 24) { snprintf(cache[cnt].n, sizeof cache[cnt].n, "%s", name); cache[cnt++].s = s; }
	return s;
}
static void wc_activate(const char *cmd) {
	if (!strcmp(cmd, "@system")) { char self[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n > 0) { self[n] = 0; if (fork() == 0) { setsid(); execl(self, self, "--system", (char *)NULL); _exit(127); } } return; }
	if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); }
}
static void draw_welcome(cairo_t *cr) {
	double W = G.w, H = G.h, hy = TOP_H + 2, hh = 196;
	n_wc_hits = 0;
	set_light_bg(cr); cairo_paint(cr);
	/* the header: the shell's teal-green picture */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, W, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, 4 / 255.0, 80 / 255.0, 130 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 17 / 255.0, 101 / 255.0, 132 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 28 / 255.0, 121 / 255.0, 132 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, hy, W, hh); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_surface_t *bg = wc_img("header");
	if (bg) { cairo_save(cr); cairo_rectangle(cr, 0, hy, W, hh); cairo_clip(cr); cairo_translate(cr, 0, hy); cairo_scale(cr, W / cairo_image_surface_get_width(bg), hh / (double)cairo_image_surface_get_height(bg)); cairo_set_source_surface(cr, bg, 0, 0); cairo_paint(cr); cairo_restore(cr); }
	cairo_surface_t *ub = wc_img("userbar");
	if (ub) { cairo_save(cr); cairo_translate(cr, 0, hy); cairo_scale(cr, W / cairo_image_surface_get_width(ub), 1); cairo_set_source_surface(cr, ub, 0, 0); cairo_paint(cr); cairo_restore(cr); }
	{                                                                                  /* the user's picture in a small glass frame, and the name */
		static cairo_surface_t *pic; static bool tried;
		if (!tried) { tried = true; char pp[600]; snprintf(pp, sizeof pp, "%s/.face", g_get_home_dir()); GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(pp, 28, 28, FALSE, NULL);
			if (!pb) { snprintf(pp, sizeof pp, "%s/logon/user.png", ui_assets_dir()); pb = gdk_pixbuf_new_from_file_at_scale(pp, 28, 28, FALSE, NULL); }
			if (pb) { int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb); pic = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); unsigned char *d = cairo_image_surface_get_data(pic); int ds = cairo_image_surface_get_stride(pic);
				for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { const guchar *q = gdk_pixbuf_get_pixels(pb) + y * rs + x * n; *((uint32_t *)(d + y * ds) + x) = 0xff000000u | (q[0] << 16) | (q[1] << 8) | q[2]; }
				cairo_surface_mark_dirty(pic); g_object_unref(pb); } }
		double fx = 3, fy = hy + 3;
		cairo_set_source_rgba(cr, 0.75, 0.90, 0.95, 0.9); cairo_rectangle(cr, fx - 1.5, fy - 1.5, 31, 31); cairo_set_line_width(cr, 2); cairo_stroke(cr);
		if (pic) { cairo_set_source_surface(cr, pic, fx, fy); cairo_paint(cr); }
		ui_text(cr, "Segoe UI 12", wc_user, 43, hy + 10, 300, 0, 1, 1, 1, 1, false);
	}
	/* the computer and what it is */
	{ cairo_surface_t *ci = icon("computer", 256); if (ci) { cairo_save(cr); cairo_translate(cr, 20, hy + 40); cairo_scale(cr, 120 / 256.0, 120 / 256.0); ui_paint_best(cr, ci, 1); cairo_restore(cr); } }
	double tx = 162, ty = hy + 57;
	double wt = !ui_dark() && ui_vstyle_part("glass/curtain_bar", NULL, NULL) ? 1 : 0;             /* over a theme's own header: white, as its author had it */
	{ char m[48]; snprintf(m, sizeof m, "%s RAM", si.mem[0] ? si.mem : "?");
	  const char *lines[5] = { si.edition, si.cpu, m, si.kernel, NULL };
	  for (int i = 0; i < 4; i++) ui_text(cr, ui_font, lines[i], tx, ty + i * 17, W - tx - 20, 0, wt, wt, wt, 1, false);
	  char cn[96]; snprintf(cn, sizeof cn, "Computer Name: %s", si.host); ui_text(cr, ui_font, cn, tx, ty + 4 * 17, W - tx - 20, 0, wt, wt, wt, 1, false); }
	{ cairo_surface_t *ar = wc_img("arrow"); double ax = W - 180; if (ar) { cairo_set_source_surface(cr, ar, ax, hy + 58); cairo_paint(cr); }
	  struct rect r = { ax, hy + 56, 175, 22 }; bool hot = inr(r, px, py);
	  ui_text(cr, "Segoe UI 12", "Show more details", ax + 20, hy + 54, 170, 0, hot ? 0.85 : 1, 1, 1, 1, false);
	  wc_hits[n_wc_hits++] = (struct wchit){ r, 3, 0 }; }
	ui_text(cr, "Segoe UI Light 54", "welcome", 0, hy + hh - 78, W - 6, 2, 1, 1, 1, 0.30, false);
	/* the list */
	double top = hy + hh, bot = H - 26;
	cairo_save(cr); cairo_rectangle(cr, 0, top, W, bot - top); cairo_clip(cr);
	double y = top + 3 - wc_scroll;
	static const char *gt[2] = { "1. Get started with Windows", "2. Offers from Microsoft" };
	for (int gi = 0; gi < 2; gi++) {
		int total = wc_count(gi); char title[96]; snprintf(title, sizeof title, "%s (%d)", gt[gi], total);
		int tw = ui_text_width(ui_font, title);
		ui_text(cr, ui_font, title, 12, y, tw + 4, 0, HDG, 1, false);
		cairo_set_source_rgb(cr, 0.72, 0.78, 0.90); cairo_rectangle(cr, 18 + tw, y + 8, W - 50 - tw, 1); cairo_fill(cr);
		double ax = W - 36, ay = y + 8; cairo_set_source_rgb(cr, 0.0, 0.25, 0.65); cairo_set_line_width(cr, 2); cairo_new_path(cr);
		if (wc_open[gi]) { cairo_move_to(cr, ax - 4, ay + 2); cairo_line_to(cr, ax, ay - 2); cairo_line_to(cr, ax + 4, ay + 2); } else { cairo_move_to(cr, ax - 4, ay - 2); cairo_line_to(cr, ax, ay + 2); cairo_line_to(cr, ax + 4, ay - 2); }
		cairo_stroke(cr);
		if (n_wc_hits < 62) wc_hits[n_wc_hits++] = (struct wchit){ { 0, y - 2, W, 20 }, 1, gi };
		y += 21;
		if (!wc_open[gi]) continue;
		int shown = 0, col = 0; double rowy = y;
		for (int i = 0; i < N_WTASKS; i++) {
			if (wtasks[i].group != gi) continue;
			if (!wc_all[gi] && shown >= 4) break;
			double ix = 9 + col * 224;
			struct rect r = { ix, rowy - 2, 216, 52 };
			bool hot = inr(r, px, py - (-wc_scroll)) && py >= top && py < bot;
			if (hot) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 0);
			{ cairo_surface_t *wi = wc_img(wtasks[i].icon); if (!wi) wi = icon(wtasks[i].icon, 48); if (wi) { cairo_set_source_surface(cr, wi, ix + 4, rowy); cairo_paint(cr); } }
			{ char l1[160], l2[160]; snprintf(l1, sizeof l1, "%s", wtasks[i].title); l2[0] = 0;
			  if (ui_text_width(ui_font, l1) > 150) {                                              /* wrap at the last space that fits */
				  for (int k = (int)strlen(l1) - 1; k > 0; k--) if (l1[k] == ' ') { char t[160]; snprintf(t, sizeof t, "%.*s", k, l1); if (ui_text_width(ui_font, t) <= 150) { snprintf(l2, sizeof l2, "%s", l1 + k + 1); l1[k] = 0; break; } } }
			  double ty2 = l2[0] ? rowy + 8 : rowy + 17;
			  ui_text(cr, ui_font, l1, ix + 52, ty2, 160, 0, 0, 0, 0, 1, false); if (l2[0]) ui_text(cr, ui_font, l2, ix + 52, ty2 + 15, 160, 0, 0, 0, 0, 1, false); }
			if (n_wc_hits < 62) wc_hits[n_wc_hits++] = (struct wchit){ { r.x, r.y - wc_scroll, r.w, r.h }, 0, i };
			shown++; if (++col == 2) { col = 0; rowy += 52; }
		}
		if (col) rowy += 52;
		if (!wc_all[gi] && total > 4) {
			char lk[48]; snprintf(lk, sizeof lk, "Show all %d items...", total); int lw = ui_text_width(ui_font, lk);
			ui_text(cr, ui_font, lk, 14, rowy + 2, lw + 4, 0, 0.0, 0.33, 0.8, 1, false);
			cairo_set_source_rgb(cr, 0.0, 0.33, 0.8); cairo_rectangle(cr, 14, rowy + 18, lw, 1); cairo_fill(cr);
			if (n_wc_hits < 62) wc_hits[n_wc_hits++] = (struct wchit){ { 14, rowy - wc_scroll, lw, 20 }, 2, gi };
			rowy += 28;
		}
		y = rowy + 6;
	}
	double content = y + wc_scroll - top, view = bot - top;
	wc_scroll = fmin(wc_scroll, fmax(0, content - view));
	cairo_restore(cr);
	if (content > view) { double track = view - 32, th = fmax(track * view / content, 14), tp = (track - th) * wc_scroll / (content - view); ui_scrollbar_v(cr, W - 17, top, view, tp, th, false); }
	/* the footer */
	set_page(cr); cairo_rectangle(cr, 0, bot, W, 26); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.86, 0.86, 0.88); cairo_rectangle(cr, 0, bot, W, 1); cairo_fill(cr);
	ui_checkbox(cr, 12, bot + 7, wc_startup, true, false, false);
	ui_text(cr, ui_font, "Run at startup (Welcome Center can be found in Control Panel, System and Maintenance)", 32, bot + 4, W - 40, 0, 0, 0, 0, 1, false);
	wc_hits[n_wc_hits++] = (struct wchit){ { 8, bot, W - 16, 26 }, 4, 0 };
	draw_top(cr);
}

/* ---- the Control Panel, category view (layout and colours measured on the VM; icons from shell32.dll and wscui.cpl) ---- */
struct cplink { const char *text, *cmd; bool shield; };
struct cpcat { const char *icon, *title, *cmd; struct cplink links[4]; };
static const struct cpcat cpcats[] = {
	{ "sys", "System and Maintenance", "@system", { { "Get started with Windows", "wayhorn-explorer --welcome", false }, { "Back up your computer", "wayhorn-explorer ~", false } } },
	{ "sec", "Security", "@system", { { "Check for updates", "wayhorn-explorer --update", false }, { "Check this computer's security status", "@system", false }, { "Allow a program through Windows Firewall", "wayhorn-explorer --firewall", true } } },
	{ "net", "Network and Internet", "wayhorn-cmd nmtui", { { "View network status and tasks", "wayhorn-network", false }, { "Set up file sharing", "wayhorn-explorer ~", false } } },
	{ "hw", "Hardware and Sound", "wayhorn-explorer --controlpanel", { { "Play CDs or other media automatically", "wayhorn-explorer --autoplay", false }, { "Printer", "wayhorn-explorer printers:", false }, { "Mouse", "wayhorn-personalize --page mouse", false } } },
	{ "prog", "Programs", "wayhorn-explorer ~", { { "Uninstall a program", "wayhorn-explorer --programs", false }, { "Change startup programs", "wayhorn-explorer ~/.config/autostart", false } } },
	{ "user", "User Accounts and Family Safety", "wayhorn-explorer --users", { { "Set up parental controls for any user", "wayhorn-explorer --users", true }, { "Add or remove user accounts", "wayhorn-explorer --users", true } } },
	{ "app", "Appearance and Personalization", "wayhorn-personalize", { { "Change desktop background", "wayhorn-personalize --page wallpaper", false }, { "Customize colors", "wayhorn-personalize --page color", false }, { "Adjust screen resolution", "wayhorn-personalize --page display", false } } },
	{ "clock", "Clock, Language, and Region", "wayhorn-explorer --regional", { { "Change keyboards or other input methods", "wayhorn-explorer --keyboard", false }, { "Change display language", "wayhorn-explorer --regional", false } } },
	{ "ease", "Ease of Access", "wayhorn-personalize --page ease", { { "Let Windows suggest settings", "wayhorn-personalize --page ease", false }, { "Optimize visual display", "wayhorn-personalize --page ease", false } } },
	{ "more", "Additional Options", "wayhorn-explorer --controlpanel", { { NULL, NULL, false } } },
};
#define N_CPCATS ((int)(sizeof cpcats / sizeof *cpcats))

/* ---- Classic View: every applet as an icon, in alphabetical order (as in the VM) ---- */
#include "../cpapps.h"
static bool cp_classic; static double cp_scroll; static int cp_hot_app = -1;
static const char *const cp_desc[] = { "Add hardware to your computer.", "Configure administrative settings for your computer.", "Change default settings for media or devices.", "Back up your files, or restore them.", "Help protect your files and folders by encrypting your drives.", "Change settings for Bluetooth devices.", "Change color settings for your display and printer.", "Set the date, time and time zone for your computer.", "Choose the programs that Windows uses by default.", "View and update your hardware settings.", "Make your computer easier to see, hear, and use.", "Change settings for files and folders.", "Add, preview, or delete fonts.", "Change settings for game controllers.", "Change how Windows searches your computer.", "Change your Internet settings.", "Connect to iSCSI targets.", "Change your keyboard settings.", "Change your mouse settings.", "Check network status, change settings and set preferences for sharing files and printers.", "Change settings for offline files.", "Set up parental controls for any user.", "Change settings for pen and input devices.", "Set up people near you for collaboration.", "View and adjust your computer's performance.", "Change desktop background, colors, sounds and the screen saver.", "Change phone and modem settings.", "Choose power settings for your computer.", "View printers and printing settings.", "See problem reports and possible solutions.", "Uninstall or change programs on your computer.", "Change language, date, time and number formats.", "Add or change scanners and cameras.", "Check the security status of your computer.", "Change sound devices and system sounds.", "Change speech recognition settings.", "Synchronise files with other computers.", "View information about your computer.", "Change tablet and pen settings.", "Customize the taskbar and Start menu.", "Change text to speech settings.", "Change your account picture and settings.", "Open items in the 32-bit Control Panel.", "Learn about Windows features and start using them.", "Manage your digital identities.", "Help protect your computer against spyware.", "Help protect your computer with a firewall.", "Change settings for the Wayhorn Sidebar.", "Change settings for SideShow devices.", "Check for updates and install them." };
static int cp_vis[64], cp_nvis;
static void cp_filter(void) { cp_nvis = 0; for (int i = 0; i < N_CPAPPS; i++) if (!search[0] || strcasestr(cpapps[i].label, search)) cp_vis[cp_nvis++] = i; }
static cairo_surface_t *cp_pic(const char *name) {                   /* a picture of the Control Panel, the Longhorn build's own in its theme */
	static struct { char p[700]; cairo_surface_t *s; } c[160]; static int n;
	char rel[64], p[700]; snprintf(rel, sizeof rel, "controlpanel/%s.png", name); ui_asset(rel, p, sizeof p);
	for (int i = 0; i < n; i++) if (!strcmp(c[i].p, p)) return c[i].s;
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (n < 160) { snprintf(c[n].p, sizeof c[n].p, "%s", p); c[n++].s = s; }
	return s;
}
static void draw_cp_classic(cairo_t *cr, double top) {
	double W = G.w, H = G.h, x0 = 201, hy = top;
	cairo_save(cr); cairo_rectangle(cr, x0, hy, W - x0, H - hy); cairo_clip(cr);
	/* the Name / Category header, as in a list view */
	for (int c = 0; c < 2; c++) {
		double x = x0 + (c ? 80 : 0), w = c ? W - x0 - 80 : 80;
		cairo_pattern_t *g = cairo_pattern_create_linear(0, hy, 0, hy + 23);
		cairo_pattern_add_color_stop_rgb(g, 0, c == 0 ? 225 / 255.0 : 252 / 255.0, c == 0 ? 241 / 255.0 : 252 / 255.0, c == 0 ? 249 / 255.0 : 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, c == 0 ? 214 / 255.0 : 241 / 255.0, c == 0 ? 234 / 255.0 : 242 / 255.0, c == 0 ? 247 / 255.0 : 244 / 255.0);
		cairo_set_source(cr, g); cairo_rectangle(cr, x, hy, w, 22); cairo_fill(cr); cairo_pattern_destroy(g);
		ui_text(cr, ui_font, c ? "Category" : "Name", x + 6, hy + 3, 70, 0, 0, 0, 0, 1, false);
	}
	cairo_set_source_rgb(cr, 213 / 255.0, 213 / 255.0, 213 / 255.0); cairo_rectangle(cr, x0, hy + 22, W - x0, 1); cairo_fill(cr);
	int per = (int)((W - x0 - 4) / 75); if (per < 1) per = 1;
	double gy = hy + 24 - cp_scroll;
	cairo_rectangle(cr, x0, hy + 23, W - x0, H - hy - 23); cairo_clip(cr);
	cp_filter();
	for (int vi = 0; vi < cp_nvis; vi++) {
		int i = cp_vis[vi];
		double x = x0 + 2 + (vi % per) * 75, y = gy + 2 + (vi / per) * 98;
		struct rect r = { x, y, 75, 96 };
		if (cp_hot_app == i) ui_glass_hover(cr, x + 1, y, 73, 95, 3, 0);
		{ char nm[40]; snprintf(nm, sizeof nm, "c_%s", cpapps[i].icon); cairo_surface_t *ai = cp_pic(nm);
		  if (ai) { cairo_set_source_surface(cr, ai, x + 14, y + 8); cairo_paint(cr); } }
		/* two centred lines, the second cut with "..." */
		char a[100], b[100]; snprintf(a, sizeof a, "%s", cpapps[i].label); b[0] = 0;
		if (ui_text_width(ui_font, a) > 68) {
			int cut = -1; for (int k = (int)strlen(a) - 1; k > 0; k--) if (a[k] == ' ') { char t[100]; snprintf(t, sizeof t, "%.*s", k, a); if (ui_text_width(ui_font, t) <= 68) { cut = k; break; } }
			if (cut > 0) { snprintf(b, sizeof b, "%s", a + cut + 1); a[cut] = 0; }
			else { char t[100]; int k = (int)strlen(a); while (k > 1) { snprintf(t, sizeof t, "%.*s", k, a); if (ui_text_width(ui_font, t) <= 68) break; k--; } snprintf(b, sizeof b, "%s", a + k); a[k] = 0; }
		}
		ui_text(cr, ui_font, a, x + 2, y + 62, 72, 1, 0, 0, 0, 1, false);
		if (b[0]) ui_text(cr, ui_font, b, x + 2, y + 77, 72, 1, 0, 0, 0, 1, false);
		(void)r;
	}
	cairo_restore(cr);
}
static int cp_app_at(double x, double y) {
	double x0 = 201, top = TOP_H; int per = (int)((G.w - x0 - 4) / 75); if (per < 1) per = 1;
	if (x < x0 || y < top + 24) return -1;
	int c = (int)((x - x0 - 2) / 75), r = (int)((y - top - 24 - 2 + cp_scroll) / 98);
	if (c < 0 || c >= per || r < 0) return -1;
	int i = r * per + c; return i < cp_nvis ? cp_vis[i] : -1;
}
struct cphit { struct rect r; const char *cmd; bool is_title; int cat; };
static struct cphit cp_hits[64]; static int n_cp_hits, cp_hot_cat = -1, cp_hot_hit = -1; static struct rect cp_blocks[16];
static void cp_run(const char *cmd) { wc_activate(cmd); }
static void draw_cp_tip(cairo_t *cr) {                 /* Vista's yellow tooltip with the applet's description */
	static int last = -1; static long since;
	if (cp_hot_app != last) { last = cp_hot_app; since = now_ms(); }
	if (cp_hot_app < 0 || now_ms() - since < 500 || cp_hot_app >= (int)(sizeof cp_desc / sizeof *cp_desc)) return;
	const char *t = cp_desc[cp_hot_app]; char a[200], b[200]; snprintf(a, sizeof a, "%s", t); b[0] = 0;
	if (ui_text_width(ui_font, a) > 280) for (int k = (int)strlen(a) - 1; k > 0; k--) if (a[k] == ' ') { char q[200]; snprintf(q, sizeof q, "%.*s", k, a); if (ui_text_width(ui_font, q) <= 280) { snprintf(b, sizeof b, "%s", a + k + 1); a[k] = 0; break; } }
	double w = fmin(300, ui_text_width(ui_font, a) + 16) + 2, h = b[0] ? 40 : 24, x = fmin(px + 12, G.w - w - 4), y = py + 20;
	cairo_set_source_rgba(cr, 0, 0, 0, 0.2); cairo_rectangle(cr, x + 2, y + 2, w, h); cairo_fill(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h); cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, 228 / 255.0, 229 / 255.0, 240 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, 118 / 255.0, 118 / 255.0, 118 / 255.0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_stroke(cr);
	ui_text(cr, ui_font, a, x + 8, y + 4, w, 0, 0, 0, 0, 1, false); if (b[0]) ui_text(cr, ui_font, b, x + 8, y + 19, w, 0, 0, 0, 0, 1, false);
}
/* "Pick a category", the page of the builds 4029, 4053 and 4074 (VM): ten icons with their names, black on white, and the
 * switch to the classic view at the left. "Filter by" is the header's search. */
static bool cp_lh(void) { return nav_light() && !ui_classic(); }
static void draw_cp_lh(cairo_t *cr, double top) {
	static const struct { const char *icon, *t, *cmd; } c[10] = {
		{ "app", "Appearance and Themes", "wayhorn-personalize" }, { "hw", "Hardware and Devices", "wayhorn-explorer --devices" },
		{ "net", "Network and Internet Connections", "wayhorn-network" }, { "user", "User Accounts", "wayhorn-explorer --users" },
		{ "prog", "Add or Remove Programs", "wayhorn-explorer --programs" }, { "clock", "Date, Time, Language, and Regional Options", "wayhorn-explorer --datetime" },
		{ "sound", "Sounds, Speech, and Audio Devices", "wayhorn-mixer" }, { "ease", "Accessibility Options", "wayhorn-personalize --page ease" },
		{ "sys", "Performance and Maintenance", "@system" }, { "more", "Other Control Panel Options", "wayhorn-explorer --settings" } };
	bool plex = ui_longhorn() == UI_LH_PLEX, cls = cp_classic || search[0], hot = px >= 0 && px < 196 && py >= top + 8 && py < top + 52;
	const char *big = plex ? "Tahoma 11" : "Tahoma 8"; double tx = plex ? 48 : 44;
	cairo_surface_t *sw = cp_pic("classicview"); if (!sw) sw = cp_pic("c_admin");
	if (sw) { cairo_save(cr); cairo_translate(cr, 8, top + 13); cairo_scale(cr, 32.0 / cairo_image_surface_get_width(sw), 32.0 / cairo_image_surface_get_width(sw)); ui_paint_best(cr, sw, 1); cairo_restore(cr); }
	const char *l1 = plex ? "Switch to" : cls ? "Switch to Category View" : "Switch to Classic View", *l2 = plex ? (cls ? "Category View" : "Classic View") : "";
	ui_text(cr, big, l1, tx, top + (plex ? 11 : 22), 150, 0, 0, 0, 0, 1, false); if (*l2) ui_text(cr, big, l2, tx, top + 29, 150, 0, 0, 0, 0, 1, false);
	if (hot) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, tx, top + (plex ? 46 : 36), ui_text_width(big, *l2 ? l2 : l1), 1); cairo_fill(cr); }
	if (cls) { draw_cp_classic(cr, top); draw_cp_tip(cr); return; }
	double y0 = top + (plex ? 62 : 32), step = plex ? 56 : 52, colw = fmin(320, fmax(238, (G.w - 200) / 2.0));
	ui_text(cr, plex ? "Tahoma 18" : "Tahoma 10", "Pick a category", plex ? 188 : 198, top + (plex ? 14 : 8), 300, 0, 0, 0, 0, 1, false);
	for (int i = 0; i < 10; i++) {
		double x = 200 + (i & 1) * colw, y = y0 + (i / 2) * step; cairo_surface_t *ic = cp_pic(c[i].icon);
		if (ic) { cairo_set_source_surface(cr, ic, x, y); cairo_paint(cr); }
		int w = ui_text_width("Tahoma 8", c[i].t); struct rect r = { x, y, fmin(58 + w, colw - 4), 48 };
		ui_text(cr, "Tahoma 8", c[i].t, x + 56, y + 17, colw - 60, 0, 0, 0, 0, 1, false);
		if (inr(r, px, py)) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, x + 56, y + 30, fmin(w, colw - 60), 1); cairo_fill(cr); }
		if (n_cp_hits < 62) cp_hits[n_cp_hits++] = (struct cphit){ r, c[i].cmd, true, i };
	}
}
static void draw_controlpanel(cairo_t *cr) {
	double W = G.w, H = G.h, top = TOP_H;
	n_cp_hits = 0;
	set_page(cr); cairo_paint(cr);
	if (cp_lh()) { draw_cp_lh(cr, top); draw_top(cr); return; }
	draw_nav_panel(cr, top, H);
	bool xc = ui_classic();
	if (!xc && ui_dark()) ui_text(cr, ui_font_bold, "\u2022", 14, top + (cp_classic ? 37 : 15), 12, 0, 1, 1, 1, 1, false);   /* as text: the dark page would swallow a white drawing */
	else if (!xc) { set_page(cr); cairo_new_path(cr); cairo_arc(cr, 17, top + (cp_classic ? 46 : 24), 2.5, 0, 2 * M_PI); cairo_fill(cr); }
	if (xc) {                                                        /* classic (the VM): navy, the current view in bold, no bullet */
		ui_text(cr, cp_classic ? ui_font : ui_font_bold, "Control Panel Home", 30, top + 15, 165, 0, 0, 0, 0.5, 1, false);
		ui_text(cr, cp_classic ? ui_font_bold : ui_font, "Classic View", 30, top + 38, 165, 0, 0, 0, 0.5, 1, false);
	} else {
	{ struct rect r = { 28, top + 13, 165, 20 }; bool hot = inr(r, px, py); ui_text(cr, ui_font, "Control Panel Home", 30, top + 15, 165, 0, NAVLB(hot), 1, false); }
	{ struct rect r = { 28, top + 36, 160, 20 }; bool hot = inr(r, px, py); ui_text(cr, ui_font, "Classic View", 30, top + 38, 165, 0, NAVLB(hot), 1, false); }
	}
	if (cp_classic || search[0]) { draw_cp_classic(cr, top); draw_cp_tip(cr); draw_top(cr); return; }
	/* the categories, two columns */
	cairo_save(cr); cairo_rectangle(cr, 200, top, W - 200, H - top); cairo_clip(cr);
	double colw = 281, x0 = 214;
	int ncol = W - 200 >= 480 ? 2 : 1;
	double ys[2] = { top + 14, top + 14 };
	static const int colof[N_CPCATS] = { 0, 0, 0, 0, 0, 1, 1, 1, 1, 1 };
	for (int ci = 0; ci < N_CPCATS; ci++) {
		const struct cpcat *c = &cpcats[ci];
		int col = ncol == 2 ? colof[ci] : 0;
		double x = x0 + col * colw, y = ys[ncol == 2 ? col : 0];
		int nl = 0; while (nl < 4 && c->links[nl].text) nl++;
		double extra = 0;                                                      /* wrapped title and links make the block taller */
		if (ui_text_width("Segoe UI 11", c->title) > 200 && strchr(c->title, ' ')) extra += 19;
		for (int li = 0; li < nl; li++) { double av = 205 - (c->links[li].shield ? 16 : 0); if (ui_text_width(ui_font, c->links[li].text) > av && strchr(c->links[li].text, ' ')) extra += 15; }
		double h = 22 + nl * 17 + extra + 6;
		bool hot = cp_hot_cat == ci;
		cp_blocks[ci] = (struct rect){ x - 6, y - 6, colw - 12, fmax(h, 52) + 8 };
		if (hot) ui_glass_hover(cr, x - 6, y - 6, colw - 12, fmax(h, 52) + 8, 4, 0);
		cairo_surface_t *ic = ({ char nm[32]; snprintf(nm, sizeof nm, "controlpanel/%s", c->icon); (void)nm; (cairo_surface_t *)NULL; });
		(void)ic;
		{ cairo_surface_t *ci2 = cp_pic(c->icon); if (ci2) { cairo_set_source_surface(cr, ci2, x, y - 2); cairo_paint(cr); } }
		struct rect tr = { x + 59, y - 3, 200, 20 };
		double tl = 0;
		{ char a[120], b[120]; snprintf(a, sizeof a, "%s", c->title); b[0] = 0;
		  if (ui_text_width("Segoe UI 11", a) > 200) for (int k = (int)strlen(a) - 1; k > 0; k--) if (a[k] == ' ') { char t[120]; snprintf(t, sizeof t, "%.*s", k, a); if (ui_text_width("Segoe UI 11", t) <= 200) { snprintf(b, sizeof b, "%s", a + k + 1); a[k] = 0; break; } }
		  if (xc) ui_text(cr, ui_font_bold, c->title, x + 59, y + 1, 230, 0, 0, 0, 0.5, 1, false);   /* classic: one bold navy line */
		  else {
		  ui_text(cr, "Segoe UI 11", a, x + 59, y - 2, 210, 0, 0, 110 / 255.0, 18 / 255.0, 1, false);
		  if (b[0]) { ui_text(cr, "Segoe UI 11", b, x + 59, y + 17, 210, 0, 0, 110 / 255.0, 18 / 255.0, 1, false); tl = 19; tr.h = 40; } } }
		if (n_cp_hits < 62) cp_hits[n_cp_hits++] = (struct cphit){ tr, c->cmd, true, ci };
		double ly = y + 22 + tl;
		for (int li = 0; li < nl; li++) {
			const struct cplink *l = &c->links[li];
			double lx = x + 59 + (l->shield ? 16 : 0);
			if (l->shield) draw_icon(cr, "shield", 16, x + 59, ly - 1);
			int lw = ui_text_width(ui_font, l->text);
			double avail = 205 - (l->shield ? 16 : 0);
			struct rect lr = { lx, ly, fmin(lw, avail), 16 };
			bool lhot = inr(lr, px, py);
			if (lw > avail) {                                                      /* wrap onto a second line, as Vista does */
				char a[160], b[160]; snprintf(a, sizeof a, "%s", l->text); b[0] = 0;
				for (int k = (int)strlen(a) - 1; k > 0; k--) if (a[k] == ' ') { char t[160]; snprintf(t, sizeof t, "%.*s", k, a); if (ui_text_width(ui_font, t) <= avail) { snprintf(b, sizeof b, "%s", a + k + 1); a[k] = 0; break; } }
				ui_text(cr, ui_font, a, lx, ly, avail + 4, 0, LNK1, 1, false); ui_text(cr, ui_font, b, lx, ly + 15, avail + 4, 0, LNK1, 1, false);
				lr.h = 31; ly += 15;
			} else ui_text(cr, ui_font, l->text, lx, ly, avail + 4, 0, LNK1, 1, false);
			if (lhot) { cairo_set_source_rgb(cr, LNK1); cairo_rectangle(cr, lx, ly + 15, fmin(lw, avail), 1); cairo_fill(cr); }
			if (n_cp_hits < 62) cp_hits[n_cp_hits++] = (struct cphit){ lr, l->cmd, false, ci };
			ly += 17;
		}
		ys[ncol == 2 ? col : 0] = ly + (nl ? 21 : 24);
	}
	cairo_restore(cr);
	draw_top(cr);
}

/* ---- Date and Time (timedate.cpl, laid out from the VM): the clock, the date, the time zone and the daylight saving note ---- */
#define DT_W 444
#define DT_H 428
static bool dt_dirty;                                               /* the Additional Clocks tab has changes (shell/dtcpl.c) */
static void draw_dt_clocks(cairo_t *cr); static void draw_dt_inet(cairo_t *cr);
static void draw_dtset(cairo_t *cr); static void draw_tzset(cairo_t *cr); static void draw_inetset(cairo_t *cr);
static int dt_tab; static struct rect dt_tabr[3], dt_ok, dt_cancel, dt_apply, dt_chg, dt_tz, dt_link; static bool dt_remind = true;
static struct svgfile dt_svg; static bool dt_have, dt_svg_tried;
static void dt_dst_text(char *out, size_t n) {
	time_t now = time(NULL); struct tm a; localtime_r(&now, &a);
	time_t t = now;
	for (int d = 0; d < 400; d++) {                                       /* the first day on which daylight saving changes, then the hour */
		struct tm b; time_t tt = now + (time_t)(d + 1) * 86400; localtime_r(&tt, &b);
		if (b.tm_isdst != a.tm_isdst) {
			for (time_t h = tt - 86400; h <= tt; h += 3600) { struct tm c; localtime_r(&h, &c); if (c.tm_isdst != a.tm_isdst) { t = h; break; } }
			struct tm c; localtime_r(&t, &c); char when[96]; if (c.tm_isdst > 0 && c.tm_hour > 0) c.tm_hour--;                 /* the wall clock jumps from this hour */
			strftime(when, sizeof when, "%A %d %B %Y at %-H.00", &c);
			snprintf(out, n, "Daylight Saving Time %s on %s. The clock is set to go %s 1 hour at this time.", c.tm_isdst > 0 ? "begins" : "ends", when, c.tm_isdst > 0 ? "forward" : "back");
			return;
		}
	}
	snprintf(out, n, "This time zone does not use Daylight Saving Time.");
}
static void draw_datetime(cairo_t *cr) {
	if (!dt_svg_tried) { dt_svg_tried = true; dt_have = svg_open(&dt_svg, "clock/clock.svg"); }
	ui_set_face(cr); cairo_paint(cr);
	time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
	/* tabs and the page */
	static const char *tn[3] = { "Date and Time", "Additional Clocks", "Internet Time" };
	double tx = 6;
	for (int i = 0; i < 3; i++) {
		int tw = ui_text_width(ui_font, tn[i]) + 14; bool act = i == dt_tab;
		dt_tabr[i] = (struct rect){ tx, act ? 8 : 10, tw, act ? 21 : 19 };
		if (act) { set_page(cr); cairo_rectangle(cr, tx + 0.5, 8.5, tw - 1, 21); cairo_fill_preserve(cr); }
		else { cairo_pattern_t *g = cairo_pattern_create_linear(0, 10, 0, 29); cairo_pattern_add_color_stop_rgb(g, 0, 244 / 255.0, 244 / 255.0, 244 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 222 / 255.0, 222 / 255.0, 222 / 255.0); cairo_rectangle(cr, tx + 0.5, 10.5, tw - 1, 19); cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); }
		cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		ui_text(cr, ui_font, tn[i], tx + 7, act ? 11 : 13, tw - 10, 0, 0, 0, 0, 1, false);
		tx += tw;
	}
	set_page(cr); cairo_rectangle(cr, 6.5, 29.5, DT_W - 13, 359); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_stroke(cr);
	set_page(cr); cairo_rectangle(cr, dt_tabr[dt_tab].x + 1, 29, dt_tabr[dt_tab].w - 2, 2); cairo_fill(cr);
	if (dt_tab == 0) {
		ui_analog_clock(cr, &dt_svg, dt_have, 85, 113, 124, &tm);
		char b[128];
		ui_text(cr, ui_font, "Date:", 170, 75, 200, 0, 0, 0, 0, 1, false);
		strftime(b, sizeof b, "%A %d %B %Y", &tm); ui_text(cr, ui_font, b, 171, 94, 260, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "Time:", 170, 131, 200, 0, 0, 0, 0, 1, false);
		strftime(b, sizeof b, "%H.%M.%S", &tm); ui_text(cr, ui_font, b, 171, 150, 200, 0, 0, 0, 0, 1, false);
		dt_chg = (struct rect){ 256, 167, 165, 21 };
		{ bool hot = inr(dt_chg, px, py); ui_button_frame(cr, dt_chg.x, dt_chg.y, dt_chg.w, dt_chg.h, ui_button_state(true, hot, hot && mouse_down, false)); }
		draw_icon(cr, "shield", 16, dt_chg.x + 12, dt_chg.y + 2); ui_text_mn(cr, ui_font, "Change &date and time...", dt_chg.x + 14, dt_chg.y + 2, dt_chg.w - 14, 1, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "Time zone", 27, 203, 80, 0, 0, 0, 0, 1, false);
		cairo_set_source_rgb(cr, 0.80, 0.80, 0.82); cairo_rectangle(cr, 27 + ui_text_width(ui_font, "Time zone") + 8, 211, DT_W - 40 - 27 - ui_text_width(ui_font, "Time zone") - 8, 1); cairo_fill(cr);
		char zone[96] = "UTC"; { char lnk[PATH_MAX]; ssize_t n = readlink("/etc/localtime", lnk, sizeof lnk - 1); if (n > 0) { lnk[n] = 0; char *z = strstr(lnk, "zoneinfo/"); if (z) snprintf(zone, sizeof zone, "%s", z + 9); } }
		long off = tm.tm_gmtoff; char sign = off < 0 ? '-' : '+'; off = labs(off);
		snprintf(b, sizeof b, "(GMT%c%02ld:%02ld) %s", sign, off / 3600, (off % 3600) / 60, zone);
		ui_text(cr, ui_font, b, 27, 229, 400, 0, 0, 0, 0, 1, false);
		dt_tz = (struct rect){ 256, 251, 165, 21 };
		{ bool hot = inr(dt_tz, px, py); ui_button_frame(cr, dt_tz.x, dt_tz.y, dt_tz.w, dt_tz.h, ui_button_state(true, hot, hot && mouse_down, false)); }
		ui_text_mn(cr, ui_font, "Change time &zone...", dt_tz.x, dt_tz.y + 2, dt_tz.w, 1, 0, 0, 0, 1, false);
		char dst[300]; dt_dst_text(dst, sizeof dst);
		{ char l1[300], l2[300]; snprintf(l1, sizeof l1, "%s", dst); l2[0] = 0;
		  if (ui_text_width(ui_font, l1) > 395) for (int k = (int)strlen(l1) - 1; k > 0; k--) if (l1[k] == ' ') { char t[300]; snprintf(t, sizeof t, "%.*s", k, l1); if (ui_text_width(ui_font, t) <= 395) { snprintf(l2, sizeof l2, "%s", l1 + k + 1); l1[k] = 0; break; } }
		  ui_text(cr, ui_font, l1, 27, 292, 410, 0, 0, 0, 0, 1, false); if (l2[0]) ui_text(cr, ui_font, l2, 27, 307, 410, 0, 0, 0, 0, 1, false); }
		ui_checkbox(cr, 27, 340, dt_remind, true, false, false); ui_text(cr, ui_font, "Remind me one week before this change occurs", 46, 338, 380, 0, 0, 0, 0, 1, false);
		dt_link = (struct rect){ 27, 364, 200, 16 };
		int lw = ui_text_width(ui_font, "How do I set the clock and time zone?"); bool hot = inr(dt_link, px, py);
		ui_text(cr, ui_font, "How do I set the clock and time zone?", 27, 364, 300, 0, 0, hot ? 0.3 : 0.0, 0.8, 1, false);
		if (hot) { cairo_set_source_rgb(cr, 0, 0.33, 0.8); cairo_rectangle(cr, 27, 380, lw, 1); cairo_fill(cr); }
	} else {
		if (dt_tab == 1) draw_dt_clocks(cr); else draw_dt_inet(cr);
	}
	struct rect *bt[3] = { &dt_ok, &dt_cancel, &dt_apply }; static const char *bn[3] = { "OK", "Cancel", "Apply" };
	for (int i = 0; i < 3; i++) { bool en = i < 2 || dt_dirty; *bt[i] = (struct rect){ 205 + i * 80 + (i == 2 ? 1 : 0), 397, 72, 21 }; bool hot = inr(*bt[i], px, py) && en;
		ui_button_frame(cr, bt[i]->x, bt[i]->y, bt[i]->w, bt[i]->h, ui_button_state(en, hot, hot && mouse_down, i == 0));
		ui_text_mn(cr, ui_font, bn[i], bt[i]->x, bt[i]->y + 3, bt[i]->w, 1, en ? 0 : 0.55, en ? 0 : 0.55, en ? 0 : 0.55, 1, false); }
}

static void draw_nav_panel(cairo_t *cr, double top, double H) {
	if (ui_classic()) { set_page(cr); cairo_rectangle(cr, 0, top, 200, H - top); cairo_fill(cr); return; }
	int lh = ui_longhorn();
	if (lh) {                                                        /* the builds': Beta 1's navy one (VM), the light task pane of the others */
		cairo_pattern_t *p = cairo_pattern_create_linear(0, top, 0, H);
		if (lh == UI_LH_BETA1) {
			cairo_pattern_add_color_stop_rgb(p, 0, 40 / 255.0, 36 / 255.0, 80 / 255.0); cairo_pattern_add_color_stop_rgb(p, 0.5, 32 / 255.0, 76 / 255.0, 148 / 255.0); cairo_pattern_add_color_stop_rgb(p, 1, 40 / 255.0, 40 / 255.0, 88 / 255.0);
		} else {
			double g1[3] = { 0.77, 0.78, 0.83 }, g2[3] = { 0.69, 0.70, 0.78 }; ui_vstyle_color("taskpane.grad1", g1); ui_vstyle_color("taskpane.grad2", g2);
			cairo_pattern_add_color_stop_rgb(p, 0, g1[0], g1[1], g1[2]); cairo_pattern_add_color_stop_rgb(p, 1, g2[0], g2[1], g2[2]);
		}
		cairo_set_source(cr, p); cairo_rectangle(cr, 0, top, 200, H - top); cairo_fill(cr); cairo_pattern_destroy(p); return;
	}
	cairo_surface_t *np = ui_dark() ? NULL : ui_vstyle_part("glass/navpane", NULL, NULL);
	if (np) {                                                        /* a Vista theme's own pane (ControlPanel, NAVIGATIONPANE), stretched */
		cairo_save(cr); cairo_rectangle(cr, 0, top, 200, H - top); cairo_clip(cr); cairo_translate(cr, 0, top); cairo_scale(cr, 200.0 / cairo_image_surface_get_width(np), (H - top) / cairo_image_surface_get_height(np));
		cairo_set_source_surface(cr, np, 0, 0); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); cairo_paint(cr); cairo_restore(cr); return;
	}
	cairo_pattern_t *g = cairo_pattern_create_linear(0, top, 0, H);
	cairo_pattern_add_color_stop_rgb(g, 0, 65 / 255.0, 111 / 255.0, 166 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 108 / 255.0, 183 / 255.0, 114 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, top, 200, H - top); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_surface_t *wm = icon("navmark", 0);
	if (wm) { cairo_save(cr); cairo_rectangle(cr, 0, top, 200, H - top); cairo_clip(cr); cairo_set_source_surface(cr, wm, 0, H - cairo_image_surface_get_height(wm)); cairo_paint(cr); cairo_restore(cr); }
	if (ui_dark()) { cairo_set_source_rgba(cr, 0, 0, 0, 0.58); cairo_rectangle(cr, 0, top, 200, H - top); cairo_fill(cr); }   /* dark: the blue-green dimmed under a veil */
}
/* ---- Power Options (powercfg.cpl): the three plans; the active one is read from the CPU governor ---- */
static int pw_gov(void) {
	char g[64] = ""; FILE *f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", "r"); if (f) { if (fgets(g, sizeof g, f)) g[strcspn(g, "\n")] = 0; fclose(f); }
	return !strcmp(g, "powersave") ? 1 : !strcmp(g, "performance") ? 2 : 0;
}
static void pw_set(int plan) {
	static const char *const gov[3] = { "schedutil", "powersave", "performance" };
	for (int c = 0; c < 256; c++) { char p[128]; snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_governor", c); FILE *f = fopen(p, "w"); if (!f) { if (c == 0) return; break; } fputs(plan == 0 && pw_gov() == 0 ? "ondemand" : gov[plan], f); fclose(f); }
}
static struct rect pw_radio[3];
static void draw_dots(cairo_t *cr, double x, double y, int n, bool blue) {
	for (int i = 0; i < n; i++) {
		cairo_pattern_t *g = cairo_pattern_create_radial(x + i * 9 - 1, y - 1.5, 0.5, x + i * 9, y, 4.2);
		if (blue) { cairo_pattern_add_color_stop_rgb(g, 0, 0.75, 0.88, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.20, 0.45, 0.88); } else { cairo_pattern_add_color_stop_rgb(g, 0, 0.85, 0.75, 0.95); cairo_pattern_add_color_stop_rgb(g, 1, 0.55, 0.30, 0.75); }
		cairo_set_source(cr, g); cairo_new_path(cr); cairo_arc(cr, x + i * 9, y, 4, 0, 2 * M_PI); cairo_fill(cr); cairo_pattern_destroy(g);
	}
}
static void draw_nav_panel(cairo_t *cr, double top, double H);
static cairo_surface_t *cd_png(const char *n);
static void draw_power(cairo_t *cr) {
	if (pw_page_now() != 0) { draw_pw_page(cr); return; }
	{ static bool loaded; if (!loaded) { loaded = true; pw_load(); } }
	double top = TOP_H, H = G.h;
	set_page(cr); cairo_paint(cr);
	draw_nav_panel(cr, top, H);
	ui_text(cr, ui_font, "Choose what the power", 28, top + 14, 170, 0, NAVL, 1, false); ui_text(cr, ui_font, "buttons do", 28, top + 29, 170, 0, NAVL, 1, false);
	ui_text(cr, ui_font, "Create a power plan", 28, top + 54, 170, 0, NAVL, 1, false);
	{ cairo_surface_t *pi = cd_png("pw_display"); if (pi) { cairo_set_source_surface(cr, pi, 10, top + 80); cairo_paint(cr); } }
	ui_text(cr, ui_font, "Choose when to turn off the", 28, top + 79, 170, 0, NAVL, 1, false); ui_text(cr, ui_font, "display", 28, top + 94, 170, 0, NAVL, 1, false);
	ui_text(cr, ui_font, "See also", 29, H - 83, 150, 0, NAVH, 1, false);
	{ struct rect r = { 28, H - 62, 160, 18 }; bool hot = inr(r, px, py); ui_text(cr, ui_font, "Personalization", 29, H - 58, 165, 0, NAVLH(hot), 1, false); }
	ui_text(cr, ui_font, "User Accounts", 29, H - 33, 165, 0, NAVL, 1, false);
	ui_text(cr, "Segoe UI 12", "Select a power plan", 223, top + 18, 500, 0, LNK2, 1, false);
	ui_text(cr, ui_font, "Power plans can help you maximize your computer's performance or conserve energy. Make a plan", 223, top + 46, 640, 0, 0, 0, 0, 1, false);
	{ const char *l2 = "active by selecting it, or choose a plan and customize it by changing its power settings. "; ui_text(cr, ui_font, l2, 223, top + 61, 640, 0, 0, 0, 0, 1, false); double lx = 223 + ui_text_width(ui_font, l2);
	  ui_text(cr, ui_font, "Tell me more", lx, top + 61, 120, 0, 0, 0.1, 0.5, 1, false); ui_text(cr, ui_font, "about power plans", 223, top + 76, 200, 0, 0, 0.1, 0.5, 1, false);
	  cairo_set_source_rgb(cr, 0, 0.3, 0.7); cairo_rectangle(cr, lx, top + 75, ui_text_width(ui_font, "Tell me more"), 1); cairo_rectangle(cr, 223, top + 90, ui_text_width(ui_font, "about power plans"), 1); cairo_fill(cr); }
	ui_text(cr, ui_font, "Preferred plans", 225, top + 105, 150, 0, 0, 0, 0, 1, false);
	cairo_set_source_rgb(cr, 0.80, 0.80, 0.82); cairo_rectangle(cr, 225 + ui_text_width(ui_font, "Preferred plans") + 8, top + 113, 780 - 225 - ui_text_width(ui_font, "Preferred plans") - 30, 1); cairo_fill(cr);
	static const int es[3] = { 3, 6, 2 }, pf[3] = { 3, 2, 6 };
	int act = pw_active_plan();
	for (int k = 0; k < pw_plan_count(); k++) {                     /* Vista's three plans, then the ones you created */
		int i = k, b = pw_plan_base(k); double y = top + 132 + k * 50;
		ui_radio(cr, 238, y, act == i, true, false, false);
		ui_text(cr, ui_font, pw_plan_name(i), 256, y - 2, 200, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "Change plan settings", 256, y + 15, 200, 0, LNK1, 1, false);
		ui_text(cr, ui_font, "Energy savings:", 478, y - 2, 120, 2, 0, 0, 0, 1, false); draw_dots(cr, 612, y + 7, es[b], true);
		ui_text(cr, ui_font, "Performance:", 478, y + 13, 120, 2, 0, 0, 0, 1, false); draw_dots(cr, 612, y + 22, pf[b], false);
	}
	draw_top(cr);
}

/* ---- Programs and Features (appwiz.cpl): the packages Portage has installed, read from /var/db/pkg ---- */
struct pkg { char name[96], ver[40], cat[48], atom[160]; time_t when; long long size; };
static struct pkg *pkgs; static int n_pkgs, pkg_sel = -1, pkg_hot = -1, pkg_sort = 0; static bool pkg_asc = true; static double pkg_scroll;
static const double pf_cw[5] = { 215, 105, 85, 70, 104 };
static int cmp_pkg(const void *a, const void *b) {
	const struct pkg *x = a, *y = b; int r = 0;
	switch (pkg_sort) { case 1: r = strcasecmp(x->cat, y->cat); break; case 2: r = (x->when > y->when) - (x->when < y->when); break; case 3: r = (x->size > y->size) - (x->size < y->size); break; case 4: r = strcmp(x->ver, y->ver); break; }
	if (!r) r = strcasecmp(x->name, y->name);
	return pkg_asc ? r : -r;
}
static void pf_load(void) {
	DIR *dc = opendir("/var/db/pkg"); struct dirent *ec; int cap = 256; pkgs = calloc(cap, sizeof *pkgs);
	while (dc && (ec = readdir(dc))) {
		if (ec->d_name[0] == '.') continue;
		char cp[PATH_MAX]; snprintf(cp, sizeof cp, "/var/db/pkg/%s", ec->d_name); DIR *dp = opendir(cp); struct dirent *ep;
		while (dp && (ep = readdir(dp))) {
			if (ep->d_name[0] == '.') continue;
			if (n_pkgs == cap) { cap *= 2; pkgs = realloc(pkgs, cap * sizeof *pkgs); }
			struct pkg *k = &pkgs[n_pkgs++]; memset(k, 0, sizeof *k);
			snprintf(k->cat, sizeof k->cat, "%s", ec->d_name); snprintf(k->atom, sizeof k->atom, "%s/%s", ec->d_name, ep->d_name);
			const char *d = ep->d_name; int cut = -1; for (int i = 1; d[i]; i++) if (d[i - 1] == '-' && isdigit((unsigned char)d[i])) cut = i - 1;
			if (cut > 0) { snprintf(k->name, sizeof k->name, "%.*s", cut, d); snprintf(k->ver, sizeof k->ver, "%s", d + cut + 1); } else snprintf(k->name, sizeof k->name, "%s", d);
			char fp[PATH_MAX + 64]; snprintf(fp, sizeof fp, "%s/%s/BUILD_TIME", cp, d); FILE *f = fopen(fp, "r"); if (f) { long long t = 0; if (fscanf(f, "%lld", &t) == 1) k->when = t; fclose(f); }
			snprintf(fp, sizeof fp, "%s/%s/SIZE", cp, d); f = fopen(fp, "r"); if (f) { if (fscanf(f, "%lld", &k->size) != 1) k->size = 0; fclose(f); }
		}
		if (dp) closedir(dp);
	}
	if (dc) closedir(dc);
	qsort(pkgs, n_pkgs, sizeof *pkgs, cmp_pkg);
}
static void draw_nav_panel(cairo_t *cr, double top, double H);
static void draw_pf(cairo_t *cr) {
	double top = TOP_H, W = G.w, H = G.h;
	set_page(cr); cairo_paint(cr);
	draw_nav_panel(cr, top, H);
	ui_text(cr, ui_font, "Tasks", 28, top + 14, 150, 0, NAVH, 1, false);
	static const char *t1[5] = { "View installed updates", "Get new programs online at", "Windows Marketplace", "View purchased software", "(digital locker)" };
	double ty[5] = { 40, 66, 81, 107, 122 }; for (int i = 0; i < 5; i++) ui_text(cr, ui_font, t1[i], 28, top + ty[i], 170, 0, NAVL, 1, false);
	if (pkg_sel >= 0) { struct rect r = { 28, top + 150, 170, 18 }; bool hot = inr(r, px, py); ui_text(cr, ui_font, "Uninstall the selected program", 28, top + 150, 172, 0, NAVLH(hot), 1, false); }
	ui_text(cr, "Segoe UI 12", "Uninstall or change a program", 223, top + 20, 500, 0, LNK2, 1, false);
	ui_text(cr, ui_font, "To uninstall a program, select it from the list and then click \"Uninstall\".", 223, top + 54, 540, 0, 0, 0, 0, 1, false);
	/* the toolbar band */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, top + 86, 0, top + 112);
	cairo_pattern_add_color_stop_rgb(g, 0, 232 / 255.0, 236 / 255.0, 245 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 214 / 255.0, 220 / 255.0, 236 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 200, top + 86, W - 200, 26); cairo_fill(cr); cairo_pattern_destroy(g);
	{ struct rect bo = { 210, top + 88, 76, 22 }, bv = { 290, top + 88, 62, 22 }, bu = { 360, top + 88, 80, 22 };
	  if (inr(bo, px, py)) ui_glass_hover(cr, bo.x, bo.y, bo.w, bo.h, 3, 0); if (inr(bv, px, py)) ui_glass_hover(cr, bv.x, bv.y, bv.w, bv.h, 3, 0); if (pkg_sel >= 0 && inr(bu, px, py)) ui_glass_hover(cr, bu.x, bu.y, bu.w, bu.h, 3, 0);
	  ui_text(cr, ui_font, "Organize", 220, top + 92, 60, 0, 0.25, 0.25, 0.3, 1, false); ui_text(cr, ui_font, "Views", 300, top + 92, 50, 0, 0.25, 0.25, 0.3, 1, false);
	  if (pkg_sel >= 0) ui_text(cr, ui_font, "Uninstall", 370, top + 92, 70, 0, 0.1, 0.2, 0.5, 1, false); }
	/* header */
	double hy = top + 112, x = 200; static const char *cn[5] = { "Name", "Category", "Installed On", "Size", "Version" };
	for (int c = 0; c < 5; c++) {
		double w = c == 4 ? W - x : pf_cw[c]; bool sorted = c == pkg_sort;
		cairo_pattern_t *hg = cairo_pattern_create_linear(0, hy, 0, hy + 22);
		if (sorted) { cairo_pattern_add_color_stop_rgb(hg, 0, 225 / 255.0, 241 / 255.0, 249 / 255.0); cairo_pattern_add_color_stop_rgb(hg, 1, 214 / 255.0, 234 / 255.0, 247 / 255.0); } else { cairo_pattern_add_color_stop_rgb(hg, 0, 252 / 255.0, 252 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(hg, 1, 241 / 255.0, 242 / 255.0, 244 / 255.0); }
		cairo_set_source(cr, hg); cairo_rectangle(cr, x, hy, w, 22); cairo_fill(cr); cairo_pattern_destroy(hg);
		cairo_set_source_rgb(cr, 229 / 255.0, 229 / 255.0, 229 / 255.0); cairo_rectangle(cr, x + w - 1, hy + 2, 1, 18); cairo_fill(cr);
		ui_text(cr, ui_font, cn[c], x + 6, hy + 3, w - 10, 0, 0, 0, 0, 1, false); x += w;
	}
	cairo_save(cr); cairo_rectangle(cr, 200, hy + 22, W - 200, H - hy - 22); cairo_clip(cr);
	double ry = hy + 23 - pkg_scroll;
	for (int i = 0; i < n_pkgs; i++, ry += 20) {
		if (ry + 20 < hy + 22 || ry > H) continue;
		if (i == pkg_sel || i == pkg_hot) ui_glass_hover(cr, 202, ry, W - 204, 20, 3, i == pkg_sel ? 1 : 0);
		struct pkg *k = &pkgs[i]; char b[64]; struct tm tm; double cx = 200;
		ui_text(cr, ui_font, k->name, cx + 8, ry + 2, pf_cw[0] - 12, 0, 0, 0, 0, 1, false); cx += pf_cw[0];
		ui_text(cr, ui_font, k->cat, cx + 6, ry + 2, pf_cw[1] - 10, 0, 0.2, 0.2, 0.2, 1, false); cx += pf_cw[1];
		localtime_r(&k->when, &tm); strftime(b, sizeof b, "%d/%m/%Y", &tm); ui_text(cr, ui_font, b, cx + 6, ry + 2, pf_cw[2] - 10, 0, 0.2, 0.2, 0.2, 1, false); cx += pf_cw[2];
		fmt3((double)k->size, b, sizeof b); ui_text(cr, ui_font, b, cx + 2, ry + 2, pf_cw[3] - 8, 2, 0.2, 0.2, 0.2, 1, false); cx += pf_cw[3];
		ui_text(cr, ui_font, k->ver, cx + 8, ry + 2, pf_cw[4] - 8, 0, 0.2, 0.2, 0.2, 1, false);
	}
	cairo_restore(cr);
	draw_top(cr);
}
static void pf_load_again(void) { free(pkgs); pkgs = NULL; n_pkgs = 0; pkg_sel = -1; pf_load(); }
static int pf_row_at(double x, double y) { double hy = TOP_H + 112; if (x < 200 || y < hy + 23) return -1; int i = (int)((y - hy - 23 + pkg_scroll) / 20); return i >= 0 && i < n_pkgs ? i : -1; }

/* ---- Printers (from CUPS: lpstat) and User Accounts (from the passwd database), in the Control Panel's frame ---- */
struct litem { char name[120], sub[120]; };
static struct litem litems[200]; static int n_litems, lsel = -1; static bool list_pending, list_busy; static double list_scroll;
/* kinds 0 printers, 1 users; 2 device manager, 3 bluetooth, 4 windows update, 5 firewall, 6 keyboard, 7 regional, 8 game controllers */
static void lpush(const char *n, const char *sub) { if (n_litems < 200) { snprintf(litems[n_litems].name, sizeof litems[0].name, "%s", n); snprintf(litems[n_litems].sub, sizeof litems[0].sub, "%s", sub ? sub : ""); n_litems++; } }
static void list_load_extra(void) {
	char l[512];
	if (list_kind == 2) {                                                  /* lspci -mm: slot "class" "vendor" "device" */
		FILE *f = popen("lspci -mm 2>/dev/null", "r");
		while (f && fgets(l, sizeof l, f)) { char *q[8]; int n = 0; char *c = l; while (n < 7 && (c = strchr(c, '"'))) { q[n++] = ++c; c = strchr(c, '"'); if (!c) break; *c++ = 0; } if (n >= 3) { lpush(q[2][0] ? q[2] : q[1], q[1]); } }
		if (f) pclose(f);
	} else if (list_kind == 3) {
		FILE *f = popen("timeout 3 bluetoothctl devices 2>/dev/null", "r");
		while (f && fgets(l, sizeof l, f)) { char mac[40]; int off = 0; if (sscanf(l, "Device %39s %n", mac, &off) >= 1 && off > 0) { l[strcspn(l, "\n")] = 0; char cmd[128], st[16] = ""; snprintf(cmd, sizeof cmd, "timeout 3 bluetoothctl info %s 2>/dev/null | grep -c 'Connected: yes'", mac); FILE *g = popen(cmd, "r"); if (g) { if (fgets(st, sizeof st, g)) {} pclose(g); } lpush(l + off, atoi(st) ? "Connected" : mac); } }
		if (f) pclose(f);
	} else if (list_kind == 5) {
		FILE *f = popen("iptables -S 2>&1", "r"); int rules = 0; bool denied = false;
		while (f && fgets(l, sizeof l, f)) { if (strstr(l, "ermission") || strstr(l, "root")) denied = true; else rules++; }
		if (f) pclose(f);
		if (denied) lpush("Windows Firewall status", "needs administrator rights to read"); else { char b[64]; snprintf(b, sizeof b, "%d rules active", rules); lpush("Windows Firewall is on", b); }
	} else if (list_kind == 6) {
		char lay[64] = "US"; const char *rt = getenv("XDG_RUNTIME_DIR"), *d = getenv("WAYLAND_DISPLAY"); char p[512]; snprintf(p, sizeof p, "%s/wayhorn-layout.%s", rt ? rt : "/tmp", d ? d : "0"); FILE *f = fopen(p, "r"); if (f) { if (fgets(lay, sizeof lay, f)) lay[strcspn(lay, "\n")] = 0; fclose(f); }
		lpush("Keyboard layout", lay); lpush("Repeat delay", "600 ms"); lpush("Repeat rate", "25 characters per second");
	} else if (list_kind == 7) {
		const char *lang = getenv("LANG"); lpush("Format", lang ? lang : "C"); char z[96] = "UTC", lk[PATH_MAX]; ssize_t n = readlink("/etc/localtime", lk, sizeof lk - 1); if (n > 0) { lk[n] = 0; char *q = strstr(lk, "zoneinfo/"); if (q) snprintf(z, sizeof z, "%s", q + 9); } lpush("Time zone", z);
		char b[64]; time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm); strftime(b, sizeof b, "%x  %X", &tm); lpush("Short date and time", b);
	} else if (list_kind == 8) {
		FILE *f = popen("grep -A4 -i 'N: Name=.*\\(controller\\|gamepad\\|joystick\\)' /proc/bus/input/devices 2>/dev/null | grep 'N: Name'", "r");
		while (f && fgets(l, sizeof l, f)) { char *q = strchr(l, '"'); if (q) { q++; q[strcspn(q, "\"\n")] = 0; lpush(q, "OK"); } }
		if (f) pclose(f);
	}
}
static void list_load(void) {
	n_litems = 0;
	if (list_kind >= 2) { list_load_extra(); return; }
	if (list_kind == 0) {
		FILE *f = popen("lpstat -p 2>/dev/null", "r"); char l[300];
		while (f && fgets(l, sizeof l, f) && n_litems < 24) { char n[96]; if (sscanf(l, "printer %95s", n) == 1) { struct litem *it = &litems[n_litems++]; snprintf(it->name, sizeof it->name, "%s", n); for (char *c = it->name; *c; c++) if (*c == '_') *c = ' '; snprintf(it->sub, sizeof it->sub, "%s", strstr(l, "idle") ? "Ready" : strstr(l, "disabled") ? "Offline" : "Printing"); } }
		if (f) pclose(f);
	} else {
		setpwent(); struct passwd *pw; while ((pw = getpwent()) && n_litems < 24) if (pw->pw_uid >= 1000 && pw->pw_uid < 60000) { struct litem *it = &litems[n_litems++]; snprintf(it->name, sizeof it->name, "%s", pw->pw_name); if (it->name[0] >= 'a' && it->name[0] <= 'z') it->name[0] -= 32; snprintf(it->sub, sizeof it->sub, "%s", getuid() == pw->pw_uid ? "Administrator" : "Standard user"); }
		endpwent();
	}
}
/* ---- classic tabbed dialogs: Keyboard Properties, Regional and Language Options, Game Controllers (from the VM) ---- */
static bool cd_mode; static int cd_kind, cd_tab, cd_drag, cd_sel = -1; static bool cd_dirty;
static double cd_t[3] = { 0.667, 0.967, 0.636 };                       /* repeat delay, repeat rate, cursor blink */
static struct rect cd_tabr[8], cd_ok, cd_cancel, cd_apply, cd_btn1, cd_btn2;
static cairo_surface_t *cd_png(const char *n) { static char names[48][24]; static cairo_surface_t *c[48]; for (int i = 0; i < 48; i++) { if (!names[i][0]) { char p[700]; snprintf(p, sizeof p, "%s/controlpanel/%s.png", ui_assets_dir(), n); c[i] = cairo_image_surface_create_from_png(p); if (cairo_surface_status(c[i]) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(c[i]); c[i] = NULL; } snprintf(names[i], sizeof names[i], "%s", n); return c[i]; }   /* a missing picture is NULL: an error surface would stop all drawing */ if (!strcmp(names[i], n)) return c[i]; } return NULL; }
static void cd_group(cairo_t *cr, const char *t, double x, double y, double w, double h) {
	cairo_set_source_rgb(cr, 0.86, 0.86, 0.88); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 0.5, y + 0.5, w, h); cairo_stroke(cr);
	if (t) { int tw = ui_text_width(ui_font, t) + 6; set_page(cr); cairo_rectangle(cr, x + 6, y - 3, tw, 8); cairo_fill(cr); ui_text(cr, ui_font, t, x + 8, y - 8, tw, 0, 0, 0, 0, 1, false); }
}
static void cd_slider(cairo_t *cr, double t, double y, int ticks, bool focus) {
	cairo_set_source_rgb(cr, 0.62, 0.64, 0.68); cairo_rectangle(cr, 129.5, y - 1.5, 184, 3); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 0.95, 0.95, 0.96); cairo_rectangle(cr, 130, y - 1, 183, 2); cairo_fill(cr);
	if (ticks) { cairo_set_source_rgb(cr, 0.6, 0.6, 0.62); for (int i = 0; i <= ticks; i++) { double x = 133 + i * 176.0 / ticks; cairo_rectangle(cr, floor(x), y + 11, 1, 3); cairo_fill(cr); } }
	double x = 133 + t * 176;
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y - 10, 0, y + 8); if (focus) { cairo_pattern_add_color_stop_rgb(g, 0, 0.78, 0.92, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.45, 0.72, 0.9); } else { cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.78, 0.8, 0.82); }
	cairo_move_to(cr, x - 5.5, y - 10.5); cairo_line_to(cr, x + 5.5, y - 10.5); cairo_line_to(cr, x + 5.5, y + 3.5); cairo_line_to(cr, x, y + 9); cairo_line_to(cr, x - 5.5, y + 3.5); cairo_close_path(cr);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); cairo_set_source_rgb(cr, focus ? 0.2 : 0.45, focus ? 0.5 : 0.47, focus ? 0.7 : 0.5); cairo_stroke(cr);
}
static void cd_tabs(cairo_t *cr, const char **tn, int n, double pw, double ph) {
	double tx = 5;
	for (int i = 0; i < n; i++) {
		int tw = ui_text_width(ui_font, tn[i]) + 14; bool act = i == cd_tab;
		cd_tabr[i] = (struct rect){ tx, act ? 6 : 8, tw, act ? 23 : 21 };
		cairo_set_source_rgb(cr, act ? 1 : 0.93, act ? 1 : 0.93, act ? 1 : 0.94); cairo_rectangle(cr, tx + 0.5, cd_tabr[i].y + 0.5, tw - 1, cd_tabr[i].h); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		ui_text(cr, ui_font, tn[i], tx + 7, act ? 9 : 11, tw - 10, 0, 0, 0, 0, 1, false); tx += tw;
	}
	set_page(cr); cairo_rectangle(cr, 4.5, 28.5, pw, ph); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_stroke(cr);
	set_page(cr); cairo_rectangle(cr, cd_tabr[cd_tab].x + 1, 28, cd_tabr[cd_tab].w - 2, 2); cairo_fill(cr);
}
static void cd_buttons(cairo_t *cr, double x0, double y, int n) {
	struct rect *bt[3] = { &cd_ok, &cd_cancel, &cd_apply }; static const char *bn[3] = { "OK", "Cancel", "Apply" };
	for (int i = 0; i < n; i++) { *bt[i] = (struct rect){ x0 + i * 81, y, 72, 21 }; bool en = i < 2 || cd_dirty, hot = inr(*bt[i], px, py) && en;
		ui_button_frame(cr, bt[i]->x, bt[i]->y, bt[i]->w, bt[i]->h, ui_button_state(en, hot, hot && mouse_down, i == 0));
		ui_text_mn(cr, ui_font, bn[i], bt[i]->x, bt[i]->y + 3, bt[i]->w, 1, en ? 0 : 0.55, en ? 0 : 0.55, en ? 0 : 0.55, 1, false); }
}
static void cd_pushbtn(cairo_t *cr, struct rect r, const char *t, bool en) { bool hot = en && inr(r, px, py); ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(en, hot, hot && mouse_down, false)); ui_text_mn(cr, ui_font, t, r.x, r.y + 3, r.w, 1, en ? 0 : 0.55, en ? 0 : 0.55, en ? 0 : 0.55, 1, false); }
static const char *cd_locname(char *out, size_t n) {
	const char *l = getenv("LC_ALL"); if (!l || !*l) l = getenv("LANG"); if (!l || !*l) l = "C";
	static const struct { const char *k, *v; } m[] = { { "en_US", "English (United States)" }, { "en_GB", "English (United Kingdom)" }, { "it_IT", "Italian (Italy)" }, { "de_DE", "German (Germany)" }, { "fr_FR", "French (France)" }, { "es_ES", "Spanish (Spain)" }, { "pt_BR", "Portuguese (Brazil)" }, { "pt_PT", "Portuguese (Portugal)" }, { "nl_NL", "Dutch (Netherlands)" }, { "ru_RU", "Russian (Russia)" }, { "ja_JP", "Japanese (Japan)" } };
	for (size_t i = 0; i < sizeof m / sizeof *m; i++) if (!strncmp(l, m[i].k, 5)) { snprintf(out, n, "%s", m[i].v); return out; }
	snprintf(out, n, "%s", l); return out;
}
static void cd_group_digits(const char *dp, const char *ts, char *out, size_t n) { const char *d = "123456789"; size_t L = strlen(d); out[0] = 0; for (size_t i = 0; i < L; i++) { char c[2] = { d[i], 0 }; if (i && (L - i) % 3 == 0) strncat(out, ts, n - strlen(out) - 1); strncat(out, c, n - strlen(out) - 1); } strncat(out, dp, n - strlen(out) - 1); strncat(out, "00", n - strlen(out) - 1); }
/* ---- Bluetooth Devices (bthprops.cpl) and the Add Bluetooth Device Wizard, laid out from reference screenshots; the devices, the search and
   the pairing are bluetooth.c's (BlueZ over D-Bus). A device is remembered by its path: the list changes while it searches ---- */
static char btw_sel[128], btw_code[20]; static int bt_page; static double btw_scroll; static bool btw_dirty = true;
static void btw_changed(void *u) { (void)u; btw_dirty = true; }
/* BlueZ forgets the devices it found half a minute after a search ends: while the list is shown the search goes on, up to 3 minutes */
static long btw_t0, btw_renew;
static void btw_search(void) { btw_sel[0] = 0; btw_scroll = 0; btw_t0 = btw_renew = now_ms(); bt_scan(true); }
static bool btw_tick(void) {
	if (cd_kind == 4 && bt_page == 1 && now_ms() - btw_t0 < 180000 && now_ms() - btw_renew > 20000) { btw_renew = now_ms(); if (!bt_last_error()[0]) bt_scan(true); }
	while (g_main_context_iteration(NULL, FALSE)) { }
	if (btw_dirty && cd_kind == 4) {
		const struct bt_pairing *p = bt_pairing(); static enum bt_ask was; if (p->ask != was) { was = p->ask; btw_code[0] = 0; }
		if (bt_page == 1 && btw_sel[0] && !bt_by_path(btw_sel)) btw_sel[0] = 0;
		if (bt_page == 2 && p->state == BT_PAIR_DONE) bt_page = 3;
	}
	bool d = btw_dirty; btw_dirty = false; return d;
}
static bool btw_new(const struct bt_dev *d) { return !d->paired && bt_named(d); }
static const char *btw_problem(void) {                                 /* why there is nothing to search with, or NULL */
	return !bt_service() ? "The Bluetooth service (bluez) is not running." : !bt_available() ? "This computer has no Bluetooth adapter." : bt_last_error()[0] ? bt_last_error() : NULL;
}
static bool btw_wants_code(void) { const struct bt_pairing *p = bt_pairing(); return bt_page == 2 && (p->ask == BT_ASK_PIN || p->ask == BT_ASK_PASSKEY); }
static bool btw_can_next(void) { const struct bt_pairing *p = bt_pairing(); return p->ask == BT_ASK_CONFIRM || p->ask == BT_ASK_ALLOW || (btw_wants_code() && btw_code[0]); }
static void btw_close(void) { bt_pair_cancel(); if (bt_scanning()) bt_scan(false); while (g_main_context_iteration(NULL, FALSE)) { } G.running = false; }
static void btw_key(xkb_keysym_t sym) {
	if (sym == XKB_KEY_Escape) { btw_close(); return; }
	bool enter = sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter;
	if (bt_page == 3 && enter) { btw_close(); return; }
	if (bt_page == 2 && enter && btw_can_next()) { bt_pair_answer(true, btw_code); return; }
	if (!btw_wants_code()) return;
	size_t n = strlen(btw_code), max = bt_pairing()->ask == BT_ASK_PASSKEY ? 6 : 16; uint32_t u = xkb_keysym_to_utf32(sym);
	if (sym == XKB_KEY_BackSpace) { if (n) btw_code[n - 1] = 0; }
	else if (n < max && u > 32 && u < 127 && (bt_pairing()->ask == BT_ASK_PIN || (u >= '0' && u <= '9'))) { btw_code[n] = (char)u; btw_code[n + 1] = 0; }
}
static const char *bt_iconname(const struct bt_dev *d) { const char *i = d->icon; return strstr(i, "mouse") ? "bt_mouse" : strstr(i, "keyboard") ? "bt_keyboard" : strstr(i, "gaming") ? "bt_gamepad" : strstr(i, "headset") ? "bt_headset" : (strstr(i, "headphone") || strstr(i, "audio")) ? "bt_headphones" : strstr(i, "phone") ? "bt_phone" : "bt_computer"; }
static int bt_group(const struct bt_dev *d) { const char *i = d->icon; return (strstr(i, "mouse") || strstr(i, "keyboard") || strstr(i, "gaming") || strstr(i, "input")) ? 0 : strstr(i, "audio") ? 2 : strstr(i, "phone") ? 1 : 3; }
static void bt_title(cairo_t *cr, const char *t, double x, double y) { ui_text(cr, "Segoe UI Bold 11", t, x, y, 400, 0, 0, 0, 0, 1, false); }
static void bt_footer(cairo_t *cr, double W, double H, const char *next, bool backen, bool nexten, bool canen) {
	ui_set_face(cr); cairo_rectangle(cr, 0, H - 40, W, 40); cairo_fill(cr); cairo_set_source_rgb(cr, 0.84, 0.84, 0.86); cairo_rectangle(cr, 0, H - 40, W, 1); cairo_fill(cr);
	cd_btn1 = (struct rect){ W - 240, H - 31, 74, 22 }; cd_btn2 = (struct rect){ W - 160, H - 31, 74, 22 }; cd_cancel = (struct rect){ W - 80, H - 31, 74, 22 };
	cd_pushbtn(cr, cd_btn1, "< Back", backen); cd_pushbtn(cr, cd_btn2, next, nexten); cd_pushbtn(cr, cd_cancel, "Cancel", canen);
}
static void bt_logo(cairo_t *cr, double x, double y, double sz) { cairo_surface_t *l = cd_png("bt_logo"); if (!l) return; cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, sz / cairo_image_surface_get_width(l), sz / cairo_image_surface_get_height(l)); cairo_set_source_surface(cr, l, 0, 0); cairo_paint(cr); cairo_restore(cr); }
static double btw_max;
static void draw_bt_dialog(cairo_t *cr, double W, double H) {
	ui_set_face(cr); cairo_paint(cr);
	static const char *tn[2] = { "Devices", "Options" };                 /* Vista's other six (COM Ports, Share...) have nothing to set here */
	for (int t = 0; t < 2; t++) { bool act = t == cd_tab; struct rect rr = { 4 + t * 64, 22 - (act ? 2 : 0), 64, 19 + (act ? 2 : 0) }; cd_tabr[t] = rr;
		cairo_set_source_rgb(cr, act ? 1 : 0.93, act ? 1 : 0.93, act ? 1 : 0.94); cairo_rectangle(cr, rr.x + 0.5, rr.y + 0.5, rr.w - 1, rr.h); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		ui_text(cr, ui_font, tn[t], rr.x, rr.y + 3 + (act ? 0 : 1), rr.w, 1, 0, 0, 0, 1, false); }
	set_page(cr); cairo_rectangle(cr, 4.5, 41.5, W - 9, 348); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_stroke(cr);
	if (cd_tab == 0) {
		set_page(cr); cairo_rectangle(cr, 13.5, 50.5, W - 27, 308); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		static const char *gn[4] = { "Peripherals (keyboards, mice, joysticks)", "Phones and modems", "Audio devices", "Other devices" }; double y = 56;
		cairo_save(cr); cairo_rectangle(cr, 14, 51, W - 28, 307); cairo_clip(cr);
		int order[4] = { 1, 0, 2, 3 }; bool any = false; btw_scroll = fmin(fmax(btw_scroll, 0), btw_max); y -= btw_scroll;
		for (int oi = 0; oi < 4; oi++) { int gi = order[oi]; int cnt = 0; for (int i = 0; i < bt_n_devices(); i++) if (bt_device(i)->paired && bt_group(bt_device(i)) == gi) cnt++; if (!cnt) continue; any = true;
			ui_text(cr, ui_font, gn[gi], 20, y, 260, 0, 0, 0.2, 0.55, 1, false); cairo_set_source_rgb(cr, 0.8, 0.84, 0.9); cairo_rectangle(cr, 24 + ui_text_width(ui_font, gn[gi]), y + 8, W - 48 - ui_text_width(ui_font, gn[gi]), 1); cairo_fill(cr); y += 22;
			for (int i = 0; i < bt_n_devices(); i++) { const struct bt_dev *d = bt_device(i); if (!d->paired || bt_group(d) != gi) continue; struct rect rr = { 16, y, W - 32, 44 }; if (!strcmp(btw_sel, d->path)) ui_glass_hover(cr, rr.x, rr.y, rr.w, rr.h, 3, 1); else if (inr(rr, px, py)) ui_glass_hover(cr, rr.x, rr.y, rr.w, rr.h, 3, 0);
				cairo_surface_t *ic = cd_png(bt_iconname(d)); if (ic) { cairo_set_source_surface(cr, ic, 22, y + 2); cairo_paint(cr); }
				ui_text(cr, ui_font, d->name, 76, y + 4, W - 100, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Paired", 76, y + 17, 200, 0, 0.5, 0.5, 0.5, 1, false); ui_text(cr, ui_font, d->connected ? "Connected" : "Not connected", 76, y + 30, 200, 0, 0.5, 0.5, 0.5, 1, false); y += 48; } }
		btw_max = fmax(0, y + btw_scroll - 358);
		if (any && bt_last_error()[0]) { set_page(cr); cairo_rectangle(cr, 14, 336, W - 28, 22); cairo_fill(cr); ui_text(cr, ui_font, bt_last_error(), 20, 339, W - 40, 0, 0.7, 0.1, 0.1, 1, false); }
		if (!any) ui_text(cr, ui_font, !bt_service() || !bt_available() ? btw_problem() : "No Bluetooth devices have been added.", 20, 58, W - 40, 0, 0.3, 0.3, 0.3, 1, false);
		cairo_restore(cr);
		cd_btn1 = (struct rect){ 14, 364, 75, 22 }; cd_btn2 = (struct rect){ 97, 364, 72, 22 }; cd_cancel = (struct rect){ 0, 0, 0, 0 };
		cd_pushbtn(cr, cd_btn1, "Add...", true); cd_pushbtn(cr, cd_btn2, "Remove", btw_sel[0] != 0); { const struct bt_dev *d = bt_by_path(btw_sel); cd_pushbtn(cr, (struct rect){ W - 96, 364, 82, 22 }, d && d->connected ? "Disconnect" : "Connect", d != NULL); }
	} else {
		bool av = bt_available(), on = bt_powered(); char l[160];
		if (btw_problem()) ui_text(cr, ui_font, btw_problem(), 20, 336, W - 40, 0, 0.7, 0.1, 0.1, 1, false);
		ui_text(cr, "Segoe UI Bold 9", "Bluetooth", 20, 56, W - 40, 0, 0, 0, 0, 1, false);
		ui_checkbox(cr, 24, 79, on, av, inr((struct rect){ 24, 77, 290, 17 }, px, py), false); ui_text(cr, ui_font, "Turn Bluetooth on", 43, 77, 280, 0, av ? 0 : 0.5, av ? 0 : 0.5, av ? 0 : 0.5, 1, false);
		ui_text(cr, "Segoe UI Bold 9", "Discovery", 20, 114, W - 40, 0, 0, 0, 0, 1, false);
		ui_checkbox(cr, 24, 137, bt_discoverable(), on, inr((struct rect){ 24, 135, 290, 17 }, px, py), false); ui_text(cr, ui_font, "Allow Bluetooth devices to find this computer", 43, 135, 290, 0, on ? 0 : 0.5, on ? 0 : 0.5, on ? 0 : 0.5, 1, false);
		snprintf(l, sizeof l, "They see it as \"%s\".", bt_adapter_name()); if (av) { ui_text(cr, ui_font, l, 43, 155, W - 60, 0, 0.4, 0.4, 0.4, 1, false); ui_text(cr, ui_font, "This turns off by itself after a few minutes.", 43, 171, W - 60, 0, 0.4, 0.4, 0.4, 1, false); }
	}
	cd_ok = (struct rect){ W - 247, 394, 72, 21 }; struct rect cn = { W - 166, 394, 72, 21 }, ap = { W - 85, 394, 72, 21 }; cd_apply = ap; cd_cancel = cn;
	bool ho = inr(cd_ok, px, py), hc = inr(cn, px, py); ui_button_frame(cr, cd_ok.x, cd_ok.y, 72, 21, ui_button_state(true, ho, ho && mouse_down, true)); ui_text_mn(cr, ui_font, "OK", cd_ok.x, cd_ok.y + 3, 72, 1, 0, 0, 0, 1, false);
	ui_button_frame(cr, cn.x, cn.y, 72, 21, ui_button_state(true, hc, hc && mouse_down, false)); ui_text_mn(cr, ui_font, "Cancel", cn.x, cn.y + 3, 72, 1, 0, 0, 0, 1, false);
	ui_button_frame(cr, ap.x, ap.y, 72, 21, ui_button_state(false, false, false, false)); ui_text_mn(cr, ui_font, "Apply", ap.x, ap.y + 3, 72, 1, 0.55, 0.55, 0.55, 1, false);
	(void)H;
}
static bool bt_ck;
static void draw_bt_wizard(cairo_t *cr, double W, double H) {
	set_page(cr); cairo_paint(cr);
	if (bt_page == 0 || bt_page == 3) {
		cairo_set_source_rgb(cr, 0 / 255.0, 133 / 255.0, 150 / 255.0); cairo_rectangle(cr, 0, 0, 162, H - 40); cairo_fill(cr); bt_logo(cr, 8, 40, 146);
		if (bt_page == 0) {
			bt_title(cr, "Welcome to the Add Bluetooth", 176, 12); bt_title(cr, "Device Wizard", 176, 32);
			static const char *tx[4] = { "Before proceeding, refer to the \"Bluetooth\"", "section of the device documentation. Then set up", "your device so that your computer can find it:", "" }; for (int i = 0; i < 3; i++) ui_text(cr, ui_font, tx[i], 176, 64 + i * 15, 296, 0, 0, 0, 0, 1, false);
			static const char *bl[4] = { "- Turn it on", "- Make it discoverable (visible)", "- Give it a name (optional)", "- Press the button on the bottom of the device" }; for (int i = 0; i < 4; i++) ui_text(cr, ui_font, bl[i], 180, 120 + i * 16, 290, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "  (keyboards and mice only)", 180, 184, 290, 0, 0, 0, 0, 1, false);
			struct rect ck = { 176, 214, 290, 16 }; ui_checkbox(cr, 176, 215, bt_ck, true, inr(ck, px, py), false); ui_text(cr, ui_font, "My device is set up and ready to be found.", 196, 213, 270, 0, 0, 0, 0, 1, false);
			cairo_surface_t *sh = icon("shield", 16); (void)sh; draw_icon(cr, "shield", 16, 176, H - 66); ui_text(cr, ui_font, "Add only Bluetooth devices that you trust.", 198, H - 66, 270, 0, 0, 0.35, 0.75, 1, false);
			bt_footer(cr, W, H, "Next >", false, bt_ck, true);
		} else {
			bt_title(cr, "Completing the Add Bluetooth", 176, 12); bt_title(cr, "Device Wizard", 176, 32);
			const char *dn[4] = { bt_pairing()->connected ? "The Bluetooth device was successfully connected" : "The Bluetooth device was successfully added", "to your computer. Your computer and the device", "can communicate whenever they are near", "each other." };
			for (int i = 0; i < 4; i++) ui_text(cr, ui_font, dn[i], 176, 64 + i * 15, 292, 0, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, "To close this wizard, click Finish.", 176, H - 62, 290, 0, 0, 0, 0, 1, false);
			bt_footer(cr, W, H, "Finish", false, true, false);
		}
		return;
	}
	set_page(cr); cairo_rectangle(cr, 0, 0, W, 58); cairo_fill(cr); cairo_set_source_rgb(cr, 0.84, 0.84, 0.86); cairo_rectangle(cr, 0, 58, W, 1); cairo_fill(cr); bt_logo(cr, W - 58, 6, 46);
	if (bt_page == 1) {
		bt_title(cr, "Select the Bluetooth device that you want to add.", 12, 22);
		set_page(cr); cairo_rectangle(cr, 22.5, 69.5, W - 46, 157); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		int total = 0; for (int i = 0; i < bt_n_devices(); i++) total += btw_new(bt_device(i));
		double mx = fmax(0, (total + 1) / 2 * 44 - 145); btw_scroll = fmin(fmax(btw_scroll, 0), mx);
		cairo_save(cr); cairo_rectangle(cr, 23, 70, W - 47, 156); cairo_clip(cr);
		int n = 0; for (int i = 0; i < bt_n_devices(); i++) { const struct bt_dev *d = bt_device(i); if (!btw_new(d)) continue; int col = n % 2, row = n / 2; struct rect rr = { 30 + col * 200, 76 + row * 44 - btw_scroll, 192, 40 }; bool sel = !strcmp(btw_sel, d->path); if (sel) { cairo_set_source_rgb(cr, 0.2, 0.55, 0.95); cairo_rectangle(cr, rr.x + 36, rr.y + 1, rr.w - 36, 38); cairo_fill(cr); } cairo_surface_t *ic = cd_png(bt_iconname(d)); if (ic) { cairo_save(cr); cairo_translate(cr, rr.x + 2, rr.y + 2); cairo_scale(cr, 0.75, 0.75); cairo_set_source_surface(cr, ic, 0, 0); cairo_paint(cr); cairo_restore(cr); }
			ui_text(cr, ui_font, d->name, rr.x + 40, rr.y + 5, 148, 0, sel ? 1 : 0, sel ? 1 : 0, sel ? 1 : 0, 1, false); ui_text(cr, ui_font, "New device", rr.x + 40, rr.y + 20, 148, 0, sel ? 1 : 0.5, sel ? 1 : 0.5, sel ? 1 : 0.5, 1, false); n++; }
		cairo_restore(cr);
		if (mx > 0) { double th = fmax(24, 122 * 145 / (mx + 145)); ui_scrollbar_v(cr, W - 41, 70, 156, (122 - th) * btw_scroll / mx, th, false); }
		if (!n) ui_text(cr, ui_font, btw_problem() ? btw_problem() : bt_scanning() ? "Searching for Bluetooth devices..." : "No new Bluetooth devices were found.", 32, 140, W - 66, 1, 0.3, 0.3, 0.3, 1, false);
		cairo_surface_t *inf = cd_png("bt_info"); if (inf) { cairo_set_source_surface(cr, inf, 22, 240); cairo_paint(cr); }
		ui_text(cr, ui_font, "If you don't see the device that you want to add, make sure", 46, 238, 310, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "that it is turned on. Follow the setup instructions that", 46, 253, 310, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "came with the device, and then click Search Again.", 46, 268, 310, 0, 0, 0, 0, 1, false);
		cd_apply = (struct rect){ W - 124, 255, 92, 22 }; cd_pushbtn(cr, cd_apply, "Search Again", true);
		bt_footer(cr, W, H, "Next >", true, btw_sel[0] != 0, true);
	} else {
		bt_title(cr, "Windows is exchanging passkeys.", 12, 22);
		const struct bt_pairing *p = bt_pairing(); const struct bt_dev *d = bt_by_path(p->path); char l[200]; bool failed = p->state == BT_PAIR_FAILED;
		ui_text(cr, ui_font, "When instructed below, enter the passkey using your Bluetooth device.", 12, 78, W - 24, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Some devices pair without a passkey; Windows connects automatically.", 12, 98, W - 24, 0, 0, 0, 0, 1, false);
		snprintf(l, sizeof l, "%s%s%s", failed ? "Connecting failed" : "Connecting", d ? ": " : "", d ? d->name : ""); ui_text(cr, "Segoe UI Bold 9", l, 12, 134, W - 24, 0, 0, 0, 0, 1, false);
		if (failed) {
			ui_text(cr, ui_font, p->error, 28, 158, W - 44, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Make sure the device is ready to be found, then click Back.", 28, 178, W - 44, 0, 0, 0, 0, 1, false);
		} else if (p->ask == BT_ASK_NONE) {
			ui_text(cr, ui_font, p->state == BT_PAIR_CONNECTING ? "Installing Bluetooth device..." : "Please follow any prompt on your Bluetooth device now.", 28, 158, W - 44, 0, 0, 0, 0, 1, false);
		} else if (btw_wants_code()) {
			ui_text(cr, ui_font, "Type the device's passkey (often 0000 or 1234), then click Next.", 28, 158, W - 44, 0, 0, 0, 0, 1, false);
			cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 28.5, 184.5, 160, 22); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.24, 0.5, 0.75); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			ui_text(cr, ui_font, btw_code, 34, 188, 150, 0, 0, 0, 0, 1, false); cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, 34 + (btw_code[0] ? ui_text_width(ui_font, btw_code) : 0) + 1, 188, 1, 15); cairo_fill(cr);
		} else {
			ui_text(cr, ui_font, p->ask == BT_ASK_SHOW ? "Type this passkey on the device, then press Enter on it:" : p->ask == BT_ASK_CONFIRM ? "Is this passkey also shown on the device? If so, click Yes here and accept it there:" : "The device wants to connect to this computer. Click Yes to allow it.", 28, 158, W - 44, 0, 0, 0, 0, 1, false);
			if (p->code[0]) { ui_text(cr, "Segoe UI 20", p->code, 28, 184, 260, 0, 0, 0.2, 0.55, 1, false); if (p->ask == BT_ASK_SHOW && p->entered) { snprintf(l, sizeof l, "%d typed", p->entered); ui_text(cr, ui_font, l, 200, 200, 120, 0, 0.4, 0.4, 0.4, 1, false); } }
		}
		bool yn = p->ask == BT_ASK_CONFIRM || p->ask == BT_ASK_ALLOW;
		bt_footer(cr, W, H, yn ? "Yes" : "Next >", failed, btw_can_next(), true);
	}
}
static void draw_bt(cairo_t *cr) { double W = cd_kind == 3 ? 358 : 474, H = cd_kind == 3 ? 444 : 336; if (cd_kind == 3) draw_bt_dialog(cr, W, H); else draw_bt_wizard(cr, W, H); }
static void bt_click(bool down) {
	if (down) return;
	double W = cd_kind == 3 ? 358 : 474;
	if (cd_kind == 3) {
		for (int i = 0; i < 2; i++) if (inr(cd_tabr[i], px, py)) cd_tab = i;
		if (inr(cd_ok, px, py) || inr(cd_cancel, px, py)) { G.running = false; return; }
		if (cd_tab == 0) {
			if (inr(cd_btn1, px, py)) { if (system("wayhorn-explorer --btadd &")) {} }
			else if (btw_sel[0] && inr(cd_btn2, px, py)) { bt_remove(bt_by_path(btw_sel)); btw_sel[0] = 0; }
			else if (btw_sel[0] && inr((struct rect){ W - 96, 364, 82, 22 }, px, py)) { const struct bt_dev *d = bt_by_path(btw_sel); if (d && d->connected) bt_disconnect(d); else if (d) bt_connect(d); }
			else if (py > 50 && py < 359) { btw_sel[0] = 0; double y = 56 - btw_scroll; static const int order[4] = { 1, 0, 2, 3 }; for (int oi = 0; oi < 4; oi++) { int gi = order[oi], cnt = 0; for (int i = 0; i < bt_n_devices(); i++) if (bt_device(i)->paired && bt_group(bt_device(i)) == gi) cnt++; if (!cnt) continue; y += 22; for (int i = 0; i < bt_n_devices(); i++) { const struct bt_dev *d = bt_device(i); if (!d->paired || bt_group(d) != gi) continue; if (inr((struct rect){ 16, y, W - 32, 44 }, px, py)) snprintf(btw_sel, sizeof btw_sel, "%s", d->path); y += 48; } } }
		} else if (inr((struct rect){ 24, 77, 290, 17 }, px, py)) bt_set_powered(!bt_powered());
		else if (bt_powered() && inr((struct rect){ 24, 135, 290, 17 }, px, py)) bt_set_discoverable(!bt_discoverable());
		return;
	}
	if (inr(cd_cancel, px, py) && bt_page != 3) { btw_close(); return; }
	if (bt_page == 0) { if (inr((struct rect){ 176, 214, 290, 16 }, px, py)) bt_ck = !bt_ck; else if (bt_ck && inr(cd_btn2, px, py)) { bt_page = 1; btw_search(); } }
	else if (bt_page == 1) {
		if (inr((struct rect){ 23, 70, W - 64, 156 }, px, py)) { int n = 0; for (int i = 0; i < bt_n_devices(); i++) { const struct bt_dev *d = bt_device(i); if (!btw_new(d)) continue; struct rect rr = { 30 + (n % 2) * 200, 76 + (n / 2) * 44 - btw_scroll, 192, 40 }; if (inr(rr, px, py)) snprintf(btw_sel, sizeof btw_sel, "%s", d->path); n++; } }
		else if (inr(cd_apply, px, py)) btw_search();
		else if (inr(cd_btn1, px, py)) { bt_scan(false); bt_page = 0; }
		else if (btw_sel[0] && inr(cd_btn2, px, py)) { bt_scan(false); bt_pair_start(bt_by_path(btw_sel)); bt_page = 2; }       /* (searching and pairing at once is slow or fails on many adapters) */
	} else if (bt_page == 2) {
		if (bt_pairing()->state == BT_PAIR_FAILED && inr(cd_btn1, px, py)) { bt_pair_cancel(); bt_page = 1; btw_search(); }
		else if (inr(cd_btn2, px, py) && btw_can_next()) bt_pair_answer(true, btw_code);
	}
	else if (bt_page == 3 && inr(cd_btn2, px, py)) G.running = false;
}

static char dp_name[160], dp_cat[80], dp_icon[40], dp_mfr[100], dp_loc[120], dp_slot[32];
static char dp_drv[80], dp_ver[100], dp_date[40], dp_prov[120]; static struct { int kind; char val[96]; } dp_res[40]; static int n_dpres; static double dp_scroll;
static void draw_devprops(cairo_t *cr);
static void dp_load(void);
static void dp_click(void);
static struct rect du_auto, du_browse;
static void dd_load(void);
static void draw_drvdetails(cairo_t *cr);
static void draw_drvupdate(cairo_t *cr);
static void draw_classic(cairo_t *cr) {
	if (cd_kind == 6) { draw_devprops(cr); return; }
	if (cd_kind == 7) { draw_drvdetails(cr); return; }
	if (cd_kind == 8) { draw_drvupdate(cr); return; }
	if (cd_kind >= 3) { draw_bt(cr); return; }
	ui_set_face(cr); cairo_paint(cr);
	if (cd_kind == 0) {
		static const char *tn[2] = { "Speed", "Hardware" }; cd_tabs(cr, tn, 2, 383, 357);
		if (cd_tab == 0) {
			cd_group(cr, "Character repeat", 19, 46, 355, 230);
			cairo_surface_t *a = cd_png("kb_delay"), *b = cd_png("kb_rate");
			if (a) { cairo_set_source_surface(cr, a, 41, 62); cairo_paint(cr); } if (b) { cairo_set_source_surface(cr, b, 41, 137); cairo_paint(cr); }
			ui_text(cr, ui_font, "Repeat delay:", 92, 68, 200, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Long", 92, 91, 40, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Short", 322, 91, 50, 0, 0, 0, 0, 1, false);
			if (cd_drag == 1) { cairo_set_source_rgb(cr, 0.25, 0.25, 0.25); cairo_set_dash(cr, (double[]){ 1, 1 }, 2, 0); } else cairo_set_source_rgb(cr, 0.25, 0.25, 0.25);
			cairo_set_dash(cr, (double[]){ 1, 1 }, 2, 0); cairo_rectangle(cr, 121.5, 91.5, 199, 22); cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0);
			cd_slider(cr, cd_t[0], 102, 0, true);
			ui_text(cr, ui_font, "Repeat rate:", 92, 143, 200, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Slow", 92, 166, 40, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Fast", 322, 166, 50, 0, 0, 0, 0, 1, false);
			cd_slider(cr, cd_t[1], 177, 30, false);
			ui_text(cr, ui_font, "Click here and hold down a key to test repeat rate:", 39, 216, 330, 0, 0, 0, 0, 1, false);
			set_page(cr); cairo_rectangle(cr, 40.5, 232.5, 314, 23); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.8, 0.8, 0.82); cairo_stroke(cr);
			cd_group(cr, "Cursor blink rate", 19, 290, 355, 73);
			cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, 52, 318, 1, 14); cairo_fill(cr);
			ui_text(cr, ui_font, "None", 105, 314, 50, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Fast", 322, 314, 50, 0, 0, 0, 0, 1, false); cd_slider(cr, cd_t[2], 326, 11, false);
		} else {
			cd_group(cr, "Keyboards", 19, 46, 355, 120);
			static char kbs[4][96]; static int nk = -1;
			if (nk < 0) { nk = 0; FILE *f = popen("grep -i 'N: Name=.*keyboard' /proc/bus/input/devices 2>/dev/null", "r"); char l[256]; while (f && nk < 4 && fgets(l, sizeof l, f)) { char *q = strchr(l, '"'); if (q) { q++; q[strcspn(q, "\"\n")] = 0; snprintf(kbs[nk++], 96, "%s", q); } } if (f) pclose(f); }
			for (int i = 0; i < nk; i++) ui_text(cr, ui_font, kbs[i], 32, 62 + i * 20, 330, 0, 0, 0, 0, 1, false);
			if (!nk) ui_text(cr, ui_font, "No keyboard was detected.", 32, 62, 330, 0, 0, 0, 0, 1, false);
		}
		cd_buttons(cr, 154, 394, 3);
	} else if (cd_kind == 1) {
		static const char *tn[4] = { "Formats", "Location", "Keyboards and Languages", "Administrative" }; cd_tabs(cr, tn, 4, 447, 447);
		if (cd_tab == 0) {
			char nm[96]; cd_locname(nm, sizeof nm); static bool sl; if (!sl) { sl = true; setlocale(LC_ALL, ""); }
			struct lconv *lc = localeconv(); const char *dp = lc->decimal_point && *lc->decimal_point ? lc->decimal_point : ".", *ts = lc->thousands_sep && *lc->thousands_sep ? lc->thousands_sep : (strcmp(dp, ".") ? "." : ",");
			char num[48], cur[64], tm_[48], sd[48], ld[96]; cd_group_digits(dp, ts, num, sizeof num);
			const char *cs = lc->currency_symbol && *lc->currency_symbol ? lc->currency_symbol : "\xc2\xa4"; snprintf(cur, sizeof cur, "%s %s", cs, num);
			time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm); strftime(tm_, sizeof tm_, "%X", &tm); strftime(sd, sizeof sd, "%x", &tm); strftime(ld, sizeof ld, "%A %d %B %Y", &tm);
			ui_text(cr, ui_font, "To change the way your computer displays numbers, currencies, dates, and", 17, 40, 430, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "time, select an entry from the format list.", 17, 55, 430, 0, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, "Current format:", 17, 86, 200, 0, 0, 0, 0, 1, false);
			ui_combo_frame(cr, 17, 105, 410, 22, true, inr((struct rect){ 17, 105, 410, 22 }, px, py), false); ui_text(cr, ui_font, nm, 21, 108, 380, 0, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, "Examples of how data is displayed using this format:", 17, 177, 420, 0, 0, 0, 0, 1, false);
			static const char *lb[5] = { "Number:", "Currency:", "Time:", "Short date:", "Long date:" }; const char *vl[5] = { num, cur, tm_, sd, ld };
			for (int i = 0; i < 5; i++) { ui_text(cr, ui_font, lb[i], 17, 215 + i * 30, 80, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, vl[i], 93, 215 + i * 30, 340, 0, 0, 0, 0, 1, false); }
			cd_btn1 = (struct rect){ 270, 380, 157, 21 }; cd_pushbtn(cr, cd_btn1, "Customize this format...", true);
			ui_text(cr, ui_font, "For additional formats, keyboards, and tools, go to the", 20, 438, 330, 0, 0, 0, 0, 1, false);
			int w1 = ui_text_width(ui_font, "For additional formats, keyboards, and tools, go to the "); ui_text(cr, ui_font, "Gentoo wiki", 20 + w1, 438, 120, 0, 0, 0.4, 0.8, 1, false); ui_text(cr, ui_font, ".", 20 + w1 + ui_text_width(ui_font, "Gentoo wiki"), 438, 10, 0, 0, 0, 0, 1, false);
		} else {
			const char *tx[4][2] = { { "", "" }, { "Specify your location to get local information such as news and weather.", "Home location:" }, { "To change your keyboard layout or input method, use the Keyboard Properties", "in the Control Panel." }, { "These settings affect the whole system, not only your account.", "Changing them requires administrator rights." } };
			ui_text(cr, ui_font, tx[cd_tab][0], 17, 40, 430, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, tx[cd_tab][1], 17, 62, 430, 0, 0, 0, 0, 1, false);
			if (cd_tab == 1) { char z[96] = "UTC", lk[PATH_MAX]; ssize_t n = readlink("/etc/localtime", lk, sizeof lk - 1); if (n > 0) { lk[n] = 0; char *q = strstr(lk, "zoneinfo/"); if (q) snprintf(z, sizeof z, "%s", q + 9); } ui_combo_frame(cr, 17, 84, 300, 22, true, false, false); ui_text(cr, ui_font, z, 21, 87, 270, 0, 0, 0, 0, 1, false); }
		}
		cd_buttons(cr, 217, 483, 3);
	} else {
		cairo_surface_t *ic = cd_png("gamepad"); if (ic) { cairo_set_source_surface(cr, ic, 9, 14); cairo_paint(cr); }
		ui_text(cr, ui_font, "These settings help you configure the game controllers installed on", 45, 11, 345, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "your computer.", 45, 24, 325, 0, 0, 0, 0, 1, false);
		cd_group(cr, "Installed game controllers", 10, 62, 355, 184);
		set_page(cr); cairo_rectangle(cr, 20.5, 73.5, 334, 128); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		cairo_pattern_t *g = cairo_pattern_create_linear(0, 74, 0, 96); cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.93, 0.94, 0.95); cairo_set_source(cr, g); cairo_rectangle(cr, 21, 74, 333, 22); cairo_fill(cr); cairo_pattern_destroy(g);
		cairo_set_source_rgb(cr, 0.85, 0.85, 0.87); cairo_rectangle(cr, 269, 74, 1, 22); cairo_fill(cr); ui_text(cr, ui_font, "Controller", 27, 79, 200, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Status", 275, 79, 70, 0, 0, 0, 0, 1, false);
		for (int i = 0; i < n_litems && i < 6; i++) { struct rect rr = { 22, 97 + i * 18, 331, 18 }; if (cd_sel == i) ui_glass_hover(cr, rr.x, rr.y, rr.w, rr.h, 2, 1); ui_text(cr, ui_font, litems[i].name, 27, 99 + i * 18, 235, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, litems[i].sub, 275, 99 + i * 18, 75, 0, 0, 0, 0, 1, false); }
		cd_btn1 = (struct rect){ 155, 218, 96, 21 }; cd_btn2 = (struct rect){ 259, 218, 96, 21 };
		cd_pushbtn(cr, cd_btn1, "Advanced...", true); cd_pushbtn(cr, cd_btn2, "Properties", cd_sel >= 0);
		cd_ok = (struct rect){ 292, 262, 72, 21 }; bool hot = inr(cd_ok, px, py); ui_button_frame(cr, cd_ok.x, cd_ok.y, cd_ok.w, cd_ok.h, ui_button_state(true, hot, hot && mouse_down, true)); ui_text_mn(cr, ui_font, "OK", cd_ok.x, cd_ok.y + 3, cd_ok.w, 1, 0, 0, 0, 1, false);
	}
}
/* Keyboard Properties: repeat delay (Vista's four steps, 1000 to 250 ms) and rate (2.5 to 30 keys a second) go to
   ~/.config/wayhorn/keyboard, which the compositor reads again on "keyboard reload"; the cursor blink rate goes to GTK's settings */
static void kb_path(char *o, size_t n) { snprintf(o, n, "%s/.config/wayhorn/keyboard", g_get_home_dir()); }
static void cd_load_kb(void) {
	char p[600], l[128]; kb_path(p, sizeof p); FILE *f = fopen(p, "r"); if (!f) return;
	while (fgets(l, sizeof l, f)) {
		int v;
		if (sscanf(l, "repeat_delay=%d", &v) == 1) cd_t[0] = fmin(1, fmax(0, round((1000 - v) / 250.0) / 3));
		else if (sscanf(l, "repeat_rate=%d", &v) == 1) cd_t[1] = fmin(1, fmax(0, round((v - 2.5) / 27.5 * 30) / 30));
		else if (sscanf(l, "cursor_blink=%d", &v) == 1) cd_t[2] = fmin(1, fmax(0, v / 11.0));
	}
	fclose(f);
}
static void cd_ipc(const char *msg) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *wd = getenv("WAYLAND_DISPLAY"); if (!rt) return;
	int fd = socket(AF_UNIX, SOCK_DGRAM, 0); if (fd < 0) return;
	struct sockaddr_un a; memset(&a, 0, sizeof a); a.sun_family = AF_UNIX;
	snprintf(a.sun_path, sizeof a.sun_path, "%s/wayhorn-compositor.%s.sock", rt, wd ? wd : "wayland-0");
	if (sendto(fd, msg, strlen(msg), 0, (struct sockaddr *)&a, sizeof a) < 0) { }
	close(fd);
}
static void cd_apply_kb(void) {
	if (cd_kind != 0 || !cd_dirty) return;
	int delay = (int)lround(1000 - cd_t[0] * 750), rate = (int)lround(2.5 + cd_t[1] * 27.5), blink = (int)lround(cd_t[2] * 11);
	char p[600]; kb_path(p, sizeof p);
	{ char d[600]; snprintf(d, sizeof d, "%s/.config/wayhorn", g_get_home_dir()); g_mkdir_with_parents(d, 0755); }
	{ /* rewrite only our three lines: the layouts, numlock and anything else in the file stay as they were */
		GString *keep = g_string_new(NULL); char l[512];
		FILE *in = fopen(p, "r");
		if (in) { while (fgets(l, sizeof l, in)) if (strncmp(l, "repeat_delay=", 13) && strncmp(l, "repeat_rate=", 12) && strncmp(l, "cursor_blink=", 13)) g_string_append(keep, l); fclose(in); }
		FILE *f = fopen(p, "w");
		if (f) { fputs(keep->str, f); if (keep->len && keep->str[keep->len - 1] != '\n') fputc('\n', f); fprintf(f, "repeat_delay=%d\nrepeat_rate=%d\ncursor_blink=%d\n", delay, rate, blink); fclose(f); }
		g_string_free(keep, TRUE);
	}
	cd_ipc("keyboard reload");
	char *gs = g_find_program_in_path("gsettings"); bool have_gs = gs != NULL; g_free(gs);
	if (have_gs) {                        /* None turns blinking off; Fast is a 400 ms cycle, the slowest 2.2 s */
		char c[300]; snprintf(c, sizeof c, "gsettings set org.gnome.desktop.interface cursor-blink %s >/dev/null 2>&1 &&"
			" gsettings set org.gnome.desktop.interface cursor-blink-time %d >/dev/null 2>&1 &", blink ? "true" : "false", blink ? (int)(2 * (1200 - cd_t[2] * 1000)) : 1200);
		if (system(c)) {}
	}
	cd_dirty = false;
}
static void cd_slide_at(double x) { double t = fmin(1, fmax(0, (x - 133) / 176)); int steps[3] = { 3, 30, 11 }; if (cd_drag >= 1) { cd_t[cd_drag - 1] = round(t * steps[cd_drag - 1]) / steps[cd_drag - 1]; cd_dirty = true; } }
static bool cd_click(bool down) {
	if (cd_kind == 3 || cd_kind == 4) { bt_click(down); return true; }
	if (down) { if (cd_kind == 0 && cd_tab == 0) { static const double ys[3] = { 102, 177, 326 }; for (int i = 0; i < 3; i++) if (py > ys[i] - 12 && py < ys[i] + 14 && px > 120 && px < 322) { cd_drag = i + 1; cd_slide_at(px); } } return true; }
	cd_drag = 0;
	int nt = cd_kind == 0 ? 2 : cd_kind == 1 ? 4 : cd_kind == 6 ? 4 : 0; for (int i = 0; i < nt; i++) if (inr(cd_tabr[i], px, py)) cd_tab = i;
	if (cd_kind == 6) dp_click();
	if (cd_kind == 8) { if (inr(du_auto, px, py)) { if (system("wayhorn-explorer --update &")) {} G.running = false; return true; } if (inr(du_browse, px, py)) { FILE *z = popen("wayhorn-dialog --file-selection --directory --title='Browse for driver software' 2>/dev/null", "r"); char dir[600] = ""; if (z) { if (fgets(dir, sizeof dir, z)) dir[strcspn(dir, "\n")] = 0; pclose(z); } if (dir[0]) { char c2[900]; snprintf(c2, sizeof c2, "test -f '%s/dkms.conf' && wayhorn-cmd sh -c \"sudo dkms add '%s'; echo; echo Press Enter to close; read x\" || wayhorn-dialog --error --title='Device Manager' --text='The selected folder does not contain driver software (no dkms.conf).' &", dir, dir); if (system(c2)) {} } G.running = false; return true; } }
	if (inr(cd_ok, px, py)) { cd_apply_kb(); G.running = false; } else if (cd_kind != 2 && inr(cd_cancel, px, py)) G.running = false; else if (cd_kind == 0 && cd_dirty && inr(cd_apply, px, py)) cd_apply_kb();
	if (cd_kind == 2) { cd_sel = -1; for (int i = 0; i < n_litems && i < 6; i++) if (inr((struct rect){ 22, 97 + i * 18, 331, 18 }, px, py)) cd_sel = i; }
	return true;
}

/* ---- Device Manager (devmgmt.msc): the MMC tree of hardware classes, filled from lspci, sysfs and /proc ---- */
static bool dm_mode;
#define DM_CATS 19
static const struct { const char *name, *icon; } dm_cat[DM_CATS] = { { "Batteries", "dm_battery" }, { "Computer", "dm_computer" }, { "Disk drives", "dm_disk" }, { "Display adapters", "dm_display" }, { "DVD/CD-ROM drives", "dm_dvd" }, { "Human Interface Devices", "dm_hid" }, { "IDE ATA/ATAPI controllers", "dm_ide" }, { "Keyboards", "dm_keyboard" }, { "Mice and other pointing devices", "dm_mouse" }, { "Monitors", "dm_monitor" }, { "Network adapters", "dm_network" }, { "Processors", "dm_cpu" }, { "Sound, video and game controllers", "dm_sound" }, { "Storage controllers", "dm_storage" }, { "System devices", "dm_computer" }, { "Universal Serial Bus controllers", "dm_usb" }, { "Bluetooth Radios", "dm_bluetooth" }, { "Imaging devices", "dm_imaging" }, { "Universal Serial Bus devices", "dm_usb" } };
/* the order Vista lists them in (alphabetical) */
static const int dm_order[DM_CATS] = { 0, 16, 1, 2, 3, 4, 5, 6, 17, 7, 8, 9, 10, 11, 12, 13, 14, 15, 18 };
struct dmitem { char name[120]; int cat; char mfr[100], loc[120], slot[32]; };
static struct dmitem dmi[600]; static int n_dmi, dm_sel = -2, dm_root_open = 1; static bool dm_open[DM_CATS]; static double dm_scroll;
static void dm_push(int cat, const char *n) { if (n_dmi >= 600 || !n[0]) return; for (int i = 0; i < n_dmi; i++) if (dmi[i].cat == cat && !strcmp(dmi[i].name, n) && cat != 11) return; dmi[n_dmi].cat = cat; snprintf(dmi[n_dmi].name, sizeof dmi[0].name, "%s", n); dmi[n_dmi].mfr[0] = dmi[n_dmi].loc[0] = dmi[n_dmi].slot[0] = 0; n_dmi++; }
static void dm_meta(const char *mfr, const char *loc) { if (n_dmi <= 0) return; struct dmitem *d = &dmi[n_dmi - 1]; if (!d->mfr[0] && mfr) snprintf(d->mfr, sizeof d->mfr, "%s", mfr); if (!d->loc[0] && loc) snprintf(d->loc, sizeof d->loc, "%s", loc); }
static char *dm_rd(const char *path, char *buf, size_t n) { buf[0] = 0; FILE *f = fopen(path, "r"); if (f) { if (fgets(buf, n, f)) buf[strcspn(buf, "\n")] = 0; fclose(f); } while (*buf == ' ') memmove(buf, buf + 1, strlen(buf)); for (int i = strlen(buf) - 1; i >= 0 && buf[i] == ' '; i--) buf[i] = 0; return buf; }
static void dm_load(void) {
	n_dmi = 0; char l[512], b[200], pth[300];
	FILE *f = popen("lspci -mm 2>/dev/null", "r");
	while (f && fgets(l, sizeof l, f)) {
		char *q[8]; int n = 0; char *c = l; while (n < 7 && (c = strchr(c, '"'))) { q[n++] = ++c; c = strchr(c, '"'); if (!c) break; *c++ = 0; }
		if (n < 3) continue; const char *cl = q[0], *nm = q[2][0] ? q[2] : q[1]; int cat = 14;      /* lspci -mm: "class" "vendor" "device" */
		if (strstr(cl, "VGA") || strstr(cl, "3D controller") || strstr(cl, "Display controller")) cat = 3;
		else if (strstr(cl, "SATA") || strstr(cl, "IDE")) cat = 6;
		else if (strstr(cl, "Non-Volatile") || strstr(cl, "RAID") || strstr(cl, "SCSI") || strstr(cl, "Mass storage")) cat = 13;
		else if (strstr(cl, "Ethernet") || strstr(cl, "Network controller")) cat = 10;
		else if (strstr(cl, "Audio") || strstr(cl, "Multimedia")) cat = 12;
		else if (strstr(cl, "USB")) cat = 15;
		dm_push(cat, nm);
		{ unsigned bus = 0, dev = 0, fn = 0; char loc[100] = "PCI"; if (sscanf(l, "%x:%x.%x", &bus, &dev, &fn) == 3 || sscanf(l, "%*x:%x:%x.%x", &bus, &dev, &fn) == 3) snprintf(loc, sizeof loc, "PCI bus %u, device %u, function %u", bus, dev, fn); dm_meta(q[1], loc); { char sl[32]; int k = 0; while (l[k] && l[k] != ' ' && k < 20) k++; snprintf(sl, sizeof sl, "%s%.*s", strchr(l, ':') != strrchr(l, ':') && strchr(l, ':') < l + k && strchr(strchr(l, ':') + 1, ':') && strchr(strchr(l, ':') + 1, ':') < l + k ? "" : "0000:", k, l); if (n_dmi > 0) snprintf(dmi[n_dmi - 1].slot, sizeof dmi[0].slot, "%s", sl); } }
	}
	if (f) pclose(f);
	f = fopen("/proc/cpuinfo", "r"); char model[120] = "Processor";
	while (f && fgets(l, sizeof l, f)) { if (!strncmp(l, "model name", 10)) { char *c = strchr(l, ':'); if (c) { c++; while (*c == ' ') c++; c[strcspn(c, "\n")] = 0; snprintf(model, sizeof model, "%s", c); } } if (!strncmp(l, "processor", 9)) { dm_push(11, model); } }
	if (f) fclose(f);
	for (int i = 0; i < n_dmi; i++) if (dmi[i].cat == 11) snprintf(dmi[i].name, sizeof dmi[0].name, "%s", model);
	f = popen("grep -E 'N: Name=|H: Handlers=' /proc/bus/input/devices 2>/dev/null", "r"); char nm[120] = "";
	while (f && fgets(l, sizeof l, f)) {
		if (!strncmp(l, "N: Name=", 8)) { char *c = strchr(l, '"'); if (c) { c++; c[strcspn(c, "\"\n")] = 0; snprintf(nm, sizeof nm, "%s", c); } }
		else if (nm[0]) { bool kbd = strstr(l, "kbd") != NULL, mouse = strstr(l, "mouse") != NULL; char low[120]; snprintf(low, sizeof low, "%s", nm); for (char *c = low; *c; c++) *c = tolower(*c);
			int cat = (strstr(low, "system control") || strstr(low, "consumer control")) ? 5 : (strstr(low, "mouse") || strstr(low, "touchpad") || strstr(low, "trackpad") || strstr(low, "pointer")) ? 8 : (strstr(low, "keyboard") || (kbd && !mouse && strstr(low, "key"))) ? 7 : (strstr(low, "power button") || strstr(low, "sleep button") || strstr(low, "lid") || strstr(low, "pc speaker") || strstr(low, "video bus") || strstr(low, "hdmi") || strstr(low, "dp,")) ? -1 : 5;
			if (cat >= 0) dm_push(cat, nm); nm[0] = 0; }
	}
	if (f) pclose(f);
	DIR *d = opendir("/sys/block"); struct dirent *e;
	while (d && (e = readdir(d))) { if (e->d_name[0] == '.' || !strncmp(e->d_name, "loop", 4) || !strncmp(e->d_name, "ram", 3) || !strncmp(e->d_name, "zram", 4) || !strncmp(e->d_name, "dm-", 3)) continue;
		snprintf(pth, sizeof pth, "/sys/block/%s/device/model", e->d_name); dm_rd(pth, b, sizeof b); if (!b[0]) { snprintf(pth, sizeof pth, "/sys/block/%s/device/name", e->d_name); dm_rd(pth, b, sizeof b); } if (!b[0]) snprintf(b, sizeof b, "%s", e->d_name);
		dm_push(!strncmp(e->d_name, "sr", 2) ? 4 : 2, b); }
	if (d) closedir(d);
	d = opendir("/sys/class/power_supply");
	while (d && (e = readdir(d))) { if (e->d_name[0] == '.') continue; snprintf(pth, sizeof pth, "/sys/class/power_supply/%s/type", e->d_name); dm_rd(pth, b, sizeof b); if (strcmp(b, "Battery")) continue; snprintf(pth, sizeof pth, "/sys/class/power_supply/%s/model_name", e->d_name); dm_rd(pth, b, sizeof b); if (!b[0]) snprintf(b, sizeof b, "%s", e->d_name); dm_push(0, b); }
	if (d) closedir(d);
	d = opendir("/sys/class/drm");
	while (d && (e = readdir(d))) { char *dash = strchr(e->d_name, '-'); if (strncmp(e->d_name, "card", 4) || !dash) continue; snprintf(pth, sizeof pth, "/sys/class/drm/%s/status", e->d_name); dm_rd(pth, b, sizeof b); if (strcmp(b, "connected")) continue; char nmx[140]; snprintf(nmx, sizeof nmx, "Generic PnP Monitor (%s)", dash + 1); dm_push(9, nmx); }
	if (d) closedir(d);
	/* USB: root hubs and hubs under the controllers; every other device under the category Vista would put it in */
	d = opendir("/sys/bus/usb/devices");
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue; char prodn[160], cls[16], man[120];
		snprintf(pth, sizeof pth, "/sys/bus/usb/devices/%s/product", e->d_name); dm_rd(pth, prodn, sizeof prodn); if (!prodn[0]) continue;
		snprintf(pth, sizeof pth, "/sys/bus/usb/devices/%s/bDeviceClass", e->d_name); dm_rd(pth, cls, sizeof cls);
		snprintf(pth, sizeof pth, "/sys/bus/usb/devices/%s/manufacturer", e->d_name); dm_rd(pth, man, sizeof man);
		if (!strncmp(e->d_name, "usb", 3)) { dm_push(15, "USB Root Hub"); continue; }
		if (!strcmp(cls, "09")) { dm_push(15, "Generic USB Hub"); continue; }
		if (!strcmp(cls, "e0") || strstr(prodn, "Bluetooth")) { dm_push(16, prodn); continue; }
		if (strstr(prodn, "Keyboard") || strstr(prodn, "Mouse")) continue;                      /* already under Keyboards / Mice from the input list */
		char nm2[200]; snprintf(nm2, sizeof nm2, "%s", prodn); (void)man;
		dm_push(18, nm2); dm_meta(man, "on USB device");
	}
	if (d) closedir(d);
	d = opendir("/sys/class/bluetooth");
	while (d && (e = readdir(d))) { if (e->d_name[0] == '.') continue; bool have = false; for (int i = 0; i < n_dmi; i++) if (dmi[i].cat == 16) have = true; if (!have) dm_push(16, "Bluetooth Radio"); }
	if (d) closedir(d);
	d = opendir("/sys/class/video4linux");                                                    /* cameras and capture devices (each shows twice: video + metadata) */
	while (d && (e = readdir(d))) { if (e->d_name[0] == '.') continue; snprintf(pth, sizeof pth, "/sys/class/video4linux/%s/name", e->d_name); dm_rd(pth, b, sizeof b); dm_push(17, b); }
	if (d) closedir(d);
	f = fopen("/proc/asound/cards", "r");                                                      /* sound cards, USB ones included */
	while (f && fgets(l, sizeof l, f)) { char *c1 = strstr(l, "]: "); if (c1) { c1 += 3; c1[strcspn(c1, "\n")] = 0; char *dash = strstr(c1, " - "); dm_push(12, dash ? dash + 3 : c1); } }
	if (f) fclose(f);
	d = opendir("/sys/class/net");                                                             /* virtual network adapters (physical ones come from PCI) */
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.' || !strcmp(e->d_name, "lo")) continue; snprintf(pth, sizeof pth, "/sys/class/net/%s/device", e->d_name);
		if (access(pth, F_OK) == 0) continue; char nn[160]; snprintf(nn, sizeof nn, "Virtual Network Adapter (%s)", e->d_name); dm_push(10, nn);
	}
	if (d) closedir(d);
	char vend[100], prod[100]; dm_rd("/sys/class/dmi/id/sys_vendor", vend, sizeof vend); dm_rd("/sys/class/dmi/id/product_name", prod, sizeof prod); char cn[220]; snprintf(cn, sizeof cn, "%s", prod[0] ? prod : "ACPI x64-based PC"); dm_push(1, cn); (void)vend;
	if (!dm_open[0] && !dm_open[1]) {}
}
#define DM_ROW 18
static int dm_rows(int *kind, int *idx) { int r = 0; if (kind) { kind[r] = -1; idx[r] = 0; } r++; if (!dm_root_open) return r;
	for (int oc = 0; oc < DM_CATS; oc++) { int c = dm_order[oc]; int cnt = 0; for (int i = 0; i < n_dmi; i++) if (dmi[i].cat == c) cnt++; if (!cnt) continue; if (kind) { kind[r] = 0; idx[r] = c; } r++;
		if (dm_open[c]) for (int i = 0; i < n_dmi; i++) if (dmi[i].cat == c) { if (kind) { kind[r] = 1; idx[r] = i; } r++; } }
	return r; }
static void dm_expander(cairo_t *cr, double cx, double cy, bool open) {
	set_page(cr); cairo_rectangle(cr, cx - 4, cy - 4, 9, 9); cairo_fill(cr); cairo_set_source_rgb(cr, 0.55, 0.57, 0.6); cairo_set_line_width(cr, 1); cairo_rectangle(cr, cx - 3.5, cy - 3.5, 8, 8); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 0.1, 0.1, 0.1); cairo_rectangle(cr, cx - 2, cy, 5, 1); cairo_fill(cr); if (!open) cairo_rectangle(cr, cx, cy - 2, 1, 5), cairo_fill(cr);
}
static void draw_devmgr(cairo_t *cr) {
	double W = G.w, H = G.h, treeTop = 53, treeBot = H - 21;
	ui_set_face(cr); cairo_paint(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 2, 0, 22); cairo_pattern_add_color_stop_rgb(g, 0, 249 / 255.0, 250 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 211 / 255.0, 218 / 255.0, 237 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 211 / 255.0, 218 / 255.0, 237 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, 2, W, 21); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, 244 / 255.0, 247 / 255.0, 252 / 255.0); cairo_rectangle(cr, 0, 23, W, 1); cairo_fill(cr);
	g = cairo_pattern_create_linear(0, 24, 0, 46); cairo_pattern_add_color_stop_rgb(g, 0, 211 / 255.0, 218 / 255.0, 237 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 225 / 255.0, 230 / 255.0, 246 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, 24, W, 23); cairo_fill(cr); cairo_pattern_destroy(g);
	static const char *mn[4] = { "File", "Action", "View", "Help" }; static const double mx[4] = { 8, 42, 93, 133 };
	for (int i = 0; i < 4; i++) ui_text(cr, ui_font, mn[i], mx[i], 4, 60, 0, 0, 0, 0, 1, false);
	cairo_surface_t *tb = cd_png("dm_toolbar"); if (tb) { cairo_set_source_surface(cr, tb, 1, 26); cairo_paint(cr); }
	set_page(cr); cairo_rectangle(cr, 0, treeTop, W, treeBot - treeTop); cairo_fill(cr);
	cairo_set_source_rgb(cr, 105 / 255.0, 105 / 255.0, 105 / 255.0); cairo_rectangle(cr, 0, treeTop - 1, W, 1); cairo_fill(cr);
	static int kind[700], idx[700]; int nr = dm_rows(kind, idx);
	cairo_save(cr); cairo_rectangle(cr, 0, treeTop, W, treeBot - treeTop); cairo_clip(cr);
	for (int r = 0; r < nr; r++) {
		double cy = 62 + r * DM_ROW - dm_scroll; if (cy < treeTop - 10 || cy > treeBot + 10) continue; double ty = cy - 8;
		bool sel = dm_sel == r;
		if (kind[r] == -1) {
			dm_expander(cr, 14, cy, dm_root_open); cairo_surface_t *ic = cd_png("dm_computer"); if (ic) { cairo_set_source_surface(cr, ic, 22, cy - 8); cairo_paint(cr); }
			char hn[100] = "localhost"; if (gethostname(hn, sizeof hn) != 0) snprintf(hn, sizeof hn, "localhost"); for (char *c = hn; *c; c++) *c = toupper(*c); int tw = ui_text_width(ui_font, hn);
			if (sel) { cairo_set_source_rgb(cr, 0.2, 0.55, 0.95); cairo_rectangle(cr, 42, ty + 1, tw + 4, 16); cairo_fill(cr); }
			ui_text(cr, ui_font, hn, 44, ty, 400, 0, sel ? 1 : 0, sel ? 1 : 0, sel ? 1 : 0, 1, false);
		} else if (kind[r] == 0) {
			int c = idx[r]; dm_expander(cr, 31, cy, dm_open[c]); cairo_surface_t *ic = cd_png(dm_cat[c].icon); if (ic) { cairo_set_source_surface(cr, ic, 40, cy - 8); cairo_paint(cr); }
			int tw = ui_text_width(ui_font, dm_cat[c].name); if (sel) { cairo_set_source_rgb(cr, 0.2, 0.55, 0.95); cairo_rectangle(cr, 60, ty + 1, tw + 4, 16); cairo_fill(cr); }
			ui_text(cr, ui_font, dm_cat[c].name, 62, ty, 500, 0, sel ? 1 : 0, sel ? 1 : 0, sel ? 1 : 0, 1, false);
		} else {
			int i = idx[r]; cairo_surface_t *ic = cd_png(dm_cat[dmi[i].cat].icon); if (ic) { cairo_set_source_surface(cr, ic, 58, cy - 8); cairo_paint(cr); }
			int tw = ui_text_width(ui_font, dmi[i].name); if (sel) { cairo_set_source_rgb(cr, 0.2, 0.55, 0.95); cairo_rectangle(cr, 78, ty + 1, tw + 4, 16); cairo_fill(cr); }
			ui_text(cr, ui_font, dmi[i].name, 80, ty, W - 100, 0, sel ? 1 : 0, sel ? 1 : 0, sel ? 1 : 0, 1, false);
		}
	}
	cairo_restore(cr);
	cairo_set_source_rgb(cr, 241 / 255.0, 237 / 255.0, 237 / 255.0); cairo_rectangle(cr, 0, treeBot, W, H - treeBot); cairo_fill(cr);
	cairo_set_source_rgb(cr, 215 / 255.0, 215 / 255.0, 215 / 255.0); cairo_rectangle(cr, W - 220, treeBot + 2, 1, 17); cairo_rectangle(cr, W - 87, treeBot + 2, 1, 17); cairo_fill(cr);
}
static void dm_open_props(int itemrow);
static void dm_click(uint32_t t) {
	static int kind[700], idx[700]; static uint32_t last_t; static int last_r = -1;
	if (py >= 26 && py < 46 && px > 100 && px < 160 && dm_sel >= 0) { dm_open_props(dm_sel); return; }       /* the toolbar's Properties button */
	if (py >= 26 && py < 46 && px > 62 && px < 85) { dm_load(); return; }                                     /* Scan for hardware changes */
	int nr = dm_rows(kind, idx); int r = (int)floor((py - 62 + DM_ROW / 2 + dm_scroll) / DM_ROW); if (py < 53 || r < 0 || r >= nr) return;
	if (r == last_r && t - last_t < (uint32_t)ui_double_click_ms() && kind[r] == 1) { dm_open_props(r); last_r = -1; return; }
	last_r = r; last_t = t;
	dm_sel = r;
	if (kind[r] == -1 && px >= 9 && px <= 19) dm_root_open = !dm_root_open; else if (kind[r] == 0 && px >= 26 && px <= 36) dm_open[idx[r]] = !dm_open[idx[r]];
}

/* a device's Properties (General / Driver / Details), opened as its own window: wayhorn-explorer --devprops NAME CATEGORY ICON MANUFACTURER LOCATION */
static void dp_load(void) {                                            /* the driver and resources of a PCI device, from sysfs and modinfo */
	struct utsname un; uname(&un); snprintf(dp_ver, sizeof dp_ver, "%s", un.release); snprintf(dp_date, sizeof dp_date, "Not available"); snprintf(dp_prov, sizeof dp_prov, "%s", dp_mfr[0] ? dp_mfr : "Linux kernel");
	if (!dp_slot[0]) return;
	char pth[300], lk[300]; snprintf(pth, sizeof pth, "/sys/bus/pci/devices/%s/driver", dp_slot);
	ssize_t n = readlink(pth, lk, sizeof lk - 1); if (n > 0) { lk[n] = 0; char *b = strrchr(lk, '/'); snprintf(dp_drv, sizeof dp_drv, "%s", b ? b + 1 : lk); }
	if (dp_drv[0]) {
		char cmd[200], l[300]; snprintf(cmd, sizeof cmd, "modinfo -F version %s 2>/dev/null; modinfo -F filename %s 2>/dev/null", dp_drv, dp_drv); FILE *f = popen(cmd, "r"); char v[100] = "", fn[300] = "";
		if (f) { char *l1 = fgets(l, sizeof l, f); if (l1) { l[strcspn(l, "\n")] = 0; if (l[0] == '/') snprintf(fn, sizeof fn, "%s", l); else { snprintf(v, sizeof v, "%s", l); if (fgets(l, sizeof l, f)) { l[strcspn(l, "\n")] = 0; snprintf(fn, sizeof fn, "%s", l); } } } pclose(f); }
		if (v[0]) snprintf(dp_ver, sizeof dp_ver, "%s", v);
		struct stat st; if (fn[0] && stat(fn, &st) == 0) { struct tm tm; localtime_r(&st.st_mtime, &tm); strftime(dp_date, sizeof dp_date, "%Y-%m-%d", &tm); }
	}
	char l[200]; snprintf(pth, sizeof pth, "/sys/bus/pci/devices/%s/irq", dp_slot); FILE *f = fopen(pth, "r");
	if (f) { if (fgets(l, sizeof l, f) && atoi(l) > 0 && n_dpres < 40) { dp_res[n_dpres].kind = 0; snprintf(dp_res[n_dpres++].val, 96, "%d", atoi(l)); } fclose(f); }
	snprintf(pth, sizeof pth, "/sys/bus/pci/devices/%s/resource", dp_slot); f = fopen(pth, "r");
	while (f && fgets(l, sizeof l, f) && n_dpres < 40) { unsigned long long a1, a2, fl; if (sscanf(l, "%llx %llx %llx", &a1, &a2, &fl) != 3 || (!a1 && !a2)) continue;
		dp_res[n_dpres].kind = (fl & 0x100) ? 1 : 2; if (fl & 0x100) snprintf(dp_res[n_dpres++].val, 96, "%04llX - %04llX", a1, a2); else snprintf(dp_res[n_dpres++].val, 96, "%08llX - %08llX", a1, a2); }
	if (f) fclose(f);
}
/* ---- Driver File Details, Update Driver Software, Disable / Enable (ideas from linux-devmgmt: modinfo, a block list of drivers that must stay on, a modprobe.d blacklist written with pkexec) ---- */
static char dd_field[48][40], dd_val[48][160]; static int n_dd;
static void dd_load(void) {
	n_dd = 0; char cmd[200], l[400]; if (!dp_drv[0] || strspn(dp_drv, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != strlen(dp_drv)) { snprintf(dd_field[0], 40, "module"); snprintf(dd_val[0], 160, "(built into the kernel)"); n_dd = 1; return; }
	snprintf(cmd, sizeof cmd, "modinfo -- %s 2>/dev/null", dp_drv); FILE *f = popen(cmd, "r");
	while (f && fgets(l, sizeof l, f) && n_dd < 48) { char *c = strchr(l, ':'); if (!c) continue; *c = 0; c++; while (*c == ' ') c++; c[strcspn(c, "\n")] = 0; if (!l[0]) continue; snprintf(dd_field[n_dd], 40, "%s", l); snprintf(dd_val[n_dd++], 160, "%s", c); }
	if (f) pclose(f);
	if (!n_dd) { snprintf(dd_field[0], 40, "module"); snprintf(dd_val[0], 160, "(built into the kernel)"); n_dd = 1; }
}
static void draw_drvdetails(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	ui_text(cr, ui_font, "The following driver files are installed for this device:", 14, 14, 390, 0, 0, 0, 0, 1, false);
	set_page(cr); cairo_rectangle(cr, 14.5, 38.5, 380, 320); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
	cairo_save(cr); cairo_rectangle(cr, 15, 39, 379, 319); cairo_clip(cr);
	for (int i = 0; i < n_dd; i++) { double y = 44 + i * 18 - dp_scroll; if (y < 30 || y > 360) continue; ui_text(cr, ui_font, dd_field[i], 22, y, 100, 0, 0.3, 0.3, 0.3, 1, false); ui_text(cr, ui_font, dd_val[i], 125, y, 262, 0, 0, 0, 0, 1, false); }
	cairo_restore(cr);
	cd_ok = (struct rect){ 322, 380, 75, 23 }; cd_cancel = (struct rect){ 0, 0, 0, 0 }; cd_pushbtn(cr, cd_ok, "OK", true);
}
static void draw_drvupdate(cairo_t *cr) {
	set_page(cr); cairo_rectangle(cr, 0, 0, 560, 245); cairo_fill(cr);
	ui_set_face(cr); cairo_rectangle(cr, 0, 245, 560, 55); cairo_fill(cr); cairo_set_source_rgb(cr, 0.84, 0.84, 0.86); cairo_rectangle(cr, 0, 245, 560, 1); cairo_fill(cr);
	ui_text(cr, "Segoe UI 12", "How do you want to search for driver software?", 28, 24, 500, 0, LNK2, 1, false);
	static const char *t[2] = { "Search automatically for updated driver software", "Browse my computer for driver software" };
	static const char *d[2] = { "Windows will search your computer and the Internet for the latest driver software for your device.", "Locate and install driver software manually." };
	struct rect *rr[2] = { &du_auto, &du_browse };
	for (int i = 0; i < 2; i++) { *rr[i] = (struct rect){ 24, 70 + i * 82, 512, 68 }; if (inr(*rr[i], px, py)) ui_glass_hover(cr, rr[i]->x, rr[i]->y, rr[i]->w, rr[i]->h, 3, 0);
		cairo_set_source_rgb(cr, 0.1, 0.5, 0.2); cairo_move_to(cr, 40, rr[i]->y + 14); cairo_line_to(cr, 52, rr[i]->y + 21); cairo_line_to(cr, 40, rr[i]->y + 28); cairo_close_path(cr); cairo_fill(cr);
		ui_text(cr, "Segoe UI 11", t[i], 64, rr[i]->y + 10, 460, 0, 0, 51 / 255.0, 102 / 255.0, 1, false); ui_text(cr, ui_font, d[i], 64, rr[i]->y + 34, 460, 0, 0, 0, 0, 1, false); }
	cd_cancel = (struct rect){ 468, 262, 75, 23 }; cd_ok = (struct rect){ 0, 0, 0, 0 }; cd_pushbtn(cr, cd_cancel, "Cancel", true);
}
static bool drv_protected(const char *d) {
	static const char *b[] = { "amdgpu", "radeon", "nouveau", "i915", "xe", "nvidia", "nvidia_drm", "nvidia_modeset", "ast", "mgag200", "efifb", "vesafb", "simpledrm", "nvme", "ahci", "sd_mod", "usb_storage", "libata", "virtio_blk", "mmc_block", "xhci_hcd", "ehci_hcd", "ohci_hcd", "uhci_hcd", "i8042", "atkbd", "psmouse", "usbhid", "hid_generic", "acpi", "acpi_cpufreq", "battery", "ac", "thermal", "processor", "intel_pstate", "dm_mod", "md_mod", "virtio_net", "bluetooth", "snd_hda_intel", "r8169", "igc", "e1000e", "iwlwifi", "mt7921e", "rtw89_pci", "ath11k_pci" };
	for (unsigned i = 0; i < sizeof b / sizeof *b; i++) if (!strcmp(d, b[i])) return true; return false;
}
static bool drv_blacklisted(const char *d) { FILE *f = fopen("/etc/modprobe.d/wayhorn-devmgr.conf", "r"); char l[200], want[120]; snprintf(want, sizeof want, "blacklist %s", d); bool r = false; while (f && fgets(l, sizeof l, f)) { l[strcspn(l, "\n")] = 0; if (!strcmp(l, want)) r = true; } if (f) fclose(f); return r; }
static void drv_toggle(void) {
	if (!dp_drv[0] || strspn(dp_drv, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != strlen(dp_drv)) return;
	bool off = drv_blacklisted(dp_drv); char cmd[900];
	if (!off && drv_protected(dp_drv)) { snprintf(cmd, sizeof cmd, "wayhorn-dialog --warning --title='Device Manager' --text='Disabling this device could leave your computer without a display, disk, input or network, so it is not allowed.' 2>/dev/null"); if (system(cmd)) {} return; }
	snprintf(cmd, sizeof cmd, "wayhorn-dialog --question --title='Device Manager' --text='%s' 2>/dev/null", off ? "Enable this device?" : "Disabling this device will cause it to stop functioning. Do you really want to disable it? The change applies from the next start-up."); if (system(cmd) != 0) return;
	if (off) snprintf(cmd, sizeof cmd, "pkexec sh -c \"grep -vx 'blacklist %s' /etc/modprobe.d/wayhorn-devmgr.conf > /etc/modprobe.d/wayhorn-devmgr.conf.new; mv /etc/modprobe.d/wayhorn-devmgr.conf.new /etc/modprobe.d/wayhorn-devmgr.conf\"", dp_drv);
	else snprintf(cmd, sizeof cmd, "pkexec sh -c \"echo 'blacklist %s' >> /etc/modprobe.d/wayhorn-devmgr.conf\"", dp_drv);
	if (system(cmd)) {}
}
static void dp_click(void) {
	char cmd[300];
	if (cd_tab != 1) return;
	if (inr((struct rect){ 20, 214, 110, 23 }, px, py)) { snprintf(cmd, sizeof cmd, "wayhorn-explorer --drvdetails '%s' &", dp_drv[0] ? dp_drv : "(kernel)"); if (system(cmd)) {} }
	else if (inr((struct rect){ 20, 254, 110, 23 }, px, py)) { if (system("wayhorn-explorer --drvupdate &")) {} }
	else if (dp_drv[0] && inr((struct rect){ 20, 334, 110, 23 }, px, py)) drv_toggle();
}
static void draw_devprops(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	static const char *tn[4] = { "General", "Driver", "Details", "Resources" }; cd_tabs(cr, tn, 4, 367, 391);
	cairo_surface_t *ic = cd_png(dp_icon); if (ic) { cairo_set_source_surface(cr, ic, 20, 44); cairo_paint(cr); }
	ui_text(cr, ui_font, dp_name, 62, 50, 290, 0, 0, 0, 0, 1, false);
	cairo_set_source_rgb(cr, 0.82, 0.82, 0.84); cairo_rectangle(cr, 14, 80, 339, 1); cairo_fill(cr); set_page(cr); cairo_rectangle(cr, 14, 81, 339, 1); cairo_fill(cr);
	if (cd_tab == 0) {
		static const char *lb[3] = { "Device type:", "Manufacturer:", "Location:" }; const char *vl[3] = { dp_cat, dp_mfr[0] ? dp_mfr : "Unknown", dp_loc[0] ? dp_loc : "Unknown" };
		for (int i = 0; i < 3; i++) { ui_text(cr, ui_font, lb[i], 20, 96 + i * 23, 90, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, vl[i], 120, 96 + i * 23, 230, 0, 0, 0, 0, 1, false); }
		cd_group(cr, "Device status", 14, 190, 339, 140);
		ui_text(cr, ui_font, "This device is working properly.", 24, 206, 320, 0, 0, 0, 0, 1, false);
		cd_pushbtn(cr, (struct rect){ 242, 296, 104, 23 }, "Troubleshoot...", false);
		ui_text(cr, ui_font, "Device usage:", 14, 350, 200, 0, 0, 0, 0, 1, false);
		ui_combo_frame(cr, 14, 368, 339, 22, true, false, false); ui_text(cr, ui_font, "Use this device (enable)", 20, 371, 300, 0, 0, 0, 0, 1, false);
	} else if (cd_tab == 1) {
		static const char *lb[4] = { "Driver Provider:", "Driver Date:", "Driver Version:", "Digital Signer:" };
		const char *vl[4] = { dp_prov, dp_date, dp_ver, "Linux Kernel" };
		for (int i = 0; i < 4; i++) { ui_text(cr, ui_font, lb[i], 20, 96 + i * 23, 110, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, vl[i], 140, 96 + i * 23, 212, 0, 0, 0, 0, 1, false); }
		if (dp_drv[0]) ui_text(cr, ui_font, dp_drv, 140, 96 + 4 * 23, 212, 0, 0.3, 0.3, 0.3, 1, false), ui_text(cr, ui_font, "Kernel module:", 20, 96 + 4 * 23, 110, 0, 0, 0, 0, 1, false);
		static const char *bn[5] = { "Driver Details", "Update Driver...", "Roll Back Driver", "Disable", "Uninstall" }; bool offd = dp_drv[0] && drv_blacklisted(dp_drv); bn[3] = offd ? "Enable" : "Disable";
		static const char *bd[5] = { "To view details about the driver files.", "To update the driver software for this device.", "If the device fails after updating the driver, roll back to the previously installed driver.", "Disables the selected device.", "To uninstall the driver (Advanced)." };
		for (int i = 0; i < 5; i++) { double y = 214 + i * 40; cd_pushbtn(cr, (struct rect){ 20, y, 110, 23 }, bn[i], i < 2 || (i == 3 && dp_drv[0])); ui_text(cr, ui_font, bd[i], 140, y + 3, 212, 0, 0, 0, 0, 1, false); }
	} else if (cd_tab == 2) {
		ui_text(cr, ui_font, "Property", 20, 96, 100, 0, 0, 0, 0, 1, false); ui_combo_frame(cr, 20, 114, 333, 22, true, false, false); ui_text(cr, ui_font, "Device Description", 26, 117, 300, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "Value", 20, 150, 100, 0, 0, 0, 0, 1, false);
		set_page(cr); cairo_rectangle(cr, 20.5, 168.5, 332, 200); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		ui_text(cr, ui_font, dp_name, 26, 174, 320, 0, 0, 0, 0, 1, false);
	} else {
		ui_text(cr, ui_font, "Resource settings:", 20, 96, 200, 0, 0, 0, 0, 1, false);
		set_page(cr); cairo_rectangle(cr, 20.5, 114.5, 332, 130); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		cairo_save(cr); cairo_rectangle(cr, 21, 115, 331, 129); cairo_clip(cr);
		ui_text(cr, ui_font, "Resource type", 28, 119, 120, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Setting", 150, 119, 120, 0, 0, 0, 0, 1, false); cairo_set_source_rgb(cr, 0.85, 0.85, 0.87); cairo_rectangle(cr, 21, 138, 331, 1); cairo_rectangle(cr, 142, 115, 1, 23); cairo_fill(cr);
		static const char *kn[3] = { "IRQ", "I/O Range", "Memory Range" }; static const double kc[3][3] = { { 0.86, 0.6, 0.1 }, { 0.15, 0.6, 0.2 }, { 0.4, 0.35, 0.75 } };
		for (int i = 0; i < n_dpres; i++) { double y = 142 + i * 18 - dp_scroll; if (y < 130 || y > 240) continue; cairo_set_source_rgb(cr, kc[dp_res[i].kind][0], kc[dp_res[i].kind][1], kc[dp_res[i].kind][2]); cairo_rectangle(cr, 26, y + 3, 9, 9); cairo_fill(cr);
			ui_text(cr, ui_font, kn[dp_res[i].kind], 40, y, 100, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, dp_res[i].val, 150, y, 200, 0, 0, 0, 0, 1, false); }
		if (!n_dpres) ui_text(cr, ui_font, "No resources are used by this device.", 28, 146, 300, 0, 0.3, 0.3, 0.3, 1, false);
		cairo_restore(cr);
		ui_text(cr, ui_font, "Setting based on:", 20, 262, 150, 0, 0.5, 0.5, 0.5, 1, false); ui_combo_frame(cr, 140, 258, 212, 22, false, false, false);
		cd_pushbtn(cr, (struct rect){ 242, 290, 110, 23 }, "Change Setting...", false);
		ui_text(cr, ui_font, "Conflicting device list:", 20, 326, 200, 0, 0, 0, 0, 1, false);
		set_page(cr); cairo_rectangle(cr, 20.5, 344.5, 332, 36); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		ui_text(cr, ui_font, "No conflicts.", 26, 350, 300, 0, 0, 0, 0, 1, false);
	}
	cd_ok = (struct rect){ 197, 428, 75, 23 }; cd_cancel = (struct rect){ 278, 428, 75, 23 };
	cd_pushbtn(cr, cd_ok, "OK", true); cd_pushbtn(cr, cd_cancel, "Cancel", true);
}
static void dm_open_props(int itemrow) {
	static int kind[700], idx[700]; int nr = dm_rows(kind, idx); if (itemrow < 0 || itemrow >= nr || kind[itemrow] != 1) return;
	struct dmitem *d = &dmi[idx[itemrow]]; char *argv2[] = { "wayhorn-explorer", "--devprops", d->name, (char *)dm_cat[d->cat].name, (char *)dm_cat[d->cat].icon, d->mfr, d->loc, d->slot, NULL };
	g_spawn_async(NULL, argv2, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
}

/* the kernel driver bound to the selected device (PCI ones; "" otherwise) */
static const char *dm_sel_driver(void) {
	static char drv[80]; drv[0] = 0; static int kind[700], idx[700]; int nr = dm_rows(kind, idx);
	if (dm_sel < 0 || dm_sel >= nr || kind[dm_sel] != 1 || !dmi[idx[dm_sel]].slot[0]) return drv;
	char pth[300], lk[300]; snprintf(pth, sizeof pth, "/sys/bus/pci/devices/%s/driver", dmi[idx[dm_sel]].slot);
	ssize_t n = readlink(pth, lk, sizeof lk - 1); if (n > 0) { lk[n] = 0; char *b = strrchr(lk, '/'); snprintf(drv, sizeof drv, "%s", b ? b + 1 : lk); }
	return drv;
}

/* ---- Folder Options (control folders): General, View and Search tabs from the VM; settings live in ~/.config/wayhorn/explorer.ini.
 * Honoured by Explorer: show_hidden (hidden files) and single_click (open on one click); the rest are stored only. ---- */
static const struct { const char *key; int def; } fo_keys[] = { { "classic_folders", 0 }, { "own_window", 0 }, { "single_click", 0 }, { "underline_always", 0 }, { "always_icons", 0 }, { "always_menus", 0 }, { "thumb_icon", 1 }, { "tip_size", 1 }, { "simple_nav", 1 }, { "full_path", 0 }, { "show_hidden", 0 }, { "hide_ext", 1 }, { "hide_system", 1 }, { "separate_process", 0 }, { "remember_views", 1 }, { "restore_windows", 0 }, { "drive_letters", 1 }, { "ntfs_color", 1 }, { "popup_desc", 1 }, { "preview_handlers", 1 }, { "check_boxes", 0 }, { "sharing_wizard", 1 }, { "what_search", 0 }, { "sub_folders", 1 }, { "partial", 1 }, { "natural", 0 }, { "no_index", 0 }, { "sys_dirs", 0 }, { "compressed", 0 }, { "folders_open", 0 }, { "links_h", -1 } };
#define FO_N ((int)(sizeof fo_keys / sizeof *fo_keys))
static int fo_val[FO_N]; static bool fo_loaded;
static int fo_idx(const char *k) { for (int i = 0; i < FO_N; i++) if (!strcmp(fo_keys[i].key, k)) return i; return 0; }
static void fo_path(char *o, size_t n) { snprintf(o, n, "%s/wayhorn/explorer.ini", g_get_user_config_dir()); }
static void fo_load(void) {
	for (int i = 0; i < FO_N; i++) fo_val[i] = fo_keys[i].def;
	char pth[600], l[128]; fo_path(pth, sizeof pth); FILE *f = fopen(pth, "r");
	while (f && fgets(l, sizeof l, f)) { char *eq = strchr(l, '='); if (!eq) continue; *eq = 0; for (int i = 0; i < FO_N; i++) if (!strcmp(fo_keys[i].key, l)) fo_val[i] = atoi(eq + 1); }
	if (f) fclose(f); fo_loaded = true;
}
static void fo_save(void) {
	char pth[600], dir[600]; snprintf(dir, sizeof dir, "%s/wayhorn", g_get_user_config_dir()); mkdir(dir, 0755); fo_path(pth, sizeof pth); FILE *f = fopen(pth, "w"); if (!f) return;
	for (int i = 0; i < FO_N; i++) fprintf(f, "%s=%d\n", fo_keys[i].key, fo_val[i]); fclose(f);
}
static int fo_get_int(const char *k) { if (!fo_loaded) fo_load(); return fo_val[fo_idx(k)]; }
/* Folder Options > "Hide extensions for known file types" (on by default, as in Vista): where an entry's extension starts
   when it is hidden, else 0. A type is known when the name alone gives a sure content type (not just "some data"). */
static size_t ext_hidden_at(const struct entry *e) {
	if (!e || e->dir || !e->name || !fo_get_int("hide_ext")) return 0;
	const char *dot = strrchr(e->name, '.');
	if (!dot || dot == e->name || !dot[1]) return 0;
	static GHashTable *known;                                    /* extension -> 1 known, 2 not */
	if (!known) known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	char *low = g_ascii_strdown(dot, -1);
	int k = GPOINTER_TO_INT(g_hash_table_lookup(known, low));
	if (!k) {
		gboolean unc = TRUE; char *ct = g_content_type_guess(e->name, NULL, 0, &unc);
		/* any registered extension counts, as in Vista: "uncertain" only means two types share it (.png: png and apng) */
		k = ct && strcmp(ct, "application/octet-stream") && !g_content_type_is_unknown(ct) ? 1 : 2; (void)unc;
		g_free(ct); g_hash_table_insert(known, low, GINT_TO_POINTER(k));
	} else g_free(low);
	return k == 1 ? (size_t)(dot - e->name) : 0;
}
static const char *shown_name(const struct entry *e) {        /* the name as the views show it */
	static char buf[4][256]; static int b;
	size_t at = ext_hidden_at(e);
	if (!at) return e->name;
	b = (b + 1) % 4; snprintf(buf[b], sizeof buf[b], "%.*s", (int)at, e->name);
	return buf[b];
}
static void nav_save(void) {                                             /* the Folders bar: open or not, and where it was dragged */
	fo_load(); fo_val[fo_idx("folders_open")] = folders_open; fo_val[fo_idx("links_h")] = (int)links_h; fo_save();
}
static int fo_tab; static double fo_scroll; static bool fo_dirty;
static struct fohit { struct rect r; int kind, key, val; } fo_hit[80]; static int n_fohit;
static struct rect fo_ok, fo_cancel, fo_apply;
static void fo_add(struct rect r, int kind, const char *key, int val) { if (n_fohit < 80) fo_hit[n_fohit++] = (struct fohit){ r, kind, fo_idx(key), val }; }
static void fo_radio(cairo_t *cr, double x, double y, const char *key, int val, const char *label, bool en) {
	bool on = fo_val[fo_idx(key)] == val; struct rect r = { x - 2, y - 1, ui_text_width(ui_font, label) + 26, 17 };
	ui_radio(cr, x, y, on, en, en && inr(r, px, py), false); ui_text(cr, ui_font, label, x + 15, y - 2, 330, 0, en ? 0 : 0.55, en ? 0 : 0.55, en ? 0 : 0.55, 1, false); if (en) fo_add(r, 1, key, val);
}
static void fo_check(cairo_t *cr, double x, double y, const char *key, const char *label) {
	bool on = fo_val[fo_idx(key)] != 0; struct rect r = { x - 2, y - 1, ui_text_width(ui_font, label) + 26, 17 };
	ui_checkbox(cr, x, y, on, true, inr(r, px, py), false); ui_text(cr, ui_font, label, x + 17, y - 2, 330, 0, 0, 0, 0, 1, false); fo_add(r, 2, key, 0);
}
static void fo_defaults(void) { for (int i = 0; i < FO_N; i++) { bool mine = fo_tab == 0 ? (i <= 3) : fo_tab == 1 ? (i >= 4 && i <= 21) : (i >= 22); if (mine) fo_val[i] = fo_keys[i].def; } fo_dirty = true; }
static struct rect fo_restore;
static void draw_pwadv(cairo_t *cr);
static void draw_folderopts(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); n_fohit = 0;
	static const char *tn[3] = { "General", "View", "Search" }; cd_tabs(cr, tn, 3, 364, 377);
	if (fo_tab == 0) {
		cd_group(cr, "Tasks", 19, 46, 338, 52); fo_radio(cr, 70, 58, "classic_folders", 0, "Show preview and filters", true); fo_radio(cr, 70, 77, "classic_folders", 1, "Use Windows classic folders", true);
		cd_group(cr, "Browse folders", 19, 118, 338, 54); fo_radio(cr, 70, 132, "own_window", 0, "Open each folder in the same window", true); fo_radio(cr, 70, 150, "own_window", 1, "Open each folder in its own window", true);
		cd_group(cr, "Click items as follows", 19, 191, 338, 90); bool sc = fo_val[fo_idx("single_click")];
		fo_radio(cr, 70, 206, "single_click", 1, "Single-click to open an item (point to select)", true); fo_radio(cr, 92, 223, "underline_always", 1, "Underline icon titles consistent with my browser", sc); fo_radio(cr, 92, 241, "underline_always", 0, "Underline icon titles only when I point at them", sc); fo_radio(cr, 70, 259, "single_click", 0, "Double-click to open an item (single-click to select)", true);
		fo_restore = (struct rect){ 251, 297, 106, 21 }; cd_pushbtn(cr, fo_restore, "Restore Defaults", true);
		ui_text(cr, ui_font, "How do I change folder options?", 19, 366, 250, 0, 0, 0.3, 0.7, 1, false); cairo_set_source_rgb(cr, 0, 0.3, 0.7); cairo_rectangle(cr, 19, 381, ui_text_width(ui_font, "How do I change folder options?"), 1); cairo_fill(cr);
	} else if (fo_tab == 1) {
		cd_group(cr, "Folder views", 25, 44, 329, 80);
		ui_text(cr, ui_font, "You can apply the view (such as Details or Icons) that", 92, 52, 260, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "you are using for this folder to all folders of this type.", 92, 65, 260, 0, 0, 0, 0, 1, false);
		cd_pushbtn(cr, (struct rect){ 93, 88, 113, 21 }, "Apply to Folders", false); cd_pushbtn(cr, (struct rect){ 224, 88, 113, 21 }, "Reset Folders", true);
		ui_text(cr, ui_font, "Advanced settings:", 24, 142, 200, 0, 0, 0, 0, 1, false);
		set_page(cr); cairo_rectangle(cr, 24.5, 160.5, 329, 194); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.67, 0.69, 0.72); cairo_stroke(cr);
		struct { int t; const char *key; int val; const char *label; } rows[] = {
			{ 0, NULL, 0, "Files and Folders" }, { 1, "always_icons", 0, "Always show icons, never thumbnails" }, { 1, "always_menus", 0, "Always show menus" }, { 1, "thumb_icon", 0, "Display file icon on thumbnails" }, { 1, "tip_size", 0, "Display file size information in folder tips" }, { 1, "simple_nav", 0, "Display simple folder view in Navigation pane" }, { 1, "full_path", 0, "Display the full path in the title bar (Classic folders only)" },
			{ 3, NULL, 0, "Hidden files and folders" }, { 2, "show_hidden", 0, "Do not show hidden files and folders" }, { 2, "show_hidden", 1, "Show hidden files and folders" },
			{ 1, "hide_ext", 0, "Hide extensions for known file types" }, { 1, "hide_system", 0, "Hide protected operating system files (Recommended)" }, { 1, "separate_process", 0, "Launch folder windows in a separate process" }, { 1, "remember_views", 0, "Remember each folder's view settings" }, { 1, "restore_windows", 0, "Restore previous folder windows at logon" }, { 1, "drive_letters", 0, "Show drive letters" }, { 1, "ntfs_color", 0, "Show encrypted or compressed NTFS files in color" }, { 1, "popup_desc", 0, "Show pop-up description for folder and desktop items" }, { 1, "preview_handlers", 0, "Show preview handlers in preview pane" }, { 1, "check_boxes", 0, "Use check boxes to select items" }, { 1, "sharing_wizard", 0, "Use Sharing Wizard (Recommended)" } };
		int nrow = sizeof rows / sizeof *rows; cairo_save(cr); cairo_rectangle(cr, 25, 161, 312, 192); cairo_clip(cr);
		for (int i = 0; i < nrow; i++) { double y = 163 + i * 16 - fo_scroll; if (y < 150 || y > 360) continue;
			if (rows[i].t == 0 || rows[i].t == 3) { draw_icon(cr, "folder", 16, rows[i].t == 0 ? 28 : 45, y - 1); ui_text(cr, ui_font, rows[i].label, rows[i].t == 0 ? 47 : 64, y - 1, 280, 0, 0, 0, 0, 1, false); }
			else if (rows[i].t == 1) fo_check(cr, 49, y, rows[i].key, rows[i].label); else fo_radio(cr, 72, y, rows[i].key, rows[i].val, rows[i].label, true); }
		cairo_restore(cr);
		double mx = fmax(0, nrow * 16 - 190), sbH = 192, th = fmax(24, sbH * 190 / (nrow * 16)), ty = 161 + (mx > 0 ? fo_scroll / mx * (sbH - th) : 0);
		cairo_set_source_rgb(cr, 0.93, 0.93, 0.94); cairo_rectangle(cr, 338, 161, 15, 192); cairo_fill(cr); cairo_set_source_rgb(cr, 0.75, 0.78, 0.84); cairo_rectangle(cr, 339.5, ty + 0.5, 12, th); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.5, 0.55, 0.65); cairo_stroke(cr);
		fo_restore = (struct rect){ 249, 371, 105, 21 }; cd_pushbtn(cr, fo_restore, "Restore Defaults", true);
	} else {
		cd_group(cr, "What to search", 19, 46, 345, 86);
		fo_radio(cr, 37, 58, "what_search", 0, "In indexed locations, search filenames and contents", true); ui_text(cr, ui_font, "In non-indexed locations, search file names only", 52, 71, 300, 0, 0, 0, 0, 1, false);
		fo_radio(cr, 37, 90, "what_search", 1, "Always search file names and contents (might be slow)", true); fo_radio(cr, 37, 108, "what_search", 2, "Always search file names only", true);
		cd_group(cr, "How to search", 19, 152, 345, 103); fo_check(cr, 37, 164, "sub_folders", "Include subfolders when typing in the Search box"); fo_check(cr, 37, 182, "partial", "Find partial matches"); fo_check(cr, 37, 200, "natural", "Use natural language search"); fo_check(cr, 37, 217, "no_index", "Don't use the Index when searching the file system (might"); ui_text(cr, ui_font, "be slow)", 54, 231, 100, 0, 0, 0, 0, 1, false);
		cd_group(cr, "When searching non-indexed locations", 19, 276, 345, 54); fo_check(cr, 37, 287, "sys_dirs", "Include system directories"); fo_check(cr, 37, 305, "compressed", "Include compressed files (ZIP, CAB...)");
		fo_restore = (struct rect){ 250, 343, 105, 21 }; cd_pushbtn(cr, fo_restore, "Restore Defaults", true);
	}
	fo_ok = (struct rect){ 136, 414, 73, 21 }; fo_cancel = (struct rect){ 217, 414, 73, 21 }; fo_apply = (struct rect){ 297, 414, 73, 21 };
	bool ho = inr(fo_ok, px, py), hc = inr(fo_cancel, px, py), ha = fo_dirty && inr(fo_apply, px, py);
	ui_button_frame(cr, fo_ok.x, fo_ok.y, 73, 21, ui_button_state(true, ho, ho && mouse_down, true)); ui_text_mn(cr, ui_font, "OK", fo_ok.x, fo_ok.y + 3, 73, 1, 0, 0, 0, 1, false);
	ui_button_frame(cr, fo_cancel.x, fo_cancel.y, 73, 21, ui_button_state(true, hc, hc && mouse_down, false)); ui_text_mn(cr, ui_font, "Cancel", fo_cancel.x, fo_cancel.y + 3, 73, 1, 0, 0, 0, 1, false);
	ui_button_frame(cr, fo_apply.x, fo_apply.y, 73, 21, ui_button_state(fo_dirty, ha, ha && mouse_down, false)); ui_text_mn(cr, ui_font, "Apply", fo_apply.x, fo_apply.y + 3, 73, 1, fo_dirty ? 0 : 0.55, fo_dirty ? 0 : 0.55, fo_dirty ? 0 : 0.55, 1, false);
}
static void fo_click(void) {
	for (int i = 0; i < 3; i++) if (inr(cd_tabr[i], px, py)) { fo_tab = i; return; }
	if (inr(fo_ok, px, py)) { if (fo_dirty) fo_save(); G.running = false; return; }
	if (inr(fo_cancel, px, py)) { G.running = false; return; }
	if (fo_dirty && inr(fo_apply, px, py)) { fo_save(); fo_dirty = false; return; }
	if (inr(fo_restore, px, py)) { fo_defaults(); return; }
	for (int i = n_fohit - 1; i >= 0; i--) if (inr(fo_hit[i].r, px, py)) { if (fo_hit[i].kind == 1) fo_val[fo_hit[i].key] = fo_hit[i].val; else fo_val[fo_hit[i].key] = !fo_val[fo_hit[i].key]; fo_dirty = true; return; }
}

#include "darken_off.h"
