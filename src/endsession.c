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

#include "wayhorn.h"

#define CLOSE_MIN_MS 1500       /* the wallpaper alone, at least (the VM: 1.7 to 2.3 s) */
#define CLOSE_MAX_MS 5000       /* windows that will not close are left to the session's end */
#define FRAME_MS 45             /* the busy circle: 18 frames in 0.8 s (the VM) */
#define STATUS_MIN_MS 1000      /* "Logging off..." stays at least this long; "Shutting down..." 2 s */
#define STATUS_MAX_MS 6000      /* the sound has not finished by then: go on anyway */
#define GIVE_UP_MS 20000        /* logind did not restart / power off (refused, inhibited): give the desktop back */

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
	struct wl_event_source *tick;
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
		if (E.n_spin < 8) {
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

static void finish(void) {
	E.phase = E_FINAL;
	if (E.kind == K_LOGOFF) { wl_display_terminate(E.s->display); return; }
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
