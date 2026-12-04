#!/bin/sh
# Session for development: runs the compositor and the shell straight from the project's build/ folder, with the
# assets from local-assets/, so `tools/restart-shell.sh` picks up every rebuild without installing anything.
# Install the entry once (needs root):
#   sudo install -m755 tools/vista-dev-session.sh /usr/local/bin/vista-dev-session
#   sudo install -m644 tools/vista-dev.desktop /usr/share/wayland-sessions/vista-dev.desktop
PROJECT="${VISTA_PROJECT:-$HOME/Projects/vista_Shell}"
export XDG_CURRENT_DESKTOP=Vista
export XDG_SESSION_TYPE=wayland
export VISTA_ASSETS="$PROJECT/local-assets/vista"
if [ -z "$XCURSOR_THEME" ]; then
	for d in "$HOME/.local/share/icons" "$HOME/.icons" /usr/share/icons; do
		[ -d "$d/vista-aero-drop" ] && export XCURSOR_THEME=vista-aero-drop && break
	done
fi
STATE="${XDG_STATE_HOME:-$HOME/.local/state}/vista-shell"
mkdir -p "$STATE" && cd "$PROJECT" && ulimit -c unlimited
[ -f "$STATE/compositor.log" ] && mv -f "$STATE/compositor.log" "$STATE/compositor.log.old"
# the session has no D-Bus session bus of its own here (no systemd/logind): give it one, or the tray and
# anything using D-Bus fails with "Unable to autolaunch a dbus-daemon without a $DISPLAY"
if [ -z "$DBUS_SESSION_BUS_ADDRESS" ] && command -v dbus-run-session >/dev/null 2>&1; then
	exec dbus-run-session -- "$PROJECT/build/vista-compositor" >"$STATE/compositor.log" 2>&1
fi
exec "$PROJECT/build/vista-compositor" >"$STATE/compositor.log" 2>&1
