#!/bin/sh
# wayhorn-cmd when Wayhorn was built without VTE (meson installs this in its place): the same arguments, handed to the
# user's own terminal.   wayhorn-cmd [--cwd DIR] [--run "LINE" | command args...]
# Which terminal: $WAYHORN_TERMINAL, then xdg-terminal-exec, $TERMINAL, then the usual ones in turn.
dir=
if [ "$1" = "--cwd" ] && [ $# -ge 2 ]; then dir=$2; shift 2; fi
[ -n "$dir" ] && cd "$dir" 2>/dev/null
if [ "$1" = "--run" ] && [ $# -ge 2 ]; then   # a whole shell line; the window waits when it ends at once
	set -- sh -c 's=$(date +%s); eval "$1"; [ $(($(date +%s) - s)) -lt 3 ] && { echo; echo "Press Enter to close"; read x; }' sh "$2"
fi
[ $# -eq 0 ] && set -- "${SHELL:-/bin/sh}"

run() {   # run TERMINAL: the terminal's own way of being given a command
	t=$1; shift
	case "$(basename "$t")" in
		xdg-terminal-exec|kitty|foot) exec "$t" "$@" ;;
		wezterm) exec "$t" start -- "$@" ;;
		gnome-terminal|kgx|ptyxis) exec "$t" -- "$@" ;;
		*) exec "$t" -e "$@" ;;   # alacritty, konsole, xfce4-terminal, xterm, urxvt...
	esac
}
for t in "$WAYHORN_TERMINAL" xdg-terminal-exec "$TERMINAL" kitty foot alacritty wezterm konsole gnome-terminal ptyxis kgx xfce4-terminal xterm; do
	[ -n "$t" ] || continue
	p=$(command -v "$t" 2>/dev/null) || continue
	run "$p" "$@"
done
echo "wayhorn-cmd: no terminal found (set WAYHORN_TERMINAL)" >&2
exit 127
