#!/usr/bin/env python3
"""Send dev/shell commands to the running compositor's datagram socket ($XDG_RUNTIME_DIR/wayhorn-compositor.<display>.sock).
   e.g.  tools/dev-ipc.py "ptr 400 300" "btn 1" "btn 0"     (ptr x y | btn 0/1 | rbtn 0/1 | key code 0/1 | layout next | shell restart)"""
import os, socket, sys, time
s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
p = "%s/wayhorn-compositor.%s.sock" % (os.environ["XDG_RUNTIME_DIR"], os.environ.get("WAYLAND_DISPLAY", "0"))
for cmd in sys.argv[1:]:
    s.sendto(cmd.encode(), p)
    time.sleep(0.05)
