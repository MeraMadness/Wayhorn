# WMP11 art catalogue (local-assets/wayhorn/wmp, from wmploc.dll resource type 257 + type 2 bitmaps)

Extracted by tools/extract-wmp-assets.sh. File names are the resource ids.

png/ (RGBA)
- Transport (42x43 / 53x25 / 25x25 states normal/hover/pressed/disabled): play 4162-4163 (+14162/24162 variants), pause 4164-4165, stop 4179-4180,
  prev 4168-4169 (53x25 4166-4169 = next/prev), rewind/fast-forward 4170-4173, shuffle 4174-4175, repeat 4176-4177, DVD 4178, mute/volume 4620-4725, switch-view 4179-4184.
  Big round play orb 4161 (200x200 template), pause orbs 436-438 (142x39 strips), transport pill 4153-4155 (182x51), seek/volume sliders 2100-2114, 3881-3884, 12164-12165.
- Disc types (21x21 and 96x96): CD, CD-R, CD-RW, CD-ROM, DVD, DVD-R, DVD-RW, DVD-RAM, DVD-ROM 5255-5263 / 5504-5512 (Burn/Rip tab disc icons), drive 5514, device 5515/5547.
- Stars (14x14): rating states 5524-5531.
- Library tiles (192x192 glass icons): music 29511-29520, album 29510, artist 29514/29546, genre 29512, year 29530, rating 29526, playlist 29533/29544, pictures 29531-29534,
  video 29538-29557, TV/recorded 29548-29553, tag 29574, sync 29568-29569, download 29540/29575, lock 29521, CD/DVD 29510/29564.
- Named art: ART (album-art placeholder 254x233), DVD, FOLDER, PHOTO, LISTVIEWHEADER, CHECKBOXES, SEARCH (magnifier states), MAINBUTTON (nav button 64x22), PUSHBUTTON, PROGRESS, CHICKLETS, CLEAR.
- Sprite strips 5600-5626, 35600-35626 (256x15 / 640x15): the transport glyph rows used by the skin engine.
gif/ 26 small animated/static GIFs converted to PNG (busy indicators).
bmp/ 376 older 8-bit bitmaps (toolbars, tree glyphs) converted to PNG with alpha.
ico/ 800+ icons (every size) from wmploc.dll and wmp.dll.

Not found in these DLLs: the black glossy navigation bar and the blue "selected tab" bitmaps; WMP11 builds them from the MAINBUTTON strips and
gradients in the XML skin text (wmploc XMLWRITE/XML resources), so phase 1 draws the bar procedurally from the VM reference (local-assets/ref/wmp11-library.png)
and uses the extracted art for everything else.

## Cut from the reference VM (local-assets/wayhorn/wmp/vm, not reproducible by the extraction script)
The Vista install image does not hold the back/forward orbs, the glossy transport orb or the flag; they are cropped (circular alpha mask) from 1:1 screenshots
of WMP11 running in the user's Vista VM: nav_back.png, nav_fwd.png, orb_play.png, orb_pause.png, flag.png. The navigation bar's row-by-row colours and the
selected-tab gradient are sampled numbers in shell/wmp.c (nav_rows, tab_rows). Before publishing, either document how to capture these from a Vista VM or
replace them with the extractable art.
ui/*.png: 16x16 tree icons chosen from wmploc.dll icon groups (recent 464, artist 603, album 605, songs 601, genre 471, year 476, video 615, playlist 616, new playlist 474).

## Personalization assets cut from the VM (local-assets/wayhorn/personalize)
pos0..pos4.png (the five Desktop Background position previews, 69x54 incl. shadow) and cp16.png (the Control Panel icon of the address bar) come from 1:1 VM screenshots like the WMP orbs.
