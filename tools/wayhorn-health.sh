#!/bin/sh
# wayhorn-health: not what is installed (wayhorn-doctor.sh does that) but whether it works together: the sound answers and is there once, the
# graphics card draws, one login screen, one elogind, a sane runtime directory, installed programs that find their libraries.
#
#   tools/wayhorn-health.sh            one line each: "ok|what|details", "note|...", "problem|what|details|how to put it right"
#   tools/wayhorn-health.sh --repair   the sound: stops it and starts each part once. The rest needs the administrator: the commands are shown
#
# It changes nothing without --repair. wayhorn-doctor.sh runs it.
R=${WAYHORN_TEST_ROOT:-}        # tests: another root directory for /etc, /var, /sys, /dev and /proc/cmdline
U=$(id -u)
ok() { printf 'ok|%s|%s\n' "$1" "$2"; }
note() { printf 'note|%s|%s\n' "$1" "$2"; }
bad() { printf 'problem|%s|%s|%s\n' "$1" "$2" "$3"; }
mine() { pgrep -u "$U" -x "$1" 2>/dev/null; }
count() { mine "$1" | grep -c .; }
# PipeWire may run more than once on purpose, each with its own configuration (-c): only the plain ones are counted
plain() { n=0; for p in $(mine "$1"); do tr '\0' '\n' <"/proc/$p/cmdline" 2>/dev/null | grep -qE '^(-c|-p|--config|--profile)' || n=$((n + 1)); done; echo $n; }
limited() { if command -v timeout >/dev/null 2>&1; then timeout "$@"; else shift; "$@"; fi; }
answers() { LC_ALL=C limited 6 pactl info 2>/dev/null | grep -q '^Server Name'; }

if [ "$1" = --repair ]; then
	[ "$U" != 0 ] || { echo "Run it as your user, not as root: the sound is the user's."; exit 1; }
	if [ -z "$R" ] && command -v gentoo-pipewire-launcher >/dev/null 2>&1; then (setsid gentoo-pipewire-launcher restart >/dev/null 2>&1 </dev/null &)
	elif [ -z "$R" ] && command -v systemctl >/dev/null 2>&1 && systemctl --user is-enabled pipewire.socket >/dev/null 2>&1; then systemctl --user restart pipewire pipewire-pulse wireplumber
	else
		for p in pipewire-pulse wireplumber pipewire; do pkill -u "$U" -x $p; done; sleep 1.5
		for p in wireplumber pipewire; do [ "$(count $p)" = 0 ] || pkill -9 -u "$U" -x $p; done
		(setsid pipewire >/dev/null 2>&1 </dev/null &); sleep 4          # its configuration may start the other two (Void)
		for p in wireplumber pipewire-pulse; do [ "$(count $p)" != 0 ] || (setsid $p >/dev/null 2>&1 </dev/null &); done
	fi
	sleep 3; if answers; then echo "The sound answers again. Close and open the programs that were playing."; exit 0; fi
	echo "The sound still does not answer."; exit 1
fi

# ---- sound ----
if [ "$U" != 0 ]; then
	nw=$(plain wireplumber); np=$(plain pipewire); nu=$(plain pipewire-pulse); fix="tools/wayhorn-doctor.sh --repair (now); update Wayhorn, so that it does not come back"
	[ "$nw" -le 1 ] || bad sound "WirePlumber runs $nw times: they block each other, and videos (YouTube) do not start" "$fix"
	[ "$np" -le 1 ] || bad sound "PipeWire runs $np times" "$fix"
	[ "$nu" -le 1 ] || bad sound "pipewire-pulse runs $nu times" "$fix"
	if [ "$np" -ge 1 ] && [ "$(count wireplumber)" = 0 ]; then bad sound "PipeWire runs without WirePlumber: no sound device is opened" "tools/wayhorn-doctor.sh --repair"; fi
	if [ "$(count pulseaudio)" != 0 ] && [ "$np" -ge 1 ]; then bad sound "PulseAudio and PipeWire run together" "remove pulseaudio, or stop it: pulseaudio -k; systemctl --user mask pulseaudio.socket (systemd)"; fi
	if [ "$np" -ge 1 ] || [ "$(count pulseaudio)" != 0 ]; then
		if ! command -v pactl >/dev/null 2>&1; then note sound "pactl is missing: I cannot ask the sound server whether it answers"
		elif answers; then
			k=$(LC_ALL=C limited 6 pactl get-default-sink 2>/dev/null)
			case $k in ''|auto_null|@DEFAULT_SINK@) bad sound "the sound server runs but has no output device" "wpctl status shows what it sees; if it is empty: is your user in the group audio, is the sound card's firmware installed (sof-firmware on recent laptops)?" ;; *) ok sound "answers, output: $(echo "$k" | sed 's/\([0-9A-Fa-f]\{2\}[_:]\)\{5\}[0-9A-Fa-f]\{2\}/(address)/')" ;; esac
		else bad sound "the sound server runs but does not answer: programs wait for it, and videos stay still" "tools/wayhorn-doctor.sh --repair"; fi
	else note sound "no sound server runs now (Wayhorn starts it with its session)"; fi
	if [ "$np" -ge 1 ] && ! pgrep -x rtkit-daemon >/dev/null 2>&1; then note rtkit "not running: under heavy load the sound may crackle (package rtkit)"; fi
fi

# ---- graphics ----
if [ -r "$R/proc/cmdline" ] && grep -qw nomodeset "$R/proc/cmdline"; then bad graphics "the kernel is started with nomodeset: no graphics driver, everything is drawn by the processor" "take nomodeset out of GRUB_CMDLINE_LINUX_DEFAULT in /etc/default/grub, make GRUB's configuration again, restart"; fi
set -- "$R"/dev/dri/card*; [ -e "$1" ] || bad graphics "no /dev/dri/card*: the kernel has no driver for the graphics card" "install its firmware (linux-firmware) and restart; NVIDIA: its own driver with modeset=1"
set -- "$R"/dev/dri/renderD*; if [ -e "$1" ]; then
	no=; for d in "$@"; do [ -r "$d" ] && [ -w "$d" ] || no="$no $d"; done
	[ -z "$no" ] && ok graphics "3D device usable" || bad graphics "your user may not open$no" "log in through the login screen (elogind gives the permission), or: usermod -aG video,render $(id -un)"
elif [ -e "$R/dev/dri" ]; then bad graphics "the card has no 3D device (/dev/dri/renderD*): everything is drawn by the processor" "install the card's firmware and Mesa's driver, restart"; fi
L=${XDG_STATE_HOME:-$HOME/.local/state}/wayhorn
if [ -r "$L/compositor.log" ] && grep -a 'GL renderer' "$L/compositor.log" | tail -1 | grep -qiE 'llvmpipe|softpipe|swrast'; then bad graphics "the last session was drawn by the processor (llvmpipe): slow and jerky" "install Mesa's driver for your card (Void: mesa-dri) and its firmware, then restart"; fi

# ---- one of each: login screen, elogind ----
dm=; for s in greetd sddm lightdm gdm gdm3 lxdm slim xdm ly emptty display-manager; do
	if [ -d "$R/etc/sv" ]; then [ -e "$R/var/service/$s" ] && dm="$dm $s"
	elif [ -d "$R/etc/runlevels" ]; then for l in default boot; do [ -e "$R/etc/runlevels/$l/$s" ] && dm="$dm $s"; done; fi; done
# shellcheck disable=SC2086
set -- $dm
[ $# -le 1 ] && { [ $# = 0 ] || ok "login screen" "$1"; } || bad "login screen" "more than one is turned on:$dm; they fight for the screen" "keep one. $([ -d "$R/etc/sv" ] && echo "The others: sudo rm /var/service/NAME" || echo "The others: sudo rc-update del NAME")"
if [ -r "$R/etc/greetd/config.toml" ] && [ -d "$R/var/service" ]; then
	v=$(sed -n 's/^[[:space:]]*vt[[:space:]]*=[[:space:]]*"\{0,1\}\([0-9]*\).*/\1/p' "$R/etc/greetd/config.toml" | head -1)
	if [ -n "$v" ] && [ -e "$R/var/service/agetty-tty$v" ]; then bad "login screen" "greetd and a text login share the console $v" "sudo rm /var/service/agetty-tty$v (or another vt in /etc/greetd/config.toml)"; fi
fi
n=$(pgrep -x 'elogind|elogind-daemon' 2>/dev/null | grep -c .)
[ "$n" -le 1 ] || bad elogind "it runs $n times: sessions get lost, and the screen may stay black" "with SDDM on Void leave elogind's own service off: sudo rm /var/service/elogind; then restart"

# ---- the session ----
if [ -n "$XDG_RUNTIME_DIR" ] && [ "$U" != 0 ]; then
	if [ ! -d "$XDG_RUNTIME_DIR" ]; then bad "session" "XDG_RUNTIME_DIR is $XDG_RUNTIME_DIR, which does not exist" "log out and in; if it stays, see elogind above"
	elif [ ! -O "$XDG_RUNTIME_DIR" ] || [ ! -w "$XDG_RUNTIME_DIR" ]; then bad "session" "$XDG_RUNTIME_DIR is not yours" "log out and in as your own user (not with su)"
	elif [ "$(df -P "$XDG_RUNTIME_DIR" 2>/dev/null | awk 'NR==2 {print $4}')" -lt 2048 ] 2>/dev/null; then bad "session" "$XDG_RUNTIME_DIR is full" "log out and in"; fi
	if [ -n "$WAYLAND_DISPLAY$DISPLAY" ] && [ -z "$DBUS_SESSION_BUS_ADDRESS" ] && [ ! -S "$XDG_RUNTIME_DIR/bus" ]; then bad "session" "no D-Bus session: notifications, passwords and removable disks do not work" "start Wayhorn from the login screen, or with wayhorn-session"; fi
fi
if [ "$(count wayhorn-compositor)" != 0 ]; then
	for p in dunst mako swaync xfce4-notifyd; do [ "$(count "$(printf %.15s $p)")" = 0 ] || bad notifications "$p runs too, and takes Wayhorn's notifications" "remove it, or stop it from starting by itself"; done
fi

# ---- what is installed ----
c=$(command -v wayhorn-compositor); if [ -n "$c" ]; then
	d=$(dirname "$c"); miss=
	for b in "$d"/wayhorn-* "$d"/../lib*/wayhorn/wayhorn-*; do
		[ -f "$b" ] && [ -x "$b" ] || continue
		m=$(ldd "$b" 2>/dev/null | awk '/not found/ {print $1}'); [ -z "$m" ] || miss=$(printf '%s\n%s' "$miss" "$m")
	done
	miss=$(printf '%s' "$miss" | sort -u | tr '\n' ' ' | sed 's/^ *//;s/ *$//')
	[ -z "$miss" ] && ok "installed programs" "they find their libraries" || bad "installed programs" "libraries not found: $miss (a system update replaced them)" "build Wayhorn again: rm -r build, tools/install.sh"
fi
r=0; for f in "$L"/crash-*.txt; do [ -e "$f" ] && [ -n "$(find "$f" -mtime -7 2>/dev/null)" ] && sed -n 2p "$f" | grep -qE '^/(usr|opt|nix)/' && r=$((r + 1)); done
[ $r = 0 ] || note crashes "$r in the last seven days: the reports are in $L (send the newest one with a bug report)"

# ---- room ----
for m in / "$HOME"; do
	f=$(df -Pk "$m" 2>/dev/null | awk 'NR==2 {print int($4/1024)}'); [ -n "$f" ] || continue
	[ "$f" -ge 1024 ] || { bad "disk space" "only $f MB free on $m" "make room: Disk Cleanup, Disk Map, or the package manager's old files"; break; }
done
exit 0
