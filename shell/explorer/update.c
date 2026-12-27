/* wayhorn-explorer: Windows Update (the distribution's packages and Flatpak) and Windows Firewall.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
#include "darken_on.h"
/* ---- Windows Update and Windows Firewall pages, laid out from the VM ---- */
/* ---------- Windows Update: your distribution's packages (and Flatpak apps) ----------
 * The distribution comes from /etc/os-release (ID, then ID_LIKE), not from which programs exist: Gentoo, for one, can have a
 * /usr/bin/apt that is not Debian's. Each check prints "name version" lines without root and without changing anything; the
 * check runs in a child, so the window keeps answering while emerge or dnf think. Install opens a terminal and asks for the rights
 * with pkexec, so polkit shows the UAC dialog (wayhorn-polkit-agent); sudo only where there is no pkexec. */
struct wu_pm { const char *id, *bin, *check, *install, *log, *tool; };
static const struct wu_pm wu_pms[] = {
	{ "gentoo", "emerge", "emerge -puDN @world 2>/dev/null | awk '/^\\[ebuild/ { sub(/^\\[[^]]*\\] */, \"\"); sub(/::.*/, \"\", $1); print $1 }'",
	  "emerge -auDN @world", "/var/log/emerge.log", "emerge" },
	{ "arch", "pacman", "{ checkupdates 2>/dev/null || pacman -Qu 2>/dev/null; } | awk 'NF >= 4 { print $1, $4 } NF == 2 { print $1, $2 }'",
	  "pacman -Syu", "/var/log/pacman.log", "pacman" },
	{ "fedora", "dnf", "dnf -q check-update 2>/dev/null | awk '/^Obsoleting/ { exit } NF == 3 && $1 ~ /\\./ { print $1, $2 }'",
	  "dnf upgrade", "/var/lib/dnf", "dnf" },
	{ "void", "xbps-install", "xbps-install -Mun 2>/dev/null | awk '$2 == \"update\" { print $1 }'",
	  "xbps-install -Su", "/var/db/xbps", "xbps-install" },
	{ "debian", "apt-get", "apt list --upgradable 2>/dev/null | awk -F'[/ ]' 'NR > 1 && NF > 1 { print $1, $3 }'",
	  "sh -c 'apt update && apt upgrade'", "/var/log/apt/history.log", "apt" },
	{ "suse", "zypper", "zypper -q --non-interactive list-updates 2>/dev/null | awk -F'|' 'NR > 2 && NF >= 5 { gsub(/ /, \"\", $3); gsub(/ /, \"\", $5); print $3, $5 }'",
	  "zypper update", "/var/log/zypp/history", "zypper" },
};
#define WU_NPM ((int)(sizeof wu_pms / sizeof *wu_pms))
static const struct wu_pm *wu_pm;             /* NULL: a distribution Windows Update does not know */
static bool wu_flatpak, wu_detected;
static char wu_distro[96] = "Linux";
static void wu_detect(void) {
	if (wu_detected) return;
	wu_detected = true;
	char id[64] = "", like[160] = "", l[256];
	FILE *f = fopen("/etc/os-release", "r");
	while (f && fgets(l, sizeof l, f)) {
		l[strcspn(l, "\n")] = 0;
		char *v = strchr(l, '='); if (!v) continue; *v++ = 0;
		if (*v == '"' || *v == '\'') { v++; v[strcspn(v, "\"'")] = 0; }
		if (!strcmp(l, "ID")) snprintf(id, sizeof id, "%s", v);
		else if (!strcmp(l, "ID_LIKE")) snprintf(like, sizeof like, "%s", v);
		else if (!strcmp(l, "NAME")) snprintf(wu_distro, sizeof wu_distro, "%s", v);
	}
	if (f) fclose(f);
	static const char *alias[][2] = { { "ubuntu", "debian" }, { "linuxmint", "debian" }, { "pop", "debian" }, { "manjaro", "arch" }, { "endeavouros", "arch" },
		{ "cachyos", "arch" }, { "garuda", "arch" }, { "artix", "arch" }, { "rhel", "fedora" }, { "centos", "fedora" }, { "rocky", "fedora" }, { "almalinux", "fedora" },
		{ "nobara", "fedora" }, { "opensuse-tumbleweed", "suse" }, { "opensuse-leap", "suse" }, { "opensuse", "suse" }, { "sles", "suse" } };
	char words[260]; snprintf(words, sizeof words, "%s %s", id, like);
	for (char *w = strtok(words, " "); w && !wu_pm; w = strtok(NULL, " ")) {
		const char *k = w;
		for (unsigned a = 0; a < sizeof alias / sizeof *alias; a++) if (!strcmp(w, alias[a][0])) k = alias[a][1];
		for (int i = 0; i < WU_NPM; i++) if (!strcmp(k, wu_pms[i].id)) wu_pm = &wu_pms[i];
	}
	for (int i = 0; i < WU_NPM && !wu_pm; i++) {                        /* an unknown name: the package manager that is there */
		char c[96]; snprintf(c, sizeof c, "command -v %s >/dev/null 2>&1", wu_pms[i].bin);
		if (system(c) == 0) wu_pm = &wu_pms[i];
	}
	wu_flatpak = system("command -v flatpak >/dev/null 2>&1") == 0;
}
static int wu_fd = -1; static pid_t wu_pid;
static char *wu_buf; static size_t wu_len, wu_cap;
static void wu_start(void) {
	wu_detect();
	if (wu_fd >= 0) return;
	char sh[2048] = "";
	if (wu_pm) snprintf(sh, sizeof sh, "( %s ) | sed 's/^/P /'; ", wu_pm->check);
	if (wu_flatpak) { size_t l = strlen(sh); snprintf(sh + l, sizeof sh - l, "flatpak remote-ls --updates --columns=application,version 2>/dev/null | awk 'NF { print \"F\", $1, $2 }'"); }
	if (!sh[0]) return;
	int p[2]; if (pipe2(p, O_CLOEXEC) < 0) return;
	wu_pid = fork();
	if (wu_pid == 0) {
		setpgid(0, 0);
		dup2(p[1], 1); int nul = open("/dev/null", O_RDWR); if (nul >= 0) { dup2(nul, 0); dup2(nul, 2); }
		execl("/bin/sh", "sh", "-c", sh, (char *)NULL); _exit(127);
	}
	close(p[1]);
	if (wu_pid < 0) { close(p[0]); return; }
	wu_fd = p[0]; fcntl(wu_fd, F_SETFL, O_NONBLOCK); wu_len = 0;
	n_litems = 0; list_busy = true;
}
static void wu_finish(void) {
	close(wu_fd); wu_fd = -1; waitpid(wu_pid, NULL, 0); wu_pid = 0;
	n_litems = 0;
	char *save = NULL;
	if (wu_buf) { wu_buf[wu_len] = 0;
		for (char *l = strtok_r(wu_buf, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
			char kind = l[0], name[200] = "", ver[100] = "";
			if (strlen(l) < 3) continue;
			sscanf(l + 2, "%199s %99s", name, ver);
			if (name[0]) lpush(name, kind == 'F' ? "Flatpak app" : ver[0] ? ver : "Important update");
		} }
	list_busy = false;
}
static void wu_read(void) {                                             /* called when the check's pipe has data or closed */
	for (;;) {
		if (wu_len + 4097 > wu_cap) { wu_cap = wu_cap ? wu_cap * 2 : 65536; wu_buf = realloc(wu_buf, wu_cap); }
		ssize_t n = read(wu_fd, wu_buf + wu_len, 4096);
		if (n > 0) { wu_len += n; continue; }
		if (n == 0) wu_finish();
		return;
	}
}
static void wu_install(void) {
	char c[1200], cmds[700] = "";
	if (wu_pm) snprintf(cmds, sizeof cmds, "R=pkexec; command -v pkexec >/dev/null || R=sudo; \\$R %s", wu_pm->install);   /* \\$: for the inner shell */
	if (wu_flatpak) { size_t l = strlen(cmds); snprintf(cmds + l, sizeof cmds - l, "%sflatpak update", cmds[0] ? "; " : ""); }
	if (!cmds[0]) return;
	snprintf(c, sizeof c, "wayhorn-cmd sh -c \"%s; echo; echo Press Enter to close; read x\"", cmds);
	wc_activate(c);
}
static bool wu_checked;
static struct rect wu_btn, wu_view, fw_chg;
static void ul(cairo_t *cr, const char *t, double x, double y, bool hot) { ui_text(cr, ui_font, t, x, y, 300, 0, 0, hot ? 0.45 : 0.33, 0.8, 1, false); if (hot) { cairo_set_source_rgb(cr, 0, 0.33, 0.8); cairo_rectangle(cr, x, y + 15, ui_text_width(ui_font, t), 1); cairo_fill(cr); } }
static void draw_update_page(cairo_t *cr) {
	double top = TOP_H, H = G.h, W = G.w;
	set_page(cr); cairo_paint(cr); draw_nav_panel(cr, top, H);
	static const char *nv[8] = { "Check for updates", "Change settings", "View update history", "Restore hidden updates", "Updates: frequently asked", "questions", "Learn about Windows Ultimate", "Extras" };
	static const double ny[8] = { 14, 40, 65, 90, 115, 130, 155, 170 };
	for (int i = 0; i < 8; i++) ui_text(cr, ui_font, nv[i], 28, top + ny[i], 170, 0, NAVL, 1, false);
	ui_text(cr, ui_font, "See also", 28, H - 87, 150, 0, NAVH, 1, false); ui_text(cr, ui_font, "Security Center", 28, H - 62, 165, 0, NAVL, 1, false); ui_text(cr, ui_font, "Installed Updates", 28, H - 37, 165, 0, NAVL, 1, false);
	ui_text(cr, "Segoe UI 12", "Windows Update", 236, top + 22, 520, 0, LNK2, 1, false);
	bool avail = wu_checked && n_litems > 0, ok = wu_checked && !n_litems && !list_busy;
	double bx = 236, by = top + 60, bw = W - 236 - 20, bh = 84;
	cairo_set_source_rgb(cr, 0.80, 0.80, 0.82); cairo_rectangle(cr, bx + 0.5, by + 0.5, bw, bh); cairo_stroke(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(bx, 0, bx + bw, 0);
	if (ok) { cairo_pattern_add_color_stop_rgb(g, 0, 0.84, 0.95, 0.84); cairo_pattern_add_color_stop_rgb(g, 1, 1, 1, 1); } else if (avail) { cairo_pattern_add_color_stop_rgb(g, 0, 1, 0.92, 0.65); cairo_pattern_add_color_stop_rgb(g, 1, 1, 1, 1); } else { cairo_pattern_add_color_stop_rgb(g, 0, 0.99, 0.72, 0.74); cairo_pattern_add_color_stop_rgb(g, 1, 1, 1, 1); }
	cairo_set_source(cr, g); cairo_rectangle(cr, bx + 1, by + 1, bw - 1, 33); cairo_fill(cr); cairo_pattern_destroy(g);
	draw_icon(cr, "shield", 16, bx + 8, by + 9);
	ui_text(cr, "Segoe UI 11", ok ? "Windows is up to date" : avail ? "Download and install updates for your computer" : "Check for updates for your computer", bx + 34, by + 7, bw - 40, 0, ok ? 0.1 : avail ? 0.4 : 0.62, ok ? 0.4 : avail ? 0.3 : 0.08, ok ? 0.1 : 0.15, 1, false);
	cairo_set_source_rgb(cr, 0.85, 0.85, 0.87); cairo_rectangle(cr, bx + 1, by + 34, bw - 1, 1); cairo_fill(cr);
	wu_detect();
	char msg[200];
	if (!wu_pm && !wu_flatpak) snprintf(msg, sizeof msg, "Windows Update cannot check %s for updates yet.", wu_distro);
	else if (list_busy) snprintf(msg, sizeof msg, "Checking for updates...");
	else if (avail) snprintf(msg, sizeof msg, n_litems == 1 ? "1 important update is available" : "%d important updates are available", n_litems);
	else snprintf(msg, sizeof msg, "%s", ok ? "There are no updates available for your computer." : "Always install the latest updates to enhance your computer's security and performance.");
	{ const char *fnt = avail ? ui_font_bold : ui_font; double mw = bw - 190;   /* two lines when it is long, as in Vista */
	  char a[200]; snprintf(a, sizeof a, "%s", msg); char *b = NULL;
	  /* the first line: drop words from its end until it fits (restoring the previous cut would find the same space
	     again, a loop without end whenever two or more words have to move) */
	  while (ui_text_width(fnt, a) > mw) { char *sp = strrchr(a, ' '); if (!sp) break; *sp = 0; b = sp + 1; }
	  ui_text(cr, fnt, a, bx + 34, by + 42, mw, 0, 0, 0, 0, 1, false);
	  if (b && !avail) ui_text(cr, fnt, msg + (b - a), bx + 34, by + 57, mw, 0, 0, 0, 0, 1, false); }
	wu_view = (struct rect){ 0, 0, 0, 0 };
	if (avail) { wu_view = (struct rect){ bx + 34, by + 60, ui_text_width(ui_font, "View available updates"), 16 }; ul(cr, "View available updates", wu_view.x, wu_view.y, inr(wu_view, px, py)); }
	wu_btn = (struct rect){ 0, 0, 0, 0 };
	if (!ok && (wu_pm || wu_flatpak)) {                                  /* Vista: Check for updates, then Install updates; none when up to date */
		wu_btn = (struct rect){ bx + bw - 146, by + 43, 125, 23 };
		ui_button_frame(cr, wu_btn.x, wu_btn.y, wu_btn.w, wu_btn.h, ui_button_state(!list_busy, inr(wu_btn, px, py), inr(wu_btn, px, py) && mouse_down, true));
		double tx = wu_btn.x;
		if (avail) { draw_icon(cr, "shield", 16, wu_btn.x + 10, wu_btn.y + 3); tx += 10; }
		ui_text(cr, ui_font, list_busy ? "Checking..." : avail ? "Install updates" : "Check for updates", tx, wu_btn.y + 4, wu_btn.w, 1, 0, 0, 0, 1, false);
	}
	char last[64] = "Never", inst[64] = "Never"; { struct stat st; char lp[PATH_MAX]; snprintf(lp, sizeof lp, "%s/.cache/wayhorn-update-check", g_get_home_dir()); if (stat(lp, &st) == 0) { struct tm tm; localtime_r(&st.st_mtime, &tm); strftime(last, sizeof last, "%d/%m/%Y at %H.%M", &tm); } if (wu_pm && stat(wu_pm->log, &st) == 0) { struct tm tm; localtime_r(&st.st_mtime, &tm); strftime(inst, sizeof inst, "%d/%m/%Y at %H.%M", &tm); } }
	char how[120], what[200];
	snprintf(how, sizeof how, "Install updates manually%s%s%s", wu_pm ? " (" : "", wu_pm ? wu_pm->tool : "", wu_pm ? ")" : "");
	snprintf(what, sizeof what, "For %s%s%s", wu_pm ? wu_distro : "", wu_pm ? " packages" : "", wu_flatpak ? (wu_pm ? " and Flatpak apps" : "Flatpak apps") : "");
	static const char *lb[4] = { "Most recent check for updates:", "Updates were installed:", "You have Windows set to:", "You receive updates:" };
	const char *vl[4] = { last, inst, how, what };
	for (int i = 0; i < 4; i++) { ui_text(cr, ui_font, lb[i], 236, top + 175 + i * 18, 190, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, vl[i], 411, top + 175 + i * 18, W - 430, 0, 0, 0, 0, 1, false); }
	cairo_set_source_rgb(cr, 1, 1, 0.88); cairo_rectangle(cr, 409, top + 250, 195, 24); cairo_fill(cr); cairo_set_source_rgb(cr, 0.85, 0.83, 0.6); cairo_rectangle(cr, 409.5, top + 250.5, 194, 23); cairo_stroke(cr);
	ul(cr, "Get updates for more products", 434, top + 254, false);
	if (avail) { cairo_save(cr); cairo_rectangle(cr, 200, top + 290, W - 200, H - top - 290); cairo_clip(cr); for (int i = 0; i < n_litems; i++) ui_text(cr, ui_font, litems[i].name, 246, top + 292 + i * 18 - list_scroll, W - 270, 0, 0, 0, 0, 1, false); cairo_restore(cr); }
	draw_top(cr);
}
static void draw_firewall_page(cairo_t *cr) {
	double H = G.h, W = G.w;
	set_page(cr); cairo_paint(cr); draw_nav_panel(cr, 0, H);
	draw_icon(cr, "shield", 16, 14, 29); ui_text(cr, ui_font, "Turn Windows Firewall on or", 28, 22, 170, 0, NAVL, 1, false); ui_text(cr, ui_font, "off", 28, 37, 170, 0, NAVL, 1, false);
	draw_icon(cr, "shield", 16, 14, 69); ui_text(cr, ui_font, "Allow a program through", 28, 62, 170, 0, NAVL, 1, false); ui_text(cr, ui_font, "Windows Firewall", 28, 77, 170, 0, NAVL, 1, false);
	ui_text(cr, ui_font, "See also", 28, H - 87, 150, 0, NAVH, 1, false); ui_text(cr, ui_font, "Security Center", 28, H - 61, 150, 0, NAVL, 1, false); ui_text(cr, ui_font, "Network Center", 28, H - 35, 150, 0, NAVL, 1, false);
	ui_text(cr, "Segoe UI 12", "Windows Firewall", 210, 27, 500, 0, LNK2, 1, false);
	ui_text(cr, ui_font, "Windows Firewall can help prevent hackers or malicious software from gaining access to your", 210, 53, W - 220, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "computer through the Internet or network.", 210, 68, W - 220, 0, 0, 0, 0, 1, false);
	ul(cr, "How does a firewall help protect my computer?", 210, 93, inr((struct rect){ 210, 93, 250, 16 }, px, py));
	bool known = n_litems > 0 && !strstr(litems[0].sub, "administrator"), on = known && strstr(litems[0].name, "is on");
	double bx = 210, by = 119, bw = W - 210 - 14, bh = 158;
	cairo_set_source_rgb(cr, 0.80, 0.80, 0.82); cairo_rectangle(cr, bx + 0.5, by + 0.5, bw, bh); cairo_stroke(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, by, 0, by + 30); if (on) { cairo_pattern_add_color_stop_rgb(g, 0, 0.82, 0.94, 0.82); cairo_pattern_add_color_stop_rgb(g, 1, 0.93, 0.98, 0.93); } else { cairo_pattern_add_color_stop_rgb(g, 0, 1, 0.92, 0.65); cairo_pattern_add_color_stop_rgb(g, 1, 1, 0.97, 0.85); }
	cairo_set_source(cr, g); cairo_rectangle(cr, bx + 1, by + 1, bw - 1, 30); cairo_fill(cr); cairo_pattern_destroy(g);
	draw_icon(cr, "shield", 16, bx + 8, by + 7); ui_text(cr, "Segoe UI 10", on ? "Windows Firewall is helping to protect your computer" : "Windows Firewall status could not be read", bx + 32, by + 7, bw - 40, 0, 0.1, 0.25, 0.1, 1, false);
	cairo_set_source_rgb(cr, 0.85, 0.85, 0.87); cairo_rectangle(cr, bx + 1, by + 31, bw - 1, 1); cairo_fill(cr);
	ui_text(cr, ui_font, on ? "Windows Firewall is on." : "Reading the firewall needs administrator rights.", bx + 8, by + 41, 340, 0, 0, 0, 0, 1, false);
	fw_chg = (struct rect){ bx + 338, by + 39, 130, 18 }; draw_icon(cr, "shield", 16, fw_chg.x, by + 40); ul(cr, "Change settings", fw_chg.x + 20, by + 41, inr(fw_chg, px, py));
	ui_text(cr, ui_font, "Inbound connections that do not have an exception are blocked.", bx + 8, by + 64, bw - 20, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Display a notification when a program is blocked:", bx + 8, by + 87, 340, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Yes", bx + 358, by + 87, 100, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Network location:", bx + 8, by + 110, 340, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Private network", bx + 358, by + 110, 140, 0, 0, 0, 0, 1, false);
	ul(cr, "What are network locations?", bx + 8, by + 133, inr((struct rect){ bx + 8, by + 133, 160, 16 }, px, py));
}

static void draw_list_page(cairo_t *cr) {
	if (list_kind == 4) { draw_update_page(cr); return; }
	if (list_kind == 5) { draw_firewall_page(cr); return; }
	double top = TOP_H, H = G.h;
	set_page(cr); cairo_paint(cr);
	draw_nav_panel(cr, top, H);
	if (list_kind == 1 && ua_page_now() != 0) { draw_ua_page(cr); return; }
	if (list_kind == 1) {                                               /* User Accounts, as on the VM */
		static const char *nv[9] = { "Create a password reset disk", "Manage your network", "passwords", "Manage your file encryption", "certificates", "Configure advanced user", "profile properties", "Change my environment", "variables" };
		static const double ny[9] = { 39, 65, 80, 105, 120, 145, 160, 185, 200 };
		ui_text(cr, ui_font, "Tasks", 28, top + 14, 150, 0, NAVH, 1, false);
		for (int i = 0; i < 9; i++) ui_text(cr, ui_font, nv[i], 28, top + ny[i], 170, 0, NAVL, 1, false);
		ui_text(cr, ui_font, "See also", 30, H - 60, 150, 0, NAVH, 1, false); draw_icon(cr, "shield", 16, 6, H - 36); ui_text(cr, ui_font, "Parental Controls", 28, H - 35, 165, 0, NAVL, 1, false);
		ui_text(cr, "Segoe UI 12", "Make changes to your user account", 223, top + 22, 520, 0, LNK2, 1, false);
		static const char *lk[7] = { "Change your password", "Remove your password", "Change your picture", "Change your account name", "Change your account type", "Manage another account", "Turn User Account Control on or off" };
		static const double ly[7] = { 61, 83, 105, 127, 150, 202, 224 }; static const bool sh[7] = { 0, 0, 0, 1, 1, 1, 1 };   /* the VM's, with a password set */
		for (int i = 0; i < 7; i++) { double x = 245; if (sh[i]) draw_icon(cr, "shield", 16, 227, top + ly[i] - 1); bool hot = inr((struct rect){ x, top + ly[i], 260, 16 }, px, py);
			ui_text(cr, ui_font, lk[i], x, top + ly[i], 270, 0, 0, hot ? 0.45 : 0.4, 0.8, 1, false); if (hot) { cairo_set_source_rgb(cr, 0, 0.4, 0.8); cairo_rectangle(cr, x, top + ly[i] + 15, ui_text_width(ui_font, lk[i]), 1); cairo_fill(cr); } }
		double cw = G.w - 200 - 245 - 14, cx = 533 - 8 + (G.w > 779 ? G.w - 779 : 0); (void)cw;
		cairo_set_source_rgb(cr, 241 / 255.0, 248 / 255.0, 254 / 255.0); cairo_rectangle(cr, cx, top + 55, 240, 86); cairo_fill(cr);
		cairo_set_source_rgb(cr, 224 / 255.0, 236 / 255.0, 245 / 255.0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, cx + 0.5, top + 55.5, 239, 85); cairo_stroke(cr);
		ua_frame(cr, ua_user_pic(ua_me()), cx + 14, top + 66, 48);                     /* the account tile, as on the VM: framed picture, name, type, password */
		if (n_litems) { ui_text(cr, "Segoe UI 11", litems[0].name, cx + 88, top + 70, 140, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, litems[0].sub, cx + 88, top + 89, 140, 0, 0, 0, 0, 1, false); ui_text(cr, ui_font, "Password protected", cx + 88, top + 104, 140, 0, 0, 0, 0, 1, false); }
		draw_top(cr); return;
	}
	static const char *tasks[9] = { "Add a printer", "Add or remove user accounts", "Scan for hardware changes", "Add a device", "Check for updates", "Change settings", "Change keyboards", "Change formats", "Settings" };
	static const char *heads[9] = { "Printers", "Make changes to your user account", "Device Manager", "Bluetooth Devices", "Windows Update", "Windows Firewall", "Keyboard", "Regional and Language Options", "Game Controllers" };
	ui_text(cr, ui_font, tasks[list_kind], 28, top + 14, 170, 0, NAVH, 1, false);
	if (!list_kind) ui_text(cr, ui_font, "Open the print server", 28, top + 40, 170, 0, NAVL, 1, false);
	ui_text(cr, "Segoe UI 12", heads[list_kind], 223, top + 20, 520, 0, LNK2, 1, false);
	if (list_kind >= 2) {
		if (list_busy) { ui_text(cr, ui_font, list_kind == 4 ? "Checking for updates... this can take a while." : "Please wait...", 223, top + 60, 520, 0, 0.2, 0.2, 0.2, 1, false); draw_top(cr); return; }
		if (!n_litems) ui_text(cr, ui_font, list_kind == 4 ? "Windows is up to date. There are no updates to install." : list_kind == 3 ? "No Bluetooth devices were found." : "Nothing to show.", 223, top + 60, 520, 0, 0, 0, 0, 1, false);
		cairo_save(cr); cairo_rectangle(cr, 200, top + 50, G.w - 200, H - top - 50); cairo_clip(cr);
		for (int i = 0; i < n_litems; i++) {
			double y = top + 56 + i * 22 - list_scroll; struct rect r = { 210, y, G.w - 230, 22 };
			if (lsel == i) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 1); else if (inr(r, px, py)) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 0);
			ui_text(cr, ui_font, litems[i].name, 222, y + 3, G.w - 480, 0, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, litems[i].sub, G.w - 250, y + 3, 230, 0, 0.4, 0.4, 0.4, 1, false);
		}
		cairo_restore(cr); draw_top(cr); return;
	}
	if (!n_litems) ui_text(cr, ui_font, list_kind ? "No user accounts were found." : "No printers are installed. Click \"Add a printer\" to set one up.", 223, top + 60, 520, 0, 0, 0, 0, 1, false);
	for (int i = 0; i < n_litems; i++) {
		double x = 223 + (i % 2) * 270, y = top + 60 + (i / 2) * 76; struct rect r = { x - 6, y - 4, 262, 70 };
		if (lsel == i) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 1); else if (inr(r, px, py)) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 0);
		if (list_kind) { static cairo_surface_t *pic; static bool tried; if (!tried) { tried = true; pic = logon_user_picture(); } if (pic) { cairo_save(cr); cairo_translate(cr, x, y + 4); cairo_scale(cr, 52.0 / cairo_image_surface_get_width(pic), 52.0 / cairo_image_surface_get_height(pic)); cairo_set_source_surface(cr, pic, 0, 0); cairo_paint(cr); cairo_restore(cr); } }
		else { char pp[700]; static cairo_surface_t *ic; if (!ic) { ui_asset("controlpanel/c_printers.png", pp, sizeof pp); ic = cairo_image_surface_create_from_png(pp); } if (cairo_surface_status(ic) == CAIRO_STATUS_SUCCESS) { cairo_set_source_surface(cr, ic, x + 2, y + 4); cairo_paint(cr); } }
		ui_text(cr, ui_font_bold, litems[i].name, x + 64, y + 10, 190, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, litems[i].sub, x + 64, y + 29, 190, 0, 0.4, 0.4, 0.4, 1, false);
	}
	draw_top(cr);
}

static void draw_wset(cairo_t *cr); static void draw_ap_page(cairo_t *cr); static void draw_apd(cairo_t *cr); static void draw_dfp(cairo_t *cr); static void draw_ow(cairo_t *cr); static void draw_pr(cairo_t *cr);
static void draw(cairo_t *cr) {
	plx = plex_style();
	m48 = !plx && !ui_classic() && !ui_dark() && ui_vstyle_part("explorer/travel", NULL, NULL) != NULL;
	lhx = plx || m48 || (!ui_classic() && !ui_dark() && ui_vstyle_part("explorer/back", NULL, NULL) != NULL);
	{ double cb[3]; crx = !lhx && !chooser && !games_mode && !ui_dark() && ui_scheme() == UI_SCHEME_AERO && ui_vstyle_color("crystal.band", cb);
	  crb = !crx && !lhx && !chooser && !games_mode && !ui_dark() && ui_scheme() == UI_SCHEME_AERO && ui_vstyle_part("glass/curtain", NULL, NULL); if (crb) crx = true; }
	ui_dark_text(ui_dark());                                             /* every page follows the dark mode: its dark text is drawn light */
	r_help = (struct rect){ 0, 0, 0, 0 };                               /* set again by the pages that draw the ? button */
	if (list_mode) { draw_list_page(cr); return; }
	if (pf_mode) { draw_pf(cr); return; }
	if (power_mode) { draw_power(cr); return; }
	if (wset_mode) { draw_wset(cr); return; }
	if (perf_mode) { draw_perf(cr); return; }
	if (ap_mode) { draw_ap_page(cr); return; }
	if (apd_mode) { draw_apd(cr); return; }
	if (srh_mode) { draw_srh(cr); return; }
	if (dfp_mode) { draw_dfp(cr); return; }
	if (ow_mode) { draw_ow(cr); return; }
	if (pr_mode) { draw_pr(cr); return; }
	if (bnp_mode) { draw_bnp(cr); return; }
	if (bnw_mode) { draw_bnw(cr); return; }
	if (dt_mode) { draw_datetime(cr); return; }
	if (dtset_mode) { draw_dtset(cr); return; }
	if (tzset_mode) { draw_tzset(cr); return; }
	if (inetset_mode) { draw_inetset(cr); return; }
	if (dm_mode) { draw_devmgr(cr); return; }
	if (cd_mode && cd_kind == 5) { draw_folderopts(cr); return; }
	if (cd_mode && cd_kind == 9) { draw_pwadv(cr); return; }
	if (cd_mode) { draw_classic(cr); return; }
	if (games_mode) { draw_games(cr); return; }
	if (cp_mode) { draw_controlpanel(cr); return; }
	if (welcome_mode) { draw_welcome(cr); return; }
	if (system_mode) { draw_system(cr); return; }
	if (props_mode) { ui_dark_text(ui_dark()); draw_props_window(cr); ui_dark_text(false); return; }   /* the Properties window follows the dark mode */
	ui_dark_text(true);                                                  /* the folder view is dark-ready: its dark text is drawn light */
	if (ui_dark()) cairo_set_source_rgb(cr, DK_BG); else cairo_set_source_rgb(cr, LIGHT_BG); cairo_paint(cr);
	draw_nav(cr);
	draw_list(cr);
	draw_preview(cr);
	draw_details(cr);
	draw_cmdbar(cr);
	draw_top(cr);
	draw_slide(cr);
	ui_dark_text(false);                                                 /* the dialogs and menus drawn after stay light */
	if (!dlgw_active()) dlg_draw(cr);
}

#include "darken_off.h"
