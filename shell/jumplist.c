/* The taskbar's jump lists. Recent files come from the desktop's recently-used.xbel: a file belongs to the program that
 * registered it, or to the one that opens its type by default. Pins are in ~/.config/wayhorn/jumplists. */
#define _GNU_SOURCE
#include <gio/gdesktopappinfo.h>
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

#include "jumplist.h"

#define MAX_RECENT 8
#define MAX_PINS   10
#define LABEL_MAX  44                              /* characters */

static GHashTable *ids;                            /* app_id -> desktop id, "" when there is none */
static void apps_changed(GAppInfoMonitor *m, gpointer d) { (void)m; (void)d; if (ids) g_hash_table_remove_all(ids); }

static GDesktopAppInfo *app_of(const char *id) {
	char *f = g_strconcat(id, ".desktop", NULL); GDesktopAppInfo *a = g_desktop_app_info_new(f); g_free(f);
	return a;
}
static char *strip(const char *file) { char *s = g_strdup(file ? file : ""); if (g_str_has_suffix(s, ".desktop")) s[strlen(s) - 8] = 0; return s; }

const char *jl_id(const char *app_id) {
	if (!app_id || !*app_id || strchr(app_id, '/')) return NULL;
	if (!ids) {
		ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
		g_signal_connect(g_app_info_monitor_get(), "changed", G_CALLBACK(apps_changed), NULL);
	}
	const char *hit = g_hash_table_lookup(ids, app_id);
	if (hit) return *hit ? hit : NULL;
	char *found = NULL, *low = g_ascii_strdown(app_id, -1); const char *tryid[2] = { app_id, low };
	for (int i = 0; i < 2 && !found; i++) { GDesktopAppInfo *a = app_of(tryid[i]); if (a) { found = g_strdup(tryid[i]); g_object_unref(a); } }
	if (!found) {                                  /* StartupWMClass names the windows of programs whose file is called otherwise */
		GList *all = g_app_info_get_all();
		for (GList *l = all; l && !found; l = l->next) {
			const char *wc = g_desktop_app_info_get_startup_wm_class(l->data);
			if (wc && !g_ascii_strcasecmp(wc, app_id)) found = strip(g_app_info_get_id(l->data));
		}
		g_list_free_full(all, g_object_unref);
	}
	g_free(low);
	if (!found) found = g_strdup("");
	g_hash_table_insert(ids, g_strdup(app_id), found);
	return *found ? found : NULL;
}

char *jl_name(const char *id) {
	GDesktopAppInfo *a = app_of(id); if (!a) return g_strdup(id);
	char *n = g_strdup(g_app_info_get_display_name(G_APP_INFO(a))); g_object_unref(a); return n;
}
char *jl_icon(const char *id) {
	GDesktopAppInfo *a = app_of(id); if (!a) return NULL;
	char *n = g_desktop_app_info_get_string(a, "Icon"); g_object_unref(a); return n;
}

/* ---------- pins ---------- */

static char *pins_path(void) { return g_build_filename(g_get_home_dir(), ".config", "wayhorn", "jumplists", NULL); }
static GKeyFile *pins_load(void) {
	GKeyFile *k = g_key_file_new(); char *p = pins_path();
	g_key_file_load_from_file(k, p, G_KEY_FILE_KEEP_COMMENTS, NULL); g_free(p);
	return k;
}
void jl_pin(const char *id, const char *uri, bool on) {
	GKeyFile *k = pins_load(); gsize n = 0; char **old = g_key_file_get_string_list(k, id, "pinned", &n, NULL);
	GPtrArray *v = g_ptr_array_new();
	for (gsize i = 0; i < n; i++) if (strcmp(old[i], uri)) g_ptr_array_add(v, old[i]);
	if (on && v->len < MAX_PINS) g_ptr_array_add(v, (char *)uri);
	if (v->len) g_key_file_set_string_list(k, id, "pinned", (const char *const *)v->pdata, v->len);
	else g_key_file_remove_group(k, id, NULL);
	char *p = pins_path(), *d = g_path_get_dirname(p); g_mkdir_with_parents(d, 0755);
	GError *e = NULL; if (!g_key_file_save_to_file(k, p, &e)) { fprintf(stderr, "taskbar: %s: %s\n", p, e->message); g_error_free(e); }
	g_free(d); g_free(p); g_ptr_array_free(v, TRUE); g_strfreev(old); g_key_file_free(k);
}

/* ---------- the list ---------- */

static void item_free(gpointer d) { struct jl_item *i = d; g_free(i->label); g_free(i->uri); g_free(i->action); g_free(i->icon); g_free(i); }
static bool has_uri(GPtrArray *v, const char *uri) {
	for (guint i = 0; i < v->len; i++) { struct jl_item *it = g_ptr_array_index(v, i); if (it->uri && !strcmp(it->uri, uri)) return true; }
	return false;
}
static char *type_icon(const char *mime) {
	if (!mime) return NULL;
	GIcon *ic = g_content_type_get_icon(mime); char *r = NULL;
	if (G_IS_THEMED_ICON(ic)) { const char *const *n = g_themed_icon_get_names(G_THEMED_ICON(ic)); if (n && n[0]) r = g_strdup(n[0]); }
	g_object_unref(ic); return r;
}
static char *short_label(const char *s) {          /* a long name keeps its beginning and its extension */
	char *u = g_utf8_make_valid(s, -1); glong n = g_utf8_strlen(u, -1);
	if (n <= LABEL_MAX) return u;
	char *a = g_utf8_substring(u, 0, LABEL_MAX - 12), *b = g_utf8_substring(u, n - 10, n), *r = g_strconcat(a, "\xe2\x80\xa6", b, NULL);
	g_free(a); g_free(b); g_free(u); return r;
}
static void add_file(GPtrArray *v, int kind, const char *uri, const char *mime) {
	char *path = g_filename_from_uri(uri, NULL, NULL); if (!path) return;
	if (!has_uri(v, uri) && g_file_test(path, G_FILE_TEST_EXISTS)) {
		struct jl_item *it = g_new0(struct jl_item, 1); char *base = g_path_get_basename(path), *guess = NULL;
		if (!mime) mime = guess = g_file_test(path, G_FILE_TEST_IS_DIR) ? g_strdup("inode/directory") : g_content_type_guess(path, NULL, 0, NULL);
		it->kind = kind; it->uri = g_strdup(uri); it->label = short_label(base); it->icon = type_icon(mime);
		g_ptr_array_add(v, it); g_free(base); g_free(guess);
	}
	g_free(path);
}

static bool store_files(void) {                    /* Taskbar and Start Menu Properties: "Store and display a list of recently opened files" */
	char *p = g_build_filename(g_get_home_dir(), ".config", "wayhorn", "startmenu", NULL), *s = NULL; bool on = true;
	if (g_file_get_contents(p, &s, NULL, NULL)) on = strncmp(s, "store_files=0", 13) && !strstr(s, "\nstore_files=0");
	g_free(s); g_free(p); return on;
}

/* the program a bookmark's own list names: by its command, or by its name */
static bool registered(GBookmarkFile *b, const char *uri, const char *id, GAppInfo *app) {
	gsize n = 0; char **names = g_bookmark_file_get_applications(b, uri, &n, NULL); bool yes = false;
	const char *ex = g_app_info_get_executable(app); char *exb = ex ? g_path_get_basename(ex) : NULL;
	for (gsize i = 0; i < n && !yes; i++) {
		if (!g_ascii_strcasecmp(names[i], id)) { yes = true; break; }
		char *cmd = NULL;
		if (exb && g_bookmark_file_get_application_info(b, uri, names[i], &cmd, NULL, NULL, NULL) && cmd) {
			char **w = g_strsplit_set(g_strstrip(cmd), " '\"", -1);
			for (int j = 0; w[j]; j++) if (*w[j]) { char *cb = g_path_get_basename(w[j]); yes = !strcmp(cb, exb); g_free(cb); break; }
			g_strfreev(w);
		}
		g_free(cmd);
	}
	g_free(exb); g_strfreev(names); return yes;
}
struct cand { char *uri, *mime; gint64 when; };
static int newer(const void *a, const void *b) { gint64 x = ((const struct cand *)a)->when, y = ((const struct cand *)b)->when; return x < y ? 1 : x > y ? -1 : 0; }

static void add_recent(GPtrArray *v, const char *id, GAppInfo *app) {
	if (!store_files()) return;
	char *p = g_build_filename(g_get_user_data_dir(), "recently-used.xbel", NULL); GBookmarkFile *b = g_bookmark_file_new();
	if (!g_bookmark_file_load_from_file(b, p, NULL)) { g_bookmark_file_free(b); g_free(p); return; }
	GHashTable *def = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);   /* type -> does this program open it by default */
	GArray *c = g_array_new(FALSE, FALSE, sizeof(struct cand)); gsize n = 0; char **uris = g_bookmark_file_get_uris(b, &n);
	for (gsize i = 0; i < n; i++) {
		if (strncmp(uris[i], "file://", 7) || g_bookmark_file_get_is_private(b, uris[i], NULL)) continue;
		char *mime = g_bookmark_file_get_mime_type(b, uris[i], NULL); bool mine = registered(b, uris[i], id, app);
		if (!mine && mime) {
			gpointer known;
			if (!g_hash_table_lookup_extended(def, mime, NULL, &known)) {
				GAppInfo *d = g_app_info_get_default_for_type(mime, FALSE); char *di = d ? strip(g_app_info_get_id(d)) : NULL;
				known = GINT_TO_POINTER(di && !strcmp(di, id)); g_hash_table_insert(def, g_strdup(mime), known); g_free(di); if (d) g_object_unref(d);
			}
			mine = GPOINTER_TO_INT(known);
		}
		if (mine) { GDateTime *t = g_bookmark_file_get_modified_date_time(b, uris[i], NULL);
			struct cand k = { uris[i], mime, t ? g_date_time_to_unix(t) : 0 }; g_array_append_val(c, k); } else g_free(mime);
	}
	if (c->len) qsort(c->data, c->len, sizeof(struct cand), newer);
	guint before = v->len;
	for (guint i = 0; i < c->len; i++) { struct cand *k = &g_array_index(c, struct cand, i); if (v->len - before < MAX_RECENT) add_file(v, JL_RECENT, k->uri, k->mime); g_free(k->mime); }
	g_array_free(c, TRUE); g_strfreev(uris); g_hash_table_destroy(def); g_bookmark_file_free(b); g_free(p);
}

GPtrArray *jl_items(const char *id) {
	GPtrArray *v = g_ptr_array_new_with_free_func(item_free);
	GDesktopAppInfo *a = app_of(id); if (!a) return v;
	GKeyFile *k = pins_load(); gsize n = 0; char **pins = g_key_file_get_string_list(k, id, "pinned", &n, NULL);
	for (gsize i = 0; i < n; i++) add_file(v, JL_PINNED, pins[i], NULL);
	g_strfreev(pins); g_key_file_free(k);
	if (!strcmp(id, "wayhorn-explorer")) {         /* Explorer opens folders: the user's own */
		static const GUserDirectory d[] = { G_USER_DIRECTORY_DOCUMENTS, G_USER_DIRECTORY_DOWNLOAD, G_USER_DIRECTORY_PICTURES, G_USER_DIRECTORY_MUSIC, G_USER_DIRECTORY_VIDEOS };
		for (unsigned i = 0; i < G_N_ELEMENTS(d); i++) { const char *p = g_get_user_special_dir(d[i]); if (!p || !strcmp(p, g_get_home_dir())) continue;
			char *u = g_filename_to_uri(p, NULL, NULL); if (u) add_file(v, JL_PLACE, u, "inode/directory"); g_free(u); }
	} else add_recent(v, id, G_APP_INFO(a));
	const char *const *ac = g_desktop_app_info_list_actions(a);
	for (int i = 0; ac && ac[i] && i < 8; i++) {
		struct jl_item *it = g_new0(struct jl_item, 1); char *nm = g_desktop_app_info_get_action_name(a, ac[i]);
		it->kind = JL_ACTION; it->action = g_strdup(ac[i]); it->label = short_label(nm ? nm : ac[i]); g_free(nm); g_ptr_array_add(v, it);
	}
	g_object_unref(a);
	return v;
}

/* ---------- running ---------- */

static void complain(GError *e) { if (e) { fprintf(stderr, "taskbar: %s\n", e->message); g_error_free(e); } }
void jl_launch(const char *id) {
	GDesktopAppInfo *a = app_of(id); if (!a) return;
	GError *e = NULL; g_app_info_launch(G_APP_INFO(a), NULL, NULL, &e); complain(e); g_object_unref(a);
}
void jl_run(const char *id, const struct jl_item *it) {
	GDesktopAppInfo *a = app_of(id); if (!a) return;
	if (it->action) { g_desktop_app_info_launch_action(a, it->action, NULL); g_object_unref(a); return; }
	/* with this program if it says it opens the type (a browser's downloads are not all for the browser), else with the usual one */
	char *path = g_filename_from_uri(it->uri, NULL, NULL), *mime = path && g_file_test(path, G_FILE_TEST_IS_DIR) ? g_strdup("inode/directory") : g_content_type_guess(path, NULL, 0, NULL);
	bool ok = !strcmp(id, "wayhorn-explorer"); const char **ty = g_app_info_get_supported_types(G_APP_INFO(a));
	for (int i = 0; ty && ty[i] && !ok; i++) ok = g_content_type_is_a(mime, ty[i]);
	GAppInfo *d = ok ? NULL : g_app_info_get_default_for_type(mime, FALSE); GList l = { it->uri, NULL, NULL }; GError *e = NULL;
	g_app_info_launch_uris(d ? d : G_APP_INFO(a), &l, NULL, &e); complain(e);
	if (d) g_object_unref(d); g_free(mime); g_free(path); g_object_unref(a);
}
