/* Progress on the program's taskbar button, with the signal many programs already send (com.canonical.Unity.LauncherEntry).
 * "wayhorn-title" is ours: only the window of that title shows it, when a program has several. */
#ifndef WAYHORN_TBPROGRESS_H
#define WAYHORN_TBPROGRESS_H
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>
/* f 0..1, or below 0 for none. Cheap to call often: it sends only when the percentage or the title changes. */
static void tb_progress(const char *app, const char *title, double f) {
	static int last = -1; static char last_t[300];
	int pc = f < 0 ? -1 : f > 1 ? 100 : (int)(f * 100);
	if (!title) title = "";
	if (pc == last && (pc < 0 || !strncmp(title, last_t, sizeof last_t - 1))) return;
	last = pc; snprintf(last_t, sizeof last_t, "%s", title);
	static GDBusConnection *bus; static bool tried;
	if (!tried) { tried = true; bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL); if (bus) g_dbus_connection_set_exit_on_close(bus, FALSE); }
	if (!bus) return;
	char uri[200]; snprintf(uri, sizeof uri, "application://%s.desktop", app);
	char *t = g_utf8_make_valid(last_t, -1); GVariantBuilder b; g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&b, "{sv}", "progress", g_variant_new_double(pc < 0 ? 0 : pc / 100.0));
	g_variant_builder_add(&b, "{sv}", "progress-visible", g_variant_new_boolean(pc >= 0));
	g_variant_builder_add(&b, "{sv}", "wayhorn-title", g_variant_new_string(t));
	g_dbus_connection_emit_signal(bus, NULL, "/org/wayhorn/Progress", "com.canonical.Unity.LauncherEntry", "Update", g_variant_new("(sa{sv})", uri, &b), NULL);
	g_free(t);
}
#endif
