/* battery.h : the battery (from /sys/class/power_supply) with batmeter.dll's texts and icon, and Power Options' plans (shell/pwcpl.c).
 * Shared by the notification area's battery flyout (battery.c) and Windows Mobility Center (mblctr.c). */
#ifndef WAYHORN_BATTERY_H
#define WAYHORN_BATTERY_H
#include <cairo.h>
#include <dirent.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct batinfo { bool has_battery, ac, charging; int pct, mins_left, mins_full; };   /* -1 unknown */
struct planinfo { char plans[12][64], plan_ids[12][32]; int n_plans, plan; };

static int bat_int(const char *path, int def) { FILE *f = fopen(path, "r"); int v = def; if (f) { if (fscanf(f, "%d", &v) != 1) v = def; fclose(f); } return v; }
static void bat_str(const char *path, char *o, size_t n) { FILE *f = fopen(path, "r"); o[0] = 0; if (f) { if (fgets(o, n, f)) o[strcspn(o, "\n")] = 0; fclose(f); } }
static void cfg_path(const char *name, char *o, size_t n) { const char *h = getenv("HOME"); snprintf(o, n, "%s/.config/wayhorn/%s", h ? h : ".", name); }

/* root: "" (tests: a folder holding a made-up /sys) */
static void bat_read(struct batinfo *B, const char *root) {
	char d[600]; snprintf(d, sizeof d, "%s/sys/class/power_supply", root);
	DIR *dd = opendir(d); B->has_battery = false; B->ac = false; B->pct = -1; B->mins_left = B->mins_full = -1; B->charging = false;
	long long e_now = 0, e_full = 0, p_now = 0; bool any_ac = false;
	if (dd) { struct dirent *de;
		while ((de = readdir(dd))) {
			if (de->d_name[0] == '.') continue;
			char p[900], type[32]; snprintf(p, sizeof p, "%s/%s/type", d, de->d_name); bat_str(p, type, sizeof type);
			if (!strcmp(type, "Mains") || !strcmp(type, "USB")) { snprintf(p, sizeof p, "%s/%s/online", d, de->d_name); if (bat_int(p, 0)) B->ac = true; any_ac = true; }
			else if (!strcmp(type, "Battery")) {
				snprintf(p, sizeof p, "%s/%s/scope", d, de->d_name); char scope[32]; bat_str(p, scope, sizeof scope); if (!strcmp(scope, "Device")) continue;   /* a mouse's battery */
				B->has_battery = true;
				char st[32]; snprintf(p, sizeof p, "%s/%s/status", d, de->d_name); bat_str(p, st, sizeof st); if (!strcmp(st, "Charging")) B->charging = true;
				long long en = -1, ef = -1, pn = -1;
				snprintf(p, sizeof p, "%s/%s/energy_now", d, de->d_name); en = bat_int(p, -1); if (en < 0) { snprintf(p, sizeof p, "%s/%s/charge_now", d, de->d_name); en = bat_int(p, -1); }
				snprintf(p, sizeof p, "%s/%s/energy_full", d, de->d_name); ef = bat_int(p, -1); if (ef < 0) { snprintf(p, sizeof p, "%s/%s/charge_full", d, de->d_name); ef = bat_int(p, -1); }
				snprintf(p, sizeof p, "%s/%s/power_now", d, de->d_name); pn = bat_int(p, -1); if (pn < 0) { snprintf(p, sizeof p, "%s/%s/current_now", d, de->d_name); pn = bat_int(p, -1); }
				if (en >= 0 && ef > 0) { e_now += en; e_full += ef; } else { snprintf(p, sizeof p, "%s/%s/capacity", d, de->d_name); int c = bat_int(p, -1); if (c >= 0) { e_now += c; e_full += 100; } }
				if (pn > 0) p_now += pn;
			}
		}
		closedir(dd); }
	if (!any_ac && !B->has_battery) B->ac = true;                 /* a desktop: always "plugged in" */
	if (B->has_battery && e_full > 0) {
		B->pct = (int)(e_now * 100 / e_full); if (B->pct > 100) B->pct = 100;
		if (p_now > 0) { if (B->charging) B->mins_full = (int)((e_full - e_now) * 60 / p_now); else if (!B->ac) B->mins_left = (int)(e_now * 60 / p_now); }
	}
}
static void plans_read(struct planinfo *P) {              /* the three of Vista and the user's */
	static const char *ids[3] = { "balanced", "saver", "high" }, *names[3] = { "Balanced", "Power saver", "High performance" };
	P->n_plans = 3; for (int i = 0; i < 3; i++) { snprintf(P->plan_ids[i], 32, "%s", ids[i]); snprintf(P->plans[i], 64, "%s", names[i]); }
	char p[600], l[300], act[32] = "balanced"; cfg_path("power-plans", p, sizeof p); FILE *f = fopen(p, "r");
	while (f && fgets(l, sizeof l, f)) {
		char id[32], nm[64];
		if (sscanf(l, "active=%31s", act) == 1) continue;
		if (sscanf(l, "plan=%31[^|]|%63[^|]|", id, nm) != 2) continue;
		int k = -1; for (int i = 0; i < P->n_plans; i++) if (!strcmp(P->plan_ids[i], id)) k = i;
		if (k < 0 && P->n_plans < 12) k = P->n_plans++;
		if (k >= 0) { snprintf(P->plan_ids[k], 32, "%s", id); snprintf(P->plans[k], 64, "%s", nm); }
	}
	if (f) fclose(f);
	P->plan = 0; for (int i = 0; i < P->n_plans; i++) if (!strcmp(P->plan_ids[i], act)) P->plan = i;
}

static void bat_text(const struct batinfo *B, char *b, size_t n) {
	if (!B->has_battery) { snprintf(b, n, "%s", B->ac ? "Plugged in and not charging" : "No battery is detected"); return; }
	if (B->ac) {
		if (B->pct >= 100) snprintf(b, n, "Fully charged (100%%)");
		else if (B->charging) snprintf(b, n, "%d%% available (plugged in, charging)", B->pct);
		else snprintf(b, n, "%d%% available (plugged in, not charging)", B->pct);
	} else if (B->mins_left >= 60) snprintf(b, n, "%d hr %02d min (%d%%) remaining", B->mins_left / 60, B->mins_left % 60, B->pct);
	else if (B->mins_left >= 0) snprintf(b, n, "%d min (%d%%) remaining", B->mins_left, B->pct);
	else snprintf(b, n, "%d%% remaining", B->pct);
}
static void bat_icon(cairo_t *cr, const struct batinfo *B, cairo_surface_t *I_battery, double x, double y) {   /* batmeter.dll's 32 px strip: 0-9 green, 10-18 yellow, 19-25 red, 26 empty, 27 none, 30 the plug */
	int f;
	if (!B->has_battery) f = 26;
	else { int p = B->pct < 0 ? 100 : B->pct; if (p > 25) f = (p - 1) / 10; else if (p > 10) f = 10 + (p - 11) * 9 / 15; else f = 19 + p * 6 / 10; if (f > 25) f = 25; if (p > 25 && f > 9) f = 9; }
	if (!I_battery) return;
	cairo_save(cr); cairo_rectangle(cr, x, y, 32, 32); cairo_clip(cr); cairo_set_source_surface(cr, I_battery, x - 32 * f, y); cairo_paint(cr);
	if (B->ac) { cairo_set_source_surface(cr, I_battery, x - 32 * 30, y); cairo_paint(cr); }
	cairo_restore(cr);
}
#endif
