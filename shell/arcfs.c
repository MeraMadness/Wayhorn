/* Archives and disc images as folders: see arcfs.h */
#define _GNU_SOURCE
#include "arcfs.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---------- what is an archive ---------- */

static const char *const ARCHIVE_EXT[] = {
	"zip", "zipx", "7z", "rar", "tar", "gz", "tgz", "bz2", "tbz", "tbz2", "xz", "txz", "lzma", "zst", "tzst", "lz4", "z", "taz",
	"cab", "arj", "lzh", "lha", "cpio", "rpm", "deb", "jar", "war", "ear", NULL };
static const char *const IMAGE_EXT[] = {
	"iso", "udf", "img", "ima", "dmg", "wim", "esd", "swm", "squashfs", "sqsh", "cramfs", "vhd", "vhdx", "vmdk", "vdi", "qcow", "qcow2",
	"fat", "ntfs", "hfs", "apfs", "mbr", NULL };
static const char *const WRAPPED[] = {
	".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst", ".tar.lz4", ".tar.z", ".tar.lzma", ".tgz", ".tbz", ".tbz2", ".txz", ".tzst", ".taz", ".tlz", NULL };

static const char *ext_of(const char *name) {
	const char *dot = strrchr(name, '.');
	return dot && dot[1] ? dot + 1 : "";
}
static bool in_list(const char *const *l, const char *ext) {
	for (; *l; l++) if (!strcasecmp(*l, ext)) return true;
	return false;
}
bool arcfs_is_archive(const char *name) {
	const char *x = ext_of(name);
	return in_list(ARCHIVE_EXT, x) || in_list(IMAGE_EXT, x);
}
bool arcfs_is_disc_image(const char *name) { return in_list(IMAGE_EXT, ext_of(name)); }
static bool is_wrapped(const char *file) {
	size_t n = strlen(file);
	for (int i = 0; WRAPPED[i]; i++) {
		size_t k = strlen(WRAPPED[i]);
		if (n > k && !strcasecmp(file + n - k, WRAPPED[i])) return true;
	}
	return false;
}
const char *arcfs_type_label(const char *name) {
	static char buf[48];
	const char *x = ext_of(name);
	if (!strcasecmp(x, "zip") || !strcasecmp(x, "zipx")) return "Compressed (zipped) Folder";
	if (!strcasecmp(x, "iso") || !strcasecmp(x, "udf")) return "Disc Image File";
	if (in_list(IMAGE_EXT, x)) { snprintf(buf, sizeof buf, "%s Disc Image", x); for (char *c = buf; *c && *c != ' '; c++) *c = (char)toupper((unsigned char)*c); return buf; }
	snprintf(buf, sizeof buf, "%s Archive", x);
	for (char *c = buf; *c && *c != ' '; c++) *c = (char)toupper((unsigned char)*c);
	return buf;
}

const char *arcfs_tool(void) {
	static const char *tool; static bool done;
	if (done) return tool;
	done = true;
	static char *found;
	static const char *const names[] = { "7zz", "7z", "7za", "7zr", NULL };
	for (int i = 0; names[i] && !found; i++) found = g_find_program_in_path(names[i]);
	tool = found;
	return tool;
}

/* ---------- running 7-Zip ---------- */

static void child_setup(gpointer d) { (void)d; setpgid(0, 0); }

static char *build_pass(const char *pass) { return g_strdup_printf("-p%s", pass && *pass ? pass : "wayhorn"); }

/* a command line to a string for sh -c */
static char *shell_join(char **argv) {
	GString *s = g_string_new(NULL);
	for (int i = 0; argv[i]; i++) { char *q = g_shell_quote(argv[i]); g_string_append_printf(s, "%s%s", i ? " " : "", q); g_free(q); }
	return g_string_free(s, FALSE);
}

static bool run_sync(char **argv, char **out, char **err, int *status) {
	GError *e = NULL; gint st = 0;
	bool ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_STDIN_FROM_DEV_NULL, NULL, NULL, out, err, &st, &e);
	if (e) g_error_free(e);
	if (status) *status = ok ? (WIFEXITED(st) ? WEXITSTATUS(st) : 255) : 255;
	return ok;
}

/* ---------- the listing ---------- */

static void add_ent(struct arc *a, const char *path, bool dir, long long size, time_t mtime, bool enc) {
	while (*path == '/') path++;
	while (path[0] == '.' && path[1] == '/') path += 2;
	size_t n = strlen(path);
	while (n > 0 && path[n - 1] == '/') n--;
	if (!n || (n == 1 && path[0] == '.')) return;
	if (a->n == a->cap) { a->cap = a->cap ? a->cap * 2 : 256; a->e = realloc(a->e, a->cap * sizeof *a->e); }
	struct arc_ent *e = &a->e[a->n++];
	e->path = g_strndup(path, n); e->dir = dir; e->size = size; e->mtime = mtime; e->enc = enc;
	if (!dir) a->total += size;
	if (enc) a->encrypted = true;
}

static time_t parse_time(const char *s) {
	struct tm tm; memset(&tm, 0, sizeof tm);
	if (!strptime(s, "%Y-%m-%d %H:%M:%S", &tm)) return 0;
	tm.tm_isdst = -1;
	return mktime(&tm);
}

static void parse_listing(struct arc *a, const char *text) {
	char **lines = g_strsplit(text, "\n", -1);
	/* older 7-Zip prints a header block about the archive itself, then a line of dashes */
	int start = 0;
	for (int i = 0; lines[i]; i++) if (!strcmp(lines[i], "----------") || !strcmp(lines[i], "----------\r")) { start = i + 1; break; }
	char *path = NULL; bool dir = false, enc = false, have_folder = false; long long size = 0; time_t mt = 0;
#define FLUSH() do { if (path) { add_ent(a, path, dir, size, mt, enc); g_free(path); path = NULL; } dir = enc = have_folder = false; size = 0; mt = 0; } while (0)
	for (int i = start; lines[i]; i++) {
		char *l = lines[i]; size_t n = strlen(l);
		while (n > 0 && (l[n - 1] == '\r' || l[n - 1] == ' ')) l[--n] = 0;
		if (!n) { FLUSH(); continue; }
		if (g_str_has_prefix(l, "Path = ")) { if (path) FLUSH(); path = g_strdup(l + 7); }
		else if (g_str_has_prefix(l, "Folder = ")) { dir = l[9] == '+'; have_folder = true; }
		else if (g_str_has_prefix(l, "Size = ")) size = atoll(l + 7);
		else if (g_str_has_prefix(l, "Modified = ")) mt = parse_time(l + 11);
		else if (g_str_has_prefix(l, "Encrypted = ")) enc = l[12] == '+';
		else if (g_str_has_prefix(l, "Attributes = ") && !have_folder) dir = l[13] == 'D' || (strlen(l) > 14 && l[14] == 'D');
	}
	FLUSH();
#undef FLUSH
	g_strfreev(lines);
}

static bool looks_like_password_problem(const char *s) {
	return s && (strstr(s, "Wrong password") || strstr(s, "wrong password") || strstr(s, "encrypted archive") || strstr(s, "Enter password") ||
		strstr(s, "Cannot open encrypted") || strstr(s, "Can not open encrypted") || strstr(s, "ERROR: Data Error in encrypted"));
}

void arcfs_free(struct arc *a) {
	if (!a) return;
	for (int i = 0; i < a->n; i++) g_free(a->e[i].path);
	free(a->e); free(a);
}

struct arc *arcfs_load(const char *file, const char *pass, int *status) {
	struct arc *a = calloc(1, sizeof *a);
	snprintf(a->file, sizeof a->file, "%s", file);
	if (pass) snprintf(a->pass, sizeof a->pass, "%s", pass);
	a->wrapped = is_wrapped(file);
	*status = ARC_ERROR;
	const char *tool = arcfs_tool();
	if (!tool) { snprintf(a->err, sizeof a->err, "7-Zip is not installed (the package is called p7zip, 7zip or p7zip-full), so this file cannot be opened."); return a; }
	GStatBuf st;
	if (g_stat(file, &st) == 0) { a->fmtime = st.st_mtime; a->fsize = st.st_size; }
	char *pw = build_pass(a->pass), *out = NULL, *err = NULL; int code = 0;
	for (int attempt = 0; attempt < 2; attempt++) {
		g_free(out); g_free(err); out = err = NULL;
		if (a->wrapped) {
			char *argv1[] = { (char *)tool, "x", "-so", "-y", pw, "--", a->file, NULL };
			char *argv2[] = { (char *)tool, "l", "-slt", "-ba", "-si", "-ttar", attempt ? "-y" : "-sccUTF-8", NULL };
			char *c1 = shell_join(argv1), *c2 = shell_join(argv2), *cmd = g_strdup_printf("%s | %s", c1, c2);
			char *argv[] = { "/bin/sh", "-c", cmd, NULL };
			run_sync(argv, &out, &err, &code);
			g_free(c1); g_free(c2); g_free(cmd);
		} else {
			char *argv[] = { (char *)tool, "l", "-slt", "-ba", attempt ? "-y" : "-sccUTF-8", "-y", pw, "--", a->file, NULL };
			run_sync(argv, &out, &err, &code);
		}
		if (!(err && (strstr(err, "Incorrect command line") || strstr(err, "Unsupported command")))) break;   /* an old 7-Zip without -scc: once more without it */
	}
	g_free(pw);
	if (out) parse_listing(a, out);
	if (a->n > 0) { *status = ARC_OK; g_free(out); g_free(err); return a; }
	if (looks_like_password_problem(out) || looks_like_password_problem(err)) {
		*status = ARC_NEED_PASSWORD;
		snprintf(a->err, sizeof a->err, "%s", a->pass[0] ? "The password is not correct." : "This archive is protected by a password.");
	} else if (err && (strstr(err, "Cannot open the file as") || strstr(err, "Can not open the file as") || strstr(err, "Is not archive") || strstr(err, "Cannot open file as archive")) ) {
		snprintf(a->err, sizeof a->err, "This file is not a supported archive or disc image, or it is damaged.");
	} else if (code == 0 || code == 1) {
		*status = ARC_OK;                                   /* an archive with nothing inside */
	} else {
		char *first = err ? g_strstrip(g_strdup(err)) : g_strdup("");
		char *nl = strchr(first, '\n'); if (nl) *nl = 0;
		snprintf(a->err, sizeof a->err, "This file could not be opened.%s%s", first[0] ? " " : "", first);
		g_free(first);
	}
	g_free(out); g_free(err);
	return a;
}

/* ---------- extracting ---------- */

static int pct_in(const char *buf, size_t n) {          /* the last "NN%" in what 7-Zip printed */
	int pct = -1;
	for (size_t i = 0; i < n; i++)
		if (buf[i] == '%' && i > 0 && isdigit((unsigned char)buf[i - 1])) {
			size_t j = i; while (j > 0 && isdigit((unsigned char)buf[j - 1])) j--;
			int v = atoi(buf + j); if (v >= 0 && v <= 100) pct = v;
		}
	return pct;
}

static int run_extract(struct arc *a, const char *dest, char **members, int nm, bool with_progress, volatile bool *cancel,
		void (*progress)(int, void *), void *ud, char *err, size_t errn) {
	const char *tool = arcfs_tool();
	char *pw = build_pass(a->pass), *outopt = g_strdup_printf("-o%s", dest);
	GPtrArray *av = g_ptr_array_new();
	char *shcmd = NULL;
	if (a->wrapped) {
		char *a1[] = { (char *)tool, "x", "-so", "-y", pw, "--", a->file, NULL };
		GPtrArray *a2 = g_ptr_array_new();
		g_ptr_array_add(a2, (char *)tool); g_ptr_array_add(a2, "x"); g_ptr_array_add(a2, "-si"); g_ptr_array_add(a2, "-ttar");
		g_ptr_array_add(a2, "-y"); g_ptr_array_add(a2, outopt);
		if (nm) { g_ptr_array_add(a2, "--"); for (int i = 0; i < nm; i++) g_ptr_array_add(a2, members[i]); }
		g_ptr_array_add(a2, NULL);
		char *c1 = shell_join(a1), *c2 = shell_join((char **)a2->pdata);
		shcmd = g_strdup_printf("%s | %s", c1, c2);
		g_free(c1); g_free(c2); g_ptr_array_free(a2, TRUE);
		g_ptr_array_add(av, "/bin/sh"); g_ptr_array_add(av, "-c"); g_ptr_array_add(av, shcmd);
	} else {
		g_ptr_array_add(av, (char *)tool); g_ptr_array_add(av, "x"); g_ptr_array_add(av, "-y");
		if (with_progress) { g_ptr_array_add(av, "-bso0"); g_ptr_array_add(av, "-bsp1"); g_ptr_array_add(av, "-bse2"); }
		g_ptr_array_add(av, pw); g_ptr_array_add(av, outopt);
		g_ptr_array_add(av, "--"); g_ptr_array_add(av, a->file);
		for (int i = 0; i < nm; i++) g_ptr_array_add(av, members[i]);
	}
	g_ptr_array_add(av, NULL);
	GPid pid; gint fo = -1, fe = -1; GError *ge = NULL;
	bool ok = g_spawn_async_with_pipes(NULL, (char **)av->pdata, NULL, G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDIN_FROM_DEV_NULL, child_setup, NULL, &pid, NULL, &fo, &fe, &ge);
	int result = 1;
	GString *errtext = g_string_new(NULL);
	if (!ok) { snprintf(err, errn, "7-Zip could not be started: %s", ge ? ge->message : "?"); if (ge) g_error_free(ge); }
	else {
		char buf[4096]; bool cancelled = false;
		struct pollfd pf[2] = { { fo, POLLIN, 0 }, { fe, POLLIN, 0 } };
		int open_fds = 2;
		while (open_fds > 0) {
			if (cancel && *cancel && !cancelled) { cancelled = true; kill(-pid, SIGTERM); }
			int r = poll(pf, 2, 150);
			if (r < 0 && errno != EINTR) break;
			for (int i = 0; i < 2; i++) {
				if (pf[i].fd < 0 || !(pf[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
				ssize_t n = read(pf[i].fd, buf, sizeof buf - 1);
				if (n <= 0) { close(pf[i].fd); pf[i].fd = -1; open_fds--; continue; }
				buf[n] = 0;
				if (i == 0) { int p = pct_in(buf, (size_t)n); if (p >= 0 && progress) progress(p, ud); }
				else if (errtext->len < 4000) g_string_append_len(errtext, buf, n);
			}
		}
		int st = 0; waitpid(pid, &st, 0); g_spawn_close_pid(pid);
		int code = WIFEXITED(st) ? WEXITSTATUS(st) : 255;
		if (cancelled) { snprintf(err, errn, "Cancelled."); result = 2; }
		else if (code == 0) result = 0;
		else {
			result = code == 1 ? 0 : 1;                        /* 1 is "warning": most files were extracted */
			if (result) {
				if (looks_like_password_problem(errtext->str) || strstr(errtext->str, "Data Error")) snprintf(err, errn, "The password is not correct.");
				else if (code == 7 && with_progress) result = 7;   /* an old 7-Zip that does not know -bsp */
				else {
					char *l = g_strstrip(g_strdup(errtext->str)); char *nl = strchr(l, '\n'); if (nl) *nl = 0;
					snprintf(err, errn, "The files could not be extracted.%s%s", l[0] ? " " : "", l); g_free(l);
				}
			}
		}
	}
	g_string_free(errtext, TRUE); g_free(pw); g_free(outopt); g_free(shcmd); g_ptr_array_free(av, TRUE);
	return result;
}

int arcfs_extract(struct arc *a, const char *dest, char **members, int nm, volatile bool *cancel,
		void (*progress)(int, void *), void *ud, char *err, size_t errn) {
	err[0] = 0;
	if (!arcfs_tool()) { snprintf(err, errn, "7-Zip is not installed."); return 1; }
	g_mkdir_with_parents(dest, 0755);
	/* a folder is named together with what is in it */
	GPtrArray *m = g_ptr_array_new_with_free_func(g_free);
	for (int i = 0; i < nm; i++) {
		g_ptr_array_add(m, g_strdup(members[i]));
		bool is_dir = false; size_t ml = strlen(members[i]);
		for (int k = 0; k < a->n; k++) if ((a->e[k].dir && !strcmp(a->e[k].path, members[i])) || (!strncmp(a->e[k].path, members[i], ml) && a->e[k].path[ml] == '/')) { is_dir = true; break; }
		if (is_dir) g_ptr_array_add(m, g_strdup_printf("%s/*", members[i]));
	}
	int r = run_extract(a, dest, (char **)m->pdata, (int)m->len, !a->wrapped, cancel, progress, ud, err, errn);
	if (r == 7) { err[0] = 0; r = run_extract(a, dest, (char **)m->pdata, (int)m->len, false, cancel, progress, ud, err, errn); }
	g_ptr_array_free(m, TRUE);
	if (r == 0 && progress) progress(100, ud);
	return r;
}
