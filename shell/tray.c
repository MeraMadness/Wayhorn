#define _GNU_SOURCE
#include <gio/gio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "tray.h"
#include "ui.h"

#define WATCHER_NAME "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"
#define SNI_IFACE    "org.kde.StatusNotifierItem"

static GDBusConnection *bus;
static GPtrArray *items;           /* struct tray_item * */
/* exists before tray_init(): the taskbar can get toplevel events (and lay out) before it runs */
__attribute__((constructor)) static void tray_items_early(void) { items = g_ptr_array_new(); }
static tray_changed_cb changed_cb;
static void *changed_user;
static bool watcher_is_us;
static guint watcher_sig_reg, watcher_sig_unreg, watcher_watch;
static guint watcher_reg_id;
static GPtrArray *own_registered;  /* char * "bus/path", when we are the watcher */
static bool host_registered;

static void changed(void) { if (changed_cb) changed_cb(changed_user); }

static bool item_alive(struct tray_item *it) {
	for (guint i = 0; i < items->len; i++) if (g_ptr_array_index(items, i) == it) return true;
	return false;
}

static void set_str(char **dst, const char *v) {
	g_free(*dst);
	*dst = v && *v ? g_strdup(v) : NULL;
}

/* ---------- item properties ---------- */

static void parse_pixmap(struct tray_item *it, GVariant *val) {
	GVariantIter iter;
	gint w, h, bw = 0, bh = 0;
	GVariant *bytes, *best = NULL;
	g_variant_iter_init(&iter, val);
	while (g_variant_iter_next(&iter, "(ii@ay)", &w, &h, &bytes)) {
		if (w > bw && (gsize)w * h * 4 == g_variant_get_size(bytes)) {
			if (best) g_variant_unref(best);
			best = bytes; bw = w; bh = h;
		} else g_variant_unref(bytes);
	}
	if (!best) return;
	if (it->pixmap) cairo_surface_destroy(it->pixmap);
	it->pixmap = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, bw, bh);
	cairo_surface_flush(it->pixmap);
	guint32 *dst = (guint32 *)cairo_image_surface_get_data(it->pixmap);
	int stride = cairo_image_surface_get_stride(it->pixmap) / 4;
	const guchar *src = g_variant_get_data(best);
	for (int y = 0; y < bh; y++)
		for (int x = 0; x < bw; x++) {
			const guchar *p = src + (y * bw + x) * 4; /* A R G B, network order */
			guint a = p[0], r = p[1] * a / 255, g = p[2] * a / 255, b = p[3] * a / 255;
			dst[y * stride + x] = (a << 24) | (r << 16) | (g << 8) | b;
		}
	cairo_surface_mark_dirty(it->pixmap);
	g_variant_unref(best);
}

static void apply_props(struct tray_item *it, GVariant *dict) {
	GVariantIter iter;
	const gchar *key;
	GVariant *val;
	g_variant_iter_init(&iter, dict);
	while (g_variant_iter_next(&iter, "{&sv}", &key, &val)) {
		bool is_s = g_variant_is_of_type(val, G_VARIANT_TYPE_STRING);
		bool is_o = g_variant_is_of_type(val, G_VARIANT_TYPE_OBJECT_PATH);
		if (is_s && !strcmp(key, "Id")) set_str(&it->id, g_variant_get_string(val, NULL));
		else if (is_s && !strcmp(key, "Title")) set_str(&it->title, g_variant_get_string(val, NULL));
		else if (is_s && !strcmp(key, "Status")) set_str(&it->status, g_variant_get_string(val, NULL));
		else if (is_s && !strcmp(key, "IconName")) set_str(&it->icon_name, g_variant_get_string(val, NULL));
		else if (is_s && !strcmp(key, "AttentionIconName")) set_str(&it->attn_icon, g_variant_get_string(val, NULL));
		else if (is_s && !strcmp(key, "IconThemePath")) set_str(&it->theme_path, g_variant_get_string(val, NULL));
		else if (is_o && !strcmp(key, "Menu")) set_str(&it->menu, g_variant_get_string(val, NULL));
		else if (!strcmp(key, "ItemIsMenu") && g_variant_is_of_type(val, G_VARIANT_TYPE_BOOLEAN))
			it->is_menu = g_variant_get_boolean(val);
		else if (!strcmp(key, "IconPixmap")) parse_pixmap(it, val);
		g_variant_unref(val);
	}
	if (it->rendered) {
		if (it->rendered_owned) cairo_surface_destroy(it->rendered);
		it->rendered = NULL;
	}
}

static long mono_s(void) { return (long)(g_get_monotonic_time() / G_USEC_PER_SEC); }
static void touch(struct tray_item *it) { if (it) it->active = mono_s(); }
static bool hide_inactive = true;
void tray_set_hide_inactive(bool on) { hide_inactive = on; }
static void on_getall(GObject *src, GAsyncResult *res, gpointer data) {
	struct tray_item *it = data;
	GError *err = NULL;
	GVariant *ret = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (!item_alive(it)) { if (ret) g_variant_unref(ret); g_clear_error(&err); return; }
	if (!ret) { g_clear_error(&err); return; }
	GVariant *dict = g_variant_get_child_value(ret, 0);
	apply_props(it, dict);
	g_variant_unref(dict);
	g_variant_unref(ret);
	if (!it->ready) it->active = mono_s();                          /* a new icon shows in the bar first, as in Vista */
	it->ready = true;
	changed();
}

static void refresh(struct tray_item *it) {
	g_dbus_connection_call(bus, it->bus, it->path, "org.freedesktop.DBus.Properties", "GetAll",
		g_variant_new("(s)", SNI_IFACE), G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE,
		2000, NULL, on_getall, it);
}

static void on_item_signal(GDBusConnection *c, const gchar *sender, const gchar *path,
		const gchar *iface, const gchar *name, GVariant *params, gpointer data) {
	(void)c; (void)sender; (void)path; (void)iface; (void)params;
	struct tray_item *it = data;
	if (!item_alive(it)) return;
	if (!strncmp(name, "New", 3)) refresh(it); /* NewIcon, NewStatus, NewTitle, ... */
}

/* "bus/path", ":1.65/org/ayatana/...", or just "bus" -> bus + path */
static bool split_service(const char *service, const char *sender, char **bus_out, char **path_out) {
	if (!service || !*service) return false;
	if (service[0] == '/') { /* just a path: the caller is the bus name */
		if (!sender) return false;
		*bus_out = g_strdup(sender); *path_out = g_strdup(service);
		return true;
	}
	const char *slash = strchr(service, '/');
	if (slash) { *bus_out = g_strndup(service, slash - service); *path_out = g_strdup(slash); }
	else { *bus_out = g_strdup(service); *path_out = g_strdup("/StatusNotifierItem"); }
	return true;
}

static struct tray_item *find_item(const char *b, const char *p) {
	for (guint i = 0; i < items->len; i++) {
		struct tray_item *it = g_ptr_array_index(items, i);
		if (!strcmp(it->bus, b) && !strcmp(it->path, p)) return it;
	}
	return NULL;
}

static void free_item(struct tray_item *it) {
	if (it->sub) g_dbus_connection_signal_unsubscribe(bus, it->sub);
	g_free(it->bus); g_free(it->path); g_free(it->id); g_free(it->title); g_free(it->icon_name);
	g_free(it->attn_icon); g_free(it->theme_path); g_free(it->status); g_free(it->menu);
	if (it->pixmap) cairo_surface_destroy(it->pixmap);
	if (it->rendered && it->rendered_owned) cairo_surface_destroy(it->rendered);
	g_free(it);
}

static void add_item(const char *service, const char *sender) {
	char *b, *p;
	if (!split_service(service, sender, &b, &p)) return;
	if (find_item(b, p)) { g_free(b); g_free(p); return; }
	struct tray_item *it = g_new0(struct tray_item, 1);
	it->bus = b; it->path = p;
	g_ptr_array_add(items, it);
	it->sub = g_dbus_connection_signal_subscribe(bus, b, SNI_IFACE, NULL, p, NULL,
		G_DBUS_SIGNAL_FLAGS_NONE, on_item_signal, it, NULL);
	refresh(it);
}

static void remove_item(const char *service, const char *sender) {
	char *b, *p;
	if (!split_service(service, sender, &b, &p)) return;
	struct tray_item *it = find_item(b, p);
	g_free(b); g_free(p);
	if (!it) return;
	g_ptr_array_remove(items, it);
	free_item(it);
	changed();
}

static void remove_all_items(void) {
	while (items->len) {
		struct tray_item *it = g_ptr_array_index(items, items->len - 1);
		g_ptr_array_remove_index(items, items->len - 1);
		free_item(it);
	}
	changed();
}

/* ---------- client of an existing watcher ---------- */

static void on_watcher_signal(GDBusConnection *c, const gchar *sender, const gchar *path,
		const gchar *iface, const gchar *name, GVariant *params, gpointer data) {
	(void)c; (void)sender; (void)path; (void)iface; (void)data;
	const gchar *svc = NULL;
	g_variant_get(params, "(&s)", &svc);
	if (!strcmp(name, "StatusNotifierItemRegistered")) add_item(svc, NULL);
	else if (!strcmp(name, "StatusNotifierItemUnregistered")) remove_item(svc, NULL);
}

static void on_registered_items(GObject *src, GAsyncResult *res, gpointer data) {
	(void)data;
	GVariant *ret = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	if (!ret) return;
	GVariant *boxed = g_variant_get_child_value(ret, 0);
	GVariant *arr = g_variant_get_variant(boxed);
	GVariantIter iter;
	const gchar *svc;
	g_variant_iter_init(&iter, arr);
	while (g_variant_iter_next(&iter, "&s", &svc)) add_item(svc, NULL);
	g_variant_unref(arr); g_variant_unref(boxed); g_variant_unref(ret);
}

static void on_watcher_appeared(GDBusConnection *c, const gchar *name, const gchar *owner, gpointer d) {
	(void)name; (void)owner; (void)d;
	char host[96];
	snprintf(host, sizeof host, "org.kde.StatusNotifierHost-%d-1", getpid());
	g_bus_own_name_on_connection(c, host, G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL, NULL, NULL);
	g_dbus_connection_call(c, WATCHER_NAME, WATCHER_PATH, WATCHER_NAME, "RegisterStatusNotifierHost",
		g_variant_new("(s)", host), NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
	g_dbus_connection_call(c, WATCHER_NAME, WATCHER_PATH, "org.freedesktop.DBus.Properties", "Get",
		g_variant_new("(ss)", WATCHER_NAME, "RegisteredStatusNotifierItems"),
		G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, on_registered_items, NULL);
}

static void on_watcher_vanished(GDBusConnection *c, const gchar *name, gpointer d) {
	(void)c; (void)name; (void)d;
	remove_all_items();
}

static void start_client(void) {
	watcher_sig_reg = g_dbus_connection_signal_subscribe(bus, WATCHER_NAME, WATCHER_NAME,
		"StatusNotifierItemRegistered", WATCHER_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
		on_watcher_signal, NULL, NULL);
	watcher_sig_unreg = g_dbus_connection_signal_subscribe(bus, WATCHER_NAME, WATCHER_NAME,
		"StatusNotifierItemUnregistered", WATCHER_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
		on_watcher_signal, NULL, NULL);
	watcher_watch = g_bus_watch_name_on_connection(bus, WATCHER_NAME, G_BUS_NAME_WATCHER_FLAGS_NONE,
		on_watcher_appeared, on_watcher_vanished, NULL, NULL);
}

/* ---------- we are the watcher (no other tray host owns the name) ---------- */

static const char *watcher_xml =
	"<node><interface name='org.kde.StatusNotifierWatcher'>"
	"<method name='RegisterStatusNotifierItem'><arg type='s' direction='in'/></method>"
	"<method name='RegisterStatusNotifierHost'><arg type='s' direction='in'/></method>"
	"<property name='RegisteredStatusNotifierItems' type='as' access='read'/>"
	"<property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
	"<property name='ProtocolVersion' type='i' access='read'/>"
	"<signal name='StatusNotifierItemRegistered'><arg type='s'/></signal>"
	"<signal name='StatusNotifierItemUnregistered'><arg type='s'/></signal>"
	"<signal name='StatusNotifierHostRegistered'/>"
	"<signal name='StatusNotifierHostUnregistered'/>"
	"</interface></node>";

struct vanish { char *service; guint watch; };

static void on_item_vanished(GDBusConnection *c, const gchar *name, gpointer data) {
	(void)c; (void)name;
	struct vanish *v = data;
	for (guint i = 0; i < own_registered->len; i++)
		if (!strcmp(g_ptr_array_index(own_registered, i), v->service)) {
			g_ptr_array_remove_index(own_registered, i);
			break;
		}
	g_dbus_connection_emit_signal(bus, NULL, WATCHER_PATH, WATCHER_NAME,
		"StatusNotifierItemUnregistered", g_variant_new("(s)", v->service), NULL);
	remove_item(v->service, NULL);
}

static void watcher_method(GDBusConnection *c, const gchar *sender, const gchar *path,
		const gchar *iface, const gchar *method, GVariant *params,
		GDBusMethodInvocation *inv, gpointer data) {
	(void)c; (void)path; (void)iface; (void)data;
	const gchar *arg = NULL;
	g_variant_get(params, "(&s)", &arg);
	if (!strcmp(method, "RegisterStatusNotifierItem")) {
		char *b, *p;
		if (split_service(arg, sender, &b, &p)) {
			char *norm = g_strconcat(b, p, NULL);
			bool known = false;
			for (guint i = 0; i < own_registered->len; i++)
				if (!strcmp(g_ptr_array_index(own_registered, i), norm)) known = true;
			if (!known) {
				g_ptr_array_add(own_registered, g_strdup(norm));
				struct vanish *v = g_new0(struct vanish, 1);
				v->service = g_strdup(norm);
				v->watch = g_bus_watch_name_on_connection(bus, b, G_BUS_NAME_WATCHER_FLAGS_NONE,
					NULL, on_item_vanished, v, NULL);
				g_dbus_connection_emit_signal(bus, NULL, WATCHER_PATH, WATCHER_NAME,
					"StatusNotifierItemRegistered", g_variant_new("(s)", norm), NULL);
				add_item(norm, sender);
			}
			g_free(norm); g_free(b); g_free(p);
		}
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "RegisterStatusNotifierHost")) {
		host_registered = true;
		g_dbus_connection_emit_signal(bus, NULL, WATCHER_PATH, WATCHER_NAME,
			"StatusNotifierHostRegistered", NULL, NULL);
		g_dbus_method_invocation_return_value(inv, NULL);
	}
}

static GVariant *watcher_get(GDBusConnection *c, const gchar *sender, const gchar *path,
		const gchar *iface, const gchar *prop, GError **err, gpointer data) {
	(void)c; (void)sender; (void)path; (void)iface; (void)err; (void)data;
	if (!strcmp(prop, "RegisteredStatusNotifierItems")) {
		GVariantBuilder b;
		g_variant_builder_init(&b, G_VARIANT_TYPE("as"));
		for (guint i = 0; i < own_registered->len; i++)
			g_variant_builder_add(&b, "s", g_ptr_array_index(own_registered, i));
		return g_variant_builder_end(&b);
	}
	if (!strcmp(prop, "IsStatusNotifierHostRegistered")) return g_variant_new_boolean(TRUE);
	if (!strcmp(prop, "ProtocolVersion")) return g_variant_new_int32(0);
	return NULL;
}

static const GDBusInterfaceVTable watcher_vtable = { watcher_method, watcher_get, NULL, {0} };

static void on_name_acquired(GDBusConnection *c, const gchar *name, gpointer d) {
	(void)c; (void)name; (void)d;
	watcher_is_us = true; /* items arrive through watcher_method */
	host_registered = true;
}

static void on_name_lost(GDBusConnection *c, const gchar *name, gpointer d) {
	(void)c; (void)name; (void)d;
	if (watcher_reg_id) { g_dbus_connection_unregister_object(bus, watcher_reg_id); watcher_reg_id = 0; }
	if (!watcher_is_us) start_client(); /* someone else is the watcher: be a host */
}

static void start_watcher_or_client(void) {
	GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(watcher_xml, NULL);
	own_registered = g_ptr_array_new_with_free_func(g_free);
	watcher_reg_id = g_dbus_connection_register_object(bus, WATCHER_PATH,
		info->interfaces[0], &watcher_vtable, NULL, NULL, NULL);
	g_bus_own_name_on_connection(bus, WATCHER_NAME, G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE,
		on_name_acquired, on_name_lost, NULL, NULL);
}

/* ---------- item icons + actions ---------- */

cairo_surface_t *tray_item_icon(struct tray_item *it, int size) {
	if (it->rendered && it->rendered_size == size) return it->rendered;
	if (it->rendered && it->rendered_owned) cairo_surface_destroy(it->rendered);
	it->rendered = NULL;
	it->rendered_owned = false;
	it->rendered_size = size;

	const char *name = it->icon_name;
	if (it->status && !strcmp(it->status, "NeedsAttention") && it->attn_icon) name = it->attn_icon;
	cairo_surface_t *s = NULL;
	if (name && it->theme_path) {
		static const char *ext[2] = { "png", "svg" };
		for (int e = 0; e < 2 && !s; e++) {
			char path[1024];
			snprintf(path, sizeof path, "%s/%s.%s", it->theme_path, name, ext[e]);
			if (access(path, R_OK) == 0) s = ui_icon(path, size);
		}
	}
	/* Vista's tray is in colour: for a monochrome "-symbolic" icon use the app's colour one, dropping state words from the end
	   ("org.telegram.desktop-attention-symbolic" -> "org.telegram.desktop"); a state of attention becomes a red dot, as Telegram
	   draws its unread mark on Windows */
	size_t nl = name ? strlen(name) : 0;
	if (!s && nl > 9 && !strcmp(name + nl - 9, "-symbolic")) {
		char base[256]; snprintf(base, sizeof base, "%.*s", (int)(nl - 9), name);
		bool attention = strstr(base, "-attention") != NULL || (it->status && !strcmp(it->status, "NeedsAttention"));
		cairo_surface_t *c = NULL;
		for (int k = 0; k < 3 && !c; k++) {
			c = ui_icon(base, size);
			char *dash = strrchr(base, '-');
			if (c || !dash || strchr(dash, '.')) break;
			*dash = 0;
		}
		if (c && attention) {
			cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
			cairo_t *cr = cairo_create(out);
			double cw = cairo_image_surface_get_width(c);
			cairo_scale(cr, size / cw, size / cw); cairo_set_source_surface(cr, c, 0, 0); cairo_paint(cr); cairo_identity_matrix(cr);
			double r = size * 0.22, cx = size - r - 0.5, cy = size - r - 0.5;
			cairo_arc(cr, cx, cy, r + 1, 0, 2 * M_PI); cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill(cr);
			cairo_arc(cr, cx, cy, r, 0, 2 * M_PI); cairo_set_source_rgb(cr, 0.86, 0.13, 0.13); cairo_fill(cr);
			cairo_destroy(cr);
			it->rendered = out; it->rendered_owned = true;
			return out;
		}
		s = c;
	}
	if (!s && name) s = ui_icon(name, size); /* owned by the ui.c cache */
	if (s) { it->rendered = s; return s; }
	if (it->pixmap) {
		cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
		cairo_t *cr = cairo_create(out);
		double pw = cairo_image_surface_get_width(it->pixmap), ph = cairo_image_surface_get_height(it->pixmap);
		cairo_scale(cr, size / pw, size / ph);
		cairo_set_source_surface(cr, it->pixmap, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
		cairo_paint(cr);
		cairo_destroy(cr);
		it->rendered = out;
		it->rendered_owned = true;
	}
	return it->rendered;
}

/* ---- which icons stay in the bar ----
 * Like Vista, an app's icon waits under the arrow ("Show hidden icons") unless it asks for attention or you chose to show it; the ids you
 * pinned are kept in ~/.config/wayhorn/tray-shown (one per line). */
static GHashTable *pins; static time_t pins_mtime;
static char *pins_path(void) { return g_build_filename(g_get_home_dir(), ".config", "wayhorn", "tray-shown", NULL); }
static void pins_sync(void) {
	char *path = pins_path(); struct stat st; time_t mt = stat(path, &st) == 0 ? st.st_mtime : 0;
	if (pins && mt == pins_mtime) { g_free(path); return; }
	pins_mtime = mt;
	if (pins) g_hash_table_remove_all(pins); else pins = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	char *txt = NULL; if (g_file_get_contents(path, &txt, NULL, NULL)) { char **ln = g_strsplit(txt, "\n", -1); for (char **l = ln; *l; l++) if (**l) g_hash_table_add(pins, g_strdup(*l)); g_strfreev(ln); g_free(txt); }
	g_free(path);
}
static char *pin_key(struct tray_item *it) { return g_strdup(it->id && *it->id ? it->id : it->title && *it->title ? it->title : it->bus); }
bool tray_pinned(struct tray_item *it) { pins_sync(); char *k = pin_key(it); bool r = g_hash_table_contains(pins, k); g_free(k); return r; }
void tray_toggle_pin(struct tray_item *it) {
	pins_sync(); char *k = pin_key(it);
	if (g_hash_table_contains(pins, k)) g_hash_table_remove(pins, k); else g_hash_table_add(pins, g_strdup(k));
	g_free(k);
	GString *out = g_string_new(NULL); GHashTableIter hi; gpointer key; g_hash_table_iter_init(&hi, pins);
	while (g_hash_table_iter_next(&hi, &key, NULL)) g_string_append_printf(out, "%s\n", (char *)key);
	char *path = pins_path(), *dir = g_path_get_dirname(path); g_mkdir_with_parents(dir, 0755);
	g_file_set_contents(path, out->str, -1, NULL);
	struct stat st; if (stat(path, &st) == 0) pins_mtime = st.st_mtime;
	g_free(path); g_free(dir); g_string_free(out, TRUE);
}
/* "Hide": the ids kept in ~/.config/wayhorn/tray-hidden always wait under the arrow (Customize Notification Icons writes both files) */
static GHashTable *hides; static time_t hides_mtime;
static bool tray_hidden_always(struct tray_item *it) {
	char *path = g_build_filename(g_get_home_dir(), ".config", "wayhorn", "tray-hidden", NULL); struct stat st; time_t mt = stat(path, &st) == 0 ? st.st_mtime : 0;
	if (!hides || mt != hides_mtime) {
		hides_mtime = mt;
		if (hides) g_hash_table_remove_all(hides); else hides = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
		char *txt = NULL; if (g_file_get_contents(path, &txt, NULL, NULL)) { char **ln = g_strsplit(txt, "\n", -1); for (char **l = ln; *l; l++) if (**l) g_hash_table_add(hides, g_strdup(*l)); g_strfreev(ln); g_free(txt); }
	}
	g_free(path);
	char *k = pin_key(it); bool r = g_hash_table_contains(hides, k); g_free(k); return r;
}

/* what Customize Notification Icons lists: ~/.cache/wayhorn/tray-items (the items now, "id<TAB>name"), ~/.config/wayhorn/tray-seen
 * (every item ever shown, for "Past Items") and each one's 16 px icon in ~/.cache/wayhorn/tray-icons/<md5 of id>.png.
 * Cheap to call often: it writes only when the list changed. */
void tray_publish(void) {
	static char *last;
	GString *now = g_string_new(NULL);
	for (guint i = 0; i < items->len; i++) {
		struct tray_item *it = g_ptr_array_index(items, i);
		if (!it->ready) continue;
		char *k = pin_key(it);
		const char *name = it->title && *it->title ? it->title : (it->id && *it->id ? it->id : "Item");
		if (!strchr(k, '\t') && !strchr(k, '\n')) g_string_append_printf(now, "%s\t%s\n", k, name);
		g_free(k);
	}
	if (last && !strcmp(last, now->str)) { g_string_free(now, TRUE); return; }
	g_free(last); last = g_strdup(now->str);
	char *cache = g_build_filename(g_get_user_cache_dir(), "wayhorn", "tray-icons", NULL); g_mkdir_with_parents(cache, 0755);
	char *cur = g_build_filename(g_get_user_cache_dir(), "wayhorn", "tray-items", NULL);
	g_file_set_contents(cur, now->str, -1, NULL); g_free(cur);
	char *seenp = g_build_filename(g_get_home_dir(), ".config", "wayhorn", "tray-seen", NULL), *old = NULL;
	if (!g_file_get_contents(seenp, &old, NULL, NULL)) old = g_strdup("");
	GString *seen = g_string_new(old);
	for (guint i = 0; i < items->len; i++) {
		struct tray_item *it = g_ptr_array_index(items, i);
		if (!it->ready) continue;
		char *k = pin_key(it), *md5 = g_compute_checksum_for_string(G_CHECKSUM_MD5, k, -1);
		char *ip = g_strdup_printf("%s/%s.png", cache, md5);
		cairo_surface_t *ic = tray_item_icon(it, 16);
		if (ic) cairo_surface_write_to_png(ic, ip);
		char *line = g_strdup_printf("%s\t", k);
		bool known = !strncmp(old, line, strlen(line)); { char *nl = g_strdup_printf("\n%s", line); known = known || strstr(old, nl); g_free(nl); }
		if (!known && !strchr(k, '\t') && !strchr(k, '\n')) g_string_append_printf(seen, "%s%s\n", line, it->title && *it->title ? it->title : (it->id && *it->id ? it->id : "Item"));
		g_free(line); g_free(ip); g_free(md5); g_free(k);
	}
	if (strcmp(seen->str, old)) { char *dir = g_path_get_dirname(seenp); g_mkdir_with_parents(dir, 0755); g_free(dir); g_file_set_contents(seenp, seen->str, -1, NULL); }
	g_string_free(seen, TRUE); g_free(old); g_free(seenp); g_free(cache); g_string_free(now, TRUE);
}

static bool is_passive(struct tray_item *it) { return it->status && !strcmp(it->status, "Passive"); }
static bool is_hidden(struct tray_item *it) {
	if (is_passive(it)) return true;
	if (it->status && !strcmp(it->status, "NeedsAttention")) { it->active = mono_s(); return false; }   /* asking for attention counts as active */
	if (tray_pinned(it)) return false;                                   /* "Show" */
	if (tray_hidden_always(it)) return true;                             /* "Hide" */
	static long limit; if (!limit) { const char *e = getenv("WAYHORN_TRAY_INACTIVE"); limit = e && atol(e) > 0 ? atol(e) : TRAY_INACTIVE_S; }   /* tests: seconds */
	return hide_inactive && mono_s() - it->active >= limit;              /* "Hide when inactive", Vista's default */
}

int tray_n_hidden(void) {
	int n = 0;
	for (guint i = 0; i < items->len; i++) {
		struct tray_item *it = g_ptr_array_index(items, i);
		if (it->ready && is_hidden(it)) n++;
	}
	return n;
}

struct tray_item *tray_hidden(int idx) {
	int n = 0;
	for (guint i = 0; i < items->len; i++) {
		struct tray_item *it = g_ptr_array_index(items, i);
		if (it->ready && is_hidden(it) && n++ == idx) return it;
	}
	return NULL;
}
int tray_n_all(void) { int n = 0; for (guint i = 0; i < items->len; i++) if (((struct tray_item *)g_ptr_array_index(items, i))->ready) n++; return n; }
struct tray_item *tray_all(int idx) {
	int n = 0;
	for (guint i = 0; i < items->len; i++) { struct tray_item *it = g_ptr_array_index(items, i); if (it->ready && n++ == idx) return it; }
	return NULL;
}

void tray_activate_by(const char *bus_name, const char *path, int x, int y) {
	if (!bus_name || !path) return;
	g_dbus_connection_call(bus, bus_name, path, SNI_IFACE, "Activate", g_variant_new("(ii)", x, y),
		NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
}

/* shown if ready, not Passive, and we can actually draw its icon */
static bool is_visible(struct tray_item *it) {
	return it->ready && !is_hidden(it) && tray_item_icon(it, 16) != NULL;
}

int tray_n_visible(void) {
	int n = 0;
	for (guint i = 0; i < items->len; i++)
		if (is_visible(g_ptr_array_index(items, i))) n++;
	return n;
}

struct tray_item *tray_visible(int idx) {
	int n = 0;
	for (guint i = 0; i < items->len; i++) {
		struct tray_item *it = g_ptr_array_index(items, i);
		if (is_visible(it) && n++ == idx) return it;
	}
	return NULL;
}

static void call_item(struct tray_item *it, const char *method, int x, int y) {
	g_dbus_connection_call(bus, it->bus, it->path, SNI_IFACE, method, g_variant_new("(ii)", x, y),
		NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
}
void tray_item_activate(struct tray_item *it, int x, int y) { touch(it); call_item(it, "Activate", x, y); }     /* a click makes it active again */
void tray_item_secondary(struct tray_item *it, int x, int y) { touch(it); call_item(it, "SecondaryActivate", x, y); }
void tray_item_context(struct tray_item *it, int x, int y) { touch(it); call_item(it, "ContextMenu", x, y); }

/* ---------- dbusmenu ---------- */

#define DBUSMENU_IFACE "com.canonical.dbusmenu"

void tmenu_free(struct tmenu *m) {
	if (!m) return;
	if (m->kids) {
		for (guint i = 0; i < m->kids->len; i++) tmenu_free(g_ptr_array_index(m->kids, i));
		g_ptr_array_free(m->kids, TRUE);
	}
	g_free(m->label); g_free(m->icon); g_free(m->shortcut);
	g_free(m);
}

/* "_File" -> "File", "__" -> "_" (underscores mark keyboard mnemonics) */
static char *clean_label(const char *s) {
	char *out = g_malloc(strlen(s) + 1), *o = out;
	for (; *s; s++) {
		if (*s == '_') { if (s[1] == '_') { *o++ = '_'; s++; } continue; }
		*o++ = *s;
	}
	*o = 0;
	return out;
}

static struct tmenu *parse_node(GVariant *node, int depth) {
	gint32 id;
	GVariant *props, *kids;
	/* an app's menu item of another shape left props/kids unset (g_variant_get only warns) and the lookups below read garbage */
	if (!node || !g_variant_is_of_type(node, G_VARIANT_TYPE("(ia{sv}av)"))) {
		struct tmenu *m = g_new0(struct tmenu, 1);
		m->separator = true; m->visible = false;
		return m;
	}
	g_variant_get(node, "(i@a{sv}@av)", &id, &props, &kids);
	struct tmenu *m = g_new0(struct tmenu, 1);
	m->id = id; m->enabled = true; m->visible = true;
	const char *str; gboolean b; gint32 i;
	if (g_variant_lookup(props, "label", "&s", &str)) m->label = clean_label(str);
	if (g_variant_lookup(props, "type", "&s", &str) && !strcmp(str, "separator")) m->separator = true;
	if (g_variant_lookup(props, "visible", "b", &b)) m->visible = b;
	if (g_variant_lookup(props, "enabled", "b", &b)) m->enabled = b;
	if (g_variant_lookup(props, "icon-name", "&s", &str) && *str) m->icon = g_strdup(str);
	if (g_variant_lookup(props, "toggle-type", "&s", &str))
		m->toggle = !strcmp(str, "checkmark") ? 1 : !strcmp(str, "radio") ? 2 : 0;
	if (g_variant_lookup(props, "toggle-state", "i", &i)) m->state = i;
	if (depth < 8 && g_variant_n_children(kids) > 0) {
		m->kids = g_ptr_array_new();
		GVariantIter iter;
		GVariant *child;
		g_variant_iter_init(&iter, kids);
		while (g_variant_iter_next(&iter, "v", &child)) {
			g_ptr_array_add(m->kids, parse_node(child, depth + 1));
			g_variant_unref(child);
		}
	}
	g_variant_unref(props);
	g_variant_unref(kids);
	return m;
}

struct fetch { struct tray_item *it; tray_menu_cb cb; void *user; };

static void on_layout(GObject *src, GAsyncResult *res, gpointer d) {
	struct fetch *f = d;
	GVariant *ret = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	struct tmenu *root = NULL;
	if (ret) {
		GVariant *layout = g_variant_get_child_value(ret, 1);
		root = parse_node(layout, 0);
		g_variant_unref(layout);
		g_variant_unref(ret);
	}
	f->cb(item_alive(f->it) ? f->it : NULL, root, f->user);
	g_free(f);
}

static void on_about_to_show(GObject *src, GAsyncResult *res, gpointer d) {
	struct fetch *f = d;
	GVariant *ret = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	if (ret) g_variant_unref(ret); /* some apps lack AboutToShow; fetch anyway */
	if (!item_alive(f->it)) { f->cb(NULL, NULL, f->user); g_free(f); return; }
	GVariantBuilder none;
	g_variant_builder_init(&none, G_VARIANT_TYPE("as"));
	g_dbus_connection_call(bus, f->it->bus, f->it->menu, DBUSMENU_IFACE, "GetLayout",
		g_variant_new("(iias)", 0, -1, &none), G_VARIANT_TYPE("(u(ia{sv}av))"),
		G_DBUS_CALL_FLAGS_NONE, 3000, NULL, on_layout, f);
}

void tray_menu_fetch(struct tray_item *it, tray_menu_cb cb, void *user) {
	touch(it);
	if (!it->menu) { cb(it, NULL, user); return; }
	struct fetch *f = g_new0(struct fetch, 1);
	f->it = it; f->cb = cb; f->user = user;
	g_dbus_connection_call(bus, it->bus, it->menu, DBUSMENU_IFACE, "AboutToShow",
		g_variant_new("(i)", 0), G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL,
		on_about_to_show, f);
}

void tray_menu_click(const char *bus_name, const char *menu_path, int id) {
	if (!bus_name || !menu_path) return;
	g_dbus_connection_call(bus, bus_name, menu_path, DBUSMENU_IFACE, "Event",
		g_variant_new("(isvu)", id, "clicked", g_variant_new_int32(0), (guint32)time(NULL)),
		NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
}

/* ---------- system indicators ---------- */

static struct tray_sys sys;
static bool vol_busy;

const struct tray_sys *tray_sys_state(void) { return &sys; }

static void on_wpctl(GObject *src, GAsyncResult *res, gpointer d) {
	(void)d;
	vol_busy = false;
	GError *err = NULL;
	char *out = NULL;
	if (!g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, NULL, &err)) {
		g_clear_error(&err);
		if (sys.vol_ok) { sys.vol_ok = false; changed(); }
		g_object_unref(src);
		return;
	}
	g_object_unref(src);
	double v = 0;
	bool ok = out && sscanf(out, "Volume: %lf", &v) == 1;
	bool muted = out && strstr(out, "[MUTED]");
	int pct = (int)(v * 100 + 0.5);
	if (ok != sys.vol_ok || pct != sys.volume || muted != sys.muted) {
		sys.vol_ok = ok; sys.volume = pct; sys.muted = muted;
		changed();
	}
	g_free(out);
}

static gboolean vol_poll(gpointer d) {
	(void)d;
	if (vol_busy) return G_SOURCE_CONTINUE;
	GError *err = NULL;
	GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
		&err, "wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL);
	if (!p) { g_clear_error(&err); return G_SOURCE_CONTINUE; }
	vol_busy = true;
	g_subprocess_communicate_utf8_async(p, NULL, NULL, on_wpctl, NULL);
	return G_SOURCE_CONTINUE;
}

static void run_then_poll(const char *a, const char *b, const char *c) {
	GError *err = NULL;
	GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
		&err, "wpctl", a, b, c, NULL);
	if (p) g_object_unref(p);
	g_clear_error(&err);
	g_timeout_add(150, (GSourceFunc)vol_poll, NULL); /* refresh soon after the change */
}

void tray_volume_toggle_mute(void) { run_then_poll("set-mute", "@DEFAULT_AUDIO_SINK@", "toggle"); }

void tray_volume_set(int percent) {         /* an absolute volume, 0..100 (the Media Player toolbar's slider) */
	char arg[16];
	snprintf(arg, sizeof arg, "%d%%", percent < 0 ? 0 : percent > 100 ? 100 : percent);
	sys.volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;     /* shown at once; the poll confirms it */
	GError *err = NULL;
	GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
		&err, "wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", arg, NULL);
	if (p) g_object_unref(p);
	g_clear_error(&err);
	g_timeout_add(150, (GSourceFunc)vol_poll, NULL);
}

void tray_volume_step(int delta) {
	char arg[16];
	snprintf(arg, sizeof arg, "%d%%%s", delta < 0 ? -delta : delta, delta < 0 ? "-" : "+");
	GError *err = NULL;
	GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
		&err, "wpctl", "set-volume", "-l", "1.0", "@DEFAULT_AUDIO_SINK@", arg, NULL);
	if (p) g_object_unref(p);
	g_clear_error(&err);
	g_timeout_add(150, (GSourceFunc)vol_poll, NULL);
}

const char *tray_volume_icon_name(void) {
	if (sys.muted || sys.volume == 0) return "audio-volume-muted";
	if (sys.volume < 34) return "audio-volume-low";
	if (sys.volume < 67) return "audio-volume-medium";
	return "audio-volume-high";
}

static GDBusProxy *nm;

static void update_nm(void) {
	GVariant *st = g_dbus_proxy_get_cached_property(nm, "State");
	GVariant *ty = g_dbus_proxy_get_cached_property(nm, "PrimaryConnectionType");
	guint state = st ? g_variant_get_uint32(st) : 0;
	const char *type = ty ? g_variant_get_string(ty, NULL) : "";
	struct tray_sys old = sys;
	sys.net_ok = true;
	sys.net_connected = state >= 60;   /* connected site / global */
	sys.net_connecting = state == 40;
	sys.net_wireless = strstr(type, "wireless") != NULL;
	if (st) g_variant_unref(st);
	if (ty) g_variant_unref(ty);
	if (memcmp(&old, &sys, sizeof sys)) changed();
}

static void on_nm_props(GDBusProxy *p, GVariant *chg, const gchar *const *inv, gpointer d) {
	(void)p; (void)chg; (void)inv; (void)d;
	update_nm();
}

const char *tray_network_icon_name(void) {
	if (sys.net_connecting) return sys.net_wireless ? "network-wireless-acquiring" : "network-wired-acquiring";
	if (!sys.net_connected) return "network-offline";
	return sys.net_wireless ? "network-wireless-signal-good" : "network-wired";
}

/* ---- battery (UPower display device) ---- */

static GDBusProxy *upower;

/* the low battery balloon, in stobject.dll's words, with the time left when UPower knows it. At log on the balloons' service may not be
 * there yet: tried again for half a minute */
struct bat_note { char *title, *body; bool crit; int tries; };
static gboolean bat_note_send(gpointer u);
static void bat_note_sent(GObject *src, GAsyncResult *res, gpointer u) {
	struct bat_note *n = u; GError *e = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &e);
	if (r) g_variant_unref(r);
	bool again = e && n->tries++ < 10; if (e) g_error_free(e);
	if (again) { g_timeout_add_seconds(3, bat_note_send, n); return; }
	g_free(n->title); g_free(n->body); g_free(n);
}
static gboolean bat_note_send(gpointer u) {
	struct bat_note *n = u; GDBusConnection *c = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
	if (!c) { g_free(n->title); g_free(n->body); g_free(n); return G_SOURCE_REMOVE; }
	GVariantBuilder h; g_variant_builder_init(&h, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&h, "{sv}", "urgency", g_variant_new_byte(n->crit ? 2 : 1));
	g_variant_builder_add(&h, "{sv}", "suppress-sound", g_variant_new_boolean(TRUE));      /* the battery alarm plays already */
	g_dbus_connection_call(c, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
		g_variant_new("(susssasa{sv}i)", "Power", 0u, "dialog-warning", n->title, n->body, NULL, &h, -1), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, bat_note_sent, n);
	g_object_unref(c);
	return G_SOURCE_REMOVE;
}
static void bat_warn(bool crit) {
	gint64 left = 0;
	GVariant *t = upower ? g_dbus_proxy_get_cached_property(upower, "TimeToEmpty") : NULL;
	if (t) { if (g_variant_is_of_type(t, G_VARIANT_TYPE_INT64)) left = g_variant_get_int64(t); g_variant_unref(t); }
	if (getenv("WAYHORN_FAKE_BATTERY")) left = 1500;
	int m = (int)(left / 60); char when[64] = "";
	if (m >= 60) snprintf(when, sizeof when, " - %d hr %02d min", m / 60, m % 60); else if (m > 0) snprintf(when, sizeof when, " - %d min", m);
	struct bat_note *n = g_new0(struct bat_note, 1); n->crit = crit;
	n->title = g_strdup_printf("%s (%d%%%s remaining)", crit ? "Very low battery" : "Low battery", sys.bat_pct, when);
	n->body = g_strdup_printf("Your battery is low (%d%%). If you need to continue using your computer, either plug in your computer, or shut it down and then change the battery.", sys.bat_pct);
	bat_note_send(n);
	ui_play_sound(crit ? "Battery Critical" : "Battery Low");
}

static void update_battery(void) {
	struct tray_sys old = sys;
	GVariant *present = upower ? g_dbus_proxy_get_cached_property(upower, "IsPresent") : NULL;
	GVariant *pct = upower ? g_dbus_proxy_get_cached_property(upower, "Percentage") : NULL;
	GVariant *state = upower ? g_dbus_proxy_get_cached_property(upower, "State") : NULL;
	sys.bat_ok = present && g_variant_get_boolean(present);
	sys.bat_pct = pct ? (int)(g_variant_get_double(pct) + 0.5) : 0;
	guint st = state ? g_variant_get_uint32(state) : 0;
	sys.bat_charging = st == 1 || st == 4; /* charging / fully charged on AC */
	if (present) g_variant_unref(present);
	if (pct) g_variant_unref(pct);
	if (state) g_variant_unref(state);
	const char *fake = getenv("WAYHORN_FAKE_BATTERY"); /* "65" or "65c": for testing the indicator */
	if (fake) { sys.bat_ok = true; sys.bat_pct = atoi(fake); sys.bat_charging = strchr(fake, 'c') != NULL; }
	{ /* Vista warns once per discharge at 20 % and again at 10 % */
		static bool warned_low, warned_crit;
		if (!sys.bat_ok || sys.bat_charging || sys.bat_pct > 20) warned_low = warned_crit = false;
		else if (sys.bat_pct <= 10 && !warned_crit) { warned_crit = warned_low = true; bat_warn(true); }
		else if (!warned_low) { warned_low = true; bat_warn(false); }
	}
	if (memcmp(&old, &sys, sizeof sys)) changed();
}

static void on_upower_props(GDBusProxy *p, GVariant *chg, const gchar *const *inv, gpointer d) {
	(void)p; (void)chg; (void)inv; (void)d;
	update_battery();
}

/* Device Connect / Device Disconnect: a drive (USB stick, card reader, disc drive) coming or going */
static void on_drive_connected(GVolumeMonitor *m, GDrive *d, gpointer u) { (void)m; (void)d; (void)u; ui_play_sound("DeviceConnect"); }
static void on_drive_disconnected(GVolumeMonitor *m, GDrive *d, gpointer u) { (void)m; (void)d; (void)u; ui_play_sound("DeviceDisconnect"); }

/* AutoPlay: media that comes in is mounted (Vista mounts it), then "wayhorn-explorer --autoplay-insert" reads what is on it and
   does the user's default or shows the AutoPlay dialog. A volume counts as new for a minute after it appeared; discs without a
   mountable volume (audio CDs, blank discs) are handed over by their device once the drive says it has media. Only the primary
   taskbar runs this (tray_init), so one dialog per disc. */
static GHashTable *ap_new_vols;                                      /* GVolume -> when it appeared (monotonic seconds) */
static GHashTable *ap_drive_media;                                   /* GDrive -> it had media */
static void ap_launch(const char *arg) {
	if (!arg || !*arg) return;
	char *argv[] = { "wayhorn-explorer", "--autoplay-insert", (char *)arg, NULL };
	g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
}
static void ap_mounted(GObject *src, GAsyncResult *res, gpointer u) { (void)u; g_volume_mount_finish(G_VOLUME(src), res, NULL); }
static void on_volume_added(GVolumeMonitor *m, GVolume *v, gpointer u) {
	(void)m; (void)u;
	g_hash_table_insert(ap_new_vols, g_object_ref(v), GINT_TO_POINTER((int)(g_get_monotonic_time() / G_USEC_PER_SEC)));
	GMount *mt = g_volume_get_mount(v);
	if (mt) { g_object_unref(mt); return; }
	if (g_volume_can_mount(v) && g_volume_should_automount(v)) g_volume_mount(v, G_MOUNT_MOUNT_NONE, NULL, NULL, ap_mounted, NULL);
}
static void on_volume_removed(GVolumeMonitor *m, GVolume *v, gpointer u) { (void)m; (void)u; g_hash_table_remove(ap_new_vols, v); }
static void on_mount_added(GVolumeMonitor *m, GMount *mt, gpointer u) {
	(void)m; (void)u;
	GVolume *v = g_mount_get_volume(mt); if (!v) return;
	gpointer t; bool fresh = g_hash_table_lookup_extended(ap_new_vols, v, NULL, &t) && g_get_monotonic_time() / G_USEC_PER_SEC - GPOINTER_TO_INT(t) < 60;
	if (fresh) {
		g_hash_table_remove(ap_new_vols, v);
		GFile *root = g_mount_get_root(mt); char *path = root ? g_file_get_path(root) : NULL;
		if (path) ap_launch(path);
		else { char *dev = g_volume_get_identifier(v, G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE); ap_launch(dev); g_free(dev); }   /* cdda:// and the like */
		g_free(path); if (root) g_object_unref(root);
	}
	g_object_unref(v);
}
static gboolean ap_drive_check(gpointer data) {                     /* a disc with nothing to mount: its device */
	GDrive *d = data;
	if (g_drive_has_media(d)) {
		GList *vols = g_drive_get_volumes(d);
		if (!vols) { char *dev = g_drive_get_identifier(d, G_DRIVE_IDENTIFIER_KIND_UNIX_DEVICE); ap_launch(dev); g_free(dev); }
		g_list_free_full(vols, g_object_unref);
	}
	g_object_unref(d);
	return G_SOURCE_REMOVE;
}
static void on_drive_changed(GVolumeMonitor *m, GDrive *d, gpointer u) {
	(void)m; (void)u;
	bool had = GPOINTER_TO_INT(g_hash_table_lookup(ap_drive_media, d)) != 0, has = g_drive_has_media(d);
	g_hash_table_insert(ap_drive_media, g_object_ref(d), GINT_TO_POINTER(has ? 1 : 0));
	if (has && !had) g_timeout_add_seconds(3, ap_drive_check, g_object_ref(d));
}

void tray_init(tray_changed_cb cb, void *user) {
	changed_cb = cb;
	changed_user = user;
	if (!items) items = g_ptr_array_new();

	bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
	if (bus) start_watcher_or_client();
	else g_printerr("tray: no session bus, tray icons disabled\n");

	vol_poll(NULL);
	g_timeout_add_seconds(2, vol_poll, NULL);
	{ GVolumeMonitor *vm = g_volume_monitor_get();
	  g_signal_connect(vm, "drive-connected", G_CALLBACK(on_drive_connected), NULL);
	  g_signal_connect(vm, "drive-disconnected", G_CALLBACK(on_drive_disconnected), NULL);
	  ap_new_vols = g_hash_table_new_full(g_direct_hash, g_direct_equal, g_object_unref, NULL);
	  ap_drive_media = g_hash_table_new_full(g_direct_hash, g_direct_equal, g_object_unref, NULL);
	  GList *drives = g_volume_monitor_get_connected_drives(vm);          /* what the drives hold now is not new */
	  for (GList *l = drives; l; l = l->next) g_hash_table_insert(ap_drive_media, g_object_ref(l->data), GINT_TO_POINTER(g_drive_has_media(l->data) ? 1 : 0));
	  g_list_free_full(drives, g_object_unref);
	  g_signal_connect(vm, "volume-added", G_CALLBACK(on_volume_added), NULL);
	  g_signal_connect(vm, "volume-removed", G_CALLBACK(on_volume_removed), NULL);
	  g_signal_connect(vm, "mount-added", G_CALLBACK(on_mount_added), NULL);
	  g_signal_connect(vm, "drive-changed", G_CALLBACK(on_drive_changed), NULL); }

	upower = g_dbus_proxy_new_for_bus_sync(G_BUS_TYPE_SYSTEM, G_DBUS_PROXY_FLAGS_NONE, NULL,
		"org.freedesktop.UPower", "/org/freedesktop/UPower/devices/DisplayDevice",
		"org.freedesktop.UPower.Device", NULL, NULL);
	if (upower) g_signal_connect(upower, "g-properties-changed", G_CALLBACK(on_upower_props), NULL);
	if (upower || getenv("WAYHORN_FAKE_BATTERY")) update_battery();

	nm = g_dbus_proxy_new_for_bus_sync(G_BUS_TYPE_SYSTEM, G_DBUS_PROXY_FLAGS_NONE, NULL,
		"org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager",
		"org.freedesktop.NetworkManager", NULL, NULL);
	if (nm) {
		g_signal_connect(nm, "g-properties-changed", G_CALLBACK(on_nm_props), NULL);
		update_nm();
	}
}
