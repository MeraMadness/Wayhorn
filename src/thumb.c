/* Taskbar hover thumbnails. The taskbar cannot see other windows' pixels, so it
 * sends "thumb <task index> <x>" / "thumb off" datagrams here and we draw the
 * preview ourselves: a glass card with the window title and a live, scaled
 * snapshot of its buffer. Task index = map order (view->seq), same as the
 * taskbar's button order. */
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "wayhorn.h"
#include "../shell/wstyle.h"
#include <wlr/backend/headless.h>
#include <wlr/backend/multi.h>

#define BAR_H   30
#define PREV_W  200
#define PREV_H  125

/* the now-playing player the taskbar found for the window being hovered (an MPRIS player on the session bus) */
static struct {
	bool valid;
	int idx;
	char bus[160], status[24], title[200], artist[200], art[400];
	bool muted;
} M;

static struct {
	struct wh_server *s;
	struct wlr_scene_tree *tree;
	struct wh_view *shown;
	bool media, hold;               /* the card carries the media toolbar; the pointer is on it, so it stays */
	int cx, cy, cw, ch, hover;
	bool multi;                      /* a grouped button: one preview per window of the group, side by side */
	int nv, mhover;
	struct wh_view *mv[8];
	struct wlr_box mr[8];
	struct wlr_scene_rect *mhl;
	struct wlr_scene_buffer *bar;
	struct wl_event_source *leave;
} T;

void thumb_hide(struct wh_server *s) {
	(void)s;
	if (T.leave) wl_event_source_timer_update(T.leave, 0);
	if (T.tree) { wlr_scene_node_destroy(&T.tree->node); T.tree = NULL; }
	T.shown = NULL; T.media = T.hold = T.multi = false; T.bar = NULL; T.hover = -1; T.nv = 0; T.mhl = NULL; T.mhover = -1;
}

static bool in_card(double x, double y) { return x >= T.cx && x < T.cx + T.cw && y >= T.cy && y < T.cy + T.ch; }

static void bar_redraw(void) {
	if (!T.bar) return;
	struct wlr_buffer *b = frame_media_toolbar(T.cw, !strcmp(M.status, "Playing"), M.muted, T.hover);
	wlr_scene_buffer_set_buffer(T.bar, b);
	wlr_scene_buffer_set_dest_size(T.bar, T.cw, MEDIA_BAR_H);
	wlr_buffer_drop(b);
}

static int bar_button_at(double x, double y) {
	double by = T.cy + T.ch - MEDIA_BAR_H - 2;
	if (y < by || y >= by + MEDIA_BAR_H) return -1;
	for (int i = 0; i < MEDIA_BTNS; i++) {
		int bw, bx = frame_media_button(T.cw, i, &bw);
		if (x >= T.cx + bx && x < T.cx + bx + bw) return i;
	}
	return -1;
}

static void spawn_detached(char *const argv[]) {
	pid_t pid = fork();
	if (pid == 0) {
		if (fork() == 0) { setsid(); execvp(argv[0], argv); _exit(127); }
		_exit(0);
	}
	if (pid > 0) { int st; waitpid(pid, &st, 0); }
}

static void media_press(int i) {
	static const char *method[] = { "Stop", "Previous", "PlayPause", "Next" };
	if (i >= 0 && i < 4) {
		char m[80];
		snprintf(m, sizeof m, "org.mpris.MediaPlayer2.Player.%s", method[i]);
		char dest[200]; snprintf(dest, sizeof dest, "--dest=%s", M.bus);
		char *argv[] = { "dbus-send", "--session", "--type=method_call", dest, "/org/mpris/MediaPlayer2", m, NULL };
		spawn_detached(argv);
		if (i == 0) snprintf(M.status, sizeof M.status, "Stopped");
		if (i == 2) snprintf(M.status, sizeof M.status, "%s", strcmp(M.status, "Playing") ? "Playing" : "Paused");
	} else if (i == 4) {
		char *argv[] = { "wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", "toggle", NULL };
		spawn_detached(argv);
		M.muted = !M.muted;
	}
	bar_redraw();
}

bool thumb_press(struct wh_server *s, double x, double y) {
	(void)s;
	if (!T.tree || !T.media || !in_card(x, y)) return false;
	if (T.multi) {                                                        /* click a preview: that window comes forward */
		for (int i = 0; i < T.nv; i++) if (x >= T.mr[i].x && x < T.mr[i].x + T.mr[i].width && y >= T.mr[i].y && y < T.mr[i].y + T.mr[i].height) {
			struct wh_view *v = T.mv[i], *w; bool live = false; wl_list_for_each(w, &s->views, link) if (w == v) live = true;
			if (live) { view_set_minimized(v, false); view_focus(v); }
			thumb_hide(s); return true;
		}
		return true;
	}
	int i = bar_button_at(x, y);
	if (i >= 0) media_press(i);
	return true;
}

void thumb_motion(struct wh_server *s, double x, double y) {
	if (!T.tree || !T.media) return;
	bool in = in_card(x, y);
	if (in) { T.hold = true; if (T.leave) wl_event_source_timer_update(T.leave, 0); }
	else if (T.hold) { thumb_hide(s); return; }
	if (T.multi) {
		int hv = -1; for (int i = 0; i < T.nv && in; i++) if (x >= T.mr[i].x && x < T.mr[i].x + T.mr[i].width && y >= T.mr[i].y && y < T.mr[i].y + T.mr[i].height) hv = i;
		if (hv != T.mhover) { T.mhover = hv; if (T.mhl) { wlr_scene_node_set_enabled(&T.mhl->node, hv >= 0); if (hv >= 0) wlr_scene_node_set_position(&T.mhl->node, T.mr[hv].x - T.cx - 2, T.mr[hv].y - T.cy - 2); } }
		return;
	}
	int h = in ? bar_button_at(x, y) : -1;
	if (h != T.hover) { T.hover = h; bar_redraw(); }
}

static int on_leave_timer(void *data) {
	struct wh_server *s = data;
	if (T.tree && T.media && in_card(s->cursor->x, s->cursor->y)) T.hold = true;
	else thumb_hide(s);
	return 0;
}

static struct wh_view *nth_view(struct wh_server *s, int idx) {
	/* idx-th smallest seq among all mapped views */
	struct wh_view *sorted[64];
	int n = 0;
	struct wh_view *v;
	wl_list_for_each(v, &s->views, link) {
		if (n >= 64) break;
		int i = n++;
		while (i > 0 && sorted[i - 1]->seq > v->seq) { sorted[i] = sorted[i - 1]; i--; }
		sorted[i] = v;
	}
	return idx >= 0 && idx < n ? sorted[idx] : NULL;
}

/* a player that is on the media bus: a Windows Media Player 11 mini-player card instead of a window snapshot. The dimmed cover
 * and the artist / title in green on black, the capsule of buttons under it */
static void thumb_show_media(struct wh_server *s, double cx, struct wlr_box ob) {
	const int cw = MEDIA_BAR_W, pw = 169, ph = 128, chh = 165;
	T.tree = wlr_scene_tree_create(s->layers[LAYER_OVERLAY]);
	int x = (int)(ob.x + cx - cw / 2.0), y = ob.y + ob.height - BAR_H - chh - 4;
	if (x > ob.x + ob.width - cw - 4) x = ob.x + ob.width - cw - 4;
	if (x < ob.x + 4) x = ob.x + 4;
	wlr_scene_node_set_position(&T.tree->node, x, y);
	struct wlr_scene_blur *blur = wlr_scene_blur_create(T.tree, cw, chh);
	wlr_scene_blur_set_corner_radius(blur, 6);
	static const float glass[4] = { 0.07f, 0.13f, 0.19f, 0.80f };
	struct wlr_scene_rect *bg = wlr_scene_rect_create(T.tree, cw, chh, glass);
	wlr_scene_rect_set_corner_radius(bg, 6);

	struct wlr_buffer *panel = frame_media_panel(M.art, pw, ph);
	struct wlr_scene_buffer *pb = wlr_scene_buffer_create(T.tree, panel);
	wlr_buffer_drop(panel);
	wlr_scene_node_set_position(&pb->node, (cw - pw) / 2, 8);
	int lx = (cw - pw) / 2 + 3, ly = 8 + 2, lw = pw - 12;
	if (M.artist[0]) {
		struct wlr_scene_buffer *l1 = wlr_scene_buffer_create(T.tree, NULL);
		frame_label_update_color(l1, M.artist, 9, lw, 0.45, 0.92, 0.45, false);
		wlr_scene_node_set_position(&l1->node, lx, ly); ly += 15;
	}
	if (M.title[0]) {
		struct wlr_scene_buffer *l2 = wlr_scene_buffer_create(T.tree, NULL);
		frame_label_update_color(l2, M.title, 9, lw, 0.45, 0.92, 0.45, false);
		wlr_scene_node_set_position(&l2->node, lx, ly);
	}
	T.media = true; T.cx = x; T.cy = y; T.cw = cw; T.ch = chh; T.hover = -1;
	T.bar = wlr_scene_buffer_create(T.tree, NULL);
	wlr_scene_node_set_position(&T.bar->node, 0, chh - MEDIA_BAR_H - 2);
	bar_redraw();
}

static void thumb_show(struct wh_server *s, int idx, double cx) {
	thumb_hide(s);
	if (s->locked || flip3d_active(s)) return;
	struct wh_view *v = nth_view(s, idx);
	if (!v) return;
	if (v->width < 1 || v->height < 1) return;
	struct wlr_buffer *snap = view_snapshot(v, NULL, NULL);   /* every surface of the window, not just the main one */
	if (!snap) return;

	struct wlr_output *wo = wlr_output_layout_output_at(s->output_layout, s->cursor->x, s->cursor->y);
	struct wlr_box ob;
	if (!wo) return;
	wlr_output_layout_get_box(s->output_layout, wo, &ob);

	if (M.valid && M.idx == idx) { wlr_buffer_drop(snap); thumb_show_media(s, cx, ob); return; }
	double sc = fmin((double)PREV_W / v->width, (double)PREV_H / v->height);
	int tw = (int)(v->width * sc), th = (int)(v->height * sc);
	if (tw < 1) tw = 1;
	if (th < 1) th = 1;
	int pad = 8, title_h = 22;
	bool media = M.valid && M.idx == idx;
	bool art = media && M.art[0];
	if (art) { tw = 240; th = 84; }   /* room for the cover beside the lines */
	int cw = tw + 2 * pad < 170 ? 170 : tw + 2 * pad, chh = th + title_h + 2 * pad;
	if (media) { if (cw < 200) cw = 200; chh += MEDIA_BAR_H - 2; }
	if (art) cw = tw + 2 * pad;

	T.tree = wlr_scene_tree_create(s->layers[LAYER_OVERLAY]);
	T.shown = v;
	int x = (int)(ob.x + cx - cw / 2.0), y = ob.y + ob.height - BAR_H - chh - 4;
	if (x > ob.x + ob.width - cw - 4) x = ob.x + ob.width - cw - 4;
	if (x < ob.x + 4) x = ob.x + 4;
	wlr_scene_node_set_position(&T.tree->node, x, y);

	struct wlr_scene_blur *blur = wlr_scene_blur_create(T.tree, cw, chh);
	wlr_scene_blur_set_corner_radius(blur, 6);
	static const float glass[4] = { 0.07f, 0.13f, 0.19f, 0.80f };
	struct wlr_scene_rect *bg = wlr_scene_rect_create(T.tree, cw, chh, glass);
	wlr_scene_rect_set_corner_radius(bg, 6);

	struct wlr_scene_buffer *label = wlr_scene_buffer_create(T.tree, NULL);
	frame_label_update_ex(label, view_title(v) ? view_title(v) : "", 9, cw - 2 * pad);
	wlr_scene_node_set_position(&label->node, pad - 3, pad - 1);

	/* thin frame behind the preview so dark windows stay readable */
	static const float edge[4] = { 0.55f, 0.65f, 0.78f, 0.55f };
	struct wlr_scene_rect *fr = wlr_scene_rect_create(T.tree, tw + 2, th + 2, edge);
	wlr_scene_node_set_position(&fr->node, (cw - tw) / 2 - 1, pad + title_h - 1);
	struct wlr_buffer *cover = art ? frame_png_buffer(M.art, th - 8 > 8 ? th - 8 : 8) : NULL;
	if (cover) { /* now playing: the cover and its lines on a dark panel, in place of the window snapshot */
		static const float panel[4] = { 0.02f, 0.05f, 0.08f, 1.0f };
		struct wlr_scene_rect *pn = wlr_scene_rect_create(T.tree, tw, th, panel);
		wlr_scene_node_set_position(&pn->node, (cw - tw) / 2, pad + title_h);
		struct wlr_scene_buffer *cb = wlr_scene_buffer_create(T.tree, cover);
		wlr_buffer_drop(cover);
		wlr_scene_node_set_position(&cb->node, (cw - tw) / 2 + 4, pad + title_h + 4);
		wlr_buffer_drop(snap);
	} else {
		struct wlr_scene_buffer *pv = wlr_scene_buffer_create(T.tree, snap);
		wlr_buffer_drop(snap);                                    /* the scene buffer keeps its own lock */
		wlr_scene_buffer_set_dest_size(pv, tw, th);
		wlr_scene_node_set_position(&pv->node, (cw - tw) / 2, pad + title_h);
	}

	if (media) { /* what is playing over the preview, and the player's buttons underneath */
		T.media = true; T.cx = x; T.cy = y; T.cw = cw; T.ch = chh; T.hover = -1;
		int art_w = cover ? th : 0;
		int lx = (cw - tw) / 2 + 4 + art_w, ly = pad + title_h + (cover ? th / 2 - 16 : 2), lw = tw - 8 - art_w;
		if (M.artist[0]) {
			struct wlr_scene_buffer *l1 = wlr_scene_buffer_create(T.tree, NULL);
			frame_label_update_ex(l1, M.artist, 9, lw);
			wlr_scene_node_set_position(&l1->node, lx, ly); ly += 16;
		}
		if (M.title[0]) {
			struct wlr_scene_buffer *l2 = wlr_scene_buffer_create(T.tree, NULL);
			frame_label_update_ex(l2, M.title, 9, lw);
			wlr_scene_node_set_position(&l2->node, lx, ly);
		}
		T.bar = wlr_scene_buffer_create(T.tree, NULL);
		wlr_scene_node_set_position(&T.bar->node, 0, chh - MEDIA_BAR_H - 2);
		bar_redraw();
	}
}

/* a grouped taskbar button: every window of the group gets its own live preview, side by side (like Windows 7) */
static void thumb_show_multi(struct wh_server *s, const int *idxs, int n, double cx) {
	thumb_hide(s);
	if (s->locked || flip3d_active(s) || n < 1) return;
	struct wh_view *views[8]; struct wlr_buffer *snaps[8]; int m = 0;
	for (int i = 0; i < n && m < 8; i++) { struct wh_view *v = nth_view(s, idxs[i]); if (!v || v->width < 1 || v->height < 1) continue; struct wlr_buffer *sn = view_snapshot(v, NULL, NULL); if (!sn) continue; views[m] = v; snaps[m++] = sn; }
	if (!m) return;
	struct wlr_output *wo = wlr_output_layout_output_at(s->output_layout, s->cursor->x, s->cursor->y);
	if (!wo) { for (int i = 0; i < m; i++) wlr_buffer_drop(snaps[i]); return; }
	struct wlr_box ob; wlr_output_layout_get_box(s->output_layout, wo, &ob);
	const int pad = 8, title_h = 22, cwi = 176, ph = 112;
	int cw = m * cwi + (m + 1) * pad, chh = ph + title_h + 2 * pad;
	T.tree = wlr_scene_tree_create(s->layers[LAYER_OVERLAY]); T.shown = views[0];
	int x = (int)(ob.x + cx - cw / 2.0), y = ob.y + ob.height - BAR_H - chh - 4;
	if (x > ob.x + ob.width - cw - 4) x = ob.x + ob.width - cw - 4; if (x < ob.x + 4) x = ob.x + 4;
	wlr_scene_node_set_position(&T.tree->node, x, y);
	struct wlr_scene_blur *blur = wlr_scene_blur_create(T.tree, cw, chh); wlr_scene_blur_set_corner_radius(blur, 6);
	static const float glass[4] = { 0.07f, 0.13f, 0.19f, 0.80f }, hl[4] = { 0.5f, 0.7f, 0.95f, 0.30f }, edge[4] = { 0.55f, 0.65f, 0.78f, 0.55f };
	struct wlr_scene_rect *bg = wlr_scene_rect_create(T.tree, cw, chh, glass); wlr_scene_rect_set_corner_radius(bg, 6);
	T.mhl = wlr_scene_rect_create(T.tree, cwi + 4, ph + title_h + 4, hl); wlr_scene_rect_set_corner_radius(T.mhl, 4); wlr_scene_node_set_enabled(&T.mhl->node, false);
	T.multi = true; T.media = true; T.hold = false; T.nv = m; T.mhover = -1; T.cx = x; T.cy = y; T.cw = cw; T.ch = chh; T.hover = -1;
	for (int i = 0; i < m; i++) {
		struct wh_view *v = views[i]; int cellx = pad + i * (cwi + pad);
		double sc = fmin((double)(cwi - 6) / v->width, (double)ph / v->height); int tw = (int)(v->width * sc), th = (int)(v->height * sc); if (tw < 1) tw = 1; if (th < 1) th = 1;
		struct wlr_scene_buffer *label = wlr_scene_buffer_create(T.tree, NULL); frame_label_update_ex(label, view_title(v) ? view_title(v) : "", 9, cwi - 4); wlr_scene_node_set_position(&label->node, cellx, pad - 1);
		struct wlr_scene_rect *fr = wlr_scene_rect_create(T.tree, tw + 2, th + 2, edge); wlr_scene_node_set_position(&fr->node, cellx + (cwi - tw) / 2 - 1, pad + title_h - 1 + (ph - th) / 2);
		struct wlr_scene_buffer *pv = wlr_scene_buffer_create(T.tree, snaps[i]); wlr_buffer_drop(snaps[i]); wlr_scene_buffer_set_dest_size(pv, tw, th); wlr_scene_node_set_position(&pv->node, cellx + (cwi - tw) / 2, pad + title_h + (ph - th) / 2);
		T.mv[i] = v; T.mr[i] = (struct wlr_box){ x + cellx, y + pad - 1, cwi, ph + title_h };
	}
}

/* Snipping Tool: "windows dump" writes $XDG_RUNTIME_DIR/wayhorn-windows.<display> with one line per output
 * ("O name x y w h") and per visible window, top-most first ("W x y w h title"), in layout coordinates */
static int node_z(struct wlr_scene_node *n) {
	int z = 0;
	struct wlr_scene_node *c;
	wl_list_for_each(c, &n->parent->children, link) { if (c == n) break; z++; }
	return z;
}

static void windows_dump(struct wh_server *s) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	char path[512], tmp[560];
	snprintf(path, sizeof path, "%s/wayhorn-windows.%s", rt ? rt : "/tmp", disp ? disp : "0");
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	struct wh_output *o;
	wl_list_for_each(o, &s->outputs, link) {
		struct wlr_box b;
		wlr_output_layout_get_box(s->output_layout, o->wlr_output, &b);
		fprintf(f, "O %s %d %d %d %d\n", o->wlr_output->name, b.x, b.y, b.width, b.height);
	}
	struct wh_view *list[64], *v;
	int z[64], n = 0;
	wl_list_for_each(v, &s->views, link) {
		if (n >= 64 || !v->tree || !v->tree->node.enabled || v->minimized || !v->ftl || !wm_visible(v)) continue;
		list[n] = v; z[n] = node_z(&v->tree->node); n++;
	}
	for (int i = 1; i < n; i++) /* highest z first */
		for (int j = i; j > 0 && z[j] > z[j - 1]; j--) {
			int tz = z[j]; z[j] = z[j - 1]; z[j - 1] = tz;
			struct wh_view *tv = list[j]; list[j] = list[j - 1]; list[j - 1] = tv;
		}
	for (int i = 0; i < n; i++) {
		int x, y;
		wlr_scene_node_coords(&list[i]->tree->node, &x, &y);
		fprintf(f, "W %d %d %d %d %s\n", x, y, list[i]->width + 2 * FRAME_BORDER,
			list[i]->height + FRAME_TITLE + FRAME_BORDER,
			view_title(list[i]) ? view_title(list[i]) : "");
	}
	fclose(f);
	rename(tmp, path);
}

static void test_plug(struct wlr_backend *b, void *d) { (void)d; if (wlr_backend_is_headless(b)) wlr_headless_add_output(b, 1920, 1080); }
static int on_socket(int fd, uint32_t mask, void *data) {
	(void)mask;
	struct wh_server *s = data;
	char buf[1100];
	ssize_t n = recv(fd, buf, sizeof buf - 1, 0);
	if (n <= 0) return 0;
	buf[n] = 0;
	int idx;
	double x, y;
	int side;
	if (sscanf(buf, "snap %d %d", &idx, &side) == 2) {
		struct wh_view *v = nth_view(s, idx);
		if (v) { if (side == 3) view_set_maximized(v, true); else if (side == 0) { if (v->snapped) view_unsnap(v); else view_set_maximized(v, false); } else view_snap(v, side); }
	} else if (sscanf(buf, "sysmenu %d", &idx) == 1) { /* dev: open the window menu on view <idx> */
		struct wh_view *v = nth_view(s, idx);
		if (v && v->tree) sysmenu_open(s, v, v->tree->node.x + 30, v->tree->node.y + FRAME_TITLE);
	} else if (sscanf(buf, "sysmenupick %d", &idx) == 1) sysmenu_pick(s, idx);
	else if (sscanf(buf, "snappreview %d", &side) == 1) snap_debug_preview(s, side);
	else if (!strncmp(buf, "peek off", 8)) peek_clear(s);
	else if (!strncmp(buf, "peek desktop", 12)) peek_desktop(s);
	else if (sscanf(buf, "peek %d", &idx) == 1) { struct wh_view *v = nth_view(s, idx); if (v) peek_view(s, v); }
	else if (!strncmp(buf, "media off", 9)) M.valid = false;
	else if (!strncmp(buf, "media ", 6)) { /* "media <idx>\t<bus>\t<status>\t<title>\t<artist>\t<art>" */
		char *f[6]; int nf = 0; char *p = buf + 6;
		while (nf < 6) { f[nf++] = p; char *t = strchr(p, '\t'); if (!t) break; *t = 0; p = t + 1; }
		if (nf >= 5) {
			M.valid = true; M.idx = atoi(f[0]); M.muted = false;
			snprintf(M.bus, sizeof M.bus, "%s", f[1]); snprintf(M.status, sizeof M.status, "%s", f[2]);
			snprintf(M.title, sizeof M.title, "%s", f[3]); snprintf(M.artist, sizeof M.artist, "%s", f[4]);
			snprintf(M.art, sizeof M.art, "%s", nf >= 6 ? f[5] : "");
		}
	}
	else if (!strncmp(buf, "thumb off", 9)) {
		if (T.tree && T.media && !T.hold) { /* give the pointer a moment to travel from the button up to the toolbar */
			if (!T.leave) T.leave = wl_event_loop_add_timer(wl_display_get_event_loop(s->display), on_leave_timer, s);
			wl_event_source_timer_update(T.leave, 450);
		} else if (!(T.tree && T.media && T.hold)) thumb_hide(s);
	}
	else if (sscanf(buf, "min %d", &idx) == 1) { struct wh_view *v = nth_view(s, idx); if (v) view_set_minimized(v, true); }
	else if (sscanf(buf, "restore %d", &idx) == 1) { struct wh_view *v = nth_view(s, idx); if (v) view_set_minimized(v, false); }
	else if (!strncmp(buf, "thumbs ", 7)) { double cxm; char list[100]; if (sscanf(buf, "thumbs %lf %99s", &cxm, list) == 2) { int ids[8], ni = 0; for (char *t = strtok(list, ","); t && ni < 8; t = strtok(NULL, ",")) ids[ni++] = atoi(t); thumb_show_multi(s, ids, ni, cxm); } }
	else if (sscanf(buf, "thumb %d %lf", &idx, &x) == 2) thumb_show(s, idx, x);
	else if (!strncmp(buf, "windows dump", 12)) windows_dump(s);
	else if (!strncmp(buf, "ontop ", 6)) { char id[128]; if (sscanf(buf, "ontop %d %127s", &side, id) == 2) wm_ontop_app(s, id, side != 0); }
	else if (!strncmp(buf, "wm tiling", 9)) wm_toggle_tiling(s);
	else if (!strncmp(buf, "wm follow", 9)) wm_toggle_follow(s);
	else if (!strncmp(buf, "wm reload", 9)) wm_reload(s);
	else if (!strncmp(buf, "ws ", 3)) { /* "ws N [monitor]" */
		char mon[64] = "";
		struct wlr_output *wo = NULL;
		int nn = sscanf(buf, "ws %d %63s", &idx, mon);
		if (nn >= 1) {
			if (nn == 2) { struct wh_output *o; wl_list_for_each(o, &s->outputs, link) if (!strcmp(o->wlr_output->name, mon)) wo = o->wlr_output; }
			wm_ws_switch(s, wo, idx - 1);
		}
	}
	else if (sscanf(buf, "tileresize %d %d", &idx, &side) == 2) wm_resize_dir(s, idx, side);   /* dev: move the divider next to the focused tile */
	else if (!strncmp(buf, "idle ", 5)) power_force(s, buf + 5);   /* dev: idle lock | off | sleep | poke */
	else if (!strncmp(buf, "scratchsend", 11)) wm_scratch_send(view_focused(s));
	else if (!strncmp(buf, "scratch", 7)) wm_scratch_toggle(s);
	else if (sscanf(buf, "wsmove %d", &idx) == 1) wm_ws_move(view_focused(s), idx - 1);
	else if (!strncmp(buf, "arrange cascade", 15)) views_arrange(s, 1);
	else if (!strncmp(buf, "arrange stack", 13)) views_arrange(s, 2);
	else if (!strncmp(buf, "arrange side", 12)) views_arrange(s, 3);
	else if (!strncmp(buf, "arrange undo", 12)) views_arrange(s, 0);
	else if (!strncmp(buf, "shell restart", 13)) shell_restart(s);
	else if (!strncmp(buf, "testoutput ", 11) && getenv("WAYHORN_FAKE_INPUT")) {      /* tests: unplug a headless monitor ("testoutput HEADLESS-1"), or plug one in ("testoutput +") */
		buf[strcspn(buf, "\n")] = 0; struct wh_output *o, *t;
		if (buf[11] == '+') wlr_multi_for_each_backend(s->backend, test_plug, NULL);
		else wl_list_for_each_safe(o, t, &s->outputs, link) if (wlr_output_is_headless(o->wlr_output) && !strcmp(o->wlr_output->name, buf + 11)) { wlr_output_destroy(o->wlr_output); break; }
	}
	else if (!strncmp(buf, "endsession ", 11)) endsession_start(s, buf + 11);   /* Log Off / Restart / Shut Down (tools/wayhorn-endsession) */
	else if (!strncmp(buf, "keyboard reload", 15)) input_keyboard_reload(s);   /* Keyboard Properties: repeat delay and rate */
	else if (!strncmp(buf, "shell sync", 10)) shell_sync(s);        /* Display Settings changed the main monitor */
	else if (!strncmp(buf, "style reload", 12)) { ws_rebuild(); shell_restart(s); }
	else if (!strncmp(buf, "windows", 7)) {   /* dev: write "app_id x y width height" for every window to $XDG_RUNTIME_DIR/wayhorn-windows.txt (frame box, layout coordinates) */
		const char *rt = getenv("XDG_RUNTIME_DIR"); char path[600]; snprintf(path, sizeof path, "%s/wayhorn-windows.txt", rt ? rt : "/tmp");
		FILE *wf = fopen(path, "w");
		if (wf) { struct wh_view *wv; wl_list_for_each(wv, &s->views, link) { if (!wv->tree) continue; int lx, ly; wlr_scene_node_coords(&wv->tree->node, &lx, &ly); fprintf(wf, "%s %d %d %d %d\n", view_app_id(wv) ? view_app_id(wv) : "?", lx, ly, wv->width, wv->height); } fclose(wf); }
	}
	else if (!strncmp(buf, "fullscreen", 10)) { struct wh_view *fv = view_focused(s); if (fv) view_set_fullscreen(fv, !fv->fullscreen); }   /* dev: toggle fullscreen on the focused window */
	else if (!strncmp(buf, "endtask force", 13)) view_endtask(s, true);
	else if (!strncmp(buf, "endtask finish", 14)) view_endtask(s, false);
	else if (!strncmp(buf, "cursor reload", 13)) input_cursor_reload(s);
	else if (!strncmp(buf, "input reload", 12)) inputdev_reload();
	else if (!strncmp(buf, "layout next", 11)) input_layout_next(s);
	else if (sscanf(buf, "ptr %lf %lf", &x, &y) == 2) input_dev_motion(s, x, y);
	else if (sscanf(buf, "btn %d", &idx) == 1) input_dev_button(s, idx != 0, 0x110);
	else if (sscanf(buf, "axis %lf", &x) == 1) input_dev_axis(s, x);
	else if (sscanf(buf, "rbtn %d", &idx) == 1) input_dev_button(s, idx != 0, 0x111);
	else if (sscanf(buf, "key %d %d", &idx, &side) == 2) input_dev_key(s, (uint32_t)idx, side != 0);
	else if (sscanf(buf, "tdown %d %lf %lf", &idx, &x, &y) == 3) inputdev_dev_touch(s, 0, idx, x, y);
	else if (sscanf(buf, "tmove %d %lf %lf", &idx, &x, &y) == 3) inputdev_dev_touch(s, 1, idx, x, y);
	else if (sscanf(buf, "tup %d", &idx) == 1) inputdev_dev_touch(s, 2, idx, 0, 0);
	else if (sscanf(buf, "swipe begin %d", &idx) == 1) inputdev_dev_swipe(s, 0, idx, 0, 0);
	else if (sscanf(buf, "swipe move %lf %lf", &x, &y) == 2) inputdev_dev_swipe(s, 1, 0, x, y);
	else if (!strncmp(buf, "swipe end", 9)) inputdev_dev_swipe(s, 2, 0, 0, 0);
	else if (sscanf(buf, "ckey %d %d", &idx, &side) == 2) input_dev_ckey(s, (uint32_t)idx, side != 0);
	return 0;
}

void thumb_init(struct wh_server *s) { T.s = s; }

/* Listen for the shell's datagrams. Called once $WAYLAND_DISPLAY is ours: the socket is named after the display,
 * so a second compositor (a nested or headless test) can never take over a running session's socket. */
void thumb_listen(struct wh_server *s) {
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	snprintf(addr.sun_path, sizeof addr.sun_path, "%s/wayhorn-compositor.%s.sock", rt ? rt : "/tmp", disp ? disp : "0");
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) return;
	unlink(addr.sun_path);
	if (bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0) { close(fd); return; }
	wl_event_loop_add_fd(wl_display_get_event_loop(s->display), fd, WL_EVENT_READABLE, on_socket, s);
}

/* a word to the main taskbar ("num 3": Mod+3 was pressed) */
void taskbar_send(const char *msg) {
	static int fd = -1;
	if (fd < 0) fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	if (fd < 0 || !disp) return;
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	snprintf(addr.sun_path, sizeof addr.sun_path, "%s/wayhorn-taskbar.%s.sock", rt ? rt : "/tmp", disp);
	(void)!sendto(fd, msg, strlen(msg), 0, (struct sockaddr *)&addr, sizeof addr);
}
