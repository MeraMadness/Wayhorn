#!/bin/sh
# Build local-assets/ (the artwork the shell draws with) from YOUR OWN Windows Vista install media.
#
#   tools/setup-assets.sh /path/to/vista.iso|install.wim [image-index] [ie9]  (index 4 = Ultimate, the default)
#       ie9: optional, for Internet Explorer's look (shell/ie9): IE9's installer for Vista (IE9-WindowsVista-*.exe) or
#       its ieframe.dll; IE9 is not in Vista's image
#   tools/setup-assets.sh --check                                          only report what is missing
#
# local-assets/ is private: it holds Microsoft's artwork, so it is git-ignored and must never be published.
# needs: wimlib-imagex (wimlib), 7z (only for an ISO), icoutils (wrestool, icotool), python3 with Pillow
#
# What it does, in order: raw files from the image (themes, cursors, fonts, wallpapers, the big DLLs), then one extract-*.sh per
# program (Photo Gallery, Media Player, Sidebar, Snipping Tool, DVD Maker, Games, logon screens, icons), then a check against
# tools/assets-manifest.txt. The pictures Vista does not hold as one file are put together from its pieces, and the vector skins
# of the Start menu, taskbar, clock and volume are downloaded from the vistathemeplasma project (tools/compose-assets.py).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)

[ "${1:-}" = "--check" ] && exec sh "$HERE/check-assets.sh"
SRC=${1:?usage: $0 vista.iso|install.wim [image-index] [ie9-installer.exe|ieframe.dll]   |   $0 --check}
case $SRC in /*) ;; *) SRC=$PWD/$SRC ;; esac   # relative to where you started the script, not to the project root
IDX=${2:-4}
IE9=${3:-}
case $IE9 in ''|/*) ;; *) IE9=$PWD/$IE9 ;; esac
cd "$HERE/.."

need() { command -v "$1" >/dev/null 2>&1 || { echo "missing tool: $1 ($2)" >&2; MISSING=1; }; }
MISSING=0
need wimlib-imagex "wimlib"; need wrestool "icoutils"; need icotool "icoutils"; need python3 "python3"
case "$SRC" in *.iso|*.ISO) need 7z "p7zip / 7zip" ;; esac
python3 -c "import PIL" 2>/dev/null || { echo "missing: python3 Pillow (pip install pillow, or your distro's python-pillow)" >&2; MISSING=1; }
[ "$MISSING" = 0 ] || exit 1
[ -s "$SRC" ] || { echo "not found or empty: $SRC" >&2; exit 1; }

echo "== 1/3  raw files from the image"
sh "$HERE/extract-assets.sh" "$SRC" "$IDX"
WIM=local-assets/.work/install.wim
V=local-assets/wayhorn
mkdir -p "$V/wallpapers" "$V/fonts"
cp -f local-assets/win/Wallpaper/*.jpg "$V/wallpapers/" 2>/dev/null || true
for f in segoeui segoeuib segoeuii; do cp -f "local-assets/win/$f.ttf" "$V/$f.ttf" 2>/dev/null || true; done

echo "== 2/3  per-program artwork"
for s in extract-logon-assets extract-new-icons extract-personalize-icons extract-photos-assets extract-sidebar-assets \
         extract-snip-assets extract-tray-assets extract-wmp-assets extract-games-assets extract-dvdmaker-assets extract-help-assets extract-mediacenter-assets; do
	printf '   %-30s' "$s"
	if sh "$HERE/$s.sh" "$WIM" "$IDX" > "local-assets/.work/$s.log" 2>&1; then echo ok; else echo "FAILED (see local-assets/.work/$s.log)"; fi
done

printf '   %-30s' extract-copy-anim
if sh "$HERE/extract-copy-anim.sh" "$WIM" "$IDX" > local-assets/.work/extract-copy-anim.log 2>&1; then echo ok; else echo "FAILED (see local-assets/.work/extract-copy-anim.log)"; fi

printf '   %-30s' "extract-mapped-assets"
if python3 "$HERE/extract-mapped-assets.py" "$WIM" "$IDX" > local-assets/.work/extract-mapped-assets.log 2>&1; then tail -1 local-assets/.work/extract-mapped-assets.log; else echo "FAILED (see local-assets/.work/extract-mapped-assets.log)"; fi
printf '   %-30s' "compose-assets"
if python3 "$HERE/compose-assets.py" "$WIM" "$IDX" > local-assets/.work/compose-assets.log 2>&1; then tail -1 local-assets/.work/compose-assets.log; else echo "FAILED (see local-assets/.work/compose-assets.log)"; fi
printf '   %-30s' "extract-cursor-schemes"
if python3 "$HERE/extract-cursor-schemes.py" "$WIM" "$IDX" > local-assets/.work/extract-cursor-schemes.log 2>&1; then tail -1 local-assets/.work/extract-cursor-schemes.log; else echo "FAILED (see local-assets/.work/extract-cursor-schemes.log)"; fi
printf '   %-30s' "msstyles-dump"
if python3 "$HERE/msstyles-dump.py" > local-assets/.work/msstyles-dump.log 2>&1; then echo ok; else echo "FAILED (see local-assets/.work/msstyles-dump.log)"; fi

if [ -n "$IE9" ]; then                       # Internet Explorer 9's frame art, from the installer the user gave
	printf '   %-30s' extract-ie9-assets
	T=local-assets/.work/ie9-src; rm -rf "$T"; mkdir -p "$T"
	case "$IE9" in
	*.dll|*.DLL) cp "$IE9" "$T/ieframe.dll" ;;
	*) 7z x -y -o"$T" "$IE9" >/dev/null 2>&1 || true
	   for c in "$T"/*.cab "$T"/*/*.cab; do [ -f "$c" ] && 7z x -y -o"$T" "$c" >/dev/null 2>&1; done ;;   # the installer holds cabinets
	esac
	DLL=$(find "$T" -iname ieframe.dll | head -1); EXE=$(find "$T" -iname iexplore.exe | head -1)
	if [ -n "$DLL" ] && python3 "$HERE/extract-ie9-assets.py" "$DLL" ${EXE:+"$EXE"} > local-assets/.work/extract-ie9-assets.log 2>&1; then echo ok
	else echo "FAILED (no ieframe.dll found, see local-assets/.work/extract-ie9-assets.log)"; fi
fi

echo "== 3/3  check"
sh "$HERE/check-assets.sh" || true
