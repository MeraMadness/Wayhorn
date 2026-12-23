#!/bin/sh
# release-notes: one version's part of CHANGELOG.md, as the text of its GitHub release.
#   tools/release-notes.sh 0.4.0 [CHANGELOG.md]   -> stdout
set -eu
v=${1:?usage: tools/release-notes.sh VERSION [CHANGELOG.md]}
f=${2:-$(dirname "$0")/../CHANGELOG.md}
awk -v v="$v" '
	/^## / { if (on) exit; if (index($0, "## " v " ") == 1 || $0 == "## " v) { on = 1; next } }
	on { print }
' "$f" | sed -e '/./,$!d'          # without the blank lines at the top
