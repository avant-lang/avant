/* ---- client fetch primitive ---- */
#include <sys/un.h>

/* request is the whole request (the head and the body), pinned for the
 * loop; sent is how much of it the socket has taken. sock is the
 * socket until it is closed (fetch_on_close clears it), which is how
 * the deadline's timer knows whether there is still something to end. */
typedef struct FetchState {
  char *buf;
  size_t len;
  size_t cap;
  int failed;
  const char *request;
  size_t request_len;
  size_t sent;
  size_t write_chunk; /* the most one write hands the socket */
  struct us_socket_t *sock;
  /* Where the response ends (fetch_complete): 0 while its head has not
   * all arrived; then one of the FETCH_* framings, the head's length,
   * the body's length (FETCH_LENGTH), and for a chunked body the decoder
   * and how far it has read. */
  int framing;
  size_t start;
  size_t head_len;
  size_t body_want;
  size_t scanned;
  struct phr_chunked_decoder chunks;
  /* The idle limit (http.request's idle_ms, 0: none) and the last time
   * a byte arrived or left (http_now_ms), read by fetch_on_idle. */
  uint32_t idle_ms;
  int64_t progress_at;
} FetchState;

enum {
  FETCH_HEAD_PENDING = 0,
  FETCH_UNTIL_CLOSE,
  FETCH_LENGTH,
  FETCH_CHUNKED,
  FETCH_NO_BODY
};

static FetchState *fetch_of_socket(struct us_socket_t *s) {
  struct us_loop_t *loop = us_socket_context_loop(0, us_socket_context(0, s));
  return *(FetchState **)us_loop_ext(loop);
}

/* Sends what is left of the request (before this, the one
 * write of fetch_on_open ignored its count and fetch_on_writable was
 * empty, so a request the socket took only in part was cut there and
 * the server waited for the rest). Nothing is copied: the request stays
 * pinned until the loop ends, so the rest is sent from it, in order,
 * each time the socket is writable again. */
static void fetch_send(FetchState *st, struct us_socket_t *s) {
  size_t before = st->sent;
  (void)sock_write_rest(s, st->request, st->request_len, &st->sent,
                        st->write_chunk);
  if (st->idle_ms && st->sent > before) {
    st->progress_at = http_now_ms();
  }
}

static struct us_socket_t *fetch_on_open(struct us_socket_t *s, int is_client,
                                         char *ip, int ip_length) {
  FetchState *st = fetch_of_socket(s);
  (void)is_client;
  (void)ip;
  (void)ip_length;
  /* The request goes out only now: writing on a still-connecting
   * socket corrupts the semi-socket state machine. */
  fetch_send(st, s);
  return s;
}

static int parse_response_head(const char *raw, size_t n, int *status,
                               struct phr_header *headers,
                               size_t *num_headers, int *pret);

/* Whether the response in st->buf is complete by its own framing. The exchange
 * used to end only when the
 * server closed the socket, and the length was looked at afterwards
 * (avant_http_resp_body): a server that keeps the connection open after
 * a complete answer (it ignores Connection: close, or a proxy keeps the
 * connection) held the call until its deadline, which then failed it
 * as a timeout. RFC 9112 6.3, in its order: interim 1xx answers are
 * skipped and a 101 ends at the close; a response to HEAD, a 204
 * or a 304 ends with its head; a chunked body ends
 * after its last chunk and the trailer section; a Content-Length body
 * after that many bytes, and one with an invalid length (repeated, or
 * not a number) at once, to be refused; a body with neither (or
 * another Transfer-Encoding) when the server closes, as before. The
 * head is parsed again as bytes arrive until it
 * is whole, then never again; a chunked body is followed by the same
 * decoder avant_http_resp_body uses, on a copy, a piece at a time. */
static int fetch_complete(FetchState *st) {
  if (st->framing == FETCH_HEAD_PENDING) {
    int status = 0;
    struct phr_header headers[HTTP_MAX_HEADERS];
    size_t num_headers = 0;
    int pret = 0;
    int te;
    long want = 0;
    for (;;) {
      if (!parse_response_head(st->buf + st->start, st->len - st->start,
                               &status, headers, &num_headers, &pret)) {
        if (pret == -2) {
          if (st->len > HTTP_MAX_HEADER_BLOCK) {
            /* The head, interim answers included, must end within the
             * bound the server keeps for a request's head and the
             * WebSocket client for its handshake's answer. With none, a
             * head that never ended was kept whole and parsed again from
             * its start at every read: the CPU grew with the square of
             * what the server sent, and the call outlived its deadline,
             * whose timer cannot fire while the loop parses. */
            st->failed = 7;
            return 1;
          }
          return 0;
        }
        st->framing = FETCH_UNTIL_CLOSE;
        return 0;
      }
      if (st->start + (size_t)pret > HTTP_MAX_HEADER_BLOCK) {
        st->failed = 7;
        return 1;
      }
      /* An interim answer (100 Continue, 102, 103 Early Hints) is a head
       * with no body before the final answer (RFC 9110 15.2): the client
       * once returned it as the response, the final
       * answer's bytes as its body. It is skipped, and the response is
       * the answer after it (avant_http_fetch returns the bytes from
       * st->start). A 101 ends the exchange's HTTP: it stays the answer,
       * read until the close as before. */
      if (status >= 100 && status < 200 && status != 101) {
        st->start += (size_t)pret;
        continue;
      }
      break;
    }
    st->head_len = st->start + (size_t)pret;
    st->scanned = st->head_len;
    if (status == 101) {
      st->framing = FETCH_UNTIL_CLOSE;
    } else if ((st->request_len >= 5 && memcmp(st->request, "HEAD ", 5) == 0) ||
               status == 204 || status == 304) {
      st->framing = FETCH_NO_BODY;
    } else if ((te = resp_te_chunked(headers, num_headers)) >= 0) {
      st->framing = te ? FETCH_CHUNKED : FETCH_UNTIL_CLOSE;
      memset(&st->chunks, 0, sizeof(st->chunks));
      st->chunks.consume_trailer = 1;
    } else {
      int cl = resp_content_length(headers, num_headers, &want);
      if (cl < 0) {
        /* An invalid length: the exchange ends now and
         * avant_http_resp_body refuses the response. */
        st->framing = FETCH_NO_BODY;
      } else if (cl > 0) {
        st->framing = FETCH_LENGTH;
        st->body_want = (size_t)want;
      } else {
        st->framing = FETCH_UNTIL_CLOSE;
      }
    }
  }
  switch (st->framing) {
    case FETCH_NO_BODY:
      return 1;
    case FETCH_LENGTH:
      return st->len - st->head_len >= st->body_want;
    case FETCH_CHUNKED:
      while (st->scanned < st->len) {
        char piece[16384];
        size_t n = st->len - st->scanned;
        ssize_t done;
        if (n > sizeof(piece)) {
          n = sizeof(piece);
        }
        memcpy(piece, st->buf + st->scanned, n);
        st->scanned += n;
        done = phr_decode_chunked(&st->chunks, piece, &n);
        if (done != -2) {
          /* The last chunk and the trailers are here (done >= 0), or the
           * body is not valid chunked encoding (-1): nothing that
           * arrives later changes how avant_http_resp_body reads it. */
          return 1;
        }
      }
      return 0;
    default:
      return 0;
  }
}

static struct us_socket_t *fetch_on_data(struct us_socket_t *s, char *data,
                                         int length) {
  FetchState *st = fetch_of_socket(s);
  /* Cap single buffered HTTP client response at 64 MiB to prevent remote OOM DoS. */
  if (length < 0 || st->len + (size_t)length > 64u * 1024u * 1024u) {
    st->failed = 1;
    return us_socket_close(0, s, 0, NULL);
  }
  if (st->len + (size_t)length > st->cap) {
    size_t want = st->cap ? st->cap : 8192;
    char *next;
    while (want < st->len + (size_t)length) {
      want *= 2;
    }
    next = (char *)realloc(st->buf, want);
    if (!next) {
      st->failed = 1;
      return us_socket_close(0, s, 0, NULL);
    }
    st->buf = next;
    st->cap = want;
  }
  memcpy(st->buf + st->len, data, (size_t)length);
  st->len += (size_t)length;
  if (st->idle_ms) {
    st->progress_at = http_now_ms();
  }
  if (fetch_complete(st)) {
    /* The whole response is here: the exchange ends now, whether or not
     * the server closes. */
    return us_socket_close(0, s, 0, NULL);
  }
  return s;
}

/* code is the socket's error when the connection failed (a reset, a
 * receive error), 0 when this side or the peer closed it cleanly. The
 * exchange closes the socket itself with 0 once the response is whole,
 * so an error here came before it was: a reset (5) or another failure
 * of the connection (4), where the partial response was read as an
 * invalid one. */
static struct us_socket_t *fetch_on_close(struct us_socket_t *s, int code,
                                          void *reason) {
  FetchState *st = fetch_of_socket(s);
  (void)reason;
  if (code != 0 && !st->failed) {
    st->failed = code == ECONNRESET || code == EPIPE ? 5 : 4;
  }
  st->sock = NULL;
  return s;
}

static struct us_socket_t *fetch_on_end(struct us_socket_t *s) {
  us_socket_shutdown(0, s);
  return us_socket_close(0, s, 0, NULL);
}

/* The socket's own timeout is not armed (see fetch_on_deadline); the
 * handler stays so that one armed by a later change still ends the
 * exchange as a timeout. */
static struct us_socket_t *fetch_on_timeout(struct us_socket_t *s) {
  FetchState *st = fetch_of_socket(s);
  st->failed = 2;
  return us_socket_close(0, s, 0, NULL);
}

/* timeout_ms is a deadline for the whole exchange: the connect, the
 * request and the complete response. It was
 * armed as the socket's timeout before the connect and uSockets clears
 * a socket's timeout when the connection is established, so it covered
 * the connect only: a server that accepted and never answered held the
 * call until that server closed. It is now a timer of the fetch's own
 * loop, set once and never re-armed, so data that keeps arriving does
 * not extend it. When it fires with the socket still open the exchange
 * failed as a timeout, whatever has arrived: a response that is not
 * complete is not a response. Its precision is the timer's (timerfd,
 * milliseconds), not the 4-second sweep uSockets counts socket
 * timeouts in, which made a 10 s connect timeout 12 s and a 1 s one
 * 4 s. */
static void fetch_on_deadline(struct us_internal_callback_t *cb) {
  struct us_timer_t *t = (struct us_timer_t *)cb;
  FetchState *st = *(FetchState **)us_timer_ext(t);
  if (st->sock) {
    st->failed = 2;
    us_socket_close(0, st->sock, 0, NULL);
  }
}

/* The idle limit: a repeating timer of a quarter of it (at least
 * 10 ms) that ends the exchange as stalled when nothing has arrived or
 * left for idle_ms, the connect included. The deadline above bounds the
 * whole call; this one cuts a transfer that stopped, however long the
 * deadline, and lets a slow one that moves go on. */
static void fetch_on_idle(struct us_internal_callback_t *cb) {
  struct us_timer_t *t = (struct us_timer_t *)cb;
  FetchState *st = *(FetchState **)us_timer_ext(t);
  if (st->sock && http_now_ms() - st->progress_at >= (int64_t)st->idle_ms) {
    st->failed = 3;
    us_socket_close(0, st->sock, 0, NULL);
  }
}

static struct us_socket_t *fetch_on_connect_error(struct us_socket_t *s,
                                                  int code) {
  FetchState *st = fetch_of_socket(s);
  (void)code;
  st->failed = 1;
  return us_socket_close(0, s, 0, NULL);
}

static struct us_socket_t *fetch_on_writable(struct us_socket_t *s) {
  fetch_send(fetch_of_socket(s), s);
  return s;
}

static void fetch_wakeup(struct us_internal_callback_t *cb) {
  struct us_loop_t *loop = (struct us_loop_t *)cb;
  (void)loop;
}

/* gc-lint: holds nothing (the request is pinned before the connect's native window, whose end may collect; the fetched body is C memory; nothing heap is read after make_bytes). */
char *avant_http_fetch(const char *host, avant_int port, const char *request,
                       avant_int timeout_ms, avant_int idle_ms) {
  struct us_loop_t *loop;
  struct us_socket_context_t *ctx;
  struct us_socket_context_options_t options;
  struct us_socket_t *sock;
  struct us_timer_t *deadline;
  struct us_timer_t *idle = NULL;
  FetchState *st;
  char *out;
  int deadline_ms;
  set_status(0);
  if (port < -1 || port > 65535) {
    set_status(1);
    return avant_str_empty();
  }
  st = (FetchState *)calloc(1, sizeof(FetchState));
  if (!st) {
    set_status(4);
    return avant_str_empty();
  }
  st->write_chunk = http_ws_write_chunk();
  st->idle_ms = idle_ms <= 0 ? 0 : idle_ms > INT32_MAX ? INT32_MAX : (uint32_t)idle_ms;
  /* A loop, a context or a timer that cannot be made (the process is out
   * of descriptors or memory) fails the request (4), never the connect. */
  loop = us_create_loop(0, US_LOOP_CB(fetch_wakeup), srv_pre, srv_post,
                        (unsigned int)sizeof(FetchState *));
  if (!loop) {
    free(st);
    set_status(4);
    return avant_str_empty();
  }
  *(FetchState **)us_loop_ext(loop) = st;
  memset(&options, 0, sizeof(options));
  ctx = us_create_socket_context(0, loop, 0, options);
  if (!ctx) {
    us_loop_free(loop);
    free(st);
    set_status(4);
    return avant_str_empty();
  }
  us_socket_context_on_open(0, ctx, fetch_on_open);
  us_socket_context_on_data(0, ctx, fetch_on_data);
  us_socket_context_on_writable(0, ctx, fetch_on_writable);
  us_socket_context_on_close(0, ctx, fetch_on_close);
  us_socket_context_on_timeout(0, ctx, fetch_on_timeout);
  us_socket_context_on_end(0, ctx, fetch_on_end);
  us_socket_context_on_connect_error(0, ctx, fetch_on_connect_error);
  /* The timer does not keep the loop running (fallthrough): the loop
   * ends when the socket is closed, and the timer is closed after it. */
  deadline = us_create_timer(loop, 1, (unsigned int)sizeof(FetchState *));
  if (!deadline) {
    us_socket_context_free(0, ctx);
    us_loop_free(loop);
    free(st);
    set_status(4);
    return avant_str_empty();
  }
  *(FetchState **)us_timer_ext(deadline) = st;
  /* The request is pinned from here: the connect's native window ends at
   * a safepoint, where another thread's collection may move a young
   * object (the request was read through a stale address after it, and
   * the server answered 400 to the bytes found there). */
  avant_pin((void *)request);
  if (port == -1) {
    /* Copy the GC-managed Unix socket path into C memory before entering
     * the native window so a concurrent moving GC cannot relocate `host`. */
    size_t hlen = avant_str_n(host);
    if (hlen == 0 || hlen >= sizeof(((struct sockaddr_un *)0)->sun_path) ||
        memchr(host, 0, hlen) != NULL) {
      avant_unpin((void *)request);
      us_timer_close(deadline);
      us_socket_context_free(0, ctx);
      us_loop_free(loop);
      free(st->buf);
      free(st);
      set_status(1);
      return avant_str_empty();
    }
    char *hcopy = (char *)malloc(hlen + 1);
    if (!hcopy) {
      avant_unpin((void *)request);
      us_timer_close(deadline);
      us_socket_context_free(0, ctx);
      us_loop_free(loop);
      free(st->buf);
      free(st);
      set_status(4);
      return avant_str_empty();
    }
    memcpy(hcopy, host, hlen);
    hcopy[hlen] = '\0';
    avant_task_run_give();
    avant_gc_native_begin();
    sock = us_socket_context_connect_unix(0, ctx, hcopy, 0, 0);
    avant_gc_native_end();
    avant_task_run_take();
    free(hcopy);
  } else {
    sock = http_connect_native(ctx, host, port);
  }
  if (!sock) {
    avant_unpin((void *)request);
    us_timer_close(deadline);
    us_socket_context_free(0, ctx);
    us_loop_free(loop);
    free(st->buf);
    free(st);
    set_status(1);
    return avant_str_empty();
  }
  st->sock = sock;
  deadline_ms = timeout_ms <= 0 ? 10000 : (timeout_ms > INT32_MAX ? INT32_MAX : (int)timeout_ms);
  us_timer_set(deadline, US_TIMER_CB(fetch_on_deadline), deadline_ms, 0);
  if (st->idle_ms) {
    idle = us_create_timer(loop, 1, (unsigned int)sizeof(FetchState *));
    if (idle) {
      int period = (int)(st->idle_ms / 4 < 10 ? 10 : st->idle_ms / 4);
      *(FetchState **)us_timer_ext(idle) = st;
      st->progress_at = http_now_ms();
      us_timer_set(idle, US_TIMER_CB(fetch_on_idle), period, period);
    }
  }
  st->request = request;
  st->request_len = avant_str_n(request);
  /* The loop runs native (rule 3); its callbacks read the request, which
   * is pinned for the loop (a collection on another thread may run
   * meanwhile and must not move or free it). */
  avant_task_run_give();
  avant_gc_native_begin();
  us_loop_run(loop);
  avant_gc_native_end();
  avant_task_run_take();
  avant_unpin((void *)request);
  us_timer_close(deadline);
  if (idle) {
    us_timer_close(idle);
  }
  us_socket_context_free(0, ctx);
  us_loop_free(loop);
  if (st->failed == 3) {
    set_status(3);
    free(st->buf);
    free(st);
    return avant_str_empty();
  }
  if (st->failed == 1) {
    set_status(1);
    free(st->buf);
    free(st);
    return avant_str_empty();
  }
  if (st->failed == 2 || st->failed == 4 || st->failed == 5 || st->failed == 7) {
    set_status(st->failed);
    free(st->buf);
    free(st);
    return avant_str_empty();
  }
  if (st->len == 0) {
    /* The server closed the connection before a byte of its answer (an
     * interim answer alone is an invalid response, as before). */
    set_status(6);
    free(st->buf);
    free(st);
    return avant_str_empty();
  }
  out = make_bytes(st->buf ? st->buf + st->start : "", st->len - st->start);
  free(st->buf);
  free(st);
  return out;
}

/* ---- response parsing for the Avant client ---- */

static int parse_response_head(const char *raw, size_t n, int *status,
                               struct phr_header *headers,
                               size_t *num_headers, int *pret) {
  int minor_version = 0;
  const char *msg = NULL;
  size_t msg_len = 0;
  *num_headers = HTTP_MAX_HEADERS;
  *pret = phr_parse_response(raw, n, &minor_version, status, &msg, &msg_len,
                             headers, num_headers, 0);
  return *pret >= 0;
}

avant_int avant_http_resp_status(const char *raw) {
  int status = 0;
  struct phr_header headers[HTTP_MAX_HEADERS];
  size_t num_headers = 0;
  int pret = 0;
  set_status(0);
  if (!parse_response_head(raw, avant_str_n(raw), &status, headers,
                           &num_headers, &pret)) {
    set_status(3);
    return 0;
  }
  return status;
}

/* Each fold inside a packed header set's values made spaces (RFC 9112
 * 5.2: obs-fold, the whitespace around a line end, replaced by SP): the
 * folds headers_unfold joined into the value they continue, the only
 * line ends that lie inside a value. */
static void packed_fold_spaces(char *out) {
  uint32_t *words = (uint32_t *)(void *)out;
  uint32_t count = words[0] & ~PACKED_PEER;
  char *raw = out + 4 + (size_t)count * 16;
  uint32_t i, k, j;
  for (i = 0; i < count; i++) {
    char *v = raw + words[1 + i * 4 + 2];
    uint32_t vl = words[1 + i * 4 + 3];
    for (k = 0; k < vl; k++) {
      if (v[k] != '\r' && v[k] != '\n') {
        continue;
      }
      for (j = k; j > 0 && v[j - 1] == '\t'; j--) {
        v[j - 1] = ' ';
      }
      while (k < vl && resp_ows(v[k])) {
        v[k++] = ' ';
      }
    }
  }
}

/* gc-lint: holds nothing (build_packed_headers roots the response and
 * takes the offsets before it allocates; packed_fold_spaces writes the
 * new block only, with no allocation after it). */
char *avant_http_resp_headers(const char *raw) {
  int status = 0;
  struct phr_header headers[HTTP_MAX_HEADERS];
  size_t num_headers = 0;
  int pret = 0;
  int folded;
  char *out;
  set_status(0);
  if (!parse_response_head(raw, avant_str_n(raw), &status, headers,
                           &num_headers, &pret)) {
    set_status(3);
    return make_bytes("", 0);
  }
  folded = headers_unfold(headers, &num_headers);
  out = build_packed_headers(headers, num_headers, raw, (size_t)pret, NULL);
  if (folded) {
    packed_fold_spaces(out);
  }
  return out;
}

/* The body of a whole response, raw[0..n) (the seam the response's
 * tests and fuzzers call): 0 with the body in *body (*body_len bytes):
 * inside raw, or in *work, a malloc'd copy the caller frees, when it was
 * chunked (*work is NULL otherwise); 3 when the response is invalid (its
 * head, its chunks, or a Content-Length that is repeated, not a number
 * or longer than what is there); 4 when memory ran out. */
static int resp_body_frame(const char *raw, size_t n, const char **body,
                           size_t *body_len, char **work) {
  int status = 0;
  struct phr_header headers[HTTP_MAX_HEADERS];
  size_t num_headers = 0;
  int pret = 0;
  *work = NULL;
  *body = "";
  *body_len = 0;
  if (!parse_response_head(raw, n, &status, headers, &num_headers, &pret)) {
    return 3;
  }
  /* A 204 or a 304 has no body whatever its head says (RFC 9112 6.3):
   * a 304's Content-Length is the length the full answer would have, so
   * reading it as this body's length made the response invalid. A HEAD's
   * answer is the caller's to know (http_fetch_once). */
  if (status == 204 || status == 304) {
    return 0;
  }
  *body = raw + pret;
  *body_len = n - (size_t)pret;
  {
    int te = resp_te_chunked(headers, num_headers);
    if (te == 1) {
      /* phr_decode_chunked rewrites the buffer in place; work on a copy. */
      size_t src_len = *body_len;
      struct phr_chunked_decoder decoder;
      ssize_t done;
      char *copy = (char *)malloc(src_len ? src_len : 1);
      *body = "";
      *body_len = 0;
      if (!copy) {
        return 4;
      }
      memcpy(copy, raw + pret, src_len);
      memset(&decoder, 0, sizeof(decoder));
      decoder.consume_trailer = 1;
      done = phr_decode_chunked(&decoder, copy, &src_len);
      if (done < 0) {
        free(copy);
        return 3;
      }
      *work = copy;
      *body = copy;
      *body_len = src_len;
      return 0;
    }
    if (te == 0) {
      /* Non-chunked Transfer-Encoding: framed until close per RFC 9112 §6.3, ignoring Content-Length. */
      return 0;
    }
  }
  {
    long want = 0;
    int cl = resp_content_length(headers, num_headers, &want);
    if (cl < 0 || (cl > 0 && (size_t)want > *body_len)) {
      *body = "";
      *body_len = 0;
      return 3;
    }
    if (cl > 0) {
      *body_len = (size_t)want;
    }
  }
  return 0;
}

/* gc-lint: holds nothing (make_bytes roots its source (an interior address of the response or a malloc copy); nothing heap is read after it). */
char *avant_http_resp_body(const char *raw) {
  const char *body;
  size_t body_len;
  char *work;
  char *out;
  int st;
  set_status(0);
  st = resp_body_frame(raw, avant_str_n(raw), &body, &body_len, &work);
  if (st) {
    set_status(st);
    return make_bytes("", 0);
  }
  out = make_bytes(body, body_len);
  free(work);
  return out;
}
