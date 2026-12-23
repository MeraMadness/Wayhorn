/* Wayhorn Media Center: Jellyfin. Your Jellyfin server's libraries in Media Center's galleries (Online Media >
 * jellyfin): movies and shows as posters, music as album covers, folders, seasons and episodes; details with Play and
 * Resume; music into the queue. Requests go through curl in a thread (the token is handed over on curl's stdin, never
 * on a command line); the server address, the user id and the access token are kept in the settings, never the
 * password. Streams are played by mpv straight from the server (static, as stored). */
#define _GNU_SOURCE
#include <glib.h>
#include <json-glib/json-glib.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "mc.h"
#include "mclib.h"

/* ---------- requests ---------- */
struct req {
	struct page *page; void (*cb)(struct page *, JsonNode *, int status, void *); void *u;
	char *url, *post; char *body; int status; volatile int done; struct req *next;
};
static struct req *reqs;
static char *device_id(void) {
	static char id[64];
	if (!id[0]) {
		const char *v = cfg_get("jf_device", NULL);
		if (v && *v) snprintf(id, sizeof id, "%s", v);
		else { snprintf(id, sizeof id, "wayhorn-%08x%08x", g_random_int(), g_random_int()); cfg_set("jf_device", id); cfg_save(); }
	}
	return id;
}
static void conf_str(GString *g, const char *key, const char *val) {   /* a curl config line: key = "value" with \" and \\ escaped */
	g_string_append_printf(g, "%s = \"", key);
	for (const char *c = val; *c; c++) { if (*c == '"' || *c == '\\') g_string_append_c(g, '\\'); if (*c == '\n') { g_string_append(g, "\\n"); continue; } g_string_append_c(g, *c); }
	g_string_append(g, "\"\n");
}
static void *req_thread(void *a) {
	struct req *r = a;
	GString *conf = g_string_new(NULL);
	conf_str(conf, "url", r->url);
	g_string_append(conf, "silent\nmax-time = 30\nwrite-out = \"\\n%{http_code}\"\n");
	const char *tok = cfg_get("jf_token", "");
	char auth[700]; snprintf(auth, sizeof auth, "Authorization: MediaBrowser Client=\"Wayhorn Media Center\", Device=\"Wayhorn\", DeviceId=\"%s\", Version=\"1.0\"%s%s%s", device_id(), *tok ? ", Token=\"" : "", tok, *tok ? "\"" : "");
	conf_str(conf, "header", auth);
	conf_str(conf, "header", "Accept: application/json");
	if (r->post) { conf_str(conf, "header", "Content-Type: application/json"); conf_str(conf, "data-binary", r->post); }
	int in[2], out[2];
	if (pipe(in) == 0 && pipe(out) == 0) {
		pid_t pid = fork();
		if (pid == 0) { dup2(in[0], 0); dup2(out[1], 1); close(in[1]); close(out[0]); execlp("curl", "curl", "-K", "-", (char *)NULL); _exit(127); }
		close(in[0]); close(out[1]);
		if (write(in[1], conf->str, conf->len) < 0) {}
		close(in[1]);
		GString *o = g_string_new(NULL); char buf[16384]; ssize_t n;
		while ((n = read(out[0], buf, sizeof buf)) > 0) g_string_append_len(o, buf, n);
		close(out[0]); if (pid > 0) waitpid(pid, NULL, 0);
		char *nl = strrchr(o->str, '\n'); if (nl) { r->status = atoi(nl + 1); g_string_truncate(o, nl - o->str); }
		r->body = g_string_free(o, FALSE);
	}
	memset(conf->str, 0, conf->len); g_string_free(conf, TRUE);   /* the token, the password */
	__atomic_store_n(&r->done, 1, __ATOMIC_RELEASE); request_redraw();
	return NULL;
}
static const char *base(void) { return cfg_get("jf_url", ""); }
static void jf_request(struct page *p, const char *path, const char *post, void (*cb)(struct page *, JsonNode *, int, void *), void *u) {
	struct req *r = calloc(1, sizeof *r); r->page = p; r->cb = cb; r->u = u;
	r->url = g_strdup_printf("%s%s", base(), path); r->post = post ? g_strdup(post) : NULL;
	r->next = reqs; reqs = r;
	pthread_t t; pthread_create(&t, NULL, req_thread, r); pthread_detach(t);
}
static void ignore(struct page *p, JsonNode *r, int st, void *u) { (void)p; (void)r; (void)st; (void)u; }
/* playback reports: the server keeps where you stopped (Resume, continue watching) and marks what you finished */
static void report(const char *id, int ev, double pos, bool paused) {
	if (!*cfg_get("jf_token", "")) return;
	char body[300]; snprintf(body, sizeof body, "{\"ItemId\":\"%s\",\"PositionTicks\":%lld,\"IsPaused\":%s,\"PlayMethod\":\"DirectPlay\",\"CanSeek\":true}",
		id, (long long)(pos * 10000000.0), paused ? "true" : "false");
	jf_request(NULL, ev == 0 ? "/Sessions/Playing" : ev == 1 ? "/Sessions/Playing/Progress" : "/Sessions/Playing/Stopped", body, ignore, NULL);
}
void jf_tick(void) {
	if (!remote_report) remote_report = report;
	struct req **pp = &reqs;
	while (*pp) {
		struct req *r = *pp;
		if (!__atomic_load_n(&r->done, __ATOMIC_ACQUIRE)) { pp = &r->next; continue; }
		*pp = r->next;
		if (!r->page || page_alive(r->page)) {
			JsonParser *jp = json_parser_new(); JsonNode *root = NULL;
			if (r->body && *r->body && json_parser_load_from_data(jp, r->body, -1, NULL)) root = json_parser_get_root(jp);
			r->cb(r->page, root, r->status, r->u);
			g_object_unref(jp);
		}
		if (r->post) memset(r->post, 0, strlen(r->post));
		g_free(r->url); g_free(r->post); g_free(r->body); free(r);
	}
}

/* ---------- items ---------- */
static const char *jstr(JsonObject *o, const char *k) { return o && json_object_has_member(o, k) && !json_object_get_null_member(o, k) ? json_object_get_string_member(o, k) : NULL; }
static long long jint(JsonObject *o, const char *k) { return o && json_object_has_member(o, k) && !json_object_get_null_member(o, k) ? json_object_get_int_member(o, k) : 0; }
static const char *jtag(JsonObject *o, const char *k) { JsonObject *t = o && json_object_has_member(o, "ImageTags") ? json_object_get_object_member(o, "ImageTags") : NULL; return jstr(t, k); }
struct jitem { char *id, *name, *type, *overview, *coll; int year, idx, pidx; long long ticks, resume; bool folder; struct mitem *mi; };
struct jview { struct jitem *it; int n; char parent[80], coll[32]; int kind; /* 0 root, 1 folder */ };
static bool is_folder(const char *type) {
	static const char *const f[] = { "Folder", "CollectionFolder", "UserView", "Series", "Season", "BoxSet", "MusicAlbum", "MusicArtist", "Playlist", "PhotoAlbum", "AggregateFolder", NULL };
	for (int i = 0; f[i]; i++) if (!strcmp(type, f[i])) return true;
	return false;
}
static char *image_url(JsonObject *o, int h) {
	const char *id = jstr(o, "Id"), *tag = jtag(o, "Primary");
	if (tag) return g_strdup_printf("%s/Items/%s/Images/Primary?maxHeight=%d&quality=90&tag=%s", base(), id, h, tag);
	const char *aid = jstr(o, "AlbumId"), *atag = jstr(o, "AlbumPrimaryImageTag");
	if (aid && atag) return g_strdup_printf("%s/Items/%s/Images/Primary?maxHeight=%d&quality=90&tag=%s", base(), aid, h, atag);
	const char *sid = jstr(o, "SeriesId"), *stag = jstr(o, "SeriesPrimaryImageTag");
	if (sid && stag) return g_strdup_printf("%s/Items/%s/Images/Primary?maxHeight=%d&quality=90&tag=%s", base(), sid, h, stag);
	return NULL;
}
static void jitem_from(struct jitem *j, JsonObject *o) {
	j->id = g_strdup(jstr(o, "Id") ? jstr(o, "Id") : ""); j->name = g_strdup(jstr(o, "Name") ? jstr(o, "Name") : "");
	j->type = g_strdup(jstr(o, "Type") ? jstr(o, "Type") : ""); j->overview = g_strdup(jstr(o, "Overview") ? jstr(o, "Overview") : "");
	j->coll = g_strdup(jstr(o, "CollectionType") ? jstr(o, "CollectionType") : "");
	j->year = (int)jint(o, "ProductionYear"); j->idx = (int)jint(o, "IndexNumber"); j->pidx = (int)jint(o, "ParentIndexNumber"); j->ticks = jint(o, "RunTimeTicks");
	JsonObject *ud = json_object_has_member(o, "UserData") ? json_object_get_object_member(o, "UserData") : NULL; j->resume = jint(ud, "PlaybackPositionTicks");
	j->folder = is_folder(j->type) || (json_object_has_member(o, "IsFolder") && json_object_get_boolean_member(o, "IsFolder"));
	struct mitem *m = calloc(1, sizeof *m); j->mi = m;
	bool audio = !strcmp(j->type, "Audio");
	m->kind = audio ? MK_SONG : MK_REMOTE; m->name = g_strdup(j->name); m->id = g_strdup(j->id);
	m->path = audio ? g_strdup_printf("%s/Audio/%s/stream?static=true&api_key=%s", base(), j->id, cfg_get("jf_token", "")) : g_strdup(j->id);
	m->thumb_url = image_url(o, 480);
	if (audio) {
		m->title = g_strdup(j->name); m->album = g_strdup(jstr(o, "Album") ? jstr(o, "Album") : "");
		JsonArray *ar = json_object_has_member(o, "Artists") ? json_object_get_array_member(o, "Artists") : NULL;
		m->artist = g_strdup(ar && json_array_get_length(ar) ? json_array_get_string_element(ar, 0) : (jstr(o, "AlbumArtist") ? jstr(o, "AlbumArtist") : ""));
		m->genre = g_strdup(""); m->composer = g_strdup(""); m->track = j->idx; m->length = (int)(j->ticks / 10000000); m->year = j->year;
	}
	m->resume_ticks = j->resume;
}
static void jview_free(void *u) {
	struct jview *v = u;
	for (int i = 0; i < v->n; i++) { g_free(v->it[i].id); g_free(v->it[i].name); g_free(v->it[i].type); g_free(v->it[i].overview); g_free(v->it[i].coll); }   /* the mitems stay: a playing queue may hold them */
	free(v->it); free(v);
}
static void fmt_ticks(long long t, char *b, size_t n) { int m = (int)(t / 600000000); if (m >= 60) snprintf(b, n, "%d h %d min", m / 60, m % 60); else snprintf(b, n, "%d min", m); }
/* the page from the answer: posters for films and shows, covers for music, a list for songs */
static void jview_fill(struct page *p, struct jview *v, JsonNode *root, int status) {
	for (int i = 0; i < v->n; i++) { g_free(v->it[i].id); g_free(v->it[i].name); g_free(v->it[i].type); g_free(v->it[i].overview); g_free(v->it[i].coll); }
	free(v->it); v->it = NULL; v->n = 0;
	JsonArray *arr = NULL;
	if (root && JSON_NODE_HOLDS_ARRAY(root)) arr = json_node_get_array(root);
	else if (root && JSON_NODE_HOLDS_OBJECT(root) && json_object_has_member(json_node_get_object(root), "Items")) arr = json_object_get_array_member(json_node_get_object(root), "Items");
	if (!arr) { char e[160]; snprintf(e, sizeof e, status == 401 ? "The Jellyfin server did not accept the sign in. Sign in again in Settings > Jellyfin." : "Wayhorn Media Center could not reach the Jellyfin server (%d).", status); rpage_set(p, NULL, 0, RM_ROW1, e); return; }
	int n = json_array_get_length(arr); v->it = calloc(n ? n : 1, sizeof *v->it);
	int posters = 0, music = 0, songs = 0, wide = 0;
	for (int i = 0; i < n; i++) {
		struct jitem *j = &v->it[v->n++]; jitem_from(j, json_array_get_object_element(arr, i));
		if (!strcmp(j->type, "Movie") || !strcmp(j->type, "Series") || !strcmp(j->type, "BoxSet") || !strcmp(j->type, "Season")) posters++;
		else if (!strcmp(j->type, "MusicAlbum") || !strcmp(j->type, "MusicArtist")) music++;
		else if (!strcmp(j->type, "Audio")) songs++;
		else wide++;
	}
	int mode = songs > n / 2 ? RM_LIST : posters > n / 2 ? RM_POSTER2 : music > n / 2 ? RM_SQUARE1 : RM_ROW1;
	struct rentry *re = calloc(v->n ? v->n : 1, sizeof *re); char (*s1)[96] = calloc(v->n ? v->n : 1, 96), (*s2)[96] = calloc(v->n ? v->n : 1, 96);
	for (int i = 0; i < v->n; i++) {
		struct jitem *j = &v->it[i]; re[i].label = j->name; re[i].item = j->mi;
		if (!strcmp(j->type, "Audio")) { if (j->idx) snprintf(s1[i], 96, "%d", j->idx); char l[32]; lib_fmt_length((int)(j->ticks / 10000000), l, sizeof l); snprintf(s2[i], 96, "%s", l); }
		else if (!strcmp(j->type, "Episode")) { snprintf(s1[i], 96, "Season %d, episode %d", j->pidx, j->idx); if (j->ticks) fmt_ticks(j->ticks, s2[i], 96); }
		else { if (j->year) snprintf(s1[i], 96, "%d", j->year); if (j->ticks) fmt_ticks(j->ticks, s2[i], 96); else if (j->folder) { static const char *const ct[][2] = { { "movies", "Movies" }, { "tvshows", "TV shows" }, { "music", "Music" }, { "playlists", "Playlists" }, { "homevideos", "Home videos" }, { "musicvideos", "Music videos" }, { "photos", "Pictures" }, { "boxsets", "Collections" }, { "books", "Books" } };
			for (size_t k = 0; k < sizeof ct / sizeof *ct; k++) if (!strcmp(j->coll, ct[k][0])) snprintf(s2[i], 96, "%s", ct[k][1]); } }
		if (j->resume > 0) { char r[48]; fmt_ticks(j->resume, r, sizeof r); char t[96]; snprintf(t, sizeof t, "%s   (stopped at %s)", s2[i], r); snprintf(s2[i], 96, "%s", t); }
		re[i].sub1 = s1[i]; re[i].sub2 = s2[i];
	}
	rpage_set(p, re, v->n, mode, "There is nothing here.");
	free(re); free(s1); free(s2);
}
static void got_items(struct page *p, JsonNode *root, int status, void *u) { jview_fill(p, u, root, status); }

/* ---------- details: a film, an episode, a video ---------- */
struct jdet { struct jitem it; int focus; const char *acts[3]; int nacts; };
static void play_item(struct jitem *j, bool resume) {
	char *url = g_strdup_printf("%s/Videos/%s/stream?static=true&api_key=%s", base(), j->id, cfg_get("jf_token", ""));
	play_video_remote(url, j->name, resume ? j->resume / 10000000.0 : 0, j->id);
	g_free(url);
}
static void jdet_draw(cairo_t *cr, struct page *p, double now) {
	(void)now; struct jdet *d = p->d; struct jitem *j = &d->it;
	draw_corner_title(cr, !strcmp(j->type, "Episode") ? "episode details" : "movie details", 1);
	draw_button_list(cr, d->acts, d->nacts, d->focus, true, 47, 324, 270, 54, HIT_PAGE + 800, 1);
	cairo_surface_t *t = lib_thumb(j->mi);
	double px = 380, py = 150, pw = 170, ph = 255;
	if (t) { draw_shadow(cr, px - 6, py - 6, pw + 12, ph + 12, 0.7); draw_img_fit(cr, t, px, py, pw, ph, 1, false); } else draw_img(cr, img("Browse.NoImage2RowPoster"), px, py, pw, ph, 1);
	double x = px + pw + 30, w = DW - x - 50;
	draw_text_box(cr, F_SEMI, 24, j->name, x, py - 6, w, 2, offwhite, 1);
	char l[160] = "", r[48] = ""; if (j->ticks) fmt_ticks(j->ticks, r, sizeof r);
	if (j->year && r[0]) snprintf(l, sizeof l, "%d   %s", j->year, r); else if (j->year) snprintf(l, sizeof l, "%d", j->year); else snprintf(l, sizeof l, "%s", r);
	draw_text_w(cr, F_REG, 18, l, x, py + 66, w, 0, lightblue, 1);
	draw_text_box(cr, F_REG, 18, j->overview, x, py + 104, w, 9, offwhite, 1);
}
static void jdet_run(struct jdet *d) { sound("select_a"); bool res = d->it.resume > 0 && d->focus == 0; play_item(&d->it, res); }
static bool jdet_key(struct page *p, xkb_keysym_t sym, bool down, double now) {
	(void)now; struct jdet *d = p->d; if (!down) return false;
	if (sym == XKB_KEY_Up && d->focus > 0) { d->focus--; sound("focus_a"); return true; }
	if (sym == XKB_KEY_Down && d->focus < d->nacts - 1) { d->focus++; sound("focus_a"); return true; }
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { jdet_run(d); return true; }
	return false;
}
static void jdet_motion(struct page *p, int hit, double x, double y, double now) { (void)x; (void)y; (void)now; struct jdet *d = p->d; if (hit >= HIT_PAGE + 800 && hit < HIT_PAGE + 800 + d->nacts) d->focus = hit - HIT_PAGE - 800; }
static bool jdet_click(struct page *p, int hit, double x, double y, double now) { jdet_motion(p, hit, x, y, now); struct jdet *d = p->d; if (hit >= HIT_PAGE + 800 && hit < HIT_PAGE + 800 + d->nacts) { jdet_run(d); return true; } return false; }
static void jdet_free(struct page *p) { struct jdet *d = p->d; g_free(d->it.id); g_free(d->it.name); g_free(d->it.type); g_free(d->it.overview); g_free(d->it.coll); free(d); }
/* back from watching: where it was left now */
static void got_detail(struct page *p, JsonNode *root, int status, void *u) {
	(void)status; (void)u; struct jdet *d = p->d;
	JsonObject *o = root && JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : NULL; if (!o) return;
	JsonObject *ud = json_object_has_member(o, "UserData") ? json_object_get_object_member(o, "UserData") : NULL;
	d->it.resume = jint(ud, "PlaybackPositionTicks");
	if (d->it.resume > 0) { d->acts[0] = "Resume"; d->acts[1] = "Restart"; d->nacts = 2; } else { d->acts[0] = "Play"; d->nacts = 1; }
	if (d->focus >= d->nacts) d->focus = 0;
}
static void jdet_shown(struct page *p, double now) {
	(void)now; struct jdet *d = p->d;
	char *path = g_strdup_printf("/Users/%s/Items/%s", cfg_get("jf_userid", ""), d->it.id); jf_request(p, path, NULL, got_detail, d); g_free(path);
}
static const struct page_ops jdet_ops = { .draw = jdet_draw, .key = jdet_key, .motion = jdet_motion, .click = jdet_click, .free = jdet_free, .shown = jdet_shown };
static void open_details(struct jitem *j) {
	struct jdet *d = calloc(1, sizeof *d); d->it = *j;
	d->it.id = g_strdup(j->id); d->it.name = g_strdup(j->name); d->it.type = g_strdup(j->type); d->it.overview = g_strdup(j->overview); d->it.coll = g_strdup(j->coll);
	if (j->resume > 0) { d->acts[0] = "Resume"; d->acts[1] = "Restart"; d->nacts = 2; } else { d->acts[0] = "Play"; d->nacts = 1; }
	page_push(page_new(&jdet_ops, d, "details"));
}

/* ---------- navigation ---------- */
static void open_folder(struct jitem *j);
static void play_audio(struct jview *v, int start) {
	struct mlist songs = { 0 }; int st = 0;
	for (int i = 0; i < v->n; i++) if (!strcmp(v->it[i].type, "Audio")) { if (i == start) st = songs.n; mlist_add(&songs, v->it[i].mi); }
	if (!songs.n) { sound("error_a"); return; }
	play_songs(songs.v, songs.n, st, false); mlist_free(&songs); open_now_playing();
}
static void view_open(struct page *p, int i, void *u) {
	(void)p; struct jview *v = u; if (i < 0 || i >= v->n) return;
	struct jitem *j = &v->it[i];
	if (j->folder) open_folder(j);
	else if (!strcmp(j->type, "Audio")) play_audio(v, i);
	else if (!strcmp(j->type, "Photo")) sound("error_a");
	else open_details(j);
}
static void view_cmd(struct page *p, void *u) { (void)p; play_audio(u, -1); }
static void open_folder(struct jitem *j) {
	struct jview *v = calloc(1, sizeof *v); v->kind = 1; snprintf(v->parent, sizeof v->parent, "%s", j->id); snprintf(v->coll, sizeof v->coll, "%s", j->coll);
	bool music = !strcmp(j->type, "MusicAlbum") || !strcmp(j->coll, "music") || !strcmp(j->type, "Playlist");
	struct page *p = rpage_new(j->name, NULL, 0, music ? "play all" : NULL, view_open, NULL, music ? view_cmd : NULL, v);
	rpage_on_free(p, jview_free); page_push(p);
	const char *sort = !strcmp(j->type, "MusicAlbum") ? "ParentIndexNumber,IndexNumber,SortName" : !strcmp(j->type, "Season") ? "IndexNumber" : "SortName";
	char *path = g_strdup_printf("/Users/%s/Items?ParentId=%s&SortBy=%s&SortOrder=Ascending&Fields=Overview,ProductionYear,RunTimeTicks,UserData&ImageTypeLimit=1&Limit=600", cfg_get("jf_userid", ""), j->id, sort);
	jf_request(p, path, NULL, got_items, v); g_free(path);
}
/* the root: the libraries, what you were watching, what is new */
static void root_pivot(struct page *p, int piv, void *u) {
	char *path;
	const char *uid = cfg_get("jf_userid", "");
	if (piv == 0) path = g_strdup_printf("/Users/%s/Views", uid);
	else if (piv == 1) path = g_strdup_printf("/Users/%s/Items/Resume?Limit=60&Fields=Overview,ProductionYear,RunTimeTicks,UserData&MediaTypes=Video", uid);
	else path = g_strdup_printf("/Users/%s/Items/Latest?Limit=60&Fields=Overview,ProductionYear,RunTimeTicks,UserData", uid);
	struct jview *v = u;
	if (v->kind != 100 + piv) rpage_set(p, NULL, 0, RM_ROW1, "Loading...");   /* a refresh keeps what is shown until the answer */
	v->kind = 100 + piv;
	jf_request(p, path, NULL, got_items, u); g_free(path);
}
static void open_root(void) {
	static const char *const pv[] = { "libraries", "continue watching", "latest" };
	struct jview *v = calloc(1, sizeof *v);
	struct page *p = rpage_new("jellyfin", pv, 3, NULL, view_open, root_pivot, NULL, v);
	rpage_on_free(p, jview_free); page_push(p);
	root_pivot(p, 0, v);
}

/* ---------- signing in: the server, the user, the password ---------- */
struct signin { char url[512], user[200]; bool open_after; };
static void got_auth(struct page *p, JsonNode *root, int status, void *u) {
	(void)p; struct signin *s = u;
	JsonObject *o = root && JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : NULL;
	const char *tok = jstr(o, "AccessToken"); JsonObject *usr = o && json_object_has_member(o, "User") ? json_object_get_object_member(o, "User") : NULL;
	if (!tok || !jstr(usr, "Id")) {
		cfg_set("jf_url", ""); cfg_save();
		char e[300]; snprintf(e, sizeof e, status == 401 ? "The user name or the password is not right." : status ? "The server answered, but not as a Jellyfin server does (%d). Check the address." : "Wayhorn Media Center could not reach the server. Check the address and the network.", status);
		dialog_show("JELLYFIN", e, "OK", NULL, NULL, NULL); free(s); return;
	}
	cfg_set("jf_token", tok); cfg_set("jf_userid", jstr(usr, "Id")); cfg_set("jf_user", s->user); cfg_save();
	sound("select_a");
	if (s->open_after) open_root(); else { char m[300]; snprintf(m, sizeof m, "You are signed in to %s as %s.", s->url, s->user); dialog_show("JELLYFIN", m, "OK", NULL, NULL, NULL); }
	free(s);
}
static void got_password(const char *pw, void *u) {
	struct signin *s = u;
	cfg_set("jf_url", s->url); cfg_set("jf_token", ""); cfg_save();
	GString *b = g_string_new("{\"Username\":\"");
	for (const char *c = s->user; *c; c++) { if (*c == '"' || *c == '\\') g_string_append_c(b, '\\'); g_string_append_c(b, *c); }
	g_string_append(b, "\",\"Pw\":\"");
	for (const char *c = pw; *c; c++) { if (*c == '"' || *c == '\\') g_string_append_c(b, '\\'); g_string_append_c(b, *c); }
	g_string_append(b, "\"}");
	jf_request(NULL, "/Users/AuthenticateByName", b->str, got_auth, s);
	memset(b->str, 0, b->len); g_string_free(b, TRUE);
}
static void got_user(const char *user, void *u) {
	struct signin *s = u; snprintf(s->user, sizeof s->user, "%s", user);
	text_prompt("jellyfin", "The password (leave it empty if the user has none):", "", true, got_password, s);
}
static void got_server(const char *addr, void *u) {
	struct signin *s = u;
	char a[512]; snprintf(a, sizeof a, "%s", addr); g_strstrip(a);
	size_t n = strlen(a); while (n && a[n - 1] == '/') a[--n] = 0;
	if (!n) { free(s); return; }
	if (strncmp(a, "http://", 7) && strncmp(a, "https://", 8)) {
		/* no scheme: a LAN server ("192.168.1.10", "nas") gets Jellyfin's port 8096 after its host; a domain is taken as it is */
		char host[512]; snprintf(host, sizeof host, "%s", a); char *sl = strchr(host, '/'); char *rest = sl ? a + (sl - host) : (char *)"";
		if (sl) *sl = 0;
		bool ip = strspn(host, "0123456789.") == strlen(host), bare = !strchr(host, '.');
		snprintf(s->url, sizeof s->url, "http://%s%s%s", host, !strchr(host, ':') && (ip || bare) ? ":8096" : "", rest);
	} else snprintf(s->url, sizeof s->url, "%s", a);
	text_prompt("jellyfin", "Your user name on this server:", cfg_get("jf_user", ""), false, got_user, s);
}
static void sign_in(bool open_after) {
	struct signin *s = calloc(1, sizeof *s); s->open_after = open_after;
	const char *old = cfg_get("jf_url", "");
	text_prompt("jellyfin", "The address of your Jellyfin server, for example 192.168.1.10:8096 or https://jellyfin.example.org:", *old ? old : "", false, got_server, s);
}
void open_jellyfin(void) {
	if (!*cfg_get("jf_url", "") || !*cfg_get("jf_token", "")) sign_in(true);
	else open_root();
}
static void signout_done(int choice, void *u) {
	(void)u; if (choice != 0) return;
	if (*cfg_get("jf_token", "")) jf_request(NULL, "/Sessions/Logout", "{}", ignore, NULL);   /* the server forgets the token too */
	cfg_set("jf_token", ""); cfg_set("jf_userid", ""); cfg_save(); sound("select_a");
}
void jellyfin_settings(void) {
	if (!*cfg_get("jf_token", "")) { sign_in(false); return; }
	char m[400]; snprintf(m, sizeof m, "Signed in to %s as %s. Sign out? (Choose No to keep it; to change server or user, sign out first.)", cfg_get("jf_url", ""), cfg_get("jf_user", ""));
	dialog_show("JELLYFIN", m, "Yes", "No", signout_done, NULL);
}
