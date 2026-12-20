/* ---- server ---- */

typedef int32_t (*AvantHttpDispatch)(void *state, void *req);

typedef struct AvantHttpServer AvantHttpServer;
typedef struct HttpLoop HttpLoop;

/* A program's timer (Server.every): its period, its index among the
 * program's timers and, while serving, its next deadline on the
 * monotonic clock. Every program timer of a server runs on the one
 * uSockets timer the server made with its first loop (srv->ptimer), so
 * adding one needs no descriptor. */
typedef struct HttpTimer {
  uint32_t ms;
  avant_int index;
  int64_t next_ns;
  int ran; /* in timers_fire: its handler ran at this firing */
} HttpTimer;

/* One queued outbound frame remainder or cross-thread frame. Allocated
 * only when the kernel did not take a whole direct write, or when a
 * send arrives from a non-loop thread; the loop-thread hot path writes
 * with us_socket_write2 and allocates nothing here. */
typedef struct WsOut {
  char *data;
  size_t len;
  size_t off;
  struct WsOut *next;
} WsOut;

/* A live WebSocket connection. Owned by its Conn; registered in the
 * server's list so a WsSender (a bare id) can find it again from any
 * thread without holding a C pointer that could dangle.
 *
 * The record is type-stable: it comes from
 * ws_record_take and goes back with ws_record_release to a free list,
 * never to malloc, so the address an Avant WsConn value carries beside
 * its id can always be read. id is the connection's number while the
 * record is in use and 0 while it is free; a number is never given
 * twice. A WsConn whose id is not the record's is a value of a
 * connection that has closed: every operation through it answers
 * "closed" (ws_record_is). id and owner_tid are read by such values
 * from any thread, so both are stored and loaded atomically.
 *
 * route is the index, in the server's WebSocket message routes, of the
 * first route on the connection's path (-1 when the path has none),
 * given by std.http at the upgrade and read for every message by
 * avant_ws_event_route. Only the owner thread
 * writes it and reads it, so the loop threads share no table of
 * connections. */
typedef struct AvantWsConn {
  int64_t id;
  AvantHttpServer *srv;
  struct HttpLoop *loop;
  struct us_socket_t *sock;
  struct Conn *conn;
  pthread_t owner_tid;
  char *path;
  avant_int route;
  char *frag;
  size_t frag_len;
  size_t frag_cap;
  int frag_opcode;
  uint32_t frag_frames;
  /* Incremental UTF-8 validator carry state (1..3 trailing bytes across fragments). */
  uint8_t utf8_carry[4];
  uint8_t utf8_carry_len;
  uint8_t corking;
  uint8_t owner_out_pending;
  uint8_t owner_close_queued;
  uint8_t deflate_on;
  uint8_t deflate_client_no_ctx;
  uint8_t deflate_client_wbits;
  uint8_t deflate_server_no_ctx;
  uint8_t deflate_server_wbits;
  uint8_t frag_rsv1;
  char *inflate_dict;
  size_t inflate_dict_len;
  /* Set atomically to 1 once any non-owner thread touches this connection's
   * send/close queue; while 0, the owner thread skips qmu when idle. */
  int shared;
  WsOut *out_head;
  WsOut *out_tail;
  size_t out_bytes;
  pthread_mutex_t qmu;
  int close_sent;
  int close_received;
  int received_code;
  /* Written by the owner thread only, atomically (ws_set_dead); a task's
   * send or close by id reads it under g_ws_mu (ws_is_dead). */
  int dead;
  int event_dispatched;
  int pending_close_code;
  /* Under qmu: a close frame is queued or written (by the owner or by a
   * task's close by id), or a write failed for good. Nothing is queued
   * or written after it, and the socket is shut down once the queue has
   * drained (ws_flush). Kept under the queue's lock, so the shutdown can
   * never come between a close's decision and its frame: set apart from
   * the frame, a loop flush in between shut the socket down with the
   * close frame not yet queued. */
  int close_queued;
  /* Owner thread: bytes came after the record died and the socket's
   * short timeout was armed to close it (srv_on_data). */
  int drop_armed;
  /* A frame was begun on the wire and its rest could not be queued (no
   * memory): the stream is cut mid-frame, so the connection is closed
   * by its loop's next wakeup (ws_cut). */
  int cut;
  /* Liveness (owner thread only): ping_sent, the server pinged the
   * peer after its idle timeout and nothing has arrived since;
   * recv_total and sent_total, the bytes received and the queued bytes
   * written, which the minimum rate measures (loop_sweep). */
  int ping_sent;
  uint64_t recv_total;
  uint64_t sent_total;
  struct AvantWsConn *next_all;
  struct AvantWsConn *next_global;
} AvantWsConn;

/* out is the connection's output queue: the
 * bytes of an answer the socket did not take, in C memory, sent by
 * srv_on_writable. While it holds anything the connection takes no
 * further request and is not read (conn_send), so it never holds more
 * than one answer's tail and the input buffer stops growing; a later
 * answer cannot overtake it. close_after_flush: the connection is shut
 * down when the queue drains (Connection: close, an error answer, the
 * server closing). peer_ended: the peer sent FIN while output was still
 * queued; the socket closes once everything is answered and sent. */
typedef struct Conn {
  AvantHttpServer *srv;
  char *buf;
  size_t len;
  size_t cap;
  int answered;
  int sent_continue;
  AvantWsConn *ws;
  char *out;
  size_t out_len;
  size_t out_off;
  size_t out_cap;
  int close_after_flush;
  int peer_ended;
  /* The deadlines' clocks (http_now_ms readings, 0 when not running):
   * head_at since the first byte of a request head that is not complete
   * yet; body_at since the start of the current rate window of a body
   * waiting for bytes (body_from: conn->len then); out_at likewise for
   * an answer's queued tail (out_from: out_off then). A connection with
   * one running is on its loop's watch list, which the loop's sweep
   * reads (loop_sweep). A request that arrives whole and an answer the
   * socket takes whole start none. */
  int64_t head_at;
  int64_t body_at;
  size_t body_from;
  size_t body_total;
  int64_t out_at;
  size_t out_from;
  /* The kernel's count of the bytes the client has acknowledged when the
   * tail's window began (conn_acked; out_acked_ok 0: not read), so the
   * rate counts what the client took from the kernel too. */
  uint64_t out_acked;
  int out_acked_ok;
  /* The bytes of the server's body budget this request's body holds
   * while it waits (its Content-Length), 0 when none. */
  int64_t budget;
  /* Pipelined answers gathered for one write (conn_process): while
   * corking is set, conn_send appends to the loop thread's batch buffer
   * (t_cork) instead of writing, and the batch goes out in one write
   * when the requests in the buffer are answered. cork_len is this
   * connection's bytes in it, 0 outside conn_process. */
  int corking;
  size_t cork_len;
  /* The request being answered later (req.reply and Response.later):
   * while set the connection takes no further request (pipelined ones
   * wait in the buffer, answers stay in order) and its idle timeout is
   * off; the answer comes from a task through reply_deliver. */
  struct HttpReply *reply;
  /* The idle clock after an answer (conn_read_arm, conn_idle_reading):
   * kread is 1 while the clock ticks once a uSockets tick (4 s) to read
   * the kernel's count of the bytes the client has acknowledged (kacked,
   * TCP_INFO), and kticks counts the ticks since the arm or since the
   * last reading that saw the count move. */
  uint8_t kread;
  uint32_t kticks;
  uint64_t kacked;
} Conn;

/* One event loop per loop thread, all binding the same port through
 * SO_REUSEPORT (the vendored default). Route state is shared and
 * read-only while serving; each loop owns its connection list, so
 * loop threads never touch each other's lists. */
struct HttpLoop {
  AvantHttpServer *srv;
  struct us_loop_t *loop;
  struct us_socket_context_t *ctx;
  struct us_listen_socket_t *listen;
  /* The first loop only: the listening sockets of the loops whose thread
   * the system refused, moved here (loop_adopt_listen); nmore of them. */
  struct us_listen_socket_t **more;
  int nmore;
  struct ConnNode *conns_head;
  struct ConnNode *watch; /* the connections with a deadline running */
  struct us_timer_t *sweep;
  int64_t close_at; /* when this loop began to close (the shutdown deadline) */
  /* accept failed for want of descriptors or memory: the listening
   * socket is not polled until the next sweep (us_internal_accept_paused) */
  int accept_paused;
  pthread_t thread;
  int spawned;
};

/* Closes a loop's listening sockets, the ones moved to it too: the kernel
 * routes the port's new connections to them no more. */
static void loop_listens_close(HttpLoop *hl) {
  int k;
  if (hl->listen) {
    us_listen_socket_close(0, hl->listen);
    hl->listen = NULL;
  }
  for (k = 0; k < hl->nmore; k++) {
    us_listen_socket_close(0, hl->more[k]);
  }
  hl->nmore = 0;
}

struct AvantHttpServer {
  HttpLoop *loops;
  int nloops;
  void *state;
  AvantHttpDispatch dispatch;
  AvantHttpDispatch ws_dispatch;
  /* Set by a closer on any thread (avant_http_close_by_id, under
   * g_srv_mu), read by the loops and serve: atomic accesses (relaxed: the
   * loops' wakeup orders the rest). */
  int closing;
  int running;
  int port;
  int32_t max_body;
  int32_t max_message;
  int ws_deflate_enabled;
  /* The idle timeout in uSockets' clocks (idle_limit): idle_secs for its
   * 4-second ticks, or idle_mins for its minutes; both 0: none. */
  uint32_t idle_secs;
  uint32_t idle_mins;
  /* A WebSocket connection's idle timeout, in the same clocks
   * (Server.websocket_idle_timeout): when it passes with nothing
   * received the peer is pinged, and when it passes again the
   * connection is closed. */
  uint32_t ws_idle_secs;
  uint32_t ws_idle_mins;
  size_t ws_write_chunk; /* the most a WebSocket write hands the socket */
  /* The limits (Server's setters before serve; 0 is off):
   * head_ms, the time a request head may take from its first byte;
   * rate, the bytes per second a request body must arrive at and an
   * answer's queued tail must leave at, on average over each window of
   * grace_ms from when it began to wait. */
  uint32_t head_ms;
  uint32_t rate;
  uint32_t grace_ms;
  /* body_budget, the bytes all waiting request bodies may hold together
   * (their Content-Length), the rest answered 503; mem_ceiling, the
   * process's resident memory past which new requests are answered 503
   * (-1 until serve: then the container's limit's 90% or off), over_mem
   * the sweep's last reading; max_conns, the open connections, past
   * which the loop's longest idle one is closed (capped at serve by the
   * file-descriptor limit); shutdown_ms, how long close waits for the
   * connections it leaves to finish before it closes them. body_held
   * and conns are server-wide counts, changed atomically. */
  int64_t body_budget;
  int64_t mem_ceiling;
  int64_t max_conns;
  uint32_t shutdown_ms;
  /* How long a request answered later may wait for its answer
   * (Server.reply_timeout) before the server answers it 503. */
  uint32_t reply_ms;
  int over_mem;
  int64_t body_held;
  int64_t conns;
  AvantWsConn *ws_all;
  /* The program's timers (Server.every), run on loops[0] while serving
   * through timer_dispatch: their list, and the one timer of the first
   * loop they share (made with the loop, armed one-shot to the earliest
   * deadline: timers_fire). */
  AvantHttpDispatch timer_dispatch;
  HttpTimer *timers;
  int ntimers;
  struct us_timer_t *ptimer;
  /* The server's number for Server.closer (never given twice) and its
   * link in the list of live servers, both under g_srv_mu. */
  int64_t closer_id;
  struct AvantHttpServer *next_live;
  /* The routes' methods and paths, in registration order, copied at
   * serve (avant_http_route_add): a request's route is found here, on its
   * borrowed bytes, before anything is allocated for it. */
  struct HttpRouteKey *routes;
  int nroutes;
  int routes_cap;
  char *unix_path;
};

typedef struct HttpRouteKey {
  char *method;
  size_t method_len;
  char *path;
  size_t path_len;
} HttpRouteKey;

/* The live servers, so a closer (a bare number that crosses to any
 * task) finds its server, or nothing once serve has torn it down. */
static pthread_mutex_t g_srv_mu = PTHREAD_MUTEX_INITIALIZER;
static AvantHttpServer *g_srv_live;
static int64_t g_srv_next_id;

static void srv_live_add(AvantHttpServer *srv) {
  pthread_mutex_lock(&g_srv_mu);
  srv->closer_id = ++g_srv_next_id;
  srv->next_live = g_srv_live;
  g_srv_live = srv;
  pthread_mutex_unlock(&g_srv_mu);
}

static void srv_live_remove(AvantHttpServer *srv) {
  AvantHttpServer **link;
  pthread_mutex_lock(&g_srv_mu);
  for (link = &g_srv_live; *link; link = &(*link)->next_live) {
    if (*link == srv) {
      *link = srv->next_live;
      break;
    }
  }
  pthread_mutex_unlock(&g_srv_mu);
}

/* conn comes first: a Conn's address is its node's. peer is the peer's
 * address as accept gave it, kept for Request.peer: copied at open and
 * into each request's packed headers. */
typedef struct ConnNode {
  Conn conn;
  struct us_socket_t *sock;
  struct ConnNode *next;
  struct ConnNode *wprev;
  struct ConnNode *wnext;
  int watched;
  /* peer[0] is the address's length (4 or 16, 0 for none), then its
   * bytes (an IPv4-mapped IPv6 address kept as its IPv4 four). */
  unsigned char peer[17];
} ConnNode;

#define HTTP_HEAD_TIMEOUT_MS 10000
#define HTTP_MIN_RATE 240
#define HTTP_RATE_GRACE_MS 5000
#define HTTP_BODY_BUDGET (256LL * 1024 * 1024)
#define HTTP_MAX_CONNS 10000
#define HTTP_SHUTDOWN_MS 30000
#define HTTP_REPLY_MS 30000
/* A connection's buffer past this is given back once it is empty: a
 * large body left every connection that ever received one holding its
 * size for good. */
#define HTTP_BUF_KEEP 65536

/* A coarse monotonic clock in milliseconds (the vDSO's, a few ms of
 * resolution): read only when a deadline starts and by the sweep. */
static int64_t http_now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC_COARSE, &ts);
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000 + 1;
}

/* An HTTP connection is closed when nothing has happened on it for
 * idle_timeout milliseconds (Server.idle_timeout, 30000 by default): no
 * request bytes received and no queued answer bytes sent. uSockets
 * counts timeouts in ticks of 4 seconds (up to 239), and its long
 * timeouts in minutes: idle_limit gives the setting in those clocks so
 * that the close comes no earlier than the setting and less than 8 s
 * after it (or, past 952 s, less than 2 minutes after it). It used to be
 * a fixed 30 s that closed 28 to 32 s after the last activity, set only
 * by an internal variable of the suite. */
#define HTTP_IDLE_TIMEOUT_MS 30000
#define HTTP_IDLE_MAX_MS 14280000

static void idle_limit(uint32_t ms, uint32_t *secs, uint32_t *mins) {
  uint32_t ticks;
  *secs = 0;
  *mins = 0;
  if (ms == 0) {
    return;
  }
  ticks = (ms + 3999) / 4000 + 1;
  if (ticks <= 239) {
    *secs = ticks * 4;
  } else {
    *mins = (ms + 59999) / 60000 + 1;
  }
}

/* Starts a connection's idle clock again (0 and 0: none). */
static void idle_arm(struct us_socket_t *s, uint32_t secs, uint32_t mins) {
  if (__builtin_expect(mins != 0, 0)) {
    us_socket_long_timeout(0, s, mins);
  } else {
    us_socket_timeout(0, s, secs);
  }
}

/* The kernel's struct tcp_info from its start to tcpi_bytes_acked, as the
 * kernel lays it out (eight one-byte fields, twenty-four 32-bit ones, the
 * two pacing rates, then bytes_acked at offset 120; the layout is the
 * kernel's interface and only grows at its end). The C library's struct
 * tcp_info declares bytes_acked only from glibc 2.40, so a runtime that
 * named that field did not build against an older one (Ubuntu 24.04, the
 * fuzzing images); this prefix of the runtime's own reads it on any. */
struct conn_tcp_info {
  uint8_t head[8];
  uint32_t words[24];
  uint64_t pacing_rate;
  uint64_t max_pacing_rate;
  uint64_t bytes_acked;
};
_Static_assert(offsetof(struct conn_tcp_info, bytes_acked) == 120,
               "tcp_info's bytes_acked is at offset 120 in the kernel's layout");

/* The kernel's count of the bytes the peer has acknowledged on S
 * (TCP_INFO's bytes_acked, which only grows): 1 and *out, or 0 when it
 * cannot be read (not a TCP socket, or a kernel whose tcp_info ends
 * before the field: the length it returns says how much it filled). */
static int conn_acked(struct us_socket_t *s, uint64_t *out) {
  int fd = (int)(intptr_t)us_socket_get_native_handle(0, s);
  struct conn_tcp_info ti;
  socklen_t len = (socklen_t)sizeof(ti);
  memset(&ti, 0, sizeof(ti));
  if (getsockopt(fd, IPPROTO_TCP, TCP_INFO, &ti, &len) != 0 ||
      (size_t)len < offsetof(struct conn_tcp_info, bytes_acked) + sizeof(ti.bytes_acked)) {
    return 0;
  }
  *out = ti.bytes_acked;
  return 1;
}

/* An HTTP connection's idle clock after the server handed the kernel
 * answer bytes (the answer written, or its queued tail moving): the
 * kernel may hold them (up to its send buffer, 8 MiB here) for a client
 * that takes them slowly, so the client is idle only once it has taken
 * none for the idle timeout. The clock ticks at every uSockets tick
 * (4 s), each tick a reading of the bytes the client has acknowledged
 * (conn_idle_reading), so the reading that decides at the timeout was
 * taken a tick before it. The request path pays two stores and the
 * arm. */
static void conn_read_arm(Conn *conn, struct us_socket_t *s) {
  AvantHttpServer *srv = conn->srv;
  if (__builtin_expect(srv->idle_secs == 0, 0)) {
    if (srv->idle_mins == 0) {
      conn->kread = 0;
      us_socket_timeout(0, s, 0);
      return;
    }
    us_socket_long_timeout(0, s, 0);
  }
  conn->kread = 1;
  conn->kticks = 0;
  us_socket_timeout(0, s, 4);
}

/* A write hands the socket at most 1 GiB at a time (the server's
 * WebSocket messages, its HTTP answers, the client's request and the
 * WebSocket client's frames):
 * uSockets takes an int length. AVANT_HTTP_WS_WRITE_CHUNK is an internal
 * variable for the suite, not a user setting: a server created, or a
 * client call or connection begun, while it holds a number of bytes from
 * 4096 to 1073741824 hands the socket at most that much, so
 * tests/cases/test_std_http_safety.av runs the paths a length of 1 GiB
 * or more takes with one of 1 MiB. It can only shrink the piece; any
 * other value is ignored. */
#define WS_WRITE_CHUNK 1073741824
static size_t http_ws_write_chunk(void) {
  size_t chunk = WS_WRITE_CHUNK;
  pthread_mutex_lock(&avant_env_mu);
  {
    const char *v = getenv("AVANT_HTTP_WS_WRITE_CHUNK");
    if (v && v[0] >= '0' && v[0] <= '9') {
      long n = strtol(v, NULL, 10);
      if (n >= 4096 && n <= WS_WRITE_CHUNK) {
        chunk = (size_t)n;
      }
    }
  }
  pthread_mutex_unlock(&avant_env_mu);
  return chunk;
}

static HttpLoop *loop_of_socket(struct us_socket_t *s) {
  struct us_socket_context_t *ctx = us_socket_context(0, s);
  return *(HttpLoop **)us_socket_context_ext(0, ctx);
}

/* The watch list: the connections of a loop with a deadline running
 * (Conn's head_at, body_at, out_at), which the loop's sweep reads. A
 * request that arrives whole and an answer the socket takes whole never
 * enter it, so the hot path pays only the test of the two clocks. */
static void conn_watch(Conn *conn, struct us_socket_t *s) {
  ConnNode *node = (ConnNode *)conn;
  HttpLoop *hl;
  if (node->watched) {
    return;
  }
  hl = loop_of_socket(s);
  node->watched = 1;
  node->wprev = NULL;
  node->wnext = hl->watch;
  if (hl->watch) {
    hl->watch->wprev = node;
  }
  hl->watch = node;
}

static void conn_unwatch(Conn *conn, struct us_socket_t *s) {
  ConnNode *node = (ConnNode *)conn;
  if (!node->watched) {
    return;
  }
  node->watched = 0;
  if (node->wprev) {
    node->wprev->wnext = node->wnext;
  } else {
    loop_of_socket(s)->watch = node->wnext;
  }
  if (node->wnext) {
    node->wnext->wprev = node->wprev;
  }
  node->wprev = NULL;
  node->wnext = NULL;
}

/* A request's deadlines end: it is complete, answered or refused; the
 * budget its body held is given back. */
static void conn_wait_end(Conn *conn, struct us_socket_t *s) {
  conn->head_at = 0;
  conn->body_at = 0;
  conn->body_total = 0;
  if (conn->budget) {
    __atomic_sub_fetch(&conn->srv->body_held, conn->budget, __ATOMIC_RELAXED);
    conn->budget = 0;
  }
  if (!conn->out_at) {
    conn_unwatch(conn, s);
  }
}

static const char *reason_phrase(int32_t status) {
  switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 303: return "See Other";
    case 304: return "Not Modified";
    case 307: return "Temporary Redirect";
    case 308: return "Permanent Redirect";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 409: return "Conflict";
    case 411: return "Length Required";
    case 413: return "Content Too Large";
    case 422: return "Unprocessable Content";
    case 426: return "Upgrade Required";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    default: return "Status";
  }
}

static size_t put_u32(char *dst, uint32_t v) {
  char tmp[10];
  size_t i = 0;
  size_t n = 0;
  if (v == 0) {
    dst[0] = '0';
    return 1;
  }
  while (v > 0) {
    tmp[i++] = (char)('0' + (v % 10));
    v /= 10;
  }
  while (i > 0) {
    dst[n++] = tmp[--i];
  }
  return n;
}

/* A length in decimal, all 64 bits of it: the
 * Content-Length was written through put_u32, so a body of 4 GiB or more
 * would have been announced as its length modulo 2^32; the String cap
 * (2^31 - 1 bytes) was all that kept it from happening. */
static size_t put_size(char *dst, size_t v) {
  char tmp[20];
  size_t i = 0;
  size_t n = 0;
  do {
    tmp[i++] = (char)('0' + (v % 10));
    v /= 10;
  } while (v > 0);
  while (i > 0) {
    dst[n++] = tmp[--i];
  }
  return n;
}

static size_t put_str(char *dst, const char *src, size_t len) {
  memcpy(dst, src, len);
  return len;
}

static int conn_out_pending(const Conn *conn) {
  return conn->out_len > conn->out_off;
}

static void conn_poll(struct us_socket_t *s, int events) {
  us_poll_change((struct us_poll_t *)s,
                 us_socket_context_loop(0, us_socket_context(0, s)), events);
}

/* Writes p[*off .. len) to the socket, in pieces of at most `piece`
 * bytes (1 GiB, or less under AVANT_HTTP_WS_WRITE_CHUNK: the socket
 * takes an int length), and advances *off by what the socket took.
 * Returns 1 when everything has gone and 0 when the socket took
 * only a part: us_socket_write has then asked for the socket's writable
 * event, and the caller's on_writable handler calls this again with the
 * same offset. The server's output queue (conn_flush), an answer past
 * the piece (conn_send), the client's request (fetch_send) and the
 * WebSocket client's handshake are sent
 * by it. */
static int sock_write_rest(struct us_socket_t *s, const char *p, size_t len,
                           size_t *off, size_t piece) {
  while (*off < len) {
    size_t rem = len - *off;
    int chunk = rem > piece ? (int)piece : (int)rem;
    int written = us_socket_write(0, s, p + *off, chunk, 0);
    if (written > 0) {
      *off += (size_t)written;
    }
    if (written < chunk) {
      return 0;
    }
  }
  return 1;
}

/* Appends n bytes to the output queue; 0 when memory ran out. */
static int conn_out_append(Conn *conn, const char *p, size_t n) {
  if (n == 0) {
    return 1;
  }
  if (conn->out_len + n > conn->out_cap) {
    size_t want = conn->out_cap ? conn->out_cap : 4096;
    char *next;
    while (want < conn->out_len + n) {
      want *= 2;
    }
    next = (char *)realloc(conn->out, want);
    if (!next) {
      return 0;
    }
    conn->out = next;
    conn->out_cap = want;
  }
  memcpy(conn->out + conn->out_len, p, n);
  conn->out_len += n;
  return 1;
}

/* Sends the two pieces of an answer in order (b may be NULL with bn 0).
 * With nothing queued they go to the socket in one vectored write, and
 * only what the socket did not take is copied into the queue; with a
 * tail already queued they are appended behind it, so bytes leave in
 * the order they were handed in. The pieces may be Avant heap memory:
 * nothing of them is kept past this call. While the queue holds
 * anything the socket is polled for writable only: the connection is
 * not read, so a client that does not read its answers is held back by
 * TCP instead of filling the server's memory. When the queue cannot
 * grow the connection is closed: the answer cannot be completed, and a
 * cut answer followed by another is worse than a closed connection. */
static inline __attribute__((always_inline)) void
conn_send_raw(Conn *conn, struct us_socket_t *s, const char *a, size_t an,
              const char *b, size_t bn) {
  size_t written = 0;
  if (us_socket_is_closed(0, s) || us_socket_is_shut_down(0, s)) {
    return;
  }
  if (!conn_out_pending(conn)) {
    size_t piece = conn->srv->ws_write_chunk;
    if (an + bn <= piece) {
      int w = us_socket_write2(0, s, a, (int)an, b, (int)bn);
      written = w > 0 ? (size_t)w : 0;
    } else {
      /* Past the piece (1 GiB) the two parts go one after the other, a
       * piece at a time: us_socket_write2 takes
       * int lengths and adds them in an int, so an answer of 2 GiB or
       * more overflowed inside the vendored code (undefined behaviour
       * that happened to work on this build). */
      size_t off = 0;
      if (sock_write_rest(s, a, an, &off, piece)) {
        size_t boff = 0;
        (void)sock_write_rest(s, b, bn, &boff, piece);
        written = an + boff;
      } else {
        written = off;
      }
    }
    if (written >= an + bn) {
      return;
    }
  }
  if (written < an) {
    if (!conn_out_append(conn, a + written, an - written) ||
        !conn_out_append(conn, b, bn)) {
      us_socket_close(0, s, 0, NULL);
      return;
    }
  } else if (!conn_out_append(conn, b + (written - an), bn - (written - an))) {
    us_socket_close(0, s, 0, NULL);
    return;
  }
  if (!conn->out_at) {
    /* The tail must leave at the minimum rate (loop_sweep). */
    conn->out_at = http_now_ms();
    conn->out_from = conn->out_off;
    conn->out_acked_ok = conn_acked(s, &conn->out_acked);
    conn_watch(conn, s);
  }
  conn_poll(s, LIBUS_SOCKET_WRITABLE);
}

/* The most a batch of pipelined answers gathers before it is written:
 * a large answer goes out by itself rather than be copied. */
#define HTTP_CORK_MAX 65536

/* The batch buffer, one per loop thread: a connection's answers are
 * gathered and written within its conn_process, which no other
 * connection's processing interrupts on that thread, so the loop's
 * connections share it (one per connection held about 4 KiB each for the
 * connection's life: 3.5 MB more at 900 pipelining connections).
 * t_cork_owner is the connection whose bytes are in it. */
static __thread char *t_cork;
static __thread size_t t_cork_cap;
static __thread Conn *t_cork_owner;

static void ws_cork_release(void);

/* A loop thread's batch buffers are given back when its loop ends. */
static void cork_release(void) {
  free(t_cork);
  t_cork = NULL;
  t_cork_cap = 0;
  t_cork_owner = NULL;
  ws_cork_release();
}


/* Writes the gathered answers, in one write (conn_send_raw queues what
 * the socket does not take). */
static __attribute__((noinline)) void conn_uncork(Conn *conn, struct us_socket_t *s) {
  size_t n = conn->cork_len;
  if (n == 0) {
    return;
  }
  conn->cork_len = 0;
  conn_send_raw(conn, s, t_cork, n, NULL, 0);
}

/* Appends n bytes to the batch; 0 when it would pass HTTP_CORK_MAX,
 * memory ran out, or another connection's batch is in the buffer (not
 * expected: the answer is then written alone). */
static int cork_append(Conn *conn, const char *p, size_t n) {
  if (conn->cork_len == 0) {
    if (t_cork_owner && t_cork_owner != conn && t_cork_owner->cork_len) {
      return 0;
    }
    t_cork_owner = conn;
  } else if (t_cork_owner != conn) {
    return 0;
  }
  if (conn->cork_len + n > t_cork_cap) {
    size_t want = t_cork_cap ? t_cork_cap : 4096;
    char *next;
    while (want < conn->cork_len + n) {
      want *= 2;
    }
    next = (char *)realloc(t_cork, want);
    if (!next) {
      return 0;
    }
    t_cork = next;
    t_cork_cap = want;
  }
  if (n > 0) {
    memcpy(t_cork + conn->cork_len, p, n);
  }
  conn->cork_len += n;
  return 1;
}

/* Sends the two pieces of an answer. Under pipelining (conn->corking,
 * set by conn_process while a later request waits in the buffer, or a
 * batch has begun) they are gathered, and the batch is written once:
 * one write per answer was one system call per request, where the
 * fastest servers make one per batch. A piece that would pass
 * HTTP_CORK_MAX first sends the batch, then goes as it would alone, so
 * order is kept. */
static __attribute__((noinline)) void conn_send_batched(Conn *conn, struct us_socket_t *s,
                                                        const char *a, size_t an,
                                                        const char *b, size_t bn) {
  if (conn->corking) {
    size_t before = conn->cork_len;
    if (conn->cork_len + an + bn <= HTTP_CORK_MAX && cork_append(conn, a, an) &&
        cork_append(conn, b, bn)) {
      return;
    }
    conn->cork_len = before;
  }
  conn_uncork(conn, s);
  conn_send_raw(conn, s, a, an, b, bn);
}

static void conn_send(Conn *conn, struct us_socket_t *s, const char *a,
                      size_t an, const char *b, size_t bn) {
  if (__builtin_expect(conn->corking | (conn->cork_len != 0), 0)) {
    conn_send_batched(conn, s, a, an, b, bn);
    return;
  }
  conn_send_raw(conn, s, a, an, b, bn);
}

/* The answer is complete and the connection ends after it: shut down
 * now, or when the queued tail has been sent. */
static void conn_finish(Conn *conn, struct us_socket_t *s) {
  conn_uncork(conn, s);
  conn->answered = 1;
  if (conn_out_pending(conn)) {
    conn->close_after_flush = 1;
  } else {
    us_socket_shutdown(0, s);
  }
}

/* conn_header is "close", "keep-alive", or NULL to omit the header.
 * The prefix is assembled by hand: a hello-world response costs two
 * snprintf calls per request otherwise, which profiling put at about
 * a seventh of the loop thread's user time. */
/* BODY is BODY_LEN bytes: the program's Bytes (its header's length) or
 * a C text of the runtime's own (a reason phrase, its strlen). CTYPE is
 * the response's one Content-Type value (NULL or empty: none), written
 * before HEAD's lines. */
static void write_response(Conn *conn, struct us_socket_t *s, int32_t status,
                           const char *ctype, size_t ctype_len,
                           const char *head, const char *body, size_t body_len,
                           const char *conn_header, int is_head) {
  size_t head_len = (head && head[0]) ? strlen(head) : 0;
  char prefix[4096];
  size_t n = 0;
  if (__builtin_expect(status == 200, 1)) {
    n += put_str(prefix, "HTTP/1.1 200 OK\r\n", 17);
  } else {
    const char *reason = reason_phrase(status);
    n += put_str(prefix + n, "HTTP/1.1 ", 9);
    n += put_u32(prefix + n, (uint32_t)status);
    prefix[n++] = ' ';
    n += put_str(prefix + n, reason, strlen(reason));
    n += put_str(prefix + n, "\r\n", 2);
  }
  if (ctype_len > 0) {
    if (n + ctype_len + head_len + 80 >= sizeof(prefix)) {
      n = sizeof(prefix);
    } else {
      n += put_str(prefix + n, "Content-Type: ", 14);
      n += put_str(prefix + n, ctype, ctype_len);
      n += put_str(prefix + n, "\r\n", 2);
    }
  }
  if (head_len > 0 && n < sizeof(prefix)) {
    if (n + head_len + 64 >= sizeof(prefix)) {
      /* Oversized head block: fall back to separate writes below. */
      n = sizeof(prefix);
    } else {
      n += put_str(prefix + n, head, head_len);
    }
  }
  int no_body = (status == 204 || status == 304);
  size_t wire_body_len = (no_body || is_head) ? 0 : body_len;
  const char *wire_body = wire_body_len ? body : NULL;
  if (no_body) {
    body_len = 0;
  }
  if (n < sizeof(prefix)) {
    if (!no_body) {
      n += put_str(prefix + n, "Content-Length: ", 16);
      n += put_size(prefix + n, body_len);
      n += put_str(prefix + n, "\r\n", 2);
    }
    if (conn_header) {
      n += put_str(prefix + n, "Connection: ", 12);
      n += put_str(prefix + n, conn_header, strlen(conn_header));
      n += put_str(prefix + n, "\r\n", 2);
    }
    n += put_str(prefix + n, "\r\n", 2);
  }
  if (n < 0) {
    return;
  }
  if ((size_t)n >= sizeof(prefix)) {
    /* Head alone is bounded by the header caps the Avant side builds;
     * fall back to separate writes for an oversized head block. */
    char line[256];
    int m = snprintf(line, sizeof(line), "HTTP/1.1 %d %s\r\n", (int)status,
                     reason_phrase(status));
    if (ctype_len > 0) {
      conn_send(conn, s, line, (size_t)m, "Content-Type: ", 14);
      conn_send(conn, s, ctype, ctype_len, "\r\n", 2);
      m = 0;
    }
    conn_send(conn, s, line, (size_t)m, head, head_len);
    if (no_body) {
      if (conn_header) {
        m = snprintf(line, sizeof(line), "Connection: %s\r\n\r\n", conn_header);
      } else {
        m = snprintf(line, sizeof(line), "\r\n");
      }
    } else if (conn_header) {
      m = snprintf(line, sizeof(line),
                   "Content-Length: %zu\r\nConnection: %s\r\n\r\n", body_len,
                   conn_header);
    } else {
      m = snprintf(line, sizeof(line), "Content-Length: %zu\r\n\r\n", body_len);
    }
    conn_send(conn, s, line, (size_t)m, wire_body, wire_body_len);
    return;
  }
  conn_send(conn, s, prefix, n, wire_body, wire_body_len);
}

static void send_error(Conn *conn, struct us_socket_t *s, int32_t status) {
  const char *phrase = reason_phrase(status);
  conn_wait_end(conn, s);
  write_response(conn, s, status, NULL, 0, "Content-Type: text/plain\r\n", phrase,
                 strlen(phrase), "close", 0);
  conn_finish(conn, s);
}

/* A parsed request, valid only for the dispatch call. Pointers borrow
 * the connection buffer; the Avant side copies what it keeps. */
typedef struct AvantHttpReq {
  AvantHttpServer *srv;
  Conn *conn;
  struct us_socket_t *sock;
  const char *method;
  size_t method_len;
  const char *target;
  size_t target_len;
  struct phr_header headers[HTTP_MAX_HEADERS];
  size_t num_headers;
  const char *body;
  size_t body_len;
  int keep_alive;
  int minor_version;
  int is_ws;
  int upgraded;
  int responded;
  char ws_key[128];
  AvantWsConn *ws_conn;
  /* The dispatch's number on its thread (std.http's Request.seq): a
   * reply is taken only by the handler of the request that runs now. */
  int64_t seq;
  struct HttpReply *reply; /* req.reply took one */
  int later;               /* the handler returned Response.later() */
  const char *base;        /* the request's first byte (its method) */
  int batch_first;         /* the first request of its batch */
} AvantHttpReq;

/* A request answered later: the reply a task sends (HttpReply.send) is
 * held here until the connection's loop writes it. Every reply is in
 * g_replies under g_reply_mu, found by its id (a number never given
 * twice, which crosses to any task); the loop thread owns node and the
 * connection, and the connection's close removes its reply, so a send
 * after that finds nothing. */
typedef struct HttpReply {
  int64_t id;
  HttpLoop *loop;
  ConnNode *node;
  int keep_alive;
  int minor_version;
  int is_head;
  int later;
  int ready;
  int64_t deadline;
  int32_t status;
  char *ctype;
  size_t ctype_len;
  char *head;
  char *body;
  size_t body_len;
  struct HttpReply *next;
} HttpReply;

static pthread_mutex_t g_reply_mu = PTHREAD_MUTEX_INITIALIZER;
static HttpReply *g_replies;
static int64_t g_reply_next;
/* The request whose handler runs on this thread (its dispatch), and the
 * thread's count of dispatches (AvantHttpReq.seq). */
static __thread AvantHttpReq *t_dispatch;
static __thread int64_t t_dispatch_seq;
/* Each loop thread's dispatches are numbered from its own base (a
 * thread's first dispatch takes the next of g_seq_base, shifted past
 * any count one thread reaches), so a request's seq names one dispatch
 * of the whole process: a request kept by a task that runs on another
 * thread never matches that thread's own dispatch. */
static atomic_int_fast64_t g_seq_base;
/* The header set of the request whose handler runs now (t_dispatch),
 * built at its first read and kept for the next one: a runtime root of
 * this thread, cleared when the dispatch ends. */
static __thread char *t_dispatch_hs;
static __thread int t_dispatch_hs_rooted;

char *avant_http_req_method(void *reqp) {
  AvantHttpReq *req = (AvantHttpReq *)reqp;
  return make_string(req->method, req->method_len);
}

char *avant_http_req_target(void *reqp) {
  AvantHttpReq *req = (AvantHttpReq *)reqp;
  return make_string(req->target, req->target_len);
}

/* The target's path: its bytes before the first '?'. */
static size_t req_path_len(const AvantHttpReq *req) {
  const char *q = (const char *)memchr(req->target, '?', req->target_len);
  return q ? (size_t)(q - req->target) : req->target_len;
}

char *avant_http_req_path(void *reqp) {
  AvantHttpReq *req = (AvantHttpReq *)reqp;
  return make_string(req->target, req_path_len(req));
}

/* The query, without its '?' (status 1, "", when the target has none). */
char *avant_http_req_query(void *reqp) {
  AvantHttpReq *req = (AvantHttpReq *)reqp;
  size_t pl = req_path_len(req);
  set_status(0);
  if (pl == req->target_len) {
    set_status(1);
    return avant_str_empty();
  }
  return make_string(req->target + pl + 1, req->target_len - pl - 1);
}

/* Server.serve gives the route table (method, path) in its order. */
void avant_http_route_add(void *srvp, const char *method, const char *path) {
  AvantHttpServer *srv = (AvantHttpServer *)srvp;
  HttpRouteKey *k;
  if (!srv) {
    return;
  }
  if (srv->nroutes == srv->routes_cap) {
    int cap = srv->routes_cap ? srv->routes_cap * 2 : 16;
    HttpRouteKey *next = (HttpRouteKey *)realloc(srv->routes, (size_t)cap * sizeof(HttpRouteKey));
    if (!next) {
      avant_trap_text("out of memory registering a route");
    }
    srv->routes = next;
    srv->routes_cap = cap;
  }
  k = &srv->routes[srv->nroutes];
  k->method_len = avant_str_n(method);
  k->path_len = avant_str_n(path);
  k->method = (char *)malloc(k->method_len + 1);
  k->path = (char *)malloc(k->path_len + 1);
  if (!k->method || !k->path) {
    avant_trap_text("out of memory registering a route");
  }
  memcpy(k->method, method, k->method_len + 1);
  memcpy(k->path, path, k->path_len + 1);
  srv->nroutes++;
}

/* The first call of every dispatch: the request's route, on its borrowed
 * method and path, as std.http's route walk read them (the first route
 * registered with that method and that path), and what else the
 * dispatch must know, in one word: (route + 1) << 2, 2 for a WebSocket
 * handshake, 1 when the target has a query (route + 1 is 0 for none).
 * The first request of a batch is the heap-goal boundary: this frame
 * holds no Avant heap pointer yet, so the collection it may run strands
 * nothing; without it the request path, which never waits, would
 * not collect for the heap's goal. */
avant_int avant_http_req_route(void *reqp) {
  AvantHttpReq *req = (AvantHttpReq *)reqp;
  AvantHttpServer *srv = req->srv;
  size_t pl;
  avant_int found = 0;
  int i;
  if (req->batch_first) {
    avant_gc_heap_goal_collect();
  }
  pl = req_path_len(req);
  for (i = 0; i < srv->nroutes; i++) {
    const HttpRouteKey *k = &srv->routes[i];
    if (k->path_len == pl && k->method_len == req->method_len &&
        memcmp(k->path, req->target, pl) == 0 &&
        memcmp(k->method, req->method, req->method_len) == 0) {
      found = (avant_int)(i + 1);
      break;
    }
  }
  return (found << 2) | (req->is_ws ? 2 : 0) | (pl != req->target_len ? 1 : 0);
}

char *avant_http_req_body(void *reqp) {
  AvantHttpReq *req = (AvantHttpReq *)reqp;
  if (req->body_len == 0) {
    return avant_str_empty();
  }
  return make_bytes(req->body, req->body_len);
}

char *avant_http_req_headers(void *reqp) {
  AvantHttpReq *req = (AvantHttpReq *)reqp;
  /* The raw block is the request's bytes from its first through its last
   * header line; offsets recorded by the parser stay valid. */
  size_t raw_len = 0;
  if (req->num_headers > 0) {
    struct phr_header *last = &req->headers[req->num_headers - 1];
    raw_len = (size_t)((last->value + last->value_len) - req->base);
  }
  return build_packed_headers(req->headers, req->num_headers, req->base,
                              raw_len, ((ConnNode *)req->conn)->peer);
}

/* Request.headers() of a received request (its seq): the header set
 * of the request whose handler runs now on this thread, built from the
 * connection's buffer at its first read and the same set after; ""
 * (no header set has fewer than 4 bytes) when that request's handler no
 * longer runs here, since its bytes in the connection's buffer are
 * reused for the next requests (std.http raises the trap, naming the
 * program's call). */
/* gc-lint: holds nothing (the request is C memory on the dispatch's
 * stack; the set built is stored in a runtime root after the one
 * allocating call, and nothing is held across it). */
char *avant_http_req_headers_now(avant_int seq) {
  AvantHttpReq *req = t_dispatch;
  if (!req || req->seq != seq) {
    return avant_str_empty();
  }
  if (!t_dispatch_hs) {
    char *hs = avant_http_req_headers(req);
    if (!t_dispatch_hs_rooted) {
      t_dispatch_hs_rooted = 1;
      avant_gc_add_root((void **)&t_dispatch_hs);
    }
    t_dispatch_hs = hs;
  }
  return t_dispatch_hs;
}

/* Direct single-header lookup on the active dispatch without packing all
 * request headers into a GC Bytes blob. Sets status 0 on match, 1 when absent,
 * and 2 when the handler has already returned (caller raises the standard trap). */
/* gc-lint: holds nothing (t_dispatch->headers points into the C connection
 * buffer; name is not read after make_string). */
char *avant_http_req_header_now(avant_int seq, const char *name) {
  AvantHttpReq *req = t_dispatch;
  size_t name_len;
  size_t i;
  set_status(0);
  if (!req || req->seq != seq) {
    set_status(2);
    return avant_str_empty();
  }
  name_len = avant_str_n(name);
  for (i = 0; i < req->num_headers; i++) {
    if (ascii_ieq(req->headers[i].name, req->headers[i].name_len, name, name_len)) {
      return make_string(req->headers[i].value, req->headers[i].value_len);
    }
  }
  set_status(1);
  return avant_str_empty();
}

/* The text of a received request's peer (the address after its packed
 * headers, PACKED_PEER): dotted IPv4, RFC 5952 IPv6, "" for none (a
 * request built in memory). */
char *avant_http_headers_peer(const char *data) {
  size_t n = avant_str_n(data);
  const unsigned char *p;
  char text[INET6_ADDRSTRLEN];
  if (!data || n < 4 + 17 || !(((const uint32_t *)(const void *)data)[0] & PACKED_PEER)) {
    return avant_str_empty();
  }
  p = (const unsigned char *)data + n - 17;
  if ((p[0] != 4 && p[0] != 16) ||
      !avant_inet_ntop(p[0] == 4 ? AF_INET : AF_INET6, p + 1, text, sizeof text)) {
    return avant_str_empty();
  }
  return make_string(text, strlen(text));
}

/* A handler's status outside 200-599:
 * written as it came, 99999 or -1 gave a status line no client can read
 * (RFC 9110 15: a status code is three digits, its first 1 to 5), and a
 * 1xx is an interim answer (15.2), which a client reads past to wait for
 * the final one that never comes. The program's error, a trap of the
 * language before any byte of the answer is written (in a handler: the
 * request is answered 500). The WebSocket upgrade's 101 is the server's
 * own. */
__attribute__((noreturn, cold)) static void http_status_trap(avant_int status) {
  char msg[160];
  snprintf(msg, sizeof msg,
           "a response's status %lld is not 200 to 599: a handler gives the final answer, never an interim 1xx (RFC 9110)",
           (long long)status);
  avant_trap_text(msg);
}

void avant_http_req_respond(void *reqp, avant_int status, const char *ctype,
                            const char *head, const char *body) {
  AvantHttpReq *req = (AvantHttpReq *)reqp;
  const char *conn_header = NULL;
  if (__builtin_expect(status < 200 || status > 599, 0)) {
    http_status_trap(status);
  }
  req->responded = 1;
  /* The head and body pointers name Avant heap objects held only in
   * C registers here; nothing below is a safepoint (no allocation, no
   * native wait), so no collection runs on any thread while the response
   * is written (the safepoint handshake; before it a no-GC region kept
   * another loop thread's collection off). */
  if (!req->keep_alive) {
    conn_header = "close";
  } else if (req->minor_version == 0) {
    conn_header = "keep-alive";
  }
  int is_head = (req->method_len == 4 && memcmp(req->method, "HEAD", 4) == 0);
  write_response(req->conn, req->sock, (int32_t)status, ctype,
                 avant_str_n(ctype), head, body, avant_str_n(body), conn_header, is_head);
}

/* ---- answering later (req.reply, Response.later, HttpReply.send) ---- */

avant_int avant_http_req_seq(void *reqp) {
  return ((AvantHttpReq *)reqp)->seq;
}

/* req.reply(): the reply of the request whose handler runs now on this
 * thread (its seq), made on the first call; -1 when no handler of that
 * request runs here, -2 for a WebSocket upgrade's request (std.http
 * raises the trap, naming the program's call). */
avant_int avant_http_req_reply(avant_int seq) {
  AvantHttpReq *req = t_dispatch;
  HttpReply *r;
  if (!req || seq == 0 || req->seq != seq) {
    return -1;
  }
  if (req->is_ws) {
    return -2;
  }
  if (req->reply) {
    return req->reply->id;
  }
  r = (HttpReply *)calloc(1, sizeof(HttpReply));
  if (!r) {
    avant_trap_text("out of memory taking a reply");
  }
  r->loop = loop_of_socket(req->sock);
  r->node = (ConnNode *)req->conn;
  r->keep_alive = req->keep_alive;
  r->minor_version = req->minor_version;
  r->is_head = (req->method_len == 4 && memcmp(req->method, "HEAD", 4) == 0);
  r->deadline = http_now_ms() + (int64_t)req->srv->reply_ms;
  pthread_mutex_lock(&g_reply_mu);
  r->id = ++g_reply_next;
  r->next = g_replies;
  /* Stored atomically: a loop's sweep reads the list's head with no lock
   * (an atomic load, a hint that skips an empty list); a plain store
   * beside it is a data race by C's rules. */
  __atomic_store_n(&g_replies, r, __ATOMIC_RELAXED);
  pthread_mutex_unlock(&g_reply_mu);
  req->reply = r;
  return r->id;
}

/* The handler returned Response.later(): its reply answers. */
void avant_http_req_later(void *reqp) {
  AvantHttpReq *req = (AvantHttpReq *)reqp;
  if (!req->reply) {
    avant_trap_text("http.Response.later() from a handler that took no reply: call req.reply() first and hand it to the task that answers");
  }
  req->responded = 1;
  req->later = 1;
}

/* Unlinks r from g_replies (under g_reply_mu) and frees it. */
static void reply_free_locked(HttpReply *r) {
  HttpReply **link;
  for (link = &g_replies; *link; link = &(*link)->next) {
    if (*link == r) {
      __atomic_store_n(link, r->next, __ATOMIC_RELAXED);
      break;
    }
  }
  free(r->ctype);
  free(r->head);
  free(r->body);
  free(r);
}

static void reply_drop(HttpReply *r) {
  pthread_mutex_lock(&g_reply_mu);
  reply_free_locked(r);
  pthread_mutex_unlock(&g_reply_mu);
}

static char *reply_copy(const char *p, size_t n) {
  char *out = (char *)malloc(n + 1);
  if (!out) {
    avant_trap_text("out of memory holding a reply");
  }
  if (n > 0) {
    memcpy(out, p, n);
  }
  out[n] = 0;
  return out;
}

/* HttpReply.send, from any thread: 1 the answer is held and the
 * connection's loop woken to write it, 0 the reply has nothing left to
 * answer (an answer is held or written already, the server's 503 at its
 * reply_timeout among them, or the connection closed). The answer is
 * copied into C memory before the lock (the pieces are Avant heap
 * objects held in registers; nothing here is a safepoint). */
avant_int avant_http_reply_send(avant_int id, avant_int status, const char *ctype,
                                const char *head, const char *body) {
  HttpReply *r;
  char *c, *h, *b;
  size_t cn, bn;
  if (status < 200 || status > 599) {
    http_status_trap(status);
  }
  cn = avant_str_n(ctype);
  bn = avant_str_n(body);
  c = reply_copy(ctype, cn);
  h = reply_copy(head, avant_str_n(head));
  b = reply_copy(body, bn);
  pthread_mutex_lock(&g_reply_mu);
  for (r = g_replies; r; r = r->next) {
    if (r->id == id) {
      break;
    }
  }
  if (!r || r->ready) {
    pthread_mutex_unlock(&g_reply_mu);
    free(c);
    free(h);
    free(b);
    return 0;
  }
  r->status = (int32_t)status;
  r->ctype = c;
  r->ctype_len = cn;
  r->head = h;
  r->body = b;
  r->body_len = bn;
  r->ready = 1;
  if (r->later && r->loop->loop) {
    us_wakeup_loop(r->loop->loop);
  }
  pthread_mutex_unlock(&g_reply_mu);
  return 1;
}

static void reply_deliver(Conn *conn, struct us_socket_t *s);

/* A Content-Length value: 1 with the length in *out, 0 when it is not a
 * number (empty, or a byte other than a digit), 2 when it is a number
 * past 2^31-1 (valid, larger than any body either side takes; *out not
 * set). */
static int parse_content_length(const char *p, size_t n, long *out) {
  long v = 0;
  size_t i;
  int over = 0;
  if (n == 0) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    if (p[i] < '0' || p[i] > '9') {
      return 0;
    }
    if (!over) {
      v = v * 10 + (p[i] - '0');
      over = v > 2147483647L;
    }
  }
  if (over) {
    return 2;
  }
  *out = v;
  return 1;
}

/* Whether a value byte is optional whitespace inside a field read from a
 * response: a space or a tab, or the line end of a folded line that
 * headers_unfold joined into the value (RFC 9112 5.2 reads it as spaces). */
static int resp_ows(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* A response's folded lines joined to the field each continues (obs-fold:
 * a line that begins with a space or a tab; the parser gives it as a
 * line with no name, its value with its leading whitespace). RFC 9112 5.2
 * has a user agent replace each fold with spaces before it reads the
 * value: the field's value now runs from its own first byte to the
 * continuation's last, the line end between them read as spaces
 * (resp_ows; packed_fold_spaces in the program's copy). The client
 * packed a continuation as a header of its own, named "", with its name's
 * offset taken from a NULL pointer. A continuation of only whitespace adds
 * nothing. Returns whether any line was joined. */
static int headers_unfold(struct phr_header *h, size_t *count) {
  size_t i;
  size_t out = 0;
  int folded = 0;
  for (i = 0; i < *count; i++) {
    const char *v;
    size_t vl;
    struct phr_header *f;
    if (h[i].name) {
      h[out++] = h[i];
      continue;
    }
    folded = 1;
    if (out == 0) {
      /* The parser never gives the first line without a name. */
      continue;
    }
    v = h[i].value;
    vl = h[i].value_len;
    while (vl > 0 && (*v == ' ' || *v == '\t')) {
      v++;
      vl--;
    }
    if (vl == 0) {
      continue;
    }
    f = &h[out - 1];
    if (f->value_len == 0) {
      f->value = v;
      f->value_len = vl;
    } else {
      f->value_len = (size_t)(v + vl - f->value);
    }
  }
  *count = out;
  return folded;
}

/* Whether a response's Transfer-Encoding ends in chunked: 1 when its last
 * coding is chunked, 0 when it has the field and the last coding is
 * another (or there is none: an empty value), -1 when it has no such
 * field. The codings are one list over every Transfer-Encoding line in
 * order, their folded continuations included (RFC 9110 5.3, RFC 9112
 * 5.2), each a token compared without case, its parameters after ';' not
 * part of its name. RFC 9112 6.3: a response whose last coding is not
 * chunked is read until the connection closes. The client looked for
 * "chunked" anywhere in the first line, so "xchunked" and "chunked, gzip"
 * read as a chunked body where a peer that reads the list by its tokens
 * ends the body elsewhere. */
static int resp_te_chunked(struct phr_header *headers, size_t count) {
  size_t i;
  int seen = 0;
  int in_te = 0;
  int last_chunked = 0;
  for (i = 0; i < count; i++) {
    const char *v = headers[i].value;
    size_t vl = headers[i].value_len;
    size_t k = 0;
    if (headers[i].name) {
      in_te = ascii_ieq(headers[i].name, headers[i].name_len, "Transfer-Encoding", 17);
    }
    if (!in_te) {
      continue;
    }
    seen = 1;
    while (k < vl) {
      size_t start, end;
      while (k < vl && (resp_ows(v[k]) || v[k] == ',')) {
        k++;
      }
      if (k == vl) {
        break;
      }
      start = k;
      while (k < vl && v[k] != ',' && v[k] != ';') {
        k++;
      }
      end = k;
      while (end > start && resp_ows(v[end - 1])) {
        end--;
      }
      last_chunked = ascii_ieq(v + start, end - start, "chunked", 7);
      while (k < vl && v[k] != ',') {
        k++;
      }
    }
  }
  return seen ? last_chunked : -1;
}

/* A received response's Content-Length: 0
 * when it has none, 1 with its value in *out, -1 when its framing is
 * invalid: more than one Content-Length line (identical or not), a list
 * in one line, one continued on a folded line, or a value that is not a
 * number. The client read the first line only, so a response with two
 * values was read by one of them where a proxy may read the other (RFC
 * 9112 6.3: the user agent closes the connection and discards such a
 * response). The rule is the server's for requests. */
static int resp_content_length(struct phr_header *headers, size_t count,
                               long *out) {
  size_t i;
  int seen = 0;
  for (i = 0; i < count; i++) {
    long one = 0;
    if (!headers[i].name ||
        !ascii_ieq(headers[i].name, headers[i].name_len, "Content-Length", 14)) {
      continue;
    }
    if (seen || (i + 1 < count && !headers[i + 1].name) ||
        parse_content_length(headers[i].value, headers[i].value_len, &one) != 1) {
      return -1;
    }
    *out = one;
    seen = 1;
  }
  return seen;
}

