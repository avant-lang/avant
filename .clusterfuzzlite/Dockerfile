# The build image of the HTTP fuzz targets: OSS-Fuzz's base builder (its
# clang, libFuzzer and sanitizers), pinned by digest, with this checkout.
FROM gcr.io/oss-fuzz-base/base-builder@sha256:036f688603a7b11d4128d130af99beb83f492b791ff874d8567982e6e6b01601
RUN apt-get update && apt-get install -y --no-install-recommends make zip && rm -rf /var/lib/apt/lists/*
COPY . $SRC/avant
WORKDIR $SRC/avant
COPY .clusterfuzzlite/build.sh $SRC/
