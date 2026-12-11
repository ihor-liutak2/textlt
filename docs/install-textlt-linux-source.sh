#!/usr/bin/env bash
set -euo pipefail

readonly DEFAULT_REPO="ihor-liutak2/textlt"
readonly OPENSSL_VERSION="3.5.9"
readonly OPENSSL_SHA256="603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a"
readonly CMAKE_VERSION="4.2.3"
readonly CMAKE_X86_64_SHA256="5bb505d5e0cca0480a330f7f27ccf52c2b8b5214c5bba97df08899f5ef650c23"
readonly CMAKE_AARCH64_SHA256="e529c75f18f27ba27c52b329efe7b1f98dc32ccc0c6d193c7ab343f888962672"

die() {
  echo "Error: $*" >&2
  exit 1
}

usage() {
  cat <<EOF
Build TextLT from a GitHub source ZIP on Debian-based Linux.

Usage: $0 [release-tag]

Examples:
  $0                 Build the latest GitHub release
  $0 v1.2.0           Build a specific release

The script installs missing apt build dependencies (using sudo if needed),
then saves the source, build, and private install under
\$HOME/textlt-source-builds. It does not replace an existing TextLT install.
The build uses CMake $CMAKE_VERSION or newer. On x86_64 and arm64, the
installer downloads a verified Kitware archive if the system version is older.

Environment:
  TEXTLT_REPO          GitHub owner/repository (default: $DEFAULT_REPO)
  TEXTLT_BUILD_ROOT    Output root (default: \$HOME/textlt-source-builds)
  TEXTLT_BUILD_JOBS    Parallel build jobs (default: 2)
EOF
}

if [[ "${1:-}" == "-h" || "${1:-}" == "--help" ]]; then
  usage
  exit 0
fi

if [[ ! -r /etc/os-release ]]; then
  die "Cannot identify this Linux distribution."
fi
# shellcheck disable=SC1091
. /etc/os-release
case " ${ID:-} ${ID_LIKE:-} " in
  *debian*) ;;
  *) die "This source installer supports Debian-based distributions with apt." ;;
esac
command -v apt-get >/dev/null 2>&1 ||
  die "apt-get was not found; this installer is for Debian-based distributions."
command -v dpkg-query >/dev/null 2>&1 ||
  die "dpkg-query was not found; install the dpkg package tools first."

run_as_root() {
  if [[ "$(id -u)" -eq 0 ]]; then
    DEBIAN_FRONTEND=noninteractive "$@"
  elif command -v sudo >/dev/null 2>&1; then
    sudo env DEBIAN_FRONTEND=noninteractive "$@"
  else
    die "Missing build dependencies; install sudo or run this script as root."
  fi
}

install_clipboard_helpers() {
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
      if command -v wl-copy >/dev/null 2>&1 &&
          command -v wl-paste >/dev/null 2>&1; then
        return 0
      fi
      packages=(wl-clipboard)
      ;;
    x11)
      if command -v xclip >/dev/null 2>&1 &&
          command -v xsel >/dev/null 2>&1; then
        return 0
      fi
      packages=(xclip xsel)
      ;;
    *) return 0 ;;
  esac

  if [[ "$(id -u)" -ne 0 ]] && ! command -v sudo >/dev/null 2>&1; then
    echo "Could not install clipboard helpers; install ${packages[*]} manually." >&2
    return 0
  fi
  echo "Installing clipboard helpers for $session_type (${packages[*]})..."
  if ! run_as_root apt-get update ||
      ! run_as_root apt-get install -y --no-install-recommends "${packages[@]}"; then
    echo "Could not install clipboard helpers. Install them with: sudo apt-get install ${packages[*]}" >&2
  fi
}

install_terminal_font_if_needed() {
  if command -v fc-match >/dev/null 2>&1 &&
      fc-match "DejaVu Sans Mono" 2>/dev/null |
          grep -qi "DejaVu Sans Mono"; then
    return 0
  fi

  if [[ "$(id -u)" -ne 0 ]] && ! command -v sudo >/dev/null 2>&1; then
    echo "Could not install DejaVu Sans Mono; choose an installed monospace font in your terminal." >&2
    return 0
  fi
  echo "Installing a fallback monospace font (DejaVu Sans Mono)..."
  if ! run_as_root apt-get update ||
      ! run_as_root apt-get install -y --no-install-recommends \
          fontconfig fonts-dejavu-core; then
    echo "Could not install DejaVu Sans Mono. Choose a UTF-8 monospace font in your terminal settings." >&2
  fi
}

configure_terminal_environment() {
  local bashrc="$HOME/.bashrc"
  local marker="# TextLT terminal setup: UTF-8 and truecolor"
  touch "$bashrc"
  if ! grep -qxF "$marker" "$bashrc"; then
    cat >> "$bashrc" <<'EOF'

# TextLT terminal setup: UTF-8 and truecolor
case "${LANG:-}" in
  *[Uu][Tt][Ff]-8*|*[Uu][Tt][Ff]8*) ;;
  *) export LANG=C.UTF-8 ;;
esac
export COLORTERM="${COLORTERM:-truecolor}"
export TERM="${TERM:-xterm-256color}"
EOF
  fi

  local language="${LANG:-}"
  language="${language,,}"
  if [[ "$language" != *utf-8* && "$language" != *utf8* ]]; then
    export LANG=C.UTF-8
  fi
  export COLORTERM="${COLORTERM:-truecolor}"
  export TERM="${TERM:-xterm-256color}"
}

required_packages=(
  build-essential
  bzip2
  ca-certificates
  cmake
  curl
  git
  libarchive-dev
  libssl-dev
  make
  perl
  pkg-config
  tar
  unzip
)
missing_packages=()
for package in "${required_packages[@]}"; do
  if ! dpkg-query -W -f='${db:Status-Status}' "$package" 2>/dev/null |
      grep -qx installed; then
    missing_packages+=("$package")
  fi
done
if ((${#missing_packages[@]})); then
  echo "Installing missing build dependencies: ${missing_packages[*]}"
  run_as_root apt-get update
  run_as_root apt-get install -y --no-install-recommends \
    "${missing_packages[@]}"
fi

command -v c++ >/dev/null 2>&1 ||
  die "A C++ compiler is missing. Install a compiler with C++17 support (for example, g++)."
command -v cmake >/dev/null 2>&1 ||
  die "CMake is missing and could not be installed."

version_at_least() {
  [[ "$(printf '%s\n' "$2" "$1" | sort -V | head -n 1)" == "$2" ]]
}

repo="${TEXTLT_REPO:-$DEFAULT_REPO}"
[[ "$repo" =~ ^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$ ]] ||
  die "Invalid GitHub repository name: $repo"

release="${1:-${TEXTLT_VERSION:-latest}}"
if [[ "$release" == "latest" ]]; then
  latest_url="$(
    curl -fsSL -o /dev/null -w '%{url_effective}' \
      "https://github.com/$repo/releases/latest"
  )"
  release="${latest_url##*/}"
fi
[[ "$release" =~ ^v?[A-Za-z0-9][A-Za-z0-9._-]*$ ]] ||
  die "Invalid release tag: $release"
[[ "$release" == v* ]] || release="v$release"

build_jobs="${TEXTLT_BUILD_JOBS:-2}"
[[ "$build_jobs" =~ ^[1-9][0-9]*$ ]] ||
  die "TEXTLT_BUILD_JOBS must be a positive integer."

build_root="${TEXTLT_BUILD_ROOT:-$HOME/textlt-source-builds}"
mkdir -p "$build_root"
safe_release="${release//[^A-Za-z0-9._-]/_}"
work_dir="$(mktemp -d "$build_root/textlt-$safe_release.XXXXXX")"
source_zip="$work_dir/textlt-source.zip"
source_extract="$work_dir/source"
mkdir -p "$source_extract"

echo "Downloading TextLT $release source ZIP..."
curl -fL --retry 3 \
  "https://github.com/$repo/archive/refs/tags/$release.zip" \
  -o "$source_zip"
unzip -tq "$source_zip" >/dev/null ||
  die "The downloaded source ZIP failed its integrity check."
archive_root="$(unzip -Z -1 "$source_zip" |
  sed -n '1{s#^\([^/]*\)/.*#\1#;p;}')"
[[ -n "$archive_root" && "$archive_root" != "." && "$archive_root" != ".." ]] ||
  die "Could not identify the source folder in the ZIP archive."
unzip -q "$source_zip" -d "$source_extract"
source_dir="$source_extract/$archive_root"
[[ -f "$source_dir/CMakeLists.txt" ]] ||
  die "CMakeLists.txt was not found in the downloaded source archive."

cmake_bin="$(command -v cmake)"
system_cmake_version="$("$cmake_bin" --version | awk 'NR == 1 { print $3 }')"
if ! version_at_least "$system_cmake_version" "$CMAKE_VERSION"; then
  case "$(uname -m)" in
    x86_64)
      cmake_arch="x86_64"
      cmake_sha256="$CMAKE_X86_64_SHA256"
      ;;
    aarch64|arm64)
      cmake_arch="aarch64"
      cmake_sha256="$CMAKE_AARCH64_SHA256"
      ;;
    *) die "CMake $system_cmake_version is too old, and no bundled CMake is available for $(uname -m)." ;;
  esac
  cmake_archive="$work_dir/cmake.tar.gz"
  cmake_url="https://github.com/Kitware/CMake/releases/download/v$CMAKE_VERSION/cmake-$CMAKE_VERSION-linux-$cmake_arch.tar.gz"
  echo "System CMake $system_cmake_version is too old; downloading CMake $CMAKE_VERSION..."
  curl -fL --retry 3 "$cmake_url" -o "$cmake_archive"
  printf '%s  %s\n' "$cmake_sha256" "$cmake_archive" |
    sha256sum --check --status ||
    die "The downloaded CMake archive failed its SHA-256 check."
  mkdir -p "$work_dir/tools"
  tar -xzf "$cmake_archive" -C "$work_dir/tools"
  cmake_bin="$work_dir/tools/cmake-$CMAKE_VERSION-linux-$cmake_arch/bin/cmake"
fi

cat > "$work_dir/cxx17-check.cpp" <<'EOF'
#include <filesystem>
#include <optional>
int main() {
  std::optional<std::filesystem::path> path{"."};
  return path.has_value() ? 0 : 1;
}
EOF
compiler="c++"
if ! "$compiler" -std=c++17 "$work_dir/cxx17-check.cpp" \
    -o "$work_dir/cxx17-check"; then
  compiler=""
  for major in 15 14 13 12 11 10 9; do
    candidate="g++-$major"
    if ! apt-cache show "$candidate" >/dev/null 2>&1; then
      continue
    fi
    echo "The default compiler lacks required C++17 support; trying $candidate..."
    run_as_root apt-get install -y --no-install-recommends "$candidate"
    if "$candidate" -std=c++17 "$work_dir/cxx17-check.cpp" \
        -o "$work_dir/cxx17-check"; then
      compiler="$candidate"
      break
    fi
  done
  [[ -n "$compiler" ]] ||
    die "No available compiler can compile the required C++17 features. Install a newer g++ from your distribution or backports."
fi

openssl_version="$(pkg-config --modversion openssl 2>/dev/null || true)"
openssl_args=()
if ! version_at_least "${openssl_version:-0}" "3.0"; then
  case "$(uname -m)" in
    x86_64) openssl_target="linux-x86_64" ;;
    aarch64|arm64) openssl_target="linux-aarch64" ;;
    *) die "This distribution's OpenSSL is older than 3.0; a private OpenSSL build is not configured for $(uname -m)." ;;
  esac

  openssl_archive="$work_dir/openssl-$OPENSSL_VERSION.tar.gz"
  openssl_url="https://github.com/openssl/openssl/releases/download/openssl-$OPENSSL_VERSION/openssl-$OPENSSL_VERSION.tar.gz"
  echo "System OpenSSL ${openssl_version:-not found} is older than 3.0; building a private static OpenSSL $OPENSSL_VERSION..."
  curl -fL --retry 3 "$openssl_url" -o "$openssl_archive"
  printf '%s  %s\n' "$OPENSSL_SHA256" "$openssl_archive" |
    sha256sum --check --status ||
    die "The downloaded OpenSSL archive failed its SHA-256 check."
  mkdir -p "$work_dir/openssl-src" "$work_dir/tools/openssl"
  tar -xzf "$openssl_archive" --strip-components=1 -C "$work_dir/openssl-src"
  (
    cd "$work_dir/openssl-src"
    ./Configure "$openssl_target" no-shared no-dso no-tests \
      --prefix="$work_dir/tools/openssl" \
      --openssldir="$work_dir/tools/openssl/ssl" \
      --libdir=lib
    make -j"$build_jobs"
    make install_sw
  )
  openssl_prefix="$work_dir/tools/openssl"
  openssl_args=(
    -DOPENSSL_ROOT_DIR="$openssl_prefix"
    -DOPENSSL_USE_STATIC_LIBS=TRUE
    -DOPENSSL_INCLUDE_DIR="$openssl_prefix/include"
    -DOPENSSL_SSL_LIBRARY="$openssl_prefix/lib/libssl.a"
    -DOPENSSL_CRYPTO_LIBRARY="$openssl_prefix/lib/libcrypto.a"
  )
fi

build_dir="$work_dir/build"
install_dir="$work_dir/install"
echo "Configuring TextLT $release..."
"$cmake_bin" -S "$source_dir" -B "$build_dir" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$install_dir" \
  -DCMAKE_CXX_COMPILER="$compiler" \
  "${openssl_args[@]}"

echo "Building TextLT with $build_jobs job(s)..."
"$cmake_bin" --build "$build_dir" \
  --target textlt textlt-piper-server \
  --parallel "$build_jobs"
"$cmake_bin" --install "$build_dir"

[[ -x "$install_dir/bin/textlt" ]] ||
  die "The build completed, but the installed TextLT executable was not found."
installed_version="$("$install_dir/bin/textlt" --version)" ||
  die "The installed TextLT executable failed its version check."
[[ "$installed_version" == "textlt ${release#v}" ]] ||
  die "The installed executable reports '$installed_version' but expected TextLT ${release#v}."

install_clipboard_helpers
install_terminal_font_if_needed
configure_terminal_environment

cat <<EOF

TextLT $release is ready.
Run: $install_dir/bin/textlt
Build directory: $build_dir
This source build is separate and did not replace another TextLT installation.
Terminal settings are configured in ~/.bashrc. Start a new shell to apply them.
EOF
