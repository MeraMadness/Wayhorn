/* The measurements of wayhorn-winsat (the window is shell/sysdlg.c, built with -DWINSAT): processor, memory, desktop graphics,
 * gaming graphics and the disk of the system, about two seconds each. The scale is Vista's, 1.0 to 5.9, logarithmic between
 * a computer that could barely run Vista and a fast one of 2007; WinSAT's own tables are not public, so the scores are
 * an estimate of it. A part that cannot be measured (no GPU) gets 1.0. Nothing is written to the disk but the result: the disk
 * is read (O_DIRECT, past the cache) from big files that are already there. */
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <fcntl.h>
#include <ftw.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>
#include "winsat.h"

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static double scale(double v, double lo, double hi) {
	if (!(v > lo)) return 1.0;
	double s = 1 + 4.9 * log(v / lo) / log(hi / lo); return floor(fmin(s, 5.9) * 10 + 1e-6) / 10;
}

/* ---------- processor: every core on a chain of integer and floating-point steps (millions of steps a second) ---------- */
static _Atomic bool cpu_stop;
struct cpu_job { pthread_t t; uint64_t n; double keep; };
static void *cpu_thread(void *arg) {
	struct cpu_job *j = arg; uint64_t x = 0x9E3779B97F4A7C15ull ^ (uintptr_t)arg, n = 0; double d = 1.1; uint32_t tab[1024];
	for (int i = 0; i < 1024; i++) tab[i] = (uint32_t)(i * 2654435761u);
	while (!cpu_stop) {
		for (int i = 0; i < 20000; i++) {
			x ^= x << 13; x ^= x >> 7; x ^= x << 17; x += tab[x & 1023];
			d = d * 0.999999 + (double)(x & 255) * 1e-3; tab[(x >> 20) & 1023] = (uint32_t)x;
		}
		n += 20000;
	}
	j->n = n; j->keep = d + (double)x; return NULL;
}
static double test_cpu(void) {
	long nc = sysconf(_SC_NPROCESSORS_ONLN); if (nc < 1) nc = 1; if (nc > 256) nc = 256;
	struct cpu_job *j = calloc((size_t)nc, sizeof *j); if (!j) return 0;
	cpu_stop = false; double t0 = now(); long n = 0;
	for (; n < nc; n++) if (pthread_create(&j[n].t, NULL, cpu_thread, &j[n])) break;
	usleep(1800000); cpu_stop = true;
	uint64_t sum = 0; for (long i = 0; i < n; i++) { pthread_join(j[i].t, NULL); sum += j[i].n; }
	double el = now() - t0; free(j); return (double)sum / el / 1e6;
}

/* ---------- memory: copying blocks far larger than the caches (GB/s) ---------- */
static double test_mem(void) {
	const size_t sz = 128u << 20; char *a = malloc(sz), *b = malloc(sz); if (!a || !b) { free(a); free(b); return 0; }
	memset(a, 1, sz); memset(b, 2, sz);
	double t0 = now(), el; double done = 0;
	do { memcpy(b, a, sz); __asm__ volatile("" : : "r"(b) : "memory"); memcpy(a, b, sz); __asm__ volatile("" : : "r"(a) : "memory"); done += 2.0 * (double)sz; el = now() - t0; } while (el < 1.5);
	free(a); free(b); return done / el / 1e9;
}

/* ---------- graphics: off screen, on the GPU the session uses ---------- */
#define FW 1280
#define FH 1024
static char gpu_name[128];
static GLuint shader(GLenum k, const char *s) { GLuint o = glCreateShader(k); glShaderSource(o, 1, &s, NULL); glCompileShader(o); return o; }
static GLuint program(const char *v, const char *f) {
	GLuint p = glCreateProgram(); glAttachShader(p, shader(GL_VERTEX_SHADER, v)); glAttachShader(p, shader(GL_FRAGMENT_SHADER, f));
	glBindAttribLocation(p, 0, "p"); glLinkProgram(p); GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok); return ok ? p : 0;
}
static bool target(GLuint *tex, GLuint *fbo) {
	glGenTextures(1, tex); glBindTexture(GL_TEXTURE_2D, *tex); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, FW, FH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glGenFramebuffers(1, fbo); glBindFramebuffer(GL_FRAMEBUFFER, *fbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
	return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}
/* draw `pass` again and again for about 1.5 s, the work of one round doubled until a round is long enough to time; rounds a second */
static double rounds(void (*pass)(int), double secs) {
	unsigned char px[4]; int per = 1, i = 0; double t0, el; long n = 0;
	pass(0); glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);                       /* the shaders are compiled */
	for (;;) {
		t0 = now(); for (int k = 0; k < per; k++) pass(++i);
		glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); el = now() - t0;
		if (el > 0.05 || per >= 4096) break;
		per *= 2;
	}
	t0 = now(); do { for (int k = 0; k < per; k++) pass(++i); glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); n += per; el = now() - t0; } while (el < secs);
	return glGetError() == GL_NO_ERROR ? (double)n / el : 0;
}
static GLuint d_prog, d_tex[2], d_fbo[2]; static GLint d_dir;
static void blur_pass(int i) {                                   /* Aero's own work: a blur of the whole screen, 13 samples a pixel */
	glBindFramebuffer(GL_FRAMEBUFFER, d_fbo[i & 1]); glBindTexture(GL_TEXTURE_2D, d_tex[!(i & 1)]);
	glUniform2f(d_dir, i & 1 ? 1.0f / FW : 0, i & 1 ? 0 : 1.0f / FH); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
static GLint g_time;
static void game_pass(int i) { glUniform1f(g_time, (float)(i % 1000) * 0.01f); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }   /* a frame: a lit, procedural scene */

static void test_gpu(double *desktop, double *game, void (*next)(void)) {
	*desktop = *game = 0;
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay dp = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
	if (dp == EGL_NO_DISPLAY || !eglInitialize(dp, NULL, NULL)) { dp = eglGetDisplay(EGL_DEFAULT_DISPLAY); if (dp == EGL_NO_DISPLAY || !eglInitialize(dp, NULL, NULL)) { next(); return; } }
	eglBindAPI(EGL_OPENGL_ES_API);
	static const EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE }, fa[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, 0, EGL_NONE };
	EGLConfig cfg; EGLint nc = 0; if (!eglChooseConfig(dp, fa, &cfg, 1, &nc) || nc < 1) { next(); return; }
	EGLContext cx = eglCreateContext(dp, cfg, EGL_NO_CONTEXT, ca);
	if (cx == EGL_NO_CONTEXT || !eglMakeCurrent(dp, EGL_NO_SURFACE, EGL_NO_SURFACE, cx)) { next(); return; }
	const char *r = (const char *)glGetString(GL_RENDERER); snprintf(gpu_name, sizeof gpu_name, "%s", r ? r : ""); gpu_name[strcspn(gpu_name, "(\n")] = 0;
	for (size_t l = strlen(gpu_name); l && gpu_name[l - 1] == ' ';) gpu_name[--l] = 0;
	static const float q[] = { -1, -1, 1, -1, -1, 1, 1, 1 }; glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, q); glEnableVertexAttribArray(0); glViewport(0, 0, FW, FH);
	static const char *vs = "attribute vec2 p; varying vec2 v; void main() { v = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }";
	d_prog = program(vs, "precision highp float; varying vec2 v; uniform sampler2D t; uniform vec2 d; void main() { vec4 c = vec4(0.0);"
		"for (int i = -6; i <= 6; i++) c += texture2D(t, v + d * float(i)); gl_FragColor = c / 13.0 + vec4(0.001, 0.002, 0.003, 0.0); }");
	if (d_prog && target(&d_tex[0], &d_fbo[0]) && target(&d_tex[1], &d_fbo[1])) {
		glUseProgram(d_prog); d_dir = glGetUniformLocation(d_prog, "d");
		*desktop = rounds(blur_pass, 1.5) * FW * FH * 13 / 1e9;
	}
	next();
	GLuint gp = program(vs, "precision highp float; varying vec2 v; uniform float k; void main() { vec3 o = vec3(v * 2.0 - 1.0, k), n = vec3(0.0); float a = 0.5, s = 0.0;"
		"for (int i = 0; i < 48; i++) { o = vec3(o.y * 1.3 + a, o.z * 1.1 - o.x, o.x * 0.9 + s); o = abs(fract(o) - 0.5); s += dot(o, vec3(0.3, 0.6, 0.1)) * a; n += normalize(o + 0.01) * a; a *= 0.97; }"
		"gl_FragColor = vec4(normalize(n) * 0.5 + 0.5 * sin(s), 1.0); }");
	if (gp && d_fbo[0]) { glBindFramebuffer(GL_FRAMEBUFFER, d_fbo[0]); glUseProgram(gp); g_time = glGetUniformLocation(gp, "k"); *game = rounds(game_pass, 1.5); }
	eglMakeCurrent(dp, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroyContext(dp, cx); eglTerminate(dp);
}

/* ---------- disk: reading big files of the system's disk, past the cache (MB/s) ---------- */
static struct { dev_t dev; void *buf; double io, bytes, start; } dk;
static int disk_file(const char *path, const struct stat *st, int kind, struct FTW *w) {
	(void)w;
	if (dk.io >= 1.5 || now() - dk.start > 8) return 1;                     /* enough: the walk ends */
	if (kind != FTW_F || !S_ISREG(st->st_mode) || st->st_size < (8 << 20) || st->st_dev != dk.dev) return 0;
	int fd = open(path, O_RDONLY | O_DIRECT | O_CLOEXEC);
	if (fd < 0) { fd = open(path, O_RDONLY | O_CLOEXEC); if (fd < 0) return 0; posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED); }
	ssize_t n; double t0 = now(); while (dk.io + now() - t0 < 1.5 && (n = read(fd, dk.buf, 4u << 20)) > 0) dk.bytes += (double)n;
	dk.io += now() - t0; close(fd); return 0;
}
static double test_disk(void) {
	static const char *const dirs[] = { "/usr/lib64", "/usr/lib", "/usr/bin", "/usr/share", "/var/cache" };
	struct stat rs; if (stat("/", &rs)) return 0;
	dk.dev = rs.st_dev; dk.io = dk.bytes = 0; dk.start = now();
	if (posix_memalign(&dk.buf, 4096, 4u << 20)) return 0;
	for (int i = 0; i < 5; i++) if (nftw(dirs[i], disk_file, 32, FTW_PHYS) > 0) break;
	free(dk.buf); return dk.io > 0.02 ? dk.bytes / dk.io / 1e6 : 0;
}

static int out_fd = -1;
static void step(int i) { char c = (char)('0' + i); if (out_fd >= 0 && write(out_fd, &c, 1) < 0) { } }
static void step_game(void) { step(WS_GAME); }
int winsat_run(int fd) {
	out_fd = fd; double raw[WS_N], s[WS_N];
	step(WS_CPU); raw[WS_CPU] = test_cpu(); step(WS_MEM); raw[WS_MEM] = test_mem();
	step(WS_GFX); test_gpu(&raw[WS_GFX], &raw[WS_GAME], step_game); step(WS_DISK); raw[WS_DISK] = test_disk();
	s[WS_CPU] = scale(raw[WS_CPU], 12, 420); s[WS_MEM] = scale(raw[WS_MEM], 0.25, 3.5); s[WS_GFX] = scale(raw[WS_GFX], 0.12, 5); s[WS_GAME] = scale(raw[WS_GAME], 1.5, 120); s[WS_DISK] = scale(raw[WS_DISK], 8, 65);
	/* Vista's own ceilings for little memory */
	double mb = (double)sysconf(_SC_PHYS_PAGES) * (double)sysconf(_SC_PAGESIZE) / 1048576;
	static const struct { double mb, max; } cap[] = { { 256, 1.0 }, { 500, 2.0 }, { 512, 2.9 }, { 704, 3.5 }, { 944, 3.9 }, { 1472, 4.5 } };
	for (int i = 0; i < 6; i++) if (mb <= cap[i].mb) { s[WS_MEM] = fmin(s[WS_MEM], cap[i].max); break; }
	char p[1100], tmp[1110], hw[256]; winsat_path(p, sizeof p); winsat_hw(hw, sizeof hw);
	for (char *c = p + 1; *c; c++) if (*c == '/') { *c = 0; mkdir(p, 0755); *c = '/'; }
	snprintf(tmp, sizeof tmp, "%s.new", p); FILE *f = fopen(tmp, "w"); if (!f) return 1;
	for (int i = 0; i < WS_N; i++) fprintf(f, "%s=%.1f %.3f\n", winsat_key[i], s[i], raw[i]);
	fprintf(f, "gpu=%s\nhardware=%s\ntime=%lld\n", gpu_name, hw, (long long)time(NULL));
	if (fclose(f) || rename(tmp, p)) { unlink(tmp); return 1; }
	return 0;
}
