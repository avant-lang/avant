# The build image of the HTTP fuzz targets: OSS-Fuzz's base builder (its
# clang, libFuzzer and sanitizers) on Ubuntu 24.04, pinned by digest, with
# this checkout: the runtime needs a C library newer than the 20.04 image's
# (its tcp_info has no tcpi_bytes_acked).
FROM gcr.io/oss-fuzz-base/base-builder@sha256:1c238f3cfca1de29105feb73a2e6ebf367063445456c779ad377ae85a44c0813
RUN apt-get update && apt-get install -y --no-install-recommends make zip && rm -rf /var/lib/apt/lists/*
COPY . $SRC/avant
WORKDIR $SRC/avant
COPY .clusterfuzzlite/build.sh $SRC/
