# Other distributions

The guided installation, `./setup.sh`, does all of this page for you. **NixOS** has a page of its own: [nixos.md](nixos.md).

By hand: run `tools/wayhorn-doctor.sh`: it detects Gentoo, Arch (and derivatives), Fedora, Void, Debian/Ubuntu, openSUSE and Alpine, reports what is
missing (build libraries, the programs Wayhorn starts, seat management, audio, groups) and prints the install command. `--install` runs it. It also checks that what is there works together (sound, graphics card, login screen, session) and says how to put each problem right; `--repair` restarts the sound.

**wlroots 0.20 and scenefx 0.5** are recent and many distributions do not have them yet: `tools/build-deps-from-source.sh` builds both
into `~/.local/wayhorn-deps`, together with whatever they need that is too old in your distribution (wayland, libdrm, xkbcommon, pixman...).
Nothing goes into the system: `tools/install.sh` finds them there and copies them next to Wayhorn. The doctor's `--install` offers to run it.

**musl** (Alpine, Void musl, Gentoo musl) is supported: the build is the same, and on musl the programs ask for glibc's
8 MiB thread stack (musl gives 128 KiB) and do without glibc-only calls (crash backtraces, `malloc_trim`). Alpine 3.25
has wlroots 0.20 and scenefx 0.5 as packages (`apk add wlroots0.20-dev scenefx-dev`, plus what the doctor lists); Void
musl and Gentoo musl use the same package names as their glibc versions.

## Alpine, step by step

Tried on a fresh Alpine 3.25 (`setup-alpine`, a user in `wheel` with doas or sudo, the *community* repository on). Alpine starts
with very little: the compositor needs udev and a seat, which are not there at first.

```
# as root
apk add git
setup-devd udev && rc-update -u        # keyboard, mouse and screen; the second command makes OpenRC notice it

# as yourself
git clone https://github.com/MeraMadness/Wayhorn && cd Wayhorn
tools/wayhorn-doctor.sh --install      # compiler, libraries, programs, elogind, PipeWire

# as root
for s in dbus elogind polkit; do rc-update add $s default; done
reboot

# as yourself again, after the reboot
tools/setup-assets.sh /path/to/vista.iso
meson setup build && ninja -C build
tools/install.sh
wayhorn-session
```

`util-linux-login` (the doctor installs it) matters: with BusyBox's own `login` a log on at the console opens no elogind session, and
the compositor says "No backend was able to open a seat". `seatd` works too, but then User Account Control, Shut Down and Sleep have
no session to ask. On real hardware add your card's firmware, e.g. `linux-firmware-amdgpu` or `linux-firmware-i915`.

## Notes

**Services.** On runit and OpenRC installing a package does not start its service: `tools/wayhorn-services.sh` says which of D-Bus, polkit and elogind are off, and
`tools/wayhorn-services.sh --enable` turns them on (the doctor's `--install` offers it). Restart afterwards.

**Seat and session.** The compositor needs a seat manager: logind (systemd) or elogind, or `seatd` (Void with runit, Alpine). With seatd,
join the `seat` group (or `_seatd` on Void) and start the service. Run it from a TTY with `tools/wayhorn-session.sh`, which also makes
`XDG_RUNTIME_DIR` when nothing else did and starts a D-Bus session.

**Lock screen:** it checks the password through PAM, trying `/etc/pam.d/wayhorn`, then `login`, `system-auth`, `passwd`, `su`.

**Power:** Shut Down, Restart and Sleep use `loginctl` and fall back to `poweroff`/`reboot`/`systemctl`; on a system without logind or
elogind a normal user usually may not do that: allow it with doas/sudo rules for those commands.

## Virtual machines and small computers

**VirtualBox and VMware:** the pointer is drawn by Wayhorn, because the virtual card's own often stays invisible. Turn on *3D acceleration* in
the machine's display settings (graphics controller VMSVGA): without it everything is drawn by the processor, which works but is slower.

**Raspberry Pi and other ARM boards, virtual machines, most cards without OpenGL ES 3:** Wayhorn starts with the light look, glass without blur and no window animations.
`~/.config/wayhorn/compositor` decides otherwise, at the next log on: `performance=auto` (the default), `full`, `lite` (a cheaper blur) or
`basic` (always light). A still picture instead of a live wallpaper helps too. The graphics of the first Core i3 and i5 (2010) keep the full Aero look: measured on an i3-330M at 1366x768.

## What was tried

- Gentoo, on two machines, in daily use.
- Alpine 3.25 (musl): a full session in a virtual machine, from the logon screen (greetd) on, also in VirtualBox with and without 3D.
  X11 desktops chosen on the logon screen need `needs_root_rights = yes` in `/etc/X11/Xwrapper.config`: Alpine's X server is built without elogind.
- Debian 13, Ubuntu 26.04, Fedora 45, Arch, Void, openSUSE Tumbleweed: the doctor's `--install` and the whole build, in containers. Debian
  and Ubuntu build wlroots and scenefx from source, openSUSE scenefx. The desktop itself was not started there.
- Raspberry Pi 4: starts, but was slow; the light look above is meant for it and still has to be measured on one.
