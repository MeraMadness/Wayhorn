#!/bin/sh
# Build wlroots 0.20 and scenefx 0.5 from source, for a distribution that does not package them (yet). Nothing is installed system-wide:
# everything goes to a prefix in your home, and the script prints the two lines that make meson find it.
#
#   tools/build-deps-from-source.sh [PREFIX]          default PREFIX=$HOME/.local/wayhorn-deps
#
# needs: git, meson, ninja, a C compiler, and the libraries wlroots itself needs (wayland, wayland-protocols, libxkbcommon, libinput, pixman,
# libdrm, mesa/EGL/GLES, libseat, libudev, xcb-* for Xwayland support): tools/wayhorn-doctor.sh lists what is missing.
set -eu
PREFIX=${1:-$HOME/.local/wayhorn-deps}
case $PREFIX in /*) ;; *) PREFIX=$PWD/$PREFIX ;; esac   # meson needs an absolute prefix, and the build cds into each source tree
WORK=${TMPDIR:-/tmp}/wayhorn-deps-src
mkdir -p "$PREFIX" "$WORK"
for t in git meson ninja cc; do command -v "$t" >/dev/null 2>&1 || { echo "missing tool: $t" >&2; exit 1; }; done
export PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig:$PREFIX/lib64/pkgconfig:$PREFIX/share/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"

build() { # name url tag-prefix meson-args...
	name=$1; url=$2; want=$3; shift 3
	echo "== $name"
	[ -d "$WORK/$name" ] || git clone --quiet "$url" "$WORK/$name"
	cd "$WORK/$name"; git fetch --quiet --tags
	tag=$(git tag --list "$want*" | sort -V | tail -1)
	if [ -n "$tag" ]; then git checkout --quiet "$tag"; echo "   version $tag"; else echo "   no tag $want*: building the default branch (the API may differ)"; fi
	rm -rf build; meson setup build --prefix="$PREFIX" --buildtype=release "$@" >/dev/null
	ninja -C build >/dev/null && ninja -C build install >/dev/null
	cd - >/dev/null
}

build wlroots https://gitlab.freedesktop.org/wlroots/wlroots.git 0.20 -Dexamples=false
build scenefx https://github.com/wlrfx/scenefx.git 0.5 -Dexamples=false

cat <<MSG

Done. Tell meson (and the loader) where they are:

    export PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig:$PREFIX/lib64/pkgconfig:\$PKG_CONFIG_PATH"
    export LD_LIBRARY_PATH="$PREFIX/lib:$PREFIX/lib64:\${LD_LIBRARY_PATH:-}"
    meson setup build && ninja -C build

Put the two export lines in your shell profile, or in the session script (tools/wayhorn-session.sh), to run the build later.
MSG
