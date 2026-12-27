#ifndef WAYHORN_LOGON_H
#define WAYHORN_LOGON_H

#include <cairo.h>
#include <stdbool.h>
#include <stddef.h>

/* The Vista logon look, shared by the lock screen and the login greeter. */

#define LOGON_TILE   112
#define LOGON_FIELD_H 30
#define LOGON_BTN    30

extern const char *logon_font_big, *logon_font_mid, *logon_font_small, *logon_font_name, *logon_font_9, *logon_font_btn;

void logon_init(void);
/* wallpaper darkened with a vignette */
void logon_background(cairo_t *cr, int w, int h);
void logon_chrome(cairo_t *cr, int w, int h, const char *layout);   /* Vista logo + the two bottom-left buttons */
void logon_chrome_ex(cairo_t *cr, int w, int h, const char *layout, bool access);   /* access false: without ease of access */
/* user picture frame with a silhouette; selected tiles get a soft highlight */
void logon_tile(cairo_t *cr, double x, double y, double size, bool highlight);
void logon_small_tile(cairo_t *cr, double x, double y);          /* the 80 px unselected tile (picture under authui's frame art) */
void logon_button(cairo_t *cr, double x, double y, double w, double h, int state);
cairo_surface_t *logon_user_picture(void);
/* somebody else's picture for the greeter, which may not read their home: ~/.face if it can, the copy each session leaves in
 * /var/lib/wayhorn/faces, AccountsService's; else Vista's default. The caller keeps it. */
cairo_surface_t *logon_picture_of(const char *user, const char *home, unsigned uid);
void logon_tile_pic(cairo_t *cr, double x, double y, double size, cairo_surface_t *pic);
void logon_small_tile_pic(cairo_t *cr, double x, double y, cairo_surface_t *pic, int state);   /* 0 normal, 1 pointer, 2 keyboard, 3 both */
/* the red power button and its arrow at the bottom right (58 x 28 at w-92, h-62), and the grey menu the arrow opens */
enum { LOGON_P_NONE, LOGON_P_POWER, LOGON_P_ARROW, LOGON_P_RESTART, LOGON_P_SHUTDOWN };
void logon_power(cairo_t *cr, int w, int h, int hot, int focus, bool pressed);
void logon_power_menu(cairo_t *cr, int w, int h, int hot);
int logon_power_at(int w, int h, bool menu, double px, double py);
/* "Welcome", "Logging off..." : the turning circle and the text, 50 px above the middle */
void logon_status(cairo_t *cr, int w, int h, const char *text, int frame);
/* the message page: icon, text and the OK button (its box is returned) */
struct logon_box { double x, y, w, h; };
struct logon_box logon_message(cairo_t *cr, int w, int h, const char *msg, int state);
void logon_user_picture_reload(void);       /* after the account picture changed */       /* ~/.face, or Vista's default account picture */
cairo_surface_t *logon_art(const char *name);    /* a PNG from the logon art folder, cached; NULL if missing */

/* password box + blue arrow button laid out as one centred row */
struct logon_row { double field_x, field_y, field_w, field_h, btn_x, btn_y; };
struct logon_row logon_row_at(double cx, double y);
struct logon_row logon_row_lock(double cx, double y);            /* the lock screen's row: 225x23 box centred on cx, arrow beside it */
void logon_password_row(cairo_t *cr, const struct logon_row *r, size_t nchars, bool busy);
bool logon_over_button(const struct logon_row *r, double px, double py);
void logon_password_row_s(cairo_t *cr, const struct logon_row *r, size_t nchars, int state);   /* the arrow: 0 normal, 1 hot, 2 pressed / busy */
extern bool logon_caret_on;
extern bool logon_pw_selected;                  /* Ctrl+A: the whole password is selected (drawn highlighted, typing replaces it) */
extern int logon_chrome_focus;                  /* the same for the keyboard focus */
extern int logon_chrome_hover;                                                                    /* 0 / 1 while the pointer is over a bottom-left button */
int logon_chrome_at(int w, int h, const char *layout, double px, double py);

#endif
