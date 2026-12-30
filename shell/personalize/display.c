/* wayhorn-personalize: Display Settings, Desktop Icon Settings and DPI Scaling.
 * Part of shell/personalize.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- Display Settings (desk.cpl), measured in the VM: client 461 x 444. The monitors come from the compositor through
 * wlr-output-management (shell/outman.c, the protocol wlr-randr uses); Apply sends the new layout and opens Vista's
 * "Do you want to keep these display settings?" box, which puts the old layout back after 15 seconds unless Yes is pressed.
 * Advanced Settings... is the Monitor tab with the refresh rate. ---------- */
static struct om_head dh[OM_MAX_HEADS], dh0[OM_MAX_HEADS];        /* being edited, and as the compositor has it */
static int dn, dsel, d_order[OM_MAX_HEADS];                       /* d_order: the monitor numbers (the main monitor is 1) */
static char d_primary[64], d_primary0[64];
static int d_drag = -1, d_res_drag = -1; static double d_grab_x, d_grab_y; static bool d_moved;
static bool d_list_open;
static pid_t d_keep_pid; static bool d_close_after;
static struct { double x, y, s, ox, oy; } d_map;                   /* desktop -> preview */

static void d_primary_read(char *out, size_t n) {
	out[0] = 0;
	const char *home = getenv("HOME"); char p[600];
	snprintf(p, sizeof p, "%s/.config/wayhorn/primary-output", home ? home : ".");
	FILE *f = fopen(p, "r");
	if (!f) {
		const char *rt = getenv("XDG_RUNTIME_DIR"), *wd = getenv("WAYLAND_DISPLAY");
		snprintf(p, sizeof p, "%s/wayhorn-primary-output.%s", rt ? rt : "/tmp", wd ? wd : "wayland-0");
		f = fopen(p, "r");
	}
	if (f) { if (fgets(out, (int)n, f)) out[strcspn(out, "\r\n")] = 0; fclose(f); }
}
static int d_lw(const struct om_head *h) {                          /* the size on the desktop: the mode, rotated and scaled */
	int w = h->cur >= 0 ? h->modes[h->cur].w : 1024, hh = h->cur >= 0 ? h->modes[h->cur].h : 768;
	if (h->transform & 1) { int t = w; w = hh; hh = t; }
	return (int)lround(w / (h->scale > 0 ? h->scale : 1));
}
static int d_lh(const struct om_head *h) {
	int w = h->cur >= 0 ? h->modes[h->cur].w : 1024, hh = h->cur >= 0 ? h->modes[h->cur].h : 768;
	if (h->transform & 1) { int t = w; w = hh; hh = t; }
	return (int)lround(hh / (h->scale > 0 ? h->scale : 1));
}
static void d_number(void) {                                       /* the main monitor first, then left to right */
	for (int i = 0; i < dn; i++) d_order[i] = i;
	for (int i = 0; i < dn; i++) for (int j = i + 1; j < dn; j++) {
		const struct om_head *a = &dh[d_order[i]], *b = &dh[d_order[j]];
		bool swap = !strcmp(b->name, d_primary) || (strcmp(a->name, d_primary) && (b->x < a->x || (b->x == a->x && b->y < a->y)));
		if (swap) { int t = d_order[i]; d_order[i] = d_order[j]; d_order[j] = t; }
	}
}
static int d_num_of(int head) { for (int i = 0; i < dn; i++) if (d_order[i] == head) return i + 1; return head + 1; }
static void d_load(void) {
	dn = om_read(dh, OM_MAX_HEADS);
	memcpy(dh0, dh, sizeof dh);
	d_primary_read(d_primary, sizeof d_primary);
	if (!d_primary[0] && dn) snprintf(d_primary, sizeof d_primary, "%s", dh[0].name);
	snprintf(d_primary0, sizeof d_primary0, "%s", d_primary);
	d_number();
	if (dsel >= dn) dsel = 0;
	if (dn) dsel = d_order[0];
}
static bool d_changed(void) {
	if (strcmp(d_primary, d_primary0)) return true;
	for (int i = 0; i < dn; i++) if (dh[i].enabled != dh0[i].enabled || dh[i].cur != dh0[i].cur || dh[i].x != dh0[i].x || dh[i].y != dh0[i].y || fabs(dh[i].scale - dh0[i].scale) > 0.004) return true;
	return false;
}
static void goto_display(void) {
	page = PAGE_DISPLAY;
	goto_mouse_images();
	d_load();
	xdg_toplevel_set_title(G.top, "Display Settings");
}
/* the resolutions a monitor offers, smallest first (each size once) */
static int d_sizes(const struct om_head *h, int sz[][2], int max) {
	int n = 0;
	for (int i = 0; i < h->n_modes; i++) {
		bool seen = false;
		for (int k = 0; k < n; k++) if (sz[k][0] == h->modes[i].w && sz[k][1] == h->modes[i].h) seen = true;
		if (!seen && n < max) { sz[n][0] = h->modes[i].w; sz[n][1] = h->modes[i].h; n++; }
	}
	for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++)
		if ((long)sz[j][0] * sz[j][1] < (long)sz[i][0] * sz[i][1] || ((long)sz[j][0] * sz[j][1] == (long)sz[i][0] * sz[i][1] && sz[j][0] < sz[i][0])) { int a = sz[i][0], b = sz[i][1]; sz[i][0] = sz[j][0]; sz[i][1] = sz[j][1]; sz[j][0] = a; sz[j][1] = b; }
	return n;
}
static void d_set_size(struct om_head *h, int w, int hh) {        /* that size at the current refresh rate if it has it, else its highest */
	int want = h->cur >= 0 ? h->modes[h->cur].refresh : 0, best = -1;
	for (int i = 0; i < h->n_modes; i++) {
		if (h->modes[i].w != w || h->modes[i].h != hh) continue;
		if (best < 0 || (h->modes[i].refresh == want) || (h->modes[best].refresh != want && h->modes[i].refresh > h->modes[best].refresh)) best = i;
	}
	if (best >= 0) h->cur = best;
}
/* place a monitor that was dragged next to the nearest one, edges touching, so the desktop has no gaps or overlaps */
static void d_snap(int k) {
	struct om_head *a = &dh[k];
	int aw = d_lw(a), ah = d_lh(a), best = -1; double bd = 1e18; int bx = a->x, by = a->y;
	for (int i = 0; i < dn; i++) {
		if (i == k || !dh[i].enabled) continue;
		const struct om_head *b = &dh[i]; int bw = d_lw(b), bh = d_lh(b);
		int cand[4][2] = { { b->x - aw, a->y }, { b->x + bw, a->y }, { a->x, b->y - ah }, { a->x, b->y + bh } };
		for (int c = 0; c < 4; c++) {
			int cx = cand[c][0], cy = cand[c][1];
			if (c < 2) { if (cy > b->y + bh - 1) cy = b->y + bh - 1; if (cy + ah < b->y + 1) cy = b->y - ah + 1; }   /* keep some edge shared */
			else { if (cx > b->x + bw - 1) cx = b->x + bw - 1; if (cx + aw < b->x + 1) cx = b->x - aw + 1; }
			double d = (cx - a->x) * (double)(cx - a->x) + (cy - a->y) * (double)(cy - a->y);
			bool clash = false;                                      /* never on top of another monitor */
			for (int j = 0; j < dn; j++) { if (j == k || !dh[j].enabled) continue; if (cx < dh[j].x + d_lw(&dh[j]) && cx + aw > dh[j].x && cy < dh[j].y + d_lh(&dh[j]) && cy + ah > dh[j].y) clash = true; }
			if (!clash && d < bd) { bd = d; bx = cx; by = cy; best = i; }
		}
	}
	if (best >= 0) { a->x = bx; a->y = by; }
	int minx = 1 << 30, miny = 1 << 30;                             /* the desktop starts at 0,0 */
	for (int i = 0; i < dn; i++) if (dh[i].enabled) { if (dh[i].x < minx) minx = dh[i].x; if (dh[i].y < miny) miny = dh[i].y; }
	if (minx != 1 << 30) for (int i = 0; i < dn; i++) { dh[i].x -= minx; dh[i].y -= miny; }
}
/* the preview: 417 x 141 at (22, 67); one monitor is Vista's fixed 103 x 83 box, several are drawn to scale */
#define DPX 22
#define DPY 67
#define DPW 417
#define DPH 141
static struct rect d_box(int i) {
	if (dn <= 1) return (struct rect){ DPX + (DPW - 103) / 2.0, DPY + (DPH - 83) / 2.0, 103, 83 };
	const struct om_head *h = &dh[i];
	return (struct rect){ d_map.ox + (h->x - d_map.x) * d_map.s, d_map.oy + (h->y - d_map.y) * d_map.s, d_lw(h) * d_map.s, d_lh(h) * d_map.s };
}
static void d_layout_map(void) {
	int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
	for (int i = 0; i < dn; i++) {                                 /* a monitor that is off sits to the right of the others */
		struct om_head *h = &dh[i];
		if (!h->enabled && d_drag != i) { int r = 0; for (int j = 0; j < dn; j++) if (dh[j].enabled && dh[j].x + d_lw(&dh[j]) > r) r = dh[j].x + d_lw(&dh[j]); h->x = r + 200; h->y = 0; }
		if (h->x < x0) x0 = h->x; if (h->y < y0) y0 = h->y;
		if (h->x + d_lw(h) > x1) x1 = h->x + d_lw(h); if (h->y + d_lh(h) > y1) y1 = h->y + d_lh(h);
	}
	double s = fmin((DPW - 40.0) / fmax(1, x1 - x0), (DPH - 30.0) / fmax(1, y1 - y0));
	d_map.s = s; d_map.x = x0; d_map.y = y0;
	d_map.ox = DPX + (DPW - (x1 - x0) * s) / 2; d_map.oy = DPY + (DPH - (y1 - y0) * s) / 2;
}
static void d_label(char *out, size_t n, int i, bool numbered) {
	const struct om_head *h = &dh[i];
	char mon[200];
	if (h->make[0] || h->model[0]) snprintf(mon, sizeof mon, "%s%s%s", h->make, h->make[0] && h->model[0] ? " " : "", h->model);
	else snprintf(mon, sizeof mon, "%s", h->description[0] ? h->description : "Generic Monitor");
	if (numbered) snprintf(out, n, "%d. %s on %s%s", d_num_of(i), mon, h->name, !strcmp(h->name, d_primary) ? " (Default Monitor)" : "");
	else snprintf(out, n, "%s on %s", mon, h->name);
}
static void draw_display(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	{ double tw = round(ui_text_width(PFONT, "Monitor") + 18);           /* the tab page runs from y 27 to 406, as the VM's */
	  ui_tab_page(cr, 6, 27, W - 14, H - 64);
	  ui_tab_selected(cr, 6, 8, tw, 27);
	  ctext(cr, "Monitor", 6, 10, tw, 0x000000); }
	if (!dn) {
		text(cr, "The compositor does not report its monitors (wlr-output-management).", 22, 80, W - 44, 0x000000);
		dlg_button(cr, W - 242, H - 29, 73, "OK", hover == 507, true, true);
		dlg_button(cr, W - 161, H - 29, 73, "Cancel", hover == 508, false, true);
		return;
	}
	if (ui_classic()) { ui_set_face(cr); cairo_rectangle(cr, DPX, DPY, DPW, DPH); cairo_fill(cr); ui_classic_field(cr, DPX - 2, DPY - 2, DPW + 4, DPH + 4, false); }
	else { cairo_set_source_rgb(cr, 240 / 255.0, 240 / 255.0, 240 / 255.0); cairo_rectangle(cr, DPX, DPY, DPW, DPH); cairo_fill(cr); }
	if (dn > 1) text(cr, "Drag the icons to match your monitors.", DPX + 4, DPY - 20, 300, 0x000000);
	if (dn > 1) d_layout_map();
	for (int k = 0; k <= dn; k++) {                                /* the others, then the selected one on top */
		int i = k < dn ? k : dsel;
		if ((k < dn && i == dsel) || i >= dn) continue;
		struct rect b = d_box(i);
		bool sel = i == dsel, on = dh[i].enabled;
		if (sel) { ui_set_highlight(cr); if (!ui_classic()) cairo_set_source_rgb(cr, 51 / 255.0, 153 / 255.0, 1); cairo_rectangle(cr, b.x, b.y, b.w, b.h); cairo_fill(cr); }
		else { cairo_set_source_rgb(cr, 0.55, 0.55, 0.55); cairo_rectangle(cr, b.x, b.y, b.w, b.h); cairo_fill(cr); }
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, b.x + 4, b.y + 4, b.w - 8, b.h - 8); cairo_fill(cr);
		if (on) cairo_set_source_rgb(cr, 0, 0, 0); else cairo_set_source_rgb(cr, 0.75, 0.75, 0.75);   /* a monitor that is off is pale */
		cairo_rectangle(cr, b.x + 5, b.y + 5, b.w - 10, b.h - 10); cairo_fill(cr);
		char nb[4]; snprintf(nb, sizeof nb, "%d", d_num_of(i));
		int fs = (int)fmax(10, fmin(48, (b.h - 10) * 0.62));
		char font[48]; snprintf(font, sizeof font, "Segoe UI Bold %dpx", fs);
		ui_text(cr, font, nb, b.x, b.y + (b.h - fs * 1.35) / 2, b.w, 1, on ? 1 : 0.45, on ? 1 : 0.45, on ? 1 : 0.45, 1, false);
	}
	char lab[300];
	double y = 217;
	if (dn > 1) {                                                  /* the monitor list, then its two check boxes */
		d_label(lab, sizeof lab, dsel, true);
		ui_combo_frame(cr, 22, y - 3, W - 44, 23, true, hover == 945, d_list_open);
		text(cr, lab, 28, y + 1, W - 80, 0x000000);
		bool prim = !strcmp(dh[dsel].name, d_primary);
		ui_checkbox(cr, 24, y + 31, prim, !prim && dh[dsel].enabled, hover == 946, false);
		ui_text_mn(cr, PFONT, "This is my &main monitor", 42, y + 29, 300, 0, prim || !dh[dsel].enabled ? 0.55 : 0, prim || !dh[dsel].enabled ? 0.55 : 0, prim || !dh[dsel].enabled ? 0.55 : 0, 1, false);
		ui_checkbox(cr, 24, y + 52, dh[dsel].enabled, !prim, hover == 947, false);
		ui_text_mn(cr, PFONT, "&Extend the desktop onto this monitor", 42, y + 50, 300, 0, prim ? 0.55 : 0, prim ? 0.55 : 0, prim ? 0.55 : 0, 1, false);
	} else { d_label(lab, sizeof lab, dsel, false); text(cr, lab, 22, y, W - 44, 0x000000); }
	/* Resolution */
	const struct om_head *h = &dh[dsel];
	int sz[OM_MAX_MODES][2], ns = d_sizes(h, sz, OM_MAX_MODES), ci = 0;
	for (int i = 0; i < ns; i++) if (h->cur >= 0 && sz[i][0] == h->modes[h->cur].w && sz[i][1] == h->modes[h->cur].h) ci = i;
	ui_text_mn(cr, PFONT, "&Resolution:", 22, 294, 120, 0, 0, 0, 0, 1, false);
	text(cr, "Low", 22, 316, 40, 0x000000); text(cr, "High", 257, 316, 40, 0x000000);
	mo_drag = d_res_drag >= 0 ? 873 : -1;
	trackbar(cr, 55, 313, 189, ns > 1 ? ci / (double)(ns - 1) : 0, ns > 1 ? (ns < 12 ? ns : 12) : 2, h->enabled && ns > 1, 873);
	mo_drag = -1;
	char res[64]; if (h->cur >= 0) snprintf(res, sizeof res, "%d by %d pixels", h->modes[h->cur].w, h->modes[h->cur].h); else snprintf(res, sizeof res, "(off)");
	ui_text(cr, PFONT, res, 22, 352, 248, 1, 0, 0, 0, 1, false);
	text(cr, "Colors:", 316, 294, 90, 0x000000);
	ui_combo_frame(cr, 315, 311, 124, 22, true, false, false);
	text(cr, "Highest (32 bit)", 320, 314, 96, 0x000000);
	dlg_button(cr, 316, 375, 122, "Ad&vanced Settings...", hover == 948, false, dh[dsel].enabled);
	{ const char *lk = "How do I get the best display?"; int lw = ui_text_width(PFONT, lk);
	  if (ui_classic()) ui_text(cr, PFONT, lk, 22, 383, 260, 0, 0, 0, 0.5, 1, false); else ui_text(cr, PFONT, lk, 22, 383, 260, 0, 0, 0.4, 0.8, 1, false);
	  cairo_rectangle(cr, 22, 398, lw, 1); if (ui_classic()) cairo_set_source_rgb(cr, 0, 0, 0.5); else cairo_set_source_rgb(cr, 0, 0.4, 0.8); cairo_fill(cr); }
	dlg_button(cr, W - 242, H - 29, 73, "OK", hover == 507, true, !d_keep_pid);
	dlg_button(cr, W - 161, H - 29, 73, "Cancel", hover == 508, false, !d_keep_pid);
	dlg_button(cr, W - 80, H - 29, 73, "&Apply", hover == 509, false, d_changed() && !d_keep_pid);
	if (d_list_open) {                                             /* the monitor list, open */
		ui_list_box(cr, 22, y + 20, W - 44, dn * 17 + 4);
		for (int k = 0; k < dn; k++) {
			int i = d_order[k]; bool hv = hover == 950 + k;
			if (hv) { ui_set_highlight(cr); cairo_rectangle(cr, 24, y + 22 + k * 17, W - 48, 17); cairo_fill(cr); }
			d_label(lab, sizeof lab, i, true);
			ui_text(cr, PFONT, lab, 28, y + 23 + k * 17, W - 60, 0, hv, hv, hv, 1, false);
		}
	}
}
static int display_hit(double x, double y) {
	if (d_list_open) { for (int k = 0; k < dn; k++) if (inr(x, y, 22, 237 + k * 17, W - 44, 17)) return 950 + k; return 999; }
	if (inr(x, y, W - 242, H - 29, 73, 23)) return 507;
	if (inr(x, y, W - 161, H - 29, 73, 23)) return 508;
	if (inr(x, y, W - 80, H - 29, 73, 23)) return 509;
	if (!dn) return -1;
	for (int i = 0; i < dn; i++) { struct rect b = d_box(i); if (inr(x, y, b.x, b.y, b.w, b.h)) return 930 + i; }
	if (dn > 1 && inr(x, y, 22, 214, W - 44, 23)) return 945;
	if (dn > 1 && inr(x, y, 22, 245, 260, 18)) return 946;
	if (dn > 1 && inr(x, y, 22, 266, 260, 18)) return 947;
	if (inr(x, y, 316, 375, 122, 23)) return 948;
	if (inr(x, y, 22, 381, ui_text_width(PFONT, "How do I get the best display?"), 18)) return 949;
	if (inr(x, y, 50, 310, 199, 28)) return 873;
	return -1;
}
static void d_res_at(double x) {
	struct om_head *h = &dh[dsel];
	int sz[OM_MAX_MODES][2], ns = d_sizes(h, sz, OM_MAX_MODES);
	if (ns < 2) return;
	double v = fmin(1, fmax(0, (x - 55 - 5) / (189 - 10)));
	int k = (int)lround(v * (ns - 1));
	d_set_size(h, sz[k][0], sz[k][1]);
}
static const char *d_revert_path(void) {
	static char p[600]; const char *rt = getenv("XDG_RUNTIME_DIR"), *wd = getenv("WAYLAND_DISPLAY");
	snprintf(p, sizeof p, "%s/wayhorn-display-revert.%s", rt ? rt : "/tmp", wd ? wd : "wayland-0");
	return p;
}
static void d_primary_write(const char *name) {
	const char *home = getenv("HOME"); char p[600], d[600];
	snprintf(p, sizeof p, "%s/.config/wayhorn/primary-output", home ? home : ".");
	snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%s\n", name); fclose(f); }
	st_ipc("shell sync");                                          /* the taskbar, sidebar and icons move to it */
}
static void d_apply(bool then_close) {
	if (strcmp(d_primary, d_primary0)) { d_primary_write(d_primary); snprintf(d_primary0, sizeof d_primary0, "%s", d_primary); d_number(); }
	bool layout = false;
	for (int i = 0; i < dn; i++) if (dh[i].enabled != dh0[i].enabled || dh[i].cur != dh0[i].cur || dh[i].x != dh0[i].x || dh[i].y != dh0[i].y || fabs(dh[i].scale - dh0[i].scale) > 0.004) layout = true;
	if (!layout) { if (then_close) G.running = false; return; }
	FILE *f = fopen(d_revert_path(), "w");                         /* what the keep box puts back */
	if (f) {
		for (int i = 0; i < dn; i++) { const struct om_head *o = &dh0[i]; const struct om_mode *m = o->cur >= 0 ? &o->modes[o->cur] : NULL;
			fprintf(f, "%s %d %d %d %d %d %d %.4f %d\n", o->name, o->enabled, m ? m->w : 0, m ? m->h : 0, m ? m->refresh : 0, o->x, o->y, o->scale, o->transform); }
		fclose(f);
	}
	if (!om_apply(dh, dn, true) || !om_apply(dh, dn, false)) {      /* the monitor refuses it: nothing has changed */
		run("wayhorn-dialog --error --title='Display Settings' --text='The display settings could not be applied.' 2>/dev/null");
		memcpy(dh, dh0, sizeof dh);
		return;
	}
	d_close_after = then_close;
	char self[512]; ssize_t sn = readlink("/proc/self/exe", self, sizeof self - 1);
	if (sn <= 0) return;
	self[sn] = 0;
	pid_t pid = fork();
	if (pid == 0) { execl(self, self, "--page", "displaykeep", (char *)NULL); _exit(127); }
	d_keep_pid = pid;
}
static void display_click(int h) {
	if (d_list_open) { if (h >= 950 && h < 950 + dn) dsel = d_order[h - 950]; d_list_open = false; return; }
	if (d_keep_pid) return;                                        /* waiting for the keep box */
	if (h >= 930 && h < 930 + dn) {                                /* select, and maybe drag */
		dsel = h - 930;
		if (dn > 1) { struct rect b = d_box(dsel); d_drag = dsel; d_grab_x = px - b.x; d_grab_y = py - b.y; d_moved = false; }
	}
	else if (h == 945) d_list_open = true;
	else if (h == 946 && dh[dsel].enabled) snprintf(d_primary, sizeof d_primary, "%s", dh[dsel].name);
	else if (h == 947 && strcmp(dh[dsel].name, d_primary)) {
		struct om_head *s = &dh[dsel];
		s->enabled = !s->enabled;
		if (s->enabled) { if (s->cur < 0) { for (int i = 0; i < s->n_modes; i++) if (s->modes[i].preferred) s->cur = i; if (s->cur < 0 && s->n_modes) s->cur = 0; } d_snap(dsel); }
	}
	else if (h == 873 && dh[dsel].enabled) { d_res_drag = 873; d_res_at(px); }
	else if (h == 948 && dh[dsel].enabled) { char c[200]; snprintf(c, sizeof c, "wayhorn-personalize --page displayadv %s", dh[dsel].name); run(c); }
	else if (h == 949) run("wayhorn-help");
	else if (h == 508) G.running = false;
	else if (h == 507) { if (d_changed()) d_apply(true); else G.running = false; }
	else if (h == 509 && d_changed()) d_apply(false);
}
static bool display_motion(double x, double y) {
	if (page != PAGE_DISPLAY) return false;
	if (!pressed_btn) { if (d_drag >= 0 && d_moved) d_snap(d_drag); d_drag = -1; d_res_drag = -1; return false; }
	if (d_res_drag >= 0) { d_res_at(x); return true; }
	if (d_drag >= 0 && dn > 1) {                                   /* move the monitor; it snaps to the others when let go */
		struct om_head *h = &dh[d_drag];
		h->x = (int)lround(d_map.x + (x - d_grab_x - d_map.ox) / d_map.s);
		h->y = (int)lround(d_map.y + (y - d_grab_y - d_map.oy) / d_map.s);
		d_moved = true;
		return true;
	}
	return false;
}
static void display_release(void) {
	if (page != PAGE_DISPLAY) return;
	if (d_drag >= 0 && d_moved) d_snap(d_drag);
	d_drag = -1; d_res_drag = -1;
}
static void display_tick(void) {                                   /* the keep box has closed: read what is in force now */
	if (!d_keep_pid) return;
	int st; if (waitpid(d_keep_pid, &st, WNOHANG) != d_keep_pid) return;
	d_keep_pid = 0;
	bool kept = WIFEXITED(st) && WEXITSTATUS(st) == 0;
	int sel = dsel; d_load(); if (sel < dn) dsel = sel;
	if (kept && d_close_after) G.running = false;
	d_close_after = false;
}

/* ---- "Do you want to keep these display settings?" (the VM: client 350 x 137) ---- */
static int k_left = 15; static double k_t0;
static void goto_displaykeep(void) {
	page = PAGE_DISPKEEP;
	k_t0 = mono();
	xdg_toplevel_set_title(G.top, "Display Settings");
}
static void k_revert(void) {                                        /* put the layout from before Apply back */
	struct om_head cur[OM_MAX_HEADS]; int n = om_read(cur, OM_MAX_HEADS);
	FILE *f = fopen(d_revert_path(), "r"); char line[300];
	while (f && fgets(line, sizeof line, f)) {
		char nm[64]; int en, w, h, r, x, y, tr; double sc;
		if (sscanf(line, "%63s %d %d %d %d %d %d %lf %d", nm, &en, &w, &h, &r, &x, &y, &sc, &tr) != 9) continue;
		for (int i = 0; i < n; i++) {
			if (strcmp(cur[i].name, nm)) continue;
			cur[i].enabled = en; cur[i].x = x; cur[i].y = y; cur[i].scale = sc; cur[i].transform = tr;
			for (int k = 0; k < cur[i].n_modes; k++) if (cur[i].modes[k].w == w && cur[i].modes[k].h == h && cur[i].modes[k].refresh == r) cur[i].cur = k;
		}
	}
	if (f) fclose(f);
	om_apply(cur, n, false);
}
static void draw_displaykeep(cairo_t *cr) {
	k_left = 15 - (int)(mono() - k_t0);
	if (k_left < 0) k_left = 0;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	ui_set_face(cr); cairo_rectangle(cr, 0, 62, W, H - 62); cairo_fill(cr);
	cairo_set_source_rgb(cr, 223 / 255.0, 223 / 255.0, 223 / 255.0); cairo_rectangle(cr, 0, 61, W, 1); cairo_rectangle(cr, 0, 102, W, 1); cairo_fill(cr);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, 103, W, 1); cairo_fill(cr);
	if (ui_classic()) ui_text(cr, "Segoe UI 12", "Do you want to keep these display settings?", 9, 12, W - 18, 0, 0, 0, 0, 1, false);
	else ui_text(cr, "Segoe UI 12", "Do you want to keep these display settings?", 9, 12, W - 18, 0, 0, 51 / 255.0, 153 / 255.0, 1, false);
	dlg_button(cr, 199, 70, 66, "&Yes", hover == 961, false, true);
	dlg_button(cr, 273, 70, 66, "&No", hover == 962, true, true);
	char b[120]; snprintf(b, sizeof b, "Reverting to previous display settings in %d second%s.", k_left, k_left == 1 ? "" : "s");
	text(cr, b, 9, 112, W - 18, 0x000000);
}
static int displaykeep_hit(double x, double y) {
	if (inr(x, y, 199, 70, 66, 23)) return 961;
	if (inr(x, y, 273, 70, 66, 23)) return 962;
	return -1;
}
static void displaykeep_click(int h) {
	if (h == 961) { exit_code = 0; G.running = false; }
	else if (h == 962) { k_revert(); exit_code = 1; G.running = false; }
}
static void displaykeep_tick(void) {
	if (mono() - k_t0 >= 15) { k_revert(); exit_code = 1; G.running = false; }
}

/* ---- Advanced Settings: the Monitor tab (the VM's: Monitor Type, then Monitor Settings with the screen refresh rate) ---- */
static char adv_name[64]; static struct om_head adv_h[OM_MAX_HEADS]; static int adv_n, adv_i = -1, adv_rate; static bool adv_open;
static int adv_rates[OM_MAX_MODES], adv_nr;
static void goto_displayadv(const char *name) {
	page = PAGE_DISPADV;
	snprintf(adv_name, sizeof adv_name, "%s", name ? name : "");
	adv_n = om_read(adv_h, OM_MAX_HEADS);
	adv_i = -1;
	for (int i = 0; i < adv_n; i++) if (!strcmp(adv_h[i].name, adv_name) || adv_i < 0) adv_i = i;
	adv_nr = 0;
	if (adv_i >= 0 && adv_h[adv_i].cur >= 0) {
		const struct om_head *h = &adv_h[adv_i]; const struct om_mode *c = &h->modes[h->cur];
		for (int i = 0; i < h->n_modes; i++) if (h->modes[i].w == c->w && h->modes[i].h == c->h) adv_rates[adv_nr++] = i;
		for (int i = 0; i < adv_nr; i++) for (int j = i + 1; j < adv_nr; j++) if (h->modes[adv_rates[j]].refresh < h->modes[adv_rates[i]].refresh) { int t = adv_rates[i]; adv_rates[i] = adv_rates[j]; adv_rates[j] = t; }
		for (int i = 0; i < adv_nr; i++) if (adv_rates[i] == h->cur) adv_rate = i;
	}
	char t[200];
	if (adv_i >= 0) { const struct om_head *h = &adv_h[adv_i]; snprintf(t, sizeof t, "%s%s%s and %s", h->make, h->make[0] ? " " : "", h->model[0] ? h->model : "Monitor", h->name); }
	else snprintf(t, sizeof t, "Monitor");
	xdg_toplevel_set_title(G.top, t);
}
static void adv_rate_label(int i, char *out, size_t n) {
	const struct om_head *h = &adv_h[adv_i];
	int r = h->modes[adv_rates[i]].refresh;
	if (r <= 0) snprintf(out, n, "Default"); else if (r % 1000) snprintf(out, n, "%.2f Hertz", r / 1000.0); else snprintf(out, n, "%d Hertz", r / 1000);
}
static void draw_displayadv(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	static const char *tabs[4] = { "Adapter", "Monitor", "Troubleshoot", "Color Management" };
	double tx = 7, tw[4];
	for (int i = 0; i < 4; i++) tw[i] = round(ui_text_width(PFONT, tabs[i]) + 14);
	for (int i = 0; i < 4; i++) { if (i != 1) { ui_tab_unselected(cr, tx, 10, tw[i], i != 2, i != 0); ctext(cr, tabs[i], tx, 12, tw[i], 0x000000); } tx += tw[i]; }
	ui_tab_page(cr, 6, 27, W - 12, H - 66);
	ui_tab_selected(cr, 7 + tw[0], 8, tw[1], 27);
	ctext(cr, tabs[1], 7 + tw[0], 10, tw[1], 0x000000);
	if (adv_i < 0) { dlg_bottom(cr, false); return; }
	const struct om_head *h = &adv_h[adv_i];
	dlg_group(cr, 16, 33, W - 34, 82, "Monitor Type");
	char ip[1200]; ui_asset("icons/computer.png", ip, sizeof ip);
	cairo_surface_t *ic = ui_icon(ip, 32); if (ic) { cairo_set_source_surface(cr, ic, 28, 50); cairo_paint(cr); }
	char mon[200]; snprintf(mon, sizeof mon, "%s%s%s", h->make, h->make[0] ? " " : "", h->model[0] ? h->model : (h->description[0] ? h->description : "Generic Monitor"));
	text(cr, mon, 68, 58, W - 110, 0x000000);
	dlg_button(cr, W - 158, 87, 110, "&Properties", false, false, false);
	dlg_group(cr, 16, 129, W - 34, 150, "Monitor Settings");
	ui_text_mn(cr, PFONT, "&Screen refresh rate:", 26, 149, 200, 0, 0, 0, 0, 1, false);
	char rl[40]; if (adv_nr) adv_rate_label(adv_rate, rl, sizeof rl); else snprintf(rl, sizeof rl, "Default");
	ui_combo_frame(cr, 26, 167, 322, 22, adv_nr > 1, hover == 971, adv_open);
	text(cr, rl, 31, 170, 280, 0x000000);
	ui_checkbox(cr, 26, 199, true, false, false, false);
	ui_text_mn(cr, PFONT, "&Hide modes that this monitor cannot display", 44, 197, 330, 0, 0.55, 0.55, 0.55, 1, false);
	para2(cr, "Clearing this check box allows you to select display modes that this monitor cannot display correctly. This may lead to an unusable display and/or damaged hardware.", 26, 216, 320, 0x8c8c8c, 13);
	bool changed = adv_nr && adv_rates[adv_rate] != h->cur;
	dlg_button(cr, W - 249, H - 34, 73, "OK", hover == 507, true, true);
	dlg_button(cr, W - 169, H - 34, 73, "Cancel", hover == 508, false, true);
	dlg_button(cr, W - 89, H - 34, 73, "&Apply", hover == 509, false, changed);
	if (adv_open) {
		ui_list_box(cr, 26, 189, 322, adv_nr * 17 + 4);
		for (int i = 0; i < adv_nr; i++) {
			bool hv = hover == 980 + i;
			if (hv) { ui_set_highlight(cr); cairo_rectangle(cr, 28, 191 + i * 17, 318, 17); cairo_fill(cr); }
			adv_rate_label(i, rl, sizeof rl);
			ui_text(cr, PFONT, rl, 31, 192 + i * 17, 300, 0, hv, hv, hv, 1, false);
		}
	}
}
static int displayadv_hit(double x, double y) {
	if (adv_open) { for (int i = 0; i < adv_nr; i++) if (inr(x, y, 26, 191 + i * 17, 322, 17)) return 980 + i; return 999; }
	if (inr(x, y, W - 249, H - 34, 73, 23)) return 507;
	if (inr(x, y, W - 169, H - 34, 73, 23)) return 508;
	if (inr(x, y, W - 89, H - 34, 73, 23)) return 509;
	if (adv_nr > 1 && inr(x, y, 26, 167, 322, 22)) return 971;
	return -1;
}
static void adv_apply(void) {
	if (adv_i < 0 || !adv_nr) return;
	struct om_head *h = &adv_h[adv_i];
	if (adv_rates[adv_rate] == h->cur) return;
	h->cur = adv_rates[adv_rate];
	om_apply(adv_h, adv_n, false);
	adv_n = om_read(adv_h, OM_MAX_HEADS);
}
static void displayadv_click(int h) {
	if (adv_open) { if (h >= 980 && h < 980 + adv_nr) adv_rate = h - 980; adv_open = false; return; }
	if (h == 971) adv_open = true;
	else if (h == 508) G.running = false;
	else if (h == 507) { adv_apply(); G.running = false; }
	else if (h == 509) adv_apply();
}

/* ---------- Desktop Icon Settings and Display Settings ---------- */

static bool ic_on[5];                       /* computer, user's files, network, recycle bin, control panel */
static bool ic_dirty;
static const char *ic_id[5] = { "computer", "user", "network", "recycle", "control" };
static const char *ic_lab[5] = { "Computer", "User's Files", "Network", "Recycle Bin", "Control Panel" };

/* the icon sets: "" the theme's own, "vista", and every imported style that has icons; the 4074 themes share one set */
static struct { char id[80], label[80]; } ics[32]; static int ics_n, ics_sel, ics_saved; static bool ics_menu;
static void ics_file(char *o, size_t n) { const char *h = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/icon-set", h ? h : "."); }
static int ics_cmp(const void *a, const void *b) { return strcasecmp((const char *)a + sizeof ics[0].id, (const char *)b + sizeof ics[0].id); }
static void ics_load(void) {
	static const char *const known[][2] = { { "longhorn-plex", "Longhorn (4029)" }, { "longhorn-slate-4053", "Longhorn (4053)" }, { "longhorn-slate-4066", "Longhorn Server (4066)" }, { "longhorn-slate", "Longhorn (4074)" }, { "longhorn-jade", "Longhorn (4074)" },
		{ "longhorn-aero", "Longhorn (4074)" }, { "longhorn-5048", "Longhorn (5048)" }, { "longhorn-aero-beta1", "Longhorn Beta 1 (5112)" }, { "vista-5259", "Windows Vista (5259)" } };
	char d[600], p[1000], cur[80] = ""; const char *h = getenv("HOME");
	ics_file(p, sizeof p); FILE *f = fopen(p, "r"); if (f) { if (!fgets(cur, sizeof cur, f)) cur[0] = 0; cur[strcspn(cur, "\r\n")] = 0; fclose(f); }
	ics_n = 0; snprintf(ics[0].id, sizeof ics[0].id, "%s", ""); snprintf(ics[ics_n++].label, sizeof ics[0].label, "The theme's own");
	snprintf(ics[1].id, sizeof ics[0].id, "vista"); snprintf(ics[ics_n++].label, sizeof ics[0].label, "Windows Vista");
	snprintf(d, sizeof d, "%s/.local/share/wayhorn/styles", h ? h : ".");
	DIR *dir = opendir(d); struct dirent *e;
	while (dir && ics_n < 32 && (e = readdir(dir))) {
		if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof ics[0].id) continue;
		snprintf(p, sizeof p, "%s/%s/assets/explorer/folder_48.png", d, e->d_name);
		if (access(p, R_OK) != 0) continue;
		const char *lab = e->d_name;
		for (size_t k = 0; k < sizeof known / sizeof *known; k++) if (!strcmp(known[k][0], e->d_name)) lab = known[k][1];
		int same = -1; for (int i = 2; i < ics_n; i++) if (!strcmp(ics[i].label, lab)) same = i;
		if (same >= 0) { if (!strcmp(cur, e->d_name)) snprintf(ics[same].id, sizeof ics[0].id, "%s", e->d_name); continue; }
		snprintf(ics[ics_n].id, sizeof ics[0].id, "%s", e->d_name); snprintf(ics[ics_n++].label, sizeof ics[0].label, "%s", lab);
	}
	if (dir) closedir(dir);
	qsort(ics + 2, ics_n - 2, sizeof ics[0], ics_cmp);
	ics_sel = 0; for (int i = 0; i < ics_n; i++) if (!strcmp(ics[i].id, cur)) ics_sel = i;
	ics_saved = ics_sel;
}
static void ics_save(void) {
	char p[600]; ics_file(p, sizeof p);
	if (ics_sel == ics_saved) return;
	if (!ics_sel) unlink(p); else { FILE *f = fopen(p, "w"); if (!f) return; fprintf(f, "%s\n", ics[ics_sel].id); fclose(f); }
	ics_saved = ics_sel;
	st_ipc("shell restart");                                     /* the desktop, the taskbar and the Start menu take them now */
}
static const char *ics_label(int i) { return ics[i].label; }
/* the preview's pictures: of the set being chosen, before Apply */
static void ics_asset(const char *rel, char *out, size_t n) {
	const char *id = ics[ics_sel].id;
	if (id[0]) { ui_icon_set_asset(id, rel, out, n); return; }
	char sty[1100] = "", l[1200], p[600]; cfgfile("appearance", p, sizeof p);   /* the theme's own: its style's, when it has them */
	FILE *f = fopen(p, "r"); while (f && fgets(l, sizeof l, f)) if (!strncmp(l, "visual_style=", 13)) { l[strcspn(l, "\r\n")] = 0; snprintf(sty, sizeof sty, "%s", l + 13); } if (f) fclose(f);
	const char *b = strrchr(sty, '/'); ui_icon_set_asset(b && !ui_classic() && !ui_dark() ? b + 1 : "vista", rel, out, n);
}
#define ICS_Y 326
static void ic_path(char *o, size_t n) { const char *h = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/desktop-builtin", h ? h : "."); }
static void goto_icons(void) {
	page = PAGE_ICONS;
	char p[600], l[64];
	ic_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	for (int i = 0; i < 5; i++) ic_on[i] = !f && i == 3;
	if (f) { while (fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; for (int i = 0; i < 5; i++) if (!strcmp(l, ic_id[i])) ic_on[i] = true; } fclose(f); }
	ics_load();
	xdg_toplevel_set_title(G.top, "Desktop Icon Settings");
}
static void ic_save(void) {
	char p[600], d[600];
	ic_path(p, sizeof p);
	snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	ics_save();
	FILE *f = fopen(p, "w");
	if (!f) return;
	for (int i = 0; i < 5; i++) if (ic_on[i]) fprintf(f, "%s\n", ic_id[i]);
	fclose(f);
	ic_dirty = false;
}
static void draw_icons(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	dlg_tab(cr, "Desktop");
	dlg_group(cr, 21, 40, 355, 82, "Desktop icons");
	static const int ord[5] = { 0, 3, 1, 4, 2 };              /* the VM's order: Computer / Recycle Bin, User's Files / Control Panel, Network */
	for (int k = 0; k < 5; k++) {
		int i = ord[k];
		double x = 32 + (k % 2) * 160, y = 62 + (k / 2) * 22;
		draw_checkbox_sound(cr, x, y, ic_on[i], hover == 900 + i);
		text(cr, ic_lab[i], x + 17, y - 3, 130, 0x000000);
	}
	ui_list_box(cr, 21, 138, 356, 145);
	static const char *pic[5] = { "computer.png", "folder.png", "network.png", "recycle-bin-full.png", "recycle-bin.png" };
	static const char *nm[5] = { "Computer", "User", "Network", "Recycle Bin (full)", "Recycle Bin (empty)" };
	for (int i = 0; i < 5; i++) {
		double x = 30 + (i % 4) * 85, y = 146 + (i / 4) * 68;
		char ip[1200], rel[60]; snprintf(rel, sizeof rel, "icons/%s", pic[i]); ics_asset(rel, ip, sizeof ip);
		cairo_surface_t *ic = ui_icon(ip, 32);
		if (ic) { cairo_set_source_surface(cr, ic, x + 24, y); cairo_paint(cr); }
		const char *label = i == 1 && getenv("USER") ? getenv("USER") : nm[i];
		char l1[40], *par = strchr(nm[i], '(');
		if (i >= 3 && par) { snprintf(l1, sizeof l1, "%.*s", (int)(par - nm[i] - 1), nm[i]); ui_text(cr, PFONT, l1, x - 4, y + 38, 82, 1, 0, 0, 0, 1, false); ui_text(cr, PFONT, par, x - 4, y + 52, 82, 1, 0, 0, 0, 1, false); }
		else ui_text(cr, PFONT, label, x - 4, y + 38, 82, 1, 0, 0, 0, 1, false);
	}
	dlg_button(cr, 192, 290, 88, "Change Icon...", false, false, false);
	dlg_button(cr, 288, 290, 88, "Restore Default", false, false, false);
	text(cr, "Icon set:", 21, ICS_Y + 4, 60, 0x000000);
	ui_combo_frame(cr, 80, ICS_Y, 296, 23, true, hover == 906, ics_menu); text(cr, ics[ics_sel].label, 86, ICS_Y + 4, 260, 0x000000);
	dlg_bottom(cr, ic_dirty);
	if (ics_menu) dropdown(cr, 80, ICS_Y - ics_n * 17 - 4, 296, ics_n, ics_label, ics_sel);
}
static int dpi_hit(double x, double y); static void dpi_click(int h);
static int small_hit(double x, double y) {
	if (page == PAGE_ICONS && ics_menu) { for (int i = 0; i < ics_n; i++) if (inr(x, y, 80, ICS_Y - ics_n * 17 - 2 + i * 17, 296, 17)) return 520 + i; return 599; }
	if (page == PAGE_ICONS && inr(x, y, 80, ICS_Y, 296, 23)) return 906;
	if (page == PAGE_DPI) { int h = dpi_hit(x, y); if (h >= 0) return h; }
	if (inr(x, y, W - 249, H - 34, 73, 23)) return 507;
	if (inr(x, y, W - 169, H - 34, 73, 23)) return 508;
	if (inr(x, y, W - 89, H - 34, 73, 23)) return 509;
	if (page == PAGE_ICONS) { static const int ord[5] = { 0, 3, 1, 4, 2 }; for (int k = 0; k < 5; k++) if (inr(x, y, 30 + (k % 2) * 160, 59 + (k / 2) * 22, 145, 20)) return 900 + ord[k]; }
	return -1;
}
static void small_click(int h) {
	if (page == PAGE_DPI) { dpi_click(h); return; }
	if (ics_menu) { ics_menu = false; if (h >= 520 && h < 520 + ics_n && ics_sel != h - 520) { ics_sel = h - 520; ic_dirty = true; } return; }
	if (h == 906) { ics_menu = true; return; }
	if (h >= 900 && h < 905) { ic_on[h - 900] = !ic_on[h - 900]; ic_dirty = true; }
	else if (h == 507) { if (page == PAGE_ICONS && ic_dirty) ic_save(); G.running = false; }
	else if (h == 508) G.running = false;
	else if (h == 509 && page == PAGE_ICONS && ic_dirty) ic_save();
}


/* ---------- DPI Scaling: how large everything is drawn, from 100% up, for one monitor or for all. It is the monitor's scale, which
 * the compositor applies at once to the whole desktop and keeps in ~/.config/wayhorn/monitors; the "keep these settings?" box of
 * Display Settings puts it back after 15 seconds. The slider stops every 5%, the arrow keys and the wheel move it by 1%. ---------- */
static int dpi_sel = -1;                                            /* the monitor being changed; -1 all of them */
static bool dpi_open, dpi_drag;
#define DPI_X 60
#define DPI_Y 128
#define DPI_W 262
static int dpi_first(void) { if (dpi_sel >= 0) return dpi_sel; for (int k = 0; k < dn; k++) if (dh[d_order[k]].enabled) return d_order[k]; return 0; }
static int dpi_of(const struct om_head *h) { return (int)lround((h->scale > 0 ? h->scale : 1) * 100); }
static int dpi_max(void) {                                          /* what is left of the smallest one must still hold a 640 x 480 desktop */
	int m = 300;
	for (int i = 0; i < dn; i++) {
		if (!dh[i].enabled || (dpi_sel >= 0 && i != dpi_sel)) continue;
		struct om_head o = dh[i]; o.scale = 1;
		int a = d_lw(&o) * 100 / 640, b = d_lh(&o) * 100 / 480; if (b < a) a = b;
		if (a < m) m = a;
	}
	m -= m % 5;
	return m < 100 ? 100 : m;
}
/* the monitors after a changed one move up to it, so the desktop keeps no gap */
static void dpi_place(void) {
	int ord[OM_MAX_HEADS];
	for (int pass = 0; pass < 2; pass++) {                         /* across, then down */
		for (int i = 0; i < dn; i++) ord[i] = i;
		for (int i = 0; i < dn; i++) for (int j = i + 1; j < dn; j++) if ((pass ? dh0[ord[j]].y < dh0[ord[i]].y : dh0[ord[j]].x < dh0[ord[i]].x)) { int t = ord[i]; ord[i] = ord[j]; ord[j] = t; }
		for (int k = 0; k < dn; k++) {
			int i = ord[k], best = -1, be = 0;
			for (int q = 0; q < k; q++) {
				int j = ord[q]; if (!dh0[j].enabled || !dh0[i].enabled) continue;
				int e = pass ? dh0[j].y + d_lh(&dh0[j]) : dh0[j].x + d_lw(&dh0[j]);
				if (e <= (pass ? dh0[i].y : dh0[i].x) && (best < 0 || e > be)) { best = j; be = e; }
			}
			if (pass) dh[i].y = best < 0 ? dh0[i].y : dh[best].y + d_lh(&dh[best]) + dh0[i].y - be;
			else dh[i].x = best < 0 ? dh0[i].x : dh[best].x + d_lw(&dh[best]) + dh0[i].x - be;
		}
	}
}
static void dpi_set(int pct) {
	if (!dn || d_keep_pid) return;
	int m = dpi_max(); if (pct > m) pct = m; if (pct < 100) pct = 100;
	for (int i = 0; i < dn; i++) if (dh[i].enabled && (dpi_sel < 0 || i == dpi_sel)) dh[i].scale = pct / 100.0;
	dpi_place();
}
static void dpi_at(double x) {
	int m = dpi_max(); double v = fmin(1, fmax(0, (x - DPI_X - 5) / (DPI_W - 10)));
	dpi_set(100 + (int)lround(v * (m - 100) / 5) * 5);
}
static void goto_dpi(void) {
	page = PAGE_DPI;
	goto_mouse_images();
	d_load();
	int on = 0; bool same = true;                                  /* different sizes already: start from the main monitor's own */
	for (int i = 0; i < dn; i++) if (dh[i].enabled) { on++; if (dpi_of(&dh[i]) != dpi_of(&dh[d_order[0]])) same = false; }
	dpi_sel = on > 1 && !same ? d_order[0] : -1;
	xdg_toplevel_set_title(G.top, "DPI Scaling");
}
static void dpi_save(bool then_close) {                            /* the file older versions wrote here: nothing reads it any more */
	const char *home = getenv("HOME"); char p[600]; snprintf(p, sizeof p, "%s/.config/wayhorn/scale", home ? home : "."); unlink(p);
	d_apply(then_close);
}
static int dpi_rows(int *head) {                                    /* the list: all, then each monitor that is on */
	int n = 0; head[n++] = -1;
	for (int k = 0; k < dn; k++) if (dh[d_order[k]].enabled) head[n++] = d_order[k];
	return n;
}
static void dpi_row(int head, char *out, size_t n) { if (head < 0) snprintf(out, n, "%s", "All monitors"); else d_label(out, n, head, true); }
static int dpi_hit(double x, double y) {
	int hd[OM_MAX_HEADS + 1], n = dpi_rows(hd);
	if (dpi_open) { for (int k = 0; k < n; k++) if (inr(x, y, 21, 108 + k * 17, W - 42, 17)) return 921 + k; return 920; }
	if (n > 2 && inr(x, y, 21, 84, W - 42, 23)) return 920;
	if (dn && inr(x, y, DPI_X - 6, DPI_Y - 3, DPI_W + 12, 30)) return 874;
	return -1;
}
static void dpi_click(int h) {
	if (dpi_open) { int hd[OM_MAX_HEADS + 1], n = dpi_rows(hd); if (h > 920 && h <= 920 + n) dpi_sel = hd[h - 921]; dpi_open = false; return; }
	if (d_keep_pid) return;                                        /* waiting for the keep box */
	if (h == 920) dpi_open = true;
	else if (h == 874) { dpi_drag = true; dpi_at(px); }
	else if (h == 508) G.running = false;
	else if (h == 507) { if (d_changed()) dpi_save(true); else G.running = false; }
	else if (h == 509 && d_changed()) dpi_save(false);
}
static bool dpi_motion(double x) { if (page != PAGE_DPI || !dpi_drag) return false; if (!pressed_btn) { dpi_drag = false; return false; } dpi_at(x); return true; }
static bool dpi_step(int by) { if (page != PAGE_DPI || !dn) return false; dpi_set(dpi_of(&dh[dpi_first()]) + by); return true; }
static bool dpi_key(xkb_keysym_t k) {
	if (page != PAGE_DPI) return false;
	if (dpi_open) { if (k == XKB_KEY_Escape) dpi_open = false; return k == XKB_KEY_Escape; }
	if (k == XKB_KEY_Left || k == XKB_KEY_Down) return dpi_step(-1);
	if (k == XKB_KEY_Right || k == XKB_KEY_Up) return dpi_step(1);
	if (k == XKB_KEY_Page_Down) return dpi_step(-25);
	if (k == XKB_KEY_Page_Up) return dpi_step(25);
	if (k == XKB_KEY_Home) return dpi_step(-1000);
	if (k == XKB_KEY_End) return dpi_step(1000);
	if (k == XKB_KEY_Return || k == XKB_KEY_KP_Enter) { dpi_click(507); return true; }
	return false;
}
static void draw_dpi(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	ui_text(cr, "Segoe UI 12", "Choose a DPI scaling level", 21, 16, 350, 0, 0, 0.2, 0.6, 1, false);
	int hd[OM_MAX_HEADS + 1], n = dpi_rows(hd); char t[300];
	if (!dn) para(cr, "The compositor does not report its monitors (wlr-output-management).", 21, 46, W - 44, 0x000000);
	else {
		para(cr, "Drag the slider to make text and everything else on the screen larger or smaller.", 21, 44, W - 44, 0x000000);
		if (n > 2) { dpi_row(dpi_sel, t, sizeof t); ui_combo_frame(cr, 21, 84, W - 42, 23, true, hover == 920, dpi_open); text(cr, t, 27, 88, W - 76, 0x000000); }
		int i = dpi_first(), pct = dpi_of(&dh[i]), m = dpi_max();
		mo_drag = dpi_drag ? 874 : -1;
		trackbar(cr, DPI_X, DPI_Y, DPI_W, m > 100 ? fmin(1, (pct - 100) / (double)(m - 100)) : 0, m > 100 ? (m - 100) / (m > 200 ? 25 : 10) + 1 : 2, m > 100, 874);
		mo_drag = -1;
		text(cr, "100%", 22, DPI_Y + 3, 36, 0x000000); snprintf(t, sizeof t, "%d%%", m); text(cr, t, DPI_X + DPI_W + 8, DPI_Y + 3, 44, 0x000000);
		snprintf(t, sizeof t, "%d%% (%d DPI)", pct, (int)lround(pct * 0.96));
		ui_text(cr, "Segoe UI Bold 9", t, 21, DPI_Y + 30, W - 42, 1, 0, 0, 0, 1, false);
		/* a line of text as large as it will be: this window is itself drawn at the size in force now */
		cairo_save(cr); cairo_rectangle(cr, 21, 182, W - 42, 62); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_clip(cr);
		int fs = (int)lround(12.0 * pct / dpi_of(&dh0[i])); char f[40]; snprintf(f, sizeof f, "Segoe UI %dpx", fs < 4 ? 4 : fs);
		ui_text(cr, f, "This is how large text will be", 29, 182 + (62 - fs * 1.35) / 2, 2000, 0, 0, 0, 0, 1, false); cairo_restore(cr);
		cairo_rectangle(cr, 21.5, 182.5, W - 43, 61); cairo_set_source_rgb(cr, 0.67, 0.68, 0.70); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		snprintf(t, sizeof t, "The desktop will be %d by %d.", d_lw(&dh[i]), d_lh(&dh[i])); text(cr, t, 21, 250, W - 44, 0x707070);
		para(cr, "Between whole sizes, some programs look a little softer.", 21, 267, W - 44, 0x707070);
	}
	dlg_button(cr, W - 249, H - 34, 73, "OK", hover == 507, true, !d_keep_pid);
	dlg_button(cr, W - 169, H - 34, 73, "Cancel", hover == 508, false, !d_keep_pid);
	dlg_button(cr, W - 89, H - 34, 73, "Apply", hover == 509, false, d_changed() && !d_keep_pid);
	if (dpi_open) {
		ui_list_box(cr, 21, 106, W - 42, n * 17 + 4);
		for (int k = 0; k < n; k++) {
			bool hv = hover == 921 + k;
			if (hv) { ui_set_highlight(cr); cairo_rectangle(cr, 23, 108 + k * 17, W - 46, 17); cairo_fill(cr); }
			dpi_row(hd[k], t, sizeof t); ui_text(cr, PFONT, t, 27, 109 + k * 17, W - 60, 0, hv, hv, hv, 1, false);
		}
	}
}

/* ---------- Desktop Background: a picture of its own for each monitor (the numbers are Display Settings') ---------- */
static int wm_menu = -1; static double wm_x, wm_y;                  /* the right-click menu: on which picture */
#define WM_ROW 22
static int wm_count(void) { int n = 0; for (int i = 0; i < dn; i++) n += dh[i].enabled; return n; }
static int wm_num(int head) { return d_num_of(head); }
static int wm_nth(int k) { for (int i = 0; i < dn; i++) if (dh[d_order[i]].enabled && k-- == 0) return d_order[i]; return -1; }
static bool wm_on(const char *path, char *out, size_t n) {          /* "1, 2": the monitors that show this one as their own */
	out[0] = 0; char mode[12], p[1000];
	for (int i = 0; i < dn; i++) { int h = d_order[i]; if (dh[h].enabled && mons_get(own_mons, dh[h].name, mode, p, sizeof p) && !strcmp(p, path)) { size_t k = strlen(out); snprintf(out + k, n - k, "%s%d", k ? ", " : "", i + 1); } }
	return out[0] != 0;
}
static int wm_mode(void) { char mode[12], p[1000]; return pos_for >= 0 && pos_for < dn && mons_get(own_mons, dh[pos_for].name, mode, p, sizeof p) ? mode_index(mode) : pos_mode; }
static void wm_position(int m) {                                     /* the position of one monitor's picture */
	char mode[12], p[1000]; if (!mons_get(own_mons, dh[pos_for].name, mode, p, sizeof p)) return;
	mons_set(own_mons, dh[pos_for].name, mode_name(m), p); write_mons("");
}
static int wm_rows(void) { return 1 + (wm_count() > 1 ? wm_count() : 0); }
static double wm_w(void) { return 236; }
static void wm_open(int pic) { d_load(); wm_menu = pic; wm_x = fmin(px, W - wm_w() - 4); wm_y = fmin(py, H - wm_rows() * WM_ROW - 10); hover = -1; }
static int wm_hit(double x, double y) { for (int k = 0; k < wm_rows(); k++) if (inr(x, y, wm_x + 3, wm_y + 3 + k * WM_ROW, wm_w() - 6, WM_ROW)) return 760 + k; return 799; }
static void wm_draw(cairo_t *cr) {
	if (wm_menu < 0) return;
	double w = wm_w(), h = wm_rows() * WM_ROW + 6; char mode[12], p[1000], t[120];
	cairo_rectangle(cr, wm_x + 2, wm_y + 2, w, h); cairo_set_source_rgba(cr, 0, 0, 0, 0.2); cairo_fill(cr);
	cairo_rectangle(cr, wm_x + .5, wm_y + .5, w - 1, h - 1); ui_set_face(cr); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.59, 0.59, 0.59); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	for (int k = 0; k < wm_rows(); k++) {
		double y = wm_y + 3 + k * WM_ROW; int hd = k ? wm_nth(k - 1) : -1;
		if (hover == 760 + k) ui_glass_hover(cr, wm_x + 3, y, w - 6, WM_ROW, 2, 0);
		if (!k) snprintf(t, sizeof t, wm_rows() > 1 ? "Set for all monitors" : "Set as desktop background"); else snprintf(t, sizeof t, "Set for monitor %d (%s)", wm_num(hd), dh[hd].name);
		bool on = k ? mons_get(own_mons, dh[hd].name, mode, p, sizeof p) && !strcmp(p, wps[wm_menu].path) : !own_mons[0] && wm_menu == selected;
		if (on) { cairo_set_source_rgb(cr, 0.1, 0.25, 0.55); cairo_set_line_width(cr, 2); cairo_move_to(cr, wm_x + 11, y + 11); cairo_line_to(cr, wm_x + 14, y + 14.5); cairo_line_to(cr, wm_x + 19.5, y + 7); cairo_stroke(cr); }
		text(cr, t, wm_x + 30, y + 3, w - 40, 0x000000);
	}
}
static void choose(int i);
static void wm_click(int h) {
	int i = wm_menu; wm_menu = -1; if (h < 760 || h >= 760 + wm_rows() || i < 0 || i >= n_wps) return;
	if (h == 760) { choose(i); return; }
	int hd = wm_nth(h - 761); if (hd < 0) return;
	int m = wm_mode(); if (pos_for != hd) { char mode[12], p[1000]; m = mons_get(own_mons, dh[hd].name, mode, p, sizeof p) ? mode_index(mode) : pos_mode; }
	mons_set(own_mons, dh[hd].name, mode_name(m), wps[i].path); pos_for = hd; write_mons(wps[i].path);
}
