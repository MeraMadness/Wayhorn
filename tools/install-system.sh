#!/bin/sh
# Install Vista system-wide so a login manager can start it. Run as root:
#     sudo tools/install-system.sh [PREFIX]        (default PREFIX=/usr/local)
# Installs the binaries, copies the (private) assets, writes two wrapper scripts:
#     wayhorn-session          the session itself (what the login manager runs after logon)
#     wayhorn-greeter-session  the login screen, for greetd
# and a wayland-sessions entry so SDDM/GDM-style managers can list "Wayhorn Desktop".
# For people who make packages: WAYHORN_PACKAGE=1 tools/install-system.sh /the/prefix  needs no root, leaves the artwork out (it is read
# from WAYHORN_ASSETS_DIR, default /var/lib/wayhorn; docs/nixos.md) and puts the session entry under the prefix too.
# It does NOT touch your login manager configuration; see the notes it prints.
set -eu
PREFIX=${1:-/usr/local}
case $PREFIX in /*) ;; *) PREFIX=$PWD/$PREFIX ;; esac   # it is written into the wrapper scripts: must be absolute
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SHARE=$PREFIX/share/wayhorn; ART=$SHARE; SESSIONS=/usr/share/wayland-sessions; PKG=${WAYHORN_PACKAGE:-0}
[ "$PKG" = 0 ] || { ART=${WAYHORN_ASSETS_DIR:-/var/lib/wayhorn}; SESSIONS=$PREFIX/share/wayland-sessions; }

[ "$PKG" = 1 ] || [ "$(id -u)" -eq 0 ] || { echo "run this as root (sudo)"; exit 1; }
[ -x "$ROOT/build/wayhorn-compositor" ] || { echo "build first: meson setup build && ninja -C build"; exit 1; }
# this script only copies what is built: if ninja still has work to do, the install would be the old program. Asked
# as the build's owner (never as root: no root-owned files in the build); file dates only when ninja is not there
# (they cried wolf when only meson.build had changed and nothing needed rebuilding)
owner=$(stat -c %U "$ROOT/build")
if [ "$PKG" = 1 ]; then :
elif command -v ninja >/dev/null 2>&1; then
	if command -v runuser >/dev/null 2>&1; then todo=$(runuser -u "$owner" -- ninja -C "$ROOT/build" -n 2>&1 | tail -1)
	else todo=$(su -s /bin/sh "$owner" -c "ninja -C '$ROOT/build' -n" 2>&1 | tail -1); fi      # Alpine (BusyBox) has no runuser
	case "$todo" in *"no work to do"*|*"nothing to do"*) ;; *) echo "the build is not up to date ($todo): run 'ninja -C build' as yourself first, then this again"; exit 1 ;; esac
else
	newer=$(find "$ROOT/src" "$ROOT/shell" "$ROOT/meson.build" -newer "$ROOT/build/wayhorn-compositor" \( -name '*.c' -o -name '*.h' -o -name meson.build \) 2>/dev/null | head -3)
	[ -z "$newer" ] || { echo "the build is older than the sources ($(echo "$newer" | head -1 | sed "s|$ROOT/||"), ...): run 'ninja -C build' as yourself first, then this again"; exit 1; }
fi
[ "$PKG" = 1 ] || [ -d "$ROOT/local-assets/wayhorn" ] || { echo "local-assets/wayhorn is missing: run tools/setup-assets.sh first"; exit 1; }

install -d "$PREFIX/bin" "$SHARE"
LIST="$SHARE/installed-files"                    # what this install put in $PREFIX/bin: the next one removes what is gone, uninstall-system.sh all of it
OLD=$(cat "$LIST" 2>/dev/null || true); NEW=""
for b in "$ROOT"/build/wayhorn-*; do
	[ -f "$b" ] && [ -x "$b" ] && install -m755 "$b" "$PREFIX/bin/" && NEW="$NEW $(basename "$b")"
done
# About Windows: "linver" and "winver" are both wayhorn-winver (up to 0.4 the real Linver was in lib/wayhorn)
rm -f "$PREFIX/lib/wayhorn/linver"
for l in linver winver; do rm -f "$PREFIX/bin/$l"; ln -s wayhorn-winver "$PREFIX/bin/$l"; NEW="$NEW $l"; done
# libraries that are not the system's (tools/build-deps-from-source.sh put them in a home folder): copied, because the logon screen's user
# cannot read your home. The programs look in ../lib/wayhorn/deps
rm -rf "$PREFIX/lib/wayhorn/deps"
[ "$PKG" = 1 ] || for b in "$ROOT"/build/wayhorn-*; do [ -f "$b" ] && [ -x "$b" ] && ldd "$b" 2>/dev/null; done | awk '$2=="=>" && $3 ~ /^\// {print $1, $3}' | sort -u | while read -r so path; do
	case $(readlink -f "$path") in /usr/*|/lib*) continue ;; esac
	install -d "$PREFIX/lib/wayhorn/deps"; install -m755 "$path" "$PREFIX/lib/wayhorn/deps/$so"
done
# the assets: a fresh copy swapped in at once, so a file removed or renamed in local-assets does not stay behind and a running
# session never sees a half-copied folder
if [ "$PKG" = 0 ]; then
rm -rf "$SHARE/assets.new" "$SHARE/assets.old"
cp -r "$ROOT/local-assets/wayhorn" "$SHARE/assets.new"
if [ -f "$ROOT/build/meadow.png" ]; then          # Wayhorn's own wallpapers (the Frutiger Aero theme), drawn by the build
	install -d "$SHARE/assets.new/frutiger"
	for f in meadow lagoon aurora dew; do install -m644 "$ROOT/build/$f.png" "$SHARE/assets.new/frutiger/"; done
fi
[ -d "$SHARE/assets" ] && mv "$SHARE/assets" "$SHARE/assets.old"
mv "$SHARE/assets.new" "$SHARE/assets" && rm -rf "$SHARE/assets.old"
fi
install -m755 "$ROOT/tools/wayhorn-ie9" "$ROOT/tools/wayhorn-volumectl" "$ROOT/tools/wayhorn-brightness" "$PREFIX/bin/"   # the media keys run the last two
install -m755 "$ROOT/tools/wayhorn-logon-look.sh" "$PREFIX/bin/wayhorn-logon-look"   # the compositor runs it
install -m755 "$ROOT/tools/wayhorn-xsession.sh" "$PREFIX/bin/wayhorn-xsession"       # the logon screen starts dwm and other X11 desktops with it
install -m755 "$ROOT/tools/wayhorn-explorer-root.sh" "$PREFIX/bin/wayhorn-explorer-root"   # Explorer's "Open this folder as root" (with pkexec)
NEW="$NEW wayhorn-logon-look wayhorn-xsession wayhorn-explorer-root wayhorn-ie9 wayhorn-volumectl wayhorn-brightness wayhorn-session wayhorn-greeter-session"
for o in $OLD; do                                # programs an earlier version installed and this one no longer has
	case " $NEW " in *" $o "*) ;; *) rm -f "$PREFIX/bin/$o" && echo "removed the old $PREFIX/bin/$o" ;; esac
done
echo "$NEW" | tr ' ' '\n' | sed '/^$/d' > "$LIST"
install -d "$SHARE/ie9" && install -m644 "$ROOT/shell/ie9/userChrome.css" "$SHARE/ie9/"   # read by wayhorn-ie9
# what "Install Themes" (wayhorn-themes) runs, as the user
rm -rf "$SHARE/tools" "$SHARE/shell"; install -d "$SHARE/tools" "$SHARE/shell/ytmusic" "$SHARE/shell/gimp" "$SHARE/shell/qbittorrent/ui" "$SHARE/shell/heroic"
for f in setup-longhorn.sh setup-aerovg.sh vista-theme.py app-themes.sh msstyles-import.py msstyles-dump.py msstyles-schema.tsv longhorn-art.py longhorn-wallpapers.py peres.py; do install -m755 "$ROOT/tools/$f" "$SHARE/tools/"; done
install -m644 "$ROOT/shell/ytmusic/wayhorn-aero.css" "$SHARE/shell/ytmusic/"; install -m644 "$ROOT/shell/gimp/gimp.css.in" "$SHARE/shell/gimp/"
install -m644 "$ROOT/shell/qbittorrent/config.json" "$ROOT/shell/qbittorrent/stylesheet.qss" "$SHARE/shell/qbittorrent/"; install -m644 "$ROOT"/shell/qbittorrent/ui/*.svg "$SHARE/shell/qbittorrent/ui/"
install -m644 "$ROOT"/shell/heroic/*.css "$SHARE/shell/heroic/"
if [ "$PKG" = 0 ] && [ -d "$ROOT/local-assets/win/Wallpaper" ]; then
	install -d "$SHARE/wallpapers"
	cp "$ROOT"/local-assets/win/Wallpaper/*.jpg "$SHARE/wallpapers/" 2>/dev/null || true
fi
if [ "$PKG" = 0 ] && [ -d "$ROOT/local-assets/win/Media" ]; then   # the system sounds (Personalization > Sounds): found as <assets>/../win/Media
	install -d "$SHARE/win/Media"
	cp -r "$ROOT/local-assets/win/Media/." "$SHARE/win/Media/"
fi
chmod -R a+rX "$SHARE"
if [ "$PKG" = 0 ]; then install -d -m755 /var/lib/wayhorn; install -d -m1777 /var/lib/wayhorn/faces; fi   # the account pictures, for the logon screen (like /tmp: each user only their own file)

cat > "$PREFIX/bin/wayhorn-session" <<WRAP
#!/bin/sh
# without logind/elogind (seatd: Alpine, Void with runit) nobody makes the runtime directory: make one
if [ -z "\$XDG_RUNTIME_DIR" ]; then
	if [ -w "/run/user/\$(id -u)" ]; then export XDG_RUNTIME_DIR="/run/user/\$(id -u)"
	else export XDG_RUNTIME_DIR="/tmp/runtime-\$(id -u)"; mkdir -p "\$XDG_RUNTIME_DIR" && chmod 700 "\$XDG_RUNTIME_DIR"; fi
fi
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
export WAYHORN_ASSETS="$ART/assets"
export WAYHORN_SLIDESHOW_DIR="$ART/wallpapers"
export XDG_CURRENT_DESKTOP=Wayhorn
export XDG_SESSION_TYPE=wayland
# Vista cursors, if the vista-aero-drop theme is installed
if [ -z "\$XCURSOR_THEME" ]; then
	for d in "\$HOME/.local/share/icons" "\$HOME/.icons" /usr/share/icons; do
		[ -d "\$d/vista-aero-drop" ] && export XCURSOR_THEME=vista-aero-drop && break
	done
fi
# the logon screen may not look into this home: leave it the account picture where it can (a new file moved into place,
# so that a link somebody else left under this name is never followed)
F=/var/lib/wayhorn/faces
if [ -d \$F ] && [ -r "\$HOME/.face" ] && ! cmp -s "\$HOME/.face" "\$F/\$(id -un)"; then
	t=\$(mktemp "\$F/.XXXXXX" 2>/dev/null) && cat "\$HOME/.face" > "\$t" && chmod 644 "\$t" && mv -fT "\$t" "\$F/\$(id -un)" 2>/dev/null || rm -f "\$t"
fi
# Keep the compositor log and any core dump (SDDM overwrites its own session log)
STATE="\${XDG_STATE_HOME:-\$HOME/.local/state}/wayhorn"
mkdir -p "\$STATE" && cd "\$STATE" && ulimit -c unlimited
# every program of the session inherits this folder and the core size, games included: keep the dumps of Wayhorn's
# own programs (the 5 newest, none older than 14 days) and drop the others at each log on
for c in core.*; do
	[ -f "\$c" ] && command -v file >/dev/null 2>&1 || continue
	case "\$(file -b "\$c" 2>/dev/null)" in *wayhorn-*) ;; *) rm -f "\$c" ;; esac
done
ls -t core.* 2>/dev/null | tail -n +6 | xargs -r rm -f
find . -maxdepth 1 -name 'core.*' -mtime +14 -delete 2>/dev/null
[ -f compositor.log ] && mv -f compositor.log compositor.log.old
exec "$PREFIX/bin/wayhorn-compositor" >compositor.log 2>&1
WRAP
cat > "$PREFIX/bin/wayhorn-greeter-session" <<WRAP
#!/bin/sh
# started by greetd, as its own user (tools/setup-greetd.sh)
export WAYHORN_ASSETS="$ART/assets"
export WAYHORN_SESSION_CMD="$PREFIX/bin/wayhorn-session"
export XDG_SESSION_TYPE=wayland
# that user may have no home and no runtime directory
if [ -z "\$XDG_RUNTIME_DIR" ] || [ ! -w "\$XDG_RUNTIME_DIR" ]; then XDG_RUNTIME_DIR=\$(mktemp -d /tmp/wayhorn-greeter-XXXXXX) && export XDG_RUNTIME_DIR; fi
[ -n "\$HOME" ] && [ -w "\$HOME" ] || export HOME="\$XDG_RUNTIME_DIR"
LOG="\$HOME/wayhorn-greeter.log"; [ -f "\$LOG" ] && mv -f "\$LOG" "\$LOG.old"
t0=\$(date +%s)
"$PREFIX/bin/wayhorn-compositor" --greeter -s "$PREFIX/bin/wayhorn-greeter" > "\$LOG" 2>&1 && exit 0
# runit (Void) starts everything at once: greetd may wake elogind through D-Bus just before runit starts the real one, and the session it had
# just opened is lost. So the first failure of a boot ends greetd; runit starts it again a second later, when all is in place
B=\$(cat /proc/sys/kernel/random/boot_id 2>/dev/null)
if [ -d /run/runit ] && [ -n "\$B" ] && [ "\$(cat "\$HOME/wayhorn-first-try" 2>/dev/null)" != "\$B" ] && echo "\$B" > "\$HOME/wayhorn-first-try"; then sleep 2; exit 1; fi
# it could not even start: a text login, so that nobody is locked out (greetd would only start it again and again)
[ \$((\$(date +%s) - t0)) -lt 8 ] || exit 1
A=\$(command -v agreety || ls /usr/sbin/agreety 2>/dev/null) || { sleep 3; exit 1; }
printf '\nThe Wayhorn logon screen could not start (see %s).\nLog on here; "wayhorn-session" starts the desktop.\n\n' "\$LOG"
exec "\$A" --cmd "/bin/sh -l"
WRAP
chmod 755 "$PREFIX/bin/wayhorn-session" "$PREFIX/bin/wayhorn-greeter-session"

install -d "$SESSIONS"
sed "s|^Exec=.*|Exec=$PREFIX/bin/wayhorn-session|" "$ROOT/tools/wayhorn.desktop" > "$SESSIONS/wayhorn.desktop"
[ "$PKG" = 0 ] || exit 0

cat <<MSG

Installed to $PREFIX (assets in $SHARE).

To use the Vista logon screen: install the package "greetd", then run
    sudo $ROOT/tools/setup-greetd.sh        (--undo puts your login manager back)

Other login managers (SDDM, GDM, etc.): select "Wayhorn Desktop" at login.
From a TTY without a login manager: run $PREFIX/bin/wayhorn-session
MSG
