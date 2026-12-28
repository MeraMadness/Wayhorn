/* Aero frame art drawn with cairo/pango into ARGB buffers shown as scene
 * buffers: the window title (with the Vista glow) and the three caption
 * buttons as 3-state sprite sheets (normal, hover, pressed).
 * Metrics follow Vista's: 19px-tall buttons 29/27/49 wide, 6px right margin. */
#define _GNU_SOURCE
#include <drm_fourcc.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <cairo.h>
#include <fontconfig/fontconfig.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "wayhorn.h"
#include "../shell/ui.h"
#include "../shell/logon.h"
#include "../shell/logonlh.h"

/* ---------- a wlr_buffer backed by a cairo image surface ---------- */

struct pix_buffer {
	struct wlr_buffer base;
	cairo_surface_t *surf;
};

static void pix_destroy(struct wlr_buffer *b) {
	struct pix_buffer *p = wl_container_of(b, p, base);
	cairo_surface_destroy(p->surf);
	free(p);
}

static bool pix_begin(struct wlr_buffer *b, uint32_t flags, void **data,
		uint32_t *format, size_t *stride) {
	struct pix_buffer *p = wl_container_of(b, p, base);
	if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE) return false;
	*data = cairo_image_surface_get_data(p->surf);
	*format = DRM_FORMAT_ARGB8888; /* cairo ARGB32 = premultiplied, native endian */
	*stride = cairo_image_surface_get_stride(p->surf);
	return true;
}

static void pix_end(struct wlr_buffer *b) { (void)b; }

static const struct wlr_buffer_impl pix_impl = {
	.destroy = pix_destroy,
	.begin_data_ptr_access = pix_begin,
	.end_data_ptr_access = pix_end,
};

static struct pix_buffer *pix_new(int w, int h) {
	if (w < 1) w = 1;
	if (h < 1) h = 1;
	struct pix_buffer *p = calloc(1, sizeof *p);
	p->surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	wlr_buffer_init(&p->base, &pix_impl, w, h);
	return p;
}

/* ---------- fonts ---------- */

static const char *assets_dir(void) {
	const char *d = getenv("WAYHORN_ASSETS");
	return d ? d : "local-assets/wayhorn";
}

static const char *title_font = "Segoe UI 9";

static void load_fonts(void) {
	char path[1024];
	static const char *files[] = { "segoeui.ttf", "segoeuib.ttf" };
	bool ok = false;
	for (unsigned i = 0; i < sizeof files / sizeof *files; i++) {
		snprintf(path, sizeof path, "%s/%s", assets_dir(), files[i]);
		if (FcConfigAppFontAddFile(NULL, (const FcChar8 *)path)) ok = true;
	}
	if (!ok) {
		wlr_log(WLR_INFO, "Segoe UI not found in %s, falling back to Sans", assets_dir());
		title_font = "Sans 9";
	}
}

/* ---------- caption button sprites ---------- */

static struct pix_buffer *sheet[3];

static void path_button(cairo_t *cr, int which, double w, double h) {
	double r = 5;
	double bl = which == 0 ? r : 0, br = which == 2 ? r : 0;
	cairo_new_sub_path(cr);
	cairo_move_to(cr, 0, 0);
	cairo_line_to(cr, w, 0);
	cairo_line_to(cr, w, h - br);
	if (br) cairo_arc(cr, w - br, h - br, br, 0, M_PI / 2);
	else cairo_line_to(cr, w, h);
	cairo_line_to(cr, bl, h);
	if (bl) cairo_arc(cr, bl, h - bl, bl, M_PI / 2, M_PI);
	else cairo_line_to(cr, 0, h);
	cairo_close_path(cr);
}

static int glyph_dim;                                                  /* inactive window: pale glyphs */
static void glyph(cairo_t *cr, int which, double w, double h) {
	double cx = w / 2, cy = h / 2;
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	for (int pass = 0; pass < 2; pass++) {
		/* pass 0: dark outline, pass 1: white body */
		/* glyph sizes measured on a real Vista: minimize 11x4, maximize 11x9, close about 10 across */
		double grow = pass == 0 ? 1.0 : 0;
		if (pass == 0) cairo_set_source_rgba(cr, 0.27, 0.30, 0.40, glyph_dim ? 0.8 : 1);
		else cairo_set_source_rgba(cr, glyph_dim ? 0.93 : 1, glyph_dim ? 0.93 : 1, glyph_dim ? 0.95 : 1, 1);
		if (which == 0) {
			cairo_rectangle(cr, cx - 5 - grow, cy + 2 - grow, 10 + 2 * grow, 3 + 2 * grow);
			cairo_fill(cr);
		} else if (which == 1) {
			cairo_set_line_width(cr, 2.0 + 2 * grow);
			cairo_rectangle(cr, cx - 4.7, cy - 3.8, 9.4, 7.2);
			cairo_stroke(cr);
			if (pass == 1) cairo_rectangle(cr, cx - 5.2, cy - 4.4, 10.4, 2.0), cairo_fill(cr);
		} else {
			cairo_set_line_width(cr, 3.0 + 2 * grow);
			cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
			cairo_move_to(cr, cx - 4.4, cy - 4.4); cairo_line_to(cr, cx + 4.4, cy + 4.4);
			cairo_move_to(cr, cx + 4.4, cy - 4.4); cairo_line_to(cr, cx - 4.4, cy + 4.4);
			cairo_stroke(cr);
		}
	}
}

static void draw_button(cairo_t *cr, int which, int state, double w, double h) {
	if (state == 3) {                                      /* inactive window: flat translucent face, light outline, pale glyph */
		cairo_save(cr); path_button(cr, which, w, h); cairo_clip(cr); cairo_set_source_rgba(cr, 1, 1, 1, 0.10); cairo_paint(cr); cairo_restore(cr);
		cairo_save(cr); cairo_translate(cr, 0.5, 0.5); path_button(cr, which, w - 1, h - 1); cairo_set_line_width(cr, 1); cairo_set_source_rgba(cr, 0.85, 0.93, 0.95, 0.55); cairo_stroke(cr); cairo_restore(cr);
		glyph_dim = 1; glyph(cr, which, w, h); glyph_dim = 0; return;
	}
	/* measured on the real Vista caption buttons: a light upper half over a darker lower half that brightens
	 * toward the bottom; {upper top, upper bottom, lower top, lower bottom} per state, rgb 0..255 */
	static const int glass[3][12] = {
		{196, 220, 221,  172, 201, 203,  113, 157, 160,  132, 172, 184},
		{205, 236, 250,  170, 222, 240,   60, 170, 215,  120, 205, 238},
		{130, 165, 185,  110, 145, 168,   50,  90, 120,   70, 110, 140},
	};
	static const int red[3][12] = {
		{223, 166, 155,  214, 136, 121,  192,  70,  48,  199, 126, 102},
		{240, 192, 178,  235, 160, 140,  225,  84,  48,  242, 156, 116},
		{190, 110,  95,  175,  85,  70,  150,  40,  25,  165,  80,  60},
	};
	const int *c = (which == 2 ? red : glass)[state];
	double split = 8.0 / h;

	cairo_save(cr);
	path_button(cr, which, w, h);
	cairo_clip(cr);
	if (which == 2) {
		cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, h);
		cairo_pattern_add_color_stop_rgb(g, 1.0 / h, c[0] / 255.0, c[1] / 255.0, c[2] / 255.0);
		cairo_pattern_add_color_stop_rgb(g, split - 0.001, c[3] / 255.0, c[4] / 255.0, c[5] / 255.0);
		cairo_pattern_add_color_stop_rgb(g, split, c[6] / 255.0, c[7] / 255.0, c[8] / 255.0);
		cairo_pattern_add_color_stop_rgb(g, 1.0, c[9] / 255.0, c[10] / 255.0, c[11] / 255.0);
		cairo_set_source(cr, g);
		cairo_paint(cr);
		cairo_pattern_destroy(g);
	} else {
		/* Minimize / Maximize are translucent glass over the frame colour (measured on the VM: the upper half is ~55% white
		 * fading to 35%, the lower half ~11% black fading out), so they take the window colour instead of a fixed teal */
		static const double ov[3][4][4] = {              /* per state: upper top, upper bottom, lower top, lower bottom (r,g,b,a) */
			{ {1, 1, 1, 0.55}, {1, 1, 1, 0.36}, {0, 0, 0, 0.12}, {1, 1, 1, 0.06} },
			{ {1, 1, 1, 0.62}, {0.75, 0.93, 1, 0.45}, {0.15, 0.65, 0.95, 0.60}, {0.45, 0.85, 1, 0.45} },
			{ {1, 1, 1, 0.25}, {1, 1, 1, 0.15}, {0, 0, 0, 0.32}, {0, 0, 0, 0.14} },
		};
		const double (*o)[4] = ov[state];
		cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, h);
		cairo_pattern_add_color_stop_rgba(g, 1.0 / h, o[0][0], o[0][1], o[0][2], o[0][3]);
		cairo_pattern_add_color_stop_rgba(g, split - 0.001, o[1][0], o[1][1], o[1][2], o[1][3]);
		cairo_pattern_add_color_stop_rgba(g, split, o[2][0], o[2][1], o[2][2], o[2][3]);
		cairo_pattern_add_color_stop_rgba(g, 1.0, o[3][0], o[3][1], o[3][2], o[3][3]);
		cairo_set_source(cr, g);
		cairo_paint(cr);
		cairo_pattern_destroy(g);
	}
	cairo_restore(cr);

	/* white highlight along the top, then the dark outline: bluish at the sides, teal along the bottom */
	cairo_save(cr);
	cairo_translate(cr, 0.5, 0.5);
	path_button(cr, which, w - 1, h - 1);
	cairo_set_line_width(cr, 1);
	cairo_set_source_rgba(cr, 0.28, 0.32, 0.38, 1);
	cairo_stroke(cr);
	cairo_restore(cr);
	cairo_save(cr);
	cairo_translate(cr, 1.5, 1.5);
	path_button(cr, which, w - 3, h - 3);
	cairo_set_line_width(cr, 1);
	cairo_set_source_rgba(cr, 1, 1, 1, which == 2 ? 0.30 : 0.40);
	cairo_stroke(cr);
	cairo_restore(cr);
	cairo_set_source_rgba(cr, 0.99, 0.99, 0.99, 1);
	cairo_rectangle(cr, 1, 0, w - 2, 1);
	cairo_fill(cr);
	cairo_set_source_rgba(cr, which == 2 ? 0.35 : 0.2, which == 2 ? 0.18 : 0.28, which == 2 ? 0.14 : 0.29, 1);
	cairo_rectangle(cr, which == 0 ? 3 : 1, h - 1, w - (which == 0 ? 3 : 1) - (which == 2 ? 3 : 1), 1);
	cairo_fill(cr);

	glyph(cr, which, w, h);
}

static int btn_w[3] = { BTN_MIN_W, BTN_MAX_W, BTN_CLOSE_W }, btn_h = BTN_H;   /* this scheme's caption buttons */

/* the caption buttons: Aero's (29/27/49 x 20, 7 px from the right), Basic's (three 28 x 15 with 2 px gaps, 10 px in, measured
   in the VM) and Classic's (16 x 14, min and max touching, 2 px before close, in the 4 px inset frame) */
static bool crystal_pics(void);
void frame_button_layout(int w, int x[3], int *y, int bw[3], int *bh) {
	if (g_scheme == SCHEME_BASIC) {
		bw[0] = bw[1] = bw[2] = 28; *bh = 15; *y = 10;
		x[2] = w - 10 - 28; x[1] = x[2] - 30; x[0] = x[1] - 30;
	} else if (g_scheme >= SCHEME_STANDARD) {
		bw[0] = bw[1] = bw[2] = 16; *bh = 14; *y = 10;
		x[2] = w - 4 - 4 - 2 - 16; x[1] = x[2] - 2 - 16; x[0] = x[1] - 16;
	} else if (g_lhglass) {                               /* 4074: 28 + 27 + 44 x 15, touching, hung from the top edge */
		bw[0] = 28; bw[1] = 27; bw[2] = 44; *bh = 15; *y = 0;
		x[2] = w - BTN_MARGIN - 44; x[1] = x[2] - 27; x[0] = x[1] - 28;
	} else if (g_crystal && !crystal_pics()) {           /* a small strip of three, hanging from the top edge; a style with its own pictures has the normal size */
		bw[0] = bw[1] = 21; bw[2] = 26; *bh = 12; *y = 1;
		x[2] = w - BTN_MARGIN - 26; x[1] = x[2] - 21; x[0] = x[1] - 21;
	} else {
		bw[0] = BTN_MIN_W; bw[1] = BTN_MAX_W; bw[2] = BTN_CLOSE_W; *bh = BTN_H; *y = FRAME_BTN_TOP;
		x[2] = w - BTN_MARGIN - BTN_CLOSE_W; x[1] = x[2] - BTN_MAX_W; x[0] = x[1] - BTN_MIN_W;
	}
}

/* ---- Vista Basic and Classic ----
 * Basic is drawn with aero.msstyles' own Window bitmaps (tools/assets-map.txt "basic/"): the caption, the three edges and the
 * caption buttons, each 9-sliced with the theme's sizing margins. Classic and Standard are drawn: the grey 3D edge and the
 * caption gradient of their colour schemes, inside the same 8 / 27 px box as Aero (Classic's own frame is 4 / 23 px, so the
 * outer 4 px stay transparent and still work as the resize border). */
/* An imported visual style (tools/msstyles-import.py; appearance "visual_style=<dir>") replaces these pictures, its style.ini
   their sizing margins, state counts and caption text colours. */
char g_style_dir[1024];
bool g_frame_titles;                  /* build 5048: Explorer's windows have their name in the caption */
static cairo_surface_t *cimg[7]; static char cimg_dir[1024];
static bool g_glass_btn;              /* the style brings its own caption buttons for the glass (tools/vista-theme.py) */
bool g_crystal;                       /* the style is Crystal (shell/styles/crystal): clear glass, small caption buttons */
bool g_lhglass;                       /* build 4074's Aero with its compositor: its own small caption buttons, a glass taskbar and Sidebar */
#define LHGLASS (g_lhglass && g_scheme == SCHEME_AERO)
#define CRYSTAL (g_crystal && g_scheme == SCHEME_AERO)
static cairo_surface_t *bimg[11]; static bool btried[11];
static int bmarg[7][4] = { { 28, 35, 9, 17 }, { 2, 1, 91, 0 }, { 1, 2, 91, 0 }, { 2, 2, 0, 2 }, { 2, 2, 7, 7 }, { 2, 2, 7, 7 }, { 2, 2, 7, 7 } };
static int bcount[11] = { 2, 2, 2, 2, 8, 8, 8, 8, 8, 8, 8 };
static double btext[2][3] = { { 0, 0, 0 }, { 0.28, 0.30, 0.32 } };
static const char *bname[11] = { "caption", "frame_left", "frame_right", "frame_bottom", "btn_min", "btn_max", "btn_close", "glyph_min", "glyph_max", "glyph_close", "glyph_restore" };
void frame_style_reload(void) {
	for (int i = 0; i < 11; i++) { if (bimg[i]) cairo_surface_destroy(bimg[i]); bimg[i] = NULL; btried[i] = false; }
	static const int m0[7][4] = { { 28, 35, 9, 17 }, { 2, 1, 91, 0 }, { 1, 2, 91, 0 }, { 2, 2, 0, 2 }, { 2, 2, 7, 7 }, { 2, 2, 7, 7 }, { 2, 2, 7, 7 } };
	memcpy(bmarg, m0, sizeof bmarg);
	for (int i = 0; i < 11; i++) bcount[i] = i < 4 ? 2 : 8;
	btext[0][0] = btext[0][1] = btext[0][2] = 0; btext[1][0] = 0.28; btext[1][1] = 0.30; btext[1][2] = 0.32;
	g_lhglass = false; g_crystal = false; g_frame_titles = false; g_glass_btn = false; cimg_dir[0] = 1; cimg_dir[1] = 0;      /* read the pictures again, the style may have been installed anew */
	if (!g_style_dir[0]) return;
	char p[1200], line[256]; snprintf(p, sizeof p, "%s/style.ini", g_style_dir);
	FILE *f = fopen(p, "r");
	while (f && fgets(line, sizeof line, f)) {
		for (int i = 0; i < 11; i++) {
			size_t n = strlen(bname[i]); int a, b, c, d;
			if (strncmp(line, bname[i], n) || line[n] != '.') continue;
			if (sscanf(line + n, ".count=%d", &a) == 1 && a > 0) bcount[i] = a;
			else if (i < 7 && sscanf(line + n, ".margins=%d %d %d %d", &a, &b, &c, &d) == 4) { bmarg[i][0] = a; bmarg[i][1] = b; bmarg[i][2] = c; bmarg[i][3] = d; }
		}
		unsigned r, g, b;
		if (!strncmp(line, "crystal.band=", 13)) g_crystal = true;
		if (!strncmp(line, "lhglass.on=", 11)) g_lhglass = true;
		if (!strncmp(line, "glass.buttons=1", 15)) g_glass_btn = true;
		if (!strncmp(line, "frame.titles=1", 14)) g_frame_titles = true;
		if (sscanf(line, "captiontext=#%02x%02x%02x", &r, &g, &b) == 3) { btext[0][0] = r / 255.0; btext[0][1] = g / 255.0; btext[0][2] = b / 255.0; }
		else if (sscanf(line, "inactivecaptiontext=#%02x%02x%02x", &r, &g, &b) == 3) { btext[1][0] = r / 255.0; btext[1][1] = g / 255.0; btext[1][2] = b / 255.0; }
	}
	if (f) fclose(f);
}
static cairo_surface_t *basic_img(int i) {
	const char **n = bname; cairo_surface_t **s = bimg; bool *tried = btried;
	if (!tried[i]) {
		tried[i] = true;
		char p[1200];
		if (g_style_dir[0]) snprintf(p, sizeof p, "%s/basic/%s.png", g_style_dir, n[i]);
		else snprintf(p, sizeof p, "%s/basic/%s.png", assets_dir(), n[i]);
		if (g_style_dir[0] && access(p, R_OK) != 0) snprintf(p, sizeof p, "%s/basic/%s.png", assets_dir(), n[i]);   /* a part the style lacks */
		cairo_surface_t *x = cairo_image_surface_create_from_png(p);
		if (cairo_surface_status(x) == CAIRO_STATUS_SUCCESS) s[i] = x; else cairo_surface_destroy(x);
	}
	return s[i];
}
/* one state of a vertically stacked image, 9-sliced into (x, y, w, h) */
static void nine_state(cairo_t *cr, cairo_surface_t *s, int nstates, int state, double x, double y, double w, double h, int l, int r, int t, int b) {
	if (!s || w <= 0 || h <= 0) return;
	int iw = cairo_image_surface_get_width(s), sh = cairo_image_surface_get_height(s) / nstates, sy0 = state * sh;
	if (t + b > h) { t = (int)(h * t / (double)(t + b)); b = (int)h - t; }
	if (l + r > w) { l = (int)(w / 2); r = (int)w - l; }
	double sx[4] = { 0, l, iw - r, iw }, sy[4] = { 0, t, sh - b, sh }, dx[4] = { x, x + l, x + w - r, x + w }, dy[4] = { y, y + t, y + h - b, y + h };
	for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) {
		double sw = sx[i + 1] - sx[i], shh = sy[j + 1] - sy[j], dw = dx[i + 1] - dx[i], dh = dy[j + 1] - dy[j];
		if (sw <= 0 || shh <= 0 || dw <= 0 || dh <= 0) continue;
		cairo_save(cr);
		cairo_rectangle(cr, dx[i], dy[j], dw, dh); cairo_clip(cr);
		cairo_translate(cr, dx[i], dy[j]); cairo_scale(cr, dw / sw, dh / shh);
		cairo_set_source_surface(cr, s, -sx[i], -(sy0 + sy[j]));
		cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
		cairo_paint(cr); cairo_restore(cr);
	}
}
struct classic_colors { double face[3], cap[3], cap2[3], icap[3], icap2[3], text[3], itext[3]; };
static const struct classic_colors *classic_colors(void) {      /* Vista's Windows Classic and Windows Standard schemes */
	static const struct classic_colors classic = { { 192, 192, 192 }, { 0, 0, 128 }, { 16, 132, 208 }, { 128, 128, 128 }, { 192, 192, 192 }, { 255, 255, 255 }, { 192, 192, 192 } };
	static const struct classic_colors standard = { { 212, 208, 200 }, { 10, 36, 106 }, { 166, 202, 240 }, { 128, 128, 128 }, { 192, 192, 192 }, { 255, 255, 255 }, { 212, 208, 200 } };
	return g_scheme == SCHEME_STANDARD ? &standard : &classic;
}
static void rgb255(cairo_t *cr, const double c[3]) { cairo_set_source_rgb(cr, c[0] / 255, c[1] / 255, c[2] / 255); }
/* Classic's raised edge: light / white on the top and left, dark grey / black on the bottom and right */
static void classic_edge(cairo_t *cr, double x, double y, double w, double h, const double face[3], bool pressed) {
	double hi[3] = { 255, 255, 255 }, sh[3] = { 128, 128, 128 }, dk[3] = { 0, 0, 0 };
	rgb255(cr, face); cairo_rectangle(cr, x, y, w, h); cairo_fill(cr);
	if (pressed) {
		rgb255(cr, dk); cairo_rectangle(cr, x, y, w, 1); cairo_fill(cr); cairo_rectangle(cr, x, y, 1, h); cairo_fill(cr);
		rgb255(cr, hi); cairo_rectangle(cr, x, y + h - 1, w, 1); cairo_fill(cr); cairo_rectangle(cr, x + w - 1, y, 1, h); cairo_fill(cr);
		rgb255(cr, sh); cairo_rectangle(cr, x + 1, y + 1, w - 2, 1); cairo_fill(cr); cairo_rectangle(cr, x + 1, y + 1, 1, h - 2); cairo_fill(cr);
		return;
	}
	rgb255(cr, face); cairo_rectangle(cr, x, y, w, 1); cairo_fill(cr); cairo_rectangle(cr, x, y, 1, h); cairo_fill(cr);
	rgb255(cr, hi); cairo_rectangle(cr, x + 1, y + 1, w - 2, 1); cairo_fill(cr); cairo_rectangle(cr, x + 1, y + 1, 1, h - 2); cairo_fill(cr);
	rgb255(cr, dk); cairo_rectangle(cr, x, y + h - 1, w, 1); cairo_fill(cr); cairo_rectangle(cr, x + w - 1, y, 1, h); cairo_fill(cr);
	rgb255(cr, sh); cairo_rectangle(cr, x + 1, y + h - 2, w - 2, 1); cairo_fill(cr); cairo_rectangle(cr, x + w - 2, y + 1, 1, h - 2); cairo_fill(cr);
}
struct wlr_buffer *frame_skin_buffer(int w, int h, bool focused) {
	struct pix_buffer *p = pix_new(w, h);
	cairo_t *cr = cairo_create(p->surf);
	int st = focused ? 0 : 1;
	if (g_scheme == SCHEME_BASIC) {
		#define BM(k) bmarg[k][0], bmarg[k][1], bmarg[k][2], bmarg[k][3]
		{ cairo_surface_t *cap = basic_img(0);                    /* opaque frames: what a program leaves transparent (Vista's glass, as   */
		  if (cap) {                                              /* Explorer's address row) is the caption's lowest colour, as in Basic   */
			cairo_surface_flush(cap);
			int cw = cairo_image_surface_get_width(cap), ch = cairo_image_surface_get_height(cap) / (bcount[0] > 0 ? bcount[0] : 1), cs = cairo_image_surface_get_stride(cap);
			const unsigned char *px = cairo_image_surface_get_data(cap) + (size_t)(st * ch + ch - 2) * cs + (size_t)(cw / 2) * 4;
			double a = px[3] / 255.0;
			if (a > 0.5) { cairo_set_source_rgb(cr, px[2] / 255.0 / a, px[1] / 255.0 / a, px[0] / 255.0 / a);
				cairo_rectangle(cr, FRAME_BORDER, FRAME_TITLE, w - 2 * FRAME_BORDER, h - FRAME_TITLE - FRAME_BORDER); cairo_fill(cr); }
		  } }
		nine_state(cr, basic_img(1), bcount[1], st, 0, 0, FRAME_BORDER, h, BM(1));           /* the edges run from the top: */
		nine_state(cr, basic_img(2), bcount[2], st, w - FRAME_BORDER, 0, FRAME_BORDER, h, BM(2));   /* the caption covers their start */
		nine_state(cr, basic_img(3), bcount[3], st, 0, h - FRAME_BORDER, w, FRAME_BORDER, BM(3));
		nine_state(cr, basic_img(0), bcount[0], st, 0, 0, w, FRAME_TITLE, BM(0));
		if (!basic_img(0)) {                                     /* no art: Basic's colours */
			cairo_set_source_rgb(cr, focused ? 0.73 : 0.84, focused ? 0.82 : 0.88, focused ? 0.92 : 0.93); cairo_paint(cr);
		}
	} else {
		const struct classic_colors *c = classic_colors();
		double x = 4, y = 4, fw = w - 8, fh = h - 8;
		classic_edge(cr, x, y, fw, fh, c->face, false);
		cairo_pattern_t *g = cairo_pattern_create_linear(x + 4, 0, x + fw - 4, 0);   /* the caption, 18 px, left to right */
		const double *a = focused ? c->cap : c->icap, *b = focused ? c->cap2 : c->icap2;
		cairo_pattern_add_color_stop_rgb(g, 0, a[0] / 255, a[1] / 255, a[2] / 255);
		cairo_pattern_add_color_stop_rgb(g, 1, b[0] / 255, b[1] / 255, b[2] / 255);
		cairo_set_source(cr, g); cairo_rectangle(cr, x + 4, y + 4, fw - 8, 18); cairo_fill(cr); cairo_pattern_destroy(g);
	}
	cairo_destroy(cr);
	cairo_surface_flush(p->surf);
	return &p->base;
}

/* the real art (local-assets/wayhorn/caption: body per state + glyph); NULL-safe, the drawn version is the fallback */
static cairo_surface_t *cap_png(const char *name) {
	char p[1200]; bool own = false;
	if (g_style_dir[0] && g_scheme == SCHEME_AERO) { snprintf(p, sizeof p, "%s/assets/caption/%s.png", g_style_dir, name); own = access(p, R_OK) == 0; }   /* build 5259's */
	if (!own) snprintf(p, sizeof p, "%s/caption/%s.png", assets_dir(), name);
	cairo_surface_t *s = cairo_image_surface_create_from_png(p);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return NULL; }
	return s;
}
static bool draw_real_button(cairo_t *cr, int which, int state, double w, double h) {
	if (g_scheme == SCHEME_BASIC && basic_img(4 + which)) {     /* Basic: the theme's button and glyph, 8 states each */
		bool restore = which == 1 && state >= 4; int s = state & 3;
		int ts = s == 3 ? 4 : s;                                 /* unfocused: the inactive normal state */
		int bc = bcount[4 + which]; if (ts >= bc) ts = bc > 4 ? ts : ts & 3;
		nine_state(cr, basic_img(4 + which), bc, ts < bc ? ts : 0, 0, 0, w, h, BM(4 + which));
		int gi = restore ? 10 : 7 + which;
		cairo_surface_t *gl = basic_img(gi);
		if (gl) { int gc = bcount[gi] > 0 ? bcount[gi] : 8; if (ts >= gc) ts = 0; int gw = cairo_image_surface_get_width(gl), gh = cairo_image_surface_get_height(gl) / gc;
			cairo_save(cr); cairo_rectangle(cr, floor((w - gw) / 2), floor((h - gh) / 2), gw, gh); cairo_clip(cr);
			cairo_set_source_surface(cr, gl, floor((w - gw) / 2), floor((h - gh) / 2) - ts * gh); cairo_paint(cr); cairo_restore(cr); }
		return true;
	}
	if (g_scheme >= SCHEME_STANDARD) {                           /* Classic: a grey 3D button with a black glyph */
		bool restore = which == 1 && state >= 4; int s = state & 3;
		const struct classic_colors *c = classic_colors();
		classic_edge(cr, 0, 0, w, h, c->face, s == 2);
		double o = s == 2 ? 1 : 0;
		cairo_set_source_rgb(cr, 0, 0, 0);
		if (which == 0) { cairo_rectangle(cr, 4 + o, 9 + o, 6, 2); cairo_fill(cr); }
		else if (which == 2) {
			for (int k = 0; k < 7; k++) { cairo_rectangle(cr, 4 + k + o, 3 + k + o, 2, 1); cairo_fill(cr); cairo_rectangle(cr, 10 - k + o, 3 + k + o, 2, 1); cairo_fill(cr); }
		} else if (!restore) {
			cairo_rectangle(cr, 3.5 + o, 2.5 + o, 8, 8); cairo_set_line_width(cr, 1); cairo_stroke(cr); cairo_rectangle(cr, 3 + o, 3 + o, 9, 1); cairo_fill(cr);
		} else {
			cairo_set_line_width(cr, 1);
			cairo_rectangle(cr, 5.5 + o, 2.5 + o, 5, 5); cairo_stroke(cr); cairo_rectangle(cr, 5 + o, 3 + o, 6, 1); cairo_fill(cr);
			rgb255(cr, c->face); cairo_rectangle(cr, 3 + o, 5 + o, 6, 6); cairo_fill(cr);
			cairo_set_source_rgb(cr, 0, 0, 0); cairo_rectangle(cr, 3.5 + o, 5.5 + o, 5, 5); cairo_stroke(cr); cairo_rectangle(cr, 3 + o, 6 + o, 6, 1); cairo_fill(cr);
		}
		return true;
	}
	static const char *bn[3] = { "minimize", "maximize", "close" };
	static const char *sn[4] = { "normal", "hover", "active", "normal" };
	static const char *gs[4] = { "normal", "hover", "active", "disabled" };
	bool restore = which == 1 && state >= 4;                       /* a maximized window: the restore glyph on the same button */
	if (restore) state -= 4;
	char n[64];
	snprintf(n, sizeof n, "%s_%s_%s", state == 3 ? "unfocused" : "focused", bn[which], sn[state]);
	cairo_surface_t *body = cap_png(n);
	snprintf(n, sizeof n, "glyph_%s_%s", restore ? "restore" : bn[which], gs[state]);
	cairo_surface_t *gl = cap_png(n);
	if (!body) { if (gl) cairo_surface_destroy(gl); return false; }
	if (g_basic) {                                                 /* Vista Basic: a flat bevelled button, red for close */
		bool cl = which == 2, hv = state == 1, dn = state == 2, un = state == 3;
		double r = cl ? 0.87 : 0.745, g = cl ? 0.57 : 0.83, b = cl ? 0.52 : 0.91;      /* the light upper half */
		double k = dn ? 0.86 : hv ? 1.06 : un ? 1.04 : 1.0;
		cairo_new_path(cr);
		cairo_arc(cr, w - 2.5, 2.5, 2, -M_PI / 2, 0); cairo_arc(cr, w - 2.5, h - 2.5, 2, 0, M_PI / 2);
		cairo_arc(cr, 2.5, h - 2.5, 2, M_PI / 2, M_PI); cairo_arc(cr, 2.5, 2.5, 2, M_PI, 1.5 * M_PI); cairo_close_path(cr);
		cairo_pattern_t *gp = cairo_pattern_create_linear(0, 0, 0, h);
		double lo[3] = { cl ? 0.74 : 0.57, cl ? 0.27 : 0.68, cl ? 0.18 : 0.79 };      /* the darker lower band */
		cairo_pattern_add_color_stop_rgb(gp, 0, fmin(r * k, 1), fmin(g * k, 1), fmin(b * k, 1));
		cairo_pattern_add_color_stop_rgb(gp, 0.47, fmin(r * k, 1), fmin(g * k, 1), fmin(b * k, 1));
		cairo_pattern_add_color_stop_rgb(gp, 0.50, lo[0] * k > 1 ? 1 : lo[0] * k, lo[1] * k, lo[2] * k);
		cairo_pattern_add_color_stop_rgb(gp, 0.85, lo[0] * k > 1 ? 1 : lo[0] * k, lo[1] * k, lo[2] * k);
		cairo_pattern_add_color_stop_rgb(gp, 1, fmin(lo[0] * k * 1.25, 1), fmin(lo[1] * k * 1.25, 1), fmin(lo[2] * k * 1.25, 1));
		cairo_set_source(cr, gp); cairo_fill_preserve(cr); cairo_pattern_destroy(gp);
		if (cl) cairo_set_source_rgb(cr, 0.26, 0.08, 0.13); else cairo_set_source_rgb(cr, 0.36, 0.43, 0.53);
		cairo_set_line_width(cr, 1); cairo_stroke(cr);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.45);
		cairo_rectangle(cr, 1.5, 1.5, w - 3, h - 3); cairo_set_line_width(cr, 1); cairo_stroke(cr);
	} else {
	cairo_set_source_surface(cr, body, 0, 0); cairo_paint(cr);
	}
	if (gl) {
		double gw = cairo_image_surface_get_width(gl), gh = cairo_image_surface_get_height(gl);
		cairo_set_source_surface(cr, gl, floor((w - gw) / 2), floor((h - gh) / 2) - 1); cairo_paint(cr);
		cairo_surface_destroy(gl);
	}
	cairo_surface_destroy(body);
	(void)h;
	return true;
}

/* the style's own caption buttons, if it brings them (tools/setup-aerovg.sh): four states each, the glyphs too */
static bool crystal_pics(void) {
	static const char *const n[7] = { "btn_min", "btn_max", "btn_close", "glyph_min", "glyph_max", "glyph_close", "glyph_restore" };
	if (strcmp(cimg_dir, g_style_dir)) {
		snprintf(cimg_dir, sizeof cimg_dir, "%s", g_style_dir);
		for (int i = 0; i < 7; i++) {
			if (cimg[i]) cairo_surface_destroy(cimg[i]);
			char p[1200]; snprintf(p, sizeof p, "%s/%s/%s.png", cimg_dir, g_crystal ? "crystal" : "glass", n[i]);
			cimg[i] = cairo_image_surface_create_from_png(p);
			if (cairo_surface_status(cimg[i]) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(cimg[i]); cimg[i] = NULL; }
		}
	}
	for (int i = 0; i < 7; i++) if (!cimg[i]) return false;
	return true;
}
/* Crystal's caption buttons: a clear cell with a thin light line, a chevron down / up or a cross; blue (Close: red) under the pointer.
 * States: normal, hot, pressed, inactive window; for the middle one 4 to 7 the same on a maximized window */
static void draw_crystal_button(cairo_t *cr, int which, int s, double w, double h) {
	int st = s & 3; bool restore = which == 1 && s >= 4;
	if (crystal_pics()) {
		int m = which == 2 ? 20 : 12; if (m * 2 > w) m = (int)w / 2 - 1;
		nine_state(cr, cimg[which], 4, st, 0, 0, w, h, m, m, 6, 8);
		cairo_surface_t *gl = cimg[restore ? 6 : 3 + which]; int gw = cairo_image_surface_get_width(gl), gh = cairo_image_surface_get_height(gl) / 4;
		double gx = floor((w - gw) / 2 + (which == 0 ? 1 : 0)), gy = floor((h - gh) / 2) - (gh > 14 ? 1 : which == 2 ? 2 : 3);     /* the pictures leave room above */
		cairo_save(cr); cairo_rectangle(cr, gx, gy < 0 ? 0 : gy, gw, gy < 0 ? gh + gy : gh); cairo_clip(cr); cairo_set_source_surface(cr, gl, gx, gy - st * gh); cairo_paint(cr); cairo_restore(cr);
		return;
	}
	static const double hot[3] = { 0.20, 0.52, 0.92 }, red[3] = { 0.86, 0.22, 0.14 }; const double *c = which == 2 ? red : hot;
	cairo_new_path(cr); cairo_set_line_width(cr, 1);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, h);
	if (st == 1 || st == 2) { double k = st == 2 ? 0.65 : 1; cairo_pattern_add_color_stop_rgba(g, 0, c[0] * k + 0.25, c[1] * k + 0.25, c[2] * k + 0.08, 0.9); cairo_pattern_add_color_stop_rgba(g, 0.5, c[0] * k, c[1] * k, c[2] * k, 0.9); cairo_pattern_add_color_stop_rgba(g, 1, c[0] * k + 0.15, c[1] * k + 0.2, c[2] * k + 0.08, 0.9); }
	else { double a = st == 3 ? 0.5 : 1; cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.42 * a); cairo_pattern_add_color_stop_rgba(g, 0.5, 1, 1, 1, 0.16 * a); cairo_pattern_add_color_stop_rgba(g, 0.51, 0, 0, 0, 0.16 * a); cairo_pattern_add_color_stop_rgba(g, 1, 0, 0, 0, 0.04 * a); }
	cairo_set_source(cr, g); cairo_rectangle(cr, 0, 0, w, h); cairo_fill(cr); cairo_pattern_destroy(g);
	double x0 = which == 0 ? 0.5 : -0.5;                      /* neighbours share the line between them */
	cairo_rectangle(cr, x0, -0.5, w - 0.5 - x0, h); cairo_set_source_rgba(cr, 1, 1, 1, st == 3 ? 0.40 : 0.75); cairo_stroke(cr);
	double cx = floor(w / 2) + 0.5, cy = h / 2 - 0.5;
	for (int pass = 0; pass < 2; pass++) {                    /* a dark edge under the white glyph */
		cairo_set_line_width(cr, pass ? 1.6 : 3.4); if (pass) cairo_set_source_rgba(cr, 1, 1, 1, st == 3 ? 0.7 : 1); else cairo_set_source_rgba(cr, 0, 0, 0, st == 3 ? 0.35 : 0.65);
		if (which == 2) { cairo_move_to(cr, cx - 3, cy - 3); cairo_line_to(cr, cx + 3, cy + 3); cairo_move_to(cr, cx + 3, cy - 3); cairo_line_to(cr, cx - 3, cy + 3); }
		else if (restore) { cairo_rectangle(cr, cx - 3, cy - 2, 6, 4); }
		else { double d = which == 0 ? 1 : -1; cairo_move_to(cr, cx - 3.5, cy - 1.5 * d); cairo_line_to(cr, cx, cy + 1.8 * d); cairo_line_to(cr, cx + 3.5, cy - 1.5 * d); }
		cairo_stroke(cr);
	}
}
/* 4074's: four states each (normal, hot, pressed, inactive window), the glyph is in the picture */
static bool draw_lh_button(cairo_t *cr, int which, int s, double w, double h) {
	static const char *const n[4] = { "btn_min", "btn_max", "btn_close", "btn_restore" };
	char p[1200]; snprintf(p, sizeof p, "%s/lhglass/%s.png", g_style_dir, n[which == 1 && s >= 4 ? 3 : which]);
	cairo_surface_t *i = cairo_image_surface_create_from_png(p); bool ok = cairo_surface_status(i) == CAIRO_STATUS_SUCCESS;
	if (ok) { double sh = cairo_image_surface_get_height(i) / 4; cairo_save(cr); cairo_rectangle(cr, 0, 0, w, h); cairo_clip(cr); cairo_set_source_surface(cr, i, 0, -(s & 3) * sh); cairo_paint(cr); cairo_restore(cr); }
	cairo_surface_destroy(i); return ok;
}
static void build_sheets(void) {
	{ int x[3], y; frame_button_layout(400, x, &y, btn_w, &btn_h); }
	for (int which = 0; which < 3; which++) {
		struct pix_buffer *p = pix_new(btn_w[which], btn_h * 8);
		cairo_t *cr = cairo_create(p->surf);
		for (int s = 0; s < (which == 1 ? 8 : 4); s++) {
			cairo_save(cr);
			cairo_translate(cr, 0, s * btn_h);
			if (LHGLASS && draw_lh_button(cr, which, s, btn_w[which], btn_h)) { }
			else if (CRYSTAL || (g_glass_btn && g_scheme == SCHEME_AERO && crystal_pics())) draw_crystal_button(cr, which, s, btn_w[which], btn_h);
			else if (!draw_real_button(cr, which, s, btn_w[which], btn_h)) draw_button(cr, which, s & 3, btn_w[which], btn_h);
			cairo_restore(cr);
		}
		cairo_destroy(cr);
		cairo_surface_flush(p->surf);
		sheet[which] = p;
	}
}

/* the scheme changed (Aero <-> Vista Basic): redraw the button art and hand the new sheets to every window */
void frame_rebuild_sheets(struct wl_list *views) {
	struct pix_buffer *old[3] = { sheet[0], sheet[1], sheet[2] };
	build_sheets();
	struct wh_view *v;
	wl_list_for_each(v, views, link) {
		for (int i = 0; i < 3; i++) if (v->btn[i]) wlr_scene_buffer_set_buffer(v->btn[i], &sheet[i]->base);
		if (v->btn[0]) view_update_buttons(v);                          /* the new sheets' size and state */
		if (v->title_buf) frame_title_update(v);
	}
	for (int i = 0; i < 3; i++) if (old[i]) wlr_buffer_drop(&old[i]->base);
}

void frame_init(void) {
	load_fonts();
	build_sheets();
}

struct wlr_scene_buffer *frame_button_create(struct wlr_scene_tree *parent, int which) {
	struct wlr_scene_buffer *sb = wlr_scene_buffer_create(parent, &sheet[which]->base);
	frame_button_set_state(sb, which, 0);
	return sb;
}

void frame_button_set_state(struct wlr_scene_buffer *sb, int which, int state) {
	struct wlr_fbox box = { 0, state * btn_h, btn_w[which], btn_h };
	wlr_scene_buffer_set_source_box(sb, &box);
	wlr_scene_buffer_set_dest_size(sb, btn_w[which], btn_h);
}

/* ---------- title ---------- */

/* icon, title text with the Vista glow and the top highlight, drawn into cr (w = frame width) */
static void draw_title_into(cairo_t *cr, struct wh_view *view, int w) {

	if (g_basic && g_scheme == SCHEME_AERO) {        /* (the old Basic, from transparency=0 alone): a flat blue gradient */
		cairo_pattern_t *gp = cairo_pattern_create_linear(0, 0, 0, FRAME_TITLE);
		if (view->focused) { cairo_pattern_add_color_stop_rgb(gp, 0, 152 / 255., 180 / 255., 208 / 255.); cairo_pattern_add_color_stop_rgb(gp, 1, 186 / 255., 210 / 255., 234 / 255.); }
		else { cairo_pattern_add_color_stop_rgb(gp, 0, 190 / 255., 206 / 255., 224 / 255.); cairo_pattern_add_color_stop_rgb(gp, 1, 214 / 255., 224 / 255., 238 / 255.); }
		cairo_set_source(cr, gp);
		cairo_move_to(cr, 0, FRAME_TITLE); cairo_line_to(cr, 0, FRAME_RADIUS); cairo_arc(cr, FRAME_RADIUS, FRAME_RADIUS, FRAME_RADIUS, M_PI, 1.5 * M_PI);
		cairo_line_to(cr, w - FRAME_RADIUS, 0); cairo_arc(cr, w - FRAME_RADIUS, FRAME_RADIUS, FRAME_RADIUS, 1.5 * M_PI, 2 * M_PI); cairo_line_to(cr, w, FRAME_TITLE); cairo_close_path(cr);
		cairo_fill(cr); cairo_pattern_destroy(gp);
	}
	/* top highlight line, inset to clear the rounded corners */
	bool classic = g_scheme >= SCHEME_STANDARD;
	cairo_set_source_rgba(cr, 1, 1, 1, g_basic || g_scheme ? 0 : view->focused ? 0.65 : 0.4);
	cairo_rectangle(cr, FRAME_RADIUS, 0, w - 2 * FRAME_RADIUS, 1);
	cairo_fill(cr);

	double x = 12;
	cairo_surface_t *icon = ui_window_icon(view_app_id(view), view_title(view), 16);
	if (icon) {
		cairo_set_source_surface(cr, icon, classic ? 10 : 9, classic ? 9 : (FRAME_TITLE - 16) / 2.0 - 0.5);
		cairo_paint_with_alpha(cr, view->focused || classic ? 1.0 : 0.75);
		x = classic ? 29 : 29;
	}
	const char *title = view_title(view);
	if (title && *title) {
		int bx[3], by, bw[3], bh; frame_button_layout(w, bx, &by, bw, &bh);
		double maxw = bx[0] - x - 8;
		if (maxw > 10) {
			PangoLayout *layout = pango_cairo_create_layout(cr);
			PangoFontDescription *fd = pango_font_description_from_string(title_font);
			if (classic) pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);   /* Classic's caption font is bold */
			pango_layout_set_font_description(layout, fd);
			{ /* hinted, grayscale text at 96 dpi like the Vista client area, so it is crisp and not a soft outline */
				cairo_font_options_t *fo = cairo_font_options_create();
				cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
				cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_FULL);
				cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_ON);
				PangoContext *pctx = pango_layout_get_context(layout);
				pango_cairo_context_set_font_options(pctx, fo);
				pango_cairo_context_set_resolution(pctx, 96);
				cairo_font_options_destroy(fo);
				pango_layout_context_changed(layout);
			}
			pango_layout_set_width(layout, (int)(maxw * PANGO_SCALE));
			pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
			pango_layout_set_single_paragraph_mode(layout, TRUE);
			pango_layout_set_text(layout, title, -1);
			int lw, lh;
			pango_layout_get_pixel_size(layout, &lw, &lh);
			double y = classic ? floor(4 + 4 + (18 - lh) / 2.0 + 0.5) : floor((FRAME_TITLE - lh) / 2.0 - 1 + 0.5);

			/* Vista glow: soft white halo behind dark text */
			cairo_move_to(cr, x, y);
			pango_cairo_layout_path(cr, layout);
			cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
			double halo = g_basic || g_scheme ? 0 : view->focused ? 1.0 : 0.55;
			static const double widths[4] = { 10, 8, 6, 4 };
			static const double alphas[4] = { 0.08, 0.14, 0.24, 0.40 };
			for (int i = 0; i < 4; i++) {
				cairo_set_source_rgba(cr, 1, 1, 1, alphas[i] * halo);
				cairo_set_line_width(cr, widths[i]);
				cairo_stroke_preserve(cr);
			}
			cairo_new_path(cr);
			if (classic) { const struct classic_colors *cc = classic_colors(); rgb255(cr, view->focused ? cc->text : cc->itext); }
			else if (g_scheme == SCHEME_BASIC) cairo_set_source_rgb(cr, btext[view->focused ? 0 : 1][0], btext[view->focused ? 0 : 1][1], btext[view->focused ? 0 : 1][2]);
			else if (view->focused) cairo_set_source_rgba(cr, 0, 0, 0, 1);
			else cairo_set_source_rgba(cr, 0.28, 0.30, 0.32, 1);
			cairo_move_to(cr, x, y);
			pango_cairo_show_layout(cr, layout);
			pango_font_description_free(fd);
			g_object_unref(layout);
		}
	}
}

void frame_title_update(struct wh_view *view) {
	int w = view->width + 2 * FRAME_BORDER;
	struct pix_buffer *p = pix_new(w, FRAME_TITLE);
	cairo_t *cr = cairo_create(p->surf);
	draw_title_into(cr, view, w);
	cairo_destroy(cr);
	cairo_surface_flush(p->surf);

	if (!view->title_buf) {
		/* created by view.c in the right z-order; nothing to do here */
		wlr_buffer_drop(&p->base);
		return;
	}
	wlr_scene_buffer_set_buffer(view->title_buf, &p->base);
	wlr_scene_buffer_set_dest_size(view->title_buf, w, FRAME_TITLE);
	wlr_buffer_drop(&p->base);
}

static int label_draw(struct wlr_scene_buffer *sb, const char *text, int pt, int max_w, double cr_, double cg_, double cb_, int fx);
int frame_label_update_color(struct wlr_scene_buffer *sb, const char *text, int pt, int max_w, double cr_, double cg_, double cb_, bool shadow) {
	return label_draw(sb, text, pt, max_w, cr_, cg_, cb_, shadow ? 1 : 0);
}
/* black text with the white halo of Vista's window titles (glass surfaces: Alt+Tab) */
int frame_label_update_glow(struct wlr_scene_buffer *sb, const char *text, int pt, int max_w) {
	return label_draw(sb, text, pt, max_w, 0, 0, 0, 2);
}
static int label_draw(struct wlr_scene_buffer *sb, const char *text, int pt, int max_w, double cr_, double cg_, double cb_, int fx) {
	if (!text || !*text) { wlr_scene_buffer_set_buffer(sb, NULL); return 0; }
	char fontname[32];
	snprintf(fontname, sizeof fontname, "%s %d", strstr(title_font, "Segoe") ? "Segoe UI" : "Sans", pt);
	PangoFontDescription *fd = pango_font_description_from_string(fontname);
	cairo_surface_t *probe = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
	cairo_t *pc = cairo_create(probe);
	PangoLayout *pl = pango_cairo_create_layout(pc);
	pango_layout_set_font_description(pl, fd);
	if (max_w > 0) { pango_layout_set_width(pl, max_w * PANGO_SCALE); pango_layout_set_ellipsize(pl, PANGO_ELLIPSIZE_END); }
	pango_layout_set_text(pl, text, -1);
	int tw, th;
	pango_layout_get_pixel_size(pl, &tw, &th);
	g_object_unref(pl);
	cairo_destroy(pc);
	cairo_surface_destroy(probe);

	int w = tw + 8, h = th + 6;
	struct pix_buffer *p = pix_new(w, h);
	cairo_t *cr = cairo_create(p->surf);
	PangoLayout *layout = pango_cairo_create_layout(cr);
	pango_layout_set_font_description(layout, fd);
	if (max_w > 0) { pango_layout_set_width(layout, max_w * PANGO_SCALE); pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END); }
	pango_layout_set_text(layout, text, -1);
	if (fx == 1) {
		cairo_set_source_rgba(cr, 0, 0, 0, 0.7);
		cairo_move_to(cr, 5, 4);
		pango_cairo_show_layout(cr, layout);
	} else if (fx == 2) {                                 /* the title glow: widening white strokes, fainter outwards */
		static const double widths[4] = { 10, 8, 6, 4 }, alphas[4] = { 0.08, 0.14, 0.24, 0.40 };
		cairo_move_to(cr, 4, 3); pango_cairo_layout_path(cr, layout);
		cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
		for (int i = 0; i < 4; i++) { cairo_set_source_rgba(cr, 1, 1, 1, alphas[i]); cairo_set_line_width(cr, widths[i]); cairo_stroke_preserve(cr); }
		cairo_new_path(cr);
	}
	cairo_set_source_rgba(cr, cr_, cg_, cb_, 1);
	cairo_move_to(cr, 4, 3);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
	pango_font_description_free(fd);
	cairo_destroy(cr);
	cairo_surface_flush(p->surf);
	wlr_scene_buffer_set_buffer(sb, &p->base);
	wlr_scene_buffer_set_dest_size(sb, w, h);
	wlr_buffer_drop(&p->base);
	return w;
}

int frame_label_update_ex(struct wlr_scene_buffer *sb, const char *text, int pt, int max_w) {
	return frame_label_update_color(sb, text, pt, max_w, 1, 1, 1, true);
}

/* a PNG (the album cover) fitted into a side x side square, centred; NULL when it can't be read */
struct wlr_buffer *frame_png_buffer(const char *path, int side) {
	cairo_surface_t *img = cairo_image_surface_create_from_png(path);
	if (cairo_surface_status(img) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(img); return NULL; }
	struct pix_buffer *p = pix_new(side, side);
	cairo_t *cr = cairo_create(p->surf);
	double iw = cairo_image_surface_get_width(img), ih = cairo_image_surface_get_height(img);
	double sc = fmin(side / iw, side / ih);
	cairo_translate(cr, (side - iw * sc) / 2, (side - ih * sc) / 2);
	cairo_scale(cr, sc, sc);
	cairo_set_source_surface(cr, img, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(img);
	cairo_surface_flush(p->surf);
	return &p->base;
}

/* ---------- the media card of a thumbnail (Windows Media Player 11's mini player look) ---------- */

/* the dimmed cover on black, fading out towards the bottom; black alone when there is no cover */
struct wlr_buffer *frame_media_panel(const char *png, int w, int h) {
	struct pix_buffer *p = pix_new(w, h);
	cairo_t *cr = cairo_create(p->surf);
	cairo_set_source_rgb(cr, 0, 0, 0); cairo_paint(cr);
	cairo_surface_t *img = png && *png ? cairo_image_surface_create_from_png(png) : NULL;
	if (img && cairo_surface_status(img) == CAIRO_STATUS_SUCCESS) {
		double iw = cairo_image_surface_get_width(img), ih = cairo_image_surface_get_height(img);
		double sc = w / iw;                                         /* as wide as the panel, from the top */
		cairo_save(cr); cairo_scale(cr, sc, sc);
		cairo_set_source_surface(cr, img, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
		cairo_paint_with_alpha(cr, 0.40);
		cairo_restore(cr);
		(void)ih;
		cairo_pattern_t *g = cairo_pattern_create_linear(0, h * 0.40, 0, h * 0.85);
		cairo_pattern_add_color_stop_rgba(g, 0, 0, 0, 0, 0); cairo_pattern_add_color_stop_rgba(g, 1, 0, 0, 0, 1);
		cairo_set_source(cr, g); cairo_paint(cr); cairo_pattern_destroy(g);
	}
	if (img) cairo_surface_destroy(img);
	cairo_set_source_rgb(cr, 0.16, 0.16, 0.17); cairo_set_line_width(cr, 1);
	cairo_rectangle(cr, 0.5, 0.5, w - 1, h - 1); cairo_stroke(cr);
	cairo_destroy(cr);
	cairo_surface_flush(p->surf);
	return &p->base;
}

/* the five buttons, in a bar MEDIA_BAR_W wide (centred when the bar is wider): stop, previous, play/pause, next, mute */
static const struct { int x, w; } media_btn[MEDIA_BTNS] = { { 40, 18 }, { 60, 22 }, { 81, 28 }, { 108, 24 }, { 132, 26 } };

int frame_media_button(int w, int i, int *bw) {
	if (i < 0 || i >= MEDIA_BTNS) return -1;
	if (bw) *bw = media_btn[i].w;
	return media_btn[i].x + (w - MEDIA_BAR_W) / 2;
}

static void rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

/* hover: -1 or the button under the pointer; playing: show the pause glyph; muted: speaker with a cross */
struct wlr_buffer *frame_media_toolbar(int w, bool playing, bool muted, int hover) {
	struct pix_buffer *p = pix_new(w, MEDIA_BAR_H);
	cairo_t *cr = cairo_create(p->surf);
	double ox = (w - MEDIA_BAR_W) / 2.0;
	cairo_translate(cr, ox, 0);

	/* the player's icon: a small orange tile with a play triangle */
	rrect(cr, 8.5, 6.5, 14, 14, 2);
	cairo_pattern_t *ig = cairo_pattern_create_linear(0, 6, 0, 20);
	cairo_pattern_add_color_stop_rgb(ig, 0, 1.0, 0.72, 0.20); cairo_pattern_add_color_stop_rgb(ig, 1, 0.92, 0.42, 0.02);
	cairo_set_source(cr, ig); cairo_fill_preserve(cr); cairo_pattern_destroy(ig);
	cairo_set_source_rgb(cr, 0.45, 0.72, 1.0); cairo_set_line_width(cr, 1.2); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_move_to(cr, 13, 10); cairo_line_to(cr, 19, 13.5); cairo_line_to(cr, 13, 17); cairo_close_path(cr); cairo_fill(cr);

	/* the dark capsule the buttons sit in */
	rrect(cr, 35.5, 3.5, 129, 19, 9.5);
	cairo_pattern_t *cg = cairo_pattern_create_linear(0, 3, 0, 23);
	cairo_pattern_add_color_stop_rgb(cg, 0, 0.34, 0.34, 0.36); cairo_pattern_add_color_stop_rgb(cg, 0.5, 0.17, 0.17, 0.18);
	cairo_pattern_add_color_stop_rgb(cg, 0.51, 0.10, 0.10, 0.11); cairo_pattern_add_color_stop_rgb(cg, 1, 0.20, 0.20, 0.22);
	cairo_set_source(cr, cg); cairo_fill_preserve(cr); cairo_pattern_destroy(cg);
	cairo_set_source_rgba(cr, 0.75, 0.75, 0.80, 0.55); cairo_set_line_width(cr, 1); cairo_stroke(cr);

	for (int i = 0; i < MEDIA_BTNS; i++) {
		int bw; int bx = frame_media_button(MEDIA_BAR_W, i, &bw);
		bool h = hover == i;
		double cx = bx + bw / 2.0, cy = 13;
		if (i == 1 || i == 3) { /* previous / next: a glass segment */
			rrect(cr, bx + 0.5, 5.5, bw - 1, 15, 4);
			cairo_pattern_t *sg = cairo_pattern_create_linear(0, 5, 0, 21);
			cairo_pattern_add_color_stop_rgb(sg, 0, h ? 0.62 : 0.50, h ? 0.64 : 0.52, h ? 0.70 : 0.58);
			cairo_pattern_add_color_stop_rgb(sg, 0.5, h ? 0.34 : 0.24, h ? 0.35 : 0.25, h ? 0.40 : 0.28);
			cairo_pattern_add_color_stop_rgb(sg, 1, h ? 0.28 : 0.16, h ? 0.29 : 0.17, h ? 0.33 : 0.20);
			cairo_set_source(cr, sg); cairo_fill_preserve(cr); cairo_pattern_destroy(sg);
			cairo_set_source_rgba(cr, 0.85, 0.85, 0.90, 0.8); cairo_set_line_width(cr, 1); cairo_stroke(cr);
		} else if ((i == 0 || i == 4) && h) {
			rrect(cr, bx + 0.5, 5.5, bw - 1, 15, 6);
			cairo_set_source_rgba(cr, 1, 1, 1, 0.18); cairo_fill(cr);
		}
		if (i == 2) { /* the blue orb, bigger than the capsule */
			cairo_arc(cr, cx, cy, 13, 0, 2 * M_PI);
			cairo_pattern_t *og = cairo_pattern_create_radial(cx, cy + 5, 1, cx, cy + 2, 14);
			cairo_pattern_add_color_stop_rgb(og, 0, h ? 0.55 : 0.40, h ? 0.85 : 0.72, 1.0);
			cairo_pattern_add_color_stop_rgb(og, 0.6, 0.10, 0.38, 0.84);
			cairo_pattern_add_color_stop_rgb(og, 1, 0.02, 0.14, 0.50);
			cairo_set_source(cr, og); cairo_fill_preserve(cr); cairo_pattern_destroy(og);
			cairo_set_source_rgba(cr, 0.75, 0.88, 1.0, 0.9); cairo_set_line_width(cr, 1.2); cairo_stroke(cr);
			cairo_arc(cr, cx, cy - 4.5, 8.5, M_PI * 1.05, M_PI * 1.95);                /* the gloss on the upper half */
			cairo_set_source_rgba(cr, 1, 1, 1, 0.38); cairo_set_line_width(cr, 3); cairo_stroke(cr);
		}
		cairo_set_source_rgb(cr, 1, 1, 1);
		switch (i) {
		case 0: cairo_rectangle(cr, cx - 4, cy - 4, 8, 8); cairo_fill(cr); break;
		case 1: cairo_rectangle(cr, cx - 5, cy - 4, 2, 8); cairo_fill(cr);
			cairo_move_to(cr, cx + 4, cy - 4); cairo_line_to(cr, cx - 3, cy); cairo_line_to(cr, cx + 4, cy + 4); cairo_close_path(cr); cairo_fill(cr); break;
		case 2:
			if (playing) { cairo_rectangle(cr, cx - 4.5, cy - 5.5, 3.2, 11); cairo_rectangle(cr, cx + 1.3, cy - 5.5, 3.2, 11); cairo_fill(cr); }
			else { cairo_move_to(cr, cx - 3.5, cy - 6.5); cairo_line_to(cr, cx + 5.5, cy); cairo_line_to(cr, cx - 3.5, cy + 6.5); cairo_close_path(cr); cairo_fill(cr); }
			break;
		case 3: cairo_rectangle(cr, cx + 3, cy - 4, 2, 8); cairo_fill(cr);
			cairo_move_to(cr, cx - 4, cy - 4); cairo_line_to(cr, cx + 3, cy); cairo_line_to(cr, cx - 4, cy + 4); cairo_close_path(cr); cairo_fill(cr); break;
		case 4: {
			double sx = bx + 3;
			cairo_set_source_rgb(cr, 0.88, 0.88, 0.90);
			cairo_move_to(cr, sx, cy - 2); cairo_line_to(cr, sx + 3, cy - 2); cairo_line_to(cr, sx + 7, cy - 6); cairo_line_to(cr, sx + 7, cy + 6);
			cairo_line_to(cr, sx + 3, cy + 2); cairo_line_to(cr, sx, cy + 2); cairo_close_path(cr); cairo_fill(cr);
			if (muted) { cairo_set_source_rgb(cr, 1, 0.3, 0.25); cairo_set_line_width(cr, 1.6); cairo_move_to(cr, sx + 9, cy - 3); cairo_line_to(cr, sx + 14, cy + 3);
				cairo_move_to(cr, sx + 14, cy - 3); cairo_line_to(cr, sx + 9, cy + 3); cairo_stroke(cr); }
			else { cairo_set_line_width(cr, 1.2); cairo_arc(cr, sx + 7, cy, 3.5, -0.9, 0.9); cairo_stroke(cr); cairo_arc(cr, sx + 7, cy, 6, -0.9, 0.9); cairo_stroke(cr); }
			cairo_set_source_rgb(cr, 1, 1, 1);                                          /* the volume drop-down arrow */
			cairo_move_to(cr, bx + bw - 7, cy - 1.5); cairo_line_to(cr, bx + bw - 1, cy - 1.5); cairo_line_to(cr, bx + bw - 4, cy + 2); cairo_close_path(cr); cairo_fill(cr);
			break; }
		}
	}

	/* the two small buttons at the right: switch to the full player, and restore (decoration) */
	cairo_set_source_rgb(cr, 0.07, 0.07, 0.08); cairo_rectangle(cr, 167, 1, 14, 12); cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.8, 0.8, 0.82); cairo_set_line_width(cr, 1.3);
	cairo_move_to(cr, 171, 5); cairo_line_to(cr, 174, 2.5); cairo_line_to(cr, 177, 5);
	cairo_move_to(cr, 171, 9); cairo_line_to(cr, 174, 11.5); cairo_line_to(cr, 177, 9); cairo_stroke(cr);
	cairo_set_source_rgb(cr, 1, 1, 1); cairo_set_line_width(cr, 1.2);
	cairo_rectangle(cr, 168.5, 17.5, 6, 5); cairo_rectangle(cr, 171.5, 15.5, 6, 5); cairo_stroke(cr);

	cairo_destroy(cr);
	cairo_surface_flush(p->surf);
	return &p->base;
}

/* Vista-style context menu picture. Row i spans y = 3 + i * MENU_ROW_H (+ extra for separators). */
/* keys: right-aligned shortcut text or NULL; glyph[i]: 0 none, 1 restore, 2 minimize, 3 maximize, 4 close; bold: index or -1 */
struct wlr_buffer *frame_menu_buffer(const char **labels, const char **keys, const int *glyph, int bold, const bool *enabled, const bool *sep_before,
		int n, int hover, int w, int *h_out) {
	int h = 6;
	for (int i = 0; i < n; i++) h += MENU_ROW_H + (sep_before[i] ? 6 : 0);
	struct pix_buffer *p = pix_new(w, h);
	cairo_t *cr = cairo_create(p->surf);
	cairo_set_source_rgb(cr, 0.59, 0.59, 0.59);
	cairo_paint(cr);
	cairo_set_source_rgb(cr, 0.941, 0.941, 0.941);   /* Vista's menu grey, measured on the VM */
	cairo_rectangle(cr, 1, 1, w - 2, h - 2);
	cairo_fill(cr);
	/* icon gutter and its divider */
	cairo_set_source_rgb(cr, 0.941, 0.941, 0.941);
	cairo_rectangle(cr, 1, 1, 27, h - 2);
	cairo_fill(cr);
	cairo_set_source_rgb(cr, 0.89, 0.89, 0.89);
	cairo_rectangle(cr, 28, 1, 1, h - 2);
	cairo_fill(cr);
	PangoFontDescription *fd = pango_font_description_from_string(strstr(title_font, "Segoe") ? "Segoe UI 9" : "Sans 9");
	double y = 3;
	for (int i = 0; i < n; i++) {
		if (sep_before[i]) {
			cairo_set_source_rgb(cr, 0.86, 0.86, 0.86);
			cairo_rectangle(cr, 30, y + 2, w - 34, 1);
			cairo_fill(cr);
			y += 6;
		}
		if (i == hover && enabled[i]) {
			cairo_pattern_t *g = cairo_pattern_create_linear(0, y, 0, y + MENU_ROW_H);
			cairo_pattern_add_color_stop_rgb(g, 0, 0.93, 0.96, 1.0);
			cairo_pattern_add_color_stop_rgb(g, 1, 0.78, 0.88, 0.99);
			cairo_set_source(cr, g);
			cairo_rectangle(cr, 3, y, w - 6, MENU_ROW_H);
			cairo_fill(cr);
			cairo_pattern_destroy(g);
			cairo_set_source_rgb(cr, 0.52, 0.68, 0.90);
			cairo_set_line_width(cr, 1);
			cairo_rectangle(cr, 3.5, y + 0.5, w - 7, MENU_ROW_H - 1);
			cairo_stroke(cr);
		}
		if (glyph && glyph[i]) { /* the little caption-button pictures in the gutter */
			double gx = 14.5, gy = y + MENU_ROW_H / 2.0;
			double c = enabled[i] ? 0.2 : 0.6;
			cairo_set_source_rgb(cr, c, c, c);
			cairo_set_line_width(cr, 1.5);
			switch (glyph[i]) {
			case 1: cairo_rectangle(cr, gx - 3.5, gy - 1.5, 5, 5); cairo_rectangle(cr, gx - 1.5, gy - 3.5, 5, 5); cairo_set_line_width(cr, 1.2); cairo_stroke(cr); break;
			case 2: cairo_rectangle(cr, gx - 3, gy + 1.5, 6, 2); cairo_fill(cr); break;
			case 3: cairo_rectangle(cr, gx - 3.5, gy - 3, 7, 6); cairo_set_line_width(cr, 1.6); cairo_stroke(cr); break;
			case 5: cairo_move_to(cr, gx - 3.5, gy); cairo_line_to(cr, gx - 1, gy + 2.8); cairo_line_to(cr, gx + 3.8, gy - 3.2); cairo_set_line_width(cr, 1.8); cairo_stroke(cr); break;   /* a tick */
			case 4: cairo_move_to(cr, gx - 2.3, gy - 2.3); cairo_line_to(cr, gx + 2.3, gy + 2.3); cairo_move_to(cr, gx + 2.3, gy - 2.3); cairo_line_to(cr, gx - 2.3, gy + 2.3); cairo_set_line_width(cr, 1.6); cairo_stroke(cr); break;
			}
		}
		PangoLayout *pl = pango_cairo_create_layout(cr);
		PangoFontDescription *fb = NULL;
		if (i == bold) { fb = pango_font_description_copy(fd); pango_font_description_set_weight(fb, PANGO_WEIGHT_BOLD); }
		pango_layout_set_font_description(pl, fb ? fb : fd);
		{ /* '&' marks the mnemonic letter, which Vista underlines */
			char plain[96]; int ul = -1, n = 0;
			for (const char *c = labels[i]; *c && n < 95; c++) { if (*c == '&') { if (ul < 0) ul = n; continue; } plain[n++] = *c; }
			plain[n] = 0;
			pango_layout_set_text(pl, plain, -1);
			PangoAttrList *al = pango_attr_list_new();
			if (ul >= 0) { PangoAttribute *ua = pango_attr_underline_new(PANGO_UNDERLINE_SINGLE); ua->start_index = ul; ua->end_index = ul + 1; pango_attr_list_insert(al, ua); }
			pango_layout_set_attributes(pl, al);
			pango_attr_list_unref(al);
		}
		if (enabled[i]) cairo_set_source_rgb(cr, 0, 0, 0);
		else cairo_set_source_rgb(cr, 0.55, 0.55, 0.58);
		cairo_move_to(cr, 36, y + 3);
		pango_cairo_show_layout(cr, pl);
		if (keys && keys[i]) {
			pango_layout_set_text(pl, keys[i], -1);
			{ /* the shortcut: Vista underlines its first letter (Alt+F4) and bolds it on the default row */
				PangoAttrList *kl = pango_attr_list_new();
				PangoAttribute *ka = pango_attr_underline_new(PANGO_UNDERLINE_SINGLE); ka->start_index = 0; ka->end_index = 1; pango_attr_list_insert(kl, ka);
				if (i == bold) pango_attr_list_insert(kl, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
				pango_layout_set_attributes(pl, kl); pango_attr_list_unref(kl);
			}
			int kw, kh;
			pango_layout_get_pixel_size(pl, &kw, &kh);
			cairo_move_to(cr, w - 16 - kw, y + 3);
			pango_cairo_show_layout(cr, pl);
		}
		if (fb) pango_font_description_free(fb);
		g_object_unref(pl);
		y += MENU_ROW_H;
	}
	pango_font_description_free(fd);
	cairo_destroy(cr);
	cairo_surface_flush(p->surf);
	*h_out = h;
	return &p->base; /* caller drops */
}

int frame_label_update(struct wlr_scene_buffer *sb, const char *text) {
	return frame_label_update_ex(sb, text, 13, 0);
}

/* A complete picture of the window frame (glass body, border, icon, title, caption
 * buttons) at its real size, for Flip 3D cards. The caller owns the initial reference
 * (wlr_buffer_drop it once it is attached to scene nodes). */
struct wlr_buffer *frame_card_buffer(struct wh_view *view) {
	int cw = view->width > 0 ? view->width : 1, ch = view->height > 0 ? view->height : 1;
	int fw = cw + 2 * FRAME_BORDER, fh = ch + FRAME_TITLE + FRAME_BORDER;
	struct pix_buffer *p = pix_new(fw, fh);
	cairo_t *cr = cairo_create(p->surf);

	/* glass body, a little lighter at the top; opaque enough to stand without blur */
	cairo_new_sub_path(cr);
	double r = FRAME_RADIUS;
	cairo_arc(cr, fw - r, r, r, -M_PI / 2, 0);
	cairo_arc(cr, fw - r, fh - r, r, 0, M_PI / 2);
	cairo_arc(cr, r, fh - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, r, r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, FRAME_TITLE + 40);
	if (view->focused) {
		cairo_pattern_add_color_stop_rgba(g, 0, 0.56, 0.74, 0.88, 0.97);
		cairo_pattern_add_color_stop_rgba(g, 1, 0.34, 0.52, 0.68, 0.97);
	} else {
		cairo_pattern_add_color_stop_rgba(g, 0, 0.68, 0.73, 0.78, 0.97);
		cairo_pattern_add_color_stop_rgba(g, 1, 0.50, 0.56, 0.62, 0.97);
	}
	cairo_set_source(cr, g);
	cairo_fill_preserve(cr);
	cairo_pattern_destroy(g);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.45); /* soft outer highlight */
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);

	/* backing for the client area (the live content strips are drawn over it) */
	cairo_rectangle(cr, FRAME_BORDER, FRAME_TITLE, cw, ch);
	cairo_set_source_rgb(cr, 0.11, 0.13, 0.17);
	cairo_fill(cr);
	cairo_rectangle(cr, FRAME_BORDER - 0.5, FRAME_TITLE - 0.5, cw + 1, ch + 1);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);

	draw_title_into(cr, view, fw);

	/* caption buttons, normal state */
	int bxs[3], bty, bws[3], bhh; frame_button_layout(fw, bxs, &bty, bws, &bhh);
	int close_x = bxs[2], max_x = bxs[1], min_x = bxs[0];
	int xs[3] = { min_x, max_x, close_x };
	for (int i = 0; i < 3; i++) {
		if (!sheet[i]) continue;
		cairo_save(cr);
		cairo_rectangle(cr, xs[i], bty, btn_w[i], btn_h);
		cairo_clip(cr);
		cairo_set_source_surface(cr, sheet[i]->surf, xs[i], bty);
		cairo_paint(cr);
		cairo_restore(cr);
	}
	cairo_destroy(cr);
	cairo_surface_flush(p->surf);
	return &p->base;
}


/* The Aero glass reflection: broad soft diagonal streaks of light, a texture that stays where it is on the screen while
 * windows move over it (the frame only shows the part under it). 1720x720 stands for one whole monitor. */
struct wlr_buffer *frame_reflection_buffer(void) {
	static struct pix_buffer *buf;
	if (buf) return &buf->base;
	const int W = 1720, H = 720;
	buf = pix_new(W, H);
	cairo_t *cr = cairo_create(buf->surf);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR); cairo_paint(cr); cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	/* the real Aero reflection texture (reflection.png, from VistaThemePlasma's misc/), stretched over the whole monitor */
	if (!getenv("WAYHORN_PROCEDURAL_GLASS")) {
		char tp[700]; snprintf(tp, sizeof tp, "%s/reflection.png", assets_dir());
		cairo_surface_t *tex = cairo_image_surface_create_from_png(tp);
		if (cairo_surface_status(tex) == CAIRO_STATUS_SUCCESS) {
			cairo_scale(cr, (double)W / cairo_image_surface_get_width(tex), (double)H / cairo_image_surface_get_height(tex));
			cairo_set_source_surface(cr, tex, 0, 0); cairo_paint(cr);                                 /* full strength: view.c / layer.c scale it with Glass texture (default 0.75) */
			cairo_surface_destroy(tex); cairo_destroy(cr); cairo_surface_flush(buf->surf);
			return &buf->base;
		}
		cairo_surface_destroy(tex);
	}
	/* each streak leans like "/": its centre line runs from (cx + lean, 0) to (cx - lean, H); light fades out sideways */
	static const struct { double cx, half, alpha; } bands[] = {
		{ 0.18, 0.13, 0.34 }, { 0.40, 0.05, 0.20 }, { 0.62, 0.17, 0.30 }, { 0.90, 0.06, 0.18 },
	};
	const double lean = H * 0.69;
	for (unsigned i = 0; i < sizeof bands / sizeof *bands; i++) {
		double cx = bands[i].cx * W, half = bands[i].half * W;
		cairo_save(cr);
		double pad = half * 0.6;                                                  /* the clip is wider than the fade, so no hard edge shows */
		cairo_move_to(cr, cx + lean / 2 - half - pad, 0); cairo_line_to(cr, cx + lean / 2 + half + pad, 0);
		cairo_line_to(cr, cx - lean / 2 + half + pad, H); cairo_line_to(cr, cx - lean / 2 - half - pad, H); cairo_close_path(cr);
		cairo_clip(cr);
		cairo_pattern_t *g = cairo_pattern_create_linear(cx - half, 0, cx + half, 0);     /* across the band (the clip makes it slant) */
		cairo_matrix_t m; cairo_matrix_init(&m, 1, 0, 0.69, 1, -lean / 2, 0);                  /* shear so the gradient follows the lean */
		cairo_pattern_set_matrix(g, &m);
		cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0);
		cairo_pattern_add_color_stop_rgba(g, 0.5, 1, 1, 1, bands[i].alpha);
		cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0);
		cairo_set_source(cr, g); cairo_paint(cr);
		cairo_pattern_destroy(g); cairo_restore(cr);
	}
	cairo_destroy(cr);
	cairo_surface_flush(buf->surf);
	return &buf->base;
}

/* Pointer Options > "Show location of pointer when I press the CTRL key": rings closing in on the pointer, t from 0 to 1 */
struct wlr_buffer *frame_locate_buffer(double t, int size) {
	struct pix_buffer *p = pix_new(size, size);
	cairo_t *cr = cairo_create(p->surf);
	double c = size / 2.0, r0 = size / 2.0 - 2;
	for (int k = 0; k < 2; k++) {
		double r = r0 * (1 - t) - k * 9;
		if (r < 3) continue;
		cairo_arc(cr, c, c, r, 0, 2 * M_PI);
		cairo_set_line_width(cr, 3); cairo_set_source_rgba(cr, 1, 1, 1, 0.85 * (1 - t * 0.5)); cairo_stroke_preserve(cr);
		cairo_set_line_width(cr, 1.5); cairo_set_source_rgba(cr, 0.15, 0.15, 0.15, 0.9 * (1 - t * 0.5)); cairo_stroke(cr);
	}
	cairo_destroy(cr);
	cairo_surface_flush(p->surf);
	return &p->base;
}

/* ---------- Alt+Tab (Windows 7 style): the selection, an app icon (the glass is the window frames', see alttab.c) ---------- */

static void alt_rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0); cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI); cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

/* the selected item: a frosted rounded box, brighter at the top, with a white rim */
struct wlr_buffer *frame_alttab_selection(int w, int h, bool hover) {
	struct pix_buffer *p = pix_new(w, h);
	cairo_t *cr = cairo_create(p->surf);
	double a = hover ? 0.6 : 1.0;
	cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, h);
	cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.55 * a);
	cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0.25 * a);
	alt_rrect(cr, 0.5, 0.5, w - 1, h - 1, 4); cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
	cairo_set_line_width(cr, 1); cairo_set_source_rgba(cr, 1, 1, 1, 0.85 * a); cairo_stroke(cr);
	alt_rrect(cr, 1.5, 1.5, w - 3, h - 3, 3); cairo_set_source_rgba(cr, 1, 1, 1, 0.35 * a); cairo_stroke(cr);
	cairo_destroy(cr);
	cairo_surface_flush(p->surf);
	return &p->base;
}

/* a window's app icon at size px (its .desktop icon, or a generic one); NULL when there is none */
struct wlr_buffer *frame_app_icon(const char *app_id, const char *title, int size) {
	cairo_surface_t *ic = ui_window_icon(app_id, title, size);
	if (!ic) return NULL;
	struct pix_buffer *p = pix_new(size, size);
	cairo_t *cr = cairo_create(p->surf);
	double iw = cairo_image_surface_get_width(ic), ih = cairo_image_surface_get_height(ic);
	if (iw > 0 && ih > 0) { cairo_scale(cr, size / iw, size / ih); cairo_set_source_surface(cr, ic, 0, 0); cairo_paint(cr); }
	cairo_destroy(cr);
	cairo_surface_flush(p->surf);
	return &p->base;
}

/* One corner of the window outline, as Vista draws it: an anti-aliased dark arc on the outermost pixel and a light one just
 * inside, r x r px (which: 0 top-left, 1 top-right, 2 bottom-left, 3 bottom-right). The straight runs are rects (view.c). */
struct wlr_buffer *frame_corner_buffer(int which, int r, const float dark[4], const float light[4]) {
	struct pix_buffer *p = pix_new(r, r);
	cairo_t *cr = cairo_create(p->surf);
	double cx = (which == 0 || which == 2) ? r : 0, cy = (which == 0 || which == 1) ? r : 0;
	double a0 = which == 0 ? M_PI : which == 1 ? 1.5 * M_PI : which == 2 ? 0.5 * M_PI : 0;
	cairo_set_line_width(cr, 1);
	cairo_set_source_rgba(cr, dark[0], dark[1], dark[2], dark[3]);
	cairo_arc(cr, cx, cy, r - 0.5, a0, a0 + 0.5 * M_PI); cairo_stroke(cr);
	if (r > 1) {
		cairo_set_source_rgba(cr, light[0], light[1], light[2], light[3]);
		cairo_arc(cr, cx, cy, r - 1.5, a0, a0 + 0.5 * M_PI); cairo_stroke(cr);
	}
	cairo_destroy(cr);
	cairo_surface_flush(p->surf);
	return &p->base;
}


/* ---------- the volume / brightness OSD's content (src/osd.c lays it on the window glass) ----------
 * Vista had none (laptop makers added their own): a white speaker or sun with a soft shadow on the left, and a bar of 16
 * glossy segments, lit up to the level, as the OSDs of the time drew them. kind 0 volume, 1 brightness. */
static void osd_glyph(cairo_t *cr, int kind, bool muted, double x, double y) {
	cairo_save(cr); cairo_translate(cr, x, y);
	if (kind == 0) {                                      /* a speaker, its waves (or a cross when muted) */
		cairo_move_to(cr, 4, 13); cairo_line_to(cr, 11, 13); cairo_line_to(cr, 19, 5); cairo_line_to(cr, 19, 31); cairo_line_to(cr, 11, 23); cairo_line_to(cr, 4, 23); cairo_close_path(cr);
		cairo_fill(cr);
		cairo_set_line_width(cr, 2.6); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
		if (muted) { cairo_move_to(cr, 24, 12); cairo_line_to(cr, 33, 24); cairo_move_to(cr, 33, 12); cairo_line_to(cr, 24, 24); cairo_stroke(cr); }
		else for (int i = 0; i < 3; i++) { cairo_new_sub_path(cr); cairo_arc(cr, 19, 18, 6 + i * 5, -M_PI / 4, M_PI / 4); cairo_stroke(cr); }
	} else {                                              /* a sun: a disc and eight rays */
		cairo_arc(cr, 18, 18, 7, 0, 2 * M_PI); cairo_fill(cr);
		cairo_set_line_width(cr, 2.6); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
		for (int i = 0; i < 8; i++) { double a = i * M_PI / 4; cairo_move_to(cr, 18 + cos(a) * 11, 18 + sin(a) * 11); cairo_line_to(cr, 18 + cos(a) * 16, 18 + sin(a) * 16); }
		cairo_stroke(cr);
	}
	cairo_restore(cr);
}
struct wlr_buffer *frame_osd_content(int w, int h, int kind, int value, bool muted) {
	struct pix_buffer *p = pix_new(w, h);
	cairo_t *cr = cairo_create(p->surf);
	/* the glyph: a dark halo under white, so it reads on any glass */
	for (int k = 0; k < 2; k++) {
		cairo_push_group(cr);
		cairo_set_source_rgb(cr, k ? 1 : 0, k ? 1 : 0, k ? 1 : 0);
		osd_glyph(cr, kind, muted, 14 + (k ? 0 : 1), (h - 36) / 2.0 + (k ? 0 : 1.5));
		cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, k ? 1 : 0.45);
	}
	/* the bar: 16 segments */
	const int n = 16, seg = 9, gap = 3, bh = 14;
	double bx = 64, by = (h - bh) / 2.0;
	int lit = muted && kind == 0 ? 0 : (value * n + 50) / 100;
	if (value > 0 && lit == 0 && !(muted && kind == 0)) lit = 1;
	for (int i = 0; i < n; i++) {
		double x = bx + i * (seg + gap);
		cairo_rectangle(cr, x + 0.5, by + 0.5, seg - 1, bh - 1);
		if (i < lit) {
			cairo_pattern_t *g = cairo_pattern_create_linear(0, by, 0, by + bh);
			cairo_pattern_add_color_stop_rgb(g, 0, 0.70, 0.88, 1); cairo_pattern_add_color_stop_rgb(g, 0.5, 0.40, 0.70, 0.98);   /* glossy blue, as Vista's bars */
			cairo_pattern_add_color_stop_rgb(g, 0.51, 0.14, 0.47, 0.88); cairo_pattern_add_color_stop_rgb(g, 1, 0.30, 0.66, 0.98);
			cairo_set_source(cr, g); cairo_fill_preserve(cr); cairo_pattern_destroy(g);
			cairo_set_source_rgba(cr, 0.04, 0.18, 0.42, 0.95);
		} else {
			cairo_set_source_rgba(cr, 0, 0, 0, 0.35); cairo_fill_preserve(cr);
			cairo_set_source_rgba(cr, 1, 1, 1, 0.55);
		}
		cairo_set_line_width(cr, 1); cairo_stroke(cr);
	}
	cairo_destroy(cr);
	cairo_surface_flush(p->surf);
	return &p->base;
}

/* ---------- the end of the session: "Logging off..." / "Shutting down..." (src/endsession.c) ---------- */

/* The logon background with the logo and the layout button (no ease of access), and the status line as authui's
 * "Status" element lays it out (measured in the VM): the 20 px busy circle, 5 px, the text in Segoe UI 18 pt white,
 * the row centred across the screen, its middle 50 px above the screen's. *spin_x/y: where the circle goes, -1 for none. */
struct wlr_buffer *frame_endsession_screen(int w, int h, const char *text, int *spin_x, int *spin_y) {
	static bool init;
	if (!init) { init = true; logon_init(); }
	struct pix_buffer *p = pix_new(w, h);
	cairo_t *cr = cairo_create(p->surf);
	if (lh_load(NULL)) {                                       /* a Longhorn theme: its build's own logon screen, which had no circle */
		lh_draw(cr, w, h, &(struct lh_state){ .sel = -1, .status = text });
		*spin_x = *spin_y = -1;
		cairo_destroy(cr); cairo_surface_flush(p->surf);
		return &p->base;
	}
	logon_background(cr, w, h);
	logon_chrome_ex(cr, w, h, NULL, false);
	PangoLayout *pl = pango_cairo_create_layout(cr);
	PangoFontDescription *fd = pango_font_description_from_string(logon_font_name);
	pango_layout_set_font_description(pl, fd);
	pango_font_description_free(fd);
	pango_layout_set_text(pl, text, -1);
	PangoRectangle lr;
	pango_layout_get_pixel_extents(pl, NULL, &lr);
	int cy = h / 2 - 50, x0 = (w - (20 + 5 + lr.width)) / 2;
	*spin_x = x0 - 4; *spin_y = cy - 10;                       /* the VM's circle sits 29 px before the text's ink */
	/* the capitals' middle on the circle's middle, as in the VM (Segoe UI's capitals are 0.7 em: 18 pt = 24 px, 17 px) */
	int base = pango_layout_get_baseline(pl) / PANGO_SCALE;
	cairo_move_to(cr, x0 + 25, round(cy + 17 / 2.0) - base);
	cairo_set_source_rgb(cr, 1, 1, 1);
	pango_cairo_show_layout(cr, pl);
	g_object_unref(pl);
	cairo_destroy(cr);
	cairo_surface_flush(p->surf);
	return &p->base;
}
/* The same screen as a picture for the boot splash (Plymouth), which may take the screen before the machine is off and would show a
 * look of its own: tools/plymouth-exit.sh makes the folder and teaches the splash to show it. Only a Longhorn theme's; none for Vista's. */
void frame_endsession_save(int w, int h) {
	const char *d = getenv("WAYHORN_EXIT_DIR"); char p[600], t[620];
	if (!d) d = "/var/lib/wayhorn/exit";
	if (access(d, W_OK)) return;
	snprintf(p, sizeof p, "%s/screen.png", d); snprintf(t, sizeof t, "%s.new", p);
	if (!lh_load(NULL) || w < 1 || h < 1) { unlink(p); return; }
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h); cairo_t *cr = cairo_create(s);
	lh_draw(cr, w, h, &(struct lh_state){ .sel = -1, .status = "Shutting down..." });
	cairo_destroy(cr);
	if (cairo_surface_write_to_png(s, t) != CAIRO_STATUS_SUCCESS || rename(t, p)) { unlink(t); unlink(p); }
	cairo_surface_destroy(s);
}

/* frame i (0..17) of the busy circle, imageres.dll's PNG 5023; drawn as a turning arc when the art is missing.
 * The buffers live as long as the compositor: the caller does not drop them. */
struct wlr_buffer *frame_busy_circle(int i) {
	static struct wlr_buffer *f[18];
	static cairo_surface_t *strip; static bool tried;
	i = ((i % 18) + 18) % 18;
	if (f[i]) return f[i];
	if (!tried) {
		tried = true;
		char path[1100]; snprintf(path, sizeof path, "%s/logon/busy_20.png", assets_dir());
		strip = cairo_image_surface_create_from_png(path);
		if (cairo_surface_status(strip) != CAIRO_STATUS_SUCCESS || cairo_image_surface_get_height(strip) < 360) { cairo_surface_destroy(strip); strip = NULL; }
	}
	struct pix_buffer *p = pix_new(20, 20);
	cairo_t *cr = cairo_create(p->surf);
	if (strip) { cairo_set_source_surface(cr, strip, 0, -20.0 * i); cairo_paint(cr); }
	else {
		cairo_set_line_width(cr, 3);
		cairo_set_source_rgba(cr, 0.55, 0.9, 0.9, 0.35); cairo_arc(cr, 10, 10, 7.5, 0, 2 * M_PI); cairo_stroke(cr);
		cairo_set_source_rgba(cr, 0.75, 1, 1, 1); cairo_arc(cr, 10, 10, 7.5, i * 2 * M_PI / 18, i * 2 * M_PI / 18 + 1.4); cairo_stroke(cr);
	}
	cairo_destroy(cr);
	cairo_surface_flush(p->surf);
	return f[i] = &p->base;
}
