#ifndef WAYHORN_TRAY_H
#define WAYHORN_TRAY_H

#include <cairo.h>
#include <glib.h>
#include <stdbool.h>

/* StatusNotifierItem host (and watcher, if nobody else is one) plus the
 * system indicators (volume via wpctl, network via NetworkManager). Needs a
 * running GLib main loop. */

struct tray_item {
	char *bus, *path;                     /* where the item lives on the session bus */
	char *id, *title, *icon_name, *attn_icon, *theme_path, *status, *menu;
	cairo_surface_t *pixmap;              /* IconPixmap, premultiplied ARGB32 */
	cairo_surface_t *rendered;            /* cached icon at rendered_size */
	int rendered_size;
	bool rendered_owned;
	bool ready;
	bool is_menu;                         /* ItemIsMenu: left click should open the menu */
	long active;                          /* when it appeared or was last clicked (monotonic seconds): "inactive" after a while */
	unsigned sub;                         /* signal subscription id */
};

struct tray_sys {
	bool vol_ok, muted;
	int volume;                           /* percent */
	bool net_ok, net_connected, net_wireless, net_connecting;
	bool bat_ok, bat_charging;            /* UPower display device, only when a battery exists */
	int bat_pct;
};

typedef void (*tray_changed_cb)(void *user);

void tray_init(tray_changed_cb cb, void *user);
#define TRAY_INACTIVE_S 120               /* an icon not clicked for this long goes under the arrow (Hide inactive icons) */
void tray_set_hide_inactive(bool on);

/* visible (ready, not Passive) items, in registration order */
int tray_n_visible(void);
struct tray_item *tray_visible(int i);
cairo_surface_t *tray_item_icon(struct tray_item *it, int size);
/* items hidden because they are Passive (shown from the "show hidden icons" arrow) */
int tray_n_hidden(void);
struct tray_item *tray_hidden(int i);
/* every ready item (for the "customize" menu) and whether the user pinned it to the bar (kept in ~/.config/wayhorn/tray-shown) */
int tray_n_all(void);
struct tray_item *tray_all(int i);
bool tray_pinned(struct tray_item *it);
void tray_toggle_pin(struct tray_item *it);
void tray_publish(void);                 /* the list for Customize Notification Icons (see tray.c) */
void tray_activate_by(const char *bus_name, const char *path, int x, int y);
void tray_item_activate(struct tray_item *it, int x, int y);
void tray_item_secondary(struct tray_item *it, int x, int y);
void tray_item_context(struct tray_item *it, int x, int y);

/* ---- com.canonical.dbusmenu ---- */
struct tmenu {
	int id;
	char *label, *icon;
	bool enabled, visible, separator;
	int toggle;                           /* 0 none, 1 checkmark, 2 radio */
	int state;                            /* toggle state: 1 = on */
	bool bold;                            /* the default item of a menu (Close, in the window menu) */
	char *shortcut;                       /* right-aligned hint ("Alt+F4") */
	int glyph;                            /* window-menu picture in the gutter: 1 restore, 2 minimize, 3 maximize, 4 close */
	bool heading;                         /* a group's name, not an item */
	int pin;                              /* a pin at the right end: 1 to pin the item, 2 to unpin it (menu_activate gets id | MENU_PIN) */
	GPtrArray *kids;                      /* struct tmenu *, NULL for leaves */
};

typedef void (*tray_menu_cb)(struct tray_item *it, struct tmenu *root, void *user);
/* Fetches the item's menu tree; cb gets root == NULL on failure. */
void tray_menu_fetch(struct tray_item *it, tray_menu_cb cb, void *user);
/* by bus + menu path, so a menu can outlive its item */
void tray_menu_click(const char *bus_name, const char *menu_path, int id);
void tmenu_free(struct tmenu *m);

const struct tray_sys *tray_sys_state(void);
void tray_volume_toggle_mute(void);
void tray_volume_step(int delta_percent);
void tray_volume_set(int percent);
const char *tray_volume_icon_name(void);
const char *tray_network_icon_name(void);

#endif
