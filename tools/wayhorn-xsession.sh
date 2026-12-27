#!/bin/sh
# wayhorn-xsession COMMAND [ARGS] : starts an X11 session (dwm, i3, Xfce...) for the logon screen. greetd has no X server of its own, as SDDM
# or LightDM do, so this starts one with startx, on the terminal the logon was on, and runs COMMAND in it.
[ $# -gt 0 ] || { echo "usage: $0 command [arguments]" >&2; exit 1; }
if [ "$1" != --client ]; then
	case $0 in /*) me=$0 ;; *) me=$(command -v "$0") ;; esac
	log=$HOME/.xsession-errors; [ -f "$log" ] && mv -f "$log" "$log.old"; : > "$log" && chmod 600 "$log" && exec > "$log" 2>&1
	command -v startx >/dev/null 2>&1 || { echo "startx is not installed (the package is called xinit)"; exit 1; }
	cd "$HOME" || true
	vt=${XDG_VTNR:-}; [ -n "$vt" ] || vt=$(tty 2>/dev/null | sed -n 's#^/dev/tty\([0-9][0-9]*\)$#\1#p')
	exec startx "$me" --client "$@" -- ${vt:+"vt$vt"} -keeptty
fi
shift
export XDG_SESSION_TYPE=x11
for f in /etc/xprofile /usr/local/etc/xprofile "$HOME/.xprofile"; do [ -f "$f" ] && . "$f"; done
for f in /etc/X11/Xresources /etc/X11/xinit/.Xresources "$HOME/.Xresources"; do [ -f "$f" ] && command -v xrdb >/dev/null 2>&1 && xrdb -merge "$f"; done
command=      # Gentoo's and Arch's scripts look at it: empty, they set the environment up themselves
for f in /etc/X11/xinit/xinitrc.d/*; do [ -f "$f" ] && [ -x "$f" ] && . "$f"; done
if [ -z "$DBUS_SESSION_BUS_ADDRESS" ] && command -v dbus-run-session >/dev/null 2>&1; then exec dbus-run-session -- "$@"; fi
exec "$@"
