#ifndef WAYHORN_OVERLAY_H
#define WAYHORN_OVERLAY_H

#include <cairo.h>
#include <stdbool.h>
#include <stdint.h>
#include <xkbcommon/xkbcommon.h>

/* A full-screen transparent layer-shell surface for flyouts (clock, volume, ...).
 * Clicking outside the flyout is the app's job (it sees every click); running
 * the same binary again while it is open closes it (toggle), which is how the
 * taskbar opens and closes it. */

struct overlay_ops {
	void (*draw)(cairo_t *cr, int w, int h, void *user);
	void (*motion)(double x, double y, void *user);
	void (*button)(bool pressed, uint32_t button, double x, double y, void *user);
	void (*axis)(double dy, void *user);
	void (*key)(xkb_keysym_t sym, const char *utf8, void *user);
	void (*tick)(void *user);             /* once a second, then redraws */
	/* drag and drop onto the surface: a "application/x-wayhorn-gadget" drag (the Gadget Gallery) is offered to these */
	void (*dnd_motion)(double x, double y, void *user);
	void (*dnd_leave)(void *user);
	void (*dnd_drop)(const char *data, double x, double y, void *user);
	/* files dragged from a file manager (text/uri-list): one URI per line */
	void (*dnd_drop_uris)(const char *uris, double x, double y, void *user);
};

/* name: toggle/pid-file name; ns: layer-shell namespace ("wayhorn-" prefix gets
 * compositor blur behind painted pixels); layer: 0..3 (zwlr layer values) */
struct overlay_cfg {
	uint32_t anchor;        /* zwlr_layer_surface_v1 anchor bits; 0 = all four edges */
	int width, height;      /* 0 = fill */
	int exclusive;          /* exclusive zone, -1 = ignore others */
	int keyboard;           /* keyboard interactivity: 0 none, 1 exclusive */
	int margin_t, margin_r, margin_b, margin_l;   /* layer-shell margins: where a floating surface sits */
};

/* cfg == NULL: full-screen, exclusive keyboard (a flyout) */
int overlay_main_cfg(const char *name, const char *ns, int layer,
	const struct overlay_ops *ops, void *user, const struct overlay_cfg *cfg);
/* set before overlay_main_cfg: use the output $WAYHORN_OUTPUT names (a non-primary monitor) instead of the primary one */
extern bool overlay_secondary;
/* called when the keyboard focus leaves the surface (the user clicked another window) */
extern void (*overlay_kb_leave_hook)(void);
/* milliseconds between ops->tick calls (default 1000): animations ask for less */
extern int overlay_tick_ms;
extern bool overlay_tick_skip;     /* set by a tick that changed nothing: no redraw follows */
int overlay_main(const char *name, const char *ns, int layer,
	const struct overlay_ops *ops, void *user);
void overlay_redraw(void);
/* a drag that starts on this surface (files leaving the desktop): call it from the first motion after a press; the icon is the picture that follows the pointer */
bool overlay_start_drag(const char *uris, cairo_surface_t *icon, int w, int h);
bool overlay_drag_active(void);
extern void (*overlay_drag_motion_cb)(double x, double y);   /* our own drag is over this surface */
extern void (*overlay_drag_drop_cb)(double x, double y);     /* ... and was dropped on it */
extern void (*overlay_drag_end_cb)(void);                    /* the drag is over: dropped elsewhere, or cancelled */
int overlay_mods(void);               /* 1 Ctrl, 2 Shift, 4 Alt held */
extern bool overlay_repeat_delete;   /* a held Delete key repeats (while a text is edited) */
/* an extra fd the loop also watches (the sidebar's tray commands), its callback, and showing / hiding / re-layering the surface */
extern int overlay_extra_fd;
extern void (*overlay_extra_cb)(void);
void overlay_set_hidden(bool hide);
extern bool overlay_start_hidden;      /* set before overlay_main_cfg: the surface starts closed (see overlay_set_hidden) */
void overlay_set_margin(int top, int right, int bottom, int left);
void overlay_set_anchor(uint32_t anchor);   /* zwlr_layer_surface anchor bits */
void overlay_prepare_exec(void);       /* drop the pid file before exec()ing ourselves again */
void overlay_set_layer(int layer);
/* a surface of the same size on the top layer, above the windows (the desktop's context menu): drawn by overlay_popup_draw,
 * its pointer and keyboard events go to the same callbacks as the main surface's */
extern void (*overlay_popup_draw)(cairo_t *cr, int w, int h);
void overlay_popup_open(void);
void overlay_popup_close(void);
void overlay_popup_redraw(void);
bool overlay_popup_shown(void);
/* ask for (or give up) the keyboard while the surface stays open, e.g. while a text field is edited */
void overlay_set_keyboard(bool wanted);
void overlay_set_input_rect(int x, int y, int w, int h);
void overlay_quit(void);

#endif
