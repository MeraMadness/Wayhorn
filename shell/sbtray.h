#ifndef WAYHORN_SBTRAY_H
#define WAYHORN_SBTRAY_H
#include <stdbool.h>
/* starts the tray icon thread; commands arrive as bytes on write_fd's pipe ('f' front, 'g' gallery, 't' toggle) */
void sbtray_start(int write_fd, const char *icon_png);
void sbtray_set_open(bool open);   /* the menu says "Close Sidebar" or "Open Sidebar" */
#endif
