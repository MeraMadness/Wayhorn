#!/bin/sh
# Make Vista's logon screen the one that greets you, through greetd (a small login daemon). For people who have no login manager or want
# to replace theirs. It takes effect at the next start of the computer; the session you are in is not touched.
#
#   sudo tools/setup-greetd.sh             set it up
#   sudo tools/setup-greetd.sh --undo      put everything back: your old login manager and greetd's own configuration
#   sudo tools/setup-greetd.sh --check     only say what it would do
#
# Install greetd first, with your distribution's package manager (the package is called greetd everywhere).
# If the logon screen cannot start (a graphics driver missing...), a plain text login appears instead, so you are not locked out.
set -eu
PREFIX=/usr/local; DO=set
for a in "$@"; do case $a in --undo) DO=undo ;; --check) DO=check ;; --which) DO=which ;; -h|--help) sed -n 2,11p "$0"; exit 0 ;; /*) PREFIX=$a ;; *) echo "unknown option: $a" >&2; exit 1 ;; esac; done
PATH=$PATH:/usr/sbin:/sbin:/usr/local/sbin
CONF=/etc/greetd/config.toml; SAVED=/etc/greetd/wayhorn-saved
die() { echo "$*" >&2; exit 1; }
case $DO in check|which) true ;; *) false ;; esac || [ "$(id -u)" -eq 0 ] || die "run this as root (sudo or doas)"

if [ -d /run/systemd/system ]; then INIT=systemd
elif command -v rc-update >/dev/null 2>&1; then INIT=openrc
elif [ -d /etc/runit ] && [ -d /etc/sv ]; then INIT=runit
else INIT=other; fi

# runit looks at /var/service every few seconds, so a link made or removed there acts at once: it would end the session you are in. A file
# called "down" in the service's directory is read only when its supervisor starts, which is what we want: from the next start on
sv_off() { [ ! -d "/etc/sv/$1" ] || touch "/etc/sv/$1/down"; }
sv_on() {
	if [ ! -e "/var/service/$1" ]; then
		touch "/etc/sv/$1/down"; ln -s "/etc/sv/$1" /var/service/
		i=0; while [ $i -lt 12 ] && ! sv status "/var/service/$1" 2>/dev/null | grep -qE '^(down|run):'; do sleep 1; i=$((i + 1)); done
	fi
	rm -f "/etc/sv/$1/down"
}

# ---- which login manager starts now ----
DMS='sddm|gdm|gdm3|lightdm|lxdm|slim|ly|xdm|emptty|lemurs|cosmic-greeter|plasmalogin'
old_dm() {
	case $INIT in
	systemd) l=$(readlink /etc/systemd/system/display-manager.service 2>/dev/null) && basename "$l" .service || true ;;
	openrc) if rc-update show default 2>/dev/null | grep -qw display-manager; then echo "display-manager:$(sed -n 's/^DISPLAYMANAGER="*\([^"]*\)"*.*/\1/p' /etc/conf.d/display-manager 2>/dev/null | tail -1)"
		else rc-update show default 2>/dev/null | awk '{print $1}' | grep -xE "$DMS" | head -1 || true; fi ;;
	runit) for s in /var/service/*; do [ -e "$s/down" ] || basename "$s"; done | grep -xE "$DMS" | head -1 || true ;;
	esac
}

if [ "$DO" = which ]; then old_dm; exit 0; fi         # only the name of the login manager in use (for setup.sh)

if [ "$DO" = undo ]; then
	[ -f $SAVED/dm ] || die "nothing to undo: $SAVED is not there"
	dm=$(cat $SAVED/dm)
	case $INIT in
	systemd) systemctl disable greetd >/dev/null 2>&1 || true; [ -z "$dm" ] || [ "$dm" = greetd ] || systemctl enable --force "$dm" ;;
	openrc) if grep -q "Wayhorn's tools" /etc/init.d/wayhorn-plymouth-quit 2>/dev/null; then rc-update del wayhorn-plymouth-quit default || true; rm -f /etc/init.d/wayhorn-plymouth-quit; fi
		case $dm in
		display-manager:*) sed -i "s/^DISPLAYMANAGER=.*/DISPLAYMANAGER=\"${dm#*:}\"/" /etc/conf.d/display-manager; rc-update show default | grep -qw display-manager || rc-update add display-manager default ;;
		*) if [ -f $SAVED/dmrc ]; then rc-update del display-manager default || true; else rc-update del greetd default 2>/dev/null || true; fi; [ -z "$dm" ] || rc-update add "$dm" default ;; esac ;;
	runit) sv_off greetd; [ ! -f $SAVED/elogind ] || sv_off elogind; [ -z "$dm" ] || sv_on "$dm" ;;
	esac
	if [ -f $SAVED/config.toml ]; then cp $SAVED/config.toml $CONF; else rm -f $CONF; fi
	rm -r $SAVED; echo "Undone. The next start uses: ${dm:-the text login}"; exit 0
fi

# ---- is everything here ----
[ -x "$PREFIX/bin/wayhorn-greeter-session" ] || die "Wayhorn is not installed in $PREFIX: run tools/install.sh first"
command -v greetd >/dev/null 2>&1 || die "greetd is not installed: install the package 'greetd', then run this again"
[ -e /etc/pam.d/greetd ] || [ -e /usr/lib/pam.d/greetd ] || echo "note: no PAM service called greetd; it falls back to 'login', which usually works"

# ---- who runs the logon screen, and on which terminal: what the package chose, if it says ----
get() { sed -n "s/^[[:space:]]*$1[[:space:]]*=[[:space:]]*\"*\([^\"#]*[^\"# ]\).*/\1/p" $2 2>/dev/null | head -1; }
SRC=; for f in $SAVED/config.toml $CONF /usr/etc/greetd/config.toml /usr/share/greetd/config.toml; do [ -f "$f" ] && { SRC=$f; break; }; done
U=; [ -z "$SRC" ] || U=$(get user "$SRC")
[ -n "$U" ] && getent passwd "$U" >/dev/null || { U=; for u in greetd greeter _greetd _greeter; do getent passwd $u >/dev/null && { U=$u; break; }; done; }
# the terminal has to be one where no text login waits, or the two fight over the keyboard
VT=
if [ $INIT = systemd ]; then VT=$(sed -n 's/^Conflicts=.*getty@tty\([0-9]*\).*/\1/p' /etc/systemd/system/greetd.service /usr/lib/systemd/system/greetd.service /lib/systemd/system/greetd.service 2>/dev/null | head -1); VT=${VT:-1}
else VT=7; fi
OLD=$(old_dm)
echo "Wayhorn's logon screen: user ${U:-greeter (to be created)}, terminal $VT, started by $INIT; now: ${OLD:-text login}"
[ "$DO" = check ] && exit 0

if [ -z "$U" ]; then
	U=greeter
	if command -v useradd >/dev/null 2>&1; then useradd -r -m -d /var/lib/greetd -s /sbin/nologin $U; else addgroup -S $U; adduser -S -D -h /var/lib/greetd -s /sbin/nologin -G $U $U; fi
fi
# without logind the screen and the keyboard are opened through groups
if ! command -v loginctl >/dev/null 2>&1; then
	for g in seat _seatd video input render; do
		getent group $g >/dev/null || continue
		if command -v usermod >/dev/null 2>&1; then usermod -aG $g "$U"; else addgroup "$U" $g; fi
	done
fi

if [ ! -d $SAVED ]; then      # the state before Wayhorn, kept once: running this twice must not lose it
	mkdir -p $SAVED; [ -f $CONF ] && cp $CONF $SAVED/config.toml; echo "$OLD" > $SAVED/dm
fi
mkdir -p /etc/greetd
cat > $CONF <<TOML
# Written by Wayhorn's tools/setup-greetd.sh. To go back: tools/setup-greetd.sh --undo
[terminal]
vt = $VT

[default_session]
command = "$PREFIX/bin/wayhorn-greeter-session"
user = "$U"
TOML

case $INIT in
systemd)
	[ -z "$OLD" ] || [ "$OLD" = greetd ] || systemctl disable "$OLD" >/dev/null 2>&1 || true
	systemctl enable --force greetd; systemctl set-default graphical.target >/dev/null 2>&1 || true ;;
openrc)
	if [ -x /etc/init.d/display-manager ] && grep -q 'greetd)' /etc/init.d/display-manager; then       # Gentoo: one service, a variable says which
		case $OLD in display-manager:*|"") ;; *) rc-update del "$OLD" default ;; esac
		: > $SAVED/dmrc
		if grep -q '^DISPLAYMANAGER=' /etc/conf.d/display-manager; then sed -i 's/^DISPLAYMANAGER=.*/DISPLAYMANAGER="greetd"/' /etc/conf.d/display-manager; else echo 'DISPLAYMANAGER="greetd"' >> /etc/conf.d/display-manager; fi
		sed -i 's/^CHECKVT=.*/CHECKVT=7/' /etc/conf.d/display-manager
		rc-update show default | grep -qw display-manager || rc-update add display-manager default
	else
		[ -e /etc/init.d/greetd ] || die "there is no OpenRC service for greetd: install its package (Alpine: greetd-openrc)"
		[ -z "$OLD" ] || rc-update del "$OLD" default
		rc-update show default | grep -qw greetd || rc-update add greetd default
	fi
	# a boot splash still on the screen would keep the logon screen from starting; systemd's units see to that by themselves
	if command -v plymouth >/dev/null 2>&1; then
		cat > /etc/init.d/wayhorn-plymouth-quit <<'RC'
#!/sbin/openrc-run
# Written by Wayhorn's tools/setup-greetd.sh (--undo removes it): the boot splash ends before the logon screen starts
description="Ends the Plymouth boot splash before greetd starts"
depend() {
	need localmount
	after bootmisc consolefont modules netmount dbus elogind
	before display-manager greetd
}
start() {
	ebegin "Ending the boot splash"
	# not --retain-splash: that leaves terminal 1 in graphics mode, and then the kernel refuses the switch to the logon screen's terminal
	if plymouth --ping 2>/dev/null; then timeout 10 plymouth quit; fi
	# to be sure, terminal 1 back in text mode (KDSETMODE, KD_TEXT)
	python3 -c 'import fcntl, os; fcntl.ioctl(os.open("/dev/tty1", os.O_RDWR | os.O_NOCTTY), 0x4B3A, 0)' 2>/dev/null ||
		perl -e 'open(my $t, "+<", "/dev/tty1") and ioctl($t, 0x4B3A, 0)' 2>/dev/null
	eend 0
}
RC
		chmod 755 /etc/init.d/wayhorn-plymouth-quit; rc-update show default | grep -qw wayhorn-plymouth-quit || rc-update add wayhorn-plymouth-quit default
	fi ;;
runit)
	[ -d /etc/sv/greetd ] || die "there is no runit service for greetd (/etc/sv/greetd)"
	[ -z "$OLD" ] || sv_off "$OLD"
	# SDDM wakes elogind by itself, greetd needs it as a service
	if [ -d /etc/sv/elogind ] && { [ ! -e /var/service/elogind ] || [ -e /etc/sv/elogind/down ]; }; then sv_on elogind; : > $SAVED/elogind; fi
	sv_on greetd ;;
*) echo "I do not know this init system: make it start 'greetd' yourself." ;;
esac
echo "Done: restart the computer to see it. To go back: sudo tools/setup-greetd.sh --undo"
