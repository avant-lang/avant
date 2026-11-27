#!/bin/sh
# tools/build-re2c.sh on a stub download: a caller's RM, and a configure that
# fails or that exits 0 without a Makefile.
# Run by tests/cases/test_tools.av; by hand:
#
#   sh tests/tools/build-re2c.sh WORK
#
# WORK is a new scratch directory. The script is copied with its pinned
# checksum and URL replaced (the real one downloads), a stub `curl` copies a
# small tarball whose configure is a shell script, and stub `strip` and `ldd`
# leave the stub binary alone. Each check prints `ok: NAME` or
# `FAIL: NAME: why`, then `done`.
#   re2c-rm: with RM exported as a directory (configure and libtool run
#     `$RM -f ...`, and a failing one leaves no Makefile while exiting 0) the
#     build still works: the stub binary is installed and runs;
#   re2c-configure-failed: a configure that exits 1 says so and shows the end
#     of its log, status 1, and runs no make;
#   re2c-no-makefile: a configure that exits 0 and leaves no Makefile says so
#     and shows the end of its log (not make's `No targets specified`),
#     status 1.
set -u
[ $# -eq 1 ] || { echo "usage: sh tests/tools/build-re2c.sh WORK" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
w=$(realpath -m "$1")
mkdir -p "$w/bin" "$w/src/re2c-4.6" "$w/tmp"
say() { if [ "$2" = 0 ]; then echo "ok: $1"; else echo "FAIL: $1: $3"; fi; }

# The stub tarball: configure writes a Makefile whose `all` builds a script,
# after the removal command a real configure runs.
cat > "$w/src/re2c-4.6/configure" <<'STUB'
#!/bin/sh
echo "configure: checking for rm"
case ${STUB_MODE:-ok} in
  fail) echo "configure: error: no usable compiler (stub)"; exit 1 ;;
  nomakefile) echo "configure: warning: stopped early (stub)"; exit 0 ;;
esac
# libtool's removal command: the caller's RM when it is set
if ! ${RM:-rm} -f conftest.out > /dev/null 2>> config.err; then
  echo "configure: ${RM}: Is a directory"
  exit 0
fi
printf 'all:\n\tprintf "#!/bin/sh\\necho re2c stub\\n" > re2c; chmod +x re2c\n' > Makefile
STUB
chmod +x "$w/src/re2c-4.6/configure"
tar -C "$w/src" -cJf "$w/re2c.tar.xz" re2c-4.6
sum=$(sha256sum < "$w/re2c.tar.xz" | cut -c1-64)
sed "s/^RE2C_SHA256=.*/RE2C_SHA256=$sum/; s#^RE2C_URL=.*#RE2C_URL=stub://re2c#" "$root/tools/build-re2c.sh" > "$w/build-re2c.sh"
cat > "$w/bin/curl" <<STUB
#!/bin/sh
while [ \$# -gt 0 ]; do case \$1 in -o) o=\$2; shift ;; esac; shift; done
cp "$w/re2c.tar.xz" "\$o"
STUB
printf '#!/bin/sh\nexit 0\n' > "$w/bin/strip"
printf '#!/bin/sh\nexit 1\n' > "$w/bin/ldd"
chmod +x "$w/bin/curl" "$w/bin/strip" "$w/bin/ldd"
run() { # MODE [ENV...]: the build, its output in w/NAME.out
  m=$1; shift
  env PATH="$w/bin:$PATH" TMPDIR="$w/tmp" STUB_MODE="$m" "$@" sh "$w/build-re2c.sh" "$w/out/re2c-$m" < /dev/null > "$w/$m.out" 2>&1
}

mkdir -p "$w/rmdir"
run ok RM="$w/rmdir"; rc=$?
[ $rc -eq 0 ] && [ -x "$w/out/re2c-ok" ] && [ "$(tail -n 1 "$w/ok.out")" = 're2c stub' ]
say re2c-rm $? "rc=$rc $(tail -n 3 "$w/ok.out" | tr '\n' ';')"
run fail; rc=$?
grep -q '^build-re2c: configure failed; the end of its log:$' "$w/fail.out" && grep -q 'no usable compiler' "$w/fail.out" && [ $rc -eq 1 ] && ! grep -q 'No targets' "$w/fail.out" && [ ! -e "$w/out/re2c-fail" ]
say re2c-configure-failed $? "rc=$rc $(tail -n 3 "$w/fail.out" | tr '\n' ';')"
run nomakefile; rc=$?
grep -q '^build-re2c: configure left no Makefile; the end of its log:$' "$w/nomakefile.out" && grep -q 'stopped early' "$w/nomakefile.out" && [ $rc -eq 1 ] && ! grep -q 'No targets' "$w/nomakefile.out"
say re2c-no-makefile $? "rc=$rc $(tail -n 3 "$w/nomakefile.out" | tr '\n' ';')"
ls "$w/tmp" | grep -q . && echo "FAIL: re2c-litter: $(ls "$w/tmp" | tr '\n' ' ')"
echo done
