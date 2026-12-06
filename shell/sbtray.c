/* The Windows Sidebar's tray icon: a StatusNotifierItem (with a dbusmenu menu) exported by the sidebar process itself,
 * so the sidebar is an application of its own that shows in the taskbar's notification area, as sidebar.exe does.
 * It lives on a thread with its own GLib main context; clicks reach the (Wayland) main loop as one byte on a pipe:
 *   'f' bring the gadgets to the front   'g' open the gadget gallery   't' close / open the sidebar
 *   'p' Properties   'h' Help */
#define _GNU_SOURCE
#include <cairo.h>
#include <gio/gio.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "sbtray.h"

#define WATCHER "org.kde.StatusNotifierWatcher"
#define MENU_PATH "/MenuBar"

static int out_fd = -1;
static volatile int sidebar_open = 1;
static GDBusConnection *bus;
static GVariant *pixmap;                     /* a(iiay), built once from the icon */

static const char *sni_xml =
	"<node><interface name='org.kde.StatusNotifierItem'>"
	"<property name='Category' type='s' access='read'/><property name='Id' type='s' access='read'/>"
	"<property name='Title' type='s' access='read'/><property name='Status' type='s' access='read'/>"
	"<property name='IconName' type='s' access='read'/><property name='IconPixmap' type='a(iiay)' access='read'/>"
	"<property name='ItemIsMenu' type='b' access='read'/><property name='Menu' type='o' access='read'/>"
	"<method name='Activate'><arg type='i' direction='in'/><arg type='i' direction='in'/></method>"
	"<method name='SecondaryActivate'><arg type='i' direction='in'/><arg type='i' direction='in'/></method>"
	"<method name='ContextMenu'><arg type='i' direction='in'/><arg type='i' direction='in'/></method>"
	"<signal name='NewIcon'/></interface></node>";
static const char *menu_xml =
	"<node><interface name='com.canonical.dbusmenu'>"
	"<method name='GetLayout'><arg type='i' direction='in'/><arg type='i' direction='in'/><arg type='as' direction='in'/>"
	"<arg type='u' direction='out'/><arg type='(ia{sv}av)' direction='out'/></method>"
	"<method name='Event'><arg type='i' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='in'/><arg type='u' direction='in'/></method>"
	"<method name='AboutToShow'><arg type='i' direction='in'/><arg type='b' direction='out'/></method>"
	"<property name='Version' type='u' access='read'/><property name='Status' type='s' access='read'/>"
	"<signal name='LayoutUpdated'><arg type='u'/><arg type='i'/></signal></interface></node>";

static void send_cmd(char c) { if (out_fd >= 0 && write(out_fd, &c, 1) < 0) { } }

static GVariant *item(int id, const char *label, bool separator) {
	GVariantBuilder props;
	g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
	if (separator) g_variant_builder_add(&props, "{sv}", "type", g_variant_new_string("separator"));
	else {
		g_variant_builder_add(&props, "{sv}", "label", g_variant_new_string(label));
		g_variant_builder_add(&props, "{sv}", "enabled", g_variant_new_boolean(TRUE));
	}
	return g_variant_new("(ia{sv}av)", id, &props, g_variant_builder_new(G_VARIANT_TYPE("av")));
}

static GVariant *layout(void) {
	GVariantBuilder kids;
	g_variant_builder_init(&kids, G_VARIANT_TYPE("av"));
	g_variant_builder_add(&kids, "v", item(1, "Bring Gadgets to Front", false));
	g_variant_builder_add(&kids, "v", item(2, "Add Gadgets...", false));
	g_variant_builder_add(&kids, "v", item(3, "", true));
	g_variant_builder_add(&kids, "v", item(5, "Properties", false));
	g_variant_builder_add(&kids, "v", item(6, "Help", false));
	g_variant_builder_add(&kids, "v", item(7, "", true));
	g_variant_builder_add(&kids, "v", item(4, sidebar_open ? "Close Sidebar" : "Open Sidebar", false));
	GVariantBuilder props;
	g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&props, "{sv}", "children-display", g_variant_new_string("submenu"));
	return g_variant_new("(ia{sv}av)", 0, &props, &kids);
}

static void menu_call(GDBusConnection *c, const gchar *sender, const gchar *path, const gchar *iface, const gchar *method,
		GVariant *params, GDBusMethodInvocation *inv, gpointer data) {
	(void)c; (void)sender; (void)path; (void)iface; (void)data;
	if (!strcmp(method, "GetLayout")) g_dbus_method_invocation_return_value(inv, g_variant_new("(u@(ia{sv}av))", 1u, layout()));
	else if (!strcmp(method, "AboutToShow")) g_dbus_method_invocation_return_value(inv, g_variant_new("(b)", TRUE));
	else if (!strcmp(method, "Event")) {
		gint id; const gchar *ev;
		g_variant_get(params, "(i&svu)", &id, &ev, NULL, NULL);
		if (!strcmp(ev, "clicked")) send_cmd(id == 1 ? 'f' : id == 2 ? 'g' : id == 4 ? 't' : id == 5 ? 'p' : id == 6 ? 'h' : 0);
		g_dbus_method_invocation_return_value(inv, NULL);
	} else g_dbus_method_invocation_return_error(inv, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD, "no such method");
}
static GVariant *menu_prop(GDBusConnection *c, const gchar *s, const gchar *p, const gchar *i, const gchar *name, GError **e, gpointer d) {
	(void)c; (void)s; (void)p; (void)i; (void)e; (void)d;
	if (!strcmp(name, "Version")) return g_variant_new_uint32(3);
	if (!strcmp(name, "Status")) return g_variant_new_string("normal");
	return NULL;
}

static void sni_call(GDBusConnection *c, const gchar *sender, const gchar *path, const gchar *iface, const gchar *method,
		GVariant *params, GDBusMethodInvocation *inv, gpointer data) {
	(void)c; (void)sender; (void)path; (void)iface; (void)params; (void)data;
	if (!strcmp(method, "Activate") || !strcmp(method, "SecondaryActivate")) send_cmd('f');
	g_dbus_method_invocation_return_value(inv, NULL);
}
static GVariant *sni_prop(GDBusConnection *c, const gchar *s, const gchar *p, const gchar *i, const gchar *name, GError **e, gpointer d) {
	(void)c; (void)s; (void)p; (void)i; (void)e; (void)d;
	if (!strcmp(name, "Category")) return g_variant_new_string("ApplicationStatus");
	if (!strcmp(name, "Id")) return g_variant_new_string("wayhorn-sidebar");
	if (!strcmp(name, "Title")) return g_variant_new_string("Wayhorn Sidebar");
	if (!strcmp(name, "Status")) return g_variant_new_string("Active");
	if (!strcmp(name, "IconName")) return g_variant_new_string("");
	if (!strcmp(name, "IconPixmap")) return g_variant_ref(pixmap);
	if (!strcmp(name, "ItemIsMenu")) return g_variant_new_boolean(FALSE);
	if (!strcmp(name, "Menu")) return g_variant_new_object_path(MENU_PATH);
	return NULL;
}

static GVariant *load_pixmap(const char *file) {
	GVariantBuilder arr;
	g_variant_builder_init(&arr, G_VARIANT_TYPE("a(iiay)"));
	cairo_surface_t *s = cairo_image_surface_create_from_png(file);
	if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) {
		int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), st = cairo_image_surface_get_stride(s);
		unsigned char *d = cairo_image_surface_get_data(s);
		guchar *buf = g_malloc((gsize)w * h * 4);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) { /* cairo's premultiplied native ARGB -> straight ARGB in network byte order */
				guint32 px = *(guint32 *)(d + y * st + x * 4);
				guint a = px >> 24, r = (px >> 16) & 255, g = (px >> 8) & 255, b = px & 255;
				if (a && a < 255) { r = r * 255 / a; g = g * 255 / a; b = b * 255 / a; if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255; }
				guchar *o = buf + ((gsize)y * w + x) * 4;
				o[0] = a; o[1] = r; o[2] = g; o[3] = b;
			}
		g_variant_builder_add(&arr, "(ii@ay)", w, h, g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, buf, (gsize)w * h * 4, 1));
		g_free(buf);
	}
	cairo_surface_destroy(s);
	return g_variant_ref_sink(g_variant_builder_end(&arr));
}

static char name_buf[96];
static void watcher_appeared(GDBusConnection *c, const gchar *name, const gchar *owner, gpointer data) {
	(void)name; (void)owner; (void)data;
	g_dbus_connection_call(c, WATCHER, "/StatusNotifierWatcher", WATCHER, "RegisterStatusNotifierItem",
		g_variant_new("(s)", name_buf), NULL, G_DBUS_CALL_FLAGS_NONE, 3000, NULL, NULL, NULL);
}

static const char *icon_file;
static void *thread_main(void *arg) {
	(void)arg;
	GMainContext *ctx = g_main_context_new();
	g_main_context_push_thread_default(ctx);
	GError *err = NULL;
	bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
	if (!bus) { g_clear_error(&err); return NULL; }          /* no session bus: no tray icon, the sidebar still works */
	pixmap = load_pixmap(icon_file);
	GDBusNodeInfo *sni = g_dbus_node_info_new_for_xml(sni_xml, NULL), *menu = g_dbus_node_info_new_for_xml(menu_xml, NULL);
	static const GDBusInterfaceVTable sni_vt = { sni_call, sni_prop, NULL, { 0 } };
	static const GDBusInterfaceVTable menu_vt = { menu_call, menu_prop, NULL, { 0 } };
	g_dbus_connection_register_object(bus, "/StatusNotifierItem", sni->interfaces[0], &sni_vt, NULL, NULL, NULL);
	g_dbus_connection_register_object(bus, MENU_PATH, menu->interfaces[0], &menu_vt, NULL, NULL, NULL);
	snprintf(name_buf, sizeof name_buf, "org.kde.StatusNotifierItem-%d-1", getpid());
	g_bus_own_name_on_connection(bus, name_buf, G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL, NULL, NULL);
	g_bus_watch_name_on_connection(bus, WATCHER, G_BUS_NAME_WATCHER_FLAGS_NONE, watcher_appeared, NULL, NULL, NULL);
	g_main_loop_run(g_main_loop_new(ctx, FALSE));
	return NULL;
}

void sbtray_start(int write_fd, const char *icon_png) {
	out_fd = write_fd;
	icon_file = icon_png;
	pthread_t t;
	if (pthread_create(&t, NULL, thread_main, NULL) == 0) pthread_detach(t);
}

void sbtray_set_open(bool open) { sidebar_open = open; }
