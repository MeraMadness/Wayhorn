/* vista-screensaver [--preview NAME]: the screen saver. Started by the compositor after the idle time chosen in Screen
 * Saver Settings (~/.config/vista-shell/screensaver: saver=<id> wait=<minutes> logon=0|1). It covers the screen on
 * the overlay layer and ends on any key, click or real mouse movement; with logon=1 the lock screen follows. */
#define _GNU_SOURCE
#include <signal.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "overlay.h"
#include "savers.h"
#include "ui.h"

static char name[32] = "blank";
static bool logon;
static struct timespec t0;
static double px0 = -1, py0 = -1;

static double now_s(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (ts.tv_sec - t0.tv_sec) + (ts.tv_nsec - t0.tv_nsec) / 1e9;
}

static double leaving = -1;                /* when the lock screen was started: the saver stays up until it has taken over, so the desktop never shows */
static void leave(void) {
	if (leaving >= 0) return;
	if (!logon) { overlay_quit(); return; }
	signal(SIGCHLD, SIG_IGN);
	if (fork() == 0) { setsid(); execlp("vista-lock", "vista-lock", (char *)NULL); _exit(127); }
	leaving = now_s();
}

static void draw(cairo_t *cr, int w, int h, void *user) {
	(void)user;
	/* the overlay measures the ink of every frame: a clip to the whole screen gives a bare paint those bounds */
	cairo_rectangle(cr, 0, 0, w, h);
	cairo_clip(cr);
	saver_draw(name, cr, w, h, now_s());
}
static void motion(double x, double y, void *user) {
	(void)user;
	if (now_s() < 0.8) return;                 /* the pointer entering the new surface is not the user */
	if (px0 < 0) { px0 = x; py0 = y; return; }
	if (hypot(x - px0, y - py0) > 12) leave();
}
static void button(bool pressed, uint32_t b, double x, double y, void *user) { (void)b; (void)x; (void)y; (void)user; if (pressed && now_s() > 0.3) leave(); }
static void key(xkb_keysym_t sym, const char *utf8, void *user) { (void)sym; (void)utf8; (void)user; if (now_s() > 0.3) leave(); }
static void axis(double dy, void *user) { (void)dy; (void)user; if (now_s() > 0.3) leave(); }
static void tick(void *user) { (void)user; if (leaving >= 0 && now_s() - leaving > 1.2) overlay_quit(); }

int main(int argc, char **argv) {
	bool preview = false;
	char path[600], line[128];
	const char *home = getenv("HOME");
	snprintf(path, sizeof path, "%s/.config/vista-shell/screensaver", home ? home : ".");
	FILE *f = fopen(path, "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			if (!strncmp(line, "saver=", 6)) { line[strcspn(line, "\r\n")] = 0; snprintf(name, sizeof name, "%s", line + 6); }
			else if (!strncmp(line, "logon=", 6)) logon = atoi(line + 6) != 0;
		}
		fclose(f);
	}
	for (int i = 1; i + 1 < argc; i++) if (!strcmp(argv[i], "--preview")) { snprintf(name, sizeof name, "%s", argv[i + 1]); preview = true; }
	if (preview) logon = false;
	if (!strcmp(name, "none")) return 0;
	ui_init();
	clock_gettime(CLOCK_MONOTONIC, &t0);
	overlay_tick_ms = 50;                       /* 20 frames a second */
	static const struct overlay_ops ops = { .draw = draw, .motion = motion, .button = button, .key = key, .axis = axis, .tick = tick };
	return overlay_main("screensaver", "screensaver", 3, &ops, NULL);
}
