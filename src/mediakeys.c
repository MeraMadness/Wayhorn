/* The multimedia keys of a laptop: volume, mute, microphone mute, screen brightness, and the player keys.
 *
 * Each key runs a command; the defaults are the two helper scripts of tools/ (wayhorn-volumectl, wayhorn-brightness), which work with
 * PipeWire, PulseAudio or ALSA and with brightnessctl, light or logind, and `playerctl` for the player keys. Any of them can be replaced in
 * ~/.config/wayhorn/keys:   volume_up=...   volume_down=...   mute=...   mic_mute=...   brightness_up=...   brightness_down=...
 *                               play=...   next=...   previous=...   stop=...
 * Held down, volume and brightness repeat (the compositor does it: clients only get repeats for the keys they receive). */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "wayhorn.h"

enum { A_VUP, A_VDOWN, A_MUTE, A_MIC, A_BUP, A_BDOWN, A_PLAY, A_NEXT, A_PREV, A_STOP, A_COUNT };
static const char *cmd[A_COUNT] = {
	[A_VUP] = "wayhorn-volumectl up", [A_VDOWN] = "wayhorn-volumectl down", [A_MUTE] = "wayhorn-volumectl mute", [A_MIC] = "wayhorn-volumectl micmute",   /* not wayhorn-volume: that is the tray flyout */
	[A_BUP] = "wayhorn-brightness up", [A_BDOWN] = "wayhorn-brightness down",
	[A_PLAY] = "playerctl play-pause", [A_NEXT] = "playerctl next", [A_PREV] = "playerctl previous", [A_STOP] = "playerctl stop",
};
static const char *names[A_COUNT] = { "volume_up", "volume_down", "mute", "mic_mute", "brightness_up", "brightness_down", "play", "next", "previous", "stop" };
static char *custom[A_COUNT];

static struct { struct wl_event_source *timer; int action; bool loaded; } M;

static void load_config(void) {
	M.loaded = true;
	const char *home = getenv("HOME"), *xc = getenv("XDG_CONFIG_HOME"); char path[700], line[400];
	if (xc && *xc) snprintf(path, sizeof path, "%s/wayhorn/keys", xc); else snprintf(path, sizeof path, "%s/.config/wayhorn/keys", home ? home : ".");
	FILE *f = fopen(path, "r"); if (!f) return;
	while (fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		char *eq = strchr(line, '='); if (!eq || line[0] == '#') continue;
		*eq = 0;
		for (int i = 0; i < A_COUNT; i++) if (!strcmp(line, names[i]) && eq[1]) { free(custom[i]); custom[i] = strdup(eq + 1); cmd[i] = custom[i]; }
	}
	fclose(f);
}

static void run(int a) { if (cmd[a] && *cmd[a]) spawn(cmd[a]); }

static int on_repeat(void *data) {
	(void)data;
	if (M.action < 0) return 0;
	run(M.action);
	wl_event_source_timer_update(M.timer, 70);
	return 0;
}

static int action_for(xkb_keysym_t s) {
	switch (s) {
	case XKB_KEY_XF86AudioRaiseVolume: return A_VUP;
	case XKB_KEY_XF86AudioLowerVolume: return A_VDOWN;
	case XKB_KEY_XF86AudioMute: return A_MUTE;
	case XKB_KEY_XF86AudioMicMute: return A_MIC;
	case XKB_KEY_XF86MonBrightnessUp: return A_BUP;
	case XKB_KEY_XF86MonBrightnessDown: return A_BDOWN;
	case XKB_KEY_XF86AudioPlay: case XKB_KEY_XF86AudioPause: return A_PLAY;
	case XKB_KEY_XF86AudioNext: return A_NEXT;
	case XKB_KEY_XF86AudioPrev: return A_PREV;
	case XKB_KEY_XF86AudioStop: return A_STOP;
	}
	return -1;
}

/* True when the key was one of ours (it is then not passed on). */
bool mediakeys_key(struct wh_server *s, const xkb_keysym_t *syms, int n, bool pressed) {
	int a = -1;
	for (int i = 0; i < n && a < 0; i++) a = action_for(syms[i]);
	if (a < 0) return false;
	if (!M.loaded) load_config();
	if (!M.timer) M.timer = wl_event_loop_add_timer(wl_display_get_event_loop(s->display), on_repeat, NULL);
	if (pressed) {
		run(a);
		if (a == A_VUP || a == A_VDOWN || a == A_BUP || a == A_BDOWN) { M.action = a; wl_event_source_timer_update(M.timer, 400); }
	} else if (M.action == a) { M.action = -1; wl_event_source_timer_update(M.timer, 0); }
	return true;
}
