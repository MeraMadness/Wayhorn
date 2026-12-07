#!/bin/sh
# Run a Vista app under Wine; whenever the loader reports a missing DLL, copy Vista's own from install.wim into the prefix
# system32 and try again (max 8 rounds).   usage: tools/wayhorn-apps-deps.sh path/to/app.exe [WINEPREFIX] [IMAGE-INDEX]
HERE="$(cd "$(dirname "$0")" && pwd)"
WIM="$HERE/../local-assets/.work/install.wim"
# the Wine prefix was called vista-game before the project was renamed: keep using it if that is the one you have
GAME_PFX_NAME=wayhorn-game; [ -d "$HOME/Games/wine-prefixes/vista-game" ] && [ ! -d "$HOME/Games/wine-prefixes/wayhorn-game" ] && GAME_PFX_NAME=vista-game
[ -f "${1:-}" ] || { echo "usage: $0 path/to/app.exe [WINEPREFIX] [IMAGE-INDEX]" >&2; exit 1; }
IDX=${3:-4}
EXE="$1"; export WINEPREFIX="${2:-$HOME/Games/wine-prefixes/$GAME_PFX_NAME}"
case $WINEPREFIX in /*) ;; *) WINEPREFIX=$PWD/$WINEPREFIX ;; esac   # the script cds next to the exe below
S32="$WINEPREFIX/drive_c/windows/system32"
LIST="$HERE/../local-assets/.work/system32.txt"      # exact-case names (the image is case-sensitive)
[ -s "$WIM" ] || { echo "no install image at $WIM - run tools/setup-assets.sh first" >&2; exit 1; }
[ -s "$LIST" ] || wimlib-imagex dir "$WIM" "$IDX" --path=/Windows/System32 2>/dev/null | grep -v "/.*/.*/.*/" > "$LIST"
cd "$(dirname "$EXE")" || exit 1
for round in 1 2 3 4 5 6 7 8; do
	miss=$(WINEDEBUG=err+module timeout 12 wine "$(basename "$EXE")" 2>&1 | sed -n 's/.*err:module:import_dll Library \([^ ]*\) (which.*/\1/p' | sort -u)
	wineserver -k 2>/dev/null
	[ -z "$miss" ] && { echo "no missing DLLs"; exit 0; }
	for dll in $miss; do
		T=$(mktemp -d)
		real=$(grep -i "^/Windows/System32/$dll$" "$LIST" | head -1)
		if [ -n "$real" ] && wimlib-imagex extract "$WIM" "$IDX" "$real" --dest-dir="$T" >/dev/null 2>&1; then
			cp "$T/$(ls "$T" | head -1)" "$S32/$dll"; echo "added $dll"
		else echo "not in the image: $dll"; rm -rf "$T"; exit 1; fi
		rm -rf "$T"
	done
done
