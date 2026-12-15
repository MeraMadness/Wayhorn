/* Memento's Aero version (included by explorer.c, `wayhorn-explorer --memento [device]`). Memento is the PS2 library manager
   (GTK4, its own repository); this is the same program drawn as Vista's Games Explorer, the Games page of explorer.c with
   another source of games: first the disks that can be opened (PS2 hard disks and SSDs, SD cards and USB drives with OPL's
   folders), then the games on the one opened, with their covers. Memento's core library does the work (built in with
   -Dmemento_src=<Memento's sources>); the disk is read by the helper of the installed Memento, through pkexec when the disk is
   not this user's.
   Phase 1 (2026-12-15): the library. Phase 2: Add games (PS2 .iso / .zso, PS1 .cue, several at once) through Wayhorn's Open
   box, installed one after the other under Vista's copy box, and Delete (with Vista's delete question). Art, cheats, settings,
   saves and homebrew come next. */

#ifdef WITH_MEMENTO
#include "backend.h"
#include "folderfs.h"
#include "ops.h"
#include "tools.h"
#include "ziso.h"
#include "ps1fix.h"
#include "mcfs.h"
#include "redump.h"
#endif

static struct {
	char device[PATH_MAX], name[96];   /* the disk opened, and what to call it */
	int state;                         /* 0 nothing opened, 1 opening, 2 open */
	char error[600];
	volatile int done;                 /* the thread finished: mm_poll() takes over */
	unsigned long long total_mb, used_mb;
	bool reuse;                        /* read the disk again through the helper already running (no second password) */
#ifdef WITH_MEMENTO
	Backend *be; Library *lib, *new_lib; Backend *new_be;
	OpsContext *ops; Ps2gmTools tools; bool tools_ok;
#endif
	char art[PATH_MAX];                /* the disk's pictures on this computer (Memento's cache) */
} MM;

static bool mm_rereading;                           /* the disk is being read again (after a change, or F5) */
static void mm_open_card(const char *name); static void mm_ask_add(void);
static void mm_props_open(int gi); static bool mm_props_poll(void); static void mm_props_apply_cancel(void); static void mm_props_draw(cairo_t *cr, double x, double y, int w, int h);
static void mm_props_apply(bool close); static int mm_props_phase(void); static void ed_lines(int *nl);
#ifdef WITH_MEMENTO
#define GAME_GSM_MODES_N GAME_GSM_MODES
#else
#define GAME_GSM_MODES_N 29
#endif
static bool mm_connected(void) { return MM.state == 2; }
/* where the window is (phase 4): 0 the games, 1 the memory cards (+OPL/VMC), 2 the saves on one card, 3 the programs (APPS) */
static int mm_place;
static struct { char name[96], local[PATH_MAX]; struct { char name[40], title[96]; unsigned kb, files; } s[256]; int n; unsigned free_kb; } MC;
static const char *mm_disk_name(void) { return MM.name; }

/* PS2 serials: the third letter says where the game was sold (SLES PAL, SLUS NTSC-U, SLPS / SLPM NTSC-J, SLKA Korea) */
static const char *mm_region(const char *id) {
	if (strlen(id) < 4) return "";
	switch (id[2]) {
	case 'E': return "PAL";
	case 'U': return "NTSC-U";
	case 'P': case 'J': return "NTSC-J";
	case 'K': return "NTSC-K";
	case 'C': return "NTSC-C";
	default: return id[3] == 'E' ? "PAL" : "";
	}
}
static void mm_size(unsigned long long b, char *o, size_t n) {
	if (!b) { o[0] = 0; return; }
	if (b < 1024 * 1024) { snprintf(o, n, "%llu KB", (b + 1023) / 1024); return; }   /* saves and programs are small */
	if (b >= 1000ULL * 1024 * 1024) snprintf(o, n, "%.1f GB", b / 1073741824.0);
	else snprintf(o, n, "%.0f MB", b / 1048576.0);
}

static const char *const *mm_columns(void) {
	static const char *disks[6] = { "Name", "Type", "Connection", "Device", "", "Size" };
	static const char *lib[6] = { "Name", "Platform", "Region", "Serial", "Disc", "Size" };
	static const char *other[6] = { "Name", "Type", "", "", "", "Size" };
	static const char *saves[6] = { "Name", "Type", "Folder", "Files", "", "Size" };
	return !mm_connected() ? disks : mm_place == 0 ? lib : mm_place == 2 ? saves : other;
}
static void mm_size_kb(unsigned long long b, char *o, size_t n) { if (b < 1024 * 1024 && b) snprintf(o, n, "%llu KB", (b + 1023) / 1024); else { o[0] = 0; } }
static void mm_size(unsigned long long b, char *o, size_t n);
static void mm_row(const struct game *g, const char *col[6], char *buf, size_t n) {
	mm_size(g->bytes, buf, n); if (!buf[0]) mm_size_kb(g->bytes, buf, n);
	col[0] = g->name; col[1] = g->plat; col[2] = g->region; col[3] = g->serial; col[4] = g->disc; col[5] = buf;
	if (g->kind == 3) col[2] = g->dir;                                /* a save: its folder on the card */
}
static int mm_cmp(const struct game *x, const struct game *y, int col) {
	switch (col) {
	case 1: return strcasecmp(x->plat, y->plat);
	case 2: return x->kind == 3 ? strcasecmp(x->dir, y->dir) : strcasecmp(x->region, y->region);
	case 3: return strcasecmp(x->serial, y->serial);
	case 4: return strcasecmp(x->disc, y->disc);
	case 5: return x->bytes < y->bytes ? -1 : x->bytes > y->bytes;
	}
	return 0;
}
static int mm_tip(const struct game *g, char l[][160]) {
	int n = 0; char sz[32]; mm_size(g->bytes, sz, sizeof sz); if (!sz[0]) mm_size_kb(g->bytes, sz, sizeof sz);
	if (g->kind >= 2) {                                                  /* a memory card, a save, a program */
		snprintf(l[n++], 160, "Type: %s", g->plat);
		if (g->kind == 3) { snprintf(l[n++], 160, "Folder: %s", g->dir); snprintf(l[n++], 160, "Files: %s", g->serial); }
		if (sz[0]) snprintf(l[n++], 160, "Size: %s", sz);
		return n;
	}
	if (g->kind == 1) {
		snprintf(l[n++], 160, "Type: %s", g->plat);
		if (g->region[0]) snprintf(l[n++], 160, "Connection: %s", g->region);
		snprintf(l[n++], 160, "Device: %s", g->serial);
		if (sz[0]) snprintf(l[n++], 160, "Size: %s", sz);
		return n;
	}
	snprintf(l[n++], 160, "Platform: %s", g->plat);
	if (g->serial[0]) snprintf(l[n++], 160, "Serial: %s", g->serial);
	if (g->region[0]) snprintf(l[n++], 160, "Region: %s", g->region);
	if (sz[0]) snprintf(l[n++], 160, "Size: %s", sz);
	return n;
}

/* ---- the disks that can be opened (as Memento's Devices tab finds them) ---- */
static bool mm_opl_folder(const char *path) {
	static const char *marks[] = { "DVD", "CD", "POPS", "ART", "CFG", "VMC", "APPS", "CHT", "OPL" };
	for (size_t i = 0; i < sizeof marks / sizeof *marks; i++) { char p[PATH_MAX]; snprintf(p, sizeof p, "%s/%s", path, marks[i]); struct stat st; if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) return true; }
	return false;
}
static struct game *mm_add_disk(const char *name, const char *type, const char *conn, const char *dev, unsigned long long bytes, const char *icon) {
	if (n_games >= GM_MAX) return NULL;
	struct game *g = &games[n_games++]; memset(g, 0, sizeof *g);
	g->kind = 1; snprintf(g->id, sizeof g->id, "%s", dev); snprintf(g->name, sizeof g->name, "%s", name);
	snprintf(g->plat, sizeof g->plat, "%s", type); snprintf(g->region, sizeof g->region, "%s", conn); snprintf(g->serial, sizeof g->serial, "%s", dev);
	snprintf(g->exec, sizeof g->exec, "%s", dev); snprintf(g->icon, sizeof g->icon, "@%s", icon); g->bytes = bytes;
	return g;
}
static void mm_scan_disks(void) {
	n_games = 0;
	const char *bases[2] = { "/run/media", "/media" };
	for (int b = 0; b < 2; b++) {                                            /* mounted cards and sticks with OPL's folders */
		char base[PATH_MAX]; snprintf(base, sizeof base, "%s/%s", bases[b], g_get_user_name());
		GDir *d = g_dir_open(base, 0, NULL); const char *fn;
		while (d && (fn = g_dir_read_name(d))) {
			char p[PATH_MAX]; snprintf(p, sizeof p, "%s/%s", base, fn);
			if (!mm_opl_folder(p)) continue;
			struct statvfs sv; unsigned long long sz = statvfs(p, &sv) == 0 ? (unsigned long long)sv.f_blocks * sv.f_frsize : 0;
			mm_add_disk(fn, "SD card or USB drive", "", p, sz, "driveusb");
		}
		if (d) g_dir_close(d);
	}
	/* whole disks that nothing of this computer has mounted: a PS2 hard disk is not a file system Linux mounts */
	char *out = NULL;
	if (!g_spawn_command_line_sync("lsblk -P -b -o PATH,PKNAME,SIZE,MODEL,TRAN,TYPE,MOUNTPOINT", &out, NULL, NULL, NULL) || !out) return;
	GHashTable *busy = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	char **lines = g_strsplit(out, "\n", -1);
	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; lines[i]; i++) {
			char f[7][200] = { "" }; static const char *keys[7] = { "PATH", "PKNAME", "SIZE", "MODEL", "TRAN", "TYPE", "MOUNTPOINT" };
			for (int k = 0; k < 7; k++) { char pat[24]; snprintf(pat, sizeof pat, "%s=\"", keys[k]); const char *s = strstr(lines[i], pat); if (!s || (s != lines[i] && s[-1] != ' ')) continue; s += strlen(pat); const char *e = strchr(s, '"'); if (e) snprintf(f[k], sizeof f[k], "%.*s", (int)(e - s), s); }
			if (pass == 0) { if (f[1][0] && f[6][0]) g_hash_table_add(busy, g_strdup(f[1])); continue; }
			if (strcmp(f[5], "disk") || !strncmp(f[0], "/dev/zram", 9) || g_hash_table_contains(busy, f[0] + 5) || f[6][0]) continue;
			unsigned long long sz = g_ascii_strtoull(f[2], NULL, 10); if (!sz) continue;   /* a card reader with no card */
			char conn[16]; snprintf(conn, sizeof conn, "%s", f[4]); for (char *c = conn; *c; c++) *c = (char)toupper((unsigned char)*c);
			mm_add_disk(f[3][0] ? f[3] : "Disk", "Hard disk or SSD", conn, f[0], sz, !strcmp(f[4], "usb") ? "driveusb" : "drive");
		}
	g_strfreev(lines); g_free(out); g_hash_table_destroy(busy);
}

/* ---- opening a disk: Memento's helper, in a thread (pkexec waits for the password) ---- */
#ifdef WITH_MEMENTO
static const char *mm_helper(void) {
	static char p[PATH_MAX];
	const char *env = getenv("WAYHORN_MEMENTO_HELPER"); if (env && *env) return env;
	static const char *dirs[] = { "/usr/lib64/memento", "/usr/lib/memento", "/usr/local/lib64/memento", "/usr/local/lib/memento", "/app/lib/memento" };
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) { snprintf(p, sizeof p, "%s/ps2gm-helper", dirs[i]); if (access(p, X_OK) == 0) return p; }
	snprintf(p, sizeof p, "%s/.local/lib/memento/ps2gm-helper", g_get_home_dir()); return access(p, X_OK) == 0 ? p : NULL;
}
static void mm_art_name(GPtrArray *names, GHashTable *seen, const char *id) {
	char *n = g_strdup_printf("%s_COV.png", id);
	if (g_hash_table_add(seen, n)) g_ptr_array_add(names, n);
}
static void *mm_open_thread(void *arg) {
	(void)arg;
	GError *err = NULL; const char *helper = mm_helper();
	if (!helper) snprintf(MM.error, sizeof MM.error, "Memento is not installed: its disk helper (ps2gm-helper) was not found.");
	else {
		bool root = !folder_is(MM.device) && access(MM.device, R_OK | W_OK) != 0;
		Backend *be = MM.reuse ? MM.be : backend_start(MM.device, root, helper, &err);
		Library *lib = be ? backend_library(be, &err) : NULL;
		if (lib) {
			GPtrArray *names = g_ptr_array_new(); GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
			for (guint i = 0; i < lib->games->len; i++) mm_art_name(names, seen, ((LibGame *)g_ptr_array_index(lib->games, i))->id);
			for (guint i = 0; i < lib->vcds->len; i++) { char *id = NULL; if (vcd_name_parse(((LibFile *)g_ptr_array_index(lib->vcds, i))->name, &id, NULL)) mm_art_name(names, seen, id); g_free(id); }
			g_ptr_array_add(names, NULL);
			char *dir = backend_art_cache_dir(MM.device); snprintf(MM.art, sizeof MM.art, "%s", dir ? dir : ""); g_free(dir);
			if (MM.art[0]) backend_cache_art(be, lib, (char *const *)names->pdata, MM.art, NULL);   /* covers are optional */
			g_ptr_array_free(names, TRUE); g_hash_table_destroy(seen);
			MM.new_be = be; MM.new_lib = lib;
		} else {
			snprintf(MM.error, sizeof MM.error, "%s", err ? err->message : "The disk could not be read.");
			if (be && !MM.reuse) backend_stop(be);
		}
		g_clear_error(&err);
	}
	MM.done = 1; wake();
	return NULL;
}
static void mm_fill_games(void);
static struct game *mm_new(int kind, const char *id, const char *name, const char *type, unsigned long long bytes, const char *icon) {
	if (n_games >= GM_MAX) return NULL;
	struct game *g = &games[n_games++]; memset(g, 0, sizeof *g);
	g->kind = kind; snprintf(g->id, sizeof g->id, "%s", id); snprintf(g->name, sizeof g->name, "%s", name);
	snprintf(g->plat, sizeof g->plat, "%s", type); g->bytes = bytes; snprintf(g->icon, sizeof g->icon, "%s", icon);
	return g;
}
static void mm_fill(void) {                         /* the list of the place shown */
	n_games = 0;
	Library *lib = MM.lib; if (!lib) return;
	if (mm_place == 1) {
		for (guint i = 0; i < lib->vmcs->len; i++) { LibFile *f = g_ptr_array_index(lib->vmcs, i); char nm[96]; snprintf(nm, sizeof nm, "%s", f->name); char *d = strrchr(nm, '.'); if (d) *d = 0; mm_new(2, f->name, nm, "Memory card", f->size, "@driveusb"); }
		return;
	}
	if (mm_place == 2) {
		for (int i = 0; i < MC.n; i++) { struct game *g = mm_new(3, MC.s[i].name, MC.s[i].title[0] ? MC.s[i].title : MC.s[i].name, "Saved game", (unsigned long long)MC.s[i].kb * 1024, "@folder");
			if (g) { snprintf(g->dir, sizeof g->dir, "%s", MC.s[i].name); snprintf(g->serial, sizeof g->serial, "%u", MC.s[i].files); } }
		return;
	}
	if (mm_place == 3) {
		for (guint i = 0; i < lib->apps->len; i++) { LibFile *f = g_ptr_array_index(lib->apps, i); if (!ps2gm_is_elf_name(f->name)) continue;
			bool old = g_str_has_suffix(f->name, "-OLD.ELF") || g_str_has_suffix(f->name, "-OLD.elf");
			mm_new(4, f->name, f->name, old ? "Previous version (kept)" : "PS2 program", f->size, "@exe"); }
		return;
	}
	mm_fill_games();
}
static void mm_fill_games(void) {
	Library *lib = MM.lib; if (!lib) return;
	MM.total_mb = lib->total_mb; MM.used_mb = lib->used_mb;
	for (guint i = 0; i < lib->games->len && n_games < GM_MAX; i++) {
		LibGame *lg = g_ptr_array_index(lib->games, i);
		struct game *g = &games[n_games++]; memset(g, 0, sizeof *g);
		snprintf(g->id, sizeof g->id, "%s", lg->id); snprintf(g->name, sizeof g->name, "%s", lg->title && *lg->title ? lg->title : lg->id);
		snprintf(g->plat, sizeof g->plat, "PlayStation 2"); snprintf(g->serial, sizeof g->serial, "%s", lg->id);
		snprintf(g->region, sizeof g->region, "%s", mm_region(lg->id)); snprintf(g->disc, sizeof g->disc, "%s", lg->media ? lg->media : "");
		g->bytes = (unsigned long long)lg->size_kb * 1024;
		char cov[PATH_MAX]; snprintf(cov, sizeof cov, "%s/%s_COV.png", MM.art, lg->id);
		snprintf(g->icon, sizeof g->icon, "%s", MM.art[0] && access(cov, R_OK) == 0 ? cov : !strcmp(g->disc, "CD") ? "@disccdr" : "@discdvdr");   /* no cover: the disc */
	}
	for (guint i = 0; i < lib->vcds->len && n_games < GM_MAX; i++) {
		LibFile *lf = g_ptr_array_index(lib->vcds, i); char *id = NULL, *title = NULL;
		vcd_name_parse(lf->name, &id, &title);
		struct game *g = &games[n_games++]; memset(g, 0, sizeof *g);
		snprintf(g->id, sizeof g->id, "%s", lf->name); snprintf(g->name, sizeof g->name, "%s", title ? title : lf->name);
		snprintf(g->plat, sizeof g->plat, "PlayStation"); snprintf(g->serial, sizeof g->serial, "%s", id ? id : "");
		snprintf(g->region, sizeof g->region, "%s", id ? mm_region(id) : ""); snprintf(g->disc, sizeof g->disc, "CD");
		g->bytes = lf->size;
		char cov[PATH_MAX]; snprintf(cov, sizeof cov, "%s/%s_COV.png", MM.art, id ? id : "");
		snprintf(g->icon, sizeof g->icon, "%s", id && MM.art[0] && access(cov, R_OK) == 0 ? cov : "@disccdr");
		g_free(id); g_free(title);
	}
}
#endif

static void mm_open(const char *dev, const char *name) {
	if (MM.state == 1) return;
#ifdef WITH_MEMENTO
	snprintf(MM.device, sizeof MM.device, "%s", dev); snprintf(MM.name, sizeof MM.name, "%s", name);
	MM.error[0] = 0; MM.state = 1; MM.done = 0; MM.reuse = false;
	pthread_t th;
	if (pthread_create(&th, NULL, mm_open_thread, NULL) == 0) pthread_detach(th);
	else { MM.state = 0; snprintf(MM.error, sizeof MM.error, "The disk could not be opened."); }
#else
	(void)dev; (void)name;
	snprintf(MM.error, sizeof MM.error, "This Wayhorn was built without Memento (meson -Dmemento_src=...).");
#endif
}
/* the thread is over: show the disk's games, or what went wrong */
static bool mm_jobs_poll(void);
static bool mm_poll(void) {
	bool jobs = mm_jobs_poll() | mm_props_poll();
	if (!MM.done) return jobs;
	MM.done = 0; mm_rereading = false;
	char kid[96] = "";                                  /* the selected game, by its name on the disk: the list is about to be rebuilt */
	if (gm_sel >= 0 && gm_sel < gm_nvis) snprintf(kid, sizeof kid, "%s", games[gm_vis[gm_sel]].id);
	gm_sel = -1;
#ifdef WITH_MEMENTO
	if (MM.new_lib) {
		if (MM.lib && MM.lib != MM.new_lib) library_free(MM.lib);
		if (MM.be && MM.be != MM.new_be) { if (MM.ops) { ops_free(MM.ops); MM.ops = NULL; } backend_stop(MM.be); }
		MM.lib = MM.new_lib; MM.be = MM.new_be; MM.new_lib = NULL; MM.new_be = NULL;
		if (!MM.ops) MM.ops = ops_new(MM.be, NULL);
		MM.state = 2; mm_fill();
	} else MM.state = MM.lib ? 2 : 0;
#endif
	if (MM.state != 2) mm_scan_disks();
	if (!MM.reuse) gm_scroll = 0;
	gm_refresh();
	if (MM.reuse && kid[0]) for (int v = 0; v < gm_nvis; v++) if (!strcmp(games[gm_vis[v]].id, kid)) gm_sel = v;
	MM.reuse = false;
	return true;
}
static void mm_reread(void) {                       /* the games changed: read the disk again through the same helper */
#ifdef WITH_MEMENTO
	if (MM.state != 2 || !MM.be || mm_rereading) return;
	MM.reuse = true; MM.done = 0; mm_rereading = true;
	pthread_t th;
	if (pthread_create(&th, NULL, mm_open_thread, NULL) == 0) pthread_detach(th); else mm_rereading = false;
#endif
}
static void mm_load(void) {                         /* F5 / Refresh: read the disk again, or look for disks */
	if (MM.state == 2) { mm_reread(); return; }
	if (MM.state == 0) { mm_scan_disks(); gm_refresh(); }
}
static void mm_disconnect(void) {
	if (mm_busy()) return;
#ifdef WITH_MEMENTO
	if (MM.ops) { ops_free(MM.ops); MM.ops = NULL; }
	if (MM.lib) library_free(MM.lib);
	if (MM.be) backend_stop(MM.be);
	MM.lib = NULL; MM.be = NULL;
#endif
	MM.state = 0; MM.error[0] = 0; MM.name[0] = 0;
	gm_sel = -1; gm_scroll = 0; mm_scan_disks(); gm_refresh(); set_title();
}
static void mm_play(int gi) {                       /* double-click / Enter / Open: a disk opens; a game has nothing to start here */
	struct game *g = &games[gi];
	if (g->kind == 1) mm_open(g->exec, g->name);
	else if (g->kind == 0) mm_props_open(gi);           /* a game: its Properties */
	else if (g->kind == 2) mm_open_card(g->id);         /* a memory card: its saves */
}
static void mm_start(void) {
	mm_scan_disks(); gm_refresh();
	if (mm_arg) { const char *b = strrchr(mm_arg, '/'); mm_open(mm_arg, b && b[1] ? b + 1 : mm_arg); }
}

/* ---- drawing ---- */
static void mm_wrap(cairo_t *cr, const char *t, double x, double *y, double w, double r, double g, double b) {   /* navy text over lines */
	char line[400] = ""; const char *p = t;
	while (*p) {
		const char *sp = strchr(p, ' '); size_t k = sp ? (size_t)(sp - p) : strlen(p);
		char tryl[400]; snprintf(tryl, sizeof tryl, "%s%s%.*s", line, line[0] ? " " : "", (int)k, p);
		if (line[0] && ui_text_width(ui_font, tryl) > w) { ui_text(cr, ui_font, line, x, *y, w, 0, r, g, b, 1, false); *y += 15; snprintf(line, sizeof line, "%.*s", (int)k, p); }
		else snprintf(line, sizeof line, "%s", tryl);
		p += k; while (*p == ' ') p++;
	}
	if (line[0]) { ui_text(cr, ui_font, line, x, *y, w, 0, r, g, b, 1, false); *y += 15; }
}
static void mm_draw_side(cairo_t *cr) {
	double x0 = G.w - GM_RP_W, top = TOP_H + CB_H + 1, cx = x0 + GM_RP_W / 2.0, tx = x0 + 5, tw = GM_RP_W - 8;
	cairo_set_source_rgb(cr, 252 / 255.0, 252 / 255.0, 252 / 255.0); cairo_rectangle(cr, x0, top, GM_RP_W, G.h - top - DET_H); cairo_fill(cr);
	cairo_save(cr); cairo_rectangle(cr, x0, top, GM_RP_W, G.h - top - DET_H); cairo_clip(cr);
	struct game *g = gm_sel >= 0 && gm_sel < gm_nvis ? &games[gm_vis[gm_sel]] : NULL;
	double y;
	if (!g || MM.state == 1) {
		cairo_surface_t *tr = icon("trophy", 256);
		if (tr) { cairo_save(cr); cairo_translate(cr, cx - 94.5, 125); cairo_scale(cr, 0.738, 0.738); cairo_set_source_surface(cr, tr, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr); }
		y = 379;
		if (MM.state == 1) { char t[200]; snprintf(t, sizeof t, "Opening %s...", MM.name); mm_wrap(cr, t, tx, &y, tw, LNK2); y += 6; mm_wrap(cr, "If the disk belongs to the system, an administrator password is asked first.", tx, &y, tw, LNK2); }
		else if (MM.error[0]) mm_wrap(cr, MM.error, tx, &y, tw, 0.65, 0.1, 0.1);
		else if (MM.state == 2) {
			char t[200]; snprintf(t, sizeof t, "%s", MM.name); mm_wrap(cr, t, tx, &y, tw, LNK2);
			if (MM.total_mb) { snprintf(t, sizeof t, "%.1f GB used of %.1f GB", MM.used_mb / 1024.0, MM.total_mb / 1024.0); mm_wrap(cr, t, tx, &y, tw, LNK2); }
			int p2 = 0, p1 = 0; for (int i = 0; i < n_games; i++) { if (!strcmp(games[i].plat, "PlayStation 2")) p2++; else p1++; }
			if (mm_place == 0) { snprintf(t, sizeof t, "%d PlayStation 2 game%s, %d PlayStation game%s", p2, p2 == 1 ? "" : "s", p1, p1 == 1 ? "" : "s"); mm_wrap(cr, t, tx, &y, tw, LNK2); }
			if (mm_place == 1) { snprintf(t, sizeof t, "%d memory card%s", n_games, n_games == 1 ? "" : "s"); mm_wrap(cr, t, tx, &y, tw, LNK2); }
			if (mm_place == 2) { snprintf(t, sizeof t, "%s: %d saved game%s, %u KB free", MC.name, MC.n, MC.n == 1 ? "" : "s", MC.free_kb); mm_wrap(cr, t, tx, &y, tw, LNK2); }
			if (mm_place == 3) { snprintf(t, sizeof t, "%d program%s on the APPS partition", n_games, n_games == 1 ? "" : "s"); mm_wrap(cr, t, tx, &y, tw, LNK2); }
		} else mm_wrap(cr, n_games ? "Open a PS2 hard disk, an SD card or a USB drive to see its games." : "No PS2 disk was found. Connect a PS2 hard disk or SSD, or an SD card or USB drive with OPL's folders.", tx, &y, tw, LNK2);
	} else {
		gm_picture(cr, g->icon, cx - 76, 68, 152);
		ui_text(cr, ui_font_bold, g->name, x0 + 4, 226, GM_RP_W - 8, 1, LNK1, 1, false);
		char l[4][160]; int n = mm_tip(g, l); y = 264;
		for (int i = 0; i < n; i++) { ui_text(cr, ui_font, l[i], tx, y, tw, 0, LNK2, 1, false); y += 16; }
	}
	cairo_restore(cr);
}
static void mm_draw_details(cairo_t *cr) {
	double y = G.h - DET_H;
	det_bg(cr, y);
	struct game *g = gm_sel >= 0 && gm_sel < gm_nvis ? &games[gm_vis[gm_sel]] : NULL;
	if (!g) {
		draw_icon(cr, "trophy", 48, 5, y + 6);
		char t[80]; snprintf(t, sizeof t, "%d item%s", gm_nvis, gm_nvis == 1 ? "" : "s");
		ui_text(cr, ui_font, t, 82, y + 6, 300, 0, 0, 0, 0, 1, false);
		return;
	}
	gm_picture(cr, g->icon, 5, y + 6, 48);
	if (g->kind >= 2) {                                                  /* a card, a save, a program: its lines */
		ui_text(cr, ui_font, g->name, 82, y + 6, 300, 0, 0, 0, 0, 1, false);
		char l[4][160]; int n = mm_tip(g, l);
		for (int i = 0; i < n; i++) ui_text(cr, ui_font, l[i], 82 + (i / 2) * 230, y + 24 + (i % 2) * 18, 225, 0, 0.3, 0.3, 0.3, 1, false);
		return;
	}
	char sz[32]; mm_size(g->bytes, sz, sizeof sz);
	const char *L[2][3] = { { g->kind ? "Type:" : "Platform:", g->kind ? "Device:" : "Serial:", "Size:" }, { g->kind ? "Connection:" : "Region:", g->kind ? "" : "Disc:", "" } };
	const char *V[2][3] = { { g->plat, g->serial, sz }, { g->region, g->kind ? "" : g->disc, "" } };
	int lw = 0; for (int i = 0; i < 3; i++) if (V[0][i][0]) lw = (int)fmax(lw, ui_text_width(ui_font, L[0][i]));
	ui_text(cr, ui_font, g->name, 82, y + 6, 217 - lw - 82 - 10, 0, 0, 0, 0, 1, false);   /* cut short before the labels, as Vista does */
	for (int c = 0; c < 2; c++)
		for (int i = 0; i < 3; i++) {
			if (!L[c][i][0] || !V[c][i][0]) continue;
			double lx = c ? 393 : 217, vx = c ? 399 : 223;
			ui_text(cr, ui_font, L[c][i], lx - 140, y + 6 + 18 * i, 140, 2, 115 / 255.0, 115 / 255.0, 115 / 255.0, 1, false);
			ui_text(cr, ui_font, V[c][i], vx, y + 6 + 18 * i, 160, 0, 0, 0, 0, 1, false);
		}
}

/* ---- Add games and Delete (phase 2): one job at a time, in a thread, under Vista's copy box ---- */
static struct {
	volatile int phase;                /* 0 nothing, 1 the Open box is up, 2 working (the box shows), 3 done: mm_jobs_poll() takes over */
	volatile int cancel;
	bool removing;
	pthread_mutex_t m;
	char what[160], item[200]; int n, i, ok; unsigned long long permil;
	GString *errors, *notes;
	GPtrArray *paths;                  /* the files chosen */
	char rm_id[300], rm_title[200]; bool rm_ps1, rm_folder;
	int kind;                          /* 1 add games, 2 delete a game, 3 add a program, 4 delete a program, 5 rename a program,
	                                      6 open a memory card, 7 delete a save, 8 import a save, 9 export a save, 10 check an image */
	char arg[PATH_MAX], arg2[200];
	/* what Add games installs: the chosen (or dropped) files made into games, PS1 discs of one game together */
	struct mm_group { bool ps1; char title[128]; char path[4][PATH_MAX]; int n; } groups[64]; int ngroups;
	bool pack, unpack, has_iso, has_zso, ask, preset;
	struct rect pack_r, unpack_r;
} MJ = { .m = PTHREAD_MUTEX_INITIALIZER };

static bool mm_busy(void) { return MJ.phase != 0 || MM.state == 1 || mm_rereading || mm_props_phase() != 0; }
static struct game *mm_sel(void) { return gm_sel >= 0 && gm_sel < gm_nvis ? &games[gm_vis[gm_sel]] : NULL; }
/* something that Delete removes: a game, a save, a program */
static bool mm_game_selected(void) { struct game *g = mm_sel(); return mm_connected() && g && (g->kind == 0 || g->kind == 3 || g->kind == 4) && !mm_busy(); }
static bool mm_props_ok(void) { struct game *g = mm_sel(); return mm_connected() && g && g->kind == 0 && !mm_busy(); }
static bool mm_opens(void) { struct game *g = mm_sel(); return g && (g->kind == 1 || g->kind == 2); }
static bool mm_exportable(void) { struct game *g = mm_sel(); return mm_connected() && g && g->kind == 3 && !mm_busy(); }
static bool mm_renamable(void) { struct game *g = mm_sel(); return mm_connected() && g && g->kind == 4 && !mm_busy(); }
static const char *mm_add_label(void) { if (!mm_connected()) return NULL; return mm_place == 0 ? "Add games" : mm_place == 2 ? "Import save" : mm_place == 3 ? "Add program" : NULL; }
static const char *mm_add_icon(void) { return mm_place == 0 ? "discdvdr" : mm_place == 2 ? "new_folder" : "exe"; }
static const char *mm_place_crumb(int level) {
	if (!mm_connected()) return NULL;
	if (level == 0) return mm_place == 1 || mm_place == 2 ? "Memory Cards" : mm_place == 3 ? "Programs" : NULL;
	return level == 1 && mm_place == 2 ? MC.name : NULL;
}
static void mm_go(int place) { mm_place = place; gm_sel = -1; gm_scroll = 0; search[0] = 0;
#ifdef WITH_MEMENTO
	mm_fill();
#endif
	gm_refresh(); set_title(); }
static void mm_up(void) { if (mm_busy() || !mm_connected()) return; if (mm_place == 2) mm_go(1); else if (mm_place) mm_go(0); }

#ifdef WITH_MEMENTO
static gboolean mm_progress(guint64 done, guint64 total, const char *what, gpointer ud) {
	(void)ud;
	pthread_mutex_lock(&MJ.m);
	MJ.permil = total ? done * 1000 / total : 0;
	if (what) snprintf(MJ.what, sizeof MJ.what, "%s", what);
	pthread_mutex_unlock(&MJ.m);
	return !MJ.cancel;
}
static void mm_note(GString *to, const char *name, const char *msg) { g_string_append_printf(to, "%s%s: %s", to->len ? "\n" : "", name, msg); }
static char *mm_base(const char *path) { char *b = g_path_get_basename(path), *d = strrchr(b, '.'); if (d) *d = 0; return b; }
#endif
/* "Final Fantasy VII (Disc 2).cue": disc 2 of "Final Fantasy VII"; 0 when the name says no disc */
static int mm_disc_of(const char *base, char *title, size_t n) {
	snprintf(title, n, "%s", base);
	char low[300]; snprintf(low, sizeof low, "%s", base); for (char *c = low; *c; c++) *c = (char)tolower((unsigned char)*c);
	static const char *pat[] = { "(disc ", "[disc ", "(disk ", "[disk ", "(cd ", "[cd ", " disc ", " cd" };
	for (size_t k = 0; k < sizeof pat / sizeof *pat; k++) {
		char *at = strstr(low, pat[k]); if (!at) continue;
		const char *num = at + strlen(pat[k]); while (*num == ' ') num++;
		int d = atoi(num); if (d < 1 || d > 9) continue;
		size_t cut = (size_t)(at - low); while (cut > 0 && (base[cut - 1] == ' ' || base[cut - 1] == '-' || base[cut - 1] == '_')) cut--;
		snprintf(title, n, "%.*s", (int)cut, base);
		return d;
	}
	return 0;
}
static void mm_make_groups(void) {
	MJ.ngroups = 0; MJ.has_iso = MJ.has_zso = false;
	int disc_of[64][4] = { { 0 } };
	for (guint k = 0; k < MJ.paths->len && MJ.ngroups < 64; k++) {
		const char *path = g_ptr_array_index(MJ.paths, k), *ext = strrchr(path, '.');
		char *b = g_path_get_basename(path), *d = strrchr(b, '.'); if (d) *d = 0;
		if (ext && !g_ascii_strcasecmp(ext, ".cue")) {
			char t[128]; int disc = mm_disc_of(b, t, sizeof t); int gi = -1;
			if (disc) for (int i = 0; i < MJ.ngroups; i++) if (MJ.groups[i].ps1 && !strcmp(MJ.groups[i].title, t) && MJ.groups[i].n < 4) gi = i;
			if (gi < 0) { gi = MJ.ngroups++; memset(&MJ.groups[gi], 0, sizeof MJ.groups[gi]); MJ.groups[gi].ps1 = true; snprintf(MJ.groups[gi].title, sizeof MJ.groups[gi].title, "%s", disc ? t : b); }
			struct mm_group *g = &MJ.groups[gi]; int at = g->n;              /* in disc order */
			while (at > 0 && disc_of[gi][at - 1] > disc) { memcpy(g->path[at], g->path[at - 1], PATH_MAX); disc_of[gi][at] = disc_of[gi][at - 1]; at--; }
			snprintf(g->path[at], PATH_MAX, "%s", path); disc_of[gi][at] = disc; g->n++;
		} else if (ext && (!g_ascii_strcasecmp(ext, ".iso") || !g_ascii_strcasecmp(ext, ".zso"))) {
			struct mm_group *g = &MJ.groups[MJ.ngroups++]; memset(g, 0, sizeof *g);
			snprintf(g->title, sizeof g->title, "%s", b); snprintf(g->path[0], PATH_MAX, "%s", path); g->n = 1;
			if (!g_ascii_strcasecmp(ext, ".iso")) MJ.has_iso = true; else MJ.has_zso = true;
		}
		g_free(b);
	}
}
#ifdef WITH_MEMENTO
/* one game: what it is, then Memento installs it (a PS2 image, possibly compressed or unpacked on the way; a PS1 game of 1 to 4 discs) */
static void mm_install_one(const struct mm_group *gr) {
	const char *path = gr->path[0];
	GError *e = NULL; GPtrArray *notes = g_ptr_array_new_with_free_func(g_free);
	char *base = g_strdup(gr->title), *title = NULL;
	bool ok = false;
	pthread_mutex_lock(&MJ.m); snprintf(MJ.item, sizeof MJ.item, "%s", base); MJ.permil = 0; snprintf(MJ.what, sizeof MJ.what, "Reading the image"); pthread_mutex_unlock(&MJ.m);
	if (gr->ps1) {                                                                 /* PS1: BIN/CUE, made into POPStarter VCDs; 2 to 4 discs share a card */
		Ps1Disc d[4]; int nd = 0;
		for (int k = 0; k < gr->n && !e; k++) {
			Ps1Cue *cue = ps1cue_parse(gr->path[k], &e);
			char *id = cue && cue->files->len ? ps1_detect_game_id(((Ps1File *)g_ptr_array_index(cue->files, 0))->path) : NULL;
			if (cue) ps1cue_free(cue);
			if (!id && !e) g_set_error(&e, PS2GM_ERROR, PS2GM_ERROR_BAD_CUE, "no PlayStation game ID was found on disc %d", k + 1);
			if (id) { d[nd].cue_path = (char *)gr->path[k]; d[nd].id = id; nd++; }
		}
		if (!e && nd) {
			title = ops_clean_title(base);
			GPtrArray *discs = g_ptr_array_new(); for (int k = 0; k < nd; k++) g_ptr_array_add(discs, &d[k]);
			ok = ops_install_ps1(MM.ops, discs, title, TRUE, notes, mm_progress, NULL, &e);
			g_ptr_array_free(discs, TRUE);
		}
		for (int k = 0; k < nd; k++) g_free(d[k].id);
	} else {                                                                       /* PS2: an ISO (compressed to ZSO if asked), or a ZSO (unpacked if asked) */
		char *id = NULL, *media = NULL, *label = NULL, *temp = NULL; guint64 kb = 0;
		if (ziso_is_zso(path)) {
			ZisoGame g; memset(&g, 0, sizeof g);
			if (ziso_game_info(path, &g, &e)) {
				struct stat st; id = g_strdup(g.id); media = g_strdup(g.media); label = g_strdup(g.label);
				kb = stat(path, &st) == 0 ? (guint64)st.st_size / 1024 : g.size_kb;    /* the compressed size is what the disk needs */
				if (MJ.unpack) {                                                       /* for an OPL without ZSO support: a plain ISO */
					temp = g_strdup_printf("%s/ps2gm/unpacked/%s.iso", g_get_user_cache_dir(), id);
					char *dir = g_path_get_dirname(temp); g_mkdir_with_parents(dir, 0700); g_free(dir);
					snprintf(MJ.what, sizeof MJ.what, "Unpacking");
					if (ziso_unpack(path, temp, mm_progress, NULL, &e)) kb = g.size_kb; else { g_free(id); id = NULL; }
				} else if (ziso_needs_padding(path)) {                                        /* hdl_dump would lose the end of it: a padded copy */
					temp = g_strdup_printf("%s/ps2gm/packed/%s.zso", g_get_user_cache_dir(), id);
					if (ziso_pad_copy(path, temp, mm_progress, NULL, &e) && stat(temp, &st) == 0) kb = (guint64)st.st_size / 1024;
					else { g_free(id); id = NULL; }
				}
				ziso_game_clear(&g);
			}
		} else if (MM.tools_ok) {
			HdlIsoInfo info; memset(&info, 0, sizeof info);
			if (hdl_iso_info(&MM.tools, path, &info, &e)) { id = g_strdup(info.id); media = g_strdup(info.media); label = g_strdup(info.label); kb = info.size_kb; }
			hdl_iso_info_clear(&info);
			if (id && MJ.pack) {                                                       /* compressed on the way: the disk gets the ZSO */
				temp = g_strdup_printf("%s/ps2gm/packed/%s.zso", g_get_user_cache_dir(), id);
				char *dir = g_path_get_dirname(temp); g_mkdir_with_parents(dir, 0700); g_free(dir);
				struct stat st; snprintf(MJ.what, sizeof MJ.what, "Compressing to ZSO");
				if (ziso_pack(path, temp, mm_progress, NULL, &e) && stat(temp, &st) == 0) kb = (guint64)st.st_size / 1024; else { g_free(id); id = NULL; }
			}
		} else g_set_error(&e, PS2GM_ERROR, PS2GM_ERROR_TOOL, "Memento's disk tools (hdl_dump) were not found");
		if (id) {
			char *t = ps2_title_lookup(id);
			title = ops_clean_title(t ? t : label && *label ? label : base); g_free(t);
			pthread_mutex_lock(&MJ.m); snprintf(MJ.item, sizeof MJ.item, "%s", title); pthread_mutex_unlock(&MJ.m);
			ok = ops_install_ps2(MM.ops, temp ? temp : path, media && strcmp(media, "?") ? media : "DVD", kb, id, title, TRUE, notes, mm_progress, NULL, &e);
		}
		if (temp) { unlink(temp); g_free(temp); }
		g_free(id); g_free(media); g_free(label);
	}
	if (ok) MJ.ok++;
	else mm_note(MJ.errors, title ? title : base, MJ.cancel ? "cancelled" : e ? e->message : "it could not be installed");
	for (guint k = 0; k < notes->len; k++) mm_note(MJ.notes, title ? title : base, g_ptr_array_index(notes, k));
	g_clear_error(&e); g_ptr_array_free(notes, TRUE); g_free(title); g_free(base);
}
/* Wayhorn's Open box (or its folder box), a process of its own: the chosen files come back as file:// lines */
static void mm_choose(const char *args) {
	if (MJ.preset) return;                                  /* dropped onto the window: the files are there already */
	const char *tf = getenv("WAYHORN_MEMENTO_FILES");      /* tests: the files, ':'-separated, without the box */
	if (tf && *tf) { char **v = g_strsplit(tf, ":", -1); for (int k = 0; v[k]; k++) if (*v[k]) g_ptr_array_add(MJ.paths, g_strdup(v[k])); g_strfreev(v); return; }
	char cmd[700]; snprintf(cmd, sizeof cmd, "wayhorn-explorer %s 2>/dev/null", args);
	FILE *f = popen(cmd, "r"); char l[PATH_MAX + 16];
	while (f && fgets(l, sizeof l, f)) { l[strcspn(l, "\r\n")] = 0; char *pp = g_filename_from_uri(l, NULL, NULL); if (pp) g_ptr_array_add(MJ.paths, pp); }
	if (f) pclose(f);
}
/* memory cards: a copy on this computer, changed there and put back by Memento (beside the old one, checked, then swapped);
   before every change a copy of the card goes to Memento's backups (the last five of each card) */
static void mc_relist(void) {
	mc_t mc; MC.n = 0; MC.free_kb = 0;
	if (mc_open(&mc, MC.local, 0) < 0) return;
	struct mc_save sv[256]; int n = mc_list(&mc, sv, 256);
	for (int i = 0; i < n && i < 256; i++) { snprintf(MC.s[i].name, sizeof MC.s[i].name, "%s", sv[i].name); MC.s[i].kb = sv[i].size_kb; MC.s[i].files = sv[i].entries; MC.s[i].title[0] = 0; mc_title(&mc, sv[i].name, MC.s[i].title, sizeof MC.s[i].title); }
	MC.n = n > 0 ? (n > 256 ? 256 : n) : 0; MC.free_kb = mc_free_kb(&mc);
	mc_close(&mc);
}
static void mc_backup(void) {
	char *dir = g_build_filename(g_get_user_data_dir(), "ps2gm", "vmc-backups", NULL); g_mkdir_with_parents(dir, 0700);
	char stamp[32]; time_t t = time(NULL); strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", localtime(&t));
	char *dst = g_strdup_printf("%s/%s.%s", dir, MC.name, stamp);
	GFile *a = g_file_new_for_path(MC.local), *b = g_file_new_for_path(dst); g_file_copy(a, b, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, NULL); g_object_unref(a); g_object_unref(b);
	GPtrArray *mine = g_ptr_array_new_with_free_func(g_free); GDir *d = g_dir_open(dir, 0, NULL); const char *fn; size_t L = strlen(MC.name);
	while (d && (fn = g_dir_read_name(d))) if (!strncmp(fn, MC.name, L) && fn[L] == '.') g_ptr_array_add(mine, g_strdup(fn));
	if (d) g_dir_close(d);
	g_ptr_array_sort(mine, (GCompareFunc)g_strcmp0);                        /* the stamps sort by time: drop all but the last five */
	for (guint k = 0; k + 5 < mine->len; k++) { char *q = g_build_filename(dir, *(char **)g_ptr_array_index(mine, k) ? (char *)g_ptr_array_index(mine, k) : "", NULL); unlink(q); g_free(q); }
	g_ptr_array_free(mine, TRUE); g_free(dst); g_free(dir);
}
static void *mm_jobs_thread(void *arg) {
	(void)arg;
	GError *e = NULL; GPtrArray *notes = g_ptr_array_new_with_free_func(g_free);
	switch (MJ.kind) {
	case 1:                                                /* Add games */
		mm_choose("--open --multiple --title 'Add Games' --filter '*.iso;*.zso;*.cue;*.ISO;*.ZSO;*.CUE' --filter-label 'PS2 and PS1 games (*.iso, *.zso, *.cue)'");
		MJ.ask = MJ.paths->len > 0;                              /* the Add Games box asks how, then kind 11 installs */
		break;
	case 11:                                               /* install what the Add Games box showed */
		MJ.n = MJ.ngroups; MJ.phase = 2; wake();
		for (int k = 0; k < MJ.ngroups && !MJ.cancel; k++) { MJ.i = k; mm_install_one(&MJ.groups[k]); }
		break;
	case 2:                                                /* Delete a game */
		MJ.phase = 2; wake();
		if (!(MJ.rm_ps1 ? ops_remove_ps1(MM.ops, MJ.rm_id, MJ.rm_folder, notes, &e) : ops_remove_ps2(MM.ops, MJ.rm_id, MJ.rm_title, &e))) mm_note(MJ.errors, MJ.rm_title, e ? e->message : "it could not be deleted");
		break;
	case 3:                                                /* Add program */
		mm_choose("--open --multiple --title 'Add Programs' --filter '*.elf;*.ELF' --filter-label 'PS2 programs (*.elf)'");
		if (!MJ.paths->len) break;
		MJ.n = (int)MJ.paths->len; MJ.phase = 2; wake();
		for (guint k = 0; k < MJ.paths->len; k++) { char *b = g_path_get_basename(g_ptr_array_index(MJ.paths, k)); MJ.i = (int)k; snprintf(MJ.item, sizeof MJ.item, "%s", b);
			if (ops_apps_add(MM.ops, g_ptr_array_index(MJ.paths, k), TRUE, notes, &e)) MJ.ok++; else mm_note(MJ.errors, b, e ? e->message : "it could not be added");
			g_clear_error(&e); g_free(b); }
		break;
	case 4: MJ.phase = 2; wake(); if (!ops_apps_remove(MM.ops, MJ.arg, &e)) mm_note(MJ.errors, MJ.arg, e ? e->message : "it could not be deleted"); break;
	case 5: MJ.phase = 2; wake(); if (!ops_apps_rename(MM.ops, MJ.arg, MJ.arg2, &e)) mm_note(MJ.errors, MJ.arg, e ? e->message : "it could not be renamed"); break;
	case 6:                                                /* open a memory card: a copy here, its saves */
		MJ.phase = 2; wake();
		{ char *dir = g_build_filename(g_get_user_cache_dir(), "ps2gm", "wayhorn-vmc", NULL); g_mkdir_with_parents(dir, 0700);
		  char *loc = g_build_filename(dir, MJ.arg, NULL); snprintf(MC.local, sizeof MC.local, "%s", loc); g_free(loc); g_free(dir); }
		snprintf(MC.name, sizeof MC.name, "%s", MJ.arg);
		if (ops_vmc_fetch(MM.ops, MJ.arg, MC.local, &e)) { mc_relist(); MJ.ok = 1; } else mm_note(MJ.errors, MJ.arg, e ? e->message : "the memory card could not be read");
		break;
	case 7: case 8: {                                      /* change the card: delete a save, or import .psu files */
		if (MJ.kind == 8) { mm_choose("--open --multiple --title 'Import Saved Games' --filter '*.psu;*.PSU' --filter-label 'Saved games (*.psu)'"); if (!MJ.paths->len) break; }
		MJ.phase = 2; wake();
		mc_backup();
		mc_t mc; int changed = 0;
		if (mc_open(&mc, MC.local, 1) < 0) { mm_note(MJ.errors, MC.name, "the memory card could not be opened"); break; }
		if (MJ.kind == 7) { if (mc_delete(&mc, MJ.arg) < 0) mm_note(MJ.errors, MJ.arg2, "it could not be deleted"); else changed = 1; }
		else for (guint k = 0; k < MJ.paths->len; k++) { char *b = g_path_get_basename(g_ptr_array_index(MJ.paths, k));
			if (mc_import_psu(&mc, g_ptr_array_index(MJ.paths, k), NULL) < 0) mm_note(MJ.errors, b, "it could not be imported (not a .psu save, a save of that name is there, or the card is full)"); else changed++;
			g_free(b); }
		mc_close(&mc);
		if (changed && !ops_vmc_store(MM.ops, MC.name, MC.local, &e)) mm_note(MJ.errors, MC.name, e ? e->message : "the card could not be written back");
		mc_relist(); MJ.ok = changed;
		break; }
	case 9: {                                              /* export a save as .psu into a folder */
		mm_choose("--folder --title 'Export the Saved Game to'");
		if (!MJ.paths->len) break;
		char *dst = g_strdup_printf("%s/%s.psu", (char *)g_ptr_array_index(MJ.paths, 0), MJ.arg);
		mc_t mc;
		if (mc_open(&mc, MC.local, 0) < 0 || mc_export_psu(&mc, MJ.arg, dst) < 0) mm_note(MJ.errors, MJ.arg2, "it could not be exported");
		else { char m[PATH_MAX + 32]; snprintf(m, sizeof m, "saved as %s", dst); mm_note(MJ.notes, MJ.arg2, m); }
		mc_close(&mc); g_free(dst);
		break; }
	case 10: {                                             /* check an image against Redump's list of good dumps */
		mm_choose("--open --title 'Check a Disc Image' --filter '*.iso;*.bin;*.ISO;*.BIN' --filter-label 'PS2 images (*.iso), PS1 tracks (*.bin)'");
		if (!MJ.paths->len) break;
		const char *path = g_ptr_array_index(MJ.paths, 0); char *b = g_path_get_basename(path);
		Ps2gmPlatform plat = g_str_has_suffix(path, ".bin") || g_str_has_suffix(path, ".BIN") ? PS2GM_PS1 : PS2GM_PS2;
		snprintf(MJ.item, sizeof MJ.item, "%s", b); MJ.phase = 2; wake();
		char *info = redump_info(plat);
		if (!info) { snprintf(MJ.what, sizeof MJ.what, "Downloading Redump's list"); if (!redump_update(plat, &e)) { mm_note(MJ.errors, "Redump", e ? e->message : "the list could not be downloaded"); g_free(b); break; } }
		g_free(info);
		char *md5 = NULL; guint64 size = 0;
		if (redump_hash_file(path, &md5, &size, mm_progress, NULL, &e)) {
			char *name = NULL; RedumpResult r = redump_lookup(plat, md5, size, &name);
			mm_note(MJ.notes, b, r == REDUMP_MATCH ? "a good dump, as Redump lists it" : r == REDUMP_NO_LIST ? "Redump's list is missing" : "not in Redump's list (another dump, a changed or damaged image, or a game Redump does not have)");
			if (r == REDUMP_MATCH && name) { g_string_append_printf(MJ.notes, " (%s)", name); }
			g_free(name); g_free(md5);
		} else if (!MJ.cancel) mm_note(MJ.errors, b, e ? e->message : "it could not be read");
		g_free(b);
		break; }
	}
	for (guint k = 0; k < notes->len; k++) mm_note(MJ.notes, MJ.item[0] ? MJ.item : "Memento", g_ptr_array_index(notes, k));
	g_clear_error(&e); g_ptr_array_free(notes, TRUE);
	MJ.phase = 3; wake();
	return NULL;
}
static void mm_jobs_start(int kind) {
	if (!MJ.errors) { MJ.errors = g_string_new(NULL); MJ.notes = g_string_new(NULL); }
	g_string_truncate(MJ.errors, 0); g_string_truncate(MJ.notes, 0);
	if (kind != 11 && !MJ.preset) {                            /* kind 11 and dropped files keep what was chosen */
		if (MJ.paths) g_ptr_array_free(MJ.paths, TRUE);
		MJ.paths = g_ptr_array_new_with_free_func(g_free);
	}
	MJ.ask = false;
	MJ.cancel = 0; MJ.ok = 0; MJ.i = 0; MJ.n = 1; MJ.permil = 0; MJ.what[0] = MJ.item[0] = 0;
	MJ.kind = kind; MJ.removing = kind == 2 || kind == 4 || kind == 7; MJ.phase = 1;
	if (kind == 11) MJ.preset = false;
	if (!MM.tools_ok) { const char *h = mm_helper(); if (h) { char *dir = g_path_get_dirname(h); MM.tools_ok = ps2gm_tools_init(&MM.tools, dir, NULL); g_free(dir); } }
}
static void mm_jobs_go(void) {                        /* after mm_jobs_start() and the job's own fields: the thread */
	pthread_t th;
	if (pthread_create(&th, NULL, mm_jobs_thread, NULL) == 0) pthread_detach(th); else MJ.phase = 0;
}
#endif

static int mm_add_h(void) { int n = MJ.ngroups < 8 ? MJ.ngroups : 8; return 150 + 16 * n + (MJ.has_iso ? 22 : 0) + (MJ.has_zso ? 22 : 0); }
static void mm_ask_add(void) {                          /* the chosen files as games, and how to install them */
	mm_make_groups();
	if (!MJ.ngroups) { show_error("Add Games", "None of these files is a PS2 game image (.iso, .zso) or a PS1 game (.cue)."); return; }
	dlg_close(); dlg.kind = D_MMADD; dlg.icon = NULL; MJ.pack = MJ.unpack = false;
	snprintf(dlg.title, sizeof dlg.title, "Add Games");
	dlg_buttons(2, 0, "&Install", "Cancel", NULL);
}
static void mm_drop(GPtrArray *paths) {                 /* files dropped onto the window: games, saves or programs, by the place shown */
	if (!mm_connected() || mm_busy() || !paths->len) { g_ptr_array_unref(paths); return; }
#ifdef WITH_MEMENTO
	if (MJ.paths) g_ptr_array_free(MJ.paths, TRUE);
	MJ.paths = paths; MJ.preset = true;
	if (mm_place == 0) { mm_ask_add(); MJ.preset = MJ.paths && dlg.kind == D_MMADD; return; }
	mm_jobs_start(mm_place == 2 ? 8 : mm_place == 3 ? 3 : 0);
	if (MJ.kind == 0) { MJ.phase = 0; MJ.preset = false; } else mm_jobs_go();
#else
	g_ptr_array_unref(paths);
#endif
}
static bool mm_drop_ok(void) { return mm_connected() && !mm_busy() && mm_place != 1; }
static bool mm_add_click(double x, double y) {
	if (MJ.has_iso && inr(MJ.pack_r, x, y)) { MJ.pack = !MJ.pack; return true; }
	if (MJ.has_zso && inr(MJ.unpack_r, x, y)) { MJ.unpack = !MJ.unpack; return true; }
	return false;
}
static void mm_add_draw(cairo_t *cr, double x, double y, int w) {
	double ox = x + 8, oy = y + 27;
	char t[200]; snprintf(t, sizeof t, "These games will be installed to %s:", MM.name);
	ui_text(cr, ui_font, t, ox + 16, oy + 14, w - 40, 0, 0, 0, 0, 1, false);
	int n = MJ.ngroups < 8 ? MJ.ngroups : 8;
	for (int i = 0; i < n; i++) {
		struct mm_group *g = &MJ.groups[i]; char l[200];
		if (g->ps1 && g->n > 1) snprintf(l, sizeof l, "%s  (PlayStation, %d discs)", g->title, g->n);
		else snprintf(l, sizeof l, "%s  (%s)", g->title, g->ps1 ? "PlayStation" : "PlayStation 2");
		draw_icon(cr, g->ps1 ? "disccdr" : "discdvdr", 16, ox + 22, oy + 38 + 16 * i);
		ui_text(cr, ui_font, l, ox + 42, oy + 38 + 16 * i, w - 80, 0, 0, 0, 0, 1, false);
	}
	double cy = oy + 46 + 16 * n;
	if (MJ.ngroups > 8) { snprintf(t, sizeof t, "and %d more", MJ.ngroups - 8); ui_text(cr, ui_font, t, ox + 42, cy - 6, 200, 0, 0.4, 0.4, 0.4, 1, false); cy += 12; }
	if (MJ.has_iso) {
		MJ.pack_r = (struct rect){ ox + 16, cy, w - 60, 16 };
		ui_checkbox(cr, ox + 16, cy + 1, MJ.pack, true, inr(MJ.pack_r, px, py), false);
		ui_text(cr, ui_font, "Compress the PS2 images to ZSO (less space; needs an OPL that reads ZSO)", ox + 35, cy, w - 70, 0, 0, 0, 0, 1, false);
		cy += 22;
	}
	if (MJ.has_zso) {
		MJ.unpack_r = (struct rect){ ox + 16, cy, w - 60, 16 };
		ui_checkbox(cr, ox + 16, cy + 1, MJ.unpack, true, inr(MJ.unpack_r, px, py), false);
		ui_text(cr, ui_font, "Unpack the .zso images (for an OPL that cannot read ZSO)", ox + 35, cy, w - 70, 0, 0, 0, 0, 1, false);
	}
}
static void mm_show_progress(void) {
	dlg_close(); dlg.kind = D_MMPROG; dlg.icon = NULL;
	static const char *t[12] = { "", "Installing...", "Deleting...", "Copying...", "Deleting...", "Renaming...", "Reading the memory card...", "Deleting...", "Copying...", "Copying...", "Checking...", "Installing..." };
	snprintf(dlg.title, sizeof dlg.title, "%s", t[MJ.kind < 12 ? MJ.kind : 0]);
	dlg_buttons(1, 0, "Cancel", NULL, NULL);
}
static void mm_add_games(void) {                      /* the bar's own command: Add games, Import save, Add program */
	if (!mm_connected() || mm_busy()) return;
#ifdef WITH_MEMENTO
	mm_jobs_start(mm_place == 0 ? 1 : mm_place == 2 ? 8 : mm_place == 3 ? 3 : 0);
	if (MJ.kind == 0) MJ.phase = 0; else mm_jobs_go();
#endif
}
static void mm_open_card(const char *name) {
	if (mm_busy()) return;
#ifdef WITH_MEMENTO
	mm_jobs_start(6); snprintf(MJ.arg, sizeof MJ.arg, "%s", name); snprintf(MJ.item, sizeof MJ.item, "%s", name); mm_jobs_go();
#else
	(void)name;
#endif
}
static void mm_ask_delete(void) {
	if (!mm_game_selected()) return;
	struct game *g = &games[gm_vis[gm_sel]];
	dlg_close(); dlg.kind = D_MMDEL; dlg.icon = NULL; dlg.chk = false;
	snprintf(dlg.title, sizeof dlg.title, "%s", g->kind == 3 ? "Delete Saved Game" : g->kind == 4 ? "Delete Program" : "Delete Game");
	snprintf(dlg.l1, sizeof dlg.l1, "%s", g->kind == 3 ? "Are you sure you want to permanently delete this saved game from the memory card?"
		: g->kind == 4 ? "Are you sure you want to permanently delete this program from the disk?" : "Are you sure you want to permanently delete this game from the disk?");
	snprintf(dlg.key[0], sizeof dlg.key[0], "%s", g->id); snprintf(dlg.val[0], sizeof dlg.val[0], "%s", g->name);
	dlg_buttons(2, 0, "&Yes", "&No", NULL);
}
/* the job is over: close the box, say what went wrong, read the disk again */
static bool mm_jobs_poll(void) {
	if (MJ.phase == 2 && dlg.kind != D_MMPROG) { mm_show_progress(); return true; }
	if (MJ.phase != 3) return false;
	MJ.phase = 0;
	if (!(MJ.kind == 1 && MJ.ask)) MJ.preset = false;
	if (dlg.kind == D_MMPROG) dlg_close();
	static const char *t[12] = { "Memento", "Add Games", "Delete Game", "Add Programs", "Delete Program", "Rename", "Memory Card", "Delete Saved Game", "Import Saved Games", "Export", "Check the Image", "Add Games" };
	const char *tt = t[MJ.kind < 12 ? MJ.kind : 0];
	if (MJ.kind == 1 && MJ.ask) { mm_ask_add(); return true; }  /* the files are chosen: how to install them */
	if (MJ.errors && MJ.errors->len) show_error(tt, MJ.errors->str);
	else if (MJ.notes && MJ.notes->len) show_error(tt, MJ.notes->str);
	if (MJ.kind == 6 && MJ.ok) mm_go(2);                         /* the card is open: its saves */
	else if (MJ.kind == 7 || MJ.kind == 8) { if (mm_place == 2) mm_go(2); }
	else if ((MJ.kind <= 5 || MJ.kind == 11) && (MJ.removing || MJ.ok || MJ.kind == 5)) mm_reread();
	return true;
}
static void mm_dlg_click(int kind, int b) {
	if (kind == D_MMADD) {                                /* Install or Cancel */
		dlg_close();
		if (b != 0) { MJ.preset = false; return; }
#ifdef WITH_MEMENTO
		mm_jobs_start(11); mm_jobs_go();
#endif
		return;
	}
	if (kind == D_MMPROPS) {                              /* OK, Cancel, Apply */
		if (mm_props_phase() != 2) return;
		if (b == 1) { dlg_close(); mm_props_apply_cancel(); } else mm_props_apply(b == 0);
		return;
	}
	if (kind == D_MMPROG) { MJ.cancel = 1; snprintf(dlg.title, sizeof dlg.title, "Cancelling..."); return; }   /* the current step stops where it can */
	if (kind == D_MMREN) {                                /* Rename a program: OK */
		char from[300], to[256]; snprintf(from, sizeof from, "%s", dlg.key[0]); snprintf(to, sizeof to, "%s", dlg.edit); dlg_close();
		if (b != 0 || !to[0] || !strcmp(from, to) || mm_busy()) return;
#ifdef WITH_MEMENTO
		mm_jobs_start(5); snprintf(MJ.arg, sizeof MJ.arg, "%s", from); snprintf(MJ.arg2, sizeof MJ.arg2, "%s", to); snprintf(MJ.item, sizeof MJ.item, "%s", from); mm_jobs_go();
#endif
		return;
	}
	int gkind = 0; for (int i = 0; i < n_games; i++) if (!strcmp(games[i].id, dlg.key[0])) gkind = games[i].kind;
	if (gkind == 3 || gkind == 4) {                       /* a save, a program */
		char id[300], title[200]; snprintf(id, sizeof id, "%s", dlg.key[0]); snprintf(title, sizeof title, "%s", dlg.val[0]); dlg_close();
		if (b != 0 || mm_busy()) return;
#ifdef WITH_MEMENTO
		mm_jobs_start(gkind == 3 ? 7 : 4); snprintf(MJ.arg, sizeof MJ.arg, "%s", id); snprintf(MJ.arg2, sizeof MJ.arg2, "%s", title); snprintf(MJ.item, sizeof MJ.item, "%s", title); mm_jobs_go();
#endif
		return;
	}
	bool yes = b == 0, ps1 = false; char id[300], title[200];
	snprintf(id, sizeof id, "%s", dlg.key[0]); snprintf(title, sizeof title, "%s", dlg.val[0]);
	for (int i = 0; i < n_games; i++) if (!strcmp(games[i].id, id)) ps1 = strcmp(games[i].plat, "PlayStation 2") != 0;
	bool folder = dlg.chk;
	dlg_close();
	if (!yes || mm_busy()) return;
#ifdef WITH_MEMENTO
	mm_jobs_start(2);
	snprintf(MJ.rm_id, sizeof MJ.rm_id, "%s", id); snprintf(MJ.rm_title, sizeof MJ.rm_title, "%s", title);
	MJ.rm_ps1 = ps1; MJ.rm_folder = ps1 && folder;
	snprintf(MJ.item, sizeof MJ.item, "%s", title);
	mm_jobs_go();
#else
	(void)ps1; (void)folder;
#endif
}
static void mm_dlg_draw(cairo_t *cr, double x, double y, int w, int h) {
	if (dlg.kind == D_MMADD) { mm_add_draw(cr, x, y, w); return; }
	if (dlg.kind == D_MMPROPS) { mm_props_draw(cr, x, y, w, h); return; }
	if (dlg.kind == D_MMDEL) {                                       /* Vista's "Delete File" question, the game's cover beside its name */
		ui_set_face(cr); cairo_rectangle(cr, x + (dlg_in_win ? 0 : 6), y + (dlg_in_win ? 0 : 28), w - (dlg_in_win ? 0 : 12), h - (dlg_in_win ? 0 : 34)); cairo_fill(cr);
		double ox = x + 8, oy = y + 27;
		ui_text(cr, ui_font, dlg.l1, ox + 16, oy + 16, w - 40, 0, 0, 0, 0, 1, false);
		struct game *g = NULL; for (int i = 0; i < n_games; i++) if (!strcmp(games[i].id, dlg.key[0])) g = &games[i];
		if (g) {
			gm_picture(cr, g->icon, ox + 24, oy + 42, 96);
			char sz[32], l[160]; mm_size(g->bytes, sz, sizeof sz);
			ui_text(cr, ui_font, g->name, ox + 140, oy + 44, w - 170, 0, 0, 0, 0, 1, false);
			if (g->kind != 0) { char tl[4][160]; int n = mm_tip(g, tl); for (int k = 0; k < n; k++) ui_text(cr, ui_font, tl[k], ox + 140, oy + 60 + 16 * k, w - 170, 0, 0, 0, 0, 1, false); dlg.chk_r = (struct rect){ 0, 0, 0, 0 }; return; }
			snprintf(l, sizeof l, "Platform: %s", g->plat); ui_text(cr, ui_font, l, ox + 140, oy + 60, w - 170, 0, 0, 0, 0, 1, false);
			snprintf(l, sizeof l, "Serial: %s", g->serial); ui_text(cr, ui_font, l, ox + 140, oy + 76, w - 170, 0, 0, 0, 0, 1, false);
			snprintf(l, sizeof l, "Size: %s", sz); ui_text(cr, ui_font, l, ox + 140, oy + 92, w - 170, 0, 0, 0, 0, 1, false);
			if (strcmp(g->plat, "PlayStation 2")) {                 /* a PS1 game keeps its memory card unless asked */
				dlg.chk_r = (struct rect){ ox + 16, oy + 144, w - 60, 16 };
				ui_checkbox(cr, ox + 16, oy + 145, dlg.chk, true, inr(dlg.chk_r, px, py), false);
				ui_text(cr, ui_font, "Also delete its memory card, settings and fix files", ox + 35, oy + 143, w - 70, 0, 0, 0, 0, 1, false);
			} else dlg.chk_r = (struct rect){ 0, 0, 0, 0 };
		}
		return;
	}
	if (dlg.kind == D_MMREN) {                                       /* Rename a program: a line to type in */
		double ox = x + 8, oy = y + 27;
		ui_text(cr, ui_font, "Type the program's new name (it must end in .ELF):", ox + 14, oy + 14, w - 40, 0, 0, 0, 0, 1, false);
		struct rect er = { ox + 14, oy + 38, w - 44, 22 };
		ui_list_box(cr, er.x, er.y, er.w, er.h);
		int tw = ui_text(cr, ui_font, dlg.edit, er.x + 4, er.y + 3, er.w - 8, 0, 0, 0, 0, 1, false);
		if ((now_ms() / 500) % 2 == 0) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, er.x + 5 + tw, er.y + 4, 1, 14); cairo_fill(cr); }
		return;
	}
	/* Installing / Deleting: the copy box's flying papers, the game, a green bar */
	char buf[300], what[160], item[200]; unsigned long long pm; int i, n;
	pthread_mutex_lock(&MJ.m); snprintf(what, sizeof what, "%s", MJ.what); snprintf(item, sizeof item, "%s", MJ.item); pm = MJ.permil; i = MJ.i; n = MJ.n; pthread_mutex_unlock(&MJ.m);
	draw_papers(cr, x, y);
	cairo_translate(cr, 0, 56);
	switch (MJ.kind) {
	case 1: case 11: snprintf(buf, sizeof buf, "Installing %d game%s to %s", n, n == 1 ? "" : "s", MM.name); break;
	case 3: snprintf(buf, sizeof buf, "Copying %d program%s to %s", n, n == 1 ? "" : "s", MM.name); break;
	case 6: snprintf(buf, sizeof buf, "Reading the memory card from %s", MM.name); break;
	case 8: snprintf(buf, sizeof buf, "Copying %d saved game%s to %s", n, n == 1 ? "" : "s", MC.name); break;
	case 10: snprintf(buf, sizeof buf, "Comparing with Redump's list of good dumps"); break;
	default: snprintf(buf, sizeof buf, "%s", MJ.kind == 5 ? "Renaming 1 program" : MJ.kind == 7 ? "Deleting 1 saved game" : MJ.kind == 4 ? "Deleting 1 program" : "Deleting 1 game"); break;
	}
	ui_text(cr, ui_font, buf, x + 20, y + 40, w - 40, 0, 0, 0, 0, 1, false);
	snprintf(buf, sizeof buf, "%s%s%s", item, what[0] ? " - " : "", what);
	ui_text(cr, ui_font, buf, x + 20, y + 66, w - 40, 0, 0.3, 0.3, 0.3, 1, false);
	double frac = MJ.kind == 11 || MJ.kind == 10 ? (n > 0 ? (i + pm / 1000.0) / n : 0) : 0.5; if (frac > 1) frac = 1;
	rrect(cr, x + 20.5, y + 92.5, w - 41, 18, 3);
	cairo_set_source_rgb(cr, 0.93, 0.93, 0.93); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0.55, 0.60, 0.65); cairo_stroke(cr);
	if (frac > 0.002) {
		rrect(cr, x + 22, y + 94, (w - 44) * frac, 15, 2);
		cairo_pattern_t *pg = cairo_pattern_create_linear(0, y + 94, 0, y + 109);
		cairo_pattern_add_color_stop_rgb(pg, 0, 0.55, 0.90, 0.55); cairo_pattern_add_color_stop_rgb(pg, 0.5, 0.15, 0.72, 0.18); cairo_pattern_add_color_stop_rgb(pg, 1, 0.35, 0.82, 0.35);
		cairo_set_source(cr, pg); cairo_fill(cr); cairo_pattern_destroy(pg);
	}
	if (MJ.kind == 11) { snprintf(buf, sizeof buf, "Game %d of %d", i + 1 > n ? n : i + 1, n); ui_text(cr, ui_font, buf, x + 20, y + 118, w - 40, 0, 0.3, 0.3, 0.3, 1, false); }
	cairo_translate(cr, 0, -56);
}

/* ---- a game's Properties (phase 3a): General, Pictures (the seven OPL pictures: replace from a file or download again),
   Compatibility (PS2: OPL's modes, DMA, a forced video mode, the alternative startup file). Read and written by Memento's
   core in a thread; laid out as Vista's property sheets (the drive's, shell/burn.c: Segoe UI 8, the tab strip, OK / Cancel / Apply) ---- */
#define PP_TYPES 8
static struct {
	volatile int phase;                /* 0 nothing, 1 reading, 2 read (the sheet opens), 3 writing, 4 written, 5 the Open box for a picture */
	int tab, art_sel, combo, combo_top; bool close_after, alt_focus, reset, dirty;
	char key[300], serial[24], title[96]; bool ps1;
	int ntypes; char tkey[PP_TYPES][8], tlabel[PP_TYPES][32];
	char pend[PP_TYPES][PATH_MAX]; bool pend_set[PP_TYPES];       /* a picture to put: a file, or "" = download it again */
	unsigned compat; int dma, gsm; bool gsm_on; char alt[200];
	struct rect tab_r[5], cell_r[PP_TYPES], chg_r, dl_r, chk_r[6], dma_r, gsmon_r, gsm_r, alt_r, reset_r, list_r[12];
	char err[600];
	int tabs[5], ntabs;                /* 0 General, 1 Pictures, 2 Compatibility, 3 Cheats (PS2), 4 Fixes (PS1) */
	/* Cheats: the list as text, the engine switch; Fixes: POPStarter's four switches, the other lines (in the same text box),
	   the fix files (and what to add / remove with OK) */
	GString *ed; size_t caret; int ed_top; bool ed_focus; struct rect ed_r; bool text_dirty; char status[160];
	bool cheats_on, had_cheats;
	bool fx[4]; bool fx_crlf;
	char files[16][64]; int nfiles, file_sel; char add[8][PATH_MAX]; int nadd; char del[16][64]; int ndel;
	struct rect fx_r[4], files_r, cload_r, cpaste_r, cclear_r, fadd_r, frm_r, con_r;
	volatile int choose_what;          /* the Open box: 0 a picture, 1 a cheat list, 2 a fix file */
} PP;
static int mm_props_phase(void) { return PP.phase; }
static void mm_props_apply_cancel(void) { PP.phase = 0; }
static const int pp_dma_order[8] = { 7, 6, 5, 4, 3, 2, 1, 0 };   /* UDMA 4 (the default) first, as Memento lists them */
static const char *pp_compat[6] = { "Accurate reads", "Alternative data read method", "Unhook syscalls", "Skip videos", "Emulate DVD-DL", "Disable in-game reset" };

#ifdef WITH_MEMENTO
static void *mm_props_thread(void *arg) {
	(void)arg; GError *e = NULL; PP.err[0] = 0;
	if (PP.phase == 1) {                                       /* read: the settings, and this game's pictures into the cache */
		if (!PP.ps1) {
			GameSettings s; game_settings_init(&s);
			if (ops_get_settings(MM.ops, PP.serial, &s, &e)) { PP.compat = s.compat; PP.dma = s.dma; PP.gsm_on = s.gsm_on; PP.gsm = s.gsm_vmode; snprintf(PP.alt, sizeof PP.alt, "%s", s.alt_startup ? s.alt_startup : ""); }
			else snprintf(PP.err, sizeof PP.err, "%s", e ? e->message : "The settings could not be read.");
			game_settings_clear(&s); g_clear_error(&e);
			char *t = NULL;                                    /* the cheat list */
			if (ops_get_cheats(MM.ops, PP.serial, &t, NULL) && t) { g_string_assign(PP.ed, t); PP.had_cheats = true; }
			g_free(t);
		} else {                                               /* CHEATS.TXT of the game's folder, and its fix files */
			char *t = NULL;
			if (ops_get_ps1_fixes(MM.ops, PP.key, &t, NULL)) {
				Ps1Fixes *f = ps1fix_parse(t);
				if (f) { PP.fx[0] = f->cache1; PP.fx[1] = f->subcdstatus; PP.fx[2] = f->codecache0; PP.fx[3] = f->undo_fixes; PP.fx_crlf = f->crlf; g_string_assign(PP.ed, f->other ? f->other : ""); ps1fix_free(f); }
			}
			g_free(t);
			GPtrArray *fl = NULL;
			if (ops_list_fix_files(MM.ops, PP.key, &fl, NULL) && fl) { for (guint i = 0; i < fl->len && PP.nfiles < 16; i++) snprintf(PP.files[PP.nfiles++], 64, "%s", ((LibFile *)g_ptr_array_index(fl, i))->name); g_ptr_array_free(fl, TRUE); }
		}
		GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
		for (int i = 0; i < PP.ntypes; i++) { char *n = g_strdup_printf("%s_%s.png", PP.serial, PP.tkey[i]); if (MM.lib && g_hash_table_contains(MM.lib->art, n)) g_ptr_array_add(names, n); else g_free(n); }
		g_ptr_array_add(names, NULL);
		if (MM.art[0]) backend_cache_art(MM.be, MM.lib, (char *const *)names->pdata, MM.art, NULL);
		g_ptr_array_free(names, TRUE);
		PP.phase = 2;
	} else if (PP.phase == 3) {                                /* write what changed */
		Ps2gmPlatform plat = PP.ps1 ? PS2GM_PS1 : PS2GM_PS2;
		for (int i = 0; i < PP.ntypes && !e; i++) if (PP.pend_set[i]) {
			if (ops_set_art(MM.ops, PP.serial, plat, PP.tkey[i], PP.pend[i][0] ? PP.pend[i] : NULL, FALSE, NULL, NULL, &e)) PP.pend_set[i] = false;
		}
		if (!e && !PP.ps1 && PP.reset) { if (ops_reset_settings(MM.ops, PP.serial, &e)) PP.reset = false; }
		else if (!e && !PP.ps1 && PP.dirty) {
			GameSettings s; game_settings_init(&s);
			s.compat = PP.compat; s.dma = PP.dma; s.gsm_on = PP.gsm_on; s.gsm_vmode = PP.gsm; g_free(s.alt_startup); s.alt_startup = g_strdup(PP.alt);
			if (ops_set_settings(MM.ops, PP.serial, &s, &e)) PP.dirty = false;
			game_settings_clear(&s);
		}
		if (!e && PP.text_dirty && !PP.ps1) {                  /* the cheats: an empty box removes them */
			const char *t = PP.ed->str; while (*t == ' ' || *t == '\n' || *t == '\r' || *t == '\t') t++;
			CheatInfo info; if (ops_set_cheats(MM.ops, PP.serial, *t ? PP.ed->str : NULL, *t && PP.cheats_on, &info, &e)) PP.text_dirty = false;
		}
		if (!e && PP.ps1 && PP.text_dirty) {                   /* the fixes file */
			Ps1Fixes f = { PP.fx[0], PP.fx[1], PP.fx[2], PP.fx[3], (char *)PP.ed->str, PP.fx_crlf }; char *t = NULL;
			if (ps1fix_compose(&f, &t, &e) && ops_set_ps1_fixes(MM.ops, PP.key, t, &e)) PP.text_dirty = false;
			g_free(t);
		}
		for (int i = 0; !e && PP.ps1 && i < PP.ndel; i++) ops_remove_fix_file(MM.ops, PP.key, PP.del[i], &e);
		for (int i = 0; !e && PP.ps1 && i < PP.nadd; i++) ops_add_fix_file(MM.ops, PP.key, PP.add[i], &e);
		if (!e) PP.ndel = PP.nadd = 0;
		if (e) snprintf(PP.err, sizeof PP.err, "%s", e->message);
		g_clear_error(&e);
		PP.phase = 4;
	} else if (PP.phase == 5) {                                /* Wayhorn's Open box: a picture, a cheat list or a fix file */
		static const char *cmd[3] = {
			"wayhorn-explorer --open --title 'Choose a Picture' --filter '*.png;*.jpg;*.jpeg;*.bmp;*.webp;*.PNG;*.JPG' --filter-label 'Pictures (*.png, *.jpg, *.bmp, *.webp)' 2>/dev/null",
			"wayhorn-explorer --open --title 'Choose a Cheat List' --filter '*.cht;*.txt;*.CHT;*.TXT' --filter-label 'Cheat lists (*.cht, *.txt)' 2>/dev/null",
			"wayhorn-explorer --open --title 'Choose a Fix File (TROJAN_#.BIN or PATCH_#.BIN)' --filter '*.BIN;*.bin' --filter-label 'Fix files (*.BIN)' 2>/dev/null" };
		FILE *f = popen(cmd[PP.choose_what], "r");
		char l[PATH_MAX + 16];
		if (f && fgets(l, sizeof l, f)) {
			l[strcspn(l, "\r\n")] = 0; char *pth = g_filename_from_uri(l, NULL, NULL);
			if (pth && PP.choose_what == 0) { snprintf(PP.pend[PP.art_sel], sizeof PP.pend[0], "%s", pth); PP.pend_set[PP.art_sel] = true; }
			else if (pth && PP.choose_what == 1) {
				char *t = NULL; gsize n = 0;
				if (g_file_get_contents(pth, &t, &n, NULL) && g_utf8_validate(t, n, NULL)) { g_string_assign(PP.ed, t); PP.caret = PP.ed->len; PP.text_dirty = true; }
				else snprintf(PP.status, sizeof PP.status, "That is not a text file: cheat lists are plain text.");
				g_free(t);
			} else if (pth && PP.choose_what == 2 && PP.nadd < 8) snprintf(PP.add[PP.nadd++], PATH_MAX, "%s", pth);
			g_free(pth);
		}
		if (f) pclose(f);
		PP.phase = 2;
	}
	wake();
	return NULL;
}
#endif
static void mm_props_run(int phase) {
#ifdef WITH_MEMENTO
	PP.phase = phase; pthread_t th;
	if (pthread_create(&th, NULL, mm_props_thread, NULL) == 0) pthread_detach(th); else PP.phase = 0;
#else
	(void)phase;
#endif
}
static void mm_props_open(int gi) {
	struct game *g = &games[gi];
	if (g->kind != 0 || mm_busy()) return;
	memset(&PP.pend_set, 0, sizeof PP.pend_set);
	PP.tab = 0; PP.art_sel = 0; PP.combo = 0; PP.alt_focus = PP.reset = PP.dirty = PP.close_after = false; PP.err[0] = 0;
	PP.compat = 0; PP.dma = 7; PP.gsm = 0; PP.gsm_on = false; PP.alt[0] = 0;
	snprintf(PP.key, sizeof PP.key, "%s", g->id); snprintf(PP.serial, sizeof PP.serial, "%s", g->serial); snprintf(PP.title, sizeof PP.title, "%s", g->name);
	PP.ps1 = strcmp(g->plat, "PlayStation 2") != 0;
	PP.ntypes = 0;
#ifdef WITH_MEMENTO
	guint n = 0; const ArtType *t = art_types(&n);
	for (guint i = 0; i < n && PP.ntypes < PP_TYPES; i++) { snprintf(PP.tkey[PP.ntypes], 8, "%s", t[i].key); snprintf(PP.tlabel[PP.ntypes], 32, "%s", t[i].label); PP.ntypes++; }
#endif
	if (!PP.serial[0] && !PP.ps1) return;
	if (!PP.ed) PP.ed = g_string_new(NULL);
	g_string_truncate(PP.ed, 0); PP.caret = 0; PP.ed_top = 0; PP.ed_focus = PP.text_dirty = PP.had_cheats = false; PP.cheats_on = true;
	memset(PP.fx, 0, sizeof PP.fx); PP.fx_crlf = true; PP.nfiles = PP.nadd = PP.ndel = 0; PP.file_sel = -1; PP.status[0] = 0;
	PP.ntabs = 0; PP.tabs[PP.ntabs++] = 0; PP.tabs[PP.ntabs++] = 1;
	if (PP.ps1) PP.tabs[PP.ntabs++] = 4; else { PP.tabs[PP.ntabs++] = 2; PP.tabs[PP.ntabs++] = 3; }
	mm_props_run(1);
}
static bool mm_props_poll(void) {
	if (PP.phase == 2 && dlg.kind != D_MMPROPS && !PP.close_after) {
		dlg_close(); dlg.kind = D_MMPROPS; dlg.icon = NULL;
		snprintf(dlg.title, sizeof dlg.title, "%s Properties", PP.title);
		dlg_buttons(3, 0, "OK", "Cancel", "&Apply");
		return true;
	}
	if (PP.phase != 4) return false;
	PP.phase = 2;
	if (PP.err[0]) { char m[700]; snprintf(m, sizeof m, "%s", PP.err); dlg_close(); PP.phase = 0; show_error("Properties", m); }
	else if (PP.close_after) { dlg_close(); PP.phase = 0; }
	else snprintf(dlg.title, sizeof dlg.title, "%s Properties", PP.title);
	mm_reread();                                              /* new pictures show in the library */
	return true;
}
static void mm_props_apply(bool close) {
	bool any = PP.dirty || PP.reset || PP.text_dirty || PP.nadd || PP.ndel; for (int i = 0; i < PP.ntypes; i++) any |= PP.pend_set[i];
	if (!any) { if (close) { dlg_close(); PP.phase = 0; } return; }
	PP.close_after = close; PP.combo = 0;
	snprintf(dlg.title, sizeof dlg.title, "Saving...");
	mm_props_run(3);
}
static void mm_props_axis(double dy) {
	if ((PP.tabs[PP.tab] == 3 || PP.tabs[PP.tab] == 4) && inr(PP.ed_r, px, py)) { int nl; ed_lines(&nl); PP.ed_top += dy > 0 ? 3 : -3; int rows = (int)((PP.ed_r.h - 6) / 14); if (PP.ed_top > nl - rows) PP.ed_top = nl - rows; if (PP.ed_top < 0) PP.ed_top = 0; return; }
	if (PP.combo == 2) { PP.combo_top += dy > 0 ? 2 : -2; if (PP.combo_top > GAME_GSM_MODES_N - 10) PP.combo_top = GAME_GSM_MODES_N - 10; if (PP.combo_top < 0) PP.combo_top = 0; }
}
static bool ed_key(xkb_keysym_t sym, uint32_t key) {         /* a plain multi-line text box: typing, arrows, paste */
	GString *t = PP.ed; size_t c = PP.caret > t->len ? t->len : PP.caret;
	bool ctrl = raw_ctrl || (xkb_st && xkb_state_mod_name_is_active(xkb_st, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0);
	if (sym == XKB_KEY_Escape || sym == XKB_KEY_Tab) return false;
	if (ctrl && (sym == XKB_KEY_v || sym == XKB_KEY_V)) {     /* the clipboard, through wl-paste */
		FILE *f = popen("wl-paste -n -t text/plain 2>/dev/null || wl-paste -n 2>/dev/null", "r"); char buf[4096]; size_t n;
		GString *in = g_string_new(NULL); while (f && (n = fread(buf, 1, sizeof buf, f)) > 0) g_string_append_len(in, buf, n); if (f) pclose(f);
		if (g_utf8_validate(in->str, in->len, NULL)) { g_string_insert_len(t, c, in->str, in->len); c += in->len; PP.text_dirty = true; }
		g_string_free(in, TRUE);
	} else if (ctrl && (sym == XKB_KEY_a || sym == XKB_KEY_A)) c = t->len;
	else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { g_string_insert_c(t, c, '\n'); c++; PP.text_dirty = true; }
	else if (sym == XKB_KEY_BackSpace) { if (c > 0) { size_t k = c - 1; while (k > 0 && (t->str[k] & 0xC0) == 0x80) k--; g_string_erase(t, k, c - k); c = k; PP.text_dirty = true; } }
	else if (sym == XKB_KEY_Delete) { if (c < t->len) { size_t k = c + 1; while (k < t->len && (t->str[k] & 0xC0) == 0x80) k++; g_string_erase(t, c, k - c); PP.text_dirty = true; } }
	else if (sym == XKB_KEY_Left) { if (c > 0) { c--; while (c > 0 && (t->str[c] & 0xC0) == 0x80) c--; } }
	else if (sym == XKB_KEY_Right) { if (c < t->len) { c++; while (c < t->len && (t->str[c] & 0xC0) == 0x80) c++; } }
	else if (sym == XKB_KEY_Home) { while (c > 0 && t->str[c - 1] != '\n') c--; }
	else if (sym == XKB_KEY_End) { while (c < t->len && t->str[c] != '\n') c++; }
	else if (sym == XKB_KEY_Up || sym == XKB_KEY_Down) {     /* the same column of the line above / below */
		size_t ls = c; while (ls > 0 && t->str[ls - 1] != '\n') ls--; size_t col = c - ls;
		if (sym == XKB_KEY_Up) { if (ls == 0) return true; size_t ps = ls - 1; while (ps > 0 && t->str[ps - 1] != '\n') ps--; c = ps + col < ls - 1 ? ps + col : ls - 1; }
		else { size_t le = c; while (le < t->len && t->str[le] != '\n') le++; if (le >= t->len) return true; size_t ns = le + 1, ne = ns; while (ne < t->len && t->str[ne] != '\n') ne++; c = ns + col < ne ? ns + col : ne; }
	} else {
		char u[16]; int n = xkb_st ? xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u) : 0;
		if (n > 0 && (unsigned char)u[0] >= 0x20 && u[0] != 0x7f) { g_string_insert_len(t, c, u, n); c += n; PP.text_dirty = true; }
	}
	PP.caret = c;
	int line = 0; for (size_t i = 0; i < c; i++) if (t->str[i] == '\n') line++;   /* keep the caret in view */
	int rows = (int)((PP.ed_r.h - 6) / 14); if (rows < 1) rows = 1;
	if (line < PP.ed_top) PP.ed_top = line; else if (line >= PP.ed_top + rows) PP.ed_top = line - rows + 1;
	return true;
}
static bool mm_props_key(xkb_keysym_t sym, uint32_t key) {
	if (PP.ed_focus && (PP.tabs[PP.tab] == 3 || PP.tabs[PP.tab] == 4)) return ed_key(sym, key);
	if (!PP.alt_focus || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_Escape || sym == XKB_KEY_Tab) return false;
	edit_key(PP.alt, sizeof PP.alt, sym, key); PP.dirty = true; PP.reset = false;
	return true;
}
static bool mm_props_click(double x, double y) {
	if (PP.phase != 2) return true;                          /* reading / writing / the Open box: wait */
	if (PP.combo) {                                           /* an open list: pick, or close it */
		int n = PP.combo == 1 ? 8 : 10;
		for (int i = 0; i < n; i++) if (inr(PP.list_r[i], x, y)) {
			if (PP.combo == 1) PP.dma = pp_dma_order[i]; else PP.gsm = PP.combo_top + i;
			PP.dirty = true; PP.reset = false;
		}
		PP.combo = 0; return true;
	}
	for (int i = 0; i < PP.ntabs; i++) if (inr(PP.tab_r[i], x, y)) { PP.tab = i; PP.alt_focus = PP.ed_focus = false; return true; }
	PP.alt_focus = PP.ed_focus = false;
	int tid = PP.tabs[PP.tab];
	if (tid == 3 || tid == 4) {
		if (inr(PP.ed_r, x, y)) {                               /* focus, and the caret where the click was */
			PP.ed_focus = true;
			int row = PP.ed_top + (int)((y - PP.ed_r.y - 3) / 14), line = 0; size_t i = 0, c = 0;
			while (i < PP.ed->len && line < row) { if (PP.ed->str[i] == '\n') line++; i++; }
			c = i; size_t e = c; while (e < PP.ed->len && PP.ed->str[e] != '\n') e++;
			char tmp[1024]; size_t best = c;
			for (size_t k = c; k <= e; k++) { if (k > c && (PP.ed->str[k] & 0xC0) == 0x80) continue; snprintf(tmp, sizeof tmp, "%.*s", (int)(k - c), PP.ed->str + c); if (ui_text_width(DKF, tmp) <= x - PP.ed_r.x - 4) best = k; else break; }
			PP.caret = best; return true;
		}
	}
	if (tid == 3) {
		if (inr(PP.cload_r, x, y)) { PP.choose_what = 1; mm_props_run(5); return true; }
		if (inr(PP.cpaste_r, x, y)) { PP.ed_focus = true; PP.caret = PP.ed->len; xkb_keysym_t v = XKB_KEY_v; bool rc = raw_ctrl; raw_ctrl = true; ed_key(v, 0); raw_ctrl = rc; return true; }
		if (inr(PP.cclear_r, x, y)) { g_string_truncate(PP.ed, 0); PP.caret = 0; PP.ed_top = 0; PP.text_dirty = true; return true; }
		if (inr(PP.con_r, x, y)) { PP.cheats_on = !PP.cheats_on; PP.text_dirty = true; return true; }
	} else if (tid == 4) {
		for (int i = 0; i < 4; i++) if (inr(PP.fx_r[i], x, y)) { PP.fx[i] = !PP.fx[i]; PP.text_dirty = true; return true; }
		if (inr(PP.files_r, x, y)) { int r = (int)((y - PP.files_r.y - 2) / 16); PP.file_sel = r < PP.nfiles + PP.nadd ? r : -1; return true; }
		if (inr(PP.fadd_r, x, y)) { PP.choose_what = 2; mm_props_run(5); return true; }
		if (inr(PP.frm_r, x, y) && PP.file_sel >= 0) {
			if (PP.file_sel < PP.nfiles) { if (PP.ndel < 16) snprintf(PP.del[PP.ndel++], 64, "%s", PP.files[PP.file_sel]); for (int k = PP.file_sel; k < PP.nfiles - 1; k++) memcpy(PP.files[k], PP.files[k + 1], 64); PP.nfiles--; }
			else { int k = PP.file_sel - PP.nfiles; for (; k < PP.nadd - 1; k++) memcpy(PP.add[k], PP.add[k + 1], PATH_MAX); PP.nadd--; }
			PP.file_sel = -1; return true;
		}
	}
	if (tid == 1) {
		for (int i = 0; i < PP.ntypes; i++) if (inr(PP.cell_r[i], x, y)) { PP.art_sel = i; return true; }
		if (inr(PP.chg_r, x, y)) { PP.choose_what = 0; mm_props_run(5); return true; }
		if (inr(PP.dl_r, x, y)) { PP.pend[PP.art_sel][0] = 0; PP.pend_set[PP.art_sel] = true; return true; }
	} else if (tid == 2) {
		for (int i = 0; i < 6; i++) if (inr(PP.chk_r[i], x, y)) { PP.compat ^= 1u << i; PP.dirty = true; PP.reset = false; return true; }
		if (inr(PP.dma_r, x, y)) { PP.combo = 1; return true; }
		if (inr(PP.gsmon_r, x, y)) { PP.gsm_on = !PP.gsm_on; PP.dirty = true; PP.reset = false; return true; }
		if (PP.gsm_on && inr(PP.gsm_r, x, y)) { PP.combo = 2; PP.combo_top = PP.gsm > 4 ? PP.gsm - 4 : 0; if (PP.combo_top > GAME_GSM_MODES_N - 10) PP.combo_top = GAME_GSM_MODES_N - 10; return true; }
		if (inr(PP.alt_r, x, y)) { PP.alt_focus = true; return true; }
		if (inr(PP.reset_r, x, y)) { PP.compat = 0; PP.dma = 7; PP.gsm_on = false; PP.gsm = 0; PP.alt[0] = 0; PP.reset = true; PP.dirty = false; return true; }
	}
	return false;
}
static const char *pp_dma_name(int m) {
#ifdef WITH_MEMENTO
	return game_dma_name(m);
#else
	(void)m; return "";
#endif
}
static const char *pp_gsm_name(int m) {
#ifdef WITH_MEMENTO
	return game_gsm_mode_name(m);
#else
	(void)m; return "";
#endif
}
static void ed_lines(int *nl) { int n = 1; for (size_t i = 0; i < PP.ed->len; i++) if (PP.ed->str[i] == '\n') n++; *nl = n; }
static void ed_draw(cairo_t *cr) {                          /* the text box: a list box frame, the lines from ed_top, the caret */
	struct rect r = PP.ed_r;
	ui_list_box(cr, r.x, r.y, r.w, r.h);
	cairo_save(cr); cairo_rectangle(cr, r.x + 2, r.y + 2, r.w - 4, r.h - 4); cairo_clip(cr);
	int rows = (int)((r.h - 6) / 14), line = 0; size_t i = 0, c = PP.caret > PP.ed->len ? PP.ed->len : PP.caret;
	while (i <= PP.ed->len && line < PP.ed_top + rows) {
		size_t e = i; while (e < PP.ed->len && PP.ed->str[e] != '\n') e++;
		if (line >= PP.ed_top) {
			char buf[1024]; snprintf(buf, sizeof buf, "%.*s", (int)(e - i), PP.ed->str + i);
			double ly = r.y + 3 + (line - PP.ed_top) * 14;
			ui_text(cr, DKF, buf, r.x + 4, ly, r.w - 8, 0, 0, 0, 0, 1, false);
			if (PP.ed_focus && c >= i && c <= e && (now_ms() / 500) % 2 == 0) { snprintf(buf, sizeof buf, "%.*s", (int)(c - i), PP.ed->str + i); cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, r.x + 4 + ui_text_width(DKF, buf), ly, 1, 13); cairo_fill(cr); }
		}
		i = e + 1; line++;
	}
	cairo_restore(cr);
}
static void pp_button(cairo_t *cr, struct rect *rr, double x, double y, double w, const char *label, bool en) {
	*rr = (struct rect){ x, y, w, 23 };
	ui_button_frame(cr, x, y, w, 23, ui_button_state(en, en && inr(*rr, px, py), false, false));
	ui_text(cr, DKF, label, x, y + 4, w, 1, en ? 0 : 0.55, en ? 0 : 0.55, en ? 0 : 0.55, 1, false);
}
static void mm_props_text_page(cairo_t *cr, double x, double y, int tid) {
	if (tid == 3) {                                         /* Cheats (PS2): OPL's +OPL/CHT/<serial>.cht */
		ui_text(cr, DKF, "One cheat per block: a line with its name, then its code lines.", x + 29, y + 66, 320, 0, 0, 0, 0, 1, false);
		ui_text(cr, DKF, "Paste a list here (Ctrl+V) or load one from a file.", x + 29, y + 80, 320, 0, 0, 0, 0, 1, false);
		PP.ed_r = (struct rect){ x + 29, y + 100, 318, 230 };
		ed_draw(cr);
		char st[160] = "";
		if (PP.status[0]) snprintf(st, sizeof st, "%s", PP.status);
#ifdef WITH_MEMENTO
		else {
			const char *t = PP.ed->str; while (*t == ' ' || *t == '\n' || *t == '\r' || *t == '\t') t++;
			if (!*t) snprintf(st, sizeof st, PP.had_cheats ? "Empty: the cheats are removed with OK or Apply." : "This game has no cheats.");
			else { char *out = NULL; CheatInfo info = { 0, 0 }; GError *e = NULL;
				if (cheats_normalize(PP.ed->str, &out, &info, &e)) snprintf(st, sizeof st, "%u cheat%s, %u code%s", info.cheats, info.cheats == 1 ? "" : "s", info.codes, info.codes == 1 ? "" : "s");
				else snprintf(st, sizeof st, "%s", e ? e->message : "OPL could not read this list.");
				g_free(out); g_clear_error(&e); }
		}
#endif
		ui_text(cr, DKF, st, x + 29, y + 336, 318, 0, 0.3, 0.3, 0.3, 1, false);
		PP.con_r = (struct rect){ x + 29, y + 358, 318, 16 };
		ui_checkbox(cr, x + 29, y + 359, PP.cheats_on, true, inr(PP.con_r, px, py), false);
		ui_text(cr, DKF, "Turn the cheats on for this game (all of them)", x + 48, y + 358, 300, 0, 0, 0, 0, 1, false);
		pp_button(cr, &PP.cload_r, x + 29, y + 390, 104, "Load from file...", true);
		pp_button(cr, &PP.cpaste_r, x + 139, y + 390, 70, "Paste", true);
		pp_button(cr, &PP.cclear_r, x + 215, y + 390, 90, "Remove all", PP.ed->len > 0);
		return;
	}
	/* Fixes (PS1): CHEATS.TXT in the game's folder (POPStarter's switches and other lines), and its fix files */
	ui_text(cr, DKF, "POPStarter reads these from CHEATS.TXT in the game's folder. Test", x + 29, y + 66, 320, 0, 0, 0, 0, 1, false);
	ui_text(cr, DKF, "one change at a time.", x + 29, y + 80, 320, 0, 0, 0, 0, 1, false);
	static const char *fxn[4] = { "Smaller read buffer ($CACHE1)", "CD status workaround ($SUBCDSTATUS)", "Recompiler cache workaround ($CODECACHE_ADDON_0)", "Turn off the built-in fixes ($UNDO_GAME_FIXES)" };
	for (int i = 0; i < 4; i++) {
		PP.fx_r[i] = (struct rect){ x + 29, y + 100 + 20 * i, 318, 16 };
		ui_checkbox(cr, x + 29, y + 101 + 20 * i, PP.fx[i], true, inr(PP.fx_r[i], px, py), false);
		ui_text(cr, DKF, fxn[i], x + 48, y + 100 + 20 * i, 300, 0, 0, 0, 0, 1, false);
	}
	ui_text(cr, DKF, "Other lines ($ settings, raw cheat codes), one per line:", x + 29, y + 186, 318, 0, 0, 0, 0, 1, false);
	PP.ed_r = (struct rect){ x + 29, y + 204, 318, 76 };
	ed_draw(cr);
	ui_text(cr, DKF, "Fix files (TROJAN_#.BIN, PATCH_#.BIN from a fix pack):", x + 29, y + 290, 318, 0, 0, 0, 0, 1, false);
	PP.files_r = (struct rect){ x + 29, y + 308, 318, 70 };
	ui_list_box(cr, PP.files_r.x, PP.files_r.y, PP.files_r.w, PP.files_r.h);
	int n = 0;
	for (int i = 0; i < PP.nfiles + PP.nadd && n < 4; i++, n++) {
		double ry = PP.files_r.y + 2 + 16 * n;
		if (i == PP.file_sel) { cairo_set_source_rgb(cr, 51 / 255.0, 153 / 255.0, 1); cairo_rectangle(cr, PP.files_r.x + 2, ry, PP.files_r.w - 4, 16); cairo_fill(cr); }
		char t[PATH_MAX + 16]; if (i < PP.nfiles) snprintf(t, sizeof t, "%s", PP.files[i]); else { char *b = g_path_get_basename(PP.add[i - PP.nfiles]); snprintf(t, sizeof t, "%s (added with OK)", b); g_free(b); }
		bool s = i == PP.file_sel; ui_text(cr, DKF, t, PP.files_r.x + 5, ry + 1, PP.files_r.w - 10, 0, s ? 1 : 0, s ? 1 : 0, s ? 1 : 0, 1, false);
	}
	if (!PP.nfiles && !PP.nadd) ui_text(cr, DKF, "None", PP.files_r.x + 5, PP.files_r.y + 3, 200, 0, 0.5, 0.5, 0.5, 1, false);
	pp_button(cr, &PP.fadd_r, x + 29, y + 390, 80, "Add...", true);
	pp_button(cr, &PP.frm_r, x + 115, y + 390, 80, "Remove", PP.file_sel >= 0);
}
static void mm_props_draw(cairo_t *cr, double x, double y, int w, int h) {
	ui_set_face(cr); cairo_rectangle(cr, x + 6, y + 28, w - 12, h - 34); cairo_fill(cr);
	double px0 = x + 14.5, py0 = y + 55.5, pw = w - 29, ph = h - 99;
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, px0, py0, pw, ph); cairo_fill_preserve(cr);
	cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	static const char *tabn[5] = { "General", "Pictures", "Compatibility", "Cheats", "Fixes" };
	double tx = x + 16;
	for (int i = 0; i < PP.ntabs; i++) {                   /* the tab strip of the drive's Properties (measured on the VM) */
		const char *tn = tabn[PP.tabs[i]];
		int tw = ui_text_width(DKF, tn) + 16; bool act = PP.tab == i;
		PP.tab_r[i] = (struct rect){ tx, y + (act ? 34 : 37), tw, act ? 22 : 19 };
		cairo_pattern_t *tg = cairo_pattern_create_linear(0, PP.tab_r[i].y, 0, PP.tab_r[i].y + PP.tab_r[i].h);
		if (act) { cairo_pattern_add_color_stop_rgb(tg, 0, 1, 1, 1); cairo_pattern_add_color_stop_rgb(tg, 1, 1, 1, 1); }
		else { cairo_pattern_add_color_stop_rgb(tg, 0, 244 / 255.0, 244 / 255.0, 244 / 255.0); cairo_pattern_add_color_stop_rgb(tg, 1, 222 / 255.0, 222 / 255.0, 222 / 255.0); }
		cairo_set_source(cr, tg); cairo_rectangle(cr, tx + 0.5, PP.tab_r[i].y + 0.5, tw - 1, PP.tab_r[i].h + (act ? 1 : 0)); cairo_fill_preserve(cr); cairo_pattern_destroy(tg);
		cairo_set_source_rgb(cr, 137 / 255.0, 140 / 255.0, 149 / 255.0); cairo_stroke(cr);
		if (act) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, tx + 1, y + 55.5, tw - 2, 1.5); cairo_fill(cr); }
		ui_text(cr, DKF, tn, tx + 8, PP.tab_r[i].y + 3, tw - 16, 0, 0, 0, 0, 1, false);
		tx += tw + 2;
	}
	#define PSEP(yy) do { cairo_set_source_rgb(cr, 160 / 255.0, 160 / 255.0, 160 / 255.0); cairo_rectangle(cr, x + 29, y + (yy), 318, 1); cairo_fill(cr); } while (0)
	struct game *g = NULL; for (int i = 0; i < n_games; i++) if (!strcmp(games[i].id, PP.key)) g = &games[i];
	int tid = PP.tabs[PP.tab];
	if (tid == 0 && g) {
		gm_picture(cr, g->icon, x + 26, y + 64, 40);
		ui_text(cr, DKF, g->name, x + 102, y + 76, 240, 0, 0, 0, 0, 1, false);
		PSEP(118);
		char sz[32]; mm_size(g->bytes, sz, sizeof sz);
		const char *L[5] = { "Platform:", "Serial:", "Region:", "Disc:", "Size:" }, *V[5] = { g->plat, g->serial, g->region, g->disc, sz };
		for (int i = 0; i < 5; i++) { ui_text(cr, DKF, L[i], x + 29, y + 130 + 22 * i, 70, 0, 0, 0, 0, 1, false); ui_text(cr, DKF, V[i], x + 102, y + 130 + 22 * i, 240, 0, 0, 0, 0, 1, false); }
		PSEP(244);
		int have = 0; for (int i = 0; i < PP.ntypes; i++) { char n[PATH_MAX]; snprintf(n, sizeof n, "%s/%s_%s.png", MM.art, PP.serial, PP.tkey[i]); if (access(n, R_OK) == 0) have++; }
		char t[64]; snprintf(t, sizeof t, "%d of %d on the disk", have, PP.ntypes);
		ui_text(cr, DKF, "Pictures:", x + 29, y + 256, 70, 0, 0, 0, 0, 1, false); ui_text(cr, DKF, t, x + 102, y + 256, 240, 0, 0, 0, 0, 1, false);
		if (!PP.ps1) {
			bool def = !PP.compat && PP.dma == 7 && !PP.gsm_on && !PP.alt[0];
			ui_text(cr, DKF, "Settings:", x + 29, y + 278, 70, 0, 0, 0, 0, 1, false);
			ui_text(cr, DKF, def ? "OPL's defaults" : "Changed for this game (Compatibility tab)", x + 102, y + 278, 240, 0, 0, 0, 0, 1, false);
		}
	} else if (tid == 1) {
		ui_text(cr, DKF, "The pictures OPL shows for this game. Select one, then change it", x + 29, y + 66, 320, 0, 0, 0, 0, 1, false);
		ui_text(cr, DKF, "with your own or download it again.", x + 29, y + 80, 320, 0, 0, 0, 0, 1, false);
		for (int i = 0; i < PP.ntypes; i++) {
			double cx = x + 26 + (i % 3) * 108, cy = y + 102 + (i / 3) * 96;
			PP.cell_r[i] = (struct rect){ cx, cy, 104, 92 };
			if (i == PP.art_sel) ui_glass_hover(cr, cx, cy, 104, 92, 3, 1);
			else if (inr(PP.cell_r[i], px, py)) ui_glass_hover(cr, cx, cy, 104, 92, 3, 0);
			char f[PATH_MAX]; if (PP.pend_set[i] && PP.pend[i][0]) snprintf(f, sizeof f, "%s", PP.pend[i]); else snprintf(f, sizeof f, "%s/%s_%s.png", MM.art, PP.serial, PP.tkey[i]);
			cairo_surface_t *s = access(f, R_OK) == 0 ? gm_png(f) : NULL;
			if (s) { double sw = cairo_image_surface_get_width(s), sh = cairo_image_surface_get_height(s), k = fmin(92 / sw, 64 / sh); cairo_save(cr); cairo_translate(cr, cx + (104 - sw * k) / 2, cy + 4 + (64 - sh * k) / 2); cairo_scale(cr, k, k); cairo_set_source_surface(cr, s, 0, 0); cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST); cairo_paint(cr); cairo_restore(cr); }
			else ui_text(cr, DKF, PP.pend_set[i] ? "(to download)" : "(none)", cx, cy + 28, 104, 1, 0.45, 0.45, 0.45, 1, false);
			ui_text(cr, DKF, PP.tlabel[i], cx, cy + 72, 104, 1, 0, 0, 0, 1, false);
		}
		double by = y + 400;
		PP.chg_r = (struct rect){ x + 29, by, 86, 23 }; PP.dl_r = (struct rect){ x + 121, by, 86, 23 };
		ui_button_frame(cr, PP.chg_r.x, by, 86, 23, ui_button_state(true, inr(PP.chg_r, px, py), false, false)); ui_text(cr, DKF, "Change...", PP.chg_r.x, by + 4, 86, 1, 0, 0, 0, 1, false);
		ui_button_frame(cr, PP.dl_r.x, by, 86, 23, ui_button_state(true, inr(PP.dl_r, px, py), false, false)); ui_text(cr, DKF, "Download", PP.dl_r.x, by + 4, 86, 1, 0, 0, 0, 1, false);
		if (PP.pend_set[PP.art_sel]) ui_text(cr, DKF, PP.pend[PP.art_sel][0] ? "Put on the disk with OK or Apply." : "Downloaded again with OK or Apply.", x + 215, by + 5, 140, 0, 0.3, 0.3, 0.3, 1, false);
	} else if (tid == 3 || tid == 4) {
		mm_props_text_page(cr, x, y, tid);
	} else if (tid == 2) {
		ui_text(cr, DKF, "Try these one at a time when a game does not start or misbehaves.", x + 29, y + 68, 320, 0, 0, 0, 0, 1, false);
		for (int i = 0; i < 6; i++) {
			PP.chk_r[i] = (struct rect){ x + 29, y + 90 + 20 * i, 300, 16 };
			ui_checkbox(cr, x + 29, y + 91 + 20 * i, (PP.compat >> i) & 1, true, inr(PP.chk_r[i], px, py), false);
			char t[64]; snprintf(t, sizeof t, "Mode %d: %s", i + 1, pp_compat[i]); ui_text(cr, DKF, t, x + 48, y + 90 + 20 * i, 290, 0, 0, 0, 0, 1, false);
		}
		PSEP(216);
		ui_text(cr, DKF, "Disk transfer mode (DMA):", x + 29, y + 230, 150, 0, 0, 0, 0, 1, false);
		PP.dma_r = (struct rect){ x + 180, y + 226, 167, 22 };
		ui_combo_frame(cr, PP.dma_r.x, PP.dma_r.y, PP.dma_r.w, PP.dma_r.h, true, inr(PP.dma_r, px, py), PP.combo == 1);
		char dn[48]; snprintf(dn, sizeof dn, PP.dma == 7 ? "%s (default)" : "%s", pp_dma_name(PP.dma)); ui_text(cr, DKF, dn, PP.dma_r.x + 5, PP.dma_r.y + 4, 130, 0, 0, 0, 0, 1, false);
		PP.gsmon_r = (struct rect){ x + 29, y + 258, 300, 16 };
		ui_checkbox(cr, x + 29, y + 259, PP.gsm_on, true, inr(PP.gsmon_r, px, py), false);
		ui_text(cr, DKF, "Force a video mode for this game:", x + 48, y + 258, 290, 0, 0, 0, 0, 1, false);
		PP.gsm_r = (struct rect){ x + 48, y + 278, 299, 22 };
		ui_combo_frame(cr, PP.gsm_r.x, PP.gsm_r.y, PP.gsm_r.w, PP.gsm_r.h, PP.gsm_on, PP.gsm_on && inr(PP.gsm_r, px, py), PP.combo == 2);
		ui_text(cr, DKF, pp_gsm_name(PP.gsm), PP.gsm_r.x + 5, PP.gsm_r.y + 4, 260, 0, PP.gsm_on ? 0 : 0.55, PP.gsm_on ? 0 : 0.55, PP.gsm_on ? 0 : 0.55, 1, false);
		PSEP(314);
		ui_text(cr, DKF, "Alternative startup file (only for games that need one):", x + 29, y + 326, 318, 0, 0, 0, 0, 1, false);
		PP.alt_r = (struct rect){ x + 29, y + 344, 318, 22 };
		ui_list_box(cr, PP.alt_r.x, PP.alt_r.y, PP.alt_r.w, PP.alt_r.h);
		int aw = ui_text(cr, DKF, PP.alt, PP.alt_r.x + 4, PP.alt_r.y + 4, 308, 0, 0, 0, 0, 1, false);
		if (PP.alt_focus && (now_ms() / 500) % 2 == 0) { cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, PP.alt_r.x + 5 + aw, PP.alt_r.y + 4, 1, 14); cairo_fill(cr); }
		PP.reset_r = (struct rect){ x + 29, y + 386, 120, 23 };
		ui_button_frame(cr, PP.reset_r.x, PP.reset_r.y, 120, 23, ui_button_state(true, inr(PP.reset_r, px, py), false, false));
		ui_text(cr, DKF, "Reset to defaults", PP.reset_r.x, PP.reset_r.y + 4, 120, 1, 0, 0, 0, 1, false);
		if (PP.reset) ui_text(cr, DKF, "OPL's own defaults, with OK or Apply.", x + 157, y + 391, 190, 0, 0.3, 0.3, 0.3, 1, false);
		if (PP.combo) {                                         /* the open list, over the page */
			struct rect a = PP.combo == 1 ? PP.dma_r : PP.gsm_r; int n = PP.combo == 1 ? 8 : 10;
			cairo_set_source_rgb(cr, 1, 1, 1); cairo_rectangle(cr, a.x, a.y + a.h, a.w, n * 17 + 2); cairo_fill(cr);
			cairo_set_source_rgb(cr, 100 / 255.0, 100 / 255.0, 100 / 255.0); cairo_rectangle(cr, a.x + 0.5, a.y + a.h + 0.5, a.w - 1, n * 17 + 1); cairo_stroke(cr);
			for (int i = 0; i < n; i++) {
				int m = PP.combo == 1 ? pp_dma_order[i] : PP.combo_top + i; bool cur = PP.combo == 1 ? m == PP.dma : m == PP.gsm;
				PP.list_r[i] = (struct rect){ a.x + 1, a.y + a.h + 1 + i * 17, a.w - 2, 17 };
				bool hot = inr(PP.list_r[i], px, py);
				if (hot || (cur && !hot)) { cairo_set_source_rgb(cr, hot ? 51 / 255.0 : 0.9, hot ? 153 / 255.0 : 0.9, hot ? 1 : 0.9); cairo_rectangle(cr, PP.list_r[i].x, PP.list_r[i].y, PP.list_r[i].w, 17); cairo_fill(cr); }
				char t[64]; snprintf(t, sizeof t, PP.combo == 1 && m == 7 ? "%s (default)" : "%s", PP.combo == 1 ? pp_dma_name(m) : pp_gsm_name(m));
				ui_text(cr, DKF, t, a.x + 5, PP.list_r[i].y + 1, a.w - 10, 0, hot ? 1 : 0, hot ? 1 : 0, hot ? 1 : 0, 1, false);
			}
		}
	}
	if (PP.phase != 2) ui_text(cr, DKF, PP.phase == 1 ? "Reading..." : PP.phase == 5 ? "Choose a picture in the Open box." : "Saving to the disk...", x + 29, y + h - 70, 300, 0, 0.3, 0.3, 0.3, 1, false);
	#undef PSEP
}

/* ---- phase 4: the menus of a selection and of Tools, the places ---- */
static void mm_build_menu(struct pop *p) {
	struct game *g = mm_sel();
	if (!g) return;
	if (g->kind == 1 || g->kind == 2) { it(p, "&Open", A_GM_PLAY, true, false); p->items[0].bold = true; return; }
	if (g->kind == 3) { it(p, "E&xport...", A_MM_EXPORT, mm_exportable(), false); it(p, "&Delete", A_MM_DELETE, mm_game_selected(), true); return; }
	if (g->kind == 4) { it(p, "Rena&me", A_MM_RENAME, mm_renamable(), false); it(p, "&Delete", A_MM_DELETE, mm_game_selected(), true); return; }
	it(p, "&Delete", A_MM_DELETE, mm_game_selected(), false); it(p, "P&roperties", A_GM_PLAY, mm_props_ok(), true);
}
static void mm_build_tools(struct pop *p) {
	bool c = mm_connected() && !mm_busy();
	it(p, "&Games", A_MM_PLACE0, c, false); p->items[p->n - 1].radio = mm_place == 0;
	it(p, "&Memory Cards", A_MM_PLACE1, c, false); p->items[p->n - 1].radio = mm_place == 1 || mm_place == 2;
	it(p, "&Programs", A_MM_PLACE2, c, false); p->items[p->n - 1].radio = mm_place == 3;
	it(p, "&Check a Disc Image...", A_MM_REDUMP, !mm_busy(), true);
	it(p, "&Refresh", A_MM_REFRESH, true, true); it(p, "&Disconnect", A_MM_DISCONNECT, mm_connected(), false);
}
static void mm_action(int act) {
	struct game *g = mm_sel();
	switch (act) {
	case A_MM_PLACE0: if (!mm_busy()) mm_go(0); break;
	case A_MM_PLACE1: if (!mm_busy()) mm_go(1); break;
	case A_MM_PLACE2: if (!mm_busy()) mm_go(3); break;
#ifdef WITH_MEMENTO
	case A_MM_REDUMP: if (!mm_busy()) { mm_jobs_start(10); mm_jobs_go(); } break;
	case A_MM_EXPORT: if (mm_exportable()) { mm_jobs_start(9); snprintf(MJ.arg, sizeof MJ.arg, "%s", g->id); snprintf(MJ.arg2, sizeof MJ.arg2, "%s", g->name); snprintf(MJ.item, sizeof MJ.item, "%s", g->name); mm_jobs_go(); } break;
#endif
	case A_MM_RENAME:
		if (!mm_renamable()) break;
		dlg_close(); dlg.kind = D_MMREN; dlg.icon = NULL;
		snprintf(dlg.title, sizeof dlg.title, "Rename"); snprintf(dlg.key[0], sizeof dlg.key[0], "%s", g->id); snprintf(dlg.edit, sizeof dlg.edit, "%s", g->id);
		dlg_buttons(2, 0, "OK", "Cancel", NULL);
		break;
	}
}
static const char *mm_empty_text(void) {
	if (!mm_connected()) return "No PS2 disks were found.";
	return mm_place == 1 ? "There are no memory cards on this disk." : mm_place == 2 ? "This memory card has no saved games."
		: mm_place == 3 ? "There are no programs on this disk." : "There are no games on this disk.";
}
