#!/bin/sh
# The art of the Copy / Move / Delete box, from your own Vista install image: the header's vector films (shell32.dll, type FTR),
# the window icon, and the progress bar and round arrow of the Aero style. Written to local-assets/wayhorn/copybox/.
#   usage: tools/extract-copy-anim.sh [install.wim] [image-index]      needs: wimlib-imagex, icoutils (wrestool), Pillow
set -e
# a relative path on the command line is relative to where you started the script: resolve it before moving to the project root
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}; IDX=${2:-4}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
wimlib-imagex extract "$WIM" "$IDX" /Windows/System32/shell32.dll /Windows/Resources/Themes/Aero/aero.msstyles --dest-dir="$T" >/dev/null
python3 tools/extract-copy-anim.py "$T/shell32.dll" "$T/aero.msstyles" local-assets/wayhorn/copybox
echo "wrote local-assets/wayhorn/copybox/"
