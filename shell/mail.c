/* wayhorn-mail: Windows Mail for Wayhorn. Gmail over IMAP with the Google sign-in (mailauth.c); the layout follows Vista's Windows Mail:
 * menu bar with a search box, the blue toolbar, the folder tree, the message list, the preview header and the reading pane.
 * Reading only for now (no sending), the newest 50 messages of a folder. */
#define _GNU_SOURCE
#include <ctype.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <curl/curl.h>
#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <cairo/cairo-pdf.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include <xkbcommon/xkbcommon.h>

#include "mailauth.h"
#include "mailcache.h"
#include "mailcontacts.h"
#include "mailmime.h"
#include "mailsend.h"
#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

static struct { struct wl_display *dpy; struct wl_compositor *comp; struct wl_shm *shm; struct xdg_wm_base *wm; struct wl_seat *seat; struct wl_pointer *ptr; struct wl_keyboard *kb;
	struct wl_surface *surf; struct xdg_surface *xs; struct xdg_toplevel *top; int w, h; bool configured, running; } G = { .w = 1000, .h = 660, .running = true };
static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static const char *F, *FB;
static bool about_mode, about_hover_ok;                      /* wayhorn-mail --about: the About Windows Mail dialog */
static bool dirty = true;
static double px, py;

/* ---- layout ---- */
#define MENU_H 22
#define TB_Y 22
#define TB_H 30
#define PANE_Y 52
#define TREE_W 206
#define ROW_H 20
#define HDR_H 20
#define STATUS_H 22
#define PREV_HDR 41

/* ---- the account, folders, messages ---- */
#define MAXFOLD 48
struct folder { char name[64]; char path[160]; int icon; bool local; int depth; bool user; };
static int n_folders = 6; static volatile bool folder_gone;
static struct folder folders[MAXFOLD] = { { "Inbox", "INBOX", 7, false }, { "Outbox", "", 8, true }, { "Sent Items", "", 9, false }, { "Deleted Items", "", 10, false }, { "Drafts", "", 11, false }, { "Junk E-mail", "", 13, false } };
struct msg { int seq; char from[140], subj[260], date[24], mid[200]; time_t t; bool unread, att, flagged; };
#define MAXMSG 50
static struct msg msgs[MAXMSG]; static int n_msgs, total_msgs, unread_msgs;
static char email[160]; static int cur_folder, sel = -1; static double list_scroll, body_scroll;
static char *body_txt, body_from[200], body_to[200], body_subj[300], body_date[40], body_addr[200], body_cc[400], body_mid[200], body_refs[600];
static long psel_a = -1, psel_b = -1; static bool psel_drag;           /* the selection in the reading pane (byte offsets in the shown text) */
static char *body_mk; static struct mm_link body_links[64]; static int n_body_links; static double prev_ox, prev_oy, prev_w;     /* the rich view of an HTML message */
static char *body_raw; static size_t body_raw_n; static struct mm_att atts[16]; static int n_atts; static int hover_att = -1; static bool loading_list, loading_body; static char status_msg[200]; static uint64_t status_until;
static GMutex mu; static int efd; static int job_gen;          /* bumped by every new request: older answers are dropped */
static int hover_tb = -1, hover_row = -1, hover_tree = -1;
static int adrag = -1; static bool amoved; static double adx0, ady0;                         /* pressing an attachment: a click saves it, a drag out of the window hands it over as a file */
static int mdrag_row = -1, mdrag_over = -1; static bool mdrag_active; static double mdrag_x0, mdrag_y0;       /* dragging a message onto a folder */
static double att_x[16], att_w[16];
static void fmt_size(double b, char *o, size_t n);
static char search[80]; static bool search_focus;

static uint64_t now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000; }
static void say(const char *s) { snprintf(status_msg, sizeof status_msg, "%s", s); status_until = now_ms() + 4000; dirty = true; }

/* ---- IMAP through libcurl ---- */
static size_t wcb(char *p, size_t s, size_t n, void *u) { g_string_append_len((GString *)u, p, s * n); return s * n; }
static char *url_path(const char *path) { char *o = g_uri_escape_string(path, "/", FALSE); return o; }
static char *imap_url(const char *path, const char *tail) { char *e = url_path(path); char *u = g_strdup_printf("imaps://imap.gmail.com/%s%s", e, tail ? tail : ""); g_free(e); return u; }
static CURL *imap_open(const char *tok) {
	CURL *c = curl_easy_init(); curl_easy_setopt(c, CURLOPT_USERNAME, email); curl_easy_setopt(c, CURLOPT_XOAUTH2_BEARER, tok); curl_easy_setopt(c, CURLOPT_TIMEOUT, 60L); curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, wcb); return c;
}
static char *imap_get(CURL *c, const char *url, const char *cmd) {
	GString *out = g_string_new(NULL); curl_easy_setopt(c, CURLOPT_URL, url); curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, cmd); curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
	CURLcode rc = curl_easy_perform(c); if (rc != CURLE_OK) { g_string_free(out, TRUE); return NULL; } return g_string_free(out, FALSE);
}

static void parse_from(const char *raw, char *out, size_t n) {              /* "Name" <a@b>  ->  Name */
	char *s = g_strdup(raw); char *lt = strchr(s, '<'); if (lt && lt > s) { *lt = 0; g_strstrip(s); size_t l = strlen(s); if (l > 1 && s[0] == '"' && s[l - 1] == '"') { s[l - 1] = 0; memmove(s, s + 1, l); } }
	else if (lt) { char *gt = strchr(lt, '>'); if (gt) *gt = 0; memmove(s, lt + 1, strlen(lt)); }
	snprintf(out, n, "%s", s); g_free(s);
}
static void fmt_date(const char *raw, char *out, size_t n, time_t *tt) {
	struct tm tm; memset(&tm, 0, sizeof tm); const char *p = strchr(raw, ','); p = p ? p + 1 : raw; while (*p == ' ') p++;
	char *r = strptime(p, "%d %b %Y %H:%M:%S", &tm); time_t t = 0;
	if (r) { while (*r == ' ') r++; int sign = *r == '-' ? -1 : 1, off = 0; if (*r == '+' || *r == '-') off = sign * ((r[1] - '0') * 10 + (r[2] - '0')) * 3600 + sign * ((r[3] - '0') * 10 + (r[4] - '0')) * 60; t = timegm(&tm) - off; }
	*tt = t; struct tm lt; localtime_r(&t, &lt); strftime(out, n, "%d/%m/%Y %H:%M", &lt);
}

static void load_outbox(void);
static bool search_mode; static char search_q[160];             /* the list shows the results of a server search */
struct job { int gen, folder, seq; char path[160]; char mid[200], dest[160], destname[40]; bool unread, perm, empty; int fk; bool fv; };

/* IMAP folder names travel in modified UTF-7 ("Universit&AOA-"): decode for display, encode for the server */
static char *mutf7_decode(const char *s) {
	GString *o = g_string_new(NULL);
	for (const char *p = s; *p;) { if (*p != '&') { g_string_append_c(o, *p++); continue; } p++; if (*p == '-') { g_string_append_c(o, '&'); p++; continue; }
		GString *b = g_string_new(NULL); while (*p && *p != '-') { g_string_append_c(b, *p == ',' ? '/' : *p); p++; } if (*p == '-') p++; while (b->len % 4) g_string_append_c(b, '='); gsize n = 0; guchar *raw = g_base64_decode(b->str, &n); g_string_free(b, TRUE);
		for (gsize i = 0; i + 1 < n;) { gunichar u = (gunichar)(raw[i] << 8 | raw[i + 1]); i += 2; if (u >= 0xD800 && u < 0xDC00 && i + 1 < n) { gunichar l = (gunichar)(raw[i] << 8 | raw[i + 1]); i += 2; u = 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00); } g_string_append_unichar(o, u); } g_free(raw); }
	return g_string_free(o, FALSE);
}
static char *mutf7_encode(const char *s) {
	GString *o = g_string_new(NULL); GByteArray *u16 = g_byte_array_new(); const char *p = s;
#define FLUSH16 do { if (u16->len) { char *b = g_base64_encode(u16->data, u16->len); size_t k = strlen(b); while (k && b[k - 1] == '=') b[--k] = 0; for (char *c = b; *c; c++) if (*c == '/') *c = ','; g_string_append_printf(o, "&%s-", b); g_free(b); g_byte_array_set_size(u16, 0); } } while (0)
	while (*p) { gunichar u = g_utf8_get_char(p); p = g_utf8_next_char(p);
		if (u >= 0x20 && u <= 0x7e) { FLUSH16; if (u == '&') g_string_append(o, "&-"); else g_string_append_c(o, (char)u); }
		else { guint16 w[2]; int n = 1; if (u >= 0x10000) { u -= 0x10000; w[0] = (guint16)(0xD800 + (u >> 10)); w[1] = (guint16)(0xDC00 + (u & 0x3FF)); n = 2; } else w[0] = (guint16)u; for (int i = 0; i < n; i++) { guint8 hi = (guint8)(w[i] >> 8), lo = (guint8)(w[i] & 255); g_byte_array_append(u16, &hi, 1); g_byte_array_append(u16, &lo, 1); } } }
	FLUSH16;
#undef FLUSH16
	g_byte_array_free(u16, TRUE); return g_string_free(o, FALSE);
}
static void msg_to_mc(const struct msg *m, struct mc_msg *o) { memset(o, 0, sizeof *o); o->seq = m->seq; snprintf(o->from, sizeof o->from, "%s", m->from); snprintf(o->subj, sizeof o->subj, "%s", m->subj); snprintf(o->date, sizeof o->date, "%s", m->date); snprintf(o->mid, sizeof o->mid, "%s", m->mid); o->t = (long)m->t; o->unread = m->unread; o->att = m->att; o->flag = m->flagged; }

/* ---- pictures in a message: the ones inside it (cid:) show at once, web pictures only when the user asks ---- */
struct rimg { cairo_surface_t *surf; int w, h; };
static struct mm_img body_imgs[40]; static struct rimg rimgs[40]; static int n_body_imgs, body_blocked; static bool images_on;
static void rimgs_free(void) { for (int i = 0; i < 40; i++) { if (rimgs[i].surf) cairo_surface_destroy(rimgs[i].surf); rimgs[i] = (struct rimg){ 0 }; } n_body_imgs = 0; body_blocked = 0; images_on = false; }
static double ib_h(void) { return body_blocked > 0 && !images_on && !loading_body ? 22 : 0; }          /* the "pictures were blocked" bar */
static cairo_surface_t *surf_from_pixbuf(GdkPixbuf *pb, int *w, int *h) {
	*w = gdk_pixbuf_get_width(pb); *h = gdk_pixbuf_get_height(pb); if (*w < 1 || *h < 1 || (double)*w * *h > 25e6) return NULL; int ch = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb); const guchar *px = gdk_pixbuf_get_pixels(pb);
	cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, *w, *h); cairo_surface_flush(sf); uint8_t *d = cairo_image_surface_get_data(sf); int st = cairo_image_surface_get_stride(sf);
	for (int y = 0; y < *h; y++) for (int x = 0; x < *w; x++) { const guchar *q = px + (size_t)y * rs + (size_t)x * ch; uint32_t a = ch == 4 ? q[3] : 255; ((uint32_t *)(d + (size_t)y * st))[x] = a << 24 | (q[0] * a / 255) << 16 | (q[1] * a / 255) << 8 | (q[2] * a / 255); }
	cairo_surface_mark_dirty(sf); return sf;
}
static cairo_surface_t *decode_image(const char *data, size_t len, int *w, int *h) {
	GdkPixbufLoader *ld = gdk_pixbuf_loader_new(); GdkPixbuf *pb = NULL; bool ok = gdk_pixbuf_loader_write(ld, (const guchar *)data, len, NULL); gdk_pixbuf_loader_close(ld, NULL); if (ok) pb = gdk_pixbuf_loader_get_pixbuf(ld);
	cairo_surface_t *sf = pb ? surf_from_pixbuf(pb, w, h) : NULL; g_object_unref(ld); return sf;
}
struct gbuf { char *d; size_t n; };
static size_t gcb(char *p, size_t sz, size_t n, void *u) { struct gbuf *b = u; size_t k = sz * n; if (b->n + k > (4u << 20)) return 0; b->d = g_realloc(b->d, b->n + k); memcpy(b->d + b->n, p, k); b->n += k; return k; }
static bool private_host(const char *url) {                 /* never fetch from the user's own machine or network */
	if (getenv("WAYHORN_MAIL_ALLOW_PRIVATE")) return false;       /* tests only */
	GUri *u = g_uri_parse(url, G_URI_FLAGS_PARSE_RELAXED, NULL); if (!u) return true; const char *h = g_uri_get_host(u); bool bad = !h || !*h;
	if (!bad) { char *l = g_ascii_strdown(h, -1); if (!strcmp(l, "localhost") || g_str_has_suffix(l, ".local") || g_str_has_suffix(l, ".localhost") || g_str_has_suffix(l, ".internal")) bad = true; g_free(l);
		GInetAddress *a = g_hostname_is_ip_address(h) ? g_inet_address_new_from_string(h) : NULL; if (a) { if (g_inet_address_get_is_loopback(a) || g_inet_address_get_is_link_local(a) || g_inet_address_get_is_site_local(a) || g_inet_address_get_is_any(a) || g_inet_address_get_is_multicast(a)) bad = true; g_object_unref(a); } }
	g_uri_unref(u); return bad;
}
static char *http_get(const char *url, size_t *len) {
	if (private_host(url)) return NULL; struct gbuf b = { NULL, 0 }; CURL *c = curl_easy_init(); curl_easy_setopt(c, CURLOPT_URL, url); curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L); curl_easy_setopt(c, CURLOPT_MAXREDIRS, 4L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 12L); curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L); curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L); curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, gcb); curl_easy_setopt(c, CURLOPT_WRITEDATA, &b);
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https"); curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "http,https"); curl_easy_setopt(c, CURLOPT_USERAGENT, "Mozilla/5.0 (X11; Linux x86_64) Wayhorn-Mail");
	CURLcode r = curl_easy_perform(c); long code = 0; curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code); curl_easy_cleanup(c);
	if (r != CURLE_OK || code >= 400 || !b.n) { g_free(b.d); return NULL; } *len = b.n; return b.d;
}
static void load_imgs(const char *raw, const struct mm_img *im, int n, struct rimg *out) {
	for (int i = 0; i < n; i++) { size_t len = 0; char *d = im[i].cid ? mm_cid_data(raw, strlen(raw), im[i].url, &len) : http_get(im[i].url, &len); if (!d) continue; out[i].surf = decode_image(d, len, &out[i].w, &out[i].h); g_free(d); }
}

static void *list_thread(void *arg) {
	struct job *j = arg; char tok[2100], err[200]; char *p = NULL;
	if (!ma_google_token(email, tok, sizeof tok, err, sizeof err)) { g_mutex_lock(&mu); if (j->gen == job_gen) { loading_list = false; snprintf(status_msg, sizeof status_msg, "%s", err); status_until = now_ms() + 8000; } g_mutex_unlock(&mu); uint64_t one = 1; if (write(efd, &one, 8)) {} g_free(j); return NULL; }
	CURL *c = imap_open(tok); char *url = imap_url(j->path, NULL);
	char *st = imap_get(c, url, "STATUS INBOX (MESSAGES)"); (void)st; g_free(st);
	char cmd[260]; snprintf(cmd, sizeof cmd, "STATUS \"%s\" (MESSAGES UNSEEN)", j->path);
	st = imap_get(c, url, cmd); int total = 0, unseen = 0; if (st) { const char *m = strstr(st, "MESSAGES"); if (m) total = atoi(m + 8); const char *u2 = strstr(st, "UNSEEN"); if (u2) unseen = atoi(u2 + 6); g_free(st); }
	char *un = imap_get(c, url, "SEARCH UNSEEN"); GHashTable *unseen_set = g_hash_table_new(g_direct_hash, g_direct_equal); GHashTable *flag_set = g_hash_table_new(g_direct_hash, g_direct_equal);
	{ char *fl = imap_get(c, url, "SEARCH FLAGGED"); if (fl) { const char *q = strstr(fl, "SEARCH"); if (q) { q += 6; while (*q) { while (*q && !isdigit((unsigned char)*q)) q++; if (!*q) break; g_hash_table_add(flag_set, GINT_TO_POINTER(atoi(q))); while (isdigit((unsigned char)*q)) q++; } } g_free(fl); } }
	if (un) { const char *q = strstr(un, "SEARCH"); if (q) { q += 6; while (*q) { while (*q && !isdigit((unsigned char)*q)) q++; if (!*q) break; g_hash_table_add(unseen_set, GINT_TO_POINTER(atoi(q))); while (isdigit((unsigned char)*q)) q++; } } g_free(un); }
	int from = total > MAXMSG ? total - MAXMSG + 1 : 1; bool inc = false; int newest = 0; char nmid[200] = "";
	g_mutex_lock(&mu); if (j->gen == job_gen && n_msgs > 0) { newest = msgs[0].seq; snprintf(nmid, sizeof nmid, "%s", msgs[0].mid); } g_mutex_unlock(&mu);
	if (newest > 0 && newest <= total && nmid[0] && total - newest < MAXMSG - 5) {          /* the list on screen came from the cache: if its newest message is still where it was, only the newer ones need downloading */
		char tl[160]; snprintf(tl, sizeof tl, "/;MAILINDEX=%d;SECTION=HEADER.FIELDS%%20(MESSAGE-ID)", newest); char *uu = imap_url(j->path, tl); char *hh = imap_get(c, uu, NULL); g_free(uu); char *mm = hh ? mm_header(hh, "Message-ID") : NULL; inc = mm && !strcmp(mm, nmid); g_free(mm); g_free(hh); }
	struct msg nw[MAXMSG]; int nn = 0;
	g_mutex_lock(&mu); if (j->gen == job_gen) { total_msgs = total; unread_msgs = unseen; if (!inc) n_msgs = 0; } g_mutex_unlock(&mu);
	int lo = inc ? newest + 1 : from;
	for (int i = total; i >= lo && i >= 1; i--) {
		g_mutex_lock(&mu); bool stale = j->gen != job_gen; g_mutex_unlock(&mu); if (stale) break;
		char tail[160]; snprintf(tail, sizeof tail, "/;MAILINDEX=%d;SECTION=HEADER.FIELDS%%20(FROM%%20TO%%20CC%%20SUBJECT%%20DATE%%20CONTENT-TYPE%%20MESSAGE-ID)", i);
		char *u3 = imap_url(j->path, tail); char *hd = imap_get(c, u3, NULL); g_free(u3); if (!hd) continue;
		struct msg m; memset(&m, 0, sizeof m); m.seq = i; m.unread = g_hash_table_contains(unseen_set, GINT_TO_POINTER(i)); m.flagged = g_hash_table_contains(flag_set, GINT_TO_POINTER(i));
		char *mi = mm_header(hd, "Message-ID"); if (mi) snprintf(m.mid, sizeof m.mid, "%s", mi); g_free(mi);
		char *fr = mm_header(hd, "From"), *su = mm_header(hd, "Subject"), *da = mm_header(hd, "Date"), *ct = mm_header(hd, "Content-Type");
		parse_from(fr ? fr : "", m.from, sizeof m.from); snprintf(m.subj, sizeof m.subj, "%s", su ? su : "(no subject)"); if (da) fmt_date(da, m.date, sizeof m.date, &m.t); m.att = ct && !g_ascii_strncasecmp(ct, "multipart/mixed", 15);
		{ bool sent = folders[2].path[0] && !strcmp(j->path, folders[2].path); if (sent) { char *to = mm_header(hd, "To"), *cc = mm_header(hd, "Cc"); mc_add(to, 3); mc_add(cc, 3); g_free(to); g_free(cc); } else mc_add(fr, 1); }
		g_free(fr); g_free(su); g_free(da); g_free(ct); g_free(hd);
		if (inc) { if (nn < MAXMSG) nw[nn++] = m; } else { g_mutex_lock(&mu); if (j->gen == job_gen && n_msgs < MAXMSG) msgs[n_msgs++] = m; g_mutex_unlock(&mu); }
		if ((total - i) % 4 == 0) { uint64_t one = 1; if (write(efd, &one, 8)) {} }
	}
	g_mutex_lock(&mu);
	if (j->gen == job_gen && inc) { int keep = n_msgs; if (nn + keep > MAXMSG) keep = MAXMSG - nn; memmove(&msgs[nn], &msgs[0], sizeof(struct msg) * (size_t)keep); memcpy(msgs, nw, sizeof(struct msg) * (size_t)nn); n_msgs = nn + keep; if (sel >= 0) { sel += nn; if (sel >= n_msgs) sel = -1; }
		for (int k = 0; k < n_msgs; k++) { msgs[k].unread = g_hash_table_contains(unseen_set, GINT_TO_POINTER(msgs[k].seq)); msgs[k].flagged = g_hash_table_contains(flag_set, GINT_TO_POINTER(msgs[k].seq)); } }
	bool fresh = j->gen == job_gen; struct msg snap[MAXMSG]; int sn = n_msgs; memcpy(snap, msgs, sizeof(struct msg) * (size_t)sn); g_mutex_unlock(&mu);
	mc_save();
	if (fresh) { struct mc_msg cm[MAXMSG]; for (int k = 0; k < sn; k++) msg_to_mc(&snap[k], &cm[k]); mcache_save_list(email, j->path, cm, sn, total, unseen);
		for (int k = 0; k < sn && k < 20; k++) {                  /* read messages are fetched ahead (an unread one would be marked as read by the download) */
			if (snap[k].unread || !snap[k].mid[0] || mcache_has_body(email, snap[k].mid)) continue; g_mutex_lock(&mu); bool st2 = j->gen != job_gen; g_mutex_unlock(&mu); if (st2) break;
			char tl[160]; snprintf(tl, sizeof tl, "/;MAILINDEX=%d", snap[k].seq); char *uu = imap_url(j->path, tl); char *raw = imap_get(c, uu, NULL); g_free(uu);
			if (raw) { char *mm = mm_header(raw, "Message-ID"); if (mm && !strcmp(mm, snap[k].mid)) mcache_put_body(email, snap[k].mid, raw, strlen(raw)); g_free(mm); g_free(raw); } } }
	g_hash_table_destroy(unseen_set); g_free(url); curl_easy_cleanup(c); g_free(p);
	g_mutex_lock(&mu); if (j->gen == job_gen) loading_list = false; g_mutex_unlock(&mu); uint64_t one = 1; if (write(efd, &one, 8)) {}
	g_free(j); return NULL;
}

static int resolve_seq(CURL *c, const char *path, int seq, const char *mid) {   /* the message's current number: the one we have if it still holds that Message-ID, else found by searching for it */
	if (!mid || !*mid) return 0; char tl[160]; snprintf(tl, sizeof tl, "/;MAILINDEX=%d;SECTION=HEADER.FIELDS%%20(MESSAGE-ID)", seq); char *u = imap_url(path, tl); char *hd = imap_get(c, u, NULL); g_free(u); char *mi = hd ? mm_header(hd, "Message-ID") : NULL; bool same = mi && !strcmp(mi, mid); g_free(mi); g_free(hd); if (same) return seq;
	char *base = imap_url(path, NULL); char cmd[400]; snprintf(cmd, sizeof cmd, "SEARCH HEADER Message-ID \"%s\"", mid); char *r = imap_get(c, base, cmd); int found = 0; if (r) { const char *q = strstr(r, "SEARCH"); if (q) { q += 6; while (*q && !isdigit((unsigned char)*q)) q++; if (isdigit((unsigned char)*q)) found = atoi(q); } g_free(r); } g_free(base); return found;
}
static void mark_seen(struct job *j) {                       /* a message shown from the cache is marked as read on the server afterwards */
	char tok[2100], err[200]; if (!ma_google_token(email, tok, sizeof tok, err, sizeof err)) return; CURL *c = imap_open(tok); char tl[160]; snprintf(tl, sizeof tl, "/;MAILINDEX=%d;SECTION=HEADER.FIELDS%%20(MESSAGE-ID)", j->seq); char *u = imap_url(j->path, tl); char *hd = imap_get(c, u, NULL); g_free(u); char *mi = hd ? mm_header(hd, "Message-ID") : NULL;
	int rs = resolve_seq(c, j->path, j->seq, j->mid); if (rs > 0) { char cmd[80]; snprintf(cmd, sizeof cmd, "STORE %d +FLAGS (\\Seen)", rs); char *base = imap_url(j->path, NULL); char *r1 = imap_get(c, base, cmd); g_free(r1); g_free(base); } g_free(mi); g_free(hd); curl_easy_cleanup(c);
}
static void *body_thread(void *arg) {
	struct job *j = arg; char tok[2100], err[200]; char *text = NULL, *to = NULL, *rp = NULL, *fr = NULL, *cc = NULL, *mi = NULL, *rf = NULL, *raw_keep = NULL; struct mm_att tmpatt[16]; int natt = 0; char *mk = NULL; struct mm_link tl[64]; int ntl = 0; struct mm_img ti[40]; struct rimg tri[40]; int nti = 0, blk = 0; memset(tri, 0, sizeof tri); size_t clen = 0; char *craw = mcache_get_body(email, j->mid, &clen); bool cached = craw != NULL; int ok = cached ? 1 : ma_google_token(email, tok, sizeof tok, err, sizeof err);
	if (ok) {
		char *raw = cached ? craw : NULL;
		if (!cached) { CURL *c = imap_open(tok); char tail[64]; snprintf(tail, sizeof tail, "/;MAILINDEX=%d", j->seq); char *u = imap_url(j->path, tail); raw = imap_get(c, u, NULL); g_free(u); curl_easy_cleanup(c); if (raw) mcache_put_body(email, j->mid, raw, strlen(raw)); }
		{ const char *tm = getenv("WAYHORN_MAIL_TESTMSG"); if (tm) { g_free(raw); raw = NULL; g_file_get_contents(tm, &raw, NULL, NULL); } }       /* tests: show this file instead of the message */
		if (raw) { natt = mm_attachments(raw, strlen(raw), tmpatt, 16); raw_keep = raw; raw = NULL; text = mm_body_text(raw_keep, strlen(raw_keep)); mk = mm_body_markup(raw_keep, strlen(raw_keep), tl, 64, &ntl, ti, 40, &nti, &blk, 0); if (nti) load_imgs(raw_keep, ti, nti, tri); { const char *dbg = getenv("WAYHORN_MAIL_DEBUG_BODY"); if (dbg && mk) g_file_set_contents(dbg, mk, -1, NULL); }       /* tests */
		if (mk && !pango_parse_markup(mk, -1, 0, NULL, NULL, NULL, NULL)) { g_free(mk); mk = NULL; ntl = 0; } to = mm_header(raw_keep, "To"); rp = mm_header(raw_keep, "Reply-To"); fr = mm_header(raw_keep, "From"); cc = mm_header(raw_keep, "Cc"); mi = mm_header(raw_keep, "Message-ID"); rf = mm_header(raw_keep, "References"); } else text = g_strdup("(The message could not be downloaded.)");
	} else text = g_strdup(err);
	g_mutex_lock(&mu);
	if (j->gen == job_gen || 1) { if (j->seq == (sel >= 0 && sel < n_msgs ? msgs[sel].seq : -1)) { rimgs_free(); memcpy(body_imgs, ti, sizeof ti); n_body_imgs = nti; memcpy(rimgs, tri, sizeof tri); memset(tri, 0, sizeof tri); body_blocked = blk; images_on = false; g_free(body_txt); body_txt = text; text = NULL; g_free(body_mk); body_mk = mk; mk = NULL; n_body_links = ntl; memcpy(body_links, tl, sizeof tl); g_free(body_raw); body_raw = raw_keep; raw_keep = NULL; body_raw_n = body_raw ? strlen(body_raw) : 0; n_atts = natt; memcpy(atts, tmpatt, sizeof tmpatt); snprintf(body_to, sizeof body_to, "%s", to ? to : ""); { char *a = ms_address(rp && *rp ? rp : fr ? fr : ""); snprintf(body_addr, sizeof body_addr, "%s", a); g_free(a); } snprintf(body_cc, sizeof body_cc, "%s", cc ? cc : ""); snprintf(body_mid, sizeof body_mid, "%s", mi ? mi : ""); snprintf(body_refs, sizeof body_refs, "%s", rf ? rf : ""); loading_body = false; body_scroll = 0; } }
	g_mutex_unlock(&mu); g_free(text); g_free(to); g_free(rp); g_free(fr); g_free(cc); g_free(mi); g_free(rf); g_free(raw_keep); g_free(mk); for (int i = 0; i < 40; i++) if (tri[i].surf) cairo_surface_destroy(tri[i].surf); uint64_t one = 1; if (write(efd, &one, 8)) {}
	if (cached && j->unread) mark_seen(j);
	g_free(j); return NULL;
}

static void start_thread(void *(*fn)(void *), struct job *j) { pthread_t th; if (pthread_create(&th, NULL, fn, j) == 0) pthread_detach(th); else g_free(j); }

static void load_folder(int f) {
	search_mode = false; cur_folder = f; sel = -1; list_scroll = 0; body_scroll = 0; psel_a = psel_b = -1; rimgs_free(); g_free(body_txt); body_txt = NULL; g_free(body_mk); body_mk = NULL; n_body_links = 0; body_subj[0] = body_from[0] = body_to[0] = body_date[0] = 0;
	g_mutex_lock(&mu); n_msgs = 0; total_msgs = unread_msgs = 0; int g = ++job_gen;
	if (!folders[f].local && folders[f].path[0] && email[0]) { struct mc_msg cm[MAXMSG]; int tot = 0, uns = 0; int cn = mcache_load_list(email, folders[f].path, cm, MAXMSG, &tot, &uns);
		for (int k = 0; k < cn; k++) { struct msg *m = &msgs[k]; memset(m, 0, sizeof *m); m->seq = cm[k].seq; snprintf(m->from, sizeof m->from, "%s", cm[k].from); snprintf(m->subj, sizeof m->subj, "%s", cm[k].subj); snprintf(m->date, sizeof m->date, "%s", cm[k].date); snprintf(m->mid, sizeof m->mid, "%s", cm[k].mid); m->t = (time_t)cm[k].t; m->unread = cm[k].unread; m->att = cm[k].att; m->flagged = cm[k].flag; }
		n_msgs = cn; total_msgs = tot; unread_msgs = uns; }
	g_mutex_unlock(&mu);
	if (folders[f].local) { loading_list = false; if (f == 1) load_outbox(); dirty = true; return; }
	if (!folders[f].path[0]) { loading_list = false; dirty = true; return; }
	loading_list = true; struct job *j = g_new0(struct job, 1); j->gen = g; j->folder = f; snprintf(j->path, sizeof j->path, "%s", folders[f].path); start_thread(list_thread, j); dirty = true;
}

/* the Outbox is local: one file per queued message */
static int outbox_count; static volatile bool outbox_reload;
static void load_outbox(void) {
	char ids[64][80]; int n = ms_outbox_ids(ids, 64); g_mutex_lock(&mu); n_msgs = 0;
	for (int i = 0; i < n && n_msgs < MAXMSG; i++) { size_t len = 0; char *raw = ms_outbox_raw(ids[i], &len); if (!raw) continue; struct msg m; memset(&m, 0, sizeof m); m.seq = i + 1; snprintf(m.mid, sizeof m.mid, "%s", ids[i]);
		char *to = mm_header(raw, "To"), *su = mm_header(raw, "Subject"), *da = mm_header(raw, "Date"); parse_from(to ? to : "", m.from, sizeof m.from); snprintf(m.subj, sizeof m.subj, "%s", su && *su ? su : "(no subject)"); if (da) fmt_date(da, m.date, sizeof m.date, &m.t);
		g_free(to); g_free(su); g_free(da); g_free(raw); msgs[n_msgs++] = m; }
	total_msgs = n_msgs; unread_msgs = 0; outbox_count = n_msgs; g_mutex_unlock(&mu); dirty = true;
}
static void open_local(int i) {                              /* a queued message: read from its file, no network */
	g_mutex_lock(&mu); if (i < 0 || i >= n_msgs) { g_mutex_unlock(&mu); return; } sel = i; struct msg m = msgs[i]; g_mutex_unlock(&mu); size_t len = 0; char *raw = ms_outbox_raw(m.mid, &len); if (!raw) return;
	g_mutex_lock(&mu); psel_a = psel_b = -1; rimgs_free(); g_free(body_txt); body_txt = mm_body_text(raw, len); g_free(body_mk); body_mk = NULL; n_body_links = 0; g_free(body_raw); body_raw = raw; body_raw_n = len; n_atts = mm_attachments(raw, len, atts, 16);
	char *to = mm_header(raw, "To"), *cc = mm_header(raw, "Cc"); snprintf(body_to, sizeof body_to, "%s", to ? to : ""); snprintf(body_cc, sizeof body_cc, "%s", cc ? cc : ""); g_free(to); g_free(cc); body_addr[0] = 0; body_mid[0] = body_refs[0] = 0;
	snprintf(body_from, sizeof body_from, "%s", email); snprintf(body_subj, sizeof body_subj, "%s", m.subj); snprintf(body_date, sizeof body_date, "%s", m.date); loading_body = false; body_scroll = 0; g_mutex_unlock(&mu); dirty = true;
}
static void open_msg(int i) {
	if (folders[cur_folder].local) { open_local(i); return; }
	g_mutex_lock(&mu); if (i < 0 || i >= n_msgs) { g_mutex_unlock(&mu); return; }
	sel = i; struct msg m = msgs[i]; if (msgs[i].unread) { msgs[i].unread = false; if (unread_msgs > 0) unread_msgs--; }
	psel_a = psel_b = -1; rimgs_free(); g_free(body_txt); body_txt = NULL; g_free(body_mk); body_mk = NULL; n_body_links = 0; g_free(body_raw); body_raw = NULL; n_atts = 0; loading_body = true; body_scroll = 0; snprintf(body_from, sizeof body_from, "%s", m.from); snprintf(body_subj, sizeof body_subj, "%s", m.subj); snprintf(body_date, sizeof body_date, "%s", m.date); body_to[0] = 0; int g = job_gen; g_mutex_unlock(&mu);
	struct job *j = g_new0(struct job, 1); j->gen = g; j->seq = m.seq; j->unread = m.unread; snprintf(j->mid, sizeof j->mid, "%s", m.mid); snprintf(j->path, sizeof j->path, "%s", folders[cur_folder].path); start_thread(body_thread, j); dirty = true;
}

static void *images_thread(void *arg) {                     /* "Click here to download pictures" */
	struct job *j = arg; g_mutex_lock(&mu); char *raw = (j->seq == (sel >= 0 && sel < n_msgs ? msgs[sel].seq : -1) && body_raw) ? g_strdup(body_raw) : NULL; g_mutex_unlock(&mu);
	if (raw) { struct mm_link tl[64]; struct mm_img ti[40]; struct rimg tri[40]; int ntl = 0, nti = 0, blk = 0; memset(tri, 0, sizeof tri);
		char *mk = mm_body_markup(raw, strlen(raw), tl, 64, &ntl, ti, 40, &nti, &blk, 1); if (mk && !pango_parse_markup(mk, -1, 0, NULL, NULL, NULL, NULL)) { g_free(mk); mk = NULL; }
		if (mk) { load_imgs(raw, ti, nti, tri); g_mutex_lock(&mu);
			if (j->seq == (sel >= 0 && sel < n_msgs ? msgs[sel].seq : -1)) { rimgs_free(); memcpy(body_imgs, ti, sizeof ti); n_body_imgs = nti; memcpy(rimgs, tri, sizeof tri); memset(tri, 0, sizeof tri); body_blocked = 0; images_on = true; g_free(body_mk); body_mk = mk; mk = NULL; n_body_links = ntl; memcpy(body_links, tl, sizeof tl); }
			g_mutex_unlock(&mu); }
		g_free(mk); for (int i = 0; i < 40; i++) if (tri[i].surf) cairo_surface_destroy(tri[i].surf); g_free(raw); }
	uint64_t one = 1; if (write(efd, &one, 8)) {} g_free(j); return NULL;
}

/* the special folders are found by their IMAP attributes (Gmail names them in the account's language) */
static void *folders_thread(void *arg) {
	(void)arg; char tok[2100], err[200]; if (!ma_google_token(email, tok, sizeof tok, err, sizeof err)) return NULL;
	CURL *c = imap_open(tok); char *r = imap_get(c, "imaps://imap.gmail.com/", "LIST \"\" \"*\""); curl_easy_cleanup(c); struct folder ufold[40]; int ucount = 0;
	if (r) { char **ls = g_strsplit(r, "\n", -1);
		for (int i = 0; ls[i]; i++) { const char *a = strstr(ls[i], "(\\"); const char *q = strrchr(ls[i], '"'); if (!a || !q) continue;
			char *l = g_strdup(ls[i]); l[strcspn(l, "\r")] = 0; char *e = l + strlen(l) - 1; if (*e != '"') { g_free(l); continue; } *e = 0; char *b = strrchr(l, '"'); if (!b) { g_free(l); continue; } b++;
			int idx = strstr(ls[i], "\\Sent") ? 2 : strstr(ls[i], "\\Trash") ? 3 : strstr(ls[i], "\\Drafts") ? 4 : strstr(ls[i], "\\Junk") ? 5 : -1;
			if (idx > 0) { g_mutex_lock(&mu); snprintf(folders[idx].path, sizeof folders[idx].path, "%s", b); g_mutex_unlock(&mu); }
			else { char attrs[200]; const char *ae = strchr(a, ')'); snprintf(attrs, sizeof attrs, "%.*s", ae ? (int)(ae - a) : 0, a); bool all = strstr(attrs, "\\All") != NULL;
				if (!strstr(attrs, "\\Noselect") && !strstr(attrs, "\\NonExistent") && strcmp(b, "INBOX") && (all || strncmp(b, "[Gmail]", 7)) && strncmp(b, "[Google Mail]", 13) && !strstr(attrs, "\\Flagged") && !strstr(attrs, "\\Important") && ucount < 40) {
					struct folder *f = &ufold[ucount++]; memset(f, 0, sizeof *f); snprintf(f->path, sizeof f->path, "%s", b); const char *leaf = strrchr(b, '/'); char *dn = mutf7_decode(all ? "All Mail" : leaf ? leaf + 1 : b); snprintf(f->name, sizeof f->name, "%s", dn); g_free(dn);
					f->icon = all ? 20 : 6; f->user = !all; for (const char *c = b; *c; c++) if (*c == '/') f->depth++; if (all) f->depth = 0; } }
			g_free(l); }
		g_strfreev(ls); g_free(r);
		for (int a = 0; a < ucount; a++) for (int b2 = a + 1; b2 < ucount; b2++) { char *ka = mutf7_decode(ufold[a].path), *kb = mutf7_decode(ufold[b2].path); bool all_a = !ufold[a].user, all_b = !ufold[b2].user; int cmp = all_a != all_b ? (all_a ? 1 : -1) : g_utf8_collate(ka, kb); if (cmp > 0) { struct folder t = ufold[a]; ufold[a] = ufold[b2]; ufold[b2] = t; } g_free(ka); g_free(kb); }
		g_mutex_lock(&mu); char curpath[160]; snprintf(curpath, sizeof curpath, "%s", folders[cur_folder].path); bool curuser = cur_folder >= 6; for (int a = 0; a < ucount; a++) folders[6 + a] = ufold[a]; n_folders = 6 + ucount;
		if (curuser) { int found = -1; for (int a = 6; a < n_folders; a++) if (!strcmp(folders[a].path, curpath)) found = a; if (found >= 0) cur_folder = found; else { cur_folder = 0; folder_gone = true; } } g_mutex_unlock(&mu); }
	if (!mc_fresh() && folders[2].path[0]) {                     /* learn the people you write to from the newest sent mail */
		CURL *c2 = imap_open(tok); char *u0 = imap_url(folders[2].path, NULL); char cmd[260]; snprintf(cmd, sizeof cmd, "STATUS \"%s\" (MESSAGES)", folders[2].path); char *st = imap_get(c2, u0, cmd); int total = 0; if (st) { const char *m = strstr(st, "MESSAGES"); if (m) total = atoi(m + 8); g_free(st); } g_free(u0);
		for (int i = total; i > total - 40 && i >= 1; i--) { char tail[200]; snprintf(tail, sizeof tail, "/;MAILINDEX=%d;SECTION=HEADER.FIELDS%%20(TO%%20CC)", i); char *u3 = imap_url(folders[2].path, tail); char *hd = imap_get(c2, u3, NULL); g_free(u3); if (!hd) continue; char *to = mm_header(hd, "To"), *cc = mm_header(hd, "Cc"); mc_add(to, 3); mc_add(cc, 3); g_free(to); g_free(cc); g_free(hd); }
		curl_easy_cleanup(c2); mc_save(); }
	uint64_t one = 1; if (write(efd, &one, 8)) {} return NULL;
}

/* ---- drawing ---- */
static void col(cairo_t *cr, int r, int g, int b, double a) { cairo_set_source_rgba(cr, r / 255., g / 255., b / 255., a); }
static void text(cairo_t *cr, const char *t, double x, double y, double w, int al, int r, int g, int b) { ui_text(cr, F, t ? t : "", x, y, w, al, r / 255., g / 255., b / 255., 1, false); }
static void textb(cairo_t *cr, const char *t, double x, double y, double w, int al, int r, int g, int b) { ui_text(cr, FB, t ? t : "", x, y, w, al, r / 255., g / 255., b / 255., 1, false); }
static cairo_surface_t *strip(const char *name) {
	static struct { char n[16]; cairo_surface_t *s; } c[10]; static int nc;
	for (int i = 0; i < nc; i++) if (!strcmp(c[i].n, name)) return c[i].s;
	char p[900]; snprintf(p, sizeof p, "%s/mail/%s.png", ui_assets_dir(), name); cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); s = NULL; } if (nc < 10) { snprintf(c[nc].n, sizeof c[nc].n, "%s", name); c[nc++].s = s; } return s;
}
static void icon(cairo_t *cr, const char *name, int idx, double x, double y, double alpha) {
	cairo_surface_t *s = strip(name); if (!s) return; cairo_save(cr); cairo_rectangle(cr, x, y, 16, 16); cairo_clip(cr); cairo_set_source_surface(cr, s, x - idx * 16, y); cairo_paint_with_alpha(cr, alpha); cairo_restore(cr);
}
static void rrect(cairo_t *cr, double x, double y, double w, double h, double r) { cairo_new_sub_path(cr); cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2); cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2); cairo_close_path(cr); }

struct tbitem { const char *label; int ic; int w; bool en; bool menu; };
static const struct tbitem TB[] = { { "Create Mail", 22, 112, true, true }, { "Reply", 9, 66, true, false }, { "Reply All", 10, 86, true, false }, { "Forward", 47, 84, true, false }, { NULL, 0, 8, 0, 0 },
	{ NULL, 29, 26, true, false }, { NULL, 5, 26, true, false }, { NULL, 0, 8, 0, 0 }, { "Send/Receive", 38, 122, true, true } };
static double tb_x(int i) { double x = 4; for (int k = 0; k < i; k++) x += TB[k].w; return x; }

static int list_h(void) { return (int)((G.h - PANE_Y - STATUS_H) * 0.48); }

/* the toolbar buttons, from the icon and text positions of the VM's toolbar; 6 and 8 are only drawn, they do nothing yet */
static const double TBX[11][2] = { { 3, 115 }, { 117, 171 }, { 172, 248 }, { 249, 322 }, { 329, 357 }, { 358, 382 }, { 0, 0 }, { 389, 514 }, { 519, 545 }, { 547, 572 }, { 574, 612 } };
/* hot and pressed toolbar buttons: the face gradient is the one measured in the VM; the icons and text of the real toolbar stay on top of it */
static cairo_surface_t *tb_content_of(cairo_surface_t *src) {
	static struct { cairo_surface_t *s, *c; } cache[4]; static int nc; if (!src) return NULL; for (int i = 0; i < nc; i++) if (cache[i].s == src) return cache[i].c; if (nc >= 4) return NULL;
	int w = cairo_image_surface_get_width(src), h = cairo_image_surface_get_height(src), ss = cairo_image_surface_get_stride(src); cairo_surface_flush(src); const unsigned char *sd = cairo_image_surface_get_data(src);
	cairo_surface_t *c = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); unsigned char *dd = cairo_image_surface_get_data(c); int ds = cairo_image_surface_get_stride(c);
	for (int y = 0; y < h; y++) { int hist[3][256]; memset(hist, 0, sizeof hist); for (int x = 0; x < w; x++) for (int k = 0; k < 3; k++) hist[k][sd[y * ss + x * 4 + k]]++;
		int bg[3]; for (int k = 0; k < 3; k++) { int best = 0; for (int v = 0; v < 256; v++) if (hist[k][v] > hist[k][best]) best = v; bg[k] = best; }       /* the row's background: its most common colour */
		for (int x = 0; x < w; x++) { const unsigned char *px_ = sd + y * ss + x * 4; int d = 0; for (int k = 0; k < 3; k++) { int df = abs(px_[k] - bg[k]); if (df > d) d = df; }
			double a = d < 8 ? 0 : d > 70 ? 1 : (d - 8) / 62.0; unsigned char *o = dd + y * ds + x * 4; for (int k = 0; k < 3; k++) o[k] = (unsigned char)(px_[k] * a + 0.5); o[3] = (unsigned char)(a * 255 + 0.5); } }
	cairo_surface_mark_dirty(c); cache[nc].s = src; cache[nc].c = c; nc++; return c;
}
static void tb_face(cairo_t *cr, double y, double h, bool pressed) {
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + h);
	static const double H[][4] = { { 0, 186, 209, 235 }, { .043, 160, 190, 227 }, { .13, 128, 165, 209 }, { .22, 104, 142, 191 }, { .30, 90, 129, 177 }, { .39, 86, 121, 168 }, { .43, 70, 105, 152 }, { .52, 54, 84, 129 }, { .61, 53, 83, 130 }, { .74, 59, 88, 141 }, { .87, 64, 96, 152 }, { 1, 69, 102, 160 } };
	static const double P[][4] = { { 0, 52, 85, 123 }, { .04, 58, 103, 156 }, { .13, 57, 110, 173 }, { .26, 51, 100, 164 }, { .43, 44, 87, 146 }, { .52, 25, 61, 115 }, { .61, 22, 57, 111 }, { .74, 26, 60, 119 }, { .87, 32, 68, 131 }, { 1, 43, 83, 144 } };
	if (pressed) for (unsigned i = 0; i < sizeof P / sizeof *P; i++) cairo_pattern_add_color_stop_rgb(g, P[i][0], P[i][1] / 255., P[i][2] / 255., P[i][3] / 255.);
	else for (unsigned i = 0; i < sizeof H / sizeof *H; i++) cairo_pattern_add_color_stop_rgb(g, H[i][0], H[i][1] / 255., H[i][2] / 255., H[i][3] / 255.);
	cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g);
}
/* x0..x1: the button; y0: the top of the toolbar; sep > 0: a split button whose arrow part starts at sep; part: 0 whole, 1 left part pressed, 2 arrow part pressed */
static void tb_button(cairo_t *cr, cairo_surface_t *content, double y0, double x0, double x1, bool pressed, double sep, int part) {
	double y = y0 + 2, h = 26, w = x1 - x0;
	cairo_save(cr); rrect(cr, x0 + .5, y + .5, w - 1, h - 1, 3); cairo_clip(cr); tb_face(cr, y, h, pressed && !part); if (content) { cairo_set_source_surface(cr, content, 0, y0); cairo_paint(cr); } cairo_restore(cr);
	if (sep > 0 && part) { double a = part == 2 ? sep + 1 : x0, b = part == 2 ? x1 : sep; cairo_save(cr); rrect(cr, x0 + .5, y + .5, w - 1, h - 1, 3); cairo_clip(cr); cairo_rectangle(cr, a, y, b - a, h); cairo_clip(cr); tb_face(cr, y, h, true); if (content) { cairo_set_source_surface(cr, content, 0, y0); cairo_paint(cr); } cairo_restore(cr); }
	rrect(cr, x0 + .5, y + .5, w - 1, h - 1, 3); col(cr, 20, 47, 95, 0.9); cairo_set_line_width(cr, 1); cairo_stroke(cr); rrect(cr, x0 + 1.5, y + 1.5, w - 3, h - 3, 2); col(cr, 190, 205, 230, pressed ? 0.25 : 0.45); cairo_stroke(cr);
	if (sep > 0) { col(cr, 121, 141, 175, 0.85); cairo_rectangle(cr, sep, y + 2, 1, h - 4); cairo_fill(cr); col(cr, 36, 60, 103, 0.9); cairo_rectangle(cr, sep + 1, y + 2, 1, h - 4); cairo_fill(cr); }
}
static int tb_down = -1, menu_kind; static bool menu_open; static int hover_ctb = -1, ctb_down = -1;     /* the message window's toolbar: hover and pressed button */
static const double CTBX[12][2] = { { 2, 56 }, { 68, 90 }, { 92, 114 }, { 116, 138 }, { 140, 162 }, { 170, 194 }, { 194, 218 }, { 230, 250 }, { 254, 296 }, { 304, 328 }, { 328, 352 }, { 352, 376 } };
/* the main toolbar in the classic schemes (the VM): face, the same icons with black labels, etched separators, thin raised hover */
static void draw_toolbar_classic(cairo_t *cr) {
	ui_set_face(cr); cairo_rectangle(cr, 0, TB_Y, G.w, TB_H); cairo_fill(cr);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, 0, TB_Y, G.w, 1); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, 0, TB_Y + TB_H - 1, G.w, 1); cairo_fill(cr);
	static const int ic[11] = { 22, 32, 33, 9, 29, 5, -1, 38, 0, 63, 7 };
	static const char *lab[11] = { "Create Mail", "Reply", "Reply All", "Forward", NULL, NULL, NULL, "Send/Receive", NULL, NULL, NULL };
	static const double split[11] = { 96, 0, 0, 0, 0, 0, 0, 497, 0, 0, 600 };
	for (int i = 0; i < 11; i++) {
		if (TBX[i][1] <= 0) continue;
		double x0 = TBX[i][0], x1 = TBX[i][1];
		bool down = tb_down == i, hot = hover_tb == i || (i == 0 && menu_open && menu_kind == 20);
		if (down || hot) {
			double y = TB_Y + 3, h = TB_H - 6, w = x1 - x0;
			cairo_set_source_rgb(cr, down ? 0.5 : 1, down ? 0.5 : 1, down ? 0.5 : 1); cairo_rectangle(cr, x0, y, w - 1, 1); cairo_rectangle(cr, x0, y, 1, h - 1); cairo_fill(cr);
			cairo_set_source_rgb(cr, down ? 1 : 0.5, down ? 1 : 0.5, down ? 1 : 0.5); cairo_rectangle(cr, x0, y + h - 1, w, 1); cairo_rectangle(cr, x0 + w - 1, y, 1, h); cairo_fill(cr);
		}
		double ix = x0 + 6 + (down ? 1 : 0), iy = TB_Y + 7 + (down ? 1 : 0);
		icon(cr, "tb", ic[i], ix, iy, 1);
		if (lab[i]) ui_text(cr, F, lab[i], ix + 20, iy, 100, 0, 0, 0, 0, 1, false);
		if (split[i] > 0) {
			cairo_set_source_rgb(cr, 0, 0, 0); cairo_move_to(cr, split[i] + 3, TB_Y + 13); cairo_rel_line_to(cr, 7, 0); cairo_rel_line_to(cr, -3.5, 4); cairo_close_path(cr); cairo_fill(cr);
		}
	}
	static const double sep[3] = { 325, 386, 516 };
	for (int k = 0; k < 3; k++) { cairo_set_source_rgb(cr, 0.5, 0.5, 0.5); cairo_rectangle(cr, sep[k], TB_Y + 4, 1, TB_H - 8); cairo_fill(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, sep[k] + 1, TB_Y + 4, 1, TB_H - 8); cairo_fill(cr); }
	icon(cr, "tb", 8, 622, TB_Y + 7, 1);
}
static void draw_toolbar(cairo_t *cr) {
	if (ui_classic()) { draw_toolbar_classic(cr); return; }
	cairo_surface_t *tbi = strip("m_tb"); int tw = tbi ? cairo_image_surface_get_width(tbi) : 0;
	if (tbi) { cairo_save(cr); cairo_translate(cr, tw - 1, TB_Y); cairo_scale(cr, fmax(1, G.w - tw + 1), 1); cairo_set_source_surface(cr, tbi, -(tw - 1), 0); cairo_rectangle(cr, 0, 0, 1, 30); cairo_fill(cr); cairo_restore(cr);
		cairo_set_source_surface(cr, tbi, 0, TB_Y); cairo_paint(cr);
		cairo_save(cr); cairo_translate(cr, 389, TB_Y); cairo_scale(cr, 125, 1); cairo_set_source_surface(cr, tbi, -(tw - 1), 0); cairo_rectangle(cr, 0, 0, 1, 30); cairo_fill(cr); cairo_restore(cr); }     /* the account is signed in: Send/Receive is not greyed */
	
	icon(cr, "tb", 38, 396, TB_Y + 7, 1); ui_text(cr, F, "Send/Receive", 416, TB_Y + 7, 80, 0, 1, 1, 1, 1, false); cairo_move_to(cr, 499, TB_Y + 13); cairo_rel_line_to(cr, 7, 0); cairo_rel_line_to(cr, -3.5, 4); cairo_close_path(cr); col(cr, 255, 255, 255, 1); cairo_fill(cr);
	{ cairo_surface_t *ct = tb_content_of(tbi);
		for (int i = 0; i < 11; i++) { if (TBX[i][1] <= 0) continue; bool open = i == 0 && menu_open && menu_kind == 20; bool down = tb_down == i, hot = hover_tb == i; if (!(open || down || hot)) continue;
			double sep = i == 0 ? 96 : i == 7 ? 497 : i == 10 ? 600 : 0; int part = 0; if (sep > 0) { if (open) part = 2; else if (down) part = px >= sep ? 2 : 1; }
			tb_button(cr, ct, TB_Y, TBX[i][0], TBX[i][1], down && sep <= 0, sep, part);
			if (i == 7) { icon(cr, "tb", 38, 396, TB_Y + 7, 1); ui_text(cr, F, "Send/Receive", 416, TB_Y + 7, 80, 0, 1, 1, 1, 1, false); cairo_move_to(cr, 499, TB_Y + 13); cairo_rel_line_to(cr, 7, 0); cairo_rel_line_to(cr, -3.5, 4); cairo_close_path(cr); col(cr, 255, 255, 255, 1); cairo_fill(cr); } } }

}

/* ---- menus: the menu bar and the right-click menus of the list and of the folders ---- */
struct mitem { char label[72]; int id; char key[20]; bool en, sep; };
enum { MI_NEW = 1, MI_REPLY, MI_REPLYALL, MI_FWD, MI_DELETE, MI_READ, MI_UNREAD, MI_FLAG, MI_UNFLAG, MI_SENDRECV, MI_REFRESH, MI_NEXT, MI_PREV, MI_COPY, MI_SELALL, MI_FIND, MI_SIG, MI_ACCOUNTS, MI_ABOUT, MI_EXIT, MI_EMPTY, MI_PRINT, MI_NEWFOLDER, MI_NEWSUB, MI_RENAME, MI_DELFOLDER, MI_MOVE = 100 };
static struct mitem mitems[32]; static int n_mitems, menu_hover = -1, menu_top = -1, menu_target = -1; static double menu_x, menu_y, menu_w, menu_h; static bool menu_open; static double mtop_x[6], mtop_w[6];
static double mrow_y(int i) { double y = menu_y + 3; for (int k = 0; k < i; k++) y += mitems[k].sep ? 7 : 22; return y; }
static void draw_menu(cairo_t *cr) {
	if (!menu_open) return; cairo_rectangle(cr, menu_x + 3.5, menu_y + 3.5, menu_w, menu_h); cairo_set_source_rgba(cr, 0, 0, 0, 0.18); cairo_fill(cr);               /* shadow */
	cairo_rectangle(cr, menu_x + .5, menu_y + .5, menu_w, menu_h); col(cr, 250, 250, 250, 1); cairo_fill_preserve(cr); col(cr, 151, 151, 151, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	col(cr, 233, 236, 241, 1); cairo_rectangle(cr, menu_x + 1, menu_y + 1, 26, menu_h - 1); cairo_fill(cr); col(cr, 226, 227, 227, 1); cairo_rectangle(cr, menu_x + 27, menu_y + 1, 1, menu_h - 1); cairo_fill(cr);
	for (int i = 0; i < n_mitems; i++) { struct mitem *m = &mitems[i]; double y = mrow_y(i);
		if (m->sep) { col(cr, 215, 218, 224, 1); cairo_rectangle(cr, menu_x + 32, y + 3, menu_w - 36, 1); cairo_fill(cr); continue; }
		if (i == menu_hover && m->en) { cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + 22); cairo_pattern_add_color_stop_rgb(g, 0, 238 / 255., 247 / 255., 253 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 213 / 255., 232 / 255., 247 / 255.); rrect(cr, menu_x + 3.5, y + .5, menu_w - 6, 21, 3); cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); col(cr, 125, 162, 206, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
		int c = m->en ? 0 : 140; text(cr, m->label, menu_x + 34, y + 3, menu_w - 40, 0, c, c, c); if (m->key[0]) text(cr, m->key, menu_x + menu_w - 12 - ui_text_width(F, m->key), y + 3, 90, 0, m->en ? 90 : 160, m->en ? 90 : 160, m->en ? 90 : 160); }
}
static void draw_menubar(cairo_t *cr) {
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, MENU_H); cairo_pattern_add_color_stop_rgb(g, 0, 252 / 255., 253 / 255., 254 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.5, 229 / 255., 234 / 255., 245 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 223 / 255., 228 / 255., 244 / 255.);
	cairo_rectangle(cr, 0, 0, G.w, MENU_H); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	if (ui_classic()) { ui_set_face(cr); cairo_rectangle(cr, 0, 0, G.w, MENU_H); cairo_fill(cr); }   /* classic: a plain face menu bar */
	static const char *m[] = { "File", "Edit", "View", "Tools", "Message", "Help" }; static const double MX[6] = { 10, 44, 79, 120, 166, 228 }; double x = 12;       /* label positions measured in the VM */
	for (int i = 0; i < 6; i++) { x = MX[i]; double tw = ui_text_width(F, m[i]); mtop_x[i] = x - 7; mtop_w[i] = tw + 14; if (menu_open && menu_top == i) { rrect(cr, x - 6.5, 1.5, tw + 13, 19, 3); col(cr, 206, 224, 247, 1); cairo_fill_preserve(cr); col(cr, 130, 160, 205, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); } ui_text(cr, F, m[i], x, 3, 60, 0, 0, 0, 0, 1, false); }
	double sw = 190, sx = G.w - sw - 6; rrect(cr, sx + .5, 2.5, sw, 17, 3); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, search_focus ? 60 : 150, search_focus ? 110 : 165, search_focus ? 200 : 190, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	if (search[0]) text(cr, search, sx + 6, 3, sw - 30, 0, 0, 0, 0); else ui_text(cr, "Segoe UI Italic 9", "Search", sx + 6, 3, sw - 30, 0, 0.45, 0.45, 0.5, 1, false);
	cairo_new_path(cr); cairo_arc(cr, sx + sw - 13, 10, 4, 0, 2 * M_PI); col(cr, 60, 100, 170, 1); cairo_set_line_width(cr, 1.5); cairo_stroke(cr); cairo_new_path(cr); cairo_move_to(cr, sx + sw - 10, 13); cairo_line_to(cr, sx + sw - 6, 17); cairo_stroke(cr);
}

static void draw_tree(cairo_t *cr) {
	col(cr, 255, 255, 255, 1); cairo_rectangle(cr, 0, PANE_Y, TREE_W, G.h - PANE_Y - STATUS_H); cairo_fill(cr);
	double y = PANE_Y + 8; cairo_move_to(cr, 16, y + 11); cairo_rel_line_to(cr, 7, 0); cairo_rel_line_to(cr, 0, -7); cairo_close_path(cr); col(cr, 60, 60, 60, 1); cairo_fill(cr);
	icon(cr, "fold", 20, 28, y, 1); text(cr, email[0] ? email : "No account", 48, y, TREE_W - 54, 0, 0, 0, 0); y += 18;
	g_mutex_lock(&mu); for (int i = 0; i < n_folders && y < G.h - STATUS_H - 18; i++, y += 18) {
		int dx = folders[i].depth > 0 ? (folders[i].depth - 0) * 12 : 0; if (i >= 6 && folders[i].user) dx = (folders[i].depth > 0 ? folders[i].depth : 0) * 12;
		bool on = i == cur_folder; char nm[80]; snprintf(nm, sizeof nm, "%s", folders[i].name); bool bold = (i == 0 && unread_msgs > 0 && cur_folder == 0) || (i == 1 && outbox_count > 0);
		char u[16] = ""; if (bold) snprintf(u, sizeof u, " (%d)", i == 1 ? outbox_count : unread_msgs); double lw = ui_text_width(bold ? FB : F, nm) + (bold ? ui_text_width(F, u) : 0);
		bool dropt = mdrag_active && mdrag_over == i && i != cur_folder && !folders[i].local;
		if (on || (hover_tree == i && !mdrag_active) || dropt) { rrect(cr, 44.5 + dx, y - 1.5, 22 + lw + 10, 19, 3); if (dropt) col(cr, 190, 215, 250, 1); else col(cr, on ? 232 : 240, on ? 238 : 245, on ? 248 : 252, 1); cairo_fill_preserve(cr); if (dropt) col(cr, 70, 120, 210, 1); else col(cr, on ? 196 : 215, on ? 210 : 225, on ? 232 : 240, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
		icon(cr, "fold", folders[i].icon, 48 + dx, y, 1);
		if (bold) { textb(cr, nm, 68 + dx, y, 120, 0, 0, 0, 0); text(cr, u, 68 + dx + ui_text_width(FB, nm), y, 60, 0, 40, 70, 150); } else text(cr, nm, 68 + dx, y, TREE_W - 76 - dx, 0, 0, 0, 0);
	}
	g_mutex_unlock(&mu);
	col(cr, 153, 180, 209, 1); cairo_rectangle(cr, TREE_W - 1, PANE_Y, 1, G.h - PANE_Y - STATUS_H); cairo_fill(cr);
	if (ui_classic()) ui_classic_field(cr, 0, PANE_Y, TREE_W - 1, G.h - PANE_Y - STATUS_H, false);   /* classic: the panes are sunken */
}

static void draw_list(cairo_t *cr) {
	double x0 = TREE_W, w = G.w - TREE_W, y0 = PANE_Y, lh = list_h();
	col(cr, 255, 255, 255, 1); cairo_rectangle(cr, x0, y0, w, lh); cairo_fill(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y0, 0, y0 + HDR_H); cairo_pattern_add_color_stop_rgb(g, 0, 255 / 255., 255 / 255., 255 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 241 / 255., 242 / 255., 244 / 255.); cairo_rectangle(cr, x0, y0, w, HDR_H); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	col(cr, 205, 214, 228, 1); cairo_rectangle(cr, x0, y0 + HDR_H - 1, w, 1); cairo_fill(cr);
	double cf = x0 + 69, cs = cf + 155, cd = fmax(cs + 280, G.w - 150);
	text(cr, "From", cf + 7, y0 + 2, 190, 0, 0, 0, 0); text(cr, "Subject", cs + 7, y0 + 2, cd - cs - 8, 0, 0, 0, 0); text(cr, "Received", cd + 7, y0 + 2, 90, 0, 0, 0, 0);
	{ cairo_surface_t *hi = strip("m_hdr"); if (hi) { cairo_set_source_surface(cr, hi, x0, y0 + 0); cairo_paint(cr); } } cairo_move_to(cr, cd + 66, y0 + 8); cairo_rel_line_to(cr, 8, 0); cairo_rel_line_to(cr, -4, 5); cairo_close_path(cr); col(cr, 0, 0, 0, 1); cairo_fill(cr);
	{ double cols[5] = { x0 + 22, x0 + 42, x0 + 62, cf, cs }; for (int k = 0; k < 5; k++) { col(cr, 205, 214, 228, 1); cairo_rectangle(cr, cols[k], y0 + 3, 1, HDR_H - 6); cairo_fill(cr); } }
	if (ui_classic()) {                                                    /* classic: raised header buttons */
		double hx[7] = { x0, x0 + 22, x0 + 42, x0 + 62, cf, cs, cd }, he = x0 + w;
		for (int k = 0; k < 7; k++) ui_button_frame(cr, hx[k], y0, (k < 6 ? hx[k + 1] : he) - hx[k], HDR_H, 0);
		text(cr, "From", cf + 7, y0 + 2, 190, 0, 0, 0, 0); text(cr, "Subject", cs + 7, y0 + 2, cd - cs - 8, 0, 0, 0, 0); text(cr, "Received", cd + 7, y0 + 2, 90, 0, 0, 0, 0);
		{ cairo_surface_t *hi = strip("m_hdr"); if (hi) { cairo_save(cr); cairo_rectangle(cr, x0, y0, 62, HDR_H); cairo_clip(cr); cairo_set_source_surface(cr, hi, x0, y0); cairo_paint(cr); cairo_restore(cr); } }
	}
	cairo_save(cr); cairo_rectangle(cr, x0, y0 + HDR_H, w, lh - HDR_H); cairo_clip(cr);
	col(cr, 247, 247, 247, 1); cairo_rectangle(cr, cd, y0 + HDR_H, w - (cd - x0), lh - HDR_H); cairo_fill(cr);                                  /* the sorted column is shaded */
	{ double gl[6] = { x0 + 22, x0 + 42, x0 + 62, cf, cs, cd }; for (int k = 0; k < 6; k++) { col(cr, 238, 240, 244, 1); cairo_rectangle(cr, gl[k], y0 + HDR_H, 1, lh - HDR_H); cairo_fill(cr); } }
	g_mutex_lock(&mu);
	for (int i = 0; i < n_msgs; i++) {
		double ry = y0 + HDR_H + i * ROW_H - list_scroll; if (ry > y0 + lh || ry + ROW_H < y0 + HDR_H) continue; struct msg *m = &msgs[i];
		bool wsel = ui_classic() && i == sel;                                         /* classic: a navy row, white text */
		if (wsel) { ui_set_highlight(cr); cairo_rectangle(cr, cf, ry, x0 + w - cf, ROW_H); cairo_fill(cr); }
		else if (i == sel) { cairo_pattern_t *sg = cairo_pattern_create_linear(0, ry, 0, ry + ROW_H); cairo_pattern_add_color_stop_rgb(sg, 0, 236 / 255., 246 / 255., 253 / 255.); cairo_pattern_add_color_stop_rgb(sg, 1, 213 / 255., 232 / 255., 247 / 255.); rrect(cr, x0 + 1.5, ry + .5, w - 4, ROW_H - 1, 2); cairo_set_source(cr, sg); cairo_fill_preserve(cr); cairo_pattern_destroy(sg); col(cr, 125, 162, 206, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
		else if (i == hover_row) { col(cr, 232, 240, 252, 1); cairo_rectangle(cr, x0, ry, w - 1, ROW_H); cairo_fill(cr); }
		icon(cr, "msg", m->unread ? 9 : 10, cf + 2, ry + 2, 1); if (m->att) icon(cr, "msg", 5, x0 + 26, ry + 2, 1); if (m->flagged) icon(cr, "msg", 34, x0 + 44, ry + 2, 1);
		int tc = wsel ? 255 : 0, tc2 = wsel ? 255 : 20;
		if (m->unread) { textb(cr, m->from, cf + 22, ry + 1, cs - cf - 26, 0, tc, tc, tc); textb(cr, m->subj, cs + 7, ry + 1, cd - cs - 8, 0, tc, tc, tc); textb(cr, m->date, cd + 7, ry + 1, 130, 0, tc, tc, tc); }
		else { text(cr, m->from, cf + 22, ry + 1, cs - cf - 26, 0, tc2, tc2, tc2); text(cr, m->subj, cs + 7, ry + 1, cd - cs - 8, 0, tc2, tc2, tc2); text(cr, m->date, cd + 7, ry + 1, 130, 0, tc2, tc2, tc2); }
	}
	g_mutex_unlock(&mu);
	if (loading_list && !n_msgs) text(cr, "Downloading messages...", x0, y0 + HDR_H + 30, w, 1, 90, 100, 120);
	else if (!n_msgs && !loading_list) text(cr, folders[cur_folder].local ? "There are no items in this view." : search_mode ? "No messages match your search." : "There are no messages in this folder.", x0, y0 + HDR_H + 30, w, 1, 90, 100, 120);
	cairo_restore(cr);
	col(cr, 153, 180, 209, 1); cairo_rectangle(cr, x0, y0 + lh - 1, w, 1); cairo_fill(cr);
}

static double body_h;
static void shape_render(cairo_t *cr, PangoAttrShape *attr, gboolean do_path, gpointer data) {
	(void)data; struct rimg *ri = attr->data; if (do_path || !ri || !ri->surf) return; double cx, cy; cairo_get_current_point(cr, &cx, &cy); double dw = attr->logical_rect.width / (double)PANGO_SCALE, dh = attr->logical_rect.height / (double)PANGO_SCALE;
	cairo_save(cr); cairo_translate(cr, cx, cy - dh); cairo_scale(cr, dw / ri->w, dh / ri->h); cairo_set_source_surface(cr, ri->surf, 0, 0); cairo_paint(cr); cairo_restore(cr);
}
static void layout_images(PangoLayout *lay, double w) {
	if (body_mk && n_body_imgs) { pango_cairo_context_set_shape_renderer(pango_layout_get_context(lay), shape_render, NULL, NULL); PangoAttrList *al = pango_layout_get_attributes(lay); al = al ? pango_attr_list_copy(al) : pango_attr_list_new();
		for (int i = 0; i < n_body_imgs; i++) { struct rimg *ri = &rimgs[i]; double dw = 1, dh = 1;
			if (ri->surf) { dw = body_imgs[i].w > 0 ? body_imgs[i].w : ri->w; if (dw > w) dw = w; dh = ri->h * dw / ri->w; if (body_imgs[i].w > 0 && body_imgs[i].h > 0) dh = dw * body_imgs[i].h / body_imgs[i].w; }
			PangoRectangle rc = { 0, -(int)(dh * PANGO_SCALE), (int)(dw * PANGO_SCALE), (int)(dh * PANGO_SCALE) }; PangoAttribute *sh = pango_attr_shape_new_with_data(&rc, &rc, ri, NULL, NULL); sh->start_index = (guint)body_imgs[i].at; sh->end_index = (guint)body_imgs[i].at + 3; pango_attr_list_insert(al, sh); }
		pango_layout_set_attributes(lay, al); pango_attr_list_unref(al); }
}
static PangoLayout *prev_layout(cairo_t *cr, double w) {          /* the message text: rich markup when the message is HTML */
	PangoLayout *lay = pango_cairo_create_layout(cr); PangoFontDescription *fd = pango_font_description_from_string(F); pango_layout_set_font_description(lay, fd); pango_font_description_free(fd);
	pango_layout_set_width(lay, (int)(w * PANGO_SCALE)); pango_layout_set_wrap(lay, PANGO_WRAP_WORD_CHAR);
	if (!loading_body && body_mk) pango_layout_set_markup(lay, body_mk, -1); else pango_layout_set_text(lay, loading_body ? "Downloading message..." : body_txt ? body_txt : "", -1);
	if (!loading_body) layout_images(lay, w);
	if (!loading_body && psel_a >= 0 && psel_a != psel_b) { long a = psel_a < psel_b ? psel_a : psel_b, b = psel_a < psel_b ? psel_b : psel_a; PangoAttrList *al = pango_layout_get_attributes(lay); al = al ? pango_attr_list_copy(al) : pango_attr_list_new();
		PangoAttribute *bg = pango_attr_background_new(51 * 257, 153 * 257, 255 * 257); bg->start_index = (guint)a; bg->end_index = (guint)b; pango_attr_list_change(al, bg); PangoAttribute *fg = pango_attr_foreground_new(65535, 65535, 65535); fg->start_index = (guint)a; fg->end_index = (guint)b; pango_attr_list_change(al, fg); pango_layout_set_attributes(lay, al); pango_attr_list_unref(al); }
	return lay;
}
static bool prev_index(double x, double y, long *out) {          /* byte offset in the shown text under a window point */
	if (loading_body || !body_txt || x < prev_ox - 4 || x >= prev_ox + prev_w + 4 || y < prev_oy - 12) return false;
	cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4); cairo_t *cr = cairo_create(cs); PangoLayout *lay = prev_layout(cr, prev_w); int idx, tr;
	pango_layout_xy_to_index(lay, (int)((x - prev_ox) * PANGO_SCALE), (int)((y - prev_oy + body_scroll) * PANGO_SCALE), &idx, &tr); const char *t = pango_layout_get_text(lay), *q = t + idx; while (tr-- > 0 && *q) q = g_utf8_next_char(q); *out = q - t;
	g_object_unref(lay); cairo_destroy(cr); cairo_surface_destroy(cs); return true;
}
static char *prev_seltext(void) {
	if (psel_a < 0 || psel_a == psel_b) return NULL; cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4); cairo_t *cr = cairo_create(cs); PangoLayout *lay = prev_layout(cr, prev_w); const char *t = pango_layout_get_text(lay); long n = (long)strlen(t);
	long a = psel_a < psel_b ? psel_a : psel_b, b = psel_a < psel_b ? psel_b : psel_a; if (b > n) b = n; char *r = a < b ? g_strndup(t + a, b - a) : NULL; if (r) { GString *g = g_string_new(NULL); for (const char *c = r; *c;) { if (!strncmp(c, "\xEF\xBF\xBC", 3)) c += 3; else g_string_append_c(g, *c++); } g_free(r); r = g_string_free(g, FALSE); } g_object_unref(lay); cairo_destroy(cr); cairo_surface_destroy(cs); return r;
}
/* the link under a point of the window, or -1 */
static int link_at(double x, double y) {
	if (loading_body || !body_mk || !n_body_links || x < prev_ox || x >= prev_ox + prev_w || y < prev_oy - 12) return -1;
	cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4); cairo_t *cr = cairo_create(cs); PangoLayout *lay = prev_layout(cr, prev_w); int idx, tr, res = -1;
	if (pango_layout_xy_to_index(lay, (int)((x - prev_ox) * PANGO_SCALE), (int)((y - prev_oy + body_scroll) * PANGO_SCALE), &idx, &tr)) for (int i = 0; i < n_body_links; i++) if ((size_t)idx >= body_links[i].a && (size_t)idx < body_links[i].b) res = i;
	g_object_unref(lay); cairo_destroy(cr); cairo_surface_destroy(cs); return res;
}
static void draw_preview(cairo_t *cr) {
	double x0 = TREE_W, w = G.w - TREE_W, y0 = PANE_Y + list_h() + 1, h = G.h - STATUS_H - y0;
	col(cr, 255, 255, 255, 1); cairo_rectangle(cr, x0, y0, w, h); cairo_fill(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, y0, 0, y0 + PREV_HDR); cairo_pattern_add_color_stop_rgb(g, 0, 240 / 255., 240 / 255., 240 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 240 / 255., 240 / 255., 240 / 255.); cairo_rectangle(cr, x0, y0, w, PREV_HDR); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	{ double fx = x0 + 8, ty = y0 + 3; textb(cr, "From:", fx, ty, 44, 0, 20, 20, 20); fx += ui_text_width(FB, "From:") + 6; int fw = ui_text_width(F, body_from); text(cr, body_from, fx, ty, w * 0.5, 0, 20, 20, 20); fx += fw + 14;
	  if (body_to[0]) { textb(cr, "To:", fx, ty, 30, 0, 20, 20, 20); fx += ui_text_width(FB, "To:") + 6; text(cr, body_to, fx, ty, x0 + w - fx - 8, 0, 20, 20, 20); }
	  textb(cr, "Subject:", x0 + 8, y0 + 20, 54, 0, 20, 20, 20); text(cr, body_subj, x0 + 8 + ui_text_width(FB, "Subject:") + 6, y0 + 20, w - 90, 0, 20, 20, 20); }
	double ib = ib_h(), ay0 = n_atts ? 24 : 0, ay = ib + ay0;
	if (ib > 0) { col(cr, 255, 255, 225, 1); cairo_rectangle(cr, x0, y0 + PREV_HDR, w, ib); cairo_fill(cr); col(cr, 214, 214, 160, 1); cairo_rectangle(cr, x0, y0 + PREV_HDR + ib - 1, w, 1); cairo_fill(cr); text(cr, "Some pictures in this message were blocked to help protect your privacy. Click here to download pictures.", x0 + 10, y0 + PREV_HDR + 4, w - 20, 0, 0, 0, 0); }
	if (n_atts) { col(cr, 246, 248, 252, 1); cairo_rectangle(cr, x0, y0 + PREV_HDR + ib, w, ay0); cairo_fill(cr); col(cr, 215, 222, 235, 1); cairo_rectangle(cr, x0, y0 + PREV_HDR + ib + ay0 - 1, w, 1); cairo_fill(cr); double ax = x0 + 10;
		icon(cr, "tb", 49, ax, y0 + PREV_HDR + ib + 4, 1); ax += 22;
		for (int i = 0; i < n_atts; i++) { char sz[24], lab[300]; fmt_size((double)atts[i].size, sz, sizeof sz); snprintf(lab, sizeof lab, "%s (%s)", atts[i].name, sz); double lw = ui_text_width(F, lab); if (ax + lw > x0 + w - 8) break;
			ui_text(cr, F, lab, ax, y0 + PREV_HDR + ib + 4, lw + 4, 0, hover_att == i ? 0.0 : 0.05, hover_att == i ? 0.3 : 0.2, hover_att == i ? 0.9 : 0.7, 1, false);
			if (hover_att == i) { col(cr, 0, 76, 230, 1); cairo_rectangle(cr, ax, y0 + PREV_HDR + ib + 19, lw, 1); cairo_fill(cr); } att_x[i] = ax; att_w[i] = lw; ax += lw + 18; } }
	cairo_save(cr); cairo_rectangle(cr, x0, y0 + PREV_HDR + ay, w, h - PREV_HDR - ay); cairo_clip(cr);
	const char *t = loading_body ? "Downloading message..." : body_txt ? body_txt : (sel < 0 ? "" : "");
	if (*t) {
		PangoLayout *lay = prev_layout(cr, w - 40); prev_ox = x0 + 20; prev_w = w - 40;
		int lw, lhh; pango_layout_get_pixel_size(lay, &lw, &lhh); body_h = lhh;
		double max = fmax(0, body_h + 30 - (h - PREV_HDR)); if (body_scroll > max) body_scroll = max;
		prev_oy = y0 + PREV_HDR + ay + 12; cairo_move_to(cr, x0 + 20, y0 + PREV_HDR + ay + 12 - body_scroll); col(cr, loading_body ? 110 : 0, loading_body ? 120 : 0, loading_body ? 140 : 0, 1); pango_cairo_show_layout(cr, lay); g_object_unref(lay);
	}
	cairo_restore(cr);
}

static void draw_status(cairo_t *cr) {
	double y = G.h - STATUS_H; col(cr, 241, 237, 237, 1); cairo_rectangle(cr, 0, y, G.w, STATUS_H); cairo_fill(cr);
	char s[200]; if (now_ms() < status_until && status_msg[0]) snprintf(s, sizeof s, "%s", status_msg); else if (!email[0]) snprintf(s, sizeof s, "No account"); else if (search_mode) snprintf(s, sizeof s, "%d message(s) found for \"%s\"%s", total_msgs, search_q, n_msgs < total_msgs ? " (the newest are shown)" : ""); else snprintf(s, sizeof s, "%d message(s), %d unread%s", total_msgs, unread_msgs, loading_list ? "  -  downloading..." : "");
	text(cr, s, 8, y + 3, G.w - 250, 0, 0, 0, 0); col(cr, 200, 205, 215, 1); cairo_rectangle(cr, G.w - 264, y + 3, 1, STATUS_H - 6); cairo_fill(cr);
	icon(cr, "tb", 41, G.w - 258, y + 3, 1); text(cr, "Working Online", G.w - 238, y + 3, 100, 0, 0, 0, 0);
	text(cr, "No new messages", G.w - 112, y + 3, 108, 0, 0, 0, 0); col(cr, 200, 205, 215, 1); cairo_rectangle(cr, G.w - 136, y + 3, 1, STATUS_H - 6); cairo_fill(cr); icon(cr, "msg", 10, G.w - 130, y + 3, 1);
}


/* ---- Wayland clipboard (copy / cut / paste as plain text) ---- */
static struct wl_data_device_manager *ddm; static struct wl_data_device *ddev; static struct wl_data_offer *cur_offer; static struct wl_data_source *clip_src; static char *clip_text; static uint32_t last_serial;
struct off { char mime[80]; int rank; bool uri; };
static bool compose_mode;
static void off_mime(void *d, struct wl_data_offer *o, const char *mime) { (void)o; struct off *f = d; if (!strcmp(mime, "text/uri-list")) f->uri = true; int rk = !strcmp(mime, "text/plain;charset=utf-8") ? 3 : !strcmp(mime, "UTF8_STRING") ? 2 : !strcmp(mime, "text/plain") ? 1 : 0; if (rk > f->rank) { f->rank = rk; snprintf(f->mime, sizeof f->mime, "%s", mime); } }
static void off_src_actions(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static void off_action(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener off_listener = { off_mime, off_src_actions, off_action };
static void dd_offer(void *d, struct wl_data_device *dv, struct wl_data_offer *o) { (void)d; (void)dv; struct off *f = calloc(1, sizeof *f); wl_data_offer_set_user_data(o, f); wl_data_offer_add_listener(o, &off_listener, f); }
static struct wl_data_offer *drag_offer; static double drag_x, drag_y;          /* a drag (files from a file manager) hovering over the window */
static char *drag_uri, *drag_file; static struct wl_data_source *drag_src;           /* a message or an attachment being dragged out of the window as a file */
static void dsrc_noop_s(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void dsrc_send(void *d, struct wl_data_source *s, const char *mime, int fd) { (void)d; (void)s; (void)mime; if (drag_uri) { size_t n = strlen(drag_uri), off = 0; while (off < n) { ssize_t w = write(fd, drag_uri + off, n - off); if (w <= 0) break; off += (size_t)w; } } close(fd); }
static GPtrArray *drag_trash; static GArray *drag_trash_t;           /* temporary files of finished drags: the receiver may still be copying, so they go away a minute later */
static void drag_gc(bool all) {
	if (!drag_trash) return; guint64 now = (guint64)now_ms();
	for (guint i = drag_trash->len; i > 0; i--) { char *pth = g_ptr_array_index(drag_trash, i - 1); if (all || now - g_array_index(drag_trash_t, guint64, i - 1) > 60000) { unlink(pth); char *dir = g_path_get_dirname(pth); rmdir(dir); g_free(dir); g_ptr_array_remove_index(drag_trash, i - 1); g_array_remove_index(drag_trash_t, i - 1); } }
}
static void dsrc_end(void *d, struct wl_data_source *s) {
	(void)d; if (s == drag_src) { drag_src = NULL; if (drag_file) { if (!drag_trash) { drag_trash = g_ptr_array_new_with_free_func(g_free); drag_trash_t = g_array_new(FALSE, FALSE, sizeof(guint64)); } guint64 t = (guint64)now_ms(); g_ptr_array_add(drag_trash, drag_file); g_array_append_val(drag_trash_t, t); drag_file = NULL; } g_free(drag_uri); drag_uri = NULL; } wl_data_source_destroy(s);
}
static void dsrc_noop_v(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void dsrc_action(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }
static const struct wl_data_source_listener dsrc_listener = { dsrc_noop_s, dsrc_send, dsrc_end, dsrc_noop_v, dsrc_end, dsrc_action };
static void drag_gc_all(void) { drag_gc(true); if (drag_file) { unlink(drag_file); } }
static void start_file_drag(const char *name, const char *data, size_t len) {      /* the bytes are written to a temporary file that other programs read through text/uri-list */
	if (!ddm || !ddev || drag_src) return; char *dir = g_strdup_printf("%s/wayhorn-drag-%d", g_get_user_runtime_dir(), (int)getpid()); g_mkdir_with_parents(dir, 0700);
	char *base = g_path_get_basename(name && *name ? name : "message"); for (char *c = base; *c; c++) if (*c == '/' || *c == '\\' || *c == ':') *c = '_'; if (base[0] == '.') base[0] = '_';
	char *path = g_build_filename(dir, base, NULL); g_free(dir); g_free(base);
	if (!g_file_set_contents(path, data, (gssize)len, NULL)) { g_free(path); return; } char *uri = g_filename_to_uri(path, NULL, NULL); if (!uri) { unlink(path); g_free(path); return; }
	drag_file = path; drag_uri = g_strdup_printf("%s\r\n", uri); g_free(uri);
	drag_src = wl_data_device_manager_create_data_source(ddm); wl_data_source_add_listener(drag_src, &dsrc_listener, NULL); wl_data_source_offer(drag_src, "text/uri-list"); wl_data_source_set_actions(drag_src, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
	wl_data_device_start_drag(ddev, drag_src, G.surf, NULL, last_serial); wl_display_flush(G.dpy);
}
static void compose_drop(const char *uris, double x, double y);
static void drag_end(void) { if (drag_offer) { free(wl_data_offer_get_user_data(drag_offer)); wl_data_offer_destroy(drag_offer); drag_offer = NULL; } }
static void dd_enter(void *d, struct wl_data_device *dv, uint32_t ser, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o) {
	(void)d; (void)dv; (void)sf; drag_end(); if (!o) return; struct off *f = wl_data_offer_get_user_data(o); drag_x = wl_fixed_to_double(x); drag_y = wl_fixed_to_double(y);
	if (f && f->uri && compose_mode) { wl_data_offer_accept(o, ser, "text/uri-list"); wl_data_offer_set_actions(o, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY); drag_offer = o; }
	else { free(f); wl_data_offer_destroy(o); }
}
static void dd_leave(void *d, struct wl_data_device *dv) { (void)d; (void)dv; drag_end(); }
static void dd_motion(void *d, struct wl_data_device *dv, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)dv; (void)t; drag_x = wl_fixed_to_double(x); drag_y = wl_fixed_to_double(y); }
static void dd_drop(void *d, struct wl_data_device *dv) {
	(void)d; (void)dv; if (!drag_offer) return; int fds[2]; if (pipe2(fds, O_CLOEXEC) < 0) { drag_end(); return; }
	wl_data_offer_receive(drag_offer, "text/uri-list", fds[1]); close(fds[1]); wl_display_flush(G.dpy);
	GString *out = g_string_new(NULL); uint64_t until = now_ms() + 1500; char buf[4096];
	for (;;) { struct pollfd pf = { fds[0], POLLIN, 0 }; int left = (int)(until - now_ms()); if (left <= 0) break; if (poll(&pf, 1, left) <= 0) break; ssize_t n = read(fds[0], buf, sizeof buf); if (n <= 0) break; g_string_append_len(out, buf, n); if (out->len > 100000) break; }
	close(fds[0]); wl_data_offer_finish(drag_offer); if (out->len) compose_drop(out->str, drag_x, drag_y); g_string_free(out, TRUE); drag_end();
}
static void dd_selection(void *d, struct wl_data_device *dv, struct wl_data_offer *o) { (void)d; (void)dv; if (cur_offer) { free(wl_data_offer_get_user_data(cur_offer)); wl_data_offer_destroy(cur_offer); } cur_offer = o; }
static const struct wl_data_device_listener dd_listener = { dd_offer, dd_enter, dd_leave, dd_motion, dd_drop, dd_selection };
static void src_target(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void src_send(void *d, struct wl_data_source *s, const char *mime, int fd) { (void)d; (void)s; (void)mime; if (clip_text) { size_t n = strlen(clip_text), off = 0; while (off < n) { ssize_t w = write(fd, clip_text + off, n - off); if (w <= 0) break; off += (size_t)w; } } close(fd); }
static void src_cancel(void *d, struct wl_data_source *s) { (void)d; if (s == clip_src) clip_src = NULL; wl_data_source_destroy(s); }
static void src_dnd_drop(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void src_dnd_fin(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void src_action(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }
static const struct wl_data_source_listener src_listener = { src_target, src_send, src_cancel, src_dnd_drop, src_dnd_fin, src_action };
static void clip_copy(const char *t) {
	if (!ddm || !ddev || !t || !*t) return; g_free(clip_text); clip_text = g_strdup(t); if (clip_src) wl_data_source_destroy(clip_src);
	clip_src = wl_data_device_manager_create_data_source(ddm); wl_data_source_add_listener(clip_src, &src_listener, NULL);
	wl_data_source_offer(clip_src, "text/plain;charset=utf-8"); wl_data_source_offer(clip_src, "UTF8_STRING"); wl_data_source_offer(clip_src, "text/plain"); wl_data_device_set_selection(ddev, clip_src, last_serial); wl_display_flush(G.dpy);
}
static char *clip_paste(void) {                              /* the text another program put on the clipboard (or ours), NULL when none */
	if (clip_src && clip_text) return g_strdup(clip_text);
	if (!cur_offer) return NULL; struct off *f = wl_data_offer_get_user_data(cur_offer); if (!f || !f->rank) return NULL;
	int fds[2]; if (pipe2(fds, O_CLOEXEC) < 0) return NULL; wl_data_offer_receive(cur_offer, f->mime, fds[1]); close(fds[1]); wl_display_flush(G.dpy);
	GString *out = g_string_new(NULL); uint64_t until = now_ms() + 1500; char buf[4096];
	for (;;) { struct pollfd pf = { fds[0], POLLIN, 0 }; int left = (int)(until - now_ms()); if (left <= 0) break; if (poll(&pf, 1, left) <= 0) break; ssize_t n = read(fds[0], buf, sizeof buf); if (n <= 0) break; g_string_append_len(out, buf, n); if (out->len > 400000) break; }
	close(fds[0]); if (!out->len) { g_string_free(out, TRUE); return NULL; } char *r = g_utf8_make_valid(out->str, out->len); g_string_free(out, TRUE); return r;
}

/* ---- the New Message window (wayhorn-mail --compose FILE): its own process, the same code ---- */
static bool compose_mode;
/* ---- rich text of the message body: one style word per byte, paragraph attributes kept on each paragraph's '\n' ---- */
#define ST_B 1
#define ST_I 2
#define ST_U 4
#define ST_COL(s) (((s) >> 3) & 15)
#define ST_SIZE(s) (((s) >> 7) & 7)
#define ST_FONT(s) (((s) >> 10) & 7)
#define PA_AL(p) ((p) & 3)                                  /* 0 left 1 centre 2 right 3 justify */
#define PA_LIST(p) (((p) >> 2) & 3)                         /* 0 none 1 numbered 2 bullets */
#define PA_IND(p) (((p) >> 4) & 7)
#define IND_PX 24
#define LIST_PX 24
static const char *FONTS[8] = { "", "Arial", "Times New Roman", "Courier New", "Verdana", "Tahoma", "Georgia", "Comic Sans MS" };
static const int SIZES_PT[8] = { 0, 8, 10, 12, 14, 18, 24, 36 };
static const int PAL[16][3] = { { 0, 0, 0 }, { 128, 0, 0 }, { 0, 128, 0 }, { 128, 128, 0 }, { 0, 0, 128 }, { 128, 0, 128 }, { 0, 128, 128 }, { 128, 128, 128 }, { 192, 192, 192 }, { 255, 0, 0 }, { 0, 255, 0 }, { 255, 255, 0 }, { 0, 0, 255 }, { 255, 0, 255 }, { 0, 255, 255 }, { 255, 255, 255 } };
static uint16_t cur_sty, end_pa; static uint8_t cur_lk;     /* the style the next typed character gets; attributes of the last paragraph */
static char *links[64]; static int n_links = 1;

struct edit { char *buf; size_t cap, cur; long anchor; uint16_t *sty; uint8_t *lk; };
static bool compose_mode;
static struct edit ed[4];                                   /* 0 To, 1 Cc, 2 Subject, 3 body */
static int c_focus; static char c_inreply[400], c_refs[800]; static bool sending, send_done, c_drag; static char send_err[300]; static double c_scroll;
static char drafts_path[160], replaces_mid[200]; static unsigned init_hash; static volatile bool want_quit, draft_busy; static unsigned compose_hash(void);
static char *att_path[16]; static int n_att;                 /* files to attach */
struct pic { char *path; cairo_surface_t *surf; int w, h; };
static struct pic pics[16]; static int n_pics;               /* pictures inserted in the body */
#define CF_Y 58
#define CF_ROW 28
#define FMT_H 28
#define CS_H 22
static void ed_init(struct edit *e, size_t cap) { e->buf = g_malloc0(cap); e->cap = cap; e->cur = 0; e->anchor = -1; }
static void ed_set(struct edit *e, const char *t) { snprintf(e->buf, e->cap, "%s", t ? t : ""); e->cur = strlen(e->buf); e->anchor = -1; }
static bool ed_selrange(struct edit *e, size_t *a, size_t *b) { if (e->anchor < 0 || (size_t)e->anchor == e->cur) return false; if ((size_t)e->anchor < e->cur) { *a = (size_t)e->anchor; *b = e->cur; } else { *a = e->cur; *b = (size_t)e->anchor; } return true; }
static void ed_cut(struct edit *e, size_t a, size_t b) {
	size_t n = strlen(e->buf); if (b > n) b = n; if (a >= b) return; memmove(e->buf + a, e->buf + b, n - b + 1);
	if (e->sty) { memmove(e->sty + a, e->sty + b, (n - b) * sizeof *e->sty); memmove(e->lk + a, e->lk + b, n - b); }
}
static void ed_delsel(struct edit *e) { size_t a, b; if (ed_selrange(e, &a, &b)) { ed_cut(e, a, b); e->cur = a; } e->anchor = -1; }
static char *ed_seltext(struct edit *e) { size_t a, b; if (!ed_selrange(e, &a, &b)) return NULL; return g_strndup(e->buf + a, b - a); }
static uint16_t para_pa(struct edit *e, size_t pos) { const char *nl = strchr(e->buf + pos, '\n'); return nl ? e->sty[nl - e->buf] : end_pa; }
static void ed_insert(struct edit *e, const char *u, size_t l) {
	ed_delsel(e); size_t n = strlen(e->buf); if (n + l + 1 >= e->cap) return; uint16_t pa0 = e->sty ? para_pa(e, e->cur) : 0;
	memmove(e->buf + e->cur + l, e->buf + e->cur, n - e->cur + 1);
	if (e->sty) { memmove(e->sty + e->cur + l, e->sty + e->cur, (n - e->cur) * sizeof *e->sty); memmove(e->lk + e->cur + l, e->lk + e->cur, n - e->cur);
		for (size_t i = 0; i < l; i++) { e->sty[e->cur + i] = u[i] == '\n' ? pa0 : cur_sty; e->lk[e->cur + i] = u[i] == '\n' ? 0 : cur_lk; } }
	memcpy(e->buf + e->cur, u, l); e->cur += l;
}
static void ed_back(struct edit *e) { size_t a, b; if (ed_selrange(e, &a, &b)) { ed_delsel(e); return; } if (!e->cur) return; size_t k = e->cur; do k--; while (k && ((unsigned char)e->buf[k] & 0xC0) == 0x80); ed_cut(e, k, e->cur); e->cur = k; }
static void ed_del(struct edit *e) { size_t a, b; if (ed_selrange(e, &a, &b)) { ed_delsel(e); return; } if (!e->buf[e->cur]) return; size_t k = e->cur + 1; while (e->buf[k] && ((unsigned char)e->buf[k] & 0xC0) == 0x80) k++; ed_cut(e, e->cur, k); }
static void ed_left(struct edit *e) { if (!e->cur) return; do e->cur--; while (e->cur && ((unsigned char)e->buf[e->cur] & 0xC0) == 0x80); }
static void ed_right(struct edit *e) { if (!e->buf[e->cur]) return; do e->cur++; while (e->buf[e->cur] && ((unsigned char)e->buf[e->cur] & 0xC0) == 0x80); }

/* the paragraph bounds around a position: [*a, *b) without the terminator */
static void rt_para_bounds(size_t pos, size_t *a, size_t *b) {
	struct edit *e = &ed[3]; size_t s = pos; while (s && e->buf[s - 1] != '\n') s--; const char *nl = strchr(e->buf + pos, '\n'); *a = s; *b = nl ? (size_t)(nl - e->buf) : strlen(e->buf);
}
static void rt_sync(void) {                                 /* the typing style follows the character before the cursor */
	struct edit *e = &ed[3]; if (!e->sty || c_focus != 3) return;
	if (e->cur > 0 && e->buf[e->cur - 1] != '\n') cur_sty = e->sty[e->cur - 1]; else if (e->buf[e->cur] && e->buf[e->cur] != '\n') cur_sty = e->sty[e->cur];
	cur_lk = 0;
}
/* undo / redo of the body: whole-text snapshots (the text is small) */
struct snap { char *buf; uint16_t *sty; uint8_t *lk; size_t n, cur; uint16_t end_pa; };
static struct snap undo_st[100], redo_st[100]; static int n_undo, n_redo; static bool last_typing;
static struct snap snap_take(void) { struct edit *e = &ed[3]; size_t n = strlen(e->buf); struct snap k = { g_strdup(e->buf), g_memdup2(e->sty, (n + 1) * sizeof *e->sty), g_memdup2(e->lk, n + 1), n, e->cur, end_pa }; return k; }
static void snap_free(struct snap *k) { g_free(k->buf); g_free(k->sty); g_free(k->lk); k->buf = NULL; }
static void snap_apply(struct snap *k) { struct edit *e = &ed[3]; memcpy(e->buf, k->buf, k->n + 1); memcpy(e->sty, k->sty, (k->n + 1) * sizeof *e->sty); memcpy(e->lk, k->lk, k->n + 1); e->cur = k->cur; e->anchor = -1; end_pa = k->end_pa; }
static void undo_push(bool typing) {
	if (!ed[3].sty || c_focus != 3) return; if (typing && last_typing) return; last_typing = typing;
	if (n_undo == 100) { snap_free(&undo_st[0]); memmove(&undo_st[0], &undo_st[1], 99 * sizeof undo_st[0]); n_undo--; }
	undo_st[n_undo++] = snap_take(); for (int i = 0; i < n_redo; i++) snap_free(&redo_st[i]); n_redo = 0;
}
static void undo_do(bool redo) {
	struct snap *from = redo ? redo_st : undo_st, *to = redo ? undo_st : redo_st; int *nf = redo ? &n_redo : &n_undo, *nt = redo ? &n_undo : &n_redo; if (!*nf) return;
	if (*nt == 100) { snap_free(&to[0]); memmove(&to[0], &to[1], 99 * sizeof to[0]); (*nt)--; }
	to[(*nt)++] = snap_take(); struct snap k = from[--*nf]; snap_apply(&k); snap_free(&k); last_typing = false;
}
static void rt_style_range(size_t a, size_t b, uint16_t mask, uint16_t val) { struct edit *e = &ed[3]; for (size_t i = a; i < b && e->buf[i]; i++) if (e->buf[i] != '\n') e->sty[i] = (e->sty[i] & ~mask) | val; }
static void rt_set_field(uint16_t mask, uint16_t val) {     /* font, size or colour: on the selection, and for what is typed next */
	size_t a, b; if (ed_selrange(&ed[3], &a, &b)) rt_style_range(a, b, mask, val); cur_sty = (cur_sty & ~mask) | val;
}
static void rt_toggle(uint16_t bit) {
	struct edit *e = &ed[3]; size_t a, b;
	if (ed_selrange(e, &a, &b)) { bool all = true, any = false; for (size_t i = a; i < b; i++) if (e->buf[i] != '\n') { any = true; if (!(e->sty[i] & bit)) { all = false; break; } }
		if (any) rt_style_range(a, b, bit, all ? 0 : bit); cur_sty = all ? (cur_sty & ~bit) : (cur_sty | bit); }
	else cur_sty ^= bit;
}
static void rt_para_apply(void (*fn)(uint16_t *pa, int arg), int arg) {   /* every paragraph the selection touches */
	struct edit *e = &ed[3]; size_t a = e->cur, b = e->cur; ed_selrange(e, &a, &b); size_t bb = b > a ? b - 1 : b, pos = a;
	for (;;) { const char *nl = strchr(e->buf + pos, '\n'); if (!nl) { fn(&end_pa, arg); break; } size_t t = (size_t)(nl - e->buf); fn(&e->sty[t], arg); if (t >= bb) break; pos = t + 1; }
}
static void pa_align(uint16_t *pa, int v) { *pa = (uint16_t)((*pa & ~3) | v); }
static void pa_list(uint16_t *pa, int v) { int cur = PA_LIST(*pa); *pa = (uint16_t)((*pa & ~(3 << 2)) | ((cur == v ? 0 : v) << 2)); }
static void pa_list_off(uint16_t *pa, int v) { (void)v; *pa &= (uint16_t)~(3 << 2); }
static void pa_indent(uint16_t *pa, int d) { int n = PA_IND(*pa) + d; if (n < 0) n = 0; if (n > 7) n = 7; *pa = (uint16_t)((*pa & ~(7 << 4)) | (n << 4)); }
static bool pa_current(uint16_t *out) { *out = para_pa(&ed[3], ed[3].cur); return true; }

/* ---- stationery: the .htm files of Windows Mail (background picture, font, colour, margins) behind a new message ---- */
struct stationery { bool on; char font[64]; double pt, ml, mt; int r, g, b; int repeat; bool has_bg; int bgr, bgg, bgb; cairo_surface_t *img; char img_path[600]; int iw, ih; } stat_;
static char *css_val(const char *html, const char *key) {      /* "key: value;" inside the BODY style */
	char *p = (char *)strcasestr(html, key); while (p && !(p == html || p[-1] == ' ' || p[-1] == '{' || p[-1] == ';' || p[-1] == '\n')) p = strcasestr(p + 1, key); if (!p) return NULL; p += strlen(key); while (*p == ' ') p++; const char *e = p; while (*e && *e != ';' && *e != '}') e++; return g_strstrip(g_strndup(p, (gsize)(e - p)));
}
static bool hexcol(const char *v, int *r, int *g, int *b) { if (!v) return false; while (*v == '#' || *v == ' ') v++; unsigned x, y, z; if (strlen(v) >= 6 && sscanf(v, "%2x%2x%2x", &x, &y, &z) == 3) { *r = (int)x; *g = (int)y; *b = (int)z; return true; } return false; }
static void load_stationery(const char *path) {
	char *html = NULL; if (!path || !g_file_get_contents(path, &html, NULL, NULL)) return; memset(&stat_, 0, sizeof stat_); stat_.on = true; stat_.repeat = 0; stat_.ml = 14; stat_.mt = 0;
	char *v = css_val(html, "font-family:"); if (v) { snprintf(stat_.font, sizeof stat_.font, "%s", v); g_free(v); } v = css_val(html, "font-size:"); if (v) { stat_.pt = atof(v); g_free(v); }
	v = css_val(html, "color:"); if (hexcol(v, &stat_.r, &stat_.g, &stat_.b)) {} g_free(v); v = css_val(html, "margin-left:"); if (v) { stat_.ml = atof(v); g_free(v); } v = css_val(html, "margin-top:"); if (v) { stat_.mt = atof(v); g_free(v); }
	v = css_val(html, "background-repeat:"); if (v) { stat_.repeat = !strcasecmp(v, "repeat-x") ? 1 : !strcasecmp(v, "repeat-y") ? 2 : !strcasecmp(v, "no-repeat") ? 3 : 0; g_free(v); }
	const char *bg = strcasestr(html, "background=\""); if (bg) { bg += 12; const char *e = strchr(bg, '"'); if (e) { char *name = g_strndup(bg, (gsize)(e - bg)), *dir = g_path_get_dirname(path); char *ip = g_build_filename(dir, name, NULL); GdkPixbuf *pb = gdk_pixbuf_new_from_file(ip, NULL);
		if (pb) { stat_.img = surf_from_pixbuf(pb, &stat_.iw, &stat_.ih); snprintf(stat_.img_path, sizeof stat_.img_path, "%s", ip); g_object_unref(pb); } g_free(name); g_free(dir); g_free(ip); } }
	const char *bc = strcasestr(html, "bgcolor=\""); if (bc) { char *cv = g_strndup(bc + 9, 6); stat_.has_bg = hexcol(cv, &stat_.bgr, &stat_.bgg, &stat_.bgb); g_free(cv); }
	g_free(html);
}
static void draw_stationery_bg(cairo_t *cr, double top, double scroll, double w, double h) {      /* behind the text: colour, then the picture repeated as the file says */
	if (!stat_.on) return; if (stat_.has_bg) { col(cr, stat_.bgr, stat_.bgg, stat_.bgb, 1); cairo_rectangle(cr, 0, top - 6, w, h); cairo_fill(cr); }
	if (!stat_.img || stat_.iw < 1 || stat_.ih < 1) return; double oy = top - scroll; cairo_save(cr); cairo_rectangle(cr, 0, top - 6, w, h); cairo_clip(cr);
	int nx = stat_.repeat == 0 || stat_.repeat == 1 ? (int)(w / stat_.iw) + 1 : 1, ny = stat_.repeat == 0 || stat_.repeat == 2 ? (int)((h + scroll + 8) / stat_.ih) + 1 : 1;
	for (int j = 0; j < ny; j++) for (int i = 0; i < nx; i++) { cairo_set_source_surface(cr, stat_.img, i * stat_.iw, oy + j * stat_.ih); cairo_paint(cr); } cairo_restore(cr);
}
/* layout of the whole body: one Pango layout per paragraph, so each one can have its own indent, list and alignment */
struct para { size_t a, b; uint16_t pa; PangoLayout *lay; double y, h, x0, w; int num, kind, pic; };   /* kind 0 text, 1 horizontal line, 2 picture */
struct rtl { struct para *p; int n; double h; };
static void rt_free(struct rtl *l) { for (int i = 0; i < l->n; i++) if (l->p[i].lay) g_object_unref(l->p[i].lay); g_free(l->p); g_free(l); }
static void rt_attrs(PangoAttrList *at, uint16_t s, uint8_t lk, size_t a, size_t b) {
#define ADD(x) do { PangoAttribute *q_ = (x); q_->start_index = (guint)a; q_->end_index = (guint)b; pango_attr_list_insert(at, q_); } while (0)
	if (s & ST_B) ADD(pango_attr_weight_new(PANGO_WEIGHT_BOLD));
	if (s & ST_I) ADD(pango_attr_style_new(PANGO_STYLE_ITALIC));
	if ((s & ST_U) || lk) ADD(pango_attr_underline_new(PANGO_UNDERLINE_SINGLE));
	int c = ST_COL(s); if (lk) ADD(pango_attr_foreground_new(0, 0, 0xEEEE)); else if (c) ADD(pango_attr_foreground_new((guint16)(PAL[c][0] * 257), (guint16)(PAL[c][1] * 257), (guint16)(PAL[c][2] * 257)));
	if (ST_FONT(s)) ADD(pango_attr_family_new(FONTS[ST_FONT(s)]));
	if (ST_SIZE(s)) ADD(pango_attr_size_new(SIZES_PT[ST_SIZE(s)] * PANGO_SCALE));
#undef ADD
}
static struct rtl *rt_build(cairo_t *cr, double W, bool hl) {
	struct edit *e = &ed[3]; size_t n = strlen(e->buf); int np = 1; for (size_t i = 0; i < n; i++) if (e->buf[i] == '\n') np++;
	struct rtl *l = g_new0(struct rtl, 1); l->p = g_new0(struct para, np); l->n = np; size_t sa = 0, sb = 0; bool sel = hl && c_focus == 3 && ed_selrange(e, &sa, &sb);
	PangoFontDescription *fd = pango_font_description_from_string(F); if (stat_.on && stat_.font[0]) pango_font_description_set_family(fd, stat_.font); if (stat_.on && stat_.pt > 0) pango_font_description_set_size(fd, (int)(stat_.pt * PANGO_SCALE)); size_t a = 0; double y = stat_.on ? stat_.mt : 0; int prevlist = 0, prevind = -1, num = 0;
	for (int i = 0; i < np; i++) {
		struct para *p = &l->p[i]; const char *nl = memchr(e->buf + a, '\n', n - a); size_t b = nl ? (size_t)(nl - e->buf) : n; p->a = a; p->b = b; p->pa = nl ? e->sty[b] : end_pa;
		int al = PA_AL(p->pa), list = PA_LIST(p->pa), ind = PA_IND(p->pa); p->x0 = (stat_.on ? stat_.ml : 14) + ind * IND_PX + (list ? LIST_PX : 0); p->w = fmax(40, W - (p->x0 - 14));
		gunichar c0 = b - a == 3 ? g_utf8_get_char(e->buf + a) : 0;
		if (c0 == 0xE000) { p->kind = 1; p->h = 18; }
		else if (c0 >= 0xE100 && c0 < 0xE110 && (int)(c0 - 0xE100) < n_pics) { p->kind = 2; p->pic = (int)(c0 - 0xE100); struct pic *pc = &pics[p->pic]; double dw = fmin(pc->w, fmin(p->w, 480)); p->h = pc->h * dw / pc->w + 4; p->w = dw; }
		else {
			p->lay = pango_cairo_create_layout(cr); pango_layout_set_font_description(p->lay, fd); pango_layout_set_width(p->lay, (int)(p->w * PANGO_SCALE)); pango_layout_set_wrap(p->lay, PANGO_WRAP_WORD_CHAR);
			pango_layout_set_alignment(p->lay, al == 1 ? PANGO_ALIGN_CENTER : al == 2 ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT); pango_layout_set_justify(p->lay, al == 3);
			char *t = g_strndup(e->buf + a, b - a); pango_layout_set_text(p->lay, t, -1); g_free(t); PangoAttrList *at = pango_attr_list_new();
			for (size_t k = a; k < b;) { size_t m = k + 1; while (m < b && e->sty[m] == e->sty[k] && e->lk[m] == e->lk[k]) m++; rt_attrs(at, e->sty[k], e->lk[k], k - a, m - a); k = m; }
			if (sel) { size_t x = sa > a ? sa : a, z = sb < b ? sb : b; if (x < z) { PangoAttribute *bg = pango_attr_background_new(51 * 257, 153 * 257, 255 * 257); bg->start_index = (guint)(x - a); bg->end_index = (guint)(z - a); pango_attr_list_change(at, bg);
				PangoAttribute *fg = pango_attr_foreground_new(65535, 65535, 65535); fg->start_index = (guint)(x - a); fg->end_index = (guint)(z - a); pango_attr_list_change(at, fg); } }
			pango_layout_set_attributes(p->lay, at); pango_attr_list_unref(at); int lw, lh; pango_layout_get_pixel_size(p->lay, &lw, &lh); p->h = lh;
		}
		if (list == 1) { num = (prevlist == 1 && prevind == ind) ? num + 1 : 1; p->num = num; } else num = 0; prevlist = list; prevind = ind;
		p->y = y; y += p->h; a = b + 1;
	}
	pango_font_description_free(fd); l->h = y; return l;
}
static void rt_cursor(struct rtl *l, size_t pos, double *x, double *y, double *h) {
	struct para *p = &l->p[l->n - 1]; for (int i = 0; i < l->n; i++) if (pos <= l->p[i].b) { p = &l->p[i]; break; }
	if (!p->lay) { *x = pos <= p->a ? p->x0 : p->x0 + p->w; *y = p->y; *h = p->h - 2; return; }
	PangoRectangle sr; pango_layout_get_cursor_pos(p->lay, (int)(pos - p->a), &sr, NULL); *x = p->x0 + sr.x / PANGO_SCALE; *y = p->y + sr.y / PANGO_SCALE; *h = sr.height / PANGO_SCALE;
}
static void rt_hit(struct rtl *l, double x, double y, size_t *k) {
	struct para *p = &l->p[l->n - 1]; for (int i = 0; i < l->n; i++) if (y < l->p[i].y + l->p[i].h) { p = &l->p[i]; break; }
	if (!p->lay) { *k = x < p->x0 + p->w / 2 ? p->a : p->b; return; }
	int idx, tr; pango_layout_xy_to_index(p->lay, (int)((x - p->x0) * PANGO_SCALE), (int)((y - p->y) * PANGO_SCALE), &idx, &tr);
	const char *t = pango_layout_get_text(p->lay), *q = t + idx; while (tr-- > 0 && *q) q = g_utf8_next_char(q); *k = p->a + (size_t)(q - t); if (*k > p->b) *k = p->b;
}

/* the message as HTML (with the plain-text alternative) when anything in it is formatted */
static bool rt_has_format(void) { struct edit *e = &ed[3]; if (stat_.on || end_pa) return true; size_t n = strlen(e->buf); for (size_t i = 0; i < n; i++) if (e->sty[i] || e->lk[i] || (unsigned char)e->buf[i] == 0xEE) return true; return false; }
static void html_esc(GString *g, const char *s, size_t n) { for (size_t i = 0; i < n; i++) { char c = s[i]; if (c == '&') g_string_append(g, "&amp;"); else if (c == '<') g_string_append(g, "&lt;"); else if (c == '>') g_string_append(g, "&gt;"); else if (c == '"') g_string_append(g, "&quot;"); else g_string_append_c(g, c); } }
static const char *inl_list[16]; static int n_inl;
static char *rt_html(void) {
	struct edit *e = &ed[3]; size_t n = strlen(e->buf); GString *g = g_string_new(NULL);
	if (stat_.on) { static const char *REP[4] = { "repeat", "repeat-x", "repeat-y", "no-repeat" }; if (stat_.img) { inl_list[0] = stat_.img_path; n_inl = 1; } else n_inl = 0;
		g_string_append_printf(g, "<html><body style=\"margin:0;%s%s\"><table width=\"100%%\" cellspacing=\"0\" cellpadding=\"0\"%s%s><tr><td style=\"padding:%dpx 8px 8px %dpx;vertical-align:top\"><div style=\"font-family:'%s',Arial,sans-serif;font-size:%gpt;color:#%02x%02x%02x;white-space:pre-wrap\">\n",
			stat_.has_bg ? "background-color:#" : "", stat_.has_bg ? g_strdup_printf("%02x%02x%02x", stat_.bgr, stat_.bgg, stat_.bgb) : "", stat_.img ? " background=\"cid:pic0@wayhorn\"" : "", stat_.has_bg ? g_strdup_printf(" bgcolor=\"#%02x%02x%02x\"", stat_.bgr, stat_.bgg, stat_.bgb) : "",
			(int)stat_.mt, (int)stat_.ml, stat_.font[0] ? stat_.font : "Segoe UI", stat_.pt > 0 ? stat_.pt : 10, stat_.r, stat_.g, stat_.b); (void)REP; }
	else { n_inl = 0; g_string_append(g, "<html><body><div style=\"font-family:Segoe UI,Arial,sans-serif;font-size:10pt;white-space:pre-wrap\">\n"); }
	int pos_of[16]; for (int i = 0; i < 16; i++) pos_of[i] = -1; int open = 0, open_ind = -1; size_t a = 0;
	for (int pi = 0;; pi++) {
		const char *nl = memchr(e->buf + a, '\n', n - a); size_t b = nl ? (size_t)(nl - e->buf) : n; uint16_t pa = nl ? e->sty[b] : end_pa; int al = PA_AL(pa), list = PA_LIST(pa), ind = PA_IND(pa);
		if ((list != open || (list && ind != open_ind))) { if (open) g_string_append(g, open == 1 ? "</ol>\n" : "</ul>\n"); open = list; open_ind = ind; if (list) g_string_append_printf(g, "<%s style=\"margin:0 0 0 %dpx;padding-left:24px\">\n", list == 1 ? "ol" : "ul", ind * 24); }
		static const char *AL[4] = { "left", "center", "right", "justify" }; gunichar c0 = b - a == 3 ? g_utf8_get_char(e->buf + a) : 0;
		if (c0 == 0xE000) g_string_append(g, "<hr>\n");
		else if (c0 >= 0xE100 && c0 < 0xE110 && (int)(c0 - 0xE100) < n_pics) { int k = (int)(c0 - 0xE100); if (pos_of[k] < 0) { pos_of[k] = n_inl; inl_list[n_inl++] = pics[k].path; } double dw = fmin(pics[k].w, 480);
			g_string_append_printf(g, "<div style=\"text-align:%s\"><img src=\"cid:pic%d@wayhorn\" width=\"%d\" height=\"%d\"></div>\n", AL[al], pos_of[k], (int)dw, (int)(pics[k].h * dw / pics[k].w)); }
		else {
			if (list) g_string_append(g, "<li>"); else g_string_append_printf(g, "<div style=\"text-align:%s;margin-left:%dpx\">", AL[al], ind * 24);
			if (b == a) g_string_append(g, "<br>");
			for (size_t k = a; k < b;) { size_t m = k + 1; while (m < b && e->sty[m] == e->sty[k] && e->lk[m] == e->lk[k]) m++; uint16_t s = e->sty[k]; uint8_t lk = e->lk[k];
				if (lk) g_string_append_printf(g, "<a href=\"%s\">", links[lk]); g_string_append(g, "<span style=\"");
				if (s & ST_B) g_string_append(g, "font-weight:bold;"); if (s & ST_I) g_string_append(g, "font-style:italic;"); if (s & ST_U) g_string_append(g, "text-decoration:underline;");
				if (ST_COL(s)) g_string_append_printf(g, "color:#%02x%02x%02x;", PAL[ST_COL(s)][0], PAL[ST_COL(s)][1], PAL[ST_COL(s)][2]);
				if (ST_FONT(s)) g_string_append_printf(g, "font-family:'%s';", FONTS[ST_FONT(s)]); if (ST_SIZE(s)) g_string_append_printf(g, "font-size:%dpt;", SIZES_PT[ST_SIZE(s)]);
				g_string_append(g, "\">"); html_esc(g, e->buf + k, m - k); g_string_append(g, "</span>"); if (lk) g_string_append(g, "</a>"); k = m; }
			g_string_append(g, list ? "</li>\n" : "</div>\n");
		}
		if (!nl) break; a = b + 1; (void)pi;
	}
	if (open) g_string_append(g, open == 1 ? "</ol>\n" : "</ul>\n"); g_string_append(g, stat_.on ? "</div></td></tr></table></body></html>\n" : "</div></body></html>\n"); return g_string_free(g, FALSE);
}
static char *rt_plain(void) {
	struct edit *e = &ed[3]; size_t n = strlen(e->buf); GString *g = g_string_new(NULL); size_t a = 0; int num = 0, prevlist = 0, prevind = -1;
	for (;;) {
		const char *nl = memchr(e->buf + a, '\n', n - a); size_t b = nl ? (size_t)(nl - e->buf) : n; uint16_t pa = nl ? e->sty[b] : end_pa; int list = PA_LIST(pa), ind = PA_IND(pa); gunichar c0 = b - a == 3 ? g_utf8_get_char(e->buf + a) : 0;
		if (c0 == 0xE000) g_string_append(g, "----------------------------------------"); else if (c0 >= 0xE100 && c0 < 0xE110) g_string_append(g, "[image]");
		else { for (int k = 0; k < ind * 2; k++) g_string_append_c(g, ' '); if (list == 1) { num = (prevlist == 1 && prevind == ind) ? num + 1 : 1; g_string_append_printf(g, "%d. ", num); } else { num = 0; if (list == 2) g_string_append(g, "\xE2\x80\xA2 "); }
			for (size_t k = a; k < b;) { size_t m = k + 1; while (m < b && e->lk[m] == e->lk[k]) m++; g_string_append_len(g, e->buf + k, m - k); if (e->lk[k]) { char *t = g_strndup(e->buf + k, m - k); if (strcmp(t, links[e->lk[k]])) g_string_append_printf(g, " (%s)", links[e->lk[k]]); g_free(t); } k = m; } }
		prevlist = list; prevind = ind; if (!nl) break; g_string_append_c(g, '\n'); a = b + 1;
	}
	return g_string_free(g, FALSE);
}

static void fwd_cleanup(void) {                              /* the temporary copies of forwarded attachments */
	for (int i = 0; i < n_att; i++) if (att_path[i] && strstr(att_path[i], "/wayhorn-fwd-")) { unlink(att_path[i]); char *d = g_path_get_dirname(att_path[i]); rmdir(d); g_free(d); }
}
static void compose_load(const char *path) {                /* to= cc= subject= inreplyto= refs= then a line "---" and the body */
	for (int i = 0; i < 3; i++) ed_init(&ed[i], 1200); ed_init(&ed[3], 200000); ed[3].sty = g_malloc0(200000 * sizeof(uint16_t)); ed[3].lk = g_malloc0(200000);
	char *txt = NULL; if (!path || !g_file_get_contents(path, &txt, NULL, NULL)) return;
	char *body = strstr(txt, "\n---\n"); if (body) { *body = 0; body += 5; }
	char **ls = g_strsplit(txt, "\n", -1);
	for (int i = 0; ls[i]; i++) { if (!strncmp(ls[i], "to=", 3)) ed_set(&ed[0], ls[i] + 3); else if (!strncmp(ls[i], "cc=", 3)) ed_set(&ed[1], ls[i] + 3); else if (!strncmp(ls[i], "subject=", 8)) ed_set(&ed[2], ls[i] + 8);
		else if (!strncmp(ls[i], "inreplyto=", 10)) snprintf(c_inreply, sizeof c_inreply, "%s", ls[i] + 10); else if (!strncmp(ls[i], "refs=", 5)) snprintf(c_refs, sizeof c_refs, "%s", ls[i] + 5); else if (!strncmp(ls[i], "stationery=", 11)) load_stationery(ls[i] + 11); else if (!strncmp(ls[i], "drafts=", 7)) snprintf(drafts_path, sizeof drafts_path, "%s", ls[i] + 7); else if (!strncmp(ls[i], "replaces=", 9)) snprintf(replaces_mid, sizeof replaces_mid, "%s", ls[i] + 9); else if (!strncmp(ls[i], "attach=", 7) && n_att < 16 && g_file_test(ls[i] + 7, G_FILE_TEST_IS_REGULAR)) att_path[n_att++] = g_strdup(ls[i] + 7); }
	g_strfreev(ls); { const char *ta = getenv("WAYHORN_MAIL_ATTACH"); if (ta && *ta && g_file_test(ta, G_FILE_TEST_IS_REGULAR)) att_path[n_att++] = g_strdup(ta); }           /* tests: pre-attach a file */
	if (body) { snprintf(ed[3].buf, ed[3].cap, "%s", body); } ed[3].cur = 0; c_focus = ed[0].buf[0] ? 3 : 0; g_free(txt); unlink(path); init_hash = compose_hash();
}

static unsigned compose_hash(void) { GString *g = g_string_new(ed[0].buf); g_string_append_printf(g, "\1%s\1%s\1%s\1%d\1%d", ed[1].buf, ed[2].buf, ed[3].buf, n_att, n_pics); unsigned h = g_str_hash(g->str); g_string_free(g, TRUE); return h; }
static char *send_html, *send_plain;
static void prep_send_body(void) { bool rich = rt_has_format(); g_free(send_html); g_free(send_plain); n_inl = 0; send_html = rich ? rt_html() : NULL; send_plain = rich ? rt_plain() : g_strdup(ed[3].buf); }
static void draft_delete(const char *path, const char *mid, const char *tok) {          /* the saved draft that this one replaces */
	CURL *c = imap_open(tok); char *base = imap_url(path, NULL); char cmd[400]; snprintf(cmd, sizeof cmd, "SEARCH HEADER Message-ID \"%s\"", mid); char *r = imap_get(c, base, cmd); bool any = false;
	if (r) { const char *q = strstr(r, "SEARCH"); if (q) { q += 6; while (*q) { while (*q && !isdigit((unsigned char)*q)) q++; if (!*q) break; int n = atoi(q); char sc[80]; snprintf(sc, sizeof sc, "STORE %d +FLAGS (\\Deleted)", n); char *x = imap_get(c, base, sc); g_free(x); any = true; while (isdigit((unsigned char)*q)) q++; } } g_free(r); }
	if (any) { char *x = imap_get(c, base, "EXPUNGE"); g_free(x); } g_free(base); curl_easy_cleanup(c);
}
static bool draft_save_sync(char *err, size_t en) {          /* build the message from the window and append it to the Drafts folder */
	if (!drafts_path[0]) { snprintf(err, en, "The Drafts folder is not known."); return false; } char tok[2100]; if (!ma_google_token(email, tok, sizeof tok, err, en)) return false;
	size_t len = 0; char *msg = ms_build_draft(email, ed[0].buf, ed[1].buf, ed[2].buf, send_plain, send_html, inl_list, n_inl, c_inreply, c_refs, (const char *const *)att_path, n_att, &len); if (!msg) { snprintf(err, en, "Could not build the draft."); return false; }
	char *nm = mm_header(msg, "Message-ID"); bool ok = ms_append(drafts_path, email, tok, msg, len, err, en);
	if (ok) { if (replaces_mid[0]) draft_delete(drafts_path, replaces_mid, tok); snprintf(replaces_mid, sizeof replaces_mid, "%s", nm ? nm : ""); init_hash = compose_hash(); } g_free(nm); g_free(msg); return ok;
}
static char c_note[100];
static void *draft_thread(void *arg) { bool quit = arg != NULL; char err[300] = ""; snprintf(c_note, sizeof c_note, "Saving the draft..."); bool ok = draft_save_sync(err, sizeof err); if (ok) { time_t tt = time(NULL); struct tm tm; localtime_r(&tt, &tm); strftime(c_note, sizeof c_note, "Draft saved at %H:%M", &tm); } else c_note[0] = 0; g_mutex_lock(&mu); snprintf(send_err, sizeof send_err, "%s", ok ? "" : err); g_mutex_unlock(&mu); draft_busy = false; if (quit && ok) want_quit = true; uint64_t one = 1; if (write(efd, &one, 8)) {} return NULL; }
static void start_draft_save(bool quit) { if (draft_busy || sending) return; prep_send_body(); draft_busy = true; pthread_t th; if (pthread_create(&th, NULL, draft_thread, quit ? (void *)1 : NULL) == 0) pthread_detach(th); else draft_busy = false; }
static void *close_thread(void *arg) {                       /* closing a changed message: Save / Don't Save / Cancel */
	(void)arg; char *argv[] = { "wayhorn-dialog", "--question", "--title=Wayhorn Mail", "--text=Do you want to save changes to this message?", "--ok-label=Save", "--cancel-label=Don't Save", "--extra-button=Cancel", NULL }; char *out = NULL; int st = 0; bool save = false, cancel = false;
	if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL)) { if (out && strstr(out, "Cancel")) cancel = true; else if (WIFEXITED(st) && WEXITSTATUS(st) == 0) save = true; } else save = false;
	g_free(out); if (cancel) { draft_busy = false; return NULL; } if (save) { char err[300] = ""; if (!draft_save_sync(err, sizeof err)) { g_mutex_lock(&mu); snprintf(send_err, sizeof send_err, "%s", err); g_mutex_unlock(&mu); draft_busy = false; uint64_t one = 1; if (write(efd, &one, 8)) {} return NULL; } }
	want_quit = true; uint64_t one = 1; if (write(efd, &one, 8)) {} return NULL;
}
static void *send_thread(void *arg) {
	(void)arg; char tok[2100], err[300]; bool ok = false; send_err[0] = 0;
	tok[0] = 0; bool have = !getenv("WAYHORN_MAIL_OFFLINE") && (getenv("WAYHORN_MAIL_DUMP") != NULL || ma_google_token(email, tok, sizeof tok, err, sizeof err)); err[0] = 0;       /* no token (offline): the message is queued in the Outbox */
	ok = ms_send(email, ed[0].buf, ed[1].buf, ed[2].buf, send_plain, send_html, inl_list, n_inl, c_inreply, c_refs, have ? tok : NULL, (const char *const *)att_path, n_att, err, sizeof err); if (!ok) snprintf(send_err, sizeof send_err, "%s", err);
	if (ok) { mc_record(ed[0].buf); mc_record(ed[1].buf); if (have && replaces_mid[0] && drafts_path[0]) draft_delete(drafts_path, replaces_mid, tok); }
	g_mutex_lock(&mu); sending = false; send_done = ok; g_mutex_unlock(&mu); uint64_t one = 1; if (write(efd, &one, 8)) {} return NULL;
}
static void compose_send(void) {
	if (sending) return; if (!ed[0].buf[0]) { snprintf(send_err, sizeof send_err, "Type an e-mail address in the To box."); c_focus = 0; dirty = true; return; }
	double total = 0; for (int i = 0; i < n_att; i++) { struct stat st; if (stat(att_path[i], &st) == 0) total += (double)st.st_size; } if (total > 24 * 1024 * 1024) { snprintf(send_err, sizeof send_err, "The attachments are bigger than 24 MB, the limit for Gmail."); dirty = true; return; }
	prep_send_body();
	sending = true; send_err[0] = 0; pthread_t th; if (pthread_create(&th, NULL, send_thread, NULL) == 0) pthread_detach(th); else sending = false; dirty = true;
}
static void *attach_thread(void *arg) {                     /* the file chooser (wayhorn-dialog) runs off the UI thread */
	(void)arg; char *argv[] = { "wayhorn-dialog", "--file-selection", "--multiple", "--separator=\n", "--title=Insert Attachment", NULL }; char *out = NULL; int st = 0;
	if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL) && out && WIFEXITED(st) && WEXITSTATUS(st) == 0) {
		char **ls = g_strsplit(out, "\n", -1); g_mutex_lock(&mu); for (int i = 0; ls[i]; i++) if (ls[i][0] == '/' && n_att < 16) att_path[n_att++] = g_strdup(ls[i]); g_mutex_unlock(&mu); g_strfreev(ls); }
	g_free(out); uint64_t one = 1; if (write(efd, &one, 8)) {} return NULL;
}
static void compose_attach(void) { pthread_t th; if (pthread_create(&th, NULL, attach_thread, NULL) == 0) pthread_detach(th); }
static void fmt_size(double b, char *o, size_t n) { if (b < 1024) snprintf(o, n, "%d B", (int)b); else if (b < 1048576) snprintf(o, n, "%.0f KB", b / 1024); else snprintf(o, n, "%.1f MB", b / 1048576); }

static double att_row_y(void) { return CF_Y + 3 * CF_ROW; }
static double body_top(void) { return CF_Y + 3 * CF_ROW + 11 + (n_att ? 26 : 0) + FMT_H + 4; }
static double chip_x[16], chip_w[16];
enum { FB_FONT = 1, FB_SIZE, FB_PARA, FB_BOLD, FB_ITAL, FB_UL, FB_COLOR, FB_NUM, FB_BUL, FB_OUT, FB_IND, FB_AL, FB_AC, FB_AR, FB_AJ, FB_HR, FB_LINK, FB_PIC };
static const struct { int x, w, id; } FMT[] = { { 9, 170, FB_FONT }, { 187, 42, FB_SIZE }, { 236, 26, FB_PARA }, { 267, 22, FB_BOLD }, { 291, 22, FB_ITAL }, { 313, 22, FB_UL }, { 336, 26, FB_COLOR }, { 368, 22, FB_NUM }, { 392, 22, FB_BUL },
	{ 414, 22, FB_OUT }, { 437, 22, FB_IND }, { 467, 22, FB_AL }, { 490, 22, FB_AC }, { 513, 22, FB_AR }, { 537, 22, FB_AJ }, { 567, 22, FB_HR }, { 590, 22, FB_LINK }, { 613, 22, FB_PIC } };
static int hover_fmt, pop_kind, pop_hover = -1; static double pop_x, pop_y, pop_w, pop_h;       /* pop_kind: 1 font, 2 size, 3 colour, 4 paragraph style */
static const char *PARA_NAMES[5] = { "Normal", "Heading 1", "Heading 2", "Heading 3", "Preformatted" };
static double fmt_y(void) { return body_top() - FMT_H - 6; }
static int fmt_hit(double x, double y) { double fy = fmt_y(); if (y < fy || y >= fy + 22) return 0; for (size_t i = 0; i < sizeof FMT / sizeof *FMT; i++) if (x >= FMT[i].x && x < FMT[i].x + FMT[i].w) return FMT[i].id; return 0; }
static void draw_fmt_state(cairo_t *cr) {
	double fy = fmt_y(); bool on = c_focus == 3; uint16_t pa = on ? para_pa(&ed[3], ed[3].cur) : 0;
	for (size_t i = 0; i < sizeof FMT / sizeof *FMT; i++) {
		int id = FMT[i].id; bool act = on && ((id == FB_BOLD && (cur_sty & ST_B)) || (id == FB_ITAL && (cur_sty & ST_I)) || (id == FB_UL && (cur_sty & ST_U)) || (id == FB_NUM && PA_LIST(pa) == 1) || (id == FB_BUL && PA_LIST(pa) == 2) || (id == FB_AL && PA_AL(pa) == 0) || (id == FB_AC && PA_AL(pa) == 1) || (id == FB_AR && PA_AL(pa) == 2) || (id == FB_AJ && PA_AL(pa) == 3));
		bool hv = hover_fmt == id && on && id > FB_SIZE;
		if (act || hv) { rrect(cr, FMT[i].x + .5, fy + .5, FMT[i].w - 1, 21, 3); col(cr, 170, 200, 245, act ? 0.55 : 0.3); cairo_fill_preserve(cr); col(cr, 100, 140, 205, act ? .9 : .6); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
	}
	if (on) { cairo_surface_t *fi = strip("c_fmt"); static const struct { int cx; const char *t; int st; } GL[4] = { { 278, "B", ST_B }, { 302, "I", ST_I }, { 324, "U", ST_U }, { 346, "A", 0 } };
		for (int g = 0; g < 4; g++) { double bx = GL[g].cx - 9, bw = g == 3 ? 15 : 18;                         /* the crop shows these four greyed: repaint them as enabled */
			if (fi) { cairo_save(cr); cairo_translate(cr, bx, fy - 2); cairo_scale(cr, bw, 1); cairo_set_source_surface(cr, fi, -265, 0); cairo_rectangle(cr, 0, 0, 1, 26); cairo_fill(cr); cairo_restore(cr); }
			PangoLayout *ly = pango_cairo_create_layout(cr); PangoFontDescription *fd = pango_font_description_from_string(F); if (g == 0) pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD); if (g == 1) { pango_font_description_set_style(fd, PANGO_STYLE_ITALIC); pango_font_description_set_family(fd, "Serif"); }
			pango_layout_set_font_description(ly, fd); pango_font_description_free(fd); pango_layout_set_text(ly, GL[g].t, -1); if (g == 2) { PangoAttrList *al = pango_attr_list_new(); pango_attr_list_insert(al, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE)); pango_layout_set_attributes(ly, al); pango_attr_list_unref(al); }
			int lw, lh; pango_layout_get_pixel_size(ly, &lw, &lh); col(cr, 30, 36, 60, 1); cairo_move_to(cr, GL[g].cx - lw / 2.0 - (g == 3 ? 3 : 0), fy + 10 - lh / 2.0 - (g == 3 ? 1 : 0)); pango_cairo_show_layout(cr, ly); g_object_unref(ly); }
		col(cr, 255, 255, 255, 1); cairo_rectangle(cr, 11, fy + 2, 150, 17); cairo_fill(cr); cairo_rectangle(cr, 189, fy + 2, 28, 17); cairo_fill(cr);
		text(cr, ST_FONT(cur_sty) ? FONTS[ST_FONT(cur_sty)] : (stat_.on && stat_.font[0] ? stat_.font : "Segoe UI"), 14, fy + 3, 144, 0, 0, 0, 0); char sz[8]; snprintf(sz, sizeof sz, "%d", ST_SIZE(cur_sty) ? SIZES_PT[ST_SIZE(cur_sty)] : (stat_.on && stat_.pt > 0 ? (int)stat_.pt : 9)); text(cr, sz, 193, fy + 3, 24, 0, 0, 0, 0);
		int c = ST_COL(cur_sty); col(cr, PAL[c][0], PAL[c][1], PAL[c][2], 1); cairo_rectangle(cr, 339, fy + 17, 12, 3); cairo_fill(cr); }
}
static void pop_open(int kind, double x) {
	pop_kind = kind; pop_x = x; pop_y = fmt_y() + 22; pop_hover = -1;
	pop_w = kind == 1 ? 170 : kind == 2 ? 54 : kind == 3 ? 94 : 150; pop_h = kind == 1 ? 8 * 20 + 4 : kind == 2 ? 8 * 20 + 4 : kind == 3 ? 94 : 5 * 20 + 4;
}
static int pop_at(double x, double y) {
	if (!pop_kind || x < pop_x || x >= pop_x + pop_w || y < pop_y || y >= pop_y + pop_h) return -1;
	if (pop_kind == 3) { int c = (int)((x - pop_x - 3) / 22), rw = (int)((y - pop_y - 3) / 22); return c >= 0 && c < 4 && rw >= 0 && rw < 4 ? rw * 4 + c : -1; }
	int i = (int)((y - pop_y - 2) / 20); int n = pop_kind == 4 ? 5 : 8; return i >= 0 && i < n ? i : -1;
}
static void draw_popup(cairo_t *cr) {
	if (!pop_kind) return; rrect(cr, pop_x + .5, pop_y + .5, pop_w, pop_h, 2); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, 120, 130, 150, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	if (pop_kind == 3) { for (int i = 0; i < 16; i++) { double cx = pop_x + 3 + (i % 4) * 22, cy = pop_y + 3 + (i / 4) * 22; col(cr, PAL[i][0], PAL[i][1], PAL[i][2], 1); cairo_rectangle(cr, cx + 2, cy + 2, 18, 18); cairo_fill(cr); col(cr, pop_hover == i ? 40 : 150, pop_hover == i ? 90 : 150, pop_hover == i ? 220 : 160, 1); cairo_rectangle(cr, cx + 1.5, cy + 1.5, 19, 19); cairo_set_line_width(cr, pop_hover == i ? 2 : 1); cairo_stroke(cr); } return; }
	int n = pop_kind == 4 ? 5 : 8;
	for (int i = 0; i < n; i++) { double ry = pop_y + 2 + i * 20; if (pop_hover == i) { col(cr, 51, 153, 255, 1); cairo_rectangle(cr, pop_x + 2, ry, pop_w - 3, 20); cairo_fill(cr); } int hv = pop_hover == i; char buf[16]; const char *t;
		if (pop_kind == 1) t = i ? FONTS[i] : "Segoe UI"; else if (pop_kind == 2) { snprintf(buf, sizeof buf, "%d", i ? SIZES_PT[i] : 9); t = buf; } else t = PARA_NAMES[i];
		text(cr, t, pop_x + 8, ry + 3, pop_w - 12, 0, hv ? 255 : 0, hv ? 255 : 0, hv ? 255 : 0); }
}
static char sugg[8][260]; static int n_sugg, sugg_sel = -1, sugg_field;         /* address suggestions under To / Cc */
static size_t sugg_tokstart(struct edit *e) { size_t k = e->cur; while (k > 0 && e->buf[k - 1] != ',' && e->buf[k - 1] != ';') k--; while (k < e->cur && e->buf[k] == ' ') k++; return k; }
static void sugg_update(void) {
	n_sugg = 0; sugg_sel = -1; if (c_focus > 1) return; struct edit *e = &ed[c_focus]; size_t ts = sugg_tokstart(e); char tok[120]; snprintf(tok, sizeof tok, "%.*s", (int)(e->cur - ts), e->buf + ts);
	if (!tok[0] || strchr(tok, '<')) return; n_sugg = mc_find(tok, sugg, 6); sugg_field = c_focus;
}
static void sugg_accept(int i) {
	struct edit *e = &ed[sugg_field]; size_t ts = sugg_tokstart(e); if (ts == e->cur && ts > 0 && !strchr(", ;", e->buf[ts - 1])) { ed_insert(e, ", ", 2); ts = e->cur; }
	ed_cut(e, ts, e->cur); e->cur = ts; e->anchor = -1; ed_insert(e, sugg[i], strlen(sugg[i])); ed_insert(e, ", ", 2); n_sugg = 0; sugg_sel = -1; c_focus = sugg_field;
}
static void sugg_all(int field) { c_focus = field; ed[field].cur = strlen(ed[field].buf); ed[field].anchor = -1; n_sugg = mc_find("", sugg, 8); sugg_field = field; sugg_sel = -1; }
static double sugg_w(void) { return fmin(G.w - 76, 470); }
static int sugg_at(double x, double y) { double y0 = CF_Y + (sugg_field + 1) * CF_ROW + 1; if (!n_sugg || x < 64 || x >= 64 + sugg_w() || y < y0 || y >= y0 + n_sugg * 20 + 4) return -1; int i = (int)((y - y0 - 2) / 20); return i >= 0 && i < n_sugg ? i : -1; }
static void draw_sugg(cairo_t *cr) {
	if (!n_sugg) return; double y0 = CF_Y + (sugg_field + 1) * CF_ROW + 1; cairo_rectangle(cr, 64.5, y0 + .5, sugg_w(), n_sugg * 20 + 4); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); col(cr, 120, 130, 150, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	for (int i = 0; i < n_sugg; i++) { double ry = y0 + 2 + i * 20; bool on = i == sugg_sel || (sugg_sel < 0 && i == 0 && 0); if (on) { col(cr, 51, 153, 255, 1); cairo_rectangle(cr, 66, ry, sugg_w() - 3, 20); cairo_fill(cr); } text(cr, sugg[i], 72, ry + 3, sugg_w() - 16, 0, on ? 255 : 0, on ? 255 : 0, on ? 255 : 0); }
}
static void pop_apply(int idx) {
	undo_push(false);
	if (pop_kind == 1) rt_set_field(7 << 10, (uint16_t)(idx << 10)); else if (pop_kind == 2) rt_set_field(7 << 7, (uint16_t)(idx << 7)); else if (pop_kind == 3) rt_set_field(15 << 3, (uint16_t)(idx << 3));
	else if (pop_kind == 4) { size_t a = ed[3].cur, b = ed[3].cur, xa, xb, ya, yb; ed_selrange(&ed[3], &a, &b); rt_para_bounds(a, &xa, &xb); rt_para_bounds(b, &ya, &yb); uint16_t mask = (uint16_t)((7 << 7) | (7 << 10) | ST_B), val = 0;
		if (idx == 1) val = (6 << 7) | ST_B; else if (idx == 2) val = (5 << 7) | ST_B; else if (idx == 3) val = (4 << 7) | ST_B; else if (idx == 4) val = 3 << 10;
		rt_style_range(xa, yb, mask, val); cur_sty = (uint16_t)((cur_sty & ~mask) | val); }
}

static void draw_compose(cairo_t *cr) {
	col(cr, 255, 255, 255, 1); cairo_paint(cr);
	col(cr, 240, 240, 240, 1); cairo_rectangle(cr, 0, TB_Y + TB_H, G.w, body_top() - TB_Y - TB_H); cairo_fill(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, MENU_H); cairo_pattern_add_color_stop_rgb(g, 0, 252 / 255., 253 / 255., 254 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.5, 229 / 255., 234 / 255., 245 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 223 / 255., 228 / 255., 244 / 255.); cairo_rectangle(cr, 0, 0, G.w, MENU_H); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	static const char *m[] = { "File", "Edit", "View", "Insert", "Format", "Tools", "Message", "Help" }; static const double MX[8] = { 10, 44, 79, 120, 166, 219, 265, 327 }; for (int i = 0; i < 8; i++) text(cr, m[i], MX[i], 3, 70, 0, 0, 0, 0);
	g = cairo_pattern_create_linear(0, TB_Y, 0, TB_Y + TB_H); cairo_pattern_add_color_stop_rgb(g, 0, 143 / 255., 187 / 255., 237 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.1, 70 / 255., 136 / 255., 212 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.4, 46 / 255., 91 / 255., 153 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.55, 24 / 255., 61 / 255., 118 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 50 / 255., 95 / 255., 158 / 255.); cairo_rectangle(cr, 0, TB_Y, G.w, TB_H); cairo_set_source(cr, g); cairo_fill(cr); cairo_pattern_destroy(g);
	{ cairo_surface_t *tbi = strip("c_tb"); if (tbi) { int tw = cairo_image_surface_get_width(tbi); cairo_save(cr); cairo_translate(cr, tw - 1, TB_Y); cairo_scale(cr, fmax(1, G.w - tw + 1), 1); cairo_set_source_surface(cr, tbi, -(tw - 1), 0); cairo_rectangle(cr, 0, 0, 1, 30); cairo_fill(cr); cairo_restore(cr); cairo_set_source_surface(cr, tbi, 0, TB_Y); cairo_paint(cr); } }
	{ cairo_surface_t *ct = tb_content_of(strip("c_tb")); for (int i = 0; i < 12; i++) if (hover_ctb == i || ctb_down == i) tb_button(cr, ct, TB_Y, CTBX[i][0], CTBX[i][1], ctb_down == i, 0, 0); }
	if (sending) { col(cr, 40, 70, 120, 0.7); cairo_rectangle(cr, 4, TB_Y + 3, 60, TB_H - 6); cairo_fill(cr); ui_text(cr, F, "Sending...", 8, TB_Y + 7, 70, 0, 1, 1, 1, 1, false); }
	for (int k = 0; k < 2; k++) { double bx = k ? 84 : 4, bw = k ? 74 : 78; if (0) if (hover_tb == k && !sending) { rrect(cr, bx, TB_Y + 3, bw, TB_H - 6, 3); col(cr, 255, 255, 255, 0.22); cairo_fill_preserve(cr); col(cr, 255, 255, 255, 0.5); cairo_set_line_width(cr, 1); cairo_stroke(cr); } }
	static const char *lb[3] = { "To:", "Cc:", "Subject:" };
	{ cairo_surface_t *li = strip("c_lbl"); if (li) { cairo_set_source_surface(cr, li, 0, 53); cairo_paint(cr); } }
	for (int i = 0; i < 3; i++) {
		double y = CF_Y + i * CF_ROW; (void)lb; double bx = 64, bw = G.w - 76; cairo_rectangle(cr, bx + .5, y + 3.5, bw, 21); col(cr, 255, 255, 255, 1); cairo_fill_preserve(cr); if (c_focus == i) col(cr, 70, 120, 210, 1); else col(cr, 146, 146, 146, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); if (c_focus != i) { col(cr, 113, 113, 113, 1); cairo_rectangle(cr, bx, y + 3, bw + 1, 1); cairo_fill(cr); col(cr, 218, 218, 218, 1); cairo_rectangle(cr, bx + 1, y + 4, bw - 1, 1); cairo_fill(cr); cairo_rectangle(cr, bx + 1, y + 4, 1, 20); cairo_fill(cr); }
		size_t sa, sb; if (ed_selrange(&ed[i], &sa, &sb)) { char c1 = ed[i].buf[sa]; ed[i].buf[sa] = 0; double w1 = ui_text_width(F, ed[i].buf); ed[i].buf[sa] = c1; char c2 = ed[i].buf[sb]; ed[i].buf[sb] = 0; double w2 = ui_text_width(F, ed[i].buf); ed[i].buf[sb] = c2; col(cr, 51, 153, 255, 1); cairo_rectangle(cr, bx + 5 + w1, y + 5, fmax(1, w2 - w1), 18); cairo_fill(cr); }
		text(cr, ed[i].buf, bx + 5, y + 7, bw - 10, 0, 0, 0, 0);
		if (c_focus == i) { char sv = ed[i].buf[ed[i].cur]; ed[i].buf[ed[i].cur] = 0; double cx = bx + 5 + ui_text_width(F, ed[i].buf); ed[i].buf[ed[i].cur] = sv; col(cr, 0, 0, 0, 1); cairo_rectangle(cr, cx, y + 6, 1, 16); cairo_fill(cr); }
	}
	if (n_att) { double y = att_row_y(); textb(cr, "Attach:", 12, y + 7, 70, 0, 0, 0, 0); double cx = 80;
		for (int i = 0; i < n_att && i < 16; i++) { char *bn = g_path_get_basename(att_path[i]); struct stat st; char sz[24] = ""; if (stat(att_path[i], &st) == 0) fmt_size((double)st.st_size, sz, sizeof sz); char lab[300]; snprintf(lab, sizeof lab, "%s (%s)", bn, sz); g_free(bn);
			double w = fmin(ui_text_width(F, lab) + 40, G.w - cx - 12); chip_x[i] = cx; chip_w[i] = w; rrect(cr, cx + .5, y + 3.5, w, 21, 3); col(cr, 238, 243, 252, 1); cairo_fill_preserve(cr); col(cr, 160, 178, 210, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
			icon(cr, "tb", 49, cx + 4, y + 6, 1); text(cr, lab, cx + 22, y + 7, w - 44, 0, 0, 0, 0); text(cr, "x", cx + w - 14, y + 6, 10, 0, 150, 40, 40); cx += w + 8; } }
	{ double fy = body_top() - FMT_H - 6; col(cr, 240, 240, 240, 1); cairo_rectangle(cr, 0, fy - 4, G.w, FMT_H + 6); cairo_fill(cr); col(cr, 146, 146, 146, 1); cairo_rectangle(cr, 0, fy - 4, G.w, 1); cairo_fill(cr);
	  cairo_pattern_t *fg = cairo_pattern_create_linear(0, fy, 0, fy + FMT_H - 4); cairo_pattern_add_color_stop_rgb(fg, 0, 245 / 255., 246 / 255., 252 / 255.); cairo_pattern_add_color_stop_rgb(fg, 1, 218 / 255., 224 / 255., 241 / 255.); cairo_rectangle(cr, 6, fy, G.w - 12, FMT_H - 4); cairo_set_source(cr, fg); cairo_fill(cr); cairo_pattern_destroy(fg);
	  { cairo_surface_t *fi = strip("c_fmt"); if (fi) { int fw = cairo_image_surface_get_width(fi); cairo_save(cr); cairo_translate(cr, fw - 1, fy - 2); cairo_scale(cr, fmax(1, G.w - fw + 1), 1); cairo_set_source_surface(cr, fi, -(fw - 1), 0); cairo_rectangle(cr, 0, 0, 1, 26); cairo_fill(cr); cairo_restore(cr); cairo_set_source_surface(cr, fi, 0, fy - 2); cairo_paint(cr); } } }
	draw_fmt_state(cr);
	col(cr, 146, 146, 146, 1); cairo_rectangle(cr, 0, body_top() - 7, G.w, 1); cairo_fill(cr);
	col(cr, 241, 237, 237, 1); cairo_rectangle(cr, 0, G.h - CS_H, G.w, CS_H); cairo_fill(cr);
	double top = body_top(), w = G.w - 40; cairo_save(cr); cairo_rectangle(cr, 0, top - 6, G.w, G.h - top + 6 - CS_H); cairo_clip(cr);
	draw_stationery_bg(cr, top, c_scroll, G.w, G.h - top + 6 - CS_H);
	struct rtl *l = rt_build(cr, w, true); double max = fmax(0, l->h + 30 - (G.h - top)); if (c_scroll > max) c_scroll = max;
	for (int i = 0; i < l->n; i++) { struct para *p = &l->p[i]; double py = top - c_scroll + p->y; if (py > G.h || py + p->h < top - 8) continue; int list = PA_LIST(p->pa);
		if (p->kind == 1) { col(cr, 128, 128, 128, 1); cairo_rectangle(cr, p->x0, py + 8, p->w, 2); cairo_fill(cr); }
		else if (p->kind == 2) { struct pic *pc = &pics[p->pic]; double sc = p->w / pc->w; cairo_save(cr); cairo_translate(cr, p->x0, py + 2); cairo_scale(cr, sc, sc); cairo_set_source_surface(cr, pc->surf, 0, 0); cairo_paint(cr); cairo_restore(cr); }
		else { cairo_move_to(cr, p->x0, py); if (stat_.on) col(cr, stat_.r, stat_.g, stat_.b, 1); else col(cr, 0, 0, 0, 1); pango_cairo_show_layout(cr, p->lay); }
		if (list == 2) { col(cr, 0, 0, 0, 1); cairo_arc(cr, p->x0 - 13, py + 9, 2.6, 0, 2 * M_PI); cairo_fill(cr); }
		else if (list == 1) { char nb[16]; snprintf(nb, sizeof nb, "%d.", p->num); text(cr, nb, p->x0 - 8 - ui_text_width(F, nb), py + 1, 30, 0, 0, 0, 0); } }
	if (c_focus == 3) { double cx, cy, ch; rt_cursor(l, ed[3].cur, &cx, &cy, &ch); col(cr, 0, 0, 0, 1); cairo_rectangle(cr, cx, top - c_scroll + cy, 1, ch); cairo_fill(cr); }
	rt_free(l); cairo_restore(cr);
	ui_scrollbar_v(cr, G.w - 18, body_top() - 6, G.h - body_top() + 6 - CS_H, 0, 40, false);
	col(cr, 241, 237, 237, 1); cairo_rectangle(cr, 0, G.h - CS_H, G.w, CS_H); cairo_fill(cr); if (c_note[0]) text(cr, c_note, 8, G.h - CS_H + 4, G.w - 20, 0, 60, 60, 60);
	if (send_err[0]) { rrect(cr, 80, G.h - 52, G.w - 160, 36, 4); col(cr, 255, 244, 214, 1); cairo_fill_preserve(cr); col(cr, 200, 150, 40, 1); cairo_stroke(cr); text(cr, send_err, 90, G.h - 42, G.w - 180, 0, 90, 40, 0); }
	draw_popup(cr); draw_sugg(cr);
}

static void paste_into(struct edit *e, bool multi) {
	char *t = clip_paste(); if (!t) return; if (!multi) for (char *c = t; *c; c++) if (*c == '\n' || *c == '\r') *c = ' '; else if (*c == '\t') *c = ' ';
	GString *g = g_string_new(NULL); for (const char *c = t; *c; c++) { if (*c == '\r') { if (c[1] != '\n') g_string_append_c(g, '\n'); } else g_string_append_c(g, *c); }
	ed_insert(e, g->str, g->len); g_string_free(g, TRUE); g_free(t);
}
/* hyperlink and picture choosers run off the UI thread; the result is applied when the loop wakes */
static char *pend_url, *pend_pic; static size_t link_a, link_b;
static void *link_thread(void *arg) {
	(void)arg; char *argv[] = { "wayhorn-dialog", "--entry", "--title=Insert Hyperlink", "--text=Hyperlink address:", "--entry-text=http://", NULL }; char *out = NULL; int st = 0;
	if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL) && out && WIFEXITED(st) && WEXITSTATUS(st) == 0) { g_strstrip(out); if (out[0] && strcmp(out, "http://")) { g_mutex_lock(&mu); pend_url = g_strdup(out); g_mutex_unlock(&mu); } }
	g_free(out); uint64_t one = 1; if (write(efd, &one, 8)) {} return NULL;
}
static void *pic_thread(void *arg) {
	(void)arg; char *argv[] = { "wayhorn-dialog", "--file-selection", "--title=Insert Picture", "--file-filter=Pictures | *.png *.jpg *.jpeg *.gif *.bmp *.webp", NULL }; char *out = NULL; int st = 0;
	if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL) && out && WIFEXITED(st) && WEXITSTATUS(st) == 0) { g_strstrip(out); if (out[0] == '/') { g_mutex_lock(&mu); pend_pic = g_strdup(out); g_mutex_unlock(&mu); } }
	g_free(out); uint64_t one = 1; if (write(efd, &one, 8)) {} return NULL;
}
static void compose_link(void) { size_t a, b; if (!ed_selrange(&ed[3], &a, &b)) a = b = ed[3].cur; link_a = a; link_b = b; pthread_t th; if (pthread_create(&th, NULL, link_thread, NULL) == 0) pthread_detach(th); }
static void compose_picture(void) { pthread_t th; if (pthread_create(&th, NULL, pic_thread, NULL) == 0) pthread_detach(th); }
static void rt_insert_block(gunichar ch) {
	struct edit *e = &ed[3]; char u[8]; int n = g_unichar_to_utf8(ch, u); ed_delsel(e); if (e->cur > 0 && e->buf[e->cur - 1] != '\n') ed_insert(e, "\n", 1);
	uint16_t sv = cur_sty; cur_sty = 0; ed_insert(e, u, (size_t)n); cur_sty = sv; ed_insert(e, "\n", 1);
}
static void compose_pending(void) {
	g_mutex_lock(&mu); char *url = pend_url, *pic = pend_pic; if (url || pic) { g_mutex_unlock(&mu); undo_push(false); g_mutex_lock(&mu); } pend_url = pend_pic = NULL; g_mutex_unlock(&mu); struct edit *e = &ed[3];
	if (url) { int idx = n_links < 64 ? n_links++ : 63; g_free(links[idx]); links[idx] = url;
		if (link_a < link_b) { for (size_t i = link_a; i < link_b && e->buf[i]; i++) if (e->buf[i] != '\n') e->lk[i] = (uint8_t)idx; }
		else { e->anchor = -1; e->cur = link_a; cur_lk = (uint8_t)idx; ed_insert(e, url, strlen(url)); cur_lk = 0; } }
	if (pic) { GdkPixbuf *pb = n_pics < 16 ? gdk_pixbuf_new_from_file(pic, NULL) : NULL;
		if (!pb) snprintf(send_err, sizeof send_err, n_pics < 16 ? "That picture could not be opened." : "Too many pictures in this message.");
		else { int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), ch = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb); const guchar *px = gdk_pixbuf_get_pixels(pb);
			cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); cairo_surface_flush(sf); uint8_t *d = cairo_image_surface_get_data(sf); int st = cairo_image_surface_get_stride(sf);
			for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { const guchar *q = px + (size_t)y * rs + (size_t)x * ch; uint32_t a = ch == 4 ? q[3] : 255; ((uint32_t *)(d + (size_t)y * st))[x] = a << 24 | (q[0] * a / 255) << 16 | (q[1] * a / 255) << 8 | (q[2] * a / 255); }
			cairo_surface_mark_dirty(sf); g_object_unref(pb); pics[n_pics] = (struct pic){ pic, sf, w, h }; pic = NULL; rt_insert_block(0xE100 + (gunichar)n_pics); n_pics++; } g_free(pic); }
	dirty = true;
}
static void compose_drop(const char *uris, double x, double y) {      /* files dropped on the window: attachments, or pictures inline when dropped on the text */
	(void)x; char **ls = g_strsplit_set(uris, "\r\n", -1);
	for (int i = 0; ls[i]; i++) { if (strncmp(ls[i], "file://", 7)) continue; char *path = g_filename_from_uri(ls[i], NULL, NULL); if (!path) continue;
		if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) { g_free(path); continue; }
		gboolean unc = FALSE; char *ct = g_content_type_guess(path, NULL, 0, &unc); bool img = ct && g_str_has_prefix(ct, "image/") && !g_str_has_suffix(ct, "svg+xml"); g_free(ct);
		if (img && y >= body_top() - 8) { g_mutex_lock(&mu); g_free(pend_pic); pend_pic = path; g_mutex_unlock(&mu); compose_pending(); }
		else { if (n_att < 16) att_path[n_att++] = path; else g_free(path); } }
	g_strfreev(ls); dirty = true;
}
static void fmt_click(int id) {
	if (c_focus != 3) return; if (id != FB_FONT && id != FB_SIZE && id != FB_PARA && id != FB_COLOR && id != FB_LINK && id != FB_PIC) undo_push(false); struct edit *e = &ed[3]; double x = 0; for (size_t i = 0; i < sizeof FMT / sizeof *FMT; i++) if (FMT[i].id == id) x = FMT[i].x;
	switch (id) {
	case FB_FONT: pop_open(1, x); break; case FB_SIZE: pop_open(2, x); break; case FB_PARA: pop_open(4, x); break; case FB_COLOR: pop_open(3, x); break;
	case FB_BOLD: rt_toggle(ST_B); break; case FB_ITAL: rt_toggle(ST_I); break; case FB_UL: rt_toggle(ST_U); break;
	case FB_NUM: rt_para_apply(pa_list, 1); break; case FB_BUL: rt_para_apply(pa_list, 2); break; case FB_OUT: rt_para_apply(pa_indent, -1); break; case FB_IND: rt_para_apply(pa_indent, 1); break;
	case FB_AL: rt_para_apply(pa_align, 0); break; case FB_AC: rt_para_apply(pa_align, 1); break; case FB_AR: rt_para_apply(pa_align, 2); break; case FB_AJ: rt_para_apply(pa_align, 3); break;
	case FB_HR: rt_insert_block(0xE000); break; case FB_LINK: compose_link(); break; case FB_PIC: compose_picture(); break; }
	(void)e;
}
static void compose_key(xkb_keysym_t sym, uint32_t key, bool ctrl, bool shift) {
	struct edit *e = &ed[c_focus]; send_err[0] = 0;
	if (pop_kind) { pop_kind = 0; dirty = true; if (sym == XKB_KEY_Escape) return; }
	if (!ctrl && c_focus == 3) { bool print = sym >= 0x20 && sym < 0x7f; if (print || sym == XKB_KEY_BackSpace || sym == XKB_KEY_Delete || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) undo_push(print); else last_typing = false; }
	if (n_sugg && c_focus <= 1 && !ctrl) {
		if (sym == XKB_KEY_Down) { sugg_sel = (sugg_sel + 1) % n_sugg; dirty = true; return; } if (sym == XKB_KEY_Up) { sugg_sel = sugg_sel <= 0 ? n_sugg - 1 : sugg_sel - 1; dirty = true; return; }
		if (sym == XKB_KEY_Escape) { n_sugg = 0; dirty = true; return; } if ((sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) && sugg_sel >= 0) { sugg_accept(sugg_sel); dirty = true; return; }
		if (sym == XKB_KEY_Tab) { sugg_accept(sugg_sel >= 0 ? sugg_sel : 0); dirty = true; return; } }
	if (ctrl) {
		xkb_keysym_t lo = xkb_keysym_to_lower(sym);
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { compose_send(); return; }
		if (lo == XKB_KEY_s) { start_draft_save(false); return; }
		if (lo == XKB_KEY_a) { e->anchor = 0; e->cur = strlen(e->buf); dirty = true; return; }
		if (lo == XKB_KEY_z && c_focus == 3) { undo_do(shift); dirty = true; return; }
		if (lo == XKB_KEY_y && c_focus == 3) { undo_do(true); dirty = true; return; }
		if (lo == XKB_KEY_x || lo == XKB_KEY_v) undo_push(false);
		if (lo == XKB_KEY_c || lo == XKB_KEY_x) { char *t = ed_seltext(e); if (t) { clip_copy(t); g_free(t); if (lo == XKB_KEY_x) ed_delsel(e); } dirty = true; return; }
		if (lo == XKB_KEY_v) { paste_into(e, c_focus == 3); dirty = true; return; }
		if (c_focus == 3) { int id = lo == XKB_KEY_b ? FB_BOLD : lo == XKB_KEY_i ? FB_ITAL : lo == XKB_KEY_u ? FB_UL : lo == XKB_KEY_k ? FB_LINK : lo == XKB_KEY_l ? FB_AL : lo == XKB_KEY_e ? FB_AC : lo == XKB_KEY_r ? FB_AR : lo == XKB_KEY_j ? FB_AJ : 0; if (id) { fmt_click(id); dirty = true; } }
		return;
	}
	if (sym == XKB_KEY_Tab) { c_focus = (c_focus + 1) % 4; ed[c_focus].anchor = -1; rt_sync(); dirty = true; return; }
	bool mv = sym == XKB_KEY_Left || sym == XKB_KEY_Right || sym == XKB_KEY_Home || sym == XKB_KEY_End || ((sym == XKB_KEY_Up || sym == XKB_KEY_Down) && c_focus == 3);
	if (mv) { if (shift) { if (e->anchor < 0) e->anchor = (long)e->cur; } else e->anchor = -1; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		if (c_focus == 3) { size_t ps, pe; rt_para_bounds(e->cur, &ps, &pe); size_t sa, sb; if (PA_LIST(para_pa(e, e->cur)) && ps == pe && !ed_selrange(e, &sa, &sb)) rt_para_apply(pa_list_off, 0); else ed_insert(e, "\n", 1); }
		else { c_focus++; ed[c_focus].anchor = -1; } }
	else if (sym == XKB_KEY_BackSpace) ed_back(e); else if (sym == XKB_KEY_Delete) ed_del(e); else if (sym == XKB_KEY_Left) ed_left(e); else if (sym == XKB_KEY_Right) ed_right(e);
	else if (sym == XKB_KEY_Home) { if (c_focus == 3) { while (e->cur && e->buf[e->cur - 1] != '\n') e->cur--; } else e->cur = 0; }
	else if (sym == XKB_KEY_End) { if (c_focus == 3) { while (e->buf[e->cur] && e->buf[e->cur] != '\n') e->cur++; } else e->cur = strlen(e->buf); }
	else if ((sym == XKB_KEY_Up || sym == XKB_KEY_Down) && c_focus == 3) {
		cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4); cairo_t *cr = cairo_create(cs); struct rtl *l = rt_build(cr, G.w - 40, false); double cx, cy, ch; rt_cursor(l, e->cur, &cx, &cy, &ch);
		double ty = sym == XKB_KEY_Down ? cy + ch * 1.5 : cy - ch * 0.5; if (ty >= 0) { size_t k; rt_hit(l, cx, ty, &k); e->cur = k; } rt_free(l); cairo_destroy(cr); cairo_surface_destroy(cs); }
	else if (sym == XKB_KEY_Up) { c_focus = c_focus ? c_focus - 1 : 0; } else if (sym == XKB_KEY_Down) { c_focus = c_focus < 3 ? c_focus + 1 : 3; }
	else { char u[8]; int l = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u); if (l > 0 && (unsigned char)u[0] >= 32 && u[0] != 127) ed_insert(e, u, (size_t)l); }
	if (c_focus == 3 && !(sym >= 0x20 && sym < 0x7f) ) rt_sync();
	if (c_focus <= 1) sugg_update(); else n_sugg = 0;
	dirty = true;
}
/* where a click or drag lands: the field (0..3) and the byte position in it; -1 when it hits no text box */
static int compose_where(double x, double y, size_t *pos) {
	for (int i = 0; i < 3; i++) if (y >= CF_Y + i * CF_ROW && y < CF_Y + (i + 1) * CF_ROW) { size_t k = 0; double rel = x - 69; struct edit *e = &ed[i]; size_t n = strlen(e->buf);
		while (k < n) { size_t nx = k + 1; while (e->buf[nx] && ((unsigned char)e->buf[nx] & 0xC0) == 0x80) nx++; char sv = e->buf[nx]; e->buf[nx] = 0; double w = ui_text_width(F, e->buf); e->buf[nx] = sv; if (w > rel + 2) break; k = nx; }
		*pos = k; return i; }
	if (y >= body_top() - 8) { cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4); cairo_t *cr = cairo_create(cs); struct rtl *l = rt_build(cr, G.w - 40, false);
		rt_hit(l, x, y - body_top() + c_scroll, pos); rt_free(l); cairo_destroy(cr); cairo_surface_destroy(cs); return 3; }
	return -1;
}
static void compose_press(double x, double y) {
	send_err[0] = 0;
	if (pop_kind) { int i = pop_at(x, y); if (i >= 0) pop_apply(i); pop_kind = 0; return; }
	if (n_sugg) { int i = sugg_at(x, y); if (i >= 0) { sugg_accept(i); return; } n_sugg = 0; }
	if (x < 62 && y >= CF_Y && y < CF_Y + 2 * CF_ROW) { sugg_all((int)((y - CF_Y) / CF_ROW)); return; }
	if (y >= TB_Y && y < TB_Y + TB_H) { for (int i = 0; i < 12; i++) if (x >= CTBX[i][0] && x < CTBX[i][1]) ctb_down = i; if (x < 68) compose_send(); else if (x >= 70 && x < 92) { char *t = ed_seltext(&ed[c_focus]); if (t) { undo_push(false); clip_copy(t); g_free(t); ed_delsel(&ed[c_focus]); } } else if (x >= 92 && x < 116) { char *t = ed_seltext(&ed[c_focus]); if (t) { clip_copy(t); g_free(t); } } else if (x >= 116 && x < 140) { undo_push(false); paste_into(&ed[c_focus], c_focus == 3); } else if (x >= 140 && x < 164) undo_do(false); else if (x >= 228 && x < 252) compose_attach(); return; }
	{ int id = fmt_hit(x, y); if (id) { fmt_click(id); return; } }
	if (n_att && y >= att_row_y() && y < att_row_y() + CF_ROW) { for (int i = 0; i < n_att; i++) if (x >= chip_x[i] + chip_w[i] - 20 && x < chip_x[i] + chip_w[i]) { g_free(att_path[i]); memmove(&att_path[i], &att_path[i + 1], sizeof(char *) * (n_att - i - 1)); n_att--; } return; }
	size_t pos; int f = compose_where(x, y, &pos); if (f >= 0) { c_focus = f; ed[f].cur = pos; ed[f].anchor = (long)pos; c_drag = true; rt_sync(); }
}
static void compose_motion(double x, double y) {
	{ int hc = -1; if (y >= TB_Y && y < TB_Y + TB_H) for (int i = 0; i < 12; i++) if (x >= CTBX[i][0] && x < CTBX[i][1]) hc = i; if (hc != hover_ctb) { hover_ctb = hc; dirty = true; } }
	int h = fmt_hit(x, y); int ph = pop_at(x, y); if (h != hover_fmt || ph != pop_hover) { hover_fmt = h; pop_hover = ph; dirty = true; }
	{ int sh = sugg_at(x, y); if (sh >= 0 && sh != sugg_sel) { sugg_sel = sh; dirty = true; } }
	if (!c_drag) return; size_t pos; int f = compose_where(x, y, &pos); if (f == c_focus) { ed[f].cur = pos; dirty = true; }
}
static void compose_release(void) { if (ctb_down >= 0) { ctb_down = -1; dirty = true; } if (c_drag) { c_drag = false; if (ed[c_focus].anchor == (long)ed[c_focus].cur) ed[c_focus].anchor = -1; rt_sync(); } }

/* ---- the main window's commands: new / reply / reply all / forward, delete ---- */
static void save_attachment(int i) {
	if (!body_raw || i < 0 || i >= n_atts) return; size_t len = 0; char *data = mm_attachment_data(body_raw, body_raw_n, i, &len); if (!data) { say("Could not read that attachment."); return; }
	const char *dl = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD); char *dir = g_strdup(dl ? dl : g_get_home_dir()); g_mkdir_with_parents(dir, 0755);
	char *base = g_path_get_basename(atts[i].name); for (char *c = base; *c; c++) if (*c == '/' || *c == '\\') *c = '_'; if (base[0] == '.') base[0] = '_';
	char *path = g_build_filename(dir, base, NULL); for (int k = 1; g_file_test(path, G_FILE_TEST_EXISTS) && k < 100; k++) { g_free(path); char *dot = strrchr(base, '.'); char *nm = dot && dot != base ? g_strdup_printf("%.*s (%d)%s", (int)(dot - base), base, k, dot) : g_strdup_printf("%s (%d)", base, k); path = g_build_filename(dir, nm, NULL); g_free(nm); }
	char msg[400]; if (g_file_set_contents(path, data, len, NULL)) snprintf(msg, sizeof msg, "Saved %s", path); else snprintf(msg, sizeof msg, "Could not save %s", path); say(msg); g_free(path); g_free(base); g_free(dir); g_free(data);
}
static int att_at(double x, double y) { double y0 = PANE_Y + list_h() + 1 + PREV_HDR + ib_h(); if (!n_atts || x < TREE_W || y < y0 || y >= y0 + 24) return -1; for (int i = 0; i < n_atts; i++) if (att_w[i] > 0 && x >= att_x[i] && x < att_x[i] + att_w[i]) return i; return -1; }
static char *quote(const char *t) { GString *g = g_string_new(NULL); char **ls = g_strsplit(t ? t : "", "\n", -1); for (int i = 0; ls[i]; i++) { g_string_append(g, "> "); g_string_append(g, ls[i]); g_string_append_c(g, '\n'); } g_strfreev(ls); return g_string_free(g, FALSE); }
static char *sig_path(void) { return g_build_filename(g_get_user_config_dir(), "wayhorn", "mail-signature.txt", NULL); }
static char *sig_read(void) { char *p = sig_path(), *t = NULL; if (!g_file_get_contents(p, &t, NULL, NULL)) t = NULL; g_free(p); if (t) { g_strchomp(t); if (!*t) { g_free(t); t = NULL; } } return t; }
static void launch_compose(GString *f) {                     /* the prefill file, then a new process for the window */
	if (folders[4].path[0]) { char *pos = strstr(f->str, "\n---\n"); if (pos && !strstr(f->str, "\ndrafts=")) { char *ln = g_strdup_printf("drafts=%s\n", folders[4].path); g_string_insert(f, (pos - f->str) + 1, ln); g_free(ln); } }
	char path[600]; snprintf(path, sizeof path, "%s/wayhorn-mail-%d-%u.txt", g_get_user_runtime_dir(), (int)getpid(), g_random_int()); g_file_set_contents(path, f->str, -1, NULL);
	char self[600]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n <= 0) { say("Could not start the message window."); return; } self[n] = 0;
	char *argv[] = { self, "--compose", path, NULL }; g_spawn_async(NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL, NULL);
}
static void open_draft(int row) {                            /* double-click in Drafts: the draft opens in a message window, replacing the saved one when it is saved or sent */
	if (row != sel || !body_raw || loading_body) { say("Wait for the draft to open, then double-click it again."); return; }
	char *to = mm_header(body_raw, "To"), *cc = mm_header(body_raw, "Cc"), *su = mm_header(body_raw, "Subject"), *irt = mm_header(body_raw, "In-Reply-To"), *rf = mm_header(body_raw, "References"), *mi = mm_header(body_raw, "Message-ID");
	GString *f = g_string_new(NULL); g_string_append_printf(f, "to=%s\ncc=%s\nsubject=%s\n", to ? to : "", cc ? cc : "", su ? su : ""); if (irt && *irt) g_string_append_printf(f, "inreplyto=%s\n", irt); if (rf && *rf) g_string_append_printf(f, "refs=%s\n", rf);
	if (mi && *mi) g_string_append_printf(f, "replaces=%s\n", mi); g_string_append_printf(f, "---\n%s", body_txt ? body_txt : ""); g_free(to); g_free(cc); g_free(su); g_free(irt); g_free(rf); g_free(mi); launch_compose(f); g_string_free(f, TRUE);
}
static void start_compose(int kind) {                       /* 0 new, 1 reply, 2 reply all, 3 forward */
	if (kind && (sel < 0 || !body_txt)) { say("Select a message first."); return; }
	GString *f = g_string_new(NULL); char *subj = NULL;
	char *sig = sig_read(); char *sigblk = sig ? g_strdup_printf("\n\n-- \n%s\n", sig) : g_strdup(""); g_free(sig);
	if (kind == 0) g_string_append_printf(f, "to=\ncc=\nsubject=\n---\n%s", sigblk);
	else {
		bool fw = kind == 3; const char *s0 = body_subj; bool has = !g_ascii_strncasecmp(s0, fw ? "Fw:" : "Re:", 3) || (fw && !g_ascii_strncasecmp(s0, "Fwd:", 4)); subj = g_strdup_printf("%s%s", has ? "" : fw ? "Fw: " : "Re: ", s0);
		char *cc = g_strdup(""); if (kind == 2) { GString *c = g_string_new(NULL); const char *src[2] = { body_to, body_cc }; for (int k = 0; k < 2; k++) { char **ps = g_strsplit_set(src[k], ",;", -1); for (int i = 0; ps[i]; i++) { g_strstrip(ps[i]); char *a = ms_address(ps[i]); if (a[0] && strcasecmp(a, email) && strcasecmp(a, body_addr)) { if (c->len) g_string_append(c, ", "); g_string_append(c, ps[i]); } g_free(a); } g_strfreev(ps); } g_free(cc); cc = g_string_free(c, FALSE); }
		char *q = quote(body_txt); char hdr[600];
		if (fw) snprintf(hdr, sizeof hdr, "\n\n-------- Original Message --------\nFrom: %s\nTo: %s\nSubject: %s\nDate: %s\n\n", body_from, body_to, body_subj, body_date); else snprintf(hdr, sizeof hdr, "\n\nOn %s, %s wrote:\n", body_date, body_from);
		g_string_append_printf(f, "to=%s\ncc=%s\nsubject=%s\n", fw ? "" : body_addr, cc, subj); if (!fw && body_mid[0]) { g_string_append_printf(f, "inreplyto=%s\nrefs=%s%s%s\n", body_mid, body_refs, body_refs[0] ? " " : "", body_mid); }
		if (fw && body_raw) for (int i = 0; i < n_atts; i++) {           /* the original attachments, saved where the new window can pick them up */
			size_t len = 0; char *data = mm_attachment_data(body_raw, body_raw_n, i, &len); if (!data) continue; char *dir = g_strdup_printf("%s/wayhorn-fwd-%d-%u", g_get_user_runtime_dir(), (int)getpid(), g_random_int()); g_mkdir_with_parents(dir, 0700);
			char *bn = g_path_get_basename(atts[i].name); for (char *c = bn; *c; c++) if (*c == '/' || *c == '\\') *c = '_'; char *fp = g_build_filename(dir, bn[0] ? bn : "attachment", NULL);
			if (g_file_set_contents(fp, data, len, NULL)) g_string_append_printf(f, "attach=%s\n", fp); g_free(fp); g_free(bn); g_free(dir); g_free(data); }
		g_string_append_printf(f, "---\n%s%s%s", sigblk, hdr, fw ? body_txt : q); g_free(q); g_free(cc);
	}
	g_free(sigblk); g_free(subj); launch_compose(f); g_string_free(f, TRUE);
}
static bool fetch_msg(CURL *c, const char *path, int seq, struct msg *m) {   /* the list row of one message */
	char tail[200]; snprintf(tail, sizeof tail, "/;MAILINDEX=%d;SECTION=HEADER.FIELDS%%20(FROM%%20TO%%20CC%%20SUBJECT%%20DATE%%20CONTENT-TYPE%%20MESSAGE-ID)", seq); char *u = imap_url(path, tail); char *hd = imap_get(c, u, NULL); g_free(u); if (!hd) return false;
	memset(m, 0, sizeof *m); m->seq = seq; char *mi = mm_header(hd, "Message-ID"); if (mi) snprintf(m->mid, sizeof m->mid, "%s", mi); g_free(mi); char *fr = mm_header(hd, "From"), *su = mm_header(hd, "Subject"), *da = mm_header(hd, "Date"), *ct = mm_header(hd, "Content-Type");
	parse_from(fr ? fr : "", m->from, sizeof m->from); snprintf(m->subj, sizeof m->subj, "%s", su ? su : "(no subject)"); if (da) fmt_date(da, m->date, sizeof m->date, &m->t); m->att = ct && !g_ascii_strncasecmp(ct, "multipart/mixed", 15); g_free(fr); g_free(su); g_free(da); g_free(ct); g_free(hd); return true;
}
static GHashTable *seq_set(const char *resp) { GHashTable *h = g_hash_table_new(g_direct_hash, g_direct_equal); if (resp) { const char *q = strstr(resp, "SEARCH"); if (q) { q += 6; while (*q) { while (*q && !isdigit((unsigned char)*q)) q++; if (!*q) break; g_hash_table_add(h, GINT_TO_POINTER(atoi(q))); while (isdigit((unsigned char)*q)) q++; } } } return h; }
static int cmp_desc(const void *a, const void *b) { return *(const int *)b - *(const int *)a; }
static void *search_thread(void *arg) {                      /* Gmail's own search (from:, has:attachment, words...) in the folder on screen */
	struct job *j = arg; char tok[2100], err[200], q[400] = ""; { size_t k = 0; for (const char *c = j->dest; *c && k < sizeof q - 3; c++) { if (*c == '"' || *c == '\\') q[k++] = '\\'; q[k++] = *c; } q[k] = 0; }
	if (!ma_google_token(email, tok, sizeof tok, err, sizeof err)) { g_mutex_lock(&mu); snprintf(status_msg, sizeof status_msg, "%s", err); status_until = now_ms() + 6000; loading_list = false; g_mutex_unlock(&mu); g_free(j); return NULL; }
	CURL *c = imap_open(tok); char *base = imap_url(j->path, NULL); char cmd[600]; snprintf(cmd, sizeof cmd, "SEARCH X-GM-RAW \"%s\"", q); char *r1 = imap_get(c, base, cmd); GHashTable *all = seq_set(r1); g_free(r1);
	snprintf(cmd, sizeof cmd, "SEARCH UNSEEN X-GM-RAW \"%s\"", q); char *r2 = imap_get(c, base, cmd); GHashTable *uns = seq_set(r2); g_free(r2); snprintf(cmd, sizeof cmd, "SEARCH FLAGGED X-GM-RAW \"%s\"", q); char *r3 = imap_get(c, base, cmd); GHashTable *fla = seq_set(r3); g_free(r3);
	guint total = g_hash_table_size(all); int *ids = g_new(int, total ? total : 1); guint n = 0; GHashTableIter it; gpointer k, v; g_hash_table_iter_init(&it, all); while (g_hash_table_iter_next(&it, &k, &v)) ids[n++] = GPOINTER_TO_INT(k); qsort(ids, n, sizeof(int), cmp_desc);
	g_mutex_lock(&mu); if (j->gen == job_gen) { n_msgs = 0; total_msgs = (int)total; sel = -1; list_scroll = 0; search_mode = true; snprintf(search_q, sizeof search_q, "%s", j->dest); g_free(body_txt); body_txt = NULL; body_subj[0] = body_from[0] = body_to[0] = body_date[0] = 0; } g_mutex_unlock(&mu);
	for (guint i = 0; i < n && i < MAXMSG; i++) { g_mutex_lock(&mu); bool stale = j->gen != job_gen; g_mutex_unlock(&mu); if (stale) break; struct msg m;
		if (fetch_msg(c, j->path, ids[i], &m)) { m.unread = g_hash_table_contains(uns, GINT_TO_POINTER(ids[i])); m.flagged = g_hash_table_contains(fla, GINT_TO_POINTER(ids[i])); g_mutex_lock(&mu); if (j->gen == job_gen && n_msgs < MAXMSG) msgs[n_msgs++] = m; g_mutex_unlock(&mu); }
		if (i % 3 == 0) { uint64_t one = 1; if (write(efd, &one, 8)) {} } }
	g_mutex_lock(&mu); if (j->gen == job_gen) loading_list = false;
	g_mutex_unlock(&mu); g_hash_table_destroy(all); g_hash_table_destroy(uns); g_hash_table_destroy(fla); g_free(ids); g_free(base); curl_easy_cleanup(c); uint64_t one = 1; if (write(efd, &one, 8)) {} g_free(j); return NULL;
}
static void start_search(void) {
	if (!search[0] || folders[cur_folder].local || !folders[cur_folder].path[0]) return; g_mutex_lock(&mu); int g = ++job_gen; loading_list = true; g_mutex_unlock(&mu);
	struct job *j = g_new0(struct job, 1); j->gen = g; snprintf(j->path, sizeof j->path, "%s", folders[cur_folder].path); snprintf(j->dest, sizeof j->dest, "%s", search); say("Searching..."); start_thread(search_thread, j); dirty = true;
}
static void end_search(void) { search[0] = 0; if (search_mode) load_folder(cur_folder); dirty = true; }
static void *move_thread(void *arg);
static void cache_save_now(void) {                           /* the list on screen goes to the cache (after a local change such as a flag) */
	if (search_mode || folders[cur_folder].local || !folders[cur_folder].path[0]) return; struct mc_msg cm[MAXMSG]; g_mutex_lock(&mu); int n = n_msgs, tot = total_msgs, uns = unread_msgs; for (int k = 0; k < n; k++) msg_to_mc(&msgs[k], &cm[k]); g_mutex_unlock(&mu);
	mcache_save_list(email, folders[cur_folder].path, cm, n, tot, uns);
}
static void *flag_thread(void *arg) {                        /* read/unread and the flag, on the server, after checking that it is the same message */
	struct job *j = arg; char tok[2100], err[200], *res = NULL;
	if (!ma_google_token(email, tok, sizeof tok, err, sizeof err)) res = g_strdup(err);
	else { CURL *c = imap_open(tok); char tl[160]; snprintf(tl, sizeof tl, "/;MAILINDEX=%d;SECTION=HEADER.FIELDS%%20(MESSAGE-ID)", j->seq); char *u = imap_url(j->path, tl); char *hd = imap_get(c, u, NULL); g_free(u); char *mi = hd ? mm_header(hd, "Message-ID") : NULL;
		int rs = resolve_seq(c, j->path, j->seq, j->mid);
		if (rs <= 0) res = g_strdup("The message is no longer there: press Send/Receive.");
		else { char cmd[100]; snprintf(cmd, sizeof cmd, "STORE %d %cFLAGS (%s)", rs, j->fv ? '+' : '-', j->fk ? "\\Flagged" : "\\Seen"); char *base = imap_url(j->path, NULL); char *r1 = imap_get(c, base, cmd); g_free(r1); g_free(base); }
		g_free(mi); g_free(hd); curl_easy_cleanup(c); }
	if (res) { g_mutex_lock(&mu); snprintf(status_msg, sizeof status_msg, "%s", res); status_until = now_ms() + 6000; g_mutex_unlock(&mu); }
	g_free(res); uint64_t one = 1; if (write(efd, &one, 8)) {} g_free(j); return NULL;
}
static void set_flag(int row, int kind, bool val) {          /* kind 0: val = read; kind 1: val = flagged */
	if (row < 0 || row >= n_msgs || folders[cur_folder].local) return; struct msg *m = &msgs[row]; bool change;
	g_mutex_lock(&mu); if (kind == 0) { bool unread = !val; change = m->unread != unread; if (change) { m->unread = unread; if (unread) unread_msgs++; else if (unread_msgs > 0) unread_msgs--; } } else { change = m->flagged != val; m->flagged = val; }
	struct job *j = g_new0(struct job, 1); j->seq = m->seq; j->fk = kind; j->fv = val; snprintf(j->mid, sizeof j->mid, "%s", m->mid); snprintf(j->path, sizeof j->path, "%s", folders[cur_folder].path); g_mutex_unlock(&mu); dirty = true;
	if (!change) { g_free(j); return; } cache_save_now(); start_thread(flag_thread, j);
}
static void empty_folder(int fi) { if (fi < 0 || folders[fi].local || !folders[fi].path[0]) return; struct job *j = g_new0(struct job, 1); j->empty = true; snprintf(j->path, sizeof j->path, "%s", folders[fi].path); snprintf(j->destname, sizeof j->destname, "%s", folders[fi].name); start_thread(move_thread, j); }
static volatile bool flushing; static uint64_t next_flush, next_autosave = 60000;
static void refresh_outbox_count(void) { char ids[64][80]; outbox_count = ms_outbox_ids(ids, 64); }
static void *flush_thread(void *arg) {                       /* sends what waits in the Outbox */
	(void)arg; char tok[2100], err[200], e2[300] = ""; int n = 0;
	if (ma_google_token(email, tok, sizeof tok, err, sizeof err)) n = ms_outbox_flush(tok, e2, sizeof e2); else snprintf(e2, sizeof e2, "%s", err);
	g_mutex_lock(&mu); if (n > 0) { snprintf(status_msg, sizeof status_msg, "%d message(s) sent from the Outbox.", n); status_until = now_ms() + 5000; } else if (e2[0]) { snprintf(status_msg, sizeof status_msg, "Outbox: the messages could not be sent (%s).", e2); status_until = now_ms() + 6000; } g_mutex_unlock(&mu);
	outbox_reload = true; flushing = false; uint64_t one = 1; if (write(efd, &one, 8)) {} return NULL;
}
static void start_flush(void) { refresh_outbox_count(); if (flushing || outbox_count == 0 || !email[0]) return; flushing = true; pthread_t th; if (pthread_create(&th, NULL, flush_thread, NULL) == 0) pthread_detach(th); else flushing = false; }
static bool confirm_dialog(const char *text) { if (getenv("WAYHORN_MAIL_YES")) return true; char *argv[] = { "wayhorn-dialog", "--question", "--title=Wayhorn Mail", "--text", (char *)text, "--ok-label=Yes", "--cancel-label=No", NULL }; int st = 0; if (!g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, &st, NULL)) return true; return WIFEXITED(st) && WEXITSTATUS(st) == 0; }
static bool any_found(const char *r) { const char *q = r ? strstr(r, "SEARCH") : NULL; if (q) for (q += 6; *q == ' '; ) q++; return q && isdigit((unsigned char)*q); }      /* does the answer to a SEARCH name a message? (STORE 1:* is an error in an empty folder) */
static void *move_thread(void *arg) {                        /* moves a message to another folder (Deleted Items is one), after checking that it is still the one the user chose */
	struct job *j = arg; char tok[2100], err[200], *res = NULL, ctext[200];
	if ((j->perm || j->empty) && !confirm_dialog(j->empty ? (snprintf(ctext, sizeof ctext, "Are you sure you want to permanently delete all the messages in %s?", j->destname), ctext) : "Are you sure you want to permanently delete this message?")) { g_mutex_lock(&mu); snprintf(status_msg, sizeof status_msg, "Cancelled."); status_until = now_ms() + 2000; g_mutex_unlock(&mu); g_free(j); return NULL; }
	if (j->empty) {
		if (!ma_google_token(email, tok, sizeof tok, err, sizeof err)) res = g_strdup(err); else { CURL *c = imap_open(tok); char *base = imap_url(j->path, NULL); char *r0 = imap_get(c, base, "SEARCH ALL"); bool some = any_found(r0); char *r1 = some ? imap_get(c, base, "STORE 1:* +FLAGS (\\Deleted)") : NULL, *r2 = r1 ? imap_get(c, base, "EXPUNGE") : NULL; bool ok = r0 && (!some || r2); g_free(r0); if (!ok) res = g_strdup("The folder could not be emptied."); g_free(r1); g_free(r2); g_free(base); curl_easy_cleanup(c); }
		g_mutex_lock(&mu); snprintf(status_msg, sizeof status_msg, res ? "%s" : "%s is now empty.", res ? res : j->destname); status_until = now_ms() + 5000; if (!res && strcmp(j->path, folders[cur_folder].path) == 0) { n_msgs = 0; total_msgs = 0; sel = -1; } g_mutex_unlock(&mu); if (!res) mcache_save_list(email, j->path, NULL, 0, 0, 0);
		g_free(res); uint64_t one = 1; if (write(efd, &one, 8)) {} g_free(j); return NULL; }
	if (!j->dest[0] && !j->perm) res = g_strdup("That folder is not known yet."); else if (!ma_google_token(email, tok, sizeof tok, err, sizeof err)) res = g_strdup(err);
	else { CURL *c = imap_open(tok); char tail[160]; snprintf(tail, sizeof tail, "/;MAILINDEX=%d;SECTION=HEADER.FIELDS%%20(MESSAGE-ID)", j->seq); char *u = imap_url(j->path, tail); char *hd = imap_get(c, u, NULL); g_free(u); char *mi = hd ? mm_header(hd, "Message-ID") : NULL;
		int rs = resolve_seq(c, j->path, j->seq, j->mid); bool same = rs > 0;
		if (!same) res = g_strdup("The message is no longer there: press Send/Receive."); else { char cmd[400]; char *base = imap_url(j->path, NULL); char *r1; if (j->perm) r1 = g_strdup("ok"); else { snprintf(cmd, sizeof cmd, "COPY %d \"%s\"", rs, j->dest); r1 = imap_get(c, base, cmd); }
			if (!r1) res = g_strdup_printf("Could not move the message to %s.", j->destname);          /* no copy there: it stays here */
			else { snprintf(cmd, sizeof cmd, "STORE %d +FLAGS (\\Deleted)", rs); char *r2 = imap_get(c, base, cmd), *r3 = r2 ? imap_get(c, base, "EXPUNGE") : NULL; if (!r3) res = g_strdup("The message could not be deleted."); g_free(r2); g_free(r3); }
			g_free(r1); g_free(base); }
		g_free(mi); g_free(hd); curl_easy_cleanup(c); }
	struct msg snap[MAXMSG]; int sn = 0, tot = 0, uns = 0; bool fresh = false;
	g_mutex_lock(&mu);
	if (res) { snprintf(status_msg, sizeof status_msg, "%s", res); status_until = now_ms() + 8000; }
	else { snprintf(status_msg, sizeof status_msg, j->perm ? "Message deleted permanently." : "Message moved to %s.", j->destname); status_until = now_ms() + 4000; int idx = -1; for (int i = 0; i < n_msgs; i++) if (!strcmp(msgs[i].mid, j->mid)) idx = i; int rseq = idx >= 0 ? msgs[idx].seq : j->seq;
		if (idx >= 0) { if (msgs[idx].unread && unread_msgs > 0) unread_msgs--; memmove(&msgs[idx], &msgs[idx + 1], sizeof(struct msg) * (size_t)(n_msgs - idx - 1)); n_msgs--; if (sel == idx) { sel = -1; g_free(body_txt); body_txt = NULL; body_subj[0] = body_from[0] = body_to[0] = body_date[0] = 0; } else if (sel > idx) sel--; }
		for (int i = 0; i < n_msgs; i++) if (msgs[i].seq > rseq) msgs[i].seq--; if (total_msgs > 0) total_msgs--;
		fresh = !search_mode && strcmp(j->path, folders[cur_folder].path) == 0; sn = n_msgs; memcpy(snap, msgs, sizeof(struct msg) * (size_t)sn); tot = total_msgs; uns = unread_msgs; }
	g_mutex_unlock(&mu);
	if (fresh) { struct mc_msg cm[MAXMSG]; for (int k = 0; k < sn; k++) msg_to_mc(&snap[k], &cm[k]); mcache_save_list(email, j->path, cm, sn, tot, uns); }
	g_free(res); uint64_t one = 1; if (write(efd, &one, 8)) {} g_free(j); return NULL;
}
static void delete_msg(void) {
	if (sel < 0 || sel >= n_msgs) { say("Select a message first."); return; }
	if (folders[cur_folder].local) { if (cur_folder == 1) { ms_outbox_delete(msgs[sel].mid); sel = -1; g_free(body_txt); body_txt = NULL; body_subj[0] = body_from[0] = body_to[0] = body_date[0] = 0; load_outbox(); say("Message removed from the Outbox."); } return; }
	if (cur_folder == 3) { struct job *j = g_new0(struct job, 1); j->seq = msgs[sel].seq; j->perm = true; snprintf(j->mid, sizeof j->mid, "%s", msgs[sel].mid); snprintf(j->path, sizeof j->path, "%s", folders[3].path); snprintf(j->destname, sizeof j->destname, "Deleted Items"); start_thread(move_thread, j); return; }
	if (!folders[3].path[0]) { say("The Deleted Items folder is not known yet."); return; }
	struct job *j = g_new0(struct job, 1); j->seq = msgs[sel].seq; snprintf(j->mid, sizeof j->mid, "%s", msgs[sel].mid); snprintf(j->path, sizeof j->path, "%s", folders[cur_folder].path); snprintf(j->dest, sizeof j->dest, "%s", folders[3].path); snprintf(j->destname, sizeof j->destname, "Deleted Items");
	say("Moving the message to Deleted Items..."); start_thread(move_thread, j);
}
static void move_msg_to(int row, int fi) {                  /* a message dragged onto a folder of the tree */
	if (row < 0 || row >= n_msgs || folders[cur_folder].local || fi < 0 || fi == cur_folder || folders[fi].local || !folders[fi].path[0]) return;
	struct job *j = g_new0(struct job, 1); j->seq = msgs[row].seq; snprintf(j->mid, sizeof j->mid, "%s", msgs[row].mid); snprintf(j->path, sizeof j->path, "%s", folders[cur_folder].path); snprintf(j->dest, sizeof j->dest, "%s", folders[fi].path); snprintf(j->destname, sizeof j->destname, "%s", folders[fi].name);
	char m[120]; snprintf(m, sizeof m, "Moving the message to %s...", folders[fi].name); say(m); start_thread(move_thread, j);
}

static volatile bool folders_reload;
static char *ask_text(const char *title, const char *label, const char *initial) {
	{ const char *tst = getenv("WAYHORN_MAIL_ASK"); if (tst && *tst) return g_strdup(tst); }       /* tests */
	char *t = g_strdup_printf("--title=%s", title), *e = g_strdup_printf("--entry-text=%s", initial ? initial : ""); char *argv[] = { "wayhorn-dialog", "--entry", t, "--text", (char *)label, e, NULL }; char *out = NULL; int st = 0; char *res = NULL;
	if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL) && out && WIFEXITED(st) && WEXITSTATUS(st) == 0) { g_strstrip(out); GString *g = g_string_new(NULL); for (const char *c = out; *c; c++) if (*c != '"' && *c != '\\' && *c != '/' && (unsigned char)*c >= 32) g_string_append_c(g, *c); res = g_string_free(g, FALSE); g_strstrip(res); if (!*res) { g_free(res); res = NULL; } }
	g_free(out); g_free(t); g_free(e); return res;
}
static void *folder_thread(void *arg) {                      /* fk: 1 create (path = parent), 2 rename, 3 delete */
	struct job *j = arg; char tok[2100], err[200], *res = NULL, *ok_msg = NULL;
	if (j->fk == 3) { char q[200]; char *dn = mutf7_decode(strrchr(j->path, '/') ? strrchr(j->path, '/') + 1 : j->path); snprintf(q, sizeof q, "Delete the folder \"%s\"? The messages in it stay in All Mail.", dn); g_free(dn); if (!confirm_dialog(q)) { g_free(j); return NULL; } }
	char *name = NULL; if (j->fk == 1) name = ask_text("New Folder", "Folder name:", ""); else if (j->fk == 2) { char *cur = mutf7_decode(strrchr(j->path, '/') ? strrchr(j->path, '/') + 1 : j->path); name = ask_text("Rename Folder", "New name:", cur); g_free(cur); }
	if (j->fk != 3 && !name) { g_free(j); return NULL; }
	if (!ma_google_token(email, tok, sizeof tok, err, sizeof err)) res = g_strdup(err);
	else { CURL *c = imap_open(tok); char cmd[700]; char *enc = name ? mutf7_encode(name) : NULL; char *r1 = NULL;
		if (j->fk == 1) { snprintf(cmd, sizeof cmd, "CREATE \"%s%s%s\"", j->path, j->path[0] ? "/" : "", enc); r1 = imap_get(c, "imaps://imap.gmail.com/", cmd); ok_msg = g_strdup_printf("Folder \"%s\" created.", name); }
		else if (j->fk == 2) { char par[160]; snprintf(par, sizeof par, "%s", j->path); char *sl = strrchr(par, '/'); if (sl) *sl = 0; else par[0] = 0; snprintf(cmd, sizeof cmd, "RENAME \"%s\" \"%s%s%s\"", j->path, par, par[0] ? "/" : "", enc); r1 = imap_get(c, "imaps://imap.gmail.com/", cmd); ok_msg = g_strdup_printf("Folder renamed to \"%s\".", name); }
		else { snprintf(cmd, sizeof cmd, "DELETE \"%s\"", j->path); r1 = imap_get(c, "imaps://imap.gmail.com/", cmd); ok_msg = g_strdup("Folder deleted."); }
		if (!r1) res = g_strdup(j->fk == 1 ? "Could not create the folder (does it already exist?)." : j->fk == 2 ? "Could not rename the folder." : "Could not delete the folder."); g_free(r1); g_free(enc); curl_easy_cleanup(c); }
	g_mutex_lock(&mu); snprintf(status_msg, sizeof status_msg, "%s", res ? res : ok_msg); status_until = now_ms() + 5000; g_mutex_unlock(&mu); if (!res) folders_reload = true;
	g_free(res); g_free(ok_msg); g_free(name); uint64_t one = 1; if (write(efd, &one, 8)) {} g_free(j); return NULL;
}
static void folder_op(int op, int fi) {
	struct job *j = g_new0(struct job, 1); j->fk = op; if (fi >= 0 && fi < n_folders) snprintf(j->path, sizeof j->path, "%s", folders[fi].path); start_thread(folder_thread, j);
}
/* ---- printing: the message is laid out on A4 pages into a PDF, which opens in the viewer (print from there) ---- */
static void print_message(void) {
	if (loading_body || !body_txt) { say("Open a message first."); return; }
	char *dir = g_build_filename(g_get_user_cache_dir(), "wayhorn", "print", NULL); g_mkdir_with_parents(dir, 0700);
	{ GDir *d = g_dir_open(dir, 0, NULL); if (d) { const char *nm; time_t now = time(NULL); while ((nm = g_dir_read_name(d))) { char *f = g_build_filename(dir, nm, NULL); GStatBuf st; if (g_stat(f, &st) == 0 && now - st.st_mtime > 86400) g_unlink(f); g_free(f); } g_dir_close(d); } }
	char base[120]; snprintf(base, sizeof base, "%s", body_subj[0] ? body_subj : "message"); for (char *c = base; *c; c++) if (*c == '/' || *c == '\\\\' || *c == ':') *c = '_'; char *path = g_strdup_printf("%s/%s.pdf", dir, base); g_free(dir);
	const double PW = 595.28, PH = 841.89, M = 50; cairo_surface_t *pdf = cairo_pdf_surface_create(path, PW, PH); cairo_t *cr = cairo_create(pdf); double cw = PW - 2 * M;
	PangoFontDescription *fd = pango_font_description_from_string(F); pango_font_description_set_size(fd, 10 * PANGO_SCALE);
	/* header block */
	PangoLayout *hl = pango_cairo_create_layout(cr); pango_cairo_context_set_resolution(pango_layout_get_context(hl), 72); pango_layout_set_font_description(hl, fd); pango_layout_set_width(hl, (int)(cw * PANGO_SCALE));
	GString *h = g_string_new(NULL); char *e;
	e = g_markup_escape_text(body_from, -1); g_string_append_printf(h, "<b>From:</b>  %s\n", e); g_free(e); if (body_to[0]) { e = g_markup_escape_text(body_to, -1); g_string_append_printf(h, "<b>To:</b>  %s\n", e); g_free(e); }
	if (body_cc[0]) { e = g_markup_escape_text(body_cc, -1); g_string_append_printf(h, "<b>Cc:</b>  %s\n", e); g_free(e); } e = g_markup_escape_text(body_subj, -1); g_string_append_printf(h, "<b>Subject:</b>  %s\n", e); g_free(e); e = g_markup_escape_text(body_date, -1); g_string_append_printf(h, "<b>Date:</b>  %s", e); g_free(e);
	if (n_atts) { GString *an = g_string_new(NULL); for (int i = 0; i < n_atts; i++) { if (i) g_string_append(an, ", "); g_string_append(an, atts[i].name); } e = g_markup_escape_text(an->str, -1); g_string_append_printf(h, "\n<b>Attachments:</b>  %s", e); g_free(e); g_string_free(an, TRUE); }
	pango_layout_set_markup(hl, h->str, -1); g_string_free(h, TRUE); int hw, hh; pango_layout_get_pixel_size(hl, &hw, &hh); double headh = hh + 16;
	/* body */
	PangoLayout *bl = pango_cairo_create_layout(cr); pango_cairo_context_set_resolution(pango_layout_get_context(bl), 72); pango_layout_set_font_description(bl, fd); pango_layout_set_width(bl, (int)(cw * PANGO_SCALE)); pango_layout_set_wrap(bl, PANGO_WRAP_WORD_CHAR);
	if (body_mk) pango_layout_set_markup(bl, body_mk, -1); else pango_layout_set_text(bl, body_txt, -1); layout_images(bl, cw);
	PangoLayoutIter *it = pango_layout_get_iter(bl); double pagetop = 0; double room = PH - 2 * M - headh - 14; int page = 1; bool first = true; double y0 = 0, ylast = 0; bool any = false;
	struct pg { double a, b; } pgs[400]; int np = 0; pgs[0].a = 0;
	do { PangoRectangle lr; pango_layout_iter_get_line_extents(it, NULL, &lr); double top = lr.y / (double)PANGO_SCALE, bot = (lr.y + lr.height) / (double)PANGO_SCALE; any = true;
		if (bot - pagetop > room && top > pagetop) { pgs[np].b = top; if (np < 398) np++; pgs[np].a = top; pagetop = top; room = PH - 2 * M - 14; first = false; } ylast = bot; } while (pango_layout_iter_next_line(it));
	pgs[np].b = ylast + 1; np++; pango_layout_iter_free(it); (void)first; (void)any; (void)y0; (void)page;
	for (int pi = 0; pi < np; pi++) {
		double top = M; col(cr, 0, 0, 0, 1);
		if (pi == 0) { cairo_move_to(cr, M, top); pango_cairo_show_layout(cr, hl); top += headh; col(cr, 150, 150, 150, 1); cairo_rectangle(cr, M, top - 9, cw, 0.7); cairo_fill(cr); col(cr, 0, 0, 0, 1); }
		cairo_save(cr); cairo_rectangle(cr, M, top, cw, pgs[pi].b - pgs[pi].a + 1); cairo_clip(cr); cairo_translate(cr, M, top - pgs[pi].a); pango_cairo_show_layout(cr, bl); cairo_restore(cr);
		char pn[40]; snprintf(pn, sizeof pn, "%d / %d", pi + 1, np); PangoLayout *fl = pango_cairo_create_layout(cr); pango_cairo_context_set_resolution(pango_layout_get_context(fl), 72); pango_layout_set_font_description(fl, fd); pango_layout_set_text(fl, pn, -1); int fw, fh; pango_layout_get_pixel_size(fl, &fw, &fh);
		col(cr, 110, 110, 110, 1); cairo_move_to(cr, PW - M - fw, PH - M + 12); pango_cairo_show_layout(cr, fl); g_object_unref(fl); cairo_show_page(cr); }
	g_object_unref(hl); g_object_unref(bl); pango_font_description_free(fd); cairo_destroy(cr); cairo_surface_finish(pdf); cairo_surface_destroy(pdf);
	if (!getenv("WAYHORN_MAIL_NOOPEN")) { char *argv[] = { "xdg-open", path, NULL }; g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL); }
	char msg[400]; snprintf(msg, sizeof msg, "Opened %s: print it from the viewer.", path); say(msg); g_free(path);
}
static const char *STAT_NAMES[10] = { "Stars", "Soft Blue", "Shades of Blue", "Roses", "Peacock", "Orange Circles", "Hand Prints", "Green Bubbles", "Garden", "Bears" };
static void stat_compose(const char *path) {                 /* a new message on a stationery (an .htm file) */
	char *sig = sig_read(); char *sb = sig ? g_strdup_printf("\n\n-- \n%s\n", sig) : g_strdup(""); g_free(sig); GString *f = g_string_new(NULL); g_string_append_printf(f, "to=\ncc=\nsubject=\nstationery=%s\n---\n%s", path, sb); g_free(sb); launch_compose(f); g_string_free(f, TRUE);
}
static char *stat_dir(void) { return g_build_filename(ui_assets_dir(), "mail", "stationery", NULL); }
static void *stat_pick_thread(void *arg) {                   /* 1: Select Stationery (the list), 2: Web Page (any .htm file) */
	int mode = GPOINTER_TO_INT(arg); char *dir = stat_dir(), *out = NULL; int st = 0; char *chosen = NULL;
	if (mode == 1) { GPtrArray *argv = g_ptr_array_new(); g_ptr_array_add(argv, "wayhorn-dialog"); g_ptr_array_add(argv, "--list"); g_ptr_array_add(argv, "--title=Select Stationery"); g_ptr_array_add(argv, "--column=Stationery"); g_ptr_array_add(argv, "--width=300"); g_ptr_array_add(argv, "--height=380");
		GDir *d = g_dir_open(dir, 0, NULL); GPtrArray *names = g_ptr_array_new_with_free_func(g_free); if (d) { const char *nm; while ((nm = g_dir_read_name(d))) if (g_str_has_suffix(nm, ".htm")) g_ptr_array_add(names, g_strndup(nm, strlen(nm) - 4)); g_dir_close(d); }
		g_ptr_array_sort(names, (GCompareFunc)strcmp); for (guint i = 0; i < names->len; i++) g_ptr_array_add(argv, names->pdata[i]); g_ptr_array_add(argv, NULL);
		if (g_spawn_sync(NULL, (char **)argv->pdata, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL) && out && WIFEXITED(st) && WEXITSTATUS(st) == 0) { g_strstrip(out); if (*out) chosen = g_strdup_printf("%s/%s.htm", dir, out); }
		g_ptr_array_free(argv, TRUE); g_ptr_array_free(names, TRUE); }
	else { char *argv[] = { "wayhorn-dialog", "--file-selection", "--title=Web Page", "--file-filter=Web pages | *.htm *.html", NULL }; if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL) && out && WIFEXITED(st) && WEXITSTATUS(st) == 0) { g_strstrip(out); if (out[0] == '/') chosen = g_strdup(out); } }
	if (chosen) stat_compose(chosen); g_free(chosen); g_free(out); g_free(dir); return NULL;
}
static void mi_add(const char *l, int id, const char *k, bool en) { if (n_mitems >= 32) return; struct mitem *m = &mitems[n_mitems++]; memset(m, 0, sizeof *m); snprintf(m->label, sizeof m->label, "%s", l); m->id = id; snprintf(m->key, sizeof m->key, "%s", k ? k : ""); m->en = en; }
static void mi_sep(void) { if (n_mitems >= 32) return; struct mitem *m = &mitems[n_mitems++]; memset(m, 0, sizeof *m); m->sep = true; }
static void menu_build(int kind, double x, double y) {
	bool has = sel >= 0 && sel < n_msgs, remote = !folders[cur_folder].local, can = has && remote, flagged = has && msgs[sel].flagged, unread = has && msgs[sel].unread; n_mitems = 0; menu_hover = -1;
	switch (kind) {
	case 0: mi_add("New Message", MI_NEW, "Ctrl+N", true); mi_sep(); mi_add("Print...", MI_PRINT, "Ctrl+P", body_txt != NULL && !loading_body); mi_sep(); mi_add("Exit", MI_EXIT, "", true); break;
	case 1: mi_add("Copy", MI_COPY, "Ctrl+C", psel_a >= 0 && psel_a != psel_b); mi_add("Select All", MI_SELALL, "Ctrl+A", body_txt != NULL); mi_sep(); mi_add("Find Message...", MI_FIND, "", true); break;
	case 2: mi_add("Next Message", MI_NEXT, "Down", has); mi_add("Previous Message", MI_PREV, "Up", has); mi_sep(); mi_add("Refresh", MI_REFRESH, "F5", true); break;
	case 3: mi_add("Send/Receive", MI_SENDRECV, "Ctrl+M", true); mi_sep(); mi_add("Signature...", MI_SIG, "", true); mi_add("Accounts...", MI_ACCOUNTS, "", true); break;
	case 4: mi_add("New Message", MI_NEW, "Ctrl+N", true); mi_sep(); mi_add("Reply to Sender", MI_REPLY, "Ctrl+R", has); mi_add("Reply to All", MI_REPLYALL, "Ctrl+Shift+R", has); mi_add("Forward", MI_FWD, "Ctrl+F", has); mi_sep();
		mi_add("Mark as Read", MI_READ, "", can && unread); mi_add("Mark as Unread", MI_UNREAD, "", can && !unread); mi_add(flagged ? "Clear Flag" : "Flag Message", flagged ? MI_UNFLAG : MI_FLAG, "", can); mi_sep(); mi_add("Delete", MI_DELETE, "Del", has); break;
	case 5: mi_add("About Wayhorn Mail", MI_ABOUT, "", true); break;
	case 20: for (int i = 0; i < 10; i++) { char l[64]; snprintf(l, sizeof l, "%d %s", i + 1, STAT_NAMES[i]); mi_add(l, 200 + i, "", true); } mi_sep(); mi_add("Select Stationery...", 220, "", true); mi_sep(); mi_add("No Stationery", 221, "", true); mi_add("Web Page...", 222, "", true); break;
	case 10: mi_add("Reply to Sender", MI_REPLY, "Ctrl+R", has); mi_add("Reply to All", MI_REPLYALL, "Ctrl+Shift+R", has); mi_add("Forward", MI_FWD, "Ctrl+F", has); mi_sep();
		mi_add("Mark as Read", MI_READ, "", can && unread); mi_add("Mark as Unread", MI_UNREAD, "", can && !unread); mi_add(flagged ? "Clear Flag" : "Flag Message", flagged ? MI_UNFLAG : MI_FLAG, "", can); mi_sep();
		for (int f = 0; f < n_folders && f < 28; f++) if (f != cur_folder && f != 1 && f != 4 && f != 2 && folders[f].path[0] && can && (f < 6 || folders[f].user)) { char l[96]; snprintf(l, sizeof l, "Move to %s", folders[f].name); mi_add(l, MI_MOVE + f, "", true); }
		mi_sep(); mi_add("Delete", MI_DELETE, "Del", has); break;
	case 11: mi_add("New Folder...", MI_NEWFOLDER, "", true); if (menu_target >= 6 && folders[menu_target].user) { mi_add("New Subfolder...", MI_NEWSUB, "", true); mi_add("Rename Folder...", MI_RENAME, "", true); mi_add("Delete Folder", MI_DELFOLDER, "", true); } mi_sep();
		if (menu_target == 3 || menu_target == 5) { char l[80]; snprintf(l, sizeof l, "Empty '%s' folder", folders[menu_target].name); mi_add(l, MI_EMPTY, "", folders[menu_target].path[0] != 0); mi_sep(); } mi_add("Refresh", MI_REFRESH, "F5", true); break; }
	double w = 190; for (int i = 0; i < n_mitems; i++) if (!mitems[i].sep) w = fmax(w, ui_text_width(F, mitems[i].label) + ui_text_width(F, mitems[i].key) + 74); menu_w = w; menu_h = 6; for (int i = 0; i < n_mitems; i++) menu_h += mitems[i].sep ? 7 : 22;
	menu_x = fmin(x, G.w - menu_w - 6); menu_y = fmin(y, G.h - menu_h - 6); if (menu_x < 0) menu_x = 0; if (menu_y < 0) menu_y = 0; menu_open = true; menu_kind = kind; menu_top = kind < 6 ? kind : -1; dirty = true;
}
static int menu_item_at(double x, double y) { if (!menu_open || x < menu_x || x >= menu_x + menu_w || y < menu_y || y >= menu_y + menu_h) return -1; for (int i = 0; i < n_mitems; i++) { double ry = mrow_y(i), h = mitems[i].sep ? 7 : 22; if (y >= ry && y < ry + h) return mitems[i].sep ? -1 : i; } return -1; }
static int menutop_at(double x, double y) { if (y < 0 || y >= MENU_H) return -1; for (int i = 0; i < 6; i++) if (x >= mtop_x[i] && x < mtop_x[i] + mtop_w[i]) return i; return -1; }
static void *sig_thread(void *arg) {
	(void)arg; char *p = sig_path(), *dir = g_path_get_dirname(p); g_mkdir_with_parents(dir, 0700); if (!g_file_test(p, G_FILE_TEST_EXISTS)) g_file_set_contents(p, "", 0, NULL); char *fn = g_strdup_printf("--filename=%s", p);
	char *argv[] = { "wayhorn-dialog", "--text-info", "--editable", "--title=Signature", "--width=520", "--height=260", fn, NULL }; char *out = NULL; int st = 0;
	if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &st, NULL) && out && WIFEXITED(st) && WEXITSTATUS(st) == 0) g_file_set_contents(p, out, -1, NULL);
	g_free(out); g_free(fn); g_free(dir); g_free(p); return NULL;
}
static void info_dialog(const char *title, const char *text) { char *t = g_strdup_printf("--title=%s", title); char *argv[] = { "wayhorn-dialog", "--info", t, "--text", (char *)text, "--width=360", NULL }; g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL); g_free(t); }
static void about_open(void);
static void menu_exec(int id) {
	switch (id) {
	case MI_PRINT: print_message(); break; case MI_NEW: start_compose(0); break; case MI_REPLY: start_compose(1); break; case MI_REPLYALL: start_compose(2); break; case MI_FWD: start_compose(3); break; case MI_DELETE: delete_msg(); break;
	case MI_READ: set_flag(sel, 0, true); break; case MI_UNREAD: set_flag(sel, 0, false); break; case MI_FLAG: set_flag(sel, 1, true); break; case MI_UNFLAG: set_flag(sel, 1, false); break;
	case MI_SENDRECV: load_folder(cur_folder); say("Send/Receive: sending and downloading..."); start_flush(); break; case MI_REFRESH: load_folder(cur_folder); break;
	case MI_NEXT: if (sel + 1 < n_msgs) open_msg(sel + 1); break; case MI_PREV: if (sel > 0) open_msg(sel - 1); break;
	case MI_COPY: { char *t = prev_seltext(); if (t) { clip_copy(t); g_free(t); say("Copied."); } } break;
	case MI_SELALL: if (body_txt && !loading_body) { cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4); cairo_t *cr = cairo_create(cs); PangoLayout *lay = prev_layout(cr, prev_w); psel_a = 0; psel_b = (long)strlen(pango_layout_get_text(lay)); g_object_unref(lay); cairo_destroy(cr); cairo_surface_destroy(cs); } break;
	case MI_FIND: search_focus = true; break; case MI_SIG: { pthread_t th; if (pthread_create(&th, NULL, sig_thread, NULL) == 0) pthread_detach(th); } break;
	case MI_ACCOUNTS: { char t[300]; snprintf(t, sizeof t, "Account: %s\\n\\nThe sign-in is kept in your keyring (or in a private file when the keyring is locked).", email[0] ? email : "none"); info_dialog("Accounts", t); } break;
	case MI_ABOUT: about_open(); break;
	case MI_EXIT: G.running = false; break; case MI_EMPTY: empty_folder(menu_target); break;
	case MI_NEWFOLDER: folder_op(1, -1); break; case MI_NEWSUB: folder_op(1, menu_target); break; case MI_RENAME: folder_op(2, menu_target); break; case MI_DELFOLDER: folder_op(3, menu_target); break;
	case 220: case 222: { pthread_t th; if (pthread_create(&th, NULL, stat_pick_thread, GINT_TO_POINTER(id == 220 ? 1 : 2)) == 0) pthread_detach(th); } break; case 221: start_compose(0); break;
	default: if (id >= 200 && id < 210) { char *d = stat_dir(), *f = g_strdup_printf("%s/%s.htm", d, STAT_NAMES[id - 200]); stat_compose(f); g_free(f); g_free(d); } else if (id >= MI_MOVE && id < MI_MOVE + MAXFOLD) move_msg_to(sel, id - MI_MOVE); break; }
}
static void menu_click(double x, double y) {                 /* a press while a menu is open */
	int it = menu_item_at(x, y); int ti = menu_top >= 0 ? menutop_at(x, y) : -1;
	if (it >= 0) { if (mitems[it].en) { int id = mitems[it].id; menu_open = false; menu_exec(id); } dirty = true; return; }
	menu_open = false; dirty = true; if (ti >= 0 && ti != menu_top) menu_build(ti, mtop_x[ti], MENU_H);
}
/* ---- the splash banner and the About dialog (the original Windows Mail art, drawn like the real ones) ---- */
static void ptext(cairo_t *cr, const char *markup, double x, double y, double w, int r, int g, int b, double alpha) {
	PangoLayout *lay = pango_cairo_create_layout(cr); PangoFontDescription *fd = pango_font_description_from_string(F); pango_layout_set_font_description(lay, fd); pango_font_description_free(fd); pango_layout_set_width(lay, (int)(w * PANGO_SCALE)); pango_layout_set_wrap(lay, PANGO_WRAP_WORD);
	pango_layout_set_markup(lay, markup, -1); cairo_move_to(cr, x, y); col(cr, r, g, b, alpha); pango_cairo_show_layout(cr, lay); g_object_unref(lay);
}
static void draw_about(cairo_t *cr) {
	col(cr, 240, 240, 240, 1); cairo_paint(cr);
	cairo_surface_t *bn = strip("aboutbanner"); if (bn) { cairo_save(cr); cairo_scale(cr, G.w / (double)cairo_image_surface_get_width(bn), 1); cairo_set_source_surface(cr, bn, 0, 0); cairo_paint(cr); cairo_restore(cr); }
	cairo_surface_t *lg = strip("logo48"); if (lg) { cairo_set_source_surface(cr, lg, 52, 14); cairo_paint(cr); }
	ptext(cr, "<span size=\"18000\">Windows<span size=\"10000\" rise=\"6000\">\xC2\xAE</span> Mail</span>", 109, 20, 380, 255, 255, 255, 1);
	ptext(cr, "Microsoft\xC2\xAE Windows\xC2\xAE\nVersion 6.0.6000.16386 (vista_rtm.061101-2205)\nCopyright \xC2\xA9 2006 Microsoft Corp. All rights reserved.", 48, 90, 440, 0, 0, 0, 1);
	ptext(cr, "The Windows Vista\xE2\x84\xA2 operating system and its user interface are protected by trademark and other pending or existing intellectual property rights in the United States and other countries.", 48, 150, 430, 0, 0, 0, 1);
	ptext(cr, "Portions of International CorrectSpell\xE2\x84\xA2 spelling correction system \xC2\xA9 1993 by Lernout &amp; Hauspie Speech Products N.V. All rights reserved.", 48, 232, 430, 0, 0, 0, 1);
	ptext(cr, "The American Heritage\xC2\xAE Dictionary of the English Language, Third Edition Copyright \xC2\xA9 1992 Houghton Mifflin Company. Electronic version licensed from Lernout &amp; Hauspie Speech Products N.V. All rights reserved.", 48, 282, 430, 0, 0, 0, 1);
	double bx = G.w - 123, by = G.h - 42, bw = 73, bh = 22; cairo_pattern_t *g = cairo_pattern_create_linear(0, by, 0, by + bh);
	if (about_hover_ok) { cairo_pattern_add_color_stop_rgb(g, 0, 234 / 255., 246 / 255., 253 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.5, 217 / 255., 240 / 255., 252 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.5, 190 / 255., 230 / 255., 253 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 167 / 255., 217 / 255., 245 / 255.); }
	else { cairo_pattern_add_color_stop_rgb(g, 0, 242 / 255., 242 / 255., 242 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.5, 235 / 255., 235 / 255., 235 / 255.); cairo_pattern_add_color_stop_rgb(g, 0.5, 221 / 255., 221 / 255., 221 / 255.); cairo_pattern_add_color_stop_rgb(g, 1, 207 / 255., 207 / 255., 207 / 255.); }
	rrect(cr, bx + .5, by + .5, bw, bh, 3); cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g); col(cr, 60, 127, 177, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	rrect(cr, bx + 1.5, by + 1.5, bw - 2, bh - 2, 2); col(cr, 255, 255, 255, 0.7); cairo_stroke(cr); ui_text(cr, F, "OK", bx, by + 3, bw, 1, 0, 0, 0, 1, false);
}
static void about_open(void) {
	char self[600]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n <= 0) return; self[n] = 0; char *argv[] = { self, "--about", NULL }; g_spawn_async(NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
}
static void draw(cairo_t *cr) {
	if (about_mode) { draw_about(cr); return; }
	if (compose_mode) { draw_compose(cr); return; }
	col(cr, 255, 255, 255, 1); cairo_paint(cr);
	draw_menubar(cr); draw_toolbar(cr); draw_tree(cr); draw_list(cr); draw_preview(cr); draw_status(cr); draw_menu(cr);
	if (mdrag_active && mdrag_row >= 0 && mdrag_row < n_msgs) { const char *t = msgs[mdrag_row].subj; double w = fmin(ui_text_width(F, t) + 34, 320); rrect(cr, px + 14.5, py + 10.5, w, 22, 3); col(cr, 255, 255, 255, 0.92); cairo_fill_preserve(cr); col(cr, 90, 120, 180, 1); cairo_set_line_width(cr, 1); cairo_stroke(cr); icon(cr, "msg", msgs[mdrag_row].unread ? 9 : 10, px + 20, py + 14, 1); text(cr, t, px + 40, py + 14, w - 32, 0, 0, 0, 0); }
	if (!email[0]) { col(cr, 255, 255, 255, 0.92); cairo_rectangle(cr, TREE_W, PANE_Y, G.w - TREE_W, G.h - PANE_Y - STATUS_H); cairo_fill(cr); text(cr, "No e-mail account is set up.", TREE_W, PANE_Y + 80, G.w - TREE_W, 1, 0, 0, 0); text(cr, "Run  wayhorn-mailtest login  to sign in with Google, then open Wayhorn Mail again.", TREE_W, PANE_Y + 104, G.w - TREE_W, 1, 80, 90, 110); }
}

/* ---- Wayland plumbing ---- */
struct buf { void *data; size_t size; };
static void buf_release(void *d, struct wl_buffer *b) { struct buf *bf = d; wl_buffer_destroy(b); munmap(bf->data, bf->size); free(bf); }
static const struct wl_buffer_listener buf_listener = { buf_release };
static void redraw(void) {
	if (!G.configured) return; int w = G.w, h = G.h, stride = w * 4; size_t size = (size_t)stride * h; int fd = memfd_create("wayhorn-mail", MFD_CLOEXEC); if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size); struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd); struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buf_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride); cairo_t *cr = cairo_create(cs); draw(cr); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(G.surf, wb, 0, 0); wl_surface_damage_buffer(G.surf, 0, 0, w, h); wl_surface_commit(G.surf); dirty = false;
}

/* the splash: the original banner, an overlay in the middle of the screen for a couple of seconds, clicks go through it */
static struct zwlr_layer_shell_v1 *lshell; static struct wl_surface *sp_surf; static struct zwlr_layer_surface_v1 *sp_ls; static bool sp_open, sp_drawn; static uint64_t sp_end;
static void draw_splash(cairo_t *cr) {
	cairo_surface_t *bg = strip("splash"); if (bg) { cairo_set_source_surface(cr, bg, 0, 0); cairo_paint(cr); } cairo_surface_t *lg = strip("logo48"); if (lg) { cairo_set_source_surface(cr, lg, 34, 70); cairo_paint(cr); }
	ptext(cr, "<span size=\"16500\">Windows<span size=\"9500\" rise=\"7000\">\xC2\xAE</span> Mail</span>", 93, 74, 330, 255, 255, 255, 1);
	ptext(cr, "\xC2\xA9" "2006 Microsoft Corporation. All rights reserved.\nThis program is protected by U.S. and international copyright laws as described in the Help/About box.", 93, 108, 322, 255, 255, 255, 0.92);
}
static void sp_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
	(void)d; (void)w; (void)h; zwlr_layer_surface_v1_ack_configure(ls, serial); if (sp_drawn) return; sp_drawn = true; int bw = 439, bh = 265, stride = bw * 4; size_t size = (size_t)stride * bh; int fd = memfd_create("mail-splash", MFD_CLOEXEC); if (fd < 0 || ftruncate(fd, size) < 0) return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size); struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, bw, bh, stride, WL_SHM_FORMAT_ARGB8888); wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buf_listener, bf); cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, bw, bh, stride); cairo_t *cr = cairo_create(cs); draw_splash(cr); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(sp_surf, wb, 0, 0); wl_surface_damage_buffer(sp_surf, 0, 0, bw, bh); wl_surface_commit(sp_surf);
}
static void sp_closed(void *d, struct zwlr_layer_surface_v1 *ls) { (void)d; (void)ls; sp_open = false; }
static const struct zwlr_layer_surface_v1_listener sp_listener = { sp_configure, sp_closed };
static void splash_show(void) {
	if (!lshell || getenv("WAYHORN_MAIL_NOSPLASH")) return; sp_surf = wl_compositor_create_surface(G.comp); struct wl_region *empty = wl_compositor_create_region(G.comp); wl_surface_set_input_region(sp_surf, empty); wl_region_destroy(empty);
	sp_ls = zwlr_layer_shell_v1_get_layer_surface(lshell, sp_surf, NULL, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "mail-splash"); zwlr_layer_surface_v1_set_size(sp_ls, 439, 265); zwlr_layer_surface_v1_set_anchor(sp_ls, 0); zwlr_layer_surface_v1_set_exclusive_zone(sp_ls, -1);
	zwlr_layer_surface_v1_set_keyboard_interactivity(sp_ls, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE); zwlr_layer_surface_v1_add_listener(sp_ls, &sp_listener, NULL); wl_surface_commit(sp_surf); sp_open = true; sp_end = now_ms() + 2300;
}
static void splash_hide(void) { if (!sp_open) return; zwlr_layer_surface_v1_destroy(sp_ls); wl_surface_destroy(sp_surf); sp_open = false; }
static int row_at(double x, double y) { if (x < TREE_W || y < PANE_Y + HDR_H || y >= PANE_Y + list_h()) return -1; int i = (int)((y - PANE_Y - HDR_H + list_scroll) / ROW_H); return i >= 0 && i < n_msgs ? i : -1; }
static int tree_at(double x, double y) { if (x > TREE_W) return -1; int i = (int)((y - PANE_Y - 8 - 18) / 18); return y >= PANE_Y + 26 && i >= 0 && i < n_folders ? i : -1; }
static int tb_at(double x, double y) { if (y < TB_Y || y >= TB_Y + TB_H) return -1; for (int i = 0; i < 11; i++) if (TBX[i][1] > 0 && x >= TBX[i][0] && x < TBX[i][1]) return i; return -1; }

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; (void)sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); }
static void start_msg_drag(int row);
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; (void)sf; if (!compose_mode && mdrag_active && mdrag_row >= 0) { int row = mdrag_row; mdrag_row = -1; mdrag_active = false; mdrag_over = -1; start_msg_drag(row); } hover_tb = hover_row = hover_tree = -1; dirty = true; }
static void start_msg_drag(int row) {                         /* a message dragged out of the window: an .eml file */
	if (row < 0 || row >= n_msgs) return; const char *raw = NULL; char *cr = NULL; size_t len = 0; if (sel == row && body_raw) { raw = body_raw; len = body_raw_n; } else { cr = mcache_get_body(email, msgs[row].mid, &len); raw = cr; }
	if (!raw) { say("Open the message first, then drag it."); return; } char nm[300]; snprintf(nm, sizeof nm, "%s.eml", msgs[row].subj[0] ? msgs[row].subj : "message"); start_file_drag(nm, raw, len); g_free(cr);
}
static void start_att_drag(int i) {
	if (!body_raw || i < 0 || i >= n_atts) return; size_t len = 0; char *d = mm_attachment_data(body_raw, body_raw_n, i, &len); if (!d) return; start_file_drag(atts[i].name, d, len); g_free(d);
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); if (about_mode) { bool h = px >= G.w - 123 && px < G.w - 50 && py >= G.h - 42 && py < G.h - 20; if (h != about_hover_ok) { about_hover_ok = h; dirty = true; } return; } if (compose_mode) { int h = -1; if (h != hover_tb) { hover_tb = h; dirty = true; } compose_motion(px, py); return; }
	if (menu_open) { int h = menu_item_at(px, py); int ti = menu_top >= 0 ? menutop_at(px, py) : -1; if (h != menu_hover) { menu_hover = h; dirty = true; } if (ti >= 0 && ti != menu_top) menu_build(ti, mtop_x[ti], MENU_H); return; }
	int a = tb_at(px, py), b = row_at(px, py), c = tree_at(px, py);
	if (mdrag_row >= 0) { if (!mdrag_active && hypot(px - mdrag_x0, py - mdrag_y0) > 6) mdrag_active = true; if (mdrag_active) { mdrag_over = tree_at(px, py); dirty = true; } }
	{ bool outside = px < 4 || py < 4 || px >= G.w - 20 || py >= G.h - 20;        /* near the edge: after the pointer leaves, the compositor refuses to start a drag, so it has to start before */
		if (outside && mdrag_active && mdrag_row >= 0) { int row = mdrag_row; mdrag_row = -1; mdrag_active = false; mdrag_over = -1; start_msg_drag(row); dirty = true; }
		if (adrag >= 0) { if (hypot(px - adx0, py - ady0) > 6) amoved = true; if (outside && amoved) { int a = adrag; adrag = -1; start_att_drag(a); } } }
	if (psel_drag) { long ix; if (prev_index(px, py, &ix)) { psel_b = ix; dirty = true; } }
	int ha = att_at(px, py); if (a != hover_tb || b != hover_row || c != hover_tree || ha != hover_att) { hover_tb = a; hover_row = b; hover_tree = c; hover_att = ha; dirty = true; }
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)t; last_serial = serial; if (about_mode) { if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED && px >= G.w - 123 && px < G.w - 50 && py >= G.h - 42 && py < G.h - 20) G.running = false; return; } if (compose_mode && button == BTN_LEFT) { if (state == WL_POINTER_BUTTON_STATE_PRESSED) compose_press(px, py); else compose_release(); dirty = true; return; }
	if (!compose_mode && button == BTN_LEFT) { if (state == WL_POINTER_BUTTON_STATE_PRESSED) tb_down = tb_at(px, py); else if (tb_down >= 0) { tb_down = -1; dirty = true; } }
	if (!compose_mode && menu_open) { if (state == WL_POINTER_BUTTON_STATE_PRESSED) menu_click(px, py); return; }
	if (!compose_mode && state == WL_POINTER_BUTTON_STATE_PRESSED && button == BTN_RIGHT) { int rr = row_at(px, py), tr = tree_at(px, py); if (rr >= 0) { if (rr != sel) open_msg(rr); menu_build(10, px, py); } else if (tr >= 0) { menu_target = tr; menu_build(11, px, py); } else if (px < TREE_W && py >= PANE_Y) { menu_target = -1; menu_build(11, px, py); } return; }
	if (!compose_mode && state == WL_POINTER_BUTTON_STATE_PRESSED && button == BTN_LEFT) { int ti = menutop_at(px, py); if (ti >= 0) { menu_build(ti, mtop_x[ti], MENU_H); return; } }
	if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED && adrag >= 0) { int a = adrag; adrag = -1; if (!amoved) save_attachment(a); dirty = true; return; }
	if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED && mdrag_row >= 0) { int row = mdrag_row; bool act = mdrag_active; mdrag_row = -1; mdrag_active = false; mdrag_over = -1; if (act) { int fi = tree_at(px, py); if (fi >= 0 && fi != cur_folder) { if (folders[fi].local || !folders[fi].path[0]) say("That folder is not available."); else move_msg_to(row, fi); } } dirty = true; return; }
	if (button == BTN_LEFT && state == WL_POINTER_BUTTON_STATE_RELEASED) { if (psel_drag) { psel_drag = false; if (psel_a == psel_b) psel_a = psel_b = -1; dirty = true; } return; }
	if (button != BTN_LEFT || state != WL_POINTER_BUTTON_STATE_PRESSED) return;
	psel_a = psel_b = -1;
	if (ib_h() > 0 && px >= TREE_W && py >= PANE_Y + list_h() + 1 + PREV_HDR && py < PANE_Y + list_h() + 1 + PREV_HDR + ib_h() && sel >= 0 && sel < n_msgs) { static bool busy_dummy; (void)busy_dummy; struct job *j = g_new0(struct job, 1); j->seq = msgs[sel].seq; start_thread(images_thread, j); say("Downloading pictures..."); dirty = true; return; }
	{ int at = att_at(px, py); if (at >= 0) { adrag = at; amoved = false; adx0 = px; ady0 = py; dirty = true; return; } }
	{ int lk = link_at(px, py); if (lk >= 0) { char *argv[] = { "xdg-open", body_links[lk].url, NULL }; g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL); say("Opening the link in your browser..."); dirty = true; return; } }
	{ long ix; if (px >= TREE_W && att_at(px, py) < 0 && prev_index(px, py, &ix)) { psel_a = psel_b = ix; psel_drag = true; } }
	search_focus = px >= G.w - 196 && py < MENU_H; if (px >= G.w - 28 && py < MENU_H) { if (search[0]) start_search(); }
	int tb = tb_at(px, py); if (tb == 7) { load_folder(cur_folder); say("Send/Receive: sending and downloading..."); start_flush(); }
	else if (tb == 0) { if (px >= 96) menu_build(20, 0, TB_Y + TB_H); else start_compose(0); } else if (tb == 1) start_compose(1); else if (tb == 2) start_compose(2); else if (tb == 3) start_compose(3); else if (tb == 5) delete_msg(); else if (tb == 4) print_message();
	int tr = tree_at(px, py); if (tr >= 0 && tr != cur_folder) { if (folders[tr].path[0] || folders[tr].local) load_folder(tr); else say("That folder is still being looked up."); }
	int r = row_at(px, py); static uint64_t lc_t; static int lc_r = -1; if (r >= 0 && r == lc_r && now_ms() - lc_t < (uint64_t)ui_double_click_ms() && cur_folder == 4) { open_draft(r); lc_r = -1; dirty = true; return; } if (r >= 0) { lc_r = r; lc_t = now_ms(); }
	if (r >= 0) { if (r != sel || loading_body || !body_txt) open_msg(r); mdrag_row = r; mdrag_x0 = px; mdrag_y0 = py; mdrag_active = false; }
	dirty = true;
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t v) {
	(void)d; (void)p; (void)t; if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) return; double dv = wl_fixed_to_double(v) * 2.5;
	if (compose_mode) { c_scroll = fmax(0, c_scroll + dv); dirty = true; return; }
	if (py < PANE_Y + list_h() && px >= TREE_W) { double max = fmax(0, n_msgs * ROW_H - (list_h() - HDR_H)); list_scroll = fmin(max, fmax(0, list_scroll + dv)); }
	else if (px >= TREE_W) { body_scroll = fmax(0, body_scroll + dv); }
	dirty = true;
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis, ptr_frame, ptr_axis_source, ptr_axis_stop, ptr_axis_discrete };

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k; if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) { if (xkb_st) xkb_state_unref(xkb_st); if (xkb_map) xkb_keymap_unref(xkb_map); xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS); xkb_st = xkb_map ? xkb_state_new(xkb_map) : NULL; munmap(map, size); } }
	close(fd);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)s; (void)sf; (void)keys; }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp); }
static bool ctrl_down, shift_down;                      /* also followed from the key events themselves */
static int rep_rate = 25, rep_delay = 400; static bool rep_on; static uint32_t rep_key; static uint64_t rep_next;
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t dl) { (void)d; (void)k; if (r > 0) rep_rate = r; if (dl > 0) rep_delay = dl; }
static void key_press(uint32_t key) {
	if (!xkb_st) return; if (about_mode) { xkb_keysym_t sy = xkb_state_key_get_one_sym(xkb_st, key + 8); if (sy == XKB_KEY_Escape || sy == XKB_KEY_Return || sy == XKB_KEY_KP_Enter || sy == XKB_KEY_space) G.running = false; return; }
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	if (compose_mode) { compose_key(sym, key, ctrl_down || xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0, shift_down || xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0); return; }
	if (search_focus) { size_t n = strlen(search); if (sym == XKB_KEY_Escape) { search_focus = false; end_search(); } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) start_search(); else if (sym == XKB_KEY_BackSpace) { while (n && ((unsigned char)search[n - 1] & 0xC0) == 0x80) n--; if (n) search[n - 1] = 0; }
		else { char u[8]; int l = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u); if (l > 0 && (unsigned char)u[0] >= 32 && n + l < sizeof search - 1) { memcpy(search + n, u, l); search[n + l] = 0; } } dirty = true; return; }
	if (ctrl_down && (sym == XKB_KEY_c || sym == XKB_KEY_C)) { char *t = prev_seltext(); if (t) { clip_copy(t); g_free(t); say("Copied."); dirty = true; } return; }
	if (ctrl_down && (sym == XKB_KEY_a || sym == XKB_KEY_A)) { if (body_txt && !loading_body) { psel_a = 0; psel_b = (long)strlen(body_mk ? body_txt : body_txt); char *all = NULL; cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4); cairo_t *cr = cairo_create(cs); PangoLayout *lay = prev_layout(cr, prev_w); psel_b = (long)strlen(pango_layout_get_text(lay)); g_object_unref(lay); cairo_destroy(cr); cairo_surface_destroy(cs); (void)all; dirty = true; } return; }
	if (menu_open) { if (sym == XKB_KEY_Escape) { menu_open = false; dirty = true; } return; }
	if (ctrl_down && (sym == XKB_KEY_p || sym == XKB_KEY_P)) { print_message(); return; }
	if (ctrl_down && (sym == XKB_KEY_n || sym == XKB_KEY_N)) { start_compose(0); return; }
	if (ctrl_down && (sym == XKB_KEY_r || sym == XKB_KEY_R)) { start_compose(shift_down ? 2 : 1); return; }
	if (ctrl_down && (sym == XKB_KEY_f || sym == XKB_KEY_F)) { start_compose(3); return; }
	if (ctrl_down && (sym == XKB_KEY_m || sym == XKB_KEY_M)) { menu_exec(MI_SENDRECV); return; }
	if (sym == XKB_KEY_Delete && !search_focus) { delete_msg(); return; }
	if (sym == XKB_KEY_F5) { load_folder(cur_folder); return; }
	if (sym == XKB_KEY_Down || sym == XKB_KEY_Up) { int n = sel < 0 ? 0 : sel + (sym == XKB_KEY_Down ? 1 : -1); if (n_msgs && n >= 0 && n < n_msgs) { open_msg(n); double ry = n * ROW_H, vis = list_h() - HDR_H; if (ry < list_scroll) list_scroll = ry; if (ry + ROW_H > list_scroll + vis) list_scroll = ry + ROW_H - vis; } return; }
	if (sym == XKB_KEY_Page_Down) { body_scroll += (G.h - PANE_Y - list_h() - 80); dirty = true; } if (sym == XKB_KEY_Page_Up) { body_scroll = fmax(0, body_scroll - (G.h - PANE_Y - list_h() - 80)); dirty = true; }
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)time; last_serial = serial;
	if (key == 29 || key == 97) ctrl_down = state == WL_KEYBOARD_KEY_STATE_PRESSED; if (key == 42 || key == 54) shift_down = state == WL_KEYBOARD_KEY_STATE_PRESSED;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) { if (key == rep_key) rep_on = false; return; }
	key_press(key); if (xkb_map && xkb_keymap_key_repeats(xkb_map, key + 8)) { rep_key = key; rep_on = true; rep_next = now_ms() + rep_delay; } else rep_on = false;
}
static const struct wl_keyboard_listener kb_listener = { kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat };

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) { (void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.ptr) { G.ptr = wl_seat_get_pointer(seat); wl_pointer_add_listener(G.ptr, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.kb) { G.kb = wl_seat_get_keyboard(seat); wl_keyboard_add_listener(G.kb, &kb_listener, NULL); } }
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };
static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { (void)d; xdg_surface_ack_configure(xs, serial); G.configured = true; redraw(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st) { (void)d; (void)t; (void)st; if (w > 0) G.w = w; if (h > 0) G.h = h; }
static void top_close(void *d, struct xdg_toplevel *t) {
	(void)d; (void)t;
	if (compose_mode && sending) return;                       /* it is being sent: let it finish */
	if (compose_mode && !send_done && !draft_busy && drafts_path[0] && compose_hash() != init_hash) { draft_busy = true; prep_send_body(); pthread_t th; if (pthread_create(&th, NULL, close_thread, NULL) == 0) pthread_detach(th); else { draft_busy = false; G.running = false; } return; }
	G.running = false;
}
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };
static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) { (void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name)) lshell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 1);
	else if (!strcmp(iface, wl_data_device_manager_interface.name)) ddm = wl_registry_bind(r, name, &wl_data_device_manager_interface, ver < 3 ? ver : 3);
	else if (!strcmp(iface, wl_seat_interface.name)) { G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(G.seat, &seat_listener, NULL); } }
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int main(int argc, char **argv) {
	atexit(drag_gc_all);
	if (argc > 1 && !strcmp(argv[1], "--compose")) compose_mode = true; if (argc > 1 && !strcmp(argv[1], "--about")) about_mode = true;
	ui_init(); ui_dark_text(true); F = ui_font; FB = ui_font_bold; xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS); curl_global_init(CURL_GLOBAL_DEFAULT); efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	{ char a[4][160]; if (ma_accounts(a, 4) > 0) snprintf(email, sizeof email, "%s", a[0]); }
	if (about_mode) { G.w = 528; G.h = 388; }
	if (compose_mode) { atexit(fwd_cleanup);  compose_load(argc > 2 ? argv[2] : NULL); G.w = 890; G.h = 686; { const char *td = getenv("WAYHORN_MAIL_DROP"); if (td && *td) compose_drop(td, 0, 100000); } { const char *tp = getenv("WAYHORN_MAIL_PIC"); if (tp && *tp) { pend_pic = g_strdup(tp); compose_pending(); } } }       /* tests: pre-insert a picture */
	G.dpy = wl_display_connect(NULL); if (!G.dpy) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.dpy); wl_registry_add_listener(reg, &reg_listener, NULL); wl_display_roundtrip(G.dpy);
	if (!G.comp || !G.shm || !G.wm) { fprintf(stderr, "missing Wayland globals\n"); return 1; }
	if (ddm && G.seat) { ddev = wl_data_device_manager_get_data_device(ddm, G.seat); wl_data_device_add_listener(ddev, &dd_listener, NULL); }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL); G.surf = wl_compositor_create_surface(G.comp); G.xs = xdg_wm_base_get_xdg_surface(G.wm, G.surf); xdg_surface_add_listener(G.xs, &xs_listener, NULL);
	G.top = xdg_surface_get_toplevel(G.xs); xdg_toplevel_add_listener(G.top, &top_listener, NULL); xdg_toplevel_set_title(G.top, about_mode ? "About Wayhorn Mail" : compose_mode ? "New Message" : "Inbox - Wayhorn Mail"); xdg_toplevel_set_app_id(G.top, "wayhorn-mail"); if (about_mode) { xdg_toplevel_set_min_size(G.top, 528, 388); xdg_toplevel_set_max_size(G.top, 528, 388); } else xdg_toplevel_set_min_size(G.top, 640, 420); wl_surface_commit(G.surf);
	if (!compose_mode && !about_mode) splash_show();
	if (email[0] && !compose_mode && !about_mode) { pthread_t th; if (pthread_create(&th, NULL, folders_thread, NULL) == 0) pthread_detach(th); load_folder(0); refresh_outbox_count(); start_flush(); }
	while (G.running) {
		wl_display_flush(G.dpy); if (!wl_loop_prepare(G.dpy)) break;
		struct pollfd pf[2] = { { wl_display_get_fd(G.dpy), POLLIN, 0 }, { efd, POLLIN, 0 } };
		int wait_ms = 500; if (sp_open) { int left = (int)(sp_end - now_ms()); if (left < wait_ms) wait_ms = left < 10 ? 10 : left; } if (rep_on) { int left = (int)(rep_next - now_ms()); wait_ms = left < 0 ? 0 : left; }
		if (poll(pf, 2, wait_ms) > 0 && (pf[0].revents & POLLIN)) { if (wl_display_read_events(G.dpy) < 0) break; } else wl_display_cancel_read(G.dpy);
		if (wl_display_dispatch_pending(G.dpy) < 0) break;
		if (pf[1].revents & POLLIN) { uint64_t v; if (read(efd, &v, 8)) {} if (compose_mode) compose_pending(); if (want_quit) G.running = false; if (folders_reload) { folders_reload = false; pthread_t th; if (!compose_mode && pthread_create(&th, NULL, folders_thread, NULL) == 0) pthread_detach(th); } if (folder_gone) { folder_gone = false; if (!compose_mode) load_folder(0); } if (outbox_reload) { outbox_reload = false; refresh_outbox_count(); if (!compose_mode && cur_folder == 1) load_outbox(); } dirty = true; }
		if (compose_mode && now_ms() > next_autosave) { next_autosave = now_ms() + 60000; if (drafts_path[0] && !sending && !draft_busy && !want_quit && compose_hash() != init_hash) start_draft_save(false); }
		if (sp_open && now_ms() >= sp_end) splash_hide();
		drag_gc(false); if (!compose_mode && email[0] && now_ms() > next_flush) { next_flush = now_ms() + 120000; start_flush(); }
		if (rep_on && now_ms() >= rep_next) { key_press(rep_key); rep_next += 1000 / (rep_rate > 0 ? rep_rate : 25); if (rep_next < now_ms()) rep_next = now_ms() + 20; }
		if (compose_mode && send_done) break;
		if (loading_list || loading_body || sending || now_ms() < status_until + 500) dirty = true;
		if (dirty) redraw();
	}
	return 0;
}
