/* wayhorn-eventvwr: Event Viewer (eventvwr.msc), as Vista's MMC 3.0 snap-in shows it: the console tree (Custom Views,
 * Windows Logs, Applications and Services Logs, Saved Logs), the Overview and Summary page, a log's events (Level or
 * Keywords, Date and Time, Source, Process ID, Task Category) with the preview pane (General, Details), the Actions
 * pane, Event Properties, Filter Current Log, Find, the log's Properties, Save Events As. Measured on the real one in
 * the VM.
 *
 * The events are this computer's logs: journald (journalctl -o json) where it runs, otherwise the syslog files in
 * /var/log (sysklogd, rsyslog, syslog-ng, metalog, busybox), and the package managers' logs (Portage, pacman, dpkg,
 * dnf) as the Setup log. Application, Security, System, Kernel: journald's user processes, auth facility, the rest, the
 * kernel; on syslog the files messages, auth.log / secure, syslog / messages, kern.log. Syslog files carry no level:
 * it is read from the message's words (error, failed, warning...), and a Security line is an Audit Failure when it
 * says so (failed, invalid, denied...). Every other text log in /var/log is under Applications and Services Logs.
 * As Vista asks to elevate before Event Viewer opens, the UAC comes first: a helper started through pkexec reads the
 * logs only root may read; without it Event Viewer shows what this user may read.
 *
 *   wayhorn-eventvwr                 wayhorn-eventvwr --helper   (as root, from pkexec: requests on stdin)
 * Tests: WAYHORN_EVENTVWR_NOPKEXEC=1 runs the helper without pkexec; WAYHORN_EVENTVWR_ROOT=<dir> reads <dir>/var/log
 * instead of /var/log and no journal; WAYHORN_EVENTVWR_JOURNAL=1 reads the journal (journalctl in PATH) all the same. */
#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlloop.h"
#include "keyrep.h"
#include <xkbcommon/xkbcommon.h>

#include "ui.h"
#include "xdg-shell-client-protocol.h"
#include "darken.h"
#include "darken_pale_on.h"                /* the dark mode (Personalization): pale colours dark, dark text light */

static double now_ms_d(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }

/* ---------- the events ---------- */
enum { LV_NONE, LV_CRIT, LV_ERR, LV_WARN, LV_INFO, LV_VERB };
enum { KW_NONE, KW_SUCCESS, KW_FAILURE };
struct ev {
	int64_t t;                              /* microseconds since the epoch, 0 unknown */
	unsigned char lvl, kw; short log;
	int pid, uid;
	const char *src, *msg, *unit, *host, *raw; int rawlen;   /* raw: the whole line (syslog) or the JSON object (journald) */
	const char *file; int line;
};
enum { LK_SYSLOG, LK_JOURNAL, LK_SETUP, LK_TEXT };
struct log {
	char name[96], full[160], path[600];    /* the tree's name, Full Name, the file (the first of them) */
	int kind; bool security, saved;
	struct ev *e; int n, cap;
	long long size, rotsize; int nrot; time_t mt, ct, at;
};
#define MAXLOGS 64
struct gen {                                /* one load of everything: logs, the buffers they point into, the arena */
	struct log logs[MAXLOGS]; int nlogs;
	char **bufs; int nbufs, capbufs;
	char **chunks; int nchunks, capchunks; size_t chunk_used;
	bool journald;
};
static struct gen *G_cur;                   /* what is shown */
static char hostname[128];
static const char *var_log = "/var/log";
static char saved_paths[8][600]; static int n_saved;

static char *arena(struct gen *g, size_t n) {
	n = (n + 7) & ~(size_t)7;
	if (!g->nchunks || g->chunk_used + n > (1u << 20)) {
		size_t sz = n > (1u << 20) ? n : (1u << 20);
		if (g->nchunks == g->capchunks) { g->capchunks = g->capchunks ? g->capchunks * 2 : 16; g->chunks = realloc(g->chunks, g->capchunks * sizeof *g->chunks); }
		g->chunks[g->nchunks++] = malloc(sz); g->chunk_used = 0;
		if (n > (1u << 20)) { g->chunk_used = 1u << 20; return g->chunks[g->nchunks - 1]; }
	}
	char *p = g->chunks[g->nchunks - 1] + g->chunk_used; g->chunk_used += n; return p;
}
static const char *adup(struct gen *g, const char *s, size_t n) { char *p = arena(g, n + 1); memcpy(p, s, n); p[n] = 0; return p; }
static void gen_keep(struct gen *g, char *buf) {
	if (g->nbufs == g->capbufs) { g->capbufs = g->capbufs ? g->capbufs * 2 : 16; g->bufs = realloc(g->bufs, g->capbufs * sizeof *g->bufs); }
	g->bufs[g->nbufs++] = buf;
}
static void gen_free(struct gen *g) {
	if (!g) return;
	for (int i = 0; i < g->nlogs; i++) free(g->logs[i].e);
	for (int i = 0; i < g->nbufs; i++) free(g->bufs[i]);
	for (int i = 0; i < g->nchunks; i++) free(g->chunks[i]);
	free(g->bufs); free(g->chunks); free(g);
}
static struct ev *ev_add(struct log *l) {
	if (l->n == l->cap) { l->cap = l->cap ? l->cap * 2 : 1024; l->e = realloc(l->e, l->cap * sizeof *l->e); }
	struct ev *e = &l->e[l->n++]; memset(e, 0, sizeof *e); return e;
}
static struct log *log_new(struct gen *g, const char *name, const char *full, int kind) {
	if (g->nlogs >= MAXLOGS) return NULL;
	struct log *l = &g->logs[g->nlogs++]; memset(l, 0, sizeof *l);
	snprintf(l->name, sizeof l->name, "%s", name); snprintf(l->full, sizeof l->full, "%s", full); l->kind = kind; return l;
}

/* ---------- reading: directly, or through the root helper ---------- */
static pid_t hp_pid; static FILE *hp_in, *hp_out; static bool have_helper;
static pthread_mutex_t hp_lock = PTHREAD_MUTEX_INITIALIZER;
static char *slurp_fd(int fd, size_t *len) {
	size_t cap = 1 << 16, n = 0; char *b = malloc(cap + 1);
	for (;;) { if (n == cap) { cap *= 2; b = realloc(b, cap + 1); } ssize_t k = read(fd, b + n, cap - n); if (k < 0 && errno == EINTR) continue; if (k <= 0) break; n += k; }
	b[n] = 0; *len = n; return b;
}
static char *run_read(char *const av[], size_t *len) {   /* a command's stdout */
	int p[2]; if (pipe(p)) return NULL;
	pid_t c = fork();
	if (c == 0) { dup2(p[1], 1); close(p[0]); close(p[1]); int nf = open("/dev/null", O_RDWR); if (nf >= 0) { dup2(nf, 0); dup2(nf, 2); } execvp(av[0], av); _exit(127); }
	close(p[1]); if (c < 0) { close(p[0]); return NULL; }
	char *b = slurp_fd(p[0], len); close(p[0]); int st; waitpid(c, &st, 0);
	if (!*len) { free(b); return NULL; }
	return b;
}
static bool ends_with(const char *s, const char *x) { size_t a = strlen(s), b = strlen(x); return a >= b && !strcmp(s + a - b, x); }
static char *read_local(const char *path, size_t *len) {
	if (ends_with(path, ".gz") || ends_with(path, ".xz") || ends_with(path, ".bz2") || ends_with(path, ".zst")) {
		const char *z = ends_with(path, ".gz") ? "gzip" : ends_with(path, ".xz") ? "xz" : ends_with(path, ".bz2") ? "bzip2" : "zstd";
		char *av[] = { (char *)z, "-dc", (char *)path, NULL }; return run_read(av, len);
	}
	int fd = open(path, O_RDONLY | O_CLOEXEC); if (fd < 0) return NULL;
	char *b = slurp_fd(fd, len); close(fd); return b;
}
static char *read_journal_local(size_t *len) {
	char *av[] = { "journalctl", "-o", "json", "--no-pager", "-q", "-n", "100000", NULL }; return run_read(av, len);
}
static bool path_ok(const char *p) {                    /* what the helper reads: regular files under /var/log */
	char r[PATH_MAX]; if (!realpath(p, r)) return false;
	struct stat st; if (stat(r, &st) || !S_ISREG(st.st_mode)) return false;
	size_t n = strlen(var_log); return !strncmp(r, var_log, n) && r[n] == '/';
}
static int helper_main(void) {
	setvbuf(stdout, NULL, _IOFBF, 1 << 16);
	if (getenv("WAYHORN_EVENTVWR_ROOT")) { static char vl[PATH_MAX]; snprintf(vl, sizeof vl, "%s/var/log", getenv("WAYHORN_EVENTVWR_ROOT")); char r[PATH_MAX]; if (realpath(vl, r)) { snprintf(vl, sizeof vl, "%s", r); var_log = vl; } }
	char line[PATH_MAX + 32];
	while (fgets(line, sizeof line, stdin)) {
		line[strcspn(line, "\n")] = 0; char *b = NULL; size_t n = 0;
		if (!strcmp(line, "hello")) { printf("ok 0\n"); fflush(stdout); continue; }
		if (!strncmp(line, "read ", 5) && path_ok(line + 5)) b = read_local(line + 5, &n);
		else if (!strcmp(line, "journal") && !getenv("WAYHORN_EVENTVWR_ROOT")) b = read_journal_local(&n);
		else if (!strncmp(line, "list ", 5) && path_ok(line + 5)) b = NULL;
		if (!b) { printf("err\n"); fflush(stdout); continue; }
		printf("ok %zu\n", n); fwrite(b, 1, n, stdout); fflush(stdout); free(b);
	}
	return 0;
}
static bool helper_start(void) {
	int a[2], b[2]; if (pipe(a) || pipe(b)) return false;
	char self[1024]; ssize_t k = readlink("/proc/self/exe", self, sizeof self - 1); if (k <= 0) return false; self[k] = 0;
	pid_t p = fork();
	if (p == 0) {
		dup2(a[0], 0); dup2(b[1], 1); close(a[0]); close(a[1]); close(b[0]); close(b[1]);
		if (getenv("WAYHORN_EVENTVWR_NOPKEXEC")) execl(self, self, "--helper", (char *)NULL);
		else execlp("pkexec", "pkexec", self, "--helper", (char *)NULL);
		_exit(127);
	}
	close(a[0]); close(b[1]); if (p < 0) return false;
	hp_pid = p; hp_in = fdopen(a[1], "w"); hp_out = fdopen(b[0], "r");
	char r[64]; fprintf(hp_in, "hello\n"); fflush(hp_in);
	return fgets(r, sizeof r, hp_out) && !strncmp(r, "ok", 2);
}
static char *helper_get(const char *req, size_t *len) {
	pthread_mutex_lock(&hp_lock);
	char r[64]; char *b = NULL; *len = 0;
	fprintf(hp_in, "%s\n", req); fflush(hp_in);
	if (fgets(r, sizeof r, hp_out) && !strncmp(r, "ok ", 3)) {
		size_t n = strtoull(r + 3, NULL, 10); b = malloc(n + 1); size_t got = n ? fread(b, 1, n, hp_out) : 0; b[got] = 0; *len = got;
		if (got != n) { free(b); b = NULL; have_helper = false; }
	}
	pthread_mutex_unlock(&hp_lock);
	return b;
}
static char *fetch_file(const char *path, size_t *len) {
	char *b = NULL; *len = 0;
	if (have_helper) { char req[PATH_MAX + 8]; snprintf(req, sizeof req, "read %s", path); b = helper_get(req, len); }
	if (!b) b = read_local(path, len);
	return b;
}
static char *fetch_journal(size_t *len) {
	char *b = NULL; *len = 0;
	if (have_helper) b = helper_get("journal", len);
	if (!b) b = read_journal_local(len);
	return b;
}

/* ---------- parsing ---------- */
static const char *mon_names = "JanFebMarAprMayJunJulAugSepOctNovDec";
static bool has_word(const char *s, int n, const char *w) {     /* case-insensitive, at a word's start */
	size_t wl = strlen(w);
	for (int i = 0; i + (int)wl <= n; i++) if ((i == 0 || !isalnum((unsigned char)s[i - 1])) && !strncasecmp(s + i, w, wl)) return true;
	return false;
}
/* the level a syslog line's words tell: one pass, a word compared only when its first letter may start one */
struct lword { const char *w; unsigned char len, lvl; };
static const struct lword lwords[] = {
	{ "kernel panic", 12, LV_CRIT }, { "panic:", 6, LV_CRIT }, { "emergency", 9, LV_CRIT }, { "critical", 8, LV_CRIT }, { "kernel bug", 10, LV_CRIT },
	{ "error", 5, LV_ERR }, { "err", 3, LV_ERR }, { "failed", 6, LV_ERR }, { "failure", 7, LV_ERR }, { "fatal", 5, LV_ERR }, { "segfault", 8, LV_ERR }, { "oops", 4, LV_ERR },
	{ "warning", 7, LV_WARN }, { "warn", 4, LV_WARN }, { "deprecated", 10, LV_WARN }, { "timed out", 9, LV_WARN }, { "timeout", 7, LV_WARN },
	{ "unable", 6, LV_WARN }, { "cannot", 6, LV_WARN }, { "could not", 9, LV_WARN }, { "denied", 6, LV_WARN },
};
static int guess_level(const char *m, int n) {
	int best = LV_INFO;
	for (int i = 0; i < n; i++) {
		if (i && isalnum((unsigned char)m[i - 1])) continue;
		char c = (char)tolower((unsigned char)m[i]);
		if (!strchr("pekfsowdtuc", c) || !c) continue;   /* the words' first letters */
		for (size_t k = 0; k < sizeof lwords / sizeof *lwords; k++) {
			const struct lword *w = &lwords[k];
			if (w->w[0] != c || w->lvl >= best || i + w->len > n || strncasecmp(m + i, w->w, w->len)) continue;
			if (i + w->len < n && isalpha((unsigned char)m[i + w->len]) && w->len <= 4) continue;   /* "err" is not "errata" */
			best = w->lvl; if (best == LV_CRIT) return best;
		}
	}
	return best;
}
static int guess_audit(const char *m, int n) {
	if (has_word(m, n, "failed") || has_word(m, n, "failure") || has_word(m, n, "invalid") || has_word(m, n, "denied") || has_word(m, n, "incorrect") || has_word(m, n, "error") || has_word(m, n, "not in sudoers") || has_word(m, n, "refused") || has_word(m, n, "bad password")) return KW_FAILURE;
	return KW_SUCCESS;
}
static int64_t mk_time(int y, int mo, int d, int h, int mi, int s, long us, bool utc, int off_min) {
	struct tm tm = { 0 }; tm.tm_year = y - 1900; tm.tm_mon = mo; tm.tm_mday = d; tm.tm_hour = h; tm.tm_min = mi; tm.tm_sec = s; tm.tm_isdst = -1;
	time_t t = utc ? timegm(&tm) - off_min * 60 : mktime(&tm);
	return (int64_t)t * 1000000 + us;
}
/* a syslog line's time: "Dec 24 10:11:41 host ..." (the year from the file) or "2026-12-24T10:11:41.123+01:00 host ...";
 * returns the length of the stamp, 0 none */
static int parse_stamp(const char *s, int n, int year, int64_t *t) {
	if (n >= 15 && s[3] == ' ' && s[6] == ' ' && s[9] == ':' && s[12] == ':') {
		char mn[4] = { s[0], s[1], s[2], 0 }; const char *m = strstr(mon_names, mn); if (!m) return 0;
		int d = atoi(s + 4), h = atoi(s + 7), mi = atoi(s + 10), sec = atoi(s + 13);
		*t = mk_time(year, (int)(m - mon_names) / 3, d, h, mi, sec, 0, false, 0); return 15;
	}
	if (n >= 19 && isdigit((unsigned char)s[0]) && s[4] == '-' && s[7] == '-' && (s[10] == 'T' || s[10] == ' ') && s[13] == ':' && s[16] == ':') {
		int y = atoi(s), mo = atoi(s + 5), d = atoi(s + 8), h = atoi(s + 11), mi = atoi(s + 14), sec = atoi(s + 17), k = 19; long us = 0;
		if (k < n && (s[k] == '.' || s[k] == ',')) { k++; int digits = 0; while (k < n && isdigit((unsigned char)s[k])) { if (digits < 6) { us = us * 10 + (s[k] - '0'); digits++; } k++; } while (digits++ < 6) us *= 10; }
		bool utc = false; int off = 0;
		if (k < n && s[k] == 'Z') { utc = true; k++; }
		else if (k + 4 < n && (s[k] == '+' || s[k] == '-') && isdigit((unsigned char)s[k + 1])) {
			int hh = (s[k + 1] - '0') * 10 + (s[k + 2] - '0'), j = k + 3; if (s[j] == ':') j++;
			int mm = (s[j] - '0') * 10 + (s[j + 1] - '0'); off = (hh * 60 + mm) * (s[k] == '-' ? -1 : 1); utc = true; k = j + 2;
		}
		*t = mk_time(y, mo - 1, d, h, mi, sec, us, utc, off); return k;
	}
	return 0;
}
/* lines of a buffer, newest first is not assumed: the events are sorted later */
static void parse_syslog(struct gen *g, struct log *l, char *buf, size_t len, int year, const char *file, bool security) {
	int lineno = 0;
	for (char *p = buf, *end = buf + len; p < end; ) {
		char *nl = memchr(p, '\n', end - p); if (!nl) nl = end; *nl = 0; int n = (int)(nl - p); lineno++;
		if (n > 0) {
			struct ev *e = ev_add(l); e->raw = p; e->rawlen = n; e->file = file; e->line = lineno; e->log = (short)(l - g->logs);
			int k = parse_stamp(p, n, year, &e->t);
			const char *q = p + k; while (*q == ' ') q++;
			if (k) {                                             /* host, then ident[pid]: */
				const char *h = q; while (*q && *q != ' ') q++; e->host = adup(g, h, q - h); while (*q == ' ') q++;
				const char *id = q; while (*q && *q != ':' && *q != '[' && *q != ' ') q++;
				if (*q == '[') { e->src = adup(g, id, q - id); e->pid = atoi(q + 1); while (*q && *q != ':') q++; }
				else if (*q == ':') e->src = adup(g, id, q - id);
				else { q = id; e->src = ""; }
				if (*q == ':') q++; while (*q == ' ') q++;
			} else e->src = "";
			e->msg = q; int mn = (int)(nl - q);
			e->lvl = (unsigned char)guess_level(q, mn); e->unit = "";
			if (security) e->kw = (unsigned char)guess_audit(q, mn);
		}
		p = nl + 1;
	}
}
static void parse_text(struct gen *g, struct log *l, char *buf, size_t len, int year, const char *file, const char *src) {
	int lineno = 0;
	for (char *p = buf, *end = buf + len; p < end; ) {
		char *nl = memchr(p, '\n', end - p); if (!nl) nl = end; *nl = 0; int n = (int)(nl - p); lineno++;
		if (n > 0) {
			struct ev *e = ev_add(l); e->raw = p; e->rawlen = n; e->file = file; e->line = lineno; e->log = (short)(l - g->logs);
			const char *q = p; while (*q == '[' || *q == ' ') q++;
			int k = parse_stamp(q, (int)(nl - q), year, &e->t);
			if (k) { q += k; while (*q == ']' || *q == ' ' || *q == ':') q++; } else q = p;
			e->msg = q; e->src = src; e->unit = ""; e->lvl = (unsigned char)guess_level(q, (int)(nl - q));
		}
		p = nl + 1;
	}
}
static void parse_emerge(struct gen *g, struct log *l, char *buf, size_t len, const char *file) {
	int lineno = 0;
	for (char *p = buf, *end = buf + len; p < end; ) {
		char *nl = memchr(p, '\n', end - p); if (!nl) nl = end; *nl = 0; lineno++;
		char *c = strchr(p, ':');
		if (c && c - p >= 9 && c - p <= 11) {
			const char *m = c + 1; while (*m == ' ') m++;
			bool keep = !strncmp(m, ">>> emerge (", 12) || !strncmp(m, "::: completed emerge", 20) || !strncmp(m, ">>> unmerge success", 19) || !strncmp(m, "*** emerge ", 11) || !strncmp(m, "*** exiting", 11) || !strncmp(m, "*** terminating", 15) || !strncmp(m, "Started emerge on", 17);
			if (keep) {
				struct ev *e = ev_add(l); e->raw = p; e->rawlen = (int)(nl - p); e->file = file; e->line = lineno; e->log = (short)(l - g->logs);
				e->t = (int64_t)strtoll(p, NULL, 10) * 1000000; e->src = "Portage"; e->unit = "";
				while (*m == '>' || *m == ':' || *m == '*' || *m == ' ') m++;
				e->msg = m; e->lvl = strstr(m, "unsuccessfully") || strstr(m, "failed") ? LV_ERR : LV_INFO;
			}
		}
		p = nl + 1;
	}
}
static void parse_pacman(struct gen *g, struct log *l, char *buf, size_t len, const char *file) {   /* [2026-12-24T10:11:41+0100] [ALPM] installed x */
	int lineno = 0;
	for (char *p = buf, *end = buf + len; p < end; ) {
		char *nl = memchr(p, '\n', end - p); if (!nl) nl = end; *nl = 0; lineno++;
		if (*p == '[') {
			struct ev *e = ev_add(l); e->raw = p; e->rawlen = (int)(nl - p); e->file = file; e->line = lineno; e->log = (short)(l - g->logs);
			parse_stamp(p + 1, (int)(nl - p - 1), 1970, &e->t);
			char *q = strchr(p, ']'); q = q ? q + 1 : p; while (*q == ' ') q++;
			if (*q == '[') { char *r = strchr(q, ']'); if (r) { e->src = adup(g, q + 1, r - q - 1); q = r + 1; while (*q == ' ') q++; } }
			if (!e->src) e->src = "pacman";
			e->msg = q; e->unit = ""; e->lvl = !strncmp(q, "error:", 6) ? LV_ERR : !strncmp(q, "warning:", 8) ? LV_WARN : LV_INFO;
		}
		p = nl + 1;
	}
}
static void parse_dpkg(struct gen *g, struct log *l, char *buf, size_t len, const char *file) {      /* 2026-12-24 10:11:41 install foo <none> 1.0 */
	int lineno = 0;
	for (char *p = buf, *end = buf + len; p < end; ) {
		char *nl = memchr(p, '\n', end - p); if (!nl) nl = end; *nl = 0; lineno++;
		if (nl - p > 20) {
			const char *m = p + 20;
			if (!strncmp(m, "install ", 8) || !strncmp(m, "upgrade ", 8) || !strncmp(m, "remove ", 7) || !strncmp(m, "purge ", 6)) {
				struct ev *e = ev_add(l); e->raw = p; e->rawlen = (int)(nl - p); e->file = file; e->line = lineno; e->log = (short)(l - g->logs);
				parse_stamp(p, 19, 1970, &e->t); e->src = "dpkg"; e->unit = ""; e->msg = m; e->lvl = LV_INFO;
			}
		}
		p = nl + 1;
	}
}
/* journald's JSON, one flat object a line: the fields as arena strings */
static const char *json_str(struct gen *g, const char **pp) {
	const char *p = *pp; if (*p != '"') { const char *s = p; while (*p && *p != ',' && *p != '}') p++; *pp = p; return adup(g, s, p - s); }
	p++; char tmp[8192]; size_t n = 0;
	while (*p && *p != '"') {
		char c = *p++;
		if (c == '\\' && *p) {
			c = *p++;
			if (c == 'n') c = '\n'; else if (c == 't') c = '\t'; else if (c == 'r') c = '\r'; else if (c == 'b' || c == 'f') c = ' ';
			else if (c == 'u') { unsigned v = 0; for (int i = 0; i < 4 && isxdigit((unsigned char)*p); i++, p++) v = v * 16 + (isdigit((unsigned char)*p) ? *p - '0' : (tolower(*p) - 'a' + 10));
				if (v < 0x80) c = (char)v; else { if (n + 3 < sizeof tmp) { if (v < 0x800) { tmp[n++] = (char)(0xC0 | (v >> 6)); tmp[n++] = (char)(0x80 | (v & 63)); } else { tmp[n++] = (char)(0xE0 | (v >> 12)); tmp[n++] = (char)(0x80 | ((v >> 6) & 63)); tmp[n++] = (char)(0x80 | (v & 63)); } } continue; } }
		}
		if (n < sizeof tmp - 1) tmp[n++] = c;
	}
	if (*p == '"') p++; *pp = p; return adup(g, tmp, n);
}
static void parse_journal(struct gen *g, char *buf, size_t len, struct log *app, struct log *sec, struct log *sys, struct log *kern) {   /* all four the same: a saved log, as it is */
	bool single = app == sec && sec == sys && sys == kern;
	for (char *p = buf, *end = buf + len; p < end; ) {
		char *nl = memchr(p, '\n', end - p); if (!nl) nl = end; *nl = 0;
		if (*p == '{') {
			struct ev e = { 0 }; const char *q = p + 1; int prio = 6, fac = -1; bool kernel = false; const char *comm = NULL, *uunit = NULL;
			while (*q && *q != '}') {
				while (*q == ' ' || *q == ',') q++;
				if (*q != '"') break;
				const char *ks = q + 1; const char *ke = strchr(ks, '"'); if (!ke) break; int kl = (int)(ke - ks); q = ke + 1; while (*q == ' ' || *q == ':') q++;
				if (*q == '[') {                                    /* a binary field, as its bytes: MESSAGE is kept as text */
					char tmp[4096]; size_t n = 0; q++;
					while (*q && *q != ']') { while (*q == ' ' || *q == ',') q++; if (isdigit((unsigned char)*q)) { int b = (int)strtol(q, (char **)&q, 10); if (n < sizeof tmp - 1) tmp[n++] = b >= 32 || b == 9 ? (char)b : ' '; } else if (*q && *q != ']') q++; }
					if (*q == ']') q++;
					if (kl == 7 && !strncmp(ks, "MESSAGE", 7)) e.msg = adup(g, tmp, n);
					continue;
				}
				#define K(x) (kl == (int)sizeof x - 1 && !strncmp(ks, x, kl))
				const char *v = json_str(g, &q);
				if (K("MESSAGE")) e.msg = v; else if (K("__REALTIME_TIMESTAMP")) e.t = strtoll(v, NULL, 10);
				else if (K("PRIORITY")) prio = atoi(v); else if (K("SYSLOG_IDENTIFIER")) e.src = v; else if (K("_COMM")) comm = v;
				else if (K("_PID")) e.pid = atoi(v); else if (K("_UID")) e.uid = atoi(v); else if (K("_SYSTEMD_UNIT")) e.unit = v;
				else if (K("_SYSTEMD_USER_UNIT")) uunit = v; else if (K("SYSLOG_FACILITY")) fac = atoi(v); else if (K("_HOSTNAME")) e.host = v;
				else if (K("_TRANSPORT")) kernel = !strcmp(v, "kernel");
				#undef K
			}
			if (!e.src) e.src = comm ? comm : kernel ? "kernel" : "";
			if (!e.msg) e.msg = ""; if (!e.unit) e.unit = uunit ? uunit : "";
			e.lvl = prio <= 2 ? LV_CRIT : prio == 3 ? LV_ERR : prio == 4 ? LV_WARN : prio == 7 ? LV_VERB : LV_INFO;
			e.raw = p; e.rawlen = (int)(nl - p);
			struct log *to = kernel ? kern : (fac == 4 || fac == 10) ? sec : (e.uid >= 1000 || uunit) ? app : sys;
			if (to == sec && !single) e.kw = (unsigned char)guess_audit(e.msg, (int)strlen(e.msg)), e.lvl = LV_NONE;
			struct ev *d = ev_add(to); *d = e; d->log = (short)(to - g->logs);
			if (kernel && !single) { struct ev *d2 = ev_add(sys); *d2 = e; d2->log = (short)(sys - g->logs); }   /* the kernel is in System too, as drivers are in Vista's */
		}
		p = nl + 1;
	}
}

/* ---------- the logs of this computer ---------- */
static int ev_cmp_new(const void *a, const void *b) { int64_t x = ((const struct ev *)a)->t, y = ((const struct ev *)b)->t; return x < y ? 1 : x > y ? -1 : ((const struct ev *)b)->line - ((const struct ev *)a)->line; }
static bool rotated_name(const char *n) {               /* x.1  x.2.gz  x.old  x-20261224  x.log.1 ... */
	const char *d = strrchr(n, '.');
	if (d && (!strcmp(d, ".gz") || !strcmp(d, ".xz") || !strcmp(d, ".bz2") || !strcmp(d, ".zst") || !strcmp(d, ".old"))) return true;
	if (d && d[1] && strspn(d + 1, "0123456789") == strlen(d + 1)) return true;
	const char *h = strrchr(n, '-'); if (h && strlen(h + 1) == 8 && strspn(h + 1, "0123456789") == 8) return true;
	return false;
}
/* the file and its rotated copies (x, x.0, x.1, x.1.gz ..., x-YYYYMMDD), newest first */
static int rotations(const char *path, char out[][600], int max) {
	int n = 0; struct stat st;
	if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) snprintf(out[n++], 600, "%s", path);
	for (int i = 0; i <= 9 && n < max; i++) {
		const char *ext[] = { "", ".gz", ".xz", ".bz2", ".zst" };
		for (int k = 0; k < 5 && n < max; k++) { char p[600]; snprintf(p, sizeof p, "%s.%d%s", path, i, ext[k]); if (stat(p, &st) == 0) snprintf(out[n++], 600, "%s", p); }
	}
	char dir[600]; snprintf(dir, sizeof dir, "%s", path); char *sl = strrchr(dir, '/'); if (!sl) return n; *sl = 0; const char *base = sl + 1;
	DIR *dd = opendir(dir);
	if (dd) { struct dirent *de; size_t bl = strlen(base);
		int first = n;
		while ((de = readdir(dd)) && n < max) if (!strncmp(de->d_name, base, bl) && de->d_name[bl] == '-' && isdigit((unsigned char)de->d_name[bl + 1])) snprintf(out[n++], 600, "%s/%s", dir, de->d_name);
		closedir(dd);
		for (int a = first; a < n; a++) for (int b = a + 1; b < n; b++) if (strcmp(out[b], out[a]) > 0) { char t[600]; memcpy(t, out[a], 600); memcpy(out[a], out[b], 600); memcpy(out[b], t, 600); } }
	return n;
}
static int file_year(const char *path) { struct stat st; time_t t = stat(path, &st) == 0 ? st.st_mtime : time(NULL); struct tm tm; localtime_r(&t, &tm); return tm.tm_year + 1900; }
static void stat_log(struct log *l, char files[][600], int nf) {
	struct stat st; if (nf && !l->path[0] && stat(files[0], &st) == 0) { l->size = st.st_size; l->mt = st.st_mtime; l->ct = st.st_ctime; l->at = st.st_atime; }
	if (!l->path[0] && nf) snprintf(l->path, sizeof l->path, "%s", files[0]);   /* Setup: the first package log it has */
	for (int i = 1; i < nf; i++) if (stat(files[i], &st) == 0) { l->rotsize += st.st_size; l->nrot++; }
}
enum { PF_SYSLOG, PF_TEXT, PF_EMERGE, PF_PACMAN, PF_DPKG };
#define LOG_CAP 150000                                  /* the newest events of a log: its older rotated files are left (Properties says so) */
static void load_files(struct gen *g, struct log *l, const char *path, int how, const char *src) {
	char files[64][600]; int nf = rotations(path, files, 64);
	stat_log(l, files, nf);
	for (int i = 0; i < nf && l->n < LOG_CAP; i++) {
		size_t len; char *b = fetch_file(files[i], &len); if (!b) continue; gen_keep(g, b);
		const char *fn = adup(g, files[i], strlen(files[i]));
		if (memchr(b, 0, len < 4096 ? len : 4096)) continue;              /* binary (lastlog, wtmp): not a text log */
		int y = file_year(files[i]);
		int before = l->n;
		if (how == PF_SYSLOG) parse_syslog(g, l, b, len, y, fn, l->security);
		else if (how == PF_EMERGE) parse_emerge(g, l, b, len, fn);
		else if (how == PF_PACMAN) parse_pacman(g, l, b, len, fn);
		else if (how == PF_DPKG) parse_dpkg(g, l, b, len, fn);
		else parse_text(g, l, b, len, y, fn, src);
		/* the BSD stamp has no year: one later than the file's own time is last year's */
		struct stat st; if (stat(files[i], &st) == 0) { int64_t lim = ((int64_t)st.st_mtime + 86400) * 1000000;
			for (int k = before; k < l->n; k++) if (l->e[k].t > lim) l->e[k].t -= (int64_t)365 * 86400 * 1000000; }
	}
}
static const char *first_existing(const char *const *names, char *out, size_t n) {
	for (int i = 0; names[i]; i++) { snprintf(out, n, "%s/%s", var_log, names[i]); if (access(out, F_OK) == 0) return out; }
	return NULL;
}
static bool used_file(const char used[][600], int nused, const char *p) { for (int i = 0; i < nused; i++) if (!strcmp(used[i], p)) return true; return false; }
static void scan_extra(struct gen *g, const char *dir, int depth, char used[][600], int nused, int *count) {
	DIR *d = opendir(dir); if (!d) return;
	struct dirent *de; char names[256][256]; int nn = 0;
	while ((de = readdir(d)) && nn < 256) if (de->d_name[0] != '.') snprintf(names[nn++], 256, "%s", de->d_name);
	closedir(d);
	qsort(names, nn, sizeof names[0], (int (*)(const void *, const void *))strcmp);
	for (int i = 0; i < nn && *count < 40; i++) {
		char p[600]; snprintf(p, sizeof p, "%s/%s", dir, names[i]); struct stat st; if (lstat(p, &st)) continue;
		if (S_ISDIR(st.st_mode)) { if (depth < 1 && strcmp(names[i], "journal") && strcmp(names[i], "portage") && strcmp(names[i], "sandbox")) scan_extra(g, p, depth + 1, used, nused, count); continue; }
		if (!S_ISREG(st.st_mode) || !st.st_size || rotated_name(names[i]) || used_file((const char (*)[600])used, nused, p)) continue;
		if (!strcmp(names[i], "lastlog") || !strcmp(names[i], "wtmp") || !strcmp(names[i], "btmp") || !strcmp(names[i], "faillog") || ends_with(names[i], ".journal")) continue;
		char nm[96]; snprintf(nm, sizeof nm, "%s", p + strlen(var_log) + 1); if (ends_with(nm, ".log")) nm[strlen(nm) - 4] = 0;
		struct log *l = log_new(g, nm, nm, LK_TEXT); if (!l) return;
		const char *src = adup(g, nm, strlen(nm)); const char *sl = strrchr(src, '/'); if (sl) src = sl + 1;
		load_files(g, l, p, PF_TEXT, src); (*count)++;
		if (!l->n) g->nlogs--;                                   /* nothing it could read */
	}
}
static struct gen *load_all(void) {
	struct gen *g = calloc(1, sizeof *g);
	char used[16][600]; int nused = 0; char p[600];
	/* the Windows Logs, in Vista's order */
	struct log *app = log_new(g, "Application", "Application", LK_SYSLOG), *sec = log_new(g, "Security", "Security", LK_SYSLOG),
		*setup = log_new(g, "Setup", "Setup", LK_SETUP), *sys = log_new(g, "System", "System", LK_SYSLOG);
	sec->security = true;
	struct log *kern = NULL;
	g->journald = getenv("WAYHORN_EVENTVWR_JOURNAL") || (!getenv("WAYHORN_EVENTVWR_ROOT") && access("/run/systemd/journal", F_OK) == 0);   /* tests: _JOURNAL=1 with a journalctl of their own */
	if (g->journald) {
		kern = log_new(g, "Kernel", "Kernel", LK_JOURNAL);
		app->kind = sec->kind = sys->kind = LK_JOURNAL;
		size_t len; char *b = fetch_journal(&len);
		if (b) { gen_keep(g, b); parse_journal(g, b, len, app, sec, sys, kern); }
		snprintf(app->path, sizeof app->path, "journald"); snprintf(sec->path, sizeof sec->path, "journald"); snprintf(sys->path, sizeof sys->path, "journald"); snprintf(kern->path, sizeof kern->path, "journald");
	} else {
		static const char *const sysn[] = { "syslog", "messages", "everything/current", "socklog/everything/current", "everything.log", NULL };
		static const char *const secn[] = { "auth.log", "secure", "socklog/secure/current", "auth/current", NULL };
		static const char *const appn[] = { "messages", "user.log", "socklog/user/current", NULL };
		static const char *const kern_n[] = { "kern.log", "kernel/current", "socklog/kernel/current", NULL };
		const char *sp = first_existing(sysn, p, sizeof p);
		if (sp) { snprintf(used[nused++], 600, "%s", sp); load_files(g, sys, sp, PF_SYSLOG, NULL); }
		if (first_existing(secn, p, sizeof p)) { snprintf(used[nused++], 600, "%s", p); load_files(g, sec, p, PF_SYSLOG, NULL); for (int i = 0; i < sec->n; i++) sec->e[i].lvl = LV_NONE; }
		if (first_existing(appn, p, sizeof p) && !used_file((const char (*)[600])used, nused, p)) { snprintf(used[nused++], 600, "%s", p); load_files(g, app, p, PF_SYSLOG, NULL); }
		if (first_existing(kern_n, p, sizeof p)) { kern = log_new(g, "Kernel", "Kernel", LK_SYSLOG); snprintf(used[nused++], 600, "%s", p); load_files(g, kern, p, PF_SYSLOG, NULL); }
	}
	/* Setup: the package manager's own log */
	static const char *const setn[] = { "emerge.log", "pacman.log", "dpkg.log", "dnf.rpm.log", "dnf.log", NULL };
	for (int i = 0; setn[i]; i++) {
		snprintf(p, sizeof p, "%s/%s", var_log, setn[i]); if (access(p, F_OK)) continue;
		snprintf(used[nused++], 600, "%s", p);
		load_files(g, setup, p, i == 0 ? PF_EMERGE : i == 1 ? PF_PACMAN : i == 2 ? PF_DPKG : PF_TEXT, "dnf");
	}
	/* used: so that Applications and Services Logs does not list them again (with what the syslog may also write) */
	static const char *const also[] = { "syslog", "messages", "auth.log", "secure", "kern.log", "user.log", "daemon.log", "debug", "mail.log", "mail.err", "mail.warn", "mail.info", NULL };
	for (int i = 0; also[i] && nused < 16; i++) { snprintf(p, sizeof p, "%s/%s", var_log, also[i]); if (!used_file((const char (*)[600])used, nused, p)) snprintf(used[nused++], 600, "%s", p); }
	int count = 0; scan_extra(g, var_log, 0, used, nused, &count);
	for (int i = 0; i < n_saved; i++) {                     /* Open Saved Log... */
		const char *b = strrchr(saved_paths[i], '/'); b = b ? b + 1 : saved_paths[i];
		struct log *l = log_new(g, b, saved_paths[i], LK_TEXT); if (!l) break; l->saved = true;
		size_t len; char *buf = read_local(saved_paths[i], &len);
		if (buf) { gen_keep(g, buf); const char *fn = adup(g, saved_paths[i], strlen(saved_paths[i]));
			if (len && buf[0] == '{') parse_journal(g, buf, len, l, l, l, l);
			else parse_syslog(g, l, buf, len, file_year(saved_paths[i]), fn, false);
			struct stat st; if (stat(saved_paths[i], &st) == 0) { l->size = st.st_size; l->mt = st.st_mtime; l->ct = st.st_ctime; l->at = st.st_atime; }
			snprintf(l->path, sizeof l->path, "%s", saved_paths[i]); }
	}
	for (int i = 0; i < g->nlogs; i++) qsort(g->logs[i].e, g->logs[i].n, sizeof(struct ev), ev_cmp_new);
	return g;
}
static pthread_t ld_thread; static volatile int ld_done = 1; static struct gen *ld_result; static bool loading;
static void *ld_main(void *a) { (void)a; ld_result = load_all(); __atomic_store_n(&ld_done, 1, __ATOMIC_RELEASE); return NULL; }
static void start_load(void) { if (loading) return; loading = true; ld_done = 0; pthread_create(&ld_thread, NULL, ld_main, NULL); }

/* ---------- windows ---------- */
struct win { struct wl_surface *s; struct xdg_surface *xs; struct xdg_toplevel *top; int w, h; bool configured, open, fixed; };
static struct {
	struct wl_display *display; struct wl_compositor *compositor; struct wl_shm *shm; struct wl_seat *seat;
	struct wl_pointer *pointer; struct wl_keyboard *keyboard; struct xdg_wm_base *wm; bool running;
} G;
static struct win M, EP, FL, FD, LP, ER;                /* the console, Event Properties, Filter, Find, Log Properties, a message */
static struct wl_surface *ptr_surf;
static double px = -1, py = -1; static bool mouse_down; static int hover = -1, press = -1; static uint32_t last_serial;
static void draw_main(cairo_t *cr); static void draw_ep(cairo_t *cr); static void draw_fl(cairo_t *cr); static void draw_fd(cairo_t *cr); static void draw_lp(cairo_t *cr); static void draw_er(cairo_t *cr);
struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) { struct buf *bf = data; wl_buffer_destroy(b); munmap(bf->data, bf->size); free(bf); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };
static void paint(struct win *w, void (*fn)(cairo_t *)) {
	if (!w->open || !w->configured || w->w <= 0 || w->h <= 0) return;
	int stride = w->w * 4; size_t size = (size_t)stride * w->h;
	int fd = memfd_create("wayhorn-eventvwr", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) { if (fd >= 0) close(fd); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
	struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w->w, w->h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buffer_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w->w, w->h, stride);
	cairo_t *cr = cairo_create(cs); fn(cr); cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(w->s, wb, 0, 0); wl_surface_damage_buffer(w->s, 0, 0, w->w, w->h); wl_surface_commit(w->s);
}
static void redraw(void) { paint(&M, draw_main); paint(&EP, draw_ep); paint(&FL, draw_fl); paint(&FD, draw_fd); paint(&LP, draw_lp); paint(&ER, draw_er); }
static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { struct win *w = d; xdg_surface_ack_configure(xs, serial); w->configured = true; redraw(); }
static const struct xdg_surface_listener xs_listener = { xs_configure };
static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) {
	(void)t; (void)s; struct win *wn = d;
	if (!wn->fixed && w > 0 && h > 0) { wn->w = w < 640 ? 640 : w; wn->h = h < 420 ? 420 : h; }
}
static void win_close(struct win *w) { if (!w->open) return; xdg_toplevel_destroy(w->top); xdg_surface_destroy(w->xs); wl_surface_destroy(w->s); w->open = false; w->configured = false; if (ptr_surf == w->s) ptr_surf = NULL; }
static void top_close(void *d, struct xdg_toplevel *t) { (void)t; struct win *w = d; if (w == &M) G.running = false; else win_close(w); }
static const struct xdg_toplevel_listener top_listener = { .configure = top_configure, .close = top_close };
static void win_open(struct win *w, const char *title, int width, int height, bool fixed, struct win *parent) {
	if (w->open) win_close(w);
	w->w = width; w->h = height; w->fixed = fixed; w->configured = false; w->open = true;
	w->s = wl_compositor_create_surface(G.compositor);
	w->xs = xdg_wm_base_get_xdg_surface(G.wm, w->s); xdg_surface_add_listener(w->xs, &xs_listener, w);
	w->top = xdg_surface_get_toplevel(w->xs); xdg_toplevel_add_listener(w->top, &top_listener, w);
	xdg_toplevel_set_title(w->top, title); xdg_toplevel_set_app_id(w->top, "wayhorn-eventvwr");
	if (fixed) { xdg_toplevel_set_min_size(w->top, width, height); xdg_toplevel_set_max_size(w->top, width, height); }
	else xdg_toplevel_set_min_size(w->top, 640, 420);
	if (parent && parent->open) xdg_toplevel_set_parent(w->top, parent->top);
	wl_surface_commit(w->s);
}

/* ---------- drawing helpers ---------- */
static bool inr(double x, double y, double w, double h) { return px >= x && px < x + w && py >= y && py < y + h; }
static int text(cairo_t *cr, const char *t, double x, double y, double w, int align) { return ui_text(cr, ui_font, t, x, y, w, align, 0, 0, 0, 1, false); }
static void textc(cairo_t *cr, const char *t, double x, double y, double w, int align, double g) { ui_text(cr, ui_font, t, x, y, w, align, g, g, g, 1, false); }
static void textw(cairo_t *cr, const char *font, const char *t, double x, double y, double w) { ui_text(cr, font, t, x, y, w, 0, 1, 1, 1, 1, false); }
static void icon(cairo_t *cr, cairo_surface_t *s, double x, double y) { if (s) { cairo_set_source_surface(cr, s, x, y); cairo_paint(cr); } }
static void rect(cairo_t *cr, double x, double y, double w, double h, double r, double g, double b) { cairo_set_source_rgb(cr, r, g, b); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr); }
static void grey(cairo_t *cr, double x, double y, double w, double h, int v) { rect(cr, x, y, w, h, v / 255.0, v / 255.0, v / 255.0); }
static void sunken(cairo_t *cr, double x, double y, double w, double h) {   /* the 2 px sunken edge of MMC's panes */
	grey(cr, x, y, w, 1, 160); grey(cr, x, y, 1, h, 160); grey(cr, x + 1, y + 1, w - 2, 1, 105); grey(cr, x + 1, y + 1, 1, h - 2, 105);
	grey(cr, x, y + h - 1, w, 1, 255); grey(cr, x + w - 1, y, 1, h, 255); grey(cr, x + 1, y + h - 2, w - 2, 1, 227); grey(cr, x + w - 2, y + 1, 1, h - 2, 227);
}
static int wrap(cairo_t *cr, const char *font, const char *t, double x, double y, double w, double lh, int maxl, double r, double g, double b) {
	int lines = 0; char line[1200] = "";
	const char *p = t;
	while (*p && lines < maxl) {
		if (*p == '\n') { ui_text(cr, font, line, x, y + lh * lines++, w, 0, r, g, b, 1, false); line[0] = 0; p++; continue; }
		const char *we = p; while (*we && *we != ' ' && *we != '\n') we++;
		char tryl[1300]; snprintf(tryl, sizeof tryl, "%s%s%.*s", line, line[0] ? " " : "", (int)(we - p), p);
		if (line[0] && ui_text_width(font, tryl) > w) { ui_text(cr, font, line, x, y + lh * lines++, w, 0, r, g, b, 1, false); snprintf(line, sizeof line, "%.*s", (int)(we - p), p); }
		else snprintf(line, sizeof line, "%s", tryl);
		p = we; while (*p == ' ') p++;
	}
	if (line[0] && lines < maxl) ui_text(cr, font, line, x, y + lh * lines++, w, 0, r, g, b, 1, false);
	return lines;
}
static void button(cairo_t *cr, int id, const char *label, double x, double y, double w, double h, bool def, bool en) {
	bool hot = en && hover == id;
	ui_button_frame(cr, x, y, w, h, ui_button_state(en, hot, hot && press == id && mouse_down, def));
	textc(cr, label, x, y + (h - 15) / 2, w, 1, en ? 0 : 0.55);
}
static void tri(cairo_t *cr, double x, double y, bool open, bool hot) {   /* the tree's expander: a hollow ▷, a filled ◢ */
	cairo_new_path(cr);
	if (open) { cairo_move_to(cr, x + 6, y + 2); cairo_line_to(cr, x + 6, y + 8); cairo_line_to(cr, x, y + 8); cairo_close_path(cr); cairo_set_source_rgb(cr, hot ? 0.11 : 0.15, hot ? 0.36 : 0.15, hot ? 0.62 : 0.15); cairo_fill(cr); }
	else { cairo_move_to(cr, x + 1.5, y + 1.5); cairo_line_to(cr, x + 5.5, y + 5); cairo_line_to(cr, x + 1.5, y + 8.5); cairo_close_path(cr); cairo_set_source_rgb(cr, hot ? 0.11 : 0.55, hot ? 0.75 : 0.55, hot ? 0.95 : 0.55); cairo_set_line_width(cr, 1); cairo_stroke(cr); }
}
static void arrow_right(cairo_t *cr, double x, double y) { cairo_new_path(cr); cairo_move_to(cr, x, y); cairo_line_to(cr, x + 4, y + 4); cairo_line_to(cr, x, y + 8); cairo_close_path(cr); dk_text_src(cr, 0, 0, 0); cairo_fill(cr); }
static void arrow_up(cairo_t *cr, double x, double y, bool up) { cairo_new_path(cr); if (up) { cairo_move_to(cr, x, y + 4); cairo_line_to(cr, x + 8, y + 4); cairo_line_to(cr, x + 4, y); } else { cairo_move_to(cr, x, y); cairo_line_to(cr, x + 8, y); cairo_line_to(cr, x + 4, y + 4); } cairo_close_path(cr); dk_text_src(cr, 0, 0, 0); cairo_fill(cr); }

/* ---------- pictures ---------- */
static cairo_surface_t *png(const char *rel) {
	char p[1200]; snprintf(p, sizeof p, "%s/%s", ui_assets_dir(), rel);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
	return s;
}
static cairo_surface_t *cut16(cairo_surface_t *strip, int i) {
	if (!strip) return NULL; cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 16, 16); cairo_t *c = cairo_create(o);
	cairo_set_source_surface(c, strip, -16 * i, 0); cairo_paint(c); cairo_destroy(c); return o;
}
static cairo_surface_t *greyed(cairo_surface_t *s) {
	if (!s) return NULL; int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
	cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h); cairo_t *c = cairo_create(o); cairo_set_source_surface(c, s, 0, 0); cairo_paint(c); cairo_destroy(c);
	cairo_surface_flush(o); unsigned char *d = cairo_image_surface_get_data(o); int st = cairo_image_surface_get_stride(o);
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
		uint32_t *q = (uint32_t *)(d + y * st) + x; unsigned a = *q >> 24; if (!a) continue;
		unsigned r = (*q >> 16) & 255, g = (*q >> 8) & 255, b = *q & 255, l = (r * 30 + g * 59 + b * 11) / 100;
		unsigned na = a * 55 / 100, nl = (l + 60 * a / 255) * na / a; if (nl > na) nl = na;
		*q = (na << 24) | (nl << 16) | (nl << 8) | nl;
	}
	cairo_surface_mark_dirty(o); return o;
}
static cairo_surface_t *I_root, *I_fcustom, *I_flogs, *I_fapps, *I_logapp, *I_logsec, *I_logplain, *I_overview,
	*I_lv[6], *I_ksucc, *I_kfail, *I_aopen, *I_acustom, *I_afilter, *I_aprops, *I_afind, *I_asave, *I_arefresh, *I_ahelp, *I_aevprops, *I_acopy,
	*I_tb[19], *I_tbg[19];

/* ---------- the tree ---------- */
enum { N_ROOT, N_FOLDER, N_LOG, N_ADMIN };
struct node { char label[96]; int kind, log, depth, parent; bool open; cairo_surface_t *ic; char key[96]; };
static struct node nodes[96]; static int n_nodes, cur_node;
static bool open_custom, open_windows = true, open_apps, open_saved = true;
static int add_node(const char *label, int kind, int log, int depth, int parent, cairo_surface_t *ic, bool open, const char *key) {
	struct node *n = &nodes[n_nodes]; snprintf(n->label, sizeof n->label, "%s", label); n->kind = kind; n->log = log; n->depth = depth; n->parent = parent; n->ic = ic; n->open = open;
	snprintf(n->key, sizeof n->key, "%s", key); return n_nodes++;
}
static int find_log(const char *name, bool saved) { struct gen *g = G_cur; if (!g) return -1; for (int i = 0; i < g->nlogs; i++) if (!strcmp(g->logs[i].name, name) && g->logs[i].saved == saved) return i; return -1; }
static void build_tree(void) {
	char keep[96] = ""; if (cur_node >= 0 && cur_node < n_nodes) snprintf(keep, sizeof keep, "%s", nodes[cur_node].key);
	n_nodes = 0; struct gen *g = G_cur;
	int r = add_node("Event Viewer (Local)", N_ROOT, -1, 0, -1, I_root, true, "root");
	int cv = add_node("Custom Views", N_FOLDER, -1, 1, r, I_fcustom, open_custom, "custom");
	add_node("Administrative Events", N_ADMIN, -1, 2, cv, I_afilter, false, "admin");
	int wl = add_node("Windows Logs", N_FOLDER, -1, 1, r, I_flogs, open_windows, "windows");
	const char *wn[4] = { "Application", "Security", "Setup", "System" };
	for (int i = 0; i < 4; i++) { int li = find_log(wn[i], false); char k[96]; snprintf(k, sizeof k, "log:%s", wn[i]);
		add_node(wn[i], N_LOG, li, 2, wl, i == 1 ? I_logsec : i == 2 ? I_logplain : I_logapp, false, k); }
	int ap = add_node("Applications and Services Logs", N_FOLDER, -1, 1, r, I_fapps, open_apps, "apps");
	if (g) for (int i = 0; i < g->nlogs && n_nodes < 90; i++) {
		struct log *l = &g->logs[i]; if (l->saved) continue;
		bool win = false; for (int k = 0; k < 4; k++) if (!strcmp(l->name, wn[k])) win = true;
		if (win) continue;
		char k[120]; snprintf(k, sizeof k, "log:%s", l->name); add_node(l->name, N_LOG, i, 2, ap, I_logplain, false, k);
	}
	bool any_saved = false; if (g) for (int i = 0; i < g->nlogs; i++) if (g->logs[i].saved) any_saved = true;
	if (any_saved) {
		int sv = add_node("Saved Logs", N_FOLDER, -1, 1, r, I_flogs, open_saved, "saved");
		for (int i = 0; i < g->nlogs && n_nodes < 95; i++) if (g->logs[i].saved) { char k[120]; snprintf(k, sizeof k, "saved:%s", g->logs[i].path); add_node(g->logs[i].name, N_LOG, i, 2, sv, I_logplain, false, k); }
	}
	cur_node = 0; for (int i = 0; i < n_nodes; i++) if (!strcmp(nodes[i].key, keep)) cur_node = i;
}
static bool node_visible(int i) { for (int p = nodes[i].parent; p >= 0; p = nodes[p].parent) if (!nodes[p].open) return false; return true; }
static bool node_has_children(int i) { for (int k = 0; k < n_nodes; k++) if (nodes[k].parent == i) return true; return false; }
static void remember_open(void) {
	for (int i = 0; i < n_nodes; i++) {
		if (!strcmp(nodes[i].key, "custom")) open_custom = nodes[i].open; else if (!strcmp(nodes[i].key, "windows")) open_windows = nodes[i].open;
		else if (!strcmp(nodes[i].key, "apps")) open_apps = nodes[i].open; else if (!strcmp(nodes[i].key, "saved")) open_saved = nodes[i].open;
	}
}

/* ---------- the rows of the current view, the filter ---------- */
struct filter { int since;                              /* 0 any time, 1 last hour, 2 12 hours, 3 24 hours, 4 7 days, 5 30 days */
	bool lv[6]; char src[128], user[64]; bool on; };
static struct filter flt;                               /* of the current log: dropped when another node is chosen */
static struct ev **rows; static int n_rows, cap_rows, sel_row = -1, top_row;
static bool rows_sec;                                   /* the Keywords column instead of Level */
static int sort_col = 1; static bool sort_asc;
static bool user_matches(int uid, const char *want) {
	if (!*want || !strcmp(want, "<All Users>")) return true;
	struct passwd *pw = getpwuid(uid); char b[32]; snprintf(b, sizeof b, "%d", uid);
	return (pw && !strcasecmp(pw->pw_name, want)) || !strcmp(b, want);
}
static bool src_matches(const char *src, const char *want) {
	if (!*want) return true; char w[128]; snprintf(w, sizeof w, "%s", want);
	for (char *t = strtok(w, ","); t; t = strtok(NULL, ",")) { while (*t == ' ') t++; if (!strcasecmp(src, t)) return true; }
	return false;
}
static bool passes(const struct ev *e, int64_t now) {
	if (!flt.on) return true;
	static const int64_t ago[6] = { 0, 3600, 43200, 86400, 604800, 2592000 };
	if (flt.since && e->t < now - ago[flt.since] * 1000000) return false;
	bool anylv = false; for (int k = 1; k < 6; k++) anylv |= flt.lv[k];
	if (anylv && e->lvl != LV_NONE && !flt.lv[e->lvl]) return false;
	if (!src_matches(e->src, flt.src)) return false;
	if (*flt.user && !user_matches(e->uid, flt.user)) return false;
	return true;
}
static const char *level_name(int l) { static const char *n[6] = { "", "Critical", "Error", "Warning", "Information", "Verbose" }; return n[l]; }
static const char *kw_name(int k) { return k == KW_SUCCESS ? "Audit Success" : k == KW_FAILURE ? "Audit Failure" : ""; }
static void fmt_time(int64_t t, char *b, size_t n) { if (!t) { snprintf(b, n, " "); return; } time_t s = (time_t)(t / 1000000); struct tm tm; localtime_r(&s, &tm); strftime(b, n, "%x %X", &tm); }
static const char *category(const struct ev *e) { static char b[96]; if (!e->unit || !*e->unit) return "None"; snprintf(b, sizeof b, "%s", e->unit); char *d = strstr(b, ".service"); if (d && !d[8]) *d = 0; return b; }
static int row_cmp(const void *a, const void *b) {
	const struct ev *x = *(struct ev *const *)a, *y = *(struct ev *const *)b; int r = 0;
	switch (sort_col) {
	case 0: r = rows_sec ? x->kw - y->kw : y->lvl - x->lvl; break;
	case 2: r = strcasecmp(x->src, y->src); break;
	case 3: r = x->pid - y->pid; break;
	case 4: r = strcasecmp(category(x), category(y)); break;
	}
	if (!r) r = x->t < y->t ? -1 : x->t > y->t ? 1 : 0;
	return sort_asc ? r : -r;
}
static void add_row(struct ev *e) { if (n_rows == cap_rows) { cap_rows = cap_rows ? cap_rows * 2 : 4096; rows = realloc(rows, cap_rows * sizeof *rows); } rows[n_rows++] = e; }
static void build_rows(void) {
	n_rows = 0; sel_row = -1; top_row = 0; rows_sec = false;
	struct gen *g = G_cur; if (!g || cur_node < 0) return;
	struct node *nd = &nodes[cur_node]; int64_t now = (int64_t)time(NULL) * 1000000;
	if (nd->kind == N_LOG && nd->log >= 0) { struct log *l = &g->logs[nd->log]; rows_sec = l->security; for (int i = 0; i < l->n; i++) if (passes(&l->e[i], now)) add_row(&l->e[i]); }
	else if (nd->kind == N_ADMIN) {                         /* Critical, Error, Warning of every log but Security's (System holds the kernel too) */
		for (int k = 0; k < g->nlogs; k++) { struct log *l = &g->logs[k]; if (l->security || l->saved || (g->journald && !strcmp(l->name, "Kernel"))) continue;
			for (int i = 0; i < l->n; i++) if (l->e[i].lvl >= LV_CRIT && l->e[i].lvl <= LV_WARN && passes(&l->e[i], now)) add_row(&l->e[i]); }
	}
	if (n_rows) qsort(rows, n_rows, sizeof *rows, row_cmp);
	if (n_rows) sel_row = 0;
}

/* ---------- the console's layout (measured, client coordinates: the menu 0..22, the toolbar 23..45, the panes from 52;
 * the tree 197 wide, the Actions 249; the band 23; the list's header 22, rows 19; the preview pane 322) ---------- */
#define MENU_H 22
#define TB_Y 23
#define BODY_Y 52
#define TREE_W 197
#define ACT_W 249
#define BAND_H 23
#define COLH 22
#define ROW 19
#define PREV_H 322
#define STATUS_H 22
#define TROW 18
static bool show_tree = true, show_actions = true, show_preview = true;
static double cx0(void) { return show_tree ? TREE_W + 3 : 0; }
static double cx1(void) { return show_actions ? M.w - ACT_W - 3 : M.w; }
static double body_bot(void) { return M.h - STATUS_H; }
static bool is_list_view(void) { return cur_node >= 0 && (nodes[cur_node].kind == N_LOG || nodes[cur_node].kind == N_ADMIN); }
static double list_top(void) { return BODY_Y + BAND_H + (flt.on ? 20 : 0) + 1; }
static double list_bot(void) { return show_preview ? body_bot() - PREV_H - 5 : body_bot() - 3; }
static int rows_vis(void) { return (int)((list_bot() - list_top() - 4 - COLH - 2) / ROW); }
static const char *menus[4] = { "&File", "&Action", "&View", "&Help" };
static double menu_x[5];
struct tbtn { int x, img, act, sep_after; };
enum { TB_BACK, TB_FWD, TB_UP, TB_TREE, TB_HELP, TB_ACTPANE };
static const struct tbtn tb[] = { { 5, 0, TB_BACK, 0 }, { 28, 1, TB_FWD, 1 }, { 59, 9, TB_UP, 0 }, { 82, 10, TB_TREE, 1 }, { 113, 15, TB_HELP, 0 }, { 136, 17, TB_ACTPANE, 0 } };
#define NTB ((int)(sizeof tb / sizeof *tb))
static int hist[64], n_hist, hist_pos = -1;
static const double col_w0[5] = { 187, 237, 147, 147, 151 };   /* measured at 1350 px: the list 869 wide */
static double col_w[5] = { 187, 237, 147, 147, 151 };
static void fit_columns(double avail) { double sum = 0; for (int c = 0; c < 5; c++) sum += col_w0[c]; double f = avail < sum ? avail / sum : 1; for (int c = 0; c < 5; c++) col_w[c] = floor(col_w0[c] * f); }
static const char *col_name(int c) { static const char *n[5] = { "Level", "Date and Time", "Source", "Process ID", "Task Category" }; return c == 0 && rows_sec ? "Keywords" : n[c]; }
enum { H_MENU0 = 1, H_TB0 = 10, H_TREE0 = 100, H_TRI0 = 200, H_COL0 = 300, H_ROW0 = 100000, H_SCROLL = 310, H_PREV_X, H_PTAB0, H_ACT0 = 400, H_SEC0 = 480, H_OVSEC0 = 500, H_OVROW0 = 520, H_FROW0 = 600,
	H_EP_TAB0 = 700, H_EP_UP = 710, H_EP_DN, H_EP_COPY, H_EP_CLOSE, H_EP_FRIENDLY, H_EP_XML,
	H_FL_COMBO = 730, H_FL_LV0 = 740, H_FL_SRC = 750, H_FL_USER, H_FL_CLEAR, H_FL_OK, H_FL_CANCEL, H_FL_ROW0 = 760,
	H_FD_EDIT = 780, H_FD_NEXT, H_FD_CANCEL, H_LP_OK = 790, H_LP_TAB0, H_ER_OK = 800 };
static char status_text[256];
static int prev_tab, ep_tab, ep_view; static struct ev *ep_ev;
static double center_scroll;                            /* the Overview page scrolls */
static bool ov_open[4] = { true, true, true, true }, ov_expand[7];
static char last_refresh[64];
struct recent { char name[96], desc[160], key[96]; time_t mod, created; };
static struct recent recent[16]; static int n_recent;
static void push_recent(void) {
	if (cur_node <= 0) return; struct node *n = &nodes[cur_node];
	for (int i = 0; i < n_recent; i++) if (!strcmp(recent[i].key, n->key)) { memmove(&recent[i], &recent[i + 1], (n_recent - i - 1) * sizeof *recent); n_recent--; break; }
	if (n_recent == 16) n_recent--;
	memmove(&recent[1], &recent[0], n_recent * sizeof *recent); n_recent++;
	struct recent *r = &recent[0]; snprintf(r->name, sizeof r->name, "%s", n->label); snprintf(r->key, sizeof r->key, "%s", n->key);
	snprintf(r->desc, sizeof r->desc, "%s", n->parent > 0 ? nodes[n->parent].label : "");
	r->mod = r->created = 0;
	if (n->kind == N_LOG && n->log >= 0 && G_cur) { struct log *l = &G_cur->logs[n->log]; r->mod = l->mt; r->created = l->ct; }
}

/* the Actions pane: a section for the node, one for the selected event */
enum { A_NONE, A_EXIT, A_OPEN, A_FILTER, A_CLEARFILTER, A_PROPS, A_FIND, A_SAVE, A_VIEW, A_REFRESH, A_HELP, A_EVPROPS, A_COPY, A_SAVESEL, A_PREVIEW, A_HELPTOPICS, A_ABOUT, A_COPYTEXT, A_OPENNODE };
struct aitem { const char *label; int act; cairo_surface_t **ic; bool sub, sep_after; };
static bool act_open[2] = { true, true };
static struct ev *sel_ev(void) { return is_list_view() && sel_row >= 0 && sel_row < n_rows ? rows[sel_row] : NULL; }
static int node_actions(struct aitem *it) {
	int n = 0; bool lv = cur_node >= 0 && nodes[cur_node].kind == N_LOG;
	it[n++] = (struct aitem){ "Open Saved Log...", A_OPEN, &I_aopen, false, true };
	if (lv || (cur_node >= 0 && nodes[cur_node].kind == N_ADMIN)) {
		it[n++] = (struct aitem){ "Filter Current Log...", A_FILTER, &I_afilter, false, false };
		if (flt.on) it[n++] = (struct aitem){ "Clear Filter", A_CLEARFILTER, NULL, false, false };
		if (lv) it[n++] = (struct aitem){ "Properties", A_PROPS, &I_aprops, false, false };
		it[n++] = (struct aitem){ "Find...", A_FIND, &I_afind, false, false };
		it[n++] = (struct aitem){ "Save Events As...", A_SAVE, &I_asave, false, true };
	}
	it[n++] = (struct aitem){ "View", A_VIEW, NULL, true, true };
	it[n++] = (struct aitem){ "Refresh", A_REFRESH, &I_arefresh, false, true };
	it[n++] = (struct aitem){ "Help", A_HELP, &I_ahelp, true, false };
	return n;
}
static int event_actions(struct aitem *it) {
	int n = 0;
	it[n++] = (struct aitem){ "Event Properties", A_EVPROPS, &I_aevprops, false, false };
	it[n++] = (struct aitem){ "Copy", A_COPY, &I_acopy, true, false };
	it[n++] = (struct aitem){ "Save Selected Events...", A_SAVESEL, &I_asave, false, true };
	it[n++] = (struct aitem){ "Refresh", A_REFRESH, &I_arefresh, false, true };
	it[n++] = (struct aitem){ "Help", A_HELP, &I_ahelp, true, false };
	return n;
}
static void event_title(const struct ev *e, char *b, size_t n) { if (e->pid) snprintf(b, n, "Event, %s [%d]", *e->src ? e->src : "unknown", e->pid); else snprintf(b, n, "Event, %s", *e->src ? e->src : "unknown"); }
/* where an Actions item sits: walks the same layout draw_actions draws */
struct aslot { double y; int sec, idx; int act; bool sub; };
static int action_slots(struct aslot *s) {
	int n = 0; double y = BODY_Y + 21 + 25;
	struct aitem it[16]; int ni = node_actions(it);
	if (act_open[0]) for (int i = 0; i < ni; i++) { s[n++] = (struct aslot){ y, 0, i, it[i].act, it[i].sub }; y += 24 + (it[i].sep_after ? 1 : 0); }
	if (sel_ev()) { y += 25; int ne = event_actions(it); if (act_open[1]) for (int i = 0; i < ne; i++) { s[n++] = (struct aslot){ y, 1, i, it[i].act, it[i].sub }; y += 24 + (it[i].sep_after ? 1 : 0); } }
	return n;
}
static double section2_y(void) { double y = BODY_Y + 21 + 25; if (act_open[0]) { struct aitem it[16]; int ni = node_actions(it); for (int i = 0; i < ni; i++) y += 24 + (it[i].sep_after ? 1 : 0); } return y; }
static void draw_actions(cairo_t *cr) {
	double x = cx1() + 3, w = M.w - x, bot = body_bot();
	sunken(cr, x - 2, BODY_Y, w + 2, bot - BODY_Y);
	rect(cr, x, BODY_Y + 2, w - 2, bot - BODY_Y - 4, 1, 1, 1);
	ui_set_face(cr); cairo_rectangle(cr, x, BODY_Y + 2, w - 2, 17); cairo_fill(cr); grey(cr, x, BODY_Y + 19, w - 2, 1, 160);
	ui_text(cr, ui_font_bold, "Actions", x + 5, BODY_Y + 3, w - 10, 0, 0, 0, 0, 1, false);
	struct aitem it[16];
	for (int sec = 0; sec < 2; sec++) {
		double hy = sec ? section2_y() : BODY_Y + 21; char title[160];
		if (sec == 1) { struct ev *e = sel_ev(); if (!e) break; event_title(e, title, sizeof title); }
		else snprintf(title, sizeof title, "%s", cur_node >= 0 ? nodes[cur_node].label : "");
		ui_set_face(cr); cairo_rectangle(cr, x, hy, w - 2, 25); cairo_fill(cr);
		if (hover == H_SEC0 + sec) ui_glass_hover(cr, x + 1, hy + 1, w - 4, 23, 2, 0);
		text(cr, title, x + 5, hy + 4, w - 34, 0); arrow_up(cr, x + w - 17, hy + 10, act_open[sec]);
		if (!act_open[sec]) continue;
		int n = sec ? event_actions(it) : node_actions(it); double y = hy + 25;
		for (int i = 0; i < n; i++) {
			if (hover == H_ACT0 + sec * 40 + i) ui_glass_hover(cr, x + 3, y + 1, w - 8, 22, 2, 0);
			if (it[i].ic) icon(cr, *it[i].ic, x + 5, y + 4);
			text(cr, it[i].label, x + 31, y + 4, w - 50, 0);
			if (it[i].sub) arrow_right(cr, x + w - 14, y + 8);
			y += 24;
			if (it[i].sep_after && i < n - 1) { ui_set_face(cr); cairo_rectangle(cr, x + 4, y, w - 10, 1); cairo_fill(cr); y += 1; }
		}
	}
}
static void draw_tree(cairo_t *cr) {
	double bot = body_bot();
	grey(cr, 0, BODY_Y, TREE_W, bot - BODY_Y, 0); cairo_set_source_rgb(cr, 130 / 255.0, 135 / 255.0, 144 / 255.0); cairo_rectangle(cr, 0.5, BODY_Y + 0.5, TREE_W - 1, bot - BODY_Y - 1); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	rect(cr, 1, BODY_Y + 1, TREE_W - 2, bot - BODY_Y - 2, 1, 1, 1);
	cairo_save(cr); cairo_rectangle(cr, 1, BODY_Y + 1, TREE_W - 2, bot - BODY_Y - 2); cairo_clip(cr);
	double y = BODY_Y + 3;
	for (int i = 0; i < n_nodes; i++) {
		if (!node_visible(i)) continue;
		struct node *n = &nodes[i]; double ix = 5 + n->depth * 19 - (n->depth ? 0 : 0), tx = ix + 21;
		if (node_has_children(i) && n->depth) tri(cr, ix - 12, y + 4, n->open, hover == H_TRI0 + i);
		icon(cr, n->ic, ix, y + 1);
		int tw = ui_text_width(ui_font, n->label);
		if (i == cur_node) ui_glass_hover(cr, tx - 3, y, tw + 7, TROW, 2, 1);
		else if (hover == H_TREE0 + i) ui_glass_hover(cr, tx - 3, y, tw + 7, TROW, 2, 0);
		text(cr, n->label, tx, y + 1, 400, 0);
		y += TROW;
	}
	cairo_restore(cr);
}
static void column_header(cairo_t *cr, const char *name, double x, double y, double w, bool sorted, bool asc, bool hot, int align) {
	if (!ui_vstyle_control(cr, "controls/header", sorted ? (hot ? 4 : 3) : hot ? 1 : 0, x, y, w, COLH)) {
		cairo_pattern_t *hg = cairo_pattern_create_linear(0, y, 0, y + COLH);
		if (hot) { cairo_pattern_add_color_stop_rgb(hg, 0, 235 / 255.0, 245 / 255.0, 253 / 255.0); cairo_pattern_add_color_stop_rgb(hg, 1, 222 / 255.0, 237 / 255.0, 250 / 255.0); }
		else { cairo_pattern_add_color_stop_rgb(hg, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(hg, 1, 241 / 255.0, 242 / 255.0, 244 / 255.0); }
		cairo_set_source(cr, hg); cairo_rectangle(cr, x, y, w, COLH - 1); cairo_fill(cr); cairo_pattern_destroy(hg);
		grey(cr, x + w - 1, y + 2, 1, COLH - 4, 222); grey(cr, x, y + COLH - 1, w, 1, 213);
	}
	text(cr, name, x + 6, y + 3, w - 12, align);
	if (sorted) { cairo_set_source_rgb(cr, 0.42, 0.55, 0.72); double ax = x + w / 2; cairo_new_path(cr);
		if (asc) { cairo_move_to(cr, ax - 3, y + 4); cairo_line_to(cr, ax + 3, y + 4); cairo_line_to(cr, ax, y + 1); } else { cairo_move_to(cr, ax - 3, y + 1); cairo_line_to(cr, ax + 3, y + 1); cairo_line_to(cr, ax, y + 4); }
		cairo_close_path(cr); cairo_fill(cr); }
}
static void band(cairo_t *cr, const char *bold, const char *rest) {
	double x = cx0(), w = cx1() - x;
	grey(cr, x, BODY_Y, w, BAND_H, 160);
	int bw = ui_text(cr, ui_font_bold, bold, x + 7, BODY_Y + 4, w - 14, 0, 1, 1, 1, 1, false);
	if (rest) textw(cr, ui_font, rest, x + 7 + bw + 14, BODY_Y + 4, w - bw - 30);
}
static void draw_fields(cairo_t *cr, const struct ev *e, double x, double y, double w) {   /* the General tab's grid */
	struct gen *g = G_cur; char t[96], pid[32], user[64], line[700];
	const char *logname = g && e->log >= 0 && e->log < g->nlogs ? g->logs[e->log].name : "";
	fmt_time(e->t, t, sizeof t);
	snprintf(pid, sizeof pid, "%d", e->pid);
	struct passwd *pw = e->log >= 0 && g && g->logs[e->log].kind == LK_JOURNAL ? getpwuid(e->uid) : NULL;
	snprintf(user, sizeof user, "%s", pw ? pw->pw_name : "N/A");
	double c2 = x + (w > 700 ? 420 : w * 0.55);
	const char *L[6] = { "Log Name:", "Source:", "Process ID:", "Level:", "User:", "File:" };
	if (e->file) snprintf(line, sizeof line, "%s, line %d", e->file, e->line); else snprintf(line, sizeof line, "%s", g && g->journald ? "the journal" : "");
	const char *V[6] = { logname, *e->src ? e->src : "-", e->pid ? pid : "-", e->lvl ? level_name(e->lvl) : "-", user, line };
	for (int k = 0; k < 6; k++) { text(cr, L[k], x, y + k * 21, 108, 0); text(cr, V[k], x + 112, y + k * 21, (k == 5 ? w : c2 - x) - 118, 0); }
	const char *L2[4] = { "Logged:", "Task Category:", "Keywords:", "Computer:" };
	const char *V2[4] = { t, category(e), e->kw ? kw_name(e->kw) : "-", e->host && *e->host ? e->host : hostname };
	for (int k = 0; k < 4; k++) { text(cr, L2[k], c2, y + (k + 1) * 21, 108, 0); text(cr, V2[k], c2 + 112, y + (k + 1) * 21, x + w - c2 - 112, 0); }
}
/* the Details tab: the event's fields, a list (Friendly View) or an XML document (XML View) */
static int detail_lines(const struct ev *e, char lines[][300], int max, bool xml) {
	int n = 0; struct gen *g = G_cur;
	const char *logname = g && e->log >= 0 && e->log < g->nlogs ? g->logs[e->log].name : "";
	if (e->raw && e->rawlen && e->raw[0] == '{') {           /* journald: every field */
		if (xml) snprintf(lines[n++], 300, "<Event>");
		const char *q = e->raw + 1;
		while (*q && *q != '}' && n < max - 1) {
			while (*q == ' ' || *q == ',') q++; if (*q != '"') break;
			const char *ks = q + 1, *ke = strchr(ks, '"'); if (!ke) break; q = ke + 1; while (*q == ' ' || *q == ':') q++;
			const char *vs = q; char v[240];
			if (*q == '"') { q++; vs = q; while (*q && *q != '"') { if (*q == '\\' && q[1]) q++; q++; } snprintf(v, sizeof v, "%.*s", (int)(q - vs), vs); if (*q) q++; }
			else { while (*q && *q != ',' && *q != '}') { if (*q == '[') { while (*q && *q != ']') q++; } if (*q) q++; } snprintf(v, sizeof v, "%.*s", (int)(q - vs), vs); }
			if (xml) snprintf(lines[n++], 300, "  <%.*s>%s</%.*s>", (int)(ke - ks), ks, v, (int)(ke - ks), ks);
			else snprintf(lines[n++], 300, "%.*s\t%s", (int)(ke - ks), ks, v);
		}
		if (xml) snprintf(lines[n++], 300, "</Event>");
		return n;
	}
	char t[96]; fmt_time(e->t, t, sizeof t);
	if (xml) {
		snprintf(lines[n++], 300, "<Event>"); snprintf(lines[n++], 300, "  <System>");
		snprintf(lines[n++], 300, "    <Provider Name=\"%s\" />", e->src); if (e->pid) snprintf(lines[n++], 300, "    <Execution ProcessID=\"%d\" />", e->pid);
		snprintf(lines[n++], 300, "    <Level>%s</Level>", e->lvl ? level_name(e->lvl) : kw_name(e->kw)); snprintf(lines[n++], 300, "    <TimeCreated>%s</TimeCreated>", t);
		snprintf(lines[n++], 300, "    <Channel>%s</Channel>", logname); snprintf(lines[n++], 300, "    <Computer>%s</Computer>", e->host && *e->host ? e->host : hostname);
		snprintf(lines[n++], 300, "  </System>"); snprintf(lines[n++], 300, "  <EventData>");
		if (e->file) snprintf(lines[n++], 300, "    <Data Name=\"File\">%s</Data>", e->file);
		if (e->line) snprintf(lines[n++], 300, "    <Data Name=\"Line\">%d</Data>", e->line);
		snprintf(lines[n++], 300, "    <Data Name=\"Raw\">%.*s</Data>", e->rawlen > 240 ? 240 : e->rawlen, e->raw ? e->raw : "");
		snprintf(lines[n++], 300, "  </EventData>"); snprintf(lines[n++], 300, "</Event>");
	} else {
		snprintf(lines[n++], 300, "+ System"); snprintf(lines[n++], 300, "\tProvider\t%s", e->src); if (e->pid) snprintf(lines[n++], 300, "\tProcessID\t%d", e->pid);
		snprintf(lines[n++], 300, "\tTimeCreated\t%s", t); snprintf(lines[n++], 300, "\tChannel\t%s", logname); snprintf(lines[n++], 300, "\tComputer\t%s", e->host && *e->host ? e->host : hostname);
		snprintf(lines[n++], 300, "- EventData");
		if (e->file) snprintf(lines[n++], 300, "\tFile\t%s", e->file); if (e->line) snprintf(lines[n++], 300, "\tLine\t%d", e->line);
		snprintf(lines[n++], 300, "\tRaw\t%.*s", e->rawlen > 240 ? 240 : e->rawlen, e->raw ? e->raw : "");
	}
	return n;
}
static void draw_details(cairo_t *cr, const struct ev *e, double x, double y, double w, double h, bool xml, int hid) {
	ui_radio(cr, x + 2, y + 4, !xml, true, hover == hid, false); text(cr, "Friendly View", x + 20, y + 2, 120, 0);
	ui_radio(cr, x + 130, y + 4, xml, true, hover == hid + 1, false); text(cr, "XML View", x + 148, y + 2, 120, 0);
	ui_list_box(cr, x, y + 26, w, h - 26);
	char lines[64][300]; int n = detail_lines(e, lines, 64, xml);
	cairo_save(cr); cairo_rectangle(cr, x + 1, y + 27, w - 2, h - 28); cairo_clip(cr);
	double ly = y + 40;
	for (int i = 0; i < n && ly < y + h - 12; i++, ly += 19) {
		char *tab = strchr(lines[i], '\t');
		if (xml) { ui_text(cr, "Consolas 9", lines[i], x + 14, ly, w - 20, 0, 0, 0, 0.55, 1, false); continue; }
		if (lines[i][0] == '\t') { char *t2 = strchr(lines[i] + 1, '\t'); if (t2) *t2 = 0; ui_text(cr, ui_font_bold, lines[i] + 1, x + 104, ly, 130, 0, 0, 0, 0, 1, false); if (t2) text(cr, t2 + 1, x + 238, ly, w - 250, 0); }
		else if (tab) { *tab = 0; ui_text(cr, ui_font_bold, lines[i], x + 34, ly, 200, 0, 0, 0, 0, 1, false); text(cr, tab + 1, x + 238, ly, w - 250, 0); }
		else { ui_text(cr, ui_font_bold, lines[i], x + 14, ly, w - 20, 0, 0.6, 0.3, 0, 1, false); }
	}
	cairo_restore(cr);
}
static void tabs2(cairo_t *cr, double x, double y, double pw, double ph, int cur, int hid) {   /* General | Details */
	const char *t[2] = { "General", "Details" }; double tw[2] = { ui_text_width(ui_font, t[0]) + 14, ui_text_width(ui_font, t[1]) + 14 };
	ui_tab_page(cr, x, y + 20, pw, ph - 20);
	double xs[2] = { x + 2, x + 2 + tw[0] };
	for (int k = 0; k < 2; k++) if (k != cur) ui_tab_unselected(cr, xs[k], y + 2, tw[k], k == 0 || cur != k - 1, k == 1 || cur != k + 1);
	ui_tab_selected(cr, xs[cur] - 2, y, tw[cur] + 4, y + 20);
	for (int k = 0; k < 2; k++) ui_text(cr, ui_font, t[k], xs[k] + 7, k == cur ? y + 2 : y + 4, tw[k] - 8, 0, 0, 0, 0, 1, false);
	(void)hid;
}
static void draw_preview(cairo_t *cr) {
	double x = cx0(), w = cx1() - x, y = body_bot() - PREV_H;
	sunken(cr, x, y, w, PREV_H);
	ui_set_face(cr); cairo_rectangle(cr, x + 2, y + 2, w - 4, PREV_H - 4); cairo_fill(cr);
	struct ev *e = sel_ev(); if (!e) return;
	char title[200]; event_title(e, title, sizeof title);
	text(cr, title, x + 10, y + 5, w - 50, 0); grey(cr, x + 2, y + 23, w - 4, 1, 160); grey(cr, x + 2, y + 24, w - 4, 1, 255);
	if (hover == H_PREV_X) ui_glass_hover(cr, x + w - 27, y + 4, 18, 17, 2, 0);
	{ double v = ui_dark() ? 0.58 : 0; cairo_set_source_rgb(cr, v, v, v); } cairo_set_line_width(cr, 2); cairo_move_to(cr, x + w - 22, y + 9); cairo_line_to(cr, x + w - 14, y + 17); cairo_move_to(cr, x + w - 14, y + 9); cairo_line_to(cr, x + w - 22, y + 17); cairo_stroke(cr);
	double px0 = x + 13, pw = w - 26, py0 = y + 31, ph = PREV_H - 31 - 6;
	tabs2(cr, px0, py0, pw, ph, prev_tab, H_PTAB0);
	if (prev_tab == 0) {
		double mx = px0 + 15, mw = pw - 30 - 32, my = py0 + 39;
		sunken(cr, mx, my, mw, 64);
		cairo_save(cr); cairo_rectangle(cr, mx + 2, my + 2, mw - 4, 60); cairo_clip(cr);
		wrap(cr, ui_font, e->msg, mx + 3, my + 3, mw - 8, 15, 4, 0, 0, 0); cairo_restore(cr);
		draw_fields(cr, e, px0 + 12, py0 + 114, pw - 40);
	} else draw_details(cr, e, px0 + 12, py0 + 30, pw - 24, ph - 40, ep_view, H_EP_FRIENDLY);
}
static void draw_list(cairo_t *cr) {
	double x = cx0(), w = cx1() - x, ly = list_top(), lb = list_bot();
	sunken(cr, x, ly - 1, w, lb - ly + 2);
	rect(cr, x + 2, ly + 1, w - 4, lb - ly - 2, 1, 1, 1);
	double lx = x + 5, lw = w - 10, hy = ly + 4; int nv = rows_vis(); bool sb = n_rows > nv; double sbw = sb ? 17 : 0;
	fit_columns(lw - sbw);
	cairo_save(cr); cairo_rectangle(cr, x + 2, ly + 1, w - 4, lb - ly - 2); cairo_clip(cr);
	double cx = lx;
	for (int c = 0; c < 5; c++) {
		double cw = c == 4 ? fmax(col_w[c], lx + lw - sbw - cx) : col_w[c];
		column_header(cr, col_name(c), cx, hy, cw, c == sort_col, sort_asc, hover == H_COL0 + c, c == 3 ? 2 : 0); cx += cw;
	}
	if (!n_rows) textc(cr, loading && !G_cur ? "Loading events..." : "There are no items to show in this view.", lx, hy + COLH + 8, lw - sbw, 1, 0.3);
	for (int r = 0; r <= nv && top_row + r < n_rows; r++) {
		struct ev *e = rows[top_row + r]; double y = hy + COLH + 1 + r * ROW; bool on = top_row + r == sel_row;
		if (on) ui_set_highlight(cr), cairo_rectangle(cr, lx, y, lw - sbw, ROW), cairo_fill(cr);
		else if (hover == H_ROW0 + top_row + r) ui_glass_hover(cr, lx, y, lw - sbw, ROW, 0, 0);
		double ink = on ? 1 : 0; char b[96]; double ccx = lx;
		for (int c = 0; c < 5; c++) {
			double cw = c == 4 ? fmax(col_w[c], lx + lw - sbw - ccx) : col_w[c]; const char *v = "";
			if (c == 0) { cairo_surface_t *ic = rows_sec ? (e->kw == KW_FAILURE ? I_kfail : I_ksucc) : I_lv[e->lvl]; icon(cr, ic, ccx + 4, y + 1); v = rows_sec ? kw_name(e->kw) : level_name(e->lvl); ui_text(cr, ui_font, v, ccx + 21, y + 2, cw - 24, 0, ink, ink, ink, 1, false); }
			else {
				if (c == 1) { fmt_time(e->t, b, sizeof b); v = b; } else if (c == 2) v = e->src; else if (c == 3) { if (e->pid) snprintf(b, sizeof b, "%d", e->pid); else snprintf(b, sizeof b, " "); v = b; } else v = category(e);
				ui_text(cr, ui_font, v, ccx + 6, y + 2, cw - 12, c == 3 ? 2 : 0, ink, ink, ink, 1, false);
			}
			ccx += cw;
		}
	}
	cairo_restore(cr);
	if (sb) { double tr = lb - hy - COLH - 34 - 2, th = fmax(tr * nv / n_rows, 14), ty = (tr - th) * top_row / (double)(n_rows - nv); ui_scrollbar_v(cr, x + w - 19, hy + COLH, lb - hy - COLH - 3, ty, th, hover == H_SCROLL); }
}
/* the Overview and Summary page */
struct ovsum { int64_t c[4]; };                           /* last hour, 24 hours, 7 days, total */
static void summary_counts(int kind, struct ovsum *o, const char *src_only, int log_only) {   /* kind 1..5 levels, 6 success, 7 failure */
	memset(o, 0, sizeof *o); struct gen *g = G_cur; if (!g) return; int64_t now = (int64_t)time(NULL) * 1000000;
	static const int64_t ago[3] = { 3600, 86400, 604800 };
	for (int k = 0; k < g->nlogs; k++) { struct log *l = &g->logs[k]; if (l->saved || (log_only >= 0 && k != log_only) || (g->journald && !strcmp(l->name, "Kernel"))) continue;
		for (int i = 0; i < l->n; i++) { struct ev *e = &l->e[i];
			bool m = kind <= 5 ? e->lvl == kind : e->kw == (kind == 6 ? KW_SUCCESS : KW_FAILURE); if (!m) continue;
			if (src_only && strcmp(e->src, src_only)) continue;
			o->c[3]++; for (int a = 0; a < 3; a++) if (e->t >= now - ago[a] * 1000000) o->c[a]++; } }
}
static void fmt_count(int64_t v, char *b, size_t n) {   /* 14983 as 14.983 or 14,983, as the locale groups */
	char raw[32]; snprintf(raw, sizeof raw, "%lld", (long long)v); int L = strlen(raw), o = 0; const char *sep = ",";
	struct lconv *lc = localeconv(); if (lc && lc->thousands_sep && *lc->thousands_sep) sep = lc->thousands_sep;
	for (int i = 0; i < L && o < (int)n - 4; i++) { if (i && (L - i) % 3 == 0) { for (const char *s = sep; *s; s++) b[o++] = *s; } b[o++] = raw[i]; }
	b[o] = 0;
}
static void fmt_size(long long v, char *b, size_t n) { if (v >= 1048576) snprintf(b, n, "%.2f MB", v / 1048576.0); else snprintf(b, n, "%lld KB", (v + 1023) / 1024); }
struct ovsub { char src[96]; int log; };
static struct ovsub ov_subs[7][12]; static int n_ov_subs[7];
static void build_ov_subs(void) {                        /* the sources under each expanded type: the 12 with the most events */
	struct gen *g = G_cur; memset(n_ov_subs, 0, sizeof n_ov_subs); if (!g) return;
	for (int kind = 1; kind <= 7; kind++) {
		if (!ov_expand[kind - 1]) continue;
		struct { const char *src; int log; int n; } top[64]; int nt = 0;
		for (int k = 0; k < g->nlogs; k++) { struct log *l = &g->logs[k]; if (l->saved || (g->journald && !strcmp(l->name, "Kernel"))) continue;
			for (int i = 0; i < l->n; i++) { struct ev *e = &l->e[i]; bool m = kind <= 5 ? e->lvl == kind : e->kw == (kind == 6 ? KW_SUCCESS : KW_FAILURE); if (!m) continue;
				int j; for (j = 0; j < nt; j++) if (top[j].log == k && !strcmp(top[j].src, e->src)) break;
				if (j == nt) { if (nt == 64) continue; top[nt].src = e->src; top[nt].log = k; top[nt].n = 0; nt++; }
				top[j].n++; } }
		for (int a = 0; a < nt; a++) for (int b = a + 1; b < nt; b++) if (top[b].n > top[a].n) { __typeof__(top[0]) t = top[a]; top[a] = top[b]; top[b] = t; }
		for (int a = 0; a < nt && a < 12; a++) { snprintf(ov_subs[kind - 1][a].src, 96, "%s", top[a].src); ov_subs[kind - 1][a].log = top[a].log; n_ov_subs[kind - 1]++; }
	}
}
static void scale_cols(const double *w0, double *w, int n, double avail) { double sum = 0; for (int i = 0; i < n; i++) sum += w0[i]; double f = avail < sum ? avail / sum : 1; for (int i = 0; i < n; i++) w[i] = floor(w0[i] * f); }
static void ov_list(cairo_t *cr, double x, double y, double w, double h, const char *const *cols, const double *cw, int nc, int right_from) {
	ui_list_box(cr, x, y, w, h); double cx = x + 1;
	for (int c = 0; c < nc; c++) { column_header(cr, cols[c], cx, y + 1, cw[c], false, false, false, c >= right_from ? 2 : 0); cx += cw[c]; }
	column_header(cr, "", cx, y + 1, fmax(0, x + w - 1 - cx), false, false, false, 0);
}
static double ov_layout[4][2];                          /* each section's header y and height, for the clicks */
static void draw_overview(cairo_t *cr) {
	double x = cx0(), w = cx1() - x, top = BODY_Y + BAND_H;
	band(cr, "Event Viewer (Local)", NULL);
	sunken(cr, x, top, w, body_bot() - top);
	ui_set_face(cr); cairo_rectangle(cr, x + 2, top + 2, w - 4, body_bot() - top - 4); cairo_fill(cr);
	cairo_save(cr); cairo_rectangle(cr, x + 2, top + 2, w - 4, body_bot() - top - 4); cairo_clip(cr);
	double y = top + 2 - center_scroll;
	grey(cr, x + 2, y, w - 4, 29, 160);
	ui_text(cr, "Segoe UI 13", "Overview and Summary", x + 19, y + 2, w - 300, 0, 1, 1, 1, 1, false);
	char lr[96]; snprintf(lr, sizeof lr, "Last refreshed: %s", last_refresh); ui_text(cr, ui_font, lr, x + w - 260, y + 12, 248, 2, 1, 1, 1, 1, false);
	y += 39;
	static const char *titles[4] = { "Overview", "Summary of Administrative Events", "Recently Viewed Nodes", "Log Summary" };
	double sx = x + 12, sw = w - 24;
	for (int s = 0; s < 4; s++) {
		ov_layout[s][0] = y;
		cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + 24);
		cairo_pattern_add_color_stop_rgb(g, 0, 240 / 255.0, 240 / 255.0, 240 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 170 / 255.0, 170 / 255.0, 170 / 255.0);
		cairo_set_source(cr, g); cairo_rectangle(cr, sx, y, sw, 24); cairo_fill(cr); cairo_pattern_destroy(g);
		cairo_set_source_rgb(cr, 100 / 255.0, 100 / 255.0, 100 / 255.0); cairo_set_line_width(cr, 1); cairo_rectangle(cr, sx + 0.5, y + 0.5, sw - 1, 23); cairo_stroke(cr);
		if (hover == H_OVSEC0 + s) ui_glass_hover(cr, sx + 1, y + 1, sw - 2, 22, 0, 0);
		text(cr, titles[s], sx + 7, y + 4, sw - 40, 0); arrow_up(cr, sx + sw - 16, y + 10, ov_open[s]);
		y += 24;
		if (!ov_open[s]) { y += 10; ov_layout[s][1] = 24; continue; }
		double by = y + 10;
		if (s == 0) {
			icon(cr, I_overview, sx + 14, by + 1);
			int nl = wrap(cr, ui_font, "To view events that have occurred on your computer, select the appropriate source, log or custom view node in the console tree. The Administrative Events custom view contains all the administrative events, regardless of source. An aggregate view of all the logs is shown below.", sx + 53, by + 1, sw - 70, 15, 6, 0, 0, 0);
			y = by + fmax(36, nl * 15 + 6);
		} else if (s == 1) {
			static const char *cols[8] = { "Event Type", "Process ID", "Source", "Log", "Last hour", "24 hours", "7 days", "Total" };
			static const double cw0[8] = { 107, 65, 99, 76, 75, 75, 75, 75 }; double cw[8]; scale_cols(cw0, cw, 8, sw - 22);
			int nrow = 0; for (int k = 0; k < 7; k++) nrow += 1 + n_ov_subs[k] * ov_expand[k];
			double bh = fmin(25 + nrow * 19 + 4, 260);
			ov_list(cr, sx + 10, by, sw - 20, bh, cols, cw, 8, 4);
			cairo_save(cr); cairo_rectangle(cr, sx + 11, by + 24, sw - 22, bh - 25); cairo_clip(cr);
			static const char *kn[7] = { "Critical", "Error", "Warning", "Information", "Verbose", "Audit Success", "Audit Failure" };
			double ry = by + 25;
			for (int k = 0; k < 7; k++) {
				struct ovsum o; summary_counts(k + 1, &o, NULL, -1);
				if (k == 4 && !o.c[3]) continue;                 /* Vista lists no Verbose */
				double cx = sx + 11; if (k) { cairo_set_source_rgb(cr, 0.3, 0.3, 0.3); cairo_set_line_width(cr, 1); cairo_rectangle(cr, cx + 4.5, ry + 4.5, 8, 8); cairo_stroke(cr); cairo_rectangle(cr, cx + 6, ry + 8, 5, 1); cairo_fill(cr); if (!ov_expand[k]) { cairo_rectangle(cr, cx + 8, ry + 6, 1, 5); cairo_fill(cr); } }
				text(cr, kn[k], cx + 18, ry + 2, cw[0] - 20, 0); cx += cw[0];
				text(cr, "-", cx + 6, ry + 2, 60, 0); cx += cw[1]; text(cr, "-", cx + 6, ry + 2, 60, 0); cx += cw[2]; text(cr, "-", cx + 6, ry + 2, 60, 0); cx += cw[3];
				for (int a = 0; a < 4; a++) { char b[32]; fmt_count(o.c[a], b, sizeof b); text(cr, b, cx, ry + 2, cw[4 + a] - 6, 2); cx += cw[4 + a]; }
				ry += 19;
				if (ov_expand[k]) for (int j = 0; j < n_ov_subs[k]; j++) {
					struct ovsub *sb = &ov_subs[k][j]; struct ovsum so; summary_counts(k + 1, &so, sb->src, sb->log);
					double c2 = sx + 11 + cw[0]; text(cr, "-", c2 + 6, ry + 2, 60, 0); c2 += cw[1]; text(cr, *sb->src ? sb->src : "-", c2 + 6, ry + 2, cw[2] - 10, 0); c2 += cw[2];
					text(cr, G_cur && sb->log < G_cur->nlogs ? G_cur->logs[sb->log].name : "", c2 + 6, ry + 2, cw[3] - 10, 0); c2 += cw[3];
					for (int a = 0; a < 4; a++) { char b[32]; fmt_count(so.c[a], b, sizeof b); text(cr, b, c2, ry + 2, cw[4 + a] - 6, 2); c2 += cw[4 + a]; }
					ry += 19;
				}
			}
			cairo_restore(cr); y = by + bh + 10;
		} else if (s == 2) {
			static const char *cols[4] = { "Name", "Description", "Modified", "Created" }; static const double cw0[4] = { 150, 150, 150, 150 }; double cw[4]; scale_cols(cw0, cw, 4, sw - 22);
			double bh = 150; ov_list(cr, sx + 10, by, sw - 20, bh, cols, cw, 4, 9);
			for (int i = 0; i < n_recent && i < 6; i++) { double ry = by + 26 + i * 19, cx = sx + 11; char b[64];
				text(cr, recent[i].name, cx + 6, ry, cw[0] - 10, 0); cx += cw[0]; text(cr, recent[i].desc, cx + 6, ry, cw[1] - 10, 0); cx += cw[1];
				fmt_time((int64_t)recent[i].mod * 1000000, b, sizeof b); text(cr, recent[i].mod ? b : "N/A", cx + 6, ry, cw[2] - 10, 0); cx += cw[2];
				fmt_time((int64_t)recent[i].created * 1000000, b, sizeof b); text(cr, recent[i].created ? b : "N/A", cx + 6, ry, cw[3] - 10, 0); }
			y = by + bh + 10;
		} else {
			static const char *cols[5] = { "Log Name", "Size (Current/Rotated)", "Modified", "Enabled", "Retention Policy" }; static const double cw0[5] = { 150, 140, 150, 75, 220 }; double cw[5]; scale_cols(cw0, cw, 5, sw - 22);
			struct gen *g = G_cur; int nl = g ? g->nlogs : 0; double bh = fmin(26 + nl * 19 + 4, 230);
			ov_list(cr, sx + 10, by, sw - 20, bh, cols, cw, 5, 9);
			cairo_save(cr); cairo_rectangle(cr, sx + 11, by + 24, sw - 22, bh - 25); cairo_clip(cr);
			for (int i = 0; i < nl; i++) { struct log *l = &g->logs[i]; double ry = by + 26 + i * 19, cx = sx + 11; char b[64], s1[32], s2[32];
				text(cr, l->name, cx + 6, ry, cw[0] - 10, 0); cx += cw[0];
				fmt_size(l->size, s1, sizeof s1); fmt_size(l->rotsize, s2, sizeof s2); snprintf(b, sizeof b, l->kind == LK_JOURNAL ? "journal" : "%s/%s", s1, s2); text(cr, b, cx + 6, ry, cw[1] - 10, 0); cx += cw[1];
				fmt_time((int64_t)l->mt * 1000000, b, sizeof b); text(cr, l->mt ? b : "N/A", cx + 6, ry, cw[2] - 10, 0); cx += cw[2];
				text(cr, "Enabled", cx + 6, ry, cw[3] - 10, 0); cx += cw[3];
				text(cr, l->kind == LK_JOURNAL ? "Overwrite events as needed (journald)" : l->saved ? "Saved log" : "Rotated as needed (oldest files first)", cx + 6, ry, cw[4] - 10, 0); }
			cairo_restore(cr); y = by + bh + 10;
		}
		ov_layout[s][1] = y - ov_layout[s][0];
		y += 1;
	}
	cairo_restore(cr);
}
static void draw_folder(cairo_t *cr) {                    /* a folder: its logs (Name, Type, Number of Events, Size) */
	band(cr, nodes[cur_node].label, NULL);
	double x = cx0(), w = cx1() - x, ly = BODY_Y + BAND_H + 1, lb = body_bot() - 3;
	sunken(cr, x, ly - 1, w, lb - ly + 2); rect(cr, x + 2, ly + 1, w - 4, lb - ly - 2, 1, 1, 1);
	static const char *cols[4] = { "Name", "Type", "Number of Events", "Size" }; static const double cw[4] = { 240, 120, 130, 120 };
	double cx = x + 5; for (int c = 0; c < 4; c++) { column_header(cr, cols[c], cx, ly + 4, cw[c], false, false, false, c >= 2 ? 2 : 0); cx += cw[c]; }
	column_header(cr, "", cx, ly + 4, fmax(0, x + w - 5 - cx), false, false, false, 0);
	double ry = ly + 4 + COLH + 1; int r = 0;
	for (int i = 0; i < n_nodes; i++) {
		if (nodes[i].parent != cur_node) continue;
		struct node *n = &nodes[i]; struct log *l = G_cur && n->log >= 0 ? &G_cur->logs[n->log] : NULL; char b[64];
		if (hover == H_FROW0 + i) ui_glass_hover(cr, x + 5, ry, w - 10, ROW, 0, 0);
		icon(cr, n->ic, x + 9, ry + 1); text(cr, n->label, x + 30, ry + 2, cw[0] - 30, 0); cx = x + 5 + cw[0];
		text(cr, n->kind == N_FOLDER ? "Folder" : n->kind == N_ADMIN ? "Custom View" : l && l->saved ? "Saved" : n->depth == 2 && nodes[n->parent].key[0] == 'w' ? "Administrative" : "Operational", cx + 6, ry + 2, cw[1] - 10, 0); cx += cw[1];
		if (l) { fmt_count(l->n, b, sizeof b); text(cr, b, cx, ry + 2, cw[2] - 6, 2); } cx += cw[2];
		if (l) { fmt_size(l->size + l->rotsize, b, sizeof b); text(cr, l->kind == LK_JOURNAL ? "" : b, cx, ry + 2, cw[3] - 6, 2); }
		ry += ROW; r++;
	}
}
static void draw_main(cairo_t *cr) {
	int W = M.w;
	ui_set_face(cr); cairo_paint(cr);
	/* the menu bar and the toolbar */
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, MENU_H);
	cairo_pattern_add_color_stop_rgb(g, 0, 254 / 255.0, 254 / 255.0, 1); cairo_pattern_add_color_stop_rgb(g, 0.4, 229 / 255.0, 234 / 255.0, 245 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.41, 211 / 255.0, 218 / 255.0, 237 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 211 / 255.0, 218 / 255.0, 237 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, 0, W, MENU_H); cairo_fill(cr); cairo_pattern_destroy(g);
	grey(cr, 0, MENU_H, W, 1, 180);
	g = cairo_pattern_create_linear(0, TB_Y, 0, 45);
	cairo_pattern_add_color_stop_rgb(g, 0, 244 / 255.0, 247 / 255.0, 252 / 255.0); cairo_pattern_add_color_stop_rgb(g, 0.05, 211 / 255.0, 218 / 255.0, 237 / 255.0); cairo_pattern_add_color_stop_rgb(g, 1, 225 / 255.0, 230 / 255.0, 246 / 255.0);
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, TB_Y, W, 45 - TB_Y); cairo_fill(cr); cairo_pattern_destroy(g);
	rect(cr, 0, 45, W, 1, 182 / 255.0, 188 / 255.0, 204 / 255.0);
	double x = 7;
	for (int i = 0; i < 4; i++) {
		char pl[32]; int tw = ui_text_width(ui_font, ui_strip_mn(menus[i], pl, sizeof pl)); menu_x[i] = x;
		if (hover == H_MENU0 + i) ui_glass_hover(cr, x - 2, 2, tw + 14, MENU_H - 3, 2, 0);
		ui_text_mn(cr, ui_font, menus[i], x + 5, 3, tw + 10, 0, 0, 0, 0, 1, false); x += tw + 21;
	}
	menu_x[4] = x;
	for (int k = 0; k < NTB; k++) {
		const struct tbtn *b = &tb[k]; bool en = true, pressed = false;
		if (b->act == TB_BACK) en = hist_pos > 0; else if (b->act == TB_FWD) en = hist_pos >= 0 && hist_pos < n_hist - 1;
		else if (b->act == TB_UP) en = cur_node > 0; else if (b->act == TB_TREE) pressed = show_tree; else if (b->act == TB_ACTPANE) pressed = show_actions;
		if (pressed || (en && hover == H_TB0 + k)) ui_glass_hover(cr, b->x - 3, TB_Y + 1, 22, 21, 2, pressed ? 1 : 0);
		icon(cr, en ? I_tb[b->img] : I_tbg[b->img], b->x, TB_Y + 4);
		if (b->sep_after) grey(cr, b->x + 23, TB_Y + 3, 1, 17, 166);
	}
	if (show_tree) draw_tree(cr);
	if (show_actions) draw_actions(cr);
	/* the center */
	if (cur_node >= 0 && cur_node < n_nodes) {
		struct node *n = &nodes[cur_node];
		if (n->kind == N_ROOT) draw_overview(cr);
		else if (n->kind == N_FOLDER) draw_folder(cr);
		else {
			char cnt[64], b[32]; fmt_count(n_rows, b, sizeof b); snprintf(cnt, sizeof cnt, "%s Events", b);
			struct log *l = G_cur && n->log >= 0 ? &G_cur->logs[n->log] : NULL;
			if (l && flt.on) { fmt_count(l->n, b, sizeof b); snprintf(cnt, sizeof cnt, "Number of events: %s", b); }
			band(cr, n->label, loading && !G_cur ? "Loading..." : cnt);
			if (flt.on) {
				double fx = cx0(); char ft[400], lv[96] = "";
				for (int k = 1; k < 6; k++) if (flt.lv[k]) { if (*lv) strcat(lv, ", "); strcat(lv, level_name(k)); }
				fmt_count(n_rows, b, sizeof b);
				snprintf(ft, sizeof ft, "Filtered: Log: %s; Source: %s; Levels: %s. Number of events: %s", n->label, flt.src, *lv ? lv : "All", b);
				rect(cr, fx, BODY_Y + BAND_H, cx1() - fx, 20, 1, 1, 225 / 255.0); grey(cr, fx, BODY_Y + BAND_H + 19, cx1() - fx, 1, 200);
				icon(cr, I_afilter, fx + 6, BODY_Y + BAND_H + 2); text(cr, ft, fx + 26, BODY_Y + BAND_H + 2, cx1() - fx - 30, 0);
			}
			draw_list(cr);
			if (show_preview) draw_preview(cr);
		}
	}
	/* the status bar */
	double bot = body_bot(); ui_set_face(cr); cairo_rectangle(cr, 0, bot, W, STATUS_H); cairo_fill(cr);
	grey(cr, 0, bot + 1, W, 1, 227); text(cr, status_text, 5, bot + 4, W - 10, 0);
}

/* ---------- hit testing ---------- */
static int tree_hit(void) {
	if (!show_tree || !inr(1, BODY_Y + 1, TREE_W - 2, body_bot() - BODY_Y - 2)) return -1;
	double y = BODY_Y + 3;
	for (int i = 0; i < n_nodes; i++) {
		if (!node_visible(i)) continue;
		if (py >= y && py < y + TROW) { double ix = 5 + nodes[i].depth * 19; if (node_has_children(i) && nodes[i].depth && px >= ix - 14 && px < ix - 2) return H_TRI0 + i; return H_TREE0 + i; }
		y += TROW;
	}
	return -1;
}
static int hit_main(void) {
	for (int i = 0; i < 4; i++) if (inr(menu_x[i] - 2, 1, menu_x[i + 1] - menu_x[i] - 4, MENU_H - 2)) return H_MENU0 + i;
	for (int k = 0; k < NTB; k++) if (inr(tb[k].x - 3, TB_Y + 1, 22, 21)) return H_TB0 + k;
	int t = tree_hit(); if (t >= 0) return t;
	if (show_actions && px >= cx1() + 3) {
		if (inr(cx1() + 3, BODY_Y + 21, M.w, 25)) return H_SEC0;
		if (sel_ev() && inr(cx1() + 3, section2_y(), M.w, 25)) return H_SEC0 + 1;
		struct aslot s[40]; int n = action_slots(s);
		for (int i = 0; i < n; i++) if (py >= s[i].y && py < s[i].y + 24) return H_ACT0 + s[i].sec * 40 + s[i].idx;
		return -1;
	}
	if (cur_node < 0 || px < cx0() || px >= cx1()) return -1;
	struct node *nd = &nodes[cur_node];
	if (nd->kind == N_ROOT) {
		for (int s = 0; s < 4; s++) if (inr(cx0() + 12, ov_layout[s][0], cx1() - cx0() - 24, 24)) return H_OVSEC0 + s;
		if (ov_open[1]) {                                   /* the ⊞ of each type */
			double ry = ov_layout[1][0] + 24 + 10 + 25; struct ovsum o;   /* as draw_overview walks it */
			for (int k = 0; k < 7; k++) { summary_counts(k + 1, &o, NULL, -1); if (k == 4 && !o.c[3]) continue;
				if (k && inr(cx0() + 12 + 11, ry, 16, 19)) return H_OVROW0 + k;
				ry += 19 + 19 * n_ov_subs[k] * ov_expand[k]; }
		}
		return -1;
	}
	if (nd->kind == N_FOLDER) {
		double ry = BODY_Y + BAND_H + 1 + 4 + COLH + 1;
		for (int i = 0; i < n_nodes; i++) if (nodes[i].parent == cur_node) { if (py >= ry && py < ry + ROW) return H_FROW0 + i; ry += ROW; }
		return -1;
	}
	double x = cx0(), w = cx1() - x, ly = list_top(), lb = list_bot(), hy = ly + 4;
	if (py >= ly && py < lb) {
		int nv = rows_vis(); bool sb = n_rows > nv;
		if (sb && px >= x + w - 19) return H_SCROLL;
		double cx = x + 5; for (int c = 0; c < 5; c++) { if (inr(cx, hy, col_w[c], COLH)) return H_COL0 + c; cx += col_w[c]; }
		if (py >= hy + COLH + 1) { int r = (int)((py - hy - COLH - 1) / ROW); if (top_row + r < n_rows) return H_ROW0 + top_row + r; }
		return -1;
	}
	if (show_preview && py >= body_bot() - PREV_H) {
		double y = body_bot() - PREV_H;
		if (inr(x + w - 27, y + 4, 18, 17)) return H_PREV_X;
		double tx = x + 13 + 2; double tw0 = ui_text_width(ui_font, "General") + 14, tw1 = ui_text_width(ui_font, "Details") + 14;
		if (inr(tx, y + 31, tw0, 20)) return H_PTAB0; if (inr(tx + tw0, y + 31, tw1, 20)) return H_PTAB0 + 1;
		if (prev_tab == 1) { double dx = x + 13 + 12, dy = y + 31 + 30; if (inr(dx, dy, 120, 18)) return H_EP_FRIENDLY; if (inr(dx + 128, dy, 100, 18)) return H_EP_XML; }
	}
	return -1;
}

/* ---------- Event Properties (632 x 410, as the real one), its arrows go up and down the list ---------- */
static void draw_ep(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr); struct ev *e = ep_ev; if (!e) return;
	double pw = EP.w - 22 - 50, ph = EP.h - 60;
	tabs2(cr, 11, 10, pw, ph, ep_tab, H_EP_TAB0);
	if (ep_tab == 0) {
		double mx = 26, my = 50, mw = pw - 30; sunken(cr, mx, my, mw, 112);
		cairo_save(cr); cairo_rectangle(cr, mx + 2, my + 2, mw - 4, 108); cairo_clip(cr); wrap(cr, ui_font, e->msg, mx + 3, my + 3, mw - 8, 15, 7, 0, 0, 0); cairo_restore(cr);
		draw_fields(cr, e, 26, 176, pw - 30);
	} else draw_details(cr, e, 24, 40, pw - 26, ph - 40, ep_view, H_EP_FRIENDLY);
	/* the arrows beside the page */
	for (int k = 0; k < 2; k++) {
		double bx = EP.w - 46, by = 175 + k * 36; bool en = k == 0 ? sel_row > 0 : sel_row < n_rows - 1;
		button(cr, H_EP_UP + k, "", bx, by, 24, 24, false, en);
		cairo_set_source_rgb(cr, en ? 0.1 : 0.6, en ? 0.1 : 0.6, en ? 0.1 : 0.6); cairo_new_path(cr);
		if (!k) { cairo_move_to(cr, bx + 12, by + 5); cairo_line_to(cr, bx + 19, by + 12); cairo_line_to(cr, bx + 15, by + 12); cairo_line_to(cr, bx + 15, by + 19); cairo_line_to(cr, bx + 9, by + 19); cairo_line_to(cr, bx + 9, by + 12); cairo_line_to(cr, bx + 5, by + 12); }
		else { cairo_move_to(cr, bx + 12, by + 19); cairo_line_to(cr, bx + 19, by + 12); cairo_line_to(cr, bx + 15, by + 12); cairo_line_to(cr, bx + 15, by + 5); cairo_line_to(cr, bx + 9, by + 5); cairo_line_to(cr, bx + 9, by + 12); cairo_line_to(cr, bx + 5, by + 12); }
		cairo_close_path(cr); cairo_fill(cr);
	}
	button(cr, H_EP_COPY, "Copy", 20, EP.h - 34, 73, 23, false, true);
	button(cr, H_EP_CLOSE, "Close", EP.w - 93, EP.h - 34, 73, 23, true, true);
}
static int hit_ep(void) {
	double tw0 = ui_text_width(ui_font, "General") + 14, tw1 = ui_text_width(ui_font, "Details") + 14;
	if (inr(13, 10, tw0, 20)) return H_EP_TAB0; if (inr(13 + tw0, 10, tw1, 20)) return H_EP_TAB0 + 1;
	for (int k = 0; k < 2; k++) if (inr(EP.w - 46, 175 + k * 36, 24, 24)) return H_EP_UP + k;
	if (inr(20, EP.h - 34, 73, 23)) return H_EP_COPY; if (inr(EP.w - 93, EP.h - 34, 73, 23)) return H_EP_CLOSE;
	if (ep_tab == 1) { if (inr(24, 40, 120, 18)) return H_EP_FRIENDLY; if (inr(24 + 128, 40, 100, 18)) return H_EP_XML; }
	return -1;
}

/* ---------- a one-line edit (Filter's sources and user, Find) ---------- */
struct edit { char s[128]; int cur; };
static struct edit ed_src, ed_user, ed_find; static struct edit *focus_ed;
static void draw_edit(cairo_t *cr, struct edit *e, double x, double y, double w, double h, const char *placeholder) {
	ui_list_box(cr, x, y, w, h);
	if (!e->s[0] && placeholder && focus_ed != e) { text(cr, placeholder, x + 4, y + (h - 15) / 2, w - 8, 0); return; }
	text(cr, e->s, x + 4, y + (h - 15) / 2, w - 8, 0);
	if (focus_ed == e) { char pre[128]; snprintf(pre, sizeof pre, "%.*s", e->cur, e->s); double cx = x + 4 + ui_text_width(ui_font, pre); grey(cr, cx, y + 3, 1, h - 6, ui_dark() ? 150 : 0); }
}
static bool edit_key(struct edit *e, xkb_keysym_t sym, const char *utf8, bool ctrl) {
	int n = strlen(e->s);
	if (sym == XKB_KEY_BackSpace) { if (ctrl) { e->s[0] = 0; e->cur = 0; } else if (e->cur > 0) { int k = e->cur - 1; while (k > 0 && (e->s[k] & 0xC0) == 0x80) k--; memmove(e->s + k, e->s + e->cur, n - e->cur + 1); e->cur = k; } return true; }
	if (sym == XKB_KEY_Delete) { if (e->cur < n) { int k = e->cur + 1; while (k < n && (e->s[k] & 0xC0) == 0x80) k++; memmove(e->s + e->cur, e->s + k, n - k + 1); } return true; }
	if (sym == XKB_KEY_Left) { if (e->cur > 0) { e->cur--; while (e->cur > 0 && (e->s[e->cur] & 0xC0) == 0x80) e->cur--; } return true; }
	if (sym == XKB_KEY_Right) { if (e->cur < n) { e->cur++; while (e->cur < n && (e->s[e->cur] & 0xC0) == 0x80) e->cur++; } return true; }
	if (sym == XKB_KEY_Home) { e->cur = 0; return true; }
	if (sym == XKB_KEY_End) { e->cur = n; return true; }
	if (ctrl && (sym == XKB_KEY_u || sym == XKB_KEY_U)) { e->s[0] = 0; e->cur = 0; return true; }
	if (ctrl) return false;
	if (utf8 && (unsigned char)utf8[0] >= 0x20 && utf8[0] != 0x7f) { int l = strlen(utf8); if (n + l < (int)sizeof e->s - 1) { memmove(e->s + e->cur + l, e->s + e->cur, n - e->cur + 1); memcpy(e->s + e->cur, utf8, l); e->cur += l; } return true; }
	return false;
}

/* ---------- Filter Current Log (548 x 370: the Filter tab, what fits Linux's logs) ---------- */
static struct filter fl_work; static bool fl_combo;
static const char *since_name(int s) { static const char *n[6] = { "Any time", "Last hour", "Last 12 hours", "Last 24 hours", "Last 7 days", "Last 30 days" }; return n[s]; }
static void draw_fl(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	ui_tab_page(cr, 10, 28, FL.w - 20, FL.h - 28 - 48);
	ui_tab_selected(cr, 10, 8, ui_text_width(ui_font, "Filter") + 18, 28); text(cr, "Filter", 19, 10, 60, 0);
	double lx = 28, vx = 136, vw = FL.w - vx - 30, y = 50;
	text(cr, "Logged:", lx, y + 3, 100, 0); ui_combo_frame(cr, vx, y, vw, 21, true, hover == H_FL_COMBO, fl_combo); text(cr, since_name(fl_work.since), vx + 5, y + 3, vw - 30, 0);
	y += 32; text(cr, "Event level:", lx, y, 100, 0);
	static const int ord[5] = { LV_CRIT, LV_WARN, LV_VERB, LV_ERR, LV_INFO }; static const double ox[5] = { 0, 128, 258, 0, 128 }, oy[5] = { 0, 0, 0, 29, 29 };
	for (int k = 0; k < 5; k++) { ui_checkbox(cr, vx + ox[k], y + oy[k] + 1, fl_work.lv[ord[k]], true, hover == H_FL_LV0 + k, false); text(cr, level_name(ord[k]), vx + ox[k] + 18, y + oy[k], 100, 0); }
	y += 62; ui_radio(cr, lx, y + 2, true, false, false, false); textc(cr, "By log", lx + 18, y, 80, 0, 0.55);
	text(cr, "Event logs:", vx - 30 > lx + 90 ? lx + 90 + 18 : vx, y, 90, 0);
	ui_combo_frame(cr, vx + 115, y - 2, vw - 115, 21, false, false, false); textc(cr, cur_node >= 0 ? nodes[cur_node].label : "", vx + 120, y + 1, vw - 150, 0, 0.55);
	y += 32; ui_radio(cr, lx, y + 2, false, false, false, false); textc(cr, "By source", lx + 18, y, 80, 0, 0.55);
	text(cr, "Event sources:", lx + 108, y, 100, 0); draw_edit(cr, &ed_src, vx + 115, y - 2, vw - 115, 21, NULL);
	y += 34; wrap(cr, ui_font, "Event sources: one or more, separated by commas, as the Source column shows them. User: a user name or its number.", lx, y, FL.w - 2 * lx, 15, 2, 0, 0, 0);
	y += 46; text(cr, "User:", lx, y + 3, 100, 0); draw_edit(cr, &ed_user, vx, y, vw, 21, "<All Users>");
	button(cr, H_FL_CLEAR, "Clear", FL.w - 30 - 73, FL.h - 48 - 34, 73, 23, false, true);
	button(cr, H_FL_OK, "OK", FL.w - 2 * 81 - 10, FL.h - 34, 73, 23, true, true);
	button(cr, H_FL_CANCEL, "Cancel", FL.w - 81 - 10, FL.h - 34, 73, 23, false, true);
	if (fl_combo) {
		double cy = 50 + 21; rect(cr, vx, cy, vw, 6 * 17 + 2, 1, 1, 1); cairo_set_source_rgb(cr, 0.39, 0.39, 0.39); cairo_set_line_width(cr, 1); cairo_rectangle(cr, vx + 0.5, cy + 0.5, vw - 1, 6 * 17 + 1); cairo_stroke(cr);
		for (int k = 0; k < 6; k++) { bool hl = hover == H_FL_ROW0 + k; if (hl) { ui_set_highlight(cr); cairo_rectangle(cr, vx + 1, cy + 1 + k * 17, vw - 2, 17); cairo_fill(cr); }
			ui_text(cr, ui_font, since_name(k), vx + 4, cy + 1 + k * 17, vw - 8, 0, hl, hl, hl, 1, false); }
	}
}
static int hit_fl(void) {
	double vx = 136, vw = FL.w - vx - 30;
	if (fl_combo) { for (int k = 0; k < 6; k++) if (inr(vx, 50 + 22 + k * 17, vw, 17)) return H_FL_ROW0 + k; return H_FL_COMBO; }
	if (inr(vx, 50, vw, 21)) return H_FL_COMBO;
	static const double ox[5] = { 0, 128, 258, 0, 128 }, oy[5] = { 0, 0, 0, 29, 29 };
	for (int k = 0; k < 5; k++) if (inr(vx + ox[k], 82 + oy[k] - 2, 110, 19)) return H_FL_LV0 + k;
	if (inr(vx + 115, 50 + 32 + 62 + 32 - 2, vw - 115, 21)) return H_FL_SRC;
	if (inr(vx, 50 + 32 + 62 + 32 + 34 + 46, vw, 21)) return H_FL_USER;
	if (inr(FL.w - 30 - 73, FL.h - 48 - 34, 73, 23)) return H_FL_CLEAR;
	if (inr(FL.w - 2 * 81 - 10, FL.h - 34, 73, 23)) return H_FL_OK;
	if (inr(FL.w - 81 - 10, FL.h - 34, 73, 23)) return H_FL_CANCEL;
	return -1;
}
/* ---------- Find (425 x 95) ---------- */
static void draw_fd(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	text(cr, "Find what:", 25, 20, 80, 0); draw_edit(cr, &ed_find, 113, 16, 197, 23, NULL);
	button(cr, H_FD_NEXT, "Find Next", 326, 16, 96, 23, true, ed_find.s[0] != 0);
	button(cr, H_FD_CANCEL, "Cancel", 326, 57, 96, 23, false, true);
}
static int hit_fd(void) { if (inr(113, 16, 197, 23)) return H_FD_EDIT; if (inr(326, 16, 96, 23)) return H_FD_NEXT; if (inr(326, 57, 96, 23)) return H_FD_CANCEL; return -1; }
/* ---------- Log Properties (646 x 520): the log's files ---------- */
static int lp_log = -1;
static void draw_lp(cairo_t *cr) {
	ui_set_face(cr); cairo_paint(cr);
	struct log *l = G_cur && lp_log >= 0 && lp_log < G_cur->nlogs ? &G_cur->logs[lp_log] : NULL; if (!l) return;
	ui_tab_page(cr, 10, 28, LP.w - 20, LP.h - 28 - 48);
	ui_tab_selected(cr, 10, 8, ui_text_width(ui_font, "General") + 18, 28); text(cr, "General", 19, 10, 70, 0);
	double lx = 30, vx = 156, vw = LP.w - vx - 40, y = 48; char b[160];
	const char *L[6] = { "Full Name:", "Log path:", "Log size:", "Created:", "Modified:", "Accessed:" };
	for (int k = 0; k < 6; k++) {
		text(cr, L[k], lx, y + k * 31 + 3, 120, 0);
		ui_list_box(cr, vx, y + k * 31, vw, 22); grey(cr, vx + 1, y + k * 31 + 1, vw - 2, 20, 240);
		switch (k) {
		case 0: snprintf(b, sizeof b, "%s", l->full); break;
		case 1: snprintf(b, sizeof b, "%s", l->path); break;
		case 2: { char s[32], c[32]; fmt_size(l->size, s, sizeof s); fmt_count(l->size, c, sizeof c); snprintf(b, sizeof b, l->kind == LK_JOURNAL ? "%s" : "%s (%s bytes)", l->kind == LK_JOURNAL ? "the journal" : s, c); break; }
		default: { time_t t = k == 3 ? l->ct : k == 4 ? l->mt : l->at; if (!t) snprintf(b, sizeof b, "N/A"); else { struct tm tm; localtime_r(&t, &tm); strftime(b, sizeof b, "%A %e %B %Y %H.%M.%S", &tm); } }
		}
		text(cr, b, vx + 4, y + k * 31 + 3, vw - 8, 0);
	}
	y += 6 * 31 + 14;
	ui_checkbox(cr, lx, y + 1, true, false, false, false); textc(cr, "Enable logging", lx + 18, y, 200, 0, 0.55);
	y += 30;
	char rot[200], rs[32]; fmt_size(l->rotsize, rs, sizeof rs);
	if (l->kind == LK_JOURNAL) snprintf(rot, sizeof rot, "journald keeps the journal within its size limits (journald.conf: SystemMaxUse).");
	else if (l->nrot) snprintf(rot, sizeof rot, "Older events: %d rotated file%s, %s. logrotate (or the syslog daemon) rotates the log; the oldest files go first.", l->nrot, l->nrot == 1 ? "" : "s", rs);
	else snprintf(rot, sizeof rot, "This log has no rotated files.");
	wrap(cr, ui_font, rot, lx, y, LP.w - 2 * lx, 15, 3, 0, 0, 0);
	button(cr, H_LP_OK, "OK", LP.w - 83, LP.h - 34, 73, 23, true, true);
}
static void draw_er(cairo_t *cr);
static char er_text[1024];
static void draw_er(cairo_t *cr) {
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
	ui_set_face(cr); cairo_rectangle(cr, 0, ER.h - 42, ER.w, 42); cairo_fill(cr);
	cairo_surface_t *ic = ui_icon_or_app("dialog-information", 32); icon(cr, ic, 12, 14);
	wrap(cr, ui_font, er_text, 54, 14, ER.w - 66, 15, 8, 0, 0, 0);
	button(cr, H_ER_OK, "OK", ER.w - 86, ER.h - 32, 75, 23, true, true);
}
static void message(const char *title, const char *t) { snprintf(er_text, sizeof er_text, "%s", t); win_open(&ER, title, 420, 150, true, &M); }

/* ---------- actions ---------- */
static void select_node(int i, bool record) {
	if (i < 0 || i >= n_nodes) return;
	if (i != cur_node) { flt.on = false; memset(&flt, 0, sizeof flt); }
	cur_node = i; center_scroll = 0; build_rows(); push_recent();
	if (record) { if (hist_pos < n_hist - 1) n_hist = hist_pos + 1; if (n_hist == 64) { memmove(hist, hist + 1, 63 * sizeof *hist); n_hist--; } hist[n_hist++] = i; hist_pos = n_hist - 1; }
}
static void ensure_visible(void) { int nv = rows_vis(); if (sel_row < top_row) top_row = sel_row; if (sel_row >= top_row + nv) top_row = sel_row - nv + 1; if (top_row < 0) top_row = 0; }
static void spawn_cmd(const char *const av[]) {
	pid_t p = fork();
	if (p == 0) { setsid(); if (fork()) _exit(0); int fd = open("/dev/null", O_RDWR); if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); } execvp(av[0], (char *const *)av); _exit(127); }
	if (p > 0) waitpid(p, NULL, 0);
}
static bool ask_file(bool save, const char *title, const char *name, char *out, size_t n) {   /* wayhorn-dialog's file box */
	char nm[600]; snprintf(nm, sizeof nm, "--filename=%s/%s", getenv("HOME") ? getenv("HOME") : "/tmp", name);
	char *av[10] = { "wayhorn-dialog", "--file-selection", "--title", (char *)title, NULL }; int k = 4;
	if (save) { av[k++] = "--save"; av[k++] = "--confirm-overwrite"; av[k++] = nm; }
	size_t len; char *r = run_read(av, &len); if (!r) return false;
	r[strcspn(r, "\n")] = 0; snprintf(out, n, "%s", r); free(r); return out[0] != 0;
}
static void event_text(const struct ev *e, FILE *f) {
	char t[96]; fmt_time(e->t, t, sizeof t); struct gen *g = G_cur;
	fprintf(f, "Log Name:      %s\nSource:        %s\nDate:          %s\n", g && e->log >= 0 ? g->logs[e->log].name : "", e->src, t);
	if (e->pid) fprintf(f, "Process ID:    %d\n", e->pid);
	fprintf(f, "Task Category: %s\nLevel:         %s\nKeywords:      %s\nComputer:      %s\nDescription:\n%s\n", category(e), e->lvl ? level_name(e->lvl) : "", kw_name(e->kw), e->host && *e->host ? e->host : hostname, e->msg);
}
static void copy_event(const struct ev *e) {
	if (!e) return; int fd[2]; if (pipe(fd)) return;
	pid_t c = fork(); if (c == 0) { dup2(fd[0], 0); close(fd[0]); close(fd[1]); int nf = open("/dev/null", O_RDWR); if (nf >= 0) { dup2(nf, 1); dup2(nf, 2); } execlp("wl-copy", "wl-copy", (char *)NULL); _exit(127); }
	close(fd[0]); FILE *f = fdopen(fd[1], "w"); if (f) { event_text(e, f); fclose(f); } else close(fd[1]);
	if (c > 0) waitpid(c, NULL, WNOHANG);
}
static void save_events(bool selected_only) {               /* Text (Tab delimited), or CSV for a .csv name */
	if (!n_rows) return; char path[1024];
	if (!ask_file(true, selected_only ? "Save Selected Events" : "Save As", "events.txt", path, sizeof path)) return;
	FILE *f = fopen(path, "w"); if (!f) { message("Event Viewer", "Wayhorn could not write the file."); return; }
	bool csv = ends_with(path, ".csv"); const char *s = csv ? "," : "\t";
	fprintf(f, "%s%sDate and Time%sSource%sProcess ID%sTask Category%sDescription\n", rows_sec ? "Keywords" : "Level", s, s, s, s, s);
	for (int i = 0; i < n_rows; i++) {
		if (selected_only && i != sel_row) continue;
		struct ev *e = rows[i]; char t[96]; fmt_time(e->t, t, sizeof t);
		if (csv) { fprintf(f, "%s,%s,\"%s\",%d,\"%s\",\"", rows_sec ? kw_name(e->kw) : level_name(e->lvl), t, e->src, e->pid, category(e)); for (const char *c = e->msg; *c; c++) { if (*c == '"') fputc('"', f); fputc(*c, f); } fprintf(f, "\"\n"); }
		else fprintf(f, "%s\t%s\t%s\t%d\t%s\t%s\n", rows_sec ? kw_name(e->kw) : level_name(e->lvl), t, e->src, e->pid, category(e), e->msg);
	}
	fclose(f);
}
static void open_saved_log(void) {
	char p[1024]; if (!ask_file(false, "Open Saved Log", "", p, sizeof p)) return;
	if (n_saved < 8) { snprintf(saved_paths[n_saved++], 600, "%s", p); open_saved = true; start_load(); }
}
static void open_ep(void) { struct ev *e = sel_ev(); if (!e) return; ep_ev = e; char t[200], et[160]; event_title(e, et, sizeof et); snprintf(t, sizeof t, "Event Properties - %s", et); win_open(&EP, t, 632, 410, true, &M); }
static void open_filter(void) {
	if (!is_list_view()) return; fl_work = flt; fl_combo = false;
	snprintf(ed_src.s, sizeof ed_src.s, "%s", flt.src); ed_src.cur = strlen(ed_src.s); snprintf(ed_user.s, sizeof ed_user.s, "%s", flt.user); ed_user.cur = strlen(ed_user.s);
	focus_ed = NULL; win_open(&FL, "Filter Current Log", 548, 370, true, &M);
}
static void apply_filter(void) {
	flt = fl_work; snprintf(flt.src, sizeof flt.src, "%s", ed_src.s); snprintf(flt.user, sizeof flt.user, "%s", ed_user.s);
	bool any = flt.since || flt.src[0] || flt.user[0]; for (int k = 1; k < 6; k++) any |= flt.lv[k];
	flt.on = any; build_rows();
}
static void find_next(void) {
	if (!ed_find.s[0] || !n_rows) return;
	for (int k = 1; k <= n_rows; k++) {
		int i = (sel_row + k) % n_rows; struct ev *e = rows[i];
		if (strcasestr(e->msg, ed_find.s) || strcasestr(e->src, ed_find.s)) { sel_row = i; ensure_visible(); return; }
	}
	message("Event Viewer", "Event Viewer has searched all the events of this view: there are no other matches.");
}
static void open_lp(void) { if (cur_node < 0 || nodes[cur_node].kind != N_LOG || nodes[cur_node].log < 0) return; lp_log = nodes[cur_node].log; char t[200]; snprintf(t, sizeof t, "Log Properties - %s", nodes[cur_node].label); win_open(&LP, t, 646, 440, true, &M); }
static void refresh(void) { start_load(); }
static void open_pop(int menu, int ax, int ay, int aw, int ah, bool side);
static void do_action(int a) {
	switch (a) {
	case A_EXIT: G.running = false; break;
	case A_OPEN: open_saved_log(); break;
	case A_FILTER: open_filter(); break;
	case A_CLEARFILTER: memset(&flt, 0, sizeof flt); build_rows(); break;
	case A_PROPS: open_lp(); break;
	case A_FIND: if (is_list_view()) { focus_ed = &ed_find; win_open(&FD, "Find", 432, 95, true, &M); } break;
	case A_SAVE: save_events(false); break;
	case A_SAVESEL: save_events(true); break;
	case A_REFRESH: refresh(); break;
	case A_EVPROPS: open_ep(); break;
	case A_COPYTEXT: copy_event(sel_ev()); break;
	case A_PREVIEW: show_preview = !show_preview; break;
	case A_HELPTOPICS: { const char *av[] = { "wayhorn-help", "Event Viewer", NULL }; spawn_cmd(av); break; }
	case A_ABOUT: message("About Event Viewer", "Wayhorn Event Viewer\n\nA recreation of Windows Vista's Event Viewer for this computer's logs: journald's, or the syslog files in /var/log, and the package manager's."); break;
	default: break;
	}
}

/* ---------- menus: xdg popups ---------- */
struct mitem { const char *label; int act; bool sep_before, enabled, bold, check; };
struct pop { struct wl_surface *surf; struct xdg_surface *xs; struct xdg_popup *xp; struct mitem items[20]; int n, w, h, hov; bool configured; };
static struct pop pop; static bool pop_open; static int open_menu = -1;
static bool press_in_list_hint(void); static bool list_focus_hint(void);
#define ITEM_H 22
enum { MN_FILE, MN_ACTION, MN_VIEW, MN_HELP, MN_CTX_EVENT = 9, MN_CTX_NODE, MN_SUB_VIEW, MN_SUB_HELP, MN_SUB_COPY };
static int build(int menu, struct mitem *it) {
	int n = 0; bool lv = is_list_view(), ev = sel_ev() != NULL, log = cur_node >= 0 && nodes[cur_node].kind == N_LOG;
#define IT(...) it[n++] = (struct mitem){ __VA_ARGS__ }
	switch (menu) {
	case MN_FILE: IT("&Open Saved Log...", A_OPEN, 0, 1, 0, 0); IT("Save Events &As...", A_SAVE, 0, lv, 0, 0); IT("E&xit", A_EXIT, 1, 1, 0, 0); break;
	case MN_ACTION:
		if (ev && press_in_list_hint()) { IT("&Event Properties", A_EVPROPS, 0, 1, 0, 0); IT("&Copy Details as Text", A_COPYTEXT, 0, 1, 0, 0); IT("Save Selected E&vents...", A_SAVESEL, 0, 1, 0, 0); IT("&Refresh", A_REFRESH, 1, 1, 0, 0); IT("&Help", A_HELPTOPICS, 1, 1, 0, 0); break; }
		IT("&Open Saved Log...", A_OPEN, 0, 1, 0, 0);
		if (lv) { IT("&Filter Current Log...", A_FILTER, 1, 1, 0, 0); if (flt.on) IT("Clear Filte&r", A_CLEARFILTER, 0, 1, 0, 0); IT("&Properties", A_PROPS, 0, log, 0, 0); IT("F&ind...", A_FIND, 0, 1, 0, 0); IT("Save &Events As...", A_SAVE, 0, 1, 0, 0); }
		IT("&Refresh", A_REFRESH, 1, 1, 0, 0); IT("&Help", A_HELPTOPICS, 1, 1, 0, 0); break;
	case MN_VIEW: IT("&Preview Pane", A_PREVIEW, 0, lv, 0, show_preview); IT("Customi&ze...", A_NONE, 1, 0, 0, 0); break;
	case MN_HELP: case MN_SUB_HELP: IT("&Help Topics", A_HELPTOPICS, 0, 1, 0, 0); IT("&About Event Viewer...", A_ABOUT, 1, 1, 0, 0); break;
	case MN_SUB_VIEW: IT("&Preview Pane", A_PREVIEW, 0, lv, 0, show_preview); break;
	case MN_SUB_COPY: IT("&Copy Details as Text", A_COPYTEXT, 0, ev, 0, 0); break;
	case MN_CTX_EVENT: IT("&Event Properties", A_EVPROPS, 0, 1, 1, 0); IT("&Copy Details as Text", A_COPYTEXT, 0, 1, 0, 0); IT("Save Selected E&vents...", A_SAVESEL, 0, 1, 0, 0); IT("&Refresh", A_REFRESH, 1, 1, 0, 0); IT("&Help", A_HELPTOPICS, 1, 1, 0, 0); break;
	case MN_CTX_NODE: IT("&Open Saved Log...", A_OPEN, 0, 1, 0, 0);
		if (lv) { IT("&Filter Current Log...", A_FILTER, 1, 1, 0, 0); IT("&Properties", A_PROPS, 0, log, 0, 0); IT("F&ind...", A_FIND, 0, 1, 0, 0); IT("Save &Events As...", A_SAVE, 0, 1, 0, 0); }
		IT("&Refresh", A_REFRESH, 1, 1, 0, 0); IT("&Help", A_HELPTOPICS, 1, 1, 0, 0); break;
	}
#undef IT
	return n;
}
static double row_y(const struct pop *p, int i) { double y = 3; for (int k = 0; k <= i; k++) y += (k ? ITEM_H : 0) + (k && p->items[k].sep_before ? 8 : 0); return y; }
static void paint_pop(struct pop *p) {
	if (!p->configured) return;
	int w = p->w, h = p->h, stride = w * 4; size_t size = (size_t)stride * h;
	int fd = memfd_create("wayhorn-eventvwr-menu", MFD_CLOEXEC); if (fd < 0 || ftruncate(fd, size) < 0) { if (fd >= 0) close(fd); return; }
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size); struct wl_buffer *wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool); close(fd);
	struct buf *bf = calloc(1, sizeof *bf); bf->data = data; bf->size = size; wl_buffer_add_listener(wb, &buffer_listener, bf);
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride); cairo_t *cr = cairo_create(cs);
	cairo_set_source_rgb(cr, 0.59, 0.59, 0.59); cairo_paint(cr); ui_set_face(cr); cairo_rectangle(cr, 1, 1, w - 2, h - 2); cairo_fill(cr);
	grey(cr, 28, 1, 1, h - 2, 227);
	for (int i = 0; i < p->n; i++) {
		struct mitem *m = &p->items[i]; double y = row_y(p, i);
		if (m->sep_before) grey(cr, 30, y - 5, w - 34, 1, 220);
		if (i == p->hov && m->enabled) ui_glass_hover(cr, 3, y, w - 6, ITEM_H, 3, 0);
		if (m->check) { cairo_set_source_rgb(cr, 0.10, 0.14, 0.48); cairo_set_line_width(cr, 1.6); cairo_move_to(cr, 10, y + 11); cairo_line_to(cr, 13, y + 14); cairo_line_to(cr, 19, y + 7); cairo_stroke(cr); }
		double tc = m->enabled ? 0 : 0.54; ui_text_mn(cr, m->bold ? ui_font_bold : ui_font, m->label, 36, y + 3, w - 50, 0, tc, tc, tc, 1, false);
	}
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	wl_surface_attach(p->surf, wb, 0, 0); wl_surface_damage_buffer(p->surf, 0, 0, w, h); wl_surface_commit(p->surf);
}
static void close_pop(void) { if (!pop_open) return; xdg_popup_destroy(pop.xp); xdg_surface_destroy(pop.xs); wl_surface_destroy(pop.surf); pop_open = false; open_menu = -1; if (ptr_surf == pop.surf) ptr_surf = NULL; }
static void popup_configure(void *d, struct xdg_popup *x, int32_t a, int32_t b, int32_t c, int32_t e) { (void)d; (void)x; (void)a; (void)b; (void)c; (void)e; }
static void popup_done(void *d, struct xdg_popup *x) { (void)d; (void)x; close_pop(); redraw(); }
static const struct xdg_popup_listener popup_listener = { .configure = popup_configure, .popup_done = popup_done };
static void pxs_configure(void *d, struct xdg_surface *xs, uint32_t serial) { struct pop *p = d; xdg_surface_ack_configure(xs, serial); p->configured = true; paint_pop(p); }
static const struct xdg_surface_listener pxs_listener = { pxs_configure };
static bool menu_from_list;                              /* the Action menu speaks of the event when the list had the focus */
static bool press_in_list_hint(void) { return menu_from_list; }
static void open_pop(int menu, int ax, int ay, int aw, int ah, bool side) {
	close_pop(); memset(&pop, 0, sizeof pop);
	pop.n = build(menu, pop.items); if (!pop.n) return;
	int mw = 120; for (int i = 0; i < pop.n; i++) { char pl[96]; int t = ui_text_width(ui_font_bold, ui_strip_mn(pop.items[i].label, pl, sizeof pl)); if (t + 66 > mw) mw = t + 66; }
	pop.w = mw; pop.h = (int)(row_y(&pop, pop.n - 1) + ITEM_H + 3); pop.hov = -1;
	pop.surf = wl_compositor_create_surface(G.compositor); pop.xs = xdg_wm_base_get_xdg_surface(G.wm, pop.surf); xdg_surface_add_listener(pop.xs, &pxs_listener, &pop);
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(G.wm);
	xdg_positioner_set_size(pos, pop.w, pop.h); xdg_positioner_set_anchor_rect(pos, ax, ay, aw > 0 ? aw : 1, ah > 0 ? ah : 1);
	if (side) { xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_TOP_LEFT); xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_LEFT); xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y); }
	else { xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT); xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
		xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y); }
	pop.xp = xdg_surface_get_popup(pop.xs, M.xs, pos); xdg_positioner_destroy(pos);
	xdg_popup_add_listener(pop.xp, &popup_listener, NULL); xdg_popup_grab(pop.xp, G.seat, last_serial);
	wl_surface_commit(pop.surf); pop_open = true; open_menu = menu;
}
static void menu_bar(int m) { menu_from_list = is_list_view() && sel_ev() != NULL && list_focus_hint(); open_pop(m, (int)menu_x[m] - 2, 1, 40, MENU_H - 2, false); }

/* ---------- input ---------- */
static bool list_focus;                                 /* the list (not the tree) had the last click */
static bool list_focus_hint(void) { return list_focus; }
static struct xkb_context *xkb_ctx; static struct xkb_keymap *xkb_map; static struct xkb_state *xkb_st;
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	(void)d; (void)k;
	if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) { if (xkb_st) xkb_state_unref(xkb_st); if (xkb_map) xkb_keymap_unref(xkb_map);
			xkb_map = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0); xkb_st = xkb_state_new(xkb_map); munmap(map, size); } }
	close(fd);
}
static struct wl_surface *kb_surf;
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) { (void)d; (void)k; (void)keys; last_serial = s; kb_surf = sf; if (getenv("WAYHORN_EVENTVWR_DEBUG")) fprintf(stderr, "kb enter %s\n", sf == M.s ? "main" : sf == FL.s ? "filter" : sf == EP.s ? "props" : "other"); }
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { kr_stop(); (void)d; (void)k; (void)s; (void)sf; }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) { (void)d; (void)k; (void)s; if (xkb_st) xkb_state_update_mask(xkb_st, dep, lat, lock, 0, 0, grp); }
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t del) { (void)d; (void)k; kr_info(r, del); }
static void move_sel(int to) { if (!n_rows) return; if (to < 0) to = 0; if (to >= n_rows) to = n_rows - 1; sel_row = to; ensure_visible(); if (EP.open) ep_ev = rows[sel_row]; }
static void tree_move(int dir) {
	int i = cur_node;
	for (;;) { i += dir; if (i < 0 || i >= n_nodes) return; if (node_visible(i)) break; }
	select_node(i, true);
}
static void key_one(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)time; last_serial = serial;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !xkb_st) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	char utf8[16] = ""; xkb_state_key_get_utf8(xkb_st, key + 8, utf8, sizeof utf8);
	bool alt = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;
	bool ctrl = xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
	if (kb_surf == ER.s && ER.open) { if (sym == XKB_KEY_Return || sym == XKB_KEY_Escape) win_close(&ER); redraw(); return; }
	if (kb_surf == FD.s && FD.open) {
		if (sym == XKB_KEY_Escape) win_close(&FD); else if (sym == XKB_KEY_Return) find_next(); else edit_key(&ed_find, sym, utf8, ctrl);
		redraw(); return;
	}
	if (kb_surf == FL.s && FL.open) {
		if (sym == XKB_KEY_Escape) { if (fl_combo) fl_combo = false; else win_close(&FL); }
		else if (sym == XKB_KEY_Return) { if (fl_combo) fl_combo = false; else { apply_filter(); win_close(&FL); } }
		else if (focus_ed) edit_key(focus_ed, sym, utf8, ctrl);
		redraw(); return;
	}
	if (kb_surf == LP.s && LP.open) { if (sym == XKB_KEY_Return || sym == XKB_KEY_Escape) win_close(&LP); redraw(); return; }
	if (kb_surf == EP.s && EP.open) {
		if (sym == XKB_KEY_Escape || sym == XKB_KEY_Return) win_close(&EP);
		else if (sym == XKB_KEY_Up) move_sel(sel_row - 1); else if (sym == XKB_KEY_Down) move_sel(sel_row + 1);
		else if (sym == XKB_KEY_Tab && ctrl) ep_tab ^= 1;
		redraw(); return;
	}
	if (pop_open) { if (sym == XKB_KEY_Escape) close_pop(); redraw(); return; }
	if (alt && (sym == XKB_KEY_f || sym == XKB_KEY_F)) menu_bar(MN_FILE);
	else if (alt && (sym == XKB_KEY_a || sym == XKB_KEY_A)) menu_bar(MN_ACTION);
	else if (alt && (sym == XKB_KEY_v || sym == XKB_KEY_V)) menu_bar(MN_VIEW);
	else if (alt && (sym == XKB_KEY_h || sym == XKB_KEY_H)) menu_bar(MN_HELP);
	else if (alt && sym == XKB_KEY_Left) { if (hist_pos > 0) select_node(hist[--hist_pos], false); }
	else if (alt && sym == XKB_KEY_Right) { if (hist_pos < n_hist - 1) select_node(hist[++hist_pos], false); }
	else if (sym == XKB_KEY_F4 && alt) G.running = false;
	else if (sym == XKB_KEY_F5) refresh();
	else if (ctrl && (sym == XKB_KEY_f || sym == XKB_KEY_F)) do_action(A_FIND);
	else if (ctrl && (sym == XKB_KEY_c || sym == XKB_KEY_C)) copy_event(sel_ev());
	else if (sym == XKB_KEY_Tab) list_focus = is_list_view() ? !list_focus : false;
	else if (list_focus && is_list_view()) {
		if (sym == XKB_KEY_Down) move_sel(sel_row + 1); else if (sym == XKB_KEY_Up) move_sel(sel_row - 1);
		else if (sym == XKB_KEY_Next) move_sel(sel_row + rows_vis()); else if (sym == XKB_KEY_Prior) move_sel(sel_row - rows_vis());
		else if (sym == XKB_KEY_Home) move_sel(0); else if (sym == XKB_KEY_End) move_sel(n_rows - 1);
		else if (sym == XKB_KEY_Return) open_ep();
		else if (sym == XKB_KEY_Menu) { double y = list_top() + 4 + COLH + 1 + (sel_row - top_row) * ROW; open_pop(MN_CTX_EVENT, (int)cx0() + 60, (int)y, 1, ROW, false); }
	} else {
		if (sym == XKB_KEY_Down) tree_move(1); else if (sym == XKB_KEY_Up) tree_move(-1);
		else if (sym == XKB_KEY_Right) { if (node_has_children(cur_node) && !nodes[cur_node].open) { nodes[cur_node].open = true; remember_open(); } else tree_move(1); }
		else if (sym == XKB_KEY_Left) { if (node_has_children(cur_node) && nodes[cur_node].open && cur_node) { nodes[cur_node].open = false; remember_open(); } else if (nodes[cur_node].parent >= 0) select_node(nodes[cur_node].parent, true); }
		else if (sym == XKB_KEY_Return && node_has_children(cur_node)) { nodes[cur_node].open = !nodes[cur_node].open; remember_open(); }
		else if (sym == XKB_KEY_Menu) open_pop(MN_CTX_NODE, 40, BODY_Y + 20, 1, 1, false);
	}
	redraw();
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	key_one(d, k, serial, time, key, state);
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) kr_up(key); else if (true) kr_press(xkb_map, xkb_st, key); else kr_stop();
}
static void key_again(void) { uint32_t k = kr_due(); if (k && (true)) key_one(NULL, NULL, 0, 0, k, WL_KEYBOARD_KEY_STATE_PRESSED); else if (k) kr_stop(); }      /* held down, in a text box */
static const struct wl_keyboard_listener kb_listener = { .keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_mods, .repeat_info = kb_repeat };
static int hit_any(void) {
	if (ptr_surf == M.s) return hit_main();
	if (ptr_surf == EP.s) return hit_ep();
	if (ptr_surf == FL.s) return hit_fl();
	if (ptr_surf == FD.s) return hit_fd();
	if (ptr_surf == LP.s) return inr(LP.w - 83, LP.h - 34, 73, 23) ? H_LP_OK : -1;
	if (ptr_surf == ER.s) return inr(ER.w - 86, ER.h - 32, 75, 23) ? H_ER_OK : -1;
	return -1;
}
static void status_for(int h) {
	status_text[0] = 0;
	if (h >= H_ACT0 && h < H_ACT0 + 80) {
		struct aitem it[16]; int sec = (h - H_ACT0) / 40, i = (h - H_ACT0) % 40; int n = sec ? event_actions(it) : node_actions(it);
		if (i < n) { int a = it[i].act;
			const char *s = a == A_OPEN ? "Opens a saved log file." : a == A_FILTER ? "Filters the events of the current log." : a == A_PROPS ? "Opens the properties of the current log." :
				a == A_FIND ? "Finds events matching the given string." : a == A_SAVE ? "Saves the events of the current view to a file." : a == A_REFRESH ? "Reads the logs again." :
				a == A_EVPROPS ? "Opens the properties of the selected event." : a == A_SAVESEL ? "Saves the selected event to a file." : NULL;
			if (s) snprintf(status_text, sizeof status_text, "%s", s); }
	}
}
static void pop_hover_at(double y) {
	int row = -1; for (int i = 0; i < pop.n; i++) { double ry = row_y(&pop, i); if (y >= ry && y < ry + ITEM_H) row = i; }
	if (row != pop.hov) { pop.hov = row; paint_pop(&pop); }
}
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; last_serial = s; ptr_surf = sf; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y); if (pop_open && sf == pop.surf) pop_hover_at(py); else { hover = hit_any(); redraw(); } }
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) { (void)d; (void)p; (void)s; if (sf == ptr_surf) ptr_surf = NULL; hover = -1; redraw(); }
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)p; (void)t; px = wl_fixed_to_double(x); py = wl_fixed_to_double(y);
	if (pop_open && ptr_surf == pop.surf) { pop_hover_at(py); return; }
	int h = hit_any();
	if (pop_open && open_menu >= 0 && open_menu < 4 && h >= H_MENU0 && h < H_MENU0 + 4 && h - H_MENU0 != open_menu) menu_bar(h - H_MENU0);
	if (h != hover) { hover = h; status_for(h); redraw(); }
}
static double last_click; static int last_click_id = -1;
static bool dbl(int id) { double now = now_ms_d(); bool r = id == last_click_id && now - last_click < ui_double_click_ms(); last_click = now; last_click_id = r ? -1 : id; return r; }
static void action_click(int h) {
	struct aitem it[16]; int sec = (h - H_ACT0) / 40, i = (h - H_ACT0) % 40; int n = sec ? event_actions(it) : node_actions(it); if (i >= n) return;
	struct aslot s[40]; int ns = action_slots(s); double y = 0; for (int k = 0; k < ns; k++) if (s[k].sec == sec && s[k].idx == i) y = s[k].y;
	if (it[i].sub) { int m = it[i].act == A_VIEW ? MN_SUB_VIEW : it[i].act == A_COPY ? MN_SUB_COPY : MN_SUB_HELP; open_pop(m, (int)cx1() + 3, (int)y, 1, 24, true); return; }
	do_action(it[i].act);
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)t; last_serial = serial;
	bool down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (pop_open && ptr_surf == pop.surf) {
		if (!down && pop.hov >= 0 && pop.items[pop.hov].enabled) { int a = pop.items[pop.hov].act; close_pop(); do_action(a); redraw(); }
		return;
	}
	mouse_down = down && button == BTN_LEFT;
	int h = hit_any();
	if (button == BTN_RIGHT && down && ptr_surf == M.s) {
		if (h >= H_ROW0) { sel_row = h - H_ROW0; list_focus = true; redraw(); open_pop(MN_CTX_EVENT, (int)px, (int)py, 1, 1, false); }
		else if (h >= H_TREE0 && h < H_TREE0 + 100) { select_node(h - H_TREE0, true); list_focus = false; redraw(); open_pop(MN_CTX_NODE, (int)px, (int)py, 1, 1, false); }
		return;
	}
	if (button == BTN_SIDE && down) { if (hist_pos > 0) select_node(hist[--hist_pos], false); redraw(); return; }
	if (button == BTN_EXTRA && down) { if (hist_pos < n_hist - 1) select_node(hist[++hist_pos], false); redraw(); return; }
	if (button != BTN_LEFT) return;
	if (down) {
		press = h;
		if (ptr_surf == M.s) {
			if (h >= H_MENU0 && h < H_MENU0 + 4) { int m = h - H_MENU0; if (open_menu == m) close_pop(); else menu_bar(m); press = -1; }
			else if (h >= H_TRI0 && h < H_TRI0 + 100) { nodes[h - H_TRI0].open = !nodes[h - H_TRI0].open; remember_open(); press = -1; }
			else if (h >= H_TREE0 && h < H_TREE0 + 100) { int i = h - H_TREE0; list_focus = false; if (dbl(h) && node_has_children(i)) { nodes[i].open = !nodes[i].open; remember_open(); } else select_node(i, true); press = -1; }
			else if (h >= H_ROW0) { int r = h - H_ROW0; list_focus = true; sel_row = r; if (dbl(h)) open_ep(); else if (EP.open) ep_ev = rows[r]; press = -1; }
			else if (h >= H_FROW0 && h < H_FROW0 + 100) { if (dbl(h)) select_node(h - H_FROW0, true); press = -1; }
			else if (h >= H_COL0 && h < H_COL0 + 5) { int c = h - H_COL0; if (sort_col == c) sort_asc = !sort_asc; else { sort_col = c; sort_asc = c != 1 ? true : false; }
				struct ev *keep = sel_ev(); if (n_rows) qsort(rows, n_rows, sizeof *rows, row_cmp); for (int i = 0; i < n_rows; i++) if (rows[i] == keep) sel_row = i; ensure_visible(); press = -1; }
			else if (h == H_SCROLL) { int nv = rows_vis(); double mid = (list_top() + list_bot()) / 2; top_row += py < mid ? -nv : nv; if (top_row > n_rows - nv) top_row = n_rows - nv; if (top_row < 0) top_row = 0; press = -1; }
			else if (h == H_SEC0 || h == H_SEC0 + 1) { act_open[h - H_SEC0] = !act_open[h - H_SEC0]; press = -1; }
			else if (h >= H_OVSEC0 && h < H_OVSEC0 + 4) { ov_open[h - H_OVSEC0] = !ov_open[h - H_OVSEC0]; press = -1; }
			else if (h >= H_OVROW0 && h < H_OVROW0 + 7) { ov_expand[h - H_OVROW0] = !ov_expand[h - H_OVROW0]; build_ov_subs(); press = -1; }
			else if (h == H_PTAB0 || h == H_PTAB0 + 1) { prev_tab = h - H_PTAB0; press = -1; }
			else if (h == H_EP_FRIENDLY || h == H_EP_XML) { ep_view = h == H_EP_XML; press = -1; }
		} else if (ptr_surf == EP.s) {
			if (h == H_EP_TAB0 || h == H_EP_TAB0 + 1) { ep_tab = h - H_EP_TAB0; press = -1; }
			else if (h == H_EP_FRIENDLY || h == H_EP_XML) { ep_view = h == H_EP_XML; press = -1; }
		} else if (ptr_surf == FL.s) {
			if (h == H_FL_COMBO) { fl_combo = !fl_combo; press = -1; }
			else if (h >= H_FL_ROW0 && h < H_FL_ROW0 + 6) { fl_work.since = h - H_FL_ROW0; fl_combo = false; press = -1; }
			else if (h >= H_FL_LV0 && h < H_FL_LV0 + 5) { static const int ord[5] = { LV_CRIT, LV_WARN, LV_VERB, LV_ERR, LV_INFO }; fl_work.lv[ord[h - H_FL_LV0]] ^= 1; press = -1; }
			else if (h == H_FL_SRC) { focus_ed = &ed_src; ed_src.cur = strlen(ed_src.s); press = -1; }
			else if (h == H_FL_USER) { focus_ed = &ed_user; ed_user.cur = strlen(ed_user.s); press = -1; }
			else if (fl_combo) { fl_combo = false; press = -1; }
		}
	} else {
		if (press >= 0 && press == h) {
			if (press >= H_TB0 && press < H_TB0 + NTB) {
				int a = tb[press - H_TB0].act;
				if (a == TB_BACK && hist_pos > 0) select_node(hist[--hist_pos], false);
				else if (a == TB_FWD && hist_pos < n_hist - 1) select_node(hist[++hist_pos], false);
				else if (a == TB_UP && cur_node > 0) select_node(nodes[cur_node].parent, true);
				else if (a == TB_TREE) show_tree = !show_tree; else if (a == TB_ACTPANE) show_actions = !show_actions;
				else if (a == TB_HELP) do_action(A_HELPTOPICS);
			}
			else if (press >= H_ACT0 && press < H_ACT0 + 80) action_click(press);
			else if (press == H_PREV_X) show_preview = false;
			else if (press == H_EP_UP) move_sel(sel_row - 1); else if (press == H_EP_DN) move_sel(sel_row + 1);
			else if (press == H_EP_COPY) copy_event(ep_ev); else if (press == H_EP_CLOSE) win_close(&EP);
			else if (press == H_FL_CLEAR) { memset(&fl_work, 0, sizeof fl_work); ed_src.s[0] = ed_user.s[0] = 0; ed_src.cur = ed_user.cur = 0; }
			else if (press == H_FL_OK) { apply_filter(); win_close(&FL); } else if (press == H_FL_CANCEL) win_close(&FL);
			else if (press == H_FD_NEXT) find_next(); else if (press == H_FD_CANCEL) win_close(&FD);
			else if (press == H_LP_OK) win_close(&LP); else if (press == H_ER_OK) win_close(&ER);
		}
		press = -1;
	}
	redraw();
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
	(void)d; (void)p; (void)t;
	if (a != WL_POINTER_AXIS_VERTICAL_SCROLL || ptr_surf != M.s) return;
	double dv = wl_fixed_to_double(v);
	if (cur_node >= 0 && nodes[cur_node].kind == N_ROOT && px >= cx0() && px < cx1()) { center_scroll += dv > 0 ? 40 : -40; if (center_scroll < 0) center_scroll = 0; if (center_scroll > 900) center_scroll = 900; redraw(); return; }
	if (!is_list_view() || py > list_bot()) return;
	int nv = rows_vis(); top_row += dv > 0 ? 3 : -3;
	if (top_row > n_rows - nv) top_row = n_rows - nv; if (top_row < 0) top_row = 0; redraw();
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
	.axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete };
static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !G.pointer) { G.pointer = wl_seat_get_pointer(seat); wl_pointer_add_listener(G.pointer, &ptr_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !G.keyboard) { G.keyboard = wl_seat_get_keyboard(seat); wl_keyboard_add_listener(G.keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };
static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };
static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	(void)d;
	if (!strcmp(iface, wl_compositor_interface.name)) G.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name)) G.shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) G.wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, wl_seat_interface.name)) { G.seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(G.seat, &seat_listener, NULL); }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static void loaded(void) {                               /* the loader's result replaces what is shown */
	pthread_join(ld_thread, NULL); loading = false;
	struct ev *keep = sel_ev(); int64_t kt = keep ? keep->t : 0; char ksrc[96] = ""; if (keep) snprintf(ksrc, sizeof ksrc, "%s", keep->src);
	struct gen *old = G_cur; G_cur = ld_result; ld_result = NULL;
	if (EP.open) win_close(&EP); ep_ev = NULL;
	build_tree(); struct filter f = flt; build_rows(); flt = f; if (flt.on) build_rows();
	if (kt) for (int i = 0; i < n_rows; i++) if (rows[i]->t == kt && !strcmp(rows[i]->src, ksrc)) { sel_row = i; ensure_visible(); break; }
	build_ov_subs();
	time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm); strftime(last_refresh, sizeof last_refresh, "%x %X", &tm);
	gen_free(old);
}
int main(int argc, char **argv) {
	if (argc > 1 && !strcmp(argv[1], "--helper")) return helper_main();
	signal(SIGPIPE, SIG_IGN); setlocale(LC_ALL, ""); setlocale(LC_NUMERIC, "");
	if (getenv("WAYHORN_EVENTVWR_ROOT")) { static char vl[PATH_MAX]; snprintf(vl, sizeof vl, "%s/var/log", getenv("WAYHORN_EVENTVWR_ROOT")); char r[PATH_MAX]; if (realpath(vl, r)) snprintf(vl, sizeof vl, "%s", r); var_log = vl; }
	gethostname(hostname, sizeof hostname - 1);
	if (argc > 1 && !strcmp(argv[1], "--dump")) {          /* tests: what it reads, without a window */
		have_helper = getenv("WAYHORN_EVENTVWR_NOPKEXEC") && helper_start();
		if (argc > 2) snprintf(saved_paths[n_saved++], 600, "%s", argv[2]);   /* and a saved log */
		double t0 = now_ms_d(); struct gen *g = load_all();
		printf("loaded in %.0f ms, journald %d, helper %d\n", now_ms_d() - t0, g->journald, have_helper);
		for (int i = 0; i < g->nlogs; i++) { struct log *l = &g->logs[i]; int lv[6] = { 0 }, kw[3] = { 0 };
			for (int k = 0; k < l->n; k++) { lv[l->e[k].lvl]++; kw[l->e[k].kw]++; }
			printf("%-32s %7d events  crit %d err %d warn %d info %d  success %d failure %d  %s (+%d rotated)\n", l->name, l->n, lv[1], lv[2], lv[3], lv[4], kw[1], kw[2], l->path, l->nrot);
			for (int k = 0; k < l->n && k < 2; k++) { char t[64]; fmt_time(l->e[k].t, t, sizeof t); printf("    %s | %s [%d] | %.90s\n", t, l->e[k].src, l->e[k].pid, l->e[k].msg); } }
		return 0;
	}
	ui_init(); ui_dark_text(true);
	have_helper = helper_start();                            /* the UAC said no: what this user may read */
	I_root = png("eventvwr/root.png"); I_fcustom = png("eventvwr/folder_custom.png"); I_flogs = png("eventvwr/folder_logs.png"); I_fapps = png("eventvwr/folder_apps.png");
	I_logapp = png("eventvwr/log_app.png"); I_logsec = png("eventvwr/log_security.png"); I_logplain = png("eventvwr/log_plain.png"); I_overview = png("eventvwr/overview.png");
	I_lv[LV_CRIT] = I_lv[LV_ERR] = png("eventvwr/error.png"); I_lv[LV_WARN] = png("eventvwr/warning.png"); I_lv[LV_INFO] = I_lv[LV_VERB] = png("eventvwr/info.png");
	I_ksucc = png("eventvwr/audit_success.png"); I_kfail = png("eventvwr/audit_failure.png");
	I_aopen = png("eventvwr/a_open.png"); I_acustom = png("eventvwr/a_custom.png"); I_afilter = png("eventvwr/a_filter.png"); I_aprops = png("eventvwr/a_props.png"); I_afind = png("eventvwr/a_find.png");
	I_asave = png("eventvwr/a_save.png"); I_arefresh = png("eventvwr/a_refresh.png"); I_ahelp = png("eventvwr/a_help.png"); I_aevprops = png("eventvwr/a_evprops.png"); I_acopy = png("eventvwr/a_copy.png");
	cairo_surface_t *strip = png("services/mmc_toolbar.png");
	for (int i = 0; i < 19; i++) { I_tb[i] = cut16(strip, i); I_tbg[i] = greyed(I_tb[i]); }
	build_tree(); cur_node = 0; hist[0] = 0; n_hist = 1; hist_pos = 0;
	start_load();
	xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	G.display = wl_display_connect(NULL);
	if (!G.display) { fprintf(stderr, "cannot connect to a Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(G.display); wl_registry_add_listener(reg, &reg_listener, NULL); wl_display_roundtrip(G.display);
	if (!G.compositor || !G.shm || !G.wm) { fprintf(stderr, "missing globals\n"); return 1; }
	xdg_wm_base_add_listener(G.wm, &wm_listener, NULL);
	win_open(&M, "Event Viewer", 1100, 720, false, NULL);
	G.running = true; int lw = 0, lh = 0;
	while (G.running) {
		wl_display_flush(G.display);
		if (!wl_loop_prepare(G.display)) break;
		struct pollfd pf = { wl_display_get_fd(G.display), POLLIN, 0 };
		if (poll(&pf, 1, kr_wait(loading ? 100 : 1000)) > 0) wl_display_read_events(G.display); else wl_display_cancel_read(G.display);
		if (wl_display_dispatch_pending(G.display) < 0) break;
		key_again();
		if (loading && __atomic_load_n(&ld_done, __ATOMIC_ACQUIRE)) { loaded(); redraw(); }
		if (M.w != lw || M.h != lh) { lw = M.w; lh = M.h; paint(&M, draw_main); }
	}
	if (hp_in) { fclose(hp_in); hp_in = NULL; if (hp_pid > 0) waitpid(hp_pid, NULL, 0); }
	return 0;
}
