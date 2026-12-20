#ifndef WAYHORN_TBCONF_H
#define WAYHORN_TBCONF_H

#include <stdbool.h>

/* The taskbar settings, in ~/.config/wayhorn/taskbar (other lines, like secondary=local, are left alone):
 * the Taskbar and Start Menu Properties dialog writes them, the taskbar reloads when the file changes. */
struct tbconf {
	bool lock;        /* Lock the taskbar */
	bool autohide;    /* Auto-hide the taskbar */
	bool ontop;       /* Keep the taskbar on top of other windows */
	bool group;       /* Group similar taskbar buttons */
	bool ql;          /* Show Quick Launch */
	bool thumbs;      /* Show window previews (thumbnails) */
	bool lang;        /* Language bar */
	bool wmp;         /* the Windows Media Player toolbar */
	bool hideinactive;  /* Notification Area: Hide inactive icons */
};

void tbconf_path(char *out, int n);
void tbconf_load(struct tbconf *c);   /* Vista's defaults, then the file */
void tbconf_save(const struct tbconf *c);

#endif
