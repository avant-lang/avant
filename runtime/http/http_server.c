/* RFC 3986's unreserved and sub-delims, the bytes of a reg-name (with
 * pct-encoded triplets) and of an IPv6 or IPvFuture literal's inside
 * (with ':'): one table, so the check is a load per byte. */
static const unsigned char http_host_byte[256] = {
  ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1,
  ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1,
  ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1, ['u'] = 1,
  ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
  ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1,
  ['H'] = 1, ['I'] = 1, ['J'] = 1, ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1,
  ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1, ['U'] = 1,
  ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1,
  ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1,
  ['7'] = 1, ['8'] = 1, ['9'] = 1,
  ['-'] = 1, ['.'] = 1, ['_'] = 1, ['~'] = 1,
  ['!'] = 1, ['$'] = 1, ['&'] = 1, ['\''] = 1, ['('] = 1, [')'] = 1, ['*'] = 1,
  ['+'] = 1, [','] = 1, [';'] = 1, ['='] = 1
};

static int http_hex(unsigned char ch) {
  return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') ||
         (ch >= 'A' && ch <= 'F');
}

/* Whether a Host value is uri-host [ ":" port ] (RFC 9112 3.2, RFC
 * 3986 3.2.2 and 3.2.3): a reg-name (an IPv4
 * address is one) of unreserved, sub-delims and pct-encoded bytes, or
 * an IP literal in brackets, then an optional ':' and digits. Empty is
 * valid (a target without an authority). The server checked only that
 * there was one Host line: a value with a space, an '@', a path or a
 * second ':' was accepted, and a router keyed on Host, or a proxy in
 * front, could read another host in it. */
static int http_host_valid(const char *p, size_t n) {
  size_t i = 0;
  if (n > 0 && p[0] == '[') {
    for (i = 1; i < n && p[i] != ']'; i++) {
      if (!http_host_byte[(unsigned char)p[i]] && p[i] != ':') {
        return 0;
      }
    }
    if (i == n || i == 1) {
      return 0;
    }
    i++;
  } else {
    /* The table first: a name's byte costs one load and one test (on
     * the hello path's Host, "127.0.0.1:18301", about 20 instructions
     * fewer per request than testing ':' and '%' first; the check as a
     * whole is about 120). */
    while (i < n) {
      unsigned char ch = (unsigned char)p[i];
      if (http_host_byte[ch]) {
        i++;
        continue;
      }
      if (ch == ':') {
        break;
      }
      if (ch != '%' || i + 2 >= n || !http_hex((unsigned char)p[i + 1]) ||
          !http_hex((unsigned char)p[i + 2])) {
        return 0;
      }
      i += 3;
    }
  }
  if (i == n) {
    return 1;
  }
  if (p[i] != ':') {
    return 0;
  }
  for (i++; i < n; i++) {
    if (p[i] < '0' || p[i] > '9') {
      return 0;
    }
  }
  return 1;
}

static void conn_process(Conn *conn, struct us_socket_t *s);

/* The headers conn_process_requests looks at, each found in one pass over
 * the parsed lines by its name's length, then a case-insensitive compare
 * (the fastest servers' way: h2o's token table, Valk's and fasthttp's
 * length-first compares); index -1 when absent, the first line of a name
 * otherwise, as the searches it replaced found. */
typedef struct HeadScan {
  int te;
  int expect;
  int connection;
  int upgrade;
  int ws_key;
  int ws_version;
  /* More than one Connection or Upgrade line: the list is read from every one. */
  int connection_more;
  int upgrade_more;
  int ws_key_dup;
  int ws_version_dup;
} HeadScan;

/* The seam between the bytes and the server: a request head, the length
 * of its body and the WebSocket handshake read from the start of a
 * buffer, with no connection, no socket and no heap (the server's loop
 * calls these on its buffer, and the parser's tests and fuzzers on
 * theirs, so both read requests the same way). */
typedef struct HttpHead {
  int pret;          /* the head's length: where the body begins */
  int minor_version; /* HTTP/1.minor_version */
  long content_length;
  int has_cl;        /* a Content-Length line was read */
  HeadScan hs;
} HttpHead;

/* Whether a request target that does not begin with '/' (the origin
 * form) is one its method may have: the asterisk form ("*") for OPTIONS
 * only (RFC 9112 3.2.4; "GET *" was taken and routed), the absolute form
 * (a scheme, then "://"), or for CONNECT any (its authority form, RFC 9112
 * 3.2.3). The authority form was taken as any method's
 * target ("GET h:80", routed and answered 404), where a proxy or a second
 * parser refuses it. */
static __attribute__((noinline, cold)) int
http_target_other_valid(const AvantHttpReq *req) {
  const char *t = req->target;
  size_t n = req->target_len;
  size_t i;
  if (req->method_len == 7 && memcmp(req->method, "CONNECT", 7) == 0) {
    return 1;
  }
  if (n == 1 && t[0] == '*') {
    return req->method_len == 7 && memcmp(req->method, "OPTIONS", 7) == 0;
  }
  if (n == 0 || !((t[0] >= 'a' && t[0] <= 'z') || (t[0] >= 'A' && t[0] <= 'Z'))) {
    return 0;
  }
  for (i = 1; i < n; i++) {
    char c = t[i];
    if (c == ':') {
      return i + 2 < n && t[i + 1] == '/' && t[i + 2] == '/';
    }
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
          c == '+' || c == '-' || c == '.')) {
      return 0;
    }
  }
  return 0;
}

/* The checks only a request with a Content-Length or with a target other
 * than the origin form needs, out of line: the common request (no body,
 * a target that begins with '/') pays one branch for both. A target the
 * method may not have is 400 (http_target_other_valid). A CONNECT request
 * has no content (RFC 9110 9.3.6): a proxy in front reads the bytes after
 * its head as a tunnel's or as the next request, never as a body, while
 * the Content-Length was read here, so the next request began elsewhere
 * for each (request smuggling): 400. (The parser refuses a target of no
 * bytes, so its first byte is always there.) */
static __attribute__((noinline, cold)) int
http_head_rare(const AvantHttpReq *req, const HttpHead *h) {
  if (req->target[0] != '/' && !http_target_other_valid(req)) {
    return 400;
  }
  if (h->has_cl && req->method_len == 7 && memcmp(req->method, "CONNECT", 7) == 0) {
    return 400;
  }
  return 0;
}

/* http_head_parse's answer for a head not whole yet (and not past the
 * head limit): wait for more bytes. */
#define HTTP_HEAD_PARTIAL (-2)

/* The request head at `at` (len bytes): 0 when it is whole and its
 * framing is valid, *h and req's method, target and header lines filled;
 * HTTP_HEAD_PARTIAL when its end has not arrived; otherwise the status
 * that refuses it (400, or 411 for a Transfer-Encoding: request bodies
 * are read by Content-Length only). The caller's limits come after it
 * (the memory ceiling, the body limit's 413). */
static inline __attribute__((always_inline)) int
http_head_parse(const char *at, size_t len, AvantHttpReq *req, HttpHead *h) {
  size_t hi;
  int hosts = 0;
  h->minor_version = 0;
  h->content_length = 0;
  h->has_cl = 0;
  h->hs = (HeadScan){-1, -1, -1, -1, -1, -1, 0, 0, 0, 0};
  req->num_headers = HTTP_MAX_HEADERS;
  h->pret = phr_parse_request(at, len, &req->method, &req->method_len, &req->target,
                              &req->target_len, &h->minor_version, req->headers,
                              &req->num_headers, 0);
  if (h->pret == -2) {
    return len > HTTP_MAX_HEADER_BLOCK ? 400 : HTTP_HEAD_PARTIAL;
  }
  if (h->pret < 0 || h->pret > HTTP_MAX_HEADER_BLOCK) {
    /* A head past the limit is refused whether it arrives in parts (above)
     * or in one read: the loop's receive buffer is 512 KiB, so a whole
     * head of up to that much used to be taken. */
    return 400;
  }
  /* Reject bare LF (without preceding CR) anywhere in the request head to
   * prevent HTTP/1.1 request smuggling across strict-CRLF reverse proxies. */
  for (size_t li = 0; li < (size_t)h->pret; li++) {
    if (at[li] == '\n' && (li == 0 || at[li - 1] != '\r')) {
      return 400;
    }
  }
  /* One pass over the header lines. Every Content-Length line is
   * read, not the first only: lines that disagree, or one continued on
   * a folded line, give two readings of where the body ends, and a
   * proxy in front may take the other one (request smuggling). RFC
   * 9112 6.3: 400 and close. Every repeat is refused too, identical or
   * not (the owner's choice; nginx does the same): two lines "5" and
   * one line "5, 5" are the same list (RFC 9110 5.3), and a list in one
   * line is not a number here, so both spellings are 400. The same
   * pass counts the Host lines: RFC 9112 3.2 has a server answer 400 to
   * an HTTP/1.1 request without one and to any request with two
   * (identical or not), and a Host continued on a folded line is an
   * invalid value, as is one that is not uri-host [ ":" port ]; a
   * request that names two hosts is read one way here and maybe the
   * other way by a proxy or a virtual-host router in front. A line
   * continued on the next (obs-fold, the parser's line without a name) is
   * refused wherever it is: RFC 9112 5.2 has a server reject it with 400
   * or replace it with spaces, and it used to reach the handler as a line
   * without a name, the value cut where a proxy that unfolds reads it
   * whole. */
  for (hi = 0; hi < req->num_headers; hi++) {
    const char *nm = req->headers[hi].name;
    size_t nl = req->headers[hi].name_len;
    if (!nm) {
      return 400;
    }
    switch (nl) {
      case 4:
        if (ascii_ieq(nm, nl, "Host", 4)) {
          if (++hosts > 1 || !http_host_valid(req->headers[hi].value, req->headers[hi].value_len)) {
            return 400;
          }
        }
        break;
      case 6:
        if (h->hs.expect < 0 && ascii_ieq(nm, nl, "Expect", 6)) {
          h->hs.expect = (int)hi;
        }
        break;
      case 7:
        if (ascii_ieq(nm, nl, "Upgrade", 7)) {
          if (h->hs.upgrade < 0) {
            h->hs.upgrade = (int)hi;
          } else {
            h->hs.upgrade_more = 1;
          }
        }
        break;
      case 10:
        if (ascii_ieq(nm, nl, "Connection", 10)) {
          if (h->hs.connection < 0) {
            h->hs.connection = (int)hi;
          } else {
            h->hs.connection_more = 1;
          }
        }
        break;
      case 14:
        if (ascii_ieq(nm, nl, "Content-Length", 14)) {
          long one = 0;
          int got = parse_content_length(req->headers[hi].value, req->headers[hi].value_len, &one);
          if (!got || h->has_cl) {
            return 400;
          }
          /* A length past 2^31-1 is a valid number larger than any body
           * the server takes: 413 (RFC 9110 15.5.14) once the head's other
           * checks have passed; it was refused as invalid (400). */
          h->content_length = got == 1 ? one : LONG_MAX;
          h->has_cl = 1;
        }
        break;
      case 17:
        if (h->hs.te < 0 && ascii_ieq(nm, nl, "Transfer-Encoding", 17)) {
          h->hs.te = (int)hi;
        } else if (ascii_ieq(nm, nl, "Sec-WebSocket-Key", 17)) {
          if (h->hs.ws_key < 0) {
            h->hs.ws_key = (int)hi;
          } else {
            h->hs.ws_key_dup = 1;
          }
        }
        break;
      case 21:
        if (ascii_ieq(nm, nl, "Sec-WebSocket-Version", 21)) {
          if (h->hs.ws_version < 0) {
            h->hs.ws_version = (int)hi;
          } else {
            h->hs.ws_version_dup = 1;
          }
        }
        break;
      default:
        break;
    }
  }
  if (h->hs.te >= 0) {
    return 411;
  }
  if (hosts == 0 && h->minor_version >= 1) {
    return 400;
  }
  if (__builtin_expect(h->has_cl | (req->target[0] != '/'), 0)) {
    return http_head_rare(req, h);
  }
  return 0;
}

/* Whether a Connection value (a comma-separated list, RFC 9110 7.6.1)
 * holds the token tok, compared without case: "closed" is not "close". */
static inline __attribute__((always_inline)) int
token_list_has(const char *v, size_t vl, const char *tok, size_t tl) {
  size_t i = 0;
  while (i < vl) {
    size_t start, end;
    while (i < vl && (v[i] == ' ' || v[i] == '\t' || v[i] == ',')) {
      i++;
    }
    start = i;
    while (i < vl && v[i] != ',') {
      i++;
    }
    end = i;
    while (end > start && (v[end - 1] == ' ' || v[end - 1] == '\t')) {
      end--;
    }
    if (end > start && ascii_ieq(v + start, end - start, tok, tl)) {
      return 1;
    }
  }
  return 0;
}

/* Whether the request's Connection list, from every Connection line,
 * holds tok. */
static int http_head_connection_has(const AvantHttpReq *req, const HttpHead *h,
                                    const char *tok, size_t tl) {
  size_t i;
  if (h->hs.connection < 0) {
    return 0;
  }
  if (token_list_has(req->headers[h->hs.connection].value,
                     req->headers[h->hs.connection].value_len, tok, tl)) {
    return 1;
  }
  if (!h->hs.connection_more) {
    return 0;
  }
  for (i = (size_t)h->hs.connection + 1; i < req->num_headers; i++) {
    if (ascii_ieq(req->headers[i].name, req->headers[i].name_len, "Connection", 10) &&
        token_list_has(req->headers[i].value, req->headers[i].value_len, tok, tl)) {
      return 1;
    }
  }
  return 0;
}

/* Whether the connection stays open after the answer: HTTP/1.1's default
 * or 1.0's, then the Connection list's close or keep-alive (close wins).
 * A later minor version (HTTP/1.2 to 1.9) is read as 1.1, the highest
 * this server knows (RFC 9110 2.5): it was read as 1.0, closed after the
 * answer.
 * The list is read by its tokens, from every Connection line: a value
 * was searched for the words, so "Connection: closed" closed, and a
 * second line was not read, so a close in it was missed. */
static inline __attribute__((always_inline)) int
http_head_keep_alive(const AvantHttpReq *req, const HttpHead *h) {
  int keep_alive = h->minor_version >= 1;
  if (h->hs.connection >= 0) {
    if (http_head_connection_has(req, h, "close", 5)) {
      keep_alive = 0;
    } else if (http_head_connection_has(req, h, "keep-alive", 10)) {
      keep_alive = 1;
    }
  }
  return keep_alive;
}

/* Whether the request's Upgrade list, from every Upgrade line,
 * holds tok. */
static int http_head_upgrade_has(const AvantHttpReq *req, const HttpHead *h,
                                 const char *tok, size_t tl) {
  size_t i;
  if (h->hs.upgrade < 0) {
    return 0;
  }
  if (token_list_has(req->headers[h->hs.upgrade].value,
                     req->headers[h->hs.upgrade].value_len, tok, tl)) {
    return 1;
  }
  if (!h->hs.upgrade_more) {
    return 0;
  }
  for (i = (size_t)h->hs.upgrade + 1; i < req->num_headers; i++) {
    if (ascii_ieq(req->headers[i].name, req->headers[i].name_len, "Upgrade", 7) &&
        token_list_has(req->headers[i].value, req->headers[i].value_len, tok, tl)) {
      return 1;
    }
  }
  return 0;
}

/* WebSocket upgrade: a request whose Upgrade list names websocket must
 * be a well-formed RFC 6455 handshake (GET, HTTP/1.1, upgrade in its
 * Connection list, version 13, a valid key) or it is answered 400.
 * 0: not an upgrade; 1: a well-formed handshake; -1: a malformed one. */
static inline __attribute__((always_inline)) int
http_head_upgrade(const AvantHttpReq *req, const HttpHead *h) {
  const HeadScan *hs = &h->hs;
  int ok = 1;
  if (!http_head_upgrade_has(req, h, "websocket", 9)) {
    return 0;
  }
  if (req->method_len != 3 || memcmp(req->method, "GET", 3) != 0) { ok = 0; }
  if (h->has_cl && h->content_length > 0) { ok = 0; }
  if (h->minor_version < 1) { ok = 0; }
  if (!http_head_connection_has(req, h, "upgrade", 7)) {
    ok = 0;
  }
  if (hs->ws_version < 0 || hs->ws_version_dup ||
      !ascii_ieq(req->headers[hs->ws_version].value, req->headers[hs->ws_version].value_len, "13", 2)) {
    ok = 0;
  }
  if (hs->ws_key < 0 || hs->ws_key_dup ||
      !ws_key_valid(req->headers[hs->ws_key].value, req->headers[hs->ws_key].value_len)) {
    ok = 0;
  }
  return ok ? 1 : -1;
}

/* Appends n bytes to the connection's input buffer (grown from 8 KiB);
 * 0 when memory ran out. */
static int conn_buf_append(Conn *conn, const char *p, size_t n) {
  if (conn->len + n > conn->cap) {
    size_t want = conn->cap ? conn->cap : 8192;
    char *next;
    while (want < conn->len + n) {
      want *= 2;
    }
    next = (char *)realloc(conn->buf, want);
    if (!next) {
      return 0;
    }
    conn->buf = next;
    conn->cap = want;
  }
  memcpy(conn->buf + conn->len, p, n);
  conn->len += n;
  return 1;
}

/* Consumes the first `off` bytes of the connection's buffer: the requests
 * a batch answered, moved out once per batch instead of after each
 * request (that move was quadratic in a pipelined batch). An empty
 * buffer past HTTP_BUF_KEEP is given back. */
static void conn_consume(Conn *conn, size_t off) {
  if (off == 0) {
    return;
  }
  if (off < conn->len) {
    memmove(conn->buf, conn->buf + off, conn->len - off);
  }
  conn->len -= off;
  if (conn->len == 0 && __builtin_expect(conn->cap > HTTP_BUF_KEEP, 0)) {
    free(conn->buf);
    conn->buf = NULL;
    conn->cap = 0;
  }
}

/* What a batch leaves for later: with the bytes in the connection's
 * buffer, the first off of them go (conn_consume); with the bytes parsed
 * where the read put them (ext, the loop's receive buffer, valid only
 * during this callback), what is past off is copied into the
 * connection's buffer, the only copy a read then costs: the tail of an
 * unfinished request, or what waits behind an answer. 0 when that copy
 * found no memory (the connection is then closed). */
static int conn_keep_rest(Conn *conn, struct us_socket_t *s, const char *at, size_t len,
                          size_t off, int ext) {
  if (!ext) {
    conn_consume(conn, off);
    return 1;
  }
  if (off < len && !conn_buf_append(conn, at + off, len - off)) {
    us_socket_close(0, s, 0, NULL);
    return 0;
  }
  return 1;
}

/* The requests in the buffer, parsed in place from a cursor (off): each
 * is parsed where it lies, its record filled field by field (nothing
 * cleared, the parser writing its header lines straight into it), and
 * the buffer is moved once, when the batch ends. The loop thread enters
 * the collector's running state once for the batch, at its first
 * dispatch, and leaves it at the end (enter_avant, leave_avant): between
 * two dispatches this C code holds no heap object. */
static void conn_process_requests(Conn *conn, struct us_socket_t *s, const char *in,
                                  size_t in_len, int ext) {
  AvantHttpServer *srv = conn->srv;
  size_t off = 0;
  int in_avant = 0;
  int first = 1;

  if (conn->answered) {
    return;
  }
  for (;;) {
    /* An answer's tail is still queued, or a request waits for its
     * answer from a task: the next request waits in the buffer until
     * srv_on_writable has sent it, or reply_deliver has written it. */
    if (conn_out_pending(conn) || conn->reply) {
      break;
    }
    const char *at = in + off;
    size_t len = in_len - off;
    int st;
    int keep_alive;
    int trapped;
    size_t total;
    HttpHead head;
    AvantHttpReq req;

    if (len == 0) {
      break;
    }
    if (conn->body_total) {
      if (len < conn->body_total) {
        break;
      }
      conn->body_total = 0;
    }
    st = http_head_parse(at, len, &req, &head);
    if (st != 0) {
      if (st != HTTP_HEAD_PARTIAL) {
        send_error(conn, s, st);
      } else if (!conn->head_at) {
        /* A head in parts: it has the head timeout from now (the
         * idle timeout restarted at every byte, so a client sending a
         * byte now and then held the connection for good). */
        conn->head_at = http_now_ms();
        conn_watch(conn, s);
      }
      break;
    }
    if (__builtin_expect(__atomic_load_n(&srv->over_mem, __ATOMIC_RELAXED), 0)) {
      /* The process is past its memory ceiling: new requests are shed
       * until the sweep reads it under again. */
      send_error(conn, s, 503);
      break;
    }
    if (head.has_cl && head.content_length > srv->max_body) {
      send_error(conn, s, 413);
      break;
    }
    total = (size_t)head.pret + (size_t)(head.has_cl ? head.content_length : 0);
    if (len < total) {
      /* The head is complete; the body waits for bytes, which must
       * come at the minimum rate once its grace has passed. The requests
       * before it leave the buffer first, so the rate is measured on
       * this one's bytes. */
      int wants_continue = head.hs.expect >= 0 &&
                           ascii_ieq(req.headers[head.hs.expect].value, req.headers[head.hs.expect].value_len,
                                     "100-continue", 12);
      conn->head_at = 0;
      if (!conn_keep_rest(conn, s, in, in_len, off, ext)) {
        if (in_avant) {
          leave_avant();
          in_avant = 0;
        }
        return;
      }
      off = 0;
      ext = 0;
      in_len = 0;
      conn->body_total = total;
      if (!conn->body_at) {
        /* The body takes its length from the server's budget while it
         * waits (a body that arrives with its head takes none). */
        if (srv->body_budget &&
            __atomic_add_fetch(&srv->body_held, head.content_length, __ATOMIC_RELAXED) >
                srv->body_budget) {
          __atomic_sub_fetch(&srv->body_held, head.content_length, __ATOMIC_RELAXED);
          send_error(conn, s, 503);
          break;
        }
        conn->budget = srv->body_budget ? head.content_length : 0;
        conn->body_at = http_now_ms();
        conn->body_from = conn->len;
        conn_watch(conn, s);
      }
      if (wants_continue && !conn->sent_continue) {
        const char *cont = "HTTP/1.1 100 Continue\r\n\r\n";
        conn_send(conn, s, cont, strlen(cont), NULL, 0);
        conn->sent_continue = 1;
      }
      break;
    }
    if (conn->head_at | conn->body_at) {
      conn_wait_end(conn, s);
    }
    keep_alive = http_head_keep_alive(&req, &head);
    req.is_ws = 0;
    /* A well-formed WebSocket handshake is flagged for the Avant
     * dispatch, which decides from its route table whether to
     * upgrade; a malformed one is answered 400 here. */
    st = http_head_upgrade(&req, &head);
    if (st != 0) {
      if (st < 0) {
        send_error(conn, s, 400);
        break;
      }
      {
        /* The key for the upgrade primitive. */
        size_t kl = req.headers[head.hs.ws_key].value_len;
        if (kl > sizeof(req.ws_key) - 1) {
          kl = sizeof(req.ws_key) - 1;
        }
        memcpy(req.ws_key, req.headers[head.hs.ws_key].value, kl);
        req.ws_key[kl] = 0;
        req.is_ws = 1;
      }
    }
    req.srv = srv;
    req.conn = conn;
    req.sock = s;
    req.base = at;
    req.body = at + head.pret;
    req.body_len = (size_t)(head.has_cl ? head.content_length : 0);
    req.keep_alive = keep_alive;
    req.minor_version = head.minor_version;
    req.upgraded = 0;
    req.responded = 0;
    req.ws_conn = NULL;
    req.reply = NULL;
    req.later = 0;
    req.batch_first = first;
    first = 0;
    if (req.is_ws) {
      /* The upgrade writes its 101 itself: the answers gathered go
       * first, and one still queued keeps the handshake in the buffer
       * until it has gone (conn_flush comes back here). */
      conn_uncork(conn, s);
      if (us_socket_is_closed(0, s) || conn_out_pending(conn)) {
        break;
      }
    } else {
      /* Gather this answer when a request waits behind it, or a batch
       * has begun: the batch is written once, when the buffer's requests
       * are answered (conn_process). */
      conn->corking = len > total || conn->cork_len > 0;
    }
    /* The dispatch runs in a recovery point: a trap in the handler (or
     * in std.http's code for this request) returns here, the handler's
     * frames dropped, and the request is answered 500, with the
     * connection kept or closed as an answer's would be; the server
     * goes on. A trap after the upgrade, in a websocket_open handler,
     * closes the new WebSocket with 1011. */
    if (__builtin_expect(t_dispatch_seq == 0, 0)) {
      t_dispatch_seq = (int64_t)atomic_fetch_add(&g_seq_base, 1) << 40;
    }
    req.seq = ++t_dispatch_seq;
    t_dispatch = &req;
    if (!in_avant) {
      enter_avant();
      in_avant = 1;
    }
    trapped = avant_task_recover_call(srv->dispatch, srv->state, &req);
    t_dispatch = NULL;
    t_dispatch_hs = NULL;
    if (__builtin_expect(req.reply != NULL, 0)) {
      if (req.later && !trapped && !us_socket_is_closed(0, s)) {
        /* Answered later: the connection waits for the reply (its idle
         * timeout off, its next requests in the buffer), which the
         * task may have sent already. */
        int ready;
        pthread_mutex_lock(&g_reply_mu);
        req.reply->later = 1;
        ready = req.reply->ready;
        pthread_mutex_unlock(&g_reply_mu);
        conn->reply = req.reply;
        us_socket_timeout(0, s, 0);
        us_socket_long_timeout(0, s, 0);
        off += total;
        conn->sent_continue = 0;
        conn->corking = 0;
        if (ready) {
          if (!conn_keep_rest(conn, s, in, in_len, off, ext)) {
            if (in_avant) {
              leave_avant();
              in_avant = 0;
            }
            return;
          }
          conn_uncork(conn, s);
          if (in_avant) {
            leave_avant();
            in_avant = 0;
          }
          reply_deliver(conn, s);
          return;
        }
        break;
      }
      /* The handler answered itself, or trapped: the reply is void. */
      reply_drop(req.reply);
      req.reply = NULL;
    }
    if (us_socket_is_closed(0, s)) {
      /* The answer could not be queued (conn_send closed the socket);
       * srv_on_close has freed the buffers. */
      if (in_avant) {
        leave_avant();
      }
      return;
    }
    if (trapped && req.upgraded) {
      if (!ext) {
        conn->len = 0;
      }
      if (in_avant) {
        leave_avant();
      }
      ws_fail(conn->ws, 1011);
      return;
    }
    if (trapped && !req.responded) {
      int is_head = (req.method_len == 4 && memcmp(req.method, "HEAD", 4) == 0);
      write_response(conn, s, 500, NULL, 0, "Content-Type: text/plain\r\n",
                     "Internal Server Error", strlen("Internal Server Error"),
                     !keep_alive ? "close"
                                 : head.minor_version == 0 ? "keep-alive" : NULL,
                     is_head);
    }
    conn->corking = 0;
    if (req.upgraded) {
      /* The 101 is written and the connection is a WebSocket now. Any
       * bytes past the handshake are frames already in the buffer. */
      conn->sent_continue = 0;
      if (in_avant) {
        leave_avant();
      }
      if (!conn_keep_rest(conn, s, in, in_len, off + (size_t)head.pret, ext)) {
        return;
      }
      if (conn->len > 0) {
        ws_process(conn, s);
        ws_watch_in(conn, s);
      }
      return;
    }
    if (!keep_alive) {
      if (in_avant) {
        leave_avant();
      }
      conn_finish(conn, s);
      return;
    }
    /* The dispatch copied what it kept: the cursor moves past this
     * request to the next one already in the buffer. */
    off += total;
    conn->sent_continue = 0;
  }
  if (in_avant) {
    leave_avant();
  }
  if (!us_socket_is_closed(0, s)) {
    (void)conn_keep_rest(conn, s, in, in_len, off, ext);
  }
}
/* The requests in a connection's buffer, answered in order; the
 * answers gathered under pipelining are written once, at the end. */
static void conn_process(Conn *conn, struct us_socket_t *s) {
  conn_process_requests(conn, s, conn->buf, conn->len, 0);
  conn->corking = 0;
  if (__builtin_expect(conn->cork_len != 0, 0) && !us_socket_is_closed(0, s)) {
    conn_uncork(conn, s);
  }
}

/* Loop thread only, from srv_on_writable: sends the queued tail. When
 * it has all gone the connection takes up what waited behind it: the
 * shutdown of a finished connection, the requests still in the input
 * buffer (which may queue again), the close a peer's FIN asked for. */
static void conn_flush(Conn *conn, struct us_socket_t *s) {
  if (conn_out_pending(conn)) {
    size_t before = conn->out_off;
    int done = sock_write_rest(s, conn->out, conn->out_len, &conn->out_off,
                               conn->srv->ws_write_chunk);
    if (conn->out_off > before) {
      /* The client took queued bytes: it is not stalled. */
      conn_read_arm(conn, s);
    }
    if (!done) {
      /* us_socket_write polls for readable again; this connection is
       * read only when its queue is empty. */
      conn_poll(s, LIBUS_SOCKET_WRITABLE);
      return;
    }
  }
  free(conn->out);
  conn->out = NULL;
  conn->out_len = 0;
  conn->out_off = 0;
  conn->out_cap = 0;
  conn->out_at = 0;
  if (!conn->head_at && !conn->body_at) {
    conn_unwatch(conn, s);
  }
  conn_poll(s, LIBUS_SOCKET_READABLE | LIBUS_SOCKET_WRITABLE);
  if (conn->close_after_flush) {
    us_socket_shutdown(0, s);
    if (conn->peer_ended) {
      us_socket_close(0, s, 0, NULL);
    }
    return;
  }
  if (!conn->answered && !conn->ws && conn->len > 0) {
    conn_process(conn, s);
    if (us_socket_is_closed(0, s)) {
      return;
    }
  }
  /* A request behind may wait for a task's answer: reply_deliver closes
   * then. */
  if (conn->peer_ended && !conn_out_pending(conn) && !conn->reply) {
    us_socket_shutdown(0, s);
    us_socket_close(0, s, 0, NULL);
  }
}

/* Loop thread only: writes the answer a task sent for the connection's
 * reply (or the server's 503), when it is there, and takes up what
 * waited behind it: the requests in the buffer, the close a request
 * without keep-alive, the server's close or the peer's FIN asked for.
 * After the peer's FIN the requests already in the buffer are answered
 * too, as they are behind a queued answer (srv_on_end), and the socket
 * closes when the last has gone; the last answer says Connection: close
 * when nothing is behind it. */
static void reply_deliver(Conn *conn, struct us_socket_t *s) {
  HttpReply *r = conn->reply;
  const char *conn_header = NULL;
  int keep;
  if (!r) {
    return;
  }
  pthread_mutex_lock(&g_reply_mu);
  if (!r->ready) {
    pthread_mutex_unlock(&g_reply_mu);
    return;
  }
  /* Out of the list: a later send finds nothing (closed). */
  {
    HttpReply **link;
    for (link = &g_replies; *link; link = &(*link)->next) {
      if (*link == r) {
        __atomic_store_n(link, r->next, __ATOMIC_RELAXED);
        break;
      }
    }
  }
  pthread_mutex_unlock(&g_reply_mu);
  conn->reply = NULL;
  keep = r->keep_alive && !__atomic_load_n(&conn->srv->closing, __ATOMIC_RELAXED) && !conn->answered && (!conn->peer_ended || conn->len > 0);
  if (!keep) {
    conn_header = "close";
  } else if (r->minor_version == 0) {
    conn_header = "keep-alive";
  }
  write_response(conn, s, r->status, r->ctype, r->ctype_len, r->head, r->body, r->body_len,
                 conn_header, r->is_head);
  free(r->ctype);
  free(r->head);
  free(r->body);
  free(r);
  if (us_socket_is_closed(0, s)) {
    return;
  }
  conn_read_arm(conn, s);
  if (!keep) {
    if (conn->peer_ended && !conn_out_pending(conn)) {
      us_socket_shutdown(0, s);
      us_socket_close(0, s, 0, NULL);
      return;
    }
    conn_finish(conn, s);
    return;
  }
  if (!conn_out_pending(conn)) {
    /* After the peer's FIN there is nothing more to read (its end of
     * file would be read again and again). */
    conn_poll(s, conn->peer_ended ? 0 : LIBUS_SOCKET_READABLE | LIBUS_SOCKET_WRITABLE);
    if (conn->len > 0) {
      conn_process(conn, s);
    }
    if (conn->peer_ended && !us_socket_is_closed(0, s) && !conn_out_pending(conn) && !conn->reply) {
      us_socket_shutdown(0, s);
      us_socket_close(0, s, 0, NULL);
    }
  }
}

/* Loop thread only: the loop's replies a task answered (from its
 * wakeup), and with expire those past their reply_timeout, answered
 * 503 (from its sweep). */
static void loop_replies(HttpLoop *hl, int expire) {
  ConnNode *due[64];
  int n;
  int64_t now = expire ? http_now_ms() : 0;
  do {
    HttpReply *r;
    n = 0;
    pthread_mutex_lock(&g_reply_mu);
    for (r = g_replies; r && n < 64; r = r->next) {
      if (r->loop != hl || !r->later || !r->node) {
        continue;
      }
      if (!r->ready && expire && now >= r->deadline) {
        static const char unavailable[] = "Service Unavailable";
        char *ct = (char *)malloc(11);
        char *hd = (char *)malloc(1);
        char *bd = (char *)malloc(sizeof unavailable);
        if (!ct || !hd || !bd) {
          free(ct);
          free(hd);
          free(bd);
          pthread_mutex_unlock(&g_reply_mu);
          avant_trap_text("out of memory");
        }
        memcpy(ct, "text/plain", 11);
        hd[0] = 0;
        memcpy(bd, unavailable, sizeof unavailable);
        r->status = 503;
        r->ctype = ct;
        r->ctype_len = 10;
        r->head = hd;
        r->body = bd;
        r->body_len = sizeof unavailable - 1;
        r->ready = 1;
      }
      if (r->ready) {
        due[n++] = r->node;
      }
    }
    pthread_mutex_unlock(&g_reply_mu);
    for (int i = 0; i < n; i++) {
      reply_deliver(&due[i]->conn, due[i]->sock);
    }
  } while (n == 64);
}

/* The process's resident memory in bytes (/proc/self/statm), 0 when it
 * cannot be read. */
static int64_t http_rss(void) {
  char text[128];
  long long pages = 0;
  long long size = 0;
  ssize_t n;
  int fd = open("/proc/self/statm", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return 0;
  }
  n = read(fd, text, sizeof text - 1);
  close(fd);
  if (n <= 0) {
    return 0;
  }
  text[n] = 0;
  if (sscanf(text, "%lld %lld", &size, &pages) != 2) {
    return 0;
  }
  return (int64_t)pages * (int64_t)sysconf(_SC_PAGESIZE);
}

/* Whether `got` bytes in `ms` milliseconds is under `rate` bytes a second. */
static int http_too_slow(size_t got, int64_t ms, uint32_t rate) {
  return (uint64_t)got * 1000u < (uint64_t)rate * (uint64_t)ms;
}

/* A request past its deadline: 408 and close. The socket is closed at
 * the next timeout tick (at most 4 s) whatever the peer does: the
 * answer has its chance to leave, and a peer that neither reads nor
 * closes holds nothing for long. */
static void conn_request_timeout(Conn *conn, struct us_socket_t *s) {
  send_error(conn, s, 408);
  if (!us_socket_is_closed(0, s)) {
    conn->kread = 0;
    us_socket_timeout(0, s, 1);
  }
}

/* The loop's sweep, every sweep_ms (at most a second): each watched
 * connection's deadlines. A head past head_ms is answered 408. A body
 * waiting for bytes, and an answer's queued tail, are measured over
 * windows of grace_ms: when one has passed, the bytes that came (or
 * left) in it must be the minimum rate's, else the request is answered
 * 408 (a body) or the connection closed (a client that does not read:
 * nothing more can be said to it); then a new window begins. An average
 * since the start would not do: the kernel takes megabytes of an answer
 * at once, and that burst would cover a client that then reads nothing
 * for hours. */
static void loop_sweep(struct us_internal_callback_t *cb) {
  struct us_timer_t *t = (struct us_timer_t *)cb;
  HttpLoop *hl = *(HttpLoop **)us_timer_ext(t);
  AvantHttpServer *srv = hl->srv;
  int64_t now = http_now_ms();
  ConnNode *node;
  if (hl->accept_paused) {
    /* A connection could not be accepted for want of descriptors: try
     * again now, at most once a sweep. */
    int k;
    hl->accept_paused = 0;
    if (hl->listen) {
      us_poll_change(&hl->listen->s.p, hl->loop, LIBUS_SOCKET_READABLE);
    }
    for (k = 0; k < hl->nmore; k++) {
      us_poll_change(&hl->more[k]->s.p, hl->loop, LIBUS_SOCKET_READABLE);
    }
  }
  if (srv->mem_ceiling > 0 && hl == &srv->loops[0]) {
    __atomic_store_n(&srv->over_mem, http_rss() >= srv->mem_ceiling, __ATOMIC_RELAXED);
  }
  if (srv->reply_ms && __atomic_load_n(&g_replies, __ATOMIC_RELAXED)) {
    /* Requests answered later whose answer did not come in time. */
    loop_replies(hl, 1);
  }
  if (hl->close_at && srv->shutdown_ms &&
      now - hl->close_at >= (int64_t)srv->shutdown_ms) {
    /* The shutdown deadline: what close left to finish (an answer being
     * sent, a WebSocket's closing handshake, a peer that does not close)
     * is closed now, so the loop drains and serve returns. */
    for (node = hl->conns_head; node; node = node->next) {
      if (!us_socket_is_closed(0, node->sock)) {
        us_socket_close(0, node->sock, 0, NULL);
      }
    }
    return;
  }
  node = hl->watch;
  while (node) {
    ConnNode *next = node->wnext;
    Conn *conn = &node->conn;
    struct us_socket_t *s = node->sock;
    if (conn->ws) {
      /* A WebSocket message arriving in parts, or a send queue, too slow
       * over a window (ws_watch_in, ws_watch_out): closed. */
      AvantWsConn *ws = conn->ws;
      int slow = 0;
      if (conn->body_at && srv->rate && now - conn->body_at >= (int64_t)srv->grace_ms) {
        if (http_too_slow((size_t)ws->recv_total - conn->body_from, now - conn->body_at, srv->rate)) {
          slow = 1;
        } else {
          conn->body_at = now;
          conn->body_from = (size_t)ws->recv_total;
        }
      }
      if (!slow && conn->out_at && srv->rate && now - conn->out_at >= (int64_t)srv->grace_ms) {
        if (http_too_slow((size_t)ws->sent_total - conn->out_from, now - conn->out_at, srv->rate)) {
          slow = 1;
        } else {
          conn->out_at = now;
          conn->out_from = (size_t)ws->sent_total;
        }
      }
      if (slow) {
        us_socket_close(0, s, 0, NULL);
      }
    } else if (conn->answered && !conn->out_at) {
      conn_wait_end(conn, s);
    } else if (conn->head_at && srv->head_ms &&
               now - conn->head_at >= (int64_t)srv->head_ms) {
      conn_request_timeout(conn, s);
    } else if (conn->body_at && srv->rate &&
               now - conn->body_at >= (int64_t)srv->grace_ms) {
      if (http_too_slow(conn->len - conn->body_from, now - conn->body_at,
                        srv->rate)) {
        conn_request_timeout(conn, s);
      } else {
        conn->body_at = now;
        conn->body_from = conn->len;
      }
    } else if (conn->out_at && srv->rate &&
               now - conn->out_at >= (int64_t)srv->grace_ms) {
      /* What left in the window: the tail's bytes the socket took, or,
       * when more, the bytes the client acknowledged, so a client taking
       * megabytes the kernel holds is not read as stalled while the
       * tail waits for room. */
      size_t moved = conn->out_off - conn->out_from;
      uint64_t acked = 0;
      int ok = conn_acked(s, &acked);
      if (ok && conn->out_acked_ok && acked > conn->out_acked && acked - conn->out_acked > (uint64_t)moved) {
        moved = (size_t)(acked - conn->out_acked);
      }
      if (http_too_slow(moved, now - conn->out_at, srv->rate)) {
        us_socket_close(0, s, 0, NULL);
      } else {
        conn->out_at = now;
        conn->out_from = conn->out_off;
        conn->out_acked = acked;
        conn->out_acked_ok = ok;
      }
    }
    node = next;
  }
}

/* uSockets' hook (its loop.c, an Avant patch): accept failed with
 * EMFILE, ENFILE, ENOBUFS or ENOMEM and uSockets stopped polling the
 * listening socket, which stayed readable with the connection in its
 * backlog: polled again at once, the loop spun a core for as long as the
 * shortage lasted. The loop's next sweep (at most a second away) polls it
 * again. Only a server's loop has listening sockets. */
void us_internal_accept_paused(struct us_listen_socket_t *ls) {
  HttpLoop *hl = *(HttpLoop **)us_socket_context_ext(0, us_socket_context(0, &ls->s));
  if (hl) {
    hl->accept_paused = 1;
  }
}

/* The sweep's period: a second, or a quarter of the shortest deadline
 * it watches when that is shorter, so a deadline is kept to within a
 * quarter of itself; never under 25 ms. */
static int sweep_interval(const AvantHttpServer *srv) {
  uint32_t iv = 1000;
  if (srv->head_ms && srv->head_ms / 4 < iv) {
    iv = srv->head_ms / 4;
  }
  if (srv->rate && srv->grace_ms / 4 < iv) {
    iv = srv->grace_ms / 4;
  }
  if (srv->shutdown_ms && srv->shutdown_ms / 4 < iv) {
    iv = srv->shutdown_ms / 4;
  }
  if (srv->reply_ms && srv->reply_ms / 4 < iv) {
    iv = srv->reply_ms / 4;
  }
  return iv < 25 ? 25 : (int)iv;
}

/* The loop's idle connection (kept alive between requests: nothing in
 * its buffer, nothing queued, no deadline running, not a WebSocket) that
 * has been idle longest, but `except`; NULL when there is none. Its idle
 * timeout was started at its last activity, so the one due soonest
 * (uSockets' ticks: 4 s each; among equals the oldest connection, the
 * list being newest first) is the longest idle. With an idle timeout
 * past 952 s the connections run uSockets' minute clock instead (their
 * short timeout is none), and that clock ranks them, to the minute: read
 * as the short one, every connection was "due now" and the oldest was
 * taken, however recently it was used. Walked only at the connection
 * limit. */
static ConnNode *loop_longest_idle(HttpLoop *hl, ConnNode *except) {
  ConnNode *best = NULL;
  unsigned best_left = 1000;
  ConnNode *node;
  for (node = hl->conns_head; node; node = node->next) {
    Conn *c = &node->conn;
    unsigned left;
    /* A connection whose request waits for a task's answer (reply) is
     * not idle: its idle timeout is off, which read as "due now" and
     * ranked it first, so the request in progress was dropped while idle
     * keep-alive connections stayed. */
    if (node == except || c->ws || c->answered || c->len || c->reply ||
        node->watched || conn_out_pending(c) ||
        us_socket_is_closed(0, node->sock)) {
      continue;
    }
    if (hl->srv->idle_mins) {
      left = node->sock->long_timeout == 255
                 ? 0
                 : (node->sock->long_timeout + 240u - node->sock->context->long_timestamp) % 240u;
    } else {
      left = node->sock->timeout == 255
                 ? 0
                 : (node->sock->timeout + 240u - node->sock->context->timestamp) % 240u;
    }
    if (left <= best_left) {
      best_left = left;
      best = node;
    }
  }
  return best;
}

static struct us_socket_t *srv_on_open(struct us_socket_t *s, int is_client,
                                       char *ip, int ip_length) {
  ConnNode *node = (ConnNode *)us_socket_ext(0, s);
  HttpLoop *hl = loop_of_socket(s);
  (void)is_client;
  AvantHttpServer *srv = hl->srv;
  int64_t n;
  memset(node, 0, sizeof(ConnNode));
  node->conn.srv = srv;
  node->sock = s;
  if (ip && ip_length == 16 &&
      memcmp(ip, "\0\0\0\0\0\0\0\0\0\0\xff\xff", 12) == 0) {
    ip += 12;
    ip_length = 4;
  }
  if (ip && (ip_length == 4 || ip_length == 16)) {
    node->peer[0] = (unsigned char)ip_length;
    memcpy(node->peer + 1, ip, (size_t)ip_length);
  }
  node->next = hl->conns_head;
  hl->conns_head = node;
  idle_arm(s, srv->idle_secs, srv->idle_mins);
  n = __atomic_add_fetch(&srv->conns, 1, __ATOMIC_RELAXED);
  if (srv->max_conns && n > srv->max_conns) {
    /* At the connection limit: the loop's longest idle connection makes
     * room, or, with none idle, the new one is closed. */
    ConnNode *idle = loop_longest_idle(hl, node);
    if (!idle) {
      return us_socket_close(0, s, 0, NULL);
    }
    us_socket_close(0, idle->sock, 0, NULL);
  }
  return s;
}

static struct us_socket_t *srv_on_data(struct us_socket_t *s, char *data,
                                       int length) {
  ConnNode *node = (ConnNode *)us_socket_ext(0, s);
  Conn *conn = &node->conn;
  if (conn->answered) {
    return s;
  }
  if (!conn->ws) {
    /* Request bytes arrived: re-arm idle timeout unless a deferred reply
     * (Response.later) is currently governing this connection. */
    if (!conn->reply) {
      conn->kread = 0;
      idle_arm(s, conn->srv->idle_secs, conn->srv->idle_mins);
    }
  } else if (__builtin_expect(conn->ws->dead, 0)) {
    /* The connection has failed, or the peer's close frame has come:
     * nothing after it is read (RFC 6455 5.5.1, 7.1.7). Every byte was
     * kept in the connection's buffer, unread and with no bound (the
     * message limit among the bypassed), and each read started the idle
     * timeout again, so a peer that went on sending held the connection
     * and grew the server's memory by all it sent. The bytes are dropped
     * and the connection is closed at the next timeout tick (at most
     * 4 s) unless the peer closes first: the close frame has its chance
     * to leave, and a peer that neither reads nor closes holds nothing
     * for long. */
    if (!conn->ws->drop_armed) {
      conn->ws->drop_armed = 1;
      us_socket_long_timeout(0, s, 0);
      us_socket_timeout(0, s, 1);
    }
    return s;
  } else {
    /* The peer is alive: its idle timeout starts again, a ping sent is
     * answered (by this or anything else). */
    conn->ws->recv_total += (uint64_t)length;
    conn->ws->ping_sent = 0;
    idle_arm(s, conn->srv->ws_idle_secs, conn->srv->ws_idle_mins);
  }
  if (conn->ws && conn->len == 0) {
    /* Zero-copy WS fast path: unmask and dispatch directly out of the loop's
     * shared receive buffer, copying only an unfinished trailing fragment. */
    ws_process_buf(conn, s, (unsigned char *)data, (size_t)length, 1);
    if (conn->ws && (conn->len || conn->ws->frag_opcode >= 0 || conn->body_at)) {
      ws_watch_in(conn, s);
    }
    return s;
  }
  if (!conn->ws && conn->len == 0 && !conn->reply && !conn_out_pending(conn)) {
    /* Nothing waits in the connection's buffer: the requests are parsed
     * where the read put them, and only an unfinished tail is copied
     * (conn_keep_rest). */
    conn_process_requests(conn, s, data, (size_t)length, 1);
    conn->corking = 0;
    if (__builtin_expect(conn->cork_len != 0, 0) && !us_socket_is_closed(0, s)) {
      conn_uncork(conn, s);
    }
    return s;
  }
  if (!conn_buf_append(conn, data, (size_t)length)) {
    if (conn->ws) {
      ws_fail(conn->ws, 1011);
    } else {
      send_error(conn, s, 500);
    }
    return s;
  }
  if (__builtin_expect(conn->reply != NULL, 0) &&
      conn->len > (size_t)HTTP_MAX_HEADER_BLOCK + (size_t)conn->srv->max_body) {
    /* Requests pile up behind one answered later: the connection is
     * read again when the answer has gone. */
    conn_poll(s, 0);
    return s;
  }
  if (conn->ws) {
    ws_process(conn, s);
    if (conn->ws && (conn->len || conn->ws->frag_opcode >= 0 || conn->body_at)) {
      ws_watch_in(conn, s);
    }
  } else {
    conn_process(conn, s);
  }
  return s;
}

static struct us_socket_t *srv_on_close(struct us_socket_t *s, int code,
                                        void *reason) {
  ConnNode *node = (ConnNode *)us_socket_ext(0, s);
  HttpLoop *hl = loop_of_socket(s);
  ConnNode **link;
  (void)code;
  (void)reason;
  if (node->conn.ws) {
    AvantWsConn *ws = node->conn.ws;
    AvantHttpServer *srv = ws->srv;
    node->conn.ws = NULL;
    if (!ws->event_dispatched) {
      int close_code = ws->pending_close_code ? ws->pending_close_code
                       : ws->close_received  ? ws->received_code
                                             : 1006;
      ws->event_dispatched = 1;
      ws_set_dead(ws);
      ws_dispatch_event(ws, 2, 0, NULL, 0, close_code, NULL, 0);
    }
    pthread_mutex_lock(&g_ws_mu);
    {
      AvantWsConn **link2 = &srv->ws_all;
      while (*link2 && *link2 != ws) {
        link2 = &(*link2)->next_all;
      }
      if (*link2 == ws) {
        *link2 = ws->next_all;
      }
      link2 = &g_ws_all;
      while (*link2 && *link2 != ws) {
        link2 = &(*link2)->next_global;
      }
      if (*link2 == ws) {
        *link2 = ws->next_global;
      }
    }
    pthread_mutex_unlock(&g_ws_mu);
    ws_record_release(ws);
  }
  if (node->conn.reply) {
    /* The connection is gone: a send to its reply finds nothing. */
    reply_drop(node->conn.reply);
    node->conn.reply = NULL;
  }
  conn_unwatch(&node->conn, s);
  if (node->conn.budget) {
    __atomic_sub_fetch(&node->conn.srv->body_held, node->conn.budget, __ATOMIC_RELAXED);
    node->conn.budget = 0;
  }
  __atomic_sub_fetch(&node->conn.srv->conns, 1, __ATOMIC_RELAXED);
  free(node->conn.buf);
  node->conn.buf = NULL;
  node->conn.len = 0;
  node->conn.cap = 0;
  free(node->conn.out);
  node->conn.out = NULL;
  node->conn.out_len = 0;
  node->conn.out_off = 0;
  node->conn.out_cap = 0;
  node->conn.cork_len = 0;
  node->conn.corking = 0;
  if (t_cork_owner == &node->conn) {
    t_cork_owner = NULL;
  }
  if (hl) {
    link = &hl->conns_head;
    while (*link && *link != node) {
      link = &(*link)->next;
    }
    if (*link == node) {
      *link = node->next;
    }
  }
  return s;
}

static struct us_socket_t *srv_on_end(struct us_socket_t *s) {
  ConnNode *node = (ConnNode *)us_socket_ext(0, s);
  if (!node->conn.ws && conn_out_pending(&node->conn)) {
    /* The peer finished sending but may still be reading: what is
     * queued, and the requests behind it, are answered first
     * (conn_flush closes). */
    node->conn.peer_ended = 1;
    conn_poll(s, LIBUS_SOCKET_WRITABLE);
    return s;
  }
  if (!node->conn.ws && node->conn.reply) {
    /* The same for an answer still to come from a task: it is written,
     * then the requests behind it are answered, then the connection
     * closes (reply_deliver); the socket is not polled meanwhile (its end
     * of file would be read again and again). */
    node->conn.peer_ended = 1;
    conn_poll(s, 0);
    return s;
  }
  us_socket_shutdown(0, s);
  return us_socket_close(0, s, 0, NULL);
}

/* One tick of the idle clock after an answer (conn_read_arm): 1 when
 * the connection stays, 0 when its idle timeout has passed. The idle
 * timeout is `ticks` uSockets ticks (idle_limit's count, the one the
 * plain clock closes at). Each tick reads the kernel's count of the
 * bytes the client has acknowledged (TCP_INFO's bytes_acked, which only
 * grows) and whether the kernel still holds answer bytes (SIOCOUTQ);
 * the first tick's reading is the baseline. A reading that sees the
 * count moved starts the count of ticks again at 1 (the client took
 * bytes since the last reading, so at most a tick ago); a connection is
 * closed when the count reaches `ticks`, so it has taken nothing for at
 * least ticks - 1 ticks, which is the idle timeout: a client that stopped
 * reading is closed at its timeout, the tick the plain clock would close
 * it, and one still taking its answer is kept. Once the kernel and the
 * server hold nothing for it, the plain clock runs what is left of the
 * timeout, so a client that took its last byte is idle from then on, not
 * from the last reading. A socket whose count cannot be read (not TCP)
 * is read as not moving. */
static __attribute__((noinline, cold)) int conn_idle_reading(Conn *conn, struct us_socket_t *s) {
  AvantHttpServer *srv = conn->srv;
  uint32_t ticks = srv->idle_secs ? srv->idle_secs / 4 : srv->idle_mins * 15;
  int fd = (int)(intptr_t)us_socket_get_native_handle(0, s);
  int queued = 0;
  int moved = 0;
  uint64_t acked;
  if (ioctl(fd, SIOCOUTQ, &queued) != 0) {
    queued = 0;
  }
  if (conn_acked(s, &acked)) {
    moved = conn->kticks > 0 && acked != conn->kacked;
    conn->kacked = acked;
  }
  conn->kticks = moved ? 1 : conn->kticks + 1;
  if (conn->kticks >= ticks) {
    conn->kread = 0;
    return 0;
  }
  if (queued > 0 || conn_out_pending(conn)) {
    us_socket_timeout(0, s, 4);
    return 1;
  }
  conn->kread = 0;
  if (srv->idle_mins) {
    us_socket_long_timeout(0, s, (ticks - conn->kticks + 14) / 15);
  } else {
    us_socket_timeout(0, s, (ticks - conn->kticks) * 4);
  }
  return 1;
}

/* An HTTP connection's idle timeout closes it (after an answer, the
 * clock's ticks decide: conn_idle_reading). A WebSocket connection
 * that has received nothing for its idle timeout is pinged first (a
 * pong, or anything else that arrives, starts the timeout again); when
 * it passes again with nothing received, or the connection is closing,
 * it is closed (1006 to its close handler). */
static struct us_socket_t *srv_on_timeout(struct us_socket_t *s) {
  ConnNode *node = (ConnNode *)us_socket_ext(0, s);
  AvantWsConn *ws = node->conn.ws;
  if (ws && !ws->dead && !ws->close_sent && !ws->ping_sent) {
    AvantHttpServer *srv = node->conn.srv;
    ws->ping_sent = 1;
    ws_send_frame(ws, 9, "", 0);
    ws_flush(ws);
    idle_arm(s, srv->ws_idle_secs, srv->ws_idle_mins);
    return s;
  }
  if (!ws && node->conn.reply) {
    return s;
  }
  if (!ws && node->conn.kread && conn_idle_reading(&node->conn, s)) {
    return s;
  }
  return us_socket_close(0, s, 0, NULL);
}

static struct us_socket_t *srv_on_writable(struct us_socket_t *s) {
  ConnNode *node = (ConnNode *)us_socket_ext(0, s);
  if (node->conn.ws) {
    ws_flush(node->conn.ws);
  } else {
    conn_flush(&node->conn, s);
  }
  return s;
}

static void timers_stop(AvantHttpServer *srv);

static void srv_on_wakeup(struct us_internal_callback_t *cb) {
  struct us_loop_t *loop = (struct us_loop_t *)cb;
  HttpLoop *hl = *(HttpLoop **)us_loop_ext(loop);
  if (!hl) {
    return;
  }
  /* A task answered a reply of this loop's (HttpReply.send). */
  loop_replies(hl, 0);
  if (!__atomic_load_n(&hl->srv->closing, __ATOMIC_RELAXED)) {
    /* A cross-thread WebSocket send queued frames and woke the loop, or
     * a frame was cut (ws_cut): that connection is closed. */
    ConnNode *node = hl->conns_head;
    while (node) {
      ConnNode *next = node->next;
      if (node->conn.ws && node->conn.ws->cut) {
        us_socket_close(0, node->sock, 0, NULL);
      } else if (node->conn.ws) {
        ws_flush(node->conn.ws);
      }
      node = next;
    }
    return;
  }
  loop_listens_close(hl);
  if (hl == &hl->srv->loops[0]) {
    /* The program's timers stop with the server: disarmed here and
     * closed at teardown, after the loop has ended. Closing one inside
     * the running loop is not possible: us_poll_free counts every poll
     * out of the loop's num_polls, a fallthrough timer too, which never
     * counted in, so the loop's count went one below its sockets and
     * the loop never ended (serve hung). */
    timers_stop(hl->srv);
  }
  if (!hl->close_at) {
    hl->close_at = http_now_ms();
  }
  {
    /* Answered connections are already shut down with their response
     * queued ahead of the FIN; leave them to close from the peer side
     * so the last response is not discarded. Idle connections are
     * closed here so the loop can drain. Open WebSocket connections
     * first get a 1001 close frame (going away) and the same leave-to-peer
     * treatment. */
    ConnNode *node = hl->conns_head;
    while (node) {
      ConnNode *next = node->next;
      if (node->conn.ws && !node->conn.ws->close_sent) {
        unsigned char payload[2];
        payload[0] = (unsigned char)(1001 >> 8);
        payload[1] = (unsigned char)1001;
        ws_close_from_owner(node->conn.ws, payload, 2);
        node->conn.answered = 1;
      } else if (node->conn.ws) {
        node->conn.answered = 1;
      } else if (conn_out_pending(&node->conn)) {
        /* An answer's tail is still queued: it is sent, then the
         * connection shuts down (conn_flush); requests behind it are
         * not taken. */
        node->conn.answered = 1;
        node->conn.close_after_flush = 1;
      } else if (node->conn.reply) {
        /* A request waits for its answer from a task: it is written
         * when it comes (reply_deliver closes after it), or the shutdown
         * deadline closes the connection. */
        node->conn.answered = 1;
      }
      if (!node->conn.answered) {
        us_socket_close(0, node->sock, 0, NULL);
      }
      node = next;
    }
  }
}

/* The program timers' clock: monotonic, in nanoseconds. */
static int64_t timers_now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void timers_fire(struct us_internal_callback_t *cb);

/* Arms the server's program timer, one-shot, to the earliest deadline
 * (a due timer runs at the loop's next turn). To the nanosecond through
 * the timer's own descriptor: uSockets' us_timer_set counts whole
 * milliseconds, and a delay rounded up to one at every firing made a
 * timer late by a little more each period until it skipped one (a 1 ms
 * timer lost about one run in ten). */
static void timers_arm(AvantHttpServer *srv, int64_t now) {
  int64_t first = INT64_MAX;
  int64_t wait;
  int i;
  if (!srv->ptimer || srv->ntimers == 0) {
    return;
  }
  for (i = 0; i < srv->ntimers; i++) {
    if (srv->timers[i].next_ns < first) {
      first = srv->timers[i].next_ns;
    }
  }
#ifdef LIBUS_USE_EPOLL
  {
    struct itimerspec ts;
    wait = first > now ? first - now : 1000;
    memset(&ts, 0, sizeof ts);
    ts.it_value.tv_sec = (time_t)(wait / 1000000000);
    ts.it_value.tv_nsec = (long)(wait % 1000000000);
    timerfd_settime(us_poll_fd((struct us_poll_t *)srv->ptimer), 0, &ts, NULL);
  }
#else
  wait = first > now ? (first - now + 999999) / 1000000 : 1;
  if (wait < 1) {
    wait = 1;
  }
  if (wait > INT32_MAX) {
    wait = INT32_MAX;
  }
  us_timer_set(srv->ptimer, US_TIMER_CB(timers_fire), (int)wait, 0);
#endif
}

/* The server's program timer fired: every program timer whose deadline
 * has come runs its handler, in their index order (Server.every's
 * order), each as a handler runs, in a recovery point (a trap is printed
 * and the server goes on), unless the server is closing. Then each one
 * that ran moves its deadline on from its previous one by whole periods
 * to the first past now: the period does not drift with the loop's
 * lateness or the handlers' time, and periods missed meanwhile are
 * skipped, not run in a burst. The timer is armed again to the earliest
 * deadline. Nothing is allocated. */
static void timers_fire(struct us_internal_callback_t *cb) {
  struct us_timer_t *t = (struct us_timer_t *)cb;
  AvantHttpServer *srv = *(AvantHttpServer **)us_timer_ext(t);
  int64_t now;
  int i;
  if (__atomic_load_n(&srv->closing, __ATOMIC_RELAXED) || !srv->timer_dispatch || !srv->state) {
    return;
  }
  now = timers_now_ns();
  for (i = 0; i < srv->ntimers; i++) {
    HttpTimer *ht = &srv->timers[i];
    if (ht->next_ns > now) {
      continue;
    }
    if (__atomic_load_n(&srv->closing, __ATOMIC_RELAXED)) {
      /* A handler closed the server: no other runs, and the timer is
       * not armed again. */
      return;
    }
    ht->ran = 1;
    enter_avant();
    (void)avant_task_recover_call(srv->timer_dispatch, srv->state, ht);
    leave_avant();
  }
  now = timers_now_ns();
  for (i = 0; i < srv->ntimers; i++) {
    HttpTimer *ht = &srv->timers[i];
    if (ht->ran) {
      int64_t at = ht->next_ns;
      int64_t period = (int64_t)ht->ms * 1000000;
      ht->ran = 0;
      at += period;
      if (at <= now) {
        at += ((now - at) / period + 1) * period;
      }
      ht->next_ns = at;
    }
  }
  if (__atomic_load_n(&srv->closing, __ATOMIC_RELAXED)) {
    return;
  }
  timers_arm(srv, now);
}

static void timers_stop(AvantHttpServer *srv) {
  if (srv->ptimer) {
    us_timer_set(srv->ptimer, US_TIMER_CB(timers_fire), 0, 0);
  }
}

