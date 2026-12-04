#!/bin/sh
# Install Vista system-wide so a login manager can start it. Run as root:
#     sudo tools/install-system.sh [PREFIX]        (default PREFIX=/usr/local)
# Installs the binaries, copies the (private) assets, writes two wrapper scripts:
#     vista-session          the session itself (what the login manager runs after logon)
#     vista-greeter-session  the login screen, for greetd
# and a wayland-sessions entry so SDDM/GDM-style managers can list "Windows Vista Desktop".
# It does NOT touch your login manager configuration; see the notes it prints.
set -eu
PREFIX=${1:-/usr/local}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SHARE=$PREFIX/share/vista-shell

[ "$(id -u)" -eq 0 ] || { echo "run this as root (sudo)"; exit 1; }
[ -x "$ROOT/build/vista-compositor" ] || { echo "build first: meson setup build && ninja -C build"; exit 1; }
[ -d "$ROOT/local-assets/vista" ] || { echo "local-assets/vista is missing: run tools/extract-assets.sh first"; exit 1; }

install -d "$PREFIX/bin" "$SHARE/assets"
for b in "$ROOT"/build/vista-*; do
	[ -f "$b" ] && [ -x "$b" ] && install -m755 "$b" "$PREFIX/bin/"
done
cp -r "$ROOT/local-assets/vista/." "$SHARE/assets/"
if [ -d "$ROOT/local-assets/win/Wallpaper" ]; then
	install -d "$SHARE/wallpapers"
	cp "$ROOT"/local-assets/win/Wallpaper/*.jpg "$SHARE/wallpapers/" 2>/dev/null || true
fi
chmod -R a+rX "$SHARE"

cat > "$PREFIX/bin/vista-session" <<WRAP
#!/bin/sh
export VISTA_ASSETS="$SHARE/assets"
export VISTA_SLIDESHOW_DIR="$SHARE/wallpapers"
export XDG_CURRENT_DESKTOP=Vista
export XDG_SESSION_TYPE=wayland
# Vista cursors, if the vista-aero-drop theme is installed
if [ -z "\$XCURSOR_THEME" ]; then
	for d in "\$HOME/.local/share/icons" "\$HOME/.icons" /usr/share/icons; do
		[ -d "\$d/vista-aero-drop" ] && export XCURSOR_THEME=vista-aero-drop && break
	done
fi
# Keep the compositor log and any core dump (SDDM overwrites its own session log)
STATE="\${XDG_STATE_HOME:-\$HOME/.local/state}/vista-shell"
mkdir -p "\$STATE" && cd "\$STATE" && ulimit -c unlimited
[ -f compositor.log ] && mv -f compositor.log compositor.log.old
exec "$PREFIX/bin/vista-compositor" >compositor.log 2>&1
WRAP
cat > "$PREFIX/bin/vista-greeter-session" <<WRAP
#!/bin/sh
export VISTA_ASSETS="$SHARE/assets"
export VISTA_SESSION_CMD="$PREFIX/bin/vista-session"
exec "$PREFIX/bin/vista-compositor" --greeter -s "$PREFIX/bin/vista-greeter"
WRAP
chmod 755 "$PREFIX/bin/vista-session" "$PREFIX/bin/vista-greeter-session"

install -d /usr/share/wayland-sessions
sed "s|^Exec=.*|Exec=$PREFIX/bin/vista-session|" "$ROOT/tools/vista.desktop" > /usr/share/wayland-sessions/vista.desktop

cat <<MSG

Installed to $PREFIX (assets in $SHARE).

To use the Vista logon screen with greetd:
  1. Install greetd (and ensure seat access via elogind, systemd-logind, or seatd).
  2. Copy $ROOT/tools/greetd/config.toml to /etc/greetd/config.toml (update paths if PREFIX differs).
  3. Switch display managers to greetd:
       - OpenRC:  rc-update del <old-dm> default && rc-update add greetd default
       - systemd: systemctl disable <old-dm> && systemctl enable greetd
       - runit:   rm -f /var/service/<old-dm> && ln -s /etc/sv/greetd /var/service/

Other login managers (SDDM, GDM, etc.): select "Windows Vista Desktop" at login.
From a TTY without a login manager: run $PREFIX/bin/vista-session
MSG
