/* wayhorn-personalize: the Ease of Access Center.
 * Part of shell/personalize.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- Ease of Access Center ---------- */

/* The seven settings pages (their wording follows Vista's). Choices are kept in ~/.config/wayhorn/ease as name=0|1. */
struct eopt { const char *key, *label; };
static const struct epage { const char *title, *intro; struct eopt opt[9]; } epages[7] = {
	{ "Use the computer without a display", "Set up your computer to work without a display, using sound and text instead.",
	  { { "narrator", "Turn on Narrator" }, { "audiodesc", "Turn on Audio Description" }, { "noanim", "Turn off all unnecessary animations (when possible)" }, { "timeout", "Turn off automatic dialog time limits" } } },
	{ "Make the computer easier to see", "Choose the settings that give you the most comfortable view of the screen.",
	  { { "contrast", "Choose a High Contrast theme" }, { "narrator", "Turn on Narrator" }, { "audiodesc", "Turn on Audio Description" }, { "magnifier", "Turn on Magnifier" },
	    { "thickfocus", "Make the focus rectangle thicker" }, { "noanim", "Turn off all unnecessary animations (when possible)" }, { "nobg", "Remove background images (where available)" } } },
	{ "Use the computer without a mouse or keyboard", "Set up other ways to give commands and enter text.",
	  { { "osk", "Use the On-Screen Keyboard" }, { "speech", "Use Speech Recognition" } } },
	{ "Make the mouse easier to use", "Choose pointer size and color, and ways to control the mouse with the keyboard.",
	  { { "bigptr", "Use larger mouse pointers" }, { "mousekeys", "Turn on Mouse Keys (use the numeric keypad to move the pointer)" }, { "hoverfocus", "Activate a window by hovering over it with the mouse" }, { "noarrange", "Prevent windows from being automatically arranged when moved to the edge of the screen" } } },
	{ "Make the keyboard easier to use", "Choose settings that make typing easier.",
	  { { "mousekeys", "Turn on Mouse Keys" }, { "sticky", "Turn on Sticky Keys" }, { "toggle", "Turn on Toggle Keys" }, { "filter", "Turn on Filter Keys" }, { "underline", "Underline keyboard shortcuts and access keys" } } },
	{ "Use text or visual alternatives for sounds", "Choose how your computer tells you about sounds.",
	  { { "captions", "Turn on text captions for spoken dialog (when available)" }, { "visualnotif", "Turn on visual notifications for sounds (Sound Sentry)" } } },
	{ "Make it easier to focus on tasks", "Choose settings that make reading and typing easier.",
	  { { "narrator", "Turn on Narrator" }, { "magnifier", "Turn on Magnifier" }, { "sticky", "Turn on Sticky Keys" }, { "toggle", "Turn on Toggle Keys" }, { "filter", "Turn on Filter Keys" },
	    { "underline", "Underline keyboard shortcuts and access keys" }, { "noanim", "Turn off all unnecessary animations (when possible)" }, { "nobg", "Remove background images (where available)" }, { "noarrange", "Prevent windows from being automatically arranged" } } },
};
static bool ease_val[7][9];
static bool ease_dirty;
static void ease_path(char *o, size_t n) { const char *h = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/ease", h ? h : "."); }
static bool ease_get(const char *key) { char p[600], l[96]; ease_path(p, sizeof p); FILE *f = fopen(p, "r"); bool on = false; while (f && fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; if (!strncmp(l, key, strlen(key)) && l[strlen(key)] == '=') on = l[strlen(key) + 1] == '1'; } if (f) fclose(f); return on; }
static void ease_load_page(int pg) { for (int i = 0; i < 9 && epages[pg].opt[i].key; i++) ease_val[pg][i] = ease_get(epages[pg].opt[i].key); ease_dirty = false; }
static void ease_save_page(int pg) {
	char p[600], d[600], keep[4096] = "", l[96];
	ease_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	while (f && fgets(l, sizeof l, f)) { bool mine = false; for (int i = 0; i < 9 && epages[pg].opt[i].key; i++) if (!strncmp(l, epages[pg].opt[i].key, strlen(epages[pg].opt[i].key)) && l[strlen(epages[pg].opt[i].key)] == '=') mine = true; if (!mine && strlen(keep) + strlen(l) < sizeof keep) strcat(keep, l); }
	if (f) fclose(f);
	snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	f = fopen(p, "w"); if (!f) return;
	fputs(keep, f);
	for (int i = 0; i < 9 && epages[pg].opt[i].key; i++) fprintf(f, "%s=%d\n", epages[pg].opt[i].key, ease_val[pg][i]);
	fclose(f); ease_dirty = false;
}
static void draw_ease_page(cairo_t *cr) {
	const struct epage *pg = &epages[ease_page];
	double cx = NAV_W + 23;
	ui_text(cr, "Segoe UI 12", pg->title, cx, TOP_H + 21, 560, 0, 0, 0.2, 0.6, 1, false);
	text(cr, pg->intro, cx, TOP_H + 56, 560, 0x000000);
	ui_text(cr, "Segoe UI 11", "Explore all settings", cx, TOP_H + 96, 300, 0, 0, 0.2, 0.6, 1, false);
	cairo_rectangle(cr, cx, TOP_H + 120, 560, 1); col(cr, 0xd5dfe5, 1); cairo_fill(cr);
	for (int i = 0; i < 9 && pg->opt[i].key; i++) {
		double y = TOP_H + 140 + i * 30;
		draw_checkbox_sound(cr, cx + 4, y + 3, ease_val[ease_page][i], hover == 960 + i);
		text(cr, pg->opt[i].label, cx + 26, y, 530, 0x000000);
	}
	/* OK / Cancel / Apply strip */
	cairo_rectangle(cr, NAV_W, H - 44, W - NAV_W, 44); ui_set_face(cr); cairo_fill(cr);
	cairo_rectangle(cr, NAV_W, H - 44, W - NAV_W, 1); cairo_set_source_rgb(cr, 0.84, 0.84, 0.84); cairo_fill(cr);
	dlg_button(cr, W - 249, H - 34, 73, "OK", hover == 507, true, true);
	dlg_button(cr, W - 169, H - 34, 73, "Cancel", hover == 508, false, true);
	dlg_button(cr, W - 89, H - 34, 73, "Apply", hover == 509, false, ease_dirty);
}
static bool ease_read = true, ease_scan = true;
static double ease_off;                 /* how far the right pane is scrolled */
#define EASE_MAX 230
static const struct { const char *icon, *title, *sub; } ease_list[] = {
	{ "nodisplay", "Use the computer without a display", "Optimize for blindness" },
	{ "see", "Make the computer easier to see", "Optimize visual display" },
	{ "nomouse", "Use the computer without a mouse or keyboard", "Set up alternative input devices" },
	{ "mouse", "Make the mouse easier to use", "Adjust settings for the mouse or other pointing devices" },
	{ "keyboard", "Make the keyboard easier to use", "Adjust settings for the keyboard" },
	{ "sounds", "Use text or visual alternatives for sounds", "Set up alternatives for sounds" },
	{ "focus", "Make it easier to focus on tasks", "Adjust settings for reading and typing" },
};
static void goto_ease(void) { page = PAGE_EASE; ease_page = -1; if (getenv("WAYHORN_EASE_OFF")) ease_off = atof(getenv("WAYHORN_EASE_OFF")); xdg_toplevel_set_title(G.top, "Ease of Access Center"); nav_push(); }
static void ease_img(cairo_t *cr, const char *n, double x, double y, int sz) {
	char ip[700]; snprintf(ip, sizeof ip, "%s/ease/%s.png", ui_assets_dir(), n);
	cairo_surface_t *im = ui_icon(ip, sz);
	if (im) { cairo_set_source_surface(cr, im, x, y); cairo_paint(cr); }
}
static void draw_ease(cairo_t *cr) {
	/* left pane */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, TOP_H, 0, H);
	cairo_pattern_add_color_stop_rgb(g, 0, 65 / 255.0, 111 / 255.0, 165 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 88 / 255.0, 151 / 255.0, 135 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 111 / 255.0, 186 / 255.0, 114 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, TOP_H, NAV_W, H - TOP_H); cairo_fill(cr); cairo_pattern_destroy(g);
	pane_swoosh(cr);
	ui_text(cr, PFONT, "Tasks", 28, TOP_H + 15, 160, 0, 1, 1, 1, 1, false);
	{ char sp[700]; snprintf(sp, sizeof sp, "%s/personalize/shield16.png", ui_assets_dir()); cairo_surface_t *sh = ui_icon(sp, 16); if (sh) { cairo_set_source_surface(cr, sh, 8, TOP_H + 38); cairo_paint(cr); } }
	ui_text(cr, PFONT, "Change administrative settings", 28, TOP_H + 40, 165, 0, 1, 1, 1, 1, false);
	cairo_rectangle(cr, NAV_W, TOP_H, W - NAV_W, H - TOP_H); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
	if (ease_page >= 0) { draw_ease_page(cr); return; }
	cairo_save(cr);
	cairo_rectangle(cr, NAV_W, TOP_H, W - NAV_W, H - TOP_H); cairo_clip(cr);
	cairo_translate(cr, 0, -ease_off);
	double cx = NAV_W + 23;
	ui_text(cr, "Segoe UI 12", "Make your computer easier to use", cx, TOP_H + 21, 520, 0, 0, 0.2, 0.6, 1, false);
	/* the quick access box */
	double bx = cx, by = TOP_H + 52, bw = 532;
	cairo_rectangle(cr, bx + 0.5, by + 0.5, bw, 224); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); col(cr, 0xc5c9d6, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_pattern_t *hg = cairo_pattern_create_linear(0, by, 0, by + 124);
	cairo_pattern_add_color_stop_rgb(hg, 0, 0.93, 0.94, 0.97); cairo_pattern_add_color_stop_rgb(hg, 1, 0.86, 0.88, 0.94);
	cairo_set_source(cr, hg); cairo_rectangle(cr, bx + 1, by + 1, bw - 1, 123); cairo_fill(cr); cairo_pattern_destroy(hg);
	ui_text(cr, "Segoe UI 11", "Quick access to common tools", bx + 10, by + 8, 400, 0, 0, 0, 0, 1, false);
	text(cr, "You can use the tools in this section to help you get started.", bx + 10, by + 33, 500, 0x000000);
	text(cr, "Windows can read and scan this list automatically.  Press the SPACEBAR to select the", bx + 10, by + 55, 520, 0x000000);
	text(cr, "highlighted tool.", bx + 10, by + 70, 300, 0x000000);
	draw_checkbox_sound(cr, bx + 10, by + 93, ease_read, hover == 940); ui_text_mn(cr, PFONT, "Always &read this section aloud", bx + 27, by + 90, 200, 0, 0, 0, 0, 1, false);
	draw_checkbox_sound(cr, bx + 218, by + 93, ease_scan, hover == 941); ui_text_mn(cr, PFONT, "Always &scan this section", bx + 235, by + 90, 200, 0, 0, 0, 0, 1, false);
	static const char *tn[4] = { "Start &Magnifier", "Start &Narrator", "Start On-Screen &Keyboard", "Set u&p High Contrast" };
	static const char *ti[4] = { "magnifier", "narrator", "osk", "contrast" };
	for (int i = 0; i < 4; i++) {
		double tx = bx + 22 + (i % 2) * 288, ty = by + 140 + (i / 2) * 40;
		ease_img(cr, ti[i], tx, ty - 4, 32);
		ui_text_mn(cr, "Segoe UI 11", tn[i], tx + 38, ty, 240, 0, hover == 942 + i ? 0.0 : 0, hover == 942 + i ? 0.4 : 0, hover == 942 + i ? 0.8 : 0, 1, false);
	}
	cairo_rectangle(cr, bx + 1, by + 124, bw - 1, 1); col(cr, 0xdddddd, 1); cairo_fill(cr);
	/* recommendation strip */
	cairo_rectangle(cr, bx, by + 238, bw + 1, 26); cairo_set_source_rgb(cr, 1, 1, 0.88); cairo_fill(cr);
	ease_img(cr, "bulb", bx + 8, by + 242, 16);
	text(cr, "Not sure where to start?", bx + 30, by + 243, 170, 0x000000);
	text(cr, "Get recommendations to make your computer easier to use", bx + 168, by + 243, 360, 0x0033cc);
	/* the settings list */
	ui_text(cr, "Segoe UI 11", "Explore all settings", bx, by + 286, 300, 0, 0, 0.2, 0.6, 1, false);
	text(cr, "When you select these settings, they will automatically start each time you log on.", bx, by + 308, 540, 0x000000);
	for (int i = 0; i < 7; i++) {
		double y = by + 336 + i * 49;
		ease_img(cr, ease_list[i].icon, bx + 6, y - 3, 32);
		text(cr, ease_list[i].title, bx + 52, y, 480, hover == 950 + i ? 0x0066cc : 0x0033cc);
		text(cr, ease_list[i].sub, bx + 52, y + 18, 480, 0x000000);
	}
	cairo_restore(cr);
	{ /* the scroll bar */
		double room = (H - TOP_H) - 32, th = fmax(room * (H - TOP_H) / (double)(H - TOP_H + EASE_MAX), 24);
		ui_scrollbar_v(cr, W - 17, TOP_H, H - TOP_H, (room - th) * ease_off / EASE_MAX, th, false);
	}
}
static int ease_hit(double x, double y) {
	if (ease_page >= 0) {
		if (inr(x, y, W - 249, H - 34, 73, 23)) return 507;
		if (inr(x, y, W - 169, H - 34, 73, 23)) return 508;
		if (inr(x, y, W - 89, H - 34, 73, 23)) return 509;
		for (int i = 0; i < 9 && epages[ease_page].opt[i].key; i++) if (inr(x, y, NAV_W + 25, TOP_H + 138 + i * 30, 560, 24)) return 960 + i;
		return -1;
	}
	y += ease_off;
	double bx = NAV_W + 23, by = TOP_H + 52;
	if (inr(x, y, bx + 10, by + 90, 200, 18)) return 940;
	if (inr(x, y, bx + 218, by + 90, 210, 18)) return 941;
	for (int i = 0; i < 4; i++) if (inr(x, y, bx + 22 + (i % 2) * 288, by + 136 + (i / 2) * 40, 260, 34)) return 942 + i;
	for (int i = 0; i < 7; i++) if (inr(x, y, bx + 52, by + 336 + i * 49, 420, 18)) return 950 + i;
	return -1;
}
static void ease_click(int h) {
	if (ease_page >= 0) {
		if (h >= 960 && h < 969) { ease_val[ease_page][h - 960] = !ease_val[ease_page][h - 960]; ease_dirty = true; }
		else if (h == 507) { if (ease_dirty) ease_save_page(ease_page); nav_back(); }
		else if (h == 508) { nav_back(); }
		else if (h == 509 && ease_dirty) ease_save_page(ease_page);
		return;
	}
	if (h >= 950 && h < 957) { ease_page = h - 950; ease_load_page(ease_page); nav_push(); return; }
	if (h == 940) ease_read = !ease_read;
	else if (h == 941) ease_scan = !ease_scan;
	else if (h == 942) run("kmag || kmagnifier || xzoom");
	else if (h == 943) run("orca || espeak-ng \"Narrator is not available\"");
	else if (h == 944) run("onboard || squeekboard || wvkbd-mobintl || florence");
	else if (h == 945) snprintf(note, sizeof note, "High Contrast: pick a high-contrast theme in Window Color and Appearance.");
}

static bool has_bar(void) { return page <= PAGE_COLOR || page == PAGE_EASE; }
static void nav_show(int pg, int ep) {
	page = pg; ease_page = ep;
	if (pg == PAGE_MAIN) xdg_toplevel_set_title(G.top, "Personalization");
	else if (pg == PAGE_WALL) xdg_toplevel_set_title(G.top, "Desktop Background");
	else if (pg == PAGE_COLOR) xdg_toplevel_set_title(G.top, "Window Color and Appearance");
	else if (pg == PAGE_EASE) { if (ep >= 0) ease_load_page(ep); xdg_toplevel_set_title(G.top, "Ease of Access Center"); }
	hover = -1;
	redraw();
}

