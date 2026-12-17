#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../../../runtime/third_party/lz4/lz4.h"
#include "../../../runtime/third_party/lz4/lz4frame.h"

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static uint8_t *gen_repetitive(size_t n) {
    const char *pat = "Avant LZ4 compression benchmark payload with repeated structure! 0123456789 ";
    size_t pl = strlen(pat);
    uint8_t *b = malloc(n);
    for (size_t i = 0; i < n; i++) b[i] = (uint8_t)pat[i % pl];
    return b;
}

static uint8_t *gen_json(size_t n) {
    uint8_t *b = malloc(n);
    size_t pos = 0;
    uint32_t s = 123456789u;
    int id = 1;
    while (pos < n) {
        s = s * 1664525u + 1013904223u;
        char line[256];
        int k = snprintf(line, sizeof(line),
            "{\"id\":%d,\"user\":\"user_%u\",\"active\":%s,\"score\":%u,\"region\":\"eu-central-1\",\"tags\":[\"fast\",\"safe\",\"native\"]}\n",
            id++, s & 1023u, (s & 1u) ? "true" : "false", (s >> 10) & 65535u);
        size_t take = (size_t)k;
        if (pos + take > n) take = n - pos;
        memcpy(b + pos, line, take);
        pos += take;
    }
    return b;
}

static uint8_t *gen_random(size_t n) {
    uint8_t *b = malloc(n);
    uint64_t s = 0x9e3779b97f4a7c15ULL;
    for (size_t i = 0; i < n; i++) {
        s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
        b[i] = (uint8_t)((s * 0x2545F4914F6CDD1DULL) >> 56);
    }
    return b;
}

static void bench_case(const char *name, const uint8_t *src, size_t n, int c_iters, int d_iters) {
    int bound = LZ4_compressBound((int)n);
    char *cmp = malloc((size_t)bound);
    char *dec = malloc(n);
    int clen = 0;

    double t0 = now_sec();
    for (int i = 0; i < c_iters; i++) {
        clen = LZ4_compress_default((const char *)src, cmp, (int)n, bound);
    }
    double tc = now_sec() - t0;

    int dlen = 0;
    double t1 = now_sec();
    for (int i = 0; i < d_iters; i++) {
        dlen = LZ4_decompress_safe(cmp, dec, clen, (int)n);
    }
    double td = now_sec() - t1;

    if (dlen != (int)n || memcmp(src, dec, n) != 0) {
        fprintf(stderr, "MISMATCH on %s!\n", name);
        exit(1);
    }
    double mb_c = ((double)n * c_iters) / (1024.0 * 1024.0);
    double mb_d = ((double)n * d_iters) / (1024.0 * 1024.0);
    printf("%-11s raw=%zu cmp=%d (%.1f%%)  comp=%.1f MB/s  decomp=%.1f MB/s\n",
           name, n, clen, 100.0 * clen / n, mb_c / tc, mb_d / td);

    /* Also frame roundtrip (1M) */
    LZ4F_preferences_t prefs;
    memset(&prefs, 0, sizeof(prefs));
    prefs.frameInfo.contentChecksumFlag = LZ4F_contentChecksumEnabled;
    prefs.frameInfo.contentSize = n;
    size_t fbound = LZ4F_compressFrameBound(n, &prefs);
    char *fcmp = malloc(fbound);
    size_t flen = LZ4F_compressFrame(fcmp, fbound, src, n, &prefs);
    LZ4F_dctx *dctx = NULL;
    LZ4F_createDecompressionContext(&dctx, LZ4F_VERSION);
    size_t dst_sz = n, src_sz = flen;
    size_t fret = LZ4F_decompress(dctx, dec, &dst_sz, fcmp, &src_sz, NULL);
    LZ4F_freeDecompressionContext(dctx);
    if (LZ4F_isError(fret) || fret != 0 || dst_sz != n || memcmp(src, dec, n) != 0) {
        fprintf(stderr, "FRAME MISMATCH on %s!\n", name);
        exit(1);
    }
    double tf0 = now_sec();
    for (int i = 0; i < c_iters; i++) {
        flen = LZ4F_compressFrame(fcmp, fbound, src, n, &prefs);
    }
    double tfc = now_sec() - tf0;
    printf("%-11s frame=%zu (%.1f%%)  fcomp=%.1f MB/s\n",
           name, flen, 100.0 * flen / n, mb_c / tfc);

    free(fcmp);
    free(cmp);
    free(dec);
}

int main(void) {
    size_t n = 256 * 1024;
    uint8_t *rep = gen_repetitive(n);
    uint8_t *js = gen_json(n);
    uint8_t *rnd = gen_random(n);
    bench_case("repetitive", rep, n, 400, 1500);
    bench_case("json-256k", js, n, 250, 1000);
    bench_case("random", rnd, n, 400, 1500);
    free(rep);
    free(js);
    free(rnd);
    return 0;
}
