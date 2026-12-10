#include "avant_rt.h"
#include "avant_gc.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <zlib.h>

/* 0 ok, 1 bad input, 2 the result would pass the size limit (memory
 * running out inside zlib stops the program: zlib_out_of_memory). Thread-local so a
 * returning call can hand back the bytes and the status separately. */
static __thread int32_t g_zlib_status;

static void set_status(int32_t code) {
  g_zlib_status = code;
}

/* zlib could not allocate its own state (Z_MEM_ERROR, from compress or
 * uncompress): memory ran out, which stops the program as any allocation
 * of the runtime's does, one line after what the program printed, status
 * 1. It is not a failure of the data: too_large and invalid_data are for
 * the data alone. */
__attribute__((noreturn, cold)) static void zlib_out_of_memory(const char *call) {
  avant_exit_claim();
  fflush(stdout);
  fprintf(stderr, "avant runtime: out of memory: zlib's %s could not allocate its state\n", call);
  avant_tmp_on_crash();
  _exit(1);
}

avant_int avant_zlib_take_status(void) {
  int32_t code = g_zlib_status;
  g_zlib_status = 0;
  return code;
}

/* The collector records the allocation size. The string length is that
 * size minus the trailing NUL, so a compressBound slack is dropped by
 * shortening the object in place before it is observed: through
 * avant_gc_shrink (avant_gc.h), which leaves the
 * slack as a filler so that the collector can still walk the hole's
 * headers. */
static void tag_len(char *out, size_t n) {
  avant_gc_shrink(out, (uint64_t)n + 1);
  out[n] = 0;
  avant_str_tag(out);
}

static void write_len(uint8_t *p, size_t n) {
  p[0] = (uint8_t)((n >> 24) & 255);
  p[1] = (uint8_t)((n >> 16) & 255);
  p[2] = (uint8_t)((n >> 8) & 255);
  p[3] = (uint8_t)(n & 255);
}

static uint32_t read_len(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

char *avant_zlib_compress(const char *s) {
  size_t n = avant_str_n(s);
  uLong bound = compressBound((uLong)n);
  uLong dest_len = bound;
  char *out;
  int rc;
  set_status(0);
  /* RC1: the text is a handle across the allocation. */
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &s);
  if ((uint64_t)bound + 4 > (uint64_t)AVANT_SIZE_MAX) {
    set_status(2);
    return avant_str_empty();
  }
  out = (char *)avant_alloc((uint64_t)bound + 5, AVANT_TYPE_BYTES);
  write_len((uint8_t *)out, n);
  rc = compress((Bytef *)(out + 4), &dest_len, (const Bytef *)(s ? s : ""), (uLong)n);
  if (rc == Z_MEM_ERROR) {
    zlib_out_of_memory("compress");
  }
  if (rc != Z_OK) {
    set_status(2);
    return avant_str_empty();
  }
  tag_len(out, 4 + (size_t)dest_len);
  return out;
}

/* The length a stream claims is read from its first four bytes, before
 * the stream is: five bytes could claim 2 GiB, and that much was
 * allocated before zlib looked at the data. Deflate makes at most 1,032
 * bytes of one byte of stream, so a claim past that is invalid data. A
 * claim up to ZLIB_FAST_RATIO times the stream (and 1 MiB more) is
 * allocated at once, as before; a larger one is inflated into C memory
 * that grows with what the stream really makes (doubling, never past the
 * claim), so the memory a call takes follows its output, not its
 * input's word. */
#define ZLIB_MAX_RATIO 1032u
#define ZLIB_FAST_RATIO 64u
#define ZLIB_FAST_SLACK (1u << 20)

/* 0 the claim is allocated at once, 1 it is inflated in steps, 2 it is
 * more than the stream can make. */
static int claim_kind(uint32_t orig, size_t stream) {
  if ((uint64_t)orig <= (uint64_t)stream * ZLIB_FAST_RATIO + ZLIB_FAST_SLACK) {
    return 0;
  }
  if ((uint64_t)orig > (uint64_t)stream * ZLIB_MAX_RATIO) {
    return 2;
  }
  return 1;
}

/* Inflates in[0..in_n) in steps into C memory growing towards orig.
 * Returns the bytes (exactly orig of them, malloc'd) or NULL when the
 * stream is invalid or does not make exactly orig bytes. */
static uint8_t *inflate_grown(const uint8_t *in, size_t in_n, uint32_t orig) {
  z_stream zs;
  size_t cap = (size_t)in_n * ZLIB_FAST_RATIO + ZLIB_FAST_SLACK;
  size_t made = 0;
  uint8_t *out;
  int rc;
  memset(&zs, 0, sizeof zs);
  if (cap > (size_t)orig + 1) {
    cap = (size_t)orig + 1;
  }
  out = (uint8_t *)malloc(cap);
  if (!out) {
    zlib_out_of_memory("uncompress");
  }
  rc = inflateInit(&zs);
  if (rc == Z_MEM_ERROR) {
    zlib_out_of_memory("uncompress");
  }
  if (rc != Z_OK) {
    free(out);
    return NULL;
  }
  zs.next_in = (Bytef *)in;
  zs.avail_in = (uInt)in_n;
  for (;;) {
    zs.next_out = (Bytef *)(out + made);
    zs.avail_out = (uInt)(cap - made);
    rc = inflate(&zs, Z_NO_FLUSH);
    made = cap - zs.avail_out;
    if (rc == Z_STREAM_END) {
      break;
    }
    if (rc == Z_MEM_ERROR) {
      zlib_out_of_memory("uncompress");
    }
    /* One byte past the claim is room the stream must not use: a stream
     * that fills it makes more than it claimed. */
    if ((rc == Z_OK || rc == Z_BUF_ERROR) && zs.avail_out == 0 && cap < (size_t)orig + 1) {
      size_t next = cap * 2;
      uint8_t *grown;
      if (next > (size_t)orig + 1) {
        next = (size_t)orig + 1;
      }
      grown = (uint8_t *)realloc(out, next);
      if (!grown) {
        zlib_out_of_memory("uncompress");
      }
      out = grown;
      cap = next;
      continue;
    }
    inflateEnd(&zs);
    free(out);
    return NULL;
  }
  inflateEnd(&zs);
  if (made != (size_t)orig) {
    free(out);
    return NULL;
  }
  return out;
}

char *avant_zlib_uncompress(const char *s) {
  size_t n = avant_str_n(s);
  const uint8_t *p = (const uint8_t *)(s ? s : "");
  uint32_t orig;
  uLong dest_len;
  char *out;
  int rc;
  int kind;
  set_status(0);
  if (n < 4) {
    set_status(1);
    return avant_str_empty();
  }
  orig = read_len(p);
  dest_len = orig;
  /* A length past the String ceiling is data this runtime cannot
   * return: an error, not a trap. */
  if (orig > (uint32_t)AVANT_SIZE_MAX) {
    set_status(1);
    return avant_str_empty();
  }
  kind = claim_kind(orig, n - 4);
  if (kind == 2) {
    set_status(1);
    return avant_str_empty();
  }
  /* RC1/RC2: the text is a handle; its bytes are formed after the
   * allocation. */
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &s);
  if (kind == 1) {
    /* No allocation of the heap until the stream is read: its bytes stay
     * where they are. */
    uint8_t *made = inflate_grown(p + 4, n - 4, orig);
    if (!made) {
      set_status(1);
      return avant_str_empty();
    }
    out = avant_str_alloc((uint64_t)orig);
    memcpy(out, made, orig);
    free(made);
    out[orig] = 0;
    avant_str_tag(out);
    return out;
  }
  out = avant_str_alloc((uint64_t)orig);
  p = (const uint8_t *)s;
  if (orig == 0) {
    uint8_t dummy = 0;
    dest_len = 0;
    rc = uncompress(&dummy, &dest_len, p + 4, (uLong)(n - 4));
    if (rc == Z_MEM_ERROR) {
      zlib_out_of_memory("uncompress");
    }
    if (rc != Z_OK || dest_len != 0) {
      set_status(1);
      return avant_str_empty();
    }
    out[0] = 0;
    avant_str_tag(out);
    return out;
  }
  rc = uncompress((Bytef *)out, &dest_len, p + 4, (uLong)(n - 4));
  if (rc == Z_MEM_ERROR) {
    zlib_out_of_memory("uncompress");
  }
  if (rc != Z_OK || dest_len != orig) {
    set_status(1);
    return avant_str_empty();
  }
  out[orig] = 0;
  avant_str_tag(out);
  return out;
}

avant_int avant_zlib_compress_into(const char *s, void *buf) {
  size_t n = avant_str_n(s);
  uLong bound = compressBound((uLong)n);
  uLong dest_len = bound;
  int32_t at;
  int32_t need;
  uint8_t *data;
  int rc;
  set_status(0);
  if (!buf) {
    set_status(2);
    return 2;
  }
  at = (int32_t)avant_buf_size(buf);
  /* In 64 bits, against the Buf ceiling: the 32-bit
   * sum overflowed before its check. */
  if ((int64_t)at + 4 + (int64_t)bound > (int64_t)AVANT_SIZE_MAX) {
    set_status(2);
    return 2;
  }
  need = at + 4 + (int32_t)bound;
  /* RC1/RC2: the growth may collect; the text and the Buf are handles,
   * and the text's bytes are formed again after it. */
  AVANT_GC_SCOPE(2);
  AVANT_GC_ROOT(0, &s);
  AVANT_GC_ROOT(1, &buf);
  avant_buf_ensure(buf, need);
  data = avant_buf_bytes(buf);
  if (!data) {
    set_status(2);
    return 2;
  }
  write_len(data + at, n);
  rc = compress((Bytef *)(data + at + 4), &dest_len, (const Bytef *)(s ? s : ""), (uLong)n);
  if (rc == Z_MEM_ERROR) {
    zlib_out_of_memory("compress");
  }
  if (rc != Z_OK) {
    set_status(2);
    return 2;
  }
  avant_buf_set_size(buf, at + 4 + (int32_t)dest_len);
  return 0;
}

avant_int avant_zlib_uncompress_into(const char *s, void *buf) {
  size_t n = avant_str_n(s);
  const uint8_t *p = (const uint8_t *)(s ? s : "");
  uint32_t orig;
  uLong dest_len;
  int32_t at;
  int32_t need;
  uint8_t *data;
  int rc;
  int kind;
  set_status(0);
  if (!buf || n < 4) {
    set_status(1);
    return 1;
  }
  orig = read_len(p);
  dest_len = orig;
  at = (int32_t)avant_buf_size(buf);
  if ((int64_t)at + (int64_t)orig > (int64_t)AVANT_SIZE_MAX) {
    set_status(2);
    return 2;
  }
  need = at + (int32_t)orig;
  if (orig == 0) {
    uint8_t dummy = 0;
    dest_len = 0;
    rc = uncompress(&dummy, &dest_len, p + 4, (uLong)(n - 4));
    if (rc == Z_MEM_ERROR) {
      zlib_out_of_memory("uncompress");
    }
    if (rc != Z_OK || dest_len != 0) {
      set_status(1);
      return 1;
    }
    return 0;
  }
  kind = claim_kind(orig, n - 4);
  if (kind == 2) {
    set_status(1);
    return 1;
  }
  if (kind == 1) {
    /* Read first, then the Buf grows once to what the stream made. */
    uint8_t *made = inflate_grown(p + 4, n - 4, orig);
    if (!made) {
      set_status(1);
      return 1;
    }
    {
      AVANT_GC_SCOPE(1);
      AVANT_GC_ROOT(0, &buf);
      avant_buf_ensure(buf, need);
    }
    data = avant_buf_bytes(buf);
    if (!data) {
      free(made);
      set_status(2);
      return 2;
    }
    memcpy(data + at, made, orig);
    free(made);
    avant_buf_set_size(buf, need);
    return 0;
  }
  /* RC1/RC2: the growth may collect; the text and the Buf are handles,
   * and the text's bytes are formed again after it. */
  AVANT_GC_SCOPE(2);
  AVANT_GC_ROOT(0, &s);
  AVANT_GC_ROOT(1, &buf);
  avant_buf_ensure(buf, need);
  p = (const uint8_t *)s;
  data = avant_buf_bytes(buf);
  if (!data) {
    set_status(2);
    return 2;
  }
  rc = uncompress((Bytef *)(data + at), &dest_len, p + 4, (uLong)(n - 4));
  if (rc == Z_MEM_ERROR) {
    zlib_out_of_memory("uncompress");
  }
  if (rc != Z_OK || dest_len != orig) {
    set_status(1);
    return 1;
  }
  avant_buf_set_size(buf, at + (int32_t)orig);
  return 0;
}

/* Standard RFC 1952 gzip compression (windowBits = 15 + 16). */
/* gc-lint: holds nothing (out_buf is C heap memory; no heap ref across alloc). */
char *avant_zlib_gzip_compress(const char *s) {
  size_t n = 0;
  const uint8_t *p = (const uint8_t *)avant_str_bytes(s, &n);
  set_status(0);
  z_stream zs;
  memset(&zs, 0, sizeof(zs));
  int rc = deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY);
  if (rc == Z_MEM_ERROR) {
    zlib_out_of_memory("deflateInit2");
  }
  if (rc != Z_OK) {
    set_status(2);
    return avant_str_empty();
  }
  uLong bound = deflateBound(&zs, (uLong)n);
  uint8_t *buf = (uint8_t *)malloc((size_t)bound + 16);
  if (!buf) {
    deflateEnd(&zs);
    zlib_out_of_memory("gzip_compress");
  }
  zs.next_in = (Bytef *)(n ? p : (const uint8_t *)"");
  zs.avail_in = (uInt)n;
  zs.next_out = (Bytef *)buf;
  zs.avail_out = (uInt)(bound + 16);
  rc = deflate(&zs, Z_FINISH);
  size_t made = (size_t)zs.total_out;
  deflateEnd(&zs);
  if (rc != Z_STREAM_END || made > (size_t)AVANT_SIZE_MAX) {
    free(buf);
    set_status(2);
    return avant_str_empty();
  }
  char *out = avant_str_alloc(made);
  if (made > 0) {
    memcpy(out, buf, made);
  }
  out[made] = 0;
  avant_str_tag(out);
  free(buf);
  return out;
}

/* Standard RFC 1952 gzip decompression (windowBits = 15 + 16). */
/* gc-lint: holds nothing (buf is C heap memory; no heap ref across alloc). */
char *avant_zlib_gzip_uncompress(const char *s) {
  size_t n = 0;
  const uint8_t *p = (const uint8_t *)avant_str_bytes(s, &n);
  set_status(0);
  if (n < 10) {
    set_status(1);
    return avant_str_empty();
  }
  z_stream zs;
  memset(&zs, 0, sizeof(zs));
  int rc = inflateInit2(&zs, 15 + 16);
  if (rc == Z_MEM_ERROR) {
    zlib_out_of_memory("inflateInit2");
  }
  if (rc != Z_OK) {
    set_status(1);
    return avant_str_empty();
  }
  size_t max_out = 268435456u; /* 256 MiB ceiling */
  size_t cap_lim = max_out + 1u;
  size_t cap = (n > max_out / 4u) ? cap_lim : (n * 4u + 256u);
  if (cap < 256u) {
    cap = 256u;
  }
  if (cap > cap_lim) {
    cap = cap_lim;
  }
  uint8_t *buf = (uint8_t *)malloc(cap);
  if (!buf) {
    inflateEnd(&zs);
    zlib_out_of_memory("gzip_uncompress");
  }
  zs.next_in = (Bytef *)p;
  zs.avail_in = (uInt)n;
  size_t made = 0;
  for (;;) {
    if (made == cap) {
      if (cap >= cap_lim) {
        free(buf);
        inflateEnd(&zs);
        set_status(2);
        return avant_str_empty();
      }
      size_t ncap = cap * 2;
      if (ncap > cap_lim) {
        ncap = cap_lim;
      }
      uint8_t *nbuf = (uint8_t *)realloc(buf, ncap);
      if (!nbuf) {
        free(buf);
        inflateEnd(&zs);
        zlib_out_of_memory("gzip_uncompress");
      }
      buf = nbuf;
      cap = ncap;
    }
    size_t avail = cap - made;
    uInt out_chunk = avail > (size_t)UINT_MAX ? (uInt)UINT_MAX : (uInt)avail;
    zs.next_out = (Bytef *)(buf + made);
    zs.avail_out = out_chunk;
    rc = inflate(&zs, Z_NO_FLUSH);
    made += (size_t)(out_chunk - zs.avail_out);
    if (made > max_out) {
      free(buf);
      inflateEnd(&zs);
      set_status(2);
      return avant_str_empty();
    }
    if (rc == Z_STREAM_END) {
      if (zs.avail_in == 0) {
        break;
      }
      if (inflateReset(&zs) != Z_OK) {
        free(buf);
        inflateEnd(&zs);
        set_status(1);
        return avant_str_empty();
      }
      continue;
    }
    if (rc == Z_MEM_ERROR) {
      free(buf);
      inflateEnd(&zs);
      zlib_out_of_memory("inflate");
    }
    if (rc != Z_OK && rc != Z_BUF_ERROR) {
      free(buf);
      inflateEnd(&zs);
      set_status(1);
      return avant_str_empty();
    }
    if (rc == Z_BUF_ERROR && zs.avail_in == 0 && zs.avail_out > 0) {
      free(buf);
      inflateEnd(&zs);
      set_status(1);
      return avant_str_empty();
    }
  }
  inflateEnd(&zs);
  char *out = avant_str_alloc(made);
  if (made > 0) {
    memcpy(out, buf, made);
  }
  out[made] = 0;
  avant_str_tag(out);
  free(buf);
  return out;
}
