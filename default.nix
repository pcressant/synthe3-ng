# SPDX-License-Identifier: GPL-2.0-or-later
{ pkgs ? import <nixpkgs> { } }:
pkgs.stdenv.mkDerivation {
  pname = "synthe3-ng";
  version = pkgs.lib.fileContents ./VERSION;
  src = pkgs.lib.cleanSourceWith {
    src = ./.;
    filter = path: type: !(builtins.elem (baseNameOf path) [ ".git" "build" "__pycache__" "result" ]);
  };
  nativeBuildInputs = [ pkgs.pkg-config ];
  buildInputs = [ pkgs.speechd pkgs.libxml2 pkgs.glib ];
  nativeCheckInputs = [ pkgs.python3 pkgs.strace pkgs.dbus pkgs.glib.bin ];
  doCheck = true;
  checkPhase = "make test";
  makeFlags = [ "PREFIX=$(out)" ];
  buildFlags = [ "all" "spiel" ];
  installTargets = [ "install" "install-spiel" ];
  meta = {
    description = "Moteur vocal français Michel en C pour Speech Dispatcher";
    license = [ pkgs.lib.licenses.gpl2Plus pkgs.lib.licenses.lgpl21Plus ];
    platforms = pkgs.lib.platforms.linux;
  };
}
