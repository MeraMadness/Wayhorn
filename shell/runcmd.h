#pragma once
/* The Start menu's search box as Vista's: it also runs what the Run box would. A command of the PATH with its arguments, a path,
 * a web address, or a Windows name ("services.msc"). Included by startmenu.c, after its application list. */
#include <dirent.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>

static const struct { const char *win, *cmd; } rc_alias[] = {
	{ "cmd", "wayhorn-cmd" }, { "notepad", "wayhorn-notepad" }, { "explorer", "wayhorn-explorer" }, { "control", "wayhorn-explorer --controlpanel" },
	{ "taskmgr", "wayhorn-taskmgr" }, { "wmplayer", "wayhorn-wmp" }, { "ehshell", "wayhorn-mediacenter" }, { "cleanmgr", "wayhorn-cleanmgr" }, { "mblctr", "wayhorn-mblctr" },
	{ "services.msc", "wayhorn-services" }, { "eventvwr", "wayhorn-eventvwr" }, { "eventvwr.msc", "wayhorn-eventvwr" }, { "devmgmt.msc", "wayhorn-explorer --devices" },
	{ "diskmgmt.msc", "wayhorn-diskmgmt" }, { "wincal", "wayhorn-calendar" }, { "winver", "wayhorn-winver" }, { "sndvol", "wayhorn-mixer" }, { "winmail", "wayhorn-mail" }, { "dvdmaker", "wayhorn-dvdmaker" }, { "snippingtool", "wayhorn-snip" },
	{ "sysdm.cpl", "wayhorn-sysdm" }, { "appwiz.cpl", "wayhorn-explorer --programs" }, { "desk.cpl", "wayhorn-personalize --page display" }, { "main.cpl", "wayhorn-personalize --page mouse" },
	{ "mmsys.cpl", "wayhorn-personalize --page sound" }, { "timedate.cpl", "wayhorn-explorer --datetime" }, { "powercfg.cpl", "wayhorn-explorer --power" },
	{ "firewall.cpl", "wayhorn-explorer --firewall" }, { "intl.cpl", "wayhorn-explorer --regional" }, { "nusrmgr.cpl", "wayhorn-explorer --users" },
};
#define RC_MAX 5
static char **rc_names; static int rc_n, rc_cap; static long long rc_stamp = -1;
#ifndef RC_NO_SEARCH
static char rc_list[RC_MAX + 1][128]; static int rc_count;          /* the rows shown: [0] is what is typed when rc_exact */
static bool rc_exact;
#endif

static int rc_cmp(const void *a, const void *b) {                    /* the shortest first: the nearest to what is typed */
	const char *x = *(char *const *)a, *y = *(char *const *)b; size_t lx = strlen(x), ly = strlen(y);
	return lx != ly ? (lx < ly ? -1 : 1) : strcmp(x, y);
}
/* every command of the PATH; read again when one of its folders changed */
static void rc_scan(void) {
	const char *path = getenv("PATH"); if (!path) return;
	char *dup = strdup(path), *sv = NULL; long long st = 0; struct stat s;
	for (char *d = strtok_r(dup, ":", &sv); d; d = strtok_r(NULL, ":", &sv)) if (!stat(d, &s)) st = st * 31 + s.st_mtim.tv_sec * 1000LL + s.st_mtim.tv_nsec / 1000000;
	free(dup);
	if (st == rc_stamp) return;
	rc_stamp = st;
	for (int i = 0; i < rc_n; i++) free(rc_names[i]);
	rc_n = 0; dup = strdup(path);
	for (char *d = strtok_r(dup, ":", &sv); d; d = strtok_r(NULL, ":", &sv)) {
		DIR *dir = opendir(d); struct dirent *e;
		while (dir && (e = readdir(dir))) {
			if (e->d_name[0] == '.' || strlen(e->d_name) > 100 || faccessat(dirfd(dir), e->d_name, X_OK, 0) || (e->d_type == DT_DIR)) continue;
			if (rc_n == rc_cap) rc_names = realloc(rc_names, (rc_cap = rc_cap ? rc_cap * 2 : 4096) * sizeof *rc_names);
			rc_names[rc_n++] = strdup(e->d_name);
		}
		if (dir) closedir(dir);
	}
	free(dup);
	qsort(rc_names, rc_n, sizeof *rc_names, rc_cmp);
	int k = 0;                                                       /* the same name in two folders */
	for (int i = 0; i < rc_n; i++) if (k && !strcmp(rc_names[k - 1], rc_names[i])) free(rc_names[i]); else rc_names[k++] = rc_names[i];
	rc_n = k;
}
static const char *rc_first(const char *q, char *w, size_t n) {      /* the first word, ~ expanded; returns the rest */
	while (*q == ' ') q++;
	size_t k = 0; const char *h = getenv("HOME");
	if (*q == '~' && (q[1] == '/' || q[1] == ' ' || !q[1]) && h) { k = (size_t)snprintf(w, n, "%s", h); if (k >= n) k = n - 1; q++; }
	while (*q && *q != ' ' && k < n - 1) w[k++] = *q++;
	w[k] = 0;
	return q;
}
static bool rc_file(const char *w, char *out, size_t n) {            /* where a command is */
	struct stat s;
	if (strchr(w, '/')) { snprintf(out, n, "%s", w); return !stat(w, &s) && S_ISREG(s.st_mode) && !access(w, X_OK); }
	const char *path = getenv("PATH"); if (!path || !*w) return false;
	char *dup = strdup(path), *sv = NULL; bool ok = false;
	for (char *d = strtok_r(dup, ":", &sv); d && !ok; d = strtok_r(NULL, ":", &sv)) { snprintf(out, n, "%s/%s", d, w); ok = !stat(out, &s) && S_ISREG(s.st_mode) && !access(out, X_OK); }
	free(dup);
	return ok;
}
static const char *rc_win(const char *w) { for (size_t i = 0; i < sizeof rc_alias / sizeof *rc_alias; i++) if (!strcasecmp(w, rc_alias[i].win)) return rc_alias[i].cmd; return NULL; }
static bool rc_url(const char *w) { return !strncasecmp(w, "http://", 7) || !strncasecmp(w, "https://", 8) || !strncasecmp(w, "www.", 4); }

static const struct entry *rc_app(const char *w) {                   /* the application that starts this command */
	const char *b = strrchr(w, '/'); b = b ? b + 1 : w; size_t l = strlen(b);
	for (int i = 0; i < n_apps && l; i++) {
		const char *x = apps[i].exec; if (*x == '"') x++;
		size_t n = strcspn(x, " \""); const char *s = x + n; while (s > x && s[-1] != '/') s--;
		if ((size_t)(x + n - s) == l && !strncasecmp(s, b, l) && (!x[n] || x[n] == '"' || !strncmp(x + n, " %", 2))) return &apps[i];
	}
	return NULL;
}
#ifndef RC_NO_SEARCH                                                  /* the Run box (run.c) has its own list */
/* does the search `q` name something to run, and which commands begin with it (`res`: the applications found, not to be listed twice) */
static void rc_find(const char *q, const int *res, int nres) {
	rc_count = 0; rc_exact = false;
	char w[600], f[1200]; const char *rest = rc_first(q, w, sizeof w); struct stat s;
	if (!w[0]) return;
	bool path = strchr(w, '/') != NULL;
	bool ok = rc_win(w) || rc_url(w) || (path && !stat(w, &s)) || rc_file(w, f, sizeof f);
	const struct entry *a = ok && !*rest ? rc_app(w) : NULL;
	for (int i = 0; a && i < nres; i++) if (a == &apps[res[i]]) ok = false;   /* it is in the list already, with its own name */
	if (ok) { snprintf(rc_list[rc_count++], sizeof rc_list[0], "%s", q + strspn(q, " ")); rc_exact = true; }
	size_t l = strlen(w);
	if (*rest || path || l < 2) return;
	rc_scan();
	for (int i = 0, k = 0; i < rc_n && k < RC_MAX; i++) {
		if (strlen(rc_names[i]) == l || strncasecmp(rc_names[i], w, l)) continue;
		if (rc_app(rc_names[i])) continue;
		snprintf(rc_list[rc_count++], sizeof rc_list[0], "%s", rc_names[i]); k++;
	}
}

#endif

/* Does this program open windows? Vista reads it in the .exe; here the libraries it names tell. Otherwise it gets a Command Prompt. */
static bool rc_gui(const char *file, int depth) {
	static const char *const lib[] = { "libwayland-client", "libX11.so", "libxcb.so", "libgtk-", "libQt5Gui", "libQt6Gui", "libQt5Widgets", "libQt6Widgets", "libSDL2", "libSDL3", "libEGL.so", "libGLX", "libfltk", "libwx_" };
	static const char *const word[] = { "gi.repository", "PyQt", "PySide", "tkinter", "zenity", "kdialog", "wine", "electron", "java ", "xdg-open", "flatpak run" };
	int fd = open(file, O_RDONLY | O_CLOEXEC); struct stat s; bool gui = false;
	if (fd < 0) return false;
	if (!fstat(fd, &s) && s.st_size > 4) {
		if (s.st_size > 48 << 20) s.st_size = 48 << 20;                                  /* the names are near the start */
		char *m = mmap(NULL, (size_t)s.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (m != MAP_FAILED) {
			if (!memcmp(m, "\177ELF", 4)) {
				if (s.st_size > 11 && !memcmp(m + 8, "AI", 2)) gui = true;                 /* an AppImage */
				for (size_t i = 0; i < sizeof lib / sizeof *lib && !gui; i++) gui = memmem(m, (size_t)s.st_size, lib[i], strlen(lib[i])) != NULL;
			} else if (s.st_size < 1 << 20) {                                            /* a script: what it uses, or the program it starts */
				for (size_t i = 0; i < sizeof word / sizeof *word && !gui; i++) gui = memmem(m, (size_t)s.st_size, word[i], strlen(word[i])) != NULL;
				for (off_t i = 0; i < s.st_size && !gui && depth < 2; i++) if (m[i] == '/' && (!i || strchr(" \t\"'=\n", m[i - 1]))) {
					char p[400]; size_t k = 0; while (i + (off_t)k < s.st_size && k < sizeof p - 1 && !strchr(" \t\"'\n;)$", m[i + (off_t)k])) { p[k] = m[i + (off_t)k]; k++; }
					p[k] = 0; struct stat t;
					const char *b = strrchr(p, '/') + 1;
					if (k > 4 && strcmp(b, "sh") && strcmp(b, "bash") && strcmp(b, "env") && strncmp(b, "python", 6) && !stat(p, &t) && S_ISREG(t.st_mode) && !access(p, X_OK)) gui = rc_gui(p, depth + 1);
					i += (off_t)k;
				}
			}
			munmap(m, (size_t)s.st_size);
		}
	}
	close(fd);
	return gui;
}
static void rc_quote(char *o, size_t n, const char *s) {             /* in single quotes for the shell */
	size_t k = 0; if (n < 8) return;
	o[k++] = '\'';
	for (; *s && k < n - 6; s++) if (*s == '\'') { memcpy(o + k, "'\\''", 4); k += 4; } else o[k++] = *s;
	o[k++] = '\''; o[k] = 0;
}
static void rc_run(const char *line) {
	char w[600], f[1200], c[1400], cq[1600], out[2400]; const char *rest = rc_first(line, w, sizeof w), *al = rc_win(w); struct stat s;
	if (al) { snprintf(out, sizeof out, "%s%s", al, rest); spawn_shell(out); return; }
	if (rc_url(w)) { snprintf(c, sizeof c, "%s%s", strncasecmp(w, "www.", 4) ? "" : "https://", w); rc_quote(cq, sizeof cq, c); snprintf(out, sizeof out, "xdg-open %s", cq); spawn_shell(out); return; }
	if (!rc_file(w, f, sizeof f)) {                                    /* a folder or a document */
		if (stat(w, &s)) return;
		rc_quote(cq, sizeof cq, w); snprintf(out, sizeof out, "%s %s", S_ISDIR(s.st_mode) ? "wayhorn-explorer" : "xdg-open", cq); spawn_shell(out); return;
	}
	const struct entry *a = rc_app(w);
	if (a ? !a->terminal : rc_gui(f, 0)) { spawn_shell(line); return; }
	/* text: a Command Prompt, which waits when the command was over at once, so its answer can be read */
	rc_quote(cq, sizeof cq, line); snprintf(out, sizeof out, "wayhorn-cmd --run %s", cq); spawn_shell(out);
}
