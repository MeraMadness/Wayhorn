#ifndef WAYHORN_LOGONLH_H
#define WAYHORN_LOGONLH_H
#include <cairo.h>
#include <stdbool.h>
#include <stddef.h>

/* The logon and lock screens of the Longhorn builds, for their themes. Every number comes from the builds' own layout files (the UIFILE
 * resources of logonui.exe / authui.dll); the pictures are put in the style's assets/logonui/ by tools/setup-longhorn.sh. */
enum lh_kind { LH_NONE, LH_PANEL, LH_XP, LH_FLAG };                 /* 4029, 4053, 4074: a window; 5048: XP's; Beta 1 and 5259: over the big flag */
enum lh_hit { LHH_NONE, LHH_TILE, LHH_GO, LHH_SWITCH, LHH_OK, LHH_POWER, LHH_ARROW, LHH_RESTART, LHH_SHUTDOWN };
struct lh_hot { enum lh_hit k; int idx; };
struct lh_state {
	int n;                                       /* the users */
	const char *(*name)(int i); cairo_surface_t *(*pic)(int i);
	int sel, cursor;                             /* the one with the password box (-1 none), the one the arrows are on */
	size_t chars;                                /* of the password */
	const char *note;                            /* "Locked" */
	const char *status, *message;                /* "Welcome": nothing else is shown; an error, with OK */
	bool sw, power, menu, down;                  /* Switch User, the power button, its menu open, the button held */
	struct lh_hot hot, focus;
};
/* the folder with the pictures: NULL looks at the user's theme (lock screen); false when there is no such look */
bool lh_load(const char *dir);
bool lh_load_newest(void);                       /* the greeter: the theme of whoever logged on last (/var/lib/wayhorn/faces/USER.logon) */
enum lh_kind lh_look(void);
bool lh_photo(void);                         /* a picture behind everything (a fan-made one): words on it need a dark ground */
void lh_draw(cairo_t *cr, int w, int h, const struct lh_state *s);
struct lh_hot lh_at(int w, int h, double px, double py);   /* over what was drawn last on a screen of that size */
#endif
