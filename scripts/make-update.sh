#!/usr/bin/env bash
# Build a signed .aouiupd update package from a deployed Windows dist, using the
# native aas binary as the (platform-independent) signer, then self-verify
# it against the embedded public key. Usage:
#   scripts/make-update.sh <version> [bundleDir] [outFile] [privateKey]
set -euo pipefail
VERSION=${1:?usage: make-update.sh <version> [bundleDir] [outFile] [privateKey]}
BUNDLE=${2:-build-win/dist}
OUT=${3:-dist/AllodsAddonStudio-${VERSION}-windows-x64.aouiupd}
PRIV=${4:-${XDG_CONFIG_HOME:-${HOME}/.config}/aoui-signing/aoui-update-ed25519.pem}
SIGNER=${AOUI_SIGNER:-build/aas}
[ -x "$SIGNER" ] || { echo "no signer binary ($SIGNER); build the native target first"; exit 1; }
[ -d "$BUNDLE" ] || { echo "bundle dir not found: $BUNDLE (run deploy-windows.sh)"; exit 1; }
[ -f "$PRIV" ]   || { echo "private key not found: $PRIV (run --gen-update-key once)"; exit 1; }
mkdir -p "$(dirname "$OUT")"
"$SIGNER" --make-update "$VERSION" "$BUNDLE" "$OUT" "$PRIV"
"$SIGNER" --verify-update "$OUT"
echo "Signed update package: $OUT"
