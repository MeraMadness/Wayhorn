/* dvdbuild: turns a list of titles (videos and one picture slide show) into a DVD-Video disc image, in a background thread.
 * Steps: ffmpeg encodes every title to MPEG-2 / AC-3, cairo draws the menus (Play, Scenes pages), ffmpeg makes the menu movies,
 * spumux adds the button highlights, dvdauthor builds VIDEO_TS, mkisofs makes the ISO, and (optionally) xorriso writes it to the drive. */
#define _GNU_SOURCE
#include "dvdbuild.h"

#include <cairo.h>
#include <fcntl.h>
#include <glib.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "dvdstyle.h"
#include "ui.h"

#define MENU_SECS 8
static const char *Fgeorgia = "Georgia 30";

static void setstatus(struct dvd_job *j, const char *fmt, ...) {
	va_list ap; va_start(ap, fmt); pthread_mutex_lock(&j->mx); vsnprintf(j->status, sizeof j->status, fmt, ap); pthread_mutex_unlock(&j->mx); va_end(ap);
}
static void fail(struct dvd_job *j, const char *msg) { pthread_mutex_lock(&j->mx); snprintf(j->err, sizeof j->err, "%s", msg); pthread_mutex_unlock(&j->mx); }
static void mkdir_p(const char *path) {
	char t[1100]; snprintf(t, sizeof t, "%s", path);
	for (char *p = t + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(t, 0755); *p = '/'; }
	mkdir(t, 0755);
}

/* ---------- running programs (cancellable, output to a log) ---------- */
static char log_path[1100];
static void child_setup(gpointer ud) {
	(void)ud; int fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND, 0644); if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); close(fd); }
	int nul = open("/dev/null", O_RDONLY); if (nul >= 0) { dup2(nul, 0); close(nul); }
}
static bool run(struct dvd_job *j, char **argv) {
	char **env = g_get_environ(); env = g_environ_setenv(env, "VIDEO_FORMAT", j->ntsc ? "NTSC" : "PAL", TRUE); env = g_environ_setenv(env, "XDG_CONFIG_HOME", g_get_user_config_dir(), TRUE);
	GPid pid; GError *e = NULL;
	if (!g_spawn_async(NULL, argv, env, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD, child_setup, NULL, &pid, &e)) { if (e) g_error_free(e); g_strfreev(env); fail(j, "A program needed to make the disc could not be started."); return false; }
	g_strfreev(env); int st = 0;
	for (;;) { pid_t r = waitpid(pid, &st, WNOHANG); if (r == pid) break; if (r < 0) { st = -1; break; } if (j->cancel) { kill(pid, SIGTERM); waitpid(pid, &st, 0); fail(j, "Cancelled."); return false; } usleep(80000); }
	if (st != 0) { char b[200]; snprintf(b, sizeof b, "%s failed.", argv[0]); fail(j, b); return false; }
	return true;
}
static bool run_sh(struct dvd_job *j, const char *cmd) { char *argv[] = { "sh", "-c", (char *)cmd, NULL }; return run(j, argv); }
static void step(struct dvd_job *j) { j->step++; }

/* ---------- encoding ---------- */
static bool has_audio(const char *path) {
	char *argv[] = { "ffprobe", "-v", "error", "-select_streams", "a", "-show_entries", "stream=index", "-of", "csv=p=0", (char *)path, NULL }; char *out = NULL; int st = 0; bool r = false;
	if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL) && st == 0 && out && out[0] >= '0' && out[0] <= '9') r = true; g_free(out); return r;
}
static void dims(struct dvd_job *j, int *w, int *h, const char **fps, const char **sar) {
	*w = 720; *h = j->ntsc ? 480 : 576; *fps = j->ntsc ? "30000/1001" : "25";
	if (j->ntsc) *sar = j->wide ? "32/27" : "8/9"; else *sar = j->wide ? "64/45" : "16/15";
}
static char *vf_fit(struct dvd_job *j) {
	int w, h; const char *fps, *sar; dims(j, &w, &h, &fps, &sar); double dar = j->wide ? 16.0 / 9 : 4.0 / 3;
	return g_strdup_printf("scale=w='if(gte(dar,%.5f),%d,trunc(%d*dar/%.5f/2)*2)':h='if(gte(dar,%.5f),trunc(%d*%.5f/dar/2)*2,%d)',pad=%d:%d:(ow-iw)/2:(oh-ih)/2:black,setsar=%s,fps=%s,format=yuv420p", dar, w, w, dar, dar, h, dar, h, w, h, sar, fps);
}
static char *vf_fit_only(struct dvd_job *j) {                 /* the same fit, as plain square-pixel storage frames (for the slide show's PNGs) */
	int w, h; const char *fps, *sar; dims(j, &w, &h, &fps, &sar); double dar = j->wide ? 16.0 / 9 : 4.0 / 3; (void)fps; (void)sar;
	return g_strdup_printf("scale=w='if(gte(dar,%.5f),%d,trunc(%d*dar/%.5f/2)*2)':h='if(gte(dar,%.5f),trunc(%d*%.5f/dar/2)*2,%d)',pad=%d:%d:(ow-iw)/2:(oh-ih)/2:black,setsar=1,format=rgb24", dar, w, w, dar, dar, h, dar, h, w, h);
}
static int vbitrate(struct dvd_job *j) {                    /* spread about 4.2 GB over the whole disc, 1.5 .. 7 Mbit/s */
	int secs = 0; for (int i = 0; i < j->ntitles; i++) secs += j->titles[i].secs; if (secs < 1) secs = 1;
	double kb = (4.2e9 * 8 / secs) / 1000.0 - 192 - 40; if (kb > 7000) kb = 7000; if (kb < 1500) kb = 1500; return (int)kb;
}
static bool encode_args(struct dvd_job *j, char **in_args_pre, const char *src_for_audio, const char *out, bool silent_audio, int limit, bool prefit) {
	char *vf = vf_fit(j); if (prefit) { int w0, h0; const char *fps0, *sar0; dims(j, &w0, &h0, &fps0, &sar0); g_free(vf); vf = g_strdup_printf("setsar=%s,fps=%s,format=yuv420p", sar0, fps0); } int w, h; const char *fps, *sar; dims(j, &w, &h, &fps, &sar); (void)w; (void)h; (void)sar;
	char vb[32], mr[32], bs[32]; snprintf(vb, sizeof vb, "%dk", vbitrate(j)); snprintf(mr, sizeof mr, "%dk", vbitrate(j) + 1500 > 9000 ? 9000 : vbitrate(j) + 1500); snprintf(bs, sizeof bs, "1835k");
	GPtrArray *a = g_ptr_array_new(); g_ptr_array_add(a, "ffmpeg"); g_ptr_array_add(a, "-y"); g_ptr_array_add(a, "-loglevel"); g_ptr_array_add(a, "error");
	for (char **p = in_args_pre; *p; p++) g_ptr_array_add(a, *p);
	if (silent_audio) { g_ptr_array_add(a, "-f"); g_ptr_array_add(a, "lavfi"); g_ptr_array_add(a, "-i"); g_ptr_array_add(a, "anullsrc=channel_layout=stereo:sample_rate=48000"); }
	g_ptr_array_add(a, "-map"); g_ptr_array_add(a, "0:v:0"); g_ptr_array_add(a, "-map"); g_ptr_array_add(a, silent_audio ? "1:a:0" : "0:a:0?");
	if (silent_audio) { g_ptr_array_add(a, "-shortest"); }
	g_ptr_array_add(a, "-vf"); g_ptr_array_add(a, vf); g_ptr_array_add(a, "-c:v"); g_ptr_array_add(a, "mpeg2video"); g_ptr_array_add(a, "-b:v"); g_ptr_array_add(a, vb); g_ptr_array_add(a, "-maxrate"); g_ptr_array_add(a, mr); g_ptr_array_add(a, "-bufsize"); g_ptr_array_add(a, bs);
	g_ptr_array_add(a, "-g"); g_ptr_array_add(a, j->ntsc ? "18" : "15"); g_ptr_array_add(a, "-bf"); g_ptr_array_add(a, "2"); g_ptr_array_add(a, "-aspect"); g_ptr_array_add(a, j->wide ? "16:9" : "4:3");
	g_ptr_array_add(a, "-c:a"); g_ptr_array_add(a, "ac3"); g_ptr_array_add(a, "-b:a"); g_ptr_array_add(a, "192k"); g_ptr_array_add(a, "-ar"); g_ptr_array_add(a, "48000"); g_ptr_array_add(a, "-ac"); g_ptr_array_add(a, "2");
	char lim[16]; if (limit > 0) { snprintf(lim, sizeof lim, "%d", limit); g_ptr_array_add(a, "-t"); g_ptr_array_add(a, lim); }
	g_ptr_array_add(a, "-f"); g_ptr_array_add(a, "dvd"); g_ptr_array_add(a, (char *)out); g_ptr_array_add(a, NULL); (void)src_for_audio;
	bool ok = run(j, (char **)a->pdata); g_ptr_array_free(a, TRUE); g_free(vf); return ok;
}
/* Slide show with a soundtrack, pan and zoom and real transitions: one looped input per picture (zoompan), joined with xfade. Above 80 pictures the
 * filter graph gets too big, so those shows fall back to plain cuts without motion (the music is still used). */
static const char *xfade_name(int tr, int k) {
	static const char *rnd[] = { "fade", "dissolve", "pixelize", "circleopen", "slideleft", "wipeleft", "hlslice", "radial" };
	switch (tr) { case 0: return "fade"; case 2: return "dissolve"; case 3: return "hlslice"; case 4: return "circleopen"; case 5: return "slideleft"; case 6: return "pixelize"; case 8: return "wipeleft"; case 7: return rnd[(k * 5 + 3) % 8]; default: return "fade"; }
}
static bool make_music(struct dvd_job *j, char *wav, size_t n) {          /* all songs as one 48 kHz stereo file */
	if (j->nmusic <= 0) return false; snprintf(wav, n, "%s/music.wav", j->workdir);
	GPtrArray *a = g_ptr_array_new(); g_ptr_array_add(a, "ffmpeg"); g_ptr_array_add(a, "-y"); g_ptr_array_add(a, "-loglevel"); g_ptr_array_add(a, "error");
	for (int k = 0; k < j->nmusic; k++) { g_ptr_array_add(a, "-i"); g_ptr_array_add(a, j->music[k]); }
	GString *fc = g_string_new(NULL); for (int k = 0; k < j->nmusic; k++) g_string_append_printf(fc, "[%d:a:0]aresample=48000,aformat=channel_layouts=stereo[a%d];", k, k);
	for (int k = 0; k < j->nmusic; k++) g_string_append_printf(fc, "[a%d]", k); g_string_append_printf(fc, "concat=n=%d:v=0:a=1[m]", j->nmusic);
	g_ptr_array_add(a, "-filter_complex"); g_ptr_array_add(a, fc->str); g_ptr_array_add(a, "-map"); g_ptr_array_add(a, "[m]"); g_ptr_array_add(a, wav); g_ptr_array_add(a, NULL);
	bool ok = run(j, (char **)a->pdata); g_ptr_array_free(a, TRUE); g_string_free(fc, TRUE); return ok;
}
static bool encode_slides_fx(struct dvd_job *j, struct dvd_title *t, char **norm, const char *out, int per) {
	int w, h; const char *fps, *sar; dims(j, &w, &h, &fps, &sar); int n = t->nfiles; bool cut = j->transition == 1; double tr = cut ? 0 : 1.0; if (tr > per / 2.0) tr = per / 2.0;
	int fr = j->ntsc ? 30 : 25; char wav[1100] = ""; bool music = make_music(j, wav, sizeof wav); if (j->nmusic > 0 && !music) return false;
	GPtrArray *a = g_ptr_array_new(); g_ptr_array_add(a, "ffmpeg"); g_ptr_array_add(a, "-y"); g_ptr_array_add(a, "-loglevel"); g_ptr_array_add(a, "error"); GPtrArray *own = g_ptr_array_new_with_free_func(g_free);
	for (int k = 0; k < n; k++) { char *d = g_strdup_printf("%.3f", per + tr); g_ptr_array_add(own, d); g_ptr_array_add(a, "-loop"); g_ptr_array_add(a, "1"); g_ptr_array_add(a, "-framerate"); g_ptr_array_add(a, j->ntsc ? "30000/1001" : "25"); g_ptr_array_add(a, "-t"); g_ptr_array_add(a, d); g_ptr_array_add(a, "-i"); g_ptr_array_add(a, norm[k]); }
	if (music) { g_ptr_array_add(a, "-stream_loop"); g_ptr_array_add(a, "-1"); g_ptr_array_add(a, "-i"); g_ptr_array_add(a, wav); } else { g_ptr_array_add(a, "-f"); g_ptr_array_add(a, "lavfi"); g_ptr_array_add(a, "-i"); g_ptr_array_add(a, "anullsrc=channel_layout=stereo:sample_rate=48000"); }
	GString *fc = g_string_new(NULL); int frames = (int)((per + tr) * fr + .5); const char *ssar = sar;
	for (int k = 0; k < n; k++) {
		if (j->panzoom) { bool zin = (k & 1) == 0; g_string_append_printf(fc, "[%d:v]scale=%d:%d,zoompan=z='%s':x='iw/2-(iw/zoom/2)':y='ih/2-(ih/zoom/2)':d=%d:s=%dx%d:fps=%d,setsar=%s,format=yuv420p[v%d];", k, w * 2, h * 2, zin ? "min(1.0+on*0.00035,1.15)" : "max(1.15-on*0.00035,1.0)", frames, w, h, fr, ssar, k); }
		else g_string_append_printf(fc, "[%d:v]scale=%d:%d,setsar=%s,fps=%d,format=yuv420p[v%d];", k, w, h, ssar, fr, k); }
	if (n == 1) g_string_append(fc, "[v0]null[v]");
	else if (cut) { for (int k = 0; k < n; k++) g_string_append_printf(fc, "[v%d]trim=duration=%d,setpts=PTS-STARTPTS[t%d];", k, per, k); for (int k = 0; k < n; k++) g_string_append_printf(fc, "[t%d]", k); g_string_append_printf(fc, "concat=n=%d:v=1:a=0[v]", n); }
	else { const char *prev = "v0"; char cur[16]; for (int k = 1; k < n; k++) { snprintf(cur, sizeof cur, k == n - 1 ? "v" : "x%d", k); g_string_append_printf(fc, "[%s][v%d]xfade=transition=%s:duration=%.2f:offset=%.2f[%s]%s", prev, k, xfade_name(j->transition, k), tr, (double)(k * per), cur, k == n - 1 ? "" : ";"); static char keep[64][16]; snprintf(keep[k & 63], 16, "x%d", k); prev = keep[k & 63]; } }
	char tot[16]; snprintf(tot, sizeof tot, "%d", per * n); char vb[32], mr[32]; snprintf(vb, sizeof vb, "%dk", vbitrate(j)); snprintf(mr, sizeof mr, "%dk", vbitrate(j) + 1500 > 9000 ? 9000 : vbitrate(j) + 1500);
	g_ptr_array_add(a, "-filter_complex"); g_ptr_array_add(a, fc->str); g_ptr_array_add(a, "-map"); g_ptr_array_add(a, "[v]"); g_ptr_array_add(a, "-map"); char am[16]; snprintf(am, sizeof am, "%d:a:0", n); g_ptr_array_add(a, am);
	if (music) { g_ptr_array_add(a, "-af"); static char af[64]; snprintf(af, sizeof af, "afade=t=out:st=%d:d=2", per * n > 2 ? per * n - 2 : 0); g_ptr_array_add(a, af); }
	g_ptr_array_add(a, "-t"); g_ptr_array_add(a, tot); g_ptr_array_add(a, "-c:v"); g_ptr_array_add(a, "mpeg2video"); g_ptr_array_add(a, "-b:v"); g_ptr_array_add(a, vb); g_ptr_array_add(a, "-maxrate"); g_ptr_array_add(a, mr); g_ptr_array_add(a, "-bufsize"); g_ptr_array_add(a, "1835k");
	g_ptr_array_add(a, "-g"); g_ptr_array_add(a, j->ntsc ? "18" : "15"); g_ptr_array_add(a, "-bf"); g_ptr_array_add(a, "2"); g_ptr_array_add(a, "-aspect"); g_ptr_array_add(a, j->wide ? "16:9" : "4:3");
	g_ptr_array_add(a, "-c:a"); g_ptr_array_add(a, "ac3"); g_ptr_array_add(a, "-b:a"); g_ptr_array_add(a, "192k"); g_ptr_array_add(a, "-ar"); g_ptr_array_add(a, "48000"); g_ptr_array_add(a, "-ac"); g_ptr_array_add(a, "2");
	g_ptr_array_add(a, "-f"); g_ptr_array_add(a, "dvd"); g_ptr_array_add(a, (char *)out); g_ptr_array_add(a, NULL);
	bool ok = run(j, (char **)a->pdata); g_ptr_array_free(a, TRUE); g_ptr_array_free(own, TRUE); g_string_free(fc, TRUE); return ok;
}
static bool encode_title(struct dvd_job *j, int i, const char *out) {
	struct dvd_title *t = &j->titles[i];
	if (!t->slideshow) { char *pre[] = { "-i", t->files[0], NULL }; return encode_args(j, pre, t->files[0], out, !has_audio(t->files[0]), 0, false); }
	char **norm = calloc(t->nfiles, sizeof *norm);                                   /* every picture as a PNG first: the concat list needs one codec, and this applies the camera's rotation */
	for (int k = 0; k < t->nfiles; k++) { norm[k] = g_strdup_printf("%s/slide%d_%d.png", j->workdir, i, k); char *fit = vf_fit_only(j); char *argv[] = { "ffmpeg", "-y", "-loglevel", "error", "-i", t->files[k], "-frames:v", "1", "-vf", fit, norm[k], NULL }; bool okk = run(j, argv); g_free(fit);
		if (!okk) { for (int q = 0; q <= k; q++) g_free(norm[q]); free(norm); return false; } }
	int per0 = j->slide_secs > 0 ? j->slide_secs : 7;
	if (t->nfiles <= 80 && (j->nmusic > 0 || j->panzoom || j->transition != 1)) { bool r0 = encode_slides_fx(j, t, norm, out, per0); for (int k = 0; k < t->nfiles; k++) g_free(norm[k]); free(norm); return r0; }
	char lst[1100]; snprintf(lst, sizeof lst, "%s/slides%d.txt", j->workdir, i); FILE *f = fopen(lst, "w"); if (!f) { fail(j, "Could not write to the temporary folder."); return false; }
	int per = j->slide_secs > 0 ? j->slide_secs : 7;
	for (int k = 0; k < t->nfiles; k++) { char *q = g_strdelimit(g_strdup(norm[k]), "\n", ' '); GString *e = g_string_new(NULL); for (const char *c = q; *c; c++) { if (*c == '\'') g_string_append(e, "'\\''"); else g_string_append_c(e, *c); }
		fprintf(f, "file '%s'\nduration %d\n", e->str, per); g_string_free(e, TRUE); g_free(q); }
	{ GString *e = g_string_new(NULL); for (const char *c = norm[t->nfiles - 1]; *c; c++) { if (*c == '\'') g_string_append(e, "'\\''"); else g_string_append_c(e, *c); } fprintf(f, "file '%s'\n", e->str); g_string_free(e, TRUE); }
	fclose(f);
	char *pre[] = { "-f", "concat", "-safe", "0", "-i", lst, NULL }; bool r = encode_args(j, pre, NULL, out, true, per * t->nfiles, true); for (int k = 0; k < t->nfiles; k++) g_free(norm[k]); free(norm); return r;
}

/* ---------- menus ---------- */
static const char *jfont(struct dvd_job *j, char *b, size_t n, int sz) { snprintf(b, n, "%s%s%s %d", j->font[0] ? j->font : "Segoe UI", j->bold ? " Bold" : "", j->italic ? " Italic" : "", sz); return b; }
static cairo_surface_t *load_png(const char *p) { cairo_surface_t *s = cairo_image_surface_create_from_png(p); if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; } return s; }
static void draw_cover(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double h) {
	cairo_save(cr); cairo_rectangle(cr, x, y, w, h); cairo_clip(cr);
	if (s) { double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s), k = fmax(w / iw, h / ih); cairo_translate(cr, x + (w - iw * k) / 2, y + (h - ih * k) / 2); cairo_scale(cr, k, k); cairo_set_source_surface(cr, s, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); }
	else { cairo_set_source_rgb(cr, .12, .14, .2); cairo_paint(cr); }
	cairo_restore(cr);
}
struct btn { int x0, y0, x1, y1; char action[60]; };
struct menu { struct btn b[16]; int n; };
static void add_btn(struct menu *m, int x0, int y0, int x1, int y1, const char *action) { if (m->n >= 16) return; struct btn *b = &m->b[m->n++]; y0 += 4; y1 += 6;   /* players draw the button overlay about 4 px higher than the picture suggests (seen in VLC on a real disc) */
	b->x0 = x0 & ~1; b->y0 = y0 & ~1; b->x1 = x1 | 1; b->y1 = y1 & ~1; snprintf(b->action, sizeof b->action, "%s", action); }
static void write_hl(const char *dir, int idx, struct menu *m, int W, int H) {          /* two 3-colour PNGs: the highlighted and the selected outline of every button */
	for (int k = 0; k < 2; k++) {
		cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H); cairo_t *cr = cairo_create(s); cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_paint(cr); cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		if (k == 0) cairo_set_source_rgba(cr, 1, 0.85, 0.2, 1); else cairo_set_source_rgba(cr, 0.2, 0.8, 1, 1);
		cairo_set_line_width(cr, 4);
		for (int i = 0; i < m->n; i++) { struct btn *b = &m->b[i]; if (k == 1 || 1) { cairo_rectangle(cr, b->x0 + 2, b->y0 + 2, b->x1 - b->x0 - 3, b->y1 - b->y0 - 3); cairo_stroke(cr); } }
		cairo_destroy(cr); char p[1100]; snprintf(p, sizeof p, "%s/%s%d.png", dir, k == 0 ? "hl" : "sel", idx); cairo_surface_write_to_png(s, p); cairo_surface_destroy(s);
	}
}
/* the background video of a menu: the user's own, else the one the style ships (Baby Boy 0, Highlights 5, Performance 8, Rolling Hills 12), else none. kind: 0 main, 1 scenes, 2 notes */
static const char *menu_video(struct dvd_job *j, int kind, char *buf, size_t n) {
	if (j->bgvideo[0]) return j->bgvideo;
	static const struct { int style; const char *name; } sv[] = { { 0, "babyboy" }, { 5, "highlights" }, { 8, "performance" }, { 12, "hills" } };
	for (unsigned i = 0; i < sizeof sv / sizeof *sv; i++) if (sv[i].style == j->style) { snprintf(buf, n, "%s/dvd/wmv/%s_%s%s.wmv", ui_assets_dir(), sv[i].name, kind == 0 ? "main" : kind == 1 ? "scenes" : "notes", j->ntsc ? "" : "_pal"); return access(buf, R_OK) == 0 ? buf : NULL; }
	return NULL;
}
static void draw_main_menu(struct dvd_job *j, const char *bgpng, int W, int H, const char *out, struct menu *m, bool have_scenes, bool have_notes, char thumbs[][1100]) {
	char mvb[1100]; const char *mv = menu_video(j, 0, mvb, sizeof mvb); cairo_surface_t *s = cairo_image_surface_create(mv ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, W, H); cairo_t *cr = cairo_create(s); dvd_style_overlay(mv != NULL); cairo_surface_t *bgs[3]; int nbg = 0; bgs[nbg] = load_png(bgpng); if (bgs[nbg]) nbg++; for (int q = 1; q < j->ntitles && nbg < 3; q++) { bgs[nbg] = load_png(thumbs[q]); if (bgs[nbg]) nbg++; } if (nbg == 1 && j->ntitles >= 1) { cairo_surface_t *t0 = load_png(thumbs[0]); if (t0) { bgs[nbg++] = t0; } }
	if (!mv) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr); }
	double bw = j->wide ? W * .75 : W, bx0 = (W - bw) / 2;                          /* the 4:3 menu sits in the middle of a 16:9 frame, like the Preview */
	cairo_save(cr); cairo_translate(cr, bx0, 0); cairo_scale(cr, bw / 640.0, H / 480.0);
	struct sty_btn bt[3]; int nb = dvd_style_main(cr, j->style, bgs, nbg, j->label, j->play_txt[0] ? j->play_txt : "Play", j->scenes_txt[0] ? j->scenes_txt : "Scenes", j->notes_txt[0] ? j->notes_txt : "Notes", have_scenes, have_notes, j->font, j->bold, j->italic, j->fg, bt);
	cairo_restore(cr); for (int q = 0; q < nbg; q++) cairo_surface_destroy(bgs[q]);
	static const char *act[3] = { "jump title 1;", "jump pgc 2;", "jump pgc 99;" };
	for (int i = 0; i < nb; i++) add_btn(m, (int)(bx0 + bt[i].x0 * bw / 640), (int)(bt[i].y0 * H / 480), (int)(bx0 + bt[i].x1 * bw / 640), (int)(bt[i].y1 * H / 480), act[bt[i].kind]);
	cairo_destroy(cr); dvd_style_overlay(false); cairo_surface_write_to_png(s, out); cairo_surface_destroy(s);
}
static void draw_notes_menu(struct dvd_job *j, const char *bgpng, int W, int H, const char *out, struct menu *m, char thumbs[][1100]) {
	char mvb[1100]; const char *mv = menu_video(j, 2, mvb, sizeof mvb); cairo_surface_t *s = cairo_image_surface_create(mv ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, W, H); cairo_t *cr = cairo_create(s); dvd_style_overlay(mv != NULL);
	cairo_surface_t *bgs[3]; int nbg = 0; bgs[nbg] = load_png(bgpng); if (bgs[nbg]) nbg++; for (int q = 1; q < j->ntitles && nbg < 3; q++) { bgs[nbg] = load_png(thumbs[q]); if (bgs[nbg]) nbg++; }
	if (!mv) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr); } double bw = j->wide ? W * .75 : W, bx0 = (W - bw) / 2;
	cairo_save(cr); cairo_translate(cr, bx0, 0); cairo_scale(cr, bw / 640.0, H / 480.0);
	struct sty_btn bt[2]; int nb = dvd_style_notes(cr, j->style, bgs, nbg, j->notes_txt[0] ? j->notes_txt : "Notes", j->notes_body, j->font, j->bold, j->italic, j->fg, bt); cairo_restore(cr);
	for (int i = 0; i < nb; i++) add_btn(m, (int)(bx0 + bt[i].x0 * bw / 640), (int)(bt[i].y0 * H / 480), (int)(bx0 + bt[i].x1 * bw / 640), (int)(bt[i].y1 * H / 480), "jump pgc 1;");
	for (int q = 0; q < nbg; q++) cairo_surface_destroy(bgs[q]);
	cairo_destroy(cr); dvd_style_overlay(false); cairo_surface_write_to_png(s, out); cairo_surface_destroy(s);
}
static void draw_scenes_menu(struct dvd_job *j, const char *bgpng, int W, int H, const char *out, struct menu *m, int page, int perpage, int menu_base, char thumbs[][1100]) {
	char mvb[1100]; const char *mv = menu_video(j, 1, mvb, sizeof mvb); cairo_surface_t *s = cairo_image_surface_create(mv ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, W, H); cairo_t *cr = cairo_create(s); dvd_style_overlay(mv != NULL);
	cairo_surface_t *bgs[3]; int nbg = 0; bgs[nbg] = load_png(bgpng); if (bgs[nbg]) nbg++; for (int q = 1; q < j->ntitles && nbg < 3; q++) { bgs[nbg] = load_png(thumbs[q]); if (bgs[nbg]) nbg++; }
	int first = page * perpage, nt = 0; cairo_surface_t *tiles[6]; const char *names[6];
	for (int i = 0; i < perpage && first + i < j->ntitles; i++) { tiles[nt] = load_png(thumbs[first + i]); names[nt] = j->titles[first + i].name; nt++; }
	int pages = (j->ntitles + perpage - 1) / perpage;
	if (!mv) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr); } double bw = j->wide ? W * .75 : W, bx0 = (W - bw) / 2;
	cairo_save(cr); cairo_translate(cr, bx0, 0); cairo_scale(cr, bw / 640.0, H / 480.0);
	struct sty_btn bt[10]; int nb = dvd_style_scenes(cr, j->style, j->btn, bgs, nbg, j->scenes_txt[0] ? j->scenes_txt : "Scenes", tiles, names, nt, page > 0, page + 1 < pages, j->font, j->bold, j->italic, j->fg, bt);
	cairo_restore(cr);
	for (int i = 0; i < nb; i++) { char act[40]; int k = bt[i].kind;
		if (k >= 10) snprintf(act, sizeof act, "jump title %d;", first + k - 10 + 1); else if (k == 3) snprintf(act, sizeof act, "jump pgc %d;", menu_base + page - 1); else if (k == 4) snprintf(act, sizeof act, "jump pgc 1;"); else snprintf(act, sizeof act, "jump pgc %d;", menu_base + page + 1);
		add_btn(m, (int)(bx0 + bt[i].x0 * bw / 640), (int)(bt[i].y0 * H / 480), (int)(bx0 + bt[i].x1 * bw / 640), (int)(bt[i].y1 * H / 480), act); }
	for (int q = 0; q < nbg; q++) cairo_surface_destroy(bgs[q]); for (int q = 0; q < nt; q++) if (tiles[q]) cairo_surface_destroy(tiles[q]);
	cairo_destroy(cr); dvd_style_overlay(false); cairo_surface_write_to_png(s, out); cairo_surface_destroy(s);
}
static bool make_menu_vob(struct dvd_job *j, int idx, struct menu *m, const char *png, int W, int H, int kind) {
	char mvb[1100]; const char *mv = menu_video(j, kind, mvb, sizeof mvb);
	char dir[1000]; snprintf(dir, sizeof dir, "%s", j->workdir); write_hl(dir, idx, m, W, H);
	const char *fps = j->ntsc ? "30000/1001" : "25"; char mpg[1100], spu[1100], xml[1100], cmd[4000];
	snprintf(mpg, sizeof mpg, "%s/menu%d.mpg", dir, idx); snprintf(spu, sizeof spu, "%s/menu%d_spu.mpg", dir, idx); snprintf(xml, sizeof xml, "%s/spu%d.xml", dir, idx);
	char secs[8]; snprintf(secs, sizeof secs, "%d", MENU_SECS);
	bool ok;
	if (mv || j->menu_audio[0]) {                                                  /* a video underneath (menu elements overlaid) and/or the menu music */
		char vf[900]; const char *sar = j->ntsc ? (j->wide ? "32/27" : "8/9") : (j->wide ? "64/45" : "16/15"); char secs2[8]; snprintf(secs2, sizeof secs2, "%d", mv ? 20 : MENU_SECS); bool vid_audio = mv && !j->menu_audio[0] && has_audio(mv);
		GPtrArray *a = g_ptr_array_new(); g_ptr_array_add(a, "ffmpeg"); g_ptr_array_add(a, "-y"); g_ptr_array_add(a, "-loglevel"); g_ptr_array_add(a, "error");
		if (mv) { g_ptr_array_add(a, "-stream_loop"); g_ptr_array_add(a, "-1"); g_ptr_array_add(a, "-i"); g_ptr_array_add(a, (char *)mv); } else { g_ptr_array_add(a, "-f"); g_ptr_array_add(a, "lavfi"); g_ptr_array_add(a, "-i"); g_ptr_array_add(a, "color=c=black:s=720x480:r=25"); }
		g_ptr_array_add(a, "-loop"); g_ptr_array_add(a, "1"); g_ptr_array_add(a, "-framerate"); g_ptr_array_add(a, (char *)fps); g_ptr_array_add(a, "-i"); g_ptr_array_add(a, (char *)png);
		if (j->menu_audio[0]) { g_ptr_array_add(a, "-stream_loop"); g_ptr_array_add(a, "-1"); g_ptr_array_add(a, "-i"); g_ptr_array_add(a, j->menu_audio); } else { g_ptr_array_add(a, "-f"); g_ptr_array_add(a, "lavfi"); g_ptr_array_add(a, "-i"); g_ptr_array_add(a, "anullsrc=channel_layout=stereo:sample_rate=48000"); }
		double dar = j->wide ? 16.0 / 9 : 4.0 / 3;
		snprintf(vf, sizeof vf, "[0:v]%sscale=w='if(gte(dar,%.5f),%d,trunc(%d*dar/%.5f/2)*2)':h='if(gte(dar,%.5f),trunc(%d*%.5f/dar/2)*2,%d)',pad=%d:%d:(ow-iw)/2:(oh-ih)/2:black,setsar=1,fps=%s,format=yuva420p[b];[1:v]scale=%d:%d,format=yuva420p[o];[b][o]overlay,setsar=%s,format=yuv420p[v]", (mv && mv != j->bgvideo) ? "setdar=4/3," : "", dar, W, W, dar, dar, H, dar, H, W, H, fps, W, H, sar);
		g_ptr_array_add(a, "-filter_complex"); g_ptr_array_add(a, vf); g_ptr_array_add(a, "-map"); g_ptr_array_add(a, "[v]"); g_ptr_array_add(a, "-map"); g_ptr_array_add(a, vid_audio ? "0:a:0" : "2:a:0"); g_ptr_array_add(a, "-t"); g_ptr_array_add(a, secs2);
		const char *tail[] = { "-c:v", "mpeg2video", "-b:v", "4000k", "-maxrate", "6000k", "-bufsize", "1835k", "-g", "12", "-aspect", j->wide ? "16:9" : "4:3", "-c:a", "ac3", "-b:a", "128k", "-ar", "48000", "-ac", "2", "-f", "dvd", mpg, NULL };
		for (const char **q = tail; *q; q++) g_ptr_array_add(a, (char *)*q); g_ptr_array_add(a, NULL); ok = run(j, (char **)a->pdata); g_ptr_array_free(a, TRUE); if (!ok) return false;
	} else {
		char *argv[] = { "ffmpeg", "-y", "-loglevel", "error", "-loop", "1", "-framerate", (char *)fps, "-i", (char *)png, "-f", "lavfi", "-i", "anullsrc=channel_layout=stereo:sample_rate=48000", "-t", secs, "-vf", (char *)(j->ntsc ? "scale=720:480,setsar=" : "scale=720:576,setsar="), NULL };
	char vf[200]; snprintf(vf, sizeof vf, "scale=720:%d,setsar=%s,format=yuv420p", H, j->ntsc ? (j->wide ? "32/27" : "8/9") : (j->wide ? "64/45" : "16/15")); argv[17] = vf;
	GPtrArray *a = g_ptr_array_new(); for (char **p = argv; *p; p++) g_ptr_array_add(a, *p);
	const char *tail[] = { "-c:v", "mpeg2video", "-b:v", "3000k", "-maxrate", "5000k", "-bufsize", "1835k", "-g", "12", "-aspect", j->wide ? "16:9" : "4:3", "-c:a", "ac3", "-b:a", "128k", "-ar", "48000", "-ac", "2", "-f", "dvd", mpg, NULL };
	for (const char **p = tail; *p; p++) g_ptr_array_add(a, (char *)*p); g_ptr_array_add(a, NULL);
	ok = run(j, (char **)a->pdata); g_ptr_array_free(a, TRUE); if (!ok) return false;
	}
	FILE *f = fopen(xml, "w"); if (!f) { fail(j, "Could not write to the temporary folder."); return false; }
	fprintf(f, "<subpictures format=\"%s\"><stream><spu force=\"yes\" start=\"00:00:00.00\" highlight=\"%s/hl%d.png\" select=\"%s/sel%d.png\">\n", j->ntsc ? "NTSC" : "PAL", dir, idx, dir, idx);
	for (int i = 0; i < m->n; i++) fprintf(f, "<button name=\"b%d\" x0=\"%d\" y0=\"%d\" x1=\"%d\" y1=\"%d\"/>\n", i + 1, m->b[i].x0, m->b[i].y0, m->b[i].x1, m->b[i].y1);
	fprintf(f, "</spu></stream></subpictures>\n"); fclose(f);
	snprintf(cmd, sizeof cmd, "spumux -m dvd -s 0 '%s' < '%s' > '%s'", xml, mpg, spu); return run_sh(j, cmd);
}

/* ---------- the whole job ---------- */
static void *job_thread(void *arg) {
	struct dvd_job *j = arg; int W, H; const char *fps, *sar; dims(j, &W, &H, &fps, &sar);
	mkdir_p(j->workdir); snprintf(log_path, sizeof log_path, "%s/log.txt", j->workdir);
	bool menus = j->playback != 2; int per = 6; int pages = j->ntitles > 0 ? (j->ntitles + per - 1) / per : 0; bool scenes = menus && j->ntitles > 1;
	bool notes = menus && j->notes_body[0]; int nmenu = menus ? 1 + (scenes ? pages : 0) + (notes ? 1 : 0) : 0; j->nsteps = j->ntitles + (menus ? 2 + j->ntitles + nmenu : 0) + 2 + (j->burn_dev[0] ? 1 : 0); j->step = 0;
	char path[1100], bg[1100]; bool ok = true; struct menu *ms = calloc(nmenu > 0 ? nmenu : 1, sizeof *ms);
	for (int i = 0; ok && i < j->ntitles; i++) { setstatus(j, "Encoding %s...", j->titles[i].name); snprintf(path, sizeof path, "%s/title%d.mpg", j->workdir, i + 1); ok = encode_title(j, i, path); step(j); }
	char (*thumbs)[1100] = NULL;
	if (ok && menus) {
		setstatus(j, "Drawing the menus..."); thumbs = calloc(j->ntitles, sizeof *thumbs);
		for (int i = 0; ok && i < j->ntitles; i++) { snprintf(thumbs[i], sizeof thumbs[i], "%s/thumb%d.png", j->workdir, i); const char *src = j->titles[i].files[0]; char hm[32]; snprintf(hm, sizeof hm, "scale=-2:%d", 288);
			char *argv[] = { "ffmpeg", "-y", "-loglevel", "error", j->titles[i].slideshow ? "-hide_banner" : "-ss", j->titles[i].slideshow ? "-nostdin" : "1", "-i", (char *)src, "-frames:v", "1", "-vf", hm, thumbs[i], NULL }; ok = run(j, argv);
			if (!ok && !j->cancel) { char *argv2[] = { "ffmpeg", "-y", "-loglevel", "error", "-i", (char *)src, "-frames:v", "1", "-vf", hm, thumbs[i], NULL }; ok = run(j, argv2); } step(j); }
		snprintf(bg, sizeof bg, "%s", ok && j->ntitles ? thumbs[0] : "");
		{ char hm[32]; snprintf(hm, sizeof hm, "scale=-2:%d", H); char big[1100]; snprintf(big, sizeof big, "%s/bg.png", j->workdir); const char *src = j->titles[0].files[0];
		  char *argv[] = { "ffmpeg", "-y", "-loglevel", "error", j->titles[0].slideshow ? "-hide_banner" : "-ss", j->titles[0].slideshow ? "-nostdin" : "1", "-i", (char *)src, "-frames:v", "1", "-vf", hm, big, NULL }; if (ok && run(j, argv)) snprintf(bg, sizeof bg, "%s", big); }
		step(j);
		if (ok) { setstatus(j, "Building the menu..."); char png[1100]; struct menu *m = &ms[0]; snprintf(png, sizeof png, "%s/menu1.png", j->workdir); draw_main_menu(j, bg, W, H, png, m, scenes, notes, thumbs); if (notes) { char na[40]; snprintf(na, sizeof na, "jump pgc %d;", nmenu); for (int q = 0; q < m->n; q++) if (!strcmp(m->b[q].action, "jump pgc 99;")) snprintf(m->b[q].action, sizeof m->b[q].action, "%s", na); } ok = make_menu_vob(j, 1, m, png, W, H, 0); step(j);
			for (int p = 0; ok && scenes && p < pages; p++) { m = &ms[1 + p]; snprintf(png, sizeof png, "%s/menu%d.png", j->workdir, 2 + p); draw_scenes_menu(j, bg, W, H, png, m, p, per, 2, thumbs); ok = make_menu_vob(j, 2 + p, m, png, W, H, 1); step(j); }
if (ok && notes) { m = &ms[nmenu - 1]; snprintf(png, sizeof png, "%s/menu%d.png", j->workdir, nmenu); draw_notes_menu(j, bg, W, H, png, m, thumbs); ok = make_menu_vob(j, nmenu, m, png, W, H, 2); step(j); } }
	}
	if (ok) {                                                                                                  /* the DVD structure */
		setstatus(j, "Creating the DVD..."); char xmlp[1100], dvddir[1100]; snprintf(xmlp, sizeof xmlp, "%s/dvd.xml", j->workdir); snprintf(dvddir, sizeof dvddir, "%s/dvd", j->workdir);
		char rm[1300]; snprintf(rm, sizeof rm, "rm -rf '%s'", dvddir); run_sh(j, rm);
		FILE *f = fopen(xmlp, "w"); const char *fmt = j->ntsc ? "ntsc" : "pal", *asp = j->wide ? "16:9" : "4:3";
		if (!f) { fail(j, "Could not write to the temporary folder."); ok = false; } else {
			fprintf(f, "<dvdauthor dest=\"%s\">\n <vmgm><fpc>%s</fpc></vmgm>\n <titleset>\n", dvddir, menus && j->playback == 0 ? "jump titleset 1 menu;" : "jump title 1;");
			if (menus) { fprintf(f, "  <menus>\n   <video format=\"%s\" aspect=\"%s\"%s/>\n", fmt, asp, j->wide ? " widescreen=\"nopanscan\"" : "");
				for (int m = 1; m <= nmenu; m++) { fprintf(f, "   <pgc%s>\n", m == 1 ? " entry=\"root\"" : "");
					for (int b = 0; b < ms[m - 1].n; b++) fprintf(f, "    <button name=\"b%d\">%s</button>\n", b + 1, ms[m - 1].b[b].action);
					fprintf(f, "    <vob file=\"%s/menu%d_spu.mpg\" pause=\"inf\"/>\n    <post>jump cell 1;</post>\n   </pgc>\n", j->workdir, m); }
				fprintf(f, "  </menus>\n"); }
			fprintf(f, "  <titles>\n   <video format=\"%s\" aspect=\"%s\"%s/>\n", fmt, asp, j->wide ? " widescreen=\"nopanscan\"" : "");
			for (int i = 0; i < j->ntitles; i++) { fprintf(f, "   <pgc>\n    <vob file=\"%s/title%d.mpg\" chapters=\"0\"/>\n", j->workdir, i + 1);
				if (i + 1 < j->ntitles) fprintf(f, "    <post>jump title %d;</post>\n", i + 2); else fprintf(f, "    <post>%s</post>\n", j->playback == 2 ? "jump title 1;" : menus ? "call menu;" : "exit;"); fprintf(f, "   </pgc>\n"); }
			fprintf(f, "  </titles>\n </titleset>\n</dvdauthor>\n"); fclose(f);
			char *argv[] = { "dvdauthor", "-x", xmlp, NULL }; ok = run(j, argv); } step(j); }
	if (ok) { setstatus(j, "Preparing the disc image..."); char lbl[40]; snprintf(lbl, sizeof lbl, "%s", j->label); for (char *c = lbl; *c; c++) { if (*c >= 'a' && *c <= 'z') *c -= 32; else if (!((*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_')) *c = '_'; } lbl[32] = 0; if (!lbl[0]) snprintf(lbl, sizeof lbl, "DVD");
		char dvddir[1100]; snprintf(dvddir, sizeof dvddir, "%s/dvd", j->workdir); char *argv[] = { "mkisofs", "-quiet", "-dvd-video", "-V", lbl, "-o", j->iso, dvddir, NULL }; ok = run(j, argv); step(j); }
	if (ok && j->burn_dev[0]) { setstatus(j, "Burning the disc..."); char sp[24] = ""; if (j->speed > 0) snprintf(sp, sizeof sp, "speed=%d", j->speed);
		GPtrArray *a = g_ptr_array_new(); char dev[330]; snprintf(dev, sizeof dev, "dev=%s", j->burn_dev); const char *base[] = { "xorriso", "-as", "cdrecord", "-v", "-dao", dev, NULL }; for (const char **p = base; *p; p++) g_ptr_array_add(a, (char *)*p);
		if (sp[0]) g_ptr_array_add(a, sp); g_ptr_array_add(a, "-eject"); g_ptr_array_add(a, j->iso); g_ptr_array_add(a, NULL); ok = run(j, (char **)a->pdata); g_ptr_array_free(a, TRUE); step(j); }
	free(thumbs); free(ms);
	if (ok) setstatus(j, j->burn_dev[0] ? "Your DVD is ready." : "The disc image is ready."); else if (!j->err[0]) fail(j, "The DVD could not be created.");
	if (ok && !getenv("WAYHORN_KEEP_WORK")) { bool iso_inside = !strncmp(j->iso, j->workdir, strlen(j->workdir)) && !j->burn_dev[0];       /* success: the encoded files are not needed any more (a failed run keeps them and log.txt) */
		if (!iso_inside) { char *argv[] = { "rm", "-rf", j->workdir, NULL }; g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, NULL); } }
	j->ok = ok; j->done = true; return NULL;
}
void dvd_job_start(struct dvd_job *j) { pthread_mutex_init(&j->mx, NULL); j->done = false; j->ok = false; j->cancel = false; j->err[0] = 0; pthread_t th; pthread_create(&th, NULL, job_thread, j); pthread_detach(th); }
