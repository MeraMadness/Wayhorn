/* Performance Information and Tools (wayhorn-explorer --performance), as Vista's page (PerfCenterCPL.dll): the Windows Experience
 * Index this computer got from wayhorn-winsat (shell/winsat.h), its details and the Advanced Tools. Measured in the VM; the texts are
 * the page's own. Left out: indexing options, startup programs, defragmentation and the online links, which have nothing behind them
 * here. Included by Explorer (shell/explorer/menus.c), inside darken_on.h: the dark mode applies. */

enum { PF_MAIN, PF_DETAILS, PF_TOOLS };
static int perf_page;
static struct { struct rect r; const char *cmd; int page; } pf_link[24]; static int pf_nlink;
static struct rect pf_btn; static bool pf_btn_down; static time_t pf_seen; static double pf_scroll;

static time_t perf_mtime(void) { char p[1100]; struct stat st; winsat_path(p, sizeof p); return stat(p, &st) == 0 ? st.st_mtime : 0; }
static const struct winsat *perf_ws(void) {                              /* read again when a new rating is saved */
	static struct winsat w; static time_t t = -1; time_t m = perf_mtime();
	if (m != t) { t = m; winsat_load(&w); }
	return &w;
}
static bool perf_changed(void) { time_t m = perf_mtime(); if (m == pf_seen) return false; pf_seen = m; return true; }
static bool perf_can_back(void) { return perf_mode && perf_page != PF_MAIN; }
static bool perf_go_back(void) { if (!perf_can_back()) return false; perf_page = PF_MAIN; pf_scroll = 0; return true; }
static const char *perf_crumb(void) { return perf_page == PF_DETAILS ? "Performance details" : perf_page == PF_TOOLS ? "Advanced Tools" : NULL; }

/* the base score's square: blue with the flag behind the number; grey when it is out of date */
static void perf_tile(cairo_t *cr, double x, double y, double s, double v, bool stale) {
	char t[8]; if (v > 0) snprintf(t, sizeof t, "%.1f", v); else snprintf(t, sizeof t, "?");
	cairo_save(cr); rrect(cr, x + 0.5, y + 0.5, s - 1, s - 1, s * 0.1);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + s);
	if (stale) { cairo_pattern_add_color_stop_rgba(g, 0, 0.30, 0.30, 0.30, 1); cairo_pattern_add_color_stop_rgba(g, 0.45, 0.45, 0.45, 0.45, 1); cairo_pattern_add_color_stop_rgba(g, 1, 0.62, 0.62, 0.62, 1); }
	else { cairo_pattern_add_color_stop_rgba(g, 0, 0.16, 0.33, 0.55, 1); cairo_pattern_add_color_stop_rgba(g, 0.5, 0.24, 0.50, 0.74, 1); cairo_pattern_add_color_stop_rgba(g, 1, 0.55, 0.80, 0.93, 1); }
	(cairo_set_source)(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	cairo_surface_t *fl = s > 40 ? icon("perf_flag", 0) : NULL;
	if (fl) { cairo_save(cr); cairo_clip_preserve(cr); double k = s * 0.95 / cairo_image_surface_get_height(fl); cairo_translate(cr, x - s * 0.02, y + s * 0.10); cairo_scale(cr, k, k); cairo_set_source_surface(cr, fl, 0, 0); cairo_paint_with_alpha(cr, 0.28); cairo_restore(cr); rrect(cr, x + 0.5, y + 0.5, s - 1, s - 1, s * 0.1); }
	if (stale) cairo_set_source_rgba(cr, 0.25, 0.25, 0.25, 0.8); else cairo_set_source_rgba(cr, 0.10, 0.24, 0.42, 0.9);
	cairo_set_line_width(cr, 1); cairo_stroke(cr); cairo_restore(cr);
	char fn[40]; int px_ = (int)(s * 0.36); snprintf(fn, sizeof fn, "Segoe UI Bold %d", px_);
	double ty = y + s * 0.5 - px_ * 0.90;
	if (ui_dark()) { cairo_save(cr); }
	double tw = ui_text_width(fn, t); ui_text(cr, fn, t, x + (s - tw) / 2, ty, tw + 8, 0, 1, 1, 1, 1, false);
	if (ui_dark()) cairo_restore(cr);
}
/* System's and Games' small one */
static void perf_badge(cairo_t *cr, double x, double y, double v) { perf_tile(cr, x, y, 26, v, v <= 0); }

static void pf_add(double x, double y, double w, double h, const char *cmd, int page) { if (pf_nlink < 24) { pf_link[pf_nlink].r = (struct rect){ x, y, w, h }; pf_link[pf_nlink].cmd = cmd; pf_link[pf_nlink++].page = page; } }
static void pf_textlink(cairo_t *cr, const char *t, double x, double y, int align_right, const char *cmd, int page) {
	int tw = ui_text_width(ui_font, t); if (align_right) x -= tw;
	pf_add(x, y, tw + 2, 17, cmd, page);
	ui_text(cr, ui_font, t, x, y, tw + 6, 0, LNK1, 1, false);
	if (inr((struct rect){ x, y, tw + 2, 17 }, px, py)) { cairo_set_source_rgb(cr, LNK1); cairo_rectangle(cr, x, y + 15, tw, 1); cairo_fill(cr); }
}
static void pf_small(cairo_t *cr, cairo_surface_t *s, double x, double y, double to) {
	if (!s) return;
	double k = to / cairo_image_surface_get_width(s); cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, k, k); ui_paint_best(cr, s, 1); cairo_restore(cr);
}
static cairo_surface_t *pf_cleanicon(void) { static cairo_surface_t *s; static bool tried; if (!tried) { tried = true; char p[700]; ui_asset("appicons/cleanmgr_16.png", p, sizeof p); s = cairo_image_surface_create_from_png(p); if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; } } return s; }
static void pf_pane(cairo_t *cr, double top, double H) {
	draw_nav_panel(cr, top, H);
	static const struct { const char *t, *cmd; int page; } task[4] = { { "Adjust visual effects", "wayhorn-personalize --page effects", -1 }, { "Adjust power settings", "wayhorn-explorer --power", -1 },
		{ "Open Disk Cleanup", "wayhorn-cleanmgr", -1 }, { "Advanced tools", NULL, PF_TOOLS } };
	ui_text(cr, ui_font, "Tasks", 29, top + 15, 150, 0, NAVH, 1, false);
	for (int i = 0; i < 4; i++) {
		double y = top + 40 + i * 26; pf_add(6, y - 2, 188, 21, task[i].cmd, task[i].page);
		pf_small(cr, i == 0 ? cd_png("c_personalize") : i == 1 ? cd_png("c_power") : i == 2 ? pf_cleanicon() : cd_png("c_admin"), 7, y, 16);
		ui_text(cr, ui_font, task[i].t, 29, y, 165, 0, NAVLH(inr((struct rect){ 6, y - 2, 188, 21 }, px, py)), 1, false);
	}
	ui_text(cr, ui_font, "See also", 29, H - 84, 150, 0, NAVH, 1, false);
	static const char *const also[2] = { "Security Center", "Problem Reports and Solutions" }, *const acmd[2] = { "wayhorn-explorer --firewall", "wayhorn-explorer --problems" };
	for (int i = 0; i < 2; i++) {
		double y = H - 59 + i * 26; pf_add(6, y - 2, 188, 21, acmd[i], -1);
		if (i == 0) draw_icon(cr, "shield", 16, 7, y); else pf_small(cr, cd_png("c_problem"), 7, y, 16);
		ui_text(cr, ui_font, also[i], 29, y, 168, 0, NAVLH(inr((struct rect){ 6, y - 2, 188, 21 }, px, py)), 1, false);
	}
}
static void pf_rule(cairo_t *cr, double x, double y, double w) { cairo_set_source_rgb(cr, 0.78, 0.78, 0.80); cairo_rectangle(cr, x, y, w, 1); cairo_fill(cr); }
static void pf_row_bg(cairo_t *cr, double x, double y, double w, double h) {
	cairo_pattern_t *g = cairo_pattern_create_linear(x, 0, x + w, 0); cairo_pattern_add_color_stop_rgb(g, 0, 230 / 255.0, 232 / 255.0, 244 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 1, 1, 1);
	cairo_set_source(cr, g); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); cairo_pattern_destroy(g);
}
static void pf_when(time_t t, char *out, size_t n) { struct tm tm; localtime_r(&t, &tm); strftime(out, n, "%x %X", &tm); }

/* the table both pages have: five components, what is rated (or what was found), the subscores and the base score's square */
static double pf_table(cairo_t *cr, double y, const struct winsat *w, bool stale, bool details) {
	static const char *const comp[WS_N] = { "Processor:", "Memory (RAM):", "Graphics:", "Gaming graphics:", "Primary hard disk:" };
	static const char *const rated[WS_N] = { "Calculations per second", "Memory operations per second", "Desktop performance for Windows Aero", "3D business and gaming graphics", "Disk data transfer rate" };
	const double X = 224, tileX = 644, R = 774;
	ui_text(cr, ui_font, "Component", X, y, 140, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, details ? "Details" : "What is rated", X + 150, y, 200, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Subscore", X + 340, y, 70, 2, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Base score", tileX + 20, y, 100, 0, 0, 0, 0, 1, false);
	pf_rule(cr, X, y + 22, R - X); y += 23; double y0 = y;
	char d[WS_N][2][160]; memset(d, 0, sizeof d);
	for (int i = 0; i < WS_N; i++) snprintf(d[i][0], sizeof d[i][0], "%s", rated[i]);
	snprintf(d[WS_GAME][1], sizeof d[0][1], "performance");
	if (details) {
		if (!si.edition[0]) load_sysinfo();
		snprintf(d[WS_CPU][0], sizeof d[0][0], "%s", si.cpu); snprintf(d[WS_MEM][0], sizeof d[0][0], "%s RAM", si.mem);
		snprintf(d[WS_GFX][0], sizeof d[0][0], "%s", w->gpu[0] ? w->gpu : "Not detected"); snprintf(d[WS_GAME][0], sizeof d[0][0], "%s", w->gpu[0] ? w->gpu : "Not detected");
		struct statvfs v; if (statvfs("/", &v) == 0) snprintf(d[WS_DISK][0], sizeof d[0][0], "%.0f GB Free (%.0f GB Total)", (double)v.f_bavail * (double)v.f_frsize / 1073741824.0, (double)v.f_blocks * (double)v.f_frsize / 1073741824.0);
		if (w->ok) {
			snprintf(d[WS_CPU][1], 160, "%.0f million calculations per second", w->raw[WS_CPU]); snprintf(d[WS_MEM][1], 160, "%.1f GB per second", w->raw[WS_MEM]);
			snprintf(d[WS_GFX][1], 160, "%.1f billion texture samples per second", w->raw[WS_GFX]); snprintf(d[WS_GAME][1], 160, "%.0f frames per second in the test scene", w->raw[WS_GAME]); snprintf(d[WS_DISK][1], 160, "%.0f MB per second", w->raw[WS_DISK]);
		} else d[WS_GAME][1][0] = 0;
	}
	for (int i = 0; i < WS_N; i++) {
		double h = d[i][1][0] ? 39 : 25;
		pf_row_bg(cr, X, y, tileX - X, h);
		double mid = y + h / 2 - 8;
		ui_text(cr, ui_font, comp[i], X + 2, mid, 146, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, d[i][0], X + 152, d[i][1][0] ? y + 4 : mid, details ? 232 : 220, 0, 0, 0, 0, 1, false);
		if (d[i][1][0]) ui_text(cr, ui_font, d[i][1], X + 152, y + 19, details ? 232 : 220, 0, details ? 0.35 : 0, details ? 0.35 : 0, details ? 0.35 : 0, 1, false);
		char s[8] = "-"; if (w->ok) snprintf(s, sizeof s, "%.1f", w->score[i]);
		ui_text(cr, ui_font, s, X + 350, mid, 60, 2, 0, 0, 0, 1, false);
		y += h + 1;
	}
	cairo_set_source_rgb(cr, 226 / 255.0, 228 / 255.0, 242 / 255.0); cairo_rectangle(cr, tileX, y0, R - tileX, y - y0); cairo_fill(cr);
	perf_tile(cr, tileX + 26, y0 + (y - y0) / 2 - 39, 78, w->ok ? w->base : 0, stale || !w->ok);
	pf_rule(cr, X, y, R - X);
	return y + 1;
}

static void pf_facts(cairo_t *cr, double *y, const char *head, const char *const (*row)[2], int n) {
	ui_text(cr, ui_font, head, 224, *y, 200, 0, 0, 0, 0, 1, false); int tw = ui_text_width(ui_font, head); pf_rule(cr, 224 + tw + 8, *y + 8, 774 - 224 - tw - 8); *y += 22;
	for (int i = 0; i < n; i++) { ui_text(cr, ui_font, row[i][0], 240, *y, 190, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, row[i][1], 436, *y, 338, 0, 0, 0, 0, 1, false); *y += 18; }
	*y += 8;
}

static void draw_perf(cairo_t *cr) {
	const struct winsat *w = perf_ws(); pf_seen = perf_mtime();
	static char hw[256]; if (!hw[0]) winsat_hw(hw, sizeof hw);
	bool stale = w->ok && strcmp(hw, w->hw) != 0;
	double top = TOP_H, H = G.h; pf_nlink = 0; pf_btn = (struct rect){ 0, 0, 0, 0 };
	set_page(cr); cairo_paint(cr);
	pf_pane(cr, top, H);
	const char *hf = ui_classic() ? ui_font_bold : "Segoe UI 12";
	if (perf_page == PF_TOOLS) {
		ui_text(cr, hf, "Use these tools to get additional performance information", 224, top + 18, 550, 0, HDG, 1, false);
		static const struct { const char *t, *d, *cmd, *ic; } tool[] = {
			{ "View performance details in Event log", "View details of problems affecting performance.", "wayhorn-eventvwr", "c_problem" },
			{ "Open Task Manager", "Get information about the programs and processes that are currently running on your computer.", "wayhorn-taskmgr", "c_perf" },
			{ "View advanced system details", "View details about the hardware and software components on your computer.", "wayhorn-explorer --devices", "c_devmgr" },
			{ "Adjust the appearance and performance", "Select settings to change visual effects.", "wayhorn-personalize --page effects", "c_personalize" },
			{ "Open Disk Cleanup", "Remove files you no longer need from your hard disk.", "wayhorn-cleanmgr", NULL },
		};
		for (int i = 0; i < 5; i++) {
			double y = top + 60 + i * 50;
			if (tool[i].ic) pf_small(cr, cd_png(tool[i].ic), 226, y, 32); else pf_small(cr, pf_cleanicon(), 234, y + 8, 16);
			pf_textlink(cr, tool[i].t, 268, y, 0, tool[i].cmd, -1); ui_text(cr, ui_font, tool[i].d, 268, y + 17, 500, 0, 0.3, 0.3, 0.3, 1, false);
		}
		draw_top(cr); return;
	}
	if (perf_page == PF_DETAILS) {
		const double CH = 700; double maxs = fmax(0, CH - (H - top)); if (pf_scroll > maxs) pf_scroll = maxs;
		cairo_save(cr); cairo_rectangle(cr, 201, top, G.w - 201, H - top); cairo_clip(cr);
		double y = top - pf_scroll;
		ui_text(cr, hf, "More details about my computer", 224, y + 18, 500, 0, HDG, 1, false);
		y = pf_table(cr, y + 52, w, stale, true) + 14;
		if (!si.edition[0]) load_sysinfo();
		static char cores[16], total[40], mon[2][40], osn[120]; int nm = 0;
		snprintf(cores, sizeof cores, "%ld", sysconf(_SC_NPROCESSORS_ONLN)); snprintf(osn, sizeof osn, "%s", si.edition);
		struct statvfs v; if (statvfs("/", &v) == 0) snprintf(total, sizeof total, "%.0f GB", (double)v.f_blocks * (double)v.f_frsize / 1073741824.0);
		glob_t g; if (glob("/sys/class/drm/card*-*/status", 0, NULL, &g) == 0) {          /* the connected screens' preferred size */
			for (size_t i = 0; i < g.gl_pathc && nm < 2; i++) {
				char l[80] = "", p[600]; FILE *f = fopen(g.gl_pathv[i], "r"); if (f) { if (!fgets(l, sizeof l, f)) l[0] = 0; fclose(f); }
				if (strncmp(l, "connected", 9)) continue;
				snprintf(p, sizeof p, "%.*smodes", (int)strlen(g.gl_pathv[i]) - 6, g.gl_pathv[i]);
				if ((f = fopen(p, "r"))) { if (fgets(l, sizeof l, f)) { l[strcspn(l, "\n")] = 0; snprintf(mon[nm++], sizeof mon[0], "%.39s", l); } fclose(f); }
			}
			globfree(&g);
		}
		const char *sys[4][2] = { { "Operating system", osn }, { "Total amount of system memory", si.mem }, { "System type", si.type }, { "Number of logical processors", cores } };
		pf_facts(cr, &y, "System", (const char *const (*)[2])sys, 4);
		const char *sto[1][2] = { { "Total size of the system's disk", total } }; pf_facts(cr, &y, "Storage", (const char *const (*)[2])sto, 1);
		const char *gr[3][2] = { { "Display adapter type", w->gpu[0] ? w->gpu : "Not detected" }, { "Primary monitor resolution", nm > 0 ? mon[0] : "Not detected" }, { "Secondary monitor resolution", nm > 1 ? mon[1] : "Not detected" } };
		pf_facts(cr, &y, "Graphics", (const char *const (*)[2])gr, 3);
		ui_text(cr, ui_font, "What do these numbers mean?", 224, y, 300, 0, LNK2, 1, false);
		static const char *const ex[] = { "Each part gets a subscore from 1.0 to 5.9, Vista's scale. The base score is the lowest of them, not", "their average: the slowest part is what you wait for. 5.9 is the highest score, so a new computer has",
			"it in most parts. Microsoft never published its tables: Wayhorn's scores are an estimate, not WinSAT's." };
		for (int i = 0; i < 3; i++) ui_text(cr, ui_font, ex[i], 224, y + 20 + i * 15, 552, 0, 0, 0, 0, 1, false);
		cairo_restore(cr);
		if (maxs > 0) { double tr = H - top - 34, th = fmax(tr * (H - top) / CH, 14); ui_scrollbar_v(cr, G.w - 17, top, H - top, (tr - th) * pf_scroll / maxs, th, false); }
		draw_top(cr); return;
	}
	ui_text(cr, hf, "Rate and improve your computer's performance", 224, top + 18, 550, 0, HDG, 1, false);
	pf_small(cr, icon("perf_bulb", 16), 224, top + 54, 16);
	ui_text(cr, ui_font, "Not sure where to start?", 249, top + 54, 200, 0, 0, 0, 0, 1, false);
	pf_textlink(cr, "Learn how you can improve your computer's performance.", 249 + ui_text_width(ui_font, "Not sure where to start?") + 7, top + 54, 0, NULL, PF_TOOLS);
	const char *bt = NULL;
	if (!w->ok) { ui_text(cr, ui_font, "Your Windows Experience Index has not been established yet.", 224, top + 98, 420, 0, 0, 0, 0, 1, false); bt = "Rate this computer"; }
	else if (stale) {
		cairo_surface_t *ex = icon("perf_new", 0); if (ex) { cairo_set_source_surface(cr, ex, 224, top + 90); cairo_paint(cr); }
		ui_text(cr, ui_font, "New hardware detected", 247, top + 90, 300, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Your Windows Experience Index needs to be refreshed", 224, top + 106, 420, 0, 0, 0, 0, 1, false); bt = "Refresh Now";
	} else { char t[100]; snprintf(t, sizeof t, "Your computer has a Windows Experience Index base score of %.1f", w->base); ui_text(cr, ui_font, t, 224, top + 98, 540, 0, 0, 0, 0, 1, false); }
	if (bt) {
		double bw = ui_text_width(ui_font, bt) + 30; pf_btn = (struct rect){ 773 - bw, top + 91, bw, 22 }; bool hot = inr(pf_btn, px, py);
		ui_button_frame(cr, pf_btn.x, pf_btn.y, bw, 22, ui_button_state(true, hot, hot && pf_btn_down, true)); ui_text(cr, ui_font, bt, pf_btn.x, pf_btn.y + 3, bw, 1, 0, 0, 0, 1, false);
	}
	pf_rule(cr, 224, top + 128, 550);
	double y = pf_table(cr, top + 137, w, stale, false) + 8;
	pf_textlink(cr, "View and print details", 224, y, 0, NULL, PF_DETAILS); pf_textlink(cr, "What do these numbers mean?", 774, y, 1, NULL, PF_DETAILS);
	if (w->ok) { pf_textlink(cr, "Update my score", 774, y + 29, 1, "wayhorn-winsat", -1); char d[80], t[110]; pf_when(w->when, d, sizeof d); snprintf(t, sizeof t, "Last rating: %s", d); ui_text(cr, ui_font, t, 224, y + 29, 400, 0, 0, 0, 0, 1, false); }
	draw_top(cr);
}
static void perf_click(bool down) {
	if (down) { pf_btn_down = inr(pf_btn, px, py); return; }
	bool b = pf_btn_down; pf_btn_down = false;
	if (b && inr(pf_btn, px, py)) { wc_activate("wayhorn-winsat"); return; }
	if (inr(r_back, px, py)) { perf_go_back(); return; }
	if (py < TOP_H) return;
	for (int i = 0; i < pf_nlink; i++) if (inr(pf_link[i].r, px, py)) { if (pf_link[i].cmd) wc_activate(pf_link[i].cmd); else { perf_page = pf_link[i].page; pf_scroll = 0; } return; }
}
