/* vista-gadgetfly: the flyout a gadget opens beside the sidebar.
 *   vista-gadgetfly calendar|weather|slideshow <y> <left|right|float> [picture]
 * calendar: a whole month with previous / next; weather: the next three days (wttr.in, read in the background);
 * slideshow: the current picture, large. Click anywhere else (or Esc) closes it; running it again also closes it. */
#define _GNU_SOURCE
#include <cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "overlay.h"
#include "ui.h"

enum { F_CAL, F_WEATHER, F_SLIDE } kind;
static double anchor_y = 100;
static const char *side = "right";
static const char *picture = "";
static double FX, FY, FW, FH;
static struct rect r_prev, r_next, r_panel;
static double px = -1, py = -1;
static int month_off;                                    /* calendar: months from now */

/* weather */
struct day { char name[16], desc[48]; int hi, lo; };
static struct day days[3];
static int n_days, wx_state;                             /* 0 loading, 1 ok, 2 failed, 3 no location */
static FILE *wx_pipe;
static char *wx_buf;
static size_t wx_len, wx_cap;
static char wloc[128];
static bool wf;

static bool inside(struct rect r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

static void load_settings(void) {
	const char *home = getenv("HOME"), *env = getenv("VISTA_WEATHER_LOCATION");
	snprintf(wloc, sizeof wloc, "%s", env ? env : "");
	char p[600], line[700];
	snprintf(p, sizeof p, "%s/.config/vista-shell/gadget-settings", home ? home : ".");
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strncmp(line, "weather.location=", 17)) snprintf(wloc, sizeof wloc, "%s", line + 17);
		else if (!strncmp(line, "weather.fahrenheit=", 19)) wf = atoi(line + 19) != 0;
	}
	fclose(f);
}

static void weather_start(void) {
	if (!*wloc) { wx_state = 3; return; }
	char enc[300] = "";
	size_t j = 0;
	for (const char *c = wloc; *c && j + 4 < sizeof enc; c++) {
		if ((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || *c == ',' || *c == '-') enc[j++] = *c;
		else if (*c == ' ') enc[j++] = '+';
		else j += snprintf(enc + j, sizeof enc - j, "%%%02X", (unsigned char)*c);
	}
	char cmd[500];
	snprintf(cmd, sizeof cmd, "curl -sf --max-time 10 -A vista-shell 'https://wttr.in/%s?format=j1' 2>/dev/null", enc);
	wx_pipe = popen(cmd, "r");
	if (!wx_pipe) { wx_state = 2; return; }
	fcntl(fileno(wx_pipe), F_SETFL, fcntl(fileno(wx_pipe), F_GETFL) | O_NONBLOCK);
}

/* the j1 reply: "weather":[ {"date":"2026-11-27","maxtempC":..,"mintempC":..,"hourly":[ {... "weatherDesc":[{"value":".."}] ...} x8 ]}, ... ] */
static const char *grab(const char *s, const char *key, char *out, size_t n) {
	char pat[48]; snprintf(pat, sizeof pat, "\"%s\"", key);
	const char *a = strstr(s, pat);
	out[0] = 0;
	if (!a) return NULL;
	a += strlen(pat);
	while (*a == ' ' || *a == '\n' || *a == '\t' || *a == ':') a++;      /* the reply is pretty-printed */
	if (*a != '"') return NULL;
	a++;
	size_t i = 0;
	while (a[i] && a[i] != '"' && i + 1 < n) { out[i] = a[i]; i++; }
	out[i] = 0;
	return a + i;
}

static void weather_parse(void) {
	n_days = 0;
	char *w = strstr(wx_buf, "\"weather\"");
	if (!w) { wx_state = 2; return; }
	char *seg = w;
	while (n_days < 3 && (seg = strstr(seg, "\"date\""))) {
		char *next = strstr(seg + 6, "\"date\"");
		char save = 0;
		if (next) { save = *next; *next = 0; }
		struct day *d = &days[n_days];
		char date[24] = "", hi[12], lo[12];
		grab(seg, "date", date, sizeof date);
		grab(seg, wf ? "maxtempF" : "maxtempC", hi, sizeof hi);
		grab(seg, wf ? "mintempF" : "mintempC", lo, sizeof lo);
		d->hi = atoi(hi); d->lo = atoi(lo);
		/* the midday description: the fifth "weatherDesc" of the day (hourly entries are every three hours) */
		const char *p = seg; int k = 0;
		d->desc[0] = 0;
		while (k < 5 && (p = strstr(p, "\"weatherDesc\""))) { p += 13; k++; }
		if (p && k == 5) grab(p, "value", d->desc, sizeof d->desc);
		struct tm tm = { 0 };
		if (strptime(date, "%Y-%m-%d", &tm)) { mktime(&tm); strftime(d->name, sizeof d->name, n_days == 0 ? "Today" : "%A", &tm); }
		else snprintf(d->name, sizeof d->name, "Day %d", n_days + 1);
		n_days++;
		if (next) { *next = save; seg = next; } else break;
	}
	wx_state = n_days ? 1 : 2;
}

static void weather_poll(void) {
	if (!wx_pipe) return;
	char tmp[8192];
	for (;;) {                                   /* everything that has arrived */
		ssize_t n = read(fileno(wx_pipe), tmp, sizeof tmp);
		if (n > 0) {
			if (wx_len + n + 1 > wx_cap) { wx_cap = (wx_len + n + 1) * 2; wx_buf = realloc(wx_buf, wx_cap); }
			memcpy(wx_buf + wx_len, tmp, n); wx_len += n; wx_buf[wx_len] = 0;
			continue;
		}
		if (n < 0 && errno == EAGAIN) return;
		break;
	}
	pclose(wx_pipe); wx_pipe = NULL;
	if (wx_buf) weather_parse(); else wx_state = 2;
}

/* ---------- drawing ---------- */

static void panel(cairo_t *cr, double x, double y, double w, double h) {
	cairo_new_sub_path(cr);
	double r = 7;
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	cairo_pattern_add_color_stop_rgba(g, 0, 0.16, 0.26, 0.38, 0.96);
	cairo_pattern_add_color_stop_rgba(g, 1, 0.05, 0.10, 0.18, 0.97);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.35); cairo_set_line_width(cr, 1); cairo_stroke(cr);
}

static void draw_calendar(cairo_t *cr) {
	time_t now = time(NULL);
	struct tm today;
	localtime_r(&now, &today);
	struct tm first = today;
	first.tm_mday = 1; first.tm_mon += month_off; first.tm_hour = 12;
	mktime(&first);
	char title[48];
	strftime(title, sizeof title, "%B %Y", &first);
	ui_text(cr, ui_font_bold, title, FX + 30, FY + 12, FW - 60, 1, 1, 1, 1, 1, true);
	r_prev = (struct rect){ FX + 8, FY + 8, 24, 24 };
	r_next = (struct rect){ FX + FW - 32, FY + 8, 24, 24 };
	for (int i = 0; i < 2; i++) {
		struct rect r = i ? r_next : r_prev;
		if (inside(r, px, py)) { cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_set_source_rgba(cr, 0.4, 0.65, 1, 0.35); cairo_fill(cr); }
		cairo_set_source_rgb(cr, 1, 1, 1);
		double cx = r.x + 12, cy = r.y + 12, d = i ? 1 : -1;
		cairo_move_to(cr, cx - d * 3, cy - 5); cairo_line_to(cr, cx + d * 3, cy); cairo_line_to(cr, cx - d * 3, cy + 5);
		cairo_set_line_width(cr, 2); cairo_stroke(cr);
	}
	static const char *dn[7] = { "S", "M", "T", "W", "T", "F", "S" };
	double cw = (FW - 16) / 7.0, y0 = FY + 42;
	for (int c = 0; c < 7; c++) ui_text(cr, ui_font, dn[c], FX + 8 + c * cw, y0, cw, 1, 0.65, 0.78, 0.95, 1, false);
	int start = first.tm_wday;
	int days_in = 31;
	{ struct tm t = first; t.tm_mon++; t.tm_mday = 0; mktime(&t); days_in = t.tm_mday; }
	for (int d = 1; d <= days_in; d++) {
		int idx = start + d - 1, row = idx / 7, col = idx % 7;
		double x = FX + 8 + col * cw, y = y0 + 22 + row * 24;
		bool is_today = month_off == 0 && d == today.tm_mday;
		if (is_today) {
			cairo_rectangle(cr, x + 2, y - 2, cw - 4, 22);
			cairo_set_source_rgba(cr, 0.30, 0.58, 0.95, 0.85); cairo_fill(cr);
		}
		char t[4]; snprintf(t, sizeof t, "%d", d);
		ui_text(cr, ui_font, t, x, y + 1, cw, 1, 1, 1, 1, 1, false);
	}
	char foot[64]; strftime(foot, sizeof foot, "%A, %B %-d, %Y", &today);
	ui_text(cr, ui_font, foot, FX + 8, FY + FH - 26, FW - 16, 1, 0.75, 0.85, 1, 0.9, false);
}

/* the gadget's own pictures for the sky (Weather.Gadget images 1..47, numbered by the MSN sky codes) */
static int sky_code(const char *desc) {
	char lc[96]; snprintf(lc, sizeof lc, "%s", desc);
	for (char *q = lc; *q; q++) *q = tolower((unsigned char)*q);
	if (strstr(lc, "thunder")) return 4;
	if (strstr(lc, "hail") || strstr(lc, "ice pellets")) return 6;
	if (strstr(lc, "blizzard")) return 15;
	if (strstr(lc, "snow") || strstr(lc, "sleet")) return 14;
	if (strstr(lc, "shower") || strstr(lc, "drizzle")) return 39;
	if (strstr(lc, "rain")) return 11;
	if (strstr(lc, "fog") || strstr(lc, "mist") || strstr(lc, "haze")) return 20;
	if (strstr(lc, "partly") || strstr(lc, "patchy")) return 30;
	if (strstr(lc, "overcast") || strstr(lc, "cloud")) return 26;
	if (strstr(lc, "wind")) return 24;
	return 32;
}
static cairo_surface_t *sky_img(int code) {
	static cairo_surface_t *cache[48];
	if (code < 1 || code > 47) return NULL;
	if (!cache[code]) {
		char path[1100]; snprintf(path, sizeof path, "%s/sidebar/weather/sky_%d.png", ui_assets_dir(), code);
		cache[code] = cairo_image_surface_create_from_png(path);
	}
	return cairo_surface_status(cache[code]) == CAIRO_STATUS_SUCCESS ? cache[code] : NULL;
}

static void draw_weather(cairo_t *cr) {
	ui_text(cr, ui_font_bold, wloc[0] ? wloc : "Weather", FX + 10, FY + 10, FW - 20, 0, 1, 1, 1, 1, true);
	if (wx_state != 1) {
		const char *m = wx_state == 3 ? "Click the wrench on the gadget\nto choose a location." : wx_state == 2 ? "The forecast is unavailable." : "Loading the forecast...";
		ui_text(cr, ui_font, m, FX + 10, FY + 60, FW - 20, 1, 1, 1, 1, 0.85, true);
		return;
	}
	for (int i = 0; i < n_days; i++) {
		double y = FY + 38 + i * 44;
		cairo_set_source_rgba(cr, 1, 1, 1, 0.12); cairo_rectangle(cr, FX + 8, y - 4, FW - 16, 1); cairo_fill(cr);
		cairo_surface_t *sk = sky_img(sky_code(days[i].desc));
		if (sk) { cairo_set_source_surface(cr, sk, FX + 8, y + 2); cairo_paint(cr); }
		ui_text(cr, ui_font_bold, days[i].name, FX + 56, y, 100, 0, 1, 1, 1, 1, true);
		ui_text(cr, ui_font, days[i].desc, FX + 56, y + 18, 100, 0, 0.8, 0.9, 1, 0.9, false);
		char t[32]; snprintf(t, sizeof t, "%d\xc2\xb0 / %d\xc2\xb0", days[i].hi, days[i].lo);
		ui_text(cr, ui_font, t, FX + FW - 76, y + 8, 66, 2, 1, 1, 1, 1, true);
	}
}

static void draw_slide(cairo_t *cr) {
	static cairo_surface_t *img; static bool tried;
	if (!tried) {
		tried = true;
		GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_size(picture, (int)FW - 16, (int)FH - 16, NULL);
		if (pb) {
			int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
			const unsigned char *src = gdk_pixbuf_get_pixels(pb);
			img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
			unsigned char *dst = cairo_image_surface_get_data(img);
			int ds = cairo_image_surface_get_stride(img);
			for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
				const unsigned char *s = src + y * rs + x * n; unsigned char a = n == 4 ? s[3] : 255;
				uint32_t *d = (uint32_t *)(dst + y * ds) + x;
				*d = (a << 24) | ((s[0] * a / 255) << 16) | ((s[1] * a / 255) << 8) | (s[2] * a / 255);
			}
			cairo_surface_mark_dirty(img);
			g_object_unref(pb);
		}
	}
	if (!img) { ui_text(cr, ui_font, "No picture", FX, FY + FH / 2 - 8, FW, 1, 1, 1, 1, 0.8, true); return; }
	double w = cairo_image_surface_get_width(img), h = cairo_image_surface_get_height(img);
	cairo_set_source_surface(cr, img, FX + (FW - w) / 2, FY + (FH - h) / 2);
	cairo_paint(cr);
}

static void draw(cairo_t *cr, int W, int H, void *user) {
	(void)user;
	if (kind == F_CAL) { FW = 230; FH = 226; }
	else if (kind == F_WEATHER) { FW = 240; FH = 186; }
	else { FW = 350; FH = 280; }
	if (!strcmp(side, "left")) FX = 160;
	else if (!strcmp(side, "right")) FX = W - 150 - FW - 8;
	else FX = (W - FW) / 2;
	FY = anchor_y;
	if (!strcmp(side, "float")) FY = (H - FH) / 2;
	if (FY + FH > H - 40) FY = H - 40 - FH;
	if (FY < 10) FY = 10;
	r_panel = (struct rect){ FX, FY, FW, FH };
	panel(cr, FX, FY, FW, FH);
	if (kind == F_CAL) draw_calendar(cr);
	else if (kind == F_WEATHER) draw_weather(cr);
	else draw_slide(cr);
}

static void on_motion(double x, double y, void *u) { (void)u; px = x; py = y; overlay_redraw(); }

static void on_button(bool down, uint32_t button, double x, double y, void *u) {
	(void)u;
	if (button != BTN_LEFT || !down) return;
	if (!inside(r_panel, x, y)) { overlay_quit(); return; }
	if (kind == F_CAL) {
		if (inside(r_prev, x, y)) month_off--;
		else if (inside(r_next, x, y)) month_off++;
		overlay_redraw();
	}
}

static void on_key(xkb_keysym_t sym, const char *utf8, void *u) {
	(void)utf8; (void)u;
	if (sym == XKB_KEY_Escape) overlay_quit();
	else if (kind == F_CAL && (sym == XKB_KEY_Left || sym == XKB_KEY_Page_Up)) { month_off--; overlay_redraw(); }
	else if (kind == F_CAL && (sym == XKB_KEY_Right || sym == XKB_KEY_Page_Down)) { month_off++; overlay_redraw(); }
}

static void on_tick(void *u) { (void)u; weather_poll(); overlay_redraw(); }

int main(int argc, char **argv) {
	const char *id = argc > 1 ? argv[1] : "calendar";
	kind = !strcmp(id, "weather") ? F_WEATHER : !strcmp(id, "slideshow") ? F_SLIDE : F_CAL;
	if (argc > 2) anchor_y = atof(argv[2]);
	if (argc > 3) side = argv[3];
	if (argc > 4) picture = argv[4];
	ui_init();
	if (kind == F_WEATHER) { load_settings(); weather_start(); }
	static const struct overlay_ops ops = { .draw = draw, .motion = on_motion, .button = on_button, .key = on_key, .tick = on_tick };
	overlay_tick_ms = 400;
	char name[64]; snprintf(name, sizeof name, "gadgetfly-%s", id);
	return overlay_main(name, "gadget-flyout", 2, &ops, NULL);
}
