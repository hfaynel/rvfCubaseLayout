#!/bin/bash
# Paquet macOS à télécharger : dist/rvfCubaseLayout_mac_<version>.zip (dylib universelle, licences, mode d'emploi).
# À lancer sur le Mac après la compilation : tools/package_mac.sh
set -e
root="$(cd "$(dirname "$0")/.." && pwd)"
dylib="$root/build-mac/reaper_rvfCubaseLayout.dylib"
[ -f "$dylib" ] || { echo "dylib not found: $dylib (build it first)"; exit 2; }
[ "$(lipo -archs "$dylib" | wc -w)" -eq 2 ] || { echo "not a universal dylib"; exit 2; }
codesign --verify "$dylib"
version="$(sed -n 's/^project(rvfCubaseLayout VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")"
[ -n "$version" ] || { echo "version not found in CMakeLists.txt"; exit 2; }
name="rvfCubaseLayout_mac_$version"
tmp="$(mktemp -d)"
mkdir -p "$tmp/$name" "$root/dist"
cp "$dylib" "$root/LICENSE" "$root/THIRD_PARTY_NOTICES.txt" "$tmp/$name/"
cp "$root/installer/INSTALL_mac.txt" "$tmp/$name/INSTALL.txt"
xattr -cr "$tmp/$name"
rm -f "$root/dist/$name.zip"
(cd "$tmp" && COPYFILE_DISABLE=1 zip -q -r -X "$root/dist/$name.zip" "$name")
rm -rf "$tmp"
echo "$root/dist/$name.zip"
