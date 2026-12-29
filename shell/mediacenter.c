/* wayhorn-mediacenter: Wayhorn Media Center, Windows Media Center as it is in Windows Vista.
 *
 * Everything is laid out in Media Center's own design space: 768 units high, as wide as the window's aspect makes it
 * (1024 at 4:3, 1366 at 16:9), scaled to the window. Positions, sizes, fonts, colours and animation times are the ones
 * of Media Center's markup (ehres.dll / Microsoft.MediaCenter.Shell.dll, MCML: StartMenuOverlay, StartMenu,
 * StartMenuCategory, StartMenuQuickLink, PageBackground, StartMenuAnimations); the pictures, sounds and the Segoe Media
 * Center fonts are Media Center's own, extracted by tools/extract-mediacenter-assets.sh into
 * local-assets/wayhorn/mediacenter.
 *
 * This first part is the Start page: the animated background, "start", the logo and the clock, the vertical list of
 * categories that wraps round, and each category's strip of quick links with the fixed selector frame.
 *   wayhorn-mediacenter [--window WxH]     (fullscreen unless --window is given)
 */
#define _GNU_SOURCE
#include <cairo.h>
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#else                                    /* musl (Alpine) has no execinfo: no stack traces there */
static inline int backtrace(void **b, int n) { (void)b; (void)n; return 0; }
static inline void backtrace_symbols_fd(void *const *b, int n, int fd) { (void)b; (void)n; (void)fd; }
#endif
#include <ctype.h>
#include <fcntl.h>
#include <fontconfig/fontconfig.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <pthread.h>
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
#include "mc.h"
#include "xdg-shell-client-protocol.h"

/* ---------- time, easing ---------- */
double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
double lerp(double a, double b, double t) { return a + (b - a) * t; }
/* MCML's interpolations: SCurve (smoothstep), EaseIn (fast start, slow end), Log */
double scurve(double t) { t = clamp01(t); return t * t * (3 - 2 * t); }
double ease_in(double t, double strength) { t = clamp01(t); return 1 - pow(1 - t, 1 + strength); }
/* progress of an animation segment that starts at t0 and lasts d */
double seg(double now, double t0, double d) { return d <= 0 ? 1 : clamp01((now - t0) / d); }

/* ---------- Media Center's colours (Colors.mcml) ---------- */
const double offwhite[3] = { C_OFFWHITE }, lightblue[3] = { C_LIGHTBLUE }, mediumblue[3] = { C_MEDIUMBLUE }, darkblue[3] = { C_DARKBLUE };


/* ---------- assets ---------- */
char asset_dir[1024];
static void assets_init(void) {
	snprintf(asset_dir, sizeof asset_dir, "%s/mediacenter", ui_assets_dir());
	/* a session started before Media Center was installed has no link to it in its merged art folder: use the stock one */
	if (access(asset_dir, R_OK) != 0) snprintf(asset_dir, sizeof asset_dir, "%s/.wh-base/mediacenter", ui_assets_dir());
	if (access(asset_dir, R_OK) != 0) fprintf(stderr, "wayhorn-mediacenter: no art in %s/mediacenter - run tools/extract-mediacenter-assets.sh and install again\n", ui_assets_dir());
	static const char *fonts[] = { "segmcr.ttf", "segmcsb.ttf", "segoemcl.ttf" };
	for (unsigned i = 0; i < sizeof fonts / sizeof *fonts; i++) {
		char p[1200]; snprintf(p, sizeof p, "%s/fonts/%s", asset_dir, fonts[i]);
		FcConfigAppFontAddFile(NULL, (const FcChar8 *)p);
	}
}
/* a picture of ehres.dll by its resource name ("StartMenu.QuickLink.Background"), cached; an empty surface if missing */
static struct { char name[96]; cairo_surface_t *s; } img_cache[256]; static int img_n;
#define cache img_cache
#define n img_n
void img_put(const char *name, cairo_surface_t *s) { if (n < 256) { snprintf(cache[n].name, sizeof cache[n].name, "%s", name); cache[n++].s = s; } }
cairo_surface_t *img(const char *name) {
	for (int i = 0; i < n; i++) if (!strcmp(cache[i].name, name)) return cache[i].s;
	char low[96], p[1300]; snprintf(low, sizeof low, "%s", name); for (char *c = low; *c; c++) *c = (char)tolower((unsigned char)*c);
	snprintf(p, sizeof p, "%s/img/%s.png", asset_dir, low);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1); fprintf(stderr, "wayhorn-mediacenter: missing %s\n", p); }
	img_put(name, s);
	return s;
}
#undef cache
#undef n
int iw(cairo_surface_t *s) { return cairo_image_surface_get_width(s); }
int ih(cairo_surface_t *s) { return cairo_image_surface_get_height(s); }

/* Media Center's own navigation sounds (Focus_a, Select_a, MiniSelect_a, Intro_a, ...) */
void sound(const char *name) {
	if (!cfg_int("sounds", 1)) return;
	char p[1300]; snprintf(p, sizeof p, "%s/sound/%s.wav", asset_dir, name);
	if (access(p, R_OK) != 0) return;
	pid_t pid = fork();
	if (pid == 0) { if (fork() == 0) { int fd = open("/dev/null", 1); if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); } execlp("paplay", "paplay", p, (char *)NULL); _exit(127); } _exit(0); }
	if (pid > 0) waitpid(pid, NULL, 0);
}

/* ---------- drawing helpers (design units) ---------- */
/* pictures scaled once, not every frame: each picture keeps a copy at the pixel size it was last drawn at (as cairo
 * user data, so it goes with the picture). A picture whose size keeps changing (a zoom) is drawn straight with a
 * cheap filter until it settles. Only for plain scales (no rotation); the copy is put on whole pixels. */
static cairo_user_data_key_t scaled_key;
struct scaled { cairo_surface_t *s; int w, h; double changed; };
static void scaled_free(void *p) { struct scaled *c = p; if (c->s) cairo_surface_destroy(c->s); free(c); }
static bool paint_scaled(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double h, double alpha, bool *moving) {
	cairo_matrix_t m; cairo_get_matrix(cr, &m); *moving = false;
	if (m.xy != 0 || m.yx != 0 || m.xx <= 0 || m.yy <= 0) return false;
	double dx = x * m.xx + m.x0, dy = y * m.yy + m.y0; int pw = (int)lround(w * m.xx), ph = (int)lround(h * m.yy);
	if (pw <= 0 || ph <= 0 || (long)pw * ph > 16L * 1024 * 1024) return false;
	cairo_surface_t *src = s;
	if (pw != iw(s) || ph != ih(s)) {
		struct scaled *c = cairo_surface_get_user_data(s, &scaled_key);
		if (!c) { c = calloc(1, sizeof *c); if (cairo_surface_set_user_data(s, &scaled_key, c, scaled_free) != CAIRO_STATUS_SUCCESS) { free(c); return false; } }
		if (!c->s || c->w != pw || c->h != ph) {
			double now = now_s(); bool mv = c->changed > 0 && now - c->changed < 0.3; c->changed = now;
			if (mv) { *moving = true; return false; }
			if (c->s) cairo_surface_destroy(c->s);
			c->s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph); c->w = pw; c->h = ph;
			cairo_t *sc = cairo_create(c->s); cairo_scale(sc, (double)pw / iw(s), (double)ph / ih(s));
			cairo_set_source_surface(sc, s, 0, 0); cairo_pattern_set_filter(cairo_get_source(sc), CAIRO_FILTER_GOOD);
			cairo_pattern_set_extend(cairo_get_source(sc), CAIRO_EXTEND_PAD); cairo_paint(sc); cairo_destroy(sc);
		}
		src = c->s;
	}
	cairo_save(cr); cairo_identity_matrix(cr);
	cairo_set_source_surface(cr, src, round(dx), round(dy)); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
	cairo_rectangle(cr, round(dx), round(dy), pw, ph); cairo_clip(cr);
	cairo_paint_with_alpha(cr, alpha); cairo_restore(cr);
	return true;
}
void draw_img(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double h, double alpha) {
	if (!s || alpha <= 0.001 || w <= 0 || h <= 0) return;
	bool moving; if (paint_scaled(cr, s, x, y, w, h, alpha, &moving)) return;
	cairo_save(cr); cairo_translate(cr, x, y); cairo_scale(cr, w / iw(s), h / ih(s));
	cairo_set_source_surface(cr, s, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), moving ? CAIRO_FILTER_BILINEAR : CAIRO_FILTER_GOOD);
	cairo_paint_with_alpha(cr, alpha); cairo_restore(cr);
}
/* a picture drawn as a nine-grid (MCML NineGrid="left, top, right, bottom") */
void draw_nine(cairo_t *cr, cairo_surface_t *s, const int m[4], double x, double y, double w, double h, double alpha) {
	int W0 = iw(s), H0 = ih(s);
	double xs[4] = { 0, m[0], W0 - m[2], W0 }, ys[4] = { 0, m[1], H0 - m[3], H0 };
	double xd[4] = { x, x + m[0], x + w - m[2], x + w }, yd[4] = { y, y + m[1], y + h - m[3], y + h };
	for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) {
		double sw = xs[c + 1] - xs[c], sh = ys[r + 1] - ys[r], dw = xd[c + 1] - xd[c], dh = yd[r + 1] - yd[r];
		if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) continue;
		cairo_save(cr); cairo_rectangle(cr, xd[c], yd[r], dw, dh); cairo_clip(cr);
		cairo_translate(cr, xd[c], yd[r]); cairo_scale(cr, dw / sw, dh / sh); cairo_translate(cr, -xs[c], -ys[r]);
		cairo_set_source_surface(cr, s, 0, 0); cairo_paint_with_alpha(cr, alpha); cairo_restore(cr);
	}
}

/* text: Pango sizes are points at 96 dpi, as MCML's FontSize; layouts are cached per (font, size, text) */
struct tl { char key[200]; PangoLayout *l; int w, h; };
static PangoLayout *text_layout(cairo_t *cr, const char *font, double pt, const char *s, int *w, int *h) {
	static struct tl cache[128]; static int next;
	char key[200]; snprintf(key, sizeof key, "%s|%.1f|%s", font, pt, s);
	for (int i = 0; i < 128; i++) if (cache[i].l && !strcmp(cache[i].key, key)) { pango_cairo_update_layout(cr, cache[i].l); if (w) *w = cache[i].w; if (h) *h = cache[i].h; return cache[i].l; }
	struct tl *t = &cache[next]; next = (next + 1) % 128;
	if (t->l) g_object_unref(t->l);
	cairo_save(cr); cairo_identity_matrix(cr);
	t->l = pango_cairo_create_layout(cr);
	cairo_font_options_t *fo = cairo_font_options_create(); cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF); cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
	pango_cairo_context_set_font_options(pango_layout_get_context(t->l), fo); cairo_font_options_destroy(fo);
	pango_cairo_context_set_resolution(pango_layout_get_context(t->l), 96);
	char fd[160]; snprintf(fd, sizeof fd, "%s %.1f", font, pt);
	PangoFontDescription *d = pango_font_description_from_string(fd); pango_layout_set_font_description(t->l, d); pango_font_description_free(d);
	pango_layout_set_text(t->l, s, -1);
	pango_layout_context_changed(t->l);
	PangoRectangle lr; pango_layout_get_extents(t->l, NULL, &lr); t->w = (int)ceil(lr.width / (double)PANGO_SCALE); t->h = (int)ceil(lr.height / (double)PANGO_SCALE);
	cairo_restore(cr);
	snprintf(t->key, sizeof t->key, "%s", key);
	pango_cairo_update_layout(cr, t->l);
	if (w) *w = t->w;
	if (h) *h = t->h;
	return t->l;
}
void text_size(cairo_t *cr, const char *font, double pt, const char *s, int *w, int *h) { text_layout(cr, font, pt, s, w, h); }
void draw_text(cairo_t *cr, const char *font, double pt, const char *s, double x, double y, const double rgb[3], double alpha) {
	if (alpha <= 0.001) return;
	PangoLayout *l = text_layout(cr, font, pt, s, NULL, NULL);
	cairo_save(cr); cairo_move_to(cr, x, y); cairo_set_source_rgba(cr, rgb[0], rgb[1], rgb[2], alpha); pango_cairo_show_layout(cr, l); cairo_restore(cr);
}

static PangoLayout *box_layout(cairo_t *cr, const char *font, double pt, const char *s, double w, int max_lines, bool one_line) {
	cairo_save(cr); cairo_identity_matrix(cr);
	PangoLayout *l = pango_cairo_create_layout(cr);
	cairo_font_options_t *fo = cairo_font_options_create(); cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF); cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
	pango_cairo_context_set_font_options(pango_layout_get_context(l), fo); cairo_font_options_destroy(fo);
	pango_cairo_context_set_resolution(pango_layout_get_context(l), 96);
	char fd[160]; snprintf(fd, sizeof fd, "%s %.2f", font, pt);
	PangoFontDescription *d = pango_font_description_from_string(fd); pango_layout_set_font_description(l, d); pango_font_description_free(d);
	pango_layout_set_text(l, s, -1);
	if (w > 0) { pango_layout_set_width(l, (int)(w * PANGO_SCALE)); pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END); }
	if (one_line) pango_layout_set_height(l, 0); else { pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR); pango_layout_set_height(l, -max_lines); }
	pango_layout_context_changed(l);
	cairo_restore(cr); pango_cairo_update_layout(cr, l);
	return l;
}
double draw_text_w(cairo_t *cr, const char *font, double pt, const char *s, double x, double y, double max_w, int align, const double rgb[3], double alpha) {
	if (!s || !*s) return 0;
	PangoLayout *l = box_layout(cr, font, pt, s, max_w, 1, true);
	PangoRectangle lr; pango_layout_get_extents(l, NULL, &lr); double w = lr.width / (double)PANGO_SCALE;
	if (max_w > 0 && w > max_w) w = max_w;
	double dx = align == 1 ? x - w / 2 : align == 2 ? x - w : x;
	if (alpha > 0.001) { cairo_save(cr); cairo_move_to(cr, dx - lr.x / (double)PANGO_SCALE, y); cairo_set_source_rgba(cr, rgb[0], rgb[1], rgb[2], alpha); pango_cairo_show_layout(cr, l); cairo_restore(cr); }
	g_object_unref(l); return w;
}
double draw_text_box(cairo_t *cr, const char *font, double pt, const char *s, double x, double y, double w, int max_lines, const double rgb[3], double alpha) {
	if (!s || !*s) return 0;
	PangoLayout *l = box_layout(cr, font, pt, s, w, max_lines, false);
	PangoRectangle lr; pango_layout_get_extents(l, NULL, &lr);
	if (alpha > 0.001) { cairo_save(cr); cairo_move_to(cr, x, y); cairo_set_source_rgba(cr, rgb[0], rgb[1], rgb[2], alpha); pango_cairo_show_layout(cr, l); cairo_restore(cr); }
	g_object_unref(l); return lr.height / (double)PANGO_SCALE;
}
void draw_img_fit(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double h, double alpha, bool fill) {
	if (!s || alpha <= 0.001) return;
	double sc = fill ? fmax(w / iw(s), h / ih(s)) : fmin(w / iw(s), h / ih(s));
	double dw = iw(s) * sc, dh = ih(s) * sc;
	cairo_save(cr); cairo_rectangle(cr, x, y, w, h); cairo_clip(cr);
	bool moving; if (paint_scaled(cr, s, x + (w - dw) / 2, y + (h - dh) / 2, dw, dh, alpha, &moving)) { cairo_restore(cr); return; }
	cairo_translate(cr, x + (w - dw) / 2, y + (h - dh) / 2); cairo_scale(cr, sc, sc);
	cairo_set_source_surface(cr, s, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), moving ? CAIRO_FILTER_BILINEAR : CAIRO_FILTER_GOOD); cairo_paint_with_alpha(cr, alpha);
	cairo_restore(cr);
}
void draw_shadow(cairo_t *cr, double x, double y, double w, double h, double alpha) {
	static const int g[4] = { 40, 40, 41, 48 };
	draw_nine(cr, img("Overlays.Shadow"), g, x, y, w + 35, h + 42, alpha);
}
/* the gallery's focus frame: Browse.Selector (Selector.png as a nine-grid), 4 outside the tile */
void draw_focus_frame(cairo_t *cr, double x, double y, double w, double h, double alpha) {
	static const int g[4] = { 9, 9, 9, 9 };   /* Browse.Selector NineGrid */
	draw_nine(cr, img("Selector"), g, x - 4, y - 4, w + 8, h + 8, alpha);
}

/* ---------- settings: key=value lines in ~/.config/wayhorn/mediacenter ---------- */
static struct { char k[48], v[1024]; } cfg[96]; static int n_cfg; static bool cfg_loaded;
static void cfg_path(char *b, size_t n) { const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME"); if (x && *x) snprintf(b, n, "%s/wayhorn/mediacenter", x); else snprintf(b, n, "%s/.config/wayhorn/mediacenter", h ? h : "."); }
static void cfg_load(void) {
	cfg_loaded = true; char p[1100]; cfg_path(p, sizeof p); FILE *f = fopen(p, "r"); if (!f) return;
	char l[1200]; while (fgets(l, sizeof l, f) && n_cfg < 96) { l[strcspn(l, "\r\n")] = 0; char *e = strchr(l, '='); if (!e || l[0] == '#') continue; *e = 0; snprintf(cfg[n_cfg].k, sizeof cfg[0].k, "%s", l); snprintf(cfg[n_cfg].v, sizeof cfg[0].v, "%s", e + 1); n_cfg++; }
	fclose(f);
}
const char *cfg_get(const char *key, const char *def) { if (!cfg_loaded) cfg_load(); for (int i = 0; i < n_cfg; i++) if (!strcmp(cfg[i].k, key)) return cfg[i].v; return def; }
int cfg_int(const char *key, int def) { const char *v = cfg_get(key, NULL); return v ? atoi(v) : def; }
void cfg_set(const char *key, const char *value) {
	if (!cfg_loaded) cfg_load();
	for (int i = 0; i < n_cfg; i++) if (!strcmp(cfg[i].k, key)) { snprintf(cfg[i].v, sizeof cfg[0].v, "%s", value); return; }
	if (n_cfg < 96) { snprintf(cfg[n_cfg].k, sizeof cfg[0].k, "%s", key); snprintf(cfg[n_cfg].v, sizeof cfg[0].v, "%s", value); n_cfg++; }
}
void cfg_save(void) {
	char p[1100]; cfg_path(p, sizeof p); char d[1100]; snprintf(d, sizeof d, "%s", p); char *sl = strrchr(d, '/'); if (sl) { *sl = 0; mkdir(d, 0755); }
	FILE *f = fopen(p, "w"); if (!f) return;
	for (int i = 0; i < n_cfg; i++) fprintf(f, "%s=%s\n", cfg[i].k, cfg[i].v);
	fclose(f);
}

/* ---------- window state ---------- */
int W = 1366, H = 768;
double S = 1, DW = 1366, OY = 0;            /* device pixels per design unit; design width; design rows start at OY pixels */
/* Media Center's own fit (measured on the VM at 1350x982): 768 design units high, as wide as the window makes it;
 * a window narrower than 4:3 gets the 4:3 design scaled to its width and centred vertically */
static void fit(void) {
	if ((double)W / H >= 4.0 / 3 - 0.001) { S = H / 768.0; DW = W / S; OY = 0; }
	else { S = W / 1024.0; DW = 1024; OY = (H - 768 * S) / 2; }
}
static bool dirty = true;
bool running = true;

/* ---------- the Start menu model ---------- */
enum act { A_NONE, A_PICTURES, A_PICS_PLAYALL, A_VIDEOS, A_MUSIC, A_MUSIC_PLAYALL, A_RADIO, A_MUSIC_SEARCH, A_RECORDEDTV, A_LIVETV, A_PLAYDVD, A_SETTINGS, A_SHUTDOWN, A_BURN, A_MEDIAONLY, A_NOWPLAYING, A_QUEUE, A_JELLYFIN, A_GAMES };
struct link { const char *label, *image; enum act act; };
struct category { const char *title; struct link links[8]; int n; int focus; int default_focus; };
/* the categories of Vista's Media Center that have something to do on Linux, in its order (Online Media, Sports and
 * Spotlight are Microsoft's online services and are left out); the quick links keep Media Center's names and pictures */
static struct category cats[] = {
	{ "Pictures + Videos", { { "picture library", "Pictures", A_PICTURES }, { "play all", "PlayAll", A_PICS_PLAYALL }, { "video library", "Videos", A_VIDEOS } }, 3, 0, 0 },
	{ "Music", { { "music library", "Music", A_MUSIC }, { "play all", "PlayAll", A_MUSIC_PLAYALL }, { "radio", "Radio", A_RADIO }, { "search", "Search.Music", A_MUSIC_SEARCH } }, 4, 0, 0 },
	{ "Now Playing + Queue", { { "music", "NowPlaying", A_NOWPLAYING }, { "view queue", "Playlist", A_QUEUE } }, 2, 0, 0 },   /* only while something plays (VM) */
	{ "TV + Movies", { { "recorded tv", "RecordedTV", A_RECORDEDTV }, { "live tv", "LiveTV", A_LIVETV }, { "play dvd", "PlayDVD", A_PLAYDVD } }, 3, 0, 0 },
	{ "Online Media", { { "games", "Players", A_GAMES }, { "jellyfin", "MorePrograms", A_JELLYFIN } }, 2, 0, 0 },   /* in Vista: the partners' programs; here your own server */
	{ "Tasks", { { "settings", "Settings", A_SETTINGS }, { "shutdown", "Shutdown", A_SHUTDOWN }, { "burn cd/dvd", "BurnCD", A_BURN }, { "media only", "MediaOnly", A_MEDIAONLY } }, 4, 1, 1 },
};
#define NCATS ((int)(sizeof cats / sizeof *cats))
static int mod(int a, int n) { return ((a % n) + n) % n; }
/* the categories shown: Now Playing + Queue only while music plays; the selection stays on the same category */
static int vis[8], NCAT = NCATS - 1;
static int sel_cat, prev_cat;
static void cats_update(void) {
	static int shown = -1; int want = play_active();
	if (want == shown) return;
	int cur = NCAT > 0 && shown >= 0 ? vis[mod(sel_cat, NCAT)] : 0;
	shown = want; NCAT = 0;
	for (int i = 0; i < NCATS; i++) if (cats[i].links[0].act != A_NOWPLAYING || want) vis[NCAT++] = i;
	for (int i = 0; i < NCAT; i++) if (vis[i] == cur) { int base = sel_cat - mod(sel_cat, NCAT); sel_cat = prev_cat = base + i; }
}
#define CAT(k) (&cats[vis[mod((k), NCAT)]])

/* layout constants (StartMenuOverlay.mcml, StartMenu.mcml, StartMenuCategory.mcml, StartMenuQuickLink.mcml) */
#define MENU_X 384.0                 /* StartMenuViewLayoutNormal Left */
#define MENU_Y 232.0                 /* ... Top */
#define MENU_H 360.0                 /* Menu.MaximumSize */
#define SEL_W 258.0                  /* the selector frame, StartMenu.QuickLink.Background */
#define SEL_H 145.0
#define LINK_W 170.0                 /* NoFocusSize */
#define LINK_MARGIN 44.0             /* FocusMargin */
#define NOFOCUS_THUMB 0.5           /* StartMenuQuickLinkNoFocusAlpha: the picture only, the label stays white (VM) */
#define LINK_GAP 28.0                /* between two links without the focus (measured on the VM) */
#define CAT_SPACING 14.0             /* FlowLayout Spacing */
#define CAT_WRAPGAP 56.0             /* RepeatGap */
#define CAT_PT 22.0
#define CAT_FOCUS_SCALE 1.09
#define CAT_INDENT 20.0              /* NoFocusMargins left */

/* animation state */
static double cat_t0 = -10;          /* Start.Category.Move: 0.267 s SCurve */
static int nav_dir;                  /* -1 up, +1 down: the strip's Show/Hide direction */
static double focus_t0[64];          /* per unbounded slot (mod 64): when it gained / lost focus */
static bool focus_on[64];
static int prev_link; static double link_t0 = -10;   /* Start.QuickLink.Move: 0.4 s */
static double press_t0 = -10, release_t0 = -10;
static double launch_t0;
static bool launching = true;        /* the first arrival: the logo animation, then the menu after MENU_DELAY */
#define MENU_DELAY 2.35              /* LaunchDelay.Full */
#define RETURN_DELAY 0.6             /* ReturnDelay */
static double menu_delay(void) { return launching ? MENU_DELAY : RETURN_DELAY; }
static double bg_t0;

/* the category label's height (its FancyText's line) */
static double cat_th(cairo_t *cr) { int w, h; text_size(cr, F_SEMI, CAT_PT, "Pictures + Videos", &w, &h); return h; }

/* y of the top of item k (an unbounded index) when selection s is centred */
static double item_top(cairo_t *cr, int k, int s) {
	double th = cat_th(cr);
	double strip_top = MENU_Y + MENU_H / 2 - SEL_H / 2;          /* the area of interest (the link strip) is centred */
	double label_top = strip_top - (th - 4);                     /* FocusMargins bottom -4 */
	double root_top = label_top - 2;                             /* RootFocusMargins top 2 */
	double root_bot = strip_top + SEL_H + 2;
	if (k == s) return root_top;
	double nf_h = th - 6;                                        /* NoFocusMargins bottom -6 */
	if (k < s) {
		double y = root_top;
		for (int j = s - 1; j >= k; j--) { double gap = mod(j, NCAT) == NCAT - 1 ? CAT_WRAPGAP : CAT_SPACING; y -= gap + nf_h; }
		return y;
	}
	double y = root_bot + 4;                                     /* +4: measured on the VM */
	for (int j = s + 1; j <= k; j++) { double gap = mod(j - 1, NCAT) == NCAT - 1 ? CAT_WRAPGAP : CAT_SPACING; y += gap; if (j < k) y += nf_h; }
	return y;
}

/* the clock as Windows writes it for the user's locale: "22.17" in Italian */
static void clock_text(char *b, size_t n) {
	time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm);
	const char *lc = getenv("LC_TIME"); if (!lc || !*lc) lc = getenv("LC_ALL"); if (!lc || !*lc) lc = getenv("LANG"); if (!lc) lc = "";
	bool dot = !strncmp(lc, "it", 2) || !strncmp(lc, "fi", 2) || !strncmp(lc, "da", 2);
	bool h12 = !strncmp(lc, "en_US", 5) || !lc[0] || !strcmp(lc, "C");
	if (h12) strftime(b, n, "%-I:%M %p", &tm);
	else strftime(b, n, dot ? "%-H.%M" : "%-H:%M", &tm);
}

/* ---------- the background (PageBackground.mcml: AnimatedBackground, an 18 s loop) ---------- */
struct kf { double t, v; };
static double kf_at(const struct kf *k, int n, double t) {
	if (t <= k[0].t) return k[0].v;
	for (int i = 1; i < n; i++) if (t <= k[i].t) return lerp(k[i - 1].v, k[i].v, (t - k[i - 1].t) / (k[i].t - k[i - 1].t));
	return k[n - 1].v;
}
#define KN(a) ((int)(sizeof a / sizeof *a))
static const struct kf l1a[] = { { 0, 0 }, { 3.733, 0 }, { 4.967, .6 }, { 5.833, .6 }, { 9.2, 0 }, { 11.667, .5 }, { 14.2, .4 }, { 18, 0 } };
static const struct kf l2a[] = { { 0, 0 }, { 3.667, .6 }, { 7.5, 0 }, { 9.6, .1 }, { 12.4, .1 }, { 16.233, 0 }, { 18, 0 } };
static const struct kf l3a[] = { { 0, .8 }, { 4.567, .1 }, { 7.167, .2 }, { 16.1, .8 }, { 18, .8 } };
static const struct kf shx[] = { { 0, -750 }, { 9.9, -900 }, { 10, -275 }, { 18, -150 } };
static const struct kf shy[] = { { 0, -200 }, { 9.9, -200 }, { 10, -100 }, { 18, -100 } };
static const struct kf shr[] = { { 0, -24 }, { 2.333, -24 }, { 9.4, -30 }, { 10.4, 5 }, { 14.967, 20 }, { 18, 20 } };
static const struct kf shs[] = { { 0, 2.56 }, { 9.9, 2.56 }, { 10, 1.26 }, { 18, 1.26 } };
static const struct kf sha[] = { { 0, 0 }, { 2.333, 0 }, { 4.033, .1 }, { 9.4, 0 }, { 10.4, 0 }, { 11.667, .1 }, { 14.967, 0 }, { 18, 0 } };

/* colour schemes: Media Center's blue picture recoloured, keeping its light and shade: every pixel gets the scheme's
 * hue, its saturation times sm and its brightness times vm. "monthly" takes a colour a month and is dimmer at night. */
struct scheme { const char *key; float h, sm, vm; };
static const struct scheme schemes[] = {
	{ "silver", 0.60f, 0.07f, 0.80f }, { "gold", 0.125f, 0.90f, 1.00f }, { "lime", 0.24f, 0.85f, 0.95f }, { "pink", 0.92f, 0.55f, 1.05f },
	{ "green", 0.37f, 0.85f, 0.80f }, { "purple", 0.81f, 0.75f, 0.95f }, { "aqua", 0.49f, 0.85f, 0.95f }, { "azure", 0.565f, 0.80f, 1.05f },
	{ "violet", 0.73f, 0.75f, 0.95f }, { "orange", 0.075f, 0.95f, 1.00f }, { "brown", 0.06f, 0.65f, 0.62f }, { "red", 0.995f, 0.90f, 0.90f },
};
#define NSCHEME ((int)(sizeof schemes / sizeof *schemes))
static void recolor(cairo_surface_t *sf, const struct scheme *sc, float dim) {
	cairo_surface_flush(sf);
	unsigned char *d = cairo_image_surface_get_data(sf); int st = cairo_image_surface_get_stride(sf), w = cairo_image_surface_get_width(sf), h = cairo_image_surface_get_height(sf);
	bool alpha = cairo_image_surface_get_format(sf) == CAIRO_FORMAT_ARGB32;
	float H6 = sc->h * 6; int hi = (int)H6 % 6; float f = H6 - floorf(H6);
	for (int y = 0; y < h; y++) { uint32_t *row = (uint32_t *)(d + y * st);
		for (int x = 0; x < w; x++) {
			uint32_t px = row[x]; float a = alpha ? (px >> 24) : 255; if (a == 0) continue;
			float r = (px >> 16) & 255, g = (px >> 8) & 255, b = px & 255, mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b));
			float s_ = mx > 0 ? (mx - mn) / mx : 0, v = fminf(a, mx * sc->vm * dim); s_ = fminf(1, s_ * sc->sm);
			float p = v * (1 - s_), q = v * (1 - s_ * f), t = v * (1 - s_ * (1 - f)), R, G, B;
			switch (hi) { case 0: R = v; G = t; B = p; break; case 1: R = q; G = v; B = p; break; case 2: R = p; G = v; B = t; break;
			              case 3: R = p; G = q; B = v; break; case 4: R = t; G = p; B = v; break; default: R = v; G = p; B = q; }
			row[x] = (px & 0xff000000u) | ((uint32_t)(R + 0.5f) << 16) | ((uint32_t)(G + 0.5f) << 8) | (uint32_t)(B + 0.5f);
		} }
	cairo_surface_mark_dirty(sf);
}
/* the scheme in use and how dim (monthly: night 0.62, day 1, a smooth curve over the day, in steps of 1/40) */
static const struct scheme *scheme_now(float *dim) {
	const char *k = cfg_get("color_scheme", "mediacenter"); *dim = 1;
	if (!strcmp(k, "monthly")) {
		time_t tt = time(NULL); struct tm tm; localtime_r(&tt, &tm);
		double hr = tm.tm_hour + tm.tm_min / 60.0, day = 0.5 - 0.5 * cos((hr - 2) / 24.0 * 2 * M_PI);   /* darkest at 2, brightest at 14 */
		*dim = (float)(round((0.62 + 0.38 * day) * 40) / 40);
		return &schemes[tm.tm_mon];
	}
	for (int i = 0; i < NSCHEME; i++) if (!strcmp(k, schemes[i].key)) return &schemes[i];
	return NULL;
}
/* the base picture and the three layers, pre-scaled to the window once (they are only faded, never moved) */
static cairo_surface_t *bg_base, *bg_l[3], *bg_shard; static int bg_w, bg_h; static double bg_lx[3], bg_ly[3];
static const struct scheme *bg_sc; static float bg_dim = 1; static double bg_checked; static cairo_surface_t *bg_shard_src;
static void bg_prepare(void) {
	double nw = now_s();
	if (bg_base && nw - bg_checked > 2) {                                   /* the scheme changed, or the month or the hour did */
		bg_checked = nw; float dm; const struct scheme *sc = scheme_now(&dm);
		if (sc != bg_sc || dm != bg_dim) bg_w = 0;
	}
	if (bg_base && bg_w == W && bg_h == H) return;
	if (bg_base) { cairo_surface_destroy(bg_base); for (int i = 0; i < 3; i++) cairo_surface_destroy(bg_l[i]); }
	if (bg_shard) { cairo_surface_destroy(bg_shard); bg_shard = NULL; }
	bg_w = W; bg_h = H; bg_checked = nw; bg_sc = scheme_now(&bg_dim); bg_shard_src = img("Common.Background.Shard1");
	bg_base = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
	cairo_t *c = cairo_create(bg_base); cairo_surface_t *b = img("Common.Background");
	cairo_scale(c, (double)W / iw(b), (double)H / ih(b)); cairo_set_source_surface(c, b, 0, 0); cairo_pattern_set_filter(cairo_get_source(c), CAIRO_FILTER_BEST); cairo_paint(c); cairo_destroy(c);
	/* Layer1 445x717 Right=1 Bottom=-3; Layer2 640x678 Right=-44 Bottom=-28; Layer3 1366x302 Right=1 Bottom=1 (MinimumSize) */
	static const char *names[3] = { "Common.Background.Layer1", "Common.Background.Layer2", "Common.Background.Layer3" };
	static const double lw[3] = { 445, 640, 1366 }, lh[3] = { 717, 678, 302 }, rr[3] = { 0, 44, 0 }, bb[3] = { 3, 28, 0 };
	for (int i = 0; i < 3; i++) {
		double x = DW - rr[i] - lw[i], y = 768 - bb[i] - lh[i];
		int pw = (int)ceil(lw[i] * S), ph = (int)ceil(lh[i] * S);
		bg_l[i] = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
		cairo_t *lc = cairo_create(bg_l[i]); cairo_surface_t *s = img(names[i]);
		cairo_scale(lc, (double)pw / iw(s), (double)ph / ih(s)); cairo_set_source_surface(lc, s, 0, 0); cairo_pattern_set_filter(cairo_get_source(lc), CAIRO_FILTER_BEST); cairo_paint(lc); cairo_destroy(lc);
		bg_lx[i] = x * S; bg_ly[i] = OY + y * S;
	}
	if (bg_sc) {
		recolor(bg_base, bg_sc, bg_dim); for (int i = 0; i < 3; i++) recolor(bg_l[i], bg_sc, bg_dim);
		cairo_surface_t *sh = img("Common.Background.Shard1");
		bg_shard = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, iw(sh), ih(sh)); cairo_t *c2 = cairo_create(bg_shard);
		cairo_set_source_surface(c2, sh, 0, 0); cairo_paint(c2); cairo_destroy(c2); recolor(bg_shard, bg_sc, bg_dim);
	}
}
static void draw_background_at(cairo_t *cr, double t);
/* the window's pixels, when drawing straight into them: the background is then drawn in horizontal bands by a few
 * threads at once (it is only pictures composited, no text, so each thread has its own cairo context and band) */
static unsigned char *bg_target; static int bg_stride;
struct bgband { int y0, y1; double t; unsigned char *to; int stride; };
static void *bg_band(void *a) {
	struct bgband *b = a;
	cairo_surface_t *cs = cairo_image_surface_create_for_data(b->to + (size_t)b->y0 * b->stride, CAIRO_FORMAT_RGB24, bg_w, b->y1 - b->y0, b->stride);
	cairo_t *c = cairo_create(cs); cairo_translate(c, 0, -b->y0); draw_background_at(c, b->t); cairo_destroy(c);
	cairo_surface_flush(cs); cairo_surface_destroy(cs); return NULL;
}
/* a picture scaled over the whole window (a video frame, the visualizer), by bands in a few threads; only when
 * drawing straight into the window (not into a group), else false and the caller paints it itself */
static cairo_surface_t *main_cs;
struct pband { int y0, y1; cairo_surface_t *src; double ox, oy, sx, sy; cairo_filter_t f; };
static void *pp_band(void *a) {
	struct pband *b = a;
	cairo_surface_t *cs = cairo_image_surface_create_for_data(bg_target + (size_t)b->y0 * bg_stride, CAIRO_FORMAT_RGB24, W, b->y1 - b->y0, bg_stride);
	cairo_t *c = cairo_create(cs); cairo_translate(c, b->ox, b->oy - b->y0); cairo_scale(c, b->sx, b->sy);
	cairo_set_source_surface(c, b->src, 0, 0); cairo_pattern_set_filter(cairo_get_source(c), b->f); cairo_paint(c); cairo_destroy(c);
	cairo_surface_flush(cs); cairo_surface_destroy(cs); return NULL;
}
bool paint_parallel(cairo_t *cr, cairo_surface_t *src, double ox, double oy, double sx, double sy, cairo_filter_t f) {
	if (!bg_target || !main_cs || cairo_get_group_target(cr) != main_cs) return false;
	double x1, y1, x2, y2;                                                          /* not under a clip */
	cairo_save(cr); cairo_identity_matrix(cr); cairo_clip_extents(cr, &x1, &y1, &x2, &y2); cairo_restore(cr);
	if (x1 > 0 || y1 > 0 || x2 < W || y2 < H) return false;
	long n = sysconf(_SC_NPROCESSORS_ONLN); int nth = n < 2 ? 1 : n > 4 ? 4 : (int)n;
	cairo_surface_flush(main_cs);
	pthread_t th[4]; struct pband bd[4];
	for (int i = 0; i < nth; i++) { bd[i] = (struct pband){ H * i / nth, H * (i + 1) / nth, src, ox, oy, sx, sy, f }; if (i) pthread_create(&th[i], NULL, pp_band, &bd[i]); }
	pp_band(&bd[0]);
	for (int i = 1; i < nth; i++) pthread_join(th[i], NULL);
	cairo_surface_mark_dirty(main_cs);
	return true;
}
/* the background is made by a thread of its own, BG_FPS times a second: it moves slowly, and the menus then never wait for it.
 * Two pictures: the one being shown and the one being made. The main thread alone starts a picture and takes it when it is
 * done, so what bg_prepare makes is never replaced while the thread reads it. */
#define BG_FPS 30.0
static struct { pthread_t th; pthread_mutex_t mx; pthread_cond_t cv; bool on, busy; double t, began; unsigned char *px[2]; int w, h, show; bool have; } bgw = { .mx = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER };
static void bg_make(unsigned char *to, double t, int nth) {
	pthread_t th[4]; bool up[4] = { false }; struct bgband bd[4];
	for (int i = 0; i < nth; i++) { bd[i] = (struct bgband){ bg_h * i / nth, bg_h * (i + 1) / nth, t, to, bg_w * 4 }; if (i) { up[i] = pthread_create(&th[i], NULL, bg_band, &bd[i]) == 0; if (!up[i]) bg_band(&bd[i]); } }
	bg_band(&bd[0]);
	for (int i = 1; i < nth; i++) if (up[i]) pthread_join(th[i], NULL);
}
static int bg_cores(void) { static int n; if (!n) { long c = sysconf(_SC_NPROCESSORS_ONLN); n = c < 1 ? 1 : (int)c; } return n; }
static void *bg_worker(void *a) {
	(void)a; pthread_mutex_lock(&bgw.mx);
	for (;;) {
		while (!bgw.busy) pthread_cond_wait(&bgw.cv, &bgw.mx);
		unsigned char *to = bgw.px[!bgw.show]; double t = bgw.t; pthread_mutex_unlock(&bgw.mx);
		bg_make(to, t, bg_cores() >= 4 ? 2 : 1);
		pthread_mutex_lock(&bgw.mx); bgw.busy = false; pthread_cond_broadcast(&bgw.cv);
	}
	return NULL;
}
static void draw_background(cairo_t *cr, double now) {
	bool anim = cfg_int("animated_background", 1); double t = anim ? fmod(now - bg_t0, 18.0) : 16.5;
	static double shown_t = -1;
	pthread_mutex_lock(&bgw.mx);
	if (bgw.busy && (bgw.w != W || bgw.h != H)) while (bgw.busy) pthread_cond_wait(&bgw.cv, &bgw.mx);
	if (!bgw.busy) {                                                          /* the thread is idle: its pictures are ours */
		if (bgw.have) { bgw.show = !bgw.show; bgw.have = false; }
		const struct scheme *sc = bg_sc; float dm = bg_dim; bg_prepare();
		if (bgw.w != W || bgw.h != H || sc != bg_sc || dm != bg_dim || !bgw.px[0]) {
			if (bgw.w != W || bgw.h != H || !bgw.px[0]) for (int i = 0; i < 2; i++) { free(bgw.px[i]); bgw.px[i] = malloc((size_t)W * H * 4); if (!bgw.px[i]) abort(); }
			bgw.w = W; bgw.h = H; bg_make(bgw.px[bgw.show], t, bg_cores() > 4 ? 4 : bg_cores()); shown_t = t; bgw.began = now;
		} else if ((anim && now - bgw.began >= 1 / BG_FPS - 0.004) || (!anim && shown_t != t)) {
			if (!bgw.on) bgw.on = pthread_create(&bgw.th, NULL, bg_worker, NULL) == 0;
			bgw.t = shown_t = t; bgw.began = now; bgw.have = true;
			if (bgw.on) { bgw.busy = true; pthread_cond_broadcast(&bgw.cv); } else bg_make(bgw.px[!bgw.show], t, 1);
		}
	}
	unsigned char *px = bgw.px[bgw.show]; pthread_mutex_unlock(&bgw.mx);
	if (bg_target && bg_stride == W * 4) { cairo_surface_flush(cairo_get_target(cr)); memcpy(bg_target, px, (size_t)W * H * 4); cairo_surface_mark_dirty(cairo_get_target(cr)); return; }
	cairo_surface_t *cs = cairo_image_surface_create_for_data(px, CAIRO_FORMAT_RGB24, W, H, W * 4);
	cairo_save(cr); cairo_identity_matrix(cr); cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE); cairo_set_source_surface(cr, cs, 0, 0); cairo_paint(cr); cairo_restore(cr); cairo_surface_destroy(cs);
}
static void draw_background_at(cairo_t *cr, double t) {
	cairo_save(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE); cairo_set_source_surface(cr, bg_base, 0, 0); cairo_paint(cr); cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	/* Shard1: anchored to the bottom right corner, moved, turned and scaled about its centre */
	double a = kf_at(sha, KN(sha), t);
	if (a > 0.001) {
		cairo_surface_t *sh = bg_shard ? bg_shard : bg_shard_src;   /* no img() here: this runs in the band threads */
		double cx = (DW - iw(sh) / 2.0 + kf_at(shx, KN(shx), t)) * S, cy = OY + (768 - ih(sh) / 2.0 + kf_at(shy, KN(shy), t)) * S, sc = kf_at(shs, KN(shs), t) * S;
		cairo_save(cr); cairo_translate(cr, cx, cy); cairo_rotate(cr, kf_at(shr, KN(shr), t) * M_PI / 180); cairo_scale(cr, sc, sc);
		cairo_set_source_surface(cr, sh, -iw(sh) / 2.0, -ih(sh) / 2.0); cairo_paint_with_alpha(cr, a); cairo_restore(cr);
	}
	double la[3] = { kf_at(l1a, KN(l1a), t), kf_at(l2a, KN(l2a), t), kf_at(l3a, KN(l3a), t) };
	static const int order[3] = { 2, 1, 0 };                     /* Layer3, Layer2, Layer1 (markup order) */
	for (int k = 0; k < 3; k++) { int i = order[k]; if (la[i] > 0.001) { cairo_set_source_surface(cr, bg_l[i], bg_lx[i], bg_ly[i]); cairo_paint_with_alpha(cr, la[i]); } }
	cairo_restore(cr);
}

/* ---------- the quick link strip ---------- */
/* x of link j when link f has the focus: the selector stays at MENU_X, the strip scrolls under it */
static double link_x(int j, int f) {
	if (j == f) return MENU_X;
	if (j < f) return MENU_X - LINK_MARGIN - LINK_W - (f - j - 1) * (LINK_W + LINK_GAP);
	return MENU_X + SEL_W + LINK_MARGIN + (j - f - 1) * (LINK_W + LINK_GAP);
}
static void link_img_name(const struct link *l, bool focus, char *b, size_t n) {
	snprintf(b, n, "StartMenu.QuickLink.%s.%s", l->image, focus ? "Focus" : "NoFocus");
	if (focus && !strcmp(l->image, "PlayAll") && l->act == A_PICS_PLAYALL) snprintf(b, n, "StartMenu.QuickLink.PlayAllPics.Focus");
}
/* a link drawn as it looks without the focus, in its 170 wide slot: a wide picture (a strip of thumbnails) takes the
 * label right-aligned over it, flush with the slot's right edge; a small icon is centred under its centred label
 * (CenterQuickLinkContent), lower down (measured on the VM) */
static void draw_link_nowplaying(cairo_t *cr, const struct link *l, double x, double y, double alpha, bool focus);
/* games: a gamepad, drawn as Media Center's small white glyphs are (body, grips, the d-pad and buttons cut out) */
static void gamepad_glyph(cairo_t *cr, double cx, double cy, double s, double alpha) {
	cairo_save(cr); cairo_translate(cr, cx, cy); cairo_scale(cr, s, s);
	cairo_push_group(cr);
	cairo_new_path(cr);                                          /* the body: a rounded bar with two grips hanging down */
	cairo_move_to(cr, -15, -10); cairo_line_to(cr, 15, -10);
	cairo_curve_to(cr, 22, -10, 25, -6, 26, 0); cairo_curve_to(cr, 27.5, 7, 28, 12, 25, 14.5);
	cairo_curve_to(cr, 22, 17, 18, 15, 15, 10); cairo_curve_to(cr, 13, 7, 10, 6, 6, 6);
	cairo_line_to(cr, -6, 6); cairo_curve_to(cr, -10, 6, -13, 7, -15, 10);
	cairo_curve_to(cr, -18, 15, -22, 17, -25, 14.5); cairo_curve_to(cr, -28, 12, -27.5, 7, -26, 0);
	cairo_curve_to(cr, -25, -6, -22, -10, -15, -10); cairo_close_path(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, -10, 0, 16);
	cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, 0.80, 0.86, 0.95);
	cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OUT); cairo_set_source_rgba(cr, 0, 0, 0, 1);
	cairo_rectangle(cr, -19.5, -3.2, 9, 2.4); cairo_rectangle(cr, -16.2, -6.5, 2.4, 9); cairo_fill(cr);   /* the d-pad */
	static const double bx[4] = { 15, 19, 15, 11 }, by[4] = { -6, -2, 2, -2 };
	for (int i = 0; i < 4; i++) { cairo_arc(cr, bx[i], by[i], 1.6, 0, 2 * M_PI); cairo_fill(cr); }
	cairo_arc(cr, -5, 1, 2.6, 0, 2 * M_PI); cairo_fill(cr); cairo_arc(cr, 5, 1, 2.6, 0, 2 * M_PI); cairo_fill(cr);   /* the sticks */
	cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, alpha);
	cairo_restore(cr);
}
static void draw_link_games(cairo_t *cr, const struct link *l, double x, double y, double alpha, bool focus) {
	double w = focus ? SEL_W : LINK_W;
	int tw, th; text_size(cr, focus ? F_SEMI : F_REG, focus ? 20 : 18, l->label, &tw, &th);
	if (!focus) {                                                /* a small icon: label and glyph centred, as live tv's */
		double cx = x + LINK_W / 2;
		draw_text(cr, F_REG, 18, l->label, cx - tw / 2.0, y + 18, offwhite, alpha);
		gamepad_glyph(cr, cx, y + 82, 0.85, alpha * NOFOCUS_THUMB);
		return;
	}
	draw_text(cr, F_SEMI, 20, l->label, x + w - 18 - tw, y + 16, offwhite, alpha);
	cairo_surface_t *cv[5]; int n = games_link_covers(cv, 5);
	if (!n) { gamepad_glyph(cr, x + w / 2 + 10, y + 82, 1.05, alpha); return; }
	/* the covers in a fan, the first in front, from the right edge to the left as the picture library's strip */
	double ch = 70, cw0 = 50, step = n > 1 ? fmin(40, (w - 40 - cw0) / (n - 1)) : 0, right = x + w - 18;
	for (int i = n - 1; i >= 0; i--) {
		double cw = cw0, cx = right - cw - i * step, cy = y + 50 + (i ? 4 : 0);
		draw_shadow(cr, cx - 6, cy - 6, cw - 18, ch - 22, alpha * 0.5);
		draw_img_fit(cr, cv[i], cx, cy, cw, ch, alpha * (i ? 0.85 : 1), true);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.35 * alpha); cairo_set_line_width(cr, 1); cairo_rectangle(cr, cx + 0.5, cy + 0.5, cw - 1, ch - 1); cairo_stroke(cr);
	}
}
static void draw_link_nofocus(cairo_t *cr, const struct link *l, double x, double y, double alpha) {
	if (l->act == A_NOWPLAYING) { draw_link_nowplaying(cr, l, x, y, alpha, false); return; }
	if (l->act == A_GAMES) { draw_link_games(cr, l, x, y, alpha, false); return; }
	char n[128]; link_img_name(l, false, n, sizeof n); cairo_surface_t *th = img(n);
	int tw, tht; text_size(cr, F_REG, 18, l->label, &tw, &tht);
	if (iw(th) < 60) {
		double cx = x + LINK_W / 2;
		draw_text(cr, F_REG, 18, l->label, cx - tw / 2.0, y + 18, offwhite, alpha);
		draw_img(cr, th, cx - iw(th) / 2.0, y + 69, iw(th), ih(th), alpha * NOFOCUS_THUMB);
	} else {
		double r = x + LINK_W - 5;
		draw_text(cr, F_REG, 18, l->label, r - tw, y + 18, offwhite, alpha);
		draw_img(cr, th, r - iw(th), y + 52, iw(th), ih(th), alpha * NOFOCUS_THUMB);
	}
}
/* the link with the focus, inside the selector frame: label 20 pt semibold, right margin 18; its large picture under it */
/* Now Playing + Queue's "music": the cover, the song and the artist (NowPlayingQuickLinkContent, VM) */
static void draw_link_nowplaying(cairo_t *cr, const struct link *l, double x, double y, double alpha, bool focus) {
	double w = focus ? SEL_W : LINK_W;
	int tw, th; text_size(cr, focus ? F_SEMI : F_REG, focus ? 20 : 18, l->label, &tw, &th);
	draw_text(cr, focus ? F_SEMI : F_REG, focus ? 20 : 18, l->label, x + w - (focus ? 18 : 5) - tw, y + (focus ? 16 : 18), offwhite, alpha);
	extern cairo_surface_t *np_cover(void); cairo_surface_t *c = np_cover();
	double cx = x + (focus ? 16 : w - 5 - 120), cy = y + 56, cs = 38;
	if (c) draw_img_fit(cr, c, cx, cy, cs, cs, alpha, true); else draw_img(cr, img("Browse.Audio.NoImage"), cx, cy, cs, cs, alpha);
	if (focus) { draw_text_w(cr, F_REG, 12, now_playing_title(), cx + cs + 8, cy + 2, w - 80, 0, offwhite, alpha); extern const char *now_playing_sub(void); draw_text_w(cr, F_REG, 12, now_playing_sub(), cx + cs + 8, cy + 20, w - 80, 0, lightblue, alpha); }
}
static void draw_link_focus(cairo_t *cr, const struct link *l, double x, double y, double alpha) {
	if (l->act == A_NOWPLAYING) { draw_link_nowplaying(cr, l, x, y, alpha, true); return; }
	if (l->act == A_GAMES) { draw_link_games(cr, l, x, y, alpha, true); return; }
	char n[128]; link_img_name(l, true, n, sizeof n); cairo_surface_t *th = img(n);
	int tw, tht; text_size(cr, F_SEMI, 20, l->label, &tw, &tht);
	draw_text(cr, F_SEMI, 20, l->label, x + SEL_W - 18 - tw, y + 16, offwhite, alpha);
	draw_img(cr, th, x + SEL_W - iw(th), y + 56, iw(th), ih(th), alpha);
}

/* the selector: the glass frame with its shadow, scaled by the press animation */
static void draw_selector(cairo_t *cr, double y, double now) {
	double sc = 1;
	if (press_t0 > release_t0) sc = lerp(1, 0.9, ease_in(seg(now, press_t0, 0.067), 1));
	else if (now - release_t0 < 0.067) sc = lerp(0.9, 1, ease_in(seg(now, release_t0, 0.067), 1));
	double la = 1, ls = 1, u = now - launch_t0 - menu_delay();
	if (launching) {                                             /* Start.Selector.Launch.Full: from 0.2, 0.1 .. 0.9 s */
		if (u < 0.9) { ls = u < 0.1 ? 0.2 : lerp(0.2, 1, ease_in((u - 0.1) / 0.8, 0.8)); la = u < 0.1 ? 0 : clamp01((u - 0.1) / 0.8); }
	} else if (u < 0.367) {                                      /* Start.Selector.Return: from 0.8 */
		ls = u < 0.033 ? 0.8 : lerp(0.8, 1, ease_in((u - 0.033) / 0.334, 0.8)); la = u < 0.133 ? 0 : clamp01((u - 0.133) / 0.234);
	}
	sc *= ls;
	cairo_save(cr); cairo_translate(cr, MENU_X + SEL_W / 2, y + SEL_H / 2); cairo_scale(cr, sc, sc); cairo_translate(cr, -(MENU_X + SEL_W / 2), -(y + SEL_H / 2));
	static const int shadow_grid[4] = { 40, 40, 41, 48 };
	draw_nine(cr, img("Overlays.Shadow"), shadow_grid, MENU_X, y, SEL_W + 35, SEL_H + 42, la);
	draw_img(cr, img("StartMenu.QuickLink.Background"), MENU_X, y, SEL_W, SEL_H, la);
	cairo_restore(cr);
}

static void draw_strip(cairo_t *cr, struct category *c, double strip_y, double now, double alpha) {
	double e = ease_in(seg(now, link_t0 + 0.067, 0.333), 0.7);
	int f = c->focus, pf = prev_link;
	if (pf < 0 || pf >= c->n) pf = f;
	cairo_save(cr);
	cairo_rectangle(cr, 0, strip_y - 40, DW, SEL_H + 80); cairo_clip(cr);
	for (int j = 0; j < c->n; j++) {
		double x = lerp(link_x(j, pf), link_x(j, f), e);
		if (x > DW || x + SEL_W < 0) continue;
		double fa = j == f ? e : j == pf ? 1 - e : 0;            /* how much this link looks focused */
		if (fa < 1) draw_link_nofocus(cr, &c->links[j], x, strip_y, alpha * (1 - fa));
		if (fa > 0) draw_link_focus(cr, &c->links[j], j == f ? MENU_X : x, strip_y, alpha * fa);
	}
	cairo_restore(cr);
}

/* ---------- the Start page ---------- */
void draw_start(cairo_t *cr, double now) {
	/* "start": Light 120 pt, MediumBlue at 25 %, fading out downwards (Clip FadeSize 100, FarOffset -30) */
	{
		int tw, th; text_size(cr, F_LIGHT, 120, "start", &tw, &th);
		double x = 45, y = 176;
		double u = now - launch_t0 - menu_delay(), sa = 1, ss = 1;   /* Start.StartText.Launch.Full: 0.8 -> 1 about its bottom centre */
		if (u < 0.533) { double e2 = clamp01(u / 0.533); sa = e2; ss = lerp(0.8, 1, ease_in(e2, 0.5)); }
		static cairo_surface_t *kept; static double kept_s;       /* once it stands still: kept as a picture */
		if (u >= 0.533) {
			if (!kept || kept_s != S) {
				if (kept) cairo_surface_destroy(kept);
				kept_s = S; kept = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)ceil((tw + 20) * S) + 1, (int)ceil((th + 20) * S) + 1);
				cairo_t *k = cairo_create(kept); cairo_scale(k, S, S); cairo_translate(k, 10 - x + (floor((x - 10) * S) / S - (x - 10)) * -1, 10 - y + (floor((y - 10) * S) / S - (y - 10)) * -1);
				static const double mb[3] = { C_MEDIUMBLUE }; cairo_push_group(k); draw_text(k, F_LIGHT, 120, "start", x, y, mb, 0.25);
				cairo_pattern_t *m = cairo_pattern_create_linear(0, y + th - 30 - 100, 0, y + th - 30);
				cairo_pattern_add_color_stop_rgba(m, 0, 0, 0, 0, 1); cairo_pattern_add_color_stop_rgba(m, 1, 0, 0, 0, 1 - 0.8);
				cairo_pop_group_to_source(k); cairo_mask(k, m); cairo_pattern_destroy(m); cairo_destroy(k);
			}
			cairo_matrix_t mx; cairo_get_matrix(cr, &mx);
			if (fabs(mx.xx - S) < 1e-9) { double dx = (x - 10) * S, dy = (y - 10) * S;
				cairo_save(cr); cairo_identity_matrix(cr); cairo_set_source_surface(cr, kept, floor(dx) + mx.x0, floor(dy) + mx.y0); cairo_paint(cr); cairo_restore(cr); goto start_done; }
		}
		cairo_save(cr); cairo_translate(cr, x + tw / 2.0, y + th); cairo_scale(cr, ss, ss); cairo_translate(cr, -(x + tw / 2.0), -(y + th));
		cairo_rectangle(cr, x - 10, y - 10, tw + 20, th + 20); cairo_clip(cr);   /* the group is only as big as the clip */
		cairo_push_group(cr);
		static const double mb[3] = { C_MEDIUMBLUE };
		draw_text(cr, F_LIGHT, 120, "start", x, y, mb, 0.25 * sa);
		cairo_pattern_t *m = cairo_pattern_create_linear(0, y + th - 30 - 100, 0, y + th - 30);
		cairo_pattern_add_color_stop_rgba(m, 0, 0, 0, 0, 1); cairo_pattern_add_color_stop_rgba(m, 1, 0, 0, 0, 1 - 0.8);
		cairo_pop_group_to_source(cr); cairo_mask(cr, m); cairo_pattern_destroy(m);
		cairo_restore(cr);
		start_done:;
	}
	/* the logo at the top right (Margins 0, 28, 48, 0) and the clock 9 to its left; hidden while the mouse is in use */
	if (chrome_alpha(now) < 0.999) {
		cairo_save(cr); cairo_rectangle(cr, DW - 600, 0, 600, 110); cairo_clip(cr);
		bool grp = chrome_alpha(now) > 0.001; if (grp) cairo_push_group(cr);
		cairo_surface_t *logo = img("StartMenu.Logo.Small");
		double lx = DW - 48 - iw(logo), ly = 28;
		double u = now - launch_t0 - menu_delay();
		double la = u < 0.633 ? 0 : clamp01((u - 0.633) / 0.534);  /* Start.Logo.Launch */
		draw_img(cr, logo, lx, ly, iw(logo), ih(logo), la);
		/* on the first arrival the product name stands beside the logo; after 9 s it fades out (3 s) as the clock
		 * fades in (from 3 to 5 s) - ClockTimer, Start.Logo.ProductName.Launch.Hide, Start.Clock.Launch */
		double ct = now - launch_t0 - menu_delay() - 9.0, pa = 0, ca = 1;
		if (launching) { pa = ct < 0 ? la : 1 - clamp01(ct / 3.0); ca = ct < 3 ? 0 : clamp01((ct - 3) / 2.0); }
		if (pa > 0.001) { cairo_surface_t *pn = img("StartMenu.Logo.Text.Small"); draw_img(cr, pn, lx - 6 - iw(pn), ly + ih(logo) / 2.0 - ih(pn) / 2.0 - 2, iw(pn), ih(pn), pa); }
		char ck[32]; clock_text(ck, sizeof ck);
		int tw, th; text_size(cr, F_SEMI, 17, ck, &tw, &th);
		draw_text(cr, F_SEMI, 17, ck, lx - 9 - tw, ly + ih(logo) / 2.0 - th / 2.0 + 3, offwhite, ca * (launching ? 1 : la));
		if (grp) { cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, 1 - chrome_alpha(now)); }
		cairo_restore(cr);
	}

	/* the menu: categories move with Start.Category.Move (0.267 s SCurve) */
	double th = cat_th(cr);
	double e = scurve(seg(now, cat_t0, 0.267));
	double strip_top = MENU_Y + MENU_H / 2 - SEL_H / 2;
	draw_selector(cr, strip_top, now);

	double lw = 0;                                               /* the labels grow to the right only (from 2x on arrival): the group is no wider than them */
	for (int i = 0; i < NCAT; i++) { int w, h; text_size(cr, F_SEMI, CAT_PT, cats[vis[i]].title, &w, &h); lw = fmax(lw, w); }
	lw = lw * (now - launch_t0 - menu_delay() < 1.5 ? 2 * CAT_FOCUS_SCALE : CAT_FOCUS_SCALE) + CAT_INDENT + 12;
	cairo_save(cr); cairo_rectangle(cr, MENU_X - 12, MENU_Y - 30, fmin(lw + 12, DW - MENU_X + 12), MENU_H + 20); cairo_clip(cr);   /* the scroller's box: nothing shows outside its fades */
	cairo_push_group(cr);
	for (int k = sel_cat - 8; k <= sel_cat + 8; k++) {
		double y = lerp(item_top(cr, k, prev_cat), item_top(cr, k, sel_cat), e);
		if (y > 768 || y + th < 0) continue;
		struct category *c = CAT(k);
		/* focus look: gaining takes 0.133..0.267 s (SCurve), losing 0.1 s */
		int slot = mod(k, 64); double fa;
		if (focus_on[slot]) fa = scurve(seg(now, focus_t0[slot] + 0.133, 0.134));
		else fa = 1 - scurve(seg(now, focus_t0[slot], 0.1));
		if (!focus_on[slot] && now - focus_t0[slot] > 0.1) fa = 0;
		double label_y = y + 2 * fa;
		double x = MENU_X + CAT_INDENT * (1 - fa);
		double rgb[3]; for (int i = 0; i < 3; i++) rgb[i] = lerp(lightblue[i], offwhite[i], fa);
		double a = lerp(0.75, 1, fa), sc = lerp(1, CAT_FOCUS_SCALE, fa);
		/* launch / return: Start.Category.Return - from 1.3x, transparent, each row 0.067 s later */
		double lt = now - launch_t0 - menu_delay() - fabs((double)(k - sel_cat)) * 0.067;
		if (launching && lt < 0.8) {                             /* Start.Category.Launch.Full: from 2x, 0.3 .. 0.8 s */
			if (lt < 0.3) a = 0;
			else { double u = (lt - 0.3) / 0.5; sc *= lerp(2.0, 1, ease_in(u, 0.4)); a *= lt < 0.35 ? 0.3 * (lt - 0.3) / 0.05 : lerp(0.3, 1, (lt - 0.35) / 0.45); }
		} else if (!launching && lt < 0.5) { double u = clamp01(lt / 0.5); sc *= lerp(1.3, 1, ease_in(u, 1)); a *= u; }
		cairo_save(cr);
		cairo_translate(cr, x, label_y + th / 2); cairo_scale(cr, sc, sc); cairo_translate(cr, -x, -(label_y + th / 2));
		draw_text(cr, F_SEMI, CAT_PT, c->title, x, label_y - 5.5, rgb, a);   /* -5.5: where Media Center puts the line in its box (VM) */
		cairo_restore(cr);
	}
	/* the Scroller's fades: near (top) 232-30 .. +52, far (bottom) 232+360-10 .. -52 */
	cairo_pattern_t *m = cairo_pattern_create_linear(0, MENU_Y - 30, 0, MENU_Y + MENU_H - 10);
	double span = MENU_H + 20, f = 52 / span;
	cairo_pattern_add_color_stop_rgba(m, 0, 0, 0, 0, 0); cairo_pattern_add_color_stop_rgba(m, f, 0, 0, 0, 1);
	cairo_pattern_add_color_stop_rgba(m, 1 - f, 0, 0, 0, 1); cairo_pattern_add_color_stop_rgba(m, 1, 0, 0, 0, 0);
	cairo_pop_group_to_source(cr); cairo_mask(cr, m); cairo_pattern_destroy(m);
	cairo_restore(cr);

	/* the focused category's strip: Start.LinkStrip.Show.Up/Down (hidden 0.2 s, then 0.1 s from 20 above / below) */
	struct category *c = CAT(sel_cat);
	double st = now - cat_t0, oy = 0, sa = 1;
	if (cat_t0 > launch_t0 + 0.01) { if (st < 0.2) sa = 0; else if (st < 0.3) { double u = (st - 0.2) / 0.1; sa = u; oy = 20 * nav_dir * (1 - u); } }
	double lt = now - launch_t0 - menu_delay(), sx = 0;
	if (launching && lt < 1.333) { double u = clamp01((lt - 0.533) / 0.8); sa *= u; sx = -350 * (1 - ease_in(u, 3)); }   /* Start.LinkStrip.Launch.Full */
	else if (!launching && lt < 0.8) { double u = clamp01((lt - 0.3) / 0.5); sa *= u; sx = -120 * (1 - ease_in(u, 3)); }
	if (sa > 0.001) { cairo_save(cr); cairo_translate(cr, sx, oy); draw_strip(cr, c, strip_top, now, sa); cairo_restore(cr); }
}

/* ---------- the mouse's chrome (ToolbarHost.mcml: MainToolBar, CaptionToolBar, TransportToolBar) ----------
 * Moving the mouse shows them (0.3 s), 5.5 s without moving hides them again (0.2 s, measured on the VM); meanwhile the
 * logo and the clock make way. Hit regions are collected while drawing, in design units. */
enum hit { H_NONE, H_BACK, H_HOME, H_MIN, H_WIN, H_EXIT, H_REC, H_CHDN, H_CHUP, H_STOP, H_REW, H_PREV, H_PLAY, H_NEXT, H_FF, H_MUTE, H_VOLDN, H_VOLUP, H_CHEV_L, H_CHEV_R, H_PM0 = 100 };
struct hitbox { double x, y, w, h; int id; };
static struct hitbox hits[64]; static int n_hits;
int hover_id, press_id;
static double mouse_t = -100, chrome_t0 = -100;      /* last pointer motion; when the chrome began to show */
#define CHROME_IDLE 5.5
double chrome_alpha(double now) {
	if (mouse_t < 0) return 0;
	if (now - mouse_t < CHROME_IDLE) return clamp01((now - chrome_t0) / 0.3);
	return 1 - clamp01((now - mouse_t - CHROME_IDLE) / 0.2);
}
void add_hit(double x, double y, double w, double h, int id) { if (n_hits < 64) hits[n_hits++] = (struct hitbox){ x, y, w, h, id }; }
static int hit_at(double x, double y) { for (int i = n_hits - 1; i >= 0; i--) if (x >= hits[i].x && x < hits[i].x + hits[i].w && y >= hits[i].y && y < hits[i].y + hits[i].h) return hits[i].id; return H_NONE; }

struct tb { const char *image; int id; bool disabled; const char *text; bool divider; };
/* a button of the "two foot" set: TwoFoot.Control.<name>.NoFocus / Focus / Pressed / Disabled, at least 29 x 24 */
static void tb_button(cairo_t *cr, const struct tb *b, double x, double cy, double alpha) {
	char n[96]; const char *st = b->disabled ? "Disabled" : press_id == b->id && hover_id == b->id ? "Pressed" : hover_id == b->id ? "Focus" : "NoFocus";
	snprintf(n, sizeof n, "TwoFoot.Control.%s.%s", b->image, st); cairo_surface_t *im = img(n);
	double w = fmax(29, iw(im)), h = fmax(24, ih(im));
	draw_img(cr, im, x + (w - iw(im)) / 2, cy - ih(im) / 2.0, iw(im), ih(im), alpha);
	if (!b->disabled && b->id) add_hit(x, cy - h / 2, w, h, b->id);
}
static double tb_width(cairo_t *cr, const struct tb *b, double pad) {
	if (b->divider) return 2 + 2;
	if (b->text) { int tw, th; text_size(cr, F_SEMI, 13.33, b->text, &tw, &th); return 9 + tw + 4; }
	char n[96]; snprintf(n, sizeof n, "TwoFoot.Control.%s.NoFocus", b->image); return fmax(29, iw(img(n))) + 2 * pad;
}
/* a toolbar: its picture stretched to the buttons (SizingPolicy SizeToChildren), the buttons in a row, centred */
static void toolbar(cairo_t *cr, const char *bg, const struct tb *b, int n, double pad, const double padding[4], bool right, bool bottom, double alpha, double oy) {
	double w = padding[0] + padding[2], hmax = 24;
	for (int i = 0; i < n; i++) { w += tb_width(cr, &b[i], pad); if (!b[i].divider && !b[i].text) { char nm[96]; snprintf(nm, sizeof nm, "TwoFoot.Control.%s.NoFocus", b[i].image); hmax = fmax(hmax, ih(img(nm))); } }
	double h = padding[1] + hmax + padding[3];
	double x0 = right ? DW - w : 0, y0 = (bottom ? 768 - h : 0) + oy;
	draw_img(cr, img(bg), x0, y0, w, h, alpha);
	double x = x0 + padding[0], cy = y0 + padding[1] + hmax / 2;
	for (int i = 0; i < n; i++) {
		double bw = tb_width(cr, &b[i], pad);
		if (b[i].divider) { cairo_surface_t *d = img("TwoFoot.Control.Divider"); draw_img(cr, d, x + 1, cy - ih(d) / 2.0, iw(d), ih(d), alpha); }
		else if (b[i].text) { int tw, th; text_size(cr, F_SEMI, 13.33, b[i].text, &tw, &th); draw_text(cr, F_SEMI, 13.33, b[i].text, x + 9, cy - th / 2.0, offwhite, alpha * (b[i].disabled ? 0.45 : 1)); }
		else tb_button(cr, &b[i], x + pad, cy, alpha);
		x += bw;
	}
}
static bool muted;
static bool can_go_back(void);
static void draw_chrome(cairo_t *cr, double now) {
	double a = chrome_alpha(now); if (a <= 0.001) return;
	bool showing = now - mouse_t < CHROME_IDLE;
	double t = showing ? clamp01((now - chrome_t0) / 0.3) : 1 - clamp01((now - mouse_t - CHROME_IDLE) / 0.2);
	double slide = showing ? 60 * (1 - ease_in(t, 3)) : 60 * (1 - t);
	static const double mp[4] = { 8, 8, 2, 2 }, cp[4] = { 30, 8, 8, 20 }, tp[4] = { 30, 0, 8, 8 };
	struct tb main_b[] = { { "GoBack", H_BACK, !can_go_back(), NULL, false }, { "Menu", H_HOME, false, NULL, false } };
	toolbar(cr, "TwoFoot.FullScreen.TopBar.Left", main_b, 2, 4, mp, false, false, a, -slide);
	struct tb cap_b[] = { { "Minimize", H_MIN, false, NULL, false }, { "Restore", H_WIN, false, NULL, false }, { "Exit", H_EXIT, false, NULL, false } };
	if (!media_only) toolbar(cr, "TwoFoot.FullScreen.TopBar.Right", cap_b, 3, 2, cp, true, false, a, 0);   /* media only: no way out but the power menu */
	bool ch = transport_enabled(T_CHUP);
	struct tb tr_b[] = { { "Record", H_REC, !transport_enabled(T_REC), NULL, false }, { NULL, 0, false, NULL, true }, { NULL, 0, !ch, "ch", false }, { "Minus", H_CHDN, !ch, NULL, false }, { "Plus", H_CHUP, !ch, NULL, false },
		{ NULL, 0, false, NULL, true }, { "Stop", H_STOP, !transport_enabled(T_STOP), NULL, false }, { NULL, 0, false, NULL, true }, { "Backward", H_REW, !transport_enabled(T_REW), NULL, false }, { "Previous", H_PREV, !transport_enabled(T_PREV), NULL, false },
		{ transport_enabled(-1) ? "Pause" : "Play", H_PLAY, !transport_enabled(T_PLAYPAUSE), NULL, false }, { "Next", H_NEXT, !transport_enabled(T_NEXT), NULL, false }, { "Forward", H_FF, !transport_enabled(T_FF), NULL, false }, { NULL, 0, false, NULL, true },
		{ muted ? "MuteOn" : "Mute", H_MUTE, false, NULL, false }, { "Minus", H_VOLDN, false, NULL, false }, { "Plus", H_VOLUP, false, NULL, false } };
	toolbar(cr, "TwoFoot.FullScreen.BottomBar", tr_b, (int)(sizeof tr_b / sizeof *tr_b), 2, tp, true, true, a, slide);
}
/* the strip's AutoScrollRegions: a chevron at each side of the screen while the mouse is in use */
static void draw_chevrons(cairo_t *cr, double now, double strip_top) {
	double a = chrome_alpha(now); if (a <= 0.001) return;
	for (int side = 0; side < 2; side++) {
		int id = side ? H_CHEV_R : H_CHEV_L;
		char n[64]; snprintf(n, sizeof n, "AutoScroll.Chevron.%s%s", side ? "Right" : "Left", press_id == id && hover_id == id ? ".Pressed" : hover_id == id ? "" : ".Rest");
		cairo_surface_t *c = img(n);
		double x = side ? DW - 4 - iw(c) : 4, y = strip_top + SEL_H / 2 - 13 - ih(c) / 2.0;   /* -13: measured on the VM */
		draw_img(cr, c, x, y, iw(c), ih(c), a); add_hit(x, y, iw(c), ih(c), id);
	}
}

/* ---------- the power menu (PowerMenu.mcml; its five buttons and their colours as on the VM) ---------- */
struct pm_item { const char *label, *icon, *colour, *cmd; };
static const struct pm_item pm_items[] = {
	{ "Close", "Close", "Red", NULL },
	{ "Log Off", "LogOff", "Yellow", "wayhorn-endsession logoff" },
	{ "Shut Down", "Shutdown", "Red", "wayhorn-endsession shutdown" },
	{ "Restart", "Restart", "Green", "wayhorn-endsession restart" },
	{ "Sleep", "Standby", "Yellow", "wayhorn-lock & sleep 2; loginctl suspend || systemctl suspend || pm-suspend" },
};
#define PM_N 5
static bool pm_open; static double pm_t0 = -10, pm_close_t0 = -10; static int pm_focus; static double pm_item_t0 = -10;
/* the page behind: Start.Popup.Show (0.3 s) pushes it back (z 100 = 0.95 on the VM) to half opacity; Hide 0.2 s */
static double pm_back(double now, double *scale) {
	double u = pm_open ? scurve(seg(now, pm_t0, 0.3)) : 1 - scurve(seg(now, pm_close_t0, 0.2));
	*scale = lerp(1, 0.95, u); return lerp(1, 0.5, u);
}
static void draw_power_menu(cairo_t *cr, double now) {
	double t = now - pm_t0, ct = now - pm_close_t0;
	if (!pm_open && ct > 0.25) return;
	/* the frame: outline (5 px nine-grid) round the 364 wide background with 10 of padding, shadow +38/+43; the whole
	 * thing with its shadow is centred */
	double bw = 364 + 10, bh = 175 + 10, x0 = (DW - (bw + 38)) / 2, y0 = (768 - (bh + 43)) / 2;
	double sx = 1, sy = 1, a = 1;
	if (pm_open) {                                           /* Menu.Horizontal.Show */
		if (t < 0.1) { sx = sy = 0.1; } else if (t < 0.19) { sx = 0.1; sy = lerp(0.1, 1, (t - 0.1) / 0.09); }
		else if (t < 0.3) sx = lerp(0.1, 0.9, ease_in((t - 0.19) / 0.11, 3)); else if (t < 0.4) sx = lerp(0.9, 1, (t - 0.3) / 0.1);
		a = clamp01(t / 0.19);
	} else { double u = clamp01(ct / 0.25); sx = sy = lerp(1, 0.65, u); a = 1 - u; }   /* Menu.Hide */
	cairo_save(cr);
	cairo_translate(cr, x0 + bw / 2, y0 + bh / 2); cairo_scale(cr, sx, sy); cairo_translate(cr, -(x0 + bw / 2), -(y0 + bh / 2));
	static const int shadow_grid[4] = { 40, 40, 41, 48 }, outline_grid[4] = { 4, 4, 4, 4 };
	draw_nine(cr, img("Overlays.Shadow"), shadow_grid, x0, y0, bw + 38, bh + 43, a);
	draw_img(cr, img("Notifications.PowerMenu.Background"), x0 + 5, y0 + 5, 364, 175, a);
	draw_nine(cr, img("Overlays.Outline"), outline_grid, x0, y0, bw, bh, a);
	double ca = pm_open ? (t < 0.4 ? 0 : clamp01((t - 0.4) / 0.25)) : a;        /* MenuContent.Show */
	double cr_ = x0 + 15 + 344, cy = y0 + 15;
	cairo_surface_t *logo = img("Notifications.PowerMenu.Logo"), *lt = img("Notifications.PowerMenu.Logo.Text");
	draw_img(cr, logo, cr_ - iw(logo), cy + 2, iw(logo), ih(logo), ca);
	draw_img(cr, lt, cr_ - iw(logo) - iw(lt), cy + 2, iw(lt), ih(lt), ca);
	double by = cy + 2 + ih(logo) + 16 + 10, bx0 = cr_ - PM_N * 69 + 5;
	double ia = pm_open ? (t < 0.25 ? 0 : clamp01((t - 0.25) / 0.25)) : a, ix = pm_open && t < 0.45 ? (t < 0.3 ? -100 : -100 * (1 - (t - 0.3) / 0.15)) : 0;   /* MenuItem.Horizontal.Show */
	for (int i = 0; i < PM_N; i++) {
		double x = bx0 + i * 69 + ix; char n[96];
		bool foc = i == pm_focus;
		draw_img(cr, img("Notifications.PowerMenu.Button.NoFocus"), x, by, 59, 58, ia * (foc ? 1 - ca * 0 : 1));
		if (foc) { snprintf(n, sizeof n, "Notifications.PowerMenu.%s.Focus", pm_items[i].colour); draw_img(cr, img(n), x, by, 59, 58, ia); }
		snprintf(n, sizeof n, "Notifications.PowerMenu.Icon.%s", pm_items[i].icon); cairo_surface_t *ic = img(n);
		draw_img(cr, ic, x + (59 - iw(ic)) / 2.0, by + (58 - ih(ic)) / 2.0, iw(ic), ih(ic), ia);
		if (foc) { snprintf(n, sizeof n, "Notifications.PowerMenu.%s.FocusOverlay", pm_items[i].colour); draw_img(cr, img(n), x, by, 59, 58, ia); }
		if (foc && press_id == H_PM0 + i) { snprintf(n, sizeof n, "Notifications.PowerMenu.%s.PressedHighlight", pm_items[i].colour); draw_img(cr, img(n), x, by, 59, 58, ia); }
		if (pm_open) add_hit(x, by, 59, 58, H_PM0 + i);
	}
	/* the focused button's name under the row, at the first button's left */
	double la = ca; if (now - pm_item_t0 < 0.15) la *= clamp01((now - pm_item_t0) / 0.15);
	draw_text(cr, F_REG, 18, pm_items[pm_focus].label, bx0, by + 58 - 4, offwhite, la);   /* -4: measured on the VM */
	cairo_restore(cr);
}

/* ---------- the product's name: Media Center's pictures say "Windows Media Center"; the same pictures are drawn again
 * with "Wayhorn", in the same Segoe Media Center weights, size, colour and place ---------- */
/* a markup line drawn in white, sized so that `ref` (same markup, the original wording) would be `ref_h` pixels high in
 * ink; the baseline sits where the original's does, the descenders hang into an equal margin above and below */
static cairo_surface_t *name_picture(const char *markup, const char *ref, double ref_h, int pad_l, int pad_r, int canvas_h, int base_y) {
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4); cairo_t *c0 = cairo_create(tmp);
	PangoLayout *l = pango_cairo_create_layout(c0); pango_cairo_context_set_resolution(pango_layout_get_context(l), 96);
	PangoRectangle ink, log;
	char m[600]; snprintf(m, sizeof m, ref, 40.0, 40.0); pango_layout_set_markup(l, m, -1); pango_layout_get_pixel_extents(l, &ink, &log);
	double pt = 40.0 * ref_h / ink.height;
	snprintf(m, sizeof m, ref, pt, pt); pango_layout_set_markup(l, m, -1); pango_layout_get_pixel_extents(l, &ink, &log);
	int top = ink.y, base = pango_layout_get_baseline(l) / PANGO_SCALE;      /* the original's ink top and baseline */
	snprintf(m, sizeof m, markup, pt, pt); pango_layout_set_markup(l, m, -1); pango_layout_get_pixel_extents(l, &ink, &log);
	int desc = ink.y + ink.height - base; if (desc < 0) desc = 0;
	int w = ink.width + pad_l + pad_r, h = (base - top) + 2 * desc, oy = desc - top;
	if (canvas_h > 0) { h = canvas_h; oy = base_y - base; }       /* a fixed picture: the baseline where the original has it */
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); cairo_t *c = cairo_create(s);
	cairo_move_to(c, pad_l - ink.x, oy); cairo_set_source_rgb(c, C_OFFWHITE); pango_cairo_update_layout(c, l); pango_cairo_show_layout(c, l);
	cairo_destroy(c); g_object_unref(l); cairo_destroy(c0); cairo_surface_destroy(tmp);
	return s;
}
/* the reflection: upside down and softened, 4 px of blur room above and below as in the original */
static cairo_surface_t *mirror_picture(cairo_surface_t *src) {
	int w = iw(src), h = ih(src) + 8;
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); cairo_t *c = cairo_create(s);
	static const double k[5] = { .1, .2, .4, .2, .1 };
	for (int dy = -2; dy <= 2; dy++) for (int dx = -1; dx <= 1; dx++) {
		cairo_save(c); cairo_translate(c, dx, h - 4 + dy); cairo_scale(c, 1, -1);
		cairo_set_source_surface(c, src, 0, 0); cairo_paint_with_alpha(c, k[dy + 2] / 3 * 2.2); cairo_restore(c);
	}
	cairo_destroy(c); return s;
}
static void make_name_pictures(void) {
	cairo_surface_t *w = name_picture("<span font_desc='Segoe Media Center Semibold, %.2f'>Wayhorn</span>", "<span font_desc='Segoe Media Center Semibold, %.2f'>Windows</span>", 31, 4, 5, 0, 0);
	img_put("StartMenu.Launch.Text.Windows", w);
	img_put("StartMenu.Launch.Text.Windows.Mirror", mirror_picture(w));
	img_put("StartMenu.Logo.Text.Small", name_picture("<span font_desc='Segoe Media Center Semibold, %.2f'>Wayhorn</span><span font_desc='Segoe Media Center, %.2f' alpha='70%%'> Media Center</span>",
		"<span font_desc='Segoe Media Center Semibold, %.2f'>Windows</span><span font_desc='Segoe Media Center, %.2f' alpha='70%%'> Media Center</span>", 19, 0, 0, 0, 0));
	img_put("Notifications.PowerMenu.Logo.Text", name_picture("<span font_desc='Segoe Media Center Semibold, %.2f'>Wayhorn</span><span font_desc='Segoe Media Center, %.2f' alpha='70%%'> Media Center</span>",
		"<span font_desc='Segoe Media Center Semibold, %.2f'>Windows</span><span font_desc='Segoe Media Center, %.2f' alpha='70%%'> Media Center</span>", 17, 4, 4, 36, 26));
}

/* ---------- the launch: the Windows flag with "Windows Media Center", gleams, flare and reflection (StartMenuOverlay
 * #Launch and Start.Launch.*.Full) ---------- */
static double exp_i(double t) { t = clamp01(t); return t * t; }
static void draw_launch(cairo_t *cr, double now) {
	double t = now - launch_t0;
	if (!launching || t > 2.6) return;
	double bga = t < 1.6 ? 1 : 1 - scurve((t - 1.6) / 1.0);
	cairo_set_source_rgba(cr, 0, 0, 0, bga); cairo_paint(cr);
	cairo_surface_t *sk = img("StartMenu.Launch.Skittle"), *tw_ = img("StartMenu.Launch.Text.Windows"), *tm = img("StartMenu.Launch.Text.Media"), *tc = img("StartMenu.Launch.Text.Center");
	double w = iw(sk) + 16 + iw(tw_) + 6 + iw(tm) + 6 + iw(tc), h = ih(sk);
	double mx = (DW - w) / 2, my = (768 - h) / 2;
	double sc = t < 0.133 ? 1 : lerp(1, 0.38, exp_i((t - 0.133) / 1.834));
	/* alpha curves: SCurve up to 1, hold, SCurve down */
	#define FADE(t0, t1, t2, t3) (t < t0 ? 0 : t < t1 ? scurve((t - t0) / (t1 - t0)) : t < t2 ? 1 : t < t3 ? 1 - scurve((t - t2) / (t3 - t2)) : 0)
	double a_sk = FADE(0.133, 0.833, 1.4, 1.867), a_ms = a_sk, a_md = FADE(0.167, 0.867, 1.433, 1.9), a_ct = FADE(0.2, 0.9, 1.467, 1.933);
	double sk_cx = mx + iw(sk) / 2.0, sk_cy = my + h / 2.0;
	for (int mirror = 0; mirror < 2; mirror++) {
		double oy = mirror ? h + 50 : 0, ma = 1;
		if (mirror) ma = t < 0.133 ? 0.6 * t / 0.133 : lerp(0.6, 0, exp_i((t - 0.133) / 1.834));
		if (ma <= 0.001) continue;
		cairo_save(cr);
		cairo_translate(cr, mx + w / 2, my + oy + h / 2); cairo_scale(cr, sc, sc); cairo_translate(cr, -(mx + w / 2), -(my + oy + h / 2));
		/* the gleams turn on the flag: the small one -21 deg at half size, the big one +21 deg (mirrored for the reflection) */
		cairo_surface_t *g = img(mirror ? "StartMenu.Launch.Gleam.Mirror" : "StartMenu.Launch.Gleam");
		double sga = t < 0.433 ? 0.8 * scurve(t / 0.433) : lerp(0.8, 0, scurve((t - 0.433) / 1.267)), bga2 = t < 0.433 ? 0.8 * scurve(t / 0.433) : lerp(0.8, 0, clamp01((t - 0.433) / 0.7));
		double rot = clamp01(t / 1.133) * 21 * M_PI / 180;
		for (int big = 0; big < 2; big++) {
			double a = big ? bga2 : sga; if (a <= 0.001) continue;
			cairo_save(cr); cairo_translate(cr, sk_cx, sk_cy + oy); cairo_rotate(cr, (big ? rot : -rot) * (mirror ? -1 : 1)); if (!big) cairo_scale(cr, 0.5, 0.5);
			cairo_set_source_surface(cr, g, -iw(g) / 2.0, -ih(g) / 2.0); cairo_paint_with_alpha(cr, a * ma); cairo_restore(cr);
		}
		cairo_surface_t *s1 = img(mirror ? "StartMenu.Launch.Skittle.Mirror" : "StartMenu.Launch.Skittle");
		draw_img(cr, s1, mx, my + oy, iw(s1), ih(s1), a_sk * ma);
		double x = mx + iw(sk) + 16;
		cairo_surface_t *t1 = img(mirror ? "StartMenu.Launch.Text.Windows.Mirror" : "StartMenu.Launch.Text.Windows");
		draw_img(cr, t1, x, my + oy + (h - ih(t1)) / 2, iw(t1), ih(t1), a_ms * ma); x += iw(tw_) + 6;
		cairo_surface_t *t2 = img(mirror ? "StartMenu.Launch.Text.Media.Mirror" : "StartMenu.Launch.Text.Media");
		draw_img(cr, t2, x, my + oy + (h - ih(t2)) / 2, iw(t2), ih(t2), a_md * ma); x += iw(tm) + 6;
		cairo_surface_t *t3 = img(mirror ? "StartMenu.Launch.Text.Center.Mirror" : "StartMenu.Launch.Text.Center");
		draw_img(cr, t3, x, my + oy + (h - ih(t3)) / 2, iw(t3), ih(t3), a_ct * ma);
		cairo_restore(cr);
	}
	/* the flare above and right of the row: 2 -> 2.32 about its centre, up to 20 % */
	double fa = t < 0.433 ? 0.2 * sqrt(clamp01(t / 0.433)) : lerp(0.2, 0, exp_i((t - 0.433) / 0.7));
	if (fa > 0.001) { cairo_surface_t *fl = img("StartMenu.Launch.Flare"); double fs = lerp(2.0, 2.32, clamp01(t / 1.133));
		double fx = mx + 120 + iw(fl) / 2.0, fy = my - 100 + ih(fl) / 2.0;
		cairo_save(cr); cairo_translate(cr, fx, fy); cairo_scale(cr, fs, fs); cairo_set_source_surface(cr, fl, -iw(fl) / 2.0, -ih(fl) / 2.0); cairo_paint_with_alpha(cr, fa); cairo_restore(cr); }
	#undef FADE
}

/* ---------- pages ---------- */
static struct page *stack[32]; static int n_stack;
struct page *page_new(const struct page_ops *ops, void *d, const char *title) {
	struct page *p = calloc(1, sizeof *p); p->ops = ops; p->d = d; if (title) snprintf(p->title, sizeof p->title, "%s", title); return p;
}
static void page_free(struct page *p) { if (p->ops->free) p->ops->free(p); free(p); }
static void start_return(void) { launching = false; launch_t0 = now_s(); }
void page_push(struct page *p) { if (n_stack >= 32) { page_free(p); return; } p->t0 = now_s(); stack[n_stack++] = p; hover_id = press_id = 0; dirty = true; }
void page_pop(void) {
	if (!n_stack) return;
	page_free(stack[--n_stack]); hover_id = press_id = 0;
	if (!n_stack) start_return(); else if (stack[n_stack - 1]->ops->shown) stack[n_stack - 1]->ops->shown(stack[n_stack - 1], now_s());
}
void page_replace(struct page *p) { if (n_stack) page_free(stack[--n_stack]); page_push(p); }
void page_home(void) { if (!n_stack) return; while (n_stack) page_free(stack[--n_stack]); start_return(); }
struct page *page_top(void) { return n_stack ? stack[n_stack - 1] : NULL; }
int page_depth(void) { return n_stack; }
bool page_alive(struct page *p) { for (int i = 0; i < n_stack; i++) if (stack[i] == p) return true; return false; }
void request_redraw(void) { dirty = true; }
bool media_only;
static void draw_pages(cairo_t *cr, double now) {
	int from = n_stack - 1;
	while (from > 0 && stack[from]->overlay) from--;
	if (from == 0 && stack[0]->overlay) { int keep = n_hits; void draw_start(cairo_t *, double); draw_start(cr, now); n_hits = keep; }   /* a dialog over the Start page */
	struct page *tp = stack[n_stack - 1];
	for (int i = from; i < n_stack; i++) {
		struct page *p = stack[i];
		if (i < n_stack - 1) {                                 /* pages under an overlay take no clicks */
			int keep = n_hits;
			if (tp->push_back) {                               /* Start.Popup.Show: back to 0.95, half opacity, in 0.3 s */
				double u = scurve(seg(now, tp->t0, 0.3)), sc = lerp(1, 0.95, u);
				cairo_push_group(cr); cairo_translate(cr, DW / 2, 384); cairo_scale(cr, sc, sc); cairo_translate(cr, -DW / 2, -384);
				p->ops->draw(cr, p, now); cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, lerp(1, 0.5, u));
			} else p->ops->draw(cr, p, now);
			n_hits = keep; continue;
		}
		double a = seg(now, p->t0, 0.25);                     /* a page arrives in 0.25 s */
		if (a < 1 && !p->media && !p->overlay) { cairo_push_group(cr); p->ops->draw(cr, p, now); cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, a); }
		else p->ops->draw(cr, p, now);
	}
}

/* ---------- actions ---------- */
static void win_toggle_fullscreen(void);
static bool fs_on;
static void media_only_toggle(void) {
	media_only = !media_only;
	if (media_only && !fs_on) win_toggle_fullscreen();
}
static void win_minimize(void); static void win_toggle_fullscreen(void);
void run_cmd(const char *cmd) {
	pid_t pid = fork();
	if (pid == 0) { if (fork() == 0) { setsid(); execl("/bin/sh", "sh", "-c", cmd, (char *)NULL); _exit(127); } _exit(0); }
	if (pid > 0) waitpid(pid, NULL, 0);
}
static void pm_show(double now) { pm_open = true; pm_t0 = now; pm_focus = 0; pm_item_t0 = now; }
static void pm_hide(double now) { if (!pm_open) return; pm_open = false; pm_close_t0 = now; }
static void pm_run(int i, double now) {
	sound("select_a"); pm_hide(now);
	if (!pm_items[i].cmd) { running = false; return; }       /* Close */
	run_cmd(pm_items[i].cmd);
}
static void pm_move(int d, double now) { pm_focus = (pm_focus + d + PM_N) % PM_N; pm_item_t0 = now; sound("focus_a"); }
static bool can_go_back(void) { return pm_open || n_stack > 0; }
static void go_back(double now) { if (pm_open) { pm_hide(now); sound("select_a"); } else if (n_stack) { sound("select_a"); page_pop(); } }
static void go_home(double now) { pm_hide(now); page_home(); }
/* the system volume, as the taskbar's mixer does it (PipeWire's wpctl, else PulseAudio's pactl) */
static void volume(int what) {
	if (what == 0) { muted = !muted; run_cmd("wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle || pactl set-sink-mute @DEFAULT_SINK@ toggle"); }
	else if (what > 0) run_cmd("wpctl set-volume -l 1 @DEFAULT_AUDIO_SINK@ 2%+ || pactl set-sink-volume @DEFAULT_SINK@ +2%");
	else run_cmd("wpctl set-volume @DEFAULT_AUDIO_SINK@ 2%- || pactl set-sink-volume @DEFAULT_SINK@ -2%");
}
static void link_move(int d, double now);
static void chrome_click(int id, double now) {
	switch (id) {
	case H_BACK: go_back(now); break;
	case H_HOME: sound("select_a"); go_home(now); break;
	case H_MIN: if (!media_only) win_minimize(); break;
	case H_WIN: win_toggle_fullscreen(); break;
	case H_EXIT: if (!media_only) running = false; break;
	case H_MUTE: volume(0); break;
	case H_VOLDN: volume(-1); break;
	case H_VOLUP: volume(1); break;
	case H_PLAY: transport(T_PLAYPAUSE); break;
	case H_REC: transport(T_REC); break;
	case H_STOP: transport(T_STOP); break;
	case H_PREV: transport(T_PREV); break;
	case H_NEXT: transport(T_NEXT); break;
	case H_REW: transport(T_REW); break;
	case H_FF: transport(T_FF); break;
	case H_CHUP: transport(T_CHUP); break;
	case H_CHDN: transport(T_CHDN); break;
	case H_CHEV_L: link_move(-1, now); break;
	case H_CHEV_R: link_move(1, now); break;
	default: if (id >= H_PM0 && id < H_PM0 + PM_N) pm_run(id - H_PM0, now); break;
	}
}
void open_burn(void);
static void media_only_toggle(void);
static void activate(const struct link *l) {
	double now = now_s();
	sound("select_a");
	cfg_set("last_category", CAT(sel_cat)->title); cfg_save();
	switch (l->act) {
	case A_SHUTDOWN: pm_show(now); break;
	case A_PICTURES: open_pictures(); break;
	case A_PICS_PLAYALL: play_all_pictures(); break;
	case A_VIDEOS: open_videos(); break;
	case A_MUSIC: open_music(); break;
	case A_MUSIC_PLAYALL: play_all_music(); break;
	case A_RADIO: open_radio(); break;
	case A_MUSIC_SEARCH: open_music_search(); break;
	case A_RECORDEDTV: open_recorded_tv(); break;
	case A_LIVETV: open_live_tv(); break;
	case A_PLAYDVD: play_dvd(); break;
	case A_SETTINGS: open_settings(); break;
	case A_BURN: open_burn(); break;
	case A_MEDIAONLY: media_only_toggle(); break;
	case A_NOWPLAYING: open_now_playing(); break;
	case A_QUEUE: open_queue(); break;
	case A_JELLYFIN: open_jellyfin(); break;
	case A_GAMES: open_games(); break;
	default: break;
	}
}

/* ---------- navigation ---------- */
static void cat_move(int d, double now) {
	int slot_old = mod(sel_cat, 64);
	focus_on[slot_old] = false; focus_t0[slot_old] = now;
	prev_cat = sel_cat; sel_cat += d; nav_dir = d < 0 ? -1 : 1; cat_t0 = now;
	int slot = mod(sel_cat, 64); focus_on[slot] = true; focus_t0[slot] = now;
	prev_link = CAT(sel_cat)->focus; link_t0 = -10;
	sound("focus_a"); dirty = true;
}
static void link_move(int d, double now) {
	struct category *c = CAT(sel_cat);
	int nf = c->focus + d; if (nf < 0 || nf >= c->n) return;
	prev_link = c->focus; c->focus = nf; link_t0 = now; sound("focus_a"); dirty = true;
}

/* ---------- Wayland ---------- */
static struct wl_display *dpy; static struct wl_compositor *comp; static struct wl_shm *shm; static struct xdg_wm_base *wmbase; static struct wl_seat *seat;
static struct wl_pointer *pointer; static struct wl_keyboard *keyboard; static struct wl_surface *surf; static struct xdg_surface *xsurf; static struct xdg_toplevel *top;
static bool configured, frame_pending;
static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static double px = -1, py = -1;

static void win_minimize(void) { if (top) xdg_toplevel_set_minimized(top); }
static void win_toggle_fullscreen(void) { if (!top) return; fs_on = !fs_on; if (fs_on) xdg_toplevel_set_fullscreen(top, NULL); else xdg_toplevel_unset_fullscreen(top); }

struct buf { struct wl_buffer *wb; void *data; size_t size; int w, h; bool busy; };
static struct buf bufs[2];
static void buf_release(void *d, struct wl_buffer *b) { (void)b; ((struct buf *)d)->busy = false; }
static const struct wl_buffer_listener buf_listener = { buf_release };
static struct buf *get_buf(void) {
	for (int i = 0; i < 2; i++) {
		struct buf *b = &bufs[i];
		if (b->busy) continue;
		if (b->wb && (b->w != W || b->h != H)) { wl_buffer_destroy(b->wb); munmap(b->data, b->size); b->wb = NULL; }
		if (!b->wb) {
			int stride = W * 4; b->size = (size_t)stride * H; int fd = memfd_create("wayhorn-mediacenter", MFD_CLOEXEC);
			if (fd < 0 || ftruncate(fd, b->size) < 0) { if (fd >= 0) close(fd); return NULL; }
			b->data = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
			struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, b->size);
			b->wb = wl_shm_pool_create_buffer(pool, 0, W, H, stride, WL_SHM_FORMAT_XRGB8888); wl_shm_pool_destroy(pool); close(fd);
			wl_buffer_add_listener(b->wb, &buf_listener, b); b->w = W; b->h = H;
		}
		return b;
	}
	return NULL;
}
static void frame_done(void *d, struct wl_callback *cb, uint32_t t) { (void)d; (void)t; wl_callback_destroy(cb); frame_pending = false; }
static const struct wl_callback_listener frame_listener = { frame_done };

static double bg_ms, st_ms, ch_ms;
static void draw(cairo_t *cr) {
	double now = now_s();
	fit();
	struct page *tp = page_top();
	if (tp && tp->media && !pm_open) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr); }
	else { double b0 = now_s(); draw_background(cr, now); bg_ms += (now_s() - b0) * 1000; }
	cairo_save(cr); cairo_translate(cr, 0, OY); cairo_scale(cr, S, S);
	cats_update();
	double bs, ba = pm_back(now, &bs);
	n_hits = 0;
	struct page *top_p = page_top();
	if (ba < 0.999) {
		cairo_push_group(cr);
		cairo_translate(cr, DW / 2, 384); cairo_scale(cr, bs, bs); cairo_translate(cr, -DW / 2, -384);
		if (n_stack) draw_pages(cr, now); else draw_start(cr, now);
		cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, ba);
		n_hits = 0;
	} else if (n_stack) {
		double s0 = now_s(); draw_pages(cr, now); st_ms += (now_s() - s0) * 1000;
		if (!top_p->media) draw_now_playing_inset(cr, now);
	} else {
		double s0 = now_s(); draw_start(cr, now); st_ms += (now_s() - s0) * 1000;
		n_hits = 0;
		if (!pm_open) draw_chevrons(cr, now, MENU_Y + MENU_H / 2 - SEL_H / 2);
	}
	/* the chrome goes over everything: its hits last, so they win */
	{ double c0 = now_s(); if (!top_p || !top_p->no_chrome) draw_chrome(cr, now); ch_ms += (now_s() - c0) * 1000; }
	draw_power_menu(cr, now);
	cairo_restore(cr);
	cairo_save(cr); cairo_translate(cr, 0, OY); cairo_scale(cr, S, S); draw_launch(cr, now); cairo_restore(cr);
}
/* tests: with WAYHORN_MC_SNAP=file.png, SIGUSR1 saves the next frame there */
static volatile sig_atomic_t snap_req;
static void on_usr1(int sig) { (void)sig; snap_req = 1; }
static void redraw(void) {
	if (!configured || frame_pending) return;
	static double last_draw, last_act; double nw = now_s(); struct page *pg = page_top();
	if (dirty) last_act = nw;
	/* a film: when it has a new picture; 7 s after the last key its controls have faded, then nothing else moves */
	if (video_page(pg)) { if (!dirty && !video_fresh && nw - last_act > 7 && nw - mouse_t > CHROME_IDLE + 1 && !pm_open && nw - last_draw < 0.25) return; }
	else if (!dirty && nw - last_act > 3 && nw - launch_t0 > 20 && nw - mouse_t > CHROME_IDLE + 1 && !(pg && pg->media) && nw - last_draw < (pg || play_active() || cfg_int("animated_background", 1) ? 1 / BG_FPS - 0.004 : 0.5)) return;   /* a still background: only the clock can change */
	last_draw = nw; video_fresh = false;
	struct buf *b = get_buf(); if (!b) return;
	cairo_surface_t *cs = cairo_image_surface_create_for_data(b->data, CAIRO_FORMAT_RGB24, W, H, W * 4);
	double t0 = now_s();
	bg_target = b->data; bg_stride = W * 4; main_cs = cs;
	cairo_t *cr = cairo_create(cs); draw(cr); cairo_destroy(cr); cairo_surface_flush(cs);
	bg_target = NULL; main_cs = NULL;
	if (getenv("WAYHORN_MC_FPS")) {                                  /* tests: how long a frame takes to draw */
		static double acc, last; static int n; acc += now_s() - t0; n++;
		if (now_s() - last > 2) { fprintf(stderr, "frame %dx%d: %.1f ms avg over %d (background %.1f start %.1f chrome %.1f)\n", W, H, acc / n * 1000, n, bg_ms / n, st_ms / n, ch_ms / n); acc = 0; bg_ms = st_ms = ch_ms = 0; n = 0; last = now_s(); }
	}
	if (snap_req && getenv("WAYHORN_MC_SNAP")) { snap_req = 0; cairo_surface_write_to_png(cs, getenv("WAYHORN_MC_SNAP")); }
	cairo_surface_destroy(cs);
	struct wl_callback *cb = wl_surface_frame(surf); wl_callback_add_listener(cb, &frame_listener, NULL); frame_pending = true;
	wl_surface_attach(surf, b->wb, 0, 0); wl_surface_damage_buffer(surf, 0, 0, W, H); wl_surface_commit(surf); b->busy = true;
	dirty = false;
}

/* hit testing in design units: the visible category labels and the strip's links */
static int hit_cat(double x, double y) {
	cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1); cairo_t *cr = cairo_create(tmp);
	double th = cat_th(cr); int r = INT32_MIN;
	for (int k = sel_cat - 4; k <= sel_cat + 4 && r == INT32_MIN; k++) {
		if (k == sel_cat) continue;
		double t = item_top(cr, k, sel_cat); int tw, h; text_size(cr, F_SEMI, CAT_PT, CAT(k)->title, &tw, &h);
		if (t < MENU_Y - 20 || t > MENU_Y + MENU_H) continue;
		if (x >= MENU_X && x <= MENU_X + CAT_INDENT + tw && y >= t && y <= t + th - 6) r = k;
	}
	cairo_destroy(cr); cairo_surface_destroy(tmp); return r;
}
static int hit_link(double x, double y) {
	double strip_top = MENU_Y + MENU_H / 2 - SEL_H / 2;
	if (y < strip_top || y > strip_top + SEL_H) return -1;
	struct category *c = CAT(sel_cat);
	for (int j = 0; j < c->n; j++) { double lx = link_x(j, c->focus), w = j == c->focus ? SEL_W : LINK_W; if (x >= lx && x < lx + w) return j; }
	return -1;
}

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; px = py = -1; }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	double now = now_s(), dx = px / S, dy = (py - OY) / S;
	if (now - mouse_t >= CHROME_IDLE + 0.2) chrome_t0 = now;
	mouse_t = now;
	int h = hit_at(dx, dy);
	if (h != hover_id) { hover_id = h; if (h >= H_PM0 && h < H_PM0 + PM_N && h - H_PM0 != pm_focus) pm_move(h - H_PM0 - pm_focus, now); }
	if (pm_open) return;
	if (n_stack) { struct page *tp = page_top(); if (tp->ops->motion) tp->ops->motion(tp, h >= HIT_PAGE ? h : 0, dx, dy, now); return; }
	if (h) return;
	int j = hit_link(dx, dy); struct category *c = CAT(sel_cat);
	if (j >= 0 && j != c->focus) link_move(j - c->focus, now);
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button == BTN_SIDE && state == WL_POINTER_BUTTON_STATE_PRESSED) { go_back(now_s()); return; }   /* the mouse's back button */
	if (button == BTN_RIGHT && state == WL_POINTER_BUTTON_STATE_RELEASED && n_stack && !pm_open) {   /* the context menu */
		struct page *tp = page_top(); int h = hit_at(px / S, (py - OY) / S);
		if (tp->ops->context) tp->ops->context(tp, h >= HIT_PAGE ? h : 0, now_s());
		return;
	}
	if (button != BTN_LEFT) return;
	double x = px / S, y = (py - OY) / S, now = now_s();
	int h = hit_at(x, y);
	if (state == WL_POINTER_BUTTON_STATE_PRESSED && h) { press_id = h; return; }
	if (state == WL_POINTER_BUTTON_STATE_RELEASED && press_id) {
		int id = press_id; press_id = 0;
		if (id != h) return;
		if (id == HIT_PAGE + 990) { sound("select_a"); open_now_playing(); }     /* the now playing inset */
		else if (id >= HIT_PAGE && n_stack) { struct page *tp = page_top(); if (tp->ops->click) tp->ops->click(tp, id, x, y, now); }
		else chrome_click(id, now);
		return;
	}
	if (pm_open) { if (state == WL_POINTER_BUTTON_STATE_PRESSED) pm_hide(now); return; }   /* a click outside closes the menu */
	if (n_stack) { struct page *tp = page_top(); if (state == WL_POINTER_BUTTON_STATE_RELEASED && tp->ops->click) tp->ops->click(tp, 0, x, y, now); return; }
	if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
		int j = hit_link(x, y); if (j >= 0) { press_t0 = now; dirty = true; return; }
		int k = hit_cat(x, y); if (k != INT32_MIN) { sound("miniselect_a"); cat_move(k - sel_cat, now); }
	} else if (press_t0 > release_t0) {
		release_t0 = now; int j = hit_link(x, y); struct category *c = CAT(sel_cat);
		if (j >= 0 && j == c->focus) activate(&c->links[j]);
	}
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v) {
	(void)d; (void)p; (void)t; static double acc;
	if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL || pm_open) return;
	acc += wl_fixed_to_double(v); if (fabs(acc) < 10) return;
	int dir = acc > 0 ? 1 : -1; acc = 0; dirty = true;
	if (n_stack) { struct page *tp = page_top(); if (tp->ops->wheel) tp->ops->wheel(tp, dir, now_s()); return; }
	cat_move(dir, now_s());
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis, ptr_frame, ptr_axis_source, ptr_axis_stop, ptr_axis_discrete, NULL, NULL, NULL };

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) { if (xkb_st) xkb_state_unref(xkb_st); if (xkb_map) xkb_keymap_unref(xkb_map); xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS); xkb_st = xkb_map ? xkb_state_new(xkb_map) : NULL; munmap(map, size); } }
	close(fd);
}
static bool kb_focus;
bool focused_now(void) { return kb_focus; }
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)sf; (void)keys; kb_focus = true; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; kb_focus = false; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp); }
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; (void)r; (void)del; }
static bool alt_down(void) { return xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0; }
static void key_press(xkb_keysym_t sym) {
	double now = now_s();
	if (sym == XKB_KEY_XF86Back) sym = XKB_KEY_Escape;             /* a remote's or pad's Back is Esc everywhere (menus, dialogs, prompts) */
	if ((sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) && alt_down()) { win_toggle_fullscreen(); return; }   /* Alt+Enter, as Media Center */
	switch (sym) {                                           /* media keys work everywhere */
	case XKB_KEY_XF86AudioPlay: case XKB_KEY_XF86AudioPause: transport(T_PLAYPAUSE); return;
	case XKB_KEY_XF86AudioStop: transport(T_STOP); return;
	case XKB_KEY_XF86AudioNext: transport(T_NEXT); return;
	case XKB_KEY_XF86AudioPrev: transport(T_PREV); return;
	case XKB_KEY_XF86AudioMute: volume(0); return;
	case XKB_KEY_XF86AudioRaiseVolume: volume(1); return;
	case XKB_KEY_XF86AudioLowerVolume: volume(-1); return;
	case XKB_KEY_XF86HomePage: go_home(now); return;
	case XKB_KEY_XF86AudioRewind: transport(T_REW); return;
	case XKB_KEY_XF86AudioForward: transport(T_FF); return;
	case XKB_KEY_XF86AudioRecord: transport(T_REC); return;
	default: break;
	}
	if (xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0 && !pm_open) {
		bool sh = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
		switch (sym) {                                       /* Media Center's keyboard shortcuts (the remote's buttons) */
		case XKB_KEY_g: case XKB_KEY_G: remote_act(R_GUIDE); return;
		case XKB_KEY_t: case XKB_KEY_T: remote_act(R_LIVETV); return;
		case XKB_KEY_o: case XKB_KEY_O: remote_act(R_RECTV); return;
		case XKB_KEY_m: case XKB_KEY_M: remote_act(sh ? R_DVD : R_MUSIC); return;
		case XKB_KEY_i: case XKB_KEY_I: remote_act(R_PICTURES); return;
		case XKB_KEY_e: case XKB_KEY_E: remote_act(R_VIDEOS); return;
		case XKB_KEY_a: case XKB_KEY_A: remote_act(R_RADIO); return;
		case XKB_KEY_r: case XKB_KEY_R: remote_act(R_RECORD); return;
		case XKB_KEY_p: case XKB_KEY_P: transport(T_PLAYPAUSE); return;
		case XKB_KEY_s: case XKB_KEY_S: if (sh) { transport(T_STOP); return; } break;
		case XKB_KEY_f: case XKB_KEY_F: transport(sh ? T_FF : T_NEXT); return;
		case XKB_KEY_b: case XKB_KEY_B: transport(sh ? T_REW : T_PREV); return;
		default: break;
		}
	}
	if (!pm_open && n_stack && (sym == XKB_KEY_Menu || ((sym == XKB_KEY_d || sym == XKB_KEY_D) && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0))) {
		struct page *tp = page_top(); if (tp->ops->context) tp->ops->context(tp, 0, now); return;   /* Ctrl+D: More Info, as Media Center */
	}
	if (!pm_open && n_stack) { struct page *tp = page_top(); if (tp->ops->key && tp->ops->key(tp, sym, true, now)) return; }
	if (sym == XKB_KEY_Escape || sym == XKB_KEY_BackSpace || sym == XKB_KEY_XF86Back) { go_back(now); return; }
	if (n_stack && !pm_open) return;
	if (pm_open) {
		if (sym == XKB_KEY_Left) pm_move(-1, now);
		else if (sym == XKB_KEY_Right || sym == XKB_KEY_Tab) pm_move(1, now);
		else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space) press_id = H_PM0 + pm_focus;
		return;
	}
	switch (sym) {
	case XKB_KEY_Up: cat_move(-1, now); break;
	case XKB_KEY_Down: cat_move(1, now); break;
	case XKB_KEY_Page_Up: cat_move(-3, now); break;
	case XKB_KEY_Page_Down: cat_move(3, now); break;
	case XKB_KEY_Left: link_move(-1, now); break;
	case XKB_KEY_Right: link_move(1, now); break;
	case XKB_KEY_Return: case XKB_KEY_KP_Enter: case XKB_KEY_space: press_t0 = now; dirty = true; break;
	default: break;
	}
}
static void key_release(xkb_keysym_t sym) {
	if (sym == XKB_KEY_XF86Back) sym = XKB_KEY_Escape;
	if (!pm_open && n_stack) { struct page *tp = page_top(); if (tp->ops->key) tp->ops->key(tp, sym, false, now_s()); return; }
	if (pm_open) { if ((sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space) && press_id == H_PM0 + pm_focus) { press_id = 0; pm_run(pm_focus, now_s()); } return; }
	if ((sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space) && press_t0 > release_t0) {
		release_t0 = now_s(); struct category *c = CAT(sel_cat); activate(&c->links[c->focus]);
	}
}
/* gamepads and remotes (mcinput.c) */
void remote_key(unsigned sym, bool down) { if (down) key_press(sym); else key_release(sym); }
void remote_act(int act) {
	double now = now_s(); dirty = true;
	if (pm_open && act != R_HOME) return;
	switch (act) {
	case R_HOME: if (pm_open) pm_hide(now); if (n_stack) sound("select_a"); go_home(now); break;
	case R_MOREINFO: if (n_stack) { struct page *tp = page_top(); if (tp->ops->context) tp->ops->context(tp, 0, now); } break;
	case R_GUIDE: sound("select_a"); open_tv_guide(); break;
	case R_LIVETV: sound("select_a"); open_live_tv(); break;
	case R_RECTV: sound("select_a"); open_recorded_tv(); break;
	case R_DVD: sound("select_a"); play_dvd(); break;
	case R_MUSIC: sound("select_a"); open_music(); break;
	case R_PICTURES: sound("select_a"); open_pictures(); break;
	case R_VIDEOS: sound("select_a"); open_videos(); break;
	case R_RADIO: sound("select_a"); open_radio(); break;
	case R_RECORD: transport(T_REC); break;
	default: break;
	}
	dirty = true;
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time; if (!xkb_st) return;
	dirty = true;
	if (remote_code(key, state == WL_KEYBOARD_KEY_STATE_PRESSED)) return;   /* a remote control's own buttons (KEY_OK, KEY_EPG...) */
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	if (state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		struct page *tp = page_top(); char u[8];
		if (tp && tp->ops->text && !pm_open && !alt_down() && xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u) > 0 && (unsigned char)u[0] >= 32 && u[0] != 127) { tp->ops->text(tp, u, now_s()); return; }
		key_press(sym);
	} else key_release(sym);
}
static const struct wl_keyboard_listener kb_listener = { kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat };
static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !pointer) { pointer = wl_seat_get_pointer(s); wl_pointer_add_listener(pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) { keyboard = wl_seat_get_keyboard(s); wl_keyboard_add_listener(keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };
static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); configured = true; dirty = true; }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st) { (void)d; (void)t; (void)st; if (w > 0) W = w; if (h > 0) H = h; }
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; running = false; }
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };
static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) wmbase = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) { seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(seat, &seat_listener, NULL); }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

/* a crash leaves its backtrace in ~/.cache/wayhorn/mediacenter/crash-<time>.txt (resolve with addr2line -e) */
static char crash_dir[1024];
static void on_crash(int sig) {
	char p[1200]; snprintf(p, sizeof p, "%s/crash-%ld.txt", crash_dir, (long)time(NULL));
	int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		char h[80]; int n = snprintf(h, sizeof h, "wayhorn-mediacenter: signal %d\n", sig); if (write(fd, h, n) < 0) {}
		void *bt[64]; int k = backtrace(bt, 64); backtrace_symbols_fd(bt, k, fd); close(fd);
	}
	signal(sig, SIG_DFL); raise(sig);
}
int main(int argc, char **argv) {
	{ const char *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME"); if (x && *x) snprintf(crash_dir, sizeof crash_dir, "%s/wayhorn/mediacenter", x); else snprintf(crash_dir, sizeof crash_dir, "%s/.cache/wayhorn/mediacenter", h ? h : "/tmp");
	  char t[1100]; snprintf(t, sizeof t, "%s", crash_dir); for (char *q = t + 1; *q; q++) if (*q == '/') { *q = 0; mkdir(t, 0755); *q = '/'; } mkdir(t, 0755);
	  signal(SIGSEGV, on_crash); signal(SIGABRT, on_crash); signal(SIGBUS, on_crash); signal(SIGFPE, on_crash); signal(SIGILL, on_crash); }
	bool windowed = false;
	for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--window") && i + 1 < argc) { if (sscanf(argv[++i], "%dx%d", &W, &H) == 2) windowed = true; }
	signal(SIGPIPE, SIG_IGN); signal(SIGUSR1, on_usr1);
	ui_init(); assets_init(); xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	dpy = wl_display_connect(NULL); if (!dpy) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(dpy); wl_registry_add_listener(reg, &reg_listener, NULL); wl_display_roundtrip(dpy);
	if (!comp || !shm || !wmbase) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(wmbase, &wm_listener, NULL);

	for (int i = 0; i < NCATS; i++) cats[i].focus = cats[i].default_focus;
	cats_update();
	sel_cat = prev_cat = 2;                                      /* TV + Movies, as Media Center starts the first time */
	{ const char *lc = cfg_get("last_category", NULL); if (lc) for (int i = 0; i < NCAT; i++) if (!strcmp(CAT(i)->title, lc)) sel_cat = prev_cat = i; }
	focus_on[mod(sel_cat, 64)] = true; focus_t0[mod(sel_cat, 64)] = -10;
	prev_link = CAT(sel_cat)->focus;
	make_name_pictures();
	lib_init(); play_init(); input_init(); games_init();
	launch_t0 = bg_t0 = now_s();
	if (launching) sound("intro_a");

	surf = wl_compositor_create_surface(comp); xsurf = xdg_wm_base_get_xdg_surface(wmbase, surf); xdg_surface_add_listener(xsurf, &xs_listener, NULL);
	top = xdg_surface_get_toplevel(xsurf); xdg_toplevel_add_listener(top, &top_listener, NULL);
	xdg_toplevel_set_title(top, "Wayhorn Media Center"); xdg_toplevel_set_app_id(top, "wayhorn-mediacenter");
	if (!windowed && cfg_int("start_fullscreen", 1)) { xdg_toplevel_set_fullscreen(top, NULL); fs_on = true; } else xdg_toplevel_set_min_size(top, 640, 480);
	if (!cfg_int("start_animation", 1)) launching = false;
	wl_surface_commit(surf);
	while (running) {
		wl_display_flush(dpy);
		if (!wl_loop_prepare(dpy)) break;
		struct pollfd pf[2] = { { wl_display_get_fd(dpy), POLLIN, 0 }, { lib_fd(), POLLIN, 0 } };
		int wait = frame_pending ? 100 : video_running() && video_page(page_top()) ? 3 : 16;   /* a film's picture is shown as soon as it is ready */
		if (poll(pf, 2, wait) > 0 && (pf[0].revents & POLLIN)) { if (wl_display_read_events(dpy) < 0) break; } else wl_display_cancel_read(dpy);
		if (wl_display_dispatch_pending(dpy) < 0) break;
		if (pf[1].revents & POLLIN) lib_dispatch();
		play_tick(now_s()); jf_tick(); tv_tick(); games_tick(); input_tick(now_s());
		redraw();                                                /* the background never stops moving: a frame whenever the last one is shown */
	}
	return 0;
}
