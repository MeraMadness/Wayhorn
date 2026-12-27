/* wayhorn-explorer: the colours that follow the colour scheme, in one place (the start of a palette: a dark mode is
 * a second set of these). Each is "r, g, b" for ui_text and cairo_set_source_rgb.
 *   NAVH, NAVL  the white heading and link text of the blue-green task pane (a Longhorn style's light pane: its own blue)
 *   NAVLH(h), NAVLB(h)  a link of the pane that dims under the pointer
 *   LNK1, LNK2  Vista's link blue and its darker (visited / heading) blue
 *   HDG         the dark blue of the page headings
 * The classic schemes (measured in the VM) make the pane white, the links navy and the headings black. */
#ifndef WH_EXPLORER_PALETTE_H
#define WH_EXPLORER_PALETTE_H
/* the pane is light: the classic schemes', and the task pane of the builds 4029, 4053 and 4074 */
static inline bool nav_light(void) { int l = ui_longhorn(); return l == UI_LH_4074 || l == UI_LH_PLEX; }
static inline const double *nav_rgb(bool head) {
	static const double white[3] = { 1, 1, 1 }, black[3] = { 0, 0, 0 }, navy[3] = { 0, 0, 0.5 }; static double c[3];
	if (ui_classic()) return head ? black : navy;
	if (!nav_light()) return white;
	c[0] = 0.15; c[1] = 0.36; c[2] = 0.75; ui_vstyle_color(head ? "taskpane.head" : "taskpane.text", c); return c;
}
static inline bool nav_plain(void) { return ui_classic() || nav_light(); }   /* a light pane: its links do not dim */
#define NAVLH(h) (nav_plain() ? nav_rgb(false)[0] : (h) ? 0.85 : 1), (nav_plain() ? nav_rgb(false)[1] : 1), (nav_plain() ? nav_rgb(false)[2] : 1)
#define NAVLB(h) (nav_plain() ? nav_rgb(false)[0] : 1), (nav_plain() ? nav_rgb(false)[1] : 1), (nav_plain() ? nav_rgb(false)[2] : (h) ? 0.85 : 1)
#define NAVH nav_rgb(true)[0], nav_rgb(true)[1], nav_rgb(true)[2]
#define NAVL nav_rgb(false)[0], nav_rgb(false)[1], nav_rgb(false)[2]
#define LNK1 (ui_classic() ? 0.0 : 0.0), (ui_classic() ? 0.0 : 102 / 255.0), (ui_classic() ? 0.5 : 204 / 255.0)
#define LNK2 (ui_classic() ? 0.0 : 0.0), (ui_classic() ? 0.0 : 51 / 255.0), (ui_classic() ? 0.5 : 153 / 255.0)
#define HDG (ui_classic() ? 0.0 : 0.0), (ui_classic() ? 0.0 : 0.2), (ui_classic() ? 0.0 : 0.6)
/* Dark mode (ui_dark()): Windows 7 Media Center's black. Backgrounds are set here; the text is made light by ui_dark_text().
 *   DK_BG    the file list and the panes            DK_NAV   the navigation pane
 *   DK_LINE  splitters and separators                DK_HDR1/2  a column header's gradient */
#define DK_BG    27 / 255.0, 27 / 255.0, 27 / 255.0
#define DK_NAV   33 / 255.0, 33 / 255.0, 34 / 255.0
#define DK_LINE  62 / 255.0, 62 / 255.0, 64 / 255.0
#define DK_HDR1  52 / 255.0, 52 / 255.0, 54 / 255.0
#define DK_HDR2  38 / 255.0, 38 / 255.0, 40 / 255.0
/* the menus in the dark: a near-black face in a grey edge, the gutter and separators a shade lighter */
#define DKM_FACE 30 / 255.0, 30 / 255.0, 32 / 255.0
#define DKM_EDGE 78 / 255.0, 78 / 255.0, 82 / 255.0
#define DKM_RULE 58 / 255.0, 58 / 255.0, 62 / 255.0
#define DK_PAGE  25 / 255.0, 25 / 255.0, 27 / 255.0           /* a dialog's page (white in the light) */
#define LIGHT_BG 252 / 255.0, 252 / 255.0, 252 / 255.0
/* a page's white (Control Panel pages, dialogs), or the dark page; white stays white in the light and in the classic schemes */
static inline void set_page(cairo_t *cr) { if (ui_dark()) cairo_set_source_rgb(cr, DK_PAGE); else cairo_set_source_rgb(cr, 1, 1, 1); }
static inline void set_light_bg(cairo_t *cr) { if (ui_dark()) cairo_set_source_rgb(cr, DK_BG); else cairo_set_source_rgb(cr, LIGHT_BG); }
/* The Control Panel pages were drawn for white: between darken_on.h and darken_off.h (in cpanel.c, update.c and around
 * the applets' includes) every light colour they set is turned into a dark one of the same tint (light grey-blue: dark
 * blue-grey, pink: dark red), so their bars, boxes and banners need no dark variant each. Dark colours, images and text
 * (ui_text, lightened apart) pass unchanged, and nothing changes in the light or the classic schemes. */
static inline void dk_map(double *r, double *g, double *b) {
	if (!ui_dark()) return;
	double l = 0.2126 * *r + 0.7152 * *g + 0.0722 * *b;
	if (l <= 0.6) return;
	double t = 0.07 + (1 - l) * 0.75, k = t / l;
	*r *= k; *g *= k; *b *= k;
}
static inline void dk_src_rgb(cairo_t *cr, double r, double g, double b) { dk_map(&r, &g, &b); cairo_set_source_rgb(cr, r, g, b); }
static inline void dk_src_rgba(cairo_t *cr, double r, double g, double b, double a) { dk_map(&r, &g, &b); cairo_set_source_rgba(cr, r, g, b, a); }
static inline void dk_stop_rgb(cairo_pattern_t *p, double o, double r, double g, double b) { dk_map(&r, &g, &b); cairo_pattern_add_color_stop_rgb(p, o, r, g, b); }
static inline void dk_stop_rgba(cairo_pattern_t *p, double o, double r, double g, double b, double a) { dk_map(&r, &g, &b); cairo_pattern_add_color_stop_rgba(p, o, r, g, b, a); }
#endif
