/* Idle handling: lock the screen, switch the monitors off, and put the machine to sleep after you stop using it.
 *
 * ~/.config/wayhorn/power (seconds of inactivity, 0 = never; re-read when the file changes):
 *     lock=600        start the lock screen (wayhorn-lock)
 *     screen_off=900  switch the monitors off (any input wakes them)
 *     sleep=1800      suspend the machine (the screen is locked first, unless wake_lock=0)
 *
 * Nothing happens while something holds an idle inhibitor (video players, browsers playing video, apps that use
 * the idle-inhibit protocol) or while a window is fullscreen (games, movies): the timers start over. The compositor
 * also speaks ext-idle-notify, so clients such as swayidle see the same activity. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>

#include "wayhorn.h"

static struct { int lock, screen_off, sleep, wake_lock; } cfg = { 600, 900, 1800, 1 };
static struct wlr_idle_notifier_v1 *notifier;
static struct wlr_idle_inhibit_manager_v1 *inhibit_mgr;
static struct wl_listener l_new_inhibitor;
static struct wl_event_source *timer;
static int n_inhibitors;
static int64_t last_activity;
static bool lock_done, off_done, sleep_done, screens_off, saver_done;
static long long cfg_mtime, saver_mtime;
static char saver_name[32] = "none";
static int saver_wait = 10;         /* minutes */
static pid_t saver_pid;

struct inhibitor { struct wl_listener destroy; };

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void cfg_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/power", home ? home : ".");
}

static long long cfg_stamp(void) {
	char p[600];
	struct stat st;
	cfg_path(p, sizeof p);
	return stat(p, &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
}

static void cfg_load(void) {
	char p[600], line[128];
	cfg_path(p, sizeof p);
	cfg_mtime = cfg_stamp();
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		int v;
		if (sscanf(line, "lock=%d", &v) == 1) cfg.lock = v < 0 ? 0 : v;
		else if (sscanf(line, "screen_off=%d", &v) == 1) cfg.screen_off = v < 0 ? 0 : v;
		else if (sscanf(line, "sleep=%d", &v) == 1) cfg.sleep = v < 0 ? 0 : v;
		else if (sscanf(line, "wake_lock=%d", &v) == 1) cfg.wake_lock = v != 0;   /* Power Options: password protection on wakeup */
	}
	fclose(f);
}

static long long stamp(const char *name) {
	const char *home = getenv("HOME");
	char p[600];
	struct stat st;
	snprintf(p, sizeof p, "%s/.config/wayhorn/%s", home ? home : ".", name);
	return stat(p, &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
}

/* ~/.config/wayhorn/screensaver: saver=<id> wait=<minutes> (Screen Saver Settings writes it) */
static void saver_load(void) {
	const char *home = getenv("HOME");
	char p[600], line[128];
	snprintf(p, sizeof p, "%s/.config/wayhorn/screensaver", home ? home : ".");
	saver_mtime = stamp("screensaver");
	FILE *f = fopen(p, "r");
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		int v;
		if (!strncmp(line, "saver=", 6)) { line[strcspn(line, "\r\n")] = 0; snprintf(saver_name, sizeof saver_name, "%s", line + 6); }
		else if (sscanf(line, "wait=%d", &v) == 1) saver_wait = v < 1 ? 1 : v;
	}
	fclose(f);
}

static void run(const char *cmd) {
	if (fork() == 0) {
		setsid();
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
}

/* ---------- monitors on / off ---------- */

static void outputs_power(struct wh_server *s, bool on) {
	struct wh_output *o;
	wl_list_for_each(o, &s->outputs, link) {
		struct wlr_output *wo = o->wlr_output;
		struct wlr_output_state st;
		wlr_output_state_init(&st);
		wlr_output_state_set_enabled(&st, on);
		if (on && wo->current_mode) wlr_output_state_set_mode(&st, wo->current_mode);
		wlr_output_commit_state(wo, &st);
		wlr_output_state_finish(&st);
		if (on) wlr_output_schedule_frame(wo);
	}
	screens_off = !on;
}

/* ---------- inhibitors ---------- */

static void on_inhibitor_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct inhibitor *i = wl_container_of(l, i, destroy);
	n_inhibitors--;
	wl_list_remove(&i->destroy.link);
	free(i);
}

static void on_new_inhibitor(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_idle_inhibitor_v1 *inh = data;
	struct inhibitor *i = calloc(1, sizeof *i);
	i->destroy.notify = on_inhibitor_destroy;
	wl_signal_add(&inh->events.destroy, &i->destroy);
	n_inhibitors++;
}

static bool inhibited(struct wh_server *s) {
	if (n_inhibitors > 0) return true;
	struct wh_view *v;
	wl_list_for_each(v, &s->views, link)             /* a fullscreen window: a game or a movie */
		if (v->fullscreen && v->ftl && !v->minimized && wm_visible(v)) return true;
	return false;
}

/* ---------- the timers ---------- */

static void do_sleep(struct wh_server *s) {
	power_kill_saver();
	/* locked first, so waking up asks for the password; the lock gets a moment to cover the screen */
	run(s->locked || !cfg.wake_lock ? "loginctl suspend || systemctl suspend || pm-suspend"
	              : "wayhorn-lock & sleep 2; loginctl suspend || systemctl suspend || pm-suspend");
}

static int on_timer(void *data) {
	struct wh_server *s = data;
	wl_event_source_timer_update(timer, 2000);
	if (cfg_stamp() != cfg_mtime) cfg_load();
	if (stamp("screensaver") != saver_mtime) saver_load();
	int64_t now = now_ms();
	bool inh = inhibited(s);
	wlr_idle_notifier_v1_set_inhibited(notifier, inh);
	if (inh) { last_activity = now; return 0; }       /* the clock starts again once the video / game stops */
	int64_t idle = (now - last_activity) / 1000;
	if (strcmp(saver_name, "none") && !saver_done && !s->locked && idle >= (int64_t)saver_wait * 60) {
		saver_done = true;
		if (!(saver_pid > 0 && kill(saver_pid, 0) == 0) && (saver_pid = fork()) == 0) {
			setsid();
			execlp("wayhorn-screensaver", "wayhorn-screensaver", (char *)NULL);
			_exit(127);
		}
	}
	if (cfg.lock && idle >= cfg.lock && !lock_done) {
		lock_done = true;
		if (!s->locked) run("wayhorn-lock");
	}
	if (cfg.screen_off && idle >= cfg.screen_off && !off_done) {
		off_done = true;
		outputs_power(s, false);
	}
	if (cfg.sleep && idle >= cfg.sleep && !sleep_done) {
		sleep_done = true;
		do_sleep(s);
	}
	return 0;
}

/* the screensaver must not outlive the lock: a saver still on screen after the password (or before it, when the machine slept while it ran) would
 * ask for the password a second time when it ends */
void power_kill_saver(void) {
	if (saver_pid > 0) { kill(saver_pid, SIGTERM); saver_pid = 0; }
	run("pkill -x wayhorn-screens");
}
void power_lock_changed(struct wh_server *s, bool locked) { (void)s; power_kill_saver(); last_activity = now_ms(); lock_done = off_done = sleep_done = saver_done = false; (void)locked; }

/* any input: the user is there */
void power_activity(struct wh_server *s) {
	last_activity = now_ms();
	if (notifier) wlr_idle_notifier_v1_notify_activity(notifier, s->seat);
	if (screens_off) outputs_power(s, true);
	lock_done = off_done = sleep_done = saver_done = false;
}

/* dev / scripting: `idle lock|off|sleep|poke` on the compositor socket */
void power_force(struct wh_server *s, const char *what) {
	if (!strncmp(what, "poke", 4)) power_activity(s);
	else if (!strncmp(what, "saver", 5)) { if ((saver_pid = fork()) == 0) { setsid(); execlp("wayhorn-screensaver", "wayhorn-screensaver", (char *)NULL); _exit(127); } }
	else if (!strncmp(what, "lock", 4)) { if (!s->locked) run("wayhorn-lock"); }
	else if (!strncmp(what, "off", 3)) outputs_power(s, false);
	else if (!strncmp(what, "sleep", 5)) do_sleep(s);
}

void power_init(struct wh_server *s) {
	cfg_load();
	saver_load();
	last_activity = now_ms();
	notifier = wlr_idle_notifier_v1_create(s->display);
	inhibit_mgr = wlr_idle_inhibit_v1_create(s->display);
	if (inhibit_mgr) {
		l_new_inhibitor.notify = on_new_inhibitor;
		wl_signal_add(&inhibit_mgr->events.new_inhibitor, &l_new_inhibitor);
	}
	timer = wl_event_loop_add_timer(wl_display_get_event_loop(s->display), on_timer, s);
	wl_event_source_timer_update(timer, 2000);
}

void power_fini(void) {
	if (timer) { wl_event_source_remove(timer); timer = NULL; }
	if (inhibit_mgr) wl_list_remove(&l_new_inhibitor.link);
}
