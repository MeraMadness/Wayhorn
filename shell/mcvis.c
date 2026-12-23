/* Wayhorn Media Center: Visualize. The music as it is heard, drawn as Wayhorn Media Player's visualizations (the same
 * analysis and drawings as shell/wmp.c): what plays is captured from the default output's monitor with parec in a
 * thread, a small FFT gives 64 bands, the bass, mid, treble and the wave; each frame is drawn on a small buffer and
 * scaled to the screen. Left / Right change the visualization (kept in the settings), the song shows at the bottom. */
#define _GNU_SOURCE
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>

#include "mc.h"

#define NV 9
static const char *const vis_names[NV] = { "Ambience", "Bars", "Waves", "Ocean Mist", "Battery", "Tunnel", "Particles", "Spikes", "Plenoptic" };
static const int vis_kind[NV] = { 3, 1, 2, 6, 8, 4, 5, 7, 9 };   /* wmp.c's numbering */

/* ---------- capture ---------- */
static float wring[4096]; static int wpos; static pthread_mutex_t ring_mu = PTHREAD_MUTEX_INITIALIZER;
static pid_t cap_pid; static int cap_fd = -1; static volatile bool cap_run; static pthread_t cap_th; static bool cap_th_on;
static void *cap_thread(void *a) {
	(void)a; float buf[512];
	for (;;) {                                               /* until the pipe ends (parec gone): never leave parec blocked */
		ssize_t n = read(cap_fd, buf, sizeof buf); if (n <= 0) break;
		pthread_mutex_lock(&ring_mu); for (ssize_t i = 0; i < n / 4; i++) { wring[wpos] = buf[i]; wpos = (wpos + 1) & 4095; } pthread_mutex_unlock(&ring_mu);
	}
	return NULL;
}
/* Media Center's own stream (mpv's sink input, found by our process id), so other programs' sound is not drawn;
 * the whole default output when it cannot be found (no PulseAudio / PipeWire-Pulse listing yet) */
static int own_sink_input(void) {
	FILE *f = popen("pactl list sink-inputs 2>/dev/null", "r"); if (!f) return -1;
	char line[512], want[64]; int cur = -1, found = -1; snprintf(want, sizeof want, "application.process.id = \"%d\"", (int)getpid());
	while (fgets(line, sizeof line, f)) {
		if (!strncmp(line, "Sink Input #", 12)) cur = atoi(line + 12);
		else if (cur >= 0 && (strstr(line, want) || strstr(line, "application.name = \"Wayhorn Media Center\""))) found = cur;   /* mpv's PipeWire output has no process id */
	}
	pclose(f); return found;
}
static double cap_retry;
static void cap_start(void) {
	int si = own_sink_input(); char mon[40] = "--device=@DEFAULT_MONITOR@";
	if (si >= 0) snprintf(mon, sizeof mon, "--monitor-stream=%d", si);
	int p[2]; if (pipe(p) != 0) return;
	pid_t pid = fork();
	if (pid == 0) { dup2(p[1], 1); close(p[0]); close(p[1]); int fd = open("/dev/null", 2); if (fd >= 0) dup2(fd, 2);
		execlp("parec", "parec", mon, "--format=float32le", "--channels=1", "--rate=22050", "--latency-msec=30", "--client-name=Wayhorn Media Center", (char *)NULL); _exit(127); }
	close(p[1]); if (pid < 0) { close(p[0]); return; }
	cap_pid = pid; cap_fd = p[0]; cap_run = true;
	if (pthread_create(&cap_th, NULL, cap_thread, NULL) == 0) cap_th_on = true;
}
/* stopping: SIGKILL, not SIGTERM - parec blocked writing into a full pipe never handles SIGTERM, and waiting for it
 * froze Media Center (the music went on in mpv's thread). Then the reader thread sees the end of the pipe. */
static void cap_stop(void) {
	cap_run = false;
	if (cap_pid > 0) { kill(cap_pid, SIGKILL); waitpid(cap_pid, NULL, 0); cap_pid = 0; }
	if (cap_th_on) { pthread_join(cap_th, NULL); cap_th_on = false; }
	if (cap_fd >= 0) { close(cap_fd); cap_fd = -1; }
}

/* ---------- analysis (wmp.c) ---------- */
static float bands[64], bpeak[64], an_wave[256], an_bass, an_mid, an_treb, an_level;
static void fft(float *re, float *im, int n) {
	for (int i = 1, j = 0; i < n; i++) { int bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; } }
	for (int len = 2; len <= n; len <<= 1) { float ang = -2 * (float)M_PI / len, wr = cosf(ang), wi = sinf(ang);
		for (int i = 0; i < n; i += len) { float cr_ = 1, ci_ = 0; for (int k = 0; k < len / 2; k++) { int a = i + k, b = i + k + len / 2; float tr = re[b] * cr_ - im[b] * ci_, ti = re[b] * ci_ + im[b] * cr_; re[b] = re[a] - tr; im[b] = im[a] - ti; re[a] += tr; im[a] += ti; float nr = cr_ * wr - ci_ * wi; ci_ = cr_ * wi + ci_ * wr; cr_ = nr; } } }
}
static void analyse(void) {
	float re[1024], im[1024], ring[4096]; int wp;
	pthread_mutex_lock(&ring_mu); memcpy(ring, wring, sizeof ring); wp = wpos; pthread_mutex_unlock(&ring_mu);
	for (int i = 0; i < 1024; i++) { int k = (wp - 1024 + i + 4096) & 4095; float w = 0.5f - 0.5f * cosf(2 * (float)M_PI * i / 1023); re[i] = ring[k] * w; im[i] = 0; }
	fft(re, im, 1024); float tot = 0;
	for (int b = 0; b < 64; b++) {
		int lo = (int)(1 + 380.0 * pow(b / 64.0, 2.0)), hi = (int)(1 + 380.0 * pow((b + 1) / 64.0, 2.0)); if (hi <= lo) hi = lo + 1; float m = 0;
		for (int k = lo; k < hi && k < 512; k++) m = fmaxf(m, sqrtf(re[k] * re[k] + im[k] * im[k]));
		float db = 20 * log10f(m / 40.0f + 1e-6f), v = fminf(1, fmaxf(0, (db + 60) / 60)); bands[b] = bands[b] * 0.55f + v * 0.45f; if (bands[b] > bpeak[b]) bpeak[b] = bands[b]; else bpeak[b] = fmaxf(0, bpeak[b] - 0.012f); tot += bands[b];
	}
	an_bass = 0; an_mid = 0; an_treb = 0; for (int b = 0; b < 8; b++) an_bass += bands[b] / 8; for (int b = 8; b < 28; b++) an_mid += bands[b] / 20; for (int b = 28; b < 64; b++) an_treb += bands[b] / 36; an_level = tot / 64;
	for (int i = 0; i < 256; i++) an_wave[i] = ring[(wp - 256 + i + 4096) & 4095];
}
static void hsv(float h, float s_, float v, float *r, float *g, float *b) { h -= floorf(h); float c = v * s_, x = c * (1 - fabsf(fmodf(h * 6, 2) - 1)), m = v - c; int i = (int)(h * 6) % 6; float R[] = { c, x, 0, 0, x, c }, G_[] = { x, c, c, x, 0, 0 }, B[] = { 0, 0, x, c, c, x }; *r = R[i] + m; *g = G_[i] + m; *b = B[i] + m; }

/* ---------- drawing (wmp.c's visualizations, on a 384 x 216 buffer) ---------- */
struct part { float x, y, vx, vy, life, hue; };
static cairo_surface_t *vframe;
static void vis_render(int mode, float t) {
	const int W = 384, H = 216;
	if (!vframe) vframe = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
	cairo_t *c = cairo_create(vframe);
	if (mode == 3 || mode == 4 || mode == 6 || mode == 9) {
		unsigned char *d = cairo_image_surface_get_data(vframe); int st = cairo_image_surface_get_stride(vframe); cairo_surface_flush(vframe);
		for (int y = 0; y < H; y++) { uint32_t *row = (uint32_t *)(d + y * st);
			for (int x = 0; x < W; x++) {
				float u = (x - W / 2) / (float)H, v = (y - H / 2) / (float)H, r_, g_, b_;
				if (mode == 3) {
					float k = 3.0f + an_bass * 4, p = sinf(u * k + t * 0.7f) + sinf(v * k * 1.3f - t * 0.9f) + sinf((u + v) * k * 0.8f + t * 0.5f + an_mid * 3) + sinf(sqrtf(u * u + v * v) * (6 + an_treb * 10) - t * 1.4f);
					hsv(0.55f + p * 0.07f + t * 0.01f, 0.75f, fminf(1, 0.35f + 0.25f * (p * 0.5f + 0.5f) + an_level * 0.7f), &r_, &g_, &b_);
				} else if (mode == 6) {
					float sx = u * 3.2f, depth = v + 0.5f, w1 = sinf(sx * 2.0f + t * 0.8f + an_bass * 4) * 0.06f * (1 + an_bass * 3), w2 = sinf(sx * 4.3f - t * 1.3f) * 0.03f * (1 + an_mid * 3), w3 = sinf(sx * 9.0f + t * 2.1f) * 0.012f * (1 + an_treb * 4);
					float surf = 0.38f + w1 + w2 + w3, dd = depth - surf, mist = expf(-fabsf(dd) * 22) * (0.6f + an_level * 2), body = dd > 0 ? expf(-dd * 2.2f) : 0;
					r_ = 0.02f + mist * 0.85f + body * 0.05f; g_ = 0.12f + mist * 0.95f + body * (0.35f + an_mid); b_ = 0.25f + mist * 1.0f + body * (0.55f + an_bass * 0.4f); if (dd < 0) { r_ *= 0.25f; g_ *= 0.3f; b_ *= 0.45f + 0.2f * (1 + sinf(sx * 3 + t * 0.2f)); }
				} else if (mode == 9) {
					float rr = sqrtf(u * u + v * v), a = atan2f(v, u), seg = 2 * (float)M_PI / 6; a = fabsf(fmodf(a + 20, seg) - seg / 2);
					float x2 = cosf(a) * rr * 6, y2 = sinf(a) * rr * 6, pat = sinf(x2 * 3 + t) * cosf(y2 * 3 - t * 0.7f + an_mid * 5) + sinf((x2 + y2) * 2 + t * 1.3f);
					hsv(0.08f + pat * 0.1f + rr * 0.4f + t * 0.03f, 0.85f, fminf(1, (0.25f + 0.5f * (pat * 0.5f + 0.5f)) * (1.1f - rr) * (0.6f + an_level * 2.2f)), &r_, &g_, &b_);
				} else {
					float rr = sqrtf(u * u + v * v) + 1e-3f, an = atan2f(v, u) / (2 * (float)M_PI), z = 0.25f / rr + t * (0.6f + an_bass * 1.5f);
					float pat = sinf(z * 14) * sinf(an * 37.699f + z * 2) * 0.5f + 0.5f, glow = fminf(1, 0.12f / rr);
					hsv(0.62f + an_mid * 0.3f + z * 0.02f, 0.8f, fminf(1, (0.15f + pat * 0.8f) * (0.25f + glow) * (0.6f + an_level * 1.2f)), &r_, &g_, &b_);
				}
				row[x] = 0xff000000u | ((unsigned)(fminf(1, r_) * 255) << 16) | ((unsigned)(fminf(1, g_) * 255) << 8) | (unsigned)(fminf(1, b_) * 255);
			} }
		cairo_surface_mark_dirty(vframe);
	} else {
		if (mode != 7) { cairo_set_source_rgb(c, 0, 0, 0); cairo_paint(c); }
		if (mode == 1) {
			float bw = (float)W / 64; for (int b = 0; b < 64; b++) { float h = bands[b] * H * 0.78f, x = b * bw; float rr, gg, bb; hsv(0.58f - b / 64.0f * 0.5f, 0.85f, 1, &rr, &gg, &bb);
				cairo_pattern_t *g = cairo_pattern_create_linear(0, H * 0.82f - h, 0, H * 0.82f); cairo_pattern_add_color_stop_rgb(g, 0, rr, gg, bb); cairo_pattern_add_color_stop_rgb(g, 1, rr * 0.25f, gg * 0.25f, bb * 0.35f);
				cairo_set_source(c, g); cairo_rectangle(c, x + 1, H * 0.82f - h, bw - 2, h); cairo_fill(c); cairo_pattern_destroy(g);
				cairo_set_source_rgb(c, 1, 1, 1); cairo_rectangle(c, x + 1, H * 0.82f - bpeak[b] * H * 0.78f - 3, bw - 2, 2); cairo_fill(c);
				cairo_set_source_rgba(c, rr, gg, bb, 0.22); cairo_rectangle(c, x + 1, H * 0.82f + 2, bw - 2, h * 0.32f); cairo_fill(c); }
		} else if (mode == 2) {
			cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
			for (int l = 0; l < 3; l++) { float rr, gg, bb; hsv(0.55f + l * 0.14f + t * 0.02f, 0.8f, 1, &rr, &gg, &bb);
				for (int pass = 0; pass < 2; pass++) { cairo_set_line_width(c, pass ? 1.6 : 6); cairo_set_source_rgba(c, rr, gg, bb, pass ? 1 : 0.18);
					for (int i = 0; i < 256; i++) { float x = i * (W / 255.0f), amp = (l == 0 ? 1.0f : l == 1 ? 0.6f : 0.35f), ph = l * 0.9f + t * (0.4f + l * 0.3f);
						float y = H / 2 + (an_wave[i] * 2.4f * H * 0.4f) * amp + sinf(i * 0.06f * (l + 1) + ph) * H * 0.07f * (0.4f + an_level * 3);
						if (i == 0) cairo_move_to(c, x, y); else cairo_line_to(c, x, y); }
					cairo_stroke(c); } }
		} else if (mode == 7) {
			cairo_set_source_rgba(c, 0, 0, 0, 0.28); cairo_paint(c); cairo_set_line_width(c, 2); cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
			float cx = W / 2.0f, cy = H / 2.0f, r0 = 26 + an_bass * 16;
			for (int b = 0; b < 64; b++) { float a = b / 64.0f * 2 * (float)M_PI + t * 0.25f, len = 6 + bands[b] * 80, rr, gg, bb; hsv(b / 64.0f + t * 0.05f, 0.85f, 1, &rr, &gg, &bb);
				cairo_set_source_rgb(c, rr, gg, bb); cairo_move_to(c, cx + cosf(a) * r0, cy + sinf(a) * r0); cairo_line_to(c, cx + cosf(a) * (r0 + len), cy + sinf(a) * (r0 + len)); cairo_stroke(c); }
		} else if (mode == 8) {
			for (int k = 0; k < 8; k++) { float rad = 16 + k * 12, e = bands[k * 8 + 2] * 0.7f + bands[k * 8 + 5] * 0.3f, rr, gg, bb; hsv(0.33f - e * 0.33f, 0.9f, 1, &rr, &gg, &bb);
				cairo_set_line_width(c, 6); cairo_set_source_rgba(c, 1, 1, 1, 0.08); cairo_arc(c, W / 2.0, H / 2.0, rad, 0, 2 * M_PI); cairo_stroke(c);
				cairo_set_source_rgb(c, rr, gg, bb); cairo_arc(c, W / 2.0, H / 2.0, rad, -M_PI / 2, -M_PI / 2 + e * 2 * M_PI); cairo_stroke(c); }
		} else if (mode == 5) {
			static struct part ps[360]; static float last_bass;
			int spawn = (int)(an_bass * 14 + (an_bass - last_bass > 0.08f ? 18 : 0)); last_bass = an_bass;
			for (int i = 0; i < 360 && spawn > 0; i++) if (ps[i].life <= 0) { float a = (float)rand() / RAND_MAX * 2 * (float)M_PI, sp = 40 + (float)rand() / RAND_MAX * (60 + an_level * 200); ps[i] = (struct part){ W / 2.0f, H / 2.0f, cosf(a) * sp, sinf(a) * sp, 1, fmodf(t * 0.1f + (float)rand() / RAND_MAX * 0.2f, 1) }; spawn--; }
			for (int i = 0; i < 360; i++) if (ps[i].life > 0) { ps[i].x += ps[i].vx * 0.033f; ps[i].y += ps[i].vy * 0.033f; ps[i].vx *= 0.985f; ps[i].vy *= 0.985f; ps[i].life -= 0.016f; float rr, gg, bb; hsv(ps[i].hue, 0.7f, 1, &rr, &gg, &bb);
				cairo_set_source_rgba(c, rr, gg, bb, fmaxf(0, ps[i].life)); cairo_arc(c, ps[i].x, ps[i].y, 1.2 + ps[i].life * 2.4 + an_level * 3, 0, 2 * M_PI); cairo_fill(c); }
		}
	}
	cairo_destroy(c);
}

/* ---------- the page ---------- */
struct vis { int sel; double name_t, activity; };
static void vis_draw(cairo_t *cr, struct page *p, double now) {
	struct vis *v = p->d;
	if (cap_pid > 0 && waitpid(cap_pid, NULL, WNOHANG) == cap_pid) { cap_pid = 0; cap_stop(); }   /* parec ended (the stream went away) */
	if (cap_pid <= 0 && now - cap_retry > 1.5) { cap_retry = now; cap_start(); }
	double q0 = now_s(); analyse(); vis_render(vis_kind[v->sel], (float)fmod(now, 3600.0)); double q1 = now_s();
	double sx = (double)W / cairo_image_surface_get_width(vframe), sy = (double)H / cairo_image_surface_get_height(vframe);
	bool par = paint_parallel(cr, vframe, 0, 0, sx, sy, CAIRO_FILTER_BILINEAR);
	if (getenv("WAYHORN_MC_FPS")) { static int k; if (++k % 60 == 0) fprintf(stderr, "vis render %.1f ms, scale %.1f ms, parallel %d\n", (q1 - q0) * 1000, (now_s() - q1) * 1000, par); }   /* tests */
	if (!par) {
		cairo_save(cr); cairo_identity_matrix(cr);
		cairo_scale(cr, sx, sy); cairo_set_source_surface(cr, vframe, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR); cairo_paint(cr);
		cairo_restore(cr);
	}
	/* the visualization's name a moment after a change, top left */
	double na = now - v->name_t < 2.5 ? 1 : 1 - clamp01((now - v->name_t - 2.5) / 0.5);
	if (na > 0.01) draw_text_w(cr, F_LIGHT, 30, vis_names[v->sel], 48, 40, 600, 0, offwhite, 0.85 * na);
	/* the song at the bottom left for a while (and while the mouse or keys are used) */
	double sa = now - v->activity < 6 ? 1 : 1 - clamp01((now - v->activity - 6) / 0.6);
	if (!play_active()) { draw_text_w(cr, F_REG, 24, "Nothing is playing.", DW / 2, 360, 0, 1, offwhite, 0.8); return; }
	if (sa > 0.01) {
		cairo_pattern_t *g = cairo_pattern_create_linear(0, 600, 0, 768); cairo_pattern_add_color_stop_rgba(g, 0, 0, 0, 0, 0); cairo_pattern_add_color_stop_rgba(g, 1, 0, 0, 0, 0.55 * sa);
		cairo_set_source(cr, g); cairo_rectangle(cr, 0, 600, DW, 168); cairo_fill(cr); cairo_pattern_destroy(g);
		extern cairo_surface_t *np_cover(void); extern const char *now_playing_sub(void);
		cairo_surface_t *cv = np_cover(); double x = 48;
		if (cv) { draw_img_fit(cr, cv, 48, 640, 84, 84, sa, true); x = 150; }
		draw_text_w(cr, F_SEMI, 26, now_playing_title(), x, 646, DW - x - 60, 0, offwhite, sa);
		draw_text_w(cr, F_REG, 20, now_playing_sub(), x, 686, DW - x - 60, 0, lightblue, sa);
	}
}
static void vis_change(struct vis *v, int d, double now) {
	v->sel = (v->sel + d + NV) % NV; v->name_t = now;
	char b[8]; snprintf(b, sizeof b, "%d", v->sel); cfg_set("visualization", b); cfg_save(); sound("focus_a");
}
static bool vis_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	struct vis *v = p->d; if (!down) return false;
	v->activity = now;
	switch (sym) {
	case XKB_KEY_Right: case XKB_KEY_Down: vis_change(v, 1, now); return true;
	case XKB_KEY_Left: case XKB_KEY_Up: vis_change(v, -1, now); return true;
	case XKB_KEY_space: case XKB_KEY_Return: case XKB_KEY_KP_Enter: transport(T_PLAYPAUSE); return true;
	case XKB_KEY_Page_Down: transport(T_NEXT); return true;
	case XKB_KEY_Page_Up: transport(T_PREV); return true;
	default: return false;
	}
}
static void vis_motion(struct page *p, int hit, double x, double y, double now) { (void)hit; (void)x; (void)y; ((struct vis *)p->d)->activity = now; }
static bool vis_click(struct page *p, int hit, double x, double y, double now) {   /* only on the picture: the toolbars' buttons keep theirs */
	(void)y; struct vis *v = p->d; v->activity = now;
	if (hit != 0) return false;
	vis_change(v, x < DW / 3 ? -1 : 1, now); return true;
}
static void vis_free(struct page *p) { cap_stop(); free(p->d); }
static const struct page_ops vis_ops = { .draw = vis_draw, .key = vis_key, .motion = vis_motion, .click = vis_click, .free = vis_free };
void open_visualizer(void) {
	if (!play_active()) { sound("error_a"); return; }
	struct vis *v = calloc(1, sizeof *v); v->sel = cfg_int("visualization", 0); if (v->sel < 0 || v->sel >= NV) v->sel = 0;
	double now = now_s(); v->name_t = v->activity = now;
	memset(bands, 0, sizeof bands); memset(bpeak, 0, sizeof bpeak);
	cap_start();
	struct page *pg = page_new(&vis_ops, v, "visualize"); pg->media = true; page_push(pg);
}
