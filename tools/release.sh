#!/bin/sh
# release: tag a version here and write its release notes; pushing stays yours. It prints the commands to run.
#   tools/release.sh 0.4.0            tag HEAD as v0.4.0 (the working tree must be committed)
#   tools/release.sh 0.3.1 6d9e0bd    tag that commit
#   tools/release.sh 0.3.0            a tag that already exists: only the notes and the commands (it is never moved)
# The notes go to build/release-notes-vX.Y.Z.md: the version's CHANGELOG.md part plus a line on the artwork.
set -eu
cd "$(dirname "$0")/.."
v=${1:?usage: tools/release.sh VERSION [COMMIT]}
tag="v$v"; at=${2:-HEAD}
grep -q "^## $v" CHANGELOG.md || { echo "CHANGELOG.md has no \"## $v\" section"; exit 1; }
if grep -q "^## $v (unreleased)" CHANGELOG.md; then echo "CHANGELOG.md still calls $v unreleased: give it its date first"; exit 1; fi
if git rev-parse -q --verify "refs/tags/$tag" >/dev/null; then
	echo "$tag exists (at $(git rev-list -n1 "$tag" | cut -c1-7)): left as it is"
	new=0
else
	if [ "$at" = HEAD ] && [ -n "$(git status --porcelain --untracked-files=no)" ]; then
		echo "the working tree has changes that are not committed: commit them first (or name a commit)"; exit 1
	fi
	git tag -a "$tag" -m "Wayhorn $v" "$at"
	echo "tagged $tag at $(git rev-parse --short "$at")"
	new=1
fi
mkdir -p build
notes="build/release-notes-$tag.md"
{
	tools/release-notes.sh "$v"
	echo
	echo "---"
	echo "Wayhorn ships no Microsoft artwork: build it from your own Windows Vista install image with \`tools/setup-assets.sh\` (see docs/assets.md)."
} > "$notes"
echo "notes: $notes ($(wc -l < "$notes") lines)"
newest=$(grep -m1 -o '^## [0-9][0-9.]*' CHANGELOG.md | cut -c4-)
latest=$([ "$v" = "$newest" ] && echo "--latest" || echo "--latest=false")
branch=$(git rev-parse --abbrev-ref HEAD)
echo
echo "When you are ready:"
echo "  git push origin $branch"
[ "$new" = 1 ] && echo "  git push origin $tag"
echo "  gh release create $tag --verify-tag --title \"Wayhorn $v\" --notes-file $notes $latest"
