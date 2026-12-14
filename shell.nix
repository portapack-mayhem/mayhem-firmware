# Build environment for NixOS and other nix users.
#
#   nix-shell                     # then build as usual, e.g. ./mbt build --device hackrf-one
#   nix-shell --run './mbt build --device hackrf-pro'
#
# On NixOS ./mbt enters this shell by itself. The toolchain comes from the nix
# store (nix/gcc-arm-embedded-9.nix) instead of ./armbin, whose generic-Linux
# binaries can't run on NixOS.
{
  pkgs ? import <nixpkgs> { },
}:

let
  gcc-arm-embedded-9 = pkgs.callPackage ./nix/gcc-arm-embedded-9.nix { };
in
pkgs.mkShellNoCC {
  packages = with pkgs; [
    gcc-arm-embedded-9
    cmake
    ninja
    gnumake
    ccache
    (python3.withPackages (ps: [ ps.pyyaml ])) # pyyaml: libopencm3 header generation
    binutils # readelf, used by firmware/tools/make_spi_image.py
    lz4
    dfu-util # dfu-suffix, used by the hackrf_usb build
    git
    bzip2
    curl
    wget
    hackrf
  ];

  # Tells ./mbt the dependencies and toolchain are provided by this shell.
  MAYHEM_NIX_SHELL = "1";
  # Some submodules still declare cmake_minimum_required() < 3.5, which CMake 4 rejects.
  CMAKE_POLICY_VERSION_MINIMUM = "3.5";
}
