/* User Accounts (Control Panel), the pages behind its links; included by explorer.c. All measured in the VM, in the same
 * window as Vista (the address bar becomes "User Accounts > Change Your Password", Back returns):
 *   Change / Create / Remove your password, Change your picture (Vista's 12 pictures, or Browse), Change your account name,
 *   Change your account type, Manage another account (+ Create a new account, and the pages for another account),
 *   Turn User Account Control on or off.
 * What needs root runs through pkexec, which shows Wayhorn's UAC prompt: chpasswd / passwd -d, usermod -c, gpasswd,
 * useradd, userdel; "UAC off" is a polkit rule that lets administrators through without a password, as Vista's switch. */
#include <pwd.h>
#include <grp.h>

enum { UA_MAIN, UA_PW, UA_RMPW, UA_PIC, UA_NAME, UA_TYPE, UA_MANAGE, UA_OTHER, UA_NEW, UA_UAC, UA_DELETE };
static int ua_stack[8], ua_sp;                                   /* the pages visited: ua_stack[ua_sp] is shown */
#define UA_PAGE (ua_stack[ua_sp])
static char ua_user[64];                                          /* whose account the pages change (yours, or the one picked in Manage) */
static char ua_f[5][128]; static int ua_focus = -1;             /* the text boxes of the page shown */
static int ua_radio, ua_pic = -1; static bool ua_uac_on = true;
static char ua_msg[200]; static pid_t ua_job; static int ua_job_kind;
static struct { char login[64], full[96], home[256]; bool admin; } ua_acc[24]; static int ua_nacc;

static const char *ua_admin_group(void) { return getgrnam("wheel") ? "wheel" : getgrnam("sudo") ? "sudo" : "admin"; }
static bool ua_is_admin(const char *login) {
	struct group *g = getgrnam(ua_admin_group()); if (!g) return false;
	for (char **m = g->gr_mem; m && *m; m++) if (!strcmp(*m, login)) return true;
	struct passwd *pw = getpwnam(login); return pw && pw->pw_gid == g->gr_gid;
}
static void ua_accounts(void) {                                   /* the people's accounts: uid 1000 and up, with a login shell */
	ua_nacc = 0; setpwent(); struct passwd *pw;
	while ((pw = getpwent()) && ua_nacc < 24) {
		if (pw->pw_uid < 1000 || pw->pw_uid >= 60000 || strstr(pw->pw_shell, "nologin") || strstr(pw->pw_shell, "false")) continue;
		snprintf(ua_acc[ua_nacc].login, 64, "%s", pw->pw_name);
		char full[96]; snprintf(full, sizeof full, "%s", pw->pw_gecos ? pw->pw_gecos : ""); char *c = strchr(full, ','); if (c) *c = 0;
		snprintf(ua_acc[ua_nacc].full, 96, "%s", full[0] ? full : pw->pw_name);
		if (!full[0] && ua_acc[ua_nacc].full[0] >= 'a' && ua_acc[ua_nacc].full[0] <= 'z') ua_acc[ua_nacc].full[0] = (char)(ua_acc[ua_nacc].full[0] - 32);
		snprintf(ua_acc[ua_nacc].home, 256, "%s", pw->pw_dir);
		ua_acc[ua_nacc].admin = ua_is_admin(pw->pw_name);
		ua_nacc++;
	}
	endpwent();
}
static const char *ua_me(void) { struct passwd *pw = getpwuid(getuid()); return pw ? pw->pw_name : "user"; }
static bool ua_self(void) { return !ua_user[0] || !strcmp(ua_user, ua_me()); }
static const char *ua_login(void) { return ua_user[0] ? ua_user : ua_me(); }
static void ua_display(const char *login, char *full, size_t n, bool *admin) {
	struct passwd *pw = getpwnam(login);
	char g[96] = ""; if (pw && pw->pw_gecos) { snprintf(g, sizeof g, "%s", pw->pw_gecos); char *c = strchr(g, ','); if (c) *c = 0; }
	snprintf(full, n, "%s", g[0] ? g : login);
	if (!g[0] && full[0] >= 'a' && full[0] <= 'z') full[0] = (char)(full[0] - 32);     /* no full name: the login, as the main page shows it */
	if (admin) *admin = ua_is_admin(login);
}
static bool ua_uac_rule(void) { return access("/etc/polkit-1/rules.d/49-wayhorn-uac-off.rules", F_OK) == 0; }

/* the account pictures: Vista's order on the VM (usertile10..12, 2..9, then the default one) */
static cairo_surface_t *ua_pics[12]; static bool ua_pics_tried;
static const char *ua_pic_file[12] = { "usertile10", "usertile11", "usertile12", "usertile2", "usertile3", "usertile4", "usertile5", "usertile6", "usertile7", "usertile8", "usertile9", "user" };
static cairo_surface_t *ua_load_pic(const char *path, int size) {
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(path, size, size, FALSE, NULL);
	if (!pb) return NULL;
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	const unsigned char *src = gdk_pixbuf_get_pixels(pb);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	unsigned char *dst = cairo_image_surface_get_data(s); int ds = cairo_image_surface_get_stride(s);
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		const unsigned char *q = src + y * rs + x * n; unsigned a = n == 4 ? q[3] : 255;
		*((uint32_t *)(dst + y * ds) + x) = (a << 24) | ((q[0] * a / 255) << 16) | ((q[1] * a / 255) << 8) | (q[2] * a / 255);
	}
	cairo_surface_mark_dirty(s); g_object_unref(pb);
	return s;
}
static void ua_pics_load(void) {
	if (ua_pics_tried) return;
	ua_pics_tried = true;
	for (int i = 0; i < 12; i++) { char p[700]; snprintf(p, sizeof p, "%s/usertiles/%s.bmp", ui_assets_dir(), ua_pic_file[i]); ua_pics[i] = ua_load_pic(p, 48); }
}
/* a picture in Vista's light frame (the tile on every page is 60 x 60 with the picture 48 px inside) */
static void ua_frame(cairo_t *cr, cairo_surface_t *pic, double x, double y, double size) {
	double f = size * 6 / 48.0;
	rrect(cr, x + 0.5, y + 0.5, size + 2 * f - 1, size + 2 * f - 1, f * 0.8);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + size + 2 * f);
	cairo_pattern_add_color_stop_rgb(g, 0, 0.98, 0.99, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.80, 0.86, 0.90);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, 0.55, 0.62, 0.68); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	if (pic) { cairo_save(cr); cairo_translate(cr, x + f, y + f); cairo_scale(cr, size / cairo_image_surface_get_width(pic), size / cairo_image_surface_get_height(pic)); cairo_set_source_surface(cr, pic, 0, 0); cairo_paint(cr); cairo_restore(cr); }
	cairo_set_source_rgba(cr, 0, 0, 0, 0.35); cairo_rectangle(cr, x + f - 0.5, y + f - 0.5, size + 1, size + 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
}
static char ua_cached_for[64]; static cairo_surface_t *ua_cached;
static cairo_surface_t *ua_user_pic(const char *login) {        /* someone's ~/.face, else the default picture */
	char *cached_for = ua_cached_for; cairo_surface_t *cached = ua_cached;
	if (!strcmp(cached_for, login) && cached) return cached;
	if (cached) cairo_surface_destroy(cached);
	cached = NULL; snprintf(cached_for, sizeof ua_cached_for, "%s", login);
	struct passwd *pw = getpwnam(login);
	if (pw) { char p[600]; snprintf(p, sizeof p, "%s/.face", !strcmp(login, ua_me()) ? g_get_home_dir() : pw->pw_dir); cached = ua_load_pic(p, 48); }   /* yours: $HOME, as the lock screen and Start menu read it */
	if (!cached) { char p[700]; snprintf(p, sizeof p, "%s/usertiles/user.bmp", ui_assets_dir()); cached = ua_load_pic(p, 48); }
	ua_cached = cached;
	return cached;
}
static void ua_pic_changed(void) { ua_cached_for[0] = 0; logon_user_picture_reload(); }

/* the account summary under each page title: picture, name, type, "Password protected" */
static void ua_summary(cairo_t *cr, const char *login, double x, double y) {
	char full[96]; bool admin; ua_display(login, full, sizeof full, &admin);
	ua_frame(cr, ua_user_pic(login), x, y, 48);
	ui_text(cr, "Segoe UI 11", full, x + 75, y + 6, 300, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, admin ? "Administrator" : "Standard user", x + 75, y + 26, 300, 0, 0, 0, 0, 1, false);
	ui_text(cr, ui_font, "Password protected", x + 75, y + 41, 300, 0, 0, 0, 0, 1, false);
}
static void ua_title(cairo_t *cr, const char *t, double y) { ui_text(cr, "Segoe UI 12", t, 101, y, G.w - 140, 0, LNK2, 1, false); }
static struct rect ua_boxes[5];
static void ua_box(cairo_t *cr, int i, double x, double y, double w, const char *placeholder, bool secret) {
	ua_boxes[i] = (struct rect){ x, y, w, 21 };
	bool foc = ua_focus == i;
	if (ui_classic()) ui_classic_field(cr, x, y, w, 21, true);
	else { cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, 20); set_page(cr); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, foc ? 0.24 : 0.67, foc ? 0.48 : 0.68, foc ? 0.73 : 0.70); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
	char shown[260] = "";
	if (secret) { size_t n = 0; for (const char *c = ua_f[i]; *c && n < 80; c++) if ((*c & 0xC0) != 0x80) { strcat(shown, "\xe2\x97\x8f"); n++; } }
	else snprintf(shown, sizeof shown, "%s", ua_f[i]);
	if (!ua_f[i][0] && !foc) ui_text(cr, ui_font, placeholder, x + 6, y + 2, w - 10, 0, 0.43, 0.43, 0.43, 1, false);
	int tw = ua_f[i][0] ? ui_text(cr, ui_font, shown, x + 6, y + 2, w - 10, 0, 0, 0, 0, 1, false) : 0;
	if (foc) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, x + 7 + tw, y + 3, 1, 15); cairo_fill(cr); }
}
static struct rect ua_btn_r[2];
static void ua_buttons(cairo_t *cr, double y, const char *ok, double okw, bool ok_on) {
	cairo_set_source_rgb(cr, 0.85, 0.86, 0.88); cairo_rectangle(cr, 0, y - 12, G.w, 1); cairo_fill(cr);   /* the line across the page */
	double cx = G.w - 104 - 74, ox = cx - 8 - okw;
	ua_btn_r[0] = (struct rect){ ox, y, okw, 21 }; ua_btn_r[1] = (struct rect){ cx, y, 74, 21 };
	for (int k = 0; k < 2; k++) {
		bool en = k || (ok_on && !ua_job), hot = en && inr(ua_btn_r[k], px, py);
		ui_button_frame(cr, ua_btn_r[k].x, ua_btn_r[k].y, ua_btn_r[k].w, 21, ui_button_state(en, hot, hot && mouse_down, !k));
		ui_text(cr, ui_font, k ? "Cancel" : ok, ua_btn_r[k].x, y + 3, ua_btn_r[k].w, 1, en ? 0 : 0.55, en ? 0 : 0.55, en ? 0 : 0.55, 1, false);
	}
	if (ua_msg[0]) ui_text(cr, ui_font, ua_msg, 101, y + 3, ox - 120, 0, 0.7, 0, 0, 1, false);
}
static struct rect ua_links[8]; static int ua_nlinks;
static void ua_link(cairo_t *cr, const char *t, double x, double y, bool shield) {
	if (shield) draw_icon(cr, "shield", 16, x - 18, y - 1);
	struct rect r = { x, y, ui_text_width(ui_font, t), 17 };
	if (ua_nlinks < 8) ua_links[ua_nlinks++] = r;
	ul(cr, t, x, y, inr(r, px, py));
}
static void ua_radio_row(cairo_t *cr, int i, double y, const char *label, const char *desc[], int nd, bool enabled) {
	ui_radio(cr, 101, y + 2, ua_radio == i, enabled, false, false);
	double g = enabled ? 0 : 0.55;
	ui_text(cr, ui_font, label, 117, y, 300, 0, g, g, g, 1, false);
	for (int k = 0; k < nd; k++) ui_text(cr, ui_font, desc[k], 117, y + 17 + k * 15, G.w - 150, 0, 0, 0, 0, 1, false);
}

static void draw_ua_page(cairo_t *cr) {
	double top = TOP_H;
	set_page(cr); cairo_paint(cr);
	ua_nlinks = 0;
	const char *who = ua_login(); bool self = ua_self();
	char full[96]; bool admin; ua_display(who, full, sizeof full, &admin);
	char t[200];
	switch (UA_PAGE) {
	case UA_PW:
		ua_title(cr, self ? "Change your password" : (snprintf(t, sizeof t, "Change %s's password", full), t), top + 22);
		ua_summary(cr, who, 103, top + 64);
		if (self) ua_box(cr, 0, 101, top + 139, 186, "Current password", true);
		ua_box(cr, 1, 101, top + 163, 186, "New password", true);
		ua_box(cr, 2, 101, top + 187, 186, "Confirm new password", true);
		ui_text(cr, ui_font, "If your password contains capital letters, they must be typed the same way every time you log on.", 101, top + 209, G.w - 140, 0, 0, 0, 0, 1, false);
		ua_link(cr, "How to create a strong password", 101, top + 225, false);
		ua_box(cr, 3, 101, top + 255, 186, "Type a password hint", false);
		ui_text(cr, ui_font, "The password hint will be visible to everyone who uses this computer.", 101, top + 278, G.w - 140, 0, 0, 0, 0, 1, false);
		ua_link(cr, "What is a password hint?", 101, top + 293, false);
		ua_buttons(cr, top + 340, "Change password", 124, ua_f[1][0] && !strcmp(ua_f[1], ua_f[2]));
		break;
	case UA_RMPW:
		ua_title(cr, self ? "Remove your password" : (snprintf(t, sizeof t, "Remove %s's password", full), t), top + 22);
		ua_summary(cr, who, 103, top + 64);
		ui_text(cr, ui_font, "Are you sure you want to remove the password? Without a password anyone who can reach this computer can use the account.", 101, top + 139, G.w - 140, 0, 0, 0, 0, 1, false);
		ua_buttons(cr, top + 190, "Remove Password", 124, true);
		break;
	case UA_PIC: {
		ua_pics_load();
		ua_title(cr, self ? "Choose a new picture for your account" : (snprintf(t, sizeof t, "Choose a new picture for %s's account", full), t), top + 22);
		ua_summary(cr, who, 103, top + 64);
		ui_text(cr, ui_font, "The picture you choose will appear on the Welcome screen and on the Start menu.", 101, top + 137, G.w - 140, 0, 0, 0, 0, 1, false);
		double bx = 101, by = top + 165, bw = 580;
		cairo_set_source_rgb(cr, 0.80, 0.82, 0.85); cairo_set_line_width(cr, 1); cairo_rectangle(cr, bx + 0.5, by + 0.5, bw - 1, 134); cairo_stroke(cr);
		for (int i = 0; i < 12; i++) {
			double x = bx + 14 + (i % 9) * 63, y = by + 12 + (i / 9) * 62;
			struct rect r = { x - 3, y - 3, 54, 54 }; bool hot = inr(r, px, py), sel = ua_pic == i;
			if (sel || hot) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 2, sel ? 1 : 0);
			if (ua_pics[i]) { cairo_set_source_surface(cr, ua_pics[i], x, y); cairo_paint(cr); }
			if (ua_nlinks < 8) { }                                   /* picture hits are handled from their positions */
		}
		ua_link(cr, "Browse for more pictures...", 101, top + 309, false);
		ua_buttons(cr, top + 341, "Change Picture", 110, ua_pic >= 0);
		break; }
	case UA_NAME:
		ua_title(cr, self ? "Type a new account name" : (snprintf(t, sizeof t, "Type a new account name for %s's account", full), t), top + 22);
		ua_summary(cr, who, 103, top + 64);
		ua_box(cr, 0, 101, top + 141, 186, "New account name", false);
		ui_text(cr, ui_font, "This name will appear on the Welcome screen and on the Start menu.", 101, top + 165, G.w - 140, 0, 0, 0, 0, 1, false);
		ua_buttons(cr, top + 213, "Change Name", 106, ua_f[0][0] != 0);
		break;
	case UA_TYPE: case UA_NEW: {
		bool create = UA_PAGE == UA_NEW;
		double y = top + 152;
		if (create) {
			ua_title(cr, "Name the account and choose an account type", top + 22);
			ua_box(cr, 0, 101, top + 64, 186, "New account name", false);
			ui_text(cr, ui_font, "This name will appear on the Welcome screen and on the Start menu.", 101, top + 88, G.w - 140, 0, 0, 0, 0, 1, false);
			y = top + 120;
		} else {
			ua_title(cr, self ? "Select your new account type" : (snprintf(t, sizeof t, "Choose a new account type for %s", full), t), top + 22);
			ua_summary(cr, who, 103, top + 64);
		}
		int admins = 0; ua_accounts(); for (int i = 0; i < ua_nacc; i++) if (ua_acc[i].admin) admins++;
		bool last_admin = !create && admin && admins <= 1;
		if (last_admin) {
			ui_text(cr, ui_font, "You must assign another user on this computer to have an administrator account before you can change this", 101, y, G.w - 140, 0, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, "user's account type. This ensures that there is always at least one user with a computer administrator account", 101, y + 15, G.w - 140, 0, 0, 0, 0, 1, false);
			ui_text(cr, ui_font, "on this computer.", 101, y + 30, G.w - 140, 0, 0, 0, 0, 1, false);
			y += 52;
		}
		static const char *sd[2] = { "Standard account users can use most software and change system settings that do not affect other users", "or the security of the computer." };
		static const char *ad[3] = { "Administrators have complete access to the computer and can make any desired changes. To help make", "the computer more secure, administrators are asked to provide their password or confirmation before", "making changes that affect other users." };
		ua_radio_row(cr, 0, y, "Standard user", sd, 2, !last_admin);
		ua_radio_row(cr, 1, y + 54, "Administrator", ad, 3, true);
		ui_text(cr, ui_font, "We recommend that you protect every account with a strong password.", 117, y + 131, G.w - 230, 0, 0, 0, 0, 1, false);
		ua_link(cr, "Why is a standard account recommended?", 101, y + 160, false);
		bool changed = create ? ua_f[0][0] != 0 : (ua_radio == 1) != admin;
		ua_buttons(cr, y + 193, create ? "Create Account" : "Change Account Type", create ? 110 : 147, changed);
		break; }
	case UA_MANAGE: {
		ua_title(cr, "Choose the account you would like to change", top + 22);
		ua_accounts();
		double bx = 101, by = top + 57, bw = 580, bh = 283;
		cairo_set_source_rgb(cr, 0.80, 0.82, 0.85); cairo_set_line_width(cr, 1); cairo_rectangle(cr, bx + 0.5, by + 0.5, bw - 1, bh - 1); cairo_stroke(cr);
		for (int i = 0; i <= ua_nacc; i++) {                         /* every account, then Guest (always off here) */
			double x = bx + 10 + (i % 2) * 290, y = by + 11 + (i / 2) * 86;
			struct rect r = { x, y, 248, 76 };
			if (inr(r, px, py) && i < ua_nacc) ui_glass_hover(cr, r.x, r.y, r.w, r.h, 3, 0);
			if (i < ua_nacc) {
				ua_frame(cr, ua_user_pic(ua_acc[i].login), x + 17, y + 14, 48);
				ui_text(cr, "Segoe UI 11", ua_acc[i].full, x + 87, y + 16, 160, 0, 0, 0, 0, 1, false);
				ui_text(cr, ui_font, ua_acc[i].admin ? "Administrator" : "Standard user", x + 87, y + 35, 160, 0, 0, 0, 0, 1, false);
				ui_text(cr, ui_font, "Password protected", x + 87, y + 50, 160, 0, 0, 0, 0, 1, false);
			} else {
				char p[700]; snprintf(p, sizeof p, "%s/usertiles/guest.bmp", ui_assets_dir());
				static cairo_surface_t *gp; if (!gp) gp = ua_load_pic(p, 48);
				ua_frame(cr, gp, x + 17, y + 14, 48);
				ui_text(cr, "Segoe UI 11", "Guest", x + 87, y + 23, 160, 0, 0, 0, 0, 1, false);
				ui_text(cr, ui_font, "Guest account is off", x + 87, y + 42, 160, 0, 0, 0, 0, 1, false);
			}
		}
		ua_link(cr, "Create a new account", 101, top + 352, false);
		ua_link(cr, "What is a user account?", 101, top + 374, false);
		ui_text(cr, ui_font, "Additional things you can do", 101, top + 412, 300, 0, 0, 0, 0, 1, false);
		ua_link(cr, "Set up Parental Controls", 123, top + 436, true);
		ua_link(cr, "Go to the main User Accounts page", 101, top + 459, false);
		break; }
	case UA_OTHER: {                                                 /* "Make changes to X's account" */
		snprintf(t, sizeof t, "Make changes to %s's account", full); ua_title(cr, t, top + 22);
		static const char *lk[6] = { "Change the account name", "Change the password", "Remove the password", "Change the picture", "Change the account type", "Delete the account" };
		for (int i = 0; i < 6; i++) ua_link(cr, lk[i], 123, top + 61 + i * 22 + (i == 5 ? 10 : 0), false);
		ua_link(cr, "Manage another account", 123, top + 205, true);
		ua_summary(cr, who, G.w - 260, top + 64);
		break; }
	case UA_DELETE:
		snprintf(t, sizeof t, "Do you want to keep %s's files?", full); ua_title(cr, t, top + 22);
		ua_summary(cr, who, 103, top + 64);
		ui_text(cr, ui_font, "Before you delete an account, Windows can keep its home folder. Deleting the files removes it for good.", 101, top + 139, G.w - 140, 0, 0, 0, 0, 1, false);
		{ static const char *bn[3] = { "Delete Files", "Keep Files", "Cancel" };
		  cairo_set_source_rgb(cr, 0.85, 0.86, 0.88); cairo_rectangle(cr, 0, top + 178, G.w, 1); cairo_fill(cr);
		  for (int k = 0; k < 3; k++) { struct rect r = { G.w - 104 - 74 - (2 - k) * 92, top + 190, 84, 21 }; bool hot = inr(r, px, py) && !ua_job;
			if (k < 2) ua_btn_r[k] = r; else ua_btn_r[1] = r;
			ui_button_frame(cr, r.x, r.y, r.w, 21, ui_button_state(!ua_job, hot, hot && mouse_down, false)); ui_text(cr, ui_font, bn[k], r.x, r.y + 3, r.w, 1, 0, 0, 0, 1, false);
			if (k == 0) ua_links[0] = r; else if (k == 1) ua_links[1] = r; }
		  ua_nlinks = 2; }
		if (ua_msg[0]) ui_text(cr, ui_font, ua_msg, 101, top + 220, G.w - 200, 0, 0.7, 0, 0, 1, false);
		break;
	case UA_UAC:
		ua_title(cr, "Turn on User Account Control (UAC) to make your computer more secure", top + 22);
		ui_text(cr, ui_font, "User Account Control (UAC) can help prevent unauthorized changes to your computer.  We recommend that", 101, top + 51, G.w - 140, 0, 0, 0, 0, 1, false);
		ui_text(cr, ui_font, "you leave UAC turned on to help protect your computer.", 101, top + 66, G.w - 140, 0, 0, 0, 0, 1, false);
		ui_checkbox(cr, 104, top + 97, ua_uac_on, true, false, false);
		ui_text(cr, ui_font, "Use User Account Control (UAC) to help protect your computer", 117, top + 94, G.w - 160, 0, 0, 0, 0, 1, false);
		ua_buttons(cr, top + 137, "OK", 74, ua_uac_on == ua_uac_rule());
		break;
	}
	draw_top(cr);
}

static const char *ua_crumb(void) {
	static const char *n[11] = { "User Accounts", "Change Your Password", "Remove Your Password", "Change Your Picture", "Change Your Name", "Change Your Account Type", "Manage Accounts", "Change an Account", "Create New Account", "Turn User Account Control On or Off", "Delete Account" };
	return n[UA_PAGE];
}
static void ua_go(int page) {
	if (ua_sp < 7) ua_stack[++ua_sp] = page;
	memset(ua_f, 0, sizeof ua_f); ua_focus = -1; ua_msg[0] = 0; ua_pic = -1;
	bool admin = false; char full[96]; ua_display(ua_login(), full, sizeof full, &admin);
	ua_radio = admin ? 1 : 0;
	if (page == UA_NEW) ua_radio = 0;
	if (page == UA_UAC) ua_uac_on = !ua_uac_rule();
	if (page == UA_PW || page == UA_NAME || page == UA_NEW) ua_focus = page == UA_PW && !ua_self() ? 1 : 0;
}
static bool ua_back(void) { if (ua_sp <= 0) return false; ua_sp--; if (UA_PAGE == UA_MAIN || UA_PAGE == UA_MANAGE) { if (UA_PAGE == UA_MAIN) ua_user[0] = 0; } ua_msg[0] = 0; ua_focus = -1; return true; }

/* ---- the root commands, with what they need on their standard input (passwords never go on a command line) ---- */
static void ua_run(int kind, const char *script, const char *input) {
	if (ua_job) return;
	int fds[2]; if (pipe(fds) < 0) return;
	pid_t p = fork();
	if (p == 0) { dup2(fds[0], 0); close(fds[0]); close(fds[1]); setsid(); execlp("pkexec", "pkexec", "/bin/sh", "-c", script, (char *)NULL); _exit(127); }
	close(fds[0]);
	if (input) { ssize_t w = write(fds[1], input, strlen(input)); (void)w; }
	close(fds[1]);
	ua_job = p; ua_job_kind = kind; ua_msg[0] = 0;
}
static bool ua_safe(const char *s) { for (; *s; s++) if (*s == '\'' || *s == '\\' || *s == '\n' || *s == ':' || *s == '"') return false; return true; }
static void ua_job_done(int st) {
	if (st == 126 || st == 127) { snprintf(ua_msg, sizeof ua_msg, "The change was cancelled."); return; }
	if (st) { snprintf(ua_msg, sizeof ua_msg, "The change could not be made (error %d).", st); return; }
	if (ua_job_kind == UA_PIC) ua_pic_changed();
	if (ua_job_kind == UA_NEW || ua_job_kind == UA_DELETE) { ua_user[0] = 0; ua_sp = 0; ua_go(UA_MANAGE); return; }
	ua_back();
}
static void ua_save_picture(int i, const char *file) {            /* to ~/.face; another account's goes through root */
	char src[1024];
	if (file) snprintf(src, sizeof src, "%s", file); else snprintf(src, sizeof src, "%s/usertiles/%s.bmp", ui_assets_dir(), ua_pic_file[i]);
	GdkPixbuf *pb = NULL, *full = gdk_pixbuf_new_from_file(src, NULL);
	if (full) {                                                    /* the middle of a photo, not the whole of it squeezed into a square; upright as the camera held it */
		GdkPixbuf *up = gdk_pixbuf_apply_embedded_orientation(full); g_object_unref(full);
		int w = gdk_pixbuf_get_width(up), h = gdk_pixbuf_get_height(up), m = w < h ? w : h;
		GdkPixbuf *sq = gdk_pixbuf_new_subpixbuf(up, (w - m) / 2, (h - m) / 2, m, m);
		pb = gdk_pixbuf_scale_simple(sq, 128, 128, GDK_INTERP_HYPER); g_object_unref(sq); g_object_unref(up);
	}
	if (!pb) { snprintf(ua_msg, sizeof ua_msg, "That picture could not be read."); return; }
	char tmp[600]; snprintf(tmp, sizeof tmp, "%s/wayhorn-face-%d.png", g_get_tmp_dir(), (int)getpid());
	gdk_pixbuf_save(pb, tmp, "png", NULL, NULL); g_object_unref(pb);
	if (ua_self()) {
		char dst[600]; snprintf(dst, sizeof dst, "%s/.face", g_get_home_dir());
		char sc[3600]; snprintf(sc, sizeof sc, "cp '%s' '%s' && cp '%s' '%s.icon'", tmp, dst, tmp, dst);
		if (system(sc) != 0) { snprintf(ua_msg, sizeof ua_msg, "The picture could not be saved."); return; }
		snprintf(sc, sizeof sc, "F=/var/lib/wayhorn/faces; [ -d $F ] && t=$(mktemp $F/.XXXXXX) && cat '%s' > \"$t\" && chmod 644 \"$t\" && { mv -fT \"$t\" $F/'%s' || rm -f \"$t\"; }", tmp, g_get_user_name());
		if (system(sc) != 0) { }                                   /* the logon screen's copy; each log on renews it too */
		unlink(tmp); ua_pic_changed(); ua_back();
		return;
	}
	struct passwd *pw = getpwnam(ua_login()); if (!pw) return;
	char sc[3600]; snprintf(sc, sizeof sc, "install -m 644 -o '%s' '%s' '%s/.face'; F=/var/lib/wayhorn/faces; if [ -d $F ]; then rm -f $F/'%s'; install -m 644 -o '%s' '%s' $F/'%s'; fi; rm -f '%s'", pw->pw_name, tmp, pw->pw_dir, pw->pw_name, pw->pw_name, tmp, pw->pw_name, tmp);
	ua_run(UA_PIC, sc, NULL);
}
static void ua_ok(void) {
	const char *who = ua_login(); char sc[1200], in[400];
	if (!ua_safe(who)) return;
	switch (UA_PAGE) {
	case UA_PW:
		if (strcmp(ua_f[1], ua_f[2])) { snprintf(ua_msg, sizeof ua_msg, "The passwords you typed do not match."); return; }
		if (!ua_safe(ua_f[1])) { snprintf(ua_msg, sizeof ua_msg, "The password cannot contain ' \\ \" or :"); return; }
		snprintf(in, sizeof in, "%s:%s\n", who, ua_f[1]);
		ua_run(UA_PW, "chpasswd", in);
		{ char hp[600]; snprintf(hp, sizeof hp, "%s/.config/wayhorn/password-hint", g_get_home_dir()); if (ua_self()) { FILE *f = fopen(hp, "w"); if (f) { fputs(ua_f[3], f); fclose(f); } } }
		break;
	case UA_RMPW: snprintf(sc, sizeof sc, "passwd -d '%s'", who); ua_run(UA_RMPW, sc, NULL); break;
	case UA_PIC: if (ua_pic >= 0) ua_save_picture(ua_pic, NULL); break;
	case UA_NAME:
		if (!ua_safe(ua_f[0])) { snprintf(ua_msg, sizeof ua_msg, "The name cannot contain ' \\ \" or :"); return; }
		snprintf(sc, sizeof sc, "usermod -c '%s' '%s' 2>/dev/null || chfn -f '%s' '%s'", ua_f[0], who, ua_f[0], who); ua_run(UA_NAME, sc, NULL); break;
	case UA_TYPE: snprintf(sc, sizeof sc, "gpasswd -%c '%s' %s", ua_radio ? 'a' : 'd', who, ua_admin_group()); ua_run(UA_TYPE, sc, NULL); break;
	case UA_NEW: {
		char login[64] = ""; size_t k = 0;                         /* the login name: the display name in lower case, letters and digits */
		for (const char *c = ua_f[0]; *c && k < 31; c++) if ((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9')) login[k++] = *c; else if (*c >= 'A' && *c <= 'Z') login[k++] = (char)(*c + 32);
		login[k] = 0;
		if (!login[0] || (login[0] >= '0' && login[0] <= '9') || !ua_safe(ua_f[0])) { snprintf(ua_msg, sizeof ua_msg, "Type a name that starts with a letter."); return; }
		snprintf(sc, sizeof sc, "useradd -m -c '%s' %s '%s'", ua_f[0], ua_radio ? (strcmp(ua_admin_group(), "wheel") ? "-G sudo" : "-G wheel") : "", login);
		ua_run(UA_NEW, sc, NULL); break; }
	case UA_UAC:
		if (ua_uac_on) snprintf(sc, sizeof sc, "rm -f /etc/polkit-1/rules.d/49-wayhorn-uac-off.rules");
		else snprintf(sc, sizeof sc, "mkdir -p /etc/polkit-1/rules.d && printf '%%s\\n' '/* Wayhorn: User Account Control is off (User Accounts > Turn User Account Control on or off) */' 'polkit.addRule(function(action, subject) { if (subject.isInGroup(\"%s\") && subject.local && subject.active) return polkit.Result.YES; });' > /etc/polkit-1/rules.d/49-wayhorn-uac-off.rules", ua_admin_group());
		ua_run(UA_UAC, sc, NULL); break;
	}
}
static bool ua_click(void) {
	if (!(list_mode && list_kind == 1)) return false;
	if (UA_PAGE == UA_MAIN) {                                        /* the six links of the main page */
		static const double ly[7] = { 61, 83, 105, 127, 150, 202, 224 }; static const int to[7] = { UA_PW, UA_RMPW, UA_PIC, UA_NAME, UA_TYPE, UA_MANAGE, UA_UAC };
		for (int i = 0; i < 7; i++) if (inr((struct rect){ 245, TOP_H + ly[i], 270, 17 }, px, py)) { ua_user[0] = 0; ua_go(to[i]); return true; }
		return false;
	}
	if (ua_job) return true;
	for (int i = 0; i < 5; i++) if (ua_boxes[i].w > 0 && inr(ua_boxes[i], px, py)) { ua_focus = i; return true; }
	if (UA_PAGE == UA_DELETE) {
		struct passwd *pw = getpwnam(ua_login()); char sc[400];
		if (inr(ua_links[0], px, py) && pw) { snprintf(sc, sizeof sc, "userdel -r '%s'", pw->pw_name); ua_run(UA_DELETE, sc, NULL); }
		else if (inr(ua_links[1], px, py) && pw) { snprintf(sc, sizeof sc, "userdel '%s'", pw->pw_name); ua_run(UA_DELETE, sc, NULL); }
		else if (inr(ua_btn_r[1], px, py)) ua_back();
		return true;
	}
	if (UA_PAGE != UA_OTHER && UA_PAGE != UA_MANAGE) {
		if (inr(ua_btn_r[1], px, py)) { ua_back(); return true; }
		if (inr(ua_btn_r[0], px, py)) { ua_ok(); return true; }
	}
	if (UA_PAGE == UA_PIC) {
		for (int i = 0; i < 12; i++) { double x = 101 + 14 + (i % 9) * 63, y = TOP_H + 165 + 12 + (i / 9) * 62; if (inr((struct rect){ x - 3, y - 3, 54, 54 }, px, py)) { ua_pic = i; return true; } }
		if (ua_nlinks && inr(ua_links[0], px, py)) {                 /* Browse for more pictures... */
			FILE *z = popen("wayhorn-dialog --file-selection --title='Open' --file-filter='Pictures | *.png *.jpg *.jpeg *.bmp *.gif' 2>/dev/null", "r");
			char f[1024] = ""; if (z) { if (!fgets(f, sizeof f, z)) f[0] = 0; pclose(z); }
			f[strcspn(f, "\n")] = 0; if (f[0]) ua_save_picture(-1, f);
		}
		return true;
	}
	if (UA_PAGE == UA_TYPE || UA_PAGE == UA_NEW) {
		double y = UA_PAGE == UA_NEW ? TOP_H + 120 : TOP_H + 152;
		if (UA_PAGE == UA_TYPE) { bool admin; char full[96]; ua_display(ua_login(), full, sizeof full, &admin); int admins = 0; ua_accounts(); for (int i = 0; i < ua_nacc; i++) if (ua_acc[i].admin) admins++; if (admin && admins <= 1) { y += 52; if (inr((struct rect){ 99, y + 54, 300, 18 }, px, py)) ua_radio = 1; return true; } }
		if (inr((struct rect){ 99, y, 300, 18 }, px, py)) ua_radio = 0;
		else if (inr((struct rect){ 99, y + 54, 300, 18 }, px, py)) ua_radio = 1;
		return true;
	}
	if (UA_PAGE == UA_UAC) { if (inr((struct rect){ 100, TOP_H + 92, 420, 18 }, px, py)) ua_uac_on = !ua_uac_on; return true; }
	if (UA_PAGE == UA_MANAGE) {
		for (int i = 0; i < ua_nacc; i++) { double x = 101 + 10 + (i % 2) * 290, y = TOP_H + 57 + 11 + (i / 2) * 86; if (inr((struct rect){ x, y, 248, 76 }, px, py)) { snprintf(ua_user, sizeof ua_user, "%s", ua_acc[i].login); ua_go(UA_OTHER); return true; } }
		if (inr(ua_links[0], px, py)) { ua_user[0] = 0; ua_go(UA_NEW); }
		else if (inr(ua_links[2], px, py)) wc_activate("wayhorn-explorer --users");
		else if (inr(ua_links[3], px, py)) { ua_sp = 0; ua_user[0] = 0; }
		return true;
	}
	if (UA_PAGE == UA_OTHER) {
		static const int to[6] = { UA_NAME, UA_PW, UA_RMPW, UA_PIC, UA_TYPE, UA_DELETE };
		for (int i = 0; i < 6 && i < ua_nlinks; i++) if (inr(ua_links[i], px, py)) { if (to[i] == UA_DELETE && !strcmp(ua_login(), ua_me())) { snprintf(ua_msg, sizeof ua_msg, "You cannot delete the account you are using."); return true; } ua_go(to[i]); return true; }
		if (ua_nlinks > 6 && inr(ua_links[6], px, py)) ua_back();
		return true;
	}
	return true;
}
static bool ua_key(xkb_keysym_t sym, uint32_t key) {
	if (!(list_mode && list_kind == 1) || UA_PAGE == UA_MAIN) return false;
	if (sym == XKB_KEY_Escape) { ua_back(); return true; }
	if (sym == XKB_KEY_Return) { ua_ok(); return true; }
	if (ua_focus < 0) return false;
	if (sym == XKB_KEY_Tab) { for (int k = 1; k <= 5; k++) { int n = (ua_focus + k) % 5; if (ua_boxes[n].w > 0) { ua_focus = n; break; } } return true; }
	char *t = ua_f[ua_focus]; size_t l = strlen(t);
	if (sym == XKB_KEY_BackSpace) { while (l && (t[l - 1] & 0xC0) == 0x80) l--; if (l) t[--l] = 0; return true; }
	char u[8] = ""; xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
	if (u[0] && (unsigned char)u[0] >= 0x20 && u[0] != 0x7f && l + strlen(u) < sizeof ua_f[0] - 1) strcat(t, u);
	return true;
}
static void ua_tick(void) {
	if (!ua_job) return;
	int st; if (waitpid(ua_job, &st, WNOHANG) != ua_job) return;
	ua_job = 0;
	ua_job_done(WIFEXITED(st) ? WEXITSTATUS(st) : 1);
	list_pending = true;                                             /* the summary on the main page reads the account again */
}
static int ua_page_now(void) { return UA_PAGE; }
static const char *ua_crumb_now(void) { return ua_crumb(); }
static bool ua_can_back(void) { return list_mode && list_kind == 1 && ua_sp > 0; }
static bool ua_go_back(void) { if (!ua_can_back()) return false; return ua_back(); }
