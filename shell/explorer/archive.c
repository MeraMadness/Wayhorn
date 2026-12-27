/* wayhorn-explorer: archives: extracting, opening a file out of one, copying out, the destination and password boxes.
 * Part of shell/explorer.c, which includes the parts in order (one translation unit: they share its state). */
/* ---------- archives: extracting, opening a file out of one, copying out, the destination and password boxes ---------- */
static void xreq_free(struct xreq *r) { if (!r) return; if (r->mem) g_ptr_array_unref(r->mem); free(r); }
static void xj_release_arc(struct arc *a) { if (xj && xj->a == a) xj->own = true; else arcfs_free(a); }
static void xj_progress(int pct, void *ud) { struct xjob *j = ud; j->pct = pct; wake(); }
static void *xj_main(void *arg) {
	struct xjob *j = arg;
	char **m = j->req.mem ? (char **)j->req.mem->pdata : NULL; int nm = j->req.mem ? (int)j->req.mem->len : 0;
	for (int i = 0; i < 100; i++) job_slow();
	j->rc = arcfs_extract(j->a, j->req.dest, m, nm, &j->cancelled, xj_progress, j, j->err, sizeof j->err);
	j->finished = true; wake();
	return NULL;
}
static void xj_show_dialog(void) {
	dlg_close(); dlg.kind = D_XPROGRESS; dlg.icon = NULL; dlg.hover = -1;
	snprintf(dlg.title, sizeof dlg.title, "Extracting...");
	dlg_buttons(1, 0, "Cancel", NULL, NULL);
	if (xj) xj->shown = true;
}
static bool xreq_needs_password(struct arc *a, struct xreq *r) {
	if (!a->encrypted) return false;
	if (!r->mem) return true;
	for (guint i = 0; i < r->mem->len; i++) {
		const char *m = g_ptr_array_index(r->mem, i); size_t ml = strlen(m);
		for (int k = 0; k < a->n; k++) if (a->e[k].enc && !strncmp(a->e[k].path, m, ml) && (!a->e[k].path[ml] || a->e[k].path[ml] == '/')) return true;
	}
	return false;
}
static void xreq_run(struct xreq *r) {
	if (xj) { xreq_free(r); return; }
	struct arc *a; bool own = false;
	if (arc_cur && !strcmp(arc_file, r->file)) { a = arc_cur; snprintf(a->pass, sizeof a->pass, "%s", arc_pw(r->file)); }
	else {
		int st; a = arcfs_load(r->file, arc_pw(r->file), &st); own = true;
		if (st == ARC_NEED_PASSWORD) { bool retry = pw_file[0] && !strcmp(pw_file, r->file); arcfs_free(a); pw_req = r; ask_password(r->file, retry); return; }
		if (st != ARC_OK) { arc_open_dialog_error(a); arcfs_free(a); xreq_free(r); return; }
	}
	if (xreq_needs_password(a, r) && !arc_pw(r->file)[0]) { if (own) arcfs_free(a); pw_req = r; ask_password(r->file, false); return; }
	xj = calloc(1, sizeof *xj);
	xj->req = *r; free(r); xj->a = a; xj->own = own; xj->started = now_ms();
	pthread_create(&xj->th, NULL, xj_main, xj);
	if (xj->req.action == X_ALL) xj_show_dialog();
}
static void spawn_self(const char *arg) {
	if (fork() == 0) { setsid(); char self[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n > 0) { self[n] = 0; execl(self, self, arg, (char *)NULL); } _exit(127); }
}
static void xj_finish(void) {
	struct xjob *j = xj;
	pthread_join(j->th, NULL);
	if (dlg.kind == D_XPROGRESS) dlg_close();
	if (j->rc == 0) {
		if (j->req.action == X_OPEN) open_default(j->req.open);
		else if (j->req.action == X_COPY && j->req.mem) {
			if (clip) g_ptr_array_free(clip, TRUE);
			clip = g_ptr_array_new_with_free_func(g_free);
			for (guint i = 0; i < j->req.mem->len; i++) g_ptr_array_add(clip, g_build_filename(j->req.dest, g_ptr_array_index(j->req.mem, i), NULL));
			clip_cut = false; clip_set_selection();
		}
		else if (j->req.action == X_ALL && j->req.show) spawn_self(j->req.dest);
	} else if (j->rc != 2) {
		if (!strcmp(j->err, "The password is not correct.")) {
			struct xreq *r = calloc(1, sizeof *r); *r = j->req; j->req.mem = NULL;
			pw_file[0] = 0; pw_req = r; ask_password(r->file, true);
		} else show_error("Wayhorn Explorer", j->err[0] ? j->err : "The files could not be extracted.");
	}
	if (j->own) arcfs_free(j->a);
	if (j->req.mem) g_ptr_array_unref(j->req.mem);
	free(j); xj = NULL;
}
static void xj_tick(void) {
	if (xj) {
		if (xj->finished) xj_finish();
		else if (!xj->shown && dlg.kind == D_NONE && now_ms() - xj->started > 400) xj_show_dialog();      /* a quick one needs no box */
	}
	if (brw_pid) {
		int st; pid_t r = waitpid(brw_pid, &st, WNOHANG);
		if (r == brw_pid) {
			char buf[PATH_MAX + 16] = ""; ssize_t n = brw_fd >= 0 ? read(brw_fd, buf, sizeof buf - 1) : 0; if (n < 0) n = 0; buf[n] = 0;
			if (brw_fd >= 0) close(brw_fd);
			brw_fd = -1; brw_pid = 0;
			char *nl = strchr(buf, '\n'); if (nl) *nl = 0;
			if (dlg.kind == D_EXTRACT && WIFEXITED(st) && WEXITSTATUS(st) == 0 && g_str_has_prefix(buf, "file://")) { char *f = g_filename_from_uri(buf, NULL, NULL); if (f) { snprintf(dlg.edit, sizeof dlg.edit, "%s", f); g_free(f); } }
		}
	}
}
static void browse_start(void) {
	if (brw_pid) return;
	char self[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1); if (n <= 0) return; self[n] = 0;
	char *start = g_path_get_dirname(dlg.edit);
	char *argv[] = { self, "--folder", access(start, R_OK) == 0 ? start : (char *)g_get_home_dir(), NULL };
	GPid pid; gint fo = -1; GError *ge = NULL;
	if (g_spawn_async_with_pipes(NULL, argv, NULL, G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid, NULL, &fo, NULL, &ge)) { brw_pid = pid; brw_fd = fo; }
	if (ge) g_error_free(ge);
	g_free(start);
}
static void ask_password(const char *file, bool retry) {
	snprintf(pw_ask_file, sizeof pw_ask_file, "%s", file);
	dlg_close(); dlg.kind = D_PASSWORD; dlg.icon = NULL; dlg.mask = true;
	snprintf(dlg.title, sizeof dlg.title, "Password Needed");
	char *bn = g_path_get_basename(file);
	snprintf(dlg.l1, sizeof dlg.l1, "The file '%s' is password protected.", bn); g_free(bn);
	snprintf(dlg.l2, sizeof dlg.l2, "Type the password:");
	if (retry) snprintf(dlg.l3, sizeof dlg.l3, "The password is not correct. Try again.");
	dlg_buttons(2, 0, "OK", "Cancel", NULL);
}
static void ask_extract(const char *file) {
	if (xj || !arcfs_tool()) { if (!arcfs_tool()) show_error("Wayhorn Explorer", "7-Zip is not installed (the package is called p7zip, 7zip or p7zip-full), so this file cannot be extracted."); return; }
	xreq_free(pw_req); pw_req = calloc(1, sizeof *pw_req);
	snprintf(pw_req->file, sizeof pw_req->file, "%s", file); pw_req->action = X_ALL;
	dlg_close(); dlg.kind = D_EXTRACT; dlg.icon = NULL; dlg.chk = true;
	{ const char *x = strrchr(file, '.'); snprintf(dlg.title, sizeof dlg.title, "%s", x && !strcasecmp(x, ".zip") ? "Extract Compressed (Zipped) Folders" : "Extract Files"); }
	snprintf(dlg.l1, sizeof dlg.l1, "Select a Destination and Extract Files");
	snprintf(dlg.l2, sizeof dlg.l2, "Files will be extracted to this folder:");
	arc_default_dest(file, dlg.edit, sizeof dlg.edit);
	dlg_buttons(2, 0, "Extract", "Cancel", NULL);
}
static void arc_dialog_click(int kind, int b) {
	if (kind == D_XPROGRESS) { if (xj) xj->cancelled = true; return; }
	if (kind == D_PASSWORD && vm_pw_pending()) { vm_pw_answer(b == 0); dlg_close(); return; }   /* an encrypted drive's password (volumes.c) */
	if (kind == D_PASSWORD) {
		if (b == 0) {
			snprintf(pw_text, sizeof pw_text, "%s", dlg.edit); snprintf(pw_file, sizeof pw_file, "%s", pw_ask_file);
			dlg_close();
			if (pw_nav.on) { char nf[PATH_MAX], ns[PATH_MAX]; snprintf(nf, sizeof nf, "%s", pw_nav.file); snprintf(ns, sizeof ns, "%s", pw_nav.sub); bool np = pw_nav.push; pw_nav.on = false; arc_nav(nf, ns, np); }
			else if (pw_req) { struct xreq *r = pw_req; pw_req = NULL; xreq_run(r); }
		} else { dlg_close(); pw_nav.on = false; xreq_free(pw_req); pw_req = NULL; }
		return;
	}
	if (kind == D_EXTRACT) {
		if (b == 0 && pw_req && dlg.edit[0]) {
			struct xreq *r = pw_req; pw_req = NULL;
			snprintf(r->dest, sizeof r->dest, "%s", dlg.edit); r->show = dlg.chk;
			dlg_close(); xreq_run(r);
		} else if (b != 0) { dlg_close(); xreq_free(pw_req); pw_req = NULL; }
	}
}
static bool dlg_extra_click(double px, double py) {
	if (prog_kind(dlg.kind)) { if (!inr(dlg.chk_r, px, py)) return false; prog_more(!prog_more(-1)); return true; }
	if (dlg.kind == D_CONFLICT && job && job->items_total > 1 && inr(dlg.chk_r, px, py)) { dlg.chk = !dlg.chk; return true; }
	if (dlg.kind == D_MMDEL && dlg.chk_r.w > 0 && inr(dlg.chk_r, px, py)) { dlg.chk = !dlg.chk; return true; }
	if (dlg.kind == D_MMPROPS) return mm_props_click(px, py);
	if (dlg.kind == D_MMADD) return mm_add_click(px, py);
	if (dlg.kind != D_EXTRACT) return false;
	if (inr(dlg.chk_r, px, py)) { dlg.chk = !dlg.chk; return true; }
	if (inr(dlg.browse_r, px, py)) { browse_start(); return true; }
	return false;
}
/* a file out of the archive, opened with its usual program */
static void arc_open_member(struct entry *e) {
	const char *member = e->path + strlen(arc_file) + 1;
	char cd[PATH_MAX], target[PATH_MAX]; arc_cache_dir(arc_file, cd, sizeof cd);
	snprintf(target, sizeof target, "%s/%s", cd, member);
	struct stat st;
	if (stat(target, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == e->size) { open_default(target); return; }
	struct xreq *r = calloc(1, sizeof *r);
	snprintf(r->file, sizeof r->file, "%s", arc_file); snprintf(r->dest, sizeof r->dest, "%s", cd); snprintf(r->open, sizeof r->open, "%s", target);
	r->action = X_OPEN; r->mem = g_ptr_array_new_with_free_func(g_free); g_ptr_array_add(r->mem, g_strdup(member));
	xreq_run(r);
}
/* Copy in an archive: extract the selection and put the real files on the clipboard, so Paste works anywhere */
static void arc_copy_out(void) {
	char cd[PATH_MAX]; arc_cache_dir(arc_file, cd, sizeof cd);
	struct xreq *r = calloc(1, sizeof *r);
	snprintf(r->file, sizeof r->file, "%s", arc_file); snprintf(r->dest, sizeof r->dest, "%s", cd); r->action = X_COPY;
	r->mem = g_ptr_array_new_with_free_func(g_free);
	for (int i = 0; i < n_ents; i++) if (ents[i].sel) g_ptr_array_add(r->mem, g_strdup(ents[i].path + strlen(arc_file) + 1));
	if (!r->mem->len) { xreq_free(r); return; }
	xreq_run(r);
}
/* dragging out of an archive has to have the files right now */
static bool arc_extract_sync(GPtrArray *out) {
	char cd[PATH_MAX]; arc_cache_dir(arc_file, cd, sizeof cd);
	GPtrArray *mem = g_ptr_array_new_with_free_func(g_free); long long total = 0;
	for (int i = 0; i < n_ents; i++) if (ents[i].sel) { g_ptr_array_add(mem, g_strdup(ents[i].path + strlen(arc_file) + 1)); total += ents[i].dir ? 0 : ents[i].size; }
	bool ok = mem->len && total < 512LL * 1024 * 1024;
	struct xreq tmp; memset(&tmp, 0, sizeof tmp); tmp.mem = mem;
	if (ok && xreq_needs_password(arc_cur, &tmp) && !arc_pw(arc_file)[0]) ok = false;
	if (ok) {
		char err[400]; snprintf(arc_cur->pass, sizeof arc_cur->pass, "%s", arc_pw(arc_file));
		ok = arcfs_extract(arc_cur, cd, (char **)mem->pdata, (int)mem->len, NULL, NULL, NULL, err, sizeof err) == 0;
		if (ok) for (guint i = 0; i < mem->len; i++) g_ptr_array_add(out, g_build_filename(cd, g_ptr_array_index(mem, i), NULL));
	}
	g_ptr_array_unref(mem);
	return ok;
}

/* the window calls this from its loop: show progress, ask about conflicts, finish */
static void job_tick(void) {
	if (!job) return;
	if (job->finished) { job_finish(); return; }
	if (dlg.kind == D_NONE && now_ms() - job->started > 400) {               /* a quick job needs no progress box */
		dlg.kind = D_PROGRESS; dlg.icon = NULL; dlg.hover = -1;
		snprintf(dlg.title, sizeof dlg.title, "%s", job->kind == J_MOVE ? "Moving..." : job->kind == J_COPY ? "Copying..." : "Deleting...");
		dlg_buttons(1, 0, "Cancel", NULL, NULL);
	}
	pthread_mutex_lock(&job->m);
	int c = job->conflict;
	pthread_mutex_unlock(&job->m);
	if (c == 1 && dlg.kind != D_CONFLICT) {
		dlg.kind = D_CONFLICT; dlg.icon = NULL; dlg.hover = -1;
		snprintf(dlg.title, sizeof dlg.title, "%s", job->kind == J_MOVE ? "Move File" : "Copy File");
		dlg_buttons(3, 3, "Copy and Replace", "Don't copy", "Copy, but keep both files");
		if (job->kind == J_MOVE) { snprintf(dlg.btn[0], 40, "Move and Replace"); snprintf(dlg.btn[1], 40, "Don't move"); snprintf(dlg.btn[2], 40, "Move, but keep both files"); }
		dlg.nbtn = 4; snprintf(dlg.btn[3], 40, "Cancel"); dlg.chk = false;
	}
}

