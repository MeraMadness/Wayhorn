/* Wayhorn Media Center: gamepads and remote controls.
 *
 * Gamepads: SDL2's game controller API, which knows the layout of nearly every pad (its database, plus automatic
 * mappings for unknown ones on Linux); pads come and go while Media Center runs. Only while Media Center has the
 * keyboard focus, so a pad used in a game does not drive it too.
 *   D-pad / left stick: arrows (repeating)   A: OK   B: Back   X: More Info   Y: Play / Pause
 *   Start / Guide: the Start page   Back (Select): Stop   LB / RB: Page Up / Down (channel - / +)
 *   LT / RT: Rewind / Fast Forward   right stick up / down: volume
 *
 * Remote controls: an IR receiver the kernel knows (the Media Center remote's eHome / MCE receivers, and most others
 * with an rc keymap) is a keyboard to the compositor: its keys arrive here as evdev codes, many of them without an
 * xkb symbol (KEY_OK, KEY_EPG...), so they are mapped from the code. A remote driven by LIRC (lircd) is read from
 * lircd's socket, by key name. Both give the Media Center remote's buttons: the green button, Guide, Live TV,
 * Recorded TV, My Music / Pictures / Videos, DVD Menu, More Info, Record and the digits. */
#define _GNU_SOURCE
#include <SDL2/SDL.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include "mc.h"

/* ---------- what a button means ---------- */
struct rmap { int code; const char *lirc; unsigned sym; int act; };
static const struct rmap rmaps[] = {
	{ 352, "KEY_OK", XKB_KEY_Return, 0 }, { 28, "KEY_ENTER", XKB_KEY_Return, 0 }, { 0x161, "KEY_SELECT", XKB_KEY_Return, 0 },
	{ 103, "KEY_UP", XKB_KEY_Up, 0 }, { 108, "KEY_DOWN", XKB_KEY_Down, 0 }, { 105, "KEY_LEFT", XKB_KEY_Left, 0 }, { 106, "KEY_RIGHT", XKB_KEY_Right, 0 },
	{ 158, "KEY_BACK", XKB_KEY_XF86Back, 0 }, { 174, "KEY_EXIT", XKB_KEY_XF86Back, 0 }, { 1, "KEY_ESC", XKB_KEY_Escape, 0 },
	{ 0x166, "KEY_INFO", 0, R_MOREINFO }, { 0x1b6, "KEY_CONTEXT_MENU", 0, R_MOREINFO }, { 139, "KEY_MENU", 0, R_MOREINFO },
	{ 226, "KEY_MEDIA", 0, R_HOME }, { 172, "KEY_HOMEPAGE", 0, R_HOME },
	{ 0x16d, "KEY_EPG", 0, R_GUIDE }, { 0x16a, "KEY_PROGRAM", 0, R_GUIDE },
	{ 0x179, "KEY_TV", 0, R_LIVETV }, { 0x16e, "KEY_PVR", 0, R_RECTV }, { 0x185, "KEY_DVD", 0, R_DVD }, { 0x26a, "KEY_ROOT_MENU", 0, R_DVD },
	{ 0x188, "KEY_AUDIO", 0, R_MUSIC }, { 0x187, "KEY_MP3", 0, R_MUSIC }, { 212, "KEY_CAMERA", 0, R_PICTURES }, { 0x1ba, "KEY_IMAGES", 0, R_PICTURES },
	{ 0x189, "KEY_VIDEO", 0, R_VIDEOS }, { 0x181, "KEY_RADIO", 0, R_RADIO }, { 0x182, "KEY_TUNER", 0, R_RADIO },
	{ 207, "KEY_PLAY", XKB_KEY_XF86AudioPlay, 0 }, { 164, "KEY_PLAYPAUSE", XKB_KEY_XF86AudioPlay, 0 }, { 119, "KEY_PAUSE", XKB_KEY_XF86AudioPlay, 0 },
	{ 200, "KEY_PLAYCD", XKB_KEY_XF86AudioPlay, 0 }, { 201, "KEY_PAUSECD", XKB_KEY_XF86AudioPlay, 0 },
	{ 128, "KEY_STOP", XKB_KEY_XF86AudioStop, 0 }, { 166, "KEY_STOPCD", XKB_KEY_XF86AudioStop, 0 },
	{ 167, "KEY_RECORD", 0, R_RECORD }, { 168, "KEY_REWIND", XKB_KEY_XF86AudioRewind, 0 }, { 208, "KEY_FASTFORWARD", XKB_KEY_XF86AudioForward, 0 },
	{ 163, "KEY_NEXTSONG", XKB_KEY_XF86AudioNext, 0 }, { 0x197, "KEY_NEXT", XKB_KEY_XF86AudioNext, 0 },
	{ 165, "KEY_PREVIOUSSONG", XKB_KEY_XF86AudioPrev, 0 }, { 0x19c, "KEY_PREVIOUS", XKB_KEY_XF86AudioPrev, 0 },
	{ 0x192, "KEY_CHANNELUP", XKB_KEY_Page_Up, 0 }, { 0x193, "KEY_CHANNELDOWN", XKB_KEY_Page_Down, 0 },
	{ 104, "KEY_PAGEUP", XKB_KEY_Page_Up, 0 }, { 109, "KEY_PAGEDOWN", XKB_KEY_Page_Down, 0 },
	{ 113, "KEY_MUTE", XKB_KEY_XF86AudioMute, 0 }, { 115, "KEY_VOLUMEUP", XKB_KEY_XF86AudioRaiseVolume, 0 }, { 114, "KEY_VOLUMEDOWN", XKB_KEY_XF86AudioLowerVolume, 0 },
	{ 0x163, "KEY_CLEAR", XKB_KEY_BackSpace, 0 }, { 111, "KEY_DELETE", XKB_KEY_BackSpace, 0 },
	{ 0x200, "KEY_NUMERIC_0", XKB_KEY_0, 0 }, { 0x201, "KEY_NUMERIC_1", XKB_KEY_1, 0 }, { 0x202, "KEY_NUMERIC_2", XKB_KEY_2, 0 },
	{ 0x203, "KEY_NUMERIC_3", XKB_KEY_3, 0 }, { 0x204, "KEY_NUMERIC_4", XKB_KEY_4, 0 }, { 0x205, "KEY_NUMERIC_5", XKB_KEY_5, 0 },
	{ 0x206, "KEY_NUMERIC_6", XKB_KEY_6, 0 }, { 0x207, "KEY_NUMERIC_7", XKB_KEY_7, 0 }, { 0x208, "KEY_NUMERIC_8", XKB_KEY_8, 0 },
	{ 0x209, "KEY_NUMERIC_9", XKB_KEY_9, 0 },
	/* LIRC names for the digits (lircd.conf files use KEY_0..KEY_9) */
	{ -1, "KEY_0", XKB_KEY_0, 0 }, { -1, "KEY_1", XKB_KEY_1, 0 }, { -1, "KEY_2", XKB_KEY_2, 0 }, { -1, "KEY_3", XKB_KEY_3, 0 }, { -1, "KEY_4", XKB_KEY_4, 0 },
	{ -1, "KEY_5", XKB_KEY_5, 0 }, { -1, "KEY_6", XKB_KEY_6, 0 }, { -1, "KEY_7", XKB_KEY_7, 0 }, { -1, "KEY_8", XKB_KEY_8, 0 }, { -1, "KEY_9", XKB_KEY_9, 0 },
};
#define NRMAP ((int)(sizeof rmaps / sizeof *rmaps))

/* a remote's raw key (evdev code from the compositor): true when it is one of the remote's own buttons, which xkb
 * leaves without a symbol; the usual keys (arrows, Enter, media keys) go the keyboard's way */
bool remote_code(uint32_t code, bool down) {
	for (int i = 0; i < NRMAP; i++) {
		if (rmaps[i].code != (int)code) continue;
		/* keys a keyboard has too, with an xkb symbol Media Center already understands: the keyboard's way */
		static const int native[] = { 1, 14, 28, 103, 104, 105, 106, 108, 109, 111, 113, 114, 115, 158, 163, 164, 165, 166 };
		for (int k = 0; k < (int)(sizeof native / sizeof *native); k++) if (native[k] == (int)code) return false;
		if (rmaps[i].act) { if (down) remote_act(rmaps[i].act); }
		else remote_key(rmaps[i].sym, down);
		return true;
	}
	return false;
}

/* ---------- LIRC ---------- */
static int lirc_fd = -1; static double lirc_try; static char lirc_buf[512]; static size_t lirc_len;
static void lirc_connect(double now) {
	if (now - lirc_try < 10) return;
	lirc_try = now;
	static const char *paths[] = { "/run/lirc/lircd", "/var/run/lirc/lircd" };
	for (int i = 0; i < 2; i++) {
		struct stat st; if (stat(paths[i], &st) != 0 || !S_ISSOCK(st.st_mode)) continue;
		int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0); if (fd < 0) return;
		struct sockaddr_un a = { .sun_family = AF_UNIX }; snprintf(a.sun_path, sizeof a.sun_path, "%s", paths[i]);
		if (connect(fd, (struct sockaddr *)&a, sizeof a) == 0) { lirc_fd = fd; lirc_len = 0; return; }
		close(fd);
	}
}
static void lirc_line(char *l) {
	/* "<code> <repeat, hex> <key name> <remote>"; a held button repeats only for the arrows, volume and channel */
	char code[64], name[64]; unsigned rep;
	if (sscanf(l, "%63s %x %63s", code, &rep, name) != 3) return;
	for (int i = 0; i < NRMAP; i++) {
		if (strcmp(rmaps[i].lirc, name)) continue;
		unsigned s = rmaps[i].sym;
		bool repeats = s == XKB_KEY_Up || s == XKB_KEY_Down || s == XKB_KEY_Left || s == XKB_KEY_Right || s == XKB_KEY_Page_Up || s == XKB_KEY_Page_Down ||
		               s == XKB_KEY_XF86AudioRaiseVolume || s == XKB_KEY_XF86AudioLowerVolume || s == XKB_KEY_BackSpace;
		if (rep > 0 && (!repeats || rep < 3)) return;           /* the first repeats come too soon after the press */
		if (rmaps[i].act) remote_act(rmaps[i].act);
		else { remote_key(s, true); remote_key(s, false); }
		return;
	}
}
static void lirc_tick(double now) {
	if (lirc_fd < 0) { lirc_connect(now); return; }
	for (;;) {
		ssize_t n = read(lirc_fd, lirc_buf + lirc_len, sizeof lirc_buf - 1 - lirc_len);
		if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { close(lirc_fd); lirc_fd = -1; return; }
		if (n < 0) return;
		lirc_len += (size_t)n; lirc_buf[lirc_len] = 0;
		char *nl;
		while ((nl = memchr(lirc_buf, '\n', lirc_len))) {
			*nl = 0; if (focused_now()) lirc_line(lirc_buf);
			size_t used = (size_t)(nl - lirc_buf) + 1; memmove(lirc_buf, nl + 1, lirc_len - used); lirc_len -= used;
		}
		if (lirc_len >= sizeof lirc_buf - 1) lirc_len = 0;
	}
}

/* ---------- gamepads ---------- */
static bool sdl_ok;
static SDL_GameController *pads[8];
/* the direction held (stick or d-pad) and its repeat: 0.4 s, then every 0.11 s, as a held key */
static unsigned dir_sym; static double dir_t0, dir_next;
static unsigned shoulder_sym[2]; static double sh_next[2];
static double vol_next;
static void pad_open(int i) {
	if (!SDL_IsGameController(i)) return;
	for (int k = 0; k < 8; k++) if (!pads[k]) { pads[k] = SDL_GameControllerOpen(i); return; }
}
static void pad_close(SDL_JoystickID id) {
	for (int k = 0; k < 8; k++) if (pads[k] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads[k])) == id) { SDL_GameControllerClose(pads[k]); pads[k] = NULL; }
}
void input_init(void) {
	SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");     /* no SDL window: Media Center decides about the focus */
	SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
	if (SDL_Init(SDL_INIT_GAMECONTROLLER) != 0) { fprintf(stderr, "wayhorn-mediacenter: no gamepads: %s\n", SDL_GetError()); return; }
	char db[1024]; const char *xd = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");          /* your own mappings, if any */
	if (xd && *xd) snprintf(db, sizeof db, "%s/wayhorn/gamecontrollerdb.txt", xd); else snprintf(db, sizeof db, "%s/.config/wayhorn/gamecontrollerdb.txt", h ? h : ".");
	if (access(db, R_OK) == 0) SDL_GameControllerAddMappingsFromFile(db);
	sdl_ok = true;
	for (int i = 0; i < SDL_NumJoysticks(); i++) pad_open(i);
}
static unsigned held_dir(void) {
	for (int k = 0; k < 8; k++) {
		SDL_GameController *p = pads[k]; if (!p) continue;
		if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_UP)) return XKB_KEY_Up;
		if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) return XKB_KEY_Down;
		if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) return XKB_KEY_Left;
		if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) return XKB_KEY_Right;
		int x = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTX), y = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTY);
		if (abs(x) > 20000 || abs(y) > 20000) return abs(x) > abs(y) ? (x > 0 ? XKB_KEY_Right : XKB_KEY_Left) : (y > 0 ? XKB_KEY_Down : XKB_KEY_Up);
	}
	return 0;
}
static int axis_any(SDL_GameControllerAxis a) {
	int m = 0; for (int k = 0; k < 8; k++) if (pads[k]) { int v = SDL_GameControllerGetAxis(pads[k], a); if (abs(v) > abs(m)) m = v; }
	return m;
}
static void pad_button(int b, bool down) {
	switch (b) {
	case SDL_CONTROLLER_BUTTON_A: remote_key(XKB_KEY_Return, down); break;
	case SDL_CONTROLLER_BUTTON_B: remote_key(XKB_KEY_XF86Back, down); break;
	case SDL_CONTROLLER_BUTTON_X: if (down) remote_act(R_MOREINFO); break;
	case SDL_CONTROLLER_BUTTON_Y: remote_key(XKB_KEY_XF86AudioPlay, down); break;
	case SDL_CONTROLLER_BUTTON_START: case SDL_CONTROLLER_BUTTON_GUIDE: if (down) remote_act(R_HOME); break;
	case SDL_CONTROLLER_BUTTON_BACK: remote_key(XKB_KEY_XF86AudioStop, down); break;
	default: break;
	}
}
static void pad_tick(double now, bool focused) {
	SDL_Event e;
	while (SDL_PollEvent(&e)) {
		if (e.type == SDL_CONTROLLERDEVICEADDED) pad_open(e.cdevice.which);
		else if (e.type == SDL_CONTROLLERDEVICEREMOVED) pad_close(e.cdevice.which);
		else if (focused && (e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERBUTTONUP)) pad_button(e.cbutton.button, e.type == SDL_CONTROLLERBUTTONDOWN);
	}
	if (!focused) { dir_sym = 0; shoulder_sym[0] = shoulder_sym[1] = 0; return; }
	/* direction: press, then repeat while held */
	unsigned d = held_dir();
	if (d != dir_sym) {
		if (dir_sym) remote_key(dir_sym, false);
		dir_sym = d; if (d) { remote_key(d, true); dir_t0 = now; dir_next = now + 0.4; }
	} else if (d && now >= dir_next) { remote_key(d, false); remote_key(d, true); dir_next = now + 0.11; }
	/* shoulders (Page Up / Down) and triggers (Rewind / Fast Forward), repeating like the arrows */
	for (int s = 0; s < 2; s++) {
		unsigned want = 0;
		for (int k = 0; k < 8 && !want; k++) if (pads[k]) {
			if (SDL_GameControllerGetButton(pads[k], s ? SDL_CONTROLLER_BUTTON_RIGHTSHOULDER : SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) want = s ? XKB_KEY_Page_Down : XKB_KEY_Page_Up;
		}
		if (!want && axis_any(s ? SDL_CONTROLLER_AXIS_TRIGGERRIGHT : SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000) want = s ? XKB_KEY_XF86AudioForward : XKB_KEY_XF86AudioRewind;
		if (want != shoulder_sym[s]) {
			if (shoulder_sym[s]) remote_key(shoulder_sym[s], false);
			shoulder_sym[s] = want; if (want) { remote_key(want, true); sh_next[s] = now + 0.5; }
		} else if (want && now >= sh_next[s] && (want == XKB_KEY_Page_Up || want == XKB_KEY_Page_Down)) { remote_key(want, false); remote_key(want, true); sh_next[s] = now + 0.2; }
	}
	/* right stick up / down: the volume, a step every 0.15 s */
	int ry = axis_any(SDL_CONTROLLER_AXIS_RIGHTY);
	if (abs(ry) > 22000 && now >= vol_next) { unsigned v = ry < 0 ? XKB_KEY_XF86AudioRaiseVolume : XKB_KEY_XF86AudioLowerVolume; remote_key(v, true); remote_key(v, false); vol_next = now + 0.15; }
}

void input_tick(double now) {
	bool f = focused_now();
	if (sdl_ok) pad_tick(now, f);
	lirc_tick(now);
}
