#define _GNU_SOURCE
#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bluetooth.h"

#define MAX_DEVS 48

static GDBusConnection *bus;
static bt_changed_cb changed_cb;
static void *changed_user;
static struct bt_dev devs[MAX_DEVS];
static int n_devs;
static char adapter[128];
static bool powered, scanning, service, scan_wanted;
static char last_error[160], adapter_name[96]; static bool discoverable;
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
		else if (!strcmp(key, "Discoverable")) discoverable = g_variant_get_boolean(val);
		else if (!strcmp(key, "Alias")) g_strlcpy(adapter_name, g_variant_get_string(val, NULL), sizeof adapter_name);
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
		if (!strcmp(devs[i].path, obj)) { memmove(&devs[i], &devs[i + 1], sizeof devs[0] * (size_t)(--n_devs - i)); break; }   /* the others keep their order */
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
	service = true;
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

/* BlueZ's error in words */
static void say_error(GError *err, char *out, size_t n) {
	char *name = g_dbus_error_get_remote_error(err);
	const char *e = name ? name : "";
	const char *t =
		strstr(e, "AuthenticationTimeout") ? "The device did not answer in time." :
		strstr(e, "AuthenticationRejected") ? "The device refused the connection." :
		strstr(e, "AuthenticationCanceled") ? "The connection was cancelled, here or on the device." :
		strstr(e, "AuthenticationFailed") ? "The code was not accepted. Try again." :
		strstr(e, "ConnectionAttemptFailed") ? "The device cannot be reached. Is it on, near and ready to be found?" :
		strstr(e, "UnknownObject") || strstr(e, "UnknownMethod") || strstr(e, "DoesNotExist") ? "The device is no longer there. Search again." :
		strstr(e, "Blocked") ? "Bluetooth is blocked: check the computer's wireless switch or airplane mode." :
		strstr(e, "AccessDenied") || strstr(e, "NotAuthorized") ? "This user may not use Bluetooth (on some systems: join the group \"bluetooth\" or \"lp\")." :
		strstr(e, "NoReply") || g_error_matches(err, G_IO_ERROR, G_IO_ERROR_TIMED_OUT) ? "The device did not answer in time." : NULL;
	if (t) g_strlcpy(out, t, n);
	else { g_dbus_error_strip_remote_error(err); g_strlcpy(out, err->message, n); }
	g_free(name);
}
static bool err_is(GError *err, const char *what) { char *n = g_dbus_error_get_remote_error(err); bool y = n && strstr(n, what); g_free(n); return y; }

static void start_discovery(void);
/* switching on, and searching: a failure is kept for the window to show */
static void adapter_done(GObject *src, GAsyncResult *res, gpointer power) {
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (r) g_variant_unref(r);
	if (err && !err_is(err, "InProgress")) say_error(err, last_error, sizeof last_error);
	else if (power) { powered = true; if (scan_wanted) start_discovery(); }
	g_clear_error(&err);
	changed();
}
static void start_discovery(void) {
	scan_wanted = false;
	g_dbus_connection_call(bus, "org.bluez", adapter, "org.bluez.Adapter1", "StartDiscovery", NULL, NULL,
		G_DBUS_CALL_FLAGS_NONE, 10000, NULL, adapter_done, NULL);
}

void bt_set_powered(bool on) {
	if (!bt_available()) return;
	g_dbus_connection_call(bus, "org.bluez", adapter, "org.freedesktop.DBus.Properties", "Set",
		g_variant_new("(ssv)", "org.bluez.Adapter1", "Powered", g_variant_new_boolean(on)),
		NULL, G_DBUS_CALL_FLAGS_NONE, 10000, NULL, on ? adapter_done : call_done, GINT_TO_POINTER(1));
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

static void say_error(GError *err, char *out, size_t n);
static void connect_done(GObject *src, GAsyncResult *res, gpointer addr) {
	GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (r) g_variant_unref(r);
	if (err) { g_printerr("bluetooth: %s\n", err->message); say_error(err, last_error, sizeof last_error); g_error_free(err); g_free(addr); changed(); return; }
	if (addr) g_timeout_add(2500, use_as_output, addr);     /* the sink appears a moment after the link is up */
}

void bt_connect(const struct bt_dev *d) {
	if (!bus || !d) return;
	last_error[0] = 0;
	char *addr = NULL;
	if (d->addr[0] && (!strncmp(d->icon, "audio", 5))) {
		bool ok = true;
		for (const char *c = d->addr; *c; c++) if (!g_ascii_isxdigit(*c) && *c != ':') ok = false;
		if (ok) addr = g_strdup(d->addr);
	}
	g_dbus_connection_call(bus, "org.bluez", d->path, "org.bluez.Device1", "Connect", NULL, NULL,
		G_DBUS_CALL_FLAGS_NONE, 30000, NULL, connect_done, addr);
}

void bt_disconnect(const struct bt_dev *d) {
	if (!bus || !d) return;
	g_dbus_connection_call(bus, "org.bluez", d->path, "org.bluez.Device1", "Disconnect", NULL, NULL,
		G_DBUS_CALL_FLAGS_NONE, 10000, NULL, call_done, NULL);
}

const struct bt_dev *bt_by_path(const char *path) { return find(path); }
bool bt_named(const struct bt_dev *d) { return d->name[0] && !(strlen(d->name) == 17 && d->name[2] == '-'); }
bool bt_service(void) { return service; }
const char *bt_last_error(void) { return last_error; }

bool bt_discoverable(void) { return discoverable; }
const char *bt_adapter_name(void) { return adapter_name; }
void bt_set_discoverable(bool on) {
	if (!bt_available()) return;
	g_dbus_connection_call(bus, "org.bluez", adapter, "org.freedesktop.DBus.Properties", "Set",
		g_variant_new("(ssv)", "org.bluez.Adapter1", "Discoverable", g_variant_new_boolean(on)),
		NULL, G_DBUS_CALL_FLAGS_NONE, 10000, NULL, adapter_done, NULL);
}

void bt_remove(const struct bt_dev *d) {
	if (!bt_available() || !d) return;
	g_dbus_connection_call(bus, "org.bluez", adapter, "org.bluez.Adapter1", "RemoveDevice", g_variant_new("(o)", d->path), NULL,
		G_DBUS_CALL_FLAGS_NONE, 10000, NULL, call_done, NULL);
}

/* ---- pairing. BlueZ turns to an "agent" when a device wants a code or a yes; a program without one can only add the devices that want
   nothing. Ours is registered for as long as a pairing lasts. ---- */
#define AGENT "/org/wayhorn/bluetooth/agent"
static const char agent_xml[] =
	"<node><interface name='org.bluez.Agent1'>"
	"<method name='Release'/><method name='Cancel'/>"
	"<method name='RequestPinCode'><arg type='o' direction='in'/><arg type='s' direction='out'/></method>"
	"<method name='DisplayPinCode'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
	"<method name='RequestPasskey'><arg type='o' direction='in'/><arg type='u' direction='out'/></method>"
	"<method name='DisplayPasskey'><arg type='o' direction='in'/><arg type='u' direction='in'/><arg type='q' direction='in'/></method>"
	"<method name='RequestConfirmation'><arg type='o' direction='in'/><arg type='u' direction='in'/></method>"
	"<method name='RequestAuthorization'><arg type='o' direction='in'/></method>"
	"<method name='AuthorizeService'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
	"</interface></node>";
static struct bt_pairing P;
static GDBusMethodInvocation *asked;             /* BlueZ waits for this answer */
static GCancellable *pair_cancel;
static guint agent_id, agent_gone;
static bool agent_on;

const struct bt_pairing *bt_pairing(void) { return &P; }

static void drop_question(void) {
	if (asked) g_dbus_method_invocation_return_dbus_error(asked, "org.bluez.Error.Canceled", "cancelled");
	asked = NULL; P.ask = BT_ASK_NONE; P.code[0] = 0;
}

static void agent_call(GDBusConnection *c, const gchar *sender, const gchar *path, const gchar *iface, const gchar *method,
		GVariant *args, GDBusMethodInvocation *inv, gpointer user) {
	(void)c; (void)sender; (void)path; (void)iface; (void)user;
	guint32 key = 0; guint16 entered = 0; const char *dev = "", *txt = "";
	if (!strcmp(method, "Release") || !strcmp(method, "Cancel")) {      /* the device gave up, or the pairing ended */
		if (asked) { g_dbus_method_invocation_return_dbus_error(asked, "org.bluez.Error.Canceled", "cancelled"); asked = NULL; }
		P.ask = BT_ASK_NONE; g_dbus_method_invocation_return_value(inv, NULL); changed(); return;
	}
	if (g_variant_n_children(args)) g_variant_get_child(args, 0, "&o", &dev);
	if ((P.state != BT_PAIR_PAIRING && P.state != BT_PAIR_CONNECTING) || strcmp(dev, P.path)) {        /* not the one being added */
		g_dbus_method_invocation_return_dbus_error(inv, "org.bluez.Error.Rejected", "not expected"); return;
	}
	if (!strcmp(method, "AuthorizeService")) { g_dbus_method_invocation_return_value(inv, NULL); return; }     /* the user chose this device */
	drop_question();
	if (!strcmp(method, "DisplayPinCode")) {
		g_variant_get_child(args, 1, "&s", &txt); g_strlcpy(P.code, txt, sizeof P.code); P.entered = 0; P.ask = BT_ASK_SHOW;
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "DisplayPasskey")) {
		g_variant_get(args, "(&ouq)", &dev, &key, &entered); snprintf(P.code, sizeof P.code, "%06u", key); P.entered = entered; P.ask = BT_ASK_SHOW;
		g_dbus_method_invocation_return_value(inv, NULL);
	} else {
		asked = inv;
		if (!strcmp(method, "RequestConfirmation")) { g_variant_get(args, "(&ou)", &dev, &key); snprintf(P.code, sizeof P.code, "%06u", key); P.ask = BT_ASK_CONFIRM; }
		else P.ask = !strcmp(method, "RequestPinCode") ? BT_ASK_PIN : !strcmp(method, "RequestPasskey") ? BT_ASK_PASSKEY : BT_ASK_ALLOW;
	}
	changed();
}

void bt_pair_answer(bool ok, const char *text) {
	if (!asked) return;
	if (!ok) g_dbus_method_invocation_return_dbus_error(asked, "org.bluez.Error.Rejected", "refused");
	else if (P.ask == BT_ASK_PIN) g_dbus_method_invocation_return_value(asked, g_variant_new("(s)", text ? text : ""));
	else if (P.ask == BT_ASK_PASSKEY) g_dbus_method_invocation_return_value(asked, g_variant_new("(u)", (guint32)strtoul(text ? text : "0", NULL, 10)));
	else g_dbus_method_invocation_return_value(asked, NULL);
	asked = NULL; P.ask = BT_ASK_NONE;
	changed();
}

/* a little later: a keyboard or headset asks to use its services just after it connected */
static gboolean agent_leave(gpointer u) {
	(void)u; agent_gone = 0;
	if (agent_on) g_dbus_connection_call(bus, "org.bluez", "/org/bluez", "org.bluez.AgentManager1", "UnregisterAgent", g_variant_new("(o)", AGENT), NULL,
		G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
	agent_on = false;
	return G_SOURCE_REMOVE;
}

static void pair_end(enum bt_pair_state st, GError *err) {
	drop_question();
	P.state = st;
	if (err) say_error(err, P.error, sizeof P.error);
	if (!agent_gone) agent_gone = g_timeout_add_seconds(5, agent_leave, NULL);
	changed();
}

static void pair_connected(GObject *src, GAsyncResult *res, gpointer u) {
	(void)u; GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (r) g_variant_unref(r);
	if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { g_error_free(err); return; }
	P.connected = !err || err_is(err, "AlreadyConnected");               /* paired all the same: a phone often has nothing to connect to */
	const struct bt_dev *d = find(P.path);
	if (P.connected && d && !strncmp(d->icon, "audio", 5) && d->addr[0]) g_timeout_add(2500, use_as_output, g_strdup(d->addr));
	g_clear_error(&err);
	pair_end(BT_PAIR_DONE, NULL);
}

static void pair_done(GObject *src, GAsyncResult *res, gpointer u) {
	(void)u; GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (r) g_variant_unref(r);
	if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { g_error_free(err); return; }
	if (err && !err_is(err, "AlreadyExists")) { pair_end(BT_PAIR_FAILED, err); g_error_free(err); return; }
	g_clear_error(&err);
	drop_question();
	/* trusted: it may come back by itself from now on */
	g_dbus_connection_call(bus, "org.bluez", P.path, "org.freedesktop.DBus.Properties", "Set",
		g_variant_new("(ssv)", "org.bluez.Device1", "Trusted", g_variant_new_boolean(TRUE)), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, call_done, NULL);
	P.state = BT_PAIR_CONNECTING;
	g_dbus_connection_call(bus, "org.bluez", P.path, "org.bluez.Device1", "Connect", NULL, NULL,
		G_DBUS_CALL_FLAGS_NONE, 30000, pair_cancel, pair_connected, NULL);
	changed();
}

static void agent_ready(GObject *src, GAsyncResult *res, gpointer u) {
	(void)u; GError *err = NULL;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
	if (r) g_variant_unref(r);
	if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { g_error_free(err); return; }
	if (err && !err_is(err, "AlreadyExists")) { pair_end(BT_PAIR_FAILED, err); g_error_free(err); return; }
	g_clear_error(&err);
	agent_on = true;
	g_dbus_connection_call(bus, "org.bluez", P.path, "org.bluez.Device1", "Pair", NULL, NULL,
		G_DBUS_CALL_FLAGS_NONE, 90000, pair_cancel, pair_done, NULL);       /* people need time to find and type a code */
}

void bt_pair_start(const struct bt_dev *d) {
	if (!bus || !d || P.state == BT_PAIR_PAIRING || P.state == BT_PAIR_CONNECTING) return;
	if (agent_gone) { g_source_remove(agent_gone); agent_gone = 0; }
	memset(&P, 0, sizeof P);
	g_strlcpy(P.path, d->path, sizeof P.path);
	P.state = BT_PAIR_PAIRING;
	g_clear_object(&pair_cancel); pair_cancel = g_cancellable_new();
	if (!agent_id) {
		static const GDBusInterfaceVTable vt = { .method_call = agent_call };
		GDBusNodeInfo *ni = g_dbus_node_info_new_for_xml(agent_xml, NULL);
		agent_id = g_dbus_connection_register_object(bus, AGENT, ni->interfaces[0], &vt, NULL, NULL, NULL);
		g_dbus_node_info_unref(ni);
	}
	/* a Pair from this program is answered by this program's agent, whatever the default one is (blueman's, bluetoothctl's) */
	g_dbus_connection_call(bus, "org.bluez", "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent",
		g_variant_new("(os)", AGENT, "KeyboardDisplay"), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, pair_cancel, agent_ready, NULL);
	changed();
}

void bt_pair_cancel(void) {
	if (P.state != BT_PAIR_PAIRING && P.state != BT_PAIR_CONNECTING) { P.state = BT_PAIR_IDLE; return; }
	bool pairing = P.state == BT_PAIR_PAIRING;
	if (pair_cancel) g_cancellable_cancel(pair_cancel);
	pair_end(BT_PAIR_IDLE, NULL);
	if (pairing) g_dbus_connection_call(bus, "org.bluez", P.path, "org.bluez.Device1", "CancelPairing", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
	g_dbus_connection_flush_sync(bus, NULL, NULL);          /* the window may be closing */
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
	scan_wanted = false;
	if (!on) { g_dbus_connection_call(bus, "org.bluez", adapter, "org.bluez.Adapter1", "StopDiscovery", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 10000, NULL, NULL, NULL); return; }
	last_error[0] = 0;
	if (powered) start_discovery();
	else { scan_wanted = true; bt_set_powered(true); }      /* searching with Bluetooth off: switch it on first */
	stop_scan_timer = g_timeout_add_seconds(30, stop_scan, NULL);
}
