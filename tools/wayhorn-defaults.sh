#!/bin/sh
# Default Programs: make Wayhorn's programs the ones that open folders, pictures and media.
#   wayhorn-defaults.sh          pick from a list (zenity)
#   wayhorn-defaults.sh --all    set all of them, no questions
# Writes ~/.config/mimeapps.list through xdg-mime, which is the file that wins over the desktop files' own defaults.
set -e
FOLDERS="inode/directory"
PICTURES="image/jpeg image/png image/gif image/bmp image/tiff image/webp image/heif image/avif image/jxl"
MEDIA="audio/mpeg audio/flac audio/ogg audio/x-wav audio/mp4 audio/x-ms-wma video/mp4 video/x-matroska video/x-msvideo video/x-ms-wmv video/webm video/quicktime"
set_default() { app=$1; shift; for m in "$@"; do xdg-mime default "$app" "$m"; done; }
if [ "$1" = "--all" ]; then pick="Folders Pictures Media"
else
	pick=$(zenity --list --checklist --separator=' ' --title="Default Programs" --width=520 --height=260 \
		--text="Choose what Wayhorn's programs should open:" --column="" --column="Id" --column="Open with Wayhorn" --hide-column=2 \
		TRUE Folders "Folders (Wayhorn Explorer)" TRUE Pictures "Pictures (Wayhorn Photo Gallery)" FALSE Media "Music and videos (Windows Media Player)") || exit 0
fi
for p in $pick; do
	case $p in
		Folders)  set_default wayhorn-explorer.desktop $FOLDERS ;;
		Pictures) set_default wayhorn-photos.desktop $PICTURES ;;
		Media)    set_default wayhorn-wmp.desktop $MEDIA ;;
	esac
done
echo "defaults set: $pick"
