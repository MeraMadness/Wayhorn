# Other distributions

Run `tools/wayhorn-doctor.sh`: it detects Gentoo, Arch (and derivatives), Fedora, Void, Debian/Ubuntu and openSUSE, reports what is
missing (build libraries, the programs Wayhorn starts, seat management, audio, groups) and prints the install command. `--install` runs it.

**wlroots 0.20 and scenefx 0.5** are recent and many distributions do not have them yet: `tools/build-deps-from-source.sh` builds both
into `~/.local/wayhorn-deps` and tells you the two `export` lines to use (this script is untested so far: tell me what it says).

**Seat and session.** The compositor needs a seat manager: logind (systemd) or elogind, or `seatd` (Void with runit, Alpine). With seatd,
join the `seat` group (or `_seatd` on Void) and start the service. Run it from a TTY with `tools/wayhorn-session.sh`, which also makes
`XDG_RUNTIME_DIR` when nothing else did and starts a D-Bus session.

**Lock screen:** it checks the password through PAM, trying `/etc/pam.d/wayhorn`, then `login`, `system-auth`, `passwd`, `su`.

**Power:** Shut Down, Restart and Sleep use `loginctl` and fall back to `poweroff`/`reboot`/`systemctl`; on a system without logind or
elogind a normal user usually may not do that: allow it with doas/sudo rules for those commands.

Tested so far: Gentoo (two machines). Void and Fedora: the compositor starts; the rest is being found out. Arch: not yet.
