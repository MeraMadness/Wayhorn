/* Add-on gadget discovery and execution (see gplugin.h).
 *
 * A gadget's command prints its picture, one element per line, fields separated by '|':
 *     text|x|y|w|align|size|bold|#rrggbb|the text        align l, c or r; size in points
 *     bar|x|y|w|h|fraction|#rrggbb                        a progress bar, fraction 0..1
 *     image|x|y|w|h|file                                 a PNG relative to the gadget's folder
 *     rect|x|y|w|h|#rrggbbaa|radius                      a filled rounded rectangle
 *     close|                                             (nothing; reserved)
 * Lines starting with # are comments. The command is run again every `refresh` seconds. */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "gplugin.h"

void gplug_user_dir(char *out, int n) {
	const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
	if (x && *x) snprintf(out, n, "%s/vista-shell/gadgets", x); else snprintf(out, n, "%s/.local/share/vista-shell/gadgets", h ? h : ".");
}

static void trim(char *s) {
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
	char *p = s; while (*p && isspace((unsigned char)*p)) p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
}

static bool load_one(const char *dir, struct gplug *g) {
	char p[700]; snprintf(p, sizeof p, "%s/gadget.ini", dir);
	FILE *f = fopen(p, "r"); if (!f) return false;
	memset(g, 0, sizeof *g); g->height = 100; g->refresh = 5;
	snprintf(g->dir, sizeof g->dir, "%s", dir);
	char line[1024];
	while (fgets(line, sizeof line, f)) {
		char *eq = strchr(line, '='); if (line[0] == '#' || line[0] == ';' || line[0] == '[' || !eq) continue;
		*eq = 0; char *k = line, *v = eq + 1; trim(k); trim(v);
		if (!strcmp(k, "id")) snprintf(g->id, sizeof g->id, "%s", v);
		else if (!strcmp(k, "name")) snprintf(g->name, sizeof g->name, "%s", v);
		else if (!strcmp(k, "version")) snprintf(g->version, sizeof g->version, "%s", v);
		else if (!strcmp(k, "description")) snprintf(g->desc, sizeof g->desc, "%s", v);
		else if (!strcmp(k, "author")) snprintf(g->author, sizeof g->author, "%s", v);
		else if (!strcmp(k, "copyright")) snprintf(g->copyright, sizeof g->copyright, "%s", v);
		else if (!strcmp(k, "url")) snprintf(g->url, sizeof g->url, "%s", v);
		else if (!strcmp(k, "icon")) snprintf(g->icon, sizeof g->icon, "%s/%s", dir, v);
		else if (!strcmp(k, "command")) snprintf(g->cmd, sizeof g->cmd, "%s", v);
		else if (!strcmp(k, "height")) { int h = atoi(v); if (h >= 40 && h <= 400) g->height = h; }
		else if (!strcmp(k, "refresh")) { int r = atoi(v); if (r >= 1 && r <= 3600) g->refresh = r; }
		else if (!strcmp(k, "panel")) g->panel = !strcmp(v, "glass") ? 1 : !strcmp(v, "none") ? 2 : 0;
	}
	fclose(f);
	if (!g->name[0] || !g->cmd[0]) return false;
	if (!g->id[0]) { snprintf(g->id, sizeof g->id, "%s", strrchr(dir, '/') ? strrchr(dir, '/') + 1 : dir); }
	for (char *c = g->id; *c; c++) if (!(isalnum((unsigned char)*c) || *c == '-' || *c == '_')) *c = '_';
	if (!g->version[0]) snprintf(g->version, sizeof g->version, "1.0.0.0");
	return true;
}

static int by_name(const void *a, const void *b) { return strcasecmp(((const struct gplug *)a)->name, ((const struct gplug *)b)->name); }

int gplug_scan(struct gplug *out, int max) {
	char dirs[3][600]; int nd = 0;
	const char *e = getenv("VISTA_GADGETS"); if (e && *e) snprintf(dirs[nd++], sizeof dirs[0], "%s", e);
	gplug_user_dir(dirs[nd++], sizeof dirs[0]);
	snprintf(dirs[nd++], sizeof dirs[0], "/usr/share/vista-shell/gadgets");
	int n = 0;
	for (int d = 0; d < nd && n < max; d++) {
		DIR *dp = opendir(dirs[d]); if (!dp) continue;
		struct dirent *de;
		while ((de = readdir(dp)) && n < max) {
			if (de->d_name[0] == '.') continue;
			char sub[700]; snprintf(sub, sizeof sub, "%s/%s", dirs[d], de->d_name);
			struct stat st; if (stat(sub, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
			struct gplug g; if (!load_one(sub, &g)) continue;
			bool dup = false; for (int i = 0; i < n; i++) if (!strcmp(out[i].id, g.id)) dup = true;   /* the first folder wins */
			if (!dup) out[n++] = g;
		}
		closedir(dp);
	}
	qsort(out, n, sizeof *out, by_name);
	return n;
}

/* ---- running ---- */
struct job { struct gplug g; struct gplug_run *r; };
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static long last_run_sec[64];
static char last_id[64][48];

static void *worker(void *arg) {
	struct job *j = arg;
	char cmd[1200]; snprintf(cmd, sizeof cmd, "cd '%s' && exec timeout 5 %s 2>/dev/null", j->g.dir, j->g.cmd);
	FILE *p = popen(cmd, "r"); char *buf = malloc(16384); size_t n = 0;
	if (p && buf) { size_t r; while (n < 16383 && (r = fread(buf + n, 1, 16383 - n, p)) > 0) n += r; }
	if (p) pclose(p);
	if (buf) buf[n] = 0;
	pthread_mutex_lock(&lock);
	if (buf && (!j->r->out || strcmp(j->r->out, buf))) { free(j->r->out); j->r->out = buf; j->r->stamp++; } else free(buf);
	j->r->busy = false;
	pthread_mutex_unlock(&lock);
	free(j);
	return NULL;
}

void gplug_poll(const struct gplug *g, struct gplug_run *r) {
	struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
	pthread_mutex_lock(&lock);
	int slot = -1; for (int i = 0; i < 64; i++) if (!strcmp(last_id[i], g->id)) slot = i;
	if (slot < 0) for (int i = 0; i < 64; i++) if (!last_id[i][0]) { slot = i; snprintf(last_id[i], sizeof last_id[i], "%s", g->id); last_run_sec[i] = -1000000; break; }
	bool due = slot >= 0 && !r->busy && ts.tv_sec - last_run_sec[slot] >= g->refresh;
	if (due) { last_run_sec[slot] = ts.tv_sec; r->busy = true; r->started = true; }
	pthread_mutex_unlock(&lock);
	if (!due) return;
	struct job *j = malloc(sizeof *j); if (!j) { r->busy = false; return; }
	j->g = *g; j->r = r;
	pthread_t t; if (pthread_create(&t, NULL, worker, j) == 0) pthread_detach(t); else { free(j); r->busy = false; }
}
