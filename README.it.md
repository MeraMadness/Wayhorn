# Wayhorn

[![English](https://img.shields.io/badge/lang-English-blue.svg)](README.md) [![Italiano](https://img.shields.io/badge/lang-Italiano-green.svg)](README.it.md)

Wayhorn (Wayland + Longhorn, il nome in codice di Vista) è un ambiente desktop per Linux nello stile di Windows Vista (Aero),
scritto in C: un compositor wlroots 0.20 + scenefx più i client layer-shell della shell. È pensato come una copia 1:1 per
nostalgia; texture e disposizione seguono Vista e il riferimento di VistaThemePlasma, con la grafica originale di Vista
caricata al momento dal **tuo** supporto d'installazione.

## Screenshot

<p align="center"><a href="docs/screenshots/02-startmenu.png"><img src="docs/screenshots/02-startmenu.png" width="860" alt="Il desktop di Wayhorn con il menu Start aperto"></a></p>

<table>
<tr>
<td align="center"><a href="docs/screenshots/03-explorer.png"><img src="docs/screenshots/03-explorer.png" width="420" alt="Esplora risorse"></a><br><sub>Esplora risorse</sub></td>
<td align="center"><a href="docs/screenshots/04-wmp.png"><img src="docs/screenshots/04-wmp.png" width="420" alt="Media Player"></a><br><sub>Media Player</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/05-photos.png"><img src="docs/screenshots/05-photos.png" width="420" alt="Raccolta foto"></a><br><sub>Raccolta foto</sub></td>
<td align="center"><a href="docs/screenshots/07-internet-explorer.png"><img src="docs/screenshots/07-internet-explorer.png" width="420" alt="Internet Explorer (Firefox vestito da IE9)"></a><br><sub>Internet Explorer (Firefox vestito da IE9)</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/08-alt-tab.png"><img src="docs/screenshots/08-alt-tab.png" width="420" alt="Alt+Tab, stile Windows 7"></a><br><sub>Alt+Tab, stile Windows 7</sub></td>
<td align="center"><a href="docs/screenshots/09-alt-tab-peek.png"><img src="docs/screenshots/09-alt-tab-peek.png" width="420" alt="Alt+Tab con Aero Peek"></a><br><sub>Alt+Tab con Aero Peek</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/10-flip3d.png"><img src="docs/screenshots/10-flip3d.png" width="420" alt="Flip 3D (Win+Tab)"></a><br><sub>Flip 3D (Win+Tab)</sub></td>
<td align="center"><a href="docs/screenshots/06-personalize.png"><img src="docs/screenshots/06-personalize.png" width="420" alt="Personalizzazione"></a><br><sub>Personalizzazione</sub></td>
</tr>
</table>

Il desktop con la sola Sidebar: [01-desktop.png](docs/screenshots/01-desktop.png). Tutti fatti a 1920x1080 in una sessione
headless, con la grafica ricavata da un'installazione di Vista come descritto in [Grafica](docs/assets.md).

## Provarlo in breve

1. Serve un'immagine disco di **Windows Vista** tua (ISO o `sources/install.wim`): Wayhorn non contiene grafica Microsoft e la
   ricava da lì. Per Media Center serve un'edizione **Home Premium o Ultimate** (l'immagine 4, Ultimate, è quella predefinita).
2. `tools/wayhorn-doctor.sh` dice cosa manca alla tua distribuzione (con `--install` lo installa); wlroots 0.20 e scenefx
   0.5, se la distribuzione non li ha, li compila `tools/build-deps-from-source.sh`.
3. `tools/setup-assets.sh /percorso/vista.iso` estrae la grafica in `local-assets/` (che non va mai pubblicata).
4. `tools/install.sh` compila e installa tutto (chiede sudo solo per la parte di sistema); poi alla schermata di accesso
   scegli la sessione **Wayhorn Desktop** (o `tools/dev-run.sh` per provarlo in una finestra dentro la tua sessione).

Circa 270 file della grafica (marcati `manual` in `tools/assets-manifest.txt`) non vengono da risorse di Vista ma sono stati
ritagliati a mano: senza, i programmi partono lo stesso ma quelle parti sono più semplici.

## Documentazione

- [Grafica (local-assets)](docs/assets.md): come ricavare la grafica di Vista dal tuo supporto d'installazione, che il repository non contiene.
- [Design system di Vista](docs/design-system.md): caratteri, colori, misure, disposizioni e animazioni del tema Aero, letti dal tuo `aero.msstyles` con `tools/msstyles-dump.py`.
- [Altre distribuzioni](docs/distros.md): `tools/wayhorn-doctor.sh`, cosa controlla e i comandi d'installazione per distribuzione.
- [Portatili e touch](docs/laptops.md): tasti di volume, luminosità e lettore, touchpad e touchscreen.
- [Gadget della Sidebar](docs/gadgets.md): scrivere un gadget tuo (vedi `examples/gadgets/`).
- [Pubblicare una versione](docs/releasing.md): le sezioni del changelog, i tag e le release di GitHub, con `tools/release.sh`.
- [Media Center](docs/mediacenter.it.md): Wayhorn Media Center: cosa fa (TV, guida, registrazione, Jellyfin, giochi degli emulatori), i comandi (tastiera, gamepad, telecomando) e come provarlo.
- [Il clone di Windows Media Player 11](docs/wmp11-design.md) e [la sua grafica](docs/wmp11-assets.md) (in inglese).

Il resto della documentazione è in inglese.

## Tema di icone

I temi di icone e cursori del repository separato di VistaThemePlasma funzionano così come sono (niente KDE: sono temi freedesktop normali):

```sh
git clone https://gitgud.io/aeroshell/vtp/vistathemeplasma-icons
mkdir -p ~/.local/share/icons
cp -r vistathemeplasma-icons/"Windows Vista Aero" vistathemeplasma-icons/vista-aero-drop ~/.local/share/icons/
```

`Windows Vista Aero` viene trovato da solo; `tools/wayhorn-session.sh` usa i cursori `vista-aero-drop` se ci sono (oppure imposta `XCURSOR_THEME`). In generale:

installa un tema di icone in stile Vista (qualsiasi tema freedesktop) in `~/.local/share/icons`, `~/.icons` o `/usr/share/icons`. Viene preso da solo se il nome contiene `vista` o `aero`; altrimenti indicalo con `WAYHORN_ICON_THEME=<nome>` o con un file di una riga `~/.config/wayhorn/icon-theme`. Il tema (e i temi da cui eredita, `Inherits`) vince sul tuo tema GTK per barra delle applicazioni, menu Start, area di notifica, barre del titolo e desktop. Le icone fisse del desktop (cartella utente, Computer, Rete, Cestino, Pannello di controllo) usano `user-home`, `computer`, `network-workgroup`, `user-trash`, `preferences-system` del tema, e per ciò che manca ripiegano sulle icone estratte da `imageres.dll`.

## Suoni

I temi di suoni di VistaThemePlasma si installano come le icone (sono temi di suoni freedesktop normali):

```sh
git clone https://gitgud.io/aeroshell/vtp/vistathemeplasma-sounds
mkdir -p ~/.local/share/sounds
cp -r vistathemeplasma-sounds/"Windows Vista Default" ~/.local/share/sounds/
```

Viene usato qualsiasi tema in `~/.local/share/sounds` o `/usr/share/sounds` con `vista` nel nome (preferito `Default`; si cambia con `WAYHORN_SOUND_THEME=<nome>`). Suonano con `paplay`; `WAYHORN_NO_SOUND=1` toglie tutto. Eventi: suono di accesso all'avvio della sessione, di disconnessione alla fine, il "ding" quando lasci il cursore del volume, batteria scarica (20 %) e critica (10 %).

## Compilazione

Wayhorn richiede **wlroots 0.20** e **scenefx** (`0.5+` / git, compilato contro wlroots 0.20).

Per ogni distribuzione: `scenefx` deve venire **prima** di `wlroots` nell'ordine di link (in `meson.build` è già così): entrambi esportano `wlr_scene_*`, e l'ordine sbagliato spegne senza dirlo sfocatura, ombre e angoli arrotondati.

### Gentoo

```sh
emerge -av gui-libs/wlroots gui-libs/scenefx   # scenefx 9999 da ::guru (serve per wlroots 0.20)
meson setup build && ninja -C build
```

### Arch Linux

`wlroots0.20` è in `extra`, e `scenefx0.5` è nell'AUR:

```sh
sudo pacman -S --needed base-devel git meson ninja wlroots0.20
yay -S scenefx0.5
meson setup build && ninja -C build
```

### Fedora

```sh
sudo dnf install gcc git meson ninja-build wlroots-devel scenefx-devel
meson setup build && ninja -C build
```

### Void Linux

```sh
sudo xbps-install -S base-devel git meson ninja wlroots0.20-devel scenefx-devel
meson setup build && ninja -C build
```

### Alpine Linux (e altri sistemi musl)

Alpine 3.25 ha tutto come pacchetti; `tools/wayhorn-doctor.sh --install` aggiunge il resto. Void musl e Gentoo musl si
compilano come le loro versioni glibc (vedi [Altre distribuzioni](docs/distros.md)).

```sh
doas apk add build-base meson samurai pkgconf wlroots0.20-dev scenefx-dev
meson setup build && ninja -C build
```

### Facoltativo: il Prompt dei comandi

`wayhorn-cmd` (il Prompt dei comandi) è nativo quando c'è libvterm (`vterm.pc`: su Gentoo `dev-libs/libvterm`, che Neovim
installa già): disegnato da Wayhorn, senza GTK né VTE. Senza libvterm è quello più vecchio GTK 4 + VTE (`vte-2.91-gtk4`), e
senza nessuno dei due (o con `meson setup build -Dvte=disabled` e senza libvterm) `wayhorn-cmd` apre il tuo terminale, nella
stessa cartella e con lo stesso comando: `$WAYHORN_TERMINAL` se c'è, altrimenti `xdg-terminal-exec`, `$TERMINAL`, kitty, foot,
alacritty, wezterm, konsole, gnome-terminal, ptyxis, kgx, xfce4-terminal o xterm.

### Condivisione dello schermo (OBS, browser, videochiamate)

La condivisione passa da `xdg-desktop-portal-wlr` (0.8 o più recente). Lancia una volta `tools/setup-portal.sh` (senza root):
installa le impostazioni del portale, così condividere apre la finestra "Share your screen" di Wayhorn, con gli schermi e le
finestre aperte. Una singola finestra viene catturata da sola, senza cornice né ciò che la copre.

### Modalità scura

Personalizzazione > Colore e aspetto delle finestre > "Dark mode": Light, Dark o Automatic (come dice il sistema: il
`color-scheme` di GNOME impostato su prefer-dark, o un `GTK_THEME` che finisce con `:dark`). Si salva come `dark=0|1|2` in
`~/.config/wayhorn/appearance`, e i programmi la seguono subito. Le combinazioni di colori classiche restano chiare.

### Extra a runtime

Facoltativi, ciascuno solo per la funzione indicata: `7zip` / `p7zip` (archivi e immagini disco in Esplora risorse, importare stili della shell), `zenity` (selettori di file in Personalizzazione e Media Center), `bsdtar` o `zip` (esportare stili della shell), `wine` (giochi e programmi di Vista), `xdg-utils`.

## Grafica (privata, mai nei commit)

La grafica dei gadget della Sidebar viene dalla tua immagine d'installazione: `tools/extract-sidebar-assets.sh` (servono `wimlib-imagex`, icoutils e Pillow).

L'animazione dei fogli che volano della finestra Copia: `tools/extract-copy-anim.sh` (servono `wimlib-imagex`, icoutils, `ffmpeg` e Pillow).

La grafica di Esplora giochi (trofeo, icone della barra dei comandi, bollini PEGI) allo stesso modo: `tools/extract-games-assets.sh`.

`local-assets/` è in `.gitignore`: la grafica di Microsoft non si può pubblicare, quindi ognuno la ricava dalla propria
immagine di Windows Vista, con un comando:

    tools/setup-assets.sh /percorso/vista.iso [indice-immagine] [IE9-WindowsVista-x86-enu.exe]

Estrae dall'immagine tutti i file che può (temi, cursori, caratteri, sfondi, suoni, e le icone e bitmap elencate in
`tools/assets-map.txt`, una regola per file) e, con l'installer di IE9 per Vista, anche l'aspetto di Internet Explorer.
`tools/setup-assets.sh --check` elenca cosa manca ancora. Alcuni file non sono semplici risorse di Vista (cornici composte
dallo stile visivo, ritagli da screenshot di un Vista vero, skin fatte a mano): sono marcati `manual` in
`tools/assets-manifest.txt`, e `tools/assets-private-pack.sh` li sposta tra le tue macchine. `tools/match-manual-assets.py`
(per sviluppatori) cerca i file manuali dentro i binari di Vista e aggiunge una regola per ognuno che trova identico.

## Avvio

    tools/dev-run.sh          # dentro la tua sessione Wayland attuale (il modificatore è Alt)
    tools/wayhorn-session.sh    # una sessione vera (il modificatore è il tasto Windows)

## Schermata di accesso (greetd)

`tools/install.sh` (come utente normale) fa tutto: compila, installa nel sistema (chiedendo sudo), prepara il portale per la
condivisione dello schermo e le voci del menu Start, e riavvia la shell se Wayhorn è in esecuzione.
`sudo tools/uninstall-system.sh` lo toglie (le tue impostazioni restano).

`tools/install-system.sh` (da root, non viene lanciato da solo) installa i programmi e la grafica privata in `/usr/local`,
scrive `wayhorn-session` e `wayhorn-greeter-session` e aggiunge la sessione "Wayhorn Desktop". Per la schermata di
accesso di Vista installa greetd (`emerge gui-libs/greetd`), copia `tools/greetd/config.toml` in `/etc/greetd/` e attiva
greetd al posto del tuo display manager. Il greeter elenca gli utenti che possono accedere, controlla la password tramite
greetd (PAM) e avvia la sessione. `WAYHORN_GREETER_PICK=1` mostra sempre i riquadri degli utenti.

## Cosa contiene

| programma | ruolo |
| --- | --- |
| `wayhorn-compositor` | cornici di vetro delle finestre (sfocatura, ombra, angoli), titolo e icona, pulsanti della barra del titolo, sposta/ridimensiona/ingrandisci/riduci, Flip 3D, layer-shell, foreign-toplevel |
| `wayhorn-taskbar` | pulsante Start, avvio veloce, pulsanti delle attività, area di notifica (host/watcher StatusNotifier + dbusmenu), indicatori di volume e rete, orologio, tooltip |
| `wayhorn-startmenu` | menu Start (sempre residente, aperto con un segnale): programmi fissati/recenti/tutti, ricerca, collegamenti, menu di spegnimento |
| `wayhorn-clock` | riquadro dell'orologio: calendario + orologio analogico |
| `wayhorn-volume`, `wayhorn-network` | riquadri dell'area di notifica |
| `wayhorn-desktop` | icone del desktop: cartella utente, Computer, Rete, Cestino, Pannello di controllo, poi tutto ciò che c'è in `~/Desktop` (cartelle, file, lanciatori `.desktop`); clic seleziona, doppio clic apre, trascina per disporre (posizioni in `~/.config/wayhorn/desktop-layout`), menu col tasto destro (Aggiorna, Nuova cartella, Nuovo documento di testo, Apri terminale qui, Personalizza; Apri/Elimina su un'icona) |
| `wayhorn-explorer --games` | Esplora giochi, impaginato come quello di Vista (lo apre il pulsante Giochi del menu Start): un riquadro grande per ogni lanciatore `.desktop` della categoria Game (Steam e gli altri di rete esclusi), viste Riquadri / Dettagli, colonne ordinabili, ricerca, immagine del gioco selezionato, classificazioni ed editore/sviluppatore/versione, dettagli al passaggio del mouse, doppio clic o Invio per giocare, menu Gioca / Opzioni / Strumenti. "Ultima partita" è in `~/.config/wayhorn/games-played`; Opzioni può spegnere la cronologia o mostrare solo i giochi Windows `wayhorn-*`. I dettagli dei giochi di Vista vengono da una tabella letta dal vero Esplora giochi |
| `wayhorn-explorer` (archivi e immagini disco) | zip, 7z, rar, tar.*, cab, iso, img/ima, dmg, wim, vhd... si aprono come cartelle (doppio clic; sola lettura, niente viene montato): sfoglia, apri un file (estratto in `~/.cache/wayhorn/arc`), Copia / trascina fuori, **Estrai tutto** (barra dei comandi, tasto destro) con la finestra di destinazione di Vista, avanzamento e richiesta di password. Serve 7-Zip (`7zz`, `7z` o `7za`; Gentoo `app-arch/p7zip`) |
| `wayhorn-sidebar` | sidebar ancorata, una copia di quella di Vista: senza pannello, Orologio / Titoli dei feed / Presentazione con la grafica originale, la pillola +, un pulsante di chiusura al passaggio e i controlli della presentazione; anche Calendario (la pagina del giorno), Misuratore CPU e Note usano la grafica di Vista, Meteo si attiva con `WAYHORN_WEATHER_LOCATION`; si aggiungono tutti dalla raccolta. Titoli dei feed mostra un vero feed RSS/Atom quando è impostato `WAYHORN_FEED_URL` (o la prima riga di `~/.config/wayhorn/feed`), quattro per pagina come Vista; trascina un gadget per riordinarlo (`~/.config/wayhorn/sidebar`). La presentazione usa `~/Pictures` (o `WAYHORN_SLIDESHOW_DIR`, altrimenti l'immagine di esempio di Vista) |
| `wayhorn-gadgets` | la Raccolta gadget (la apre il + della sidebar): selezione, doppio clic o Invio aggiunge un gadget |
| `wayhorn-lock` | blocco dello schermo (ext-session-lock-v1 + PAM): la schermata di accesso di Vista con riquadro utente e campo password |
| `wayhorn-greeter` | la schermata di accesso per greetd (riquadri utente, password, menu di spegnimento), avviata con `wayhorn-compositor --greeter` |
| `wayhorn-wallpaper` | livello dello sfondo, uno per monitor |
| `wayhorn-cleanmgr` | Pulizia disco, come quella di Vista: cache dei browser e dei gestori di pacchetti, Cestino, file temporanei vecchi, miniature, report errori; con "Files from all users" (tramite la UAC) anche le cache dei pacchetti del sistema, i dump di memoria e i log vecchi |
| `wayhorn-services` | Servizi, come services.msc di Vista: i servizi di OpenRC o systemd, da avviare, fermare e impostare su Automatico, Manuale o Disabilitato (tramite la UAC), con descrizioni e dipendenze |
| `wayhorn-eventvwr` | Visualizzatore eventi, come eventvwr.msc di Vista: gli eventi di journald o dei file syslog (Applicazione, Sicurezza, Installazione dal gestore di pacchetti, Sistema, il kernel e gli altri log di /var/log), Panoramica e riepilogo, filtri, Trova, Proprietà evento, Salva eventi con nome |
| `wayhorn-mblctr` | Centro PC portatile, come quello di Vista: luminosità, volume, batteria e piano energetico, wireless, schermi esterni e presentazioni, una casella ciascuno |
| `wayhorn-mediacenter` | Wayhorn Media Center, il Media Center di Vista: immagini, video, musica con visualizzazioni, TV dalle liste IPTV gratuite con guida e registrazione, Jellyfin, giochi degli emulatori; tastiera, gamepad e telecomandi Media Center ([docs/mediacenter.it.md](docs/mediacenter.it.md)) |

Scorciatoie (Mod = Alt in una finestra, il tasto Windows in una sessione vera): tocca Win = Start, Mod+Tab = Flip 3D
(rilascia Mod per scegliere, Tab/Maiusc+Tab/frecce per scorrere, Invio o clic per scegliere, Esc per annullare; le schede si
aggiornano dal vivo), Mod+D = mostra desktop, Mod+E = cartella home, Mod+L = blocca, Mod+Sinistra/Destra = affianca a metà,
Mod+Su = ingrandisci, Mod+Giù = ripristina/riduci, Mod+Invio = terminale, Mod+Esc = esci.
Aero Snap: trascina la barra del titolo di una finestra sul bordo sinistro/destro (metà schermo), in un angolo (un quarto) o
in alto (ingrandisci); un'anteprima di vetro mostra dove andrà, e trascinare via una finestra affiancata o ingrandita le
rende la sua misura.
Aero Shake: scuoti una finestra per la barra del titolo per ridurre tutte le altre; scuotila di nuovo per farle tornare.
Aero Peek: passa sull'icona Mostra desktop per vedere attraverso tutte le finestre; fermati sull'anteprima di una finestra
nella barra per vedere solo quella.
Le finestre sono animate: compaiono e crescono all'apertura, svaniscono alla chiusura, e si rimpiccioliscono verso il loro
pulsante nella barra quando le riduci (`WAYHORN_NO_ANIM=1` le spegne, `WAYHORN_ANIM_SLOW=10` le rallenta per il debug).
`SIGUSR1` apre/chiude Flip 3D, `SIGUSR2` lo fa scorrere (il pulsante "Passa da una finestra all'altra" della barra manda SIGUSR1).

Più monitor: come in Vista, barra delle applicazioni, sidebar e icone del desktop stanno sul monitor principale e ogni monitor
ha il suo sfondo; le finestre si aprono, si ingrandiscono e si affiancano sul monitor sotto il puntatore, e il menu Start si
chiude con un clic su qualsiasi monitor. Scollegando un monitor le sue finestre passano al principale, e la shell lo segue se a
sparire è il principale. Il principale è l'uscita in alto a sinistra, a meno che `WAYHORN_PRIMARY_OUTPUT` o la prima riga di
`~/.config/wayhorn/primary-output` ne indichino un'altra. Ogni uscita usa la sua risoluzione nativa alla frequenza più alta;
per cambiare questo o la disposizione usa Impostazioni schermo (Personalizzazione > Impostazioni schermo: risoluzione,
disposizione, monitor principale, frequenza in Impostazioni avanzate, con il controllo di 15 secondi "mantenere queste
impostazioni?" di Vista) o qualsiasi client `wlr-output-management` come `wlr-randr` o kanshi; `wlopm` mette i monitor in
standby. Ciò che applicano si salva in `~/.config/wayhorn/monitors`, una riga per uscita (ogni chiave è facoltativa), che puoi
anche modificare a mano:

    DP-1 mode=3440x1440@180 pos=0,0
    DP-2 mode=1920x1080@165 pos=3440,0 scale=1.25 transform=90
    HDMI-A-1 disabled

Il menu Start è un processo residente (`wayhorn-startmenu --daemon`, avviato con la sessione): lanciare di nuovo
`wayhorn-startmenu` lo apre o chiude soltanto, così si apre subito. `WAYHORN_SM_DEBUG=1` stampa i tempi di disegno. Per lo
sviluppo c'è un IPC su `$XDG_RUNTIME_DIR/wayhorn-compositor.<WAYLAND_DISPLAY>.sock` (datagrammi: `ptr <x> <y>`, `btn <0|1>`,
`key <codice evdev> <0|1>` muovono il puntatore e la tastiera del compositor stesso, così i test annidati non toccano
l'input dell'host). Annidato con due monitor: `WLR_WL_OUTPUTS=2 build/wayhorn-compositor`.

Il riquadro Elementi recenti del menu Start elenca i file più recenti da `~/.local/share/recently-used.xbel`.

Bluetooth: l'area di notifica ha un'icona Bluetooth (tramite BlueZ sul bus di sistema) il cui menu accende o spegne
l'adattatore, connette e disconnette i dispositivi associati (un segno di spunta indica quelli connessi), ne associa di nuovi
("Add a Bluetooth device...", tramite `bluetoothctl`) e apre blueman/blueberry se installati. I dispositivi audio come una
soundbar compaiono poi come uscite di PipeWire.

Tastiera: layout italiano e poi americano, si cambia con Alt+Maiusc. Si modifica in `~/.config/wayhorn/keyboard`
(`layout=it,us`, `variant=`, `options=grp:alt_shift_toggle`; nomi xkb), letto all'avvio del compositor. Bloc Num è attivo
all'avvio della sessione (e quando colleghi una tastiera); `numlock=0` nello stesso file lo lascia spento. Con due o più layout
l'area di notifica mostra quello attivo ("IT"/"US", come in Vista); un clic lo cambia. Il compositor pubblica il layout in
`$XDG_RUNTIME_DIR/wayhorn-layout.<display>` e accetta `layout next` sul suo socket di sviluppo.

Ancora sui più monitor: ogni monitor in più ha la sua barra con i pulsanti delle attività e un orologio (pulsante Start, avvio
veloce e area di notifica restano sul principale; di serie elencano tutte le finestre, `secondary=local` in
`~/.config/wayhorn/taskbar` elenca solo quelle di quel monitor); Win+Maiusc+Sinistra/Destra sposta la finestra attiva sul
monitor successivo e la riadatta se è ingrandita o affiancata.

Menu del desktop (tasto destro sul desktop): Visualizza (Icone grandi / medie / classiche, Disponi automaticamente, Allinea
alla griglia, Mostra icone del desktop), Ordina per (Nome, Dimensione, Tipo, Data ultima modifica), Aggiorna, Incolla e Incolla
collegamento (disattivati), Nuovo (Cartella, Documento di testo) e Personalizza, con l'aspetto di Vista. Le icone si mettono
dove vuoi: lasciane una in un punto e resta lì (posizioni in `~/.config/wayhorn/desktop-icons`); Allinea alla griglia le mette
nelle celle, Disponi automaticamente le dispone in ordine, Ordina per ridispone tutto dall'angolo in alto a sinistra. Le scelte
sono in `~/.config/wayhorn/desktop-view`.

Avvio veloce: `~/.config/wayhorn/quicklaunch`, una voce per riga: `@showdesktop`, `@switcher` o l'id di un file desktop (`firefox`).

## Roadmap
- [x] Compositor, cornici Aero, titolo e icona, pulsanti della barra del titolo, ingrandisci/riduci/ripristina, Flip 3D
- [x] Barra delle applicazioni: pulsante Start, avvio veloce, pulsanti delle attività con anteprime, tooltip, orologio
- [x] Area di notifica: host/watcher StatusNotifier, menu dbusmenu, freccia delle icone nascoste, icona di rete di Vista, batteria, volume
- [x] Menu Start, riquadri di orologio/volume/rete, sidebar (orologio, calendario, CPU/RAM, presentazione)
- [x] Blocco dello schermo (Win+L, pulsante di blocco del menu Start)
- [x] Animazioni delle finestre (apertura, chiusura, riduzione, ripristino)
- [x] Schermata di accesso (greeter) per greetd, voce di sessione, script d'installazione di sistema
- [x] Gadget della sidebar: chiudi/ripristina dalla raccolta, gadget Note persistente
- [x] Gadget riordinabili trascinandoli, gadget meteo facoltativo (WAYHORN_WEATHER_LOCATION)
- [x] Icona generica delle applicazioni di Vista (da imageres.dll) per le app senza icona
- [x] Flip 3D con vera prospettiva GL (gl3d.c)
- [x] Affiancare e ingrandire animano anche la misura della cornice, non solo la posizione
- [x] Texture di Flip 3D con mipmap (trilineare + anisotropico)
- [x] Menu della finestra (tasto destro sulla barra del titolo o Alt/Super+Spazio): Ripristina, Riduci, Ingrandisci, Chiudi
- [x] Affianca / ingrandisci / ripristina fanno scorrere la cornice al suo posto (170 ms ease-out; il client si ridimensiona da sé)
- [x] Aero Peek (Mostra desktop + per finestra), Aero Snap (metà, quarti, ingrandisci; bordi + tasti)
- [x] Anteprime dal vivo in Flip 3D (le schede si aggiornano mentre è aperto, al massimo ogni 50 ms)
- [x] Schede di Flip 3D con le vere cornici (vetro, icona, titolo, pulsanti), disposizione dalle misure di hypr-flip3d
- [x] Alt+Tab come lo disegna Windows 7: miniature dal vivo su un foglio di vetro, Aero Peek sulla selezione (Win+Tab resta Flip 3D)
- [x] Menu Start classico con la banda "Wayhorn Shell", Personalizza menu Start classico, la finestra "Arresta Wayhorn", Alt+F4
- [x] Angoli e contorno delle finestre arrotondati come in Vista (6 px in alto, 3 in basso)
- [x] Internet Explorer 9 (Firefox vestito da IE9): una riga sul vetro, il menu Strumenti di IE9, Informazioni su Internet Explorer
- [x] Barra degli strumenti di Media Player nella barra delle applicazioni con la skin di Vista; tiling per le applicazioni di Wayhorn; la rotellina in Flip 3D
- [x] Disconnetti, Riavvia e Arresta come li mostra Vista: la shell se ne va, le finestre si chiudono, poi "Disconnessione..."
      o "Arresto in corso..." con il cerchio di attesa sullo sfondo di accesso, disegnato dal compositor fino alla fine
- [x] Aero Shake (di Windows 7); Rimozione sicura dell'hardware nell'area di notifica; le scelte di AutoPlay si accendono e
      svaniscono come in Vista
- [x] 0.3 (2026-12-16) e 0.3.1 (2026-12-20, ciò che è venuto dopo il tag): modifiche in [CHANGELOG.md](CHANGELOG.md)
- [x] Memento (il gestore della libreria PS2) in Aero, come Esplora giochi di Vista: apri un disco, la libreria con le
      copertine, dettagli, ricerca, ordinamento; Aggiungi giochi (compressione ZSO, giochi PS1 su più dischi, trascina e
      rilascia) ed Elimina; le Proprietà del gioco (Generale, Immagini, Compatibilità, Trucchi, Correzioni PS1); memory card e
      salvataggi, programmi, il controllo Redump
- [x] 0.4 (2026-12-23; contiene anche ciò che era previsto per la 0.5): un codice più ordinato (Esplora risorse e
      Personalizzazione divisi per argomento, i colori degli schemi in una tavolozza); una modalità scura sul nero di Media
      Center di Windows 7 (Esplora risorse con ogni pagina del Pannello di controllo, Personalizzazione, Blocco note, Task
      Manager, i programmi ricreati, i menu della barra; chiara, scura o come dice il sistema); un Blocco note nativo (i file
      di Linux con solo LF e UTF-8 letti bene, Carattere / Imposta pagina / Stampa, i file trascinati si aprono; Calcolatrice,
      Paint e WordPad restano su Wine); un Prompt dei comandi nativo con libvterm (senza GTK 4 né VTE, i caratteri raster di
      conhost, Contrassegna, le sue Proprietà e Trova); giochi: explicit sync, niente test di tearing a ogni fotogramma,
      statistiche dei fotogrammi; condivisione di una singola finestra (OBS, browser) con la finestra "Share your screen" in
      stile Vista; **Wayhorn Media Center** (TV, guida, registrazione, Jellyfin, giochi degli emulatori, gamepad e
      telecomandi); un pannello "Wayhorn Settings" (prima parte: giochi, schermo e finestre); VPN nel pannello di rete
      (VPN di NetworkManager e WireGuard, Tailscale); stili visivi (`.msstyles`) per barra, menu e menu Start; Gadget Maker;
      la finestra "non risponde" del Task Manager; temi per Telegram, ZapZap e Vesktop
- [ ] 0.5: stili visivi per ogni controllo; Pulizia disco, Servizi, Visualizzatore eventi e Centro PC portatile nativi
      (quelli sotto Wine non possono agire su Linux); il resto di Wayhorn Settings (touchpad e touchscreen, i comandi dei tasti);
      i temi Longhorn della build 4074 (Slate, Jade, Aero: barra, menu Start, Sidebar, Esplora risorse) dal tuo supporto;
      il protocollo `wayhorn-glass-v1` (il vetro di una finestra, come DwmExtendFrameIntoClientArea); il vetro vuoto sposta la finestra
- [ ] 0.6 (idee): un
      pacchetto per NixOS; la colonna Filter by di Esplora risorse
- [ ] 1.0: un installer nello stile della prima configurazione di Windows Vista (OOBE)
- [x] Archiviazione rimovibile in Esplora risorse come la mostra Vista: unità e volumi dal monitor dei volumi di GIO invece
      dei soli file system montati, così compaiono chiavette USB non montate, schede SD/microSD, slot vuoti dei lettori di
      schede e dischi esterni ("Disco rimovibile", "Disco locale" sotto Unità disco rigido), montati all'apertura tramite
      udisks, telefoni e fotocamere (MTP/PTP) sotto "Dispositivi portatili", volumi LUKS sbloccati con una password. Aprire i
      file di un telefono richiede GVfs compilato con FUSE (su Gentoo `gnome-base/gvfs` con `USE="fuse"`; le fotocamere PTP
      vogliono anche `gphoto2`)

## Menu della barra, Task Manager e gli extra in stile Vista

- Tasto destro su un pulsante delle attività per il menu della finestra (Ripristina, Riduci, Ingrandisci, Chiudi), sulla barra o sull'orologio per Mostra desktop / Task Manager, sul pulsante Start per Apri / Esplora.
- `wayhorn-taskmgr` (Ctrl+Maiusc+Esc, o Avvia Gestione attività dalla barra): schede Applicazioni, Processi e Prestazioni, scritto in C. Se "Termina operazione" non chiude una finestra entro 5 secondi, chiede come Windows se chiudere il programma che non risponde.
- `tools/build-extras.sh` compila ExecBin (Win+R, la finestra Esegui) e Linver (Informazioni su Windows con l'aspetto di Vista: `winver`, `linver`) da `third_party-src/` in `build/`. Sono programmi separati AGPL-3 / GPL-3 e non sono collegati alla shell. Le app Qt nella sessione prendono un aspetto Fusion chiaro (`WAYHORN_KEEP_QT_THEME=1` tiene il tuo tema Qt).

## Menu Start classico

Proprietà barra delle applicazioni e menu Start > Menu Start > **Menu Start classico** passa al menu che Vista conserva dai
Windows precedenti: un menu chiaro con una banda blu (qui "Wayhorn Shell"), Programmi predefiniti, Programmi (le cartelle di
Tutti i programmi, a cascata), Documenti (le tue cartelle e i file recenti), Impostazioni (Pannello di controllo, Connessioni
di rete, Stampanti, Barra delle applicazioni e menu Start), Cerca, Guida e supporto tecnico, Esegui... e Arresta il sistema...
(la finestra "Arresta Wayhorn", `wayhorn-shutdown`, aperta anche da Alt+F4 sul desktop; altrove Alt+F4 chiude la finestra
attiva). Misurato su quello di Vista; la scelta è `classic=1` in `~/.config/wayhorn/startmenu` e vale dalla prossima apertura
del menu. Puntando una voce si apre il suo sottomenu, frecce e Invio funzionano come in Windows. Le icone vengono dai tuoi
`shell32.dll` / `imageres.dll` / `explorer.exe` (`startmenu/classic/`). Il suo **Personalizza...** apre Personalizza menu
Start classico (`wayhorn-taskprops --customize-classic`): Visualizza strumenti di amministrazione / preferiti / disconnetti /
Esegui, Espandi Pannello di controllo / Documenti / Immagini / Connessioni di rete / Stampanti, Scorri programmi e Mostra
icone piccole cambiano il menu alla prossima apertura (le chiavi `c_*` di `~/.config/wayhorn/startmenu`); Cancella svuota i
programmi e i file recenti.

## App facoltative

Nessuna serve alla shell; ognuna aggiunge un programma e dice cosa le serve.

| App | Cos'è | Come averla |
|---|---|---|
| Internet Explorer 9 | Firefox in un suo profilo, vestito da IE9: una riga sul vetro, il menu Strumenti di IE9, Informazioni su Internet Explorer. Il tuo profilo normale di Firefox non viene toccato. | Firefox installato; `tools/extract-ie9-assets.py` per la grafica; lancia `wayhorn-ie9` (`wayhorn-ie9 --import` copia cookie e componenti aggiuntivi dal tuo profilo di Firefox, con entrambi i Firefox chiusi). |
| I giochi di Vista | Chess Titans, FreeCell, Hearts, InkBall, Mahjong Titans, Prato fiorito, Purble Place, Solitario, Spider sotto Wine, elencati in Giochi. | `wine`; `tools/extract-games.sh` li prende dalla tua immagine d'installazione e li fa funzionare (`tools/wayhorn-games-setup.sh` da solo se li hai copiati tu). |
| Accessori di Vista (Paint e altri) | I programmi originali sotto Wine, con i loro testi inglesi uniti. | `wine`; `tools/wayhorn-apps-extract.sh` li copia in `~/Vista Apps/`. |
| Esegui, Informazioni su Windows, Gestione dispositivi | Programmi Qt in stile Vista di altri autori (ExecBin, Linver, linux-devmgmt), avviati come programmi separati. | Qt 6, KF6WindowSystem, cmake, ninja; `tools/build-extras.sh` li compila in `build/`. |
| Memento | Il gestore della libreria PS2 (giochi OPL su un disco PS2, SSD, scheda SD o chiavetta USB) come Esplora giochi di Vista, vedi sotto. | Memento installato, e Wayhorn compilato con `-Dmemento_src=/percorso/di/memento`. |

### Memento in Aero

[Memento](https://github.com/MeraMadness/memento) gestisce i giochi di un disco PS2, SSD, scheda SD o chiavetta USB per OPL.
Wayhorn può mostrarlo come Esplora giochi di Vista: `wayhorn-explorer --memento [dispositivo o cartella]` (menu Start:
Memento). Elenca i dischi che si possono aprire, poi i giochi di quello aperto con copertina, piattaforma, regione, seriale,
disco e dimensione, in Riquadri o Dettagli, con ricerca (nome o seriale) e ordinamento. Serve Memento installato (il suo
helper per i dischi; un disco PS2 non tuo chiede la password di amministratore tramite polkit) e Wayhorn compilato con i
sorgenti di Memento: `meson configure build -Dmemento_src=/percorso/di/memento` (senza, Wayhorn si compila come prima, senza
Memento).
**Aggiungi giochi** (nella barra dei comandi), o i file trascinati sulla finestra, accetta immagini PS2 `.iso` / `.zso` e PS1
`.cue`, anche più insieme. La finestra Aggiungi giochi le elenca prima come giochi: i dischi di un gioco PS1 ("Final Fantasy
VII (Disc 2).cue") diventano un solo gioco su più dischi in ordine (da 2 a 4, una memory card condivisa), e due caselle
comprimono le `.iso` in ZSO al volo (meno spazio, per un OPL che legge ZSO) o scompattano le `.zso` (per uno che non le legge).
Poi si installano una dopo l'altra sotto la finestra di copia di Vista (i fogli che volano, Annulla), col titolo che Memento
conosce per il seriale e le immagini che scarica, e il disco viene riletto. I salvataggi `.psu` trascinati vanno sulla memory
card aperta, i programmi `.elf` sulla partizione APPS. **Elimina** (il tasto, Organizza o il menu del gioco) chiede conferma
come Vista, con la copertina; per un gioco PS1 una casella elimina anche la sua memory card, le impostazioni e i file di
correzione. Un doppio clic (o Proprietà) apre le **Proprietà** del gioco, una finestra di proprietà di Vista: Generale;
Immagini (le sette immagini che mostra OPL: sostituiscine una con un tuo file o riscaricala); Compatibilità per i giochi PS2 (le
sei modalità di OPL, la modalità DMA, una modalità video forzata, il file di avvio alternativo, Ripristina predefiniti);
Trucchi per i giochi PS2 (l'elenco come testo: scrivi, incolla con Ctrl+V o carica un `.cht` / `.txt`, controllato come lo
legge OPL, con un interruttore per attivarli); Correzioni per i giochi PS1 (i quattro interruttori di POPStarter, le altre righe
di CHEATS.TXT e i file di correzione TROJAN / PATCH: Aggiungi..., Rimuovi). Tutto si scrive con OK o Applica. **Strumenti**
passa anche a **Memory card** (le card virtuali di OPL: aprine una per vederne i salvataggi coi titoli, Importa salvataggio
(`.psu`), Esporta, Elimina; prima di ogni modifica una copia della card va nei backup di Memento, gli ultimi cinque) e a
**Programmi** (i file `.ELF` della partizione APPS: Aggiungi programma, Rinomina con F2, Elimina), e ha **Controlla
un'immagine disco...** (una `.iso` o un `.bin` PS1 confrontati con l'elenco Redump dei dump buoni, scaricato la prima volta).
Backspace risale di un livello. Non ancora qui: il carosello delle copertine prima dell'installazione (scegli una copertina in
Memento stesso, o cambiala dopo nelle Proprietà del gioco).

## Stili della shell (temi per pulsante Start, barra, schermata di accesso...)

Personalizzazione > Attività > **Change shell style** (o `wayhorn-personalize --page style`) cambia parti della grafica
della shell con un clic, e Impostazioni tema salva lo stile scelto col tema. Uno stile è una cartella di file sostitutivi
messi sopra la grafica di serie; all'avvio il compositor costruisce una cartella di grafica unita
(`~/.cache/wayhorn/assets-merged`: di serie < stile < le tue modifiche) e ogni programma la legge tramite `WAYHORN_ASSETS`.
Applicare riavvia i client della shell, quindi non serve uscire e rientrare.

- Pezzi singoli (Sfoglia... / Ripristina): pulsante Start `orb.png`, barra `tasks.svg`, menu Start `start/`, pulsanti delle finestre `caption/`, schermata di accesso e di blocco `logon/`, icone dell'area di notifica `tray/`, icone del desktop e delle cartelle `icons/`. Qualsiasi altro file di `local-assets/wayhorn` si può sostituire allo stesso modo da un pacchetto di stile.
- Un pacchetto è uno zip chiamato `*.wayhorn-style` con `style.ini` (`name=`, `author=`, `description=`) e una cartella `assets/` organizzata come `local-assets/wayhorn`; servono solo i file che cambiano. Importa... / Esporta... / "Save this look as a style..." fanno il lavoro sugli zip (serve `bsdtar`, 7-Zip o `unzip`/`zip`); i collegamenti simbolici in un pacchetto importato vengono scartati. I pacchetti stanno in `~/.config/wayhorn/styles/<nome>/`, lo stile in uso in `~/.config/wayhorn/style`, le tue sostituzioni singole in `~/.config/wayhorn/style-custom/`.
- L'immagine del pulsante Start può essere di tre fotogrammi uno sopra l'altro (normale, passaggio, premuto: texture di Open-Shell come 60x120), tre affiancati o un'immagine sola. Un fotogramma molto più largo che alto (più di 1,8 volte) è un pulsante "start" largo stile XP: sta sul bordo sinistro e l'avvio veloce si sposta a destra per fargli spazio. `~/.config/wayhorn/orb-settings` con `size=<pixel>` imposta la misura del pulsante (l'altezza, per uno largo).
- Colore e aspetto delle finestre > **Advanced glass and taskbar settings** apre una finestra con i cursori di Wayhorn: opacità delle finestre, texture del vetro, sfocatura delle finestre, opacità e sfocatura della sidebar, e **opacità della barra** (`taskbar=` in `~/.config/wayhorn/appearance`: tutto a destra è il vetro di Vista, più in basso lascia vedere di più il desktop). Ogni spostamento si vede subito; Ripristina predefiniti torna all'aspetto di Vista.
- Un pulsante Start personale scelto in Proprietà barra delle applicazioni e menu Start (`~/.config/wayhorn/orb.png`) vince comunque su quello di uno stile.
- Condividi solo grafica fatta da te o con licenza libera; non mettere nei pacchetti file estratti da Windows.
- Gli stili visivi (`.msstyles`) sono un'altra cosa: `tools/msstyles-import.py <file.msstyles> [nome]` (servono icoutils e
  python-pillow) prende le cornici delle finestre e i pulsanti della barra del titolo di uno stile di Windows Vista, 7 o Longhorn,
  trovati tramite le proprietà dello stile stesso, e scrive `~/.local/share/wayhorn/styles/<nome>/`; sceglilo in Colore e
  aspetto delle finestre > Apri le proprietà per l'aspetto classico > Combinazione colori. Lo seguono le cornici delle
  finestre (disegnate opache come in Vista Basic), la barra delle applicazioni, i suoi menu, il menu Start e i controlli dei
  programmi di Wayhorn: pulsanti, caselle di spunta, pulsanti di opzione, caselle a discesa, cornici di elenchi e campi di
  testo, barre di scorrimento, schede, riquadri di gruppo, command link, barre di avanzamento, intestazioni delle colonne, la
  selezione negli elenchi, le frecce dell'albero Cartelle e i cursori. La modalità scura tiene il suo aspetto, Media Player
  la sua skin, e gli stili di XP non vengono letti (i loro file sono organizzati diversamente).
- **Temi Longhorn.** `tools/setup-longhorn.sh /percorso/longhorn_4074.iso [aero.msstyles]` prende Slate, Jade e lo
  sfondo con le foglie dal tuo supporto della build 4074 di Longhorn (e importa lo stile "Aero patchato", se ce l'hai).
  Poi Personalizzazione > Tema elenca **Longhorn Slate**, **Longhorn Jade** e **Longhorn Aero**: cornici e controlli della
  build, il pulsante Start verde e la barra delle applicazioni, il suo menu Start (testata con l'utente, programmi, luoghi,
  Log Off / Shut down, All Programs a cascata). Aero tiene il vetro di Wayhorn sulle finestre, come nella 4074 lo dava il
  suo compositor. Ogni altro stile Longhorn importato con `tools/msstyles-import.py` ha la stessa barra e lo stesso menu Start.
  Lo stesso script prende **Longhorn Plex** dal supporto della build 4029, il primo **Slate** dalla 4053 e l'**Aero** scuro
  della Beta 1 dalla 5112.
  La Sidebar diventa il pannello di ardesia della build con il suo campo di ricerca; i tuoi gadget stanno nei suoi riquadri.
  Esplora risorse e Personalizzazione prendono la testata della build (Indietro rotondo, il nome della cartella, la lente e la
  stella), la sua fascia con File Edit View Tools Help e il numero di elementi, e Personalizzazione il suo pannello attività.
  Ogni tema ha anche le icone della sua build, il Pannello di controllo, Proprietà del sistema (`wayhorn-sysdm`) e la finestra Informazioni (`wayhorn-winver`).

## Operazioni sui file in Esplora risorse

Copia e Sposta mostrano la finestra di avanzamento di Vista (l'animazione dei fogli che volano viene dalla tua immagine
d'installazione, vedi la sezione Grafica) e, in caso di nomi uguali, la finestra "Copia file" con i due file affiancati,
Copia e sostituisci / Non copiare / Copia, ma mantieni entrambi i file (la copia diventa `nome (2).ext`), Annulla, e "Esegui
questa operazione per tutti gli elementi correnti" quando gli elementi sono più di uno.

## Modalità window manager (facoltativa)

È tutto spento di serie e si attiva al volo; le scelte si salvano in `~/.config/wayhorn/wm` (`tiling=0|1`, `follow=0|1`, `gap=<px>`).

| Tasti (Mod = il tasto Windows) | |
|---|---|
| Mod+T | tiling acceso / spento (disposizione dwindle stile Hyprland, finestre di dialogo e strumenti fluttuanti) |
| Mod+G | lo stato attivo segue il mouse, acceso / spento |
| Mod+V | rendi fluttuante / affianca la finestra attiva |
| Mod+frecce o H J K | sposta lo stato attivo tra le finestre (in tiling) |
| Mod+Maiusc+frecce o H J K | scambia la finestra attiva con la vicina (in tiling) |
| Mod+Ctrl+Sinistra / Destra | manda la finestra al monitor successivo |
| Mod+trascinamento sinistro / destro | sposta / ridimensiona qualsiasi finestra (una finestra affiancata diventa fluttuante) |
| Mod+Q | chiudi la finestra attiva |
| Mod+S / Mod+Maiusc+S | mostra / nascondi lo scratchpad / manda lì la finestra attiva (o riportala) |
| Mod+Alt+frecce, o Mod+trascinamento destro su un riquadro | sposta il divisore accanto al riquadro attivo |
| Mod+1 … 9 | cambia l'area di lavoro del monitor sotto il puntatore (ogni monitor ha la sua) |
| Mod+Maiusc+1 … 9 | manda la finestra attiva in quell'area di lavoro |
| trascina una finestra affiancata su un altro riquadro | le due si scambiano di posto (in tiling) |
| Mod+F, Alt+Invio (X11) | schermo intero |

Gli stessi interruttori sono nel menu col tasto destro della barra, sotto **Window Manager** (Tiling Mode, Focus Follows
Mouse, Workspace 1-9). Quando è in uso più di un'area di lavoro compare nell'area di notifica un piccolo riquadro col numero;
un clic passa alla successiva.

**Aree di lavoro per monitor.** Ogni monitor mostra una delle nove aree di lavoro (il monitor 1 parte dalla 1, il 2 dalla 2,
...). Una finestra appartiene al monitor su cui si trova: trascinarla su un altro monitor la fa diventare parte di ciò che
mostra quel monitor, e Mod+Maiusc+numero la manda in un'area di lavoro (sul monitor che la mostra, se ce n'è uno). Il
riquadro nell'area di notifica mostra l'area di lavoro del monitor di quella barra.

**Regole delle finestre** (`~/.config/wayhorn/wm-rules`, vedi `tools/wm-rules.example`): float / tile / center / scratch /
fullscreen / maximize, `workspace N`, `size WxH`, `move X,Y` e `monitor NOME`, abbinate per classe dell'app e/o titolo con
espressioni regolari.

## Licenza

Il codice principale di Wayhorn è distribuito sotto la **GNU General Public License v3.0 (GPL-3.0)** (vedi [`LICENSE`](LICENSE)).

I componenti di terze parti inclusi in `third_party-src/` mantengono le loro licenze e note di copyright originali nelle rispettive cartelle:

- **`third_party-src/execbin`** — GNU Affero General Public License v3.0 ([`third_party-src/execbin/LICENSE`](third_party-src/execbin/LICENSE))
- **`third_party-src/libaero-qt`** — GNU Affero General Public License v3.0 ([`third_party-src/libaero-qt/LICENSE`](third_party-src/libaero-qt/LICENSE))
- **`third_party-src/linver`** — GNU Affero General Public License v3.0 ([`third_party-src/linver/LICENSE`](third_party-src/linver/LICENSE))
- **`third_party-src/SARibbon`** — MIT License, Copyright (c) 2020 czyt1988 ([`third_party-src/SARibbon/LICENSE`](third_party-src/SARibbon/LICENSE))

Le utilità extra compilate con `tools/build-extras.sh` sono programmi separati e non sono collegate ai binari del compositor o della shell.

In caso di differenze, fa fede il [README in inglese](README.md).
