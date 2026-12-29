/* Wayhorn Media Center: what its parts share (mediacenter.c the core and the Start page, mcbrowse.c the galleries,
 * lists, details and dialogs, mclib.c the library, mcplay.c playback, mctv.c IPTV and radio).
 * Everything is drawn in Media Center's design space: 768 units high, DW units wide. */
#pragma once
#include <cairo.h>
#include <stdbool.h>
#include <stddef.h>
#include <xkbcommon/xkbcommon.h>

/* ---------- time and easing (MCML's interpolations) ---------- */
double now_s(void);
double clamp01(double v);
double lerp(double a, double b, double t);
double scurve(double t);
double ease_in(double t, double strength);
double seg(double now, double t0, double d);

/* ---------- colours, fonts (Colors.mcml, FontNames.mcml) ---------- */
#define C_OFFWHITE   242 / 255.0, 242 / 255.0, 242 / 255.0
#define C_LIGHTBLUE  151 / 255.0, 217 / 255.0, 255 / 255.0
#define C_MEDIUMBLUE   2 / 255.0, 166 / 255.0, 212 / 255.0
#define C_DARKBLUE     5 / 255.0,  33 / 255.0,  92 / 255.0
extern const double offwhite[3], lightblue[3], mediumblue[3], darkblue[3];
#define F_SEMI  "Segoe Media Center Semibold,"   /* the comma: a family name, not "Segoe Media Center" + a weight */
#define F_REG   "Segoe Media Center,"
#define F_LIGHT "Segoe Media Center Light,"

/* ---------- the window ---------- */
extern int W, H;
extern double S, DW, OY;
extern bool running;
extern char asset_dir[1024];

/* ---------- pictures, sounds, text ---------- */
cairo_surface_t *img(const char *name);          /* ehres.dll's picture by resource name, cached */
void img_put(const char *name, cairo_surface_t *s);
int iw(cairo_surface_t *s);
int ih(cairo_surface_t *s);
void sound(const char *name);                    /* focus_a, select_a, miniselect_a, error_a, page_transition, intro_a */
void run_cmd(const char *cmd);                   /* sh -c, detached */
void draw_img(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double h, double alpha);
void draw_img_fit(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double h, double alpha, bool fill);   /* keep the aspect: fit inside, or fill and crop */
void draw_nine(cairo_t *cr, cairo_surface_t *s, const int m[4], double x, double y, double w, double h, double alpha);
void text_size(cairo_t *cr, const char *font, double pt, const char *s, int *w, int *h);
void draw_text(cairo_t *cr, const char *font, double pt, const char *s, double x, double y, const double rgb[3], double alpha);
/* one line cut with "..." to max_w (0 = no limit); align 0 left, 1 centre, 2 right of x; returns the drawn width */
double draw_text_w(cairo_t *cr, const char *font, double pt, const char *s, double x, double y, double max_w, int align, const double rgb[3], double alpha);
/* wrapped text in a box, at most max_lines lines; returns the height used */
double draw_text_box(cairo_t *cr, const char *font, double pt, const char *s, double x, double y, double w, int max_lines, const double rgb[3], double alpha);
void draw_shadow(cairo_t *cr, double x, double y, double w, double h, double alpha);   /* Overlays.Shadow round a box */
void draw_focus_frame(cairo_t *cr, double x, double y, double w, double h, double alpha);   /* the gallery's selector */

/* ---------- mouse targets: collected while drawing, in design units ---------- */
void add_hit(double x, double y, double w, double h, int id);
extern int hover_id, press_id;
double chrome_alpha(double now);                 /* the mouse's toolbars: 0 hidden .. 1 shown */

/* ---------- pages: a stack over the Start page ---------- */
struct page;
struct page_ops {
	void (*draw)(cairo_t *cr, struct page *p, double now);
	bool (*key)(struct page *p, xkb_keysym_t sym, bool down, double now);   /* true: handled */
	void (*motion)(struct page *p, int hit, double x, double y, double now);
	bool (*click)(struct page *p, int hit, double x, double y, double now);
	void (*wheel)(struct page *p, int dir, double now);
	void (*text)(struct page *p, const char *utf8, double now);           /* typed characters (search) */
	void (*free)(struct page *p);
	void (*shown)(struct page *p, double now);                            /* on top again after the page above went */
	void (*context)(struct page *p, int hit, double now);                 /* right click, Ctrl+D, the Menu key: the context menu */
};
struct page {
	const struct page_ops *ops;
	void *d;
	double t0;
	bool media;                  /* a full-screen picture or video: no background, no "now playing" inset */
	bool no_chrome;              /* draws its own mouse controls */
	bool overlay;                /* drawn over the page below (dialogs, menus) */
	bool push_back;              /* an overlay that pushes the page below back (context menu: 0.95, half opacity) */
	char title[128];
};
#define HIT_PAGE 1000            /* hit ids of pages start here */
struct page *page_new(const struct page_ops *ops, void *d, const char *title);
void page_push(struct page *p);
void page_pop(void);
void page_replace(struct page *p);
void page_home(void);
struct page *page_top(void);
int page_depth(void);
extern bool video_fresh; bool video_page(struct page *p), video_running(void);
void request_redraw(void);

/* ---------- shared pieces of the browse pages (mcbrowse.c) ---------- */
void draw_page_title(cairo_t *cr, const char *title, double alpha);                 /* the big light title at the top right */
void draw_corner_title(cairo_t *cr, const char *title, double alpha);               /* "settings", "now playing" at the top left */

/* the Media Center dialog (LIBRARY SETUP, PLAY DVD): a title in capitals, a text, one or two buttons */
void dialog_show(const char *title, const char *text, const char *b1, const char *b2, void (*done)(int choice, void *u), void *u);

/* ---------- entry points of the parts ---------- */
void lib_init(void);                             /* mclib.c: starts scanning the library in the background */
int lib_fd(void);                                /* readable when scan / thumbnail results are waiting */
void lib_dispatch(void);
void open_pictures(void);                        /* mcbrowse.c */
void open_videos(void);
void open_music(void);
void open_music_search(void);
void open_recorded_tv(void);
void open_settings(void);
void play_all_pictures(void);
void play_all_music(void);
void play_dvd(void);
void tv_tick(void);
void open_live_tv(void);                         /* mctv.c */
void open_radio(void);
void play_init(void);                            /* mcplay.c */
void play_tick(double now);
bool play_active(void);                          /* music (or radio) playing or paused */
void draw_now_playing_inset(cairo_t *cr, double now);   /* the small cover at the bottom left of the pages */
void open_now_playing(void);
void open_queue(void);
const char *now_playing_title(void);
void transport(int cmd);                         /* the transport toolbar: see enum tcmd */
enum tcmd { T_PLAYPAUSE, T_STOP, T_PREV, T_NEXT, T_REW, T_FF, T_CHUP, T_CHDN, T_REC };
bool transport_enabled(int cmd);
extern bool media_only;                          /* Tasks > media only: no minimize / close */

/* ---------- settings (~/.config/wayhorn/mediacenter) ---------- */
const char *cfg_get(const char *key, const char *def);
int cfg_int(const char *key, int def);
void cfg_set(const char *key, const char *value);
void cfg_save(void);

/* ---------- playback (mcplay.c), called by the pages ---------- */
struct mitem;
void play_pictures(struct mitem **v, int n, int start, bool slideshow);   /* the viewer, or the slide show from `start` */
void play_songs(struct mitem **v, int n, int start, bool add_to_queue);  /* replace the queue (and play) or add to it */
void play_video(const char *path, const char *title);                    /* full screen; also dvd:// and stream URLs */
void play_stream_audio(const char *url, const char *title, const char *subtitle);   /* radio */
void open_visualizer(void);

/* ---------- shared list widgets (mcbrowse.c) ---------- */
/* a column of Media Center buttons (now playing's actions, settings): the focused one on the glossy label background */
void draw_button_list(cairo_t *cr, const char *const *labels, int n, int focus, bool focused, double x, double y, double w, double pitch, int hit_base, double alpha);
double text_baseline(cairo_t *cr, const char *font, double pt);
/* live TV: the stream full screen, with the channel info bar; chan(+1/-1) changes channel, guide() lists them */
void play_video_tv(const char *url, const char *title, const char *subtitle, void (*chan)(int dir), void (*guide)(void));
/* Media Center's button background: 0 without focus, 1 focused (Common.Button.Left.Focus + its overlay), 2 dormant */
void draw_btn(cairo_t *cr, int state, double x, double y, double w, double h, double alpha);
/* the programme on the tuned channel now (mctv.c): its title, "20.30 - 21.30  next: ...", how far it has gone */
bool tv_now(char *title, size_t tn, char *times, size_t mn, double *progress);
/* a page asking for a line of text (a server address, a user name, a password): Enter confirms, Esc cancels */
void text_prompt(const char *title, const char *label, const char *initial, bool secret, void (*done)(const char *text, void *u), void *u);
void open_jellyfin(void);                        /* mcjelly.c */
void jellyfin_settings(void);
void tv_lists_settings(void);                    /* mctv.c: Settings > TV > Channel Lists */
/* a gallery page filled from elsewhere (Jellyfin): the same pivots, gallery, details and counter as the libraries */
enum rmode { RM_ROW1 = 1, RM_SQUARE1 = 2, RM_GRID3 = 0, RM_LIST = 3, RM_POSTER2 = 6 };
struct rentry { const char *label, *sub1, *sub2; struct mitem *item; };
struct page *rpage_new(const char *title, const char *const *pivots, int npiv, const char *cmd,
	void (*open)(struct page *p, int index, void *u), void (*pivot)(struct page *p, int piv, void *u), void (*command)(struct page *p, void *u), void *u);
void rpage_set(struct page *p, const struct rentry *v, int n, int mode, const char *empty);   /* replaces the entries */
int rpage_pivot(struct page *p);
void play_video_from(const char *path, const char *title, double start);   /* mcplay.c: from `start` seconds */
bool page_alive(struct page *p);                 /* still on the stack (for answers that arrive late) */
void jf_tick(void);                              /* mcjelly.c: hands the finished requests to their pages */
void rpage_on_free(struct page *p, void (*fn)(void *u));
/* its own More Info entries (labels must outlive the page): fn gets the entry's index and which label */
void rpage_context(struct page *p, const char *const *labels, int n, void (*fn)(struct page *p, int index, int which, void *u));
/* a settings-like page of choices (mcbrowse.c); labels must outlive the page */
void *menu_open(const char *title, const char *heading);
void menu_item(void *menu, const char *label, void (*run)(void *arg), void *arg);
void play_video_remote(const char *path, const char *title, double start, const char *id);   /* reports to Jellyfin */
extern void (*remote_report)(const char *id, int event, double pos, bool paused);

/* mcinput.c: gamepads and remote controls; they act through these (mediacenter.c) */
enum { R_NONE, R_HOME, R_MOREINFO, R_GUIDE, R_LIVETV, R_RECTV, R_DVD, R_MUSIC, R_PICTURES, R_VIDEOS, R_RADIO, R_RECORD };
void input_init(void);
void input_tick(double now);
bool remote_code(uint32_t code, bool down);
void remote_key(unsigned sym, bool down);
void remote_act(int act);
bool focused_now(void);
bool paint_parallel(cairo_t *cr, cairo_surface_t *src, double ox, double oy, double sx, double sy, cairo_filter_t f);
void open_games(void);                           /* mcgames.c: games of emulators */
void games_tick(void);
void games_init(void);
void games_settings(void);
int games_link_covers(cairo_surface_t **out, int max);
void open_tv_guide(void);                       /* mctv.c */
bool tv_tune_number(int num);
