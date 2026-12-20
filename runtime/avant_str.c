/* fwrite_unlocked (puts: a line under one hold of the stream's lock). */
#define _GNU_SOURCE

#include "avant_rt.h"
#include "avant_gc.h"
#include "avant_fmt.h"
#include "third_party/zmij/zmij-c.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

typedef struct {
  void *buf;
  int32_t size;
  int32_t cap;
} AvantArray;

static char *g_byte_str[256];
static char *g_empty;

static char *empty_str(void);

/* memcpy of N bytes for the short strings most copies are: up to 16
 * bytes in two overlapping loads and stores of each width, inline, where
 * the libc call cost more than the copy (a tokenizer's names, a key's
 * prefix and digits); a longer one is memcpy's. */
static inline __attribute__((always_inline)) void copy_short(char *d, const char *s, size_t n) {
  if (n <= 16) {
    if (n >= 8) {
      uint64_t a, b;
      memcpy(&a, s, 8);
      memcpy(&b, s + n - 8, 8);
      memcpy(d, &a, 8);
      memcpy(d + n - 8, &b, 8);
    } else if (n >= 4) {
      uint32_t a, b;
      memcpy(&a, s, 4);
      memcpy(&b, s + n - 4, 4);
      memcpy(d, &a, 4);
      memcpy(d + n - 4, &b, 4);
    } else if (n > 0) {
      char a = s[0], b = s[n >> 1], c = s[n - 1];
      d[0] = a;
      d[n >> 1] = b;
      d[n - 1] = c;
    }
    return;
  }
  memcpy(d, s, n);
}

/* A string's length is its header's: every String and Bytes value a
 * program holds is a string object (a heap one, or a literal the
 * compiler emitted with the same header), whose header size is the bytes
 * and the terminator, or a view (AvantStrView) holding its length. A C
 * function's result, a C field's string and a C callback's string
 * argument are copied into the heap on the way in (avant_c_str), so no
 * bare C pointer is ever a String. */
size_t avant_str_n(const char *s) {
  const AvantHeader *h;
  if (!s) {
    return 0;
  }
  h = avant_header((void *)s);
  if (__builtin_expect(h->type_id == AVANT_TYPE_STRVIEW, 0)) {
    return ((const AvantStrView *)(const void *)s)->len;
  }
  return (size_t)h->size - 1;
}

char *avant_str_empty(void) {
  return empty_str();
}

/* A copy of the N bytes at S + OFF (RC1/RC2, avant_gc.h), S a C buffer
 * or an address inside a heap object: S is a handle across the
 * allocation (its slot leaves C memory alone and follows the object an
 * inside address lies in) and the source is formed from it after the
 * allocation. */
static char *dup_raw_at(const char *s, size_t off, size_t n) {
  char *p;
  /* The inline allocation when it serves (it cannot collect), else
   * the one that may, with s a handle across it. */
  p = avant_str_alloc_try((uint64_t)(n));
  if (!p) {
    AVANT_GC_SCOPE(1);
    AVANT_GC_ROOT(0, &s);
    p = avant_str_alloc((uint64_t)(n));
  }
  if (n) {
    copy_short(p, s + off, n);
  }
  p[n] = 0;
  avant_str_tag(p);
  return p;
}

static char *dup_bytes(const char *s, size_t n) {
  return dup_raw_at(s, 0, n);
}

/* A copy of the N bytes of the String S from its byte OFF on: S (flat or
 * a view) is a handle across the allocation and its bytes are formed
 * again after it. */
static char *dup_bytes_at(const char *s, size_t off, size_t n) {
  size_t sn;
  char *p;
  /* The inline allocation when it serves (it cannot collect), else
   * the one that may, with s a handle across it. */
  p = avant_str_alloc_try((uint64_t)(n));
  if (!p) {
    AVANT_GC_SCOPE(1);
    AVANT_GC_ROOT(0, &s);
    p = avant_str_alloc((uint64_t)(n));
  }
  if (n) {
    copy_short(p, avant_str_bytes(s, &sn) + off, n);
  }
  p[n] = 0;
  avant_str_tag(p);
  return p;
}

/* The bytes of S from OFF, N of them, as a String: a view when it is
 * worth an object and cannot hold a much larger parent alive (avant_rt.h,
 * AvantStrView), else a copy. S is the whole string N and OFF lie in;
 * a view of a view names the first one's base. */
static inline __attribute__((always_inline)) char *str_part(const char *s, size_t off, size_t n) {
  size_t sn;
  char *base;
  uint32_t boff;
  size_t bn;
  AvantStrView *v;
  if (n == 0) {
    return empty_str();
  }
  const char *bytes = avant_str_bytes(s, &sn);
  if (off == 0 && n == sn) {
    return (char *)s;
  }
  if (n < AVANT_VIEW_MIN) {
    /* A short copy inline when the inline allocation serves it (nothing
     * collects, so the bytes stay where they are): a tokenizer's names. */
    char *p = avant_str_alloc_try((uint64_t)n);
    if (p) {
      copy_short(p, bytes + off, n);
      p[n] = 0;
      return p;
    }
    return dup_bytes_at(s, off, n);
  }
  if (avant_str_is_view(s)) {
    base = ((const AvantStrView *)(const void *)s)->base;
    boff = ((const AvantStrView *)(const void *)s)->off;
  } else {
    base = (char *)s;
    boff = 0;
  }
  bn = (size_t)avant_header(base)->size - 1;
  if (n * AVANT_VIEW_SHARE < bn) {
    return dup_bytes_at(s, off, n);
  }
  {
    /* RC1: the base is a handle across the view's allocation. */
    AVANT_GC_SCOPE(1);
    AVANT_GC_ROOT(0, &base);
    v = (AvantStrView *)avant_alloc(sizeof(AvantStrView), AVANT_TYPE_STRVIEW);
    /* The barrier before the store (RC3): the view may be born mature. */
    avant_barrier(v);
    v->base = base;
    v->off = boff + (uint32_t)off;
    v->len = (uint32_t)n;
    return (char *)v;
  }
}

/* The call form of the generated code's inline read of a string's bytes
 * (compiler/llvm/emit_gc.av, ll_str_data). */
const char *avant_str_data(const char *s, int32_t is_view) {
  size_t n;
  (void)is_view;
  return avant_str_bytes(s, &n);
}

/* The call form of the generated code's inline view test
 * (compiler/llvm/emit_gc.av, ll_str_view_test). */
int32_t avant_str_view_test(const char *s) {
  return avant_str_is_view(s) ? 1 : 0;
}

char *avant_str_flat(const char *s) {
  size_t n;
  if (!avant_str_is_view(s)) {
    return (char *)s;
  }
  avant_str_bytes(s, &n);
  return dup_bytes_at(s, 0, n);
}

char *avant_str_c_arg(const char *s) {
  const AvantStrView *v;
  if (!avant_str_is_view(s)) {
    return (char *)s;
  }
  v = (const AvantStrView *)(const void *)s;
  if ((size_t)v->off + v->len == (size_t)avant_header(v->base)->size - 1) {
    return v->base + v->off;
  }
  return dup_bytes_at(s, 0, v->len);
}

/* A text the runtime makes once and every thread shares (the empty
 * string, the one-byte strings): the first thread that asks makes it and
 * pins it, then publishes it by one compare-and-swap with release order,
 * so another thread sees it only pinned and written (an acquire load);
 * a thread that loses the race unpins its own copy, which is then
 * garbage, and takes the winner's. A plain store published a young,
 * unpinned object before its pin and raced with another thread's load.
 * gc-lint: holds nothing (its input is C bytes; the result is pinned before any other call). */
static __attribute__((noinline, cold)) char *shared_text_make(char **cell, const char *bytes, size_t n) {
  char *won = NULL;
  char *p = dup_bytes(bytes, n);
  avant_pin(p);
  if (__atomic_compare_exchange_n(cell, &won, p, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    return p;
  }
  avant_unpin(p);
  return won;
}

/* The text once made: one acquire load (a plain load on x86-64), in
 * line; the making is out of line. */
static inline __attribute__((always_inline)) char *shared_text(char **cell, const char *bytes, size_t n) {
  char *p = __atomic_load_n(cell, __ATOMIC_ACQUIRE);
  return p ? p : shared_text_make(cell, bytes, n);
}

static char *empty_str(void) {
  return shared_text(&g_empty, "", 0);
}

/* A string that came from C: a C function's `String` result, a `String`
 * field of C memory or of a struct C returned, a C callback's `String`
 * argument (compiler/mir/lower_ffi.av passes each one through here).
 * Every String the program holds carries its length in its header, and
 * an address C hands back has none unless it is the exact start of a
 * heap string (one the program passed to C, or the runtime's own result:
 * a heap object of bytes whose header size ends at its terminator): that
 * one comes back as it is, and null too. Anything else (C's own
 * memory, a literal of C, the inside of a heap object, which a
 * reference-typed field may not hold either: avant_gc_internal.h) comes
 * back as a fresh heap copy of the C string there, to its terminator, so
 * C may free or change its memory afterwards. The copy allocates, so
 * this is a collecting call: S is a handle across it (dup_bytes_at: a
 * root slot keeps the object S lies in and follows it when it moves, and
 * leaves C's memory alone). */
char *avant_c_str(char *s) {
  size_t n;
  if (!s) {
    return s;
  }
  if (((uintptr_t)s & 7u) == 0 && avant_is_heap(s)) {
    AvantHeader *h = avant_header(s);
    if (h->type_id == AVANT_TYPE_BYTES && h->size > 0 && s[h->size - 1] == 0) {
      return s;
    }
  }
  n = strlen(s);
  avant_size_check(n, AVANT_SIZE_STRING);
  return dup_bytes(s, n);
}

static inline const char *str_fast_bytes(const char *s, size_t *out_len) {
  const AvantHeader *h = avant_header((void *)s);
  if (__builtin_expect(h->type_id != AVANT_TYPE_STRVIEW, 1)) {
    *out_len = (size_t)h->size - 1u;
    return s;
  }
  return avant_str_bytes(s, out_len);
}

char *avant_str_concat(const char *a, const char *b) {
  if (!a) {
    a = AVANT_STR_EMPTY;
  }
  if (!b) {
    b = AVANT_STR_EMPTY;
  }
  size_t na, nb;
  const char *pa = str_fast_bytes(a, &na);
  const char *pb = str_fast_bytes(b, &nb);
  if (na == 0) {
    return (char *)b;
  }
  if (nb == 0) {
    return (char *)a;
  }
  char *p = avant_str_alloc_try((uint64_t)na + (uint64_t)nb);
  if (__builtin_expect(!p, 0)) {
    AVANT_GC_SCOPE(2);
    AVANT_GC_ROOT(0, &a);
    AVANT_GC_ROOT(1, &b);
    p = avant_str_alloc((uint64_t)na + (uint64_t)nb);
    pa = str_fast_bytes(a, &na);
    pb = str_fast_bytes(b, &nb);
  }
  /* RC2: the bytes are formed after the allocation (a view's too). */
  copy_short(p, pa, na);
  copy_short(p + na, pb, nb);
  p[na + nb] = 0;
  avant_str_tag(p);
  return p;
}

char *avant_str_concat3(const char *a, const char *b, const char *c) {
  if (!a) {
    a = AVANT_STR_EMPTY;
  }
  if (!b) {
    b = AVANT_STR_EMPTY;
  }
  if (!c) {
    c = AVANT_STR_EMPTY;
  }
  size_t na, nb, nc;
  const char *pa = str_fast_bytes(a, &na);
  const char *pb = str_fast_bytes(b, &nb);
  const char *pc = str_fast_bytes(c, &nc);
  uint64_t total = (uint64_t)na + (uint64_t)nb + (uint64_t)nc;
  if (total == 0) {
    return (char *)AVANT_STR_EMPTY;
  }
  char *p = avant_str_alloc_try(total);
  if (__builtin_expect(!p, 0)) {
    AVANT_GC_SCOPE(3);
    AVANT_GC_ROOT(0, &a);
    AVANT_GC_ROOT(1, &b);
    AVANT_GC_ROOT(2, &c);
    p = avant_str_alloc(total);
    pa = str_fast_bytes(a, &na);
    pb = str_fast_bytes(b, &nb);
    pc = str_fast_bytes(c, &nc);
  }
  if (na) {
    copy_short(p, pa, na);
  }
  if (nb) {
    copy_short(p + na, pb, nb);
  }
  if (nc) {
    copy_short(p + na + nb, pc, nc);
  }
  p[total] = 0;
  avant_str_tag(p);
  return p;
}

char *avant_str_concat4(const char *a, const char *b, const char *c, const char *d) {
  if (!a) {
    a = AVANT_STR_EMPTY;
  }
  if (!b) {
    b = AVANT_STR_EMPTY;
  }
  if (!c) {
    c = AVANT_STR_EMPTY;
  }
  if (!d) {
    d = AVANT_STR_EMPTY;
  }
  size_t na, nb, nc, nd;
  const char *pa = str_fast_bytes(a, &na);
  const char *pb = str_fast_bytes(b, &nb);
  const char *pc = str_fast_bytes(c, &nc);
  const char *pd = str_fast_bytes(d, &nd);
  uint64_t total = (uint64_t)na + (uint64_t)nb + (uint64_t)nc + (uint64_t)nd;
  if (total == 0) {
    return (char *)AVANT_STR_EMPTY;
  }
  char *p = avant_str_alloc_try(total);
  if (__builtin_expect(!p, 0)) {
    AVANT_GC_SCOPE(4);
    AVANT_GC_ROOT(0, &a);
    AVANT_GC_ROOT(1, &b);
    AVANT_GC_ROOT(2, &c);
    AVANT_GC_ROOT(3, &d);
    p = avant_str_alloc(total);
    pa = str_fast_bytes(a, &na);
    pb = str_fast_bytes(b, &nb);
    pc = str_fast_bytes(c, &nc);
    pd = str_fast_bytes(d, &nd);
  }
  if (na) {
    copy_short(p, pa, na);
  }
  if (nb) {
    copy_short(p + na, pb, nb);
  }
  if (nc) {
    copy_short(p + na + nb, pc, nc);
  }
  if (nd) {
    copy_short(p + na + nb + nc, pd, nd);
  }
  p[total] = 0;
  avant_str_tag(p);
  return p;
}

/* bytes_to_str: the bytes are an Array(Int)'s elements (avant_int). */
char *avant_str_from_int_bytes(void *arr) {
  AvantArray *a = (AvantArray *)arr;
  int32_t n = 0;
  const avant_int *src = NULL;
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &a);
  if (a && a->buf && a->size > 0) {
    n = a->size;
  }
  char *p = avant_str_alloc((uint64_t)n);
  if (n) {
    src = (const avant_int *)a->buf;
  }
  int32_t i;
  uint64_t any = 0;
  for (i = 0; i < n; i++) {
    any |= (uint64_t)(int64_t)src[i];
    p[i] = (char)(unsigned char)src[i];
  }
  if (any > 255u) {
    /* A byte outside 0..255: the first one is named. */
    for (i = 0; i < n; i++) {
      if ((uint64_t)(int64_t)src[i] > 255u) {
        avant_trap_byte(src[i]);
      }
    }
  }
  p[n] = 0;
  avant_str_tag(p);
  return p;
}

/* gc-lint: holds nothing (its inputs are integers). */
char *avant_str_repeat_byte(avant_int b, avant_int n) {
  if ((uint64_t)(int64_t)b > 255u) {
    avant_trap_byte(b);
  }
  if (n < 0) {
    avant_trap_negative(n, 1);
  }
  char *p = avant_str_alloc((uint64_t)n);
  memset(p, (unsigned char)b, (size_t)n);
  p[n] = 0;
  avant_str_tag(p);
  return p;
}

/* A slice needs 0 <= start <= stop <= size, else it traps like an index
 * (slices used to clamp). */
static void check_range(size_t n, avant_int start, avant_int stop, size_t *out_i, size_t *out_len) {
  if (start < 0 || stop < start || (size_t)stop > n) {
    avant_trap_slice(start, stop, (avant_int)n);
  }
  *out_i = (size_t)start;
  *out_len = (size_t)(stop - start);
}

/* RC2: the source is passed as the string and an offset (str_part),
 * never as s + i formed before the allocation. A long slice is a view
 * (str_part's rule), a short one a copy. */
/* gc-lint: holds nothing (str_part roots what it holds; nothing is read after it). */
char *avant_str_slice(const char *s, avant_int start, avant_int stop) {
  if (!s) {
    s = AVANT_STR_EMPTY;
  }
  size_t i = 0;
  size_t len = 0;
  check_range(avant_str_n(s), start, stop, &i, &len);
  return str_part(s, i, len);
}

/* Sited hot-path slice: sets trap site only on the cold out-of-range branch. */
/* gc-lint: holds nothing (str_part roots what it holds; nothing is read after it). */
char *avant_str_slice_at(const char *s, avant_int start, avant_int stop, int32_t site) {
  if (!s) {
    s = AVANT_STR_EMPTY;
  }
  size_t n = avant_str_n(s);
  if (__builtin_expect(start < 0 || stop < start || (size_t)stop > n, 0)) {
    avant_trap_set_site(site);
    avant_trap_slice(start, stop, (avant_int)n);
  }
  return str_part(s, (size_t)start, (size_t)(stop - start));
}

/* An integer's text, its digits two at a time (avant_fmt.h's
 * avant_fmt_u64), at the end of buf: printf's parsing of "%lld" cost more
 * than the digits. Returns the start; the text runs to end. */
static char *int_text(char *end, int64_t n) {
  uint64_t u = n < 0 ? 0u - (uint64_t)n : (uint64_t)n;
  char *o = avant_fmt_u64(end, u);
  if (n < 0) {
    *--o = '-';
  }
  return o;
}

int avant_fmt_int_text(char *out, int64_t n) {
  if ((uint64_t)n < 10000u) {
    uint32_t u = (uint32_t)n;
    if (u < 10u) {
      out[0] = (char)('0' + u);
      return 1;
    }
    if (u < 100u) {
      const char *d = avant_fmt_d2 + u * 2u;
      out[0] = d[0];
      out[1] = d[1];
      return 2;
    }
    if (u < 1000u) {
      uint32_t hi = u / 100u;
      const char *d = avant_fmt_d2 + (u - hi * 100u) * 2u;
      out[0] = (char)('0' + hi);
      out[1] = d[0];
      out[2] = d[1];
      return 3;
    }
    uint32_t hi = u / 100u;
    const char *d0 = avant_fmt_d2 + hi * 2u;
    const char *d1 = avant_fmt_d2 + (u - hi * 100u) * 2u;
    out[0] = d0[0];
    out[1] = d0[1];
    out[2] = d1[0];
    out[3] = d1[1];
    return 4;
  }
  char buf[24];
  char *o = int_text(buf + sizeof(buf), n);
  int k = (int)(buf + sizeof(buf) - o);
  memcpy(out, o, (size_t)k);
  return k;
}

char *avant_str_from_int(avant_int n) {
  char buf[24];
  char *o = int_text(buf + sizeof(buf), n);
  return dup_bytes(o, (size_t)(buf + sizeof(buf) - o));
}

char *avant_str_from_u64(uint64_t n) {
  char buf[24];
  char *o = avant_fmt_u64(buf + sizeof(buf), n);
  return dup_bytes(o, (size_t)(buf + sizeof(buf) - o));
}

/* The one text of a Float64: the shortest
 * decimal that reads back as the same number, laid out as ECMAScript's
 * Number::toString with a decimal point kept on whole values and no '+'
 * in the exponent (the layout yyjson's writer gives Json.text, so a float
 * reads the same in puts, interpolation and JSON): `0.1`, `2.0`, `-0.0`,
 * `100000000000000000000.0`, `1e21`, `1.5e-7`, `5e-324`; NaN is `nan`, the
 * infinities `inf` and `-inf`. The digits are formatted by zmij
 * (third_party/zmij/zmij.c) and normalized to Avant's fixed-band [-6, 21]
 * and exponent layout.
 * out holds at least 40 bytes; returns the length (out is NUL-terminated). */
int avant_fmt_float_text(char *out, double v) {
  if (__builtin_expect(v != v, 0)) {
    memcpy(out, "nan", 4);
    return 3;
  }
  char *end = zmij_detail_write(v, out);
  char *s = out + (out[0] == '-');
  if (__builtin_expect(s[0] == 'i', 0)) {
    *end = 0;
    return (int)(end - out);
  }
  size_t len = (size_t)(end - s);
  char *exp_p = NULL;
  if (len >= 5 && end[-4] == 'e') {
    exp_p = end - 4;
  } else if (len >= 6 && end[-5] == 'e') {
    exp_p = end - 5;
  }
  if (__builtin_expect(!exp_p, 1)) {
    int has_dot = 0;
    for (size_t i = 0; i < len; i++) {
      if (s[i] == '.') {
        has_dot = 1;
        break;
      }
    }
    if (!has_dot) {
      end[0] = '.';
      end[1] = '0';
      end += 2;
    }
    *end = 0;
    return (int)(end - out);
  }
  /* Scientific output from zmij: parse exponent (format: e[+-]dd or e[+-]ddd). */
  int neg_e = (exp_p[1] == '-');
  int exp = 0;
  for (char *q = exp_p + 2; q < end; q++) {
    exp = exp * 10 + (*q - '0');
  }
  if (neg_e) {
    exp = -exp;
  }
  int dot = exp + 1;
  if (dot > -6 && dot <= 21) {
    /* Expand zmij's scientific form into Avant's fixed band (-6, 21]. */
    char dig[24];
    int n = 0;
    for (char *p = s; p < exp_p; p++) {
      if (*p != '.') {
        dig[n++] = *p;
      }
    }
    char *o = s;
    if (dot <= 0) {
      *o++ = '0';
      *o++ = '.';
      for (int i = 0; i < -dot; i++) {
        *o++ = '0';
      }
      memcpy(o, dig, (size_t)n);
      o += n;
    } else {
      for (int i = 0; i < dot; i++) {
        *o++ = i < n ? dig[i] : '0';
      }
      *o++ = '.';
      if (n > dot) {
        memcpy(o, dig + dot, (size_t)(n - dot));
        o += n - dot;
      } else {
        *o++ = '0';
      }
    }
    *o = 0;
    return (int)(o - out);
  }
  /* True scientific: normalize e+dd -> edd, e-0d -> e-d. */
  char *o = exp_p + 1;
  if (exp < 0) {
    *o++ = '-';
    exp = -exp;
  }
  if (exp >= 100) {
    *o++ = (char)('0' + exp / 100);
    int r = exp % 100;
    o[0] = avant_fmt_d2[2 * r];
    o[1] = avant_fmt_d2[2 * r + 1];
    o += 2;
  } else if (exp >= 10) {
    o[0] = avant_fmt_d2[2 * exp];
    o[1] = avant_fmt_d2[2 * exp + 1];
    o += 2;
  } else {
    *o++ = (char)('0' + exp);
  }
  *o = 0;
  return (int)(o - out);
}

char *avant_str_from_float(double n) {
  char buf[48];
  int k = avant_fmt_float_text(buf, n);
  return dup_bytes(buf, (size_t)k);
}

/* puts of a Float64 and of a Bool: the float's one
 * text and the words true and false, through stdout's buffer as puts's
 * printf. A failed write stops the program (avant_out_check). */
void avant_puts_f64(double v) {
  char buf[48];
  int k = avant_fmt_float_text(buf, v);
  buf[k] = '\n';
  avant_out_whole(buf, (size_t)k + 1, 0);
  avant_out_check();
}

/* puts of a String: its bytes by length, so a NUL byte inside prints
 * (printf's %s stopped at it). */
void avant_puts_str(const char *s) {
  size_t n;
  s = avant_str_bytes(s, &n);
  /* The text and its newline in one whole write (avant_out_whole): a
   * task's trap flushes stdout, and a flush between them would write the
   * line without its end, and the trap's line after it. */
  avant_out_whole(s, n, 1);
  avant_out_check();
}

/* puts of an integer: its decimal digits and a
 * newline through stdout's buffer, checked after the write as every
 * puts (avant_out_check); before, the generated code called
 * printf, whose failed write was found only at the next check. Int32
 * and UInt32 arrive widened by their sign or by zero; puts_u passes the
 * bits as an unsigned number at their own width. */
void avant_puts_u64(uint64_t v) {
  char buf[24];
  buf[sizeof(buf) - 1] = '\n';
  char *o = avant_fmt_u64(buf + sizeof(buf) - 1, v);
  avant_out_whole(o, (size_t)(buf + sizeof(buf) - o), 0);
  avant_out_check();
}

void avant_puts_i64(int64_t v) {
  char buf[24];
  buf[sizeof(buf) - 1] = '\n';
  char *o = int_text(buf + sizeof(buf) - 1, v);
  avant_out_whole(o, (size_t)(buf + sizeof(buf) - o), 0);
  avant_out_check();
}

void avant_puts_bool(int32_t v) {
  avant_out_whole(v ? "true\n" : "false\n", v ? 5u : 6u, 0);
  avant_out_check();
}

char *avant_str_from_bool(int32_t n) {
  return dup_bytes(n ? "true" : "false", n ? 4 : 5);
}

/* gc-lint: holds nothing (its input is a C byte; the result is pinned before any other call). */
char *avant_str_from_byte(avant_int b) {
  if ((uint64_t)(int64_t)b > 255u) {
    avant_trap_byte(b);
  }
  char c = (char)(unsigned)b;
  return shared_text(&g_byte_str[(unsigned)b], &c, 1);
}

char *avant_str_cat_int(const char *prefix, avant_int n) {
  char buf[24];
  char *p;
  char *o = int_text(buf + sizeof(buf), n);
  size_t nd = (size_t)(buf + sizeof(buf) - o);
  if (!prefix) {
    prefix = AVANT_STR_EMPTY;
  }
  size_t np = avant_str_n(prefix);
  /* RC1: the prefix is a handle across the allocation (buf is C
   * memory). */
  /* The inline allocation when it serves (it cannot collect), else
   * the one that may, with prefix a handle across it. */
  p = avant_str_alloc_try((uint64_t)(np + nd));
  if (!p) {
    AVANT_GC_SCOPE(1);
    AVANT_GC_ROOT(0, &prefix);
    p = avant_str_alloc((uint64_t)(np + nd));
  }
  if (np) {
    copy_short(p, avant_str_bytes(prefix, &np), np);
  }
  copy_short(p + np, o, nd);
  p[np + nd] = 0;
  avant_str_tag(p);
  return p;
}

/* The strict float shape [+-]digits[.digits][(e|E)[+-]digits] (both
 * digit runs of the mantissa non-empty when present), the one rule of
 * what a float's text is, and its exact fast parse: -1 when the text is
 * not of the shape; 1 with the value when the mantissa fits in 53 bits
 * with at most 15 significant digits and the decimal exponent is within
 * 22 (the true value is then mantissa * 10^e with both operands exactly
 * representable, so one IEEE multiply or divide rounds it exactly as the
 * correctly rounded strtod does); 0 when it is of the shape but needs
 * strtod. The whole text is read before either verdict, so 0 always
 * means the shape holds. */
static int fast_f64(const char *p, size_t len, double *out) {
  static const double pow10_exact[23] = {
      1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
      1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
  size_t i = 0;
  int neg = 0;
  uint64_t mant = 0;
  int sig = 0;
  int started = 0;
  long exp10 = 0;
  long e = 0;
  if (i < len && (p[i] == '-' || p[i] == '+')) {
    neg = p[i] == '-';
    i++;
  }
  if (i >= len || p[i] < '0' || p[i] > '9') {
    return -1;
  }
  /* Past 15 significant digits the mantissa wraps unread: the value then
   * comes from strtod. */
  while (i < len && p[i] >= '0' && p[i] <= '9') {
    int d = p[i] - '0';
    if (d != 0 || started) {
      started = 1;
      sig++;
      mant = mant * 10u + (uint64_t)d;
    }
    i++;
  }
  if (i < len && p[i] == '.') {
    i++;
    if (i >= len || p[i] < '0' || p[i] > '9') {
      return -1;
    }
    while (i < len && p[i] >= '0' && p[i] <= '9') {
      int d = p[i] - '0';
      exp10--;
      if (d != 0 || started) {
        started = 1;
        sig++;
        mant = mant * 10u + (uint64_t)d;
      }
      i++;
    }
  }
  if (i < len && (p[i] == 'e' || p[i] == 'E')) {
    int eneg = 0;
    size_t j = i + 1;
    if (j < len && (p[j] == '-' || p[j] == '+')) {
      eneg = p[j] == '-';
      j++;
    }
    if (j >= len) {
      return -1;
    }
    for (; j < len; j++) {
      if (p[j] < '0' || p[j] > '9') {
        return -1;
      }
      /* Held below 10^4 + 9: any exponent past 1000 needs strtod. */
      if (e <= 1000) {
        e = e * 10 + (p[j] - '0');
      }
    }
    exp10 += eneg ? -e : e;
    i = len;
  }
  if (i != len) {
    return -1;
  }
  if (sig > 15 || e > 1000 || mant >= (1ull << 53)) {
    return 0;
  }
  if (exp10 > 22 || exp10 < -22) {
    return 0;
  }
  {
    double v = (double)mant;
    if (exp10 > 0) {
      v = v * pow10_exact[exp10];
    } else if (exp10 < 0) {
      v = v / pow10_exact[-exp10];
    }
    *out = neg ? -v : v;
    return 1;
  }
}

/* Strict number parsing: the whole text
 * is the number or the result is "absent" (*ok = 0). An integer is an
 * optional sign and digits of its base (2..36, letters either case; no
 * prefix, no space, no underscore), within the target type's range; a
 * UInt64 takes no '-'. A float is an optional sign, decimal digits, an
 * optional fraction (a point and digits) and an optional exponent (e or
 * E, an optional sign, digits) -- Avant's literal with a sign -- whose
 * value is finite. */
static void trap_base(avant_int base) {
  char msg[64];
  snprintf(msg, sizeof msg, "base %lld out of range (2..36)", (long long)base);
  avant_trap_text(msg);
}

/* The magnitude of p[0..n) in base, at most limit; 0 when it is not one. */
static int parse_mag(const char *p, size_t n, int32_t base, uint64_t limit, uint64_t *out) {
  uint64_t v = 0;
  size_t i;
  if (n == 0) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    unsigned char c = (unsigned char)p[i];
    int d;
    if (c >= '0' && c <= '9') {
      d = c - '0';
    } else if (c >= 'a' && c <= 'z') {
      d = c - 'a' + 10;
    } else if (c >= 'A' && c <= 'Z') {
      d = c - 'A' + 10;
    } else {
      return 0;
    }
    if (d >= base) {
      return 0;
    }
    if (v > (limit - (uint64_t)d) / (uint64_t)base) {
      return 0;
    }
    v = v * (uint64_t)base + (uint64_t)d;
  }
  *out = v;
  return 1;
}

/* A signed integer of p[0..n) within [-(max + 1), max]. */
static int64_t parse_signed(const char *p, size_t n, avant_int base, uint64_t max, int32_t *ok) {
  int neg = 0;
  uint64_t m = 0;
  if (base < 2 || base > 36) {
    trap_base(base);
  }
  *ok = 0;
  if (n > 0 && (p[0] == '-' || p[0] == '+')) {
    neg = p[0] == '-';
    p++;
    n--;
  }
  if (!parse_mag(p, n, (int32_t)base, neg ? max + 1 : max, &m)) {
    return 0;
  }
  *ok = 1;
  return neg ? (int64_t)(0 - m) : (int64_t)m;
}

int32_t avant_str_parse_i32(const char *s, avant_int base, int32_t *ok) {
  size_t n;
  const char *p = avant_str_bytes(s, &n);
  return (int32_t)parse_signed(p, n, base, 2147483647ull, ok);
}

int64_t avant_str_parse_i64(const char *s, avant_int base, int32_t *ok) {
  size_t n;
  const char *p = avant_str_bytes(s, &n);
  return parse_signed(p, n, base, 9223372036854775807ull, ok);
}

uint64_t avant_str_parse_u64(const char *s, avant_int base, int32_t *ok) {
  size_t n;
  const char *p = avant_str_bytes(s, &n);
  uint64_t m = 0;
  if (base < 2 || base > 36) {
    trap_base(base);
  }
  *ok = 0;
  if (n > 0 && p[0] == '+') {
    p++;
    n--;
  }
  if (!parse_mag(p, n, (int32_t)base, UINT64_MAX, &m)) {
    return 0;
  }
  *ok = 1;
  return m;
}

static double parse_float(const char *p, size_t n, int32_t *ok) {
  double v = 0.0;
  *ok = 0;
  int fast = fast_f64(p, n, &v);
  if (fast < 0) {
    return 0.0;
  }
  if (fast == 0) {
    /* Of the shape (fast_f64 read it whole): strtod's correctly rounded
     * value. */
    char buf[128];
    char *tmp = buf;
    if (n >= sizeof(buf)) {
      tmp = (char *)malloc(n + 1);
      if (!tmp) {
        return 0.0;
      }
    }
    memcpy(tmp, p, n);
    tmp[n] = 0;
    v = strtod(tmp, NULL);
    if (tmp != buf) {
      free(tmp);
    }
  }
  if (isinf(v)) {
    return 0.0;
  }
  *ok = 1;
  return v;
}

/* A parsed float is never NaN (the text "nan" is not a number here), so
 * the two float parsers return NaN for "absent": the caller tests v == v,
 * with no flag through memory. */
double avant_str_parse_f64(const char *s) {
  int32_t ok = 0;
  size_t n;
  const char *p = avant_str_bytes(s, &n);
  double v = parse_float(p, n, &ok);
  return ok ? v : NAN;
}

double avant_str_parse_f64_slice(const char *s, avant_int start, avant_int stop) {
  size_t i = 0;
  size_t len = 0;
  int32_t ok = 0;
  size_t n;
  const char *p = avant_str_bytes(s, &n);
  check_range(n, start, stop, &i, &len);
  double v = parse_float(p + i, len, &ok);
  return ok ? v : NAN;
}

char *avant_str_fmt_float(double v, avant_int prec) {
  /* 400: the longest %.64f (see avant_buf_push_fmt_f). */
  char buf[400];
  /* 0..64 (the longest text, a sign, 309 digits, the point and 64,
   * fits); outside traps (it was clamped to 0..16). */
  if (prec < 0 || prec > 64) {
    avant_trap_precision(prec);
  }
  if (v != v) {
    return dup_bytes("nan", 3);
  }
  int k = avant_fmt_fixed(buf, v, (int)prec);
  if (k < 0) {
    char *end = zmij_write_fixed(buf, sizeof(buf) - 1, v, (int)prec);
    k = (int)(end - buf);
  }
  return dup_bytes(buf, (size_t)k);
}

int32_t avant_str_eq(const char *a, const char *b) {
  if (a == b) {
    return 1;
  }
  size_t na;
  size_t nb;
  a = avant_str_bytes(a, &na);
  b = avant_str_bytes(b, &nb);
  if (na != nb) {
    return 0;
  }
  if (na == 0) {
    return 1;
  }
  if (a[0] != b[0]) {
    return 0;
  }
  if (na <= 16) {
    if (na >= 8) {
      uint64_t a0, b0, a1, b1;
      memcpy(&a0, a, 8);
      memcpy(&b0, b, 8);
      memcpy(&a1, a + na - 8, 8);
      memcpy(&b1, b + na - 8, 8);
      return ((a0 ^ b0) | (a1 ^ b1)) == 0 ? 1 : 0;
    }
    if (na >= 4) {
      uint32_t a0, b0, a1, b1;
      memcpy(&a0, a, 4);
      memcpy(&b0, b, 4);
      memcpy(&a1, a + na - 4, 4);
      memcpy(&b1, b + na - 4, 4);
      return ((a0 ^ b0) | (a1 ^ b1)) == 0 ? 1 : 0;
    }
    if (na == 1) {
      return 1;
    }
    return a[1] == b[1] && (na == 2 || a[2] == b[2]) ? 1 : 0;
  }
  return memcmp(a, b, na) == 0 ? 1 : 0;
}

/* String order: byte by byte, then the shorter
 * first, as sort orders Strings (avant_array.c str_cmp_raw); -1, 0 or 1. */
int32_t avant_str_cmp(const char *a, const char *b) {
  if (a == b) {
    return 0;
  }
  size_t na;
  size_t nb;
  a = avant_str_bytes(a, &na);
  b = avant_str_bytes(b, &nb);
  size_t n = na < nb ? na : nb;
  if (n > 0) {
    unsigned char ca = (unsigned char)a[0];
    unsigned char cb = (unsigned char)b[0];
    if (ca != cb) {
      return ca < cb ? -1 : 1;
    }
    if (n >= 8) {
      uint64_t a0, b0;
      memcpy(&a0, a, 8);
      memcpy(&b0, b, 8);
      if (a0 != b0) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        return __builtin_bswap64(a0) < __builtin_bswap64(b0) ? -1 : 1;
#else
        return a0 < b0 ? -1 : 1;
#endif
      }
      if (n > 8) {
        int c = memcmp(a + 8, b + 8, n - 8);
        if (c != 0) {
          return c < 0 ? -1 : 1;
        }
      }
    } else if (n >= 4) {
      uint32_t a0, b0;
      memcpy(&a0, a, 4);
      memcpy(&b0, b, 4);
      if (a0 != b0) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        return __builtin_bswap32(a0) < __builtin_bswap32(b0) ? -1 : 1;
#else
        return a0 < b0 ? -1 : 1;
#endif
      }
      if (n > 4) {
        int c = memcmp(a + 4, b + 4, n - 4);
        if (c != 0) {
          return c < 0 ? -1 : 1;
        }
      }
    } else if (n > 1) {
      for (size_t i = 1; i < n; i++) {
        unsigned char x = (unsigned char)a[i];
        unsigned char y = (unsigned char)b[i];
        if (x != y) {
          return x < y ? -1 : 1;
        }
      }
    }
  }
  return na < nb ? -1 : (na > nb ? 1 : 0);
}

avant_int avant_str_size(const char *s) {
  return (avant_int)avant_str_n(s);
}

avant_int avant_str_byte(const char *s, avant_int i) {
  size_t n;
  s = avant_str_bytes(s, &n);
  if (i < 0 || (size_t)i >= n) {
    return 0;
  }
  return (avant_int)(unsigned char)s[i];
}

static int is_ascii_space(unsigned char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* mode 0 = both ends, 1 = left, 2 = right. */
char *avant_str_strip(const char *s, int32_t mode) {
  size_t i = 0;
  size_t len;
  const char *d;
  if (!s) {
    s = AVANT_STR_EMPTY;
  }
  d = avant_str_bytes(s, &len);
  if (mode == 0 || mode == 1) {
    while (i < len && is_ascii_space((unsigned char)d[i])) {
      i++;
    }
  }
  if (mode == 0 || mode == 2) {
    while (len > i && is_ascii_space((unsigned char)d[len - 1])) {
      len--;
    }
  }
  if (len <= i) {
    return empty_str();
  }
  /* As in avant_str_slice: the string and an offset (RC2); the whole
   * string comes back as it is. */
  return str_part(s, i, len - i);
}

/* An array of strings built in place (RC1, avant_gc.h):
 * str_array_new allocates the array and a buffer of N slots, size 0; the
 * builder keeps the array in a handle and str_array_put stores each fresh
 * string into it with a barrier (RC3) before the next allocation. The
 * strings used to wait in a malloc'ed items[] the collector could not
 * see, under one defer region. */
static void *str_array_new(int32_t n) {
  AvantArray *a = (AvantArray *)avant_alloc(sizeof(AvantArray), AVANT_TYPE_ARRAY_OBJ);
  if (n > 0) {
    AVANT_GC_SCOPE(1);
    AVANT_GC_ROOT(0, &a);
    char **buf = (char **)avant_alloc((uint64_t)n * sizeof(char *), AVANT_TYPE_PTRS);
    avant_barrier(a);
    a->buf = buf;
    a->cap = n;
  }
  return a;
}

static void str_array_put(AvantArray *a, char *p) {
  char **slot = &((char **)a->buf)[a->size++];
  /* The barrier before the store (RC5). */
  avant_barrier_slot_young(a->buf, slot);
  *slot = p;
}

/* Keeps empty fields. Empty separator traps. At most LIMIT fields (the
 * last holds the rest of the text, separators and all); a LIMIT below 1
 * means no limit. RC1: the text, the separator and the array are handles
 * across each piece's allocation. */
static inline const char *find_sub(const char *hay, size_t n, const char *needle, size_t m) {
  if (m > n) {
    return NULL;
  }
  if (m == 1) {
    return (const char *)memchr(hay, (unsigned char)needle[0], n);
  }
  uint8_t first = (uint8_t)needle[0];
  uint8_t last = (uint8_t)needle[m - 1];
  size_t limit = n - m + 1;
  size_t i = 0;
#if defined(__SSE2__)
  __m128i vf = _mm_set1_epi8((char)first);
  __m128i vl = _mm_set1_epi8((char)last);
  while (i + 16 <= limit) {
    __m128i bf = _mm_loadu_si128((const __m128i *)(hay + i));
    __m128i bl = _mm_loadu_si128((const __m128i *)(hay + i + m - 1));
    uint32_t mask = (uint32_t)_mm_movemask_epi8(
        _mm_and_si128(_mm_cmpeq_epi8(bf, vf), _mm_cmpeq_epi8(bl, vl)));
    while (mask != 0) {
      uint32_t bit = (uint32_t)__builtin_ctz(mask);
      if (m == 2 || (m == 3 ? hay[i + bit + 1] == needle[1]
                            : memcmp(hay + i + bit + 1, needle + 1, m - 2) == 0)) {
        return hay + i + bit;
      }
      mask &= mask - 1;
    }
    i += 16;
  }
#endif
  while (i < limit) {
    if ((uint8_t)hay[i] == first && (uint8_t)hay[i + m - 1] == last &&
        (m == 2 || (m == 3 ? hay[i + 1] == needle[1]
                           : memcmp(hay + i + 1, needle + 1, m - 2) == 0))) {
      return hay + i;
    }
    i++;
  }
  return NULL;
}

static void *split_limit(const char *s, const char *sep, int64_t limit) {
  size_t n;
  size_t m;
  size_t i;
  size_t start;
  uint64_t count = 1;
  size_t pos_buf[256];
  AvantArray *a = NULL;
  if (!s) {
    s = AVANT_STR_EMPTY;
  }
  if (!sep) {
    sep = AVANT_STR_EMPTY;
  }
  const char *d = avant_str_bytes(s, &n);
  const char *e = avant_str_bytes(sep, &m);
  if (m == 0) {
    avant_trap_text("split separator is empty");
  }
  i = 0;
  if (m == 1) {
#if defined(__SSE2__)
    __m128i vc = _mm_set1_epi8(e[0]);
    while (i + 16 <= n) {
      uint32_t mask = (uint32_t)_mm_movemask_epi8(
          _mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)(d + i)), vc));
      while (mask != 0) {
        if (limit >= 1 && count >= (uint64_t)limit) {
          goto split_counted;
        }
        uint32_t bit = (uint32_t)__builtin_ctz(mask);
        if (count - 1 < 256) {
          pos_buf[count - 1] = i + bit;
        }
        count++;
        mask &= mask - 1;
      }
      i += 16;
    }
#endif
    while (i < n && (limit < 1 || count < (uint64_t)limit)) {
      if (d[i] == e[0]) {
        if (count - 1 < 256) {
          pos_buf[count - 1] = i;
        }
        count++;
      }
      i++;
    }
  } else {
    const char *at;
    while (i + m <= n && (limit < 1 || count < (uint64_t)limit) &&
           (at = find_sub(d + i, n - i, e, m)) != NULL) {
      size_t j = (size_t)(at - d);
      if (count - 1 < 256) {
        pos_buf[count - 1] = j;
      }
      count++;
      i = j + m;
    }
  }
split_counted:
  if (count > (uint64_t)avant_array_max(sizeof(char *))) {
    avant_trap_array_size(sizeof(char *));
  }
  AVANT_GC_SCOPE(3);
  AVANT_GC_ROOT(0, &s);
  AVANT_GC_ROOT(1, &sep);
  AVANT_GC_ROOT(2, &a);
  a = (AvantArray *)str_array_new((int32_t)count);
  start = 0;
  if (count <= 257) {
    uint64_t k;
    for (k = 0; k + 1 < count; k++) {
      char *p = str_part(s, start, pos_buf[k] - start);
      str_array_put(a, p);
      start = pos_buf[k] + m;
    }
  } else {
    const char *at;
    i = 0;
    /* RC2: both texts' bytes are formed again after each allocation. */
    d = avant_str_bytes(s, &n);
    e = avant_str_bytes(sep, &m);
    while (i + m <= n && (uint64_t)(a->size + 1) < count &&
           (at = find_sub(d + i, n - i, e, m)) != NULL) {
      size_t j = (size_t)(at - d);
      char *p = str_part(s, start, j - start);
      str_array_put(a, p);
      d = avant_str_bytes(s, &n);
      e = avant_str_bytes(sep, &m);
      i = j + m;
      start = i;
    }
  }
  {
    char *p = str_part(s, start, n - start);
    str_array_put(a, p);
  }
  return a;
}

/* gc-lint: holds nothing (split_limit is its only statement). */
void *avant_str_split(const char *s, const char *sep) {
  return split_limit(s, sep, 0);
}

/* s.split(sep, limit): at most LIMIT fields, the last the rest of the
 * text; a LIMIT below 1 traps. */
/* gc-lint: holds nothing (split_limit is its last statement). */
void *avant_str_split_n(const char *s, const char *sep, avant_int limit) {
  if (limit < 1) {
    char msg[64];
    snprintf(msg, sizeof msg, "split limit %lld is less than 1", (long long)limit);
    avant_trap_text(msg);
  }
  return split_limit(s, sep, limit);
}

/* Splits on runs of ASCII whitespace and drops empty fields. */
void *avant_str_fields(const char *s) {
  size_t n;
  size_t i = 0;
  int32_t count = 0;
  AvantArray *a = NULL;
  if (!s) {
    s = AVANT_STR_EMPTY;
  }
  const char *d = avant_str_bytes(s, &n);
  while (i < n) {
    while (i < n && is_ascii_space((unsigned char)d[i])) {
      i++;
    }
    if (i >= n) {
      break;
    }
    count++;
    while (i < n && !is_ascii_space((unsigned char)d[i])) {
      i++;
    }
  }
  /* RC1: the text and the array are handles (as avant_str_split). */
  AVANT_GC_SCOPE(2);
  AVANT_GC_ROOT(0, &s);
  AVANT_GC_ROOT(1, &a);
  a = (AvantArray *)str_array_new(count);
  i = 0;
  while (i < n && a->size < count) {
    size_t st;
    /* RC2: the bytes are formed again after each allocation. */
    d = avant_str_bytes(s, &n);
    while (i < n && is_ascii_space((unsigned char)d[i])) {
      i++;
    }
    if (i >= n) {
      break;
    }
    st = i;
    while (i < n && !is_ascii_space((unsigned char)d[i])) {
      i++;
    }
    char *p = str_part(s, st, i - st);
    str_array_put(a, p);
  }
  return a;
}

static int utf8_valid(const unsigned char *s, size_t n) {
  size_t i = 0;
  while (i < n) {
    unsigned char c = s[i];
    uint32_t cp;
    int extra;
    if (c < 0x80) {
      i++;
      continue;
    }
    if ((c & 0xe0) == 0xc0) {
      if (c < 0xc2) {
        return 0;
      }
      extra = 1;
      cp = c & 0x1f;
    } else if ((c & 0xf0) == 0xe0) {
      extra = 2;
      cp = c & 0x0f;
    } else if ((c & 0xf8) == 0xf0) {
      if (c > 0xf4) {
        return 0;
      }
      extra = 3;
      cp = c & 0x07;
    } else {
      return 0;
    }
    if (i + (size_t)extra >= n) {
      return 0;
    }
    {
      int k;
      for (k = 1; k <= extra; k++) {
        unsigned char cc = s[i + (size_t)k];
        if ((cc & 0xc0) != 0x80) {
          return 0;
        }
        cp = (cp << 6) | (cc & 0x3f);
      }
    }
    if (extra == 2) {
      if (cp < 0x800) {
        return 0;
      }
      if (cp >= 0xd800 && cp <= 0xdfff) {
        return 0;
      }
    }
    if (extra == 3) {
      if (cp < 0x10000 || cp > 0x10ffff) {
        return 0;
      }
    }
    i += (size_t)extra + 1;
  }
  return 1;
}

char *avant_str_from_utf8(const char *s, int32_t *found) {
  size_t n;
  if (!s) {
    s = AVANT_STR_EMPTY;
  }
  const char *d = avant_str_bytes(s, &n);
  if (!utf8_valid((const unsigned char *)d, n)) {
    if (found) {
      *found = 0;
    }
    return empty_str();
  }
  if (found) {
    *found = 1;
  }
  return (char *)s;
}

static size_t utf8_char_len(const unsigned char *s, size_t n, size_t i, int *valid) {
  unsigned char c = s[i];
  uint32_t cp;
  int extra;
  int k;
  *valid = 1;
  if (c < 0x80) {
    return 1;
  }
  if ((c & 0xe0) == 0xc0 && c >= 0xc2) {
    extra = 1;
    cp = c & 0x1f;
  } else if ((c & 0xf0) == 0xe0) {
    extra = 2;
    cp = c & 0x0f;
  } else if ((c & 0xf8) == 0xf0 && c <= 0xf4) {
    extra = 3;
    cp = c & 0x07;
  } else {
    *valid = 0;
    return 1;
  }
  if (i + (size_t)extra >= n) {
    *valid = 0;
    return 1;
  }
  for (k = 1; k <= extra; k++) {
    unsigned char cc = s[i + (size_t)k];
    if ((cc & 0xc0) != 0x80) {
      *valid = 0;
      return 1;
    }
    cp = (cp << 6) | (uint32_t)(cc & 0x3f);
  }
  if (extra == 1 && cp < 0x80) {
    *valid = 0;
    return 1;
  }
  if (extra == 2 && (cp < 0x800 || (cp >= 0xd800 && cp <= 0xdfff))) {
    *valid = 0;
    return 1;
  }
  if (extra == 3 && (cp < 0x10000 || cp > 0x10ffff)) {
    *valid = 0;
    return 1;
  }
  return (size_t)extra + 1;
}

/* String.chars and Bytes.chars: one String per codepoint; invalid UTF-8
 * traps on both (String.chars used to split a bad byte
 * into a U+FFFD piece while Bytes.chars trapped; one rule now). */
static void *chars_build(const char *s, const char *type) {
  size_t n;
  size_t i = 0;
  int32_t count = 0;
  AvantArray *a = NULL;
  if (!s) {
    s = AVANT_STR_EMPTY;
  }
  const char *d = avant_str_bytes(s, &n);
  if (!utf8_valid((const unsigned char *)d, n)) {
    char msg[64];
    snprintf(msg, sizeof msg, "%s.chars needs valid UTF-8", type);
    avant_trap_text(msg);
  }
  while (i < n) {
    int valid = 0;
    size_t len = utf8_char_len((const unsigned char *)d, n, i, &valid);
    (void)valid;
    count++;
    i += len;
  }
  /* RC1: the text and the array are handles (as avant_str_split). */
  AVANT_GC_SCOPE(2);
  AVANT_GC_ROOT(0, &s);
  AVANT_GC_ROOT(1, &a);
  a = (AvantArray *)str_array_new(count);
  i = 0;
  while (i < n && a->size < count) {
    int valid = 0;
    /* RC2: the bytes are formed again after each allocation. */
    const unsigned char *b = (const unsigned char *)avant_str_bytes(s, &n);
    size_t len = utf8_char_len(b, n, i, &valid);
    char *p = valid ? dup_bytes_at(s, i, len) : dup_bytes("\xef\xbf\xbd", 3);
    str_array_put(a, p);
    i += len;
  }
  return a;
}

void *avant_str_chars(const char *s) {
  return chars_build(s, "String");
}

void *avant_bytes_chars(const char *s) {
  return chars_build(s, "Bytes");
}

/* The code point at S[I], a valid UTF-8 sequence of LEN bytes
 * (utf8_char_len). */
static avant_int utf8_decode(const unsigned char *s, size_t i, size_t len) {
  uint32_t cp;
  size_t k;
  if (len == 1) {
    return (avant_int)s[i];
  }
  cp = (uint32_t)s[i] & (len == 2 ? 0x1fu : len == 3 ? 0x0fu : 0x07u);
  for (k = 1; k < len; k++) {
    cp = (cp << 6) | (uint32_t)(s[i + k] & 0x3fu);
  }
  return (avant_int)cp;
}

/* String.code_points and Bytes.code_points: each code point's number, in
 * order, as an Array(Int); invalid UTF-8 traps as chars does. RC1: the
 * text and the array are handles across the allocations; the text's
 * bytes are formed again after them (RC2). */
static void *code_points_build(const char *s, const char *type) {
  size_t n;
  size_t i = 0;
  int32_t count = 0;
  int32_t k = 0;
  AvantArray *a = NULL;
  avant_int *buf = NULL;
  const unsigned char *d = (const unsigned char *)avant_str_bytes(s, &n);
  if (!utf8_valid(d, n)) {
    char msg[64];
    snprintf(msg, sizeof msg, "%s.code_points needs valid UTF-8", type);
    avant_trap_text(msg);
  }
  while (i < n) {
    int valid = 0;
    i += utf8_char_len(d, n, i, &valid);
    count++;
  }
  AVANT_GC_SCOPE(2);
  AVANT_GC_ROOT(0, &s);
  AVANT_GC_ROOT(1, &a);
  a = (AvantArray *)avant_alloc(sizeof(AvantArray), AVANT_TYPE_ARRAY_OBJ);
  if (count > 0) {
    buf = (avant_int *)avant_alloc((uint64_t)count * sizeof(avant_int), AVANT_TYPE_BYTES);
    avant_barrier(a);
    a->buf = buf;
    a->cap = count;
  }
  d = (const unsigned char *)avant_str_bytes(s, &n);
  i = 0;
  while (i < n && k < count) {
    int valid = 0;
    size_t len = utf8_char_len(d, n, i, &valid);
    buf[k++] = utf8_decode(d, i, len);
    i += len;
  }
  a->size = k;
  return a;
}

void *avant_str_code_points(const char *s) {
  return code_points_build(s, "String");
}

void *avant_bytes_code_points(const char *s) {
  return code_points_build(s, "Bytes");
}

/* String.from_code_point(n): the UTF-8 of one code point, 0 to 0x10FFFF
 * outside the surrogates 0xD800 to 0xDFFF; anything else traps. */
/* gc-lint: holds nothing (its input is an integer). */
char *avant_str_from_code_point(avant_int cp) {
  char b[4];
  size_t n;
  if (cp < 0 || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) {
    char msg[96];
    snprintf(msg, sizeof msg, "String.from_code_point: %lld is not a code point", (long long)cp);
    avant_trap_text(msg);
  }
  if (cp < 0x80) {
    b[0] = (char)cp;
    n = 1;
  } else if (cp < 0x800) {
    b[0] = (char)(0xc0 | (cp >> 6));
    b[1] = (char)(0x80 | (cp & 0x3f));
    n = 2;
  } else if (cp < 0x10000) {
    b[0] = (char)(0xe0 | (cp >> 12));
    b[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
    b[2] = (char)(0x80 | (cp & 0x3f));
    n = 3;
  } else {
    b[0] = (char)(0xf0 | (cp >> 18));
    b[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
    b[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
    b[3] = (char)(0x80 | (cp & 0x3f));
    n = 4;
  }
  return dup_bytes(b, n);
}

/* String.from_c(p, n) and Bytes.from_c(p, n): a copy of the N bytes of C
 * memory at P, NULs kept. The generated code traps before the call on a
 * negative N and on a NULL P with N above 0, so P is read only when N > 0. */
/* gc-lint: holds nothing (P is C memory, outside the collected heap). */
char *avant_str_from_c(const void *p, avant_int n) {
  if (n <= 0 || !p) {
    n = 0;
  }
  char *s = avant_str_alloc((uint64_t)n);
  if (n > 0) {
    memcpy(s, p, (size_t)n);
  }
  s[n] = 0;
  avant_str_tag(s);
  return s;
}

/* String.from_c(p): copy a NUL-terminated C string at non-NULL P. */
/* gc-lint: holds nothing (P is C memory, outside the collected heap). */
char *avant_str_from_c_nul(const void *p) {
  size_t n = strlen((const char *)p);
  return avant_str_from_c(p, (avant_int)n);
}

/* Allocate a tagged String of N bytes (NUL-terminated) whose payload is
 * filled immediately by avant_str_copy_bytes with no GC safepoint in
 * between. Used for inline array .to_s() so no interior pointer into a
 * GC-managed object is held across allocation. */
/* gc-lint: holds nothing (takes only an integer length). */
char *avant_str_alloc_uninit(avant_int n) {
  if (n < 0) {
    n = 0;
  }
  char *s = avant_str_alloc((uint64_t)n);
  s[n] = 0;
  avant_str_tag(s);
  return s;
}

/* Copy N bytes from P into S (non-allocating; caller ensures N <= len(S)). */
void avant_str_copy_bytes(char *s, const void *p, avant_int n) {
  if (n > 0 && p) {
    memcpy(s, p, (size_t)n);
  }
}

/* s.replace(from, to): every FROM in S, left to right and without
 * overlapping, replaced by TO; an empty FROM traps (as split's empty
 * separator does). No FROM: S itself. RC1: the three strings are handles
 * across the allocation; RC2: their bytes are formed after it. */
char *avant_str_replace(const char *s, const char *from, const char *to) {
  size_t n;
  size_t m;
  size_t k;
  size_t i = 0;
  size_t o = 0;
  uint64_t count = 0;
  uint64_t total;
  size_t pos_buf[256];
  const char *d;
  const char *f;
  const char *t;
  const char *at;
  char *p;
  if (!s) {
    s = AVANT_STR_EMPTY;
  }
  if (!from) {
    from = AVANT_STR_EMPTY;
  }
  if (!to) {
    to = AVANT_STR_EMPTY;
  }
  d = avant_str_bytes(s, &n);
  f = avant_str_bytes(from, &m);
  avant_str_bytes(to, &k);
  if (m == 0) {
    avant_trap_text("replace of an empty pattern");
  }
#if defined(__SSE2__)
  if (m == 1) {
    __m128i vc = _mm_set1_epi8(f[0]);
    while (i + 16 <= n) {
      uint32_t mask = (uint32_t)_mm_movemask_epi8(
          _mm_cmpeq_epi8(_mm_loadu_si128((const __m128i *)(d + i)), vc));
      while (mask != 0) {
        uint32_t bit = (uint32_t)__builtin_ctz(mask);
        if (count < 256) {
          pos_buf[count] = i + bit;
        }
        count++;
        mask &= mask - 1;
      }
      i += 16;
    }
  } else if (n >= m) {
    __m128i vf = _mm_set1_epi8(f[0]);
    __m128i vl = _mm_set1_epi8(f[m - 1]);
    size_t limit = n - m + 1;
    size_t next_i = 0;
    size_t blk = 0;
    while (blk + 16 <= limit) {
      __m128i bf = _mm_loadu_si128((const __m128i *)(d + blk));
      __m128i bl = _mm_loadu_si128((const __m128i *)(d + blk + m - 1));
      uint32_t mask = (uint32_t)_mm_movemask_epi8(
          _mm_and_si128(_mm_cmpeq_epi8(bf, vf), _mm_cmpeq_epi8(bl, vl)));
      while (mask != 0) {
        uint32_t bit = (uint32_t)__builtin_ctz(mask);
        size_t pos = blk + bit;
        if (pos >= next_i &&
            (m == 2 || (m == 3 ? d[pos + 1] == f[1]
                               : memcmp(d + pos + 1, f + 1, m - 2) == 0))) {
          if (count < 256) {
            pos_buf[count] = pos;
          }
          count++;
          next_i = pos + m;
        }
        mask &= mask - 1;
      }
      blk += 16;
      if (next_i > blk) {
        blk = next_i;
      }
    }
    i = (next_i > blk) ? next_i : blk;
  }
#endif
  while (i + m <= n && (at = find_sub(d + i, n - i, f, m)) != NULL) {
    size_t j = (size_t)(at - d);
    if (count < 256) {
      pos_buf[count] = j;
    }
    count++;
    i = j + m;
  }
  if (count == 0) {
    return (char *)s;
  }
  total = (uint64_t)n - count * (uint64_t)m + count * (uint64_t)k;
  p = avant_str_alloc_try(total);
  if (!p) {
    AVANT_GC_SCOPE(3);
    AVANT_GC_ROOT(0, &s);
    AVANT_GC_ROOT(1, &from);
    AVANT_GC_ROOT(2, &to);
    p = avant_str_alloc(total);
  }
  d = avant_str_bytes(s, &n);
  f = avant_str_bytes(from, &m);
  t = avant_str_bytes(to, &k);
  i = 0;
  if (count <= 256) {
    uint64_t ci;
    for (ci = 0; ci < count; ci++) {
      size_t j = pos_buf[ci];
      copy_short(p + o, d + i, j - i);
      o += j - i;
      copy_short(p + o, t, k);
      o += k;
      i = j + m;
    }
  } else {
    while (i + m <= n && (at = find_sub(d + i, n - i, f, m)) != NULL) {
      size_t j = (size_t)(at - d);
      copy_short(p + o, d + i, j - i);
      o += j - i;
      copy_short(p + o, t, k);
      o += k;
      i = j + m;
    }
  }
  copy_short(p + o, d + i, n - i);
  o += n - i;
  p[o] = 0;
  avant_str_tag(p);
  return p;
}

/* s.repeat(n): N copies of S one after another; a negative N traps. RC1:
 * S is a handle across the allocation. */
char *avant_str_repeat(const char *s, avant_int count) {
  size_t n;
  uint64_t total;
  size_t i;
  const char *d;
  char *p;
  if (!s) {
    s = AVANT_STR_EMPTY;
  }
  if (count < 0) {
    avant_trap_negative(count, 2);
  }
  avant_str_bytes(s, &n);
  if (count == 0 || n == 0) {
    return empty_str();
  }
  if (count == 1) {
    return (char *)s;
  }
  if (__builtin_mul_overflow((uint64_t)n, (uint64_t)count, &total)) {
    total = UINT64_MAX;
  }
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &s);
  p = avant_str_alloc(total);
  d = avant_str_bytes(s, &n);
  for (i = 0; i < (size_t)count; i++) {
    memcpy(p + i * n, d, n);
  }
  p[total] = 0;
  avant_str_tag(p);
  return p;
}

/* s.pad_left(width, fill) (LEFT 1) and s.pad_right(width, fill) (LEFT
 * 0): S with the byte FILL added before or after it up to WIDTH bytes; S
 * itself when it has WIDTH bytes or more. A FILL outside 0..255 traps.
 * RC1: S is a handle across the allocation. */
char *avant_str_pad(const char *s, avant_int width, avant_int fill, int32_t left) {
  size_t n;
  size_t extra;
  const char *d;
  char *p;
  if (!s) {
    s = AVANT_STR_EMPTY;
  }
  if ((uint64_t)fill > 255u) {
    avant_trap_byte(fill);
  }
  avant_str_bytes(s, &n);
  if (width <= 0 || (uint64_t)width <= (uint64_t)n) {
    return (char *)s;
  }
  extra = (size_t)width - n;
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &s);
  p = avant_str_alloc((uint64_t)width);
  d = avant_str_bytes(s, &n);
  if (left) {
    memset(p, (unsigned char)fill, extra);
    memcpy(p + extra, d, n);
  } else {
    memcpy(p, d, n);
    memset(p + n, (unsigned char)fill, extra);
  }
  p[width] = 0;
  avant_str_tag(p);
  return p;
}

/* s.to_ascii_lower() (UPPER 0) and s.to_ascii_upper() (UPPER 1): S with
 * each ASCII letter changed to the other case (A-Z to a-z, or a-z to
 * A-Z) and every other byte kept, so a UTF-8 text stays valid and keeps
 * its size; S itself when no byte changes. RC1: S is a handle across the
 * allocation. */
char *avant_str_ascii_case(const char *s, int32_t upper) {
  size_t n;
  size_t i = 0;
  size_t first;
  const char *d;
  char *p;
  unsigned char from = upper ? 'a' : 'A';
  if (!s) {
    s = AVANT_STR_EMPTY;
  }
  d = avant_str_bytes(s, &n);
#if defined(__SSE2__)
  __m128i vbias = _mm_set1_epi8((char)(from + 128u));
  __m128i vlim = _mm_set1_epi8((char)(-102));
  __m128i vflip = _mm_set1_epi8(0x20);
  while (i + 16 <= n) {
    __m128i v = _mm_loadu_si128((const __m128i *)(d + i));
    __m128i cmp = _mm_cmplt_epi8(_mm_sub_epi8(v, vbias), vlim);
    if (_mm_movemask_epi8(cmp) != 0) {
      break;
    }
    i += 16;
  }
#endif
  for (; i < n; i++) {
    if ((unsigned char)((unsigned char)d[i] - from) < 26u) {
      break;
    }
  }
  if (i == n) {
    return (char *)s;
  }
  first = i;
  p = avant_str_alloc_try((uint64_t)n);
  if (!p) {
    AVANT_GC_SCOPE(1);
    AVANT_GC_ROOT(0, &s);
    p = avant_str_alloc((uint64_t)n);
  }
  d = avant_str_bytes(s, &n);
  if (first > 0) {
    memcpy(p, d, first);
  }
  i = first;
#if defined(__SSE2__)
  while (i + 16 <= n) {
    __m128i v = _mm_loadu_si128((const __m128i *)(d + i));
    __m128i cmp = _mm_cmplt_epi8(_mm_sub_epi8(v, vbias), vlim);
    _mm_storeu_si128((__m128i *)(p + i), _mm_xor_si128(v, _mm_and_si128(cmp, vflip)));
    i += 16;
  }
#endif
  for (; i < n; i++) {
    unsigned char c = (unsigned char)d[i];
    p[i] = (char)((unsigned char)(c - from) < 26u ? c ^ 0x20 : c);
  }
  p[n] = 0;
  avant_str_tag(p);
  return p;
}

/* s.delete_prefix(p) (SUFFIX 0) and s.delete_suffix(p) (SUFFIX 1): S
 * without P at its start (or its end), a view or a copy as a slice is;
 * S itself when it does not start (or end) with P, or P is empty. */
/* gc-lint: holds nothing (str_part is its only allocation and its last call). */
char *avant_str_delete_affix(const char *s, const char *pat, int32_t suffix) {
  size_t n;
  size_t m;
  const char *d;
  const char *e;
  if (!s) {
    s = AVANT_STR_EMPTY;
  }
  if (!pat) {
    pat = AVANT_STR_EMPTY;
  }
  d = avant_str_bytes(s, &n);
  e = avant_str_bytes(pat, &m);
  if (m == 0 || m > n) {
    return (char *)s;
  }
  if (suffix) {
    if (memcmp(d + n - m, e, m) != 0) {
      return (char *)s;
    }
    return str_part(s, 0, n - m);
  }
  if (memcmp(d, e, m) != 0) {
    return (char *)s;
  }
  return str_part(s, m, n - m);
}

/* s.lines(): the lines of S, each ended by "\n" or "\r\n" (the ending
 * not kept); a last line without an ending is a line, and a final ending
 * adds no empty line: "a\nb\n" and "a\r\nb" are ["a", "b"], "" is [],
 * "\n" is [""]. A "\r" alone ends no line. RC1: the text and the array
 * are handles across each line's allocation; RC2: the bytes are formed
 * again after it. */
void *avant_str_lines(const char *s) {
  size_t n;
  size_t start = 0;
  int32_t count = 0;
  const char *d;
  const char *nl;
  AvantArray *a = NULL;
  if (!s) {
    s = AVANT_STR_EMPTY;
  }
  d = avant_str_bytes(s, &n);
  while (start < n) {
    nl = (const char *)memchr(d + start, '\n', n - start);
    count++;
    if (!nl) {
      break;
    }
    start = (size_t)(nl - d) + 1;
  }
  AVANT_GC_SCOPE(2);
  AVANT_GC_ROOT(0, &s);
  AVANT_GC_ROOT(1, &a);
  a = (AvantArray *)str_array_new(count);
  start = 0;
  d = avant_str_bytes(s, &n);
  while (start < n) {
    size_t stop;
    size_t next;
    nl = (const char *)memchr(d + start, '\n', n - start);
    if (nl) {
      stop = (size_t)(nl - d);
      next = stop + 1;
      if (stop > start && d[stop - 1] == '\r') {
        stop--;
      }
    } else {
      stop = n;
      next = n;
    }
    {
      char *p = str_part(s, start, stop - start);
      str_array_put(a, p);
    }
    d = avant_str_bytes(s, &n);
    start = next;
  }
  return a;
}

/* xs.join(sep) of an Array(String): the elements in order with SEP
 * between them; an empty array is "", one element is that element. RC1:
 * the array and the separator are handles across the allocation; RC2:
 * every element's bytes are formed after it. */
char *avant_str_join(void *arr, const char *sep) {
  AvantArray *a = (AvantArray *)arr;
  size_t m;
  size_t n;
  uint64_t total = 0;
  int32_t i;
  int32_t sz;
  size_t o = 0;
  const char *e;
  char **items;
  char *p;
  if (!sep) {
    sep = AVANT_STR_EMPTY;
  }
  if (!a || a->size <= 0) {
    return empty_str();
  }
  sz = a->size;
  items = (char **)a->buf;
  if (sz == 1) {
    char *only = items[0];
    return only ? only : empty_str();
  }
  avant_str_bytes(sep, &m);
  for (i = 0; i < sz; i++) {
    avant_str_bytes(items[i], &n);
    total += (uint64_t)n;
  }
  total += (uint64_t)m * (uint64_t)(sz - 1);
  p = avant_str_alloc_try(total);
  if (!p) {
    AVANT_GC_SCOPE(2);
    AVANT_GC_ROOT(0, &a);
    AVANT_GC_ROOT(1, &sep);
    p = avant_str_alloc(total);
  }
  items = (char **)a->buf;
  e = avant_str_bytes(sep, &m);
  {
    const char *d = avant_str_bytes(items[0], &n);
    copy_short(p, d, n);
    o = n;
  }
  if (m == 0) {
    for (i = 1; i < sz; i++) {
      const char *d = avant_str_bytes(items[i], &n);
      copy_short(p + o, d, n);
      o += n;
    }
  } else if (m == 1) {
    char sc = e[0];
    for (i = 1; i < sz; i++) {
      const char *d = avant_str_bytes(items[i], &n);
      p[o++] = sc;
      copy_short(p + o, d, n);
      o += n;
    }
  } else {
    for (i = 1; i < sz; i++) {
      const char *d = avant_str_bytes(items[i], &n);
      copy_short(p + o, e, m);
      o += m;
      copy_short(p + o, d, n);
      o += n;
    }
  }
  p[o] = 0;
  avant_str_tag(p);
  return p;
}

/* Sited wrappers for trappable string/bytes operations. */
/* gc-lint: holds nothing (returns callee result directly). */
char *avant_str_repeat_byte_at(avant_int b, avant_int n, int32_t site) {
  avant_trap_set_site(site);
  char *r = avant_str_repeat_byte(b, n);
  avant_trap_clear_site();
  return r;
}

/* gc-lint: holds nothing (returns callee result directly). */
char *avant_str_repeat_at(const char *s, avant_int count, int32_t site) {
  avant_trap_set_site(site);
  char *r = avant_str_repeat(s, count);
  avant_trap_clear_site();
  return r;
}

/* gc-lint: holds nothing (returns callee result directly). */
char *avant_str_fmt_float_at(double v, avant_int prec, int32_t site) {
  avant_trap_set_site(site);
  char *r = avant_str_fmt_float(v, prec);
  avant_trap_clear_site();
  return r;
}

/* gc-lint: holds nothing (returns callee result directly). */
char *avant_str_from_code_point_at(avant_int cp, int32_t site) {
  avant_trap_set_site(site);
  char *r = avant_str_from_code_point(cp);
  avant_trap_clear_site();
  return r;
}

/* gc-lint: holds nothing (returns callee result directly). */
void *avant_bytes_code_points_at(const char *s, int32_t site) {
  avant_trap_set_site(site);
  void *r = avant_bytes_code_points(s);
  avant_trap_clear_site();
  return r;
}

/* gc-lint: holds nothing (returns callee result directly). */
void *avant_str_code_points_at(const char *s, int32_t site) {
  avant_trap_set_site(site);
  void *r = avant_str_code_points(s);
  avant_trap_clear_site();
  return r;
}

/* gc-lint: holds nothing (returns callee result directly). */
void *avant_str_chars_at(const char *s, int32_t site) {
  avant_trap_set_site(site);
  void *r = avant_str_chars(s);
  avant_trap_clear_site();
  return r;
}

/* gc-lint: holds nothing (returns callee result directly). */
void *avant_bytes_chars_at(const char *s, int32_t site) {
  avant_trap_set_site(site);
  void *r = avant_bytes_chars(s);
  avant_trap_clear_site();
  return r;
}

int32_t avant_str_parse_i32_at(const char *s, avant_int base, int32_t *ok, int32_t site) {
  avant_trap_set_site(site);
  int32_t r = avant_str_parse_i32(s, base, ok);
  avant_trap_clear_site();
  return r;
}

int64_t avant_str_parse_i64_at(const char *s, avant_int base, int32_t *ok, int32_t site) {
  avant_trap_set_site(site);
  int64_t r = avant_str_parse_i64(s, base, ok);
  avant_trap_clear_site();
  return r;
}

uint64_t avant_str_parse_u64_at(const char *s, avant_int base, int32_t *ok, int32_t site) {
  avant_trap_set_site(site);
  uint64_t r = avant_str_parse_u64(s, base, ok);
  avant_trap_clear_site();
  return r;
}

/* gc-lint: holds nothing (returns callee result directly). */
void *avant_str_split_at(const char *s, const char *sep, int32_t site) {
  avant_trap_set_site(site);
  void *r = avant_str_split(s, sep);
  avant_trap_clear_site();
  return r;
}

/* gc-lint: holds nothing (returns callee result directly). */
void *avant_str_split_n_at(const char *s, const char *sep, avant_int limit, int32_t site) {
  avant_trap_set_site(site);
  void *r = avant_str_split_n(s, sep, limit);
  avant_trap_clear_site();
  return r;
}

/* gc-lint: holds nothing (returns callee result directly). */
char *avant_str_replace_at(const char *s, const char *from, const char *to, int32_t site) {
  avant_trap_set_site(site);
  char *r = avant_str_replace(s, from, to);
  avant_trap_clear_site();
  return r;
}
