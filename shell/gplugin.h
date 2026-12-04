/* Add-on gadgets for the sidebar. A gadget is a folder holding a gadget.ini:
 *
 *   [gadget]
 *   name=Drive Meter            id=drivemeter (a-z 0-9 - _)
 *   version=1.0.0.0             description=See how full your disks are.
 *   author=Somebody             copyright=(c) 2026 Somebody          url=www.example.org
 *   icon=icon.png               (gallery icon, 64x64 or larger, relative to the folder)
 *   height=96                   (pixels; the width is always 130)
 *   refresh=5                   (seconds between two runs of the command)
 *   panel=dark | glass | none   (the backdrop the sidebar draws behind the gadget)
 *   command=./gadget.sh         (run in the folder; prints the gadget's picture, see gplugin.c)
 *
 * They are looked up in $VISTA_GADGETS, ~/.local/share/vista-shell/gadgets and /usr/share/vista-shell/gadgets. */
#ifndef GPLUGIN_H
#define GPLUGIN_H
#include <stdbool.h>

#define GPLUG_MAX 16

struct gplug {
	char id[48], name[64], version[24], desc[256], author[80], copyright[80], url[96];
	char dir[512], icon[600], cmd[512];
	int height, refresh;
	int panel;                         /* 0 dark (default), 1 glass, 2 none */
};

int gplug_scan(struct gplug *out, int max);             /* the installed gadgets, sorted by name; returns how many */
void gplug_user_dir(char *out, int n);                  /* where a user drops gadget folders (created on demand) */

/* running a gadget: the sidebar keeps one of these per gadget on screen */
struct gplug_run {
	char *out;                         /* the last output of the command (NUL-terminated), NULL before the first run */
	bool started, busy;
	long stamp;                        /* changes whenever `out` does */
};
void gplug_poll(const struct gplug *g, struct gplug_run *r);   /* starts a refresh in the background when it is due */
#endif
