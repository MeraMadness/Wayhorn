#!/bin/sh
# Restart the shell clients (taskbar, sidebar, desktop, wallpapers, Start menu) of the running session after
# rebuilding them with `ninja -C build`. The compositor itself keeps running, so windows survive.
# (Needs a compositor built with the `shell restart` dev command; compositor changes still need a re-login.)
cd "$(dirname "$0")/.." || exit 1
[ -n "$XDG_RUNTIME_DIR" ] || { echo "XDG_RUNTIME_DIR is not set: run this from inside the Wayhorn session" >&2; exit 1; }
ninja -C build || exit 1
python3 - <<'PY'
import os, socket
s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
s.sendto(b"shell restart", "%s/wayhorn-compositor.%s.sock" % (os.environ["XDG_RUNTIME_DIR"], os.environ.get("WAYLAND_DISPLAY", "0")))
PY
