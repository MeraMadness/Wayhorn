/* mailauth: see mailauth.h */
#define _GNU_SOURCE
#include "mailauth.h"
#include <curl/curl.h>
#include <gio/gio.h>
#include <glib.h>
#include <json-glib/json-glib.h>
#include <libsecret/secret.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static const SecretSchema SCHEMA = { "org.wayhorn.mail.oauth", SECRET_SCHEMA_NONE,
	{ { "service", SECRET_SCHEMA_ATTRIBUTE_STRING }, { "account", SECRET_SCHEMA_ATTRIBUTE_STRING }, { NULL, 0 } } };

static void set_err(char *e, size_t n, const char *fmt, const char *a) { if (e && n) snprintf(e, n, fmt, a ? a : ""); }

static size_t wcb(char *p, size_t s, size_t n, void *u) { g_string_append_len((GString *)u, p, s * n); return s * n; }

/* one HTTPS request; post = form body or NULL for GET; bearer for GET */
static char *http(const char *url, const char *post, const char *bearer) {
	CURL *c = curl_easy_init(); if (!c) return NULL;
	GString *out = g_string_new(NULL); struct curl_slist *h = NULL;
	curl_easy_setopt(c, CURLOPT_URL, url); curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, wcb); curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L); curl_easy_setopt(c, CURLOPT_USERAGENT, "Wayhorn-Mail/0.1");
	if (post) curl_easy_setopt(c, CURLOPT_POSTFIELDS, post);
	if (bearer) { char a[2200]; snprintf(a, sizeof a, "Authorization: Bearer %s", bearer); h = curl_slist_append(h, a); curl_easy_setopt(c, CURLOPT_HTTPHEADER, h); }
	CURLcode rc = curl_easy_perform(c);
	if (h) curl_slist_free_all(h);
	curl_easy_cleanup(c);
	if (rc != CURLE_OK) { g_string_free(out, TRUE); return NULL; }
	return g_string_free(out, FALSE);
}

static bool client(char **id, char **secret) {
	char *path = g_build_filename(g_get_user_config_dir(), "vista-shell", "mail-google.json", NULL);
	JsonParser *jp = json_parser_new(); bool ok = false;
	if (json_parser_load_from_file(jp, path, NULL)) {
		JsonObject *o = json_node_get_object(json_parser_get_root(jp));
		if (o && json_object_has_member(o, "client_id") && json_object_has_member(o, "client_secret")) { *id = g_strdup(json_object_get_string_member(o, "client_id")); *secret = g_strdup(json_object_get_string_member(o, "client_secret")); ok = *id && *secret; }
	}
	g_object_unref(jp); g_free(path); return ok;
}

static char *b64url(const guchar *d, gsize n) { char *s = g_base64_encode(d, n); for (char *p = s; *p; p++) { if (*p == '+') *p = '-'; else if (*p == '/') *p = '_'; } char *e = strchr(s, '='); if (e) *e = 0; return s; }

static char *json_str(const char *js, const char *key) {
	JsonParser *jp = json_parser_new(); char *r = NULL;
	if (js && json_parser_load_from_data(jp, js, -1, NULL)) { JsonObject *o = json_node_get_object(json_parser_get_root(jp)); if (o && json_object_has_member(o, key)) { JsonNode *nd = json_object_get_member(o, key); if (JSON_NODE_HOLDS_VALUE(nd)) r = g_strdup(json_node_get_string(nd)); } }
	g_object_unref(jp); return r;
}
static double json_num(const char *js, const char *key) {
	JsonParser *jp = json_parser_new(); double r = 0;
	if (js && json_parser_load_from_data(jp, js, -1, NULL)) { JsonObject *o = json_node_get_object(json_parser_get_root(jp)); if (o && json_object_has_member(o, key)) r = json_object_get_double_member(o, key); }
	g_object_unref(jp); return r;
}

static char *accounts_path(void) { return g_build_filename(g_get_user_config_dir(), "vista-shell", "mail-accounts", NULL); }

int ma_accounts(char out[][160], int max) {
	char *p = accounts_path(), *txt = NULL; int n = 0;
	if (g_file_get_contents(p, &txt, NULL, NULL)) { char **ls = g_strsplit(txt, "\n", -1); for (int i = 0; ls[i] && n < max; i++) if (strchr(ls[i], '@')) snprintf(out[n++], 160, "%s", ls[i]); g_strfreev(ls); g_free(txt); }
	g_free(p); return n;
}
static void account_add(const char *email) {
	char acc[16][160]; int n = ma_accounts(acc, 16); for (int i = 0; i < n; i++) if (!strcmp(acc[i], email)) return;
	char *p = accounts_path(), *d = g_path_get_dirname(p); g_mkdir_with_parents(d, 0700);
	FILE *f = fopen(p, "a"); if (f) { fprintf(f, "%s\n", email); fclose(f); }
	g_free(d); g_free(p);
}
/* When the keyring cannot be used (the default collection is locked after a login and no prompter is installed to ask for its password),
 * the refresh token is kept in a private file next to the client credentials: ~/.config/vista-shell/mail-token-<account>, mode 0600. */
static char *token_file(const char *email) {
	GString *n = g_string_new("mail-token-"); for (const char *c = email; *c; c++) g_string_append_c(n, g_ascii_isalnum(*c) || *c == '.' || *c == '@' || *c == '-' ? *c : '_');
	char *p = g_build_filename(g_get_user_config_dir(), "vista-shell", n->str, NULL); g_string_free(n, TRUE); return p;
}
static char *file_lookup(const char *email) { char *p = token_file(email), *t = NULL; if (!g_file_get_contents(p, &t, NULL, NULL)) t = NULL; g_free(p); if (t) g_strstrip(t); if (t && !*t) { g_free(t); t = NULL; } return t; }
static bool file_store(const char *email, const char *tok) {
	char *p = token_file(email), *dir = g_path_get_dirname(p); g_mkdir_with_parents(dir, 0700); char *tmp = g_strdup_printf("%s.tmp", p); bool ok = false;
	int fd = g_open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600); if (fd >= 0) { size_t n = strlen(tok); ok = write(fd, tok, n) == (ssize_t)n; close(fd); if (ok) ok = g_rename(tmp, p) == 0; }
	g_free(tmp); g_free(dir); g_free(p); return ok;
}
void ma_forget(const char *email) {
	{ char *p = token_file(email); g_unlink(p); g_free(p); }
	secret_password_clear_sync(&SCHEMA, NULL, NULL, "service", "wayhorn-mail-google", "account", email, NULL);
	char acc[16][160]; int n = ma_accounts(acc, 16); char *p = accounts_path(); FILE *f = fopen(p, "w");
	if (f) { for (int i = 0; i < n; i++) if (strcmp(acc[i], email)) fprintf(f, "%s\n", acc[i]); fclose(f); }
	g_free(p);
}

bool ma_google_login(char *email_out, size_t n, char *err, size_t en) {
	char *cid = NULL, *csec = NULL;
	if (!client(&cid, &csec)) { set_err(err, en, "Missing or invalid %s", "~/.config/vista-shell/mail-google.json"); return false; }
	guchar rnd[48]; for (unsigned i = 0; i < sizeof rnd; i++) rnd[i] = g_random_int_range(0, 256);
	char *verifier = b64url(rnd, sizeof rnd); gchar *chal_raw = g_compute_checksum_for_string(G_CHECKSUM_SHA256, verifier, -1); (void)chal_raw; g_free(chal_raw);
	GChecksum *ck = g_checksum_new(G_CHECKSUM_SHA256); g_checksum_update(ck, (const guchar *)verifier, strlen(verifier)); guint8 dg[32]; gsize dl = sizeof dg; g_checksum_get_digest(ck, dg, &dl); g_checksum_free(ck);
	char *challenge = b64url(dg, 32); guchar st[16]; for (int i = 0; i < 16; i++) st[i] = g_random_int_range(0, 256); char *state = b64url(st, 16);
	GSocketListener *ls = g_socket_listener_new(); guint16 port = g_socket_listener_add_any_inet_port(ls, NULL, NULL);
	if (!port) { set_err(err, en, "%s", "Could not listen on a local port."); return false; }
	char *redir = g_strdup_printf("http://127.0.0.1:%u", port);
	char *eredir = g_uri_escape_string(redir, NULL, FALSE);
	char *url = g_strdup_printf("https://accounts.google.com/o/oauth2/v2/auth?client_id=%s&redirect_uri=%s&response_type=code&scope=https%%3A%%2F%%2Fmail.google.com%%2F%%20email&code_challenge=%s&code_challenge_method=S256&state=%s&access_type=offline&prompt=consent", cid, eredir, challenge, state);
	fprintf(stderr, "Opening the browser for the Google sign-in...\n");
	{ char *argv[] = { "xdg-open", url, NULL }; g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL); }
	char *code = NULL; bool ok = false;
	GCancellable *cancel = g_cancellable_new(); guint to = g_timeout_add_seconds(240, (GSourceFunc)g_cancellable_cancel, cancel);
	GSocketConnection *conn = g_socket_listener_accept(ls, NULL, cancel, NULL);
	g_source_remove(to);
	if (conn) {
		GInputStream *in = g_io_stream_get_input_stream(G_IO_STREAM(conn)); char buf[4096]; gssize r = g_input_stream_read(in, buf, sizeof buf - 1, NULL, NULL);
		if (r > 0) { buf[r] = 0; char *q = strstr(buf, "code="); char *sp = strstr(buf, "state=");
			if (q && sp) { char *e = strpbrk(q, "& "); char *cs = g_strndup(q + 5, e ? (gsize)(e - q - 5) : strlen(q + 5)); code = g_uri_unescape_string(cs, NULL); g_free(cs);
				char *se = strpbrk(sp, "& "); char *sv = g_strndup(sp + 6, se ? (gsize)(se - sp - 6) : strlen(sp + 6)); if (strcmp(sv, state)) { g_free(code); code = NULL; } g_free(sv); } }
		const char *msg = code ? "<html><body style='font-family:Segoe UI,sans-serif;text-align:center;margin-top:80px'><h2>Windows Mail is connected.</h2><p>You can close this window.</p></body></html>" : "<html><body><h2>Sign-in was not completed.</h2></body></html>";
		char resp[900]; snprintf(resp, sizeof resp, "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\nContent-Length: %zu\r\n\r\n%s", strlen(msg), msg);
		g_output_stream_write_all(g_io_stream_get_output_stream(G_IO_STREAM(conn)), resp, strlen(resp), NULL, NULL, NULL); g_object_unref(conn);
	}
	if (code) {
		char *ecode = g_uri_escape_string(code, NULL, FALSE), *esec = g_uri_escape_string(csec, NULL, FALSE);
		char *post = g_strdup_printf("code=%s&client_id=%s&client_secret=%s&redirect_uri=%s&grant_type=authorization_code&code_verifier=%s", ecode, cid, esec, eredir, verifier);
		char *js = http("https://oauth2.googleapis.com/token", post, NULL);
		char *rt = json_str(js, "refresh_token"), *at = json_str(js, "access_token");
		if (rt && at) {
			char *ui = http("https://openidconnect.googleapis.com/v1/userinfo", NULL, at); char *mail = json_str(ui, "email");
			if (mail) { GError *ge = NULL; secret_password_store_sync(&SCHEMA, SECRET_COLLECTION_DEFAULT, "Wayhorn Mail (Google)", rt, NULL, &ge, "service", "wayhorn-mail-google", "account", mail, NULL);
				if (ge) { g_error_free(ge); if (file_store(mail, rt)) { account_add(mail); snprintf(email_out, n, "%s", mail); ok = true; } else set_err(err, en, "%s", "Could not save the sign-in: the keyring is locked and ~/.config/vista-shell is not writable."); }
				else { char *old = token_file(mail); g_unlink(old); g_free(old); account_add(mail); snprintf(email_out, n, "%s", mail); ok = true; } }
			else set_err(err, en, "%s", "Google did not return the account's address.");
			g_free(ui); g_free(mail);
		} else { char *m = json_str(js, "error_description"); set_err(err, en, "Google said: %s", m ? m : (js ? js : "no answer")); g_free(m); }
		g_free(rt); g_free(at); g_free(js); g_free(post); g_free(ecode); g_free(esec);
	} else if (!(err && err[0])) set_err(err, en, "%s", "The sign-in was cancelled or timed out.");
	g_free(code); g_free(url); g_free(eredir); g_free(redir); g_object_unref(ls); g_object_unref(cancel); g_free(verifier); g_free(challenge); g_free(state); g_free(cid); g_free(csec);
	return ok;
}

static struct { char email[160]; char tok[2100]; time_t exp; } cache[8]; static int ncache;

bool ma_google_token(const char *email, char *token, size_t n, char *err, size_t en) {
	for (int i = 0; i < ncache; i++) if (!strcmp(cache[i].email, email) && cache[i].exp > time(NULL) + 60) { snprintf(token, n, "%s", cache[i].tok); return true; }
	char *cid = NULL, *csec = NULL; if (!client(&cid, &csec)) { set_err(err, en, "Missing or invalid %s", "~/.config/vista-shell/mail-google.json"); return false; }
	GError *ge = NULL; char *rt = secret_password_lookup_sync(&SCHEMA, NULL, &ge, "service", "wayhorn-mail-google", "account", email, NULL);
	bool from_file = false; if (!rt) { rt = file_lookup(email); from_file = rt != NULL; }
	if (!rt) { set_err(err, en, "%s", "Not signed in: sign in to this account again."); g_free(cid); g_free(csec); if (ge) g_error_free(ge); return false; }
	char *esec = g_uri_escape_string(csec, NULL, FALSE), *ert = g_uri_escape_string(rt, NULL, FALSE);
	char *post = g_strdup_printf("client_id=%s&client_secret=%s&refresh_token=%s&grant_type=refresh_token", cid, esec, ert);
	char *js = http("https://oauth2.googleapis.com/token", post, NULL); char *at = json_str(js, "access_token"); double ex = json_num(js, "expires_in"); bool ok = false;
	if (at) { snprintf(token, n, "%s", at); int k = -1; for (int i = 0; i < ncache; i++) if (!strcmp(cache[i].email, email)) k = i; if (k < 0 && ncache < 8) k = ncache++; if (k >= 0) { snprintf(cache[k].email, sizeof cache[k].email, "%s", email); snprintf(cache[k].tok, sizeof cache[k].tok, "%s", at); cache[k].exp = time(NULL) + (time_t)ex; } ok = true; }
	else { char *m = json_str(js, "error_description"); set_err(err, en, "Google said: %s", m ? m : "no answer (offline?)"); g_free(m); }
	if (from_file) g_free(rt); else secret_password_free(rt); g_free(at); g_free(js); g_free(post); g_free(esec); g_free(ert); g_free(cid); g_free(csec);
	return ok;
}
