#!/bin/sh
# Photograph every Wayhorn window, one at a time, in a headless session of its own: the reference to compare against before and
# after a change (refactors above all). Then: tools/ui-snapshots-compare.py <before> <after>
#   usage: tools/ui-snapshots.sh <out-dir> [name-filter]        e.g.  tools/ui-snapshots.sh local-assets/.work/ui-ref
# The pictures hold Microsoft artwork (frames, icons): keep them out of the repository (local-assets/.work is ignored).
# The session gets a fresh home with fixed file dates, so what a window shows does not depend on your files or the clock;
# things that move by themselves (Task Manager's graphs, the clock) still differ from run to run.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:?usage: tools/ui-snapshots.sh <out-dir> [name-filter]}
FILTER=${2:-}
case $OUT in /*) ;; *) OUT=$PWD/$OUT ;; esac
mkdir -p "$OUT"
for t in grim python3; do command -v $t >/dev/null || { echo "ui-snapshots: needs $t" >&2; exit 1; }; done
[ -x "$ROOT/build/wayhorn-compositor" ] || { echo "ui-snapshots: build first (ninja -C build)" >&2; exit 1; }

T=$(mktemp -d "${TMPDIR:-/tmp}/wayhorn-snap.XXXXXX")
RT=$T/run; H=$T/home
mkdir -p "$RT" "$H/.config/wayhorn" "$H/Documents" "$H/Music" "$H/Pictures" "$H/Videos" "$H/Downloads" "$H/Desktop"
chmod 700 "$RT"
printf 'lock=0\nscreen_off=0\nsleep=0\nwake_lock=0\n' > "$H/.config/wayhorn/power"
printf 'Hello\n' > "$H/Documents/Notes.txt"
printf 'x' > "$H/Pictures/Photo.jpg"
find "$H" -mindepth 1 -not -path "$H/.config*" -exec touch -h -d '2026-01-01 12:00' {} +

COMP_PID=
cleanup() {
	[ -n "$COMP_PID" ] && kill "$COMP_PID" 2>/dev/null
	sleep 1
	for p in $(pgrep -u "$(id -u)" 2>/dev/null); do   # anything still living in this session
		{ tr '\0' '\n' < "/proc/$p/environ" | grep -qx "XDG_RUNTIME_DIR=$RT" && kill "$p"; } 2>/dev/null
	done
	rm -rf "$T"
}
trap cleanup EXIT INT TERM

cd "$ROOT"
env -u DBUS_SESSION_BUS_ADDRESS -u WAYLAND_DISPLAY -u DISPLAY XDG_RUNTIME_DIR="$RT" WAYHORN_ASSETS="$ROOT/local-assets/wayhorn" \
	WAYHORN_NO_WELCOME=1 WAYHORN_NO_SUPERVISE=1 WAYHORN_NO_AUDIO=1 WAYHORN_NO_SOUND=1 WAYHORN_NO_PORTAL_ENV=1 WAYHORN_FAKE_INPUT=1 \
	WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WAYHORN_HEADLESS_SIZE=1499x1216 HOME="$H" XDG_CONFIG_HOME="$H/.config" \
	XDG_DATA_HOME="$H/.local/share" XDG_CACHE_HOME="$H/.cache" PATH="$ROOT/build:$ROOT/tools:$PATH" \
	"$ROOT/build/wayhorn-compositor" > "$T/compositor.log" 2>&1 &
COMP_PID=$!
export XDG_RUNTIME_DIR="$RT" WAYLAND_DISPLAY=wayland-0
for i in $(seq 1 40); do [ -S "$RT/wayland-0" ] && break; sleep 0.25; done
sleep 4                                                   # the shell (taskbar, wallpaper, sidebar) settles
WL="$RT/wayhorn-windows.txt"
windows() { python3 "$ROOT/tools/dev-ipc.py" windows >/dev/null 2>&1; sleep 0.2; cat "$WL" 2>/dev/null || true; }

grim "$OUT/desktop.png"
n=0; fail=0
# name | command (run in the session's home)
while IFS='|' read -r name cmd; do
	case $name in ''|'#'*) continue ;; esac
	[ -n "$FILTER" ] && case $name in *"$FILTER"*) ;; *) continue ;; esac
	(cd "$H" && env -u DBUS_SESSION_BUS_ADDRESS HOME="$H" XDG_CONFIG_HOME="$H/.config" XDG_DATA_HOME="$H/.local/share" \
		XDG_CACHE_HOME="$H/.cache" WAYHORN_ASSETS="$ROOT/local-assets/wayhorn" PATH="$ROOT/build:$ROOT/tools:$PATH" \
		setsid sh -c "exec $cmd" >/dev/null 2>&1) &
	pid=$!
	geo=
	for i in $(seq 1 40); do                                # wait for its window (up to 10 s)
		geo=$(windows | head -1)
		[ -n "$geo" ] && break
		sleep 0.25
	done
	if [ -n "$geo" ]; then
		sleep 1.5                                       # first frames, icons, thumbnails
		set -- $(windows | head -1)
		x=$2; y=$3; w=$4; h=$5
		grim -g "$x,$y $((w + 16))x$((h + 35))" "$OUT/$name.png" && n=$((n + 1))
		echo "  $name"
	else
		echo "  $name: no window" >&2; fail=$((fail + 1))
	fi
	kill -TERM -- "-$pid" 2>/dev/null || kill "$pid" 2>/dev/null || true   # setsid made it the leader of a group of its own
	for i in $(seq 1 20); do [ -z "$(windows)" ] && break; sleep 0.25; done
done <<'LIST'
explorer-home|wayhorn-explorer .
explorer-documents|wayhorn-explorer Documents
controlpanel|wayhorn-explorer --controlpanel
cpl-system|wayhorn-explorer --system
cpl-programs|wayhorn-explorer --programs
cpl-defaultprograms|wayhorn-explorer --defaultprograms
cpl-devices|wayhorn-explorer --devices
cpl-power|wayhorn-explorer --power
cpl-users|wayhorn-explorer --users
cpl-problems|wayhorn-explorer --problems
cpl-folderopts|wayhorn-explorer --folderopts
cpl-datetime|wayhorn-explorer --datetime
cpl-keyboard|wayhorn-explorer --keyboard
cpl-regional|wayhorn-explorer --regional
cpl-printers|wayhorn-explorer --printers
welcome|wayhorn-explorer --welcome
games|wayhorn-explorer --games
personalize|wayhorn-personalize
pers-color|wayhorn-personalize --page color
pers-glass|wayhorn-personalize --page glass
pers-appearance|wayhorn-personalize --page appearance
pers-effects|wayhorn-personalize --page effects
pers-wallpaper|wayhorn-personalize --page wallpaper
pers-screensaver|wayhorn-personalize --page screensaver
pers-sound|wayhorn-personalize --page sound
pers-mouse|wayhorn-personalize --page mouse
pers-theme|wayhorn-personalize --page theme
pers-style|wayhorn-personalize --page style
pers-display|wayhorn-personalize --page display
pers-icons|wayhorn-personalize --page icons
pers-dpi|wayhorn-personalize --page dpi
pers-ease|wayhorn-personalize --page ease
wmp|wayhorn-wmp
photos|wayhorn-photos
mail|wayhorn-mail
dvdmaker|wayhorn-dvdmaker
help|wayhorn-help
taskmgr|wayhorn-taskmgr
taskprops|wayhorn-taskprops
sbprops|wayhorn-sbprops
snip|wayhorn-snip
cmd|wayhorn-cmd
LIST
echo "ui-snapshots: $n windows photographed into $OUT${fail:+ ($fail without a window)}"
