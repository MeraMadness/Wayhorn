/* wayhorn-lock: the screen locker, using ext-session-lock-v1. Draws a Vista logon
 * screen on every output (wallpaper, user tile, name, "Locked", then a password
 * field with the blue arrow) and verifies the password with PAM. */
#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <pwd.h>
#include <security/pam_appl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "logon.h"
#include "ui.h"
#include "ext-session-lock-v1-client-protocol.h"

struct obuf { struct wl_buffer *wb; void *data; size_t size; bool busy; int w, h; };
struct out {
	struct wl_list link;
	struct obuf b[2];            /* two buffers per screen, reused: a frame never allocates a new one */
	struct wl_output *wl;
	struct wl_surface *surface;
	struct ext_session_lock_surface_v1 *ls;
	int w, h;
	bool configured;
	uint32_t name;
};

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct ext_session_lock_manager_v1 *lock_mgr;
static struct ext_session_lock_v1 *lock;
static struct wl_list outs;
static bool locked_by_compositor, done;

static char username[64], display_name[64];
static int page = 1;              /* 0 = "Locked": the small tile and Switch User; 1 = selected: big tile + password box; 2 = "password is incorrect" */
static char pw[160];
static bool failed;
static struct out *cur_out;      /* output the pointer is over */
static double px, py;

/* ---------- authentication ---------- */

static int pam_conv_fn(int n, const struct pam_message **msg, struct pam_response **resp, void *data) {
	struct pam_response *r = calloc(n, sizeof *r);
	if (!r) return PAM_BUF_ERR;
	for (int i = 0; i < n; i++)
		if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF || msg[i]->msg_style == PAM_PROMPT_ECHO_ON)
			r[i].resp = strdup((const char *)data);
	*resp = r;
	return PAM_SUCCESS;
}

/* The PAM service to check the password with differs between distributions: our own (/etc/pam.d/wayhorn, if the user made one), then the
 * login stacks Arch, Gentoo, Void and Debian have (login), Fedora's (system-auth), then passwd and su. The first one that exists decides. */
static bool check_password(const char *user, const char *password) {
	static const char *services[] = { "wayhorn", "login", "system-auth", "passwd", "su" };
	for (size_t i = 0; i < sizeof services / sizeof *services; i++) {
		char path[128]; snprintf(path, sizeof path, "/etc/pam.d/%s", services[i]);
		bool last = i + 1 == sizeof services / sizeof *services;
		if (access(path, R_OK) != 0 && !last) continue;
		struct pam_conv conv = { pam_conv_fn, (void *)password };
		pam_handle_t *h = NULL;
		if (pam_start(services[i], user, &conv, &h) != PAM_SUCCESS) continue;
		int r = pam_authenticate(h, 0);
		pam_end(h, r);
		return r == PAM_SUCCESS;
	}
	return false;
}

/* ---------- drawing ---------- */

/* Vista's lock screen, laid out from the real thing (1366x768 reference): fixed pixel offsets from the screen centre, not
 * proportions. The 126 px picture's top is 114 px above the centre; the name, "Locked", the 225x23 password box and the
 * 108x28 Switch User button follow below. */
struct layout { double cx, cy, pic_y, name_y, locked_y; struct logon_row row; struct { double x, y, w, h; } sw, ok, sw0; };

static int hover_id, chrome_id = -1; static bool dirty, retry;
static bool btn_down, arrow_down;                                    /* the left button is held on a button / on the arrow */
static struct layout layout_for(int w, int h) {
	struct layout l;
	l.cx = floor(w / 2.0); l.cy = floor(h / 2.0);
	l.pic_y = l.cy - 120;
	l.name_y = l.cy + 38;
	l.locked_y = l.cy + 69;
	l.row = logon_row_lock(l.cx, l.cy + 93);
	l.sw.w = 108; l.sw.h = 28; l.sw.x = l.cx - 54; l.sw.y = l.cy + 180;
	l.ok.w = 93; l.ok.h = 28; l.ok.x = l.cx - 47; l.ok.y = l.cy + 180;     /* measured on the VM: same row as Switch User */
	l.sw0.w = 106; l.sw0.h = 26; l.sw0.x = l.cx - 53; l.sw0.y = l.cy + 181;     /* the small "Locked" state, measured on the VM */
	return l;
}

static bool in_box(double x, double y, double bx, double by, double bw, double bh) { return x >= bx && x < bx + bw && y >= by && y < by + bh; }

static bool power_menu3;
/* a horizontally stretched copy of a small button bitmap: 7 px of each end kept as they are */
static void stretch_x(cairo_t *cr, cairo_surface_t *im, double x, double y, double w) {
	if (!im) return;
	double iw = cairo_image_surface_get_width(im), ih = cairo_image_surface_get_height(im), e = 7;
	cairo_save(cr); cairo_rectangle(cr, x, y, e, ih); cairo_clip(cr); cairo_set_source_surface(cr, im, x, y); cairo_paint(cr); cairo_restore(cr);
	cairo_save(cr); cairo_rectangle(cr, x + w - e, y, e, ih); cairo_clip(cr); cairo_set_source_surface(cr, im, x + w - iw, y); cairo_paint(cr); cairo_restore(cr);
	cairo_save(cr); cairo_rectangle(cr, x + e, y, w - 2 * e, ih); cairo_clip(cr); cairo_translate(cr, x + e, y); cairo_scale(cr, (w - 2 * e) / (iw - 2 * e), 1); cairo_set_source_surface(cr, im, -e, 0); cairo_paint(cr); cairo_restore(cr);
}
static void draw_power3(cairo_t *cr, int w, int h) {                 /* authui's red power button and the little arrow button, with the Restart / Shut Down menu (VM: 37 + 20 px at w-90) */
	double bx = w - 90, by = h - 62;
	bool hv = hover_id == 3;
	cairo_surface_t *pw = logon_art(power_menu3 ? "pw_p" : hv ? "pw_h" : "pw_n"), *gl = logon_art("pw_glyph");
	cairo_surface_t *fl = logon_art(power_menu3 ? "fly_p" : hv ? "fly_h" : "fly_n"), *ar = logon_art("fly_arrow");
	stretch_x(cr, pw, bx, by, 37);
	if (gl) { cairo_set_source_surface(cr, gl, bx + 6.5, by + 2); cairo_paint(cr); }
	if (fl) { cairo_set_source_surface(cr, fl, bx + 37, by); cairo_paint(cr); }
	if (ar) { cairo_set_source_surface(cr, ar, bx + 37 + 5.5, by + 11); cairo_paint(cr); }
	if (power_menu3) {
		static const char *labels[2] = { "Restart", "Shut Down" };
		double mw = 130, mh = 62, mx = bx - mw + 57, my = by - mh - 8;
		cairo_new_path(cr); cairo_rectangle(cr, mx, my, mw, mh); cairo_set_source_rgba(cr, 0.06, 0.12, 0.19, 0.96); cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 1, 1, 1, 0.35); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		for (int i = 0; i < 2; i++) {
			double iy = my + 5 + i * 26;
			if (hover_id == 4 + i) { cairo_rectangle(cr, mx + 4, iy, mw - 8, 24); cairo_set_source_rgba(cr, 0.4, 0.65, 1.0, 0.45); cairo_fill(cr); }
			ui_text(cr, logon_font_9, labels[i], mx + 14, iy + 3, mw - 24, 0, 1, 1, 1, 1, false);
		}
	}
}
static void draw_ui(cairo_t *cr, int w, int h) {
	struct layout l = layout_for(w, h);
	logon_background(cr, w, h);
	if (page == 0) {
		/* Vista's first state: a small 80 px tile (picture under authui's frame art), the name and "Locked" in 9 pt, Switch User */
		logon_small_tile(cr, l.cx - 40, l.cy + 19);
		ui_text(cr, logon_font_9, display_name, 0, l.cy + 98, w, 1, 1, 1, 1, 1, false);
		ui_text(cr, logon_font_9, "Locked", 0, l.cy + 113, w, 1, 1, 1, 1, 1, false);
		bool hot0 = hover_id == 1;
		logon_button(cr, l.sw0.x, l.sw0.y, l.sw0.w, l.sw0.h, hot0 ? (btn_down ? 2 : 1) : 0);
		ui_text(cr, logon_font_btn, "Switch User", l.sw0.x, l.sw0.y + 3, l.sw0.w, 1, 1, 1, 1, 1, false);
	} else if (page == 1) {
		logon_tile(cr, l.cx - 63, l.pic_y, 126, false);
		ui_text(cr, logon_font_name, display_name, 0, l.name_y, w, 1, 1, 1, 1, 1, false);
		ui_text(cr, logon_font_9, "Locked", 0, l.locked_y, w, 1, 1, 1, 1, 1, false);
		logon_password_row_s(cr, &l.row, strlen(pw), hover_id == 2 ? (arrow_down ? 2 : 1) : 0);
		bool hot = hover_id == 1;
		logon_button(cr, l.sw.x, l.sw.y, l.sw.w, l.sw.h, hot ? (btn_down ? 2 : 1) : 0);
		ui_text(cr, logon_font_btn, "Switch User", l.sw.x, l.sw.y + 5, l.sw.w, 1, 1, 1, 1, 1, false);
	} else if (page == 3) {
		/* the user-list page Switch User leads to (measured on the VM): the page-1 layout 14 px lower, "Logged on", the power button at the bottom right */
		struct logon_row r3 = l.row; r3.field_y += 14; r3.btn_y += 14;
		logon_tile(cr, l.cx - 63, l.pic_y + 14, 126, false);
		ui_text(cr, logon_font_name, display_name, 0, l.name_y + 14, w, 1, 1, 1, 1, 1, false);
		ui_text(cr, logon_font_9, "Logged on", 0, l.locked_y + 14, w, 1, 1, 1, 1, 1, false);
		logon_password_row_s(cr, &r3, strlen(pw), hover_id == 2 ? (arrow_down ? 2 : 1) : 0);
		draw_power3(cr, w, h);
	} else {
		/* the message page: the error icon beside the text, then an OK button */
		const char *msg = "The user name or password is incorrect.";
		double tw = ui_text_width(logon_font_9, msg), rowx = l.cx - 133;                 /* icon at cx-132, text 42 px further (VM) */
		cairo_surface_t *ic = logon_art("dlg_error");
		if (ic) { cairo_set_source_surface(cr, ic, rowx, l.cy + 108); cairo_paint(cr); }
		ui_text(cr, logon_font_9, msg, rowx + 43, l.cy + 116, tw + 8, 0, 1, 1, 1, 1, false);
		bool hot = hover_id == 1;
		logon_button(cr, l.ok.x, l.ok.y, l.ok.w, l.ok.h, hot ? (btn_down ? 2 : 1) : 0);
		ui_text(cr, logon_font_btn, "OK", l.ok.x, l.ok.y + 4, l.ok.w, 1, 1, 1, 1, 1, false);
		{ cairo_new_path(cr); cairo_move_to(cr, l.ok.x + 4, l.ok.y + 1.5); cairo_arc(cr, l.ok.x + l.ok.w - 4, l.ok.y + 4.5, 3, -M_PI / 2, 0); cairo_arc(cr, l.ok.x + l.ok.w - 4, l.ok.y + l.ok.h - 4.5, 3, 0, M_PI / 2); cairo_arc(cr, l.ok.x + 4, l.ok.y + l.ok.h - 4.5, 3, M_PI / 2, M_PI); cairo_arc(cr, l.ok.x + 4, l.ok.y + 4.5, 3, M_PI, 3 * M_PI / 2); cairo_close_path(cr);
		  cairo_set_source_rgba(cr, 0.30, 0.95, 0.97, 1); cairo_set_line_width(cr, 1.4); cairo_stroke(cr); }       /* the default button's aqua focus line */
	}
	logon_chrome(cr, w, h, NULL);
}

struct buf { void *data; size_t size; };
static void buffer_release(void *d, struct wl_buffer *b) { (void)b; struct obuf *bf = d; bf->busy = false; }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };
static bool alloc_buf(struct obuf *bf, int w, int h) {
	if (bf->wb) { wl_buffer_destroy(bf->wb); munmap(bf->data, bf->size); memset(bf, 0, sizeof *bf); }
	int stride = w * 4; size_t size = (size_t)stride * h; int fd = memfd_create("wayhorn-lock", MFD_CLOEXEC); if (fd < 0 || ftruncate(fd, size) < 0) { if (fd >= 0) close(fd); return false; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); if (data == MAP_FAILED) { close(fd); return false; }
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size); bf->wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888); wl_shm_pool_destroy(pool); close(fd);
	bf->data = data; bf->size = size; bf->w = w; bf->h = h; bf->busy = false; wl_buffer_add_listener(bf->wb, &buffer_listener, bf); return true;
}
static void draw_out(struct out *o) {
	if (!o->configured || o->w <= 0) return;
	int w = o->w, h = o->h; struct obuf *bf = NULL;
	for (int i = 0; i < 2 && !bf; i++) if (!o->b[i].busy) bf = &o->b[i];
	if (!bf) { retry = true; return; }                                  /* both buffers still with the compositor: draw again on the next round */
	if (!bf->wb || bf->w != w || bf->h != h) if (!alloc_buf(bf, w, h)) return;
	cairo_surface_t *cs = cairo_image_surface_create_for_data(bf->data, CAIRO_FORMAT_RGB24, w, h, w * 4);
	cairo_t *cr = cairo_create(cs); draw_ui(cr, w, h); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	bf->busy = true; wl_surface_attach(o->surface, bf->wb, 0, 0); wl_surface_damage_buffer(o->surface, 0, 0, w, h); wl_surface_commit(o->surface);
}

static void redraw_all(void) { dirty = true; }                          /* one redraw per round of events, not one per event */
static void do_redraw(void) {
	dirty = false; retry = false; struct out *o; wl_list_for_each(o, &outs, link) draw_out(o); wl_display_flush(display); if (retry) dirty = true;
}

/* ---------- actions ---------- */

static void try_unlock(void) {
	bool ok = check_password(username, pw);
	memset(pw, 0, sizeof pw); logon_pw_selected = false; /* never keep the password around */
	if (ok) {
		ext_session_lock_v1_unlock_and_destroy(lock);
		wl_display_roundtrip(display);
		done = true;
		return;
	}
	failed = true; page = 2;
	redraw_all();
}

/* ---------- input ---------- */

static struct xkb_context *xctx;
static struct xkb_keymap *xmap;
static struct xkb_state *xst;

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) {
			if (xst) xkb_state_unref(xst);
			if (xmap) xkb_keymap_unref(xmap);
			xmap = xkb_keymap_new_from_string(xctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0);
			xst = xkb_state_new(xmap);
			munmap(map, size);
		}
	}
	close(fd);
}
/* Backspace repeats while held, at the rate and delay the compositor announces */
static int rep_rate = 25, rep_delay = 600;
static uint32_t rep_key;
static long rep_next;
static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)sf; (void)keys; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { rep_key = 0; (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock_, uint32_t grp) {
	(void)d; (void)k; (void)s;
	if (xst) xkb_state_update_mask(xst, dep, lat, lock_, 0, 0, grp);
}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; rep_rate = r; rep_delay = del; }
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	static bool raw_ctrl;                                              /* also from the key events: a compositor that sends no modifier state still works */
	if (key == 29 || key == 97) raw_ctrl = state == WL_KEYBOARD_KEY_STATE_PRESSED;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) { if (key == rep_key) rep_key = 0; return; }
	rep_key = 0;
	if (!xst) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xst, key + 8);
	if (page == 0) { page = 1; redraw_all(); return; }               /* any key selects the user, as on Vista */
	if (page == 2) {                                                   /* the message page: Enter, Space or Esc brings the password box back */
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space || sym == XKB_KEY_Escape) { page = 1; failed = false; memset(pw, 0, sizeof pw); redraw_all(); }
		return;
	}
	bool ctrl = raw_ctrl || xkb_state_mod_name_is_active(xst, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
	bool sel = logon_pw_selected; logon_pw_selected = false;
	if (sym == XKB_KEY_Escape) { memset(pw, 0, sizeof pw); failed = false; power_menu3 = false; page = page == 3 ? 1 : 0; }
	else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { try_unlock(); return; }
	else if (ctrl && (sym == XKB_KEY_a || sym == XKB_KEY_A)) logon_pw_selected = pw[0] != 0;          /* select all */
	else if ((ctrl && (sym == XKB_KEY_u || sym == XKB_KEY_U || sym == XKB_KEY_BackSpace)) || (sel && (sym == XKB_KEY_BackSpace || sym == XKB_KEY_Delete)))
		memset(pw, 0, sizeof pw);                                                                      /* Ctrl+U / Ctrl+Backspace / Backspace on a selection: clear */
	else if (sym == XKB_KEY_BackSpace) {
		if (rep_rate > 0) { rep_key = key; rep_next = now_ms() + rep_delay; }
		size_t n = strlen(pw);
		while (n && (pw[n - 1] & 0xC0) == 0x80) n--;
		if (n) pw[n - 1] = 0;
	} else if (!ctrl) {
		char buf[8];
		int n = xkb_state_key_get_utf8(xst, key + 8, buf, sizeof buf);
		if (n > 0 && (unsigned char)buf[0] >= 0x20 && buf[0] != 0x7f) {
			if (sel) memset(pw, 0, sizeof pw);                                                         /* typing replaces the selection */
			if (strlen(pw) + n < sizeof pw - 1) strcat(pw, buf);
			failed = false;
		} else if (sel && sym != XKB_KEY_Left && sym != XKB_KEY_Right && sym != XKB_KEY_Home && sym != XKB_KEY_End) logon_pw_selected = true; /* Shift etc. keep it */
	} else logon_pw_selected = sel;                                                                    /* other Ctrl combos (and Ctrl itself) leave it alone */
	redraw_all();
}
static const struct wl_keyboard_listener kb_listener = { kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat };

static struct out *out_for_surface(struct wl_surface *s) {
	struct out *o;
	wl_list_for_each(o, &outs, link) if (o->surface == s) return o;
	return NULL;
}

static void hover_update(void);
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)s;
	cur_out = out_for_surface(sf);
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); hover_update();
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; cur_out = NULL; hover_id = 0; chrome_id = -1; logon_chrome_hover = -1; dirty = true; }
static int hover_now(void) {                                      /* what the pointer is over: 1 a text button, 2 the arrow */
	if (!cur_out) return 0; struct layout l = layout_for(cur_out->w, cur_out->h);
	if (page == 0) return in_box(px, py, l.sw0.x, l.sw0.y, l.sw0.w, l.sw0.h) ? 1 : 0;
	if (page == 2) return in_box(px, py, l.ok.x, l.ok.y, l.ok.w, l.ok.h) ? 1 : 0;
	if (page == 3) {
		double mw = 130, bx = cur_out->w - 90, by = cur_out->h - 62, mx = bx - mw + 57, my = by - 62 - 8;
		if (power_menu3) for (int i = 0; i < 2; i++) if (in_box(px, py, mx + 4, my + 5 + i * 26, mw - 8, 24)) return 4 + i;
		if (in_box(px, py, bx, by, 57, 28)) return 3;
		struct logon_row r3 = l.row; r3.field_y += 14; r3.btn_y += 14; return logon_over_button(&r3, px, py) ? 2 : 0;
	}
	if (logon_over_button(&l.row, px, py)) return 2; return in_box(px, py, l.sw.x, l.sw.y, l.sw.w, l.sw.h) ? 1 : 0;
}
static void hover_update(void) {                                   /* redraw only when the hot element changes */
	int h = hover_now(), c = cur_out ? logon_chrome_at(cur_out->w, cur_out->h, NULL, px, py) : -1;
	if (h != hover_id || c != chrome_id) { hover_id = h; chrome_id = c; logon_chrome_hover = c; dirty = true; }
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); hover_update();
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (button == BTN_LEFT) { bool dn = state == WL_POINTER_BUTTON_STATE_PRESSED; btn_down = dn && hover_id == 1; arrow_down = dn && hover_id == 2; dirty = true; }
	if (button != BTN_LEFT || state != WL_POINTER_BUTTON_STATE_PRESSED || !cur_out) return;
	struct layout l = layout_for(cur_out->w, cur_out->h);
	if (page == 0) { if (!in_box(px, py, l.sw0.x, l.sw0.y, l.sw0.w, l.sw0.h)) page = 1; else page = 3; redraw_all(); return; }
	if (page == 3) {
		int hh = hover_now();
		if (hh == 3) { power_menu3 = !power_menu3; redraw_all(); return; }
		if (hh == 4) { if (system("wayhorn-endsession restart") != 0) { } return; }
		if (hh == 5) { if (system("wayhorn-endsession shutdown") != 0) { } return; }
		power_menu3 = false; if (hh == 2) try_unlock(); redraw_all(); return;
	}
	if (page == 2) { if (in_box(px, py, l.ok.x, l.ok.y, l.ok.w, l.ok.h)) { page = 1; failed = false; memset(pw, 0, sizeof pw); redraw_all(); } return; }
	if (in_box(px, py, l.sw.x, l.sw.y, l.sw.w, l.sw.h)) { page = 3; redraw_all(); return; }
	if (logon_over_button(&l.row, px, py)) try_unlock();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
	.axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source,
	.axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete,
};

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
	(void)d;
	if (caps & WL_SEAT_CAPABILITY_POINTER) wl_pointer_add_listener(wl_seat_get_pointer(s), &ptr_listener, NULL);
	if (caps & WL_SEAT_CAPABILITY_KEYBOARD) wl_keyboard_add_listener(wl_seat_get_keyboard(s), &kb_listener, NULL);
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

/* ---------- lock protocol + registry ---------- */

static void on_locked(void *d, struct ext_session_lock_v1 *l) { (void)d; (void)l; locked_by_compositor = true; }
static void on_finished(void *d, struct ext_session_lock_v1 *l) {
	(void)d; (void)l;
	fprintf(stderr, "wayhorn-lock: the compositor refused or ended the lock\n");
	done = true;
}
static const struct ext_session_lock_v1_listener lock_listener = { on_locked, on_finished };

static void ls_configure(void *d, struct ext_session_lock_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
	struct out *o = d;
	ext_session_lock_surface_v1_ack_configure(ls, serial);
	o->w = w; o->h = h;
	o->configured = true;
	draw_out(o);
	wl_display_flush(display);
}
static const struct ext_session_lock_surface_v1_listener ls_listener = { ls_configure };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) {
		seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5);
		wl_seat_add_listener(seat, &seat_listener, NULL);
	} else if (!strcmp(iface, wl_output_interface.name)) {
		struct out *o = calloc(1, sizeof *o);
		o->wl = wl_registry_bind(r, name, &wl_output_interface, 1);
		o->name = name;
		wl_list_insert(&outs, &o->link);
		if (lock && compositor) {                                       /* a screen that appears while locked (after waking up): cover it too */
			o->surface = wl_compositor_create_surface(compositor);
			o->ls = ext_session_lock_v1_get_lock_surface(lock, o->surface, o->wl);
			ext_session_lock_surface_v1_add_listener(o->ls, &ls_listener, o);
		}
	} else if (!strcmp(iface, ext_session_lock_manager_v1_interface.name))
		lock_mgr = wl_registry_bind(r, name, &ext_session_lock_manager_v1_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) {
	(void)d; (void)r;
	struct out *o, *t;
	wl_list_for_each_safe(o, t, &outs, link) if (o->name == n) { wl_list_remove(&o->link); if (cur_out == o) cur_out = NULL; if (o->ls) ext_session_lock_surface_v1_destroy(o->ls); if (o->surface) wl_surface_destroy(o->surface); free(o); }
}
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int main(void) {
	struct passwd *pwd = getpwuid(getuid());
	snprintf(username, sizeof username, "%s", pwd ? pwd->pw_name : "user");
	snprintf(display_name, sizeof display_name, "%s", username);
	if (display_name[0]) display_name[0] = toupper((unsigned char)display_name[0]);

	logon_init();
	xctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);

	wl_list_init(&outs);
	display = wl_display_connect(NULL);
	if (!display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(display);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(display);
	if (!compositor || !shm || !lock_mgr) {
		fprintf(stderr, "wayhorn-lock: the compositor does not support ext-session-lock-v1\n");
		return 1;
	}

	lock = ext_session_lock_manager_v1_lock(lock_mgr);
	ext_session_lock_v1_add_listener(lock, &lock_listener, NULL);
	struct out *o;
	wl_list_for_each(o, &outs, link) {
		o->surface = wl_compositor_create_surface(compositor);
		o->ls = ext_session_lock_v1_get_lock_surface(lock, o->surface, o->wl);
		ext_session_lock_surface_v1_add_listener(o->ls, &ls_listener, o);
	}
	wl_display_roundtrip(display);

	/* the loop: events are read and handled, then at most one redraw per 16 ms; a lost connection ends the program (the compositor starts a new locker) */
	struct timespec last = { 0, 0 };
	while (!done) {
		while (wl_display_prepare_read(display) != 0) if (wl_display_dispatch_pending(display) < 0) { fprintf(stderr, "wayhorn-lock: lost the connection to the compositor\n"); return 1; }
		if (wl_display_flush(display) < 0 && errno != EAGAIN) { wl_display_cancel_read(display); fprintf(stderr, "wayhorn-lock: the connection broke\n"); return 1; }
		struct timespec bn; clock_gettime(CLOCK_MONOTONIC, &bn); long bms = bn.tv_sec * 1000L + bn.tv_nsec / 1000000;
		bool want_caret = ((bms / 530) % 2) == 0; if (want_caret != logon_caret_on) { logon_caret_on = want_caret; dirty = true; }
		if (rep_key && bms >= rep_next) { uint32_t k = rep_key; kb_key(NULL, NULL, 0, 0, k, WL_KEYBOARD_KEY_STATE_PRESSED); if (rep_key) rep_next = bms + 1000 / rep_rate; }
		int wait = (int)(530 - bms % 530);
		if (dirty) { struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now); long ms = (now.tv_sec - last.tv_sec) * 1000 + (now.tv_nsec - last.tv_nsec) / 1000000; wait = ms >= 16 ? 0 : (int)(16 - ms); }
		if (rep_key && rep_next - bms < wait) wait = rep_next - bms < 0 ? 0 : (int)(rep_next - bms);
		struct pollfd pfd = { wl_display_get_fd(display), POLLIN, 0 };
		int pr = poll(&pfd, 1, wait); if (pr < 0 && errno != EINTR) { wl_display_cancel_read(display); break; }
		if (pr > 0) { if (pfd.revents & (POLLERR | POLLHUP)) { wl_display_cancel_read(display); fprintf(stderr, "wayhorn-lock: the compositor closed the connection\n"); return 1; } if (wl_display_read_events(display) < 0) { fprintf(stderr, "wayhorn-lock: lost the connection to the compositor\n"); return 1; } } else wl_display_cancel_read(display);
		if (wl_display_dispatch_pending(display) < 0) { fprintf(stderr, "wayhorn-lock: lost the connection to the compositor\n"); return 1; }
		if (dirty) { struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now); long ms = (now.tv_sec - last.tv_sec) * 1000 + (now.tv_nsec - last.tv_nsec) / 1000000; if (ms >= 16) { do_redraw(); last = now; } }
	}
	return 0;
}
