/* mailcache: the local copy of the mailbox (SQLite, ~/.cache/vista-shell/mail-cache.db, private to the user): the message list of every
 * folder and the raw text of the messages opened or prefetched, so that Windows Mail starts and opens mail without waiting for Gmail. */
#ifndef MAILCACHE_H
#define MAILCACHE_H
#include <stddef.h>

struct mc_msg { int seq; char from[140], subj[260], date[24], mid[200]; long t; int unread, att, flag; };

int   mcache_load_list(const char *acct, const char *folder, struct mc_msg *out, int max, int *total, int *unseen);   /* rows in list order; 0 when none */
void  mcache_save_list(const char *acct, const char *folder, const struct mc_msg *in, int n, int total, int unseen);
char *mcache_get_body(const char *acct, const char *mid, size_t *len);          /* the raw message (g_free), NULL when not cached */
int   mcache_has_body(const char *acct, const char *mid);
void  mcache_put_body(const char *acct, const char *mid, const char *raw, size_t len);
#endif
