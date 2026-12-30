/* wayhorn-explorer: drawing the window: header, toolbar, panes, the items; the Slide Show.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- drawing ---------- */

static double px = -1, py = -1;
static bool mouse_down;
static int hover_row = -1, hover_fav = -1, hover_hdr = -1, hover_tree = -1;
static enum { F_LIST, F_ADDR, F_SEARCH, F_NAME } focus = F_LIST;
static char addr[PATH_MAX];
static bool addr_sel;                                  /* the address text is selected: the next key replaces it all */
struct crumb { char label[64]; char path[PATH_MAX]; struct rect r; };
static struct crumb crumbs[64]; static int n_crumbs;
static struct rect crumb_arrow[64];              /* the arrow before each crumb: a menu of the folders / pages below the crumb before it */
static struct rect r_back, r_fwd, r_addr, r_refresh, r_search, r_org, r_views, r_help, r_recent, r_addr_drop;
static struct rect r_plx[5];                                   /* Plex's toolbar: Search, Folders, Up, Views, Details */
static struct rect r_lhmenu[5], r_lhstar;                      /* the Longhorn band's menus and the header's Favorites star */

static bool inr(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
static void rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

static cairo_surface_t *icon(const char *name, int size) {
	static struct { char path[700]; char key[48]; cairo_surface_t *s; } cache[320];
	static int n;
	static char style[8]; char kind[8]; snprintf(kind, sizeof kind, "%d", ui_longhorn());
	static char sty[700]; char probe[700]; ui_asset("explorer/folder_48.png", probe, sizeof probe);
	if (strcmp(sty, probe) || strcmp(style, kind)) {                    /* another theme: its own icons (the pictures already drawn stay: other code keeps them) */
		snprintf(sty, sizeof sty, "%s", probe); snprintf(style, sizeof style, "%s", kind);
		for (int i = 0; i < n; i++) cache[i].key[0] = 0;
	}
	char key[48]; snprintf(key, sizeof key, "%s_%d", name, size);
	for (int i = 0; i < n; i++) if (!strcmp(cache[i].key, key)) return cache[i].s;
	char rel[80], p[700]; snprintf(rel, sizeof rel, "explorer/%s.png", key); ui_asset(rel, p, sizeof p);
	for (int i = 0; i < n; i++) if (!cache[i].key[0] && !strcmp(cache[i].path, p)) { snprintf(cache[i].key, sizeof cache[i].key, "%s", key); return cache[i].s; }
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (n < 320) { snprintf(cache[n].key, sizeof cache[n].key, "%s", key); snprintf(cache[n].path, sizeof cache[n].path, "%s", p); cache[n++].s = s; }
	return s;
}
/* the picture a folder gets: Documents, Pictures, Music... have their own, like Vista's special folders */
/* the folder's name in a Longhorn header; a window opened as root says so */
static const char *header_title(void) {
	static char t[400]; const char *n = n_crumbs ? crumbs[n_crumbs - 1].label : "Computer";
	if (!getenv("WAYHORN_ROOT")) return n;
	snprintf(t, sizeof t, "Administrator: %s", n); return t;
}
static const char *folder_icon_for(const char *path) {
	static const GUserDirectory ds[] = { G_USER_DIRECTORY_DOCUMENTS, G_USER_DIRECTORY_PICTURES, G_USER_DIRECTORY_MUSIC, G_USER_DIRECTORY_VIDEOS, G_USER_DIRECTORY_DESKTOP, G_USER_DIRECTORY_DOWNLOAD, G_USER_DIRECTORY_PUBLIC_SHARE };
	static const char *ic[] = { "documents", "pictures", "music", "videos", "desktop", "downloads", "public" };
	for (size_t i = 0; i < sizeof ds / sizeof *ds; i++) { const char *d = g_get_user_special_dir(ds[i]); if (d && !strcmp(d, path) && strcmp(d, g_get_home_dir())) return ic[i]; }
	if (!strcmp(path, g_get_home_dir())) return "home";
	{ const char *bi = bn_view_icon(); if (bi && !strcmp(path, cwd)) return bi; }
	return "folder";
}
#include "palette.h"
static void draw_icon(cairo_t *cr, const char *name, int size, double x, double y) {
	cairo_surface_t *s = icon(name, size);
	if (s) { cairo_set_source_surface(cr, s, x, y); cairo_paint(cr); }
}

/* the drive (other than /) a folder is on, or -1; a folder of a drive mounted since the last scan rescans */
static int drive_of(const char *path) {
	for (int pass = 0; pass < 2; pass++) {
		int dr = -1; size_t dl = 0;
		for (int i = 0; i < n_drives; i++) { size_t l = strlen(drives[i].mount); if (drives[i].mount[0] == '/' && l > 1 && l > dl && !strncmp(path, drives[i].mount, l) && (path[l] == 0 || path[l] == '/')) { dr = i; dl = l; } }
		if (dr >= 0 || pass || !(g_str_has_prefix(path, "/run/media/") || g_str_has_prefix(path, "/media/") || !n_drives)) return dr;
		scan_drives();
	}
	return -1;
}
static void build_crumbs(void) {
	n_crumbs = 0;
	if (list_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); { static const char *cn2[9] = { "Printers", "User Accounts", "Device Manager", "Bluetooth Devices", "Windows Update", "Windows Firewall", "Keyboard", "Regional and Language Options", "Game Controllers" }; snprintf(crumbs[1].label, sizeof crumbs[1].label, "%s", cn2[list_kind]); } crumbs[0].path[0] = crumbs[1].path[0] = 0; n_crumbs = 2;
		if (list_kind == 1 && ua_page_now() != 0) { snprintf(crumbs[2].label, sizeof crumbs[2].label, "%s", ua_crumb_now()); crumbs[2].path[0] = 0; n_crumbs = 3; }   /* User Accounts > Change Your Password */
		return; }
	if (pf_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); snprintf(crumbs[1].label, sizeof crumbs[1].label, "Programs and Features"); crumbs[0].path[0] = crumbs[1].path[0] = 0; n_crumbs = 2; return; }
	if (dfp_mode) { static const char *c[4] = { "Control Panel", "Programs", "Default Programs", "" }; for (int i = 0; i < 3; i++) { snprintf(crumbs[i].label, sizeof crumbs[i].label, "%s", c[i]); crumbs[i].path[0] = 0; } n_crumbs = 3;
		if (dfp_page != DFP_MAIN) { snprintf(crumbs[3].label, sizeof crumbs[3].label, "%s", dfp_crumb()); crumbs[3].path[0] = 0; n_crumbs = 4; } return; }
	if (ap_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); snprintf(crumbs[1].label, sizeof crumbs[1].label, "Hardware and Sound"); snprintf(crumbs[2].label, sizeof crumbs[2].label, "AutoPlay"); crumbs[0].path[0] = crumbs[1].path[0] = crumbs[2].path[0] = 0; n_crumbs = 3; return; }
	if (wset_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); snprintf(crumbs[1].label, sizeof crumbs[1].label, "Wayhorn Settings"); crumbs[0].path[0] = crumbs[1].path[0] = 0; n_crumbs = 2; return; }
	if (perf_mode) {
		snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); snprintf(crumbs[1].label, sizeof crumbs[1].label, "Performance Information and Tools"); crumbs[0].path[0] = crumbs[1].path[0] = 0; n_crumbs = 2;
		if (perf_crumb()) { snprintf(crumbs[2].label, sizeof crumbs[2].label, "%s", perf_crumb()); crumbs[2].path[0] = 0; n_crumbs = 3; }
		return;
	}
	if (power_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); snprintf(crumbs[1].label, sizeof crumbs[1].label, "Power Options"); crumbs[0].path[0] = crumbs[1].path[0] = 0; n_crumbs = 2;
		if (pw_page_now() != 0) { snprintf(crumbs[2].label, sizeof crumbs[2].label, "%s", pw_crumb_now()); crumbs[2].path[0] = 0; n_crumbs = 3; }   /* Power Options > Edit Plan Settings */
		return; }
	if (cp_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); crumbs[0].path[0] = 0; n_crumbs = 1; return; }
	if (games_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "%s", mm_mode ? "Wayhorn Memento" : "Games"); crumbs[0].path[0] = 0; n_crumbs = 1;
		if (mm_mode && mm_connected()) { snprintf(crumbs[1].label, sizeof crumbs[1].label, "%s", mm_disk_name()); crumbs[1].path[0] = 0; n_crumbs = 2;
			for (int lv = 0; lv < 2 && mm_place_crumb(lv); lv++) { snprintf(crumbs[n_crumbs].label, sizeof crumbs[0].label, "%s", mm_place_crumb(lv)); crumbs[n_crumbs].path[0] = 0; n_crumbs++; } }
		return; }
	if (welcome_mode) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Welcome Center"); crumbs[0].path[0] = 0; n_crumbs = 1; return; }
	if (system_mode) { static const char *c3[3] = { "Control Panel", "System and Maintenance", "System" }; for (int i = 0; i < 3; i++) { snprintf(crumbs[i].label, sizeof crumbs[i].label, "%s", c3[i]); crumbs[i].path[0] = 0; } n_crumbs = 3; return; }
	if (printers) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Control Panel"); snprintf(crumbs[1].label, sizeof crumbs[1].label, "Hardware and Sound"); snprintf(crumbs[2].label, sizeof crumbs[2].label, "Printers"); crumbs[0].path[0] = crumbs[1].path[0] = 0; snprintf(crumbs[2].path, sizeof crumbs[2].path, "printers:"); n_crumbs = 3; return; }
	if (bn_view_name()) {                                                /* a disc's waiting files: Computer > DVD RW Drive (sr0) [> folder...] */
		snprintf(crumbs[0].label, sizeof crumbs[0].label, "Computer"); snprintf(crumbs[0].path, sizeof crumbs[0].path, "computer:");
		snprintf(crumbs[1].label, sizeof crumbs[1].label, "%s", bn_view_name()); snprintf(crumbs[1].path, sizeof crumbs[1].path, "burn:%s", bn_view_dev()); n_crumbs = 2;
		char root[PATH_MAX]; snprintf(root, sizeof root, "%s/wayhorn/burn/%s", g_get_user_data_dir(), bn_view_dev());
		const char *rest = cwd + strlen(root); char acc[PATH_MAX]; snprintf(acc, sizeof acc, "%s", root);
		while (*rest == '/' && n_crumbs < 15) { rest++; size_t k = strcspn(rest, "/"); if (!k) break; snprintf(crumbs[n_crumbs].label, sizeof crumbs[n_crumbs].label, "%.*s", (int)k, rest);
			size_t al = strlen(acc); snprintf(acc + al, sizeof acc - al, "/%.*s", (int)k, rest); snprintf(crumbs[n_crumbs].path, sizeof crumbs[n_crumbs].path, "%s", acc); n_crumbs++; rest += k; }
		return;
	}
	if (in_trash()) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Recycle Bin"); snprintf(crumbs[0].path, sizeof crumbs[0].path, "%s", cwd); n_crumbs = 1; return; }
	if (computer) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Computer"); snprintf(crumbs[0].path, sizeof crumbs[0].path, "computer:"); n_crumbs = 1; return; }
	if (recent) { snprintf(crumbs[0].label, sizeof crumbs[0].label, "Recently Changed"); snprintf(crumbs[0].path, sizeof crumbs[0].path, "recent:"); n_crumbs = 1; return; }
	const char *home = g_get_home_dir();
	size_t hl = strlen(home);
	const char *rest;
	int dr = drive_of(cwd); size_t dl = dr >= 0 ? strlen(drives[dr].mount) : 0;   /* a drive other than / holds it: Computer > Removable Disk (sda1) > ... */
	if (dr >= 0 && !(dl < hl && !strncmp(cwd, home, hl) && (cwd[hl] == 0 || cwd[hl] == '/'))) {
		snprintf(crumbs[0].label, sizeof crumbs[0].label, "Computer"); snprintf(crumbs[0].path, sizeof crumbs[0].path, "computer:");
		snprintf(crumbs[1].label, sizeof crumbs[1].label, "%s", drives[dr].name); snprintf(crumbs[1].path, sizeof crumbs[1].path, "%s", drives[dr].mount);
		n_crumbs = 2; char acc[PATH_MAX]; snprintf(acc, sizeof acc, "%s", drives[dr].mount); rest = cwd + dl;
		while (*rest == '/' && n_crumbs < 64) {
			rest++; size_t l = strcspn(rest, "/"); if (!l) break;
			snprintf(crumbs[n_crumbs].label, sizeof crumbs[n_crumbs].label, "%.*s", (int)l, rest);
			size_t al = strlen(acc); snprintf(acc + al, sizeof acc - al, "/%.*s", (int)l, rest);
			snprintf(crumbs[n_crumbs].path, sizeof crumbs[n_crumbs].path, "%s", acc); n_crumbs++; rest += l;
		}
		return;
	}
	if (!strncmp(cwd, home, hl) && (cwd[hl] == 0 || cwd[hl] == '/')) {
		snprintf(crumbs[0].label, sizeof crumbs[0].label, "%s", user_title()); snprintf(crumbs[0].path, sizeof crumbs[0].path, "%s", home);
		rest = cwd + hl;
	} else {
		snprintf(crumbs[0].label, sizeof crumbs[0].label, "Computer"); snprintf(crumbs[0].path, sizeof crumbs[0].path, "/");
		rest = cwd;
	}
	n_crumbs = 1;
	char acc[PATH_MAX]; snprintf(acc, sizeof acc, "%s", crumbs[0].path);
	if (!strcmp(acc, "/")) acc[0] = 0;
	while (*rest == '/' && n_crumbs < 64) {
		rest++;
		const char *e = strchr(rest, '/');
		size_t l = e ? (size_t)(e - rest) : strlen(rest);
		if (!l) break;
		snprintf(crumbs[n_crumbs].label, sizeof crumbs[n_crumbs].label, "%.*s", (int)l, rest);
		size_t al = strlen(acc);
		snprintf(acc + al, sizeof acc - al, "/%.*s", (int)l, rest);
		snprintf(crumbs[n_crumbs].path, sizeof crumbs[n_crumbs].path, "%s", acc);
		n_crumbs++;
		rest += l;
	}
}

/* The text field being edited (File name, address, search, a dialog's box): one at a time, as there is one keyboard focus.
 * A caret and a selection (anchor..caret), as a Windows edit box: arrows, Shift to select, Home/End, Ctrl+A/C/X/V,
 * typing replaces the selection, a click places the caret. A field that is not this one shows its text and a caret at the end. */
static struct { const char *buf; size_t caret, anchor; double scroll; struct rect box; } TF;
static void tf_sync(const char *buf) {
	size_t n = strlen(buf);
	if (TF.buf != buf) { TF.buf = buf; TF.caret = TF.anchor = n; TF.scroll = 0; }
	if (TF.caret > n) TF.caret = n;
	if (TF.anchor > n) TF.anchor = n;
}
static void tf_set(const char *buf, size_t anchor, size_t caret) { TF.buf = buf; TF.anchor = anchor; TF.caret = caret; TF.scroll = 0; tf_sync(buf); }
static void tf_select_base(const char *buf) {                  /* Save: the name is selected, the extension is not (Vista) */
	const char *dot = strrchr(buf, '.');
	tf_set(buf, 0, dot && dot != buf ? (size_t)(dot - buf) : strlen(buf));
}
static int tf_width(const char *buf, size_t n) {
	char t[1024]; if (n >= sizeof t) n = sizeof t - 1;
	memcpy(t, buf, n); t[n] = 0;
	return n ? ui_text_width(ui_font, t) : 0;
}
static size_t tf_index_at(const char *buf, double x) {        /* the character boundary nearest to x (field coordinates) */
	size_t n = strlen(buf), best = 0; double bd = 1e9;
	for (size_t i = 0; i <= n; i++) {
		if (i < n && (buf[i] & 0xC0) == 0x80) continue;
		double d = fabs(tf_width(buf, i) - x);
		if (d < bd) { bd = d; best = i; }
	}
	return best;
}
static void edit_text(cairo_t *cr, struct rect box, const char *text, bool active, double alpha) {
	(void)alpha;
	if (!active) { ui_text(cr, ui_font, text, box.x + 6, box.y + 3, box.w - 12, 0, 0, 0, 0, 1, false); return; }
	tf_sync(text);
	TF.box = box;
	double inner = box.w - 12;
	int cx = tf_width(text, TF.caret);
	if (cx - TF.scroll > inner - 1) TF.scroll = cx - inner + 1;     /* keep the caret in view */
	if (cx - TF.scroll < 0) TF.scroll = cx;
	if (TF.scroll < 0) TF.scroll = 0;
	cairo_save(cr);
	cairo_rectangle(cr, box.x + 4, box.y + 1, box.w - 8, box.h - 2); cairo_clip(cr);
	double x0 = box.x + 6 - TF.scroll;
	size_t a = TF.anchor < TF.caret ? TF.anchor : TF.caret, b = TF.anchor < TF.caret ? TF.caret : TF.anchor;
	ui_text(cr, ui_font, text, x0, box.y + 3, 4000, 0, 0, 0, 0, 1, false);
	if (a != b) {                                                    /* the selection: white on the highlight colour */
		int xa = tf_width(text, a), xb = tf_width(text, b);
		cairo_set_source_rgb(cr, 0.20, 0.60, 1.0); cairo_rectangle(cr, x0 + xa, box.y + 3, xb - xa, 16); cairo_fill(cr);
		cairo_save(cr); cairo_rectangle(cr, x0 + xa, box.y + 3, xb - xa, 16); cairo_clip(cr);
		ui_text(cr, ui_font, text, x0, box.y + 3, 4000, 0, 1, 1, 1, 1, false);
		cairo_restore(cr);
	}
	cairo_set_source_rgb(cr, ui_dark() ? 0.9 : 0, ui_dark() ? 0.9 : 0, ui_dark() ? 0.9 : 0); cairo_rectangle(cr, x0 + cx, box.y + 4, 1, 14); cairo_fill(cr);
	cairo_restore(cr);
}
static void tf_click(const char *buf, double x, bool shift) {   /* a click in the field being edited: place the caret */
	tf_sync(buf);
	if (TF.box.w <= 0) return;
	TF.caret = tf_index_at(buf, x - (TF.box.x + 6) + TF.scroll);
	if (!shift) TF.anchor = TF.caret;
}


/* build 4074's header (lhx): the frame's colour shows through (the caption grows down, as in the VM), the style's round Back /
 * Forward, the name of what is shown in bold white and the path under it (each part a link), the lens (the search box opens
 * beside it) and the Favorites star (the Favorite Links pane) */
static void lh_state_pic(cairo_t *cr, const char *part, int state, double x, double y) {
	int m[4], n; cairo_surface_t *s = ui_vstyle_part(part, m, &n);
	if (!s) return;
	int fh = cairo_image_surface_get_height(s) / (n > 0 ? n : 1); if (state >= n) state = n - 1;
	cairo_save(cr); cairo_rectangle(cr, x, y, cairo_image_surface_get_width(s), fh); cairo_clip(cr);
	cairo_set_source_surface(cr, s, x, y - state * fh); cairo_paint(cr); cairo_restore(cr);
}
static struct rect r_filter, r_lens;                                     /* 4074's "Filter by" box in the left pane, and the header's lens */
static void draw_top_lh(cairo_t *cr) {
	const int W = G.w;
	cairo_save(cr); cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_rectangle(cr, 0, 0, W, TOP_H); cairo_fill(cr); cairo_restore(cr);
	double tc[3] = { 1, 1, 1 }; ui_vstyle_color("captiontext", tc);   /* the style's caption text: white on Slate, navy on Jade */
	bool darktext = tc[0] + tc[1] + tc[2] < 1.5;
	if (darktext) cairo_set_source_rgb(cr, 160 / 255.0, 166 / 255.0, 178 / 255.0); else cairo_set_source_rgb(cr, 33 / 255.0, 36 / 255.0, 36 / 255.0);
	cairo_rectangle(cr, 0, TOP_H - 1, W, 1); cairo_fill(cr);           /* the line under it */
	r_addr = r_refresh = r_recent = r_addr_drop = (struct rect){ 0, 0, 0, 0 };
	memset(crumb_arrow, 0, sizeof crumb_arrow);
	for (int i = 0; i < 2; i++) {                                       /* states: disabled, normal, hot, pressed */
		const char *part = i ? "explorer/forward" : "explorer/back";
		int m[4], n; cairo_surface_t *s = ui_vstyle_part(part, m, &n); if (!s) continue;
		double bx = i ? 42 : 4, by = 1, bw = cairo_image_surface_get_width(s), bh = cairo_image_surface_get_height(s) / (n > 0 ? n : 1);
		bool can = i ? can_fwd() : can_back(), hot = can && inr((struct rect){ bx, by, bw, bh }, px, py);
		(i ? &r_fwd : &r_back)[0] = (struct rect){ bx, by, bw, bh };
		lh_state_pic(cr, part, !can ? 0 : (hot && mouse_down) ? 3 : hot ? 2 : 1, bx, by);
	}
	build_crumbs();
	const char *title = header_title();
	ui_text(cr, "Tahoma Bold 14", title, 86, 4, W - 220, 0, tc[0], tc[1], tc[2], 1, false);
	if (focus == F_ADDR) {                                              /* typing an address: a box where the path was */
		r_addr = (struct rect){ 84, 27, W - 250, 20 };
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 84, 27, W - 250, 20); cairo_fill(cr);
		edit_text(cr, r_addr, addr, true, 1);
	} else {                                                            /* the path, each part a link */
		double tx = 86;
		for (int i = 0; i < n_crumbs; i++) crumbs[i].r = (struct rect){ 0, 0, 0, 0 };
		for (int i = 0; i < n_crumbs && tx < W - 200; i++) {
			int tw = ui_text_width("Tahoma 8", crumbs[i].label);
			crumbs[i].r = (struct rect){ tx - 2, 28, tw + 4, 16 };
			bool h = inr(crumbs[i].r, px, py);
			ui_text(cr, h ? "Tahoma Bold 8" : "Tahoma 8", crumbs[i].label, tx, 29, tw + 20, 0, tc[0], tc[1], tc[2], 1, false);
			tx += tw + 6;
			if (i < n_crumbs - 1) { cairo_set_source_rgb(cr, tc[0], tc[1], tc[2]); cairo_move_to(cr, tx, 33); cairo_line_to(cr, tx + 3, 36); cairo_line_to(cr, tx, 39); cairo_close_path(cr); cairo_fill(cr); tx += 9; }
		}
	}
	/* the Favorites star at the right edge, the lens left of it */
	{ int m[4], n; cairo_surface_t *s = ui_vstyle_part("explorer/favorites", m, &n);
	  double sw = s ? cairo_image_surface_get_width(s) : 0, sx = W - sw - 4;
	  r_lhstar = (struct rect){ sx, 1, sw, 49 };
	  bool hot = inr(r_lhstar, px, py);
	  lh_state_pic(cr, "explorer/favorites", (hot && mouse_down) ? 2 : hot ? 1 : 0, sx, 1);
	  double lx = sx - 34, ly = 12;                                     /* the lens: silver, as the VM's */
	  bool sopen = focus == F_SEARCH || search[0];
	  struct rect lr = { lx - 4, 4, 30, 40 };
	  bool lh = inr(lr, px, py);
	  if (ui_scheme() == UI_SCHEME_AERO && ui_vstyle_color("lhglass.on", (double[3]){ 0 })) {      /* with 4074's compositor: a steel magnifier, a thin light line before it */
		double mx = lx + 11, my = ly + 7, k = lh ? 1.12 : 1; cairo_save(cr);
		cairo_pattern_t *g = cairo_pattern_create_linear(0, 2, 0, TOP_H - 4); cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0); cairo_pattern_add_color_stop_rgba(g, 0.5, 1, 1, 1, 0.85); cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0);
		cairo_set_source(cr, g); cairo_rectangle(cr, lx - 17, 2, 1, TOP_H - 6); cairo_fill(cr); cairo_pattern_destroy(g);
		static const double w[3] = { 5.4, 3.4, 1.3 }, c[3] = { 0.22, 0.62, 0.92 };
		cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
		for (int i = 0; i < 3; i++) { double v = fmin(c[i] * k, 1); cairo_set_line_width(cr, w[i]); cairo_set_source_rgb(cr, v, v, v); cairo_move_to(cr, mx - 7 - (i == 2 ? 0.5 : 0), my + 8); cairo_line_to(cr, mx - 14 - (i == 2 ? 0.5 : 0), my + 17); cairo_stroke(cr); }
		cairo_new_path(cr); cairo_arc(cr, mx, my, 8.5, 0, 2 * M_PI); g = cairo_pattern_create_linear(0, my - 8, 0, my + 8);
		cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.55); cairo_pattern_add_color_stop_rgba(g, 0.45, 1, 1, 1, 0.38); cairo_pattern_add_color_stop_rgba(g, 0.46, 1, 1, 1, 0.12); cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0.45);
		cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
		static const double rw[3] = { 4, 2.4, 0.9 };
		for (int i = 0; i < 3; i++) { double v = fmin((i == 1 ? 0.60 : c[i]) * k, 1); cairo_set_line_width(cr, rw[i]); cairo_set_source_rgb(cr, v, v, v); cairo_new_path(cr); cairo_arc(cr, mx, my, 9, 0, 2 * M_PI); cairo_stroke(cr); }
		cairo_restore(cr);
	  } else {
	  cairo_set_line_width(cr, 2.4);
	  if (darktext) cairo_set_source_rgb(cr, tc[0] * (lh ? 0.6 : 1) + (lh ? 0 : 0.25), tc[1] * (lh ? 0.6 : 1) + (lh ? 0 : 0.25), tc[2] * (lh ? 0.6 : 1) + (lh ? 0 : 0.3));
	  else cairo_set_source_rgb(cr, lh ? 1 : 0.86, lh ? 1 : 0.87, lh ? 1 : 0.88);
	  cairo_new_path(cr); cairo_arc(cr, lx + 12, ly + 9, 7, 0, 2 * M_PI); cairo_stroke(cr);
	  cairo_set_line_width(cr, 3.6); cairo_move_to(cr, lx + 6.5, ly + 14.5); cairo_line_to(cr, lx + 1, ly + 20); cairo_stroke(cr);
	  }
	  r_lens = lr;
	  if (r_filter.w > 0) r_search = r_filter;                             /* the pane has the box: the lens goes to it */
	  else if (sopen) {
		r_search = (struct rect){ lx - 214, 15, 206, 22 };
		set_page(cr); cairo_rectangle(cr, r_search.x, r_search.y, r_search.w, r_search.h); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.44, 0.44, 0.44); cairo_set_line_width(cr, 1); cairo_rectangle(cr, r_search.x + 0.5, r_search.y + 0.5, r_search.w - 1, r_search.h - 1); cairo_stroke(cr);
		edit_text(cr, (struct rect){ r_search.x + 2, r_search.y, r_search.w - 4, 22 }, search, focus == F_SEARCH, 1);
	  } else r_search = lr;                                             /* a click on the lens starts a search */
	}
}

/* build 4029's header (plx, plexhdr.h): Back / Forward, the name, the path (each part a link), the star */
static void draw_top_plex(cairo_t *cr) {
	const int W = G.w;
	plex_blue(cr, 0, 0, W, TOP_H, TOP_H);
	r_addr = r_refresh = r_recent = r_addr_drop = (struct rect){ 0, 0, 0, 0 };
	memset(crumb_arrow, 0, sizeof crumb_arrow);
	plex_grip(cr, 4);
	for (int i = 0; i < 2; i++) {
		struct rect r = plex_btn(i); bool can = i ? can_fwd() : can_back(), hot = can && inr(r, px, py);
		(i ? &r_fwd : &r_back)[0] = r;
		plex_travel(cr, i, !can ? 0 : (hot && mouse_down) ? 3 : hot ? 2 : 1);
	}
	build_crumbs();
	const char *title = header_title();
	double right = W - 50;
	ui_text(cr, "Arial 16", title, PLEX_TX, 2, right - PLEX_TX, 0, 1, 1, 1, 1, false);
	if (focus == F_ADDR) {                                              /* typing an address: a box where the path was */
		r_addr = (struct rect){ PLEX_TX, 31, right - PLEX_TX - 8, 20 };
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, r_addr.x, r_addr.y, r_addr.w, r_addr.h); cairo_fill(cr);
		edit_text(cr, r_addr, addr, true, 1);
	} else {
		double tx = PLEX_TX + 20;
		for (int i = 0; i < n_crumbs; i++) crumbs[i].r = (struct rect){ 0, 0, 0, 0 };
		for (int i = 0; i < n_crumbs && tx < right - 30; i++) {
			int tw = ui_text_width("Tahoma 8", crumbs[i].label);
			crumbs[i].r = (struct rect){ tx - 6, 31, tw + 12, 19 };
			if (inr(crumbs[i].r, px, py)) { cairo_set_source_rgba(cr, 1, 1, 1, 0.2); cairo_rectangle(cr, crumbs[i].r.x, crumbs[i].r.y, crumbs[i].r.w, crumbs[i].r.h); cairo_fill(cr); }
			ui_text(cr, "Tahoma 8", crumbs[i].label, tx, 34, fmin(tw + 20, right - tx), 0, 1, 1, 1, 1, false);
			tx += tw + 16;
			if (i < n_crumbs - 1) { cairo_set_source_rgb(cr, 172 / 255.0, 200 / 255.0, 240 / 255.0); cairo_rectangle(cr, tx, 36, 2, 5); cairo_fill(cr); }   /* the build's small mark between the parts */
			tx += 18;
		}
	}
	plex_grip(cr, W - 46);
	r_lhstar = (struct rect){ W - 40, 6, 36, 44 };
	plex_star(cr, W - 22, 28, inr(r_lhstar, px, py));
}

static void draw_top_48(cairo_t *cr); static void draw_cmdbar_48(cairo_t *cr); static void band48(cairo_t *cr, double x, double y, double w, double h);      /* lh5048.c */
static void draw_top(cairo_t *cr) {
	top_drawn = true;
	if (plx) { draw_top_plex(cr); return; }
	if (m48) { draw_top_48(cr); return; }
	if (lhx) { draw_top_lh(cr); return; }
	r_lhstar = (struct rect){ 0, 0, 0, 0 };
	const int W = G.w;
	bool xc = ui_classic();
	if (xc) {                                                           /* classic: face, an etched line at the top and under the row */
		ui_set_face(cr); cairo_rectangle(cr, 0, 0, W, TOP_H); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, 0, 0, W, 1); cairo_rectangle(cr, 0, TOP_H - 2, W, 1); cairo_fill(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, 1, W, 1); cairo_rectangle(cr, 0, TOP_H - 1, W, 1); cairo_fill(cr);
	} else {
	cairo_save(cr);                                                     /* the address row is glass: the frame shows through */
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_rectangle(cr, 0, 0, W, TOP_H); cairo_fill(cr);
	cairo_restore(cr);
	}
	for (int i = 0; i < 2; i++) { /* back / forward: the real Vista buttons, four stacked states */
		static cairo_surface_t *nav[2];                              /* read once, not at every redraw */
		if (!nav[i]) { char ip[700]; snprintf(ip, sizeof ip, "%s/personalize/%s.png", ui_assets_dir(), i ? "nav_fwd" : "nav_back"); nav[i] = cairo_image_surface_create_from_png(ip); }
		cairo_surface_t *im = nav[i];
		if (cairo_surface_status(im) == CAIRO_STATUS_SUCCESS) {
			int fh = cairo_image_surface_get_height(im) / 4, fw = cairo_image_surface_get_width(im);
			double bx = 2 + i * 27, by = 1;
			bool can = i ? can_fwd() : can_back(), hot = can && inr((struct rect){ bx, by, fw, fh }, px, py);
			int st = !can ? 3 : (hot && mouse_down) ? 2 : hot ? 1 : 0;
			(i ? &r_fwd : &r_back)[0] = (struct rect){ bx, by, fw, fh };
			cairo_save(cr); cairo_rectangle(cr, bx, by, fw, fh); cairo_clip(cr);
			if (xc) {                                                   /* classic: the same buttons in grey */
				cairo_push_group(cr); cairo_set_source_surface(cr, im, bx, by - st * fh); cairo_paint(cr); cairo_pattern_t *g = cairo_pop_group(cr);
				cairo_push_group(cr); cairo_set_source(cr, g); cairo_paint(cr);
				cairo_set_operator(cr, CAIRO_OPERATOR_HSL_SATURATION); cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_mask(cr, g);
				cairo_pop_group_to_source(cr); cairo_paint(cr); cairo_pattern_destroy(g);
			} else {
			cairo_set_source_surface(cr, im, bx, by - st * fh); cairo_paint(cr);
			}
			cairo_restore(cr);
		}
	}
	if (ui_dark()) cairo_set_source_rgba(cr, 0.9, 0.9, 0.9, 0.85); else cairo_set_source_rgba(cr, 0.1, 0.1, 0.1, 0.85);   /* the history drop-down arrow */
	cairo_move_to(cr, 60, 14); cairo_line_to(cr, 66, 14); cairo_line_to(cr, 63, 18); cairo_close_path(cr); cairo_fill(cr);

	double bx = 72, bw = W - 72 - 274;
	r_addr = (struct rect){ bx, 4, bw, 22 };
	memset(crumb_arrow, 0, sizeof crumb_arrow);                         /* set again below, unless the address is being edited */
	if (xc) {                                                           /* classic: a thin sunken box, face (white while typing) */
		if (focus == F_ADDR) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, bx, 4, bw + 1, 22); cairo_fill(cr); }
		ui_classic_edge(cr, bx, 4, bw + 1, 22, 2, false);
	} else {
	rrect(cr, bx + 0.5, 4.5, bw, 21, 2);
	if (ui_dark()) cairo_set_source_rgba(cr, 0.07, 0.07, 0.08, focus == F_ADDR ? 0.96 : 0.80); else cairo_set_source_rgba(cr, 0.93, 0.97, 1, focus == F_ADDR ? 0.98 : 0.82); cairo_fill_preserve(cr);
	if (ui_dark()) cairo_set_source_rgba(cr, 0.45, 0.62, 0.85, 0.65); else cairo_set_source_rgba(cr, 0.15, 0.25, 0.38, 0.75); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	draw_icon(cr, getenv("WAYHORN_ROOT") ? "shield" : games_mode ? "trophy" : cp_mode ? "controlpanel" : welcome_mode ? "welcomei" : system_mode ? "computer" : computer ? "computer" : recent ? "recent" : !strcmp(cwd, "/") ? "computer" : folder_icon_for(cwd), 16, bx + 6, 7);
	if (focus == F_ADDR) {
		if (addr_sel) { int tw = ui_text_width(ui_font, addr); cairo_set_source_rgba(cr, 0.20, 0.45, 0.80, 0.9); cairo_rectangle(cr, bx + 30, 7, fmin(tw + 2, bw - 52), 16); cairo_fill(cr); }
		if (addr_sel) ui_text(cr, ui_font, addr, bx + 30, 7, bw - 52, 0, 1, 1, 1, 1, false);
		else edit_text(cr, (struct rect){ bx + 24, 4, bw - 40, 22 }, addr, true, 1);
	}
	else {
		build_crumbs();
		double avail = bw - 24 - 22, total = 0;
		for (int i = 0; i < n_crumbs; i++) total += ui_text_width(ui_font, crumbs[i].label) + 22;
		int first = 0;
		while (first < n_crumbs - 1 && total > avail) { total -= ui_text_width(ui_font, crumbs[first].label) + 22; first++; }
		double tx = bx + 27;
		if (first) { ui_text(cr, ui_font, "\xc2\xab", tx, 8, 14, 0, 0, 0, 0, 1, false); tx += 16; }
		for (int i = 0; i < n_crumbs; i++) { crumbs[i].r = (struct rect){ 0, 0, 0, 0 }; crumb_arrow[i] = (struct rect){ 0, 0, 0, 0 }; }
		for (int i = first; i < n_crumbs; i++) {
			int tw = ui_text_width(ui_font, crumbs[i].label);
			crumb_arrow[i] = (struct rect){ tx - 2, 5, 12, 20 };                 /* Vista puts the arrow BEFORE a crumb: it lists what is inside the crumb to its left */
			if (inr(crumb_arrow[i], px, py)) { rrect(cr, tx - 1.5, 5.5, 11, 19, 2); cairo_set_source_rgba(cr, 1, 1, 1, 0.55); cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 0.4, 0.55, 0.75, 0.8); cairo_stroke(cr); }
			if (ui_dark()) cairo_set_source_rgb(cr, 0.85, 0.85, 0.85); else cairo_set_source_rgb(cr, 0.1, 0.1, 0.1);
			cairo_move_to(cr, tx + 2, 11); cairo_line_to(cr, tx + 6, 15); cairo_line_to(cr, tx + 2, 19); cairo_fill(cr);
			tx += 12;
			crumbs[i].r = (struct rect){ tx - 3, 5, tw + 8, 20 };
			if (inr(crumbs[i].r, px, py)) { rrect(cr, tx - 3.5, 5.5, tw + 8, 19, 2); cairo_set_source_rgba(cr, 1, 1, 1, 0.55); cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 0.4, 0.55, 0.75, 0.8); cairo_stroke(cr); }
			ui_text(cr, ui_font, crumbs[i].label, tx, 8, tw + 4, 0, 0, 0, 0, 1, false);
			tx += tw + 10;
		}
	}
	r_addr_drop = (struct rect){ bx + bw - 17, 5, 16, 20 };
	r_recent = (struct rect){ 56, 5, 14, 20 };
	if (ui_dark()) cairo_set_source_rgb(cr, 0.85, 0.85, 0.85); else cairo_set_source_rgb(cr, 0.1, 0.1, 0.1);                           /* the drop-down at the right end of the box */
	cairo_move_to(cr, bx + bw - 13, 13); cairo_line_to(cr, bx + bw - 7, 13); cairo_line_to(cr, bx + bw - 10, 17); cairo_close_path(cr); cairo_fill(cr);
	r_refresh = (struct rect){ bx + bw + 6, 4, 21, 22 };
	if (xc) { if (inr(r_refresh, px, py)) ui_classic_edge(cr, bx + bw + 6, 4, 21, 22, mouse_down ? 1 : 0, true); }
	else {
	rrect(cr, bx + bw + 6.5, 4.5, 20, 21, 2);
	cairo_set_source_rgba(cr, inr(r_refresh, px, py) ? 0.93 : 0.85, inr(r_refresh, px, py) ? 0.96 : 0.9, 0.98, 0.9); cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.25, 0.35, 0.5, 0.9); cairo_stroke(cr);
	}
	draw_icon(cr, "refresh_glyph", 0, bx + bw + 8, 7);                /* Vista's two blue arrows, cut from the real button */

	double sx = W - 239;
	r_search = (struct rect){ sx, 4, 237, 22 };
	if (xc) ui_classic_field(cr, sx, 4, 238, 22, true);                 /* classic: the white sunken field */
	else {
	rrect(cr, sx + 0.5, 4.5, 237, 21, 2);
	if (ui_dark()) cairo_set_source_rgba(cr, 0.07, 0.07, 0.08, focus == F_SEARCH ? 0.96 : 0.80); else cairo_set_source_rgba(cr, 0.93, 0.97, 1, focus == F_SEARCH ? 0.98 : 0.78); cairo_fill_preserve(cr);
	if (ui_dark()) cairo_set_source_rgba(cr, 0.45, 0.62, 0.85, 0.65); else cairo_set_source_rgba(cr, 0.15, 0.25, 0.38, 0.75); cairo_stroke(cr);
	}
	if (search[0] || focus == F_SEARCH) edit_text(cr, (struct rect){ sx + 2, 4, 200, 22 }, search, focus == F_SEARCH, 1);
	else ui_text(cr, ui_font, "Search", sx + 8, 8, 160, 0, 0.5, 0.5, 0.5, 1, false);
	if (ui_dark()) cairo_set_source_rgb(cr, 0.62, 0.76, 0.95); else cairo_set_source_rgb(cr, 0.2, 0.35, 0.65);
	cairo_set_line_width(cr, 1.6);                                          /* the magnifier */
	cairo_new_path(cr); cairo_arc(cr, sx + 222, 13, 4, 0, 2 * M_PI); cairo_stroke(cr);
	cairo_move_to(cr, sx + 225, 16); cairo_line_to(cr, sx + 229, 20); cairo_stroke(cr);
}

enum { A_NONE, A_OPEN, A_CUT, A_COPY, A_PASTE, A_UNDO, A_SELALL, A_DELETE, A_RENAME, A_PROPS, A_REFRESH, A_NEWFOLDER, A_NEWSHORT, A_NEWTXT, A_NEWRTF,
	A_DM_EXIT, A_DM_HELP, A_DM_ABOUT, A_DM_UPDATE, A_DM_DISABLE, A_DM_SCAN, A_DM_PROPS, A_SORT_NAME, A_SORT_DATE, A_SORT_TYPE, A_SORT_SIZE, A_ASC, A_DESC, A_HIDDEN, A_NAVPANE, A_DETPANE, A_PREVPANE, A_SLIDE, A_EMPTYBIN, A_RESTORE, A_RESTORE_ALL, A_ADDPRINTER, A_CGROUP0, A_CGROUP1, A_CGROUP2, A_CGROUP3, A_CSORT0, A_CSORT1, A_CSORT2, A_CSORT3, A_PREVIEW, A_EDIT, A_PRINT, A_EMAIL, A_ROT_CW, A_ROT_CCW, A_SETWALL, A_SEND0, A_SEND1, A_SEND2, A_SEND3, A_SEND4, A_SEND5, A_SEND6, A_SEND7, A_DRV_OPEN, A_DRV_EJECT, A_DRV_COPY, A_DRV_PROPS, A_SYSPROPS, A_UNINSTALL, A_MAPDRIVE, A_COL0, A_COL1, A_COL2, A_COL3, A_COL4, A_COL5, A_BURN, A_BURN_SEL, A_BURN_DEL, A_DRV_AUTOPLAY, A_OPENWITH_CHOOSE, A_CLOSE, A_SHORTCUT, A_TERMINAL, A_ASROOT, A_FITCOL, A_FITALL, A_VIEW0, A_VIEW1, A_VIEW2, A_VIEW3, A_VIEW4, A_VIEW5, A_VIEW6, A_GROUP0, A_GROUP1, A_GROUP2, A_GROUP3, A_GROUP4, A_GM_PLAY, A_GM_TILES, A_GM_DETAILS, A_GM_CTRL, A_GM_FOLDEROPTS, A_GM_HIST, A_GM_CLEAR, A_GM_ONLY, A_MM_REFRESH, A_MM_DISCONNECT, A_MM_ADD, A_MM_EXPORT, A_MM_RENAME, A_MM_PLACE0, A_MM_PLACE1, A_MM_PLACE2, A_MM_REDUMP, A_MM_DELETE, A_EXTRACT_ALL, A_PRN_QUEUE, A_PRN_DEFAULT, A_PRN_PREFS, A_PRN_PAUSE, A_PRN_DELETE, A_PRN_PROPS, A_PRN_SHARE, A_PRN_REFRESH, A_ADDR_COPY, A_ADDR_TEXT, A_ADDR_EDIT, A_ADDR_DELHIST, A_OPENWITH0 };
static void do_action(int act);
static void ask_extract(const char *file);
static void draw_games(cairo_t *cr);
/* ---- the Slide Show: the pictures of this folder, full window, one every few seconds ---- */
static bool slide; static int slide_i; static long slide_next; static GPtrArray *slide_files; static cairo_surface_t *slide_img; static int slide_img_i = -1;
static struct rect r_ctx[6]; static int ctx_act[6]; static int n_ctx;
static int image_count(void) { int n = 0; for (int i = 0; i < n_vis; i++) if (!ents[vis[i]].dir && !strcmp(ents[vis[i]].icon, "image")) n++; return n; }
static void slide_load(void) {
	if (slide_img) { cairo_surface_destroy(slide_img); slide_img = NULL; }
	slide_img_i = slide_i;
	if (!slide_files || !slide_files->len) return;
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_size(g_ptr_array_index(slide_files, slide_i), G.w, G.h, NULL);
	if (!pb) return;
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), ch = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	const guchar *src = gdk_pixbuf_get_pixels(pb);
	slide_img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	unsigned char *dst = cairo_image_surface_get_data(slide_img); int ds = cairo_image_surface_get_stride(slide_img);
	cairo_surface_flush(slide_img);
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		const guchar *q = src + y * rs + x * ch; unsigned a = ch == 4 ? q[3] : 255;
		uint32_t *o = (uint32_t *)(dst + y * ds) + x;
		*o = (a << 24) | ((q[0] * a / 255) << 16) | ((q[1] * a / 255) << 8) | (q[2] * a / 255);
	}
	cairo_surface_mark_dirty(slide_img); g_object_unref(pb);
}
static void slide_start(void) {
	if (slide_files) g_ptr_array_free(slide_files, TRUE);
	slide_files = g_ptr_array_new_with_free_func(g_free);
	int sel0 = -1;
	for (int i = 0; i < n_vis; i++) {
		struct entry *e = &ents[vis[i]];
		if (e->dir || strcmp(e->icon, "image")) continue;
		if (e->sel && sel0 < 0) sel0 = slide_files->len;
		g_ptr_array_add(slide_files, g_strdup(e->path));
	}
	if (!slide_files->len) return;
	slide = true; slide_i = sel0 > 0 ? sel0 : 0; slide_next = now_ms() + 4000; slide_load();
}
static void slide_step(int d) {
	if (!slide_files || !slide_files->len) return;
	slide_i = (slide_i + d + (int)slide_files->len) % (int)slide_files->len; slide_next = now_ms() + 4000; slide_load();
}
static void draw_slide(cairo_t *cr) {
	if (!slide) return;
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr);
	if (slide_img) {
		double w = cairo_image_surface_get_width(slide_img), h = cairo_image_surface_get_height(slide_img);
		cairo_set_source_surface(cr, slide_img, (G.w - w) / 2, (G.h - h) / 2); cairo_paint(cr);
	}
	char b[160]; char *bn = g_path_get_basename(g_ptr_array_index(slide_files, slide_i));
	snprintf(b, sizeof b, "%s   (%d of %d)   Esc to exit, arrows to move", bn, slide_i + 1, (int)slide_files->len); g_free(bn);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.55); cairo_rectangle(cr, 0, G.h - 26, G.w, 26); cairo_fill(cr);
	ui_text(cr, ui_font, b, 12, G.h - 21, G.w - 24, 0, 1, 1, 1, 1, false);
}

static struct entry *only_selected_fwd(void);
static bool try_launch(const char *const *cmds) {
	for (int i = 0; cmds[i]; i++) {
		char **argv = NULL; if (!g_shell_parse_argv(cmds[i], NULL, &argv, NULL)) continue;
		char *exe = g_find_program_in_path(argv[0]);
		if (exe) { g_free(exe); if (fork() == 0) { setsid(); execvp(argv[0], argv); _exit(127); } g_strfreev(argv); return true; }
		g_strfreev(argv);
	}
	return false;
}
static const char *const sysprops_cmds[] = { "gnome-control-center about", "kcmshell6 kcm_about-distro", "systemsettings kcm_about-distro", NULL };
static const char *const uninstall_cmds[] = { "gnome-software", "pamac-manager", "plasma-discover", NULL };
static const char *const mapdrive_cmds[] = { "nautilus -c smb:///", "xdg-open smb:///", NULL };
static bool cmd_exists(const char *const *cmds) { for (int i = 0; cmds[i]; i++) { char **a = NULL; if (g_shell_parse_argv(cmds[i], NULL, &a, NULL)) { char *e = g_find_program_in_path(a[0]); g_strfreev(a); if (e) { g_free(e); return true; } } } return false; }

/* the command bar's text and hover: white with a shadow on Vista's teal glass; black, and a thin raised box, in the classic schemes */
/* a Vista theme with a light toolbar or details pane says so: its text is dark there */
/* a Vista theme may have a toolbar and details pane for each kind of folder (tools/vista-theme.py): the name of this one's, else the plain one */
static const char *theme_kind(const char *part) {
	static char nm[2][64]; static int turn; const char *k = NULL;
	if (!(games_mode || computer || cp_mode || system_mode || welcome_mode || printers || recent || in_trash())) {
		static const struct { GUserDirectory d; const char *k; } u[] = { { G_USER_DIRECTORY_MUSIC, "music" }, { G_USER_DIRECTORY_PICTURES, "picture" }, { G_USER_DIRECTORY_VIDEOS, "picture" }, { G_USER_DIRECTORY_DOCUMENTS, "document" } };
		for (size_t i = 0; i < sizeof u / sizeof *u && !k; i++) {
			const char *d = g_get_user_special_dir(u[i].d); size_t n = d ? strlen(d) : 0;
			if (n && strcmp(d, g_get_home_dir()) && !strncmp(cwd, d, n) && (!cwd[n] || cwd[n] == '/')) k = u[i].k;
		}
	}
	if (!k) return part;
	char *o = nm[turn ^= 1], pic[64]; snprintf(o, 64, "%s_%s", part, k);
	if (!strncmp(part, "glass.", 6)) { double c[3]; return ui_vstyle_color(o, c) ? o : part; }
	snprintf(pic, sizeof pic, "%s", o); return ui_vstyle_part(pic, NULL, NULL) ? o : part;
}
static bool theme_text_dark(const char *key) {
	double c[3]; key = theme_kind(key);
	return !ui_dark() && !lhx && ui_scheme() == UI_SCHEME_AERO && ui_vstyle_color(key, c) && 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2] < 0.5;
}
static void cb_text(cairo_t *cr, const char *font, const char *t, double x, double y, double w, int align) {
	if (ui_classic() || theme_text_dark("glass.bar_text")) ui_text(cr, font, t, x, y, w, align, 0, 0, 0, 1, false);
	else ui_text(cr, font, t, x, y, w, align, 1, 1, 1, 1, true);
}
static void cb_hover(cairo_t *cr, double x, double y, double w, double h) {
	if (!ui_classic()) { ui_glass_hover(cr, x, y, w, h, 3, 2); return; }
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x, y, w - 1, 1); cairo_rectangle(cr, x, y, 1, h - 1); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, x, y + h - 1, w, 1); cairo_rectangle(cr, x + w - 1, y, 1, h); cairo_fill(cr);
}
static void cb_fg(cairo_t *cr) { if (ui_classic() || theme_text_dark("glass.bar_text")) cairo_set_source_rgb(cr, 0, 0, 0); else cairo_set_source_rgb(cr, 1, 1, 1); }
static void cmdbar_bg(cairo_t *cr) {
	double y = TOP_H, W = G.w;
	if (ui_classic()) { ui_set_face(cr); cairo_rectangle(cr, 0, y, W, 32); cairo_fill(cr); return; }   /* classic: plain face (measured in the VM) */
	if (lhx) {                                                       /* a Longhorn header: its band's colour (Games, Memento) */
		if (plx) { plex_blue(cr, 0, y, W, 31, 31); return; }
		if (m48) { band48(cr, 0, y, W, CB_H); return; }
		cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, W, 0);
		cairo_pattern_add_color_stop_rgb(g, 0, 95 / 255.0, 112 / 255.0, 131 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.45, 132 / 255.0, 150 / 255.0, 174 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 95 / 255.0, 112 / 255.0, 131 / 255.0);
		cairo_set_source(cr, g); cairo_rectangle(cr, 0, y, W, 31); cairo_fill(cr); cairo_pattern_destroy(g); return;
	}
	cairo_surface_t *gb = !crx && !ui_dark() && ui_scheme() == UI_SCHEME_AERO ? ui_vstyle_part(theme_kind("glass/curtain_bar"), NULL, NULL) : NULL;
	if (gb) {                                                        /* a Vista theme's own command bar */
		cairo_save(cr); cairo_rectangle(cr, 0, y, W, 31); cairo_clip(cr); cairo_translate(cr, 0, y); cairo_scale(cr, W / cairo_image_surface_get_width(gb), 31.0 / cairo_image_surface_get_height(gb));
		cairo_set_source_surface(cr, gb, 0, 0); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); cairo_paint(cr); cairo_restore(cr); return;
	}
	if (crx) {                                                       /* Crystal: a blue curtain, lit from below, its folds and a glass line on top */
		double c[3] = { 0.18, 0.44, 0.82 }, h = CB_H; ui_vstyle_color("crystal.band", c);
		cairo_surface_t *cu = ui_vstyle_part(crb ? theme_kind(det_pane ? "glass/curtain" : "glass/curtain_bar") : det_pane ? "crystal/curtain" : "crystal/curtain_bar", NULL, NULL);
		if (cu) {                                                    /* the style's own curtain, as wide as the window */
			cairo_save(cr); cairo_rectangle(cr, 0, y, W, h); cairo_clip(cr); cairo_translate(cr, 0, y); cairo_scale(cr, W / cairo_image_surface_get_width(cu), h / cairo_image_surface_get_height(cu));
			cairo_set_source_surface(cr, cu, 0, 0); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); cairo_paint(cr); cairo_restore(cr);
			return;
		}
		cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
		cairo_pattern_add_color_stop_rgb(g, 0, c[0] * 0.80, c[1] * 0.80, c[2] * 0.92); cairo_pattern_add_color_stop_rgb(g, 1, fmin(1, c[0] * 1.45), fmin(1, c[1] * 1.28), fmin(1, c[2] * 1.12));
		cairo_set_source(cr, g); cairo_rectangle(cr, 0, y, W, h); cairo_fill(cr); cairo_pattern_destroy(g);
		cairo_save(cr); cairo_rectangle(cr, 0, y, W, h); cairo_clip(cr);
		unsigned r = 20071; double x = -20;
		while (x < W) {                                              /* the same folds every time, whatever the width */
			r = r * 1103515245u + 12345u; double fw = 14 + (r >> 16) % 46; r = r * 1103515245u + 12345u; double a = 0.03 + (r >> 16) % 13 / 100.0;
			g = cairo_pattern_create_linear(x, 0, x + fw, 0);
			cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0); cairo_pattern_add_color_stop_rgba(g, 0.75, 1, 1, 1, a); cairo_pattern_add_color_stop_rgba(g, 0.8, 0, 0, 0.2, a * 0.8); cairo_pattern_add_color_stop_rgba(g, 1, 0, 0, 0.2, 0);
			cairo_rectangle(cr, x, y, fw, h); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
			x += fw * 0.7;
		}
		cairo_restore(cr);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.35); cairo_rectangle(cr, 0, y, W, 1); cairo_fill(cr);
		cairo_set_source_rgba(cr, 0, 0, 0.15, 0.55); cairo_rectangle(cr, 0, y + h - 1, W, 1); cairo_fill(cr);
		return;
	}
	/* the bar: the shell's horizontal teal gradient (shellstyle.dll) under a vertical glass sheen. Both were solved from the VM:
	 * each row is base*(1-a) + colour*a, fitted to under 1 level of error */
	{
		static const int sheen[31][4] = { {42,57,72,199}, {254,255,255,175}, {254,255,255,125}, {255,255,255,120}, {251,252,252,118}, {255,255,255,109}, {255,255,254,105}, {250,252,253,102}, {250,251,251,95}, {247,250,251,90}, {245,249,249,84}, {245,248,248,77}, {255,255,255,68}, {255,255,255,62}, {251,252,251,59}, {252,253,252,54}, {0,8,11,29}, {1,12,12,31}, {7,11,11,30}, {25,15,11,28}, {37,36,30,31}, {55,48,45,34}, {77,72,71,38}, {98,96,96,43}, {123,122,122,47}, {143,143,142,51}, {162,173,173,59}, {167,197,193,74}, {158,208,206,97}, {155,218,215,118}, {208,240,238,179} };
		cairo_pattern_t *bg = cairo_pattern_create_linear(0, 0, W, 0);
		bool dk = ui_dark();                        /* dark: the same glass sheen over Media Center's black */
		if (dk) { cairo_pattern_add_color_stop_rgb(bg, 0, 0.02, 0.02, 0.03); cairo_pattern_add_color_stop_rgb(bg, 0.5, 0.07, 0.07, 0.08); cairo_pattern_add_color_stop_rgb(bg, 1, 0.03, 0.05, 0.08); }
		else { cairo_pattern_add_color_stop_rgb(bg, 0, 4 / 255.0, 80 / 255.0, 130 / 255.0); cairo_pattern_add_color_stop_rgb(bg, 0.5, 17 / 255.0, 101 / 255.0, 132 / 255.0); cairo_pattern_add_color_stop_rgb(bg, 1, 29 / 255.0, 121 / 255.0, 134 / 255.0); }
		cairo_set_source(cr, bg); cairo_rectangle(cr, 0, y, W, 31); cairo_fill(cr); cairo_pattern_destroy(bg);
		for (int i = 0; i < 31; i++) {
			cairo_set_source_rgba(cr, sheen[i][0] / 255.0, sheen[i][1] / 255.0, sheen[i][2] / 255.0, sheen[i][3] / 255.0 * (dk ? 0.28 : 1));
			cairo_rectangle(cr, 0, y + i, W, 1); cairo_fill(cr);
		}
		if (dk) cairo_set_source_rgb(cr, 0, 0, 0); else cairo_set_source_rgb(cr, 9 / 255.0, 51 / 255.0, 66 / 255.0); cairo_rectangle(cr, 0, y + 31, W, 1); cairo_fill(cr);      /* the dark line under the bar */
	}
}


/* what the selection can do, as links in the Longhorn bands */
static void lh_ctx_links(cairo_t *cr, double x, double y) {
	n_ctx = 0;
	{ struct entry *one = only_selected_fwd(); const char *cl[4]; int ca[4], nc = 0;
	  if (in_trash()) { cl[nc] = "Empty the Recycle Bin"; ca[nc++] = A_EMPTYBIN; if (n_ents) { cl[nc] = "Restore all items"; ca[nc++] = A_RESTORE_ALL; } }
	  else if (computer) { cl[nc] = "System properties"; ca[nc++] = A_SYSPROPS; if (drive_sel >= 0 && drives[drive_sel].removable) { cl[nc] = "Eject"; ca[nc++] = A_DRV_EJECT; } }
	  else if (bn_view_dev()) { cl[nc] = "Burn to disc"; ca[nc++] = A_BURN; }
	  else if (one && !one->dir && !chooser) { cl[nc] = "Open"; ca[nc++] = A_OPEN; }
	  if (image_count() > 0 && !chooser && !computer) { cl[nc] = "Slide Show"; ca[nc++] = A_SLIDE; }
	  for (int i = 0; i < nc && n_ctx < 6; i++) {
		int tw = ui_text_width("Tahoma 8", cl[i]);
		struct rect rr = { x - 4, y, tw + 8, 18 };
		r_ctx[n_ctx] = rr; ctx_act[n_ctx++] = ca[i];
		bool h = inr(rr, px, py);
		if (h) { cairo_set_source_rgba(cr, 1, 1, 1, 0.22); cairo_rectangle(cr, rr.x, rr.y, rr.w, rr.h); cairo_fill(cr); }
		ui_text(cr, "Tahoma 8", cl[i], x, y + 2, tw + 8, 0, 1, 1, 0.75, 1, false);
		x += tw + 16;
	  } }
}
/* build 4029's band (plx): the menus and the toolbar on blue, then a slate block, lighter downwards, with the links for what is
 * selected and the number of items (VM); an open Folders pane stands beside it */
static void plex_icon(cairo_t *cr, int k, double x, double y) {
	cairo_save(cr); cairo_translate(cr, x, y); cairo_set_line_width(cr, 1);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, 22);
	if (k == 0) {                                                       /* the lens */
		cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND); cairo_set_source_rgb(cr, 0.12, 0.25, 0.70); cairo_set_line_width(cr, 4); cairo_move_to(cr, 8, 14); cairo_line_to(cr, 3, 19); cairo_stroke(cr);
		cairo_arc(cr, 14, 8, 6.5, 0, 2 * M_PI); cairo_set_source_rgb(cr, 0.92, 0.97, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.50, 0.72, 0.95); cairo_set_line_width(cr, 1.5); cairo_stroke(cr);
	} else if (k == 1) {                                                /* the folder */
		cairo_pattern_add_color_stop_rgb(g, 0, 1, 0.95, 0.60); cairo_pattern_add_color_stop_rgb(g, 1, 0.95, 0.72, 0.20);
		cairo_move_to(cr, 1.5, 19.5); cairo_line_to(cr, 1.5, 4.5); cairo_line_to(cr, 8.5, 4.5); cairo_line_to(cr, 10.5, 7.5); cairo_line_to(cr, 20.5, 7.5); cairo_line_to(cr, 20.5, 19.5); cairo_close_path(cr);
		cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.65, 0.45, 0.05); cairo_stroke(cr);
	} else if (k == 2) {                                                /* up: the build's bent blue arrow */
		cairo_pattern_add_color_stop_rgb(g, 0, 0.55, 0.85, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.10, 0.45, 0.90);
		cairo_move_to(cr, 1, 11); cairo_line_to(cr, 11, 1); cairo_line_to(cr, 11, 7); cairo_curve_to(cr, 20, 7, 22, 14, 19, 21); cairo_curve_to(cr, 18, 16, 15, 15, 11, 15); cairo_line_to(cr, 11, 20); cairo_close_path(cr);
		cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.05, 0.25, 0.60); cairo_stroke(cr);
	} else {                                                            /* views: a page of icons; details: a page of lines */
		cairo_rectangle(cr, 0.5, 2.5, 21, 17); cairo_set_source_rgb(cr, 0.97, 0.99, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.10, 0.35, 0.75); cairo_stroke(cr);
		cairo_rectangle(cr, 0, 2, 22, 3); cairo_fill(cr);
		if (k == 3) { for (int i = 0; i < 9; i++) cairo_rectangle(cr, 4 + i % 3 * 5, 7 + i / 3 * 4, 3, 2.5); }
		else { for (int i = 0; i < 4; i++) { cairo_rectangle(cr, 3, 8 + i * 3, 5, 1); cairo_rectangle(cr, 10, 8 + i * 3, 9, 1); } cairo_set_source_rgb(cr, 0.45, 0.52, 0.62); }
		cairo_fill(cr);
	}
	cairo_pattern_destroy(g); cairo_restore(cr);
}
static void details_at(cairo_t *cr, double y);
static void draw_cmdbar_plex(cairo_t *cr) {
	double x0 = TREE_COL, y = TOP_H, W = G.w, by = y + 57, bh = CB_H - 57;
	plex_blue(cr, x0, y, W - x0, 57, 80);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, by, 0, by + bh);
	cairo_pattern_add_color_stop_rgb(g, 0, 108 / 255.0, 132 / 255.0, 160 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 184 / 255.0, 203 / 255.0, 217 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, x0, by, W - x0, bh); cairo_fill(cr); cairo_pattern_destroy(g);
	if (ui_vstyle_part("plex/header", NULL, NULL)) {                    /* in the theme's colours */
		plex_blue(cr, x0, by, W - x0, bh, bh); g = cairo_pattern_create_linear(0, by, 0, by + bh); cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.12); cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0.5);
		cairo_set_source(cr, g); cairo_rectangle(cr, x0, by, W - x0, bh); cairo_fill(cr); cairo_pattern_destroy(g);
	}
	r_org = r_views = (struct rect){ 0, 0, 0, 0 };
	static const char *ml[5] = { "&File", "&Edit", "&View", "&Tools", "&Help" };
	double x = x0 + 14;
	for (int i = 0; i < 5; i++) {
		char pl[16]; int tw = ui_text_width("Tahoma 8", ui_strip_mn(ml[i], pl, sizeof pl));
		r_lhmenu[i] = (struct rect){ x - 6, y + 3, tw + 12, 19 };
		if (inr(r_lhmenu[i], px, py)) { cairo_set_source_rgba(cr, 1, 1, 1, 0.22); cairo_rectangle(cr, r_lhmenu[i].x, r_lhmenu[i].y, r_lhmenu[i].w, r_lhmenu[i].h); cairo_fill(cr); }
		ui_text_mn(cr, "Tahoma 8", ml[i], x, y + 6, tw + 8, 0, 1, 1, 1, 1, false);
		x += tw + 26;
	}
	static const char *tl[5] = { "Search", "Folders", NULL, NULL, NULL };
	x = x0 + 8;
	for (int i = 0; i < 5; i++) {
		int tw = tl[i] ? ui_text_width("Tahoma 8", tl[i]) + 5 : 0;
		struct rect r = { x, y + 25, 30 + tw + (i == 3 ? 11 : 0), 30 };
		r_plx[i] = r;
		bool on = i == 1 ? nav_pane && folders_open : i == 4 ? det_pane : i == 0 ? (focus == F_SEARCH || search[0]) : false, hot = inr(r, px, py);
		if (on || hot) {                                                /* a tool that is on is sunk, as Folders in the build */
			cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1);
			cairo_set_source_rgba(cr, hot ? 1 : 0.1, hot ? 1 : 0.25, hot ? 1 : 0.6, hot ? 0.2 : 0.18); cairo_fill_preserve(cr);
			if (ui_vstyle_part("plex/header", NULL, NULL)) cairo_set_source_rgba(cr, 0, 0, 0, 0.35); else cairo_set_source_rgb(cr, 46 / 255.0, 92 / 255.0, 160 / 255.0);
			cairo_set_line_width(cr, 1); cairo_stroke(cr);
		}
		plex_icon(cr, i, r.x + 4, r.y + 4);
		if (tl[i]) ui_text(cr, "Tahoma 8", tl[i], r.x + 30, r.y + 8, tw + 6, 0, 1, 1, 1, 1, false);
		if (i == 3) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_move_to(cr, r.x + 30, r.y + 14); cairo_line_to(cr, r.x + 36, r.y + 14); cairo_line_to(cr, r.x + 33, r.y + 17); cairo_close_path(cr); cairo_fill(cr); }
		x += r.w + 5;
	}
	r_search = (struct rect){ 0, 0, 0, 0 };
	if (focus == F_SEARCH || search[0]) {
		r_search = (struct rect){ x + 8, y + 29, fmax(60, fmin(206, W - x - 16)), 22 };
		set_page(cr); cairo_rectangle(cr, r_search.x, r_search.y, r_search.w, r_search.h); cairo_fill(cr);
		cairo_set_source_rgb(cr, 0.13, 0.33, 0.6); cairo_set_line_width(cr, 1); cairo_rectangle(cr, r_search.x + 0.5, r_search.y + 0.5, r_search.w - 1, r_search.h - 1); cairo_stroke(cr);
		edit_text(cr, (struct rect){ r_search.x + 2, r_search.y, r_search.w - 4, 22 }, search, focus == F_SEARCH, 1);
	}
	x = x0 + 150; lh_ctx_links(cr, x, by + 6);
	int n = computer ? n_drives : n_vis;
	char num[24]; snprintf(num, sizeof num, "%d", n);
	double nw = ui_text_width("Arial 16", num);
	ui_text(cr, "Arial 16", num, x0 + 18, by + 8, nw + 10, 0, 1, 1, 1, 1, false);
	ui_text(cr, "Arial 12", n == 1 ? "item" : "items", x0 + 23 + nw, by + 13, 120, 0, 1, 1, 1, 1, false);
	ui_text(cr, "Arial 10", computer ? "on this computer" : "in this folder", x0 + 18, by + 34, 200, 0, 1, 1, 1, 1, false);
	r_help = (struct rect){ 0, 0, 0, 0 };
}

/* build 4074's band (lhx): blue-grey, lighter in the middle, a dark line on top; the menus (File: what Organize holds, Edit:
 * the folder's menu, View, Tools: the layout and Folder Options, Help), then the buttons for what is selected, and the number
 * of items in big type (VM) */
static void draw_cmdbar_lh(cairo_t *cr) {
	double x0 = TREE_COL, y = TOP_H, W = G.w - x0;
	cairo_pattern_t *g = cairo_pattern_create_linear(x0, 0, x0 + W, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, 95 / 255.0, 112 / 255.0, 131 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.45, 132 / 255.0, 150 / 255.0, 174 / 255.0);
	cairo_pattern_add_color_stop_rgb(g, 1, 95 / 255.0, 112 / 255.0, 131 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, x0, y, W, CB_H); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, 111 / 255.0, 125 / 255.0, 145 / 255.0); cairo_rectangle(cr, x0, y + CB_H - 2, W, 1); cairo_fill(cr);
	cairo_set_source_rgb(cr, 233 / 255.0, 233 / 255.0, 233 / 255.0); cairo_rectangle(cr, x0, y + CB_H - 1, W, 1); cairo_fill(cr);
	r_org = r_views = (struct rect){ 0, 0, 0, 0 };
	static const char *ml[5] = { "&File", "&Edit", "&View", "&Tools", "&Help" };
	double x = x0 + 10;
	for (int i = 0; i < 5; i++) {
		char pl[16]; int tw = ui_text_width("Tahoma 8", ui_strip_mn(ml[i], pl, sizeof pl));
		r_lhmenu[i] = (struct rect){ x - 4, y + 2, tw + 8, 18 };
		if (inr(r_lhmenu[i], px, py)) { cairo_set_source_rgba(cr, 1, 1, 1, 0.22); cairo_rectangle(cr, r_lhmenu[i].x, r_lhmenu[i].y, r_lhmenu[i].w, r_lhmenu[i].h); cairo_fill(cr); }
		ui_text_mn(cr, "Tahoma 8", ml[i], x, y + 4, tw + 8, 0, 1, 1, 1, 1, false);
		x += tw + 17;
	}
	lh_ctx_links(cr, x + 14, y + 2);
	/* the number of items */
	int n = computer ? n_drives : n_vis;
	char num[24]; snprintf(num, sizeof num, "%d", n);
	double nw = ui_text_width("Tahoma 22", num);
	ui_text(cr, "Tahoma 22", num, x0 + 12, y + 24, nw + 10, 0, 1, 1, 1, 1, false);
	ui_text(cr, "Tahoma 12", n == 1 ? "item" : "items", x0 + 16 + nw, y + 33, 120, 0, 1, 1, 1, 1, false);
	ui_text(cr, "Tahoma 9", computer ? "on this computer" : "in this folder", x0 + 14, y + 56, 200, 0, 1, 1, 1, 1, false);
	r_help = (struct rect){ 0, 0, 0, 0 };
}

static void draw_cmdbar(cairo_t *cr) {
	memset(r_plx, 0, sizeof r_plx);
	if (plx) { draw_cmdbar_plex(cr); return; }
	if (m48) { draw_cmdbar_48(cr); return; }
	if (lhx) { draw_cmdbar_lh(cr); return; }
	memset(r_lhmenu, 0, sizeof r_lhmenu);
	double y = TOP_H, W = G.w;
	cmdbar_bg(cr);
	if (crx && det_pane) { ui_band_text(!theme_text_dark("glass.details_text")); details_at(cr, TOP_H + 31); ui_band_text(false); }

	const char *labels[2] = { "Organize", "Views" };
	double x = 14;
	for (int i = 0; i < 2; i++) {
		int tw = ui_text_width(ui_font, labels[i]);
		struct rect r = { x - 6, y + 3, tw + 52, 26 };
		(i ? &r_views : &r_org)[0] = r;
		if (inr(r, px, py)) cb_hover(cr, r.x, r.y, r.w, r.h);
		draw_icon(cr, i ? "cb_views" : "cb_organize", 16, x + 1, y + 7);        /* Vista's own icons, from imageres.dll */
		cb_text(cr, ui_font, labels[i], x + 20, y + 6, tw + 8, 0);
		cb_fg(cr);
		double ax = x + 20 + tw + 8;
		cairo_move_to(cr, ax, y + 13); cairo_line_to(cr, ax + 7, y + 13); cairo_line_to(cr, ax + 3.5, y + 17); cairo_close_path(cr); cairo_fill(cr);
		x += tw + 52;
	}
	/* the buttons that depend on what is shown or selected */
	n_ctx = 0;
	{
		struct entry *one = only_selected_fwd();
		const char *cl[6]; int ca[6]; int nc = 0;
		if (printers) { cl[nc] = "Add a printer"; ca[nc++] = A_ADDPRINTER;              /* and with a printer selected, as the VM shows */
			struct prninfo *ps = prn_sel();
			if (ps) { cl[nc] = "See what's printing"; ca[nc++] = A_PRN_QUEUE; if (!ps->dflt) { cl[nc] = "Set as default"; ca[nc++] = A_PRN_DEFAULT; } cl[nc] = "Select printing preferences"; ca[nc++] = A_PRN_PREFS; if (ps->dflt) { cl[nc] = "Delete this printer"; ca[nc++] = A_PRN_DELETE; } } }
		else if (in_trash()) { cl[nc] = "Empty the Recycle Bin"; ca[nc++] = A_EMPTYBIN; if (n_ents) { if (n_selected()) { cl[nc] = one ? "Restore this item" : "Restore the selected items"; ca[nc++] = A_RESTORE; } cl[nc] = "Restore all items"; ca[nc++] = A_RESTORE_ALL; } }
		else if (computer) {
			if (drive_sel >= 0 && !strncmp(drives[drive_sel].mount, "burn:", 5)) {   /* a blank disc, as the VM: AutoPlay, Eject, Burn to disc */
				cl[nc] = "AutoPlay"; ca[nc++] = A_DRV_AUTOPLAY; cl[nc] = "Eject"; ca[nc++] = A_DRV_EJECT; cl[nc] = "Burn to disc"; ca[nc++] = A_BURN; }
			else if (drive_sel >= 0) { if (drives[drive_sel].removable) { cl[nc] = "Eject"; ca[nc++] = A_DRV_EJECT; } if (drives[drive_sel].mount[0] == '/') { cl[nc] = "Properties"; ca[nc++] = A_DRV_PROPS; } }
			{ cl[nc] = "System properties"; ca[nc++] = A_SYSPROPS; }
			if (cmd_exists(uninstall_cmds)) { cl[nc] = "Uninstall or change a program"; ca[nc++] = A_UNINSTALL; }
			if (cmd_exists(mapdrive_cmds)) { cl[nc] = "Map network drive"; ca[nc++] = A_MAPDRIVE; }
		}
		else if (bn_view_dev()) { cl[nc] = "Burn to disc"; ca[nc++] = A_BURN; if (n_ents) { cl[nc] = "Delete temporary files"; ca[nc++] = A_BURN_DEL; } }
		else if (one && !one->dir && !chooser && !strcmp(one->icon, "image")) { cl[nc] = "Preview"; ca[nc++] = A_PREVIEW; }
		else if (one && !one->dir && !chooser) { cl[nc] = "Open"; ca[nc++] = A_OPEN; }
		if (!chooser && !computer && !printers && !recent && (arc_cur || (one && !one->dir && arcfs_is_archive(one->name)))) { cl[nc] = "Extract all files"; ca[nc++] = A_EXTRACT_ALL; }
		if (image_count() > 0 && !chooser && !computer) { cl[nc] = "Slide Show"; ca[nc++] = A_SLIDE; }
		if (one && !one->dir && !chooser && !strcmp(one->icon, "image")) { cl[nc] = "Print"; ca[nc++] = A_PRINT; cl[nc] = "E-mail"; ca[nc++] = A_EMAIL; }
		if (!nc && chooser) { cl[nc] = "New Folder"; ca[nc++] = A_NEWFOLDER; }
		if (!chooser && !computer && !printers && !recent && !in_trash() && !bn_view_dev() && n_selected() && nc < 6 && bn_first_blank()) { cl[nc] = "Burn"; ca[nc++] = A_BURN_SEL; }   /* a blank disc waits: the selection can go to it */
		for (int i = 0; i < nc && n_ctx < 6; i++) {
			int tw = ui_text_width(ui_font, cl[i]);
			const char *ic = ca[i] == A_EMPTYBIN ? "recycle" : (ca[i] == A_RESTORE || ca[i] == A_RESTORE_ALL) ? "cb_restore" : ca[i] == A_ADDPRINTER ? "printer" : ca[i] == A_BURN || ca[i] == A_BURN_SEL ? "cb_burn" : ca[i] == A_BURN_DEL ? "cb_deltemp" : ca[i] == A_DRV_AUTOPLAY ? "cb_autoplay" : ca[i] == A_DRV_EJECT ? "cb_eject" : ca[i] == A_PRN_QUEUE ? "printer" : ca[i] == A_PRN_DEFAULT ? "printer" : ca[i] == A_PRN_PREFS ? "printer" : ca[i] == A_PRN_DELETE ? "cb_delete" : ca[i] == A_PREVIEW ? "cb_preview" : ca[i] == A_PRINT ? "cb_print" : ca[i] == A_EMAIL ? "cb_email" : ca[i] == A_SLIDE ? "cb_slideshow" : ca[i] == A_SYSPROPS ? "sysprops" : ca[i] == A_UNINSTALL ? "uninstall" : ca[i] == A_MAPDRIVE ? "mapdrive" : NULL;
			struct rect rr = { x - 2, y + 3, tw + (ic ? 36 : 14), 26 };
			r_ctx[n_ctx] = rr; ctx_act[n_ctx++] = ca[i];
			if (inr(rr, px, py)) cb_hover(cr, rr.x, rr.y, rr.w, rr.h);
			if (ic) draw_icon(cr, ic, 16, rr.x + 6, rr.y + 5);
			cb_text(cr, ui_font, cl[i], rr.x + (ic ? 24 : 7), y + 6, tw + 8, 0);
			x += rr.w + 2;
		}
	}
	r_help = (struct rect){ W - 26, y + 6, 18, 18 };                    /* the blue help button */
	cairo_new_path(cr);                                                  /* else a line is drawn from wherever the last path ended */
	cairo_arc(cr, W - 17, y + 15, 8, 0, 2 * M_PI);
	cairo_pattern_t *hg = cairo_pattern_create_radial(W - 18, y + 11, 1, W - 17, y + 15, 9);
	cairo_pattern_add_color_stop_rgb(hg, 0, 0.55, 0.78, 1); cairo_pattern_add_color_stop_rgb(hg, 1, 0.08, 0.30, 0.72);
	cairo_set_source(cr, hg); cairo_fill_preserve(cr); cairo_pattern_destroy(hg);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.85); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	ui_text(cr, "Segoe UI Bold 9", "?", W - 26, y + 6, 18, 1, 1, 1, 1, 1, false);
}

static int pane_h(void) { return G.h - TOP_H - CB_H - DET_H; }

/* The navigation pane, top to bottom: "Favorite Links" and its links, then the Folders bar. Closed, the bar sits at the bottom;
   open, it moves up under the links (the bar is a splitter: drag it) and the tree fills the rest, as in Vista. */
static double links_h = -1;                                             /* height of the links part while Folders is open */
struct navg { double top, links_bot, bar_y, tree_y, bot; };
static struct navg nav_geom(void) {
	struct navg g; g.top = TOP_H + CB_H; g.bot = g.top + pane_h(); if (m48 && TREE_COL) g.bot = G.h;   /* build 5048: the tree goes down beside the details */
	double natural = LK_Y + (n_favs > 4 ? 4 : n_favs) * PANE_ROW;           /* Vista opens it with three links and "More >>" */
	if (TREE_COL) { g.links_bot = g.bot; g.bar_y = TOP_H; g.tree_y = TOP_H + TREE_HD; return g; }
	if (!folders_open) { g.bar_y = g.bot - FOLDERS_H; g.links_bot = g.bar_y; }
	else {
		double lh = links_h < 0 ? natural : links_h;
		lh = fmin(lh, g.bot - g.top - FOLDERS_H - 40); if (lh < 31) lh = 31;
		g.links_bot = g.top + lh; g.bar_y = g.links_bot;
	}
	g.tree_y = g.bar_y + FOLDERS_H;
	return g;
}

static double tree_max_scroll(void) { struct navg g = nav_geom(); return fmax(0, n_tree * TREE_ROW + 2 - (g.bot - g.tree_y)); }

/* list and tree item backgrounds and the tree's expand glyphs: the bitmaps of the Explorer::TreeView theme class
   (tools/assets-map.txt "theme" lines), drawn 9-slice with the theme's sizing margins 3 3 3 3 */
enum { TS_SEL, TS_HOT, TS_HOTSEL, TS_SELNF, TS_GLYPH, TS_GLYPH_HOT, TS_N };
static cairo_surface_t *tree_img[TS_N]; static bool tree_img_tried;
static void tree_img_load(void) {
	if (tree_img_tried) return;
	tree_img_tried = true;
	static const char *n[TS_N] = { "tree_sel", "tree_hot", "tree_hotsel", "tree_selnf", "tree_glyph", "tree_glyph_hot" };
	for (int i = 0; i < TS_N; i++) {
		char p[700]; snprintf(p, sizeof p, "%s/explorer/%s.png", ui_assets_dir(), n[i]);
		cairo_surface_t *s = cairo_image_surface_create_from_png(p);
		if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
		tree_img[i] = s;
	}
}
static void nine_slice(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double h, int m) {
	int iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s);
	double sx[4] = { 0, m, iw - m, iw }, sy[4] = { 0, m, ih - m, ih };
	double dx[4] = { x, x + m, x + w - m, x + w }, dy[4] = { y, y + m, y + h - m, y + h };
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 3; c++) {
			double sw = sx[c + 1] - sx[c], sh = sy[r + 1] - sy[r], dw = dx[c + 1] - dx[c], dh = dy[r + 1] - dy[r];
			if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) continue;
			cairo_save(cr);
			cairo_rectangle(cr, dx[c], dy[r], dw, dh); cairo_clip(cr);
			cairo_translate(cr, dx[c], dy[r]); cairo_scale(cr, dw / sw, dh / sh);
			cairo_set_source_surface(cr, s, -sx[c], -sy[r]);
			cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
			cairo_paint(cr);
			cairo_restore(cr);
		}
}
/* Vista's item states: hot (pointer over it), selected, selected but the pane has no focus (grey), hot and selected */
static void item_bg(cairo_t *cr, double x, double y, double w, double h, bool sel, bool hot, bool focused) {
	if (!sel && !hot) return;
	if (ui_dark()) { ui_glass_hover(cr, x, y, w, h, 3, sel ? 1 : 0); return; }   /* dark: the blue glow, not Vista's light bitmaps */
	if (ui_vstyle_control(cr, "controls/listitem", sel ? (hot ? 3 : focused ? 1 : 2) : 0, x, y, w, h)) return;   /* an imported visual style's selection: hot, selected, selected unfocused, hot selected */
	tree_img_load();
	cairo_surface_t *s = tree_img[sel ? (hot ? TS_HOTSEL : focused ? TS_SEL : TS_SELNF) : TS_HOT];
	if (!s) { ui_glass_hover(cr, x, y, w, h, 3, sel ? 1 : 0); return; }
	nine_slice(cr, s, x, y, w, h, 3);
}

/* how many links the links part shows, and whether the last row is "More >>" (the links that do not fit go in its menu) */
static int links_shown(const struct navg *g, bool *more) {
	int fit = LINKS_W ? (int)((g->links_bot - g->top - LK_Y) / PANE_ROW) : 0; if (fit < 0) fit = 0;
	*more = n_favs > fit && fit > 0;
	return *more ? fit - 1 : (n_favs < fit ? n_favs : fit);
}
static bool nav_focus;                                                   /* the Folders tree has the keyboard (its selection is blue, else grey) */
static long glyph_t; static bool glyph_in;                               /* the expand triangles fade in while the pointer is over the pane */
static double glyph_alpha(void) {
	double k = fmin(1, (now_ms() - glyph_t) / 250.0);
	return glyph_in ? k : 1 - k;
}
static bool glyph_fading(void) { return now_ms() - glyph_t < 260; }
static int tree_cur(void) {                                              /* the tree row of the folder being shown, -1 if not in the tree */
	for (int i = 0; i < n_tree; i++) if (!strcmp(tree[i].path, computer ? "computer:" : cwd)) return i;
	return -1;
}
static int hover_more;
static bool tree_sb_drag; static double tree_sb_off;
static bool bar_press, bar_moved; static double bar_y0, bar_lh0;          /* pressing the Folders bar: a click toggles, a drag moves it */

static void draw_nav(cairo_t *cr) {
	r_filter = (struct rect){ 0, 0, 0, 0 };
	if (!nav_pane) return;
	{ static char shown[PATH_MAX]; static bool was_open;                 /* follow navigation: the tree opens down to the folder shown */
	  if (folders_open && (!was_open || strcmp(shown, cwd))) tree_reveal();
	  snprintf(shown, sizeof shown, "%s", cwd); was_open = folders_open; }
	struct navg g = nav_geom();
	double top = g.top, h = g.bot - g.top;
	bool xc = ui_classic();
	bool dk = ui_dark();
	if (xc) cairo_set_source_rgb(cr, 1, 1, 1); else if (dk) cairo_set_source_rgb(cr, DK_NAV); else cairo_set_source_rgb(cr, LIGHT_BG);
	cairo_rectangle(cr, 0, top, NAV_W, h); cairo_fill(cr);
	if (xc) { ui_set_face(cr); cairo_rectangle(cr, NAV_W, top, 2, h); cairo_fill(cr); }     /* classic: the splitter is face */
	else {
	if (dk) cairo_set_source_rgb(cr, DK_LINE); else cairo_set_source_rgb(cr, 167 / 255.0, 186 / 255.0, 197 / 255.0); cairo_rectangle(cr, NAV_W, top, 1, h); cairo_fill(cr);
	if (dk) cairo_set_source_rgb(cr, DK_BG); else cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, NAV_W + 1, top, 1, h); cairo_fill(cr);
	}
	/* Favorite Links */
	double lx = TREE_COL, lw = NAV_W - lx;
	r_filter = (struct rect){ 0, 0, 0, 0 };
	if (lw > 0) {
	cairo_save(cr);
	cairo_rectangle(cr, lx, top, lw, g.links_bot - top); cairo_clip(cr);
	if (LK_Y > 31) {                                                     /* 4074's "Filter by": the names that stay in the list */
		r_filter = (struct rect){ lx + 4, top + 3, lw - 12, 22 };
		cairo_new_path(cr); rrect(cr, r_filter.x + 0.5, r_filter.y + 0.5, r_filter.w - 1, r_filter.h - 1, 3);
		set_page(cr); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.44, 0.44, 0.44); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		if (focus == F_SEARCH || search[0]) edit_text(cr, (struct rect){ r_filter.x + 1, r_filter.y, r_filter.w - 3, 22 }, search, focus == F_SEARCH, 1);
		else ui_text(cr, "Tahoma 8", "Filter by", r_filter.x + 5, r_filter.y + 4, 100, 0, 0.35, 0.35, 0.35, 1, false);
	}
	{ double fc = xc ? 0 : 0.46; ui_text(cr, ui_font, "Favorite Links", lx + 11, top + LK_Y - 23, lw - 14, 0, fc, fc, fc, 1, false); }
	bool more; int ns = links_shown(&g, &more);
	for (int i = 0; i < ns; i++) {
		double y = top + LK_Y + i * PANE_ROW;
		bool cur = computer ? !strcmp(favs[i].path, "computer:") : recent ? !strcmp(favs[i].path, "recent:") : !strcmp(favs[i].path, cwd);
		item_bg(cr, lx + 4, y, lw - 8, PANE_ROW, cur, hover_fav == i, false);
		draw_icon(cr, favs[i].icon, 16, lx + 9, y + 3);
		if (xc) ui_text(cr, ui_font, favs[i].label, lx + 30, y + 3, lw - 40, 0, 0, 0, 0, 1, false);
		else ui_text(cr, ui_font, favs[i].label, lx + 30, y + 3, lw - 40, 0, LNK1, 1, false);
	}
	if (more) {                                                          /* "More  >>" */
		double y = top + LK_Y + ns * PANE_ROW;
		item_bg(cr, lx + 4, y, lw - 8, PANE_ROW, false, hover_more, false);
		ui_text(cr, ui_font, "More", lx + 30, y + 3, 60, 0, 0, xc ? 0 : 102 / 255.0, xc ? 0 : 204 / 255.0, 1, false);
		double mx = lx + 30 + ui_text_width(ui_font, "More") + 7, my = y + 9;
		if (dk) cairo_set_source_rgb(cr, 0.85, 0.85, 0.85); else cairo_set_source_rgb(cr, 0, 0, 0); cairo_set_line_width(cr, 1.3);
		for (int k = 0; k < 2; k++) { cairo_move_to(cr, mx + k * 4, my); cairo_line_to(cr, mx + k * 4 + 2.5, my + 2.5); cairo_line_to(cr, mx + k * 4, my + 5); }
		cairo_stroke(cr);
	}
	cairo_restore(cr);
	}
	if (TREE_COL) {                                                      /* the builds' Folders column: its title (blue in Plex, grey in 4074), the close button, the splitter */
		double tw = TREE_COL;
		cairo_set_source_rgb(cr, LIGHT_BG); cairo_rectangle(cr, 0, TOP_H, tw, g.bot - TOP_H); cairo_fill(cr);
		if (plx) cairo_set_source_rgb(cr, 56 / 255.0, 112 / 255.0, 200 / 255.0); else if (m48) cairo_set_source_rgb(cr, 174 / 255.0, 174 / 255.0, 174 / 255.0); else cairo_set_source_rgb(cr, 160 / 255.0, 160 / 255.0, 160 / 255.0);
		cairo_rectangle(cr, 0, TOP_H, tw, TREE_HD - 1); cairo_fill(cr);
		if (plx) cairo_set_source_rgb(cr, 216 / 255.0, 228 / 255.0, 240 / 255.0); else cairo_set_source_rgb(cr, 233 / 255.0, 233 / 255.0, 233 / 255.0);
		cairo_rectangle(cr, tw - 3, TOP_H, 3, g.bot - TOP_H); cairo_fill(cr);
		double tc = plx || m48 ? 1 : 0.15; ui_text(cr, "Tahoma 8", "Folders", 6, TOP_H + 5, 100, 0, tc, tc, tc, 1, false);
		struct rect xr = { tw - 24, TOP_H + 3, 18, 17 };
		if (inr(xr, px, py)) { cairo_set_source_rgba(cr, 1, 1, 1, 0.35); cairo_rectangle(cr, xr.x, xr.y, xr.w, xr.h); cairo_fill(cr); }
		cairo_set_source_rgb(cr, 0.05, 0.05, 0.05); cairo_set_line_width(cr, 1.4);
		cairo_move_to(cr, xr.x + 6, xr.y + 5); cairo_line_to(cr, xr.x + 13, xr.y + 12); cairo_move_to(cr, xr.x + 13, xr.y + 5); cairo_line_to(cr, xr.x + 6, xr.y + 12); cairo_stroke(cr);
	} else {
	/* the Folders bar: a 4 px groove (white, two grey, white), 21 px of bar, a grey line under it */
	double by = g.bar_y;
	static const double groove[4] = { 1, 240 / 255.0, 240 / 255.0, 1 };
	for (int k = 0; k < 4; k++) { double gv = dk ? (k == 1 || k == 2 ? 0.08 : 0.20) : groove[k]; cairo_set_source_rgb(cr, gv, gv, gv); cairo_rectangle(cr, 0, by + k, NAV_W, 1); cairo_fill(cr); }
	ui_text(cr, ui_font, "Folders", 11, by + 7, 100, 0, 0, xc ? 0 : 51 / 255.0, xc ? 0 : 153 / 255.0, 1, false);
	cairo_set_source_rgb(cr, LNK2); cairo_set_line_width(cr, 2);       /* the chevron: v when open, ^ when closed */
	double cx = NAV_W - 19, cy = by + 14;
	if (folders_open) { cairo_move_to(cr, cx - 4, cy - 2); cairo_line_to(cr, cx, cy + 2); cairo_line_to(cr, cx + 4, cy - 2); }
	else { cairo_move_to(cr, cx - 4, cy + 2); cairo_line_to(cr, cx, cy - 2); cairo_line_to(cr, cx + 4, cy + 2); }
	cairo_stroke(cr);
	}
	if (!folders_open) return;
	if (!TREE_COL) { if (dk) cairo_set_source_rgb(cr, DK_LINE); else cairo_set_source_rgb(cr, 233 / 255.0, 233 / 255.0, 233 / 255.0); cairo_rectangle(cr, 0, g.tree_y - 1, NAV_W, 1); cairo_fill(cr); }
	/* the tree */
	double ty = g.tree_y, tb = g.bot;
	cairo_save(cr);
	double tw = TREE_W - (TREE_COL ? 3 : 0);
	cairo_rectangle(cr, 0, ty, tw, tb - ty); cairo_clip(cr);
	tree_img_load();
	bool sb = tree_max_scroll() > 0;
	double ga = glyph_alpha();
	int cur = tree_cur();
	for (int i = 0; i < n_tree; i++) {
		double y = ty + 1 + i * TREE_ROW - tree_scroll;
		if (y + TREE_ROW < ty || y > tb) continue;
		struct tnode *t = &tree[i];
		double x = 1 + t->depth * TREE_IND;                              /* the glyph column; the icon follows it at x + 19 */
		double lw = fmin(ui_text_width(ui_font, t->label), tw - x - 46 - (sb ? 17 : 0));
		item_bg(cr, x + 16, y, 3 + 16 + 5 + lw + 4, TREE_ROW, i == cur, hover_tree == i, nav_focus);   /* the highlight hugs icon and name, as in Vista */
		if (t->has_kids && ga > 0) {
			cairo_surface_t *gs = tree_img[hover_tree == i ? TS_GLYPH_HOT : TS_GLYPH];
			cairo_push_group(cr);
			bool vsg = ui_vstyle_glyph(cr, "controls/tree_glyph", t->expanded ? 1 : 0, x, y + 1.5, 16, 16);   /* an imported visual style's glyph: closed, open */
			cairo_pop_group_to_source(cr); if (vsg) cairo_paint_with_alpha(cr, ga); else cairo_new_path(cr);
			if (gs && !vsg) {
				cairo_save(cr);
				cairo_rectangle(cr, x, y + 1.5, 16, 16); cairo_clip(cr);
				cairo_set_source_surface(cr, gs, x, y + 1.5 - (t->expanded ? 16 : 0));
				cairo_paint_with_alpha(cr, ga);
				cairo_restore(cr);
			}
		}
		draw_icon(cr, i == 0 && t->depth == 0 ? "desktoproot" : !strcmp(t->path, "computer:") ? "computer" : !strcmp(t->path, "controlpanel:") ? "controlpanel" : !strcmp(t->label, "Recycle Bin") ? "recycle" : !strcmp(t->path, "/") ? "drivesys" : tree_is_drive(t->path) ? "drive" : folder_icon_for(t->path), 16, x + 19, y + 1.5);
		ui_text(cr, ui_font, t->label, x + 40, y + 2, lw, 0, 0, 0, 0, 1, false);
	}
	cairo_restore(cr);
	if (sb) {                                                            /* the tree's own scroll bar */
		double vh = tb - ty, th = fmax(17, (vh - 32) * vh / (n_tree * TREE_ROW + 2));
		ui_scrollbar_v(cr, tw - 17, ty, vh, (vh - 32 - th) * tree_scroll / tree_max_scroll(), th, tree_sb_drag);
	}
}

static char *fmt_size(off_t b, char *out, size_t n) {
	long long kb = (b + 1023) / 1024;
	if (!kb && b) kb = 1;
	char t[32]; snprintf(t, sizeof t, "%lld", kb);
	char r[48]; int l = strlen(t), o = 0;
	for (int i = 0; i < l; i++) { if (i && (l - i) % 3 == 0) r[o++] = ','; r[o++] = t[i]; }
	r[o] = 0;
	snprintf(out, n, "%s KB", r);
	return out;
}

