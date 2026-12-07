#!/bin/sh
# The Ultimate Extras sound schemes (Glass and Pearl), from YOUR OWN copy of the Windows Ultimate Extras, into
# local-assets/win/Media/Schemes/Glass and .../Pearl, named as Windows installs them (UltSound.inf's CopyFiles sections).
# Personalization > Sounds then lists "Ultimate Extras Glass" and "Ultimate Extras Pearl".
#   usage: tools/extract-ultimate-sounds.sh <Ultimate Extras ISO | windowssoundschemes-*-setup.exe>      needs: 7z, python3
set -e
SRC=${1:?usage: $0 <Ultimate Extras ISO | windowssoundschemes-*-setup.exe>}
case $SRC in /*) ;; *) SRC=$PWD/$SRC ;; esac   # relative to where you started the script, not to the project root
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
case "$SRC" in
*.iso|*.ISO)
	7z e -y -o"$T" "$SRC" 'windowssoundschemes-*-setup.exe' -r >/dev/null
	EXE=$(ls "$T"/windowssoundschemes-*-setup.exe 2>/dev/null | head -1)
	[ -n "$EXE" ] || { echo "no windowssoundschemes-*-setup.exe in $SRC" >&2; exit 1; } ;;
*) EXE=$SRC ;;
esac
mkdir "$T/x"; 7z e -y -o"$T/x" "$EXE" >/dev/null                 # the self-extractor holds one cabinet ...
[ -f "$T/x/UltSound.inf" ] || { 7z e -y -o"$T/x" "$T/x/CABINET" >/dev/null 2>&1 || true; }
[ -f "$T/x/UltSound.inf" ] || { echo "UltSound.inf not found in $EXE" >&2; exit 1; }
python3 - "$T/x" local-assets/win/Media/Schemes <<'P'
import os, shutil, sys
src, out = sys.argv[1], sys.argv[2]
inf = open(os.path.join(src, 'UltSound.inf'), encoding='latin-1').read().replace('\r', '')
files = {f.lower(): f for f in os.listdir(src)}
n = 0
for scheme in ('Glass', 'Pearl'):                 # [CopyFiles.Glass]: "<name Windows gives it>,<file in the cabinet>"
    sec = inf.split('[CopyFiles.%s]' % scheme, 1)[1].split('\n[', 1)[0]
    os.makedirs(os.path.join(out, scheme), exist_ok=True)
    for line in sec.splitlines():
        if ',' not in line: continue
        dest, cab = [x.strip() for x in line.split(',', 1)]
        if cab.lower() in files:
            shutil.copyfile(os.path.join(src, files[cab.lower()]), os.path.join(out, scheme, dest)); n += 1
print('Ultimate Extras sounds: %d files in %s (Glass, Pearl)' % (n, out))
P
