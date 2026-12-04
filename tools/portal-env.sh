#!/bin/sh
# Tell D-Bus-activated services (the portals) which display and desktop this session is, then restart them so
# they pick it up. The compositor does this by itself at login; run this to fix an already running session.
dbus-update-activation-environment WAYLAND_DISPLAY XDG_CURRENT_DESKTOP XDG_SESSION_TYPE
pkill -x xdg-desktop-por 2>/dev/null   # the kernel's 15-character name of xdg-desktop-portal, -gtk and -wlr
exit 0
