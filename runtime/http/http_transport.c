/* Lean Linux epoll transport for std.http and WebSockets.
 *
 * Replaces vendored uSockets with the exact cleartext event-loop, timer,
 * wakeup, listener, and stream-socket surface that runtime/http/ uses.
 * Compiled inside runtime/avant_http.c as a single translation unit so
 * hot-path helpers inline with zero cross-TU overhead and tests/fuzz/http/
 * seam.c shares the exact same definitions.
 */
#ifndef AVANT_HTTP_TRANSPORT_C
#define AVANT_HTTP_TRANSPORT_C

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <unistd.h>

#define LIBUS_USE_EPOLL 1
#define LIBUS_SOCKET_DESCRIPTOR int
#define LIBUS_SOCKET_ERROR (-1)
#define LIBUS_SOCKET_READABLE EPOLLIN
#define LIBUS_SOCKET_WRITABLE EPOLLOUT
#define LIBUS_LISTEN_EXCLUSIVE_PORT 1

/* 4-second base sweep tick; short timeouts are 1..239 ticks (4..956 s) and
 * long timeouts are 1..239 minutes (15 ticks per minute). */
#define AVANT_US_TIMEOUT_GRANULARITY 4
/* Per-loop receive buffer (64 KiB): full reads drain immediately via the
 * readable-gated loop in us_internal_dispatch_ready_poll. */
#define AVANT_US_RECV_BUF_LEN 65536
#define AVANT_US_RECV_BUF_PAD 128
#define AVANT_US_READY_POLLS 1024

enum {
  AVANT_POLL_SOCKET = 0,
  AVANT_POLL_SOCKET_SHUT_DOWN = 1,
  AVANT_POLL_SEMI_SOCKET = 2,
  AVANT_POLL_CALLBACK = 3
};

struct us_loop_t;
struct us_socket_context_t;
struct us_socket_t;
struct us_listen_socket_t;
struct us_timer_t;
struct us_internal_callback_t;

struct us_socket_context_options_t {
  const char *key_file_name;
  const char *cert_file_name;
  const char *passphrase;
  const char *dh_params_file_name;
  const char *ca_file_name;
  const char *ssl_ciphers;
  int ssl_prefer_low_memory_usage;
};

struct bsd_addr_t {
  struct sockaddr_storage mem;
  socklen_t len;
  char *ip;
  int ip_length;
  int port;
};

struct us_poll_t {
  int fd;
  int32_t ready_idx;
  uint8_t type;
  uint8_t events;      /* bit 0: readable, bit 1: writable */
  uint8_t fallthrough; /* 1 for internal/fallthrough polls not counted in num_polls */
  uint8_t started;     /* 1 while registered in epoll */
};

struct us_internal_callback_t {
  struct us_poll_t p;
  struct us_loop_t *loop;
  void (*cb)(struct us_internal_callback_t *cb);
  uint8_t cb_expects_the_loop;
  uint8_t is_wakeup;
};

struct us_timer_t {
  struct us_internal_callback_t cb;
};

struct us_socket_t {
  struct us_poll_t p;
  struct us_socket_context_t *context;
  struct us_socket_t *prev;
  struct us_socket_t *next;
  uint8_t timeout;
  uint8_t long_timeout;
  uint8_t is_listen;
  uint8_t closed;
};

struct us_listen_socket_t {
  struct us_socket_t s;
  unsigned int socket_ext_size;
};

struct us_socket_context_t {
  struct us_loop_t *loop;
  struct us_socket_t *head_sockets;
  struct us_listen_socket_t *head_listen_sockets;
  struct us_socket_t *iterator;
  struct us_socket_context_t *prev;
  struct us_socket_context_t *next;
  uint32_t global_tick;
  uint8_t timestamp;
  uint8_t long_timestamp;

  struct us_socket_t *(*on_open)(struct us_socket_t *, int is_client, char *ip, int ip_length);
  struct us_socket_t *(*on_data)(struct us_socket_t *, char *data, int length);
  struct us_socket_t *(*on_writable)(struct us_socket_t *);
  struct us_socket_t *(*on_close)(struct us_socket_t *, int code, void *reason);
  struct us_socket_t *(*on_timeout)(struct us_socket_t *);
  struct us_socket_t *(*on_long_timeout)(struct us_socket_t *);
  struct us_socket_t *(*on_end)(struct us_socket_t *);
  struct us_socket_t *(*on_connect_error)(struct us_socket_t *, int code);
};

struct us_loop_t {
  int fd;
  int num_polls;
  int num_ready_polls;
  int current_ready_poll;
  int last_write_failed;
  int waking; /* atomic coalescing flag for eventfd wakeup */
  struct us_timer_t *sweep_timer;
  struct us_internal_callback_t *wakeup_async;
  char *recv_buf;
  struct us_socket_context_t *head;
  struct us_socket_context_t *iterator;
  struct us_socket_t *closed_head;
  void (*pre_cb)(struct us_loop_t *);
  void (*post_cb)(struct us_loop_t *);
  struct epoll_event ready_polls[AVANT_US_READY_POLLS];
};

/* Defined in runtime/http/http_server.c in the same translation unit. */
void us_internal_accept_paused(struct us_listen_socket_t *ls);

/* ---- BSD socket helpers ---- */

static inline int avant_us_create_socket(int domain, int type, int protocol) {
  return socket(domain, type | SOCK_NONBLOCK | SOCK_CLOEXEC, protocol);
}

static inline void avant_us_nodelay(int fd) {
  int one = 1;
  (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
}

static inline void avant_us_finalize_addr(struct bsd_addr_t *addr) {
  if (addr->mem.ss_family == AF_INET6) {
    struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)&addr->mem;
    addr->ip = (char *)&s6->sin6_addr;
    addr->ip_length = (int)sizeof(struct in6_addr);
    addr->port = ntohs(s6->sin6_port);
  } else if (addr->mem.ss_family == AF_INET) {
    struct sockaddr_in *s4 = (struct sockaddr_in *)&addr->mem;
    addr->ip = (char *)&s4->sin_addr;
    addr->ip_length = (int)sizeof(struct in_addr);
    addr->port = ntohs(s4->sin_port);
  } else {
    addr->ip = NULL;
    addr->ip_length = 0;
    addr->port = -1;
  }
}

static inline char *bsd_addr_get_ip(struct bsd_addr_t *addr) { return addr->ip; }
static inline int bsd_addr_get_ip_length(struct bsd_addr_t *addr) { return addr->ip_length; }

static inline int bsd_accept_socket(int fd, struct bsd_addr_t *addr) {
  int client;
  addr->len = sizeof(addr->mem);
  client = accept4(fd, (struct sockaddr *)&addr->mem, &addr->len, SOCK_NONBLOCK | SOCK_CLOEXEC);
  if (client < 0) {
    return -1;
  }
  avant_us_finalize_addr(addr);
  return client;
}

static int avant_us_listen_tcp(const char *host, int port, int options) {
  struct addrinfo hints, *result, *a, *chosen = NULL;
  char port_str[16];
  int fd = -1;
  int one = 1;

  memset(&hints, 0, sizeof(hints));
  hints.ai_flags = AI_PASSIVE;
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  snprintf(port_str, sizeof(port_str), "%d", port);
  if (getaddrinfo(host, port_str, &hints, &result) != 0) {
    return -1;
  }
  for (a = result; a && fd < 0; a = a->ai_next) {
    if (a->ai_family == AF_INET6) {
      fd = avant_us_create_socket(a->ai_family, a->ai_socktype, a->ai_protocol);
      chosen = a;
    }
  }
  for (a = result; a && fd < 0; a = a->ai_next) {
    if (a->ai_family == AF_INET) {
      fd = avant_us_create_socket(a->ai_family, a->ai_socktype, a->ai_protocol);
      chosen = a;
    }
  }
  if (fd < 0) {
    freeaddrinfo(result);
    return -1;
  }
  /* Enable SO_REUSEPORT and SO_REUSEADDR for port 0 as well so multi-loop
   * servers bind loop 0 to an ephemeral port and join the remaining loops
   * without a probe-socket TOCTOU race. */
  if (!(options & LIBUS_LISTEN_EXCLUSIVE_PORT)) {
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
  }
  (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef IPV6_V6ONLY
  if (chosen->ai_family == AF_INET6) {
    int zero = 0;
    (void)setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof(zero));
  }
#endif
  if (bind(fd, chosen->ai_addr, (socklen_t)chosen->ai_addrlen) != 0 || listen(fd, 512) != 0) {
    close(fd);
    freeaddrinfo(result);
    return -1;
  }
  freeaddrinfo(result);
  return fd;
}

static int avant_us_listen_unix(const char *path) {
  struct sockaddr_un addr;
  struct stat st;
  size_t plen;
  int fd;

  if (!path) { return -1; }
  plen = strlen(path);
  if (plen >= sizeof(addr.sun_path)) { return -1; }
  fd = avant_us_create_socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) { return -1; }
  (void)fchmod(fd, S_IRWXU);
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, path, plen + 1);
  if (lstat(path, &st) == 0) {
    if (!S_ISSOCK(st.st_mode)) {
      close(fd);
      return -1;
    }
    (void)unlink(path);
  }
  if (bind(fd, (struct sockaddr *)&addr, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + plen)) != 0 ||
      listen(fd, 512) != 0) {
    close(fd);
    return -1;
  }
  return fd;
}

static int avant_us_connect_tcp(const char *host, int port, const char *source_host) {
  struct addrinfo hints, *result;
  char port_str[16];
  int fd;

  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  snprintf(port_str, sizeof(port_str), "%d", port);
  if (getaddrinfo(host, port_str, &hints, &result) != 0) {
    return -1;
  }
  fd = avant_us_create_socket(result->ai_family, result->ai_socktype, result->ai_protocol);
  if (fd < 0) {
    freeaddrinfo(result);
    return -1;
  }
  if (source_host) {
    struct addrinfo *src = NULL;
    if (getaddrinfo(source_host, NULL, NULL, &src) == 0) {
      int rc = bind(fd, src->ai_addr, (socklen_t)src->ai_addrlen);
      freeaddrinfo(src);
      if (rc < 0) {
        close(fd);
        freeaddrinfo(result);
        return -1;
      }
    }
  }
  (void)connect(fd, result->ai_addr, (socklen_t)result->ai_addrlen);
  freeaddrinfo(result);
  return fd;
}

static int avant_us_connect_unix(const char *path) {
  struct sockaddr_un addr;
  size_t plen;
  int fd;

  if (!path) { return -1; }
  plen = strlen(path);
  if (plen >= sizeof(addr.sun_path)) { return -1; }
  fd = avant_us_create_socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) { return -1; }
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, path, plen + 1);
  (void)connect(fd, (struct sockaddr *)&addr,
                (socklen_t)(offsetof(struct sockaddr_un, sun_path) + plen));
  return fd;
}

/* ---- Poll operations ---- */

static inline int us_poll_fd(struct us_poll_t *p) { return p->fd; }

static inline int us_poll_events(struct us_poll_t *p) {
  return ((p->events & 1u) ? LIBUS_SOCKET_READABLE : 0) |
         ((p->events & 2u) ? LIBUS_SOCKET_WRITABLE : 0);
}

static inline uint8_t avant_us_pack_events(int events) {
  return (uint8_t)(((events & LIBUS_SOCKET_READABLE) ? 1u : 0u) |
                   ((events & LIBUS_SOCKET_WRITABLE) ? 2u : 0u));
}

static inline void us_poll_start(struct us_poll_t *p, struct us_loop_t *loop, int events) {
  struct epoll_event ev;
  uint8_t packed = avant_us_pack_events(events);
  ev.events = (uint32_t)(events & (LIBUS_SOCKET_READABLE | LIBUS_SOCKET_WRITABLE));
  ev.data.ptr = p;
  if (p->started) {
    if (p->events != packed) {
      p->events = packed;
      (void)epoll_ctl(loop->fd, EPOLL_CTL_MOD, p->fd, &ev);
    }
    return;
  }
  p->events = packed;
  if (epoll_ctl(loop->fd, EPOLL_CTL_ADD, p->fd, &ev) == 0) {
    p->started = 1;
  }
}

static inline void us_poll_change(struct us_poll_t *p, struct us_loop_t *loop, int events) {
  uint8_t packed = avant_us_pack_events(events);
  if (p->events != packed) {
    struct epoll_event ev;
    p->events = packed;
    ev.events = (uint32_t)(events & (LIBUS_SOCKET_READABLE | LIBUS_SOCKET_WRITABLE));
    ev.data.ptr = p;
    if (epoll_ctl(loop->fd, p->started ? EPOLL_CTL_MOD : EPOLL_CTL_ADD, p->fd, &ev) == 0) {
      p->started = 1;
    }
  }
}

static inline void us_poll_stop(struct us_poll_t *p, struct us_loop_t *loop) {
  if (p->started) {
    (void)epoll_ctl(loop->fd, EPOLL_CTL_DEL, p->fd, NULL);
    p->started = 0;
  }
  p->events = 0;
  /* O(1) invalidation of a pending entry in the current epoll_wait batch. */
  if (p->ready_idx >= 0) {
    int32_t idx = p->ready_idx;
    if (idx < loop->num_ready_polls && loop->ready_polls[idx].data.ptr == p) {
      loop->ready_polls[idx].data.ptr = NULL;
    }
    p->ready_idx = -1;
  }
}

static inline void us_poll_free(struct us_poll_t *p, struct us_loop_t *loop) {
  if (!p->fallthrough) {
    loop->num_polls--;
  }
  free(p);
}

/* ---- Timers ---- */

static struct us_timer_t *us_create_timer(struct us_loop_t *loop, int fallthrough,
                                          unsigned int ext_size) {
  int tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
  struct us_timer_t *t;
  if (tfd < 0) { return NULL; }
  t = (struct us_timer_t *)malloc(sizeof(struct us_timer_t) + ext_size);
  if (!t) {
    close(tfd);
    return NULL;
  }
  t->cb.p.fd = tfd;
  t->cb.p.ready_idx = -1;
  t->cb.p.type = AVANT_POLL_CALLBACK;
  t->cb.p.events = 0;
  t->cb.p.fallthrough = fallthrough ? 1 : 0;
  t->cb.p.started = 0;
  t->cb.loop = loop;
  t->cb.cb = NULL;
  t->cb.cb_expects_the_loop = 0;
  t->cb.is_wakeup = 0;
  if (!fallthrough) {
    loop->num_polls++;
  }
  return t;
}

static inline void *us_timer_ext(struct us_timer_t *t) { return (void *)(t + 1); }

static void us_timer_set(struct us_timer_t *t, void (*cb)(struct us_timer_t *),
                         int ms, int repeat_ms) {
  struct itimerspec spec;
  t->cb.cb = (void (*)(struct us_internal_callback_t *))cb;
  spec.it_interval.tv_sec = repeat_ms / 1000;
  spec.it_interval.tv_nsec = (long)(repeat_ms % 1000) * 1000000L;
  spec.it_value.tv_sec = ms / 1000;
  spec.it_value.tv_nsec = (long)(ms % 1000) * 1000000L;
  (void)timerfd_settime(t->cb.p.fd, 0, &spec, NULL);
  us_poll_start(&t->cb.p, t->cb.loop, LIBUS_SOCKET_READABLE);
}

static void us_timer_close(struct us_timer_t *t) {
  us_poll_stop(&t->cb.p, t->cb.loop);
  close(t->cb.p.fd);
  us_poll_free(&t->cb.p, t->cb.loop);
}

/* ---- Contexts & sockets ---- */

static inline void *us_loop_ext(struct us_loop_t *loop) { return (void *)(loop + 1); }
static inline void *us_socket_context_ext(int ssl, struct us_socket_context_t *ctx) {
  (void)ssl;
  return (void *)(ctx + 1);
}
static inline struct us_loop_t *us_socket_context_loop(int ssl, struct us_socket_context_t *ctx) {
  (void)ssl;
  return ctx->loop;
}
static inline struct us_socket_context_t *us_socket_context(int ssl, struct us_socket_t *s) {
  (void)ssl;
  return s->context;
}
static inline void *us_socket_ext(int ssl, struct us_socket_t *s) {
  (void)ssl;
  return (void *)(s + 1);
}
static inline int us_socket_is_closed(int ssl, struct us_socket_t *s) {
  (void)ssl;
  return s->closed != 0;
}
static inline int us_socket_is_shut_down(int ssl, struct us_socket_t *s) {
  (void)ssl;
  return s->p.type == AVANT_POLL_SOCKET_SHUT_DOWN;
}
static inline void *us_socket_get_native_handle(int ssl, struct us_socket_t *s) {
  (void)ssl;
  return (void *)(uintptr_t)s->p.fd;
}

static int us_socket_local_port(int ssl, struct us_socket_t *s) {
  struct bsd_addr_t addr;
  (void)ssl;
  addr.len = sizeof(addr.mem);
  if (getsockname(s->p.fd, (struct sockaddr *)&addr.mem, &addr.len) != 0) {
    return -1;
  }
  avant_us_finalize_addr(&addr);
  return addr.port;
}

static inline void us_socket_timeout(int ssl, struct us_socket_t *s, unsigned int seconds) {
  (void)ssl;
  if (seconds) {
    s->timeout = (uint8_t)(((unsigned int)s->context->timestamp + ((seconds + 3u) >> 2)) % 240u);
  } else {
    s->timeout = 255;
  }
}

static inline void us_socket_long_timeout(int ssl, struct us_socket_t *s, unsigned int minutes) {
  (void)ssl;
  if (minutes) {
    s->long_timeout = (uint8_t)(((unsigned int)s->context->long_timestamp + minutes) % 240u);
  } else {
    s->long_timeout = 255;
  }
}

static inline void avant_us_ctx_link_socket(struct us_socket_context_t *ctx, struct us_socket_t *s) {
  s->context = ctx;
  s->next = ctx->head_sockets;
  s->prev = NULL;
  if (ctx->head_sockets) { ctx->head_sockets->prev = s; }
  ctx->head_sockets = s;
}

static inline void avant_us_ctx_unlink_socket(struct us_socket_context_t *ctx, struct us_socket_t *s) {
  if (s == ctx->iterator) { ctx->iterator = s->next; }
  if (s->prev) { s->prev->next = s->next; } else { ctx->head_sockets = s->next; }
  if (s->next) { s->next->prev = s->prev; }
  s->prev = NULL;
  s->next = NULL;
}

static inline void us_internal_socket_context_link_listen_socket(struct us_socket_context_t *ctx,
                                                                 struct us_listen_socket_t *ls) {
  ls->s.context = ctx;
  ls->s.next = (struct us_socket_t *)ctx->head_listen_sockets;
  ls->s.prev = NULL;
  if (ctx->head_listen_sockets) { ctx->head_listen_sockets->s.prev = &ls->s; }
  ctx->head_listen_sockets = ls;
}

static inline void us_internal_socket_context_unlink_listen_socket(struct us_socket_context_t *ctx,
                                                                   struct us_listen_socket_t *ls) {
  if (ls == (struct us_listen_socket_t *)ctx->iterator) { ctx->iterator = ls->s.next; }
  if (ls->s.prev) { ls->s.prev->next = ls->s.next; }
  else { ctx->head_listen_sockets = (struct us_listen_socket_t *)ls->s.next; }
  if (ls->s.next) { ls->s.next->prev = ls->s.prev; }
  ls->s.prev = NULL;
  ls->s.next = NULL;
}

static void us_internal_free_closed_sockets(struct us_loop_t *loop) {
  struct us_socket_t *s = loop->closed_head;
  loop->closed_head = NULL;
  while (s) {
    struct us_socket_t *next = s->next;
    us_poll_free(&s->p, loop);
    s = next;
  }
}

static void us_socket_shutdown(int ssl, struct us_socket_t *s) {
  (void)ssl;
  if (!s->closed && s->p.type != AVANT_POLL_SOCKET_SHUT_DOWN) {
    s->p.type = AVANT_POLL_SOCKET_SHUT_DOWN;
    us_poll_change(&s->p, s->context->loop, us_poll_events(&s->p) & LIBUS_SOCKET_READABLE);
    (void)shutdown(s->p.fd, SHUT_WR);
  }
}

static struct us_socket_t *us_socket_close(int ssl, struct us_socket_t *s, int code, void *reason) {
  (void)ssl;
  if (!s->closed) {
    struct us_loop_t *loop = s->context->loop;
    avant_us_ctx_unlink_socket(s->context, s);
    us_poll_stop(&s->p, loop);
    close(s->p.fd);
    s->p.fd = -1;
    s->closed = 1;
    s->next = loop->closed_head;
    loop->closed_head = s;
    return s->context->on_close(s, code, reason);
  }
  return s;
}

static void avant_us_close_connecting(struct us_socket_t *s) {
  if (!s->closed) {
    struct us_loop_t *loop = s->context->loop;
    avant_us_ctx_unlink_socket(s->context, s);
    us_poll_stop(&s->p, loop);
    close(s->p.fd);
    s->p.fd = -1;
    s->closed = 1;
    s->next = loop->closed_head;
    loop->closed_head = s;
  }
}

static void us_listen_socket_close(int ssl, struct us_listen_socket_t *ls) {
  (void)ssl;
  if (!ls->s.closed) {
    struct us_loop_t *loop = ls->s.context->loop;
    us_internal_socket_context_unlink_listen_socket(ls->s.context, ls);
    us_poll_stop(&ls->s.p, loop);
    close(ls->s.p.fd);
    ls->s.p.fd = -1;
    ls->s.closed = 1;
    ls->s.next = loop->closed_head;
    loop->closed_head = &ls->s;
  }
}

static inline int avant_us_write_fatal(struct us_socket_t *s, ssize_t written) {
  int err;
  if (written >= 0) { return 0; }
  err = errno;
  if (err == EAGAIN || err == EWOULDBLOCK || err == EINTR || err == ENOBUFS || err == ENOMEM) {
    return 0;
  }
  /* Permanent write failure (EPIPE, ECONNRESET, ENOTCONN, ...): shut down
   * writing so the socket leaves the writable poll instead of busy-looping. */
  us_socket_shutdown(0, s);
  return 1;
}

static inline size_t avant_us_finish_write(struct us_socket_t *s, ssize_t written, size_t total) {
  if (written < 0 || (size_t)written != total) {
    if (avant_us_write_fatal(s, written)) {
      return 0;
    }
    s->context->loop->last_write_failed = 1;
    us_poll_change(&s->p, s->context->loop, LIBUS_SOCKET_READABLE | LIBUS_SOCKET_WRITABLE);
  }
  return written < 0 ? 0 : (size_t)written;
}

static inline size_t avant_socket_writev(struct us_socket_t *s, const struct iovec *iov,
                                         int iovcnt, size_t total) {
  struct msghdr msg;
  ssize_t written;
  if (s->closed || s->p.type == AVANT_POLL_SOCKET_SHUT_DOWN || total == 0 || iovcnt <= 0) {
    return 0;
  }
  memset(&msg, 0, sizeof(msg));
  msg.msg_iov = (struct iovec *)iov;
  msg.msg_iovlen = (size_t)iovcnt;
  written = sendmsg(s->p.fd, &msg, MSG_NOSIGNAL);
  return avant_us_finish_write(s, written, total);
}

static inline int us_socket_write(int ssl, struct us_socket_t *s, const char *data,
                                  int length, int msg_more) {
  ssize_t written;
  (void)ssl;
  if (s->closed || s->p.type == AVANT_POLL_SOCKET_SHUT_DOWN || length <= 0) {
    return 0;
  }
  written = send(s->p.fd, data, (size_t)length, (msg_more ? MSG_MORE : 0) | MSG_NOSIGNAL);
  return (int)avant_us_finish_write(s, written, (size_t)length);
}

static inline int us_socket_write2(int ssl, struct us_socket_t *s, const char *header,
                                   int header_length, const char *payload, int payload_length) {
  struct iovec iov[2];
  size_t total;
  (void)ssl;
  if (header_length < 0 || payload_length < 0) { return 0; }
  iov[0].iov_base = (void *)header;
  iov[0].iov_len = (size_t)header_length;
  iov[1].iov_base = (void *)payload;
  iov[1].iov_len = (size_t)payload_length;
  total = (size_t)header_length + (size_t)payload_length;
  return (int)avant_socket_writev(s, iov, 2, total);
}

static struct us_socket_context_t *us_create_socket_context(
    int ssl, struct us_loop_t *loop, int context_ext_size,
    struct us_socket_context_options_t options) {
  struct us_socket_context_t *ctx;
  (void)ssl;
  (void)options;
  ctx = (struct us_socket_context_t *)calloc(1, sizeof(struct us_socket_context_t) +
                                                  (size_t)(context_ext_size > 0 ? context_ext_size : 0));
  if (!ctx) { return NULL; }
  ctx->loop = loop;
  ctx->next = loop->head;
  if (loop->head) { loop->head->prev = ctx; }
  loop->head = ctx;
  return ctx;
}

static void us_socket_context_free(int ssl, struct us_socket_context_t *ctx) {
  struct us_loop_t *loop = ctx->loop;
  (void)ssl;
  if (ctx == loop->iterator) { loop->iterator = ctx->next; }
  if (ctx->prev) { ctx->prev->next = ctx->next; } else { loop->head = ctx->next; }
  if (ctx->next) { ctx->next->prev = ctx->prev; }
  free(ctx);
}

static struct us_socket_t *avant_us_alloc_socket(struct us_loop_t *loop, int fd, uint8_t type,
                                                 size_t total_size) {
  struct us_socket_t *s = (struct us_socket_t *)malloc(total_size);
  if (!s) { return NULL; }
  s->p.fd = fd;
  s->p.ready_idx = -1;
  s->p.type = type;
  s->p.events = 0;
  s->p.fallthrough = 0;
  s->p.started = 0;
  s->context = NULL;
  s->prev = NULL;
  s->next = NULL;
  s->timeout = 255;
  s->long_timeout = 255;
  s->is_listen = 0;
  s->closed = 0;
  loop->num_polls++;
  return s;
}

static struct us_listen_socket_t *avant_us_wrap_listen(struct us_socket_context_t *ctx, int fd,
                                                       int socket_ext_size) {
  struct us_listen_socket_t *ls;
  if (fd < 0) { return NULL; }
  ls = (struct us_listen_socket_t *)avant_us_alloc_socket(ctx->loop, fd, AVANT_POLL_SEMI_SOCKET,
                                                          sizeof(struct us_listen_socket_t));
  if (!ls) {
    close(fd);
    return NULL;
  }
  ls->s.is_listen = 1;
  ls->socket_ext_size = socket_ext_size > 0 ? (unsigned int)socket_ext_size : 0u;
  us_poll_start(&ls->s.p, ctx->loop, LIBUS_SOCKET_READABLE);
  us_internal_socket_context_link_listen_socket(ctx, ls);
  return ls;
}

static struct us_listen_socket_t *us_socket_context_listen(int ssl, struct us_socket_context_t *ctx,
                                                           const char *host, int port, int options,
                                                           int socket_ext_size) {
  (void)ssl;
  return avant_us_wrap_listen(ctx, avant_us_listen_tcp(host, port, options), socket_ext_size);
}

static struct us_listen_socket_t *us_socket_context_listen_unix(int ssl,
                                                                struct us_socket_context_t *ctx,
                                                                const char *path, int options,
                                                                int socket_ext_size) {
  (void)ssl;
  (void)options;
  return avant_us_wrap_listen(ctx, avant_us_listen_unix(path), socket_ext_size);
}

static struct us_socket_t *avant_us_wrap_connect(struct us_socket_context_t *ctx, int fd,
                                                 int socket_ext_size) {
  struct us_socket_t *s;
  size_t ext = socket_ext_size > 0 ? (size_t)socket_ext_size : 0;
  if (fd < 0) { return NULL; }
  s = avant_us_alloc_socket(ctx->loop, fd, AVANT_POLL_SEMI_SOCKET, sizeof(struct us_socket_t) + ext);
  if (!s) {
    close(fd);
    return NULL;
  }
  us_poll_start(&s->p, ctx->loop, LIBUS_SOCKET_WRITABLE);
  avant_us_ctx_link_socket(ctx, s);
  return s;
}

static struct us_socket_t *us_socket_context_connect(int ssl, struct us_socket_context_t *ctx,
                                                     const char *host, int port,
                                                     const char *source_host, int options,
                                                     int socket_ext_size) {
  (void)ssl;
  (void)options;
  return avant_us_wrap_connect(ctx, avant_us_connect_tcp(host, port, source_host), socket_ext_size);
}

static struct us_socket_t *us_socket_context_connect_unix(int ssl, struct us_socket_context_t *ctx,
                                                          const char *path, int options,
                                                          int socket_ext_size) {
  (void)ssl;
  (void)options;
  return avant_us_wrap_connect(ctx, avant_us_connect_unix(path), socket_ext_size);
}

static struct us_socket_t *us_adopt_accepted_socket(int ssl, struct us_socket_context_t *ctx,
                                                    int accepted_fd, unsigned int socket_ext_size,
                                                    char *ip, int ip_length) {
  struct us_socket_t *s;
  (void)ssl;
  s = avant_us_alloc_socket(ctx->loop, accepted_fd, AVANT_POLL_SOCKET,
                            sizeof(struct us_socket_t) + (size_t)socket_ext_size);
  if (!s) {
    close(accepted_fd);
    return NULL;
  }
  avant_us_nodelay(accepted_fd);
  us_poll_start(&s->p, ctx->loop, LIBUS_SOCKET_READABLE);
  avant_us_ctx_link_socket(ctx, s);
  return ctx->on_open(s, 0, ip, ip_length);
}

#define AVANT_US_SETTER(name, field, sig) \
  static inline void name(int ssl, struct us_socket_context_t *ctx, sig) { \
    (void)ssl; ctx->field = handler; \
  }
AVANT_US_SETTER(us_socket_context_on_open, on_open,
                struct us_socket_t *(*handler)(struct us_socket_t *, int, char *, int))
AVANT_US_SETTER(us_socket_context_on_data, on_data,
                struct us_socket_t *(*handler)(struct us_socket_t *, char *, int))
AVANT_US_SETTER(us_socket_context_on_writable, on_writable,
                struct us_socket_t *(*handler)(struct us_socket_t *))
AVANT_US_SETTER(us_socket_context_on_close, on_close,
                struct us_socket_t *(*handler)(struct us_socket_t *, int, void *))
AVANT_US_SETTER(us_socket_context_on_timeout, on_timeout,
                struct us_socket_t *(*handler)(struct us_socket_t *))
AVANT_US_SETTER(us_socket_context_on_long_timeout, on_long_timeout,
                struct us_socket_t *(*handler)(struct us_socket_t *))
AVANT_US_SETTER(us_socket_context_on_end, on_end,
                struct us_socket_t *(*handler)(struct us_socket_t *))
AVANT_US_SETTER(us_socket_context_on_connect_error, on_connect_error,
                struct us_socket_t *(*handler)(struct us_socket_t *, int))
#undef AVANT_US_SETTER

/* ---- Loop lifecycle, wakeup, sweep & dispatch ---- */

static void avant_us_sweep_cb(struct us_internal_callback_t *cb) {
  struct us_loop_t *loop = cb->loop;
  for (loop->iterator = loop->head; loop->iterator; loop->iterator = loop->iterator->next) {
    struct us_socket_context_t *ctx = loop->iterator;
    uint8_t short_ticks, long_ticks;
    struct us_socket_t *s;
    ctx->global_tick++;
    short_ticks = ctx->timestamp = (uint8_t)(ctx->global_tick % 240u);
    long_ticks = ctx->long_timestamp = (uint8_t)((ctx->global_tick / 15u) % 240u);
    s = ctx->head_sockets;
    while (s) {
      while (s->timeout != short_ticks && s->long_timeout != long_ticks) {
        s = s->next;
        if (!s) { goto next_ctx; }
      }
      ctx->iterator = s;
      if (s->timeout == short_ticks) {
        s->timeout = 255;
        if (ctx->on_timeout) { ctx->on_timeout(s); }
      }
      if (ctx->iterator == s && s->long_timeout == long_ticks) {
        s->long_timeout = 255;
        if (ctx->on_long_timeout) { ctx->on_long_timeout(s); }
      }
      s = (s == ctx->iterator) ? s->next : ctx->iterator;
    }
  next_ctx:
    ctx->iterator = NULL;
  }
}

static struct us_loop_t *us_create_loop(void *hint, void (*wakeup_cb)(struct us_loop_t *),
                                        void (*pre_cb)(struct us_loop_t *),
                                        void (*post_cb)(struct us_loop_t *),
                                        unsigned int ext_size) {
  struct us_loop_t *loop;
  int efd;
  (void)hint;
  loop = (struct us_loop_t *)calloc(1, sizeof(struct us_loop_t) + ext_size);
  if (!loop) { return NULL; }
  loop->fd = epoll_create1(EPOLL_CLOEXEC);
  if (loop->fd < 0) {
    free(loop);
    return NULL;
  }
  loop->sweep_timer = us_create_timer(loop, 1, 0);
  if (!loop->sweep_timer) {
    close(loop->fd);
    free(loop);
    return NULL;
  }
  loop->recv_buf = (char *)malloc(AVANT_US_RECV_BUF_LEN + AVANT_US_RECV_BUF_PAD * 2);
  if (!loop->recv_buf) {
    us_timer_close(loop->sweep_timer);
    close(loop->fd);
    free(loop);
    return NULL;
  }
  efd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (efd < 0) {
    free(loop->recv_buf);
    us_timer_close(loop->sweep_timer);
    close(loop->fd);
    free(loop);
    return NULL;
  }
  loop->wakeup_async = (struct us_internal_callback_t *)malloc(sizeof(struct us_internal_callback_t));
  if (!loop->wakeup_async) {
    close(efd);
    free(loop->recv_buf);
    us_timer_close(loop->sweep_timer);
    close(loop->fd);
    free(loop);
    return NULL;
  }
  loop->wakeup_async->p.fd = efd;
  loop->wakeup_async->p.ready_idx = -1;
  loop->wakeup_async->p.type = AVANT_POLL_CALLBACK;
  loop->wakeup_async->p.events = 0;
  loop->wakeup_async->p.fallthrough = 1;
  loop->wakeup_async->p.started = 0;
  loop->wakeup_async->loop = loop;
  loop->wakeup_async->cb = (void (*)(struct us_internal_callback_t *))wakeup_cb;
  loop->wakeup_async->cb_expects_the_loop = 1;
  loop->wakeup_async->is_wakeup = 1;
  us_poll_start(&loop->wakeup_async->p, loop, LIBUS_SOCKET_READABLE);
  loop->pre_cb = pre_cb;
  loop->post_cb = post_cb;
  return loop;
}

static void us_loop_free(struct us_loop_t *loop) {
  free(loop->recv_buf);
  if (loop->sweep_timer) {
    us_timer_close(loop->sweep_timer);
  }
  if (loop->wakeup_async) {
    us_poll_stop(&loop->wakeup_async->p, loop);
    close(loop->wakeup_async->p.fd);
    free(loop->wakeup_async);
  }
  close(loop->fd);
  free(loop);
}

static inline void us_wakeup_loop(struct us_loop_t *loop) {
  if (__atomic_exchange_n(&loop->waking, 1, __ATOMIC_SEQ_CST) == 0) {
    uint64_t one = 1;
    ssize_t r;
    do {
      r = write(loop->wakeup_async->p.fd, &one, sizeof(one));
    } while (r < 0 && errno == EINTR);
    (void)r;
  }
}

static void avant_us_accept_failed(struct us_listen_socket_t *ls, struct us_loop_t *loop) {
  int err = errno;
  if (err == EMFILE || err == ENFILE || err == ENOBUFS || err == ENOMEM) {
    us_poll_change(&ls->s.p, loop, 0);
    us_internal_accept_paused(ls);
  }
}

static void avant_us_dispatch(struct us_poll_t *p, int error, int events) {
  switch (p->type) {
    case AVANT_POLL_CALLBACK: {
      struct us_internal_callback_t *cb = (struct us_internal_callback_t *)p;
      uint64_t cnt;
      ssize_t r;
      do { r = read(p->fd, &cnt, sizeof(cnt)); } while (r < 0 && errno == EINTR);
      (void)r;
      if (cb->is_wakeup) {
        /* Clear waking with SEQ_CST before invoking the wakeup callback so a
         * concurrent producer either has its state observed by cb->cb or sees
         * waking == 0 and writes the eventfd. */
        __atomic_store_n(&cb->loop->waking, 0, __ATOMIC_SEQ_CST);
      }
      if (cb->cb) {
        cb->cb(cb->cb_expects_the_loop ? (struct us_internal_callback_t *)cb->loop : cb);
      }
      break;
    }
    case AVANT_POLL_SEMI_SOCKET: {
      struct us_socket_t *s = (struct us_socket_t *)p;
      if (!s->is_listen) {
        if (error) {
          if (s->context->on_connect_error) { s->context->on_connect_error(s, 0); }
          avant_us_close_connecting(s);
        } else {
          us_poll_change(p, s->context->loop, LIBUS_SOCKET_READABLE);
          avant_us_nodelay(p->fd);
          p->type = AVANT_POLL_SOCKET;
          us_socket_timeout(0, s, 0);
          if (s->context->on_open) { s->context->on_open(s, 1, NULL, 0); }
        }
      } else {
        struct us_listen_socket_t *ls = (struct us_listen_socket_t *)p;
        struct bsd_addr_t addr;
        int client_fd;
        while ((client_fd = bsd_accept_socket(p->fd, &addr)) >= 0) {
          struct us_socket_context_t *ctx = ls->s.context;
          (void)us_adopt_accepted_socket(0, ctx, client_fd, ls->socket_ext_size,
                                         addr.ip, addr.ip_length);
          if (ls->s.closed) { break; }
        }
        if (!ls->s.closed) {
          avant_us_accept_failed(ls, ls->s.context->loop);
        }
      }
      break;
    }
    case AVANT_POLL_SOCKET_SHUT_DOWN:
    case AVANT_POLL_SOCKET: {
      struct us_socket_t *s = (struct us_socket_t *)p;
      struct us_loop_t *loop = s->context->loop;
      if (error) {
        int err = 0;
        socklen_t err_len = sizeof(err);
        if (getsockopt(s->p.fd, SOL_SOCKET, SO_ERROR, &err, &err_len) != 0) {
          err = 0;
        }
        (void)us_socket_close(0, s, err, NULL);
        return;
      }
      if (events & LIBUS_SOCKET_WRITABLE) {
        loop->last_write_failed = 0;
        if (s->context->on_writable) { s = s->context->on_writable(s); }
        if (!s || s->closed) { return; }
        if (!loop->last_write_failed || s->p.type == AVANT_POLL_SOCKET_SHUT_DOWN) {
          us_poll_change(&s->p, loop, us_poll_events(&s->p) & LIBUS_SOCKET_READABLE);
        }
      }
      if (events & LIBUS_SOCKET_READABLE) {
        char *rbuf = loop->recv_buf + AVANT_US_RECV_BUF_PAD;
        ssize_t n;
      read_more:
        n = recv(s->p.fd, rbuf, AVANT_US_RECV_BUF_LEN, 0);
        if (n > 0) {
          s = s->context->on_data(s, rbuf, (int)n);
          /* Re-read after a full buffer only while still polling readable so
           * backpressure-paused connections cannot accumulate unbounded input. */
          if (n == AVANT_US_RECV_BUF_LEN && s && !s->closed &&
              (s->p.events & 1u)) {
            goto read_more;
          }
        } else if (n == 0) {
          if (s->p.type == AVANT_POLL_SOCKET_SHUT_DOWN) {
            (void)us_socket_close(0, s, 0, NULL);
          } else {
            us_poll_change(&s->p, loop, us_poll_events(&s->p) & LIBUS_SOCKET_WRITABLE);
            if (s->context->on_end) { (void)s->context->on_end(s); }
          }
        } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
          int err = errno;
          (void)us_socket_close(0, s, err ? err : -1, NULL);
        }
      }
      break;
    }
  }
}

static void us_loop_run(struct us_loop_t *loop) {
  int ms = AVANT_US_TIMEOUT_GRANULARITY * 1000;
  us_timer_set(loop->sweep_timer, (void (*)(struct us_timer_t *))avant_us_sweep_cb, ms, ms);
  while (loop->num_polls > 0) {
    int n, i;
    if (loop->pre_cb) { loop->pre_cb(loop); }
    n = epoll_wait(loop->fd, loop->ready_polls, AVANT_US_READY_POLLS, -1);
    if (n < 0) {
      loop->num_ready_polls = 0;
      us_internal_free_closed_sockets(loop);
      if (loop->post_cb) { loop->post_cb(loop); }
      continue;
    }
    loop->num_ready_polls = n;
    for (i = 0; i < n; i++) {
      struct us_poll_t *rp = (struct us_poll_t *)loop->ready_polls[i].data.ptr;
      if (rp) { rp->ready_idx = i; }
    }
    for (loop->current_ready_poll = 0; loop->current_ready_poll < n; loop->current_ready_poll++) {
      struct us_poll_t *poll = (struct us_poll_t *)loop->ready_polls[loop->current_ready_poll].data.ptr;
      if (poll) {
        uint32_t raw = loop->ready_polls[loop->current_ready_poll].events;
        int error = (raw & (EPOLLERR | EPOLLHUP)) ? 1 : 0;
        int events = (int)raw & us_poll_events(poll);
        poll->ready_idx = -1;
        if (events || error) {
          avant_us_dispatch(poll, error, events);
        }
      }
    }
    loop->num_ready_polls = 0;
    us_internal_free_closed_sockets(loop);
    if (loop->post_cb) { loop->post_cb(loop); }
  }
}

#endif /* AVANT_HTTP_TRANSPORT_C */
