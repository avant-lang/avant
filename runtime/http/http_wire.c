/* pthread_condattr_setclock, as the collector's units have it. */
#define _GNU_SOURCE
#define _DEFAULT_SOURCE
#include "avant_rt.h"
#include "avant_gc.h"
#include "http_transport.c"
#include "http_parse.c"

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <netinet/tcp.h>
#include <linux/sockios.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#ifdef LIBUS_USE_EPOLL
#include <sys/timerfd.h>
#endif
#include <time.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

/* The address conversion is called through its plain symbol. With
   _FORTIFY_SOURCE, glibc 2.42's headers route inet_ntop to
   __inet_ntop_chk, which exists only from glibc 2.42, and the runtime is
   linked into every user program, which must run on glibc 2.38. The
   fortified form only checks that the destination is as large as the
   address family needs; the call below passes INET6_ADDRSTRLEN with its
   size. */
extern const char *avant_inet_ntop(int af, const void *restrict src, char *restrict dst,
                                   socklen_t size) __asm__("inet_ntop");

/* std.http backing: a cleartext HTTP/1.1 server and a blocking fetch
 * primitive on the built-in epoll transport, with `http_parse.c` for request and response
 * parsing. The Avant side owns routing and handler values; this file
 * owns sockets, buffers, and the wire format. No request state lives in
 * globals: a parsed request is a stack value handed to the Avant
 * dispatch callback, which copies what it keeps before returning.
 * Failure is reported through the thread-local status, in the
 * zlib/base64/json shape. */

/* 0 ok, 1 listen/connect failure, 2 timeout, 3 invalid message,
 * 4 allocation failure. */
static __thread int32_t g_http_status;

avant_int avant_http_take_status(void) {
  int32_t code = g_http_status;
  g_http_status = 0;
  return code;
}

static void set_status(int32_t code) {
  g_http_status = code;
}

#define HTTP_MAX_HEADERS 64
#define HTTP_MAX_HEADER_BLOCK 16384

/* uSockets calls a loop's wakeup and a timer's callback through a pointer
 * of its own internal type, void (*)(struct us_internal_callback_t *),
 * with the loop (a wakeup) or the timer as the argument: a function
 * defined to take a struct us_loop_t * or a struct us_timer_t * and
 * called so is undefined behaviour by C's rules (-fsanitize=function
 * reports it, a control-flow-integrity build stops on it). Each such
 * callback here takes the internal type and converts inside; these give
 * it to the library under the type its setter names. */
#define US_LOOP_CB(f) ((void (*)(struct us_loop_t *))(void (*)(struct us_internal_callback_t *))(f))
#define US_TIMER_CB(f) ((void (*)(struct us_timer_t *))(void (*)(struct us_internal_callback_t *))(f))

/* RC1: P (a C buffer, or an address inside a heap Bytes such as the
 * packed headers, which its slot relocates with its offset) is a handle
 * across the allocation. */
/* Allocate a fresh tagged String/Bytes of n bytes, skipping zero-fill on large
 * allocations because the caller immediately fills all n bytes + NUL. */
static inline char *http_alloc_bytes(size_t n) {
  char *out = avant_str_alloc_try((uint64_t)n);
  if (__builtin_expect(out != NULL, 1)) {
    return out;
  }
  avant_size_check((uint64_t)n, AVANT_SIZE_STRING);
  return (char *)avant_alloc_unzeroed((uint64_t)n + 1u, AVANT_TYPE_BYTES);
}

static char *make_string(const char *p, size_t n) {
  char *out;
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &p);
  out = http_alloc_bytes(n);
  if (n > 0) {
    memcpy(out, p, n);
  }
  out[n] = 0;
  avant_str_tag(out);
  return out;
}

static char *make_bytes(const char *p, size_t n) {
  char *out;
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &p);
  out = http_alloc_bytes(n);
  if (n > 0) {
    memcpy(out, p, n);
  }
  out[n] = 0;
  avant_str_tag(out);
  return out;
}

/* Packed Headers: a uint32 count, then count records of
 * (name_off, name_len, value_off, value_len), then the raw header
 * block the offsets point into. One collector Bytes per header set;
 * lookups materialize a String only for the value actually taken.
 * A received request's set also carries its peer's address (PEER, its
 * length and 16 bytes) after the raw block, PACKED_PEER set in the count
 * word: Request.peer reads it from there, so a request pays for its
 * peer neither a call nor a field. */
#define PACKED_PEER 0x80000000u
static char *build_packed_headers(struct phr_header *headers, size_t count,
                                  const char *raw, size_t raw_len,
                                  const unsigned char *peer) {
  size_t total = 4 + count * 16 + raw_len + (peer ? 17 : 0);
  char *out;
  uint32_t *words;
  size_t i;
  /* RC1/RC2: RAW (a heap string or a C buffer) is a handle across the
   * allocation; the header offsets are taken against its address before
   * the allocation (RAW0, never dereferenced), which the parsed headers
   * name. */
  const char *raw0 = raw;
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &raw);
  out = avant_str_alloc((uint64_t)total);
  words = (uint32_t *)out;
  words[0] = (uint32_t)count | (peer ? PACKED_PEER : 0);
  for (i = 0; i < count; i++) {
    words[1 + i * 4 + 0] = (uint32_t)(headers[i].name - raw0);
    words[1 + i * 4 + 1] = (uint32_t)headers[i].name_len;
    words[1 + i * 4 + 2] = (uint32_t)(headers[i].value - raw0);
    words[1 + i * 4 + 3] = (uint32_t)headers[i].value_len;
  }
  if (raw_len > 0) {
    memcpy(out + 4 + count * 16, raw, raw_len);
  }
  if (peer) {
    memcpy(out + total - 17, peer, 17);
  }
  out[total] = 0;
  avant_str_tag(out);
  return out;
}

/* The packed form of a header block built in memory ("Name: value\r\n"
 * lines, each checked as Response.header checks it): a Request made by
 * Request.new, the headers of a Response built in code. */
/* gc-lint: holds nothing (build_packed_headers roots the block and takes
 * the offsets before it allocates; only C memory is read after it). */
char *avant_http_headers_pack(const char *block) {
  size_t n = avant_str_n(block);
  size_t count = 0;
  size_t i;
  struct phr_header *hs;
  char *out;
  for (i = 0; i + 1 < n; i++) {
    if (block[i] == '\r' && block[i + 1] == '\n') {
      count++;
    }
  }
  hs = (struct phr_header *)calloc(count ? count : 1, sizeof(struct phr_header));
  if (!hs) {
    avant_trap_text("out of memory building a header set");
  }
  {
    size_t at = 0;
    size_t k = 0;
    while (at < n && k < count) {
      size_t colon = at;
      size_t end;
      while (colon < n && block[colon] != ':') {
        colon++;
      }
      end = colon;
      while (end + 1 < n && !(block[end] == '\r' && block[end + 1] == '\n')) {
        end++;
      }
      hs[k].name = block + at;
      hs[k].name_len = colon - at;
      at = colon + 1;
      while (at < end && (block[at] == ' ' || block[at] == '\t')) {
        at++;
      }
      hs[k].value = block + at;
      hs[k].value_len = end > at ? end - at : 0;
      k++;
      at = end + 2;
    }
  }
  out = build_packed_headers(hs, count, block, n, NULL);
  free(hs);
  return out;
}

static int hex_val(unsigned char ch) {
  if (ch >= '0' && ch <= '9') { return ch - '0'; }
  if (ch >= 'a' && ch <= 'f') { return ch - 'a' + 10; }
  if (ch >= 'A' && ch <= 'F') { return ch - 'A' + 10; }
  return -1;
}

static int ws_utf8_valid(const unsigned char *p, size_t n);

/* The UTF-8 sequence at p[0..n), n >= 1: its length when it is a valid
 * scalar value's, else minus the length of its maximal subpart (the
 * longest start of it that could still begin a valid sequence, at least
 * the one byte): Unicode's "substitution of maximal subparts", which the
 * WHATWG Encoding standard's decoder and Python's errors="replace" use,
 * so a truncated sequence is one U+FFFD and not one per byte. The second
 * byte's range depends on the first (Unicode 3.9, table 3-7). */
static int utf8_seq(const unsigned char *p, size_t n) {
  unsigned char c0 = p[0];
  int len;
  unsigned char lo = 0x80, hi = 0xbf;
  int i;
  if (c0 < 0x80) { return 1; }
  if (c0 >= 0xc2 && c0 <= 0xdf) { len = 2; }
  else if (c0 >= 0xe0 && c0 <= 0xef) {
    len = 3;
    if (c0 == 0xe0) { lo = 0xa0; }
    if (c0 == 0xed) { hi = 0x9f; }
  } else if (c0 >= 0xf0 && c0 <= 0xf4) {
    len = 4;
    if (c0 == 0xf0) { lo = 0x90; }
    if (c0 == 0xf4) { hi = 0x8f; }
  } else {
    return -1;
  }
  for (i = 1; i < len; i++) {
    unsigned char c;
    if ((size_t)i >= n) { return -i; }
    c = p[i];
    if (i == 1 ? (c < lo || c > hi) : (c & 0xc0) != 0x80) { return -i; }
  }
  return len;
}

/* Percent-decodes p[0..n) into out, which has room for 3 * n bytes;
 * '+' is a space when plus is set (application/x-www-form-urlencoded).
 * A '%' not followed by two hex digits is kept as it is. The decoded
 * bytes are read as UTF-8, each maximal subpart of an invalid sequence
 * (utf8_seq) replaced by one U+FFFD (three bytes). Returns the length. */
static size_t pct_decode(const char *p, size_t n, char *out, int plus) {
  /* Fast path: plain ASCII with no '%' (and no '+' when plus is set) is
   * already valid UTF-8 and needs no percent decoding. */
  {
    size_t k = 0;
    while (k < n) {
      unsigned char ch = (unsigned char)p[k];
      if (ch >= 0x80 || ch == '%' || (plus && ch == '+')) {
        break;
      }
      out[k] = (char)ch;
      k++;
    }
    if (k == n) {
      return n;
    }
  }
  unsigned char small[256];
  unsigned char *raw = n <= sizeof small ? small : (unsigned char *)malloc(n);
  size_t i = 0;
  size_t r = 0;
  size_t at = 0;
  size_t m = 0;
  if (!raw) {
    avant_trap_text("out of memory decoding a URL component");
  }
  while (i < n) {
    unsigned char ch = (unsigned char)p[i];
    if (ch == '%' && i + 2 < n && hex_val((unsigned char)p[i + 1]) >= 0 &&
        hex_val((unsigned char)p[i + 2]) >= 0) {
      raw[r++] = (unsigned char)(hex_val((unsigned char)p[i + 1]) * 16 +
                                 hex_val((unsigned char)p[i + 2]));
      i += 3;
    } else {
      raw[r++] = ch == '+' && plus ? ' ' : ch;
      i++;
    }
  }
  while (at < r) {
    int len = utf8_seq(raw + at, r - at);
    if (len > 0) {
      memcpy(out + m, raw + at, (size_t)len);
      m += (size_t)len;
      at += (size_t)len;
    } else {
      out[m++] = (char)0xef;
      out[m++] = (char)0xbf;
      out[m++] = (char)0xbd;
      at += (size_t)-len;
    }
  }
  if (raw != small) {
    free(raw);
  }
  return m;
}

/* A query string's (or a form body's) parameters, decoded, in the packed
 * form of a header set: '&' separates them, the first '=' a name from its
 * value (none: an empty value), empty pieces are skipped. */
/* gc-lint: holds nothing (the decoded block is C memory; the text is not
 * read after build_packed_headers allocates). */
char *avant_http_params_pack(const char *text) {
  size_t n = avant_str_n(text);
  size_t count = 0;
  size_t i;
  size_t at;
  size_t m = 0;
  struct phr_header hs_stk[32];
  char block_stk[512];
  struct phr_header *hs;
  char *block;
  char *out;
  for (i = 0; i <= n; i++) {
    if (i == n || text[i] == '&') {
      count++;
    }
  }
  hs = count <= 32 ? hs_stk : (struct phr_header *)calloc(count, sizeof(struct phr_header));
  block = (3 * n + 1 <= sizeof block_stk) ? block_stk : (char *)malloc(3 * n + 1);
  if (!hs || !block) {
    if (hs != hs_stk) { free(hs); }
    if (block != block_stk) { free(block); }
    avant_trap_text("out of memory parsing a query");
  }
  count = 0;
  at = 0;
  for (i = 0; i <= n; i++) {
    if (i == n || text[i] == '&') {
      size_t eq = at;
      if (i > at) {
        while (eq < i && text[eq] != '=') {
          eq++;
        }
        hs[count].name = block + m;
        hs[count].name_len = pct_decode(text + at, eq - at, block + m, 1);
        m += hs[count].name_len;
        hs[count].value = block + m;
        hs[count].value_len = eq < i ? pct_decode(text + eq + 1, i - eq - 1, block + m, 1) : 0;
        m += hs[count].value_len;
        count++;
      }
      at = i + 1;
    }
  }
  out = build_packed_headers(hs, count, block, m, NULL);
  if (hs != hs_stk) { free(hs); }
  if (block != block_stk) { free(block); }
  return out;
}

/* A URL component percent-decoded (a path segment: '+' stays '+'), read
 * as UTF-8 with U+FFFD for what is not. */
/* gc-lint: holds nothing (the decoded text is C memory; the argument is
 * not read after make_string allocates). */
char *avant_http_decode_component(const char *text) {
  size_t n = avant_str_n(text);
  char *buf = (char *)malloc(3 * n + 1);
  size_t m;
  char *out;
  if (!buf) {
    avant_trap_text("out of memory decoding a URL component");
  }
  m = pct_decode(text, n, buf, 0);
  out = make_string(buf, m);
  free(buf);
  return out;
}

static uint32_t packed_count(const char *data, size_t n) {
  if (!data || n < 4) {
    return 0;
  }
  return ((uint32_t *)(void *)data)[0] & ~PACKED_PEER;
}

static const char *packed_raw(const char *data, uint32_t count) {
  return data + 4 + (size_t)count * 16;
}

static int ascii_ieq(const char *a, size_t an, const char *b, size_t bn) {
  size_t i;
  if (an != bn) {
    return 0;
  }
  for (i = 0; i < an; i++) {
    char x = a[i];
    char y = b[i];
    if (x >= 'A' && x <= 'Z') {
      x = (char)(x + 32);
    }
    if (y >= 'A' && y <= 'Z') {
      y = (char)(y + 32);
    }
    if (x != y) {
      return 0;
    }
  }
  return 1;
}

avant_int avant_http_header_count(const char *data) {
  return (int32_t)packed_count(data, avant_str_n(data));
}

avant_int avant_http_header_has(const char *data, const char *name) {
  size_t n = avant_str_n(data);
  size_t name_len = avant_str_n(name);
  uint32_t count = packed_count(data, n);
  const uint32_t *words = (const uint32_t *)(const void *)data;
  const char *raw;
  uint32_t i;
  if (!data || count == 0) {
    return 0;
  }
  raw = packed_raw(data, count);
  for (i = 0; i < count; i++) {
    uint32_t off = words[1 + i * 4];
    uint32_t len = words[1 + i * 4 + 1];
    if (ascii_ieq(raw + off, len, name, name_len)) {
      return 1;
    }
  }
  return 0;
}

/* The index-th value for `name`, or status 1 when there is none. */
char *avant_http_header_at(const char *data, const char *name, avant_int index) {
  size_t n = avant_str_n(data);
  size_t name_len = avant_str_n(name);
  uint32_t count = packed_count(data, n);
  const uint32_t *words = (const uint32_t *)(const void *)data;
  const char *raw;
  uint32_t i;
  int32_t seen = 0;
  set_status(0);
  if (!data || count == 0) {
    set_status(1);
    return avant_str_empty();
  }
  raw = packed_raw(data, count);
  for (i = 0; i < count; i++) {
    uint32_t noff = words[1 + i * 4];
    uint32_t nlen = words[1 + i * 4 + 1];
    if (ascii_ieq(raw + noff, nlen, name, name_len)) {
      if (seen == index) {
        uint32_t voff = words[1 + i * 4 + 2];
        uint32_t vlen = words[1 + i * 4 + 3];
        return make_string(raw + voff, vlen);
      }
      seen++;
    }
  }
  set_status(1);
  return avant_str_empty();
}

/* As avant_http_header_has and _at, with names compared exactly (a
 * query parameter's name has a case). */
avant_int avant_http_param_has(const char *data, const char *name) {
  size_t name_len = avant_str_n(name);
  uint32_t count = packed_count(data, avant_str_n(data));
  const uint32_t *words = (const uint32_t *)(const void *)data;
  const char *raw;
  uint32_t i;
  if (!data || count == 0) {
    return 0;
  }
  raw = packed_raw(data, count);
  for (i = 0; i < count; i++) {
    if (words[1 + i * 4 + 1] == name_len && memcmp(raw + words[1 + i * 4], name, name_len) == 0) {
      return 1;
    }
  }
  return 0;
}

char *avant_http_param_at(const char *data, const char *name, avant_int index) {
  size_t name_len = avant_str_n(name);
  uint32_t count = packed_count(data, avant_str_n(data));
  const uint32_t *words = (const uint32_t *)(const void *)data;
  const char *raw;
  uint32_t i;
  int64_t seen = 0;
  set_status(0);
  if (data && count > 0) {
    raw = packed_raw(data, count);
    for (i = 0; i < count; i++) {
      if (words[1 + i * 4 + 1] == name_len && memcmp(raw + words[1 + i * 4], name, name_len) == 0) {
        if (seen == index) {
          return make_string(raw + words[1 + i * 4 + 2], words[1 + i * 4 + 3]);
        }
        seen++;
      }
    }
  }
  set_status(1);
  return avant_str_empty();
}

/* The index of the first header at or after `from` named `name` (without
 * case), -1 when there is none: Headers.get_all walks the set once with
 * it. */
avant_int avant_http_header_next(const char *data, const char *name, avant_int from) {
  size_t name_len = avant_str_n(name);
  uint32_t count = packed_count(data, avant_str_n(data));
  const uint32_t *words = (const uint32_t *)(const void *)data;
  const char *raw;
  uint32_t i;
  if (!data || from < 0 || (uint64_t)from >= count) {
    return -1;
  }
  raw = packed_raw(data, count);
  for (i = (uint32_t)from; i < count; i++) {
    if (ascii_ieq(raw + words[1 + i * 4], words[1 + i * 4 + 1], name, name_len)) {
      return (avant_int)i;
    }
  }
  return -1;
}

/* As avant_http_header_next, the name compared exactly (Params.get_all). */
avant_int avant_http_param_next(const char *data, const char *name, avant_int from) {
  size_t name_len = avant_str_n(name);
  uint32_t count = packed_count(data, avant_str_n(data));
  const uint32_t *words = (const uint32_t *)(const void *)data;
  const char *raw;
  uint32_t i;
  if (!data || from < 0 || (uint64_t)from >= count) {
    return -1;
  }
  raw = packed_raw(data, count);
  for (i = (uint32_t)from; i < count; i++) {
    if (words[1 + i * 4 + 1] == name_len && memcmp(raw + words[1 + i * 4], name, name_len) == 0) {
      return (avant_int)i;
    }
  }
  return -1;
}

char *avant_http_header_name_at(const char *data, avant_int index) {
  size_t n = avant_str_n(data);
  uint32_t count = packed_count(data, n);
  const uint32_t *words = (const uint32_t *)(const void *)data;
  const char *raw;
  set_status(0);
  if (!data || index < 0 || (uint64_t)index >= count) {
    set_status(1);
    return avant_str_empty();
  }
  raw = packed_raw(data, count);
  return make_string(raw + words[1 + (uint32_t)index * 4],
                     words[1 + (uint32_t)index * 4 + 1]);
}

char *avant_http_header_value_at(const char *data, avant_int index) {
  size_t n = avant_str_n(data);
  uint32_t count = packed_count(data, n);
  const uint32_t *words = (const uint32_t *)(const void *)data;
  const char *raw;
  set_status(0);
  if (!data || index < 0 || (uint64_t)index >= count) {
    set_status(1);
    return avant_str_empty();
  }
  raw = packed_raw(data, count);
  return make_string(raw + words[1 + (uint32_t)index * 4 + 2],
                     words[1 + (uint32_t)index * 4 + 3]);
}

/* Direct single-parameter lookup on a raw query string: avoids packing all
 * parameters into a GC Bytes blob when only one parameter is requested.
 * Matches Params.parse + Params.get semantics identically (exact decoded key
 * match, first occurrence, '+' -> space, '%XX' + UTF-8 replacement).
 * Sets status 0 on match, status 1 when absent. */
/* gc-lint: holds nothing (decoded value is copied into C stack/heap memory
 * before make_string, and neither query nor name is touched after). */
char *avant_http_param_get(const char *query, const char *name) {
  size_t qlen = avant_str_n(query);
  size_t nlen = avant_str_n(name);
  size_t i = 0;
  set_status(0);
  if (!query || qlen == 0) {
    set_status(1);
    return avant_str_empty();
  }
  while (i < qlen) {
    size_t start = i;
    size_t eq = qlen;
    size_t klen, vlen;
    const char *kp, *vp;
    int key_plain = 1;
    int matched = 0;
    while (i < qlen && query[i] != '&') {
      if (query[i] == '=' && eq == qlen) {
        eq = i;
      }
      i++;
    }
    if (i == start) {
      i++;
      continue;
    }
    kp = query + start;
    klen = (eq < i) ? (eq - start) : (i - start);
    for (size_t j = 0; j < klen; j++) {
      unsigned char c = (unsigned char)kp[j];
      if (c == '%' || c == '+' || c >= 0x80) {
        key_plain = 0;
        break;
      }
    }
    if (key_plain) {
      matched = (klen == nlen && (nlen == 0 || memcmp(kp, name, nlen) == 0));
    } else {
      char kstk[256];
      size_t need = 3 * klen + 1;
      char *kbuf = need <= sizeof kstk ? kstk : (char *)malloc(need);
      if (!kbuf) {
        avant_trap_text("out of memory decoding query parameter");
      }
      size_t kdlen = pct_decode(kp, klen, kbuf, 1);
      matched = (kdlen == nlen && (nlen == 0 || memcmp(kbuf, name, nlen) == 0));
      if (kbuf != kstk) {
        free(kbuf);
      }
    }
    if (matched) {
      if (eq >= i) {
        return avant_str_empty();
      }
      vp = query + eq + 1;
      vlen = i - (eq + 1);
      if (vlen == 0) {
        return avant_str_empty();
      }
      char vstk[256];
      if (vlen <= sizeof vstk) {
        int vplain = 1;
        for (size_t j = 0; j < vlen; j++) {
          unsigned char c = (unsigned char)vp[j];
          if (c == '%' || c == '+' || c >= 0x80) {
            vplain = 0;
            break;
          }
          vstk[j] = (char)c;
        }
        if (vplain) {
          return make_string(vstk, vlen);
        }
      }
      size_t vneed = 3 * vlen + 1;
      char *vbuf = vneed <= sizeof vstk ? vstk : (char *)malloc(vneed);
      if (!vbuf) {
        avant_trap_text("out of memory decoding query parameter");
      }
      size_t vdlen = pct_decode(vp, vlen, vbuf, 1);
      char *out = make_string(vbuf, vdlen);
      if (vbuf != vstk) {
        free(vbuf);
      }
      return out;
    }
    if (i < qlen) {
      i++;
    }
  }
  set_status(1);
  return avant_str_empty();
}

