/* wayhorn-mailtest: command-line check of the Google sign-in and the IMAP connection (before the Windows Mail window exists).
 *   wayhorn-mailtest login          sign in with Google (opens the browser)
 *   wayhorn-mailtest inbox [EMAIL]  the newest 10 messages of the inbox (sender, subject, date)
 *   wayhorn-mailtest accounts */
#define _GNU_SOURCE
#include "mailauth.h"
#include <curl/curl.h>
#include <glib.h>
#include <stdio.h>
#include <string.h>

static size_t wcb(char *p, size_t s, size_t n, void *u) { g_string_append_len((GString *)u, p, s * n); return s * n; }

static char *imap(const char *email, const char *tok, const char *url, const char *cmd, long *rcode) {
	CURL *c = curl_easy_init(); GString *out = g_string_new(NULL);
	curl_easy_setopt(c, CURLOPT_URL, url); curl_easy_setopt(c, CURLOPT_USERNAME, email); curl_easy_setopt(c, CURLOPT_XOAUTH2_BEARER, tok);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, wcb); curl_easy_setopt(c, CURLOPT_WRITEDATA, out); curl_easy_setopt(c, CURLOPT_TIMEOUT, 40L);
	if (cmd) curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, cmd);
	CURLcode rc = curl_easy_perform(c); if (rcode) *rcode = rc; if (rc != CURLE_OK) fprintf(stderr, "imap: %s\n", curl_easy_strerror(rc));
	curl_easy_cleanup(c); return g_string_free(out, FALSE);
}

int main(int argc, char **argv) {
	char err[400] = "", email[160] = "", tok[2100];
	curl_global_init(CURL_GLOBAL_DEFAULT);
	if (argc > 1 && !strcmp(argv[1], "login")) { if (ma_google_login(email, sizeof email, err, sizeof err)) { printf("Signed in as %s\n", email); return 0; } fprintf(stderr, "Sign-in failed: %s\n", err); return 1; }
	if (argc > 1 && !strcmp(argv[1], "accounts")) { char a[16][160]; int n = ma_accounts(a, 16); for (int i = 0; i < n; i++) puts(a[i]); return 0; }
	if (argc > 1 && !strcmp(argv[1], "inbox")) {
		if (argc > 2) snprintf(email, sizeof email, "%s", argv[2]); else { char a[16][160]; if (ma_accounts(a, 16) < 1) { fprintf(stderr, "No account: run 'login' first.\n"); return 1; } snprintf(email, sizeof email, "%s", a[0]); }
		if (!ma_google_token(email, tok, sizeof tok, err, sizeof err)) { fprintf(stderr, "Token: %s\n", err); return 1; }
		long rc; char *st = imap(email, tok, "imaps://imap.gmail.com/INBOX", "STATUS INBOX (MESSAGES UNSEEN)", &rc); if (rc) return 1; printf("%s", st);
		int msgs = 0; const char *m = strstr(st, "MESSAGES"); if (m) msgs = atoi(m + 8); g_free(st); if (msgs < 1) { puts("(the inbox is empty)"); return 0; }
		int from = msgs > 10 ? msgs - 9 : 1;
		for (int i = msgs; i >= from; i--) {          /* one message at a time: libcurl hands back a fetched header block only this way */
			char url[200]; snprintf(url, sizeof url, "imaps://imap.gmail.com/INBOX/;MAILINDEX=%d;SECTION=HEADER.FIELDS%%20(FROM%%20SUBJECT%%20DATE)", i);
			char *r = imap(email, tok, url, NULL, &rc); printf("--- %d\n%s", i, r); g_free(r);
		}
		return 0;
	}
	fprintf(stderr, "usage: wayhorn-mailtest login | inbox [EMAIL] | accounts\n"); return 2;
}
