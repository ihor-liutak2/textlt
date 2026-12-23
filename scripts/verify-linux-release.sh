#!/usr/bin/env bash
# Run in a clean Ubuntu 24.04 root with only the release runtime packages.
set -euo pipefail
export LC_ALL=C

artifacts="$(realpath "$1")"
expected="textlt $2"
. /etc/os-release
[[ "$ID" == ubuntu && "$VERSION_ID" == 24.04 ]]
[[ "$(getconf GNU_LIBC_VERSION)" == "glibc 2.39" ]]
for tool in gcc g++ clang clang++ gcc-15 g++-15; do
  if command -v "$tool"; then
    echo "Unexpected compiler in the runtime environment: $tool" >&2
    exit 1
  fi
done

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
cd "$work"
unset LD_LIBRARY_PATH LD_PRELOAD
image="$artifacts/TextLT-x86_64.AppImage"
failed=0

# Only readelf may use inspection libraries. The loader checks and smoke tests
# must see the package's real search paths and the stock runtime.
inspect() {
  if [[ -x "$artifacts/inspection/readelf" ]]; then
    LD_LIBRARY_PATH="$artifacts/inspection" "$artifacts/inspection/readelf" "$@"
  else
    readelf "$@"
  fi
}

smoke_piper() (
  local port=$((20000 + RANDOM)) pid response
  local url="http://127.0.0.1:$port"
  local -a request=(curl --noproxy '*' -fsS --max-time 3)
  timeout -k 2 15 "$1" --host 127.0.0.1 --port "$port" --log-dir "$HOME" &
  pid=$!
  trap 'kill "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true' EXIT
  response="$("${request[@]}" --retry 5 --retry-delay 1 --retry-connrefused "$url/health")" || return 1
  grep -Eq '"service":[[:space:]]*"textlt-piper-server"' <<<"$response" || return 1
  grep -Eq '"ok":[[:space:]]*true' <<<"$response" || return 1
  "${request[@]}" -X POST "$url/shutdown" >/dev/null || return 1
  wait "$pid" || return 1
  trap - EXIT
  echo "Piper health and shutdown passed"
)

check_version() {
  local actual
  actual="$(timeout -k 2 30 "$1" --version)" || return 1
  echo "Version: $actual"
  [[ "$actual" == "$expected" ]]
}

check_elf() {
  local file="$1" info needs highest limit deps interpreter
  info="$(inspect -WhldV "$file")" || return 1
  grep -E '^  (Class|Data|Type|Machine):' <<<"$info" || return 1
  grep -Eq '^  Class: +ELF64$' <<<"$info" || return 1
  grep -Eq '^  Data: .*little endian$' <<<"$info" || return 1
  grep -Eq '^  Machine: +Advanced Micro Devices X86-64$' <<<"$info" || return 1
  grep -Eq '^  Type: +(EXEC|DYN) ' <<<"$info" || return 1
  grep -q '^  LOAD ' <<<"$info" || return 1

  # Read version needs only. A library may define newer symbols than it uses.
  needs="$(awk '/^Version needs section/ {inside=1;next}
    /^Version / {inside=0}
    inside && /Name: GLIBC(XX)?_[0-9]/ {print $3}' <<<"$info" | sort -Vu)" || return 1
  for limit in GLIBC_2.39 GLIBCXX_3.4.33; do
    highest="$(awk -v prefix="${limit%%_*}_" 'index($0,prefix)==1 {last=$0} END {print last}' <<<"$needs")"
    echo "Required ${highest:-none} (limit $limit)"
    [[ -z "$highest" ]] || printf '%s\n' "$highest" "$limit" | sort -VC || return 1
  done

  if grep -q '^  INTERP ' <<<"$info"; then
    interpreter="$(sed -n 's/.*Requesting program interpreter: \(.*\)\]/\1/p' <<<"$info")"
    [[ -x "$interpreter" ]] || { echo "Missing interpreter: $interpreter"; return 1; }
  fi
  if grep -Eq '\(NEEDED\)|^  INTERP ' <<<"$info"; then
    deps="$(ldd -r "$file" 2>&1)" || { echo "$deps"; return 1; }
    echo "$deps"
    if grep -Eq 'not found|undefined symbol|cannot open|not a dynamic executable' <<<"$deps"; then
      return 1
    fi
  else
    echo "No dynamic dependencies"
  fi

  case "${file##*/}" in
    TextLT-x86_64.AppImage) timeout 10 "$file" --appimage-version ;;
    textlt-bin) check_version "$file" ;;
    textlt-piper-server) smoke_piper "$file" ;;
    *)
      if grep -Eq '^  INTERP |^  Type: +EXEC |\(FLAGS_1\).*PIE' <<<"$info"; then
        timeout -k 2 10 "$file" --version
      fi ;;
  esac
}

report_elf() {
  printf '\n=== %q ===\n' "$1"
  if check_elf "$1"; then
    echo "PASS $1"
  else
    echo "FAIL $1" >&2
    return 1
  fi
}

magic() {
  od -An -tx1 -N4 "$1" | tr -d ' \n'
}

scan_package() {
  local root="$1" main="$2" server="$3" file target signature
  HOME="$(mktemp -d "$work/home.XXXXXX")"
  export HOME
  for file in "$main" "$server"; do
    if [[ ! -f "$file" || ! -x "$file" || "$(magic "$file")" != 7f454c46 ]]; then
      echo "FAIL missing or invalid executable: $file" >&2
      failed=1
    fi
  done
  local data="${server%/piper/bin/*}"
  for file in themes/dark_mode.json text_processors/default_text_parsers.json resources/registries/piper_voices_index.json; do
    if [[ ! -s "$data/$file" ]]; then
      echo "FAIL missing resource: $data/$file" >&2
      failed=1
    fi
  done
  find "$root" \( -type f -o -type l \) -print0 > "$work/files"
  while IFS= read -r -d '' file; do
    if [[ -L "$file" ]]; then
      # Internal targets are inspected at their real paths.
      if ! target="$(realpath -e "$file")" || [[ "$target" != "$work/$root/"* ]]; then
        echo "FAIL unresolved or external symlink: $file" >&2
        failed=1
      fi
    else
      signature="$(magic "$file")"
      if [[ "$signature" == 7f454c46 ]]; then
        report_elf "$file" || failed=1
      fi
    fi
  done < "$work/files"
}

mkdir tarball
tar --no-same-owner -xzf "$artifacts/textlt-linux-x64.tar.gz" -C tarball
scan_package tarball tarball/textlt/textlt-bin tarball/textlt/piper/bin/textlt-piper-server
if report_elf "$image"; then
  timeout 60 "$image" --appimage-extract >/dev/null
  scan_package squashfs-root squashfs-root/usr/bin/textlt-bin \
    squashfs-root/usr/share/textlt/piper/bin/textlt-piper-server
else
  failed=1
fi
(( failed == 0 )) || exit 1

export APPIMAGE_EXTRACT_AND_RUN=1
for launcher in "$work/tarball/textlt/textlt" "$image"; do
  HOME="$(mktemp -d "$work/home.XXXXXX")"
  export HOME
  echo "Checking $launcher"
  check_version "$launcher"
  timeout -k 2 60 "$launcher" --startup-check
done
