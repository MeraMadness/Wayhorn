/* wayhorn-personalize: Desktop Background: the wallpapers.
 * Part of shell/personalize.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- wallpapers ---------- */

struct wp { char path[700]; cairo_surface_t *thumb; char grp[48]; int ord; };
static struct wp wps[400];
static int n_wps, selected = -1, scroll_row;
static double scroll_px;                                        /* the picture list scrolls by pixels (groups have headers) */
static bool loc_open; static int loc_hover = -1, loc_pick;      /* the Location drop-down */
static int location;                 /* 0 Windows Wallpapers, 1 Pictures */
static int pos_mode;                 /* radio: 0 fill, 1 tile, 2 centre, 3 fit, 4 stretch */
static char old_cfg[1500];
static bool had_cfg;

static void cfg_path(char *out, size_t n) {
	const char *home = getenv("HOME");
	snprintf(out, n, "%s/.config/wayhorn/wallpaper", home ? home : ".");
}

static const char *mode_name(int m) { return m == 1 ? "tile" : m == 2 ? "center" : m == 3 ? "fit" : m == 4 ? "stretch" : "fill"; }

static bool vid_ext(const char *n);
static void write_cfg(const char *path, int mode) {
	char p[600], d[600];
	cfg_path(p, sizeof p);
	snprintf(d, sizeof d, "%s", p);
	*strrchr(d, '/') = 0;
	mkdir(d, 0755);
	FILE *f = fopen(p, "w");
	if (!f) return;
	fprintf(f, "path=%s\nmode=%s\n", path, mode_name(mode));
	fclose(f);
	if (vid_ext(path)) { char dp[620]; snprintf(dp, sizeof dp, "%.*s/dream", (int)(strrchr(p, '/') - p), p); unlink(dp); }              /* a freshly chosen Dream plays */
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
	char *m = strstr(old_cfg, "mode=");
	if (m) pos_mode = !strncmp(m + 5, "tile", 4) ? 1 : !strncmp(m + 5, "center", 6) ? 2 : !strncmp(m + 5, "fit", 3) ? 3 : !strncmp(m + 5, "stretch", 7) ? 4 : 0;
}

static void restore_old(void) {
	char p[600];
	cfg_path(p, sizeof p);
	if (had_cfg) { FILE *f = fopen(p, "w"); if (f) { fputs(old_cfg, f); fclose(f); } }
	else unlink(p);
}

static const char *wp_thumb;                                   /* a video: its thumbnail picture (cut with ffmpeg) stands in for the file */
static void add_wp(const char *path) {
	if (n_wps >= (int)(sizeof wps / sizeof *wps)) return;
	GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(wp_thumb ? wp_thumb : path, 120, 90, TRUE, NULL);
	if (!pb) return;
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
	snprintf(wps[n_wps].path, sizeof wps[n_wps].path, "%s", path);
	wps[n_wps].grp[0] = 0; wps[n_wps].ord = n_wps;
	if (!wp_thumb) { FILE *xf = fopen(path, "rb"); if (xf) { static char buf[90000]; size_t nn = fread(buf, 1, sizeof buf - 1, xf); buf[nn] = 0; fclose(xf);        /* the picture's own category: XMP dc:subject */
	  char *sj = memmem(buf, nn, "<dc:subject>", 12); if (sj) { char *li = memmem(sj, nn - (sj - buf), "<rdf:li>", 8); if (li) { li += 8; char *e = memmem(li, nn - (li - buf), "</rdf:li>", 9); if (e && e - li < 47) { memcpy(wps[n_wps].grp, li, e - li); wps[n_wps].grp[e - li] = 0; } } } } }
	wps[n_wps++].thumb = s;
}

static int strcoll_names(const void *a, const void *b) { return strverscmp(*(char *const *)a, *(char *const *)b); }
static bool vid_ext(const char *n) {
	static const char *ext[] = { ".mp4", ".m4v", ".mkv", ".webm", ".mov", ".avi", ".wmv", ".mpg", ".mpeg", ".ogv" };
	size_t l = strlen(n);
	for (unsigned i = 0; i < sizeof ext / sizeof *ext; i++) { size_t e = strlen(ext[i]); if (l > e && !strcasecmp(n + l - e, ext[i])) return true; }
	return false;
}
/* Dreamhorn: the videos of a folder are "Dreams"; their thumbnails are a frame cut once and cached */
static void scan_videos(const char *dir) {
	DIR *d = opendir(dir);
	if (!d) return;
	char *names[400]; int n = 0; struct dirent *e;
	while ((e = readdir(d)) && n < 400) if (e->d_name[0] != '.' && vid_ext(e->d_name)) names[n++] = strdup(e->d_name);
	closedir(d);
	qsort(names, n, sizeof *names, (int (*)(const void *, const void *))strcoll_names);
	const char *home = getenv("HOME"); char cd[700]; snprintf(cd, sizeof cd, "%s/.cache/wayhorn/dream", home ? home : "."); g_mkdir_with_parents(cd, 0755);
	for (int i = 0; i < n; i++) {
		char p[900], tp[900]; snprintf(p, sizeof p, "%s/%s", dir, names[i]);
		struct stat st; if (stat(p, &st) != 0) { free(names[i]); continue; }
		snprintf(tp, sizeof tp, "%s/%08x-%lx.png", cd, g_str_hash(p), (long)st.st_mtime);
		if (access(tp, R_OK) != 0) {
			char *argv[] = { "ffmpeg", "-v", "quiet", "-y", "-ss", "2", "-i", p, "-frames:v", "1", "-vf", "scale=240:-1", tp, NULL };
			g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL);
			if (access(tp, R_OK) != 0) { char *a2[] = { "ffmpeg", "-v", "quiet", "-y", "-i", p, "-frames:v", "1", "-vf", "scale=240:-1", tp, NULL };   /* a clip shorter than 2 s */
				g_spawn_sync(NULL, a2, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL); }
		}
		if (access(tp, R_OK) == 0) { wp_thumb = tp; add_wp(p); wp_thumb = NULL; }
		free(names[i]);
	}
}

static int cmp_str(const void *a, const void *b) {
	const char *x = *(char *const *)a, *y = *(char *const *)b;
	return strverscmp(x, y);
}

static void scan_dir(const char *dir) {
	DIR *d = opendir(dir);
	if (!d) return;
	char *names[200];
	int n = 0;
	struct dirent *e;
	while ((e = readdir(d)) && n < 200) {
		size_t l = strlen(e->d_name);
		if (l > 4 && (!strcasecmp(e->d_name + l - 4, ".jpg") || !strcasecmp(e->d_name + l - 4, ".png") || !strcasecmp(e->d_name + l - 5, ".jpeg")))
			names[n++] = strdup(e->d_name);
	}
	closedir(d);
	qsort(names, n, sizeof *names, cmp_str);
	for (int i = 0; i < n; i++) {
		char p[900];
		snprintf(p, sizeof p, "%s/%s", dir, names[i]);
		add_wp(p);
		free(names[i]);
	}
}

struct prow { int hdr; int first, n; double y, h; };           /* a group header or a row of up to four pictures */
static struct prow prows[260]; static int n_prows; static double list_h;
#define CELL_PW 136
#define PCOLS 4
static int cmp_wp(const void *a, const void *b) { const struct wp *x = a, *y = b; int c = strcmp(x->grp, y->grp); return c ? c : x->ord - y->ord; }
static void build_rows(void) {
	n_prows = 0; double y = 0;
	for (int i = 0; i < n_wps && n_prows < 250;) {
		int j = i; while (j < n_wps && !strcmp(wps[j].grp, wps[i].grp)) j++;
		if (wps[i].grp[0]) { prows[n_prows++] = (struct prow){ 1, i, j - i, y, 46 }; y += 46; }
		for (int k = i; k < j && n_prows < 255; k += PCOLS) { int cnt = j - k < PCOLS ? j - k : PCOLS; prows[n_prows++] = (struct prow){ 0, k, cnt, y, 109 }; y += 109; }
		y += 8; i = j;
	}
	list_h = y;
}
static void load_location(void) {
	for (int i = 0; i < n_wps; i++) if (wps[i].thumb) cairo_surface_destroy(wps[i].thumb);
	n_wps = 0; selected = -1; scroll_row = 0;
	char d[700];
	if (location == 0) { snprintf(d, sizeof d, "%s/wallpapers", ui_assets_dir()); scan_dir(d); }
	else if (location == 1) {
		const char *home = getenv("HOME");
		snprintf(d, sizeof d, "%s/Pictures/Wallpapers", home ? home : ".");
		scan_dir(d);
		snprintf(d, sizeof d, "%s/Pictures", home ? home : ".");
		scan_dir(d);
	} else if (location == 4) {                                       /* Videos: the Dreams (Dreamhorn) */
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

