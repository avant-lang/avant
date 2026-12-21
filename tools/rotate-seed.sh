#!/bin/sh
# rotate-seed.sh — atomically rotate or verify all bootstrap seed pins across
# GitHub workflows, tools/letters.sh, and tools/gate.sh.
#
#   sh tools/rotate-seed.sh vX.Y.Z SHA256   update all 7 seed-pin files and verify
#   sh tools/rotate-seed.sh --check         verify all 7 files agree on one version & SHA-256
#
# Exits 0 on success, 1 on mismatch/check failure, 2 on usage error.
set -eu

here=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
root=$(CDPATH= cd -- "$here/.." && pwd -P)
cd "$root" || exit 2

workflows=".github/workflows/seed.yml .github/workflows/release.yml .github/workflows/native.yml .github/workflows/diff.yml .github/workflows/scheduled.yml"

usage() {
  echo "usage: sh tools/rotate-seed.sh vX.Y.Z SHA256" >&2
  echo "       sh tools/rotate-seed.sh --check" >&2
  exit 2
}

check_pins() {
  want_ver=${1:-}
  want_sha=${2:-}

  vers=$(grep -h '^[[:space:]]*AVANT_SEED_VERSION:' $workflows | awk '{print $2}' | sort -u)
  shas=$(grep -h '^[[:space:]]*AVANT_SEED_SHA256:' $workflows | awk '{print $2}' | sort -u)

  ver_n=$(printf '%s\n' "$vers" | sed '/^$/d' | wc -l)
  sha_n=$(printf '%s\n' "$shas" | sed '/^$/d' | wc -l)
  if [ "$ver_n" -ne 1 ]; then
    echo "rotate-seed: workflows disagree on AVANT_SEED_VERSION: $vers" >&2
    return 1
  fi
  if [ "$sha_n" -ne 1 ]; then
    echo "rotate-seed: workflows disagree on AVANT_SEED_SHA256: $shas" >&2
    return 1
  fi

  case "$vers" in
    v[0-9]*.[0-9]*.[0-9]*) ;;
    *) echo "rotate-seed: invalid AVANT_SEED_VERSION: $vers" >&2; return 1 ;;
  esac
  if ! printf '%s\n' "$shas" | grep -Eq '^[0-9a-f]{64}$'; then
    echo "rotate-seed: invalid AVANT_SEED_SHA256: $shas" >&2
    return 1
  fi

  if [ -n "$want_ver" ] && [ "$vers" != "$want_ver" ]; then
    echo "rotate-seed: expected version $want_ver, got $vers" >&2
    return 1
  fi
  if [ -n "$want_sha" ] && [ "$shas" != "$want_sha" ]; then
    echo "rotate-seed: expected sha256 $want_sha, got $shas" >&2
    return 1
  fi

  letters_seed=$(sed -n 's/^default_seed=bin\/\(v[0-9][0-9.]*\)$/\1/p' tools/letters.sh | head -n 1)
  if [ "$letters_seed" != "$vers" ]; then
    echo "rotate-seed: tools/letters.sh default_seed=bin/$letters_seed does not match workflows ($vers)" >&2
    return 1
  fi
  if ! grep -q "bin/$vers;" tools/gate.sh; then
    echo "rotate-seed: tools/gate.sh header does not reference bin/$vers" >&2
    return 1
  fi

  echo "rotate-seed: ok ($vers, sha256=$shas across 5 workflows + tools/letters.sh + tools/gate.sh)"
}

if [ $# -eq 1 ] && [ "$1" = "--check" ]; then
  check_pins
  exit $?
fi

[ $# -eq 2 ] || usage
new_ver=$1
new_sha=$2

if ! printf '%s\n' "$new_ver" | grep -Eq '^v[0-9]+\.[0-9]+\.[0-9]+$'; then
  echo "rotate-seed: version must look like vX.Y.Z, got '$new_ver'" >&2
  exit 2
fi
if ! printf '%s\n' "$new_sha" | grep -Eq '^[0-9a-f]{64}$'; then
  echo "rotate-seed: sha256 must be 64 lowercase hex chars, got '$new_sha'" >&2
  exit 2
fi

old_ver=$(sed -n 's/^default_seed=bin\/\(v[0-9][0-9.]*\)$/\1/p' tools/letters.sh | head -n 1)
if [ -z "$old_ver" ]; then
  echo "rotate-seed: could not read current default_seed from tools/letters.sh" >&2
  exit 1
fi

for wf in $workflows; do
  sed -i -E \
    -e "s|^([[:space:]]*AVANT_SEED_VERSION:[[:space:]]*).*|\1$new_ver|" \
    -e "s|^([[:space:]]*AVANT_SEED_SHA256:[[:space:]]*).*|\1$new_sha|" \
    "$wf"
done

sed -i "s|$old_ver|$new_ver|g" tools/letters.sh
sed -i "s|bin/$old_ver;|bin/$new_ver;|g" tools/gate.sh

check_pins "$new_ver" "$new_sha"
