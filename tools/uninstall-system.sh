#!/bin/sh
# Remove what tools/install-system.sh installed. Run as root:
#     sudo tools/uninstall-system.sh [PREFIX]        (default PREFIX=/usr/local, as the install)
# Removes the programs it recorded in PREFIX/share/wayhorn/installed-files, PREFIX/share/wayhorn (assets, wallpapers,
# sounds) and the "Wayhorn Desktop" session entry. Your settings (~/.config/wayhorn) and logs stay.
set -eu
PREFIX=${1:-/usr/local}
SHARE=$PREFIX/share/wayhorn
[ "$(id -u)" -eq 0 ] || { echo "run this as root (sudo)"; exit 1; }
[ -d "$SHARE" ] || { echo "nothing installed in $PREFIX ($SHARE is missing)"; exit 1; }
if [ -f "$SHARE/installed-files" ]; then
	while IFS= read -r b; do [ -n "$b" ] && rm -f "$PREFIX/bin/$b"; done < "$SHARE/installed-files"
else                                               # an install older than the list: its programs by name
	rm -f "$PREFIX"/bin/wayhorn-* "$PREFIX/bin/execbin" "$PREFIX/bin/linver" "$PREFIX/bin/winver" "$PREFIX/bin/devmgmt"
fi
rm -f "$PREFIX/lib/wayhorn/linver"; rm -rf "$PREFIX/lib/wayhorn/deps"; rmdir "$PREFIX/lib/wayhorn" 2>/dev/null || true
rm -rf "$SHARE" /var/lib/wayhorn/faces; rmdir /var/lib/wayhorn 2>/dev/null || true
rm -f /usr/share/wayland-sessions/wayhorn.desktop
echo "Wayhorn removed from $PREFIX. Your settings in ~/.config/wayhorn and the logs in ~/.local/state/wayhorn are kept."
echo "If greetd was set up for the Vista logon screen, point /etc/greetd/config.toml back to your previous greeter."
