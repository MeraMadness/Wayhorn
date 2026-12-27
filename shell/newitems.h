#ifndef WAYHORN_NEWITEMS_H
#define WAYHORN_NEWITEMS_H
/* Vista's "New" menu, shared by the desktop and the Explorer: what each entry is called, the name the new item gets, and what it starts with.
 * The icons are local-assets/wayhorn/icons/<icon>.png (tools/extract-new-icons.sh). */
#include <glib.h>
#include <glib/gstdio.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { NEW_FILE, NEW_FOLDER, NEW_SHORTCUT };
struct newitem { const char *label, *base, *ext, *icon; int kind; const char *data; int len; bool sep_before; };
static const struct newitem new_items[] = {
	{ "Folder",                      "New Folder",                      "",         "new_folder.png",   NEW_FOLDER,   NULL, 0, false },
	{ "Shortcut",                    "New Shortcut",                    "",         "new_shortcut.png", NEW_SHORTCUT, NULL, 0, false },
	{ "Bitmap Image",                "New Bitmap Image",                ".bmp",     "new_bitmap.png",   NEW_FILE,     NULL, 0, true },
	{ "Contact",                     "New Contact",                     ".contact", "new_contact.png",  NEW_FILE,     "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<c:contact c:Version=\"1\" xmlns:c=\"http://schemas.microsoft.com/Contact\"></c:contact>\n", -1, false },
	{ "Journal Document",            "New Journal Document",            ".jnt",     "new_journal.png",  NEW_FILE,     NULL, 0, false },
	{ "Rich Text Document",          "New Rich Text Document",          ".rtf",     "new_rtf.png",      NEW_FILE,     "{\\rtf1\\ansi\\deff0{\\fonttbl{\\f0 Times New Roman;}}\n}\n", -1, false },
	{ "Text Document",               "New Text Document",               ".txt",     "new_text.png",     NEW_FILE,     NULL, 0, false },
	{ "Compressed (zipped) Folder",  "New Compressed (zipped) Folder",  ".zip",     "new_zip.png",      NEW_FILE,     "PK\005\006\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 22, false },   /* an empty zip archive */
	{ "Briefcase",                   "New Briefcase",                   "",         "new_briefcase.png", NEW_FOLDER,  NULL, 0, false },
};
#define N_NEWITEMS ((int)(sizeof new_items / sizeof *new_items))

/* the first free name in dir: "New Text Document.txt", "New Text Document (2).txt", ... */
static inline char *newitem_path(const char *dir, const struct newitem *it) {
	for (int i = 1; i < 1000; i++) {
		char *p = i == 1 ? g_strdup_printf("%s/%s%s", dir, it->base, it->ext) : g_strdup_printf("%s/%s (%d)%s", dir, it->base, i, it->ext);
		if (access(p, F_OK) != 0) return p;
		g_free(p);
	}
	return NULL;
}
/* make it; the new path (g_free it), or NULL. A shortcut asks which item it points to (Browse), in the background, and arrives by itself. */
static inline char *newitem_make(const char *dir, int idx) {
	if (idx < 0 || idx >= N_NEWITEMS) return NULL;
	const struct newitem *it = &new_items[idx];
	if (it->kind == NEW_SHORTCUT) {
		char *qd = g_shell_quote(dir);
		char *cmd = g_strdup_printf("p=$(wayhorn-dialog --file-selection --title='Create Shortcut' 2>/dev/null) && [ -n \"$p\" ] && ln -s \"$p\" %s/\"$(basename \"$p\") - Shortcut\"", qd);
		GError *err = NULL; char *argv[] = { "sh", "-c", cmd, NULL };
		g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, &err);
		g_clear_error(&err); g_free(cmd); g_free(qd);
		return NULL;
	}
	g_mkdir_with_parents(dir, 0755);
	char *p = newitem_path(dir, it); if (!p) return NULL;
	if (it->kind == NEW_FOLDER) { if (g_mkdir(p, 0755) != 0) { g_free(p); return NULL; } return p; }
	FILE *f = fopen(p, "w"); if (!f) { g_free(p); return NULL; }
	if (it->data) fwrite(it->data, 1, it->len < 0 ? strlen(it->data) : (size_t)it->len, f);
	fclose(f);
	return p;
}
#endif
