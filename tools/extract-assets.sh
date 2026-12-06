#!/bin/sh
# Pull reference assets out of YOUR OWN Windows Vista install media into
# local-assets/ (gitignored, for private use only; never commit or share).
# Usage: tools/extract-assets.sh /path/to/vista.iso|install.wim [image-index]   (tools/setup-assets.sh runs this and every other extraction)
set -eu
ISO=${1:?usage: $0 vista.iso|install.wim [wim-image-index]}
IDX=${2:-1}
OUT=$(cd "$(dirname "$0")/.." && pwd)/local-assets
WORK=$OUT/.work
mkdir -p "$OUT" "$WORK"

[ -s "$ISO" ] || { echo "ISO is missing or empty: $ISO" >&2; exit 1; }

case "$ISO" in
*.wim|*.WIM) [ -e "$WORK/install.wim" ] || ln -s "$(readlink -f "$ISO")" "$WORK/install.wim" ;;
*) if [ ! -s "$WORK/install.wim" ]; then
	echo ">> extracting sources/install.wim from the ISO (large, takes a while)"
	7z e -y -o"$WORK" "$ISO" sources/install.wim >/dev/null
fi ;;
esac
wimlib-imagex info "$WORK/install.wim" | grep -E "^(Index|Name|Display Name)" | head -20

echo ">> extracting shell resources from image $IDX"
wimextract "$WORK/install.wim" "$IDX" \
	/Windows/Resources/Themes \
	/Windows/Web/Wallpaper \
	/Windows/Media \
	/Windows/Cursors \
	/Windows/Fonts/segoeui.ttf /Windows/Fonts/segoeuib.ttf \
	/Windows/Fonts/segoeuii.ttf /Windows/Fonts/segoeuil.ttf \
	/Windows/System32/imageres.dll \
	/Windows/System32/shell32.dll \
	/Windows/System32/explorer.exe \
	/Windows/explorer.exe \
	/Windows/System32/en-US/imageres.dll.mui \
	/Windows/System32/en-US/shell32.dll.mui \
	--dest-dir="$OUT/win" --nullglob >/dev/null 2>&1 || true
echo ">> done: $OUT/win"
echo "   (install.wim kept in $WORK; delete it with: rm -r $WORK)"
