/* std.digest / std.crypto runtime: CPUID path reporting (avant_digest_paths)
 * and constant-wipe HMAC-SHA256 / PBKDF2 helpers. CRC-32, SHA-256, XXH3, and
 * BLAKE3 themselves live in pure Avant (lib/std/digest.av). The object links
 * only into a program that imports std.digest or std.crypto
 * (pipeline.av fill_std_link). */
#include "avant_rt.h"
#include "avant_gc.h"

#include <stdint.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#define DIGEST_X86 1
#include <cpuid.h>
#include <immintrin.h>
#endif

/* 1 once chosen; bit 1 the PCLMULQDQ fold, bit 2 the SHA extensions. */
static int digest_paths;
static pthread_once_t digest_once = PTHREAD_ONCE_INIT;

static void digest_init_once(void) {
  int p = 1;
#if defined(DIGEST_X86)
  /* The suite's internal variable: the portable code alone, so the
   * suite checks it on a machine that has the fast paths. */
  int force_portable;
  pthread_mutex_lock(&avant_env_mu);
  {
    const char *portable = getenv("AVANT_DIGEST_PORTABLE");
    force_portable = portable && portable[0] == '1';
  }
  pthread_mutex_unlock(&avant_env_mu);
  if (!force_portable) {
    unsigned a = 0, b = 0, c = 0, d = 0;
    unsigned max = __get_cpuid_max(0, 0);
    int sse41 = 0;
    int ssse3 = 0;
    if (max >= 1 && __get_cpuid(1, &a, &b, &c, &d)) {
      sse41 = (c & bit_SSE4_1) != 0;
      ssse3 = (c & bit_SSSE3) != 0;
      if ((c & bit_PCLMUL) && sse41) {
        p |= 2;
      }
    }
    if (max >= 7 && __get_cpuid_count(7, 0, &a, &b, &c, &d)) {
      if ((b & bit_SHA) && sse41 && ssse3) {
        p |= 4;
      }
    }
  }
#endif
  __atomic_store_n(&digest_paths, p, __ATOMIC_RELEASE);
}

static int digest_cpu(void) {
  int p = __atomic_load_n(&digest_paths, __ATOMIC_ACQUIRE);
  if (p != 0) {
    return p;
  }
  pthread_once(&digest_once, digest_init_once);
  return __atomic_load_n(&digest_paths, __ATOMIC_ACQUIRE);
}

/* The paths std.digest takes on this CPU, as digest_cpu chose them: bit 1
 * CRC-32's PCLMULQDQ fold, bit 2 SHA-256's SHA extensions (0 for the
 * portable code alone). Internal: the suite and CI's CPU report read it,
 * so they say what the runtime runs rather than what the CPU could. */
avant_int avant_digest_paths(void) {
  return digest_cpu() & 6;
}

/* ---- SHA-256 (internal helper for HMAC-SHA256 / std.crypto) */

static const uint32_t sha_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

/* FIPS 180-4's compression function over n / 64 blocks, the schedule
 * rolled in 16 words. */
static void sha256_blocks_c(uint32_t st[8], const uint8_t *p, size_t n) {
  while (n >= 64) {
    uint32_t w[16];
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3], e = st[4], f = st[5], g = st[6], h = st[7];
    int i;
    for (i = 0; i < 64; i++) {
      uint32_t wi;
      if (i < 16) {
        wi = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | (uint32_t)p[4 * i + 3];
      } else {
        uint32_t w15 = w[(i - 15) & 15];
        uint32_t w2 = w[(i - 2) & 15];
        uint32_t s0 = ROR(w15, 7) ^ ROR(w15, 18) ^ (w15 >> 3);
        uint32_t s1 = ROR(w2, 17) ^ ROR(w2, 19) ^ (w2 >> 10);
        wi = w[i & 15] + s0 + w[(i - 7) & 15] + s1;
      }
      w[i & 15] = wi;
      {
        uint32_t S1 = ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + sha_k[i] + wi;
        uint32_t S0 = ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
      }
    }
    st[0] += a;
    st[1] += b;
    st[2] += c;
    st[3] += d;
    st[4] += e;
    st[5] += f;
    st[6] += g;
    st[7] += h;
    p += 64;
    n -= 64;
  }
}

static void crypto_wipe(void *ptr, size_t n) {
  volatile uint8_t *p = (volatile uint8_t *)ptr;
  size_t i;
  for (i = 0; i < n; i++) {
    p[i] = 0;
  }
}

/* SHA-256 of an optional 64-byte prefix block followed by p[0..n]. */
static void sha256_of_parts(const uint8_t *prefix64, const uint8_t *p, size_t n, uint8_t out[32]) {
  uint32_t st[8] = {
      0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
      0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
  };
  uint8_t block[128];
  size_t whole = n & ~(size_t)63;
  size_t rest = n - whole;
  size_t tail;
  uint64_t total = (uint64_t)n + (prefix64 ? 64u : 0u);
  uint64_t bits = total * 8u;
  int i;
  if (prefix64) {
    sha256_blocks_c(st, prefix64, 64);
  }
  if (whole > 0) {
    sha256_blocks_c(st, p, whole);
  }
  memset(block, 0, sizeof(block));
  if (rest > 0) {
    memcpy(block, p + whole, rest);
  }
  block[rest] = 0x80;
  tail = rest < 56 ? 64 : 128;
  for (i = 0; i < 8; i++) {
    block[tail - 1 - i] = (uint8_t)(bits >> (8 * i));
  }
  sha256_blocks_c(st, block, tail);
  for (i = 0; i < 8; i++) {
    out[4 * i] = (uint8_t)(st[i] >> 24);
    out[4 * i + 1] = (uint8_t)(st[i] >> 16);
    out[4 * i + 2] = (uint8_t)(st[i] >> 8);
    out[4 * i + 3] = (uint8_t)st[i];
  }
}

/* RFC 2104 HMAC-SHA256 of data under key, 32 bytes into out. */
static void hmac_sha256_of(const char *key, const char *data, uint8_t out[32]) {
  uint8_t kblock[64];
  uint8_t ipad[64];
  uint8_t opad[64];
  uint8_t inner[32];
  size_t kn = 0;
  size_t dn = 0;
  const uint8_t *kp = (const uint8_t *)avant_str_bytes(key, &kn);
  const uint8_t *dp = (const uint8_t *)avant_str_bytes(data, &dn);
  int i;
  memset(kblock, 0, sizeof(kblock));
  if (kn > 64) {
    sha256_of_parts(NULL, kp, kn, kblock);
  } else if (kn > 0) {
    memcpy(kblock, kp, kn);
  }
  for (i = 0; i < 64; i++) {
    ipad[i] = kblock[i] ^ 0x36u;
    opad[i] = kblock[i] ^ 0x5cu;
  }
  sha256_of_parts(ipad, dp, dn, inner);
  sha256_of_parts(opad, inner, 32, out);
  crypto_wipe(kblock, sizeof(kblock));
  crypto_wipe(ipad, sizeof(ipad));
  crypto_wipe(opad, sizeof(opad));
  crypto_wipe(inner, sizeof(inner));
}

/* crypto.hmac_sha256(key, data): 32-byte MAC. */
char *avant_crypto_hmac_sha256(const char *key, const char *data) {
  uint8_t d[32];
  char *out;
  hmac_sha256_of(key, data, d);
  /* gc-lint: holds nothing (MAC is in a C local; inputs are not read
   * after the allocation). */
  out = avant_str_alloc(32);
  memcpy(out, d, 32);
  out[32] = 0;
  avant_str_tag(out);
  crypto_wipe(d, sizeof(d));
  return out;
}

/* crypto.hmac_sha256_hex(key, data): 64 lower-case hex digits. */
char *avant_crypto_hmac_sha256_hex(const char *key, const char *data) {
  static const char HEX[] = "0123456789abcdef";
  uint8_t d[32];
  char *out;
  int i;
  hmac_sha256_of(key, data, d);
  /* gc-lint: holds nothing (as above). */
  out = avant_str_alloc(64);
  for (i = 0; i < 32; i++) {
    out[2 * i] = HEX[d[i] >> 4];
    out[2 * i + 1] = HEX[d[i] & 15];
  }
  out[64] = 0;
  avant_str_tag(out);
  crypto_wipe(d, sizeof(d));
  return out;
}

/* crypto.constant_time_eq(a, b): 1 when equal, 0 otherwise; compares
 * every byte without early exit when lengths match. */
uint8_t avant_crypto_constant_time_eq(const char *a, const char *b) {
  size_t na = 0;
  size_t nb = 0;
  const uint8_t *pa = (const uint8_t *)avant_str_bytes(a, &na);
  const uint8_t *pb = (const uint8_t *)avant_str_bytes(b, &nb);
  volatile uint8_t diff = 0;
  size_t i;
  if (na != nb) {
    return 0;
  }
  for (i = 0; i < na; i++) {
    diff = (uint8_t)(diff | (uint8_t)(pa[i] ^ pb[i]));
  }
  return diff == 0 ? 1 : 0;
}

/* RFC 2898 PBKDF2-HMAC-SHA256: derives dk_len bytes into a new Bytes object.
 * Caller validates iterations >= 1 and 1 <= dk_len <= 1048576. */
/* gc-lint: holds nothing (derived key is in C heap memory; no heap ref across alloc). */
char *avant_crypto_pbkdf2_hmac_sha256(const char *password, const char *salt, avant_int iterations, avant_int dk_len) {
  size_t pn = 0;
  size_t sn = 0;
  const uint8_t *pp = (const uint8_t *)avant_str_bytes(password, &pn);
  const uint8_t *sp = (const uint8_t *)avant_str_bytes(salt, &sn);
  if (iterations < 1 || dk_len < 1 || dk_len > 1048576) {
    return avant_str_empty();
  }
  uint8_t kblock[64];
  uint8_t ipad[64];
  uint8_t opad[64];
  memset(kblock, 0, sizeof(kblock));
  if (pn > 64) {
    sha256_of_parts(NULL, pp, pn, kblock);
  } else if (pn > 0) {
    memcpy(kblock, pp, pn);
  }
  for (int i = 0; i < 64; i++) {
    ipad[i] = kblock[i] ^ 0x36u;
    opad[i] = kblock[i] ^ 0x5cu;
  }
  uint8_t *salt_blk = (uint8_t *)malloc(sn + 4);
  uint8_t *dk = (uint8_t *)malloc((size_t)dk_len);
  if (!salt_blk || !dk) {
    free(salt_blk);
    free(dk);
    crypto_wipe(kblock, sizeof(kblock));
    crypto_wipe(ipad, sizeof(ipad));
    crypto_wipe(opad, sizeof(opad));
    avant_trap_text("out of memory in pbkdf2_hmac_sha256");
  }
  if (sn > 0) {
    memcpy(salt_blk, sp, sn);
  }
  avant_gc_native_begin();
  uint32_t blocks = (uint32_t)(((size_t)dk_len + 31u) / 32u);
  size_t pos = 0;
  for (uint32_t b = 1; b <= blocks; b++) {
    uint8_t u[32];
    uint8_t t[32];
    uint8_t inner[32];
    salt_blk[sn + 0] = (uint8_t)(b >> 24);
    salt_blk[sn + 1] = (uint8_t)((b >> 16) & 0xffu);
    salt_blk[sn + 2] = (uint8_t)((b >> 8) & 0xffu);
    salt_blk[sn + 3] = (uint8_t)(b & 0xffu);
    sha256_of_parts(ipad, salt_blk, sn + 4, inner);
    sha256_of_parts(opad, inner, 32, u);
    memcpy(t, u, 32);
    for (avant_int it = 1; it < iterations; it++) {
      sha256_of_parts(ipad, u, 32, inner);
      sha256_of_parts(opad, inner, 32, u);
      for (int j = 0; j < 32; j++) {
        t[j] ^= u[j];
      }
    }
    size_t take = (size_t)dk_len - pos;
    if (take > 32) {
      take = 32;
    }
    memcpy(dk + pos, t, take);
    pos += take;
    crypto_wipe(u, sizeof(u));
    crypto_wipe(t, sizeof(t));
    crypto_wipe(inner, sizeof(inner));
  }
  avant_gc_native_end();
  char *out = avant_str_alloc((size_t)dk_len);
  memcpy(out, dk, (size_t)dk_len);
  out[dk_len] = 0;
  avant_str_tag(out);
  crypto_wipe(salt_blk, sn + 4);
  crypto_wipe(dk, (size_t)dk_len);
  free(salt_blk);
  free(dk);
  crypto_wipe(kblock, sizeof(kblock));
  crypto_wipe(ipad, sizeof(ipad));
  crypto_wipe(opad, sizeof(opad));
  return out;
}

/* ---- SHA-1 + HMAC-SHA1 (FIPS 180-4 / RFC 2104, zero OpenSSL dependency) */

#define ROL32(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

#if defined(DIGEST_X86)
__attribute__((target("sha,ssse3,sse4.1")))
static void sha1_blocks_ni(uint32_t st[5], const uint8_t *p, size_t n) {
  const __m128i shuf = _mm_set_epi64x(0x0001020304050607LL, 0x08090a0b0c0d0e0fLL);
  __m128i abcd = _mm_set_epi32((int)st[0], (int)st[1], (int)st[2], (int)st[3]);
  __m128i e0 = _mm_set_epi32((int)st[4], 0, 0, 0);

  while (n >= 64) {
    __m128i abcd_save = abcd;
    __m128i e0_save = e0;

    __m128i msg0 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(p + 0)), shuf);
    e0 = _mm_add_epi32(e0, msg0);
    __m128i e1 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e0, 0);

    __m128i msg1 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(p + 16)), shuf);
    e1 = _mm_sha1nexte_epu32(e1, msg1);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 0);
    msg0 = _mm_sha1msg1_epu32(msg0, msg1);

    __m128i msg2 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(p + 32)), shuf);
    e0 = _mm_sha1nexte_epu32(e0, msg2);
    e1 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e0, 0);
    msg1 = _mm_sha1msg1_epu32(msg1, msg2);
    msg0 = _mm_xor_si128(msg0, msg2);

    __m128i msg3 = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(p + 48)), shuf);
    e1 = _mm_sha1nexte_epu32(e1, msg3);
    e0 = abcd;
    msg0 = _mm_sha1msg2_epu32(msg0, msg3);
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 0);
    msg2 = _mm_sha1msg1_epu32(msg2, msg3);
    msg1 = _mm_xor_si128(msg1, msg3);

#define SHA1_NI_STEP(mA, mB, mC, mD, ea, eb, imm) \
  do { \
    ea = _mm_sha1nexte_epu32(ea, mA); \
    eb = abcd; \
    mB = _mm_sha1msg2_epu32(mB, mA); \
    abcd = _mm_sha1rnds4_epu32(abcd, ea, (imm)); \
    mD = _mm_sha1msg1_epu32(mD, mA); \
    mC = _mm_xor_si128(mC, mA); \
  } while (0)

    SHA1_NI_STEP(msg0, msg1, msg2, msg3, e0, e1, 0);
    SHA1_NI_STEP(msg1, msg2, msg3, msg0, e1, e0, 1);
    SHA1_NI_STEP(msg2, msg3, msg0, msg1, e0, e1, 1);
    SHA1_NI_STEP(msg3, msg0, msg1, msg2, e1, e0, 1);
    SHA1_NI_STEP(msg0, msg1, msg2, msg3, e0, e1, 1);
    SHA1_NI_STEP(msg1, msg2, msg3, msg0, e1, e0, 1);
    SHA1_NI_STEP(msg2, msg3, msg0, msg1, e0, e1, 2);
    SHA1_NI_STEP(msg3, msg0, msg1, msg2, e1, e0, 2);
    SHA1_NI_STEP(msg0, msg1, msg2, msg3, e0, e1, 2);
    SHA1_NI_STEP(msg1, msg2, msg3, msg0, e1, e0, 2);
    SHA1_NI_STEP(msg2, msg3, msg0, msg1, e0, e1, 2);
    SHA1_NI_STEP(msg3, msg0, msg1, msg2, e1, e0, 3);
    SHA1_NI_STEP(msg0, msg1, msg2, msg3, e0, e1, 3);

    e1 = _mm_sha1nexte_epu32(e1, msg1);
    e0 = abcd;
    msg2 = _mm_sha1msg2_epu32(msg2, msg1);
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 3);
    msg3 = _mm_xor_si128(msg3, msg1);

    e0 = _mm_sha1nexte_epu32(e0, msg2);
    e1 = abcd;
    msg3 = _mm_sha1msg2_epu32(msg3, msg2);
    abcd = _mm_sha1rnds4_epu32(abcd, e0, 3);

    e1 = _mm_sha1nexte_epu32(e1, msg3);
    e0 = abcd;
    abcd = _mm_sha1rnds4_epu32(abcd, e1, 3);

#undef SHA1_NI_STEP

    e0 = _mm_sha1nexte_epu32(e0, e0_save);
    abcd = _mm_add_epi32(abcd, abcd_save);
    p += 64;
    n -= 64;
  }

  uint32_t tmp[4];
  _mm_storeu_si128((__m128i *)tmp, abcd);
  st[0] = tmp[3];
  st[1] = tmp[2];
  st[2] = tmp[1];
  st[3] = tmp[0];
  st[4] = (uint32_t)_mm_extract_epi32(e0, 3);
  crypto_wipe(tmp, sizeof(tmp));
}
#endif

static void sha1_blocks_c(uint32_t st[5], const uint8_t *p, size_t n) {
#if defined(DIGEST_X86)
  if ((digest_cpu() & 4) != 0) {
    sha1_blocks_ni(st, p, n);
    return;
  }
#endif
  uint32_t w[16];
  while (n >= 64) {
    for (int i = 0; i < 16; i++) {
      w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) |
             ((uint32_t)p[4 * i + 2] << 8) | (uint32_t)p[4 * i + 3];
    }
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3], e = st[4];

#define SHA1_W(i) \
  (w[(i) & 15] = ROL32(w[((i) + 13) & 15] ^ w[((i) + 8) & 15] ^ w[((i) + 2) & 15] ^ w[(i) & 15], 1))
#define SHA1_R0(v, wv, x, y, z, i) \
  do { z += (((wv) & ((x) ^ (y))) ^ (y)) + w[(i)] + 0x5a827999u + ROL32((v), 5); (wv) = ROL32((wv), 30); } while (0)
#define SHA1_R1(v, wv, x, y, z, i) \
  do { z += (((wv) & ((x) ^ (y))) ^ (y)) + SHA1_W(i) + 0x5a827999u + ROL32((v), 5); (wv) = ROL32((wv), 30); } while (0)
#define SHA1_R2(v, wv, x, y, z, i) \
  do { z += ((wv) ^ (x) ^ (y)) + SHA1_W(i) + 0x6ed9eba1u + ROL32((v), 5); (wv) = ROL32((wv), 30); } while (0)
#define SHA1_R3(v, wv, x, y, z, i) \
  do { z += ((((wv) | (x)) & (y)) | ((wv) & (x))) + SHA1_W(i) + 0x8f1bbcdcu + ROL32((v), 5); (wv) = ROL32((wv), 30); } while (0)
#define SHA1_R4(v, wv, x, y, z, i) \
  do { z += ((wv) ^ (x) ^ (y)) + SHA1_W(i) + 0xca62c1d6u + ROL32((v), 5); (wv) = ROL32((wv), 30); } while (0)

    SHA1_R0(a, b, c, d, e, 0);  SHA1_R0(e, a, b, c, d, 1);  SHA1_R0(d, e, a, b, c, 2);  SHA1_R0(c, d, e, a, b, 3);
    SHA1_R0(b, c, d, e, a, 4);  SHA1_R0(a, b, c, d, e, 5);  SHA1_R0(e, a, b, c, d, 6);  SHA1_R0(d, e, a, b, c, 7);
    SHA1_R0(c, d, e, a, b, 8);  SHA1_R0(b, c, d, e, a, 9);  SHA1_R0(a, b, c, d, e, 10); SHA1_R0(e, a, b, c, d, 11);
    SHA1_R0(d, e, a, b, c, 12); SHA1_R0(c, d, e, a, b, 13); SHA1_R0(b, c, d, e, a, 14); SHA1_R0(a, b, c, d, e, 15);
    SHA1_R1(e, a, b, c, d, 16); SHA1_R1(d, e, a, b, c, 17); SHA1_R1(c, d, e, a, b, 18); SHA1_R1(b, c, d, e, a, 19);

    SHA1_R2(a, b, c, d, e, 20); SHA1_R2(e, a, b, c, d, 21); SHA1_R2(d, e, a, b, c, 22); SHA1_R2(c, d, e, a, b, 23);
    SHA1_R2(b, c, d, e, a, 24); SHA1_R2(a, b, c, d, e, 25); SHA1_R2(e, a, b, c, d, 26); SHA1_R2(d, e, a, b, c, 27);
    SHA1_R2(c, d, e, a, b, 28); SHA1_R2(b, c, d, e, a, 29); SHA1_R2(a, b, c, d, e, 30); SHA1_R2(e, a, b, c, d, 31);
    SHA1_R2(d, e, a, b, c, 32); SHA1_R2(c, d, e, a, b, 33); SHA1_R2(b, c, d, e, a, 34); SHA1_R2(a, b, c, d, e, 35);
    SHA1_R2(e, a, b, c, d, 36); SHA1_R2(d, e, a, b, c, 37); SHA1_R2(c, d, e, a, b, 38); SHA1_R2(b, c, d, e, a, 39);

    SHA1_R3(a, b, c, d, e, 40); SHA1_R3(e, a, b, c, d, 41); SHA1_R3(d, e, a, b, c, 42); SHA1_R3(c, d, e, a, b, 43);
    SHA1_R3(b, c, d, e, a, 44); SHA1_R3(a, b, c, d, e, 45); SHA1_R3(e, a, b, c, d, 46); SHA1_R3(d, e, a, b, c, 47);
    SHA1_R3(c, d, e, a, b, 48); SHA1_R3(b, c, d, e, a, 49); SHA1_R3(a, b, c, d, e, 50); SHA1_R3(e, a, b, c, d, 51);
    SHA1_R3(d, e, a, b, c, 52); SHA1_R3(c, d, e, a, b, 53); SHA1_R3(b, c, d, e, a, 54); SHA1_R3(a, b, c, d, e, 55);
    SHA1_R3(e, a, b, c, d, 56); SHA1_R3(d, e, a, b, c, 57); SHA1_R3(c, d, e, a, b, 58); SHA1_R3(b, c, d, e, a, 59);

    SHA1_R4(a, b, c, d, e, 60); SHA1_R4(e, a, b, c, d, 61); SHA1_R4(d, e, a, b, c, 62); SHA1_R4(c, d, e, a, b, 63);
    SHA1_R4(b, c, d, e, a, 64); SHA1_R4(a, b, c, d, e, 65); SHA1_R4(e, a, b, c, d, 66); SHA1_R4(d, e, a, b, c, 67);
    SHA1_R4(c, d, e, a, b, 68); SHA1_R4(b, c, d, e, a, 69); SHA1_R4(a, b, c, d, e, 70); SHA1_R4(e, a, b, c, d, 71);
    SHA1_R4(d, e, a, b, c, 72); SHA1_R4(c, d, e, a, b, 73); SHA1_R4(b, c, d, e, a, 74); SHA1_R4(a, b, c, d, e, 75);
    SHA1_R4(e, a, b, c, d, 76); SHA1_R4(d, e, a, b, c, 77); SHA1_R4(c, d, e, a, b, 78); SHA1_R4(b, c, d, e, a, 79);

#undef SHA1_W
#undef SHA1_R0
#undef SHA1_R1
#undef SHA1_R2
#undef SHA1_R3
#undef SHA1_R4

    st[0] += a;
    st[1] += b;
    st[2] += c;
    st[3] += d;
    st[4] += e;
    p += 64;
    n -= 64;
  }
  crypto_wipe(w, sizeof(w));
}

static void sha1_of_parts(const uint8_t *prefix64, const uint8_t *p, size_t n, uint8_t out[20]) {
  uint32_t st[5] = {
      0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u,
  };
  uint8_t block[128];
  size_t whole = n & ~(size_t)63;
  size_t rest = n - whole;
  uint64_t total = (uint64_t)n + (prefix64 ? 64u : 0u);
  uint64_t bits = total * 8u;
  if (prefix64) {
    sha1_blocks_c(st, prefix64, 64);
  }
  if (whole > 0) {
    sha1_blocks_c(st, p, whole);
  }
  memset(block, 0, sizeof(block));
  if (rest > 0) {
    memcpy(block, p + whole, rest);
  }
  block[rest] = 0x80;
  size_t tail = rest < 56 ? 64 : 128;
  for (int i = 0; i < 8; i++) {
    block[tail - 1 - i] = (uint8_t)(bits >> (8 * i));
  }
  sha1_blocks_c(st, block, tail);
  for (int i = 0; i < 5; i++) {
    out[4 * i] = (uint8_t)(st[i] >> 24);
    out[4 * i + 1] = (uint8_t)(st[i] >> 16);
    out[4 * i + 2] = (uint8_t)(st[i] >> 8);
    out[4 * i + 3] = (uint8_t)st[i];
  }
  crypto_wipe(st, sizeof(st));
  crypto_wipe(block, sizeof(block));
}

/* gc-lint: holds nothing (digest is in C stack local; input not read after alloc). */
char *avant_digest_sha1(const char *data) {
  size_t dn = 0;
  const uint8_t *dp = (const uint8_t *)avant_str_bytes(data, &dn);
  uint8_t d[20];
  sha1_of_parts(NULL, dp, dn, d);
  char *out = avant_str_alloc(20);
  memcpy(out, d, 20);
  out[20] = 0;
  avant_str_tag(out);
  crypto_wipe(d, sizeof(d));
  return out;
}

/* gc-lint: holds nothing (as above). */
char *avant_digest_sha1_hex(const char *data) {
  static const char HEX[] = "0123456789abcdef";
  size_t dn = 0;
  const uint8_t *dp = (const uint8_t *)avant_str_bytes(data, &dn);
  uint8_t d[20];
  sha1_of_parts(NULL, dp, dn, d);
  char *out = avant_str_alloc(40);
  for (int i = 0; i < 20; i++) {
    out[2 * i] = HEX[d[i] >> 4];
    out[2 * i + 1] = HEX[d[i] & 15];
  }
  out[40] = 0;
  avant_str_tag(out);
  crypto_wipe(d, sizeof(d));
  return out;
}

static void hmac_sha1_of(const char *key, const char *data, uint8_t out[20]) {
  uint8_t kblock[64];
  uint8_t ipad[64];
  uint8_t opad[64];
  uint8_t inner[20];
  size_t kn = 0, dn = 0;
  const uint8_t *kp = (const uint8_t *)avant_str_bytes(key, &kn);
  const uint8_t *dp = (const uint8_t *)avant_str_bytes(data, &dn);
  memset(kblock, 0, sizeof(kblock));
  if (kn > 64) {
    sha1_of_parts(NULL, kp, kn, kblock);
  } else if (kn > 0) {
    memcpy(kblock, kp, kn);
  }
  for (int i = 0; i < 64; i++) {
    ipad[i] = kblock[i] ^ 0x36u;
    opad[i] = kblock[i] ^ 0x5cu;
  }
  sha1_of_parts(ipad, dp, dn, inner);
  sha1_of_parts(opad, inner, 20, out);
  crypto_wipe(kblock, sizeof(kblock));
  crypto_wipe(ipad, sizeof(ipad));
  crypto_wipe(opad, sizeof(opad));
  crypto_wipe(inner, sizeof(inner));
}

/* gc-lint: holds nothing (MAC is in C stack local; inputs not read after alloc). */
char *avant_crypto_hmac_sha1(const char *key, const char *data) {
  uint8_t d[20];
  hmac_sha1_of(key, data, d);
  char *out = avant_str_alloc(20);
  memcpy(out, d, 20);
  out[20] = 0;
  avant_str_tag(out);
  crypto_wipe(d, sizeof(d));
  return out;
}

/* gc-lint: holds nothing (as above). */
char *avant_crypto_hmac_sha1_hex(const char *key, const char *data) {
  static const char HEX[] = "0123456789abcdef";
  uint8_t d[20];
  hmac_sha1_of(key, data, d);
  char *out = avant_str_alloc(40);
  for (int i = 0; i < 20; i++) {
    out[2 * i] = HEX[d[i] >> 4];
    out[2 * i + 1] = HEX[d[i] & 15];
  }
  out[40] = 0;
  avant_str_tag(out);
  crypto_wipe(d, sizeof(d));
  return out;
}


