#!/bin/sh
# Screen sharing for OBS & co. in the Vista session:
#   1. Install xdg-desktop-portal-wlr (the ScreenCast backend for wlroots compositors):
#        Gentoo: sudo emerge -av gui-libs/xdg-desktop-portal-wlr
#        Arch:   sudo pacman -S xdg-desktop-portal-wlr
#        Fedora: sudo dnf install xdg-desktop-portal-wlr
#        Void:   sudo xbps-install -S xdg-desktop-portal-wlr
#   2. tools/setup-portal.sh   (this: user config, no root)
set -e
cd "$(dirname "$0")/portal" || exit 1
mkdir -p ~/.config/xdg-desktop-portal ~/.config/xdg-desktop-portal-wlr
cp wayhorn-portals.conf ~/.config/xdg-desktop-portal/wayhorn-portals.conf
cp xdpw-config ~/.config/xdg-desktop-portal-wlr/config
echo "installed; the compositor gives the portals the Wayland display at login (or run: tools/portal-env.sh)"
