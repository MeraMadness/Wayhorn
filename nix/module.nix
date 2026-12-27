# programs.wayhorn.enable = true;  and, for Vista's logon screen,  programs.wayhorn.greeter = true;
{ config, lib, pkgs, ... }:
let cfg = config.programs.wayhorn; in
{
  options.programs.wayhorn = {
    enable = lib.mkEnableOption "Wayhorn, Windows Vista's desktop for Wayland";
    package = lib.mkOption { type = lib.types.package; default = pkgs.callPackage ./package.nix { }; defaultText = "nix/package.nix"; description = "The Wayhorn package."; };
    greeter = lib.mkOption { type = lib.types.bool; default = false; description = "Log on with Vista's logon screen (greetd) instead of another login manager."; };
  };
  config = lib.mkIf cfg.enable {
    environment.systemPackages = [ cfg.package ];
    environment.pathsToLink = [ "/share/icons" "/share/pixmaps" "/share/sounds" "/share/mime" "/share/wayhorn" ];
    services.displayManager.sessionPackages = [ cfg.package ];
    hardware.graphics.enable = lib.mkDefault true;
    security.polkit.enable = true;
    security.pam.services.wayhorn = { };                     # the lock screen
    services.dbus.enable = true;
    services.upower.enable = lib.mkDefault true;
    services.udisks2.enable = lib.mkDefault true;
    services.gvfs.enable = lib.mkDefault true;
    services.gnome.gnome-keyring.enable = lib.mkDefault true;
    services.pipewire = { enable = lib.mkDefault true; pulse.enable = lib.mkDefault true; alsa.enable = lib.mkDefault true; };
    networking.networkmanager.enable = lib.mkDefault true;
    hardware.bluetooth.enable = lib.mkDefault true;
    xdg.portal = { enable = lib.mkDefault true; extraPortals = [ pkgs.xdg-desktop-portal-wlr pkgs.xdg-desktop-portal-gtk ]; config.Wayhorn.default = lib.mkDefault [ "wlr" "gtk" ]; };
    systemd.tmpfiles.rules = [ "d /var/lib/wayhorn 0755 root root -" "d /var/lib/wayhorn/faces 1777 root root -" ];   # the account pictures, for the logon screen
    services.greetd = lib.mkIf cfg.greeter {
      enable = true;
      settings.default_session = { command = "${cfg.package}/bin/wayhorn-greeter-session"; user = "greeter"; };
    };
  };
}
