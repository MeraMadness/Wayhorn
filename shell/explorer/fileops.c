/* wayhorn-explorer: the buffer, selection, clipboard and undo, the copy / move / delete worker, dialogs, the Recycle Bin, dropping onto the window.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- buffer ---------- */

struct buf { void *data; size_t size; };
static void buffer_release(void *data, struct wl_buffer *b) {
	struct buf *buf = data;
	wl_buffer_destroy(b); munmap(buf->data, buf->size); free(buf);
}
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void chooser_sync_name(void);
/* Drawing is coalesced: handlers only mark the window dirty, and the main loop paints at most once per compositor frame.
 * (A mouse sends hundreds of motion events a second; painting a full window for each made the whole window lag.) */
static bool dirty, frame_wait;
static void frame_done(void *d, struct wl_callback *cb, uint32_t t) { (void)d; (void)t; wl_callback_destroy(cb); frame_wait = false; }
static const struct wl_callback_listener frame_listener = { .done = frame_done };
static void paint(void);
static void redraw(void) { dirty = true; }
static void paint(void) {
	if (chooser) chooser_sync_name();
	if (confirm_mode) { dlgw_sync(); return; }
	if (!G.configured) return;
	dlgw_sync();
	frame_wait = true;
	struct wl_callback *fcb = wl_surface_frame(G.surface);
	wl_callback_add_listener(fcb, &frame_listener, NULL);
	int w = G.w, h = G.h, stride = w * 4;
	size_t size = (size_t)stride * h;
	struct winbuf *kept = winbuf_get(G.shm, "wayhorn-explorer", w, h);
	void *data; struct wl_buffer *wb;
	if (kept) { data = kept->data; wb = kept->wb; }
	else {                                                              /* all three still held by the compositor: a one-off */
		int fd = memfd_create("wayhorn-explorer", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, size) < 0) return;
		data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		struct wl_shm_pool *pool = wl_shm_create_pool(G.shm, fd, size);
		wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
		wl_shm_pool_destroy(pool);
		close(fd);
		struct buf *buf = calloc(1, sizeof *buf);
		buf->data = data; buf->size = size;
		wl_buffer_add_listener(wb, &buffer_listener, buf);
	}
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, w, h, stride);
	cairo_t *cr = cairo_create(cs);
	top_drawn = false;
	draw(cr);
	cairo_destroy(cr); cairo_surface_flush(cs); cairo_surface_destroy(cs);
	ui_glass_top(G.display, G.surface, top_drawn ? TOP_H : 0);   /* wayhorn-glass-v1: the compositor's line runs under it */
	wl_surface_attach(G.surface, wb, 0, 0);
	wl_surface_damage_buffer(G.surface, 0, 0, w, h);
	wl_surface_commit(G.surface);
}

static bool raw_ctrl, raw_shift, raw_alt;
static struct xkb_context *xkb_ctx;
static struct xkb_keymap *xkb_map;
static struct xkb_state *xkb_st;
static double lp_px, lp_py;                                         /* the pointer on a popup surface */

/* ---------- input (state shared with the operations below) ---------- */


static void select_only(int v) {
	for (int i = 0; i < n_ents; i++) ents[i].sel = false;
	if (v >= 0 && v < n_vis) { ents[vis[v]].sel = true; anchor = v; }
}
static void ensure_visible(int v) {
	if (v < 0 || v >= n_vis || !lay) return;
	struct rect L = list_rect(), r = lay[v].r;
	if (view_mode == V_LIST) {
		if (r.x < scroll_x) scroll_x = r.x - PADX; else if (r.x + r.w > scroll_x + L.w) scroll_x = r.x + r.w - L.w + PADX;
		scroll_x = fmin(fmax(0, content_w - L.w), fmax(0, scroll_x));
	} else {
		if (r.y < scroll_y) scroll_y = r.y - 4; else if (r.y + r.h > scroll_y + L.h) scroll_y = r.y + r.h - L.h + 4;
		scroll_y = fmin(fmax(0, content_h_v - L.h), fmax(0, scroll_y));
	}
}
static void set_view(int m) {
	view_mode = m; scroll_x = scroll_y = 0;
	layout_compute();
	int c = -1; for (int v = 0; v < n_vis; v++) if (ents[vis[v]].sel) { c = v; break; }
	if (c >= 0) ensure_visible(c);
}
static void zoom(int dir) {                                      /* Ctrl + wheel: the icons get bigger or smaller */
	static const int seq[6] = { V_DETAILS, V_LIST, V_SMALL, V_MEDIUM, V_LARGE, V_XL };
	int i = 0; for (int k = 0; k < 6; k++) if (seq[k] == view_mode) i = k;
	i += dir; if (i < 0) i = 0; if (i > 5) i = 5;
	set_view(seq[i]);
}
static int nav_dir(xkb_keysym_t sym, int cur) {                 /* an arrow key: the neighbour in that direction, by position */
	if (cur < 0) return 0;
	if (view_mode == V_DETAILS) return sym == XKB_KEY_Down ? cur + 1 : sym == XKB_KEY_Up ? cur - 1 : cur;
	struct rect c = lay[cur].r;
	double cx = c.x + c.w / 2, cy = c.y + c.h / 2, bs = 1e18;
	int best = -1;
	for (int v = 0; v < n_vis; v++) {
		if (v == cur) continue;
		struct rect r = lay[v].r; double dx = r.x + r.w / 2 - cx, dy = r.y + r.h / 2 - cy, sc = -1;
		if (sym == XKB_KEY_Down && dy > c.h * 0.5) sc = dy * 1000 + fabs(dx);
		else if (sym == XKB_KEY_Up && dy < -c.h * 0.5) sc = -dy * 1000 + fabs(dx);
		else if (sym == XKB_KEY_Right && dx > c.w * 0.5 && fabs(dy) < c.h * 0.5) sc = dx * 1000 + fabs(dy);
		else if (sym == XKB_KEY_Left && dx < -c.w * 0.5 && fabs(dy) < c.h * 0.5) sc = -dx * 1000 + fabs(dy);
		if (sc >= 0 && sc < bs) { bs = sc; best = v; }
	}
	if (best >= 0) return best;
	return sym == XKB_KEY_Right ? cur + 1 : sym == XKB_KEY_Left ? cur - 1 : cur;
}
static int cur_row(void) { for (int v = 0; v < n_vis; v++) if (ents[vis[v]].sel && (anchor < 0 || v == anchor)) return v; return anchor; }
static void move_sel(int v, bool extend) {
	if (!n_vis) return;
	if (v < 0) v = 0;
	if (v >= n_vis) v = n_vis - 1;
	if (extend && anchor >= 0) {                                         /* shift: select from the anchor to here */
		int a = anchor < v ? anchor : v, b = anchor < v ? v : anchor;
		for (int i = 0; i < n_ents; i++) ents[i].sel = false;
		for (int i = a; i <= b; i++) ents[vis[i]].sel = true;
	} else select_only(v);
	ensure_visible(v);
}

/* ====================================================================================================================
 * Step 2: file operations, dialogs and menus
 * ================================================================================================================== */

/* ---------- the clipboard and undo ---------- */

static GPtrArray *clip;                              /* paths that Copy or Cut put there */
static bool clip_cut;

/* ---- the system clipboard: what we copy is offered as text/uri-list and x-special/gnome-copied-files, and what other programs copied can be pasted ---- */
static struct wl_data_device_manager *ddm; static struct wl_data_device *ddev;
static struct wl_data_source *clip_src;
struct payload { char *uris, *gnome, *text; };
static struct payload clip_pay, dnd_pay;
static struct wl_data_source *dnd_src; static struct wl_surface *dnd_icon;
static GPtrArray *dnd_paths;                           /* what this window is dragging */
static struct wl_data_offer *sel_offer; static char sel_mime[24][80]; static int sel_nm;
static struct wl_data_offer *pending_offer; static char pend_mime[24][80]; static int pend_nm;
static uint32_t last_serial_for_clip;
static void clip_set_selection(void);
enum { U_RENAME, U_MOVE, U_COPY, U_NEWDIR, U_TRASH };
struct undo { int kind, group; char *a, *b; };       /* RENAME/MOVE: a = where it is now, b = where it was; COPY/NEWDIR: a = the new item; TRASH: a = the original path */
#define UMAX 64
static struct undo undos[UMAX]; static int n_undo, undo_group;
static const char *undo_label[] = { "Undo Rename", "Undo Move", "Undo Copy", "Undo New Folder", "Undo Delete" };

static void undo_push(int kind, const char *a, const char *b) {
	if (n_undo == UMAX) { free(undos[0].a); free(undos[0].b); memmove(&undos[0], &undos[1], (UMAX - 1) * sizeof *undos); n_undo--; }
	undos[n_undo++] = (struct undo){ kind, undo_group, g_strdup(a), b ? g_strdup(b) : NULL };
}

/* ---------- the worker that copies, moves and deletes ---------- */

enum { J_COPY, J_MOVE, J_TRASH, J_DELETE };
struct job {
	int kind;
	GPtrArray *src; char *dest_dir;
	goffset total, done; int items_total, items_done;        /* progress, read by the window */
	bool counted;                                           /* the sizes are all added up */
	char cur[256];
	volatile bool finished, cancelled;
	GCancellable *cancel;
	pthread_mutex_t m; pthread_cond_t c;
	int conflict;                                           /* 0 none, 1 waiting for an answer, 2 answered */
	int answer;                                             /* 0 replace, 1 skip, 2 keep both */
	char conflict_name[256], conflict_dir[256], conflict_src[1024], conflict_new[256];
	int all_set, all_ans;                                   /* "Do this for all current items" was ticked: the answer for every later conflict */
	goffset csize[2]; time_t cmtime[2];                     /* [0] the file being copied, [1] the one already there */
	GPtrArray *made;                                        /* what a copy / move created (for Undo) and the originals of moves */
	GPtrArray *olds;
	char err[256];
	pthread_t th;
	long started;
};
static struct job *job;
static int wake_fd = -1;

static void wake(void) { uint64_t one = 1; if (wake_fd >= 0 && write(wake_fd, &one, sizeof one) < 0) { } }

static goffset count_bytes(GFile *f, int *items) {
	GFileInfo *i = g_file_query_info(f, "standard::type,standard::size", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
	if (!i) return 0;
	goffset total = g_file_info_get_size(i);
	(*items)++;
	if (g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY) {
		GFileEnumerator *en = g_file_enumerate_children(f, "standard::name", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
		GFileInfo *ci;
		while (en && (ci = g_file_enumerator_next_file(en, NULL, NULL))) {
			GFile *c = g_file_get_child(f, g_file_info_get_name(ci));
			total += count_bytes(c, items);
			g_object_unref(c); g_object_unref(ci);
		}
		if (en) g_object_unref(en);
	}
	g_object_unref(i);
	return total;
}

/* the same for a job: the box shows the count as it grows */
static void count_job(struct job *j, GFile *f) {
	if (j->cancelled) return;
	GFileInfo *i = g_file_query_info(f, "standard::type,standard::size", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
	if (!i) return;
	bool dir = g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY;
	if (!dir) __atomic_add_fetch(&j->total, g_file_info_get_size(i), __ATOMIC_RELAXED);
	__atomic_add_fetch(&j->items_total, 1, __ATOMIC_RELAXED);
	if (dir) {
		GFileEnumerator *en = g_file_enumerate_children(f, "standard::name", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
		GFileInfo *ci;
		while (en && (ci = g_file_enumerator_next_file(en, NULL, NULL))) { GFile *c = g_file_get_child(f, g_file_info_get_name(ci)); count_job(j, c); g_object_unref(c); g_object_unref(ci); }
		if (en) g_object_unref(en);
	}
	g_object_unref(i);
}
/* what a skipped file or folder would have added */
static void job_skip(struct job *j, GFile *f) {
	struct job t; memset(&t, 0, sizeof t); count_job(&t, f);
	__atomic_add_fetch(&j->done, t.total, __ATOMIC_RELAXED); __atomic_add_fetch(&j->items_done, t.items_total, __ATOMIC_RELAXED);
}

static char *unique_name(const char *dir, const char *name, const char *suffix) {   /* "Name - Copy.ext", "Name - Copy (2).ext" */
	const char *dot = strrchr(name, '.');
	if (dot == name) dot = NULL;
	char base[256]; snprintf(base, sizeof base, "%.*s", dot ? (int)(dot - name) : (int)strlen(name), name);
	for (int n = 1; n < 1000; n++) {
		char cand[600];
		if (n == 1) snprintf(cand, sizeof cand, "%s%s%s", base, suffix, dot ? dot : "");
		else snprintf(cand, sizeof cand, "%s%s (%d)%s", base, suffix, n, dot ? dot : "");
		char *p = g_build_filename(dir, cand, NULL);
		if (!g_file_test(p, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK)) return p;
		g_free(p);
	}
	return g_build_filename(dir, name, NULL);
}

struct progress_ctx { struct job *j; goffset last; };
static void on_progress(goffset cur, goffset total, gpointer d) {
	(void)total;
	struct progress_ctx *pc = d;
	__atomic_add_fetch(&pc->j->done, cur - pc->last, __ATOMIC_RELAXED);
	pc->last = cur;
	wake();
}

/* a developer knob to watch the progress box */
static void job_slow(void) { static int slow = -1; if (slow < 0) { const char *e = getenv("WAYHORN_EXPLORER_SLOW_MS"); slow = e ? atoi(e) : 0; } if (slow > 0) usleep(slow * 1000); }
static void delete_tree(struct job *j, GFile *f) {                /* j: count what goes (NULL: nobody watches) */
	if (j && j->cancelled) return;
	GFileInfo *i = g_file_query_info(f, "standard::type", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
	if (i && g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY) {
		GFileEnumerator *en = g_file_enumerate_children(f, "standard::name", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
		GFileInfo *ci;
		while (en && (ci = g_file_enumerator_next_file(en, NULL, NULL))) {
			GFile *c = g_file_get_child(f, g_file_info_get_name(ci));
			delete_tree(j, c);
			g_object_unref(c); g_object_unref(ci);
		}
		if (en) g_object_unref(en);
	}
	if (i) g_object_unref(i);
	if (j && j->cancelled) return;
	g_file_delete(f, NULL, NULL);
	if (j) job_slow();
	if (j) __atomic_add_fetch(&j->items_done, 1, __ATOMIC_RELAXED);
}

/* "a (2).ini": what Vista calls the copy kept next to the one already there */
static char *numbered_name(const char *dir, const char *name) {
	const char *dot = strrchr(name, '.');
	if (dot == name) dot = NULL;
	char base[256]; snprintf(base, sizeof base, "%.*s", dot ? (int)(dot - name) : (int)strlen(name), name);
	for (int n = 2; n < 1000; n++) {
		char cand[600]; snprintf(cand, sizeof cand, "%s (%d)%s", base, n, dot ? dot : "");
		char *p = g_build_filename(dir, cand, NULL);
		bool used = g_file_test(p, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK);
		g_free(p);
		if (!used) return g_strdup(cand);
	}
	return g_strdup(name);
}

/* 0 replace, 1 skip, 2 keep both: asks the window and waits for the answer */
static int ask_conflict(struct job *j, const char *name, const char *dir, const char *srcpath) {
	if (j->all_set) return j->all_ans;
	char *dp0 = g_build_filename(dir, name, NULL); struct stat s0, s1; memset(&s0, 0, sizeof s0); memset(&s1, 0, sizeof s1);
	if (stat(srcpath, &s0) != 0) memset(&s0, 0, sizeof s0);
	if (stat(dp0, &s1) != 0) memset(&s1, 0, sizeof s1);
	g_free(dp0);
	char *nn = numbered_name(dir, name);
	pthread_mutex_lock(&j->m);
	snprintf(j->conflict_src, sizeof j->conflict_src, "%s", srcpath);
	snprintf(j->conflict_new, sizeof j->conflict_new, "%s", nn); g_free(nn);
	j->csize[0] = s0.st_size; j->cmtime[0] = s0.st_mtime; j->csize[1] = s1.st_size; j->cmtime[1] = s1.st_mtime;
	snprintf(j->conflict_name, sizeof j->conflict_name, "%s", name);
	snprintf(j->conflict_dir, sizeof j->conflict_dir, "%s", dir);
	j->conflict = 1;
	wake();
	while (j->conflict == 1 && !j->cancelled) pthread_cond_wait(&j->c, &j->m);
	int a = j->conflict == 2 ? j->answer : 1;
	j->conflict = 0;
	pthread_mutex_unlock(&j->m);
	return a;
}

static bool copy_tree(struct job *j, GFile *src, const char *dst_path, bool move) {
	if (j->cancelled) return false;
	GFileInfo *i = g_file_query_info(src, "standard::type,standard::name,standard::size", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
	if (!i) return false;
	bool is_dir = g_file_info_get_file_type(i) == G_FILE_TYPE_DIRECTORY;
	char *name = g_file_get_basename(src);
	pthread_mutex_lock(&j->m); snprintf(j->cur, sizeof j->cur, "%s", name); pthread_mutex_unlock(&j->m);
	GFile *dst = g_file_new_for_path(dst_path);
	bool ok = true;
	if (is_dir) {
		if (!g_file_query_exists(dst, NULL)) g_file_make_directory_with_parents(dst, NULL, NULL);
		GFileEnumerator *en = g_file_enumerate_children(src, "standard::name", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
		GFileInfo *ci;
		while (en && (ci = g_file_enumerator_next_file(en, NULL, NULL))) {
			GFile *c = g_file_get_child(src, g_file_info_get_name(ci));
			char *dp = g_build_filename(dst_path, g_file_info_get_name(ci), NULL);
			if (g_file_test(dp, G_FILE_TEST_EXISTS) && g_file_info_get_file_type(ci) != G_FILE_TYPE_DIRECTORY) {
				char *cpath = g_file_get_path(c);
				int a = ask_conflict(j, g_file_info_get_name(ci), dst_path, cpath ? cpath : "");
				g_free(cpath);
				if (a == 1) { job_skip(j, c); g_free(dp); g_object_unref(c); g_object_unref(ci); continue; }
				if (a == 2) { char *nn = numbered_name(dst_path, g_file_info_get_name(ci)); g_free(dp); dp = g_build_filename(dst_path, nn, NULL); g_free(nn); }
			}
			ok = copy_tree(j, c, dp, move) && ok;
			g_free(dp); g_object_unref(c); g_object_unref(ci);
		}
		if (en) g_object_unref(en);
		if (move && ok) g_file_delete(src, NULL, NULL);
	} else {
		struct progress_ctx pc = { j, 0 };
		GError *err = NULL;
		GFileCopyFlags fl = G_FILE_COPY_OVERWRITE | G_FILE_COPY_NOFOLLOW_SYMLINKS | G_FILE_COPY_ALL_METADATA;
		ok = move ? g_file_move(src, dst, fl, j->cancel, on_progress, &pc, &err) : g_file_copy(src, dst, fl, j->cancel, on_progress, &pc, &err);
		if (!ok && err && !g_error_matches(err, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
			pthread_mutex_lock(&j->m); snprintf(j->err, sizeof j->err, "%s: %s", name, err->message); pthread_mutex_unlock(&j->m);
		}
		if (err) g_error_free(err);
		if (ok && g_file_info_get_size(i) > pc.last) __atomic_add_fetch(&j->done, g_file_info_get_size(i) - pc.last, __ATOMIC_RELAXED);   /* a rename reports nothing */
	}
	job_slow();
	__atomic_add_fetch(&j->items_done, 1, __ATOMIC_RELAXED);
	g_object_unref(dst); g_free(name); g_object_unref(i);
	wake();
	return ok;
}

static void *job_main(void *arg) {
	struct job *j = arg;
	for (guint k = 0; k < j->src->len; k++) { GFile *f = g_file_new_for_path(g_ptr_array_index(j->src, k)); count_job(j, f); g_object_unref(f); }
	__atomic_store_n(&j->counted, true, __ATOMIC_RELEASE);
	wake();
	for (guint k = 0; k < j->src->len && !j->cancelled; k++) {
		const char *sp = g_ptr_array_index(j->src, k);
		GFile *src = g_file_new_for_path(sp);
		char *name = g_path_get_basename(sp);
		if (j->kind == J_TRASH) {
			pthread_mutex_lock(&j->m); snprintf(j->cur, sizeof j->cur, "%s", name); pthread_mutex_unlock(&j->m);
			GError *err = NULL; struct job n; memset(&n, 0, sizeof n); if (j->src->len > 1) count_job(&n, src);   /* a folder goes in one move: all that is in it counts */
			if (g_file_trash(src, NULL, &err)) { g_ptr_array_add(j->made, g_strdup(sp)); }
			else { snprintf(j->err, sizeof j->err, "%s: %s", name, err ? err->message : "could not move to the Recycle Bin"); }
			if (err) g_error_free(err);
			job_slow();
			__atomic_add_fetch(&j->items_done, n.items_total ? n.items_total : 1, __ATOMIC_RELAXED);
		} else if (j->kind == J_DELETE) {
			pthread_mutex_lock(&j->m); snprintf(j->cur, sizeof j->cur, "%s", name); pthread_mutex_unlock(&j->m);
			delete_tree(j, src);
		} else {
			bool move = j->kind == J_MOVE;
			char *srcdir = g_path_get_dirname(sp);
			char *dp = g_build_filename(j->dest_dir, name, NULL);
			bool same = !strcmp(srcdir, j->dest_dir);
			g_free(srcdir);
			bool skip = false;
			if (g_file_test(dp, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK)) {
				if (same) { if (move) skip = true; else { g_free(dp); dp = unique_name(j->dest_dir, name, " - Copy"); } }
				else {
					struct stat st; bool dir = stat(dp, &st) == 0 && S_ISDIR(st.st_mode);
					if (!dir) {
						int a = ask_conflict(j, name, j->dest_dir, sp);
						if (a == 1) skip = true; else if (a == 2) { char *nn = numbered_name(j->dest_dir, name); g_free(dp); dp = g_build_filename(j->dest_dir, nn, NULL); g_free(nn); }
					}
				}
			}
			if (skip) job_skip(j, src);
			if (!skip && !j->cancelled) {
				if (copy_tree(j, src, dp, move)) { g_ptr_array_add(j->made, g_strdup(dp)); g_ptr_array_add(j->olds, g_strdup(sp)); }
			}
			g_free(dp);
		}
		g_free(name); g_object_unref(src);
	}
	j->finished = true;
	wake();
	return NULL;
}

static void select_names(GPtrArray *paths);
static void reload_after_job(void);

static void job_start(int kind, GPtrArray *src, const char *dest) {
	if (job) { g_ptr_array_unref(src); return; }
	job = calloc(1, sizeof *job);
	job->kind = kind; job->src = src; job->dest_dir = dest ? g_strdup(dest) : NULL;
	job->cancel = g_cancellable_new();
	job->made = g_ptr_array_new_with_free_func(g_free);
	job->olds = g_ptr_array_new_with_free_func(g_free);
	pthread_mutex_init(&job->m, NULL); pthread_cond_init(&job->c, NULL);
	job->started = now_ms();
	pthread_create(&job->th, NULL, job_main, job);
}

/* ---------- dialogs: a Vista-looking box in the middle of the window ---------- */

enum { D_NONE, D_TRASH, D_DELETE, D_PROGRESS, D_CONFLICT, D_ERROR, D_PROPS, D_OVERWRITE, D_EXTRACT, D_PASSWORD, D_XPROGRESS, D_BURNDEL, D_MMDEL, D_MMPROG, D_MMPROPS, D_MMREN, D_MMADD };   /* D_MM*: Memento's (shell/memento.c) */
static char ch_pending[PATH_MAX];
struct dlg { int kind; char title[64], l1[300], l2[300], l3[300]; const char *icon; int nbtn, def, hover; char btn[4][40]; struct rect br[4]; struct rect box;
	char key[10][48], val[10][200]; int nkv;
	char key2[12][48], val2[12][200]; int nkv2; int tab; struct rect tr[2];
	char edit[PATH_MAX]; bool mask, chk; struct rect edit_r, chk_r, browse_r; };
static struct dlg dlg;

static void dlg_close(void) { memset(&dlg, 0, sizeof dlg); }
static void dlg_buttons(int n, int def, const char *a, const char *b, const char *c) {
	dlg.nbtn = n; dlg.def = def;
	snprintf(dlg.btn[0], 40, "%s", a ? a : ""); snprintf(dlg.btn[1], 40, "%s", b ? b : ""); snprintf(dlg.btn[2], 40, "%s", c ? c : "");
}

static void fmt_bytes(goffset b, char *out, size_t n) {
	if (b < 1024) snprintf(out, n, "%lld bytes", (long long)b);
	else if (b < 1024 * 1024) snprintf(out, n, "%.1f KB", b / 1024.0);
	else if (b < 1024LL * 1024 * 1024) snprintf(out, n, "%.1f MB", b / 1048576.0);
	else snprintf(out, n, "%.2f GB", b / 1073741824.0);
}

static void selected_paths(GPtrArray *out) { for (int i = 0; i < n_ents; i++) if (ents[i].sel) g_ptr_array_add(out, g_strdup(ents[i].path)); }
static int n_selected(void) { int n = 0; for (int i = 0; i < n_ents; i++) if (ents[i].sel) n++; return n; }
static struct entry *only_selected(void) { struct entry *r = NULL; int n = 0; for (int i = 0; i < n_ents; i++) if (ents[i].sel) { r = &ents[i]; n++; } return n == 1 ? r : NULL; }
static struct entry *only_selected_fwd(void) { return only_selected(); }
static struct prninfo *prn_sel(void) { struct entry *e = printers ? only_selected() : NULL; return e && e->orig ? prn_of(e->orig) : NULL; }
/* the printer commands: CUPS's own tools; what needs an administrator goes through pkexec */
static void prn_cmd(int act) {
	struct prninfo *p = prn_sel(); char c[600];
	if (!p) return;
	switch (act) {
	case A_PRN_QUEUE: case A_PRN_PROPS: snprintf(c, sizeof c, "xdg-open 'http://localhost:631/printers/%s'", p->name); wc_activate(c); break;
	case A_PRN_PREFS: snprintf(c, sizeof c, "xdg-open 'http://localhost:631/printers/%s?op=set-printer-options'", p->name); wc_activate(c); break;   /* CUPS's options page */
	case A_PRN_SHARE: wc_activate("xdg-open http://localhost:631/admin"); break;
	case A_PRN_DEFAULT: snprintf(c, sizeof c, "lpoptions -d '%s' >/dev/null 2>&1", p->name); if (system(c) != 0) { } reload_pending = true; break;   /* the user's default: no password */
	case A_PRN_PAUSE: snprintf(c, sizeof c, "pkexec sh -c \"%s '%s'\"", p->paused ? "cupsenable" : "cupsdisable", p->name); wc_activate(c); reload_pending = true; break;
	case A_PRN_DELETE: snprintf(c, sizeof c, "wayhorn-dialog --question --title=Printers --text='Are you sure you want to delete this printer?' 2>/dev/null && pkexec lpadmin -x '%s'", p->name); wc_activate(c); reload_pending = true; break;
	case A_PRN_REFRESH: reload_pending = true; break;
	}
}

static void ask_delete(bool permanent) {
	if (in_arc()) { arc_readonly(); return; }
	int n = n_selected();
	if (!n) return;
	if (in_trash()) permanent = true;                              /* inside the Recycle Bin a delete is final, so Vista asks about deleting for good */
	struct entry *e = only_selected();
	dlg_close();
	dlg.kind = permanent ? D_DELETE : D_TRASH;
	snprintf(dlg.title, sizeof dlg.title, "%s", n == 1 ? (e->dir ? "Delete Folder" : "Delete File") : "Delete Multiple Items");
	if (n == 1) {
		snprintf(dlg.l1, sizeof dlg.l1, permanent ? "Are you sure you want to permanently delete this %s?" : "Are you sure you want to move this %s to the Recycle Bin?", e->dir ? "folder" : "file");
		snprintf(dlg.l2, sizeof dlg.l2, "%s", e->name);
		char sz[48] = ""; if (!e->dir) fmt_bytes(e->size, sz, sizeof sz);
		struct tm tm; localtime_r(&e->mtime, &tm); char t[48]; strftime(t, sizeof t, "%x %H:%M", &tm);
		if (sz[0]) snprintf(dlg.l3, sizeof dlg.l3, "Size: %s|Date modified: %s", sz, t); else snprintf(dlg.l3, sizeof dlg.l3, "Date modified: %s", t);
		dlg.icon = e->icon;
	} else {
		snprintf(dlg.l1, sizeof dlg.l1, permanent ? "Are you sure you want to permanently delete these %d items?" : "Are you sure you want to move these %d items to the Recycle Bin?", n);
		dlg.icon = "folder";
	}
	dlg_buttons(2, 0, "Yes", "No", NULL);
}

/* ---- the Recycle Bin (freedesktop Trash/files): Vista's "Empty the Recycle Bin" and "Restore" commands ---- */
static bool in_trash(void) { char tp[PATH_MAX]; snprintf(tp, sizeof tp, "%s/Trash/files", g_get_user_data_dir()); return !computer && !recent && !printers && !strcmp(cwd, tp); }
static void trash_restore(bool all) {
	char *info_dir = g_build_filename(g_get_user_data_dir(), "Trash", "info", NULL);
	for (int i = 0; i < n_ents; i++) {
		if (!all && !ents[i].sel) continue;
		char *ip = g_strdup_printf("%s/%s.trashinfo", info_dir, ents[i].name), *txt = NULL;
		if (g_file_get_contents(ip, &txt, NULL, NULL)) {
			char *pl = strstr(txt, "Path="); if (pl) { pl += 5; char *nl = strchr(pl, '\n'); if (nl) *nl = 0; char *orig = g_uri_unescape_string(pl, NULL);
				if (orig) { char *dir = g_path_get_dirname(orig); g_mkdir_with_parents(dir, 0755); if (!g_file_test(orig, G_FILE_TEST_EXISTS) && rename(ents[i].path, orig) == 0) unlink(ip); g_free(dir); g_free(orig); } }
			g_free(txt);
		}
		g_free(ip);
	}
	g_free(info_dir);
	load_dir(true);
}
static void trash_empty_info(void) { char *cmd = g_strdup_printf("rm -rf '%s/Trash/info/'* 2>/dev/null", g_get_user_data_dir()); if (system(cmd)) {} g_free(cmd); }

static void do_delete(bool permanent) {
	GPtrArray *src = g_ptr_array_new_with_free_func(g_free);
	selected_paths(src);
	undo_group++;
	if (permanent) {                                               /* items deleted for good from the bin also lose their .trashinfo record, wherever the dialog was started from */
		char *tf = g_build_filename(g_get_user_data_dir(), "Trash", "files", NULL);
		for (guint i = 0; i < src->len; i++) {
			char *d = g_path_get_dirname(g_ptr_array_index(src, i));
			if (!strcmp(d, tf)) { char *b = g_path_get_basename(g_ptr_array_index(src, i)), *ip = g_strdup_printf("%s/Trash/info/%s.trashinfo", g_get_user_data_dir(), b); unlink(ip); g_free(ip); g_free(b); }
			g_free(d);
		}
		g_free(tf);
	}
	job_start(permanent ? J_DELETE : J_TRASH, src, NULL);
}

static bool offer_has(const char *mime) { for (int i = 0; i < sel_nm; i++) if (!strcmp(sel_mime[i], mime)) return true; return false; }
static bool clip_available(void) {
	if (clip_src && clip && clip->len) return true;
	return sel_offer && (offer_has("x-special/gnome-copied-files") || offer_has("text/uri-list"));
}

/* read what another program put on the clipboard (a short blocking read: they answer from their own loop) */
static char *offer_read(const char *mime) {
	int fds[2];
	if (!sel_offer || pipe2(fds, O_CLOEXEC) < 0) return NULL;
	wl_data_offer_receive(sel_offer, mime, fds[1]);
	close(fds[1]);
	wl_display_flush(G.display);
	GString *out = g_string_new(NULL);
	long until = now_ms() + 1500;
	for (;;) {
		struct pollfd pf = { fds[0], POLLIN, 0 };
		long left = until - now_ms();
		if (left <= 0 || poll(&pf, 1, (int)left) <= 0) break;
		char buf[4096]; ssize_t n = read(fds[0], buf, sizeof buf);
		if (n <= 0) break;
		g_string_append_len(out, buf, n);
	}
	close(fds[0]);
	return g_string_free(out, FALSE);
}

static GPtrArray *paths_from_offer(bool *cut) {
	*cut = false;
	const char *mime = offer_has("x-special/gnome-copied-files") ? "x-special/gnome-copied-files" : offer_has("text/uri-list") ? "text/uri-list" : NULL;
	if (!mime) return NULL;
	char *data = offer_read(mime);
	if (!data) return NULL;
	GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
	char **lines = g_strsplit_set(data, "\r\n", -1);
	bool first = true;
	for (char **l = lines; *l; l++) {
		if (!**l) continue;
		if (first && !strcmp(mime, "x-special/gnome-copied-files")) { *cut = !strcmp(*l, "cut"); first = false; continue; }
		first = false;
		if (**l == '#') continue;
		char *p = g_str_has_prefix(*l, "file://") ? g_filename_from_uri(*l, NULL, NULL) : NULL;
		if (p) g_ptr_array_add(out, p);
	}
	g_strfreev(lines); g_free(data);
	return out;
}

static void do_paste(void) {
	if (in_arc()) { arc_readonly(); return; }
	if (job) return;
	GPtrArray *src = NULL; bool cut = false;
	if (clip_src && clip && clip->len) {
		src = g_ptr_array_new_with_free_func(g_free);
		for (guint i = 0; i < clip->len; i++) g_ptr_array_add(src, g_strdup(g_ptr_array_index(clip, i)));
		cut = clip_cut;
	} else src = paths_from_offer(&cut);
	if (!src || !src->len) { if (src) g_ptr_array_unref(src); return; }
	undo_group++;
	job_start(cut ? J_MOVE : J_COPY, src, cwd);
	if (cut && clip_src) {                                   /* what was cut is gone from the clipboard once it moves */
		if (clip) { g_ptr_array_free(clip, TRUE); clip = NULL; }
		if (ddev) wl_data_device_set_selection(ddev, NULL, last_serial_for_clip);
		if (clip_src) { wl_data_source_destroy(clip_src); clip_src = NULL; }
	}
}

static void src_target(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void src_send(void *d, struct wl_data_source *s, const char *mime, int32_t fd) {
	(void)s;
	struct payload *pl = d;
	const char *data = !strcmp(mime, "text/uri-list") ? pl->uris : !strcmp(mime, "x-special/gnome-copied-files") ? pl->gnome : pl->text;
	if (data) { size_t n = strlen(data); ssize_t w = write(fd, data, n); (void)w; }
	close(fd);
}
static void src_cancelled(void *d, struct wl_data_source *s) {
	(void)d;
	if (s == clip_src) clip_src = NULL;                      /* another program copied something: ours is no longer the clipboard */
	if (s == dnd_src) { dnd_src = NULL; if (dnd_paths) { g_ptr_array_free(dnd_paths, TRUE); dnd_paths = NULL; } if (dnd_icon) { wl_surface_destroy(dnd_icon); dnd_icon = NULL; } }
	wl_data_source_destroy(s);
}
static void src_dnd_drop(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void src_dnd_finished(void *d, struct wl_data_source *s) {
	(void)d;
	if (s == dnd_src) { dnd_src = NULL; if (dnd_paths) { g_ptr_array_free(dnd_paths, TRUE); dnd_paths = NULL; } if (dnd_icon) { wl_surface_destroy(dnd_icon); dnd_icon = NULL; } wl_data_source_destroy(s); }
}
static void src_action(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }
static const struct wl_data_source_listener src_listener = { src_target, src_send, src_cancelled, src_dnd_drop, src_dnd_finished, src_action };

static void build_payload(struct payload *pl, GPtrArray *paths, bool cut) {
	GString *uris = g_string_new(NULL), *gn = g_string_new(cut ? "cut" : "copy"), *tx = g_string_new(NULL);
	for (guint i = 0; i < paths->len; i++) {
		char *u = g_filename_to_uri(g_ptr_array_index(paths, i), NULL, NULL);
		if (!u) continue;
		g_string_append_printf(uris, "%s\r\n", u); g_string_append_printf(gn, "\n%s", u);
		g_string_append_printf(tx, "%s%s", tx->len ? "\n" : "", (char *)g_ptr_array_index(paths, i));
		g_free(u);
	}
	g_free(pl->uris); g_free(pl->gnome); g_free(pl->text);
	pl->uris = g_string_free(uris, FALSE); pl->gnome = g_string_free(gn, FALSE); pl->text = g_string_free(tx, FALSE);
}

static void offer_formats(struct wl_data_source *src) {
	wl_data_source_offer(src, "x-special/gnome-copied-files");
	wl_data_source_offer(src, "text/uri-list");
	wl_data_source_offer(src, "text/plain;charset=utf-8");
	wl_data_source_offer(src, "text/plain");
}

static void clip_set_selection(void) {
	if (!ddev || !ddm || !clip || !clip->len) return;
	build_payload(&clip_pay, clip, clip_cut);
	if (clip_src) { wl_data_source_destroy(clip_src); clip_src = NULL; }
	clip_src = wl_data_device_manager_create_data_source(ddm);
	wl_data_source_add_listener(clip_src, &src_listener, &clip_pay);
	offer_formats(clip_src);
	wl_data_device_set_selection(ddev, clip_src, last_serial_for_clip);
}

/* Ctrl+C / Ctrl+V in a text field: plain text on the clipboard. While we own the clipboard the text is ours (reading our
 * own offer would wait on this very loop), otherwise it is read from the other program's offer. */
static struct payload tf_pay;
static void tf_text_to_clipboard(const char *t, size_t n) {
	if (!ddev || !ddm || !n) return;
	g_free(tf_pay.text); tf_pay.text = g_strndup(t, n);
	if (clip) { g_ptr_array_free(clip, TRUE); clip = NULL; }       /* the files copied before are no longer on the clipboard */
	if (clip_src) { wl_data_source_destroy(clip_src); clip_src = NULL; }
	clip_src = wl_data_device_manager_create_data_source(ddm);
	wl_data_source_add_listener(clip_src, &src_listener, &tf_pay);
	wl_data_source_offer(clip_src, "text/plain;charset=utf-8");
	wl_data_source_offer(clip_src, "text/plain");
	wl_data_source_offer(clip_src, "UTF8_STRING");
	wl_data_device_set_selection(ddev, clip_src, last_serial_for_clip);
}
static char *tf_clipboard_text(void) {
	if (clip_src) {
		if (clip && clip->len) { build_payload(&clip_pay, clip, clip_cut); return g_strdup(clip_pay.text); }
		return tf_pay.text ? g_strdup(tf_pay.text) : NULL;
	}
	const char *m = offer_has("text/plain;charset=utf-8") ? "text/plain;charset=utf-8" : offer_has("UTF8_STRING") ? "UTF8_STRING" : offer_has("text/plain") ? "text/plain" : NULL;
	if (!m) return NULL;
	char *t = offer_read(m);
	if (t && !g_utf8_validate(t, -1, NULL)) { g_free(t); return NULL; }
	return t;
}

static void arc_copy_out(void);
static void do_copy_cut(bool cut) {
	if (!n_selected()) return;
	if (in_arc()) { arc_copy_out(); return; }
	if (clip) g_ptr_array_free(clip, TRUE);
	clip = g_ptr_array_new_with_free_func(g_free);
	selected_paths(clip);
	clip_cut = cut;
	clip_set_selection();
}

/* the data device: which formats the current clipboard offers */
static void off_offer(void *d, struct wl_data_offer *o, const char *mime) { (void)d; if (o == pending_offer && pend_nm < 24) snprintf(pend_mime[pend_nm++], 80, "%s", mime); }
/* ---- drag and drop: this window as a drop target ---- */
static struct wl_data_offer *dnd_offer; static char dnd_mime[24][80]; static int dnd_nm; static uint32_t dnd_serial, dnd_action;
static char dnd_target[PATH_MAX]; static bool dnd_over;
static void off_src_actions(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static void off_action(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; if (o == dnd_offer) dnd_action = a; }
static const struct wl_data_offer_listener off_listener = { off_offer, off_src_actions, off_action };
static void dd_data_offer(void *d, struct wl_data_device *dev, struct wl_data_offer *o) {
	(void)d; (void)dev;
	if (pending_offer && pending_offer != sel_offer && pending_offer != dnd_offer) wl_data_offer_destroy(pending_offer);
	pending_offer = o; pend_nm = 0;
	wl_data_offer_add_listener(o, &off_listener, NULL);
}
static void dd_selection(void *d, struct wl_data_device *dev, struct wl_data_offer *o) {
	(void)d; (void)dev;
	if (sel_offer && sel_offer != o) wl_data_offer_destroy(sel_offer);
	sel_offer = o; sel_nm = 0;
	if (o) { memcpy(sel_mime, pend_mime, sizeof sel_mime); sel_nm = pend_nm; }
	pending_offer = NULL;
}
static int row_at(double x, double y);
static int fav_at(double x, double y);
static int tree_at(double x, double y, bool *on_arrow);

/* where a drop at (x, y) would land: a folder row, a Favorite Link, a tree folder, or the folder being shown */
static bool dnd_resolve(double x, double y, char *out) {
	if (page_window()) return false;                       /* a Control Panel page: the folder behind it is not on the screen */
	hover_row = hover_fav = hover_tree = -1;
	int v = row_at(x, y);
	if (v >= 0 && ents[vis[v]].dir) { hover_row = v; snprintf(out, PATH_MAX, "%s", ents[vis[v]].path); return true; }
	int fa = fav_at(x, y);
	if (fa >= 0) { hover_fav = fa; snprintf(out, PATH_MAX, "%s", favs[fa].path); return true; }
	bool arrow; int ti = tree_at(x, y, &arrow);
	if (ti >= 0) { hover_tree = ti; snprintf(out, PATH_MAX, "%s", tree[ti].path); return true; }
	if (inr(list_rect(), x, y)) { snprintf(out, PATH_MAX, "%s", cwd); return true; }
	return false;
}
static void dd_enter(void *d, struct wl_data_device *dev, uint32_t serial, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o) {
	(void)d; (void)dev;
	if (!o || sf != G.surface) return;
	dnd_offer = o; dnd_serial = serial; memcpy(dnd_mime, pend_mime, sizeof dnd_mime); dnd_nm = pend_nm; pending_offer = NULL; dnd_over = true; dnd_action = 0;
	bool uri = false; for (int i = 0; i < dnd_nm; i++) if (!strcmp(dnd_mime[i], "text/uri-list")) uri = true;
	bool ok = uri && (mm_mode ? mm_drop_ok() : dnd_resolve(wl_fixed_to_double(x), wl_fixed_to_double(y), dnd_target));
	wl_data_offer_accept(o, serial, ok ? "text/uri-list" : NULL);
	wl_data_offer_set_actions(o, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY | WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE,
		dnd_paths ? WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE : WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);   /* dragged within Explorer: move; from elsewhere: copy */
	redraw();
}
static void dd_leave(void *d, struct wl_data_device *dev) {
	(void)d; (void)dev;
	dnd_over = false; hover_row = hover_fav = hover_tree = -1;
	if (dnd_offer) { wl_data_offer_destroy(dnd_offer); dnd_offer = NULL; }
	redraw();
}
static void dd_motion(void *d, struct wl_data_device *dev, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
	(void)d; (void)dev; (void)t;
	if (!dnd_offer) return;
	bool ok = mm_mode ? mm_drop_ok() : dnd_resolve(wl_fixed_to_double(x), wl_fixed_to_double(y), dnd_target);
	wl_data_offer_accept(dnd_offer, dnd_serial, ok ? "text/uri-list" : NULL);
	redraw();
}
static void dd_drop(void *d, struct wl_data_device *dev) {
	(void)d; (void)dev;
	if (!dnd_offer) return;
	struct wl_data_offer *o = dnd_offer;
	char *data = NULL;
	bool own = dnd_src != NULL && dnd_paths != NULL;
	if (!own) { int fds[2]; if (pipe2(fds, O_CLOEXEC) == 0) {
		wl_data_offer_receive(o, "text/uri-list", fds[1]); close(fds[1]); wl_display_flush(G.display);
		GString *out = g_string_new(NULL); long until = now_ms() + 1500;
		for (;;) { struct pollfd pf = { fds[0], POLLIN, 0 }; long left = until - now_ms(); if (left <= 0 || poll(&pf, 1, (int)left) <= 0) break; char buf[4096]; ssize_t n = read(fds[0], buf, sizeof buf); if (n <= 0) break; g_string_append_len(out, buf, n); }
		close(fds[0]); data = g_string_free(out, FALSE); } }
	bool move = own ? dnd_action != WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY : dnd_action == WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE;
	GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
	if (own) for (guint i = 0; i < dnd_paths->len; i++) g_ptr_array_add(paths, g_strdup(g_ptr_array_index(dnd_paths, i)));
	if (data) { char **lines = g_strsplit_set(data, "\r\n", -1); for (char **l = lines; *l; l++) { char *pth = **l && g_str_has_prefix(*l, "file://") ? g_filename_from_uri(*l, NULL, NULL) : NULL; if (pth) g_ptr_array_add(paths, pth); } g_strfreev(lines); g_free(data); }
	if (mm_mode) { wl_data_offer_finish(o); wl_data_offer_destroy(o); dnd_offer = NULL; dnd_over = false; mm_drop(paths); redraw(); return; }   /* Memento: install / import / add */
	/* a move onto the folder an item already sits in changes nothing */
	for (guint i = paths->len; i > 0; i--) {
		char *dir = g_path_get_dirname(g_ptr_array_index(paths, i - 1));
		bool same = move && !strcmp(dir, dnd_target);
		const char *src = g_ptr_array_index(paths, i - 1);
		bool into_self = !strcmp(src, dnd_target) || (g_str_has_prefix(dnd_target, src) && dnd_target[strlen(src)] == '/');
		g_free(dir);
		if (same || into_self) g_ptr_array_remove_index(paths, i - 1);
	}
	wl_data_offer_finish(o);
	wl_data_offer_destroy(o); dnd_offer = NULL; dnd_over = false; hover_row = hover_fav = hover_tree = -1;
	if (paths->len && !job && !in_arc()) { undo_group++; job_start(move ? J_MOVE : J_COPY, paths, dnd_target); } else g_ptr_array_unref(paths);
	redraw();
}
static const struct wl_data_device_listener dd_listener = { dd_data_offer, dd_enter, dd_leave, dd_motion, dd_drop, dd_selection };
static void try_data_device(void) {
	if (ddev || !ddm || !G.seat) return;
	ddev = wl_data_device_manager_get_data_device(ddm, G.seat);
	wl_data_device_add_listener(ddev, &dd_listener, NULL);
}

static void show_error(const char *title, const char *msg) {
	dlg_close();
	dlg.kind = D_ERROR; dlg.icon = "file";
	ui_play_sound("SystemHand");
	snprintf(dlg.title, sizeof dlg.title, "%s", title);
	snprintf(dlg.l1, sizeof dlg.l1, "%s", msg);
	dlg_buttons(1, 0, "OK", NULL, NULL);
}

/* the job finished or was cancelled: record Undo, refresh, select what arrived */
static void job_finish(void) {
	struct job *j = job;
	pthread_join(j->th, NULL);
	if (j->kind == J_TRASH) for (guint i = 0; i < j->made->len; i++) undo_push(U_TRASH, g_ptr_array_index(j->made, i), NULL);
	else if (j->kind == J_COPY) for (guint i = 0; i < j->made->len; i++) undo_push(U_COPY, g_ptr_array_index(j->made, i), NULL);
	else if (j->kind == J_MOVE) for (guint i = 0; i < j->made->len; i++) undo_push(U_MOVE, g_ptr_array_index(j->made, i), g_ptr_array_index(j->olds, i));
	char err[256]; snprintf(err, sizeof err, "%s", j->err);
	GPtrArray *made = j->kind == J_COPY || j->kind == J_MOVE ? j->made : NULL;
	if (made && made->len && j->dest_dir) bn_waiting_balloon(j->dest_dir);   /* files now wait for a disc: Vista's balloon */
	reload_after_job();
	if (made) select_names(made);
	g_cancellable_cancel(j->cancel); g_object_unref(j->cancel);
	g_ptr_array_unref(j->src); g_ptr_array_unref(j->made); g_ptr_array_unref(j->olds);
	g_free(j->dest_dir); free(j); job = NULL;
	if (dlg.kind == D_PROGRESS || dlg.kind == D_CONFLICT) dlg_close();
	if (err[0]) show_error("Error", err);
}

static void do_undo(void) {
	if (in_arc()) return;
	if (!n_undo || job) return;
	int g = undos[n_undo - 1].group;
	char errs[256] = "";
	while (n_undo && undos[n_undo - 1].group == g) {
		struct undo u = undos[--n_undo];
		GFile *a = g_file_new_for_path(u.a);
		GError *err = NULL;
		switch (u.kind) {
		case U_RENAME: case U_MOVE: { GFile *b = g_file_new_for_path(u.b); g_file_move(a, b, G_FILE_COPY_NONE, NULL, NULL, NULL, &err); g_object_unref(b); break; }
		case U_COPY: case U_NEWDIR: delete_tree(NULL, a); break;
		case U_TRASH: { /* find it in the trash by its original path (the freedesktop Trash/info files) and put it back */
			const char *dh = g_get_user_data_dir();
			char *info_dir = g_build_filename(dh, "Trash", "info", NULL), *files_dir = g_build_filename(dh, "Trash", "files", NULL);
			DIR *td = opendir(info_dir);
			struct dirent *de; bool done = false;
			while (td && !done && (de = readdir(td))) {
				size_t l = strlen(de->d_name);
				if (l < 11 || strcmp(de->d_name + l - 10, ".trashinfo")) continue;
				char *ip = g_build_filename(info_dir, de->d_name, NULL);
				gchar *content = NULL;
				if (g_file_get_contents(ip, &content, NULL, NULL)) {
					char *pl = strstr(content, "\nPath=");
					if (pl) {
						pl += 6; char *nl = strchr(pl, '\n'); if (nl) *nl = 0;
						char *orig = g_uri_unescape_string(pl, NULL);
						if (orig && !strcmp(orig, u.a)) {
							char nm[512]; snprintf(nm, sizeof nm, "%.*s", (int)(l - 10), de->d_name);
							char *tp = g_build_filename(files_dir, nm, NULL);
							GFile *t = g_file_new_for_path(tp);
							g_file_move(t, a, G_FILE_COPY_NONE, NULL, NULL, NULL, &err);
							if (!err) unlink(ip);
							g_object_unref(t); g_free(tp); done = true;
						}
						g_free(orig);
					}
					g_free(content);
				}
				g_free(ip);
			}
			if (td) closedir(td);
			g_free(info_dir); g_free(files_dir);
			break; }
		}
		if (err) { snprintf(errs, sizeof errs, "%s", err->message); g_error_free(err); }
		g_object_unref(a); free(u.a); free(u.b);
	}
	load_dir(true);
	if (errs[0]) show_error("Undo", errs);
}

