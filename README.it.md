<h1 align="center">Wayhorn</h1>

<p align="center"><b>Il desktop di Windows Vista, ricostruito per Linux.</b><br>
Vetro Aero, lo Start orb, la Sidebar, Flip 3D, Esplora risorse e Media Center: un vero desktop Wayland, scritto in C.</p>

<p align="center"><a href="README.md"><img src="https://img.shields.io/badge/lang-English-blue.svg" alt="English"></a> <a href="README.it.md"><img src="https://img.shields.io/badge/lang-Italiano-green.svg" alt="Italiano"></a></p>

<p align="center"><a href="docs/screenshots/02-startmenu.jpg"><img src="docs/screenshots/02-startmenu.jpg" width="860" alt="Il desktop di Wayhorn con il menu Start aperto"></a></p>

<p align="center"><b><a href="#installazione">Installazione</a> · <a href="#cosa-cè">Cosa c'è</a> · <a href="#novità-della-05">Novità della 0.5</a> · <a href="#in-arrivo">In arrivo</a> · <a href="#domande">Domande</a> · <a href="#scorciatoie">Scorciatoie</a> · <a href="#riferimento">Riferimento</a> · <a href="CHANGELOG.md">Changelog</a></b></p>

Wayhorn (Wayland + Longhorn, il nome in codice di Vista) **non è un tema** per un altro desktop. Ha un compositor suo, basato su wlroots e
scenefx, e barra, menu Start, Esplora risorse e programmi suoi.

- **In questo repository non c'è niente di Microsoft:** la grafica viene presa dal **tuo disco di Vista** quando installi.
- **Va anche sui computer vecchi:** Aero completo, Flip 3D compreso, su un portatile del 2010 con un Core i3.
- **Va su molte distribuzioni:** Gentoo, Arch, Fedora, Void, Alpine e NixOS; OpenRC, runit o systemd; glibc o musl.

<table>
<tr>
<td align="center"><a href="docs/screenshots/03-explorer.jpg"><img src="docs/screenshots/03-explorer.jpg" width="280" alt="Esplora risorse"></a><br><sub>Esplora risorse</sub></td>
<td align="center"><a href="docs/screenshots/17-media-center.jpg"><img src="docs/screenshots/17-media-center.jpg" width="280" alt="Media Center"></a><br><sub>Media Center</sub></td>
<td align="center"><a href="docs/screenshots/04-wmp.jpg"><img src="docs/screenshots/04-wmp.jpg" width="280" alt="Media Player"></a><br><sub>Media Player</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/05-photos.jpg"><img src="docs/screenshots/05-photos.jpg" width="280" alt="Raccolta foto"></a><br><sub>Raccolta foto</sub></td>
<td align="center"><a href="docs/screenshots/10-flip3d.jpg"><img src="docs/screenshots/10-flip3d.jpg" width="280" alt="Flip 3D"></a><br><sub>Flip 3D</sub></td>
<td align="center"><a href="docs/screenshots/08-alt-tab.jpg"><img src="docs/screenshots/08-alt-tab.jpg" width="280" alt="Alt+Tab"></a><br><sub>Alt+Tab</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/11-frutiger-aero.jpg"><img src="docs/screenshots/11-frutiger-aero.jpg" width="280" alt="Frutiger Aero"></a><br><sub>Frutiger Aero</sub></td>
<td align="center"><a href="docs/screenshots/13-longhorn-slate.jpg"><img src="docs/screenshots/13-longhorn-slate.jpg" width="280" alt="Longhorn Slate (4074)"></a><br><sub>Longhorn Slate (4074)</sub></td>
<td align="center"><a href="docs/screenshots/20-dark-mode.jpg"><img src="docs/screenshots/20-dark-mode.jpg" width="280" alt="Modalità scura"></a><br><sub>Modalità scura</sub></td>
</tr>
</table>

Altre immagini: [desktop](docs/screenshots/01-desktop.jpg), [Personalizzazione](docs/screenshots/06-personalize.jpg), [Aero Peek](docs/screenshots/09-alt-tab-peek.jpg), [Firefox vestito da Internet Explorer 9](docs/screenshots/07-internet-explorer.jpg).

## Cosa c'è

- **Il desktop.** Cornici di vetro sfocato, barra con anteprime dal vivo, area di notifica, menu Start (anche quello classico), Sidebar
  con i gadget, le schermate di accesso e di blocco di Vista, più monitor.
- **Passare da una finestra all'altra.** Flip 3D, Alt+Tab con miniature dal vivo, Aero Snap, Shake e Peek. Tiling e aree di lavoro, se li vuoi.
- **Esplora risorse.** Archivi che si aprono come cartelle, chiavette e telefoni, masterizzazione, stampanti, e il Pannello di controllo con le sue pagine.
- **Programmi.** Media Player 11, Raccolta foto, DVD Maker, Mail, Blocco note, Prompt dei comandi, Task Manager, Strumento di cattura, Giochi.
- **Media Center.** Immagini, musica, film, TV dalle liste IPTV gratuite con guida e registrazione, Jellyfin, giochi degli emulatori;
  tastiera, gamepad o telecomando ([come funziona](docs/mediacenter.it.md)).
- **Personalizzazione.** Colori del vetro, sfondi animati, suoni, salvaschermi, una modalità scura e stili completi per la shell.
- **A suo agio su Linux.** Condivisione dello schermo per OBS e browser, menu per VPN e Bluetooth, OpenRC, runit o systemd, glibc o musl.

## Installazione

Serve la **tua immagine disco di Windows Vista**, una ISO o il suo `sources/install.wim`. Home Premium o Ultimate, se vuoi Media Center.

```sh
git clone https://github.com/MeraMadness/Wayhorn.git
cd Wayhorn
./setup.sh
```

Per il lavoro in corso usa invece `git clone -b git https://github.com/MeraMadness/Wayhorn.git`. Per aggiornare, in entrambi i casi: `git pull`,
poi `tools/install.sh`, poi esci e rientra.

`setup.sh` è un'installazione guidata, in italiano o in inglese: chiede dov'è l'immagine del tuo disco di Vista, quale schermata di accesso, tastiera e livello di effetti vuoi, mostra il piano e poi fa tutto (pacchetti compresi). `./setup.sh --plan` mostra solo il piano.

Poi esci e scegli **Wayhorn Desktop** nella schermata di accesso.

- **NixOS** ha invece un pacchetto e un modulo: vedi [docs/nixos.md](docs/nixos.md).
- **Un passo alla volta, senza la guida:** `tools/wayhorn-doctor.sh --install` (quello che manca alla tua distribuzione), `tools/setup-assets.sh /percorso/di/vista.iso` (la grafica, dal tuo disco), `tools/install.sh` (compila e installa).
- **Il disco può essere in qualsiasi lingua**; i dischi contengono più edizioni, e `tools/setup-assets.sh vista.iso 3` prende la terza.
- **Per provarlo prima in una finestra:** `tools/dev-run.sh`, al posto dell'ultimo comando, dopo aver compilato (vedi sotto).
- **La tua distribuzione non ha wlroots 0.20 o scenefx 0.5?** `tools/build-deps-from-source.sh` li compila.
- **Per toglierlo:** `sudo tools/uninstall-system.sh`. Le tue impostazioni restano.

Le 3200 immagini vengono tutte dal tuo disco, tranne le skin vettoriali di menu Start, barra, orologio e volume: lo script le scarica dal progetto libero [vistathemeplasma](https://github.com/aeroshell-desktop/vistathemeplasma), quindi serve la rete una volta.

<details>
<summary><b>Compilare a mano: Gentoo, Arch, Fedora, Void, Alpine</b></summary>

Wayhorn richiede **wlroots 0.20** e **scenefx** (`0.5+` / git, compilato contro wlroots 0.20).

Per ogni distribuzione: `scenefx` deve venire **prima** di `wlroots` nell'ordine di link (in `meson.build` è già così): entrambi esportano `wlr_scene_*`, e l'ordine sbagliato spegne senza dirlo sfocatura, ombre e angoli arrotondati.

#### Gentoo

```sh
emerge -av gui-libs/wlroots gui-libs/scenefx   # scenefx 9999 da ::guru (serve per wlroots 0.20)
meson setup build && ninja -C build
```

#### Arch Linux

`wlroots0.20` è in `extra`, e `scenefx0.5` è nell'AUR:

```sh
sudo pacman -S --needed base-devel git meson ninja wlroots0.20
yay -S scenefx0.5
meson setup build && ninja -C build
```

#### Fedora

```sh
sudo dnf install gcc git meson ninja-build wlroots-devel scenefx-devel
meson setup build && ninja -C build
```

#### Void Linux

```sh
sudo xbps-install -S base-devel git meson ninja wlroots0.20-devel scenefx-devel
meson setup build && ninja -C build
```

#### Alpine Linux (e altri sistemi musl)

Alpine 3.25 ha tutto come pacchetti; `tools/wayhorn-doctor.sh --install` aggiunge il resto. Void musl e Gentoo musl si
compilano come le loro versioni glibc (vedi [Altre distribuzioni](docs/distros.md)).

```sh
doas apk add build-base meson samurai pkgconf wlroots0.20-dev scenefx-dev
meson setup build && ninja -C build
```

</details>

<details>
<summary><b>Facoltativo: Prompt dei comandi, condivisione dello schermo, modalità scura, pacchetti extra</b></summary>

#### Facoltativo: il Prompt dei comandi

`wayhorn-cmd` (il Prompt dei comandi) è nativo quando c'è libvterm (`vterm.pc`: su Gentoo `dev-libs/libvterm`, che Neovim
installa già): disegnato da Wayhorn, senza GTK né VTE. Senza libvterm è quello più vecchio GTK 4 + VTE (`vte-2.91-gtk4`), e
senza nessuno dei due (o con `meson setup build -Dvte=disabled` e senza libvterm) `wayhorn-cmd` apre il tuo terminale, nella
stessa cartella e con lo stesso comando: `$WAYHORN_TERMINAL` se c'è, altrimenti `xdg-terminal-exec`, `$TERMINAL`, kitty, foot,
alacritty, wezterm, konsole, gnome-terminal, ptyxis, kgx, xfce4-terminal o xterm.

#### Condivisione dello schermo (OBS, browser, videochiamate)

La condivisione passa da `xdg-desktop-portal-wlr` (0.8 o più recente). Lancia una volta `tools/setup-portal.sh` (senza root):
installa le impostazioni del portale, così condividere apre la finestra "Share your screen" di Wayhorn, con gli schermi e le
finestre aperte. Una singola finestra viene catturata da sola, senza cornice né ciò che la copre.

#### Modalità scura

Personalizzazione > Colore e aspetto delle finestre > "Dark mode": Light, Dark o Automatic (come dice il sistema: il
`color-scheme` di GNOME impostato su prefer-dark, o un `GTK_THEME` che finisce con `:dark`). Si salva come `dark=0|1|2` in
`~/.config/wayhorn/appearance`, e i programmi la seguono subito. Le combinazioni di colori classiche restano chiare.

#### Extra a runtime

Facoltativi, ciascuno solo per la funzione indicata: `7zip` / `p7zip` (archivi e immagini disco in Esplora risorse, importare stili della shell), `zenity` (solo per i pochi tipi di finestra che `wayhorn-dialog` non disegna), `bsdtar` o `zip` (esportare stili della shell), `wine` (giochi e programmi di Vista), `xdg-utils`.

</details>

<details>
<summary><b>Icone e suoni</b></summary>

I temi di icone e cursori del repository separato di VistaThemePlasma funzionano così come sono (niente KDE: sono temi freedesktop normali):

```sh
git clone https://gitgud.io/aeroshell/vtp/vistathemeplasma-icons
mkdir -p ~/.local/share/icons
cp -r vistathemeplasma-icons/"Windows Vista Aero" vistathemeplasma-icons/vista-aero-drop ~/.local/share/icons/
```

`Windows Vista Aero` viene trovato da solo; `tools/wayhorn-session.sh` usa i cursori `vista-aero-drop` se ci sono (oppure imposta `XCURSOR_THEME`). In generale:

installa un tema di icone in stile Vista (qualsiasi tema freedesktop) in `~/.local/share/icons`, `~/.icons` o `/usr/share/icons`. Viene preso da solo se il nome contiene `vista` o `aero`; altrimenti indicalo con `WAYHORN_ICON_THEME=<nome>` o con un file di una riga `~/.config/wayhorn/icon-theme`. Il tema (e i temi da cui eredita, `Inherits`) vince sul tuo tema GTK per barra delle applicazioni, menu Start, area di notifica, barre del titolo e desktop. Le icone fisse del desktop (cartella utente, Computer, Rete, Cestino, Pannello di controllo) usano `user-home`, `computer`, `network-workgroup`, `user-trash`, `preferences-system` del tema, e per ciò che manca ripiegano sulle icone estratte da `imageres.dll`.

I temi di suoni di VistaThemePlasma si installano come le icone (sono temi di suoni freedesktop normali):

```sh
git clone https://gitgud.io/aeroshell/vtp/vistathemeplasma-sounds
mkdir -p ~/.local/share/sounds
cp -r vistathemeplasma-sounds/"Windows Vista Default" ~/.local/share/sounds/
```

Viene usato qualsiasi tema in `~/.local/share/sounds` o `/usr/share/sounds` con `vista` nel nome (preferito `Default`; si cambia con `WAYHORN_SOUND_THEME=<nome>`). Suonano con `paplay`; `WAYHORN_NO_SOUND=1` toglie tutto. Eventi: suono di accesso all'avvio della sessione, di disconnessione alla fine, il "ding" quando lasci il cursore del volume, batteria scarica (20 %) e critica (10 %).

</details>

<details>
<summary><b>Da dove viene la grafica</b></summary>

La grafica dei gadget della Sidebar viene dalla tua immagine d'installazione: `tools/extract-sidebar-assets.sh` (servono `wimlib-imagex`, icoutils e Pillow).

L'animazione dei fogli che volano della finestra Copia: `tools/extract-copy-anim.sh` (servono `wimlib-imagex`, icoutils, `ffmpeg` e Pillow).

La grafica di Esplora giochi (trofeo, icone della barra dei comandi, bollini PEGI) allo stesso modo: `tools/extract-games-assets.sh`.

`local-assets/` è in `.gitignore`: la grafica di Microsoft non si può pubblicare, quindi ognuno la ricava dalla propria
immagine di Windows Vista, con un comando:

    tools/setup-assets.sh /percorso/vista.iso [indice-immagine] [IE9-WindowsVista-x86-enu.exe]

Estrae dall'immagine tutti i file che può (temi, cursori, caratteri, sfondi, suoni, e le icone e bitmap elencate in
`tools/assets-map.txt`, una regola per file) e, con l'installer di IE9 per Vista, anche l'aspetto di Internet Explorer.
`tools/setup-assets.sh --check` elenca cosa manca ancora. Alcuni file non sono semplici risorse di Vista:
`tools/compose-assets.py` li ricompone dai pezzi (vedi `docs/assets.md`).

</details>

<details>
<summary><b>Avvio e schermata di accesso di Vista (greetd)</b></summary>

    tools/dev-run.sh          # dentro la tua sessione Wayland attuale (il modificatore è Alt)
    tools/wayhorn-session.sh    # una sessione vera (il modificatore è il tasto Windows)

`tools/install.sh` (come utente normale) fa tutto: compila, installa nel sistema (chiedendo sudo), prepara il portale per la
condivisione dello schermo e le voci del menu Start, e riavvia la shell se Wayhorn è in esecuzione.
`sudo tools/uninstall-system.sh` lo toglie (le tue impostazioni restano).

`tools/install-system.sh` (da root, non viene lanciato da solo) installa i programmi e la grafica privata in `/usr/local`,
scrive `wayhorn-session` e `wayhorn-greeter-session` e aggiunge la sessione "Wayhorn Desktop". Per la schermata di
accesso di Vista installa il pacchetto `greetd`, poi lancia `sudo tools/setup-greetd.sh`: scrive la configurazione di
greetd (conservando la tua) e lo attiva al posto del tuo display manager, con systemd, OpenRC o runit; `--undo` rimette
tutto com'era. Se la grafica non parte compare un accesso testuale. Il greeter elenca gli utenti che possono accedere, controlla la password tramite
greetd (PAM) e avvia la sessione. `WAYHORN_GREETER_PICK=1` mostra sempre i riquadri degli utenti.

Se hai altri desktop, "Desktop: ..." in basso a sinistra sceglie quale avviare e ricorda l'ultima scelta di ogni utente. I desktop X11 (dwm, i3...)
richiedono `startx` (pacchetto xinit) e lasciano i loro messaggi in `~/.xsession-errors`.

</details>

## Quale versione

| Ramo | Per chi | Che cos'è |
|---|---|---|
| `0.4` (quello che scarica `git clone`) | tutti | l'ultima versione stabile |
| `git` | chi vuole provare le novità in anticipo | il lavoro in corso: prima le funzioni nuove, e con loro i bug |

Se qualcosa non va nel ramo `git`, aiuta molto una [segnalazione](https://github.com/MeraMadness/Wayhorn/issues) con la tua distribuzione, la scheda
video e `~/.local/state/wayhorn/compositor.log`. Rileggi il file prima di pubblicarlo: può contenere il tuo nome utente e le tue cartelle.

## Novità della 0.5

Le versioni 0.5 e 0.5.1 escono insieme; finché non compaiono tra le [release](https://github.com/MeraMadness/Wayhorn/releases) sono
ancora in prova. L'elenco completo è nel [changelog](CHANGELOG.md), in inglese.

<details>
<summary><b>Temi: Frutiger Aero, le build di Longhorn, i temi trovati in rete</b></summary>

- **Frutiger Aero**, disegnato per Wayhorn: quattro paesaggi, un salvaschermo, vetro color acqua. Non serve nessun disco.
- **Tutti i temi in una pagina**, un clic per cambiare. **Install Themes** è una procedura guidata che ne aggiunge altri dai tuoi file, senza terminale.
- **Longhorn e le beta di Vista** dalle tue immagini disco: build 4029 (Plex), 4053, 4066 (Server) e 4074 (Slate, Jade, Aero), 5048, 5112 (Beta 1) e 5259,
  ognuna con la sua barra, il suo menu Start e le sue icone.
- **Temi completi per Windows Vista**, così come sono stati condivisi (`.zip`, `.rar`, `.7z`): pulsanti, controlli, Esplora risorse, Sidebar, colore del
  vetro e sfondo, se il pacchetto li contiene. Non vale per i temi di XP o 7.
- **Le icone che preferisci**: quelle di qualsiasi build importata, con qualsiasi tema (Personalizzazione > Change desktop icons > Icon set).
- **Temi abbinati** per YouTube Music, GIMP, qBittorrent e Heroic Games Launcher (chiaro e scuro).

<table>
<tr>
<td align="center"><a href="docs/screenshots/11-frutiger-aero.jpg"><img src="docs/screenshots/11-frutiger-aero.jpg" width="420" alt="Frutiger Aero"></a><br><sub>Frutiger Aero</sub></td>
<td align="center"><a href="docs/screenshots/24-purple-dream.jpg"><img src="docs/screenshots/24-purple-dream.jpg" width="420" alt="Un tema scaricato: Purple Dream, di sagorpirbd"></a><br><sub>Un tema scaricato: Purple Dream, di sagorpirbd</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/25-vista-5259.jpg"><img src="docs/screenshots/25-vista-5259.jpg" width="420" alt="Windows Vista, build 5259"></a><br><sub>Windows Vista, build 5259</sub></td>
<td align="center"><a href="docs/screenshots/12-longhorn-plex.jpg"><img src="docs/screenshots/12-longhorn-plex.jpg" width="420" alt="Longhorn Plex (4029)"></a><br><sub>Longhorn Plex (4029)</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/13-longhorn-slate.jpg"><img src="docs/screenshots/13-longhorn-slate.jpg" width="420" alt="Longhorn Slate (4074)"></a><br><sub>Longhorn Slate (4074)</sub></td>
<td align="center"><a href="docs/screenshots/15-longhorn-beta1.jpg"><img src="docs/screenshots/15-longhorn-beta1.jpg" width="420" alt="Longhorn Aero, Beta 1 (5112)"></a><br><sub>Longhorn Aero, Beta 1 (5112)</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/28-longhorn-aero.jpg"><img src="docs/screenshots/28-longhorn-aero.jpg" width="420" alt="Longhorn Aero di vetro (4074)"></a><br><sub>Longhorn Aero di vetro (4074)</sub></td>
<td align="center"><a href="docs/screenshots/29-longhorn-lock.jpg"><img src="docs/screenshots/29-longhorn-lock.jpg" width="420" alt="Il blocco schermo di Longhorn Plex"></a><br><sub>Il blocco schermo di Longhorn Plex</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/32-protoplex-alpha.jpg"><img src="docs/screenshots/32-protoplex-alpha.jpg" width="420" alt="alphaPlex, uno dei temi Protoplex di longhorn.ms"></a><br><sub>alphaPlex, uno dei temi Protoplex di longhorn.ms</sub></td>
<td align="center"><a href="docs/screenshots/33-protoplex-green.jpg"><img src="docs/screenshots/33-protoplex-green.jpg" width="420" alt="greenPlex, uno dei temi Protoplex di longhorn.ms"></a><br><sub>greenPlex, uno dei temi Protoplex di longhorn.ms</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/22-install-themes.jpg"><img src="docs/screenshots/22-install-themes.jpg" width="420" alt="Install Themes"></a><br><sub>Install Themes</sub></td>
<td align="center"><a href="docs/screenshots/27-qbittorrent.jpg"><img src="docs/screenshots/27-qbittorrent.jpg" width="420" alt="qBittorrent in vetro nero"></a><br><sub>qBittorrent in vetro nero</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/36-heroic-light.jpg"><img src="docs/screenshots/36-heroic-light.jpg" width="420" alt="Heroic Games Launcher, chiaro"></a><br><sub>Heroic Games Launcher, chiaro</sub></td>
<td align="center"><a href="docs/screenshots/37-heroic-dark.jpg"><img src="docs/screenshots/37-heroic-dark.jpg" width="420" alt="Heroic Games Launcher, scuro"></a><br><sub>Heroic Games Launcher, scuro</sub></td>
</tr>
</table>

</details>

<details>
<summary><b>Programmi: Gestione disco, Photo Booth, Calendar e altri</b></summary>

- **Gestione disco**: la finestra di Vista con gli strumenti di GParted. Le modifiche restano in coda e non viene scritto niente finché non premi Apply.
- **Wayhorn Photo Booth**: la fotocamera con conto alla rovescia, quattro foto su un foglio e diciassette effetti, sul modello di quello di Mac OS X.
- **Wayhorn Calendar**: appuntamenti, attività, promemoria, file `.ics` e iscrizioni.
- **Pulizia disco, Servizi, Visualizzatore eventi, Centro PC portatile** e l'**Indice prestazioni di Windows**, riscritti per funzionare su Linux.

<table>
<tr>
<td align="center"><a href="docs/screenshots/23-disk-management.jpg"><img src="docs/screenshots/23-disk-management.jpg" width="420" alt="Gestione disco"></a><br><sub>Gestione disco</sub></td>
<td align="center"><a href="docs/screenshots/16-calendar.jpg"><img src="docs/screenshots/16-calendar.jpg" width="420" alt="Wayhorn Calendar"></a><br><sub>Wayhorn Calendar</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/35-photo-booth.jpg"><img src="docs/screenshots/35-photo-booth.jpg" width="420" alt="Wayhorn Photo Booth"></a><br><sub>Wayhorn Photo Booth</sub></td>
<td align="center"><a href="docs/screenshots/18-games.jpg"><img src="docs/screenshots/18-games.jpg" width="420" alt="Giochi"></a><br><sub>Giochi</sub></td>
</tr>
</table>

</details>

<details>
<summary><b>Ogni giorno: sfondi, gesti, Jump List, schermata di accesso</b></summary>

- **Uno sfondo per ogni monitor**, immagini o video, e sfondi a rotazione: basta scegliere una tua cartella.
- **Sfondi animati più leggeri**: il video resta sulla scheda grafica (serve il plugin `va` di GStreamer).
- **Gesti del touchpad**: tre dita spostano una finestra, quattro cambiano area di lavoro. Si regolano in **Wayhorn Settings**.
- **Jump List**, avanzamento sui pulsanti della barra, e Win+1 … 9 per i programmi della barra.
- **La vera finestra di copia di Vista**, con i suoi filmati, il tempo rimasto e i dettagli.
- **La schermata di accesso di Vista** per greetd, misurata su quella vera, con la foto di ogni utente. Con un tema di Longhorn, accesso e blocco sono quelli di quella build.
- **Apri questa cartella come root** ("Open this folder as root"), nel menu del tasto destro di Esplora risorse: chiede la password, e la finestra che si apre ha uno scudo.
- **Esegui e Informazioni su Windows** riscritti in C: Qt non serve più.
- **Tutti gli otto quadranti del gadget Orologio**, con un nome e un fuso orario.
- **Le schede video vecchie**, senza OpenGL ES 3, passano da sole a un aspetto più leggero; i primi Core i3/i5 (2010) reggono Aero completo, Flip 3D compreso.
- **Comandi nella ricerca del menu Start**, e messaggi, scelta dei file e finestre Informazioni con l'aspetto di Vista al posto di quelle GTK.

<table>
<tr>
<td align="center"><a href="docs/screenshots/26-two-monitors.jpg"><img src="docs/screenshots/26-two-monitors.jpg" width="420" alt="Uno sfondo per ogni monitor"></a><br><sub>Uno sfondo per ogni monitor</sub></td>
<td align="center"><a href="docs/screenshots/19-settings.jpg"><img src="docs/screenshots/19-settings.jpg" width="420" alt="Wayhorn Settings"></a><br><sub>Wayhorn Settings</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/30-logon-desktops.jpg"><img src="docs/screenshots/30-logon-desktops.jpg" width="420" alt="La scelta del desktop all'accesso"></a><br><sub>La scelta del desktop all'accesso</sub></td>
<td align="center"><a href="docs/screenshots/31-open-as-root.jpg"><img src="docs/screenshots/31-open-as-root.jpg" width="420" alt="Aprire una cartella come root"></a><br><sub>Aprire una cartella come root</sub></td>
</tr>
<tr>
<td align="center"><a href="docs/screenshots/38-core-i3-aero.jpg"><img src="docs/screenshots/38-core-i3-aero.jpg" width="420" alt="Aero completo su un portatile del 2010 (Core i3-330M, Void Linux)"></a><br><sub>Aero completo su un portatile del 2010 (Core i3-330M, Void Linux)</sub></td>
<td align="center"><a href="docs/screenshots/39-core-i3-flip3d.jpg"><img src="docs/screenshots/39-core-i3-flip3d.jpg" width="420" alt="Flip 3D sullo stesso portatile"></a><br><sub>Flip 3D sullo stesso portatile</sub></td>
</tr>
</table>

Altre immagini: [Longhorn Jade](docs/screenshots/14-longhorn-jade.jpg), [Longhorn Server (4066)](docs/screenshots/34-longhorn-server.jpg), [sfondi a rotazione](docs/screenshots/21-slide-show.jpg).

</details>

<details>
<summary><b>Prima e dopo, in immagini</b></summary>

Le immagini vecchie vengono dal codice di quella versione, ricompilato con la grafica di oggi.

**La copia dei file**

<table>
<tr>
<td align="center"><a href="docs/screenshots/compare/copy-0.1.png"><img src="docs/screenshots/compare/copy-0.1.png" width="280" alt="0.1"></a><br><sub>0.1</sub></td>
<td align="center"><a href="docs/screenshots/compare/copy-0.4.png"><img src="docs/screenshots/compare/copy-0.4.png" width="280" alt="0.4"></a><br><sub>0.4</sub></td>
<td align="center"><a href="docs/screenshots/compare/copy-0.5.1.png"><img src="docs/screenshots/compare/copy-0.5.1.png" width="280" alt="0.5.1"></a><br><sub>0.5.1</sub></td>
</tr>
</table>

**I temi**

<table>
<tr>
<td align="center"><a href="docs/screenshots/compare/theme-0.4.png"><img src="docs/screenshots/compare/theme-0.4.png" width="420" alt="0.4"></a><br><sub>0.4</sub></td>
<td align="center"><a href="docs/screenshots/compare/theme-0.5.1.png"><img src="docs/screenshots/compare/theme-0.5.1.png" width="420" alt="0.5.1"></a><br><sub>0.5.1</sub></td>
</tr>
</table>

**Il tasto destro sulla barra**

<table>
<tr>
<td align="center"><a href="docs/screenshots/compare/jumplist-0.4.png"><img src="docs/screenshots/compare/jumplist-0.4.png" width="420" alt="0.4"></a><br><sub>0.4</sub></td>
<td align="center"><a href="docs/screenshots/compare/jumplist-0.5.1.png"><img src="docs/screenshots/compare/jumplist-0.5.1.png" width="420" alt="0.5.1"></a><br><sub>0.5.1</sub></td>
</tr>
</table>

**La modalità scura**

<table>
<tr>
<td align="center"><a href="docs/screenshots/compare/dark-0.3.png"><img src="docs/screenshots/compare/dark-0.3.png" width="420" alt="0.3"></a><br><sub>0.3</sub></td>
<td align="center"><a href="docs/screenshots/compare/dark-0.4.png"><img src="docs/screenshots/compare/dark-0.4.png" width="420" alt="0.4"></a><br><sub>0.4</sub></td>
</tr>
</table>

</details>

## In arrivo

Non c'è una data: ogni versione esce dopo essere stata usata per un po' senza sorprese.

- **0.6**, ora in prova privata: Paint e Calcolatrice senza Wine, Mail con qualsiasi provider IMAP, un Task Manager più ricco, temi scuri con le
  palette Rosé Pine, Catppuccin, Nord e Gruvbox, tiling alla maniera di Hyprland, colori delle cartelle, aggiornamenti con un clic e l'italiano.
  Le versioni uscite finora sono in inglese, qualunque sia la lingua del disco.
- **1.0**: un installer nello stile della prima configurazione di Vista.

<p align="center"><a href="docs/screenshots/60-peek-0.6.jpg"><img src="docs/screenshots/60-peek-0.6.jpg" width="760" alt="Un assaggio della 0.6 😉"></a><br><sub>Un assaggio della 0.6 😉</sub></p>

## Domande

**È un tema per KDE o GNOME?** No, è un desktop a sé: lo scegli nella schermata di accesso, accanto a quelli che hai già, che restano come sono.

**Serve un disco di Vista?** Sì, una ISO tua, una volta sola, per la grafica. Wayhorn non la contiene e non può dartela.

**Fa girare i programmi di Windows?** Da solo no: per quelli c'è Wine, come su qualsiasi desktop Linux. Wayhorn lo usa solo per cose facoltative, come i giochi di Vista.

**Va sul mio computer vecchio?** Probabilmente sì. Se la scheda video è troppo vecchia per la sfocatura, Wayhorn sceglie da solo un aspetto più leggero.

**Posso aiutare?** Sì. Racconta che cosa non va in una [segnalazione](https://github.com/MeraMadness/Wayhorn/issues), oppure manda una modifica: il codice è sotto GPL 3.

## Scorciatoie

| Tasti | |
|---|---|
| Win | menu Start; poi scrivi per cercare, oppure usa frecce, Tab e Invio |
| Win, →, →, → | il suo menu di spegnimento: U spegne, R riavvia, S sospende, L disconnette, O blocca |
| tasto Menu o Maiusc+F10 | nel menu Start: il menu del tasto destro |
| Ctrl+rotella, Ctrl++ / Ctrl+-, Ctrl+0 | nel Prompt dei comandi: testo più grande, più piccolo, normale |
| Win+Ctrl+T | tiene la finestra sempre in primo piano (anche dal menu della barra del titolo) |
| Win+Tab | Flip 3D |
| Alt+Tab | le finestre aperte, con miniature dal vivo |
| Win+D | mostra il desktop |
| Win+E | la tua cartella home |
| Win+R | Esegui |
| Win+1 … 9 | i programmi della barra |
| Win+Invio | terminale |
| Win+Maiusc+S | Strumento di cattura |
| Win+L | blocca |
| Win+frecce | affianca, ingrandisci, ripristina |
| Win+Maiusc+Sinistra / Destra | manda la finestra al monitor successivo |
| Ctrl+Maiusc+Esc | Task Manager |
| tre dita / quattro dita | sposta una finestra / cambia area di lavoro, Flip 3D, desktop (touchpad) |

In una finestra (`tools/dev-run.sh`) Alt prende il posto del tasto Windows.

## Riferimento

I dettagli, per quando servono. Clicca per aprire.

<details>
<summary><b>Tutti i programmi e cosa fanno</b></summary>

| programma | ruolo |
| --- | --- |
| `wayhorn-compositor` | cornici di vetro delle finestre (sfocatura, ombra, angoli), titolo e icona, pulsanti della barra del titolo, sposta/ridimensiona/ingrandisci/riduci, Flip 3D, layer-shell, foreign-toplevel |
| `wayhorn-taskbar` | pulsante Start, avvio veloce, pulsanti delle attività, area di notifica (host/watcher StatusNotifier + dbusmenu), indicatori di volume e rete, orologio, tooltip |
| `wayhorn-startmenu` | menu Start (sempre residente, aperto con un segnale): programmi fissati/recenti/tutti, ricerca, collegamenti, menu di spegnimento |
| `wayhorn-clock` | riquadro dell'orologio: calendario + orologio analogico |
| `wayhorn-volume`, `wayhorn-network` | riquadri dell'area di notifica |
| `wayhorn-desktop` | icone del desktop: cartella utente, Computer, Rete, Cestino, Pannello di controllo, poi tutto ciò che c'è in `~/Desktop` (cartelle, file, lanciatori `.desktop`); clic seleziona, doppio clic apre, trascina per disporre (posizioni in `~/.config/wayhorn/desktop-icons`), menu col tasto destro (Aggiorna, Nuova cartella, Nuovo documento di testo, Apri terminale qui, Personalizza; Apri/Elimina su un'icona) |
| `wayhorn-explorer --games` | Esplora giochi, impaginato come quello di Vista (lo apre il pulsante Giochi del menu Start): un riquadro grande per ogni lanciatore `.desktop` della categoria Game (Steam e gli altri di rete esclusi), viste Riquadri / Dettagli, colonne ordinabili, ricerca, immagine del gioco selezionato, classificazioni ed editore/sviluppatore/versione, dettagli al passaggio del mouse, doppio clic o Invio per giocare, menu Gioca / Opzioni / Strumenti. "Ultima partita" è in `~/.config/wayhorn/games-played`; Opzioni può spegnere la cronologia o mostrare solo i giochi Windows `wayhorn-*`. I dettagli dei giochi di Vista vengono da una tabella letta dal vero Esplora giochi |
| `wayhorn-explorer` (archivi e immagini disco) | zip, 7z, rar, tar.*, cab, iso, img/ima, dmg, wim, vhd... si aprono come cartelle (doppio clic; sola lettura, niente viene montato): sfoglia, apri un file (estratto in `~/.cache/wayhorn/arc`), Copia / trascina fuori, **Estrai tutto** (barra dei comandi, tasto destro) con la finestra di destinazione di Vista, avanzamento e richiesta di password. Serve 7-Zip (`7zz`, `7z` o `7za`; Gentoo `app-arch/p7zip`) |
| `wayhorn-sidebar` | sidebar ancorata, una copia di quella di Vista: senza pannello, Orologio / Titoli dei feed / Presentazione con la grafica originale, la pillola +, un pulsante di chiusura al passaggio e i controlli della presentazione; anche Calendario (la pagina del giorno), Misuratore CPU e Note usano la grafica di Vista, Meteo (da wttr.in) usa la rete solo dopo che gli dai una città nelle opzioni; si aggiungono tutti dalla raccolta. Titoli dei feed mostra un vero feed RSS/Atom quando è impostato `WAYHORN_FEED_URL` (o la prima riga di `~/.config/wayhorn/feed`), quattro per pagina come Vista; trascina un gadget per riordinarlo (`~/.config/wayhorn/sidebar`). La presentazione usa `~/Pictures` (o `WAYHORN_SLIDESHOW_DIR`, altrimenti l'immagine di esempio di Vista) |
| `wayhorn-gadgets` | la Raccolta gadget (la apre il + della sidebar): selezione, doppio clic o Invio aggiunge un gadget |
| `wayhorn-wmp` | Windows Media Player 11: la tua raccolta, playlist, visualizzazioni, YouTube Music |
| `wayhorn-photos`, `wayhorn-dvdmaker`, `wayhorn-mail` | Raccolta foto, DVD Maker, Mail |
| `wayhorn-notepad`, `wayhorn-cmd`, `wayhorn-snip` | Blocco note, Prompt dei comandi, Strumento di cattura |
| `wayhorn-personalize` | Personalizzazione e le sue pagine: temi, sfondi, colori, salvaschermi, suoni, puntatori, schermi |
| `wayhorn-taskmgr`, `wayhorn-run`, `wayhorn-help` | Task Manager, Esegui, Guida e supporto |
| `wayhorn-lock` | blocco dello schermo (ext-session-lock-v1 + PAM): la schermata di accesso di Vista con riquadro utente e campo password |
| `wayhorn-greeter` | la schermata di accesso per greetd (riquadri utente, password, menu di spegnimento), avviata con `wayhorn-compositor --greeter` |
| `wayhorn-wallpaper` | lo sfondo del desktop su tutti i monitor: immagini, video, sfondi a rotazione, anche uno diverso per ogni monitor |
| `wayhorn-cleanmgr` | Pulizia disco, come quella di Vista: cache dei browser e dei gestori di pacchetti, Cestino, file temporanei vecchi, miniature, report errori; con "Files from all users" (tramite la UAC) anche le cache dei pacchetti del sistema, i dump di memoria e i log vecchi |
| `wayhorn-services` | Servizi, come services.msc di Vista: i servizi di OpenRC o systemd, da avviare, fermare e impostare su Automatico, Manuale o Disabilitato (tramite la UAC), con descrizioni e dipendenze |
| `wayhorn-diskmgmt` | Gestione disco, come diskmgmt.msc di Vista, con la coda e gli strumenti di GParted: crea, formatta, ridimensiona, sposta, controlla ed elimina i volumi; non scrive niente finché non premi Apply (tramite UAC) |
| `wayhorn-photobooth` | Wayhorn Photo Booth: la fotocamera come specchio (V4L2), conto alla rovescia e flash, una o quattro foto, effetti, la striscia delle foto fatte |
| `wayhorn-calendar` | Wayhorn Calendar, sul modello di Windows Calendar: viste giorno, settimana e mese, appuntamenti ricorrenti, attività, promemoria, file `.ics`, iscrizioni |
| `wayhorn-themes` | Install Themes: procedura guidata per i temi dalle immagini disco di Longhorn, dai temi di Vista scaricati e dai file `.msstyles`, e per l'aspetto Wayhorn di altri programmi |
| `wayhorn-winsat` | valuta il computer da 1.0 a 5.9 per Informazioni sulle prestazioni (è una stima: Microsoft non ha mai pubblicato le sue tabelle) |
| `wayhorn-eventvwr` | Visualizzatore eventi, come eventvwr.msc di Vista: gli eventi di journald o dei file syslog (Applicazione, Sicurezza, Installazione dal gestore di pacchetti, Sistema, il kernel e gli altri log di /var/log), Panoramica e riepilogo, filtri, Trova, Proprietà evento, Salva eventi con nome |
| `wayhorn-mblctr` | Centro PC portatile, come quello di Vista: luminosità, volume, batteria e piano energetico, wireless, schermi esterni e presentazioni, una casella ciascuno |
| `wayhorn-mediacenter` | Wayhorn Media Center, il Media Center di Vista: immagini, video, musica con visualizzazioni, TV dalle liste IPTV gratuite con guida e registrazione, Jellyfin, giochi degli emulatori; tastiera, gamepad e telecomandi Media Center ([docs/mediacenter.it.md](docs/mediacenter.it.md)) |

</details>

<details>
<summary><b>Monitor, tastiera, desktop, Bluetooth e file di configurazione</b></summary>

Scorciatoie (Mod = Alt in una finestra, il tasto Windows in una sessione vera): tocca Win = Start, Mod+Tab = Flip 3D
(rilascia Mod per scegliere, Tab/Maiusc+Tab/frecce per scorrere, Invio o clic per scegliere, Esc per annullare; le schede si
aggiornano dal vivo), Mod+D = mostra desktop, Mod+E = cartella home, Mod+L = blocca, Mod+Sinistra/Destra = affianca a metà,
Mod+Su = ingrandisci, Mod+Giù = ripristina/riduci, Mod+1 … 9 = i programmi della barra, Mod+Invio = terminale, Mod+Esc = esci.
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
("Add a Bluetooth device...", con il codice da confrontare o scrivere se il dispositivo lo chiede) e apre blueman/blueberry se installati. I dispositivi audio come una
soundbar compaiono poi come uscite di PipeWire.

Tastiera: il layout del tuo sistema e poi quello americano, si cambia con Alt+Maiusc. Si modifica in `~/.config/wayhorn/keyboard`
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

</details>

<details>
<summary><b>Menu della barra, Task Manager ed extra</b></summary>

- Tasto destro su un pulsante delle attività per il menu della finestra (Ripristina, Riduci, Ingrandisci, Chiudi), sulla barra o sull'orologio per Mostra desktop / Task Manager, sul pulsante Start per Apri / Esplora.
- `wayhorn-taskmgr` (Ctrl+Maiusc+Esc, o Avvia Gestione attività dalla barra): schede Applicazioni, Processi e Prestazioni, scritto in C. Se "Termina operazione" non chiude una finestra entro 5 secondi, chiede come Windows se chiudere il programma che non risponde.
- `wayhorn-run` (Win+R) è la finestra Esegui di Vista: comandi, nomi di Windows come `services.msc`, cartelle, documenti e indirizzi, con gli ultimi 26 comandi e i suggerimenti mentre scrivi. `winver` apre Informazioni su Wayhorn con l'aspetto di Vista (o della build Longhorn del tema). Le app Qt nella sessione prendono un aspetto Fusion chiaro (`WAYHORN_KEEP_QT_THEME=1` tiene il tuo tema Qt).

</details>

<details>
<summary><b>Menu Start classico</b></summary>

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

</details>

<details>
<summary><b>Temi, stili della shell e stili visivi</b></summary>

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

</details>

<details>
<summary><b>Copia dei file: nomi uguali</b></summary>

Copia e Sposta mostrano la finestra di avanzamento di Vista (l'animazione dei fogli che volano viene dalla tua immagine
d'installazione, vedi "Da dove viene la grafica") e, in caso di nomi uguali, la finestra "Copia file" con i due file affiancati,
Copia e sostituisci / Non copiare / Copia, ma mantieni entrambi i file (la copia diventa `nome (2).ext`), Annulla, e "Esegui
questa operazione per tutti gli elementi correnti" quando gli elementi sono più di uno.

</details>

<details>
<summary><b>Tiling, aree di lavoro e regole delle finestre</b></summary>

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
| Mod+Ctrl+1 … 9 | cambia l'area di lavoro del monitor sotto il puntatore (ogni monitor ha la sua) |
| Mod+Maiusc+1 … 9 | manda la finestra attiva in quell'area di lavoro |
| trascina una finestra affiancata su un altro riquadro | le due si scambiano di posto (in tiling) |
| Mod+F, Alt+Invio (X11) | schermo intero |

Mod+1 … 9 aprono i programmi della barra; spegni *Window Manager > Win+1 to 9 Opens Programs* per avere lì le aree di lavoro.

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

</details>

<details>
<summary><b>App facoltative: Internet Explorer, i giochi di Vista, Memento</b></summary>

Nessuna serve alla shell; ognuna aggiunge un programma e dice cosa le serve.

| App | Cos'è | Come averla |
|---|---|---|
| Internet Explorer 9 | Firefox in un suo profilo, vestito da IE9: una riga sul vetro, il menu Strumenti di IE9, Informazioni su Internet Explorer. Il tuo profilo normale di Firefox non viene toccato. | Firefox installato; `tools/extract-ie9-assets.py` per la grafica; lancia `wayhorn-ie9` (`wayhorn-ie9 --import` copia cookie e componenti aggiuntivi dal tuo profilo di Firefox, con entrambi i Firefox chiusi). |
| I giochi di Vista | Chess Titans, FreeCell, Hearts, InkBall, Mahjong Titans, Prato fiorito, Purble Place, Solitario, Spider sotto Wine, elencati in Giochi. | `wine`; `tools/extract-games.sh` li prende dalla tua immagine d'installazione e li fa funzionare (`tools/wayhorn-games-setup.sh` da solo se li hai copiati tu). |
| Accessori di Vista (Paint e altri) | I programmi originali sotto Wine, con i loro testi inglesi uniti. | `wine`; `tools/wayhorn-apps-extract.sh` li copia in `~/Vista Apps/`. |
| Memento | Il gestore della libreria PS2 (giochi OPL su un disco PS2, SSD, scheda SD o chiavetta USB) come Esplora giochi di Vista, vedi sotto. | Memento installato, e Wayhorn compilato con `-Dmemento_src=/percorso/di/memento`. |

#### Memento in Aero

[Memento](https://github.com/MeraMadness/memento) gestisce i giochi di un disco PS2, SSD, scheda SD o chiavetta USB per OPL.
Wayhorn può mostrarlo come Esplora giochi di Vista: `wayhorn-explorer --memento [dispositivo o cartella]` (menu Start:
Wayhorn Memento). Elenca i dischi che si possono aprire, poi i giochi di quello aperto con copertina, piattaforma, regione, seriale,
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

</details>

### Guide

- [Grafica (local-assets)](docs/assets.md): come ricavare la grafica di Vista dal tuo supporto d'installazione, che il repository non contiene.
- [Design system di Vista](docs/design-system.md): caratteri, colori, misure, disposizioni e animazioni del tema Aero, letti dal tuo `aero.msstyles` con `tools/msstyles-dump.py`.
- [Altre distribuzioni](docs/distros.md) e [NixOS](docs/nixos.md): `tools/wayhorn-doctor.sh`, cosa controlla e i comandi d'installazione per distribuzione.
- [Portatili e touch](docs/laptops.md): tasti di volume, luminosità e lettore, touchpad e touchscreen.
- [Gadget della Sidebar](docs/gadgets.md): scrivere un gadget tuo (vedi `examples/gadgets/`).
- [Pubblicare una versione](docs/releasing.md): le sezioni del changelog, i tag e le release di GitHub, con `tools/release.sh`.
- [Media Center](docs/mediacenter.it.md): Wayhorn Media Center: cosa fa (TV, guida, registrazione, Jellyfin, giochi degli emulatori), i comandi (tastiera, gamepad, telecomando) e come provarlo.
- [Il clone di Windows Media Player 11](docs/wmp11-design.md) e [la sua grafica](docs/wmp11-assets.md) (in inglese).

Il resto della documentazione è in inglese.

## Licenza

Wayhorn è software libero con licenza [GPL 3.0](LICENSE). È un progetto amatoriale, non fatto né approvato da Microsoft. Windows, Windows
Vista e Aero sono nomi di Microsoft, e la loro grafica non è mai in questo repository.

Grazie agli autori di [vistathemeplasma](https://github.com/aeroshell-desktop/vistathemeplasma) (catpswin56, WackyIdeas e altri): sono loro le skin vettoriali di menu Start, barra, orologio e volume. Grazie a **catpswin56** per [ExecBin](https://gitgud.io/catpswin56/execbin) e a **WackyIdeas** per [Linver](https://gitgud.io/wackyideas/linver), le finestre Esegui e Informazioni che Wayhorn ha usato fino alla 0.4. Quelle di oggi sono riscritte da zero in C, guardando Vista.

In caso di differenze, fa fede il [README in inglese](README.md).
