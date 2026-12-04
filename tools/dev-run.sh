#!/bin/sh
# Run the compositor nested in your current Wayland session, with the full shell.
# Keys while nested (Alt): Alt+Return terminal, Alt+Tab Flip 3D, Alt+D show desktop, Alt+Esc quit.
cd "$(dirname "$0")/.." || exit 1

if [ ! -x ./build/vista-compositor ]; then
	echo "Build first: meson setup build && ninja -C build" >&2
	exit 1
fi

TERM_CMD="${TERMINAL:-}"
if [ -z "$TERM_CMD" ]; then
	for t in foot alacritty kitty xterm; do
		if command -v "$t" >/dev/null 2>&1; then
			TERM_CMD="$t"
			break
		fi
	done
fi

STARTUP="./build/vista-wallpaper & ./build/vista-taskbar & ./build/vista-sidebar"
[ -n "$TERM_CMD" ] && STARTUP="$STARTUP & $TERM_CMD"

exec ./build/vista-compositor -s "$STARTUP"
