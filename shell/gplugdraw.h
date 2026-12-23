/* Drawing an add-on gadget (shell/gplugin.c's format) at its place: the panel, then the command's output. Shared by the
 * Sidebar and the Gadget Maker's preview, so the preview is the Sidebar's own picture. */
#ifndef WAYHORN_GPLUGDRAW_H
#define WAYHORN_GPLUGDRAW_H
#include <cairo.h>
/* panel: 0 dark, 1 glass, 2 none; out: the command's output (NULL: "Loading..."); dir: the gadget's folder, for images */
void gplug_render(cairo_t *cr, const char *out, const char *dir, int panel, double x, double y, double w, double h);
#endif
