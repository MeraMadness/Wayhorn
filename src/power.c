/* Idle handling: lock the screen, switch the monitors off, and put the machine to sleep after you stop using it.
 *
 * ~/.config/wayhorn/power (seconds of inactivity, 0 = never; re-read when the file changes):
 *     lock=600        start the lock screen (wayhorn-lock)
 *     screen_off=900  switch the monitors off (any input wakes them)
 *     sleep=1800      suspend the machine (the screen is locked first, unless wake_lock=0)
 *     sleep_net_kbps=50  no sleep while the network moves more than this (KB/s, in + out, over the last 2 minutes):
 *                     a download, Steam, a torrent; 0 = sleep anyway. The screen still locks and switches off.
 *
 * Sleep also waits while a program holds a logind "block" inhibitor for sleep or idle (qBittorrent's "inhibit sleep
 * while downloading", or by hand: elogind-inhibit --what=sleep --why=Download sleep 3h).
 *
 * ~/.config/wayhorn/presentation "presenting=1" (Mobility Center's Presentation Settings): nothing happens either, no
 * screen saver, no lock, the monitors stay on, until it says presenting=0.
 *
 * $XDG_RUNTIME_DIR/wayhorn-awake (the battery flyout's check box): the same while the file is there.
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

static struct { int lock, screen_off, sleep, wake_lock, net_kbps; } cfg = { 600, 900, 1800, 1, 50 };
static struct wlr_idle_notifier_v1 *notifier;
static struct wlr_idle_inhibit_manager_v1 *inhibit_mgr;
static struct wl_listener l_new_inhibitor;
static struct wl_event_source *timer;
static int n_inhibitors;
static int64_t last_activity;
static bool lock_done, off_done, sleep_done, screens_off, saver_done, sleep_held, saver_locks;
static int64_t sleep_recheck;
static long long cfg_mtime, saver_mtime, pres_mtime; static bool presenting;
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
		else if (sscanf(line, "sleep_net_kbps=%d", &v) == 1) cfg.net_kbps = v < 0 ? 0 : v;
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

/* held: the computer is to lock too, so the saver only covers the screen until somebody is back (later on, USR1 tells it the same) */
static void saver_start(bool held) {
	if ((saver_pid = fork()) != 0) return;
	setsid();
	execlp("wayhorn-screensaver", "wayhorn-screensaver", held ? "--held" : (char *)NULL, (char *)NULL);
	_exit(127);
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

/* ---------- what keeps the machine awake (not the screen) ---------- */

/* bytes in + out on every interface but loopback */
static unsigned long long net_bytes(void) {
	FILE *f = fopen("/proc/net/dev", "r");
	if (!f) return 0;
	char line[512];
	unsigned long long sum = 0;
	while (fgets(line, sizeof line, f)) {
		char *colon = strchr(line, ':');
		if (!colon) continue;
		*colon = 0;
		char *name = line;
		while (*name == ' ') name++;
		if (!strcmp(name, "lo")) continue;
		unsigned long long rx, tx, skip;
		if (sscanf(colon + 1, "%llu %llu %llu %llu %llu %llu %llu %llu %llu", &rx, &skip, &skip, &skip, &skip, &skip, &skip, &skip, &tx) == 9)
			sum += rx + tx;
	}
	fclose(f);
	return sum;
}

#define NET_SAMPLES 60                 /* one every 2 s: the last 2 minutes */
static unsigned long long net_ring[NET_SAMPLES];
static int64_t net_when[NET_SAMPLES];
static int net_n, net_i;

static void net_sample(int64_t now) {
	net_ring[net_i] = net_bytes();
	net_when[net_i] = now;
	net_i = (net_i + 1) % NET_SAMPLES;
	if (net_n < NET_SAMPLES) net_n++;
}

/* KB/s over the window; -1 until there are 30 s of samples */
static long net_rate(void) {
	if (net_n < 16) return -1;
	int newest = (net_i + NET_SAMPLES - 1) % NET_SAMPLES, oldest = net_n < NET_SAMPLES ? 0 : net_i;
	int64_t dt = net_when[newest] - net_when[oldest];
	if (dt <= 0 || net_ring[newest] < net_ring[oldest]) return -1;
	return (long)((net_ring[newest] - net_ring[oldest]) * 1000 / (unsigned long long)dt / 1024);
}

/* a "block" inhibitor for sleep or idle from logind (elogind or systemd); "delay" ones (NetworkManager, UPower) do not count */
static bool logind_blocks(char *why, size_t n) {
	FILE *p = popen("elogind-inhibit --list --no-legend 2>/dev/null || systemd-inhibit --list --no-legend 2>/dev/null", "r");
	if (!p) return false;
	char line[512];
	bool found = false;
	while (fgets(line, sizeof line, p)) {
		line[strcspn(line, "\r\n")] = 0;
		size_t len = strlen(line);
		while (len && line[len - 1] == ' ') line[--len] = 0;
		if (len < 5 || strcmp(line + len - 5, "block")) continue;
		if (!strstr(line, "sleep") && !strstr(line, "idle")) continue;
		if (!found) { snprintf(why, n, "%.120s", line); found = true; }
	}
	pclose(p);
	return found;
}

/* why the machine must stay awake now, or NULL */
static const char *stay_awake(char *buf, size_t n) {
	long r = net_rate();
	if (cfg.net_kbps && r >= cfg.net_kbps) { snprintf(buf, n, "the network is busy (%ld KB/s)", r); return buf; }
	char why[160];
	if (logind_blocks(why, sizeof why)) { snprintf(buf, n, "inhibitor: %s", why); return buf; }
	return NULL;
}

/* ---------- the timers ---------- */

static void do_sleep(struct wh_server *s) {
	power_kill_saver();
	/* locked first, so waking up asks for the password; the lock gets a moment to cover the screen */
	run(s->locked || s->kiosk || !cfg.wake_lock ? "loginctl suspend || systemctl suspend || pm-suspend"
	              : "wayhorn-lock & sleep 2; loginctl suspend || systemctl suspend || pm-suspend");
}

/* the battery flyout's "Manually block sleep and screen locking" (shell/battery.c): until it is taken off, or the next log on */
static const char *awake_path(void) {
	static char p[600]; const char *rt = getenv("XDG_RUNTIME_DIR");
	if (!p[0]) snprintf(p, sizeof p, "%s/wayhorn-awake", rt ? rt : "/tmp");
	return p;
}

static int on_timer(void *data) {
	struct wh_server *s = data;
	wl_event_source_timer_update(timer, 2000);
	if (cfg_stamp() != cfg_mtime) cfg_load();
	if (stamp("screensaver") != saver_mtime) saver_load();
	if (stamp("presentation") != pres_mtime) {               /* Mobility Center: a presentation is on */
		const char *home = getenv("HOME"); char p[600], line[64]; snprintf(p, sizeof p, "%s/.config/wayhorn/presentation", home ? home : ".");
		pres_mtime = stamp("presentation"); presenting = false;
		FILE *f = fopen(p, "r"); if (f) { while (fgets(line, sizeof line, f)) if (!strncmp(line, "presenting=1", 12)) presenting = true; fclose(f); }
		wlr_log(WLR_INFO, "power: %s", presenting ? "presenting: no screen saver, lock, screen off or sleep" : "not presenting");
	}
	int64_t now = now_ms();
	net_sample(now);
	bool inh = inhibited(s) || presenting || access(awake_path(), F_OK) == 0;
	wlr_idle_notifier_v1_set_inhibited(notifier, inh);
	if (inh) { last_activity = now; return 0; }       /* the clock starts again once the video / game stops */
	int64_t idle = (now - last_activity) / 1000;
	if (strcmp(saver_name, "none") && !saver_done && !s->locked && idle >= (getenv("WAYHORN_SAVER_SECONDS") ? atoi(getenv("WAYHORN_SAVER_SECONDS")) : (int64_t)saver_wait * 60)) {      /* (the variable: for tests) */
		saver_done = true; wlr_log(WLR_INFO, "power: idle for %lld s, screen saver %s", (long long)idle, saver_name);
		bool both = cfg.lock && idle >= cfg.lock && !lock_done && !s->kiosk;                 /* the same minute for both */
		if (!(saver_pid > 0 && kill(saver_pid, 0) == 0)) { saver_start(both); if (both) lock_done = saver_locks = true; }
	}
	if (saver_locks && !s->locked && !(saver_pid > 0 && kill(saver_pid, 0) == 0)) { saver_locks = false; wlr_log(WLR_INFO, "power: the screen saver ended, locking"); run("wayhorn-lock"); }      /* the saver ended by itself: the desktop must not stay open */
	if (cfg.lock && idle >= cfg.lock && !lock_done) {
		lock_done = true;
		/* a screen saver is on: the lock screen would close it at once (both wait 10 minutes unless told otherwise). It stays, and the lock
		 * comes with the first key or movement (power_activity); USR1 tells it to cover the screen until then */
		if (saver_pid > 0 && kill(saver_pid, 0) == 0 && !s->locked && !s->kiosk) { saver_locks = true; kill(saver_pid, SIGUSR1); wlr_log(WLR_INFO, "power: idle for %lld s, the lock waits behind the screen saver", (long long)idle); }
		else if (!s->locked && !s->kiosk) run("wayhorn-lock");      /* the logon screen has nobody to lock: its own user has no password, and nobody could get in */
	}
	if (cfg.screen_off && idle >= cfg.screen_off && !off_done) {
		off_done = true;
		outputs_power(s, false);
	}
	if (cfg.sleep && idle >= cfg.sleep && !sleep_done && now >= sleep_recheck) {
		char why[200];
		const char *busy = stay_awake(why, sizeof why);
		if (busy) {                                   /* a download: look again in a minute */
			if (!sleep_held) wlr_log(WLR_INFO, "power: not sleeping yet, %s", busy);
			sleep_held = true;
			sleep_recheck = now + 60000;
		} else {
			if (sleep_held) wlr_log(WLR_INFO, "power: nothing keeps the machine awake any more, sleeping");
			sleep_done = true;
			sleep_held = false;
			do_sleep(s);
		}
	}
	return 0;
}

/* the screensaver must not outlive the lock: a saver still on screen after the password (or before it, when the machine slept while it ran) would
 * ask for the password a second time when it ends */
void power_kill_saver(void) {
	if (saver_pid > 0) { kill(saver_pid, SIGTERM); saver_pid = 0; }
}
void power_lock_changed(struct wh_server *s, bool locked) { (void)s; saver_locks = false; power_kill_saver(); last_activity = now_ms(); lock_done = off_done = sleep_done = saver_done = false; (void)locked; }

/* any input: the user is there */
void power_activity(struct wh_server *s) {
	int64_t now = now_ms();
	/* a 1000+ Hz mouse calls this on every event: the idle clocks only need it a few times a second */
	if (now - last_activity < 100 && !screens_off) { last_activity = now; return; }
	last_activity = now;
	if (notifier) wlr_idle_notifier_v1_notify_activity(notifier, s->seat);
	if (screens_off) outputs_power(s, true);
	if (saver_locks) { saver_locks = false; wlr_log(WLR_INFO, "power: somebody is back, locking"); if (!s->locked) run("wayhorn-lock"); }
	lock_done = off_done = sleep_done = saver_done = sleep_held = false;
	sleep_recheck = 0;
}

/* dev / scripting: `idle lock|off|sleep|poke` on the compositor socket */
void power_force(struct wh_server *s, const char *what) {
	if (!strncmp(what, "poke", 4)) power_activity(s);
	else if (!strncmp(what, "saver", 5)) saver_start(false);
	else if (!strncmp(what, "lock", 4)) { if (!s->locked && !s->kiosk) run("wayhorn-lock"); }
	else if (!strncmp(what, "off", 3)) outputs_power(s, false);
	else if (!strncmp(what, "sleep", 5)) do_sleep(s);
}

void power_init(struct wh_server *s) {
	unlink(awake_path());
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
