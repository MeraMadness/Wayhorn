#!/bin/sh
# Compare local-assets/wayhorn with tools/assets-manifest.txt and say, per program, what is missing.
cd "$(dirname "$0")/.."
M=tools/assets-manifest.txt
[ -f "$M" ] || { echo "no manifest"; exit 1; }
[ -d local-assets/wayhorn ] || { echo "local-assets/wayhorn does not exist: run tools/setup-assets.sh first"; exit 1; }
tmp=$(mktemp); trap 'rm -f "$tmp"' EXIT
grep -v '^#' "$M" | while IFS='	' read -r f origin; do [ -e "local-assets/wayhorn/$f" ] || printf '%s\t%s\n' "$f" "$origin"; done > "$tmp"
total=$(grep -vc '^#' "$M"); miss=$(wc -l < "$tmp")
echo "assets: $((total - miss)) of $total files present"
[ "$miss" -eq 0 ] && { echo "nothing missing"; exit 0; }
echo "missing, by folder (a script file means one the setup should have made: look at its log in local-assets/.work):"
awk -F'\t' '{n=split($1,a,"/"); d=(n>1)?a[1]:"(top level)"; c[d]++; if ($2!="manual") s[d]++} END{for (d in c) printf "%6d  %-14s (%d of them a script should have made)\n", c[d], d, s[d]}' "$tmp" | sort -rn
echo "Files marked manual cannot be rebuilt by a script yet; copy them from your other machine with tools/assets-private-pack.sh."
[ "$(awk -F'\t' '$2 != "manual"' "$tmp" | wc -l)" -eq 0 ]
