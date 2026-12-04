/* mailmime: see mailmime.h */
#define _GNU_SOURCE
#include "mailmime.h"
#include <ctype.h>
#include <glib.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *to_utf8(const char *s, gsize n, const char *charset) {
	if (!charset || !*charset || !g_ascii_strcasecmp(charset, "utf-8") || !g_ascii_strcasecmp(charset, "us-ascii")) { if (g_utf8_validate(s, n, NULL)) return g_strndup(s, n); }
	char *o = g_convert(s, n, "UTF-8", charset && *charset ? charset : "ISO-8859-1", NULL, NULL, NULL);
	if (!o) o = g_convert_with_fallback(s, n, "UTF-8", "ISO-8859-1", "?", NULL, NULL, NULL);
	return o ? o : g_strndup(s, n);
}

static int hexv(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

/* quoted-printable; in header words '_' is a space */
static char *qp_decode(const char *s, gsize n, int header, gsize *out) {
	GString *g = g_string_sized_new(n);
	for (gsize i = 0; i < n; i++) {
		if (s[i] == '=' && i + 2 < n + 0 && hexv(s[i + 1]) >= 0 && hexv(s[i + 2]) >= 0) { g_string_append_c(g, hexv(s[i + 1]) * 16 + hexv(s[i + 2])); i += 2; }
		else if (s[i] == '=' && i + 1 < n && (s[i + 1] == '\r' || s[i + 1] == '\n')) { i++; if (s[i] == '\r' && i + 1 < n && s[i + 1] == '\n') i++; }     /* soft line break */
		else if (header && s[i] == '_') g_string_append_c(g, ' ');
		else g_string_append_c(g, s[i]);
	}
	*out = g->len; return g_string_free(g, FALSE);
}

char *mm_decode_words(const char *s) {
	GString *out = g_string_new(NULL); const char *p = s; int prev_enc = 0;
	while (*p) {
		if (p[0] == '=' && p[1] == '?') {
			const char *cs = p + 2, *q1 = strchr(cs, '?');
			if (q1 && q1[1] && q1[2] == '?') {
				char enc = (char)toupper((unsigned char)q1[1]); const char *tx = q1 + 3, *end = strstr(tx, "?=");
				if (end && (enc == 'B' || enc == 'Q')) {
					char *charset = g_strndup(cs, q1 - cs), *star = strchr(charset, '*'); if (star) *star = 0;
					gsize dl = 0; char *raw;
					if (enc == 'B') { char *t = g_strndup(tx, end - tx); raw = (char *)g_base64_decode(t, &dl); g_free(t); } else raw = qp_decode(tx, end - tx, 1, &dl);
					char *u = to_utf8(raw, dl, charset); g_string_append(out, u); g_free(u); g_free(raw); g_free(charset);
					p = end + 2; prev_enc = 1; continue;
				}
			}
		}
		if (prev_enc && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {          /* white space between two encoded words is dropped */
			const char *w = p; while (*w == ' ' || *w == '\t' || *w == '\r' || *w == '\n') w++;
			if (w[0] == '=' && w[1] == '?') { p = w; continue; }
		}
		g_string_append_c(out, *p++); prev_enc = 0;
	}
	char *r = g_string_free(out, FALSE);
	if (!g_utf8_validate(r, -1, NULL)) { char *v = g_utf8_make_valid(r, -1); g_free(r); r = v; }
	return r;
}

/* header block -> value of NAME, unfolded (case-insensitive) */
static char *raw_header(const char *hdr, size_t hn, const char *name) {
	size_t nl = strlen(name); const char *p = hdr, *end = hdr + hn;
	while (p < end) {
		const char *eol = memchr(p, '\n', end - p); if (!eol) eol = end;
		if ((size_t)(eol - p) > nl && !g_ascii_strncasecmp(p, name, nl) && p[nl] == ':') {
			GString *g = g_string_new(NULL); const char *v = p + nl + 1;
			for (;;) {
				const char *le = eol; if (le > v && le[-1] == '\r') le--;
				g_string_append_len(g, v, le - v);
				if (eol >= end || eol + 1 >= end || (eol[1] != ' ' && eol[1] != '\t')) break;
				p = eol + 1; eol = memchr(p, '\n', end - p); if (!eol) eol = end; v = p; g_string_append_c(g, ' ');
			}
			char *r = g_strstrip(g_string_free(g, FALSE)); return r;
		}
		p = eol + 1;
	}
	return NULL;
}

char *mm_header(const char *raw, const char *name) {
	const char *he = strstr(raw, "\r\n\r\n"); size_t hn = he ? (size_t)(he - raw) : strlen(raw);
	char *v = raw_header(raw, hn, name); if (!v) return NULL;
	char *d = mm_decode_words(v); g_free(v); return d;
}

static char *param(const char *ct, const char *key) {            /* boundary="x" / charset=y */
	size_t kl = strlen(key); const char *p = ct;
	while ((p = strcasestr(p, key))) {
		if ((p == ct || p[-1] == ' ' || p[-1] == ';' || p[-1] == '\t') && p[kl] == '=') {
			p += kl + 1; if (*p == '"') { p++; const char *e = strchr(p, '"'); return g_strndup(p, e ? (gsize)(e - p) : strlen(p)); }
			const char *e = p; while (*e && *e != ';' && *e != ' ' && *e != '\t') e++; return g_strndup(p, e - p);
		}
		p += kl;
	}
	return NULL;
}

/* ---- HTML -> text ---- */
static const char *ent(const char *p, const char **rep) {
	static const struct { const char *n, *r; } E[] = { { "amp;", "&" }, { "lt;", "<" }, { "gt;", ">" }, { "quot;", "\"" }, { "apos;", "'" }, { "nbsp;", " " }, { "euro;", "\xE2\x82\xAC" }, { "hellip;", "\xE2\x80\xA6" }, { "ndash;", "\xE2\x80\x93" }, { "mdash;", "\xE2\x80\x94" }, { "rsquo;", "\xE2\x80\x99" }, { "lsquo;", "\xE2\x80\x98" }, { "rdquo;", "\xE2\x80\x9D" }, { "ldquo;", "\xE2\x80\x9C" }, { "copy;", "\xC2\xA9" }, { "agrave;", "\xC3\xA0" }, { "egrave;", "\xC3\xA8" }, { "eacute;", "\xC3\xA9" }, { "igrave;", "\xC3\xAC" }, { "ograve;", "\xC3\xB2" }, { "ugrave;", "\xC3\xB9" } };
	for (unsigned i = 0; i < sizeof E / sizeof *E; i++) if (!strncmp(p, E[i].n, strlen(E[i].n))) { *rep = E[i].r; return p + strlen(E[i].n); }
	return NULL;
}
static const char *ent_rep(const char *p, const char **rep) { return ent(p, rep); }

/* ---- HTML -> Pango markup for the reading pane (bold/italic/underline, colours, sizes, headings, lists, links) ---- */
struct mk {
	GString *g; size_t plen; int nl; bool sp; struct mm_link *lk; int max, nlk; size_t lstart; char lurl[512];
	struct { char name[12]; const char *close; bool islink; } st[64]; int nst; int ldepth; bool ordered[8]; int lcount[8]; size_t html_plen;
	struct mm_img *im; int maxim, nim, blocked; bool allow_img;
};
static __thread struct mk *rich;
static void mk_raw(struct mk *m, const char *s, size_t n) {
	for (size_t i = 0; i < n; i++) { char c = s[i]; if (c == '&') g_string_append(m->g, "&amp;"); else if (c == '<') g_string_append(m->g, "&lt;"); else if (c == '>') g_string_append(m->g, "&gt;"); else g_string_append_c(m->g, c); }
	m->plen += n; m->nl = 0; m->sp = false;
}
static void mk_nl(struct mk *m, int n) { if (!m->plen) return; while (m->nl < n) { g_string_append_c(m->g, '\n'); m->plen++; m->nl++; } m->sp = false; }
static char *tag_end(const char *p);
static bool invisible(const char *p, size_t n) { if (n < 2) return false; gunichar c = g_utf8_get_char(p); return c == 0x34F || c == 0xAD || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) || c == 0x2060 || c == 0xFEFF || c == 0x180E; }
static const char *skip_elem(const char *p, const char *name) {          /* past the matching close tag of an element we do not show */
	int depth = 1; size_t nl = strlen(name);
	while (*p) { const char *lt = strchr(p, '<'); if (!lt) return p + strlen(p);
		if (lt[1] == '/' && !g_ascii_strncasecmp(lt + 2, name, nl) && !isalnum((unsigned char)lt[2 + nl])) { if (--depth == 0) { const char *e = strchr(lt, '>'); return e ? e + 1 : lt + strlen(lt); } }
		else if (!g_ascii_strncasecmp(lt + 1, name, nl) && !isalnum((unsigned char)lt[1 + nl])) { char *e = tag_end(lt); if (e && e[-1] != '/') depth++; }
		p = lt + 1; }
	return p;
}
static void mk_ch(struct mk *m, const char *p, size_t n) {            /* one character of running text: whitespace collapses */
	if (invisible(p, n)) return;
	bool ws = n == 1 && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'); if (n == 2 && (unsigned char)p[0] == 0xC2 && (unsigned char)p[1] == 0xA0) ws = true;
	if (ws) { if (m->nl == 0 && m->plen) m->sp = true; return; }
	if (m->sp) { g_string_append_c(m->g, ' '); m->plen++; m->sp = false; } mk_raw(m, p, n);
}
static char *tag_end(const char *p) { char q = 0; for (; *p; p++) { if (q) { if (*p == q) q = 0; } else if (*p == '"' || *p == '\'') q = *p; else if (*p == '>') return (char *)p; } return NULL; }
static char *tag_attr(const char *tag, const char *key) {
	size_t kl = strlen(key);
	for (const char *p = tag; *p; p++) if ((p == tag || isspace((unsigned char)p[-1])) && !g_ascii_strncasecmp(p, key, kl)) {
		const char *q = p + kl; while (isspace((unsigned char)*q)) q++; if (*q != '=') continue; q++; while (isspace((unsigned char)*q)) q++;
		if (*q == '"' || *q == '\'') { char qc = *q++; const char *e = strchr(q, qc); return e ? g_strndup(q, e - q) : g_strdup(q); }
		const char *e = q; while (*e && !isspace((unsigned char)*e) && *e != '>') e++; return g_strndup(q, e - q);
	}
	return NULL;
}
static bool css_color(const char *v, char out[8]) {
	while (isspace((unsigned char)*v)) v++; unsigned r = 0, g = 0, b = 0;
	if (*v == '#') { size_t l = strlen(v + 1); while (l && isspace((unsigned char)v[l])) l--; if (l >= 6 && sscanf(v + 1, "%2x%2x%2x", &r, &g, &b) == 3) ; else if (l >= 3 && sscanf(v + 1, "%1x%1x%1x", &r, &g, &b) == 3) { r *= 17; g *= 17; b *= 17; } else return false; }
	else if (!g_ascii_strncasecmp(v, "rgb(", 4)) { if (sscanf(v + 4, "%u , %u , %u", &r, &g, &b) != 3 && sscanf(v + 4, "%u %u %u", &r, &g, &b) != 3) return false; }
	else { static const struct { const char *n; unsigned c; } N[] = { { "black", 0x000000 }, { "red", 0xff0000 }, { "green", 0x008000 }, { "blue", 0x0000ff }, { "gray", 0x808080 }, { "grey", 0x808080 }, { "orange", 0xff8000 }, { "purple", 0x800080 }, { "navy", 0x000080 }, { "maroon", 0x800000 }, { "teal", 0x008080 }, { "olive", 0x808000 } };
		bool ok = false; for (unsigned i = 0; i < sizeof N / sizeof *N; i++) if (!g_ascii_strncasecmp(v, N[i].n, strlen(N[i].n)) && !isalpha((unsigned char)v[strlen(N[i].n)])) { r = N[i].c >> 16; g = (N[i].c >> 8) & 255; b = N[i].c & 255; ok = true; } if (!ok) return false; }
	if (r > 255 || g > 255 || b > 255) return false; if (0.299 * r + 0.587 * g + 0.114 * b > 215) return false;       /* near-white text would vanish on our white page */
	snprintf(out, 8, "#%02x%02x%02x", r, g, b); return true;
}
static int css_pt(const char *v) { char *e; double x = g_ascii_strtod(v, &e); if (e == v) return 0; double pt = !g_ascii_strncasecmp(e, "px", 2) ? x * 0.75 : !g_ascii_strncasecmp(e, "pt", 2) ? x : !g_ascii_strncasecmp(e, "em", 2) ? x * 9 : *e == '%' ? x * 0.09 : 0; if (pt < 7) return pt > 0 ? 7 : 0; return pt > 30 ? 30 : (int)(pt + 0.5); }
struct sattr { char fg[8]; int bold, ital, ul, strike, mono, size, rise; };
static void style_attrs(struct sattr *a, const char *style) {
	if (!style) return; char **ds = g_strsplit(style, ";", -1);
	for (int i = 0; ds[i]; i++) { char *c = strchr(ds[i], ':'); if (!c) continue; *c = 0; char *k = g_strstrip(ds[i]), *v = g_strstrip(c + 1); char col[8];
		if (!g_ascii_strcasecmp(k, "color")) { if (css_color(v, col)) snprintf(a->fg, sizeof a->fg, "%s", col); }
		else if (!g_ascii_strcasecmp(k, "font-weight")) a->bold = !g_ascii_strncasecmp(v, "bold", 4) || atoi(v) >= 600;
		else if (!g_ascii_strcasecmp(k, "font-style")) a->ital = !g_ascii_strncasecmp(v, "italic", 6);
		else if (!g_ascii_strcasecmp(k, "text-decoration")) { if (strstr(v, "underline")) a->ul = 1; else if (strstr(v, "none")) a->ul = 0; }
		else if (!g_ascii_strcasecmp(k, "font-size")) { int pt = css_pt(v); if (pt) a->size = pt * 1024; } }
	g_strfreev(ds);
}
static char *sattr_open(const struct sattr *a) {
	GString *g = g_string_new("<span"); if (a->fg[0]) g_string_append_printf(g, " foreground=\"%s\"", a->fg); if (a->bold) g_string_append(g, " weight=\"bold\""); if (a->ital) g_string_append(g, " style=\"italic\""); if (a->ul) g_string_append(g, " underline=\"single\"");
	if (a->strike) g_string_append(g, " strikethrough=\"true\""); if (a->mono) g_string_append(g, " font_family=\"monospace\""); if (a->size) g_string_append_printf(g, " size=\"%d\"", a->size); if (a->rise) g_string_append_printf(g, " rise=\"%d\"", a->rise);
	if (g->len == 5) { g_string_free(g, TRUE); return NULL; } g_string_append_c(g, '>'); return g_string_free(g, FALSE);
}
static void mk_push(struct mk *m, const char *name, const char *open, const char *close, bool islink) {
	if (open && *open) g_string_append(m->g, open);
	if (m->nst < 64) { snprintf(m->st[m->nst].name, sizeof m->st[0].name, "%s", name); m->st[m->nst].close = close ? close : ""; m->st[m->nst].islink = islink; m->nst++; }
	else if (close && *close) { /* stack full: close right away to keep the markup balanced */ g_string_append(m->g, close); }
}
static void mk_pop_to(struct mk *m, int i) {
	while (m->nst > i) { m->nst--; g_string_append(m->g, m->st[m->nst].close);
		if (m->st[m->nst].islink && m->plen > m->lstart && m->nlk < m->max) { m->lk[m->nlk].a = m->lstart; m->lk[m->nlk].b = m->plen; snprintf(m->lk[m->nlk].url, sizeof m->lk[0].url, "%s", m->lurl); m->nlk++; } }
}
static const char *ent_rep(const char *p, const char **rep);
static char *html_markup(const char *h, struct mk *m) {
	const char *p = h;
	while (*p) {
		if (*p == '<') {
			if (!strncmp(p, "<!--", 4)) { const char *e = strstr(p, "-->"); p = e ? e + 3 : p + strlen(p); continue; }
			char *e = tag_end(p); if (!e) break; bool closing = p[1] == '/'; const char *q = p + 1 + closing; char name[16] = ""; int k = 0; while (isalnum((unsigned char)*q) && k < 15) name[k++] = (char)tolower((unsigned char)*q++); name[k] = 0;
			char *attrs = g_strndup(q, e - q);
			if (!closing && (!strcmp(name, "style") || !strcmp(name, "script") || !strcmp(name, "head") || !strcmp(name, "title"))) { char cl[24]; snprintf(cl, sizeof cl, "</%s", name); const char *c = strcasestr(e, cl); if (c) { const char *ce = strchr(c, '>'); p = ce ? ce + 1 : c + strlen(c); } else p = e + 1; g_free(attrs); continue; }
			if (!closing && strcmp(name, "br") && strcmp(name, "img") && strcmp(name, "hr") && strcmp(name, "meta") && strcmp(name, "link") && strcmp(name, "input") && e[-1] != '/') { char *st = tag_attr(attrs, "style");
				if (st) { GString *ns = g_string_new(NULL); for (const char *c = st; *c; c++) if (!isspace((unsigned char)*c)) g_string_append_c(ns, (char)tolower((unsigned char)*c)); bool hide = strstr(ns->str, "display:none") || strstr(ns->str, "visibility:hidden") || strstr(ns->str, "mso-hide:all") || strstr(ns->str, "max-height:0"); g_string_free(ns, TRUE); g_free(st);
					if (hide) { p = skip_elem(e + 1, name); g_free(attrs); continue; } } }
			bool blk1 = !strcmp(name, "div") || !strcmp(name, "tr") || !strcmp(name, "table") || !strcmp(name, "blockquote") || !strcmp(name, "ul") || !strcmp(name, "ol") || !strcmp(name, "li") || !strcmp(name, "section") || !strcmp(name, "header") || !strcmp(name, "footer") || !strcmp(name, "center");
			bool blk2 = !strcmp(name, "p") || (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2]);
			if (closing) {
				int idx = -1; for (int i = m->nst - 1; i >= 0; i--) if (!strcmp(m->st[i].name, name)) { idx = i; break; }
				if (idx >= 0) mk_pop_to(m, idx); if (!strcmp(name, "ul") || !strcmp(name, "ol")) { if (m->ldepth > 0) m->ldepth--; }
				if (blk2) mk_nl(m, 2); else if (blk1) mk_nl(m, 1);
			} else if (!strcmp(name, "br")) { if (m->nl < 3) { g_string_append_c(m->g, '\n'); m->plen++; m->nl++; m->sp = false; } }
			else if (!strcmp(name, "hr")) { mk_nl(m, 1); g_string_append(m->g, "<span foreground=\"#999999\">"); mk_raw(m, "\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80", 60); g_string_append(m->g, "</span>"); mk_nl(m, 1); }
			else if (!strcmp(name, "img")) { char *src = tag_attr(attrs, "src"), *alt = tag_attr(attrs, "alt"); bool cid = src && !g_ascii_strncasecmp(src, "cid:", 4), web = src && (!g_ascii_strncasecmp(src, "http://", 7) || !g_ascii_strncasecmp(src, "https://", 8));
				bool show = (cid || (web && m->allow_img)) && m->nim < m->maxim;
				if (show) { if (m->sp && m->plen && m->nl == 0) { g_string_append_c(m->g, ' '); m->plen++; m->sp = false; } char *wd = tag_attr(attrs, "width"), *ht = tag_attr(attrs, "height"); struct mm_img *im = &m->im[m->nim++]; memset(im, 0, sizeof *im); im->at = m->plen; snprintf(im->url, sizeof im->url, "%s", cid ? src + 4 : src); im->cid = cid; im->w = wd ? atoi(wd) : 0; im->h = ht ? atoi(ht) : 0; g_free(wd); g_free(ht);
					{ char *dec = g_strdup(im->url); char *a = dec; for (char *c = im->url; *c; c++) { if (*c == '&' && !strncmp(c, "&amp;", 5)) { *a++ = '&'; c += 4; } else *a++ = *c; } *a = 0; snprintf(im->url, sizeof im->url, "%s", dec); g_free(dec); }
					mk_raw(m, "\xEF\xBF\xBC", 3); }
				else { if (web && !m->allow_img) m->blocked++;
					if (alt && *g_strstrip(alt)) { g_string_append(m->g, "<span foreground=\"#808080\">"); mk_raw(m, "[", 1); for (const char *c = alt; *c;) { const char *n2 = g_utf8_next_char(c); mk_ch(m, c, n2 - c); c = n2; } mk_raw(m, "]", 1); g_string_append(m->g, "</span>"); } }
				g_free(src); g_free(alt); }
			else if (!strcmp(name, "meta") || !strcmp(name, "link") || !strcmp(name, "input") || !strcmp(name, "col") || !strcmp(name, "wbr")) { }
			else {
				if (blk2) mk_nl(m, 2); else if (blk1) mk_nl(m, 1); else if (m->sp && m->plen && m->nl == 0) { g_string_append_c(m->g, ' '); m->plen++; m->sp = false; }       /* the space before an inline tag stays outside it */
				struct sattr a; memset(&a, 0, sizeof a); const char *close = ""; bool islink = false;
				if (!strcmp(name, "b") || !strcmp(name, "strong")) a.bold = 1;
				else if (!strcmp(name, "i") || !strcmp(name, "em") || !strcmp(name, "cite") || !strcmp(name, "address")) a.ital = 1;
				else if (!strcmp(name, "u") || !strcmp(name, "ins")) a.ul = 1;
				else if (!strcmp(name, "s") || !strcmp(name, "strike") || !strcmp(name, "del")) a.strike = 1;
				else if (!strcmp(name, "tt") || !strcmp(name, "code") || !strcmp(name, "pre") || !strcmp(name, "kbd")) a.mono = 1;
				else if (!strcmp(name, "sup")) { a.rise = 4000; a.size = 7 * 1024; } else if (!strcmp(name, "sub")) { a.rise = -3000; a.size = 7 * 1024; }
				else if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2]) { static const int HP[7] = { 0, 18, 15, 13, 11, 10, 9 }; a.bold = 1; a.size = HP[name[1] - '0'] * 1024; }
				else if (!strcmp(name, "th")) a.bold = 1;
				else if (!strcmp(name, "font")) { char *c = tag_attr(attrs, "color"), col[8]; if (c && css_color(c, col)) snprintf(a.fg, sizeof a.fg, "%s", col); g_free(c); char *sz = tag_attr(attrs, "size"); if (sz) { static const int FP[8] = { 9, 7, 8, 9, 11, 13, 16, 22 }; int v = atoi(sz); if (v >= 1 && v <= 7 && sz[0] != '+' && sz[0] != '-') a.size = FP[v] * 1024; } g_free(sz); }
				else if (!strcmp(name, "a")) { char *href = tag_attr(attrs, "href"); if (href && (!g_ascii_strncasecmp(href, "http://", 7) || !g_ascii_strncasecmp(href, "https://", 8) || !g_ascii_strncasecmp(href, "mailto:", 7))) {
					GString *d = g_string_new(NULL); for (const char *c = href; *c; c++) { if (*c == '&' && !strncmp(c, "&amp;", 5)) { g_string_append_c(d, '&'); c += 4; } else g_string_append_c(d, *c); }
					snprintf(m->lurl, sizeof m->lurl, "%s", d->str); g_string_free(d, TRUE); m->lstart = m->plen; islink = true; } g_free(href); }
				else if (!strcmp(name, "ul") || !strcmp(name, "ol")) { if (m->ldepth < 7) { m->ordered[m->ldepth] = name[0] == 'o'; m->lcount[m->ldepth] = 0; m->ldepth++; } }
				{ char *style = tag_attr(attrs, "style"); style_attrs(&a, style); g_free(style); }
				if (islink) { snprintf(a.fg, sizeof a.fg, "#0000ee"); a.ul = 1; }
				{ char *op = sattr_open(&a); if (op) { mk_push(m, name, op, "</span>", islink); g_free(op); } else mk_push(m, name, NULL, close, islink); }
				if (!strcmp(name, "li")) { mk_nl(m, 1); int d = m->ldepth > 0 ? m->ldepth - 1 : 0; for (int i = 0; i < d * 2; i++) mk_raw(m, " ", 1); if (m->ldepth > 0 && m->ordered[d]) { char nb[16]; snprintf(nb, sizeof nb, "%d. ", ++m->lcount[d]); mk_raw(m, nb, strlen(nb)); } else mk_raw(m, "\xE2\x80\xA2 ", 4); }
				if (!strcmp(name, "td") || !strcmp(name, "th")) { if (m->plen && m->nl == 0) m->sp = true; }
			}
			g_free(attrs); p = e + 1; continue;
		}
		if (*p == '&') { const char *rep; const char *n = NULL;
			if (p[1] == '#') { long v = p[2] == 'x' || p[2] == 'X' ? strtol(p + 3, (char **)&n, 16) : strtol(p + 2, (char **)&n, 10); if (n && *n == ';' && v > 0) { char u[8]; int l = g_unichar_to_utf8((gunichar)v, u); mk_ch(m, u, (size_t)l); p = n + 1; continue; } }
			else if ((n = ent_rep(p + 1, &rep))) { for (const char *c = rep; *c;) { const char *n2 = g_utf8_next_char(c); mk_ch(m, c, n2 - c); c = n2; } p = n; continue; } }
		const char *n2 = (unsigned char)*p < 0x80 ? p + 1 : g_utf8_next_char(p); mk_ch(m, p, (size_t)(n2 - p)); p = n2;
	}
	mk_pop_to(m, 0); m->html_plen = m->plen; return NULL;
}

static char *html_text(const char *h) {
	GString *g = g_string_new(NULL); const char *p = h;
	while (*p) {
		if (*p == '<') {
			if (!strncmp(p, "<!--", 4)) { const char *e = strstr(p, "-->"); p = e ? e + 3 : p + strlen(p); continue; }
			const char *e = strchr(p, '>'); if (!e) break; char name[16] = ""; const char *q = p + 1; if (*q == '/') q++; int k = 0; while (isalnum((unsigned char)*q) && k < 15) name[k++] = (char)tolower((unsigned char)*q++); name[k] = 0;
			if (!strcmp(name, "style") || !strcmp(name, "script") || !strcmp(name, "head")) { char close[24]; snprintf(close, sizeof close, "</%s", name); const char *c = p[1] == '/' ? e : strcasestr(e, close); if (c) { const char *ce = strchr(c, '>'); p = ce ? ce + 1 : e + 1; continue; } }
			if (!strcmp(name, "br") || !strcmp(name, "p") || !strcmp(name, "div") || !strcmp(name, "tr") || !strcmp(name, "li") || !strcmp(name, "h1") || !strcmp(name, "h2") || !strcmp(name, "h3") || !strcmp(name, "table") || !strcmp(name, "blockquote")) g_string_append_c(g, '\n');
			if (!strcmp(name, "li") && p[1] != '/') g_string_append(g, " \xE2\x80\xA2 ");
			p = e + 1; continue;
		}
		if (*p == '&') { const char *rep; const char *n = NULL;
			if (p[1] == '#') { long v = p[2] == 'x' || p[2] == 'X' ? strtol(p + 3, (char **)&n, 16) : strtol(p + 2, (char **)&n, 10); if (n && *n == ';' && v > 0) { g_string_append_unichar(g, (gunichar)v); p = n + 1; continue; } }
			else if ((n = ent(p + 1, &rep))) { g_string_append(g, rep); p = n; continue; } }
		if (*p == '\r') { p++; continue; }
		g_string_append_c(g, *p++);
	}
	/* collapse runs of spaces and blank lines */
	GString *o = g_string_new(NULL); int nl = 0, sp = 0;
	for (const char *c = g->str; *c; c++) {
		if (*c == '\n') { sp = 0; if (nl < 2) g_string_append_c(o, '\n'); nl++; }
		else if (*c == ' ' || *c == '\t' || ((unsigned char)c[0] == 0xC2 && (unsigned char)c[1] == 0xA0 && c++)) { if (!sp && nl == 0) g_string_append_c(o, ' '); else if (!sp && o->len && o->str[o->len - 1] != '\n') g_string_append_c(o, ' '); sp = 1; }
		else { g_string_append_c(o, *c); nl = 0; sp = 0; }
	}
	g_string_free(g, TRUE); return g_strstrip(g_string_free(o, FALSE));
}

static char *shorten_links(const char *t);
/* ---- parts ---- */
static char *part_text(const char *raw, size_t n, int want_html, int depth) {
	const char *he = memmem(raw, n, "\r\n\r\n", 4); size_t hn = he ? (size_t)(he - raw) : n; const char *body = he ? he + 4 : raw + n; size_t bn = n - (body - raw);
	if (!he) { he = memmem(raw, n, "\n\n", 2); if (he) { hn = he - raw; body = he + 2; bn = n - (body - raw); } }
	char *ct = raw_header(raw, hn, "Content-Type"), *cte = raw_header(raw, hn, "Content-Transfer-Encoding"); char *res = NULL;
	if (ct && !g_ascii_strncasecmp(ct, "multipart/", 10) && depth < 6) {
		char *bd = param(ct, "boundary");
		if (bd) {
			char *delim = g_strdup_printf("--%s", bd); size_t dl = strlen(delim); const char *p = memmem(body, bn, delim, dl); char *plain = NULL, *html = NULL; size_t hp = 0; int hl0 = rich ? rich->nlk : 0;
			while (p) {
				p += dl; if (p[0] == '-' && p[1] == '-') break; while (p < body + bn && *p != '\n') p++; if (p < body + bn) p++;
				const char *nx = memmem(p, body + bn - p, delim, dl); size_t pn = nx ? (size_t)(nx - p) : (size_t)(body + bn - p);
				char *sub = raw_header(p, pn, "Content-Type"); int isalt = sub && !g_ascii_strncasecmp(sub, "multipart/", 10), ishtml = sub && !g_ascii_strncasecmp(sub, "text/html", 9), isplain = !sub || !g_ascii_strncasecmp(sub, "text/plain", 10);
				char *dis = raw_header(p, pn, "Content-Disposition"); int att = dis && !g_ascii_strncasecmp(dis, "attachment", 10);
				if (!att && (isalt || ishtml || isplain) && !(rich && ishtml && html)) { size_t pl0 = rich ? rich->html_plen : 0; char *t = part_text(p, pn, ishtml, depth + 1); if (t) { if (ishtml) { if (!html) { html = t; if (rich) hp = rich->html_plen; } else g_free(t); } else { if (!plain) plain = t; else g_free(t); } } (void)pl0; }
				g_free(sub); g_free(dis); p = nx;
			}
			g_free(delim); g_free(bd);
			if (rich) { bool use_html = html && hp > 0; if (!use_html) { rich->nlk = hl0; } res = use_html ? html : plain ? plain : html; if (res == html) g_free(plain); else g_free(html); }
			else { res = plain && *plain ? plain : html; if (res == plain) g_free(html); else g_free(plain); }
		}
	} else {
		int is_html = ct && !g_ascii_strncasecmp(ct, "text/html", 9), is_text = !ct || !g_ascii_strncasecmp(ct, "text/", 5);
		if (is_text) {
			gsize dn = bn; char *dec;
			if (cte && !g_ascii_strncasecmp(cte, "base64", 6)) { char *t = g_strndup(body, bn); dec = (char *)g_base64_decode(t, &dn); g_free(t); }
			else if (cte && !g_ascii_strncasecmp(cte, "quoted-printable", 16)) dec = qp_decode(body, bn, 0, &dn);
			else dec = g_strndup(body, bn);
			char *cs = ct ? param(ct, "charset") : NULL; char *u = to_utf8(dec, dn, cs); g_free(cs); g_free(dec);
			if (rich) { if (is_html) { rich->g = g_string_new(NULL); rich->plen = 0; rich->nl = 0; rich->sp = false; rich->nst = 0; html_markup(u, rich); g_free(u); u = g_string_free(rich->g, FALSE); rich->g = NULL; }
				else { for (char *c = u; *c; c++) if (*c == '\r') *c = ' '; char *sh = shorten_links(u); g_free(u); u = g_markup_escape_text(sh, -1); g_free(sh); rich->html_plen = 0; } (void)want_html; }
			else if (is_html) { char *t = html_text(u); g_free(u); u = t; (void)want_html; }
			res = u;
		}
	}
	g_free(ct); g_free(cte); return res;
}

/* tracking links of 300 characters make a mail unreadable: keep the start of any very long link */
static char *shorten_links(const char *t) {
	GString *o = g_string_new(NULL); const char *p = t;
	while (*p) {
		if (!strncmp(p, "http://", 7) || !strncmp(p, "https://", 8)) { const char *e = p; while (*e && !isspace((unsigned char)*e) && *e != ')' && *e != '>') e++; size_t l = e - p;
			if (l > 72) { char *c = g_utf8_make_valid(p, 48); g_string_append(o, c); g_string_append(o, "\xE2\x80\xA6"); g_free(c); } else g_string_append_len(o, p, l); p = e; continue; }
		g_string_append_c(o, *p++);
	}
	return g_string_free(o, FALSE);
}
char *mm_body_markup(const char *raw, size_t n, struct mm_link *links, int max, int *nlinks, struct mm_img *imgs, int maximg, int *nimgs, int *blocked, int allow_images) {
	struct mk m; memset(&m, 0, sizeof m); m.lk = links; m.max = max; m.im = imgs; m.maxim = maximg; m.allow_img = allow_images; rich = &m; char *t = part_text(raw, n, 0, 0); rich = NULL; *nlinks = m.nlk; *nimgs = m.nim; *blocked = m.blocked;
	if (t && !*g_strstrip(t)) { g_free(t); t = NULL; }
	if (t && m.html_plen == 0 && m.nlk == 0) { /* plain text only: the caller keeps using mm_body_text */ g_free(t); return NULL; }
	return t;
}
char *mm_body_text(const char *raw, size_t n) {
	char *t = part_text(raw, n, 0, 0);
	if (!t) return g_strdup("(This message has no text that can be shown here.)");
	for (char *c = t; *c; c++) if (*c == '\r') *c = ' ';
	char *s = shorten_links(t); g_free(t); return s;
}

int mm_has_attachment(const char *raw, size_t n) { return memmem(raw, n, "Content-Disposition: attachment", 31) != NULL || memmem(raw, n, "Content-Disposition: ATTACHMENT", 31) != NULL; }

/* ---- attachments ---- */
static char *decode_bytes(const char *cte, const char *body, size_t bn, gsize *len) {
	if (cte && !g_ascii_strncasecmp(cte, "base64", 6)) { char *t = g_strndup(body, bn); guchar *d = g_base64_decode(t, len); g_free(t); return (char *)d; }
	if (cte && !g_ascii_strncasecmp(cte, "quoted-printable", 16)) return qp_decode(body, bn, 0, len);
	*len = bn; return g_strndup(body, bn);
}
static char *filename_of(const char *dispo, const char *ct) {            /* filename="x", filename*=UTF-8''%C3%A8 (RFC 2231) or name="x" in the Content-Type */
	const char *srcs[2] = { dispo, ct };
	for (int k = 0; k < 2; k++) {
		if (!srcs[k]) continue;
		const char *p = strcasestr(srcs[k], "filename*="); if (p) { p += 10; const char *q = strchr(p, '\''); if (q) q = strchr(q + 1, '\''); if (q) { q++; const char *e = q; while (*e && *e != ';' && *e != ' ') e++; char *raw = g_strndup(q, e - q); char *u = g_uri_unescape_string(raw, NULL); g_free(raw); if (u) return u; } }
		char *v = param(srcs[k], "filename"); if (!v) v = param(srcs[k], "name"); if (v) { char *d = mm_decode_words(v); g_free(v); return d; }
	}
	return NULL;
}
struct walkctx { struct mm_att *out; int max, count, want; char *data; size_t dlen; };
static void walk(const char *raw, size_t n, int depth, struct walkctx *w) {
	const char *he = memmem(raw, n, "\r\n\r\n", 4); size_t hn = he ? (size_t)(he - raw) : n; const char *body = he ? he + 4 : raw + n; size_t bn = n - (body - raw);
	char *ct = raw_header(raw, hn, "Content-Type"), *cte = raw_header(raw, hn, "Content-Transfer-Encoding"), *dis = raw_header(raw, hn, "Content-Disposition");
	if (ct && !g_ascii_strncasecmp(ct, "multipart/", 10) && depth < 6) {
		char *bd = param(ct, "boundary");
		if (bd) { char *delim = g_strdup_printf("--%s", bd); size_t dl = strlen(delim); const char *p = memmem(body, bn, delim, dl);
			while (p) { p += dl; if (p[0] == '-' && p[1] == '-') break; while (p < body + bn && *p != '\n') p++; if (p < body + bn) p++; const char *nx = memmem(p, body + bn - p, delim, dl); size_t pn = nx ? (size_t)(nx - p) : (size_t)(body + bn - p); walk(p, pn, depth + 1, w); p = nx; }
			g_free(delim); g_free(bd); }
	} else {
		char *name = filename_of(dis, ct);
		if (name || (dis && !g_ascii_strncasecmp(dis, "attachment", 10))) {
			gsize len = 0; char *dec = NULL; bool need = w->count == w->want; if (need || w->out) dec = decode_bytes(cte, body, bn, &len);
			if (w->out && w->count < w->max) { struct mm_att *a = &w->out[w->count]; snprintf(a->name, sizeof a->name, "%s", name ? name : "attachment"); char *m = ct ? g_strdup(ct) : g_strdup("application/octet-stream"); char *sc = strchr(m, ';'); if (sc) *sc = 0; snprintf(a->mime, sizeof a->mime, "%s", g_strstrip(m)); g_free(m); a->size = len; }
			if (need) { w->data = dec; w->dlen = len; dec = NULL; }
			g_free(dec); w->count++;
		}
		g_free(name);
	}
	g_free(ct); g_free(cte); g_free(dis);
}
static bool cid_walk(const char *raw, size_t n, int depth, const char *cid, char **data, size_t *len) {
	const char *he = memmem(raw, n, "\r\n\r\n", 4); size_t hn = he ? (size_t)(he - raw) : n; const char *body = he ? he + 4 : raw + n; size_t bn = n - (body - raw);
	char *ct = raw_header(raw, hn, "Content-Type"), *cte = raw_header(raw, hn, "Content-Transfer-Encoding"), *id = raw_header(raw, hn, "Content-ID"); bool found = false;
	if (ct && !g_ascii_strncasecmp(ct, "multipart/", 10) && depth < 6) { char *bd = param(ct, "boundary");
		if (bd) { char *delim = g_strdup_printf("--%s", bd); size_t dl = strlen(delim); const char *p = memmem(body, bn, delim, dl);
			while (p && !found) { p += dl; if (p[0] == '-' && p[1] == '-') break; while (p < body + bn && *p != '\n') p++; if (p < body + bn) p++; const char *nx = memmem(p, body + bn - p, delim, dl); size_t pn = nx ? (size_t)(nx - p) : (size_t)(body + bn - p); found = cid_walk(p, pn, depth + 1, cid, data, len); p = nx; }
			g_free(delim); g_free(bd); } }
	else if (id) { char *t = g_strstrip(g_strdup(id)); size_t l = strlen(t); if (l && t[0] == '<' && t[l - 1] == '>') { t[l - 1] = 0; memmove(t, t + 1, l - 1); } if (!strcmp(t, cid)) { gsize dl = 0; *data = decode_bytes(cte, body, bn, &dl); *len = dl; found = *data != NULL; } g_free(t); }
	g_free(ct); g_free(cte); g_free(id); return found;
}
char *mm_cid_data(const char *raw, size_t n, const char *cid, size_t *len) { char *d = NULL; size_t l = 0; if (!cid_walk(raw, n, 0, cid, &d, &l)) return NULL; if (len) *len = l; return d; }
int mm_attachments(const char *raw, size_t n, struct mm_att *out, int max) { struct walkctx w = { out, max, 0, -1, NULL, 0 }; walk(raw, n, 0, &w); return w.count < max ? w.count : max; }
char *mm_attachment_data(const char *raw, size_t n, int index, size_t *len) { struct walkctx w = { NULL, 0, 0, index, NULL, 0 }; walk(raw, n, 0, &w); if (len) *len = w.dlen; return w.data; }
