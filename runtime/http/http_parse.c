/* Avant HTTP/1.x request, response, and chunked transfer-coding parser.
 *
 * Self-contained replacement for picohttpparser, folded directly into
 * runtime/avant_http.c for zero cross-TU call overhead and baseline SSE2
 * (<emmintrin.h>) scanning without SSE4.2/AVX instructions.
 */
#ifndef AVANT_HTTP_PARSE_C
#define AVANT_HTTP_PARSE_C

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

struct phr_header {
  const char *name;
  size_t name_len;
  const char *value;
  size_t value_len;
};

struct phr_chunked_decoder {
  size_t bytes_left_in_chunk;
  char consume_trailer;
  char _hex_count;
  char _state;
  uint64_t _total_read;
  uint64_t _total_overhead;
};

/* RFC 9110 section 5.6.2 token character (tchar) lookup table. */
static const unsigned char ahp_tchar_tbl[256] = {
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
  0, 1, 0, 1, 1, 1, 1, 1, 0, 0, 1, 1, 0, 1, 1, 0,
  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0,
  0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 1, 1,
  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 0, 1, 0,
};

/* Printable ASCII or obs-text, plus HTAB (rejects CTLs 0x00..0x08, 0x0a..0x1f, 0x7f). */
static inline int ahp_is_vchar_or_obs(unsigned char c) {
  return (c >= 0x20 && c != 0x7f) || c == '\t';
}

/* Scan a tchar token until next_char (must not be a tchar). */
static inline const char *ahp_scan_token(const char *p, const char *end,
                                         const char **tok, size_t *tok_len,
                                         char next_char, int *ret) {
  const char *start = p;
  while (p < end && ahp_tchar_tbl[(unsigned char)*p]) {
    p++;
  }
  if (p == end) {
    *ret = -2;
    return NULL;
  }
  if (*p != next_char) {
    *ret = -1;
    return NULL;
  }
  *tok = start;
  *tok_len = (size_t)(p - start);
  return p;
}

/* Scan a header value or reason phrase up to CRLF/LF using SSE2 when available. */
static inline const char *ahp_scan_to_eol(const char *p, const char *end,
                                          const char **val, size_t *val_len,
                                          int *ret) {
  const char *start = p;
#if defined(__SSE2__)
  const __m128i bias = _mm_set1_epi8((char)0x80);
  const __m128i sp_b = _mm_set1_epi8((char)0xa0);
  const __m128i del_c = _mm_set1_epi8(0x7f);
  while (end - p >= 16) {
    __m128i v = _mm_loadu_si128((const __m128i *)p);
    /* Unsigned compare: v < 0x20 <=> (v ^ 0x80) < (0x20 ^ 0x80) in signed i8. */
    __m128i vb = _mm_xor_si128(v, bias);
    __m128i is_ctl = _mm_cmplt_epi8(vb, sp_b);
    __m128i is_del = _mm_cmpeq_epi8(v, del_c);
    unsigned mask = (unsigned)_mm_movemask_epi8(_mm_or_si128(is_ctl, is_del));
    if (mask != 0) {
      p += __builtin_ctz(mask);
      if (*p == '\t') {
        p++;
        continue;
      }
      break;
    }
    p += 16;
  }
#endif
  for (;;) {
    if (p == end) {
      *ret = -2;
      return NULL;
    }
    unsigned char c = (unsigned char)*p;
    if (c == '\r') {
      *val = start;
      *val_len = (size_t)(p - start);
      p++;
      if (p == end) {
        *ret = -2;
        return NULL;
      }
      if (*p != '\n') {
        *ret = -1;
        return NULL;
      }
      return p + 1;
    }
    if (c == '\n') {
      *val = start;
      *val_len = (size_t)(p - start);
      return p + 1;
    }
    if (!ahp_is_vchar_or_obs(c)) {
      *ret = -1;
      return NULL;
    }
    p++;
  }
}

static inline const char *ahp_parse_version(const char *p, const char *end,
                                            int *minor_version, int *ret) {
  if (end - p < 9) {
    *ret = -2;
    return NULL;
  }
  if (p[0] != 'H' || p[1] != 'T' || p[2] != 'T' || p[3] != 'P' ||
      p[4] != '/' || p[5] != '1' || p[6] != '.') {
    *ret = -1;
    return NULL;
  }
  if (p[7] < '0' || p[7] > '9') {
    *ret = -1;
    return NULL;
  }
  *minor_version = p[7] - '0';
  return p + 8;
}

static inline const char *ahp_parse_headers(const char *p, const char *end,
                                            struct phr_header *headers,
                                            size_t *num_headers,
                                            size_t max_headers, int *ret) {
  for (;; (*num_headers)++) {
    if (p == end) {
      *ret = -2;
      return NULL;
    }
    if (*p == '\r') {
      p++;
      if (p == end) {
        *ret = -2;
        return NULL;
      }
      if (*p != '\n') {
        *ret = -1;
        return NULL;
      }
      return p + 1;
    }
    if (*p == '\n') {
      return p + 1;
    }
    if (*num_headers == max_headers) {
      *ret = -1;
      return NULL;
    }
    if (!(*num_headers != 0 && (*p == ' ' || *p == '\t'))) {
      p = ahp_scan_token(p, end, &headers[*num_headers].name,
                         &headers[*num_headers].name_len, ':', ret);
      if (!p) {
        return NULL;
      }
      if (headers[*num_headers].name_len == 0) {
        *ret = -1;
        return NULL;
      }
      p++;
      while (p < end && (*p == ' ' || *p == '\t')) {
        p++;
      }
      if (p == end) {
        *ret = -2;
        return NULL;
      }
    } else {
      headers[*num_headers].name = NULL;
      headers[*num_headers].name_len = 0;
    }
    const char *val = NULL;
    size_t val_len = 0;
    p = ahp_scan_to_eol(p, end, &val, &val_len, ret);
    if (!p) {
      return NULL;
    }
    while (val_len > 0 && (val[val_len - 1] == ' ' || val[val_len - 1] == '\t')) {
      val_len--;
    }
    headers[*num_headers].value = val;
    headers[*num_headers].value_len = val_len;
  }
}

static inline int ahp_is_complete(const char *p, const char *end, size_t last_len) {
  int ret_cnt = 0;
  if (last_len >= 3) {
    size_t skip = last_len - 3;
    if (skip > (size_t)(end - p)) {
      return -2;
    }
    p += skip;
  }
  while (p < end) {
    if (*p == '\r') {
      p++;
      if (p == end) {
        return -2;
      }
      if (*p != '\n') {
        return -1;
      }
      p++;
      ret_cnt++;
    } else if (*p == '\n') {
      p++;
      ret_cnt++;
    } else {
      p++;
      ret_cnt = 0;
    }
    if (ret_cnt == 2) {
      return 0;
    }
  }
  return -2;
}

static inline int phr_parse_request(const char *buf_start, size_t len,
                                    const char **method, size_t *method_len,
                                    const char **path, size_t *path_len,
                                    int *minor_version,
                                    struct phr_header *headers,
                                    size_t *num_headers, size_t last_len) {
  size_t max_headers = *num_headers;
  int r = 0;

  *method = NULL;
  *method_len = 0;
  *path = NULL;
  *path_len = 0;
  *minor_version = -1;
  *num_headers = 0;

  if (!buf_start) {
    return len == 0 ? -2 : -1;
  }
  const char *p = buf_start;
  const char *end = buf_start + len;

  if (last_len != 0) {
    int c = ahp_is_complete(p, end, last_len);
    if (c != 0) {
      return c;
    }
  }

  /* Skip at most one leading empty line (some clients emit CRLF after POST body). */
  if (p == end) {
    return -2;
  }
  if (*p == '\r') {
    p++;
    if (p == end) {
      return -2;
    }
    if (*p != '\n') {
      return -1;
    }
    p++;
  } else if (*p == '\n') {
    p++;
  }

  p = ahp_scan_token(p, end, method, method_len, ' ', &r);
  if (!p) {
    return r;
  }
  do {
    p++;
    if (p == end) {
      return -2;
    }
  } while (*p == ' ');

  /* Target: printable ASCII and obs-text (0x21..0x7e, >= 0x80) until SP. */
  {
    const char *tstart = p;
#if defined(__SSE2__)
    const __m128i bias = _mm_set1_epi8((char)0x80);
    const __m128i ex_b = _mm_set1_epi8((char)0xa1);
    const __m128i del_c = _mm_set1_epi8(0x7f);
    while (end - p >= 16) {
      __m128i v = _mm_loadu_si128((const __m128i *)p);
      __m128i vb = _mm_xor_si128(v, bias);
      unsigned mask = (unsigned)_mm_movemask_epi8(
          _mm_or_si128(_mm_cmplt_epi8(vb, ex_b), _mm_cmpeq_epi8(v, del_c)));
      if (mask != 0) {
        p += __builtin_ctz(mask);
        break;
      }
      p += 16;
    }
#endif
    for (;;) {
      if (p == end) {
        return -2;
      }
      unsigned char c = (unsigned char)*p;
      if (c <= 0x20) {
        if (c == ' ') {
          break;
        }
        return -1;
      }
      if (c == 0x7f) {
        return -1;
      }
      p++;
    }
    *path = tstart;
    *path_len = (size_t)(p - tstart);
  }
  do {
    p++;
    if (p == end) {
      return -2;
    }
  } while (*p == ' ');

  if (*method_len == 0 || *path_len == 0) {
    return -1;
  }
  p = ahp_parse_version(p, end, minor_version, &r);
  if (!p) {
    return r;
  }
  if (*p == '\r') {
    p++;
    if (p == end) {
      return -2;
    }
    if (*p != '\n') {
      return -1;
    }
    p++;
  } else if (*p == '\n') {
    p++;
  } else {
    return -1;
  }

  p = ahp_parse_headers(p, end, headers, num_headers, max_headers, &r);
  if (!p) {
    return r;
  }
  if ((size_t)(p - buf_start) > (size_t)INT_MAX) {
    return -1;
  }
  return (int)(p - buf_start);
}

static inline int phr_parse_response(const char *buf_start, size_t len,
                                     int *minor_version, int *status,
                                     const char **msg, size_t *msg_len,
                                     struct phr_header *headers,
                                     size_t *num_headers, size_t last_len) {
  size_t max_headers = *num_headers;
  int r = 0;

  *minor_version = -1;
  *status = 0;
  *msg = NULL;
  *msg_len = 0;
  *num_headers = 0;

  if (!buf_start) {
    return len == 0 ? -2 : -1;
  }
  const char *p = buf_start;
  const char *end = buf_start + len;

  if (last_len != 0) {
    int c = ahp_is_complete(p, end, last_len);
    if (c != 0) {
      return c;
    }
  }

  p = ahp_parse_version(p, end, minor_version, &r);
  if (!p) {
    return r;
  }
  if (*p != ' ') {
    return -1;
  }
  do {
    p++;
    if (p == end) {
      return -2;
    }
  } while (*p == ' ');

  if (end - p < 4) {
    return -2;
  }
  if (p[0] < '1' || p[0] > '5' || p[1] < '0' || p[1] > '9' ||
      p[2] < '0' || p[2] > '9') {
    return -1;
  }
  *status = (p[0] - '0') * 100 + (p[1] - '0') * 10 + (p[2] - '0');
  p += 3;

  p = ahp_scan_to_eol(p, end, msg, msg_len, &r);
  if (!p) {
    return r;
  }
  if (*msg_len > 0) {
    if (**msg != ' ') {
      return -1;
    }
    do {
      (*msg)++;
      (*msg_len)--;
    } while (*msg_len > 0 && **msg == ' ');
  }

  p = ahp_parse_headers(p, end, headers, num_headers, max_headers, &r);
  if (!p) {
    return r;
  }
  if ((size_t)(p - buf_start) > (size_t)INT_MAX) {
    return -1;
  }
  return (int)(p - buf_start);
}

enum {
  AHP_CHUNK_SIZE = 0,
  AHP_CHUNK_EXT = 1,
  AHP_CHUNK_HDR_LF = 2,
  AHP_CHUNK_DATA = 3,
  AHP_CHUNK_DATA_CR = 4,
  AHP_CHUNK_DATA_LF = 5,
  AHP_CHUNK_TRAILER_HEAD = 6,
  AHP_CHUNK_TRAILER_MID = 7,
};

static inline int ahp_hex_val(unsigned char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static inline ssize_t phr_decode_chunked(struct phr_chunked_decoder *decoder,
                                         char *buf, size_t *bufsz_io) {
  size_t src = 0;
  size_t dst = 0;
  size_t bufsz = *bufsz_io;
  ssize_t ret = -2;

  decoder->_total_read += bufsz;
  for (;;) {
    switch (decoder->_state) {
      case AHP_CHUNK_SIZE:
        for (;;) {
          if (src == bufsz) goto exit;
          int v = ahp_hex_val((unsigned char)buf[src]);
          if (v < 0) {
            if (decoder->_hex_count == 0) {
              ret = -1;
              goto exit;
            }
            unsigned char c = (unsigned char)buf[src];
            if (c != ' ' && c != '\t' && c != ';' && c != '\n' && c != '\r') {
              ret = -1;
              goto exit;
            }
            break;
          }
          if (decoder->_hex_count == (char)(sizeof(size_t) * 2)) {
            ret = -1;
            goto exit;
          }
          decoder->bytes_left_in_chunk = decoder->bytes_left_in_chunk * 16 + (size_t)v;
          decoder->_hex_count++;
          src++;
        }
        decoder->_hex_count = 0;
        decoder->_state = AHP_CHUNK_EXT;
        /* fallthrough */
      case AHP_CHUNK_EXT:
        while (src < bufsz) {
          if (buf[src] == '\r') break;
          if (buf[src] == '\n') {
            ret = -1;
            goto exit;
          }
          src++;
        }
        if (src == bufsz) goto exit;
        src++;
        decoder->_state = AHP_CHUNK_HDR_LF;
        /* fallthrough */
      case AHP_CHUNK_HDR_LF:
        if (src == bufsz) goto exit;
        if (buf[src] != '\n') {
          ret = -1;
          goto exit;
        }
        src++;
        if (decoder->bytes_left_in_chunk == 0) {
          if (decoder->consume_trailer) {
            decoder->_state = AHP_CHUNK_TRAILER_HEAD;
            break;
          }
          goto complete;
        }
        decoder->_state = AHP_CHUNK_DATA;
        /* fallthrough */
      case AHP_CHUNK_DATA: {
        size_t avail = bufsz - src;
        if (avail < decoder->bytes_left_in_chunk) {
          if (dst != src) memmove(buf + dst, buf + src, avail);
          src += avail;
          dst += avail;
          decoder->bytes_left_in_chunk -= avail;
          goto exit;
        }
        if (dst != src) memmove(buf + dst, buf + src, decoder->bytes_left_in_chunk);
        src += decoder->bytes_left_in_chunk;
        dst += decoder->bytes_left_in_chunk;
        decoder->bytes_left_in_chunk = 0;
        decoder->_state = AHP_CHUNK_DATA_CR;
      }
        /* fallthrough */
      case AHP_CHUNK_DATA_CR:
        if (src == bufsz) goto exit;
        if (buf[src] != '\r') {
          ret = -1;
          goto exit;
        }
        src++;
        decoder->_state = AHP_CHUNK_DATA_LF;
        /* fallthrough */
      case AHP_CHUNK_DATA_LF:
        if (src == bufsz) goto exit;
        if (buf[src] != '\n') {
          ret = -1;
          goto exit;
        }
        src++;
        decoder->_state = AHP_CHUNK_SIZE;
        break;
      case AHP_CHUNK_TRAILER_HEAD:
        while (src < bufsz && buf[src] == '\r') {
          src++;
        }
        if (src == bufsz) goto exit;
        if (buf[src++] == '\n') goto complete;
        decoder->_state = AHP_CHUNK_TRAILER_MID;
        /* fallthrough */
      case AHP_CHUNK_TRAILER_MID:
        while (src < bufsz && buf[src] != '\n') {
          src++;
        }
        if (src == bufsz) goto exit;
        src++;
        decoder->_state = AHP_CHUNK_TRAILER_HEAD;
        break;
      default:
        ret = -1;
        goto exit;
    }
  }

complete:
  ret = (ssize_t)(bufsz - src);
exit:
  if (dst != src && src < bufsz) {
    memmove(buf + dst, buf + src, bufsz - src);
  }
  *bufsz_io = dst;
  if (ret == -2) {
    decoder->_total_overhead += bufsz - dst;
    if (decoder->_total_overhead >= 102400 &&
        decoder->_total_read - decoder->_total_overhead < decoder->_total_read / 4) {
      ret = -1;
    }
  }
  return ret;
}

#endif /* AVANT_HTTP_PARSE_C */
