#!/bin/sh
# The two small icons of the Personalization window, with real transparency, from your own Vista install.wim:
#   themecpl.dll group 1   the Personalization icon shown in the address bar        -> personalize/cp16.png
#   imageres.dll group 78  the UAC shield beside "Adjust font size (DPI)"            -> personalize/shield16.png
# Private use only; local-assets/ is gitignored.   needs: wimlib-imagex, icoutils
set -e
# a relative path on the command line is relative to where you started the script: resolve it before moving to the project root
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}; IDX=${2:-4}
W=local-assets/.work/pers-icons; OUT=local-assets/wayhorn/personalize
mkdir -p "$W" "$OUT"
wimlib-imagex extract "$WIM" "$IDX" /Windows/System32/themecpl.dll /Windows/System32/imageres.dll --dest-dir="$W" --no-acls >/dev/null 2>&1
pick() {   # file group outname
	rm -rf "$W/px"; mkdir "$W/px"; wrestool -x --type=14 --name="$2" -o "$W/px/g.ico" "$1" 2>/dev/null
	icotool -x -o "$W/px" "$W/px/g.ico" 2>/dev/null || true
	f=$(ls "$W/px"/*_16x16x32.png | head -1); cp "$f" "$OUT/$3.png"
}
pick "$W/themecpl.dll" 1 cp16
pick "$W/imageres.dll" 78 shield16
echo "personalize icons in $OUT"
