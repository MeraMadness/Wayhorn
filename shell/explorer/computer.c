/* wayhorn-explorer: the Computer folder: drives in groups, each with its free-space bar.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
/* ---- the Computer folder, as Vista draws it: drives in groups, each with its free-space bar ---- */

/* sizes as Vista writes them in this view: three significant digits ("9.65 GB", "24.9 GB", "369 GB", "1.81 TB") */
static void fmt3(double b, char *out, size_t n) {
	static const char *u[] = { "bytes", "KB", "MB", "GB", "TB", "PB" };
	int k = 0; while (b >= 1000 && k < 5) { b /= 1024; k++; }
	if (k == 0) snprintf(out, n, "%.0f %s", b, u[0]);
	else snprintf(out, n, b < 10 ? "%.2f %s" : b < 100 ? "%.1f %s" : "%.0f %s", b, u[k]);
}
/* the drive's free-space bar, pixel for pixel from the VM: 13 rows, a grey frame, and a fill that is glossy teal and darkens towards its ends */
static void draw_space_bar(cairo_t *cr, double x, double y, double w, double used, bool red) {
	if (m48) {                                                            /* build 5048: flat green, red when nearly full, a line around it */
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x, y, w, 14); cairo_fill(cr);
		cairo_set_source_rgb(cr, red, !red, 0); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, 13); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		cairo_rectangle(cr, x, y, round(w * fmax(0, fmin(1, used))), 14); cairo_fill(cr); return;
	}
	if (ui_classic()) {                                                  /* classic: the selection colour in a sunken box (the VM) */
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x, y, w, 13); cairo_fill(cr);
		double fw = floor((w - 2) * used);
		if (red) cairo_set_source_rgb(cr, 0.8, 0, 0); else ui_set_highlight(cr);
		cairo_rectangle(cr, x + 1, y + 1, fw, 11); cairo_fill(cr);
		ui_classic_edge(cr, x, y, w, 13, 2, false);
		return;
	}
	static const int cen[11][3] = { {96,217,246}, {119,226,248}, {113,222,244}, {97,212,235}, {88,207,229}, {86,206,228}, {1,149,174}, {3,152,177}, {6,156,179}, {10,159,181}, {15,136,165} };
	static const int edg[11][3] = { {63,190,226}, {63,192,229}, {58,184,220}, {52,174,212}, {46,164,200}, {45,162,198}, {1,83,109}, {1,87,115}, {2,90,122}, {3,94,129}, {12,100,135} };
	#define RGB255(a, b, c) ((a) / 255.0), ((b) / 255.0), ((c) / 255.0)
	cairo_set_source_rgb(cr, RGB255(178, 178, 178)); cairo_rectangle(cr, x, y, w, 1); cairo_fill(cr);              /* top edge */
	cairo_set_source_rgb(cr, RGB255(140, 140, 140)); cairo_rectangle(cr, x, y + 12, w, 1); cairo_fill(cr);         /* bottom edge */
	cairo_set_source_rgb(cr, RGB255(161, 161, 161)); cairo_rectangle(cr, x, y + 1, 1, 11); cairo_rectangle(cr, x + w - 1, y + 1, 1, 11); cairo_fill(cr);
	for (int r = 0; r < 11; r++) {                                                                                  /* the empty part */
		int v = r == 0 ? 243 : r == 10 ? 234 : 251;
		cairo_set_source_rgb(cr, RGB255(v, v, v)); cairo_rectangle(cr, x + 1, y + 1 + r, w - 2, 1); cairo_fill(cr);
	}
	double fw = floor((w - 2) * used);
	if (fw < 1) return;
	int dm[4], dn; cairo_surface_t *db = red || ui_dark() ? NULL : ui_vstyle_part("glass/drivebar", dm, &dn);
	if (db) {                                                                                                       /* a Vista theme's own fill, picture rows and all */
		cairo_save(cr); cairo_rectangle(cr, x + 1, y + 1, fw, 11); cairo_clip(cr); ui_vstyle_draw(cr, db, dm, dn, 0, x, y, fw + 2, 13, 1); cairo_restore(cr); return;
	}
	for (int r = 0; r < 11; r++) {
		for (double px_ = 0; px_ < fw; px_++) {
			double t = fw > 1 ? px_ / (fw - 1) : 0.5, b = pow(sin(M_PI * (0.04 + 0.92 * t)), 1.4);
			double cr_ = edg[r][0] + (cen[r][0] - edg[r][0]) * b, cg = edg[r][1] + (cen[r][1] - edg[r][1]) * b, cb = edg[r][2] + (cen[r][2] - edg[r][2]) * b;
			if (red) { cr_ = fmin(255, cr_ * 2.2 + 40); cg *= 0.35; cb *= 0.35; }
			cairo_set_source_rgb(cr, cr_ / 255.0, cg / 255.0, cb / 255.0); cairo_rectangle(cr, x + 1 + px_, y + 1 + r, 1, 1); cairo_fill(cr);
		}
	}
	#undef RGB255
}
/* a group heading in the classic schemes (measured in the VM): bold black, a rule under it fading from the caption blue to
   white over about 300 px, and an 11x11 box with a minus (plus when collapsed) at the right */
static void classic_group_head(cairo_t *cr, const char *title, double x, double y, double w, bool open) {
	ui_text(cr, ui_font_bold, title, x, y, w - 30, 0, 0, 0, 0, 1, false);
	double lw = fmin(320, w - 20);
	cairo_pattern_t *g = cairo_pattern_create_linear(x, 0, x + lw, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, 16 / 255.0, 132 / 255.0, 208 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 1, 1, 1);
	cairo_set_source(cr, g); cairo_rectangle(cr, x - 4, y + 19, lw, 1); cairo_fill(cr); cairo_pattern_destroy(g);
	double bx = x + w - 26, by = y + 2;
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, bx + 0.5, by + 0.5, 10, 10); cairo_stroke(cr);
	cairo_rectangle(cr, bx + 3, by + 5, 5, 1); if (!open) cairo_rectangle(cr, bx + 5, by + 3, 1, 5); cairo_fill(cr);
}
static void draw_computer_list(cairo_t *cr) {
	double hy = TOP_H + CB_H, x0 = NAV_W + 2, W = LIST_R - x0;
	if (ui_classic()) cairo_set_source_rgb(cr, 1, 1, 1); else if (ui_dark()) cairo_set_source_rgb(cr, DK_BG); else cairo_set_source_rgb(cr, LIGHT_BG); cairo_rectangle(cr, x0, hy, W, G.h - hy - DET_H); cairo_fill(cr);
	/* the column header row */
	static const char *cn[4] = { "Name", "Type", "Total Size", "Free Space" };
	double hx = x0;
	for (int c = 0; c < 4; c++) {
		double w = cc_w[c]; bool sorted = c == cc_sort, hot = px >= hx && px < hx + w && py >= hy && py < hy + HDR_H;
		bool vsh = !ui_classic() && !ui_dark() && ui_vstyle_control(cr, "controls/header", sorted ? (hot ? 4 : 3) : hot ? 1 : 0, hx, hy, w, HDR_H);   /* an imported visual style's header */
		if (vsh) {}
		else if (ui_classic()) ui_button_frame(cr, hx, hy, w, HDR_H, 0);   /* classic: raised header buttons */
		else {
		cairo_pattern_t *g = cairo_pattern_create_linear(0, hy, 0, hy + HDR_H);
		if (ui_dark()) { if (sorted || hot) { cairo_pattern_add_color_stop_rgb(g, 0, 0.17, 0.27, 0.40); cairo_pattern_add_color_stop_rgb(g, 1, 0.12, 0.21, 0.33); } else { cairo_pattern_add_color_stop_rgb(g, 0, DK_HDR1); cairo_pattern_add_color_stop_rgb(g, 1, DK_HDR2); } }
		else if (sorted) { cairo_pattern_add_color_stop_rgb(g, 0, 225 / 255.0, 241 / 255.0, 249 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 214 / 255.0, 234 / 255.0, 247 / 255.0); }
		else if (hot) { cairo_pattern_add_color_stop_rgb(g, 0, 235 / 255.0, 245 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 222 / 255.0, 237 / 255.0, 250 / 255.0); }
		else { cairo_pattern_add_color_stop_rgb(g, 0, 252 / 255.0, 252 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 241 / 255.0, 242 / 255.0, 244 / 255.0); }
		cairo_set_source(cr, g); cairo_rectangle(cr, hx, hy, w, HDR_H - 1); cairo_fill(cr); cairo_pattern_destroy(g);
		if (sorted) { cairo_set_source_rgb(cr, 0.62, 0.80, 0.93); cairo_rectangle(cr, hx, hy + HDR_H - 2, w, 1); cairo_fill(cr); }
		}
		ui_text(cr, ui_font, cn[c], hx + 6, hy + 3, w - 10, 0, 0, 0, 0, 1, false);
		if (sorted) {
			cairo_set_source_rgb(cr, 0.42, 0.55, 0.72); double ax = hx + w / 2;
			cairo_new_path(cr);
			if (cc_asc) { cairo_move_to(cr, ax - 3, hy + 4); cairo_line_to(cr, ax, hy + 1); cairo_line_to(cr, ax + 3, hy + 4); }
			else { cairo_move_to(cr, ax - 3, hy + 2); cairo_line_to(cr, ax, hy + 5); cairo_line_to(cr, ax + 3, hy + 2); }
			cairo_stroke(cr);
		}
		if (!ui_classic()) { if (ui_dark()) cairo_set_source_rgb(cr, DK_LINE); else cairo_set_source_rgb(cr, 229 / 255.0, 229 / 255.0, 229 / 255.0); cairo_rectangle(cr, hx + w - 1, hy + 2, 1, HDR_H - 5); cairo_fill(cr); }
		hx += w;
	}
	if (ui_classic() && hx < x0 + W) ui_button_frame(cr, hx, hy, x0 + W - hx, HDR_H, 0);   /* classic: the empty rest of the header is a button too */
	if (!ui_classic()) { if (ui_dark()) cairo_set_source_rgb(cr, DK_LINE); else cairo_set_source_rgb(cr, 213 / 255.0, 213 / 255.0, 213 / 255.0); cairo_rectangle(cr, x0, hy + HDR_H - 1, W, 1); cairo_fill(cr); }
	cairo_save(cr); cairo_rectangle(cr, x0, hy + HDR_H, W, G.h - hy - HDR_H - DET_H); cairo_clip(cr);
	double y = hy + HDR_H + 4;
	int counts[40] = { 0 }; for (int i = 0; i < n_drives; i++) counts[drives[i].group < 40 ? drives[i].group : 39]++;
	for (int gi = 0; gi < n_groups && gi < 40; gi++) {
		if (!counts[gi]) { group_r[gi] = (struct rect){ 0, 0, 0, 0 }; continue; }
		if (cgroup_mode == 0) { group_r[gi] = (struct rect){ 0, 0, 0, 0 }; goto items; }
		char title[96]; snprintf(title, sizeof title, "%s (%d)", gtitles[gi], counts[gi]);
		int tw = ui_text_width(ui_font, title);
		if (ui_classic()) classic_group_head(cr, title, x0 + 12, y, W - 8, group_open[gi]);
		else if (m48) {                                                       /* build 5048: a pale rounded line over the title, grey text */
			bool h = inr(group_r[gi], px, py); double r = 4, lx = x0 + 4.5, rx = x0 + W - 5.5, ly = y - 2.5;
			if (h) cairo_set_source_rgb(cr, 140 / 255.0, 231 / 255.0, 1); else cairo_set_source_rgb(cr, 217 / 255.0, 217 / 255.0, 217 / 255.0);
			cairo_set_line_width(cr, 1); cairo_new_path(cr); cairo_move_to(cr, lx, ly + 10); cairo_line_to(cr, lx, ly + r); cairo_arc(cr, lx + r, ly + r, r, M_PI, 1.5 * M_PI);
			cairo_line_to(cr, rx - r, ly); cairo_arc(cr, rx - r, ly + r, r, -0.5 * M_PI, 0); cairo_line_to(cr, rx, ly + 10); cairo_stroke(cr);
			ui_text(cr, ui_font, title, x0 + 12, y, tw + 4, 0, 0.45, 0.45, 0.45, 1, false);
			double ax = x0 + W - 18, ay = y + 8; cairo_set_source_rgb(cr, 0.35, 0.35, 0.35); cairo_new_path(cr);
			if (group_open[gi]) { cairo_move_to(cr, ax - 4, ay + 2); cairo_line_to(cr, ax, ay - 2); cairo_line_to(cr, ax + 4, ay + 2); }
			else { cairo_move_to(cr, ax - 4, ay - 2); cairo_line_to(cr, ax, ay + 2); cairo_line_to(cr, ax + 4, ay - 2); }
			cairo_close_path(cr); cairo_fill(cr);
		}
		else {
		ui_text(cr, ui_font, title, x0 + 12, y, tw + 4, 0, HDG, 1, false);
		if (ui_dark()) cairo_set_source_rgb(cr, 0.22, 0.32, 0.46); else cairo_set_source_rgb(cr, 0.72, 0.80, 0.92); cairo_rectangle(cr, x0 + 18 + tw, y + 8, W - 50 - tw, 1); cairo_fill(cr);        /* the rule after the title */
		double ax = x0 + W - 16, ay = y + 8;                                                                                        /* the collapse chevron */
		if (ui_dark()) cairo_set_source_rgb(cr, 0.5, 0.68, 0.92); else cairo_set_source_rgb(cr, 0.0, 0.25, 0.65); cairo_set_line_width(cr, 2);
		cairo_new_path(cr);
		if (group_open[gi]) { cairo_move_to(cr, ax - 4, ay + 2); cairo_line_to(cr, ax, ay - 2); cairo_line_to(cr, ax + 4, ay + 2); }
		else { cairo_move_to(cr, ax - 4, ay - 2); cairo_line_to(cr, ax, ay + 2); cairo_line_to(cr, ax + 4, ay - 2); }
		cairo_stroke(cr);
		}
		group_r[gi] = (struct rect){ x0, y - 2, W, 22 };
		y += 26;
		if (!group_open[gi]) { for (int i = 0; i < n_drives; i++) if (drives[i].group == gi) drive_r[i] = (struct rect){ 0, 0, 0, 0 }; continue; }
		items:
		for (int i = 0; i < n_drives; i++) {
			struct drive *d = &drives[i];
			if (d->group != gi) continue;
			double ih = 54;
			drive_r[i] = (struct rect){ x0 + 6, y - 2, W - 12, ih + 4 };
			bool xc = ui_classic(), dsel = i == drive_sel;
			if ((dsel || i == drive_hot) && !xc) ui_glass_hover(cr, drive_r[i].x, drive_r[i].y, drive_r[i].w, drive_r[i].h, 3, dsel ? 1 : 0);

			if (xc && dsel) {                                                       /* classic: the icon tinted with the selection colour */
				cairo_push_group(cr); blit_icon(cr, d->icon, x0 + 8, y, 48); cairo_pattern_t *g = cairo_pop_group(cr);
				cairo_set_source(cr, g); cairo_paint(cr);
				cairo_push_group(cr); ui_set_highlight(cr); cairo_mask(cr, g); cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, 0.5);
				cairo_pattern_destroy(g);
			} else blit_icon(cr, d->icon, x0 + 8, y, 48);
			if (d->locked) blit_icon(cr, "lock", x0 + 8, y + 32, 16);              /* an encrypted volume, still locked */
			double tx = x0 + 62;
			item_name(cr, d->name, tx, y + 2, W - 80, 0, xc && dsel);
			if (d->nosize) { y += ih + 8; continue; }                              /* not mounted (or no card): Vista shows the name alone */
			char a[48], b[48], line[128];
			if (strcmp(d->type, "CD Drive") || !strncmp(d->mount, "burn:", 5)) {      /* the free-space bar (a blank disc has one too) */
				double used = d->total > 0 ? (d->total - d->avail) / d->total : 0;
				draw_space_bar(cr, tx, y + 19, m48 ? 196 : 156, used, used > 0.9);
			}
			fmt3(d->avail, a, sizeof a); fmt3(d->total, b, sizeof b);
			snprintf(line, sizeof line, "%s free of %s", a, b);
			if (xc && dsel) item_name(cr, line, tx, y + 35, W - 80, 0, true);
			else ui_text(cr, ui_font, line, tx, y + 35, W - 80, 0, 0.45, 0.45, 0.50, 1, false);
			y += ih + 8;
		}
	}
	cairo_restore(cr);
}

static void draw_drive_details(cairo_t *cr, double y, struct drive *d) {
	blit_icon(cr, d->icon, 14, y + 10, 48);
	if (d->locked) blit_icon(cr, "lock", 14, y + 42, 16);
	if (d->nosize) { ui_text(cr, ui_font, d->name, 84, y + 8, 300, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, d->type, 84, y + 26, 300, 0, 0.45, 0.45, 0.50, 1, false); return; }
	char a[48], b[48]; fmt3(d->avail, a, sizeof a); fmt3(d->total, b, sizeof b);
	ui_text(cr, ui_font, d->name, 84, y + 8, 220, 0, 0, 0, 0, 1, false);
	double o = fmax(0, 84 + fmin(220, ui_text_width(ui_font, d->name)) + 10 - (233 - 93 + 93 - ui_text_width(ui_font, "Space used:")));   /* a long name pushes the fields right */
	ui_text(cr, ui_font, "Space used:", 140 + o, y + 8, 93, 2, 0.45, 0.45, 0.50, 1, false);
	draw_space_bar(cr, 239 + o, y + 8, 132, d->total > 0 ? (d->total - d->avail) / d->total : 0, false);
	ui_text(cr, ui_font, "File system:", 380 + o, y + 8, 80, 2, 0.45, 0.45, 0.50, 1, false);
	char fs[24]; snprintf(fs, sizeof fs, "%s", d->fs); for (char *c = fs; *c; c++) *c = toupper((unsigned char)*c);
	ui_text(cr, ui_font, fs, 466 + o, y + 8, 100, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Space free:", 140 + o, y + 26, 93, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, a, 239 + o, y + 26, 150, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Total size:", 140 + o, y + 44, 93, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, b, 239 + o, y + 44, 150, 0, 0, 0, 0, 1, false);
}
static void draw_computer_details(cairo_t *cr, double y) {
	if (drive_sel >= 0 && drive_sel < n_drives) { draw_drive_details(cr, y, &drives[drive_sel]); return; }
	blit_icon(cr, "computer", 2, y + 3, 64);
	char mem[32]; snprintf(mem, sizeof mem, "%.2f GB", pc_mem);
	const char *lab[3] = { "", "Processor:", "Memory:" };
	ui_text(cr, ui_font, pc_host, 82, y + 8, 120, 0, 0, 0, 0, 1, false);
	int hw = ui_text_width(ui_font, pc_host);
	ui_text(cr, ui_font, "Workgroup:", 82 + hw + 8, y + 8, 80, 0, 0.45, 0.45, 0.50, 1, false);
	ui_text(cr, ui_font, "WORKGROUP", 82 + hw + 8 + 70, y + 8, 100, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, lab[1], 82, y + 25, 78, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, pc_cpu, 168, y + 25, G.w - 190, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, lab[2], 82, y + 42, 78, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, mem, 168, y + 42, 120, 0, 0, 0, 0, 1, false);
}

static void computer_open(int i) { if (i >= 0 && i < n_drives) nav_to(drives[i].mount, true); }
static bool computer_press(double x, double y, uint32_t t) {
	for (int gi = 0; gi < n_groups && gi < 40; gi++) if (group_r[gi].w > 0 && x >= group_r[gi].x && x < group_r[gi].x + group_r[gi].w && y >= group_r[gi].y && y < group_r[gi].y + group_r[gi].h) { group_open[gi] = !group_open[gi]; return true; }
	static uint32_t last_t; static int last_i = -1;
	for (int i = 0; i < n_drives; i++) if (drive_r[i].w > 0 && inr(drive_r[i], x, y)) {
		bool dbl = last_i == i && (t == 0 || t - last_t < (uint32_t)ui_double_click_ms());
		drive_sel = i; last_i = i; last_t = t;
		if (dbl) { last_i = -1; computer_open(i); }
		return true;
	}
	drive_sel = -1; last_i = -1; return true;
}

static void draw_list(cairo_t *cr) {
	if (computer) { draw_computer_list(cr); return; }
	struct rect L = list_rect();
	double hy = TOP_H + CB_H;
	if (ui_classic()) cairo_set_source_rgb(cr, 1, 1, 1); else if (ui_dark()) cairo_set_source_rgb(cr, DK_BG); else cairo_set_source_rgb(cr, LIGHT_BG); cairo_rectangle(cr, NAV_W + 2, hy, LIST_R - NAV_W - 2, G.h - hy - DET_H); cairo_fill(cr);
	bool sb = need_sb();
	double right = LIST_R - (sb && view_mode != V_LIST ? SB_W : 0);
	/* column headers: in Details they size the columns; in the other views they only sort */
	double x = NAV_W + 2;
	for (int c = 0; c < NCOLS; c++) {
		if (!col_show[c]) continue;
		double w = c == LASTC ? fmax(col_w[c], right - x) : col_w[c];
		bool sorted = hdr_sortable(c) && hdr_sort(c) == sort_col, hot = hover_hdr == c;
		bool vsh = !ui_classic() && !ui_dark() && ui_vstyle_control(cr, "controls/header", sorted ? (hot ? 4 : 3) : hot ? 1 : 0, x, hy, w, HDR_H);   /* an imported visual style's header */
		if (vsh) {}
		else if (ui_classic()) ui_button_frame(cr, x, hy, w, HDR_H, 0);   /* classic: raised header buttons */
		else {
		cairo_pattern_t *g = cairo_pattern_create_linear(0, hy, 0, hy + HDR_H);
		if (ui_dark()) { if (sorted || hot) { cairo_pattern_add_color_stop_rgb(g, 0, 0.17, 0.27, 0.40); cairo_pattern_add_color_stop_rgb(g, 1, 0.12, 0.21, 0.33); } else { cairo_pattern_add_color_stop_rgb(g, 0, DK_HDR1); cairo_pattern_add_color_stop_rgb(g, 1, DK_HDR2); } }
		else if (sorted) { cairo_pattern_add_color_stop_rgb(g, 0, 225 / 255.0, 241 / 255.0, 249 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 214 / 255.0, 234 / 255.0, 247 / 255.0); }
		else if (hot) { cairo_pattern_add_color_stop_rgb(g, 0, 235 / 255.0, 245 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 222 / 255.0, 237 / 255.0, 250 / 255.0); }
		else { cairo_pattern_add_color_stop_rgb(g, 0, 252 / 255.0, 252 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 241 / 255.0, 242 / 255.0, 244 / 255.0); }
		cairo_set_source(cr, g); cairo_rectangle(cr, x, hy, w, HDR_H - 1); cairo_fill(cr); cairo_pattern_destroy(g);
		if (sorted) { cairo_set_source_rgb(cr, 0.62, 0.80, 0.93); cairo_rectangle(cr, x, hy + HDR_H - 2, w, 1); cairo_fill(cr); }
		}
		if (!ui_classic() && !vsh) { if (ui_dark()) cairo_set_source_rgb(cr, DK_LINE); else cairo_set_source_rgb(cr, 229 / 255.0, 229 / 255.0, 229 / 255.0); cairo_rectangle(cr, x + w - 1, hy + 2, 1, HDR_H - 5); cairo_fill(cr); }
		ui_text(cr, ui_font, CNAME(c), x + 6, hy + 3, w - 12, 0, 0, 0, 0, 1, false);
		if (sorted && vsh && ui_vstyle_glyph(cr, "controls/header_sort", sort_asc ? 0 : 1, x, hy - 1, w, 8)) {}   /* the style's sort arrow */
		else if (sorted) {
			cairo_set_source_rgb(cr, 0.42, 0.55, 0.72);
			double ax = x + w / 2;
			if (sort_asc) { cairo_move_to(cr, ax - 3, hy + 4); cairo_line_to(cr, ax + 3, hy + 4); cairo_line_to(cr, ax, hy + 1); }
			else { cairo_move_to(cr, ax - 3, hy + 2); cairo_line_to(cr, ax + 3, hy + 2); cairo_line_to(cr, ax, hy + 5); }
			cairo_close_path(cr); cairo_fill(cr);
		}
		x += w;
	}
	if (ui_classic() && x < LIST_R) ui_button_frame(cr, x, hy, LIST_R - x, HDR_H, 0);
	if (!ui_classic()) { if (ui_dark()) cairo_set_source_rgb(cr, DK_LINE); else cairo_set_source_rgb(cr, 213 / 255.0, 213 / 255.0, 213 / 255.0); cairo_rectangle(cr, NAV_W + 2, hy + HDR_H - 1, LIST_R - NAV_W - 2, 1); cairo_fill(cr); }
	/* the items */
	cairo_save(cr);
	cairo_rectangle(cr, L.x, L.y, right - L.x, L.h - (view_mode == V_LIST && sb ? SB_W : 0)); cairo_clip(cr);
	if (!n_vis) ui_text(cr, ui_font, status_msg[0] ? status_msg : search[0] ? "No items match your search." : bn_view_dev() ? "Drag files to this folder to add them to the disc." : "This folder is empty.", L.x, L.y + 12, right - L.x, 1, 0.15, 0.15, 0.15, 1, false);        /* centred, as in Vista */
	cairo_translate(cr, L.x - scroll_x, L.y - scroll_y);
	for (int gi = 0; gi < n_glay; gi++) {                                     /* group headers */
		struct grp_lay *g = &glay[gi];
		if (g->r.y + g->r.h < scroll_y || g->r.y > scroll_y + L.h) continue;
		char cnt[24]; snprintf(cnt, sizeof cnt, "(%d)", g->count);
		int tw = ui_text_width(ui_font_bold, g->label), cwid = ui_text_width(ui_font, cnt);
		if (ui_classic()) { char t[300]; snprintf(t, sizeof t, "%s %s", g->label, cnt); classic_group_head(cr, t, PADX + 2, g->r.y + 8, right - L.x - PADX, true); continue; }
		ui_text(cr, ui_font_bold, g->label, PADX + 2, g->r.y + 8, right - L.x - 20, 0, HDG, 1, false);
		ui_text(cr, ui_font, cnt, PADX + 8 + tw, g->r.y + 8, 60, 0, 0.45, 0.45, 0.45, 1, false);
		if (ui_dark()) cairo_set_source_rgb(cr, 0.22, 0.32, 0.46); else cairo_set_source_rgb(cr, 0.80, 0.85, 0.92); cairo_rectangle(cr, PADX + 16 + tw + cwid, g->r.y + 17, fmax(0, right - L.x - (PADX + 16 + tw + cwid) - 14), 1); cairo_fill(cr);
	}
	for (int v = 0; v < n_vis; v++) {
		struct rect r = lay[v].r;
		if (r.y + r.h < scroll_y || r.y > scroll_y + L.h || r.x + r.w < scroll_x || r.x > scroll_x + L.w) continue;
		draw_item(cr, &ents[vis[v]], r, v);
	}
	if (band) {
		double x0 = fmin(band_x0, band_x1), y0 = fmin(band_y0, band_y1), w = fabs(band_x1 - band_x0), h = fabs(band_y1 - band_y0);
		cairo_set_source_rgba(cr, 0.35, 0.60, 0.95, 0.25); cairo_rectangle(cr, x0, y0, w, h); cairo_fill(cr);
		cairo_set_source_rgba(cr, 0.20, 0.45, 0.85, 0.85); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x0 + 0.5, y0 + 0.5, w, h); cairo_stroke(cr);
	}
	cairo_restore(cr);
	if (view_mode == V_DETAILS) {                                             /* faint column dividers down the list */
		x = NAV_W + 2;
		for (int c = 0; c < 4; c++) { x += CW(c); if (ui_dark()) cairo_set_source_rgba(cr, DK_LINE, 0.6); else cairo_set_source_rgba(cr, 240 / 255.0, 240 / 255.0, 240 / 255.0, 0.8); cairo_rectangle(cr, x - 1, L.y, 1, L.h); cairo_fill(cr); }
	}
	if (sb) {
		struct rect s = sb_rect();
		if (view_mode == V_LIST) {
			cairo_save(cr);
			cairo_translate(cr, s.x, s.y + SB_W); cairo_rotate(cr, -M_PI / 2);                   /* the vertical bar, turned on its side */
			ui_scrollbar_v(cr, 0, 0, s.w, sb_thumb_pos(), sb_thumb(), false);
			cairo_restore(cr);
		} else ui_scrollbar_v(cr, s.x, s.y, s.h, sb_thumb_pos(), sb_thumb(), false);
	}
}

static int n_selected(void);
static struct entry *only_selected(void);
/* the Preview pane: a picture, the start of a text file, or the big icon of whatever is selected */
static void draw_preview(cairo_t *cr) {
	if (!prev_pane) return;
	double x = LIST_R, y = TOP_H + CB_H, w = PREV_W, h = G.h - y - DET_H;
	bool dk = ui_dark();
	if (dk) cairo_set_source_rgb(cr, DK_BG); else cairo_set_source_rgb(cr, LIGHT_BG); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
	if (dk) cairo_set_source_rgb(cr, DK_LINE); else cairo_set_source_rgb(cr, 167 / 255.0, 186 / 255.0, 197 / 255.0); cairo_rectangle(cr, x, y, 1, h); cairo_fill(cr);
	if (!dk) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 1, y, 1, h); cairo_fill(cr); }
	cairo_save(cr); cairo_rectangle(cr, x + 2, y, w - 2, h); cairo_clip(cr);
	int ns = n_selected();
	struct entry *e = only_selected();
	if (ns == 0) ui_text(cr, ui_font, "Select a file to preview.", x + 10, y + h / 2 - 8, w - 20, 1, 0.45, 0.45, 0.45, 1, false);
	else if (ns > 1) { char b[48]; snprintf(b, sizeof b, "%d items selected", ns); ui_text(cr, ui_font, b, x + 10, y + h / 2 - 8, w - 20, 1, 0.35, 0.35, 0.35, 1, false); }
	else if (e) {
		bool done = false;
		if (!e->dir && !strcmp(e->icon, "image")) {
			cairo_surface_t *t = thumb_get(e);
			if (t) {
				double sw = cairo_image_surface_get_width(t), sh = cairo_image_surface_get_height(t), k = fmin((w - 28) / sw, (h - 40) / sh);
				if (k > 1.6) k = 1.6;                                             /* the thumbnail is at most 256 px: do not stretch it far */
				cairo_save(cr); cairo_translate(cr, x + (w - sw * k) / 2, y + 14 + (h - 40 - sh * k) / 2); cairo_scale(cr, k, k);
				ui_paint_best(cr, t, 1); cairo_restore(cr);
				done = true;
			}
		} else if (!e->dir && !strcmp(e->icon, "text") && e->size < 2 * 1024 * 1024) {
			static char *lines[40], *cached_path; static int n_lines;
			if (!cached_path || strcmp(cached_path, e->path)) {
				for (int i = 0; i < n_lines; i++) g_free(lines[i]);
				n_lines = 0; g_free(cached_path); cached_path = g_strdup(e->path);
				FILE *f = fopen(e->path, "r");
				char buf[256];
				while (f && n_lines < 40 && fgets(buf, sizeof buf, f)) { buf[strcspn(buf, "\r\n")] = 0; lines[n_lines++] = g_strdup(buf); }
				if (f) fclose(f);
			}
			for (int i = 0; i < n_lines && 14 + i * 16 < h - 20; i++) ui_text(cr, ui_font, lines[i], x + 12, y + 12 + i * 16, w - 24, 0, 0.15, 0.15, 0.15, 1, false);
			done = true;
		}
		if (!done) {
			blit_icon(cr, e->icon, x + (w - 96) / 2.0, y + h / 2 - 90, 96);
			ui_text(cr, ui_font_bold, shown_name(e), x + 10, y + h / 2 + 22, w - 20, 1, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, e->type ? e->type : "", x + 10, y + h / 2 + 42, w - 20, 1, 0.4, 0.4, 0.4, 1, false);
		}
	}
	cairo_restore(cr);
}

static void draw_chooser(cairo_t *cr);
/* the details pane: the shell's own horizontal gradient (shellstyle.dll), the top shadow (aero.msstyles) and the ribbons
   (measured on the VM); the classic schemes paint it plain face */
static void det_bg(cairo_t *cr, double y) {
	if (m48) { band48(cr, 0, y, G.w, DET_H); return; }
	if (ui_classic()) { ui_set_face(cr); cairo_rectangle(cr, 0, y, G.w, DET_H); cairo_fill(cr); return; }
	if (ui_dark()) {                                    /* dark: Media Center's black, lit a little from the top, a thin line above */
		cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + DET_H);
		cairo_pattern_add_color_stop_rgb(g, 0, 0.17, 0.17, 0.18); cairo_pattern_add_color_stop_rgb(g, 0.4, 0.10, 0.10, 0.11); cairo_pattern_add_color_stop_rgb(g, 1, 0.04, 0.04, 0.05);
		cairo_set_source(cr, g); cairo_rectangle(cr, 0, y, G.w, DET_H); cairo_fill(cr); cairo_pattern_destroy(g);
		cairo_set_source_rgb(cr, DK_LINE); cairo_rectangle(cr, 0, y, G.w, 1); cairo_fill(cr);
		return;
	}
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, G.w, 0);
	cairo_pattern_add_color_stop_rgb(g, 0, 244 / 255.0, 252 / 255.0, 1); cairo_pattern_add_color_stop_rgb(g, 0.5, 236 / 255.0, 251 / 255.0, 254 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 187 / 255.0, 217 / 255.0, 240 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, y, G.w, DET_H); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_surface_t *sh = icon("paneshadow", 0);
	if (sh) { cairo_save(cr); cairo_rectangle(cr, 0, y, G.w, DET_H); cairo_clip(cr); cairo_translate(cr, 0, y); cairo_scale(cr, G.w / (double)cairo_image_surface_get_width(sh), 1); cairo_set_source_surface(cr, sh, 0, 0); cairo_paint(cr); cairo_restore(cr); }
	cairo_surface_t *sw = icon("swoosh", 0);
	if (sw) { cairo_save(cr); cairo_rectangle(cr, 0, y, G.w, DET_H); cairo_clip(cr); cairo_set_source_surface(cr, sw, G.w - cairo_image_surface_get_width(sw), y); cairo_paint(cr); cairo_restore(cr); }
}
static void draw_details_48(cairo_t *cr);
static void draw_details(cairo_t *cr) {
	if (chooser) { draw_chooser(cr); return; }
	if (crb) return;
	if (crx) {                                          /* Crystal: a glossy grey status bar; the details are in the band */
		double y = G.h - DET_H; char t[96]; int ns = 0;
		cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + DET_H);
		cairo_pattern_add_color_stop_rgb(g, 0, 0.96, 0.97, 0.98); cairo_pattern_add_color_stop_rgb(g, 0.48, 0.86, 0.87, 0.90); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.76, 0.78, 0.82); cairo_pattern_add_color_stop_rgb(g, 1, 0.88, 0.90, 0.93);
		cairo_set_source(cr, g); cairo_rectangle(cr, 0, y, G.w, DET_H); cairo_fill(cr); cairo_pattern_destroy(g);
		cairo_set_source_rgb(cr, 0.52, 0.55, 0.60); cairo_rectangle(cr, 0, y, G.w, 1); cairo_fill(cr);
		if (computer) ns = drive_sel >= 0; else for (int i = 0; i < n_ents; i++) ns += ents[i].sel;
		int all = computer ? n_drives : n_vis;
		if (ns) snprintf(t, sizeof t, "%d item%s selected", ns, ns == 1 ? "" : "s"); else snprintf(t, sizeof t, "%d item%s", all, all == 1 ? "" : "s");
		ui_text(cr, ui_font, t, 6, y + 3, G.w - 160, 0, 0, 0, 0, 1, false);
		blit_icon(cr, computer ? "computer" : folder_icon_for(cwd), G.w - 132, y + 4, 16);
		char *bn = computer ? g_strdup("Computer") : in_trash() ? g_strdup("Recycle Bin") : g_path_get_basename(cwd);
		ui_text(cr, ui_font, bn, G.w - 112, y + 3, 106, 0, 0, 0, 0, 1, false); g_free(bn);
		return;
	}
	if (!det_pane) return;
	if (m48) { draw_details_48(cr); return; }
	double y = G.h - DET_H;
	cairo_surface_t *tp = !ui_dark() && !lhx && ui_scheme() == UI_SCHEME_AERO ? ui_vstyle_part(theme_kind("glass/details"), NULL, NULL) : NULL;
	if (tp) {                                           /* a Vista theme's own pane, as wide as the window */
		cairo_save(cr); cairo_rectangle(cr, 0, y, G.w, DET_H); cairo_clip(cr); cairo_translate(cr, 0, y); cairo_scale(cr, G.w / (double)cairo_image_surface_get_width(tp), DET_H / (double)cairo_image_surface_get_height(tp));
		cairo_set_source_surface(cr, tp, 0, 0); cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD); cairo_paint(cr); cairo_restore(cr);
		ui_band_text(!theme_text_dark("glass.details_text")); details_at(cr, y); ui_band_text(false);
		return;
	}
	det_bg(cr, y);
	details_at(cr, y);
}
static void details_at(cairo_t *cr, double y) {
	bool computer_pane = computer;
	if (computer_pane) { draw_computer_details(cr, y); return; }
	int ns = 0; struct entry *one = NULL;
	for (int i = 0; i < n_ents; i++) if (ents[i].sel) { ns++; one = &ents[i]; }
	if (ns == 1 && one && !one->dir && !strcmp(one->icon, "image")) {                  /* a picture: its thumbnail and properties, as Vista lays them out */
		cairo_surface_t *t = thumb_get(one);
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, 11, y + 8, 72, 54); cairo_fill(cr);
		if (t) { double sw = cairo_image_surface_get_width(t), sh = cairo_image_surface_get_height(t), k = fmin(70 / sw, 52 / sh); cairo_save(cr); cairo_translate(cr, 11 + (72 - sw * k) / 2, y + 8 + (54 - sh * k) / 2); cairo_scale(cr, k, k); ui_paint_best(cr, t, 1); cairo_restore(cr); }
		char *bn = g_path_get_basename(one->name); char *dot = strrchr(bn, '.'); if (dot) *dot = 0;
		ui_text(cr, ui_font, bn, 106, y + 6, 130, 0, 0, 0, 0, 1, false); g_free(bn);
		ui_text(cr, ui_font, one->type ? one->type : "", 106, y + 24, 130, 0, 0.3, 0.3, 0.3, 1, false);
		gint iw = 0, ih = 0; char dm[48] = "";
		if (gdk_pixbuf_get_file_info(one->path, &iw, &ih)) snprintf(dm, sizeof dm, "%d x %d", iw, ih);
		ui_text(cr, ui_font, "Dimensions:", 106, y + 42, 70, 0, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, dm, 106 + 70, y + 42, 100, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "Tags:", 130, y + 6, 108, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, "Add a tag", 243, y + 6, 150, 0, 0.5, 0.5, 0.55, 1, false);
		ui_text(cr, ui_font, "Rating:", 130, y + 24, 108, 2, 0.45, 0.45, 0.50, 1, false);
		for (int k = 0; k < 5; k++) {                                                   /* five empty stars */
			double sx = 249 + k * 16, sy = y + 31; cairo_new_path(cr);
			for (int v = 0; v < 10; v++) { double a = -M_PI / 2 + v * M_PI / 5, rr = v % 2 ? 3.2 : 7; double px2 = sx + cos(a) * rr, py2 = sy + sin(a) * rr; if (v) cairo_line_to(cr, px2, py2); else cairo_move_to(cr, px2, py2); }
			cairo_close_path(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.65, 0.65, 0.68); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		}
		ui_text(cr, ui_font, "Authors:", 340, y + 6, 107, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, "Add an author", 454, y + 6, 150, 0, 0.5, 0.5, 0.55, 1, false);
		char dc[64]; time_t tk = entry_taken(one); struct tm tm; localtime_r(&tk, &tm); strftime(dc, sizeof dc, "%x %H:%M", &tm);
		ui_text(cr, ui_font, "Date created:", 340, y + 24, 107, 2, 0.45, 0.45, 0.50, 1, false); ui_text(cr, ui_font, dc, 454, y + 24, 150, 0, 0, 0, 0, 1, false);
		return;
	}
	if (ns == 1) {
		blit_icon(cr, one->icon, 2, y + 3, 64);
		ui_text(cr, ui_font_bold, shown_name(one), 82, y + 6, G.w - 110, 0, 0, 0, 0, 1, false);
		char b[96], t[64]; struct tm tm; localtime_r(&one->mtime, &tm); strftime(t, sizeof t, "%x %H:%M", &tm);
		snprintf(b, sizeof b, "%s", one->type ? one->type : "");
		ui_text(cr, ui_font, b, 82, y + 24, G.w - 110, 0, 0.3, 0.3, 0.3, 1, false);
		char sz[48] = "";
		if (!one->dir) fmt_size(one->size, sz, sizeof sz);
		char line[200]; snprintf(line, sizeof line, "Date modified: %s%s%s", t, one->dir ? "" : "    Size: ", sz);
		ui_text(cr, ui_font, line, 82, y + 40, G.w - 110, 0, 0.3, 0.3, 0.3, 1, false);
	} else {
		blit_icon(cr, folder_icon_for(cwd), 2, y + 3, 64);
		char b[64];
		if (ns > 1) snprintf(b, sizeof b, "%d items selected", ns);
		else snprintf(b, sizeof b, "%d item%s", n_vis, n_vis == 1 ? "" : "s");
		ui_text(cr, ui_font, b, 82, y + 6, G.w - 110, 0, 0, 0, 0, 1, false);
	}
}

static void dlg_draw(cairo_t *cr);
static bool confirm_mode, confirm_perm, confirm_started;
static bool dlgw_active(void);
static void dlgw_sync(void);
static bool props_mode;                                  /* this process is a Properties window */
static void draw_props_window(cairo_t *cr);
