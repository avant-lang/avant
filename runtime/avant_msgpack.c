/* std.msgpack: MessagePack encoder and decoder backed by vendored ludocode/mpack.
 * Built into avant_msgpack.o with only avant_* symbols global, and linked on
 * demand when a program imports std.msgpack.
 *
 * All C allocations live in C heap memory owned by Packer / Unpacker / Doc
 * handles (closed explicitly via close() / finish()). No GC heap reference is
 * ever held across a GC-allocating call. */

#define MPACK_NO_CONFIG 1
#define MPACK_STDIO 0
#define MPACK_WRITE_TRACKING 0
#define MPACK_READ_TRACKING 0

#include "avant_rt.h"
#include "third_party/mpack/mpack.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Status codes shared with lib/std/msgpack.av:
 * 0 = ok
 * 1 = invalid_data
 * 2 = eof
 * 3 = too_deep
 * 4 = too_large
 * 5 = type_mismatch
 * 6 = oom */
enum {
  AVANT_MP_OK = 0,
  AVANT_MP_INVALID = 1,
  AVANT_MP_EOF = 2,
  AVANT_MP_TOO_DEEP = 3,
  AVANT_MP_TOO_LARGE = 4,
  AVANT_MP_TYPE = 5,
  AVANT_MP_OOM = 6,
};

/* Value kinds shared with lib/std/msgpack.av (MsgPackKind):
 * 0 = missing / error
 * 1 = nil
 * 2 = bool
 * 3 = int (signed)
 * 4 = uint (unsigned)
 * 5 = float
 * 6 = str
 * 7 = bin
 * 8 = array
 * 9 = map */
static avant_int map_kind(mpack_type_t t) {
  switch (t) {
    case mpack_type_nil: return 1;
    case mpack_type_bool: return 2;
    case mpack_type_int: return 3;
    case mpack_type_uint: return 4;
    case mpack_type_float:
    case mpack_type_double: return 5;
    case mpack_type_str: return 6;
    case mpack_type_bin: return 7;
    case mpack_type_array: return 8;
    case mpack_type_map: return 9;
    default: return 0;
  }
}

static avant_int map_error(mpack_error_t err) {
  switch (err) {
    case mpack_ok: return AVANT_MP_OK;
    case mpack_error_eof: return AVANT_MP_EOF;
    case mpack_error_too_big: return AVANT_MP_TOO_LARGE;
    case mpack_error_type: return AVANT_MP_TYPE;
    case mpack_error_memory: return AVANT_MP_OOM;
    default: return AVANT_MP_INVALID;
  }
}

/* Thread-local status for functions that return a value directly. */
static _Thread_local avant_int g_mp_status = AVANT_MP_OK;

avant_int avant_msgpack_take_status(void) {
  avant_int s = g_mp_status;
  g_mp_status = AVANT_MP_OK;
  return s;
}

/* =========================================================================
 * Packer (streaming mpack_writer_t into a growable C buffer)
 * ========================================================================= */

typedef struct {
  mpack_writer_t writer;
  char *data;
  size_t size;
  int finished;
} AvantMsgPackWriter;

void *avant_msgpack_writer_new(void) {
  AvantMsgPackWriter *w = (AvantMsgPackWriter *)calloc(1, sizeof(AvantMsgPackWriter));
  if (!w) {
    g_mp_status = AVANT_MP_OOM;
    return NULL;
  }
  mpack_writer_init_growable(&w->writer, &w->data, &w->size);
  g_mp_status = AVANT_MP_OK;
  return w;
}

void avant_msgpack_writer_close(void *wp) {
  if (!wp) {
    return;
  }
  AvantMsgPackWriter *w = (AvantMsgPackWriter *)wp;
  if (!w->finished) {
    (void)mpack_writer_destroy(&w->writer);
    w->finished = 1;
  }
  if (w->data) {
    free(w->data);
    w->data = NULL;
  }
  free(w);
}

void avant_msgpack_writer_reset(void *wp) {
  if (!wp) {
    return;
  }
  AvantMsgPackWriter *w = (AvantMsgPackWriter *)wp;
  if (!w->finished) {
    (void)mpack_writer_destroy(&w->writer);
  }
  if (w->data) {
    free(w->data);
    w->data = NULL;
  }
  w->size = 0;
  w->finished = 0;
  mpack_writer_init_growable(&w->writer, &w->data, &w->size);
}

static inline AvantMsgPackWriter *writer_active(void *wp) {
  if (!wp) {
    return NULL;
  }
  AvantMsgPackWriter *w = (AvantMsgPackWriter *)wp;
  return w->finished ? NULL : w;
}

void avant_msgpack_write_nil(void *wp) {
  AvantMsgPackWriter *w = writer_active(wp);
  if (w) {
    mpack_write_nil(&w->writer);
  }
}

void avant_msgpack_write_bool(void *wp, int32_t v) {
  AvantMsgPackWriter *w = writer_active(wp);
  if (w) {
    mpack_write_bool(&w->writer, v != 0);
  }
}

void avant_msgpack_write_int(void *wp, int64_t v) {
  AvantMsgPackWriter *w = writer_active(wp);
  if (w) {
    mpack_write_i64(&w->writer, v);
  }
}

void avant_msgpack_write_u64(void *wp, uint64_t v) {
  AvantMsgPackWriter *w = writer_active(wp);
  if (w) {
    mpack_write_u64(&w->writer, v);
  }
}

void avant_msgpack_write_f64(void *wp, double v) {
  AvantMsgPackWriter *w = writer_active(wp);
  if (w) {
    mpack_write_double(&w->writer, v);
  }
}

void avant_msgpack_write_f32(void *wp, double v) {
  AvantMsgPackWriter *w = writer_active(wp);
  if (w) {
    mpack_write_float(&w->writer, (float)v);
  }
}

void avant_msgpack_write_str(void *wp, const char *s) {
  AvantMsgPackWriter *w = writer_active(wp);
  if (!w) {
    return;
  }
  size_t n = 0;
  const char *p = avant_str_bytes(s, &n);
  if (n > UINT32_MAX) {
    mpack_writer_flag_error(&w->writer, mpack_error_too_big);
    return;
  }
  mpack_write_str(&w->writer, p, (uint32_t)n);
}

void avant_msgpack_write_bin(void *wp, const char *b) {
  AvantMsgPackWriter *w = writer_active(wp);
  if (!w) {
    return;
  }
  size_t n = 0;
  const char *p = avant_str_bytes(b, &n);
  if (n > UINT32_MAX) {
    mpack_writer_flag_error(&w->writer, mpack_error_too_big);
    return;
  }
  mpack_write_bin(&w->writer, p, (uint32_t)n);
}

void avant_msgpack_start_array(void *wp, int64_t count) {
  AvantMsgPackWriter *w = writer_active(wp);
  if (!w) {
    return;
  }
  if (count < 0 || count > (int64_t)UINT32_MAX) {
    mpack_writer_flag_error(&w->writer, mpack_error_too_big);
    return;
  }
  mpack_start_array(&w->writer, (uint32_t)count);
}

void avant_msgpack_start_map(void *wp, int64_t count) {
  AvantMsgPackWriter *w = writer_active(wp);
  if (!w) {
    return;
  }
  if (count < 0 || count > (int64_t)UINT32_MAX) {
    mpack_writer_flag_error(&w->writer, mpack_error_too_big);
    return;
  }
  mpack_start_map(&w->writer, (uint32_t)count);
}

/* gc-lint: holds nothing (w->data is C heap memory; no Avant ref held across alloc). */
char *avant_msgpack_writer_finish(void *wp) {
  if (!wp) {
    g_mp_status = AVANT_MP_INVALID;
    return avant_str_from_c("", 0);
  }
  AvantMsgPackWriter *w = (AvantMsgPackWriter *)wp;
  mpack_error_t err = mpack_ok;
  if (!w->finished) {
    err = mpack_writer_destroy(&w->writer);
    memset(&w->writer, 0, sizeof(w->writer));
    w->finished = 1;
  } else {
    g_mp_status = AVANT_MP_INVALID;
    return avant_str_from_c("", 0);
  }
  if (err != mpack_ok) {
    g_mp_status = map_error(err);
    if (w->data) {
      free(w->data);
      w->data = NULL;
    }
    w->size = 0;
    return avant_str_from_c("", 0);
  }
  if (w->size > (size_t)INT32_MAX) {
    g_mp_status = AVANT_MP_TOO_LARGE;
    free(w->data);
    w->data = NULL;
    w->size = 0;
    return avant_str_from_c("", 0);
  }
  char *out = avant_str_from_c(w->data ? w->data : "", (avant_int)w->size);
  free(w->data);
  w->data = NULL;
  w->size = 0;
  g_mp_status = AVANT_MP_OK;
  return out;
}

/* gc-lint: holds nothing (w->data is C heap memory; avant_buf_append is the last call). */
avant_int avant_msgpack_writer_finish_into(void *wp, void *dst_buf) {
  if (!wp || !dst_buf) {
    return AVANT_MP_INVALID;
  }
  AvantMsgPackWriter *w = (AvantMsgPackWriter *)wp;
  mpack_error_t err = mpack_ok;
  if (!w->finished) {
    err = mpack_writer_destroy(&w->writer);
    memset(&w->writer, 0, sizeof(w->writer));
    w->finished = 1;
  } else {
    return AVANT_MP_INVALID;
  }
  if (err != mpack_ok) {
    if (w->data) {
      free(w->data);
      w->data = NULL;
    }
    w->size = 0;
    return map_error(err);
  }
  if (w->size > (size_t)INT32_MAX) {
    free(w->data);
    w->data = NULL;
    w->size = 0;
    return AVANT_MP_TOO_LARGE;
  }
  if (w->size > 0 && w->data) {
    avant_buf_append(dst_buf, w->data, (int32_t)w->size);
  }
  free(w->data);
  w->data = NULL;
  w->size = 0;
  return AVANT_MP_OK;
}

/* =========================================================================
 * Unpacker (streaming mpack_reader_t over an owned C copy of input bytes)
 * ========================================================================= */

typedef struct {
  mpack_reader_t reader;
  char *buf;
  size_t len;
} AvantMsgPackReader;

void *avant_msgpack_reader_new(const char *data) {
  size_t n = 0;
  const char *p = avant_str_bytes(data, &n);
  AvantMsgPackReader *r = (AvantMsgPackReader *)calloc(1, sizeof(AvantMsgPackReader));
  if (!r) {
    g_mp_status = AVANT_MP_OOM;
    return NULL;
  }
  if (n > 0) {
    r->buf = (char *)malloc(n);
    if (!r->buf) {
      free(r);
      g_mp_status = AVANT_MP_OOM;
      return NULL;
    }
    memcpy(r->buf, p, n);
  }
  r->len = n;
  mpack_reader_init_data(&r->reader, r->buf ? r->buf : "", n);
  g_mp_status = AVANT_MP_OK;
  return r;
}

void avant_msgpack_reader_close(void *rp) {
  if (!rp) {
    return;
  }
  AvantMsgPackReader *r = (AvantMsgPackReader *)rp;
  (void)mpack_reader_destroy(&r->reader);
  free(r->buf);
  free(r);
}

avant_int avant_msgpack_reader_remaining(void *rp) {
  if (!rp) {
    return 0;
  }
  AvantMsgPackReader *r = (AvantMsgPackReader *)rp;
  return (avant_int)mpack_reader_remaining(&r->reader, NULL);
}

avant_int avant_msgpack_reader_peek_kind(void *rp) {
  if (!rp) {
    g_mp_status = AVANT_MP_INVALID;
    return 0;
  }
  AvantMsgPackReader *r = (AvantMsgPackReader *)rp;
  mpack_tag_t tag = mpack_peek_tag(&r->reader);
  mpack_error_t err = mpack_reader_error(&r->reader);
  if (err != mpack_ok) {
    g_mp_status = map_error(err);
    return 0;
  }
  g_mp_status = AVANT_MP_OK;
  return map_kind(tag.type);
}

avant_int avant_msgpack_read_nil(void *rp) {
  if (!rp) {
    return AVANT_MP_INVALID;
  }
  AvantMsgPackReader *r = (AvantMsgPackReader *)rp;
  mpack_expect_nil(&r->reader);
  return map_error(mpack_reader_error(&r->reader));
}

int32_t avant_msgpack_read_bool(void *rp) {
  if (!rp) {
    g_mp_status = AVANT_MP_INVALID;
    return 0;
  }
  AvantMsgPackReader *r = (AvantMsgPackReader *)rp;
  bool v = mpack_expect_bool(&r->reader);
  g_mp_status = map_error(mpack_reader_error(&r->reader));
  return v ? 1 : 0;
}

int64_t avant_msgpack_read_int(void *rp) {
  if (!rp) {
    g_mp_status = AVANT_MP_INVALID;
    return 0;
  }
  AvantMsgPackReader *r = (AvantMsgPackReader *)rp;
  int64_t v = mpack_expect_i64(&r->reader);
  g_mp_status = map_error(mpack_reader_error(&r->reader));
  return v;
}

uint64_t avant_msgpack_read_u64(void *rp) {
  if (!rp) {
    g_mp_status = AVANT_MP_INVALID;
    return 0;
  }
  AvantMsgPackReader *r = (AvantMsgPackReader *)rp;
  uint64_t v = mpack_expect_u64(&r->reader);
  g_mp_status = map_error(mpack_reader_error(&r->reader));
  return v;
}

double avant_msgpack_read_f64(void *rp) {
  if (!rp) {
    g_mp_status = AVANT_MP_INVALID;
    return 0.0;
  }
  AvantMsgPackReader *r = (AvantMsgPackReader *)rp;
  double v = mpack_expect_double(&r->reader);
  g_mp_status = map_error(mpack_reader_error(&r->reader));
  return v;
}

/* gc-lint: holds nothing (r->buf is C heap memory; no Avant ref held across alloc). */
char *avant_msgpack_read_str(void *rp, int64_t max_len) {
  if (!rp) {
    g_mp_status = AVANT_MP_INVALID;
    return avant_str_from_c("", 0);
  }
  AvantMsgPackReader *r = (AvantMsgPackReader *)rp;
  uint32_t len = mpack_expect_str(&r->reader);
  mpack_error_t err = mpack_reader_error(&r->reader);
  if (err != mpack_ok) {
    g_mp_status = map_error(err);
    return avant_str_from_c("", 0);
  }
  if (max_len > 0 && (int64_t)len > max_len) {
    mpack_reader_flag_error(&r->reader, mpack_error_too_big);
    g_mp_status = AVANT_MP_TOO_LARGE;
    return avant_str_from_c("", 0);
  }
  if (len > (uint32_t)INT32_MAX) {
    mpack_reader_flag_error(&r->reader, mpack_error_too_big);
    g_mp_status = AVANT_MP_TOO_LARGE;
    return avant_str_from_c("", 0);
  }
  const char *p = mpack_read_bytes_inplace(&r->reader, len);
  err = mpack_reader_error(&r->reader);
  if (err != mpack_ok) {
    g_mp_status = map_error(err);
    return avant_str_from_c("", 0);
  }
  mpack_done_str(&r->reader);
  g_mp_status = AVANT_MP_OK;
  return avant_str_from_c(p ? p : "", (avant_int)len);
}

/* gc-lint: holds nothing (r->buf is C heap memory; no Avant ref held across alloc). */
char *avant_msgpack_read_bin(void *rp, int64_t max_len) {
  if (!rp) {
    g_mp_status = AVANT_MP_INVALID;
    return avant_str_from_c("", 0);
  }
  AvantMsgPackReader *r = (AvantMsgPackReader *)rp;
  uint32_t len = mpack_expect_bin(&r->reader);
  mpack_error_t err = mpack_reader_error(&r->reader);
  if (err != mpack_ok) {
    g_mp_status = map_error(err);
    return avant_str_from_c("", 0);
  }
  if (max_len > 0 && (int64_t)len > max_len) {
    mpack_reader_flag_error(&r->reader, mpack_error_too_big);
    g_mp_status = AVANT_MP_TOO_LARGE;
    return avant_str_from_c("", 0);
  }
  if (len > (uint32_t)INT32_MAX) {
    mpack_reader_flag_error(&r->reader, mpack_error_too_big);
    g_mp_status = AVANT_MP_TOO_LARGE;
    return avant_str_from_c("", 0);
  }
  const char *p = mpack_read_bytes_inplace(&r->reader, len);
  err = mpack_reader_error(&r->reader);
  if (err != mpack_ok) {
    g_mp_status = map_error(err);
    return avant_str_from_c("", 0);
  }
  mpack_done_bin(&r->reader);
  g_mp_status = AVANT_MP_OK;
  return avant_str_from_c(p ? p : "", (avant_int)len);
}

int64_t avant_msgpack_read_array_len(void *rp) {
  if (!rp) {
    g_mp_status = AVANT_MP_INVALID;
    return 0;
  }
  AvantMsgPackReader *r = (AvantMsgPackReader *)rp;
  uint32_t n = mpack_expect_array(&r->reader);
  g_mp_status = map_error(mpack_reader_error(&r->reader));
  return (int64_t)n;
}

int64_t avant_msgpack_read_map_len(void *rp) {
  if (!rp) {
    g_mp_status = AVANT_MP_INVALID;
    return 0;
  }
  AvantMsgPackReader *r = (AvantMsgPackReader *)rp;
  uint32_t n = mpack_expect_map(&r->reader);
  g_mp_status = map_error(mpack_reader_error(&r->reader));
  return (int64_t)n;
}

/* Iterative depth-bounded skip: never recurses on C stack. */
avant_int avant_msgpack_reader_skip(void *rp, int64_t max_depth) {
  if (!rp) {
    return AVANT_MP_INVALID;
  }
  AvantMsgPackReader *r = (AvantMsgPackReader *)rp;
  if (max_depth < 1) {
    max_depth = 128;
  }
  if (max_depth > 4096) {
    max_depth = 4096;
  }
  uint64_t *stack = (uint64_t *)malloc((size_t)(max_depth + 1) * sizeof(uint64_t));
  if (!stack) {
    return AVANT_MP_OOM;
  }
  int64_t depth = 0;
  stack[0] = 1;
  avant_int status = AVANT_MP_OK;
  while (depth >= 0) {
    if (stack[depth] == 0) {
      depth--;
      continue;
    }
    stack[depth]--;
    mpack_tag_t tag = mpack_read_tag(&r->reader);
    mpack_error_t err = mpack_reader_error(&r->reader);
    if (err != mpack_ok) {
      status = map_error(err);
      break;
    }
    switch (tag.type) {
      case mpack_type_str:
      case mpack_type_bin:
#if MPACK_EXTENSIONS
      case mpack_type_ext:
#endif
        mpack_skip_bytes(&r->reader, tag.v.l);
        err = mpack_reader_error(&r->reader);
        if (err != mpack_ok) {
          status = map_error(err);
          goto done;
        }
        break;
      case mpack_type_array:
        if (tag.v.n > 0) {
          if (depth + 1 > max_depth) {
            mpack_reader_flag_error(&r->reader, mpack_error_too_big);
            status = AVANT_MP_TOO_DEEP;
            goto done;
          }
          depth++;
          stack[depth] = (uint64_t)tag.v.n;
        }
        break;
      case mpack_type_map:
        if (tag.v.n > 0) {
          if (depth + 1 > max_depth) {
            mpack_reader_flag_error(&r->reader, mpack_error_too_big);
            status = AVANT_MP_TOO_DEEP;
            goto done;
          }
          depth++;
          stack[depth] = (uint64_t)tag.v.n * 2ULL;
        }
        break;
      default:
        break;
    }
  }
done:
  free(stack);
  return status;
}

/* =========================================================================
 * DOM Doc / Node (mpack_tree_t with strict byte, node, and depth limits)
 * ========================================================================= */

typedef struct {
  mpack_tree_t tree;
  char *buf;
  size_t len;
} AvantMsgPackDoc;

typedef struct {
  mpack_node_data_t *node;
  int64_t depth;
} DepthFrame;

static int check_tree_depth(mpack_tree_t *tree, int64_t max_depth) {
  mpack_node_t root = mpack_tree_root(tree);
  if (!root.data) {
    return AVANT_MP_INVALID;
  }
  size_t cap = 64;
  size_t sp = 0;
  DepthFrame *st = (DepthFrame *)malloc(cap * sizeof(DepthFrame));
  if (!st) {
    return AVANT_MP_OOM;
  }
  st[sp++] = (DepthFrame){root.data, 0};
  int res = AVANT_MP_OK;
  while (sp > 0) {
    DepthFrame cur = st[--sp];
    mpack_node_data_t *d = cur.node;
    if (d->type == mpack_type_array || d->type == mpack_type_map) {
      int64_t next_depth = cur.depth + 1;
      if (next_depth > max_depth) {
        res = AVANT_MP_TOO_DEEP;
        break;
      }
      size_t count = (d->type == mpack_type_array) ? (size_t)d->len : (size_t)d->len * 2;
      if (count > 0 && d->value.children) {
        if (sp + count > cap) {
          size_t new_cap = cap * 2;
          while (new_cap < sp + count) {
            if (new_cap > SIZE_MAX / 2) {
              res = AVANT_MP_OOM;
              goto out;
            }
            new_cap *= 2;
          }
          DepthFrame *nst = (DepthFrame *)realloc(st, new_cap * sizeof(DepthFrame));
          if (!nst) {
            res = AVANT_MP_OOM;
            goto out;
          }
          st = nst;
          cap = new_cap;
        }
        for (size_t i = 0; i < count; i++) {
          mpack_node_data_t *ch = &d->value.children[i];
          if (ch->type == mpack_type_array || ch->type == mpack_type_map) {
            st[sp++] = (DepthFrame){ch, next_depth};
          }
        }
      }
    }
  }
out:
  free(st);
  return res;
}

void *avant_msgpack_parse(const char *data, int64_t max_bytes, int64_t max_nodes, int64_t max_depth) {
  size_t n = 0;
  const char *p = avant_str_bytes(data, &n);
  if (max_bytes <= 0) {
    max_bytes = 67108864; /* 64 MiB default */
  }
  if (max_nodes <= 0) {
    max_nodes = 1048576; /* 1M nodes default */
  }
  if (max_depth <= 0) {
    max_depth = 128;
  }
  if ((int64_t)n > max_bytes) {
    g_mp_status = AVANT_MP_TOO_LARGE;
    return NULL;
  }
  if (n == 0) {
    g_mp_status = AVANT_MP_EOF;
    return NULL;
  }
  AvantMsgPackDoc *doc = (AvantMsgPackDoc *)calloc(1, sizeof(AvantMsgPackDoc));
  if (!doc) {
    g_mp_status = AVANT_MP_OOM;
    return NULL;
  }
  doc->buf = (char *)malloc(n);
  if (!doc->buf) {
    free(doc);
    g_mp_status = AVANT_MP_OOM;
    return NULL;
  }
  memcpy(doc->buf, p, n);
  doc->len = n;
  mpack_tree_init_data(&doc->tree, doc->buf, n);
  mpack_tree_set_limits(&doc->tree, (size_t)max_bytes, (size_t)max_nodes);
  mpack_tree_parse(&doc->tree);
  mpack_error_t err = mpack_tree_error(&doc->tree);
  if (err != mpack_ok) {
    g_mp_status = map_error(err);
    (void)mpack_tree_destroy(&doc->tree);
    free(doc->buf);
    free(doc);
    return NULL;
  }
  int derr = check_tree_depth(&doc->tree, max_depth);
  if (derr != AVANT_MP_OK) {
    g_mp_status = derr;
    (void)mpack_tree_destroy(&doc->tree);
    free(doc->buf);
    free(doc);
    return NULL;
  }
  g_mp_status = AVANT_MP_OK;
  return doc;
}

void avant_msgpack_doc_close(void *dp) {
  if (!dp) {
    return;
  }
  AvantMsgPackDoc *doc = (AvantMsgPackDoc *)dp;
  (void)mpack_tree_destroy(&doc->tree);
  free(doc->buf);
  free(doc);
}

void *avant_msgpack_doc_root(void *dp) {
  if (!dp) {
    return NULL;
  }
  AvantMsgPackDoc *doc = (AvantMsgPackDoc *)dp;
  return mpack_tree_root(&doc->tree).data;
}

avant_int avant_msgpack_node_kind(void *dp, void *np) {
  if (!dp || !np) {
    return 0;
  }
  return map_kind(((mpack_node_data_t *)np)->type);
}

int32_t avant_msgpack_node_bool(void *dp, void *np) {
  if (!dp || !np) {
    return 0;
  }
  mpack_node_data_t *d = (mpack_node_data_t *)np;
  return (d->type == mpack_type_bool && d->value.b) ? 1 : 0;
}

int64_t avant_msgpack_node_int(void *dp, void *np) {
  if (!dp || !np) {
    g_mp_status = AVANT_MP_INVALID;
    return 0;
  }
  mpack_node_data_t *d = (mpack_node_data_t *)np;
  if (d->type == mpack_type_int) {
    g_mp_status = AVANT_MP_OK;
    return d->value.i;
  }
  if (d->type == mpack_type_uint && d->value.u <= (uint64_t)INT64_MAX) {
    g_mp_status = AVANT_MP_OK;
    return (int64_t)d->value.u;
  }
  g_mp_status = AVANT_MP_TYPE;
  return 0;
}

uint64_t avant_msgpack_node_u64(void *dp, void *np) {
  if (!dp || !np) {
    g_mp_status = AVANT_MP_INVALID;
    return 0;
  }
  mpack_node_data_t *d = (mpack_node_data_t *)np;
  if (d->type == mpack_type_uint) {
    g_mp_status = AVANT_MP_OK;
    return d->value.u;
  }
  if (d->type == mpack_type_int && d->value.i >= 0) {
    g_mp_status = AVANT_MP_OK;
    return (uint64_t)d->value.i;
  }
  g_mp_status = AVANT_MP_TYPE;
  return 0;
}

double avant_msgpack_node_f64(void *dp, void *np) {
  if (!dp || !np) {
    g_mp_status = AVANT_MP_INVALID;
    return 0.0;
  }
  mpack_node_data_t *d = (mpack_node_data_t *)np;
  if (d->type == mpack_type_double) {
    g_mp_status = AVANT_MP_OK;
    return d->value.d;
  }
  if (d->type == mpack_type_float) {
    g_mp_status = AVANT_MP_OK;
    return (double)d->value.f;
  }
  if (d->type == mpack_type_int) {
    g_mp_status = AVANT_MP_OK;
    return (double)d->value.i;
  }
  if (d->type == mpack_type_uint) {
    g_mp_status = AVANT_MP_OK;
    return (double)d->value.u;
  }
  g_mp_status = AVANT_MP_TYPE;
  return 0.0;
}

/* gc-lint: holds nothing (doc->buf is C heap memory; no Avant ref held across alloc). */
char *avant_msgpack_node_str(void *dp, void *np) {
  if (!dp || !np) {
    g_mp_status = AVANT_MP_INVALID;
    return avant_str_from_c("", 0);
  }
  AvantMsgPackDoc *doc = (AvantMsgPackDoc *)dp;
  mpack_node_data_t *d = (mpack_node_data_t *)np;
  if (d->type != mpack_type_str) {
    g_mp_status = AVANT_MP_TYPE;
    return avant_str_from_c("", 0);
  }
  if (d->len > (uint32_t)INT32_MAX) {
    g_mp_status = AVANT_MP_TOO_LARGE;
    return avant_str_from_c("", 0);
  }
  const char *p = doc->buf + d->value.offset;
  g_mp_status = AVANT_MP_OK;
  return avant_str_from_c(p, (avant_int)d->len);
}

/* gc-lint: holds nothing (doc->buf is C heap memory; no Avant ref held across alloc). */
char *avant_msgpack_node_bin(void *dp, void *np) {
  if (!dp || !np) {
    g_mp_status = AVANT_MP_INVALID;
    return avant_str_from_c("", 0);
  }
  AvantMsgPackDoc *doc = (AvantMsgPackDoc *)dp;
  mpack_node_data_t *d = (mpack_node_data_t *)np;
  if (d->type != mpack_type_bin) {
    g_mp_status = AVANT_MP_TYPE;
    return avant_str_from_c("", 0);
  }
  if (d->len > (uint32_t)INT32_MAX) {
    g_mp_status = AVANT_MP_TOO_LARGE;
    return avant_str_from_c("", 0);
  }
  const char *p = doc->buf + d->value.offset;
  g_mp_status = AVANT_MP_OK;
  return avant_str_from_c(p, (avant_int)d->len);
}

avant_int avant_msgpack_node_size(void *dp, void *np) {
  if (!dp || !np) {
    return 0;
  }
  mpack_node_data_t *d = (mpack_node_data_t *)np;
  if (d->type == mpack_type_array || d->type == mpack_type_map ||
      d->type == mpack_type_str || d->type == mpack_type_bin) {
    return (avant_int)d->len;
  }
  return 0;
}

void *avant_msgpack_node_at(void *dp, void *np, int64_t idx) {
  if (!dp || !np || idx < 0) {
    return NULL;
  }
  mpack_node_data_t *d = (mpack_node_data_t *)np;
  if (d->type != mpack_type_array || (uint64_t)idx >= (uint64_t)d->len || !d->value.children) {
    return NULL;
  }
  return &d->value.children[idx];
}

void *avant_msgpack_node_key_at(void *dp, void *np, int64_t idx) {
  if (!dp || !np || idx < 0) {
    return NULL;
  }
  mpack_node_data_t *d = (mpack_node_data_t *)np;
  if (d->type != mpack_type_map || (uint64_t)idx >= (uint64_t)d->len || !d->value.children) {
    return NULL;
  }
  return &d->value.children[(size_t)idx * 2];
}

void *avant_msgpack_node_val_at(void *dp, void *np, int64_t idx) {
  if (!dp || !np || idx < 0) {
    return NULL;
  }
  mpack_node_data_t *d = (mpack_node_data_t *)np;
  if (d->type != mpack_type_map || (uint64_t)idx >= (uint64_t)d->len || !d->value.children) {
    return NULL;
  }
  return &d->value.children[(size_t)idx * 2 + 1];
}

void *avant_msgpack_node_get(void *dp, void *np, const char *key) {
  if (!dp || !np) {
    return NULL;
  }
  AvantMsgPackDoc *doc = (AvantMsgPackDoc *)dp;
  mpack_node_data_t *d = (mpack_node_data_t *)np;
  if (d->type != mpack_type_map || !d->value.children) {
    return NULL;
  }
  size_t klen = 0;
  const char *kp = avant_str_bytes(key, &klen);
  for (size_t i = 0; i < (size_t)d->len; i++) {
    mpack_node_data_t *k = &d->value.children[i * 2];
    if (k->type == mpack_type_str && (size_t)k->len == klen &&
        (klen == 0 || memcmp(doc->buf + k->value.offset, kp, klen) == 0)) {
      return &d->value.children[i * 2 + 1];
    }
  }
  return NULL;
}
