/* What the Start menu's two styles share: startmenu.c (Vista's menu, the surface, input) and smclassic.c (the Classic Start menu). */
#ifndef WAYHORN_STARTMENU_H
#define WAYHORN_STARTMENU_H
#include <cairo.h>
#include <stdbool.h>
#include <xkbcommon/xkbcommon.h>
#include "ui.h"

/* the installed applications (desktop files), sorted by name */
struct entry {
	char *id, *name, *exec, *icon;
	bool terminal;
	int cat;                 /* the All Programs folder it sits in (F_*), -1: at the top level */
};
enum folder { F_ACC, F_DEV, F_GAMES, F_GFX, F_NET, F_MEDIA, F_OFFICE, F_SYS, F_COUNT };
extern const char *folder_name[F_COUNT];
extern struct entry *apps;
extern int n_apps;
void launch_entry(const struct entry *e);
void spawn_shell(const char *cmd);

/* recent files (Recent Items, the Classic menu's Documents) */
struct rfile { char path[1024]; char name[128]; char when[40]; };
extern struct rfile rfiles[15];
extern int n_rfiles;
void open_recent_file(int i);

/* the power actions (Vista's arrow menu, the Classic menu's Shut Down) */
struct pmenu_item { const char *label; const char *cmd; };
extern struct pmenu_item pmenu[];
extern const int n_pmenu;
extern char username[64];

/* elements under the pointer: every draw lists them, the pointer picks one */
enum hit_kind { HK_NONE, HK_APP, HK_ALL, HK_SEARCH, HK_LINK, HK_POWER, HK_LOCK, HK_MORE,
	HK_PMENU, HK_MENU, HK_RECENT, HK_SRCH, HK_CTX, HK_FOLDER, HK_SCROLL, HK_CLASSIC, HK_LHFOLD, HK_CMD, HK_USERPIC };
struct hit { enum hit_kind kind; int idx; struct rect r; int layer; };
enum { LAY_MENU, LAY_FLY, LAY_ALL, LAY_SUB, LAY_POWER, LAY_CTX };   /* the menu; over it: a place's cascade, Longhorn's All Programs and its folder, the power menu, a right-click menu */
void add_hit(enum hit_kind k, int idx, struct rect r);
extern struct hit hov;
extern bool pending_hide;

/* the Classic Start menu (smclassic.c) */
bool classic_enabled(void);                  /* ~/.config/wayhorn/startmenu "classic=1" (Taskbar and Start Menu Properties) */
void classic_open(void);                     /* the menu was just shown */
void classic_draw(cairo_t *cr, int surf_w, int surf_h);
void classic_hover(void);                    /* hov changed */
void classic_activate(int idx);              /* a click on an HK_CLASSIC element */
void classic_key(xkb_keysym_t sym);
bool classic_wheel(int dir);                  /* the wheel over the menu: a scrolling column moves; false when none */
#define CLASSIC_SURF_W 1280                  /* room for the menu and three cascades */
#endif
