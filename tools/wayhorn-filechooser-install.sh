#!/bin/sh
# Make the Vista Open/Save dialog (wayhorn-explorer in chooser mode) the file chooser, and wayhorn-explorer the folder handler, in the Vista session ONLY:
# every file here is keyed to XDG_CURRENT_DESKTOP=Wayhorn, so Hyprland and other sessions are untouched.
# User files only, no root. Undo with: tools/wayhorn-filechooser-install.sh --remove
B="$(cd "$(dirname "$0")/.." && pwd)/build"
P="$(cd "$(dirname "$0")" && pwd)/portal"
D="${XDG_DATA_HOME:-$HOME/.local/share}"
C="${XDG_CONFIG_HOME:-$HOME/.config}"
if [ "$1" = "--remove" ]; then
	rm -f "$C/wayhorn-mimeapps.list" "$D/xdg-desktop-portal/portals/wayhorn.portal" "$D/dbus-1/services/org.freedesktop.impl.portal.desktop.wayhorn.service"
	sed -i '/^org.freedesktop.impl.portal.FileChooser=\(vista\|wayhorn\)$/d' "$C/xdg-desktop-portal/wayhorn-portals.conf" 2>/dev/null
	echo "removed; log out and in (or restart xdg-desktop-portal)"; exit 0
fi
mkdir -p "$D/xdg-desktop-portal/portals" "$D/dbus-1/services" "$C/xdg-desktop-portal"
cp "$P/wayhorn.portal" "$D/xdg-desktop-portal/portals/wayhorn.portal"
cat > "$D/dbus-1/services/org.freedesktop.impl.portal.desktop.wayhorn.service" <<EOS
[D-BUS Service]
Name=org.freedesktop.impl.portal.desktop.wayhorn
Exec=/usr/bin/env "WAYHORN_EXPLORER_BIN=$B/wayhorn-explorer" "$B/wayhorn-portal"
EOS
# only the Vista session reads this file (named after XDG_CURRENT_DESKTOP=Wayhorn), so Hyprland keeps its own file manager
MA="$C/wayhorn-mimeapps.list"
grep -q '^inode/directory=' "$MA" 2>/dev/null || printf '[Default Applications]\ninode/directory=wayhorn-explorer.desktop\n' >> "$MA"
CF="$C/xdg-desktop-portal/wayhorn-portals.conf"
[ -f "$CF" ] || cp "$P/wayhorn-portals.conf" "$CF"
sed -i 's/^org.freedesktop.impl.portal.FileChooser=vista$/org.freedesktop.impl.portal.FileChooser=wayhorn/' "$CF"   # the name before the rename
grep -q '^org.freedesktop.impl.portal.FileChooser=' "$CF" || echo 'org.freedesktop.impl.portal.FileChooser=wayhorn' >> "$CF"
echo "installed; log out and in (or: systemctl --user restart xdg-desktop-portal) and Open/Save dialogs use wayhorn-explorer"
