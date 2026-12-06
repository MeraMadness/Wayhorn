#ifndef WAYHORN_DVDSTYLE_H
#define WAYHORN_DVDSTYLE_H
#include <cairo.h>
#include <stdbool.h>
/* Per-style main menus, drawn in a 640 x 480 design box (4:3); the caller scales and places it. Used by the Preview and by the disc build. */
struct sty_btn { double x0, y0, x1, y1; int kind; };       /* kind: 0 play, 1 scenes, 2 notes */
int dvd_style_main(cairo_t *cr, int style, cairo_surface_t **bgs, int nbg, const char *title, const char *play, const char *scenes, const char *notes,
	bool have_scenes, bool have_notes, const char *font, bool bold, bool italic, const int fg[3], struct sty_btn *out);
bool dvd_style_known(int style);
void dvd_style_overlay(bool on);   /* true: leave the background out (a video goes underneath) */
/* the Scenes page: a 3 x 2 grid of framed thumbnails plus Previous / Menu / Next. btn = "Scenes button styles" index (4 = the style's own frame).
 * out kinds: 10 + n = thumbnail n, 3 previous, 4 menu, 5 next. Returns the number of buttons. */
int dvd_style_scenes(cairo_t *cr, int style, int btn, cairo_surface_t **bgs, int nbg, const char *scenes_txt, cairo_surface_t **tiles, const char **names, int ntiles,
	bool has_prev, bool has_next, const char *font, bool bold, bool italic, const int fg[3], struct sty_btn *out);
/* the Notes page: the notes text on a panel, with a Menu button (kind 4) */
int dvd_style_notes(cairo_t *cr, int style, cairo_surface_t **bgs, int nbg, const char *notes_txt, const char *body, const char *font, bool bold, bool italic, const int fg[3], struct sty_btn *out);
#endif
