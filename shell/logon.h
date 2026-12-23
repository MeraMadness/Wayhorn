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
extern int logon_chrome_hover;                                                                    /* 0 / 1 while the pointer is over a bottom-left button */
int logon_chrome_at(int w, int h, const char *layout, double px, double py);

#endif
