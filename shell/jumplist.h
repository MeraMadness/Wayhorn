#ifndef WAYHORN_JUMPLIST_H
#define WAYHORN_JUMPLIST_H

#include <glib.h>
#include <stdbool.h>

/* What a program's taskbar button lists on a right click: pinned files, recent files, the program's own actions. */
enum { JL_PINNED, JL_RECENT, JL_PLACE, JL_ACTION };
struct jl_item { int kind; char *label, *uri, *action, *icon; };

/* the .desktop id (without ".desktop") of the program a window belongs to, or NULL; the string is kept by the module */
const char *jl_id(const char *app_id);
char *jl_name(const char *id);                     /* its name; free it */
char *jl_icon(const char *id);
GPtrArray *jl_items(const char *id);               /* struct jl_item *, in the order shown */
void jl_launch(const char *id);                    /* a new instance */
void jl_run(const char *id, const struct jl_item *it);
void jl_pin(const char *id, const char *uri, bool on);

#endif
