#!/bin/sh
# Install Vista system-wide so a login manager can start it. Run as root:
#     sudo tools/install-system.sh [PREFIX]        (default PREFIX=/usr/local)
# Installs the binaries, copies the (private) assets, writes two wrapper scripts:
#     wayhorn-session          the session itself (what the login manager runs after logon)
#     wayhorn-greeter-session  the login screen, for greetd
# and a wayland-sessions entry so SDDM/GDM-style managers can list "Wayhorn Desktop".
# It does NOT touch your login manager configuration; see the notes it prints.
set -eu
PREFIX=${1:-/usr/local}
case $PREFIX in /*) ;; *) PREFIX=$PWD/$PREFIX ;; esac   # it is written into the wrapper scripts: must be absolute
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SHARE=$PREFIX/share/wayhorn

[ "$(id -u)" -eq 0 ] || { echo "run this as root (sudo)"; exit 1; }
[ -x "$ROOT/build/wayhorn-compositor" ] || { echo "build first: meson setup build && ninja -C build"; exit 1; }
# this script only copies what is built: if ninja still has work to do, the install would be the old program. Asked
# as the build's owner (never as root: no root-owned files in the build); file dates only when ninja is not there
# (they cried wolf when only meson.build had changed and nothing needed rebuilding)
owner=$(stat -c %U "$ROOT/build")
if command -v ninja >/dev/null 2>&1; then
	todo=$(runuser -u "$owner" -- ninja -C "$ROOT/build" -n 2>&1 | tail -1)
	case "$todo" in *"no work to do"*) ;; *) echo "the build is not up to date ($todo): run 'ninja -C build' as yourself first, then this again"; exit 1 ;; esac
else
	newer=$(find "$ROOT/src" "$ROOT/shell" "$ROOT/meson.build" -newer "$ROOT/build/wayhorn-compositor" \( -name '*.c' -o -name '*.h' -o -name meson.build \) 2>/dev/null | head -3)
	[ -z "$newer" ] || { echo "the build is older than the sources ($(echo "$newer" | head -1 | sed "s|$ROOT/||"), ...): run 'ninja -C build' as yourself first, then this again"; exit 1; }
fi
[ -d "$ROOT/local-assets/wayhorn" ] || { echo "local-assets/wayhorn is missing: run tools/setup-assets.sh first"; exit 1; }

install -d "$PREFIX/bin" "$SHARE"
LIST="$SHARE/installed-files"                    # what this install put in $PREFIX/bin: the next one removes what is gone, uninstall-system.sh all of it
OLD=$(cat "$LIST" 2>/dev/null || true); NEW=""
for b in "$ROOT"/build/wayhorn-*; do
	[ -f "$b" ] && [ -x "$b" ] && install -m755 "$b" "$PREFIX/bin/" && NEW="$NEW $(basename "$b")"
done
# the Vista-style extras built by tools/build-extras.sh: the Run dialog (Win+R), About Windows, Device Manager.
# The shell finds them next to the compositor; without them Win+R falls back to the Start menu.
missing=""
if [ -x "$ROOT/build/execbin" ]; then install -m755 "$ROOT/build/execbin" "$PREFIX/bin/"; NEW="$NEW execbin"; else missing="$missing execbin"; fi
# About Windows: "linver" and "winver" are both wayhorn-winver, which shows the Longhorn build of the theme, and starts the real
# Linver (kept in lib/wayhorn) with Vista's look
if [ -x "$ROOT/build/linver" ]; then install -d "$PREFIX/lib/wayhorn"; install -m755 "$ROOT/build/linver" "$PREFIX/lib/wayhorn/linver"; else missing="$missing linver"; fi
for l in linver winver; do rm -f "$PREFIX/bin/$l"; ln -s wayhorn-winver "$PREFIX/bin/$l"; NEW="$NEW $l"; done
[ -x "$ROOT/build/devmgmt" ] && install -m755 "$ROOT/build/devmgmt" "$PREFIX/bin/" && NEW="$NEW devmgmt"   # optional: Device Manager is wayhorn-explorer --devices
[ -z "$missing" ] || echo "note:$missing not built: run tools/build-extras.sh (as yourself) and this again, for Win+R's Run dialog and the rest"
# the assets: a fresh copy swapped in at once, so a file removed or renamed in local-assets does not stay behind and a running
# session never sees a half-copied folder
rm -rf "$SHARE/assets.new" "$SHARE/assets.old"
cp -r "$ROOT/local-assets/wayhorn" "$SHARE/assets.new"
[ -d "$SHARE/assets" ] && mv "$SHARE/assets" "$SHARE/assets.old"
mv "$SHARE/assets.new" "$SHARE/assets" && rm -rf "$SHARE/assets.old"
install -m755 "$ROOT/tools/wayhorn-ie9" "$ROOT/tools/wayhorn-volumectl" "$ROOT/tools/wayhorn-brightness" "$PREFIX/bin/"   # the media keys run the last two
NEW="$NEW wayhorn-ie9 wayhorn-volumectl wayhorn-brightness wayhorn-session wayhorn-greeter-session"
for o in $OLD; do                                # programs an earlier version installed and this one no longer has
	case " $NEW " in *" $o "*) ;; *) rm -f "$PREFIX/bin/$o" && echo "removed the old $PREFIX/bin/$o" ;; esac
done
echo "$NEW" | tr ' ' '\n' | sed '/^$/d' > "$LIST"
install -d "$SHARE/ie9" && install -m644 "$ROOT/shell/ie9/userChrome.css" "$SHARE/ie9/"   # read by wayhorn-ie9
if [ -d "$ROOT/local-assets/win/Wallpaper" ]; then
	install -d "$SHARE/wallpapers"
	cp "$ROOT"/local-assets/win/Wallpaper/*.jpg "$SHARE/wallpapers/" 2>/dev/null || true
fi
if [ -d "$ROOT/local-assets/win/Media" ]; then   # the system sounds (Personalization > Sounds): found as <assets>/../win/Media
	install -d "$SHARE/win/Media"
	cp -r "$ROOT/local-assets/win/Media/." "$SHARE/win/Media/"
fi
chmod -R a+rX "$SHARE"

cat > "$PREFIX/bin/wayhorn-session" <<WRAP
#!/bin/sh
# one D-Bus session bus for the whole session: without it every program starts a bus of its own, and the apps, the portals
# and the keyring (git/gh credentials, browsers' passwords) stop seeing each other
if [ -z "\$DBUS_SESSION_BUS_ADDRESS" ] && command -v dbus-run-session >/dev/null 2>&1; then
	exec dbus-run-session -- "\$0" "\$@"
fi
# the keyring the login unlocked (PAM) serves this bus
if command -v gnome-keyring-daemon >/dev/null 2>&1; then
	eval "\$(gnome-keyring-daemon --start --components=secrets 2>/dev/null)"
	export GNOME_KEYRING_CONTROL SSH_AUTH_SOCK 2>/dev/null
fi
export WAYHORN_ASSETS="$SHARE/assets"
export WAYHORN_SLIDESHOW_DIR="$SHARE/wallpapers"
export XDG_CURRENT_DESKTOP=Wayhorn
export XDG_SESSION_TYPE=wayland
# Vista cursors, if the vista-aero-drop theme is installed
if [ -z "\$XCURSOR_THEME" ]; then
	for d in "\$HOME/.local/share/icons" "\$HOME/.icons" /usr/share/icons; do
		[ -d "\$d/vista-aero-drop" ] && export XCURSOR_THEME=vista-aero-drop && break
	done
fi
# Keep the compositor log and any core dump (SDDM overwrites its own session log)
STATE="\${XDG_STATE_HOME:-\$HOME/.local/state}/wayhorn"
mkdir -p "\$STATE" && cd "\$STATE" && ulimit -c unlimited
# every program of the session inherits this folder and the core size, games included: keep the dumps of Wayhorn's
# own programs (the 5 newest, none older than 14 days) and drop the others at each log on
for c in core.*; do
	[ -f "\$c" ] || continue
	case "\$(file -b "\$c" 2>/dev/null)" in *wayhorn-*) ;; *) rm -f "\$c" ;; esac
done
ls -t core.* 2>/dev/null | tail -n +6 | xargs -r rm -f
find . -maxdepth 1 -name 'core.*' -mtime +14 -delete 2>/dev/null
[ -f compositor.log ] && mv -f compositor.log compositor.log.old
exec "$PREFIX/bin/wayhorn-compositor" >compositor.log 2>&1
WRAP
cat > "$PREFIX/bin/wayhorn-greeter-session" <<WRAP
#!/bin/sh
export WAYHORN_ASSETS="$SHARE/assets"
export WAYHORN_SESSION_CMD="$PREFIX/bin/wayhorn-session"
exec "$PREFIX/bin/wayhorn-compositor" --greeter -s "$PREFIX/bin/wayhorn-greeter"
WRAP
chmod 755 "$PREFIX/bin/wayhorn-session" "$PREFIX/bin/wayhorn-greeter-session"

install -d /usr/share/wayland-sessions
sed "s|^Exec=.*|Exec=$PREFIX/bin/wayhorn-session|" "$ROOT/tools/wayhorn.desktop" > /usr/share/wayland-sessions/wayhorn.desktop

cat <<MSG

Installed to $PREFIX (assets in $SHARE).

To use the Vista logon screen with greetd:
  1. Install greetd (and ensure seat access via elogind, systemd-logind, or seatd).
  2. Copy $ROOT/tools/greetd/config.toml to /etc/greetd/config.toml (update paths if PREFIX differs).
  3. Switch display managers to greetd:
       - OpenRC:  rc-update del <old-dm> default && rc-update add greetd default
       - systemd: systemctl disable <old-dm> && systemctl enable greetd
       - runit:   rm -f /var/service/<old-dm> && ln -s /etc/sv/greetd /var/service/

Other login managers (SDDM, GDM, etc.): select "Wayhorn Desktop" at login.
From a TTY without a login manager: run $PREFIX/bin/wayhorn-session
MSG
