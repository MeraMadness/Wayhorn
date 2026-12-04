/* mailcache: see mailcache.h */
#define _GNU_SOURCE
#include "mailcache.h"
#include <glib.h>
#include <glib/gstdio.h>
#include <sqlite3.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static sqlite3 *db; static GMutex lk;
#define MAX_BODIES 400
#define MAX_BYTES (200LL * 1024 * 1024)
#define MAX_ONE (8 * 1024 * 1024)

static bool open_db(void) {
	if (db) return true; char *dir = g_build_filename(g_get_user_cache_dir(), "vista-shell", NULL); g_mkdir_with_parents(dir, 0700); char *p = g_build_filename(dir, "mail-cache.db", NULL); g_free(dir);
	int rc = sqlite3_open_v2(p, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, NULL); if (rc != SQLITE_OK) { if (db) sqlite3_close(db); db = NULL; g_free(p); return false; } g_chmod(p, 0600); g_free(p);
	sqlite3_busy_timeout(db, 3000);
	sqlite3_exec(db, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;"
		"CREATE TABLE IF NOT EXISTS lists(acct TEXT, folder TEXT, idx INT, seq INT, mid TEXT, frm TEXT, subj TEXT, date TEXT, t INT, unread INT, att INT);"
		"CREATE INDEX IF NOT EXISTS lists_i ON lists(acct, folder, idx);"
		"CREATE TABLE IF NOT EXISTS meta(acct TEXT, folder TEXT, total INT, unseen INT, PRIMARY KEY(acct, folder));"
		"CREATE TABLE IF NOT EXISTS bodies(acct TEXT, mid TEXT, raw BLOB, size INT, used INT, PRIMARY KEY(acct, mid));", NULL, NULL, NULL);
	sqlite3_exec(db, "ALTER TABLE lists ADD COLUMN flag INT DEFAULT 0", NULL, NULL, NULL);          /* older databases: the call fails harmlessly when the column exists */
	return true;
}
static void txt(sqlite3_stmt *s, int i, const char *v) { sqlite3_bind_text(s, i, v ? v : "", -1, SQLITE_TRANSIENT); }
static void col_str(sqlite3_stmt *s, int i, char *out, size_t n) { const unsigned char *t = sqlite3_column_text(s, i); snprintf(out, n, "%s", t ? (const char *)t : ""); }

int mcache_load_list(const char *acct, const char *folder, struct mc_msg *out, int max, int *total, int *unseen) {
	g_mutex_lock(&lk); int n = 0; *total = *unseen = 0; if (!open_db()) { g_mutex_unlock(&lk); return 0; } sqlite3_stmt *s;
	if (sqlite3_prepare_v2(db, "SELECT total, unseen FROM meta WHERE acct=? AND folder=?", -1, &s, NULL) == SQLITE_OK) { txt(s, 1, acct); txt(s, 2, folder); if (sqlite3_step(s) == SQLITE_ROW) { *total = sqlite3_column_int(s, 0); *unseen = sqlite3_column_int(s, 1); } sqlite3_finalize(s); }
	if (sqlite3_prepare_v2(db, "SELECT seq, mid, frm, subj, date, t, unread, att, flag FROM lists WHERE acct=? AND folder=? ORDER BY idx LIMIT ?", -1, &s, NULL) == SQLITE_OK) { txt(s, 1, acct); txt(s, 2, folder); sqlite3_bind_int(s, 3, max);
		while (n < max && sqlite3_step(s) == SQLITE_ROW) { struct mc_msg *m = &out[n++]; memset(m, 0, sizeof *m); m->seq = sqlite3_column_int(s, 0); col_str(s, 1, m->mid, sizeof m->mid); col_str(s, 2, m->from, sizeof m->from); col_str(s, 3, m->subj, sizeof m->subj); col_str(s, 4, m->date, sizeof m->date);
			m->t = (long)sqlite3_column_int64(s, 5); m->unread = sqlite3_column_int(s, 6); m->att = sqlite3_column_int(s, 7); m->flag = sqlite3_column_int(s, 8); } sqlite3_finalize(s); }
	g_mutex_unlock(&lk); return n;
}
void mcache_save_list(const char *acct, const char *folder, const struct mc_msg *in, int n, int total, int unseen) {
	g_mutex_lock(&lk); if (!open_db()) { g_mutex_unlock(&lk); return; } sqlite3_exec(db, "BEGIN", NULL, NULL, NULL); sqlite3_stmt *s;
	if (sqlite3_prepare_v2(db, "DELETE FROM lists WHERE acct=? AND folder=?", -1, &s, NULL) == SQLITE_OK) { txt(s, 1, acct); txt(s, 2, folder); sqlite3_step(s); sqlite3_finalize(s); }
	if (sqlite3_prepare_v2(db, "INSERT INTO lists(acct, folder, idx, seq, mid, frm, subj, date, t, unread, att, flag) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)", -1, &s, NULL) == SQLITE_OK) {
		for (int i = 0; i < n; i++) { sqlite3_reset(s); txt(s, 1, acct); txt(s, 2, folder); sqlite3_bind_int(s, 3, i); sqlite3_bind_int(s, 4, in[i].seq); txt(s, 5, in[i].mid); txt(s, 6, in[i].from); txt(s, 7, in[i].subj); txt(s, 8, in[i].date); sqlite3_bind_int64(s, 9, in[i].t); sqlite3_bind_int(s, 10, in[i].unread); sqlite3_bind_int(s, 11, in[i].att); sqlite3_bind_int(s, 12, in[i].flag); sqlite3_step(s); }
		sqlite3_finalize(s); }
	if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO meta(acct, folder, total, unseen) VALUES(?,?,?,?)", -1, &s, NULL) == SQLITE_OK) { txt(s, 1, acct); txt(s, 2, folder); sqlite3_bind_int(s, 3, total); sqlite3_bind_int(s, 4, unseen); sqlite3_step(s); sqlite3_finalize(s); }
	sqlite3_exec(db, "COMMIT", NULL, NULL, NULL); g_mutex_unlock(&lk);
}
char *mcache_get_body(const char *acct, const char *mid, size_t *len) {
	if (!mid || !*mid) return NULL; g_mutex_lock(&lk); char *res = NULL; if (open_db()) { sqlite3_stmt *s;
		if (sqlite3_prepare_v2(db, "SELECT raw FROM bodies WHERE acct=? AND mid=?", -1, &s, NULL) == SQLITE_OK) { txt(s, 1, acct); txt(s, 2, mid);
			if (sqlite3_step(s) == SQLITE_ROW) { int n = sqlite3_column_bytes(s, 0); const void *b = sqlite3_column_blob(s, 0); if (b && n > 0) { res = g_malloc((size_t)n + 1); memcpy(res, b, (size_t)n); res[n] = 0; if (len) *len = (size_t)n; } } sqlite3_finalize(s); }
		if (res && sqlite3_prepare_v2(db, "UPDATE bodies SET used=? WHERE acct=? AND mid=?", -1, &s, NULL) == SQLITE_OK) { sqlite3_bind_int64(s, 1, (sqlite3_int64)time(NULL)); txt(s, 2, acct); txt(s, 3, mid); sqlite3_step(s); sqlite3_finalize(s); } }
	g_mutex_unlock(&lk); return res;
}
int mcache_has_body(const char *acct, const char *mid) {
	if (!mid || !*mid) return 0; g_mutex_lock(&lk); int r = 0; if (open_db()) { sqlite3_stmt *s; if (sqlite3_prepare_v2(db, "SELECT 1 FROM bodies WHERE acct=? AND mid=?", -1, &s, NULL) == SQLITE_OK) { txt(s, 1, acct); txt(s, 2, mid); r = sqlite3_step(s) == SQLITE_ROW; sqlite3_finalize(s); } }
	g_mutex_unlock(&lk); return r;
}
void mcache_put_body(const char *acct, const char *mid, const char *raw, size_t len) {
	if (!mid || !*mid || len == 0 || len > MAX_ONE) return; g_mutex_lock(&lk); if (open_db()) { sqlite3_stmt *s;
		if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO bodies(acct, mid, raw, size, used) VALUES(?,?,?,?,?)", -1, &s, NULL) == SQLITE_OK) { txt(s, 1, acct); txt(s, 2, mid); sqlite3_bind_blob(s, 3, raw, (int)len, SQLITE_TRANSIENT); sqlite3_bind_int64(s, 4, (sqlite3_int64)len); sqlite3_bind_int64(s, 5, (sqlite3_int64)time(NULL)); sqlite3_step(s); sqlite3_finalize(s); }
		sqlite3_exec(db, "DELETE FROM bodies WHERE rowid IN (SELECT rowid FROM bodies ORDER BY used DESC LIMIT -1 OFFSET 400)", NULL, NULL, NULL);
		for (int k = 0; k < 50; k++) { sqlite3_int64 tot = 0; if (sqlite3_prepare_v2(db, "SELECT COALESCE(SUM(size),0) FROM bodies", -1, &s, NULL) == SQLITE_OK) { if (sqlite3_step(s) == SQLITE_ROW) tot = sqlite3_column_int64(s, 0); sqlite3_finalize(s); }
			if (tot <= MAX_BYTES) break; sqlite3_exec(db, "DELETE FROM bodies WHERE rowid = (SELECT rowid FROM bodies ORDER BY used ASC LIMIT 1)", NULL, NULL, NULL); } }
	g_mutex_unlock(&lk);
}
