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

SRCPATH=$(readlink -f "$ISO")
case "$ISO" in
*.wim|*.WIM) ln -sfn "$SRCPATH" "$WORK/install.wim" ;;   # also replaces a dangling link or one to another image
*) # re-extract when the cached install.wim is a link to a .wim, or came from a different ISO
	if [ -L "$WORK/install.wim" ] || [ ! -s "$WORK/install.wim" ] || { [ -f "$WORK/install.wim.src" ] && [ "$(cat "$WORK/install.wim.src")" != "$SRCPATH" ]; }; then
		rm -f "$WORK/install.wim"
		echo ">> extracting sources/install.wim from the ISO (large, takes a while)"
		7z e -y -o"$WORK" "$ISO" sources/install.wim >/dev/null
	fi
	echo "$SRCPATH" > "$WORK/install.wim.src" ;;
esac
wimlib-imagex info "$WORK/install.wim" | grep -E "^(Index|Name|Display Name)" | head -20

# the disc's language (en-US, fr-FR, it-IT...): its texts and a few pictures are in folders of that name
L=$(wimlib-imagex info "$WORK/install.wim" "$IDX" 2>/dev/null | sed -n 's/^Default Language:[[:space:]]*//p' | tr -d ' '); L=${L:-en-US}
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
	/Windows/System32/$L/imageres.dll.mui \
	/Windows/System32/$L/shell32.dll.mui \
	--dest-dir="$OUT/win" --nullglob >/dev/null || echo "   warning: wimextract reported errors (see above)" >&2
echo ">> done: $OUT/win"
echo "   (install.wim kept in $WORK; delete it with: rm -r $WORK)"
