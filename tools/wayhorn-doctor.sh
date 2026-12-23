#!/bin/sh
# wayhorn-doctor: check that this machine has what Wayhorn needs, and say what to install, on any distribution.
#
#   tools/wayhorn-doctor.sh             report (build libraries, programs it starts, system services, your user's groups)
#   tools/wayhorn-doctor.sh --install   also run the install command for the missing packages (asks first)
#   tools/wayhorn-doctor.sh --runtime   skip the build libraries (you only run a build someone else made)
#
# Package names are listed for Gentoo, Arch (and Manjaro, EndeavourOS...), Fedora, Void, Debian/Ubuntu, openSUSE and Alpine
# (musl: Alpine, Void musl and Gentoo musl are supported; the Void and Gentoo names are the same on musl). They are best effort: a
# distribution renames things, so when a name is wrong, the program name in the first column is what you are looking for.
MODE=report; BUILD=1
for a in "$@"; do case $a in --install) MODE=install ;; --runtime) BUILD=0 ;; -h|--help) sed -n 2,9p "$0"; exit 0 ;; esac; done

# ---- which distribution ----
ID=unknown; LIKE=
[ -r /etc/os-release ] && . /etc/os-release && ID=${ID:-unknown} && LIKE=${ID_LIKE:-}
case " $ID $LIKE " in
*" gentoo "*) D=gentoo ;; *" arch "*) D=arch ;; *" fedora "*|*" rhel "*) D=fedora ;; *" void "*) D=void ;;
*" debian "*|*" ubuntu "*) D=debian ;; *" suse "*|*" opensuse"*) D=suse ;; *" alpine "*) D=alpine ;; *) D=other ;; esac
case $D in
gentoo) COL=3; INST="emerge -av --getbinpkg --usepkg" ;;
arch) COL=4; INST="pacman -S --needed" ;;
fedora) COL=5; INST="dnf install" ;;
void) COL=6; INST="xbps-install -S" ;;
debian) COL=7; INST="apt install" ;;
suse) COL=8; INST="zypper install" ;;
alpine) COL=9; INST="apk add" ;;
*) COL=0; INST="" ;;
esac
SU=; [ "$(id -u)" -ne 0 ] && { command -v doas >/dev/null 2>&1 && SU=doas || SU=sudo; }
printf 'Distribution: %s (%s)\n\n' "${PRETTY_NAME:-$ID}" "$D"

# ---- the table: kind | what to check | gentoo | arch | fedora | void | debian | suse | alpine   ("-" nothing to install / not packaged)
TABLE='
lib|wlroots-0.20|gui-libs/wlroots:0.20|wlroots0.20|wlroots0.20-devel|wlroots0.20-devel|-|-|wlroots0.20-dev
lib|scenefx-0.5|gui-libs/scenefx (guru overlay)|scenefx (AUR)|-|-|-|-|scenefx-dev
lib|wayland-server|dev-libs/wayland|wayland|wayland-devel|wayland-devel|libwayland-dev|wayland-devel|wayland-dev
lib|wayland-protocols|dev-libs/wayland-protocols|wayland-protocols|wayland-protocols-devel|wayland-protocols|wayland-protocols|wayland-protocols-devel|wayland-protocols
lib|xkbcommon|x11-libs/libxkbcommon|libxkbcommon|libxkbcommon-devel|libxkbcommon-devel|libxkbcommon-dev|libxkbcommon-devel|libxkbcommon-dev
lib|libinput|dev-libs/libinput|libinput|libinput-devel|libinput-devel|libinput-dev|libinput-devel|libinput-dev
lib|cairo|x11-libs/cairo|cairo|cairo-devel|cairo-devel|libcairo2-dev|cairo-devel|cairo-dev
lib|pangocairo|x11-libs/pango|pango|pango-devel|pango-devel|libpango1.0-dev|pango-devel|pango-dev
lib|librsvg-2.0|gnome-base/librsvg|librsvg|librsvg2-devel|librsvg-devel|librsvg2-dev|librsvg-devel|librsvg-dev
lib|gdk-pixbuf-2.0|x11-libs/gdk-pixbuf|gdk-pixbuf2|gdk-pixbuf2-devel|gdk-pixbuf-devel|libgdk-pixbuf-2.0-dev|gdk-pixbuf-devel|gdk-pixbuf-dev
lib|glesv2|media-libs/mesa|mesa|mesa-libGLES-devel|MesaLib-devel|libgles2-mesa-dev|Mesa-libGLESv2-devel|mesa-dev
lib|xcb|x11-libs/libxcb|libxcb|libxcb-devel|libxcb-devel|libxcb1-dev|libxcb-devel|libxcb-dev
lib|xcursor|x11-libs/libXcursor|libxcursor|libXcursor-devel|libXcursor-devel|libxcursor-dev|libXcursor-devel|libxcursor-dev
lib|gstreamer-1.0|media-libs/gstreamer|gstreamer|gstreamer1-devel|gstreamer1-devel|libgstreamer1.0-dev|gstreamer-devel|gstreamer-dev
lib|gstreamer-app-1.0|media-libs/gst-plugins-base|gst-plugins-base|gstreamer1-plugins-base-devel|gst-plugins-base1-devel|libgstreamer-plugins-base1.0-dev|gstreamer-plugins-base-devel|gst-plugins-base-dev
lib|mpv|media-video/mpv|mpv|mpv-libs-devel|mpv-devel|libmpv-dev|mpv-devel|mpv-dev
lib|gtk4|gui-libs/gtk:4|gtk4|gtk4-devel|gtk4-devel|libgtk-4-dev|gtk4-devel|gtk4.0-dev
lib|vte-2.91-gtk4|gui-libs/vte:2.91-gtk4|vte4|vte291-gtk4-devel|vte-gtk4-devel|libvte-2.91-gtk4-dev|vte-devel|vte3-dev
lib|libsecret-1|app-crypt/libsecret|libsecret|libsecret-devel|libsecret-devel|libsecret-1-dev|libsecret-devel|libsecret-dev
lib|json-glib-1.0|dev-libs/json-glib|json-glib|json-glib-devel|json-glib-devel|libjson-glib-dev|json-glib-devel|json-glib-dev
lib|libcurl|net-misc/curl|curl|libcurl-devel|libcurl-devel|libcurl4-openssl-dev|libcurl-devel|curl-dev
lib|sqlite3|dev-db/sqlite|sqlite|sqlite-devel|sqlite-devel|libsqlite3-dev|sqlite3-devel|sqlite-dev
lib|taglib_c|media-libs/taglib|taglib|taglib-devel|taglib-devel|libtag1-dev|taglib-devel|taglib-dev
lib|libexif|media-libs/libexif|libexif|libexif-devel|libexif-devel|libexif-dev|libexif-devel|libexif-dev
lib|sdl2|media-libs/libsdl2|sdl2-compat|sdl2-compat-devel|SDL2-devel|libsdl2-dev|SDL2-devel|sdl2-compat-dev
lib|pam|sys-libs/pam|pam|pam-devel|pam-devel|libpam0g-dev|pam-devel|linux-pam-dev
lib|polkit-agent-1|sys-auth/polkit|polkit|polkit-devel|polkit-devel|libpolkit-agent-1-dev|polkit-devel|polkit-dev
tool|meson|dev-build/meson|meson|meson|meson|meson|meson|meson
tool|ninja|dev-build/ninja|ninja|ninja-build|ninja|ninja-build|ninja|samurai
tool|pkg-config|dev-util/pkgconf|pkgconf|pkgconf-pkg-config|pkg-config|pkg-config|pkg-config|pkgconf
run!|Xwayland|x11-base/xwayland|xorg-xwayland|xorg-x11-server-Xwayland|xorg-server-xwayland|xwayland|xwayland|xwayland
run!|dbus-run-session|sys-apps/dbus|dbus|dbus|dbus|dbus|dbus-1|dbus
run!|zenity|gnome-extra/zenity|zenity|zenity|zenity|zenity|zenity|zenity
run!|xdg-open|x11-misc/xdg-utils|xdg-utils|xdg-utils|xdg-utils|xdg-utils|xdg-utils|xdg-utils
run|wpctl|media-video/wireplumber|wireplumber|wireplumber|wireplumber|wireplumber|wireplumber|wireplumber
run|pactl|media-sound/pulseaudio or media-video/pipewire-pulse|pipewire-pulse|pipewire-pulseaudio|pipewire-pulse|pipewire-pulse|pipewire-pulseaudio|pulseaudio-utils
run|parec|media-libs/libpulse|libpulse|pulseaudio-utils|pulseaudio-utils|pulseaudio-utils|pulseaudio-utils|pulseaudio-utils
run|curl|net-misc/curl|curl|curl|curl|curl|curl|curl
run|ffmpegthumbnailer|media-video/ffmpegthumbnailer|ffmpegthumbnailer|ffmpegthumbnailer|ffmpegthumbnailer|ffmpegthumbnailer|ffmpegthumbnailer|ffmpegthumbnailer
run|jpegtran|media-libs/libjpeg-turbo|libjpeg-turbo|libjpeg-turbo-utils|libjpeg-turbo-tools|libjpeg-turbo-progs|libjpeg-turbo|libjpeg-turbo-utils
run|brightnessctl|app-misc/brightnessctl|brightnessctl|brightnessctl|brightnessctl|brightnessctl|brightnessctl|brightnessctl
run|playerctl|media-sound/playerctl|playerctl|playerctl|playerctl|playerctl|playerctl|playerctl
run|wl-paste|gui-apps/wl-clipboard|wl-clipboard|wl-clipboard|wl-clipboard|wl-clipboard|wl-clipboard|wl-clipboard
run|grim|gui-apps/grim|grim|grim|grim|grim|grim|grim
run|nmcli|net-misc/networkmanager|networkmanager|NetworkManager|NetworkManager|network-manager|NetworkManager|networkmanager-cli
run|bluetoothctl|net-wireless/bluez|bluez-utils|bluez|bluez|bluez|bluez|bluez
run|upower|sys-power/upower|upower|upower|upower|upower|upower|upower
run|yt-dlp|net-misc/yt-dlp|yt-dlp|yt-dlp|yt-dlp|yt-dlp|yt-dlp|yt-dlp
run|ffmpeg|media-video/ffmpeg|ffmpeg|ffmpeg-free (or ffmpeg from RPM Fusion)|ffmpeg|ffmpeg|ffmpeg|ffmpeg
run|xorriso|dev-libs/libisoburn|libisoburn|xorriso|xorriso|xorriso|xorriso|xorriso
run|gnome-keyring-daemon|gnome-base/gnome-keyring|gnome-keyring|gnome-keyring|gnome-keyring|gnome-keyring|gnome-keyring|gnome-keyring
run|loginctl|sys-auth/elogind|systemd or elogind|systemd|elogind|systemd|systemd|elogind
'
col() { echo "$1" | cut -d'|' -f"$COL"; }
MISSING=""; NREQ=0
say_row() { printf '  %-9s %-22s %s\n' "$1" "$2" "$3"; }

if [ "$BUILD" = 1 ]; then
	printf 'Build libraries (pkg-config):\n'
	echo "$TABLE" | grep '^lib|' | while IFS='|' read -r k n g a f v d s; do
		if pkg-config --exists "$n" 2>/dev/null; then say_row ok "$n" "$(pkg-config --modversion "$n")"; else say_row MISSING "$n" "package: $(col "$k|$n|$g|$a|$f|$v|$d|$s")"; fi
	done
	echo "$TABLE" | grep '^tool|' | while IFS='|' read -r k n g a f v d s; do
		command -v "$n" >/dev/null 2>&1 && say_row ok "$n" "" || say_row MISSING "$n" "package: $(col "$k|$n|$g|$a|$f|$v|$d|$s")"; done
	echo; echo 'If wlroots 0.20 or scenefx 0.5 are missing, your distribution may not have them yet: tools/build-deps-from-source.sh builds both for you.'; echo
fi

printf 'Programs Wayhorn starts (! = needed for something basic, the rest are optional):\n'
echo "$TABLE" | grep '^run' | while IFS='|' read -r k n g a f v d s; do
	need=; [ "$k" = 'run!' ] && need='!'
	if command -v "$n" >/dev/null 2>&1; then say_row ok "$n" ""; else say_row "MISSING$need" "$n" "package: $(col "$k|$n|$g|$a|$f|$v|$d|$s")"; fi
done
echo

printf 'System:\n'
[ -n "$XDG_RUNTIME_DIR" ] && say_row ok XDG_RUNTIME_DIR "$XDG_RUNTIME_DIR" || say_row warn XDG_RUNTIME_DIR "not set (run from a login manager, or via tools/wayhorn-session.sh, which makes one)"
if command -v loginctl >/dev/null 2>&1 && loginctl show-session "${XDG_SESSION_ID:-auto}" >/dev/null 2>&1; then say_row ok "seat (logind)" "session found"
elif pgrep -x seatd >/dev/null 2>&1; then say_row ok "seat (seatd)" "running"
else say_row warn "seat" "neither logind/elogind nor seatd found: the compositor cannot open the screen and input devices (install seatd or elogind and start it)"; fi
for g in video input seat; do
	getent group "$g" >/dev/null 2>&1 || continue
	id -nG | tr ' ' '\n' | grep -qx "$g" && say_row ok "group $g" "you are in it" || say_row note "group $g" "you are not in it (needed for $( [ $g = video ] && echo 'the backlight with some setups' || { [ $g = input ] && echo 'input devices without logind' || echo 'seatd'; } ): sudo usermod -aG $g \$USER)"
done
( pgrep -x pipewire >/dev/null 2>&1 || pgrep -x pulseaudio >/dev/null 2>&1 ) && say_row ok "audio server" "running" || say_row note "audio server" "none running (start pipewire + wireplumber from the session)"
pgrep -x NetworkManager >/dev/null 2>&1 && say_row ok NetworkManager running || say_row note NetworkManager "not running (the network flyout needs it)"
[ -e /etc/pam.d/login ] || [ -e /etc/pam.d/system-auth ] || say_row warn "PAM" "no login or system-auth service in /etc/pam.d: the lock screen needs one (or create /etc/pam.d/wayhorn)"
fc-match "Segoe UI" 2>/dev/null | grep -qi segoe && say_row ok "font Segoe UI" "" || say_row note "font Segoe UI" "not installed: a substitute is used (tools/setup-assets.sh extracts it from your Vista image)"
ROOT=$(cd "$(dirname "$0")/.." && pwd)
[ -d "$ROOT/local-assets/wayhorn" ] && say_row ok "artwork" "$ROOT/local-assets/wayhorn" || say_row note "artwork" "local-assets/wayhorn missing: tools/setup-assets.sh /path/to/vista.iso (see docs/assets.md)"

# ---- the install command ----
if [ "$COL" != 0 ]; then
	PK=$(echo "$TABLE" | grep -E '^(lib|tool|run!|run)\|' | while IFS='|' read -r k n g a f v d s; do
		case $k in lib) [ "$BUILD" = 1 ] && ! pkg-config --exists "$n" 2>/dev/null && col "$k|$n|$g|$a|$f|$v|$d|$s" ;;
		tool) [ "$BUILD" = 1 ] && ! command -v "$n" >/dev/null 2>&1 && col "$k|$n|$g|$a|$f|$v|$d|$s" ;;
		run*) ! command -v "$n" >/dev/null 2>&1 && col "$k|$n|$g|$a|$f|$v|$d|$s" ;; esac; done | grep -v -E '^-$|\(|^$' | sort -u | tr '\n' ' ')
	if [ -n "$PK" ]; then
		echo; echo "Missing packages that have a plain name on $D:"; echo "  $SU $INST $PK"
		if [ "$MODE" = install ]; then printf 'Run it? [y/N] '; read -r yn; [ "$yn" = y ] && $SU $INST $PK; fi
	fi
else echo; echo "This distribution is not one I know: install the packages named in the table above with its package manager."; fi
