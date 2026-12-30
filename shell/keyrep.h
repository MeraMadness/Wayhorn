#pragma once
/* A key held down comes again and again. In Wayland the compositor says how fast (repeat_info) and each program does it by itself: kr_info() from
 * that event, kr_press() with a key that was just handled, kr_up() and kr_stop() when it is let go or the keyboard goes elsewhere, and in the loop
 * kr_wait() for the time to sleep and kr_due() for the key to handle again. */
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include <xkbcommon/xkbcommon.h>

static uint32_t kr_key; static int64_t kr_at; static int kr_rate = 25, kr_delay = 500;
static inline int64_t kr_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }
static inline void kr_info(int rate, int delay) { kr_rate = rate; kr_delay = delay; if (rate <= 0) kr_key = 0; }
static inline void kr_stop(void) { kr_key = 0; }
static inline void kr_up(uint32_t key) { if (key == kr_key) kr_key = 0; }
/* not the keys that do something once: Enter, Esc, Tab, the F keys, and with Ctrl or Alt only those that move or delete */
static inline void kr_press(struct xkb_keymap *map, struct xkb_state *st, uint32_t key) {
	if (!map || !st || !xkb_keymap_key_repeats(map, key + 8)) return;        /* Shift or Ctrl alone leaves the other one going */
	xkb_keysym_t s = xkb_state_key_get_one_sym(st, key + 8);
	bool move = s == XKB_KEY_BackSpace || s == XKB_KEY_Delete || (s >= XKB_KEY_Left && s <= XKB_KEY_Down), ctrl = xkb_state_mod_name_is_active(st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0, alt = xkb_state_mod_name_is_active(st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;
	kr_key = 0;
	if (kr_rate <= 0 || alt || (ctrl && !move) || s == XKB_KEY_Return || s == XKB_KEY_KP_Enter || s == XKB_KEY_Escape || s == XKB_KEY_Tab || s == XKB_KEY_ISO_Left_Tab || s == XKB_KEY_Menu || (s >= XKB_KEY_F1 && s <= XKB_KEY_F35)) return;
	kr_key = key; kr_at = kr_now() + kr_delay;
}
static inline int kr_wait(int ms) {                                          /* -1: for ever */
	if (!kr_key) return ms;
	int64_t left = kr_at - kr_now(); if (left < 0) left = 0;
	return ms < 0 || left < ms ? (int)left : ms;
}
static inline uint32_t kr_due(void) { if (!kr_key || kr_now() < kr_at) return 0; kr_at = kr_now() + 1000 / kr_rate; return kr_key; }
