#!/bin/sh
# Build wlroots 0.20 and scenefx 0.5 from source, for a distribution that does not package them (Debian, Ubuntu, Raspberry Pi OS...), and
# whatever they need that is too old here: wayland, wayland-protocols, libdrm, libxkbcommon, pixman, libdisplay-info. What your system
# already has in a good version is used as it is. Nothing is installed system-wide: it all goes into a folder of your home, where the other
# scripts (wayhorn-doctor.sh, install.sh) find it by themselves; install.sh copies the libraries next to the installed Wayhorn.
#
#   tools/build-deps-from-source.sh [PREFIX]          default PREFIX=$HOME/.local/wayhorn-deps
#   tools/build-deps-from-source.sh --check           only say what would be built
#
# needs a C compiler, git, meson, ninja and some -dev packages: tools/wayhorn-doctor.sh --install puts them there first.
set -eu
CHECK=0; [ "${1:-}" = --check ] && { CHECK=1; shift; }
[ "$(id -u)" -ne 0 ] || [ -n "${WAYHORN_ALLOW_ROOT:-}" ] || { echo "run this as yourself, not as root: it installs into your home" >&2; exit 1; }
PREFIX=${1:-${WAYHORN_DEPS:-$HOME/.local/wayhorn-deps}}
case $PREFIX in /*) ;; *) PREFIX=$PWD/$PREFIX ;; esac   # meson needs an absolute prefix, and the build cds into each source tree
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${XDG_CACHE_HOME:-$HOME/.cache}/wayhorn-deps-src    # not /tmp: on a Raspberry Pi that is a small RAM disk
for t in git meson ninja pkg-config cc; do command -v "$t" >/dev/null 2>&1 || { echo "missing tool: $t (tools/wayhorn-doctor.sh --install)" >&2; exit 1; }; done
MV=$(meson --version); [ "$(printf '1.3\n%s\n' "$MV" | sort -V | head -1)" = 1.3 ] || {
	echo "meson $MV is too old: wlroots needs 1.3 or newer. A newer one for you only: pipx install meson" >&2; exit 1; }
WAYHORN_DEPS=$PREFIX; mkdir -p "$PREFIX/lib/pkgconfig" "$WORK"; . "$HERE/deps-env.sh"
# the libraries find each other in this folder, wherever it is copied to; and the C files compile with few warnings turned into errors
export LDFLAGS="${LDFLAGS:-} -Wl,-rpath,\$ORIGIN"
# one compiler for each 700 MB of memory: a Raspberry Pi with 2 GB runs out of it otherwise
J=$(nproc 2>/dev/null || echo 2); M=$(awk '/MemAvailable/{print int($2/700000)}' /proc/meminfo 2>/dev/null || echo 2)
[ "${M:-2}" -lt "$J" ] && J=$M; [ "$J" -ge 1 ] || J=1

n_built=0
build() { # name, pkg-config name, version needed, url, tag, meson options...
	name=$1; pc=$2; min=$3; url=$4; tag=$5; shift 5
	if pkg-config --exists "$pc >= $min" 2>/dev/null; then echo "  ok      $name $(pkg-config --modversion "$pc")"; return 0; fi
	have=$(pkg-config --modversion "$pc" 2>/dev/null || echo none)
	if [ "$CHECK" = 1 ]; then echo "  build   $name $tag (here: $have, needed: $min)"; return 0; fi
	echo "  build   $name $tag (here: $have, needed: $min) ..."
	src=$WORK/$name-$tag; log=$WORK/$name.log
	if [ ! -d "$src" ]; then rm -rf "$src.part"; git -c advice.detachedHead=false clone --quiet --depth 1 --branch "$tag" "$url" "$src.part" > "$log" 2>&1 || fail "$name" "$log"; mv "$src.part" "$src"; fi
	rm -rf "$src/build"
	{ meson setup "$src/build" "$src" --prefix="$PREFIX" --libdir=lib --buildtype=release -Dwerror=false "$@" &&
	  ninja -C "$src/build" -j "$J" && meson install -C "$src/build" --no-rebuild; } > "$log" 2>&1 || fail "$name" "$log"
	pkg-config --exists "$pc >= $min" || { echo "$name was built but pkg-config does not see $pc >= $min" >&2; exit 1; }
	n_built=$((n_built+1))
}
fail() {
	echo; echo "$1 did not build. The end of $2:" >&2; echo >&2; tail -25 "$2" >&2; echo >&2
	d=$(grep -hoE '(Dependency|Program|Library|library) "?'"'"'?[A-Za-z0-9_.+-]+"?'"'"'? (not found|found: NO)' "$2" | grep -v 'found: YES' | tail -1)
	[ -z "$d" ] || echo "It looks for something that is not installed ($d): tools/wayhorn-doctor.sh --install" >&2
	exit 1
}
FD=https://gitlab.freedesktop.org
echo "Libraries for Wayhorn, in $PREFIX:"
build wayland           wayland-server    1.24.0  $FD/wayland/wayland.git            1.24.0           -Dtests=false -Ddocumentation=false -Ddtd_validation=false
build wayland-protocols wayland-protocols 1.47    $FD/wayland/wayland-protocols.git  1.47             -Dtests=false
build libdrm            libdrm            2.4.129 $FD/mesa/libdrm.git                libdrm-2.4.134   -Dauto_features=disabled -Dtests=false -Dudev=true
build libxkbcommon      xkbcommon         1.8.0   https://github.com/xkbcommon/libxkbcommon.git xkbcommon-1.13.3 -Denable-tools=false -Denable-x11=false -Denable-docs=false -Denable-xkbregistry=false
build pixman            pixman-1          0.46.0  $FD/pixman/pixman.git              pixman-0.46.4    -Dtests=disabled -Ddemos=disabled -Dgtk=disabled
build libdisplay-info   libdisplay-info   0.2.0   $FD/emersion/libdisplay-info.git   0.2.0
build wlroots           wlroots-0.20      0.20.0  $FD/wlroots/wlroots.git            0.20.3           -Dexamples=false -Dbackends=drm,libinput,x11 -Drenderers=gles2 -Dxwayland=enabled -Dsession=enabled
build scenefx           scenefx-0.5       0.5.0   https://github.com/wlrfx/scenefx.git 0.5            -Dexamples=false
[ "$CHECK" = 1 ] && exit 0
if [ "$n_built" = 0 ]; then echo "Nothing to build: everything is here already. Next: tools/install.sh"
else echo; echo "Done: $n_built built. Next: tools/install.sh (it finds them by itself)."; echo "The sources can go: rm -rf $WORK"; fi
