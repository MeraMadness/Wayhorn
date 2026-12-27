#!/bin/sh
# wayhorn-explorer-root WAYLAND-SOCKET APPEARANCE ASSETS FOLDER : Explorer's "Open this folder as root". Explorer starts it with
# pkexec, which has asked for the password. pkexec clears the environment, so this puts back the little a window needs: the
# session's display, its artwork and its colours. Everything else is root's own: home, settings and Recycle Bin are in /root, so
# nothing in your home ends up owned by root.
set -eu
[ "$(id -u)" -eq 0 ] && [ $# -eq 4 ] || { echo "Explorer starts this; by hand: right-click a folder, Open this folder as root" >&2; exit 1; }
[ -S "$1" ] && [ -d "$4" ] || { echo "no such display or folder" >&2; exit 1; }
here=$(dirname "$(readlink -f "$0")"); PATH=$here:$PATH
HOME=$(getent passwd 0 2>/dev/null | cut -d: -f6); HOME=${HOME:-/root}
XDG_RUNTIME_DIR=$(mktemp -d "${TMPDIR:-/tmp}/wayhorn-root.XXXXXX")          # (only root can enter; gone when the window closes)
trap 'rm -rf "$XDG_RUNTIME_DIR"' EXIT; trap 'exit 1' HUP INT TERM
export PATH HOME XDG_RUNTIME_DIR WAYLAND_DISPLAY="$1" WAYHORN_ROOT=1 GIO_USE_VFS=local GSETTINGS_BACKEND=memory
[ ! -d "$3" ] || export WAYHORN_ASSETS="$3"
unset XDG_CONFIG_HOME XDG_DATA_HOME XDG_CACHE_HOME DISPLAY
umask 022; mkdir -p "$HOME/.config/wayhorn"
[ ! -f "$2" ] || head -c 65536 "$2" > "$HOME/.config/wayhorn/appearance"      # the same theme as the session
wayhorn-explorer "$4"
