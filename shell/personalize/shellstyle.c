/* wayhorn-personalize: Shell Style: Start orb, taskbar, window buttons, logon screen.
 * Part of shell/personalize.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- Shell Style: Start orb, taskbar, window buttons, logon screen... laid over the stock art (see wstyle.h) ---------- */
static struct ws_style st_list[64];
static int st_n, st_sel;                       /* st_sel 0 = the stock Vista art, 1.. = st_list[st_sel - 1] */
static bool st_dirty;
static char st_msg[160];
static cairo_surface_t *st_prev[6];

static const struct st_elem { const char *label, *rel; bool dir; } st_elems[7] = {
	{ "Start orb", "orb.png", false }, { "Taskbar", "tasks.svg", false }, { "Start menu", "start", true }, { "Window buttons", "caption", true },
	{ "Logon and lock screen", "logon", true }, { "Tray icons", "tray", true }, { "Desktop and folder icons", "icons", true } };

static void st_base(char *out, size_t n) {
	const char *a = ui_assets_dir(); char b[800], l[800];
	snprintf(b, sizeof b, "%s/.wh-base", a);
	ssize_t r = readlink(b, l, sizeof l - 1);
	if (r > 0) { l[r] = 0; snprintf(out, n, "%s", l); } else snprintf(out, n, "%s", a);
}
static void st_file(const char *rel, char *out, size_t n) {              /* where `rel` comes from for the style being looked at */
	char c[700], p[900]; ws_config_dir(c, sizeof c);
	snprintf(p, sizeof p, "%s/style-custom/%s", c, rel); if (access(p, R_OK) == 0) { snprintf(out, n, "%s", p); return; }
	if (st_sel > 0) { snprintf(p, sizeof p, "%s/styles/%s/assets/%s", c, st_list[st_sel - 1].id, rel); if (access(p, R_OK) == 0) { snprintf(out, n, "%s", p); return; } }
	char b[800]; st_base(b, sizeof b); snprintf(out, n, "%s/%s", b, rel);
}
static cairo_surface_t *st_load(const char *path, int mw, int mh) {      /* any image, shrunk to fit, with its alpha */
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_size(path, mw, mh, NULL);
	if (!pb) return NULL;
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), nc = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	uint32_t *d = (uint32_t *)cairo_image_surface_get_data(sf); int ds = cairo_image_surface_get_stride(sf) / 4;
	const guchar *src = gdk_pixbuf_get_pixels(pb);
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		const guchar *q = src + (size_t)y * rs + (size_t)x * nc; unsigned a = nc == 4 ? q[3] : 255;
		d[y * ds + x] = a << 24 | (q[0] * a / 255) << 16 | (q[1] * a / 255) << 8 | (q[2] * a / 255);
	}
	cairo_surface_mark_dirty(sf); g_object_unref(pb);
	return sf;
}
static void st_preview_load(void) {
	for (int i = 0; i < 6; i++) if (st_prev[i]) { cairo_surface_destroy(st_prev[i]); st_prev[i] = NULL; }
	char p[1000];
	st_file("orb.png", p, sizeof p); st_prev[0] = st_load(p, 200, 200);
	st_file("caption/focused_close_normal.png", p, sizeof p); st_prev[1] = st_load(p, 80, 30);
	st_file("caption/focused_minimize_normal.png", p, sizeof p); st_prev[4] = st_load(p, 80, 30);
	st_file("caption/focused_maximize_normal.png", p, sizeof p); st_prev[5] = st_load(p, 80, 30);
	st_file("logon/bg_5031.jpg", p, sizeof p); st_prev[2] = st_load(p, 150, 92);
	st_file("icons/folder.png", p, sizeof p); st_prev[3] = st_load(p, 32, 32);
}
static void st_load_list(void) {
	char cur[64]; st_n = ws_list(st_list, 64); st_sel = 0;
	if (ws_active(cur, sizeof cur)) for (int i = 0; i < st_n; i++) if (!strcmp(st_list[i].id, cur)) st_sel = i + 1;
	st_dirty = false; st_preview_load();
}
static void goto_style(void) {
	page = PAGE_STYLE; st_msg[0] = 0; st_load_list();
	xdg_toplevel_set_title(G.top, "Shell Style");
}
static const char *st_label(int i) { return i == 0 ? "Windows Vista (stock)" : st_list[i - 1].name; }
static const char *st_origin_name(int o) { return o == 2 ? "Changed by you" : o == 1 ? "From the style" : "Stock"; }

static void draw_style(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	dlg_tab(cr, "Shell Style");
	para(cr, "A shell style replaces the Start orb, taskbar, window buttons, logon screen and icons in one click. Pick one, or change single pieces below.", 21, 36, W - 44, 0x000000);
	ui_text_mn(cr, PFONT, "&Style:", 21, 76, 80, 0, 0, 0, 0, 1, false);
	combo(cr, 21, 94, 200, st_label(st_sel), hover == 800);
	dlg_button(cr, 229, 94, 70, "Import...", hover == 801, false, true);
	dlg_button(cr, 305, 94, 70, "Export...", hover == 802, false, st_sel > 0);
	dlg_button(cr, 381, 94, 58, "Delete", hover == 803, false, st_sel > 0);
	/* a sample of the style being looked at */
	dlg_group(cr, 15, 126, W - 30, 98, "Sample");
	double bx = 28, by = 144;
	if (st_prev[0]) { int ow = cairo_image_surface_get_width(st_prev[0]), oh = cairo_image_surface_get_height(st_prev[0]); cairo_save(cr); cairo_rectangle(cr, bx + 4, by + 2, ow, oh / 3); cairo_clip(cr);
	  cairo_set_source_surface(cr, st_prev[0], bx + 4, by + 2); cairo_paint(cr); cairo_restore(cr); }
	{ double wx = bx + 110; for (int k = 4; k <= 5; k++) if (st_prev[k]) { cairo_set_source_surface(cr, st_prev[k], wx, by + 10); cairo_paint(cr); wx += cairo_image_surface_get_width(st_prev[k]); }
	  if (st_prev[1]) { cairo_set_source_surface(cr, st_prev[1], wx, by + 10); cairo_paint(cr); } }
	if (st_prev[3]) { cairo_set_source_surface(cr, st_prev[3], bx + 130, by + 38); cairo_paint(cr); }
	if (st_prev[2]) { double lx = W - 28 - 130; cairo_save(cr); cairo_rectangle(cr, lx, by, 130, 72); cairo_clip(cr); cairo_scale(cr, 130.0 / cairo_image_surface_get_width(st_prev[2]), 72.0 / cairo_image_surface_get_height(st_prev[2]));
	  cairo_set_source_surface(cr, st_prev[2], lx * cairo_image_surface_get_width(st_prev[2]) / 130.0, by * cairo_image_surface_get_height(st_prev[2]) / 72.0); cairo_paint(cr); cairo_restore(cr); }
	if (st_sel > 0 && st_list[st_sel - 1].author[0]) { char a[160]; snprintf(a, sizeof a, "by %s", st_list[st_sel - 1].author); text(cr, a, 28, 204, 200, 0x707070); }
	/* single pieces */
	dlg_group(cr, 15, 232, W - 30, 7 * 22 + 34, "Change single pieces");
	for (int i = 0; i < 7; i++) {
		double y = 254 + i * 22;
		text(cr, st_elems[i].label, 28, y + 3, 170, 0x000000);
		text(cr, st_origin_name(ws_origin(st_elems[i].rel)), 200, y + 3, 110, ws_origin(st_elems[i].rel) == 2 ? 0x003399 : 0x707070);
		dlg_button(cr, W - 28 - 70 - 68 - 6, y, 68, "Browse...", hover == 810 + i, false, true);
		dlg_button(cr, W - 28 - 70, y, 70, "Reset", hover == 830 + i, false, ws_origin(st_elems[i].rel) == 2);
	}
	dlg_button(cr, 21, 436, 190, "Save this look as a style...", hover == 840, false, true);
	dlg_button(cr, 219, 436, 150, "Undo my changes", hover == 841, false, true);
	if (st_msg[0]) text(cr, st_msg, 21, 468, W - 40, 0x707070);
	dlg_bottom(cr, st_dirty);
	if (s_menu) dropdown(cr, 21, 117, 200, st_n + 1, st_label, st_sel);
}
static int style_hit(double x, double y) {
	if (inr(x, y, W - 249, H - 34, 73, 23)) return 507;
	if (inr(x, y, W - 169, H - 34, 73, 23)) return 508;
	if (inr(x, y, W - 89, H - 34, 73, 23)) return 509;
	if (s_menu) { for (int i = 0; i <= st_n; i++) if (inr(x, y, 21, 119 + i * 17, 200, 17)) return 520 + i; return 599; }
	if (inr(x, y, 21, 94, 200, 23)) return 800;
	if (inr(x, y, 229, 94, 70, 23)) return 801;
	if (inr(x, y, 305, 94, 70, 23)) return 802;
	if (inr(x, y, 381, 94, 58, 23)) return 803;
	for (int i = 0; i < 7; i++) { double yy = 254 + i * 22; if (inr(x, yy > 0 ? y : y, W - 28 - 70 - 68 - 6, yy, 68, 23)) return 810 + i; if (inr(x, y, W - 28 - 70, yy, 70, 23)) return 830 + i; }
	if (inr(x, y, 21, 436, 190, 23)) return 840;
	if (inr(x, y, 219, 436, 150, 23)) return 841;
	return -1;
}
static void st_ipc(const char *msg) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *wd = getenv("WAYLAND_DISPLAY");
	if (!rt) return;
	int fd = socket(AF_UNIX, SOCK_DGRAM, 0); if (fd < 0) return;
	struct sockaddr_un a; memset(&a, 0, sizeof a); a.sun_family = AF_UNIX;
	snprintf(a.sun_path, sizeof a.sun_path, "%s/wayhorn-compositor.%s.sock", rt, wd ? wd : "wayland-0");
	if (sendto(fd, msg, strlen(msg), 0, (struct sockaddr *)&a, sizeof a) < 0) { }
	close(fd);
}
static bool st_ask(const char *cmd, char *out, size_t n) {
	out[0] = 0; FILE *pp = popen(cmd, "r"); if (!pp) return false;
	if (fgets(out, (int)n, pp)) out[strcspn(out, "\r\n")] = 0;
	int rc = pclose(pp);
	return rc == 0 && out[0];
}
static void st_apply(void) {
	ws_set_active(st_sel > 0 ? st_list[st_sel - 1].id : "");
	if (ws_rebuild()) { st_ipc("style reload"); snprintf(st_msg, sizeof st_msg, "Applied. The shell restarts to show it."); }
	else snprintf(st_msg, sizeof st_msg, "Saved. Log out and in again to see it.");
	st_dirty = false; st_preview_load();
}
static void style_click(int h) {
	if (s_menu) { s_menu = false; if (h >= 520 && h <= 520 + st_n) { st_sel = h - 520; st_dirty = true; st_msg[0] = 0; st_preview_load(); } return; }
	if (h == 800) s_menu = true;
	else if (h == 801) {
		char f[900], id[96], err[200], cmd[400] = "wayhorn-dialog --file-selection --title='Import a shell style' --file-filter='Shell styles | *.wayhorn-style *.zip *.7z' 2>/dev/null";
		if (st_ask(cmd, f, sizeof f)) {
			if (ws_import(f, id, sizeof id, err, sizeof err)) { st_load_list(); for (int i = 0; i < st_n; i++) if (!strcmp(st_list[i].id, id)) st_sel = i + 1; st_dirty = true; st_preview_load(); snprintf(st_msg, sizeof st_msg, "Imported \"%s\". Press Apply to use it.", id); }
			else snprintf(st_msg, sizeof st_msg, "%s", err);
		}
	}
	else if (h == 802 && st_sel > 0) {
		char f[900], cmd[500], err[200];
		snprintf(cmd, sizeof cmd, "wayhorn-dialog --file-selection --save --confirm-overwrite --title='Export shell style' --filename='%s.wayhorn-style' 2>/dev/null", st_list[st_sel - 1].id);
		if (st_ask(cmd, f, sizeof f)) snprintf(st_msg, sizeof st_msg, "%s", ws_export(st_list[st_sel - 1].id, f, err, sizeof err) ? "Exported." : err);
	}
	else if (h == 803 && st_sel > 0) { ws_delete(st_list[st_sel - 1].id); st_load_list(); st_dirty = true; snprintf(st_msg, sizeof st_msg, "Style deleted."); }
	else if (h >= 810 && h < 817) {
		const struct st_elem *e = &st_elems[h - 810]; char f[900], cmd[500];
		if (e->dir) snprintf(cmd, sizeof cmd, "wayhorn-dialog --file-selection --directory --title='Choose the folder to use for %s' 2>/dev/null", e->label);
		else snprintf(cmd, sizeof cmd, "wayhorn-dialog --file-selection --title='Choose the file to use for %s' 2>/dev/null", e->label);
		if (st_ask(cmd, f, sizeof f)) { if (ws_custom_set(e->rel, f)) { st_dirty = true; st_preview_load(); snprintf(st_msg, sizeof st_msg, "%s changed. Press Apply.", e->label); } else snprintf(st_msg, sizeof st_msg, "Could not use that."); }
	}
	else if (h >= 830 && h < 837) { ws_custom_reset(st_elems[h - 830].rel); st_dirty = true; st_preview_load(); }
	else if (h == 840) {
		char name[80] = "", id[96];
		if (st_ask("wayhorn-dialog --entry --title='Save style' --text='Style name:' 2>/dev/null", name, sizeof name) && name[0]) {
			ws_save_current(name, id, sizeof id); ws_custom_clear(); ws_set_active(id); st_load_list();
			for (int i = 0; i < st_n; i++) if (!strcmp(st_list[i].id, id)) st_sel = i + 1;
			st_dirty = true; st_preview_load(); snprintf(st_msg, sizeof st_msg, "Saved as \"%s\". Press Apply.", id);
		}
	}
	else if (h == 841) { ws_custom_clear(); st_dirty = true; st_preview_load(); snprintf(st_msg, sizeof st_msg, "Your changes are undone. Press Apply."); }
	else if (h == 507) { if (st_dirty) st_apply(); G.running = false; }
	else if (h == 508) G.running = false;
	else if (h == 509 && st_dirty) st_apply();
}

static void run(const char *cmd);
static void draw_sound(cairo_t *cr);
static int sound_hit(double x, double y);
static void sound_click(int h);
static void goto_sound(void);
static int dpi_pct = 100, dpi_saved = 100;
static void dpi_save(void);
static void draw_ease(cairo_t *cr);
static int ease_hit(double x, double y);
static void ease_click(int h);
static void goto_ease(void);
static void draw_dpi(cairo_t *cr);
static void goto_dpi(void);
static void draw_icons(cairo_t *cr);
static void draw_display(cairo_t *cr);
static int small_hit(double x, double y);
static void small_click(int h);
static void goto_icons(void);
static void goto_display(void);
static void draw_mouse(cairo_t *cr);
static int mouse_hit(double x, double y);
static void mouse_click(int h);
static void goto_mouse(void);
static void draw(cairo_t *cr) {
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_paint(cr);
	if (page == PAGE_MAIN) draw_main(cr); else if (page == PAGE_TGRID) draw_tgrid(cr); else if (page == PAGE_WALL) draw_wall(cr); else if (page == PAGE_COLOR) draw_color(cr); else if (page == PAGE_SAVER) draw_saver(cr); else if (page == PAGE_SOUND) draw_sound(cr); else if (page == PAGE_MOUSE) draw_mouse(cr); else if (page == PAGE_ICONS) draw_icons(cr); else if (page == PAGE_DISPLAY) draw_display(cr); else if (page == PAGE_DPI) draw_dpi(cr); else if (page == PAGE_EASE) draw_ease(cr); else if (page == PAGE_STYLE) draw_style(cr); else if (page == PAGE_APPEAR) draw_appear(cr); else if (page == PAGE_EFFECTS) draw_effects(cr); else if (page == PAGE_DISPKEEP) draw_displaykeep(cr); else if (page == PAGE_DISPADV) draw_displayadv(cr); else if (page == PAGE_GLASS) draw_glass(cr);
	if (has_bar()) draw_top(cr);
	if (dd_for >= 0) dd_draw(cr);
}


