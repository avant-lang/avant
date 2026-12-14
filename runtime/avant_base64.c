#include "avant_rt.h"
#include "avant_gc.h"

#define BASE64_STATIC_DEFINE
#include "libbase64.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__x86_64__)
#include <cpuid.h>
#endif

/* The codec. By default the library picks one by CPUID on its first use
 * (flags 0). The suite's internal variable AVANT_BASE64_CODEC names one to
 * force instead (plain, ssse3, sse41, sse42, avx, avx2: the library's
 * BASE64_FORCE_* flags), so the suite runs every codec this machine can
 * run on the same inputs and compares them. avx512 is no name: the runtime
 * builds the library without its AVX-512 codec (runtime/build.sh gives it
 * no AVX-512 flags), whose forced form would then encode nothing. A name it
 * does not know stops the program: a misspelt variable that silently meant
 * the library's own choice would compare that choice with itself. Forcing a
 * codec the CPU lacks ends in an illegal instruction; the suite forces only
 * those the CPU has. */
static const char *const b64_names[] = {"plain", "ssse3", "sse41", "sse42", "avx", "avx2"};
static const int b64_force[] = {BASE64_FORCE_PLAIN, BASE64_FORCE_SSSE3, BASE64_FORCE_SSE41,
                                BASE64_FORCE_SSE42, BASE64_FORCE_AVX, BASE64_FORCE_AVX2};
/* -1 until read; then the forced codec's index, or 6 for the library's choice. */
static int b64_forced = -1;
static pthread_once_t b64_once = PTHREAD_ONCE_INIT;

static void b64_init_once(void) {
  int k = 6;
  char bad[64];
  bad[0] = 0;
  pthread_mutex_lock(&avant_env_mu);
  {
    const char *v = getenv("AVANT_BASE64_CODEC");
    if (v && v[0]) {
      int i;
      k = -1;
      for (i = 0; i < 6; i++) {
        if (strcmp(v, b64_names[i]) == 0) {
          k = i;
        }
      }
      if (k < 0) {
        snprintf(bad, sizeof bad, "%s", v);
      }
    }
  }
  pthread_mutex_unlock(&avant_env_mu);
  if (k < 0) {
    fprintf(stderr, "avant runtime: AVANT_BASE64_CODEC=%s names no codec this runtime builds (plain, ssse3, sse41, sse42, avx, avx2)\n", bad);
    exit(2);
  }
  /* Warm up libbase64's global codec dispatch table once under pthread_once
   * so concurrent encode/decode calls only perform read-only loads. */
  struct base64_state st;
  base64_stream_encode_init(&st, k < 6 ? b64_force[k] : 0);
  __atomic_store_n(&b64_forced, k, __ATOMIC_RELEASE);
}

static int b64_codec_forced(void) {
  int k = __atomic_load_n(&b64_forced, __ATOMIC_ACQUIRE);
  if (k >= 0) {
    return k;
  }
  pthread_once(&b64_once, b64_init_once);
  return __atomic_load_n(&b64_forced, __ATOMIC_ACQUIRE);
}

/* Ensures libbase64's codec is initialized once; returns 0 so libbase64
 * never rewrites its global codec struct on subsequent calls. */
static int b64_flags(void) {
  (void)b64_codec_forced();
  return 0;
}

/* The codec the calls use, as an index of b64_names: the forced one, else
 * the one the library picks, by the same CPUID tests as its
 * codec_choose_x86 for the codecs the runtime builds (AVX2, then AVX, each
 * when the OS saves the YMM state, then SSE4.2, SSE4.1, SSSE3, else plain).
 * Internal: CI prints it, and the suite reads it. */
avant_int avant_base64_codec(void) {
  int k = b64_codec_forced();
  if (k < 6) {
    return k;
  }
#if defined(__x86_64__)
  {
    unsigned a = 0, b = 0, c = 0, d = 0;
    unsigned max = __get_cpuid_max(0, 0);
    if (max >= 1) {
      __cpuid_count(1, 0, a, b, c, d);
      if (c & (1u << 27)) {
        unsigned lo, hi;
        __asm__ __volatile__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
        (void)hi;
        if ((lo & 6) == 6) {
          if (max >= 7) {
            unsigned c1 = c;
            __cpuid_count(7, 0, a, b, c, d);
            if (b & (1u << 5)) {
              return 5;
            }
            c = c1;
          }
          if (c & (1u << 28)) {
            return 4;
          }
        }
      }
      __cpuid(1, a, b, c, d);
      if (c & (1u << 20)) {
        return 3;
      }
      if (c & (1u << 19)) {
        return 2;
      }
      if (c & (1u << 9)) {
        return 1;
      }
    }
  }
#endif
  return 0;
}

/* 0 ok, 1 invalid base64, 2 any other failure. Thread-local so a
 * returning call can hand back the bytes and the status separately. */
static __thread int32_t g_base64_status;

static void set_status(int32_t code) {
  g_base64_status = code;
}

avant_int avant_base64_take_status(void) {
  int32_t code = g_base64_status;
  g_base64_status = 0;
  return code;
}

static size_t encoded_len(size_t n) {
  return ((n + 2) / 3) * 4;
}

static size_t decoded_len(const unsigned char *p, size_t n) {
  size_t out_n = (n / 4) * 3;
  if (out_n > 0 && n > 0 && p[n - 1] == '=') {
    out_n -= 1;
  }
  if (out_n > 0 && n > 1 && p[n - 2] == '=') {
    out_n -= 1;
  }
  return out_n;
}

static int b64_std_val(unsigned char c) {
  if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
  if (c >= 'a' && c <= 'z') return (int)(c - 'a') + 26;
  if (c >= '0' && c <= '9') return (int)(c - '0') + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

/* Decodes into out, which holds cap bytes. Returns 1 and sets *wrote on
 * success. Input whose length is not a multiple of four is invalid. */
static int decode_write(char *out, size_t cap, const unsigned char *p, size_t n, size_t *wrote) {
  size_t o = 0;
  if (n % 4 != 0) {
    return 0;
  }
  if (n == 0) {
    *wrote = 0;
    return 1;
  }
  if (!out) {
    return 0;
  }
  if (base64_decode((const char *)p, n, out, &o, b64_flags()) != 1 || o > cap) {
    return 0;
  }
  /* RFC 4648 §3.5: reject non-zero trailing padding bits. */
  if (p[n - 1] == '=') {
    if (p[n - 2] == '=') {
      int v = b64_std_val(p[n - 3]);
      if (v < 0 || (v & 0x0F) != 0) {
        return 0;
      }
    } else {
      int v = b64_std_val(p[n - 2]);
      if (v < 0 || (v & 0x03) != 0) {
        return 0;
      }
    }
  }
  *wrote = o;
  return 1;
}

char *avant_base64_encode(const char *s) {
  size_t n = avant_str_n(s);
  size_t out_n = encoded_len(n);
  const unsigned char *p = (const unsigned char *)(s ? s : "");
  char *out;
  size_t wrote = 0;
  set_status(0);
  /* RC1/RC2: the text is a handle; its bytes are read after the
   * allocation. */
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &s);
  out = avant_str_alloc((uint64_t)out_n);
  p = (const unsigned char *)(s ? s : "");
  base64_encode((const char *)p, n, out, &wrote, b64_flags());
  out[out_n] = 0;
  avant_str_tag(out);
  return out;
}

char *avant_base64_decode(const char *s) {
  size_t n = avant_str_n(s);
  const unsigned char *p = (const unsigned char *)(s ? s : "");
  size_t out_n = decoded_len(p, n);
  char *out;
  size_t wrote = 0;
  set_status(0);
  /* RC1/RC2, as in avant_base64_encode. */
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &s);
  out = avant_str_alloc((uint64_t)out_n);
  p = (const unsigned char *)(s ? s : "");
  if (!decode_write(out, out_n, p, n, &wrote)) {
    set_status(1);
    return avant_str_empty();
  }
  out[wrote] = 0;
  avant_str_tag(out);
  return out;
}

avant_int avant_base64_encode_into(const char *s, void *buf) {
  size_t n = avant_str_n(s);
  size_t out_n = encoded_len(n);
  const unsigned char *p = (const unsigned char *)(s ? s : "");
  int32_t at;
  int32_t need;
  char *dst;
  size_t wrote = 0;
  set_status(0);
  if (!buf) {
    set_status(2);
    return 2;
  }
  at = (int32_t)avant_buf_size(buf);
  if (out_n > (size_t)INT32_MAX - (size_t)at) {
    set_status(2);
    return 2;
  }
  need = at + (int32_t)out_n;
  /* RC1/RC2: the growth may collect; the text and the Buf are handles,
   * and the text's bytes are formed again after it. */
  AVANT_GC_SCOPE(2);
  AVANT_GC_ROOT(0, &s);
  AVANT_GC_ROOT(1, &buf);
  avant_buf_ensure(buf, need);
  p = (const unsigned char *)(s ? s : "");
  dst = (char *)avant_buf_bytes(buf);
  if (!dst && out_n > 0) {
    set_status(2);
    return 2;
  }
  if (dst) {
    base64_encode((const char *)p, n, dst + at, &wrote, b64_flags());
  }
  if (wrote > out_n) {
    wrote = out_n;
  }
  avant_buf_set_size(buf, at + (int32_t)wrote);
  return 0;
}

avant_int avant_base64_decode_into(const char *s, void *buf) {
  size_t n = avant_str_n(s);
  const unsigned char *p = (const unsigned char *)(s ? s : "");
  size_t out_n = decoded_len(p, n);
  int32_t at;
  int32_t need;
  char *dst;
  size_t wrote = 0;
  set_status(0);
  if (!buf) {
    set_status(1);
    return 1;
  }
  at = (int32_t)avant_buf_size(buf);
  if (out_n > (size_t)INT32_MAX - (size_t)at) {
    set_status(2);
    return 2;
  }
  need = at + (int32_t)out_n;
  /* RC1/RC2: the growth may collect; the text and the Buf are handles,
   * and the text's bytes are formed again after it. */
  AVANT_GC_SCOPE(2);
  AVANT_GC_ROOT(0, &s);
  AVANT_GC_ROOT(1, &buf);
  avant_buf_ensure(buf, need);
  p = (const unsigned char *)(s ? s : "");
  dst = (char *)avant_buf_bytes(buf);
  if (!decode_write(dst ? dst + at : NULL, out_n, p, n, &wrote)) {
    set_status(1);
    return 1;
  }
  avant_buf_set_size(buf, at + (int32_t)wrote);
  return 0;
}

/* The URL-safe alphabet without padding (RFC 4648 section 5, as JWT and
 * URL tokens write it): '-' and '_' for '+' and '/', and no '='. The
 * encoder writes the standard form and changes the two characters in
 * place; the last one or two input bytes, which the standard form pads,
 * are encoded into a small buffer and copied without the padding. */
static size_t url_len(size_t n) {
  return (n / 3) * 4 + (n % 3 == 0 ? 0 : n % 3 + 1);
}

static void url_encode_write(const unsigned char *p, size_t n, char *dst) {
  size_t whole = (n / 3) * 3;
  size_t wrote = 0;
  size_t i;
  size_t out_n = url_len(n);
  if (whole > 0) {
    base64_encode((const char *)p, whole, dst, &wrote, b64_flags());
  }
  if (n > whole) {
    char tail[8];
    size_t tw = 0;
    base64_encode((const char *)p + whole, n - whole, tail, &tw, b64_flags());
    memcpy(dst + (whole / 3) * 4, tail, n - whole + 1);
  }
  for (i = 0; i < out_n; i++) {
    if (dst[i] == '+') {
      dst[i] = '-';
    } else if (dst[i] == '/') {
      dst[i] = '_';
    }
  }
}

/* The URL-safe text p (with or without its '=' padding) as standard
 * Base64 in a malloc'd buffer of *len bytes, padded; NULL when it holds
 * '+' or '/' (the standard alphabet), its length cannot be Base64, or
 * memory runs out. */
static char *url_to_standard(const unsigned char *p, size_t n, size_t *len) {
  size_t m = n;
  size_t padded;
  size_t i;
  char *t;
  while (m > 0 && p[m - 1] == '=') {
    m--;
  }
  if (n - m > 2 || m % 4 == 1 || (n != m && n % 4 != 0)) {
    return NULL;
  }
  padded = (m + 3) / 4 * 4;
  t = (char *)malloc(padded + 1);
  if (!t) {
    return NULL;
  }
  for (i = 0; i < m; i++) {
    unsigned char c = p[i];
    if (c == '+' || c == '/') {
      free(t);
      return NULL;
    }
    t[i] = c == '-' ? '+' : c == '_' ? '/' : (char)c;
  }
  for (; i < padded; i++) {
    t[i] = '=';
  }
  *len = padded;
  return t;
}

char *avant_base64url_encode(const char *s) {
  size_t n = avant_str_n(s);
  size_t out_n = url_len(n);
  char *out;
  set_status(0);
  /* RC1/RC2, as in avant_base64_encode. */
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &s);
  out = avant_str_alloc((uint64_t)out_n);
  url_encode_write((const unsigned char *)(s ? s : ""), n, out);
  out[out_n] = 0;
  avant_str_tag(out);
  return out;
}

/* gc-lint: holds nothing (the text is copied into C memory before the
 * allocation and not read after it). */
char *avant_base64url_decode(const char *s) {
  size_t n = avant_str_n(s);
  size_t tn = 0;
  size_t out_n;
  size_t wrote = 0;
  char *t;
  char *out;
  set_status(0);
  t = url_to_standard((const unsigned char *)(s ? s : ""), n, &tn);
  if (!t) {
    set_status(1);
    return avant_str_empty();
  }
  out_n = decoded_len((const unsigned char *)t, tn);
  out = avant_str_alloc((uint64_t)out_n);
  if (!decode_write(out, out_n, (const unsigned char *)t, tn, &wrote)) {
    free(t);
    set_status(1);
    return avant_str_empty();
  }
  free(t);
  out[wrote] = 0;
  avant_str_tag(out);
  return out;
}

avant_int avant_base64url_encode_into(const char *s, void *buf) {
  size_t n = avant_str_n(s);
  size_t out_n = url_len(n);
  int32_t at;
  char *dst;
  set_status(0);
  if (!buf) {
    set_status(2);
    return 2;
  }
  at = (int32_t)avant_buf_size(buf);
  if (out_n > (size_t)INT32_MAX - (size_t)at) {
    set_status(2);
    return 2;
  }
  /* RC1/RC2, as in avant_base64_encode_into. */
  AVANT_GC_SCOPE(2);
  AVANT_GC_ROOT(0, &s);
  AVANT_GC_ROOT(1, &buf);
  avant_buf_ensure(buf, at + (int32_t)out_n);
  dst = (char *)avant_buf_bytes(buf);
  if (!dst && out_n > 0) {
    set_status(2);
    return 2;
  }
  if (dst) {
    url_encode_write((const unsigned char *)(s ? s : ""), n, dst + at);
  }
  avant_buf_set_size(buf, at + (int32_t)out_n);
  return 0;
}

avant_int avant_base64url_decode_into(const char *s, void *buf) {
  size_t n = avant_str_n(s);
  size_t tn = 0;
  size_t out_n;
  size_t wrote = 0;
  int32_t at;
  char *dst;
  char *t;
  set_status(0);
  if (!buf) {
    set_status(1);
    return 1;
  }
  t = url_to_standard((const unsigned char *)(s ? s : ""), n, &tn);
  if (!t) {
    set_status(1);
    return 1;
  }
  out_n = decoded_len((const unsigned char *)t, tn);
  at = (int32_t)avant_buf_size(buf);
  if (out_n > (size_t)INT32_MAX - (size_t)at) {
    free(t);
    set_status(2);
    return 2;
  }
  /* The growth may collect: the Buf is a handle; t is C memory. */
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &buf);
  avant_buf_ensure(buf, at + (int32_t)out_n);
  dst = (char *)avant_buf_bytes(buf);
  if (!decode_write(dst ? dst + at : NULL, out_n, (const unsigned char *)t, tn, &wrote)) {
    free(t);
    set_status(1);
    return 1;
  }
  free(t);
  avant_buf_set_size(buf, at + (int32_t)wrote);
  return 0;
}
