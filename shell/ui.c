#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <sys/wait.h>
#include <limits.h>
#include <fontconfig/fontconfig.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <math.h>
#include <time.h>

#include "ui.h"

const char *ui_assets_dir(void) {
	const char *d = getenv("WAYHORN_ASSETS");
	return d ? d : "local-assets/wayhorn";
}

const char *ui_font = "Segoe UI 9";
const char *ui_font_bold = "Segoe UI Bold 9";

void ui_init(void) {
	char path[1024];
	static const char *files[] = { "segoeui.ttf", "segoeuib.ttf", "segoeuii.ttf" };
	bool ok = false;
	for (unsigned i = 0; i < sizeof files / sizeof *files; i++) {
		snprintf(path, sizeof path, "%s/%s", ui_assets_dir(), files[i]);
		if (FcConfigAppFontAddFile(NULL, (const FcChar8 *)path)) ok = true;
	}
	if (!ok) { ui_font = "Sans 9"; ui_font_bold = "Sans Bold 9"; }
}

/* ---------- SVG ---------- */

bool svg_open(struct svgfile *s, const char *relpath) {
	char path[1024];
	snprintf(path, sizeof path, "%s/%s", ui_assets_dir(), relpath);
	s->h = rsvg_handle_new_from_file(path, NULL);
	if (!s->h) return false;
	gdouble w, h;
	if (!rsvg_handle_get_intrinsic_size_in_pixels(s->h, &w, &h)) {
		/* no width/height attributes: fall back to the viewBox size */
		gboolean hw, hh, hv;
		RsvgLength lw, lh;
		RsvgRectangle vb;
		rsvg_handle_get_intrinsic_dimensions(s->h, &hw, &lw, &hh, &lh, &hv, &vb);
		if (hv) { w = vb.width; h = vb.height; } else { w = 256; h = 256; }
	}
	s->w = w; s->hgt = h;
	return true;
}

bool svg_element_rect(struct svgfile *s, const char *id, struct rect *r) {
	RsvgRectangle vp = { 0, 0, s->w, s->hgt }, ink, logical;
	if (!rsvg_handle_get_geometry_for_layer(s->h, id, &vp, &ink, &logical, NULL)) return false;
	*r = (struct rect){ logical.x, logical.y, logical.width, logical.height };
	return r->w > 0 && r->h > 0;
}

void svg_draw_element(cairo_t *cr, struct svgfile *s, const char *id,
		struct rect src, struct rect dst) {
	if (dst.w <= 0 || dst.h <= 0 || src.w <= 0 || src.h <= 0) return;
	RsvgRectangle vp = { 0, 0, s->w, s->hgt };
	cairo_save(cr);
	cairo_rectangle(cr, dst.x, dst.y, dst.w, dst.h);
	cairo_clip(cr);
	cairo_translate(cr, dst.x, dst.y);
	cairo_scale(cr, dst.w / src.w, dst.h / src.h);
	cairo_translate(cr, -src.x, -src.y);
	rsvg_handle_render_layer(s->h, cr, id, &vp, NULL);
	cairo_restore(cr);
}

void svg_nine_patch(cairo_t *cr, struct svgfile *s, const char *prefix,
		double x, double y, double w, double h) {
	static const char *names[9] = { "topleft", "top", "topright", "left", "center",
		"right", "bottomleft", "bottom", "bottomright" };
	struct rect src[9];
	char ids[9][96];
	for (int i = 0; i < 9; i++) {
		if (prefix && *prefix) snprintf(ids[i], sizeof ids[i], "#%s-%s", prefix, names[i]);
		else snprintf(ids[i], sizeof ids[i], "#%s", names[i]);
		if (!svg_element_rect(s, ids[i], &src[i])) return;
	}
	double lw = src[0].w, rw = src[2].w, th = src[0].h, bh = src[6].h;
	struct rect dst[9] = {
		{ x, y, lw, th },                        { x + lw, y, w - lw - rw, th },
		{ x + w - rw, y, rw, th },
		{ x, y + th, lw, h - th - bh },          { x + lw, y + th, w - lw - rw, h - th - bh },
		{ x + w - rw, y + th, rw, h - th - bh },
		{ x, y + h - bh, lw, bh },               { x + lw, y + h - bh, w - lw - rw, bh },
		{ x + w - rw, y + h - bh, rw, bh },
	};
	for (int i = 0; i < 9; i++) svg_draw_element(cr, s, ids[i], src[i], dst[i]);
}

struct fcache { struct svgfile *s; char prefix[32]; int w, h; cairo_surface_t *surf; };
static struct fcache fc[64];
static int fc_next;

cairo_surface_t *svg_frame(struct svgfile *s, const char *prefix, int w, int h) {
	if (!prefix) prefix = "";
	for (int i = 0; i < 64; i++)
		if (fc[i].surf && fc[i].s == s && fc[i].w == w && fc[i].h == h &&
				!strcmp(fc[i].prefix, prefix))
			return fc[i].surf;
	struct fcache *e = &fc[fc_next++ % 64];
	if (e->surf) cairo_surface_destroy(e->surf);
	e->surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	e->s = s; e->w = w; e->h = h;
	snprintf(e->prefix, sizeof e->prefix, "%s", prefix);
	cairo_t *cr = cairo_create(e->surf);
	svg_nine_patch(cr, s, prefix, 0, 0, w, h);
	cairo_destroy(cr);
	return e->surf;
}

/* ---------- icons ---------- */

static cairo_surface_t *icon_from_file(const char *path, int size) {
	cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
	cairo_t *cr = cairo_create(out);
	size_t n = strlen(path);
	if (n > 4 && !strcasecmp(path + n - 4, ".png")) {
		cairo_surface_t *img = cairo_image_surface_create_from_png(path);
		if (cairo_surface_status(img) == CAIRO_STATUS_SUCCESS) {
			double iw = cairo_image_surface_get_width(img), ih = cairo_image_surface_get_height(img);
			cairo_scale(cr, size / iw, size / ih);
			cairo_set_source_surface(cr, img, 0, 0);
			cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
			cairo_paint(cr);
			cairo_surface_destroy(img);
			cairo_destroy(cr);
			return out;
		}
		cairo_surface_destroy(img);
	} else {
		RsvgHandle *h = rsvg_handle_new_from_file(path, NULL);
		if (h) {
			RsvgRectangle vp = { 0, 0, size, size };
			rsvg_handle_render_document(h, cr, &vp, NULL);
			g_object_unref(h);
			cairo_destroy(cr);
			return out;
		}
	}
	cairo_destroy(cr);
	cairo_surface_destroy(out);
	return NULL;
}

static char themes[24][512];
static int n_themes;
static bool wh_theme;   /* a Vista-style icon theme was found and goes first */
static int wh_n;        /* how many entries of themes[] belong to it (and its parents) */
static int search_limit = -1;

static void add_theme_dir(const char *path) {
	if (n_themes >= 23 || access(path, R_OK) != 0) return;
	for (int i = 0; i < n_themes; i++) if (!strcmp(themes[i], path)) return;
	snprintf(themes[n_themes++], 512, "%s", path);
}

/* the user's choice: $WAYHORN_ICON_THEME, then ~/.config/wayhorn/icon-theme, then any installed
 * theme whose name contains "vista" or "aero" */
static void find_wh_theme(const char *home, char *out, size_t n) {
	out[0] = 0;
	const char *e = getenv("WAYHORN_ICON_THEME");
	if (e && *e) { snprintf(out, n, "%s", e); return; }
	if (home) {
		char p[512];
		snprintf(p, sizeof p, "%s/.config/wayhorn/icon-theme", home);
		FILE *f = fopen(p, "r");
		if (f) {
			if (fgets(out, (int)n, f)) out[strcspn(out, "\r\n")] = 0; else out[0] = 0;
			fclose(f);
			if (out[0]) return;
		}
	}
	char roots[3][512];
	snprintf(roots[0], 512, "%s/.local/share/icons", home ? home : "");
	snprintf(roots[1], 512, "%s/.icons", home ? home : "");
	snprintf(roots[2], 512, "/usr/share/icons");
	for (int r = 0; r < 3; r++) {
		DIR *d = opendir(roots[r]);
		if (!d) continue;
		struct dirent *de;
		while ((de = readdir(d))) {
			if (de->d_name[0] == '.') continue;
			if (strcasestr(de->d_name, "vista") || strcasestr(de->d_name, "aero")) {
				snprintf(out, n, "%s", de->d_name);
				closedir(d);
				return;
			}
		}
		closedir(d);
	}
}

/* add a theme and, after it, the themes it inherits from */
static void add_theme_named(const char *roots[], int nroots, const char *name, int depth) {
	if (depth > 3) return;
	for (int r = 0; r < nroots; r++) {
		char p[512];
		snprintf(p, sizeof p, "%s/%s", roots[r], name);
		if (access(p, R_OK) != 0) continue;
		add_theme_dir(p);
		char idx[560];
		snprintf(idx, sizeof idx, "%s/index.theme", p);
		FILE *f = fopen(idx, "r");
		if (!f) return;
		char line[1024];
		while (fgets(line, sizeof line, f)) {
			if (strncmp(line, "Inherits=", 9)) continue;
			line[strcspn(line, "\r\n")] = 0;
			for (char *tok = strtok(line + 9, ","); tok; tok = strtok(NULL, ","))
				if (strcmp(tok, "hicolor")) add_theme_named(roots, nroots, tok, depth + 1);
			break;
		}
		fclose(f);
		return;
	}
}

bool ui_wh_theme_active(void) {
	return wh_theme;
}

static void collect_themes(void) {
	if (n_themes) return;
	const char *home = getenv("HOME");
	char name[128] = "";
	if (home) { /* the user's GTK icon theme goes first */
		char p[512];
		snprintf(p, sizeof p, "%s/.config/gtk-3.0/settings.ini", home);
		FILE *f = fopen(p, "r");
		if (f) {
			char line[256];
			while (fgets(line, sizeof line, f)) {
				if (!strncmp(line, "gtk-icon-theme-name=", 20)) {
					snprintf(name, sizeof name, "%s", line + 20);
					name[strcspn(name, "\r\n")] = 0;
				}
			}
			fclose(f);
		}
	}
	static const char *roots[3];
	char hr[512], hi[512];
	if (home) { snprintf(hr, sizeof hr, "%s/.local/share/icons", home); snprintf(hi, sizeof hi, "%s/.icons", home); }
	roots[0] = home ? hr : "/usr/share/icons";
	roots[1] = home ? hi : "/usr/share/icons";
	roots[2] = "/usr/share/icons";
	{ /* a Vista icon theme, when installed, outranks everything */
		char vt[128];
		find_wh_theme(home, vt, sizeof vt);
		if (vt[0]) {
			int before = n_themes;
			add_theme_named(roots, 3, vt, 0);
			wh_theme = n_themes > before;
			wh_n = n_themes;
		}
	}
	if (*name)
		for (int r = 0; r < 3; r++) {
			char p[512];
			snprintf(p, sizeof p, "%s/%s", roots[r], name);
			add_theme_dir(p);
		}
	for (int r = 0; r < 3; r++) {
		char p[512];
		snprintf(p, sizeof p, "%s/hicolor", roots[r]);
		add_theme_dir(p);
	}
	/* hicolor under every XDG data dir (Flatpak exports live here too) */
	{
		const char *xdg = getenv("XDG_DATA_DIRS");
		char *dirs = strdup(xdg && *xdg ? xdg : "/usr/local/share:/usr/share");
		for (char *dir = strtok(dirs, ":"); dir && n_themes < 23; dir = strtok(NULL, ":")) {
			char p[512];
			snprintf(p, sizeof p, "%s/icons/hicolor", dir);
			bool dup = false;
			for (int i = 0; i < n_themes; i++) if (!strcmp(themes[i], p)) dup = true;
			if (!dup && access(p, R_OK) == 0) snprintf(themes[n_themes++], 512, "%s", p);
		}
		free(dirs);
		const char *xh = getenv("XDG_DATA_HOME");
		if (xh && n_themes < 23) {
			char p[512];
			snprintf(p, sizeof p, "%s/icons/hicolor", xh);
			if (access(p, R_OK) == 0) snprintf(themes[n_themes++], 512, "%s", p);
		}
	}
	DIR *d = opendir("/usr/share/icons");
	if (d) {
		struct dirent *e;
		while ((e = readdir(d)) && n_themes < 23) {
			if (e->d_name[0] == '.' || !strcmp(e->d_name, "hicolor") || !strcmp(e->d_name, name))
				continue;
			char p[512];
			snprintf(p, sizeof p, "/usr/share/icons/%s", e->d_name);
			add_theme_dir(p);
		}
		closedir(d);
	}
}

static cairo_surface_t *search_icon(const char *name, int size) {
	collect_themes();
	static const char *cats[] = { "apps", "places", "devices", "mimetypes", "actions",
		"status", "categories", "preferences", "legacy" };
	static const int sizes[] = { 16, 22, 24, 32, 48, 64, 96, 128, 256 };
	char path[1100];
	for (int t = 0; t < (search_limit >= 0 ? search_limit : n_themes); t++) {
		for (unsigned c = 0; c < sizeof cats / sizeof *cats; c++) {
			/* scalable first, then the closest raster sizes */
			static const char *ext[2] = { "svg", "png" };
			for (int e = 0; e < 2; e++) {
				snprintf(path, sizeof path, "%s/scalable/%s/%s.%s", themes[t], cats[c], name, ext[e]);
				if (access(path, R_OK) == 0) { cairo_surface_t *s = icon_from_file(path, size); if (s) return s; }
				snprintf(path, sizeof path, "%s/%s/scalable/%s.%s", themes[t], cats[c], name, ext[e]);
				if (access(path, R_OK) == 0) { cairo_surface_t *s = icon_from_file(path, size); if (s) return s; }
			}
			/* nearest sizes, both "48x48/apps" and "apps/48" layouts */
			int order[9];
			for (int i = 0; i < 9; i++) order[i] = i;
			for (int i = 0; i < 9; i++) for (int j = i + 1; j < 9; j++)
				if (abs(sizes[order[j]] - size) < abs(sizes[order[i]] - size)) {
					int tmp = order[i]; order[i] = order[j]; order[j] = tmp;
				}
			for (int i = 0; i < 9; i++) {
				int sz = sizes[order[i]];
				for (int e = 0; e < 2; e++) {
					snprintf(path, sizeof path, "%s/%dx%d/%s/%s.%s", themes[t], sz, sz, cats[c], name, ext[e]);
					if (access(path, R_OK) == 0) { cairo_surface_t *s = icon_from_file(path, size); if (s) return s; }
					snprintf(path, sizeof path, "%s/%s/%d/%s.%s", themes[t], cats[c], sz, name, ext[e]);
					if (access(path, R_OK) == 0) { cairo_surface_t *s = icon_from_file(path, size); if (s) return s; }
				}
			}
		}
	}
	snprintf(path, sizeof path, "/usr/share/pixmaps/%s.png", name);
	if (access(path, R_OK) == 0) return icon_from_file(path, size);
	snprintf(path, sizeof path, "/usr/share/pixmaps/%s.svg", name);
	if (access(path, R_OK) == 0) return icon_from_file(path, size);
	return NULL;
}

#define IC_MAX 4096 /* All Programs alone wants an icon per installed app; a full cache would re-search the theme on every draw */
struct icache { char name[96]; int size; cairo_surface_t *s; };
static struct icache ic[IC_MAX];
static int ic_n;

cairo_surface_t *ui_icon(const char *name, int size) {
	if (!name || !*name) return NULL;
	for (int i = 0; i < ic_n; i++)
		if (ic[i].size == size && !strcmp(ic[i].name, name)) return ic[i].s;
	cairo_surface_t *s = NULL;
	if (strchr(name, '/')) { /* a file path (absolute or relative), not a theme icon name */
		if (access(name, R_OK) == 0) s = icon_from_file(name, size);
	} else {
		s = search_icon(name, size);
		if (!s) { /* some apps use mixed case ids */
			char lc[96];
			snprintf(lc, sizeof lc, "%s", name);
			for (char *p = lc; *p; p++) *p = tolower((unsigned char)*p);
			if (strcmp(lc, name)) s = search_icon(lc, size);
		}
	}
	if (ic_n < IC_MAX) {
		snprintf(ic[ic_n].name, sizeof ic[ic_n].name, "%s", name);
		ic[ic_n].size = size;
		ic[ic_n++].s = s;
	}
	return s;
}

/* ---------- sounds ---------- */

/* The sound theme: $WAYHORN_SOUND_THEME, else the first installed freedesktop sound theme with "vista"
 * in its name (VistaThemePlasma's "Windows Vista Default" etc.). Sounds are played with paplay. */
static bool find_sound_dir(char *out, size_t n) {
	static char cached[1100];
	static int state; /* 0 unknown, 1 found, -1 none */
	if (state == 0) {
		state = -1;
		const char *home = getenv("HOME"), *want = getenv("WAYHORN_SOUND_THEME");
		char roots[2][512];
		snprintf(roots[0], 512, "%s/.local/share/sounds", home ? home : "");
		snprintf(roots[1], 512, "/usr/share/sounds");
		for (int r = 0; r < 2 && state < 0; r++) {
			if (want && *want) {
				char p[1100];
				snprintf(p, sizeof p, "%s/%s", roots[r], want);
				if (access(p, R_OK) == 0) { snprintf(cached, sizeof cached, "%s", p); state = 1; }
				continue;
			}
			DIR *d = opendir(roots[r]);
			if (!d) continue;
			struct dirent *de;
			char best[1100] = "";
			while ((de = readdir(d))) {
				if (de->d_name[0] == '.' || !strcasestr(de->d_name, "vista")) continue;
				if (!best[0] || strcasestr(de->d_name, "default")) snprintf(best, sizeof best, "%s/%s", roots[r], de->d_name);
			}
			closedir(d);
			if (best[0]) { snprintf(cached, sizeof cached, "%s", best); state = 1; }
		}
	}
	if (state < 0) return false;
	snprintf(out, n, "%s", cached);
	return true;
}

/* Mouse Properties > Buttons > Double-click speed: ~/.config/wayhorn/input "double_click=<ms>" (Vista's default 500), read again
   every few seconds so a change applies without restarting the programs */
int ui_double_click_ms(void) {
	static int ms = 500; static time_t read_at;
	time_t now = time(NULL);
	if (now - read_at < 3) return ms;
	read_at = now; ms = 500;
	const char *h = getenv("HOME"), *xc = getenv("XDG_CONFIG_HOME"); char p[700], l[128];
	if (xc && *xc) snprintf(p, sizeof p, "%s/wayhorn/input", xc); else snprintf(p, sizeof p, "%s/.config/wayhorn/input", h ? h : ".");
	FILE *f = fopen(p, "r"); int v;
	while (f && fgets(l, sizeof l, f)) if (sscanf(l, "double_click=%d", &v) == 1 && v >= 100 && v <= 2000) ms = v;
	if (f) fclose(f);
	return ms;
}

/* ---------- sound events and schemes (Personalization > Sounds) ----------
 * Every event Vista's Sounds tab lists, under its registry name, with the file each scheme plays. "Windows Default" is the
 * AppEvents tree of Vista's default user (Users\Default\NTUSER.DAT on the DVD); Glass and Pearl are the two Ultimate Extras
 * schemes (UltSound.inf of windowssoundschemes-*-setup.exe), installed by tools/extract-ultimate-sounds.sh into
 * win/Media/Schemes. ~/.config/wayhorn/sounds holds the choice:
 *     scheme=default | none | glass | pearl | <name of a scheme saved with Save As>
 *     startup=0|1            play the Windows Startup sound
 *     modified=1             the scheme was changed event by event (the Sounds tab shows "(modified)")
 *     ev.<key>=<file>        the sound picked for one event (empty: no sound)
 * A saved scheme is ~/.config/wayhorn/sound-schemes/<name>, the same ev.<key>=<file> lines. */
static const struct ui_sound_event sound_events[] = {
	{ "SystemAsterisk", "Asterisk", 0, "Windows Error.wav", "Windows Error.wav", "Windows Error.wav" },
	{ "Close", "Close program", 0, NULL, NULL, NULL },
	{ "CriticalBatteryAlarm", "Critical Battery Alarm", 0, "Windows Battery Critical.wav", "Windows Battery Critical.wav", "Windows Battery Critical.wav" },
	{ "SystemHand", "Critical Stop", 0, "Windows Critical Stop.wav", "Windows Critical Stop.wav", "Windows Critical Stop.wav" },
	{ ".Default", "Default Beep", 0, "Windows Ding.wav", "Windows Ding.wav", "Windows Ding.wav" },
	{ "DeviceConnect", "Device Connect", 0, "Windows Hardware Insert.wav", "Windows Hardware Insert.wav", "Windows Hardware Insert.wav" },
	{ "DeviceDisconnect", "Device Disconnect", 0, "Windows Hardware Remove.wav", "Windows Hardware Remove.wav", "Windows Hardware Remove.wav" },
	{ "DeviceFail", "Device Failed to Connect", 0, "Windows Hardware Fail.wav", "Windows Hardware Fail.wav", "Windows Hardware Fail.wav" },
	{ "SystemExclamation", "Exclamation", 0, "Windows Exclamation.wav", "Windows Exclamation.wav", "Windows Exclamation.wav" },
	{ "SystemExit", "Exit Windows", 0, "Windows Shutdown.wav", "Windows Shutdown.wav", "Windows Shutdown.wav" },
	{ "LowBatteryAlarm", "Low Battery Alarm", 0, "Windows Battery Low.wav", "Windows Battery Low.wav", "Windows Battery Low.wav" },
	{ "Maximize", "Maximize", 0, NULL, NULL, "Windows Restore.wav" },
	{ "MenuCommand", "Menu command", 0, NULL, "Windows Menu Command.wav", "Windows Menu Command.wav" },
	{ "MenuPopup", "Menu Pop-up", 0, NULL, NULL, NULL },
	{ "Minimize", "Minimize", 0, NULL, NULL, "Windows Minimize.wav" },
	{ "FaxBeep", "New Fax Notification", 0, "Windows Notify.wav", "Windows Notify.wav", "Windows Notify.wav" },
	{ "MailBeep", "New Mail Notification", 0, "Windows Notify.wav", "Windows Notify.wav", "Windows Notify.wav" },
	{ "Open", "Open program", 0, NULL, NULL, NULL },
	{ "PrintComplete", "Print Complete", 0, NULL, "Windows Print Complete.wav", "Windows Print Complete.wav" },
	{ "AppGPFault", "Program error", 0, NULL, NULL, NULL },
	{ "SystemQuestion", "Question", 0, NULL, "Windows Exclamation.wav", "Windows Exclamation.wav" },
	{ "RestoreDown", "Restore Down", 0, NULL, NULL, "Windows Minimize.wav" },
	{ "RestoreUp", "Restore Up", 0, NULL, NULL, "Windows Restore.wav" },
	{ "CCSelect", "Select", 0, NULL, NULL, NULL },
	{ "ShowBand", "Show Toolbar Band", 0, NULL, NULL, NULL },
	{ "SystemNotification", "System Notification", 0, "Windows Balloon.wav", "Windows Balloon.wav", "Windows Balloon.wav" },
	{ "WindowsLogoff", "Windows Logoff", 0, "Windows Logoff Sound.wav", "Windows Logoff Sound.wav", "Windows Logoff Sound.wav" },
	{ "WindowsLogon", "Windows Logon", 0, "Windows Logon Sound.wav", "Windows Logon Sound.wav", "Windows Logon Sound.wav" },
	{ "WindowsUAC", "Windows User Account Control", 0, "Windows User Account Control.wav", "Windows User Account Control.wav", "Windows User Account Control.wav" },
	{ "BlockedPopup", "Blocked Pop-up Window", 1, NULL, "Windows Pop-up Blocked.wav", "Windows Pop-up Blocked.wav" },
	{ "ActivatingDocument", "Complete Navigation", 1, NULL, NULL, NULL },
	{ "EmptyRecycleBin", "Empty Recycle Bin", 1, "Windows Recycle.wav", "Windows Recycle.wav", "Windows Recycle.wav" },
	{ "FeedDiscovered", "Feed Discovered", 1, NULL, "Windows Feed Discovered.wav", "Windows Feed Discovered.wav" },
	{ "SecurityBand", "Information Bar", 1, NULL, "Windows Information Bar.wav", "Windows Information Bar.wav" },
	{ "MoveMenuItem", "Move Menu Item", 1, NULL, NULL, NULL },
	{ "Navigating", "Start Navigation", 1, "Windows Navigation Start.wav", "Windows Navigation Start.wav", "Windows Navigation Start.wav" },
};
const struct ui_sound_event *ui_sound_events(int *n) { *n = (int)(sizeof sound_events / sizeof *sound_events); return sound_events; }
const char *const ui_sound_groups[2] = { "Windows", "Windows Explorer" };

/* win/Media: the sounds sit beside the stock art. WAYHORN_ASSETS is usually the merged style folder in ~/.cache, whose .wh-base
   link points back at the stock art: go through it first, then try the folder itself */
bool ui_media_dir(char *out, size_t n) {
	char p[1100], r[PATH_MAX];
	snprintf(p, sizeof p, "%s/.wh-base/../win/Media", ui_assets_dir());
	if (access(p, R_OK) != 0) snprintf(p, sizeof p, "%s/../win/Media", ui_assets_dir());
	if (access(p, R_OK) != 0) return false;
	snprintf(out, n, "%s", realpath(p, r) ? r : p);                    /* a plain path: it is written into the settings */
	return true;
}
bool ui_sound_scheme_installed(const char *scheme) {
	char m[1100], p[1300];
	if (!ui_media_dir(m, sizeof m)) return false;
	snprintf(p, sizeof p, "%s/Schemes/%s", m, !strcmp(scheme, "glass") ? "Glass" : "Pearl");
	return access(p, R_OK) == 0;
}
static void sound_cfg_path(char *out, size_t n) { const char *h = getenv("HOME"); snprintf(out, n, "%s/.config/wayhorn/sounds", h ? h : "."); }

/* the value of "<key>=" in a key=value file; false when the line is absent */
static bool cfg_value(const char *path, const char *key, char *out, size_t n) {
	FILE *f = fopen(path, "r");
	if (!f) return false;
	char l[1200]; size_t kl = strlen(key); bool found = false;
	while (fgets(l, sizeof l, f)) {
		l[strcspn(l, "\r\n")] = 0;
		if (!strncmp(l, key, kl) && l[kl] == '=') { snprintf(out, n, "%s", l + kl + 1); found = true; }
	}
	fclose(f);
	return found;
}

/* the file a scheme plays for an event: an absolute path, or "" for none */
bool ui_sound_scheme_file(const char *scheme, const struct ui_sound_event *e, char *out, size_t n) {
	out[0] = 0;
	if (!strcmp(scheme, "none")) return true;
	char m[1100];
	bool builtin = !strcmp(scheme, "default") || !strcmp(scheme, "glass") || !strcmp(scheme, "pearl");
	if (!builtin) {                                                      /* a scheme saved with Save As */
		const char *h = getenv("HOME"); char p[1100], k[96];
		snprintf(p, sizeof p, "%s/.config/wayhorn/sound-schemes/%s", h ? h : ".", scheme);
		snprintf(k, sizeof k, "ev.%s", e->key);
		cfg_value(p, k, out, n);
		return true;
	}
	const char *file = !strcmp(scheme, "glass") ? e->glass : !strcmp(scheme, "pearl") ? e->pearl : e->def;
	if (!file || !ui_media_dir(m, sizeof m)) return true;
	if (!strcmp(scheme, "default")) snprintf(out, n, "%s/%s", m, file);
	else snprintf(out, n, "%s/Schemes/%s/%s", m, !strcmp(scheme, "glass") ? "Glass" : "Pearl", file);
	return true;
}

/* what an event plays now: the file picked for it, else the scheme's; "" for none */
void ui_sound_current(const struct ui_sound_event *e, char *out, size_t n) {
	char cp[700], k[96], scheme[160] = "default";
	sound_cfg_path(cp, sizeof cp);
	snprintf(k, sizeof k, "ev.%s", e->key);
	if (cfg_value(cp, k, out, n)) return;
	cfg_value(cp, "scheme", scheme, sizeof scheme);
	ui_sound_scheme_file(scheme, e, out, n);
}

static pid_t play_file(const char *path) {
	pid_t pid = fork(); /* double fork: no zombie whatever SIGCHLD does here */
	if (pid == 0) {
		if (fork() == 0) { setsid(); execlp("paplay", "paplay", path, (char *)NULL); _exit(127); }
		_exit(0);
	}
	if (pid > 0) waitpid(pid, NULL, 0);
	return pid;
}

/* Before Wayhorn had win/Media it played a freedesktop sound theme with "vista" in its name: still the fallback */
static bool theme_file(const char *file, char *out, size_t n) {
	char dir[1100];
	if (!find_sound_dir(dir, sizeof dir)) return false;
	static const char *sub[] = { "stereo", "og", "." };
	for (int i = 0; i < 3; i++) { snprintf(out, n, "%s/%s/%s", dir, sub[i], file); if (access(out, R_OK) == 0) return true; }
	return false;
}

/* event: a registry name of ui_sound_events ("WindowsLogon", "SystemAsterisk", ".Default", ...) or "Startup".
   The older names ("Ding", "Logon Sound", "Battery Low", ...) still work. Silent with WAYHORN_NO_SOUND. */
static bool sound_path_for(const char *event, char *path, size_t n) {
	const char *off = getenv("WAYHORN_NO_SOUND");
	if (off && *off && strcmp(off, "0")) return false;
	static const char *legacy[][2] = { { "Ding", ".Default" }, { "Logon Sound", "WindowsLogon" }, { "Logoff Sound", "WindowsLogoff" },
		{ "Battery Low", "LowBatteryAlarm" }, { "Battery Critical", "CriticalBatteryAlarm" }, { "Shutdown", "SystemExit" } };
	for (unsigned i = 0; i < sizeof legacy / sizeof *legacy; i++) if (!strcmp(event, legacy[i][0])) event = legacy[i][1];
	char cp[700], v[32];
	sound_cfg_path(cp, sizeof cp);
	if (!strcmp(event, "Startup")) {                                    /* not a scheme event: "Play Windows Startup sound" */
		if (cfg_value(cp, "startup", v, sizeof v) && !strcmp(v, "0")) return false;
		char m[1100];
		if (ui_media_dir(m, sizeof m)) { snprintf(path, n, "%s/Windows Startup.wav", m); if (access(path, R_OK) == 0) return true; }
		return theme_file("Windows Startup.wav", path, n);
	}
	int ne; const struct ui_sound_event *ev = ui_sound_events(&ne), *e = NULL;
	for (int i = 0; i < ne; i++) if (!strcmp(ev[i].key, event)) e = &ev[i];
	if (!e) return false;
	ui_sound_current(e, path, n);
	if (path[0] && access(path, R_OK) == 0) return true;
	if (!path[0]) return false;                                         /* the event is silent in this scheme */
	const char *b = strrchr(path, '/');                                  /* the file is not there: the old sound theme may have it */
	char base[300]; snprintf(base, sizeof base, "%s", b ? b + 1 : path);
	return theme_file(base, path, n);
}
void ui_play_sound(const char *event) {
	char path[1300];
	if (sound_path_for(event, path, sizeof path)) play_file(path);
}
/* the same, but waits (at most max_ms) until the sound has played: logging off and shutting down */
void ui_play_sound_wait(const char *event, int max_ms) {
	char path[1300];
	if (!sound_path_for(event, path, sizeof path)) return;
	pid_t pid = fork();
	if (pid == 0) { execlp("paplay", "paplay", path, (char *)NULL); _exit(127); }
	if (pid < 0) return;
	for (int t = 0; t < max_ms; t += 50) {
		if (waitpid(pid, NULL, WNOHANG) == pid) return;
		usleep(50000);
	}
	kill(pid, SIGTERM); waitpid(pid, NULL, 0);
}

/* Look only in the Vista icon theme (and what it inherits); NULL when there is none or it lacks the icon. */
cairo_surface_t *ui_icon_wh(const char *name, int size) {
	collect_themes();
	if (!wh_theme) return NULL;
	static struct { char name[96]; int size; cairo_surface_t *s; } cache[64];
	static int next;
	for (int i = 0; i < 64; i++)
		if (cache[i].name[0] && cache[i].size == size && !strcmp(cache[i].name, name)) return cache[i].s;
	search_limit = wh_n;
	cairo_surface_t *s = search_icon(name, size);
	search_limit = -1;
	snprintf(cache[next].name, sizeof cache[next].name, "%s", name);
	cache[next].size = size;
	if (cache[next].s) cairo_surface_destroy(cache[next].s);
	cache[next].s = s;
	next = (next + 1) % 64;
	return s;
}

cairo_surface_t *ui_icon_or_app(const char *name, int size) {
	cairo_surface_t *s = ui_icon(name, size);
	if (s) return s;
	char path[1100];
	snprintf(path, sizeof path, "%s/icons/app.png", ui_assets_dir());
	return ui_icon(path, size);
}

/* ---------- text ---------- */

/* parsing a font string is surprisingly costly when a menu draws a few dozen labels per frame */
static PangoFontDescription *font_desc(const char *font) {
	static struct { char name[64]; PangoFontDescription *fd; } cache[8];
	static int n, next;
	for (int i = 0; i < n; i++)
		if (!strcmp(cache[i].name, font)) return cache[i].fd;
	int slot = n < 8 ? n++ : next++ % 8;
	if (cache[slot].fd) pango_font_description_free(cache[slot].fd);
	snprintf(cache[slot].name, sizeof cache[slot].name, "%s", font);
	cache[slot].fd = pango_font_description_from_string(font);
	return cache[slot].fd;
}

/* Vista draws its UI text hinted to the pixel grid (ClearType, 9 pt at 96 dpi): crisp stems, whole-pixel advances. Pango's default is
 * soft, unhinted greyscale text, which is what looked "off". Every layout comes from here so widths and drawing agree. */
static PangoLayout *ui_layout(cairo_t *cr) {
	PangoLayout *layout = pango_cairo_create_layout(cr);
	static cairo_font_options_t *fo; static int fo_smooth = -1;
	int sm = ui_font_smoothing();
	if (!fo || fo_smooth != sm) {                         /* Effects: smoothing off draws aliased text, like Vista with the box unticked */
		if (fo) cairo_font_options_destroy(fo);
		fo = cairo_font_options_create(); cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_FULL); cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_ON);
		cairo_font_options_set_antialias(fo, sm == 0 ? CAIRO_ANTIALIAS_NONE : CAIRO_ANTIALIAS_GRAY);
		fo_smooth = sm;
	}
	PangoContext *ctx = pango_layout_get_context(layout);
	pango_cairo_context_set_font_options(ctx, fo);
	pango_cairo_context_set_resolution(ctx, 96);
	pango_context_changed(ctx);
	return layout;
}

int ui_text(cairo_t *cr, const char *font, const char *text, double x, double y,
		double w, int align, double r, double g, double b, double a, bool shadow) {
	PangoLayout *layout = ui_layout(cr);
	PangoFontDescription *fd = font_desc(font);
	pango_layout_set_font_description(layout, fd);
	pango_layout_set_width(layout, (int)(w * PANGO_SCALE));
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	pango_layout_set_alignment(layout, align == 1 ? PANGO_ALIGN_CENTER :
		align == 2 ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
	pango_layout_set_text(layout, text, -1);
	int lw, lh;
	pango_layout_get_pixel_size(layout, &lw, &lh);
	if (shadow) {
		cairo_set_source_rgba(cr, 0, 0, 0, 0.55 * a);
		cairo_move_to(cr, x + 1, y + 1);
		pango_cairo_show_layout(cr, layout);
	}
	cairo_set_source_rgba(cr, r, g, b, a);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, layout);
	if (r + g + b > 2.4) { cairo_move_to(cr, x, y); pango_cairo_show_layout(cr, layout); }      /* Windows text gamma makes light-on-dark text heavier: a second pass thickens it alike */
	g_object_unref(layout);
	return lw;
}

/* a label with '&' before its mnemonic letter ("&View", "Sort B&y"; "&&" is a literal &): the letter is underlined */
int ui_text_mn(cairo_t *cr, const char *font, const char *text, double x, double y,
		double w, int align, double r, double g, double b, double a, bool shadow) {
	char plain[256];
	int ul = -1, n = 0;
	for (const char *c = text; *c && n < (int)sizeof plain - 1; c++) {
		if (*c == '&') { if (c[1] == '&') { plain[n++] = '&'; c++; } else if (c[1] && ul < 0) ul = n; continue; }
		plain[n++] = *c;
	}
	plain[n] = 0;
	if (ul < 0) return ui_text(cr, font, plain, x, y, w, align, r, g, b, a, shadow);
	PangoLayout *layout = ui_layout(cr);
	pango_layout_set_font_description(layout, font_desc(font));
	pango_layout_set_width(layout, (int)(w * PANGO_SCALE));
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	pango_layout_set_alignment(layout, align == 1 ? PANGO_ALIGN_CENTER : align == 2 ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
	pango_layout_set_text(layout, plain, -1);
	PangoAttrList *al = pango_attr_list_new();
	PangoAttribute *u = pango_attr_underline_new(PANGO_UNDERLINE_SINGLE);
	u->start_index = ul; u->end_index = ul + 1;
	pango_attr_list_insert(al, u);
	pango_layout_set_attributes(layout, al);
	pango_attr_list_unref(al);
	int lw, lh;
	pango_layout_get_pixel_size(layout, &lw, &lh);
	if (shadow) { /* the same faux-bold ui_text gives */
		cairo_set_source_rgba(cr, 0, 0, 0, 0.55 * a);
		cairo_move_to(cr, x + 1, y + 1);
		pango_cairo_show_layout(cr, layout);
	}
	cairo_set_source_rgba(cr, r, g, b, a);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
	return lw;
}

/* the label without its mnemonic markers (for measuring) */
const char *ui_strip_mn(const char *text, char *out, size_t n) {
	size_t k = 0;
	for (const char *c = text; *c && k + 1 < n; c++) {
		if (*c == '&') { if (c[1] == '&') { out[k++] = '&'; c++; } continue; }
		out[k++] = *c;
	}
	out[k] = 0;
	return out;
}

int ui_text_width(const char *font, const char *text) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
	cairo_t *cr = cairo_create(s);
	PangoLayout *layout = ui_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(font);
	pango_layout_set_font_description(layout, fd);
	pango_layout_set_text(layout, text, -1);
	int lw, lh;
	pango_layout_get_pixel_size(layout, &lw, &lh);
	pango_font_description_free(fd);
	g_object_unref(layout);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	return lw;
}

void ui_dialog(cairo_t *cr, struct svgfile *dlg, bool have, double x, double y, double w, double h,
		struct ui_margins *m) {
	m->l = m->r = m->t = m->b = 8;
	if (ui_classic()) {                                       /* classic (the VM's volume flyout): a raised face window, white inside */
		ui_classic_edge(cr, x, y, w, h, 0, true);
		cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 3, y + 3, w - 6, h - 6); cairo_fill(cr);
		m->l = m->r = m->t = m->b = 3;
		return;
	}
	if (have) {
		struct rect hr;
		if (svg_element_rect(dlg, "#hint-left-margin", &hr)) m->l = hr.w;
		if (svg_element_rect(dlg, "#hint-right-margin", &hr)) m->r = hr.w;
		if (svg_element_rect(dlg, "#hint-top-margin", &hr)) m->t = hr.h;
		if (svg_element_rect(dlg, "#hint-bottom-margin", &hr)) m->b = hr.h;
		cairo_surface_t *f = svg_frame(dlg, "", (int)w, (int)h);
		cairo_set_source_surface(cr, f, x, y);
		cairo_paint(cr);
	} else {
		cairo_rectangle(cr, x, y, w, h);
		cairo_set_source_rgb(cr, 1, 1, 1);
		cairo_fill(cr);
	}
}

static void clock_hand(cairo_t *cr, double cx, double cy, double angle_deg, double tail, double len,
		double width, double r, double g, double b, double a) {
	cairo_save(cr);
	cairo_translate(cr, cx, cy);
	cairo_rotate(cr, angle_deg * M_PI / 180.0);
	cairo_set_line_width(cr, width);
	cairo_set_line_cap(cr, width > 1 ? CAIRO_LINE_CAP_ROUND : CAIRO_LINE_CAP_BUTT);
	cairo_set_source_rgba(cr, r, g, b, a);
	cairo_move_to(cr, 0, tail);
	cairo_line_to(cr, 0, -len);
	cairo_stroke(cr);
	cairo_restore(cr);
}

void ui_analog_clock(cairo_t *cr, struct svgfile *face, bool have, double cx, double cy,
		double size, const struct tm *tm) {
	double k = size / 128.0;
	for (int i = 3; i >= 0; i--) { /* soft drop shadow */
		cairo_new_path(cr);
		cairo_arc(cr, cx + 2 * k, cy + 3 * k, size / 2 + i, 0, 2 * M_PI);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.035);
		cairo_fill(cr);
	}
	struct rect fsrc, dsrc, ssrc;
	struct rect dst = { cx - size / 2, cy - size / 2, size, size };
	if (have && svg_element_rect(face, "#clockface", &fsrc)) svg_draw_element(cr, face, "#clockface", fsrc, dst);
	else {
		cairo_new_path(cr);
		cairo_arc(cr, cx, cy, size / 2, 0, 2 * M_PI);
		cairo_set_source_rgb(cr, 0.93, 0.95, 0.96);
		cairo_fill(cr);
	}
	double hour = (tm->tm_hour % 12) + tm->tm_min / 60.0;
	clock_hand(cr, cx, cy, hour * 30.0, 0, 36 * k, 2 * k, 0.361, 0.424, 0.455, 0.94);
	clock_hand(cr, cx, cy, tm->tm_min * 6.0, 0, 47 * k, 2 * k, 0.361, 0.424, 0.455, 0.94);
	clock_hand(cr, cx, cy, tm->tm_sec * 6.0, 18 * k, 47 * k, 1, 0.329, 0.404, 0.439, 0.75);
	struct rect ddst = { cx - 2.5 * k, cy - 2.5 * k, 5 * k, 5 * k };
	if (have && svg_element_rect(face, "#clockdot", &dsrc)) svg_draw_element(cr, face, "#clockdot", dsrc, ddst);
	if (have && svg_element_rect(face, "#clockshine", &ssrc)) svg_draw_element(cr, face, "#clockshine", ssrc, dst);
}


/* ---- Aero push button: the real art (aero.msstyles image 515: six 22x23 states stacked: normal, hot, pressed,
 * disabled, default, default+hot), drawn as a 3x3 slice so any size works. state: ui_button_state(). ---- */
static void hline(cairo_t *cr, double x, double y, double w, double v);
static void vline(cairo_t *cr, double x, double y, double h, double v);
static void classic_button(cairo_t *cr, double x, double y, double w, double h, int state);
static void classic_arrow_button(cairo_t *cr, double x, double y, double w, double h, int dir, bool enabled);
static void classic_track(cairo_t *cr, double x, double y, double w, double h);
int ui_button_state(bool enabled, bool hot, bool down, bool def) {
	if (!enabled) return 3;
	if (down) return 2;
	if (def) return hot ? 5 : 4;
	return hot ? 1 : 0;
}
void ui_button_frame(cairo_t *cr, double x, double y, double w, double h, int state) {
	if (ui_classic()) { classic_button(cr, x, y, w, h, state); return; }
	static cairo_surface_t *sp; static bool tried;
	if (!tried) { tried = true; char p[700]; snprintf(p, sizeof p, "%s/button.png", ui_assets_dir()); sp = cairo_image_surface_create_from_png(p); if (cairo_surface_status(sp) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(sp); sp = NULL; } }
	if (!sp) { cairo_set_source_rgb(cr, 0.88, 0.88, 0.88); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); return; }
	const double SW = 22, SH = 23, M = 4;          /* sprite state size and the slice margin */
	double sy = state * SH;
	double xs[3] = { x, x + M, x + w - M }, ws[3] = { M, w - 2 * M, M };
	double ys[3] = { y, y + M, y + h - M }, hs[3] = { M, h - 2 * M, M };
	double sxs[3] = { 0, M, SW - M }, sws[3] = { M, SW - 2 * M, M };
	double sys[3] = { 0, M, SH - M }, shs[3] = { M, SH - 2 * M, M };
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 3; j++) {
			if (ws[i] <= 0 || hs[j] <= 0) continue;
			cairo_save(cr);
			cairo_rectangle(cr, xs[i], ys[j], ws[i], hs[j]); cairo_clip(cr);
			cairo_translate(cr, xs[i], ys[j]);
			cairo_scale(cr, ws[i] / sws[i], hs[j] / shs[j]);
			cairo_set_source_surface(cr, sp, -sxs[i], -(sy + sys[j]));
			cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
			cairo_paint(cr);
			cairo_restore(cr);
		}
}


/* ---- real Aero check box, radio button, combo box and scroll bar art (aero.msstyles), cached sprites ---- */
static cairo_surface_t *sprite(const char *name) {
	static struct { char name[32]; cairo_surface_t *s; } c[8];
	for (int i = 0; i < 8; i++) if (!strcmp(c[i].name, name)) return c[i].s;
	char p[700]; snprintf(p, sizeof p, "%s/%s", ui_assets_dir(), name);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	for (int i = 0; i < 8; i++) if (!c[i].name[0]) { snprintf(c[i].name, sizeof c[i].name, "%s", name); c[i].s = s; break; }
	return s;
}
static void paint_frame_at(cairo_t *cr, cairo_surface_t *sp, double x, double y, double fw, double fh, int idx) {
	cairo_save(cr);
	cairo_rectangle(cr, x, y, fw, fh); cairo_clip(cr);
	cairo_set_source_surface(cr, sp, x, y - idx * fh);
	cairo_paint(cr);
	cairo_restore(cr);
}
/* 13x13; sprite order: unchecked (normal, hot, pressed, disabled), then checked (normal, hot, pressed, disabled) */
void ui_checkbox(cairo_t *cr, double x, double y, bool checked, bool enabled, bool hot, bool down) {
	if (ui_classic()) {                                       /* 13x13 sunken box, white (face when disabled or pressed), a 7x7 tick */
		(void)hot;
		double f[3]; ui_classic_face(f);
		if (enabled && !down) cairo_set_source_rgb(cr, 1, 1, 1); else cairo_set_source_rgb(cr, f[0], f[1], f[2]);
		cairo_rectangle(cr, x + 2, y + 2, 9, 9); cairo_fill(cr);
		ui_classic_field(cr, x, y, 13, 13, false);
		if (checked) {
			if (enabled) cairo_set_source_rgb(cr, 0, 0, 0); else cairo_set_source_rgb(cr, 0.5, 0.5, 0.5);
			static const int ty[7] = { 4, 5, 6, 5, 4, 3, 2 };      /* the tick's top row per column, 3 px tall */
			for (int i = 0; i < 7; i++) { cairo_rectangle(cr, x + 3 + i, y + 1 + ty[i], 1, 3); cairo_fill(cr); }
		}
		return;
	}
	cairo_surface_t *sp = sprite("check.png");
	int st = !enabled ? 3 : down ? 2 : hot ? 1 : 0;
	if (sp) paint_frame_at(cr, sp, x, y, 13, 13, (checked ? 4 : 0) + st);
}
void ui_radio(cairo_t *cr, double x, double y, bool checked, bool enabled, bool hot, bool down) {
	if (ui_classic()) {                                       /* 12x12: the classic round button, its rings drawn pixel by pixel */
		(void)hot;
		double f[3]; ui_classic_face(f);
		static const char *m[12] = {                          /* g grey, k black, w white, f face, i inside */
			"....gggg....", "..ggkkkkgg..", ".gkkiiiikkf.", ".gkiiiiiifw.", "gkiiiiiiiifw", "gkiiiiiiiifw",
			"gkiiiiiiiifw", "gkiiiiiiiifw", ".gkiiiiiifw.", ".gffiiiiffw.", "..wwffffww..", "....wwww...." };
		for (int j = 0; j < 12; j++) for (int i = 0; i < 12; i++) {
			char c = m[j][i]; if (c == '.') continue;
			if (c == 'g') cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); else if (c == 'k') cairo_set_source_rgb(cr, 0, 0, 0);
			else if (c == 'w') cairo_set_source_rgb(cr, 1, 1, 1); else if (c == 'f' || !enabled || down) cairo_set_source_rgb(cr, f[0], f[1], f[2]);
			else cairo_set_source_rgb(cr, 1, 1, 1);
			cairo_rectangle(cr, x + i, y + j, 1, 1); cairo_fill(cr);
		}
		if (checked) {
			if (enabled) cairo_set_source_rgb(cr, 0, 0, 0); else cairo_set_source_rgb(cr, 0.5, 0.5, 0.5);
			cairo_rectangle(cr, x + 5, y + 4, 2, 4); cairo_rectangle(cr, x + 4, y + 5, 4, 2); cairo_fill(cr);
		}
		return;
	}
	cairo_surface_t *sp = sprite("radio.png");
	int st = !enabled ? 3 : down ? 2 : hot ? 1 : 0;
	if (sp) paint_frame_at(cr, sp, x, y, 13, 13, (checked ? 4 : 0) + st);
}
/* a drop-down: the push-button art with the real arrow glyph (10x19 frames) */
void ui_combo_frame(cairo_t *cr, double x, double y, double w, double h, bool enabled, bool hot, bool open) {
	if (ui_classic()) {                                       /* a sunken white field with a raised arrow button inside its right edge */
		(void)hot;
		double f[3]; ui_classic_face(f);
		if (enabled) cairo_set_source_rgb(cr, 1, 1, 1); else cairo_set_source_rgb(cr, f[0], f[1], f[2]);
		cairo_rectangle(cr, x + 2, y + 2, w - 4, h - 4); cairo_fill(cr);
		ui_classic_field(cr, x, y, w, h, false);
		if (open) { cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, x + w - 18.5, y + 2.5, 15, h - 5); cairo_set_line_width(cr, 1); ui_classic_edge(cr, x + w - 18, y + 2, 16, h - 4, 0, true); cairo_stroke(cr); }
		classic_arrow_button(cr, x + w - 18, y + 2, 16, h - 4, 1, enabled);
		return;
	}
	ui_button_frame(cr, x, y, w, h, ui_button_state(enabled, hot, open, false));
	cairo_surface_t *sp = sprite("combo_arrow.png");
	if (sp) paint_frame_at(cr, sp, x + w - 17, y + (h - 19) / 2 + 1, 10, 19, enabled ? 0 : 3);
}
/* vertical scroll bar, 17 px wide: arrows (16x16 frames, up n/h/p/d then down) and a thumb sliced from the 11x21 frames */
void ui_scrollbar_v(cairo_t *cr, double x, double y, double h, double thumb_y, double thumb_h, bool hot) {
	if (ui_classic()) {                                       /* checkered track, raised arrows and thumb, 16 px of the 17 */
		(void)hot;
		ui_set_face(cr); cairo_rectangle(cr, x + 16, y, 1, h); cairo_fill(cr);
		classic_track(cr, x, y, 16, h);
		classic_arrow_button(cr, x, y, 16, 16, 0, true);
		classic_arrow_button(cr, x, y + h - 16, 16, 16, 1, true);
		if (thumb_h > 8) ui_classic_edge(cr, x, y + 16 + thumb_y, 16, thumb_h, 0, true);
		return;
	}
	cairo_rectangle(cr, x, y, 17, h); cairo_set_source_rgb(cr, 0.94, 0.94, 0.94); cairo_fill(cr);
	cairo_surface_t *ar = sprite("scroll_arrows.png"), *th = sprite("scroll_thumb.png");
	if (ar) { paint_frame_at(cr, ar, x + 0.5, y, 16, 16, 0); paint_frame_at(cr, ar, x + 0.5, y + h - 16, 16, 16, 4); }
	if (th && thumb_h > 8) {                                   /* 3-slice: top cap, stretched middle, bottom cap */
		double ty = y + 16 + thumb_y, st = hot ? 1 : 0, cap = 5, fx = x + 3;
		struct { double sy, sh, dy, dh; } p[3] = { { 0, cap, ty, cap }, { cap, 21 - 2 * cap, ty + cap, thumb_h - 2 * cap }, { 21 - cap, cap, ty + thumb_h - cap, cap } };
		for (int i = 0; i < 3; i++) {
			cairo_save(cr);
			cairo_rectangle(cr, fx, p[i].dy, 11, p[i].dh); cairo_clip(cr);
			cairo_translate(cr, fx, p[i].dy); cairo_scale(cr, 1, p[i].dh / p[i].sh);
			cairo_set_source_surface(cr, th, 0, -(st * 21 + p[i].sy));
			cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
			cairo_paint(cr);
			cairo_restore(cr);
		}
	}
}


/* An unselected tab of Vista's tab control (measured on the real dialog): a 1 px border, then 17 rows of the two-tone grey
 * gradient (light top half, darker bottom half). 18 px tall in all; the panel's own border is its bottom edge. */
/* a list or edit box: Vista white with a 1 px grey border, classic the 2 px sunken field */
void ui_list_box(cairo_t *cr, double x, double y, double w, double h) {
	if (ui_classic()) { ui_classic_field(cr, x, y, w, h, true); return; }
	cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.51, 0.53, 0.56); cairo_set_line_width(cr, 1); cairo_stroke(cr);
}
/* a tab control's page: Vista white with a grey line; classic raised face (measured in the VM) */
void ui_tab_page(cairo_t *cr, double x, double y, double w, double h) {
	if (ui_classic()) {
		ui_set_face(cr); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
		hline(cr, x, y, w - 1, 1); vline(cr, x, y, h - 1, 1);
		hline(cr, x, y + h - 1, w, 0); vline(cr, x + w - 1, y, h, 0);
		hline(cr, x + 1, y + h - 2, w - 2, 0.5); vline(cr, x + w - 2, y + 1, h - 2, 0.5);
		return;
	}
	cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.537, 0.549, 0.584); cairo_set_line_width(cr, 1); cairo_stroke(cr);
}
/* the selected tab, from its top y down into the page whose top edge is at page_y; it hides the page's edge beneath it */
void ui_tab_selected(cairo_t *cr, double x, double y, double w, double page_y) {
	if (ui_classic()) {
		ui_set_face(cr); cairo_rectangle(cr, x, y, w, page_y - y + 2); cairo_fill(cr);
		hline(cr, x + 2, y, w - 4, 1); vline(cr, x, y + 2, page_y - y - 1, 1); hline(cr, x + 1, y + 1, 1, 1);
		vline(cr, x + w - 1, y + 2, page_y - y - 1, 0); hline(cr, x + w - 2, y + 1, 1, 0);
		vline(cr, x + w - 2, y + 2, page_y - y - 1, 0.5);
		return;
	}
	cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, page_y - y + 1);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.537, 0.549, 0.584); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_rectangle(cr, x + 1, page_y, w - 2, 2); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
}
void ui_tab_unselected(cairo_t *cr, double x, double y, double w, bool left_border, bool right_border) {
	if (ui_classic()) {                                       /* classic: face, a white top and left, grey and black on the right */
		ui_set_face(cr); cairo_rectangle(cr, x, y, w, 18); cairo_fill(cr);
		hline(cr, x + (left_border ? 2 : 0), y + 2, w - (left_border ? 2 : 0) - (right_border ? 2 : 0), 1);
		if (left_border) { vline(cr, x, y + 4, 14, 1); cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 1, y + 3, 1, 1); cairo_fill(cr); }
		if (right_border) { vline(cr, x + w - 1, y + 4, 14, 0); vline(cr, x + w - 2, y + 3, 15, 0.5); }
		return;
	}
	static const int v[17] = { 252, 242, 242, 241, 240, 239, 237, 236, 235, 221, 219, 218, 216, 212, 210, 209, 207 };
	for (int i = 0; i < 17; i++) { cairo_set_source_rgb(cr, v[i] / 255.0, v[i] / 255.0, v[i] / 255.0); cairo_rectangle(cr, x, y + 1 + i, w, 1); cairo_fill(cr); }
	/* each side that has a border also has a 1 px light edge just inside it; the side facing the selected tab has neither */
	cairo_set_source_rgb(cr, 245 / 255.0, 245 / 255.0, 245 / 255.0);
	if (left_border) { cairo_rectangle(cr, x + 1, y + 1, 1, 17); cairo_fill(cr); }
	if (right_border) { cairo_rectangle(cr, x + w - 2, y + 1, 1, 17); cairo_fill(cr); }
	cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0);
	cairo_rectangle(cr, x, y, w, 1); cairo_fill(cr);                                           /* top */
	if (left_border) { cairo_rectangle(cr, x, y, 1, 18); cairo_fill(cr); }
	if (right_border) { cairo_rectangle(cr, x + w - 1, y, 1, 18); cairo_fill(cr); }
}


/* ---------- the Windows Media Player taskbar toolbar (measured on a real Vista: 169 x 24 px) ---------- */

static void wmp_rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

/* hit rectangles: 0 stop, 1 previous, 2 play/pause, 3 next, 4 mute / volume, 5 switch to the full player, 6 restore */
struct rect ui_wmp_button(int i) {
	static const struct rect r[7] = { { 33, 3, 14, 18 }, { 50, 3, 24, 18 }, { 74, 1, 22, 22 }, { 96, 3, 24, 18 }, { 122, 3, 26, 18 },
		{ 157, 2, 11, 10 }, { 157, 13, 11, 10 } };
	return r[i];
}

/* status: 0 stopped, 1 playing, 2 paused; hover: the button under the pointer or -1 */
void ui_wmp_toolbar(cairo_t *cr, double ox, double oy, int status, bool muted, int hover, bool can_prev, bool can_next) {
	cairo_save(cr);
	cairo_translate(cr, ox, oy);
	wmp_rrect(cr, 0.5, 0.5, 168, 23, 3);
	cairo_set_source_rgba(cr, 0.03, 0.04, 0.06, 0.55); cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 0.62, 0.64, 0.70, 0.85); cairo_set_line_width(cr, 1); cairo_stroke(cr);

	/* the player's icon: an orange tile with a play triangle */
	wmp_rrect(cr, 7.5, 7.5, 10, 10, 2);
	cairo_pattern_t *ig = cairo_pattern_create_linear(0, 7, 0, 18);
	cairo_pattern_add_color_stop_rgb(ig, 0, 1.0, 0.72, 0.20); cairo_pattern_add_color_stop_rgb(ig, 1, 0.92, 0.42, 0.02);
	cairo_set_source(cr, ig); cairo_fill_preserve(cr); cairo_pattern_destroy(ig);
	{ cairo_pattern_t *fg = cairo_pattern_create_linear(7, 7, 18, 18);                    /* the frame is cyan on top and green below, as the real logo's */
	  cairo_pattern_add_color_stop_rgb(fg, 0, 0.20, 0.72, 0.98); cairo_pattern_add_color_stop_rgb(fg, 1, 0.45, 0.86, 0.38);
	  cairo_set_source(cr, fg); cairo_set_line_width(cr, 1.5); cairo_stroke(cr); cairo_pattern_destroy(fg); }
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_move_to(cr, 11, 10); cairo_line_to(cr, 15, 12.5); cairo_line_to(cr, 11, 15); cairo_close_path(cr); cairo_fill(cr);

	/* the dark capsule */
	wmp_rrect(cr, 25.5, 3.5, 129, 17, 8.5);
	cairo_pattern_t *cg = cairo_pattern_create_linear(0, 3, 0, 21);
	cairo_pattern_add_color_stop_rgba(cg, 0, 0.60, 0.65, 0.74, 0.90); cairo_pattern_add_color_stop_rgba(cg, 0.5, 0.40, 0.46, 0.58, 0.90);
	cairo_pattern_add_color_stop_rgba(cg, 0.51, 0.31, 0.37, 0.48, 0.90); cairo_pattern_add_color_stop_rgba(cg, 1, 0.44, 0.50, 0.62, 0.90);
	cairo_set_source(cr, cg); cairo_fill_preserve(cr); cairo_pattern_destroy(cg);
	cairo_set_source_rgba(cr, 0.75, 0.75, 0.80, 0.55); cairo_set_line_width(cr, 1); cairo_stroke(cr);

	for (int i = 0; i < 5; i++) {
		struct rect b = ui_wmp_button(i);
		bool h = hover == i;
		double cx = b.x + b.w / 2.0, cy = 12;
		if (i == 1 || i == 3) { /* previous / next: a glass segment */
			wmp_rrect(cr, b.x + 0.5, 5.5, b.w - 1, 13, 4);
			cairo_pattern_t *sg = cairo_pattern_create_linear(0, 5, 0, 19);
			cairo_pattern_add_color_stop_rgb(sg, 0, h ? 0.72 : 0.62, h ? 0.78 : 0.68, h ? 0.88 : 0.78);              /* frosted glass, lighter than the capsule */
			cairo_pattern_add_color_stop_rgb(sg, 0.5, h ? 0.50 : 0.42, h ? 0.57 : 0.49, h ? 0.70 : 0.62);
			cairo_pattern_add_color_stop_rgb(sg, 1, h ? 0.40 : 0.32, h ? 0.47 : 0.39, h ? 0.60 : 0.52);
			cairo_set_source(cr, sg); cairo_fill_preserve(cr); cairo_pattern_destroy(sg);
			cairo_set_source_rgba(cr, 0.85, 0.85, 0.90, 0.8); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		} else if ((i == 0 || i == 4) && h) {
			wmp_rrect(cr, b.x + 0.5, 5.5, b.w - 1, 13, 6);
			cairo_set_source_rgba(cr, 1, 1, 1, 0.18); cairo_fill(cr);
		}
		if (i == 2) { /* the blue orb, taller than the capsule */
			cairo_arc(cr, 85, 12, 11, 0, 2 * M_PI);
			cairo_pattern_t *og = cairo_pattern_create_radial(85, 17, 1, 85, 14, 12);
			cairo_pattern_add_color_stop_rgb(og, 0, h ? 0.55 : 0.40, h ? 0.85 : 0.72, 1.0);
			cairo_pattern_add_color_stop_rgb(og, 0.6, 0.10, 0.38, 0.84);
			cairo_pattern_add_color_stop_rgb(og, 1, 0.02, 0.14, 0.50);
			cairo_set_source(cr, og); cairo_fill_preserve(cr); cairo_pattern_destroy(og);
			cairo_set_source_rgba(cr, 0.75, 0.88, 1.0, 0.9); cairo_set_line_width(cr, 1.1); cairo_stroke(cr);
			cairo_arc(cr, 85, 8.5, 7.2, M_PI * 1.05, M_PI * 1.95);                      /* the gloss on the upper half */
			cairo_set_source_rgba(cr, 1, 1, 1, 0.38); cairo_set_line_width(cr, 2.6); cairo_stroke(cr);
		}
		bool dim = (status == 0 && (i == 0 || i == 1 || i == 3)) || (i == 1 && !can_prev) || (i == 3 && !can_next);     /* nothing to stop or skip: the glyph is dimmed, as in the real toolbar */
		cairo_set_source_rgba(cr, 1, 1, 1, dim ? 0.38 : 1);
		switch (i) {
		case 0: cairo_rectangle(cr, cx - 3.5, cy - 3.5, 7, 7); cairo_fill(cr); break;
		case 1: cairo_rectangle(cr, cx - 5, cy - 3.5, 2, 7); cairo_fill(cr);
			cairo_move_to(cr, cx + 4, cy - 3.5); cairo_line_to(cr, cx - 3, cy); cairo_line_to(cr, cx + 4, cy + 3.5); cairo_close_path(cr); cairo_fill(cr); break;
		case 2:
			if (status == 1) { cairo_rectangle(cr, cx - 4, cy - 4.5, 2.8, 9); cairo_rectangle(cr, cx + 1.2, cy - 4.5, 2.8, 9); cairo_fill(cr); }
			else { cairo_move_to(cr, cx - 3, cy - 5.5); cairo_line_to(cr, cx + 4.5, cy); cairo_line_to(cr, cx - 3, cy + 5.5); cairo_close_path(cr); cairo_fill(cr); }
			break;
		case 3: cairo_rectangle(cr, cx + 3, cy - 3.5, 2, 7); cairo_fill(cr);
			cairo_move_to(cr, cx - 4, cy - 3.5); cairo_line_to(cr, cx + 3, cy); cairo_line_to(cr, cx - 4, cy + 3.5); cairo_close_path(cr); cairo_fill(cr); break;
		case 4: {
			double sx = b.x + 3;
			cairo_save(cr); cairo_translate(cr, sx + 3.5, cy); cairo_scale(cr, 0.82, 0.82); cairo_translate(cr, -(sx + 3.5), -cy);       /* a little smaller, as the real one */
			cairo_set_source_rgb(cr, 0.97, 0.97, 0.98);
			cairo_move_to(cr, sx, cy - 2); cairo_line_to(cr, sx + 3, cy - 2); cairo_line_to(cr, sx + 7, cy - 5.5); cairo_line_to(cr, sx + 7, cy + 5.5);
			cairo_line_to(cr, sx + 3, cy + 2); cairo_line_to(cr, sx, cy + 2); cairo_close_path(cr); cairo_fill(cr);
			if (muted) { cairo_set_source_rgb(cr, 1, 0.3, 0.25); cairo_set_line_width(cr, 1.5); cairo_move_to(cr, sx + 9, cy - 3); cairo_line_to(cr, sx + 14, cy + 3);
				cairo_move_to(cr, sx + 14, cy - 3); cairo_line_to(cr, sx + 9, cy + 3); cairo_stroke(cr); }
			else { cairo_set_line_width(cr, 1.1); cairo_arc(cr, sx + 7, cy, 3.2, -0.9, 0.9); cairo_stroke(cr); cairo_arc(cr, sx + 7, cy, 5.5, -0.9, 0.9); cairo_stroke(cr); }
			cairo_restore(cr);
			cairo_set_source_rgb(cr, 1, 1, 1);                                          /* the volume drop-down arrow */
			cairo_move_to(cr, b.x + b.w - 7, cy - 1.5); cairo_line_to(cr, b.x + b.w - 1, cy - 1.5); cairo_line_to(cr, b.x + b.w - 4, cy + 2); cairo_close_path(cr); cairo_fill(cr);
			break; }
		}
	}

	/* the two small buttons at the right: switch to the full player, and restore */
	struct rect t = ui_wmp_button(5), r = ui_wmp_button(6);
	if (hover == 5) { cairo_set_source_rgba(cr, 1, 1, 1, 0.18); cairo_rectangle(cr, t.x, t.y, t.w, t.h); cairo_fill(cr); }          /* (no dark squares behind them: the icons sit on the frame) */
	cairo_set_source_rgb(cr, 0.85, 0.85, 0.88); cairo_set_line_width(cr, 1.3);
	cairo_move_to(cr, t.x + 2.5, t.y + 4); cairo_line_to(cr, t.x + 5.5, t.y + 1.5); cairo_line_to(cr, t.x + 8.5, t.y + 4);
	cairo_move_to(cr, t.x + 2.5, t.y + 6.5); cairo_line_to(cr, t.x + 5.5, t.y + 9); cairo_line_to(cr, t.x + 8.5, t.y + 6.5); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_set_line_width(cr, 1.1);
	if (hover == 6) { cairo_set_source_rgba(cr, 1, 1, 1, 0.2); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_fill(cr); cairo_set_source_rgb(cr, 1, 1, 1); }
	cairo_rectangle(cr, r.x + 1.5, r.y + 4.5, 6, 4.5); cairo_rectangle(cr, r.x + 3.5, r.y + 1.5, 6, 4.5); cairo_stroke(cr);
	cairo_restore(cr);
}

/* the Now Playing flyout: the dimmed cover on black, fading out at the bottom; the artist and title are drawn by the caller */
void ui_wmp_panel(cairo_t *cr, double x, double y, double w, double h, const char *png) {
	cairo_save(cr);
	cairo_rectangle(cr, x, y, w, h); cairo_set_source_rgb(cr, 0, 0, 0); cairo_fill(cr);
	cairo_surface_t *img = png && *png ? cairo_image_surface_create_from_png(png) : NULL;
	if (img && cairo_surface_status(img) == CAIRO_STATUS_SUCCESS) {
		double iw = cairo_image_surface_get_width(img);
		cairo_save(cr);
		cairo_rectangle(cr, x, y, w, h); cairo_clip(cr);
		cairo_translate(cr, x, y); cairo_scale(cr, w / iw, w / iw);
		cairo_set_source_surface(cr, img, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
		cairo_paint_with_alpha(cr, 0.40);
		cairo_restore(cr);
		cairo_pattern_t *g = cairo_pattern_create_linear(0, y + h * 0.40, 0, y + h * 0.85);
		cairo_pattern_add_color_stop_rgba(g, 0, 0, 0, 0, 0); cairo_pattern_add_color_stop_rgba(g, 1, 0, 0, 0, 1);
		cairo_rectangle(cr, x, y, w, h); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	}
	if (img) cairo_surface_destroy(img);
	cairo_set_source_rgb(cr, 0.16, 0.16, 0.17); cairo_set_line_width(cr, 1);
	cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_stroke(cr);
	cairo_restore(cr);
}

/* ---- Vista's glass highlight, for anything the pointer is over or that is selected ----
 * kind 0: hover on a light background (menus, lists, links): cyan-grey border, a pale inner ring, a soft gradient
 * kind 1: selected on a light background: the same, bluer and stronger
 * kind 2: hover on dark glass (command bar, Start menu, taskbar): a white sheen over the upper half, lighter rim
 * Colours measured on a real Vista (menu hover 168,216,235 / 231,239,243 -> 218,235,243; command bar glass). */
static void glass_path(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}
void ui_glass_hover(cairo_t *cr, double x, double y, double w, double h, double radius, int kind) {
	if (w < 4 || h < 4) return;
	cairo_save(cr);
	if (kind == 2) {
		glass_path(cr, x + 0.5, y + 0.5, w - 1, h - 1, radius);
		cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
		cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.34); cairo_pattern_add_color_stop_rgba(g, 0.5, 1, 1, 1, 0.20);
		cairo_pattern_add_color_stop_rgba(g, 0.5, 1, 1, 1, 0.05); cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0.14);
		cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.30); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		glass_path(cr, x + 1.5, y + 1.5, w - 3, h - 3, radius - 1);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.55); cairo_stroke(cr);
	} else {
		bool sel = kind == 1;
		glass_path(cr, x + 0.5, y + 0.5, w - 1, h - 1, radius);
		cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
		if (sel) { cairo_pattern_add_color_stop_rgb(g, 0, 240 / 255.0, 248 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 224 / 255.0, 241 / 255.0, 252 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 212 / 255.0, 235 / 255.0, 250 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 205 / 255.0, 230 / 255.0, 248 / 255.0); }
		else { cairo_pattern_add_color_stop_rgb(g, 0, 236 / 255.0, 243 / 255.0, 246 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 228 / 255.0, 239 / 255.0, 244 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.5, 220 / 255.0, 235 / 255.0, 243 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 216 / 255.0, 234 / 255.0, 243 / 255.0); }
		cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
		if (sel) cairo_set_source_rgb(cr, 125 / 255.0, 190 / 255.0, 232 / 255.0); else cairo_set_source_rgb(cr, 168 / 255.0, 216 / 255.0, 235 / 255.0);
		cairo_set_line_width(cr, 1); cairo_stroke(cr);
		glass_path(cr, x + 1.5, y + 1.5, w - 3, h - 3, radius - 1 > 0 ? radius - 1 : 0.5);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.65); cairo_stroke(cr);
	}
	cairo_restore(cr);
}

/* Appearance Settings > Color scheme: ~/.config/wayhorn/appearance "scheme=aero|basic|standard|classic" (UI_SCHEME_*). Without
   the key, older settings meant Basic by "transparency=0". Read again when the file changes. */
static int fx_smooth = 2, fx_shadows = 1, fx_drag = 1;               /* Appearance Settings > Effects: smoothing 0 off, 1 Standard, 2 ClearType */
int ui_scheme(void) {
	static int sch = UI_SCHEME_AERO; static time_t seen = -1; static long seen_ns = -1;
	const char *home = getenv("HOME"); char p[600], line[128]; struct stat st;
	snprintf(p, sizeof p, "%s/.config/wayhorn/appearance", home ? home : ".");
	if (stat(p, &st) != 0) { fx_smooth = 2; fx_shadows = 1; fx_drag = 1; return sch = UI_SCHEME_AERO; }
	if (st.st_mtim.tv_sec == seen && st.st_mtim.tv_nsec == seen_ns) return sch;
	seen = st.st_mtim.tv_sec; seen_ns = st.st_mtim.tv_nsec;
	FILE *f = fopen(p, "r"); int key = -1, tr = 1, i;
	fx_smooth = 2; fx_shadows = 1; fx_drag = 1;
	while (f && fgets(line, sizeof line, f)) {
		if (sscanf(line, "smoothing=%d", &i) == 1) fx_smooth = i;
		else if (sscanf(line, "menu_shadows=%d", &i) == 1) fx_shadows = i;
		else if (sscanf(line, "drag_contents=%d", &i) == 1) fx_drag = i;
		if (!strncmp(line, "scheme=", 7)) key = !strncmp(line + 7, "basic", 5) ? UI_SCHEME_BASIC : !strncmp(line + 7, "standard", 8) ? UI_SCHEME_STANDARD : !strncmp(line + 7, "classic", 7) ? UI_SCHEME_CLASSIC : UI_SCHEME_AERO;
		else if (sscanf(line, "transparency=%d", &i) == 1) tr = i;
	}
	if (f) fclose(f);
	return sch = key >= 0 ? key : tr ? UI_SCHEME_AERO : UI_SCHEME_BASIC;
}
/* the classic schemes' 3D face: Windows Classic grey 192, Windows Standard 212 208 200 */
void ui_classic_face(double rgb[3]) {
	if (ui_scheme() == UI_SCHEME_STANDARD) { rgb[0] = 212 / 255.0; rgb[1] = 208 / 255.0; rgb[2] = 200 / 255.0; }
	else rgb[0] = rgb[1] = rgb[2] = 192 / 255.0;
}
/* Classic's 3D edges. style 0: raised (face and white on the top and left, grey and black on the bottom and right, like a
   button or a window); 1: pressed (black and grey on the top and left, white on the outside bottom and right); 2: a thin sunken
   line (grey on the top and left, white on the bottom and right, like the notification area) */
static void hline(cairo_t *cr, double x, double y, double w, double v) { cairo_set_source_rgb(cr, v, v, v); cairo_rectangle(cr, x, y, w, 1); cairo_fill(cr); }
static void vline(cairo_t *cr, double x, double y, double h, double v) { cairo_set_source_rgb(cr, v, v, v); cairo_rectangle(cr, x, y, 1, h); cairo_fill(cr); }
void ui_classic_edge(cairo_t *cr, double x, double y, double w, double h, int style, bool fill) {
	double f[3]; ui_classic_face(f);
	if (fill) { cairo_set_source_rgb(cr, f[0], f[1], f[2]); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); }
	if (style == 2) { hline(cr, x, y, w, 0.5); vline(cr, x, y, h, 0.5); hline(cr, x, y + h - 1, w, 1); vline(cr, x + w - 1, y, h, 1); return; }
	if (style == 1) {
		hline(cr, x, y, w, 0); vline(cr, x, y, h, 0); hline(cr, x + 1, y + 1, w - 2, 0.5); vline(cr, x + 1, y + 1, h - 2, 0.5);
		hline(cr, x, y + h - 1, w, 1); vline(cr, x + w - 1, y, h, 1);
		return;
	}
	hline(cr, x, y + h - 1, w, 0); vline(cr, x + w - 1, y, h, 0);
	hline(cr, x + 1, y + h - 2, w - 2, 0.5); vline(cr, x + w - 2, y + 1, h - 2, 0.5);
	hline(cr, x + 1, y + 1, w - 3, 1); vline(cr, x + 1, y + 1, h - 3, 1);
	cairo_set_source_rgb(cr, f[0], f[1], f[2]); cairo_rectangle(cr, x, y, w - 1, 1); cairo_fill(cr); cairo_rectangle(cr, x, y, 1, h - 1); cairo_fill(cr);
}

bool ui_classic(void) { return ui_scheme() >= UI_SCHEME_STANDARD; }
int ui_font_smoothing(void) { ui_scheme(); return fx_smooth; }
bool ui_menu_shadows(void) { ui_scheme(); return fx_shadows != 0; }
bool ui_drag_contents(void) { ui_scheme(); return fx_drag != 0; }
/* the dialog face: Vista's 240 grey, or the classic schemes' 3D face */
void ui_set_face(cairo_t *cr) {
	if (ui_classic()) { double f[3]; ui_classic_face(f); cairo_set_source_rgb(cr, f[0], f[1], f[2]); }
	else cairo_set_source_rgb(cr, 240 / 255.0, 240 / 255.0, 240 / 255.0);
}
/* the selection colour: Vista's 51,153,255; Classic navy; Standard 10,36,106 */
void ui_set_highlight(cairo_t *cr) {
	int s = ui_scheme();
	if (s == UI_SCHEME_CLASSIC) cairo_set_source_rgb(cr, 0, 0, 128 / 255.0);
	else if (s == UI_SCHEME_STANDARD) cairo_set_source_rgb(cr, 10 / 255.0, 36 / 255.0, 106 / 255.0);
	else cairo_set_source_rgb(cr, 51 / 255.0, 153 / 255.0, 1);
}
/* the classic sunken field (list, edit, combo, check box): grey and black on the top and left, white and face on the bottom
   and right (measured in the VM's Appearance Settings list) */
void ui_classic_field(cairo_t *cr, double x, double y, double w, double h, bool white) {
	double f[3]; ui_classic_face(f);
	if (white) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x + 2, y + 2, w - 4, h - 4); cairo_fill(cr); }
	hline(cr, x, y, w - 1, 0.5); vline(cr, x, y, h - 1, 0.5);
	hline(cr, x + 1, y + 1, w - 3, 0); vline(cr, x + 1, y + 1, h - 3, 0);
	hline(cr, x, y + h - 1, w, 1); vline(cr, x + w - 1, y, h, 1);
	cairo_set_source_rgb(cr, f[0], f[1], f[2]); cairo_rectangle(cr, x + 1, y + h - 2, w - 2, 1); cairo_fill(cr); cairo_rectangle(cr, x + w - 2, y + 1, 1, h - 2); cairo_fill(cr);
}
/* a classic push button: white top and left, grey and black bottom and right (the VM's Effects... button); the default
   button has a black frame round it, a pressed one is flat with a grey line inside the black */
static void classic_button(cairo_t *cr, double x, double y, double w, double h, int state) {
	double f[3]; ui_classic_face(f);
	cairo_set_source_rgb(cr, f[0], f[1], f[2]); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
	if (state == 2) {
		cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, x + 1.5, y + 1.5, w - 3, h - 3); cairo_stroke(cr);
		return;
	}
	if (state == 4 || state == 5) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, h - 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); x++; y++; w -= 2; h -= 2; }
	hline(cr, x, y + h - 1, w, 0); vline(cr, x + w - 1, y, h, 0);
	hline(cr, x + 1, y + h - 2, w - 2, 0.5); vline(cr, x + w - 2, y + 1, h - 2, 0.5);
	hline(cr, x, y, w - 1, 1); vline(cr, x, y, h - 1, 1);
}
/* a small raised box with a black triangle: scroll arrows, the combo button (dir 0 up, 1 down) */
static void classic_arrow_button(cairo_t *cr, double x, double y, double w, double h, int dir, bool enabled) {
	ui_classic_edge(cr, x, y, w, h, 0, true);
	double cx = x + floor((w - 7) / 2.0), cy = y + floor((h - 4) / 2.0);
	for (int i = 0; i < 4; i++) {
		double yy = dir ? cy + i : cy + 3 - i;
		if (!enabled) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, cx + i + 1, yy + 1, 7 - 2 * i, 1); cairo_fill(cr); }
		if (enabled) cairo_set_source_rgb(cr, 0, 0, 0); else cairo_set_source_rgb(cr, 0.5, 0.5, 0.5);
		cairo_rectangle(cr, cx + i, yy, 7 - 2 * i, 1); cairo_fill(cr);
	}
}
/* the classic scroll bar track: white and face in a 1 px checker */
static void classic_track(cairo_t *cr, double x, double y, double w, double h) {
	static cairo_pattern_t *pat; static double pf = -1;
	double f[3]; ui_classic_face(f);
	if (!pat || pf != f[0]) {
		if (pat) cairo_pattern_destroy(pat);
		cairo_surface_t *t = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 2, 2);
		cairo_t *c = cairo_create(t);
		cairo_set_source_rgb(c, f[0], f[1], f[2]); cairo_paint(c);
		cairo_set_source_rgb(c, 1, 1, 1); cairo_rectangle(c, 0, 0, 1, 1); cairo_rectangle(c, 1, 1, 1, 1); cairo_fill(c);
		cairo_destroy(c);
		pat = cairo_pattern_create_for_surface(t); cairo_surface_destroy(t);
		cairo_pattern_set_extend(pat, CAIRO_EXTEND_REPEAT); cairo_pattern_set_filter(pat, CAIRO_FILTER_NEAREST);
		pf = f[0];
	}
	cairo_set_source(cr, pat); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
}

bool ui_basic_theme(double rgb[3]) {
	if (ui_scheme() != UI_SCHEME_BASIC) return false;
	const char *home = getenv("HOME");
	char p[600], line[128];
	snprintf(p, sizeof p, "%s/.config/wayhorn/appearance", home ? home : ".");
	FILE *f = fopen(p, "r");
	if (!f) { rgb[0] = 0.73; rgb[1] = 0.82; rgb[2] = 0.92; return true; }
	double h = 0.585, sa = 0.44, v = 0.89; int tr = 1;
	while (fgets(line, sizeof line, f)) { double x; int i;
		if (sscanf(line, "hue=%lf", &x) == 1) h = x; else if (sscanf(line, "sat=%lf", &x) == 1) sa = x;
		else if (sscanf(line, "bri=%lf", &x) == 1) v = x; else if (sscanf(line, "transparency=%d", &i) == 1) tr = i; }
	fclose(f);
	(void)tr;
	double hh = (h - floor(h)) * 6, ff = hh - (int)hh, pp = v * (1 - sa), qq = v * (1 - sa * ff), tt = v * (1 - sa * (1 - ff));
	switch ((int)hh % 6) { case 0: rgb[0] = v; rgb[1] = tt; rgb[2] = pp; break; case 1: rgb[0] = qq; rgb[1] = v; rgb[2] = pp; break;
	case 2: rgb[0] = pp; rgb[1] = v; rgb[2] = tt; break; case 3: rgb[0] = pp; rgb[1] = qq; rgb[2] = v; break;
	case 4: rgb[0] = tt; rgb[1] = pp; rgb[2] = v; break; default: rgb[0] = v; rgb[1] = pp; rgb[2] = qq; }
	return true;
}

/* Date and Time > Additional Clocks (~/.config/wayhorn/clocks "clockN=on|zone|name"): the clocks that are shown */
int ui_extra_clocks(struct ui_xclock out[2]) {
	const char *home = getenv("HOME"); char p[600], l[300]; int n = 0;
	snprintf(p, sizeof p, "%s/.config/wayhorn/clocks", home ? home : ".");
	FILE *f = fopen(p, "r");
	while (f && fgets(l, sizeof l, f) && n < 2) {
		int k, on; char z[64], nm[48] = "";
		if (sscanf(l, "clock%d=%d|%63[^|]|%47[^\n]", &k, &on, z, nm) >= 3 && on) {
			snprintf(out[n].zone, sizeof out[n].zone, "%s", z);
			snprintf(out[n].name, sizeof out[n].name, "%s", nm[0] ? nm : (k == 1 ? "Clock 1" : "Clock 2"));
			n++;
		}
	}
	if (f) fclose(f);
	return n;
}
/* the time now in another zone */
void ui_time_in_zone(const char *zone, struct tm *out) {
	char *old = getenv("TZ") ? strdup(getenv("TZ")) : NULL;
	setenv("TZ", zone, 1); tzset();
	time_t now = time(NULL); localtime_r(&now, out);
	if (old) { setenv("TZ", old, 1); free(old); } else unsetenv("TZ");
	tzset();
}
