#ifndef WAYHORN_TOOLTIP_H
#define WAYHORN_TOOLTIP_H

#include "menu.h"

/* Small click-through tooltip above the taskbar, centred on anchor_x.
 * ctx is the same layer-shell context the popup menu uses. */
void tooltip_show(const struct menu_ctx *ctx, const char *text, double anchor_x, int screen_w);
void tooltip_hide(void);

#endif
