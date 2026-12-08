/* Date and Time (timedate.cpl), the parts behind its buttons; included by explorer.c. Measured in the VM:
 *   Additional Clocks tab: two clocks, each with its time zone and display name (shown by the taskbar clock's flyout);
 *   Internet Time tab: what the system's time service (chrony, ntpd, systemd-timesyncd) does, and "Change settings...";
 *   Date and Time Settings (--dtset, 386 x 350): a calendar, the clock and a time box with spin buttons;
 *   Time Zone Settings (--tzset, 427 x 210) and Internet Time Settings (--inetset, 427 x 225).
 * Changing the clock, the zone or the time service needs root: it runs through pkexec, which shows Wayhorn's UAC prompt. */

/* ---- the zones: every entry of zone1970.tab and UTC, as "(GMT+01:00) Europe/Rome", sorted by offset then name ---- */
struct tzent { char id[64]; char label[96]; long off; };
static struct tzent *tzs; static int n_tz;
static const char *tz_labels[700];
static int tz_cmp(const void *a, const void *b) { const struct tzent *x = a, *y = b; return x->off != y->off ? (x->off < y->off ? -1 : 1) : strcmp(x->id, y->id); }
static void tz_load(void) {
	if (tzs) return;
	tzs = calloc(700, sizeof *tzs);
	char *old = getenv("TZ") ? strdup(getenv("TZ")) : NULL;
	time_t now = time(NULL);
	FILE *f = fopen("/usr/share/zoneinfo/zone1970.tab", "r"); if (!f) f = fopen("/usr/share/zoneinfo/zone.tab", "r");
	char line[512];
	const char *extra[1] = { "UTC" };
	for (int pass = 0; pass < 2; pass++) {
		while (n_tz < 699) {
			char id[64] = "";
			if (pass == 0) { if (!f || !fgets(line, sizeof line, f)) break; if (line[0] == '#') continue; char a[64], b[64]; if (sscanf(line, "%63s %63s %63s", a, b, id) != 3) continue; }
			else { if (n_tz && !strcmp(tzs[n_tz - 1].id, extra[0])) break; snprintf(id, sizeof id, "%s", extra[0]); }
			setenv("TZ", id, 1); tzset();
			struct tm tm; localtime_r(&now, &tm);
			struct tzent *z = &tzs[n_tz++];
			snprintf(z->id, sizeof z->id, "%s", id); z->off = tm.tm_gmtoff;
			long o = labs(z->off);
			char nice[64]; snprintf(nice, sizeof nice, "%s", id); for (char *c = nice; *c; c++) if (*c == '_') *c = ' ';
			if (!z->off) snprintf(z->label, sizeof z->label, "(GMT) %s", nice);
			else snprintf(z->label, sizeof z->label, "(GMT%c%02ld:%02ld) %s", z->off < 0 ? '-' : '+', o / 3600, (o % 3600) / 60, nice);
			if (pass == 1) break;
		}
	}
	if (f) fclose(f);
	if (old) { setenv("TZ", old, 1); free(old); } else unsetenv("TZ");
	tzset();
	qsort(tzs, n_tz, sizeof *tzs, tz_cmp);
	for (int i = 0; i < n_tz; i++) tz_labels[i] = tzs[i].label;
}
static int tz_index(const char *id) { tz_load(); for (int i = 0; i < n_tz; i++) if (!strcmp(tzs[i].id, id)) return i; return -1; }
static void tz_current(char *out, size_t n) {                     /* the system's zone, from /etc/localtime */
	snprintf(out, n, "UTC");
	char l[PATH_MAX]; ssize_t k = readlink("/etc/localtime", l, sizeof l - 1);
	if (k > 0) { l[k] = 0; char *z = strstr(l, "zoneinfo/"); if (z) snprintf(out, n, "%s", z + 9); }
	else { FILE *f = fopen("/etc/timezone", "r"); if (f) { if (fgets(out, (int)n, f)) out[strcspn(out, "\r\n")] = 0; fclose(f); } }
}

/* ---- a scrollable drop-down list in a popup of its own (the zone lists are hundreds long) ---- */
static struct { struct wl_surface *surf; struct xdg_surface *xs; struct xdg_popup *xp; bool configured; const char **items; cairo_surface_t **icons; int n, vis, scroll, hover, sel, w, h, row; void (*pick)(int); } LP;
#define LP_ROW (LP.row)
static cairo_surface_t **lp_next_icons;                             /* set just before lp_open: a 16 px icon per item (AutoPlay's lists), rows of 18 px */
static void lp_close(void) {
	if (!LP.surf) return;
	xdg_popup_destroy(LP.xp); xdg_surface_destroy(LP.xs); wl_surface_destroy(LP.surf);
	LP.surf = NULL; LP.configured = false;
	if (ptr_surf && ptr_surf != G.surface) ptr_surf = NULL;
}
static void lp_paint(void) {
	if (!LP.surf || !LP.configured) return;
	int w = LP.w, h = LP.h, stride = w * 4; size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-list", MFD_CLOEXEC); if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *b = calloc(1, sizeof *b); b->data = data; b->size = size; wl_buffer_add_listener(wb, &buffer_listener, b);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	bool sb = LP.n > LP.vis; double lw = w - (sb ? 17 : 0) - 2;
	for (int r = 0; r < LP.vis && LP.scroll + r < LP.n; r++) {
		int i = LP.scroll + r; bool hv = i == LP.hover;
		if (hv) { ui_set_highlight(cr); cairo_rectangle(cr, 1, 1 + r * LP_ROW, lw, LP_ROW); cairo_fill(cr); }
		double tx = 4;
		if (LP.icons) { if (LP.icons[i]) { cairo_set_source_surface(cr, LP.icons[i], 4, 2 + r * LP_ROW); cairo_paint(cr); } tx = 23; }
		ui_text(cr, ui_font, LP.items[i], tx, 1 + r * LP_ROW + (LP.icons ? 1 : 0), lw - tx - 2, 0, hv, hv, hv, 1, false);
	}
	if (sb) { double tr = h - 2 - 32, th = fmax(17, tr * LP.vis / LP.n); ui_scrollbar_v(cr, w - 18, 1, h - 2, (tr - th) * LP.scroll / fmax(1, LP.n - LP.vis), th, false); }
	cairo_set_source_rgb(cr, 0.39, 0.39, 0.39); cairo_set_line_width(cr, 1); cairo_rectangle(cr, 0.5, 0.5, w - 1, h - 1); cairo_stroke(cr);
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(LP.surf, wb, 0, 0); wl_surface_damage_buffer(LP.surf, 0, 0, w, h); wl_surface_commit(LP.surf);
}
static void lp_xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); LP.configured = true; lp_paint(); }
static const struct xdg_surface_listener lp_xs_l = { lp_xs_configure };
static void lp_popup_configure(void *d, struct xdg_popup *x, int32_t a, int32_t b, int32_t c, int32_t e) { (void)d; (void)x; (void)a; (void)b; (void)c; (void)e; }
static void lp_popup_done(void *d, struct xdg_popup *x) { (void)d; (void)x; lp_close(); redraw(); }
static const struct xdg_popup_listener lp_popup_l = { .configure = lp_popup_configure, .popup_done = lp_popup_done };
static void lp_open(struct rect anchor, int w, const char **items, int n, int sel, void (*pick)(int)) {
	lp_close();
	LP.items = items; LP.n = n; LP.sel = sel; LP.hover = sel; LP.pick = pick; LP.icons = lp_next_icons; lp_next_icons = NULL; LP.row = LP.icons ? 18 : 15;
	LP.vis = n < 20 ? n : 20; LP.w = w; LP.h = LP.vis * LP_ROW + 2;
	LP.scroll = sel - LP.vis / 2; if (LP.scroll > n - LP.vis) LP.scroll = n - LP.vis; if (LP.scroll < 0) LP.scroll = 0;
	LP.surf = wl_compositor_create_surface(G.compositor);
	LP.xs = xdg_wm_base_get_xdg_surface(G.wm, LP.surf);
	xdg_surface_add_listener(LP.xs, &lp_xs_l, NULL);
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(G.wm);
	xdg_positioner_set_size(pos, LP.w, LP.h);
	xdg_positioner_set_anchor_rect(pos, (int)anchor.x, (int)anchor.y, (int)anchor.w, (int)anchor.h);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y);
	LP.xp = xdg_surface_get_popup(LP.xs, G.xsurf, pos);
	xdg_positioner_destroy(pos);
	xdg_popup_add_listener(LP.xp, &lp_popup_l, NULL);
	xdg_popup_grab(LP.xp, G.seat, last_serial);
	wl_surface_commit(LP.surf);
}
static bool lp_motion(double x, double y) {
	if (!LP.surf || ptr_surf != LP.surf) return false;
	if (LP.n > LP.vis && x > LP.w - 18) return true;
	int h = LP.scroll + (int)((y - 1) / LP_ROW); if (h >= LP.n) h = LP.n - 1;
	if (h != LP.hover) { LP.hover = h; lp_paint(); }
	return true;
}
static bool lp_button(bool down, double x, double y) {
	if (!LP.surf || ptr_surf != LP.surf) return false;
	if (LP.n > LP.vis && x > LP.w - 18) {                            /* the scroll bar: page up / down */
		if (down) { LP.scroll += y < LP.h / 2.0 ? -LP.vis : LP.vis; if (LP.scroll > LP.n - LP.vis) LP.scroll = LP.n - LP.vis; if (LP.scroll < 0) LP.scroll = 0; lp_paint(); }
		return true;
	}
	if (!down && LP.hover >= 0 && LP.hover < LP.n) { void (*p)(int) = LP.pick; int i = LP.hover; lp_close(); if (p) p(i); redraw(); }
	return true;
}
static bool lp_axis(double dy) {
	if (!LP.surf || ptr_surf != LP.surf) return false;
	LP.scroll += dy > 0 ? 3 : -3; if (LP.scroll > LP.n - LP.vis) LP.scroll = LP.n - LP.vis; if (LP.scroll < 0) LP.scroll = 0;
	lp_paint(); return true;
}

/* ---- running a root command through pkexec, out of the event loop; the result comes back as an exit status ---- */
static pid_t dt_job; static int dt_job_status = -1; static char dt_job_msg[200];
static void dt_root(const char *script) {
	if (dt_job) return;
	dt_job_status = -1;
	pid_t p = fork();
	if (p == 0) { setsid(); execlp("pkexec", "pkexec", "/bin/sh", "-c", script, (char *)NULL); _exit(127); }
	dt_job = p;
}
static bool dt_job_poll(void) {                                    /* true when a job has just ended */
	if (!dt_job) return false;
	int st; if (waitpid(dt_job, &st, WNOHANG) != dt_job) return false;
	dt_job = 0; dt_job_status = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
	return true;
}

/* ---- the time service: which one, whether it runs, and its server ---- */
enum { TS_NONE, TS_TIMESYNCD, TS_CHRONY, TS_NTPD };
static int ts_kind(void) {
	if (!access("/run/systemd/system", F_OK) && !access("/usr/lib/systemd/systemd-timesyncd", X_OK)) return TS_TIMESYNCD;
	if (!access("/usr/sbin/chronyd", X_OK) || !access("/usr/bin/chronyd", X_OK)) return TS_CHRONY;
	if (!access("/usr/sbin/ntpd", X_OK) || !access("/usr/bin/ntpd", X_OK)) return TS_NTPD;
	if (!access("/run/systemd/system", F_OK)) return TS_TIMESYNCD;
	return TS_NONE;
}
static bool proc_runs(const char *comm) {
	DIR *d = opendir("/proc"); struct dirent *e; bool found = false;
	while (d && !found && (e = readdir(d))) { if (e->d_name[0] < '0' || e->d_name[0] > '9') continue; char p[300], n[64] = ""; snprintf(p, sizeof p, "/proc/%s/comm", e->d_name); FILE *f = fopen(p, "r"); if (!f) continue; if (fgets(n, sizeof n, f)) n[strcspn(n, "\n")] = 0; fclose(f); found = !strcmp(n, comm); }
	if (d) closedir(d);
	return found;
}
static bool ts_running(int k) { return k == TS_CHRONY ? proc_runs("chronyd") : k == TS_NTPD ? proc_runs("ntpd") : k == TS_TIMESYNCD ? proc_runs("systemd-timesyn") : false; }
static const char *ts_conf(int k) {
	if (k == TS_CHRONY) return !access("/etc/chrony/chrony.conf", R_OK) ? "/etc/chrony/chrony.conf" : "/etc/chrony.conf";
	if (k == TS_NTPD) return "/etc/ntp.conf";
	if (k == TS_TIMESYNCD) return "/etc/systemd/timesyncd.conf";
	return NULL;
}
static void ts_server(int k, char *out, size_t n) {                /* the first server / pool named in its configuration */
	snprintf(out, n, "%s", k == TS_TIMESYNCD ? "time.nist.gov" : "pool.ntp.org");
	const char *c = ts_conf(k); FILE *f = c ? fopen(c, "r") : NULL; char l[300];
	while (f && fgets(l, sizeof l, f)) {
		char a[32], b[200];
		if (k == TS_TIMESYNCD) { if (sscanf(l, "NTP=%199s", b) == 1) { snprintf(out, n, "%s", b); break; } }
		else if (sscanf(l, "%31s %199s", a, b) == 2 && (!strcmp(a, "server") || !strcmp(a, "pool"))) { snprintf(out, n, "%s", b); break; }
	}
	if (f) fclose(f);
}
static const char *ts_servers[6] = { "pool.ntp.org", "time.windows.com", "time.nist.gov", "time.google.com", "time.cloudflare.com", "europe.pool.ntp.org" };

/* ---- the Additional Clocks tab: ~/.config/wayhorn/clocks "clockN=on|zone|name" ---- */
static struct { bool on; char zone[64]; char name[48]; } xclk[2]; static bool xclk_loaded, dt_dirty; static int dt_edit = -1;
static void xclk_path(char *o, size_t n) { const char *h = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/clocks", h ? h : "."); }
static void xclk_load(void) {
	if (xclk_loaded) return;
	xclk_loaded = true;
	char cz[64]; tz_current(cz, sizeof cz);
	for (int i = 0; i < 2; i++) { xclk[i].on = false; snprintf(xclk[i].zone, sizeof xclk[i].zone, "%s", cz); snprintf(xclk[i].name, sizeof xclk[i].name, "Clock %d", i + 1); }
	char p[600], l[300]; xclk_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	while (f && fgets(l, sizeof l, f)) {
		int k, on; char z[64], nm[48] = "";
		if (sscanf(l, "clock%d=%d|%63[^|]|%47[^\n]", &k, &on, z, nm) >= 3 && k >= 1 && k <= 2) { xclk[k - 1].on = on; snprintf(xclk[k - 1].zone, sizeof xclk[k - 1].zone, "%s", z); if (nm[0]) snprintf(xclk[k - 1].name, sizeof xclk[k - 1].name, "%s", nm); }
	}
	if (f) fclose(f);
}
static void xclk_save(void) {
	char p[600], d[600]; xclk_path(p, sizeof p); snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	FILE *f = fopen(p, "w"); if (!f) return;
	for (int i = 0; i < 2; i++) fprintf(f, "clock%d=%d|%s|%s\n", i + 1, xclk[i].on, xclk[i].zone, xclk[i].name);
	fclose(f);
}
static int xclk_pick_for;
static void xclk_pick(int i) { if (i >= 0 && i < n_tz) { snprintf(xclk[xclk_pick_for].zone, sizeof xclk[0].zone, "%s", tzs[i].id); dt_dirty = true; } }

/* text wrapped at word boundaries to width w, 15 px a line */
static void dt_para(cairo_t *cr, const char *t, double x, double y, double w) {
	char buf[600]; snprintf(buf, sizeof buf, "%s", t);
	char *p = buf;
	while (*p) {
		char *best = NULL, *q = p;
		while (1) {
			char *sp = strchr(q, ' ');
			char save = 0; char *end = sp ? sp : p + strlen(p);
			save = *end; *end = 0; int tw = ui_text_width(ui_font, p); *end = save;
			if (tw > w && best) break;
			best = end;
			if (!sp) break;
			q = sp + 1;
		}
		char save = *best; *best = 0;
		ui_text(cr, ui_font, p, x, y, w + 20, 0, 0, 0, 0, 1, false);
		*best = save; p = *best ? best + 1 : best; y += 15;
	}
}
static void dt_link_text(cairo_t *cr, const char *t, double x, double y, bool hot) {
	int lw = ui_text_width(ui_font, t);
	if (ui_classic()) ui_text(cr, ui_font, t, x, y, 400, 0, 0, 0, 0.5, 1, false); else ui_text(cr, ui_font, t, x, y, 400, 0, 0, hot ? 0.3 : 0.2, 0.8, 1, false);
	if (hot || 1) { if (ui_classic()) cairo_set_source_rgb(cr, 0, 0, 0.5); else cairo_set_source_rgb(cr, 0, 0.2, 0.8); cairo_rectangle(cr, x, y + 15, lw, 1); cairo_fill(cr); }
}
static void dt_edit_box(cairo_t *cr, double x, double y, double w, const char *t, bool enabled, bool focused) {
	if (ui_classic()) ui_classic_field(cr, x, y, w, 22, true);
	else { cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, 21); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, enabled ? 0.67 : 0.8, enabled ? 0.68 : 0.8, enabled ? 0.70 : 0.8); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
	double g = enabled ? 0 : 0.55;
	int tw = ui_text(cr, ui_font, t, x + 5, y + 3, w - 10, 0, g, g, g, 1, false);
	if (focused) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, x + 6 + tw, y + 4, 1, 15); cairo_fill(cr); }
}
static struct rect xclk_r[2][3];                                   /* per clock: the check box, the zone combo, the name box */
static void draw_dt_clocks(cairo_t *cr) {
	xclk_load(); tz_load();
	dt_para(cr, "Additional clocks can display the time in other time zones. You can view them by clicking on or hovering over the taskbar clock.", 22, 44, 395);
	for (int i = 0; i < 2; i++) {
		double gy = 107 + i * 141;
		cairo_set_source_rgb(cr, 0.84, 0.87, 0.90); cairo_set_line_width(cr, 1); cairo_rectangle(cr, 22.5, gy + 6.5, 400, 119); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 29, gy, ui_text_width(ui_font, "Show this clock") + 26, 14); cairo_fill(cr);
		xclk_r[i][0] = (struct rect){ 30, gy - 1, 120, 16 };
		ui_checkbox(cr, 32, gy + 1, xclk[i].on, true, inr(xclk_r[i][0], px, py), false);
		ui_text_mn(cr, ui_font, i ? "Sh&ow this clock" : "&Show this clock", 49, gy - 1, 120, 0, 0, 0, 0, 1, false);
		double g = xclk[i].on ? 0 : 0.55;
		ui_text_mn(cr, ui_font, i ? "Selec&t time zone:" : "S&elect time zone:", 32, gy + 23, 200, 0, g, g, g, 1, false);
		xclk_r[i][1] = (struct rect){ 32, gy + 41, 380, 21 };
		ui_combo_frame(cr, 32, gy + 41, 380, 21, xclk[i].on, inr(xclk_r[i][1], px, py) && xclk[i].on, false);
		int zi = tz_index(xclk[i].zone);
		ui_text(cr, ui_font, zi >= 0 ? tzs[zi].label : xclk[i].zone, 37, gy + 43, 345, 0, g, g, g, 1, false);
		ui_text_mn(cr, ui_font, i ? "Ente&r display name:" : "E&nter display name:", 32, gy + 78, 200, 0, g, g, g, 1, false);
		xclk_r[i][2] = (struct rect){ 32, gy + 95, 209, 22 };
		dt_edit_box(cr, 32, gy + 95, 209, xclk[i].name, xclk[i].on, dt_edit == i);
	}
}
static struct rect dt_inet_btn, dt_inet_link;
static void draw_dt_inet(cairo_t *cr) {
	int k = ts_kind(); char srv[200]; ts_server(k, srv, sizeof srv);
	char a[300];
	if (k != TS_NONE && ts_running(k)) {
		snprintf(a, sizeof a, "This computer is set to automatically synchronize with '%s'.", srv);
		ui_text(cr, ui_font, "This computer is set to automatically synchronize with", 22, 44, 400, 0, 0, 0, 0, 1, false);
		snprintf(a, sizeof a, "'%s'.", srv); ui_text(cr, ui_font, a, 22, 59, 400, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, k == TS_CHRONY ? "The time service (chrony) keeps the clock in step continuously." : k == TS_NTPD ? "The time service (ntpd) keeps the clock in step continuously." : "The time service (systemd-timesyncd) keeps the clock in step.", 22, 99, 400, 0, 0, 0, 0, 1, false);
	} else if (k == TS_NONE) ui_text(cr, ui_font, "No time service (chrony, ntpd or systemd-timesyncd) is installed.", 22, 44, 400, 0, 0, 0, 0, 1, false);
	else ui_text(cr, ui_font, "This computer is not set to synchronize automatically.", 22, 44, 400, 0, 0, 0, 0, 1, false);
	dt_inet_btn = (struct rect){ 262, 248, 158, 22 };
	bool hot = inr(dt_inet_btn, px, py);
	ui_button_frame(cr, dt_inet_btn.x, dt_inet_btn.y, dt_inet_btn.w, dt_inet_btn.h, ui_button_state(k != TS_NONE, hot, hot && mouse_down, false));
	draw_icon(cr, "shield", 16, dt_inet_btn.x + 23, dt_inet_btn.y + 3);
	ui_text_mn(cr, ui_font, "&Change settings...", dt_inet_btn.x + 16, dt_inet_btn.y + 3, dt_inet_btn.w - 16, 1, k != TS_NONE ? 0 : 0.55, k != TS_NONE ? 0 : 0.55, k != TS_NONE ? 0 : 0.55, 1, false);
	dt_inet_link = (struct rect){ 22, 364, ui_text_width(ui_font, "What is Internet time synchronization?"), 18 };
	dt_link_text(cr, "What is Internet time synchronization?", 22, 364, inr(dt_inet_link, px, py));
}
static void dt_spawn(const char *arg) {                           /* a sub-dialog: this program again, in another mode */
	char self[512]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n <= 0) return; self[n] = 0;
	if (fork() == 0) { setsid(); execl(self, self, arg, (char *)NULL); _exit(127); }
}
/* clicks on the two new tabs; true when one was used */
static bool dt_tabs_click(void) {
	if (dt_tab == 1) {
		dt_edit = -1;
		for (int i = 0; i < 2; i++) {
			if (inr(xclk_r[i][0], px, py)) { xclk[i].on = !xclk[i].on; dt_dirty = true; return true; }
			if (!xclk[i].on) continue;
			if (inr(xclk_r[i][1], px, py)) { tz_load(); xclk_pick_for = i; lp_open(xclk_r[i][1], (int)xclk_r[i][1].w, tz_labels, n_tz, tz_index(xclk[i].zone), xclk_pick); return true; }
			if (inr(xclk_r[i][2], px, py)) { dt_edit = i; return true; }
		}
	}
	if (dt_tab == 2) {
		if (inr(dt_inet_btn, px, py) && ts_kind() != TS_NONE) { dt_spawn("--inetset"); return true; }
		if (inr(dt_inet_link, px, py)) { wc_activate("wayhorn-help"); return true; }
	}
	return false;
}
static bool dt_edit_key(xkb_keysym_t sym, uint32_t key) {         /* typing a clock's display name */
	if (!dt_mode || dt_tab != 1 || dt_edit < 0) return false;
	char *t = xclk[dt_edit].name; size_t l = strlen(t);
	if (sym == XKB_KEY_BackSpace) { while (l && (t[l - 1] & 0xC0) == 0x80) l--; if (l) t[--l] = 0; else t[0] = 0; dt_dirty = true; }
	else if (sym == XKB_KEY_Return || sym == XKB_KEY_Escape || sym == XKB_KEY_Tab) dt_edit = -1;
	else { char u[8] = ""; xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u); if (u[0] && (unsigned char)u[0] >= 0x20 && u[0] != 0x7f && l + strlen(u) < sizeof xclk[0].name - 1) { strcat(t, u); dt_dirty = true; } }
	return true;
}
static void dt_save_clocks(void) { if (dt_dirty) { xclk_save(); dt_dirty = false; } }

/* ---- Date and Time Settings ---- */
#define DTS_W 386
#define DTS_H 350
static int dts_y, dts_m, dts_d, dts_hh, dts_mm, dts_ss, dts_field = 0; static bool dts_edited; static char dts_typed[3];
static struct rect dts_prev, dts_next, dts_days[42], dts_time, dts_up, dts_down, dts_ok, dts_cancel;
static int dts_day_of[42], dts_mon_of[42];
static void dts_init(void) {
	time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
	dts_y = tm.tm_year + 1900; dts_m = tm.tm_mon; dts_d = tm.tm_mday;
}
static void draw_dtset(cairo_t *cr) {
	if (!dt_svg_tried) { dt_svg_tried = true; dt_have = svg_open(&dt_svg, "clock/clock.svg"); }
	ui_set_face(cr); cairo_paint(cr);
	time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
	if (!dts_edited) { dts_hh = tm.tm_hour; dts_mm = tm.tm_min; dts_ss = tm.tm_sec; }
	ui_text(cr, ui_font, "Set the date and time:", 14, 16, 300, 0, 0, 0, 0, 1, false);
	ui_text_mn(cr, ui_font, "&Date:", 14, 50, 100, 0, 0, 0, 0, 1, false);
	ui_text_mn(cr, ui_font, "&Time:", 201, 50, 100, 0, 0, 0, 0, 1, false);
	/* the calendar: 169 x 144, white, month title with arrows, then the weekday row and six weeks */
	double cx = 14, cy = 68, cw = 169;
	ui_list_box(cr, cx, cy, cw, 144);
	struct tm first = { .tm_year = dts_y - 1900, .tm_mon = dts_m, .tm_mday = 1, .tm_hour = 12 }; mktime(&first);
	char mt[64]; strftime(mt, sizeof mt, "%B %Y", &first);
	ui_text(cr, ui_font, mt, cx, cy + 10, cw, 1, 0, 0, 0, 1, false);
	dts_prev = (struct rect){ cx + 4, cy + 8, 14, 18 }; dts_next = (struct rect){ cx + cw - 18, cy + 8, 14, 18 };
	cairo_set_source_rgb(cr, 0, 0, 0);
	cairo_move_to(cr, cx + 13, cy + 13); cairo_line_to(cr, cx + 9, cy + 17); cairo_line_to(cr, cx + 13, cy + 21); cairo_close_path(cr); cairo_fill(cr);
	cairo_move_to(cr, cx + cw - 13, cy + 13); cairo_line_to(cr, cx + cw - 9, cy + 17); cairo_line_to(cr, cx + cw - 13, cy + 21); cairo_close_path(cr); cairo_fill(cr);
	int ws = 1;                                                       /* the week starts on Monday unless the locale says Sunday */
	{ const char *lc = getenv("LC_TIME") ? getenv("LC_TIME") : getenv("LANG"); if (lc && (strstr(lc, "en_US") || strstr(lc, "C.") || !strcmp(lc, "C"))) ws = 0; }
	for (int c = 0; c < 7; c++) {
		struct tm wd = { .tm_year = 100, .tm_mon = 0, .tm_mday = 2 + (c + ws) % 7, .tm_hour = 12 }; mktime(&wd);    /* 2 Jan 2000 was a Sunday */
		char nm[16]; strftime(nm, sizeof nm, "%a", &wd); nm[2] = 0;
		ui_text(cr, ui_font, nm, cx + 6 + c * 23, cy + 34, 23, 1, 0, 0, 0, 1, false);
	}
	cairo_set_source_rgb(cr, 0.6, 0.6, 0.6); cairo_rectangle(cr, cx + 8, cy + 50, cw - 16, 1); cairo_fill(cr);
	int off = (first.tm_wday - ws + 7) % 7;
	for (int i = 0; i < 42; i++) {
		struct tm d = { .tm_year = dts_y - 1900, .tm_mon = dts_m, .tm_mday = i - off + 1, .tm_hour = 12 }; mktime(&d);
		double x = cx + 6 + (i % 7) * 23, y = cy + 54 + (i / 7) * 15;
		dts_days[i] = (struct rect){ x, y, 23, 15 }; dts_day_of[i] = d.tm_mday; dts_mon_of[i] = d.tm_mon + (d.tm_year + 1900 - dts_y) * 12 - dts_m;
		bool cur = d.tm_mon == dts_m, sel = cur && d.tm_mday == dts_d;
		if (sel) { cairo_set_source_rgb(cr, 0.55, 0.55, 0.55); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + 2.5, y + 0.5, 19, 14); cairo_stroke(cr); }
		char n[4]; snprintf(n, sizeof n, "%d", d.tm_mday);
		double g = cur ? 0 : 0.55;
		ui_text(cr, ui_font, n, x, y, 21, 2, g, g, g, 1, false);
	}
	/* the clock, then the time box with its spin buttons */
	struct tm shown = tm; shown.tm_hour = dts_hh; shown.tm_min = dts_mm; shown.tm_sec = dts_ss;
	ui_analog_clock(cr, &dt_svg, dt_have, 279, 132, 124, &shown);
	dts_time = (struct rect){ 247, 206, 57, 19 };
	dt_edit_box(cr, 247, 205, 57, "", true, false);
	char ht[16]; snprintf(ht, sizeof ht, "%d", dts_hh); char mm[4], ss[4]; snprintf(mm, sizeof mm, "%02d", dts_mm); snprintf(ss, sizeof ss, "%02d", dts_ss);
	const char *parts[3] = { ht, mm, ss }; double tx = 253;
	for (int k = 0; k < 3; k++) {
		int w = ui_text_width(ui_font, parts[k]);
		if (dts_edited && k == dts_field) { ui_set_highlight(cr); cairo_rectangle(cr, tx - 1, 208, w + 2, 15); cairo_fill(cr); }
		ui_text(cr, ui_font, parts[k], tx, 207, w + 4, 0, dts_edited && k == dts_field, dts_edited && k == dts_field, dts_edited && k == dts_field, 1, false);
		tx += w; if (k < 2) { ui_text(cr, ui_font, ".", tx, 207, 6, 0, 0, 0, 0, 1, false); tx += ui_text_width(ui_font, "."); }
	}
	dts_up = (struct rect){ 304, 205, 13, 10 }; dts_down = (struct rect){ 304, 215, 13, 10 };
	for (int k = 0; k < 2; k++) {
		struct rect r = k ? dts_down : dts_up; bool hot = inr(r, px, py);
		ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(true, hot, hot && mouse_down, false));
		cairo_set_source_rgb(cr, 0, 0, 0); double ax = r.x + 6.5, ay = r.y + 5;
		if (k) { cairo_move_to(cr, ax - 2.5, ay - 1); cairo_line_to(cr, ax + 2.5, ay - 1); cairo_line_to(cr, ax, ay + 1.5); }
		else { cairo_move_to(cr, ax - 2.5, ay + 1.5); cairo_line_to(cr, ax + 2.5, ay + 1.5); cairo_line_to(cr, ax, ay - 1); }
		cairo_close_path(cr); cairo_fill(cr);
	}
	dts_ok = (struct rect){ 205, 316, 76, 21 }; dts_cancel = (struct rect){ 294, 316, 76, 21 };
	for (int k = 0; k < 2; k++) {
		struct rect r = k ? dts_cancel : dts_ok; bool hot = inr(r, px, py);
		ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(!dt_job, hot, hot && mouse_down, !k));
		ui_text(cr, ui_font, k ? "Cancel" : "OK", r.x, r.y + 3, r.w, 1, 0, 0, 0, 1, false);
	}
	if (dt_job_msg[0]) ui_text(cr, ui_font, dt_job_msg, 14, 290, 360, 0, 0.6, 0, 0, 1, false);
}
static void dts_spin(int dir) {
	dts_edited = true; dts_typed[0] = 0;
	if (dts_field == 0) dts_hh = (dts_hh + dir + 24) % 24; else if (dts_field == 1) dts_mm = (dts_mm + dir + 60) % 60; else dts_ss = (dts_ss + dir + 60) % 60;
}
static void dts_ok_apply(void) {
	struct tm t = { .tm_year = dts_y - 1900, .tm_mon = dts_m, .tm_mday = dts_d, .tm_hour = dts_hh, .tm_min = dts_mm, .tm_sec = dts_ss, .tm_isdst = -1 };
	time_t when = mktime(&t);
	if (!dts_edited) { time_t now = time(NULL); struct tm n; localtime_r(&now, &n); n.tm_year = dts_y - 1900; n.tm_mon = dts_m; n.tm_mday = dts_d; n.tm_isdst = -1; when = mktime(&n); }
	char sc[300];
	snprintf(sc, sizeof sc, "date -s @%ld >/dev/null || exit 1; if command -v hwclock >/dev/null 2>&1; then hwclock --systohc 2>/dev/null; fi; exit 0", (long)when);
	dt_root(sc);
}
static bool dtset_click(bool down) {
	if (down) return true;
	if (dt_job) return true;
	if (inr(dts_cancel, px, py)) { G.running = false; return true; }
	if (inr(dts_ok, px, py)) { dts_ok_apply(); return true; }
	if (inr(dts_prev, px, py)) { if (--dts_m < 0) { dts_m = 11; dts_y--; } return true; }
	if (inr(dts_next, px, py)) { if (++dts_m > 11) { dts_m = 0; dts_y++; } return true; }
	for (int i = 0; i < 42; i++) if (inr(dts_days[i], px, py)) {
		dts_m += dts_mon_of[i]; while (dts_m < 0) { dts_m += 12; dts_y--; } while (dts_m > 11) { dts_m -= 12; dts_y++; }
		dts_d = dts_day_of[i]; return true;
	}
	if (inr(dts_up, px, py)) { dts_spin(1); return true; }
	if (inr(dts_down, px, py)) { dts_spin(-1); return true; }
	if (inr(dts_time, px, py)) {                                      /* which part of the time was clicked */
		char ht[16]; snprintf(ht, sizeof ht, "%d", dts_hh);
		double x1 = 253 + ui_text_width(ui_font, ht) + 2, x2 = x1 + ui_text_width(ui_font, "00") + 3;
		dts_field = px < x1 ? 0 : px < x2 ? 1 : 2; if (!dts_edited) { time_t now = time(NULL); struct tm n; localtime_r(&now, &n); dts_hh = n.tm_hour; dts_mm = n.tm_min; dts_ss = n.tm_sec; }
		dts_edited = true; dts_typed[0] = 0; return true;
	}
	return true;
}
static bool dtset_key(xkb_keysym_t sym) {
	if (sym == XKB_KEY_Escape) { G.running = false; return true; }
	if (sym == XKB_KEY_Return) { dts_ok_apply(); return true; }
	if (sym == XKB_KEY_Up) { dts_spin(1); return true; }
	if (sym == XKB_KEY_Down) { dts_spin(-1); return true; }
	if (sym == XKB_KEY_Right || sym == XKB_KEY_Tab) { dts_field = (dts_field + 1) % 3; dts_typed[0] = 0; dts_edited = true; return true; }
	if (sym == XKB_KEY_Left) { dts_field = (dts_field + 2) % 3; dts_typed[0] = 0; dts_edited = true; return true; }
	if (sym >= XKB_KEY_0 && sym <= XKB_KEY_9) {                       /* two digits fill a field */
		dts_edited = true; size_t l = strlen(dts_typed); if (l >= 2) { dts_typed[0] = 0; l = 0; }
		dts_typed[l] = (char)('0' + (sym - XKB_KEY_0)); dts_typed[l + 1] = 0;
		int v = atoi(dts_typed), mx = dts_field ? 59 : 23; if (v > mx) v = mx;
		if (dts_field == 0) dts_hh = v; else if (dts_field == 1) dts_mm = v; else dts_ss = v;
		if (strlen(dts_typed) == 2 && dts_field < 2) { dts_field++; dts_typed[0] = 0; }
		return true;
	}
	return false;
}

/* ---- Time Zone Settings ---- */
#define TZS_W 427
#define TZS_H 210
static int tzs_sel = -1; static bool tzs_dst = true; static struct rect tzs_combo, tzs_check, tzs_ok, tzs_cancel;
static void tzs_pick(int i) { tzs_sel = i; }
static void draw_tzset(cairo_t *cr) {
	tz_load();
	if (tzs_sel < 0) { char cz[64]; tz_current(cz, sizeof cz); tzs_sel = tz_index(cz); if (tzs_sel < 0) tzs_sel = 0; }
	ui_set_face(cr); cairo_paint(cr);
	ui_text(cr, ui_font, "Set the time zone:", 14, 16, 300, 0, 0, 0, 0, 1, false);
	ui_text_mn(cr, ui_font, "&Time zone:", 14, 43, 200, 0, 0, 0, 0, 1, false);
	tzs_combo = (struct rect){ 14, 61, 399, 21 };
	ui_combo_frame(cr, tzs_combo.x, tzs_combo.y, tzs_combo.w, tzs_combo.h, true, inr(tzs_combo, px, py), LP.surf != NULL);
	ui_text(cr, ui_font, n_tz ? tzs[tzs_sel].label : "UTC", 19, 63, 360, 0, 0, 0, 0, 1, false);
	tzs_check = (struct rect){ 14, 89, 300, 16 };
	ui_checkbox(cr, 15, 92, tzs_dst, true, inr(tzs_check, px, py), false);
	ui_text_mn(cr, ui_font, "Automatically adjust clock for &Daylight Saving Time", 30, 90, 360, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Current date and time:", 14, 119, 150, 0, 0, 0, 0, 1, false);
	{ char *old = getenv("TZ") ? strdup(getenv("TZ")) : NULL;            /* the time in the zone being chosen */
	  if (n_tz) setenv("TZ", tzs[tzs_sel].id, 1); tzset();
	  time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
	  if (old) { setenv("TZ", old, 1); free(old); } else unsetenv("TZ");
	  tzset();
	  char b[80]; strftime(b, sizeof b, "%A %-d %B %Y, %H.%M", &tm); ui_text(cr, ui_font, b, 162, 119, 260, 0, 0, 0, 0, 1, false); }
	tzs_ok = (struct rect){ 246, 175, 76, 21 }; tzs_cancel = (struct rect){ 335, 175, 76, 21 };
	for (int k = 0; k < 2; k++) {
		struct rect r = k ? tzs_cancel : tzs_ok; bool hot = inr(r, px, py);
		ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(!dt_job, hot, hot && mouse_down, !k));
		ui_text(cr, ui_font, k ? "Cancel" : "OK", r.x, r.y + 3, r.w, 1, 0, 0, 0, 1, false);
	}
	if (dt_job_msg[0]) ui_text(cr, ui_font, dt_job_msg, 14, 150, 400, 0, 0.6, 0, 0, 1, false);
}
static bool tzset_click(bool down) {
	if (down || dt_job) return true;
	if (inr(tzs_cancel, px, py)) { G.running = false; return true; }
	if (inr(tzs_combo, px, py)) { lp_open(tzs_combo, (int)tzs_combo.w, tz_labels, n_tz, tzs_sel, tzs_pick); return true; }
	if (inr(tzs_check, px, py)) { tzs_dst = !tzs_dst; return true; }
	if (inr(tzs_ok, px, py) && n_tz) {
		char cz[64]; tz_current(cz, sizeof cz);
		if (!strcmp(cz, tzs[tzs_sel].id)) { G.running = false; return true; }
		char sc[600], *z = tzs[tzs_sel].id;
		snprintf(sc, sizeof sc, "[ -f /usr/share/zoneinfo/%s ] || exit 1; if [ -d /run/systemd/system ] && command -v timedatectl >/dev/null 2>&1; then timedatectl set-timezone '%s'; else ln -sf '/usr/share/zoneinfo/%s' /etc/localtime && echo '%s' > /etc/timezone; fi", z, z, z, z);
		dt_root(sc);
	}
	return true;
}

/* ---- Internet Time Settings ---- */
#define ITS_W 427
#define ITS_H 225
static int its_on = -1; static char its_server[200]; static struct rect its_check, its_combo, its_update, its_ok, its_cancel; static bool its_updating;
static void its_pick(int i) { if (i >= 0 && i < 6) snprintf(its_server, sizeof its_server, "%s", ts_servers[i]); }
static void draw_inetset(cairo_t *cr) {
	int k = ts_kind();
	if (its_on < 0) { its_on = ts_running(k); ts_server(k, its_server, sizeof its_server); }
	ui_set_face(cr); cairo_paint(cr);
	ui_text(cr, ui_font, "Configure Internet time settings:", 14, 16, 300, 0, 0, 0, 0, 1, false);
	its_check = (struct rect){ 14, 41, 260, 16 };
	ui_checkbox(cr, 15, 44, its_on, true, inr(its_check, px, py), false);
	ui_text_mn(cr, ui_font, "&Synchronize with an Internet time server", 30, 42, 300, 0, 0, 0, 0, 1, false);
	double g = its_on ? 0 : 0.55;
	ui_text_mn(cr, ui_font, "S&erver:", 89 - ui_text_width(ui_font, "Server:"), 65, 60, 0, g, g, g, 1, false);
	its_combo = (struct rect){ 96, 61, 193, 21 };
	ui_combo_frame(cr, its_combo.x, its_combo.y, its_combo.w, its_combo.h, its_on, inr(its_combo, px, py) && its_on, LP.surf != NULL);
	ui_text(cr, ui_font, its_server, 101, 63, 160, 0, g, g, g, 1, false);
	its_update = (struct rect){ 299, 61, 114, 21 };
	{ bool hot = inr(its_update, px, py), en = its_on && !dt_job;
	  ui_button_frame(cr, its_update.x, its_update.y, its_update.w, its_update.h, ui_button_state(en, hot, hot && mouse_down, false));
	  ui_text_mn(cr, ui_font, "&Update now", its_update.x, its_update.y + 3, its_update.w, 1, en ? 0 : 0.55, en ? 0 : 0.55, en ? 0 : 0.55, 1, false); }
	if (its_updating && dt_job) ui_text(cr, ui_font, "Please wait while Windows synchronizes with the time server...", 14, 100, 400, 0, 0, 0, 0, 1, false);
	else if (dt_job_msg[0]) ui_text(cr, ui_font, dt_job_msg, 14, 100, 400, 0, 0, 0, 0, 1, false);
	its_ok = (struct rect){ 246, 190, 76, 21 }; its_cancel = (struct rect){ 335, 190, 76, 21 };
	for (int kk = 0; kk < 2; kk++) {
		struct rect r = kk ? its_cancel : its_ok; bool hot = inr(r, px, py);
		ui_button_frame(cr, r.x, r.y, r.w, r.h, ui_button_state(!dt_job, hot, hot && mouse_down, !kk));
		ui_text(cr, ui_font, kk ? "Cancel" : "OK", r.x, r.y + 3, r.w, 1, 0, 0, 0, 1, false);
	}
}
/* the shell commands for the time service: switch it on or off, set its server, step the clock now */
static void its_script(char *sc, size_t n, int k, bool on, const char *srv, bool now) {
	const char *conf = ts_conf(k);
	char set[600] = "", svc[400] = "", step[400] = "";
	const char *name = k == TS_CHRONY ? "chronyd" : k == TS_NTPD ? "ntpd" : "systemd-timesyncd";
	if (k == TS_TIMESYNCD) snprintf(set, sizeof set, "mkdir -p /etc/systemd/timesyncd.conf.d && printf '[Time]\\nNTP=%s\\n' > /etc/systemd/timesyncd.conf.d/wayhorn.conf;", srv);
	else if (conf) snprintf(set, sizeof set, "if grep -qE '^(server|pool) ' %s; then sed -i -E '0,/^(server|pool) .*/s//pool %s iburst/' %s; else echo 'pool %s iburst' >> %s; fi;", conf, srv, conf, srv, conf);
	if (k == TS_TIMESYNCD) snprintf(svc, sizeof svc, "timedatectl set-ntp %s; systemctl restart systemd-timesyncd 2>/dev/null;", on ? "true" : "false");
	else snprintf(svc, sizeof svc, "if command -v rc-service >/dev/null 2>&1; then %s; elif command -v systemctl >/dev/null 2>&1; then %s; elif command -v sv >/dev/null 2>&1; then %s; fi;",
		on ? (k == TS_CHRONY ? "rc-update add chronyd default >/dev/null; rc-service chronyd restart" : "rc-update add ntpd default >/dev/null; rc-service ntpd restart") : (k == TS_CHRONY ? "rc-service chronyd stop; rc-update del chronyd default >/dev/null" : "rc-service ntpd stop; rc-update del ntpd default >/dev/null"),
		on ? (k == TS_CHRONY ? "systemctl enable --now chronyd 2>/dev/null || systemctl enable --now chrony" : "systemctl enable --now ntpd") : (k == TS_CHRONY ? "systemctl disable --now chronyd 2>/dev/null || systemctl disable --now chrony" : "systemctl disable --now ntpd"),
		on ? (k == TS_CHRONY ? "ln -sf /etc/sv/chronyd /var/service/ 2>/dev/null; sv restart chronyd" : "ln -sf /etc/sv/ntpd /var/service/ 2>/dev/null; sv restart ntpd") : (k == TS_CHRONY ? "rm -f /var/service/chronyd" : "rm -f /var/service/ntpd"));
	if (now) snprintf(step, sizeof step, "sleep 2; if command -v chronyc >/dev/null 2>&1 && pgrep -x chronyd >/dev/null; then chronyc burst 4/4 >/dev/null; sleep 4; chronyc makestep >/dev/null; elif command -v ntpdate >/dev/null 2>&1; then ntpdate -u %s; elif command -v sntp >/dev/null 2>&1; then sntp -S %s; elif command -v busybox >/dev/null 2>&1; then busybox ntpd -q -n -p %s; fi;", srv, srv, srv);
	(void)name;
	snprintf(sc, n, "%s %s %s exit 0", set, svc, step);
}
static bool inetset_click(bool down) {
	if (down || dt_job) return true;
	int k = ts_kind();
	if (inr(its_cancel, px, py)) { G.running = false; return true; }
	if (inr(its_check, px, py)) { its_on = !its_on; return true; }
	if (its_on && inr(its_combo, px, py)) { int sel = 0; for (int i = 0; i < 6; i++) if (!strcmp(ts_servers[i], its_server)) sel = i; lp_open(its_combo, (int)its_combo.w, ts_servers, 6, sel, its_pick); return true; }
	if (its_on && inr(its_update, px, py)) { char sc[2000]; its_script(sc, sizeof sc, k, true, its_server, true); its_updating = true; dt_job_msg[0] = 0; dt_root(sc); return true; }
	if (inr(its_ok, px, py)) {
		char cur[200]; ts_server(k, cur, sizeof cur);
		if ((bool)its_on == ts_running(k) && !strcmp(cur, its_server)) { G.running = false; return true; }
		char sc[2000]; its_script(sc, sizeof sc, k, its_on, its_server, false); its_updating = false; dt_root(sc);
	}
	return true;
}
/* a pkexec job has ended: say how it went, and close the box after a change that worked */
static void dt_job_done(void) {
	if (dt_job_status == 126 || dt_job_status == 127) { snprintf(dt_job_msg, sizeof dt_job_msg, "The change was cancelled."); return; }
	if (dt_job_status) { snprintf(dt_job_msg, sizeof dt_job_msg, "The change could not be made (error %d).", dt_job_status); return; }
	if (its_updating) { char t[64]; time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm); strftime(t, sizeof t, "%d/%m/%Y at %H.%M", &tm);
		snprintf(dt_job_msg, sizeof dt_job_msg, "The clock was successfully synchronized with %s on %s.", its_server, t); its_updating = false; return; }
	G.running = false;
}
