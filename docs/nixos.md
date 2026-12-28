# Wayhorn on NixOS

NixOS 26.11 or newer (it has wlroots 0.20 and scenefx 0.5). The scripts in `tools/` that install into `/usr/local` are not for NixOS:
Wayhorn comes as a package and a module instead.

## With flakes

```nix
# flake.nix
inputs.wayhorn.url = "github:MeraMadness/Wayhorn";
# and in your nixosSystem:
modules = [ ./configuration.nix wayhorn.nixosModules.default ];
```

## Without flakes

```
sudo git clone https://github.com/MeraMadness/Wayhorn /etc/nixos/wayhorn
```
```nix
# configuration.nix
imports = [ ./hardware-configuration.nix ./wayhorn/nix/module.nix ];
```

## Turn it on

```nix
programs.wayhorn.enable = true;
programs.wayhorn.greeter = true;      # optional: Vista's logon screen, through greetd. Without it choose "Wayhorn Desktop" in yours
```
```
sudo nixos-rebuild switch
```

## The artwork, once

Wayhorn may not distribute Microsoft's pictures: they come out of your own Vista disc, into `/var/lib/wayhorn` (this needs about 12 GB
in `/var/tmp` for a few minutes).

```
sudo wayhorn-assets /path/to/vista.iso
```

Then log off, or restart if you turned the logon screen on.

## Good to know

- The module turns on what the desktop uses: PipeWire, NetworkManager, Bluetooth, UDisks, UPower, polkit, the portals. Each can be set to
  something else in your configuration.
- It also turns on `security.polkit.enablePkexecWrapper`, which NixOS 26.11 leaves off by default: Services, Disk Management and the other
  windows that ask for the administrator's password need it. Set it to `false` if you would rather do without them.
- The logon screen's *Desktop* list shows the other desktops of your configuration; those for X11 need
  `services.xserver.displayManager.startx.enable = true;`.
- Programs that change the system's own files (the time zone, services, users) cannot do that on NixOS, where those
  settings are in your configuration.
