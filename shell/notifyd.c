/* wayhorn-notifyd: the desktop notification service (org.freedesktop.Notifications), drawn as Vista's balloon tips:
 * a pale yellow rounded balloon with a grey border above the notification area, a bold title, the text, the sender's
 * icon and a close x. Balloons stack upwards from the taskbar, fade out after a few seconds (a critical one stays
 * longer), a click on one invokes its default action and closes it.
 *
 * Implements Notify, CloseNotification, GetCapabilities, GetServerInformation and the NotificationClosed /
 * ActionInvoked signals. A Wayhorn program can add the hint "x-wayhorn-command" (a shell command run when the balloon is
 * clicked: Explorer's "files waiting to be burned" balloon opens the disc's folder, though Explorer may have closed). Needs the GLib main loop (D-Bus) and the Wayland connection in the same loop. The shell
 * supervisor starts it so it owns the bus name before D-Bus tries to activate another daemon. */
#define _GNU_SOURCE
#include <cairo.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <wayland-client.h>

#include "outsel.h"
#include "ui.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

#define BAR_H 30
#define BW 312
#define BW_MAX 420
#define MAXN 12
#define PAD 12

static const char *XML =
"<node><interface name='org.freedesktop.Notifications'>"
"<method name='Notify'><arg type='s' name='app_name' direction='in'/><arg type='u' name='replaces_id' direction='in'/>"
"<arg type='s' name='app_icon' direction='in'/><arg type='s' name='summary' direction='in'/><arg type='s' name='body' direction='in'/>"
"<arg type='as' name='actions' direction='in'/><arg type='a{sv}' name='hints' direction='in'/><arg type='i' name='expire_timeout' direction='in'/>"
"<arg type='u' name='id' direction='out'/></method>"
"<method name='CloseNotification'><arg type='u' name='id' direction='in'/></method>"
"<method name='GetCapabilities'><arg type='as' name='caps' direction='out'/></method>"
"<method name='GetServerInformation'><arg type='s' name='name' direction='out'/><arg type='s' name='vendor' direction='out'/>"
"<arg type='s' name='version' direction='out'/><arg type='s' name='spec_version' direction='out'/></method>"
"<signal name='NotificationClosed'><arg type='u' name='id'/><arg type='u' name='reason'/></signal>"
"<signal name='ActionInvoked'><arg type='u' name='id'/><arg type='s' name='action_key'/></signal>"
"</interface></node>";

struct note {
	guint id;
	char *app, *icon, *title, *body;
	char *command;                  /* the x-wayhorn-command hint: run on a click */
	bool has_default, critical;
	guint timer;
	struct wl_surface *surf;
	struct zwlr_layer_surface_v1 *ls;
	int w, h;
	int slot_y;                     /* distance of its bottom edge above the bar */
	bool configured;
	double alpha;
	guint fade;
	struct wl_buffer *buf;
	void *data; size_t size;
};
static struct note *notes[MAXN];
static int n_notes;
static guint next_id = 1;
static GDBusConnection *bus;

static struct {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wl_output *output;
} W;
static struct note *ptr_note;
static double px, py;

/* ---------- text helpers ---------- */

/* the little markup notifications may carry: <b>, <i>, <u>, <a href> and the five entities */
static char *plain(const char *in) {
	GString *o = g_string_new(NULL);
	for (const char *p = in; *p; p++) {
		if (*p == '<') { const char *e = strchr(p, '>'); if (e) { if (!g_ascii_strncasecmp(p, "<br", 3)) g_string_append_c(o, '\n'); p = e; continue; } }
		if (*p == '&') {
			static const struct { const char *e, *r; } ent[] = { { "&amp;", "&" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" }, { "&apos;", "'" } };
			bool hit = false;
			for (unsigned i = 0; i < G_N_ELEMENTS(ent); i++) {
				size_t l = strlen(ent[i].e);
				if (!strncmp(p, ent[i].e, l)) { g_string_append(o, ent[i].r); p += l - 1; hit = true; break; }
			}
			if (hit) continue;
		}
		g_string_append_c(o, *p);
	}
	return g_string_free(o, FALSE);
}

static PangoLayout *layout(cairo_t *cr, const char *text, const char *font, int width) {
	PangoLayout *pl = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(font);
	pango_layout_set_font_description(pl, fd);
	pango_font_description_free(fd);
	pango_layout_set_width(pl, width * PANGO_SCALE);
	pango_layout_set_wrap(pl, PANGO_WRAP_WORD_CHAR);
	pango_layout_set_ellipsize(pl, PANGO_ELLIPSIZE_END);
	pango_layout_set_height(pl, -5);                         /* at most five lines */
	pango_layout_set_text(pl, text, -1);
	return pl;
}

/* ---------- drawing ---------- */

/* Vista's balloon, measured in the VM ("You have files waiting to be burned to disc."): a 16 px icon, the title in Segoe UI
   12 pt dark blue (0, 51, 153) beside it, the text in Segoe UI 9 pt black below, a 1 px black rounded border, a white to
   (234, 235, 244) gradient, and as wide as its text (54 high for one line each) */
#define B_TITLE_FONT (strstr(ui_font, "Segoe") ? "Segoe UI 12" : ui_font)
#define B_TX 32            /* the text's left edge, after the icon */
#define B_RIGHT 28         /* room for the close x */
static int text_w(const char *s, const char *font) {
	cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8); cairo_t *cr = cairo_create(cs);
	PangoLayout *pl = layout(cr, s, font, 2000); int w; pango_layout_get_pixel_size(pl, &w, NULL);
	g_object_unref(pl); cairo_destroy(cr); cairo_surface_destroy(cs);
	return w;
}
static int note_width(struct note *n) {
	int w = text_w(n->title, B_TITLE_FONT);
	if (n->body[0]) { int b = text_w(n->body, ui_font); if (b > w) w = b; }
	w += B_TX + B_RIGHT + 4;
	return w < 200 ? 200 : w > BW_MAX ? BW_MAX : w;
}
static int measure(struct note *n) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8);
	cairo_t *cr = cairo_create(s);
	int tw = n->w - B_TX - B_RIGHT, h = 5 + 9;
	PangoLayout *t = layout(cr, n->title, B_TITLE_FONT, tw), *b = n->body[0] ? layout(cr, n->body, ui_font, tw) : NULL;
	int ph;
	pango_layout_get_pixel_size(t, NULL, &ph); h += ph + 3;
	if (b) { int bh; pango_layout_get_pixel_size(b, NULL, &bh); h += bh; g_object_unref(b); }
	g_object_unref(t);
	cairo_destroy(cr); cairo_surface_destroy(s);
	return (h < 40 ? 40 : h) + 5;      /* + the shadow */
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

#define TAIL 10          /* the pointer of the balloon, towards the tray */
static void note_ink(cairo_t *cr, double r, double g, double b) { if (ui_dark()) ui_dark_rgb(&r, &g, &b); cairo_pattern_t *p = cairo_pattern_create_rgb(r, g, b); cairo_set_source(cr, p); cairo_pattern_destroy(p); }   /* as it is: darken_pale_on.h would turn the light ink dark again */
static void draw_note(struct note *n, cairo_t *cr) {
	int bw = n->w, bh = n->h - TAIL;
	/* soft shadow */
	for (int i = 4; i >= 1; i--) { rounded(cr, 2 - i + 1, 3 - i + 1, bw - 2 + 2 * i - 2, bh - 2 + 2 * i - 2, 5 + i); cairo_set_source_rgba(cr, 0, 0, 0, 0.05); cairo_fill(cr); }
	/* the balloon with its tail at the bottom right */
	cairo_new_path(cr);
	rounded(cr, 1.5, 1.5, bw - 5, bh - 5, 5);
	cairo_move_to(cr, bw - 40, bh - 3.5); cairo_line_to(cr, bw - 26, bh + TAIL - 3); cairo_line_to(cr, bw - 24, bh - 3.5);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, bh);
	cairo_pattern_add_color_stop_rgb(g, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(g, 1, 234 / 255.0, 235 / 255.0, 244 / 255.0);
	cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	/* the icon (Vista's "i", or the sender's own), the title beside it, the text below */
	cairo_surface_t *ic = NULL;
	if (!n->icon[0] || !strcmp(n->icon, "dialog-information")) {
		static cairo_surface_t *info; char p[700];
		if (!info) { snprintf(p, sizeof p, "%s/notify/info16.png", ui_assets_dir()); info = cairo_image_surface_create_from_png(p); }
		if (cairo_surface_status(info) == CAIRO_STATUS_SUCCESS) ic = info;
	}
	if (!ic) ic = ui_icon_or_app(n->icon[0] ? n->icon : "dialog-information", 16);
	if (ic) {
		double iw = cairo_image_surface_get_width(ic);
		cairo_save(cr); cairo_translate(cr, 13, 10); if (iw > 16) cairo_scale(cr, 16 / iw, 16 / iw);
		cairo_set_source_surface(cr, ic, 0, 0); cairo_paint(cr); cairo_restore(cr);
	}
	int tw = bw - B_TX - B_RIGHT;
	note_ink(cr, 0, 51 / 255.0, 153 / 255.0);
	PangoLayout *t = layout(cr, n->title, B_TITLE_FONT, tw);
	cairo_move_to(cr, B_TX, 6); pango_cairo_show_layout(cr, t);
	int th; pango_layout_get_pixel_size(t, NULL, &th); g_object_unref(t);
	if (n->body[0]) {
		note_ink(cr, 0, 0, 0);
		PangoLayout *b = layout(cr, n->body, ui_font, tw);
		cairo_move_to(cr, B_TX, 6 + th + 3); pango_cairo_show_layout(cr, b); g_object_unref(b);
	}
	/* close x: grey, red under the pointer */
	bool over = ptr_note == n && px > bw - 24 && py < 22;
	cairo_set_source_rgb(cr, over ? 0.8 : 0.55, over ? 0.1 : 0.55, over ? 0.1 : 0.58);
	cairo_set_line_width(cr, 1.8);
	cairo_move_to(cr, bw - 21, 8); cairo_line_to(cr, bw - 15, 14); cairo_move_to(cr, bw - 15, 8); cairo_line_to(cr, bw - 21, 14); cairo_stroke(cr);
}

struct buf { void *data; size_t size; };
static void buffer_release(void *d, struct wl_buffer *b) { struct buf *x = d; wl_buffer_destroy(b); munmap(x->data, x->size); free(x); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void paint(struct note *n) {
	if (!n->configured) return;
	int w = n->w, h = n->h, stride = w * 4;
	size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-notifyd", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(W.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *x = calloc(1, sizeof *x); x->data = data; x->size = size;
	wl_buffer_add_listener(wb, &buffer_listener, x);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	cairo_push_group(cr);
	draw_note(n, cr);
	cairo_pop_group_to_source(cr);
	cairo_paint_with_alpha(cr, n->alpha);
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(n->surf, wb, 0, 0);
	wl_surface_damage_buffer(n->surf, 0, 0, w, h);
	wl_surface_commit(n->surf);
}

/* ---------- stack ---------- */

static void restack(void) {
	int y = BAR_H + 6;
	for (int i = n_notes - 1; i >= 0; i--) {         /* the newest sits lowest */
		struct note *n = notes[i];
		n->slot_y = y;
		if (n->ls) { zwlr_layer_surface_v1_set_margin(n->ls, 0, 8, y, 0); wl_surface_commit(n->surf); }
		y += n->h + 6;
	}
}

static void emit_closed(guint id, guint reason) {
	if (bus) g_dbus_connection_emit_signal(bus, NULL, "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "NotificationClosed",
		g_variant_new("(uu)", id, reason), NULL);
}

static void note_free(struct note *n) {
	if (n->timer) g_source_remove(n->timer);
	if (n->fade) g_source_remove(n->fade);
	if (n->ls) zwlr_layer_surface_v1_destroy(n->ls);
	if (n->surf) wl_surface_destroy(n->surf);
	if (ptr_note == n) ptr_note = NULL;
	g_free(n->app); g_free(n->icon); g_free(n->title); g_free(n->body); g_free(n->command);
	g_free(n);
}

static void close_note(struct note *n, guint reason) {
	for (int i = 0; i < n_notes; i++)
		if (notes[i] == n) { memmove(&notes[i], &notes[i + 1], sizeof(void *) * (n_notes - i - 1)); n_notes--; break; }
	emit_closed(n->id, reason);
	note_free(n);
	restack();
	wl_display_flush(W.display);
}

static gboolean fade_step(gpointer d) {
	struct note *n = d;
	n->alpha -= 0.12;
	if (n->alpha <= 0.05) { n->fade = 0; close_note(n, 1); return G_SOURCE_REMOVE; }
	paint(n);
	wl_display_flush(W.display);
	return G_SOURCE_CONTINUE;
}
static gboolean expire(gpointer d) { struct note *n = d; n->timer = 0; n->fade = g_timeout_add(40, fade_step, n); return G_SOURCE_REMOVE; }

static void ls_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
	struct note *n = d; (void)w; (void)h;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	n->configured = true;
	paint(n);
	wl_display_flush(W.display);
}
static void ls_closed(void *d, struct zwlr_layer_surface_v1 *ls) { (void)d; (void)ls; }
static const struct zwlr_layer_surface_v1_listener ls_listener = { ls_configure, ls_closed };

static void show(struct note *n) {
	n->w = note_width(n);
	n->h = measure(n) + TAIL;
	n->alpha = 1;
	n->surf = wl_compositor_create_surface(W.compositor);
	n->ls = zwlr_layer_shell_v1_get_layer_surface(W.layer_shell, n->surf, W.output, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "wayhorn-balloon");
	zwlr_layer_surface_v1_set_size(n->ls, n->w, n->h);
	zwlr_layer_surface_v1_set_anchor(n->ls, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_exclusive_zone(n->ls, -1);
	zwlr_layer_surface_v1_add_listener(n->ls, &ls_listener, n);
	wl_surface_commit(n->surf);
}

/* ---------- D-Bus ---------- */

static struct note *find(guint id) { for (int i = 0; i < n_notes; i++) if (notes[i]->id == id) return notes[i]; return NULL; }

static void method_call(GDBusConnection *c, const gchar *sender, const gchar *path, const gchar *iface, const gchar *method,
		GVariant *params, GDBusMethodInvocation *inv, gpointer user) {
	(void)c; (void)sender; (void)path; (void)iface; (void)user;
	if (!strcmp(method, "Notify")) {
		const char *app, *icon, *summary, *body; guint replaces; GVariant *actions, *hints; gint32 timeout;
		g_variant_get(params, "(&su&s&s&s@as@a{sv}i)", &app, &replaces, &icon, &summary, &body, &actions, &hints, &timeout);
		struct note *n = replaces ? find(replaces) : NULL;
		bool fresh = !n;
		if (fresh) {
			if (n_notes >= MAXN) close_note(notes[0], 3);
			n = g_new0(struct note, 1);
			n->id = replaces ? replaces : next_id++;
			notes[n_notes++] = n;
		} else { g_free(n->app); g_free(n->icon); g_free(n->title); g_free(n->body); if (n->timer) g_source_remove(n->timer); n->timer = 0; n->alpha = 1; }
		n->app = g_strdup(app);
		n->icon = g_strdup(icon);
		if (!n->icon[0]) { /* an image-path hint stands in for the icon name */
			GVariant *v = g_variant_lookup_value(hints, "image-path", G_VARIANT_TYPE_STRING);
			if (v) { g_free(n->icon); n->icon = g_strdup(g_variant_get_string(v, NULL)); g_variant_unref(v); }
			else if (app[0]) { g_free(n->icon); n->icon = g_strdup(app); }
		}
		n->title = plain(summary[0] ? summary : app);
		n->body = plain(body);
		n->has_default = false;
		g_free(n->command); n->command = NULL;
		{ GVariant *c = g_variant_lookup_value(hints, "x-wayhorn-command", G_VARIANT_TYPE_STRING);
		  if (c) { n->command = g_strdup(g_variant_get_string(c, NULL)); g_variant_unref(c); } }
		for (gsize i = 0; i + 1 < g_variant_n_children(actions); i += 2) {
			const char *k; g_variant_get_child(actions, i, "&s", &k);
			if (!strcmp(k, "default")) n->has_default = true;
		}
		if (fresh) {                                                     /* Vista's balloon sound, or New Mail Notification for a mail program; */
			GVariant *q = g_variant_lookup_value(hints, "suppress-sound", NULL);   /* not when the program plays its own sound */
			GVariant *sf = g_variant_lookup_value(hints, "sound-file", NULL), *sn = g_variant_lookup_value(hints, "sound-name", NULL);
			bool quiet = (q && g_variant_is_of_type(q, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(q)) || sf || sn;
			if (q) g_variant_unref(q);
			if (sf) g_variant_unref(sf);
			if (sn) g_variant_unref(sn);
			bool mail = strcasestr(app, "mail") || strcasestr(app, "thunderbird") || strcasestr(app, "evolution") || strcasestr(app, "geary");
			if (!quiet) ui_play_sound(mail ? "MailBeep" : "SystemNotification");
		}
		GVariant *u = g_variant_lookup_value(hints, "urgency", G_VARIANT_TYPE_BYTE);
		n->critical = u && g_variant_get_byte(u) == 2;
		if (u) g_variant_unref(u);
		int ms = timeout < 0 ? (n->critical ? 15000 : 7000) : timeout;
		g_variant_unref(actions); g_variant_unref(hints);
		if (fresh) show(n);
		else { n->h = measure(n) + TAIL; zwlr_layer_surface_v1_set_size(n->ls, n->w, n->h); paint(n); }
		if (ms > 0) n->timer = g_timeout_add(ms, expire, n);
		restack();
		wl_display_flush(W.display);
		g_dbus_method_invocation_return_value(inv, g_variant_new("(u)", n->id));
	} else if (!strcmp(method, "CloseNotification")) {
		guint id; g_variant_get(params, "(u)", &id);
		struct note *n = find(id);
		if (n) close_note(n, 3);
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "GetCapabilities")) {
		const char *caps[] = { "body", "body-markup", "icon-static", "actions", NULL };
		g_dbus_method_invocation_return_value(inv, g_variant_new("(^as)", caps));
	} else if (!strcmp(method, "GetServerInformation")) {
		g_dbus_method_invocation_return_value(inv, g_variant_new("(ssss)", "wayhorn-notifyd", "wayhorn", "1.0", "1.2"));
	}
}
static const GDBusInterfaceVTable vtable = { method_call, NULL, NULL, { 0 } };

static void bus_acquired(GDBusConnection *c, const gchar *name, gpointer user) {
	(void)name; (void)user;
	bus = c;
	GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(XML, NULL);
	g_dbus_connection_register_object(c, "/org/freedesktop/Notifications", info->interfaces[0], &vtable, NULL, NULL, NULL);
	g_dbus_node_info_unref(info);
}
static void name_lost(GDBusConnection *c, const gchar *name, gpointer user) {
	(void)c; (void)name; (void)user;
	g_printerr("wayhorn-notifyd: another notification daemon owns the name; staying idle\n");
}

/* ---------- Wayland ---------- */

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)s;
	ptr_note = NULL;
	for (int i = 0; i < n_notes; i++) if (notes[i]->surf == sf) ptr_note = notes[i];
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (ptr_note) { if (ptr_note->timer) { g_source_remove(ptr_note->timer); ptr_note->timer = 0; } }   /* hovering keeps it */
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {
	(void)d; (void)p; (void)s; (void)sf;
	if (ptr_note && !ptr_note->timer && !ptr_note->fade) ptr_note->timer = g_timeout_add(3000, expire, ptr_note);
	ptr_note = NULL;
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t;
	px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (ptr_note) paint(ptr_note);
	wl_display_flush(W.display);
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t b, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)t;
	if (b != BTN_LEFT || state != WL_POINTER_BUTTON_STATE_PRESSED || !ptr_note) return;
	struct note *n = ptr_note;
	if (px > n->w - 24 && py < 22) close_note(n, 2);
	else {
		if (n->has_default && bus) g_dbus_connection_emit_signal(bus, NULL, "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
			"ActionInvoked", g_variant_new("(us)", n->id, "default"), NULL);
		if (n->command && n->command[0]) { GError *e = NULL; char *argv[] = { "sh", "-c", n->command, NULL };
			g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &e); g_clear_error(&e); }
		close_note(n, 2);
	}
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis, ptr_frame, ptr_axis_source, ptr_axis_stop, ptr_axis_discrete };

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !W.pointer) { W.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(W.pointer, &ptr_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) W.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) W.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name)) W.layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) { W.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(W.seat, &seat_listener, NULL); }
	else if (!strcmp(iface, wl_output_interface.name)) ui_output_bind(r, name, ver);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; ui_output_unbind(n); }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static gboolean wl_ready(gint fd, GIOCondition cond, gpointer d) {
	(void)fd; (void)d;
	if (cond & (G_IO_ERR | G_IO_HUP)) exit(0);
	if (wl_display_dispatch(W.display) < 0) exit(0);
	wl_display_flush(W.display);
	return G_SOURCE_CONTINUE;
}

/* Wayhorn Calendar's reminders: the calendar leaves the time of the next one in next-reminder (seconds since 1970, 0: none).
 * When it comes, its Reminder window is opened, once for each time written there. */
static gboolean calendar_tick(gpointer d) {
	(void)d; static gint64 shown; gchar *p = g_build_filename(g_get_user_data_dir(), "wayhorn", "calendar", "next-reminder", NULL), *t = NULL;
	if (g_file_get_contents(p, &t, NULL, NULL)) {
		gint64 at = g_ascii_strtoll(t, NULL, 10);
		if (at > 0 && at != shown && at <= time(NULL)) { shown = at; gchar *av[] = { "wayhorn-calendar", "--reminders", NULL }; g_spawn_async(NULL, av, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL); }
	}
	g_free(t); g_free(p); return G_SOURCE_CONTINUE;
}

int main(void) {
	prctl(PR_SET_PDEATHSIG, SIGTERM);           /* leave with the compositor that started us */
	if (getppid() == 1) return 0;
	ui_init(); ui_dark_text(true);
	W.display = wl_display_connect(NULL);
	if (!W.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(W.display);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(W.display);
	if (!W.compositor || !W.shm || !W.layer_shell) { fprintf(stderr, "missing globals\n"); return 1; }
	W.output = ui_output_pick(W.display, true);
	wl_display_roundtrip(W.display);
	g_unix_fd_add(wl_display_get_fd(W.display), G_IO_IN | G_IO_ERR | G_IO_HUP, wl_ready, NULL);
	g_bus_own_name(G_BUS_TYPE_SESSION, "org.freedesktop.Notifications", G_BUS_NAME_OWNER_FLAGS_REPLACE | G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT,
		bus_acquired, NULL, name_lost, NULL, NULL);
	g_timeout_add_seconds(20, calendar_tick, NULL);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
	return 0;
}
