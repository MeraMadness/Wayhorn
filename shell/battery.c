/* wayhorn-battery: the battery meter's flyout (stobject.dll's): what is left, the power plan, More power options. Under the plans, as
 * the desktops of today have it: "Manually block sleep and screen locking" (while $XDG_RUNTIME_DIR/wayhorn-awake exists the compositor,
 * src/power.c, runs no screen saver, lock, screen off or sleep; gone at log on) and the programs that block sleep now.
 * Usage: wayhorn-battery [anchor_x] */
#define _GNU_SOURCE
#include <gio/gio.h>
#include <linux/input-event-codes.h>
#include <sys/wait.h>
#include <unistd.h>

#include "overlay.h"
#include "ui.h"
#include "battery.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#define BAR_H 30
#define FW    252
#define ROW   21
#define FOOT  32

enum { H_NONE, H_IN, H_AWAKE, H_MORE, H_PIN, H_PLAN };
static struct svgfile svg_dialog; static bool have_dialog;
static double anchor_x = -1;
static int hover, press;
static bool pinned, awake;
static struct batinfo B; static struct planinfo P; static cairo_surface_t *strip;
static struct { char text[260]; } blk[3]; static int n_blk;
static struct rect r_fly, r_awake, r_more, r_pin, r_plan[12];

static bool in(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
static void awake_path(char *o, size_t n) { const char *rt = getenv("XDG_RUNTIME_DIR"); snprintf(o, n, "%s/wayhorn-awake", rt ? rt : "/tmp"); }

/* the programs holding a "block" lock on sleep or idle at logind (elogind or systemd) */
static void read_blockers(void) {
	static GDBusConnection *bus; static bool tried; n_blk = 0;
	const char *fake = getenv("WAYHORN_FAKE_BLOCKER");                /* tests */
	if (fake) { snprintf(blk[n_blk++].text, sizeof blk[0].text, "%s", fake); return; }
	if (!tried) { tried = true; bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL); }
	if (!bus) return;
	GVariant *r = g_dbus_connection_call_sync(bus, "org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager", "ListInhibitors",
		NULL, G_VARIANT_TYPE("(a(ssssuu))"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 400, NULL, NULL);
	if (!r) return;
	GVariantIter *it; const char *what, *who, *why, *mode; guint32 uid, pid;
	g_variant_get(r, "(a(ssssuu))", &it);
	while (n_blk < 3 && g_variant_iter_next(it, "(&s&s&s&suu)", &what, &who, &why, &mode, &uid, &pid))
		if (g_str_has_prefix(mode, "block") && (strstr(what, "sleep") || strstr(what, "idle")))
			snprintf(blk[n_blk++].text, sizeof blk[0].text, why[0] ? "%.80s is blocking sleep (%.120s)" : "%.80s is blocking sleep", who, why);
	g_variant_iter_free(it); g_variant_unref(r);
}
static void refresh(void) {
	const char *root = getenv("WAYHORN_MBLCTR_SYS"); bat_read(&B, root ? root : ""); plans_read(&P); read_blockers();
	char p[600]; awake_path(p, sizeof p); awake = access(p, F_OK) == 0;
}

/* text over as many lines as it needs (three at most); its height */
static double para(cairo_t *cr, const char *t, double x, double y, double w, bool paint) {
	char line[300] = ""; double h = 0; int n = 0; const char *p = t;
	while (*p) {
		size_t k = strcspn(p, " "); char next[300];
		snprintf(next, sizeof next, "%s%s%.*s", line, line[0] ? " " : "", (int)k, p);
		if (line[0] && n < 2 && ui_text_width(ui_font, next) > w) {
			if (paint) ui_text(cr, ui_font, line, x, y + h, w, 0, 0, 0, 0, 1, false);
			h += 15; n++; snprintf(line, sizeof line, "%.*s", (int)k, p);
		} else snprintf(line, sizeof line, "%s", next);
		p += k; while (*p == ' ') p++;
	}
	if (line[0]) { if (paint) ui_text(cr, ui_font, line, x, y + h, w, 0, 0, 0, 0, 1, false); h += 15; }
	return h;
}
static void rule(cairo_t *cr, double x, double y, double w) { cairo_set_source_rgb(cr, 0.84, 0.86, 0.89); cairo_rectangle(cr, x, y, w, 1); cairo_fill(cr); }

static void draw_pin(cairo_t *cr, double cx, double cy) {
	cairo_save(cr); cairo_translate(cr, cx, cy); cairo_rotate(cr, pinned ? 0 : 0.6);   /* upright when pinned, as in the volume flyout */
	if (pinned) cairo_set_source_rgb(cr, 0.12, 0.40, 0.80); else if (hover == H_PIN) cairo_set_source_rgb(cr, 0.20, 0.30, 0.45); else cairo_set_source_rgb(cr, 0.35, 0.40, 0.46);
	cairo_rectangle(cr, -3, -6, 6, 7); cairo_fill(cr); cairo_rectangle(cr, -5, 1, 10, 2); cairo_fill(cr);
	cairo_move_to(cr, 0, 3); cairo_line_to(cr, 0, 8); cairo_set_line_width(cr, 1.2); cairo_stroke(cr);
	cairo_restore(cr);
}
#define AWAKE_TXT "Manually block sleep and screen locking"
static void draw(cairo_t *cr, int W, int H, void *u) {
	(void)u; char head[160]; bat_text(&B, head, sizeof head);
	double tw = FW - 16 - 24, hh = para(cr, head, 0, 0, FW - 16 - 68, false), ah = para(cr, AWAKE_TXT, 0, 0, tw - 20, false), bh = 0;
	if (hh < 32) hh = 32;
	for (int i = 0; i < n_blk; i++) bh += para(cr, blk[i].text, 0, 0, tw - 20, false) + 6;
	double top = 14 + hh + 12, plans = 10 + 20 + P.n_plans * ROW + 6, block = 10 + ah + 10 + bh;
	double FH = 16 + top + plans + block + FOOT;
	double x = anchor_x >= 0 ? anchor_x - FW / 2.0 : W - FW - 60;
	if (x > W - FW - 4) x = W - FW - 4;
	if (x < 4) x = 4;
	double y = H - BAR_H - FH - 2; x = (int)x; y = (int)y;
	struct rect old = r_fly; r_fly = (struct rect){ x, y, FW, FH };
	if (pinned && old.h != FH) overlay_set_input_rect((int)x, (int)y, FW, (int)FH);
	struct ui_margins m; ui_dialog(cr, &svg_dialog, have_dialog, x, y, FW, FH, &m);
	if (ui_dark()) { cairo_set_source_rgb(cr, 0.10, 0.10, 0.11); cairo_rectangle(cr, x + m.l, y + m.t, FW - m.l - m.r, FH - m.t - m.b); cairo_fill(cr); }   /* the dialog picture is white inside */
	double ix = x + m.l, iw = FW - m.l - m.r, cy = y + m.t; bool xc = ui_classic();

	bat_icon(cr, &B, strip, ix + 12, cy + 14);
	double th = para(cr, head, 0, 0, FW - 16 - 68, false);
	para(cr, head, ix + 56, cy + 14 + (hh - th) / 2, FW - 16 - 68, true);
	cy += top; rule(cr, ix, cy, iw);

	ui_text(cr, ui_font, "Select a power plan:", ix + 12, cy + 10, tw, 0, 0, 0, 0, 1, false);
	for (int i = 0; i < P.n_plans; i++) {
		double ry = cy + 30 + i * ROW; r_plan[i] = (struct rect){ ix + 12, ry, tw, ROW };
		ui_radio(cr, ix + 14, ry + 4, i == P.plan, true, hover == H_PLAN + i, press == H_PLAN + i);
		ui_text(cr, ui_font, P.plans[i], ix + 34, ry + 3, tw - 22, 0, 0, 0, 0, 1, false);
	}
	cy += plans; rule(cr, ix, cy, iw);

	r_awake = (struct rect){ ix + 12, cy + 8, tw, ah + 4 };
	ui_checkbox(cr, ix + 14, cy + 11, awake, true, hover == H_AWAKE, press == H_AWAKE);
	para(cr, AWAKE_TXT, ix + 34, cy + 10, tw - 20, true);
	double by = cy + 10 + ah + 8;
	for (int i = 0; i < n_blk; i++) {
		cairo_surface_t *ic = ui_icon("dialog-information", 16);
		if (ic) { cairo_set_source_surface(cr, ic, ix + 13, by); cairo_paint(cr); }
		by += para(cr, blk[i].text, ix + 34, by, tw - 20, true) + 6;
	}
	cy += block;

	ui_set_face(cr); cairo_rectangle(cr, ix, cy, iw, FOOT); cairo_fill(cr); rule(cr, ix, cy, iw);
	const char *more = "More power options"; int mw = ui_text_width(ui_font, more);
	r_more = (struct rect){ ix + (iw - mw) / 2, cy + 8, mw, 18 };
	if (xc) ui_text(cr, ui_font, more, r_more.x, r_more.y, mw + 4, 0, 0, 0, 0.5, 1, false);
	else ui_text(cr, ui_font, more, r_more.x, r_more.y, mw + 4, 0, 0.0, 0.40, 0.80, 1, false);
	if (hover == H_MORE) { cairo_set_source_rgb(cr, 0.0, 0.40, 0.80); cairo_rectangle(cr, r_more.x, r_more.y + 15, mw, 1); cairo_fill(cr); }
	r_pin = (struct rect){ ix + iw - 26, cy + 5, 24, 22 }; draw_pin(cr, r_pin.x + 12, r_pin.y + 11);
}

/* ---------- input ---------- */
static int at(double x, double y) {
	for (int i = 0; i < P.n_plans; i++) if (in(r_plan[i], x, y)) return H_PLAN + i;
	return in(r_awake, x, y) ? H_AWAKE : in(r_more, x, y) ? H_MORE : in(r_pin, x, y) ? H_PIN : in(r_fly, x, y) ? H_IN : H_NONE;
}
static void run(const char *const av[]) {
	pid_t p = fork();
	if (p == 0) { setsid(); if (fork()) _exit(0); execvp(av[0], (char *const *)av); _exit(127); }
	if (p > 0) waitpid(p, NULL, 0);
}
static void act(int h) {
	if (h >= H_PLAN) {
		int i = h - H_PLAN; if (i >= P.n_plans || i == P.plan) return;
		const char *av[] = { "wayhorn-explorer", "--power-plan", P.plan_ids[i], NULL }; run(av); P.plan = i;
	} else if (h == H_AWAKE) {
		char p[600]; awake_path(p, sizeof p);
		if (awake) unlink(p); else { FILE *f = fopen(p, "w"); if (f) fclose(f); }
		awake = access(p, F_OK) == 0;
	} else if (h == H_MORE) { const char *av[] = { "wayhorn-explorer", "--power", NULL }; run(av); overlay_quit(); }
	else if (h == H_PIN) {
		pinned = !pinned;
		if (pinned) overlay_set_input_rect((int)r_fly.x, (int)r_fly.y, (int)r_fly.w, (int)r_fly.h); else overlay_set_input_rect(0, 0, 0, 0);
		overlay_set_keyboard(!pinned);
	}
}
static void on_motion(double x, double y, void *u) { (void)u; int h = at(x, y); if (h != hover) { hover = h; overlay_redraw(); } }
static void on_button(bool down, uint32_t b, double x, double y, void *u) {
	(void)u; if (b != BTN_LEFT) return;
	int h = at(x, y);
	if (down) { if (h == H_NONE) { if (!pinned) overlay_quit(); return; } press = h; }
	else { int was = press; press = 0; if (was == h) act(h); }
	overlay_redraw();
}
static void on_key(xkb_keysym_t sym, const char *t, void *u) {
	(void)t; (void)u;
	if (sym == XKB_KEY_Escape) overlay_quit();
	else if (sym == XKB_KEY_Up && P.plan > 0) act(H_PLAN + P.plan - 1);
	else if (sym == XKB_KEY_Down && P.plan < P.n_plans - 1) act(H_PLAN + P.plan + 1);
	else if (sym == XKB_KEY_space) act(H_AWAKE);
	else return;
	overlay_redraw();
}
static void on_tick(void *u) { (void)u; int plan = P.plan; static int hold; refresh(); if (plan != P.plan && hold++ < 3) P.plan = plan; else hold = 0; }   /* the chosen plan is written a moment later */

int main(int argc, char **argv) {
	if (argc > 1) anchor_x = atof(argv[1]);
	ui_init(); ui_dark_text(true);
	have_dialog = svg_open(&svg_dialog, "clock/dialog.svg");
	char p[700]; snprintf(p, sizeof p, "%s/mblctr/battery.png", ui_assets_dir());
	strip = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(strip) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(strip); strip = NULL; }
	refresh();
	static const struct overlay_ops ops = { .draw = draw, .motion = on_motion, .button = on_button, .key = on_key, .tick = on_tick };
	return overlay_main("battery", "battery-flyout", 2, &ops, NULL);
}
