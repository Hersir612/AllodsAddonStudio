#!/usr/bin/env bash
# Assemble a self-contained Windows dist for aas.exe: recursively resolve
# its mingw/Qt DLL imports via objdump, add the Qt platform and image plugins, the
# modern style, the Russian Qt translations, and a qt.conf. Usage:
#   scripts/deploy-windows.sh <exe> <out-dir>
set -euo pipefail
EXE=${1:?usage: deploy-windows.sh <exe> <out-dir>}
OUT=${2:?usage: deploy-windows.sh <exe> <out-dir>}
MINGW=/usr/x86_64-w64-mingw32
OBJDUMP=x86_64-w64-mingw32-objdump
rm -rf "$OUT"; mkdir -p "$OUT/platforms" "$OUT/styles" "$OUT/translations"
cp "$EXE" "$OUT/aas.exe"
# Ship the standalone apply-helper next to the app (the in-app updater runs it).
UPDATER="$(dirname "$EXE")/aoui-updater.exe"
[ -f "$UPDATER" ] && cp "$UPDATER" "$OUT/" || { echo "missing aoui-updater.exe" >&2; exit 1; }
SYS='kernel32|user32|gdi32|shell32|ole32|oleaut32|advapi32|ws2_32|comdlg32|winmm|imm32|setupapi|version|dwmapi|uxtheme|d3d11|d3d12|dxgi|d3dcompiler|dwrite|opengl32|gdiplus|crypt32|bcrypt|secur32|netapi32|userenv|wtsapi32|comctl32|msvcrt|rpcrt4|shlwapi|mpr|iphlpapi|dnsapi|winhttp|propsys|shcore|d3d9|d2d1|windowscodecs|normaliz|api-ms|ext-ms'
gather() {
  "$OBJDUMP" -p "$1" 2>/dev/null | awk '/DLL Name:/{print $3}' | while read -r dll; do
    low=$(echo "$dll" | tr 'A-Z' 'a-z')
    # Anchor at the name start so "bcrypt" doesn't match "li<bcrypt>o-3-x64.dll".
    echo "$low" | grep -qE "^($SYS)" && continue
    [ -f "$OUT/$dll" ] && continue
    src=""
    for d in "$MINGW/bin" "$MINGW/lib/qt6/bin"; do [ -f "$d/$dll" ] && { src="$d/$dll"; break; }; done
    [ -z "$src" ] && src=$(find "$MINGW" -maxdepth 4 -iname "$dll" 2>/dev/null | head -1)
    [ -n "$src" ] && [ -f "$src" ] && { cp -n "$src" "$OUT/$dll"; gather "$src"; }
  done
}
gather "$OUT/aas.exe"
PLUG=$MINGW/share/qt6/plugins; [ -d "$PLUG" ] || PLUG=$MINGW/lib/qt6/plugins
# ADS loads its tab and title bar icons from SVG resources at runtime.
mkdir -p "$OUT/imageformats" "$OUT/iconengines"
for p in platforms/qwindows.dll platforms/qoffscreen.dll imageformats/qico.dll imageformats/qjpeg.dll \
         iconengines/qsvgicon.dll imageformats/qsvg.dll; do
  cp "$PLUG/$p" "$OUT/$p"; gather "$OUT/$p"
done
[ -f "$PLUG/styles/qmodernwindowsstyle.dll" ] && { cp "$PLUG/styles/qmodernwindowsstyle.dll" "$OUT/styles/"; gather "$OUT/styles/qmodernwindowsstyle.dll"; }
# Qt Image Formats may be built separately from qtbase.
webp=${AOUI_QWEBP:-$PLUG/imageformats/qwebp.dll}
if [ -f "$webp" ]; then
  cp "$webp" "$OUT/imageformats/qwebp.dll"; gather "$webp"
elif [ -n "${AOUI_QWEBP:-}" ]; then
  echo "Missing WebP plugin: $webp" >&2; exit 1
else
  echo "warning: WebP manifest images will be unavailable" >&2
fi
# TLS backends for the HTTPS update check (SChannel needs no extra DLLs; the
# OpenSSL backend rides the libcrypto/libssl the app already bundles).
if [ -d "$PLUG/tls" ]; then
  mkdir -p "$OUT/tls"
  for b in qschannelbackend.dll qopensslbackend.dll qcertonlybackend.dll; do
    [ -f "$PLUG/tls/$b" ] && { cp "$PLUG/tls/$b" "$OUT/tls/"; gather "$OUT/tls/$b"; }
  done
fi
# Multimedia backends for the in-app sound player (QAudioSink loads its
# platform integration from plugins/multimedia at runtime).
if [ -d "$PLUG/multimedia" ]; then
  mkdir -p "$OUT/multimedia"
  for b in "$PLUG/multimedia/"*.dll; do
    [ -f "$b" ] && { cp "$b" "$OUT/multimedia/"; gather "$OUT/multimedia/$(basename "$b")"; }
  done
fi
QT_TR=$MINGW/share/qt6/translations; [ -d "$QT_TR" ] || QT_TR=/usr/share/qt6/translations
cp "$QT_TR/qtbase_ru.qm" "$OUT/translations/" 2>/dev/null || true
printf '[Paths]\nPlugins = .\nTranslations = translations\n' > "$OUT/qt.conf"
# Keep the symbol map for crash-report symbolication (module+offset stacks from
# %LOCALAPPDATA%/AllodsAddonStudio/crash-*.txt resolve against it), then strip the
# shipped exe — the big-obj symtab would otherwise quadruple its size.
x86_64-w64-mingw32-nm --defined-only "$OUT/aas.exe" | sort > "$(dirname "$OUT")/aas.map"
x86_64-w64-mingw32-strip -s "$OUT/aas.exe"
[ -f "$OUT/aoui-updater.exe" ] && x86_64-w64-mingw32-strip -s "$OUT/aoui-updater.exe" || true
# v0.48 restarts this exact filename after applying the update.
cp "$OUT/aas.exe" "$OUT/aouieditor.exe"
echo "dist: $(find "$OUT" -type f | wc -l) files in $OUT"
