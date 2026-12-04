/* wmpdisc: Wayhorn Media Player's disc video playback (DVD-Video with menus, Blu-ray) through libmpv.
 * mpv decodes and plays the sound itself; the picture comes back as a cairo surface the player draws in Now Playing. */
#ifndef WMPDISC_H
#define WMPDISC_H
#include <stdbool.h>
#include <cairo.h>

enum { WD_CD = 1, WD_DVD = 2, WD_BLURAY = 3 };            /* the same numbers as the player's disc kinds */

struct wd_track { int id; bool selected; char lang[16]; char title[80]; char codec[24]; };

bool wd_open(const char *uri, const char *device, int kind, double volume);   /* starts playing; false when mpv could not start */
void wd_close(void);
bool wd_active(void);
bool wd_poll(void);                            /* pump mpv's events and render a new picture; true when the window must be redrawn */
cairo_surface_t *wd_frame(void);               /* the newest picture at display size (aspect ratio applied), or NULL */
double wd_pos(void);                           /* seconds */
double wd_dur(void);                           /* seconds, 0 when unknown (menus) */
bool wd_paused(void);
bool wd_ended(void);                           /* the disc finished or stopped by itself */
const char *wd_title(void);
void wd_pause(bool p);
void wd_seek(double frac);
void wd_volume(double v);                      /* 0..1 */
void wd_chapter(int dir);                      /* +1 next, -1 previous */
void wd_nav(const char *what);                 /* DVD navigation: up down left right select menu prev */
void wd_mouse(double x, double y, bool click); /* in picture pixels; the highlighted menu button follows, a click plays it */
int  wd_tracks(const char *type, struct wd_track *out, int max);               /* "audio" or "sub": what the disc offers */
void wd_set_track(const char *type, int id);   /* id 0 = off (subtitles) */
void wd_dvd_menu(const char *which);           /* "root", "title" or "top": jump to that DVD menu */
void wd_speed(double s);
int  wd_chapters(double *start, int max);      /* audio CD: where every track starts (seconds); 0 until the disc is read */
int  wd_cur_chapter(void);                     /* the chapter (CD track, 0-based) playing now */
void wd_set_chapter(int n);
void wd_start_at(int chapter);                 /* right after wd_open: begin at this chapter */
void wd_seek_abs(double secs);
#endif
