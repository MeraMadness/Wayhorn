/* wayhorn-greeter: the Vista logon screen for greetd. Run it inside the compositor
 * in greeter mode (wayhorn-compositor --greeter -s wayhorn-greeter). It lists the
 * login-capable users as tiles, asks for the password, and talks to greetd over
 * $GREETD_SOCK (length-prefixed JSON): create_session -> auth_message ->
 * post_auth_message_response -> start_session. When the session is started the
 * greeter exits and greetd launches it. */
#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pwd.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "logon.h"
#include "overlay.h"
#include "ui.h"

/* ---------- users ---------- */

struct user { char name[64], display[64]; };
static struct user users[8];
static int n_users, sel_user = -1;

static void load_users(void) {
	setpwent();
	struct passwd *p;
	while ((p = getpwent()) && n_users < 8) {
		if (p->pw_uid < 1000 || p->pw_uid >= 60000) continue;
		if (!p->pw_shell || strstr(p->pw_shell, "nologin") || strstr(p->pw_shell, "/false")) continue;
		struct user *u = &users[n_users++];
		snprintf(u->name, sizeof u->name, "%s", p->pw_name);
		const char *gecos = p->pw_gecos && *p->pw_gecos ? p->pw_gecos : p->pw_name;
		snprintf(u->display, sizeof u->display, "%.63s", gecos);
		u->display[strcspn(u->display, ",")] = 0;
		if (!strcmp(u->display, u->name) && u->display[0]) u->display[0] = toupper((unsigned char)u->display[0]);
	}
	endpwent();
	if (n_users == 1 && !getenv("WAYHORN_GREETER_PICK")) sel_user = 0; /* PICK=1: always show the list */
}

/* ---------- greetd IPC ---------- */

static int gfd = -1;

static bool greetd_connect(void) {
	const char *path = getenv("GREETD_SOCK");
	if (!path) return false;
	gfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	if (gfd < 0 || connect(gfd, (struct sockaddr *)&a, sizeof a) < 0) { if (gfd >= 0) close(gfd); gfd = -1; return false; }
	return true;
}

static bool read_full(void *buf, size_t n) {
	char *p = buf;
	while (n) {
		ssize_t r = read(gfd, p, n);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return false;
		p += r; n -= r;
	}
	return true;
}

static bool greetd_send(const char *json) {
	uint32_t len = (uint32_t)strlen(json);
	if (write(gfd, &len, 4) != 4) return false;
	size_t off = 0;
	while (off < len) {
		ssize_t w = write(gfd, json + off, len - off);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) return false;
		off += w;
	}
	return true;
}

static char *greetd_recv(void) {
	uint32_t len;
	if (!read_full(&len, 4) || len > (1u << 20)) return NULL;
	char *buf = malloc(len + 1);
	if (!buf || !read_full(buf, len)) { free(buf); return NULL; }
	buf[len] = 0;
	return buf;
}

static void json_escape(const char *s, char *out, size_t n) {
	size_t j = 0;
	for (; *s && j + 7 < n; s++) {
		unsigned char c = *s;
		if (c == '"' || c == '\\') { out[j++] = '\\'; out[j++] = c; }
		else if (c == '\n') { out[j++] = '\\'; out[j++] = 'n'; }
		else if (c < 0x20) j += snprintf(out + j, n - j, "\\u%04x", c);
		else out[j++] = c;
	}
	out[j] = 0;
}

/* value of a top-level string field: "key":"value" (handles the common escapes) */
static bool json_get(const char *json, const char *key, char *out, size_t n) {
	char pat[80];
	snprintf(pat, sizeof pat, "\"%s\"", key);
	const char *p = strstr(json, pat);
	if (!p) return false;
	p += strlen(pat);
	while (*p == ' ' || *p == ':') p++;
	if (*p != '"') return false;
	p++;
	size_t j = 0;
	while (*p && *p != '"' && j + 1 < n) {
		if (*p == '\\' && p[1]) {
			p++;
			out[j++] = *p == 'n' ? '\n' : *p == 't' ? '\t' : *p;
			p++;
		} else out[j++] = *p++;
	}
	out[j] = 0;
	return true;
}

static char session_cmd[1024];

static void default_session_cmd(void) {
	const char *e = getenv("WAYHORN_SESSION_CMD");
	if (e) { snprintf(session_cmd, sizeof session_cmd, "%s", e); return; }
	char self[512];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	if (n <= 0) { snprintf(session_cmd, sizeof session_cmd, "wayhorn-session"); return; }
	self[n] = 0;
	char *slash = strrchr(self, '/');
	if (slash) *slash = 0;
	/* installed: <prefix>/bin/wayhorn-session; from the build tree: ../tools/wayhorn-session.sh */
	char try1[640];
	snprintf(try1, sizeof try1, "%s/wayhorn-session", self);
	if (access(try1, X_OK) == 0) snprintf(session_cmd, sizeof session_cmd, "%s", try1);
	else snprintf(session_cmd, sizeof session_cmd, "%s/../tools/wayhorn-session.sh", self);
}

/* returns true when the session was started; otherwise err explains why */
static bool greetd_login(const char *user, const char *password, char *err, size_t errn) {
	if (gfd < 0 && !greetd_connect()) {
		snprintf(err, errn, "Cannot reach the login service.");
		return false;
	}
	char eu[160], ep[400], req[1024];
	json_escape(user, eu, sizeof eu);
	snprintf(req, sizeof req, "{\"type\":\"create_session\",\"username\":\"%s\"}", eu);
	if (!greetd_send(req)) { snprintf(err, errn, "The login service stopped responding."); return false; }

	bool answered = false;
	for (int round = 0; round < 8; round++) {
		char *resp = greetd_recv();
		if (!resp) { snprintf(err, errn, "The login service stopped responding."); close(gfd); gfd = -1; return false; }
		char type[32] = "", mtype[32] = "", msg[256] = "";
		json_get(resp, "type", type, sizeof type);
		if (!strcmp(type, "success")) {
			free(resp);
			{ /* authenticated (or no auth needed): start the session */
				char cmd[1500], ec[1100];
				json_escape(session_cmd, ec, sizeof ec);
				snprintf(cmd, sizeof cmd,
					"{\"type\":\"start_session\",\"cmd\":[\"%s\"],\"env\":[\"XDG_SESSION_TYPE=wayland\","
					"\"XDG_SESSION_DESKTOP=wayhorn\",\"XDG_CURRENT_DESKTOP=Wayhorn\"]}", ec);
				if (!greetd_send(cmd)) { snprintf(err, errn, "The login service stopped responding."); return false; }
				char *r2 = greetd_recv();
				bool ok = r2 && strstr(r2, "\"success\"");
				if (!ok) snprintf(err, errn, "Could not start the session.");
				free(r2);
				return ok;
			}
		}
		if (!strcmp(type, "error")) {
			char et[32] = "";
			json_get(resp, "error_type", et, sizeof et);
			free(resp);
			greetd_send("{\"type\":\"cancel_session\"}");
			char *r2 = greetd_recv(); /* greetd answers the cancel */
			free(r2);
			snprintf(err, errn, !strcmp(et, "auth_error") ? "The password is incorrect. Try again." :
				"Could not log on. Try again.");
			return false;
		}
		if (!strcmp(type, "auth_message")) {
			json_get(resp, "auth_message_type", mtype, sizeof mtype);
			json_get(resp, "auth_message", msg, sizeof msg);
			free(resp);
			if (!strcmp(mtype, "secret") || !strcmp(mtype, "visible")) {
				if (answered) { /* a second prompt (e.g. one-time code): not supported yet */
					greetd_send("{\"type\":\"cancel_session\"}");
					free(greetd_recv());
					snprintf(err, errn, "Additional authentication is required, which is not supported yet.");
					return false;
				}
				json_escape(password, ep, sizeof ep);
				snprintf(req, sizeof req, "{\"type\":\"post_auth_message_response\",\"response\":\"%s\"}", ep);
				answered = true;
			} else { /* info / error text: acknowledge with an empty response */
				snprintf(req, sizeof req, "{\"type\":\"post_auth_message_response\"}");
			}
			if (!greetd_send(req)) { snprintf(err, errn, "The login service stopped responding."); return false; }
			continue;
		}
		free(resp);
		snprintf(err, errn, "Unexpected answer from the login service.");
		return false;
	}
	snprintf(err, errn, "Could not log on. Try again.");
	return false;
}

/* ---------- UI state ---------- */

static char pw[160];
static char message[200];
static bool busy;
static bool power_menu;
static double px = -1, py = -1;
static char hostname[64];

enum hk { H_NONE, H_TILE, H_BUTTON, H_BACK, H_POWER, H_RESTART, H_SHUTDOWN };
struct hit { enum hk k; int idx; double x, y, w, h; };
static struct hit hits[16];
static int n_hits;
static struct hit hover;

static void add_hit(enum hk k, int idx, double x, double y, double w, double h) {
	if (n_hits < 16) hits[n_hits++] = (struct hit){ k, idx, x, y, w, h };
}

static bool in_rect(const struct hit *h, double x, double y) {
	return x >= h->x && x < h->x + h->w && y >= h->y && y < h->y + h->h;
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

static void draw_power(cairo_t *cr, int w, int h) {
	double bx = w - 76, by = h - 62;
	add_hit(H_POWER, 0, bx, by, 46, 28);
	bool hv = hover.k == H_POWER;
	/* authui.dll's own buttons: the red power button and the small arrow button next to it */
	cairo_surface_t *pw = logon_art(power_menu ? "pw_p" : hv ? "pw_h" : "pw_n"), *gl = logon_art("pw_glyph");
	cairo_surface_t *fl = logon_art(power_menu ? "fly_p" : hv ? "fly_h" : "fly_n"), *ar = logon_art("fly_arrow");
	if (pw) { cairo_set_source_surface(cr, pw, bx, by); cairo_paint(cr); }
	if (gl) { cairo_set_source_surface(cr, gl, bx - 1.5, by + 2); cairo_paint(cr); }
	if (fl) { cairo_set_source_surface(cr, fl, bx + 24, by); cairo_paint(cr); }
	if (ar) { cairo_set_source_surface(cr, ar, bx + 24 + 5.5, by + 11); cairo_paint(cr); }

	if (power_menu) {
		static const char *labels[2] = { "Restart", "Shut Down" };
		double mw = 130, mh = 62, mx = w - 76 - mw + 46, my = by - mh - 8;
		rounded(cr, mx, my, mw, mh, 5);
		cairo_set_source_rgba(cr, 0.06, 0.12, 0.19, 0.96);
		cairo_fill_preserve(cr);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.35);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
		for (int i = 0; i < 2; i++) {
			double iy = my + 5 + i * 26;
			enum hk k = i == 0 ? H_RESTART : H_SHUTDOWN;
			add_hit(k, i, mx + 4, iy, mw - 8, 24);
			if (hover.k == k) {
				rounded(cr, mx + 4, iy, mw - 8, 24, 3);
				cairo_set_source_rgba(cr, 0.4, 0.65, 1.0, 0.45);
				cairo_fill(cr);
			}
			ui_text(cr, logon_font_small, labels[i], mx + 14, iy + 3, mw - 24, 0, 1, 1, 1, 1, true);
		}
	}
}

static void draw_greeter(cairo_t *cr, int w, int h, void *user) {
	(void)user;
	n_hits = 0;
	logon_background(cr, w, h);
	double cy = h / 2.0 - 30;

	if (sel_user < 0) { /* pick a user */
		double gap = 44, total = n_users * LOGON_TILE + (n_users - 1) * gap;
		double x0 = (w - total) / 2.0;
		for (int i = 0; i < n_users; i++) {
			double x = x0 + i * (LOGON_TILE + gap), y = cy - 80;
			bool hv = hover.k == H_TILE && hover.idx == i;
			add_hit(H_TILE, i, x, y, LOGON_TILE, LOGON_TILE + 40);
			logon_tile(cr, x, y, LOGON_TILE, hv);
			ui_text(cr, logon_font_mid, users[i].display, x - 30, y + LOGON_TILE + 8, LOGON_TILE + 60, 1, 1, 1, 1, 1, true);
		}
		ui_text(cr, logon_font_small, "Click your user name to log on", 0, cy + 100, w, 1, 0.85, 0.9, 1, 0.85, true);
	} else {
		struct logon_row row = logon_row_at(w / 2.0, cy + 52);
		logon_tile(cr, w / 2.0 - LOGON_TILE / 2.0, cy - 120, LOGON_TILE, false);
		ui_text(cr, logon_font_big, users[sel_user].display, 0, cy + 6, w, 1, 1, 1, 1, 1, true);
		logon_password_row(cr, &row, strlen(pw), busy);
		add_hit(H_BUTTON, 0, row.btn_x, row.btn_y, LOGON_BTN, LOGON_BTN);
		if (*message)
			ui_text(cr, logon_font_small, message, 0, row.field_y + LOGON_FIELD_H + 16, w, 1, 1, 0.80, 0.78, 1, true);
		else if (busy)
			ui_text(cr, logon_font_small, "Welcome", 0, row.field_y + LOGON_FIELD_H + 16, w, 1, 1, 1, 1, 0.9, true);
		if (n_users > 1) {
			add_hit(H_BACK, 0, 24, h - 52, 150, 28);
			ui_text(cr, logon_font_small, "\xe2\x80\xb9  Switch User", 28, h - 48, 150, 0, 1, 1, 1, hover.k == H_BACK ? 1.0 : 0.75, true);
		}
	}
	ui_text(cr, logon_font_small, hostname, 28, h - 28 - (n_users > 1 && sel_user >= 0 ? 28 : 0), 300, 0, 1, 1, 1, 0.55, true);
	draw_power(cr, w, h);

	hover = (struct hit){ H_NONE, 0, 0, 0, 0, 0 };
	for (int i = n_hits - 1; i >= 0; i--)
		if (in_rect(&hits[i], px, py)) { hover = hits[i]; break; }
}

/* ---------- actions + input ---------- */

static void do_login(void) {
	if (sel_user < 0 || busy) return;
	busy = true;
	message[0] = 0;
	overlay_redraw(); /* show the busy state while PAM works */
	char err[200] = "";
	bool ok = greetd_login(users[sel_user].name, pw, err, sizeof err);
	memset(pw, 0, sizeof pw); logon_pw_selected = false;
	busy = false;
	if (ok) { overlay_quit(); return; } /* greetd starts the session once we exit */
	snprintf(message, sizeof message, "%s", err);
	overlay_redraw();
}

static void on_motion(double x, double y, void *u) {
	(void)u;
	px = x; py = y;
	struct hit old = hover;
	overlay_redraw();
	if (old.k != hover.k || old.idx != hover.idx) overlay_redraw();
}

static void on_button(bool down, uint32_t button, double x, double y, void *u) {
	(void)u; (void)x; (void)y;
	if (button != BTN_LEFT || !down) return;
	struct hit h = hover;
	if (power_menu && h.k != H_RESTART && h.k != H_SHUTDOWN) power_menu = false;
	switch (h.k) {
	case H_TILE: sel_user = h.idx; pw[0] = 0; logon_pw_selected = false; message[0] = 0; break;
	case H_BUTTON: do_login(); return;
	case H_BACK: sel_user = -1; pw[0] = 0; logon_pw_selected = false; message[0] = 0; break;
	case H_POWER: power_menu = !power_menu; break;
	case H_RESTART: if (system("loginctl reboot || reboot") != 0) { } return;
	case H_SHUTDOWN: if (system("loginctl poweroff || poweroff") != 0) { } return;
	default: break;
	}
	overlay_redraw();
}

static void on_key(xkb_keysym_t sym, const char *utf8, void *u) {
	(void)u;
	if (busy) return;
	if (sel_user < 0) { /* user list: arrows + Enter */
		if (n_users == 0) return;
		static int cursor;
		if (sym == XKB_KEY_Right) cursor = (cursor + 1) % n_users;
		else if (sym == XKB_KEY_Left) cursor = (cursor + n_users - 1) % n_users;
		else if (sym == XKB_KEY_Return) { sel_user = cursor; pw[0] = 0; message[0] = 0; }
		overlay_redraw();
		return;
	}
	bool ctrl = overlay_mods() & 1;
	bool sel = logon_pw_selected; logon_pw_selected = false;
	if (sym == XKB_KEY_Escape) {
		if (n_users > 1) sel_user = -1;
		pw[0] = 0; message[0] = 0;
	} else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { do_login(); return; }
	else if (ctrl && (sym == XKB_KEY_a || sym == XKB_KEY_A)) logon_pw_selected = pw[0] != 0;          /* select all */
	else if ((ctrl && (sym == XKB_KEY_u || sym == XKB_KEY_U || sym == XKB_KEY_BackSpace)) || (sel && (sym == XKB_KEY_BackSpace || sym == XKB_KEY_Delete)))
		memset(pw, 0, sizeof pw);                                                                      /* Ctrl+U / Ctrl+Backspace / Backspace on a selection: clear */
	else if (sym == XKB_KEY_BackSpace) {
		size_t n = strlen(pw);
		while (n && (pw[n - 1] & 0xC0) == 0x80) n--;
		if (n) pw[n - 1] = 0;
	} else if (!ctrl && utf8[0] && (unsigned char)utf8[0] >= 0x20 && utf8[0] != 0x7f) {
		if (sel) memset(pw, 0, sizeof pw);                                                             /* typing replaces the selection */
		if (strlen(pw) + strlen(utf8) < sizeof pw - 1) strcat(pw, utf8);
		message[0] = 0;
	} else if (sel && sym != XKB_KEY_Left && sym != XKB_KEY_Right && sym != XKB_KEY_Home && sym != XKB_KEY_End) logon_pw_selected = true; /* modifiers etc. keep it */
	overlay_redraw();
}

int main(void) {
	logon_init();
	load_users();
	default_session_cmd();
	if (gethostname(hostname, sizeof hostname) != 0) hostname[0] = 0;
	if (n_users == 0) {
		snprintf(message, sizeof message, "No users can log on.");
	}
	const char *pre = getenv("WAYHORN_GREETER_USER");
	for (int i = 0; pre && i < n_users; i++) if (!strcmp(users[i].name, pre)) sel_user = i;

	static const struct overlay_ops ops = { .draw = draw_greeter, .motion = on_motion, .button = on_button, .key = on_key };
	/* no pid-file toggle surprises: the greeter is the only client in its compositor */
	return overlay_main("greeter", "greeter", 3 /* overlay layer */, &ops, NULL);
}
