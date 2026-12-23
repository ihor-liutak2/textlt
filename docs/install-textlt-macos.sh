#!/usr/bin/env bash
set -euo pipefail

REPO="${TEXTLT_REPO:-ihor-liutak2/textlt}"
ARCH="$(uname -m)"
case "$ARCH" in
  arm64|aarch64)
    ASSET="${TEXTLT_ASSET:-textlt-macos-arm64.tar.gz}"
    ;;
  x86_64)
    echo "TextLT macOS releases support Apple Silicon (arm64) only." >&2
    exit 1
    ;;
  *)
    echo "Unsupported macOS architecture: $ARCH" >&2
    exit 1
    ;;
esac

VERSION="${1:-${TEXTLT_VERSION:-}}"
if [[ -z "$VERSION" ]]; then
  VERSION="$(curl -fsSL "https://api.github.com/repos/$REPO/releases/latest" | grep '"tag_name"' | head -1 | sed -E 's/.*"tag_name":[[:space:]]*"([^"]+)".*/\1/')"
  if [[ -z "$VERSION" ]]; then
    echo "Could not detect latest version. Pass it as argument: $0 vX.Y.Z" >&2
    exit 1
  fi
  echo "Auto-detected latest version: $VERSION"
fi
if [[ "$VERSION" != v* ]]; then
  VERSION="v$VERSION"
fi
INSTALL_ROOT="${TEXTLT_INSTALL_ROOT:-$HOME/.local/share/textlt}"
APP_DIR="$INSTALL_ROOT/app"
BIN_DIR="${TEXTLT_BIN_DIR:-$HOME/.local/bin}"
ARCHIVE="${TMPDIR:-/tmp}/$ASSET"
EXTRACT_DIR="$(mktemp -d "${TMPDIR:-/tmp}/textlt-install.XXXXXX")"
URL="${TEXTLT_DOWNLOAD_URL:-https://github.com/$REPO/releases/download/$VERSION/$ASSET}"

cleanup() {
  rm -rf "$EXTRACT_DIR"
}
trap cleanup EXIT

if ! command -v curl >/dev/null 2>&1; then
  echo "curl is required on macOS." >&2
  exit 1
fi
if ! command -v tar >/dev/null 2>&1; then
  echo "tar is required on macOS." >&2
  exit 1
fi

mkdir -p "$INSTALL_ROOT" "$APP_DIR" "$BIN_DIR"

echo "Downloading TextLT $VERSION for macOS ($ARCH)..."
curl -fL "$URL" -o "$ARCHIVE"

echo "Extracting archive..."
tar -xzf "$ARCHIVE" -C "$EXTRACT_DIR"

EXE="$(find "$EXTRACT_DIR" -type f -name textlt -perm -111 | head -n 1)"
if [[ -z "$EXE" ]]; then
  EXE="$(find "$EXTRACT_DIR" -type f -name textlt | head -n 1)"
fi
if [[ -z "$EXE" ]]; then
  echo "textlt executable was not found in the extracted archive." >&2
  echo "If this release has no macOS archive yet, build TextLT from source." >&2
  exit 1
fi

EXE_DIR="$(dirname "$EXE")"
if ! ARCHIVE_VERSION="$("$EXE" --version)"; then
  echo "TextLT could not start. Install libarchive with 'brew install libarchive' and try again." >&2
  exit 1
fi
if [[ "$ARCHIVE_VERSION" != "textlt ${VERSION#v}" ]]; then
  echo "The downloaded executable does not match TextLT $VERSION." >&2
  exit 1
fi

echo "Updating the application while keeping your TextLT configuration..."

# Older releases could leave bundled resources and managed local-AI files beside
# app/. Piper voices remain in $INSTALL_ROOT/piper; obsolete AI files are removed.
rm -rf \
  "$INSTALL_ROOT/themes" \
  "$INSTALL_ROOT/text_processors" \
  "$INSTALL_ROOT/resources" \
  "$INSTALL_ROOT/registries" \
  "$INSTALL_ROOT/ai"

rm -rf "$APP_DIR"
mkdir -p "$APP_DIR"
cp -a "$EXE_DIR"/. "$APP_DIR"/
chmod +x "$APP_DIR/textlt"

cat > "$BIN_DIR/textlt" <<TEXTLT_WRAPPER
#!/usr/bin/env bash
exec "$APP_DIR/textlt" "\$@"
TEXTLT_WRAPPER
chmod +x "$BIN_DIR/textlt"

ZSHRC="$HOME/.zshrc"
touch "$ZSHRC"
PATH_LINE="export PATH=\"$BIN_DIR:\$PATH\""
grep -qxF "$PATH_LINE" "$ZSHRC" || echo "$PATH_LINE" >> "$ZSHRC"

export PATH="$BIN_DIR:$PATH"

if ! TEXTLT_CHECK_RUNTIME_ONLY=1 "$APP_DIR/textlt"; then
  echo "TextLT was copied, but its runtime dependency check failed." >&2
  exit 1
fi

echo ""
echo "TextLT $VERSION installed to: $APP_DIR"
echo "Run now: $BIN_DIR/textlt"
echo "In a new shell: textlt"
