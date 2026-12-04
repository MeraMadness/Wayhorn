/* mailmime: just enough MIME for Wayhorn Mail's reading pane (no gmime): RFC 2047 headers, multipart, base64 / quoted-printable,
 * charset conversion to UTF-8, and a plain-text rendering of HTML mail. Results are g_malloc'ed UTF-8; free with g_free. */
#ifndef MAILMIME_H
#define MAILMIME_H
#include <stddef.h>

char *mm_header(const char *raw, const char *name);          /* a header's value, unfolded and RFC 2047-decoded; NULL when absent */
char *mm_decode_words(const char *s);                         /* decode =?charset?B|Q?...?= words inside a string */
char *mm_body_text(const char *raw, size_t n);                /* the readable text of a whole message (text/plain, else the HTML as text) */
int   mm_has_attachment(const char *raw, size_t n);           /* 1 when a part is an attachment */

struct mm_att { char name[200]; char mime[80]; size_t size; };
int   mm_attachments(const char *raw, size_t n, struct mm_att *out, int max);   /* the files attached to a message (names decoded); returns how many */
char *mm_attachment_data(const char *raw, size_t n, int index, size_t *len);     /* the decoded bytes of attachment INDEX (g_free), NULL when absent */

/* the reading pane's rich view: Pango markup of an HTML message plus its links (byte offsets into the text the markup renders to).
 * NULL when the message is plain text (use mm_body_text then). */
struct mm_link { size_t a, b; char url[512]; };
struct mm_img { size_t at; char url[512]; int w, h; int cid; };   /* a picture: U+FFFC sits at byte AT of the rendered text; url is a cid (without "cid:") or a web address */
char *mm_body_markup(const char *raw, size_t n, struct mm_link *links, int max, int *nlinks, struct mm_img *imgs, int maximg, int *nimgs, int *blocked, int allow_images);
char *mm_cid_data(const char *raw, size_t n, const char *cid, size_t *len);          /* the bytes of the inline part with that Content-ID (g_free) */
#endif
