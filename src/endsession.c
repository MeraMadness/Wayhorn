/* Log Off, Restart and Shut Down the way Vista does them (measured in the VM, 2026-12-15):
 *   1. the taskbar, desktop icons and Sidebar go at once, the windows are asked to close: for about two seconds only the
 *      wallpaper and the closing windows are left;
 *   2. the logon background with the busy circle and "Logging off..." (Log Off) or "Shutting down..." (Restart and
 *      Shut Down alike: Vista never says "Restarting..."), the logo at the bottom and the keyboard layout button, while
 *      the Logoff / Exit Windows sound plays;
 *   3. the session ends (Log Off), or logind restarts / powers off the machine with that screen still up.
 * Started by `endsession logoff|restart|shutdown` on the compositor's socket (tools/wayhorn-endsession). The screen is
 * the compositor's own, above everything, the lock screen included, so it lasts until the very end. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>

#include "wayhorn.h"

#define CLOSE_MIN_MS 1500       /* the wallpaper alone, at least (the VM: 1.7 to 2.3 s) */
#define CLOSE_MAX_MS 5000       /* windows that will not close are left to the session's end */
#define FRAME_MS 45             /* the busy circle: 18 frames in 0.8 s (the VM) */
#define STATUS_MIN_MS 1000      /* "Logging off..." stays at least this long; "Shutting down..." 2 s */
#define STATUS_MAX_MS 6000      /* the sound has not finished by then: go on anyway */
#define GIVE_UP_MS 20000        /* logind did not restart / power off (refused, inhibited): give the desktop back */
#define HOLD_LOST_MS 20000      /* the seat went first: the display manager is stopped later, the machine powers off anyway */
#define HOLD_MS 3000            /* SIGTERM while powering off: stay (with the screen up) until the display manager is gone */

enum { E_IDLE, E_CLOSING, E_STATUS, E_FINAL };
enum { K_LOGOFF, K_RESTART, K_SHUTDOWN };

static struct {
	struct wh_server *s;
	int phase, kind, frame;
	long t0, t_status;
	pid_t sound;
	struct wlr_scene_tree *tree;
	struct wlr_scene_buffer *spin[8];
	int n_spin;
	struct wl_event_source *tick, *hold;
	pid_t dm[8]; int n_dm;      /* the display manager (sddm, gdm...) and its display servers, found when powering off */
	long t_hold, hold_ms;
} E;

static long now_ms(void) {
	struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000;
}

bool endsession_active(void) { return E.phase != E_IDLE; }

static int n_windows(void) { return wl_list_length(&E.s->views); }

static void show_status(void) {
	struct wh_server *s = E.s;
	const char *text = E.kind == K_LOGOFF ? "Logging off..." : "Shutting down...";
	E.tree = wlr_scene_tree_create(&s->scene->tree);           /* the scene's top: above the lock screen too */
	wlr_scene_node_raise_to_top(&E.tree->node);
	struct wh_output *o;
	wl_list_for_each(o, &s->outputs, link) {
		struct wlr_box b; wlr_output_layout_get_box(s->output_layout, o->wlr_output, &b);
		if (b.width < 1 || b.height < 1) continue;
		int sx, sy;
		struct wlr_buffer *buf = frame_endsession_screen(b.width, b.height, text, &sx, &sy);
		struct wlr_scene_buffer *bg = wlr_scene_buffer_create(E.tree, buf);
		wlr_buffer_drop(buf);
		wlr_scene_node_set_position(&bg->node, b.x, b.y);
		if (sx >= 0 && E.n_spin < 8) {
			struct wlr_scene_buffer *sp = wlr_scene_buffer_create(E.tree, frame_busy_circle(0));
			wlr_scene_node_set_position(&sp->node, b.x + sx, b.y + sy);
			E.spin[E.n_spin++] = sp;
		}
	}
	wlr_cursor_unset_image(s->cursor);
	E.t_status = now_ms();
	/* Vista plays the Logoff sound on log off and Exit Windows on restart / shut down; the compositor must not play
	 * Logoff a second time as it quits (main.c) */
	const char *rt = getenv("XDG_RUNTIME_DIR");
	char q[512]; snprintf(q, sizeof q, "%s/wayhorn-quiet-exit", rt ? rt : "/tmp");
	FILE *f = fopen(q, "w"); if (f) fclose(f);
	E.sound = spawn(E.kind == K_LOGOFF ? "exec wayhorn-sound WindowsLogoff --wait 5000"
	                                   : "exec wayhorn-sound SystemExit --wait 5000");
	E.phase = E_STATUS;
}

/* The display manager's daemon and what it draws with. Powering off, the session and the display manager are stopped
 * around the same time (OpenRC stops the display-manager service, systemd both units at once): if the compositor leaves
 * first, its VT goes back to the display manager's, where SDDM's X server still shows the greeter for an instant. So the
 * compositor waits for the daemon and its display servers / greeters (its children) to be gone. */
static bool proc_info(long pid, char *comm, size_t n, long *ppid) {
	char p[64], buf[512]; snprintf(p, sizeof p, "/proc/%ld/stat", pid);
	FILE *f = fopen(p, "r"); if (!f) return false;
	bool ok = fgets(buf, sizeof buf, f) != NULL; fclose(f); if (!ok) return false;
	char *l = strchr(buf, '('), *r = strrchr(buf, ')'); if (!l || !r || r < l) return false;
	snprintf(comm, n, "%.*s", (int)(r - l - 1), l + 1);
	return sscanf(r + 2, "%*c %ld", ppid) == 1;
}
static void find_display_manager(void) {
	static const char *dms[] = { "sddm", "gdm", "gdm3", "lightdm", "greetd", "lxdm", "ly", "slim", NULL };
	static const char *drawers[] = { "X", "Xorg", "Xwayland", "sddm-greeter", "kwin_wayland", "weston", "cage", "gnome-shell", "lightdm-gtk-gre", "lightdm-slick-g", NULL };
	E.n_dm = 0;
	DIR *d = opendir("/proc"); struct dirent *de;
	while (d && (de = readdir(d)) && !E.n_dm) {                        /* the daemon */
		char *end; long pid = strtol(de->d_name, &end, 10), pp; char comm[64]; if (*end || pid <= 1) continue;
		if (!proc_info(pid, comm, sizeof comm, &pp)) continue;
		for (int i = 0; dms[i]; i++) if (!strcmp(comm, dms[i])) { E.dm[E.n_dm++] = (pid_t)pid; break; }
	}
	if (d) { rewinddir(d);
		while (E.n_dm && E.n_dm < 8 && (de = readdir(d))) {              /* its display servers and greeters */
			char *end; long pid = strtol(de->d_name, &end, 10), pp; char comm[64]; if (*end || pid <= 1) continue;
			if (!proc_info(pid, comm, sizeof comm, &pp) || pp != E.dm[0]) continue;
			for (int i = 0; drawers[i]; i++) if (!strncmp(comm, drawers[i], strlen(drawers[i])) && (strlen(drawers[i]) > 2 || !strcmp(comm, drawers[i]))) { E.dm[E.n_dm++] = (pid_t)pid; break; }
		}
		closedir(d); }
}
static bool dm_alive(void) {                                          /* root's processes answer EPERM: still alive */
	for (int i = 0; i < E.n_dm; i++) if (E.dm[i] > 0 && (kill(E.dm[i], 0) == 0 || errno == EPERM)) return true;
	return false;
}

static int on_hold(void *data) {
	(void)data;
	bool dm_gone = !dm_alive();
	if (dm_gone || now_ms() - E.t_hold >= E.hold_ms) { wlr_log(WLR_INFO, "endsession: leaving (%s)", dm_gone ? "display manager gone" : "waited long enough"); wl_display_terminate(E.s->display); return 0; }
	wl_event_source_timer_update(E.hold, 50);
	return 0;
}
/* SIGTERM, or the seat gone (true when it is held back): powering off or restarting, the session must outlive the display
 * manager, or it sees the session end and starts its greeter again before it is stopped itself. The seat goes first when
 * the init system stops seatd before the display manager (OpenRC: nothing orders them), seconds before it: wait longer. */
bool endsession_hold_quit(bool seat_lost) {
	if (E.phase != E_FINAL || E.kind == K_LOGOFF) return false;
	if (seat_lost && E.hold_ms < HOLD_LOST_MS) E.hold_ms = HOLD_LOST_MS;
	if (E.hold) return true;                                           /* already waiting */
	if (E.hold_ms < HOLD_MS) E.hold_ms = HOLD_MS;
	E.t_hold = now_ms();
	E.hold = wl_event_loop_add_timer(wl_display_get_event_loop(E.s->display), on_hold, NULL);
	on_hold(NULL);
	return true;
}

static void finish(void) {
	E.phase = E_FINAL;
	struct wh_output *o; wl_list_for_each(o, &E.s->outputs, link) { struct wlr_box b; wlr_output_layout_get_box(E.s->output_layout, o->wlr_output, &b); frame_endsession_save(b.width, b.height); break; }
	if (E.kind == K_LOGOFF) { wl_display_terminate(E.s->display); return; }
	find_display_manager();
	if (getenv("WAYHORN_ENDSESSION_DM")) {                             /* tests: stand-ins, "pid,pid,..." */
		E.n_dm = 0; for (char *p = getenv("WAYHORN_ENDSESSION_DM"); *p && E.n_dm < 8; ) { E.dm[E.n_dm++] = (pid_t)strtol(p, &p, 10); if (*p == ',') p++; else break; }
	}
	{ char l[120] = ""; for (int i = 0; i < E.n_dm; i++) snprintf(l + strlen(l), sizeof l - strlen(l), " %d", (int)E.dm[i]); wlr_log(WLR_INFO, "endsession: display manager:%s", E.n_dm ? l : " none found"); }
	if (getenv("WAYHORN_ENDSESSION_DRY")) { wlr_log(WLR_INFO, "endsession: dry run, not calling logind"); return; }   /* tests */
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		execl("/bin/sh", "sh", "-c", E.kind == K_RESTART ? "loginctl reboot || systemctl reboot"
		                                                 : "loginctl poweroff || systemctl poweroff", (char *)NULL);
		_exit(127);
	}
}

/* logind said no: take the screen away and bring the shell back (the windows are gone, as after a log on) */
static void give_up(void) {
	wlr_log(WLR_ERROR, "endsession: the machine did not %s, back to the desktop", E.kind == K_RESTART ? "restart" : "power off");
	if (E.tree) wlr_scene_node_destroy(&E.tree->node);
	E.tree = NULL; E.n_spin = 0;
	const char *rt = getenv("XDG_RUNTIME_DIR");
	char q[512]; snprintf(q, sizeof q, "%s/wayhorn-quiet-exit", rt ? rt : "/tmp");
	unlink(q);
	wlr_cursor_set_xcursor(E.s->cursor, E.s->xcursor_mgr, "default");
	shell_resume(E.s);
	E.phase = E_IDLE;
}

static int on_tick(void *data) {
	(void)data;
	long t = now_ms();
	switch (E.phase) {
	case E_CLOSING:
		if ((t - E.t0 >= CLOSE_MIN_MS && n_windows() == 0) || t - E.t0 >= CLOSE_MAX_MS) show_status();
		break;
	case E_STATUS: {
		long shown = t - E.t_status;
		bool sound_done = E.sound <= 0 || kill(E.sound, 0) != 0;
		if ((sound_done && shown >= (E.kind == K_LOGOFF ? STATUS_MIN_MS : 2 * STATUS_MIN_MS)) || shown >= STATUS_MAX_MS) finish();
		break;
	}
	case E_FINAL:
		if (E.kind != K_LOGOFF && t - E.t_status > STATUS_MAX_MS + GIVE_UP_MS) { give_up(); return 0; }
		break;
	default: return 0;
	}
	if (E.n_spin) {
		E.frame = (int)((t - E.t_status) / FRAME_MS);
		for (int i = 0; i < E.n_spin; i++) wlr_scene_buffer_set_buffer(E.spin[i], frame_busy_circle(E.frame));
	}
	if (E.phase != E_IDLE) wl_event_source_timer_update(E.tick, E.n_spin ? FRAME_MS : 100);
	return 0;
}

void endsession_start(struct wh_server *s, const char *what) {
	if (E.phase != E_IDLE) return;
	int kind;
	if (!strncmp(what, "logoff", 6)) kind = K_LOGOFF;
	else if (!strncmp(what, "restart", 7)) kind = K_RESTART;
	else if (!strncmp(what, "shutdown", 8)) kind = K_SHUTDOWN;
	else { wlr_log(WLR_ERROR, "endsession: unknown '%s'", what); return; }
	E.s = s; E.kind = kind; E.phase = E_CLOSING; E.t0 = now_ms(); E.n_spin = 0; E.sound = 0;
	wlr_log(WLR_INFO, "endsession: %s", what);
	shell_stop();
	wlr_seat_keyboard_notify_clear_focus(s->seat);
	struct wh_view *v, *tmp;
	wl_list_for_each_safe(v, tmp, &s->views, link) view_close(v);
	if (!E.tick) E.tick = wl_event_loop_add_timer(wl_display_get_event_loop(s->display), on_tick, NULL);
	wl_event_source_timer_update(E.tick, 100);
}
