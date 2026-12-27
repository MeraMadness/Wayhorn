#!/bin/sh
# Wayhorn's guided installation: it asks everything first, shows what it is going to do, and then does it.
#
#     ./setup.sh             ask, then install (run it as yourself, not as root)
#     ./setup.sh --plan      ask and show the plan, change nothing
#     ./setup.sh --help
#
# It drives the scripts in tools/, which also work one by one (docs/distros.md). Stopped half way? Run it again: what is done is skipped.
# Everything the steps print is kept in ~/.cache/wayhorn/setup.log
set -u
ROOT=$(cd "$(dirname "$0")" && pwd); cd "$ROOT" || exit 1
PLAN=0
for a in "$@"; do case $a in --plan) PLAN=1 ;; -h|--help) sed -n 2,10p "$0"; exit 0 ;; *) echo "unknown option: $a" >&2; exit 1 ;; esac; done
PATH=$PATH:/usr/sbin:/sbin:/usr/local/sbin
CONF="${XDG_CONFIG_HOME:-$HOME/.config}/wayhorn"; LOG="${XDG_CACHE_HOME:-$HOME/.cache}/wayhorn/setup.log"

# ---- talking ----
if [ -t 1 ]; then B=$(printf '\033[1m'); C=$(printf '\033[36m'); R=$(printf '\033[31m'); G=$(printf '\033[32m'); N=$(printf '\033[0m'); else B= C= R= G= N=; fi
IT=0
t() { [ $IT = 1 ] && printf '%s' "$2" || printf '%s' "$1"; }          # t ENGLISH ITALIAN
say() { t "$1" "$2"; echo; }
title() { printf '\n%s== ' "$B$C"; t "$1" "$2"; printf '%s\n' "$N"; }
bad() { printf '%s' "$R"; t "$1" "$2"; printf '%s\n' "$N"; }
input() { # the answer goes in $REPLY_; the end of the input ends the script, it never means yes
	printf '%s> %s' "$B" "$N"; IFS= read -r REPLY_ || { echo; say "No more answers: stopping. Nothing else was changed." "Nessuna risposta: mi fermo. Non ho cambiato altro."; exit 1; }
}
yes_no() { # yes_no DEFAULT(y/n) ENGLISH ITALIAN
	while :; do
		t "$2" "$3"; [ "$1" = y ] && t " [Y/n]" " [S/n]" || t " [y/N]" " [s/N]"; echo; input
		case ${REPLY_:-$1} in y|Y|yes|s|S|si|Si|sì) return 0 ;; n|N|no|No) return 1 ;; esac
	done
}
choose() { # choose DEFAULT N : a number from 1 to N in $REPLY_
	while :; do input; REPLY_=${REPLY_:-$1}; case $REPLY_ in *[!0-9]*) ;; *) [ "$REPLY_" -ge 1 ] && [ "$REPLY_" -le "$2" ] && return 0 ;; esac; say "A number from 1 to $2, please." "Scrivi un numero da 1 a $2."; done
}
path_of() { # a typed or dropped path: quotes, "\ " and ~ as terminals and people write them
	printf '%s' "$1" | sed -e "s/^[[:space:]]*//; s/[[:space:]]*\$//; s/^'\\(.*\\)'\$/\\1/; s/^\"\\(.*\\)\"\$/\\1/; s/\\\\\\(.\\)/\\1/g; s|^file://||; s|^~/|$HOME/|"
}
opt_set() { # opt_set FILE KEY VALUE : one line of a settings file, the others stay
	mkdir -p "$CONF"; f=$CONF/$1; touch "$f"; { grep -v "^$2=" "$f"; echo "$2=$3"; } > "$f.new"; mv "$f.new" "$f"
}

case ${LC_ALL:-${LC_MESSAGES:-${LANG:-}}} in it*) IT=1 ;; esac
[ "$(id -u)" -ne 0 ] || { bad "Run this as yourself, not as root: it asks for the password when it needs it." "Lancialo come utente normale, non come root: la password la chiede quando serve."; exit 1; }
echo "$B$C"; echo "  Wayhorn"; echo "$N"
echo "Language / Lingua:   1) English   2) Italiano   [$((IT + 1))]"; choose $((IT + 1)) 2; IT=$((REPLY_ - 1))
say "I ask a few questions first. Nothing changes until you have seen the whole plan and said yes. Enter takes the answer in brackets." \
	"Prima ti faccio qualche domanda. Non cambio niente finché non hai visto tutto il piano e detto di sì. Invio accetta la risposta tra parentesi."

# ---- what is here ----
[ -r /etc/os-release ] && OS=$(. /etc/os-release; echo "${PRETTY_NAME:-$ID}") && ID_=$(. /etc/os-release; echo "$ID") || { OS=Linux; ID_=; }
if [ "$ID_" = nixos ]; then
	bad "This is NixOS, where programs are not installed by scripts. Follow docs/nixos.md instead: it takes a few lines in your configuration." \
		"Questo è NixOS, dove i programmi non si installano con uno script. Segui docs/nixos.md: bastano poche righe nella tua configurazione."; exit 1; fi
if [ -d /run/systemd/system ]; then INIT=systemd; elif command -v rc-update >/dev/null 2>&1; then INIT=openrc; elif [ -d /etc/sv ] && [ -d /var/service ]; then INIT=runit; else INIT=other; fi
SU=; for s in sudo doas; do command -v $s >/dev/null 2>&1 && { SU=$s; break; }; done
title "This computer" "Questo computer"
echo "   $OS, $(uname -m), $INIT"
[ -n "$SU" ] || { bad "Neither sudo nor doas is installed: install one of them and allow your user to use it, then start again." "Non ci sono né sudo né doas: installane uno, abilita il tuo utente e ricomincia."; [ $PLAN = 1 ] || exit 1; }
free=$(df -Pk "$ROOT" | awk 'NR==2 {print int($4 / 1048576)}')
[ "$free" -ge 12 ] || say "   Only $free GB free here: unpacking a Vista disc needs about 12 GB for a while." "   Qui ci sono solo $free GB liberi: per estrarre il disco di Vista ne servono circa 12 per un po'."

svc_have() { case $INIT in systemd) systemctl cat "$1.service" >/dev/null 2>&1 ;; openrc) [ -e "/etc/init.d/$1" ] ;; runit) [ -d "/etc/sv/$1" ] ;; *) false ;; esac; }
svc_on() { case $INIT in systemd) systemctl is-enabled -q "$1" 2>/dev/null && systemctl is-active -q "$1" ;; openrc) rc-update show 2>/dev/null | awk '{print $1}' | grep -qx "$1" ;; runit) [ -e "/var/service/$1" ] ;; *) true ;; esac; }
svc_enable() { case $INIT in systemd) $SU systemctl enable --now "$1" ;; openrc) $SU rc-update add "$1" default && $SU rc-service "$1" start ;; runit) $SU ln -s "/etc/sv/$1" /var/service/ ;; esac; }

# ---- the questions ----
title "1. Vista's artwork" "1. La grafica di Vista"
ART=local-assets/wayhorn; ISO=; PACK=; ARTDO=keep
[ -d $ART ] && [ -n "$(ls -A $ART 2>/dev/null)" ] && HAVE=1 || HAVE=0
[ $HAVE = 0 ] || say "   The artwork is already here, in $ART." "   La grafica c'è già, in $ART."
if [ $HAVE = 0 ] || yes_no n "Extract it again from a Vista disc?" "Vuoi estrarla di nuovo da un disco di Vista?"; then
	say "Wayhorn draws with the pictures of your own Windows Vista disc, which it may not distribute. Where is its image? Type the path of the .iso (or install.wim), or drop the file on this window." \
		"Wayhorn usa le immagini del tuo disco di Windows Vista, che non può distribuire. Dov'è la sua immagine? Scrivi il percorso della .iso (o install.wim), oppure trascina il file su questa finestra."
	for f in "$HOME"/*[Vv]ista*.iso "$HOME"/Downloads/*[Vv]ista*.iso "$HOME"/Scaricati/*[Vv]ista*.iso; do [ -f "$f" ] && { ISO=$f; break; }; done
	[ -z "$ISO" ] || echo "   [$ISO]"
	while :; do
		input; p=$(path_of "$REPLY_"); p=${p:-$ISO}
		case $p in /*|"") ;; *) p=$PWD/$p ;; esac
		[ -n "$p" ] && [ -f "$p" ] && [ -s "$p" ] && { ISO=$p; ARTDO=extract; break; }
		bad "There is no such file: ${p:-(nothing typed)}. Try again, or press Ctrl+C to stop." "Il file non c'è: ${p:-(non hai scritto niente)}. Riprova, o premi Ctrl+C per fermarti."
	done
fi
if [ -s local-assets/wayhorn-manual-assets.tar.zst ]; then PACK=1; fi

title "2. The logon screen" "2. La schermata di accesso"
DM=$(sh tools/setup-greetd.sh --which 2>/dev/null); DM=${DM#display-manager:}; GREET=0
if [ -f /etc/greetd/config.toml ] && grep -q wayhorn-greeter /etc/greetd/config.toml; then say "   Vista's logon screen is already set up." "   La schermata di accesso di Vista è già impostata."
else
	say "   Now the computer starts with: ${DM:-the text login}" "   Ora il computer parte con: ${DM:-l'accesso testuale}"
	say "1) Keep it, and choose \"Wayhorn Desktop\" there (safe)" "1) Lascialo, e scegli lì \"Wayhorn Desktop\" (sicuro)"
	say "2) Vista's own logon screen, through greetd (can be undone)" "2) La schermata di accesso di Vista, con greetd (si può annullare)"
	[ -z "$DM" ] && d=2 || d=1; echo "[$d]"; choose $d 2; [ "$REPLY_" = 2 ] && GREET=1
fi

title "3. Keyboard" "3. Tastiera"
KB=$(sed -n 's/^layout=//p' "$CONF/keyboard" 2>/dev/null | head -1); KBSET=
[ -n "$KB" ] || KB=$(sed -n 's/^XKBLAYOUT="*\([^"]*\)"*$/\1/p' /etc/default/keyboard /etc/vconsole.conf 2>/dev/null | head -1)
[ -n "$KB" ] || KB=$(sed -n 's/.*Option[[:space:]]*"XkbLayout"[[:space:]]*"\([^"]*\)".*/\1/p' /etc/X11/xorg.conf.d/*.conf 2>/dev/null | head -1)
[ -n "$KB" ] || KB=$(sed -n 's/^\(KEYMAP\|keymap\)="*\([a-z][a-z]\)"*$/\2/p' /etc/vconsole.conf /etc/conf.d/keymaps /etc/rc.conf 2>/dev/null | head -1); [ "$KB" != uk ] || KB=gb
[ -n "$KB" ] || { case ${LANG:-} in it*) KB=it ;; de*) KB=de ;; fr*) KB=fr ;; es*) KB=es ;; pt_BR*) KB=br ;; pt*) KB=pt ;; en_GB*) KB=gb ;; *) KB=us ;; esac; }
say "The layout: it, us, gb, de, fr, es... Two with a comma (it,us). [$KB]" "La disposizione: it, us, gb, de, fr, es... Due con la virgola (it,us). [$KB]"
while :; do input; k=${REPLY_:-$KB}; case $k in *[!a-z,]*) bad "Only small letters and commas." "Solo lettere minuscole e virgole." ;; *) KBSET=$k; break ;; esac; done

title "4. Looks and speed" "4. Aspetto e velocità"
say "1) Automatic: full glass on a normal graphics card, light on small computers and virtual machines" "1) Automatico: vetro completo con una scheda grafica normale, leggero su piccoli computer e macchine virtuali"
say "2) Everything on" "2) Tutto attivo"; say "3) Light: a cheaper blur" "3) Leggero: sfocatura più economica"; say "4) Lightest: no blur, no animations (Raspberry Pi, old computers)" "4) Minimo: niente sfocatura né animazioni (Raspberry Pi, vecchi computer)"
case $(sed -n 's/^performance=//p' "$CONF/compositor" 2>/dev/null) in full) d=2 ;; lite) d=3 ;; basic) d=4 ;; *) d=1 ;; esac
echo "[$d]"; choose $d 4; case $REPLY_ in 1) PERF=auto ;; 2) PERF=full ;; 3) PERF=lite ;; 4) PERF=basic ;; esac

title "5. Bluetooth" "5. Bluetooth"
BT=0
if { svc_have bluetooth && svc_on bluetooth; } || { svc_have bluetoothd && svc_on bluetoothd; }; then say "   Its service is already on." "   Il servizio è già attivo."
elif ls /sys/class/bluetooth/hci* >/dev/null 2>&1; then yes_no y "This computer has Bluetooth. Turn its service on, now and at every start?" "Questo computer ha il Bluetooth. Attivo il servizio, ora e a ogni avvio?" && BT=1
else yes_no n "I see no Bluetooth adapter. Turn the service on all the same (for a USB adapter)?" "Non vedo un adattatore Bluetooth. Attivo comunque il servizio (per un adattatore USB)?" && BT=1; fi

EXTRA=0
if [ -d third_party-src/execbin ] && [ ! -x build/execbin ]; then title "6. Extra programs" "6. Programmi in più"
	yes_no y "Build the Run box (Win+R) and About Windows too? They need Qt 6; if that is missing, the rest works all the same." "Compilo anche Esegui (Win+R) e Informazioni su Windows? Servono le Qt 6; se mancano, il resto funziona lo stesso." && EXTRA=1; fi

# ---- the plan ----
title "The plan" "Il piano"
say " - install the packages that are missing ($SU; the list is shown first)" " - installo i pacchetti che mancano ($SU; prima ti mostro l'elenco)"
[ $ARTDO = keep ] && say " - keep the artwork that is here" " - tengo la grafica che c'è" || say " - take the artwork out of $ISO (some minutes)" " - estraggo la grafica da $ISO (alcuni minuti)"
[ -z "$PACK" ] || say " - unpack your private artwork archive" " - scompatto il tuo archivio privato di grafica"
say " - keyboard $KBSET, performance $PERF (in $CONF)" " - tastiera $KBSET, prestazioni $PERF (in $CONF)"
[ $EXTRA = 0 ] || say " - build the extra programs" " - compilo i programmi in più"
say " - build Wayhorn and install it in /usr/local ($SU)" " - compilo Wayhorn e lo installo in /usr/local ($SU)"
say " - turn on the services a desktop needs, if they are off: D-Bus, session and permissions" " - attivo i servizi che servono a un desktop, se sono spenti: D-Bus, sessione e permessi"
[ $BT = 0 ] || say " - turn Bluetooth on" " - attivo il Bluetooth"
[ $GREET = 0 ] || say " - Vista's logon screen from the next start (undo: $SU tools/setup-greetd.sh --undo)" " - schermata di accesso di Vista dal prossimo avvio (per annullare: $SU tools/setup-greetd.sh --undo)"
[ $PLAN = 0 ] || { echo; say "Only the plan was asked for: nothing was changed." "Hai chiesto solo il piano: non ho cambiato niente."; exit 0; }
echo; yes_no y "Start?" "Comincio?" || { say "Nothing was changed." "Non ho cambiato niente."; exit 0; }

# ---- doing it ----
mkdir -p "$(dirname "$LOG")"; echo "== $(date) $OS" >> "$LOG"; FAILED=
ST=$(mktemp) || exit 1; trap 'rm -f "$ST"' EXIT
step() { # step NEEDED(1/0) ENGLISH ITALIAN COMMAND... : on a failure again, go on without it, or stop
	need=$1 e=$2 i=$3; shift 3; title "$e" "$i"
	while :; do
		{ "$@" 2>&1; echo $? > "$ST"; } | tee -a "$LOG"
		[ "$(cat "$ST")" = 0 ] && { printf '%s' "$G"; t "done" "fatto"; printf '%s\n' "$N"; return 0; }
		bad "This step did not work: the reason is in the lines above (and in $LOG)." "Questo passaggio non è riuscito: il motivo è nelle righe qui sopra (e in $LOG)."
		if [ "$need" = 1 ]; then say "1) Try again   2) Stop here (run ./setup.sh again later)   [1]" "1) Riprova   2) Fermati qui (poi rilancia ./setup.sh)   [1]"; choose 1 2; [ "$REPLY_" = 2 ] && exit 1
		else say "1) Try again   2) Go on without it   3) Stop here   [2]" "1) Riprova   2) Vai avanti senza   3) Fermati qui   [2]"; choose 2 3; case $REPLY_ in 2) FAILED="$FAILED
 - $(t "$e" "$i")"; return 1 ;; 3) exit 1 ;; esac; fi
	done
}
services() {
	want="dbus polkit"; if svc_have elogind; then want="$want elogind"; elif [ $INIT != systemd ] && ! command -v loginctl >/dev/null 2>&1; then want="$want seatd"; fi; r=0
	[ $INIT != systemd ] || want=
	for s in $want; do svc_have $s || continue; svc_on $s && continue; echo "   $s"; svc_enable $s || r=1; done
	if command -v setup-devd >/dev/null 2>&1 && [ ! -d /run/udev/data ]; then echo "   udev"; $SU setup-devd udev && $SU rc-update -u || r=1; fi       # Alpine starts without it
	case " $want " in *" seatd "*) for g in seat _seatd; do getent group $g >/dev/null || continue; id -nG "$USER_" | tr ' ' '\n' | grep -qx $g && continue
		if command -v usermod >/dev/null 2>&1; then $SU usermod -aG $g "$USER_"; else $SU addgroup "$USER_" $g; fi || r=1; done ;; esac
	return $r
}
USER_=$(id -un)
bt_on() { for s in bluetooth bluetoothd; do svc_have $s || continue; svc_on $s && return 0; svc_enable $s; return; done; t "There is no Bluetooth service: install the package bluez." "Il servizio Bluetooth non c'è: installa il pacchetto bluez."; echo; return 1; }
greet() {
	if ! command -v greetd >/dev/null 2>&1; then
		case $(command -v emerge || command -v pacman || command -v dnf || command -v xbps-install || command -v apt-get || command -v zypper || command -v apk) in
		*emerge) $SU emerge -av gui-libs/greetd ;; *pacman) $SU pacman -S --needed greetd ;; *dnf) $SU dnf install greetd ;; *xbps-install) $SU xbps-install greetd ;;
		*apt-get) $SU apt-get install greetd ;; *zypper) $SU zypper install greetd ;; *apk) $SU apk add greetd greetd-openrc ;; esac || return 1
	fi
	$SU sh tools/setup-greetd.sh
}
extract() { sh tools/setup-assets.sh "$ISO"; [ -d $ART ] && [ -n "$(ls -A $ART)" ]; }

step 1 "Packages" "Pacchetti" sh tools/wayhorn-doctor.sh --install
[ $ARTDO = keep ] || step 1 "Artwork from the Vista disc" "Grafica dal disco di Vista" extract
[ -z "$PACK" ] || step 0 "Private artwork archive" "Archivio privato di grafica" sh tools/assets-private-pack.sh unpack
opt_set keyboard layout "$KBSET"; opt_set compositor performance "$PERF"
. tools/deps-env.sh
[ -f build/build.ninja ] || step 1 "Getting ready to build" "Preparo la compilazione" meson setup build
[ $EXTRA = 0 ] || step 0 "Extra programs" "Programmi in più" sh tools/build-extras.sh
step 1 "Build and install" "Compilazione e installazione" sh tools/install.sh
step 0 "Services" "Servizi" services
[ $BT = 0 ] || step 0 "Bluetooth" "Bluetooth" bt_on
[ $GREET = 0 ] || step 0 "Logon screen" "Schermata di accesso" greet

title "Finished" "Finito"
[ -z "$FAILED" ] || { bad "Wayhorn is installed, but these steps were left out:$FAILED" "Wayhorn è installato, ma questi passaggi sono rimasti indietro:$FAILED"; }
if [ $GREET = 1 ] && [ -f /etc/greetd/config.toml ]; then say "Restart the computer: Vista's logon screen appears." "Riavvia il computer: compare la schermata di accesso di Vista."
else say "Log off (after a first installation: restart) and choose \"Wayhorn Desktop\" where you log on; from a text login: wayhorn-session" "Esci dalla sessione (alla prima installazione: riavvia) e scegli \"Wayhorn Desktop\" all'accesso; da un accesso testuale: wayhorn-session"; fi
say "To remove it: $SU tools/uninstall-system.sh. If something is wrong: tools/wayhorn-doctor.sh" "Per rimuoverlo: $SU tools/uninstall-system.sh. Se qualcosa non va: tools/wayhorn-doctor.sh"
