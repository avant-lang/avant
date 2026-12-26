#define _GNU_SOURCE
#include "avant_rt.h"
#include "avant_gc.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

/* Minimal blocking TCP and Unix domain socket runtime for std.net.
 * Zero OpenSSL dependency; safe across spawn tasks via avant_gc_native_begin/end. */

typedef struct {
  int fd;
  int64_t read_timeout_ms;
  int64_t write_timeout_ms;
} AvantNetConn;

typedef struct {
  int fd;
  int port;
} AvantNetListener;

static __thread char g_net_err[512];
static __thread int64_t g_net_status = 0;

static void net_set_err(const char *msg) {
  if (!msg) {
    g_net_err[0] = 0;
    return;
  }
  snprintf(g_net_err, sizeof(g_net_err), "%s", msg);
}

static void net_set_errno(const char *op, int err) {
  snprintf(g_net_err, sizeof(g_net_err), "%s: %s", op, strerror(err));
}

#define AVANT_NET_MAX_TIMEOUT_MS 3153600000000LL

static int64_t net_clamp_timeout_ms(int64_t ms) {
  if (ms > AVANT_NET_MAX_TIMEOUT_MS) {
    return AVANT_NET_MAX_TIMEOUT_MS;
  }
  return ms;
}

static int net_set_timeout_opt(int fd, int optname, int64_t ms) {
  struct timeval tv;
  if (ms <= 0) {
    tv.tv_sec = 0;
    tv.tv_usec = 0;
  } else {
    ms = net_clamp_timeout_ms(ms);
    tv.tv_sec = (time_t)(ms / 1000);
    tv.tv_usec = (suseconds_t)((ms % 1000) * 1000);
  }
  return setsockopt(fd, SOL_SOCKET, optname, &tv, sizeof(tv));
}

static struct timespec net_deadline_after_ms(int64_t ms) {
  struct timespec dl;
  if (ms < 0) {
    ms = 0;
  } else {
    ms = net_clamp_timeout_ms(ms);
  }
  clock_gettime(CLOCK_MONOTONIC, &dl);
  dl.tv_sec += (time_t)(ms / 1000);
  dl.tv_nsec += (long)((ms % 1000) * 1000000L);
  if (dl.tv_nsec >= 1000000000L) {
    dl.tv_sec += 1;
    dl.tv_nsec -= 1000000000L;
  }
  return dl;
}

static int64_t net_remaining_ms(const struct timespec *dl) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  int64_t sec = (int64_t)(dl->tv_sec - now.tv_sec);
  int64_t nsec = (int64_t)(dl->tv_nsec - now.tv_nsec);
  int64_t ms = sec * 1000LL + nsec / 1000000LL;
  if (ms == 0 && (sec > 0 || (sec == 0 && nsec > 0))) {
    return 1;
  }
  return ms;
}

static int net_connect_fd_timeout(int fd, const struct sockaddr *sa, socklen_t salen, const struct timespec *deadline) {
  if (deadline != NULL && net_remaining_ms(deadline) <= 0) {
    errno = ETIMEDOUT;
    return -1;
  }
  int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0) {
    return -1;
  }
  if (deadline != NULL) {
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
      return -1;
    }
  }
  int rc = connect(fd, sa, salen);
  if (rc == 0) {
    if (deadline != NULL) {
      (void)fcntl(fd, F_SETFL, flags);
    }
    return 0;
  }
  if (errno != EINPROGRESS && errno != EINTR) {
    int saved = errno;
    if (deadline != NULL) {
      (void)fcntl(fd, F_SETFL, flags);
    }
    errno = saved;
    return -1;
  }
  if (deadline == NULL && errno == EINPROGRESS) {
    return -1;
  }
  struct pollfd pfd;
  pfd.fd = fd;
  pfd.events = POLLOUT;
  pfd.revents = 0;
  int prc;
  for (;;) {
    int poll_ms = -1;
    if (deadline != NULL) {
      int64_t rem = net_remaining_ms(deadline);
      if (rem <= 0) {
        (void)fcntl(fd, F_SETFL, flags);
        errno = ETIMEDOUT;
        return -1;
      }
      poll_ms = rem > 2147483647LL ? 2147483647 : (int)rem;
    }
    prc = poll(&pfd, 1, poll_ms);
    if (prc < 0 && errno == EINTR) {
      continue;
    }
    break;
  }
  if (prc <= 0) {
    int saved = (prc == 0) ? ETIMEDOUT : errno;
    if (deadline != NULL) {
      (void)fcntl(fd, F_SETFL, flags);
    }
    errno = saved;
    return -1;
  }
  int so_err = 0;
  socklen_t len = sizeof(so_err);
  if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &len) < 0) {
    int saved = errno;
    if (deadline != NULL) {
      (void)fcntl(fd, F_SETFL, flags);
    }
    errno = saved;
    return -1;
  }
  if (deadline != NULL) {
    (void)fcntl(fd, F_SETFL, flags);
  }
  if (so_err != 0) {
    errno = so_err;
    return -1;
  }
  return 0;
}

/* gc-lint: holds nothing (allocates and returns directly). */
char *avant_net_last_error(void) {
  size_t n = strlen(g_net_err);
  char *out = avant_str_alloc(n);
  if (n > 0) {
    memcpy(out, g_net_err, n);
  }
  out[n] = 0;
  avant_str_tag(out);
  return out;
}

int64_t avant_net_last_status(void) {
  return g_net_status;
}

void *avant_net_tcp_connect(const char *host, int64_t port, int64_t timeout_ms) {
  g_net_err[0] = 0;
  g_net_status = 0;
  if (!host || port < 1 || port > 65535) {
    net_set_err("invalid host or port");
    g_net_status = -1;
    return NULL;
  }
  size_t hlen = 0;
  const char *hp = avant_str_bytes(host, &hlen);
  if (hlen == 0 || hlen >= 256 || memchr(hp, 0, hlen) != NULL) {
    net_set_err("invalid host");
    g_net_status = -1;
    return NULL;
  }
  char hbuf[256];
  memcpy(hbuf, hp, hlen);
  hbuf[hlen] = 0;
  char pbuf[16];
  snprintf(pbuf, sizeof(pbuf), "%lld", (long long)port);

  /* Connect, listen, and accept entry points are declared `fun blocking` in
   * lib/std/net.av, so the FFI wrapper already yields the worker pool slot via
   * avant_blocking_begin() before entering C; only read/write (which pin GC
   * Bytes/Buf arguments in C) call avant_task_run_give()/take() directly. */
  avant_gc_native_begin();
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo *res = NULL;
  int gai = getaddrinfo(hbuf, pbuf, &hints, &res);
  if (gai != 0 || !res) {
    snprintf(g_net_err, sizeof(g_net_err), "getaddrinfo(%s:%lld): %s", hbuf, (long long)port, gai_strerror(gai));
    g_net_status = -1;
    avant_gc_native_end();
    return NULL;
  }
  int fd = -1;
  int last_errno = ECONNREFUSED;
  struct timespec deadline;
  const struct timespec *dl_ptr = NULL;
  if (timeout_ms > 0) {
    deadline = net_deadline_after_ms(timeout_ms);
    dl_ptr = &deadline;
  }
  for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
    int s = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
    if (s < 0) {
      last_errno = errno;
      continue;
    }
    if (net_connect_fd_timeout(s, ai->ai_addr, ai->ai_addrlen, dl_ptr) == 0) {
      int one = 1;
      (void)setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
      fd = s;
      break;
    }
    last_errno = errno;
    close(s);
    if (dl_ptr != NULL && last_errno == ETIMEDOUT && net_remaining_ms(dl_ptr) <= 0) {
      break;
    }
  }
  freeaddrinfo(res);
  avant_gc_native_end();

  if (fd < 0) {
    net_set_errno("tcp connect", last_errno);
    g_net_status = -1;
    return NULL;
  }
  AvantNetConn *c = (AvantNetConn *)calloc(1, sizeof(AvantNetConn));
  if (!c) {
    close(fd);
    net_set_err("out of memory");
    g_net_status = -1;
    return NULL;
  }
  c->fd = fd;
  return c;
}

void *avant_net_unix_connect(const char *path, int64_t timeout_ms) {
  g_net_err[0] = 0;
  g_net_status = 0;
  size_t plen = 0;
  const char *pp = path ? avant_str_bytes(path, &plen) : NULL;
  struct sockaddr_un addr;
  if (!pp || plen == 0 || plen >= sizeof(addr.sun_path) || memchr(pp, 0, plen) != NULL) {
    net_set_err("invalid unix socket path");
    g_net_status = -1;
    return NULL;
  }
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  memcpy(addr.sun_path, pp, plen);
  addr.sun_path[plen] = 0;

  /* Pool slot already yielded by `fun blocking` in lib/std/net.av (avant_blocking_begin). */
  avant_gc_native_begin();
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    net_set_errno("unix socket", errno);
    g_net_status = -1;
    avant_gc_native_end();
    return NULL;
  }
  struct timespec deadline;
  const struct timespec *dl_ptr = NULL;
  if (timeout_ms > 0) {
    deadline = net_deadline_after_ms(timeout_ms);
    dl_ptr = &deadline;
  }
  if (net_connect_fd_timeout(fd, (struct sockaddr *)&addr, sizeof(addr), dl_ptr) < 0) {
    int saved = errno;
    close(fd);
    net_set_errno("unix connect", saved);
    g_net_status = -1;
    avant_gc_native_end();
    return NULL;
  }
  avant_gc_native_end();

  AvantNetConn *c = (AvantNetConn *)calloc(1, sizeof(AvantNetConn));
  if (!c) {
    close(fd);
    net_set_err("out of memory");
    g_net_status = -1;
    return NULL;
  }
  c->fd = fd;
  return c;
}

void *avant_net_tcp_listen(const char *host, int64_t port) {
  g_net_err[0] = 0;
  g_net_status = 0;
  if (!host || port < 0 || port > 65535) {
    net_set_err("invalid host or port");
    g_net_status = -1;
    return NULL;
  }
  size_t hlen = 0;
  const char *hp = avant_str_bytes(host, &hlen);
  if (hlen >= 256 || (hlen > 0 && memchr(hp, 0, hlen) != NULL)) {
    net_set_err("invalid host");
    g_net_status = -1;
    return NULL;
  }
  char hbuf[256];
  if (hlen == 0) {
    memcpy(hbuf, "127.0.0.1", 10);
  } else {
    memcpy(hbuf, hp, hlen);
    hbuf[hlen] = 0;
  }
  char pbuf[16];
  snprintf(pbuf, sizeof(pbuf), "%lld", (long long)port);

  /* Connect, listen, and accept entry points are declared `fun blocking` in
   * lib/std/net.av, so the FFI wrapper already yields the worker pool slot via
   * avant_blocking_begin() before entering C; only read/write (which pin GC
   * Bytes/Buf arguments in C) call avant_task_run_give()/take() directly. */
  avant_gc_native_begin();
  struct addrinfo hints;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_flags = AI_PASSIVE;
  struct addrinfo *res = NULL;
  int gai = getaddrinfo(hbuf, pbuf, &hints, &res);
  if (gai != 0 || !res) {
    snprintf(g_net_err, sizeof(g_net_err), "getaddrinfo(%s:%lld): %s", hbuf, (long long)port, gai_strerror(gai));
    g_net_status = -1;
    avant_gc_native_end();
    return NULL;
  }
  int fd = -1;
  int bound_port = (int)port;
  int last_errno = EADDRINUSE;
  for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
    int s = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, ai->ai_protocol);
    if (s < 0) {
      last_errno = errno;
      continue;
    }
    int one = 1;
    (void)setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (bind(s, ai->ai_addr, ai->ai_addrlen) == 0 && listen(s, 128) == 0) {
      struct sockaddr_storage ss;
      socklen_t slen = sizeof(ss);
      if (getsockname(s, (struct sockaddr *)&ss, &slen) == 0) {
        if (ss.ss_family == AF_INET) {
          bound_port = ntohs(((struct sockaddr_in *)&ss)->sin_port);
        } else if (ss.ss_family == AF_INET6) {
          bound_port = ntohs(((struct sockaddr_in6 *)&ss)->sin6_port);
        }
      }
      fd = s;
      break;
    }
    last_errno = errno;
    close(s);
  }
  freeaddrinfo(res);
  avant_gc_native_end();

  if (fd < 0) {
    net_set_errno("tcp listen", last_errno);
    g_net_status = -1;
    return NULL;
  }
  AvantNetListener *l = (AvantNetListener *)malloc(sizeof(AvantNetListener));
  if (!l) {
    close(fd);
    net_set_err("out of memory");
    g_net_status = -1;
    return NULL;
  }
  l->fd = fd;
  l->port = bound_port;
  return l;
}

int64_t avant_net_listener_port(void *l_ptr) {
  AvantNetListener *l = (AvantNetListener *)l_ptr;
  return l ? (int64_t)l->port : 0;
}

void *avant_net_tcp_accept_timeout(void *l_ptr, int64_t timeout_ms) {
  AvantNetListener *l = (AvantNetListener *)l_ptr;
  g_net_err[0] = 0;
  g_net_status = 0;
  if (!l || l->fd < 0) {
    net_set_err("listener is closed");
    g_net_status = -1;
    return NULL;
  }
  /* Pool slot already yielded by `fun blocking` in lib/std/net.av (avant_blocking_begin). */
  avant_gc_native_begin();
  struct timespec deadline = {0, 0};
  if (timeout_ms >= 0) {
    deadline = net_deadline_after_ms(timeout_ms);
  }
  int fd = -1;
  int saved = 0;
  for (;;) {
    fd = accept4(l->fd, NULL, NULL, SOCK_CLOEXEC);
    if (fd >= 0) {
      break;
    }
    saved = errno;
    if (saved == EINTR) {
      continue;
    }
    if (saved != EAGAIN && saved != EWOULDBLOCK) {
      break;
    }
    int poll_ms = -1;
    if (timeout_ms >= 0) {
      int64_t rem = net_remaining_ms(&deadline);
      if (rem <= 0) {
        avant_gc_native_end();
        net_set_err("accept timed out");
        g_net_status = -1;
        return NULL;
      }
      poll_ms = rem > 2147483647LL ? 2147483647 : (int)rem;
    }
    struct pollfd pfd;
    pfd.fd = l->fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    int pr = poll(&pfd, 1, poll_ms);
    if (pr == 0) {
      avant_gc_native_end();
      net_set_err("accept timed out");
      g_net_status = -1;
      return NULL;
    }
    if (pr < 0) {
      int saved_p = errno;
      if (saved_p == EINTR) {
        continue;
      }
      avant_gc_native_end();
      net_set_errno("tcp accept poll", saved_p);
      g_net_status = -1;
      return NULL;
    }
  }
  avant_gc_native_end();

  if (fd < 0) {
    net_set_errno("tcp accept", saved);
    g_net_status = -1;
    return NULL;
  }
  int one = 1;
  (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  AvantNetConn *c = (AvantNetConn *)calloc(1, sizeof(AvantNetConn));
  if (!c) {
    close(fd);
    net_set_err("out of memory");
    g_net_status = -1;
    return NULL;
  }
  c->fd = fd;
  return c;
}

void *avant_net_tcp_accept(void *l_ptr) {
  return avant_net_tcp_accept_timeout(l_ptr, -1);
}

void *avant_net_unix_listen(const char *path) {
  g_net_err[0] = 0;
  g_net_status = 0;
  if (!path || !path[0]) {
    net_set_err("unix socket path is empty");
    g_net_status = -1;
    return NULL;
  }
  size_t plen = 0;
  const char *pp = avant_str_bytes(path, &plen);
  if (memchr(pp, 0, plen) != NULL) {
    net_set_err("unix socket path contains NUL byte");
    g_net_status = -1;
    return NULL;
  }
  struct sockaddr_un addr;
  memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  if (plen >= sizeof(addr.sun_path)) {
    net_set_err("unix socket path too long");
    g_net_status = -1;
    return NULL;
  }
  memcpy(addr.sun_path, pp, plen);
  addr.sun_path[plen] = '\0';
  /* Pool slot already yielded by `fun blocking` in lib/std/net.av (avant_blocking_begin). */
  avant_gc_native_begin();
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  int saved = 0;
  if (fd >= 0) {
    struct stat st;
    if (lstat(addr.sun_path, &st) == 0 && S_ISSOCK(st.st_mode)) {
      (void)unlink(addr.sun_path);
    }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 128) != 0) {
      saved = errno;
      close(fd);
      fd = -1;
    }
  } else {
    saved = errno;
  }
  avant_gc_native_end();
  if (fd < 0) {
    net_set_errno("unix listen", saved);
    g_net_status = -1;
    return NULL;
  }
  AvantNetListener *l = (AvantNetListener *)malloc(sizeof(AvantNetListener));
  if (!l) {
    close(fd);
    net_set_err("out of memory");
    g_net_status = -1;
    return NULL;
  }
  l->fd = fd;
  l->port = 0;
  return l;
}

void *avant_net_unix_accept(void *l_ptr, int64_t timeout_ms) {
  AvantNetListener *l = (AvantNetListener *)l_ptr;
  g_net_err[0] = 0;
  g_net_status = 0;
  if (!l || l->fd < 0) {
    net_set_err("listener is closed");
    g_net_status = -1;
    return NULL;
  }
  /* Pool slot already yielded by `fun blocking` in lib/std/net.av (avant_blocking_begin). */
  avant_gc_native_begin();
  struct timespec deadline = {0, 0};
  if (timeout_ms >= 0) {
    deadline = net_deadline_after_ms(timeout_ms);
  }
  int fd = -1;
  int saved = 0;
  for (;;) {
    fd = accept4(l->fd, NULL, NULL, SOCK_CLOEXEC);
    if (fd >= 0) {
      break;
    }
    saved = errno;
    if (saved == EINTR) {
      continue;
    }
    if (saved != EAGAIN && saved != EWOULDBLOCK) {
      break;
    }
    int poll_ms = -1;
    if (timeout_ms >= 0) {
      int64_t rem = net_remaining_ms(&deadline);
      if (rem <= 0) {
        avant_gc_native_end();
        net_set_err("accept timed out");
        g_net_status = -1;
        return NULL;
      }
      poll_ms = rem > 2147483647LL ? 2147483647 : (int)rem;
    }
    struct pollfd pfd;
    pfd.fd = l->fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    int pr = poll(&pfd, 1, poll_ms);
    if (pr == 0) {
      avant_gc_native_end();
      net_set_err("accept timed out");
      g_net_status = -1;
      return NULL;
    }
    if (pr < 0) {
      int saved_p = errno;
      if (saved_p == EINTR) {
        continue;
      }
      avant_gc_native_end();
      net_set_errno("unix accept poll", saved_p);
      g_net_status = -1;
      return NULL;
    }
  }
  avant_gc_native_end();
  if (fd < 0) {
    net_set_errno("unix accept", saved);
    g_net_status = -1;
    return NULL;
  }
  AvantNetConn *c = (AvantNetConn *)calloc(1, sizeof(AvantNetConn));
  if (!c) {
    close(fd);
    net_set_err("out of memory");
    g_net_status = -1;
    return NULL;
  }
  c->fd = fd;
  return c;
}

void avant_net_listener_close(void *l_ptr) {
  AvantNetListener *l = (AvantNetListener *)l_ptr;
  if (!l) {
    return;
  }
  if (l->fd >= 0) {
    close(l->fd);
    l->fd = -1;
  }
  free(l);
}

int64_t avant_net_write_bytes(void *conn_ptr, const char *data) {
  AvantNetConn *c = (AvantNetConn *)conn_ptr;
  g_net_err[0] = 0;
  g_net_status = 0;
  if (!c || c->fd < 0) {
    net_set_err("connection is closed");
    g_net_status = -1;
    return -1;
  }
  size_t n = 0;
  const char *p = avant_str_bytes(data, &n);
  if (n == 0) {
    return 0;
  }
  avant_pin((void *)data);
  avant_task_run_give();
  avant_gc_native_begin();
  int64_t orig_timeout = c->write_timeout_ms;
  int has_deadline = orig_timeout > 0;
  struct timespec deadline = {0, 0};
  if (has_deadline) {
    deadline = net_deadline_after_ms(orig_timeout);
  }
  int timeout_adjusted = 0;
  int first_iter = 1;
  size_t sent = 0;
  int failed = 0;
  int saved = 0;
  while (sent < n) {
    if (!first_iter && has_deadline) {
      int64_t rem = net_remaining_ms(&deadline);
      if (rem <= 0) {
        saved = ETIMEDOUT;
        failed = 1;
        break;
      }
      (void)net_set_timeout_opt(c->fd, SO_SNDTIMEO, rem);
      timeout_adjusted = 1;
    }
    first_iter = 0;
    ssize_t w = send(c->fd, p + sent, n - sent, MSG_NOSIGNAL);
    if (w < 0 && errno == EINTR) {
      continue;
    }
    if (w <= 0) {
      saved = errno ? errno : EPIPE;
      failed = 1;
      break;
    }
    sent += (size_t)w;
  }
  if (timeout_adjusted) {
    (void)net_set_timeout_opt(c->fd, SO_SNDTIMEO, orig_timeout);
  }
  avant_gc_native_end();
  avant_task_run_take();
  avant_unpin((void *)data);
  if (failed) {
    net_set_errno("write", saved);
    g_net_status = -1;
    return -1;
  }
  return (int64_t)sent;
}

/* gc-lint: holds nothing (buf is C stack/heap memory; no heap ref held across alloc). */
char *avant_net_read_bytes(void *conn_ptr, int64_t max_n) {
  AvantNetConn *c = (AvantNetConn *)conn_ptr;
  g_net_err[0] = 0;
  g_net_status = 0;
  if (!c || c->fd < 0) {
    net_set_err("connection is closed");
    g_net_status = -1;
    return avant_str_empty();
  }
  if (max_n <= 0) {
    return avant_str_empty();
  }
  size_t want = (size_t)(max_n > 1048576 ? 1048576 : max_n);
  char stack_buf[8192];
  char *buf = (want <= sizeof(stack_buf)) ? stack_buf : (char *)malloc(want);
  if (!buf) {
    net_set_err("out of memory");
    g_net_status = -1;
    return avant_str_empty();
  }
  avant_task_run_give();
  avant_gc_native_begin();
  int64_t orig_timeout = c->read_timeout_ms;
  int has_deadline = orig_timeout > 0;
  struct timespec deadline = {0, 0};
  if (has_deadline) {
    deadline = net_deadline_after_ms(orig_timeout);
  }
  int timeout_adjusted = 0;
  ssize_t got;
  int saved = 0;
  for (;;) {
    got = recv(c->fd, buf, want, 0);
    if (got < 0 && errno == EINTR) {
      if (has_deadline) {
        int64_t rem = net_remaining_ms(&deadline);
        if (rem <= 0) {
          saved = ETIMEDOUT;
          break;
        }
        (void)net_set_timeout_opt(c->fd, SO_RCVTIMEO, rem);
        timeout_adjusted = 1;
      }
      continue;
    }
    saved = errno;
    break;
  }
  if (timeout_adjusted) {
    (void)net_set_timeout_opt(c->fd, SO_RCVTIMEO, orig_timeout);
  }
  avant_gc_native_end();
  avant_task_run_take();
  if (got < 0) {
    if (buf != stack_buf) {
      free(buf);
    }
    net_set_errno("read", saved);
    g_net_status = -1;
    return avant_str_empty();
  }
  if (got == 0) {
    if (buf != stack_buf) {
      free(buf);
    }
    return avant_str_empty();
  }
  char *out = avant_str_alloc((size_t)got);
  memcpy(out, buf, (size_t)got);
  out[got] = 0;
  avant_str_tag(out);
  if (buf != stack_buf) {
    free(buf);
  }
  return out;
}

int64_t avant_net_read_into(void *conn_ptr, void *buf_obj, int64_t max_n) {
  AvantNetConn *c = (AvantNetConn *)conn_ptr;
  g_net_err[0] = 0;
  g_net_status = 0;
  if (!c || c->fd < 0) {
    net_set_err("connection is closed");
    g_net_status = -1;
    return -1;
  }
  if (!buf_obj || max_n <= 0) {
    return 0;
  }
  size_t want = (size_t)(max_n > 1048576 ? 1048576 : max_n);
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &buf_obj);
  int64_t cur = avant_buf_size(buf_obj);
  avant_buf_ensure(buf_obj, cur + (int64_t)want);
  uint8_t *dst = avant_buf_bytes(buf_obj);
  if (!dst) {
    net_set_err("out of memory");
    g_net_status = -1;
    return -1;
  }
  avant_pin(dst);
  avant_task_run_give();
  avant_gc_native_begin();
  int64_t orig_timeout = c->read_timeout_ms;
  int has_deadline = orig_timeout > 0;
  struct timespec deadline = {0, 0};
  if (has_deadline) {
    deadline = net_deadline_after_ms(orig_timeout);
  }
  int timeout_adjusted = 0;
  ssize_t got;
  int saved = 0;
  for (;;) {
    got = recv(c->fd, dst + cur, want, 0);
    if (got < 0 && errno == EINTR) {
      if (has_deadline) {
        int64_t rem = net_remaining_ms(&deadline);
        if (rem <= 0) {
          saved = ETIMEDOUT;
          break;
        }
        (void)net_set_timeout_opt(c->fd, SO_RCVTIMEO, rem);
        timeout_adjusted = 1;
      }
      continue;
    }
    saved = errno;
    break;
  }
  if (timeout_adjusted) {
    (void)net_set_timeout_opt(c->fd, SO_RCVTIMEO, orig_timeout);
  }
  avant_gc_native_end();
  avant_task_run_take();
  avant_unpin(dst);
  if (got < 0) {
    net_set_errno("read_into", saved);
    g_net_status = -1;
    return -1;
  }
  if (got > 0) {
    avant_buf_set_size(buf_obj, cur + (int64_t)got);
  }
  return (int64_t)got;
}

int64_t avant_net_set_read_timeout(void *conn_ptr, int64_t ms) {
  AvantNetConn *c = (AvantNetConn *)conn_ptr;
  g_net_err[0] = 0;
  g_net_status = 0;
  if (!c || c->fd < 0) {
    net_set_err("connection is closed");
    g_net_status = -1;
    return -1;
  }
  int64_t clamped = (ms > 0) ? net_clamp_timeout_ms(ms) : 0;
  if (net_set_timeout_opt(c->fd, SO_RCVTIMEO, clamped) < 0) {
    net_set_errno("set_read_timeout", errno);
    g_net_status = -1;
    return -1;
  }
  c->read_timeout_ms = clamped;
  return 0;
}

int64_t avant_net_set_write_timeout(void *conn_ptr, int64_t ms) {
  AvantNetConn *c = (AvantNetConn *)conn_ptr;
  g_net_err[0] = 0;
  g_net_status = 0;
  if (!c || c->fd < 0) {
    net_set_err("connection is closed");
    g_net_status = -1;
    return -1;
  }
  int64_t clamped = (ms > 0) ? net_clamp_timeout_ms(ms) : 0;
  if (net_set_timeout_opt(c->fd, SO_SNDTIMEO, clamped) < 0) {
    net_set_errno("set_write_timeout", errno);
    g_net_status = -1;
    return -1;
  }
  c->write_timeout_ms = clamped;
  return 0;
}

void avant_net_conn_close(void *conn_ptr) {
  AvantNetConn *c = (AvantNetConn *)conn_ptr;
  if (!c) {
    return;
  }
  if (c->fd >= 0) {
    close(c->fd);
    c->fd = -1;
  }
  free(c);
}

/* Returns the system's hostname (gethostname), falling back to "localhost". */
/* gc-lint: holds nothing (copies C stack buffer into new Avant String). */
char *avant_net_hostname(void) {
  char buf[256];
  memset(buf, 0, sizeof(buf));
  if (gethostname(buf, sizeof(buf) - 1) != 0 || buf[0] == 0) {
    memcpy(buf, "localhost", 10);
  }
  buf[sizeof(buf) - 1] = 0;
  size_t n = strlen(buf);
  char *out = avant_str_alloc(n);
  memcpy(out, buf, n);
  out[n] = 0;
  avant_str_tag(out);
  return out;
}
