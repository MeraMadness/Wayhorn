#!/bin/sh
# Tells the logon screen which look to have. It runs before anybody is logged on and may not read your home, so this copies the
# logon pictures of your Longhorn theme (or just the word "vista") to /var/lib/wayhorn/faces/YOU.logon. The compositor runs it at
# each log on and when the theme changes; the logon screen shows the look of whoever logged on last.
# The word "vista" in ~/.config/wayhorn/logon keeps Vista's logon and lock screens with every theme.
F=${WAYHORN_FACES_DIR:-/var/lib/wayhorn/faces}
[ -d "$F" ] && [ -w "$F" ] || exit 0
me=$(id -un); A=${XDG_CONFIG_HOME:-$HOME/.config}/wayhorn/appearance; D=
if [ -r "$A" ] && ! grep -qi "^vista" "${A%/*}/logon" 2>/dev/null && ! grep -qE '^scheme=classic$' "$A"; then D=$(sed -n 's/^visual_style=//p' "$A" | tail -1); fi
case $D in "") ;; *) D=$D/assets/logonui; [ -s "$D/look" ] || D= ;; esac
t=$(mktemp -d "$F/.XXXXXX" 2>/dev/null) || exit 0
if [ -n "$D" ]; then for f in "$D/look" "$D"/*.png; do [ ! -f "$f" ] || cat "$f" > "$t/${f##*/}"; done; else echo vista > "$t/look"; fi
chmod 755 "$t"; chmod 644 "$t"/*
# a folder cannot replace another one in one step: the old one, if it is ours, goes first
if [ -e "$F/$me.logon" ] || [ -L "$F/$me.logon" ]; then rm -rf "$F/$me.logon" 2>/dev/null; fi
[ ! -e "$F/$me.logon" ] && mv -T "$t" "$F/$me.logon" 2>/dev/null || rm -rf "$t"
