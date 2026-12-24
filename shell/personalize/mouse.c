/* wayhorn-personalize: Mouse Properties.
 * Part of shell/personalize.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- Mouse Properties: the Pointers tab picks an installed cursor theme (drawn from the theme's real pointers),
 * Pointer Options picks the size. Apply writes ~/.config/wayhorn/cursor and tells the compositor. ---------- */

struct ptr_role { const char *label, *name, *alt; };
static const struct ptr_role roles[] = {
	{ "Normal Select", "left_ptr", "default" }, { "Help Select", "help", "question_arrow" }, { "Working In Background", "progress", "left_ptr_watch" },
	{ "Busy", "wait", "watch" }, { "Precision Select", "crosshair", "cross" }, { "Text Select", "text", "xterm" },
	{ "Handwriting", "pencil", "draft" }, { "Unavailable", "not-allowed", "crossed_circle" }, { "Vertical Resize", "ns-resize", "sb_v_double_arrow" },
	{ "Horizontal Resize", "ew-resize", "sb_h_double_arrow" }, { "Diagonal Resize 1", "nwse-resize", "bd_double_arrow" },
	{ "Diagonal Resize 2", "nesw-resize", "fd_double_arrow" }, { "Move", "move", "fleur" }, { "Alternate Select", "up_arrow", "center_ptr" },
	{ "Link Select", "pointer", "hand2" },
};
#define N_ROLE ((int)(sizeof roles / sizeof *roles))
/* ---------- Mouse Properties: Buttons, Pointers, Pointer Options, Wheel, Hardware, as Vista's main.cpl (measured in the VM).
 * Pointers lists Vista's own schemes first (tools/extract-cursor-schemes.py makes them from the DVD), then the cursor themes
 * installed on the system. The settings go to ~/.config/wayhorn/input, which the compositor reads ("input reload"), and to
 * ~/.config/wayhorn/cursor (the scheme); the double-click time also reaches GTK. ---------- */
struct cth { char id[96], name[128], dir[700]; bool vista; };
static struct cth cths[48];
static int n_cth, cth_sel, mo_tab = 1, mo_scroll, mo_role, mo_drag = -1;
static bool mo_dirty, mo_menu;
static int mo_menu_scroll;
static cairo_surface_t *role_img[48][15];                       /* per theme and role, NULL when the theme has none */
static bool role_tried[48][15];
static cairo_surface_t *mo_img[16];
enum { MI_MOUSE, MI_SPEED, MI_SNAP, MI_TRAILS, MI_HIDE, MI_LOCATE, MI_WHEELV, MI_WHEELH, MI_FOLDER, MI_FOLDER_OPEN, MI_DEVICE, MI_THUMB, MI_TRACK, MI_SPINUP, MI_SPINDOWN, MI_N };
/* the settings */
static bool mo_swap, mo_clicklock, mo_precision = true, mo_snapto, mo_trails, mo_hidetype = true, mo_locate, mo_shadow = true, mo_screen;
static double mo_dbl = 400 / 700.0, mo_speed = 0.5, mo_trail_len = 1.0;   /* sliders, 0..1 */
static int mo_lines = 3, mo_chars = 3, mo_focus_spin = -1;
static bool mo_folder_open; static long mo_folder_t;
struct mdev { char name[160], type[48], maker[96], where[96]; };
static struct mdev mdevs[8]; static int n_mdev, mdev_sel;

static void cursor_scan(const char *root) {
	DIR *d = opendir(root);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d)) && n_cth < 48) {
		if (e->d_name[0] == '.' || !strncmp(e->d_name, "wayhorn-", 8)) continue;          /* Vista's schemes are listed from the assets */
		char cd[800];
		snprintf(cd, sizeof cd, "%s/%s/cursors", root, e->d_name);
		if (access(cd, R_OK) != 0) continue;
		bool dup = false;
		for (int i = 0; i < n_cth; i++) if (!strcmp(cths[i].id, e->d_name)) dup = true;
		if (dup) continue;
		struct cth *c = &cths[n_cth++]; memset(c, 0, sizeof *c);
		snprintf(c->id, sizeof c->id, "%s", e->d_name); snprintf(c->name, sizeof c->name, "%s", e->d_name); snprintf(c->dir, sizeof c->dir, "%s/%s", root, e->d_name);
	}
	closedir(d);
}
static int cmp_cth(const void *a, const void *b) {
	const struct cth *x = a, *y = b;
	if (x->vista != y->vista) return x->vista ? -1 : 1;                 /* Vista's schemes first, (None) at the very top */
	if (x->vista && !strcmp(x->id, "wayhorn-none")) return -1;
	if (y->vista && !strcmp(y->id, "wayhorn-none")) return 1;
	return strcasecmp(x->name, y->name);
}
static void schemes_load(void) {
	n_cth = 0;
	char p[700], l[300];
	snprintf(p, sizeof p, "%s/cursors/schemes.txt", ui_assets_dir());
	FILE *f = fopen(p, "r");
	while (f && fgets(l, sizeof l, f) && n_cth < 48) {
		l[strcspn(l, "\r\n")] = 0;
		char *tab = strchr(l, '\t'); if (!tab) continue; *tab = 0;
		struct cth *c = &cths[n_cth++]; memset(c, 0, sizeof *c); c->vista = true;
		snprintf(c->id, sizeof c->id, "%s", l);
		snprintf(c->name, sizeof c->name, strcmp(l, "wayhorn-none") ? "%s (system scheme)" : "%s", tab + 1);   /* as Vista lists them */
		snprintf(c->dir, sizeof c->dir, "%s/cursors/%s", ui_assets_dir(), l);
	}
	if (f) fclose(f);
	cursor_scan("/usr/share/icons"); cursor_scan("/usr/local/share/icons");
	const char *h = getenv("HOME");
	if (h) { snprintf(p, sizeof p, "%s/.icons", h); cursor_scan(p); snprintf(p, sizeof p, "%s/.local/share/icons", h); cursor_scan(p); }
	qsort(cths, n_cth, sizeof *cths, cmp_cth);
	memset(role_tried, 0, sizeof role_tried);
}
static cairo_surface_t *cursor_image(int th, int role) {
	if (th < 0 || th >= n_cth) return NULL;
	if (role_tried[th][role]) return role_img[th][role];
	role_tried[th][role] = true;
	char p[900]; XcursorImage *im = NULL;
	for (int k = 0; k < 2 && !im; k++) { snprintf(p, sizeof p, "%s/cursors/%s", cths[th].dir, k ? roles[role].alt : roles[role].name); im = XcursorFilenameLoadImage(p, 32); }
	if (!im) return NULL;
	cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, im->width, im->height);
	unsigned char *dst = cairo_image_surface_get_data(sf);
	int st = cairo_image_surface_get_stride(sf);
	for (unsigned y = 0; y < im->height; y++) memcpy(dst + y * st, im->pixels + y * im->width, im->width * 4);
	cairo_surface_mark_dirty(sf);
	XcursorImageDestroy(im);
	return role_img[th][role] = sf;
}
static void mouse_cfg(char *out, size_t n) { const char *h = getenv("HOME"); snprintf(out, n, "%s/.config/wayhorn/cursor", h ? h : "."); }
static void input_cfg(char *out, size_t n) { const char *h = getenv("HOME"); snprintf(out, n, "%s/.config/wayhorn/input", h ? h : "."); }
static void mdev_load(void) {                                            /* Hardware: the mice and touchpads the kernel knows */
	n_mdev = 0; mdev_sel = 0;
	FILE *f = fopen("/proc/bus/input/devices", "r"); char l[400]; struct mdev cur = { "", "", "", "" }; bool mouse = false;
	while (f && fgets(l, sizeof l, f)) {
		l[strcspn(l, "\n")] = 0;
		if (!strncmp(l, "N: Name=", 8)) { char *q = l + 8; if (*q == '"') q++; q[strcspn(q, "\"")] = 0; snprintf(cur.name, sizeof cur.name, "%s", q); }
		else if (!strncmp(l, "P: Phys=", 8)) snprintf(cur.where, sizeof cur.where, "%s", strstr(l, "usb") ? "on USB" : strstr(l, "isa0060") ? "plugged into PS/2 mouse port" : strstr(l, "i2c") ? "on I2C" : strstr(l, "bluetooth") || strchr(l + 8, ':') ? "on Bluetooth" : "on the computer");
		else if (!strncmp(l, "H: Handlers=", 12)) mouse = strstr(l, "mouse") != NULL;
		else if (!l[0]) {
			if (mouse && cur.name[0] && n_mdev < 8) {
				struct mdev *d = &mdevs[n_mdev++]; *d = cur;
				snprintf(d->type, sizeof d->type, "%s", strcasestr(cur.name, "touchpad") ? "Mice and other pointing devices" : "Mice and other pointing devices");
				char mk[96]; snprintf(mk, sizeof mk, "%s", cur.name); char *sp = strchr(mk, ' '); if (sp) *sp = 0;
				snprintf(d->maker, sizeof d->maker, "%s", mk);
			}
			memset(&cur, 0, sizeof cur); mouse = false;
		}
	}
	if (f) fclose(f);
}
static void goto_mouse_rest(void);
static void goto_mouse(void) {
	page = PAGE_MOUSE;
	goto_mouse_images();
	goto_mouse_rest();
}
static void goto_mouse_images(void) {
	static const char *im[MI_N] = { "mouse_buttons", "mo_speed", "mo_snap", "mo_trails", "mo_hide", "mo_locate", "mo_wheel_v", "mo_wheel_h", "mo_folder", "mo_folder_open", "mo_device", "trk_thumb", "trk_track", "spin_up", "spin_down" };
	for (int i = 0; i < MI_N; i++) if (!mo_img[i]) { char p[700]; snprintf(p, sizeof p, "%s/personalize/%s.png", ui_assets_dir(), im[i]); cairo_surface_t *s = cairo_image_surface_create_from_png(p); if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) mo_img[i] = s; else cairo_surface_destroy(s); }
	if (mo_img[MI_MOUSE]) {                                              /* the mouse picture: cyan is the background, magenta / yellow the two buttons */
		cairo_surface_flush(mo_img[MI_MOUSE]);
		unsigned char *d = cairo_image_surface_get_data(mo_img[MI_MOUSE]); int st = cairo_image_surface_get_stride(mo_img[MI_MOUSE]);
		for (int y = 0; y < cairo_image_surface_get_height(mo_img[MI_MOUSE]); y++) for (int x = 0; x < cairo_image_surface_get_width(mo_img[MI_MOUSE]); x++) {
			uint32_t *p = (uint32_t *)(d + y * st + x * 4); uint32_t c = *p & 0xffffff;
			if (c == 0x00ffff) *p = 0;
			else if (c == 0xff00ff) *p = 0xfe000001;                     /* marked: left button (alpha 254, see draw) */
			else if (c == 0xffff00) *p = 0xfe000002;                     /* right button */
		}
		cairo_surface_mark_dirty(mo_img[MI_MOUSE]);
	}
}
static void goto_mouse_rest(void) {
	schemes_load(); mdev_load();
	char p[600], l[200], want[96] = "";
	mouse_cfg(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (f) { while (fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; if (!strncmp(l, "theme=", 6)) snprintf(want, sizeof want, "%s", l + 6); } fclose(f); }
	if (!want[0] && getenv("XCURSOR_THEME")) snprintf(want, sizeof want, "%s", getenv("XCURSOR_THEME"));
	cth_sel = -1;
	for (int i = 0; i < n_cth; i++) if (!strcmp(cths[i].id, want)) cth_sel = i;
	if (cth_sel < 0) for (int i = 0; i < n_cth; i++) if (!strcmp(cths[i].id, "wayhorn-windows-aero")) cth_sel = i;   /* Vista's own default */
	if (cth_sel < 0) cth_sel = 0;
	input_cfg(p, sizeof p);
	if ((f = fopen(p, "r"))) {
		while (fgets(l, sizeof l, f)) {
			l[strcspn(l, "\r\n")] = 0; char *eq = strchr(l, '='); if (!eq) continue; *eq = 0; const char *v = eq + 1; int iv = atoi(v); double dv = atof(v);
			if (!strcmp(l, "left_handed")) mo_swap = iv; else if (!strcmp(l, "click_lock")) mo_clicklock = iv;
			else if (!strcmp(l, "double_click")) mo_dbl = fmin(1, fmax(0, (900 - iv) / 700.0));
			else if (!strcmp(l, "accel")) mo_speed = fmin(1, fmax(0, (dv + 1) / 2)); else if (!strcmp(l, "accel_profile")) mo_precision = strcmp(v, "flat") != 0;
			else if (!strcmp(l, "snap_to")) mo_snapto = iv; else if (!strcmp(l, "trails")) mo_trails = iv; else if (!strcmp(l, "trails_length")) mo_trail_len = dv;
			else if (!strcmp(l, "hide_typing")) mo_hidetype = iv; else if (!strcmp(l, "ctrl_locate")) mo_locate = iv; else if (!strcmp(l, "pointer_shadow")) mo_shadow = iv;
			else if (!strcmp(l, "wheel_lines")) { if (iv < 0) mo_screen = true; else { mo_screen = false; mo_lines = iv; } } else if (!strcmp(l, "wheel_chars")) mo_chars = iv;
		}
		fclose(f);
	}
	xdg_toplevel_set_title(G.top, "Mouse Properties");
}
/* key=value files: change some keys, keep the others */
static void kv_update(const char *path, const char *const *keys, char vals[][64], int n) {
	char *lines[200]; int nl = 0; char l[400];
	FILE *f = fopen(path, "r");
	while (f && fgets(l, sizeof l, f) && nl < 200) {
		bool ours = false;
		for (int i = 0; i < n; i++) { size_t kl = strlen(keys[i]); if (!strncmp(l, keys[i], kl) && l[kl] == '=') ours = true; }
		if (!ours) lines[nl++] = strdup(l);
	}
	if (f) fclose(f);
	char d[700]; snprintf(d, sizeof d, "%s", path); *strrchr(d, '/') = 0; mkdir(d, 0755);
	if (!(f = fopen(path, "w"))) return;
	for (int i = 0; i < nl; i++) { fputs(lines[i], f); free(lines[i]); }
	for (int i = 0; i < n; i++) fprintf(f, "%s=%s\n", keys[i], vals[i]);
	fclose(f);
}
static void ini_set(const char *path, const char *key, const char *val) {   /* a key of [Settings] in GTK's settings.ini */
	char *lines[200]; int nl = 0; char l[400]; bool done = false, insec = false;
	FILE *f = fopen(path, "r");
	while (f && fgets(l, sizeof l, f) && nl < 198) {
		if (l[0] == '[') insec = !strncmp(l, "[Settings]", 10);
		size_t kl = strlen(key);
		if (insec && !strncmp(l, key, kl) && (l[kl] == '=' || l[kl] == ' ')) { char b[300]; snprintf(b, sizeof b, "%s=%s\n", key, val); lines[nl++] = strdup(b); done = true; continue; }
		lines[nl++] = strdup(l);
		if (!strncmp(l, "[Settings]", 10) && !done) { char b[300]; snprintf(b, sizeof b, "%s=%s\n", key, val); lines[nl++] = strdup(b); done = true; }
	}
	if (f) fclose(f);
	char d[700]; snprintf(d, sizeof d, "%s", path); *strrchr(d, '/') = 0; mkdir(d, 0755);
	if (!(f = fopen(path, "w"))) return;
	if (!done) fprintf(f, "[Settings]\n%s=%s\n", key, val);
	for (int i = 0; i < nl; i++) { fputs(lines[i], f); free(lines[i]); }
	fclose(f);
}
static int mo_dbl_ms(void) { return (int)lround(900 - mo_dbl * 700); }
static void mouse_apply(void) {
	char p[700];
	const char *h = getenv("HOME");
	struct cth *c = n_cth ? &cths[cth_sel] : NULL;
	if (c && c->vista) {                                                 /* a Vista scheme: linked where every program looks for cursors */
		char link[800], dir[700], real[PATH_MAX];
		snprintf(dir, sizeof dir, "%s/.local/share/icons", h ? h : "."); mkdir(dir, 0755);
		snprintf(link, sizeof link, "%s/%s", dir, c->id);
		if (realpath(c->dir, real)) { unlink(link); if (symlink(real, link) != 0) { } }
	}
	mouse_cfg(p, sizeof p);
	{ static const char *k[2] = { "theme", "size" }; char v[2][64]; snprintf(v[0], 64, "%s", c ? c->id : ""); snprintf(v[1], 64, "%d", c && c->vista ? 32 : 24); kv_update(p, k, v, 2); }
	input_cfg(p, sizeof p);
	static const char *k[13] = { "left_handed", "click_lock", "double_click", "accel", "accel_profile", "snap_to", "trails", "trails_length", "hide_typing", "ctrl_locate", "pointer_shadow", "wheel_lines", "wheel_chars" };
	char v[13][64];
	snprintf(v[0], 64, "%d", mo_swap); snprintf(v[1], 64, "%d", mo_clicklock); snprintf(v[2], 64, "%d", mo_dbl_ms());
	snprintf(v[3], 64, "%.2f", mo_speed * 2 - 1); snprintf(v[4], 64, "%s", mo_precision ? "adaptive" : "flat");
	snprintf(v[5], 64, "%d", mo_snapto); snprintf(v[6], 64, "%d", mo_trails); snprintf(v[7], 64, "%.2f", mo_trail_len);
	snprintf(v[8], 64, "%d", mo_hidetype); snprintf(v[9], 64, "%d", mo_locate); snprintf(v[10], 64, "%d", mo_shadow);
	snprintf(v[11], 64, "%d", mo_screen ? -1 : mo_lines); snprintf(v[12], 64, "%d", mo_chars);
	kv_update(p, k, v, 13);
	char ms[16]; snprintf(ms, sizeof ms, "%d", mo_dbl_ms());                 /* GTK programs: settings.ini and GSettings */
	snprintf(p, sizeof p, "%s/.config/gtk-3.0/settings.ini", h ? h : "."); ini_set(p, "gtk-double-click-time", ms);
	snprintf(p, sizeof p, "%s/.config/gtk-4.0/settings.ini", h ? h : "."); ini_set(p, "gtk-double-click-time", ms);
	char cmd[600];
	snprintf(cmd, sizeof cmd, "gsettings set org.gnome.desktop.peripherals.mouse double-click %s 2>/dev/null; gsettings set org.gnome.desktop.interface cursor-theme '%s' 2>/dev/null; true", ms, c ? c->id : "default");
	run(cmd);
	mo_dirty = false;
	run("python3 -c \"import os,socket;s=socket.socket(socket.AF_UNIX,socket.SOCK_DGRAM);p='%s/wayhorn-compositor.%s.sock'%(os.environ['XDG_RUNTIME_DIR'],os.environ.get('WAYLAND_DISPLAY','0'));s.sendto(b'cursor reload',p);s.sendto(b'input reload',p)\"");
}

/* ---- drawing ---- */
static void mo_icon(cairo_t *cr, int i, double x, double y) { if (mo_img[i]) { cairo_set_source_surface(cr, mo_img[i], x, y); cairo_paint(cr); } }
/* Vista's track bar: the theme's groove, ticks under it and the pointed thumb (5 states of 19 px) */
static void trackbar(cairo_t *cr, double x, double y, double w, double val, int ticks, bool enabled, int id) {
	if (!ui_vstyle_control(cr, "controls/trackbar_track", 0, x, y + 8, w, 4)) {   /* an imported visual style's track, else Vista's */
	cairo_rectangle(cr, x + 0.5, y + 8.5, w - 1, 3); cairo_set_source_rgb(cr, 0.91, 0.91, 0.92); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.69, 0.69, 0.70); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	cairo_set_source_rgb(cr, enabled ? 0.55 : 0.75, enabled ? 0.55 : 0.75, enabled ? 0.55 : 0.75);
	for (int i = 0; i < ticks; i++) { double tx = round(x + 5 + i * (w - 10) / (ticks - 1)); cairo_rectangle(cr, tx, y + 22, 1, 1); cairo_fill(cr); }
	double tx = round(x + 5 + val * (w - 10)) - 5;
	int st = !enabled ? 4 : mo_drag == id ? 2 : hover == id ? 1 : 0;
	if (ui_vstyle_glyph(cr, "controls/trackbar_thumb", st, tx, y + 1, 11, 19)) {}   /* THUMBBOTTOM: normal, hot, pressed, focused, disabled */
	else if (mo_img[MI_THUMB]) { cairo_save(cr); cairo_rectangle(cr, tx, y + 1, 11, 19); cairo_clip(cr); cairo_set_source_surface(cr, mo_img[MI_THUMB], tx, y + 1 - st * 19); cairo_paint(cr); cairo_restore(cr); }
}
static void spinbox(cairo_t *cr, double x, double y, int v, bool enabled, int id) {   /* a number box with its up / down buttons */
	cairo_rectangle(cr, x + 0.5, y + 0.5, 74, 21); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 0.67, 0.68, 0.70); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	char b[16]; snprintf(b, sizeof b, "%d", v);
	double g = enabled ? 0 : 0.55;
	ui_text(cr, PFONT, b, x + 2, y + 3, 56, 1, g, g, g, 1, false);
	if (enabled && mo_focus_spin == id) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, x + 31 + ui_text_width(PFONT, b) / 2.0, y + 4, 1, 14); cairo_fill(cr); }
	for (int k = 0; k < 2; k++) {
		double by = y + 1 + k * 10;
		bool hot = enabled && hover == id + 1 + k;
		ui_button_frame(cr, x + 58, by, 16, 10, ui_button_state(enabled, hot, hot && pressed_btn, false));
		cairo_surface_t *gl = mo_img[k ? MI_SPINDOWN : MI_SPINUP];
		if (gl) { cairo_save(cr); cairo_rectangle(cr, x + 62, by + 2, 7, 6); cairo_clip(cr); cairo_set_source_surface(cr, gl, x + 62, by + 2 - (enabled ? 0 : 18)); cairo_paint(cr); cairo_restore(cr); }
	}
}
static void mo_check(cairo_t *cr, double x, double y, bool on, const char *label, int id, bool enabled) {
	ui_checkbox(cr, x, y, on, enabled, enabled && hover == id, enabled && hover == id && pressed_btn);
	double g = enabled ? 0 : 0.55;
	ui_text_mn(cr, PFONT, label, x + 17, y - 1, 300, 0, g, g, g, 1, false);
}

static const char *mo_tabs[5] = { "Buttons", "Pointers", "Pointer Options", "Wheel", "Hardware" };
static double mo_tab_w(int i) { return round(ui_text_width(PFONT, mo_tabs[i]) + 14); }
static double mo_tab_x(int i) { double x = 7; for (int k = 0; k < i; k++) x += mo_tab_w(k); return x; }
static void draw_mouse(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	for (int i = 0; i < 5; i++) if (i != mo_tab) { ui_tab_unselected(cr, mo_tab_x(i), 10, mo_tab_w(i), i != mo_tab + 1, i != mo_tab - 1); ctext(cr, mo_tabs[i], mo_tab_x(i), 12, mo_tab_w(i), 0x000000); }
	ui_tab_page(cr, 6, 27, W - 12, 359);
	{ double x = mo_tab_x(mo_tab), w = mo_tab_w(mo_tab);
	  ui_tab_selected(cr, x, 8, w, 27);
	  ctext(cr, mo_tabs[mo_tab], x, 10, w, 0x000000); }
	if (mo_tab == 0) {
		dlg_group(cr, 21, 39, 357, 114, "Button configuration");
		mo_check(cr, 32, 63, mo_swap, "&Switch primary and secondary buttons", 860, true);
		para2(cr, "Select this check box to make the button on the right the one you use for primary functions such as selecting and dragging.", 30, 84, 236, 0x000000, 13);
		cairo_rectangle(cr, 270, 50, 98, 101); ui_set_face(cr); cairo_fill(cr);
		if (mo_img[MI_MOUSE]) {                                          /* the primary button in the selection blue, the other grey */
			cairo_surface_t *m = mo_img[MI_MOUSE]; int mw = cairo_image_surface_get_width(m), mh = cairo_image_surface_get_height(m);
			cairo_surface_t *t = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, mw, mh);
			unsigned char *sd = cairo_image_surface_get_data(m), *td = cairo_image_surface_get_data(t); int ss = cairo_image_surface_get_stride(m), ts = cairo_image_surface_get_stride(t);
			for (int y = 0; y < mh; y++) for (int x = 0; x < mw; x++) {
				uint32_t c = *(uint32_t *)(sd + y * ss + x * 4), o = c;
				if (c == 0xfe000001) o = mo_swap ? 0xffbcbcbc : 0xff3399ff; else if (c == 0xfe000002) o = mo_swap ? 0xff3399ff : 0xffbcbcbc;
				*(uint32_t *)(td + y * ts + x * 4) = o;
			}
			cairo_surface_mark_dirty(t); cairo_set_source_surface(cr, t, 277, 60); cairo_paint(cr); cairo_surface_destroy(t);
		}
		dlg_group(cr, 21, 156, 357, 106, "Double-click speed");
		para2(cr, "Double-click the folder to test your setting. If the folder does not open or close, try using a slower setting.", 30, 171, 260, 0x000000, 13);
		ui_text_mn(cr, PFONT, "Spee&d:", 30, 222, 60, 0, 0, 0, 0, 1, false);
		text(cr, "Slow", 79, 222, 40, 0x000000); text(cr, "Fast", 223, 222, 40, 0x000000);
		trackbar(cr, 112, 216, 104, mo_dbl, 11, true, 870);
		cairo_rectangle(cr, 307.5, 191.5, 58, 59); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
		cairo_set_source_rgb(cr, 0.85, 0.85, 0.85); cairo_stroke(cr);
		mo_icon(cr, mo_folder_open ? MI_FOLDER_OPEN : MI_FOLDER, 320, 205);
		dlg_group(cr, 21, 265, 357, 105, "ClickLock");
		mo_check(cr, 32, 288, mo_clicklock, "&Turn on ClickLock", 862, true);
		dlg_button(cr, 272, 284, 93, "S&ettings...", false, false, false);
		para2(cr, "Enables you to highlight or drag without holding down the mouse button. To set, briefly press the mouse button. To release, click the mouse button again.", 30, 311, 336, 0x000000, 13);
	} else if (mo_tab == 1) {
		dlg_group(cr, 21, 39, 267, 85, "Scheme");
		ui_combo_frame(cr, 30, 64, 247, 21, true, hover == 810, mo_menu);
		text(cr, n_cth ? cths[cth_sel].name : "(None)", 35, 66, 220, 0x000000);
		dlg_button(cr, 122, 94, 73, "Sa&ve As...", false, false, false);
		dlg_button(cr, 203, 94, 73, "&Delete", false, false, false);
		ui_list_box(cr, 297, 46, 79, 79);
		cairo_surface_t *pv = cursor_image(cth_sel, mo_role);
		if (pv) { cairo_set_source_surface(cr, pv, 297 + (78 - cairo_image_surface_get_width(pv)) / 2.0, 46 + (78 - cairo_image_surface_get_height(pv)) / 2.0); cairo_paint(cr); }
		ui_text_mn(cr, PFONT, "&Customize:", 21, 136, 100, 0, 0, 0, 0, 1, false);
		ui_list_box(cr, 21, 154, 356, 184);
		cairo_save(cr); cairo_rectangle(cr, 22, 155, 337, 182); cairo_clip(cr);
		for (int r = 0; r < 6; r++) {
			int i = mo_scroll + r;
			if (i >= N_ROLE) break;
			double y = 156 + r * 34;
			bool sel = i == mo_role;
			if (sel) { cairo_rectangle(cr, 23, y, 336, 34); ui_set_highlight(cr); cairo_fill(cr); }
			text(cr, roles[i].label, 30, y + 9, 230, sel ? 0xffffff : 0x000000);
			cairo_surface_t *im = cursor_image(cth_sel, i);
			if (im) { cairo_set_source_surface(cr, im, 302, y + 1); cairo_paint(cr); }
		}
		cairo_restore(cr);
		{ double room = 181 - 32, th = fmax(room * 6 / N_ROLE, 20); ui_scrollbar_v(cr, 359, 155, 181, (room - th) * mo_scroll / (double)(N_ROLE - 6), th, false); }
		mo_check(cr, 22, 347, mo_shadow, "&Enable pointer shadow", 841, true);
		dlg_button(cr, 222, 350, 73, "Use De&fault", hover == 840, false, true);
		dlg_button(cr, 303, 350, 73, "&Browse...", false, false, false);
		if (mo_menu) {                                                    /* the scheme list, 13 px rows like Vista's */
			int vis = n_cth < 22 ? n_cth : 22;
			cairo_rectangle(cr, 30.5, 85.5, 247, vis * 13 + 2); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.39, 0.39, 0.39); cairo_stroke(cr);
			for (int k = 0; k < vis; k++) {
				int i = mo_menu_scroll + k; if (i >= n_cth) break;
				bool hot = hover == 900 + k || (hover < 900 && i == cth_sel);
				if (hot) { cairo_rectangle(cr, 31, 86 + k * 13, 246, 13); ui_set_highlight(cr); cairo_fill(cr); }
				ui_text(cr, PFONT, cths[i].name, 33, 85 + k * 13, 240, 0, hot ? 1 : 0, hot ? 1 : 0, hot ? 1 : 0, 1, false);
			}
		}
	} else if (mo_tab == 2) {
		dlg_group(cr, 21, 38, 357, 98, "Motion");
		mo_icon(cr, MI_SPEED, 31, 65);
		ui_text_mn(cr, PFONT, "Sele&ct a pointer speed:", 73, 59, 200, 0, 0, 0, 0, 1, false);
		text(cr, "Slow", 76, 86, 40, 0x000000); text(cr, "Fast", 225, 86, 40, 0x000000);
		trackbar(cr, 107, 79, 108, mo_speed, 11, true, 871);
		mo_check(cr, 75, 117, mo_precision, "E&nhance pointer precision", 863, true);
		dlg_group(cr, 21, 143, 357, 61, "Snap To");
		mo_icon(cr, MI_SNAP, 31, 162);
		ui_checkbox(cr, 75, 165, mo_snapto, true, hover == 864, hover == 864 && pressed_btn);
		ui_text_mn(cr, PFONT, "A&utomatically move pointer to the default button in a", 92, 163, 280, 0, 0, 0, 0, 1, false);
		text(cr, "dialog box", 92, 177, 200, 0x000000);
		dlg_group(cr, 21, 212, 357, 158, "Visibility");
		mo_icon(cr, MI_TRAILS, 31, 241);
		mo_check(cr, 75, 238, mo_trails, "Dis&play pointer trails", 865, true);
		text(cr, "Short", 73, 260, 40, mo_trails ? 0x000000 : 0x8a8a8a); text(cr, "Long", 225, 260, 40, mo_trails ? 0x000000 : 0x8a8a8a);
		trackbar(cr, 107, 254, 108, mo_trail_len, 6, mo_trails, 872);
		mo_icon(cr, MI_HIDE, 31, 294);
		mo_check(cr, 75, 299, mo_hidetype, "&Hide pointer while typing", 866, true);
		mo_icon(cr, MI_LOCATE, 31, 335);
		mo_check(cr, 75, 340, mo_locate, "&Show location of pointer when I press the CTRL key", 867, true);
	} else if (mo_tab == 3) {
		dlg_group(cr, 21, 39, 357, 126, "Vertical Scrolling");
		mo_icon(cr, MI_WHEELV, 30, 61);
		text(cr, "Roll the wheel one notch to scroll:", 73, 65, 280, 0x000000);
		ui_radio(cr, 79, 92, !mo_screen, true, hover == 880, false);
		ui_text_mn(cr, PFONT, "&The following number of lines at a time:", 96, 89, 270, 0, 0, 0, 0, 1, false);
		spinbox(cr, 114, 110, mo_lines, !mo_screen, 882);
		ui_radio(cr, 79, 143, mo_screen, true, hover == 881, false);
		ui_text_mn(cr, PFONT, "&One screen at a time", 96, 140, 270, 0, 0, 0, 0, 1, false);
		dlg_group(cr, 21, 171, 357, 126, "Horizontal Scrolling");
		mo_icon(cr, MI_WHEELH, 30, 193);
		ui_text_mn(cr, PFONT, "Tilt the wheel to scroll the following number", 73, 195, 280, 0, 0, 0, 0, 1, false);
		text(cr, "of characters at a time:", 73, 209, 280, 0x000000);
		spinbox(cr, 114, 242, mo_chars, true, 885);
	} else {
		ui_text_mn(cr, PFONT, "D&evices:", 21, 38, 100, 0, 0, 0, 0, 1, false);
		ui_list_box(cr, 21, 59, 357, 76);
		cairo_rectangle(cr, 22, 60, 355, 18); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.84, 0.84, 0.84); cairo_rectangle(cr, 22, 77, 355, 1); cairo_fill(cr); cairo_rectangle(cr, 273, 61, 1, 16); cairo_fill(cr);
		text(cr, "Name", 27, 62, 200, 0x000000); text(cr, "Type", 280, 62, 90, 0x000000);
		for (int i = 0; i < n_mdev && i < 3; i++) {
			double y = 79 + i * 18;
			if (i == mdev_sel) { cairo_rectangle(cr, 40, y, 233, 17); ui_set_highlight(cr); cairo_fill(cr); cairo_rectangle(cr, 274, y, 103, 17); ui_set_face(cr); cairo_fill(cr); }
			mo_icon(cr, MI_DEVICE, 24, y);
			text(cr, mdevs[i].name, 43, y + 1, 226, i == mdev_sel ? 0xffffff : 0x000000);
			text(cr, mdevs[i].type, 280, y + 1, 94, 0x000000);
		}
		dlg_group(cr, 21, 146, 357, 224, "Device Properties");
		if (n_mdev) {
			char b[300];
			snprintf(b, sizeof b, "Manufacturer: %s", mdevs[mdev_sel].maker); text(cr, b, 29, 169, 340, 0x000000);
			snprintf(b, sizeof b, "Location: %s", mdevs[mdev_sel].where); text(cr, b, 29, 189, 340, 0x000000);
			text(cr, "Device Status: This device is working properly.", 29, 209, 340, 0x000000);
		}
		dlg_button(cr, 278, 340, 87, "P&roperties", hover == 890, false, n_mdev > 0);
	}
	dlg_button(cr, W - 238, 394, 73, "OK", hover == 507, true, true);
	dlg_button(cr, W - 159, 394, 73, "Cancel", hover == 508, false, true);
	dlg_button(cr, W - 80, 394, 73, "Apply", hover == 509, false, mo_dirty);
}
static int mouse_hit(double x, double y) {
	if (mo_menu) { int vis = n_cth < 22 ? n_cth : 22; if (inr(x, y, 31, 86, 246, vis * 13)) return 900 + (int)((y - 86) / 13); return 899; }
	if (inr(x, y, W - 238, 394, 73, 23)) return 507;
	if (inr(x, y, W - 159, 394, 73, 23)) return 508;
	if (inr(x, y, W - 80, 394, 73, 23)) return 509;
	for (int i = 0; i < 5; i++) if (inr(x, y, mo_tab_x(i), 8, mo_tab_w(i), 20)) return 800 + i;
	if (mo_tab == 0) {
		if (inr(x, y, 30, 61, 240, 16)) return 860;
		if (inr(x, y, 108, 213, 112, 26)) return 870;
		if (inr(x, y, 308, 192, 57, 58)) return 869;
		if (inr(x, y, 30, 286, 160, 16)) return 862;
	} else if (mo_tab == 1) {
		if (inr(x, y, 30, 64, 247, 21)) return 810;
		for (int r = 0; r < 6; r++) if (inr(x, y, 23, 156 + r * 34, 336, 34)) return 830 + r;
		if (inr(x, y, 359, 155, 17, 181)) return 836;
		if (inr(x, y, 21, 345, 180, 16)) return 841;
		if (inr(x, y, 222, 350, 73, 23)) return 840;
	} else if (mo_tab == 2) {
		if (inr(x, y, 103, 76, 116, 26)) return 871;
		if (inr(x, y, 73, 115, 200, 16)) return 863;
		if (inr(x, y, 73, 163, 290, 30)) return 864;
		if (inr(x, y, 73, 236, 180, 16)) return 865;
		if (mo_trails && inr(x, y, 103, 251, 116, 26)) return 872;
		if (inr(x, y, 73, 297, 200, 16)) return 866;
		if (inr(x, y, 73, 338, 300, 16)) return 867;
	} else if (mo_tab == 3) {
		if (inr(x, y, 77, 90, 280, 18)) return 880;
		if (inr(x, y, 77, 141, 200, 18)) return 881;
		if (!mo_screen && inr(x, y, 172, 111, 16, 10)) return 883;
		if (!mo_screen && inr(x, y, 172, 121, 16, 10)) return 884;
		if (!mo_screen && inr(x, y, 114, 110, 58, 22)) return 882;
		if (inr(x, y, 172, 243, 16, 10)) return 886;
		if (inr(x, y, 172, 253, 16, 10)) return 887;
		if (inr(x, y, 114, 242, 58, 22)) return 885;
	} else {
		for (int i = 0; i < n_mdev && i < 3; i++) if (inr(x, y, 22, 79 + i * 18, 355, 18)) return 850 + i;
		if (n_mdev && inr(x, y, 278, 340, 87, 23)) return 890;
	}
	return -1;
}
static void mo_slider_at(int id, double x) {
	double x0 = id == 870 ? 112 : 107, w = id == 870 ? 104 : 108, v = fmin(1, fmax(0, (x - x0 - 5) / (w - 10)));
	int ticks = id == 872 ? 5 : 10; v = round(v * ticks) / ticks;          /* Vista's sliders stop on their ticks */
	if (id == 870) mo_dbl = v; else if (id == 871) mo_speed = v; else mo_trail_len = v;
	mo_dirty = true;
}
static void mouse_click(int h) {
	if (mo_menu) { mo_menu = false; if (h >= 900 && mo_menu_scroll + h - 900 < n_cth) { cth_sel = mo_menu_scroll + h - 900; mo_dirty = true; } return; }
	mo_focus_spin = -1;
	if (h >= 800 && h <= 804) { mo_tab = h - 800; if (mo_tab == 4) mdev_load(); }
	else if (h == 810) { mo_menu = true; mo_menu_scroll = 0; }
	else if (h >= 830 && h < 836) { int i = mo_scroll + h - 830; if (i < N_ROLE) mo_role = i; }
	else if (h == 836) { mo_scroll = py < 155 + 90 ? 0 : N_ROLE - 6; }
	else if (h == 840) { for (int i = 0; i < n_cth; i++) if (!strcmp(cths[i].id, "wayhorn-windows-aero")) cth_sel = i; mo_dirty = true; }   /* Use Default: Windows Aero */
	else if (h == 841) { mo_shadow = !mo_shadow; mo_dirty = true; }
	else if (h == 860) { mo_swap = !mo_swap; mo_dirty = true; }
	else if (h == 862) { mo_clicklock = !mo_clicklock; mo_dirty = true; }
	else if (h == 869) {                                                 /* the test folder opens and closes on a double click at the chosen speed */
		long t = (long)(g_get_monotonic_time() / 1000);
		if (t - mo_folder_t < mo_dbl_ms()) { mo_folder_open = !mo_folder_open; mo_folder_t = 0; } else mo_folder_t = t;
	}
	else if (h >= 870 && h <= 872) { mo_drag = h; mo_slider_at(h, px); }
	else if (h == 863) { mo_precision = !mo_precision; mo_dirty = true; }
	else if (h == 864) { mo_snapto = !mo_snapto; mo_dirty = true; }
	else if (h == 865) { mo_trails = !mo_trails; mo_dirty = true; }
	else if (h == 866) { mo_hidetype = !mo_hidetype; mo_dirty = true; }
	else if (h == 867) { mo_locate = !mo_locate; mo_dirty = true; }
	else if (h == 880) { mo_screen = false; mo_dirty = true; }
	else if (h == 881) { mo_screen = true; mo_dirty = true; }
	else if (h == 882 || h == 885) mo_focus_spin = h;
	else if (h == 883 || h == 884) { mo_lines = mo_lines + (h == 883 ? 1 : -1); if (mo_lines < 1) mo_lines = 1; if (mo_lines > 100) mo_lines = 100; mo_dirty = true; mo_focus_spin = 882; }
	else if (h == 886 || h == 887) { mo_chars = mo_chars + (h == 886 ? 1 : -1); if (mo_chars < 1) mo_chars = 1; if (mo_chars > 100) mo_chars = 100; mo_dirty = true; mo_focus_spin = 885; }
	else if (h >= 850 && h < 853) mdev_sel = h - 850;
	else if (h == 890) run("wayhorn-explorer --devices");
	else if (h == 507) { if (mo_dirty) mouse_apply(); G.running = false; }
	else if (h == 508) G.running = false;
	else if (h == 509 && mo_dirty) mouse_apply();
}
/* dragging a slider, the wheel over the lists, digits in the number boxes */
static bool mouse_motion(double x) { if (page != PAGE_MOUSE || mo_drag < 0) return false; if (!pressed_btn) { mo_drag = -1; return false; } mo_slider_at(mo_drag, x); return true; }
static bool mouse_wheel(double v) {
	if (page != PAGE_MOUSE) return false;
	if (mo_menu) { int vis = n_cth < 22 ? n_cth : 22; mo_menu_scroll += v > 0 ? 1 : -1; if (mo_menu_scroll > n_cth - vis) mo_menu_scroll = n_cth - vis; if (mo_menu_scroll < 0) mo_menu_scroll = 0; return true; }
	if (mo_tab == 1 && inr(px, py, 21, 154, 356, 183)) { mo_scroll += v > 0 ? 1 : -1; if (mo_scroll > N_ROLE - 6) mo_scroll = N_ROLE - 6; if (mo_scroll < 0) mo_scroll = 0; return true; }
	return false;
}
static bool mouse_key(xkb_keysym_t sym) {
	if (page != PAGE_MOUSE) return false;
	if (mo_menu && sym == XKB_KEY_Escape) { mo_menu = false; return true; }
	if (mo_focus_spin < 0) return false;
	int *v = mo_focus_spin == 882 ? &mo_lines : &mo_chars;
	if (sym >= XKB_KEY_0 && sym <= XKB_KEY_9) { *v = (*v * 10 + (int)(sym - XKB_KEY_0)) % 1000; if (*v > 100) *v = (int)(sym - XKB_KEY_0); }
	else if (sym == XKB_KEY_BackSpace) *v /= 10;
	else if (sym == XKB_KEY_Up) (*v)++; else if (sym == XKB_KEY_Down && *v > 1) (*v)--;
	else return false;
	if (*v < 1 && sym != XKB_KEY_BackSpace) *v = 1;
	mo_dirty = true; return true;
}



