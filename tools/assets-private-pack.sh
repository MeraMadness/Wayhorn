#!/bin/sh
# Optional: move your own better copies of the pictures that tools/compose-assets.py otherwise puts together between YOUR OWN
# machines. The archive holds Microsoft artwork: keep it private, never publish it.
#   tools/assets-private-pack.sh pack   [archive]     default: local-assets/wayhorn-manual-assets.tar.zst (git-ignored)
#   tools/assets-private-pack.sh unpack [archive]
A=${2:-}; case $A in ""|/*) ;; *) A=$PWD/$A ;; esac   # a given archive is relative to where you started the script
cd "$(dirname "$0")/.." || exit 1
A=${A:-$PWD/local-assets/wayhorn-manual-assets.tar.zst}
case "${1:-}" in
pack)
	L=$(mktemp) || exit 1; trap 'rm -f "$L"' EXIT
	grep -v '^#' tools/assets-manifest.txt | awk -F'\t' '$2=="manual" || $2=="compose-assets.py"{print $1}' > "$L"
	n=0; while IFS= read -r f; do [ -e "local-assets/wayhorn/$f" ] || { echo "missing: local-assets/wayhorn/$f"; n=$((n + 1)); }; done < "$L"
	[ "$n" -eq 0 ] || { echo "not packing: $n of the files are missing here, the archive would be incomplete (and would replace a good one)"; exit 1; }
	tar -C local-assets/wayhorn -T "$L" --zstd -cf "$A" && echo "wrote $A ($(wc -l < "$L") files)" ;;
unpack)
	[ -s "$A" ] || { echo "no archive at $A"; exit 1; }
	t=$(zstd -dc "$A" | tar -tf -) || { echo "cannot read $A (is zstd installed?)"; exit 1; }
	n=$(printf '%s\n' "$t" | grep -c '[^/]$')
	[ "$n" -gt 0 ] || { echo "$A holds no files: was it overwritten by a 'pack' on a machine without the assets? (git status / git checkout -- it)"; exit 1; }
	mkdir -p local-assets/wayhorn && zstd -dc "$A" | tar -C local-assets/wayhorn -xf - && echo "unpacked $n files into local-assets/wayhorn" && sh tools/check-assets.sh ;;
*) sed -n 2,6p "$0"; exit 1 ;;
esac
