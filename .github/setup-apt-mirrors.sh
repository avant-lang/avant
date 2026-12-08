#!/usr/bin/env bash
# GitHub-hosted Ubuntu runners list azure.archive.ubuntu.com first.
# That host has been slow or unavailable from Actions. This script rewrites
# the local mirror list before any apt-get update, so a sick Azure mirror
# cannot block the rewrite itself.
#
# Only ONE mirror is written to /etc/apt/apt-mirrors.txt at a time.
# With multiple entries in mirror+file, apt falls back per file rather than
# per run: it keeps InRelease from mirror #1 and fetches Packages from
# mirror #2..N, which fails with hash/size mismatches whenever mirrors are
# out of sync or mirror #1 has a stale InRelease. Instead, this script
# performs whole-run failover: it tries one mirror at a time, clears
# /var/lib/apt/lists/*, and runs apt-get update until a single self-consistent
# mirror succeeds.
#
# The mirror file is URI<TAB>priority:N. A space is not a separator:
# apt encodes it as %20 and requests a path that does not exist.
set -Eeuo pipefail

readonly MIRROR_FILE="/etc/apt/apt-mirrors.txt"
readonly APT_CONFIG_FILE="/etc/apt/apt.conf.d/99-ci-apt-reliability"

# Candidate full archives tried one at a time (whole-run failover).
# xTom and Canonical's primary archive are tried first; kernel.org (which
# redirects to mirrors.edge.kernel.org) and Pilot Fiber are fallbacks.
readonly MIRROR_CANDIDATES=(
  "https://mirrors.xtom.com/ubuntu/"
  "https://archive.ubuntu.com/ubuntu/"
  "https://mirrors.kernel.org/ubuntu/"
  "https://mirror.pilotfiber.com/ubuntu/"
)

readonly APT_RETRIES="${CI_APT_RETRIES:-5}"
readonly APT_TIMEOUT="${CI_APT_TIMEOUT:-90}"

log() {
  printf '%s\n' "$*"
}

notice() {
  printf '::notice::%s\n' "$*"
}

error() {
  printf '::error::%s\n' "$*"
}

if [[ ! -r /etc/os-release ]]; then
  error "Cannot determine operating system: /etc/os-release is missing"
  exit 1
fi

# shellcheck disable=SC1091
source /etc/os-release

if [[ "${ID:-}" != "ubuntu" ]]; then
  error "This script only supports Ubuntu; detected ID=${ID:-unknown}"
  exit 1
fi

# 26.04 (the build jobs) and 24.04 (the install check). Every mirror
# below carries both suites (noble and resolute, -updates and -security).
case "${VERSION_ID:-}" in
  24.04 | 26.04) ;;
  *)
    error "This script supports Ubuntu 24.04 and 26.04; detected VERSION_ID=${VERSION_ID:-unknown}"
    exit 1
    ;;
esac

if ! command -v apt-get >/dev/null 2>&1; then
  error "apt-get is not available"
  exit 1
fi

if ! command -v apt-config >/dev/null 2>&1; then
  error "apt-config is not available"
  exit 1
fi

arch="$(dpkg --print-architecture)"

if [[ "$arch" != "amd64" ]]; then
  error "This script targets Ubuntu amd64 runners; detected architecture=$arch"
  exit 1
fi

if [[ ! "$APT_RETRIES" =~ ^[0-9]+$ ]]; then
  error "CI_APT_RETRIES must be a non-negative integer"
  exit 1
fi

if [[ ! "$APT_TIMEOUT" =~ ^[0-9]+$ ]] || (( APT_TIMEOUT < 1 )); then
  error "CI_APT_TIMEOUT must be a positive integer"
  exit 1
fi

if (( EUID == 0 )); then
  SUDO=()
elif command -v sudo >/dev/null 2>&1; then
  SUDO=(sudo)
else
  error "Root privileges are required, but sudo is unavailable"
  exit 1
fi

tmp_mirrors="$(mktemp)"
tmp_config="$(mktemp)"

cleanup() {
  rm -f "$tmp_mirrors" "$tmp_config"
}
trap cleanup EXIT

cat >"$tmp_config" <<EOF
// Managed by setup-apt-mirrors.sh.
Acquire::ForceIPv4 "true";
Acquire::Retries "${APT_RETRIES}";
Acquire::Queue-Mode "host";
Acquire::http::Timeout "${APT_TIMEOUT}";
Acquire::https::Timeout "${APT_TIMEOUT}";
Acquire::http::Pipeline-Depth "0";
Acquire::https::Pipeline-Depth "0";
Acquire::Languages "none";
EOF

"${SUDO[@]}" install \
  -o root \
  -g root \
  -m 0644 \
  "$tmp_config" \
  "$APT_CONFIG_FILE"

source_files=()

if [[ -f /etc/apt/sources.list ]]; then
  source_files+=("/etc/apt/sources.list")
fi

while IFS= read -r -d '' file; do
  source_files+=("$file")
done < <(
  find /etc/apt/sources.list.d \
    -maxdepth 1 \
    -type f \
    \( -name '*.list' -o -name '*.sources' \) \
    -print0 2>/dev/null
)

direct_files=()
for file in "${source_files[@]}"; do
  if grep -qE 'https?://azure\.archive\.ubuntu\.com/ubuntu/' "$file"; then
    direct_files+=("$file")
  fi
done

prev_direct_uri=""

select_mirror() {
  local uri="$1"

  printf '%s\tpriority:1\n' "$uri" >"$tmp_mirrors"
  "${SUDO[@]}" install \
    -o root \
    -g root \
    -m 0644 \
    "$tmp_mirrors" \
    "$MIRROR_FILE"

  for file in "${direct_files[@]}"; do
    if [[ -z "$prev_direct_uri" ]]; then
      log "Replacing direct Azure Ubuntu APT source in $file with ${uri}"
      "${SUDO[@]}" sed -i \
        -e "s#http://azure\.archive\.ubuntu\.com/ubuntu/#${uri}#g" \
        -e "s#https://azure\.archive\.ubuntu\.com/ubuntu/#${uri}#g" \
        "$file"
    else
      "${SUDO[@]}" sed -i \
        -e "s#${prev_direct_uri}#${uri}#g" \
        "$file"
    fi
  done
  prev_direct_uri="$uri"
}

install_pkgs=()
if [[ "${1:-}" == "--install" ]]; then
  shift
  install_pkgs=("$@")
fi

apt-config dump >/dev/null

# In --install mode, try installing with the already-configured mirror first so
# healthy runs avoid an unnecessary apt-get update; if that fails, fall through
# to whole-run mirror failover below.
if (( ${#install_pkgs[@]} > 0 )); then
  if "${SUDO[@]}" apt-get install -y --no-install-recommends "${install_pkgs[@]}"; then
    exit 0
  fi
  log "APT install failed on current mirror; failing over across Ubuntu mirrors"
fi

selected_uri=""
for uri in "${MIRROR_CANDIDATES[@]}"; do
  log "Trying Ubuntu APT mirror: ${uri}"
  select_mirror "$uri"
  "${SUDO[@]}" rm -rf /var/lib/apt/lists/*
  if "${SUDO[@]}" apt-get update; then
    if (( ${#install_pkgs[@]} == 0 )) || "${SUDO[@]}" apt-get install -y --no-install-recommends "${install_pkgs[@]}"; then
      selected_uri="$uri"
      break
    fi
    log "APT install failed against ${uri}; trying next mirror"
  else
    log "APT update failed against ${uri}; trying next mirror"
  fi
done

if [[ -z "$selected_uri" ]]; then
  if (( ${#install_pkgs[@]} > 0 )); then
    error "All Ubuntu APT mirrors failed apt-get install ${install_pkgs[*]}"
  else
    error "All Ubuntu APT mirrors failed apt-get update"
  fi
  exit 1
fi

for file in "${source_files[@]}" "$MIRROR_FILE"; do
  [[ -f "$file" ]] || continue

  if grep -qE 'https?://azure\.archive\.ubuntu\.com/ubuntu/' "$file"; then
    error "Azure Ubuntu APT mirror is still referenced by $file"
    exit 1
  fi
done

notice "APT mirrors configured"
notice "Azure Ubuntu APT mirror disabled"
notice "Selected Ubuntu mirror: ${selected_uri}"
notice "APT retries: ${APT_RETRIES}; timeout: ${APT_TIMEOUT}s; HTTP pipelining disabled"
