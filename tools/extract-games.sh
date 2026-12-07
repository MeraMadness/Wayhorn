#!/bin/sh
# Take the Vista games out of your own Vista install.wim (C:\Program Files\Microsoft Games) and, if wine is
# installed, make them runnable.   usage: tools/extract-games.sh [GAMES_DIR] [WIM] [IMAGE-INDEX]
#   GAMES_DIR   where the originals go            (default ~/Games/Microsoft Games)
#   WIM         the install image                 (default local-assets/.work/install.wim, see docs/assets.md)
#   IMAGE-INDEX the edition: 4 = Ultimate, which has every game (default 4; check: wimlib-imagex info install.wim)
# Chess Titans, FreeCell, Hearts, InkBall, Mahjong Titans, Minesweeper, Purble Place, Solitaire, Spider Solitaire.
# The Ultimate Extras games (Tinker, Hold'em) are not in the image: they came as a Windows Update, see tools/wine-slc/README.md.
# Needs: wimlib-imagex.  The Wine step also needs wine, python3 and icoutils (tools/wayhorn-games-setup.sh).
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
GAMES="${1:-$HOME/Games/Microsoft Games}"
WIM="${2:-$HERE/../local-assets/.work/install.wim}"
IDX="${3:-4}"
[ -s "$WIM" ] || { echo "no install image at $WIM - run tools/setup-assets.sh first (docs/assets.md)" >&2; exit 1; }
command -v wimlib-imagex >/dev/null || { echo "wimlib-imagex is missing (emerge app-arch/wimlib, apt install wimtools)" >&2; exit 1; }
if wimlib-imagex dir "$WIM" "$IDX" --path="/Program Files/Microsoft Games" >/dev/null 2>&1; then :; else
	echo "image $IDX has no games; editions without them (Home Basic, Business) cannot be used, try 4 (Ultimate) or 3 (Home Premium)" >&2; exit 1
fi
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
echo "extracting the games from image $IDX ..."
wimlib-imagex extract "$WIM" "$IDX" "/Program Files/Microsoft Games" --dest-dir="$T" --no-acls --nullglob >/dev/null
mkdir -p "$GAMES"
cp -rn "$T/Microsoft Games/." "$GAMES/"
echo "games in: $GAMES"; ls "$GAMES"
if command -v wine >/dev/null; then
	echo; echo "preparing them for Wine (a copy next to the originals: \"$GAMES (Wine)\")"
	"$HERE/wayhorn-games-setup.sh" "$GAMES" "" "$IDX"
else
	echo "wine is not installed: the games are extracted, run tools/wayhorn-games-setup.sh \"$GAMES\" once it is."
fi
