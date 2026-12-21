#!/usr/bin/env bash
# Build the two release bundles and sign the Windows update locally.
# Run from a tested checkout. The signing key stays outside the tree.
set -euo pipefail
version=$(sed -nE 's/^project\(AllodsAddonStudio VERSION ([0-9.]+) .*/\1/p' CMakeLists.txt)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
jobs=${AOUI_BUILD_JOBS:-10}
cmake --build build-rel --target aouieditor -j "$jobs"
cmake --build build-win --target aouieditor aoui-updater -j "$jobs"
[[ $(build-rel/aas --version) == "$version" ]]
mkdir -p dist
out="$PWD/dist/AllodsAddonStudio-$version"
work=$(mktemp -d "$PWD/dist/.stage.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
base="$work/AllodsAddonStudio-$version"
lin="$base-linux-x64"
win="$work/win64"
AOUI_QWEBP="${AOUI_QWEBP_LINUX:-}" bash scripts/deploy-linux.sh build-rel/aas "$lin"
AOUI_QWEBP="${AOUI_QWEBP_WINDOWS:-}" bash scripts/deploy-windows.sh build-win/aas.exe "$win"
for platform in "$win" "$lin"; do
    mkdir "$platform/licenses"
    cp packaging/libwebp-LICENSE.txt "$platform/"
    cp LICENSE docs/THIRD_PARTY.md third_party/qtcreator/LICENSE.GPL3-EXCEPT \
       third_party/syntax-highlighting/data/syntax/licenses/LICENSE.GPLv3 "$platform/licenses/"
    for lib in luajit/COPYRIGHT audio/{libogg,libvorbis,shine}/COPYING async-lua/LICENSE \
               inspect/LICENSE fsb5_headers/LICENSE syntax-highlighting/COPYING Qt-Advanced-Docking-System/LICENSE; do
        cp "third_party/$lib" "$platform/licenses/${lib//\//-}.txt"
    done
    cp resources/*COPYRIGHT.txt resources/system/*COPYRIGHT.txt "$platform/licenses/"
done
for f in aas.exe aouieditor.exe aoui-updater.exe translations/qtbase_ru.qm platforms/qwindows.dll \
         platforms/qoffscreen.dll imageformats/qwebp.dll tls/qschannelbackend.dll multimedia/windowsmediaplugin.dll; do
    test -s "$win/$f"
done
for f in aas AOUIEditor.sh bin/aas plugins/imageformats/libqwebp.so plugins/tls/libqopensslbackend.so \
         plugins/platforms/libqoffscreen.so plugins/xcbglintegrations/libqxcb-glx-integration.so; do
    test -s "$lin/$f"
done
[[ $("$lin/aas" --version) == "$version" && $("$lin/AOUIEditor.sh" --version) == "$version" ]]
cmp "$win/aas.exe" "$win/aouieditor.exe"
tar -C "$work" -czf "$lin.tar.gz" "${lin##*/}"
(cd "$win" && zip -qr -9 "$base-win64.zip" .)
gzip -9nc "$work/aas.map" > "$base-symbols.map.gz"
bash scripts/make-installer.sh "$version" "$win" "$base-setup.exe"
AOUI_SIGNER=build-rel/aas bash scripts/make-update.sh "$version" "$win" "$base-windows-x64.aouiupd"
for suffix in linux-x64.tar.gz win64.zip symbols.map.gz setup.exe windows-x64.aouiupd; do
    if [[ -e "$out-$suffix" ]]; then
        echo "Output already exists: $out-$suffix" >&2
        exit 1
    fi
done
mv "$base"-{linux-x64.tar.gz,win64.zip,symbols.map.gz,setup.exe,windows-x64.aouiupd} dist/
(cd dist && sha256sum "AllodsAddonStudio-$version"-*)
