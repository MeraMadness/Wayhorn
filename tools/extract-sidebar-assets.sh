#!/bin/sh
# Pull the Windows Sidebar artwork (gadget images, sidebar chrome) out of your own Vista install.wim
# into local-assets/wayhorn/sidebar. Private use only; local-assets/ is gitignored.
#   needs: wimlib-imagex, wrestool (icoutils), python3 with Pillow
#   usage: tools/extract-sidebar-assets.sh [path/to/install.wim] [image index, default 4 = Ultimate]
set -e
# a relative path on the command line is relative to where you started the script: resolve it before moving to the project root
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}
IDX=${2:-4}
SRC=local-assets/.work/sidebar-src
RES=local-assets/.work/sidebar-res
OUT=local-assets/wayhorn/sidebar
mkdir -p "$SRC" "$RES" "$OUT"

[ -d "$SRC/Windows Sidebar" ] || wimlib-imagex extract "$WIM" "$IDX" "/Program Files/Windows Sidebar" --dest-dir="$SRC" --nullglob >/dev/null
[ -f "$RES/sidebar.exe_10_20031" ] || wrestool -x --raw -t10 "$SRC/Windows Sidebar/sidebar.exe" -o "$RES" 2>/dev/null

python3 - "$SRC/Windows Sidebar/Gadgets" "$RES" "$OUT" <<'EOF'
import sys, os, shutil
from PIL import Image
g, res, out = sys.argv[1:4]
def cp(src, dst):
    os.makedirs(os.path.dirname(os.path.join(out, dst)) or out, exist_ok=True)
    Image.open(src).convert("RGBA").save(os.path.join(out, dst))
# clock: its eight faces, and the pictures of its options page
for skin in ("trad", "system", "cronometer", "diner", "flower", "modern", "square", "novelty"):
    for n in ("", "_h", "_m", "_s", "_dot", "_highlights", "_settings"):
        if os.path.exists(f"{g}/Clock.Gadget/images/{skin}{n}.png"):          # some faces have no glass
            cp(f"{g}/Clock.Gadget/images/{skin}{n}.png", f"clock/{skin}{n}.png")
for side in ("left", "right"):
    for st in ("rest", "hover", "pressed"):
        cp(f"{g}/Clock.Gadget/images/settings_{side}_{st}.png", f"clock/settings_{side}_{st}.png")
# feed headlines
cp(f"{g}/RSSFeeds.Gadget/images/rssBackBlue_docked.png", "rss/back.png")
cp(f"{g}/RSSFeeds.Gadget/images/rssLogo.gif", "rss/logo.png")
# slide show
cp(f"{g}/SlideShow.Gadget/images/in_sidebar/slideshow_glass_frame.png", "slide/frame.png")
cp(f"{g}/SlideShow.Gadget/images/in_sidebar/bg_sidebar.png", "slide/controls.png")
for n in ("prev", "next", "play", "pause", "reveal"):
    for st in ("rest", "hov", "down"):
        cp(f"{g}/SlideShow.Gadget/images/{n}_{st}.png", f"slide/{n}_{st}.png")
shutil.copy(f"{g}/SlideShow.Gadget/images/Garden.jpg", os.path.join(out, "slide/garden.jpg"))
for n in ("item_hover_docked", "buttonUp_Off", "buttonUp_On", "buttonDown_Off", "buttonDown_On"):
    cp(f"{g}/RSSFeeds.Gadget/images/{n}.png", f"rss/{n}.png")
# calendar (single day page, white and orange for the weekend), CPU meter, sticky notes
cp(f"{g}/Calendar.Gadget/images/calendar_single.png", "calendar/page.png")
cp(f"{g}/Calendar.Gadget/images/calendar_single_orange.png", "calendar/page_orange.png")
for n in ("back", "dial", "dial_sml", "dialdot", "glass"):
    cp(f"{g}/CPU.Gadget/images/{n}.png", f"cpu/{n}.png")
for c in ("yellow", "blue", "green", "pink", "purple", "white"):
    cp(f"{g}/Notes.Gadget/images/sticky_{c}_docked.png", f"notes/{c}.png")
# gallery icons
for name in os.listdir(g):
    if name.endswith(".Gadget"):
        cp(f"{g}/{name}/icon.png", f"icons/{name[:-7].lower()}.png")
# sidebar chrome
for n, dst in (("20031", "pill"), ("20030", "divider"), ("20027", "plus"), ("20029", "prev"), ("20028", "next"),
               ("4002", "close"), ("4003", "wrench"), ("4004", "grip")):
    cp(f"{res}/sidebar.exe_10_{n}", f"chrome/{dst}.png")
print("sidebar assets in", out)
EOF
