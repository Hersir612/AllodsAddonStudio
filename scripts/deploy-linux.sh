#!/usr/bin/env bash
# Assemble a self-contained Linux dist: the binary, its non-system shared-lib
# deps (Qt6, ICU, fonts, xcb…) resolved recursively via ldd, the Qt platform
# plugins, and a launcher that points LD_LIBRARY_PATH / QT_QPA_PLATFORM_PLUGIN_PATH
# at the bundle. glibc and the GPU/X core libs are left to the host. Usage:
#   scripts/deploy-linux.sh <exe> <out-dir>
set -euo pipefail
EXE=${1:?usage: deploy-linux.sh <exe> <out-dir>}
OUT=${2:?usage: deploy-linux.sh <exe> <out-dir>}
# Test the actual release executable before replacing an existing bundle.
# Python's assert statements are part of the gate, even under PYTHONOPTIMIZE.
QT_QPA_PLATFORM=offscreen python3 -I "$(dirname "$0")/../tests/check_addon_workflow.py" "$EXE"
rm -rf "$OUT"; mkdir -p "$OUT/bin" "$OUT/lib" "$OUT/plugins/platforms" "$OUT/plugins/imageformats" "$OUT/translations"
cp "$EXE" "$OUT/bin/aas"
# Host-provided (do not bundle): glibc/loader, GPU/GL stack, core X, libdrm.
# Match SONAME stems, not prefixes: libc is host-provided, libcrypto and
# libcurl are not; likewise libm must not swallow Qt's libmd4c dependency.
DENY='^(ld-linux[^.]*|libc|libm|libmvec|libdl|libpthread|librt|libresolv|libgcc_s|libGL|libEGL|libGLX|libGLdispatch|libOpenGL|libglapi|libgbm|libdrm(_[^.]*)?|libxcb-dri[0-9]*|libX11-xcb)\.so(\.|$)'
bundle() { # copy every non-denied .so dep of $1 into lib/, recurse
  ldd "$1" 2>/dev/null | awk '/=> \//{print $3}' | while read -r so; do
    base=$(basename "$so")
    echo "$base" | grep -qE "$DENY" && continue
    [ -f "$OUT/lib/$base" ] && continue
    cp -L "$so" "$OUT/lib/$base"; bundle "$so"
  done
}
bundle "$OUT/bin/aas"
# Qt platform + image plugins, and their deps.
PLUG=/usr/lib/qt6/plugins
# CLI checks use offscreen even when the host has no X server.
for p in libqxcb.so libqoffscreen.so; do
  cp "$PLUG/platforms/$p" "$OUT/plugins/platforms/"; bundle "$OUT/plugins/platforms/$p"
done
# QXcbIntegration loads the GLX/EGL backends as plugins, not ELF imports.
# Without them the window opens but QRhi cannot draw the canvas.
mkdir -p "$OUT/plugins/xcbglintegrations"
for p in "$PLUG"/xcbglintegrations/*.so; do
  cp "$p" "$OUT/plugins/xcbglintegrations/"; bundle "$p"
done
for p in "$PLUG"/imageformats/libqico.so "$PLUG"/imageformats/libqjpeg.so; do
  [ -f "$p" ] && { cp "$p" "$OUT/plugins/imageformats/"; bundle "$p"; }
done
# ADS loads its tab and title bar icons from SVG resources at runtime.
mkdir -p "$OUT/plugins/iconengines"
for p in iconengines/libqsvgicon.so imageformats/libqsvg.so; do
  cp "$PLUG/$p" "$OUT/plugins/$p"; bundle "$OUT/plugins/$p"
done
# Qt Image Formats may be built separately from qtbase.
webp=${AOUI_QWEBP:-$PLUG/imageformats/libqwebp.so}
if [ -f "$webp" ]; then
  cp "$webp" "$OUT/plugins/imageformats/libqwebp.so"; bundle "$webp"
elif [ -n "${AOUI_QWEBP:-}" ]; then
  echo "Missing WebP plugin: $webp" >&2; exit 1
else
  echo "warning: WebP manifest images will be unavailable" >&2
fi
# The update checker needs Qt's TLS backend to reach both release services over HTTPS.
if [ -d "$PLUG/tls" ]; then
  mkdir -p "$OUT/plugins/tls"
  for p in "$PLUG/tls/"*.so; do
    [ -f "$p" ] && { cp "$p" "$OUT/plugins/tls/"; bundle "$p"; }
  done
fi
# Multimedia backend for the in-app sound player (QAudioSink loads its
# platform integration from plugins/multimedia at runtime).
if [ -d "$PLUG/multimedia" ]; then
  mkdir -p "$OUT/plugins/multimedia"
  for p in "$PLUG"/multimedia/*.so; do
    [ -f "$p" ] && { cp "$p" "$OUT/plugins/multimedia/"; bundle "$p"; }
  done
fi
cp /usr/share/qt6/translations/qtbase_ru.qm "$OUT/translations/" 2>/dev/null || true
cat > "$OUT/aas" <<'LAUNCH'
#!/usr/bin/env bash
here="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
export LD_LIBRARY_PATH="$here/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_QPA_PLATFORM_PLUGIN_PATH="$here/plugins/platforms"
export QT_PLUGIN_PATH="$here/plugins"
exec "$here/bin/aas" "$@"
LAUNCH
chmod +x "$OUT/aas"
echo "linux dist: $(find "$OUT" -type f | wc -l) files, $(du -sh "$OUT" | cut -f1)"
cp "$OUT/aas" "$OUT/AOUIEditor.sh"
cp "$OUT/aas" "$OUT/aouieditor"
cp "$OUT/bin/aas" "$OUT/bin/aouieditor"
