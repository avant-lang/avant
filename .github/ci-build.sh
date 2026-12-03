#!/bin/bash
# The build every instrument job starts from, in one step: what the seed
# job does before its suite, the same commands in the same order. The
# runtime's objects (runtime/build.sh), the pinned static re2c timed as the
# runner's speed reference (.github/runner-speed.sh, into bin/re2c), the
# published seed AVANT_SEED_VERSION checked by AVANT_SEED_SHA256 and
# unpacked as bin/VERSION, B and C' built by tools/letters.sh, hello run on
# C', and the CPU paths this runner's tests take (.github/cpu-paths.sh).
# The toolchain (.github/install-toolchain.sh) and LLVM (the job's cache and
# tools/install-llvm.sh) come before it, as in the seed job.
#
#   bash .github/ci-build.sh
#
# Each part prints a ::group:: line on GitHub, so its log folds by part.
set -euo pipefail
: "${AVANT_SEED_VERSION:?the seed's version}" "${AVANT_SEED_SHA256:?the seed's sha256}"
part() { echo "::group::$1"; }
end() { echo "::endgroup::"; }

part "Toolchain versions"
echo "llvm: $("$LLVM_CONFIG" --version) ($LLVM_CONFIG)"
echo "cc (link, compiler glue): $(cc --version | head -n 1)"
echo "runtime cc: $(sh runtime/build.sh --cc) ($("$(sh runtime/build.sh --cc)" --version | head -n 1))"
end

part "Build runtime objects"
sh runtime/build.sh
end

part "Build the bundled re2c"
if [ -x bin/re2c ]; then
  sh .github/runner-env.sh
  echo "re2c: restored from cache (bin/re2c)"
else
  sh .github/runner-speed.sh bin/re2c
fi
end

part "Download the $AVANT_SEED_VERSION compiler"
curl -fsSL --retry 5 --retry-all-errors --retry-max-time 300 -o /tmp/avant-seed.tar.gz \
  "https://github.com/avant-lang/avant/releases/download/${AVANT_SEED_VERSION}/avant-linux-x86_64.tar.gz"
echo "${AVANT_SEED_SHA256}  /tmp/avant-seed.tar.gz" | sha256sum -c -
# Unpacked inside the checkout, as a developer's bin/vX: a seed started from
# under the working directory links this tree's runtime.
tar -C /tmp -xzf /tmp/avant-seed.tar.gz
mkdir -p bin
rm -rf "bin/${AVANT_SEED_VERSION}"
mv /tmp/avant-linux-x86_64 "bin/${AVANT_SEED_VERSION}"
rm -f /tmp/avant-seed.tar.gz
test -x "bin/${AVANT_SEED_VERSION}/avant"
end

part "Seed → B → C'"
LETTERS_SEED="bin/${AVANT_SEED_VERSION}" sh tools/letters.sh b c-llvm
./bin/avant-c-llvm run examples/hello.av
end

part "CPU paths"
sh .github/cpu-paths.sh bin/avant-c-llvm
end
