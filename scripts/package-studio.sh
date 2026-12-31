#!/usr/bin/env bash
# Build the two release bundles and sign the Windows update locally.
# Run from a tested checkout. The signing key stays outside the tree.
set -euo pipefail
version=$(sed -nE 's/^project\(AllodsAddonStudio VERSION ([0-9.]+) .*/\1/p' CMakeLists.txt)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
jobs=${AOUI_BUILD_JOBS:-10}
cmake --build build-rel --target aouieditor test_docks -j "$jobs"
cmake --build build-win --target aouieditor aoui-updater test_docks -j "$jobs"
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
         iconengines/qsvgicon.dll imageformats/qsvg.dll Qt6Svg.dll \
         platforms/qoffscreen.dll imageformats/qwebp.dll tls/qschannelbackend.dll multimedia/windowsmediaplugin.dll; do
    test -s "$win/$f" || { echo "Missing Windows component: $f" >&2; exit 1; }
done
for f in aas AOUIEditor.sh bin/aas plugins/imageformats/libqwebp.so plugins/tls/libqopensslbackend.so \
         plugins/iconengines/libqsvgicon.so plugins/imageformats/libqsvg.so lib/libQt6Svg.so.6 \
         plugins/platforms/libqoffscreen.so plugins/xcbglintegrations/libqxcb-glx-integration.so; do
    test -s "$lin/$f" || { echo "Missing Linux component: $f" >&2; exit 1; }
done
[[ $("$lin/aas" --version) == "$version" && $("$lin/AOUIEditor.sh" --version) == "$version" ]]
cmp "$win/aas.exe" "$win/aouieditor.exe"
tar -C "$work" -czf "$lin.tar.gz" "${lin##*/}"
(cd "$win" && zip -qr -9 "$base-win64.zip" .)
# Exercise ADS with the Qt plugins from the archives, before signing. Keep
# the test executables and Qt Test out of the installer and the update.
(
    unset QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH WINEPATH
    check="$work/check"
    mkdir -p "$check/win64"
    tar -C "$check" -xzf "$lin.tar.gz"
    linux="$check/${lin##*/}"
    cp build-rel/test_docks "$linux/bin/"
    # QT_PLUGIN_PATH alone still allows Qt's built-in system plugin path.
    printf '[Paths]\nPlugins = ../plugins\n' > "$linux/bin/qt.conf"
    LD_LIBRARY_PATH="$linux/lib" "$linux/bin/test_docks" -platform offscreen dockIcons

    unzip -q "$base-win64.zip" -d "$check/win64"
    qtbin=$(x86_64-w64-mingw32-pkg-config --variable=bindir Qt6Test)
    cp build-win/test_docks.exe "$qtbin/Qt6Test.dll" "$check/win64/"
    export WINEPREFIX="$check/wine" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml="
    trap 'timeout 30s wineserver -w || wineserver -k' EXIT
    # Wine can select qwindows despite QT_QPA_PLATFORM and omit console output.
    status=0
    timeout 120s wine "$check/win64/test_docks.exe" -platform offscreen dockIcons \
        -o 'C:\dock-icons.txt,txt' || status=$?
    cat "$WINEPREFIX/drive_c/dock-icons.txt"
    exit "$status"
)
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
