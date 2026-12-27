/* wayhorn-greeter: the Vista logon screen for greetd. Run it inside the compositor
 * in greeter mode (wayhorn-compositor --greeter -s wayhorn-greeter). It lists the
 * login-capable users as tiles, asks for the password, and talks to greetd over
 * $GREETD_SOCK (length-prefixed JSON): create_session -> auth_message ->
 * post_auth_message_response -> start_session. When the session is started the
 * greeter exits and greetd launches it. */
#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pthread.h>
#include <pwd.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "logon.h"
#include "logonlh.h"
#include "overlay.h"
#include "ui.h"

/* ---------- users ---------- */

struct user { char name[64], display[64]; cairo_surface_t *pic; };
static struct user users[24];
static int n_users, sel_user = -1;

static int by_name(const void *a, const void *b) { return strcasecmp(((const struct user *)a)->display, ((const struct user *)b)->display); }
static void load_users(void) {
	setpwent();
	struct passwd *p;
	while ((p = getpwent()) && n_users < 24) {
		if (p->pw_uid < 1000 || p->pw_uid >= 60000) continue;
		if (!p->pw_shell || strstr(p->pw_shell, "nologin") || strstr(p->pw_shell, "/false")) continue;
		struct user *u = &users[n_users++];
		snprintf(u->name, sizeof u->name, "%s", p->pw_name);
		const char *gecos = p->pw_gecos && *p->pw_gecos ? p->pw_gecos : p->pw_name;
		snprintf(u->display, sizeof u->display, "%.63s", gecos);
		u->display[strcspn(u->display, ",")] = 0;
		if (!strcmp(u->display, u->name) && u->display[0]) u->display[0] = toupper((unsigned char)u->display[0]);
		u->pic = logon_picture_of(p->pw_name, p->pw_dir ? p->pw_dir : "", p->pw_uid);
	}
	endpwent();
	qsort(users, n_users, sizeof *users, by_name);                 /* Vista lists them by name */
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

/* ---------- which desktop to start ---------- */

/* Wayhorn first, then what the system's session files offer (dwm, Sway, Plasma...). With Wayhorn alone nothing is shown. */
struct session { char id[64], name[64], desktops[96], exec[512]; bool x11; };
static struct session sessions[16];
static int n_sessions, cur_session;

static bool in_path(const char *cmd) {
	char c[300]; snprintf(c, sizeof c, "%.*s", (int)strcspn(cmd, " "), cmd);
	if (!c[0]) return false;
	if (c[0] == '/') return access(c, X_OK) == 0;
	const char *e = getenv("PATH"); char dirs[2048]; snprintf(dirs, sizeof dirs, "%s:/usr/local/bin:/usr/bin:/bin", e ? e : "");
	for (char *sv, *d = strtok_r(dirs, ":", &sv); d; d = strtok_r(NULL, ":", &sv)) { char f[2400]; snprintf(f, sizeof f, "%s/%s", d, c); if (access(f, X_OK) == 0) return true; }
	return false;
}
static void session_file(const char *dir, const char *file, bool x11) {
	char p[700], l[700], try[300] = ""; struct session v = { .x11 = x11 }; bool here = false, hide = false;
	snprintf(p, sizeof p, "%s/%s", dir, file);
	FILE *f = fopen(p, "r"); if (!f) return;
	while (fgets(l, sizeof l, f)) {
		l[strcspn(l, "\r\n")] = 0;
		if (l[0] == '[') { here = !strcmp(l, "[Desktop Entry]"); continue; }
		if (!here) continue;
		if (!strncmp(l, "Name=", 5)) snprintf(v.name, sizeof v.name, "%.63s", l + 5);
		else if (!strncmp(l, "Exec=", 5)) snprintf(v.exec, sizeof v.exec, "%.511s", l + 5);
		else if (!strncmp(l, "TryExec=", 8)) snprintf(try, sizeof try, "%.299s", l + 8);
		else if (!strncmp(l, "DesktopNames=", 13)) snprintf(v.desktops, sizeof v.desktops, "%.95s", l + 13);
		else if (!strcmp(l, "Hidden=true") || !strcmp(l, "NoDisplay=true")) hide = true;
	}
	fclose(f);
	if (hide || !v.name[0] || !v.exec[0] || (try[0] && !in_path(try)) || !strncmp(v.desktops, "Wayhorn", 7)) return;
	for (char *a = v.exec, *b = v.exec; ; a++) { if (*a == '%' && a[1]) { if (a[1] == '%') *b++ = '%'; a++; continue; } *b++ = *a; if (!*a) break; }   /* %u and such mean nothing here */
	for (char *c = v.desktops; *c; c++) if (*c == ';') *c = c[1] ? ':' : 0;
	snprintf(v.id, sizeof v.id, "%.*s", (int)(strlen(file) - 8 > 63 ? 63 : strlen(file) - 8), file);
	for (int i = 0; i < n_sessions; i++) if (!strcmp(sessions[i].id, v.id) && sessions[i].x11 == x11) return;      /* /usr/local's goes before /usr's */
	if (n_sessions < 16) sessions[n_sessions++] = v;
}
static int by_session(const void *a, const void *b) { return strcasecmp(((const struct session *)a)->name, ((const struct session *)b)->name); }
static void load_sessions(void) {
	snprintf(sessions[0].id, sizeof sessions[0].id, "wayhorn"); snprintf(sessions[0].name, sizeof sessions[0].name, "Wayhorn"); snprintf(sessions[0].desktops, sizeof sessions[0].desktops, "Wayhorn");
	snprintf(sessions[0].exec, sizeof sessions[0].exec, "%.511s", session_cmd); n_sessions = 1;
	const char *e = getenv("WAYHORN_SESSION_DIRS"); char roots[1024]; snprintf(roots, sizeof roots, "%s", e ? e : "/usr/local/share:/usr/share:/run/current-system/sw/share");
	bool x = in_path("startx") || e;
	for (char *sv, *r = strtok_r(roots, ":", &sv); r; r = strtok_r(NULL, ":", &sv)) for (int k = 0; k < 2; k++) {
		if (k && !x) continue;                                      /* no startx: an X11 session could not start */
		char d[600]; snprintf(d, sizeof d, "%.500s/%s", r, k ? "xsessions" : "wayland-sessions");
		DIR *o = opendir(d); struct dirent *q; if (!o) continue;
		while ((q = readdir(o))) { size_t n = strlen(q->d_name); if (n > 8 && !strcmp(q->d_name + n - 8, ".desktop")) session_file(d, q->d_name, k); }
		closedir(o);
	}
	qsort(sessions + 1, n_sessions - 1, sizeof *sessions, by_session);
	for (int i = 1; i < n_sessions; i++) for (int j = 1; j < n_sessions; j++) if (i != j && sessions[i].x11 && !sessions[j].x11 && !strcmp(sessions[i].name, sessions[j].name) && strlen(sessions[i].name) < 56) { strcat(sessions[i].name, " (X11)"); break; }
}
/* the last choice of each user, in a file of the greeter's own: "user session" lines */
static const char *last_path(void) { const char *e = getenv("WAYHORN_LAST_SESSIONS"); return e ? e : "/var/lib/wayhorn/faces/.sessions"; }
static FILE *last_open(void) {
	int fd = open(last_path(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC); struct stat st; if (fd < 0) return NULL;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != getuid()) { close(fd); return NULL; }                    /* anybody can write in that folder */
	return fdopen(fd, "r");
}
static void session_of(const char *user) {
	char l[200], u[64], id[72]; cur_session = 0;
	FILE *f = last_open(); if (!f) return;
	while (fgets(l, sizeof l, f)) if (sscanf(l, "%63s %71[^\n]", u, id) == 2 && !strcmp(u, user))
		for (int i = 0; i < n_sessions; i++) { char k[72]; snprintf(k, sizeof k, "%s%.63s", sessions[i].x11 ? "x11:" : "", sessions[i].id); if (!strcmp(k, id)) cur_session = i; }
	fclose(f);
}
static void session_save(const char *user) {
	if (n_sessions < 2) return;
	char keep[24][200], l[200], u[64], t[300]; int n = 0;
	FILE *f = last_open();
	if (f) { while (n < 23 && fgets(l, sizeof l, f)) if (sscanf(l, "%63s", u) == 1 && strcmp(u, user)) strcpy(keep[n++], l); fclose(f); }
	snprintf(t, sizeof t, "%.280s.%d", last_path(), (int)getpid());
	int fd = open(t, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600); if (fd < 0) return;
	f = fdopen(fd, "w");
	for (int i = 0; i < n; i++) fputs(keep[i], f);
	fprintf(f, "%s %s%s\n", user, sessions[cur_session].x11 ? "x11:" : "", sessions[cur_session].id);
	if (fclose(f) || rename(t, last_path())) unlink(t);
}
/* greetd's request: it runs the command through a shell */
static void session_request(char *out, size_t n) {
	const struct session *v = &sessions[cur_session]; char cmd[1700], ec[1900], ed[200], ei[140], en[140];
	if (v->x11) {
		char x[1024]; snprintf(x, sizeof x, "%s", session_cmd); char *sl = strrchr(x, '/'); if (sl) sl[1] = 0; else x[0] = 0;     /* installed beside wayhorn-session */
		snprintf(cmd, sizeof cmd, "%swayhorn-xsession %s", x, v->exec);
	} else snprintf(cmd, sizeof cmd, "%s", v->exec);
	json_escape(cmd, ec, sizeof ec); json_escape(v->desktops[0] ? v->desktops : v->name, ed, sizeof ed); json_escape(v->id, ei, sizeof ei); snprintf(en, sizeof en, "%s", ei);
	snprintf(out, n, "{\"type\":\"start_session\",\"cmd\":[\"%s\"],\"env\":[\"XDG_SESSION_TYPE=%s\",\"XDG_SESSION_DESKTOP=%s\",\"DESKTOP_SESSION=%s\",\"XDG_CURRENT_DESKTOP=%s\"]}",
		ec, v->x11 ? "x11" : "wayland", ei, en, ed);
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
				char cmd[2600]; session_request(cmd, sizeof cmd);
				if (!greetd_send(cmd)) { snprintf(err, errn, "The login service stopped responding."); return false; }
				char *r2 = greetd_recv();
				bool ok = r2 && strstr(r2, "\"success\"");
				if (!ok) snprintf(err, errn, "Could not start the session."); else session_save(user);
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
			snprintf(err, errn, !strcmp(et, "auth_error") ? "The user name or password is incorrect." :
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

/* Vista's logon screen, measured on the real one (authui.dll's layout file has the same numbers): the list of users, one
 * user with the password box, "Welcome" while the password is checked and the session starts, and the message page. */
enum page { P_LIST, P_USER, P_WAIT, P_MESSAGE };
static enum page page;
static char pw[160];
static char message[200];
static bool power_menu, down;
static double px = -1, py = -1;
static int cursor;                                                /* the user the arrows are on */
static int spin;
static int focus;                                                 /* Tab: 0 the password box (or the list), then the buttons */
enum { F_MAIN, F_SWITCH, F_ACCESS, F_SESSION, F_POWER, F_ARROW, F_N };

enum hk { H_NONE, H_TILE, H_GO, H_SWITCH, H_OK, H_ACCESS, H_PW, H_SESSION, H_SPICK };  /* H_PW: idx is a LOGON_P_ part */
struct hot { enum hk k; int idx; };
static struct hot hover;
static bool ses_menu; static int ses_cur;                         /* the list of desktops is open; the line the keyboard is on */
static struct logon_box ok_box;
static int sw, sh;

#define TILE_DX 180                                               /* from one tile to the next */
#define TILE_DY 143
static int per_row(int w) { int n = (w - 100) / TILE_DX; return n < 1 ? 1 : n; }
static void tile_pos(int i, int w, int h, double *x, double *y) {
	int n = per_row(w), rows = (n_users + n - 1) / n, r = i / n, in_row = r == rows - 1 ? n_users - r * n : n;
	*x = floor(w / 2.0) - (in_row - 1) * TILE_DX / 2.0 + (i - r * n) * TILE_DX - 40;
	double top = floor(h / 2.0) + 31 - (rows - 1) * TILE_DY / 2;    /* one row sits where Vista's does, more grow both ways */
	*y = (top < 20 ? 20 : top) + r * TILE_DY;
}
static bool in(double x, double y, double w, double h) { return px >= x && px < x + w && py >= y && py < y + h; }
/* the user's page: alone there is no Switch User and everything sits 14 px lower */
static struct logon_row row_for(int w, int h) { return logon_row_lock(floor(w / 2.0), floor(h / 2.0) + (n_users > 1 ? 93 : 107)); }

static const char *u_name(int i) { return users[i].display; }
static cairo_surface_t *u_pic(int i) { return users[i].pic == logon_art("user") ? NULL : users[i].pic; }   /* NULL: the build's own default */
static struct hot lh_hot_at(void) {                              /* a Longhorn build's logon screen: logonlh.c knows what it drew where */
	struct lh_hot t = lh_at(sw, sh, px, py);
	switch (t.k) {
	case LHH_TILE: return (struct hot){ H_TILE, t.idx };
	case LHH_GO: return (struct hot){ H_GO, 0 };
	case LHH_SWITCH: return (struct hot){ H_SWITCH, 0 };
	case LHH_OK: return (struct hot){ H_OK, 0 };
	case LHH_POWER: return (struct hot){ H_PW, LOGON_P_POWER };
	case LHH_ARROW: return (struct hot){ H_PW, LOGON_P_ARROW };
	case LHH_RESTART: return (struct hot){ H_PW, LOGON_P_RESTART };
	case LHH_SHUTDOWN: return (struct hot){ H_PW, LOGON_P_SHUTDOWN };
	default: return (struct hot){ H_NONE, 0 };
	}
}
static void draw_lh(cairo_t *cr, int w, int h) {
	struct lh_state s = { .n = n_users, .name = u_name, .pic = u_pic, .sel = page == P_LIST ? -1 : sel_user, .cursor = cursor, .chars = strlen(pw),
		.status = page == P_WAIT ? "Welcome" : NULL, .message = page == P_MESSAGE ? message : NULL, .power = true, .menu = power_menu, .down = down };
	enum lh_hit k = hover.k == H_TILE ? LHH_TILE : hover.k == H_GO ? LHH_GO : hover.k == H_OK ? LHH_OK : hover.k != H_PW ? LHH_NONE :
		hover.idx == LOGON_P_POWER ? LHH_POWER : hover.idx == LOGON_P_ARROW ? LHH_ARROW : hover.idx == LOGON_P_RESTART ? LHH_RESTART : LHH_SHUTDOWN;
	s.hot = (struct lh_hot){ k, k == LHH_TILE ? hover.idx : 0 };
	s.focus.k = focus == F_POWER ? LHH_POWER : focus == F_ARROW ? LHH_ARROW : LHH_NONE;
	lh_draw(cr, w, h, &s);
}

/* "Desktop: dwm" at the bottom left, and the list it opens. Vista has nothing like it: it looks like the rest of the page and is there only
 * when the computer has another desktop besides Wayhorn */
static bool ses_shown(void) { return n_sessions > 1 && page == P_USER; }   /* each user has their own last choice */
static void ses_label(char *t, size_t n) { snprintf(t, n, "Desktop: %s", sessions[cur_session].name); }
static struct logon_box ses_box(void) {
	char t[100]; ses_label(t, sizeof t); double w = ceil(ui_text_width(logon_font_9, t)) + 30;
	if (lh_look() == LH_XP) return (struct logon_box){ 25, sh - 36, w, 24 };
	return (struct logon_box){ lh_look() ? 24 : 126, lh_look() ? sh - 52 : sh - 60, w, 24 };
}
static struct logon_box ses_list(void) {
	double w = 130; for (int i = 0; i < n_sessions; i++) w = fmax(w, ceil(ui_text_width(logon_font_9, sessions[i].name)) + 44);
	struct logon_box b = ses_box(); double h = n_sessions * 22 + 6; return (struct logon_box){ b.x, b.y - h - 2, w, h };
}
static struct hot ses_at(void) {
	if (!ses_shown()) return (struct hot){ H_NONE, 0 };
	if (ses_menu) {
		struct logon_box m = ses_list(); int i = (int)floor((py - m.y - 3) / 22);
		if (in(m.x, m.y, m.w, m.h) && i >= 0 && i < n_sessions) return (struct hot){ H_SPICK, i };
	}
	struct logon_box b = ses_box(); return in(b.x, b.y, b.w, b.h) ? (struct hot){ H_SESSION, 0 } : (struct hot){ H_NONE, 0 };
}
static void rect(cairo_t *cr, double x, double y, double w, double h, double r, double g, double b, double a) { cairo_set_source_rgba(cr, r, g, b, a); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); }
static void ses_draw(cairo_t *cr) {
	if (!ses_shown()) return;
	struct logon_box b = ses_box(); char t[100]; ses_label(t, sizeof t);
	bool lit = hover.k == H_SESSION || focus == F_SESSION || ses_menu;
	if (lh_photo()) rect(cr, b.x, b.y, b.w, b.h, .1, .04, .22, .6);
	if (lit) { rect(cr, b.x, b.y, b.w, b.h, 1, 1, 1, .2); cairo_set_source_rgba(cr, 1, 1, 1, .45); cairo_set_line_width(cr, 1); cairo_rectangle(cr, b.x + .5, b.y + .5, b.w - 1, b.h - 1); cairo_stroke(cr); }
	ui_text(cr, logon_font_9, t, b.x + 8, b.y + 4, b.w, 0, 1, 1, 1, 1, true);
	double ax = b.x + b.w - 15, ay = b.y + 10; cairo_set_source_rgb(cr, 1, 1, 1); cairo_move_to(cr, ax, ay + 4); cairo_line_to(cr, ax + 7, ay + 4); cairo_line_to(cr, ax + 3.5, ay); cairo_close_path(cr); cairo_fill(cr);
	if (!ses_menu) return;
	struct logon_box m = ses_list();
	rect(cr, m.x + 3, m.y + 3, m.w, m.h, 0, 0, 0, .35); rect(cr, m.x, m.y, m.w, m.h, .5, .5, .5, 1); rect(cr, m.x + 1, m.y + 1, m.w - 2, m.h - 2, .96, .96, .96, 1);
	for (int i = 0; i < n_sessions; i++) {
		double y = m.y + 3 + i * 22; bool on = hover.k == H_SPICK ? hover.idx == i : ses_cur == i;
		if (on) rect(cr, m.x + 3, y, m.w - 6, 22, .19, .42, .77, 1);
		double c = on ? 1 : 0;
		if (i == cur_session) { cairo_set_source_rgb(cr, c, c, c); cairo_new_path(cr); cairo_arc(cr, m.x + 14, y + 11, 3, 0, 2 * M_PI); cairo_fill(cr); }
		ui_text(cr, logon_font_9, sessions[i].name, m.x + 26, y + 3, m.w, 0, c, c, c, 1, false);
	}
}
static void ses_open(void) { ses_menu = true; ses_cur = cur_session; power_menu = false; }

static struct hot hot_at(void) {
	struct hot ses = ses_at(); if (ses.k || ses_menu) return ses;   /* an open list has the pointer for itself */
	if (lh_look()) return lh_hot_at();
	struct hot no = { H_NONE, 0 };
	int w = sw, h = sh; double cx = floor(w / 2.0), cy = floor(h / 2.0);
	if (page == P_WAIT) return no;
	if (page == P_MESSAGE) return in(ok_box.x, ok_box.y, ok_box.w, ok_box.h) ? (struct hot){ H_OK, 0 } : no;
	int p = logon_power_at(w, h, power_menu, px, py);
	if (p) return (struct hot){ H_PW, p };
	if (power_menu) return no;
	if (logon_chrome_at(w, h, NULL, px, py) == 0) return (struct hot){ H_ACCESS, 0 };
	if (page == P_LIST) {
		for (int i = 0; i < n_users; i++) { double x, y; tile_pos(i, w, h, &x, &y); if (in(x, y, 80, 98)) return (struct hot){ H_TILE, i }; }
		return no;
	}
	struct logon_row r = row_for(w, h);
	if (logon_over_button(&r, px, py)) return (struct hot){ H_GO, 0 };
	if (n_users > 1 && in(cx - 54, cy + 180, 108, 28)) return (struct hot){ H_SWITCH, 0 };
	return no;
}

static void draw_greeter(cairo_t *cr, int w, int h, void *user) {
	(void)user;
	sw = w; sh = h; hover = hot_at();
	if (lh_look()) { draw_lh(cr, w, h); ses_draw(cr); return; }
	double cx = floor(w / 2.0), cy = floor(h / 2.0);
	logon_background(cr, w, h);
	logon_chrome_hover = hover.k == H_ACCESS ? 0 : -1;
	logon_chrome_focus = focus == F_ACCESS ? 0 : -1;
	logon_chrome_ex(cr, w, h, NULL, page == P_LIST || page == P_USER);
	if (page == P_WAIT) { logon_status(cr, w, h, "Welcome", spin); return; }
	if (page == P_MESSAGE) { ok_box = logon_message(cr, w, h, message, hover.k == H_OK ? (down ? 2 : 1) : 0); return; }
	if (page == P_LIST) {
		for (int i = 0; i < n_users; i++) {
			double x, y; tile_pos(i, w, h, &x, &y);
			logon_small_tile_pic(cr, x, y, users[i].pic, (hover.k == H_TILE && hover.idx == i ? 1 : 0) | (focus == F_MAIN && cursor == i ? 2 : 0));
			ui_text(cr, logon_font_9, users[i].display, x - 41, y + 79, 160, 1, 1, 1, 1, 1, false);
		}
	} else {
		double low = n_users > 1 ? 0 : 14;
		struct logon_row r = row_for(w, h);
		logon_tile_pic(cr, cx - 64, cy - 105 + low, 126, users[sel_user].pic);
		ui_text(cr, logon_font_name, users[sel_user].display, -1, cy + 53 + low, w, 1, 1, 1, 1, 1, false);
		logon_password_row_s(cr, &r, strlen(pw), hover.k == H_GO ? (down ? 2 : 1) : 0);
		if (n_users > 1) {
			logon_button(cr, cx - 54, cy + 180, 108, 28, hover.k == H_SWITCH ? (down ? 2 : 1) : focus == F_SWITCH ? 3 : 0);
			ui_text(cr, logon_font_btn, "Switch User", cx - 54, cy + 183, 108, 1, 1, 1, 1, 1, false);
		}
	}
	logon_power(cr, w, h, !power_menu && hover.k == H_PW ? hover.idx : 0, focus == F_POWER ? LOGON_P_POWER : focus == F_ARROW ? LOGON_P_ARROW : 0, down);
	if (power_menu) logon_power_menu(cr, w, h, hover.k == H_PW ? hover.idx : 0);
	ses_draw(cr);
}

/* ---------- actions + input ---------- */

static void clear_pw(void) { memset(pw, 0, sizeof pw); logon_pw_selected = false; }
static void go(enum page p) { page = p; focus = F_MAIN; down = false; power_menu = ses_menu = false; overlay_tick_ms = p == P_WAIT ? 55 : 530; }
static void pick(int i) { if (sel_user != i || page != P_USER) session_of(users[i].name); sel_user = cursor = i; clear_pw(); go(P_USER); }

/* the talk with greetd waits for PAM: on its own thread, so that the circle keeps turning */
static atomic_int login_state;                                    /* 0 none, 1 working, 2 started, 3 refused */
static char login_pw[160], login_err[200];
static void *login_thread(void *u) {
	(void)u;
	bool ok = greetd_login(users[sel_user].name, login_pw, login_err, sizeof login_err);
	explicit_bzero(login_pw, sizeof login_pw);
	login_state = ok ? 2 : 3;
	return NULL;
}
static void do_login(void) {
	if (sel_user < 0 || login_state) return;
	memcpy(login_pw, pw, sizeof pw); clear_pw(); login_err[0] = 0;
	login_state = 1; go(P_WAIT);
	pthread_t t;
	if (pthread_create(&t, NULL, login_thread, NULL) == 0) pthread_detach(t); else login_thread(NULL);
	overlay_redraw();
}
static void on_tick(void *u) {
	(void)u;
	if (page == P_WAIT) {
		spin++;
		if (login_state == 2) { overlay_quit(); return; }           /* greetd starts the session once we exit */
		if (login_state == 3) { login_state = 0; snprintf(message, sizeof message, "%s", login_err); go(P_MESSAGE); }
		return;
	}
	if (page == P_USER) logon_caret_on = !logon_caret_on; else overlay_tick_skip = true;
}

static void power(int part) {
	if (part == LOGON_P_ARROW) { power_menu = true; return; }
	power_menu = false;
	if (system(part == LOGON_P_RESTART ? "loginctl reboot || systemctl reboot || reboot" : "loginctl poweroff || systemctl poweroff || poweroff") != 0) {
		snprintf(message, sizeof message, "The computer could not be %s.", part == LOGON_P_RESTART ? "restarted" : "shut down"); go(P_MESSAGE);
	}
}

static void on_motion(double x, double y, void *u) {
	(void)u;
	px = x; py = y;
	struct hot n = hot_at();
	if (n.k != hover.k || n.idx != hover.idx) overlay_redraw();
}

static void on_button(bool pressed, uint32_t button, double x, double y, void *u) {
	(void)u; px = x; py = y;
	if (button != BTN_LEFT) return;
	struct hot t = hot_at();
	if (pressed) {
		if (ses_menu && t.k != H_SPICK) { ses_menu = false; down = false; overlay_redraw(); return; }
		if (power_menu && t.k != H_PW) { power_menu = false; if (lh_look()) t.k = H_NONE; }
		down = t.k != H_NONE;
		if (t.k == H_PW && t.idx == LOGON_P_ARROW) { power(t.idx); down = false; }
		overlay_redraw();
		return;
	}
	if (!down) return;
	down = false;
	switch (t.k) {                                                 /* as Windows: on release, over the same thing */
	case H_TILE: pick(t.idx); break;
	case H_GO: do_login(); return;
	case H_SWITCH: clear_pw(); go(P_LIST); break;
	case H_OK: go(P_USER); break;
	case H_SESSION: ses_open(); break;
	case H_SPICK: cur_session = t.idx; ses_menu = false; focus = F_MAIN; break;
	case H_PW: if (t.idx != LOGON_P_ARROW) power(t.idx); break;
	default: break;
	}
	overlay_redraw();
}

static void tab(int d) {
	do focus = (focus + d + F_N) % F_N; while ((focus == F_SWITCH && (page != P_USER || n_users < 2 || lh_look())) || (focus == F_ACCESS && lh_look()) || (focus == F_SESSION && !ses_shown()));
}
static void on_key(xkb_keysym_t sym, const char *utf8, void *u) {
	(void)u;
	if (page == P_WAIT) return;
	bool enter = sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter;
	overlay_redraw();
	if (page == P_MESSAGE) { if (enter || sym == XKB_KEY_space || sym == XKB_KEY_Escape) go(P_USER); return; }
	if (power_menu) {
		if (sym == XKB_KEY_Escape) power_menu = false;
		else if (sym == XKB_KEY_r || sym == XKB_KEY_R) power(LOGON_P_RESTART);
		else if (sym == XKB_KEY_s || sym == XKB_KEY_S || sym == XKB_KEY_u || sym == XKB_KEY_U) power(LOGON_P_SHUTDOWN);
		return;
	}
	if (ses_menu) {
		if (sym == XKB_KEY_Escape || sym == XKB_KEY_Tab) ses_menu = false;
		else if (sym == XKB_KEY_Up || sym == XKB_KEY_Down) ses_cur = (ses_cur + (sym == XKB_KEY_Down ? 1 : n_sessions - 1)) % n_sessions;
		else if (enter || sym == XKB_KEY_space) { cur_session = ses_cur; ses_menu = false; focus = F_MAIN; }
		return;
	}
	if (sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab) { tab(sym == XKB_KEY_Tab ? 1 : -1); return; }
	if (focus != F_MAIN) {
		if (enter || sym == XKB_KEY_space) {
			if (focus == F_SWITCH) { clear_pw(); go(P_LIST); }
			else if (focus == F_SESSION) ses_open();
			else if (focus == F_POWER) power(LOGON_P_POWER);
			else if (focus == F_ARROW) power(LOGON_P_ARROW);
			return;
		}
		if (page == P_LIST || sym == XKB_KEY_Escape || !utf8[0]) { if (sym == XKB_KEY_Escape) focus = F_MAIN; return; }
		focus = F_MAIN;                                            /* typing goes to the password */
	}
	if (page == P_USER && lh_look() && n_users > 1 && (sym == XKB_KEY_Up || sym == XKB_KEY_Down)) {   /* one list, the chosen user open in it */
		pick((sel_user + (sym == XKB_KEY_Down ? 1 : n_users - 1)) % n_users); return;
	}
	if (page == P_LIST) {
		if (n_users == 0) return;
		int n = lh_look() ? 1 : per_row(sw);
		if (sym == XKB_KEY_Right) cursor = (cursor + 1) % n_users;
		else if (sym == XKB_KEY_Left) cursor = (cursor + n_users - 1) % n_users;
		else if (sym == XKB_KEY_Down && cursor + n < n_users) cursor += n;
		else if (sym == XKB_KEY_Up && cursor - n >= 0) cursor -= n;
		else if (enter || sym == XKB_KEY_space) pick(cursor);
		return;
	}
	logon_caret_on = true;
	bool ctrl = overlay_mods() & 1;
	bool sel = logon_pw_selected; logon_pw_selected = false;
	if (sym == XKB_KEY_Escape) { clear_pw(); if (n_users > 1) go(P_LIST); }
	else if (enter) { do_login(); return; }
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
	} else if (sel && sym != XKB_KEY_Left && sym != XKB_KEY_Right && sym != XKB_KEY_Home && sym != XKB_KEY_End) logon_pw_selected = true; /* modifiers etc. keep it */
}

int main(void) {
	logon_init();
	const char *look = getenv("WAYHORN_LOGON_LOOK");               /* tests; empty: Vista's */
	if (look ? *look && lh_load(look) : lh_load_newest()) { }
	load_users();
	default_session_cmd();
	load_sessions();
	const char *pre = getenv("WAYHORN_GREETER_USER");
	for (int i = 0; pre && i < n_users; i++) if (!strcmp(users[i].name, pre)) sel_user = i;
	if (sel_user >= 0) pick(sel_user); else go(P_LIST);

	static const struct overlay_ops ops = { .draw = draw_greeter, .motion = on_motion, .button = on_button, .key = on_key, .tick = on_tick };
	/* no pid-file toggle surprises: the greeter is the only client in its compositor */
	return overlay_main("greeter", "greeter", 3 /* overlay layer */, &ops, NULL);
}
