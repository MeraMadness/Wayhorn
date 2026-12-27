/* wayhorn-network: the network flyout. Shows the current connection and whether
 * it has Internet access, lists nearby Wi-Fi networks (click to connect) and
 * links to the connection editor. Data comes from nmcli. Below the Wi-Fi, "Dial-up and VPN" as Vista's "Connect to a
 * network": NetworkManager's VPN and WireGuard connections, and Tailscale when it is installed; a click connects or
 * disconnects.
 * Usage: wayhorn-network [anchor_x] */
#define _GNU_SOURCE
#include <cairo.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "overlay.h"
#include "ui.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#define BAR_H   30
#define FW      308
#define ROW_H   26
#define MAX_NETS 6

enum kind { K_NONE, K_FLYOUT, K_NET, K_VPN, K_CONNECT, K_CENTER };

struct net { char ssid[96]; int signal; bool secure, in_use; };
struct hit { enum kind k; int idx; struct rect r; };

static struct svgfile svg_dialog, svg_item;
static bool have_dialog, have_item;
static double anchor_x = -1;

static char active_name[128];
static char active_type[32];
static bool connected, has_internet, has_wifi;
static struct net nets[MAX_NETS];
static int n_nets;
#define MAX_VPN 4
static struct vpn { char name[96]; bool on, tailscale; } vpns[MAX_VPN];
static int n_vpns;
static struct hit hits[24];
static int n_hits;
static struct hit hover;
static double px = -1, py = -1;
static int ticks;

static bool inside(struct rect r, double x, double y) {
	return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/* ---------- nmcli ---------- */

/* split one "-t" line on unescaped ':' (nmcli escapes literal colons as "\:") */
static int split_fields(char *line, char **out, int max) {
	int n = 0;
	char *w = line, *start = line;
	for (char *r = line; ; r++) {
		if (*r == '\\' && r[1]) { *w++ = *++r; continue; }
		if (*r == ':' || *r == 0) {
			bool end = *r == 0;
			*w++ = 0;
			if (n < max) out[n++] = start;
			start = w;
			if (end) break;
			continue;
		}
		*w++ = *r;
	}
	return n;
}

static FILE *run(const char *cmd) { return popen(cmd, "r"); }

static void load_state(void) {
	char line[512], *f[8];
	connected = has_internet = has_wifi = false;
	active_name[0] = active_type[0] = 0;
	n_nets = 0; n_vpns = 0;

	FILE *p = run("nmcli -t -f NAME,TYPE,ACTIVE connection show 2>/dev/null");   /* the VPNs, connected or not */
	if (p) {
		while (fgets(line, sizeof line, p) && n_vpns < MAX_VPN) {
			line[strcspn(line, "\n")] = 0;
			int n = split_fields(line, f, 8);
			if (n >= 3 && (!strcmp(f[1], "vpn") || !strcmp(f[1], "wireguard"))) {
				snprintf(vpns[n_vpns].name, sizeof vpns[n_vpns].name, "%s", f[0]);
				vpns[n_vpns].on = !strcmp(f[2], "yes"); vpns[n_vpns].tailscale = false; n_vpns++;
			}
		}
		pclose(p);
	}
	if (n_vpns < MAX_VPN && access("/usr/bin/tailscale", X_OK) == 0 && (p = run("tailscale status --json 2>/dev/null"))) {   /* not NetworkManager's */
		bool known = false, on = false;
		while (fgets(line, sizeof line, p)) if (strstr(line, "\"BackendState\"")) { known = true; on = strstr(line, "\"Running\"") != NULL; break; }
		while (fgets(line, sizeof line, p)) {}
		pclose(p);
		if (known) { snprintf(vpns[n_vpns].name, sizeof vpns[n_vpns].name, "Tailscale"); vpns[n_vpns].on = on; vpns[n_vpns].tailscale = true; n_vpns++; }
	}

	p = run("nmcli -t -f CONNECTIVITY general 2>/dev/null");
	if (p) {
		if (fgets(line, sizeof line, p)) has_internet = !strncmp(line, "full", 4);
		pclose(p);
	}
	p = run("nmcli -t -f NAME,TYPE,DEVICE connection show --active 2>/dev/null");
	if (p) {
		while (fgets(line, sizeof line, p)) {
			line[strcspn(line, "\n")] = 0;
			int n = split_fields(line, f, 8);
			if (n >= 2 && strcmp(f[1], "loopback") && strncmp(f[1], "bridge", 6) &&
					strcmp(f[1], "tun") && strcmp(f[1], "wireguard") && !active_name[0]) {
				snprintf(active_name, sizeof active_name, "%s", f[0]);
				snprintf(active_type, sizeof active_type, "%s", f[1]);
				connected = true;
			}
		}
		pclose(p);
	}
	p = run("nmcli -t -f IN-USE,SSID,SIGNAL,SECURITY dev wifi list --rescan no 2>/dev/null");
	if (p) {
		while (fgets(line, sizeof line, p) && n_nets < MAX_NETS) {
			line[strcspn(line, "\n")] = 0;
			int n = split_fields(line, f, 8);
			if (n < 3 || !f[1][0]) continue;
			has_wifi = true;
			bool dup = false;
			for (int i = 0; i < n_nets; i++) if (!strcmp(nets[i].ssid, f[1])) dup = true;
			if (dup) continue;
			snprintf(nets[n_nets].ssid, sizeof nets[n_nets].ssid, "%s", f[1]);
			nets[n_nets].signal = atoi(f[2]);
			nets[n_nets].secure = n > 3 && f[3][0] && strcmp(f[3], "--");
			nets[n_nets].in_use = f[0][0] == '*';
			n_nets++;
		}
		pclose(p);
	}
}

static void run_async(const char *cmd) {
	if (fork() == 0) {
		setsid();
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
}

/* ---------- drawing ---------- */

static void add_hit(enum kind k, int idx, struct rect r) {
	if (n_hits < 24) hits[n_hits++] = (struct hit){ k, idx, r };
}
static bool is_hover(enum kind k, int idx) { return hover.k == k && hover.idx == idx; }

static void draw_signal(cairo_t *cr, double x, double y, int pct) {
	int bars = pct > 75 ? 4 : pct > 50 ? 3 : pct > 25 ? 2 : 1;
	for (int i = 0; i < 4; i++) {
		double h = 4 + i * 3;
		cairo_rectangle(cr, x + i * 4, y + 12 - h, 3, h);
		if (i < bars) cairo_set_source_rgb(cr, 0.10, 0.45, 0.20);
		else cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.45);
		cairo_fill(cr);
	}
}

static void draw_flyout(cairo_t *cr, int W, int H, void *user) {
	(void)user;
	n_hits = 0;
	int rows = n_nets;
	double list_h = rows ? 24 + rows * ROW_H + 8 : 0;
	double vpn_h = n_vpns ? 24 + n_vpns * ROW_H + 8 : 0;
	double head_h = 78, foot_h = 60;
	double FH = 8 + head_h + list_h + vpn_h + foot_h + 8 + 6;
	double FX = anchor_x >= 0 ? anchor_x - FW / 2.0 : W - FW - 60;
	if (FX > W - FW - 4) FX = W - FW - 4;
	if (FX < 4) FX = 4;
	double FY = H - BAR_H - FH - 2;
	struct rect dlg = { FX, FY, FW, FH };
	add_hit(K_FLYOUT, 0, dlg);

	struct ui_margins m;
	ui_dialog(cr, &svg_dialog, have_dialog, FX, FY, FW, FH, &m);
	if (ui_dark()) { cairo_set_source_rgb(cr, 0.10, 0.10, 0.11); cairo_rectangle(cr, FX + m.l, FY + m.t, FW - m.l - m.r, FH - m.t - m.b); cairo_fill(cr); }   /* dark: the page inside the frame, as the clock's */
	double x0 = FX + m.l + 14, x1 = FX + FW - m.r - 14, y = FY + m.t + 10;

	/* connection summary */
	const char *icon = !connected ? "network-offline" :
		strstr(active_type, "wireless") ? "network-wireless-signal-good" : "network-wired";
	cairo_surface_t *ic = ui_icon(icon, 40);
	if (ic) { cairo_set_source_surface(cr, ic, x0, y + 2); cairo_paint(cr); }
	double tx = x0 + 52;
	ui_text(cr, ui_font, connected ? "Currently connected to:" : "Not connected", tx, y, x1 - tx, 0,
		0.35, 0.35, 0.38, 1, false);
	if (connected) {
		ui_text(cr, ui_font_bold, active_name, tx, y + 17, x1 - tx, 0, 0.05, 0.05, 0.08, 1, false);
		ui_text(cr, ui_font, has_internet ? "Internet access" : "No Internet access", tx, y + 35,
			x1 - tx, 0, 0.35, 0.35, 0.38, 1, false);
	}
	y += head_h - 8;

	/* nearby Wi-Fi */
	if (rows) {
		cairo_set_source_rgba(cr, 0.80, 0.82, 0.85, 1);
		cairo_rectangle(cr, x0, y, x1 - x0, 1);
		cairo_fill(cr);
		ui_text(cr, ui_font_bold, "Wireless networks", x0, y + 5, x1 - x0, 0, 0.15, 0.15, 0.18, 1, false);
		y += 24;
		for (int i = 0; i < rows; i++, y += ROW_H) {
			struct rect rr = { x0 - 4, y, x1 - x0 + 8, ROW_H - 2 };
			add_hit(K_NET, i, rr);
			bool nh = is_hover(K_NET, i), xc = ui_classic();
			if (nh && xc) { ui_set_highlight(cr); cairo_rectangle(cr, rr.x, rr.y, rr.w, rr.h); cairo_fill(cr); }   /* classic: navy row, white text */
			else if (nh) {
				cairo_surface_t *f = have_item ? svg_frame(&svg_item, "hover", (int)rr.w, (int)rr.h) : NULL;
				if (f) { cairo_set_source_surface(cr, f, rr.x, rr.y); cairo_paint(cr); }
				else { cairo_rectangle(cr, rr.x, rr.y, rr.w, rr.h); cairo_set_source_rgba(cr, 0.6, 0.8, 1, 0.5); cairo_fill(cr); }
			}
			draw_signal(cr, x0 + 4, y + 5, nets[i].signal);
			ui_text(cr, nets[i].in_use ? ui_font_bold : ui_font, nets[i].ssid, x0 + 26, y + 4,
				x1 - x0 - 62, 0, nh && xc ? 1 : 0.08, nh && xc ? 1 : 0.08, nh && xc ? 1 : 0.1, 1, false);
			if (nets[i].secure)
				ui_text(cr, ui_font, "Security-enabled", x1 - 96, y + 5, 94, 2, nh && xc ? 1 : 0.45, nh && xc ? 1 : 0.45, nh && xc ? 1 : 0.48, 1, false);
		}
		y += 8;
	}

	/* Dial-up and VPN */
	if (n_vpns) {
		cairo_set_source_rgba(cr, 0.80, 0.82, 0.85, 1);
		cairo_rectangle(cr, x0, y, x1 - x0, 1);
		cairo_fill(cr);
		ui_text(cr, ui_font_bold, "Dial-up and VPN", x0, y + 5, x1 - x0, 0, 0.15, 0.15, 0.18, 1, false);
		y += 24;
		for (int i = 0; i < n_vpns; i++, y += ROW_H) {
			struct rect rr = { x0 - 4, y, x1 - x0 + 8, ROW_H - 2 };
			add_hit(K_VPN, i, rr);
			bool nh = is_hover(K_VPN, i), xc = ui_classic();
			if (nh && xc) { ui_set_highlight(cr); cairo_rectangle(cr, rr.x, rr.y, rr.w, rr.h); cairo_fill(cr); }
			else if (nh) {
				cairo_surface_t *f = have_item ? svg_frame(&svg_item, "hover", (int)rr.w, (int)rr.h) : NULL;
				if (f) { cairo_set_source_surface(cr, f, rr.x, rr.y); cairo_paint(cr); }
				else { cairo_rectangle(cr, rr.x, rr.y, rr.w, rr.h); cairo_set_source_rgba(cr, 0.6, 0.8, 1, 0.5); cairo_fill(cr); }
			}
			cairo_surface_t *vi = ui_icon(vpns[i].on ? "network-vpn" : "network-vpn-disconnected", 16);
			if (!vi) vi = ui_icon("network-vpn", 16);
			if (vi) { cairo_set_source_surface(cr, vi, x0 + 2, y + 4); cairo_paint(cr); }
			double c = nh && xc ? 1 : 0.08;
			ui_text(cr, vpns[i].on ? ui_font_bold : ui_font, vpns[i].name, x0 + 26, y + 4, x1 - x0 - 120, 0, c, c, c + 0.02, 1, false);
			double g = nh && xc ? 1 : 0.45;
			ui_text(cr, ui_font, vpns[i].on ? "Connected" : "Disconnected", x1 - 96, y + 5, 94, 2, g, g, g + 0.03, 1, false);
		}
		y += 8;
	}

	/* footer links */
	double fy = FY + FH - m.b - foot_h;
	bool fxc = ui_classic();
	ui_set_face(cr);
	cairo_rectangle(cr, FX + m.l, fy, FW - m.l - m.r, foot_h + 0.5);
	cairo_fill(cr);
	if (fxc) cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); else cairo_set_source_rgb(cr, 0.867, 0.878, 0.886);   /* classic: an etched line */
	cairo_rectangle(cr, FX + m.l, fy, FW - m.l - m.r, 1);
	cairo_fill(cr);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_rectangle(cr, FX + m.l, fy + 1, FW - m.l - m.r, 1);
	cairo_fill(cr);
	static const char *labels[2] = { "Connect or disconnect", "Network and Sharing Center" };
	static const enum kind kinds[2] = { K_CONNECT, K_CENTER };
	for (int i = 0; i < 2; i++) {
		struct rect lr = { FX + m.l, fy + 6 + i * 24, FW - m.l - m.r, 22 };
		add_hit(kinds[i], 0, lr);
		int tw = fxc ? ui_text(cr, ui_font, labels[i], lr.x, lr.y + 3, lr.w, 1, 0, 0, 0.5, 1, false)
		             : ui_text(cr, ui_font, labels[i], lr.x, lr.y + 3, lr.w, 1, 0.267, 0.396, 0.635, 1, false);
		if (is_hover(kinds[i], 0)) {
			cairo_set_source_rgb(cr, 0.267, 0.396, 0.635);
			cairo_rectangle(cr, lr.x + lr.w / 2 - tw / 2.0, lr.y + 19, tw, 1);
			cairo_fill(cr);
		}
	}

	hover = (struct hit){ K_NONE, 0, {0} };
	for (int i = n_hits - 1; i >= 0; i--)
		if (inside(hits[i].r, px, py)) { hover = hits[i]; break; }
}

/* ---------- input ---------- */

static struct hit pressed;

static void on_motion(double x, double y, void *u) {
	(void)u;
	px = x; py = y;
	struct hit old = hover;
	overlay_redraw();
	if (old.k != hover.k || old.idx != hover.idx) overlay_redraw();
}

static void on_button(bool down, uint32_t button, double x, double y, void *u) {
	(void)u; (void)x; (void)y;
	if (button != BTN_LEFT) return;
	if (down) {
		pressed = hover;
		if (hover.k == K_NONE) overlay_quit();
		return;
	}
	struct hit p = pressed;
	pressed = (struct hit){ K_NONE, 0, {0} };
	if (p.k != hover.k || p.idx != hover.idx) return;
	char cmd[1024];
	switch (p.k) {
	case K_NET: {
		const char *ssid = nets[p.idx].ssid;
		/* shell-quote the SSID */
		char q[256]; size_t j = 0;
		for (const char *s = ssid; *s && j < sizeof q - 4; s++) {
			if (*s == '\'') { q[j++] = '\''; q[j++] = '\\'; q[j++] = '\''; q[j++] = '\''; }
			else q[j++] = *s;
		}
		q[j] = 0;
		snprintf(cmd, sizeof cmd, "nmcli connection up id '%s' || nmcli device wifi connect '%s' || nm-connection-editor", q, q);
		run_async(cmd);
		overlay_quit();
		break;
	}
	case K_VPN: {                                       /* connect or disconnect, as Vista's Connect / Disconnect */
		struct vpn *v = &vpns[p.idx];
		if (v->tailscale) snprintf(cmd, sizeof cmd, "tailscale %s", v->on ? "down" : "up");
		else {
			gchar *q = g_shell_quote(v->name);
			snprintf(cmd, sizeof cmd, "nmcli connection %s id %s", v->on ? "down" : "up", q);
			g_free(q);
		}
		run_async(cmd);
		overlay_quit();
		break;
	}
	case K_CONNECT: case K_CENTER:
		run_async("nm-connection-editor || kcmshell6 kcm_networkmanagement");
		overlay_quit();
		break;
	default: break;
	}
}

static void on_key(xkb_keysym_t sym, const char *utf8, void *u) {
	(void)utf8; (void)u;
	if (sym == XKB_KEY_Escape) overlay_quit();
}

static void on_tick(void *u) {
	(void)u;
	if (++ticks % 5 == 0) load_state();
}

int main(int argc, char **argv) {
	if (argc > 1) anchor_x = atof(argv[1]);
	ui_init(); ui_dark_text(true);
	have_dialog = svg_open(&svg_dialog, "clock/dialog.svg");
	have_item = svg_open(&svg_item, "start/menuitem.svg");
	load_state();
	static const struct overlay_ops ops = {
		.draw = draw_flyout, .motion = on_motion, .button = on_button, .key = on_key, .tick = on_tick,
	};
	return overlay_main("network", "network-flyout", 2, &ops, NULL);
}
