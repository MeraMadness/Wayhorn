#!/bin/sh
# Build and install Wayhorn in one go, as yourself (not as root): sudo is asked only for the system part.
#     tools/install.sh [PREFIX]
# 1. compiles (ninja, as you), 2. installs system-wide (sudo tools/install-system.sh), 3. sets up your user parts: the
# screen sharing portal (tools/setup-portal.sh) and the Start menu entries (tools/wayhorn-desktop-entries.sh),
# 4. if a Wayhorn session is running, restarts its shell so the new taskbar and Start menu show at once (the
# compositor's own changes need a new log on).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/.." && pwd)
[ "$(id -u)" -ne 0 ] || { echo "run this as yourself, not as root: it asks for sudo when it needs it"; exit 1; }
. "$HERE/deps-env.sh"       # wlroots and scenefx from tools/build-deps-from-source.sh, if you built them
for t in meson ninja; do command -v $t >/dev/null 2>&1 || { echo "missing: $t. Run tools/wayhorn-doctor.sh --install first"; exit 1; }; done
[ -d "$ROOT/local-assets/wayhorn" ] || { echo "the artwork is missing: run tools/setup-assets.sh /path/to/vista.iso first"; exit 1; }
[ -f "$ROOT/build/build.ninja" ] || meson setup "$ROOT/build" "$ROOT" || { echo; echo "Something is missing (see above): tools/wayhorn-doctor.sh --install puts it there"; exit 1; }
echo "== build"; ninja -C "$ROOT/build"
SU=sudo; command -v sudo >/dev/null 2>&1 || { command -v doas >/dev/null 2>&1 && SU=doas; }      # Alpine has doas
echo "== system install ($SU)"; $SU sh "$HERE/install-system.sh" "$@"
echo "== your session"
# the running session reads the art through ~/.cache/wayhorn/assets-merged, built when it started: link in what this
# install added (a new program's folder), so it is found now and not only after the next log on
M="${XDG_CACHE_HOME:-$HOME/.cache}/wayhorn/assets-merged"
if [ -L "$M/.wh-base" ]; then
	B=$(readlink "$M/.wh-base"); n=0
	for f in "$B"/* "$B"/.[!.]*; do [ -e "$f" ] || continue; t="$M/$(basename "$f")"; [ -e "$t" ] || [ -L "$t" ] || { ln -s "$f" "$t" && n=$((n+1)); }; done
	[ $n -gt 0 ] && echo "   new art linked into the running session: $n"
fi
sh "$HERE/setup-portal.sh" >/dev/null && echo "   screen sharing portal: set"
sh "$HERE/wayhorn-desktop-entries.sh" >/dev/null 2>&1 && echo "   Start menu entries: updated" || true
if [ "${XDG_CURRENT_DESKTOP:-}" = Wayhorn ] && [ -x "$HERE/restart-shell.sh" ]; then
	sh "$HERE/restart-shell.sh" >/dev/null 2>&1 && echo "   shell restarted (log on again for the compositor's changes)"
fi
echo "done"
