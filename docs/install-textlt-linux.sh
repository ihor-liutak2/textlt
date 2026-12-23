#!/usr/bin/env bash
set -euo pipefail

if ! getconf GNU_LIBC_VERSION 2>/dev/null | awk '
  $1 == "glibc" { split($2, v, "."); ok = v[1] > 2 || (v[1] == 2 && v[2] >= 39) }
  END { exit !ok }'; then
  echo "TextLT requires Ubuntu 24.04 LTS or a compatible Linux system with glibc 2.39 or newer." >&2
  exit 1
fi

VERSION="${1:-${TEXTLT_VERSION:-}}"
if [[ -z "$VERSION" ]]; then
  if command -v curl >/dev/null 2>&1; then
    VERSION="$(curl -fsSL https://api.github.com/repos/ihor-liutak2/textlt/releases/latest | grep '"tag_name"' | head -1 | sed -E 's/.*"tag_name":\s*"([^"]+)".*/\1/')"
  elif command -v wget >/dev/null 2>&1; then
    VERSION="$(wget -qO- https://api.github.com/repos/ihor-liutak2/textlt/releases/latest | grep '"tag_name"' | head -1 | sed -E 's/.*"tag_name":\s*"([^"]+)".*/\1/')"
  fi
  if [[ -z "$VERSION" ]]; then
    echo "Could not detect latest version. Pass it as argument: $0 vX.Y.Z" >&2
    exit 1
  fi
  echo "Auto-detected latest version: $VERSION"
fi
if [[ "$VERSION" != v* ]]; then
  VERSION="v$VERSION"
fi

REPO="${TEXTLT_REPO:-ihor-liutak2/textlt}"
ASSET="${TEXTLT_ASSET:-textlt-linux-x64.tar.gz}"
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

require_tool() {
  if ! command -v "$1" >/dev/null 2>&1; then
    echo "Required tool is missing: $1" >&2
    exit 1
  fi
}

install_clipboard_helpers() {
  command -v apt-get >/dev/null 2>&1 || return 0

  local session_type="${XDG_SESSION_TYPE:-}"
  if [[ -z "$session_type" ]]; then
    if [[ -n "${WAYLAND_DISPLAY:-}" || -n "${WAYLAND_SOCKET:-}" ]]; then
      session_type=wayland
    elif [[ -n "${DISPLAY:-}" ]]; then
      session_type=x11
    fi
  fi

  local -a packages
  case "${session_type,,}" in
    wayland)
      if command -v wl-copy >/dev/null 2>&1 && command -v wl-paste >/dev/null 2>&1; then
        return 0
      fi
      packages=(wl-clipboard)
      ;;
    x11)
      if command -v xclip >/dev/null 2>&1 && command -v xsel >/dev/null 2>&1; then
        return 0
      fi
      packages=(xclip xsel)
      ;;
    *) return 0 ;;
  esac

  local -a install=(apt-get install -y "${packages[@]}")
  if [[ "$(id -u)" != 0 ]]; then
    install=(sudo "${install[@]}")
  fi
  echo "Installing TextLT clipboard helpers for $session_type (${packages[*]})..."
  if ! "${install[@]}"; then
    echo "Could not install clipboard helpers. Install them with 'sudo apt install ${packages[*]}'." >&2
  fi
}

require_tool tar
mkdir -p "$INSTALL_ROOT" "$APP_DIR" "$BIN_DIR"

echo "Downloading TextLT $VERSION for Linux..."
if command -v curl >/dev/null 2>&1; then
  curl -fL "$URL" -o "$ARCHIVE"
elif command -v wget >/dev/null 2>&1; then
  wget -O "$ARCHIVE" "$URL"
else
  echo "Install curl or wget first." >&2
  exit 1
fi

echo "Extracting archive..."
tar -xzf "$ARCHIVE" -C "$EXTRACT_DIR"

EXE="$(find "$EXTRACT_DIR" -type f -name textlt -perm -111 | head -n 1)"
if [[ -z "$EXE" ]]; then
  EXE="$(find "$EXTRACT_DIR" -type f -name textlt | head -n 1)"
fi
if [[ -z "$EXE" ]]; then
  echo "textlt executable was not found in the extracted archive." >&2
  exit 1
fi

EXE_DIR="$(dirname "$EXE")"

# Check the actual archive before replacing an existing installation.
if [[ -x "$EXE_DIR/textlt-bin" ]]; then
  libraries="$(LC_ALL=C ldd "$EXE_DIR/textlt-bin" 2>&1 || true)"
  if grep -Eq 'GLIBC(XX)?_[0-9.]+.*not found|libstdc\+\+\.so\.6 => not found' <<<"$libraries"; then
    echo "Incompatible glibc or libstdc++ runtime. Use Ubuntu 24.04 or newer with libstdc++6." >&2
    grep 'not found' <<<"$libraries" >&2
    exit 1
  fi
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

# Linux distributions ship libarchive, libxml2, and ICU as a compatible set.
# Remove old bundled copies so the launcher uses the native libraries.
rm -rf "$APP_DIR/lib"

cat > "$BIN_DIR/textlt" <<TEXTLT_WRAPPER
#!/usr/bin/env bash
exec "$APP_DIR/textlt" "\$@"
TEXTLT_WRAPPER
chmod +x "$BIN_DIR/textlt"

BASHRC="$HOME/.bashrc"
touch "$BASHRC"
PATH_LINE="export PATH=\"$BIN_DIR:\$PATH\""
grep -qxF "$PATH_LINE" "$BASHRC" || echo "$PATH_LINE" >> "$BASHRC"
grep -qxF 'export COLORTERM=truecolor' "$BASHRC" || echo 'export COLORTERM=truecolor' >> "$BASHRC"
grep -qxF 'export TERM=xterm-256color' "$BASHRC" || echo 'export TERM=xterm-256color' >> "$BASHRC"

export PATH="$BIN_DIR:$PATH"
export COLORTERM=truecolor
export TERM=xterm-256color

if ! TEXTLT_CHECK_RUNTIME_ONLY=1 "$APP_DIR/textlt"; then
  echo "TextLT was copied, but its runtime dependency check failed." >&2
  echo "After fixing the reported package or network issue, run: textlt" >&2
  exit 1
fi

if [[ "$("$APP_DIR/textlt" --version)" != "textlt ${VERSION#v}" ]]; then
  echo "Installed executable does not match TextLT $VERSION." >&2
  exit 1
fi

install_clipboard_helpers

echo ""
echo "TextLT $VERSION installed to: $APP_DIR"
echo "Run now: $BIN_DIR/textlt"
echo "In a new shell: textlt"
