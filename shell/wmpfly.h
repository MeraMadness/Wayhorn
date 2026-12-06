#ifndef WAYHORN_WMPFLY_H
#define WAYHORN_WMPFLY_H

#include <stdbool.h>

#include "menu.h"

/* The Now Playing flyout above the Windows Media Player taskbar toolbar, as the real one shows it: with a cover (or video) the picture fills
 * the panel, bright; without one, up to three lines of white text and the blue seek bar. With several players a small label says which one
 * is shown ("Firefox  1/2"). Click-through; `left` is where the toolbar's left edge is, the flyout centres over the toolbar (169 px wide). */
struct wmpfly_info {
	const char *art, *title, *artist, *album, *name;     /* art: a PNG path or "" */
	int idx, count;                                      /* which player of how many */
	double len, pos;                                     /* seconds; len 0 = unknown */
};
void wmpfly_show(const struct menu_ctx *ctx, double left, int screen_w, const struct wmpfly_info *i);
void wmpfly_update(const struct wmpfly_info *i);        /* the track or the position changed while it is up */
void wmpfly_hide(void);
bool wmpfly_visible(void);

#endif
