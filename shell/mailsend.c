/* mailsend: see mailsend.h */
#define _GNU_SOURCE
#include "mailsend.h"
#include <curl/curl.h>
#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

char *ms_address(const char *s) {
	if (!s) return g_strdup("");
	const char *lt = strchr(s, '<'), *gt = lt ? strchr(lt, '>') : NULL;
	if (lt && gt) return g_strndup(lt + 1, gt - lt - 1);
	char *t = g_strdup(s); char *c = strpbrk(t, ",; "); if (c) *c = 0; return g_strstrip(t);
}

static bool ascii(const char *s) { for (; *s; s++) if ((unsigned char)*s > 127) return false; return true; }

static char *enc_header(const char *s) {                    /* =?UTF-8?B?...?= words of at most ~42 bytes, cut on character boundaries */
	if (ascii(s)) return g_strdup(s);
	GString *o = g_string_new(NULL); const char *p = s;
	while (*p) {
		const char *e = p; while (*e && (e - p) < 42) e = g_utf8_next_char(e);
		char *b = g_base64_encode((const guchar *)p, e - p); if (o->len) g_string_append(o, "\r\n "); g_string_append_printf(o, "=?UTF-8?B?%s?=", b); g_free(b); p = e;
	}
	return g_string_free(o, FALSE);
}

struct upload { const char *data; size_t len, pos; };
static size_t rcb(char *buf, size_t sz, size_t n, void *u) { struct upload *up = u; size_t room = sz * n, left = up->len - up->pos; size_t k = left < room ? left : room; memcpy(buf, up->data + up->pos, k); up->pos += k; return k; }

static void add_rcpts(struct curl_slist **l, const char *list) {
	if (!list) return; char **parts = g_strsplit_set(list, ",;", -1);
	for (int i = 0; parts[i]; i++) { char *a = ms_address(g_strstrip(parts[i])); if (strchr(a, '@')) { char *w = g_strdup_printf("<%s>", a); *l = curl_slist_append(*l, w); g_free(w); } g_free(a); }
	g_strfreev(parts);
}

static char *outbox_dir(void) { static char *d; if (!d) d = g_build_filename(g_get_user_data_dir(), "vista-shell", "mail-outbox", NULL); return d; }
static bool deliver(const char *from, const char *token, struct curl_slist *rc, const char *data, size_t len, char *cerr, size_t cn) {
	struct upload up = { data, len, 0 }; char *mf = g_strdup_printf("<%s>", from);
	CURL *c = curl_easy_init(); curl_easy_setopt(c, CURLOPT_URL, "smtps://smtp.gmail.com:465"); curl_easy_setopt(c, CURLOPT_USERNAME, from); curl_easy_setopt(c, CURLOPT_XOAUTH2_BEARER, token);
	curl_easy_setopt(c, CURLOPT_MAIL_FROM, mf); curl_easy_setopt(c, CURLOPT_MAIL_RCPT, rc); curl_easy_setopt(c, CURLOPT_UPLOAD, 1L); curl_easy_setopt(c, CURLOPT_READFUNCTION, rcb); curl_easy_setopt(c, CURLOPT_READDATA, &up); curl_easy_setopt(c, CURLOPT_TIMEOUT, 90L); curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	char eb[CURL_ERROR_SIZE] = ""; curl_easy_setopt(c, CURLOPT_ERRORBUFFER, eb); CURLcode r = curl_easy_perform(c); bool ok = r == CURLE_OK; if (!ok) snprintf(cerr, cn, "%s", eb[0] ? eb : curl_easy_strerror(r));
	curl_easy_cleanup(c); g_free(mf); return ok;
}
static char *outbox_save(const char *from, struct curl_slist *rc, const char *data, size_t len) {
	char *dir = outbox_dir(); g_mkdir_with_parents(dir, 0700); char *id = g_strdup_printf("%010ld-%08x.msg", (long)time(NULL), g_random_int()); GString *f = g_string_new(NULL); g_string_append_printf(f, "ENV-FROM %s\n", from);
	for (struct curl_slist *l = rc; l; l = l->next) { char *a = g_strdup(l->data); size_t k = strlen(a); if (k >= 2 && a[0] == '<' && a[k - 1] == '>') { a[k - 1] = 0; g_string_append_printf(f, "ENV-RCPT %s\n", a + 1); } g_free(a); }
	g_string_append(f, "ENV-END\n"); g_string_append_len(f, data, (gssize)len); char *pth = g_build_filename(dir, id, NULL); bool ok = g_file_set_contents(pth, f->str, (gssize)f->len, NULL); if (ok) g_chmod(pth, 0600); g_free(pth); g_string_free(f, TRUE);
	if (!ok) { g_free(id); return NULL; } return id;
}
static bool ms_send_impl(int mode, char **draft_out, size_t *draft_len, const char *from, const char *to, const char *cc, const char *subject, const char *body, const char *html, const char *const *inl, int n_inl, const char *in_reply_to, const char *references, const char *token, const char *const *attach, int n_attach, char *err, size_t en) {
	struct curl_slist *rc = NULL; add_rcpts(&rc, to); add_rcpts(&rc, cc);
	if (!rc && mode == 0) { snprintf(err, en, "There is no recipient: type an e-mail address in the To box."); return false; }
	char date[64]; time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm); strftime(date, sizeof date, "%a, %d %b %Y %H:%M:%S %z", &tm);
	const char *dom = strchr(from, '@'); char mid[200]; snprintf(mid, sizeof mid, "<%08x.%08x@%s>", g_random_int(), g_random_int(), dom ? dom + 1 : "wayhorn.local");
	char *es = enc_header(subject ? subject : ""); GString *m = g_string_new(NULL);
	{ char *tn = g_strdup(to ? to : ""), *cn = g_strdup(cc ? cc : ""); for (char *q = tn; *q; q++) if (*q == ';') *q = ','; for (char *q = cn; *q; q++) if (*q == ';') *q = ','; g_string_append_printf(m, "From: %s\r\nTo: %s\r\n", from, tn); if (*cn) g_string_append_printf(m, "Cc: %s\r\n", cn); g_free(tn); g_free(cn); }
	g_string_append_printf(m, "Subject: %s\r\nDate: %s\r\nMessage-ID: %s\r\n", es, date, mid);
	if (in_reply_to && *in_reply_to) g_string_append_printf(m, "In-Reply-To: %s\r\n", in_reply_to); if (references && *references) g_string_append_printf(m, "References: %s\r\n", references);
	char bd[80], bd2[80], bd3[80]; snprintf(bd, sizeof bd, "=_wayhorn_%08x%08x", g_random_int(), g_random_int()); snprintf(bd2, sizeof bd2, "=_wayhorn_%08x%08x", g_random_int(), g_random_int()); snprintf(bd3, sizeof bd3, "=_wayhorn_%08x%08x", g_random_int(), g_random_int());
	bool alt = html && *html;
	if (n_attach > 0) g_string_append_printf(m, "MIME-Version: 1.0\r\nX-Mailer: Wayhorn Windows Mail\r\nContent-Type: multipart/mixed; boundary=\"%s\"\r\n\r\n--%s\r\n", bd, bd);
	else g_string_append(m, "MIME-Version: 1.0\r\nX-Mailer: Wayhorn Windows Mail\r\n");
	char *b = g_base64_encode((const guchar *)(body ? body : ""), strlen(body ? body : "")); g_free(es);
	if (alt) g_string_append_printf(m, "Content-Type: multipart/alternative; boundary=\"%s\"\r\n\r\n--%s\r\n", bd2, bd2);
	g_string_append(m, "Content-Type: text/plain; charset=UTF-8\r\nContent-Transfer-Encoding: base64\r\n\r\n");
	for (size_t i = 0, n = strlen(b); i < n; i += 76) { g_string_append_len(m, b + i, n - i < 76 ? n - i : 76); g_string_append(m, "\r\n"); } g_free(b);
	if (alt) {
		if (n_inl > 0) g_string_append_printf(m, "\r\n--%s\r\nContent-Type: multipart/related; boundary=\"%s\"\r\n\r\n--%s\r\n", bd2, bd3, bd3); else g_string_append_printf(m, "\r\n--%s\r\n", bd2);
		g_string_append(m, "Content-Type: text/html; charset=UTF-8\r\nContent-Transfer-Encoding: base64\r\n\r\n");
		char *hb = g_base64_encode((const guchar *)html, strlen(html)); for (size_t i = 0, n = strlen(hb); i < n; i += 76) { g_string_append_len(m, hb + i, n - i < 76 ? n - i : 76); g_string_append(m, "\r\n"); } g_free(hb);
		for (int i = 0; i < n_inl; i++) {
			char *data = NULL; gsize dl = 0; if (!g_file_get_contents(inl[i], &data, &dl, NULL)) continue; char *base = g_path_get_basename(inl[i]); gboolean unc = FALSE; char *ct = g_content_type_guess(base, (const guchar *)data, dl > 4096 ? 4096 : dl, &unc); char *mime = ct ? g_content_type_get_mime_type(ct) : NULL;
			g_string_append_printf(m, "\r\n--%s\r\nContent-Type: %s\r\nContent-Transfer-Encoding: base64\r\nContent-ID: <pic%d@wayhorn>\r\nContent-Disposition: inline\r\n\r\n", bd3, mime ? mime : "application/octet-stream", i);
			char *b64 = g_base64_encode((const guchar *)data, dl); for (size_t k = 0, n = strlen(b64); k < n; k += 76) { g_string_append_len(m, b64 + k, n - k < 76 ? n - k : 76); g_string_append(m, "\r\n"); } g_free(b64); g_free(data); g_free(base); g_free(ct); g_free(mime);
		}
		if (n_inl > 0) g_string_append_printf(m, "\r\n--%s--\r\n", bd3); g_string_append_printf(m, "\r\n--%s--\r\n", bd2);
	}
	for (int i = 0; i < n_attach; i++) {
		char *data = NULL; gsize dl = 0; if (!g_file_get_contents(attach[i], &data, &dl, NULL)) { snprintf(err, en, "Could not read the attachment %s.", attach[i]); g_string_free(m, TRUE); curl_slist_free_all(rc); return false; }
		char *base = g_path_get_basename(attach[i]); gboolean unc = FALSE; char *ct = g_content_type_guess(base, (const guchar *)data, dl > 4096 ? 4096 : dl, &unc); char *mime = ct ? g_content_type_get_mime_type(ct) : NULL; char *en2 = enc_header(base);
		char *eb = g_uri_escape_string(base, NULL, FALSE);
		g_string_append_printf(m, "\r\n--%s\r\nContent-Type: %s; name=\"%s\"\r\nContent-Disposition: attachment; filename=\"%s\"; filename*=UTF-8''%s\r\nContent-Transfer-Encoding: base64\r\n\r\n", bd, mime ? mime : "application/octet-stream", en2, ascii(base) ? base : en2, eb);
		char *b64 = g_base64_encode((const guchar *)data, dl); for (size_t k = 0, n = strlen(b64); k < n; k += 76) { g_string_append_len(m, b64 + k, n - k < 76 ? n - k : 76); g_string_append(m, "\r\n"); }
		g_free(b64); g_free(data); g_free(base); g_free(ct); g_free(mime); g_free(en2); g_free(eb);
	}
	if (n_attach > 0) g_string_append_printf(m, "\r\n--%s--\r\n", bd);
	if (mode == 1) { if (draft_len) *draft_len = m->len; *draft_out = g_string_free(m, FALSE); curl_slist_free_all(rc); return true; }
	{ const char *dump = getenv("VISTA_MAIL_DUMP"); if (dump && *dump) { g_file_set_contents(dump, m->str, (gssize)m->len, NULL); g_string_free(m, TRUE); curl_slist_free_all(rc); return true; } }       /* tests: write the message to a file instead of sending it */
	char *fa = ms_address(from);
	char *id = outbox_save(fa, rc, m->str, m->len);          /* it is kept in the Outbox until Gmail has accepted it, so a failed or offline send loses nothing */
	bool ok = false; char cerr[CURL_ERROR_SIZE] = "";
	if (token && *token) { ok = deliver(fa, token, rc, m->str, m->len, cerr, sizeof cerr); if (ok && id) { char *pth = g_build_filename(outbox_dir(), id, NULL); g_unlink(pth); g_free(pth); } }
	if (!ok) snprintf(err, en, "%s", id ? (token && *token ? "The message could not be sent now (%s): it is in the Outbox and goes out with the next Send/Receive." : "You are not connected: the message is in the Outbox and goes out with the next Send/Receive.") : "The message could not be saved.");
	if (!ok && id && token && *token) { char tmp[400]; snprintf(tmp, sizeof tmp, err, cerr[0] ? cerr : "no connection"); snprintf(err, en, "%s", tmp); }
	g_free(fa); curl_slist_free_all(rc); g_string_free(m, TRUE); bool queued = id != NULL; g_free(id); return ok || queued;
}

/* ---- the Outbox: one file per message, an envelope block (ENV-FROM / ENV-RCPT lines, ENV-END) then the raw message ---- */
int ms_outbox_ids(char ids[][80], int max) {
	GDir *dir = g_dir_open(outbox_dir(), 0, NULL); int n = 0; if (!dir) return 0; const char *nm; GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
	while ((nm = g_dir_read_name(dir))) if (g_str_has_suffix(nm, ".msg")) g_ptr_array_add(a, g_strdup(nm)); g_dir_close(dir);
	for (guint i = 0; i < a->len; i++) for (guint k = i + 1; k < a->len; k++) if (strcmp(a->pdata[i], a->pdata[k]) < 0) { gpointer t = a->pdata[i]; a->pdata[i] = a->pdata[k]; a->pdata[k] = t; }   /* newest first */
	for (guint i = 0; i < a->len && n < max; i++) snprintf(ids[n++], 80, "%s", (char *)a->pdata[i]); g_ptr_array_free(a, TRUE); return n;
}
static bool read_entry(const char *id, GString *rcpts, char **from, char **raw, size_t *rawlen) {
	char *pth = g_build_filename(outbox_dir(), id, NULL), *txt = NULL; gsize n = 0; bool ok = g_file_get_contents(pth, &txt, &n, NULL); g_free(pth); if (!ok) return false;
	const char *end = g_strstr_len(txt, (gssize)n, "ENV-END\n"); if (!end) { g_free(txt); return false; }
	char *head = g_strndup(txt, (gsize)(end - txt)); char **ls = g_strsplit(head, "\n", -1);
	for (int i = 0; ls[i]; i++) { if (!strncmp(ls[i], "ENV-FROM ", 9) && from) *from = g_strdup(ls[i] + 9); else if (!strncmp(ls[i], "ENV-RCPT ", 9) && rcpts) { g_string_append(rcpts, ls[i] + 9); g_string_append_c(rcpts, '\n'); } }
	g_strfreev(ls); g_free(head); const char *body = end + 8; if (raw) { *raw = g_strndup(body, n - (gsize)(body - txt)); if (rawlen) *rawlen = n - (gsize)(body - txt); } g_free(txt); return true;
}
char *ms_outbox_raw(const char *id, size_t *len) { char *raw = NULL; if (!read_entry(id, NULL, NULL, &raw, len)) return NULL; return raw; }
bool ms_outbox_delete(const char *id) { char *pth = g_build_filename(outbox_dir(), id, NULL); bool ok = g_unlink(pth) == 0; g_free(pth); return ok; }
int ms_outbox_flush(const char *token, char *err, size_t en) {
	char ids[64][80]; int n = ms_outbox_ids(ids, 64), sent = 0; if (err && en) err[0] = 0;
	for (int i = 0; i < n; i++) { GString *rc = g_string_new(NULL); char *from = NULL, *raw = NULL; size_t rl = 0;
		if (read_entry(ids[i], rc, &from, &raw, &rl) && from && raw) { struct curl_slist *sl = NULL; char **as = g_strsplit(rc->str, "\n", -1); for (int k = 0; as[k]; k++) if (as[k][0]) { char *w = g_strdup_printf("<%s>", as[k]); sl = curl_slist_append(sl, w); g_free(w); } g_strfreev(as);
			char cerr[CURL_ERROR_SIZE] = ""; if (sl && deliver(from, token, sl, raw, rl, cerr, sizeof cerr)) { ms_outbox_delete(ids[i]); sent++; } else if (err && en && !err[0]) snprintf(err, en, "%s", cerr[0] ? cerr : "no connection"); curl_slist_free_all(sl); }
		g_free(from); g_free(raw); g_string_free(rc, TRUE); }
	return sent;
}

bool ms_send(const char *from, const char *to, const char *cc, const char *subject, const char *body, const char *html, const char *const *inl, int n_inl, const char *in_reply_to, const char *references, const char *token, const char *const *attach, int n_attach, char *err, size_t en) { return ms_send_impl(0, NULL, NULL, from, to, cc, subject, body, html, inl, n_inl, in_reply_to, references, token, attach, n_attach, err, en); }
char *ms_build_draft(const char *from, const char *to, const char *cc, const char *subject, const char *body, const char *html, const char *const *inl, int n_inl, const char *in_reply_to, const char *references, const char *const *attach, int n_attach, size_t *len) {
	char *out = NULL; char err[100]; if (!ms_send_impl(1, &out, len, from, to, cc, subject, body, html, inl, n_inl, in_reply_to, references, NULL, attach, n_attach, err, sizeof err)) return NULL; return out;
}
bool ms_append(const char *mailbox, const char *from, const char *token, const char *data, size_t len, char *err, size_t en) {
	char *e = g_uri_escape_string(mailbox, "/", FALSE), *url = g_strdup_printf("imaps://imap.gmail.com/%s", e); g_free(e); struct upload up = { data, len, 0 };
	CURL *c = curl_easy_init(); curl_easy_setopt(c, CURLOPT_URL, url); curl_easy_setopt(c, CURLOPT_USERNAME, from); curl_easy_setopt(c, CURLOPT_XOAUTH2_BEARER, token); curl_easy_setopt(c, CURLOPT_UPLOAD, 1L); curl_easy_setopt(c, CURLOPT_READFUNCTION, rcb); curl_easy_setopt(c, CURLOPT_READDATA, &up);
	curl_easy_setopt(c, CURLOPT_INFILESIZE_LARGE, (curl_off_t)len); curl_easy_setopt(c, CURLOPT_TIMEOUT, 90L); curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L); char eb[CURL_ERROR_SIZE] = ""; curl_easy_setopt(c, CURLOPT_ERRORBUFFER, eb);
	CURLcode r = curl_easy_perform(c); bool ok = r == CURLE_OK; if (!ok) snprintf(err, en, "%s", eb[0] ? eb : curl_easy_strerror(r)); curl_easy_cleanup(c); g_free(url); return ok;
}
