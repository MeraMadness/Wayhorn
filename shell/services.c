/* wayhorn-services: Services (services.msc), as Vista's MMC snap-in shows it: the console tree, the blue header, the
 * Extended view (the selected service, Start / Stop / Restart links, its description) and the list (Name, Description,
 * Status, Startup Type, Log On As), the Extended / Standard tabs, the toolbar's Start / Stop / Pause / Restart, the
 * Action menu and the service's Properties (General, Log On, Dependencies) with the Service Control box while it
 * starts or stops. Measured on the real one in the VM; strings from filemgmt.dll.
 *
 * The services are the init system's: OpenRC (/etc/init.d, the runlevels, /run/openrc/started, the dependency tree;
 * Gentoo's package descriptions where a script has none) or systemd (systemctl). Startup Type: Automatic = in a boot
 * runlevel / enabled, Manual = not, Disabled = masked (systemd only). As Vista asks to elevate before it opens, the UAC
 * comes first: a helper started through pkexec runs start / stop / restart / the startup type changes after that.
 *
 *   wayhorn-services                 wayhorn-services --helper   (as root, from pkexec: commands on stdin)
 * Tests: WAYHORN_SERVICES_NOPKEXEC=1 starts the helper without pkexec, WAYHORN_SERVICES_DRYRUN=1 makes it only say what
 * it would run. */
#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

static double now_ms_d(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }

/* ---------- the services ---------- */
enum { ST_AUTO, ST_MANUAL, ST_DISABLED };
struct svc {
	char name[96], disp[160], desc[1024], path[512], user[64];
	bool started; int startup;
	char deps[24][96]; int ndeps;           /* this service depends on */
	char rdeps[24][96]; int nrdeps;         /* these depend on it */
	bool details;                           /* systemd: the details are read when first needed */
};
static struct svc *svcs; static int n_svcs;
static bool systemd;
static const char *startup_name(int s) { return s == ST_AUTO ? "Automatic" : s == ST_DISABLED ? "Disabled" : "Manual"; }
static bool valid_name(const char *n) {                 /* what may be passed on to rc-service / systemctl */
	if (!*n || strlen(n) > 90 || n[0] == '-') return false;
	for (const char *c = n; *c; c++) if (!isalnum((unsigned char)*c) && !strchr("-_.@:", *c)) return false;
	return true;
}
static int run_capture(char *const av[], char *out, size_t n) {   /* stdout of a command, its exit status */
	int p[2]; if (pipe(p)) return -1;
	pid_t pid = fork();
	if (pid == 0) { dup2(p[1], 1); dup2(p[1], 2); close(p[0]); close(p[1]); execvp(av[0], av); _exit(127); }
	close(p[1]); size_t k = 0; ssize_t r;
	while ((r = read(p[0], out + k, n - 1 - k)) > 0) { k += (size_t)r; if (k >= n - 1) break; }
	out[k] = 0; close(p[0]);
	int st = 0; waitpid(pid, &st, 0); return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static char *read_file(const char *p, size_t *len) {
	FILE *f = fopen(p, "r"); if (!f) return NULL;
	size_t cap = 4096, n = 0; char *b = malloc(cap); size_t r;
	while ((r = fread(b + n, 1, cap - n - 1, f)) > 0) { n += r; if (n + 1 >= cap) { cap *= 2; b = realloc(b, cap); } }
	fclose(f); b[n] = 0; if (len) *len = n; return b;
}
static void script_var(const char *script, const char *var, char *out, size_t n) {   /* description="..." in an init script */
	out[0] = 0; size_t vl = strlen(var);
	for (const char *l = script; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		while (*l == ' ' || *l == '\t') l++;
		if (strncmp(l, var, vl) || l[vl] != '=') continue;
		const char *v = l + vl + 1; char q = (*v == '"' || *v == '\'') ? *v++ : 0; size_t k = 0;
		while (*v && *v != '\n' && (q ? *v != q : *v != ' ') && k < n - 1) out[k++] = *v++;
		out[k] = 0; return;
	}
}
static int svc_cmp(const void *a, const void *b) { return strcasecmp(((const struct svc *)a)->disp, ((const struct svc *)b)->disp); }
static void add_dep(char list[][96], int *n, const char *v) { if (*n < 24 && *v) { for (int i = 0; i < *n; i++) if (!strcmp(list[i], v)) return; snprintf(list[(*n)++], 96, "%s", v); } }

/* OpenRC */
static void gentoo_descriptions(void) {                  /* /var/db/pkg/<cat>/<pkg>/CONTENTS lists the init scripts: the package's DESCRIPTION */
	DIR *cd = opendir("/var/db/pkg"); if (!cd) return; struct dirent *c;
	while ((c = readdir(cd))) {
		if (c->d_name[0] == '.') continue;
		char cp[1024]; snprintf(cp, sizeof cp, "/var/db/pkg/%s", c->d_name); DIR *pd = opendir(cp); if (!pd) continue; struct dirent *p;
		while ((p = readdir(pd))) {
			if (p->d_name[0] == '.') continue;
			char f[1400]; snprintf(f, sizeof f, "%s/%s/CONTENTS", cp, p->d_name);
			char *t = read_file(f, NULL); if (!t) continue;
			for (char *l = strstr(t, "obj /etc/init.d/"); l; l = strstr(l + 1, "obj /etc/init.d/")) {
				char nm[96]; sscanf(l + 16, "%95s", nm);
				for (int i = 0; i < n_svcs; i++) if (!strcmp(svcs[i].name, nm) && !svcs[i].desc[0]) {
					char df[1400]; snprintf(df, sizeof df, "%s/%s/DESCRIPTION", cp, p->d_name);
					char *d = read_file(df, NULL); if (d) { d[strcspn(d, "\n")] = 0; snprintf(svcs[i].desc, sizeof svcs[i].desc, "%s", d); free(d); }
				}
			}
			free(t);
		}
		closedir(pd);
	}
	closedir(cd);
}
static void load_openrc(void) {
	DIR *d = opendir("/etc/init.d"); if (!d) return; struct dirent *e; int cap = 0;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.' || strstr(e->d_name, ".sh") || !strcmp(e->d_name, "functions")) continue;
		char p[600]; snprintf(p, sizeof p, "/etc/init.d/%s", e->d_name); if (access(p, X_OK) != 0) continue;
		if (n_svcs == cap) { cap = cap ? cap * 2 : 128; svcs = realloc(svcs, cap * sizeof *svcs); }
		struct svc *s = &svcs[n_svcs++]; memset(s, 0, sizeof *s);
		snprintf(s->name, sizeof s->name, "%s", e->d_name); snprintf(s->disp, sizeof s->disp, "%s", e->d_name);
		char f[700]; snprintf(f, sizeof f, "/run/openrc/started/%s", s->name); s->started = access(f, F_OK) == 0;
		s->startup = ST_MANUAL;
		static const char *lv[3] = { "sysinit", "boot", "default" };
		for (int k = 0; k < 3; k++) { snprintf(f, sizeof f, "/etc/runlevels/%s/%s", lv[k], s->name); if (access(f, F_OK) == 0) s->startup = ST_AUTO; }
		char *t = read_file(p, NULL);
		if (t) {
			script_var(t, "description", s->desc, sizeof s->desc);
			char cmd[512]; script_var(t, "command", cmd, sizeof cmd);
			if (cmd[0] == '/') snprintf(s->path, sizeof s->path, "%s", cmd); else snprintf(s->path, sizeof s->path, "%s", p);
			char u[64]; script_var(t, "command_user", u, sizeof u); u[strcspn(u, ":")] = 0;
			snprintf(s->user, sizeof s->user, "%s", u[0] && strcmp(u, "root") ? u : "Local System");
			free(t);
		}
		s->details = true;
	}
	closedir(d);
	/* the dependency tree OpenRC keeps: depinfo_N_service='x', depinfo_N_ineed_K / iuse_K / needsme_K / usesme_K */
	char *t = read_file("/run/openrc/deptree", NULL);
	if (t) {
		struct svc *cur = NULL; int curn = -1;
		for (char *l = t; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
			int n; char key[32], val[96];
			if (sscanf(l, "depinfo_%d_%31[a-z]_%*d='%95[^']'", &n, key, val) == 3 || sscanf(l, "depinfo_%d_%31[a-z]='%95[^']'", &n, key, val) == 3) {
				if (!strcmp(key, "service")) { cur = NULL; curn = n; for (int i = 0; i < n_svcs; i++) if (!strcmp(svcs[i].name, val)) cur = &svcs[i]; continue; }
				if (!cur || n != curn) continue;
				if (!strcmp(key, "ineed") || !strcmp(key, "iuse")) add_dep(cur->deps, &cur->ndeps, val);
				else if (!strcmp(key, "needsme") || !strcmp(key, "usesme")) add_dep(cur->rdeps, &cur->nrdeps, val);
			}
		}
		free(t);
	}
	gentoo_descriptions();
}
/* systemd */
static void load_systemd(void) {
	static char out[1 << 20];
	char *a1[] = { "systemctl", "list-unit-files", "--type=service", "--no-legend", "--no-pager", NULL };
	run_capture(a1, out, sizeof out); int cap = 0;
	for (char *l = out; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		char unit[128], state[32]; if (sscanf(l, "%127s %31s", unit, state) != 2) continue;
		char *dot = strstr(unit, ".service"); if (!dot || strchr(unit, '@') ) continue; *dot = 0;
		if (n_svcs == cap) { cap = cap ? cap * 2 : 256; svcs = realloc(svcs, cap * sizeof *svcs); }
		struct svc *s = &svcs[n_svcs++]; memset(s, 0, sizeof *s);
		snprintf(s->name, sizeof s->name, "%s", unit); snprintf(s->disp, sizeof s->disp, "%s", unit);
		s->startup = !strcmp(state, "enabled") || !strcmp(state, "enabled-runtime") ? ST_AUTO : !strcmp(state, "masked") ? ST_DISABLED : ST_MANUAL;
		snprintf(s->user, sizeof s->user, "Local System");
	}
	char *a2[] = { "systemctl", "list-units", "--type=service", "--all", "--no-legend", "--plain", "--no-pager", NULL };
	run_capture(a2, out, sizeof out);
	for (char *l = out; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		char unit[128], load[32], active[32], sub[32]; int off = 0;
		if (sscanf(l, "%127s %31s %31s %31s %n", unit, load, active, sub, &off) != 4) continue;
		char *dot = strstr(unit, ".service"); if (!dot) continue; *dot = 0;
		for (int i = 0; i < n_svcs; i++) if (!strcmp(svcs[i].name, unit)) {
			svcs[i].started = !strcmp(active, "active");
			char *dsc = l + off; size_t dl = strcspn(dsc, "\n");
			if (dl) { snprintf(svcs[i].disp, sizeof svcs[i].disp, "%.*s", (int)dl, dsc); snprintf(svcs[i].desc, sizeof svcs[i].desc, "%.*s", (int)dl, dsc); }
		}
	}
}
static void systemd_details(struct svc *s) {             /* ExecStart, User, and both directions of the dependencies */
	if (s->details) return; s->details = true;
	char unit[128]; snprintf(unit, sizeof unit, "%s.service", s->name);
	char *av[] = { "systemctl", "show", "-p", "ExecStart", "-p", "User", "-p", "Requires", "-p", "Wants", "-p", "RequiredBy", "-p", "WantedBy", "-p", "FragmentPath", unit, NULL };
	static char out[65536]; run_capture(av, out, sizeof out);
	for (char *l = out; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		char *eq = strchr(l, '='); if (!eq) continue; size_t kl = (size_t)(eq - l); char *v = eq + 1; size_t vl = strcspn(v, "\n");
		char val[4096]; snprintf(val, sizeof val, "%.*s", (int)vl, v);
		if (kl == 9 && !strncmp(l, "ExecStart", 9)) { char *pth = strstr(val, "path="); if (pth) { sscanf(pth + 5, "%511[^ ;]", s->path); } }
		else if (kl == 4 && !strncmp(l, "User", 4) && val[0]) snprintf(s->user, sizeof s->user, "%s", val);
		else if (kl == 12 && !strncmp(l, "FragmentPath", 12) && !s->path[0]) snprintf(s->path, sizeof s->path, "%s", val);
		else if ((kl == 8 && !strncmp(l, "Requires", 8)) || (kl == 5 && !strncmp(l, "Wants", 5)) || (kl == 10 && !strncmp(l, "RequiredBy", 10)) || (kl == 8 && !strncmp(l, "WantedBy", 8))) {
			bool rev = l[kl - 2] == 'B' || !strncmp(l, "RequiredBy", 10);
			char *sv = NULL; for (char *t = strtok_r(val, " ", &sv); t; t = strtok_r(NULL, " ", &sv)) {
				char nm[96]; snprintf(nm, sizeof nm, "%s", t); char *d2 = strstr(nm, ".service"); if (d2) *d2 = 0;
				if (rev) add_dep(s->rdeps, &s->nrdeps, nm); else add_dep(s->deps, &s->ndeps, nm);
			}
		}
	}
}
static void load_services(void) {
	free(svcs); svcs = NULL; n_svcs = 0;
	systemd = access("/run/systemd/system", F_OK) == 0;
	if (systemd) load_systemd(); else load_openrc();
	qsort(svcs, n_svcs, sizeof *svcs, svc_cmp);
}

/* ---------- the helper (root): "start x", "stop x", "restart x", "auto x", "manual x", "disable x" ---------- */
static int helper_main(void) {
	setvbuf(stdout, NULL, _IOLBF, 0);
	bool dry = getenv("WAYHORN_SERVICES_DRYRUN"), sd = access("/run/systemd/system", F_OK) == 0;
	char line[256];
	while (fgets(line, sizeof line, stdin)) {
		char verb[16], name[128]; line[strcspn(line, "\n")] = 0;
		if (!strcmp(line, "hello")) { printf("ok\n"); continue; }
		if (sscanf(line, "%15s %127s", verb, name) != 2 || !valid_name(name)) { printf("err bad request\n"); continue; }
		char unit[160]; snprintf(unit, sizeof unit, "%s.service", name);
		char *av[8] = { 0 }; char *av2[8] = { 0 }; static char rl[3][16] = { "sysinit", "boot", "default" };
		if (!strcmp(verb, "start") || !strcmp(verb, "stop") || !strcmp(verb, "restart")) {
			if (sd) { av[0] = "systemctl"; av[1] = verb; av[2] = unit; } else { av[0] = "rc-service"; av[1] = name; av[2] = verb; }
		} else if (!strcmp(verb, "auto")) {
			if (sd) { av[0] = "systemctl"; av[1] = "unmask"; av[2] = unit; av2[0] = "systemctl"; av2[1] = "enable"; av2[2] = unit; }
			else { av[0] = "rc-update"; av[1] = "add"; av[2] = name; av[3] = "default"; }
		} else if (!strcmp(verb, "manual")) {
			if (sd) { av[0] = "systemctl"; av[1] = "unmask"; av[2] = unit; av2[0] = "systemctl"; av2[1] = "disable"; av2[2] = unit; }
			else {                                       /* out of every boot runlevel it is in */
				int k; for (k = 0; k < 3; k++) { char f[300]; snprintf(f, sizeof f, "/etc/runlevels/%s/%s", rl[k], name); if (access(f, F_OK) == 0) break; }
				av[0] = "rc-update"; av[1] = "del"; av[2] = name; av[3] = rl[k < 3 ? k : 2];
			}
		} else if (!strcmp(verb, "disable") && sd) { av[0] = "systemctl"; av[1] = "disable"; av[2] = unit; av2[0] = "systemctl"; av2[1] = "mask"; av2[2] = unit; }
		else { printf("err unknown request\n"); continue; }
		char out[2048] = ""; int rc = 0;
		for (int pass = 0; pass < 2; pass++) {
			char **a = pass ? av2 : av; if (!a[0]) continue;
			if (dry) { fprintf(stderr, "would run:"); for (int i = 0; a[i]; i++) fprintf(stderr, " %s", a[i]); fprintf(stderr, "\n"); continue; }
			rc = run_capture(a, out, sizeof out); if (rc) break;
		}
		if (rc) { for (char *c = out; *c; c++) if (*c == '\n') *c = ' '; printf("err %s\n", out[0] ? out : "it failed"); }
		else printf("ok\n");
	}
	return 0;
}
static pid_t hp_pid; static FILE *hp_in, *hp_out;
static bool helper_start(void) {
	int a[2], b[2]; if (pipe(a) || pipe(b)) return false;
	char self[1024]; ssize_t k = readlink("/proc/self/exe", self, sizeof self - 1); if (k <= 0) return false; self[k] = 0;
	pid_t p = fork();
	if (p == 0) {
		dup2(a[0], 0); dup2(b[1], 1); close(a[0]); close(a[1]); close(b[0]); close(b[1]);
		if (getenv("WAYHORN_SERVICES_NOPKEXEC")) execl(self, self, "--helper", (char *)NULL);
		else execlp("pkexec", "pkexec", self, "--helper", (char *)NULL);
		_exit(127);
	}
	close(a[0]); close(b[1]); if (p < 0) return false;
	hp_pid = p; hp_in = fdopen(a[1], "w"); hp_out = fdopen(b[0], "r");
	char r[64]; fprintf(hp_in, "hello\n"); fflush(hp_in);
	return fgets(r, sizeof r, hp_out) && !strncmp(r, "ok", 2);
}

/* ---------- windows ---------- */
struct win { struct wl_surface *s; struct xdg_surface *xs; struct xdg_toplevel *top; int w, h; bool configured, open, fixed; const char *app; };
static struct {
	struct wl_display *display; struct wl_compositor *compositor; struct wl_shm *shm; struct wl_seat *seat;
	struct wl_pointer *pointer; struct wl_keyboard *keyboard; struct xdg_wm_base *wm; bool running;
} G;
static struct win M, P, SC, ER;                         /* the console, the Properties, the Service Control box, an error box */
static struct wl_surface *ptr_surf;
static double px = -1, py = -1; static bool mouse_down; static int hover = -1, press = -1; static uint32_t last_serial;
static cairo_surface_t *ic_gear16, *ic_gear_big, *ic_mmc[19], *ic_act[4];

/* state */
static int sel = -1, top_row, sort_col, view_ext = 1;   /* the selected service (index), the list's first row, the sorted column, Extended / Standard */
static bool sort_desc; static int order[4096];          /* the rows in display order */
static char status_text[256];
static int prop_svc = -1, prop_tab, prop_startup; static bool prop_dirty;
static int sc_svc = -1; static char sc_verb[16]; static double sc_t0; static volatile int sc_done; static char sc_err[2048];
static char er_title[128], er_text[1024];

static void draw_main(cairo_t *cr); static void draw_props(cairo_t *cr); static void draw_sc(cairo_t *cr); static void draw_er(cairo_t *cr);
struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) { struct buf *bf = data; wl_buffer_destroy(b); munmap(bf->data, bf->size); free(bf); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };
static void paint(struct win *w, void (*fn)(cairo_t *)) {
	if (!w->open || !w->configured || w->w <= 0 || w->h <= 0) return;
	int stride = w->w * 4; size_t size = (size_t)stride * w->h;
	int fd = memfd_create("wayhorn-services", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w->w, w->h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buffer_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w->w, w->h, stride);
	cairo_t *cr = cairo_create(cs); fn(cr); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(w->s, wb, 0, 0); wl_surface_damage_buffer(w->s, 0, 0, w->w, w->h); wl_surface_commit(w->s);
}
static void redraw(void) { paint(&M, draw_main); paint(&P, draw_props); paint(&SC, draw_sc); paint(&ER, draw_er); }
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { struct win *w = d; xdg_surface_ack_configure(xs, serial); w->configured = true; redraw(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) {
	(void)t; (void)s; struct win *wn = d;
	if (!wn->fixed && w > 0 && h > 0) { wn->w = w < 400 ? 400 : w; wn->h = h < 300 ? 300 : h; }
}
static void win_close(struct win *w) { if (!w->open) return; xdg_toplevel_destroy(w->top); xdg_surface_destroy(w->xs); wl_surface_destroy(w->s); w->open = false; w->configured = false; }
static void top_close(void *d, struct xdg_toplevel *t) { (void)t; struct win *w = d; if (w == &M) G.running = false; else win_close(w); }
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };
static void win_open(struct win *w, const char *title, int width, int height, bool fixed, struct win *parent) {
	w->w = width; w->h = height; w->fixed = fixed; w->configured = false; w->open = true;
	w->s = wl_compositor_create_surface(G.compositor);
	w->xs = xdg_wm_base_get_xdg_surface(G.wm, w->s); xdg_surface_add_listener(w->xs, &xs_listener, w);
	w->top = xdg_surface_get_toplevel(w->xs); xdg_toplevel_add_listener(w->top, &top_listener, w);
	xdg_toplevel_set_title(w->top, title); xdg_toplevel_set_app_id(w->top, "wayhorn-services");
	if (fixed) { xdg_toplevel_set_min_size(w->top, width, height); xdg_toplevel_set_max_size(w->top, width, height); }
	else xdg_toplevel_set_min_size(w->top, 400, 300);
	if (parent && parent->open) xdg_toplevel_set_parent(w->top, parent->top);
	wl_surface_commit(w->s);
}

/* ---------- drawing helpers ---------- */
static bool inr(double x, double y, double w, double h) { return px >= x && px < x + w && py >= y && py < y + h; }
static void text(cairo_t *cr, const char *t, double x, double y, double w, int align) { ui_text(cr, ui_font, t, x, y, w, align, 0, 0, 0, 1, false); }
static void textc(cairo_t *cr, const char *t, double x, double y, double w, int align, double g) { ui_text(cr, ui_font, t, x, y, w, align, g, g, g, 1, false); }
static void icon(cairo_t *cr, cairo_surface_t *s, double x, double y, double a) { if (s) { cairo_set_source_surface(cr, s, x, y); cairo_paint_with_alpha(cr, a); } }
static cairo_surface_t *greyed(cairo_surface_t *s) {      /* a disabled toolbar picture: its luminance, faded, its own alpha kept */
	if (!s) return NULL; int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
	cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); cairo_t *c = cairo_create(o); cairo_set_source_surface(c, s, 0, 0); cairo_paint(c); cairo_destroy(c);
	cairo_surface_flush(o); unsigned char *d = cairo_image_surface_get_data(o); int st = cairo_image_surface_get_stride(o);
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		uint32_t *px = (uint32_t *)(d + y * st) + x; unsigned a = *px >> 24; if (!a) continue;
		unsigned r = (*px >> 16) & 255, g = (*px >> 8) & 255, b = *px & 255, l = (r * 30 + g * 59 + b * 11) / 100;
		unsigned na = a * 55 / 100, nl = (l + 255 * a / 255 * 0 + 60 * a / 255) * na / (a ? a : 1); if (nl > na) nl = na;   /* premultiplied */
		*px = (na << 24) | (nl << 16) | (nl << 8) | nl;
	}
	cairo_surface_mark_dirty(o); return o;
}
static cairo_surface_t *ic_mmc_g[19], *ic_act_g[4];
static void grey_icon(cairo_t *cr, cairo_surface_t *s, double x, double y) {
	cairo_surface_t *g = NULL;
	for (int i = 0; i < 19; i++) if (s == ic_mmc[i]) g = ic_mmc_g[i];
	for (int i = 0; i < 4; i++) if (s == ic_act[i]) g = ic_act_g[i];
	if (g) { cairo_set_source_surface(cr, g, x, y); cairo_paint(cr); }
}
static int wrap(cairo_t *cr, const char *font, const char *t, double x, double y, double w, double lh, int maxl, double r, double g, double b) {
	char buf[2048]; snprintf(buf, sizeof buf, "%s", t); int lines = 0; char line[1024] = ""; char *sv = NULL;
	for (char *wd = strtok_r(buf, " \n", &sv); wd && lines < maxl; wd = strtok_r(NULL, " \n", &sv)) {
		char tryl[1100]; snprintf(tryl, sizeof tryl, "%s%s%s", line, line[0] ? " " : "", wd);
		if (line[0] && ui_text_width(font, tryl) > w) { ui_text(cr, font, line, x, y + lh * lines++, w, 0, r, g, b, 1, false); snprintf(line, sizeof line, "%s", wd); }
		else snprintf(line, sizeof line, "%s", tryl);
	}
	if (line[0] && lines < maxl) ui_text(cr, font, line, x, y + lh * lines++, w, 0, r, g, b, 1, false);
	return lines;
}
static void button(cairo_t *cr, int id, const char *label, double x, double y, double w, double h, bool def, bool en) {
	bool hot = en && hover == id;
	ui_button_frame(cr, x, y, w, h, ui_button_state(en, hot, hot && press == id && mouse_down, def));
	textc(cr, label, x, y + (h - 15) / 2, w, 1, en ? 0 : 0.55);
}
static void slink(cairo_t *cr, int id, const char *t, double x, double y) {
	bool hot = hover == id; double r = hot ? 0.20 : 0.0, g = hot ? 0.40 : 0.40, b = hot ? 0.85 : 0.80;
	int w = ui_text(cr, ui_font, t, x, y, 300, 0, r, g * 0.5 + 0.2, b, 1, false);
	cairo_set_source_rgb(cr, r, g * 0.5 + 0.2, b); cairo_rectangle(cr, x, y + 14, w, 1); cairo_fill(cr);
}

/* ---------- the console: layout (measured: the menu 20, the toolbar to 47, the tree 120 wide, the header 51..81,
 * the Extended pane 215, the list's header 22 and rows of 19, the tabs 18 above the status bar 22) ---------- */
enum { H_MENU0 = 1, H_TB0 = 10, H_TREE = 40, H_COL0 = 50, H_ROW0 = 1000, H_LINK_START = 60, H_LINK_STOP, H_LINK_RESTART, H_TAB_EXT, H_TAB_STD, H_SCROLL,
       H_P_TAB0 = 70, H_P_COMBO = 80, H_P_START, H_P_STOP, H_P_PAUSE, H_P_RESUME, H_P_OK, H_P_CANCEL, H_P_APPLY, H_P_COMBO_ROW = 90, H_SC_CLOSE = 100, H_ER_OK };
#define MENU_H 20
#define TB_Y 21
#define TREE_W 120
#define BODY_Y 51
#define HDR_H 30
#define EXT_W 215
#define COLH 22
#define ROW 19
#define TABS_H 18
#define STATUS_H 22
static const char *menus[4] = { "&File", "&Action", "&View", "&Help" };
static double menu_x[5];
static const char *cols[5] = { "Name", "Description", "Status", "Startup Type", "Log On As" };
static double col_w[5] = { 129, 84, 64, 91, 77 };
/* the toolbar: Back, Forward | Show/Hide Console Tree | Properties, Refresh, Export List | Help, Show/Hide Action Pane |
 * Start, Stop, Pause, Restart (mmc.exe's strip 202: 0 1 10 8 13 16 15 17; filemgmt.dll's 225: 0..3) */
struct tbtn { int x, img, act, sep_after; };
static const struct tbtn tb[] = { { 5, 0, -1, 0 }, { 28, 1, -1, 1 }, { 56, 10, 0, 1 }, { 87, 8, 1, 0 }, { 110, 13, 2, 0 }, { 133, 16, 3, 1 },
                                  { 166, 15, 4, 0 }, { 189, 17, 5, 1 }, { 221, 100, 10, 0 }, { 244, 101, 11, 0 }, { 267, 102, 12, 0 }, { 290, 103, 13, 0 } };
#define NTB ((int)(sizeof tb / sizeof *tb))
static double list_x(void) { return TREE_W + 4 + (view_ext ? EXT_W : 0); }
static double list_y(void) { return BODY_Y + HDR_H; }
static double list_bottom(void) { return M.h - STATUS_H - TABS_H; }
static int rows_vis(void) { return (int)((list_bottom() - list_y() - COLH - 2) / ROW); }
static bool can_start(int i) { return i >= 0 && !svcs[i].started && svcs[i].startup != ST_DISABLED; }
static bool can_stop(int i) { return i >= 0 && svcs[i].started; }
static int col_cmp_k; static bool col_cmp_d;
static const char *col_val(const struct svc *s, int c, char *b, size_t n) {
	switch (c) { case 0: return s->disp; case 1: return s->desc; case 2: return s->started ? "Started" : ""; case 3: return startup_name(s->startup); default: snprintf(b, n, "%s", s->user); return b; }
}
static int ord_cmp(const void *a, const void *b) {
	char x[96], y[96]; int r = strcasecmp(col_val(&svcs[*(const int *)a], col_cmp_k, x, sizeof x), col_val(&svcs[*(const int *)b], col_cmp_k, y, sizeof y));
	if (!r) r = strcasecmp(svcs[*(const int *)a].disp, svcs[*(const int *)b].disp);
	return col_cmp_d ? -r : r;
}
static void sort_rows(void) { for (int i = 0; i < n_svcs && i < 4096; i++) order[i] = i; col_cmp_k = sort_col; col_cmp_d = sort_desc; qsort(order, n_svcs < 4096 ? n_svcs : 4096, sizeof *order, ord_cmp); }
static int row_of(int i) { for (int k = 0; k < n_svcs; k++) if (order[k] == i) return k; return -1; }

static void draw_main(cairo_t *cr) {
	int W = M.w, H = M.h;
	ui_set_face(cr); cairo_paint(cr);
	/* the menu bar and the toolbar: a pale blue sheen, a line under each */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, BODY_Y - 2);
	cairo_pattern_add_color_stop_rgb(g, 0, 254 / 255.0, 254 / 255.0, 1); cairo_pattern_add_color_stop_rgb(g, 0.4, 232 / 255.0, 236 / 255.0, 246 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 221 / 255.0, 227 / 255.0, 241 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, 0, W, BODY_Y - 2); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, 0.78, 0.80, 0.86); cairo_rectangle(cr, 0, MENU_H, W, 1); cairo_rectangle(cr, 0, BODY_Y - 3, W, 1); cairo_fill(cr);
	double x = 7;
	for (int i = 0; i < 4; i++) {
		char pl[32]; int tw = ui_text_width(ui_font, ui_strip_mn(menus[i], pl, sizeof pl)); menu_x[i] = x;
		if (hover == H_MENU0 + i) ui_glass_hover(cr, x - 2, 1, tw + 14, MENU_H - 2, 2, 0);
		ui_text_mn(cr, ui_font, menus[i], x + 5, 2, tw + 10, 0, 0, 0, 0, 1, false); x += tw + 21;
	}
	menu_x[4] = x;
	for (int k = 0; k < NTB; k++) {
		const struct tbtn *b = &tb[k]; bool en = true; bool pressed = b->act == 0;
		if (b->act < 0) en = false;
		if (b->act == 10) en = can_start(sel); else if (b->act == 11 || b->act == 13) en = can_stop(sel); else if (b->act == 12) en = false; else if (b->act == 1) en = sel >= 0;
		if (pressed || (en && hover == H_TB0 + k)) ui_glass_hover(cr, b->x - 3, TB_Y + 2, 22, 22, 2, pressed ? 1 : 0);
		cairo_surface_t *im = b->img >= 100 ? ic_act[b->img - 100] : ic_mmc[b->img];
		if (en) icon(cr, im, b->x, TB_Y + 5, 1); else grey_icon(cr, im, b->x, TB_Y + 5);
		if (b->sep_after) { cairo_set_source_rgb(cr, 0.65, 0.68, 0.74); cairo_rectangle(cr, b->x + 21, TB_Y + 4, 1, 18); cairo_fill(cr); }
	}
	/* the console tree */
	double bot = H - STATUS_H;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, BODY_Y, TREE_W, bot - BODY_Y); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.86, 0.86, 0.88); cairo_rectangle(cr, 2.5, BODY_Y + 2.5, 105, 17); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 0.92, 0.92, 0.93); cairo_rectangle(cr, 3, BODY_Y + 3, 104, 16); cairo_fill(cr);
	icon(cr, ic_gear16, 6, BODY_Y + 3, 1); text(cr, "Services (Local)", 26, BODY_Y + 3, 90, 0);
	/* the result pane: the header band */
	double rx = TREE_W + 4, rw = W - rx;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, rx, BODY_Y, rw, list_bottom() - BODY_Y); cairo_fill(cr);
	cairo_set_source_rgb(cr, 150 / 255.0, 171 / 255.0, 205 / 255.0); cairo_rectangle(cr, rx, BODY_Y, rw, HDR_H); cairo_fill(cr);
	icon(cr, ic_gear16, rx + 13, BODY_Y + 7, 1); text(cr, "Services (Local)", rx + 37, BODY_Y + 6, 200, 0);
	cairo_set_source_rgb(cr, 0.55, 0.57, 0.62); cairo_rectangle(cr, rx - 1, BODY_Y, 1, list_bottom() - BODY_Y); cairo_fill(cr);
	/* the Extended pane */
	if (view_ext) {
		double ex = rx + 9;
		if (sel < 0) text(cr, "Select an item to view its description.", ex - 4, list_y() + 2, EXT_W - 10, 0);
		else {
			struct svc *s = &svcs[sel];
			wrap(cr, ui_font_bold, s->disp, ex, list_y() + 7, EXT_W - 18, 15, 2, 0, 0, 0);
			double ly = list_y() + 38;
			if (can_start(sel)) { slink(cr, H_LINK_START, "Start", ex, ly); text(cr, " the service", ex + ui_text_width(ui_font, "Start"), ly, 120, 0); ly += 15; }
			if (can_stop(sel)) { slink(cr, H_LINK_STOP, "Stop", ex, ly); text(cr, " the service", ex + ui_text_width(ui_font, "Stop"), ly, 120, 0); ly += 15;
				slink(cr, H_LINK_RESTART, "Restart", ex, ly); text(cr, " the service", ex + ui_text_width(ui_font, "Restart"), ly, 120, 0); ly += 15; }
			if (s->desc[0]) { ly += 15; text(cr, "Description:", ex, ly, 120, 0); wrap(cr, ui_font, s->desc, ex, ly + 15, EXT_W - 18, 15, 20, 0, 0, 0); }
		}
	}
	/* the list: header, rows, scroll bar */
	double lx = list_x(), ly = list_y(), lw = W - lx, lb = list_bottom();
	cairo_save(cr); cairo_rectangle(cr, lx, ly, lw, lb - ly); cairo_clip(cr);
	double cx = lx; int nv = rows_vis(); bool sb = n_svcs > nv; double sbw = sb ? 17 : 0;
	for (int c = 0; c < 5; c++) {
		double w = c == 4 ? fmax(col_w[c], lx + lw - sbw - cx) : col_w[c];
		bool sorted = c == sort_col, hot = hover == H_COL0 + c;
		if (!ui_vstyle_control(cr, "controls/header", sorted ? (hot ? 4 : 3) : hot ? 1 : 0, cx, ly, w, COLH)) {
			cairo_pattern_t *hg = cairo_pattern_create_linear(0, ly, 0, ly + COLH);
			if (sorted) { cairo_pattern_add_color_stop_rgb(hg, 0, 225 / 255.0, 241 / 255.0, 249 / 255.0); cairo_pattern_add_color_stop_rgb(hg, 1, 214 / 255.0, 234 / 255.0, 247 / 255.0); }
			else if (hot) { cairo_pattern_add_color_stop_rgb(hg, 0, 235 / 255.0, 245 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(hg, 1, 222 / 255.0, 237 / 255.0, 250 / 255.0); }
			else { cairo_pattern_add_color_stop_rgb(hg, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(hg, 1, 241 / 255.0, 242 / 255.0, 244 / 255.0); }
			cairo_set_source(cr, hg); cairo_rectangle(cr, cx, ly, w, COLH - 1); cairo_fill(cr); cairo_pattern_destroy(hg);
			cairo_set_source_rgb(cr, 0.84, 0.86, 0.89); cairo_rectangle(cr, cx + w - 1, ly + 2, 1, COLH - 4); cairo_rectangle(cr, cx, ly + COLH - 1, w, 1); cairo_fill(cr);
			if (sorted) { cairo_set_source_rgb(cr, 0.59, 0.85, 0.98); cairo_rectangle(cr, cx, ly + COLH - 2, w, 1); cairo_fill(cr); }
		}
		text(cr, cols[c], cx + 5, ly + 3, w - 8, 0);
		if (sorted) { cairo_set_source_rgb(cr, 0.42, 0.55, 0.72); double ax = cx + w / 2; cairo_new_path(cr);
			if (!sort_desc) { cairo_move_to(cr, ax - 3, ly + 4); cairo_line_to(cr, ax + 3, ly + 4); cairo_line_to(cr, ax, ly + 1); } else { cairo_move_to(cr, ax - 3, ly + 1); cairo_line_to(cr, ax + 3, ly + 1); cairo_line_to(cr, ax, ly + 4); }
			cairo_close_path(cr); cairo_fill(cr); }
		cx += w;
	}
	for (int r = 0; r <= nv && top_row + r < n_svcs; r++) {
		int i = order[top_row + r]; struct svc *s = &svcs[i]; double y = ly + COLH + 1 + r * ROW;
		bool on = i == sel;
		if (on) { ui_set_highlight(cr); cairo_rectangle(cr, lx + 20, y, lw - sbw - 20, ROW); cairo_fill(cr); }
		icon(cr, ic_gear16, lx + 3, y + 1.5, 1);
		double ccx = lx; char b[96];
		for (int c = 0; c < 5; c++) {
			double w = col_w[c]; double tx = c ? ccx + 5 : ccx + 22, tw = c ? w - 9 : w - 25;
			ui_text(cr, ui_font, col_val(s, c, b, sizeof b), tx, y + 2, tw, 0, on ? 1 : 0, on ? 1 : 0, on ? 1 : 0, 1, false);
			ccx += w;
		}
	}
	cairo_restore(cr);
	if (sb) { double tr = lb - ly - COLH - 32, th = fmax(tr * nv / n_svcs, 14), ty = (tr - th) * top_row / (double)(n_svcs - nv);
		ui_scrollbar_v(cr, W - 17, ly + COLH, lb - ly - COLH, ty, th, hover == H_SCROLL); }
	/* the tabs under the result pane, slanted, and the status bar */
	ui_set_face(cr); cairo_rectangle(cr, rx, lb, rw, TABS_H); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.45, 0.45, 0.47); cairo_rectangle(cr, rx, lb, rw, 1); cairo_fill(cr);
	double tx = rx + 2; const char *tn[2] = { "Extended", "Standard" };
	for (int k = 0; k < 2; k++) {
		bool on = (k == 0) == (view_ext != 0); double tw = ui_text_width(ui_font, tn[k]) + 22;
		cairo_new_path(cr); cairo_move_to(cr, tx, lb); cairo_line_to(cr, tx + 6, lb + TABS_H - 1); cairo_line_to(cr, tx + tw - 6, lb + TABS_H - 1); cairo_line_to(cr, tx + tw, lb);
		if (on) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); }
		cairo_set_source_rgb(cr, 0.35, 0.35, 0.37); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		text(cr, tn[k], tx + 11, lb + 1, tw - 14, 0); tx += tw - 4;
	}
	ui_set_face(cr); cairo_rectangle(cr, 0, bot, W, STATUS_H); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.84, 0.84, 0.84); cairo_rectangle(cr, 0, bot, W, 1); cairo_fill(cr);
	text(cr, status_text, 4, bot + 4, W - 10, 0);
}
static int hit_main(void) {
	for (int i = 0; i < 4; i++) if (inr(menu_x[i] - 2, 1, menu_x[i + 1] - menu_x[i] - 4, MENU_H - 2)) return H_MENU0 + i;
	for (int k = 0; k < NTB; k++) if (inr(tb[k].x - 3, TB_Y + 2, 22, 22)) return H_TB0 + k;
	double lx = list_x(), ly = list_y(), lb = list_bottom();
	if (view_ext && sel >= 0) {
		double ex = TREE_W + 4 + 9, lyy = list_y() + 38;
		if (can_start(sel)) { if (inr(ex, lyy, ui_text_width(ui_font, "Start"), 15)) return H_LINK_START; lyy += 15; }
		if (can_stop(sel)) { if (inr(ex, lyy, ui_text_width(ui_font, "Stop"), 15)) return H_LINK_STOP; if (inr(ex, lyy + 15, ui_text_width(ui_font, "Restart"), 15)) return H_LINK_RESTART; }
	}
	int nv = rows_vis(); bool sb = n_svcs > nv;
	if (sb && inr(M.w - 17, ly + COLH, 17, lb - ly - COLH)) return H_SCROLL;
	double cx = lx; for (int c = 0; c < 5; c++) { if (inr(cx, ly, col_w[c], COLH)) return H_COL0 + c; cx += col_w[c]; }
	for (int r = 0; r <= nv && top_row + r < n_svcs; r++) if (inr(lx, ly + COLH + 1 + r * ROW, M.w - lx - (sb ? 17 : 0), ROW)) return H_ROW0 + order[top_row + r];
	double tx = TREE_W + 4 + 2;
	for (int k = 0; k < 2; k++) { double tw = ui_text_width(ui_font, k ? "Standard" : "Extended") + 22; if (inr(tx, lb, tw, TABS_H)) return k ? H_TAB_STD : H_TAB_EXT; tx += tw - 4; }
	return -1;
}

/* ---------- Properties (General, Log On, Dependencies), 413 x 457 as the real one ---------- */
#define PDX(d) (13 + (d) * 1.5)                          /* the page's dialog units */
#define PDY(d) (47 + (d) * 1.625)
static bool combo_open;
static void draw_props(cairo_t *cr) {
	struct svc *s = prop_svc >= 0 ? &svcs[prop_svc] : NULL; if (!s) return;
	ui_set_face(cr); cairo_paint(cr);
	const char *tabs[3] = { "General", "Log On", "Dependencies" }; double tx = 7, tw[3];
	ui_tab_page(cr, 6, 27, P.w - 12, P.h - 27 - 40);
	for (int k = 0; k < 3; k++) tw[k] = ui_text_width(ui_font, tabs[k]) + 14;
	double xs[3]; for (int k = 0; k < 3; k++) { xs[k] = tx; tx += tw[k]; }
	for (int k = 0; k < 3; k++) if (k != prop_tab) ui_tab_unselected(cr, xs[k], 9, tw[k], k == 0 || prop_tab != k - 1, k == 2 || prop_tab != k + 1);
	ui_tab_selected(cr, xs[prop_tab] - 2, 7, tw[prop_tab] + 4, 27);
	for (int k = 0; k < 3; k++) text(cr, tabs[k], xs[k] + 7, k == prop_tab ? 9 : 11, tw[k] - 8, 0);
	if (prop_tab == 0) {
		text(cr, "Service name:", PDX(7), PDY(9), 90, 0); text(cr, s->name, PDX(67), PDY(9), PDX(245) - PDX(67), 0);
		text(cr, "Display name:", PDX(7), PDY(24), 90, 0); text(cr, s->disp, PDX(67), PDY(24), PDX(245) - PDX(67), 0);
		text(cr, "Description:", PDX(7), PDY(43), 90, 0);
		ui_list_box(cr, PDX(67), PDY(40), 267, 36); wrap(cr, ui_font, s->desc[0] ? s->desc : "", PDX(67) + 3, PDY(40) + 2, 258, 15, 2, 0, 0, 0);
		text(cr, "Path to executable:", PDX(7), PDY(69), 200, 0); text(cr, s->path, PDX(7), PDY(79), 357, 0);
		text(cr, "Startup type:", PDX(7), PDY(96), 90, 0);
		ui_combo_frame(cr, PDX(67), PDY(94) - 2, 267, 21, true, hover == H_P_COMBO, combo_open);
		text(cr, startup_name(prop_startup), PDX(67) + 5, PDY(94) + 1, 230, 0);
		slink(cr, -1, "Help me configure service startup options.", PDX(7), PDY(115));
		cairo_set_source_rgb(cr, 0.63, 0.63, 0.63); cairo_rectangle(cr, PDX(7), PDY(130), 356, 1); cairo_fill(cr);
		text(cr, "Service status:", PDX(7), PDY(137), 90, 0); text(cr, s->started ? "Started" : "Stopped", PDX(67), PDY(137), 200, 0);
		button(cr, H_P_START, "Start", PDX(7), PDY(152), 84, 23, false, can_start(prop_svc));
		button(cr, H_P_STOP, "Stop", PDX(67), PDY(152), 84, 23, false, can_stop(prop_svc));
		button(cr, H_P_PAUSE, "Pause", PDX(127), PDY(152), 85, 23, false, false);
		button(cr, H_P_RESUME, "Resume", PDX(189), PDY(152), 84, 23, false, false);
		wrap(cr, ui_font, "You can specify the start parameters that apply when you start the service from here.", PDX(7), PDY(173), 357, 15, 2, 0, 0, 0);
		textc(cr, "Start parameters:", PDX(7), PDY(199), 108, 0, 0.55); ui_list_box(cr, PDX(79), PDY(196), 249, 22);
		if (combo_open) {
			int nopt = systemd ? 3 : 2; double cx = PDX(67), cy = PDY(94) + 19;
			cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, cx, cy, 267, 17 * nopt + 2); cairo_fill(cr);
			cairo_set_source_rgb(cr, 0.39, 0.39, 0.39); cairo_set_line_width(cr, 1); cairo_rectangle(cr, cx + 0.5, cy + 0.5, 266, 17 * nopt + 1); cairo_stroke(cr);
			for (int k = 0; k < nopt; k++) { bool hl = hover == H_P_COMBO_ROW + k; if (hl) { ui_set_highlight(cr); cairo_rectangle(cr, cx + 1, cy + 1 + k * 17, 265, 17); cairo_fill(cr); }
				ui_text(cr, ui_font, startup_name(k), cx + 4, cy + 1 + k * 17, 250, 0, hl ? 1 : 0, hl ? 1 : 0, hl ? 1 : 0, 1, false); }
		}
	} else if (prop_tab == 1) {
		bool sys = !strcmp(s->user, "Local System");
		text(cr, "Log on as:", PDX(7), PDY(7), 200, 0);
		ui_radio(cr, PDX(7), PDY(22), sys, false, false, false); textc(cr, "Local System account", PDX(7) + 18, PDY(22) - 2, 300, 0, 0.55);
		ui_radio(cr, PDX(7), PDY(52), !sys, false, false, false); textc(cr, "This account:", PDX(7) + 18, PDY(52) - 2, 100, 0, 0.55);
		ui_list_box(cr, PDX(87), PDY(50), 155, 22); if (!sys) textc(cr, s->user, PDX(87) + 4, PDY(50) + 3, 145, 0, 0.3);
		textc(cr, "Password:", PDX(18), PDY(71), 100, 0, 0.55); ui_list_box(cr, PDX(87), PDY(68), 156, 22);
		textc(cr, "Confirm password:", PDX(18), PDY(89), 110, 0, 0.55); ui_list_box(cr, PDX(87), PDY(86), 156, 22);
		wrap(cr, ui_font, "The account a service runs as is set by its init script or unit (command_user=, User=), not here.", PDX(7), PDY(110), 357, 15, 3, 0.3, 0.3, 0.3);
	} else {
		wrap(cr, ui_font, "Some services depend on other services, system drivers or load order groups. If a system component is stopped, or is not running properly, dependent services can be affected.", PDX(7), PDY(7), 357, 13, 4, 0, 0, 0);
		text(cr, s->disp, PDX(7), PDY(40), 357, 0);
		text(cr, "This service depends on the following system components:", PDX(7), PDY(55), 357, 0);
		ui_list_box(cr, PDX(7), PDY(66), 357, 108);
		for (int k = 0; k < s->ndeps && k < 6; k++) { icon(cr, ic_gear16, PDX(7) + 20, PDY(66) + 4 + k * 17, 1); text(cr, s->deps[k], PDX(7) + 40, PDY(66) + 4 + k * 17, 300, 0); }
		if (!s->ndeps) textc(cr, "<No Dependencies>", PDX(7) + 40, PDY(66) + 4, 300, 0, 0.45);
		textc(cr, "The following system components depend on this service:", PDX(7), PDY(141), 357, 0, s->nrdeps ? 0 : 0.55);
		ui_list_box(cr, PDX(7), PDY(152), 357, 108);
		for (int k = 0; k < s->nrdeps && k < 6; k++) { icon(cr, ic_gear16, PDX(7) + 20, PDY(152) + 4 + k * 17, 1); text(cr, s->rdeps[k], PDX(7) + 40, PDY(152) + 4 + k * 17, 300, 0); }
		if (!s->nrdeps) textc(cr, "<No Dependencies>", PDX(7) + 40, PDY(152) + 4, 300, 0, 0.45);
	}
	button(cr, H_P_OK, "OK", P.w - 239, P.h - 31, 73, 23, true, true);
	button(cr, H_P_CANCEL, "Cancel", P.w - 158, P.h - 31, 73, 23, false, true);
	button(cr, H_P_APPLY, "Apply", P.w - 77, P.h - 31, 73, 23, false, prop_dirty);
}
static int hit_props(void) {
	double tx = 7; const char *tabs[3] = { "General", "Log On", "Dependencies" };
	for (int k = 0; k < 3; k++) { double tw = ui_text_width(ui_font, tabs[k]) + 14; if (inr(tx, 7, tw, 20)) return H_P_TAB0 + k; tx += tw; }
	if (inr(P.w - 239, P.h - 31, 73, 23)) return H_P_OK;
	if (inr(P.w - 158, P.h - 31, 73, 23)) return H_P_CANCEL;
	if (inr(P.w - 77, P.h - 31, 73, 23)) return H_P_APPLY;
	if (prop_tab == 0) {
		if (combo_open) { int nopt = systemd ? 3 : 2; for (int k = 0; k < nopt; k++) if (inr(PDX(67), PDY(94) + 20 + k * 17, 267, 17)) return H_P_COMBO_ROW + k; }
		if (inr(PDX(67), PDY(94) - 2, 267, 21)) return H_P_COMBO;
		if (inr(PDX(7), PDY(152), 84, 23)) return H_P_START;
		if (inr(PDX(67), PDY(152), 84, 23)) return H_P_STOP;
	}
	return -1;
}

/* ---------- Service Control (the box while a service starts / stops), 378 x 145; an error box ---------- */
static void draw_sc(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	char t[256]; snprintf(t, sizeof t, "Wayhorn is attempting to %s the following service on Local Computer...", sc_verb);
	wrap(cr, ui_font, t, 10, 11, 357, 15, 2, 0, 0, 0);
	if (sc_svc >= 0) text(cr, svcs[sc_svc].disp, 10, 36, 357, 0);
	/* the marquee: a green block running along the bar while the init system works */
	double bx = 10, by = 73, bw = 357, bh = 22;
	if (!ui_vstyle_control(cr, "controls/progress_bar", 0, bx, by, bw, bh)) {
		cairo_set_source_rgb(cr, 0.73, 0.73, 0.73); cairo_set_line_width(cr, 1); cairo_rectangle(cr, bx + 0.5, by + 0.5, bw - 1, bh - 1); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 0.92, 0.92, 0.92); cairo_rectangle(cr, bx + 1, by + 1, bw - 2, bh - 2); cairo_fill(cr);
	}
	double ph = fmod((now_ms_d() - sc_t0) / 1600.0, 1.0); double mw = 90, mx = bx - mw + ph * (bw + mw);
	cairo_save(cr); cairo_rectangle(cr, bx + 1, by + 1, bw - 2, bh - 2); cairo_clip(cr);
	if (!ui_vstyle_control(cr, "controls/progress_fill", 0, mx, by + 1, mw, bh - 2)) {
		cairo_pattern_t *g = cairo_pattern_create_linear(0, by, 0, by + bh);
		cairo_pattern_add_color_stop_rgb(g, 0, 0.80, 0.95, 0.78); cairo_pattern_add_color_stop_rgb(g, 0.45, 0.30, 0.82, 0.28); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.10, 0.70, 0.10); cairo_pattern_add_color_stop_rgb(g, 1, 0.35, 0.85, 0.30);
		cairo_set_source(cr, g); cairo_rectangle(cr, mx, by + 1, mw, bh - 2); cairo_fill(cr); cairo_pattern_destroy(g);
	}
	cairo_restore(cr);
	button(cr, H_SC_CLOSE, "Close", 150, 110, 75, 23, false, false);
}
static void draw_er(cairo_t *cr) {
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	ui_set_face(cr); cairo_rectangle(cr, 0, ER.h - 42, ER.w, 42); cairo_fill(cr);
	cairo_surface_t *err = ui_icon_or_app("dialog-error", 32); icon(cr, err, 12, 14, 1);
	wrap(cr, ui_font, er_text, 54, 14, ER.w - 66, 15, 8, 0, 0, 0);
	button(cr, H_ER_OK, "OK", ER.w - 86, ER.h - 32, 75, 23, true, true);
}

/* ---------- actions ---------- */
static void *sc_thread(void *a) {
	(void)a; char cmd[200], r[2048] = "";
	snprintf(cmd, sizeof cmd, "%s %s", sc_verb, svcs[sc_svc].name);
	fprintf(hp_in, "%s\n", cmd); fflush(hp_in);
	if (!fgets(r, sizeof r, hp_out)) snprintf(r, sizeof r, "err the helper stopped");
	r[strcspn(r, "\n")] = 0; snprintf(sc_err, sizeof sc_err, "%s", strncmp(r, "ok", 2) ? (strlen(r) > 4 ? r + 4 : r) : "");
	sc_done = 1; return NULL;
}
static void control(int i, const char *verb) {             /* start / stop / restart, behind the Service Control box */
	if (i < 0 || SC.open) return;
	sc_svc = i; snprintf(sc_verb, sizeof sc_verb, "%s", verb); sc_t0 = now_ms_d(); sc_done = 0;
	win_open(&SC, "Service Control", 378, 145, true, &M);
	pthread_t t; pthread_create(&t, NULL, sc_thread, NULL); pthread_detach(t);
}
static void show_error(const char *title, const char *t) { snprintf(er_title, sizeof er_title, "%s", title); snprintf(er_text, sizeof er_text, "%s", t); win_close(&ER); win_open(&ER, title, 420, 150, true, &M); }
static bool set_startup(int i, int st) {
	if (i < 0 || svcs[i].startup == st) return true;
	char cmd[200], r[2048] = ""; snprintf(cmd, sizeof cmd, "%s %s", st == ST_AUTO ? "auto" : st == ST_DISABLED ? "disable" : "manual", svcs[i].name);
	fprintf(hp_in, "%s\n", cmd); fflush(hp_in); if (!fgets(r, sizeof r, hp_out)) return false;
	if (strncmp(r, "ok", 2)) { char m[2200]; snprintf(m, sizeof m, "Wayhorn could not change the startup type of the %s service on Local Computer.\n\n%s", svcs[i].disp, r + 4); show_error("Services", m); return false; }
	svcs[i].startup = st; return true;
}
static void reload_keep(void) {
	char keep[96] = ""; if (sel >= 0) snprintf(keep, sizeof keep, "%s", svcs[sel].name);
	char pk[96] = ""; if (prop_svc >= 0) snprintf(pk, sizeof pk, "%s", svcs[prop_svc].name);
	load_services(); sort_rows(); sel = prop_svc = -1;
	for (int i = 0; i < n_svcs; i++) { if (!strcmp(svcs[i].name, keep)) sel = i; if (!strcmp(svcs[i].name, pk)) prop_svc = i; }
	if (!P.open) prop_svc = -1;
}
static void open_props(int i) {
	if (i < 0) return;
	if (systemd) systemd_details(&svcs[i]);
	prop_svc = i; prop_tab = 0; prop_startup = svcs[i].startup; prop_dirty = false; combo_open = false;
	char t[256]; snprintf(t, sizeof t, "%s Properties (Local Computer)", svcs[i].disp);
	win_close(&P); win_open(&P, t, 413, 457, true, &M);
}
static void props_apply(void) { if (prop_dirty && set_startup(prop_svc, prop_startup)) prop_dirty = false; }

/* ---------- menus: xdg popups as Vista's ---------- */
enum { A_NONE, A_EXIT, A_START, A_STOP, A_PAUSE, A_RESUME, A_RESTART, A_REFRESH, A_PROPS, A_HELP, A_EXPORT, A_VIEW_EXT, A_VIEW_STD, A_ABOUT, A_TREE };
struct mitem { const char *label; int act; bool sep_before, enabled, bold, radio; };
struct pop { struct wl_surface *surf; struct xdg_surface *xs; struct xdg_popup *xp; struct mitem items[16]; int n, w, h, hov; bool configured; };
static struct pop pop; static bool pop_open; static int open_menu = -1;
#define ITEM_H 22
static int build(int menu, struct mitem *it) {
	int n = 0; bool s = sel >= 0;
#define IT(...) it[n++] = (struct mitem){ __VA_ARGS__ }
	switch (menu) {
	case 0: IT("E&xit", A_EXIT, 0, 1, 0, 0); break;
	case 1: case 9:
		IT("&Start", A_START, 0, can_start(sel), 0, 0); IT("St&op", A_STOP, 0, can_stop(sel), 0, 0); IT("&Pause", A_PAUSE, 0, 0, 0, 0); IT("Resu&me", A_RESUME, 0, 0, 0, 0);
		IT("R&estart", A_RESTART, 0, can_stop(sel), 0, 0); IT("Re&fresh", A_REFRESH, 1, 1, 0, 0); IT("P&roperties", A_PROPS, 1, s, menu == 9, 0); IT("&Help", A_HELP, 1, 1, 0, 0); break;
	case 2: IT("&Extended", A_VIEW_EXT, 0, 1, 0, view_ext); IT("&Standard", A_VIEW_STD, 0, 1, 0, !view_ext); IT("Customi&ze...", A_NONE, 1, 0, 0, 0); break;
	case 3: IT("&Help Topics", A_HELP, 0, 1, 0, 0); IT("&About Microsoft Management Console...", A_ABOUT, 1, 1, 0, 0); break;
	}
#undef IT
	return n;
}
static double row_y(const struct pop *p, int i) { double y = 3; for (int k = 0; k <= i; k++) y += (k ? ITEM_H : 0) + (k && p->items[k].sep_before ? 8 : 0); return y; }
static void paint_pop(struct pop *p) {
	if (!p->configured) return;
	int w = p->w, h = p->h, stride = w * 4; size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-services-menu", MFD_CLOEXEC); if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size); struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buffer_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride); cairo_t *cr = cairo_create(cs);
	cairo_set_source_rgb(cr, 0.59, 0.59, 0.59); cairo_paint(cr); ui_set_face(cr); cairo_rectangle(cr, 1, 1, w - 2, h - 2); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.89, 0.89, 0.89); cairo_rectangle(cr, 28, 1, 1, h - 2); cairo_fill(cr);
	for (int i = 0; i < p->n; i++) {
		struct mitem *m = &p->items[i]; double y = row_y(p, i);
		if (m->sep_before) { cairo_set_source_rgb(cr, 0.86, 0.86, 0.86); cairo_rectangle(cr, 30, y - 5, w - 34, 1); cairo_fill(cr); }
		if (i == p->hov && m->enabled) ui_glass_hover(cr, 3, y, w - 6, ITEM_H, 3, 0);
		if (m->radio) { cairo_set_source_rgb(cr, 0.10, 0.14, 0.48); cairo_new_path(cr); cairo_arc(cr, 14, y + 11, 3.2, 0, 2 * M_PI); cairo_fill(cr); }
		double tc = m->enabled ? 0 : 0.54; ui_text_mn(cr, m->bold ? ui_font_bold : ui_font, m->label, 36, y + 3, w - 50, 0, tc, tc, tc, 1, false);
	}
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(p->surf, wb, 0, 0); wl_surface_damage_buffer(p->surf, 0, 0, w, h); wl_surface_commit(p->surf);
}
static void close_pop(void) { if (!pop_open) return; xdg_popup_destroy(pop.xp); xdg_surface_destroy(pop.xs); wl_surface_destroy(pop.surf); pop_open = false; open_menu = -1; if (ptr_surf == pop.surf) ptr_surf = NULL; }
static void popup_configure(void *d, struct xdg_popup *x, int32_t a, int32_t b, int32_t c, int32_t e) { (void)d; (void)x; (void)a; (void)b; (void)c; (void)e; }
static void popup_done(void *d, struct xdg_popup *x) { (void)d; (void)x; close_pop(); redraw(); }
static const struct xdg_popup_listener popup_listener = { .configure = popup_configure, .popup_done = popup_done };
static void pxs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { struct pop *p = d; xdg_surface_ack_configure(xs, serial); p->configured = true; paint_pop(p); }
static const struct xdg_surface_listener pxs_listener = { pxs_configure };
static void open_pop(int menu, int ax, int ay, int aw, int ah) {
	close_pop(); memset(&pop, 0, sizeof pop);
	pop.n = build(menu, pop.items); if (!pop.n) return;
	int mw = 120; for (int i = 0; i < pop.n; i++) { char pl[96]; int t = ui_text_width(ui_font_bold, ui_strip_mn(pop.items[i].label, pl, sizeof pl)); if (t + 66 > mw) mw = t + 66; }
	pop.w = mw; pop.h = (int)(row_y(&pop, pop.n - 1) + ITEM_H + 3); pop.hov = -1;
	pop.surf = wl_compositor_create_surface(G.compositor); pop.xs = xdg_wm_base_get_xdg_surface(G.wm, pop.surf); xdg_surface_add_listener(pop.xs, &pxs_listener, &pop);
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(G.wm);
	xdg_positioner_set_size(pos, pop.w, pop.h); xdg_positioner_set_anchor_rect(pos, ax, ay, aw > 0 ? aw : 1, ah > 0 ? ah : 1);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT); xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
	pop.xp = xdg_surface_get_popup(pop.xs, M.xs, pos); xdg_positioner_destroy(pos);
	xdg_popup_add_listener(pop.xp, &popup_listener, NULL); xdg_popup_grab(pop.xp, G.seat, last_serial);
	wl_surface_commit(pop.surf); pop_open = true; open_menu = menu;
}
static void spawn_cmd(const char *const av[]) {
	pid_t p = fork();
	if (p == 0) { setsid(); if (fork()) _exit(0); int fd = open("/dev/null", O_RDWR); if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); } execvp(av[0], (char *const *)av); _exit(127); }
	if (p > 0) waitpid(p, NULL, 0);
}
static void do_action(int a) {
	switch (a) {
	case A_EXIT: G.running = false; break;
	case A_START: control(sel, "start"); break;
	case A_STOP: control(sel, "stop"); break;
	case A_RESTART: control(sel, "restart"); break;
	case A_REFRESH: reload_keep(); break;
	case A_PROPS: open_props(sel); break;
	case A_HELP: { const char *av[] = { "wayhorn-help", "Services", NULL }; spawn_cmd(av); break; }
	case A_VIEW_EXT: view_ext = 1; break;
	case A_VIEW_STD: view_ext = 0; break;
	case A_ABOUT: if (system("wayhorn-dialog --about 'Wayhorn Services' --icon wayhorn-services --text='A recreation of the Services console of Windows Vista (services.msc), for the services of the init system of this computer.' >/dev/null 2>&1 &")) {} break;
	default: break;
	}
	snprintf(status_text, sizeof status_text, "%s", "");
}

/* ---------- input ---------- */
static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) { if (xkb_st) xkb_state_unref(xkb_st); if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0); xkb_st = xkb_state_new(xkb_map); munmap(map, size); } }
	close(fd);
}
static struct wl_surface *kb_surf;
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)keys; last_serial = s; kb_surf = sf; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp); }
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; (void)r; (void)del; }
static void select_row(int k) {
	if (k < 0) k = 0; if (k >= n_svcs) k = n_svcs - 1; if (k < 0) return;
	sel = order[k]; int nv = rows_vis(); if (k < top_row) top_row = k; if (k >= top_row + nv) top_row = k - nv + 1;
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)time; last_serial = serial;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	bool alt = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;
	if (kb_surf == ER.s && ER.open) { if (sym == XKB_KEY_Return || sym == XKB_KEY_Escape) win_close(&ER); redraw(); return; }
	if (kb_surf == P.s && P.open) {
		if (sym == XKB_KEY_Escape) { if (combo_open) combo_open = false; else win_close(&P); }
		else if (sym == XKB_KEY_Return) { if (combo_open) combo_open = false; else { props_apply(); win_close(&P); } }
		else if (sym == XKB_KEY_Tab && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0) prop_tab = (prop_tab + 1) % 3;
		redraw(); return;
	}
	if (pop_open) { if (sym == XKB_KEY_Escape) close_pop(); redraw(); return; }
	int r = sel >= 0 ? row_of(sel) : -1;
	if (alt && (sym == XKB_KEY_a || sym == XKB_KEY_A)) open_pop(1, (int)menu_x[1] - 2, 1, 40, MENU_H - 2);
	else if (alt && (sym == XKB_KEY_f || sym == XKB_KEY_F)) open_pop(0, (int)menu_x[0] - 2, 1, 40, MENU_H - 2);
	else if (alt && (sym == XKB_KEY_v || sym == XKB_KEY_V)) open_pop(2, (int)menu_x[2] - 2, 1, 40, MENU_H - 2);
	else if (alt && (sym == XKB_KEY_Return)) open_props(sel);
	else if (sym == XKB_KEY_Down) select_row(r + 1);
	else if (sym == XKB_KEY_Up) select_row(r < 0 ? 0 : r - 1);
	else if (sym == XKB_KEY_Next) select_row(r + rows_vis());
	else if (sym == XKB_KEY_Prior) select_row(r - rows_vis());
	else if (sym == XKB_KEY_Home) select_row(0);
	else if (sym == XKB_KEY_End) select_row(n_svcs - 1);
	else if (sym == XKB_KEY_Return) open_props(sel);
	else if (sym == XKB_KEY_F5) reload_keep();
	else if (sym == XKB_KEY_Menu) { double y = list_y() + COLH + 1 + (r - top_row) * ROW; open_pop(9, (int)list_x() + 40, (int)y, 1, ROW); }
	else if (sym == XKB_KEY_F4 && alt) G.running = false;
	redraw();
}
static const struct wl_keyboard_listener kb_listener = { .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat };
static int hit_any(void) {
	if (ptr_surf == M.s) return hit_main();
	if (ptr_surf == P.s) return hit_props();
	if (ptr_surf == ER.s) return inr(ER.w - 86, ER.h - 32, 75, 23) ? H_ER_OK : -1;
	return -1;
}
static void status_for(int h) {
	status_text[0] = 0;
	if (sel < 0) return;
	const char *v = h == H_TB0 + 8 ? "Start" : h == H_TB0 + 9 ? "Stop" : h == H_TB0 + 11 ? "Restart" : NULL;
	if (v) snprintf(status_text, sizeof status_text, "%s service %s on Local Computer", v, svcs[sel].disp);
}
static void pop_hover_at(double y) {
	int row = -1; for (int i = 0; i < pop.n; i++) { double ry = row_y(&pop, i); if (y >= ry && y < ry + ITEM_H) row = i; }
	if (row != pop.hov) {
		pop.hov = row; paint_pop(&pop);
		const char *v = row >= 0 && pop.items[row].enabled ? (pop.items[row].act == A_START ? "Start" : pop.items[row].act == A_STOP ? "Stop" : pop.items[row].act == A_RESTART ? "Restart" : NULL) : NULL;
		status_text[0] = 0; if (v && sel >= 0) snprintf(status_text, sizeof status_text, "%s service %s on Local Computer", v, svcs[sel].disp);
		paint(&M, draw_main);
	}
}
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; last_serial = s; ptr_surf = sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); if (pop_open && sf == pop.surf) pop_hover_at(py); else { hover = hit_any(); redraw(); } }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; if (sf == ptr_surf) ptr_surf = NULL; hover = -1; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (pop_open && ptr_surf == pop.surf) { pop_hover_at(py); return; }
	int h = hit_any();
	if (pop_open && open_menu >= 0 && open_menu < 4 && h >= H_MENU0 && h < H_MENU0 + 4 && h - H_MENU0 != open_menu) { int m = h - H_MENU0; open_pop(m, (int)menu_x[m] - 2, 1, 40, MENU_H - 2); }
	if (h != hover) { hover = h; status_for(h); redraw(); }
}
static double last_click; static int last_click_row = -1;
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)t; last_serial = serial;
	bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (pop_open && ptr_surf == pop.surf) {
		if (!down && pop.hov >= 0 && pop.items[pop.hov].enabled) { int a = pop.items[pop.hov].act; close_pop(); do_action(a); redraw(); }
		return;
	}
	mouse_down = down && button == BTN_LEFT;
	int h = hit_any();
	if (button == BTN_RIGHT && down && ptr_surf == M.s && h >= H_ROW0) { sel = h - H_ROW0; redraw(); open_pop(9, (int)px, (int)py, 1, 1); return; }
	if (button != BTN_LEFT) return;
	if (down) {
		press = h;
		if (ptr_surf == M.s) {
			if (h >= H_MENU0 && h < H_MENU0 + 4) { int m = h - H_MENU0; if (open_menu == m) close_pop(); else open_pop(m, (int)menu_x[m] - 2, 1, 40, MENU_H - 2); press = -1; }
			else if (h >= H_ROW0) {
				int i = h - H_ROW0; double now = now_ms_d();
				if (i == last_click_row && now - last_click < ui_double_click_ms()) { open_props(i); last_click_row = -1; }
				else { sel = i; last_click = now; last_click_row = i; }
				press = -1;
			} else if (h >= H_COL0 && h < H_COL0 + 5) { int c = h - H_COL0; if (sort_col == c) sort_desc = !sort_desc; else { sort_col = c; sort_desc = false; } sort_rows(); press = -1; }
			else if (h == H_TAB_EXT || h == H_TAB_STD) { view_ext = h == H_TAB_EXT; press = -1; }
			else if (h == H_SCROLL) { int nv = rows_vis(); top_row = py < list_y() + (list_bottom() - list_y()) / 2 ? (top_row - nv > 0 ? top_row - nv : 0) : (top_row + nv < n_svcs - nv ? top_row + nv : n_svcs - nv); press = -1; }
		} else if (ptr_surf == P.s) {
			if (h >= H_P_TAB0 && h < H_P_TAB0 + 3) { prop_tab = h - H_P_TAB0; combo_open = false; press = -1; }
			else if (h == H_P_COMBO) { combo_open = !combo_open; press = -1; }
			else if (h >= H_P_COMBO_ROW && h < H_P_COMBO_ROW + 3) { prop_startup = h - H_P_COMBO_ROW; prop_dirty = prop_startup != svcs[prop_svc].startup; combo_open = false; press = -1; }
		}
	} else {
		if (press >= 0 && press == h) {
			if (press >= H_TB0 && press < H_TB0 + NTB) {
				int act = tb[press - H_TB0].act;
				if (act == 10) control(sel, "start"); else if (act == 11) control(sel, "stop"); else if (act == 13) control(sel, "restart");
				else if (act == 1) open_props(sel); else if (act == 2) reload_keep(); else if (act == 4) do_action(A_HELP);
			}
			else if (press == H_LINK_START) control(sel, "start"); else if (press == H_LINK_STOP) control(sel, "stop"); else if (press == H_LINK_RESTART) control(sel, "restart");
			else if (press == H_P_START) control(prop_svc, "start"); else if (press == H_P_STOP) control(prop_svc, "stop");
			else if (press == H_P_OK) { props_apply(); win_close(&P); }
			else if (press == H_P_CANCEL) win_close(&P);
			else if (press == H_P_APPLY) props_apply();
			else if (press == H_ER_OK) win_close(&ER);
		}
		press = -1;
	}
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (a != WL_POINTER_AXIS_VERTICAL_SCROLL || ptr_surf != M.s) return;
	int nv = rows_vis(); top_row += wl_fixed_to_double(v) > 0 ? 3 : -3;
	if (top_row > n_svcs - nv) top_row = n_svcs - nv; if (top_row < 0) top_row = 0; redraw();
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
	.axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete };
static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) { G.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(G.pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) { G.keyboard = wl_seat_get_keyboard(seat); wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };
static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) { G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(G.seat, &seat_listener, NULL); }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static cairo_surface_t *png(const char *rel) {
	char p[1200]; snprintf(p, sizeof p, "%s/%s", ui_assets_dir(), rel);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
	return s;
}
static cairo_surface_t *cut(cairo_surface_t *strip, int i) {         /* one 16 px picture of a toolbar strip */
	if (!strip) return NULL; cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 16, 16); cairo_t *c = cairo_create(o);
	cairo_set_source_surface(c, strip, -16 * i, 0); cairo_paint(c); cairo_destroy(c); return o;
}
int main(int argc, char **argv) {
	if (argc > 1 && !strcmp(argv[1], "--helper")) return helper_main();
	signal(SIGPIPE, SIG_IGN);
	ui_init(); ui_dark_text(true);
	if (!helper_start()) return 1;                        /* the UAC said no (or there is no pkexec): as Vista, it does not open */
	ic_gear16 = png("services/gear.png");
	cairo_surface_t *strip = png("services/mmc_toolbar.png"), *acts = png("services/actions.png");
	for (int i = 0; i < 19; i++) ic_mmc[i] = cut(strip, i);
	for (int i = 0; i < 4; i++) ic_act[i] = cut(acts, i);
	for (int i = 0; i < 19; i++) ic_mmc_g[i] = greyed(ic_mmc[i]);
	for (int i = 0; i < 4; i++) ic_act_g[i] = greyed(ic_act[i]);
	load_services(); sort_rows();
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display); wl_registry_add_listener(reg, &reg_listener, NULL); wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);
	win_open(&M, "Services", 803, 563, false, NULL);
	G.running = true; int lw = 0, lh = 0;
	while (G.running) {
		wl_display_flush(G.display);
		if (!wl_loop_prepare(G.display)) break;
		struct pollfd pf = { wl_display_get_fd(G.display), POLLIN, 0 };
		if (poll(&pf, 1, SC.open ? 40 : 500) > 0) wl_display_read_events(G.display); else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		if (M.w != lw || M.h != lh) { lw = M.w; lh = M.h; paint(&M, draw_main); }
		if (SC.open) {
			if (sc_done && now_ms_d() - sc_t0 > 700) {           /* the box stays a moment, as Vista's does */
				sc_done = 0; win_close(&SC);
				if (sc_err[0]) { char m[2400]; snprintf(m, sizeof m, "Wayhorn could not %s the %s service on Local Computer.\n\n%s", sc_verb, svcs[sc_svc].disp, sc_err); show_error("Services", m); }
				reload_keep(); redraw();
			} else paint(&SC, draw_sc);
		}
	}
	if (hp_in) { fclose(hp_in); hp_in = NULL; if (hp_pid > 0) waitpid(hp_pid, NULL, 0); }
	return 0;
}
