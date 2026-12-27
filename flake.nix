{
  description = "Wayhorn: Windows Vista's desktop, rebuilt for Wayland";
  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.11";       # wlroots 0.20 and scenefx 0.5
  outputs = { self, nixpkgs }:
    let each = f: nixpkgs.lib.genAttrs [ "x86_64-linux" "aarch64-linux" ] (s: f nixpkgs.legacyPackages.${s}); in {
      packages = each (pkgs: rec { wayhorn = pkgs.callPackage ./nix/package.nix { }; default = wayhorn; });
      nixosModules.default = import ./nix/module.nix;
    };
}
