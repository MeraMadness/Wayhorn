#!/bin/sh
# Move the part of local-assets/wayhorn that no script can rebuild (the "manual" files of tools/assets-manifest.txt) between YOUR OWN
# machines. The archive holds Microsoft artwork: keep it private, never publish it.
#   tools/assets-private-pack.sh pack   [archive]     default: wayhorn-manual-assets.tar.zst in the project root
#   tools/assets-private-pack.sh unpack [archive]
A=${2:-}; case $A in ""|/*) ;; *) A=$PWD/$A ;; esac   # a given archive is relative to where you started the script
cd "$(dirname "$0")/.." || exit 1
A=${A:-$PWD/wayhorn-manual-assets.tar.zst}
case "${1:-}" in
pack)
	L=$(mktemp) || exit 1; trap 'rm -f "$L"' EXIT
	grep -v '^#' tools/assets-manifest.txt | awk -F'\t' '$2=="manual"{print $1}' > "$L"
	tar -C local-assets/wayhorn -T "$L" --zstd -cf "$A" && echo "wrote $A ($(wc -l < "$L") files)" ;;
unpack)
	mkdir -p local-assets/wayhorn && tar -C local-assets/wayhorn --zstd -xf "$A" && echo "unpacked into local-assets/wayhorn" && sh tools/check-assets.sh ;;
*) sed -n 2,6p "$0"; exit 1 ;;
esac
