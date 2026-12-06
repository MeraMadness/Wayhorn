#ifndef WAYHORN_SAVERS_H
#define WAYHORN_SAVERS_H

#include <cairo.h>

struct saver_info { const char *id, *label; };
extern const struct saver_info savers[];
extern const int n_savers;

/* draws the saver `name` (an id from savers[]) at time t seconds into a w x h area; unknown / "none" is black */
void saver_draw(const char *name, cairo_t *cr, int w, int h, double t);

#endif
