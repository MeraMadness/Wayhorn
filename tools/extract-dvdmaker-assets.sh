#!/bin/sh
# Pull the Windows DVD Maker artwork out of your own Vista install.wim into local-assets/wayhorn/dvd. Private use only; local-assets/ is gitignored.
#   needs: wimlib-imagex, wrestool + icotool (icoutils), python3 with Pillow
#   usage: tools/extract-dvdmaker-assets.sh [path/to/install.wim] [image index, default 4 = Ultimate]
# The 16 px toolbar icons (add / remove / arrows) are not in DVDMaker.exe: they are cropped from screenshots of the real program
# kept in local-assets/.work/dvd-ref (tb-up.png, tb-down.png, style-page.png, customize.png), so those files must exist for this step.
# No script makes those screenshots: the ic_*.png they give are "manual" in tools/assets-manifest.txt and travel with tools/assets-private-pack.sh.
set -e
# a relative path on the command line is relative to where you started the script: resolve it before moving to the project root
WIM=${1:-}; case $WIM in ""|/*) ;; *) WIM=$PWD/$WIM ;; esac
cd "$(dirname "$0")/.."
WIM=${WIM:-local-assets/.work/install.wim}
IDX=${2:-4}
SRC=local-assets/.work/dvd-src
RES=local-assets/.work/dvd-res
OUT=local-assets/wayhorn/dvd
P="/Program Files/Movie Maker"
# the disc's language (en-US, fr-FR, it-IT...): its texts and a few pictures are in folders of that name
L=$(wimlib-imagex info "$WIM" "$IDX" 2>/dev/null | sed -n 's/^Default Language:[[:space:]]*//p' | tr -d ' '); L=${L:-en-US}
mkdir -p "$SRC" "$RES"/bmp "$RES"/ico "$RES"/png "$OUT"
[ -f "$SRC/DVDMaker.exe" ] || wimlib-imagex extract "$WIM" "$IDX" "$P/DVDMaker.exe" "$P/$L/DVDMaker.exe.mui" --dest-dir="$SRC" --nullglob >/dev/null
wrestool -x -t2 "$SRC/DVDMaker.exe" -o "$RES/bmp" 2>/dev/null || true
wrestool -x -t14 "$SRC/DVDMaker.exe" -o "$RES/ico" 2>/dev/null || true
for f in "$RES"/ico/*.ico; do icotool -x -o "$RES/ico" "$f" 2>/dev/null || true; done
python3 -I - "$RES" "$OUT" <<'PY'
import glob, os, sys
from PIL import Image
R, O = sys.argv[1], sys.argv[2]
def bmp(n): return Image.open(f'{R}/bmp/DVDMaker.exe_2_{n}.bmp').convert('RGBA')
def keyed(im, key):                                   # a colour key becomes transparent
    px = im.load()
    for y in range(im.height):
        for x in range(im.width):
            if px[x, y][:3] == key: px[x, y] = (0, 0, 0, 0)
    return im
bmp(463).save(f'{O}/welcome_art.png')                 # the picture -> arrow -> TV illustration (575 x 200)
keyed(keyed(bmp(451), (0, 0, 0)), (129, 170, 213)).save(f'{O}/frame_a.png')   # the list's film frame (114 x 76, 4:3): black outside and the light-blue hole become transparent, the thumbnail goes under it
keyed(bmp(464), (0, 0, 0)).save(f'{O}/slideshow_folder.png')   # fallback (a folder with a music note)
img = glob.glob(R + '/../imgres/png/g123_*_48x48x32.png')                  # the folder-with-a-picture icon from imageres.dll, if it was extracted
if img: Image.open(img[0]).convert('RGBA').save(f'{O}/slideshow_folder.png')
for n in (2512, 2515, 2517, 2519, 2521, 2523, 2525, 2544, 2547, 2550, 2553, 2556, 442, 443, 448, 449, 466, 607):
    keyed(bmp(n), (0, 0, 0)).save(f'{O}/g{n}.png')    # the Preview / text-format glyphs (black = transparent)
best = None
for f in glob.glob(f'{R}/ico/*_128_*16x16x32.png'):
    best = f
if best: Image.open(best).convert('RGBA').save(f'{O}/icon16.png')
PY
D=local-assets/.work/dvd-ref
if [ -f "$D/tb-up.png" ] && [ -f "$D/tb-down.png" ]; then
python3 -I - "$D" "$OUT" <<'PY'
import sys
from PIL import Image, ImageOps
D, O = sys.argv[1], sys.argv[2]
a = Image.open(f'{D}/tb-up.png').convert('RGB')
def isbg(p): return sum(p) >= 700 or (p[0] > 200 and p[1] < 60 and p[2] < 60)
def yr(im, x0, x1):
    ys = [y for y in range(5, im.height - 5) if any(not isbg(im.getpixel((x, y))) for x in range(x0, x1))]
    return ys[0], ys[-1]
def white_to_alpha(im):                                # the icons sit on white: keep them opaque, the toolbar is white too
    return im.convert('RGBA')
for n, (x0, x1) in {'add': (37, 52), 'remove': (122, 137), 'up': (229, 245), 'down_grey': (252, 268), 'move': (277, 293)}.items():
    y0, y1 = yr(a, x0, x1); cy = (y0 + y1) // 2
    white_to_alpha(a.crop((x0 - 1, cy - 8, x0 + 15, cy + 8))).save(f'{O}/ic_{n}.png')
up = Image.open(f'{O}/ic_up.png'); ImageOps.flip(up).save(f'{O}/ic_down.png')   # the blue arrow pointing down
PY
fi
# the menu style thumbnails (125 x 69) come from Shared/DvdStyles in the install
ST=local-assets/.work/dvd-styles; B="$P/Shared/DvdStyles"; mkdir -p "$ST" "$OUT/styles"
for f in BabyBoy/babyblue BabyGirl/babypink ResizingPanels/bandwidth HueCycle/colorcycle Full/full Sports/highlight LayeredTitles/layers FlipPage/pagecurl Performance/performance Stacking/photograph Push/push Rectangles/reflect Pets/rollinghills Memories/scrapbook Shatter/shatter Vignette/softedges SpecialOccasion/specialoccasion Travel/travel VideoWall/videowall OldAge/vintage; do
  [ -f "$ST/$(basename $f).png" ] || wimlib-imagex extract "$WIM" "$IDX" "$B/$f.png" --dest-dir="$ST" --nullglob >/dev/null 2>&1 || true
  [ -f "$ST/$(basename $f).png" ] && cp "$ST/$(basename $f).png" "$OUT/styles/$(basename $f).png"
done
# artwork pieces the per-style menus are built from
AR=local-assets/.work/dvd-art; mkdir -p "$AR" "$OUT/art"
for f in Vignette/vignettemask25 Vignette/whiteband OldAge/decorative_rule Push/push_title Push/push_item HueCycle/title_stripe Full/dotsdarkoverlay; do
  [ -f "$AR/$(dirname $f)/$(basename $f).png" ] || wimlib-imagex extract "$WIM" "$IDX" "$B/$f.png" --dest-dir="$AR/$(dirname $f)" --nullglob >/dev/null 2>&1 || true
  [ -f "$AR/$(dirname $f)/$(basename $f).png" ] && cp "$AR/$(dirname $f)/$(basename $f).png" "$OUT/art/$(basename $f).png"
done
# more pieces, saved under unique names: "<style folder>/<file> <new name>"
for pair in "Stacking/720x480icongraphic stk_frame" "Stacking/720_480shadow stk_shadow" "Rectangles/720x480icongraphic rect_frame" "Rectangles/wayhornbg wayhornbg" "Pets/Pets_frame-border cloud_border" "Pets/Pets_frame-imageMask cloud_mask" "Pets/Pets_frame-shadow cloud_shadow" "SpecialOccasion/mainscroll scroll" "LayeredTitles/blackbars60 bars60" "ResizingPanels/blackbars80 bars80" "Performance/whitemenu perf_white" "Performance/redmenu perf_red" "BabyGirl/background pink_bg" "BabyGirl/curtains pink_curtains" "Memories/background scrap_bg" "Memories/button-overlay scrap_over" "Memories/Title_mainImage-mask scrap_mask" "Travel/play-background trav_play" "Travel/header-background trav_head" "Sports/sports_disc_mask hl_mask" "Full/NavigationLeft_ButtonGraphic nav_left" "Full/NavigationRight_ButtonGraphic nav_right" "Full/NavigationUp_ButtonGraphic nav_up"; do
  set -- $pair; f=$1; n=$2; d="$AR/$(dirname $f)"; mkdir -p "$d"
  [ -f "$d/$(basename $f).png" ] || wimlib-imagex extract "$WIM" "$IDX" "$B/$f.png" --dest-dir="$d" --nullglob >/dev/null 2>&1 || true
  [ -f "$d/$(basename $f).png" ] && cp "$d/$(basename $f).png" "$OUT/art/$n.png"
done
# the animated menu backgrounds the styles ship (4 styles have clean ones): "<folder>/<main> <scenes> <notes> <name>"; NTSC and _PAL
mkdir -p "$OUT/wmv"
for row in "Sports/SportsMainBackground Sports/SportsScenesBackground Sports/SportsNotesBackground highlights" "BabyBoy/BabyBoyMainBackground BabyBoy/BabyBoyScenesBackground BabyBoy/BabyBoyNotesBackground babyboy" "Performance/Title_Page Performance/Scene_loop Performance/Notes_loop performance" "Pets/Title_Page_Ref Pets/Scenes_LOOP_BG Pets/Notes_LOOP_BG hills"; do
  set -- $row; n=$4; k=0
  for f in $1 $2 $3; do k=$((k+1)); case $k in 1) kind=main;; 2) kind=scenes;; *) kind=notes;; esac
    for suf in "" _PAL; do d="$AR/$(dirname $f)"; mkdir -p "$d"; src="$d/$(basename $f)$suf.wmv"
      [ -f "$src" ] || wimlib-imagex extract "$WIM" "$IDX" "$B/$f$suf.wmv" --dest-dir="$d" --nullglob >/dev/null 2>&1 || true
      [ -f "$src" ] && cp "$src" "$OUT/wmv/${n}_${kind}$( [ -n "$suf" ] && echo _pal ).wmv"
    done
  done
done
# the Scenes-button-style thumbnails (small bitmaps)
for b in circle_glass cloud heart_glass rectangle_babypink rectangle_glass rectangle_highlights rectangle_performance rectangle_photo rectangle_plain rectangle_postage rectangle_scrapbook rectangle_specialocc rectangle_travel rectangle_widescreen scene_button_style_default; do
  [ -f "$ST/${b}_Thumbnail.bmp" ] || wimlib-imagex extract "$WIM" "$IDX" "$B/${b}_Thumbnail.bmp" --dest-dir="$ST" --nullglob >/dev/null 2>&1 || true
  [ -f "$ST/${b}_Thumbnail.bmp" ] && python3 -I -c "from PIL import Image; Image.open('$ST/${b}_Thumbnail.bmp').convert('RGBA').save('$OUT/styles/btn_${b}.png')"
done
# the Ready-to-burn toolbar icons (Preview, Menu text, Customize menu, Slide show) are cropped from a screenshot of the real page
if [ -f "$D/style-page.png" ]; then
python3 -I - "$D" "$OUT" <<'PY'
import sys
from PIL import Image
D, O = sys.argv[1], sys.argv[2]
a = Image.open(f'{D}/style-page.png').convert('RGB')
def isbg(p): return sum(p) >= 700 or (p[0] > 200 and p[1] < 60 and p[2] < 60)
for n, (x0, x1) in {'preview': (58, 76), 'menutext': (132, 148), 'customize': (214, 231), 'slideshow': (335, 351)}.items():
    # the toolbar of that page starts at x=17 (window), y 130..175 of the screenshot
    ys = [y for y in range(135, 170) if any(not isbg(a.getpixel((x, y))) for x in range(x0, x1))]
    cy = (ys[0] + ys[-1]) // 2; a.crop((x0 - 1, cy - 8, x0 + 15, cy + 8)).convert('RGBA').save(f'{O}/ic_{n}.png')
PY
fi
# the floppy-disk icon of "Save as new style" (from the customize page screenshot)
# the 48 px program icon (progress window)
I48=$(ls "$RES"/ico/DVDMaker.exe_14_128_*_48x48x32.png 2>/dev/null | head -1); [ -n "$I48" ] && cp "$I48" "$OUT/icon48.png"
if [ -f "$D/customize.png" ]; then
python3 -I - "$D" "$OUT" <<'PY'
import sys
from PIL import Image
D, O = sys.argv[1], sys.argv[2]
a = Image.open(f'{D}/customize.png').convert('RGB')
def isbg(p): return sum(p) >= 700 or (p[0] > 200 and p[1] < 60 and p[2] < 60)
xs = [x for x in range(104, 128) if any(not isbg(a.getpixel((x, y))) for y in range(148, 168))]
ys = [y for y in range(148, 168) if any(not isbg(a.getpixel((x, y))) for x in range(104, 128))]
cx, cy = (xs[0] + xs[-1]) // 2, (ys[0] + ys[-1]) // 2
a.crop((cx - 8, cy - 8, cx + 8, cy + 8)).convert('RGBA').save(f'{O}/ic_save.png')
PY
fi
echo "Wayhorn DVD Maker art in $OUT"
