/* mailsend: builds an RFC 5322 message and sends it through Gmail's SMTP server (smtps://smtp.gmail.com:465) with the Google token. */
#ifndef MAILSEND_H
#define MAILSEND_H
#include <stdbool.h>
#include <stddef.h>

/* html (optional) makes the message multipart/alternative; inl lists picture files embedded as cid:pic<N>@wayhorn.
 * to / cc: address lists separated by commas or semicolons ("Name <a@b>" or "a@b"). subject and body are UTF-8. */
bool ms_send(const char *from, const char *to, const char *cc, const char *subject, const char *body, const char *html, const char *const *inl, int n_inl, const char *in_reply_to, const char *references,
	const char *token, const char *const *attach, int n_attach, char *err, size_t en);
/* the bare address of the first mailbox in a header value ("Name <a@b>" -> a@b); g_free the result */
char *ms_address(const char *s);

/* The Outbox: ms_send keeps every message here until Gmail has accepted it (token NULL = offline: queue only; it then returns true with an explanation in err). */
int   ms_outbox_ids(char ids[][80], int max);                 /* queued messages, newest first */
char *ms_outbox_raw(const char *id, size_t *len);             /* the raw message of a queued one (g_free) */
bool  ms_outbox_delete(const char *id);
int   ms_outbox_flush(const char *token, char *err, size_t en);   /* tries to send them all; returns how many went out */
/* Drafts: the message built like a sent one (no recipient needed), returned as raw MIME (g_free), and appended to an IMAP folder. */
char *ms_build_draft(const char *from, const char *to, const char *cc, const char *subject, const char *body, const char *html, const char *const *inl, int n_inl,
	const char *in_reply_to, const char *references, const char *const *attach, int n_attach, size_t *len);
bool  ms_append(const char *mailbox, const char *from, const char *token, const char *data, size_t len, char *err, size_t en);
#endif
