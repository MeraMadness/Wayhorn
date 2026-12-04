#define _GNU_SOURCE
#include <gio/gio.h>
#include <string.h>

#include "bluetooth.h"

#define MAX_DEVS 48

static GDBusConnection *bus;
static bt_changed_cb changed_cb;
static void *changed_user;
static struct bt_dev devs[MAX_DEVS];
static int n_devs;
static char adapter[128];
static bool powered, scanning;
static guint stop_scan_timer;

static void changed(void) { if (changed_cb) changed_cb(changed_user); }

static struct bt_dev *find(const char *path) {
	for (int i = 0; i < n_devs; i++) if (!strcmp(devs[i].path, path)) return &devs[i];
	return NULL;
}

/* merge an a{sv} of Device1 properties into d */
static void apply_device(struct bt_dev *d, GVariant *props) {
	GVariantIter it;
	const char *key;
	GVariant *val;
	g_variant_iter_init(&it, props);
	while (g_variant_iter_next(&it, "{&sv}", &key, &val)) {
		if (!strcmp(key, "Alias") && g_variant_is_of_type(val, G_VARIANT_TYPE_STRING))
			g_strlcpy(d->name, g_variant_get_string(val, NULL), sizeof d->name);
		else if (!strcmp(key, "Name") && !d->name[0] && g_variant_is_of_type(val, G_VARIANT_TYPE_STRING))
			g_strlcpy(d->name, g_variant_get_string(val, NULL), sizeof d->name);
		else if (!strcmp(key, "Address")) g_strlcpy(d->addr, g_variant_get_string(val, NULL), sizeof d->addr);
		else if (!strcmp(key, "Icon")) g_strlcpy(d->icon, g_variant_get_string(val, NULL), sizeof d->icon);
		else if (!strcmp(key, "Paired")) d->paired = g_variant_get_boolean(val);
		else if (!strcmp(key, "Connected")) d->connected = g_variant_get_boolean(val);
		else if (!strcmp(key, "Trusted")) d->trusted = g_variant_get_boolean(val);
		g_variant_unref(val);
	}
}

static void apply_adapter(GVariant *props) {
	GVariantIter it;
	const char *key;
	GVariant *val;
	g_variant_iter_init(&it, props);
	while (g_variant_iter_next(&it, "{&sv}", &key, &val)) {
		if (!strcmp(key, "Powered")) powered = g_variant_get_boolean(val);
		else if (!strcmp(key, "Discovering")) scanning = g_variant_get_boolean(val);
		g_variant_unref(val);
	}
}

static void add_object(const char *path, GVariant *ifaces) {
	GVariant *dp = g_variant_lookup_value(ifaces, "org.bluez.Device1", G_VARIANT_TYPE_VARDICT);
	if (dp) {
		struct bt_dev *d = find(path);
		if (!d && n_devs < MAX_DEVS) { d = &devs[n_devs++]; memset(d, 0, sizeof *d); g_strlcpy(d->path, path, sizeof d->path); }
		if (d) apply_device(d, dp);
		g_variant_unref(dp);
	}
	GVariant *ap = g_variant_lookup_value(ifaces, "org.bluez.Adapter1", G_VARIANT_TYPE_VARDICT);
	if (ap) {
		if (!adapter[0]) g_strlcpy(adapter, path, sizeof adapter);
		if (!strcmp(adapter, path)) apply_adapter(ap);
		g_variant_unref(ap);
	}
}

static void on_properties(GDBusConnection *c, const gchar *sender, const gchar *path, const gchar *iface,
		const gchar *sig, GVariant *params, gpointer user) {
	(void)c; (void)sender; (void)iface; (void)sig; (void)user;
	const char *changed_iface;
	GVariant *props;
	g_variant_get(params, "(&s@a{sv}as)", &changed_iface, &props, NULL);
	if (!strcmp(changed_iface, "org.bluez.Device1")) {
		struct bt_dev *d = find(path);
		if (!d && n_devs < MAX_DEVS) { d = &devs[n_devs++]; memset(d, 0, sizeof *d); g_strlcpy(d->path, path, sizeof d->path); }
		if (d) apply_device(d, props);
	} else if (!strcmp(changed_iface, "org.bluez.Adapter1") && adapter[0] && !strcmp(adapter, path)) apply_adapter(props);
	g_variant_unref(props);
	changed();
}

static void on_added(GDBusConnection *c, const gchar *sender, const gchar *path, const gchar *iface,
		const gchar *sig, GVariant *params, gpointer user) {
	(void)c; (void)sender; (void)path; (void)iface; (void)sig; (void)user;
	const char *obj;
	GVariant *ifaces;
	g_variant_get(params, "(&o@a{sa{sv}})", &obj, &ifaces);
	add_object(obj, ifaces);
	g_variant_unref(ifaces);
	changed();
}

static void on_removed(GDBusConnection *c, const gchar *sender, const gchar *path, const gchar *iface,
		const gchar *sig, GVariant *params, gpointer user) {
	(void)c; (void)sender; (void)path; (void)iface; (void)sig; (void)user;
	const char *obj;
	g_variant_get(params, "(&o@as)", &obj, NULL);
	for (int i = 0; i < n_devs; i++)
		if (!strcmp(devs[i].path, obj)) { devs[i] = devs[--n_devs]; break; }
	if (!strcmp(adapter, obj)) adapter[0] = 0;
	changed();
}

void bt_init(bt_changed_cb cb, void *user) {
	changed_cb = cb;
	changed_user = user;
	bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
	if (!bus) return;
	g_dbus_connection_signal_subscribe(bus, "org.bluez", "org.freedesktop.DBus.Properties", "PropertiesChanged",
		NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_properties, NULL, NULL);
	g_dbus_connection_signal_subscribe(bus, "org.bluez", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded",
		NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_added, NULL, NULL);
	g_dbus_connection_signal_subscribe(bus, "org.bluez", "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved",
		NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_removed, NULL, NULL);
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_sync(bus, "org.bluez", "/", "org.freedesktop.DBus.ObjectManager",
		"GetManagedObjects", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, &err);
	if (!r) { g_clear_error(&err); return; }        /* no BlueZ: the tray icon never appears */
	GVariant *objs = g_variant_get_child_value(r, 0);
	GVariantIter it;
	const char *path;
	GVariant *ifaces;
	g_variant_iter_init(&it, objs);
	while (g_variant_iter_next(&it, "{&o@a{sa{sv}}}", &path, &ifaces)) {
		add_object(path, ifaces);
		g_variant_unref(ifaces);
	}
	g_variant_unref(objs);
	g_variant_unref(r);
	changed();
}

bool bt_available(void) { return bus && adapter[0]; }
bool bt_powered(void) { return powered; }
bool bt_scanning(void) { return scanning; }
int bt_n_devices(void) { return n_devs; }
const struct bt_dev *bt_device(int i) { return i >= 0 && i < n_devs ? &devs[i] : NULL; }

int bt_n_connected(void) {
	int n = 0;
	for (int i = 0; i < n_devs; i++) if (devs[i].connected) n++;
	return n;
}

const struct bt_dev *bt_first_connected(void) {
	for (int i = 0; i < n_devs; i++) if (devs[i].connected) return &devs[i];
	return NULL;
}

static void call_done(GObject *src, GAsyncResult *res, gpointer user) {
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (r) g_variant_unref(r);
	if (err) { g_printerr("bluetooth: %s\n", err->message); g_error_free(err); }
	(void)user;
}

void bt_set_powered(bool on) {
	if (!bt_available()) return;
	g_dbus_connection_call(bus, "org.bluez", adapter, "org.freedesktop.DBus.Properties", "Set",
		g_variant_new("(ssv)", "org.bluez.Adapter1", "Powered", g_variant_new_boolean(on)),
		NULL, G_DBUS_CALL_FLAGS_NONE, 10000, NULL, call_done, NULL);
}

/* make a freshly connected audio device the output: WirePlumber leaves the default sink alone */
static gboolean use_as_output(gpointer addr) {
	char *a = g_strdup((char *)addr);
	for (char *c = a; *c; c++) if (*c == ':') *c = '_';
	char *cmd = g_strdup_printf("sh -c 'for s in $(pactl list short sinks | cut -f2 | grep \"^bluez_output\\.%s\"); "
		"do pactl set-default-sink \"$s\"; done'", a);
	g_spawn_command_line_async(cmd, NULL);
	g_free(cmd);
	g_free(a);
	g_free(addr);
	return G_SOURCE_REMOVE;
}

static void connect_done(GObject *src, GAsyncResult *res, gpointer addr) {
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (r) g_variant_unref(r);
	if (err) { g_printerr("bluetooth: %s\n", err->message); g_error_free(err); g_free(addr); return; }
	g_timeout_add(2500, use_as_output, addr);     /* the sink appears a moment after the link is up */
}

void bt_connect(const struct bt_dev *d) {
	if (!bus || !d) return;
	char *addr = NULL;
	if (d->addr[0] && (!strncmp(d->icon, "audio", 5))) {
		bool ok = true;
		for (const char *c = d->addr; *c; c++) if (!g_ascii_isxdigit(*c) && *c != ':') ok = false;
		if (ok) addr = g_strdup(d->addr);
	}
	g_dbus_connection_call(bus, "org.bluez", d->path, "org.bluez.Device1", "Connect", NULL, NULL,
		G_DBUS_CALL_FLAGS_NONE, 30000, NULL, addr ? connect_done : call_done, addr);
}

void bt_disconnect(const struct bt_dev *d) {
	if (!bus || !d) return;
	g_dbus_connection_call(bus, "org.bluez", d->path, "org.bluez.Device1", "Disconnect", NULL, NULL,
		G_DBUS_CALL_FLAGS_NONE, 10000, NULL, call_done, NULL);
}

void bt_pair(const struct bt_dev *d) {
	if (!d || !d->addr[0]) return;
	for (const char *c = d->addr; *c; c++)                         /* only "AA:BB:..." goes into the shell line */
		if (!g_ascii_isxdigit(*c) && *c != ':') return;
	/* bluetoothctl registers a pairing agent for the length of the command, which a bare D-Bus Pair lacks */
	char *cmd = g_strdup_printf("sh -c 'bluetoothctl --agent NoInputNoOutput pair %s && bluetoothctl trust %s && "
		"bluetoothctl connect %s'", d->addr, d->addr, d->addr);
	g_spawn_command_line_async(cmd, NULL);
	g_free(cmd);
}

static gboolean stop_scan(gpointer data) {
	(void)data;
	stop_scan_timer = 0;
	bt_scan(false);
	return G_SOURCE_REMOVE;
}

void bt_scan(bool on) {
	if (!bt_available()) return;
	if (stop_scan_timer) { g_source_remove(stop_scan_timer); stop_scan_timer = 0; }
	g_dbus_connection_call(bus, "org.bluez", adapter, "org.bluez.Adapter1", on ? "StartDiscovery" : "StopDiscovery",
		NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 10000, NULL, call_done, NULL);
	if (on) stop_scan_timer = g_timeout_add_seconds(30, stop_scan, NULL);
}
