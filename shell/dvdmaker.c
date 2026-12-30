/* wayhorn-dvdmaker: a Wayhorn DVD Maker clone (step 1: the welcome page, the "Add pictures and video" page, the File menu and the DVD Options
 * dialog). One Wayland window; the glass header and the grey footer follow the Vista Aero wizard layout, measured on a real Vista.
 * Art comes from tools/extract-dvdmaker-assets.sh (local-assets/wayhorn/dvd). Menu styles, the burn itself and the slide show settings come later. */
#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include "keyrep.h"
#include <xkbcommon/xkbcommon.h>

#include "dvdbuild.h"
#include "dvdstyle.h"
#include "ui.h"
#include "tbprogress.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#define CW 733                /* client size: the banner is 733 px wide (the wizard's default) */
#define CH 542
#define BAN_Y 47              /* the black banner */
#define BAN_H 54
#define TB_Y 103              /* the toolbar row */
#define LIST_Y 134            /* top border of the list */
#define LIST_B 472            /* bottom border of the list */
#define FOOT_Y 502            /* the grey button strip */
#define SLIDE_SECS 7                 /* the default picture length */
#define CAPACITY_MIN 150

static const char *F, *FB;
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static const char *home(void) { const char *h = getenv("HOME"); return h ? h : "."; }
static void mkdir_p(const char *path) {
	char t[1024]; snprintf(t, sizeof t, "%s", path);
	for (char *p = t + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(t, 0755); *p = '/'; }
	mkdir(t, 0755);
}
static void col(cairo_t *cr, int r, int g, int b, double a) { cairo_set_source_rgba(cr, r / 255., g / 255., b / 255., a); }
static void rect(cairo_t *cr, double x, double y, double w, double h, int r, int g, int b) { col(cr, r, g, b, 1); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); }
static void rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_path(cr); cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 1.5 * M_PI); cairo_close_path(cr);
}
static int text(cairo_t *cr, const char *t, double x, double y, double w, int al, int r, int g, int b) { return ui_text(cr, F, t ? t : "", x, y, w, al, r / 255., g / 255., b / 255., 1, false); }
static double text_wrap(cairo_t *cr, const char *t, double x, double y, double w, double lh, int r, int g, int b) {      /* word-wrapped paragraph; returns the bottom y */
	char *s = strdup(t), *line = calloc(strlen(t) + 2, 1); char *save = NULL; line[0] = 0;
	for (char *wd = strtok_r(s, " ", &save); wd; wd = strtok_r(NULL, " ", &save)) { char *tryl = g_strdup_printf("%s%s%s", line, line[0] ? " " : "", wd);
		if (line[0] && ui_text_width(F, tryl) > w) { text(cr, line, x, y, w + 20, 0, r, g, b); y += lh; strcpy(line, wd); } else strcpy(line, tryl); g_free(tryl); }
	if (line[0]) { text(cr, line, x, y, w + 20, 0, r, g, b); y += lh; } free(s); free(line); return y;
}
static bool inr(double x, double y, double rx, double ry, double rw, double rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }

/* ---------- art ---------- */
static cairo_surface_t *art(const char *name) {
	static struct { char key[48]; cairo_surface_t *s; } cache[64]; static int nc;
	for (int i = 0; i < nc; i++) if (!strcmp(cache[i].key, name)) return cache[i].s;
	char p[1000]; snprintf(p, sizeof p, "%s/%s.png", ui_assets_dir(), name);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; }
	if (nc < 64) { snprintf(cache[nc].key, sizeof cache[nc].key, "%s", name); cache[nc++].s = s; }
	return s;
}
static void blit(cairo_t *cr, cairo_surface_t *s, double x, double y) { if (!s) return; cairo_set_source_surface(cr, s, floor(x), floor(y)); cairo_paint(cr); }
static void blit_a(cairo_t *cr, cairo_surface_t *s, double x, double y, double a) { if (!s) return; cairo_set_source_surface(cr, s, floor(x), floor(y)); cairo_paint_with_alpha(cr, a); }
static cairo_surface_t *dvd(const char *n) { char b[64]; snprintf(b, sizeof b, "dvd/%s", n); return art(b); }
static cairo_surface_t *cell(cairo_surface_t *s, int n, int st, cairo_t *cr, double x, double y) {
	if (!s) return NULL; int w = cairo_image_surface_get_width(s) / n, h = cairo_image_surface_get_height(s);
	cairo_save(cr); cairo_rectangle(cr, floor(x), floor(y), w, h); cairo_clip(cr); cairo_set_source_surface(cr, s, floor(x) - st * w, floor(y)); cairo_paint(cr); cairo_restore(cr); return s;
}

/* ---------- state ---------- */
enum { PG_WELCOME, PG_ADD, PG_STYLE, PG_BURN, PG_MENUTEXT, PG_CUSTOM, PG_SLIDES, PG_PREVIEW };
struct item { cairo_surface_t *extra[2]; bool slideshow; char *path; char *name; int secs; cairo_surface_t *thumb; GPtrArray *pics; };
static int slide_len = SLIDE_SECS, slide_trans, slide_pan = 1, slide_match;      /* picture length, transition, pan and zoom, match music length */
static int page = PG_WELCOME;
static struct item **items; static int n_items, sel_row = -1;
static char title[100];
static bool welcome_skip = true;                        /* the "Don't show this page again" box on the welcome page (checked by default, like the real one) */
static bool skip_welcome;                               /* saved: pressing "Choose Photos and Videos" with the box checked hides the page from then on */
static struct { int playback, aspect, format; int speed; char temp[300]; } opt = { 0, 0, 0, 0, "" };   /* 0 menu / 4:3 / NTSC / Fastest */
static bool opt_open; static int opt_speed_open;
/* the menu styles: label, folder of art in the install, thumbnail file (local-assets/wayhorn/dvd/styles) */
static const struct { const char *label, *thumb; } styles[] = { { "Baby Boy", "babyblue" }, { "Baby Girl", "babypink" }, { "Bandwidth", "bandwidth" }, { "Color Cycle", "colorcycle" }, { "Full Screen", "full" }, { "Highlights", "highlight" },
	{ "Layers", "layers" }, { "Page Flip", "pagecurl" }, { "Performance", "performance" }, { "Photographs", "photograph" }, { "Push", "push" }, { "Reflections", "reflect" }, { "Rolling Hills", "rollinghills" },
	{ "Scrapbook", "scrapbook" }, { "Shatter", "shatter" }, { "Soft Focus", "softedges" }, { "Special Occasion", "specialoccasion" }, { "Travel", "travel" }, { "Video Wall", "videowall" }, { "Vintage", "vintage" } };
struct custom_style { char name[80], font[80], fg[500], bg[500], audio[500]; int base, bold, italic, col, btn; };
static struct custom_style cust[24]; static int n_custom;
#define N_BUILTIN 20
#define N_STYLES (N_BUILTIN + n_custom)
#define CARD_H 112
static int style_sel = 4;
static int style_base(void) { return style_sel < 20 ? style_sel : cust[style_sel - 20].base; }                                /* Full Screen is the default */
static double style_scroll; static bool style_combo_open, style_sbdrag; static double style_sb_off;
static int W = CW, H = CH;
static bool dirty = true, running = true;

static void cfg_path(char *out, size_t n) { const char *xc = getenv("XDG_CONFIG_HOME"); if (xc && *xc) snprintf(out, n, "%s/wayhorn/dvdmaker", xc); else snprintf(out, n, "%s/.config/wayhorn/dvdmaker", home()); }
static void cfg_defaults(void) {                       /* NTSC in the Americas and Japan, PAL elsewhere: like the real wizard, which follows the region */
	const char *l = getenv("LC_ALL"); if (!l || !*l) l = getenv("LC_MEASUREMENT"); if (!l || !*l) l = getenv("LANG"); opt.format = (l && (!strncmp(l, "en_US", 5) || !strncmp(l, "en_CA", 5) || !strncmp(l, "ja", 2) || !strncmp(l, "es_MX", 5) || !strncmp(l, "ko", 2))) ? 0 : 1;
}
static void cfg_load(void) {
	cfg_defaults();
	char p[900]; cfg_path(p, sizeof p); FILE *f = fopen(p, "r"); if (!f) return; char l[400];
	while (fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; char *e = strchr(l, '='); if (!e) continue; *e++ = 0;
		if (!strcmp(l, "welcome")) skip_welcome = atoi(e) != 0; else if (!strcmp(l, "playback")) opt.playback = atoi(e) % 3; else if (!strcmp(l, "aspect")) opt.aspect = atoi(e) ? 1 : 0;
		else if (!strcmp(l, "format")) opt.format = atoi(e) ? 1 : 0; else if (!strcmp(l, "speed")) opt.speed = atoi(e) % 5; else if (!strcmp(l, "temp")) snprintf(opt.temp, sizeof opt.temp, "%s", e); }
	fclose(f);
}
static void cfg_save(void) {
	char p[900], d[900]; cfg_path(p, sizeof p); snprintf(d, sizeof d, "%s", p); char *sl = strrchr(d, '/'); if (sl) { *sl = 0; mkdir_p(d); }
	FILE *f = fopen(p, "w"); if (!f) return;
	fprintf(f, "welcome=%d\nplayback=%d\naspect=%d\nformat=%d\nspeed=%d\ntemp=%s\n", skip_welcome, opt.playback, opt.aspect, opt.format, opt.speed, opt.temp); fclose(f);
}
static void default_title(void) { time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm); strftime(title, sizeof title, "%d/%m/%Y", &tm); }

/* ---------- items ---------- */
static int media_kind(const char *name) {
	static const char *img[] = { "jpg", "jpeg", "jpe", "png", "gif", "bmp", "tif", "tiff", "webp", NULL };
	static const char *vid[] = { "mp4", "m4v", "mov", "mkv", "webm", "avi", "wmv", "mpg", "mpeg", "3gp", "flv", "ogv", "mts", "m2ts", "vob", NULL };
	const char *d = strrchr(name, '.'); if (!d) return 0; d++;
	for (int i = 0; img[i]; i++) if (!strcasecmp(d, img[i])) return 1;
	for (int i = 0; vid[i]; i++) if (!strcasecmp(d, vid[i])) return 2;
	return 0;
}
static int total_secs(void) { int s = 0; for (int i = 0; i < n_items; i++) s += items[i]->secs; return s; }
static void fmt_dur(int s, char *o, size_t n) { snprintf(o, n, "%d.%02d.%02d", s / 3600, s / 60 % 60, s % 60); }
static void items_clear(void) { for (int i = 0; i < n_items; i++) { free(items[i]->path); free(items[i]->name); if (items[i]->thumb) cairo_surface_destroy(items[i]->thumb); if (items[i]->pics) g_ptr_array_free(items[i]->pics, TRUE); free(items[i]); } free(items); items = NULL; n_items = 0; sel_row = -1; }
static void items_add(struct item *it) { items = realloc(items, sizeof *items * (n_items + 1)); items[n_items++] = it; }
static int probe_secs(const char *path) {
	char *argv[] = { "ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", (char *)path, NULL }; char *out = NULL; int st = 0, r = 0;
	if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL) && st == 0 && out) { double d = g_ascii_strtod(out, NULL); if (d > 0) r = (int)(d + .5); }
	g_free(out); return r;
}
static cairo_surface_t *video_thumb(const char *path) {
	const char *xc = getenv("XDG_CACHE_HOME"); char d[900], f[1000]; if (xc && *xc) snprintf(d, sizeof d, "%s/wayhorn/dvdmaker", xc); else snprintf(d, sizeof d, "%s/.cache/wayhorn/dvdmaker", home()); mkdir_p(d);
	char *h = g_compute_checksum_for_string(G_CHECKSUM_SHA1, path, -1); snprintf(f, sizeof f, "%s/%s.png", d, h); g_free(h);
	if (access(f, R_OK) != 0) { char *argv[] = { "ffmpegthumbnailer", "-i", (char *)path, "-o", f, "-s", "160", NULL }; g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL); }
	cairo_surface_t *s = cairo_image_surface_create_from_png(f); if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; } return s;
}
static cairo_surface_t *picture_thumb(const char *path) {                       /* a PNG made by ffmpeg (applies no rotation; good enough for the menu background) */
	const char *xc = getenv("XDG_CACHE_HOME"); char d[900], f[1000]; if (xc && *xc) snprintf(d, sizeof d, "%s/wayhorn/dvdmaker", xc); else snprintf(d, sizeof d, "%s/.cache/wayhorn/dvdmaker", home()); mkdir_p(d);
	char *h = g_compute_checksum_for_string(G_CHECKSUM_SHA1, path, -1); snprintf(f, sizeof f, "%s/p%s.png", d, h); g_free(h);
	if (access(f, R_OK) != 0) { char *argv[] = { "ffmpeg", "-y", "-loglevel", "error", "-i", (char *)path, "-frames:v", "1", "-vf", "scale=-2:480", f, NULL }; g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL); }
	cairo_surface_t *s = cairo_image_surface_create_from_png(f); if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; } return s;
}
static void add_path(const char *p) {
	int k = media_kind(p); if (!k) return; const char *b = strrchr(p, '/'); b = b ? b + 1 : p;
	if (k == 1) {                                                              /* pictures join one slide show, as in Vista */
		struct item *ss = NULL; for (int i = 0; i < n_items; i++) if (items[i]->slideshow) ss = items[i];
		if (!ss) { ss = calloc(1, sizeof *ss); ss->slideshow = true; ss->pics = g_ptr_array_new_with_free_func(g_free); items_add(ss); }
		if (!ss->thumb) ss->thumb = picture_thumb(p); else if (!ss->extra[0]) ss->extra[0] = picture_thumb(p); else if (!ss->extra[1]) ss->extra[1] = picture_thumb(p);
		g_ptr_array_add(ss->pics, g_strdup(p)); ss->secs = ss->pics->len * slide_len; free(ss->name);
		char nm[80]; snprintf(nm, sizeof nm, ss->pics->len == 1 ? "Slide show (%u picture)" : "Slide show (%u pictures)", ss->pics->len); ss->name = strdup(nm); return; }
	struct item *it = calloc(1, sizeof *it); it->path = strdup(p); char *nm = strdup(b); char *d = strrchr(nm, '.'); if (d) *d = 0; it->name = nm; it->secs = probe_secs(p); it->thumb = video_thumb(p); items_add(it);
}

/* ---------- settings (menu text, menu style, slide show) ---------- */
static const int len_choices[6] = { 3, 5, 7, 10, 15, 30 };
static const char *trans_names[9] = { "Cross fade", "Cut", "Dissolve", "Flip", "Inset", "Page curl", "Pixelate", "Random", "Wipe" };
struct music { char *path; char *name; int secs; }; static struct music *music; static int n_music, music_sel = -1;
static char play_txt[80] = "Play", scenes_txt[80] = "Scenes", notes_txt[80] = "Notes", notes_body[1200];
static char font_name[80] = "Segoe UI"; static bool font_bold, font_italic; static int font_col = 1;      /* font_col indexes pal[]: 1 is the style's own gold */
static char custom_fg[500], custom_bg[500], custom_audio[500]; static int btn_style = 4;                 /* Rectangle, Glass */
static const char *btn_names[14] = { "Plain", "Circle", "Heart", "Postage", "Rectangle, Glass", "Rectangle - Widescreen", "Rectangle, Photographs", "Rectangle, Special Occasion", "Rectangle, Performance", "Rectangle, Baby Pink", "Scrapbook", "Rectangle, Highlights", "Cloud", "Rectangle, Travel" };
static const char *btn_files[14] = { "rectangle_plain", "circle_glass", "heart_glass", "rectangle_postage", "rectangle_glass", "rectangle_widescreen", "rectangle_photo", "rectangle_specialocc", "rectangle_performance", "rectangle_babypink", "rectangle_scrapbook", "rectangle_highlights", "cloud", "rectangle_travel" };
static const int pal[8][3] = { { 255, 255, 255 }, { 240, 220, 150 }, { 255, 200, 60 }, { 255, 120, 90 }, { 250, 120, 200 }, { 130, 190, 255 }, { 150, 230, 150 }, { 190, 190, 190 } };
/* a snapshot taken when a settings page opens, put back by "Don't Change" */
static struct { char play[80], scenes[80], notes[80], body[1200], font[80], title[100], fg[500], bg[500], audio[500]; bool bold, italic; int col, bstyle, len, trans, pan, match; int nmusic; struct music *mus; } snap;
static void snap_take(void) { snprintf(snap.play, sizeof snap.play, "%s", play_txt); snprintf(snap.scenes, sizeof snap.scenes, "%s", scenes_txt); snprintf(snap.notes, sizeof snap.notes, "%s", notes_txt); snprintf(snap.body, sizeof snap.body, "%s", notes_body); snprintf(snap.font, sizeof snap.font, "%s", font_name); snprintf(snap.title, sizeof snap.title, "%s", title);
	snprintf(snap.fg, sizeof snap.fg, "%s", custom_fg); snprintf(snap.bg, sizeof snap.bg, "%s", custom_bg); snprintf(snap.audio, sizeof snap.audio, "%s", custom_audio); snap.bold = font_bold; snap.italic = font_italic; snap.col = font_col; snap.bstyle = btn_style; snap.len = slide_len; snap.trans = slide_trans; snap.pan = slide_pan; snap.match = slide_match;
	snap.nmusic = n_music; snap.mus = calloc(n_music ? n_music : 1, sizeof *snap.mus); for (int i = 0; i < n_music; i++) { snap.mus[i] = music[i]; snap.mus[i].path = strdup(music[i].path); snap.mus[i].name = strdup(music[i].name); } }
static void snap_free(void) { for (int i = 0; i < snap.nmusic; i++) { free(snap.mus[i].path); free(snap.mus[i].name); } free(snap.mus); snap.mus = NULL; snap.nmusic = 0; }
/* ---------- the disc job ---------- */
static struct dvd_job job; static bool job_active; static uint64_t job_started;
static void job_free_titles(void) { for (int i = 0; i < job.ntitles; i++) { for (int k = 0; k < job.titles[i].nfiles; k++) free(job.titles[i].files[k]); free(job.titles[i].files); } free(job.titles); job.titles = NULL; job.ntitles = 0; }
static int effective_len(void);
static void job_prepare(void) {                           /* fills the job from the list and the options */
	job_free_titles(); job.titles = calloc(n_items ? n_items : 1, sizeof *job.titles);
	for (int i = 0; i < n_items; i++) { struct dvd_title *d = &job.titles[job.ntitles++]; struct item *it = items[i]; snprintf(d->name, sizeof d->name, "%s", it->name ? it->name : "");
		d->slideshow = it->slideshow; d->secs = it->secs;
		if (it->slideshow) { d->nfiles = it->pics->len; d->files = calloc(d->nfiles, sizeof *d->files); for (int k = 0; k < d->nfiles; k++) d->files[k] = strdup(it->pics->pdata[k]); }
		else { d->nfiles = 1; d->files = calloc(1, sizeof *d->files); d->files[0] = strdup(it->path); } }
	snprintf(job.label, sizeof job.label, "%s", title); job.ntsc = opt.format == 0; job.wide = opt.aspect == 1; job.playback = opt.playback; job.slide_secs = effective_len(); job.transition = slide_trans; job.panzoom = slide_pan;
	snprintf(job.play_txt, sizeof job.play_txt, "%s", play_txt); snprintf(job.scenes_txt, sizeof job.scenes_txt, "%s", scenes_txt); snprintf(job.notes_txt, sizeof job.notes_txt, "%s", notes_txt); snprintf(job.notes_body, sizeof job.notes_body, "%s", notes_body);
	job.style = style_base(); job.btn = btn_style; snprintf(job.bgvideo, sizeof job.bgvideo, "%s", access(custom_bg, R_OK) == 0 ? custom_bg : ""); snprintf(job.menu_audio, sizeof job.menu_audio, "%s", access(custom_audio, R_OK) == 0 ? custom_audio : ""); snprintf(job.font, sizeof job.font, "%s", font_name); job.bold = font_bold; job.italic = font_italic; for (int k = 0; k < 3; k++) job.fg[k] = pal[font_col][k];
	for (int i = 0; i < job.nmusic; i++) free(job.music[i]); free(job.music); job.nmusic = n_music; job.music = calloc(n_music ? n_music : 1, sizeof *job.music); for (int i = 0; i < n_music; i++) job.music[i] = strdup(music[i].path);
	const char *wd = opt.temp[0] ? opt.temp : getenv("XDG_CACHE_HOME"); char base[900]; if (wd && *wd && opt.temp[0]) snprintf(base, sizeof base, "%s", wd); else if (wd && *wd) snprintf(base, sizeof base, "%s/wayhorn/dvdmaker", wd); else snprintf(base, sizeof base, "%s/.cache/wayhorn/dvdmaker", home());
	snprintf(job.workdir, sizeof job.workdir, "%s/work-%d", base, (int)getpid());
	const char *vb = getenv("WAYHORN_BURN_DEV"); job.burn_dev[0] = 0; job.iso[0] = 0; job.speed = 0;
	if (vb && *vb) snprintf(job.iso, sizeof job.iso, "%s", vb);                       /* tests: write the image to this file */
	else { struct stat st; if (stat("/dev/sr0", &st) == 0 && S_ISBLK(st.st_mode) && access("/dev/sr0", W_OK) == 0) { snprintf(job.burn_dev, sizeof job.burn_dev, "/dev/sr0"); snprintf(job.iso, sizeof job.iso, "%s/disc.iso", job.workdir); }
		else { snprintf(job.iso, sizeof job.iso, "%s/%s.iso", g_get_user_special_dir(G_USER_DIRECTORY_VIDEOS) ? g_get_user_special_dir(G_USER_DIRECTORY_VIDEOS) : home(), title[0] ? title : "DVD"); for (char *c = strrchr(job.iso, '/') + 1; *c; c++) if (*c == '/') *c = '-'; } }
	static const int spd[5] = { 0, 8, 4, 2, 1 }; job.speed = spd[opt.speed % 5];
}
static void job_start(void) { job_prepare(); job_active = true; job_started = now_ms(); page = PG_BURN; dvd_job_start(&job); dirty = true; }

/* ---------- hit regions ---------- */
enum { H_NONE, H_FILE, H_ADD, H_REMOVE, H_UP, H_DOWN, H_BURNER, H_HELP, H_TITLE, H_OPTIONS, H_NEXT, H_CANCEL, H_BACK, H_CHECK, H_CHOOSE,
	H_TB2 = 20 /* +0..4: Preview, Menu text, Customize menu, Slide show, File */, H_STYCOMBO = 30, H_STYSB, H_BURN, H_CLOSE, H_OPT_RADIO = 40 /* +0..6 */, H_OPT_SPEED = 50, H_OPT_TEMP, H_OPT_BROWSE, H_OPT_LINK, H_OPT_OK, H_OPT_CANCEL, H_MENU = 100 /* +i */, H_STYLE = 200 /* +i */, H_X = 300 /* settings pages: see X_* */, H_XDD = 600 /* +row of the open dropdown */, H_XMUS = 700 /* +row */, H_XPAL = 800 /* +i */, H_ROW = 1000 };
enum { X_FONT = H_X, X_COLOR, X_BOLD, X_ITALIC, X_FTITLE, X_FPLAY, X_FSCENES, X_FNOTES, X_FBODY, X_FG, X_BG, X_AUDIO, X_BRFG, X_BRBG, X_BRAUDIO, X_BTNSTYLE, X_LEN, X_TRANS, X_ADDM, X_UP, X_DOWN, X_REM, X_PAN, X_MATCH, X_APPLY, X_REVERT, X_PREV, X_SAVE, X_PV, X_SN_OK = X_PV + 12, X_SN_CANCEL };
struct hit { double x, y, w, h; int id; };
static struct hit hits[600]; static int n_hits;
static void hit_add(double x, double y, double w, double h, int id) { if (n_hits < 600) hits[n_hits++] = (struct hit){ x, y, w, h, id }; }
static int hit_at(double x, double y) { for (int i = n_hits - 1; i >= 0; i--) if (inr(x, y, hits[i].x, hits[i].y, hits[i].w, hits[i].h)) return hits[i].id; return H_NONE; }
static double px, py; static int hover, pressed;
static bool title_focus;
static void slide_resecs(void);
static void snap_restore(void) { snprintf(play_txt, sizeof play_txt, "%s", snap.play); snprintf(scenes_txt, sizeof scenes_txt, "%s", snap.scenes); snprintf(notes_txt, sizeof notes_txt, "%s", snap.notes); snprintf(notes_body, sizeof notes_body, "%s", snap.body); snprintf(font_name, sizeof font_name, "%s", snap.font); snprintf(title, sizeof title, "%s", snap.title);
	snprintf(custom_fg, sizeof custom_fg, "%s", snap.fg); snprintf(custom_bg, sizeof custom_bg, "%s", snap.bg); snprintf(custom_audio, sizeof custom_audio, "%s", snap.audio); font_bold = snap.bold; font_italic = snap.italic; font_col = snap.col; btn_style = snap.bstyle; slide_len = snap.len; slide_trans = snap.trans; slide_pan = snap.pan; slide_match = snap.match;
	for (int i = 0; i < n_music; i++) { free(music[i].path); free(music[i].name); } free(music); music = snap.mus; n_music = snap.nmusic; snap.mus = NULL; snap.nmusic = 0; music_sel = -1; slide_resecs(); }
/* the one text field that has the keyboard (any page) */
static char *foc_buf; static size_t foc_cap; static bool foc_multi, foc_sel;
static void focus(char *buf, size_t cap, bool multi) { foc_buf = buf; foc_cap = cap; foc_multi = multi; foc_sel = buf && buf[0]; title_focus = false; }
/* a dropdown list that is open (fonts, picture length, transition, button style) */
static struct { bool open; int kind, n, sel, scroll; double x, y, w; const char **names; } dd;
static int strcasecmp_p(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }
static GPtrArray *font_list;
static void fonts_load(void) { if (font_list) return; font_list = g_ptr_array_new_with_free_func(g_free); char *out = NULL; char *argv[] = { "fc-list", ":", "family", NULL };
	if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, NULL, NULL) && out) { gchar **ls = g_strsplit(out, "\n", -1); for (int i = 0; ls[i]; i++) { char *c = strchr(ls[i], ','); if (c) *c = 0; g_strstrip(ls[i]); if (!ls[i][0]) continue; bool dup = false; for (guint k = 0; k < font_list->len; k++) if (!strcmp(font_list->pdata[k], ls[i])) { dup = true; break; } if (!dup) g_ptr_array_add(font_list, g_strdup(ls[i])); } g_strfreev(ls); }
	g_free(out); if (!font_list->len) g_ptr_array_add(font_list, g_strdup("Segoe UI")); g_ptr_array_sort(font_list, (GCompareFunc)strcasecmp_p); }

/* ---------- popup menu (File) ---------- */
struct pmi { char label[64]; int id; bool en, sep; };
static struct { bool open; int n, hover; double x, y, w; struct pmi m[12]; } pm;
enum { MI_NEW = 1, MI_OPEN, MI_SAVE, MI_SAVEAS, MI_EXIT, MI_STREN, MI_STDEL };
static void pm_item(const char *l, int id, bool en) { struct pmi *m = &pm.m[pm.n++]; memset(m, 0, sizeof *m); snprintf(m->label, sizeof m->label, "%s", l); m->id = id; m->en = en; }
static void pm_sep(void) { struct pmi *m = &pm.m[pm.n++]; memset(m, 0, sizeof *m); m->sep = true; }
static double pm_h(void) { double h = 6; for (int i = 0; i < pm.n; i++) h += pm.m[i].sep ? 8 : 22; return h; }
static int pm_at(double x, double y) {
	if (!inr(x, y, pm.x, pm.y, pm.w, pm_h())) return -2; double yy = pm.y + 3;
	for (int i = 0; i < pm.n; i++) { double h = pm.m[i].sep ? 8 : 22; if (y >= yy && y < yy + h) return pm.m[i].sep ? -1 : i; yy += h; } return -1;
}
static void draw_pm(cairo_t *cr) {
	if (!pm.open) return; double h = pm_h();
	col(cr, 0, 0, 0, .18); cairo_rectangle(cr, pm.x + 3, pm.y + 3, pm.w, h); cairo_fill(cr);
	rect(cr, pm.x, pm.y, pm.w, h, 240, 240, 240); col(cr, 158, 158, 158, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, pm.x + .5, pm.y + .5, pm.w - 1, h - 1); cairo_stroke(cr);
	rect(cr, pm.x + 1, pm.y + 1, 28, h - 2, 241, 241, 241); rect(cr, pm.x + 29, pm.y + 1, 1, h - 2, 227, 228, 228); rect(cr, pm.x + 30, pm.y + 1, 1, h - 2, 251, 251, 251);
	double yy = pm.y + 3;
	for (int i = 0; i < pm.n; i++) { struct pmi *m = &pm.m[i];
		if (m->sep) { rect(cr, pm.x + 32, yy + 3, pm.w - 36, 1, 225, 225, 225); rect(cr, pm.x + 32, yy + 4, pm.w - 36, 1, 252, 252, 252); yy += 8; continue; }
		if (i == pm.hover && m->en) { rrect(cr, pm.x + 3, yy, pm.w - 6, 22, 2); cairo_pattern_t *g = cairo_pattern_create_linear(0, yy, 0, yy + 22); cairo_pattern_add_color_stop_rgb(g, 0, 250 / 255., 251 / 255., 253 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 214 / 255., 226 / 255., 245 / 255.); cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); col(cr, 168, 195, 236, 1); cairo_stroke(cr); }
		text(cr, m->label, pm.x + 35, yy + 2.5, pm.w - 44, 0, m->en ? 0 : 160, m->en ? 0 : 160, m->en ? 0 : 160); yy += 22; }
}
static void menu_file(void) {
	pm.n = 0; pm.hover = -1; pm_item("New", MI_NEW, true); pm_item("Open Project File", MI_OPEN, true); pm_item("Save", MI_SAVE, true); pm_item("Save As", MI_SAVEAS, true); pm_sep(); pm_item("Exit", MI_EXIT, true);
	pm.w = 180; pm.x = 4; pm.y = TB_Y + 27; pm.open = true;
}

/* ---------- drawing ---------- */
static void banner(cairo_t *cr, const char *t) {          /* the banner's rows, copied from the real one (97 .. 151 in the reference shot) */
	static const unsigned char rows[BAN_H][3] = { { 23, 24, 26 }, { 18, 18, 18 }, { 18, 18, 18 }, { 18, 18, 18 }, { 18, 18, 18 }, { 18, 18, 18 }, { 18, 18, 18 }, { 18, 18, 18 }, { 18, 18, 18 }, { 18, 18, 18 }, { 18, 18, 18 }, { 18, 18, 18 },
		{ 17, 17, 17 }, { 17, 17, 17 }, { 17, 17, 17 }, { 17, 17, 17 }, { 17, 17, 17 }, { 17, 17, 17 }, { 17, 17, 17 }, { 17, 17, 17 }, { 17, 17, 17 }, { 17, 17, 17 }, { 17, 17, 17 }, { 15, 16, 17 }, { 15, 16, 18 }, { 13, 16, 18 },
		{ 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 },
		{ 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 }, { 13, 17, 18 }, { 12, 17, 18 }, { 12, 17, 18 }, { 16, 21, 24 }, { 23, 33, 42 }, { 35, 50, 71 }, { 52, 75, 111 }, { 66, 88, 134 }, { 128, 140, 173 }, { 19, 20, 25 } };
	for (int y = 0; y < BAN_H; y++) rect(cr, 0, BAN_Y + y, CW, 1, rows[y][0], rows[y][1], rows[y][2]);
	rect(cr, 0, BAN_Y + BAN_H, CW, 1, 137, 137, 137);
	ui_text(cr, "Segoe UI 12", t, 38, BAN_Y + 15, CW - 60, 0, 1, 1, 1, 1, false);
}
static cairo_surface_t *back_disabled(void) {                  /* a pale grey arrow for the glass: the strip's own disabled cell is made for the dark toolbar */
	static cairo_surface_t *d; if (d) return d; cairo_surface_t *s = art("photos/png/lib_14019"); if (!s) return NULL; int w = cairo_image_surface_get_width(s) / 4, h = cairo_image_surface_get_height(s);
	d = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); cairo_surface_flush(s); uint32_t *sp = (uint32_t *)cairo_image_surface_get_data(s), *dp = (uint32_t *)cairo_image_surface_get_data(d); int ss = cairo_image_surface_get_stride(s) / 4, ds = cairo_image_surface_get_stride(d) / 4;
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { uint32_t v = sp[y * ss + w + x]; double a = ((v >> 24) & 255) / 255., r = ((v >> 16) & 255), g = ((v >> 8) & 255), b = (v & 255); if (a <= 0) { dp[y * ds + x] = 0; continue; }
		double l = (.3 * r + .59 * g + .11 * b) / a; double o = fmin(255, 120 + l * .55) * .85 * a; double al = a * .8; dp[y * ds + x] = ((uint32_t)(al * 255) << 24) | ((uint32_t)(o * .8) << 16) | ((uint32_t)(o * .84) << 8) | (uint32_t)(o * .9); }
	cairo_surface_mark_dirty(d); return d;
}
static void header(cairo_t *cr) {                      /* the glass part: back arrow, icon, "Wayhorn DVD Maker" (the frame glass shows through) */
	bool can = page != PG_WELCOME && page != PG_BURN; cairo_surface_t *s = art("photos/png/lib_14019");
	if (can) cell(s, 4, hover == H_BACK ? (pressed == H_BACK ? 3 : 2) : 1, cr, 2, 11); else blit(cr, back_disabled(), 2, 11);
	if (can) hit_add(2, 11, 30, 29, H_BACK);
	blit(cr, dvd("icon16"), 37, 19); ui_text(cr, F, "Wayhorn DVD Maker", 71, 17, 300, 0, 0, 0, 0, 1, false);
}
static void button(cairo_t *cr, double x, double y, double w, double h, const char *label, int id, bool en, bool def) {
	bool hot = hover == id && en, down = pressed == id && hot; ui_button_frame(cr, x, y, w, h, ui_button_state(en, hot, down, def));
	int tw = ui_text_width(F, label); text(cr, label, x + (w - tw) / 2.0, y + (h - 17) / 2.0, w, 0, en ? 0 : 140, en ? 0 : 140, en ? 0 : 140); if (en) hit_add(x, y, w, h, id);
}
static void footer(cairo_t *cr) { rect(cr, 0, FOOT_Y, CW, CH - FOOT_Y, 240, 240, 240); rect(cr, 0, FOOT_Y - 1, CW, 1, 227, 227, 227); }

static void draw_welcome(cairo_t *cr) {
	rect(cr, 0, BAN_Y + BAN_H + 1, CW, FOOT_Y - BAN_Y - BAN_H - 1, 255, 255, 255); banner(cr, "Share your memories on a DVD");
	text_wrap(cr, "Make a DVD that includes your videos and digital photos that you and others can watch on a TV. Wayhorn DVD Maker lets you create a DVD quickly, complete with professional-looking menus, a scene selection page so viewers can easily find what they're looking for, and even slide shows using your favorite songs as a soundtrack.", 79, 119, 572, 15, 0, 0, 0);
	blit(cr, dvd("welcome_art"), 79, 184);
	ui_checkbox(cr, 79, 392, welcome_skip, true, hover == H_CHECK, pressed == H_CHECK); text(cr, "Don't show this page again", 96, 389, 300, 0, 0, 0, 0); hit_add(79, 389, 200, 20, H_CHECK);
	footer(cr); button(cr, 476, 511, 171, 21, "Choose Photos and Videos", H_CHOOSE, true, true); button(cr, 657, 511, 67, 21, "Cancel", H_CANCEL, true, false);
	header(cr);
}

static const int COL_X[5] = { 0, 75, 425, 525, 625 };
static void draw_add(cairo_t *cr) {
	rect(cr, 0, BAN_Y + BAN_H + 1, CW, FOOT_Y - BAN_Y - BAN_H - 1, 255, 255, 255); banner(cr, "Add pictures and video to the DVD");
	/* toolbar */
	bool hasel = sel_row >= 0 && sel_row < n_items; int ty = TB_Y + 7;
	text(cr, "File", 10, ty, 40, 0, 0, 0, 0); hit_add(4, TB_Y + 2, 36, 24, H_FILE);
	blit(cr, dvd("ic_add"), 41, ty + 1); text(cr, "Add items", 61, ty, 90, 0, 0, 0, 0); hit_add(38, TB_Y + 2, 100, 24, H_ADD);
	blit_a(cr, dvd("ic_remove"), 126, ty + 1, hasel ? 1 : .45); text(cr, "Remove items", 145, ty, 100, 0, hasel ? 0 : 150, hasel ? 0 : 150, hasel ? 0 : 150); if (hasel) hit_add(122, TB_Y + 2, 100, 24, H_REMOVE);
	bool cu = hasel && sel_row > 0, cd = hasel && sel_row < n_items - 1;
	blit_a(cr, dvd(cu ? "ic_up" : "ic_up"), 231, ty + 1, cu ? 1 : .35); if (cu) hit_add(229, TB_Y + 2, 22, 24, H_UP);
	blit_a(cr, dvd(cd ? "ic_down" : "ic_down_grey"), 256, ty + 1, cd ? 1 : .6); if (cd) hit_add(254, TB_Y + 2, 22, 24, H_DOWN);
	blit(cr, dvd("ic_move"), 281, ty + 1);
	text(cr, "DVD burner:", 567, ty, 80, 0, 0, 0, 0); ui_combo_frame(cr, 643, TB_Y + 3, 44, 21, true, hover == H_BURNER, false); hit_add(643, TB_Y + 3, 44, 21, H_BURNER);
	{ cairo_surface_t *q = dvd("g448"); blit(cr, q, 702, ty + 1); hit_add(700, TB_Y + 2, 20, 22, H_HELP); }
	/* list */
	rect(cr, 0, LIST_Y, CW, 1, 147, 151, 159);
	rect(cr, 0, LIST_Y + 1, CW, 1, 237, 238, 239);
	for (int y = 2; y < 11; y++) rect(cr, 0, LIST_Y + y, CW, 1, 255, 255, 255);
	for (int y = 11; y < 24; y++) { double t = (y - 11) / 12.0; int g = 248 - (int)(t * 5); rect(cr, 0, LIST_Y + y, CW, 1, g, g, g); }
	rect(cr, 0, LIST_Y + 24, CW, 1, 216, 217, 217); rect(cr, 0, LIST_Y + 25, CW, 1, 245, 245, 245);
	static const char *hd[4] = { "Order", "Name", "Duration", "Status" };
	for (int c = 0; c < 4; c++) text(cr, hd[c], COL_X[c] + (c == 1 ? 8 : (c >= 2 ? 2 : 0)), LIST_Y + 5, COL_X[c + 1] - COL_X[c] + (c == 1 ? -8 : 0), c == 1 ? 0 : 1, 0, 0, 0);
	for (int c = 1; c < 5; c++) { rect(cr, COL_X[c], LIST_Y + 3, 1, 20, 229, 229, 229); rect(cr, COL_X[c], LIST_Y + 25, 2, LIST_B - LIST_Y - 25, 245, 245, 245); }
	cairo_save(cr); cairo_rectangle(cr, 0, LIST_Y + 25, CW, LIST_B - LIST_Y - 25); cairo_clip(cr);
	for (int i = 0; i < n_items; i++) { struct item *it = items[i]; double ry = LIST_Y + 25 + i * 77;
		if (i == sel_row) { rrect(cr, 2, ry + 1, CW - 4, 75, 3); cairo_pattern_t *g = cairo_pattern_create_linear(0, ry, 0, ry + 77); cairo_pattern_add_color_stop_rgb(g, 0, 235 / 255., 244 / 255., 254 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 193 / 255., 219 / 255., 252 / 255.); cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); col(cr, 125, 162, 206, 1); cairo_stroke(cr); }
		hit_add(0, ry, CW, 77, H_ROW + i);
		char b[32]; snprintf(b, sizeof b, "%d", i + 1); text(cr, b, -4, ry + 31, 75, 1, 0, 0, 0);
		if (it->slideshow) blit(cr, dvd("slideshow_folder"), 128, ry + 14);
		else { double fx = 90, fy = ry, fw = 110, fh = 73, k = fw / 114.0; if (it->thumb) { int tw = cairo_image_surface_get_width(it->thumb), th = cairo_image_surface_get_height(it->thumb); double hx = fx + 12 * k, hy = fy + 4 * k, hw = 87 * k, hh = 65 * k;
				cairo_save(cr); cairo_rectangle(cr, hx, hy, hw, hh); cairo_clip(cr); double s = fmax(hw / tw, hh / th); cairo_translate(cr, hx + (hw - tw * s) / 2, hy + (hh - th * s) / 2); cairo_scale(cr, s, s); cairo_set_source_surface(cr, it->thumb, 0, 0); cairo_paint(cr); cairo_restore(cr); }
			cairo_surface_t *fr = dvd("frame_a"); if (fr) { cairo_save(cr); cairo_translate(cr, fx, fy); cairo_scale(cr, k, fh / 76.0); cairo_set_source_surface(cr, fr, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr); } }
		text(cr, it->name, 227, ry + 31, 190, 0, 0, 0, 0); fmt_dur(it->secs, b, sizeof b); text(cr, b, COL_X[2], ry + 31, COL_X[3] - COL_X[2], 1, 0, 0, 0); text(cr, "Ready", COL_X[3], ry + 31, COL_X[4] - COL_X[3], 1, 0, 0, 0); }
	cairo_restore(cr);
	rect(cr, 0, LIST_B, CW, 1, 147, 151, 159);
	/* the strip under the list: the disc meter, the disc title and Options */
	int mins = (total_secs() + 59) / 60; char b[64]; snprintf(b, sizeof b, "%d of %d minutes", mins, CAPACITY_MIN);
	{ double cx = 26, cy = LIST_B + 17; cairo_save(cr); cairo_translate(cr, cx, cy); cairo_scale(cr, 1, .6); cairo_arc(cr, 0, 0, 15, 0, 2 * M_PI); cairo_restore(cr); col(cr, 130, 142, 168, 1); cairo_fill(cr);
	  cairo_save(cr); cairo_translate(cr, cx, cy); cairo_scale(cr, 1, .6); cairo_arc(cr, 0, 0, 13, 0, 2 * M_PI); cairo_restore(cr); col(cr, 196, 204, 218, 1); cairo_fill(cr);
	  if (mins > 0) { double f = fmin(1.0, mins / (double)CAPACITY_MIN); cairo_save(cr); cairo_translate(cr, cx, cy); cairo_scale(cr, 1, .6); cairo_move_to(cr, 0, 0); cairo_arc(cr, 0, 0, 12, -M_PI / 2, -M_PI / 2 + f * 2 * M_PI); cairo_close_path(cr); cairo_restore(cr); col(cr, 58, 150, 40, 1); cairo_fill(cr); } }
	text(cr, b, 53, LIST_B + 8, 150, 0, 0, 0, 0);
	text(cr, "Disc title:", 244, LIST_B + 8, 70, 0, 0, 0, 0);
	rect(cr, 304, LIST_B + 5, 117, 22, 255, 255, 255); col(cr, title_focus ? 90 : 171, title_focus ? 150 : 173, title_focus ? 220 : 179, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, 304.5, LIST_B + 5.5, 116, 21); cairo_stroke(cr);
	text(cr, title, 310, LIST_B + 6, 106, 0, 0, 0, 0); hit_add(304, LIST_B + 5, 117, 22, H_TITLE);
	if (title_focus && ((now_ms() / 530) & 1)) rect(cr, 310 + ui_text_width(F, title), LIST_B + 8, 1, 15, 0, 0, 0);
	{ const char *o = "Options..."; int ow = ui_text_width(F, o); text(cr, o, 629, LIST_B + 8, 90, 0, 0, 102, 204); rect(cr, 629, LIST_B + 24, ow, 1, 0, 102, 204); hit_add(626, LIST_B + 4, ow + 6, 22, H_OPTIONS); }
	footer(cr); button(cr, 581, 511, 66, 21, "Next", H_NEXT, n_items > 0, n_items > 0); button(cr, 656, 511, 66, 21, "Cancel", H_CANCEL, true, false);
	header(cr);
}

static void toast(const char *m);
static bool dd_press_closed;
/* ---------- shared bits of the three settings pages ---------- */
static int music_total(void) { int s = 0; for (int i = 0; i < n_music; i++) s += music[i].secs; return s; }
static int slide_pics(void) { for (int i = 0; i < n_items; i++) if (items[i]->slideshow) return items[i]->pics->len; return 0; }
static int effective_len(void) { int np = slide_pics(), mt = music_total(); if (slide_match && mt > 0 && np > 0) { int v = mt / np; return v < 1 ? 1 : v; } return slide_len; }
static void slide_resecs(void) { for (int i = 0; i < n_items; i++) if (items[i]->slideshow) items[i]->secs = items[i]->pics->len * effective_len(); }
static void music_add(const char *p) { music = realloc(music, sizeof *music * (n_music + 1)); struct music *m = &music[n_music++]; m->path = strdup(p); const char *b = strrchr(p, '/'); char *nm = strdup(b ? b + 1 : p); char *d = strrchr(nm, '.'); if (d) *d = 0; m->name = nm; m->secs = probe_secs(p); }
static void act_add_music(void) {
	char *z = g_find_program_in_path("wayhorn-dialog"); if (!z) { toast("No file chooser is installed."); return; }
	char *argv[] = { z, "--file-selection", "--multiple", "--separator=\n", "--title=Add Music to Slide Show", "--file-filter=Audio Files | *.mp3 *.wma *.wav *.ogg *.oga *.flac *.m4a *.aac *.opus", NULL }; char *out = NULL; int st = 0;
	bool ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL); g_free(z);
	if (ok && st == 0 && out) for (char *l = strtok(out, "\n"); l; l = strtok(NULL, "\n")) if (l[0]) music_add(l); g_free(out); slide_resecs(); dirty = true;
}
static void act_browse(char *dst, size_t cap, const char *filter, const char *ttl) {
	char *z = g_find_program_in_path("wayhorn-dialog"); if (!z) { toast("No file chooser is installed."); return; } char f1[300], f2[200]; snprintf(f1, sizeof f1, "--file-filter=%s", filter); snprintf(f2, sizeof f2, "--title=%s", ttl);
	char *argv[] = { z, "--file-selection", f2, f1, NULL }; char *out = NULL; int st = 0; bool ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL); g_free(z);
	if (ok && st == 0 && out) { out[strcspn(out, "\r\n")] = 0; snprintf(dst, cap, "%s", out); } g_free(out); dirty = true;
}
static const char *fam_str(char *b, size_t n, int pts) { snprintf(b, n, "%s%s%s %d", font_name, font_bold ? " Bold" : "", font_italic ? " Italic" : "", pts); return b; }
static void tfield(cairo_t *cr, double x, double y, double w, double h, char *buf, int id, bool multi) {          /* a Vista text box: white, thin border, blue when it has the keyboard */
	bool f = foc_buf == buf; rect(cr, x, y, w, h, 255, 255, 255); col(cr, f ? 61 : 189, f ? 153 : 189, f ? 232 : 189, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, x + .5, y + .5, w - 1, h - 1); cairo_stroke(cr);
	cairo_save(cr); cairo_rectangle(cr, x + 2, y + 1, w - 4, h - 2); cairo_clip(cr);
	if (!multi) { int tw = ui_text_width(F, buf); if (f && foc_sel && buf[0]) { rect(cr, x + 4, y + (h - 17) / 2, tw, 17, 51, 153, 255); text(cr, buf, x + 4, y + (h - 17) / 2, w - 8, 0, 255, 255, 255); } else text(cr, buf, x + 4, y + (h - 17) / 2, w - 8, 0, 0, 0, 0);
		if (f && !foc_sel && ((now_ms() / 530) & 1)) rect(cr, x + 4 + tw, y + (h - 17) / 2, 1, 16, 0, 0, 0); }
	else { char *cp = strdup(buf); double yy = y + 3; char *save = NULL; for (char *ln = strtok_r(cp, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) { text(cr, ln, x + 4, yy, w - 8, 0, 0, 0, 0); yy += 16; } free(cp);
		if (f && ((now_ms() / 530) & 1)) { int nl = 0; const char *last = buf; for (const char *c = buf; *c; c++) if (*c == '\n') { nl++; last = c + 1; } rect(cr, x + 4 + ui_text_width(F, last), y + 3 + nl * 16, 1, 16, 0, 0, 0); } }
	cairo_restore(cr); hit_add(x, y, w, h, id);
}
static void combo(cairo_t *cr, double x, double y, double w, double h, const char *label, int id, bool open) {
	ui_combo_frame(cr, x, y, w, h, true, hover == id, open); text(cr, label, x + 6, y + (h - 17) / 2, w - 24, 0, 0, 0, 0); hit_add(x, y, w, h, id);
}
static void tb_preview(cairo_t *cr, bool save) {                 /* the single toolbar row of these pages */
	int ty = TB_Y + 7; blit(cr, dvd("ic_preview"), 13, ty); text(cr, "Preview", 33, ty, 80, 0, 0, 0, 0); hit_add(10, TB_Y + 2, 70, 24, X_PREV);
	if (save) { blit(cr, dvd("ic_save"), 85, ty + 1); text(cr, "Save as new style", 105, ty, 130, 0, 0, 0, 0); hit_add(82, TB_Y + 2, 150, 24, X_SAVE); }
	rect(cr, 0, LIST_Y, CW, 1, 147, 151, 159); rect(cr, 0, LIST_Y + 1, CW, 1, 237, 238, 239);
}
static void abi_row(cairo_t *cr, double x0, double y) {          /* the colour / bold / italic buttons under the font box */
	static const char *g[3] = { "g607", "g443", "g442" }; static const int id[3] = { X_COLOR, X_BOLD, X_ITALIC }; double xs[3] = { x0, x0 + 24, x0 + 47 };
	for (int i = 0; i < 3; i++) { bool on = (i == 1 && font_bold) || (i == 2 && font_italic); if (on || hover == id[i]) { rrect(cr, xs[i] - 10, y - 10, 21, 20, 3); col(cr, on ? 190 : 225, on ? 215 : 235, 250, 1); cairo_fill(cr); }
		blit(cr, dvd(g[i]), xs[i] - 8, y - 8); hit_add(xs[i] - 10, y - 10, 21, 20, id[i]); }
	rect(cr, x0 - 8, y + 3, 16, 5, 255, 255, 255); rect(cr, x0 - 7, y + 4, 14, 3, pal[font_col][0], pal[font_col][1], pal[font_col][2]);
}
static double pv_btn[3][4]; static int pv_nb;
static void mini_menu(cairo_t *cr, double x, double y, double w, double h, int kind) {    /* the small menu previews on the right of the pages */
	col(cr, 0, 0, 0, .15); cairo_rectangle(cr, x + 1, y + 2, w + 2, h + 2); cairo_fill(cr); rect(cr, x, y, w, h, 0, 0, 0); double cw = h * 4 / 3, cx = x + (w - cw) / 2; cairo_surface_t *bg = NULL; int bi = kind == 1 ? 1 : 0;
	for (int i = bi; i < n_items && !bg; i++) bg = items[i]->thumb; if (!bg) for (int i = 0; i < n_items && !bg; i++) bg = items[i]->thumb;
	cairo_save(cr); cairo_rectangle(cr, cx, y, cw, h); cairo_clip(cr);
	if (kind == 0) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr); } else if (bg) { int bw = cairo_image_surface_get_width(bg), bh = cairo_image_surface_get_height(bg); double s = fmax(cw / bw, h / bh); cairo_translate(cr, cx + (cw - bw * s) / 2, y + (h - bh * s) / 2); cairo_scale(cr, s, s); cairo_set_source_surface(cr, bg, 0, 0); cairo_paint(cr); } else { cairo_set_source_rgb(cr, .35, .27, .2); cairo_paint(cr); }
	cairo_restore(cr); char f[100]; double k = h / 287.0;
	if (kind == 0) { cairo_save(cr); cairo_translate(cr, cx, y); cairo_scale(cr, cw / 640.0, h / 480.0); cairo_rectangle(cr, 0, 0, 640, 480); cairo_clip(cr); int fgc[3] = { pal[font_col][0], pal[font_col][1], pal[font_col][2] };
		cairo_surface_t *sbs[3]; int nsb = 0; for (int q = 0; q < n_items && nsb < 3; q++) { if (items[q]->thumb) sbs[nsb++] = items[q]->thumb; for (int e = 0; e < 2 && nsb < 3; e++) if (items[q]->extra[e]) sbs[nsb++] = items[q]->extra[e]; } struct sty_btn bt[3]; int nb = dvd_style_main(cr, style_base(), sbs, nsb, title, play_txt, scenes_txt, notes_txt, n_items > 1, notes_body[0] != 0, font_name, font_bold, font_italic, fgc, bt);
		pv_nb = nb; for (int i = 0; i < nb; i++) { pv_btn[i][0] = cx + bt[i].x0 * cw / 640; pv_btn[i][1] = y + bt[i].y0 * h / 480; pv_btn[i][2] = cx + bt[i].x1 * cw / 640; pv_btn[i][3] = y + bt[i].y1 * h / 480; } cairo_restore(cr); }
	else if (kind == 1) { col(cr, 0, 0, 0, .45); cairo_rectangle(cr, cx, y, cw, h); cairo_fill(cr); col(cr, 255, 255, 255, 1); double ax = x + w / 2, ay = y + h * .78; cairo_move_to(cr, ax, ay - 6); cairo_line_to(cr, ax + 6, ay + 3); cairo_line_to(cr, ax - 6, ay + 3); cairo_close_path(cr); cairo_fill(cr); }
	else if (kind == 2) { cairo_save(cr); cairo_translate(cr, cx, y); cairo_scale(cr, cw / 640.0, h / 480.0); cairo_rectangle(cr, 0, 0, 640, 480); cairo_clip(cr); int fgc[3] = { pal[font_col][0], pal[font_col][1], pal[font_col][2] };
		cairo_surface_t *tl[6], *sbs[3]; const char *nm[6]; int nt = 0, nsb = 0; for (int q = 0; q < n_items; q++) { if (items[q]->thumb) { if (nt < 6) { tl[nt] = items[q]->thumb; nm[nt++] = items[q]->name; } if (nsb < 3) sbs[nsb++] = items[q]->thumb; } }
		struct sty_btn bt[10]; dvd_style_scenes(cr, style_base(), btn_style, sbs, nsb, scenes_txt, tl, nm, nt, false, nt > 6, font_name, font_bold, font_italic, fgc, bt); cairo_restore(cr); }
}
static void settings_buttons(cairo_t *cr, const char *ok, double okw) { footer(cr); button(cr, 612 - okw - 8, 511, okw, 21, ok, X_APPLY, true, true); button(cr, 619, 511, 103, 21, "Don't Change", X_REVERT, true, false); }
static void draw_menutext(cairo_t *cr) {
	rect(cr, 0, BAN_Y + BAN_H + 1, CW, FOOT_Y - BAN_Y - BAN_H - 1, 255, 255, 255); banner(cr, "Change the DVD menu text"); tb_preview(cr, false);
	text(cr, "Font:", 20, 153, 80, 0, 0, 0, 0); combo(cr, 102, 149, 254, 24, font_name, X_FONT, dd.open && dd.kind == 0); abi_row(cr, 112, 187);
	static const char *lab[4] = { "Disc title:", "Play button:", "Scenes button:", "Notes button:" }; double fy[4] = { 204, 231, 258, 285 }; char *bufs[4] = { title, play_txt, scenes_txt, notes_txt }; size_t caps[4] = { sizeof title, sizeof play_txt, sizeof scenes_txt, sizeof notes_txt };
	for (int i = 0; i < 4; i++) { text(cr, lab[i], 20, fy[i] + 3, 80, 0, 0, 0, 0); tfield(cr, 102, fy[i], 254, i == 0 ? 23 : 22, bufs[i], X_FTITLE + i, false); (void)caps[i]; }
	text(cr, "Notes:", 20, 316, 80, 0, 0, 0, 0); tfield(cr, 102, 312, 254, 126, notes_body, X_FBODY, true);
	mini_menu(cr, 424, 152, 285, 160, 0); mini_menu(cr, 424, 326, 285, 160, 1); settings_buttons(cr, "Change Text", 103); header(cr);
}
static void draw_custom(cairo_t *cr) {
	rect(cr, 0, BAN_Y + BAN_H + 1, CW, FOOT_Y - BAN_Y - BAN_H - 1, 255, 255, 255); banner(cr, "Customize the disc menu style"); tb_preview(cr, true);
	text(cr, "Font:", 20, 153, 100, 0, 0, 0, 0); combo(cr, 141, 149, 254, 24, font_name, X_FONT, dd.open && dd.kind == 0); abi_row(cr, 152, 187);
	static const char *lab[3] = { "Foreground video:", "Background video:", "Menu audio:" }; char *bufs[3] = { custom_fg, custom_bg, custom_audio }; double fy[3] = { 204, 234, 264 };
	for (int i = 0; i < 3; i++) { text(cr, lab[i], 20, fy[i] + 6, 120, 0, 0, 0, 0); tfield(cr, 141, fy[i], 254, 26, bufs[i], X_FG + i, false); button(cr, 408, fy[i], 65, 26, "Browse...", X_BRFG + i, true, false); }
	text(cr, "Scenes button styles:", 20, 306, 130, 0, 0, 0, 0); ui_combo_frame(cr, 141, 294, 254, 39, true, hover == X_BTNSTYLE, dd.open && dd.kind == 3); hit_add(141, 294, 254, 39, X_BTNSTYLE);
	{ char nm[80]; snprintf(nm, sizeof nm, "styles/btn_%s", btn_files[btn_style]); cairo_surface_t *s = dvd(nm); rect(cr, 148, 299, 34, 29, 255, 255, 255); if (s) { cairo_save(cr); cairo_translate(cr, 149, 300); cairo_scale(cr, 32.0 / cairo_image_surface_get_width(s), 27.0 / cairo_image_surface_get_height(s)); cairo_set_source_surface(cr, s, 0, 0); cairo_paint(cr); cairo_restore(cr); } }
	text(cr, btn_names[btn_style], 198, 305, 180, 0, 0, 0, 0);
	mini_menu(cr, 497, 153, 212, 119, 0); mini_menu(cr, 497, 327, 212, 119, 2); settings_buttons(cr, "Change Style", 103); header(cr);
}
static void checkbox_row(cairo_t *cr, double x, double y, bool on, bool en, const char *label, int id) {
	ui_checkbox(cr, x, y + 2, on, en, en && hover == id, en && pressed == id); text(cr, label, x + 17, y - 1, 400, 0, en ? 0 : 150, en ? 0 : 150, en ? 0 : 150); if (en) hit_add(x, y, 20 + ui_text_width(F, label), 18, id);
}
static void draw_slides(cairo_t *cr) {
	rect(cr, 0, BAN_Y + BAN_H + 1, CW, FOOT_Y - BAN_Y - BAN_H - 1, 255, 255, 255); banner(cr, "Change your slide show settings"); tb_preview(cr, false);
	text(cr, "Music for slide show:", 19, 149, 200, 0, 0, 0, 0);
	double lx = 19, ly = 168, lw = 405, lh = 148; rect(cr, lx, ly, lw, lh, 255, 255, 255); col(cr, 130, 135, 144, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, lx + .5, ly + .5, lw - 1, lh - 1); cairo_stroke(cr);
	for (int y = 0; y < 22; y++) { int g = 255 - (int)(y / 21.0 * 12); rect(cr, lx + 1, ly + 1 + y, lw - 2, 1, g, g, g); } rect(cr, lx + 1, ly + 22, lw - 2, 1, 217, 217, 217); text(cr, "Song", lx + 8, ly + 3, 200, 0, 0, 0, 0); text(cr, "Length", lx + 308, ly + 3, 80, 0, 0, 0, 0); rect(cr, lx + 302, ly + 2, 1, 20, 229, 229, 229); rect(cr, lx + 302, ly + 23, 1, lh - 24, 242, 242, 242);
	cairo_save(cr); cairo_rectangle(cr, lx + 1, ly + 23, lw - 2, lh - 24); cairo_clip(cr);
	for (int i = 0; i < n_music; i++) { double ry = ly + 24 + i * 22; if (i == music_sel) { rrect(cr, lx + 2, ry, lw - 4, 21, 2); col(cr, 205, 225, 250, 1); cairo_fill(cr); } text(cr, music[i].name, lx + 8, ry + 2, 285, 0, 0, 0, 0); char b[24]; fmt_dur(music[i].secs, b, sizeof b); text(cr, b, lx + 308, ry + 2, 80, 0, 0, 0, 0); hit_add(lx, ry, lw, 22, H_XMUS + i); }
	cairo_restore(cr);
	bool hs = music_sel >= 0 && music_sel < n_music; button(cr, 437, 169, 84, 24, "Add Music...", X_ADDM, true, true); button(cr, 437, 203, 84, 24, "Move Up", X_UP, hs && music_sel > 0, false); button(cr, 437, 237, 84, 24, "Move Down", X_DOWN, hs && music_sel < n_music - 1, false); button(cr, 437, 271, 84, 24, "Remove", X_REM, hs, false);
	char b[32]; text(cr, "Music length:", 290, 322, 80, 2, 0, 0, 0); fmt_dur(music_total(), b, sizeof b); text(cr, b, 379, 322, 50, 0, 0, 0, 0);
	int np = slide_pics(); text(cr, "Slide show:", 290, 340, 80, 2, 0, 0, 0); fmt_dur(np * effective_len(), b, sizeof b); text(cr, b, 379, 340, 50, 0, 0, 0, 0);
	checkbox_row(cr, 19, 360, slide_match, n_music > 0, "Change slide show length to match music length", X_MATCH);
	text(cr, "Picture length:", 19, 386, 100, 0, 0, 0, 0); { char lb[16]; snprintf(lb, sizeof lb, "%d", slide_len); combo(cr, 111, 383, 69, 22, lb, X_LEN, dd.open && dd.kind == 1); } text(cr, "seconds", 192, 386, 80, 0, 0, 0, 0);
	text(cr, "Transition:", 19, 428, 100, 0, 0, 0, 0); combo(cr, 116, 425, 84, 22, trans_names[slide_trans], X_TRANS, dd.open && dd.kind == 2);
	checkbox_row(cr, 19, 463, slide_pan, true, "Use pan and zoom effects for pictures", X_PAN);
	settings_buttons(cr, "Change Slide Show", 140); header(cr);
}
/* ---------- Preview your disc: a menu simulator ---------- */
static int pv_view, pv_sel, pv_return = PG_STYLE;          /* view: 0 main menu, 2 scenes, 3 playing */
static bool sn_open; static char sn_name[80];
static void pv_activate(void) { if (pv_view == 0) pv_view = pv_sel == 0 ? 3 : 2; else if (pv_view == 2) pv_view = 3; }
static void pv_move(int d) { if (pv_view == 0 && pv_nb > 1) pv_sel = (pv_sel + (d == 5 || d == 7 ? pv_nb - 1 : 1)) % pv_nb; }
static void draw_preview_page(cairo_t *cr) {
	rect(cr, 0, BAN_Y + BAN_H + 1, CW, FOOT_Y - BAN_Y - BAN_H - 1, 255, 255, 255); banner(cr, "Preview your disc");
	mini_menu(cr, 102, 110, 525, 296, pv_view == 0 ? 0 : pv_view == 2 ? 2 : 3);
	if (pv_view == 0 && pv_sel < pv_nb) { rrect(cr, pv_btn[pv_sel][0], pv_btn[pv_sel][1], pv_btn[pv_sel][2] - pv_btn[pv_sel][0], pv_btn[pv_sel][3] - pv_btn[pv_sel][1], 3); col(cr, 255, 230, 120, .95); cairo_set_line_width(cr, 1.5); cairo_stroke(cr); }
	static const char *g[5] = { "g2512", "g2515", "g2521", "g2519", "g2523" }; static const double gx[5] = { 226, 259, 293, 327, 361 };
	for (int i = 0; i < 5; i++) { blit(cr, dvd(g[i]), gx[i] - 8, 443); hit_add(gx[i] - 10, 441, 22, 20, X_PV + i); }
	text(cr, "Menu", 375, 443, 40, 0, 0, 0, 0); hit_add(355, 441, 55, 20, X_PV + 4);
	static const char *a[5] = { "g2544", "g2547", "g2550", "g2553", "g2556" }; static const double ax[5] = { 456, 525, 490, 490, 490 }, ay[5] = { 451, 451, 423, 479, 451 };
	for (int i = 0; i < 5; i++) { blit(cr, dvd(a[i]), ax[i] - 8, ay[i] - 8); hit_add(ax[i] - 10, ay[i] - 10, 22, 20, X_PV + 5 + i); }
	footer(cr); button(cr, 656, 511, 66, 21, "OK", X_PV + 11, true, true); header(cr);
}
static void pv_click(int k) {
	switch (k) { case 0: if (pv_view == 0) pv_activate(); break; case 4: pv_view = 0; break;
	case 5: case 6: case 7: case 8: pv_move(k); break; case 9: pv_activate(); break; case 11: page = pv_return; break; }
	dirty = true;
}
static void draw_savename(cairo_t *cr) {
	col(cr, 0, 0, 0, .25); cairo_rectangle(cr, 0, 0, W, H); cairo_fill(cr); hit_add(0, 0, W, H, 901);
	double x = 215, y = 220, w = 304, h = 114; col(cr, 0, 0, 0, .3); cairo_rectangle(cr, x + 3, y + 3, w, h); cairo_fill(cr); rect(cr, x, y, w, h, 240, 240, 240); rect(cr, x, y, w, 70, 255, 255, 255);
	for (int i = 0; i < 28; i++) rect(cr, x + 1, y + 1 + i, w - 2, 1, 235 - i / 3, 240 - i / 4, 250);
	text(cr, "Save as New Style", x + 8, y + 5, 200, 0, 0, 0, 0); text(cr, "Style name:", x + 9, y + 38, 80, 0, 0, 0, 0); tfield(cr, x + 80, y + 33, 215, 24, sn_name, X_SN_OK - 1, false);
	rect(cr, x, y + 70, w, h - 70, 240, 240, 240); button(cr, x + 125, y + 80, 80, 23, "OK", X_SN_OK, true, true); button(cr, x + 213, y + 80, 80, 23, "Cancel", X_SN_CANCEL, true, false);
}
static void styles_path(char *p, size_t n) { const char *xc = getenv("XDG_CONFIG_HOME"); if (xc && *xc) snprintf(p, n, "%s/wayhorn/dvdmaker-styles", xc); else snprintf(p, n, "%s/.config/wayhorn/dvdmaker-styles", home()); }
static void style_apply_custom(void) {                    /* choosing a saved style loads its font, colour, button style and custom files */
	if (style_sel < 20) return; struct custom_style *c = &cust[style_sel - 20]; snprintf(font_name, sizeof font_name, "%s", c->font); font_bold = c->bold; font_italic = c->italic; font_col = c->col; btn_style = c->btn;
	snprintf(custom_fg, sizeof custom_fg, "%s", c->fg); snprintf(custom_bg, sizeof custom_bg, "%s", c->bg); snprintf(custom_audio, sizeof custom_audio, "%s", c->audio);
}
static void styles_load(void) {
	char p[900]; styles_path(p, sizeof p); FILE *f = fopen(p, "r"); if (!f) return; char l[2200]; n_custom = 0;
	while (fgets(l, sizeof l, f) && n_custom < 24) { l[strcspn(l, "\r\n")] = 0; gchar **v = g_strsplit(l, "|", -1); if (g_strv_length(v) >= 9) { struct custom_style *c = &cust[n_custom++]; memset(c, 0, sizeof *c);
			snprintf(c->name, sizeof c->name, "%s", v[0]); snprintf(c->font, sizeof c->font, "%s", v[1]); c->bold = atoi(v[2]); c->italic = atoi(v[3]); c->col = atoi(v[4]) % 8; c->btn = atoi(v[5]) % 14; snprintf(c->fg, sizeof c->fg, "%s", v[6]); snprintf(c->bg, sizeof c->bg, "%s", v[7]); snprintf(c->audio, sizeof c->audio, "%s", v[8]);
			c->base = g_strv_length(v) >= 10 ? atoi(v[9]) % 20 : 4; } g_strfreev(v); }
	fclose(f);
}
static void styles_save(void) {                              /* kept in ~/.config/wayhorn/dvdmaker-styles, one line each: name|font|bold|italic|colour|button style|fg|bg|audio|base style */
	if (n_custom >= 24) { toast("There is no room for more saved styles."); return; }
	char p[900], d[900]; styles_path(p, sizeof p); snprintf(d, sizeof d, "%s", p); char *sl = strrchr(d, '/'); if (sl) { *sl = 0; mkdir_p(d); } FILE *f = fopen(p, "a"); if (!f) { toast("The style could not be saved."); return; }
	int base = style_base(); for (char *c = sn_name; *c; c++) if (*c == '|') *c = '/';
	fprintf(f, "%s|%s|%d|%d|%d|%d|%s|%s|%s|%d\n", sn_name, font_name, font_bold, font_italic, font_col, btn_style, custom_fg, custom_bg, custom_audio, base); fclose(f);
	struct custom_style *c = &cust[n_custom++]; memset(c, 0, sizeof *c); snprintf(c->name, sizeof c->name, "%s", sn_name); snprintf(c->font, sizeof c->font, "%s", font_name); c->bold = font_bold; c->italic = font_italic; c->col = font_col; c->btn = btn_style; c->base = base;
	snprintf(c->fg, sizeof c->fg, "%s", custom_fg); snprintf(c->bg, sizeof c->bg, "%s", custom_bg); snprintf(c->audio, sizeof c->audio, "%s", custom_audio); toast("The style was saved.");
}
static void sty_clamp(void);
static int sty_ctx = -1, sn_rename = -1;                   /* the saved style a right-click menu / the name dialog works on */
static void styles_rewrite(void) {
	char p[900]; styles_path(p, sizeof p); FILE *f = fopen(p, "w"); if (!f) { toast("The styles could not be saved."); return; }
	for (int i = 0; i < n_custom; i++) { struct custom_style *c = &cust[i]; fprintf(f, "%s|%s|%d|%d|%d|%d|%s|%s|%s|%d\n", c->name, c->font, c->bold, c->italic, c->col, c->btn, c->fg, c->bg, c->audio, c->base); } fclose(f);
}
static void style_delete(int i) {
	if (i < 0 || i >= n_custom) return; memmove(&cust[i], &cust[i + 1], sizeof *cust * (n_custom - i - 1)); n_custom--; styles_rewrite();
	if (style_sel == 20 + i) style_sel = 4; else if (style_sel > 20 + i) style_sel--; sty_clamp(); toast("The style was deleted.");
}
static void menu_style(int i) { sty_ctx = i; pm.n = 0; pm.hover = -1; pm_item("Rename", MI_STREN, true); pm_item("Delete", MI_STDEL, true); pm.w = 110; pm.x = fmin(px, CW - 112); pm.y = py; pm.open = true; }
static void dd_open(int kind, double x, double y, double w) {
	dd.open = true; dd.kind = kind; dd.x = x; dd.y = y; dd.w = w; dd.scroll = 0;
	if (kind == 0) { fonts_load(); dd.n = font_list->len; dd.names = NULL; dd.sel = 0; for (int i = 0; i < dd.n; i++) if (!strcmp(font_list->pdata[i], font_name)) dd.sel = i; }
	else if (kind == 1) { static const char *l[6] = { "3", "5", "7", "10", "15", "30" }; dd.n = 6; dd.names = l; dd.sel = 0; for (int i = 0; i < 6; i++) if (len_choices[i] == slide_len) dd.sel = i; }
	else if (kind == 2) { dd.n = 9; dd.names = trans_names; dd.sel = slide_trans; }
	else { dd.n = 14; dd.names = btn_names; dd.sel = btn_style; }
	int vis = dd.n > 10 ? 10 : dd.n; if (dd.sel >= vis) dd.scroll = dd.sel - vis / 2; if (dd.scroll > dd.n - vis) dd.scroll = dd.n - vis; if (dd.scroll < 0) dd.scroll = 0;
}
static const char *dd_name(int i) { return dd.kind == 0 ? (const char *)font_list->pdata[i] : dd.names[i]; }
static void draw_dd(cairo_t *cr) {
	if (!dd.open) return; int vis = dd.n > 10 ? 10 : dd.n; double rh = dd.kind == 3 ? 32 : 20, h = vis * rh + 2, y = dd.y; if (y + h > CH - 4) y = CH - 4 - h;
	rect(cr, dd.x, y, dd.w, h, 255, 255, 255); col(cr, 100, 100, 100, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, dd.x + .5, y + .5, dd.w - 1, h - 1); cairo_stroke(cr);
	for (int r = 0; r < vis; r++) { int i = dd.scroll + r; if (i >= dd.n) break; double ry = y + 1 + r * rh; bool hot = (hover >= H_XDD && hover < H_XDD + 20) ? hover == H_XDD + r : i == dd.sel;
		if (hot) rect(cr, dd.x + 1, ry, dd.w - 2, rh, 51, 153, 255);
		if (dd.kind == 3) { char nm[80]; snprintf(nm, sizeof nm, "styles/btn_%s", btn_files[i]); cairo_surface_t *s = dvd(nm); if (s) { cairo_save(cr); cairo_translate(cr, dd.x + 6, ry + 3); cairo_scale(cr, 32.0 / cairo_image_surface_get_width(s), 26.0 / cairo_image_surface_get_height(s)); cairo_set_source_surface(cr, s, 0, 0); cairo_paint(cr); cairo_restore(cr); } }
		text(cr, dd_name(i), dd.x + (dd.kind == 3 ? 46 : 6), ry + (rh - 17) / 2, dd.w - 20, 0, hot ? 255 : 0, hot ? 255 : 0, hot ? 255 : 0); hit_add(dd.x, ry, dd.w, rh, H_XDD + r); }
}
static void dd_pick(int row) {
	int i = dd.scroll + row; if (i < 0 || i >= dd.n) return;
	if (dd.kind == 0) snprintf(font_name, sizeof font_name, "%s", (char *)font_list->pdata[i]); else if (dd.kind == 1) { slide_len = len_choices[i]; slide_resecs(); } else if (dd.kind == 2) slide_trans = i; else btn_style = i;
	dd.open = false; dirty = true;
}

/* ---------- the "Ready to burn disc" page ---------- */
#define SL_X 543          /* the style list on the right */
#define SL_W 190
#define SL_Y 162
#define SL_H 338
static void sty_geom(double *th, double *ty) {
	double total = N_STYLES * CARD_H + 10, avail = SL_H - 36; *th = 0; *ty = SL_Y + 18;
	if (total > SL_H) { *th = fmax(24, avail * SL_H / total); *ty = SL_Y + 18 + (avail - *th) * style_scroll / (total - SL_H); }
}
static void sty_clamp(void) { double mx = N_STYLES * CARD_H + 10 - SL_H; if (style_scroll > mx) style_scroll = mx; if (style_scroll < 0) style_scroll = 0; }
static void sty_show(int i) { double top = 10 + i * CARD_H, bot = top + 98; if (top - 4 < style_scroll) style_scroll = top - 8; if (bot > style_scroll + SL_H - 4) style_scroll = bot - SL_H - 7; sty_clamp(); }
static void draw_wh_scrollbar(cairo_t *cr, double x, double y, double h, double ty, double th, bool hot) {      /* from pixels measured on the Vista VM */
	static const int trk[17] = { 248, 227, 231, 237, 239, 239, 239, 239, 240, 239, 240, 240, 240, 240, 241, 242, 234 };
	static const int thm[15] = { 151, 245, 244, 241, 238, 236, 233, 217, 213, 209, 205, 199, 192, 207, 149 };
	for (int c = 0; c < 17; c++) rect(cr, x + c, y, 1, h, trk[c], trk[c], trk[c]);
	for (int k = 0; k < 2; k++) { double cx = x + 9.5, by = k ? y + h - 10 : y + 11, ay = k ? y + h - 6 : y + 7;
		cairo_pattern_t *g = cairo_pattern_create_linear(cx - 4.5, 0, cx + 4.5, 0); cairo_pattern_add_color_stop_rgb(g, 0, .13, .13, .13); cairo_pattern_add_color_stop_rgb(g, 1, .62, .62, .62);
		cairo_move_to(cr, cx - 4.5, by); cairo_line_to(cr, cx + 4.5, by); cairo_line_to(cr, cx, ay); cairo_close_path(cr); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g); }
	if (th <= 0) return;
	for (int c = 0; c < 15; c++) rect(cr, x + 1 + c, ty, 1, th, thm[c], thm[c], thm[c]);
	rect(cr, x + 2, ty, 13, 1, 153, 153, 153); rect(cr, x + 2, ty + th - 1, 13, 1, 149, 149, 149);
	if (hot) { col(cr, 140, 190, 255, .35); cairo_rectangle(cr, x + 2, ty + 1, 13, th - 2); cairo_fill(cr); }
}
static void mini_menu(cairo_t *cr, double x, double y, double w, double h, int kind);
static void draw_preview(cairo_t *cr) { mini_menu(cr, 14, 173, 512, 287, 0); }            /* 512 x 287 (16:9) with the 4:3 menu picture in the middle, like the real page */
static void draw_style(cairo_t *cr) {
	rect(cr, 0, BAN_Y + BAN_H + 1, CW, FOOT_Y - BAN_Y - BAN_H - 1, 255, 255, 255); banner(cr, "Ready to burn disc");
	int ty = TB_Y + 7; text(cr, "File", 10, ty, 40, 0, 0, 0, 0); hit_add(4, TB_Y + 2, 36, 24, H_FILE);
	static const char *lab[4] = { "Preview", "Menu text", "Customize menu", "Slide show" }; static const char *ico[4] = { "ic_preview", "ic_menutext", "ic_customize", "ic_slideshow" }; static const int xs[4] = { 41, 115, 197, 318 };
	for (int i = 0; i < 4; i++) { blit(cr, dvd(ico[i]), xs[i], ty + 1); text(cr, lab[i], xs[i] + 20, ty, 120, 0, 0, 0, 0); hit_add(xs[i] - 3, TB_Y + 2, ui_text_width(F, lab[i]) + 26, 24, H_TB2 + i); }
	blit(cr, dvd("g448"), 702, ty + 1); hit_add(700, TB_Y + 2, 20, 22, H_HELP);
	rect(cr, 0, LIST_Y, CW, 1, 147, 151, 159); rect(cr, 0, LIST_Y + 1, CW, 1, 237, 238, 239);
	draw_preview(cr);
	/* the style combo and list */
	ui_combo_frame(cr, SL_X, 137, SL_W, 22, true, hover == H_STYCOMBO, style_combo_open); text(cr, "Menu Styles", SL_X + 6, 140, SL_W - 30, 0, 0, 0, 0); hit_add(SL_X, 137, SL_W, 22, H_STYCOMBO);
	rect(cr, SL_X, SL_Y, SL_W, SL_H, 255, 255, 255); col(cr, 174, 174, 174, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, SL_X + .5, SL_Y + .5, SL_W - 1, SL_H - 1); cairo_stroke(cr);
	cairo_save(cr); cairo_rectangle(cr, SL_X + 1, SL_Y + 1, SL_W - 19, SL_H - 2); cairo_clip(cr);
	for (int i = 0; i < N_STYLES; i++) { double top = SL_Y + 10 + i * CARD_H - style_scroll; if (top + CARD_H < SL_Y || top > SL_Y + SL_H) continue;
		bool sel = i == style_sel, hot = hover == H_STYLE + i;
		if (sel || hot) { rrect(cr, SL_X + 3, top - 4, 168, 98, 3); cairo_pattern_t *g = cairo_pattern_create_linear(0, top, 0, top + 94);
			if (sel) { cairo_pattern_add_color_stop_rgb(g, 0, 232 / 255., 241 / 255., 252 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 214 / 255., 230 / 255., 250 / 255.); } else { cairo_pattern_add_color_stop_rgb(g, 0, 245 / 255., 249 / 255., 254 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 233 / 255., 241 / 255., 252 / 255.); }
			cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); col(cr, sel ? 184 : 205, sel ? 214 : 224, sel ? 245 : 245, 1); cairo_stroke(cr); }
		char nm[40]; snprintf(nm, sizeof nm, "styles/%s", styles[i < 20 ? i : cust[i - 20].base].thumb); blit(cr, dvd(nm), SL_X + 22, top); text(cr, i < 20 ? styles[i].label : cust[i - 20].name, SL_X + 3, top + 76, 168, 1, 0, 0, 0);
		if (top >= SL_Y - 40 && top < SL_Y + SL_H - 40) hit_add(SL_X + 3, fmax(top - 4, SL_Y + 1), 168, fmin(98, SL_Y + SL_H - 1 - fmax(top - 4, SL_Y + 1)), H_STYLE + i); }
	cairo_restore(cr);
	double sth, sty; sty_geom(&sth, &sty); draw_wh_scrollbar(cr, SL_X + SL_W - 18, SL_Y + 1, SL_H - 2, sty, sth, hover == H_STYSB); hit_add(SL_X + SL_W - 18, SL_Y + 1, 17, SL_H - 2, H_STYSB);
	if (style_combo_open) { rect(cr, SL_X, 159, SL_W, 22, 255, 255, 255); col(cr, 100, 100, 100, 1); cairo_rectangle(cr, SL_X + .5, 159.5, SL_W - 1, 21); cairo_stroke(cr);
		rect(cr, SL_X + 1, 160, SL_W - 2, 20, hover == H_STYCOMBO + 100 ? 51 : 255, hover == H_STYCOMBO + 100 ? 153 : 255, hover == H_STYCOMBO + 100 ? 255 : 255); text(cr, "Menu Styles", SL_X + 6, 162, SL_W - 10, 0, hover == H_STYCOMBO + 100 ? 255 : 0, hover == H_STYCOMBO + 100 ? 255 : 0, hover == H_STYCOMBO + 100 ? 255 : 0); hit_add(SL_X, 159, SL_W, 22, H_STYCOMBO + 100); }
	footer(cr); button(cr, 581, 511, 66, 21, "Burn", H_BURN, true, true); button(cr, 656, 511, 66, 21, "Cancel", H_CANCEL, true, false);
	header(cr);
}

/* ---------- the progress page (the real one has not been seen yet: this is a plain stand-in) ---------- */
static void draw_burn(cairo_t *cr) {                      /* the real progress window is a small dialog: drawn centred over the dimmed wizard */
	draw_style(cr); col(cr, 0, 0, 0, .3); cairo_rectangle(cr, 0, 0, W, H); cairo_fill(cr); n_hits = 0; hit_add(0, 0, W, H, 902);
	char st[200]; pthread_mutex_lock(&job.mx); snprintf(st, sizeof st, "%s", job.status); pthread_mutex_unlock(&job.mx); bool done = job.done;
	double f = job.nsteps > 0 ? (double)job.step / job.nsteps : 0; if (done && job.ok) f = 1; if (f > 1) f = 1;
	const double w = 520, h = 190, x = (CW - w) / 2, y = 150; col(cr, 0, 0, 0, .35); cairo_rectangle(cr, x + 3, y + 3, w, h); cairo_fill(cr);
	rect(cr, x, y, w, h, 255, 255, 255); for (int i = 0; i < 26; i++) rect(cr, x + 1, y + 1 + i, w - 2, 1, 214 + i / 2, 228 + i / 3, 246 - i / 3);
	blit(cr, dvd("icon16"), x + 10, y + 6); text(cr, "Wayhorn DVD Maker", x + 32, y + 4, 300, 0, 0, 0, 0);
	blit(cr, dvd("icon48"), x + 22, y + 52);
	const char *head = done ? (job.ok ? "Your DVD is ready" : "The DVD could not be created") : "Creating DVD, please wait..."; ui_text(cr, "Segoe UI 13", head, x + 82, y + 44, w - 100, 0, 0, .2, .6, 1, false);
	char line[300]; if (done && !job.ok) snprintf(line, sizeof line, "%s", job.err); else if (done) snprintf(line, sizeof line, "%s", job.burn_dev[0] ? "You can take the disc out of the drive and play it." : "The disc image was saved."); else snprintf(line, sizeof line, "%s   %.1f %%", st, f * 100);
	text(cr, line, x + 82, y + 82, w - 100, 0, 0, 0, 0);
	double bx = x + 82, by = y + 112, bw = w - 100, bh = 18; rect(cr, bx, by, bw, bh, 225, 225, 225); col(cr, 173, 173, 173, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, bx + .5, by + .5, bw - 1, bh - 1); cairo_stroke(cr);
	if (f > 0) { cairo_pattern_t *g = cairo_pattern_create_linear(0, by, 0, by + bh); cairo_pattern_add_color_stop_rgb(g, 0, 140 / 255., 230 / 255., 140 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 40 / 255., 170 / 255., 50 / 255.); cairo_set_source(cr, g); cairo_rectangle(cr, bx + 1, by + 1, (bw - 2) * f, bh - 2); cairo_fill(cr); cairo_pattern_destroy(g); }
	rect(cr, x, y + h - 42, w, 42, 240, 240, 240); rect(cr, x, y + h - 43, w, 1, 223, 223, 223);
	button(cr, x + w - 90, y + h - 33, 78, 23, done ? "Close" : "Cancel", H_CLOSE, true, true);
}

/* ---------- the DVD Options dialog (an overlay panel, 541 x 527 like the real dialog; coordinates below are dialog-relative) ---------- */
#define OX 96
#define OY 7
static void group(cairo_t *cr, double x, double y, double w, double h, const char *t) {
	if (!ui_vstyle_control(cr, "controls/groupbox", 0, OX + x, OY + y, w, h)) { rrect(cr, OX + x + .5, OY + y + .5, w - 1, h - 1, 3); col(cr, 221, 229, 234, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
	int tw = ui_text_width(F, t); rect(cr, OX + x + 8, OY + y - 5, tw + 6, 12, 255, 255, 255); text(cr, t, OX + x + 11, OY + y - 9, w, 0, 0, 0, 0);
}
static const char *speeds[] = { "Fastest", "Fast", "Medium", "Slow", "Slowest" };
static void draw_options(cairo_t *cr) {
	col(cr, 0, 0, 0, .25); cairo_rectangle(cr, 0, 0, W, H); cairo_fill(cr);
	const double w = 541, h = 527; hit_add(0, 0, W, H, H_NONE + 900);
	col(cr, 0, 0, 0, .35); cairo_rectangle(cr, OX + 3, OY + 3, w, h); cairo_fill(cr);
	rect(cr, OX, OY, w, h, 240, 240, 240);
	for (int y = 10; y < 36; y++) { double f = (y - 10) / 25.0; rect(cr, OX + 2, OY + y, w - 4, 1, 195 + (int)(f * 13), 219 + (int)(f * -3), 244 - (int)(f * 18)); }
	text(cr, "DVD Options", OX + 14, OY + 14, 300, 0, 0, 0, 0);
	rrect(cr, OX + 462, OY + 9, 24, 17, 3); col(cr, 195, 207, 224, 1); cairo_fill(cr); text(cr, "?", OX + 462, OY + 10, 24, 1, 40, 60, 100);
	rrect(cr, OX + 490, OY + 9, 42, 17, 3); { cairo_pattern_t *g = cairo_pattern_create_linear(0, OY + 9, 0, OY + 26); cairo_pattern_add_color_stop_rgb(g, 0, 225 / 255., 150 / 255., 130 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 190 / 255., 70 / 255., 50 / 255.); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g); }
	text(cr, "x", OX + 490, OY + 9, 42, 1, 255, 255, 255); hit_add(OX + 490, OY + 9, 42, 17, H_OPT_CANCEL);
	rect(cr, OX + 20, OY + 63, 499, 410, 255, 255, 255); col(cr, 161, 164, 171, 1); cairo_set_line_width(cr, 1); cairo_rectangle(cr, OX + 20.5, OY + 63.5, 498, 409); cairo_stroke(cr);
	rect(cr, OX + 20, OY + 43, 67, 21, 255, 255, 255); col(cr, 161, 164, 171, 1); cairo_move_to(cr, OX + 20.5, OY + 64); cairo_line_to(cr, OX + 20.5, OY + 43.5); cairo_line_to(cr, OX + 86.5, OY + 43.5); cairo_line_to(cr, OX + 86.5, OY + 64); cairo_stroke(cr);
	text(cr, "DVD-Video", OX + 26, OY + 45, 60, 0, 0, 0, 0);
	group(cr, 37, 98, 381, 74, "Choose DVD playback settings"); static const char *pl[3] = { "Start with DVD menu", "Play video and end with DVD menu", "Play video in a continuous loop" };
	for (int i = 0; i < 3; i++) { ui_radio(cr, OX + 46, OY + 113 + i * 19, opt.playback == i, true, hover == H_OPT_RADIO + i, false); text(cr, pl[i], OX + 66, OY + 111 + i * 19, 340, 0, 0, 0, 0); hit_add(OX + 44, OY + 111 + i * 19, 360, 18, H_OPT_RADIO + i); }
	group(cr, 37, 195, 381, 55, "DVD aspect ratio"); static const char *as[2] = { "4:3", "16:9" };
	for (int i = 0; i < 2; i++) { ui_radio(cr, OX + 46, OY + 210 + i * 19, opt.aspect == i, true, hover == H_OPT_RADIO + 3 + i, false); text(cr, as[i], OX + 66, OY + 208 + i * 19, 100, 0, 0, 0, 0); hit_add(OX + 44, OY + 208 + i * 19, 120, 18, H_OPT_RADIO + 3 + i); }
	group(cr, 37, 273, 381, 55, "Video format"); static const char *vf[2] = { "NTSC", "PAL" };
	for (int i = 0; i < 2; i++) { ui_radio(cr, OX + 46, OY + 288 + i * 19, opt.format == i, true, hover == H_OPT_RADIO + 5 + i, false); text(cr, vf[i], OX + 66, OY + 286 + i * 19, 100, 0, 0, 0, 0); hit_add(OX + 44, OY + 286 + i * 19, 120, 18, H_OPT_RADIO + 5 + i); }
	text(cr, "DVD burner speed:", OX + 37, OY + 347, 120, 0, 0, 0, 0); ui_combo_frame(cr, OX + 155, OY + 344, 193, 22, true, hover == H_OPT_SPEED, opt_speed_open); text(cr, speeds[opt.speed], OX + 161, OY + 347, 170, 0, 0, 0, 0); hit_add(OX + 155, OY + 344, 193, 22, H_OPT_SPEED);
	text(cr, "Temporary file location:", OX + 37, OY + 372, 150, 0, 0, 0, 0); rect(cr, OX + 155, OY + 369, 193, 22, 255, 255, 255); col(cr, 171, 173, 179, 1); cairo_rectangle(cr, OX + 155.5, OY + 369.5, 192, 21); cairo_stroke(cr);
	text(cr, opt.temp[0] ? opt.temp : "<Default>", OX + 160, OY + 372, 180, 0, 0, 0, 0); button(cr, OX + 357, OY + 369, 61, 22, "Browse...", H_OPT_BROWSE, true, false);
	text(cr, "How do I change my DVD settings?", OX + 37, OY + 408, 260, 0, 0, 102, 204); rect(cr, OX + 37, OY + 424, ui_text_width(F, "How do I change my DVD settings?"), 1, 0, 102, 204); hit_add(OX + 37, OY + 407, 170, 18, H_OPT_LINK);
	button(cr, OX + 366, OY + 481, 74, 22, "OK", H_OPT_OK, true, true); button(cr, OX + 447, OY + 481, 74, 22, "Cancel", H_OPT_CANCEL, true, false);
	if (opt_speed_open) { double lx = OX + 155, ly = OY + 366; rect(cr, lx, ly, 193, 5 * 20 + 2, 255, 255, 255); col(cr, 100, 100, 100, 1); cairo_rectangle(cr, lx + .5, ly + .5, 192, 101); cairo_stroke(cr);
		for (int i = 0; i < 5; i++) { bool hot = hover == H_OPT_SPEED + 20 + i; if (hot) rect(cr, lx + 1, ly + 1 + i * 20, 191, 20, 51, 153, 255); text(cr, speeds[i], lx + 6, ly + 3 + i * 20, 170, 0, hot ? 255 : 0, hot ? 255 : 0, hot ? 255 : 0); hit_add(lx, ly + 1 + i * 20, 193, 20, H_OPT_SPEED + 20 + i); } }
}

static void draw(cairo_t *cr) {
	n_hits = 0; cairo_save(cr); cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_paint(cr); cairo_restore(cr);
	if (page == PG_WELCOME) draw_welcome(cr); else if (page == PG_ADD) draw_add(cr); else if (page == PG_STYLE) draw_style(cr); else if (page == PG_BURN) draw_burn(cr); else if (page == PG_MENUTEXT) draw_menutext(cr); else if (page == PG_CUSTOM) draw_custom(cr); else if (page == PG_SLIDES) draw_slides(cr); else draw_preview_page(cr);
	if (opt_open) draw_options(cr);
	draw_dd(cr); if (sn_open) draw_savename(cr); draw_pm(cr);
}

/* ---------- actions ---------- */
static char toast_msg[160]; static uint64_t toast_until;
static void toast(const char *m) { snprintf(toast_msg, sizeof toast_msg, "%s", m); toast_until = now_ms() + 3500; dirty = true; }
static void act_add_items(void) {
	char *z = g_find_program_in_path("wayhorn-dialog"); if (!z) { toast("No file chooser is installed."); return; }
	char *argv[] = { z, "--file-selection", "--multiple", "--separator=\n", "--title=Add Items to DVD", "--file-filter=Media Files | *.jpg *.jpeg *.png *.gif *.bmp *.tif *.tiff *.webp *.mp4 *.m4v *.mov *.mkv *.webm *.avi *.wmv *.mpg *.mpeg *.3gp *.flv *.ogv *.vob", NULL };
	char *out = NULL; int st = 0; bool ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL); g_free(z);
	if (ok && st == 0 && out) for (char *l = strtok(out, "\n"); l; l = strtok(NULL, "\n")) if (l[0]) add_path(l);
	g_free(out); dirty = true;
}
static void act_remove(void) { if (sel_row < 0 || sel_row >= n_items) return; struct item *it = items[sel_row]; free(it->path); free(it->name); if (it->thumb) cairo_surface_destroy(it->thumb); if (it->pics) g_ptr_array_free(it->pics, TRUE); free(it);
	memmove(&items[sel_row], &items[sel_row + 1], sizeof *items * (n_items - sel_row - 1)); n_items--; if (sel_row >= n_items) sel_row = n_items - 1; dirty = true; }
static void act_move(int d) { int k = sel_row + d; if (sel_row < 0 || k < 0 || k >= n_items) return; struct item *t = items[k]; items[k] = items[sel_row]; items[sel_row] = t; sel_row = k; dirty = true; }
static void project_save(bool as) {
	static char last[900]; char path[900];
	if (as || !last[0]) { char *z = g_find_program_in_path("wayhorn-dialog"); if (!z) { toast("No file chooser is installed."); return; } char *argv[] = { z, "--file-selection", "--save", "--confirm-overwrite", "--filename=DVD project.msdvd", NULL }; char *out = NULL; int st = 0;
		bool ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL); g_free(z); if (!(ok && st == 0 && out)) { g_free(out); return; } out[strcspn(out, "\r\n")] = 0; snprintf(path, sizeof path, "%s", out); g_free(out); }
	else snprintf(path, sizeof path, "%s", last);
	FILE *f = fopen(path, "w"); if (!f) { toast("The project could not be saved."); return; } snprintf(last, sizeof last, "%s", path);
	fprintf(f, "wayhorn-dvdmaker-project 1\ntitle=%s\n", title); for (int i = 0; i < n_items; i++) { if (items[i]->slideshow) for (guint k = 0; k < items[i]->pics->len; k++) fprintf(f, "picture=%s\n", (char *)items[i]->pics->pdata[k]); else fprintf(f, "video=%s\n", items[i]->path); }
	fclose(f); toast("The project was saved.");
}
static void project_open(void) {
	char *z = g_find_program_in_path("wayhorn-dialog"); if (!z) { toast("No file chooser is installed."); return; } char *argv[] = { z, "--file-selection", "--file-filter=DVD projects | *.msdvd", NULL }; char *out = NULL; int st = 0;
	bool ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL); g_free(z); if (!(ok && st == 0 && out)) { g_free(out); return; } out[strcspn(out, "\r\n")] = 0;
	FILE *f = fopen(out, "r"); g_free(out); if (!f) { toast("The project could not be opened."); return; } char l[1100]; if (!fgets(l, sizeof l, f) || strncmp(l, "wayhorn-dvdmaker-project", 22)) { fclose(f); toast("This is not a DVD project file."); return; }
	items_clear(); default_title(); while (fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; if (!strncmp(l, "title=", 6)) snprintf(title, sizeof title, "%s", l + 6); else if (!strncmp(l, "picture=", 8) || !strncmp(l, "video=", 6)) add_path(strchr(l, '=') + 1); }
	fclose(f); page = PG_ADD; dirty = true;
}
static void menu_run(int id) {
	switch (id) { case MI_STDEL: style_delete(sty_ctx); break; case MI_STREN: if (sty_ctx >= 0 && sty_ctx < n_custom) { snprintf(sn_name, sizeof sn_name, "%s", cust[sty_ctx].name); sn_rename = sty_ctx; sn_open = true; focus(sn_name, sizeof sn_name, false); foc_sel = true; } break; case MI_NEW: items_clear(); default_title(); break; case MI_OPEN: project_open(); break; case MI_SAVE: project_save(false); break; case MI_SAVEAS: project_save(true); break; case MI_EXIT: running = false; break; }
	dirty = true;
}
static void opt_click(int id) {
	if (id >= H_OPT_RADIO && id < H_OPT_RADIO + 3) opt.playback = id - H_OPT_RADIO; else if (id == H_OPT_RADIO + 3 || id == H_OPT_RADIO + 4) opt.aspect = id - H_OPT_RADIO - 3; else if (id == H_OPT_RADIO + 5 || id == H_OPT_RADIO + 6) opt.format = id - H_OPT_RADIO - 5;
	else if (id == H_OPT_SPEED) opt_speed_open = !opt_speed_open; else if (id >= H_OPT_SPEED + 20 && id < H_OPT_SPEED + 25) { opt.speed = id - H_OPT_SPEED - 20; opt_speed_open = false; }
	else if (id == H_OPT_BROWSE) { char *z = g_find_program_in_path("wayhorn-dialog"); if (z) { char *argv[] = { z, "--file-selection", "--directory", NULL }; char *out = NULL; int st = 0;
			if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL) && st == 0 && out) { out[strcspn(out, "\r\n")] = 0; snprintf(opt.temp, sizeof opt.temp, "%s", out); } g_free(out); g_free(z); } }
	else if (id == H_OPT_LINK) { if (fork() == 0) { setsid(); execlp("wayhorn-help", "wayhorn-help", (char *)NULL); _exit(127); } }
	else if (id == H_OPT_OK) { cfg_save(); opt_open = false; opt_speed_open = false; } else if (id == H_OPT_CANCEL) { cfg_load(); opt_open = false; opt_speed_open = false; }
	dirty = true;
}

/* ---------- Wayland ---------- */
static struct wl_display *dpy; static struct wl_compositor *comp; static struct wl_shm *shm; static struct xdg_wm_base *wmbase; static struct wl_seat *seat;
static struct wl_pointer *pointer; static struct wl_keyboard *keyboard; static struct wl_surface *surf; static struct xdg_surface *xsurf; static struct xdg_toplevel *top; static bool configured;
static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
struct buf { void *data; size_t size; };
static void buf_release(void *d, struct wl_buffer *b) { struct buf *x = d; wl_buffer_destroy(b); munmap(x->data, x->size); free(x); }
static const struct wl_buffer_listener buf_listener = { buf_release };
static void redraw(void) {
	if (!configured || W <= 0 || H <= 0) return;
	int stride = W * 4; size_t size = (size_t)stride * H; int fd = memfd_create("wayhorn-dvdmaker", MFD_CLOEXEC); if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, W, H, stride, WL_SHM_FORMAT_ARGB8888); wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buf_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, W, H, stride); cairo_t *cr = cairo_create(cs); draw(cr);
	if (now_ms() < toast_until) { double w = ui_text_width(F, toast_msg) + 32, x = (W - w) / 2, y = H - 90; rrect(cr, x, y, w, 26, 4); col(cr, 20, 30, 48, .92); cairo_fill(cr); text(cr, toast_msg, x + 16, y + 4.5, w - 24, 0, 255, 255, 255); }
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(surf, wb, 0, 0); wl_surface_damage_buffer(surf, 0, 0, W, H); wl_surface_commit(surf); dirty = false;
}

static void settings_click(int id) {
	switch (id) {
	case X_FONT: if (!dd_press_closed) dd_open(0, page == PG_CUSTOM ? 141 : 102, 173, 254); break;
	case X_COLOR: font_col = (font_col + 1) % 8; break; case X_BOLD: font_bold = !font_bold; break; case X_ITALIC: font_italic = !font_italic; break;
	case X_FTITLE: focus(title, sizeof title, false); break; case X_FPLAY: focus(play_txt, sizeof play_txt, false); break; case X_FSCENES: focus(scenes_txt, sizeof scenes_txt, false); break;
	case X_FNOTES: focus(notes_txt, sizeof notes_txt, false); break; case X_FBODY: focus(notes_body, sizeof notes_body, true); foc_sel = false; break;
	case X_FG: focus(custom_fg, sizeof custom_fg, false); break; case X_BG: focus(custom_bg, sizeof custom_bg, false); break; case X_AUDIO: focus(custom_audio, sizeof custom_audio, false); break;
	case X_BRFG: act_browse(custom_fg, sizeof custom_fg, "Video files | *.wmv *.mp4 *.mpg *.mpeg *.avi *.mkv *.webm *.mov", "Select a foreground video"); break;
	case X_BRBG: act_browse(custom_bg, sizeof custom_bg, "Video files | *.wmv *.mp4 *.mpg *.mpeg *.avi *.mkv *.webm *.mov", "Select a background video"); break;
	case X_BRAUDIO: act_browse(custom_audio, sizeof custom_audio, "Audio files | *.mp3 *.wma *.wav *.ogg *.flac *.m4a *.aac", "Select the menu audio"); break;
	case X_BTNSTYLE: if (!dd_press_closed) dd_open(3, 141, 333, 254); break;
	case X_LEN: if (!dd_press_closed) dd_open(1, 111, 405, 69); break; case X_TRANS: if (!dd_press_closed) dd_open(2, 116, 447, 120); break;
	case X_ADDM: act_add_music(); break;
	case X_UP: if (music_sel > 0) { struct music t2 = music[music_sel]; music[music_sel] = music[music_sel - 1]; music[music_sel - 1] = t2; music_sel--; } break;
	case X_DOWN: if (music_sel >= 0 && music_sel < n_music - 1) { struct music t2 = music[music_sel]; music[music_sel] = music[music_sel + 1]; music[music_sel + 1] = t2; music_sel++; } break;
	case X_REM: if (music_sel >= 0 && music_sel < n_music) { free(music[music_sel].path); free(music[music_sel].name); memmove(&music[music_sel], &music[music_sel + 1], sizeof *music * (n_music - music_sel - 1)); n_music--; if (music_sel >= n_music) music_sel = n_music - 1; if (!n_music) slide_match = 0; slide_resecs(); } break;
	case X_PAN: slide_pan = !slide_pan; break; case X_MATCH: slide_match = !slide_match; slide_resecs(); break;
	case X_PREV: pv_return = page; pv_view = 0; pv_sel = 0; page = PG_PREVIEW; break; case X_SAVE: sn_name[0] = 0; sn_open = true; focus(sn_name, sizeof sn_name, false); foc_sel = false; break;
	case X_SN_OK: if (sn_name[0]) { if (sn_rename >= 0 && sn_rename < n_custom) { snprintf(cust[sn_rename].name, sizeof cust[sn_rename].name, "%s", sn_name); styles_rewrite(); sn_rename = -1; } else styles_save(); sn_open = false; foc_buf = NULL; } break; case X_SN_CANCEL: sn_open = false; sn_rename = -1; foc_buf = NULL; break;
	case X_APPLY: snap_free(); foc_buf = NULL; page = PG_STYLE; break;
	case X_REVERT: snap_restore(); snap_free(); foc_buf = NULL; page = PG_STYLE; break;
	}
	dirty = true;
}
static void on_press(void) {
	int id = hit_at(px, py); pressed = id;
	if (pm.open) { int i = pm_at(px, py); pm.open = false; if (i >= 0 && pm.m[i].en) menu_run(pm.m[i].id); dirty = true; return; }
	if (id != H_TITLE) title_focus = false;
	if (id == H_TITLE) title_focus = true;
	if (style_combo_open && id != H_STYCOMBO && id != H_STYCOMBO + 100) style_combo_open = false;
	dd_press_closed = false; if (dd.open && !(id >= H_XDD && id < H_XDD + 20)) { dd.open = false; dd_press_closed = true; }
	if (page == PG_MENUTEXT || page == PG_CUSTOM) { bool onfld = (id >= X_FTITLE && id <= X_FBODY) || (id >= X_FG && id <= X_AUDIO); if (!onfld && !sn_open) foc_buf = NULL; }
	if (page == PG_STYLE && id == H_STYSB) { double th, ty; sty_geom(&th, &ty);
		if (py < SL_Y + 19) style_scroll -= 40; else if (py > SL_Y + SL_H - 19) style_scroll += 40;
		else if (th > 0 && py >= ty && py < ty + th) { style_sbdrag = true; style_sb_off = py - ty; }
		else style_scroll += py < ty ? -SL_H * .9 : SL_H * .9; sty_clamp(); }
	dirty = true;
}
static void on_release(void) {
	int rel = hit_at(px, py), was = pressed; pressed = 0; style_sbdrag = false; dirty = true; if (was != rel) return;
	if (opt_open) { opt_click(rel); return; }
	if (rel >= H_XDD && rel < H_XDD + 20 && dd.open) { dd_pick(rel - H_XDD); return; }
	if (rel >= H_XMUS && rel < H_XMUS + 100 && page == PG_SLIDES) { music_sel = rel - H_XMUS; return; }
	if (page == PG_PREVIEW && rel >= X_PV && rel < X_PV + 12) { pv_click(rel - X_PV); return; }
	if (page >= PG_MENUTEXT && rel >= H_X && rel < H_X + 100) { settings_click(rel); return; }
	if (rel >= H_ROW) { sel_row = rel - H_ROW; return; }
	if (rel >= H_STYLE && rel < H_STYLE + N_STYLES) { style_sel = rel - H_STYLE; style_combo_open = false; style_apply_custom(); return; }
	if (rel == H_STYSB) return;
	switch (rel) {
	case H_FILE: menu_file(); break; case H_ADD: act_add_items(); break; case H_REMOVE: act_remove(); break; case H_UP: act_move(-1); break; case H_DOWN: act_move(1); break;
	case H_HELP: if (fork() == 0) { setsid(); execlp("wayhorn-help", "wayhorn-help", (char *)NULL); _exit(127); } break; case H_OPTIONS: opt_open = true; break;
	case H_BACK: if (page == PG_PREVIEW) page = pv_return; else if (page >= PG_MENUTEXT) settings_click(X_REVERT); else page = page == PG_STYLE ? PG_ADD : PG_WELCOME; style_combo_open = false; break; case H_CHECK: welcome_skip = !welcome_skip; break; case H_CHOOSE: skip_welcome = welcome_skip; cfg_save(); page = PG_ADD; break;
	case H_NEXT: page = PG_STYLE; sty_show(style_sel); break;
	case H_BURN: job_start(); break;
	case H_CLOSE: if (job_active && !job.done) job.cancel = true; else running = false; break;
	case H_TB2 + 0: pv_return = page; pv_view = 0; pv_sel = 0; page = PG_PREVIEW; break; case H_TB2 + 1: snap_take(); page = PG_MENUTEXT; focus(title, sizeof title, false); break; case H_TB2 + 2: snap_take(); page = PG_CUSTOM; break; case H_TB2 + 3: snap_take(); page = PG_SLIDES; music_sel = -1; break;
	case H_STYCOMBO: style_combo_open = !style_combo_open; break; case H_STYCOMBO + 100: style_combo_open = false; break; case H_CANCEL: running = false; break;
	}
}
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; hover = 0; dirty = true; }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (pm.open) { int i = pm_at(px, py); if (i != pm.hover) { pm.hover = i >= 0 ? i : -1; dirty = true; } }
	if (style_sbdrag) { double th, ty; sty_geom(&th, &ty); double avail = SL_H - 36 - th, total = N_STYLES * CARD_H + 10; if (avail > 0) { style_scroll = (py - style_sb_off - (SL_Y + 18)) / avail * (total - SL_H); sty_clamp(); } dirty = true; return; }
	int h = hit_at(px, py); if (h != hover) { hover = h; dirty = true; }
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) { (void)d; (void)p; (void)serial; (void)t;
	if (button == BTN_RIGHT && state == WL_POINTER_BUTTON_STATE_PRESSED && page == PG_STYLE && !opt_open && !sn_open) { int id = hit_at(px, py); if (id >= H_STYLE + 20 && id < H_STYLE + N_STYLES) { menu_style(id - H_STYLE - 20); dirty = true; } return; }
	if (button != BTN_LEFT) return; if (state == WL_POINTER_BUTTON_STATE_PRESSED) on_press(); else on_release(); }
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; if (a != WL_POINTER_AXIS_VERTICAL_SCROLL) return; if (dd.open && dd.n > 10) { dd.scroll += wl_fixed_to_double(v) > 0 ? 1 : -1; if (dd.scroll < 0) dd.scroll = 0; if (dd.scroll > dd.n - 10) dd.scroll = dd.n - 10; dirty = true; return; } if (page == PG_STYLE && px >= SL_X && py >= SL_Y && !opt_open) { style_scroll += wl_fixed_to_double(v) * 3; sty_clamp(); dirty = true; } }
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis, ptr_frame, ptr_axis_source, ptr_axis_stop, ptr_axis_discrete };
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) { if (xkb_st) xkb_state_unref(xkb_st); if (xkb_map) xkb_keymap_unref(xkb_map); xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS); xkb_st = xkb_map ? xkb_state_new(xkb_map) : NULL; munmap(map, size); } }
	close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)sf; (void)keys; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { kr_stop(); (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp); }
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; kr_info(r, del); }
static void key_one(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time; if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	if (pm.open) { if (sym == XKB_KEY_Escape) { pm.open = false; dirty = true; } return; }
	if (dd.open) { if (sym == XKB_KEY_Escape) { dd.open = false; dirty = true; } return; }
	if (opt_open) { if (sym == XKB_KEY_Escape) opt_click(H_OPT_CANCEL); else if (sym == XKB_KEY_Return) opt_click(H_OPT_OK); return; }
	if (page == PG_PREVIEW) { if (sym == XKB_KEY_Return) pv_activate(); else if (sym == XKB_KEY_Escape) page = pv_return; else if (sym == XKB_KEY_Left || sym == XKB_KEY_Right || sym == XKB_KEY_Up || sym == XKB_KEY_Down) pv_move(0); dirty = true; return; }
	if (foc_buf && (page == PG_MENUTEXT || page == PG_CUSTOM)) { size_t n = strlen(foc_buf);
		if (sym == XKB_KEY_BackSpace) { if (foc_sel) { foc_buf[0] = 0; foc_sel = false; } else if (n) { while (n && ((unsigned char)foc_buf[n - 1] & 0xC0) == 0x80) n--; if (n) n--; foc_buf[n] = 0; } dirty = true; return; }
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { if (sn_open) { settings_click(X_SN_OK); return; } if (foc_multi) { if (n + 1 < foc_cap) { foc_buf[n] = '\n'; foc_buf[n + 1] = 0; } } else foc_buf = NULL; dirty = true; return; }
		if (sym == XKB_KEY_Escape) { if (sn_open) { settings_click(X_SN_CANCEL); return; } foc_buf = NULL; dirty = true; return; }
		char u[8]; int l = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u); if (l > 0 && (unsigned char)u[0] >= 32 && u[0] != 127) { if (foc_sel) { foc_buf[0] = 0; n = 0; foc_sel = false; } if (n + l < foc_cap) { memcpy(foc_buf + n, u, l); foc_buf[n + l] = 0; } dirty = true; } return; }
	if (title_focus && page == PG_ADD) { size_t n = strlen(title);
		if (sym == XKB_KEY_BackSpace) { if (n) { while (n && ((unsigned char)title[n - 1] & 0xC0) == 0x80) n--; if (n) n--; title[n] = 0; } dirty = true; return; }
		if (sym == XKB_KEY_Return || sym == XKB_KEY_Escape) { title_focus = false; dirty = true; return; }
		char u[8]; int l = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u); if (l > 0 && (unsigned char)u[0] >= 32 && u[0] != 127 && n + l < sizeof title - 1) { memcpy(title + n, u, l); title[n + l] = 0; dirty = true; } return; }
	if (sym == XKB_KEY_Escape) { running = false; return; }
	if (sym == XKB_KEY_Delete && page == PG_ADD) act_remove();
	if (sym == XKB_KEY_Return) { if (page == PG_WELCOME) page = PG_ADD; dirty = true; }
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	key_one(d, k, serial, time, key, state);
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) kr_up(key); else if (foc_buf || title_focus) kr_press(xkb_map, xkb_st, key); else kr_stop();
}
static void key_again(void) { uint32_t k = kr_due(); if (k && (foc_buf || title_focus)) key_one(NULL, NULL, 0, 0, k, WL_KEYBOARD_KEY_STATE_PRESSED); else if (k) kr_stop(); }      /* held down, in a text box */
static const struct wl_keyboard_listener kb_listener = { kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat };
static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
	(void)d; if ((caps & WL_SEAT_CAPABILITY_POINTER) && !pointer) { pointer = wl_seat_get_pointer(s); wl_pointer_add_listener(pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) { keyboard = wl_seat_get_keyboard(s); wl_keyboard_add_listener(keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };
static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); configured = true; redraw(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st) { (void)d; (void)t; (void)st; (void)w; (void)h; }   /* a fixed-size wizard */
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

static bool real_burn;
static int build_cli(int argc, char **argv) {                  /* wayhorn-dvdmaker --build-iso OUT.iso [--wide] [--ntsc|--pal] [--loop|--end-menu] FILES... : no window, for tests */
	ui_init(); ui_dark_disable(true); F = ui_font; FB = ui_font_bold; default_title(); cfg_load(); const char *out = argv[2];   /* the disc's menu: drawn as it is, never dark */ setenv("WAYHORN_BURN_DEV", out, 1);
	for (int i = 3; i < argc; i++) { if (!strcmp(argv[i], "--wide")) opt.aspect = 1; else if (!strcmp(argv[i], "--ntsc")) opt.format = 0; else if (!strcmp(argv[i], "--pal")) opt.format = 1; else if (!strcmp(argv[i], "--burn")) real_burn = true; else if (!strcmp(argv[i], "--loop")) opt.playback = 2; else if (!strcmp(argv[i], "--end-menu")) opt.playback = 1;
		else if (!strcmp(argv[i], "--music") && i + 1 < argc) music_add(argv[++i]); else if (!strcmp(argv[i], "--trans") && i + 1 < argc) slide_trans = atoi(argv[++i]); else if (!strcmp(argv[i], "--style") && i + 1 < argc) style_sel = atoi(argv[++i]); else if (!strcmp(argv[i], "--bgvideo") && i + 1 < argc) snprintf(custom_bg, sizeof custom_bg, "%s", argv[++i]); else if (!strcmp(argv[i], "--menuaudio") && i + 1 < argc) snprintf(custom_audio, sizeof custom_audio, "%s", argv[++i]); else if (!strcmp(argv[i], "--nopan")) slide_pan = 0; else if (!strcmp(argv[i], "--len") && i + 1 < argc) slide_len = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--notes") && i + 1 < argc) snprintf(notes_body, sizeof notes_body, "%s", argv[++i]); else if (!strcmp(argv[i], "--font") && i + 1 < argc) snprintf(font_name, sizeof font_name, "%s", argv[++i]); else add_path(argv[i]); }
	if (real_burn) unsetenv("WAYHORN_BURN_DEV");
	job_prepare(); fprintf(stderr, "burn device: %s\n", job.burn_dev[0] ? job.burn_dev : "(none: image only)"); dvd_job_start(&job);
	while (!job.done) { usleep(300000); pthread_mutex_lock(&job.mx); fprintf(stderr, "\r[%d/%d] %s            ", job.step, job.nsteps, job.status); pthread_mutex_unlock(&job.mx); }
	fprintf(stderr, "\n%s\n", job.ok ? "done" : job.err); return job.ok ? 0 : 1;
}
int main(int argc, char **argv) {
	if (argc > 2 && !strcmp(argv[1], "--build-iso")) return build_cli(argc, argv);
	ui_init(); ui_dark_text(true); signal(SIGPIPE, SIG_IGN); F = ui_font; FB = ui_font_bold; xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS); default_title(); cfg_load(); styles_load();
	if (getenv("WAYHORN_DVD_STYLE")) style_sel = atoi(getenv("WAYHORN_DVD_STYLE")) % N_STYLES;
	if (!getenv("WAYHORN_DVD_WELCOME") && skip_welcome) page = PG_ADD;
	for (int i = 1; i < argc; i++) add_path(argv[i]);
	if (n_items) page = PG_ADD;
	dpy = wl_display_connect(NULL); if (!dpy) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(dpy); wl_registry_add_listener(reg, &reg_listener, NULL); wl_display_roundtrip(dpy);
	if (!comp || !shm || !wmbase) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(wmbase, &wm_listener, NULL);
	surf = wl_compositor_create_surface(comp); xsurf = xdg_wm_base_get_xdg_surface(wmbase, surf); xdg_surface_add_listener(xsurf, &xs_listener, NULL);
	top = xdg_surface_get_toplevel(xsurf); xdg_toplevel_add_listener(top, &top_listener, NULL); xdg_toplevel_set_title(top, "Wayhorn DVD Maker"); xdg_toplevel_set_app_id(top, "wayhorn-dvdmaker");
	xdg_toplevel_set_min_size(top, CW, CH); xdg_toplevel_set_max_size(top, CW, CH); wl_surface_commit(surf);
	uint64_t next = now_ms() + 300;
	while (running) {
		wl_display_flush(dpy); if (!wl_loop_prepare(dpy)) break;
		int wait = (int)(next - now_ms()); if (wait < 0) wait = 0; struct pollfd pf = { wl_display_get_fd(dpy), POLLIN, 0 };
		if (poll(&pf, 1, kr_wait(wait)) > 0 && (pf.revents & POLLIN)) { if (wl_display_read_events(dpy) < 0) break; } else wl_display_cancel_read(dpy);
		if (wl_display_dispatch_pending(dpy) < 0) break;
		key_again();
		while (g_main_context_iteration(NULL, FALSE)) {}
		if (now_ms() >= next) { next = now_ms() + 300; tb_progress("wayhorn-dvdmaker", "", job_active && !job.done && job.nsteps > 0 ? (double)job.step / job.nsteps : -1); if (title_focus || foc_buf || (job_active && page == PG_BURN) || now_ms() < toast_until + 400) dirty = true; }
		if (dirty) redraw();
	}
	return 0;
}
