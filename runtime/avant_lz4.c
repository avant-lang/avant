/* std.lz4: LZ4 frame and raw block compression/decompression backed by
 * vendored lz4/lz4 (v1.11.1, BSD-2-Clause).
 * Built into avant_lz4.o with only avant_* symbols global, and linked on
 * demand when a program imports std.lz4. */

#include "avant_rt.h"
#include "third_party/lz4/lz4.h"
#include "third_party/lz4/lz4frame.h"
#include "third_party/lz4/lz4hc.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Status codes shared with lib/std/lz4.av:
 * 0 = ok
 * 1 = invalid_data
 * 2 = too_large
 * 3 = oom */
enum {
  AVANT_LZ4_OK = 0,
  AVANT_LZ4_INVALID = 1,
  AVANT_LZ4_TOO_LARGE = 2,
  AVANT_LZ4_OOM = 3,
};

static _Thread_local avant_int g_lz4_status = AVANT_LZ4_OK;

avant_int avant_lz4_take_status(void) {
  avant_int s = g_lz4_status;
  g_lz4_status = AVANT_LZ4_OK;
  return s;
}

/* =========================================================================
 * LZ4 Frame format (interoperable with lz4 CLI, Kafka, ClickHouse, etc.)
 * ========================================================================= */

/* gc-lint: holds nothing (src bytes read before alloc; out_buf is C heap memory). */
char *avant_lz4_compress(const char *data, int64_t level) {
  size_t src_len = 0;
  const char *src = avant_str_bytes(data, &src_len);
  if (src_len > (size_t)INT32_MAX) {
    g_lz4_status = AVANT_LZ4_TOO_LARGE;
    return avant_str_from_c("", 0);
  }
  LZ4F_preferences_t prefs;
  memset(&prefs, 0, sizeof(prefs));
  if (level < 0) {
    level = 0;
  } else if (level > LZ4HC_CLEVEL_MAX) {
    level = LZ4HC_CLEVEL_MAX;
  }
  prefs.compressionLevel = (int)level;
  prefs.frameInfo.contentChecksumFlag = LZ4F_contentChecksumEnabled;
  prefs.frameInfo.contentSize = (unsigned long long)src_len;

  size_t bound = LZ4F_compressFrameBound(src_len, &prefs);
  if (bound > (size_t)INT32_MAX) {
    g_lz4_status = AVANT_LZ4_TOO_LARGE;
    return avant_str_from_c("", 0);
  }
  char *out_buf = (char *)malloc(bound);
  if (!out_buf) {
    g_lz4_status = AVANT_LZ4_OOM;
    return avant_str_from_c("", 0);
  }
  size_t n = LZ4F_compressFrame(out_buf, bound, src, src_len, &prefs);
  if (LZ4F_isError(n)) {
    free(out_buf);
    g_lz4_status = AVANT_LZ4_INVALID;
    return avant_str_from_c("", 0);
  }
  char *res = avant_str_from_c(out_buf, (avant_int)n);
  free(out_buf);
  g_lz4_status = AVANT_LZ4_OK;
  return res;
}

/* gc-lint: holds nothing (src bytes copied to C heap before any GC allocation). */
char *avant_lz4_decompress(const char *data, int64_t max_size) {
  size_t src_len = 0;
  const char *src_ptr = avant_str_bytes(data, &src_len);
  if (max_size < 0) {
    g_lz4_status = AVANT_LZ4_TOO_LARGE;
    return avant_str_from_c("", 0);
  }
  if (max_size > (int64_t)INT32_MAX) {
    max_size = (int64_t)INT32_MAX;
  }
  if (src_len == 0) {
    g_lz4_status = AVANT_LZ4_INVALID;
    return avant_str_from_c("", 0);
  }

  LZ4F_dctx *dctx = NULL;
  if (LZ4F_isError(LZ4F_createDecompressionContext(&dctx, LZ4F_VERSION)) || !dctx) {
    g_lz4_status = AVANT_LZ4_OOM;
    return avant_str_from_c("", 0);
  }

  LZ4F_frameInfo_t info;
  memset(&info, 0, sizeof(info));
  size_t consumed = src_len;
  size_t hint = LZ4F_getFrameInfo(dctx, &info, src_ptr, &consumed);
  if (LZ4F_isError(hint)) {
    LZ4F_freeDecompressionContext(dctx);
    g_lz4_status = AVANT_LZ4_INVALID;
    return avant_str_from_c("", 0);
  }
  if (info.contentSize > (unsigned long long)max_size) {
    LZ4F_freeDecompressionContext(dctx);
    g_lz4_status = AVANT_LZ4_TOO_LARGE;
    return avant_str_from_c("", 0);
  }

  /* Cap initial allocation relative to src_len so a small crafted header with
   * a huge unverified contentSize cannot force a large upfront malloc. */
  size_t init_cap = 65536;
  if (src_len <= SIZE_MAX / 16 && src_len * 16 > init_cap) {
    init_cap = src_len * 16;
  }
  size_t cap = (max_size == 0) ? 1 : 4096;
  if (info.contentSize > 0 && (size_t)info.contentSize < init_cap) {
    cap = (size_t)info.contentSize;
  } else if (src_len > 1024 && src_len <= SIZE_MAX / 4) {
    cap = src_len * 4;
  }
  if (cap > init_cap) {
    cap = init_cap;
  }
  if (max_size > 0 && cap > (size_t)max_size) {
    cap = (size_t)max_size;
  }
  if (cap == 0) {
    cap = 1;
  }

  char *out_buf = (char *)malloc(cap);
  if (!out_buf) {
    LZ4F_freeDecompressionContext(dctx);
    g_lz4_status = AVANT_LZ4_OOM;
    return avant_str_from_c("", 0);
  }

  size_t out_len = 0;
  const char *p = src_ptr + consumed;
  size_t rem = src_len - consumed;
  size_t ret = hint;

  while (ret != 0) {
    if (rem == 0) {
      /* Truncated frame */
      free(out_buf);
      LZ4F_freeDecompressionContext(dctx);
      g_lz4_status = AVANT_LZ4_INVALID;
      return avant_str_from_c("", 0);
    }
    if (max_size > 0 && out_len == cap) {
      if (cap >= (size_t)max_size) {
        free(out_buf);
        LZ4F_freeDecompressionContext(dctx);
        g_lz4_status = AVANT_LZ4_TOO_LARGE;
        return avant_str_from_c("", 0);
      }
      size_t new_cap = cap * 2;
      if (new_cap < cap || new_cap > (size_t)max_size) {
        new_cap = (size_t)max_size;
      }
      char *nb = (char *)realloc(out_buf, new_cap);
      if (!nb) {
        free(out_buf);
        LZ4F_freeDecompressionContext(dctx);
        g_lz4_status = AVANT_LZ4_OOM;
        return avant_str_from_c("", 0);
      }
      out_buf = nb;
      cap = new_cap;
    }
    size_t dst_sz = cap - out_len;
    size_t src_sz = rem;
    ret = LZ4F_decompress(dctx, out_buf + out_len, &dst_sz, p, &src_sz, NULL);
    if (LZ4F_isError(ret)) {
      free(out_buf);
      LZ4F_freeDecompressionContext(dctx);
      g_lz4_status = AVANT_LZ4_INVALID;
      return avant_str_from_c("", 0);
    }
    out_len += dst_sz;
    if (out_len > (size_t)max_size) {
      free(out_buf);
      LZ4F_freeDecompressionContext(dctx);
      g_lz4_status = AVANT_LZ4_TOO_LARGE;
      return avant_str_from_c("", 0);
    }
    p += src_sz;
    rem -= src_sz;
    if (dst_sz == 0 && src_sz == 0 && ret != 0) {
      /* No progress possible */
      free(out_buf);
      LZ4F_freeDecompressionContext(dctx);
      g_lz4_status = AVANT_LZ4_INVALID;
      return avant_str_from_c("", 0);
    }
  }

  LZ4F_freeDecompressionContext(dctx);
  if (rem != 0) {
    /* Reject trailing garbage after complete frame */
    free(out_buf);
    g_lz4_status = AVANT_LZ4_INVALID;
    return avant_str_from_c("", 0);
  }
  char *res = avant_str_from_c(out_buf, (avant_int)out_len);
  free(out_buf);
  g_lz4_status = AVANT_LZ4_OK;
  return res;
}

/* =========================================================================
 * LZ4 Raw Block format (zero framing overhead)
 * ========================================================================= */

/* gc-lint: holds nothing (src bytes read before alloc; out_buf is C heap memory). */
char *avant_lz4_compress_block(const char *data, int64_t hc_level) {
  size_t src_len = 0;
  const char *src = avant_str_bytes(data, &src_len);
  if (src_len > (size_t)LZ4_MAX_INPUT_SIZE) {
    g_lz4_status = AVANT_LZ4_TOO_LARGE;
    return avant_str_from_c("", 0);
  }
  int bound = LZ4_compressBound((int)src_len);
  if (bound <= 0) {
    g_lz4_status = AVANT_LZ4_TOO_LARGE;
    return avant_str_from_c("", 0);
  }
  char *out_buf = (char *)malloc((size_t)bound);
  if (!out_buf) {
    g_lz4_status = AVANT_LZ4_OOM;
    return avant_str_from_c("", 0);
  }
  int n;
  if (hc_level > 0) {
    int lvl = (hc_level > LZ4HC_CLEVEL_MAX) ? LZ4HC_CLEVEL_MAX : (int)hc_level;
    n = LZ4_compress_HC(src, out_buf, (int)src_len, bound, lvl);
  } else {
    n = LZ4_compress_default(src, out_buf, (int)src_len, bound);
  }
  if (n < 0 || (src_len > 0 && n == 0)) {
    free(out_buf);
    g_lz4_status = AVANT_LZ4_INVALID;
    return avant_str_from_c("", 0);
  }
  char *res = avant_str_from_c(out_buf, (avant_int)n);
  free(out_buf);
  g_lz4_status = AVANT_LZ4_OK;
  return res;
}

/* gc-lint: holds nothing (src bytes read before alloc; out_buf is C heap memory). */
char *avant_lz4_decompress_block(const char *data, int64_t max_size) {
  size_t src_len = 0;
  const char *src = avant_str_bytes(data, &src_len);
  if (max_size < 0 || max_size > (int64_t)INT32_MAX || src_len > (size_t)INT32_MAX) {
    g_lz4_status = AVANT_LZ4_TOO_LARGE;
    return avant_str_from_c("", 0);
  }
  if (max_size == 0) {
    char dummy = 0;
    int n = LZ4_decompress_safe(src, &dummy, (int)src_len, 0);
    if (n == 0) {
      g_lz4_status = AVANT_LZ4_OK;
      return avant_str_from_c("", 0);
    }
    g_lz4_status = (n == -2) ? AVANT_LZ4_TOO_LARGE : AVANT_LZ4_INVALID;
    return avant_str_from_c("", 0);
  }
  char *out_buf = (char *)malloc((size_t)max_size);
  if (!out_buf) {
    g_lz4_status = AVANT_LZ4_OOM;
    return avant_str_from_c("", 0);
  }
  int n = LZ4_decompress_safe(src, out_buf, (int)src_len, (int)max_size);
  if (n < 0) {
    free(out_buf);
    g_lz4_status = AVANT_LZ4_INVALID;
    return avant_str_from_c("", 0);
  }
  char *res = avant_str_from_c(out_buf, (avant_int)n);
  free(out_buf);
  g_lz4_status = AVANT_LZ4_OK;
  return res;
}
