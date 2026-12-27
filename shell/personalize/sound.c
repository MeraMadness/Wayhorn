/* wayhorn-personalize: Sound: Playback, Recording and Sounds.
 * Part of shell/personalize.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- Sound (Personalization > Sounds): Playback, Recording and Sounds tabs, laid out from the real dialog ---------- */

/* ---------- Sound > Sounds: Vista's event list (Windows, Windows Explorer), the schemes (Windows Default, No Sounds and, when
 * tools/extract-ultimate-sounds.sh has installed them, the Ultimate Extras Glass and Pearl), schemes of your own (Save As),
 * and the file of each event. ui.c plays them from the same ~/.config/wayhorn/sounds. Positions measured in a Vista VM. ---------- */
#define SND_MAX_EV 48
static const struct ui_sound_event *sev; static int n_sev;
static char sch_cur[160] = "default";        /* default, none, glass, pearl, or a saved scheme's name */
static bool sch_mod;                          /* changed event by event: "(modified)" */
static char ov[SND_MAX_EV][600]; static bool ov_set[SND_MAX_EV];
struct snd_dev { char name[200], desc[160]; bool def; };
static struct snd_dev sdev[2][12];
static int n_sdev[2], sdev_sel[2] = { -1, -1 };
static int snd_tab = 2, snd_row, snd_scroll;  /* snd_row: the selected row of the tree (0 is "Windows") */
static bool snd_startup = true, snd_dirty, snd_focus;
static int snd_dd, snd_dd_scroll;             /* the open drop-down: 0 none, 1 Sound Scheme, 2 Sounds */
#define SND_ROWS 6                            /* rows the list shows */
#define SND_ROW_H 16
#define SND_DD_ROW 13
static char dd_keys[40][160], dd_names[40][200]; static int n_dd;     /* the Sound Scheme list */
static char wav_paths[220][600]; static int n_wav;                    /* the Sounds list: [0] is (None) */
static cairo_surface_t *snd_icons, *snd_play;                         /* mmsys.cpl's tree icons (group, speaker) and the Test arrow */

static int snd_rows(void) { return n_sev + 2; }
static int row_ev(int r, int *group) {                                /* -1: the row is a group heading */
	int k = 0;
	for (int g = 0; g < 2; g++) {
		if (r == k) { if (group) *group = g; return -1; }
		k++;
		for (int i = 0; i < n_sev; i++) if (sev[i].group == g) { if (r == k) { if (group) *group = g; return i; } k++; }
	}
	return -1;
}
static bool sch_builtin(const char *k) { return !strcmp(k, "default") || !strcmp(k, "none") || !strcmp(k, "glass") || !strcmp(k, "pearl"); }
static void sch_display(const char *k, char *out, size_t n) {
	snprintf(out, n, "%s", !strcmp(k, "default") ? "Windows Default" : !strcmp(k, "none") ? "No Sounds" : !strcmp(k, "glass") ? "Ultimate Extras Glass" : !strcmp(k, "pearl") ? "Ultimate Extras Pearl" : k);
}
static void ev_file(int i, char *out, size_t n) {                     /* what the event plays with the choices on screen */
	if (ov_set[i]) { snprintf(out, n, "%s", ov[i]); return; }
	ui_sound_scheme_file(sch_cur, &sev[i], out, n);
}
static void snd_cfg(char *out, size_t n) { const char *h = getenv("HOME"); snprintf(out, n, "%s/.config/wayhorn/sounds", h ? h : "."); }
static void snd_load(void) {
	sev = ui_sound_events(&n_sev); if (n_sev > SND_MAX_EV) n_sev = SND_MAX_EV;
	memset(ov_set, 0, sizeof ov_set); sch_mod = false; snd_startup = true; snprintf(sch_cur, sizeof sch_cur, "default");
	char p[600], l[800];
	snd_cfg(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (fgets(l, sizeof l, f)) {
		l[strcspn(l, "\r\n")] = 0;
		if (!strncmp(l, "scheme=", 7)) snprintf(sch_cur, sizeof sch_cur, "%s", l + 7);
		else if (!strcmp(l, "startup=0")) snd_startup = false;
		else if (!strcmp(l, "modified=1")) sch_mod = true;
		else if (!strncmp(l, "ev.", 3)) {
			char *eq = strchr(l, '='); if (!eq) continue; *eq = 0;
			for (int i = 0; i < n_sev; i++) if (!strcmp(sev[i].key, l + 3)) { snprintf(ov[i], sizeof ov[i], "%s", eq + 1); ov_set[i] = true; }
		}
	}
	fclose(f);
}
static void snd_save(void) {
	char p[600], d[600];
	snd_cfg(p, sizeof p);
	snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "scheme=%s\nstartup=%d\nmodified=%d\n", sch_cur, snd_startup, sch_mod);
	for (int i = 0; i < n_sev; i++) if (ov_set[i]) fprintf(f, "ev.%s=%s\n", sev[i].key, ov[i]);
	fclose(f);
	snd_dirty = false;
}
static void snd_devices(int kind) {                  /* kind 0 sinks (Playback), 1 sources (Recording) */
	n_sdev[kind] = 0;
	char defn[200] = "", line[400];
	FILE *f = popen(kind ? "pactl get-default-source 2>/dev/null" : "pactl get-default-sink 2>/dev/null", "r");
	if (f) { if (fgets(defn, sizeof defn, f)) defn[strcspn(defn, "\r\n")] = 0; pclose(f); }
	f = popen(kind ? "pactl list sources 2>/dev/null" : "pactl list sinks 2>/dev/null", "r");
	if (!f) return;
	struct snd_dev *d = NULL;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		const char *t = line; while (*t == ' ' || *t == '\t') t++;
		if (!strncmp(t, "Name: ", 6)) {
			if (n_sdev[kind] >= 12) break;
			d = &sdev[kind][n_sdev[kind]++]; memset(d, 0, sizeof *d);
			snprintf(d->name, sizeof d->name, "%s", t + 6);
			d->def = !strcmp(d->name, defn);
			if (kind && strstr(d->name, ".monitor")) { n_sdev[kind]--; d = NULL; }          /* monitors are not microphones */
		} else if (d && !strncmp(t, "Description: ", 13)) snprintf(d->desc, sizeof d->desc, "%s", t + 13);
	}
	pclose(f);
	if (sdev_sel[kind] < 0 || sdev_sel[kind] >= n_sdev[kind]) { sdev_sel[kind] = -1; for (int i = 0; i < n_sdev[kind]; i++) if (sdev[kind][i].def) sdev_sel[kind] = i; }
}
static cairo_surface_t *png_asset(const char *rel) {
	char p[700]; snprintf(p, sizeof p, "%s/%s", ui_assets_dir(), rel);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
	return s;
}
static void goto_sound(void) {
	page = PAGE_SOUND; snd_tab = 2; snd_row = 0; snd_scroll = 0; snd_dd = 0;
	snd_load(); snd_devices(0); snd_devices(1);
	if (!snd_icons) snd_icons = png_asset("personalize/snd_tree.png");
	if (!snd_play) snd_play = png_asset("personalize/snd_play.png");
	xdg_toplevel_set_title(G.top, "Sound");
}

/* the drop-down lists */
static int cmp_ci(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }
static void fill_schemes(void) {
	struct { char name[200], key[160]; } it[40]; int n = 0;
	static const char *bi[4] = { "none", "glass", "pearl", "default" };
	for (int i = 0; i < 4; i++) {
		if ((!strcmp(bi[i], "glass") || !strcmp(bi[i], "pearl")) && !ui_sound_scheme_installed(bi[i])) continue;
		snprintf(it[n].key, sizeof it[n].key, "%s", bi[i]); sch_display(bi[i], it[n].name, sizeof it[n].name); n++;
	}
	char d[600]; const char *h = getenv("HOME"); snprintf(d, sizeof d, "%s/.config/wayhorn/sound-schemes", h ? h : ".");
	DIR *dir = opendir(d); struct dirent *de;
	while (dir && (de = readdir(dir)) && n < 38) {
		if (de->d_name[0] == '.' || sch_builtin(de->d_name)) continue;
		snprintf(it[n].key, sizeof it[n].key, "%s", de->d_name); snprintf(it[n].name, sizeof it[n].name, "%s", de->d_name); n++;
	}
	if (dir) closedir(dir);
	if (sch_mod) { char dn[180]; sch_display(sch_cur, dn, sizeof dn); snprintf(it[n].key, sizeof it[n].key, "@modified"); snprintf(it[n].name, sizeof it[n].name, "%s (modified)", dn); n++; }
	qsort(it, n, sizeof *it, cmp_ci);                                    /* Vista sorts them by name */
	n_dd = n;
	for (int i = 0; i < n; i++) { snprintf(dd_keys[i], sizeof dd_keys[i], "%s", it[i].key); snprintf(dd_names[i], sizeof dd_names[i], "%s", it[i].name); }
}
static int cmp_path_base(const void *a, const void *b) { const char *x = strrchr(a, '/'), *y = strrchr(b, '/'); return strcasecmp(x ? x + 1 : a, y ? y + 1 : b); }
static void fill_wavs(int ev) {                                       /* (None), the event's file when it is elsewhere, the files of win/Media */
	n_wav = 0; snprintf(wav_paths[n_wav++], sizeof wav_paths[0], "%s", "");
	char m[1100], cur[600]; ev_file(ev, cur, sizeof cur);
	int first = n_wav;
	if (ui_media_dir(m, sizeof m)) {
		DIR *dir = opendir(m); struct dirent *de;
		while (dir && (de = readdir(dir)) && n_wav < 218) {
			size_t l = strlen(de->d_name);
			if (l > 4 && !strcasecmp(de->d_name + l - 4, ".wav")) snprintf(wav_paths[n_wav++], sizeof wav_paths[0], "%s/%s", m, de->d_name);
		}
		if (dir) closedir(dir);
	}
	qsort(wav_paths[first], n_wav - first, sizeof wav_paths[0], cmp_path_base);
	bool have = !cur[0];
	for (int i = 1; i < n_wav; i++) if (!strcmp(wav_paths[i], cur)) have = true;
	if (!have && n_wav < 220) { memmove(wav_paths[2], wav_paths[1], (n_wav - 1) * sizeof wav_paths[0]); snprintf(wav_paths[1], sizeof wav_paths[1], "%s", cur); n_wav++; }
}
static const char *base_of(const char *p) { const char *b = strrchr(p, '/'); return p[0] ? (b ? b + 1 : p) : "(None)"; }

static void snd_tabs(cairo_t *cr) {
	static const char *names[3] = { "Playback", "Recording", "Sounds" };
	double x = 7;
	for (int i = 0; i < 3; i++) {
		double w = round(ui_text_width(PFONT, names[i]) + 18);
		if (i != snd_tab) {
			ui_tab_unselected(cr, x, 10, w, i != snd_tab + 1, i != snd_tab - 1);
			ctext(cr, names[i], x, 12, w, 0x000000);
		}
		x += w;
	}
	ui_tab_page(cr, 6, 27, W - 12, 359);                                  /* the page: from y 27 to 385, as Vista */
	x = 7;
	for (int i = 0; i < 3; i++) {
		double w = round(ui_text_width(PFONT, names[i]) + 18);
		if (i == snd_tab) {            /* two pixels higher than the others, the panel border breaks under it */
			ui_tab_selected(cr, x, 8, w, 27);
			ctext(cr, names[i], x, 10, w, 0x000000);
		}
		x += w;
	}
}
static double snd_tab_x(int i) { static const char *n[3] = { "Playback", "Recording", "Sounds" }; double x = 7; for (int k = 0; k < i; k++) x += round(ui_text_width(PFONT, n[k]) + 18); return x; }
static double snd_tab_w(int i) { static const char *n[3] = { "Playback", "Recording", "Sounds" }; return round(ui_text_width(PFONT, n[i]) + 18); }

static void snd_listbox(cairo_t *cr, double x, double y, double w, double h) {
	ui_list_box(cr, x, y, w, h);
}
static void sbutton(cairo_t *cr, double x, double y, double w, const char *label, bool hot, bool enabled, cairo_surface_t *icon) {   /* Vista's 21 px buttons of this page */
	ui_button_frame(cr, x, y, w, 21, ui_button_state(enabled, hot, hot && pressed_btn, false));
	double g = enabled ? 0.0 : 0.55;
	if (icon) {
		double tw = ui_text_width(PFONT, label), x0 = x + (w - tw - 18) / 2;
		cairo_set_source_surface(cr, icon, x0, y + 3); cairo_paint_with_alpha(cr, enabled ? 1 : 0.45);
		ui_text_mn(cr, PFONT, label, x0 + 18, y + 3, tw + 4, 0, g, g, g, 1, false);
	} else ui_text_mn(cr, PFONT, label, x, y + 3, w, 1, g, g, g, 1, false);
}
static void dotted(cairo_t *cr, double x0, double y0, double x1, double y1) {   /* the tree's lines: every other pixel */
	cairo_set_source_rgb(cr, 0.63, 0.63, 0.63);
	if (y0 == y1) for (double x = x0; x <= x1; x += 2) { cairo_rectangle(cr, x, y0, 1, 1); cairo_fill(cr); }
	else for (double y = y0; y <= y1; y += 2) { cairo_rectangle(cr, x0, y, 1, 1); cairo_fill(cr); }
}
static void snd_icon(cairo_t *cr, int frame, double x, double y) {
	if (!snd_icons) return;
	cairo_save(cr); cairo_rectangle(cr, x, y, 16, 16); cairo_clip(cr);
	cairo_set_source_surface(cr, snd_icons, x - frame * 16, y); cairo_paint(cr); cairo_restore(cr);
}

#define LX 25      /* the list box */
#define LY 196
#define LW 348
#define LH 98
static void draw_sound(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	snd_tabs(cr);
	if (snd_tab == 2) {
		para2(cr, "A sound theme is a set of sounds applied to events in Windows and programs.  You can select an existing scheme or save one you have modified.", 25, 39, W - 54, 0x000000, 13);
		ui_text_mn(cr, PFONT, "Sound Sc&heme:", 25, 85, 160, 0, 0, 0, 0, 1, false);
		char dn[220], d0[180]; sch_display(sch_cur, d0, sizeof d0); snprintf(dn, sizeof dn, sch_mod ? "%s (modified)" : "%s", d0);
		ui_combo_frame(cr, 25, 105, 187, 21, true, hover == 710, snd_dd == 1); text(cr, dn, 30, 107, 160, 0x000000);
		sbutton(cr, 222, 105, 72, "Sa&ve As...", hover == 711, true, NULL);
		sbutton(cr, 299, 105, 72, "&Delete", hover == 712, !sch_builtin(sch_cur), NULL);
		para2(cr, "To change sounds, click a program event in the following list and then select a sound to apply.  You can save the changes as a new sound scheme.", 25, 132, W - 54, 0x000000, 13);
		text(cr, "Program", 25, 176, 80, 0x000000);
		snd_listbox(cr, LX, LY, LW, LH);
		cairo_save(cr); cairo_rectangle(cr, LX + 1, LY + 1, LW - 19, LH - 2); cairo_clip(cr);
		int nr = snd_rows();
		for (int k = 0; k < SND_ROWS + 1; k++) {
			int r = snd_scroll + k; if (r >= nr) break;
			double y = LY + 2 + k * SND_ROW_H;
			int g; int e = row_ev(r, &g);
			const char *label = e < 0 ? ui_sound_groups[g] : sev[e].label;
			double tx = e < 0 ? LX + 26 : LX + 45, tw = ui_text_width(PFONT, label);
			if (e < 0) snd_icon(cr, 0, LX + 5, y);
			else {
				bool last = r + 1 >= nr || row_ev(r + 1, NULL) < 0;      /* the vertical line stops at a group's last event */
				dotted(cr, LX + 13, y, LX + 13, last ? y + 8 : y + SND_ROW_H - 1);
				dotted(cr, LX + 15, y + 8, LX + 23, y + 8);
				char f[600]; ev_file(e, f, sizeof f);
				if (f[0]) snd_icon(cr, 2, LX + 25, y);
			}
			if (r == snd_row) {                                          /* blue when the list has the focus, else a grey frame */
				if (snd_focus) { cairo_rectangle(cr, tx - 2, y, tw + 4, SND_ROW_H); ui_set_highlight(cr); cairo_fill(cr); }
				else { cairo_rectangle(cr, tx - 1.5, y + 0.5, tw + 3, SND_ROW_H - 1); ui_set_face(cr); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.85, 0.85, 0.85); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
			}
			text(cr, label, tx, y, LW - (tx - LX) - 20, r == snd_row && snd_focus ? 0xffffff : 0x000000);
		}
		cairo_restore(cr);
		{ double room = LH - 2 - 32, th = fmax(room * SND_ROWS / nr, 14); ui_scrollbar_v(cr, LX + LW - 18, LY + 1, LH - 2, (room - th) * snd_scroll / (double)(nr - SND_ROWS), th, false); }
		draw_checkbox_sound(cr, 27, 304, snd_startup, hover == 730);
		ui_text_mn(cr, PFONT, "&Play Windows Startup sound", 44, 303, 300, 0, 0, 0, 0, 1, false);
		int ev = row_ev(snd_row, NULL);
		ui_text_mn(cr, PFONT, "&Sounds:", 25, 329, 80, 0, ev >= 0 ? 0 : 0.55, ev >= 0 ? 0 : 0.55, ev >= 0 ? 0 : 0.55, 1, false);
		char f[600] = ""; if (ev >= 0) ev_file(ev, f, sizeof f);
		ui_combo_frame(cr, 25, 344, 187, 21, ev >= 0, ev >= 0 && hover == 731, snd_dd == 2);
		text(cr, base_of(f), 30, 346, 160, ev >= 0 ? 0x000000 : 0x8a8a8a);
		sbutton(cr, 222, 344, 72, "&Test", hover == 732, ev >= 0 && f[0], snd_play);
		sbutton(cr, 299, 344, 72, "&Browse...", hover == 733, ev >= 0, NULL);
		if (snd_dd) {                                                    /* the open list, under its box */
			double x = 25, y = snd_dd == 1 ? 126 : 365, w = 187; int n = snd_dd == 1 ? n_dd : n_wav, vis = n < 12 ? n : 12;
			if (snd_dd == 2 && y + vis * SND_DD_ROW + 2 > H) y = 344 - vis * SND_DD_ROW - 2;
			cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, vis * SND_DD_ROW + 1); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
			cairo_set_source_rgb(cr, 0.39, 0.39, 0.39); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			for (int k = 0; k < vis; k++) {
				int i = snd_dd_scroll + k; if (i >= n) break;
				double yy = y + 1 + k * SND_DD_ROW;
				bool hot = hover == 800 + k;
				const char *lab = snd_dd == 1 ? dd_names[i] : base_of(wav_paths[i]);
				if (hot) { cairo_rectangle(cr, x + 1, yy, w - 2, SND_DD_ROW); ui_set_highlight(cr); cairo_fill(cr); }
				ui_text(cr, PFONT, lab, x + 3, yy - 1, w - 8, 0, hot ? 1 : 0, hot ? 1 : 0, hot ? 1 : 0, 1, false);
			}
		}
	} else {
		int k = snd_tab;
		text(cr, k ? "Select a recording device below to modify its settings:" : "Select a playback device below to modify its settings:", 25, 39, W - 40, 0x000000);
		snd_listbox(cr, 25, 60, 348, 220);
		for (int i = 0; i < n_sdev[k]; i++) {
			double y = 62 + i * 38;
			if (y > 270) break;
			if (i == sdev_sel[k]) { cairo_rectangle(cr, 27, y, 344, 36); cairo_set_source_rgba(cr, 0.55, 0.72, 0.95, 0.35); cairo_fill(cr); }
			cairo_rectangle(cr, 34, y + 5, 26, 26); cairo_set_source_rgb(cr, 0.42, 0.46, 0.52); cairo_fill(cr);
			text(cr, sdev[k][i].desc[0] ? sdev[k][i].desc : sdev[k][i].name, 68, y + 3, 290, 0x000000);
			text(cr, sdev[k][i].def ? "Default Device" : "Ready", 68, y + 19, 290, 0x707070);
		}
		if (!n_sdev[k]) text(cr, "No audio devices were found.", 40, 76, 300, 0x707070);
		sbutton(cr, 25, 344, 100, "&Configure", false, false, NULL);
		sbutton(cr, 194, 344, 90, "&Set Default", hover == 750, sdev_sel[k] >= 0 && !sdev[k][sdev_sel[k]].def, NULL);
		sbutton(cr, 289, 344, 82, "&Properties", false, false, NULL);
	}
	dlg_button(cr, W - 238, 394, 73, "OK", hover == 507, true, true);           /* the dialog's buttons, 6 px from its bottom */
	dlg_button(cr, W - 159, 394, 73, "Cancel", hover == 508, false, true);
	dlg_button(cr, W - 80, 394, 73, "Apply", hover == 509, false, snd_dirty);
}

static int sound_hit(double x, double y) {
	if (snd_dd) {
		double dx = 25, dy = snd_dd == 1 ? 126 : 365, w = 187; int n = snd_dd == 1 ? n_dd : n_wav, vis = n < 12 ? n : 12;
		if (snd_dd == 2 && dy + vis * SND_DD_ROW + 2 > H) dy = 344 - vis * SND_DD_ROW - 2;
		if (inr(x, y, dx, dy, w, vis * SND_DD_ROW + 2)) { int k = (int)((y - dy - 1) / SND_DD_ROW); return k >= 0 && k < vis ? 800 + k : 799; }
		return 799;
	}
	if (inr(x, y, W - 238, 394, 73, 23)) return 507;
	if (inr(x, y, W - 159, 394, 73, 23)) return 508;
	if (inr(x, y, W - 80, 394, 73, 23)) return 509;
	for (int i = 0; i < 3; i++) if (inr(x, y, snd_tab_x(i), 8, snd_tab_w(i), 20)) return 700 + i;
	if (snd_tab == 2) {
		if (inr(x, y, 25, 105, 187, 21)) return 710;
		if (inr(x, y, 222, 105, 72, 21)) return 711;
		if (inr(x, y, 299, 105, 72, 21) && !sch_builtin(sch_cur)) return 712;
		if (inr(x, y, LX + 1, LY + 1, LW - 19, LH - 2)) { int k = (int)((y - LY - 2) / SND_ROW_H); if (k >= 0 && k <= SND_ROWS) return 720 + k; }
		if (inr(x, y, LX + LW - 18, LY + 1, 17, LH - 2)) return y < LY + 17 ? 728 : y > LY + LH - 18 ? 729 : 727;
		if (inr(x, y, 25, 302, 230, 16)) return 730;
		int ev = row_ev(snd_row, NULL);
		if (ev >= 0 && inr(x, y, 25, 344, 187, 21)) return 731;
		if (ev >= 0 && inr(x, y, 222, 344, 72, 21)) return 732;
		if (ev >= 0 && inr(x, y, 299, 344, 72, 21)) return 733;
	} else {
		for (int i = 0; i < 12; i++) if (inr(x, y, 27, 62 + i * 38, 344, 36)) return 740 + i;
		if (inr(x, y, 194, 344, 90, 21)) return 750;
	}
	return -1;
}

static void snd_pick_scheme(const char *key) {
	if (!strcmp(key, "@modified")) return;                               /* already the one on screen */
	snprintf(sch_cur, sizeof sch_cur, "%s", key);
	memset(ov_set, 0, sizeof ov_set); sch_mod = false; snd_dirty = true;
}
static void snd_set_event(int ev, const char *path) {
	snprintf(ov[ev], sizeof ov[ev], "%s", path); ov_set[ev] = true; sch_mod = true; snd_dirty = true;
}
static void snd_scroll_by(int d) { int mx = snd_rows() - SND_ROWS; snd_scroll += d; if (snd_scroll > mx) snd_scroll = mx; if (snd_scroll < 0) snd_scroll = 0; }
static void snd_select_row(int r) {
	if (r >= snd_rows()) r = snd_rows() - 1;
	if (r < 0) r = 0;
	snd_row = r;
	if (snd_row < snd_scroll) snd_scroll = snd_row;
	if (snd_row >= snd_scroll + SND_ROWS) snd_scroll = snd_row - SND_ROWS + 1;
}
static void snd_test(void) {
	int ev = row_ev(snd_row, NULL); char f[600];
	if (ev < 0) return;
	ev_file(ev, f, sizeof f);
	if (f[0] && fork() == 0) { setsid(); execlp("paplay", "paplay", f, (char *)NULL); _exit(127); }
}
static void snd_save_as(void) {
	FILE *pp = popen("wayhorn-dialog --entry --title='Save Scheme As' --text='Save this sound scheme as:' --entry-text='Windows Default (modified)' 2>/dev/null", "r");
	char name[160] = "";
	if (pp) { if (fgets(name, sizeof name, pp)) name[strcspn(name, "\r\n")] = 0; pclose(pp); }
	for (char *c = name; *c; c++) if (*c == '/') *c = '-';
	if (!name[0] || name[0] == '.' || sch_builtin(name)) return;
	char d[600], p[800]; const char *h = getenv("HOME");
	snprintf(d, sizeof d, "%s/.config/wayhorn/sound-schemes", h ? h : "."); mkdir(d, 0755);
	snprintf(p, sizeof p, "%s/%s", d, name);
	FILE *f = fopen(p, "w"); if (!f) return;
	for (int i = 0; i < n_sev; i++) { char ef[600]; ev_file(i, ef, sizeof ef); fprintf(f, "ev.%s=%s\n", sev[i].key, ef); }
	fclose(f);
	snd_pick_scheme(name);
}
static void snd_delete(void) {
	if (sch_builtin(sch_cur)) return;
	if (system("wayhorn-dialog --question --title='Windows' --text='Are you sure you want to delete this sound scheme?' 2>/dev/null") != 0) return;
	char p[800]; const char *h = getenv("HOME");
	snprintf(p, sizeof p, "%s/.config/wayhorn/sound-schemes/%s", h ? h : ".", sch_cur);
	unlink(p);
	snd_pick_scheme("default");
}

static void sound_click(int h) {
	if (snd_dd) {
		if (h >= 800) {
			int i = snd_dd_scroll + h - 800, ev = row_ev(snd_row, NULL);
			if (snd_dd == 1 && i < n_dd) snd_pick_scheme(dd_keys[i]);
			else if (snd_dd == 2 && i < n_wav && ev >= 0) { snd_set_event(ev, wav_paths[i]); if (wav_paths[i][0]) snd_test(); }
		}
		snd_dd = 0; return;
	}
	if (h >= 700 && h <= 702) { snd_tab = h - 700; return; }
	if (h == 710) { fill_schemes(); snd_dd = 1; snd_dd_scroll = 0; snd_focus = false; }
	else if (h == 711) snd_save_as();
	else if (h == 712) snd_delete();
	else if (h >= 720 && h <= 720 + SND_ROWS) { int r = snd_scroll + h - 720; if (r < snd_rows()) snd_select_row(r); snd_focus = true; }
	else if (h == 727 || h == 728 || h == 729) { snd_scroll_by(h == 728 ? -1 : h == 729 ? 1 : py < LY + LH / 2 ? -SND_ROWS : SND_ROWS); }
	else if (h == 730) { snd_startup = !snd_startup; snd_dirty = true; }
	else if (h == 731) { int ev = row_ev(snd_row, NULL); if (ev >= 0) { fill_wavs(ev); snd_dd = 2; snd_dd_scroll = 0; char f[600]; ev_file(ev, f, sizeof f); for (int i = 0; i < n_wav; i++) if (!strcmp(wav_paths[i], f)) snd_dd_scroll = i > 5 ? i - 5 : 0; } }
	else if (h == 732) snd_test();
	else if (h == 733) {
		int ev = row_ev(snd_row, NULL); if (ev < 0) return;
		char m[1100], cmd[1400] = "wayhorn-dialog --file-selection --title='Browse for New Sound' --file-filter='Wave Files (*.wav) | *.wav' 2>/dev/null";
		if (ui_media_dir(m, sizeof m)) snprintf(cmd, sizeof cmd, "wayhorn-dialog --file-selection --title='Browse for New Sound' --filename='%s/' --file-filter='Wave Files (*.wav) | *.wav' 2>/dev/null", m);
		FILE *pp = popen(cmd, "r");
		char path[600] = "";
		if (pp) { if (fgets(path, sizeof path, pp)) path[strcspn(path, "\r\n")] = 0; pclose(pp); }
		if (path[0]) snd_set_event(ev, path);
	}
	else if (h >= 740 && h < 752 && snd_tab < 2) { if (h - 740 < n_sdev[snd_tab]) sdev_sel[snd_tab] = h - 740; }
	else if (h == 750 && snd_tab < 2 && sdev_sel[snd_tab] >= 0) {
		char c[400];
		snprintf(c, sizeof c, "pactl set-default-%s '%s'", snd_tab ? "source" : "sink", sdev[snd_tab][sdev_sel[snd_tab]].name);
		if (system(c) == 0) snd_devices(snd_tab);
	}
	else if (h == 507) { snd_save(); G.running = false; }
	else if (h == 508) G.running = false;
	else if (h == 509 && snd_dirty) snd_save();
	else snd_focus = false;
}
/* the keyboard in the event list: arrows, Home / End */
static bool sound_key(xkb_keysym_t sym) {
	if (page != PAGE_SOUND || snd_tab != 2) return false;
	if (snd_dd) { if (sym == XKB_KEY_Escape) { snd_dd = 0; return true; } return false; }
	if (!snd_focus) return false;
	switch (sym) {
	case XKB_KEY_Up: snd_select_row(snd_row - 1); return true;
	case XKB_KEY_Down: snd_select_row(snd_row + 1); return true;
	case XKB_KEY_Page_Up: snd_select_row(snd_row - SND_ROWS); return true;
	case XKB_KEY_Page_Down: snd_select_row(snd_row + SND_ROWS); return true;
	case XKB_KEY_Home: snd_select_row(0); return true;
	case XKB_KEY_End: snd_select_row(snd_rows() - 1); return true;
	default: return false;
	}
}
static bool sound_wheel(double v) {
	if (page != PAGE_SOUND || snd_tab != 2) return false;
	if (snd_dd) { int n = snd_dd == 1 ? n_dd : n_wav, vis = n < 12 ? n : 12; snd_dd_scroll += v > 0 ? 1 : -1; if (snd_dd_scroll > n - vis) snd_dd_scroll = n - vis; if (snd_dd_scroll < 0) snd_dd_scroll = 0; return true; }
	if (inr(px, py, LX, LY, LW, LH)) { snd_scroll_by(v > 0 ? 3 : -3); return true; }
	return false;
}


