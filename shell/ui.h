#ifndef WAYHORN_UI_H
#define WAYHORN_UI_H

#include <cairo.h>
#include <librsvg/rsvg.h>
#include <stdbool.h>

/* Shared drawing helpers for the shell clients: assets, Segoe UI, Plasma-style
 * SVG nine-patches (rendered through librsvg), freedesktop icon lookup. */

struct rect { double x, y, w, h; };

struct svgfile {
	RsvgHandle *h;
	double w, hgt;
};

const char *ui_assets_dir(void);
extern const char *ui_font;      /* "Segoe UI 9" or a fallback */
extern const char *ui_font_bold; /* "Segoe UI Bold 9" or a fallback */
void ui_init(void);

bool svg_open(struct svgfile *s, const char *relpath);
bool svg_element_rect(struct svgfile *s, const char *id, struct rect *r);
void svg_draw_element(cairo_t *cr, struct svgfile *s, const char *id,
	struct rect src, struct rect dst);
/* prefix may be NULL or "" for files whose pieces are named plain "topleft" etc. */
void svg_nine_patch(cairo_t *cr, struct svgfile *s, const char *prefix,
	double x, double y, double w, double h);
/* same, cached as a surface */
cairo_surface_t *svg_frame(struct svgfile *s, const char *prefix, int w, int h);

/* icon by theme name or absolute path, scaled to size x size; cached */
cairo_surface_t *ui_icon(const char *name, int size);
/* same, but falls back to Vista's generic application icon (icons/app.png) when nothing is found */
cairo_surface_t *ui_icon_or_app(const char *name, int size);
extern bool ui_window_icon_generic;                                                 /* the last ui_window_icon() found nothing better than the plain window */
void ui_given_icon_path(const char *app_id, char *out, size_t n);                   /* the picture a window gave for itself, kept by the compositor */
cairo_surface_t *ui_window_icon(const char *app_id, const char *title, int size);   /* the same for a window: Wayhorn's own boxes by id and title */
/* Windows Vista Basic: transparency off in the appearance file. Gives the window colour, true when the glass is switched off. */
enum { UI_SCHEME_AERO, UI_SCHEME_BASIC, UI_SCHEME_STANDARD, UI_SCHEME_CLASSIC };
int ui_scheme(void);                          /* Appearance Settings > Color scheme */
void ui_classic_face(double rgb[3]);
void ui_classic_edge(cairo_t *cr, double x, double y, double w, double h, int style, bool fill);   /* 0 raised, 1 pressed, 2 thin sunken */
bool ui_basic_theme(double rgb[3]);
bool ui_classic(void);
bool ui_dark(void);                            /* dark mode on (Personalization; or the system's, with "automatic") */
cairo_surface_t *ui_vstyle_part(const char *part, int margins[4], int *count);   /* the imported visual style's picture for a part, NULL without one */
void ui_vstyle_draw(cairo_t *cr, cairo_surface_t *s, const int m[4], int count, int state, double x, double y, double w, double h, double alpha);
const char *ui_asset(const char *rel, char *out, size_t n);          /* the path of a picture of the shell: the visual style's own (a Longhorn build's icons) when it has one */
const char *ui_icon_set_asset(const char *set, const char *rel, char *out, size_t n);   /* the same from one icon set: a style's folder name, or "vista" */
int ui_longhorn(void);                                               /* which Longhorn the visual style is (UI_LH_*), 0 for none, Classic and dark */
enum { UI_LH_4074 = 1, UI_LH_PLEX, UI_LH_BETA1 };
bool ui_vstyle_color(const char *key, double rgb[3]);              /* a colour of the imported style (style.ini "<key>=#RRGGBB") */
int ui_dark_pref(void);                         /* 0 light, 1 dark, 2 automatic */
void ui_dark_disable(bool off);                 /* while drawing for a file or a disc (a DVD menu): never dark */
void ui_band_text(bool on);                     /* ui_text draws every colour white (soft grey for the greys): text on a coloured band */
void ui_dark_text(bool on);                     /* the program draws a dark page: dark text colours are drawn light */
void ui_dark_rgb(double *r, double *g, double *b);   /* that mapping, for colours drawn without ui_text */
void ui_dark_bg_rgb(double *r, double *g, double *b);   /* a light background colour as a dark one of the same tint */
int ui_font_smoothing(void);                   /* Effects: 0 off, 1 Standard, 2 ClearType */
bool ui_menu_shadows(void);                   /* Effects: "Show shadows under menus" */
bool ui_drag_contents(void);                  /* Effects: "Show window contents while dragging" */                         /* Windows Classic or Windows Standard */
void ui_set_face(cairo_t *cr);                 /* the dialog face: 240 grey, or the classic 3D face */
void ui_set_highlight(cairo_t *cr);            /* the selection colour of the scheme */
void ui_classic_field(cairo_t *cr, double x, double y, double w, double h, bool white);   /* the 2 px sunken field edge */
/* true when a Vista-style icon theme (WAYHORN_ICON_THEME, ~/.config/wayhorn/icon-theme, or any installed theme with vista or aero in its name) is in use */
bool ui_wh_theme_active(void);
struct ui_xclock { char zone[64], name[48]; };
int ui_extra_clocks(struct ui_xclock out[2]);  /* Date and Time > Additional Clocks that are switched on */
struct tm;
void ui_time_in_zone(const char *zone, struct tm *out);
int ui_double_click_ms(void);                 /* Mouse Properties: the double-click time, in ms */
void ui_play_sound(const char *event); /* a Vista sound event ("WindowsLogon", ".Default", ...) or "Startup", as Personalize > Sounds says */
void ui_play_sound_wait(const char *event, int max_ms);   /* the same, waiting until it has played (logoff, shutdown) */
struct ui_sound_event { const char *key, *label; int group; const char *def, *glass, *pearl; };   /* group: 0 Windows, 1 Windows Explorer */
const struct ui_sound_event *ui_sound_events(int *n);
extern const char *const ui_sound_groups[2];
bool ui_media_dir(char *out, size_t n);                                  /* win/Media, beside the stock art */
bool ui_sound_scheme_installed(const char *scheme);                      /* "glass" / "pearl": the Ultimate Extras schemes */
bool ui_sound_scheme_file(const char *scheme, const struct ui_sound_event *e, char *out, size_t n);
void ui_sound_current(const struct ui_sound_event *e, char *out, size_t n);   /* what the event plays now ("" none) */
cairo_surface_t *ui_icon_wh(const char *name, int size); /* only the Vista theme; NULL if absent (cache-owned) */

/* draws single-line text (ellipsized); returns the laid-out pixel width */
int ui_text(cairo_t *cr, const char *font, const char *text, double x, double y,
	double w, int align /* 0 left, 1 center, 2 right */,
	double r, double g, double b, double a, bool shadow);
int ui_text_width(const char *font, const char *text);
int ui_button_state(bool enabled, bool hot, bool down, bool def);
/* an imported visual style's control part ("controls/groupbox", "controls/progress_fill", "controls/header"...: see
 * tools/msstyles-import.py), stretched over the box or (glyph) centred in it; false: draw your own */
bool ui_vstyle_control(cairo_t *cr, const char *part, int state, double x, double y, double w, double h);
bool ui_vstyle_glyph(cairo_t *cr, const char *part, int state, double x, double y, double w, double h);
void ui_button_frame(cairo_t *cr, double x, double y, double w, double h, int state);
void ui_checkbox(cairo_t *cr, double x, double y, bool checked, bool enabled, bool hot, bool down);   /* real Aero 13x13 */
void ui_radio(cairo_t *cr, double x, double y, bool checked, bool enabled, bool hot, bool down);
void ui_combo_frame(cairo_t *cr, double x, double y, double w, double h, bool enabled, bool hot, bool open);
void ui_list_box(cairo_t *cr, double x, double y, double w, double h);           /* a list / edit box frame, white inside */
void ui_tab_page(cairo_t *cr, double x, double y, double w, double h);            /* a tab control's page */
void ui_tab_selected(cairo_t *cr, double x, double y, double w, double page_y);   /* the selected tab joined to the page */
void ui_tab_unselected(cairo_t *cr, double x, double y, double w, bool left_border, bool right_border);
void ui_glass_hover(cairo_t *cr, double x, double y, double w, double h, double radius, int kind);   /* kind 0 hover, 1 selected, 2 hover on dark glass */
void ui_scrollbar_v(cairo_t *cr, double x, double y, double h, double thumb_y, double thumb_h, bool hot);   /* the real Aero push button */
void ui_paint_best(cairo_t *cr, cairo_surface_t *pic, double alpha);   /* an unchanging picture at the current scale, best filter; the scaled copy is kept */
int ui_text_mn(cairo_t *cr, const char *font, const char *text, double x, double y,
	double w, int align, double r, double g, double b, double a, bool shadow);   /* '&' marks the underlined letter */
const char *ui_strip_mn(const char *text, char *out, size_t n);

struct tm;
/* Vista analog clock (clock/clock.svg face + hands drawn like the reference). */
void ui_analog_clock(cairo_t *cr, struct svgfile *face, bool have, double cx, double cy,
	double size, const struct tm *tm);

/* Light Vista dialog (clock/dialog.svg) with its content margins. */
struct ui_margins { double l, r, t, b; };
void ui_dialog(cairo_t *cr, struct svgfile *dlg, bool have, double x, double y, double w, double h,
	struct ui_margins *m);

/* the Windows Media Player taskbar toolbar (169 x 24) and its Now Playing panel */
/* the Windows Media Player taskbar toolbar, drawn with the player's own skin images (local-assets/wmp) */
#define UI_WMP_W 170
#define UI_WMP_H 25
#define UI_WMP_VOL_X 36          /* the volume slider, over the transport buttons while it is open */
#define UI_WMP_VOL_Y 4
enum { UI_WMP_STOP, UI_WMP_PREV, UI_WMP_PLAY, UI_WMP_NEXT, UI_WMP_MUTE, UI_WMP_VOLUME, UI_WMP_ICON, UI_WMP_SWITCH, UI_WMP_RESTORE,
	UI_WMP_N, UI_WMP_SLIDER = UI_WMP_N };
int ui_wmp_hit(double x, double y);              /* the button at a point of the toolbar, -1 none */
struct rect ui_wmp_volume_rect(void);
int ui_wmp_volume_at(double x);                  /* the volume (percent) at x on the slider */
void ui_wmp_toolbar(cairo_t *cr, double x, double y, int status, bool muted, int hover, int down, bool can_prev, bool can_next, int volume);
void ui_wmp_panel(cairo_t *cr, double x, double y, double w, double h, const char *png);

#endif
