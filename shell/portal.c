/* wayhorn-portal: the file chooser backend of xdg-desktop-portal (org.freedesktop.impl.portal.FileChooser).
 * Programs that ask for an Open / Save dialog (Firefox, GIMP, Telegram, GTK and Qt apps...) get wayhorn-explorer in chooser
 * mode: the same window as the file manager, with the Vista "File name" bar at the bottom. */
#include <gio/gio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static const char *introspection =
	"<node>"
	" <interface name='org.freedesktop.impl.portal.FileChooser'>"
	"  <method name='OpenFile'><arg type='o' name='handle' direction='in'/><arg type='s' name='app_id' direction='in'/><arg type='s' name='parent_window' direction='in'/><arg type='s' name='title' direction='in'/><arg type='a{sv}' name='options' direction='in'/><arg type='u' name='response' direction='out'/><arg type='a{sv}' name='results' direction='out'/></method>"
	"  <method name='SaveFile'><arg type='o' name='handle' direction='in'/><arg type='s' name='app_id' direction='in'/><arg type='s' name='parent_window' direction='in'/><arg type='s' name='title' direction='in'/><arg type='a{sv}' name='options' direction='in'/><arg type='u' name='response' direction='out'/><arg type='a{sv}' name='results' direction='out'/></method>"
	"  <method name='SaveFiles'><arg type='o' name='handle' direction='in'/><arg type='s' name='app_id' direction='in'/><arg type='s' name='parent_window' direction='in'/><arg type='s' name='title' direction='in'/><arg type='a{sv}' name='options' direction='in'/><arg type='u' name='response' direction='out'/><arg type='a{sv}' name='results' direction='out'/></method>"
	" </interface>"
	"</node>";

struct req { GDBusMethodInvocation *inv; GSubprocess *proc; bool save_files; char *folder; GPtrArray *names; };

/* a byte array from the portal ("ay" with a trailing NUL) as a string */
static char *bytes_to_str(GVariant *v) {
	if (!v) return NULL;
	gsize n; const guchar *d = g_variant_get_fixed_array(v, &n, 1);
	return n ? g_strndup((const char *)d, n) : NULL;
}

static void proc_done(GObject *src, GAsyncResult *res, gpointer data) {
	struct req *rq = data;
	char *out = NULL;
	g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, NULL, NULL);
	bool ok = g_subprocess_get_if_exited(rq->proc) && g_subprocess_get_exit_status(rq->proc) == 0;
	GVariantBuilder uris, results;
	g_variant_builder_init(&uris, G_VARIANT_TYPE("as"));
	g_variant_builder_init(&results, G_VARIANT_TYPE("a{sv}"));
	if (ok && out) {
		char **lines = g_strsplit(out, "\n", -1);
		for (char **l = lines; *l; l++) {
			if (!**l) continue;
			if (rq->save_files) { if (!rq->folder) rq->folder = g_filename_from_uri(*l, NULL, NULL); }     /* SaveFiles: the folder picked */
			else g_variant_builder_add(&uris, "s", *l);
		}
		g_strfreev(lines);
	}
	if (rq->save_files && ok && rq->folder && rq->names) {
		for (guint i = 0; i < rq->names->len; i++) {              /* each requested name, inside the folder */
			char *full = g_build_filename(rq->folder, g_ptr_array_index(rq->names, i), NULL);
			char *u = g_filename_to_uri(full, NULL, NULL);
			if (u) g_variant_builder_add(&uris, "s", u);
			g_free(u); g_free(full);
		}
	}
	g_variant_builder_add(&results, "{sv}", "uris", g_variant_builder_end(&uris));
	g_dbus_method_invocation_return_value(rq->inv, g_variant_new("(u@a{sv})", ok ? 0 : 1, g_variant_builder_end(&results)));
	g_free(out); g_free(rq->folder); if (rq->names) g_ptr_array_free(rq->names, TRUE); g_object_unref(rq->proc); g_free(rq);
}

static void method_call(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *method, GVariant *params, GDBusMethodInvocation *inv, gpointer user) {
	(void)c; (void)sender; (void)path; (void)iface; (void)user;
	const char *handle, *app_id, *parent, *title; GVariant *opts;
	g_variant_get(params, "(&o&s&s&s@a{sv})", &handle, &app_id, &parent, &title, &opts);
	bool save = !strcmp(method, "SaveFile"), save_files = !strcmp(method, "SaveFiles");
	bool dir = false, multiple = false;
	g_variant_lookup(opts, "directory", "b", &dir);
	g_variant_lookup(opts, "multiple", "b", &multiple);
	GPtrArray *argv = g_ptr_array_new_with_free_func(g_free);
	const char *self = g_getenv("WAYHORN_EXPLORER_BIN");
	g_ptr_array_add(argv, g_strdup(self ? self : "wayhorn-explorer"));
	g_ptr_array_add(argv, g_strdup(save || save_files ? "--save" : dir ? "--folder" : "--open"));
	if (save_files) { g_ptr_array_set_size(argv, 1); g_ptr_array_add(argv, g_strdup("--folder")); }
	if (multiple && !save && !save_files) g_ptr_array_add(argv, g_strdup("--multiple"));
	if (title && *title) { g_ptr_array_add(argv, g_strdup("--title")); g_ptr_array_add(argv, g_strdup(title)); }
	const char *name = NULL;
	if (save && g_variant_lookup(opts, "current_name", "&s", &name) && *name) { g_ptr_array_add(argv, g_strdup("--name")); g_ptr_array_add(argv, g_strdup(name)); }
	/* the filters: [(label, [(0, glob) | (1, mime)])]; the first one with globs is the one shown */
	GVariant *filters = g_variant_lookup_value(opts, "filters", G_VARIANT_TYPE("a(sa(us))"));
	GVariant *cur = g_variant_lookup_value(opts, "current_filter", G_VARIANT_TYPE("(sa(us))"));
	GVariant *use = cur ? cur : (filters && g_variant_n_children(filters) ? g_variant_get_child_value(filters, 0) : NULL);
	if (use) {
		const char *label; GVariant *rules; g_variant_get(use, "(&s@a(us))", &label, &rules);
		GString *globs = g_string_new(NULL); gsize n = g_variant_n_children(rules); bool all = false;
		for (gsize i = 0; i < n; i++) {
			guint kind; const char *pat; g_variant_get_child(rules, i, "(u&s)", &kind, &pat);
			if (kind == 0) g_string_append_printf(globs, "%s%s", globs->len ? ";" : "", pat);
			else {                                                    /* a MIME type: the extensions the system knows for it */
				char **gl = NULL; (void)gl;
				if (!strcmp(pat, "image/*")) g_string_append(globs, globs->len ? ";*.png;*.jpg;*.jpeg;*.gif;*.bmp;*.webp;*.tif;*.tiff;*.svg" : "*.png;*.jpg;*.jpeg;*.gif;*.bmp;*.webp;*.tif;*.tiff;*.svg");
				else if (!strcmp(pat, "audio/*")) g_string_append(globs, globs->len ? ";*.mp3;*.ogg;*.flac;*.wav;*.m4a;*.opus" : "*.mp3;*.ogg;*.flac;*.wav;*.m4a;*.opus");
				else if (!strcmp(pat, "video/*")) g_string_append(globs, globs->len ? ";*.mp4;*.mkv;*.webm;*.avi;*.mov" : "*.mp4;*.mkv;*.webm;*.avi;*.mov");
				else if (!strcmp(pat, "text/plain")) g_string_append(globs, globs->len ? ";*.txt" : "*.txt");
				else all = true;                                          /* an unknown type: show everything rather than hide files */
			}
		}
		if (globs->len && !all) { g_ptr_array_add(argv, g_strdup("--filter")); g_ptr_array_add(argv, g_strdup(globs->str)); g_ptr_array_add(argv, g_strdup("--filter-label")); g_ptr_array_add(argv, g_strdup(label)); }
		g_string_free(globs, TRUE); g_variant_unref(rules);
	}
	if (!cur && use) g_variant_unref(use);
	if (cur) g_variant_unref(cur);
	if (filters) g_variant_unref(filters);
	GVariant *cf = g_variant_lookup_value(opts, "current_folder", G_VARIANT_TYPE("ay"));
	char *folder = bytes_to_str(cf); if (cf) g_variant_unref(cf);
	if (folder && g_file_test(folder, G_FILE_TEST_IS_DIR)) g_ptr_array_add(argv, folder); else g_free(folder);
	g_ptr_array_add(argv, NULL);

	GError *err = NULL;
	GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE);
	GSubprocess *p = g_subprocess_launcher_spawnv(l, (const char *const *)argv->pdata, &err);
	g_object_unref(l); g_ptr_array_free(argv, TRUE);
	if (!p) { g_dbus_method_invocation_return_value(inv, g_variant_new("(u@a{sv})", 2, g_variant_new("a{sv}", NULL))); g_clear_error(&err); return; }
	struct req *rq = g_new0(struct req, 1);
	rq->inv = inv; rq->proc = p; rq->save_files = save_files;
	if (save_files) {
		GVariant *fl = g_variant_lookup_value(opts, "files", G_VARIANT_TYPE("aay"));
		rq->names = g_ptr_array_new_with_free_func(g_free);
		for (gsize i = 0; fl && i < g_variant_n_children(fl); i++) { GVariant *ch = g_variant_get_child_value(fl, i); char *nm = bytes_to_str(ch); if (nm) g_ptr_array_add(rq->names, nm); g_variant_unref(ch); }
		if (fl) g_variant_unref(fl);
	}
	g_subprocess_communicate_utf8_async(p, NULL, NULL, proc_done, rq);
}

static const GDBusInterfaceVTable vtable = { method_call, NULL, NULL, { 0 } };

/* org.freedesktop.FileManager1: "Show in folder" from Firefox, Telegram, Steam... opens the folder (and selects the item) in wayhorn-explorer */
static const char *fm_xml =
	"<node><interface name='org.freedesktop.FileManager1'>"
	" <method name='ShowFolders'><arg type='as' name='URIs' direction='in'/><arg type='s' name='StartupId' direction='in'/></method>"
	" <method name='ShowItems'><arg type='as' name='URIs' direction='in'/><arg type='s' name='StartupId' direction='in'/></method>"
	" <method name='ShowItemProperties'><arg type='as' name='URIs' direction='in'/><arg type='s' name='StartupId' direction='in'/></method>"
	"</interface></node>";
static void fm_call(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *method, GVariant *params, GDBusMethodInvocation *inv, gpointer user) {
	(void)c; (void)sender; (void)path; (void)iface; (void)user;
	GVariant *uris = g_variant_get_child_value(params, 0);
	gsize n = g_variant_n_children(uris);
	bool props = !strcmp(method, "ShowItemProperties"), items = !strcmp(method, "ShowItems") || props;
	const char *self = g_getenv("WAYHORN_EXPLORER_BIN");
	for (gsize i = 0; i < n; i++) {
		const char *u; g_variant_get_child(uris, i, "&s", &u);
		char *f = g_filename_from_uri(u, NULL, NULL); if (!f) continue;
		GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
		g_ptr_array_add(a, g_strdup(self ? self : "wayhorn-explorer"));
		if (props) { g_ptr_array_add(a, g_strdup("--props")); g_ptr_array_add(a, g_strdup(f)); }
		else if (items && !g_file_test(f, G_FILE_TEST_IS_DIR)) { char *d = g_path_get_dirname(f); g_ptr_array_add(a, d); }
		else g_ptr_array_add(a, g_strdup(f));
		g_ptr_array_add(a, NULL);
		GError *err = NULL; GSubprocess *p = g_subprocess_newv((const char *const *)a->pdata, G_SUBPROCESS_FLAGS_NONE, &err);
		if (p) g_object_unref(p);
		g_clear_error(&err); g_ptr_array_free(a, TRUE); g_free(f);
		if (items && !props) break;                                  /* one window for the folder holding the items */
	}
	g_variant_unref(uris);
	g_dbus_method_invocation_return_value(inv, NULL);
}
static const GDBusInterfaceVTable fm_vtable = { fm_call, NULL, NULL, { 0 } };
static void fm_bus_acquired(GDBusConnection *c, const char *name, gpointer user) {
	(void)name; (void)user;
	GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(fm_xml, NULL);
	g_dbus_connection_register_object(c, "/org/freedesktop/FileManager1", info->interfaces[0], &fm_vtable, NULL, NULL, NULL);
	g_dbus_node_info_unref(info);
}

static void bus_acquired(GDBusConnection *c, const char *name, gpointer user) {
	(void)name; (void)user;
	GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(introspection, NULL);
	g_dbus_connection_register_object(c, "/org/freedesktop/portal/desktop", info->interfaces[0], &vtable, NULL, NULL, NULL);
	g_dbus_node_info_unref(info);
}
static void name_lost(GDBusConnection *c, const char *name, gpointer user) { (void)c; (void)name; (void)user; exit(0); }

int main(void) {
	GMainLoop *loop = g_main_loop_new(NULL, FALSE);
	g_bus_own_name(G_BUS_TYPE_SESSION, "org.freedesktop.FileManager1", G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT | G_BUS_NAME_OWNER_FLAGS_REPLACE, fm_bus_acquired, NULL, NULL, NULL, NULL);
	g_bus_own_name(G_BUS_TYPE_SESSION, "org.freedesktop.impl.portal.desktop.wayhorn", G_BUS_NAME_OWNER_FLAGS_REPLACE, bus_acquired, NULL, name_lost, NULL, NULL);
	g_main_loop_run(loop);
	return 0;
}
