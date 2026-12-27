#!/bin/sh
# The Wayhorn Aero look (Vista / Frutiger Aero) for other programs:
#
#   tools/app-themes.sh ytmusic|gimp|qbittorrent|all          put it on
#   tools/app-themes.sh --undo ytmusic|gimp|qbittorrent|all   back to what you had
#
#   ytmusic   YouTube Music, the desktop app (th-ch/youtube-music): its list of custom CSS files
#   gimp      GIMP 3, installed or Flatpak: a theme of its own; the panels' layout (PhotoGimp's too) is not touched. A personal
#             gimp.css is set aside, for GIMP reads it last and it would cover the theme
#   qbittorrent  qBittorrent 5: a dark theme, Vista's black glass
#
# What it changes is kept beside it as *.before-wayhorn. Close the program first: they all write their settings when they close.
set -eu
HERE=$(cd "$(dirname "$0")/.." && pwd)
CONF=${XDG_CONFIG_HOME:-$HOME/.config}
UNDO=
[ "${1:-}" != --undo ] || { UNDO=1; shift; }
command -v python3 >/dev/null 2>&1 || { echo "missing: python3" >&2; exit 1; }

# keep FILE: a copy of it as it was, once
keep() { [ -e "$1.before-wayhorn" ] || cp -p "$1" "$1.before-wayhorn"; }
closed() { ! pgrep -u "$(id -u)" -f "$1" >/dev/null 2>&1 || { echo "$2 is running: close it, then run this again" >&2; return 1; }; }

ytmusic() {
	D="$CONF/YouTube Music"; J=$D/config.json; CSS=$D/wayhorn-aero.css
	[ -f "$J" ] || { echo "YouTube Music: no settings in $D (start it once)" >&2; return 1; }
	closed '[y]outube-music/youtube-music' "YouTube Music" || return 1
	if [ -z "$UNDO" ]; then keep "$J"; cp "$HERE/shell/ytmusic/wayhorn-aero.css" "$CSS"; fi
	python3 - "$J" "$CSS" "$UNDO" <<'PY'
import json, os, sys
path, css, undo = sys.argv[1:4]
c = json.load(open(path)); o = c.setdefault('options', {})
if undo:                                     # only the list of themes goes back: other settings may have changed since
    old = json.load(open(path + '.before-wayhorn')) if os.path.exists(path + '.before-wayhorn') else {}
    o['themes'] = [t for t in old.get('options', {}).get('themes', []) if t != css]
else:
    o['themes'] = [css]
tmp = path + '.new'
with open(tmp, 'w') as f: json.dump(c, f, indent='\t', ensure_ascii=False)
os.replace(tmp, path)
PY
	[ -z "$UNDO" ] || rm -f "$J.before-wayhorn" "$CSS"
	if [ -n "$UNDO" ]; then echo "YouTube Music: your own look again"; else echo "YouTube Music: Wayhorn Aero"; fi
}

gimp() {
	G=$(ls -d "$CONF"/GIMP/3.* 2>/dev/null | sort -V | tail -1)
	[ -n "$G" ] && [ -f "$G/gimprc" ] || { echo "GIMP 3: no settings in $CONF/GIMP (start it once)" >&2; return 1; }
	closed '(^|/)[g]imp(-3[.0-9]*)?( |$)' GIMP || return 1
	T="$G/themes/Wayhorn Aero"
	if [ -n "$UNDO" ]; then
		old=$(sed -n '/^(theme /p' "$G/gimprc.before-wayhorn" 2>/dev/null | head -1)
	else
		old='(theme "Wayhorn Aero")'
		base=
		for d in /usr/share/gimp/3.0 /usr/local/share/gimp/3.0; do [ ! -d "$d/themes/Default" ] || base=$d; done
		# the Flatpak one sees its own files under /app, and it is the one in use when there is no other
		[ -n "$base" ] || base=/app/share/gimp/3.0
		mkdir -p "$T"; sed "s|@BASE@|file://$base/themes/Default|g" "$HERE/shell/gimp/gimp.css.in" > "$T/gimp.css"
		keep "$G/gimprc"
		[ ! -f "$G/gimp.css" ] || [ -e "$G/gimp.css.before-wayhorn" ] || mv "$G/gimp.css" "$G/gimp.css.before-wayhorn"
	fi
	python3 - "$G/gimprc" "$old" <<'PY'
import os, re, sys
path, line = sys.argv[1:3]
s = open(path).read(); s, n = re.subn(r'^\(theme "[^"\n]*"\)\n?', lambda m: line + '\n' if line else '', s, flags=re.M)
if not n and line: s = s.rstrip('\n') + '\n' + line + '\n'
tmp = path + '.new'; open(tmp, 'w').write(s); os.replace(tmp, path)
PY
	if [ -n "$UNDO" ]; then
		[ ! -f "$G/gimp.css.before-wayhorn" ] || mv "$G/gimp.css.before-wayhorn" "$G/gimp.css"
		rm -f "$G/gimprc.before-wayhorn" "$T/gimp.css"; rmdir "$T" 2>/dev/null || true
		echo "GIMP: your own look again"
	else echo "GIMP: Wayhorn Aero"; fi
}

qbittorrent() {
	Q="$CONF/qBittorrent"; F=$Q/qBittorrent.conf; T=$Q/wayhorn-dark
	[ -f "$F" ] || { echo "qBittorrent: no settings in $Q (start it once)" >&2; return 1; }
	closed '(^|/)[q]bittorrent( |$)' qBittorrent || return 1
	if [ -z "$UNDO" ]; then
		keep "$F"; mkdir -p "$T/ui"
		cp "$HERE/shell/qbittorrent/config.json" "$HERE/shell/qbittorrent/stylesheet.qss" "$T/"; cp "$HERE"/shell/qbittorrent/ui/*.svg "$T/ui/"
	fi
	python3 - "$F" "$T/config.json" "$UNDO" <<'PY'
import os, sys
path, theme, undo = sys.argv[1:4]
KEYS = ('General\\CustomUIThemePath', 'General\\UseCustomUITheme')
def lines(p): return open(p, encoding='utf-8').read().split('\n') if os.path.exists(p) else []
if undo:                                     # only these two settings go back: others may have changed since
    want = [l for l in lines(path + '.before-wayhorn') if l.split('=')[0] in KEYS]
else: want = [KEYS[0] + '=' + theme, KEYS[1] + '=true']
out = [l for l in lines(path) if l.split('=')[0] not in KEYS]
if '[Preferences]' not in out: out = [l for l in out if l] + ['', '[Preferences]', '']
i = out.index('[Preferences]') + 1; out[i:i] = want
tmp = path + '.new'
with open(tmp, 'w', encoding='utf-8') as f: f.write('\n'.join(out))
os.chmod(tmp, os.stat(path).st_mode & 0o777); os.replace(tmp, path)
PY
	if [ -n "$UNDO" ]; then
		rm -f "$F.before-wayhorn" "$T/config.json" "$T/stylesheet.qss" "$T"/ui/*.svg; rmdir "$T/ui" "$T" 2>/dev/null || true
		echo "qBittorrent: your own look again"
	else echo "qBittorrent: Wayhorn Dark"; fi
}

case ${1:-} in
	ytmusic) ytmusic ;;
	gimp) gimp ;;
	qbittorrent) qbittorrent ;;
	all) r=0; ytmusic || r=1; gimp || r=1; qbittorrent || r=1; exit $r ;;
	*) sed -n '2,14p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 2 ;;
esac
