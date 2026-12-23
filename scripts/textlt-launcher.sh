#!/usr/bin/env sh
set -eu

SELF_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
INSTALLER="$SELF_DIR/textlt-install-runtime-deps.sh"
BINARY="$SELF_DIR/textlt-bin"

# The archive and AppImage keep the optional server beside their data files.
if [ -z "${TEXTLT_DATA_DIR:-}" ]; then
  if [ -x "$SELF_DIR/piper/bin/textlt-piper-server" ]; then
    export TEXTLT_DATA_DIR="$SELF_DIR"
  elif [ -x "$SELF_DIR/../share/textlt/piper/bin/textlt-piper-server" ]; then
    export TEXTLT_DATA_DIR="$SELF_DIR/../share/textlt"
  fi
fi

shared_library_is_missing() {
  library_pattern="$1"
  [ -x "$BINARY" ] || return 1
  command -v ldd >/dev/null 2>&1 || return 1
  ldd "$BINARY" 2>/dev/null |
    grep -Eq "${library_pattern}[^[:space:]]*[[:space:]]+=>[[:space:]]+not found"
}

# Diagnostics must run as the invoking user, even when a tool is missing.
if [ "${1:-}" = "--startup-check" ] && [ "$#" -eq 1 ]; then
  exec "$BINARY" "$@"
fi

missing=""
for tool in curl ssh sftp; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    missing="$missing $tool"
  fi
done
if shared_library_is_missing 'libarchive'; then
  missing="$missing libarchive"
fi
if shared_library_is_missing 'libxml2'; then
  missing="$missing libxml2"
fi
if shared_library_is_missing '(libssl|libcrypto)\.so\.3'; then
  missing="$missing openssl"
fi

if [ "${TEXTLT_CHECK_RUNTIME_ONLY:-}" = "1" ]; then
  if [ -z "$missing" ]; then
    echo "TextLT runtime dependencies are available: curl ssh sftp libarchive libxml2 OpenSSL"
    exit 0
  fi
  if [ -x "$INSTALLER" ]; then
    exec "$INSTALLER"
  fi
  echo "TextLT missing runtime dependencies:$missing" >&2
  exit 127
fi

if [ -n "$missing" ]; then
  if [ -x "$INSTALLER" ]; then
    "$INSTALLER"
  else
    echo "TextLT missing runtime dependencies:$missing" >&2
    echo "Installer script was not found: $INSTALLER" >&2
    echo "Install manually: curl, openssh-client, libarchive, libxml2, and OpenSSL 3" >&2
    exit 127
  fi
fi

if [ ! -x "$BINARY" ]; then
  echo "TextLT launcher cannot find executable: $BINARY" >&2
  exit 127
fi

exec "$BINARY" "$@"
