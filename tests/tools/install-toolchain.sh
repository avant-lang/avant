#!/bin/sh
# .github/install-toolchain.sh with stub apt, dpkg, sudo and compilers: which
# source the pinned versions come from, and the .deb cache.
# Run by tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/install-toolchain.sh WORK
#
# WORK is a new scratch directory. The stubs are in WORK/bin (first on PATH);
# the stub `sudo` runs its command, except that a `tee` to an absolute path
# writes under WORK/root, so nothing of /etc is touched. The stub `apt-get`
# logs its arguments to WORK/NAME.apt; its `install` fails while the
# snapshot source is not written when STUB_MISSING_PIN=1 (a pinned version
# the runner's archive no longer has), and drops a .deb into the directory
# `-o Dir::Cache::Archives=DIR` names, as apt does.
#   toolchain-archive-first: the runner's archive supplies the pins: one
#     update, one install, no snapshot source, status 0;
#   toolchain-snapshot-when-gone: a pin the archive no longer has adds the
#     snapshot (its source file names snapshot.ubuntu.com at the pinned date),
#     a second update, a second install;
#   toolchain-deb-cache: with AVANT_DEB_CACHE every install carries
#     `Dir::Cache::Archives` and keeps the downloaded files there, the end
#     says how many .deb files it holds, and a run without the variable has no
#     such option;
#   toolchain-deb-cache-snapshot: the cache option is on the install after the
#     snapshot is added too.
# Prints one line per check, `ok: NAME`, `skip: NAME: why` or `FAIL: NAME:
# why`, then `done`.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/install-toolchain.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1")
mkdir -p "$w/bin" "$w/root"
say() { if [ "$2" = 0 ]; then echo "ok: $1"; else echo "FAIL: $1: $3"; fi; }
if ! command -v bash > /dev/null 2>&1; then
  for n in toolchain-archive-first toolchain-snapshot-when-gone toolchain-deb-cache toolchain-deb-cache-snapshot; do echo "skip: $n: no bash"; done
  echo done; exit 0
fi
cat > "$w/bin/sudo" <<'STUB'
#!/bin/sh
if [ "$1" = tee ]; then
  shift
  for a in "$@"; do case $a in /*) mkdir -p "$STUB_ROOT$(dirname "$a")"; set -- "$STUB_ROOT$a"; break ;; esac; done
  exec tee "$@"
fi
exec "$@"
STUB
cat > "$w/bin/apt-get" <<'STUB'
#!/bin/sh
echo "$*" >> "$STUB_APT"
case $1 in
  update) exit 0 ;;
  install)
    if [ "${STUB_MISSING_PIN:-}" = 1 ] && [ ! -f "$STUB_ROOT/etc/apt/sources.list.d/avant-snapshot.sources" ]; then echo "E: Version '4:15.2.0-5ubuntu1' for 'gcc' was not found" >&2; exit 100; fi
    for a in "$@"; do case $a in Dir::Cache::Archives=*) d=${a#Dir::Cache::Archives=}; mkdir -p "$d"; : > "$d/gcc_15.2.0-5ubuntu1_amd64.deb" ;; esac; done
    exit 0 ;;
esac
exit 0
STUB
cat > "$w/bin/apt-config" <<'STUB'
#!/bin/sh
echo 'APT::Architecture-Variants "";'
STUB
printf '#!/bin/sh\nexit 0\n' > "$w/bin/dpkg-query"
printf '#!/bin/sh\nexit 1\n' > "$w/bin/dpkg"
printf '#!/bin/sh\nexit 1\n' > "$w/bin/llvm-config-20"
printf '#!/bin/sh\ncase $1 in -print-*) echo "${2#*=}" ;; esac\nexit 0\n' > "$w/bin/g++"
cat > "$w/bin/cc" <<'STUB'
#!/bin/sh
case $1 in
  -Q) echo '  -march=                     x86-64' ;;
  --version) echo 'cc stub 15.2' ;;
esac
exit 0
STUB
printf '#!/bin/sh\necho "ld stub"\n' > "$w/bin/ld"
printf '#!/bin/sh\necho "mold stub"\n' > "$w/bin/mold"
chmod +x "$w/bin/"*
run() { # NAME [ENV...]: the script, its output in w/NAME.out, apt's calls in w/NAME.apt
  n=$1; shift
  : > "$w/$n.apt"
  env PATH="$w/bin:$PATH" STUB_ROOT="$w/root-$n" STUB_APT="$w/$n.apt" "$@" bash "$root/.github/install-toolchain.sh" < /dev/null > "$w/$n.out" 2>&1
}
installs() { grep -c '^install ' "$1"; }
updates() { grep -c '^update' "$1"; }

run a; rc=$?
[ $rc -eq 0 ] && [ "$(updates "$w/a.apt")" = 1 ] && [ "$(installs "$w/a.apt")" = 1 ] && [ ! -e "$w/root-a/etc/apt/sources.list.d/avant-snapshot.sources" ] \
  && grep -q '^toolchain:$' "$w/a.out" && ! grep -q 'Dir::Cache' "$w/a.apt"
say toolchain-archive-first $? "rc=$rc updates=$(updates "$w/a.apt") installs=$(installs "$w/a.apt") $(tail -n 3 "$w/a.out" | tr '\n' ';')"

run b STUB_MISSING_PIN=1; rc=$?
src=$w/root-b/etc/apt/sources.list.d/avant-snapshot.sources
[ $rc -eq 0 ] && [ "$(updates "$w/b.apt")" = 2 ] && [ "$(installs "$w/b.apt")" = 2 ] && grep -q '^URIs: https://snapshot.ubuntu.com/ubuntu/20261116T000000Z/$' "$src" \
  && grep -q 'adding the snapshot 20261116T000000Z' "$w/b.out"
say toolchain-snapshot-when-gone $? "rc=$rc updates=$(updates "$w/b.apt") installs=$(installs "$w/b.apt") $(tail -n 3 "$w/b.out" | tr '\n' ';')"

run c AVANT_DEB_CACHE="$w/debs"; rc=$?
[ $rc -eq 0 ] && [ "$(installs "$w/c.apt")" = 1 ] && [ "$(grep '^install ' "$w/c.apt" | grep -c -- "-o Dir::Cache::Archives=$w/debs -o APT::Keep-Downloaded-Packages=true")" = 1 ] \
  && [ "$(ls "$w/debs" | tr '\n' ' ')" = 'gcc_15.2.0-5ubuntu1_amd64.deb ' ] && grep -q "^install-toolchain: .deb cache $w/debs: 1 files\$" "$w/c.out" && ! grep -q '^install-toolchain: .deb cache' "$w/a.out"
say toolchain-deb-cache $? "rc=$rc $(cat "$w/c.apt" | cut -c1-200 | tr '\n' ';') $(grep 'deb cache' "$w/c.out")"

run d STUB_MISSING_PIN=1 AVANT_DEB_CACHE="$w/debs2"; rc=$?
[ $rc -eq 0 ] && [ "$(installs "$w/d.apt")" = 2 ] && [ "$(grep '^install ' "$w/d.apt" | grep -c -- "-o Dir::Cache::Archives=$w/debs2 ")" = 2 ] && [ -f "$w/debs2/gcc_15.2.0-5ubuntu1_amd64.deb" ]
say toolchain-deb-cache-snapshot $? "rc=$rc $(cat "$w/d.apt" | cut -c1-120 | tr '\n' ';')"
echo done
