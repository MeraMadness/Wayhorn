#!/bin/sh
# Start Vista as a real session (from a TTY or a display manager's session entry).
# The compositor autostarts the wallpaper, taskbar and sidebar. The Windows key is the
# shortcut modifier here: Win opens Start, Win+Tab Flip 3D, Win+D show desktop,
# Win+E home folder, Win+Return terminal.
cd "$(dirname "$0")/.." || exit 1
export XDG_CURRENT_DESKTOP=Vista
export XDG_SESSION_TYPE=wayland

# Vista's cursors, if the vista-aero-drop theme is installed (see README, "Icon theme")
if [ -z "$XCURSOR_THEME" ]; then
	for d in "$HOME/.local/share/icons" "$HOME/.icons" /usr/share/icons; do
		if [ -d "$d/vista-aero-drop" ]; then
			export XCURSOR_THEME=vista-aero-drop
			break
		fi
	done
fi
[ -z "$XCURSOR_SIZE" ] && export XCURSOR_SIZE=24

if [ -z "$DBUS_SESSION_BUS_ADDRESS" ] && command -v dbus-run-session >/dev/null 2>&1; then
	exec dbus-run-session -- ./build/vista-compositor
fi
exec ./build/vista-compositor
