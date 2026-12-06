#!/bin/sh
# Move the part of local-assets/wayhorn that no script can rebuild (the "manual" files of tools/assets-manifest.txt) between YOUR OWN
# machines. The archive holds Microsoft artwork: keep it private, never publish it.
#   tools/assets-private-pack.sh pack   [archive]     default: ./wayhorn-manual-assets.tar.zst
#   tools/assets-private-pack.sh unpack [archive]
cd "$(dirname "$0")/.." || exit 1
A=${2:-wayhorn-manual-assets.tar.zst}
case "${1:-}" in
pack)
	grep -v '^#' tools/assets-manifest.txt | awk -F'\t' '$2=="manual"{print $1}' > /tmp/wayhorn-manual.list
	tar -C local-assets/wayhorn -T /tmp/wayhorn-manual.list --zstd -cf "$A" && echo "wrote $A ($(wc -l < /tmp/wayhorn-manual.list) files)" ;;
unpack)
	mkdir -p local-assets/wayhorn && tar -C local-assets/wayhorn --zstd -xf "$A" && echo "unpacked into local-assets/wayhorn" && sh tools/check-assets.sh ;;
*) sed -n 2,6p "$0"; exit 1 ;;
esac
