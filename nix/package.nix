# Wayhorn for Nix. The artwork is not in here (it is Microsoft's, from your own Vista disc): the programs read it from /var/lib/wayhorn,
# where "sudo wayhorn-assets /path/to/vista.iso" puts it. See docs/nixos.md
{ lib, stdenv, meson, ninja, pkg-config, wayland-scanner, makeWrapper
, wlroots_0_20, scenefx, wayland, wayland-protocols, libxkbcommon, cairo, pango, fontconfig, librsvg, libglvnd, gdk-pixbuf, libxcb, pixman, libdrm
, libinput, glib, gst_all_1, pam, polkit, vte-gtk4, gtk4, libvterm-neovim, libsecret, json-glib, curl, sqlite, taglib, libexif, SDL2, mpv-unwrapped, libxcursor
, libxcb-wm, udev, seatd, shared-mime-info, hicolor-icon-theme, adwaita-icon-theme, tzdata
, xwayland, dbus, zenity, bash, xdg-utils, pipewire, wireplumber, pulseaudio, ffmpegthumbnailer, libjpeg, brightnessctl, playerctl, wl-clipboard
, grim, networkmanager, bluez, upower, yt-dlp, ffmpeg, xorriso, gnome-keyring, util-linux, pciutils, e2fsprogs, dosfstools, ntfs3g, exfatprogs, wimlib, _7zz
, icoutils, python3, glib-networking, coreutils, gnugrep, gnused, gawk, findutils, procps, file, which, zstd, kbd
}:
let
  # programs the shell runs by name
  programs = [ xwayland dbus zenity bash xdg-utils pipewire wireplumber pulseaudio ffmpegthumbnailer libjpeg.bin brightnessctl playerctl wl-clipboard
    grim networkmanager bluez upower yt-dlp ffmpeg xorriso gnome-keyring util-linux pciutils e2fsprogs dosfstools ntfs3g exfatprogs glib.bin curl
    coreutils gnugrep gnused gawk findutils procps file which ] ++ extractors;
  extractors = [ wimlib _7zz sevenz icoutils (python3.withPackages (p: [ p.pillow ])) zstd ];
  sevenz = stdenv.mkDerivation { name = "wayhorn-7z"; dontUnpack = true; installPhase = "mkdir -p $out/bin; ln -s ${lib.getExe _7zz} $out/bin/7z"; };
  gst = with gst_all_1; [ gstreamer gst-plugins-base gst-plugins-good gst-plugins-bad gst-libav ];
in
stdenv.mkDerivation {
  pname = "wayhorn";
  version = builtins.head (builtins.match ".*version: '([0-9.]+)'.*" (builtins.readFile ../meson.build));
  src = lib.fileset.toSource {
    root = ../.;
    fileset = lib.fileset.unions ([ ../src ../shell ../protocols ../meson.build ../meson_options.txt ../docs ./wayhorn-assets.sh ]
      ++ [ (lib.fileset.fileFilter (f: !(f.hasExt "pyc")) ../tools) ] ++ lib.optional (builtins.pathExists ../examples) ../examples);
  };
  nativeBuildInputs = [ meson ninja pkg-config wayland-scanner makeWrapper python3 ];
  buildInputs = [ wlroots_0_20 scenefx wayland wayland-protocols libxkbcommon cairo pango fontconfig librsvg libglvnd gdk-pixbuf libxcb pixman libdrm
    libinput glib pam polkit vte-gtk4 gtk4 libvterm-neovim libsecret json-glib curl sqlite taglib libexif libjpeg SDL2 mpv-unwrapped libxcursor
    libxcb-wm udev seatd ] ++ gst;

  # the places other distributions keep in /usr
  postPatch = ''
    grep -rlE '/usr/share/(icons|pixmaps|sounds|zoneinfo|mime|wayhorn)|/usr/local/share:/usr/share|/usr/local/bin:/usr/bin' src shell tools --include='*.c' --include='*.h' --include='*.sh' | while read -r f; do
      sed -i -e 's#/usr/local/share:/usr/share#/run/current-system/sw/share#g' -e 's#/usr/local/bin:/usr/bin:/bin#/run/wrappers/bin:/run/current-system/sw/bin#g' \
        -e 's#/usr/share/zoneinfo#/etc/zoneinfo#g' -e 's#/usr/share/\(icons\|pixmaps\|sounds\|mime\|wayhorn\)#/run/current-system/sw/share/\1#g' "$f"
    done
  '';
  installPhase = ''
    runHook preInstall
    cd ..
    WAYHORN_PACKAGE=1 sh tools/install-system.sh $out
    mkdir -p $out/share/wayhorn/frutiger $out/share/wayhorn/src
    for f in meadow lagoon aurora dew; do [ ! -f build/$f.png ] || install -m644 build/$f.png $out/share/wayhorn/frutiger/; done
    cp -r tools $out/share/wayhorn/src/                     # wayhorn-assets works from these
    install -m755 nix/wayhorn-assets.sh $out/bin/wayhorn-assets
    substituteInPlace $out/bin/wayhorn-assets --replace-fail @share@ $out/share/wayhorn
    install -m755 tools/wayhorn-desktop-entries.sh $out/bin/wayhorn-desktop-entries
    runHook postInstall
  '';
  # only the entry points are wrapped: everything else inherits their environment, and keeps its own name
  postFixup = ''
    for p in wayhorn-session wayhorn-greeter-session; do
      wrapProgram $out/bin/$p --suffix PATH : ${lib.makeBinPath programs} \
        --suffix GST_PLUGIN_SYSTEM_PATH_1_0 : ${lib.makeSearchPathOutput "lib" "lib/gstreamer-1.0" gst} \
        --suffix GIO_EXTRA_MODULES : ${glib-networking}/lib/gio/modules \
        --set-default GDK_PIXBUF_MODULE_FILE ${librsvg}/${gdk-pixbuf.moduleDir}.cache \
        --suffix XDG_DATA_DIRS : $out/share:${shared-mime-info}/share:${hicolor-icon-theme}/share:${adwaita-icon-theme}/share:${gtk4}/share/gsettings-schemas/${gtk4.name}
    done
    wrapProgram $out/bin/wayhorn-assets --prefix PATH : ${lib.makeBinPath (extractors ++ [ coreutils gnugrep gnused gawk findutils ])}
  '';
  passthru.providedSessions = [ "wayhorn" ];
  meta = {
    description = "Windows Vista's desktop, rebuilt for Wayland";
    homepage = "https://github.com/MeraMadness/Wayhorn";
    license = lib.licenses.gpl3Only;
    platforms = lib.platforms.linux;
    mainProgram = "wayhorn-session";
  };
}
