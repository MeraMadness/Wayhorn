project('wayhorn', 'c',
  version: '0.5.2',
  default_options: ['c_std=c11', 'warning_level=2', 'werror=false', 'buildtype=debugoptimized'])

add_project_arguments(['-DWLR_USE_UNSTABLE', '-D_POSIX_C_SOURCE=200809L'], language: 'c')

# libraries built by tools/build-deps-from-source.sh: install-system.sh copies them to PREFIX/lib/wayhorn/deps, where every program looks
# (the folder in your home, which meson adds by itself, cannot be read by the logon screen's user)
add_project_link_arguments('-Wl,-rpath,$ORIGIN/../lib/wayhorn/deps', language: 'c')

wlroots   = dependency('wlroots-0.20')
scenefx   = dependency('scenefx-0.5')
wl_server = dependency('wayland-server')
xkb       = dependency('xkbcommon')
m_dep     = meson.get_compiler('c').find_library('m')

# musl (Alpine, Void musl, Gentoo musl) gives a new thread 128 KiB of stack, glibc 8 MiB; several of Wayhorn's threads
# (scanners, thumbnails, the games' covers) keep large buffers on the stack. musl takes the default thread stack size from
# the program's PT_GNU_STACK, which -z stack-size sets: the same 8 MiB as glibc.
if not meson.get_compiler('c').has_header_symbol('features.h', '__GLIBC__')
  add_project_link_arguments('-Wl,-z,stack-size=8388608', language: 'c')
endif

# scenefx's release and its git head differ in small ways: the colour of a scene rect is `color` in the release and `fill.solid_color` in the head
cc = meson.get_compiler('c')
if cc.has_member('struct wlr_scene_rect', 'fill', prefix: '#include <scenefx/types/wlr_scene.h>', dependencies: [scenefx, wlroots, wl_server], args: ['-DWLR_USE_UNSTABLE'])
  add_project_arguments('-DSCENEFX_RECT_HAS_FILL', language: 'c')
endif
cairo     = dependency('cairo')
pangocairo = dependency('pangocairo')
fontconfig = dependency('fontconfig')
librsvg   = dependency('librsvg-2.0')
glesv2    = dependency('glesv2')

wl_protos = dependency('wayland-protocols')
proto_dir = wl_protos.get_variable('pkgdatadir')
scanner   = find_program('wayland-scanner')

protocols = {
  'xdg-shell':             proto_dir / 'stable/xdg-shell/xdg-shell.xml',
  'wlr-layer-shell-unstable-v1': 'protocols/wlr-layer-shell-unstable-v1.xml',
  'wlr-foreign-toplevel-management-unstable-v1': 'protocols/wlr-foreign-toplevel-management-unstable-v1.xml',
  'ext-session-lock-v1': proto_dir / 'staging/ext-session-lock/ext-session-lock-v1.xml',
  'xdg-decoration-unstable-v1': proto_dir / 'unstable/xdg-decoration/xdg-decoration-unstable-v1.xml',
  'wlr-output-management-unstable-v1': 'protocols/wlr-output-management-unstable-v1.xml',
  'wlr-output-power-management-unstable-v1': 'protocols/wlr-output-power-management-unstable-v1.xml',
  'wayhorn-glass-v1': 'protocols/wayhorn-glass-v1.xml',
}

proto_headers = []
foreach name, xml : protocols
  proto_headers += custom_target(name + '-header',
    input: xml,
    output: name + '-protocol.h',
    command: [scanner, 'server-header', '@INPUT@', '@OUTPUT@'])
endforeach
proto_headers += custom_target('wayhorn-glass-v1-code', input: 'protocols/wayhorn-glass-v1.xml',   # our own protocol: wlroots has no code for it
  output: 'wayhorn-glass-v1-protocol.c', command: [scanner, 'private-code', '@INPUT@', '@OUTPUT@'])

executable('wayhorn-compositor',
  ['src/main.c', 'src/gpu.c', 'src/output.c', 'src/view.c', 'src/peek.c', 'src/alttab.c', 'src/snap.c', 'src/anim.c', 'src/thumb.c', 'src/lock.c', 'src/flip3d.c', 'src/gl3d.c', 'src/opaque.c', 'src/frame.c', 'src/sysmenu.c', 'src/layer.c', 'src/shell.c', 'src/input.c', 'src/wm.c', 'src/power.c', 'src/mediakeys.c', 'src/osd.c', 'src/endsession.c', 'src/inputdev.c', 'src/protocols.c', 'src/winicon.c', 'src/wincapture.c', 'shell/ui.c', 'shell/wstyle.c', 'shell/logon.c', 'shell/logonlh.c', proto_headers],
  dependencies: [scenefx, wlroots, wl_server, dependency('libdrm'), xkb, cairo, pangocairo, fontconfig, librsvg, glesv2, m_dep, dependency('gdk-pixbuf-2.0'), dependency('xcb'), dependency('libinput'), dependency('pixman-1')],
  install: true)

install_data('tools/wayhorn-volumectl', 'tools/wayhorn-brightness', 'tools/wayhorn-ie9', install_dir: get_option('bindir'), install_mode: 'rwxr-xr-x')

# ---- shell clients (layer-shell) ----
wl_client = dependency('wayland-client')

client_gen = []
dmabuf_xml = proto_dir / 'stable/linux-dmabuf/linux-dmabuf-v1.xml'
foreach name, xml : {
  'xdg-shell': protocols['xdg-shell'],
  'wlr-layer-shell-unstable-v1': 'protocols/wlr-layer-shell-unstable-v1.xml',
  'wlr-foreign-toplevel-management-unstable-v1': 'protocols/wlr-foreign-toplevel-management-unstable-v1.xml',
  'ext-session-lock-v1': proto_dir / 'staging/ext-session-lock/ext-session-lock-v1.xml',
  'viewporter': proto_dir / 'stable/viewporter/viewporter.xml',
  'linux-dmabuf-v1': dmabuf_xml,
  'single-pixel-buffer-v1': proto_dir / 'staging/single-pixel-buffer/single-pixel-buffer-v1.xml',
  'wlr-output-management-unstable-v1': 'protocols/wlr-output-management-unstable-v1.xml',
  'wayhorn-glass-v1': 'protocols/wayhorn-glass-v1.xml',
}
  client_gen += custom_target(name + '-client-header', input: xml,
    output: name + '-client-protocol.h',
    command: [scanner, 'client-header', '@INPUT@', '@OUTPUT@'])
  client_gen += custom_target(name + '-client-code', input: xml,
    output: name + '-client-protocol.c',
    command: [scanner, 'private-code', '@INPUT@', '@OUTPUT@'])
endforeach


gio = dependency('gio-2.0')
gio_unix = dependency('gio-unix-2.0')

executable('wayhorn-taskbar',
  ['shell/taskbar.c', 'shell/tbconf.c', 'shell/ui.c', 'shell/outsel.c', 'shell/bluetooth.c', 'shell/paintbuf.c', 'shell/tray.c', 'shell/menu.c', 'shell/jumplist.c', 'shell/tooltip.c', 'shell/wmpfly.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, gio, gio_unix, m_dep, dependency('gdk-pixbuf-2.0')],
  install: true)

executable('wayhorn-wallpaper',
  ['shell/wallpaper.c', 'shell/outsel.c', client_gen],
  dependencies: [wl_client, cairo, m_dep, dependency('gdk-pixbuf-2.0'), dependency('gstreamer-1.0'), dependency('gstreamer-app-1.0'), dependency('gstreamer-video-1.0'), dependency('gstreamer-allocators-1.0')],
  install: true)

executable('wayhorn-gadgets',
  ['shell/gadgets.c', 'shell/gplugin.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('threads')],
  install: true)

executable('wayhorn-sound',
  ['shell/sound.c', 'shell/ui.c'],
  dependencies: [cairo, pangocairo, fontconfig, librsvg, m_dep],
  install: true)

executable('wayhorn-help',
  ['shell/help.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)

executable('wayhorn-mixer',
  ['shell/mixer.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)

executable('wayhorn-gadgetfly',
  ['shell/gadgetfly.c', 'shell/overlay.c', 'shell/paintbuf.c', 'shell/outsel.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('gdk-pixbuf-2.0')],
  install: true)

# the Command Prompt: native with libvterm (shell/console.c, Wayhorn's own drawing; Neovim pulls libvterm in too);
# without it the older GTK 4 + VTE one (shell/cmd.c); without either, a script that opens the user's own terminal with
# the same arguments (tools/wayhorn-cmd-fallback.sh), so every "open a command window" keeps working
vterm = dependency('vterm', required: false)
vte = vterm.found() ? dependency('', required: false) : dependency('vte-2.91-gtk4', required: get_option('vte'))
if vterm.found()
executable('wayhorn-cmd',
  ['shell/console.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('glib-2.0'), vterm, meson.get_compiler('c').find_library('util', required: false)],
  install: true)
elif vte.found()
executable('wayhorn-cmd',
  ['shell/cmd.c'],
  dependencies: [dependency('gtk4'), vte, dependency('fontconfig')],
  install: true)
else
configure_file(input: 'tools/wayhorn-cmd-fallback.sh', output: 'wayhorn-cmd', copy: true,
  install: true, install_dir: get_option('bindir'), install_mode: 'rwxr-xr-x')
endif

executable('wayhorn-portal',
  ['shell/portal.c'],
  dependencies: [gio],
  install: true)

# Memento's Aero version (shell/memento.c): its core library is built from the Memento sources named by -Dmemento_src;
# the disk helper is the one of the installed Memento (/usr/lib*/memento/ps2gm-helper)
memento_src = get_option('memento_src')
explorer_extra = []
explorer_args = []
if memento_src != ''
  mm_core_files = []
  foreach f : ['vcd', 'tools', 'art', 'cheats', 'gamecfg', 'ziso', 'mcfs', 'ps1fix', 'folderfs', 'redump', 'udisks', 'backend', 'ops']
    mm_core_files += memento_src / 'src/core' / f + '.c'
  endforeach
  mm_deps = [gio, gio_unix, dependency('libcurl'), dependency('gdk-pixbuf-2.0'), dependency('liblz4'), dependency('zlib')]
  mm_inc = include_directories(memento_src / 'src/core')
  mm_core = static_library('memento-core', mm_core_files, include_directories: mm_inc, dependencies: mm_deps,
    c_args: ['-DGETTEXT_PACKAGE="ps2gm"', '-DAPP_VERSION="wayhorn"', '-w'])
  explorer_extra = [declare_dependency(link_with: mm_core, include_directories: mm_inc, dependencies: mm_deps)]
  explorer_args = ['-DWITH_MEMENTO', '-DGETTEXT_PACKAGE="ps2gm"']
endif

executable('wayhorn-explorer',
  ['shell/explorer.c', 'shell/bluetooth.c', 'shell/ftr.c', 'shell/arcfs.c', 'shell/logon.c', 'shell/ui.c', 'shell/thumbs.c', 'shell/glass.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, gio, gio_unix, dependency('threads'), dependency('gdk-pixbuf-2.0')] + explorer_extra,
  c_args: explorer_args,
  install: true)

executable('wayhorn-gadgetopts',
  ['shell/gadgetopts.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)

executable('wayhorn-sbprops',
  ['shell/sbprops.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)

executable('wayhorn-endsession',          # Log Off / Restart / Shut Down: asks the compositor (src/endsession.c)
  ['shell/endsession.c'],
  install: true)

executable('wayhorn-shutdown',
  ['shell/shutdown.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)

executable('wayhorn-gadgetmaker',            # Gadget Maker: make a Sidebar gadget without writing one
  ['shell/gadgetmaker.c', 'shell/gplugdraw.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('glib-2.0')],
  install: true)

executable('wayhorn-mblctr',                 # Windows Mobility Center: brightness, volume, battery, wireless, displays, presentations
  ['shell/mblctr.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)
executable('wayhorn-calendar',               # Windows Calendar: iCalendar files, subscriptions, tasks, reminders (calstore.h)
  ['shell/calendar.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, gio, dependency('cairo-pdf')],
  install: true)
executable('wayhorn-photobooth',             # Photo Booth: the camera (V4L2), effects, countdown, a strip of pictures (booth.h)
  ['shell/photobooth.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, gio, dependency('gdk-pixbuf-2.0'), dependency('libjpeg'), dependency('threads')],
  install: true)
executable('wayhorn-eventvwr',               # Event Viewer (eventvwr.msc): journald's or the syslog files' events, as Vista's MMC snap-in
  ['shell/eventvwr.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('threads')],
  install: true)
executable('wayhorn-services',               # Services (services.msc): the init system's services, as Vista's MMC snap-in
  ['shell/services.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('threads')],
  install: true)
executable('wayhorn-diskmgmt',               # Disk Management (diskmgmt.msc), with GParted's queue and tools; its root helper is itself
  ['shell/diskmgmt.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('threads')],
  install: true)
executable('wayhorn-cleanmgr',               # Disk Cleanup (cleanmgr.exe): caches, trash, temp files, thumbnails, reports
  ['shell/cleanmgr.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, gio, dependency('threads')],
  install: true)
executable('wayhorn-run',                    # Run (Win+R)
  ['shell/run.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('glib-2.0')],
  install: true)
foreach d : [['wayhorn-winver', []], ['wayhorn-sysdm', ['-DSYSDM']]]   # About Windows; System Properties: the Longhorn builds' in their themes
  executable(d[0], ['shell/sysdlg.c', 'shell/ui.c', client_gen],
    c_args: d[1] + ['-DWH_VERSION="' + meson.project_version() + '"'],
    dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
    install: true)
endforeach
executable('wayhorn-winsat',                 # the Windows Experience Index: measures the computer ("Rating this computer ...")
  ['shell/sysdlg.c', 'shell/winsat.c', 'shell/ui.c', client_gen],
  c_args: ['-DWINSAT'],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, glesv2, dependency('egl'), dependency('threads')],
  install: true)
executable('wayhorn-dialog',                 # message, question, text, file and colour boxes, and the About boxes, of every program
  ['shell/dialog.c', 'shell/ui.c', client_gen],
  c_args: ['-DWH_VERSION="' + meson.project_version() + '"'],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, gio],
  install: true)
executable('wayhorn-themes',                 # Install Themes: the wizard over tools/setup-longhorn.sh, setup-aerovg.sh, app-themes.sh
  ['shell/themesetup.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, gio],
  install: true)
executable('wayhorn-notresponding',          # "<program> is not responding": the Task Manager's End Task question
  ['shell/notresponding.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)
executable('wayhorn-sharepick',              # "Share your screen": the screen/window chooser of xdg-desktop-portal-wlr
  ['shell/sharepick.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)

executable('wayhorn-startmenu',
  ['shell/startmenu.c', 'shell/smclassic.c', 'shell/logon.c', 'shell/ui.c', 'shell/outsel.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('gdk-pixbuf-2.0')],
  install: true)

executable('wayhorn-wmp',
  ['shell/wmp.c', 'shell/wmpdisc.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('gdk-pixbuf-2.0'), dependency('gstreamer-1.0'), dependency('gstreamer-app-1.0'), dependency('gstreamer-video-1.0'), dependency('gstreamer-pbutils-1.0'), dependency('taglib_c'), dependency('mpv'), dependency('sqlite3'), dependency('threads'), gio, dependency('json-glib-1.0')],
  install: true)

executable('wayhorn-mediacenter',
  ['shell/mediacenter.c', 'shell/mcbrowse.c', 'shell/mclib.c', 'shell/mcplay.c', 'shell/mctv.c', 'shell/mcjelly.c', 'shell/mcvis.c', 'shell/mcinput.c', 'shell/mcgames.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('gdk-pixbuf-2.0'), dependency('mpv'), dependency('sqlite3'), dependency('libexif'), dependency('taglib_c'), dependency('json-glib-1.0'), dependency('sdl2'), dependency('threads')],
  install: true)

executable('wayhorn-photos',
  ['shell/photos.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('gdk-pixbuf-2.0'), dependency('sqlite3'), dependency('libexif'), dependency('threads'), gio],
  install: true)

executable('wayhorn-dvdmaker',
  ['shell/dvdmaker.c', 'shell/dvdbuild.c', 'shell/dvdstyle.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, gio, dependency('threads')],
  install: true)

executable('wayhorn-taskmgr',
  ['shell/taskmgr.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)

executable('wayhorn-snip',
  ['shell/snip.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)

executable('wayhorn-notepad',                # Notepad, native (shell/notepad.c)
  ['shell/notepad.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('glib-2.0')],
  install: true)

executable('wayhorn-taskprops',
  ['shell/taskprops.c', 'shell/tbconf.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)

executable('wayhorn-uac',
  ['shell/uac.c', 'shell/overlay.c', 'shell/paintbuf.c', 'shell/outsel.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)

polkit_agent = dependency('polkit-agent-1')
polkit_gobject = dependency('polkit-gobject-1')
executable('wayhorn-polkit-agent',
  ['shell/polkitagent.c'],
  dependencies: [dependency('glib-2.0'), dependency('gio-2.0'), polkit_agent, polkit_gobject],
  install: true)

# the Frutiger Aero wallpapers, drawn while building (shell/frutiger.h)
frutiger_gen = executable('frutiger-gen', 'tools/frutiger-gen.c', dependencies: [cairo, m_dep], build_by_default: false)
custom_target('frutiger-wallpapers', output: ['meadow.png', 'lagoon.png', 'aurora.png', 'dew.png'],
  command: [frutiger_gen, '3840', '2160', '@OUTPUT@'], build_by_default: true,
  install: true, install_dir: get_option('datadir') / 'wayhorn/assets/frutiger')


executable('wayhorn-personalize',
  ['shell/personalize.c', 'shell/savers.c', 'shell/ui.c', 'shell/wstyle.c', 'shell/outman.c', 'shell/glass.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('gdk-pixbuf-2.0'), dependency('xcursor')],
  install: true)

executable('wayhorn-screensaver',
  ['shell/screensaver.c', 'shell/savers.c', 'shell/overlay.c', 'shell/paintbuf.c', 'shell/outsel.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('gdk-pixbuf-2.0')],
  install: true)

executable('wayhorn-notifyd',
  ['shell/notifyd.c', 'shell/ui.c', 'shell/outsel.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, gio, xkb, m_dep],
  install: true)

executable('wayhorn-clock',
  ['shell/clock.c', 'shell/overlay.c', 'shell/paintbuf.c', 'shell/outsel.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)

executable('wayhorn-battery',
  ['shell/battery.c', 'shell/overlay.c', 'shell/paintbuf.c', 'shell/outsel.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, gio],
  install: true)

executable('wayhorn-volume',
  ['shell/volume.c', 'shell/overlay.c', 'shell/paintbuf.c', 'shell/outsel.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)

executable('wayhorn-network',
  ['shell/network.c', 'shell/overlay.c', 'shell/paintbuf.c', 'shell/outsel.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep],
  install: true)

gdkpixbuf = dependency('gdk-pixbuf-2.0')

executable('wayhorn-desktop',
  ['shell/desktop.c', 'shell/overlay.c', 'shell/paintbuf.c', 'shell/outsel.c', 'shell/ui.c', 'shell/thumbs.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('glib-2.0'), gio, dependency('threads'), dependency('gdk-pixbuf-2.0')],
  install: true)

executable('wayhorn-sidebar',
  ['shell/sidebar.c', 'shell/gplugdraw.c', 'shell/gplugin.c', 'shell/sbtray.c', 'shell/overlay.c', 'shell/paintbuf.c', 'shell/outsel.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, gdkpixbuf, xkb, m_dep, gio, dependency('threads')],
  install: true)

pam = dependency('pam', required: false)
if not pam.found()
  pam = meson.get_compiler('c').find_library('pam')
endif

executable('wayhorn-lock',
  ['shell/lock.c', 'shell/logon.c', 'shell/logonlh.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, pam, m_dep, dependency('gdk-pixbuf-2.0')],
  install: true)

executable('wayhorn-greeter',
  ['shell/greeter.c', 'shell/logon.c', 'shell/logonlh.c', 'shell/overlay.c', 'shell/paintbuf.c', 'shell/outsel.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, dependency('gdk-pixbuf-2.0'), dependency('threads')],
  install: true)

executable('wayhorn-mailtest',
  ['shell/mailtest.c', 'shell/mailauth.c'],
  dependencies: [dependency('libcurl'), dependency('gio-2.0'), dependency('json-glib-1.0'), dependency('libsecret-1')],
  install: false)

executable('wayhorn-mail',
  ['shell/mail.c', 'shell/mailauth.c', 'shell/mailmime.c', 'shell/mailsend.c', 'shell/mailcontacts.c', 'shell/mailcache.c', 'shell/ui.c', client_gen],
  dependencies: [wl_client, cairo, pangocairo, fontconfig, librsvg, xkb, m_dep, gio, dependency('threads'), dependency('libcurl'), dependency('json-glib-1.0'), dependency('libsecret-1'), dependency('gdk-pixbuf-2.0'), dependency('sqlite3')],
  install: true)
