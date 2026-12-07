# Windows Vista (Aero) design system

What every Wayhorn window should follow. Every value comes from the Aero visual style on the Vista SP2 DVD
(`sources/install.wim`, image 4: `Windows/Resources/Themes/Aero/aero.msstyles` and its `en-US/aero.msstyles.mui`). They are
read with `tools/msstyles-dump.py`, which writes the full table (4,364 properties, 251 classes) to
`local-assets/wayhorn/design/aero-properties.tsv`. That file stays local, like the rest of `local-assets/`. This page keeps only
the numbers and names.

How to read the values:

- Margins are written **left right top bottom**, the order of the theme's MARGINS struct.
- Sizes are pixels at 96 DPI.
- Fonts are given as **face, point size**. At 96 DPI, 9 pt is 12 px and 12 pt is 16 px. All theme fonts use ClearType.
- *Sizing margins* are the 9-slice borders of a bitmap: corners are kept, edges and middle stretch. *Content margins* are the
  padding between the bitmap's edge and its content.

---

## 1. Typography

Vista uses one family, **Segoe UI**, for everything. Text styles from the theme's `TextStyle` class (the ones task dialogs,
wizards and Control Panel use):

| Role | Font | Colour | Used for |
|---|---|---|---|
| Main instruction | Segoe UI 12 pt | `#003399` | Dialog headline ("Copy File", "There is already a file…") |
| Instruction | Segoe UI 9 pt | `#003399` | Secondary blue heading |
| Body title | Segoe UI Bold 9 pt | `#000000` | Bold label above a block of text |
| Body text | Segoe UI 9 pt | `#000000` | Normal text |
| Secondary text | Segoe UI 9 pt | `#000000` | Detail lines |
| Hyperlink | Segoe UI 9 pt | `#0066CC` | Links |
| Hyperlink, hover | Segoe UI 9 pt, underline | `#3399FF` | |
| Hyperlink, disabled | Segoe UI 9 pt | `#7E859C` | |
| Expanded | Segoe UI 9 pt | `#000000` | "Show details" text |
| Label | Segoe UI 9 pt | `#000000` | |
| Control label | Segoe UI 9 pt | `#0066CC` | (disabled `#7E859C`) |

System fonts (`sysmetrics`): caption, small caption, menu, status bar, message box and icon titles are all **Segoe UI 9 pt**.

Other font roles in the theme:

| Where | Font | Colour |
|---|---|---|
| Command link title | Segoe UI 12 pt | normal `#151C55`, hover `#074AE5`, pressed `#062073`, disabled `#7E859C` |
| Command link note | Segoe UI 9 pt | `#808080` |
| Start menu user name | Segoe UI 12 pt | `#FFFFFF` |
| Start menu "All Programs" | Segoe UI Bold 9 pt | `#000000` |
| Taskbar group count | Segoe UI Bold 9 pt | `#FFFFFF` |
| Alt+Tab title | Segoe UI 12 pt, glow size 12, intensity 305 | `#000000` |
| Password dot | U+25CF (●), Segoe UI 9 pt | |

**Text on glass.** Text drawn on the Aero frame has no shadow. It sits on a soft white **glow**, theme property `TEXTGLOWSIZE`:

- Window caption: glow size 12, intensity 305.
- Wizard title bar: glow size 12, intensity 250.
- Title of a maximized window: no glow, white text.
- Caption text colour: active `#000000`, inactive `#434E54`.

---

## 2. Colour

### System colours (the `sysmetrics` palette)

| Name | Value | | Name | Value |
|---|---|---|---|---|
| Window | `#FFFFFF` | | Window text | `#000000` |
| Button face / 3D face | `#F0F0F0` | | Button text | `#000000` |
| Button highlight | `#FFFFFF` | | Button shadow | `#A0A0A0` |
| 3D light | `#E3E3E3` | | 3D dark shadow | `#696969` |
| Highlight (selection) | `#3399FF` | | Highlight text | `#FFFFFF` |
| Menu highlight | `#3399FF` | | Menu / menu bar | `#F0F0F0` |
| Hot tracking (links) | `#0066CC` | | Grey text | `#808080` |
| Tooltip back | `#FFFFE1` | | Tooltip text | `#000000` |
| Active caption | `#99B4D1` | | Gradient active caption | `#B9D1EA` |
| Inactive caption | `#BFCDDB` | | Gradient inactive caption | `#D7E4F2` |
| Inactive caption text | `#434E54` | | Caption text | `#000000` |
| Active border | `#B4B4B4` | | Inactive border | `#F4F7FC` |
| Window frame | `#646464` | | App workspace | `#ABABAB` |
| Scrollbar | `#C8C8C8` | | Desktop background | `#000000` |

The caption colours are used only when glass is off (Basic and Classic). With Aero on, the frame is the DWM glass.

### Surfaces

| Surface | Fill | Border |
|---|---|---|
| Dialog content (task dialog primary panel, wizard content) | `#FFFFFF` | — |
| Dialog button strip / footnote (task dialog control pane) | `#F0F0F0` | 2 px separator above the footnote |
| Edit box, combo box | `#FFFFFF` | 1 px `#ABADB3` |
| List view, tree view, list box | `#FFFFFF` | 1 px `#828790` |
| Toolbar | `#F0F0F0` | — |
| Flyout window / its link area | `#FFFFFF` / `#F0F0F0` | — |
| Control Panel content | `#FFFFFF`; divider line `#CCCCCC` | |
| Control Panel navigation pane | vertical gradient `#416FA6` → `#6CB96E`; divider `#65A296` | |
| Control Panel banner | `#FFFFC6` | |
| Explorer task-pane group | `#F0F1F5`, white border; heading text `#265CC0` | |
| Explorer bar background | vertical gradient `#C4C8D4` → `#B1B3C8` | |
| Track bar channel | `#E3E7EC` | 1 px `#E3E7EC`; tick marks `#C4C4C4` |
| Start menu left column | `#F4F4F4`; program text `#282828`, captions `#5A5A5A` | |
| Start menu right column | on glass; text `#FFFFFF` | |
| Start menu balloon | `#FFE599`, text `#000000` | |
| Aero Wizard tab colour | `#4C85C7` | |

### Accents

| What | Colour |
|---|---|
| List view icon glow (hot icon) | `#3F76B3` |
| Progress bar fill hint | `#52D763` (Vista green); track border `#686868` |
| Taskbar button flashing | `#80FFFF`; flashing group menu `#FFC05B` |
| Explorer bar close button accent | `#FF795F` |
| Command link accent | `#C8FAFF` |
| Start menu "new program" highlight | `#FFC83C` |
| Edge colours (globals) | light `#B4B4B4`, highlight `#F4F7FC`, shadow `#B4B4B4`, dark shadow `#646464`, fill `#DCDCDC` |

### Glass (DWM)

| Value | |
|---|---|
| Default colorization | `0xFFDFDFDF` (theme `COLORIZATIONCOLOR` −2105377). The Personalize "Window Color" page picks the tint the user sees. |
| Glass glow colour | `#FFFFFF` |
| Caption-button opacity | normal 80 %, hover 45 % (colorization 100 % / 55 %). Maximized: colorization 40 % on hover. |
| Other frame layers | 90 / 40 / 50 / 20 %, 75 %, 100 / 50 % (DWMWindow parts 40, 34/42, 44) |

The `DWMWindow` part numbers are not in the public uxtheme headers, so the dump prints them as numbers. Only the opacities are
certain. Which number is which caption button still has to be matched against the frame bitmaps.

---

## 3. Metrics

### Window frame (`sysmetrics`)

| | |
|---|---|
| Caption button | 19 × 19 (small caption 17 × 17) |
| Sizing border | 1 px, plus **4 px padded border** (Vista's thick glass edge) |
| Scroll bar arrow button | 17 × 17 |
| Flat menus | yes |
| Taskbar height (Wayhorn) | 30 px (`BAR_H`) |

### Controls

| Control | Measure |
|---|---|
| Push button | 9-slice 4 4 4 4; content 3 3 3 3; minimum 10 × 5. Text `#000000`, disabled `#838383`. Six bitmap states: normal, hot, pressed, disabled, default, default-animating. |
| Dialog button | 23 px high (Aero Wizard `BUTTON` height). Wayhorn's dialogs use 73 × 23, matched on screenshots. |
| Radio and checkbox | disabled text `#808080`; check box has 20 bitmap states |
| Edit, combo | 1 px border `#ABADB3`; cue banner italic `#575757`; disabled fill `#B1CEED`, text `#808080` |
| Progress bar | normal size 100 × 18; track 9-slice 9 9 7 6; fill 9-slice 25 25 7 6 (partial 62 62 7 6); chunk 6 px; marquee (move overlay) 127 × 18; animation 30 fps, 12 px/frame, 500 ms, 1000 ms pause |
| Task dialog progress bar | 15 px high |
| List view group header | content 10 10 2 3; heading `#003399` |
| Menu | bar item border 4; popup border 4; popup item gutter 20 |
| Back / Forward orbs | 30 × 30 |
| Task dialog expando button | 19 × 21 |

### Layouts

**Task dialog** (Copy File, Delete, Replace and every Vista message box):

```
+--------------------------------------------------+
| primary panel  #FFFFFF  padding 10 10 10 10      |
|  [icon]  main instruction (Segoe UI 12, #003399) |
|          content text   (Segoe UI 9, #000000)    |
|          command links / radio buttons (10 left) |
|          progress bar 15 px                      |
+--------------------------------------------------+
| control pane  #F0F0F0  padding 10 10 0 0         |
|  [v] verification text (10 left)   [OK][Cancel]  |
|  button section 22 left, button wrapper 6 left   |
+==================================================+  2 px separator
| footnote pane  #F0F0F0  padding 10 10 0 0        |
+--------------------------------------------------+
```

The main icon has 10 px on its right; the image column is 20 px wide.

**Aero Wizard:**

- Title bar on glass: content 0 30 0 2, title glow 12.
- Header area: white, content 38 19 19 19.
- Content area: white, content 38 19 0 19.
- Command area: 1 px line on top, content 10 10 9 9.
- Buttons are 23 px high.

**Explorer navigation pane** (measured on a Vista screenshot; bitmaps from `Explorer::TreeView`):

- **Favorite Links:** links in 22 px rows. When Folders is open, Vista shows three links plus "More »"; the other links go in
  More's menu.
- **Folders bar:**
  - a 4 px groove (white, `#F0F0F0`, `#F0F0F0`, white);
  - a 21 px bar with "Folders" and a chevron in `#003399` (v when open, ^ when closed);
  - a 1 px `#E9E9E9` line under the bar.

  Closed, the bar sits at the bottom. Open, it moves up under the links, and dragging it resizes the links part.
- **Tree:** 19 px rows. Item states are bitmaps drawn 9-slice with 3 px margins: hot, selected, selected without focus (grey) and
  hot + selected.
- **Expand triangles:** 16 × 16, hollow when closed and filled when open, with a blue hot version. They fade in only while the
  pointer is over the pane, and folders without sub-folders have none.

**Start menu** (`StartPanel` default sizes):

| Part | Size |
|---|---|
| Whole panel | 406 × 440 |
| Program list (left) | 261 × 383 |
| "All Programs" row | 261 × 30 |
| Search box row | 261 × 37 |
| Places list (right) | 145 × 332 |
| User pane | 145 × 75; picture 64 × 64 |
| Log-off buttons | 145 × 33 |

---

## 4. Motion

Vista animates state changes with short cross-fades. The theme lists them in `TRANSITIONDURATIONS`, a from-state × to-state
table in milliseconds.

The durations below are the most common values in each table, not a cell-by-cell reading.

| Control | Typical durations |
|---|---|
| Push button | 225 ms into hover, 150 ms to pressed, 150 ms back, 1000 ms for the default-button pulse |
| Radio button | 225 / 150 ms |
| Check box | 100 ms between check states, 225 ms for hover |
| Progress bar | 500 ms fill animation; marquee every 1000 ms |

Rule of thumb: **hover in 225 ms, press 150 ms, pulse 1000 ms**, linear cross-fade between the two state bitmaps.

---

## 5. Imagery

- Every control is a bitmap from the theme (`IMAGE_n` in the dump), stretched with its sizing margins, never drawn with vectors.
  The bitmaps are extracted into `local-assets/extracted/msstyles/aero.msstyles_IMAGE_n`.
- Icons come at 16, 32 and 48 px (256 px for big views). Dialogs use 32 px; Copy File uses 48 px.
- Glyphs (combo arrow, header drop-down, scroll arrows) are image glyphs with their own transparency.

---

## 6. Regenerating

```sh
tools/setup-assets.sh /path/to/vista.iso     # extracts the theme along with everything else
tools/msstyles-dump.py                       # -> local-assets/wayhorn/design/aero-properties.tsv
grep -P '^Button\tPUSHBUTTON' local-assets/wayhorn/design/aero-properties.tsv
```

`tools/msstyles-schema.tsv` maps the theme's numbers to the uxtheme names of properties, parts, states and enum values.
