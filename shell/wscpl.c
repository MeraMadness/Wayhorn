/* Wayhorn Settings (wayhorn-explorer --settings): a Control Panel page for what Personalization and the other applets do
 * not cover, the settings that were only in files: the compositor's (~/.config/wayhorn/compositor: vrr, tearing,
 * frame_stats), the window manager's (~/.config/wayhorn/wm: tiling, follow, gap), the touchpad's and the touchscreen's
 * (~/.config/wayhorn/input: tap, tap_drag, natural_scroll, dwt, scroll, gestures, touch; Mouse Properties has the rest of
 * that file) and a link to the commands of the volume, brightness and player keys (~/.config/wayhorn/keys, in Notepad, with
 * its keys written in as comments the first time). Laid out as Vista's Power Options
 * page; a change is written at once and the compositor reads the files again as they change. Lines it does not know are
 * kept. Included by Explorer (shell/explorer/menus.c), inside darken_on.h: the dark mode applies. */

static struct { int vrr, tear, stats, tiling, follow, gap; bool tap, tap_drag, natural, dwt, edge, gestures, touch, lock, drag3; int speed; bool loaded; } WS =
	{ 1, 1, 0, 0, 0, 6, true, true, false, true, false, true, true, true, true, 0, false };
static struct rect ws_vrr_r[3], ws_tear_r, ws_stats_r, ws_tile_r, ws_follow_r, ws_gap_r[5], ws_link_r[6],
	ws_tap_r, ws_drag_r, ws_nat_r, ws_dwt_r, ws_scr_r[2], ws_gest_r, ws_touch_r, ws_lock_r, ws_drag3_r, ws_speed_r[4];
static const char *const ws_speeds[4] = { NULL, "-0.5", "0.0", "0.5" };   /* touchpad_accel: none (as the mouse), slow, medium, fast */
static double ws_scroll;                                 /* the page scrolls under the title bar when the window is short */
#define WS_CONTENT_H 874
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
	ws_path("input", p, sizeof p);                       /* the compositor's defaults (src/inputdev.c) when a line is missing */
	if ((f = fopen(p, "r"))) {
		int v, d3 = -1;
		while (fgets(line, sizeof line, f)) {
			if (sscanf(line, "tap=%d", &v) == 1) WS.tap = v != 0;
			else if (sscanf(line, "tap_drag=%d", &v) == 1) WS.tap_drag = v != 0;
			else if (sscanf(line, "natural_scroll=%d", &v) == 1) WS.natural = v != 0;
			else if (sscanf(line, "dwt=%d", &v) == 1) WS.dwt = v != 0;
			else if (!strncmp(line, "scroll=", 7)) WS.edge = !strncmp(line + 7, "edge", 4);
			else if (sscanf(line, "gestures=%d", &v) == 1) WS.gestures = v != 0;
			else if (sscanf(line, "touch=%d", &v) == 1) WS.touch = v != 0;
			else if (sscanf(line, "drag_lock=%d", &v) == 1) WS.lock = v != 0;
			else if (sscanf(line, "three_finger_drag=%d", &v) == 1) d3 = v != 0;
			else if (!strncmp(line, "touchpad_accel=", 15)) { double a = g_ascii_strtod(line + 15, NULL); WS.speed = a < -0.2 ? 1 : a > 0.2 ? 3 : 2; }
		}
		WS.drag3 = d3 < 0 ? WS.gestures : d3;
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
	for (int k = 0; keys[k]; k++) if (vals[k]) g_string_append_printf(out, "%s%s\n", keys[k], vals[k]);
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

static void ws_save_input(void) {
	static const char *const keys[] = { "tap=", "tap_drag=", "natural_scroll=", "dwt=", "scroll=", "gestures=", "touch=", "drag_lock=", "three_finger_drag=", "touchpad_accel=", NULL };
	const char *vals[] = { WS.tap ? "1" : "0", WS.tap_drag ? "1" : "0", WS.natural ? "1" : "0", WS.dwt ? "1" : "0", WS.edge ? "edge" : "two_finger", WS.gestures ? "1" : "0", WS.touch ? "1" : "0", WS.lock ? "1" : "0", WS.drag3 ? "1" : "0", ws_speeds[WS.speed], NULL };
	ws_write("input", keys, vals);
	cd_ipc("input reload");                                  /* the compositor sets every touchpad again */
}
static void ws_open_keys(void) {                         /* the keys' commands, in Notepad: the first time with every key as a comment */
	char p[700], d[700]; ws_path("keys", p, sizeof p);
	if (access(p, F_OK)) {
		snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; g_mkdir_with_parents(d, 0755);
		g_file_set_contents(p, "# The command each key runs: remove the # of a line and change it. What a command prints\n"
			"# (a number, or \"muted\") is shown on the screen; a command that prints nothing shows nothing.\n"
			"#volume_up=wayhorn-volumectl up\n#volume_down=wayhorn-volumectl down\n#mute=wayhorn-volumectl mute\n#mic_mute=wayhorn-volumectl micmute\n"
			"#brightness_up=wayhorn-brightness up\n#brightness_down=wayhorn-brightness down\n"
			"#play=playerctl play-pause\n#next=playerctl next\n#previous=playerctl previous\n#stop=playerctl stop\n", -1, NULL);
	}
	gchar *q = g_shell_quote(p); char cmd[800]; snprintf(cmd, sizeof cmd, "wayhorn-notepad %s", q); g_free(q);
	if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); }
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
	if (pane) ui_text(cr, ui_font, t, x, y, 170, 0, NAVLH(hot), 1, false);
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

	double maxs = fmax(0, WS_CONTENT_H - (H - top)); if (ws_scroll > maxs) ws_scroll = maxs;
	cairo_save(cr); cairo_rectangle(cr, 205, top, G.w - 205, H - top); cairo_clip(cr);
	double top_fixed = top; top -= ws_scroll;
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

	y = top + 398;
	ws_section(cr, "Touchpad and touchscreen", y);
	ws_check(cr, &ws_tap_r, 240, y + 28, WS.tap, "Tap to click", "Two fingers click with the right button, three with the middle one.");
	ws_check(cr, &ws_drag_r, 258, y + 66, WS.tap_drag && WS.tap, "Tap, then tap and hold to drag", NULL);
	ws_check(cr, &ws_lock_r, 258, y + 88, WS.lock && WS.tap_drag && WS.tap, "Keep dragging when the finger leaves the touchpad for a moment", NULL);
	ws_check(cr, &ws_nat_r, 240, y + 114, WS.natural, "Move the content with the fingers when scrolling", "As phones do: the page goes the way the fingers go.");
	ws_check(cr, &ws_dwt_r, 240, y + 152, WS.dwt, "Ignore the touchpad while typing", "A palm on the touchpad does not move the pointer.");
	ui_text(cr, ui_font, "Pointer speed:", 258, y + 188, 120, 0, 0, 0, 0, 1, false);
	static const char *pl[4] = { "As the mouse", "Slow", "Medium", "Fast" };
	rx = 258 + ui_text_width(ui_font, "Pointer speed:") + 14;
	for (int i = 0; i < 4; i++) { ws_radio(cr, &ws_speed_r[i], rx, y + 190, WS.speed == i, pl[i]); rx += ui_text_width(ui_font, pl[i]) + 40; }
	ui_text(cr, ui_font, "Scroll with:", 258, y + 212, 120, 0, 0, 0, 0, 1, false);
	rx = 258 + ui_text_width(ui_font, "Scroll with:") + 14;
	static const char *sl[2] = { "Two fingers", "The touchpad's right edge" };
	for (int i = 0; i < 2; i++) { ws_radio(cr, &ws_scr_r[i], rx, y + 214, WS.edge == (i == 1), sl[i]); rx += ui_text_width(ui_font, sl[i]) + 40; }
	ws_check(cr, &ws_drag3_r, 240, y + 240, WS.drag3, "Move windows with three fingers", "Put three fingers down with the pointer over a window: it follows them, without a click.");
	ws_check(cr, &ws_gest_r, 240, y + 278, WS.gestures, WS.drag3 ? "Swipe with four fingers" : "Swipe with three or four fingers", "Left or right: another desktop. Up: Flip 3D. Down: the desktop.");
	ws_check(cr, &ws_touch_r, 240, y + 316, WS.touch, "Use the touchscreen as a mouse", "A tap clicks, a finger held half a second clicks with the right button, two fingers scroll.");

	y = top + 754;
	ws_section(cr, "Keys", y);
	ui_text(cr, ui_font, "The volume, brightness and player keys run commands that work with most computers.", 240, y + 26, G.w - 260, 0, 0, 0, 0, 1, false);
	ws_link(cr, 4, "Change the commands of the keys", 240, y + 48, false);
	cairo_restore(cr);
	if (maxs > 0) { double tr = H - top_fixed - 34, th = fmax(tr * (H - top_fixed) / WS_CONTENT_H, 14); ui_scrollbar_v(cr, G.w - 17, top_fixed, H - top_fixed, (tr - th) * ws_scroll / maxs, th, false); }
	draw_top(cr);
}

static void ws_spawn(const char *cmd) { if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); } }
static bool ws_click(void) {
	if (py < TOP_H) return false;                        /* a control scrolled under the title bar */
	for (int i = 0; i < 3; i++) if (inr(ws_vrr_r[i], px, py)) { WS.vrr = i; ws_save_compositor(); return true; }
	if (inr(ws_tear_r, px, py)) { WS.tear = !WS.tear; ws_save_compositor(); return true; }
	if (inr(ws_stats_r, px, py)) { WS.stats = !WS.stats; ws_save_compositor(); return true; }
	if (inr(ws_tile_r, px, py)) { WS.tiling = !WS.tiling; ws_save_wm(); return true; }
	if (inr(ws_follow_r, px, py)) { WS.follow = !WS.follow; ws_save_wm(); return true; }
	for (int i = 0; i < 5; i++) if (inr(ws_gap_r[i], px, py)) { WS.gap = ws_gaps[i]; ws_save_wm(); return true; }
	if (inr(ws_tap_r, px, py)) { WS.tap = !WS.tap; ws_save_input(); return true; }
	if (WS.tap && inr(ws_drag_r, px, py)) { WS.tap_drag = !WS.tap_drag; ws_save_input(); return true; }
	if (WS.tap && WS.tap_drag && inr(ws_lock_r, px, py)) { WS.lock = !WS.lock; ws_save_input(); return true; }
	if (inr(ws_drag3_r, px, py)) { WS.drag3 = !WS.drag3; ws_save_input(); return true; }
	for (int i = 0; i < 4; i++) if (inr(ws_speed_r[i], px, py)) { WS.speed = i; ws_save_input(); return true; }
	if (inr(ws_nat_r, px, py)) { WS.natural = !WS.natural; ws_save_input(); return true; }
	if (inr(ws_dwt_r, px, py)) { WS.dwt = !WS.dwt; ws_save_input(); return true; }
	for (int i = 0; i < 2; i++) if (inr(ws_scr_r[i], px, py)) { WS.edge = i == 1; ws_save_input(); return true; }
	if (inr(ws_gest_r, px, py)) { WS.gestures = !WS.gestures; ws_save_input(); return true; }
	if (inr(ws_touch_r, px, py)) { WS.touch = !WS.touch; ws_save_input(); return true; }
	if (inr(ws_link_r[4], px, py)) { ws_open_keys(); return true; }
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
