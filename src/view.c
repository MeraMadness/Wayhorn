#define _GNU_SOURCE       /* syscall() */
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <strings.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <stdio.h>
#include <math.h>
#include <time.h>

#include <drm_fourcc.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/pass.h>
#include <wlr/util/transform.h>

#include "wayhorn.h"
#include "../shell/ui.h"
bool g_lh_header;                                        /* a Longhorn style: Explorer's glass row is the build's 52 px header */
bool g_lh_style;                                         /* a Longhorn style (its Start button): the Sidebar runs the screen's height */

/* Premultiplied RGBA. Vista-ish translucent sky-blue glass. */
/* Vista's default glass, fitted against a real Vista (see tools/): the blurred desktop (sigma about 3 px) under a faint tint of its default colour
 * (116,184,252) at 13 %; an unfocused window is the same, greyer. Premultiplied. */
static float GLASS_ACTIVE[4]   = {0.455f * 0.13f, 0.722f * 0.13f, 0.988f * 0.13f, 0.13f};
static float GLASS_INACTIVE[4] = {0.68f * 0.12f, 0.74f * 0.12f, 0.82f * 0.12f, 0.12f};
static const float SHADOW_COLOR[4]   = {0.0f, 0.0f, 0.0f, 0.55f};
static const float INNER_LINE[4]     = {0.04f, 0.07f, 0.11f, 0.85f};
static const float EDGE_DARK[4]      = {0.07f, 0.09f, 0.15f, 0.90f};      /* the window's outermost line, as Vista's (measured in the VM) */
static const float EDGE_LIGHT[4]     = {0.85f, 0.87f, 0.90f, 0.90f};      /* the light line just inside it */
static const float INNER_HI[4]       = {0.68f, 0.71f, 0.74f, 0.95f};      /* the light line beside the client area */

#define SHADOW_SIGMA 14

static void view_set_focused_visual(struct wh_view *view, bool focused);
float g_blur = 1.0f, g_sblur = 1.0f;   /* Window Color and Appearance > Blur: strength of the blur behind window frames / the sidebar pane */
bool g_basic;
int g_scheme;                         /* Appearance Settings > Color scheme (SCHEME_*) */
float g_refl = 0.75f;                 /* Window Color and Appearance > Glass texture: strength of the reflection streaks */

/* peek 0..1 is Aero Peek (content hidden, a faint frame stays); above 1 the window is fully invisible but still running (Flip 3D shows its card instead) */
static float frame_opacity(const struct wh_view *view) { return view->peek > 1.0 ? 0.0f : 1.0f - 0.72f * (float)view->peek; }
static float content_opacity(const struct wh_view *view) { return view->peek >= 1.0 ? 0.0f : 1.0f - (float)view->peek; }

static void glass_apply_color(struct wh_view *view) {
	const float *base = view->focused ? GLASS_ACTIVE : GLASS_INACTIVE;
	float f = frame_opacity(view);
	float col[4] = { base[0] * f, base[1] * f, base[2] * f, base[3] * f };
	wlr_scene_rect_set_color(view->glass, col);
	if (view->blur) wlr_scene_blur_set_alpha(view->blur, g_blur);
}

static void set_buffers_opacity(struct wlr_scene_node *node, float op) {
	if (node->type == WLR_SCENE_NODE_BUFFER) wlr_scene_buffer_set_opacity(wlr_scene_buffer_from_node(node), op);
	else if (node->type == WLR_SCENE_NODE_TREE) {
		struct wlr_scene_node *c;
		wl_list_for_each(c, &wlr_scene_tree_from_node(node)->children, link) set_buffers_opacity(c, op);
	}
}

/* A client commit resets its buffers' opacity, so peeked windows get theirs re-applied
 * right before every frame (see output_frame). */
/* The reflection is a screen-sized texture: each window shows the part of it that lies under its frame, so it stays put
 * while windows move over it, as in Aero. Called every frame (see output_frame), so it follows drags and animations. */
void view_update_reflection(struct wh_view *view) {
	if (!view->tree || !view->refl || view->fullscreen || !view->tree->node.enabled) return;
	int w = (view->fw_ov ? view->fw_ov : view->width) + 2 * FRAME_BORDER, h = (view->fh_ov ? view->fh_ov : view->height) + FRAME_TITLE + FRAME_BORDER;
	int lx, ly;
	wlr_scene_node_coords(&view->tree->node, &lx, &ly);
	glass_reflection_place(view->server, view->refl, lx, ly, w, h, (view->focused ? 1.0f : 0.6f) * frame_opacity(view) * g_refl);
}

/* the screen-fixed reflection streaks over any glass rect at (lx, ly) w x h (layout coordinates); refl sits in a tree at (lx, ly) */
void glass_reflection_place(struct wh_server *s, struct wlr_scene_buffer *refl, int lx, int ly, int w, int h, float opacity) {
	struct wlr_output *wo = wlr_output_layout_output_at(s->output_layout, lx + w / 2.0, ly + h / 2.0);
	struct wlr_box ob = { 0, 0, 1720, 720 };
	if (wo) wlr_output_layout_get_box(s->output_layout, wo, &ob);
	if (ob.width < 1 || ob.height < 1) return;
	double sx = 1720.0 / ob.width, sy = 720.0 / ob.height;
	struct wlr_fbox src = { (lx - ob.x) * sx, (ly - ob.y) * sy, w * sx, h * sy };
	if (src.x < 0) { src.width += src.x; src.x = 0; } if (src.y < 0) { src.height += src.y; src.y = 0; }
	if (src.x + src.width > 1720) src.width = 1720 - src.x; if (src.y + src.height > 720) src.height = 720 - src.y;
	if (src.width < 1 || src.height < 1) { wlr_scene_node_set_enabled(&refl->node, false); return; }
	wlr_scene_node_set_enabled(&refl->node, true);
	wlr_scene_buffer_set_source_box(refl, &src);
	wlr_scene_buffer_set_dest_size(refl, (int)(src.width / sx), (int)(src.height / sy));
	wlr_scene_node_set_position(&refl->node, (int)(src.x / sx) - (lx - ob.x), (int)(src.y / sy) - (ly - ob.y));
	wlr_scene_buffer_set_opacity(refl, opacity);
}

/* the active window's glass, for other glass surfaces of the compositor (Alt+Tab): tint, outline colours, texture strength */
void glass_style(float tint[4], float dark[4], float light[4], float *texture, float *blur) {
	if (tint) memcpy(tint, GLASS_ACTIVE, sizeof GLASS_ACTIVE);
	if (dark) memcpy(dark, EDGE_DARK, sizeof EDGE_DARK);
	if (light) memcpy(light, EDGE_LIGHT, sizeof EDGE_LIGHT);
	if (texture) *texture = g_refl;
	if (blur) *blur = g_blur;
}

/* one rounded corner of the outline: the top ones have Vista's larger radius */
static void view_make_corner(struct wh_view *view, int i) {
	struct wlr_buffer *b = frame_corner_buffer(i, i < 2 ? FRAME_RADIUS : FRAME_RADIUS_BOT, EDGE_DARK, EDGE_LIGHT);
	view->corner[i] = wlr_scene_buffer_create(view->tree, b);
	if (b) wlr_buffer_drop(b);
}

void view_apply_content_opacity(struct wh_view *view) {
	if (view->peek > 0.001 && view->content) set_buffers_opacity(&view->content->node, content_opacity(view));
}

/* Aero Peek: the window's content fades out and its frame turns into faint glass */
void view_apply_peek(struct wh_view *view) {
	if (!view->tree) return;
	float f = frame_opacity(view), c = content_opacity(view);
	/* behind Flip 3D nothing of the window shows, but a blur, shadow or glass of opacity 0 costs the card as much as a visible one */
	bool hide = f <= 0;
	if (hide) {
		wlr_scene_node_set_enabled(&view->blur->node, false); wlr_scene_node_set_enabled(&view->shadow->node, false);
		wlr_scene_node_set_enabled(&view->glass->node, false); wlr_scene_node_set_enabled(&view->refl->node, false);
		view->peek_hid = true;
	} else if (view->peek_hid) { view->peek_hid = false; view_frame_update(view); }     /* back as the frame wants them */
	glass_apply_color(view);
	wlr_scene_blur_set_alpha(view->blur, f * g_blur);
	float sh[4] = { SHADOW_COLOR[0] * f, SHADOW_COLOR[1] * f, SHADOW_COLOR[2] * f, SHADOW_COLOR[3] * f };
	wlr_scene_shadow_set_color(view->shadow, sh);
	float il[4] = { INNER_LINE[0] * f, INNER_LINE[1] * f, INNER_LINE[2] * f, INNER_LINE[3] * f };
	for (int i = 0; i < 4; i++) wlr_scene_rect_set_color(view->inner[i], il);
	float eh[4] = { EDGE_LIGHT[0] * f, EDGE_LIGHT[1] * f, EDGE_LIGHT[2] * f, EDGE_LIGHT[3] * f }, ih[4] = { INNER_HI[0] * f, INNER_HI[1] * f, INNER_HI[2] * f, INNER_HI[3] * f };
	float ed[4] = { EDGE_DARK[0] * f, EDGE_DARK[1] * f, EDGE_DARK[2] * f, EDGE_DARK[3] * f };
	for (int i = 0; i < 4; i++) { wlr_scene_rect_set_color(view->edge[i], ed); wlr_scene_rect_set_color(view->edge_hi[i], eh); wlr_scene_rect_set_color(view->inner_hi[i], ih); }
	for (int i = 0; i < 4; i++) wlr_scene_buffer_set_opacity(view->corner[i], f);
	wlr_scene_buffer_set_opacity(view->title_buf, f);
	for (int i = 0; i < 3; i++) wlr_scene_buffer_set_opacity(view->btn[i], f);
	if (view->content) set_buffers_opacity(&view->content->node, c);
}

/* ---- window snapshots (taskbar thumbnails, Flip 3D) ----
 * A window is often several surfaces: Firefox, Chrome and anything GTK/Qt with embedded content draw the page into a
 * subsurface of a mostly empty main surface, so the main surface's buffer alone is a blank or wrong picture. The
 * snapshot draws every surface of the window, clipped to its window geometry, into one buffer. */

struct snap_ctx {
	struct wlr_render_pass *pass;
	int ox, oy;                    /* the geometry origin, in main-surface coordinates */
};

static void snap_draw_surface(struct wlr_surface *surface, int sx, int sy, void *data) {
	struct snap_ctx *c = data;
	struct wlr_texture *tex = wlr_surface_get_texture(surface);
	if (!tex) return;
	struct wlr_fbox src;
	wlr_surface_get_buffer_source_box(surface, &src);
	struct wlr_render_texture_options o = {
		.texture = tex,
		.src_box = src,
		.dst_box = { sx - c->ox, sy - c->oy, surface->current.width, surface->current.height },
		.transform = wlr_output_transform_invert(surface->current.transform),
	};
	wlr_render_pass_add_texture(c->pass, &o);
}

/* the caller owns the returned buffer (wlr_buffer_drop); NULL if the window has nothing to show yet */
struct wlr_buffer *view_snapshot(struct wh_view *v, int *ow, int *oh) {
	struct wlr_surface *root = view_surface(v);
	if (!root || !root->buffer) return NULL;
	struct wlr_box geo = view_geometry(v);
	if (geo.width < 1 || geo.height < 1) return NULL;
	struct wh_server *s = v->server;
	struct wlr_drm_format_set fset = {0};
	wlr_drm_format_set_add(&fset, DRM_FORMAT_ARGB8888, DRM_FORMAT_MOD_INVALID);
	const struct wlr_drm_format *fmt = wlr_drm_format_set_get(&fset, DRM_FORMAT_ARGB8888);
	struct wlr_buffer *buf = fmt ? wlr_allocator_create_buffer(s->allocator, geo.width, geo.height, fmt) : NULL;
	wlr_drm_format_set_finish(&fset);
	if (!buf) return NULL;
	struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(s->renderer, buf, NULL);
	if (!pass) { wlr_buffer_drop(buf); return NULL; }
	struct wlr_render_rect_options clear = {
		.box = { 0, 0, geo.width, geo.height }, .color = { 0, 0, 0, 0 }, .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
	};
	wlr_render_pass_add_rect(pass, &clear);
	struct snap_ctx c = { pass, geo.x, geo.y };
	wlr_surface_for_each_surface(root, snap_draw_surface, &c);
	if (!wlr_render_pass_submit(pass)) { wlr_buffer_drop(buf); return NULL; }
	if (ow) *ow = geo.width;
	if (oh) *oh = geo.height;
	return buf;
}

/* ---- Window Color and Appearance: ~/.config/wayhorn/appearance (hue= sat= bri= 0..1, intensity= 0..1,
 * transparency=0|1), written by wayhorn-personalize and re-read when it changes ---- */

static void hsv2rgb(double h, double s, double v, float *rgb) {
	h = h - floor(h);
	double r = v, g = v, b = v;
	if (s > 0) {
		double hh = h * 6; int i = (int)hh; double f = hh - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
		switch (i % 6) { case 0: r = v; g = t; b = p; break; case 1: r = q; g = v; b = p; break; case 2: r = p; g = v; b = t; break;
		case 3: r = p; g = q; b = v; break; case 4: r = t; g = p; b = v; break; default: r = v; g = p; b = q; }
	}
	rgb[0] = (float)r; rgb[1] = (float)g; rgb[2] = (float)b;
}

/* WAYHORN_GLASS="r g b a" (0..1) sets the built-in glass colour: for tuning the look against a real Vista */
static void glass_env(void) {
	const char *e = getenv("WAYHORN_GLASS"); float r, g, b, al;
	if (getenv("WAYHORN_REFL")) g_refl = (float)atof(getenv("WAYHORN_REFL"));
	if (e && sscanf(e, "%f %f %f %f", &r, &g, &b, &al) == 4) { GLASS_ACTIVE[0] = r * al; GLASS_ACTIVE[1] = g * al; GLASS_ACTIVE[2] = b * al; GLASS_ACTIVE[3] = al; GLASS_INACTIVE[0] = r * al * 0.9f; GLASS_INACTIVE[1] = g * al * 0.9f; GLASS_INACTIVE[2] = b * al * 0.9f; GLASS_INACTIVE[3] = al * 0.9f; }
}

/* the logon screen takes the look of the theme (tools/wayhorn-logon-look.sh): at log on and when the style changes, never from a test session */
static void logon_look(struct wh_server *s) {
	if (s->kiosk || (getenv("WLR_BACKENDS") && !getenv("WAYHORN_FACES_DIR"))) return;
	spawn("command -v wayhorn-logon-look >/dev/null 2>&1 && exec wayhorn-logon-look");
}

void glass_poll(struct wh_server *s) {
	static long long seen = -1;
	const char *home = getenv("HOME");
	char p[600], line[1100];
	struct stat st;
	snprintf(p, sizeof p, "%s/.config/wayhorn/appearance", home ? home : ".");
	long long m = stat(p, &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
	if (m == seen) return;
	bool first = seen < 0;
	seen = m;
	if (first) { glass_env(); logon_look(s); }
	if (first && !m) return;                    /* no file: the built-in Vista blue stays */
	if (!m) {                                   /* the file was removed while running: back to the built-in glass */
		static const float DA[4] = { 0.455f * 0.13f, 0.722f * 0.13f, 0.988f * 0.13f, 0.13f }, DI[4] = { 0.68f * 0.12f, 0.74f * 0.12f, 0.82f * 0.12f, 0.12f };
		memcpy(GLASS_ACTIVE, DA, sizeof DA); memcpy(GLASS_INACTIVE, DI, sizeof DI); g_refl = 0.75f; g_blur = g_sblur = 1.0f;
		logon_look(s);
		bool was = g_basic; g_basic = false;
		struct wh_view *w2; if (was) frame_rebuild_sheets(&s->views);
		wl_list_for_each(w2, &s->views, link) if (w2->glass) glass_apply_color(w2);
		return;
	}
	double h = 0.585, sa = 0.44, v = 0.89, inten = 0.4, wop = -1, refl = 0.75, blur = 1, sblur = 1;
	int transp = 1, scheme = -1, dark = 0;
	char vstyle[1024] = "";
	FILE *f = m ? fopen(p, "r") : NULL;
	if (f) {
		while (fgets(line, sizeof line, f)) {
			double x; int i;
			if (sscanf(line, "hue=%lf", &x) == 1) h = x;
			else if (sscanf(line, "sat=%lf", &x) == 1) sa = x;
			else if (sscanf(line, "bri=%lf", &x) == 1) v = x;
			else if (sscanf(line, "intensity=%lf", &x) == 1) inten = x;
			else if (sscanf(line, "transparency=%d", &i) == 1) transp = i;
			else if (sscanf(line, "opacity=%lf", &x) == 1) wop = x;
			else if (sscanf(line, "reflection=%lf", &x) == 1) refl = x;
			else if (sscanf(line, "blur=%lf", &x) == 1) blur = x;
			else if (sscanf(line, "sidebar_blur=%lf", &x) == 1) sblur = x;
			else if (sscanf(line, "dark=%d", &i) == 1) dark = i;
			else if (!strncmp(line, "visual_style=", 13)) { snprintf(vstyle, sizeof vstyle, "%s", line + 13); vstyle[strcspn(vstyle, "\r\n")] = 0; }
			else if (!strncmp(line, "scheme=", 7)) scheme = !strncmp(line + 7, "basic", 5) ? SCHEME_BASIC : !strncmp(line + 7, "standard", 8) ? SCHEME_STANDARD : !strncmp(line + 7, "classic", 7) ? SCHEME_CLASSIC : SCHEME_AERO;
		}
		fclose(f);
	}
	float c[3], ci[3];
	hsv2rgb(h, sa, v, c);
	hsv2rgb(h, sa * 0.2, 0.55 + 0.3 * v, ci);        /* an unfocused window is the same colour, washed out */
	double a = transp ? 0.25 + 0.75 * inten : 1.0;
	if (wop >= 0) a = wop < 0.02 ? 0.02 : wop > 1 ? 1 : wop;                 /* an explicit window opacity wins over the intensity */
	bool was_basic = g_basic; int was_scheme = g_scheme;
	g_scheme = scheme >= 0 ? scheme : SCHEME_AERO;           /* no scheme= (older settings): transparency off still meant Basic */
	g_basic = scheme >= 0 ? scheme == SCHEME_BASIC : !transp;
	if (g_basic && scheme < 0) {                                           /* Vista Basic: flat opaque frames in Basic's own blue, no reflection or blur */
		refl = 0; a = 1.0;
		c[0] = 186 / 255.f; c[1] = 210 / 255.f; c[2] = 234 / 255.f;
		ci[0] = 214 / 255.f; ci[1] = 224 / 255.f; ci[2] = 238 / 255.f;
	}
	g_refl = (float)(refl < 0 ? 0 : refl > 1 ? 1 : refl);
	g_blur = (float)(blur < 0 ? 0 : blur > 1 ? 1 : blur);
	g_sblur = (float)(sblur < 0 ? 0 : sblur > 1 ? 1 : sblur);
	for (int i = 0; i < 3; i++) { GLASS_ACTIVE[i] = c[i] * (float)a; GLASS_INACTIVE[i] = ci[i] * (float)(a * 0.9); }
	GLASS_ACTIVE[3] = (float)a; GLASS_INACTIVE[3] = (float)(a * 0.9);
	struct wh_view *w;
	bool style_changed = strcmp(vstyle, g_style_dir) != 0;
	{ /* a Longhorn style (it has build 4074's round Back): Explorer and Personalization draw the build's 52 px header, not
	   * Vista's 32 px glass row, unless dark mode or Classic is on (as shell/explorer.c decides) */
		char bp[1200]; snprintf(bp, sizeof bp, "%s/explorer/back.png", vstyle);
		const char *gt = getenv("GTK_THEME");
		bool dk = dark == 1 || (dark == 2 && gt && strstr(gt, ":dark"));
		bool lh = vstyle[0] && access(bp, R_OK) == 0 && g_scheme < SCHEME_STANDARD && !dk;
		if (lh != g_lh_header) { g_lh_header = lh; style_changed = true; }
		snprintf(bp, sizeof bp, "%s/taskbar/startbutton.png", vstyle);
		bool ls = vstyle[0] && access(bp, R_OK) == 0 && g_scheme < SCHEME_STANDARD;
		if (ls) {                                                     /* Beta 1 (5112) has the button but no Sidebar pane: Vista's Sidebar */
			char b1[1200], b2[1200]; snprintf(b1, sizeof b1, "%s/explorer/back.png", vstyle); snprintf(b2, sizeof b2, "%s/sidebar/background.png", vstyle);
			ls = access(b1, R_OK) == 0 || access(b2, R_OK) == 0;
		}
		if (ls != g_lh_style) { g_lh_style = ls; layers_arrange(s); }
	}
	if (!first && (was_scheme != g_scheme || strcmp(vstyle, g_style_dir))) logon_look(s);
	if (style_changed) { snprintf(g_style_dir, sizeof g_style_dir, "%s", vstyle); frame_style_reload(); }
	if (was_basic != g_basic || was_scheme != g_scheme || style_changed) frame_rebuild_sheets(&s->views);
	wl_list_for_each(w, &s->views, link) if (w->glass) glass_apply_color(w);
	if (was_scheme != g_scheme || style_changed) wl_list_for_each(w, &s->views, link) if (w->tree) view_frame_update(w);
	/* the programs draw the style too: a configure (same size) makes every open window redraw now, not at the next mouse move */
	static int was_dark = -1; bool dark_changed = was_dark >= 0 && was_dark != dark; was_dark = dark;
	if (was_scheme != g_scheme || style_changed || dark_changed)
		wl_list_for_each(w, &s->views, link) if (w->toplevel && w->toplevel->base->initialized) wlr_xdg_surface_schedule_configure(w->toplevel->base);
}

/* ---- a window is a Wayland toplevel or an X11 window: everything below works on either ---- */

struct wlr_surface *view_surface(const struct wh_view *v) {
	if (v->toplevel) return v->toplevel->base->surface;
	return v->xsurf ? v->xsurf->surface : NULL;
}

static const char *view_raw_title(const struct wh_view *v) {
	if (v->toplevel) return v->toplevel->title;
	return v->xsurf ? v->xsurf->title : NULL;
}

/* Firefox dressed as IE9 (tools/wayhorn-ie9, app_id wayhorn-ie9): its About dialog and its browser windows */
#define IE9_ABOUT_W 368
#define IE9_ABOUT_H 296
bool view_ie9_about(const struct wh_view *v) {
	const char *aid = view_app_id(v), *t = view_raw_title(v);
	return aid && !strcmp(aid, "wayhorn-ie9") && t && !strncmp(t, "About ", 6) && strstr(t, "Firefox");
}
bool view_ie9_browser(const struct wh_view *v) {
	const char *aid = view_app_id(v);
	return aid && !strcmp(aid, "wayhorn-ie9") && !view_ie9_about(v) && !(v->toplevel && v->toplevel->parent);
}

/* Firefox with a theme that draws a whole window frame of its own (Geckium, the AeroGlass Theme): ours would be a second one around it.
 * Nothing in the protocol says so, but the theme sits in the profile, and a running Firefox keeps its profile's .parentlock open. */
bool view_firefox_own_frame(const struct wh_view *v) {
	static const char *const ids[] = { "firefox", "firefox-bin", "firefox-esr", "org.mozilla.firefox", "librewolf", "waterfox", "floorp", "Navigator", "geckium" };
	static const char *const marks[] = { "JS/Geckium_titlebar.uc.js", "geckiumChrome.css", "Aero/Default.css" };
	const char *aid = view_app_id(v); bool ff = false; pid_t pid = 0;
	for (size_t i = 0; aid && i < sizeof ids / sizeof *ids; i++) ff |= !strcasecmp(aid, ids[i]);
	/* only browser windows have it: they refuse to become narrower than 450 pixels, while the bookmark library and the dialogs go far below */
	if (!ff || (v->toplevel ? v->toplevel->parent || v->toplevel->current.min_width < 400 : !v->xsurf || !v->xsurf->size_hints || v->xsurf->size_hints->min_width < 400)) return false;
	if (v->toplevel) wl_client_get_credentials(wl_resource_get_client(v->toplevel->resource), &pid, NULL, NULL);
	else if (v->xsurf) pid = v->xsurf->pid;
	char d[64]; snprintf(d, sizeof d, "/proc/%d/fd", (int)pid);
	DIR *dir = pid > 0 ? opendir(d) : NULL; struct dirent *e; bool own = false, found = false;
	while (dir && !found && (e = readdir(dir))) {
		char l[1100]; ssize_t n = readlinkat(dirfd(dir), e->d_name, l, sizeof l - 1);
		if (n <= 0) continue;
		l[n] = 0; char *b = strrchr(l, '/');
		if (!b || strcmp(b, "/.parentlock")) continue;
		found = true; *b = 0;
		for (size_t i = 0; i < sizeof marks / sizeof *marks; i++) { char p[1300]; snprintf(p, sizeof p, "%s/chrome/%s", l, marks[i]); own |= access(p, F_OK) == 0; }
	}
	if (dir) closedir(dir);
	return own;
}

/* the title as Vista shows it: Firefox's are renamed to IE9's ("Page — Mozilla Firefox" -> "Page - Windows Internet Explorer") */
const char *view_title(const struct wh_view *v) {
	const char *t = view_raw_title(v), *aid = view_app_id(v);
	if (!t || !aid || strcmp(aid, "wayhorn-ie9")) return t;
	static char ring[8][512]; static int next;
	char *out = ring[next++ & 7];
	if (view_ie9_about(v)) return "About Internet Explorer";
	const char *suffix = " \u2014 Mozilla Firefox", *bare = "Mozilla Firefox";
	size_t n = strlen(t), sl = strlen(suffix);
	if (!strcmp(t, bare)) return "Windows Internet Explorer";
	if (n > sl && !strcmp(t + n - sl, suffix)) {
		int page = (int)(n - sl);
		if (page == 7 && !strncmp(t, "New Tab", 7)) snprintf(out, 512, "Blank Page - Windows Internet Explorer");
		else snprintf(out, 512, "%.*s - Windows Internet Explorer", page, t);
		return out;
	}
	return t;
}

const char *view_app_id(const struct wh_view *v) {
	if (v->toplevel) return v->toplevel->app_id;
	return v->xsurf ? (v->xsurf->class ? v->xsurf->class : v->xsurf->instance) : NULL;
}

static struct wlr_box view_geometry_raw(const struct wh_view *v) {
	if (v->toplevel) return v->toplevel->base->geometry;
	struct wlr_surface *sf = v->xsurf ? v->xsurf->surface : NULL;
	if (sf && sf->current.width > 0) return (struct wlr_box){ 0, 0, sf->current.width, sf->current.height };
	return (struct wlr_box){ 0, 0, v->xsurf ? v->xsurf->width : 0, v->xsurf ? v->xsurf->height : 0 };
}
/* the "content" size every other part of the compositor works with. A window that draws its own frame fills the whole outer box, so its content,
 * as seen from here, is that box minus the margins our frame would have had: all the outer-box arithmetic (snapping, maximising, placing) stays as it is. */
struct wlr_box view_geometry(const struct wh_view *v) {
	struct wlr_box g = view_geometry_raw(v);
	if (view_nf(v)) { g.width -= 2 * FRAME_BORDER; g.height -= FRAME_TITLE + FRAME_BORDER; if (g.width < 1) g.width = 1; if (g.height < 1) g.height = 1; }
	if (view_ie9_about(v)) {    /* Firefox makes the window 28 px taller than IE9's About box and leaves them empty (black): the frame holds
	                             * only the 368 x 296 (asked for that size, Firefox takes the 28 px from the box itself) */
		if (g.width > IE9_ABOUT_W) g.width = IE9_ABOUT_W;
		if (g.height > IE9_ABOUT_H) g.height = IE9_ABOUT_H;
	}
	return g;
}

/* tell an X11 client where its content is (layout coordinates) and how big */
static void x_send_geometry(struct wh_view *v, int w, int h) {
	if (!v->xsurf || !v->tree) return;
	int x = v->tree->node.x + VOFF_X(v), y = v->tree->node.y + VOFF_Y(v);
	if (w > 0 && h > 0) { v->want_w = w; v->want_h = h; }          /* an explicit size is remembered... */
	if (w <= 0) w = v->want_w > 0 ? v->want_w : v->width > 0 ? v->width : 1;   /* ...and kept by the periodic position sync */
	if (h <= 0) h = v->want_h > 0 ? v->want_h : v->height > 0 ? v->height : 1;
	if (x == v->sent_x && y == v->sent_y && w == v->sent_w && h == v->sent_h) return;
	if (view_nf(v)) { w += 2 * FRAME_BORDER; h += FRAME_TITLE + FRAME_BORDER; }
	v->sent_x = x; v->sent_y = y; v->sent_w = w; v->sent_h = h;
	wlr_xwayland_surface_configure(v->xsurf, x, y, w, h);
}

/* What the program says about its sizes. A window with our frame never gets narrower than its caption buttons, or flatter than nothing */
void view_limits(struct wh_view *v, struct wlr_box *lo, struct wlr_box *hi) {
	*lo = *hi = (struct wlr_box){ 0 };
	if (v->toplevel) {
		const struct wlr_xdg_toplevel_state *c = &v->toplevel->current;
		lo->width = c->min_width; lo->height = c->min_height; hi->width = c->max_width; hi->height = c->max_height;
	} else if (v->xsurf && v->xsurf->size_hints) {
		const xcb_size_hints_t *h = v->xsurf->size_hints;
		if (h->flags & XCB_ICCCM_SIZE_HINT_P_MIN_SIZE) { lo->width = h->min_width; lo->height = h->min_height; }
		if (h->flags & XCB_ICCCM_SIZE_HINT_P_MAX_SIZE) { hi->width = h->max_width; hi->height = h->max_height; }
	}
	lo->width = MAX(lo->width, 120); lo->height = MAX(lo->height, 24);
	if (hi->width > 0) hi->width = MAX(hi->width, lo->width);
	if (hi->height > 0) hi->height = MAX(hi->height, lo->height);
}

void view_resize(struct wh_view *v, int w, int h) {
	if (v->toplevel) { if (view_nf(v) && w > 0 && h > 0) { w += 2 * FRAME_BORDER; h += FRAME_TITLE + FRAME_BORDER; } wlr_xdg_toplevel_set_size(v->toplevel, w, h); }
	else x_send_geometry(v, w, h);
}

void view_set_tiled(struct wh_view *v, uint32_t edges) {
	if (v->toplevel) wlr_xdg_toplevel_set_tiled(v->toplevel, edges);
}

void view_set_max_state(struct wh_view *v, bool maximized) {
	if (v->toplevel) wlr_xdg_toplevel_set_maximized(v->toplevel, maximized);
	else if (v->xsurf) wlr_xwayland_surface_set_maximized(v->xsurf, maximized, maximized);
}

void view_activate(struct wh_view *v, bool activated) {
	if (v->toplevel) wlr_xdg_toplevel_set_activated(v->toplevel, activated);
	else if (v->xsurf) wlr_xwayland_surface_activate(v->xsurf, activated);
}

void view_close(struct wh_view *v) {
	if (v->toplevel) wlr_xdg_toplevel_send_close(v->toplevel);
	else if (v->xsurf) wlr_xwayland_surface_close(v->xsurf);
}

/* Fullscreen (F11, video players, games): the content covers the whole output, above the taskbar */
void view_set_fullscreen(struct wh_view *v, bool fullscreen) {
	struct wh_server *s = v->server;
	if (v->fullscreen == fullscreen || !v->tree) return;
	anim_cancel(v);        /* a running open / slide animation would put the window back where it was when it ends */
	if (fullscreen) {
		struct wlr_output *wo = wlr_output_layout_output_at(s->output_layout,
			v->tree->node.x + (v->width + 2 * FRAME_BORDER) / 2.0, v->tree->node.y + FRAME_TITLE);
		struct wlr_box b;
		if (!wo) return;
		wlr_output_layout_get_box(s->output_layout, wo, &b);
		v->fs_restore = (struct wlr_box){ v->tree->node.x, v->tree->node.y, v->width, v->height };
		v->fullscreen = true;
		wlr_scene_node_reparent(&v->tree->node, s->layers[LAYER_OVERLAY]);
		wlr_scene_node_set_position(&v->tree->node, b.x - FRAME_BORDER, b.y - FRAME_TITLE);
		if (v->toplevel) wlr_xdg_toplevel_set_fullscreen(v->toplevel, true);
		else if (v->xsurf) wlr_xwayland_surface_set_fullscreen(v->xsurf, true);
		view_resize(v, b.width, b.height);
	} else {
		v->fullscreen = false;
		wlr_scene_node_reparent(&v->tree->node, s->layers[LAYER_WINDOWS]);
		struct wlr_box area;
		int rw = v->fs_restore.width, rh = v->fs_restore.height, rx = v->fs_restore.x, ry = v->fs_restore.y;
		if (usable_area_at(s, rx + 20, ry + FRAME_TITLE + 20, &area)) {
			/* a game that thought it was fullscreen comes back 80 px smaller than the screen; a maximized or snapped window comes back exactly as it was */
			int slack = (v->maximized || v->snapped) ? 0 : 80;
			if (rw > area.width - 2 * FRAME_BORDER - slack) rw = area.width - 2 * FRAME_BORDER - slack;
			if (rh > area.height - FRAME_TITLE - FRAME_BORDER - slack) rh = area.height - FRAME_TITLE - FRAME_BORDER - slack;
			if (rx < area.x) rx = area.x;
			if (ry < area.y) ry = area.y;
		}
		wlr_scene_node_set_position(&v->tree->node, rx, ry);
		if (v->toplevel) wlr_xdg_toplevel_set_fullscreen(v->toplevel, false);
		else if (v->xsurf) wlr_xwayland_surface_set_fullscreen(v->xsurf, false);
		view_resize(v, rw, rh);
		view_frame_update(v);
	}
	view_frame_update(v);
	wm_raise_topmost(s);                    /* always-on-top windows go over a fullscreen one, and back under the flyouts after it */
	wm_retile(s);
}

void view_unsnap(struct wh_view *view) {
	if (!view->snapped || !view->tree) return;
	anim_slide_end(view);
	int ox = view->tree->node.x, oy = view->tree->node.y, ow = view->width, oh = view->height;
	wlr_scene_node_set_position(&view->tree->node, view->restore.x, view->restore.y);
	view_resize(view, view->restore.width, view->restore.height);
	view_set_tiled(view, 0);
	view->snapped = 0;
	anim_slide(view, ox, oy, ow, oh, view->restore.width, view->restore.height);
}

struct wh_view *view_focused(struct wh_server *s) {
	struct wh_view *v;
	wl_list_for_each(v, &s->views, link) if (!v->minimized && wm_visible(v)) return v;
	return NULL;
}

/* Aero Snap: tile the window. side: 1 left half, 2 right half, 4..7 = top-left, top-right,
 * bottom-left, bottom-right quarter */
void view_snap(struct wh_view *view, int side) {
	struct wh_server *s = view->server;
	struct wlr_box area, b;
	if (!view->tree) return;
	int cx = view->tree->node.x + (view->width + 2 * FRAME_BORDER) / 2, cy = view->tree->node.y + FRAME_TITLE;
	if (!usable_area_at(s, cx, cy, &area)) return;
	anim_slide_end(view);
	int ox = view->tree->node.x, oy = view->tree->node.y, ow = view->width, oh = view->height;
	if (!view->maximized && !view->snapped)
		view->restore = (struct wlr_box){ view->tree->node.x, view->tree->node.y, view->width, view->height };
	if (view->maximized) { view->maximized = false; if (view->btn[0]) view_update_buttons(view); view_set_max_state(view, false); }
	snap_box(area, side, &b);
	wlr_scene_node_set_position(&view->tree->node, b.x, b.y);
	view_resize(view, b.width - 2 * FRAME_BORDER, b.height - FRAME_TITLE - FRAME_BORDER);
	uint32_t edges = 0;
	switch (side) {
	case 1: edges = WLR_EDGE_LEFT | WLR_EDGE_TOP | WLR_EDGE_BOTTOM; break;
	case 2: edges = WLR_EDGE_RIGHT | WLR_EDGE_TOP | WLR_EDGE_BOTTOM; break;
	case 4: edges = WLR_EDGE_LEFT | WLR_EDGE_TOP; break;
	case 5: edges = WLR_EDGE_RIGHT | WLR_EDGE_TOP; break;
	case 6: edges = WLR_EDGE_LEFT | WLR_EDGE_BOTTOM; break;
	case 7: edges = WLR_EDGE_RIGHT | WLR_EDGE_BOTTOM; break;
	}
	view_set_tiled(view, edges);
	view->snapped = side;
	anim_slide(view, ox, oy, ow, oh, b.width - 2 * FRAME_BORDER, b.height - FRAME_TITLE - FRAME_BORDER);
}


bool view_is_fixed(struct wh_view *view) {
	if (view_ie9_about(view)) return true;   /* IE9's About box: a close button only, no resizing */
	if (!view->toplevel) { /* X11: WM_NORMAL_HINTS min == max */
		xcb_size_hints_t *h = view->xsurf ? view->xsurf->size_hints : NULL;
		return h && h->min_width > 0 && h->min_width == h->max_width && h->min_height > 0 && h->min_height == h->max_height;
	}
	struct wlr_xdg_toplevel_state *st = &view->toplevel->current;
	return st->min_width > 0 && st->min_width == st->max_width && st->min_height > 0 && st->min_height == st->max_height;
}

/* Vista's copy box keeps its three buttons: it can be minimized, its Maximize is greyed */
static bool view_is_progress(struct wh_view *view) { const char *a = view_app_id(view); return a && !strcmp(a, "wayhorn-progress"); }

void view_set_noframe(struct wh_view *v, bool on) {
	if (v->noframe == on) return;
	v->noframe = on;
	if (!v->tree) return;
	if (v->width > 0 && v->height > 0) view_resize(v, v->width, v->height);   /* the client now fills the outer box: ask for the size that makes it so */
	view_frame_update(v);
}

static void frame_update_impl(struct wh_view *view) {
	int w = view->width + 2 * FRAME_BORDER;
	int h = view->height + FRAME_TITLE + FRAME_BORDER;

	wlr_scene_node_set_position(&view->content->node, VOFF_X(view), VOFF_Y(view));
	wlr_scene_rect_set_size(view->glass, w, h);
	wlr_scene_blur_set_size(view->blur, w, h);
	wlr_scene_shadow_set_size(view->shadow, w + 2 * SHADOW_SIGMA, h + 2 * SHADOW_SIGMA);
	/* radii are clamped to the node size, so (re)apply them after sizing */
	wlr_scene_rect_set_corner_radii(view->glass, FRAME_RADII);   /* rounder at the top than at the bottom, as Vista's */
	wlr_scene_blur_set_corner_radii(view->blur, FRAME_RADII);
	wlr_scene_shadow_set_corner_radius(view->shadow, FRAME_RADIUS);
	wlr_scene_node_set_position(&view->shadow->node, -SHADOW_SIGMA, -SHADOW_SIGMA + 4);
	/* the shadow belongs outside the window: behind the glass it would darken what shows through (Vista's DWM shadow is outside only) */
	wlr_scene_shadow_set_clipped_region(view->shadow, (struct clipped_region){ .area = { SHADOW_SIGMA, SHADOW_SIGMA - 4, w, h }, .corners = FRAME_RADII });

	{ int bx[3], by, bw[3], bh; frame_button_layout(w, bx, &by, bw, &bh);
	  for (int i = 0; i < 3; i++) wlr_scene_node_set_position(&view->btn[i]->node, bx[i], by); }
	bool fixed = view_is_fixed(view);   /* a fixed-size window only has a close button, like a Vista dialog */
	bool prog = view_is_progress(view);
	wlr_scene_node_set_enabled(&view->btn[0]->node, !fixed || prog);
	wlr_scene_node_set_enabled(&view->btn[1]->node, !fixed || prog);

	/* 1px dark line framing the client area */
	int cx = FRAME_BORDER - 1, cy = FRAME_TITLE - 1;
	int cw = view->width + 2, ch = view->height + 2;
	{ /* Explorer-style windows (Personalization, Ease of Access): the address bar row belongs to the glass, so the client
	   * edge starts below it, as in Vista */
		const char *aid = view_app_id(view);
		int gt = g_lh_header ? 52 : 32;                              /* a Longhorn style: the build's 52 px header is the glass */
		int said = protocols_glass_top(view_surface(view));          /* the program said it (wayhorn-glass-v1): that, and no rule */
		if (said >= 0) { cy += said; ch -= said; }
		else if (aid && ((!strcmp(aid, "wayhorn-personalize") && view->width > 700) || (!strcmp(aid, "wayhorn-explorer") || !strcmp(aid, "wayhorn-welcome") || !strcmp(aid, "wayhorn-games") || !strcmp(aid, "wayhorn-memento") || !strcmp(aid, "wayhorn-controlpanel")))) { cy += gt; ch -= gt; }
		if (aid && !strcmp(aid, "wayhorn-wizard")) { cy += 40; ch -= 40; }   /* Aero wizards (Burn to Disc): a 40 px glass header under the caption */
		if (view_ie9_browser(view)) { cy += 35; ch -= 35; }      /* Firefox dressed as IE9 (shell/ie9): its 35 px row is on the glass */
	}
	wlr_scene_rect_set_size(view->inner[0], cw, 1);
	wlr_scene_node_set_position(&view->inner[0]->node, cx, cy);
	wlr_scene_rect_set_size(view->inner[1], cw, 1);
	wlr_scene_node_set_position(&view->inner[1]->node, cx, cy + ch - 1);
	wlr_scene_rect_set_size(view->inner[2], 1, ch);
	wlr_scene_node_set_position(&view->inner[2]->node, cx, cy);
	wlr_scene_rect_set_size(view->inner[3], 1, ch);
	wlr_scene_node_set_position(&view->inner[3]->node, cx + cw - 1, cy);
	{ /* the light line just outside the dark one, and the light outline of the whole window (not through the rounded corners) */
		int hx = cx - 1, hy = cy - 1, hw = cw + 2, hh = ch + 2, R = FRAME_RADIUS, Rb = FRAME_RADIUS_BOT;
		wlr_scene_rect_set_size(view->inner_hi[0], hw, 1); wlr_scene_node_set_position(&view->inner_hi[0]->node, hx, hy);
		wlr_scene_rect_set_size(view->inner_hi[1], hw, 1); wlr_scene_node_set_position(&view->inner_hi[1]->node, hx, hy + hh - 1);
		wlr_scene_rect_set_size(view->inner_hi[2], 1, hh); wlr_scene_node_set_position(&view->inner_hi[2]->node, hx, hy);
		wlr_scene_rect_set_size(view->inner_hi[3], 1, hh); wlr_scene_node_set_position(&view->inner_hi[3]->node, hx + hw - 1, hy);
		/* Vista's outline: a dark line on the outermost pixel and a light one inside it, the corners drawn as arcs */
		wlr_scene_rect_set_size(view->edge[0], w - 2 * R, 1); wlr_scene_node_set_position(&view->edge[0]->node, R, 0);
		wlr_scene_rect_set_size(view->edge[1], w - 2 * Rb, 1); wlr_scene_node_set_position(&view->edge[1]->node, Rb, h - 1);
		wlr_scene_rect_set_size(view->edge[2], 1, h - R - Rb); wlr_scene_node_set_position(&view->edge[2]->node, 0, R);
		wlr_scene_rect_set_size(view->edge[3], 1, h - R - Rb); wlr_scene_node_set_position(&view->edge[3]->node, w - 1, R);
		wlr_scene_rect_set_size(view->edge_hi[0], w - 2 * R, 1); wlr_scene_node_set_position(&view->edge_hi[0]->node, R, 1);
		wlr_scene_rect_set_size(view->edge_hi[1], w - 2 * Rb, 1); wlr_scene_node_set_position(&view->edge_hi[1]->node, Rb, h - 2);
		wlr_scene_rect_set_size(view->edge_hi[2], 1, h - R - Rb); wlr_scene_node_set_position(&view->edge_hi[2]->node, 1, R);
		wlr_scene_rect_set_size(view->edge_hi[3], 1, h - R - Rb); wlr_scene_node_set_position(&view->edge_hi[3]->node, w - 2, R);
		wlr_scene_node_set_position(&view->corner[0]->node, 0, 0);
		wlr_scene_node_set_position(&view->corner[1]->node, w - R, 0);
		wlr_scene_node_set_position(&view->corner[2]->node, 0, h - Rb);
		wlr_scene_node_set_position(&view->corner[3]->node, w - Rb, h - Rb);
	}
	view_update_reflection(view);

	if (view->fullscreen || view_nf(view)) { /* the content fills the output (or the client draws its own frame): none of ours */
		bool behind = view->own_glass && !view->fullscreen && g_scheme == SCHEME_AERO;   /* its frame is see-through: the glass goes behind it */
		wlr_scene_node_set_enabled(&view->shadow->node, behind);
		wlr_scene_node_set_enabled(&view->blur->node, behind);
		wlr_scene_node_set_enabled(&view->glass->node, behind);
		if (behind) glass_apply_color(view);
		wlr_scene_node_set_enabled(&view->title_buf->node, false);
		for (int i = 0; i < 3; i++) wlr_scene_node_set_enabled(&view->btn[i]->node, false);
		for (int i = 0; i < 4; i++) { wlr_scene_node_set_enabled(&view->inner[i]->node, false); wlr_scene_node_set_enabled(&view->inner_hi[i]->node, false); wlr_scene_node_set_enabled(&view->edge[i]->node, false);
			wlr_scene_node_set_enabled(&view->edge_hi[i]->node, false); wlr_scene_node_set_enabled(&view->corner[i]->node, false); }
		wlr_scene_node_set_enabled(&view->refl->node, false);
		return;
	}
	bool skinned = g_scheme != SCHEME_AERO;                  /* Basic / Classic: one opaque picture, no glass, blur or shadow */
	wlr_scene_node_set_enabled(&view->shadow->node, !skinned);
	wlr_scene_node_set_enabled(&view->blur->node, !skinned);
	wlr_scene_node_set_enabled(&view->glass->node, !skinned);
	wlr_scene_node_set_enabled(&view->title_buf->node, true);
	wlr_scene_node_set_enabled(&view->btn[2]->node, true);
	for (int i = 0; i < 4; i++) { wlr_scene_node_set_enabled(&view->inner[i]->node, !skinned); wlr_scene_node_set_enabled(&view->inner_hi[i]->node, !skinned); wlr_scene_node_set_enabled(&view->edge[i]->node, !skinned);
		wlr_scene_node_set_enabled(&view->edge_hi[i]->node, !skinned); wlr_scene_node_set_enabled(&view->corner[i]->node, !skinned); }
	if (skinned) {
		if (!view->skin) { view->skin = wlr_scene_buffer_create(view->tree, NULL); wlr_scene_node_place_above(&view->skin->node, &view->glass->node); }
		struct wlr_buffer *b = frame_skin_buffer(w, h, view->focused);
		wlr_scene_buffer_set_buffer(view->skin, b); wlr_buffer_drop(b);
		wlr_scene_node_set_enabled(&view->skin->node, true);
		wlr_scene_node_set_enabled(&view->refl->node, false);
	} else if (view->skin) wlr_scene_node_set_enabled(&view->skin->node, false);
	wlr_scene_node_set_enabled(&view->refl->node, true);

	glass_apply_color(view);
	frame_title_update(view);
	{ /* the Gadget Gallery is pure glass in Vista: no title text, no icon, no line around the client area */
		const char *aid = view_app_id(view);
		if (aid && !(g_frame_titles && g_scheme == SCHEME_BASIC && strcmp(aid, "wayhorn-wizard") && !view_ie9_browser(view)) && ((!strcmp(aid, "wayhorn-personalize") && view->width > 700) || (!strcmp(aid, "wayhorn-explorer") || !strcmp(aid, "wayhorn-welcome") || !strcmp(aid, "wayhorn-games") || !strcmp(aid, "wayhorn-memento") || !strcmp(aid, "wayhorn-controlpanel") || !strcmp(aid, "wayhorn-wizard") || view_ie9_browser(view)))) {      /* Vista draws no title text there (a wizard's is in its header; IE9 has none) */
			wlr_scene_node_set_enabled(&view->title_buf->node, false);
		}
		if (aid && !strcmp(aid, "wayhorn-gadgets")) {
			wlr_scene_node_set_enabled(&view->title_buf->node, false);
			for (int i = 0; i < 4; i++) { wlr_scene_node_set_enabled(&view->inner[i]->node, false); wlr_scene_node_set_enabled(&view->inner_hi[i]->node, false); }
		}
	}
	if (view->peek > 0) view_apply_peek(view);
}

/* during a resize animation the frame is drawn at the animated size instead of the client's */
void view_frame_update(struct wh_view *view) {
	int ow = view->width, oh = view->height;
	if (view->fw_ov > 0) { view->width = view->fw_ov; view->height = view->fh_ov; }
	frame_update_impl(view);
	view->width = ow; view->height = oh;
}

void view_update_buttons(struct wh_view *view) {
	struct wh_server *s = view->server;
	static const enum wh_hit hits[3] = { HIT_MIN, HIT_MAX, HIT_CLOSE };
	for (int i = 0; i < 3; i++) {
		int state = 0;
		if (s->press_view == view && s->press_hit == hits[i]) state = 2;
		else if (s->hover_view == view && s->hover_hit == hits[i]) state = 1;
		else if (!view->focused || (i == 1 && view_is_progress(view))) state = 3;
		if (i == 1 && view->maximized) state += 4;
		frame_button_set_state(view->btn[i], i, state);
	}
}

/* is this window still one the compositor manages? (a pointer kept across an event can outlive the window that owned it) */
static bool view_alive(struct wh_server *s, const struct wh_view *v) {
	struct wh_view *it;
	wl_list_for_each(it, &s->views, link) if (it == v) return true;
	return false;
}

void view_set_hover(struct wh_server *s, struct wh_view *view, enum wh_hit hit) {
	if (s->hover_view == view && s->hover_hit == hit) return;
	struct wh_view *old = s->hover_view;
	if (old && !view_alive(s, old)) old = NULL;           /* it was destroyed without telling us: never touch it */
	if (view && !view_alive(s, view)) view = NULL;
	s->hover_view = view;
	s->hover_hit = hit;
	if (old && old != view) view_update_buttons(old);
	if (view) view_update_buttons(view);
}

void view_set_maximized(struct wh_view *view, bool maximized) {
	struct wh_server *s = view->server;
	if (view->maximized == maximized) return;
	anim_slide_end(view);
	int ox = view->tree->node.x, oy = view->tree->node.y, ow = view->width, oh = view->height;
	int tw = view->restore.width, th = view->restore.height;
	if (maximized) {
		struct wlr_box area;
		int cx = view->tree->node.x + (view->width + 2 * FRAME_BORDER) / 2;
		int cy = view->tree->node.y + FRAME_TITLE;
		if (!usable_area_at(s, cx, cy, &area)) return;
		if (!view->snapped)
			view->restore = (struct wlr_box){ view->tree->node.x, view->tree->node.y,
				view->width, view->height };
		wlr_scene_node_set_position(&view->tree->node, area.x, area.y);
		view_resize(view, area.width - 2 * FRAME_BORDER,
			area.height - FRAME_TITLE - FRAME_BORDER);
		tw = area.width - 2 * FRAME_BORDER; th = area.height - FRAME_TITLE - FRAME_BORDER;
	} else {
		wlr_scene_node_set_position(&view->tree->node, view->restore.x, view->restore.y);
		view_resize(view, view->restore.width, view->restore.height);
	}
	if (view->snapped) { view->snapped = 0; view_set_tiled(view, 0); }
	view->maximized = maximized; if (view->btn[0]) view_update_buttons(view);
	ui_play_sound(maximized ? "Maximize" : "RestoreDown");                  /* Personalization > Sounds */
	view_set_max_state(view, maximized);
	anim_slide(view, ox, oy, ow, oh, tw, th);
	if (view->ftl) wlr_foreign_toplevel_handle_v1_set_maximized(view->ftl, maximized);
	wm_retile(s);
}

bool view_min_quiet;
void view_set_minimized(struct wh_view *view, bool minimized) {
	struct wh_server *s = view->server;
	if (view->minimized == minimized) return;
	if (!minimized) {
		view->shake_min = false;                                 /* brought back by hand: no longer Aero Shake's */
		view_focus(view); /* unminimizes and focuses */
		wm_retile(s);
		return;
	}
	view->minimized = true;
	if (!view_min_quiet) ui_play_sound("Minimize");
	wm_retile(s);
	if (!anim_minimize(view)) wlr_scene_node_set_enabled(&view->tree->node, false);
	if (view->ftl) wlr_foreign_toplevel_handle_v1_set_minimized(view->ftl, true);
	if (s->hover_view == view) s->hover_view = NULL;
	if (s->press_view == view) s->press_view = NULL;
	if (s->grabbed_view == view) s->grab = GRAB_NONE;

	if (view->focused) {
		view_set_focused_visual(view, false);
		wlr_seat_keyboard_notify_clear_focus(s->seat);
		struct wh_view *next;
		wl_list_for_each(next, &s->views, link) {
			if (next != view && !next->minimized) { view_focus(next); break; }
		}
	}
}

/* Called on button release: act only if still over the button that was pressed. */
void view_button_release(struct wh_server *s, struct wh_view *view, enum wh_hit hit) {
	struct wh_view *pv = s->press_view;
	enum wh_hit ph = s->press_hit;
	s->press_view = NULL;
	s->press_hit = HIT_NONE;
	if (pv) view_update_buttons(pv);
	if (!pv || pv != view || ph != hit) return;
	switch (hit) {
	case HIT_CLOSE: view_close(view); break;
	case HIT_MAX:   view_set_maximized(view, !view->maximized); break;
	case HIT_MIN:   view_set_minimized(view, true); break;
	default: break;
	}
}

static void view_set_focused_visual(struct wh_view *view, bool focused) {
	view->focused = focused;
	if (view->btn[0]) view_update_buttons(view);
	view_activate(view, focused);
	if (view->ftl) wlr_foreign_toplevel_handle_v1_set_activated(view->ftl, focused);
	glass_apply_color(view);
	frame_title_update(view);
	if (g_scheme != SCHEME_AERO && view->skin) { struct wlr_buffer *b = frame_skin_buffer(view->width + 2 * FRAME_BORDER, view->height + FRAME_TITLE + FRAME_BORDER, focused); wlr_scene_buffer_set_buffer(view->skin, b); wlr_buffer_drop(b); }
}

static bool focus_noraise;
void view_focus_hover(struct wh_view *v) {
	if (v->focused || v->minimized) return;
	focus_noraise = true;
	view_focus(v);
	focus_noraise = false;
}

bool view_owned_by(struct wh_view *v, struct wh_view *g) {
	if (v->toplevel && g->toplevel) for (struct wlr_xdg_toplevel *p = v->toplevel->parent; p; p = p->parent) if (p == g->toplevel) return true;
	if (v->xsurf && g->xsurf) for (struct wlr_xwayland_surface *p = v->xsurf->parent; p; p = p->parent) if (p == g->xsurf) return true;
	return false;
}
/* A window's dialogs stay above it, as an owned window does in Windows: clicking the main window never hides them. */
void view_raise_owned(struct wh_view *view) {
	struct wh_view *v;
	wl_list_for_each_reverse(v, &view->server->views, link)
		if (v != view && v->tree->node.parent == view->tree->node.parent && view_owned_by(v, view)) wlr_scene_node_raise_to_top(&v->tree->node);
}

void view_focus(struct wh_view *view) {
	if (!view || view->server->locked) return; /* nothing steals focus from the lock screen */
	struct wh_server *server = view->server;
	struct wlr_seat *seat = server->seat;
	struct wlr_surface *prev = seat->keyboard_state.focused_surface;
	struct wlr_surface *surface = view_surface(view);
	if (!surface) return;     /* an X11 window that has no surface (yet): nothing to give the keyboard to */
	if (!wm_visible(view)) wm_reveal(view);   /* focusing a hidden window brings its workspace up on its monitor */
	if (view->minimized) {
		view->minimized = false;
		ui_play_sound("RestoreUp");
		anim_cancel(view);
		wlr_scene_node_set_enabled(&view->tree->node, true);
		anim_restore(view);
		if (view->ftl) wlr_foreign_toplevel_handle_v1_set_minimized(view->ftl, false);
	}
	if (prev == surface) {                                 /* already focused (by hovering it): a click still brings it to the front */
		if (!focus_noraise && !view->fullscreen) {
			wlr_scene_node_raise_to_top(&view->tree->node);
			wl_list_remove(&view->link);
			wl_list_insert(&server->views, &view->link);
			view_reparent(view);
			view_raise_owned(view);
			wm_raise_topmost(server);
		}
		return;
	}

	/* every other window loses its focused look (not just the seat's previous surface: without a
	 * keyboard the seat never has one) */
	struct wh_view *other;
	wl_list_for_each(other, &server->views, link)
		if (other != view && other->focused) view_set_focused_visual(other, false);

	/* a fullscreen window covers the taskbar only while it has the focus */
	wl_list_for_each(other, &server->views, link)
		if (other != view && other->fullscreen) view_reparent(other);
	if (!focus_noraise) wlr_scene_node_raise_to_top(&view->tree->node);
	wl_list_remove(&view->link);
	wl_list_insert(&server->views, &view->link);
	view_set_focused_visual(view, true);
	view_reparent(view);      /* a fullscreen window covers the taskbar once it has the focus */
	if (!focus_noraise) view_raise_owned(view);
	wm_raise_topmost(server);

	struct wlr_keyboard *kb = wlr_seat_get_keyboard(seat);
	if (kb) {
		wlr_seat_keyboard_notify_enter(seat, surface, kb->keycodes,
			kb->num_keycodes, &kb->modifiers);
	}
}

/* Give keyboard focus to the topmost visible window (or nobody). */
void view_focus_topmost(struct wh_server *server) {
	struct wh_view *v;
	wl_list_for_each(v, &server->views, link)
		if (v->focused && !wm_visible(v)) view_set_focused_visual(v, false);
	wl_list_for_each(v, &server->views, link) {
		if (!v->minimized && wm_visible(v)) { view_focus(v); return; }
	}
	wlr_seat_keyboard_notify_clear_focus(server->seat);
}

/* Alt+Tab, basic version: bring the bottom-most view to the front.
 * Flip 3D replaces this later. */
void focus_next_view(struct wh_server *server) {
	struct wh_view *next = NULL, *v;
	int n = 0;
	wl_list_for_each(v, &server->views, link)       /* the bottom-most window of this workspace */
		if (wm_visible(v)) { next = v; n++; }
	if (n < 2) return;
	view_focus(next); /* also restores it if minimized */
}

struct wh_view *view_at(struct wh_server *server, double lx, double ly,
		struct wlr_surface **surface, double *sx, double *sy,
		enum wh_hit *hit, uint32_t *edges) {
	*surface = NULL;
	*hit = HIT_NONE;
	*edges = 0;
	double nx, ny;
	struct wlr_scene_node *node =
		wlr_scene_node_at(&server->scene->tree.node, lx, ly, &nx, &ny);
	if (!node) return NULL;

	if (node->type == WLR_SCENE_NODE_BUFFER) {
		struct wlr_scene_buffer *sb = wlr_scene_buffer_from_node(node);
		struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(sb);
		if (ss) {
			*surface = ss->surface;
			*sx = nx;
			*sy = ny;
		}
	}

	struct wlr_scene_tree *tree = node->parent;
	while (tree && !tree->node.data) tree = tree->node.parent;
	if (!tree) return NULL;
	struct wh_view *view = tree->node.data;
	if (!view_alive(server, view)) { *surface = NULL; return NULL; }       /* a scene node that still carries a window which is gone */

	if (*surface) {
		struct wlr_box u;
		/* maximized with a frame of its own (Geckium): its buttons stop short of the screen's edges, ours do not. A pointer thrown
		 * into the corner is told to be on them */
		if (view->own_glass && view->maximized && view->toplevel && wlr_surface_get_root_surface(*surface) == view->toplevel->base->surface &&
				usable_area_at(server, lx, ly, &u) && ly - u.y < 18 && u.x + u.width - lx < 130) {
			double r = u.x + u.width - lx, t = ly - u.y;
			if (r < 14) *sx -= 14 - r;
			if (t < 4) *sy += 4 - t;
		}
		*hit = HIT_CONTENT;
		return view;
	}

	int w = view->width + 2 * FRAME_BORDER;
	int h = view->height + FRAME_TITLE + FRAME_BORDER;
	double x = lx - view->tree->node.x;
	double y = ly - view->tree->node.y;
	if (x < 0 || y < 0 || x >= w || y >= h) return NULL; /* shadow area */

	int bxs[3], bty, bws[3], bhh; frame_button_layout(w, bxs, &bty, bws, &bhh);
	int close_x = bxs[2], max_x = bxs[1], min_x = bxs[0];
	if (y >= bty && y < bty + bhh) {
		if (x >= close_x && x < close_x + bws[2]) { *hit = HIT_CLOSE; return view; }
		if (!view_is_fixed(view)) {
			if (x >= max_x && x < max_x + bws[1])          { *hit = HIT_MAX;   return view; }
			if (x >= min_x && x < min_x + bws[0])          { *hit = HIT_MIN;   return view; }
		} else if (view_is_progress(view) && x >= min_x && x < min_x + bws[0]) { *hit = HIT_MIN; return view; }
	}

	if (!view_is_fixed(view)) {
		if (x < FRAME_BORDER) *edges |= WLR_EDGE_LEFT;
		if (x >= w - FRAME_BORDER) *edges |= WLR_EDGE_RIGHT;
		if (y >= h - FRAME_BORDER) *edges |= WLR_EDGE_BOTTOM;
		if (y < 4) *edges |= WLR_EDGE_TOP;
	}
	*hit = *edges ? HIT_BORDER : HIT_TITLE;
	return view;
}

/* Usable area (output minus panels) of the output at a layout point,
 * falling back to the first output. */
bool usable_area_at(struct wh_server *server, double lx, double ly,
		struct wlr_box *box) {
	struct wlr_output *wo = wlr_output_layout_output_at(server->output_layout, lx, ly);
	struct wh_output *o;
	wl_list_for_each(o, &server->outputs, link) {
		if (!wo || o->wlr_output == wo) {
			*box = o->usable;
			return box->width > 0 && box->height > 0;
		}
	}
	return false;
}

/* A monitor was unplugged: its windows move to the primary monitor (keeping their offset where
 * they fit), and maximized / snapped ones are fitted to the new area. The layout still contains
 * the output at this point, which is how its windows are recognised. */
/* Put a view on another monitor: keep its offset inside the old monitor where it fits, then re-fit it if it is
 * maximized or snapped. `ob` is the old monitor's box, `area` the new one's usable area. */
static void relocate_view(struct wh_view *v, struct wlr_box ob, struct wlr_box area) {
	int fw = v->width + 2 * FRAME_BORDER, fh = v->height + FRAME_TITLE + FRAME_BORDER;
	anim_slide_end(v);
	int nx = area.x + (v->tree->node.x - ob.x), ny = area.y + (v->tree->node.y - ob.y);
	if (nx + fw > area.x + area.width) nx = area.x + area.width - fw;
	if (ny + fh > area.y + area.height) ny = area.y + area.height - fh;
	if (nx < area.x) nx = area.x;
	if (ny < area.y) ny = area.y;
	wlr_scene_node_set_position(&v->tree->node, nx, ny);

	/* the geometry to restore to must not point at the old monitor either */
	if (v->restore.width > 0) {
		int rx = area.x + (v->restore.x - ob.x), ry = area.y + (v->restore.y - ob.y);
		if (rx + v->restore.width + 2 * FRAME_BORDER > area.x + area.width)
			rx = area.x + area.width - v->restore.width - 2 * FRAME_BORDER;
		if (ry + v->restore.height + FRAME_TITLE + FRAME_BORDER > area.y + area.height)
			ry = area.y + area.height - v->restore.height - FRAME_TITLE - FRAME_BORDER;
		v->restore.x = rx < area.x ? area.x : rx;
		v->restore.y = ry < area.y ? area.y : ry;
	}
	if (v->maximized) {
		struct wlr_box keep = v->restore;
		v->maximized = false;
		view_set_maximized(v, true);
		v->restore = keep;
	} else if (v->snapped) {
		view_snap(v, v->snapped);
	}
	wm_view_moved(v);                 /* it is part of what the new monitor shows */
}

void view_move_to_output(struct wh_view *v, struct wh_output *dst) {
	struct wh_server *s = v->server;
	if (!v->tree || dst->usable.width <= 0) return;
	int fw = v->width + 2 * FRAME_BORDER;
	struct wlr_output *src = wlr_output_layout_output_at(s->output_layout, v->tree->node.x + fw / 2.0, v->tree->node.y + FRAME_TITLE);
	if (!src || src == dst->wlr_output) return;
	struct wlr_box sb;
	wlr_output_layout_get_box(s->output_layout, src, &sb);
	relocate_view(v, sb, dst->usable);
}

/* Win+Left/Right on a window already snapped that way: it continues on the next monitor in that direction, snapped to
 * the side that faces back. False when there is no monitor there. */
bool view_snap_neighbor(struct wh_view *v, int dir) {
	struct wh_server *s = v->server;
	if (!v->tree) return false;
	int fw = v->width + 2 * FRAME_BORDER;
	struct wlr_output *src = wlr_output_layout_output_at(s->output_layout, v->tree->node.x + fw / 2.0, v->tree->node.y + FRAME_TITLE);
	if (!src) return false;
	struct wlr_box sb;
	wlr_output_layout_get_box(s->output_layout, src, &sb);
	struct wh_output *o, *best = NULL;
	int best_x = 0;
	wl_list_for_each(o, &s->outputs, link) {
		if (o->wlr_output == src) continue;
		struct wlr_box b;
		wlr_output_layout_get_box(s->output_layout, o->wlr_output, &b);
		bool ahead = dir > 0 ? b.x >= sb.x + sb.width - 1 : b.x + b.width <= sb.x + 1;
		if (ahead && (!best || (dir > 0 ? b.x < best_x : b.x > best_x))) { best = o; best_x = b.x; }
	}
	if (!best || best->usable.width <= 0) return false;
	int side = v->snapped;
	v->snapped = 0;
	view_set_tiled(v, 0);
	relocate_view(v, sb, best->usable);
	view_snap(v, dir > 0 ? 1 : 2);
	(void)side;
	return true;
}

void views_evacuate(struct wh_server *s, struct wlr_output *gone) {
	struct wlr_output *dest = primary_output(s);
	if (!dest) return;
	struct wlr_box ob, area = {0};
	wlr_output_layout_get_box(s->output_layout, gone, &ob);
	struct wh_output *o;
	bool found = false;
	wl_list_for_each(o, &s->outputs, link)
		if (o->wlr_output == dest) { area = o->usable; found = true; }
	if (!found || area.width <= 0) return;

	struct wh_view *v;
	wl_list_for_each(v, &s->views, link) {
		if (!v->tree) continue;
		int fw = v->width + 2 * FRAME_BORDER;
		double cx = v->tree->node.x + fw / 2.0, cy = v->tree->node.y + FRAME_TITLE;
		if (wlr_output_layout_output_at(s->output_layout, cx, cy) != gone) continue;
		relocate_view(v, ob, area);
	}
}

/* A monitor gets another size (resolution, scale, rotation) or place. Called twice: before (after = false) every window remembers
 * its monitor, whose box is in o->was; after, the windows of those that changed are fitted again. */
void views_refit(struct wh_server *s, bool after) {
	struct wh_view *v;
	wl_list_for_each(v, &s->views, link) {
		if (!v->tree) continue;
		if (!after) { v->refit_on = wlr_output_layout_output_at(s->output_layout, v->tree->node.x + (v->width + 2 * FRAME_BORDER) / 2.0, v->tree->node.y + FRAME_TITLE); continue; }
		struct wlr_output *on = v->refit_on; v->refit_on = NULL;
		struct wh_output *o; struct wlr_box b;
		wl_list_for_each(o, &s->outputs, link) {
			if (!on || o->wlr_output != on || o->was.width <= 0) continue;
			wlr_output_layout_get_box(s->output_layout, on, &b);
			if (wlr_box_empty(&b) || wlr_box_equal(&b, &o->was)) break;        /* switched off: views_evacuate has moved them */
			if (v->fullscreen) {
				v->fs_restore.x += b.x - o->was.x; v->fs_restore.y += b.y - o->was.y;
				wlr_scene_node_set_position(&v->tree->node, b.x - FRAME_BORDER, b.y - FRAME_TITLE); view_resize(v, b.width, b.height);
			} else if (o->usable.width > 0) {                                  /* at the same place in proportion */
				double kx = b.width / (double)o->was.width, ky = b.height / (double)o->was.height;
				anim_slide_end(v);
				wlr_scene_node_set_position(&v->tree->node, o->was.x + (int)lround((v->tree->node.x - o->was.x) * kx), o->was.y + (int)lround((v->tree->node.y - o->was.y) * ky));
				if (v->restore.width > 0) { v->restore.x = o->was.x + (int)lround((v->restore.x - o->was.x) * kx); v->restore.y = o->was.y + (int)lround((v->restore.y - o->was.y) * ky); }
				relocate_view(v, o->was, o->usable);
			}
			break;
		}
	}
}

/* The taskbar on a second monitor can list just that monitor's windows: tell the foreign-toplevel clients which
 * output each window is on (output_enter/leave). Cheap, so it runs from the frame handler, at most every 120 ms. */
void views_track_outputs(struct wh_server *s) {
	static int64_t last;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	int64_t now = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	if (now - last < 120) return;
	last = now;
	wm_poll(s);                     /* once per tick, with or without windows */
	glass_poll(s);
	shell_watch();
	struct wh_view *v;
	wl_list_for_each(v, &s->views, link) {
		if (v->xsurf && v->tree) x_send_geometry(v, 0, 0);
		if (!v->ftl || !v->tree) continue;
		int fw = v->width + 2 * FRAME_BORDER;
		struct wlr_output *wo = wlr_output_layout_output_at(s->output_layout,
			v->tree->node.x + fw / 2.0, v->tree->node.y + FRAME_TITLE);
		if (wo == v->ftl_output) continue;
		if (v->ftl_output) wlr_foreign_toplevel_handle_v1_output_leave(v->ftl, v->ftl_output);
		if (wo) wlr_foreign_toplevel_handle_v1_output_enter(v->ftl, wo);
		v->ftl_output = wo;
	}
}

/* Win+Shift+Left/Right: the window goes to the next monitor in that direction (wrapping around). */
void view_move_to_monitor(struct wh_view *v, int dir) {
	struct wh_server *s = v->server;
	if (!v->tree) return;
	int fw = v->width + 2 * FRAME_BORDER;
	double cx = v->tree->node.x + fw / 2.0, cy = v->tree->node.y + FRAME_TITLE;
	struct wlr_output *src = wlr_output_layout_output_at(s->output_layout, cx, cy);
	if (!src) return;
	struct wlr_box sb;
	wlr_output_layout_get_box(s->output_layout, src, &sb);
	struct wh_output *o, *best = NULL, *wrap = NULL;
	int best_x = 0, wrap_x = 0;
	wl_list_for_each(o, &s->outputs, link) {
		if (o->wlr_output == src) continue;
		struct wlr_box b;
		wlr_output_layout_get_box(s->output_layout, o->wlr_output, &b);
		bool ahead = dir > 0 ? b.x >= sb.x + sb.width - 1 : b.x + b.width <= sb.x + 1;
		if (ahead && (!best || (dir > 0 ? b.x < best_x : b.x > best_x))) { best = o; best_x = b.x; }
		if (!wrap || (dir > 0 ? b.x < wrap_x : b.x > wrap_x)) { wrap = o; wrap_x = b.x; }
	}
	if (!best) best = wrap;           /* nothing further that way: wrap to the far end */
	if (!best || best->usable.width <= 0) return;
	relocate_view(v, sb, best->usable);
}

/* Fit a freshly mapped window inside the usable area and cascade it. */
static void view_place(struct wh_view *view) {
	struct wh_server *s = view->server;
	struct wlr_box area;
	struct wlr_box geo = view_geometry(view);
	view->width = geo.width;
	view->height = geo.height;
	if (!usable_area_at(s, s->cursor->x, s->cursor->y, &area)) {
		view_frame_update(view);
		return;
	}

	int max_w = area.width - 2 * FRAME_BORDER;
	int max_h = area.height - FRAME_TITLE - FRAME_BORDER;
	int w = view->width > max_w ? max_w : view->width;
	int h = view->height > max_h ? max_h : view->height;
	if (w != view->width || h != view->height) {
		view_resize(view, w, h);
		view->width = w;
		view->height = h;
	}
	view_frame_update(view);

	int fw = w + 2 * FRAME_BORDER, fh = h + FRAME_TITLE + FRAME_BORDER;
	int off = 28 * (s->cascade++ % 8);
	int x = area.x + (area.width - fw) / 2 + off;
	int y = area.y + (area.height - fh) / 2 + off;
	if (view_app_id(view) && !strcmp(view_app_id(view), "wayhorn-run")) { /* Run: bottom left, above the Start orb */
		x = area.x + 8;
		y = area.y + area.height - fh - 3;
	}
	if (view_app_id(view) && !strcmp(view_app_id(view), "wayhorn-mixer")) { /* Volume Mixer: bottom right, above the tray */
		x = area.x + area.width - fw - 8;
		y = area.y + area.height - fh - 8;
		view_reparent(view);
	}
	if (x + fw > area.x + area.width)  x = area.x + area.width - fw;
	if (y + fh > area.y + area.height) y = area.y + area.height - fh;
	if (x < area.x) x = area.x;
	if (y < area.y) y = area.y;
	wlr_scene_node_set_position(&view->tree->node, x, y);
}

/* The Command Prompt grows with its text (Ctrl + wheel): when it was wholly on the monitor it is moved so that it stays there. */
static void view_grown(struct wh_view *view, int ow, int oh) {
	const char *id = view_app_id(view);
	if (!id || strcmp(id, "wayhorn-cmd") || ow <= 0 || oh <= 0 || (view->width <= ow && view->height <= oh)) return;
	if (view->maximized || view->fullscreen || view->minimized || view->snapped || view->anim) return;
	if (view->server->grab != GRAB_NONE && view->server->grabbed_view == view) return;
	int x = view->tree->node.x, y = view->tree->node.y; struct wlr_box a;
	if (!usable_area_at(view->server, x + ow / 2.0, y + oh / 2.0, &a)) return;
	if (x < a.x || y < a.y || x + ow + 2 * FRAME_BORDER > a.x + a.width || y + oh + FRAME_TITLE + FRAME_BORDER > a.y + a.height) return;
	int nx = a.x + a.width - (view->width + 2 * FRAME_BORDER), ny = a.y + a.height - (view->height + FRAME_TITLE + FRAME_BORDER);
	if (nx > x) nx = x;
	if (ny > y) ny = y;
	if (nx < a.x) nx = a.x;
	if (ny < a.y) ny = a.y;
	if (nx != x || ny != y) wlr_scene_node_set_position(&view->tree->node, nx, ny);
}

static void view_commit(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, commit);
	struct wlr_xdg_toplevel *tl = view->toplevel;
	if (tl && tl->base->initial_commit) {
		wlr_xdg_toplevel_set_size(tl, 0, 0);
		struct wlr_box area;
		if (usable_area_at(view->server, view->server->cursor->x,
				view->server->cursor->y, &area))
			wlr_xdg_toplevel_set_bounds(tl, area.width - 2 * FRAME_BORDER,
				area.height - FRAME_TITLE - FRAME_BORDER);
		if (view->deco)
			wlr_xdg_toplevel_decoration_v1_set_mode(view->deco,
				WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
		return;
	}
	struct wlr_surface *sf = view_surface(view);
	if (sf && sf->buffer && &sf->buffer->base != view->last_buf) {
		struct wlr_buffer *nb = wlr_buffer_lock(&sf->buffer->base);
		if (view->last_buf) wlr_buffer_unlock(view->last_buf);
		view->last_buf = nb;
	}
	flip3d_view_committed(view);
	alttab_view_committed(view);
	struct wlr_box geo = view_geometry(view);
	if (geo.width != view->width || geo.height != view->height) {
		int ow = view->width, oh = view->height;
		view->width = geo.width;
		view->height = geo.height;
		view_frame_update(view);
		view_grown(view, ow, oh);
	}
	if (view_ie9_about(view)) {                        /* and nothing of it below or beside the box shows */
		struct wlr_box clip = { geo.x, geo.y, geo.width, geo.height };
		wlr_scene_subsurface_tree_set_clip(&view->content->node, &clip);
	}
}

static void view_set_title(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, set_title);
	frame_title_update(view);
	if (view->ftl && view_title(view))
		wlr_foreign_toplevel_handle_v1_set_title(view->ftl, view_title(view));
	wincap_view_changed(view);
}

/* its icon came later than the window: the title bar draws it, and the taskbar looks again when it hears the title */
void view_icon_changed(struct wh_view *view) {
	frame_title_update(view);
	if (view->ftl && view_title(view)) wlr_foreign_toplevel_handle_v1_set_title(view->ftl, view_title(view));
}

static void view_set_app_id(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, set_app_id);
	frame_title_update(view); /* the title bar shows the app icon */
	if (view->ftl && view_app_id(view))
		wlr_foreign_toplevel_handle_v1_set_app_id(view->ftl, view_app_id(view));
	wincap_view_changed(view);
}

static void ftl_activate(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, ftl_activate);
	view_focus(view);
}

/* End Task. The Task Manager asks a window to close as the taskbar does; whose process that window is only we know (a name is a guess, and two
 * windows may have the same one). The last one asked is kept with a pidfd, which can never come to mean another process. Some seconds later the
 * Task Manager says "endtask force" (the window is still there and the user chose to end it) or "endtask finish" (the window is gone:
 * a program that stays behind without any window, as those that hide in the tray, is told to quit). */
static struct { int fd; pid_t pid; } asked = { -1, 0 };
static pid_t view_pid(const struct wh_view *v) {
	pid_t pid = 0;
	if (v->toplevel) wl_client_get_credentials(wl_resource_get_client(v->toplevel->resource), &pid, NULL, NULL);
	else if (v->xsurf) pid = v->xsurf->pid;
	return pid;
}
static void asked_note(const struct wh_view *v) {
	if (asked.fd >= 0) close(asked.fd);
	asked.fd = -1; asked.pid = view_pid(v);
	if (asked.pid > 1 && asked.pid != getpid()) asked.fd = (int)syscall(SYS_pidfd_open, asked.pid, 0);
	if (asked.fd >= 0) fcntl(asked.fd, F_SETFD, FD_CLOEXEC);
}
void view_endtask(struct wh_server *s, bool force) {
	if (asked.fd < 0) return;
	struct wh_view *v; bool shown = false;
	wl_list_for_each(v, &s->views, link) if (view_pid(v) == asked.pid) shown = true;
	if (force || !shown) syscall(SYS_pidfd_send_signal, asked.fd, force ? SIGKILL : SIGTERM, NULL, 0);
	close(asked.fd); asked.fd = -1;
}

static void ftl_close(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, ftl_close);
	asked_note(view);
	view_close(view);
}

static void ftl_maximize(struct wl_listener *listener, void *data) {
	struct wh_view *view = wl_container_of(listener, view, ftl_maximize);
	struct wlr_foreign_toplevel_handle_v1_maximized_event *e = data;
	view_set_maximized(view, e->maximized);
}

static void ftl_set_rect(struct wl_listener *listener, void *data) {
	struct wh_view *view = wl_container_of(listener, view, ftl_rect);
	struct wlr_foreign_toplevel_handle_v1_set_rectangle_event *e = data;
	int ox, oy;
	if (e->surface && layer_surface_origin(e->surface, &ox, &oy)) {
		view->min_box = (struct wlr_box){ ox + e->x, oy + e->y, e->width, e->height };
		view->has_min_box = true;
	}
}

static void ftl_minimize(struct wl_listener *listener, void *data) {
	struct wh_view *view = wl_container_of(listener, view, ftl_minimize);
	struct wlr_foreign_toplevel_handle_v1_minimized_event *e = data;
	view_set_minimized(view, e->minimized);
}

static void view_map(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, map);
	wl_list_insert(&view->server->views, &view->link);
	winicon_map(view);
	if (view->hide_timer) { wl_event_source_remove(view->hide_timer); view->hide_timer = NULL; }
	if (view->tree && !view->minimized) wlr_scene_node_set_enabled(&view->tree->node, true);   /* shown again after a hide to the tray */
	if (!view->toplevel || !view->toplevel->parent) ui_play_sound("Open");    /* a program's window, not one of its dialogs */
	view->seq = ++view->server->view_seq;
	if (view->xsurf) wlr_scene_node_set_enabled(&view->tree->node, true);
	wm_assign_new(view);
	/* An X11 window that opens as big as the monitor is a game that thinks it is fullscreen (Wine/Proton often
	 * leave the decorations on): treat it as fullscreen instead of squeezing it into a frame. */
	bool auto_fs = false;
	if (view->xsurf) {
		struct wlr_box g = view_geometry(view), ob;
		struct wlr_output *wo = wlr_output_layout_output_at(view->server->output_layout,
			view->server->cursor->x, view->server->cursor->y);
		if (wo) {
			wlr_output_layout_get_box(view->server->output_layout, wo, &ob);
			if (g.width >= ob.width && g.height >= ob.height) {
				auto_fs = true;
				view->width = g.width; view->height = g.height;
				wlr_scene_node_set_position(&view->tree->node, ob.x + 60, ob.y + 60);   /* where it returns to */
				view_frame_update(view);
			}
		}
	}
	if (!auto_fs) view_place(view);

	view->ftl = wlr_foreign_toplevel_handle_v1_create(view->server->toplevel_mgr);
	if (view_title(view))
		wlr_foreign_toplevel_handle_v1_set_title(view->ftl, view_title(view));
	if (view_app_id(view))
		wlr_foreign_toplevel_handle_v1_set_app_id(view->ftl, view_app_id(view));
	view->ftl_activate.notify = ftl_activate;
	wl_signal_add(&view->ftl->events.request_activate, &view->ftl_activate);
	view->ftl_close.notify = ftl_close;
	wl_signal_add(&view->ftl->events.request_close, &view->ftl_close);
	view->ftl_maximize.notify = ftl_maximize;
	wl_signal_add(&view->ftl->events.request_maximize, &view->ftl_maximize);
	view->ftl_minimize.notify = ftl_minimize;
	wl_signal_add(&view->ftl->events.request_minimize, &view->ftl_minimize);
	view->ftl_rect.notify = ftl_set_rect;
	wl_signal_add(&view->ftl->events.set_rectangle, &view->ftl_rect);
	wincap_view_mapped(view);

	if (wm_apply_rules(view)) {          /* a rule sent it to a workspace nobody is looking at: it opens hidden */
		wm_retile(view->server);
		wm_publish(view->server);
		return;
	}
	view_focus(view);
	/* games ask for fullscreen while the window is still being created (before the open animation, which would put
	 * the window back where it was placed) */
	if (auto_fs || (view->toplevel ? view->toplevel->requested.fullscreen : (view->xsurf && view->xsurf->fullscreen)))
		view_set_fullscreen(view, true);
	wm_retile(view->server);      /* tile before the open animation, which would put the window back where view_place left it */
	anim_slide_end(view);
	anim_open(view);
	wm_publish(view->server);
}

/* A window that unmaps without going away (Unity Hub, Discord, Steam... "close" to the tray) leaves its frame behind: the
 * glass, blur and shadow are ours, only the content belongs to the surface. Hide the frame unless the window is destroyed
 * first, which is what a real close does right after the unmap (it keeps the frame for the close animation). */
static int view_hide_unmapped(void *data) {
	struct wh_view *view = data;
	if (view->tree) wlr_scene_node_set_enabled(&view->tree->node, false);
	return 0;
}
static void view_unmap(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, unmap);
	struct wlr_surface *vs = view_surface(view);
	bool had_keyboard = vs && view->server->seat->keyboard_state.focused_surface == vs;   /* closed with the keyboard on it */
	if (!view->hide_timer) view->hide_timer = wl_event_loop_add_timer(wl_display_get_event_loop(view->server->display), view_hide_unmapped, view);
	if (view->hide_timer) wl_event_source_timer_update(view->hide_timer, 250);
	if (!view->toplevel || !view->toplevel->parent) ui_play_sound("Close");
	flip3d_view_gone(view->server);
	alttab_view_gone(view->server, view);
	thumb_hide(view->server);
	anim_forget_view(view);
	if (view->server->grabbed_view == view) view->server->grab = GRAB_NONE;
	if (view->server->hover_view == view) view->server->hover_view = NULL;
	if (view->server->press_view == view) view->server->press_view = NULL;
	if (view->ftl) {
		wl_list_remove(&view->ftl_activate.link);
		wl_list_remove(&view->ftl_close.link);
		wl_list_remove(&view->ftl_maximize.link);
		wl_list_remove(&view->ftl_minimize.link);
		wl_list_remove(&view->ftl_rect.link);
		wlr_foreign_toplevel_handle_v1_destroy(view->ftl);
		view->ftl = NULL;
		view->ftl_output = NULL;
	}
	wincap_view_unmapped(view);
	wl_list_remove(&view->link);
	wl_list_init(&view->link);
	wm_retile(view->server);
	wm_publish(view->server);
	if (had_keyboard) view_focus_topmost(view->server);      /* as Windows: the window under it (a dialog's owner) gets the keyboard */
}

static void view_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, destroy);
	if (view->hide_timer) { wl_event_source_remove(view->hide_timer); view->hide_timer = NULL; }
	{ /* a window can be destroyed without the unmap path having run (X11 windows that were never associated, or went away mid-map):
	   * nothing in the server may keep pointing at it */
		struct wh_server *srv = view->server;
		if (srv->hover_view == view) srv->hover_view = NULL;
		if (srv->press_view == view) srv->press_view = NULL;
		if (srv->last_click_view == view) srv->last_click_view = NULL;
		if (srv->grabbed_view == view) { srv->grabbed_view = NULL; srv->grab = GRAB_NONE; }
		if (view->ftl) {
			wl_list_remove(&view->ftl_activate.link); wl_list_remove(&view->ftl_close.link); wl_list_remove(&view->ftl_maximize.link);
			wl_list_remove(&view->ftl_minimize.link); wl_list_remove(&view->ftl_rect.link);
			wlr_foreign_toplevel_handle_v1_destroy(view->ftl); view->ftl = NULL; view->ftl_output = NULL;
		}
		wincap_view_unmapped(view);
		wl_list_remove(&view->link); wl_list_init(&view->link);        /* harmless when unmap already did it: the link is re-initialised then */
	}
	wl_list_remove(&view->set_title.link);
	wl_list_remove(&view->set_app_id.link);
	if (!view->xsurf || view->x_assoc) {
		wl_list_remove(&view->map.link);
		wl_list_remove(&view->unmap.link);
		wl_list_remove(&view->commit.link);
	}
	if (!view->xsurf) wl_list_remove(&view->xdg_minimize.link);
	if (view->xsurf) {
		wl_list_remove(&view->x_icon.link);
		wl_list_remove(&view->x_associate.link);
		wl_list_remove(&view->x_dissociate.link);
		wl_list_remove(&view->x_configure.link);
		wl_list_remove(&view->x_minimize.link);
		wl_list_remove(&view->x_activate.link);
	}
	wl_list_remove(&view->destroy.link);
	wl_list_remove(&view->request_move.link);
	wl_list_remove(&view->request_resize.link);
	wl_list_remove(&view->request_maximize.link);
	wl_list_remove(&view->request_fullscreen.link);
	if (view->content_hooked) { wl_list_remove(&view->content_destroy.link); view->content_hooked = false; }
	if (view->deco) { wl_list_remove(&view->deco_destroy.link); wl_list_remove(&view->deco_request.link); }
	anim_cancel(view);
	anim_forget_view(view);
	if (!anim_ghost(view) && view->tree) wlr_scene_node_destroy(&view->tree->node);
	if (view->last_buf) wlr_buffer_unlock(view->last_buf);
	free(view);
}

static void view_request_move(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, request_move);
	begin_move(view);
}

static void view_request_resize(struct wl_listener *listener, void *data) {
	struct wh_view *view = wl_container_of(listener, view, request_resize);
	const struct wlr_xdg_toplevel_resize_event *event = data;
	begin_resize(view, event->edges);
}

/* TODO: real maximize/fullscreen. For now just ack the configure. */
static void view_request_maximize(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, request_maximize);
	if (view->toplevel->base->surface->mapped)
		view_set_maximized(view, view->toplevel->requested.maximized);
	else if (view->toplevel->base->initialized)
		wlr_xdg_surface_schedule_configure(view->toplevel->base);
}

static void view_request_fullscreen(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, request_fullscreen);
	if (view->toplevel->base->surface->mapped)
		view_set_fullscreen(view, view->toplevel->requested.fullscreen);
	if (view->toplevel->base->initialized)
		wlr_xdg_surface_schedule_configure(view->toplevel->base);
}

static void view_request_minimize(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, xdg_minimize);
	if (view->toplevel->base->surface->mapped) view_set_minimized(view, true);   /* xdg-shell has no "unminimize": activation brings it back */
}

static void server_new_xdg_toplevel(struct wl_listener *listener, void *data) {
	struct wh_server *server = wl_container_of(listener, server, new_xdg_toplevel);
	struct wlr_xdg_toplevel *toplevel = data;

	struct wh_view *view = calloc(1, sizeof(*view));
	view->server = server;
	view->toplevel = toplevel;
	wl_list_init(&view->link);

	view->tree = wlr_scene_tree_create(server->layers[LAYER_WINDOWS]);
	wlr_scene_node_set_enabled(&view->tree->node, false);   /* no frame at 0,0 until the window maps (the dialog-only Explorer never does) */
	view->tree->node.data = view;

	/* Back to front: shadow, backdrop blur, glass tint, buttons, content */
	view->shadow = wlr_scene_shadow_create(view->tree, 1, 1, FRAME_RADIUS,
		SHADOW_SIGMA, SHADOW_COLOR);
	view->blur = wlr_scene_blur_create(view->tree, 1, 1);
	wlr_scene_blur_set_corner_radii(view->blur, FRAME_RADII);
	view->glass = wlr_scene_rect_create(view->tree, 1, 1, GLASS_ACTIVE);
	wlr_scene_rect_set_corner_radii(view->glass, FRAME_RADII);
	view->refl = wlr_scene_buffer_create(view->tree, frame_reflection_buffer());
	for (int i = 0; i < 4; i++) {
		view->inner_hi[i] = wlr_scene_rect_create(view->tree, 1, 1, INNER_HI);
		view->inner[i] = wlr_scene_rect_create(view->tree, 1, 1, INNER_LINE);
		view->edge[i] = wlr_scene_rect_create(view->tree, 1, 1, EDGE_DARK);
		view->edge_hi[i] = wlr_scene_rect_create(view->tree, 1, 1, EDGE_LIGHT);
		view_make_corner(view, i);
	}
	view->title_buf = wlr_scene_buffer_create(view->tree, NULL);
	for (int i = 0; i < 3; i++)
		view->btn[i] = frame_button_create(view->tree, i);
	view->content = wlr_scene_xdg_surface_create(view->tree, toplevel->base);
	toplevel->base->data = view->content;

	view->set_title.notify = view_set_title;
	wl_signal_add(&toplevel->events.set_title, &view->set_title);
	view->set_app_id.notify = view_set_app_id;
	wl_signal_add(&toplevel->events.set_app_id, &view->set_app_id);
	view->map.notify = view_map;
	wl_signal_add(&toplevel->base->surface->events.map, &view->map);
	view->unmap.notify = view_unmap;
	wl_signal_add(&toplevel->base->surface->events.unmap, &view->unmap);
	view->commit.notify = view_commit;
	if (!getenv("WAYHORN_NO_OPAQUE")) opaque_watch(toplevel->base->surface);      /* before our own commit work: which parts are solid */
	wl_signal_add(&toplevel->base->surface->events.commit, &view->commit);
	view->destroy.notify = view_destroy;
	wl_signal_add(&toplevel->events.destroy, &view->destroy);
	view->request_move.notify = view_request_move;
	wl_signal_add(&toplevel->events.request_move, &view->request_move);
	view->request_resize.notify = view_request_resize;
	wl_signal_add(&toplevel->events.request_resize, &view->request_resize);
	view->request_maximize.notify = view_request_maximize;
	wl_signal_add(&toplevel->events.request_maximize, &view->request_maximize);
	view->request_fullscreen.notify = view_request_fullscreen;
	wl_signal_add(&toplevel->events.request_fullscreen, &view->request_fullscreen);
	view->xdg_minimize.notify = view_request_minimize;
	wl_signal_add(&toplevel->events.request_minimize, &view->xdg_minimize);

	view_frame_update(view);
}

/* ---- taskbar menu: Cascade Windows, Show Windows Stacked / Side by Side, and Undo ---- */

static struct { struct wh_view *v; int x, y, w, h; bool max; } arr_undo[64];
static int n_arr_undo;

/* mode 0 undo, 1 cascade, 2 stacked (rows), 3 side by side (columns) */
void views_arrange(struct wh_server *s, int mode) {
	if (mode == 0) {
		for (int i = 0; i < n_arr_undo; i++) {
			struct wh_view *v = arr_undo[i].v;
			if (!view_alive(s, v) || v->minimized || v->fullscreen) continue;
			anim_slide_end(v);
			int ox = v->tree->node.x, oy = v->tree->node.y, ow = v->width, oh = v->height;
			wlr_scene_node_set_position(&v->tree->node, arr_undo[i].x, arr_undo[i].y);
			view_resize(v, arr_undo[i].w, arr_undo[i].h);
			anim_slide(v, ox, oy, ow, oh, arr_undo[i].w, arr_undo[i].h);
			if (arr_undo[i].max) view_set_maximized(v, true);
		}
		n_arr_undo = 0;
		return;
	}
	struct wh_view *list[64];
	int n = 0;
	struct wh_view *v;
	/* bottom-most first, so the window on top ends up in front */
	wl_list_for_each_reverse(v, &s->views, link)
		if (n < 64 && v->tree && !v->minimized && !v->fullscreen && v->ftl && wm_visible(v)) list[n++] = v;
	if (!n) return;
	n_arr_undo = 0;
	bool done[64] = { false };
	for (int i = 0; i < n; i++) {
		if (done[i]) continue;
		struct wlr_box area;
		int cx = list[i]->tree->node.x + (list[i]->width + 2 * FRAME_BORDER) / 2, cy = list[i]->tree->node.y + FRAME_TITLE;
		if (!usable_area_at(s, cx, cy, &area)) { done[i] = true; continue; }
		struct wh_view *grp[64];
		int gn = 0;
		for (int j = i; j < n; j++) { /* the windows on this monitor */
			struct wlr_box a2;
			int x2 = list[j]->tree->node.x + (list[j]->width + 2 * FRAME_BORDER) / 2, y2 = list[j]->tree->node.y + FRAME_TITLE;
			if (!done[j] && usable_area_at(s, x2, y2, &a2) && a2.x == area.x && a2.y == area.y) { grp[gn++] = list[j]; done[j] = true; }
		}
		int cols = 1, rows = 1;
		if (mode == 2) { cols = gn <= 4 ? 1 : (gn + 3) / 4; rows = (gn + cols - 1) / cols; }
		if (mode == 3) { rows = gn <= 4 ? 1 : (gn + 3) / 4; cols = (gn + rows - 1) / rows; }
		for (int k = 0; k < gn; k++) {
			struct wh_view *w = grp[k];
			if (n_arr_undo < 64) {
				arr_undo[n_arr_undo].v = w; arr_undo[n_arr_undo].max = w->maximized;
				bool restored = w->maximized || w->snapped;
				arr_undo[n_arr_undo].x = restored ? w->restore.x : w->tree->node.x;
				arr_undo[n_arr_undo].y = restored ? w->restore.y : w->tree->node.y;
				arr_undo[n_arr_undo].w = restored ? w->restore.width : w->width;
				arr_undo[n_arr_undo].h = restored ? w->restore.height : w->height;
				n_arr_undo++;
			}
			anim_slide_end(w);
			int ox = w->tree->node.x, oy = w->tree->node.y, ow = w->width, oh = w->height;
			if (w->maximized) { w->maximized = false; view_set_max_state(w, false); if (w->ftl) wlr_foreign_toplevel_handle_v1_set_maximized(w->ftl, false); }
			if (w->snapped) { w->snapped = 0; view_set_tiled(w, 0); }
			int fx, fy, fw, fh; /* the frame */
			if (mode == 1) { /* cascade: the window keeps its size, each one a step down and right */
				int step = 28, slots = (area.height - 200) / step;
				if (slots < 1) slots = 1;
				fx = area.x + (k % slots) * step; fy = area.y + (k % slots) * step;
				fw = w->width + 2 * FRAME_BORDER; fh = w->height + FRAME_TITLE + FRAME_BORDER;
				if (fw > area.width - (k % slots) * step) fw = area.width - (k % slots) * step;
				if (fh > area.height - (k % slots) * step) fh = area.height - (k % slots) * step;
			} else {
				int c = k % cols, r = k / cols;
				fx = area.x + c * area.width / cols; fy = area.y + r * area.height / rows;
				fw = area.width / cols; fh = area.height / rows;
			}
			int cw = fw - 2 * FRAME_BORDER, ch = fh - FRAME_TITLE - FRAME_BORDER;
			if (cw < 120) cw = 120;
			if (ch < 60) ch = 60;
			wlr_scene_node_set_position(&w->tree->node, fx, fy);
			wlr_scene_node_raise_to_top(&w->tree->node); wm_raise_topmost(s);
			view_resize(w, cw, ch);
			anim_slide(w, ox, oy, ow, oh, cw, ch);
		}
	}
}

/* ---- XWayland: Steam, Wine, and every other X11 program ----
 * Normal X11 windows become views with the Vista frame, like Wayland ones. Override-redirect windows (menus, tooltips,
 * drop-downs) place themselves: they are drawn as they are, in the top layer, at the coordinates they ask for. */

static void x_content_destroyed(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(l, view, content_destroy);
	/* a running animation holds pointers to every node under the window, this one's children included: it must let
	 * go of them while they still exist (the later close animation would otherwise touch freed memory) */
	anim_cancel(view);
	wl_list_remove(&view->content_destroy.link);
	view->content_hooked = false;
	view->content = wlr_scene_tree_create(view->tree);   /* the frame code always wants a content node */
	view_frame_update(view);
}

static void x_associate(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(l, view, x_associate);
	struct wlr_surface *sf = view->xsurf->surface;
	view->x_assoc = true;
	view->map.notify = view_map;
	wl_signal_add(&sf->events.map, &view->map);
	view->unmap.notify = view_unmap;
	wl_signal_add(&sf->events.unmap, &view->unmap);
	view->commit.notify = view_commit;
	wl_signal_add(&sf->events.commit, &view->commit);
	/* the content becomes a proper subsurface tree (animations clip it) */
	wlr_scene_node_destroy(&view->content->node);
	view->content = wlr_scene_subsurface_tree_create(view->tree, sf);
	/* wlroots destroys that tree itself when the surface goes away: watch for it instead of destroying it twice */
	view->content_destroy.notify = x_content_destroyed;
	wl_signal_add(&view->content->node.events.destroy, &view->content_destroy);
	view->content_hooked = true;
	view_frame_update(view);
}

static void x_dissociate(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(l, view, x_dissociate);
	if (!view->x_assoc) return;
	view->x_assoc = false;
	wl_list_remove(&view->map.link);
	wl_list_remove(&view->unmap.link);
	wl_list_remove(&view->commit.link);
	if (view->content_hooked) {   /* still alive: replace it; if wlroots already destroyed it, x_content_destroyed did */
		anim_cancel(view);
		wl_list_remove(&view->content_destroy.link);
		view->content_hooked = false;
		wlr_scene_node_destroy(&view->content->node);
		view->content = wlr_scene_tree_create(view->tree);
	}
}

static void x_request_configure(struct wl_listener *l, void *data) {
	struct wh_view *view = wl_container_of(l, view, x_configure);
	struct wlr_xwayland_surface_configure_event *e = data;
	if (view->fullscreen || !view->tree) return;
	if (e->width > 0 && e->height > 0 && (e->width != view->width || e->height != view->height))
		view->sent_w = 0;                  /* force the answer to go out */
	x_send_geometry(view, e->width, e->height);
}

static void x_request_resize(struct wl_listener *l, void *data) {
	struct wh_view *view = wl_container_of(l, view, request_resize);
	struct wlr_xwayland_resize_event *e = data;
	begin_resize(view, e->edges);
}

static void x_request_maximize(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(l, view, request_maximize);
	if (view->xsurf->surface && view->xsurf->surface->mapped)
		view_set_maximized(view, view->xsurf->maximized_horz && view->xsurf->maximized_vert);
}

static void x_request_fullscreen(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(l, view, request_fullscreen);
	if (view->xsurf->surface && view->xsurf->surface->mapped) view_set_fullscreen(view, view->xsurf->fullscreen);
}

static void x_request_activate(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(l, view, x_activate);
	if (view->xsurf->surface && view->xsurf->surface->mapped) view_focus(view);
}

static void x_request_minimize(struct wl_listener *l, void *data) {
	struct wh_view *view = wl_container_of(l, view, x_minimize);
	struct wlr_xwayland_minimize_event *e = data;
	view_set_minimized(view, e->minimize);
}

struct wh_unmanaged {
	struct wh_server *server;
	struct wlr_xwayland_surface *xsurf;
	struct wlr_scene_surface *node;
	struct wl_listener associate, dissociate, map, unmap, destroy, configure, geometry, node_destroy;
	bool assoc;
};

/* the scene surface goes away with its wl_surface: never destroy it a second time */
static void um_node_destroyed(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_unmanaged *um = wl_container_of(l, um, node_destroy);
	wl_list_remove(&um->node_destroy.link);
	um->node = NULL;
}
static void um_drop_node(struct wh_unmanaged *um) {
	if (!um->node) return;
	wl_list_remove(&um->node_destroy.link);
	wlr_scene_node_destroy(&um->node->buffer->node);
	um->node = NULL;
}

static void um_place(struct wh_unmanaged *um) {
	if (um->node) wlr_scene_node_set_position(&um->node->buffer->node, um->xsurf->x, um->xsurf->y);
}
static void um_map(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_unmanaged *um = wl_container_of(l, um, map);
	um->node = wlr_scene_surface_create(um->server->layers[LAYER_TOP], um->xsurf->surface);
	um->node_destroy.notify = um_node_destroyed;
	wl_signal_add(&um->node->buffer->node.events.destroy, &um->node_destroy);
	um_place(um);
	if (wlr_xwayland_surface_override_redirect_wants_focus(um->xsurf)) {
		struct wlr_seat *seat = um->server->seat;
		struct wlr_keyboard *kb = wlr_seat_get_keyboard(seat);
		if (kb) wlr_seat_keyboard_notify_enter(seat, um->xsurf->surface, kb->keycodes, kb->num_keycodes, &kb->modifiers);
		wlr_xwayland_surface_activate(um->xsurf, true);
	}
}
static void um_unmap(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_unmanaged *um = wl_container_of(l, um, unmap);
	um_drop_node(um);
	if (um->server->seat->keyboard_state.focused_surface == um->xsurf->surface) view_focus_topmost(um->server);
}
static void um_associate(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_unmanaged *um = wl_container_of(l, um, associate);
	um->assoc = true;
	um->map.notify = um_map;
	wl_signal_add(&um->xsurf->surface->events.map, &um->map);
	um->unmap.notify = um_unmap;
	wl_signal_add(&um->xsurf->surface->events.unmap, &um->unmap);
}
static void um_dissociate(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_unmanaged *um = wl_container_of(l, um, dissociate);
	if (!um->assoc) return;
	um->assoc = false;
	wl_list_remove(&um->map.link);
	wl_list_remove(&um->unmap.link);
	um_drop_node(um);
}
static void um_geometry(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_unmanaged *um = wl_container_of(l, um, geometry);
	um_place(um);
}
static void um_configure(struct wl_listener *l, void *data) {
	(void)l;
	struct wlr_xwayland_surface_configure_event *e = data;
	wlr_xwayland_surface_configure(e->surface, e->x, e->y, e->width, e->height);
}
static void um_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct wh_unmanaged *um = wl_container_of(l, um, destroy);
	if (um->assoc) { wl_list_remove(&um->map.link); wl_list_remove(&um->unmap.link); }
	wl_list_remove(&um->associate.link);
	wl_list_remove(&um->dissociate.link);
	wl_list_remove(&um->destroy.link);
	wl_list_remove(&um->configure.link);
	wl_list_remove(&um->geometry.link);
	um_drop_node(um);
	free(um);
}

static void x_set_icon(struct wl_listener *l, void *data) {
	(void)data; struct wh_view *view = wl_container_of(l, view, x_icon);
	winicon_x11(view);
	view_icon_changed(view);
}

static void server_new_xwayland_surface(struct wl_listener *listener, void *data) {
	struct wh_server *server = wl_container_of(listener, server, new_xwayland_surface);
	struct wlr_xwayland_surface *xsurf = data;

	if (xsurf->override_redirect) {
		struct wh_unmanaged *um = calloc(1, sizeof *um);
		um->server = server; um->xsurf = xsurf;
		um->associate.notify = um_associate;
		wl_signal_add(&xsurf->events.associate, &um->associate);
		um->dissociate.notify = um_dissociate;
		wl_signal_add(&xsurf->events.dissociate, &um->dissociate);
		um->destroy.notify = um_destroy;
		wl_signal_add(&xsurf->events.destroy, &um->destroy);
		um->configure.notify = um_configure;
		wl_signal_add(&xsurf->events.request_configure, &um->configure);
		um->geometry.notify = um_geometry;
		wl_signal_add(&xsurf->events.set_geometry, &um->geometry);
		return;
	}

	struct wh_view *view = calloc(1, sizeof(*view));
	view->server = server;
	view->xsurf = xsurf;
	wl_list_init(&view->link);
	view->tree = wlr_scene_tree_create(server->layers[LAYER_WINDOWS]);
	view->tree->node.data = view;
	view->shadow = wlr_scene_shadow_create(view->tree, 1, 1, FRAME_RADIUS, SHADOW_SIGMA, SHADOW_COLOR);
	view->blur = wlr_scene_blur_create(view->tree, 1, 1);
	wlr_scene_blur_set_corner_radii(view->blur, FRAME_RADII);
	view->glass = wlr_scene_rect_create(view->tree, 1, 1, GLASS_ACTIVE);
	wlr_scene_rect_set_corner_radii(view->glass, FRAME_RADII);
	view->refl = wlr_scene_buffer_create(view->tree, frame_reflection_buffer());
	for (int i = 0; i < 4; i++) {
		view->inner_hi[i] = wlr_scene_rect_create(view->tree, 1, 1, INNER_HI);
		view->inner[i] = wlr_scene_rect_create(view->tree, 1, 1, INNER_LINE);
		view->edge[i] = wlr_scene_rect_create(view->tree, 1, 1, EDGE_DARK);
		view->edge_hi[i] = wlr_scene_rect_create(view->tree, 1, 1, EDGE_LIGHT);
		view_make_corner(view, i);
	}
	view->title_buf = wlr_scene_buffer_create(view->tree, NULL);
	for (int i = 0; i < 3; i++) view->btn[i] = frame_button_create(view->tree, i);
	view->content = wlr_scene_tree_create(view->tree);   /* the surface joins it once X11 associates one */
	wlr_scene_node_set_enabled(&view->tree->node, false);   /* no frame at 0,0 until the window has a surface and maps */

	view->set_title.notify = view_set_title;
	wl_signal_add(&xsurf->events.set_title, &view->set_title);
	view->set_app_id.notify = view_set_app_id;
	wl_signal_add(&xsurf->events.set_class, &view->set_app_id);
	view->x_icon.notify = x_set_icon;
	wl_signal_add(&xsurf->events.set_icon, &view->x_icon);
	view->x_associate.notify = x_associate;
	wl_signal_add(&xsurf->events.associate, &view->x_associate);
	view->x_dissociate.notify = x_dissociate;
	wl_signal_add(&xsurf->events.dissociate, &view->x_dissociate);
	view->x_configure.notify = x_request_configure;
	wl_signal_add(&xsurf->events.request_configure, &view->x_configure);
	view->x_minimize.notify = x_request_minimize;
	wl_signal_add(&xsurf->events.request_minimize, &view->x_minimize);
	view->x_activate.notify = x_request_activate;
	wl_signal_add(&xsurf->events.request_activate, &view->x_activate);
	view->destroy.notify = view_destroy;
	wl_signal_add(&xsurf->events.destroy, &view->destroy);
	view->request_move.notify = view_request_move;
	wl_signal_add(&xsurf->events.request_move, &view->request_move);
	view->request_resize.notify = x_request_resize;
	wl_signal_add(&xsurf->events.request_resize, &view->request_resize);
	view->request_maximize.notify = x_request_maximize;
	wl_signal_add(&xsurf->events.request_maximize, &view->request_maximize);
	view->request_fullscreen.notify = x_request_fullscreen;
	wl_signal_add(&xsurf->events.request_fullscreen, &view->request_fullscreen);

	view_frame_update(view);
}

static void xwayland_ready(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_server *server = wl_container_of(listener, server, xwayland_ready);
	wlr_xwayland_set_seat(server->xwayland, server->seat);
}

/* X11 clients find us through $DISPLAY, which everything we start (the shell, the Start menu's programs) inherits */
void server_init_xwayland(struct wh_server *server) {
	server->xwayland = wlr_xwayland_create(server->display, server->compositor, true);
	if (!server->xwayland) { wlr_log(WLR_ERROR, "XWayland did not start: X11 programs (Steam, Wine) will not run"); return; }
	server->new_xwayland_surface.notify = server_new_xwayland_surface;
	wl_signal_add(&server->xwayland->events.new_surface, &server->new_xwayland_surface);
	server->xwayland_ready.notify = xwayland_ready;
	wl_signal_add(&server->xwayland->events.ready, &server->xwayland_ready);
	wlr_xwayland_set_seat(server->xwayland, server->seat);
	setenv("DISPLAY", server->xwayland->display_name, 1);
	wlr_log(WLR_INFO, "XWayland on DISPLAY=%s", server->xwayland->display_name);
}

/* ---- popups (context menus, combo boxes, tooltips of xdg clients) ---- */

struct wh_popup {
	struct wl_list link;
	struct wlr_xdg_popup *popup;
	struct wh_server *server;
	struct wl_listener commit, destroy;
};
static struct wl_list popups = { &popups, &popups };   /* wh_popup.link; initialised before first use */

static void popup_commit(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_popup *p = wl_container_of(listener, p, commit);
	wlr_log(WLR_DEBUG, "xdg popup commit initial=%d mapped=%d geo=%d,%d %dx%d", p->popup->base->initial_commit,
		p->popup->base->surface->mapped, p->popup->current.geometry.x, p->popup->current.geometry.y,
		p->popup->current.geometry.width, p->popup->current.geometry.height);
	if (!p->popup->base->initial_commit) return;
	/* The client waits for this configure before it maps the popup: without it no menu ever appears.
	 * First keep it on the monitor its parent is on (xdg popup coordinates are relative to the parent). */
	struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(p->popup->parent);
	struct wlr_scene_tree *pt = parent ? parent->data : NULL;
	int lx, ly;
	if (pt && wlr_scene_node_coords(&pt->node, &lx, &ly)) {
		struct wlr_output *wo = wlr_output_layout_output_at(p->server->output_layout, lx, ly);
		if (!wo) wo = wlr_output_layout_output_at(p->server->output_layout, p->server->cursor->x, p->server->cursor->y);
		struct wlr_box ob;
		if (wo) {
			wlr_output_layout_get_box(p->server->output_layout, wo, &ob);
			struct wlr_box box = { ob.x - lx, ob.y - ly, ob.width, ob.height };
			wlr_xdg_popup_unconstrain_from_box(p->popup, &box);
		}
	}
	wlr_xdg_surface_schedule_configure(p->popup->base);
}

static void popup_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_popup *p = wl_container_of(listener, p, destroy);
	wlr_log(WLR_DEBUG, "xdg popup destroyed");
	wl_list_remove(&p->commit.link);
	wl_list_remove(&p->destroy.link);
	wl_list_remove(&p->link);
	free(p);
}

static void server_new_xdg_popup(struct wl_listener *listener, void *data) {
	struct wh_server *server = wl_container_of(listener, server, new_xdg_popup);
	struct wlr_xdg_popup *popup = data;
	struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(popup->parent);
	wlr_log(WLR_DEBUG, "xdg popup: parent %p tree %p", (void *)parent, parent ? parent->data : NULL);
	if (!parent) return;
	struct wlr_scene_tree *parent_tree = parent->data;
	if (!parent_tree) return;
	popup->base->data = wlr_scene_xdg_surface_create(parent_tree, popup->base);
	struct wh_popup *p = calloc(1, sizeof *p);
	p->popup = popup;
	p->server = server;
	p->commit.notify = popup_commit;
	wl_signal_add(&popup->base->surface->events.commit, &p->commit);
	p->destroy.notify = popup_destroy;
	wl_signal_add(&popup->events.destroy, &p->destroy);
	wl_list_insert(&popups, &p->link);
}

/* A press anywhere outside every popup dismisses them (the xdg_popup grab, in effect), but for a program's own tooltips. */
void view_popups_press(struct wh_server *server, struct wlr_surface *target) {
	(void)server;
	if (wl_list_empty(&popups)) return;
	if (target && wlr_xdg_popup_try_from_wlr_surface(wlr_surface_get_root_surface(target))) return;
	struct wh_popup *p, *tmp;
	struct wl_client *c = target ? wl_resource_get_client(target->resource) : NULL;
	wl_list_for_each_safe(p, tmp, &popups, link) {
		/* one without a grab (a tooltip) is its program's business when the press goes to that same program: Firefox takes
		 * our "popup done" for the click itself, and the button under the tooltip never got it */
		if (!p->popup->seat && c && c == wl_resource_get_client(p->popup->base->surface->resource)) continue;
		wlr_xdg_popup_destroy(p->popup);
	}
}

/* Force server-side decorations so clients drop their own title bars. */
static void deco_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, deco_destroy);
	wl_list_remove(&view->deco_destroy.link);
	wl_list_remove(&view->deco_request.link);
	view->deco = NULL;
}
/* a client that asks to draw its own title bar gets to: ours is hidden */
static void deco_request_mode(struct wl_listener *listener, void *data) {
	(void)data;
	struct wh_view *view = wl_container_of(listener, view, deco_request);
	if (!view->deco) return;
	bool csd = view->deco->requested_mode == WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE;
	if (view->deco->toplevel->base->initialized)
		wlr_xdg_toplevel_decoration_v1_set_mode(view->deco, csd ? WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE : WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	view_set_noframe(view, csd);
}

/* set_mode schedules a configure, which is only legal once the surface is
 * initialized; before that, the mode is applied on the initial commit. */
static void server_new_decoration(struct wl_listener *listener, void *data) {
	(void)listener;
	struct wlr_xdg_toplevel_decoration_v1 *deco = data;
	struct wlr_scene_tree *content = deco->toplevel->base->data;
	struct wh_view *view = content ? content->node.parent->node.data : NULL;
	if (!view) return;
	view->deco = deco;
	view->deco_destroy.notify = deco_destroy;
	wl_signal_add(&deco->events.destroy, &view->deco_destroy);
	view->deco_request.notify = deco_request_mode;
	wl_signal_add(&deco->events.request_mode, &view->deco_request);
	if (deco->toplevel->base->initialized)
		wlr_xdg_toplevel_decoration_v1_set_mode(deco,
			WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

void server_init_views(struct wh_server *server) {
	frame_init();
	wl_list_init(&server->views);
	server->toplevel_mgr = wlr_foreign_toplevel_manager_v1_create(server->display);
	server->xdg_shell = wlr_xdg_shell_create(server->display, 6);
	server->new_xdg_toplevel.notify = server_new_xdg_toplevel;
	wl_signal_add(&server->xdg_shell->events.new_toplevel, &server->new_xdg_toplevel);
	server->new_xdg_popup.notify = server_new_xdg_popup;
	wl_signal_add(&server->xdg_shell->events.new_popup, &server->new_xdg_popup);

	server->decoration_mgr = wlr_xdg_decoration_manager_v1_create(server->display);
	server->new_decoration.notify = server_new_decoration;
	wl_signal_add(&server->decoration_mgr->events.new_toplevel_decoration,
		&server->new_decoration);
}

