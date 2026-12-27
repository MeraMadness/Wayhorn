#!/bin/sh
# wayhorn-assets /path/to/vista.iso [tools/setup-assets.sh's other arguments] : takes the artwork out of your own Vista disc, into
# /var/lib/wayhorn, where the Wayhorn from Nix looks for it. Run it once, as root. With --pack ARCHIVE it adds your private pack
# (tools/assets-private-pack.sh) to what is there.
set -eu
DEST=${WAYHORN_ASSETS_DIR:-/var/lib/wayhorn}; SRC=@share@
[ $# -gt 0 ] || { sed -n 2,4p "$0"; exit 1; }
[ "$(id -u)" -eq 0 ] || { echo "run this as root: sudo wayhorn-assets $*"; exit 1; }
if [ "$1" = --pack ]; then
	mkdir -p "$DEST/assets"; zstd -dc "$2" | tar -C "$DEST/assets" -xf -; chmod -R a+rX "$DEST"; echo "added to $DEST/assets"; exit 0
fi
f=$(readlink -f "$1"); shift
W=$(mktemp -d "${TMPDIR:-/var/tmp}/wayhorn-assets.XXXXXX"); trap 'rm -rf "$W"' EXIT       # (needs about 12 GB for a while)
cp -r "$SRC/src/tools" "$W/tools"; chmod -R u+w "$W"
sh "$W/tools/setup-assets.sh" "$f" "$@" || [ -d "$W/local-assets/wayhorn" ]
mkdir -p "$DEST"; rm -rf "$DEST/new"; cp -r "$W/local-assets/wayhorn" "$DEST/new"
[ ! -d "$SRC/frutiger" ] || cp -r "$SRC/frutiger" "$DEST/new/"
rm -rf "$DEST/assets"; mv "$DEST/new" "$DEST/assets"
[ ! -d "$W/local-assets/win/Wallpaper" ] || { mkdir -p "$DEST/wallpapers"; cp "$W"/local-assets/win/Wallpaper/*.jpg "$DEST/wallpapers/"; }
[ ! -d "$W/local-assets/win/Media" ] || { mkdir -p "$DEST/win"; cp -r "$W/local-assets/win/Media" "$DEST/win/"; }
chmod -R a+rX "$DEST"; echo "The artwork is in $DEST: log on to Wayhorn."
