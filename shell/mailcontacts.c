/* mailcontacts: see mailcontacts.h */
#define _GNU_SOURCE
#include "mailcontacts.h"
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdbool.h>
#include <stdlib.h>

struct ct { char addr[120], name[100]; int score; };
static GMutex lock;
static GHashTable *tab, *pending;                                   /* lower-case address -> struct ct */

static char *file_path(void) { return g_build_filename(g_get_user_config_dir(), "vista-shell", "mail-contacts.txt", NULL); }
static void ct_add(GHashTable *t, const char *name, const char *addr, int w) {
	char *key = g_ascii_strdown(addr, -1); struct ct *c = g_hash_table_lookup(t, key);
	if (!c) { c = g_new0(struct ct, 1); snprintf(c->addr, sizeof c->addr, "%s", addr); g_hash_table_insert(t, key, c); } else g_free(key);
	c->score += w; if (name && *name && (!c->name[0] || strlen(name) > strlen(c->name) * 0)) { if (!c->name[0]) snprintf(c->name, sizeof c->name, "%s", name); }
}
static GHashTable *new_table(void) { return g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free); }
static void load_file(GHashTable *t) {
	char *p = file_path(), *txt = NULL; if (g_file_get_contents(p, &txt, NULL, NULL)) { char **ls = g_strsplit(txt, "\n", -1);
		for (int i = 0; ls[i]; i++) { char **f = g_strsplit(ls[i], "\t", 3); if (f[0] && f[1] && strchr(f[1], '@')) ct_add(t, f[2] ? f[2] : "", f[1], atoi(f[0])); g_strfreev(f); } g_strfreev(ls); g_free(txt); }
	g_free(p);
}
static bool automated(const char *a) {
	static const char *bad[] = { "noreply", "no-reply", "donotreply", "do-not-reply", "notification", "mailer-daemon", "newsletter", "bounce", "postmaster", "unsubscribe", "automated", "alert@", "info@", "support@", "news@", "marketing", "updates@" };
	char *l = g_ascii_strdown(a, -1); bool r = false; for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) if (strstr(l, bad[i])) r = true; g_free(l); return r;
}
/* "A <a@x>, \"B, C\" <b@x>, c@x"  ->  fn(name, addr) for each mailbox */
static void each_mailbox(const char *h, void (*fn)(const char *, const char *, void *), void *ud) {
	if (!h) return; GString *cur = g_string_new(NULL); bool q = false; int ang = 0;
	for (const char *c = h;; c++) {
		if (!*c || ((*c == ',' || *c == ';') && !q && !ang)) {
			char *t = g_strstrip(g_strdup(cur->str)); char *lt = strchr(t, '<'), *gt = lt ? strchr(lt, '>') : NULL; char name[100] = "", addr[120] = "";
			if (lt && gt) { snprintf(addr, sizeof addr, "%.*s", (int)(gt - lt - 1), lt + 1); *lt = 0; g_strstrip(t); char *n = t; size_t l = strlen(n); if (l >= 2 && n[0] == '"' && n[l - 1] == '"') { n[l - 1] = 0; n++; } snprintf(name, sizeof name, "%s", n); }
			else snprintf(addr, sizeof addr, "%s", t);
			g_strstrip(addr); if (strchr(addr, '@') && !strchr(addr, ' ') && strlen(addr) > 3) fn(name, addr, ud);
			g_free(t); g_string_truncate(cur, 0); if (!*c) break; continue; }
		if (*c == '"') q = !q; else if (!q && *c == '<') ang++; else if (!q && *c == '>' && ang) ang--; g_string_append_c(cur, *c);
	}
	g_string_free(cur, TRUE);
}
struct addctx { GHashTable *t; int w; bool skip_auto; };
static void add_cb(const char *name, const char *addr, void *ud) { struct addctx *a = ud; if (a->skip_auto && automated(addr)) return; ct_add(a->t, name, addr, a->w); }

void mc_add(const char *header, int weight) {
	g_mutex_lock(&lock); if (!pending) pending = new_table(); struct addctx a = { pending, weight, weight < 3 }; each_mailbox(header, add_cb, &a);
	if (tab) { struct addctx b = { tab, weight, weight < 3 }; each_mailbox(header, add_cb, &b); } g_mutex_unlock(&lock);
}
static void write_table(GHashTable *t) {
	char *p = file_path(), *dir = g_path_get_dirname(p); g_mkdir_with_parents(dir, 0700); GString *o = g_string_new(NULL); GHashTableIter it; gpointer k, v; g_hash_table_iter_init(&it, t);
	while (g_hash_table_iter_next(&it, &k, &v)) { struct ct *c = v; g_string_append_printf(o, "%d\t%s\t%s\n", c->score, c->addr, c->name); }
	char *tmp = g_strdup_printf("%s.tmp", p); if (g_file_set_contents(tmp, o->str, (gssize)o->len, NULL)) { g_chmod(tmp, 0600); g_rename(tmp, p); } g_free(tmp); g_string_free(o, TRUE); g_free(dir); g_free(p);
}
void mc_save(void) {
	g_mutex_lock(&lock); if (pending && g_hash_table_size(pending)) { GHashTable *m = new_table(); load_file(m); GHashTableIter it; gpointer k, v; g_hash_table_iter_init(&it, pending);
		while (g_hash_table_iter_next(&it, &k, &v)) { struct ct *c = v; ct_add(m, c->name, c->addr, c->score); } write_table(m); g_hash_table_destroy(m); g_hash_table_remove_all(pending); }
	g_mutex_unlock(&lock);
}
void mc_record(const char *recipients) {
	GHashTable *m = new_table(); g_mutex_lock(&lock); load_file(m); struct addctx a = { m, 3, false }; each_mailbox(recipients, add_cb, &a); write_table(m); g_hash_table_destroy(m); g_mutex_unlock(&lock);
}
static int rank_of(const struct ct *c, const char *p) {
	if (!*p) return 1; char *n = g_ascii_strdown(c->name, -1), *a = g_ascii_strdown(c->addr, -1), *q = g_ascii_strdown(p, -1); int r = 0;
	if (g_str_has_prefix(n, q) || g_str_has_prefix(a, q)) r = 4;
	else { for (const char *w = n; *w; w++) if ((w == n || w[-1] == ' ' || w[-1] == '.') && g_str_has_prefix(w, q)) r = 3; if (!r && strstr(a, q)) r = 2; else if (!r && strstr(n, q)) r = 1; }
	g_free(n); g_free(a); g_free(q); return r;
}
struct hit { struct ct *c; int rank; };
static int cmp_hit(const void *x, const void *y) { const struct hit *a = x, *b = y; if (a->rank != b->rank) return b->rank - a->rank; return b->c->score - a->c->score; }
int mc_find(const char *prefix, char out[][260], int max) {
	g_mutex_lock(&lock); if (!tab) { tab = new_table(); load_file(tab); if (pending) { GHashTableIter it; gpointer k, v; g_hash_table_iter_init(&it, pending); while (g_hash_table_iter_next(&it, &k, &v)) { struct ct *c = v; ct_add(tab, c->name, c->addr, c->score); } } }
	guint n = g_hash_table_size(tab); struct hit *hs = g_new(struct hit, n ? n : 1); int nh = 0; GHashTableIter it; gpointer k, v; g_hash_table_iter_init(&it, tab);
	while (g_hash_table_iter_next(&it, &k, &v)) { int r = rank_of(v, prefix); if (r > 0) { hs[nh].c = v; hs[nh].rank = r; nh++; } }
	qsort(hs, (size_t)nh, sizeof *hs, cmp_hit); int cnt = nh < max ? nh : max;
	for (int i = 0; i < cnt; i++) { const struct ct *c = hs[i].c; if (c->name[0]) { bool quote = strpbrk(c->name, ",;\"<>()") != NULL; snprintf(out[i], 260, quote ? "\"%s\" <%s>" : "%s <%s>", c->name, c->addr); } else snprintf(out[i], 260, "%s", c->addr); }
	g_free(hs); g_mutex_unlock(&lock); return cnt;
}

int mc_fresh(void) { char *p = file_path(); GStatBuf st; int r = g_stat(p, &st) == 0 && g_get_real_time() / 1000000 - (gint64)st.st_mtime < 12 * 3600; g_free(p); return r; }
