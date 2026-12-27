/* diskops.h: what Disk Management knows and does about disks, without any window: the scan (lsblk + sysfs, no root needed), and
 * the helper, which runs as root from pkexec and carries out one operation per line. Included once, by diskmgmt.c.
 *
 * All positions and sizes are in 512-byte units, as sysfs has them, whatever the disk's own sector size.
 *
 * The helper trusts nothing it is told. A partition is named by its disk, start and size, and must still be exactly there; it is
 * opened O_EXCL first, which the kernel refuses while it is mounted, swapped on, or held by LUKS / LVM / RAID; new places are
 * checked against the table on the disk, not the one on the screen. Values reach the tools as arguments, never through a shell. */
#pragma once
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/blkpg.h>
#include <linux/fs.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef long long ll;
#define MIB 2048LL                                       /* 1 MiB in 512-byte units: what partitions are aligned to */
enum { K_PRIMARY, K_EXTENDED, K_LOGICAL, K_WHOLE };      /* K_WHOLE: a file system on the bare disk, no partition table */
struct part {
	char name[64], fs[32], label[128], type[64], tname[96], mount[256];
	int num, kind; ll start, size, fssize, avail;        /* fssize, avail: bytes; -1 not known */
	bool used, active, pending;                          /* used: mounted, swapped on or held; pending: not on the disk yet */
};
#define MAXP 64
#define MAXD 24
struct disk {
	char name[64], model[128], pt[16], tran[16]; ll size; int lsec;
	bool rom, rm, ro, media; struct part p[MAXP]; int np;
};
struct model { struct disk d[MAXD]; int nd; };

/* ---------- running tools ---------- */
static bool tool_path(const char *t, char *out, size_t n) {
	static const char *dirs[] = { "/usr/sbin", "/sbin", "/usr/bin", "/bin", "/usr/local/sbin", "/run/current-system/sw/bin", NULL };
	for (int i = 0; dirs[i]; i++) { snprintf(out, n, "%s/%s", dirs[i], t); if (access(out, X_OK) == 0) return true; }
	return false;
}
static bool have(const char *t) { char p[256]; return tool_path(t, p, sizeof p); }
static int run_in(const char *in, char *out, size_t n, char *const av[]) {   /* in on stdin, stdout and stderr together; the exit status */
	char path[256]; if (n) out[0] = 0;
	if (!tool_path(av[0], path, sizeof path)) { snprintf(out, n, "%s is not installed", av[0]); return 127; }
	int a[2], b[2]; if (pipe2(a, O_CLOEXEC)) return -1; if (pipe2(b, O_CLOEXEC)) { close(a[0]); close(a[1]); return -1; }
	pid_t pid = fork();
	if (pid == 0) { dup2(a[0], 0); dup2(b[1], 1); dup2(b[1], 2); setenv("LC_ALL", "C", 1); signal(SIGPIPE, SIG_DFL); execv(path, av); _exit(127); }
	close(a[0]); close(b[1]);
	if (pid < 0) { close(a[1]); close(b[0]); return -1; }
	if (in && write(a[1], in, strlen(in)) < 0) {}
	close(a[1]);
	size_t k = 0; ssize_t r; char tmp[4096];
	while ((r = read(b[0], tmp, sizeof tmp)) > 0 || (r < 0 && errno == EINTR)) {
		if (r < 0) continue;
		size_t c = (size_t)r; if (n && k + c > n - 1) c = n - 1 - k;
		memcpy(out + k, tmp, c); k += c;
	}
	if (n) out[k] = 0;
	close(b[0]);
	int st = 0; while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* ---------- file systems ---------- */
struct fsinfo { const char *id, *name, *mk, *gpt, *mbr; int label_max; bool grow, shrink; const char *resize; };
#define T_LINUX "0FC63DAF-8483-4772-8E79-3D69D8477DE4"
#define T_BASIC "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"
#define T_SWAP  "0657FD6D-A4AB-43C4-84E5-0933C84B4F4F"
#define T_ESP   "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
static const struct fsinfo fss[] = {
	{ "ext4", "ext4", "mkfs.ext4", T_LINUX, "83", 16, true, true, "resize2fs" },
	{ "xfs", "XFS", "mkfs.xfs", T_LINUX, "83", 12, true, false, "xfs_growfs" },
	{ "btrfs", "Btrfs", "mkfs.btrfs", T_LINUX, "83", 64, true, false, "btrfs" },
	{ "ntfs", "NTFS", "mkfs.ntfs", T_BASIC, "7", 32, true, true, "ntfsresize" },
	{ "vfat", "FAT32", "mkfs.vfat", T_BASIC, "c", 11, false, false, NULL },
	{ "exfat", "exFAT", "mkfs.exfat", T_BASIC, "7", 11, false, false, NULL },
	{ "swap", "Linux swap", "mkswap", T_SWAP, "82", 15, true, true, "mkswap" },
	{ "ext3", "ext3", "mkfs.ext3", T_LINUX, "83", 16, true, true, "resize2fs" },
	{ "ext2", "ext2", "mkfs.ext2", T_LINUX, "83", 16, true, true, "resize2fs" },
};
#define NFS ((int)(sizeof fss / sizeof *fss))
static const struct fsinfo *fs_of(const char *id) { for (int i = 0; i < NFS; i++) if (!strcmp(fss[i].id, id)) return &fss[i]; return NULL; }
static const char *fs_name(const char *id) {
	const struct fsinfo *f = fs_of(id);
	return f ? f->name : !strcmp(id, "crypto_LUKS") ? "LUKS" : !strcmp(id, "LVM2_member") ? "LVM" : !strcmp(id, "linux_raid_member") ? "RAID" : id;
}
static bool fs_can(const char *id, bool grow) {          /* can its size be changed here? A partition with nothing in it always can */
	if (!id[0]) return true;
	const struct fsinfo *f = fs_of(id); return f && (grow ? f->grow : f->shrink) && f->resize && have(f->resize);
}
static ll fs_min(const char *id) { return (!strcmp(id, "xfs") ? 300 : !strcmp(id, "btrfs") ? 256 : !strcmp(id, "vfat") ? 33 : 8) * MIB; }
static bool label_ok(const char *fs, const char *l) {
	const struct fsinfo *f = fs_of(fs); if (!l[0]) return true; if (!f || (int)strlen(l) > f->label_max || l[0] == '-') return false;
	for (const char *c = l; *c; c++) if ((unsigned char)*c < 32 || *c == 127 || (!strcmp(fs, "vfat") && ((unsigned char)*c > 126 || strchr("*?.,;:/\\|+=<>[]\"", *c)))) return false;
	return true;
}

/* ---------- the scan ---------- */
static ll sysfs_ll(const char *a, const char *b, const char *c) {
	char p[400], t[64] = ""; snprintf(p, sizeof p, "/sys/class/block/%s%s%s", a, b, c);
	FILE *f = fopen(p, "r"); if (!f) return -1; if (!fgets(t, sizeof t, f)) t[0] = 0; fclose(f); return t[0] ? atoll(t) : -1;
}
static void unhex(char *s) { char *o = s; for (; *s; s++) { unsigned v; if (s[0] == '\\' && s[1] == 'x' && sscanf(s + 2, "%2x", &v) == 1) { *o++ = (char)v; s += 3; } else *o++ = *s; } *o = 0; }
static void kv(const char *line, const char *key, char *out, size_t n) {     /* KEY="value" out of one line of lsblk -P */
	char pat[48]; snprintf(pat, sizeof pat, "%s=\"", key); out[0] = 0; size_t pl = strlen(pat);
	for (const char *p = strstr(line, pat); p; p = strstr(p + 1, pat)) if (p == line || p[-1] == ' ') {
		p += pl; size_t k = strcspn(p, "\""); if (k > n - 1) k = n - 1; memcpy(out, p, k); out[k] = 0; unhex(out);
		for (char *c = out; *c; c++) if ((unsigned char)*c < 32) *c = ' ';
		for (size_t e = strlen(out); e && out[e - 1] == ' '; e--) out[e - 1] = 0;
		return;
	}
}
static int part_cmp(const void *a, const void *b) {
	const struct part *x = a, *y = b; if (x->start != y->start) return x->start < y->start ? -1 : 1;
	return (x->kind != K_EXTENDED) - (y->kind != K_EXTENDED);
}
static ll extended_size(const char *disk, const char *name, ll start) {      /* sysfs says 1 KiB for an extended partition: udev's record, or the table itself */
	char p[300], t[256] = ""; ll r = 0; snprintf(p, sizeof p, "/sys/class/block/%s/dev", name);
	FILE *f = fopen(p, "r"); if (f) { if (!fgets(t, sizeof t, f)) t[0] = 0; fclose(f); }
	t[strcspn(t, "\n")] = 0; snprintf(p, sizeof p, "/run/udev/data/b%.60s", t); f = fopen(p, "r");
	if (f) { while (fgets(t, sizeof t, f)) if (sscanf(t, "E:ID_PART_ENTRY_SIZE=%lld", &r) == 1) break; fclose(f); }
	if (r > 2) return r;
	static char out[32768]; char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", disk); char *av[] = { "sfdisk", "--dump", dev, NULL };
	if (run_in(NULL, out, sizeof out, av)) return 2;
	for (char *l = out; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) { char *s = strstr(l, "start="), *z = strstr(l, "size="), *e = strchr(l, '\n'); if (s && z && (!e || (s < e && z < e)) && atoll(s + 6) == start) return atoll(z + 5); }
	return 2;
}
static void probe(const char *name, struct part *p) {     /* as root: what is really on the partition now, not what udev remembers */
	static char out[8192]; char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", name); if (access(dev, R_OK)) return;
	char *av[] = { "blkid", "-p", "-o", "export", dev, NULL }; int rc = run_in(NULL, out, sizeof out, av); if (rc && rc != 2) return;
	p->fs[0] = p->label[0] = 0;
	for (char *l = out; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		char v[160]; size_t k = 0; const char *e = strchr(l, '='); if (!e || (strchr(l, '\n') && e > strchr(l, '\n'))) continue;
		for (const char *c = e + 1; *c && *c != '\n' && k < sizeof v - 1; c++) { if (*c == '\\' && c[1] && c[1] != '\n') c++; v[k++] = (unsigned char)*c < 32 ? ' ' : *c; } v[k] = 0;
		if (!strncmp(l, "TYPE=", 5)) snprintf(p->fs, sizeof p->fs, "%.31s", v); else if (!strncmp(l, "LABEL=", 6)) snprintf(p->label, sizeof p->label, "%.127s", v);
		else if (!strncmp(l, "PART_ENTRY_TYPE=", 16)) snprintf(p->type, sizeof p->type, "%.63s", v); else if (!strncmp(l, "PART_ENTRY_FLAGS=", 17)) p->active = !strcmp(v, "0x80");
	}
}
static void udev_kv(const char *name, const char *key, char *out, size_t n) {    /* what udev noted about a disk: for an lsblk built without it (Alpine), which as a user sees no file systems */
	char p[300], t[300] = ""; if (out[0]) return; snprintf(p, sizeof p, "/sys/class/block/%.60s/dev", name);
	FILE *f = fopen(p, "r"); if (f) { if (!fgets(t, sizeof t, f)) t[0] = 0; fclose(f); }
	t[strcspn(t, "\n")] = 0; snprintf(p, sizeof p, "/run/udev/data/b%.60s", t); f = t[0] ? fopen(p, "r") : NULL; if (!f) return;
	size_t k = strlen(key);
	while (fgets(t, sizeof t, f)) if (!strncmp(t, "E:", 2) && !strncmp(t + 2, key, k) && t[2 + k] == '=') { t[strcspn(t, "\n")] = 0; snprintf(out, n, "%s", t + 3 + k); unhex(out); break; }
	fclose(f);
}
static struct disk *find_disk(struct model *m, const char *name) { for (int i = 0; i < m->nd; i++) if (!strcmp(m->d[i].name, name)) return &m->d[i]; return NULL; }
static bool scan(struct model *m) {
	static char out[262144]; memset(m, 0, sizeof *m);
	char *av[] = { "lsblk", "-P", "-b", "-o", "NAME,PKNAME,TYPE,SIZE,FSTYPE,LABEL,PARTTYPE,PARTTYPENAME,PARTFLAGS,PTTYPE,MOUNTPOINT,FSAVAIL,FSSIZE,MODEL,TRAN,RM,RO,LOG-SEC", NULL };
	if (run_in(NULL, out, sizeof out, av)) return false;
	struct { char dev[64]; int d, p; } owner[256]; int no = 0;                /* which partition a LUKS / LVM device sits on */
	char *sv = NULL;
	for (char *l = strtok_r(out, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
		char name[64], pk[64], type[16], fs[32], label[128], mnt[256], t[128];
		kv(l, "NAME", name, sizeof name); kv(l, "PKNAME", pk, sizeof pk); kv(l, "TYPE", type, sizeof type); kv(l, "FSTYPE", fs, sizeof fs); kv(l, "LABEL", label, sizeof label); kv(l, "MOUNTPOINT", mnt, sizeof mnt);
		if (!strncmp(name, "zram", 4) || !strncmp(name, "ram", 3) || !strcmp(type, "loop") || strchr(name, '/')) continue;
		if (!strncmp(name, "fd", 2) && sysfs_ll(name, "/size", "") <= 8) continue;             /* an empty floppy drive (virtual machines have one) */
		if (geteuid()) { udev_kv(name, "ID_FS_TYPE", fs, sizeof fs); udev_kv(name, "ID_FS_LABEL_ENC", label, sizeof label); }
		ll avail = -1, fssize = -1; kv(l, "FSAVAIL", t, sizeof t); if (t[0]) avail = atoll(t); kv(l, "FSSIZE", t, sizeof t); if (t[0]) fssize = atoll(t);
		if (!strcmp(type, "disk") || !strcmp(type, "rom")) {
			if (m->nd == MAXD) continue;
			struct disk *d = &m->d[m->nd]; snprintf(d->name, sizeof d->name, "%s", name); d->rom = !strcmp(type, "rom");
			d->size = sysfs_ll(name, "/size", ""); if (d->size < 0) d->size = 0; d->media = d->size > 0;
			kv(l, "MODEL", d->model, sizeof d->model); kv(l, "TRAN", d->tran, sizeof d->tran); kv(l, "PTTYPE", d->pt, sizeof d->pt); if (geteuid()) udev_kv(name, "ID_PART_TABLE_TYPE", d->pt, sizeof d->pt);
			kv(l, "RM", t, sizeof t); d->rm = t[0] == '1'; kv(l, "RO", t, sizeof t); d->ro = t[0] == '1'; kv(l, "LOG-SEC", t, sizeof t); d->lsec = atoi(t) >= 512 ? atoi(t) : 512;
			if (d->rom && !fs[0]) d->media = false;
			if (geteuid() == 0 && !d->pt[0] && d->media && !fs[0]) { struct part w = { 0 }; probe(name, &w); snprintf(fs, sizeof fs, "%s", w.fs); snprintf(label, sizeof label, "%s", w.label); }
			if (!d->pt[0] && !fs[0] && d->media && !d->rom) {        /* without udev lsblk does not know an empty table: asked directly (root only) */
				char dev[80], o[64] = ""; snprintf(dev, sizeof dev, "/dev/%s", name); char *q[] = { "blkid", "-p", "-s", "PTTYPE", "-o", "value", dev, NULL };
				if (access(dev, R_OK) == 0 && run_in(NULL, o, sizeof o, q) == 0) { o[strcspn(o, "\n")] = 0; snprintf(d->pt, sizeof d->pt, "%.15s", o); }
			}
			if (fs[0] && !d->pt[0] && d->media) {
				struct part *p = &d->p[d->np++]; p->kind = K_WHOLE; p->size = d->size; p->avail = avail; p->fssize = fssize; snprintf(p->name, sizeof p->name, "%s", name);
				snprintf(p->fs, sizeof p->fs, "%s", fs); snprintf(p->label, sizeof p->label, "%s", label); snprintf(p->mount, sizeof p->mount, "%s", mnt); p->used = mnt[0] != 0;
				if (no < 256) { snprintf(owner[no].dev, 64, "%s", name); owner[no].d = m->nd; owner[no++].p = 0; }
			}
			m->nd++; continue;
		}
		struct disk *d = !strcmp(type, "part") ? find_disk(m, pk) : NULL;
		if (d) {
			if (d->np == MAXP) continue;
			struct part *p = &d->p[d->np]; memset(p, 0, sizeof *p); snprintf(p->name, sizeof p->name, "%s", name);
			p->num = (int)sysfs_ll(name, "/partition", ""); p->start = sysfs_ll(name, "/start", ""); p->size = sysfs_ll(name, "/size", "");
			snprintf(p->fs, sizeof p->fs, "%s", fs); snprintf(p->label, sizeof p->label, "%s", label); snprintf(p->mount, sizeof p->mount, "%s", mnt);
			kv(l, "PARTTYPE", p->type, sizeof p->type); if (geteuid()) udev_kv(name, "ID_PART_ENTRY_TYPE", p->type, sizeof p->type); kv(l, "PARTTYPENAME", p->tname, sizeof p->tname); kv(l, "PARTFLAGS", t, sizeof t); p->active = !strcmp(d->pt, "dos") && !strcmp(t, "0x80");
			if (geteuid() == 0) probe(name, p);
			p->avail = avail; p->fssize = fssize; p->used = mnt[0] != 0;
			char h[200]; snprintf(h, sizeof h, "/sys/class/block/%s/holders", name); DIR *hd = opendir(h); struct dirent *e;
			if (hd) { while ((e = readdir(hd))) if (e->d_name[0] != '.') p->used = true; closedir(hd); }
			if (!strcmp(d->pt, "dos")) {
				p->kind = p->num > 4 ? K_LOGICAL : K_PRIMARY;
				if (!strcmp(p->type, "0x5") || !strcmp(p->type, "0xf") || !strcmp(p->type, "0x85")) { p->kind = K_EXTENDED; p->fs[0] = 0; p->size = extended_size(d->name, name, p->start); }
			}
			if (no < 256) { snprintf(owner[no].dev, 64, "%s", name); owner[no].d = (int)(d - m->d); owner[no++].p = d->np; }
			d->np++; continue;
		}
		for (int i = 0; i < no; i++) if (!strcmp(owner[i].dev, pk)) {             /* an open LUKS volume, a logical volume...: its mount belongs to the partition */
			struct part *p = &m->d[owner[i].d].p[owner[i].p]; p->used = true;
			if (mnt[0] && !p->mount[0]) { snprintf(p->mount, sizeof p->mount, "%s", mnt); p->avail = avail; p->fssize = fssize; }
			if (no < 256) { snprintf(owner[no].dev, 64, "%s", name); owner[no].d = owner[i].d; owner[no].p = owner[i].p; no++; }
			break;
		}
	}
	for (int i = 0; i < m->nd; i++) qsort(m->d[i].p, m->d[i].np, sizeof(struct part), part_cmp);
	return true;
}
/* the scan as text, one line each: the program can also be shown the helper's own view */
static void scan_print(const struct model *m, FILE *f) {
	for (int i = 0; i < m->nd; i++) {
		const struct disk *d = &m->d[i];
		fprintf(f, "D\t%s\t%s\t%s\t%s\t%lld\t%d\t%d\t%d\t%d\t%d\n", d->name, d->model, d->pt, d->tran, d->size, d->lsec, d->rom, d->rm, d->ro, d->media);
		for (int k = 0; k < d->np; k++) { const struct part *p = &d->p[k];
			fprintf(f, "P\t%s\t%s\t%s\t%s\t%s\t%s\t%d\t%d\t%lld\t%lld\t%lld\t%lld\t%d\t%d\n", p->name, p->fs, p->label, p->type, p->tname, p->mount, p->num, p->kind, p->start, p->size, p->fssize, p->avail, p->used, p->active); }
	}
}
static int split(char *l, char **f, int max) { int n = 0; while (n < max) { f[n++] = l; char *t = strchr(l, '\t'); if (!t) break; *t = 0; l = t + 1; } return n; }
static void scan_line(struct model *m, char *l) {
	char *f[16];
	if (l[0] == 'D' && split(l, f, 16) == 11 && m->nd < MAXD) {
		struct disk *d = &m->d[m->nd++]; memset(d, 0, sizeof *d);
		snprintf(d->name, sizeof d->name, "%s", f[1]); snprintf(d->model, sizeof d->model, "%s", f[2]); snprintf(d->pt, sizeof d->pt, "%s", f[3]); snprintf(d->tran, sizeof d->tran, "%s", f[4]);
		d->size = atoll(f[5]); d->lsec = atoi(f[6]); d->rom = atoi(f[7]); d->rm = atoi(f[8]); d->ro = atoi(f[9]); d->media = atoi(f[10]);
	} else if (l[0] == 'P' && m->nd && split(l, f, 16) == 15 && m->d[m->nd - 1].np < MAXP) {
		struct disk *d = &m->d[m->nd - 1]; struct part *p = &d->p[d->np++]; memset(p, 0, sizeof *p);
		snprintf(p->name, sizeof p->name, "%s", f[1]); snprintf(p->fs, sizeof p->fs, "%s", f[2]); snprintf(p->label, sizeof p->label, "%s", f[3]); snprintf(p->type, sizeof p->type, "%s", f[4]);
		snprintf(p->tname, sizeof p->tname, "%s", f[5]); snprintf(p->mount, sizeof p->mount, "%s", f[6]); p->num = atoi(f[7]); p->kind = atoi(f[8]);
		p->start = atoll(f[9]); p->size = atoll(f[10]); p->fssize = atoll(f[11]); p->avail = atoll(f[12]); p->used = atoi(f[13]); p->active = atoi(f[14]);
	}
}

/* ---------- free space ---------- */
struct seg { bool free, in_ext; int p; ll start, size; };                    /* p: the partition's index, -1 for free space */
static ll up_mib(ll v) { return (v + MIB - 1) / MIB * MIB; }
static ll disk_end(const struct disk *d) {               /* GPT keeps its second copy at the end; MBR cannot count past 2^32 sectors */
	ll z = d->size; if (!strcmp(d->pt, "gpt")) z -= 34 * (d->lsec / 512); else if (!strcmp(d->pt, "dos") && z > 4294967295LL * (d->lsec / 512)) z = 4294967295LL * (d->lsec / 512); return z / MIB * MIB;
}
static int segments(const struct disk *d, struct seg *s, int max) {          /* the disk from left to right; what is inside an extended partition follows it */
	int n = 0; ll at = MIB; const ll end = disk_end(d);
#define SEG(...) do { if (n < max) s[n++] = (struct seg){ __VA_ARGS__ }; } while (0)
	if (d->np == 1 && d->p[0].kind == K_WHOLE) { SEG(false, false, 0, 0, d->size); return n; }
	for (int i = 0; i < d->np; i++) {
		const struct part *p = &d->p[i]; if (p->kind == K_LOGICAL) continue;
		if (p->start - up_mib(at) >= MIB) SEG(true, false, -1, up_mib(at), p->start - up_mib(at));
		SEG(false, false, i, p->start, p->size);
		if (p->kind == K_EXTENDED) {
			ll in = p->start, e2 = p->start + p->size;                             /* each logical drive is led by its own record: 1 MiB is kept for it */
			for (int k = 0; k < d->np; k++) { const struct part *q = &d->p[k]; if (q->kind != K_LOGICAL) continue;
				ll a = up_mib(in) + MIB; if (q->start - MIB - a >= MIB) SEG(true, true, -1, a, q->start - MIB - a);
				SEG(false, true, k, q->start, q->size); in = q->start + q->size; }
			ll a = up_mib(in) + MIB, b = e2 / MIB * MIB; if (b - a >= MIB) SEG(true, true, -1, a, b - a);
		}
		at = p->start + p->size;
	}
	if (end - up_mib(at) >= MIB) SEG(true, false, -1, up_mib(at), end - up_mib(at));
#undef SEG
	return n;
}

/* ========== the helper ========== */
static bool hp_dry;
static void hp_log(const char *f, ...) { char b[1024]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); for (char *c = b; *c; c++) if (*c == '\n' || *c == '\r') *c = ' '; printf("log %s\n", b); }
static char hp_err[1024];
static bool fail(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(hp_err, sizeof hp_err, f, a); va_end(a); return false; }
static bool step_in(const char *in, int okmask, const char *const av[]) {    /* one tool; okmask: the exit statuses that are fine, as bits */
	char line[900] = ""; for (int i = 0; av[i]; i++) { size_t k = strlen(line); snprintf(line + k, sizeof line - k, "%s%s", i ? " " : "", av[i]); }
	hp_log("%s", line);
	if (hp_dry) return true;
	static char out[65536]; int rc = run_in(in, out, sizeof out, (char *const *)av);
	if (rc >= 0 && rc < 31 && (okmask >> rc & 1)) return true;
	/* the end of what it said is where the reason is */
	size_t n = strlen(out); while (n && isspace((unsigned char)out[n - 1])) out[--n] = 0;
	const char *t = n > 500 ? out + n - 500 : out; return fail("%s: %s", av[0], t[0] ? t : "it failed");
}
#define STEP(ok, ...) step_in(NULL, ok, (const char *const[]){ __VA_ARGS__, NULL })
static struct model HM;
static struct disk *hp_disk(const char *nm) {
	char name[64]; snprintf(name, sizeof name, "%s", nm);      /* nm may be in HM, which the scan clears */
	if (!name[0] || strchr(name, '/') || strchr(name, '.')) { fail("bad disk name"); return NULL; }
	if (!scan(&HM)) { fail("lsblk could not read the disks"); return NULL; }
	struct disk *d = find_disk(&HM, name);
	if (!d) fail("the disk %s is not there any more", name); else if (d->rom || d->ro || !d->media) { fail("the disk %s cannot be written to", name); return NULL; }
	return d;
}
static struct part *hp_at(struct disk *d, ll start, ll size) {
	for (int i = 0; i < d->np; i++) if (d->p[i].start == start && d->p[i].size == size) return &d->p[i];
	fail("the partitions of %s are not as they were shown: refresh and try again", d->name); return NULL;
}
static bool claim(const char *name) {                    /* nobody else is using it (the kernel says so) */
	if (hp_dry) return true;
	char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", name);
	for (int i = 0; i < 20; i++) { int fd = open(dev, O_RDONLY | O_EXCL | O_CLOEXEC); if (fd >= 0) { close(fd); return true; } if (errno != EBUSY && errno != ENOENT) break; usleep(100000); }   /* udev may be looking at it */
	return fail(errno == EBUSY ? "%s is in use: unmount it first" : "%s cannot be opened", name);
}
static int blkpg(int fd, int what, int num, ll start, ll size) {
	struct blkpg_partition q = { .start = start * 512, .length = size * 512, .pno = num }; struct blkpg_ioctl_arg a = { .op = what, .datalen = sizeof q, .data = &q }; return ioctl(fd, BLKPG, &a);
}
/* The kernel's partitions are brought into line with the table, one by one, so that the others of the disk may stay in use (partx
 * --update does this too, but stops at the first missing number). A partition that is held is only ever resized, never dropped. */
static bool reread(const char *disk) {
	if (hp_dry) return true;
	static char out[32768]; char dev[80], q[300]; snprintf(dev, sizeof dev, "/dev/%s", disk); struct { int n; ll s, z; bool ext, in; } t[MAXP * 2]; int nt = 0;
	char *av[] = { "sfdisk", "--dump", dev, NULL }; if (run_in(NULL, out, sizeof out, av)) return fail("the new partition table could not be read back");
	const ll lb = sysfs_ll(disk, "/queue/logical_block_size", ""); const int k = lb > 512 ? (int)(lb / 512) : 1; char *sv = NULL;
	for (char *l = strtok_r(out, "\n", &sv); l && nt < MAXP * 2; l = strtok_r(NULL, "\n", &sv)) {
		char *c = strstr(l, " : start="), *z = strstr(l, "size="), *y = strstr(l, "type="); if (strncmp(l, "/dev/", 5) || !c || !z) continue;
		char *e = c; while (e > l && isdigit((unsigned char)e[-1])) e--;
		const char *ty = y ? y + 5 : ""; size_t tl = strcspn(ty, ", ");
		t[nt].n = atoi(e); t[nt].s = atoll(c + 9) * k; t[nt].z = atoll(z + 5) * k; t[nt].in = false; t[nt++].ext = (tl == 1 && (*ty == 'f' || *ty == '5')) || (tl == 2 && !strncmp(ty, "85", 2));
	}
	int fd = open(dev, O_RDONLY | O_CLOEXEC); if (fd < 0) return fail("%s: %s", dev, strerror(errno));
	bool ok = true; snprintf(q, sizeof q, "/sys/class/block/%s", disk); DIR *d = opendir(q); struct dirent *e;
	while (d && (e = readdir(d))) {
		if (strncmp(e->d_name, disk, strlen(disk))) continue;
		const int n = (int)sysfs_ll(e->d_name, "/partition", ""); if (n < 1) continue;
		const ll st = sysfs_ll(e->d_name, "/start", ""), sz = sysfs_ll(e->d_name, "/size", ""); int i = 0; while (i < nt && t[i].n != n) i++;
		if (i < nt && t[i].s == st) { t[i].in = true; if (!t[i].ext && t[i].z != sz && blkpg(fd, BLKPG_RESIZE_PARTITION, n, st, t[i].z)) ok = fail("the kernel did not take the new size of %s: %s", e->d_name, strerror(errno)); }
		else { int tries = 0; while (blkpg(fd, BLKPG_DEL_PARTITION, n, 0, 0) && errno == EBUSY && ++tries < 20) usleep(100000);
			if (tries == 20) ok = fail("the kernel still has %s: restart the computer before going on", e->d_name); }
	}
	if (d) closedir(d);
	for (int i = 0; ok && i < nt; i++) if (!t[i].in && blkpg(fd, BLKPG_ADD_PARTITION, t[i].n, t[i].s, t[i].ext ? 2 : t[i].z)) ok = fail("the kernel did not take partition %d of %s: %s", t[i].n, disk, strerror(errno));
	close(fd);
	char *a2[] = { "udevadm", "settle", "--timeout=10", NULL }; if (access("/run/udev", F_OK) == 0) run_in(NULL, out, sizeof out, a2);
	return ok;
}
static bool table(const char *disk, const char *in, const char *num, bool append) {
	char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", disk);
	hp_log("partition table of %s: %s", disk, in);
	if (append ? !step_in(in, 1, (const char *const[]){ "sfdisk", "--no-reread", "--no-tell-kernel", "--wipe", "never", "--append", dev, NULL })
	           : !step_in(in, 1, (const char *const[]){ "sfdisk", "--no-reread", "--no-tell-kernel", "--wipe", "never", "-N", num, dev, NULL })) return false;
	return reread(disk);
}
static bool set_geometry(struct disk *d, struct part *p, ll start, ll size) {      /* and checks that the kernel sees it */
	char in[128], num[16]; int k = d->lsec / 512; snprintf(in, sizeof in, "start=%lld, size=%lld\n", start / k, size / k); snprintf(num, sizeof num, "%d", p->num);
	if (!table(d->name, in, num, false)) return false;
	if (!hp_dry && (sysfs_ll(p->name, "/start", "") != start || (p->kind != K_EXTENDED && sysfs_ll(p->name, "/size", "") != size))) return fail("the kernel did not take the new size of %s: restart the computer before going on", p->name);
	p->start = start; p->size = size; return true;
}
static bool set_type(struct disk *d, struct part *p, const char *type) {
	char dev[80], num[16]; snprintf(dev, sizeof dev, "/dev/%s", d->name); snprintf(num, sizeof num, "%d", p->num);
	return STEP(1, "sfdisk", "--no-reread", "--no-tell-kernel", "--part-type", dev, num, type) && reread(d->name);
}
static bool zero_fill(const char *dev, ll size) {
	hp_log("writing zeros to %s", dev); if (hp_dry) return true;
	int fd = open(dev, O_WRONLY | O_EXCL | O_CLOEXEC); if (fd < 0) return fail("%s: %s", dev, strerror(errno));
	size_t bs = 4 << 20; char *b = calloc(1, bs); int last = -1; bool ok = b != NULL;
	for (ll o = 0, n = size * 512; ok && o < n; ) { ssize_t w = pwrite(fd, b, n - o < (ll)bs ? (size_t)(n - o) : bs, o); if (w <= 0) { ok = false; break; } o += w; int pc = (int)(o * 100 / n); if (pc != last) printf("pct %d\n", last = pc); }
	int e = errno; if (ok && fsync(fd)) { ok = false; e = errno; } close(fd); free(b);
	return ok || fail("%s: %s", dev, strerror(e));
}
static bool make_fs(struct disk *d, struct part *p, const char *fs, const char *label, const char *au, bool quick) {
	char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", p->name);
	const struct fsinfo *f = fs_of(fs);
	if (!claim(p->name)) return false;
	if (!quick && !zero_fill(dev, p->size)) return false;
	if (!STEP(1, "wipefs", "--all", dev)) return false;
	if (!fs[0]) return true;
	if (!f) return fail("unknown file system");
	if (!label_ok(fs, label)) return fail("this label cannot be used with %s", f->name);
	const char *av[16]; int n = 0; char b[48]; long a = atol(au); av[n++] = f->mk;
	if (!strncmp(fs, "ext", 3)) { av[n++] = "-F"; av[n++] = "-q"; if (a) { snprintf(b, sizeof b, "%ld", a); av[n++] = "-b"; av[n++] = b; } }
	else if (!strcmp(fs, "xfs")) { av[n++] = "-f"; av[n++] = "-q"; if (a) { snprintf(b, sizeof b, "size=%ld", a); av[n++] = "-b"; av[n++] = b; } }
	else if (!strcmp(fs, "btrfs")) av[n++] = "-f";
	else if (!strcmp(fs, "ntfs")) { av[n++] = "-Q"; av[n++] = "-F"; if (a) { snprintf(b, sizeof b, "%ld", a); av[n++] = "-c"; av[n++] = b; } }
	else if (!strcmp(fs, "vfat")) { av[n++] = "-F"; av[n++] = "32"; if (a) { snprintf(b, sizeof b, "%ld", a / d->lsec > 0 ? a / d->lsec : 1); av[n++] = "-s"; av[n++] = b; } }
	else if (!strcmp(fs, "exfat")) { if (a) { snprintf(b, sizeof b, "%ld", a); av[n++] = "-c"; av[n++] = b; } }
	if (label[0]) { av[n++] = !strcmp(fs, "vfat") ? "-n" : "-L"; av[n++] = label; }
	av[n++] = dev; av[n] = NULL;
	if (!step_in(NULL, 1, av)) return false;
	/* the partition's type says what is in it; an EFI System Partition stays one */
	if (p->kind == K_WHOLE) return true;
	bool gpt = !strcmp(d->pt, "gpt"); if (gpt && !strcasecmp(p->type, T_ESP) && !strcmp(fs, "vfat")) return true;
	if (!gpt && !strcmp(p->type, "0xef") && !strcmp(fs, "vfat")) return true;
	return set_type(d, p, gpt ? f->gpt : f->mbr);
}
static bool check_fs(struct part *p, bool repair) {
	char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", p->name); if (!claim(p->name)) return false;
	if (!strncmp(p->fs, "ext", 3)) return STEP(3, "e2fsck", "-f", repair ? "-y" : "-p", dev);
	if (!strcmp(p->fs, "xfs")) return STEP(1, "xfs_repair", dev);
	if (!strcmp(p->fs, "ntfs")) return STEP(1, "ntfsfix", dev);
	if (!strcmp(p->fs, "vfat")) return STEP(3, "fsck.fat", "-a", "-w", dev);
	if (!strcmp(p->fs, "exfat")) return STEP(3, "fsck.exfat", "-p", dev);
	if (!strcmp(p->fs, "btrfs")) return STEP(1, "btrfs", "check", dev);
	return fail("there is no check for %s", p->fs[0] ? fs_name(p->fs) : "a partition without a file system");
}
static bool shrink_fs(struct part *p, ll size) {
	char dev[80], b[48]; snprintf(dev, sizeof dev, "/dev/%s", p->name);
	if (!p->fs[0] || !strcmp(p->fs, "swap")) return true;
	if (!strncmp(p->fs, "ext", 3)) { snprintf(b, sizeof b, "%llds", size); return STEP(3, "e2fsck", "-f", "-p", dev) && STEP(1, "resize2fs", dev, b); }
	if (!strcmp(p->fs, "ntfs")) {                         /* asked first without writing: ntfsresize then knows whether it fits */
		snprintf(b, sizeof b, "%lld", size * 512);
		return STEP(1, "ntfsresize", "--force", "--force", "--no-action", "--size", b, dev) && STEP(1, "ntfsresize", "--force", "--force", "--size", b, dev);
	}
	return fail("%s cannot be made smaller", fs_name(p->fs));
}
static bool grow_fs(struct part *p) {
	char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", p->name);
	if (!p->fs[0]) return true;
	if (!strncmp(p->fs, "ext", 3)) return (p->used || STEP(3, "e2fsck", "-f", "-p", dev)) && STEP(1, "resize2fs", dev);
	if (!strcmp(p->fs, "ntfs")) return STEP(1, "ntfsresize", "--force", "--force", dev);
	if (!strcmp(p->fs, "xfs") || !strcmp(p->fs, "btrfs")) {   /* these grow while mounted */
		char dir[] = "/tmp/wayhorn-diskXXXXXX"; const char *at = p->mount; bool mine = false;
		if (!p->used && !hp_dry) { if (!mkdtemp(dir)) return fail("no temporary folder"); if (mount(dev, dir, p->fs, MS_NODEV | MS_NOSUID | MS_NOEXEC, NULL)) { int e = errno; rmdir(dir); return fail("%s could not be mounted to extend it: %s", p->name, strerror(e)); } at = dir; mine = true; }
		bool ok = !strcmp(p->fs, "xfs") ? STEP(1, "xfs_growfs", at) : STEP(1, "btrfs", "filesystem", "resize", "max", at);
		if (mine) { if (umount(dir) && ok) ok = fail("%s could not be unmounted: %s", dir, strerror(errno)); rmdir(dir); }
		return ok;
	}
	return fail("%s cannot be made larger", fs_name(p->fs));
}
static bool same_swap(struct part *p) {                  /* a swap area has no contents: it is made again, with its own label and UUID (fstab may name it) */
	char dev[80], id[80] = ""; snprintf(dev, sizeof dev, "/dev/%s", p->name); char *q[] = { "blkid", "-p", "-s", "UUID", "-o", "value", dev, NULL };
	if (!hp_dry && run_in(NULL, id, sizeof id, q)) id[0] = 0;
	id[strcspn(id, "\n")] = 0;
	const char *av[8]; int n = 0; av[n++] = "mkswap"; if (p->label[0]) { av[n++] = "-L"; av[n++] = p->label; } if (strlen(id) == 36) { av[n++] = "-U"; av[n++] = id; } av[n++] = dev; av[n] = NULL;
	return step_in(NULL, 1, av);
}
static bool move_data(struct disk *d, ll from, ll to, ll size) {     /* the partition's contents, copied so that an overlap is never read after it was written */
	hp_log("moving %lld MB on %s", size / MIB, d->name); if (hp_dry) return true;
	char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", d->name);
	int fd = open(dev, O_RDWR | O_CLOEXEC); if (fd < 0) return fail("%s: %s", dev, strerror(errno));
	const ll bs = 8 << 20, n = size * 512, a = from * 512, b = to * 512; char *buf = malloc((size_t)bs); int last = -1; ll done = 0; bool ok = buf != NULL; int e = ENOMEM;
	while (ok && done < n) {
		ll k = n - done < bs ? n - done : bs, off = b < a ? done : n - done - k;
		for (ll g = 0; ok && g < k; ) { ssize_t r = pread(fd, buf + g, (size_t)(k - g), a + off + g); if (r <= 0) { ok = false; e = r ? errno : EIO; } else g += r; }
		for (ll g = 0; ok && g < k; ) { ssize_t r = pwrite(fd, buf + g, (size_t)(k - g), b + off + g); if (r <= 0) { ok = false; e = r ? errno : EIO; } else g += r; }
		done += k; int pc = (int)(done * 100 / n); if (pc != last) printf("pct %d\n", last = pc);
	}
	if (ok && fsync(fd)) { ok = false; e = errno; }
	ioctl(fd, BLKFLSBUF, 0); close(fd); free(buf);
	return ok || fail("the partition could not be moved: %s", strerror(e));
}
static bool hidden_sectors(struct disk *d, struct part *p) {          /* NTFS and FAT write down where they start: Windows does not boot from them otherwise */
	if (hp_dry || (strcmp(p->fs, "ntfs") && strcmp(p->fs, "vfat"))) return true;
	char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", p->name); int fd = open(dev, O_RDWR | O_CLOEXEC); if (fd < 0) return fail("%s: %s", dev, strerror(errno));
	ll s = p->start / (d->lsec / 512); unsigned char b[4] = { (unsigned char)s, (unsigned char)(s >> 8), (unsigned char)(s >> 16), (unsigned char)(s >> 24) };
	unsigned char sec[512]; bool ok = pread(fd, sec, 512, 0) == 512; if (ok) { memcpy(sec + 0x1c, b, 4); ok = pwrite(fd, sec, 512, 0) == 512; }
	if (ok && !strcmp(p->fs, "ntfs")) {                   /* and NTFS keeps a copy of this sector after its last one */
		unsigned char alt[512]; ll n = 0; for (int i = 7; i >= 0; i--) n = n << 8 | sec[0x28 + i];
		const ll at = n * (sec[0x0b] | sec[0x0c] << 8); if (at > 0 && at + 512 <= p->size * 512 && pread(fd, alt, 512, at) == 512 && !memcmp(alt + 3, "NTFS", 4)) ok = pwrite(fd, sec, 512, at) == 512;
	}
	if (fsync(fd)) ok = false;
	close(fd); return ok || fail("%s: the start could not be written", dev);
}
static bool room_for(struct disk *d, struct part *self, ll start, ll size) {   /* aligned, inside the disk, over no other partition */
	if (start < 1 || size < MIB || ((!self || start != self->start) && (start < MIB || start % MIB)) || size > d->size || start + size > d->size - (strcmp(d->pt, "gpt") ? 0 : 34 * (d->lsec / 512))) return fail("the new place is outside the disk");
	const struct part *ext = NULL; for (int i = 0; i < d->np; i++) if (d->p[i].kind == K_EXTENDED) ext = &d->p[i];
	const bool in = self ? self->kind == K_LOGICAL : ext && start > ext->start && start < ext->start + ext->size;
	if (in && (!ext || start < ext->start + 2 || start + size > ext->start + ext->size)) return fail("the new place is outside the extended partition");
	for (int i = 0; i < d->np; i++) { const struct part *q = &d->p[i]; if (q == self || (in && q == ext)) continue;
		if (start < q->start + q->size && q->start < start + size) return fail("the new place is over %s", q->name); }
	return true;
}
static bool ntfs_fix(struct part *p) { char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", p->name); return STEP(1, "ntfsfix", dev); }   /* its second boot sector goes to the new end */
static bool op_change(struct disk *d, struct part *p, ll ns, ll nz) {
	const bool swap = !strcmp(p->fs, "swap"); const ll os = p->start, oz = p->size;
	if (p->kind == K_EXTENDED || p->kind == K_WHOLE) return fail("this cannot be resized");
	if (ns != os && p->kind == K_LOGICAL) return fail("a logical drive cannot be moved");
	const bool online = p->mount[0] && (!strncmp(p->fs, "ext", 3) || !strcmp(p->fs, "xfs") || !strcmp(p->fs, "btrfs"));
	if ((ns != os || nz < oz || !online) && !claim(p->name)) return false;               /* only growing one of these may happen while it is mounted */
	if (nz > oz && !fs_can(p->fs, true)) return fail("%s cannot be made larger", fs_name(p->fs));
	if (nz < oz && !fs_can(p->fs, false)) return fail("%s cannot be made smaller", fs_name(p->fs));
	if (!room_for(d, p, ns, nz)) return false;
	if (ns != os && !swap && p->fs[0] && !check_fs(p, false)) return false;           /* never move something that is already damaged */
	if (nz < oz) { if (!shrink_fs(p, nz) || !set_geometry(d, p, os, nz)) return false; }
	if (ns != os) {
		if (!swap && !move_data(d, os, ns, p->size)) return false;
		if (!set_geometry(d, p, ns, p->size) || !hidden_sectors(d, p)) return false;
	}
	if (nz > p->size) { if (!set_geometry(d, p, ns, nz)) return false; if (!swap && !grow_fs(p)) return false; }
	if (!strcmp(p->fs, "ntfs") && !ntfs_fix(p)) return false;
	return !swap || same_swap(p);
}
static bool op_create(struct disk *d, ll start, ll size, const char *kind, ll estart, ll esize, const char *fs, const char *label, const char *au, bool quick) {
	const bool gpt = !strcmp(d->pt, "gpt"), dos = !strcmp(d->pt, "dos"); const int k = d->lsec / 512; char in[256]; const struct fsinfo *f = fs_of(fs);
	if (!gpt && !dos) return fail("%s has no partition table", d->name);
	if (fs[0] && (!f || !have(f->mk))) return fail("%s cannot be made: %s is not installed", fs, f ? f->mk : fs);
	if (!strcmp(kind, "newext")) {                       /* the fourth partition of an MBR disk: an extended one over the free space, the drive inside it */
		if (!room_for(d, NULL, estart, esize)) return false;
		snprintf(in, sizeof in, "start=%lld, size=%lld, type=f\n", estart / k, esize / k); if (!table(d->name, in, NULL, true)) return false;
		if (!hp_dry && !(d = hp_disk(d->name))) return false;
		kind = "logical";
	}
	if (!hp_dry && !room_for(d, NULL, start, size)) return false;
	if (!strcmp(kind, "extended")) { snprintf(in, sizeof in, "start=%lld, size=%lld, type=f\n", start / k, size / k); return table(d->name, in, NULL, true); }
	snprintf(in, sizeof in, "start=%lld, size=%lld, type=%s\n", start / k, size / k, f ? (gpt ? f->gpt : f->mbr) : gpt ? T_LINUX : "83");
	if (!table(d->name, in, NULL, true)) return false;
	if (hp_dry) return true;
	char dn[64]; snprintf(dn, sizeof dn, "%s", d->name); if (!(d = hp_disk(dn))) return false;
	struct part *p = hp_at(d, start, size); if (!p) return fail("the new partition did not appear");
	return make_fs(d, p, fs, label, au, quick);
}
static bool op_label(struct part *p, const char *label) {
	char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", p->name); if (!label_ok(p->fs, label)) return fail("this label cannot be used with %s", fs_name(p->fs));
	if (!strncmp(p->fs, "ext", 3)) return STEP(1, "tune2fs", "-L", label, dev);
	if (!claim(p->name)) return false;
	if (!strcmp(p->fs, "xfs")) return STEP(1, "xfs_admin", "-L", label[0] ? label : "--", dev);
	if (!strcmp(p->fs, "ntfs")) return STEP(1, "ntfslabel", "--force", dev, label);
	if (!strcmp(p->fs, "vfat")) return label[0] ? STEP(1, "fatlabel", dev, label) : STEP(1, "fatlabel", "-r", dev);
	if (!strcmp(p->fs, "exfat")) return STEP(1, "exfatlabel", dev, label);
	if (!strcmp(p->fs, "swap")) return STEP(1, "swaplabel", "-L", label, dev);
	if (!strcmp(p->fs, "btrfs")) return STEP(1, "btrfs", "filesystem", "label", dev, label);
	return fail("%s has no label", fs_name(p->fs));
}
/* While a queue is carried out udisks must leave its disks alone: the desktop would mount a new volume between two operations */
#define HOLD_RULE "/run/udev/rules.d/90-wayhorn-diskmgmt.rules"
static bool held;
static void hold(bool on) {
	if (hp_dry || access("/run/udev", F_OK) || on == held) return;
	char out[512]; held = on;
	if (on) { mkdir("/run/udev/rules.d", 0755); FILE *f = fopen(HOLD_RULE, "w"); if (f) { fputs("SUBSYSTEM==\"block\", ENV{UDISKS_IGNORE}=\"1\"\n", f); fclose(f); } } else unlink(HOLD_RULE);
	char *a[] = { "udevadm", "control", "--reload", NULL }; run_in(NULL, out, sizeof out, a);
	if (!on) { char *t[] = { "udevadm", "trigger", "--subsystem-match=block", "--action=change", NULL }; run_in(NULL, out, sizeof out, t); }
}
/* the smallest size its contents allow, in 512-byte units, for the Shrink dialog */
static ll min_size(struct part *p) {
	static char out[65536]; char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", p->name);
	if (!p->fs[0] || !strcmp(p->fs, "swap")) return MIB;
	if (!claim(p->name)) return -1;
	if (!strncmp(p->fs, "ext", 3)) {
		char *a[] = { "resize2fs", "-P", dev, NULL }, *b[] = { "dumpe2fs", "-h", dev, NULL }; ll n = 0, bs = 0;
		if (run_in(NULL, out, sizeof out, a) == 0) { char *q = strstr(out, "filesystem: "); if (q) n = atoll(q + 12); }
		if (run_in(NULL, out, sizeof out, b) == 0) { char *q = strstr(out, "Block size:"); if (q) bs = atoll(q + 11); }
		if (n > 0 && bs > 0) { ll u = n * bs / 512; return up_mib(u + u / 50) + MIB; }   /* a little more than it says: it is an estimate */
	} else if (!strcmp(p->fs, "ntfs")) {
		char *a[] = { "ntfsresize", "--info", "--force", "--no-progress-bar", dev, NULL }; run_in(NULL, out, sizeof out, a);
		char *q = strstr(out, "You might resize at "); if (q) { ll u = atoll(q + 20) / 512; return up_mib(u + u / 50) + MIB; }
	}
	fail("the size of its contents could not be read; check the volume for errors first"); return -1;
}
static bool helper_op(char **f, int n) {                 /* verb, disk, start, size, then what the verb needs */
	const char *v = f[0]; if (n < 4) return fail("bad request");
	struct disk *d = hp_disk(f[1]); if (!d) return false; ll start = atoll(f[2]), size = atoll(f[3]);
	char dev[80]; snprintf(dev, sizeof dev, "/dev/%s", d->name);
	if (!strcmp(v, "mktable")) {
		if (n < 5 || size != d->size || (strcmp(f[4], "gpt") && strcmp(f[4], "dos"))) return fail("the disk is not the one that was shown");
		if (!claim(d->name)) return false;
		for (int i = 0; i < d->np; i++) if (d->p[i].used) return fail("%s is in use: unmount it first", d->p[i].name);
		char in[32]; snprintf(in, sizeof in, "label: %s\n", f[4]);
		return STEP(1, "wipefs", "--all", dev) && step_in(in, 1, (const char *const[]){ "sfdisk", "--no-reread", "--no-tell-kernel", "--wipe", "always", dev, NULL }) && reread(d->name);
	}
	if (!strcmp(v, "create")) return n >= 11 ? op_create(d, start, size, f[4], atoll(f[5]), atoll(f[6]), f[7], f[8], f[9], f[10][0] == '1') : fail("bad request");
	struct part *p = hp_at(d, start, size); if (!p) return false;
	char num[16]; snprintf(num, sizeof num, "%d", p->num);
	if (!strcmp(v, "change") && n >= 6) return op_change(d, p, atoll(f[4]), atoll(f[5]));
	if (!strcmp(v, "check")) return check_fs(p, true);
	if (!strcmp(v, "label") && n >= 5) return op_label(p, f[4]);
	if (!strcmp(v, "format") && n >= 8) { if (p->kind == K_EXTENDED) return fail("an extended partition cannot be formatted"); const struct fsinfo *q = fs_of(f[4]); return q && have(q->mk) ? make_fs(d, p, f[4], f[5], f[6], f[7][0] == '1') : fail("this file system cannot be made"); }
	if (p->kind == K_WHOLE) return fail("this disk has no partitions");
	if (!strcmp(v, "delete")) {
		if (p->kind == K_EXTENDED) { for (int i = 0; i < d->np; i++) if (d->p[i].kind == K_LOGICAL) return fail("delete the logical drives first"); }
		else if (!claim(p->name)) return false;
		if (p->kind == K_LOGICAL) for (int i = 0; i < d->np; i++) if (d->p[i].kind == K_LOGICAL && d->p[i].num > p->num && d->p[i].used) return fail("%s is in use, and its number would change: unmount it first", d->p[i].name);
		if (!STEP(1, "sfdisk", "--no-reread", "--no-tell-kernel", "--delete", dev, num)) return false;
		return reread(d->name);
	}
	if (!strcmp(v, "type") && n >= 5) {
		if (p->kind == K_EXTENDED) return fail("an extended partition keeps its type");
		size_t k = strspn(f[4], "0123456789abcdefABCDEF-"); if (!f[4][0] || f[4][k] || k > 36 || f[4][0] == '-') return fail("bad type");
		return set_type(d, p, f[4]);
	}
	if (!strcmp(v, "active") && !strcmp(d->pt, "dos")) return STEP(1, "sfdisk", "--no-reread", "--no-tell-kernel", "--activate", dev, num) && reread(d->name);
	return fail("unknown request");
}
static int helper_main(void) {
	setvbuf(stdout, NULL, _IOLBF, 0); signal(SIGPIPE, SIG_IGN); hp_dry = getenv("WAYHORN_DISKMGMT_DRYRUN") != NULL;
	static char line[2048];
	while (fgets(line, sizeof line, stdin)) {
		line[strcspn(line, "\r\n")] = 0; char *f[16]; int n = split(line, f, 16); hp_err[0] = 0; bool ok = true;
		if (!strcmp(f[0], "quit")) break;
		if (!strcmp(f[0], "hello")) {}
		else if (!strcmp(f[0], "begin")) hold(true);
		else if (!strcmp(f[0], "end")) hold(false);
		else if (!strcmp(f[0], "list")) { ok = scan(&HM) || fail("lsblk could not read the disks"); if (ok) scan_print(&HM, stdout); }
		else if (!strcmp(f[0], "min") && n >= 4) { struct disk *d = hp_disk(f[1]); struct part *p = d ? hp_at(d, atoll(f[2]), atoll(f[3])) : NULL; ll m = p ? min_size(p) : -1; ok = m >= 0; if (ok) printf("min %lld\n", m); }
		else ok = helper_op(f, n);
		if (ok) printf("ok\n"); else { for (char *c = hp_err; *c; c++) if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' '; printf("err %s\n", hp_err[0] ? hp_err : "it failed"); }
	}
	hold(false); return 0;
}
