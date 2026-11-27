/* The parser's tests' view of runtime/avant_http.c: the file itself is
 * included, so the wrappers below call the very functions the server and
 * the clients read their bytes with (http_head_parse, ws_frame_next,
 * ws_close_payload, ws_client_take, fetch_complete,
 * resp_body_frame). Linked with the runtime's other objects in place of
 * avant_http.o (tools/http-seam.sh). */
#include "../../../runtime/avant_http.c"

#include "seam.h"

_Static_assert(SEAM_FETCH_UNTIL_CLOSE == FETCH_UNTIL_CLOSE && SEAM_FETCH_LENGTH == FETCH_LENGTH &&
                   SEAM_FETCH_CHUNKED == FETCH_CHUNKED && SEAM_FETCH_NO_BODY == FETCH_NO_BODY,
               "the seam's framings are the client's");
_Static_assert(SEAM_PARTIAL_HEAD == HTTP_HEAD_PARTIAL, "a partial head reads the same");

int seam_request(const char *buf, size_t len, long max_body, SeamRequest *o) {
  AvantHttpReq req;
  HttpHead head;
  int st;
  memset(o, 0, sizeof(*o));
  st = http_head_parse(buf, len, &req, &head);
  if (st == HTTP_HEAD_PARTIAL) {
    o->verdict = SEAM_PARTIAL_HEAD;
    return o->verdict;
  }
  if (st != 0) {
    o->verdict = st;
    return o->verdict;
  }
  o->head_len = (size_t)head.pret;
  o->minor_version = head.minor_version;
  o->has_cl = head.has_cl;
  o->num_headers = req.num_headers;
  /* The server's order (conn_process_requests): the memory ceiling (not
   * passed here), the body limit, then the body's bytes. */
  if (head.has_cl && head.content_length > max_body) {
    o->verdict = 413;
    return o->verdict;
  }
  o->body_len = (size_t)(head.has_cl ? head.content_length : 0);
  o->total = o->head_len + o->body_len;
  if (len < o->total) {
    o->verdict = SEAM_PARTIAL_BODY;
    return o->verdict;
  }
  o->keep_alive = http_head_keep_alive(&req, &head);
  st = http_head_upgrade(&req, &head);
  if (st < 0) {
    o->verdict = 400;
    return o->verdict;
  }
  o->upgrade = st;
  o->verdict = SEAM_OK;
  return o->verdict;
}

size_t seam_stream(const char *buf, size_t len, long max_body, size_t *end,
                   int *last) {
  size_t off = 0;
  size_t n = 0;
  SeamRequest r;
  for (;;) {
    if (off == len) {
      *last = SEAM_PARTIAL_HEAD;
      break;
    }
    seam_request(buf + off, len - off, max_body, &r);
    *last = r.verdict;
    if (r.verdict != SEAM_OK) {
      break;
    }
    n++;
    if (r.upgrade) {
      /* The rest is the WebSocket's: the handshake's head is taken. */
      off += r.head_len;
      break;
    }
    off += r.total;
    if (!r.keep_alive) {
      break;
    }
  }
  *end = off;
  return n;
}

int seam_ws_server(unsigned char *buf, size_t len, size_t max_message,
                   SeamWsEvent on_event, void *ctx, size_t *used) {
  /* ws_process's loop, its connection replaced by these locals: the
   * fragmented message in progress, and the bytes taken. */
  int frag_opcode = -1;
  unsigned char *frag = NULL;
  size_t frag_len = 0;
  size_t frag_cap = 0;
  size_t off = 0;
  int result = 0;
  for (;;) {
    WsFrame f;
    size_t i, frame_len;
    unsigned char *payload;
    const unsigned char *mask;
    int st = ws_frame_next(buf + off, len - off, frag_opcode, frag_len,
                           max_message, 1, &f);
    if (st != WS_FRAME_WHOLE) {
      result = st == WS_FRAME_PARTIAL ? 0 : st;
      break;
    }
    frame_len = f.header_len + f.payload_len;
    mask = buf + off + f.header_len - 4;
    payload = buf + off + f.header_len;
    for (i = 0; i < f.payload_len; i++) {
      payload[i] = (unsigned char)(payload[i] ^ mask[i & 3]);
    }
    if (f.opcode == 9) {
      on_event(ctx, 3, 0, payload, f.payload_len, 0);
    } else if (f.opcode == 10) {
      on_event(ctx, 4, 0, payload, f.payload_len, 0);
    } else if (f.opcode == 8) {
      int code;
      const char *reason;
      size_t reason_len;
      st = ws_close_payload(payload, f.payload_len, &code, &reason, &reason_len);
      if (st) {
        result = st;
        break;
      }
      on_event(ctx, 2, 0, (const unsigned char *)reason, reason_len, code);
      off += frame_len;
      result = -1;
      break;
    } else if (f.opcode == 0 || f.fin) {
      const unsigned char *msg = payload;
      size_t msg_len = f.payload_len;
      int msg_opcode = f.opcode;
      if (f.opcode == 0) {
        if (frag_len + f.payload_len > frag_cap) {
          size_t want = frag_cap ? frag_cap * 2 : 1024;
          unsigned char *next;
          while (want < frag_len + f.payload_len) { want *= 2; }
          next = (unsigned char *)realloc(frag, want);
          if (!next) {
            result = 1009;
            break;
          }
          frag = next;
          frag_cap = want;
        }
        if (f.payload_len > 0) {
          memcpy(frag + frag_len, payload, f.payload_len);
        }
        frag_len += f.payload_len;
        msg = frag;
        msg_len = frag_len;
        msg_opcode = frag_opcode;
      }
      if (!f.fin) {
        /* A continuation that is not the last: nothing to dispatch. */
      } else if (msg_opcode == 1 && !ws_utf8_valid(msg, msg_len)) {
        result = 1007;
        break;
      } else {
        on_event(ctx, 1, msg_opcode == 1, msg, msg_len, 0);
      }
      if (f.opcode == 0 && f.fin) {
        free(frag);
        frag = NULL;
        frag_len = 0;
        frag_cap = 0;
        frag_opcode = -1;
      }
    } else {
      /* The first fragment of a fragmented message. */
      if (f.payload_len > 0) {
        if (f.payload_len > frag_cap) {
          unsigned char *next = (unsigned char *)malloc(f.payload_len);
          if (!next) {
            result = 1009;
            break;
          }
          free(frag);
          frag = next;
          frag_cap = f.payload_len;
        }
        memcpy(frag, payload, f.payload_len);
      }
      frag_len = f.payload_len;
      frag_opcode = f.opcode;
    }
    off += frame_len;
  }
  free(frag);
  *used = off;
  return result;
}

void seam_ws_client(const unsigned char *buf, size_t len, size_t split,
                    int with_handshake, size_t max_message,
                    SeamWsEvent on_event, void *ctx, SeamWsClient *o) {
  WsClient *c = (WsClient *)calloc(1, sizeof(WsClient));
  WsClientMsg *m;
  WsOut *w;
  memset(o, 0, sizeof(*o));
  if (!c) {
    return;
  }
  if (split > len) {
    split = len;
  }
  /* What avant_ws_client_connect sets before the loop runs; no loop, no
   * socket: a frame the client sends is queued and read back below. */
  c->frag_opcode = -1;
  c->max_message = max_message;
  c->close_code = 1006;
  pthread_mutex_init(&c->mu, NULL);
  pthread_cond_init(&c->cond, NULL);
  ws_accept_key(SEAM_WS_KEY, strlen(SEAM_WS_KEY), c->expected_accept);
  c->handshake_done = !with_handshake;
  c->handshake_ok = !with_handshake;
  ws_client_take(c, (const char *)buf, split);
  if (len > split) {
    ws_client_take(c, (const char *)buf + split, len - split);
  }
  o->handshake = !c->handshake_done ? 0 : c->handshake_ok ? 1 : -1;
  o->closed = c->close_clean;
  o->close_code = c->close_code;
  o->left = c->len;
  for (m = c->in_head; m; m = m->next) {
    if (m->is_close) {
      if (c->close_clean) {
        on_event(ctx, 2, 0, (const unsigned char *)c->close_reason,
                 c->close_reason_len, c->close_code);
      }
    } else {
      on_event(ctx, 1, m->is_text, (const unsigned char *)m->data, m->len, 0);
    }
  }
  /* The client's own frames, masked: a pong counted, a close read for the
   * code it failed with (a close that answers the server's carries the
   * server's code). */
  for (w = c->out_head; w; w = w->next) {
    const unsigned char *d = (const unsigned char *)w->data;
    size_t n = d[1] & 0x7f, h = 2;
    if (n == 126) {
      n = ((size_t)d[2] << 8) | d[3];
      h = 4;
    } else if (n == 127) {
      int j;
      n = 0;
      for (j = 0; j < 8; j++) { n = (n << 8) | d[2 + j]; }
      h = 10;
    }
    if ((d[0] & 0x0f) == 10) {
      o->pongs++;
    } else if ((d[0] & 0x0f) == 8 && c->close_clean) {
      o->close_answered = 1;
    } else if ((d[0] & 0x0f) == 8 && n >= 2) {
      const unsigned char *mask = d + h;
      o->fail_code = ((d[h + 4] ^ mask[0]) << 8) | (d[h + 5] ^ mask[1]);
    }
  }
  if (c->failed && c->handshake_ok && !o->fail_code) {
    /* A failure sends its close frame unless one went out before. */
    o->fail_code = -1;
  }
  c->ctx = NULL;
  c->loop = NULL;
  ws_client_free(c);
}

/* fetch_complete on a FetchState that holds bytes the way fetch_on_data
 * leaves them: the first `first` bytes, then the rest when it asks for
 * more (rest 0: the bytes arrive whole). */
static int seam_fetch(const char *buf, size_t len, size_t first, int is_head,
                      size_t *at, int *framing, size_t *start, size_t *want,
                      size_t *head_end) {
  FetchState st;
  int done;
  memset(&st, 0, sizeof(st));
  st.request = is_head ? "HEAD / HTTP/1.1\r\n\r\n" : "GET / HTTP/1.1\r\n\r\n";
  st.request_len = strlen(st.request);
  st.buf = (char *)malloc(len ? len : 1);
  if (!st.buf) {
    return -1;
  }
  memcpy(st.buf, buf, len);
  st.len = first;
  done = fetch_complete(&st);
  if (!done && first < len) {
    st.len = len;
    done = fetch_complete(&st);
  }
  *at = st.len;
  *framing = st.framing;
  *start = st.start;
  *want = st.body_want;
  *head_end = st.head_len;
  free(st.buf);
  return done;
}

void seam_response(const char *buf, size_t len, int is_head, size_t split,
                   SeamResponse *o) {
  size_t at = 0;
  size_t start = 0;
  int framing = 0;
  const char *body;
  char *work;
  int status = 0;
  struct phr_header headers[HTTP_MAX_HEADERS];
  size_t num_headers = 0;
  int pret = 0;
  memset(o, 0, sizeof(*o));
  if (split > len) {
    split = len;
  }
  o->complete = seam_fetch(buf, len, len, is_head, &at, &framing, &start,
                           &o->want, &o->head_end);
  o->framing = framing;
  {
    size_t start_split = 0, want_split = 0, head_split = 0;
    int framing_split = 0;
    o->complete_split = seam_fetch(buf, len, split, is_head, &o->complete_at,
                                   &framing_split, &start_split, &want_split,
                                   &head_split);
  }
  /* What the client returns: the bytes read from the final answer on
   * (interim answers skipped), as avant_http_fetch does. */
  if (parse_response_head(buf + start, len - start, &status, headers,
                          &num_headers, &pret)) {
    size_t i, before = num_headers;
    o->status = status;
    /* The program's view of the head (avant_http_resp_headers): every
     * folded line joined to a named field. */
    o->folded = headers_unfold(headers, &num_headers);
    o->unfold_ok = num_headers <= before;
    for (i = 0; i < num_headers; i++) {
      if (!headers[i].name || headers[i].name_len == 0 ||
          headers[i].value + headers[i].value_len > buf + len) {
        o->unfold_ok = 0;
      }
    }
  }
  o->body_status = resp_body_frame(buf + start, len - start, &body,
                                   &o->body_len, &work);
  free(work);
}
