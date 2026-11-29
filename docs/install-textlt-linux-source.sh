#!/usr/bin/env bash
set -euo pipefail

readonly DEFAULT_REPO="ihor-liutak2/textlt"
readonly OPENSSL_VERSION="3.5.9"
readonly OPENSSL_SHA256="603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a"
readonly CMAKE_VERSION="3.31.8"
readonly CMAKE_X86_64_SHA256="630615d8e98ac33eba7fbe472626dff5c899c85af3c024585ae109166a6909d0"
readonly CMAKE_AARCH64_SHA256="609735983e3bdf24b6ab379d918458d64196fe72b98226f62dd5e9fe7b2997cc"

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
  $0 v1.1.1           Build a specific release

The script installs missing apt build dependencies (using sudo if needed),
then saves the source, build, and private install under
\$HOME/textlt-source-builds. It does not replace an existing TextLT install.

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
    "$@"
  elif command -v sudo >/dev/null 2>&1; then
    sudo "$@"
  else
    die "Missing build dependencies; install sudo or run this script as root."
  fi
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
if ! version_at_least "$system_cmake_version" "3.14"; then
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
  cmake_url="https://cmake.org/files/v3.31/cmake-$CMAKE_VERSION-linux-$cmake_arch.tar.gz"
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

cat <<EOF

TextLT $release is ready.
Run: $install_dir/bin/textlt
Build directory: $build_dir
This source build is separate and did not replace another TextLT installation.
EOF
