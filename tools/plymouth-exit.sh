#!/bin/sh
# sudo tools/plymouth-exit.sh [THEME] : at restart and shut down Plymouth may take the screen before the machine is off, with a look
# of its own (PlymouthVista: always Vista's). This makes a script theme show Wayhorn's exit screen instead, in the look of your theme;
# with Vista's look, or without the picture, the theme does what it always did. Starting up is not touched. --undo takes it out.
set -eu
R=${ROOT:-}; undo=; T=
for a; do case $a in --undo) undo=1 ;; -*) sed -n '2,4s/^# //p' "$0"; exit 1 ;; *) T=$a ;; esac; done
[ -n "$R" ] || [ "$(id -u)" = 0 ] || { echo "run it with sudo" >&2; exit 1; }
[ -n "$T" ] || T=$(sed -n 's/^[[:space:]]*Theme=//p' "$R/etc/plymouth/plymouthd.conf" 2>/dev/null | tail -1)
D=$R/usr/share/plymouth/themes/$T; P=$D/$T.plymouth
[ -n "$T" ] && [ -f "$P" ] || { echo "Plymouth's theme was not found: give its name" >&2; exit 1; }
S=$(sed -n 's/^ScriptFile=//p' "$P" | tail -1); S=$R$S
I=$(sed -n 's/^ImageDir=//p' "$P" | tail -1); I=$R${I:-/usr/share/plymouth/themes/$T}          # the only folder the splash takes pictures from
[ -f "$S" ] && [ -d "$I" ] || { echo "$T is not a script theme: nothing to do" >&2; exit 1; }
t=$(mktemp); trap 'rm -f "$t"' EXIT
sed '/^# wayhorn-exit begin/,/^# wayhorn-exit end/d' "$S" > "$t"
if [ -n "$undo" ]; then cat "$t" > "$S"; rm -f "$I/wayhorn-exit.png"; rm -rf "$R/var/lib/wayhorn/exit"; echo "undone"; exit 0; fi
F=$(sed -n 's/^[[:space:]]*Plymouth\.SetDisplayNormalFunction[[:space:]]*(\([A-Za-z_0-9.]*\)).*/\1/p' "$t" | tail -1)
cat >> "$t" <<X
# wayhorn-exit begin (tools/plymouth-exit.sh)
fun WayhornStill() { }
fun WayhornNormal() {
	mode = Plymouth.GetMode();
	if (mode == "shutdown" || mode == "reboot") {
		picture = Image("wayhorn-exit.png");
		if (picture) {
			global.WayhornExit = Sprite(picture.Scale(Window.GetWidth(), Window.GetHeight()));
			global.WayhornExit.SetZ(100000);
			Plymouth.SetRefreshFunction(WayhornStill);
			return;
		}
	}
	${F:+$F();}
}
Plymouth.SetDisplayNormalFunction(WayhornNormal);
# wayhorn-exit end
X
me=${SUDO_USER:-root}
mkdir -p "$R/var/lib/wayhorn/exit"; [ -n "$R" ] || chown "$me" "$R/var/lib/wayhorn/exit"; chmod 755 "$R/var/lib/wayhorn/exit"
ln -sfn /var/lib/wayhorn/exit/screen.png "$I/wayhorn-exit.png"
cat "$t" > "$S"
echo "done: $T shows the exit screen of $me's Wayhorn theme, from the next log off, restart or shut down in Wayhorn on"
