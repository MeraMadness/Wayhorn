#ifndef WAYHORN_MENU_H
#define WAYHORN_MENU_H

#include <stdbool.h>
#include <wayland-client.h>

#include "tray.h"

/* Popup context menu (for dbusmenu trees) drawn in its own full-screen overlay
 * layer surface, so a click anywhere outside dismisses it. */

struct zwlr_layer_shell_v1;

struct menu_ctx {
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wl_output *output;
	int bar_height;                 /* keep the menu above the taskbar */
};

#define MENU_PIN 0x10000            /* added to the id when the item's pin was clicked */
typedef void (*menu_activate_cb)(int id, void *user);

void menu_init(struct wl_display *display);
/* takes ownership of root; anchor_x is in output coordinates */
void menu_open(const struct menu_ctx *ctx, struct tmenu *root, double anchor_x,
	menu_activate_cb cb, void *user);
/* the next menu_open starts at anchor_x (its left edge) instead of centring on it, like Vista's Quick Launch overflow */
void menu_align_left_next(void);
void menu_close(void);
bool menu_is_open(void);
struct wl_surface *menu_surface(void);
void menu_pointer_motion(double x, double y);
void menu_pointer_button(bool pressed);

#endif
