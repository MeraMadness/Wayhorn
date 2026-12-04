#!/bin/sh
# Make the Vista Open/Save dialog (vista-explorer in chooser mode) the file chooser, and vista-explorer the folder handler, in the Vista session ONLY:
# every file here is keyed to XDG_CURRENT_DESKTOP=Vista, so Hyprland and other sessions are untouched.
# User files only, no root. Undo with: tools/vista-filechooser-install.sh --remove
B="$(cd "$(dirname "$0")/.." && pwd)/build"
P="$(cd "$(dirname "$0")" && pwd)/portal"
D="${XDG_DATA_HOME:-$HOME/.local/share}"
C="${XDG_CONFIG_HOME:-$HOME/.config}"
if [ "$1" = "--remove" ]; then
	rm -f "$C/vista-mimeapps.list" "$D/xdg-desktop-portal/portals/vista.portal" "$D/dbus-1/services/org.freedesktop.impl.portal.desktop.vista.service"
	sed -i '/^org.freedesktop.impl.portal.FileChooser=vista$/d' "$C/xdg-desktop-portal/vista-portals.conf" 2>/dev/null
	echo "removed; log out and in (or restart xdg-desktop-portal)"; exit 0
fi
mkdir -p "$D/xdg-desktop-portal/portals" "$D/dbus-1/services" "$C/xdg-desktop-portal"
cp "$P/vista.portal" "$D/xdg-desktop-portal/portals/vista.portal"
cat > "$D/dbus-1/services/org.freedesktop.impl.portal.desktop.vista.service" <<EOS
[D-BUS Service]
Name=org.freedesktop.impl.portal.desktop.vista
Exec=/usr/bin/env VISTA_EXPLORER_BIN=$B/vista-explorer $B/vista-portal
EOS
# only the Vista session reads this file (named after XDG_CURRENT_DESKTOP=Vista), so Hyprland keeps its own file manager
MA="$C/vista-mimeapps.list"
grep -q '^inode/directory=' "$MA" 2>/dev/null || printf '[Default Applications]\ninode/directory=vista-explorer.desktop\n' >> "$MA"
CF="$C/xdg-desktop-portal/vista-portals.conf"
[ -f "$CF" ] || cp "$P/vista-portals.conf" "$CF"
grep -q '^org.freedesktop.impl.portal.FileChooser=' "$CF" || echo 'org.freedesktop.impl.portal.FileChooser=vista' >> "$CF"
echo "installed; log out and in (or: systemctl --user restart xdg-desktop-portal) and Open/Save dialogs use vista-explorer"
