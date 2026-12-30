/* wayhorn-personalize: Vista's "Personalization" control panel page, as an ordinary window (xdg-toplevel).
 *
 *   Personalize appearance and sounds: seven links (Window Color and Appearance, Desktop Background, Screen Saver,
 *   Sounds, Mouse Pointers, Theme, Display Settings) and Tasks / See also in the green navigation pane.
 *   Desktop Background (wayhorn-personalize --page wallpaper): the wallpaper picker. Clicking a picture previews it on
 *   the desktop at once (it writes ~/.config/wayhorn/wallpaper, which wayhorn-wallpaper watches); OK keeps it,
 *   Cancel puts the old one back. Location switches between the Vista wallpapers and your Pictures; Browse... opens a
 *   file chooser (wayhorn-dialog). The three radio buttons are fill, tile and centre.
 * Window Color and Appearance, Theme and Screen Saver are not implemented: their links say so.
 * The window art follows the real Vista 6.0 pages measured in the VM. */
#define _GNU_SOURCE
#include <cairo.h>
#include <dirent.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <time.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <xkbcommon/xkbcommon.h>

#include <X11/Xcursor/Xcursor.h>
#include <dirent.h>
#include "savers.h"
#include "wstyle.h"
#include <sys/socket.h>
#include <sys/un.h>
#include "ui.h"
#include "plexhdr.h"
#include "glass.h"
#include "winbuf.h"
#include "darken.h"
#include "explorer/palette.h"
#include "cpapps.h"
#include <pwd.h>
#include <ctype.h>
#include "xdg-shell-client-protocol.h"
#include "outman.h"
#include <sys/wait.h>

static int W = 785, H = 560;      /* the pages are windows of different sizes (the settings dialogs are small) */
#define NAV_W 200      /* measured on the real Personalization window: a 200 px pane, a 32 px address bar */
static bool win_maxed;                                              /* the compositor says the window is maximized */
static bool plp;                                                    /* and it is build 4029's (Plex, plexhdr.h) */
static bool plh;                                                    /* a Longhorn visual style: build 4074's 52 px header (as Explorer's) */
#define TOP_H (plp ? PLEX_TOP : plh ? 52 : 32)

static struct {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct xdg_wm_base *wm;
	struct wl_surface *surface;
	struct xdg_surface *xsurf;
	struct xdg_toplevel *top;
	bool configured, running;
} G;

enum { PAGE_MAIN, PAGE_WALL, PAGE_COLOR, PAGE_SAVER, PAGE_SOUND, PAGE_MOUSE, PAGE_ICONS, PAGE_DISPLAY, PAGE_DPI, PAGE_EASE, PAGE_STYLE, PAGE_APPEAR, PAGE_EFFECTS, PAGE_DISPKEEP, PAGE_DISPADV, PAGE_GLASS, PAGE_TGRID };
static int exit_code;                        /* the keep box tells Display Settings whether the new layout was kept */
static int page = PAGE_MAIN;

/* Mouse Properties and Desktop Icon Settings are Segoe UI 8 pt on a real Vista (label widths measured); the other pages are 9 pt */
static const char *page_font(void) {
	extern const char *ui_font;
	return (page == PAGE_MOUSE || page == PAGE_ICONS) ? (strstr(ui_font, "Segoe") ? "Segoe UI 8" : "Sans 8") : ui_font;
}
#define PFONT page_font()

/* ---- history for the address bar's Back / Forward (only the pages inside this window have one) ---- */
static int ease_page = -1;                      /* -1: the Ease of Access centre, 0..6: one of its settings pages */
static int nav_pg[24], nav_ep[24], nav_n, nav_pos;
static bool has_bar(void);
static void redraw(void);
static struct rect crumb_home;                 /* the "Personalization" crumb, set by draw_top */
static struct rect pc_arrow[6], pc_cp;         /* the arrow before each crumb (a menu of what is below the crumb to its left), and the "Control Panel" crumb */
static const char *pc_parts[5]; static int pc_np;
static int dd_for = -1, dd_n, dd_scroll;       /* the address bar's open drop-down: which arrow, how many items, the first row shown */
static void dd_draw(cairo_t *cr);
static void nav_show(int pg, int ep);
static void nav_push(void) {
	if (nav_n == 0) { nav_pg[0] = PAGE_MAIN; nav_ep[0] = -1; nav_n = 1; nav_pos = 0; if (page == PAGE_MAIN) return; }
	if (nav_pg[nav_pos] == page && nav_ep[nav_pos] == ease_page) return;
	if (nav_pos < nav_n - 1) nav_n = nav_pos + 1;                       /* going somewhere new drops the forward pages */
	if (nav_n >= 24) { memmove(nav_pg, nav_pg + 1, 23 * sizeof *nav_pg); memmove(nav_ep, nav_ep + 1, 23 * sizeof *nav_ep); nav_n--; }
	nav_pg[nav_n] = page; nav_ep[nav_n] = ease_page; nav_n++; nav_pos = nav_n - 1;
}
static bool nav_can_back(void) { return nav_pos > 0; }
static bool nav_can_fwd(void) { return nav_pos < nav_n - 1; }
static void nav_back(void) { if (nav_can_back()) { nav_pos--; nav_show(nav_pg[nav_pos], nav_ep[nav_pos]); } }
static void nav_fwd(void) { if (nav_can_fwd()) { nav_pos++; nav_show(nav_pg[nav_pos], nav_ep[nav_pos]); } }
static void nav_home(void) { if (page != PAGE_MAIN) { page = PAGE_MAIN; ease_page = -1; nav_push(); nav_show(PAGE_MAIN, -1); } }
static double px = -1, py = -1;
static bool pressed_btn;                  /* the left button is down (a hovered button looks pressed) */
static int hover = -1;
static char note[160];

struct link { const char *title, *desc, *icon; const char *cmd; };
static const struct link links[] = {
	{ "Window Color and Appearance", "Fine tune the color and style of your windows.", "preferences-desktop-theme", "@color" },
	{ "Desktop Background", "Choose from available backgrounds or colors or use one of your own pictures to decorate the desktop.", "preferences-desktop-wallpaper", "@wall" },
	{ "Screen Saver", "Change your screen saver or adjust when it displays. A screen saver is a picture or animation that covers your screen and appears when your computer is idle for a set period of time.", "preferences-desktop-screensaver", "wayhorn-personalize --page screensaver" },
	{ "Sounds", "Change which sounds are heard when you do everything from getting e-mail to emptying your Recycle Bin.", "preferences-desktop-sound", "wayhorn-personalize --page sound" },
	{ "Mouse Pointers", "Pick a different mouse pointer. You can also change how the mouse pointer looks during such activities as clicking and selecting.", "input-mouse", "wayhorn-personalize --page mouse" },
	{ "Theme", "Change the theme. Themes can change a wide range of visual and auditory elements at one time including the appearance of menus, icons, backgrounds, screen savers, some computer sounds, and mouse pointers.", "preferences-desktop-theme", "@theme" },
	{ "Display Settings", "Adjust your monitor resolution, which changes the view so more or fewer items fit on the screen. You can also control monitor flicker (refresh rate).", "video-display", "wayhorn-personalize --page display" },
};
#define N_LINKS ((int)(sizeof links / sizeof *links))
static int wrap_lines(const char *s, double w) {
	char line[400], word[120], trial[520];
	const char *p = s;
	int n = 0;
	line[0] = 0;
	while (*p) {
		int k = 0;
		while (*p && *p != ' ' && k < 119) word[k++] = *p++;
		word[k] = 0;
		while (*p == ' ') p++;
		snprintf(trial, sizeof trial, "%s%s%s", line, line[0] ? " " : "", word);
		if (line[0] && ui_text_width(PFONT, trial) > w) { n++; snprintf(line, sizeof line, "%s", word); }
		else snprintf(line, sizeof line, "%s", trial);
	}
	return line[0] ? n + 1 : n;
}

/* the top of link i: each row is its title line, its wrapped description and a gap */
static double link_y(int i) {
	double y = 0;
	for (int k = 0; k < i; k++) y += 21 + 15 * wrap_lines(links[k].desc, 512) + 13;
	return y;
}

/* ---------- the parts, in order (shell/personalize/) ---------- */
#include "darken_pale_on.h"                /* the pages were drawn for white */
#include "personalize/wallpapers.c"
#include "personalize/draw.c"
#include "darken_pale_off.h"              /* its colour swatches keep their colours: the page is darkened by hand */
#include "personalize/color.c"
#include "darken_pale_on.h"
#include "personalize/themes.c"                  /* its preview keeps its own colours (darken_pale_off inside) */
#include "personalize/themegrid.c"
#include "personalize/appearance.c"                  /* its preview keeps its own colours (darken_pale_off inside) */
#include "personalize/shellstyle.c"
#include "personalize/sound.c"
#include "personalize/mouse.c"
#include "personalize/display.c"
#include "personalize/ease.c"
static bool ctrl_held(void);
#include "personalize/actions.c"
#include "darken_pale_off.h"

/* ---------- input ---------- */

static struct xkb_context *xkb_ctx;
static struct xkb_keymap *xkb_map;
static struct xkb_state *xkb_st;
static bool ctrl_held(void) { return xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0; }

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) {
			if (xkb_st) xkb_state_unref(xkb_st);
			if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
			xkb_st = xkb_map ? xkb_state_new(xkb_map) : NULL;
			munmap(map, size);
		}
	}
	close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) {
	(void)d; (void)k; (void)s; (void)sf; (void)keys;
	if (page == PAGE_TGRID) { tg_refresh(); redraw(); }                 /* another window may have changed the sounds or the screen saver */
}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
	(void)d; (void)k; (void)s;
	if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp);
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; (void)r; (void)del; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	if (has_bar() && (sym == XKB_KEY_BackSpace || (sym == XKB_KEY_Left && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0))) { nav_back(); return; }
	if (has_bar() && sym == XKB_KEY_Right && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0) { nav_fwd(); return; }
	if (dd_for >= 0) { if (sym == XKB_KEY_Escape) dd_for = -1; redraw(); return; }
	if (sound_key(sym)) { redraw(); return; }
	if (mouse_key(sym)) { redraw(); return; }
	if (dpi_key(sym)) { redraw(); return; }
	if (sym == XKB_KEY_Escape && s_menu) { s_menu = false; redraw(); return; }
	if (page == PAGE_SAVER && (sym == XKB_KEY_Up || sym == XKB_KEY_Down)) { s_wait += sym == XKB_KEY_Up ? 1 : -1; if (s_wait < 1) s_wait = 1; if (s_wait > 999) s_wait = 999; s_dirty = true; redraw(); return; }
	if (page == PAGE_TGRID && sym == XKB_KEY_Escape && tg_menu >= 0) { tg_menu = -1; redraw(); return; }
	if (page == PAGE_WALL && sym == XKB_KEY_Escape && wm_menu >= 0) { wm_menu = -1; redraw(); return; }
	if (page == PAGE_WALL && sym == XKB_KEY_Escape && every_open) { every_open = false; redraw(); return; }
	if (sym == XKB_KEY_Escape) {
		if (page == PAGE_WALL) restore_old();
		if (page == PAGE_COLOR) app_restore();
		page_done(); redraw();
	} else if (page == PAGE_WALL && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter)) { page_done(); redraw(); }
}
static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key,
	.modifiers = kb_mods, .repeat_info = kb_repeat,
};

/* the scroll bar of the wallpaper list: arrows, track (a page), thumb (dragged: wl_grab, where it was taken) */
static double wl_grab = -1;
static void wl_scroll_to(double v) { double mx = list_h > GRID_H ? list_h - GRID_H : 0; scroll_px = v > mx ? mx : v < 0 ? 0 : v; }
static bool wl_bar(double y, bool press) {
	double room = GRID_H - 32, th = list_h > GRID_H ? fmax(room * GRID_H / list_h, 22) : 0, range = room - th;
	if (list_h <= GRID_H || range <= 0) return true;
	double ty = GRID_Y + 16 + range * scroll_px / (list_h - GRID_H);
	if (!press) wl_scroll_to((y - wl_grab - GRID_Y - 16) / range * (list_h - GRID_H));
	else if (y < GRID_Y + 16) wl_scroll_to(scroll_px - 44); else if (y >= GRID_Y + GRID_H - 16) wl_scroll_to(scroll_px + 44);
	else if (y < ty) wl_scroll_to(scroll_px - GRID_H); else if (y >= ty + th) wl_scroll_to(scroll_px + GRID_H); else wl_grab = y - ty;
	return true;
}
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; px = py = -1; hover = -1; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (c_drag >= 0) { slider_set(c_drag, px); redraw(); return; }
	if (tg_drag) { tgrid_dragto(py); redraw(); return; }
	if (wl_grab >= 0) { wl_bar(py, false); redraw(); return; }
	if (mouse_motion(px)) { redraw(); return; }
	if (display_motion(px, py) || dpi_motion(px)) { redraw(); return; }
	if (dd_for >= 0) { redraw(); return; }
	int h = hit(px, py);
	if (h != hover) { hover = h; redraw(); }
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p;
	if (button == BTN_LEFT) pressed_btn = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED) { c_drag = -1; mo_drag = -1; tg_drag = false; wl_grab = -1; display_release(); dpi_drag = false; redraw(); return; }
	if (button == BTN_RIGHT && state == WL_POINTER_BUTTON_STATE_PRESSED && page == PAGE_TGRID && dd_for < 0) { tgrid_rclick(); redraw(); return; }
	if (button == BTN_RIGHT && state == WL_POINTER_BUTTON_STATE_PRESSED && page == PAGE_WALL && dd_for < 0 && !every_open && !loc_open) { wm_menu = -1; int h = hit(px, py); if (h >= 300 && h < 300 + n_wps) wm_open(h - 300); redraw(); return; }
	if (button != BTN_LEFT || state != WL_POINTER_BUTTON_STATE_PRESSED) return;
	if (plh && has_bar() && py < TOP_H && dd_for < 0) {                 /* build 4074's header, off its controls: the caption */
		int h = hit(px, py); bool on = (h >= 970 && h <= 972) || (pc_cp.w > 0 && inr(px, py, pc_cp.x, pc_cp.y, pc_cp.w, pc_cp.h));
		if (!on) { pressed_btn = false; ui_glass_press(G.top, G.seat, serial, t, px, py, win_maxed); return; }
	}
	if (page == PAGE_WALL && dd_for < 0 && !every_open && !loc_open && wm_menu < 0 && inr(px, py, GRID_X + GRID_W - 18, GRID_Y, 17, GRID_H)) { wl_bar(py, true); redraw(); return; }
	click();
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && sound_wheel(wl_fixed_to_double(v))) { redraw(); return; }
	if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && mouse_wheel(wl_fixed_to_double(v))) { redraw(); return; }
	if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && dpi_step(wl_fixed_to_double(v) > 0 ? -1 : 1)) { redraw(); return; }
	if (dd_for >= 0 && axis == WL_POINTER_AXIS_VERTICAL_SCROLL) { int vis; dd_rect(&vis); dd_scroll += wl_fixed_to_double(v) > 0 ? 1 : -1; if (dd_scroll > dd_n - vis) dd_scroll = dd_n - vis; if (dd_scroll < 0) dd_scroll = 0; redraw(); return; }
	if (page == PAGE_APPEAR && axis == WL_POINTER_AXIS_VERTICAL_SCROLL) { ap_scroll_to(ap_top + (wl_fixed_to_double(v) > 0 ? 1 : -1)); redraw(); return; }
	if (page == PAGE_SAVER && axis == WL_POINTER_AXIS_VERTICAL_SCROLL) { s_wait += wl_fixed_to_double(v) > 0 ? -1 : 1; if (s_wait < 1) s_wait = 1; if (s_wait > 999) s_wait = 999; s_dirty = true; redraw(); return; }
	if (page == PAGE_EASE && axis == WL_POINTER_AXIS_VERTICAL_SCROLL) { ease_off += wl_fixed_to_double(v) > 0 ? 40 : -40; if (ease_off < 0) ease_off = 0; if (ease_off > EASE_MAX) ease_off = EASE_MAX; redraw(); return; }
	if (page == PAGE_TGRID && axis == WL_POINTER_AXIS_VERTICAL_SCROLL) { tg_menu = -1; tg_scroll += wl_fixed_to_double(v) > 0 ? 44 : -44; tg_clamp(); hover = hit(px, py); redraw(); return; }
	if (page != PAGE_WALL || axis != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
	wm_menu = -1;
	scroll_px += wl_fixed_to_double(v) > 0 ? 44 : -44; double mx_ = list_h > GRID_H ? list_h - GRID_H : 0; if (scroll_px > mx_) scroll_px = mx_; if (scroll_px < 0) scroll_px = 0;
	redraw();
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button, .axis = ptr_axis,
	.frame = ptr_frame, .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete,
};

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) { G.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(G.pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) { G.keyboard = wl_seat_get_keyboard(seat); wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
	(void)d;
	xdg_surface_ack_configure(xs, serial);
	G.configured = true;
	redraw();
}
static const struct xdg_surface_listener xs_listener = { xs_configure };
static bool cp_window;                                              /* the Control Panel window (not a --page dialog): it resizes, as Vista's */
static int cp_min_w, cp_min_h;
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) {
	(void)d; (void)t;
	win_maxed = ui_states_maximized(s);
	if (!cp_window || w <= 0 || h <= 0) return;
	if (w < cp_min_w) w = cp_min_w; if (h < cp_min_h) h = cp_min_h;
	if (w != W || h != H) { W = w; H = h; if (G.configured) redraw(); }
}
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; if (page == PAGE_WALL) restore_old(); if (page == PAGE_COLOR) app_restore(); G.running = false; }
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) {
		G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5);
		wl_seat_add_listener(G.seat, &seat_listener, NULL);
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int main(int argc, char **argv) {
	ui_init();
	ui_dark_text(true);                             /* Personalization follows the dark mode: its dark text is drawn light */
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);

	G.surface = wl_compositor_create_surface(G.compositor);
	G.xsurf = xdg_wm_base_get_xdg_surface(G.wm, G.surface);
	xdg_surface_add_listener(G.xsurf, &xs_listener, NULL);
	G.top = xdg_surface_get_toplevel(G.xsurf);
	xdg_toplevel_add_listener(G.top, &top_listener, NULL);
	xdg_toplevel_set_title(G.top, "Personalization");
	xdg_toplevel_set_app_id(G.top, "wayhorn-personalize");
	xdg_toplevel_set_min_size(G.top, W, H);
	bool tgrid = argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "theme");
	cp_window = tgrid || !(argc > 2 && !strcmp(argv[1], "--page"));              /* the window resizes; the dialogs keep their size */
	cp_min_w = W; cp_min_h = H;
	if (!cp_window) xdg_toplevel_set_max_size(G.top, W, H);
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "screensaver")) { W = 450; H = 472; goto_saver(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "style")) { W = 460; H = 520; goto_style(); }
	if (tgrid) goto_tgrid();
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "sound")) { W = 395; H = 423; goto_sound(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "appearance")) { W = 395; H = 423; goto_appear(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "effects")) { W = 402; H = 141; goto_effects(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "glass")) { W = 404; H = 352; goto_glass(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "mouse")) { W = 395; H = 423; goto_mouse(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "icons")) { W = 395; H = 408; goto_icons(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "dpi")) { W = 392; H = 340; goto_dpi(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "ease")) { W = 806; H = 595; goto_ease(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "display")) { W = 461; H = 444; goto_display(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "displaykeep")) { W = 350; H = 137; goto_displaykeep(); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "displayadv")) { W = 402; H = 421; goto_displayadv(argc > 3 ? argv[3] : ""); }
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "wallpaper")) goto_wall();
	if (argc > 2 && !strcmp(argv[1], "--page") && !strcmp(argv[2], "color")) goto_color();
	wl_surface_commit(G.surface);

	G.running = true;
	while (G.running) {    /* the screen saver preview moves: that page repaints every 60 ms */
		wl_display_flush(G.display);
		if (!wl_loop_prepare(G.display)) break;
		struct pollfd pfd = { wl_display_get_fd(G.display), POLLIN, 0 };
		bool ticking = page == PAGE_DISPKEEP || ((page == PAGE_DISPLAY || page == PAGE_DPI) && d_keep_pid);   /* the keep box counts down; Display Settings waits for it */
		if (poll(&pfd, 1, page == PAGE_SAVER ? 60 : (page == PAGE_TGRID && tg_loading()) || (page == PAGE_WALL && wp_loading()) ? 0 : ticking ? 250 : -1) > 0) { if (wl_display_read_events(G.display) < 0) break; }
		else { wl_display_cancel_read(G.display); if (page == PAGE_SAVER) redraw(); else if (page == PAGE_TGRID && G.configured && tg_loading()) { tg_load_one(); redraw(); } else if (page == PAGE_WALL && wp_loading() && wp_load_next(GRID_H)) redraw(); }
		if (page == PAGE_DISPKEEP) { displaykeep_tick(); redraw(); }
		else if ((page == PAGE_DISPLAY || page == PAGE_DPI) && d_keep_pid) { display_tick(); redraw(); }
		if (wl_display_dispatch_pending(G.display) < 0) break;
	}
	return exit_code;
}
