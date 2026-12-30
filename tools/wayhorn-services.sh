#!/bin/sh
# wayhorn-services: the system services Wayhorn needs: D-Bus, polkit and elogind (or seatd where there is no logind). Installing their
# packages is not enough on every distribution: on Void (runit), Alpine and Gentoo somebody has to turn them on.
#
#   tools/wayhorn-services.sh           says what is off, and how to turn it on by hand (exit code 1 when something is)
#   tools/wayhorn-services.sh --enable  turns it on (asks for the password)
#
# setup.sh and wayhorn-doctor.sh --install run it. With systemd there is nothing to do: they start by themselves.
R=${WAYHORN_TEST_ROOT:-}        # tests: another root directory
if [ -z "$R" ] && [ -d /run/systemd/system ]; then exit 0
elif [ -d "$R/etc/sv" ] && [ -d "$R/var/service" ]; then INIT=runit
elif [ -d "$R/etc/init.d" ] && command -v rc-update >/dev/null 2>&1; then INIT=openrc
else exit 0; fi
SU=; [ "$(id -u)" -eq 0 ] || for s in sudo doas; do command -v $s >/dev/null 2>&1 && { SU=$s; break; }; done
[ -z "$R" ] || SU=
have() { [ $INIT = runit ] && [ -d "$R/etc/sv/$1" ] || { [ $INIT = openrc ] && [ -e "$R/etc/init.d/$1" ]; }; }
on() { if [ $INIT = runit ]; then [ -e "$R/var/service/$1" ] && [ ! -e "$R/etc/sv/$1/down" ]; else rc-update show 2>/dev/null | awk '{print $1}' | grep -qx "$1"; fi; }
cmd() { if [ $INIT = runit ] && [ -e "$R/var/service/$1" ]; then echo "rm $R/etc/sv/$1/down"; elif [ $INIT = runit ]; then echo "ln -s $R/etc/sv/$1 $R/var/service/"; else echo "rc-update add $1 default"; fi; }

# elogind wants D-Bus before it. Void calls polkit's service polkitd
want=dbus; for s in polkit polkitd; do have $s && { want="$want $s"; break; }; done
# On Void SDDM (KDE) wakes elogind through D-Bus. The service would be a second one: it mounts a new /run/user over the directory of the session
# just opened, which then is lost. So where elogind already runs without its service, or SDDM will wake it, it is left alone
woken() { [ $INIT = runit ] && ! on elogind && { on sddm || { [ -z "$R" ] && pgrep -x elogind >/dev/null 2>&1; }; }; }
if have elogind; then woken || want="$want elogind"; elif have seatd && ! command -v loginctl >/dev/null 2>&1; then want="$want seatd"; fi
off=; for s in $want; do have $s && ! on $s && off="$off $s"; done
grp=; case " $want " in *" seatd "*) for g in seat _seatd; do getent group $g >/dev/null || continue; id -nG | tr ' ' '\n' | grep -qx $g || grp=$g; break; done ;; esac
[ -n "$off$grp" ] || exit 0

if [ "$1" != --enable ]; then
	for s in $off; do echo "$s is installed but not turned on: ${SU:+$SU }$(cmd $s)"; done
	[ -z "$grp" ] || echo "you are not in the group $grp: ${SU:+$SU }usermod -aG $grp $(id -un)"
	exit 1
fi
r=0
for s in $off; do
	echo "   $s"
	# shellcheck disable=SC2046
	$SU $(cmd $s) || { r=1; continue; }
	if [ $INIT = openrc ]; then $SU rc-service $s start || r=1
	elif [ -z "$R" ]; then i=0; while [ $i -lt 8 ] && ! $SU sv check $s >/dev/null 2>&1; do sleep 1; i=$((i + 1)); done; fi     # runit looks every 5 seconds
done
if [ -n "$grp" ]; then if command -v usermod >/dev/null 2>&1; then $SU usermod -aG $grp "$(id -un)"; else $SU addgroup "$(id -un)" $grp; fi || r=1; fi
[ $r = 1 ] || echo "   Restart the computer now: the session you are in was opened without them."
exit $r
