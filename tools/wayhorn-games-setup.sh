#!/bin/sh
# Make the Vista games (copied from C:\Program Files\Microsoft Games) run under Wine.
#   usage: tools/wayhorn-games-setup.sh [GAMES_DIR] [WINEPREFIX] [IMAGE-INDEX]
# Four things Wine lacks, found by tracing each game:
#  1. the text, menus and dialogs live in en-US/*.exe.mui, which Wine does not load -> merged into a COPY of each exe
#     (tools/mui-merge.py; your original folder is not touched)
#  2. slc.dll: the games ask the licensing service whether the game is enabled for this edition; Wine's slc.dll never
#     writes the answer -> tools/wine-slc/slc64.dll answers "enabled"
#  3. CardGames.dll (the card art shared by Solitaire, FreeCell, Hearts, Spider) -> taken from the Vista install.wim
#  4. InkBall: needs the Tablet PC ink stack from the Vista install.wim -> InkObj.dll (registered, native override),
#     wisptis.exe (the Tablet Manager COM server Wine starts on demand), tpcps.dll (proxy/stub; its import
#     NdrStubCall3 is patched to NdrStubCall2 because Wine's rpcrt4 lacks NdrStubCall3) and TabIpsps.dll.
set -e
SRC="${1:-$HOME/Games/Microsoft Games}"
# the Wine prefix was called vista-game before the project was renamed: keep using it if that is the one you have
GAME_PFX_NAME=wayhorn-game; [ -d "$HOME/Games/wine-prefixes/vista-game" ] && [ ! -d "$HOME/Games/wine-prefixes/wayhorn-game" ] && GAME_PFX_NAME=vista-game
PFX="${2:-$HOME/Games/wine-prefixes/$GAME_PFX_NAME}"
case $SRC in /*) ;; *) SRC=$PWD/$SRC ;; esac; SRC=${SRC%/}   # absolute, and no trailing / (else the copy "$SRC (Wine)" lands inside $SRC)
case $PFX in /*) ;; *) PFX=$PWD/$PFX ;; esac   # the run command printed at the end cds into the games folder first
DST="$SRC (Wine)"
IDX="${3:-4}"
HERE="$(cd "$(dirname "$0")" && pwd)"
WIM="$HERE/../local-assets/.work/install.wim"
[ -d "$SRC" ] || { echo "no games folder at $SRC (tools/extract-games.sh makes it)" >&2; exit 1; }
[ -f "$PFX/drive_c/windows/system32/slc.dll" ] || { echo "no Wine prefix at $PFX: create it first with  WINEPREFIX=\"$PFX\" wineboot -i" >&2; exit 1; }

rm -rf "$DST"; cp -r "$SRC" "$DST"
for d in "$DST"/*/; do
	n=$(basename "$d")
	for e in "$d"*.exe; do
		base=$(basename "$e")
		m=$(ls "$d/en-US" 2>/dev/null | grep -i "^${base}.mui$" | head -1)
		[ -n "$m" ] && python3 "$HERE/mui-merge.py" "$SRC/$n/$base" "$d/en-US/$m" "$e"
	done
done

# the licensing stand-in is built from source (slc.c) so the repository carries no binaries
if [ ! -f "$HERE/wine-slc/slc64.dll" ]; then
	command -v x86_64-w64-mingw32-gcc >/dev/null || { echo "needs mingw (x86_64-w64-mingw32-gcc) to build tools/wine-slc/slc64.dll" >&2; exit 1; }
	( cd "$HERE/wine-slc" && x86_64-w64-mingw32-gcc -shared -o slc64.dll slc.c slc.def -lole32 )
fi
S32="$PFX/drive_c/windows/system32"
[ -f "$S32/slc.dll.builtin" ] || cp "$S32/slc.dll" "$S32/slc.dll.builtin"
cp "$HERE/wine-slc/slc64.dll" "$S32/slc.dll"
WINEPREFIX="$PFX" WINEDEBUG=-all wine reg add 'HKCU\Software\Wine\DllOverrides' /v slc /d native /f >/dev/null 2>&1
if [ ! -f "$S32/CardGames.dll" ]; then
	T=$(mktemp -d); wimlib-imagex extract "$WIM" "$IDX" /Windows/System32/CardGames.dll --dest-dir="$T" >/dev/null
	cp "$T/CardGames.dll" "$S32/CardGames.dll"; rm -rf "$T"
fi
# --- InkBall: Tablet PC ink stack ---
INK="$PFX/drive_c/Program Files/Common Files/Microsoft Shared/ink"
if [ ! -f "$INK/InkObj.dll" ]; then
	mkdir -p "$INK"; T=$(mktemp -d)
	X="/Program Files/Common Files/Microsoft Shared/ink"
	wimlib-imagex extract "$WIM" "$IDX" /Windows/System32/wisptis.exe "$X/InkObj.dll" "$X/tpcps.dll" "$X/TabIpsps.dll" \
		--dest-dir="$T" --no-acls >/dev/null 2>&1
	cp "$T/wisptis.exe" "$S32/"; cp "$T/InkObj.dll" "$T/tpcps.dll" "$T/TabIpsps.dll" "$INK/"; rm -rf "$T"
	python3 - "$INK/tpcps.dll" <<'PY'
import sys
p = sys.argv[1]; d = bytearray(open(p, 'rb').read()); i = d.find(b'NdrStubCall3\0')
if i >= 0: d[i + 11] = ord('2'); open(p, 'wb').write(d)
PY
	for n in inkobj tpcps TabIpsps; do
		WINEPREFIX="$PFX" WINEDEBUG=-all wine reg add 'HKCU\Software\Wine\DllOverrides' /v $n /d native /f >/dev/null 2>&1
		WINEPREFIX="$PFX" WINEDEBUG=-all timeout 60 wine regsvr32 /s "C:\\Program Files\\Common Files\\Microsoft Shared\\ink\\$n.dll" >/dev/null 2>&1
	done
	R=$(mktemp); cat >"$R" <<'REG'
REGEDIT4

[HKEY_CLASSES_ROOT\CLSID\{A5B020FD-E04B-4e67-B65A-E7DEED25B2CF}]
@="TabletManager Class"
"AppID"="{A5B020FD-E04B-4e67-B65A-E7DEED25B2CF}"

[HKEY_CLASSES_ROOT\CLSID\{A5B020FD-E04B-4e67-B65A-E7DEED25B2CF}\LocalServer32]
@="C:\\windows\\system32\\wisptis.exe"

[HKEY_CLASSES_ROOT\CLSID\{A5B020FD-E04B-4e67-B65A-E7DEED25B2CF}\ProgID]
@="Wisptis.TabletManager.1"

[HKEY_CLASSES_ROOT\Wisptis.TabletManager.1]
@="TabletManager Class"

[HKEY_CLASSES_ROOT\Wisptis.TabletManager.1\CLSID]
@="{A5B020FD-E04B-4e67-B65A-E7DEED25B2CF}"
REG
	WINEPREFIX="$PFX" WINEDEBUG=-all wine regedit /S "$R" >/dev/null 2>&1; rm -f "$R"
fi
echo "done. Run a game:  cd \"$DST/Solitaire\" && WINEPREFIX=\"$PFX\" wine Solitaire.exe"
