/* Problem Reports and Solutions (wercon.exe); included by explorer.c. A wizard-style window in the VM (2026-12-08): 784 wide,
   the glass header (40) holds the back arrow, the icon and the title; no address bar. Its main page has Vista's blue task
   pane (200 wide). Problems on Linux are programs that crashed: systemd-coredump's list when there is one, else the kernel's
   "segfault" / "traps:" lines in the system log (/var/log/messages is readable on OpenRC + syslog systems), and the
   compositor's own crash reports. Nothing is sent anywhere, so the online parts (Check for new solutions, See problems to
   check, Change settings, the privacy links) are not recreated; "Clear solution and problem history" hides what came
   before ~/.config/wayhorn/problems "cleared=<time>". The details page was not seen in the VM (its rows could not be
   reached from the keyboard): it follows Vista's report layout. */

enum { PR_MAIN, PR_HISTORY, PR_DETAILS };
static int pr_page = PR_MAIN, pr_prev = PR_MAIN, pr_sel = -1; static double pr_scroll;
struct prob { char product[96], exe[64], problem[48], module[96], fault[96]; time_t when; int pid; char sig[16]; };
static struct prob *pb; static int n_pb; static time_t pr_cleared;
static int prob_cmp(const void *a, const void *b) {                  /* by product, then the newest first, as the VM's groups */
	const struct prob *x = a, *y = b; int c = g_utf8_collate(x->product, y->product); if (c) return c; return x->when < y->when ? 1 : x->when > y->when ? -1 : 0;
}
static void pr_cfg_path(char *o, size_t n) { snprintf(o, n, "%s/.config/wayhorn/problems", g_get_home_dir()); }
static void pr_add(const char *exe, time_t when, int pid, const char *module, const char *fault, const char *sig) {
	if (when <= pr_cleared) return;
	static int cap; if (!pb) cap = 0; if (n_pb == cap) { cap = cap ? cap * 2 : 64; pb = realloc(pb, cap * sizeof *pb); }
	struct prob *p = &pb[n_pb++]; memset(p, 0, sizeof *p);
	snprintf(p->exe, sizeof p->exe, "%s", exe); p->when = when; p->pid = pid; snprintf(p->module, sizeof p->module, "%s", module ? module : ""); snprintf(p->fault, sizeof p->fault, "%s", fault ? fault : ""); snprintf(p->sig, sizeof p->sig, "%s", sig ? sig : "APPCRASH");
	snprintf(p->problem, sizeof p->problem, "Stopped working");
	snprintf(p->product, sizeof p->product, "%s", exe);
	static GList *apps; if (!apps) apps = g_app_info_get_all();       /* the program's own name, from its desktop file */
	for (GList *l = apps; l; l = l->next) {
		const char *ex = g_app_info_get_executable(l->data); if (!ex) continue; const char *b = strrchr(ex, '/'); b = b ? b + 1 : ex;
		if (!strncmp(b, exe, strlen(exe)) && (strlen(exe) >= 15 || !strcmp(b, exe))) { snprintf(p->product, sizeof p->product, "%s", g_app_info_get_display_name(l->data)); break; }
	}
}
static time_t pr_syslog_time(const char *l) {                         /* "Dec  6 18:53:59": the year is not in the line */
	struct tm tm = { 0 }; time_t now = time(NULL); struct tm tn; localtime_r(&now, &tn);
	if (!strptime(l, "%b %d %H:%M:%S", &tm)) return 0;
	tm.tm_year = tn.tm_year; tm.tm_isdst = -1; time_t t = mktime(&tm);
	if (t > now + 86400) { tm.tm_year--; t = mktime(&tm); }
	return t;
}
static void pr_load(void) {
	free(pb); pb = NULL; n_pb = 0; pr_cleared = 0;
	{ char p[600], l[128]; pr_cfg_path(p, sizeof p); FILE *f = fopen(p, "r"); while (f && fgets(l, sizeof l, f)) { long v; if (sscanf(l, "cleared=%ld", &v) == 1) pr_cleared = v; } if (f) fclose(f); }
	bool done = false;
	char *cd = g_find_program_in_path("coredumpctl");
	if (cd) {                                                          /* systemd: "TIME PID UID GID SIG COREFILE EXE SIZE" */
		FILE *f = popen("timeout 10 coredumpctl list --no-pager --no-legend -q 2>/dev/null", "r"); char l[1024];
		while (f && fgets(l, sizeof l, f)) {
			char dow[8], date[16], tim[16], tz[16], sig[16], core[16], exe[512]; int pid, uid, gid;
			if (sscanf(l, "%7s %15s %15s %15s %d %d %d %15s %15s %511s", dow, date, tim, tz, &pid, &uid, &gid, sig, core, exe) < 10) continue;
			struct tm tm = { 0 }; char dt[40]; snprintf(dt, sizeof dt, "%s %s", date, tim); if (!strptime(dt, "%Y-%m-%d %H:%M:%S", &tm)) continue; tm.tm_isdst = -1;
			const char *b = strrchr(exe, '/'); pr_add(b ? b + 1 : exe, mktime(&tm), pid, NULL, sig, "APPCRASH"); done = true;
		}
		if (f) pclose(f); g_free(cd);
	}
	if (!done) {                                                       /* the kernel's reports in the system log */
		const char *logs[] = { "/var/log/messages", "/var/log/syslog", "/var/log/kern.log", NULL };
		for (int k = 0; logs[k] && !done; k++) {
			FILE *f = fopen(logs[k], "r"); if (!f) continue; done = true; char l[1024];
			while (fgets(l, sizeof l, f)) {
				char *seg = strstr(l, ": segfault at "), *trap = strstr(l, " traps: ");
				if (!seg && !trap) continue;
				char exe[64] = "", mod[96] = "", fault[96] = ""; int pid = 0; const char *who;
				if (trap) { who = trap + 8; } else { who = seg; while (who > l && who[-1] != ' ') who--; }
				if (sscanf(who, "%63[^[][%d]", exe, &pid) < 1 || !exe[0]) continue;
				char *in = strstr(l, " in "); if (in) { sscanf(in + 4, "%95[^[ ]", mod); }
				if (seg) { char a[40] = ""; int er = 0; sscanf(seg, ": segfault at %39s ip %*s sp %*s error %d", a, &er); snprintf(fault, sizeof fault, "Segmentation fault at %s (error %d)", a, er); }
				else { char *g = strstr(trap, "]"); if (g) { char t[90] = ""; sscanf(g + 1, " %89[^i]", t); g_strstrip(t); snprintf(fault, sizeof fault, "%s", t); } }
				pr_add(exe, pr_syslog_time(l), pid, mod, fault, seg ? "APPCRASH" : "BEX");
			}
			fclose(f);
		}
	}
	{ char d[600]; snprintf(d, sizeof d, "%s/wayhorn", g_get_user_state_dir()); DIR *dd = opendir(d); struct dirent *e;   /* the compositor's crash reports */
	  while (dd && (e = readdir(dd))) { if (strncmp(e->d_name, "crash-", 6)) continue; char p[900]; snprintf(p, sizeof p, "%s/%s", d, e->d_name); struct stat st; if (stat(p, &st) == 0) pr_add("wayhorn-compositor", st.st_mtime, 0, NULL, "The compositor crashed and restarted", "APPCRASH"); }
	  if (dd) closedir(dd); }
	qsort(pb, n_pb, sizeof *pb, prob_cmp);
}
static void pr_clear(void) {
	char p[600]; pr_cfg_path(p, sizeof p); { char d[600]; snprintf(d, sizeof d, "%s/.config/wayhorn", g_get_home_dir()); g_mkdir_with_parents(d, 0755); }
	FILE *f = fopen(p, "w"); if (f) { fprintf(f, "cleared=%ld\n", (long)time(NULL)); fclose(f); }
	pr_load();
}

/* the history list: groups by product, each problem a row; row index -> problem (-1 a group header) */
static int pr_rows(int *prob_of, int max) {
	int n = 0;
	for (int i = 0; i < n_pb && n < max; i++) { if (!i || strcmp(pb[i].product, pb[i - 1].product)) prob_of[n++] = -1 - i; if (n < max) prob_of[n++] = i; }
	return n;
}
/* a group header is 22 high with 3 more above it after the first group, a problem row 20 (the VM: 174, 196, 216, 239) */
static double pr_row_h(int *prob_of, int k) { return prob_of[k] < 0 ? 22 + (k ? 3 : 0) : 20; }
static double pr_row_y(int *prob_of, int r) { double y = 0; for (int k = 0; k < r; k++) y += pr_row_h(prob_of, k); return y + (prob_of[r] < 0 && r ? 3 : 0); }
static struct rect pr_r[12];
static void pr_date(time_t t, char *o, size_t n) { struct tm tm; localtime_r(&t, &tm); strftime(o, n, "%d/%m/%Y %H.%M", &tm); }
static cairo_surface_t *pr_icon(void) { return cd_png("c_problem"); }
static void pr_band(cairo_t *cr, const char *b, int idx) {
	double vb = G.h - 43; cairo_set_source_rgb(cr, 240 / 255.0, 240 / 255.0, 240 / 255.0); cairo_rectangle(cr, 0, vb, G.w, G.h - vb); cairo_fill(cr);
	pr_r[idx] = (struct rect){ G.w - 89, G.h - 33, 78, 21 }; bool hot = inr(pr_r[idx], px, py);
	ui_button_frame(cr, pr_r[idx].x, pr_r[idx].y, pr_r[idx].w, pr_r[idx].h, ui_button_state(true, hot, hot && mouse_down, true)); ui_text_mn(cr, ui_font, b, pr_r[idx].x, pr_r[idx].y + 3, pr_r[idx].w, 1, 0, 0, 0, 1, false);
}
static void draw_pr(cairo_t *cr) {
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	wiz_head(cr, "Problem Reports and Solutions", pr_icon(), pr_page != PR_MAIN);
	double top = 44, H = G.h; memset(pr_r, 0, sizeof pr_r);             /* the VM's page starts a little lower than the Burn wizard's */
	if (pr_page == PR_MAIN) {
		draw_nav_panel(cr, top, H);
		ui_text(cr, ui_font, "Tasks", 28, top + 14, 150, 0, NAVH, 1, false);
		{ pr_r[0] = (struct rect){ 27, top + 38, 150, 18 }; bool hot = inr(pr_r[0], px, py); ui_text_mn(cr, ui_font, "&View problem history", 28, top + 40, 172, 0, hot ? 0.85 : 1, 1, 1, 1, false); }
		{ pr_r[1] = (struct rect){ 27, top + 63, 160, 33 }; bool hot = inr(pr_r[1], px, py); double g = hot ? 0.85 : 1;   /* two lines, as the pane is narrow */
		  ui_text(cr, ui_font, "Clear solution and problem", 28, top + 65, 172, 0, g, 1, 1, 1, false); ui_text_mn(cr, ui_font, "&history", 28, top + 80, 172, 0, g, 1, 1, 1, false); }
		{ double hx = G.w - 27, hy = top + 1; r_help = (struct rect){ hx, hy, 16, 16 };   /* the blue ? */
		  cairo_new_path(cr); cairo_arc(cr, hx + 8, hy + 8, 7.5, 0, 2 * M_PI); cairo_pattern_t *hg = cairo_pattern_create_radial(hx + 7, hy + 4, 1, hx + 8, hy + 8, 9); cairo_pattern_add_color_stop_rgb(hg, 0, 0.55, 0.78, 1); cairo_pattern_add_color_stop_rgb(hg, 1, 0.08, 0.30, 0.72);
		  cairo_set_source(cr, hg); cairo_fill_preserve(cr); cairo_pattern_destroy(hg); cairo_set_source_rgba(cr, 1, 1, 1, 0.85); cairo_set_line_width(cr, 1); cairo_stroke(cr); ui_text(cr, "Segoe UI Bold 9", "?", hx - 1, hy - 1, 18, 1, 1, 1, 1, 1, false); }
		ui_text(cr, "Segoe UI 12", "Solve problems on your computer", 223, top + 17, G.w - 260, 0, HDG, 1, false);
		ui_text(cr, ui_font, "Check online for solutions or see more information about problems on your computer. If solutions to", 223, top + 46, G.w - 240, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "install are available, install them before taking other steps to solve problems.", 223, top + 61, G.w - 240, 0, 0, 0, 0, 1, false);
		static const char *hd[2] = { "Solutions to install", "Information about other problems" };
		for (int k = 0; k < 2; k++) {
			double y = top + 90 + k * 83;
			ui_text(cr, ui_font, hd[k], 223, y, 300, 0, 0, 0, 0, 1, false);
			cairo_set_source_rgb(cr, 0.80, 0.80, 0.80); cairo_rectangle(cr, 223, y + 16, G.w - 235, 1); cairo_fill(cr);
			ui_text(cr, ui_font, "No solutions found", 225, y + 24, 300, 0, 0.55, 0.55, 0.55, 1, false);
		}
		return;
	}
	if (pr_page == PR_HISTORY) {
		ui_text(cr, "Segoe UI 12", n_pb ? "Problems Windows has identified" : "No problems have been identified", 11, top + 17, G.w - 40, 0, HDG, 1, false);
		struct rect b = { 11, top + 55, G.w - 22, G.h - 43 - (top + 55) - 11 }; pr_r[5] = b;
		dfp_listbox(cr, b);
		static const char *hn[4] = { "Product", "Problem", "Date", "Status" }; double cw[4] = { 230, 230, 140, 115 };
		dfp_header(cr, b.x + 1, b.y + 1, b.w - 2, hn, cw, 4);
		static int po[2400]; int nr = pr_rows(po, 2400);
		cairo_save(cr); cairo_rectangle(cr, b.x + 1, b.y + 23, b.w - 2, b.h - 24); cairo_clip(cr);
		double content = nr ? pr_row_y(po, nr - 1) + 26 : 0; bool sb = content > b.h - 24;
		for (int r = 0; r < nr; r++) {
			double y = b.y + 24 + pr_row_y(po, r) - pr_scroll; if (y + 22 < b.y + 23 || y > b.y + b.h) continue;
			if (po[r] < 0) {
				struct prob *p = &pb[-1 - po[r]]; int cnt = 0; for (int k = -1 - po[r]; k < n_pb && !strcmp(pb[k].product, p->product); k++) cnt++;
				char t[140]; if (cnt > 1) snprintf(t, sizeof t, "%s (%d)", p->product, cnt); else snprintf(t, sizeof t, "%s", p->product);
				cairo_surface_t *ai = ui_icon_or_app(p->exe, 16); if (ai) { double k = 16.0 / cairo_image_surface_get_width(ai); cairo_save(cr); cairo_translate(cr, b.x + 11, y + 3); cairo_scale(cr, k, k); cairo_set_source_surface(cr, ai, 0, 0); cairo_paint(cr); cairo_restore(cr); }
				ui_text(cr, ui_font, t, b.x + 28, y + 3, 400, 0, 0.12, 0.25, 0.62, 1, false);
				double lx = b.x + 28 + ui_text_width(ui_font, t) + 6, rx = b.x + b.w - (sb ? 18 : 0) - 26;
				cairo_set_source_rgb(cr, 0.70, 0.78, 0.90); cairo_rectangle(cr, lx, y + 11, rx - lx, 1); cairo_fill(cr);
				cairo_set_source_rgb(cr, 0.12, 0.25, 0.62); cairo_set_line_width(cr, 1.5); cairo_move_to(cr, rx + 8, y + 13); cairo_line_to(cr, rx + 11, y + 10); cairo_line_to(cr, rx + 14, y + 13); cairo_stroke(cr);
				continue;
			}
			struct prob *p = &pb[po[r]]; bool sel = po[r] == pr_sel;
			if (sel) { ui_set_highlight(cr); cairo_rectangle(cr, b.x + 2, y, b.w - 4 - (sb ? 17 : 0), 20); cairo_fill(cr); }
			double g = sel ? 1 : 0; char d[40]; pr_date(p->when, d, sizeof d);
			ui_text(cr, ui_font_bold, p->product, b.x + 38, y + 3, cw[0] - 40, 0, g, g, g, 1, false);
			ui_text(cr, ui_font_bold, p->problem, b.x + cw[0] + 6, y + 3, cw[1] - 10, 0, g, g, g, 1, false);
			ui_text(cr, ui_font_bold, d, b.x + cw[0] + cw[1] + 6, y + 3, cw[2] - 10, 0, g, g, g, 1, false);
			ui_text(cr, ui_font_bold, "Not Reported", b.x + cw[0] + cw[1] + cw[2] + 6, y + 3, cw[3] - 10, 0, g, g, g, 1, false);
		}
		cairo_restore(cr);
		dfp_scrollbar(cr, (struct rect){ b.x, b.y + 22, b.w, b.h - 22 }, content + 24, pr_scroll);
		pr_band(cr, "&OK", 6);
		return;
	}
	/* PR_DETAILS: one report */
	struct prob *p = pr_sel >= 0 && pr_sel < n_pb ? &pb[pr_sel] : NULL; if (!p) return;
	cairo_surface_t *ai = ui_icon_or_app(p->exe, 32); if (ai) { double k = 32.0 / cairo_image_surface_get_width(ai); cairo_save(cr); cairo_translate(cr, 11, top + 14); cairo_scale(cr, k, k); cairo_set_source_surface(cr, ai, 0, 0); cairo_paint(cr); cairo_restore(cr); }
	ui_text(cr, "Segoe UI 12", p->product, 52, top + 17, G.w - 80, 0, HDG, 1, false);
	char d[40]; pr_date(p->when, d, sizeof d);
	const char *k1[3] = { "Problem", "Date", "Status" }; const char *v1[3] = { p->problem, d, "Not Reported" };
	for (int i = 0; i < 3; i++) { ui_text(cr, ui_font_bold, k1[i], 52, top + 56 + i * 20, 120, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, v1[i], 182, top + 56 + i * 20, G.w - 200, 0, 0, 0, 0, 1, false); }
	ui_text(cr, ui_font_bold, "Description", 52, top + 126, 200, 0, 0, 0, 0, 1, false);
	char ds[200]; snprintf(ds, sizeof ds, "%s stopped working and was closed.", p->exe); ui_text(cr, ui_font, ds, 52, top + 146, G.w - 70, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font_bold, "Problem signature", 52, top + 180, 200, 0, 0, 0, 0, 1, false);
	char pid[16]; snprintf(pid, sizeof pid, "%d", p->pid);
	const char *k2[5] = { "Problem Event Name:", "Application Name:", "Process ID:", "Fault Module Name:", "Exception:" };
	const char *v2[5] = { p->sig, p->exe, p->pid ? pid : "", p->module[0] ? p->module : "(unknown)", p->fault };
	for (int i = 0; i < 5; i++) { ui_text(cr, ui_font, k2[i], 70, top + 200 + i * 17, 160, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, v2[i], 240, top + 200 + i * 17, G.w - 260, 0, 0, 0, 0, 1, false); }
	pr_r[7] = (struct rect){ 52, top + 300, ui_text_width(ui_font, "Copy to clipboard"), 17 }; ul(cr, "Copy to clipboard", 52, top + 300, inr(pr_r[7], px, py));
	pr_band(cr, "&OK", 6);
}
static void pr_go(int page) { pr_prev = pr_page; pr_page = page; pr_scroll = page == PR_HISTORY && pr_prev == PR_DETAILS ? pr_scroll : 0; }
static void pr_back(void) { if (pr_page == PR_DETAILS) pr_page = PR_HISTORY; else pr_page = PR_MAIN; }
static void pr_click(bool down) {
	if (down) return;
	if (pr_page != PR_MAIN && inr(wiz_back_r, px, py)) { pr_back(); return; }
	if (pr_page == PR_MAIN) {
		if (inr(pr_r[0], px, py)) { pr_load(); pr_go(PR_HISTORY); }
		else if (inr(pr_r[1], px, py)) {                               /* Vista asks first */
			FILE *f = popen("zenity --question --title='Problem Reports and Solutions' --text='Are you sure you want to delete all problem reports and solutions?' --ok-label='Clear All' --cancel-label='Cancel' 2>/dev/null; echo $?", "r");
			char l[16] = ""; if (f) { if (!fgets(l, sizeof l, f)) l[0] = 0; pclose(f); } if (atoi(l) == 0 && l[0]) pr_clear();
		}
		return;
	}
	if (inr(pr_r[6], px, py)) { pr_back(); return; }
	if (pr_page == PR_HISTORY && inr(pr_r[5], px, py) && py > pr_r[5].y + 23) {
		static int po[2400]; int nr = pr_rows(po, 2400);
		for (int r = 0; r < nr; r++) { double y = pr_r[5].y + 24 + pr_row_y(po, r) - pr_scroll; if (py >= y && py < y + 20 && po[r] >= 0) {
			static long last; static int lr = -1; long t = now_ms(); bool dbl = lr == po[r] && t - last < 400; last = t; lr = po[r];
			pr_sel = po[r]; if (dbl) pr_go(PR_DETAILS); return; } }
	}
	if (pr_page == PR_DETAILS && inr(pr_r[7], px, py) && pr_sel >= 0) {   /* the report, as text */
		struct prob *p = &pb[pr_sel]; char d[40]; pr_date(p->when, d, sizeof d);
		char *t = g_strdup_printf("Product\n%s\n\nProblem\n%s\n\nDate\n%s\n\nStatus\nNot Reported\n\nProblem signature\nProblem Event Name:\t%s\nApplication Name:\t%s\nProcess ID:\t%d\nFault Module Name:\t%s\nException:\t%s\n", p->product, p->problem, d, p->sig, p->exe, p->pid, p->module, p->fault);
		int fd[2]; if (pipe(fd) == 0) { pid_t c = fork(); if (c == 0) { dup2(fd[0], 0); close(fd[0]); close(fd[1]); execlp("wl-copy", "wl-copy", (char *)NULL); _exit(127); } close(fd[0]); if (write(fd[1], t, strlen(t)) < 0) { } close(fd[1]); }
		g_free(t);
	}
}
static void pr_axis(double dy) {
	if (pr_page != PR_HISTORY) return; static int po[2400]; int nr = pr_rows(po, 2400); double content = nr ? pr_row_y(po, nr - 1) + 50 : 0;
	pr_scroll = fmin(fmax(0, content - (pr_r[5].h - 22)), fmax(0, pr_scroll + (dy > 0 ? 60 : -60)));
}
static bool pr_key(xkb_keysym_t sym) {
	if (!pr_mode) return false;
	if (sym == XKB_KEY_BackSpace || (sym == XKB_KEY_Left && (xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0))) { pr_back(); return true; }
	if (pr_page == PR_HISTORY && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) && pr_sel >= 0) { pr_go(PR_DETAILS); return true; }
	if (pr_page == PR_HISTORY && (sym == XKB_KEY_Down || sym == XKB_KEY_Up) && n_pb) { pr_sel = pr_sel < 0 ? 0 : pr_sel + (sym == XKB_KEY_Down ? 1 : -1); if (pr_sel < 0) pr_sel = 0; if (pr_sel >= n_pb) pr_sel = n_pb - 1; return true; }
	return false;
}
