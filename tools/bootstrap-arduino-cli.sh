#!/bin/sh
# Download a pinned arduino-cli release into .tools/ (project-local, nothing
# is installed system-wide) and verify its SHA-256 checksum.
#
# Usage: tools/bootstrap-arduino-cli.sh <version> <dest-dir>
set -eu

VERSION="$1"
DEST="$2"

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)  ASSET="arduino-cli_${VERSION}_macOS_ARM64.tar.gz" ;;
  Darwin-x86_64) ASSET="arduino-cli_${VERSION}_macOS_64bit.tar.gz" ;;
  Linux-x86_64)  ASSET="arduino-cli_${VERSION}_Linux_64bit.tar.gz" ;;
  Linux-aarch64) ASSET="arduino-cli_${VERSION}_Linux_ARM64.tar.gz" ;;
  *) echo "Unsupported platform: $(uname -s)-$(uname -m)" >&2; exit 1 ;;
esac

BASE="https://github.com/arduino/arduino-cli/releases/download/v${VERSION}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

echo "Downloading $ASSET"
curl -fsSL -o "$TMP/$ASSET" "$BASE/$ASSET"
curl -fsSL -o "$TMP/checksums.txt" "$BASE/${VERSION}-checksums.txt"

EXPECTED="$(grep " $ASSET\$" "$TMP/checksums.txt" | cut -d' ' -f1)"
if command -v sha256sum >/dev/null 2>&1; then
  ACTUAL="$(sha256sum "$TMP/$ASSET" | cut -d' ' -f1)"
else
  ACTUAL="$(shasum -a 256 "$TMP/$ASSET" | cut -d' ' -f1)"
fi
if [ -z "$EXPECTED" ] || [ "$EXPECTED" != "$ACTUAL" ]; then
  echo "Checksum mismatch for $ASSET (expected '$EXPECTED', got '$ACTUAL')" >&2
  exit 1
fi

mkdir -p "$DEST"
tar -xzf "$TMP/$ASSET" -C "$TMP"
mv "$TMP/arduino-cli" "$DEST/arduino-cli"
chmod +x "$DEST/arduino-cli"
echo "Installed $DEST/arduino-cli ($VERSION)"
