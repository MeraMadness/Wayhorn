#!/bin/sh
# wayhorn-doctor: check that this machine has what Wayhorn needs, and say what to install, on any distribution.
#
#   tools/wayhorn-doctor.sh             report (build libraries, programs it starts, system services, your user's groups)
#   tools/wayhorn-doctor.sh --install   also install what is missing (asks first), turn on its services (wayhorn-services.sh),
#                                       build wlroots and scenefx if your distribution does not have them, and check again: what is still missing at the end is listed
#   tools/wayhorn-doctor.sh --repair    put right what can be without the administrator (the sound), after showing every problem found
#   tools/wayhorn-doctor.sh --yes       the same without a question
#   tools/wayhorn-doctor.sh --runtime   skip the build libraries (you only run a build someone else made)
#
# Package names are listed for Gentoo, Arch (and Manjaro, EndeavourOS...), Fedora, Void, Debian/Ubuntu, openSUSE and Alpine
# (musl: Alpine, Void musl and Gentoo musl are supported; the Void and Gentoo names are the same on musl). They are best effort: a
# distribution renames things, so when a name is wrong, the program name in the first column is what you are looking for.
MODE=report; BUILD=1; YES=0
for a in "$@"; do case $a in --install) MODE=install ;; -y|--yes) MODE=install; YES=1 ;; --runtime) BUILD=0 ;; --repair) MODE=repair ;; -h|--help) sed -n 2,10p "$0"; exit 0 ;; esac; done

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
PATH=$PATH:/usr/sbin:/sbin      # the disk programs live there, and a user may not have them in the PATH
SU=; [ "$(id -u)" -ne 0 ] && { command -v doas >/dev/null 2>&1 && SU=doas || SU=sudo; }
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/tools/deps-env.sh"     # the libraries build-deps-from-source.sh made, if any
printf 'Distribution: %s (%s)\n\n' "${PRETTY_NAME:-$ID}" "$D"

# ---- the table: kind | what to check | gentoo | arch | fedora | void | debian | suse | alpine   ("-" nothing to install / not packaged)
TABLE='
lib|wlroots-0.20|gui-libs/wlroots:0.20|wlroots0.20|wlroots-devel|wlroots0.20-devel|-|wlroots-devel|wlroots0.20-dev
lib|scenefx-0.5|gui-libs/scenefx|scenefx|scenefx-devel|scenefx-devel|-|-|scenefx-dev
lib|wayland-server|dev-libs/wayland|wayland|wayland-devel|wayland-devel|libwayland-dev|wayland-devel|wayland-dev
lib|wayland-protocols|dev-libs/wayland-protocols|wayland-protocols|wayland-protocols-devel|wayland-protocols|wayland-protocols|wayland-protocols-devel|wayland-protocols
lib|xkbcommon|x11-libs/libxkbcommon|libxkbcommon|libxkbcommon-devel|libxkbcommon-devel|libxkbcommon-dev|libxkbcommon-devel|libxkbcommon-dev
lib|libinput|dev-libs/libinput|libinput|libinput-devel|libinput-devel|libinput-dev|libinput-devel|libinput-dev
lib|fontconfig|media-libs/fontconfig|fontconfig|fontconfig-devel|fontconfig-devel|libfontconfig-dev|fontconfig-devel|fontconfig-dev
lib|pixman-1|x11-libs/pixman|pixman|pixman-devel|pixman-devel|libpixman-1-dev|libpixman-1-0-devel|pixman-dev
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
lib|vterm|dev-libs/libvterm|libvterm|libvterm-devel|libvterm-devel|libvterm-dev|libvterm-devel|libvterm-dev
lib|libsecret-1|app-crypt/libsecret|libsecret|libsecret-devel|libsecret-devel|libsecret-1-dev|libsecret-devel|libsecret-dev
lib|json-glib-1.0|dev-libs/json-glib|json-glib|json-glib-devel|json-glib-devel|libjson-glib-dev|json-glib-devel|json-glib-dev
lib|libcurl|net-misc/curl|curl|libcurl-devel|libcurl-devel|libcurl4-openssl-dev|libcurl-devel|curl-dev
lib|sqlite3|dev-db/sqlite|sqlite|sqlite-devel|sqlite-devel|libsqlite3-dev|sqlite3-devel|sqlite-dev
lib|taglib_c|media-libs/taglib|taglib|taglib-devel|taglib-devel|libtag1-dev|libtag-devel|taglib-dev
lib|libjpeg|media-libs/libjpeg-turbo|libjpeg-turbo|libjpeg-turbo-devel|libjpeg-turbo-devel|libjpeg-dev|libjpeg-turbo-devel|libjpeg-turbo-dev
lib|libexif|media-libs/libexif|libexif|libexif-devel|libexif-devel|libexif-dev|libexif-devel|libexif-dev
lib|sdl2|media-libs/libsdl2|sdl2-compat|sdl2-compat-devel|SDL2-devel|libsdl2-dev|SDL2-devel|sdl2-compat-dev
hdr|GLES3/gl3.h|media-libs/libglvnd|libglvnd|libglvnd-devel|libglvnd-devel|libgles-dev|Mesa-libGLESv3-devel|mesa-dev
hdr|security/pam_appl.h|sys-libs/pam|pam|pam-devel|pam-devel|libpam0g-dev|pam-devel|linux-pam-dev
lib|polkit-agent-1|sys-auth/polkit|polkit|polkit-devel|polkit-devel|libpolkit-agent-1-dev|polkit-devel|polkit-dev
src|libseat|sys-auth/seatd|seatd|libseat-devel|libseat-devel|libseat-dev|seatd-devel|seatd-dev
src|libudev|virtual/libudev|systemd-libs|systemd-devel|eudev-libudev-devel|libudev-dev|systemd-devel|eudev-dev
src|libdrm|x11-libs/libdrm|libdrm|libdrm-devel|libdrm-devel|libdrm-dev|libdrm-devel|libdrm-dev
src|gbm|media-libs/mesa|mesa|mesa-libgbm-devel|MesaLib-devel|libgbm-dev|libgbm-devel|mesa-dev
src|egl|media-libs/libglvnd|libglvnd|libglvnd-devel|libglvnd-devel|libegl-dev|libglvnd-devel|mesa-dev
src|hwdata|sys-apps/hwdata|hwdata|hwdata-devel|hwdata|hwdata|hwdata|hwdata-dev
src|libdisplay-info|media-libs/libdisplay-info|libdisplay-info|libdisplay-info-devel|libdisplay-info-devel|libdisplay-info-dev|libdisplay-info-devel|libdisplay-info-dev
src|expat|dev-libs/expat|expat|expat-devel|expat-devel|libexpat1-dev|libexpat-devel|expat-dev
src|libffi|dev-libs/libffi|libffi|libffi-devel|libffi-devel|libffi-dev|libffi-devel|libffi-dev
src|xwayland|x11-base/xwayland|xorg-xwayland|xorg-x11-server-Xwayland-devel|xorg-server-xwayland|xwayland|xwayland-devel|xwayland-dev
src|xcb-ewmh|x11-libs/xcb-util-wm|xcb-util-wm|xcb-util-wm-devel|xcb-util-wm-devel|libxcb-ewmh-dev|xcb-util-wm-devel|xcb-util-wm-dev
src|xcb-icccm|x11-libs/xcb-util-wm|xcb-util-wm|xcb-util-wm-devel|xcb-util-wm-devel|libxcb-icccm4-dev|xcb-util-wm-devel|xcb-util-wm-dev
src|xcb-renderutil|x11-libs/xcb-util-renderutil|xcb-util-renderutil|xcb-util-renderutil-devel|xcb-util-renderutil-devel|libxcb-render-util0-dev|xcb-util-renderutil-devel|xcb-util-renderutil-dev
src|xcb-composite|x11-libs/libxcb|libxcb|libxcb-devel|libxcb-devel|libxcb-composite0-dev|libxcb-devel|libxcb-dev
src|xcb-dri3|x11-libs/libxcb|libxcb|libxcb-devel|libxcb-devel|libxcb-dri3-dev|libxcb-devel|libxcb-dev
src|xcb-present|x11-libs/libxcb|libxcb|libxcb-devel|libxcb-devel|libxcb-present-dev|libxcb-devel|libxcb-dev
src|xcb-render|x11-libs/libxcb|libxcb|libxcb-devel|libxcb-devel|libxcb-render0-dev|libxcb-devel|libxcb-dev
src|xcb-res|x11-libs/libxcb|libxcb|libxcb-devel|libxcb-devel|libxcb-res0-dev|libxcb-devel|libxcb-dev
src|xcb-shm|x11-libs/libxcb|libxcb|libxcb-devel|libxcb-devel|libxcb-shm0-dev|libxcb-devel|libxcb-dev
src|xcb-xfixes|x11-libs/libxcb|libxcb|libxcb-devel|libxcb-devel|libxcb-xfixes0-dev|libxcb-devel|libxcb-dev
src|xcb-xinput|x11-libs/libxcb|libxcb|libxcb-devel|libxcb-devel|libxcb-xinput-dev|libxcb-devel|libxcb-dev
srctool|bison|sys-devel/bison|bison|bison|bison|bison|bison|bison
srctool|git|dev-vcs/git|git|git|git|git|git|git
tool|cc|sys-devel/gcc|gcc|gcc|gcc|build-essential|gcc|build-base
tool|meson|dev-build/meson|meson|meson|meson|meson|meson|meson
tool|ninja|dev-build/ninja|ninja|ninja-build|ninja|ninja-build|ninja|samurai
tool|pkg-config|dev-util/pkgconf|pkgconf|pkgconf-pkg-config|pkg-config|pkgconf|pkgconf-pkg-config|pkgconf
run!|gpu-driver|media-libs/mesa|mesa|mesa-dri-drivers|mesa-dri|libgl1-mesa-dri|Mesa-dri|mesa-dri-gallium
run!|Xwayland|x11-base/xwayland|xorg-xwayland|xorg-x11-server-Xwayland|xorg-server-xwayland|xwayland|xwayland|xwayland
run!|dbus-run-session|sys-apps/dbus|dbus|dbus-daemon|dbus|dbus|dbus-1|dbus
run!|zenity|gnome-extra/zenity|zenity|zenity|zenity|zenity|zenity|zenity
run!|bash|app-shells/bash|bash|bash|bash|bash|bash|bash
run!|pkexec|sys-auth/polkit|polkit|polkit|polkit|pkexec|pkexec|polkit polkit-elogind
run!|xdg-open|x11-misc/xdg-utils|xdg-utils|xdg-utils|xdg-utils|xdg-utils|xdg-utils|xdg-utils
run|pipewire|media-video/pipewire|pipewire|pipewire|pipewire|pipewire|pipewire|pipewire
run|pipewire-pulse|media-video/pipewire|pipewire-pulse|pipewire-pulseaudio|pipewire|pipewire-pulse|pipewire-pulseaudio|pipewire-pulse
run|wpctl|media-video/wireplumber|wireplumber|wireplumber|wireplumber|wireplumber|wireplumber|wireplumber
run|pactl|media-libs/libpulse|libpulse|pulseaudio-utils|pulseaudio-utils|pulseaudio-utils|pulseaudio-utils|pulseaudio-utils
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
run|ffmpeg|media-video/ffmpeg|ffmpeg|ffmpeg-free|ffmpeg|ffmpeg|ffmpeg|ffmpeg
run|xorriso|dev-libs/libisoburn|libisoburn|xorriso|xorriso|xorriso|xorriso|xorriso
run|gnome-keyring-daemon|gnome-base/gnome-keyring|gnome-keyring|gnome-keyring|gnome-keyring|gnome-keyring|gnome-keyring|gnome-keyring
run|lspci|sys-apps/pciutils|pciutils|pciutils|pciutils|pciutils|pciutils|pciutils
run|lsblk|sys-apps/util-linux|util-linux|util-linux|util-linux|util-linux|util-linux-systemd|lsblk
run|sfdisk|sys-apps/util-linux|util-linux|util-linux|util-linux|fdisk|util-linux|sfdisk
run|mkfs.ext4|sys-fs/e2fsprogs|e2fsprogs|e2fsprogs|e2fsprogs|e2fsprogs|e2fsprogs|e2fsprogs-extra
run|mkfs.vfat|sys-fs/dosfstools|dosfstools|dosfstools|dosfstools|dosfstools|dosfstools|dosfstools
run|ntfsresize|sys-fs/ntfs3g|ntfs-3g|ntfsprogs|ntfs-3g|ntfs-3g|ntfsprogs|ntfs-3g-progs
run|mkfs.exfat|sys-fs/exfatprogs|exfatprogs|exfatprogs|exfatprogs|exfatprogs|exfatprogs|exfatprogs
run|wimlib-imagex|app-arch/wimlib|wimlib|wimlib-utils|wimlib|wimtools|wimtools|wimlib
run|7z|app-arch/7zip|7zip|7zip|7zip|7zip|7zip|7zip
run|wrestool|media-gfx/icoutils|icoutils|icoutils|icoutils|icoutils|icoutils|icoutils
py|PIL|dev-python/pillow|python-pillow|python3-pillow|python3-Pillow|python3-pil|python313-Pillow|py3-pillow
run|loginctl|sys-auth/elogind|systemd or elogind|systemd|elogind|systemd|systemd|elogind util-linux-login
'
col() { echo "$1" | cut -d'|' -f"$COL"; }
MISSING=""; NREQ=0
# the 3D driver of the graphics card is a package of its own in some distributions (Void, Alpine): without it nothing is drawn
gpu_driver() { for f in /usr/lib*/dri/*_dri.so /usr/lib/*/dri/*_dri.so /usr/lib*/gbm/*.so /usr/lib/*/gbm/*.so /run/opengl-driver/lib/gbm/*.so; do [ -e "$f" ] && return 0; done; return 1; }
have() { if [ "$2" = gpu-driver ]; then gpu_driver; elif [ "$1" = py ]; then python3 -c "import $2" 2>/dev/null; elif [ "$1" = hdr ]; then [ -e "/usr/include/$2" ]; else command -v "$2" >/dev/null 2>&1 && ! busybox "$2"; fi; }
# BusyBox answers to many names with less in it (its lsblk knows no options, and Disk Management stays empty): not the real one
busybox() { case $(readlink -f "$(command -v "$1")" 2>/dev/null) in */busybox|*/busybox.static|*/toybox) return 0 ;; esac; return 1; }
say_row() { printf '  %-9s %-22s %s\n' "$1" "$2" "$3"; }

if [ "$BUILD" = 1 ]; then
	printf 'Build libraries (pkg-config):\n'
	echo "$TABLE" | grep '^lib|' | while IFS='|' read -r k n g a f v d s; do
		if pkg-config --exists "$n" 2>/dev/null; then say_row ok "$n" "$(pkg-config --modversion "$n")"; else say_row MISSING "$n" "package: $(col "$k|$n|$g|$a|$f|$v|$d|$s")"; fi
	done
	echo "$TABLE" | grep '^hdr|' | while IFS='|' read -r k n g a f v d s; do
		have hdr "$n" && say_row ok "$n" "" || say_row MISSING "$n" "package: $(col "$k|$n|$g|$a|$f|$v|$d|$s")"; done
	echo "$TABLE" | grep '^tool|' | while IFS='|' read -r k n g a f v d s; do
		command -v "$n" >/dev/null 2>&1 && say_row ok "$n" "" || say_row MISSING "$n" "package: $(col "$k|$n|$g|$a|$f|$v|$d|$s")"; done
	pkg-config --exists wlroots-0.20 scenefx-0.5 2>/dev/null || { echo; echo 'If your distribution has no wlroots 0.20 or scenefx 0.5, tools/build-deps-from-source.sh builds them (--install does it for you).'; }
	echo
fi

printf 'Programs Wayhorn starts (! = needed for something basic, the rest are optional):\n'
echo "$TABLE" | grep -E '^(run|py)' | while IFS='|' read -r k n g a f v d s; do
	need=; [ "$k" = 'run!' ] && need='!'
	if have "$k" "$n"; then say_row ok "$n" ""; else say_row "MISSING$need" "$n" "package: $(col "$k|$n|$g|$a|$f|$v|$d|$s")"; fi
done
echo

printf 'System:\n'
[ -n "$XDG_RUNTIME_DIR" ] && say_row ok XDG_RUNTIME_DIR "$XDG_RUNTIME_DIR" || say_row warn XDG_RUNTIME_DIR "not set (run from a login manager, or via tools/wayhorn-session.sh, which makes one)"
if command -v loginctl >/dev/null 2>&1 && loginctl show-session "${XDG_SESSION_ID:-auto}" >/dev/null 2>&1; then say_row ok "seat (logind)" "session found"
elif pgrep -x seatd >/dev/null 2>&1; then say_row ok "seat (seatd)" "running"
else say_row warn "seat" "neither logind/elogind nor seatd found: the compositor cannot open the screen and input devices (install seatd or elogind and start it)"; fi
SVC=$(sh "$ROOT/tools/wayhorn-services.sh") || echo "$SVC" | while read -r l; do say_row warn services "$l"; done
[ -d /run/udev/data ] && say_row ok udev "running" || say_row warn udev "not running: the compositor finds no keyboard, mouse or screen without it$( [ $D = alpine ] && echo " (as root: setup-devd udev && rc-update -u)" )"
for g in video input seat; do
	getent group "$g" >/dev/null 2>&1 || continue
	id -nG | tr ' ' '\n' | grep -qx "$g" && say_row ok "group $g" "you are in it" || say_row note "group $g" "you are not in it (needed for $( [ $g = video ] && echo 'the backlight with some setups' || { [ $g = input ] && echo 'input devices without logind' || echo 'seatd'; } ): sudo usermod -aG $g \$USER)"
done
if ls /sys/class/bluetooth/hci* >/dev/null 2>&1; then
	pgrep -x bluetoothd >/dev/null 2>&1 && say_row ok Bluetooth "adapter and service found" || say_row warn Bluetooth "there is an adapter, but its service does not run (systemd: systemctl enable --now bluetooth; OpenRC: rc-update add bluetooth default && rc-service bluetooth start; runit: ln -s /etc/sv/bluetoothd /var/service/)"
	if command -v rfkill >/dev/null 2>&1 && rfkill list bluetooth 2>/dev/null | grep -q "blocked: yes"; then say_row warn Bluetooth "switched off by airplane mode or a hardware switch (rfkill unblock bluetooth)"; fi
fi
pgrep -x NetworkManager >/dev/null 2>&1 && say_row ok NetworkManager running || say_row note NetworkManager "not running (the network flyout needs it)"
[ -e /etc/pam.d/login ] || [ -e /etc/pam.d/system-auth ] || [ -e /usr/lib/pam.d/login ] || [ -e /usr/lib/pam.d/system-auth ] || say_row warn "PAM" "no login or system-auth service in /etc/pam.d: the lock screen needs one (or create /etc/pam.d/wayhorn)"
fc-match "Segoe UI" 2>/dev/null | grep -qi segoe && say_row ok "font Segoe UI" "" || say_row note "font Segoe UI" "not installed: a substitute is used (tools/setup-assets.sh extracts it from your Vista image)"
[ -d "$ROOT/local-assets/wayhorn" ] && say_row ok "artwork" "$ROOT/local-assets/wayhorn" || say_row note "artwork" "local-assets/wayhorn missing: tools/setup-assets.sh /path/to/vista.iso (see docs/assets.md)"

# ---- does it work together? (tools/wayhorn-health.sh)
HEALTH=$(sh "$ROOT/tools/wayhorn-health.sh" 2>/dev/null)
echo "$HEALTH" | while IFS='|' read -r k n m _; do case $k in problem) say_row PROBLEM "$n" "$m" ;; ok|note) say_row "$k" "$n" "$m" ;; esac; done
problems() {
	[ -n "$(echo "$HEALTH" | grep '^problem|')" ] || return 0
	echo; echo "Problems found, and how to put them right:"
	echo "$HEALTH" | grep '^problem|' | while IFS='|' read -r _ n m f; do printf '  * %s: %s\n      -> %s\n' "$n" "$m" "$f"; done
}
if [ $MODE = repair ]; then
	problems
	if echo "$HEALTH" | grep -q '^problem|sound|'; then echo; echo "Restarting the sound..."; sh "$ROOT/tools/wayhorn-health.sh" --repair; else echo; echo "The sound is all right: nothing to restart."; fi
	exit 0
fi

# ---- the packages ----
[ "$COL" != 0 ] || { problems; echo; echo "This distribution is not one I know: install the packages named in the table above with its package manager."; exit 0; }
# is there a package of this name? One wrong name makes most package managers refuse the whole list, so each is asked for first
avail() {
	case $D in
	gentoo) n=${1%%:*}; for r in /var/db/repos/*/"$n"; do [ -d "$r" ] && return 0; done; return 1 ;;
	arch) pacman -Si "$1" >/dev/null 2>&1 || pacman -Sg "$1" >/dev/null 2>&1 ;;
	fedora) [ -n "$(dnf -q repoquery --whatprovides "$1" 2>/dev/null | head -1)" ] ;;
	void) xbps-query -R "$1" >/dev/null 2>&1 ;;
	debian) apt-cache show "$1" >/dev/null 2>&1 ;;
	suse) zypper -q --no-refresh search --provides --match-exact "$1" >/dev/null 2>&1 ;;
	alpine) [ -n "$(apk search -qe "$1" 2>/dev/null)" ] ;;
	esac
}
# the packages missing for these kinds of rows, one a line. Fedora and openSUSE can be asked for a library by its pkg-config name
missing_pk() {
	echo "$TABLE" | grep -E "^($1)\|" | while IFS='|' read -r k n g a f v d s; do
		case $k in
		lib|src) pkg-config --exists "$n" 2>/dev/null && continue; case $D in fedora|suse) echo "pkgconfig($n)"; continue ;; esac ;;
		*) have "$k" "$n" && continue ;; esac
		col "$k|$n|$g|$a|$f|$v|$d|$s" | tr ' ' '\n'
	done | grep -v -E '^-?$' | sort -u
}
KINDS='run!|run|py'; [ "$BUILD" = 1 ] && KINDS="lib|hdr|tool|$KINDS"
PK=$(missing_pk "$KINDS")
packaged() { [ -n "$PK" ] || return 0; echo "$PK" | while read -r p; do avail "$p" && echo "$p"; done; }
needs_source() { [ "$BUILD" = 1 ] && ! pkg-config --exists wlroots-0.20 scenefx-0.5 2>/dev/null; }

if [ "$MODE" != install ]; then
	if [ -n "$PK" ] || needs_source; then echo; echo "Missing packages on $D:"; echo "$PK" | tr '\n' ' ' | fold -s -w 110 | sed 's/^/  /'; echo; echo; echo "Install them all: tools/wayhorn-doctor.sh --install"
	else echo; echo "Nothing is missing."; fi
	problems
	exit 0
fi

ask() { [ $YES = 1 ] && return 0; printf '%s [y/N] ' "$1"; read -r yn || yn=n; case $yn in y|Y|yes|s|S|si) return 0 ;; *) return 1 ;; esac; }
install_pk() { # all at once; if that fails, one at a time, so that one bad package does not stop the others
	[ -n "$1" ] || return 0
	# shellcheck disable=SC2086
	if [ $YES = 1 ]; then case $D in gentoo) INST="emerge -v --getbinpkg --usepkg" ;; arch) INST="$INST --noconfirm" ;; suse) INST="zypper -n install" ;; alpine) ;; *) INST="$INST -y" ;; esac; fi
	# shellcheck disable=SC2086
	$SU $INST $1 && return 0
	echo; echo "That did not work for all of them: trying one at a time."
	for p in $1; do $SU $INST "$p" || echo "  could not install $p"; done
}
if [ -n "$PK" ] || needs_source; then
	[ -z "$SU" ] || command -v "$SU" >/dev/null 2>&1 || { echo "Neither sudo nor doas is here: run this script once as root."; exit 1; }
	case $D in     # the list of packages has to be there before a name can be looked up in it
	debian) $SU apt-get update -qq || true ;; void) $SU xbps-install -S >/dev/null || true ;; alpine) $SU apk update -q || true ;; suse) $SU zypper -q refresh || true ;;
	arch) pacman -Si bash >/dev/null 2>&1 || echo "pacman has no package lists yet: run 'pacman -Syu' first." ;; esac
	if [ $D = gentoo ] && [ ! -d /var/db/repos/guru ]; then
		echo; echo "scenefx is in Gentoo's GURU overlay, which is not enabled here: eselect repository enable guru && emaint sync -r guru"; fi
	OK=$(packaged)
	# wlroots or scenefx not in the distribution, or too old there: what they are built from comes too
	SRC=0
	if needs_source; then
		for l in wlroots-0.20 scenefx-0.5; do
			pkg-config --exists $l 2>/dev/null && continue
			row=$(echo "$TABLE" | grep "^lib|$l|"); p=$(col "$row"); case $D in fedora|suse) p="pkgconfig($l)" ;; esac
			echo "$OK" | grep -qxF -- "$p" || SRC=1
		done
	fi
	if [ $SRC = 1 ]; then S=$(missing_pk 'src|srctool'); OK=$(printf '%s\n%s\n' "$OK" "$(echo "$S" | while read -r p; do [ -n "$p" ] && avail "$p" && echo "$p"; done)" | sed '/^$/d' | sort -u); fi
	if [ -n "$OK" ]; then
		echo; echo "To install:"; echo "$OK" | tr '\n' ' ' | fold -s -w 110 | sed 's/^/  /'; echo
		ask "Install them with '$SU $INST'?" && install_pk "$(echo "$OK" | tr '\n' ' ')"
	fi
	if [ $SRC = 1 ] && needs_source; then
		echo; echo "$D has no wlroots 0.20 / scenefx 0.5 that fits: they can be built from source, into $WAYHORN_DEPS (some minutes)."
		ask "Build them now?" && { sh "$ROOT/tools/build-deps-from-source.sh" || echo "The build stopped: see above."; . "$ROOT/tools/deps-env.sh"; }
	fi
fi

# ---- the packages are there: their services too ----
if ! sh "$ROOT/tools/wayhorn-services.sh"; then
	ask "Turn on these services now?" && sh "$ROOT/tools/wayhorn-services.sh" --enable
fi

# ---- what is still missing, after all that ----
hash -r 2>/dev/null
left() { echo "$TABLE" | grep -E "^($1)\|" | while IFS='|' read -r k n rest; do
	case $k in lib) pkg-config --exists "$n" 2>/dev/null || printf '%s ' "$n" ;; *) have "$k" "$n" || printf '%s ' "$n" ;; esac; done; }
echo
[ "$BUILD" = 1 ] && REQ=$(left 'lib|hdr|tool|run!') || REQ=$(left 'run!'); OPT=$(left 'run|py')
[ -z "$OPT" ] || echo "Optional, not installed (your distribution has no package of that name, or you said no): $OPT"
HEALTH=$(sh "$ROOT/tools/wayhorn-health.sh" 2>/dev/null); problems
if [ -n "$REQ" ]; then echo "STILL MISSING, and needed: $REQ"; exit 1; fi
echo "Everything Wayhorn needs is here. Next: tools/setup-assets.sh /path/to/vista.iso, then tools/install.sh"
