/* Shell supervisor: which shell clients run on which output.
 *
 * Like Vista, the taskbar (with the tray, clock and Start menu), the sidebar and the desktop
 * icons live on the primary monitor only; every monitor gets its own wallpaper.
 * Each client is told its output through $VISTA_OUTPUT. The primary output's name is also
 * published in $XDG_RUNTIME_DIR/vista-primary-output.<display> so long-lived clients (the
 * Start menu) follow it when monitors come and go.
 *
 * The primary output is $VISTA_PRIMARY_OUTPUT or the first line of
 * ~/.config/vista-shell/primary-output when that names a connected output, else the
 * top-left one. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <sys/wait.h>
#include <time.h>
#include <signal.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "vista.h"

struct proc {
	char name[32];     /* binary, e.g. vista-taskbar */
	char output[64];   /* output it was started for */
	pid_t pid;
	time_t window;     /* start of the current minute of crash counting */
	int fails;         /* unexpected deaths in it */
};
static struct proc procs[32];
static int n_procs;
static bool enabled;
static bool ready;   /* the Wayland socket exists, so $WAYLAND_DISPLAY is ours */
static char last_primary[64];

static struct vista_output *find_output(struct vista_server *s, const char *name) {
	struct vista_output *o;
	wl_list_for_each(o, &s->outputs, link)
		if (!strcmp(o->wlr_output->name, name)) return o;
	return NULL;
}

struct wlr_output *primary_output(struct vista_server *s) {
	char want[64] = "";
	const char *env = getenv("VISTA_PRIMARY_OUTPUT");
	if (env) snprintf(want, sizeof want, "%s", env);
	else {
		const char *home = getenv("HOME");
		char path[512];
		if (home) {
			snprintf(path, sizeof path, "%s/.config/vista-shell/primary-output", home);
			FILE *f = fopen(path, "r");
			if (f) {
				if (fgets(want, sizeof want, f)) want[strcspn(want, "\r\n")] = 0;
				fclose(f);
			}
		}
	}
	if (want[0]) {
		struct vista_output *o = find_output(s, want);
		if (o) return o->wlr_output;
	}
	struct wlr_output *best = NULL;
	struct wlr_box bb = {0};
	struct vista_output *o;
	wl_list_for_each(o, &s->outputs, link) {
		struct wlr_box b;
		wlr_output_layout_get_box(s->output_layout, o->wlr_output, &b);
		if (!best || b.x < bb.x || (b.x == bb.x && b.y < bb.y)) { best = o->wlr_output; bb = b; }
	}
	return best;
}

static pid_t spawn_on(const char *name, const char *output) {
	char self[512];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	if (n <= 0) return -1;
	self[n] = 0;
	char *slash = strrchr(self, '/');
	if (slash) *slash = 0;
	char path[640];
	/* "vista-taskbar2" is the taskbar binary in its secondary mode (task buttons and clock, on another monitor) */
	bool second = !strcmp(name, "vista-taskbar2") || !strcmp(name, "vista-desktop2");
	const char *bin = !strcmp(name, "vista-taskbar2") ? "vista-taskbar" : !strcmp(name, "vista-desktop2") ? "vista-desktop" : name;
	snprintf(path, sizeof path, "%s/%s", self, bin);
	pid_t pid = fork();
	if (pid == 0) {
		setenv("VISTA_OUTPUT", output, 1);
		/* the Start menu stays resident (it picks the primary output itself each time it opens) */
		if (!strcmp(name, "vista-startmenu")) execl(path, path, "--daemon", (char *)NULL);
		else if (second) execl(path, path, "--secondary", (char *)NULL);
		else execl(path, path, (char *)NULL);
		_exit(127);
	}
	return pid;
}

static struct proc *find_proc(const char *name, const char *output) {
	for (int i = 0; i < n_procs; i++)
		if (!strcmp(procs[i].name, name) && !strcmp(procs[i].output, output)) return &procs[i];
	return NULL;
}

static void publish_primary(const char *name) {
	if (!strcmp(name, last_primary)) return;
	setenv("VISTA_OUTPUT", name, 1); /* children spawned later (Start menu, terminals) inherit it */
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	if (!rt || !disp) return;
	char path[512], tmp[540];
	snprintf(path, sizeof path, "%s/vista-primary-output.%s", rt, disp);
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	fprintf(f, "%s\n", name);
	fclose(f);
	if (rename(tmp, path) == 0) snprintf(last_primary, sizeof last_primary, "%s", name);
}

static pid_t old_pids[32];
static int n_old;
static time_t restart_deadline;
static struct vista_server *restart_server;

void shell_sync(struct vista_server *s) {
	if (!ready || n_old) return;   /* not while a restart waits for the old clients to go */
	struct wlr_output *prim = primary_output(s);
	if (prim) publish_primary(prim->name);
	if (!enabled) return;

	/* what should be running */
	struct { const char *name; const char *output; } want[32];
	int nw = 0;
	struct vista_output *o;
	/* oldest output first so the order is stable */
	for (struct wl_list *l = s->outputs.prev; l != &s->outputs && nw < 24; l = l->prev) {
		o = wl_container_of(l, o, link);
		want[nw].name = "vista-wallpaper"; want[nw++].output = o->wlr_output->name;
		if (prim && o->wlr_output != prim) {
				want[nw].name = "vista-taskbar2"; want[nw++].output = o->wlr_output->name;
				want[nw].name = "vista-desktop2"; want[nw++].output = o->wlr_output->name; /* its right-click menu */
			}
	}
	if (prim) {
		want[nw].name = "vista-desktop"; want[nw++].output = prim->name;
		want[nw].name = "vista-taskbar"; want[nw++].output = prim->name;
		want[nw].name = "vista-sidebar"; want[nw++].output = prim->name;
		want[nw].name = "vista-startmenu"; want[nw++].output = "*";
		want[nw].name = "vista-polkit-agent"; want[nw++].output = "*";   /* UAC: administrator prompts */
		want[nw].name = "vista-notifyd"; want[nw++].output = "*";         /* desktop notifications (balloons) */
		want[nw].name = "vista-portal"; want[nw++].output = "*";          /* the file chooser and "Show in folder" backends: only ever runs in this session */
	}

	/* stop what is no longer wanted (an unplugged output, or a primary that moved) */
	for (int i = 0; i < n_procs;) {
		bool keep = false;
		for (int j = 0; j < nw; j++)
			if (!strcmp(procs[i].name, want[j].name) && !strcmp(procs[i].output, want[j].output)) keep = true;
		if (keep) { i++; continue; }
		if (procs[i].pid > 1) kill(procs[i].pid, SIGTERM);
		procs[i] = procs[--n_procs];
	}
	/* start what is missing */
	for (int j = 0; j < nw; j++) {
		if (find_proc(want[j].name, want[j].output) || n_procs >= 32) continue;
		pid_t pid = spawn_on(want[j].name, want[j].output);
		struct proc *p = &procs[n_procs++];
		snprintf(p->name, sizeof p->name, "%s", want[j].name);
		snprintf(p->output, sizeof p->output, "%s", want[j].output);
		p->pid = pid;
	}
}

/* True if some process of ours is called `comm` (the kernel's 15-char name). */
static bool process_running(const char *comm) {
	DIR *d = opendir("/proc");
	if (!d) return false;
	struct dirent *e;
	bool found = false;
	uid_t me = getuid();
	while (!found && (e = readdir(d))) {
		if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
		char path[300], name[64] = "";
		struct stat st;
		snprintf(path, sizeof path, "/proc/%s/comm", e->d_name);
		if (stat(path, &st) != 0 || st.st_uid != me) continue;
		FILE *f = fopen(path, "r");
		if (!f) continue;
		if (fgets(name, sizeof name, f)) name[strcspn(name, "\n")] = 0;
		fclose(f);
		found = !strcmp(name, comm);
	}
	closedir(d);
	return found;
}

/* Sound (and Bluetooth audio, which needs WirePlumber's A2DP endpoints) is not part of this session by itself:
 * start the audio stack unless it is already running. Gentoo's launcher starts pipewire, wireplumber and
 * pipewire-pulse; otherwise start them directly. */
static void start_audio(void) {
	if (getenv("VISTA_NO_AUDIO")) return;
	bool all = process_running("pipewire") && process_running("wireplumber") && process_running("pipewire-pulse");
	setenv("ALL", all ? "1" : "0", 1);
	if (fork() == 0) {
		setsid();
		execl("/bin/sh", "sh", "-c",
			"if command -v gentoo-pipewire-launcher >/dev/null 2>&1; then "
			"  exec gentoo-pipewire-launcher restart; "
			"elif command -v systemctl >/dev/null 2>&1 && systemctl --user is-enabled pipewire.socket >/dev/null 2>&1; then "
			"  exec systemctl --user restart pipewire pipewire-pulse wireplumber; "
			"fi; "
			"[ \"$ALL\" = 1 ] && exit 0; "
			"pipewire & wireplumber & exec pipewire-pulse",
			(char *)NULL);
		_exit(127);
	}
}

/* dev: stop every shell client we started and start them again (after rebuilding them) */
/* A restart is two steps: stop the old clients, then start new ones once they are really gone. The wait must not block
 * the compositor (a client shuts down by talking to it), so it is a state shell_watch() finishes from the event loop. */

static struct wl_event_source *restart_timer;
static int restart_tick(void *data);

void shell_restart(struct vista_server *s) {
	if (n_old) return;                       /* already restarting */
	for (int i = 0; i < n_procs && n_old < 32; i++)
		if (procs[i].pid > 1) { kill(procs[i].pid, SIGTERM); old_pids[n_old++] = procs[i].pid; }
	n_procs = 0;
	restart_server = s;
	restart_deadline = time(NULL) + 4;
	if (!n_old) { shell_sync(s); return; }
	if (!restart_timer) restart_timer = wl_event_loop_add_timer(wl_display_get_event_loop(s->display), restart_tick, NULL);
	wl_event_source_timer_update(restart_timer, 100);
}

static void restart_poll(void) {
	if (!n_old) return;
	int alive = 0;
	for (int i = 0; i < n_old; i++) if (old_pids[i] > 1 && kill(old_pids[i], 0) == 0) alive++;
	if (alive && time(NULL) < restart_deadline) return;
	for (int i = 0; i < n_old; i++)                     /* a stuck client does not hold the new one up */
		if (old_pids[i] > 1 && kill(old_pids[i], 0) == 0) kill(old_pids[i], SIGKILL);
	n_old = 0;
	shell_sync(restart_server);
}

/* an idle session draws no frames, so the wait for the old clients has a timer of its own */
static int restart_tick(void *data) {
	(void)data;
	restart_poll();
	if (n_old) wl_event_source_timer_update(restart_timer, 100);
	return 0;
}

/* A shell client that dies (we only remove the ones we stop ourselves) comes back: a crashed taskbar or Start menu
 * must not leave you without one. Four deaths in a minute and we stop trying. Called a few times a second. */
void shell_watch(void) {
	restart_poll();
	static time_t last;
	time_t now = time(NULL);
	if (!ready || !enabled || now == last) return;
	last = now;
	for (int i = 0; i < n_procs; i++) {
		struct proc *p = &procs[i];
		if (p->pid <= 1 || kill(p->pid, 0) == 0 || errno != ESRCH) continue;
		if (now - p->window > 60) { p->window = now; p->fails = 0; }
		if (++p->fails > 4) {
			wlr_log(WLR_ERROR, "%s on %s keeps dying: not restarting it", p->name, p->output);
			p->pid = -1;
			continue;
		}
		wlr_log(WLR_ERROR, "%s on %s died: restarting it", p->name, p->output);
		p->pid = spawn_on(p->name, p->output);
	}
}

/* called once the socket is listening and $WAYLAND_DISPLAY is set */
void shell_ready(struct vista_server *s) {
	ready = true;
	if (getenv("VISTA_RESTARTED") && fork() == 0) {   /* the supervisor started us again after a crash: say so, once the shell is up */
		setsid();
		execl("/bin/sh", "sh", "-c",
			"sleep 6; f=$(ls -t \"${XDG_STATE_HOME:-$HOME/.local/state}\"/vista-shell/crash-*.txt 2>/dev/null | head -1); "
			"notify-send -a 'Windows Vista Desktop' -u critical 'The desktop restarted' "
			"\"The compositor crashed and was restarted; open windows were closed. Report: ${f:-none saved}\" 2>/dev/null; exit 0",
			(char *)NULL);
		_exit(127);
	}
	/* D-Bus-activated services (xdg-desktop-portal and its backends: screen sharing for OBS) start in the session
	 * bus's environment, which does not know our display yet: tell it, and restart portals that already run */
	if (!getenv("VISTA_NO_PORTAL_ENV") && fork() == 0) {
		setsid();
		execl("/bin/sh", "sh", "-c",
			"dbus-update-activation-environment WAYLAND_DISPLAY DISPLAY XDG_CURRENT_DESKTOP XDG_SESSION_TYPE 2>/dev/null; "
			"pkill -x xdg-desktop-por 2>/dev/null; exit 0", (char *)NULL);
		_exit(127);
	}
	shell_sync(s);
}

void shell_enable(struct vista_server *s) {
	enabled = true;
	start_audio();
	if (!getenv("VISTA_NO_WELCOME") && fork() == 0) {                    /* the Welcome Center opens at login (its own checkbox turns that off) */
		setsid();
		execl("/bin/sh", "sh", "-c", "sleep 4; exec vista-explorer --welcome --autostart", (char *)NULL);
		_exit(127);
	}
	shell_sync(s);
}

/* compositor shutting down: outputs vanish one by one, do not react to it */
void shell_disable(void) { enabled = false; }
