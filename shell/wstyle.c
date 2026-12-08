/* Shell styles: see wstyle.h. Plain libc, shared by the compositor and the Personalization page. */
#define _GNU_SOURCE
#include "wstyle.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define PL 4096

void ws_config_dir(char *out, size_t n) {
	const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
	if (x && *x) snprintf(out, n, "%s/wayhorn", x); else snprintf(out, n, "%s/.config/wayhorn", h ? h : ".");
}
static void sub(char *out, size_t n, const char *rel) { char c[PL]; ws_config_dir(c, sizeof c); snprintf(out, n, "%s/%s", c, rel); }
static void merged_dir(char *out, size_t n) {
	const char *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME");
	if (x && *x) snprintf(out, n, "%s/wayhorn/assets-merged", x); else snprintf(out, n, "%s/.cache/wayhorn/assets-merged", h ? h : ".");
}
static void mkdirs(const char *path) {
	char b[PL]; snprintf(b, sizeof b, "%s", path);
	for (char *p = b + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(b, 0755); *p = '/'; }
	mkdir(b, 0755);
}
static int rm_cb(const char *p, const struct stat *st, int fl, struct FTW *f) { (void)st; (void)fl; (void)f; return remove(p); }
static void rmtree(const char *p) { nftw(p, rm_cb, 16, FTW_DEPTH | FTW_PHYS); }

static int runv(char *const argv[]) {
	pid_t pid = fork();
	if (pid < 0) return -1;
	if (!pid) { int nul = open("/dev/null", O_RDWR); if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); } execvp(argv[0], argv); _exit(127); }
	int st = 0; waitpid(pid, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
static bool copy_tree(const char *src, const char *dst) {            /* cp -rL: follow links, so what is copied is real files */
	char *a[] = { "cp", "-rL", "--no-preserve=mode,ownership", (char *)src, (char *)dst, NULL };
	return runv(a) == 0;
}
static bool is_dir(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }
static bool exists(const char *p) { struct stat st; return lstat(p, &st) == 0; }

/* ---------- which style is in force ---------- */

bool ws_active(char *id, size_t n) {
	char p[PL], l[200]; sub(p, sizeof p, "style"); id[0] = 0;
	FILE *f = fopen(p, "r"); if (!f) return false;
	while (fgets(l, sizeof l, f)) if (!strncmp(l, "id=", 3)) { l[strcspn(l, "\r\n")] = 0; snprintf(id, n, "%s", l + 3); }
	fclose(f);
	return id[0] != 0;
}
static bool id_ok(const char *id) { if (!id || !*id || strlen(id) > 60 || id[0] == '.') return false; for (; *id; id++) if (!isalnum((unsigned char)*id) && *id != '-' && *id != '_' && *id != ' ') return false; return true; }
bool ws_set_active(const char *id) {
	char c[PL], p[PL]; ws_config_dir(c, sizeof c); mkdirs(c); sub(p, sizeof p, "style");
	if (!id || !*id) { unlink(p); return true; }
	if (!id_ok(id)) return false;
	FILE *f = fopen(p, "w"); if (!f) return false;
	fprintf(f, "id=%s\n", id); fclose(f);
	return true;
}
static void read_ini(const char *dir, struct ws_style *s) {
	char p[PL], l[400]; snprintf(p, sizeof p, "%s/style.ini", dir);
	FILE *f = fopen(p, "r"); if (!f) return;
	while (fgets(l, sizeof l, f)) {
		l[strcspn(l, "\r\n")] = 0;
		if (!strncmp(l, "name=", 5)) snprintf(s->name, sizeof s->name, "%s", l + 5);
		else if (!strncmp(l, "author=", 7)) snprintf(s->author, sizeof s->author, "%s", l + 7);
		else if (!strncmp(l, "description=", 12)) snprintf(s->desc, sizeof s->desc, "%s", l + 12);
	}
	fclose(f);
}
int ws_list(struct ws_style *out, int max) {
	char d[PL]; sub(d, sizeof d, "styles");
	DIR *dir = opendir(d); if (!dir) return 0;
	int n = 0; struct dirent *e;
	while (n < max && (e = readdir(dir))) {
		if (e->d_name[0] == '.' || !id_ok(e->d_name)) continue;
		char p[PL]; snprintf(p, sizeof p, "%s/%s/assets", d, e->d_name);
		if (!is_dir(p)) continue;
		struct ws_style *s = &out[n++]; memset(s, 0, sizeof *s);
		snprintf(s->id, sizeof s->id, "%s", e->d_name); snprintf(s->name, sizeof s->name, "%s", e->d_name);
		snprintf(p, sizeof p, "%s/%s", d, e->d_name); read_ini(p, s);
	}
	closedir(dir);
	for (int i = 1; i < n; i++) for (int k = i; k > 0 && strcasecmp(out[k].name, out[k - 1].name) < 0; k--) { struct ws_style t = out[k]; out[k] = out[k - 1]; out[k - 1] = t; }
	return n;
}

/* ---------- the merged assets folder ---------- */

static int cmp_s(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
/* srcs[0] wins over srcs[1] over srcs[2]; a NULL is a layer with nothing here */
static void merge(char *srcs[3], const char *out) {
	char *names[8192]; int nn = 0;
	for (int i = 0; i < 3; i++) {
		if (!srcs[i]) continue;
		DIR *d = opendir(srcs[i]); if (!d) continue;
		struct dirent *e;
		while ((e = readdir(d)) && nn < 8192) { if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue; names[nn++] = strdup(e->d_name); }
		closedir(d);
	}
	qsort(names, nn, sizeof *names, cmp_s);
	char prev[PL] = "";                               /* the name just done: names[k - 1] is freed by then (it was read after free) */
	for (int k = 0; k < nn; k++) {
		if (k && !strcmp(names[k], prev)) { free(names[k]); continue; }
		snprintf(prev, sizeof prev, "%s", names[k]);
		char *paths[3] = { NULL, NULL, NULL }; struct stat st[3]; int top = -1;
		for (int i = 0; i < 3; i++) {
			if (!srcs[i]) continue;
			char p[PL]; snprintf(p, sizeof p, "%s/%s", srcs[i], names[k]);
			if (stat(p, &st[i]) == 0) { paths[i] = strdup(p); if (top < 0) top = i; }
		}
		char o[PL]; snprintf(o, sizeof o, "%s/%s", out, names[k]);
		if (top >= 0 && S_ISDIR(st[top].st_mode)) {
			int nd = 0, only = -1;
			char *sd[3] = { NULL, NULL, NULL };
			for (int i = 0; i < 3; i++) if (paths[i] && S_ISDIR(st[i].st_mode)) { sd[nd++] = paths[i]; only = i; }
			if (nd == 1 && only == 2) symlink(paths[2], o);                 /* only the stock art has it: link the whole folder */
			else if (nd == 1 && only < 2) symlink(paths[only], o);
			else { mkdir(o, 0755); merge(sd, o); }
		} else if (top >= 0) symlink(paths[top], o);
		for (int i = 0; i < 3; i++) free(paths[i]);
		free(names[k]);
	}
}

static bool build(const char *base) {
	char m[PL], tmp[PL], old[PL], id[64], sd[PL], cd[PL];
	merged_dir(m, sizeof m);
	snprintf(tmp, sizeof tmp, "%s.new", m); snprintf(old, sizeof old, "%s.old", m);
	char par[PL]; snprintf(par, sizeof par, "%s", m); char *sl = strrchr(par, '/'); if (sl) *sl = 0; mkdirs(par);
	rmtree(tmp); rmtree(old);
	if (mkdir(tmp, 0755) != 0) return false;
	char rb[PL]; if (!realpath(base, rb)) { rmtree(tmp); return false; }
	char *layers[3] = { NULL, NULL, rb };
	sub(cd, sizeof cd, "style-custom"); if (is_dir(cd)) layers[0] = cd;
	if (ws_active(id, sizeof id) && id_ok(id)) { char c[PL]; ws_config_dir(c, sizeof c); snprintf(sd, sizeof sd, "%s/styles/%s/assets", c, id); if (is_dir(sd)) layers[1] = sd; }
	merge(layers, tmp);
	char b[PL]; snprintf(b, sizeof b, "%s/.wh-base", tmp); symlink(rb, b);
	if (exists(m)) rename(m, old);
	if (rename(tmp, m) != 0) { if (exists(old)) rename(old, m); return false; }
	rmtree(old);
	return true;
}
bool ws_prepare(const char *base) {
	char b[PL], l[PL]; snprintf(b, sizeof b, "%s/.wh-base", base);       /* handed a merged folder (a restarted compositor): go back to the stock art */
	ssize_t r = readlink(b, l, sizeof l - 1);
	if (r > 0) { l[r] = 0; base = l; }
	if (!build(base)) return false;
	char m[PL]; merged_dir(m, sizeof m); setenv("WAYHORN_ASSETS", m, 1);
	return true;
}
bool ws_rebuild(void) {
	const char *a = getenv("WAYHORN_ASSETS"); if (!a) return false;
	char b[PL], l[PL]; snprintf(b, sizeof b, "%s/.wh-base", a);
	ssize_t r = readlink(b, l, sizeof l - 1);
	if (r <= 0) return false;                                          /* not a merged folder: nothing to rebuild */
	l[r] = 0;
	return build(l);
}

/* ---------- your own replacements ---------- */

static bool rel_ok(const char *rel) { return rel && *rel && rel[0] != '/' && !strstr(rel, "..") && strlen(rel) < 200; }
int ws_origin(const char *rel) {
	char p[PL], id[64], c[PL]; if (!rel_ok(rel)) return 0;
	sub(p, sizeof p, "style-custom"); strncat(p, "/", sizeof p - strlen(p) - 1); strncat(p, rel, sizeof p - strlen(p) - 1);
	if (exists(p)) return 2;
	if (ws_active(id, sizeof id) && id_ok(id)) { ws_config_dir(c, sizeof c); snprintf(p, sizeof p, "%s/styles/%s/assets/%s", c, id, rel); if (exists(p)) return 1; }
	return 0;
}
bool ws_custom_set(const char *rel, const char *src) {
	if (!rel_ok(rel)) return false;
	char d[PL], p[PL]; sub(d, sizeof d, "style-custom"); snprintf(p, sizeof p, "%s/%s", d, rel);
	char par[PL]; snprintf(par, sizeof par, "%s", p); char *sl = strrchr(par, '/'); if (sl) *sl = 0; mkdirs(par);
	rmtree(p);
	if (is_dir(src)) { mkdirs(p); char s2[PL]; snprintf(s2, sizeof s2, "%s/.", src); return copy_tree(s2, p); }
	return copy_tree(src, p);
}
bool ws_custom_reset(const char *rel) {
	if (!rel_ok(rel)) return false;
	char d[PL], p[PL]; sub(d, sizeof d, "style-custom"); snprintf(p, sizeof p, "%s/%s", d, rel);
	rmtree(p); return true;
}
void ws_custom_clear(void) { char d[PL]; sub(d, sizeof d, "style-custom"); rmtree(d); }

/* ---------- packs ---------- */

static void prune_links(const char *dir) {                          /* an imported pack may not point anywhere else */
	DIR *d = opendir(dir); if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		char p[PL]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		struct stat st; if (lstat(p, &st) != 0) continue;
		if (S_ISLNK(st.st_mode)) unlink(p); else if (S_ISDIR(st.st_mode)) prune_links(p);
	}
	closedir(d);
}
static void unique_id(const char *want, char *out, size_t n) {
	char c[PL], p[PL]; ws_config_dir(c, sizeof c);
	snprintf(out, n, "%s", want);
	for (int k = 2; k < 100; k++) { snprintf(p, sizeof p, "%s/styles/%s", c, out); if (!exists(p)) return; snprintf(out, n, "%s %d", want, k); }
}
static void clean_id(const char *in, char *out, size_t n) {
	size_t j = 0; for (; *in && j + 1 < n; in++) if (isalnum((unsigned char)*in) || *in == '-' || *in == '_' || *in == ' ') out[j++] = *in;
	out[j] = 0; while (j && out[j - 1] == ' ') out[--j] = 0;
	if (!j) snprintf(out, n, "Imported style");
}
bool ws_import(const char *src, char *id_out, size_t n, char *err, size_t en) {
	char c[PL], tmp[PL]; ws_config_dir(c, sizeof c);
	snprintf(tmp, sizeof tmp, "%s/styles/.import-%d", c, (int)getpid()); rmtree(tmp); mkdirs(tmp);
	bool ok;
	if (is_dir(src)) { char s2[PL]; snprintf(s2, sizeof s2, "%s/.", src); ok = copy_tree(s2, tmp); }
	else {
		char *a1[] = { "bsdtar", "-xf", (char *)src, "-C", tmp, NULL };
		char o[PL]; snprintf(o, sizeof o, "-o%s", tmp);
		char *a2[] = { "7zz", "x", "-y", o, "--", (char *)src, NULL }, *a3[] = { "7z", "x", "-y", o, "--", (char *)src, NULL }, *a4[] = { "unzip", "-q", "-o", (char *)src, "-d", tmp, NULL };
		ok = runv(a1) == 0 || runv(a2) == 0 || runv(a3) == 0 || runv(a4) == 0;
	}
	prune_links(tmp);
	char root[PL]; snprintf(root, sizeof root, "%s", tmp);
	char ap[PL]; snprintf(ap, sizeof ap, "%s/assets", root);
	if (ok && !is_dir(ap)) {                                           /* a pack that was zipped with its folder: look one level down */
		DIR *d = opendir(tmp); struct dirent *e;
		while (d && (e = readdir(d))) { if (e->d_name[0] == '.') continue; char q[PL]; snprintf(q, sizeof q, "%s/%s/assets", tmp, e->d_name); if (is_dir(q)) { snprintf(root, sizeof root, "%s/%s", tmp, e->d_name); snprintf(ap, sizeof ap, "%s", q); break; } }
		if (d) closedir(d);
	}
	if (!ok || !is_dir(ap)) { snprintf(err, en, ok ? "This is not a Wayhorn style: it has no assets folder." : "The file could not be opened (it needs bsdtar, 7-Zip or unzip)."); rmtree(tmp); return false; }
	struct ws_style s; memset(&s, 0, sizeof s); read_ini(root, &s);
	char base[96]; if (s.name[0]) clean_id(s.name, base, sizeof base); else { const char *bn = strrchr(src, '/'); char t[96]; snprintf(t, sizeof t, "%s", bn ? bn + 1 : src); char *dot = strrchr(t, '.'); if (dot) *dot = 0; clean_id(t, base, sizeof base); }
	char id[96]; unique_id(base, id, sizeof id);
	char dst[PL]; snprintf(dst, sizeof dst, "%s/styles/%s", c, id);
	if (rename(root, dst) != 0) { snprintf(err, en, "Could not install the style."); rmtree(tmp); return false; }
	rmtree(tmp);
	snprintf(id_out, n, "%s", id);
	return true;
}
bool ws_export(const char *id, const char *dest, char *err, size_t en) {
	char c[PL], d[PL]; ws_config_dir(c, sizeof c);
	if (!id_ok(id)) { snprintf(err, en, "Unknown style."); return false; }
	snprintf(d, sizeof d, "%s/styles/%s", c, id);
	unlink(dest);
	char *a1[] = { "bsdtar", "--format", "zip", "-cf", (char *)dest, "-C", d, ".", NULL };
	if (runv(a1) == 0) return true;
	unlink(dest);
	char *a2[] = { "zip", "-qr", (char *)dest, ".", NULL };
	char cwd[PL]; if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0;
	if (chdir(d) == 0) { int r = runv(a2); if (cwd[0] && chdir(cwd)) { } if (r == 0) return true; }
	snprintf(err, en, "Could not create the file (it needs bsdtar or zip).");
	return false;
}
bool ws_save_current(const char *name, char *id_out, size_t n) {
	char c[PL], base[96], id[96], dst[PL], cur[64];
	ws_config_dir(c, sizeof c); clean_id(name, base, sizeof base); unique_id(base, id, sizeof id);
	snprintf(dst, sizeof dst, "%s/styles/%s", c, id);
	char ad[PL]; snprintf(ad, sizeof ad, "%s/assets", dst); mkdirs(ad);
	if (ws_active(cur, sizeof cur) && id_ok(cur)) { char s[PL]; snprintf(s, sizeof s, "%s/styles/%s/assets/.", c, cur); copy_tree(s, ad); }
	char cd[PL]; sub(cd, sizeof cd, "style-custom");
	if (is_dir(cd)) { char s[PL]; snprintf(s, sizeof s, "%s/.", cd); copy_tree(s, ad); }
	char ini[PL]; snprintf(ini, sizeof ini, "%s/style.ini", dst);
	FILE *f = fopen(ini, "w"); if (f) { const char *u = getenv("USER"); fprintf(f, "name=%s\nauthor=%s\ndescription=Saved from Wayhorn\n", id, u ? u : ""); fclose(f); }
	snprintf(id_out, n, "%s", id);
	return true;
}
bool ws_delete(const char *id) {
	if (!id_ok(id)) return false;
	char c[PL], d[PL], cur[64]; ws_config_dir(c, sizeof c); snprintf(d, sizeof d, "%s/styles/%s", c, id);
	if (ws_active(cur, sizeof cur) && !strcmp(cur, id)) ws_set_active("");
	rmtree(d); return true;
}
