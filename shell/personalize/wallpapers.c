/* wayhorn-personalize: Desktop Background: the wallpapers.
 * Part of shell/personalize.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- wallpapers ---------- */

struct wp { char path[700]; cairo_surface_t *thumb; char grp[48]; int ord; bool tried; };
static struct wp wps[400];
static int n_wps, selected = -1, scroll_row;
static double scroll_px;                                        /* the picture list scrolls by pixels (groups have headers) */
static bool loc_open; static int loc_hover = -1, loc_pick;      /* the Location drop-down */
static int location;                 /* 0 Windows Wallpapers, 1 Pictures, 4 Videos, 5 a folder of your own (loc_dir) */
static char loc_dir[700];
static int pos_mode;                 /* radio: 0 fill, 1 tile, 2 centre, 3 fit, 4 stretch */
static char old_cfg[20000];
static bool had_cfg;

static void cfg_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/wallpaper", home ? home : ".");
}

static int mode_index(const char *s) { return !strncmp(s, "tile", 4) ? 1 : !strncmp(s, "center", 6) ? 2 : !strncmp(s, "fit", 3) ? 3 : !strncmp(s, "stretch", 7) ? 4 : 0; }
static const char *mode_name(int m) { return m == 1 ? "tile" : m == 2 ? "center" : m == 3 ? "fit" : m == 4 ? "stretch" : "fill"; }

static bool vid_ext(const char *n);
/* The chosen pictures. One is a plain desktop background; two or more are a slide show: a tick in a picture's corner (or
 * Ctrl+click) adds it, and "Change picture every" and "Shuffle" appear. A line that ends in / is a whole folder ("Select
 * all"): the show has all of its pictures, also those put there later. */
#define SLIDES_LEN 14000                                        /* all the paths together, one to a line */
static char picks[SLIDES_LEN];
static int pick_every = 1800; static bool pick_shuffle, every_open;
static const struct { int s; const char *label; } every[] = { { 10, "10 seconds" }, { 30, "30 seconds" }, { 60, "1 minute" }, { 180, "3 minutes" }, { 300, "5 minutes" }, { 600, "10 minutes" }, { 900, "15 minutes" }, { 1200, "20 minutes" }, { 1800, "30 minutes" }, { 3600, "1 hour" }, { 10800, "3 hours" }, { 21600, "6 hours" }, { 43200, "12 hours" }, { 86400, "1 day" } };
#define N_EVERY ((int)(sizeof every / sizeof *every))
static int every_index(void) { for (int i = 0; i < N_EVERY; i++) if (every[i].s >= pick_every) return i; return N_EVERY - 1; }
static int lines_n(const char *l) { int n = 0; for (; *l; l++) n += *l == '\n'; return n; }
static bool lines_get(const char *l, int i, char *out, size_t n) {
	while (i-- > 0) { l = strchr(l, '\n'); if (!l) return false; l++; }
	size_t k = strcspn(l, "\n"); if (!k || k >= n) return false;
	memcpy(out, l, k); out[k] = 0; return true;
}
static char *lines_find(char *l, const char *p) { size_t n = strlen(p); for (; *l; ) { if (!strncmp(l, p, n) && l[n] == '\n') return l; char *e = strchr(l, '\n'); if (!e) break; l = e + 1; } return NULL; }
static bool lines_add(char *l, const char *p) { size_t k = strlen(l), n = strlen(p); if (k + n + 2 > SLIDES_LEN || lines_n(l) >= 200) return false; memcpy(l + k, p, n); l[k + n] = '\n'; l[k + n + 1] = 0; return true; }
static bool pic_ext(const char *n) { size_t l = strlen(n); return n[0] != '.' && l > 4 && (!strcasecmp(n + l - 4, ".jpg") || !strcasecmp(n + l - 4, ".png") || !strcasecmp(n + l - 5, ".jpeg")); }
static int cmp_str(const void *a, const void *b) { return strverscmp(*(char *const *)a, *(char *const *)b); }
/* the pictures of a folder by name, in order (free each) */
static int dir_pics(const char *dir, char **names, int max) {
	DIR *d = opendir(dir); if (!d) return 0;
	int n = 0; struct dirent *e;
	while ((e = readdir(d)) && n < max) if (pic_ext(e->d_name)) names[n++] = strdup(e->d_name);
	closedir(d); qsort(names, n, sizeof *names, cmp_str); return n;
}
static bool is_dir_line(const char *p) { size_t n = strlen(p); return n > 1 && p[n - 1] == '/'; }
/* a slide show: two pictures, or a folder */
static bool is_show(const char *l) { char p[1000]; return lines_n(l) > 1 || (lines_get(l, 0, p, sizeof p) && is_dir_line(p)); }
/* picture k of a slide show, folders opened */
static bool show_pic(const char *l, int k, char *out, size_t n) {
	char p[1000];
	for (int i = 0, c = lines_n(l); i < c; i++) {
		if (!lines_get(l, i, p, sizeof p)) continue;
		if (!is_dir_line(p)) { if (k-- == 0) { snprintf(out, n, "%s", p); return true; } continue; }
		char *nm[600]; int m = dir_pics(p, nm, 600); bool got = k < m; if (got) snprintf(out, n, "%s%s", p, nm[k]);
		for (int j = 0; j < m; j++) free(nm[j]);
		if (got) return true;
		k -= m;
	}
	return false;
}
/* the folder line that has this picture in it */
static char *folder_line(char *l, const char *pic) { char d[1000]; const char *s = strrchr(pic, '/'); if (!s || s - pic + 2 > (long)sizeof d) return NULL; memcpy(d, pic, s - pic + 1); d[s - pic + 1] = 0; return lines_find(l, d); }
static bool picked(const char *pic) { return lines_find(picks, pic) || folder_line(picks, pic); }
static void line_cut(char *at) { char *e = strchr(at, '\n') + 1; memmove(at, e, strlen(e) + 1); }
/* the lines of a slide show, as wayhorn-wallpaper reads them (nothing for one picture) */
static void slides_write(FILE *f, const char *l, int every_s, bool shuffle) {
	char p[1000]; int n = lines_n(l); if (!is_show(l)) return;
	for (int i = 0; i < n; i++) if (lines_get(l, i, p, sizeof p)) fprintf(f, "slide=%s\n", p);
	fprintf(f, "interval=%d\nshuffle=%d\n", every_s, shuffle);
}
/* A monitor's own picture or video: "monitor=NAME|mode|path" lines, NAME|mode|path here. The right-click menu sets them; a
 * plain click is for every monitor and forgets them. */
#define MONS_LEN 4000
static char own_mons[MONS_LEN];
static int pos_for = -1;                                        /* the monitor (its place in dh) the position is for; -1: all */
static void mons_write(FILE *f, const char *l) { char p[1000]; for (int i = 0, n = lines_n(l); i < n; i++) if (lines_get(l, i, p, sizeof p)) fprintf(f, "monitor=%s\n", p); }
static void mons_add(char *l, const char *v) { size_t k = strlen(l), n = strlen(v); if (n > 2 && k + n + 2 < MONS_LEN) { memcpy(l + k, v, n); l[k + n] = '\n'; l[k + n + 1] = 0; } }
/* the line of a monitor, in parts */
static bool mons_get(const char *l, const char *name, char *mode, char *path, size_t n) {
	char v[1000]; size_t k = strlen(name);
	for (int i = 0, c = lines_n(l); i < c; i++) if (lines_get(l, i, v, sizeof v) && !strncmp(v, name, k) && v[k] == '|') { char *q = strchr(v + k + 1, '|'); if (!q) return false; *q = 0; snprintf(mode, 12, "%s", v + k + 1); snprintf(path, n, "%s", q + 1); return true; }
	return false;
}
static void mons_set(char *l, const char *name, const char *mode, const char *path) {
	char out[MONS_LEN] = "", v[1000]; size_t k = strlen(name);
	for (int i = 0, c = lines_n(l); i < c; i++) if (lines_get(l, i, v, sizeof v) && !(!strncmp(v, name, k) && v[k] == '|')) mons_add(out, v);
	snprintf(v, sizeof v, "%s|%s|%s", name, mode, path); mons_add(out, v); memcpy(l, out, sizeof out);
}
static void write_picks(int mode) {
	char p[600], d[600], first[1000];
	if (!show_pic(picks, 0, first, sizeof first)) return;
	cfg_path(p, sizeof p); snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; mkdir(d, 0755);
	FILE *f = fopen(p, "w"); if (!f) return;
	fprintf(f, "path=%s\nmode=%s\n", first, mode_name(mode)); slides_write(f, picks, pick_every, pick_shuffle); mons_write(f, own_mons);
	fclose(f);
}
static void write_cfg(const char *path, int mode) {
	char p[600], d[600];
	cfg_path(p, sizeof p);
	snprintf(d, sizeof d, "%s", p);
	*strrchr(d, '/') = 0;
	mkdir(d, 0755);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "path=%s\nmode=%s\n", path, mode_name(mode)); mons_write(f, own_mons);
	fclose(f);
	if (vid_ext(path)) { char dp[620]; snprintf(dp, sizeof dp, "%.*s/dream", (int)(strrchr(p, '/') - p), p); unlink(dp); }              /* a freshly chosen Dream plays */
}

/* the settings file as it is, with its monitor= lines replaced: what the other monitors show stays */
static void write_mons(const char *chosen) {
	static char cur[20000]; char p[600]; cfg_path(p, sizeof p); size_t n = 0; FILE *f = fopen(p, "r"); if (f) { n = fread(cur, 1, sizeof cur - 1, f); fclose(f); } cur[n] = 0;
	if (!(f = fopen(p, "w"))) return;
	for (char *l = cur; *l; ) { size_t k = strcspn(l, "\n"); if (k && strncmp(l, "monitor=", 8)) fprintf(f, "%.*s\n", (int)k, l); l += k; if (*l) l++; }
	mons_write(f, own_mons); fclose(f);
	if (vid_ext(chosen)) { char dp[620]; snprintf(dp, sizeof dp, "%.*s/dream", (int)(strrchr(p, '/') - p), p); unlink(dp); }
}
static void read_old(void) {
	char p[600];
	cfg_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (!f) return;
	size_t n = fread(old_cfg, 1, sizeof old_cfg - 1, f);
	old_cfg[n] = 0;
	had_cfg = true;
	fclose(f);
	own_mons[0] = 0; pos_for = -1;
	picks[0] = 0; pick_every = 1800; pick_shuffle = false;           /* a slide show in force: its pictures are ticked */
	char one[1000] = "";
	for (char *l = old_cfg; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
		char v[1000]; size_t k = strcspn(l, "\r\n"); if (k >= sizeof v) continue; memcpy(v, l, k); v[k] = 0; int i;
		if (!strncmp(v, "monitor=", 8)) mons_add(own_mons, v + 8); else if (!strncmp(v, "slide=", 6)) lines_add(picks, v + 6); else if (!strncmp(v, "path=", 5)) snprintf(one, sizeof one, "%s", v + 5);
		else if (sscanf(v, "interval=%d", &i) == 1) pick_every = i; else if (sscanf(v, "shuffle=%d", &i) == 1) pick_shuffle = i != 0;
	}
	if (!picks[0] && one[0] && strcmp(one, "none") && !vid_ext(one)) lines_add(picks, one);
	char *m = strstr(old_cfg, "mode=");
	if (m) pos_mode = mode_index(m + 5);
}

static void restore_old(void) {
	char p[600];
	cfg_path(p, sizeof p);
	if (had_cfg) { FILE *f = fopen(p, "w"); if (f) { fputs(old_cfg, f); fclose(f); } }
	else unlink(p);
}

static const char *wp_thumb;                                   /* a video: its thumbnail picture (cut with ffmpeg) stands in for the file */
static cairo_surface_t *wp_load(const char *file) {
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(file, 120, 90, TRUE, NULL);
	if (!pb) return NULL;
	int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb), n = gdk_pixbuf_get_n_channels(pb), rs = gdk_pixbuf_get_rowstride(pb);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	uint32_t *dst = (uint32_t *)cairo_image_surface_get_data(s);
	int ds = cairo_image_surface_get_stride(s) / 4;
	const guchar *src = gdk_pixbuf_get_pixels(pb);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			const guchar *p = src + (size_t)y * rs + (size_t)x * n;
			dst[y * ds + x] = 0xff000000u | p[0] << 16 | p[1] << 8 | p[2];
		}
	cairo_surface_mark_dirty(s);
	g_object_unref(pb);
	return s;
}
/* The small pictures are read one by one while the window is already up (a folder of photos takes a while), those in sight first. */
static void add_wp(const char *path) {
	if (n_wps >= (int)(sizeof wps / sizeof *wps)) return;
	cairo_surface_t *s = NULL;
	if (wp_thumb && !(s = wp_load(wp_thumb))) return;
	snprintf(wps[n_wps].path, sizeof wps[n_wps].path, "%s", path);
	wps[n_wps].grp[0] = 0; wps[n_wps].ord = n_wps;
	if (!wp_thumb) { FILE *xf = fopen(path, "rb"); if (xf) { static char buf[90000]; size_t nn = fread(buf, 1, sizeof buf - 1, xf); buf[nn] = 0; fclose(xf);        /* the picture's own category: XMP dc:subject */
	  char *sj = memmem(buf, nn, "<dc:subject>", 12); if (sj) { char *li = memmem(sj, nn - (sj - buf), "<rdf:li>", 8); if (li) { li += 8; char *e = memmem(li, nn - (li - buf), "</rdf:li>", 9); if (e && e - li < 47) { memcpy(wps[n_wps].grp, li, e - li); wps[n_wps].grp[e - li] = 0; } } } } }
	wps[n_wps].tried = s != NULL; wps[n_wps++].thumb = s;
}

static int strcoll_names(const void *a, const void *b) { return strverscmp(*(char *const *)a, *(char *const *)b); }
static bool vid_ext(const char *n) {
	static const char *ext[] = { ".mp4", ".m4v", ".mkv", ".webm", ".mov", ".avi", ".wmv", ".mpg", ".mpeg", ".ogv" };
	size_t l = strlen(n);
	for (unsigned i = 0; i < sizeof ext / sizeof *ext; i++) { size_t e = strlen(ext[i]); if (l > e && !strcasecmp(n + l - e, ext[i])) return true; }
	return false;
}
/* a frame of a video, cut once and cached (false: ffmpeg could not) */
static bool video_thumb(const char *p, char *tp, size_t n) {
	const char *home = getenv("HOME"); char cd[700]; snprintf(cd, sizeof cd, "%s/.cache/wayhorn/dream", home ? home : "."); g_mkdir_with_parents(cd, 0755);
	struct stat st; if (stat(p, &st) != 0) return false;
	snprintf(tp, n, "%s/%08x-%lx.png", cd, g_str_hash(p), (long)st.st_mtime);
	for (int k = 0; k < 2 && access(tp, R_OK) != 0; k++) {          /* from the start for a clip shorter than 2 s */
		char *argv[] = { "ffmpeg", "-v", "quiet", "-y", "-ss", k ? "0" : "2", "-i", (char *)p, "-frames:v", "1", "-vf", "scale=240:-1", tp, NULL };
		g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL);
	}
	return access(tp, R_OK) == 0;
}
/* Dreamhorn: the videos of a folder are "Dreams"; their thumbnails are a frame cut once and cached */
static void scan_videos(const char *dir) {
	DIR *d = opendir(dir);
	if (!d) return;
	char *names[400]; int n = 0; struct dirent *e;
	while ((e = readdir(d)) && n < 400) if (e->d_name[0] != '.' && vid_ext(e->d_name)) names[n++] = strdup(e->d_name);
	closedir(d);
	qsort(names, n, sizeof *names, (int (*)(const void *, const void *))strcoll_names);
	for (int i = 0; i < n; i++) {
		char p[900], tp[900]; snprintf(p, sizeof p, "%s/%s", dir, names[i]);
		if (video_thumb(p, tp, sizeof tp)) { wp_thumb = tp; add_wp(p); wp_thumb = NULL; }
		free(names[i]);
	}
}

static void scan_dir(const char *dir) {
	char *names[600]; int n = dir_pics(dir, names, 600);
	for (int i = 0; i < n; i++) { char p[900]; snprintf(p, sizeof p, "%s/%s", dir, names[i]); add_wp(p); free(names[i]); }
}

/* The folders of your own: one to a line in ~/.config/wayhorn/wallpaper-folders. They come after Vista's in the Location list. */
#define MAXFOLD 8
static char folds[MAXFOLD][700]; static int n_folds;
static void folds_path(char *p, size_t n) { const char *h = getenv("HOME"); snprintf(p, n, "%s/.config/wayhorn/wallpaper-folders", h ? h : "."); }
static void folds_read(void) {
	char p[700]; folds_path(p, sizeof p); n_folds = 0; FILE *f = fopen(p, "r"); if (!f) return;
	while (n_folds < MAXFOLD && fgets(folds[n_folds], sizeof folds[0], f)) { folds[n_folds][strcspn(folds[n_folds], "\r\n")] = 0; if (folds[n_folds][0] == '/') n_folds++; }
	fclose(f);
}
static void folds_write(void) {
	char p[700], d[700]; folds_path(p, sizeof p); snprintf(d, sizeof d, "%s", p); *strrchr(d, '/') = 0; g_mkdir_with_parents(d, 0755);
	FILE *f = fopen(p, "w"); if (!f) return;
	for (int i = 0; i < n_folds; i++) fprintf(f, "%s\n", folds[i]);
	fclose(f);
}
static int fold_find(const char *d) { for (int i = 0; i < n_folds; i++) if (!strcmp(folds[i], d)) return i; return -1; }
static const char *base_name(const char *p) { const char *s = strrchr(p, '/'); return s && s[1] ? s + 1 : p; }
/* the wallpapers of Longhorn's builds, out of your own discs (tools/longhorn-wallpapers.py) */
static void lh_papers(char *d, size_t n) { const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME"); if (x && *x) snprintf(d, n, "%s/wayhorn/longhorn/wallpapers", x); else snprintf(d, n, "%s/.local/share/wayhorn/longhorn/wallpapers", h ? h : "."); }
/* the folders a Location shows, for "Select all" */
static int loc_dirs(char out[3][700]) {
	const char *home = getenv("HOME"); if (!home) home = ".";
	if (location == 0) { snprintf(out[0], 700, "%s/wallpapers", ui_assets_dir()); snprintf(out[1], 700, "%s/frutiger", ui_assets_dir()); lh_papers(out[2], 700); return access(out[2], R_OK) == 0 ? 3 : 2; }
	if (location == 1) { snprintf(out[0], 700, "%s/Pictures/Wallpapers", home); snprintf(out[1], 700, "%s/Pictures", home); return 2; }
	if (location == 5) { snprintf(out[0], 700, "%s", loc_dir); return 1; }
	return 0;
}

struct prow { int hdr; int first, n; double y, h; };           /* a group header or a row of up to four pictures */
static struct prow prows[400]; static int n_prows; static double list_h;
#define CELL_PW 136
#define PCOLS 4
static int cmp_wp(const void *a, const void *b) { const struct wp *x = a, *y = b; int c = strcmp(x->grp, y->grp); return c ? c : x->ord - y->ord; }
static void build_rows(void) {
	n_prows = 0; double y = 0;
	for (int i = 0; i < n_wps && n_prows < 390;) {
		int j = i; while (j < n_wps && !strcmp(wps[j].grp, wps[i].grp)) j++;
		if (wps[i].grp[0]) { prows[n_prows++] = (struct prow){ 1, i, j - i, y, 46 }; y += 46; }
		for (int k = i; k < j && n_prows < 395; k += PCOLS) { int cnt = j - k < PCOLS ? j - k : PCOLS; prows[n_prows++] = (struct prow){ 0, k, cnt, y, 109 }; y += 109; }
		y += 8; i = j;
	}
	list_h = y;
}
static bool wp_loading(void) { for (int i = 0; i < n_wps; i++) if (!wps[i].tried) return true; return false; }
static bool wp_load_next(int gridh) {                             /* true: one in sight came, draw */
	int at = -1; bool seen = false;
	for (int r = 0; r < n_prows && at < 0; r++) if (!prows[r].hdr && prows[r].y + prows[r].h > scroll_px && prows[r].y < scroll_px + gridh)
		for (int i = prows[r].first; i < prows[r].first + prows[r].n; i++) if (!wps[i].tried) { at = i; seen = true; break; }
	for (int i = 0; i < n_wps && at < 0; i++) if (!wps[i].tried) at = i;
	if (at < 0) return false;
	wps[at].tried = true; wps[at].thumb = wp_load(wps[at].path); return seen;
}
static void load_location(void) {
	for (int i = 0; i < n_wps; i++) if (wps[i].thumb) cairo_surface_destroy(wps[i].thumb);
	n_wps = 0; selected = -1; scroll_row = 0;
	char d[700];
	if (location == 0) { snprintf(d, sizeof d, "%s/wallpapers", ui_assets_dir()); scan_dir(d);
		int own = n_wps; snprintf(d, sizeof d, "%s/frutiger", ui_assets_dir()); scan_dir(d);   /* Wayhorn's own */
		for (; own < n_wps; own++) snprintf(wps[own].grp, sizeof wps[own].grp, "Frutiger Aero");
		lh_papers(d, sizeof d); scan_dir(d); for (; own < n_wps; own++) snprintf(wps[own].grp, sizeof wps[own].grp, "Longhorn"); }
	else if (location == 1) {
		const char *home = getenv("HOME");
		snprintf(d, sizeof d, "%s/Pictures/Wallpapers", home ? home : ".");
		scan_dir(d);
		snprintf(d, sizeof d, "%s/Pictures", home ? home : ".");
		scan_dir(d);
	} else if (location == 5) scan_dir(loc_dir);
	else if (location == 4) {                                       /* Videos: the Dreams (Dreamhorn) */
		const char *home = getenv("HOME");
		snprintf(d, sizeof d, "%s/Videos/Dreams", home ? home : "."); scan_videos(d);
		snprintf(d, sizeof d, "%s/Videos", home ? home : "."); scan_videos(d);
	}
	qsort(wps, n_wps, sizeof wps[0], cmp_wp); scroll_px = 0; build_rows();
	char p[600], line[800];
	cfg_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (f) {
		while (fgets(line, sizeof line, f))
			if (!strncmp(line, "path=", 5)) {
				line[strcspn(line, "\r\n")] = 0;
				for (int i = 0; i < n_wps; i++) if (!strcmp(wps[i].path, line + 5)) selected = i;
			}
		fclose(f);
	}
}

