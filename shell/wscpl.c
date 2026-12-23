/* Wayhorn Settings (wayhorn-explorer --settings): a Control Panel page for what Personalization and the other applets do
 * not cover, the settings that were only in files: the compositor's (~/.config/wayhorn/compositor: vrr, tearing,
 * frame_stats) and the window manager's (~/.config/wayhorn/wm: tiling, follow, gap). Laid out as Vista's Power Options
 * page; a change is written at once and the compositor reads the files again as they change. Lines it does not know are
 * kept. Included by Explorer (shell/explorer/menus.c), inside darken_on.h: the dark mode applies. */

static struct { int vrr, tear, stats, tiling, follow, gap; bool loaded; } WS = { 1, 1, 0, 0, 0, 6, false };
static struct rect ws_vrr_r[3], ws_tear_r, ws_stats_r, ws_tile_r, ws_follow_r, ws_gap_r[5], ws_link_r[4];
static const int ws_gaps[5] = { 0, 3, 6, 10, 16 };

static void ws_path(const char *name, char *out, size_t n) {
	const char *xc = getenv("XDG_CONFIG_HOME");
	if (xc && *xc) snprintf(out, n, "%s/wayhorn/%s", xc, name); else snprintf(out, n, "%s/.config/wayhorn/%s", g_get_home_dir(), name);
}
static void ws_load(void) {
	char p[700], line[256]; FILE *f;
	ws_path("compositor", p, sizeof p);
	if ((f = fopen(p, "r"))) {
		while (fgets(line, sizeof line, f)) {
			if (!strncmp(line, "vrr=", 4)) WS.vrr = !strncmp(line + 4, "off", 3) ? 0 : !strncmp(line + 4, "on", 2) ? 2 : 1;
			else if (!strncmp(line, "tearing=", 8)) WS.tear = strncmp(line + 8, "off", 3) != 0;
			else if (!strncmp(line, "frame_stats=", 12)) WS.stats = !strncmp(line + 12, "on", 2) || line[12] == '1';
		}
		fclose(f);
	}
	ws_path("wm", p, sizeof p);
	if ((f = fopen(p, "r"))) {
		int v;
		while (fgets(line, sizeof line, f)) {
			if (sscanf(line, "tiling=%d", &v) == 1) WS.tiling = v != 0;
			else if (sscanf(line, "follow=%d", &v) == 1) WS.follow = v != 0;
			else if (sscanf(line, "gap=%d", &v) == 1 && v >= 0 && v <= 64) WS.gap = v;
		}
		fclose(f);
	}
	WS.loaded = true;
}
/* write `keys` (a NULL-terminated list of "key=" prefixes) with their new values into a file, keeping its other lines */
static void ws_write(const char *name, const char *const *keys, const char *const *vals) {
	char p[700], d[700]; ws_path(name, p, sizeof p);
	snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; g_mkdir_with_parents(d, 0755);
	GString *out = g_string_new(NULL); gchar *old = NULL;
	if (g_file_get_contents(p, &old, NULL, NULL)) {
		gchar **lines = g_strsplit(old, "\n", -1);
		for (int i = 0; lines[i]; i++) {
			if (!lines[i][0] && !lines[i + 1]) break;
			bool ours = false;
			for (int k = 0; keys[k]; k++) if (!strncmp(lines[i], keys[k], strlen(keys[k]))) ours = true;
			if (!ours) g_string_append_printf(out, "%s\n", lines[i]);
		}
		g_strfreev(lines); g_free(old);
	}
	for (int k = 0; keys[k]; k++) g_string_append_printf(out, "%s%s\n", keys[k], vals[k]);
	g_file_set_contents(p, out->str, -1, NULL);
	g_string_free(out, TRUE);
}
static void ws_save_compositor(void) {
	static const char *const keys[] = { "vrr=", "tearing=", "frame_stats=", NULL };
	const char *vals[] = { WS.vrr == 0 ? "off" : WS.vrr == 2 ? "on" : "fullscreen", WS.tear ? "allowed" : "off", WS.stats ? "on" : "off", NULL };
	ws_write("compositor", keys, vals);
}
static void ws_save_wm(void) {
	static const char *const keys[] = { "tiling=", "follow=", "gap=", NULL };
	char t[8], f[8], g[8]; snprintf(t, sizeof t, "%d", WS.tiling); snprintf(f, sizeof f, "%d", WS.follow); snprintf(g, sizeof g, "%d", WS.gap);
	const char *vals[] = { t, f, g, NULL };
	ws_write("wm", keys, vals);
}

static void ws_section(cairo_t *cr, const char *t, double y) {            /* a heading with a light rule after it, as "Preferred plans" */
	ui_text(cr, ui_font, t, 225, y, 300, 0, 0, 0, 0, 1, false);
	double tw = ui_text_width(ui_font, t);
	cairo_set_source_rgb(cr, 0.80, 0.80, 0.82); cairo_rectangle(cr, 225 + tw + 8, y + 8, G.w - 225 - tw - 30, 1); cairo_fill(cr);
}
static void ws_check(cairo_t *cr, struct rect *r, double x, double y, bool on, const char *label, const char *note) {
	*r = (struct rect){ x - 2, y - 2, ui_text_width(ui_font, label) + 24, 18 };
	ui_checkbox(cr, x, y, on, true, inr(*r, px, py), false);
	ui_text(cr, ui_font, label, x + 18, y - 2, 520, 0, 0, 0, 0, 1, false);
	if (note) ui_text(cr, ui_font, note, x + 18, y + 14, 520, 0, 0.36, 0.36, 0.36, 1, false);
}
static void ws_radio(cairo_t *cr, struct rect *r, double x, double y, bool on, const char *label) {
	*r = (struct rect){ x - 2, y - 2, ui_text_width(ui_font, label) + 22, 18 };
	ui_radio(cr, x, y, on, true, inr(*r, px, py), false);
	ui_text(cr, ui_font, label, x + 17, y - 2, 400, 0, 0, 0, 0, 1, false);
}
static void ws_link(cairo_t *cr, int i, const char *t, double x, double y, bool pane) {
	ws_link_r[i] = (struct rect){ x, y, ui_text_width(ui_font, t) + 4, 16 };
	bool hot = inr(ws_link_r[i], px, py);
	if (pane) ui_text(cr, ui_font, t, x, y, 170, 0, hot ? 0.85 : 1, 1, 1, 1, false);
	else { ui_text(cr, ui_font, t, x, y, 400, 0, LNK1, 1, false); if (hot) { cairo_set_source_rgb(cr, LNK1); cairo_rectangle(cr, x, y + 15, ui_text_width(ui_font, t), 1); cairo_fill(cr); } }
}

static void draw_wset(cairo_t *cr) {
	if (!WS.loaded) ws_load();
	double top = TOP_H, H = G.h;
	set_page(cr); cairo_paint(cr);
	draw_nav_panel(cr, top, H);
	ws_link(cr, 0, "Restart the taskbar and desktop", 28, top + 14, true);
	ws_link(cr, 1, "Open the session log", 28, top + 39, true);
	ui_text(cr, ui_font, "See also", 29, H - 83, 150, 0, NAVH, 1, false);
	ws_link(cr, 2, "Personalization", 29, H - 58, true);
	ws_link(cr, 3, "Power Options", 29, H - 33, true);

	ui_text(cr, "Segoe UI 12", "Wayhorn Settings", 223, top + 18, 500, 0, LNK2, 1, false);
	ui_text(cr, ui_font, "Settings of Wayhorn itself that the other Control Panel items do not have.", 223, top + 46, G.w - 240, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "A change takes effect at once.", 223, top + 61, G.w - 240, 0, 0, 0, 0, 1, false);

	double y = top + 92;
	ws_section(cr, "Games and display", y);
	ui_text(cr, ui_font, "Variable refresh rate (FreeSync, G-Sync compatible), on the monitors that have it:", 240, y + 26, 560, 0, 0, 0, 0, 1, false);
	static const char *vl[3] = { "Off", "For full-screen games (recommended)", "Always" };
	double rx = 256;
	for (int i = 0; i < 3; i++) { ws_radio(cr, &ws_vrr_r[i], rx, y + 50, WS.vrr == i, vl[i]); rx += ui_text_width(ui_font, vl[i]) + 44; }
	ws_check(cr, &ws_tear_r, 240, y + 80, WS.tear, "Let full-screen games show frames at once (tearing), when they ask for it", "Lower latency, at the cost of a visible line when the picture moves fast.");
	ws_check(cr, &ws_stats_r, 240, y + 118, WS.stats, "Write frame statistics to the session log, once a second", "For finding stutter: ~/.local/state/wayhorn/compositor.log, the lines that start with [frames].");

	y = top + 268;
	ws_section(cr, "Windows", y);
	ws_check(cr, &ws_tile_r, 240, y + 28, WS.tiling, "Tile windows automatically", "New windows share the screen side by side; Windows+arrow keys move them.");
	ws_check(cr, &ws_follow_r, 240, y + 66, WS.follow, "Activate the window under the mouse pointer", NULL);
	ui_text(cr, ui_font, "Space between tiled windows:", 258, y + 94, 220, 0, WS.tiling ? 0 : 0.55, WS.tiling ? 0 : 0.55, WS.tiling ? 0 : 0.55, 1, false);
	static const char *gl[5] = { "None", "Small", "Medium", "Large", "Wide" };
	rx = 258 + ui_text_width(ui_font, "Space between tiled windows:") + 14;
	for (int i = 0; i < 5; i++) { ws_radio(cr, &ws_gap_r[i], rx, y + 96, WS.gap == ws_gaps[i], gl[i]); rx += ui_text_width(ui_font, gl[i]) + 30; }
	draw_top(cr);
}

static void ws_spawn(const char *cmd) { if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); } }
static bool ws_click(void) {
	for (int i = 0; i < 3; i++) if (inr(ws_vrr_r[i], px, py)) { WS.vrr = i; ws_save_compositor(); return true; }
	if (inr(ws_tear_r, px, py)) { WS.tear = !WS.tear; ws_save_compositor(); return true; }
	if (inr(ws_stats_r, px, py)) { WS.stats = !WS.stats; ws_save_compositor(); return true; }
	if (inr(ws_tile_r, px, py)) { WS.tiling = !WS.tiling; ws_save_wm(); return true; }
	if (inr(ws_follow_r, px, py)) { WS.follow = !WS.follow; ws_save_wm(); return true; }
	for (int i = 0; i < 5; i++) if (inr(ws_gap_r[i], px, py)) { WS.gap = ws_gaps[i]; ws_save_wm(); return true; }
	if (inr(ws_link_r[0], px, py)) { cd_ipc("shell restart"); return true; }   /* the compositor restarts the taskbar, Start menu, desktop and Sidebar */
	if (inr(ws_link_r[1], px, py)) {
		char p[700]; const char *xs = getenv("XDG_STATE_HOME");
		if (xs && *xs) snprintf(p, sizeof p, "%s/wayhorn/compositor.log", xs); else snprintf(p, sizeof p, "%s/.local/state/wayhorn/compositor.log", g_get_home_dir());
		gchar *q = g_shell_quote(p); char cmd[800]; snprintf(cmd, sizeof cmd, "wayhorn-notepad %s", q); g_free(q); ws_spawn(cmd); return true;
	}
	if (inr(ws_link_r[2], px, py)) { wc_activate("wayhorn-personalize"); return true; }
	if (inr(ws_link_r[3], px, py)) { wc_activate("wayhorn-explorer --power"); return true; }
	return false;
}
