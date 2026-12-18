/* ---- WebSocket helpers (RFC 6455) ---- */

/* SHA-1 for Sec-WebSocket-Accept only: handshake naming, not a security
 * use. Written from the RFC 3174 specification; the RFC 6455 example
 * key/accept pair is the test oracle. */
typedef struct WsSha1 {
  uint32_t h[5];
  uint64_t total;
  unsigned char block[64];
  size_t used;
} WsSha1;

static uint32_t ws_rol(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

static void ws_sha1_block(WsSha1 *s, const unsigned char *p) {
  uint32_t w[80];
  uint32_t a, b, c, d, e;
  int i;
  for (i = 0; i < 16; i++) {
    w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
           ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
  }
  for (i = 16; i < 80; i++) {
    w[i] = ws_rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  }
  a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4];
  for (i = 0; i < 80; i++) {
    uint32_t f, k, tmp;
    if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5a827999u; }
    else if (i < 40) { f = b ^ c ^ d; k = 0x6ed9eba1u; }
    else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdcu; }
    else { f = b ^ c ^ d; k = 0xca62c1d6u; }
    tmp = ws_rol(a, 5) + f + e + k + w[i];
    e = d; d = c; c = ws_rol(b, 30); b = a; a = tmp;
  }
  s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}

static void ws_sha1(const unsigned char *data, size_t len, unsigned char out[20]) {
  WsSha1 s;
  size_t i;
  s.h[0] = 0x67452301u; s.h[1] = 0xefcdab89u; s.h[2] = 0x98badcfeu;
  s.h[3] = 0x10325476u; s.h[4] = 0xc3d2e1f0u;
  s.total = len; s.used = 0;
  while (len >= 64) { ws_sha1_block(&s, data); data += 64; len -= 64; }
  for (i = 0; i < len; i++) { s.block[s.used++] = data[i]; }
  s.block[s.used++] = 0x80;
  if (s.used > 56) {
    while (s.used < 64) { s.block[s.used++] = 0; }
    ws_sha1_block(&s, s.block);
    s.used = 0;
  }
  while (s.used < 56) { s.block[s.used++] = 0; }
  for (i = 0; i < 8; i++) {
    s.block[56 + i] = (unsigned char)((s.total * 8) >> (56 - i * 8));
  }
  ws_sha1_block(&s, s.block);
  for (i = 0; i < 5; i++) {
    out[i * 4] = (unsigned char)(s.h[i] >> 24);
    out[i * 4 + 1] = (unsigned char)(s.h[i] >> 16);
    out[i * 4 + 2] = (unsigned char)(s.h[i] >> 8);
    out[i * 4 + 3] = (unsigned char)(s.h[i]);
  }
}

static const char ws_b64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void ws_b64_encode20(const unsigned char in[20], char *out) {
  int i, o = 0;
  for (i = 0; i + 3 <= 20; i += 3) {
    uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | in[i + 2];
    out[o++] = ws_b64[(v >> 18) & 63];
    out[o++] = ws_b64[(v >> 12) & 63];
    out[o++] = ws_b64[(v >> 6) & 63];
    out[o++] = ws_b64[v & 63];
  }
  {
    uint32_t v = ((uint32_t)in[18] << 16) | ((uint32_t)in[19] << 8);
    out[o++] = ws_b64[(v >> 18) & 63];
    out[o++] = ws_b64[(v >> 12) & 63];
    out[o++] = ws_b64[(v >> 6) & 63];
    out[o++] = '=';
  }
  out[o] = 0;
}

static int ws_b64_val(char ch) {
  if (ch >= 'A' && ch <= 'Z') { return ch - 'A'; }
  if (ch >= 'a' && ch <= 'z') { return ch - 'a' + 26; }
  if (ch >= '0' && ch <= '9') { return ch - '0' + 52; }
  if (ch == '+') { return 62; }
  if (ch == '/') { return 63; }
  return -1;
}

/* A client key is valid only as base64 for exactly 16 bytes. */
static int ws_key_valid(const char *p, size_t n) {
  unsigned char out[20];
  size_t o = 0;
  size_t i;
  int pad = 0;
  if (n == 0 || (n % 4) != 0) { return 0; }
  for (i = 0; i < n; i += 4) {
    uint32_t v = 0;
    int j;
    for (j = 0; j < 4; j++) {
      char ch = p[i + j];
      if (ch == '=') {
        pad++;
        v <<= 6;
      } else {
        int d = ws_b64_val(ch);
        if (d < 0 || pad > 0) { return 0; }
        v = (v << 6) | (uint32_t)d;
      }
    }
    if (pad > 2) { return 0; }
    if (o < sizeof(out)) { out[o] = (unsigned char)(v >> 16); }
    o++;
    if (pad < 2) { if (o < sizeof(out)) { out[o] = (unsigned char)(v >> 8); } o++; }
    if (pad < 1) { if (o < sizeof(out)) { out[o] = (unsigned char)v; } o++; }
  }
  return o == 16;
}

static void ws_accept_key(const char *key, size_t key_len, char out[29]) {
  static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
  unsigned char digest[20];
  unsigned char joined[256];
  size_t n = 0;
  size_t i;
  if (key_len > 200) { key_len = 200; }
  for (i = 0; i < key_len; i++) { joined[n++] = (unsigned char)key[i]; }
  for (i = 0; guid[i]; i++) { joined[n++] = (unsigned char)guid[i]; }
  ws_sha1(joined, n, digest);
  ws_b64_encode20(digest, out);
}

/* Strict UTF-8: rejects overlong forms, surrogates, and > U+10FFFF.
 * Uses a baseline SSE2 16-byte ASCII fast path when available. */
static int ws_utf8_valid(const unsigned char *p, size_t n) {
  size_t i = 0;
  while (i < n) {
#if defined(__SSE2__)
    while (i + 16 <= n) {
      __m128i v = _mm_loadu_si128((const __m128i *)(p + i));
      if (_mm_movemask_epi8(v) != 0) { break; }
      i += 16;
    }
    if (i >= n) { break; }
#endif
    unsigned char c = p[i];
    uint32_t cp;
    size_t extra, j;
    if (c < 0x80) { i++; continue; }
    if (c >= 0xc2 && c <= 0xdf) { cp = c & 0x1f; extra = 1; }
    else if (c >= 0xe0 && c <= 0xef) { cp = c & 0x0f; extra = 2; }
    else if (c >= 0xf0 && c <= 0xf4) { cp = c & 0x07; extra = 3; }
    else { return 0; }
    if (i + 1 + extra > n) { return 0; }
    for (j = 1; j <= extra; j++) {
      if ((p[i + j] & 0xc0) != 0x80) { return 0; }
      cp = (cp << 6) | (uint32_t)(p[i + j] & 0x3f);
    }
    if (extra == 2 && cp < 0x800) { return 0; }
    if (extra == 3 && cp < 0x10000) { return 0; }
    if (cp >= 0xd800 && cp <= 0xdfff) { return 0; }
    if (cp > 0x10ffff) { return 0; }
    i += 1 + extra;
  }
  return 1;
}

static size_t ws_utf8_seq_len(unsigned char lead) {
  if (lead < 0x80) { return 1; }
  if (lead >= 0xc2 && lead <= 0xdf) { return 2; }
  if (lead >= 0xe0 && lead <= 0xef) { return 3; }
  if (lead >= 0xf0 && lead <= 0xf4) { return 4; }
  return 0;
}

/* Returns 1 if buf[0..len-1] (1 <= len <= 3) can be the prefix of a valid
 * RFC 3629 UTF-8 sequence, so fragmented text frames fail fast. */
static int ws_utf8_incomplete_ok(const unsigned char *buf, size_t len) {
  unsigned char b0 = buf[0];
  size_t need = ws_utf8_seq_len(b0);
  if (need <= 1 || len >= need) { return 0; }
  if (len >= 2) {
    unsigned char b1 = buf[1];
    if ((b1 & 0xc0) != 0x80) { return 0; }
    if (b0 == 0xe0 && b1 < 0xa0) { return 0; }
    if (b0 == 0xed && b1 > 0x9f) { return 0; }
    if (b0 == 0xf0 && b1 < 0x90) { return 0; }
    if (b0 == 0xf4 && b1 > 0x8f) { return 0; }
  }
  if (len == 3 && (buf[2] & 0xc0) != 0x80) { return 0; }
  return 1;
}

static int ws_utf8_stream_feed(AvantWsConn *ws, const unsigned char *p, size_t n, int fin) {
  size_t complete, back;
  if (ws->utf8_carry_len > 0) {
    size_t need = ws_utf8_seq_len(ws->utf8_carry[0]);
    size_t take = need - (size_t)ws->utf8_carry_len;
    if (n < take) {
      memcpy(ws->utf8_carry + ws->utf8_carry_len, p, n);
      ws->utf8_carry_len = (uint8_t)(ws->utf8_carry_len + n);
      return fin ? 0 : ws_utf8_incomplete_ok(ws->utf8_carry, ws->utf8_carry_len);
    }
    memcpy(ws->utf8_carry + ws->utf8_carry_len, p, take);
    if (!ws_utf8_valid(ws->utf8_carry, need)) { return 0; }
    ws->utf8_carry_len = 0;
    p += take;
    n -= take;
  }
  complete = n;
  if (!fin && n > 0) {
    size_t max_back = n < 3 ? n : 3;
    for (back = 1; back <= max_back; back++) {
      unsigned char c = p[n - back];
      if ((c & 0xc0) != 0x80) {
        size_t need = ws_utf8_seq_len(c);
        if (need > back) { complete = n - back; }
        break;
      }
    }
  }
  if (complete > 0 && !ws_utf8_valid(p, complete)) { return 0; }
  if (complete < n) {
    size_t rem = n - complete;
    memcpy(ws->utf8_carry, p + complete, rem);
    ws->utf8_carry_len = (uint8_t)rem;
    return ws_utf8_incomplete_ok(ws->utf8_carry, rem);
  }
  return fin ? (ws->utf8_carry_len == 0) : 1;
}

#define WS_QUEUE_MAX_BYTES 1048576

/* Every live WebSocket connection in the process, so a sender that
 * crossed a spawn boundary as a bare id can find its connection again.
 * This one mutex serializes registry edits and sends; sends hold it
 * only across a non-blocking write or a bounded enqueue. */
static pthread_mutex_t g_ws_mu = PTHREAD_MUTEX_INITIALIZER;
static AvantWsConn *g_ws_all;
static int64_t g_next_ws_id;
/* Records no connection uses, linked by next_all, under g_ws_mu. Its
 * length is bounded by the largest number of connections open at once. */
static AvantWsConn *g_ws_free;

/* Is this record still the connection numbered id? The one check every
 * operation through a WsConn value makes before it reads anything else
 * of the record. */
static int ws_record_is(const AvantWsConn *ws, avant_int id) {
  return id != 0 && __atomic_load_n(&ws->id, __ATOMIC_ACQUIRE) == id;
}

static int ws_record_owned(const AvantWsConn *ws) {
  return pthread_equal(pthread_self(),
                       __atomic_load_n(&ws->owner_tid, __ATOMIC_RELAXED));
}

/* A record with every field but its lock cleared and id 0, from the
 * free list or new; NULL when memory ran out. Every field of
 * AvantWsConn other than id, owner_tid and qmu is reset here. */
static AvantWsConn *ws_record_take(void) {
  AvantWsConn *ws;
  pthread_mutex_lock(&g_ws_mu);
  ws = g_ws_free;
  if (ws) { g_ws_free = ws->next_all; }
  pthread_mutex_unlock(&g_ws_mu);
  if (!ws) {
    ws = (AvantWsConn *)calloc(1, sizeof(AvantWsConn));
    if (!ws) { return NULL; }
    pthread_mutex_init(&ws->qmu, NULL);
  }
  ws->srv = NULL;
  ws->loop = NULL;
  ws->sock = NULL;
  ws->conn = NULL;
  ws->path = NULL;
  ws->route = -1;
  ws->frag = NULL;
  ws->frag_len = 0;
  ws->frag_cap = 0;
  ws->frag_opcode = -1;
  ws->frag_frames = 0;
  ws->utf8_carry_len = 0;
  ws->corking = 0;
  ws->owner_out_pending = 0;
  ws->owner_close_queued = 0;
  ws->deflate_on = 0;
  ws->deflate_client_no_ctx = 0;
  ws->deflate_client_wbits = 15;
  ws->deflate_server_no_ctx = 0;
  ws->deflate_server_wbits = 15;
  ws->frag_rsv1 = 0;
  ws->inflate_dict = NULL;
  ws->inflate_dict_len = 0;
  ws->shared = 0;
  ws->out_head = NULL;
  ws->out_tail = NULL;
  ws->out_bytes = 0;
  ws->close_sent = 0;
  ws->close_received = 0;
  ws->received_code = 0;
  ws->dead = 0;
  ws->event_dispatched = 0;
  ws->pending_close_code = 0;
  ws->close_queued = 0;
  ws->drop_armed = 0;
  ws->cut = 0;
  ws->ping_sent = 0;
  ws->recv_total = 0;
  ws->sent_total = 0;
  ws->next_all = NULL;
  ws->next_global = NULL;
  return ws;
}

static inline int ws_is_dead(const AvantWsConn *ws) {
  return __atomic_load_n(&ws->dead, __ATOMIC_RELAXED);
}

static inline void ws_set_dead(AvantWsConn *ws) {
  __atomic_store_n(&ws->dead, 1, __ATOMIC_RELAXED);
}

/* The connection is over (or was never registered): its buffers and
 * queue are freed and the record goes back to the free list with id 0.
 * The caller has already taken it out of the server's and the global
 * list, so no sender by id can reach it; its owner thread is the only
 * other user of the queue and is the caller, or is gone. */
struct AvantWsEvent;
static __thread AvantWsConn *g_ws_active_conn = NULL;
static __thread struct AvantWsEvent *g_ws_active_ev = NULL;
static __thread uint64_t g_ws_active_gen = 0;
static __thread uint64_t g_ws_gen_seq = 0;

static void ws_record_release(AvantWsConn *ws) {
  WsOut *node = ws->out_head;
  while (node) {
    WsOut *next = node->next;
    free(node->data);
    free(node);
    node = next;
  }
  ws->out_head = NULL;
  ws->out_tail = NULL;
  ws->out_bytes = 0;
  free(ws->frag);
  ws->frag = NULL;
  ws->frag_len = 0;
  ws->frag_cap = 0;
  ws->frag_frames = 0;
  ws->frag_rsv1 = 0;
  free(ws->inflate_dict);
  ws->inflate_dict = NULL;
  ws->inflate_dict_len = 0;
  free(ws->path);
  ws->path = NULL;
  ws_set_dead(ws);
  ws->sock = NULL;
  if (g_ws_active_conn == ws) {
    g_ws_active_ev = NULL;
    g_ws_active_gen = 0;
  }
  pthread_mutex_lock(&g_ws_mu);
  __atomic_store_n(&ws->id, 0, __ATOMIC_RELEASE);
  ws->next_all = g_ws_free;
  g_ws_free = ws;
  pthread_mutex_unlock(&g_ws_mu);
}

static size_t ws_frame_header(char *dst, int opcode, size_t len) {
  size_t n = 0;
  /* Bit 6 (0x40) carries RSV1 for RFC 7692 permessage-deflate data frames;
   * control frames (opcode >= 8) must never set RSV1. */
  int wire_op = ((opcode & 0x0f) >= 8) ? (opcode & 0x0f) : (opcode & 0x4f);
  dst[n++] = (char)(0x80 | wire_op);
  if (len < 126) {
    dst[n++] = (char)len;
  } else if (len <= 65535) {
    dst[n++] = 126;
    dst[n++] = (char)(len >> 8);
    dst[n++] = (char)len;
  } else {
    int i;
    dst[n++] = 127;
    for (i = 7; i >= 0; i--) {
      dst[n++] = (char)(len >> (i * 8));
    }
  }
  return n;
}

/* The minimum rate's clocks of a WebSocket connection (owner thread
 * only; loop_sweep reads them). A message arriving in parts (a frame not
 * complete in the buffer, or a fragmented message not finished) must
 * come at the server's minimum rate, as a request body must: a client
 * sending a frame a byte at a time held its connection for good. The
 * clock is Conn's body_at, measured on recv_total. */
static void ws_watch_in(Conn *conn, struct us_socket_t *s) {
  AvantWsConn *ws = conn->ws;
  if (!ws || !conn->srv->rate || us_socket_is_closed(0, s)) {
    return;
  }
  if (!ws->dead && (conn->len > 0 || ws->frag_opcode >= 0)) {
    if (!conn->body_at) {
      conn->body_at = http_now_ms();
      conn->body_from = (size_t)ws->recv_total;
      conn_watch(conn, s);
    }
  } else if (conn->body_at) {
    conn->body_at = 0;
    if (!conn->out_at) {
      conn_unwatch(conn, s);
    }
  }
}

/* Likewise for the send queue: while it holds bytes they must leave at
 * the minimum rate, as an answer's queued tail must (a client that never
 * read what was queued for it held its connection, the queue's bound
 * limiting memory but not time). The clock is Conn's out_at, measured on
 * sent_total. */
static void ws_watch_out(AvantWsConn *ws, int queued) {
  Conn *conn = ws->conn;
  struct us_socket_t *s = ws->sock;
  if (!conn || !s || !conn->srv->rate || us_socket_is_closed(0, s)) {
    return;
  }
  if (queued) {
    if (!conn->out_at) {
      conn->out_at = http_now_ms();
      conn->out_from = (size_t)ws->sent_total;
      conn_watch(conn, s);
    }
  } else if (conn->out_at) {
    conn->out_at = 0;
    if (!conn->body_at) {
      conn_unwatch(conn, s);
    }
  }
}

/* A short write on a socket uSockets has shut down: the write failed for
 * good (the peer reset the connection; us_socket_write shuts the socket
 * down then and reports nothing taken). The socket is shut down by this
 * side only after a close frame has drained, and nothing is written
 * after that, so a shut-down socket met while writing is a failure. */
/* Baseline SSE2 in-place WebSocket payload XOR (unaligned so small frames skip
 * alignment-prefix overhead; stays strictly within x86-64 baseline SSE2). */
static inline void ws_xor_inplace(unsigned char *payload, size_t n, uint32_t m32) {
  size_t i = 0;
  unsigned char mask[4];
  memcpy(mask, &m32, 4);
#if defined(__SSE2__)
  if (n >= 16) {
    __m128i vm = _mm_set1_epi32((int)m32);
    for (; i + 64 <= n; i += 64) {
      __m128i v0 = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(payload + i)), vm);
      __m128i v1 = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(payload + i + 16)), vm);
      __m128i v2 = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(payload + i + 32)), vm);
      __m128i v3 = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(payload + i + 48)), vm);
      _mm_storeu_si128((__m128i *)(payload + i), v0);
      _mm_storeu_si128((__m128i *)(payload + i + 16), v1);
      _mm_storeu_si128((__m128i *)(payload + i + 32), v2);
      _mm_storeu_si128((__m128i *)(payload + i + 48), v3);
    }
    for (; i + 16 <= n; i += 16) {
      __m128i v = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(payload + i)), vm);
      _mm_storeu_si128((__m128i *)(payload + i), v);
    }
  }
#endif
  if (i + 8 <= n) {
    uint64_t m64 = ((uint64_t)m32 << 32) | (uint64_t)m32;
    for (; i + 8 <= n; i += 8) {
      uint64_t v;
      memcpy(&v, payload + i, 8);
      v ^= m64;
      memcpy(payload + i, &v, 8);
    }
  }
  if (i + 4 <= n) {
    uint32_t v;
    memcpy(&v, payload + i, 4);
    v ^= m32;
    memcpy(payload + i, &v, 4);
    i += 4;
  }
  for (; i < n; i++) {
    payload[i] = (unsigned char)(payload[i] ^ mask[i & 3]);
  }
}

/* Fused copy + XOR for outgoing masked client frames. */
static inline void ws_copy_mask(unsigned char *dst, const unsigned char *src,
                                size_t n, uint32_t m32) {
  size_t i = 0;
  unsigned char mask[4];
  memcpy(mask, &m32, 4);
#if defined(__SSE2__)
  if (n >= 16) {
    __m128i vm = _mm_set1_epi32((int)m32);
    for (; i + 64 <= n; i += 64) {
      _mm_storeu_si128((__m128i *)(dst + i),
                       _mm_xor_si128(_mm_loadu_si128((const __m128i *)(src + i)), vm));
      _mm_storeu_si128((__m128i *)(dst + i + 16),
                       _mm_xor_si128(_mm_loadu_si128((const __m128i *)(src + i + 16)), vm));
      _mm_storeu_si128((__m128i *)(dst + i + 32),
                       _mm_xor_si128(_mm_loadu_si128((const __m128i *)(src + i + 32)), vm));
      _mm_storeu_si128((__m128i *)(dst + i + 48),
                       _mm_xor_si128(_mm_loadu_si128((const __m128i *)(src + i + 48)), vm));
    }
    for (; i + 16 <= n; i += 16) {
      _mm_storeu_si128((__m128i *)(dst + i),
                       _mm_xor_si128(_mm_loadu_si128((const __m128i *)(src + i)), vm));
    }
  }
#endif
  if (i + 8 <= n) {
    uint64_t m64 = ((uint64_t)m32 << 32) | (uint64_t)m32;
    for (; i + 8 <= n; i += 8) {
      uint64_t v;
      memcpy(&v, src + i, 8);
      v ^= m64;
      memcpy(dst + i, &v, 8);
    }
  }
  if (i + 4 <= n) {
    uint32_t v;
    memcpy(&v, src + i, 4);
    v ^= m32;
    memcpy(dst + i, &v, 4);
    i += 4;
  }
  for (; i < n; i++) {
    dst[i] = (unsigned char)(src[i] ^ mask[i & 3]);
  }
}

static inline int ws_write_failed(AvantWsConn *ws) {
  return us_socket_is_shut_down(0, ws->sock) || us_socket_is_closed(0, ws->sock);
}

/* Per-loop-thread WebSocket cork buffer for batching multiple small outgoing
 * frames produced within a single ws_process_buf() turn (owner thread only).
 * Allocated lazily on first cork (not in .tbss) so idle/HTTP loop threads pay
 * zero eager TLS memory, and freed in cork_release() when the loop ends. */
#define WS_CORK_CAP 16384
#define WS_CORK_FRAME_MAX 8192
static __thread char *t_ws_cork;
static __thread size_t t_ws_cork_len;
static __thread AvantWsConn *t_ws_cork_owner;

static void ws_cork_release(void) {
  free(t_ws_cork);
  t_ws_cork = NULL;
  t_ws_cork_len = 0;
  t_ws_cork_owner = NULL;
}

static int conn_buf_append(Conn *conn, const char *p, size_t n);

static void ws_flush(AvantWsConn *ws);
static int ws_prepend_locked(AvantWsConn *ws, char *framed, size_t framed_len);
static int ws_cut(AvantWsConn *ws);

/* Flush any corked frames for ws on its owner thread. Returns 1 ok, -1 dead/closed. */
static int ws_uncork(AvantWsConn *ws) {
  size_t n;
  size_t chunk, first;
  int written;
  if (t_ws_cork_owner != ws || t_ws_cork_len == 0) {
    return 1;
  }
  n = t_ws_cork_len;
  t_ws_cork_len = 0;
  t_ws_cork_owner = NULL;
  if (ws->dead || ws->owner_close_queued) {
    return -1;
  }
  chunk = ws->srv->ws_write_chunk;
  first = n > chunk ? chunk : n;
  written = us_socket_write(0, ws->sock, t_ws_cork, (int)first, 0);
  if (written < 0) { written = 0; }
  if ((size_t)written >= n) {
    return 1;
  }
  if (ws_write_failed(ws)) {
    pthread_mutex_lock(&ws->qmu);
    ws->close_queued = 1;
    ws->owner_close_queued = 1;
    pthread_mutex_unlock(&ws->qmu);
    ws_set_dead(ws);
    return -1;
  }
  {
    size_t rem = n - (size_t)written;
    char *copy = (char *)malloc(rem ? rem : 1);
    int ok = 0;
    pthread_mutex_lock(&ws->qmu);
    if (copy) {
      memcpy(copy, t_ws_cork + written, rem);
      ok = ws_prepend_locked(ws, copy, rem);
    }
    if (ok) { ws->owner_out_pending = 1; }
    pthread_mutex_unlock(&ws->qmu);
    if (!ok) {
      free(copy);
      (void)ws_cut(ws);
      return -1;
    }
    if ((size_t)written == first) {
      ws_flush(ws);
    } else {
      ws_watch_out(ws, 1);
    }
    return 1;
  }
}

/* Loop thread only. Writes as much of the queue as the kernel takes,
 * batching up to 16 queued nodes per sendmsg(MSG_NOSIGNAL) call while
 * respecting the server's ws_write_chunk limit. */
static void ws_flush(AvantWsConn *ws) {
  size_t chunk = ws->srv->ws_write_chunk;
  int failed = 0;
  if (t_ws_cork_owner == ws && t_ws_cork_len > 0) {
    if (ws_uncork(ws) < 0) { return; }
  }
  if (!__atomic_load_n(&ws->shared, __ATOMIC_SEQ_CST) &&
      !ws->owner_out_pending && !ws->owner_close_queued) {
    return;
  }
  pthread_mutex_lock(&ws->qmu);
  while (ws->out_head) {
    struct iovec iov[16];
    int niov = 0;
    size_t batch_total = 0;
    WsOut *cur = ws->out_head;
    size_t written;
    while (cur && niov < 16 && batch_total < chunk) {
      size_t rem = cur->len - cur->off;
      size_t room = chunk - batch_total;
      size_t take = rem > room ? room : rem;
      if (take > 0) {
        iov[niov].iov_base = cur->data + cur->off;
        iov[niov].iov_len = take;
        niov++;
        batch_total += take;
      }
      cur = cur->next;
    }
    if (niov == 0) { break; }
    written = avant_socket_writev(ws->sock, iov, niov, batch_total);
    ws->out_bytes -= written;
    ws->sent_total += (uint64_t)written;
    {
      size_t adv = written;
      while (ws->out_head && adv > 0) {
        WsOut *node = ws->out_head;
        size_t rem = node->len - node->off;
        if (adv >= rem) {
          adv -= rem;
          ws->out_head = node->next;
          if (!ws->out_head) { ws->out_tail = NULL; }
          free(node->data);
          free(node);
        } else {
          node->off += adv;
          adv = 0;
        }
      }
    }
    if (written < batch_total) {
      failed = ws_write_failed(ws);
      break;
    }
  }
  {
    int drained = ws->out_head == NULL;
    int want_shutdown = ws->close_queued && drained;
    if (failed) {
      ws->close_queued = 1;
      ws->owner_close_queued = 1;
    }
    ws->owner_out_pending = drained ? 0 : 1;
    pthread_mutex_unlock(&ws->qmu);
    if (failed) {
      ws_set_dead(ws);
      return;
    }
    ws_watch_out(ws, !drained);
    if (want_shutdown && !us_socket_is_closed(0, ws->sock)) {
      us_socket_shutdown(0, ws->sock);
    }
  }
}

/* Queue one already-framed buffer (takes ownership), the caller holding
 * qmu; returns 0 when the byte bound would be exceeded or no memory
 * holds it. begun says that the frame's first bytes are already on the
 * wire and this is its rest, or that it is a close frame: it is queued
 * whatever the bound. Refusing a rest left half a frame on the wire,
 * whose stated length then swallowed the next frames as payload; and a
 * close refused for a full queue could not be retried once the queue
 * drained. The bound only decides whether a new data or ping frame
 * starts, so the queue holds at most one frame's rest and one close
 * frame past it. */
static int ws_enqueue_locked(AvantWsConn *ws, char *framed, size_t framed_len,
                             int begun) {
  WsOut *node;
  if (!begun && ws->out_bytes + framed_len > WS_QUEUE_MAX_BYTES) {
    free(framed);
    return 0;
  }
  node = (WsOut *)malloc(sizeof(WsOut));
  if (!node) {
    free(framed);
    return 0;
  }
  node->data = framed;
  node->len = framed_len;
  node->off = 0;
  node->next = NULL;
  if (ws->out_tail) { ws->out_tail->next = node; } else { ws->out_head = node; }
  ws->out_tail = node;
  ws->out_bytes += framed_len;
  return 1;
}

/* Prepend an already-begun frame remainder ahead of any cross-thread frames
 * that may have been queued concurrently. Caller holds ws->qmu and retains
 * ownership of `framed` on failure (0). */
static int ws_prepend_locked(AvantWsConn *ws, char *framed, size_t framed_len) {
  WsOut *node = (WsOut *)malloc(sizeof(WsOut));
  if (!node) { return 0; }
  node->data = framed;
  node->len = framed_len;
  node->off = 0;
  node->next = ws->out_head;
  ws->out_head = node;
  if (!ws->out_tail) { ws->out_tail = node; }
  ws->out_bytes += framed_len;
  return 1;
}

/* A frame's first bytes are on the wire and its rest cannot be queued
 * (out of memory). Returning false and leaving the connection open let
 * the next frame's bytes be read as this one's payload; the connection
 * is closed instead, as the HTTP server's conn_send closes one whose
 * answer cannot be queued. Not here: a send may run under g_ws_mu, or
 * inside ws_process's loop over the connection's buffer, and the close
 * would call srv_on_close, which takes the lock and frees the buffer.
 * The record is marked dead (every later send answers false) and cut,
 * and the loop is woken: srv_on_wakeup closes it. Owner thread only (a
 * frame is begun only by a direct write), with qmu not held. */
static int ws_cut(AvantWsConn *ws) {
  ws_set_dead(ws);
  ws->close_sent = 1;
  ws->cut = 1;
  if (ws->loop && ws->loop->loop) {
    us_wakeup_loop(ws->loop->loop);
  }
  return 0;
}

/* Send one frame: 1 written or queued, 0 refused whole (the queue's
 * bound, or no memory to hold it; for a begun frame, the connection is
 * cut), -1 closed (a close frame went before it, or a write failed for
 * good). A close frame (opcode 8) is never refused for the bound, and
 * once it is queued or written nothing more is (close_queued). On the
 * loop thread with an empty queue the frame is written vectored with no
 * allocation; only the untaken remainder (or a cross-thread frame,
 * framed into one malloc) ever queues. The owner holds qmu from its
 * look at the queue to the queueing of its frame's rest: let go between
 * them, a task's send by id could queue a whole frame ahead of the rest
 * of a frame already begun on the wire, and the peer read the task's
 * frame as payload of the cut one. */
static inline __attribute__((always_inline)) int
ws_send_frame_as(AvantWsConn *ws, int opcode, const char *payload, size_t len,
                 int close) {
  char header[10];
  size_t header_len = ws_frame_header(header, opcode, len);
  int owner = (g_ws_active_conn == ws) || pthread_equal(pthread_self(), ws->owner_tid);
  if (owner) {
    /* Lock-free owner fast path while no cross-thread sender has ever touched
     * this connection and no queued/close state is pending. */
    if (__builtin_expect(!close && !__atomic_load_n(&ws->shared, __ATOMIC_ACQUIRE) &&
                         !ws->owner_close_queued && !ws->owner_out_pending, 1)) {
      size_t total = header_len + len;
      size_t chunk = ws->srv->ws_write_chunk;
      size_t first = len > chunk ? chunk : len;
      int written;
      if (ws->corking && total <= WS_CORK_FRAME_MAX && len <= chunk &&
          (t_ws_cork_owner == NULL || t_ws_cork_owner == ws)) {
        if (!t_ws_cork) {
          t_ws_cork = (char *)malloc(WS_CORK_CAP);
          if (!t_ws_cork) { goto no_ws_cork; }
        }
        if (t_ws_cork_owner == ws && t_ws_cork_len + total > WS_CORK_CAP) {
          if (ws_uncork(ws) < 0) { return -1; }
          if (ws->owner_out_pending) { goto owner_locked; }
        }
        t_ws_cork_owner = ws;
        memcpy(t_ws_cork + t_ws_cork_len, header, header_len);
        if (len > 0) { memcpy(t_ws_cork + t_ws_cork_len + header_len, payload, len); }
        t_ws_cork_len += total;
        return 1;
      }
    no_ws_cork:
      if (t_ws_cork_owner == ws && t_ws_cork_len > 0) {
        if (ws_uncork(ws) < 0) { return -1; }
        if (ws->owner_out_pending) { goto owner_locked; }
      }
      if (total <= 256 && len <= chunk) {
        char small[256];
        memcpy(small, header, header_len);
        if (len > 0) { memcpy(small + header_len, payload, len); }
        written = us_socket_write(0, ws->sock, small, (int)total, 0);
      } else {
        written = us_socket_write2(0, ws->sock, header, (int)header_len,
                                   payload, (int)first);
      }
      if (written < 0) { written = 0; }
      if (__builtin_expect((size_t)written >= total, 1)) {
        return 1;
      }
      if (ws_write_failed(ws)) {
        pthread_mutex_lock(&ws->qmu);
        ws->close_queued = 1;
        ws->owner_close_queued = 1;
        pthread_mutex_unlock(&ws->qmu);
        ws_set_dead(ws);
        return -1;
      }
      {
        size_t rem_len = total - (size_t)written;
        char *framed = (char *)malloc(rem_len ? rem_len : 1);
        int ok = 0;
        if (framed) {
          if ((size_t)written < header_len) {
            size_t rem_h = header_len - (size_t)written;
            memcpy(framed, header + written, rem_h);
            if (len > 0) { memcpy(framed + rem_h, payload, len); }
          } else {
            memcpy(framed, payload + ((size_t)written - header_len), rem_len);
          }
          pthread_mutex_lock(&ws->qmu);
          if (written == 0 && ws->close_queued) {
            ws->owner_close_queued = 1;
            pthread_mutex_unlock(&ws->qmu);
            free(framed);
            return -1;
          }
          ok = (written > 0) ? ws_prepend_locked(ws, framed, rem_len)
                             : ws_enqueue_locked(ws, framed, rem_len, 0);
          if (ok) { ws->owner_out_pending = 1; }
          pthread_mutex_unlock(&ws->qmu);
          if (!ok && written > 0) { free(framed); }
        }
        if (!ok) { return written > 0 ? ws_cut(ws) : 0; }
        if ((size_t)written == header_len + first) {
          ws_flush(ws);
        } else {
          ws_watch_out(ws, 1);
        }
        return 1;
      }
    }
  owner_locked:
    if (t_ws_cork_owner == ws && t_ws_cork_len > 0) {
      if (ws_uncork(ws) < 0) { return -1; }
    }
    pthread_mutex_lock(&ws->qmu);
    if (__builtin_expect(ws->close_queued, 0)) {
      ws->owner_close_queued = 1;
      pthread_mutex_unlock(&ws->qmu);
      return -1;
    }
    if (!ws->out_head) {
      /* Lengths stay size_t: the total was an
       * int, so a payload within 10 bytes of 2^31 made it negative, any
       * count the socket took passed for the whole frame, and send
       * returned true with only that part on the wire. The socket is
       * handed at most ws_write_chunk of the payload; the rest is queued
       * like any rest. */
      size_t total = header_len + len;
      size_t chunk = ws->srv->ws_write_chunk;
      size_t first = len > chunk ? chunk : len;
      int written;
      if (total <= 256 && len <= chunk) {
        char small[256];
        memcpy(small, header, header_len);
        if (len > 0) { memcpy(small + header_len, payload, len); }
        written = us_socket_write(0, ws->sock, small, (int)total, 0);
      } else {
        written = us_socket_write2(0, ws->sock, header, (int)header_len,
                                   payload, (int)first);
      }
      if (written < 0) { written = 0; }
      if ((size_t)written >= total) {
        if (close) { ws->close_queued = 1; ws->owner_close_queued = 1; }
        pthread_mutex_unlock(&ws->qmu);
        return 1;
      }
      if (ws_write_failed(ws)) {
        /* The peer reset the connection: nothing will reach it. */
        ws->close_queued = 1;
        ws->owner_close_queued = 1;
        pthread_mutex_unlock(&ws->qmu);
        ws_set_dead(ws);
        return -1;
      }
      if ((size_t)written < header_len) {
        size_t rem_h = header_len - (size_t)written;
        size_t framed_len = rem_h + len;
        char *framed = (char *)malloc(framed_len ? framed_len : 1);
        int ok = framed != NULL;
        if (ok) {
          memcpy(framed, header + written, rem_h);
          if (len > 0) { memcpy(framed + rem_h, payload, len); }
          ok = ws_enqueue_locked(ws, framed, framed_len, written > 0 || close);
        }
        if (ok) { ws->owner_out_pending = 1; }
        if (ok && close) { ws->close_queued = 1; ws->owner_close_queued = 1; }
        pthread_mutex_unlock(&ws->qmu);
        if (!ok) {
          return written > 0 ? ws_cut(ws) : 0;
        }
        ws_watch_out(ws, 1);
        return 1;
      }
      {
        size_t rem = len - ((size_t)written - header_len);
        const char *src = payload + ((size_t)written - header_len);
        char *framed = (char *)malloc(rem ? rem : 1);
        int ok = framed != NULL;
        if (ok) {
          if (rem > 0) { memcpy(framed, src, rem); }
          ok = ws_enqueue_locked(ws, framed, rem, 1);
        }
        if (ok) { ws->owner_out_pending = 1; }
        if (ok && close) { ws->close_queued = 1; ws->owner_close_queued = 1; }
        pthread_mutex_unlock(&ws->qmu);
        if (!ok) {
          return ws_cut(ws);
        }
        if ((size_t)written == header_len + first) {
          /* The socket took the whole piece: it has not asked for the
           * writable event, so the rest is written now, a piece at a
           * time, until the socket is full (ws_flush asks for the event
           * then). */
          ws_flush(ws);
        } else {
          ws_watch_out(ws, 1);
        }
        return 1;
      }
    }
    pthread_mutex_unlock(&ws->qmu);
  }
  {
    size_t framed_len = header_len + len;
    char *framed = (char *)malloc(framed_len ? framed_len : 1);
    int owner = pthread_equal(pthread_self(), ws->owner_tid);
    int ok;
    if (!framed) { return 0; }
    memcpy(framed, header, header_len);
    if (len > 0) { memcpy(framed + header_len, payload, len); }
    if (!owner) {
      __atomic_store_n(&ws->shared, 1, __ATOMIC_SEQ_CST);
    }
    pthread_mutex_lock(&ws->qmu);
    if (ws->close_queued) {
      if (owner) { ws->owner_close_queued = 1; }
      pthread_mutex_unlock(&ws->qmu);
      free(framed);
      return -1;
    }
    ok = ws_enqueue_locked(ws, framed, framed_len, close);
    if (ok && owner) { ws->owner_out_pending = 1; }
    if (ok && close) {
      ws->close_queued = 1;
      if (owner) { ws->owner_close_queued = 1; }
    }
    pthread_mutex_unlock(&ws->qmu);
    if (!ok) {
      return 0;
    }
    if (!owner) {
      if (ws->loop && ws->loop->loop) {
        us_wakeup_loop(ws->loop->loop);
      }
      return 1;
    }
    ws_watch_out(ws, 1);
    return 1;
  }
}

/* A data, ping or pong frame (opcode 1, 2, 9, 10); a close frame goes
 * through ws_send_close_frame. Two entries, so the send path of every
 * message tests nothing about closes but close_queued. */
static int ws_send_frame(AvantWsConn *ws, int opcode, const char *payload,
                         size_t len) {
  return ws_send_frame_as(ws, opcode, payload, len, 0);
}

static int ws_send_close_frame(AvantWsConn *ws, const char *payload,
                               size_t len) {
  return ws_send_frame_as(ws, 8, payload, len, 1);
}

/* An id is an Avant Int: one no connection has finds none. */
static AvantWsConn *ws_find_global(avant_int id) {
  AvantWsConn *ws;
  for (ws = g_ws_all; ws; ws = ws->next_global) {
    if (ws->id == id) { return ws; }
  }
  return NULL;
}

static AvantWsConn *ws_find(AvantHttpServer *srv, avant_int id) {
  AvantWsConn *ws;
  if (!srv) { return NULL; }
  for (ws = srv->ws_all; ws; ws = ws->next_all) {
    if (ws->id == id) { return ws; }
  }
  return NULL;
}

/* kind: 0 open, 1 message, 2 close. Payload and reason borrow C memory;
 * the Avant getters copy what the handler keeps. */
typedef struct AvantWsEvent {
  AvantHttpServer *srv;
  AvantWsConn *ws;
  int32_t kind;
  int32_t is_text;
  int32_t rsv1;
  const char *data;
  size_t len;
  char *plain_buf;
  int32_t code;
  const char *reason;
  size_t reason_len;
  uint64_t gen;
} AvantWsEvent;

/* The handshake's rule 3 (avant_gc_safepoint.c): a thread runs the
 * uSockets loop native (epoll_wait and the C callbacks touch no heap
 * object), and each dispatch into Avant returns to running at its entry
 * (a safepoint while a collection is in progress) and to native when it
 * returns (enter_avant / leave_avant). g_loop_native is the depth of
 * loop_run_native on this thread, so a dispatch reached while running
 * (none today) makes no transition. */
static __thread int g_loop_native;

static void loop_run_native(struct us_loop_t *loop) {
  g_loop_native++;
  avant_gc_native_begin();
  us_loop_run(loop);
  avant_gc_native_end();
  g_loop_native--;
}

static void enter_avant(void) {
  if (g_loop_native) {
    avant_gc_native_end();
  }
}

static void leave_avant(void) {
  if (g_loop_native) {
    avant_gc_native_begin();
  }
}

static void ws_fail(AvantWsConn *ws, int code);

static void ws_dispatch_event_rsv(AvantWsConn *ws, int32_t kind, int32_t is_text,
                                  int32_t rsv1, const char *data, size_t len,
                                  int32_t code, const char *reason,
                                  size_t reason_len) {
  AvantWsEvent ev;
  AvantWsConn *prev_active;
  AvantWsEvent *prev_ev;
  uint64_t prev_gen;
  int trapped;
  if (!ws->srv->ws_dispatch || !ws->srv->state) { return; }
  memset(&ev, 0, sizeof(ev));
  ev.srv = ws->srv;
  ev.ws = ws;
  ev.kind = kind;
  ev.is_text = is_text;
  ev.rsv1 = rsv1;
  ev.data = data;
  ev.len = len;
  ev.code = code;
  ev.reason = reason;
  ev.reason_len = reason_len;
  /* A trap in a message handler closes the connection with 1011 (an
   * unexpected condition, RFC 6455 7.4.1) and the server goes on; one in
   * a close handler has nothing left to close. */
  prev_active = g_ws_active_conn;
  prev_ev = g_ws_active_ev;
  prev_gen = g_ws_active_gen;
  g_ws_active_conn = ws;
  if (kind == 1) {
    uint64_t gen = ++g_ws_gen_seq;
    if (gen == 0) { gen = ++g_ws_gen_seq; }
    ev.gen = gen;
    g_ws_active_ev = &ev;
    g_ws_active_gen = gen;
  } else {
    g_ws_active_ev = NULL;
    g_ws_active_gen = 0;
  }
  enter_avant();
  trapped = avant_task_recover_call(ws->srv->ws_dispatch, ws->srv->state, &ev);
  leave_avant();
  g_ws_active_ev = prev_ev;
  g_ws_active_gen = prev_gen;
  g_ws_active_conn = prev_active;
  if (ev.plain_buf) { free(ev.plain_buf); }
  if (trapped && kind == 1) {
    ws_fail(ws, 1011);
  }
}

static void ws_dispatch_event(AvantWsConn *ws, int32_t kind, int32_t is_text,
                              const char *data, size_t len, int32_t code,
                              const char *reason, size_t reason_len) {
  ws_dispatch_event_rsv(ws, kind, is_text, 0, data, len, code, reason, reason_len);
}

/* Packed event metadata for ws_dispatch: kind (bits 0..1), is_text (bit 2),
 * rsv1 (bit 3, compressed message), route + 1 (bits 4..62). Runs the
 * heap-goal boundary once per dispatch. */
avant_int avant_ws_event_meta(void *evp) {
  AvantWsEvent *ev = (AvantWsEvent *)evp;
  avant_gc_heap_goal_collect();
  return (avant_int)((ev->kind & 3) | ((ev->is_text ? 1 : 0) << 2) |
                     ((ev->rsv1 ? 1 : 0) << 3)) |
         ((ev->ws->route + 1) << 4);
}

avant_int avant_ws_event_kind(void *evp) {
  AvantWsEvent *ev = (AvantWsEvent *)evp;
  /* First getter of every WS dispatch: the heap-goal boundary, in the
   * avant_http_req_target position. This frame holds no Avant heap
   * pointers yet, so the collection it may run strands nothing. */
  avant_gc_heap_goal_collect();
  return ev->kind;
}

avant_int avant_ws_event_conn_id(void *evp) {
  return ((AvantWsEvent *)evp)->ws->id;
}

/* The connection's first message route, set at the upgrade. */
avant_int avant_ws_event_route(void *evp) {
  return ((AvantWsEvent *)evp)->ws->route;
}

char *avant_ws_event_path(void *evp) {
  AvantWsEvent *ev = (AvantWsEvent *)evp;
  return make_string(ev->ws->path, strlen(ev->ws->path));
}

avant_int avant_ws_event_is_text(void *evp) {
  return ((AvantWsEvent *)evp)->is_text;
}

char *avant_ws_event_data(void *evp) {
  AvantWsEvent *ev = (AvantWsEvent *)evp;
  if (ev->len == 0) { return avant_str_empty(); }
  return make_bytes(ev->data, ev->len);
}

avant_int avant_ws_event_len(void *evp) {
  return (avant_int)((AvantWsEvent *)evp)->len;
}

avant_int avant_ws_event_gen(void *evp) {
  return (avant_int)((AvantWsEvent *)evp)->gen;
}

static inline AvantWsEvent *ws_active_event(void *evp, avant_int gen) {
  AvantWsEvent *ev = (AvantWsEvent *)evp;
  if (__builtin_expect(ev != NULL && ev == g_ws_active_ev &&
                       (uint64_t)gen == g_ws_active_gen && ev->kind == 1, 1)) {
    return ev;
  }
  return NULL;
}

avant_int avant_ws_view_byte_at(void *evp, avant_int gen, avant_int index) {
  AvantWsEvent *ev = ws_active_event(evp, gen);
  if (!ev || index < 0 || (size_t)index >= ev->len) {
    return -1;
  }
  return (avant_int)(unsigned char)ev->data[index];
}

char *avant_ws_view_body(void *evp, avant_int gen) {
  AvantWsEvent *ev = ws_active_event(evp, gen);
  if (!ev || ev->len == 0) { return avant_str_empty(); }
  return make_bytes(ev->data, ev->len);
}

char *avant_ws_view_text(void *evp, avant_int gen) {
  AvantWsEvent *ev = ws_active_event(evp, gen);
  if (!ev || !ev->is_text) { return NULL; }
  if (ev->len == 0) { return avant_str_empty(); }
  return make_string(ev->data, ev->len);
}

void avant_http_enable_ws_deflate(void *srvp) {
  AvantHttpServer *srv = (AvantHttpServer *)srvp;
  if (srv) { srv->ws_deflate_enabled = 1; }
}

/* Packed deflate config: bit 0 = client_no_ctx, bits 1..5 = client_wbits,
 * bit 6 = server_no_ctx, bits 7..11 = server_wbits. */
avant_int avant_ws_event_deflate_info(void *evp) {
  AvantWsConn *ws = ((AvantWsEvent *)evp)->ws;
  return (avant_int)((ws->deflate_client_no_ctx & 1) |
                     ((ws->deflate_client_wbits & 31) << 1) |
                     ((ws->deflate_server_no_ctx & 1) << 6) |
                     ((ws->deflate_server_wbits & 31) << 7));
}

avant_int avant_ws_event_max_message(void *evp) {
  return (avant_int)((AvantWsEvent *)evp)->srv->max_message;
}

char *avant_ws_event_dict(void *evp) {
  AvantWsConn *ws = ((AvantWsEvent *)evp)->ws;
  if (!ws->inflate_dict || ws->inflate_dict_len == 0) {
    return avant_str_empty();
  }
  return make_bytes(ws->inflate_dict, ws->inflate_dict_len);
}

avant_int avant_ws_event_set_dict(void *evp, const char *plain, avant_int win_size) {
  AvantWsConn *ws = ((AvantWsEvent *)evp)->ws;
  size_t plen = 0;
  const char *p = avant_str_bytes(plain, &plen);
  size_t w = win_size > 0 ? (size_t)win_size : 0;
  if (w == 0 || plen == 0) { return 1; }
  if (w > 32768) { w = 32768; }
  if (plen >= w) {
    char *nb = (char *)realloc(ws->inflate_dict, w);
    if (!nb) { return 0; }
    memcpy(nb, p + (plen - w), w);
    ws->inflate_dict = nb;
    ws->inflate_dict_len = w;
    return 1;
  }
  {
    size_t keep = ws->inflate_dict_len;
    size_t total = keep + plen;
    size_t drop = total > w ? total - w : 0;
    size_t new_len = total - drop;
    char *nb = (char *)malloc(new_len);
    if (!nb) { return 0; }
    if (keep > drop) {
      memcpy(nb, ws->inflate_dict + drop, keep - drop);
      memcpy(nb + (keep - drop), p, plen);
    } else {
      memcpy(nb, p, plen);
    }
    free(ws->inflate_dict);
    ws->inflate_dict = nb;
    ws->inflate_dict_len = new_len;
  }
  return 1;
}

/* Copy decompressed plaintext into a C-owned buffer bound to this dispatch so
 * WsView handlers can borrow ev->data safely even across GC. */
avant_int avant_ws_event_set_plain(void *evp, const char *plain) {
  AvantWsEvent *ev = (AvantWsEvent *)evp;
  size_t plen = 0;
  const char *p = avant_str_bytes(plain, &plen);
  free(ev->plain_buf);
  ev->plain_buf = NULL;
  if (plen == 0) {
    ev->data = "";
    ev->len = 0;
    return 1;
  }
  ev->plain_buf = (char *)malloc(plen);
  if (!ev->plain_buf) { return 0; }
  memcpy(ev->plain_buf, p, plen);
  ev->data = ev->plain_buf;
  ev->len = plen;
  return 1;
}

avant_int avant_ws_utf8_valid_bytes(const char *data) {
  size_t len = 0;
  const char *p = avant_str_bytes(data, &len);
  return ws_utf8_valid((const unsigned char *)p, len) ? 1 : 0;
}

void avant_ws_fail_direct(void *handle, avant_int id, avant_int code) {
  AvantWsConn *ws = (AvantWsConn *)handle;
  if (ws && ws == g_ws_active_conn && ws->id == id && !ws->dead) {
    (void)ws_uncork(ws);
    ws_fail(ws, (int)code);
  }
}

avant_int avant_ws_event_code(void *evp) {
  return ((AvantWsEvent *)evp)->code;
}

char *avant_ws_event_reason(void *evp) {
  AvantWsEvent *ev = (AvantWsEvent *)evp;
  if (ev->reason_len == 0) { return avant_str_empty(); }
  return make_string(ev->reason, ev->reason_len);
}

/* What a send or a close through std.http answers (WsSendError), from
 * ws_send_frame's answer: 1 sent or queued, 0 the connection is closed
 * (a close went before, a write failed for good, or this send cut it: a
 * frame begun whose rest could not be held; a cut record is dead), 2
 * refused whole for a full queue (the 1 MiB bound, or no memory to hold
 * it). */
static int32_t ws_send_sent(const AvantWsConn *ws, int sent) {
  if (sent > 0) {
    return 1;
  }
  return sent < 0 || ws_is_dead(ws) ? 0 : 2;
}

static int32_t ws_send_common_raw(void *srvp, avant_int id, int32_t opcode,
                                  int32_t check_deflate, const char *data,
                                  size_t len) {
  AvantHttpServer *srv = (AvantHttpServer *)srvp;
  AvantWsConn *ws;
  int ok;
  ws = g_ws_active_conn;
  if (ws && ws->id == id && (!srv || ws->srv == srv)) {
    if (ws_is_dead(ws)) {
      return 0;
    }
    if (check_deflate && __builtin_expect(ws->deflate_on, 0)) { return 3; }
    return ws_send_sent(ws, ws_send_frame(ws, opcode, data, len));
  }
  pthread_mutex_lock(&g_ws_mu);
  ws = srv ? ws_find(srv, id) : ws_find_global(id);
  /* A close already sent is found under the queue's lock (close_queued):
   * close_sent is the owner thread's own. */
  if (!ws || ws_is_dead(ws)) {
    pthread_mutex_unlock(&g_ws_mu);
    return 0;
  }
  if (check_deflate && __builtin_expect(ws->deflate_on, 0)) {
    pthread_mutex_unlock(&g_ws_mu);
    return 3;
  }
  ok = ws_send_sent(ws, ws_send_frame(ws, opcode, data, len));
  pthread_mutex_unlock(&g_ws_mu);
  return ok;
}

static int32_t ws_send_common(void *srvp, avant_int id, int32_t is_text,
                              const char *data) {
  size_t len;
  /* The data pointer names an Avant heap object held only in a C
   * register; nothing here is a safepoint (no allocation, no native wait:
   * g_ws_mu is a brief plain lock whose holders never stop), so no
   * collection runs on any thread meanwhile (the safepoint handshake;
   * before it this and the send and close entries below held a no-GC
   * region). */
  data = avant_str_bytes(data, &len);
  return ws_send_common_raw(srvp, id, is_text ? 1 : 2, 1, data, len);
}

avant_int avant_ws_send_text_by_id(avant_int id, const char *data) {
  return ws_send_common(NULL, id, 1, data);
}

avant_int avant_ws_send_text_bytes_by_id(avant_int id, const char *data) {
  return ws_send_common(NULL, id, 1, data);
}

avant_int avant_ws_send_bytes_by_id(avant_int id, const char *data) {
  return ws_send_common(NULL, id, 0, data);
}

static int ws_close_code_valid(int code);

int32_t avant_ws_close_conn(void *srvp, avant_int id, avant_int code,
                            const char *reason);

static int ws_close_code_valid(int code);

int32_t avant_ws_close_conn(void *srvp, avant_int id, avant_int code,
                            const char *reason) {
  AvantHttpServer *srv = (AvantHttpServer *)srvp;
  AvantWsConn *ws;
  unsigned char payload[125];
  size_t reason_len;
  size_t payload_len;
  int ok;
  reason = avant_str_bytes(reason, &reason_len);
  if (reason_len > 123) {
    reason_len = 123;
    while (reason_len > 0 && (((unsigned char)reason[reason_len] & 0xc0) == 0x80)) {
      reason_len--;
    }
  }
  if (!ws_close_code_valid((int)code)) { code = 1000; }
  payload[0] = (unsigned char)(code >> 8);
  payload[1] = (unsigned char)code;
  if (reason_len > 0) { memcpy(payload + 2, reason, reason_len); }
  payload_len = 2 + reason_len;
  pthread_mutex_lock(&g_ws_mu);
  ws = srv ? ws_find(srv, id) : ws_find_global(id);
  if (!ws || ws_is_dead(ws)) {
    pthread_mutex_unlock(&g_ws_mu);
    return 0;
  }
  /* The frame and the shutdown after it are decided together, under the
   * queue's lock (ws_send_frame sets close_queued with the frame queued);
   * marking the shutdown due first let the owner's flush shut the socket
   * down before the frame was queued. A close the queue cannot hold
   * changes nothing and may be tried again. */
  ok = ws_send_sent(ws, ws_send_close_frame(ws, (const char *)payload, payload_len));
  if (ok == 1 && pthread_equal(pthread_self(), ws->owner_tid)) {
    ws->close_sent = 1;
    ws_flush(ws);
  }
  pthread_mutex_unlock(&g_ws_mu);
  return ok;
}

avant_int avant_ws_close_by_id(avant_int id, avant_int code, const char *reason) {
  return avant_ws_close_conn(NULL, id, code, reason);
}

void *avant_http_req_ws_conn(void *reqp) {
  return ((AvantHttpReq *)reqp)->ws_conn;
}

void *avant_ws_event_conn(void *evp) {
  return ((AvantWsEvent *)evp)->ws;
}

/* Loop-thread send through the connection's record itself: no registry
 * lock, because the owner thread is the only socket writer and the
 * only thread that releases the record. The value carries the record's
 * address and the connection's id (it used to carry
 * the address alone, and a WsConn kept after `serve` returned read a
 * record the server's teardown had freed). The record is type-stable
 * and the id is checked first: a value of a connection that has closed
 * answers 0 here, whether its record is free or serves a later
 * connection. On the owner thread a matching id cannot change under
 * the call (only this thread releases the record); from any other
 * thread the send goes by the value's id under the registry's lock. */
static int32_t ws_send_raw_direct(void *handle, avant_int id, int32_t opcode,
                                  int32_t check_deflate, const char *data,
                                  size_t len) {
  AvantWsConn *ws = (AvantWsConn *)handle;
  if (__builtin_expect(ws != NULL && ws == g_ws_active_conn && ws->id == id, 1)) {
    if (ws->dead || ws->close_sent) { return 0; }
    if (check_deflate && __builtin_expect(ws->deflate_on, 0)) { return 3; }
    return ws_send_sent(ws, ws_send_frame(ws, opcode, data, len));
  }
  if (!ws || !ws_record_is(ws, id)) { return 0; }
  if (!ws_record_owned(ws)) {
    return ws_send_common_raw(NULL, id, opcode, check_deflate, data, len);
  }
  if (ws->dead || ws->close_sent) { return 0; }
  if (check_deflate && __builtin_expect(ws->deflate_on, 0)) { return 3; }
  return ws_send_sent(ws, ws_send_frame(ws, opcode, data, len));
}

static int32_t ws_send_direct(void *handle, avant_int id, int32_t is_text,
                              const char *data) {
  size_t len;
  data = avant_str_bytes(data, &len);
  return ws_send_raw_direct(handle, id, is_text ? 1 : 2, 1, data, len);
}

avant_int avant_ws_send_view_direct(void *handle, avant_int id, void *evp,
                                    avant_int gen) {
  AvantWsEvent *ev = ws_active_event(evp, gen);
  if (__builtin_expect(!ev, 0)) { return 0; }
  return ws_send_raw_direct(handle, id, ev->is_text ? 1 : 2, 1,
                            ev->data ? ev->data : "", ev->len);
}

avant_int avant_ws_send_compressed_direct(void *handle, avant_int id,
                                          avant_int is_text, const char *data) {
  size_t len;
  data = avant_str_bytes(data, &len);
  return ws_send_raw_direct(handle, id, (is_text ? 1 : 2) | 0x40, 0, data, len);
}

avant_int avant_ws_send_compressed_by_id(avant_int id, avant_int is_text,
                                         const char *data) {
  size_t len;
  data = avant_str_bytes(data, &len);
  return ws_send_common_raw(NULL, id, (is_text ? 1 : 2) | 0x40, 0, data, len);
}

avant_int avant_ws_server_wbits_direct(void *handle, avant_int id) {
  AvantWsConn *ws = (AvantWsConn *)handle;
  if (ws && ws == g_ws_active_conn && ws->id == id) {
    return (avant_int)ws->deflate_server_wbits;
  }
  if (ws && ws_record_is(ws, id) && ws_record_owned(ws)) {
    return (avant_int)ws->deflate_server_wbits;
  }
  pthread_mutex_lock(&g_ws_mu);
  ws = ws_find_global(id);
  avant_int wb = (ws && !ws_is_dead(ws)) ? (avant_int)ws->deflate_server_wbits : 15;
  pthread_mutex_unlock(&g_ws_mu);
  return wb;
}

avant_int avant_ws_server_wbits_by_id(avant_int id) {
  AvantWsConn *ws = g_ws_active_conn;
  if (ws && ws->id == id) { return (avant_int)ws->deflate_server_wbits; }
  pthread_mutex_lock(&g_ws_mu);
  ws = ws_find_global(id);
  avant_int wb = (ws && !ws_is_dead(ws)) ? (avant_int)ws->deflate_server_wbits : 15;
  pthread_mutex_unlock(&g_ws_mu);
  return wb;
}

avant_int avant_ws_send_text_direct(void *handle, avant_int id,
                                    const char *data) {
  return ws_send_direct(handle, id, 1, data);
}

avant_int avant_ws_send_text_bytes_direct(void *handle, avant_int id,
                                          const char *data) {
  return ws_send_direct(handle, id, 1, data);
}

avant_int avant_ws_send_bytes_direct(void *handle, avant_int id,
                                     const char *data) {
  return ws_send_direct(handle, id, 0, data);
}

avant_int avant_ws_close_direct(void *handle, avant_int id, avant_int code,
                                const char *reason) {
  AvantWsConn *ws = (AvantWsConn *)handle;
  unsigned char payload[125];
  size_t reason_len;
  int ok;
  if (!ws || !ws_record_is(ws, id)) { return 0; }
  if (!ws_record_owned(ws)) {
    return avant_ws_close_conn(NULL, id, code, reason);
  }
  if (ws->dead || ws->close_sent) { return 0; }
  reason = avant_str_bytes(reason, &reason_len);
  if (reason_len > 123) {
    reason_len = 123;
    while (reason_len > 0 && (((unsigned char)reason[reason_len] & 0xc0) == 0x80)) {
      reason_len--;
    }
  }
  if (!ws_close_code_valid((int)code)) { code = 1000; }
  payload[0] = (unsigned char)(code >> 8);
  payload[1] = (unsigned char)code;
  if (reason_len > 0) { memcpy(payload + 2, reason, reason_len); }
  /* close_sent only once the frame is queued or written (or a close went
   * before it): set first, a close refused for want of memory left the
   * connection marked closed with no close frame ever sent. */
  ok = ws_send_sent(ws, ws_send_close_frame(ws, (const char *)payload, 2 + reason_len));
  if (ok != 2) {
    ws->close_sent = 1;
  }
  ws_flush(ws);
  return ok;
}

/* Owner thread: a close frame from this side (a failure, the answer to
 * the peer's close, the server going away), then the shutdown once the
 * queue has drained. A close frame is never refused for the queue's
 * bound; with no memory to hold it the connection is cut (closed at the
 * loop's wakeup) rather than left open with no close to come. */
static void ws_close_from_owner(AvantWsConn *ws, const unsigned char *payload,
                                size_t len) {
  ws->close_sent = 1;
  if (ws_send_close_frame(ws, (const char *)payload, len) == 0) {
    (void)ws_cut(ws);
    return;
  }
  ws_flush(ws);
}

static void ws_fail(AvantWsConn *ws, int code) {
  unsigned char payload[2];
  if (ws->dead) { return; }
  /* Flush any corked reply bytes while ws is still alive so ws_close_from_owner
   * below does not drop the close frame after ws_set_dead(ws). */
  if (ws_uncork(ws) < 0) {
    ws_set_dead(ws);
    return;
  }
  ws_set_dead(ws);
  ws->pending_close_code = code;
  if (!ws->close_sent) {
    payload[0] = (unsigned char)(code >> 8);
    payload[1] = (unsigned char)code;
    ws_close_from_owner(ws, payload, 2);
  }
}

static int ws_close_code_valid(int code) {
  if (code < 1000 || code >= 5000) { return 0; }
  if (code == 1004 || code == 1005 || code == 1006 || code == 1015) {
    return 0;
  }
  if (code >= 1016 && code <= 1099) { return 0; }
  if (code >= 1000 && code <= 1014) { return 1; }
  if (code >= 3000) { return 1; }
  return 0;
}

/* The seam between the bytes and a WebSocket connection: a frame's head
 * read from the start of a buffer, with no connection and no socket (the
 * server's and the client's loops call these on their buffers, and the
 * parser's tests and fuzzers on theirs). */
typedef struct WsFrame {
  int fin;
  int rsv1;
  int opcode;
  size_t header_len;  /* the frame's head, its mask included */
  size_t payload_len;
} WsFrame;

/* ws_frame_next's and ws_client_frame_next's answers besides a close
 * code: the frame's end has not arrived, or it is whole. */
#define WS_FRAME_PARTIAL 0
#define WS_FRAME_WHOLE 1

/* A frame's payload length and the length of its head before any mask,
 * from its second byte on (len >= 2): 1 when read, 0 when the extended
 * length has not all arrived, -1 for a 64-bit length past 2^62 (no
 * peer sends one; refusing it keeps every sum of lengths far from
 * overflow). */
static inline __attribute__((always_inline)) int
ws_frame_length(const unsigned char *buf, size_t len, size_t *payload_len,
                size_t *header_len) {
  *payload_len = buf[1] & 0x7f;
  *header_len = 2;
  if (*payload_len == 126) {
    if (len < 4) { return 0; }
    *payload_len = ((size_t)buf[2] << 8) | buf[3];
    if (*payload_len < 126) { return -1; }
    *header_len = 4;
  } else if (*payload_len == 127) {
    uint64_t v = 0;
    int j;
    if (len < 10) { return 0; }
    for (j = 0; j < 8; j++) { v = (v << 8) | buf[2 + j]; }
    if (v < 65536 || v > (uint64_t)1 << 62) { return -1; }
    *payload_len = (size_t)v;
    *header_len = 10;
  }
  return 1;
}

/* The next frame the peer sent, at the start of buf (len bytes):
 * WS_FRAME_WHOLE when it has all arrived and may be read, *f filled;
 * WS_FRAME_PARTIAL when its end has not arrived; otherwise the close
 * code that fails the connection: 1002 for a protocol error (a reserved
 * bit, an unknown opcode, a control frame fragmented or over 125 bytes,
 * a continuation with no message begun or a new message inside one, a
 * frame masked otherwise than its sender must: a client masks every
 * frame and a server none, RFC 6455 5.1), 1009 for a message over
 * max_message. from_client is 1 for the server's reading of a client's
 * frames, 0 for the client's reading of a server's (each call passes a
 * constant). frag_opcode and frag_len are the fragmented message in
 * progress (-1 and 0 when none). The checks run in this order, each as
 * soon as its bytes are there, so a frame is refused before its payload
 * arrives (a client's buffer, like the server's, never holds more than
 * one message's limit and a read). The client checked none of these
 * (RFC 6455 5.2 and 5.5 hold at both ends): a server's continuations grew
 * its buffer without bound and an unknown opcode was skipped. */
static inline __attribute__((always_inline)) int
ws_frame_next_ext(const unsigned char *buf, size_t len, int frag_opcode,
                  size_t frag_len, size_t max_message, int from_client,
                  int allow_rsv1, int frag_rsv1, WsFrame *f) {
  int masked, got;
  if (len < 2) { return WS_FRAME_PARTIAL; }
  f->fin = (buf[0] & 0x80) != 0;
  if (buf[0] & 0x30) { return 1002; }
  f->rsv1 = (buf[0] & 0x40) != 0;
  f->opcode = buf[0] & 0x0f;
  if (f->rsv1 && (!allow_rsv1 || f->opcode == 0 || f->opcode >= 8 || frag_opcode >= 0)) {
    return 1002;
  }
  masked = (buf[1] & 0x80) != 0;
  got = ws_frame_length(buf, len, &f->payload_len, &f->header_len);
  if (got <= 0) { return got == 0 ? WS_FRAME_PARTIAL : 1002; }
  if (masked) {
    f->header_len += 4;
  }
  if (f->opcode >= 8) {
    if (!f->fin || f->payload_len > 125) { return 1002; }
    if (f->opcode != 8 && f->opcode != 9 && f->opcode != 10) {
      return 1002;
    }
  } else {
    if (f->opcode != 0 && f->opcode != 1 && f->opcode != 2) {
      return 1002;
    }
    if (f->opcode == 0 && frag_opcode < 0) { return 1002; }
    if (f->opcode != 0 && frag_opcode >= 0) { return 1002; }
    {
      int is_comp = f->rsv1 || (f->opcode == 0 && frag_rsv1);
      size_t limit = max_message;
      if (is_comp) {
        size_t slack = ((max_message / 65535u) + 2u) * 5u + 64u;
        limit = (slack <= SIZE_MAX - max_message) ? (max_message + slack) : SIZE_MAX;
      }
      size_t projected = frag_len + f->payload_len;
      if (f->payload_len > limit || projected > limit) {
        return 1009;
      }
    }
  }
  if (masked != from_client) { return 1002; }
  if (len < f->header_len) { return WS_FRAME_PARTIAL; }
  if (len < f->header_len + f->payload_len) { return WS_FRAME_PARTIAL; }
  return WS_FRAME_WHOLE;
}

static inline __attribute__((always_inline)) int
ws_frame_next(const unsigned char *buf, size_t len, int frag_opcode,
              size_t frag_len, size_t max_message, int from_client,
              WsFrame *f) {
  return ws_frame_next_ext(buf, len, frag_opcode, frag_len, max_message,
                           from_client, 0, 0, f);
}

/* A close frame's payload, unmasked (n bytes): 0 with its code and
 * reason (1005 and "" when it has none), 1002 for a one-byte payload or
 * a code no endpoint may send, 1007 for a reason that is not UTF-8. */
static int ws_close_payload(const unsigned char *payload, size_t n, int *code,
                            const char **reason, size_t *reason_len) {
  *code = 1005;
  *reason = "";
  *reason_len = 0;
  if (n == 1) { return 1002; }
  if (n >= 2) {
    *code = ((int)payload[0] << 8) | payload[1];
    if (!ws_close_code_valid(*code)) { return 1002; }
    *reason = (const char *)payload + 2;
    *reason_len = n - 2;
    if (!ws_utf8_valid((const unsigned char *)*reason, *reason_len)) {
      return 1007;
    }
  }
  return 0;
}

/* Frame parser over a contiguous byte slice (either borrowed from the loop's
 * shared recv_buf when conn->len == 0, or owned in conn->buf). Unfragmented
 * payloads are unmasked in place with SSE2 and dispatched borrowing the
 * slice; fragmented text messages validate UTF-8 incrementally and fail fast
 * with 1007 without waiting for FIN. */
/* Bound continuation frames per message: allow up to 1024 frames for small or
 * empty payloads, then at least 64 payload bytes per frame (up to 1,048,576
 * frames total) so 0-byte and tiny-fragment floods are rejected with 1009 at
 * 1025 frames while legitimate 4 MiB / 64-byte fragmented messages succeed. */
static inline uint32_t ws_max_frag_frames(size_t assembled_bytes) {
  size_t scaled = 1024u + (assembled_bytes / 64u);
  return scaled > 1048576u ? 1048576u : (uint32_t)scaled;
}

static void ws_process_buf(Conn *conn, struct us_socket_t *s,
                           unsigned char *base, size_t total, int borrowed) {
  AvantWsConn *ws = conn->ws;
  AvantHttpServer *srv = conn->srv;
  size_t off = 0;
  uint8_t prev_corking;
  if (!ws) { return; }
  (void)s;
  prev_corking = ws->corking;
  while (!ws->dead && off < total) {
    unsigned char *buf = base + off;
    size_t len = total - off;
    int opcode, st;
    size_t payload_len, header_len, frame_len;
    uint32_t m32;
    unsigned char *payload;
    WsFrame f;
    st = ws_frame_next_ext(buf, len, ws->frag_opcode, ws->frag_len,
                           (size_t)srv->max_message, 1, ws->deflate_on,
                           ws->frag_rsv1, &f);
    if (st != WS_FRAME_WHOLE) {
      if (st != WS_FRAME_PARTIAL) {
        (void)ws_uncork(ws);
        ws_fail(ws, st);
      }
      break;
    }
    opcode = f.opcode;
    payload_len = f.payload_len;
    header_len = f.header_len;
    frame_len = header_len + payload_len;
    memcpy(&m32, buf + header_len - 4, 4);
    payload = buf + header_len;
    ws_xor_inplace(payload, payload_len, m32);
    /* Cork replies only when more bytes follow in this recv chunk so single-
     * frame ping-pong echoes go out immediately with zero extra copy. */
    ws->corking = (off + frame_len < total) ? 1 : 0;
    if (opcode == 9) {
      ws_send_frame(ws, 10, (const char *)payload, payload_len);
      ws_flush(ws);
    } else if (opcode == 10) {
      /* pong: no action */
    } else if (opcode == 8) {
      int code;
      const char *reason;
      size_t reason_len;
      (void)ws_uncork(ws);
      st = ws_close_payload(payload, payload_len, &code, &reason, &reason_len);
      if (st) { ws_fail(ws, st); break; }
      ws->close_received = 1;
      ws->received_code = code;
      ws_set_dead(ws);
      if (!ws->event_dispatched) {
        ws->event_dispatched = 1;
        ws_dispatch_event(ws, 2, 0, NULL, 0, code, reason, reason_len);
      }
      if (!ws->close_sent) {
        ws_close_from_owner(ws, payload, payload_len);
      }
      off += frame_len;
      break;
    } else if (opcode == 0 || f.fin) {
      const char *msg = (const char *)payload;
      size_t msg_len = payload_len;
      int msg_opcode = opcode;
      if (opcode == 0) {
        if (++ws->frag_frames > ws_max_frag_frames(ws->frag_len + payload_len)) {
          (void)ws_uncork(ws);
          ws_fail(ws, 1009);
          break;
        }
        if (ws->frag_opcode == 1 && !ws->frag_rsv1 &&
            !ws_utf8_stream_feed(ws, payload, payload_len, f.fin)) {
          (void)ws_uncork(ws);
          ws_fail(ws, 1007);
          break;
        }
        if (ws->frag_len + payload_len > ws->frag_cap) {
          size_t want = ws->frag_cap ? ws->frag_cap * 2 : 1024;
          char *next;
          while (want < ws->frag_len + payload_len) { want *= 2; }
          next = (char *)realloc(ws->frag, want);
          if (!next) { (void)ws_uncork(ws); ws_fail(ws, 1009); break; }
          ws->frag = next;
          ws->frag_cap = want;
        }
        if (payload_len > 0) {
          memcpy(ws->frag + ws->frag_len, payload, payload_len);
        }
        ws->frag_len += payload_len;
        msg = ws->frag;
        msg_len = ws->frag_len;
        msg_opcode = ws->frag_opcode;
      }
      if (!f.fin) {
        /* Non-final continuation: validated and appended above. */
      } else if (opcode != 0 && msg_opcode == 1 && !f.rsv1 &&
                 !ws_utf8_valid((const unsigned char *)msg, msg_len)) {
        (void)ws_uncork(ws);
        ws_fail(ws, 1007);
        break;
      } else {
        int msg_rsv1 = (opcode == 0) ? ws->frag_rsv1 : f.rsv1;
        if (opcode == 0 && f.fin) { ws->frag_rsv1 = 0; }
        ws_dispatch_event_rsv(ws, 1, msg_opcode == 1, msg_rsv1, msg, msg_len,
                              0, NULL, 0);
      }
      if (opcode == 0 && f.fin) {
        free(ws->frag);
        ws->frag = NULL;
        ws->frag_len = 0;
        ws->frag_cap = 0;
        ws->frag_opcode = -1;
        ws->frag_frames = 0;
        ws->utf8_carry_len = 0;
      }
    } else {
      /* First fragment of a fragmented message. */
      ws->utf8_carry_len = 0;
      ws->frag_rsv1 = (uint8_t)f.rsv1;
      if (opcode == 1 && !f.rsv1 && !ws_utf8_stream_feed(ws, payload, payload_len, 0)) {
        (void)ws_uncork(ws);
        ws_fail(ws, 1007);
        break;
      }
      if (payload_len > 0) {
        if (payload_len > ws->frag_cap) {
          char *next = (char *)malloc(payload_len);
          if (!next) { (void)ws_uncork(ws); ws_fail(ws, 1009); break; }
          free(ws->frag);
          ws->frag = next;
          ws->frag_cap = payload_len;
        }
        memcpy(ws->frag, payload, payload_len);
      }
      ws->frag_len = payload_len;
      ws->frag_opcode = opcode;
      ws->frag_frames = 1;
    }
    off += frame_len;
  }
  ws->corking = prev_corking;
  (void)ws_uncork(ws);
  if (borrowed) {
    if (!ws->dead && off < total) {
      if (!conn_buf_append(conn, (const char *)base + off, total - off)) {
        ws_fail(ws, 1011);
      }
    }
    return;
  }
  if (off > 0) {
    if (conn->len > off) {
      memmove(conn->buf, conn->buf + off, conn->len - off);
    }
    conn->len -= off;
    if (conn->len == 0 && conn->cap > 8192) {
      free(conn->buf);
      conn->buf = NULL;
      conn->cap = 0;
    }
  }
}

static void ws_process(Conn *conn, struct us_socket_t *s) {
  ws_process_buf(conn, s, (unsigned char *)conn->buf, conn->len, 0);
}

avant_int avant_http_req_is_ws(void *reqp) {
  return ((AvantHttpReq *)reqp)->is_ws;
}

avant_int avant_http_req_ws_id(void *reqp) {
  AvantHttpReq *req = (AvantHttpReq *)reqp;
  return req->ws_conn ? req->ws_conn->id : 0;
}

static int ws_ieq(const char *a, size_t alen, const char *lit) {
  size_t i;
  for (i = 0; lit[i]; i++) {
    if (i >= alen) { return 0; }
    unsigned char ca = (unsigned char)a[i];
    unsigned char cb = (unsigned char)lit[i];
    if (ca >= 'A' && ca <= 'Z') { ca = (unsigned char)(ca + ('a' - 'A')); }
    if (ca != cb) { return 0; }
  }
  return i == alen;
}

static int ws_eq_lit(const char *a, size_t alen, const char *lit) {
  size_t n = strlen(lit);
  return alen == n && memcmp(a, lit, n) == 0;
}

static void ws_trim_ows(const char **p, const char **end) {
  while (*p < *end && (**p == ' ' || **p == '\t')) { (*p)++; }
  while (*end > *p && ((*end)[-1] == ' ' || (*end)[-1] == '\t')) { (*end)--; }
}

static int ws_parse_wbits_val(const char *p, const char *end, uint8_t *out) {
  int val = 0;
  ws_trim_ows(&p, &end);
  if (end - p >= 2 && p[0] == '"' && end[-1] == '"') {
    p++;
    end--;
  }
  if (p >= end || p[0] == '0') { return 0; }
  while (p < end) {
    if (*p < '0' || *p > '9') { return 0; }
    val = val * 10 + (*p - '0');
    if (val > 15) { return 0; }
    p++;
  }
  if (val < 8 || val > 15) { return 0; }
  *out = (uint8_t)val;
  return 1;
}

static const char *ws_find_unquoted(const char *p, const char *end, char ch) {
  int in_quote = 0;
  while (p < end) {
    if (in_quote) {
      if (*p == '\\' && p + 1 < end) {
        p += 2;
        continue;
      }
      if (*p == '"') { in_quote = 0; }
    } else {
      if (*p == '"') {
        in_quote = 1;
      } else if (*p == ch) {
        return p;
      }
    }
    p++;
  }
  return NULL;
}

/* Parse RFC 7692 permessage-deflate offers across all Sec-WebSocket-Extensions
 * headers. Selects the first valid offer and returns 1, or 0 if none matches. */
static int ws_parse_deflate_ext(const struct phr_header *headers,
                                size_t num_headers, uint8_t *c_no_ctx,
                                uint8_t *c_wbits, int *c_wbits_echo,
                                uint8_t *s_no_ctx, uint8_t *s_wbits,
                                int *s_wbits_echo) {
  size_t hi;
  for (hi = 0; hi < num_headers; hi++) {
    const char *p, *end;
    if (!headers[hi].name || !headers[hi].value || headers[hi].value_len == 0 ||
        !ws_ieq(headers[hi].name, headers[hi].name_len, "sec-websocket-extensions")) {
      continue;
    }
    p = headers[hi].value;
    end = p + headers[hi].value_len;
    while (p < end) {
      const char *comma = ws_find_unquoted(p, end, ',');
      const char *oend = comma ? comma : end;
      const char *semi = ws_find_unquoted(p, oend, ';');
      const char *nstart = p;
      const char *nend = semi ? semi : oend;
      int ok = 1;
      int seen_sn = 0, seen_cn = 0, seen_sw = 0, seen_cw = 0;
      uint8_t sw = 15, cw = 15;
      int cw_has_val = 0;
      ws_trim_ows(&nstart, &nend);
      if (ws_eq_lit(nstart, (size_t)(nend - nstart), "permessage-deflate")) {
        const char *pp = semi ? semi + 1 : oend;
        if (semi && semi + 1 == oend) { ok = 0; }
        while (pp < oend && ok) {
          const char *next_s = ws_find_unquoted(pp, oend, ';');
          const char *pend = next_s ? next_s : oend;
          const char *eq = (const char *)memchr(pp, '=', (size_t)(pend - pp));
          const char *ks = pp;
          const char *ke = eq ? eq : pend;
          if (next_s && next_s + 1 == oend) { ok = 0; break; }
          ws_trim_ows(&ks, &ke);
          if (ws_eq_lit(ks, (size_t)(ke - ks), "server_no_context_takeover")) {
            if (seen_sn || eq != NULL) { ok = 0; } else { seen_sn = 1; }
          } else if (ws_eq_lit(ks, (size_t)(ke - ks), "client_no_context_takeover")) {
            if (seen_cn || eq != NULL) { ok = 0; } else { seen_cn = 1; }
          } else if (ws_eq_lit(ks, (size_t)(ke - ks), "server_max_window_bits")) {
            if (seen_sw || eq == NULL || !ws_parse_wbits_val(eq + 1, pend, &sw)) {
              ok = 0;
            } else {
              seen_sw = 1;
            }
          } else if (ws_eq_lit(ks, (size_t)(ke - ks), "client_max_window_bits")) {
            if (seen_cw) {
              ok = 0;
            } else if (eq == NULL) {
              seen_cw = 1;
              cw = 15;
              cw_has_val = 0;
            } else if (!ws_parse_wbits_val(eq + 1, pend, &cw)) {
              ok = 0;
            } else {
              seen_cw = 1;
              cw_has_val = 1;
            }
          } else {
            ok = 0;
          }
          pp = next_s ? next_s + 1 : oend;
        }
        if (ok) {
          *c_no_ctx = (uint8_t)seen_cn;
          *c_wbits = cw;
          *c_wbits_echo = cw_has_val;
          *s_no_ctx = (uint8_t)seen_sn;
          *s_wbits = sw;
          *s_wbits_echo = seen_sw;
          return 1;
        }
      }
      p = comma ? comma + 1 : end;
    }
  }
  return 0;
}

avant_int avant_http_req_ws_upgrade(void *reqp, avant_int route) {
  AvantHttpReq *req = (AvantHttpReq *)reqp;
  AvantHttpServer *srv = req->srv;
  AvantWsConn *ws;
  char accept[29];
  char ext_hdr[192];
  char response[512];
  int response_len;
  int use_deflate = 0;
  uint8_t c_no_ctx = 0, c_wbits = 15, s_no_ctx = 0, s_wbits = 15;
  int c_wbits_echo = 0, s_wbits_echo = 0;
  size_t path_len = 0;
  if (!req->is_ws || req->upgraded) { return 0; }
  ws = ws_record_take();
  if (!ws) {
    us_socket_close(0, req->sock, 0, NULL);
    return 0;
  }
  while (path_len < req->target_len && req->target[path_len] != '?') {
    path_len++;
  }
  ws->path = (char *)malloc(path_len + 1);
  if (!ws->path) {
    ws_record_release(ws);
    us_socket_close(0, req->sock, 0, NULL);
    return 0;
  }
  memcpy(ws->path, req->target, path_len);
  ws->path[path_len] = 0;
  ws_accept_key(req->ws_key, strlen(req->ws_key), accept);
  ext_hdr[0] = 0;
  if (srv->ws_deflate_enabled &&
      ws_parse_deflate_ext(req->headers, req->num_headers, &c_no_ctx, &c_wbits,
                           &c_wbits_echo, &s_no_ctx, &s_wbits, &s_wbits_echo)) {
    int n = snprintf(ext_hdr, sizeof(ext_hdr),
                     "Sec-WebSocket-Extensions: permessage-deflate");
    if (n > 0 && (size_t)n < sizeof(ext_hdr) && s_no_ctx) {
      int r = snprintf(ext_hdr + n, sizeof(ext_hdr) - (size_t)n,
                       "; server_no_context_takeover");
      n = (r < 0) ? -1 : n + r;
    }
    if (n > 0 && (size_t)n < sizeof(ext_hdr) && c_no_ctx) {
      int r = snprintf(ext_hdr + n, sizeof(ext_hdr) - (size_t)n,
                       "; client_no_context_takeover");
      n = (r < 0) ? -1 : n + r;
    }
    if (n > 0 && (size_t)n < sizeof(ext_hdr) && s_wbits_echo) {
      int r = snprintf(ext_hdr + n, sizeof(ext_hdr) - (size_t)n,
                       "; server_max_window_bits=%u", (unsigned)s_wbits);
      n = (r < 0) ? -1 : n + r;
    }
    if (n > 0 && (size_t)n < sizeof(ext_hdr) && c_wbits_echo) {
      int r = snprintf(ext_hdr + n, sizeof(ext_hdr) - (size_t)n,
                       "; client_max_window_bits=%u", (unsigned)c_wbits);
      n = (r < 0) ? -1 : n + r;
    }
    if (n > 0 && (size_t)n + 3 <= sizeof(ext_hdr)) {
      memcpy(ext_hdr + n, "\r\n", 3);
      use_deflate = 1;
    } else {
      ext_hdr[0] = 0;
    }
  }
  response_len = snprintf(response, sizeof(response),
                          "HTTP/1.1 101 Switching Protocols\r\n"
                          "Upgrade: websocket\r\n"
                          "Connection: Upgrade\r\n"
                          "Sec-WebSocket-Accept: %s\r\n"
                          "%s\r\n",
                          accept, ext_hdr);
  if (response_len < 0 || (size_t)response_len >= sizeof(response) ||
      us_socket_write(0, req->sock, response, response_len, 0) != response_len) {
    ws_record_release(ws);
    us_socket_close(0, req->sock, 0, NULL);
    return 0;
  }
  ws->srv = srv;
  ws->route = route;
  ws->loop = loop_of_socket(req->sock);
  ws->sock = req->sock;
  ws->conn = req->conn;
  if (use_deflate) {
    ws->deflate_on = 1;
    ws->deflate_client_no_ctx = c_no_ctx;
    ws->deflate_client_wbits = c_wbits;
    ws->deflate_server_no_ctx = s_no_ctx;
    ws->deflate_server_wbits = s_wbits;
  }
  __atomic_store_n(&ws->owner_tid, pthread_self(), __ATOMIC_RELAXED);
  pthread_mutex_lock(&g_ws_mu);
  __atomic_store_n(&ws->id, ++g_next_ws_id, __ATOMIC_RELEASE);
  ws->next_all = srv->ws_all;
  srv->ws_all = ws;
  ws->next_global = g_ws_all;
  g_ws_all = ws;
  pthread_mutex_unlock(&g_ws_mu);
  req->conn->ws = ws;
  req->ws_conn = ws;
  req->upgraded = 1;
  /* The HTTP idle timeout ends; the WebSocket one starts (the
   * connection had none: a peer gone without a FIN or a reset kept its
   * connection until the process ended). */
  us_socket_timeout(0, req->sock, 0);
  us_socket_long_timeout(0, req->sock, 0);
  idle_arm(req->sock, srv->ws_idle_secs, srv->ws_idle_mins);
  return 1;
}

