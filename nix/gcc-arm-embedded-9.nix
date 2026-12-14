# The official Arm GNU toolchain 9-2019-q4-major (GCC 9.2.1), the version the
# firmware is built and released with (EXPECTED_GCC_VERSION in CMakeLists.txt).
# nixpkgs dropped the 9.x series, so the upstream x86_64 binary tarball (the same
# one ./mbt downloads into ./armbin) is fetched by hash and patched for the store.
{
  lib,
  stdenv,
  fetchurl,
  autoPatchelfHook,
  ncurses5,
  zlib,
}:

stdenv.mkDerivation {
  pname = "gcc-arm-embedded";
  version = "9-2019-q4-major";

  src = fetchurl {
    name = "gcc-arm-none-eabi-9-2019-q4-major-x86_64-linux.tar.bz2";
    url = "https://developer.arm.com/-/media/Files/downloads/gnu-rm/9-2019q4/RC2.1/gcc-arm-none-eabi-9-2019-q4-major-x86_64-linux.tar.bz2?revision=6e63531f-8cb1-40b9-bbfc-8a57cdfc01b4&la=en&hash=F761343D43A0587E8AC0925B723C04DBFB848339";
    sha256 = "0yhp3ps4zv433qkjb6vskiy3mvxjj1wgds9qjqklkgym77w41n5w";
  };

  nativeBuildInputs = [ autoPatchelfHook ];
  buildInputs = [
    stdenv.cc.cc.lib
    ncurses5
    zlib
  ];
  # Only arm-none-eabi-gdb-py wants it; nothing in the firmware build uses gdb.
  autoPatchelfIgnoreMissingDeps = [ "libpython2.7.so.1.0" ];

  dontConfigure = true;
  dontBuild = true;
  # The target libraries are ARM objects: don't let host strip/patchelf touch them.
  dontStrip = true;
  dontPatchELF = true;

  installPhase = ''
    runHook preInstall
    mkdir -p $out
    cp -r * $out
    runHook postInstall
  '';

  meta = {
    description = "Arm GNU toolchain for Cortex-M (bare metal), 9-2019-q4-major";
    homepage = "https://developer.arm.com/downloads/-/gnu-rm";
    license = with lib.licenses; [
      gpl3Plus
      lgpl3Plus
      bsd2
    ];
    platforms = [ "x86_64-linux" ];
    sourceProvenance = [ lib.sourceTypes.binaryNativeCode ];
  };
}
