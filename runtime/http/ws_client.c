/* ---- WebSocket client ---- */

/* A blocking pull client: one C loop thread per connection, an inbox
 * queue the calling Avant thread drains with recv. The loop thread
 * never calls Avant code and never allocates Avant heap, so it needs
 * no collector registration; recv copies a queued message into one
 * collector Bytes on the caller's thread. Client frames are masked,
 * as RFC 6455 requires of clients. */
typedef struct WsClientMsg {
  int is_text;
  int is_close;
  char *data;
  size_t len;
  struct WsClientMsg *next;
} WsClientMsg;

typedef struct WsClient {
  struct us_loop_t *loop;
  struct us_socket_context_t *ctx;
  struct us_socket_t *sock;
  pthread_t thread;
  char *buf;
  size_t len;
  size_t cap;
  char *frag;
  size_t frag_len;
  size_t frag_cap;
  int frag_opcode;
  uint32_t frag_frames;
  size_t max_message; /* the largest message taken (1009 past it) */
  char expected_accept[29];
  int handshake_done;
  int handshake_ok;
  int failed;
  /* The close code this side failed the connection with (1002, 1007,
   * 1009, 1011; std.ws's WsClosed.failed), 0 when it did not. */
  int fail_code;
  int closed;
  int close_sent;
  /* Loop thread: bytes came after the close or a failure and the
   * socket's timeout was armed to close it (ws_client_take). */
  int drop_armed;
  int close_code;
  /* The peer's close frame arrived (std.ws's WsClosed.clean), with its
   * reason's first bytes (a close frame's reason is at most 123). */
  int close_clean;
  size_t close_reason_len;
  char close_reason[124];
  char *request; /* the handshake, malloc'd to its length */
  size_t request_len;
  size_t request_sent; /* how much of it the socket has taken */
  size_t write_chunk; /* the most one write hands the socket */
  int want_close;
  WsClientMsg *in_head;
  WsClientMsg *in_tail;
  size_t in_bytes;
  WsOut *out_head;
  WsOut *out_tail;
  size_t out_bytes;
  pthread_mutex_t mu;
  pthread_cond_t cond;
  int users; /* operations in progress on it, under g_ws_client_mu */
} WsClient;

#define WS_CLIENT_INBOX_MAX (64u * 1024u * 1024u)
#define WS_CLIENT_OUT_MAX (1024u * 1024u)
#define WS_CLIENT_MAX_TIMEOUT_MS 3153600000000LL
#define WS_CLIENT_MAX_FRAG_FRAMES 1024u

static void ws_client_fail(WsClient *c, int code);

static void ws_client_inbox_push(WsClient *c, int is_text, int is_close,
                                 const char *data, size_t len) {
  size_t charge = len <= SIZE_MAX - sizeof(WsClientMsg) ? len + sizeof(WsClientMsg) : SIZE_MAX;
  pthread_mutex_lock(&c->mu);
  if (!is_close && (charge > WS_CLIENT_INBOX_MAX || c->in_bytes > WS_CLIENT_INBOX_MAX - charge)) {
    pthread_mutex_unlock(&c->mu);
    ws_client_fail(c, 1009);
    pthread_mutex_lock(&c->mu);
    c->closed = 1;
    pthread_cond_broadcast(&c->cond);
    pthread_mutex_unlock(&c->mu);
    return;
  }
  pthread_mutex_unlock(&c->mu);
  WsClientMsg *m = (WsClientMsg *)calloc(1, sizeof(WsClientMsg));
  if (!m) {
    if (is_close) {
      pthread_mutex_lock(&c->mu);
      pthread_cond_broadcast(&c->cond);
      pthread_mutex_unlock(&c->mu);
    }
    return;
  }
  m->is_text = is_text;
  m->is_close = is_close;
  if (len > 0) {
    m->data = (char *)malloc(len);
    if (!m->data) {
      free(m);
      if (is_close) {
        pthread_mutex_lock(&c->mu);
        pthread_cond_broadcast(&c->cond);
        pthread_mutex_unlock(&c->mu);
      }
      return;
    }
    memcpy(m->data, data, len);
  }
  m->len = len;
  pthread_mutex_lock(&c->mu);
  if (c->in_tail) { c->in_tail->next = m; } else { c->in_head = m; }
  c->in_tail = m;
  c->in_bytes += charge;
  if (is_close) {
    pthread_cond_broadcast(&c->cond);
  } else {
    pthread_cond_signal(&c->cond);
  }
  pthread_mutex_unlock(&c->mu);
}

static void ws_client_flush(WsClient *c) {
  pthread_mutex_lock(&c->mu);
  size_t piece = c->write_chunk;
  while (c->out_head) {
    WsOut *node = c->out_head;
    int full = 0;
    /* A piece at a time: the frame's whole rest
     * was passed as (int)remaining, negative for a frame over INT_MAX,
     * which only Linux's send clamping made work. */
    while (node->off < node->len) {
      size_t remaining = node->len - node->off;
      int want = remaining > piece ? (int)piece : (int)remaining;
      int written = us_socket_write(0, c->sock, node->data + node->off,
                                    want, 0);
      if (written < 0) { written = 0; }
      node->off += (size_t)written;
      if (c->out_bytes >= (size_t)written) {
        c->out_bytes -= (size_t)written;
      } else {
        c->out_bytes = 0;
      }
      if (written < want) {
        full = 1;
        break;
      }
    }
    if (full) { break; }
    c->out_head = node->next;
    if (!c->out_head) {
      c->out_tail = NULL;
      c->out_bytes = 0;
    }
    free(node->data);
    free(node);
  }
  pthread_mutex_unlock(&c->mu);
}

static void ws_client_random_fill(unsigned char *out, size_t n) {
  size_t got = 0;
  while (got < n) {
    ssize_t r = getrandom(out + got, n - got, 0);
    if (r > 0) {
      got += (size_t)r;
    } else if (r < 0 && errno == EINTR) {
      continue;
    } else {
      break;
    }
  }
  if (got < n) {
    FILE *f = fopen("/dev/urandom", "rbe");
    if (f) {
      got += fread(out + got, 1, n - got, f);
      fclose(f);
    }
  }
  if (got < n) {
    fprintf(stderr, "avant runtime: CSPRNG failure in ws_client_random\n");
    abort();
  }
}

/* Buffered fork-safe CSPRNG from getrandom(2): refills 1024 bytes per syscall
 * (256 four-byte client masks) and wipes consumed bytes for forward secrecy. */
static void ws_client_random(unsigned char *out, size_t n) {
  static __thread unsigned char t_rng_buf[1024];
  static __thread size_t t_rng_off = 1024;
  static __thread pid_t t_rng_pid = 0;
  if (n > 256) {
    ws_client_random_fill(out, n);
    return;
  }
  pid_t pid = getpid();
  if (pid != t_rng_pid || t_rng_off + n > sizeof(t_rng_buf)) {
    ws_client_random_fill(t_rng_buf, sizeof(t_rng_buf));
    t_rng_off = 0;
    t_rng_pid = pid;
  }
  memcpy(out, t_rng_buf + t_rng_off, n);
  memset(t_rng_buf + t_rng_off, 0, n);
  t_rng_off += n;
}

/* Queue one masked client frame. Loop thread flushes. */
static int ws_client_send_frame(WsClient *c, int opcode, const char *payload,
                                size_t len) {
  char header[14];
  size_t header_len = 0;
  unsigned char mask[4];
  char *framed;
  size_t framed_len;
  size_t i;
  WsOut *node;
  header[header_len++] = (char)(0x80 | (opcode & 0x0f));
  if (len < 126) {
    header[header_len++] = (char)(0x80 | len);
  } else if (len <= 65535) {
    header[header_len++] = (char)(0x80 | 126);
    header[header_len++] = (char)(len >> 8);
    header[header_len++] = (char)len;
  } else {
    int j;
    header[header_len++] = (char)(0x80 | 127);
    for (j = 7; j >= 0; j--) {
      header[header_len++] = (char)(len >> (j * 8));
    }
  }
  if (len > SIZE_MAX - (header_len + 4)) { return 2; }
  framed_len = header_len + 4 + len;
  pthread_mutex_lock(&c->mu);
  if (c->closed) {
    pthread_mutex_unlock(&c->mu);
    return 0;
  }
  if (opcode != 8 && c->out_bytes > 0 &&
      (framed_len > WS_CLIENT_OUT_MAX ||
       c->out_bytes > WS_CLIENT_OUT_MAX - framed_len)) {
    pthread_mutex_unlock(&c->mu);
    return 2;
  }
  pthread_mutex_unlock(&c->mu);
  ws_client_random(mask, 4);
  memcpy(header + header_len, mask, 4);
  header_len += 4;
  framed = (char *)malloc(framed_len ? framed_len : 1);
  if (!framed) { return 2; }
  memcpy(framed, header, header_len);
  if (len > 0) {
    uint32_t m32;
    memcpy(&m32, mask, 4);
    ws_copy_mask((unsigned char *)framed + header_len, (const unsigned char *)payload, len, m32);
  }
  node = (WsOut *)calloc(1, sizeof(WsOut));
  if (!node) { free(framed); return 2; }
  node->data = framed;
  node->len = framed_len;
  pthread_mutex_lock(&c->mu);
  if (c->closed) {
    pthread_mutex_unlock(&c->mu);
    free(framed);
    free(node);
    return 0;
  }
  if (opcode != 8 && c->out_bytes > 0 &&
      (framed_len > WS_CLIENT_OUT_MAX ||
       c->out_bytes > WS_CLIENT_OUT_MAX - framed_len)) {
    pthread_mutex_unlock(&c->mu);
    free(framed);
    free(node);
    return 2;
  }
  if (c->out_tail) { c->out_tail->next = node; } else { c->out_head = node; }
  c->out_tail = node;
  c->out_bytes += framed_len;
  pthread_mutex_unlock(&c->mu);
  if (c->loop) { us_wakeup_loop(c->loop); }
  return 1;
}

static WsClient *ws_client_of_socket(struct us_socket_t *s) {
  struct us_loop_t *loop = us_socket_context_loop(0, us_socket_context(0, s));
  return *(WsClient **)us_loop_ext(loop);
}

static int parse_response_head(const char *raw, size_t n, int *status,
                               struct phr_header *headers,
                               size_t *num_headers, int *pret);

/* The client's reading of the server's answer to its handshake, at the
 * start of buf (len bytes): 0 while the head has not all arrived (and is
 * not past the head limit), 1 when it is a valid acceptance, -1 when it
 * is not; *head_len is where the frames begin. RFC 6455 4.1 has the
 * client check the status line's code (101), the Upgrade field
 * (websocket), the Connection field (upgrade), the Sec-WebSocket-Accept
 * field (the value of the client's own key), and fail on an extension or
 * a subprotocol it did not ask for (it asks for none). The client
 * searched the whole head for " 101 " and for the accept value, so a
 * head with either inside any line passed. */
static int ws_client_handshake(const char *buf, size_t len,
                               const char *expected_accept, size_t *head_len) {
  int status = 0;
  struct phr_header headers[HTTP_MAX_HEADERS];
  size_t num_headers = 0;
  int pret = 0;
  size_t i;
  int upgrade = 0, connection = 0, accepts = 0, accept_ok = 0;
  size_t want = strlen(expected_accept);
  if (!parse_response_head(buf, len, &status, headers, &num_headers, &pret)) {
    if (pret == -2 && len <= HTTP_MAX_HEADER_BLOCK) {
      return 0;
    }
    return -1;
  }
  *head_len = (size_t)pret;
  if (status != 101 || (size_t)pret > HTTP_MAX_HEADER_BLOCK) {
    return -1;
  }
  (void)headers_unfold(headers, &num_headers);
  for (i = 0; i < num_headers; i++) {
    const char *nm = headers[i].name;
    size_t nl = headers[i].name_len;
    const char *v = headers[i].value;
    size_t vl = headers[i].value_len;
    if (ascii_ieq(nm, nl, "Upgrade", 7)) {
      upgrade |= token_list_has(v, vl, "websocket", 9);
    } else if (ascii_ieq(nm, nl, "Connection", 10)) {
      connection |= token_list_has(v, vl, "upgrade", 7);
    } else if (ascii_ieq(nm, nl, "Sec-WebSocket-Accept", 20)) {
      accepts++;
      accept_ok = vl == want && memcmp(v, expected_accept, want) == 0;
    } else if (ascii_ieq(nm, nl, "Sec-WebSocket-Extensions", 24) ||
               ascii_ieq(nm, nl, "Sec-WebSocket-Protocol", 22)) {
      size_t k;
      for (k = 0; k < vl; k++) {
        if (!resp_ows(v[k]) && v[k] != ',') {
          return -1;
        }
      }
    }
  }
  return upgrade && connection && accepts == 1 && accept_ok ? 1 : -1;
}

/* The client fails the connection (RFC 6455 7.1.7): a close frame with
 * code goes out if none has, and the socket is closed after it; recv then
 * reads the end (1006: no close frame came). Loop thread. */
static void ws_client_fail(WsClient *c, int code) {
  unsigned char payload[2];
  int send;
  payload[0] = (unsigned char)(code >> 8);
  payload[1] = (unsigned char)code;
  pthread_mutex_lock(&c->mu);
  send = !c->close_sent;
  c->close_sent = 1;
  c->failed = 1;
  if (!c->fail_code) {
    c->fail_code = code;
  }
  pthread_mutex_unlock(&c->mu);
  if (send) {
    ws_client_send_frame(c, 8, (const char *)payload, 2);
  }
  if (c->sock && !us_socket_is_closed(0, c->sock)) {
    ws_client_flush(c);
    us_socket_close(0, c->sock, 0, NULL);
  }
}

/* The client's reading of its buffer on the loop thread. The fields the
 * caller's thread reads (the handshake's outcome, failed, closed, the
 * close frame's code and reason, close_sent) are written under the
 * client's mutex, as the caller reads them: they were written with no
 * lock, so a reader holding the mutex could miss the change it waited
 * for. */
static void ws_client_process(WsClient *c) {
  size_t off = 0;
  if (c->failed || c->close_clean) {
    /* Nothing more is read once the connection has failed or the
     * server's close frame has come (RFC 6455 5.5.1: nothing follows it);
     * the frames after a close were read as messages, and a second
     * close as another end. */
    return;
  }
  while (off < c->len) {
    unsigned char *buf = (unsigned char *)c->buf + off;
    size_t len = c->len - off;
    if (!c->handshake_done) {
      size_t head_len = 0;
      int hs = ws_client_handshake((const char *)buf, len, c->expected_accept,
                                   &head_len);
      if (hs == 0) {
        break;
      }
      if (hs > 0) {
        off += head_len;
      }
      pthread_mutex_lock(&c->mu);
      c->handshake_done = 1;
      c->handshake_ok = hs > 0;
      if (hs < 0) {
        c->failed = 1;
      }
      pthread_cond_broadcast(&c->cond);
      pthread_mutex_unlock(&c->mu);
      if (hs < 0) { break; }
      continue;
    }
    {
      WsFrame f;
      int st = ws_frame_next(buf, len, c->frag_opcode, c->frag_len,
                             c->max_message, 0, &f);
      int fin = f.fin;
      int opcode = f.opcode;
      size_t payload_len = f.payload_len;
      size_t frame_len;
      unsigned char *payload;
      if (st != WS_FRAME_WHOLE) {
        if (st != WS_FRAME_PARTIAL) {
          ws_client_fail(c, st);
        }
        break;
      }
      frame_len = f.header_len + payload_len;
      payload = buf + f.header_len;
      if (opcode == 9) {
        int rc = ws_client_send_frame(c, 10, (const char *)payload, payload_len);
        if (rc == 2) {
          ws_client_fail(c, 1008);
          break;
        } else if (rc == 0) {
          break;
        }
      } else if (opcode == 10) {
        /* A pong: nothing to do. */
      } else if (opcode == 8) {
        int code;
        const char *reason;
        size_t reason_len;
        int send;
        st = ws_close_payload(payload, payload_len, &code, &reason, &reason_len);
        if (st) {
          ws_client_fail(c, st);
          break;
        }
        pthread_mutex_lock(&c->mu);
        c->close_code = code;
        memcpy(c->close_reason, reason, reason_len);
        c->close_reason_len = reason_len;
        c->close_clean = 1;
        send = !c->close_sent;
        c->close_sent = 1;
        pthread_mutex_unlock(&c->mu);
        /* The close is answered with one (RFC 6455 5.5.1), queued before
         * the client counts as closed: once closed it queues nothing, and
         * the answer was set closed first, so it never went out. */
        if (send) {
          ws_client_send_frame(c, 8, (const char *)payload, payload_len);
        }
        pthread_mutex_lock(&c->mu);
        c->closed = 1;
        pthread_cond_broadcast(&c->cond);
        pthread_mutex_unlock(&c->mu);
        ws_client_inbox_push(c, 0, 1, NULL, 0);
        off += frame_len;
        break;
      } else if (opcode == 0 || !fin) {
        /* A fragment: ws_frame_next has checked that it begins a message
         * or continues the one begun, and that the message stays within
         * the limit. */
        if (opcode != 0) {
          c->frag_opcode = opcode;
          c->frag_frames = 1;
        } else {
          if (++c->frag_frames > WS_CLIENT_MAX_FRAG_FRAMES) {
            ws_client_fail(c, 1009);
            break;
          }
        }
        if (c->frag_len + payload_len > c->frag_cap) {
          size_t want = c->frag_cap ? c->frag_cap * 2 : 1024;
          char *next;
          while (want < c->frag_len + payload_len) { want *= 2; }
          next = (char *)realloc(c->frag, want);
          if (!next) { ws_client_fail(c, 1011); break; }
          c->frag = next;
          c->frag_cap = want;
        }
        if (payload_len > 0) {
          memcpy(c->frag + c->frag_len, payload, payload_len);
        }
        c->frag_len += payload_len;
        if (fin) {
          if (c->frag_opcode == 1 &&
              !ws_utf8_valid((const unsigned char *)c->frag, c->frag_len)) {
            ws_client_fail(c, 1007);
            break;
          }
          ws_client_inbox_push(c, c->frag_opcode == 1, 0, c->frag,
                               c->frag_len);
          c->frag_len = 0;
          c->frag_opcode = -1;
          c->frag_frames = 0;
        }
      } else {
        if (opcode == 1 && !ws_utf8_valid(payload, payload_len)) {
          ws_client_fail(c, 1007);
          break;
        }
        ws_client_inbox_push(c, opcode == 1, 0, (const char *)payload,
                             payload_len);
      }
      off += frame_len;
      if (c->failed || c->close_clean) {
        break;
      }
    }
  }
  if (off > 0) {
    if (c->len > off) {
      memmove(c->buf, c->buf + off, c->len - off);
    }
    c->len -= off;
  }
}

static struct us_socket_t *ws_client_on_open(struct us_socket_t *s,
                                             int is_client, char *ip,
                                             int ip_length) {
  WsClient *c = ws_client_of_socket(s);
  (void)is_client;
  (void)ip;
  (void)ip_length;
  c->sock = s;
  /* The handshake goes out only now: writing on a still-connecting
   * socket corrupts the semi-socket state machine (the fetch rule). */
  /* All of it, under the call's deadline: one
   * us_socket_write ignored its count, so a handshake the socket took in
   * part was cut and the server waited for the rest; the rest is now
   * sent each time the socket is writable (ws_client_on_writable), by
   * the loop the server's queue and the HTTP client use. */
  (void)sock_write_rest(s, c->request, c->request_len, &c->request_sent,
                          c->write_chunk);
  return s;
}

/* Bytes the server sent, appended to the client's buffer and read
 * (ws_client_on_data; the parser's tests call it on a client with no
 * socket). */
static void ws_client_take(WsClient *c, const char *data, size_t length) {
  if (__builtin_expect(c->failed || c->close_clean, 0)) {
    /* Nothing after the server's close frame, or after this side failed
     * the connection, is read (ws_client_process); it was still kept in
     * the buffer, with no bound, until the program closed the
     * connection, so a server that went on sending grew the client by
     * all it sent. Dropped; a server that keeps sending is closed at the
     * socket's next timeout tick (at most 4 s). */
    if (c->sock && !c->drop_armed && !us_socket_is_closed(0, c->sock)) {
      c->drop_armed = 1;
      us_socket_timeout(0, c->sock, 1);
    }
    return;
  }
  if (c->len + length > c->cap) {
    size_t want = c->cap ? c->cap : 8192;
    char *next;
    while (want < c->len + length) { want *= 2; }
    next = (char *)realloc(c->buf, want);
    if (!next) { ws_client_fail(c, 1011); return; }
    c->buf = next;
    c->cap = want;
  }
  if (length > 0) {
    memcpy(c->buf + c->len, data, length);
  }
  c->len += length;
  ws_client_process(c);
  if (__builtin_expect(c->failed || c->close_clean, 0)) {
    /* What follows the close frame or the failure in this read is
     * dropped too, as a later read's is: the client ends in the same
     * state however the bytes were cut into reads. */
    c->len = 0;
  }
}

static struct us_socket_t *ws_client_on_data(struct us_socket_t *s, char *data,
                                             int length) {
  ws_client_take(ws_client_of_socket(s), data, (size_t)length);
  return s;
}

static struct us_socket_t *ws_client_on_close(struct us_socket_t *s, int code,
                                              void *reason) {
  WsClient *c = ws_client_of_socket(s);
  (void)code;
  (void)reason;
  pthread_mutex_lock(&c->mu);
  c->closed = 1;
  pthread_cond_broadcast(&c->cond);
  pthread_mutex_unlock(&c->mu);
  ws_client_inbox_push(c, 0, 1, NULL, 0);
  return s;
}

static struct us_socket_t *ws_client_on_end(struct us_socket_t *s) {
  us_socket_shutdown(0, s);
  return us_socket_close(0, s, 0, NULL);
}

static struct us_socket_t *ws_client_on_timeout(struct us_socket_t *s) {
  return us_socket_close(0, s, 0, NULL);
}

static struct us_socket_t *ws_client_on_writable(struct us_socket_t *s) {
  WsClient *c = ws_client_of_socket(s);
  if (c->request_sent < c->request_len) {
    (void)sock_write_rest(s, c->request, c->request_len, &c->request_sent,
                          c->write_chunk);
    return s;
  }
  ws_client_flush(c);
  return s;
}

static struct us_socket_t *ws_client_on_connect_error(struct us_socket_t *s,
                                                      int code) {
  WsClient *c = ws_client_of_socket(s);
  (void)code;
  pthread_mutex_lock(&c->mu);
  c->failed = 1;
  c->closed = 1;
  pthread_cond_broadcast(&c->cond);
  pthread_mutex_unlock(&c->mu);
  return us_socket_close(0, s, 0, NULL);
}

static void ws_client_wakeup(struct us_internal_callback_t *cb) {
  struct us_loop_t *loop = (struct us_loop_t *)cb;
  WsClient *c = *(WsClient **)us_loop_ext(loop);
  int want_close;
  if (!c) { return; }
  pthread_mutex_lock(&c->mu);
  want_close = c->want_close;
  pthread_mutex_unlock(&c->mu);
  if (want_close) {
    if (c->sock && !us_socket_is_closed(0, c->sock)) {
      ws_client_flush(c);
      us_socket_close(0, c->sock, 0, NULL);
    }
    return;
  }
  if (c->sock && !us_socket_is_closed(0, c->sock)) {
    ws_client_flush(c);
  }
}

static void *ws_client_thread_main(void *arg) {
  WsClient *c = (WsClient *)arg;
  us_loop_run(c->loop);
  return NULL;
}

static void ws_client_free(WsClient *c) {
  WsClientMsg *m = c->in_head;
  while (m) {
    WsClientMsg *next = m->next;
    free(m->data);
    free(m);
    m = next;
  }
  while (c->out_head) {
    WsOut *next = c->out_head->next;
    free(c->out_head->data);
    free(c->out_head);
    c->out_head = next;
  }
  c->out_tail = NULL;
  c->out_bytes = 0;
  if (c->ctx) { us_socket_context_free(0, c->ctx); }
  if (c->loop) { us_loop_free(c->loop); }
  free(c->buf);
  free(c->frag);
  free(c->request);
  pthread_mutex_destroy(&c->mu);
  pthread_cond_destroy(&c->cond);
  free(c);
}

static avant_int ws_client_register(WsClient *c);

/* Marks the client closed (a recv waiting on another thread returns) and
 * has its loop close the socket and end (ws_client_wakeup). Caller's
 * thread. */
static void ws_client_stop(WsClient *c) {
  pthread_mutex_lock(&c->mu);
  c->closed = 1;
  c->want_close = 1;
  pthread_cond_broadcast(&c->cond);
  pthread_mutex_unlock(&c->mu);
  us_wakeup_loop(c->loop);
}

/* The clients' connect, its host lookup included, made with the thread
 * native, as the loop that follows runs: getaddrinfo may wait seconds
 * for a resolver, and a thread counted as running held every other
 * thread's collection for as long (one slow lookup in a task stopped the
 * whole program, an HTTP server's loops included). The host is a heap
 * string: it is copied into C memory first, since a native thread reads
 * no heap object (another thread's collection may move it). NULL when
 * the connect cannot begin. */
static struct us_socket_t *http_connect_native(struct us_socket_context_t *ctx,
                                               const char *host,
                                               avant_int port) {
  struct us_socket_t *sock;
  size_t n = strlen(host);
  char *copy = (char *)malloc(n + 1);
  if (!copy) {
    return NULL;
  }
  memcpy(copy, host, n + 1);
  avant_task_run_give();
  avant_gc_native_begin();
  sock = us_socket_context_connect(0, ctx, copy, (int)port, NULL, 0, 0);
  avant_gc_native_end();
  avant_task_run_take();
  free(copy);
  return sock;
}

/* The connection's id, never 0; 0 with a status through
 * avant_http_take_status: 1 connect failure, 2 timeout, 3 invalid
 * handshake, 4 out of memory. max_message is the largest message the
 * client takes, as the server's (0 or less: 1 MiB); a server's message
 * past it fails the connection with 1009. */
avant_int avant_ws_client_connect(const char *host, avant_int port,
                                  const char *target, const char *key_b64,
                                  const char *extra_headers,
                                  avant_int timeout_ms,
                                  avant_int max_message) {
  WsClient *c;
  avant_int id;
  struct us_socket_context_options_t options;
  int request_len;
  struct timespec deadline;
  set_status(0);
  /* A port outside 0..65535 cannot connect. */
  if (port < 0 || port > 65535) {
    set_status(1);
    return 0;
  }
  c = (WsClient *)calloc(1, sizeof(WsClient));
  if (c) {
    c->write_chunk = http_ws_write_chunk();
  }
  if (!c) { set_status(4); return 0; }
  c->frag_opcode = -1;
  c->max_message = max_message > 0 ? (size_t)max_message : 1048576;
  c->close_code = 1006;
  pthread_mutex_init(&c->mu, NULL);
  /* The handshake's and recv's deadlines are kept on CLOCK_MONOTONIC: read
   * from the wall clock and waited for on
   * it, a step of the system clock during the wait shortened or
   * lengthened them (an hour back: the wait ended at once). The HTTP
   * client's deadline is a timer of its loop and was never affected. */
  {
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&c->cond, &attr);
    pthread_condattr_destroy(&attr);
  }
  ws_accept_key(key_b64, strlen(key_b64), c->expected_accept);
  c->loop = us_create_loop(0, US_LOOP_CB(ws_client_wakeup), srv_pre, srv_post,
                           (unsigned int)sizeof(WsClient *));
  if (!c->loop) { ws_client_free(c); set_status(1); return 0; }
  *(WsClient **)us_loop_ext(c->loop) = c;
  memset(&options, 0, sizeof(options));
  c->ctx = us_create_socket_context(0, c->loop, 0, options);
  if (!c->ctx) { ws_client_free(c); set_status(1); return 0; }
  us_socket_context_on_open(0, c->ctx, ws_client_on_open);
  us_socket_context_on_data(0, c->ctx, ws_client_on_data);
  us_socket_context_on_writable(0, c->ctx, ws_client_on_writable);
  us_socket_context_on_close(0, c->ctx, ws_client_on_close);
  us_socket_context_on_timeout(0, c->ctx, ws_client_on_timeout);
  us_socket_context_on_end(0, c->ctx, ws_client_on_end);
  us_socket_context_on_connect_error(0, c->ctx, ws_client_on_connect_error);
  /* The handshake is built to its own length: it was
   * formatted into 2048 bytes on the stack and then copied by the length
   * snprintf would have written, so a target or a host longer than about
   * 1,900 bytes overran both buffers (glibc's fortified memcpy stopped
   * the program: "buffer overflow detected", SIGABRT). */
#define WS_CLIENT_HANDSHAKE_V4 "GET %s HTTP/1.1\r\nHost: %s:%d\r\n" \
                               "Upgrade: websocket\r\nConnection: Upgrade\r\n" \
                               "Sec-WebSocket-Key: %s\r\n" \
                               "Sec-WebSocket-Version: 13\r\n%s\r\n"
#define WS_CLIENT_HANDSHAKE_V6 "GET %s HTTP/1.1\r\nHost: [%s]:%d\r\n" \
                               "Upgrade: websocket\r\nConnection: Upgrade\r\n" \
                               "Sec-WebSocket-Key: %s\r\n" \
                               "Sec-WebSocket-Version: 13\r\n%s\r\n"
  const char *eh = extra_headers ? extra_headers : "";
  const char *fmt = strchr(host, ':') ? WS_CLIENT_HANDSHAKE_V6 : WS_CLIENT_HANDSHAKE_V4;
  request_len = snprintf(NULL, 0, fmt, target, host,
                         (int)port, key_b64, eh);
  c->request = request_len > 0 ? (char *)malloc((size_t)request_len + 1) : NULL;
  if (!c->request) { ws_client_free(c); set_status(4); return 0; }
  snprintf(c->request, (size_t)request_len + 1, fmt, target,
           host, (int)port, key_b64, eh);
#undef WS_CLIENT_HANDSHAKE_V4
#undef WS_CLIENT_HANDSHAKE_V6
  c->request_len = (size_t)request_len;
  {
    struct us_socket_t *sock = http_connect_native(c->ctx, host, port);
    if (!sock) {
      ws_client_free(c);
      set_status(1);
      return 0;
    }
    c->sock = sock;
  }
  if (pthread_create(&c->thread, NULL, ws_client_thread_main, c) != 0) {
    /* The connecting socket is closed first: freeing the context and the
     * loop does not close the sockets in them, and its descriptor was
     * lost, one a failed call. */
    us_socket_close(0, c->sock, 0, NULL);
    us_internal_free_closed_sockets(c->loop);
    c->sock = NULL;
    ws_client_free(c);
    set_status(1);
    return 0;
  }
  {
    avant_int clamped_ms = timeout_ms <= 0 ? 10000
      : (timeout_ms > WS_CLIENT_MAX_TIMEOUT_MS ? WS_CLIENT_MAX_TIMEOUT_MS : timeout_ms);
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_sec += clamped_ms / 1000;
    deadline.tv_nsec += (long)(clamped_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
      deadline.tv_sec++;
      deadline.tv_nsec -= 1000000000L;
    }
  }
  /* The handshake wait is native (rule 2), the task's run given back;
   * host, target and the key are not read after it. */
  avant_task_run_give();
  avant_gc_lock(&c->mu);
  while (!c->handshake_done && !c->failed && !c->closed) {
    if (avant_gc_cond_timedwait(&c->cond, &c->mu, &deadline) != 0) {
      break;
    }
  }
  {
    int ok = c->handshake_ok;
    int failed = c->failed;
    int closed = c->closed;
    int answered = c->handshake_done;
    pthread_mutex_unlock(&c->mu);
    avant_task_run_take();
    if (!ok) {
      ws_client_stop(c);
      avant_task_run_give();
      avant_gc_native_begin();
      pthread_join(c->thread, NULL);
      avant_gc_native_end();
      avant_task_run_take();
      ws_client_free(c);
      /* A refused handshake or immediate EOF is 3 (std.ws: "handshake failed"). */
      set_status((!failed && !closed) ? 2 : (answered || closed) ? 3 : 1);
      return 0;
    }
  }
  id = ws_client_register(c);
  if (id == 0) {
    ws_client_stop(c);
    avant_task_run_give();
    avant_gc_native_begin();
    pthread_join(c->thread, NULL);
    avant_gc_native_end();
    avant_task_run_take();
    ws_client_free(c);
    set_status(4);
    return 0;
  }
  return id;
}

static __thread int32_t g_ws_client_last_is_text;

/* The open client connections, by id. An
 * Avant WsConnection value is the id alone. The registry used to hold
 * addresses and the value was the address: after close freed a
 * WsClient, the next ws.connect was given the same address, and a copy
 * of the closed value then sent on, and closed, the new connection; and
 * an operation tested membership and then used the client with no lock
 * held, so a close on another thread in between freed it under the
 * operation. An id is never given twice, so a copy of a closed value
 * finds nothing and every operation through it gives its "closed"
 * answer. An operation takes the client with ws_client_acquire, which
 * counts it as a user under the registry's lock, and gives it back with
 * ws_client_release; close takes the client out of the registry first,
 * so no new user can find it, and frees it only when its users are
 * gone. */
typedef struct WsClientReg {
  avant_int id;
  WsClient *c;
  struct WsClientReg *next;
} WsClientReg;

static pthread_mutex_t g_ws_client_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_ws_client_idle = PTHREAD_COND_INITIALIZER;
static WsClientReg *g_ws_clients;
static avant_int g_ws_client_next_id;

/* The open client numbered id, counted as in use; NULL when there is
 * none (closed, or never opened). */
static WsClient *ws_client_acquire(avant_int id) {
  WsClientReg *r;
  WsClient *c = NULL;
  pthread_mutex_lock(&g_ws_client_mu);
  for (r = g_ws_clients; r; r = r->next) {
    if (r->id == id) {
      c = r->c;
      c->users++;
      break;
    }
  }
  pthread_mutex_unlock(&g_ws_client_mu);
  return c;
}

static void ws_client_release(WsClient *c) {
  pthread_mutex_lock(&g_ws_client_mu);
  c->users--;
  if (c->users == 0) {
    pthread_cond_broadcast(&g_ws_client_idle);
  }
  pthread_mutex_unlock(&g_ws_client_mu);
}

/* The new id, or 0 when memory ran out. */
static avant_int ws_client_register(WsClient *c) {
  WsClientReg *r = (WsClientReg *)malloc(sizeof(WsClientReg));
  avant_int id;
  if (!r) { return 0; }
  r->c = c;
  pthread_mutex_lock(&g_ws_client_mu);
  id = ++g_ws_client_next_id;
  r->id = id;
  r->next = g_ws_clients;
  g_ws_clients = r;
  pthread_mutex_unlock(&g_ws_client_mu);
  return id;
}

/* Takes the client numbered id out of the registry and returns it; NULL
 * when it is not there (a second close). */
static WsClient *ws_client_unregister(avant_int id) {
  WsClientReg **link = &g_ws_clients;
  WsClient *c = NULL;
  pthread_mutex_lock(&g_ws_client_mu);
  while (*link) {
    if ((*link)->id == id) {
      WsClientReg *dead = *link;
      *link = dead->next;
      c = dead->c;
      free(dead);
      break;
    }
    link = &(*link)->next;
  }
  pthread_mutex_unlock(&g_ws_client_mu);
  return c;
}

avant_int avant_ws_client_last_is_text(void) { return g_ws_client_last_is_text; }

/* std.ws's WsClosed: whether the peer's close frame arrived, and its
 * reason ("" without one, and for a connection this side closed: its
 * record is gone). */
avant_int avant_ws_client_close_clean(avant_int id) {
  WsClient *c = ws_client_acquire(id);
  avant_int clean;
  if (!c) { return 0; }
  pthread_mutex_lock(&c->mu);
  clean = c->close_clean;
  pthread_mutex_unlock(&c->mu);
  ws_client_release(c);
  return clean;
}

char *avant_ws_client_close_reason(avant_int id) {
  WsClient *c = ws_client_acquire(id);
  char reason[124];
  size_t n;
  if (!c) { return avant_str_empty(); }
  pthread_mutex_lock(&c->mu);
  n = c->close_reason_len;
  memcpy(reason, c->close_reason, n);
  pthread_mutex_unlock(&c->mu);
  /* Not read after this: the allocation below may collect. */
  ws_client_release(c);
  return make_string(reason, n);
}

/* std.ws's own reading of the status a client call left (std.http's
 * avant_http_take_status: a C function is bound by one module). */
avant_int avant_ws_client_take_status(void) {
  return avant_http_take_status();
}

/* The close code this side failed the connection with, 0 when it did
 * not (or the connection is gone). */
avant_int avant_ws_client_fail_code(avant_int id) {
  WsClient *c = ws_client_acquire(id);
  avant_int code;
  if (!c) { return 0; }
  pthread_mutex_lock(&c->mu);
  code = c->fail_code;
  pthread_mutex_unlock(&c->mu);
  ws_client_release(c);
  return code;
}

avant_int avant_ws_client_close_code(avant_int id) {
  WsClient *c = ws_client_acquire(id);
  avant_int code;
  if (!c) { return 1006; }
  pthread_mutex_lock(&c->mu);
  code = c->close_code;
  pthread_mutex_unlock(&c->mu);
  ws_client_release(c);
  return code;
}

/* One queued message as Bytes; status 1 when the connection is closed
 * with nothing queued, 2 on timeout. timeout_ms < 0 waits forever. */
/* gc-lint: holds nothing (the message is C memory; nothing heap is read after make_bytes). */
char *avant_ws_client_recv(avant_int id, avant_int timeout_ms) {
  WsClient *c = ws_client_acquire(id);
  WsClientMsg *m;
  char *out;
  int closed;
  set_status(0);
  if (!c) {
    set_status(1);
    return avant_str_empty();
  }
  /* The receive wait is native (rule 2), the task's run given back:
   * the message is C memory. */
  avant_task_run_give();
  avant_gc_lock(&c->mu);
  if (timeout_ms < 0) {
    while (!c->in_head && !c->closed) {
      avant_gc_cond_wait(&c->cond, &c->mu);
    }
  } else {
    struct timespec deadline;
    avant_int clamped_ms = timeout_ms > WS_CLIENT_MAX_TIMEOUT_MS ? WS_CLIENT_MAX_TIMEOUT_MS : timeout_ms;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_sec += clamped_ms / 1000;
    deadline.tv_nsec += (long)(clamped_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
      deadline.tv_sec++;
      deadline.tv_nsec -= 1000000000L;
    }
    while (!c->in_head && !c->closed) {
      if (avant_gc_cond_timedwait(&c->cond, &c->mu, &deadline) != 0) {
        break;
      }
    }
  }
  m = c->in_head;
  if (m) {
    c->in_head = m->next;
    if (!c->in_head) { c->in_tail = NULL; }
    size_t charge = m->len + sizeof(WsClientMsg);
    if (c->in_bytes >= charge) { c->in_bytes -= charge; } else { c->in_bytes = 0; }
  }
  closed = c->closed;
  pthread_mutex_unlock(&c->mu);
  avant_task_run_take();
  /* The client is not read after this: a close on another thread may
   * free it from here on (and the allocation below may collect). */
  ws_client_release(c);
  if (!m) {
    set_status(closed ? 1 : 2);
    return avant_str_empty();
  }
  if (m->is_close) {
    free(m->data);
    free(m);
    set_status(1);
    return avant_str_empty();
  }
  g_ws_client_last_is_text = m->is_text;
  out = make_bytes(m->data ? m->data : "", m->len);
  free(m->data);
  free(m);
  return out;
}

avant_int avant_ws_client_send_text(avant_int id, const char *data) {
  WsClient *c = ws_client_acquire(id);
  int ok;
  if (!c) { return 0; }
  ok = ws_client_send_frame(c, 1, data, avant_str_n(data));
  ws_client_release(c);
  return ok;
}

/* A text message held as Bytes (WsConnection.send_message): validated
 * as UTF-8 when it was received. */
avant_int avant_ws_client_send_text_bytes(avant_int id, const char *data) {
  return avant_ws_client_send_text(id, data);
}

avant_int avant_ws_client_send_bytes(avant_int id, const char *data) {
  WsClient *c = ws_client_acquire(id);
  int ok;
  if (!c) { return 0; }
  ok = ws_client_send_frame(c, 2, data, avant_str_n(data));
  ws_client_release(c);
  return ok;
}

/* A fresh Sec-WebSocket-Key: 16 random bytes, base64. */
char *avant_ws_client_key(void) {
  unsigned char raw[16];
  char out[25];
  int o = 0;
  int i;
  ws_client_random(raw, sizeof(raw));
  for (i = 0; i + 3 <= 16; i += 3) {
    uint32_t v = ((uint32_t)raw[i] << 16) | ((uint32_t)raw[i + 1] << 8) |
                 raw[i + 2];
    out[o++] = ws_b64[(v >> 18) & 63];
    out[o++] = ws_b64[(v >> 12) & 63];
    out[o++] = ws_b64[(v >> 6) & 63];
    out[o++] = ws_b64[v & 63];
  }
  {
    uint32_t v = (uint32_t)raw[15] << 16;
    out[o++] = ws_b64[(v >> 18) & 63];
    out[o++] = ws_b64[(v >> 12) & 63];
    out[o++] = '=';
    out[o++] = '=';
  }
  out[o] = 0;
  return make_string(out, (size_t)o);
}

avant_int avant_ws_client_close(avant_int id) {
  WsClient *c = ws_client_unregister(id);
  unsigned char payload[2] = {0x03, 0xe8};
  int send;
  if (!c) { return 0; }
  pthread_mutex_lock(&c->mu);
  send = !c->close_sent;
  c->close_sent = 1;
  pthread_mutex_unlock(&c->mu);
  if (send) {
    ws_client_send_frame(c, 8, (const char *)payload, 2);
  }
  /* A recv waiting on another thread sees the close and returns. */
  ws_client_stop(c);
  avant_task_run_give();
  avant_gc_native_begin();
  pthread_join(c->thread, NULL);
  /* Operations that found the client before it left the registry
   * finish first; none can start now. */
  pthread_mutex_lock(&g_ws_client_mu);
  while (c->users > 0) {
    pthread_cond_wait(&g_ws_client_idle, &g_ws_client_mu);
  }
  pthread_mutex_unlock(&g_ws_client_mu);
  avant_gc_native_end();
  avant_task_run_take();
  ws_client_free(c);
  return 1;
}

