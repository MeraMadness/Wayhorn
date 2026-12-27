#ifndef WAYHORN_OUTSEL_H
#define WAYHORN_OUTSEL_H

#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>

/* Output selection for the shell clients.
 *
 * Call ui_output_bind() from the registry handler for every wl_output global (and
 * ui_output_unbind() from global_remove), then ui_output_pick() when the layer surface
 * is about to be created.
 *
 * primary == false: the output named by $WAYHORN_OUTPUT (the compositor sets it per
 *   wallpaper instance), else the first one.
 * primary == true: the compositor's primary output (published in
 *   $XDG_RUNTIME_DIR/wayhorn-primary-output.<display>, so a long-lived client follows
 *   hot-plugging), else $WAYHORN_OUTPUT, else the first one. */
struct wl_output *ui_output_bind(struct wl_registry *r, uint32_t name, uint32_t ver);
void ui_output_unbind(uint32_t name);
struct wl_output *ui_output_pick(struct wl_display *d, bool primary);
int ui_output_count(void);
struct wl_output *ui_output_get(int i);
const char *ui_output_name(struct wl_output *o);        /* its connector ("DP-1"); "" while unknown */

#endif
