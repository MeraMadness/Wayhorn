#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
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

static bool band_text;                                               /* ui_band_text() */
static bool dark_text;                                               /* ui_dark_text(): this program draws dark pages */

const char *ui_assets_dir(void) {
	const char *d = getenv("WAYHORN_ASSETS");
	return d ? d : "local-assets/wayhorn";
}

const char *ui_font = "Segoe UI 9";
const char *ui_font_bold = "Segoe UI Bold 9";

/* Every program of the shell runs the others by name (run("wayhorn-personalize --page ..."), "wayhorn-explorer ~ || xdg-open ~"):
 * put its own folder first on PATH (and the tools/ beside it, in a checkout), as the compositor does for itself, so they are
 * always the programs of the same build - never an older installed copy, wherever this one was started from. */
__attribute__((constructor)) static void ui_path_add_self(void) {
	char dir[1024];
	ssize_t r = readlink("/proc/self/exe", dir, sizeof dir - 1);
	if (r <= 0) return;
	dir[r] = 0;
	char *slash = strrchr(dir, '/');
	if (!slash) return;
	*slash = 0;
	const char *old = getenv("PATH");
	if (!old || !*old) old = "/usr/local/bin:/usr/bin:/bin";
	size_t n = strlen(dir);
	char want[2100]; snprintf(want, sizeof want, "%s:%s/../tools", dir, dir);
	size_t wn = strlen(want);
	if (!strncmp(old, want, wn) && (old[wn] == ':' || !old[wn])) return;   /* already first (the compositor put them there) */
	size_t len = 2 * n + strlen(old) + 16;
	char *path = malloc(len);
	if (!path) return;
	snprintf(path, len, "%s:%s/../tools:%s", dir, dir, old);
	setenv("PATH", path, 1);
	free(path);
}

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
			char *save = NULL;
			for (char *tok = strtok_r(line + 9, ",", &save); tok; tok = strtok_r(NULL, ",", &save))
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
	if (*name) add_theme_named(roots, 3, name, 0);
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

/* Vista's own icon for Wayhorn's windows (a window has only an app id, and several boxes share one: told by the title).
 * An asset, so a visual style with its own icons (the Longhorn builds) shows them; NULL when it is another window. */
static const char *own_window_icon(const char *id, const char *title) {
	static const struct { const char *id, *title, *file; } t[] = {
		{ "wayhorn-personalize", NULL, "controlpanel/c_personalize.png" }, { "wayhorn-taskmgr", NULL, "controlpanel/c_perf.png" },
		{ "wayhorn-run", NULL, "appicons/run_48.png" }, { "wayhorn-taskprops", NULL, "controlpanel/c_taskbar.png" }, { "wayhorn-mixer", NULL, "controlpanel/c_sound.png" },
		{ "wayhorn-sbprops", NULL, "controlpanel/c_sidebar.png" }, { "wayhorn-gadgets", NULL, "controlpanel/c_sidebar.png" },
		{ "wayhorn-gadgetopts", NULL, "controlpanel/c_sidebar.png" }, { "wayhorn-sysdm", NULL, "controlpanel/c_system.png" },
		{ "wayhorn-firewall", NULL, "controlpanel/c_firewall.png" }, { "wayhorn-sharepick", NULL, "explorer/computer_48.png" },
		{ "wayhorn-devmgr", NULL, "controlpanel/c_devmgr.png" }, { "wayhorn-showdesktop", NULL, "explorer/desktoproot_48.png" },
		{ "", "Device Manager", "controlpanel/c_devmgr.png" }, { "", "Driver File Details", "controlpanel/c_devmgr.png" },
		{ "", "Update Driver Software", "controlpanel/c_devmgr.png" }, { "", "Date and Time", "controlpanel/c_datetime.png" },
		{ "", "Date and Time Settings", "controlpanel/c_datetime.png" }, { "", "Time Zone Settings", "controlpanel/c_datetime.png" },
		{ "", "Internet Time Settings", "controlpanel/c_datetime.png" }, { "", "Keyboard Properties", "controlpanel/c_keyboard.png" },
		{ "", "Keyboard", "controlpanel/c_keyboard.png" }, { "", "Regional and Language Options", "controlpanel/c_clock.png" },
		{ "", "Game Controllers", "controlpanel/c_game.png" }, { "", "Bluetooth Devices", "controlpanel/c_bluetooth.png" },
		{ "", "Add Bluetooth Device Wizard", "controlpanel/c_bluetooth.png" }, { "", "Folder Options", "controlpanel/c_folderopts.png" },
		{ "", "Power Options", "controlpanel/c_power.png" }, { "", "Printers", "controlpanel/c_printers.png" },
		{ "", "User Accounts", "controlpanel/c_user.png" }, { "", "Windows Update", "controlpanel/c_update.png" },
		{ "", "Windows Firewall", "controlpanel/c_firewall.png" }, { "", "Programs and Features", "controlpanel/c_prog.png" },
		{ "", "Default Programs", "controlpanel/c_defaults.png" }, { "", "Problem Reports and Solutions", "controlpanel/c_problem.png" },
		{ "", "Performance Information and Tools", "controlpanel/c_perf.png" }, { "", "AutoPlay", "controlpanel/c_autoplay.png" },
		{ "", "Safely Remove Hardware", "controlpanel/c_hardware.png" }, { "", "Open With", "controlpanel/ap32_program.png" },
		{ "", "Burn a Disc", "explorer/discdvdr_48.png" }, { "", "Burn to Disc", "explorer/discdvdr_48.png" },
	};
	if (!id || strncmp(id, "wayhorn-", 8)) return NULL;
	bool shared = !strcmp(id, "wayhorn-controlpanel") || !strcmp(id, "wayhorn-datetime") || !strcmp(id, "wayhorn-wizard");
	for (size_t i = 0; i < sizeof t / sizeof *t; i++)
		if (t[i].title ? shared && title && !strcmp(title, t[i].title) : !strcmp(id, t[i].id)) return t[i].file;
	return NULL;
}

/* ---- the launchers (.desktop files): which icon belongs to a window's app id ----
 * By file name, then StartupWMClass, then the last part of a reversed-domain name, then the command. Read once, and again when one of
 * the folders changes: a program installed while the desktop runs gets its icon as well. */
struct launcher { char *file, *cls, *exec, *icon; };
static struct launcher *la; static int la_n, la_cap;
static struct { char path[600]; time_t mtime; } la_dir[48]; static int la_dirs;
bool ui_window_icon_generic;

static void launcher_read(const char *path, const char *name) {
	FILE *f = fopen(path, "r"); if (!f) return;
	char l[1024], cls[200] = "", ex[300] = "", icon[600] = ""; bool in = false;
	while (fgets(l, sizeof l, f)) {
		l[strcspn(l, "\r\n")] = 0;
		if (l[0] == '[') { if (in) break; in = !strcmp(l, "[Desktop Entry]"); continue; }
		if (!in) continue;
		if (!strncmp(l, "Icon=", 5)) snprintf(icon, sizeof icon, "%.*s", (int)sizeof icon - 1, l + 5);
		else if (!strncmp(l, "StartupWMClass=", 15)) snprintf(cls, sizeof cls, "%.*s", (int)sizeof cls - 1, l + 15);
		else if (!strncmp(l, "Exec=", 5)) {                                        /* the command's own name */
			char *p = l + 5, *e; if (*p == '"') { p++; e = strchr(p, '"'); } else e = strchr(p, ' ');
			if (e) *e = 0;
			char *b = strrchr(p, '/'); snprintf(ex, sizeof ex, "%.*s", (int)sizeof ex - 1, b ? b + 1 : p);
		}
	}
	fclose(f);
	if (!icon[0]) return;
	/* these run other programs: their name says nothing about the window */
	static const char *const runner[] = { "env", "sh", "bash", "flatpak", "python", "python3", "wine", "steam", "java", "electron", "gtk-launch", "xdg-open", "snap", "wayhorn-explorer" };
	for (size_t i = 0; i < sizeof runner / sizeof *runner; i++) if (!strcmp(ex, runner[i])) ex[0] = 0;
	if (la_n == la_cap) {
		int c = la_cap ? la_cap * 2 : 256; struct launcher *g = realloc(la, c * sizeof *g); if (!g) return;
		la = g; la_cap = c;
	}
	char base[300]; snprintf(base, sizeof base, "%.*s", (int)strlen(name) - 8, name);
	la[la_n++] = (struct launcher){ strdup(base), strdup(cls), strdup(ex), strdup(icon) };
}
static void launchers_in(const char *dir, int depth) {
	struct stat st; if (la_dirs >= 48 || stat(dir, &st) != 0) return;
	for (int i = 0; i < la_dirs; i++) if (!strcmp(la_dir[i].path, dir)) return;
	snprintf(la_dir[la_dirs].path, sizeof la_dir[0].path, "%s", dir); la_dir[la_dirs++].mtime = st.st_mtime;
	DIR *d = opendir(dir); struct dirent *e; if (!d) return;
	while ((e = readdir(d))) {
		size_t n = strlen(e->d_name); char p[900];
		if (e->d_name[0] == '.') continue;
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		if (n > 8 && !strcmp(e->d_name + n - 8, ".desktop")) launcher_read(p, e->d_name);
		else if (depth < 4 && !strchr(e->d_name, '.') && stat(p, &st) == 0 && S_ISDIR(st.st_mode)) launchers_in(p, depth + 1);   /* wine/Programs/... */
	}
	closedir(d);
}
static struct { char id[128]; const char *icon; } la_hit[128]; static int la_hits;
static void launchers_load(void) {
	static time_t looked; time_t now = time(NULL); struct stat st;
	if (looked && now >= looked && now - looked < 5) return;
	bool stale = !looked; looked = now ? now : 1;
	for (int i = 0; i < la_dirs && !stale; i++) stale = stat(la_dir[i].path, &st) != 0 || st.st_mtime != la_dir[i].mtime;
	if (!stale) return;
	for (int i = 0; i < la_n; i++) { free(la[i].file); free(la[i].cls); free(la[i].exec); free(la[i].icon); }
	la_n = la_dirs = la_hits = 0;
	int k = 0; for (int i = 0; i < ic_n; i++) if (ic[i].s) ic[k++] = ic[i];          /* icons not found before may be there now */
	ic_n = k;
	const char *home = getenv("HOME"), *xh = getenv("XDG_DATA_HOME"), *xd = getenv("XDG_DATA_DIRS"); char p[600];
	if (xh && *xh) snprintf(p, sizeof p, "%s/applications", xh); else snprintf(p, sizeof p, "%s/.local/share/applications", home ? home : "");
	launchers_in(p, 0);
	char *dirs = strdup(xd && *xd ? xd : "/usr/local/share:/usr/share"), *save = NULL;
	for (char *d = strtok_r(dirs, ":", &save); d; d = strtok_r(NULL, ":", &save)) { snprintf(p, sizeof p, "%s/applications", d); launchers_in(p, 0); }
	free(dirs);
	snprintf(p, sizeof p, "%s/.local/share/flatpak/exports/share/applications", home ? home : ""); launchers_in(p, 0);
	launchers_in("/var/lib/flatpak/exports/share/applications", 0);
}
static const char *launcher_icon(const char *id) {
	launchers_load();
	for (int i = 0; i < la_hits; i++) if (!strcmp(la_hit[i].id, id)) return la_hit[i].icon;
	const char *hit = NULL;
	for (int pass = 0; pass < 4 && !hit; pass++)
		for (int i = 0; i < la_n && !hit; i++) {
			const char *dot = strrchr(la[i].file, '.');
			const char *k = pass == 0 ? la[i].file : pass == 1 ? la[i].cls : pass == 2 ? (dot ? dot + 1 : "") : la[i].exec;
			if (*k && !strcasecmp(k, id)) hit = la[i].icon;
		}
	if (la_hits < 128 && strlen(id) < sizeof la_hit[0].id) { snprintf(la_hit[la_hits].id, sizeof la_hit[0].id, "%s", id); la_hit[la_hits++].icon = hit; }
	return hit;
}
/* the picture a window gave for itself: the compositor writes it there. "" when there is no place for it */
void ui_given_icon_path(const char *id, char *out, size_t n) {
	const char *r = getenv("XDG_RUNTIME_DIR"); char f[128]; size_t k = 0;
	for (const char *c = id ? id : ""; *c && k < sizeof f - 1; c++) f[k++] = isalnum((unsigned char)*c) || strchr("-_.", *c) ? *c : '_';
	f[k] = 0;
	if (r && *r && k) snprintf(out, n, "%s/wayhorn-icons/%s.png", r, f); else if (n) out[0] = 0;
}
static cairo_surface_t *given_icon(const char *id, int size) {
	char p[1200]; ui_given_icon_path(id, p, sizeof p);
	return p[0] && access(p, R_OK) == 0 ? ui_icon(p, size) : NULL;                /* (looked at first: ui_icon would remember that it was not there) */
}

cairo_surface_t *ui_window_icon(const char *id, const char *title, int size) {
	const char *f = own_window_icon(id, title); char p[1200];
	if (f) { cairo_surface_t *s = ui_icon(ui_asset(f, p, sizeof p), size); if (s) return s; }
	if (id && title && !strcmp(id, "wayhorn-wizard") && !strcmp(title, "Install Themes")) id = "wayhorn-themes";
	ui_window_icon_generic = false;
	if (!id || !*id || strchr(id, '/')) { ui_window_icon_generic = true; return ui_icon_or_app("", size); }
	cairo_surface_t *s = !strncmp(id, "wayhorn-", 8) ? ui_icon(id, size) : NULL;
	if (s) return s;
	const char *named = launcher_icon(id);                                         /* what its launcher says: Icon= is often not the window's name */
	if (named && (s = ui_icon(named, size))) return s;
	if ((s = ui_icon(id, size))) return s;
	if (!strncmp(id, "steam_app_", 10)) { snprintf(p, sizeof p, "steam_icon_%s", id + 10); if ((s = ui_icon(p, size))) return s; }
	if ((s = given_icon(id, size))) return s;                                      /* what the window itself brought (src/winicon.c) */
	ui_window_icon_generic = strcmp(id, "wayhorn-progress") != 0;
	return ui_icon_or_app(id, size);
}
cairo_surface_t *ui_icon_or_app(const char *name, int size) {
	char path[1200];
	const char *own = own_window_icon(name, NULL);                                 /* a launcher's Icon= as well: System Properties' */
	if (own) { cairo_surface_t *o = ui_icon(ui_asset(own, path, sizeof path), size); if (o) return o; }
	if (name && !strcmp(name, "wayhorn-progress")) {                               /* the copy box's window: shell32's own icon, with its hand-made 16 px size */
		snprintf(path, sizeof path, "%s/copybox/progress_%d.png", ui_assets_dir(), size <= 16 ? 16 : 32);
		cairo_surface_t *p = ui_icon(path, size); if (p) return p;
	}
	cairo_surface_t *s = ui_icon(name, size);
	if (s) return s;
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

/* paint a picture at the current scale with cairo's best filter, keeping the scaled copy with the picture (freed with it): a
 * 256 px icon shown at 64 was filtered down again at every redraw, more than half of what Explorer's redraws cost. The copy
 * is made at the same fraction of a pixel, so it is what cairo would have painted. The picture must not change afterwards. */
struct scaled { double kx, ky, fx, fy; cairo_surface_t *s; };
struct scaled_set { struct scaled e[4]; int next; };
static void scaled_free(void *d) { struct scaled_set *q = d; for (int i = 0; i < 4; i++) if (q->e[i].s) cairo_surface_destroy(q->e[i].s); free(q); }
void ui_paint_best(cairo_t *cr, cairo_surface_t *pic, double alpha) {
	static const cairo_user_data_key_t key;
	enum { PAD = 3 };
	cairo_matrix_t m; cairo_get_matrix(cr, &m);
	double pw = cairo_image_surface_get_width(pic) * m.xx, ph = cairo_image_surface_get_height(pic) * m.yy;
	if (gettid() != getpid() || m.xy != 0 || m.yx != 0 || m.xx <= 0 || m.yy <= 0 || (m.xx >= 1 && m.yy >= 1) || pw > 640 || ph > 640) {
		cairo_set_source_surface(cr, pic, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
		if (alpha < 1) cairo_paint_with_alpha(cr, alpha); else cairo_paint(cr);
		return;
	}
	struct scaled_set *q = cairo_surface_get_user_data(pic, &key);
	if (!q) { q = calloc(1, sizeof *q); if (!q || cairo_surface_set_user_data(pic, &key, q, scaled_free) != CAIRO_STATUS_SUCCESS) { free(q); return; } }
	double ix = floor(m.x0), iy = floor(m.y0), fx = m.x0 - ix, fy = m.y0 - iy;
	struct scaled *e = NULL;
	for (int i = 0; i < 4 && !e; i++) if (q->e[i].s && q->e[i].kx == m.xx && q->e[i].ky == m.yy && q->e[i].fx == fx && q->e[i].fy == fy) e = &q->e[i];
	if (!e) {
		e = &q->e[q->next++ % 4];
		if (e->s) cairo_surface_destroy(e->s);
		e->kx = m.xx; e->ky = m.yy; e->fx = fx; e->fy = fy;
		e->s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)ceil(pw + fx) + 2 * PAD, (int)ceil(ph + fy) + 2 * PAD);
		cairo_t *c = cairo_create(e->s);
		cairo_translate(c, PAD + fx, PAD + fy); cairo_scale(c, m.xx, m.yy);
		cairo_set_source_surface(c, pic, 0, 0); cairo_pattern_set_filter(cairo_get_source(c), CAIRO_FILTER_BEST); cairo_paint(c);
		cairo_destroy(c);
	}
	cairo_save(cr);
	cairo_identity_matrix(cr);
	cairo_set_source_surface(cr, e->s, ix - PAD, iy - PAD);
	if (alpha < 1) cairo_paint_with_alpha(cr, alpha); else cairo_paint(cr);
	cairo_restore(cr);
}

/* Most of the text of a redraw is the same as in the last one: a menu or a window redrawn for the pointer lays the same
 * words out again. The laid-out texts are kept (laid out anew when the scale of where it is drawn differs), and so are the widths. Only on the main thread. */
static uint32_t text_hash(const char *font, const char *text) {
	uint32_t h = 2166136261u;
	for (const char *c = font; *c; c++) h = (h ^ (unsigned char)*c) * 16777619u;
	h = (h ^ 1) * 16777619u;
	for (const char *c = text; *c; c++) h = (h ^ (unsigned char)*c) * 16777619u;
	return h ^ h >> 15;
}
static bool text_cacheable(const char *font, const char *text) { return gettid() == getpid() && strlen(font) < 64 && strlen(text) < 160; }
/* a one-line text ready to show; ul: the underlined letter's index, -1 for none. The caller unrefs it. */
static PangoLayout *text_layout(cairo_t *cr, const char *font, const char *text, double w, int align, int ul) {
	enum { N = 512 };
	static struct { char font[64], text[160]; int w, align, ul, sm; double m[4]; PangoLayout *l; } *c;
	int pw = (int)(w * PANGO_SCALE), sm = ui_font_smoothing(), k = -1;
	cairo_matrix_t mx; cairo_get_matrix(cr, &mx); const double m[4] = { mx.xx, mx.xy, mx.yx, mx.yy };
	if (text_cacheable(font, text)) {
		if (!c) c = calloc(N, sizeof *c);
		if (c) k = (int)((text_hash(font, text) ^ (uint32_t)pw * 2654435761u ^ (uint32_t)(ul + 1) * 31u ^ (uint32_t)align * 7u) % N);
		if (k >= 0 && c[k].l && c[k].w == pw && c[k].align == align && c[k].ul == ul && c[k].sm == sm && !strcmp(c[k].text, text) && !strcmp(c[k].font, font)) {
			if (memcmp(c[k].m, m, sizeof m)) { memcpy(c[k].m, m, sizeof m); pango_cairo_update_layout(cr, c[k].l); }   /* another scale: laid out anew (it is, even when nothing changed) */
			return g_object_ref(c[k].l);
		}
	}
	PangoLayout *layout = ui_layout(cr);
	pango_layout_set_font_description(layout, font_desc(font));
	pango_layout_set_width(layout, pw);
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	pango_layout_set_alignment(layout, align == 1 ? PANGO_ALIGN_CENTER : align == 2 ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
	pango_layout_set_text(layout, text, -1);
	if (ul >= 0) {
		PangoAttrList *al = pango_attr_list_new();
		PangoAttribute *u = pango_attr_underline_new(PANGO_UNDERLINE_SINGLE);
		u->start_index = ul; u->end_index = ul + 1;
		pango_attr_list_insert(al, u);
		pango_layout_set_attributes(layout, al);
		pango_attr_list_unref(al);
	}
	if (k >= 0) {
		if (c[k].l) g_object_unref(c[k].l);
		snprintf(c[k].font, sizeof c[k].font, "%s", font); snprintf(c[k].text, sizeof c[k].text, "%s", text);
		c[k].w = pw; c[k].align = align; c[k].ul = ul; c[k].sm = sm; memcpy(c[k].m, m, sizeof m); c[k].l = g_object_ref(layout);
	}
	return layout;
}

int ui_text(cairo_t *cr, const char *font, const char *text, double x, double y,
		double w, int align, double r, double g, double b, double a, bool shadow) {
	PangoLayout *layout = text_layout(cr, font, text, w, align, -1);
	int lw, lh;
	pango_layout_get_pixel_size(layout, &lw, &lh);
	if (shadow) {
		cairo_set_source_rgba(cr, 0, 0, 0, 0.55 * a);
		cairo_move_to(cr, x + 1, y + 1);
		pango_cairo_show_layout(cr, layout);
	}
	if (dark_text && ui_dark()) ui_dark_rgb(&r, &g, &b);
	if (band_text) { double v = r + g + b > 0.9 ? 0.88 : 1; r = g = b = v; }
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
	PangoLayout *layout = text_layout(cr, font, plain, w, align, ul);
	int lw, lh;
	pango_layout_get_pixel_size(layout, &lw, &lh);
	if (shadow) { /* the same faux-bold ui_text gives */
		cairo_set_source_rgba(cr, 0, 0, 0, 0.55 * a);
		cairo_move_to(cr, x + 1, y + 1);
		pango_cairo_show_layout(cr, layout);
	}
	if (dark_text && ui_dark()) ui_dark_rgb(&r, &g, &b);
	if (band_text) { double v = r + g + b > 0.9 ? 0.88 : 1; r = g = b = v; }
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
	enum { N = 1024 };
	static struct { char font[64], text[160]; int sm, w; bool on; } *c;
	int sm = ui_font_smoothing(), k = -1;
	if (text_cacheable(font, text)) {
		if (!c) c = calloc(N, sizeof *c);
		if (c) k = (int)(text_hash(font, text) % N);
		if (k >= 0 && c[k].on && c[k].sm == sm && !strcmp(c[k].text, text) && !strcmp(c[k].font, font)) return c[k].w;
	}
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
	if (k >= 0) { snprintf(c[k].font, sizeof c[k].font, "%s", font); snprintf(c[k].text, sizeof c[k].text, "%s", text); c[k].sm = sm; c[k].w = lw; c[k].on = true; }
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
/* an imported visual style's control (tools/msstyles-import.py writes controls/<part>.png): one state of it stretched over
 * the box (vs_draw) or at its own size centred in it (vs_glyph); false when no style is chosen or it lacks the part */
static bool vs_draw(cairo_t *cr, const char *part, int state, double x, double y, double w, double h) {
	int m[4], n; cairo_surface_t *s = ui_vstyle_part(part, m, &n);
	if (!s) return false;
	ui_vstyle_draw(cr, s, m, n, state, x, y, w, h, 1);
	return true;
}
static bool vs_glyph(cairo_t *cr, const char *part, int state, double x, double y, double w, double h) {
	int m[4], n; cairo_surface_t *s = ui_vstyle_part(part, m, &n);
	if (!s) return false;
	int fw = cairo_image_surface_get_width(s), fh = cairo_image_surface_get_height(s) / (n > 0 ? n : 1);
	static const int z[4] = { 0, 0, 0, 0 };
	ui_vstyle_draw(cr, s, z, n, state, floor(x + (w - fw) / 2), floor(y + (h - fh) / 2), fw, fh, 1);
	return true;
}
/* for the programs that draw a control themselves: the imported style's part over the box, or its glyph centred; false
 * when there is no style, it lacks the part, or the page is dark (dark mode keeps its own look) */
bool ui_vstyle_control(cairo_t *cr, const char *part, int state, double x, double y, double w, double h) {
	if (dark_text && ui_dark()) return false;
	return vs_draw(cr, part, state, x, y, w, h);
}
bool ui_vstyle_glyph(cairo_t *cr, const char *part, int state, double x, double y, double w, double h) {
	if (dark_text && ui_dark()) return false;
	return vs_glyph(cr, part, state, x, y, w, h);
}
int ui_button_state(bool enabled, bool hot, bool down, bool def) {
	if (!enabled) return 3;
	if (down) return 2;
	if (def) return hot ? 5 : 4;
	return hot ? 1 : 0;
}
static void dark_button(cairo_t *cr, double x, double y, double w, double h, int state) {   /* states: 0 normal, 1 hot, 2 pressed, 3 disabled, 4 default */
	double r = 3, x0 = x + 0.5, y0 = y + 0.5, w0 = w - 1, h0 = h - 1;
	cairo_new_path(cr);
	cairo_arc(cr, x0 + w0 - r, y0 + r, r, -M_PI / 2, 0); cairo_arc(cr, x0 + w0 - r, y0 + h0 - r, r, 0, M_PI / 2);
	cairo_arc(cr, x0 + r, y0 + h0 - r, r, M_PI / 2, M_PI); cairo_arc(cr, x0 + r, y0 + r, r, M_PI, 3 * M_PI / 2); cairo_close_path(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	double t = state == 1 ? 0.06 : state == 2 ? -0.05 : 0;
	if (state == 3) { cairo_pattern_add_color_stop_rgb(g, 0, 0.17, 0.17, 0.18); cairo_pattern_add_color_stop_rgb(g, 1, 0.13, 0.13, 0.14); }
	else { cairo_pattern_add_color_stop_rgb(g, 0, 0.30 + t, 0.31 + t, 0.33 + t * 1.5); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.22 + t, 0.23 + t, 0.25 + t * 1.5);
	       cairo_pattern_add_color_stop_rgb(g, 0.5, 0.16 + t, 0.17 + t, 0.19 + t * 1.5); cairo_pattern_add_color_stop_rgb(g, 1, 0.20 + t, 0.21 + t, 0.24 + t * 1.5); }
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	if (state == 1 || state == 4) cairo_set_source_rgb(cr, 0.38, 0.62, 0.95); else if (state == 3) cairo_set_source_rgb(cr, 0.26, 0.26, 0.28); else cairo_set_source_rgb(cr, 0.46, 0.47, 0.50);
	cairo_set_line_width(cr, 1); cairo_stroke(cr);
}
void ui_button_frame(cairo_t *cr, double x, double y, double w, double h, int state) {
	if (ui_classic()) { classic_button(cr, x, y, w, h, state); return; }
	if (dark_text && ui_dark()) { dark_button(cr, x, y, w, h, state); return; }   /* a dark page: Media Center's dark glass button */
	{ static const int map[6] = { 0, 1, 2, 3, 4, 1 };          /* PUSHBUTTON: normal, hot, pressed, disabled, defaulted; default+hot shows hot */
	  if (vs_draw(cr, "controls/button", map[state < 0 || state > 5 ? 0 : state], x, y, w, h)) return; }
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
	int st = !enabled ? 3 : down ? 2 : hot ? 1 : 0;
	if (vs_glyph(cr, "controls/check", (checked ? 4 : 0) + st, x, y, 13, 13)) return;   /* CHECKBOX: unchecked, checked, mixed (4 each) */
	cairo_surface_t *sp = sprite("check.png");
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
	int st = !enabled ? 3 : down ? 2 : hot ? 1 : 0;
	if (vs_glyph(cr, "controls/radio", (checked ? 4 : 0) + st, x, y, 13, 13)) return;
	cairo_surface_t *sp = sprite("radio.png");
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
	{ int st = !enabled ? 3 : open ? 2 : hot ? 1 : 0;           /* Combobox READONLY and its drop-down glyph */
	  if (!(dark_text && ui_dark()) && vs_draw(cr, "controls/combo", st, x, y, w, h)) {
		  if (!vs_glyph(cr, "controls/combo_button_glyph", st, x + w - 19, y, 17, h)) { cairo_surface_t *a = sprite("combo_arrow.png"); if (a) paint_frame_at(cr, a, x + w - 17, y + (h - 19) / 2 + 1, 10, 19, enabled ? 0 : 3); }
		  return;
	  } }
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
	if (!(dark_text && ui_dark()) && ui_vstyle_part("controls/scroll_arrow", NULL, NULL)) {   /* the style's track, arrow buttons, thumb, gripper */
		if (!vs_draw(cr, "controls/scroll_track_v", 0, x, y, 17, h)) { cairo_rectangle(cr, x, y, 17, h); cairo_set_source_rgb(cr, 0.94, 0.94, 0.94); cairo_fill(cr); }
		vs_draw(cr, "controls/scroll_arrow", 0, x, y, 17, 17); vs_glyph(cr, "controls/scroll_arrow_glyph", 0, x, y, 17, 17);              /* up, normal */
		vs_draw(cr, "controls/scroll_arrow", 4, x, y + h - 17, 17, 17); vs_glyph(cr, "controls/scroll_arrow_glyph", 4, x, y + h - 17, 17, 17);   /* down */
		if (thumb_h > 8) {
			double ty = y + 16 + thumb_y;
			vs_draw(cr, "controls/scroll_thumb_v", hot ? 1 : 0, x, ty, 17, thumb_h);
			if (thumb_h > 20) vs_glyph(cr, "controls/scroll_gripper_v", hot ? 1 : 0, x, ty, 17, thumb_h);
		}
		return;
	}
	if (dark_text && ui_dark()) {                              /* dark mode: a dark track, light arrows, a grey thumb */
		cairo_rectangle(cr, x, y, 17, h); cairo_set_source_rgb(cr, 0.13, 0.13, 0.14); cairo_fill(cr);
		cairo_new_path(cr); cairo_move_to(cr, x + 5, y + 10); cairo_line_to(cr, x + 12, y + 10); cairo_line_to(cr, x + 8.5, y + 6); cairo_close_path(cr);
		cairo_move_to(cr, x + 5, y + h - 10); cairo_line_to(cr, x + 12, y + h - 10); cairo_line_to(cr, x + 8.5, y + h - 6); cairo_close_path(cr); cairo_set_source_rgb(cr, 0.72, 0.72, 0.74); cairo_fill(cr);
		if (thumb_h > 8) {
			double ty = y + 16 + thumb_y, k = hot ? 0.10 : 0; cairo_pattern_t *g = cairo_pattern_create_linear(x + 2, 0, x + 15, 0);
			cairo_pattern_add_color_stop_rgb(g, 0, 0.36 + k, 0.36 + k, 0.38 + k); cairo_pattern_add_color_stop_rgb(g, 1, 0.25 + k, 0.25 + k, 0.27 + k);
			cairo_rectangle(cr, x + 2, ty, 13, thumb_h); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
			cairo_rectangle(cr, x + 2.5, ty + 0.5, 12, thumb_h - 1); cairo_set_source_rgb(cr, 0.48, 0.48, 0.50); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		}
		return;
	}
	cairo_rectangle(cr, x, y, 17, h); cairo_set_source_rgb(cr, 0.94, 0.94, 0.94); cairo_fill(cr);
	cairo_surface_t *ar = sprite("scroll_arrows.png"), *th = sprite("scroll_thumb.png");
	if (ar) { paint_frame_at(cr, ar, x + 0.5, y, 16, 16, 0); paint_frame_at(cr, ar, x + 0.5, y + h - 16, 16, 16, 4); }
	if (th && thumb_h > 8) {                                   /* 3-slice: top cap, stretched middle, bottom cap */
		double ty = y + 16 + thumb_y, top = hot ? 28 : 1, sh = hot ? 24 : 25, cap = 5, fx = x + 3;   /* the picture's frames: rows 1-25 normal, 28-51 hot */
		struct { double sy, sh, dy, dh; } p[3] = { { 0, cap, ty, cap }, { cap, sh - 2 * cap, ty + cap, thumb_h - 2 * cap }, { sh - cap, cap, ty + thumb_h - cap, cap } };
		for (int i = 0; i < 3; i++) {
			cairo_save(cr);
			cairo_rectangle(cr, fx, p[i].dy, 11, p[i].dh); cairo_clip(cr);
			cairo_translate(cr, fx, p[i].dy); cairo_scale(cr, 1, p[i].dh / p[i].sh);
			cairo_set_source_surface(cr, th, 0, -(top + p[i].sy));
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
	if (dark_text && ui_dark()) { cairo_set_source_rgb(cr, 0.09, 0.09, 0.10); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.36, 0.37, 0.40); cairo_set_line_width(cr, 1); cairo_stroke(cr); return; }
	if (ui_vstyle_part("controls/listbox", NULL, NULL)) {        /* the style's frame over a white field */
		cairo_new_path(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
		vs_draw(cr, "controls/listbox", 0, x, y, w, h); return;
	}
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
	if (dark_text && ui_dark()) { cairo_set_source_rgb(cr, 0.12, 0.12, 0.13); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.32, 0.33, 0.36); cairo_set_line_width(cr, 1); cairo_stroke(cr); return; }
	if (ui_vstyle_part("controls/tab_pane", NULL, NULL)) { cairo_new_path(cr); vs_draw(cr, "controls/tab_pane", 0, x, y, w, h); return; }   /* Tab PANE */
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
	bool dk = dark_text && ui_dark();                         /* a dark page: the tab is the page's charcoal */
	if (!dk && vs_draw(cr, "controls/tab_selected", 2, x, y, w, page_y - y + 1)) return;   /* TOPTABITEM, selected */
	cairo_rectangle(cr, x + 0.5, y + 0.5, w - 1, page_y - y + 1);
	if (dk) cairo_set_source_rgb(cr, 0.12, 0.12, 0.13); else cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
	if (dk) cairo_set_source_rgb(cr, 0.32, 0.33, 0.36); else cairo_set_source_rgb(cr, 0.537, 0.549, 0.584); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	cairo_rectangle(cr, x + 1, page_y, w - 2, 2); if (dk) cairo_set_source_rgb(cr, 0.12, 0.12, 0.13); else cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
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
	if (!(dark_text && ui_dark()) && vs_draw(cr, "controls/tab", 0, x, y, w, 18)) return;   /* TABITEM, normal */
	if (dark_text && ui_dark()) {                              /* a dark page: the same sheen, dark (Media Center's tabs) */
		for (int i = 0; i < 17; i++) { double g = 0.26 - (252 - v[i]) / 255.0 * 0.9; cairo_set_source_rgb(cr, g, g, g + 0.01); cairo_rectangle(cr, x, y + 1 + i, w, 1); cairo_fill(cr); }
		cairo_set_source_rgb(cr, 0.36, 0.37, 0.40);
		cairo_rectangle(cr, x, y, w, 1); cairo_fill(cr);
		if (left_border) { cairo_rectangle(cr, x, y, 1, 18); cairo_fill(cr); }
		if (right_border) { cairo_rectangle(cr, x + w - 1, y, 1, 18); cairo_fill(cr); }
		return;
	}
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


/* ---------- the Windows Media Player taskbar toolbar ----------
 * Vista draws it with a WMP skin (wmploc.dll TASKBAR.WSZ): a 170 x 25 background (image 2174), the transport button group
 * (2033 up, 2037 hover, 2036 down, 2035 disabled) whose buttons are the colours of its map (bitmap 2034), the pause button over
 * play while playing (2043 / 2044 / 2045, map 2042), the two small buttons on the right (2066 / 2067 / 2068, map 2065) and the
 * volume slider the arrow opens (2100 track, 2101 filled, 2102..2104 thumb). The images are the ones of local-assets/wmp. */

enum { WMPI_BG, WMPI_UP, WMPI_HOVER, WMPI_DOWN, WMPI_DIS, WMPI_PAUSE, WMPI_PAUSE_H, WMPI_PAUSE_D, WMPI_SIDE, WMPI_SIDE_H, WMPI_SIDE_D,
	WMPI_VOL, WMPI_VOL_FILL, WMPI_THUMB, WMPI_THUMB_H, WMPI_THUMB_D, WMPI_N };
static cairo_surface_t *wmp_img[WMPI_N];
static cairo_surface_t *wmp_mask[UI_WMP_N];      /* each button's area, from the colour maps */
static bool wmp_loaded;

static void wmp_load(void) {
	if (wmp_loaded) return;
	wmp_loaded = true;
	static const char *f[WMPI_N] = { "png/2174", "png/2033", "png/2037", "png/2036", "png/2035", "png/2043", "png/2044", "png/2045",
		"png/2066", "png/2067", "png/2068", "png/2100", "png/2101", "png/2102", "png/2103", "png/2104" };
	char path[1024];
	for (int i = 0; i < WMPI_N; i++) {
		snprintf(path, sizeof path, "%s/wmp/%s.png", ui_assets_dir(), f[i]);
		cairo_surface_t *im = cairo_image_surface_create_from_png(path);
		if (cairo_surface_status(im) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(im); im = NULL; }
		wmp_img[i] = im;
	}
	/* the maps: one colour a button; masks are made at the toolbar's coordinates (the side map sits at x 155, pause's at 73) */
	static const struct { const char *map; int dx; uint32_t rgb; int idx; } m[] = {
		{ "bmp/2034", 0, 0xFF0000, UI_WMP_STOP }, { "bmp/2034", 0, 0xFFFF00, UI_WMP_PREV }, { "bmp/2034", 0, 0x00FF00, UI_WMP_PLAY },
		{ "bmp/2034", 0, 0x00FFFF, UI_WMP_NEXT }, { "bmp/2034", 0, 0x0000FF, UI_WMP_MUTE }, { "bmp/2034", 0, 0xEC008C, UI_WMP_VOLUME },
		{ "bmp/2034", 0, 0xFF00FF, UI_WMP_ICON }, { "bmp/2065", 155, 0xF7941D, UI_WMP_SWITCH }, { "bmp/2065", 155, 0xFFFFFF, UI_WMP_RESTORE },
	};
	for (unsigned k = 0; k < sizeof m / sizeof *m; k++) {
		snprintf(path, sizeof path, "%s/wmp/%s.png", ui_assets_dir(), m[k].map);
		cairo_surface_t *src = cairo_image_surface_create_from_png(path);
		if (cairo_surface_status(src) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(src); continue; }
		cairo_surface_t *src32 = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, cairo_image_surface_get_width(src), cairo_image_surface_get_height(src));
		{ cairo_t *c = cairo_create(src32); cairo_set_source_surface(c, src, 0, 0); cairo_paint(c); cairo_destroy(c); }
		cairo_surface_flush(src32);
		cairo_surface_t *mk = cairo_image_surface_create(CAIRO_FORMAT_A8, UI_WMP_W, UI_WMP_H);
		cairo_surface_flush(mk);
		int sw = cairo_image_surface_get_width(src32), sh = cairo_image_surface_get_height(src32), ss = cairo_image_surface_get_stride(src32);
		int ms = cairo_image_surface_get_stride(mk);
		unsigned char *sp = cairo_image_surface_get_data(src32), *mp = cairo_image_surface_get_data(mk);
		for (int y = 0; y < sh && y < UI_WMP_H; y++)
			for (int x = 0; x < sw && x + m[k].dx < UI_WMP_W; x++)
				if ((((uint32_t *)(sp + y * ss))[x] & 0xFFFFFF) == m[k].rgb) mp[y * ms + x + m[k].dx] = 255;
		cairo_surface_mark_dirty(mk);
		wmp_mask[m[k].idx] = mk;
		cairo_surface_destroy(src32); cairo_surface_destroy(src);
	}
}

/* the button at (x, y) of the toolbar, -1 none */
int ui_wmp_hit(double x, double y) {
	wmp_load();
	int ix = (int)x, iy = (int)y;
	if (ix < 0 || iy < 0 || ix >= UI_WMP_W || iy >= UI_WMP_H) return -1;
	for (int i = 0; i < UI_WMP_N; i++) {
		if (!wmp_mask[i]) continue;
		cairo_surface_flush(wmp_mask[i]);
		if (cairo_image_surface_get_data(wmp_mask[i])[iy * cairo_image_surface_get_stride(wmp_mask[i]) + ix]) return i;
	}
	return -1;
}

/* the volume slider (over the transport buttons while it is open): its place, and the volume at x */
struct rect ui_wmp_volume_rect(void) { return (struct rect){ UI_WMP_VOL_X, UI_WMP_VOL_Y, 84, 17 }; }
int ui_wmp_volume_at(double x) {
	double v = (x - (UI_WMP_VOL_X + 6)) / (84 - 12) * 100;
	return v < 0 ? 0 : v > 100 ? 100 : (int)lround(v);
}

static void wmp_paint_masked(cairo_t *cr, cairo_surface_t *im, double dx, int button) {
	if (!im) return;
	if (button < 0 || !wmp_mask[button]) { cairo_set_source_surface(cr, im, dx, 0); cairo_paint(cr); return; }
	cairo_set_source_surface(cr, im, dx, 0);
	cairo_mask_surface(cr, wmp_mask[button], 0, 0);
}

/* status: 0 stopped, 1 playing, 2 paused; hover / down: the button under the pointer / pressed, or -1;
 * volume: -1 the slider closed, else the volume shown on it (percent) */
void ui_wmp_toolbar(cairo_t *cr, double ox, double oy, int status, bool muted, int hover, int down, bool can_prev, bool can_next, int volume) {
	wmp_load();
	cairo_save(cr);
	cairo_translate(cr, ox, oy);
	if (wmp_img[WMPI_BG]) { cairo_set_source_surface(cr, wmp_img[WMPI_BG], 0, 0); cairo_paint(cr); }

	/* the transport group: every button in its own state */
	bool dis[UI_WMP_N] = { false };
	dis[UI_WMP_STOP] = status == 0; dis[UI_WMP_PREV] = !can_prev || status == 0; dis[UI_WMP_NEXT] = !can_next || status == 0;
	for (int b = UI_WMP_STOP; b <= UI_WMP_ICON; b++) {
		if (b == UI_WMP_PLAY && status == 1) continue;                       /* playing: the pause button is drawn there */
		if (volume >= 0 && b >= UI_WMP_STOP && b <= UI_WMP_NEXT) continue;    /* the slider covers them */
		int st = dis[b] ? WMPI_DIS : down == b || (b == UI_WMP_MUTE && muted) ? WMPI_DOWN : hover == b ? WMPI_HOVER : WMPI_UP;
		if (b == UI_WMP_VOLUME && volume >= 0) st = WMPI_DOWN;
		wmp_paint_masked(cr, wmp_img[st], 0, b);
	}
	if (status == 1 && volume < 0) {
		int st = down == UI_WMP_PLAY ? WMPI_PAUSE_D : hover == UI_WMP_PLAY ? WMPI_PAUSE_H : WMPI_PAUSE;
		if (wmp_img[st]) { cairo_set_source_surface(cr, wmp_img[st], 73, 0); cairo_paint(cr); }
	}
	/* the two small buttons on the right */
	for (int b = UI_WMP_SWITCH; b <= UI_WMP_RESTORE; b++) {
		int st = down == b ? WMPI_SIDE_D : hover == b ? WMPI_SIDE_H : WMPI_SIDE;
		wmp_paint_masked(cr, wmp_img[st], 155, b);
	}
	/* the volume slider */
	if (volume >= 0 && wmp_img[WMPI_VOL]) {
		double vx = UI_WMP_VOL_X, vy = UI_WMP_VOL_Y;
		cairo_set_source_surface(cr, wmp_img[WMPI_VOL], vx, vy); cairo_paint(cr);
		double tx = vx + 6 + (84 - 12) * volume / 100.0;                     /* the thumb's centre */
		if (wmp_img[WMPI_VOL_FILL]) {
			cairo_save(cr); cairo_rectangle(cr, vx, vy, tx - vx, 17); cairo_clip(cr);
			cairo_set_source_surface(cr, wmp_img[WMPI_VOL_FILL], vx, vy); cairo_paint(cr); cairo_restore(cr);
		}
		int th = down == UI_WMP_SLIDER ? WMPI_THUMB_D : hover == UI_WMP_SLIDER ? WMPI_THUMB_H : WMPI_THUMB;
		if (wmp_img[th]) { cairo_set_source_surface(cr, wmp_img[th], lround(tx - 6), vy); cairo_paint(cr); }
	}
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
		ui_paint_best(cr, img, 0.40);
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
	} else if (dark_text && ui_dark()) {                              /* dark: a blue glow, brighter when selected */
		bool sel = kind == 1;
		glass_path(cr, x + 0.5, y + 0.5, w - 1, h - 1, radius);
		cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
		if (sel) { cairo_pattern_add_color_stop_rgb(g, 0, 0.16, 0.42, 0.72); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.10, 0.33, 0.62); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.07, 0.27, 0.55); cairo_pattern_add_color_stop_rgb(g, 1, 0.09, 0.32, 0.62); }
		else { cairo_pattern_add_color_stop_rgba(g, 0, 0.30, 0.55, 0.85, 0.35); cairo_pattern_add_color_stop_rgba(g, 1, 0.20, 0.45, 0.80, 0.25); }
		cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
		cairo_set_source_rgba(cr, 0.45, 0.70, 1.0, sel ? 0.9 : 0.6); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		glass_path(cr, x + 1.5, y + 1.5, w - 3, h - 3, radius - 1 > 0 ? radius - 1 : 0.5);
		cairo_set_source_rgba(cr, 1, 1, 1, sel ? 0.18 : 0.10); cairo_stroke(cr);
	} else if ((kind == 0 || kind == 1) && ui_vstyle_part("controls/listitem", NULL, NULL)) {   /* the style's selection: hot / selected */
		vs_draw(cr, "controls/listitem", kind == 1 ? 1 : 0, x, y, w, h);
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
static int fx_dark;                                                  /* "dark=": 0 light, 1 dark, 2 as the system says */
static char fx_vstyle[1024];                                         /* "visual_style=": an imported .msstyles (tools/msstyles-import.py) */
int ui_scheme(void) {
	static int sch = UI_SCHEME_AERO; static time_t seen = -1; static long seen_ns = -1;
	const char *home = getenv("HOME"); char p[600], line[1100]; struct stat st;
	snprintf(p, sizeof p, "%s/.config/wayhorn/appearance", home ? home : ".");
	if (stat(p, &st) != 0) { fx_smooth = 2; fx_shadows = 1; fx_drag = 1; fx_dark = 0; fx_vstyle[0] = 0; return sch = UI_SCHEME_AERO; }
	if (st.st_mtim.tv_sec == seen && st.st_mtim.tv_nsec == seen_ns) return sch;
	seen = st.st_mtim.tv_sec; seen_ns = st.st_mtim.tv_nsec;
	FILE *f = fopen(p, "r"); int key = -1, tr = 1, i;
	fx_smooth = 2; fx_shadows = 1; fx_drag = 1; fx_dark = 0; fx_vstyle[0] = 0;
	while (f && fgets(line, sizeof line, f)) {
		if (!strncmp(line, "visual_style=", 13)) { snprintf(fx_vstyle, sizeof fx_vstyle, "%s", line + 13); fx_vstyle[strcspn(fx_vstyle, "\r\n")] = 0; }
		if (sscanf(line, "dark=%d", &i) == 1) fx_dark = i;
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
/* Dark mode (Personalization > Window Color and Appearance), in the manner of Windows 7 Media Center's black: "dark=1" always,
 * "dark=2" when the system prefers dark (GTK_THEME ending in ":dark", or GNOME's color-scheme set to prefer-dark, asked every
 * 5 s). The classic schemes stay light, as they were. */
static bool system_dark(void) {
	static bool v; static time_t asked;
	time_t now = time(NULL);
	if (asked && now - asked < 5) return v;
	asked = now;
	const char *gt = getenv("GTK_THEME");
	if (gt && strstr(gt, ":dark")) return v = true;
	gchar *out = NULL;
	if (g_spawn_command_line_sync("gsettings get org.gnome.desktop.interface color-scheme", &out, NULL, NULL, NULL) && out) v = strstr(out, "prefer-dark") != NULL;
	else v = false;
	g_free(out);
	return v;
}
int ui_dark_pref(void) { ui_scheme(); return fx_dark; }
/* The imported visual style (Appearance Settings > an imported scheme; tools/msstyles-import.py writes its folder): its
 * pictures for a part of the shell, "<folder>/<part>.png", with the margins and state count of its style.ini
 * ("<part>.margins=L R T B", "<part>.count=N"). NULL when no style is chosen, under Classic, or the style lacks the part.
 * The surface is cached until the style changes. */
cairo_surface_t *ui_vstyle_part(const char *part, int margins[4], int *count) {
	static char dir[1024]; static struct { char name[64]; cairo_surface_t *s; int m[4], n; } cache[96]; static int nc;
	ui_scheme();
	if (strcmp(dir, fx_vstyle)) {                                    /* another style: forget the pictures */
		for (int i = 0; i < nc; i++) if (cache[i].s) cairo_surface_destroy(cache[i].s);
		nc = 0; snprintf(dir, sizeof dir, "%s", fx_vstyle);
	}
	if (!dir[0] || ui_classic()) return NULL;
	for (int i = 0; i < nc; i++) if (!strcmp(cache[i].name, part)) { if (margins) memcpy(margins, cache[i].m, sizeof cache[i].m); if (count) *count = cache[i].n; return cache[i].s; }
	if (nc >= 96) return NULL;
	char p[1200]; snprintf(p, sizeof p, "%s/%s.png", dir, part);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	int m[4] = { 0, 0, 0, 0 }, n = 1;
	snprintf(p, sizeof p, "%s/style.ini", dir);
	FILE *f = fopen(p, "r"); char line[256]; size_t pl = strlen(part);
	while (f && fgets(line, sizeof line, f)) {
		if (strncmp(line, part, pl) || line[pl] != '.') continue;
		int a, b, c, d;
		if (sscanf(line + pl, ".margins=%d %d %d %d", &a, &b, &c, &d) == 4) { m[0] = a; m[1] = b; m[2] = c; m[3] = d; }
		else if (sscanf(line + pl, ".count=%d", &a) == 1 && a > 0) n = a;
	}
	if (f) fclose(f);
	snprintf(cache[nc].name, sizeof cache[nc].name, "%s", part); cache[nc].s = s; memcpy(cache[nc].m, m, sizeof m); cache[nc].n = n; nc++;
	if (margins) memcpy(margins, m, sizeof m);
	if (count) *count = n;
	return s;
}
/* Desktop Icon Settings > Icon set: ~/.config/wayhorn/icon-set names an imported style whose icons are used with every theme,
 * or "vista" for Vista's own; without the file each theme brings its own. Read again when the file changes. */
static const char *icon_set(void) {
	static char set[80]; static struct timespec seen; static bool have;
	const char *home = getenv("HOME"); char p[600]; struct stat st;
	snprintf(p, sizeof p, "%s/.config/wayhorn/icon-set", home ? home : ".");
	if (stat(p, &st) != 0) { have = false; return ""; }
	if (have && st.st_mtim.tv_sec == seen.tv_sec && st.st_mtim.tv_nsec == seen.tv_nsec) return set;
	have = true; seen = st.st_mtim; set[0] = 0;
	FILE *f = fopen(p, "r"); if (f) { if (!fgets(set, sizeof set, f)) set[0] = 0; fclose(f); }
	set[strcspn(set, "\r\n")] = 0;
	if (strchr(set, '/') || set[0] == '.') set[0] = 0;
	return set;
}
const char *ui_icon_set_asset(const char *set, const char *rel, char *out, size_t n) {
	if (set[0] && strcmp(set, "vista")) {
		const char *home = getenv("HOME");
		snprintf(out, n, "%s/.local/share/wayhorn/styles/%s/assets/%s", home ? home : ".", set, rel);
		if (access(out, R_OK) == 0) return out;
	}
	snprintf(out, n, "%s/%s", ui_assets_dir(), rel);
	return out;
}
const char *ui_asset(const char *rel, char *out, size_t n) {
	if (!strncmp(rel, "explorer/", 9) || !strncmp(rel, "icons/", 6) || !strncmp(rel, "controlpanel/", 13)) {
		const char *set = icon_set();
		if (set[0]) return ui_icon_set_asset(set, rel, out, n);
	}
	if (!ui_classic() && !ui_dark() && fx_vstyle[0]) { snprintf(out, n, "%s/assets/%s", fx_vstyle, rel); if (access(out, R_OK) == 0) return out; }
	snprintf(out, n, "%s/%s", ui_assets_dir(), rel);
	return out;
}
int ui_longhorn(void) {
	static char dir[1024]; static int kind;
	ui_scheme();
	if (ui_classic() || ui_dark()) return 0;
	if (strcmp(dir, fx_vstyle)) {
		double c[3]; snprintf(dir, sizeof dir, "%s", fx_vstyle);
		kind = !dir[0] ? 0 : ui_vstyle_part("sidebar/background", NULL, NULL) ? UI_LH_PLEX : ui_vstyle_color("taskbar/startbutton.label", c) ? UI_LH_BETA1 : ui_vstyle_part("explorer/back", NULL, NULL) ? UI_LH_4074 : 0;
	}
	return kind;
}
/* one state of a part (its pictures stacked top to bottom), nine-sliced into x, y, w, h: the corners kept, the edges and
 * the middle stretched, as Windows draws a style's SIZINGMARGINS */
/* a colour of the imported visual style, from its style.ini ("start/userpane.text=#FFFFFF"); false without one */
bool ui_vstyle_color(const char *key, double rgb[3]) {
	ui_scheme();
	if (!fx_vstyle[0] || ui_classic()) return false;
	/* the file's colours are kept, and read again only when the style or the file changes: a menu asks for a dozen per redraw */
	static char dir[1024]; static struct timespec seen; static struct { char key[64]; double c[3]; } col[96]; static int nc;
	char p[1200], line[256]; snprintf(p, sizeof p, "%s/style.ini", fx_vstyle);
	struct stat st; if (stat(p, &st) != 0) return false;
	if (strcmp(dir, fx_vstyle) || st.st_mtim.tv_sec != seen.tv_sec || st.st_mtim.tv_nsec != seen.tv_nsec) {
		FILE *f = fopen(p, "r"); if (!f) return false;
		snprintf(dir, sizeof dir, "%s", fx_vstyle); seen = st.st_mtim; nc = 0;
		unsigned r, g, b; char k[64];
		while (nc < 96 && fgets(line, sizeof line, f))
			if (sscanf(line, "%63[^=]=#%2x%2x%2x", k, &r, &g, &b) == 4) { snprintf(col[nc].key, sizeof col[nc].key, "%s", k); col[nc].c[0] = r / 255.0; col[nc].c[1] = g / 255.0; col[nc].c[2] = b / 255.0; nc++; }
		fclose(f);
	}
	for (int i = 0; i < nc; i++) if (!strcmp(col[i].key, key)) { memcpy(rgb, col[i].c, sizeof col[i].c); return true; }
	return false;
}
void ui_vstyle_draw(cairo_t *cr, cairo_surface_t *s, const int m[4], int count, int state, double x, double y, double w, double h, double alpha) {
	if (!s || w <= 0 || h <= 0) return;
	int iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s) / (count > 0 ? count : 1);
	if (state < 0) state = 0; if (state >= count) state = count - 1;
	double sy = state * ih;
	double L = m[0], R = m[1], T = m[2], B = m[3];
	if (L + R > w) L = R = w / 2; if (T + B > h) T = B = h / 2;
	double sx[3] = { 0, m[0], iw - m[1] }, sw[3] = { m[0], iw - m[0] - m[1], m[1] };
	double syy[3] = { 0, m[2], ih - m[3] }, sh[3] = { m[2], ih - m[2] - m[3], m[3] };
	double dx[3] = { x, x + L, x + w - R }, dw[3] = { L, w - L - R, R };
	double dy[3] = { y, y + T, y + h - B }, dh[3] = { T, h - T - B, B };
	for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) {
		if (sw[i] <= 0 || sh[j] <= 0 || dw[i] <= 0 || dh[j] <= 0) continue;
		cairo_save(cr);
		cairo_rectangle(cr, dx[i], dy[j], dw[i], dh[j]); cairo_clip(cr);
		cairo_translate(cr, dx[i], dy[j]); cairo_scale(cr, dw[i] / sw[i], dh[j] / sh[j]);
		cairo_set_source_surface(cr, s, -sx[i], -(sy + syy[j]));
		cairo_pattern_set_filter(cairo_get_source(cr), dw[i] < sw[i] - 0.5 || dh[j] < sh[j] - 0.5 ? CAIRO_FILTER_GOOD : CAIRO_FILTER_FAST);   /* shrinking: averaged, not rows dropped */
		cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
		cairo_paint_with_alpha(cr, alpha);
		cairo_restore(cr);
	}
}
static bool dark_off;                                                /* ui_dark_disable(true): drawing for a file or a disc, never dark */
void ui_dark_disable(bool off) { dark_off = off; }
bool ui_dark(void) {
	if (dark_off || ui_classic()) return false;
	int d = ui_dark_pref();
	return d == 1 || (d == 2 && system_dark());
}
/* A program drawing a dark page turns this on: then the dark text colours it asks for (black, the greys, the link and heading
 * blues) are drawn light, so pages written for white keep readable on black. Light colours are left as they are. */
void ui_band_text(bool on) { band_text = on; }
void ui_dark_text(bool on) { dark_text = on; }
/* the other way, for backgrounds: a light colour becomes a dark one of the same tint (light grey-blue: dark blue-grey) */
void ui_dark_bg_rgb(double *r, double *g, double *b) {
	double l = 0.2126 * *r + 0.7152 * *g + 0.0722 * *b;
	if (l <= 0.6) return;
	double t = 0.07 + (1 - l) * 0.75, k = t / l;
	*r *= k; *g *= k; *b *= k;
}
void ui_dark_rgb(double *r, double *g, double *b) {
	double l = 0.2126 * *r + 0.7152 * *g + 0.0722 * *b;
	if (l >= 0.55) return;
	double mx = fmax(*r, fmax(*g, *b)), mn = fmin(*r, fmin(*g, *b));
	if (mx - mn < 0.08) { double v = 0.90 - l * 0.55; *r = *g = *b = v; return; }       /* black and the greys: light grey */
	double k = 0.55;                                                                   /* a colour (link blue, navy): towards white, same hue */
	*r += (1 - *r) * k; *g += (1 - *g) * k; *b += (1 - *b) * k;
}
int ui_font_smoothing(void) { ui_scheme(); return fx_smooth; }
bool ui_menu_shadows(void) { ui_scheme(); return fx_shadows != 0; }
bool ui_drag_contents(void) { ui_scheme(); return fx_drag != 0; }
/* the dialog face: Vista's 240 grey, or the classic schemes' 3D face */
void ui_set_face(cairo_t *cr) {
	if (ui_classic()) { double f[3]; ui_classic_face(f); cairo_set_source_rgb(cr, f[0], f[1], f[2]); }
	else if (dark_text && ui_dark()) cairo_set_source_rgb(cr, 0.13, 0.13, 0.14);              /* a dark page: the face is Media Center's charcoal */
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
