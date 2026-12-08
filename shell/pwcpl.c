/* Power Options (powercfg.cpl), its plans and the pages behind its links; included by explorer.c. Measured in the VM:
 *   Select a power plan (the three of Vista and the ones you create), Edit Plan Settings (turn off the display, put the
 *   computer to sleep), System Settings (what the power and sleep buttons do, the password on wakeup) and Create a Power Plan.
 * The plans are ~/.config/wayhorn/power-plans; the active plan's times go to ~/.config/wayhorn/power, which the compositor's
 * idle handling reads (screen_off=, sleep=, wake_lock=), and its processor setting to power-profiles-daemon when it runs,
 * else to the CPU governor (through pkexec when the files are not writable). The buttons are logind's HandlePowerKey /
 * HandleSuspendKey (systemd or elogind), changed through pkexec. */

enum { PW_MAIN, PW_EDIT, PW_BUTTONS, PW_CREATE };
static int pw_stack[6], pw_sp;
#define PW_PAGE (pw_stack[pw_sp])
struct pwplan { char id[32], name[64]; int base, display, sleep; };   /* base 0 balanced, 1 saver, 2 high; minutes, 0 = never */
static struct pwplan pw_plans[12]; static int pw_n, pw_active, pw_edit = -1, pw_new_base, pw_btn[2], pw_btn0[2], pw_wake = 1, pw_wake0 = 1;
static struct pwplan pw_ed;                                         /* the plan being edited, until Save changes */
static char pw_newname[64]; static bool pw_name_focus, pw_creating, pw_unlocked; static char pw_msg[160]; static pid_t pw_job;
static const struct pwplan pw_defaults[3] = { { "balanced", "Balanced", 0, 20, 60 }, { "saver", "Power saver", 1, 5, 15 }, { "high", "High performance", 2, 20, 0 } };
static const int pw_es[3] = { 3, 6, 2 }, pw_pf[3] = { 3, 2, 6 };
static const char *pw_desc[3] = { "Automatically balances performance with energy consumption on capable hardware.", "Saves energy by reducing your computer's performance where possible.", "Favors performance, but may use more energy." };

static void pw_path(char *o, size_t n, const char *f) { const char *h = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/%s", h ? h : ".", f); }
static void pw_load(void) {
	pw_n = 3; memcpy(pw_plans, pw_defaults, sizeof pw_defaults); pw_active = 0;
	char p[600], l[300], act[32] = "balanced"; pw_path(p, sizeof p, "power-plans");
	FILE *f = fopen(p, "r");
	while (f && fgets(l, sizeof l, f)) {
		struct pwplan q; memset(&q, 0, sizeof q);
		if (sscanf(l, "active=%31s", act) == 1) continue;
		if (sscanf(l, "plan=%31[^|]|%63[^|]|%d|%d|%d", q.id, q.name, &q.base, &q.display, &q.sleep) == 5) {
			int k = -1; for (int i = 0; i < pw_n; i++) if (!strcmp(pw_plans[i].id, q.id)) k = i;
			if (k < 0 && pw_n < 12) k = pw_n++;
			if (k >= 0) pw_plans[k] = q;
		}
	}
	if (f) fclose(f);
	for (int i = 0; i < pw_n; i++) if (!strcmp(pw_plans[i].id, act)) pw_active = i;
	pw_path(p, sizeof p, "power"); f = fopen(p, "r");
	while (f && fgets(l, sizeof l, f)) sscanf(l, "wake_lock=%d", &pw_wake);
	if (f) fclose(f);
	pw_wake0 = pw_wake;
}
static void pw_save(void) {
	char p[600], d[600]; pw_path(p, sizeof p, "power-plans"); snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	FILE *f = fopen(p, "w"); if (!f) return;
	fprintf(f, "active=%s\n", pw_plans[pw_active].id);
	for (int i = 0; i < pw_n; i++) fprintf(f, "plan=%s|%s|%d|%d|%d\n", pw_plans[i].id, pw_plans[i].name, pw_plans[i].base, pw_plans[i].display, pw_plans[i].sleep);
	fclose(f);
	/* the compositor's idle file: keep its other lines (lock=), set the active plan's times */
	char l[200], out[2000] = ""; pw_path(p, sizeof p, "power");
	FILE *o = fopen(p, "r");
	while (o && fgets(l, sizeof l, o)) if (strncmp(l, "screen_off=", 11) && strncmp(l, "sleep=", 6) && strncmp(l, "wake_lock=", 10) && strlen(out) + strlen(l) < sizeof out - 1) strcat(out, l);
	if (o) fclose(o);
	o = fopen(p, "w"); if (!o) return;
	fputs(out, o);
	fprintf(o, "screen_off=%d\nsleep=%d\nwake_lock=%d\n", pw_plans[pw_active].display * 60, pw_plans[pw_active].sleep * 60, pw_wake);
	fclose(o);
}
/* the processor side of a plan: power-profiles-daemon when it runs (no password), else the CPU governor */
static void pw_cpu(int base) {
	static const char *prof[3] = { "balanced", "power-saver", "performance" }, *gov[3] = { "schedutil", "powersave", "performance" };
	char c[400];
	snprintf(c, sizeof c, "command -v powerprofilesctl >/dev/null 2>&1 && powerprofilesctl set %s 2>/dev/null", prof[base]);
	if (system(c) == 0) return;
	bool ok = true;
	for (int k = 0; k < 256; k++) { char p[128]; snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_governor", k); FILE *f = fopen(p, "w"); if (!f) { if (access(p, F_OK) == 0) ok = false; break; } fputs(gov[base], f); fclose(f); }
	if (ok) return;
	if (pw_job) return;
	pid_t p = fork();
	if (p == 0) { char sc[300]; snprintf(sc, sizeof sc, "for g in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do echo %s > $g; done", gov[base]); setsid(); execlp("pkexec", "pkexec", "/bin/sh", "-c", sc, (char *)NULL); _exit(127); }
	pw_job = p;
}
static void pw_activate(int i) { if (i < 0 || i >= pw_n) return; pw_active = i; pw_save(); pw_cpu(pw_plans[i].base); }

/* logind's buttons: HandlePowerKey / HandleSuspendKey, from logind.conf (systemd or elogind) */
static const char *pw_logind(void) { return access("/etc/elogind/logind.conf", F_OK) == 0 ? "/etc/elogind/logind.conf" : "/etc/systemd/logind.conf"; }
static const char *pw_pow_names[4] = { "Do nothing", "Sleep", "Hibernate", "Shut down" }, *pw_pow_keys[4] = { "ignore", "suspend", "hibernate", "poweroff" };
static void pw_buttons_read(void) {
	pw_btn[0] = 3; pw_btn[1] = 1;
	FILE *f = fopen(pw_logind(), "r"); char l[200], v[40];
	while (f && fgets(l, sizeof l, f)) {
		int which = !strncmp(l, "HandlePowerKey=", 15) ? 0 : !strncmp(l, "HandleSuspendKey=", 17) ? 1 : -1;
		if (which < 0 || sscanf(strchr(l, '=') + 1, "%39s", v) != 1) continue;
		for (int k = 0; k < 4; k++) if (!strcmp(v, pw_pow_keys[k])) pw_btn[which] = k;
	}
	if (f) fclose(f);
	pw_btn0[0] = pw_btn[0]; pw_btn0[1] = pw_btn[1];
}

/* the times a plan can use, as Vista's list */
static const int pw_mins[17] = { 1, 2, 3, 5, 10, 15, 20, 25, 30, 45, 60, 120, 180, 240, 300, 0, -1 };
static const char *pw_min_lbl[16] = { "1 minute", "2 minutes", "3 minutes", "5 minutes", "10 minutes", "15 minutes", "20 minutes", "25 minutes", "30 minutes", "45 minutes", "1 hour", "2 hours", "3 hours", "4 hours", "5 hours", "Never" };
static int pw_min_index(int m) { for (int i = 0; i < 16; i++) if (pw_mins[i] == m) return i; return 15; }
static bool pw_can_sleep(void) { FILE *f = fopen("/sys/power/state", "r"); char b[80] = ""; if (f) { if (!fgets(b, sizeof b, f)) b[0] = 0; fclose(f); } return strstr(b, "mem") || strstr(b, "freeze"); }
static int pw_pick_for;
static void pw_pick_time(int i) { if (pw_pick_for == 0) pw_ed.display = pw_mins[i]; else pw_ed.sleep = pw_mins[i]; }
static void pw_pick_btn(int i) { pw_btn[pw_pick_for - 2] = i; }

static void pw_go(int page) {
	if (pw_sp < 5) pw_stack[++pw_sp] = page;
	pw_msg[0] = 0;
	if (page == PW_BUTTONS) { pw_buttons_read(); pw_unlocked = false; }
	if (page == PW_CREATE) { pw_new_base = 0; int k = 1; for (int i = 0; i < pw_n; i++) if (strstr(pw_plans[i].id, "custom")) k++; snprintf(pw_newname, sizeof pw_newname, "My Custom Plan %d", k); pw_name_focus = false; }
}
static bool pw_back(void) { if (pw_sp <= 0) return false; pw_sp--; pw_msg[0] = 0; pw_creating = false; return true; }

static struct rect pw_r[16]; static int pw_nr;                       /* the clickable things of the page shown */
static void pw_link(cairo_t *cr, const char *t, double x, double y, int id) { struct rect r = { x, y, ui_text_width(ui_font, t), 17 }; pw_r[id] = r; if (id >= pw_nr) pw_nr = id + 1; ul(cr, t, x, y, inr(r, px, py)); }
static void pw_title(cairo_t *cr, const char *t) { ui_text(cr, "Segoe UI 12", t, 101, TOP_H + 22, G.w - 140, 0, LNK2, 1, false); }
static void pw_buttons_row(cairo_t *cr, double y, const char *ok, double okw, bool ok_on) {
	cairo_set_source_rgb(cr, 0.85, 0.86, 0.88); cairo_rectangle(cr, 0, y - 12, G.w, 1); cairo_fill(cr);
	double cx = G.w - 104 - 74, ox = cx - 8 - okw;
	pw_r[14] = (struct rect){ ox, y, okw, 21 }; pw_r[15] = (struct rect){ cx, y, 74, 21 }; pw_nr = 16;
	for (int k = 0; k < 2; k++) {
		struct rect r = pw_r[14 + k]; bool en = k || (ok_on && !pw_job), hot = en && inr(r, px, py);
		ui_button_frame(cr, r.x, r.y, r.w, 21, ui_button_state(en, hot, hot && mouse_down, !k));
		ui_text(cr, ui_font, k ? "Cancel" : ok, r.x, y + 3, r.w, 1, en ? 0 : 0.55, en ? 0 : 0.55, en ? 0 : 0.55, 1, false);
	}
	if (pw_msg[0]) ui_text(cr, ui_font, pw_msg, 101, y + 3, ox - 120, 0, 0.7, 0, 0, 1, false);
}
static void pw_combo(cairo_t *cr, int id, double x, double y, double w, const char *t, bool enabled) {
	pw_r[id] = (struct rect){ x, y, w, 21 };
	ui_combo_frame(cr, x, y, w, 21, enabled, enabled && inr(pw_r[id], px, py), false);
	double g = enabled ? 0 : 0.55; ui_text(cr, ui_font, t, x + 5, y + 2, w - 28, 0, g, g, g, 1, false);
}
static void draw_pw_page(cairo_t *cr) {
	double top = TOP_H;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	pw_nr = 0; memset(pw_r, 0, sizeof pw_r);
	char t[160];
	if (PW_PAGE == PW_EDIT) {
		snprintf(t, sizeof t, "%s for the plan: %s", pw_creating ? "Change settings" : "Change settings", pw_ed.name); pw_title(cr, t);
		ui_text(cr, ui_font, "Choose the sleep and display settings that you want your computer to use.", 101, top + 51, G.w - 140, 0, 0, 0, 0, 1, false);
		{ cairo_surface_t *pi = cd_png("pw_display"); if (pi) { cairo_set_source_surface(cr, pi, 101, top + 97); cairo_paint(cr); } }
		bool slp = pw_can_sleep();
		double cxx = 125 + fmax(ui_text_width(ui_font, "Turn off the display:"), slp ? ui_text_width(ui_font, "Put the computer to sleep:") : 0) + 16;   /* the lists line up after the longer label */
		ui_text(cr, ui_font, "Turn off the display:", 125, top + 98, 200, 0, 0, 0, 0, 1, false);
		pw_combo(cr, 0, cxx, top + 95, 150, pw_min_lbl[pw_min_index(pw_ed.display)], true);
		double y = top + 128;
		if (slp) {
			{ cairo_surface_t *pi = cd_png("pw_sleepbtn"); if (pi) { cairo_save(cr); cairo_translate(cr, 101, y + 2); cairo_scale(cr, 0.5, 0.5); cairo_set_source_surface(cr, pi, 0, 0); cairo_paint(cr); cairo_restore(cr); } }
			ui_text(cr, ui_font, "Put the computer to sleep:", 125, y + 3, 200, 0, 0, 0, 0, 1, false);
			pw_combo(cr, 1, cxx, y, 150, pw_min_lbl[pw_min_index(pw_ed.sleep)], true);
			y += 30;
		}
		pw_link(cr, "Change advanced power settings", 101, y + 26, 2);
		if (!pw_creating) pw_link(cr, pw_edit < 3 ? "Restore default settings for this plan" : "Delete this plan", 101, y + 55, 3);
		bool changed = pw_creating || pw_edit < 0 || pw_ed.display != pw_plans[pw_edit].display || pw_ed.sleep != pw_plans[pw_edit].sleep;
		pw_buttons_row(cr, y + 101, pw_creating ? "Create" : "Save changes", pw_creating ? 74 : 100, changed);
	} else if (PW_PAGE == PW_BUTTONS) {
		pw_title(cr, "Define power buttons and turn on password protection");
		ui_text(cr, ui_font, "Choose the power settings that you want for your computer. The changes you make to the settings on this", 101, top + 51, G.w - 140, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "page apply to all of your power plans.", 101, top + 66, G.w - 140, 0, 0, 0, 0, 1, false);
		if (!pw_unlocked) { draw_icon(cr, "shield", 16, 101, top + 87); pw_link(cr, "Change settings that are currently unavailable", 123, top + 87, 4); }
		ui_text(cr, ui_font, "Power and sleep button settings", 103, top + 117, 300, 0, 0, 0, 0, 1, false);
		cairo_set_source_rgb(cr, 0.80, 0.80, 0.82); cairo_rectangle(cr, 103 + ui_text_width(ui_font, "Power and sleep button settings") + 8, top + 125, G.w - 103 - 104 - ui_text_width(ui_font, "Power and sleep button settings") - 8, 1); cairo_fill(cr);
		static const char *bl[2] = { "When I press the power button:", "When I press the sleep button:" };
		for (int k = 0; k < 2; k++) {
			double y = top + 151 + k * 43;
			cairo_surface_t *pi = cd_png(k ? "pw_sleepbtn" : "pw_powerbtn"); if (pi) { cairo_set_source_surface(cr, pi, 117, y - 7); cairo_paint(cr); }
			else { cairo_new_path(cr); cairo_arc(cr, 133, y + 8, 15, 0, 2 * M_PI); cairo_set_source_rgb(cr, 0.55, 0.58, 0.62); cairo_fill(cr); }
			ui_text(cr, ui_font, bl[k], 157, y, 200, 0, 0, 0, 0, 1, false);
			pw_combo(cr, 5 + k, 338, y - 3, 150, pw_pow_names[pw_btn[k]], pw_unlocked);
		}
		ui_text(cr, ui_font, "Password protection on wakeup", 103, top + 245, 300, 0, 0, 0, 0, 1, false);
		cairo_set_source_rgb(cr, 0.80, 0.80, 0.82); cairo_rectangle(cr, 103 + ui_text_width(ui_font, "Password protection on wakeup") + 8, top + 253, G.w - 103 - 104 - ui_text_width(ui_font, "Password protection on wakeup") - 8, 1); cairo_fill(cr);
		static const char *wl[2] = { "Require a password (recommended)", "Don't require a password" };
		for (int k = 0; k < 2; k++) {
			double y = top + 272 + k * 22; double g = pw_unlocked ? 0 : 0.55;
			pw_r[7 + k] = (struct rect){ 115, y - 2, 300, 18 };
			ui_radio(cr, 117, y + 1, pw_wake == !k, pw_unlocked, false, false);
			ui_text(cr, ui_font, wl[k], 135, y - 1, 300, 0, g, g, g, 1, false);
		}
		bool changed = pw_btn[0] != pw_btn0[0] || pw_btn[1] != pw_btn0[1] || pw_wake != pw_wake0;
		pw_buttons_row(cr, top + 335, "Save changes", 100, changed);
	} else if (PW_PAGE == PW_CREATE) {
		pw_title(cr, "Create a power plan");
		ui_text(cr, ui_font, "To create your own plan, start by selecting one of the following plans that is closest to what you want.", 101, top + 51, G.w - 140, 0, 0, 0, 0, 1, false);
		for (int k = 0; k < 3; k++) {
			double y = top + 81 + k * 50;
			pw_r[9 + k] = (struct rect){ 115, y - 2, 330, 18 };
			ui_radio(cr, 117, y + 1, pw_new_base == k, true, false, false);
			ui_text(cr, ui_font, pw_defaults[k].name, 133, y - 1, 300, 0, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, pw_desc[k], 133, y + 15, 380, 0, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, "Energy savings:", 480, y - 1, 130, 2, 0, 0, 0, 1, false); draw_dots(cr, 622, y + 8, pw_es[k], true);
			ui_text(cr, ui_font, "Performance:", 480, y + 14, 130, 2, 0, 0, 0, 1, false); draw_dots(cr, 622, y + 23, pw_pf[k], false);
		}
		cairo_set_source_rgb(cr, 0.85, 0.86, 0.88); cairo_rectangle(cr, 106, top + 254, G.w - 106 - 108, 1); cairo_fill(cr);
		ui_text(cr, ui_font, "Plan name:", 101, top + 274, 200, 0, 0, 0, 0, 1, false);
		pw_r[12] = (struct rect){ 101, top + 289, 325, 21 };
		if (ui_classic()) ui_classic_field(cr, 101, top + 289, 325, 21, true);
		else { cairo_rectangle(cr, 101.5, top + 289.5, 324, 20); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, pw_name_focus ? 0.24 : 0.67, pw_name_focus ? 0.48 : 0.68, pw_name_focus ? 0.73 : 0.70); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
		int tw = ui_text(cr, ui_font, pw_newname, 106, top + 291, 310, 0, 0, 0, 0, 1, false);
		if (pw_name_focus) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, 107 + tw, top + 292, 1, 15); cairo_fill(cr); }
		pw_buttons_row(cr, top + 341, "Next", 74, pw_newname[0] != 0);
	}
	draw_top(cr);
}
static const char *pw_crumb(void) { static const char *n[4] = { "Power Options", "Edit Plan Settings", "System Settings", "Create a Power Plan" }; return n[PW_PAGE]; }

static void pw_open_edit(int plan) { pw_edit = plan; pw_ed = pw_plans[plan]; pw_creating = false; pw_go(PW_EDIT); }
static void pw_save_buttons(void) {
	if (pw_wake != pw_wake0) { pw_save(); pw_wake0 = pw_wake; }
	if (pw_btn[0] == pw_btn0[0] && pw_btn[1] == pw_btn0[1]) { pw_back(); return; }
	if (pw_job) return;
	const char *conf = pw_logind();
	char sc[1200];
	snprintf(sc, sizeof sc, "f=%s; [ -f $f ] || { mkdir -p $(dirname $f); echo '[Login]' > $f; }; "
		"for kv in HandlePowerKey=%s HandleSuspendKey=%s; do k=${kv%%%%=*}; if grep -qE \"^#?$k=\" $f; then sed -i -E \"s|^#?$k=.*|$kv|\" $f; else echo $kv >> $f; fi; done; "
		"if command -v loginctl >/dev/null 2>&1 && [ -d /run/systemd/system ]; then systemctl kill -s HUP systemd-logind 2>/dev/null; else pkill -HUP elogind 2>/dev/null; fi; exit 0",
		conf, pw_pow_keys[pw_btn[0]], pw_pow_keys[pw_btn[1]]);
	pid_t p = fork();
	if (p == 0) { setsid(); execlp("pkexec", "pkexec", "/bin/sh", "-c", sc, (char *)NULL); _exit(127); }
	pw_job = p;
}
static bool pw_click(void) {
	if (!power_mode) return false;
	if (inr(r_back, px, py) && pw_sp > 0) { pw_back(); return true; }
	if (PW_PAGE == PW_MAIN) {
		if (inr((struct rect){ 26, TOP_H + 12, 175, 34 }, px, py)) { pw_go(PW_BUTTONS); return true; }
		if (inr((struct rect){ 26, TOP_H + 52, 175, 18 }, px, py)) { pw_go(PW_CREATE); return true; }
		if (inr((struct rect){ 8, TOP_H + 77, 192, 34 }, px, py)) { pw_open_edit(pw_active); return true; }
		for (int i = 0; i < pw_n; i++) {
			double y = TOP_H + 132 + i * 50;
			if (inr((struct rect){ 236, y - 2, 200, 18 }, px, py)) { pw_activate(i); return true; }
			if (inr((struct rect){ 256, y + 15, ui_text_width(ui_font, "Change plan settings"), 17 }, px, py)) { pw_open_edit(i); return true; }
		}
		return false;
	}
	if (pw_job) return true;
	if (inr(pw_r[15], px, py)) { pw_back(); return true; }
	if (PW_PAGE == PW_EDIT) {
		if (inr(pw_r[0], px, py)) { pw_pick_for = 0; lp_open(pw_r[0], (int)pw_r[0].w, pw_min_lbl, 16, pw_min_index(pw_ed.display), pw_pick_time); return true; }
		if (pw_r[1].w > 0 && inr(pw_r[1], px, py)) { pw_pick_for = 1; lp_open(pw_r[1], (int)pw_r[1].w, pw_min_lbl, 16, pw_min_index(pw_ed.sleep), pw_pick_time); return true; }
		if (inr(pw_r[2], px, py)) { wc_activate("wayhorn-explorer --power"); return true; }
		if (pw_r[3].w > 0 && inr(pw_r[3], px, py)) {
			if (pw_edit < 3) { pw_ed.display = pw_defaults[pw_edit].display; pw_ed.sleep = pw_defaults[pw_edit].sleep; }
			else { for (int i = pw_edit; i < pw_n - 1; i++) pw_plans[i] = pw_plans[i + 1]; pw_n--; if (pw_active == pw_edit) pw_active = 0; else if (pw_active > pw_edit) pw_active--; pw_save(); pw_back(); }
			return true;
		}
		if (inr(pw_r[14], px, py)) {
			if (pw_creating) { if (pw_n < 12) { pw_plans[pw_n] = pw_ed; pw_active = pw_n++; } pw_save(); pw_cpu(pw_ed.base); pw_sp = 0; pw_creating = false; }
			else { pw_plans[pw_edit] = pw_ed; pw_save(); if (pw_edit == pw_active) pw_cpu(pw_ed.base); pw_back(); }
			return true;
		}
		return true;
	}
	if (PW_PAGE == PW_BUTTONS) {
		if (!pw_unlocked && pw_r[4].w > 0 && inr(pw_r[4], px, py)) { pw_unlocked = true; return true; }
		for (int k = 0; k < 2; k++) if (pw_unlocked && inr(pw_r[5 + k], px, py)) { pw_pick_for = 2 + k; lp_open(pw_r[5 + k], (int)pw_r[5 + k].w, pw_pow_names + (k ? 0 : 0), k ? 3 : 4, pw_btn[k], pw_pick_btn); return true; }
		for (int k = 0; k < 2; k++) if (pw_unlocked && inr(pw_r[7 + k], px, py)) { pw_wake = !k; return true; }
		if (inr(pw_r[14], px, py)) pw_save_buttons();
		return true;
	}
	if (PW_PAGE == PW_CREATE) {
		for (int k = 0; k < 3; k++) if (inr(pw_r[9 + k], px, py)) { pw_new_base = k; return true; }
		pw_name_focus = inr(pw_r[12], px, py);
		if (inr(pw_r[14], px, py) && pw_newname[0]) {                  /* Next: the plan's settings, then Create */
			memset(&pw_ed, 0, sizeof pw_ed); pw_ed = pw_defaults[pw_new_base];
			snprintf(pw_ed.name, sizeof pw_ed.name, "%s", pw_newname); snprintf(pw_ed.id, sizeof pw_ed.id, "custom%ld", (long)time(NULL));
			pw_edit = -1; pw_go(PW_EDIT); pw_creating = true;
		}
		return true;
	}
	return true;
}
static bool pw_key(xkb_keysym_t sym, uint32_t key) {
	if (!power_mode || PW_PAGE == PW_MAIN) return false;
	if (sym == XKB_KEY_Escape) { pw_back(); return true; }
	if (PW_PAGE == PW_CREATE && pw_name_focus) {
		size_t l = strlen(pw_newname);
		if (sym == XKB_KEY_BackSpace) { while (l && (pw_newname[l - 1] & 0xC0) == 0x80) l--; if (l) pw_newname[--l] = 0; return true; }
		char u[8] = ""; xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
		if (u[0] && (unsigned char)u[0] >= 0x20 && u[0] != 0x7f && u[0] != '|' && l + strlen(u) < sizeof pw_newname - 1) strcat(pw_newname, u);
		return true;
	}
	return false;
}
static void pw_tick(void) {
	if (!pw_job) return;
	int st; if (waitpid(pw_job, &st, WNOHANG) != pw_job) return;
	pw_job = 0;
	int code = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
	if (PW_PAGE == PW_BUTTONS) {
		if (code == 126 || code == 127) snprintf(pw_msg, sizeof pw_msg, "The change was cancelled.");
		else if (code) snprintf(pw_msg, sizeof pw_msg, "The change could not be made (error %d).", code);
		else pw_back();
	}
}
static int pw_page_now(void) { return PW_PAGE; }
static const char *pw_crumb_now(void) { return pw_crumb(); }
static bool pw_can_back(void) { return power_mode && pw_sp > 0; }
static bool pw_go_back(void) { return pw_can_back() && pw_back(); }
static int pw_plan_count(void) { return pw_n; }
static const char *pw_plan_name(int i) { return pw_plans[i].name; }
static int pw_plan_base(int i) { return pw_plans[i].base; }
static int pw_active_plan(void) { return pw_active; }
