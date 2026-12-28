/* gpu.c: what kind of graphics card this is, and what Wayhorn does about it.
 *
 *  - VirtualBox and VMware show the pointer in a hardware plane of their own, which often stays invisible: there the compositor draws the
 *    pointer itself (WLR_NO_HARDWARE_CURSORS=1; set it to 0 yourself to try the plane).
 *  - A machine without 3D (a virtual machine with "3D acceleration" off, no driver) cannot make an OpenGL context: Mesa's software
 *    rasterizer draws instead, on the processor.
 *  - Small graphics (Raspberry Pi and other ARM boards, virtual machines, the software rasterizer) get the light look: glass without
 *    blur, the most expensive part of every frame, and no window animations.
 *  - Cards from before OpenGL ES 3 (ATI's up to the HD 4000, Intel's before the Core i3...) get it as well. Not the graphics of the first Core
 *    i3/i5 ("HD Graphics"): they ran Aero on Vista and run it here, measured on an i3-330M at 1366x768 (12-13 ms a frame with the blur).
 *    Flip 3D draws in OpenGL ES 2 on all of them; without the two extensions it needs, Win+Tab opens the Alt+Tab switcher.
 * ~/.config/wayhorn/compositor has the last word: performance=auto (this file decides), full, lite (a cheaper blur) or basic (no blur). */
#include "wayhorn.h"
#include <dirent.h>
#include <GLES3/gl3.h>
#include <drm_fourcc.h>
#include <stdio.h>
#include <unistd.h>
#include <time.h>
#include <string.h>
#include <stdlib.h>

static bool light, software, old_gl, es2;

/* the kernel drivers of the cards here: "vmwgfx", "v3d", "amdgpu"... */
static bool driver_is(const char *const *names) {
	DIR *d = opendir("/sys/class/drm"); struct dirent *e; bool hit = false;
	while (d && !hit && (e = readdir(d))) {
		if (strncmp(e->d_name, "card", 4) || strchr(e->d_name, '-')) continue;
		char p[400], t[400]; snprintf(p, sizeof p, "/sys/class/drm/%s/device/driver", e->d_name);
		ssize_t n = readlink(p, t, sizeof t - 1); if (n <= 0) continue;
		t[n] = 0; const char *b = strrchr(t, '/'); b = b ? b + 1 : t;
		for (int i = 0; names[i]; i++) if (!strcmp(b, names[i])) hit = true;
	}
	if (d) closedir(d);
	return hit;
}

/* before the backend is made: wlroots reads its variables then */
void gpu_prepare(void) {
	static const char *const vm[] = { "vmwgfx", "vboxvideo", "bochs-drm", "cirrus", "qxl", "hyperv_drm", "simple-framebuffer", NULL };
	/* the display controllers of ARM boards: their GPUs (VideoCore, Mali, Adreno 5xx and older, Vivante) are all in the slow class */
	static const char *const arm[] = { "vc4-drm", "vc4_drm", "v3d", "rockchip-drm", "sun4i-drm", "meson-drm", "imx-drm", "imx-dcss", "etnaviv", "lima", "panfrost", "exynos-drm", "tegra-drm", NULL };
	bool v = driver_is(vm);
	if (v) setenv("WLR_NO_HARDWARE_CURSORS", "1", 0);
	light = v || driver_is(arm);
	const char *sw = getenv("LIBGL_ALWAYS_SOFTWARE"); software = sw && (!strcmp(sw, "1") || !strcmp(sw, "true"));
	if (software) { light = true; setenv("WLR_RENDERER_ALLOW_SOFTWARE", "1", 0); setenv("WLR_NO_HARDWARE_CURSORS", "1", 0); }
}

/* no OpenGL on this card: start again with the software rasterizer. Returns only if that was tried already. */
void gpu_retry_in_software(struct wh_server *s, char **argv) {
	if (software || getenv("WAYHORN_NO_SOFTWARE")) return;
	wlr_log(WLR_ERROR, "no OpenGL on this graphics card (in a virtual machine: turn 3D acceleration on). Trying again in software: slower");
	setenv("LIBGL_ALWAYS_SOFTWARE", "1", 1);          /* for the programs too: they would fail the same way */
	wlr_backend_destroy(s->backend); s->backend = NULL;  /* gives the seat back */
	wl_display_destroy(s->display);
	char self[512]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);     /* (its real name: "exe" would show in the process list) */
	if (n > 0) { self[n] = 0; execv(self, argv); }
	_exit(1);
}

/* the software rasterizer draws in threads and nothing tells the screen when they are done: wait, or half a picture is shown */
void gpu_finish_frame(struct wh_server *s, struct wlr_buffer *buf) {
	static int timed = -1; if (timed < 0) timed = getenv("WAYHORN_GPU_TIME") != NULL;      /* measuring: how long the card takes for a frame */
	if ((!software && !timed) || !buf) return;
	struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(s->renderer, buf, NULL);
	if (!pass) return;
	struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a);
	glFinish();
	clock_gettime(CLOCK_MONOTONIC, &b);
	wlr_render_pass_submit(pass);
	if (!timed) return;
	static double sum, top; static int n;
	double ms = (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6;
	sum += ms; if (ms > top) top = ms;
	if (++n == 60) { wlr_log(WLR_INFO, "[gpu] 60 frames: %.1f ms each, longest %.1f ms", sum / n, top); sum = top = 0; n = 0; }
}

/* the card's OpenGL ES version, asked inside a small render pass (there the renderer's context is current) */
void gpu_probe(struct wh_server *s) {
	const struct wlr_drm_format_set *set = wlr_renderer_get_texture_formats(s->renderer, s->allocator->buffer_caps);
	const struct wlr_drm_format *f = set ? wlr_drm_format_set_get(set, DRM_FORMAT_ARGB8888) : NULL;
	struct wlr_buffer *b = f ? wlr_allocator_create_buffer(s->allocator, 64, 64, f) : NULL;
	struct wlr_render_pass *pass = b ? wlr_renderer_begin_buffer_pass(s->renderer, b, NULL) : NULL;
	if (pass) {
		const char *v = (const char *)glGetString(GL_VERSION); int major = 0;
		if (v && sscanf(v, "OpenGL ES %d", &major) == 1 && major < 3) {
			const char *r = (const char *)glGetString(GL_RENDERER);
			es2 = true; light = !(r && strstr(r, "Intel") && strstr(r, "HD Graphics"));
		}
		if (getenv("WAYHORN_GLES2")) es2 = true;                                     /* tests: the old cards' way on a new one */
		const char *x = (const char *)glGetString(GL_EXTENSIONS);
		old_gl = es2 && !(x && strstr(x, "GL_OES_standard_derivatives") && strstr(x, "GL_OES_texture_npot"));
		wlr_render_pass_submit(pass);
	}
	if (b) wlr_buffer_drop(b);
}
bool gpu_old_gl(void) { return old_gl; }     /* not even Flip 3D */
bool gpu_es2(void) { return es2; }
bool gpu_light(void) { return light; }
void gpu_set_light(bool on) { light = on; }
