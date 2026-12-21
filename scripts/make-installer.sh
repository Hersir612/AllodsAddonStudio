#!/usr/bin/env bash
# Build the Windows NSIS installer from a deployed dist dir. Usage:
#   scripts/make-installer.sh <version> [bundleDir] [outFile]
set -euo pipefail
VERSION=${1:?usage: make-installer.sh <version> [bundleDir] [outFile]}
BUNDLE=${2:-build-win/dist}
OUT=${3:-dist/AllodsAddonStudio-${VERSION}-setup.exe}
command -v makensis >/dev/null || { echo "makensis not found (pacman -S nsis)"; exit 1; }
[ -f "$BUNDLE/aas.exe" ] || { echo "no aas.exe in $BUNDLE (run deploy-windows.sh)"; exit 1; }
mkdir -p "$(dirname "$OUT")"
DEFS=(-DVERSION="$VERSION" -DBUNDLE="$(realpath "$BUNDLE")" -DOUTFILE="$(realpath -m "$OUT")")
[ -f resources/windows/aouieditor.ico ] && DEFS+=(-DICON="$(realpath resources/windows/aouieditor.ico)")
makensis -V2 "${DEFS[@]}" installer/aouieditor.nsi
echo "Installer: $OUT"; ls -lh "$OUT"
