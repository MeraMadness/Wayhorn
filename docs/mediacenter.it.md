# Wayhorn Media Center

[![English](https://img.shields.io/badge/lang-English-blue.svg)](mediacenter.md) [![Italiano](https://img.shields.io/badge/lang-Italiano-green.svg)](mediacenter.it.md)

Una ricostruzione nativa del **Media Center di Windows Vista** per Wayhorn: l'interfaccia a schermo intero "da divano" che si
usa con tastiera, mouse, gamepad o telecomando di Media Center. Scritta in C (cairo, pango, libmpv); disposizione, caratteri,
colori e tempi delle animazioni vengono dal markup di Media Center stesso, e grafica, suoni e caratteri dalla **tua**
immagine d'installazione di Vista (in questo repository non c'è niente di Microsoft).

Si apre dal menu Start (**Windows Media Center**) o con `wayhorn-mediacenter` (`--window LxA` per una finestra).

## Cosa fa

| Menu Start | Cosa c'è |
|---|---|
| **Pictures + Videos** | raccolta immagini (cartelle, tag di Raccolta foto, data di scatto), presentazione (dissolvenza, panoramica e zoom, animata), dettagli dell'immagine con Ruota e Ritocca, raccolta video |
| **Music** | raccolta musicale (album, artisti, generi, brani, compositori), in riproduzione, coda, **Visualize** (le stesse visualizzazioni di Wayhorn Media Player, solo col suono di Media Center), radio (radio-browser.info), ricerca |
| **TV + Movies** | **TV in diretta** dalle liste IPTV gratuite e legali ([Free-TV/IPTV](https://github.com/Free-TV/IPTV), di serie il tuo Paese) e dalle tue liste M3U; una **guida** con i programmi (XMLTV); **registrazione** in Recorded TV con ffmpeg; TV registrata; DVD |
| **Online Media** | **games** (vedi sotto) e **Jellyfin** (il tuo server: raccolte, "continua a guardare", punti di ripresa sincronizzati) |
| **Tasks** | impostazioni, Library Setup, masterizza CD/DVD, media only, spegnimento |

In più: combinazioni di colore per lo sfondo (il blu di Media Center, dodici colori, o uno per mese, più scuro di notte), la
barra di riproduzione, i menu More Info (tasto destro, Ctrl+D o il tasto Menu) e le scorciatoie da tastiera di Media Center.

### Giochi (solo emulatori)

**Online Media > games** trova i giochi degli emulatori nelle tue cartelle Giochi (Impostazioni > Library Setup > Games; di
serie `~/Games`, `~/ROMs`, `~/Emulation/roms`, `~/ES-DE/ROMs`, `~/RetroPie/roms`...) e li avvia nell'emulatore giusto. Niente
Steam né giochi PC.

- **25 sistemi**, dal NES alla PS4. Un gioco si riconosce dall'estensione; quelle condivise (`.iso`, `.chd`, `.cue`, `.zip`)
  dalla cartella in cui stanno (`PS2`, `snes`, `gamecube`...), e una `.iso` anche da cosa contiene (PS1/PS2, PSP, GameCube,
  Wii, Xbox). Un `.m3u` fa di più dischi un solo gioco; i giochi PS3/PS4 sono cartelle, col nome preso dal loro PARAM.SFO.
- **Emulatori**: quello dedicato al sistema (nel `PATH`, come Flatpak, o un'AppImage in `~/Apps`, `~/Applications`,
  `~/AppImages`, `~/.local/bin`), altrimenti **RetroArch** con un core adatto.
- **Un tuo lanciatore**: uno script `.sh` eseguibile accanto a un gioco, col nome del gioco o che contiene il suo seriale
  (per esempio `BLUS31197`), lo avvia al posto dell'emulatore - utile per vkBasalt/ReShade o impostazioni particolari.
- **Copertine**: un'immagine accanto al gioco, quelle degli emulatori (PCSX2, DuckStation, RPCS3), di ES-DE o di RetroArch,
  altrimenti **scaricate da sole** da [libretro-thumbnails](https://github.com/libretro-thumbnails) (nessun account).
  **More Info > Change Cover** ne sceglie una da **SteamGridDB** (serve la tua chiave API gratuita: steamgriddb.com >
  Preferences > API, poi Impostazioni > Games) o un'immagine tua; **Default Cover** torna indietro.

## Comandi

| | Tastiera | Gamepad (qualsiasi, tramite SDL2) | Telecomando Media Center |
|---|---|---|---|
| spostarsi | frecce | croce / stick sinistro | frecce |
| OK | Invio | A | OK |
| indietro | Esc / Backspace | B | Back |
| More Info | Menu / Ctrl+D / tasto destro | X | More Info |
| play / pausa | Spazio (nei lettori), Ctrl+P | Y | Play / Pause |
| pagina Start | - | Start / Guide | tasto verde |
| pagina / canale | Pagina su / giù | LB / RB | Ch + / - |
| indietro / avanti veloce | Ctrl+Maiusc+B / F | LT / RT | Rew / Fwd |
| guida, TV, registrazioni, musica, immagini, video | Ctrl+G, T, O, M, I, E | | i loro tasti |
| registra (TV in diretta) | R / Ctrl+R | | Record |
| numero del canale | cifre | | cifre |

Alt+Invio passa da finestra a schermo intero. Un telecomando funziona tramite il kernel (ricevitori eHome/MCE e gli altri con
una keymap rc) o tramite `lircd`.

## Provarlo

1. **Compila e installa Wayhorn** come dice il [README](../README.it.md) (`tools/install.sh`).
2. **La grafica**: quella di Media Center esce da un'immagine di Vista **Home Premium o Ultimate**, insieme al resto:
   `tools/setup-assets.sh /percorso/vista.iso` (lancia anche `tools/extract-mediacenter-assets.sh`; servono `wimlib-imagex`
   e `icoutils`). Senza, Media Center parte ma senza immagini.
3. **Cosa serve**: libmpv, SDL2, sqlite, libexif, taglib, json-glib (per compilare), e i programmi `ffmpeg`, `curl`,
   `parec` / `paplay` (di PipeWire o PulseAudio), `zenity` (scelta di cartelle e immagini), `ffmpegthumbnailer` (miniature
   dei video); facoltativi `jpegtran` (rotazione senza perdita) e gli emulatori per i giochi. `tools/wayhorn-doctor.sh` li
   controlla tutti.
4. Apri **Windows Media Center** dal menu Start. La TV non va configurata (Impostazioni > TV per cambiare Paese o aggiungere
   le tue liste); Jellyfin chiede il server la prima volta; i giochi vengono cercati in `~/Games` e nelle altre cartelle solite.

Se qualcosa va storto, un crash lascia la traccia in `~/.cache/wayhorn/mediacenter/crash-*.txt`.
