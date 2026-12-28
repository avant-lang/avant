/* std.tls's runtime: OpenSSL TLS client, server, TCP connect, and STARTTLS.
 * Built into avant_ssl.o and linked on demand with -lssl -lcrypto only when
 * a program imports std.tls (pipeline.av fill_std_link). */
#define _GNU_SOURCE
#define _DEFAULT_SOURCE

#include "avant_rt.h"
#include "avant_gc.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

typedef struct AvantTlsConn {
  int fd;
  SSL *ssl;
  SSL_CTX *ctx; /* non-NULL only when owned by this connection */
  int is_tls;
  int64_t read_timeout_ms;
  int64_t write_timeout_ms;
} AvantTlsConn;

typedef struct AvantTlsListener {
  int fd;
  int port;
  SSL_CTX *ctx;
} AvantTlsListener;

static __thread char g_ssl_err[512];
static __thread int32_t g_ssl_status;

static void set_err(const char *msg) {
  if (!msg) {
    g_ssl_err[0] = 0;
    return;
  }
  size_t n = strlen(msg);
  if (n >= sizeof(g_ssl_err)) {
    n = sizeof(g_ssl_err) - 1;
  }
  memcpy(g_ssl_err, msg, n);
  g_ssl_err[n] = 0;
}

static int ssl_has_nul(const char *s) {
  size_t len = 0;
  const char *p;
  if (!s) {
    return 0;
  }
  p = avant_str_bytes(s, &len);
  return len > 0 && memchr(p, 0, len) != NULL;
}

static void set_err_openssl(const char *fallback) {
  unsigned long e = ERR_get_error();
  if (e != 0) {
    ERR_error_string_n(e, g_ssl_err, sizeof(g_ssl_err));
  } else {
    set_err(fallback);
  }
  ERR_clear_error();
}

#define AVANT_SSL_MAX_TIMEOUT_MS 3153600000000LL
#define AVANT_SSL_MAX_TIMEOUT_SEC 3153600000LL

static void ssl_set_timeout_opt(int fd, int optname, int64_t ms) {
  struct timeval tv;
  if (ms <= 0) {
    tv.tv_sec = 0;
    tv.tv_usec = 0;
  } else {
    if (ms > AVANT_SSL_MAX_TIMEOUT_MS) {
      ms = AVANT_SSL_MAX_TIMEOUT_MS;
    }
    tv.tv_sec = (time_t)(ms / 1000);
    tv.tv_usec = (suseconds_t)((ms % 1000) * 1000);
  }
  (void)setsockopt(fd, SOL_SOCKET, optname, &tv, sizeof(tv));
}

static void set_sock_timeout(int fd, int32_t timeout_ms) {
  if (timeout_ms < 0) {
    return;
  }
  struct timeval tv;
  tv.tv_sec = timeout_ms / 1000;
  tv.tv_usec = (timeout_ms % 1000) * 1000;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

static struct timespec ssl_deadline_after_ms(int64_t ms) {
  struct timespec dl;
  if (ms < 0) {
    ms = 0;
  } else if (ms > AVANT_SSL_MAX_TIMEOUT_MS) {
    ms = AVANT_SSL_MAX_TIMEOUT_MS;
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

static int64_t ssl_remaining_ms(const struct timespec *dl) {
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

static int64_t ssl_sock_timeout_ms(int fd) {
  struct timeval rcv = {0, 0}, snd = {0, 0};
  socklen_t rlen = sizeof(rcv), slen = sizeof(snd);
  int64_t rms = 0, sms = 0;
  if (getsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rcv, &rlen) == 0) {
    if (rcv.tv_sec > AVANT_SSL_MAX_TIMEOUT_SEC) {
      rms = AVANT_SSL_MAX_TIMEOUT_MS;
    } else if (rcv.tv_sec >= 0) {
      rms = (int64_t)rcv.tv_sec * 1000LL + (int64_t)rcv.tv_usec / 1000LL;
      if (rms > AVANT_SSL_MAX_TIMEOUT_MS) {
        rms = AVANT_SSL_MAX_TIMEOUT_MS;
      }
    }
  }
  if (getsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &snd, &slen) == 0) {
    if (snd.tv_sec > AVANT_SSL_MAX_TIMEOUT_SEC) {
      sms = AVANT_SSL_MAX_TIMEOUT_MS;
    } else if (snd.tv_sec >= 0) {
      sms = (int64_t)snd.tv_sec * 1000LL + (int64_t)snd.tv_usec / 1000LL;
      if (sms > AVANT_SSL_MAX_TIMEOUT_MS) {
        sms = AVANT_SSL_MAX_TIMEOUT_MS;
      }
    }
  }
  if (rms > 0 && sms > 0) {
    return rms < sms ? rms : sms;
  }
  return rms > 0 ? rms : sms;
}

static int ssl_handshake_with_deadline(SSL *ssl, int fd, int is_server, int64_t timeout_ms) {
  int64_t budget_ms = timeout_ms > 0 ? timeout_ms : (is_server ? 30000LL : 10000LL);
  struct timespec deadline = ssl_deadline_after_ms(budget_ms);
  int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0) {
    return -1;
  }
  if (!(flags & O_NONBLOCK) && fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
    return -1;
  }
  int ret = -1;
  int saved_errno = 0;
  for (;;) {
    errno = 0;
    ERR_clear_error();
    int hs_rc = is_server ? SSL_accept(ssl) : SSL_connect(ssl);
    if (hs_rc == 1) {
      ret = 1;
      break;
    }
    int hs_err = SSL_get_error(ssl, hs_rc);
    if (hs_err == SSL_ERROR_SYSCALL && errno == EINTR) {
      if (ssl_remaining_ms(&deadline) <= 0) {
        saved_errno = ETIMEDOUT;
        break;
      }
      continue;
    }
    if (hs_err != SSL_ERROR_WANT_READ && hs_err != SSL_ERROR_WANT_WRITE) {
      saved_errno = errno;
      break;
    }
    short events = (hs_err == SSL_ERROR_WANT_READ) ? POLLIN : POLLOUT;
    for (;;) {
      int64_t rem = ssl_remaining_ms(&deadline);
      if (rem <= 0) {
        saved_errno = ETIMEDOUT;
        goto done;
      }
      int poll_ms = rem > 2147483647LL ? 2147483647 : (int)rem;
      struct pollfd pfd;
      pfd.fd = fd;
      pfd.events = events;
      pfd.revents = 0;
      int pr = poll(&pfd, 1, poll_ms);
      if (pr > 0) {
        break;
      }
      if (pr == 0) {
        saved_errno = ETIMEDOUT;
        goto done;
      }
      if (errno == EINTR) {
        continue;
      }
      saved_errno = errno;
      goto done;
    }
  }
done:
  if (!(flags & O_NONBLOCK)) {
    (void)fcntl(fd, F_SETFL, flags);
  }
  if (ret != 1 && saved_errno != 0) {
    errno = saved_errno;
  }
  return ret;
}

static int connect_with_timeout(int fd, const struct sockaddr *addr, socklen_t len, const struct timespec *deadline) {
  if (ssl_remaining_ms(deadline) <= 0) {
    errno = ETIMEDOUT;
    return -1;
  }
  int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0) {
    return -1;
  }
  if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
    return -1;
  }
  int rc = connect(fd, addr, len);
  if (rc < 0 && errno != EINPROGRESS && errno != EINTR) {
    int saved = errno;
    (void)fcntl(fd, F_SETFL, flags);
    errno = saved;
    return -1;
  }
  if (rc < 0) {
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLOUT;
    pfd.revents = 0;
    int pr;
    for (;;) {
      int64_t rem = ssl_remaining_ms(deadline);
      if (rem <= 0) {
        (void)fcntl(fd, F_SETFL, flags);
        errno = ETIMEDOUT;
        return -1;
      }
      int poll_ms = rem > 2147483647LL ? 2147483647 : (int)rem;
      pr = poll(&pfd, 1, poll_ms);
      if (pr < 0 && errno == EINTR) {
        continue;
      }
      break;
    }
    if (pr <= 0) {
      int saved = (pr == 0) ? ETIMEDOUT : errno;
      (void)fcntl(fd, F_SETFL, flags);
      errno = saved;
      return -1;
    }
    int so_err = 0;
    socklen_t slen = sizeof(so_err);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &slen) < 0 || so_err != 0) {
      int saved = so_err ? so_err : ECONNREFUSED;
      (void)fcntl(fd, F_SETFL, flags);
      errno = saved;
      return -1;
    }
  }
  (void)fcntl(fd, F_SETFL, flags);
  return 0;
}

static void ignore_sigpipe(void) {
  static int done = 0;
  if (!__atomic_load_n(&done, __ATOMIC_RELAXED)) {
    signal(SIGPIPE, SIG_IGN);
    __atomic_store_n(&done, 1, __ATOMIC_RELAXED);
  }
}

void *avant_ssl_tcp_connect(const char *host, int32_t port, int32_t timeout_ms) {
  ignore_sigpipe();
  struct addrinfo hints;
  struct addrinfo *res = NULL;
  struct addrinfo *p;
  char port_buf[16];
  int fd = -1;
  g_ssl_err[0] = 0;
  if (!host || !host[0] || ssl_has_nul(host) || port <= 0 || port > 65535) {
    set_err("invalid host or port");
    return NULL;
  }
  snprintf(port_buf, sizeof(port_buf), "%d", (int)port);
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  int gai = getaddrinfo(host, port_buf, &hints, &res);
  if (gai != 0) {
    set_err(gai_strerror(gai));
    return NULL;
  }
  int last_errno = 0;
  struct timespec deadline = ssl_deadline_after_ms(timeout_ms > 0 ? (int64_t)timeout_ms : 10000LL);
  for (p = res; p != NULL; p = p->ai_next) {
    fd = socket(p->ai_family, p->ai_socktype | SOCK_CLOEXEC, p->ai_protocol);
    if (fd < 0) {
      last_errno = errno;
      continue;
    }
    if (connect_with_timeout(fd, p->ai_addr, p->ai_addrlen, &deadline) == 0) {
      break;
    }
    last_errno = errno;
    close(fd);
    fd = -1;
    if (last_errno == ETIMEDOUT && ssl_remaining_ms(&deadline) <= 0) {
      break;
    }
  }
  freeaddrinfo(res);
  if (fd < 0) {
    set_err(strerror(last_errno ? last_errno : ECONNREFUSED));
    return NULL;
  }
  int one = 1;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  set_sock_timeout(fd, timeout_ms);
  AvantTlsConn *c = (AvantTlsConn *)calloc(1, sizeof(AvantTlsConn));
  if (!c) {
    close(fd);
    set_err("out of memory");
    return NULL;
  }
  c->fd = fd;
  c->is_tls = 0;
  if (timeout_ms > 0) {
    c->read_timeout_ms = timeout_ms;
    c->write_timeout_ms = timeout_ms;
  }
  return (void *)c;
}

static int ssl_no_passwd_cb(char *buf, int size, int rwflag, void *userdata) {
  (void)buf;
  (void)size;
  (void)rwflag;
  (void)userdata;
  return 0;
}

int32_t avant_ssl_starttls_ex(void *conn_ptr, const char *host, int32_t insecure, const char *ca_file,
                              const char *client_cert, const char *client_key) {
  AvantTlsConn *c = (AvantTlsConn *)conn_ptr;
  g_ssl_err[0] = 0;
  if (!c || c->fd < 0) {
    set_err("connection is closed");
    return -1;
  }
  if (c->is_tls) {
    return 0;
  }
  if (ssl_has_nul(host) || ssl_has_nul(ca_file) || ssl_has_nul(client_cert) || ssl_has_nul(client_key)) {
    set_err("invalid NUL byte in TLS host, CA, or client certificate path");
    return -1;
  }
  int has_ccert = client_cert && client_cert[0];
  int has_ckey = client_key && client_key[0];
  if (has_ccert != has_ckey) {
    set_err("client_cert and client_key must both be set or both be empty");
    return -1;
  }
  ERR_clear_error();
  SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
  if (!ctx) {
    set_err_openssl("SSL_CTX_new failed");
    return -1;
  }
  if (SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) != 1) {
    set_err_openssl("SSL_CTX_set_min_proto_version failed");
    SSL_CTX_free(ctx);
    return -1;
  }
  SSL_CTX_set_options(ctx, SSL_OP_NO_RENEGOTIATION);
  SSL_CTX_set_default_passwd_cb(ctx, ssl_no_passwd_cb);
  if (has_ccert) {
    if (SSL_CTX_use_certificate_chain_file(ctx, client_cert) != 1) {
      set_err_openssl("failed to load client certificate");
      SSL_CTX_free(ctx);
      return -1;
    }
    if (SSL_CTX_use_PrivateKey_file(ctx, client_key, SSL_FILETYPE_PEM) != 1) {
      set_err_openssl("failed to load client private key");
      SSL_CTX_free(ctx);
      return -1;
    }
    if (SSL_CTX_check_private_key(ctx) != 1) {
      set_err_openssl("client certificate and private key do not match");
      SSL_CTX_free(ctx);
      return -1;
    }
  }
  if (!insecure) {
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    if (ca_file && ca_file[0]) {
      if (SSL_CTX_load_verify_locations(ctx, ca_file, NULL) != 1) {
        set_err_openssl("failed to load CA file");
        SSL_CTX_free(ctx);
        return -1;
      }
    } else {
      if (SSL_CTX_set_default_verify_paths(ctx) != 1) {
        set_err_openssl("failed to load default CA paths");
        SSL_CTX_free(ctx);
        return -1;
      }
    }
  } else {
    SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);
  }
  SSL *ssl = SSL_new(ctx);
  if (!ssl) {
    set_err_openssl("SSL_new failed");
    SSL_CTX_free(ctx);
    return -1;
  }
  if ((!host || !host[0]) && !insecure) {
    set_err("TLS hostname verification requires a non-empty host");
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    return -1;
  }
  if (host && host[0]) {
    /* Use OpenSSL's a2i_IPADDRESS instead of glibc inet_pton so fortified builds
     * on newer glibc do not emit __inet_pton_chk@GLIBC_2.41 into avant_ssl.o. */
    ASN1_OCTET_STRING *ip = a2i_IPADDRESS(host);
    int is_ip = ip != NULL;
    if (ip) {
      ASN1_OCTET_STRING_free(ip);
    } else {
      ERR_clear_error();
    }
    if (!is_ip) {
      if (SSL_set_tlsext_host_name(ssl, host) != 1) {
        set_err_openssl("SSL_set_tlsext_host_name failed");
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        return -1;
      }
    }
    if (!insecure) {
      int ok = is_ip
        ? X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), host)
        : SSL_set1_host(ssl, host);
      if (ok != 1) {
        set_err_openssl(is_ip ? "X509_VERIFY_PARAM_set1_ip_asc failed" : "SSL_set1_host failed");
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        return -1;
      }
    }
  }
  if (SSL_set_fd(ssl, c->fd) != 1) {
    set_err_openssl("SSL_set_fd failed");
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    return -1;
  }
  int64_t hs_timeout_ms = ssl_sock_timeout_ms(c->fd);
  int hs_rc = ssl_handshake_with_deadline(ssl, c->fd, 0, hs_timeout_ms);
  if (hs_rc != 1) {
    if (errno == ETIMEDOUT) {
      set_err("TLS handshake timed out");
    } else {
      set_err_openssl("TLS handshake failed");
    }
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    return -1;
  }
  c->ctx = ctx;
  c->ssl = ssl;
  c->is_tls = 1;
  return 0;
}

int32_t avant_ssl_starttls(void *conn_ptr, const char *host, int32_t insecure, const char *ca_file) {
  return avant_ssl_starttls_ex(conn_ptr, host, insecure, ca_file, NULL, NULL);
}

void *avant_ssl_listen_ex(const char *host, int32_t port, const char *cert_path, const char *key_path,
                          const char *client_ca) {
  ignore_sigpipe();
  g_ssl_err[0] = 0;
  if (!cert_path || !cert_path[0] || !key_path || !key_path[0] ||
      ssl_has_nul(host) || ssl_has_nul(cert_path) || ssl_has_nul(key_path) || ssl_has_nul(client_ca) ||
      port < 0 || port > 65535) {
    set_err("invalid listen arguments");
    return NULL;
  }
  ERR_clear_error();
  SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
  if (!ctx) {
    set_err_openssl("SSL_CTX_new failed");
    return NULL;
  }
  if (SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) != 1) {
    set_err_openssl("SSL_CTX_set_min_proto_version failed");
    SSL_CTX_free(ctx);
    return NULL;
  }
  SSL_CTX_set_options(ctx, SSL_OP_NO_RENEGOTIATION);
  SSL_CTX_set_default_passwd_cb(ctx, ssl_no_passwd_cb);
  if (SSL_CTX_use_certificate_chain_file(ctx, cert_path) != 1) {
    set_err_openssl("failed to load certificate");
    SSL_CTX_free(ctx);
    return NULL;
  }
  if (SSL_CTX_use_PrivateKey_file(ctx, key_path, SSL_FILETYPE_PEM) != 1) {
    set_err_openssl("failed to load private key");
    SSL_CTX_free(ctx);
    return NULL;
  }
  if (SSL_CTX_check_private_key(ctx) != 1) {
    set_err_openssl("certificate and private key do not match");
    SSL_CTX_free(ctx);
    return NULL;
  }
  if (client_ca && client_ca[0]) {
    if (SSL_CTX_load_verify_locations(ctx, client_ca, NULL) != 1) {
      set_err_openssl("failed to load client CA file");
      SSL_CTX_free(ctx);
      return NULL;
    }
    STACK_OF(X509_NAME) *ca_names = SSL_load_client_CA_file(client_ca);
    if (!ca_names) {
      set_err_openssl("failed to load client CA list");
      SSL_CTX_free(ctx);
      return NULL;
    }
    SSL_CTX_set_client_CA_list(ctx, ca_names);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, NULL);
  }
  struct addrinfo hints, *res = NULL, *rp;
  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_flags = AI_PASSIVE;
  char port_buf[16];
  snprintf(port_buf, sizeof(port_buf), "%d", port);
  const char *node = (host && host[0]) ? host : NULL;
  int gai = getaddrinfo(node, port_buf, &hints, &res);
  if (gai != 0 || !res) {
    set_err(gai != 0 ? gai_strerror(gai) : "invalid bind host");
    SSL_CTX_free(ctx);
    return NULL;
  }
  int fd = -1;
  int last_err = 0;
  for (rp = res; rp; rp = rp->ai_next) {
    int s = socket(rp->ai_family, rp->ai_socktype | SOCK_CLOEXEC, rp->ai_protocol);
    if (s < 0) {
      last_err = errno;
      continue;
    }
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (bind(s, rp->ai_addr, rp->ai_addrlen) == 0 && listen(s, 128) == 0) {
      fd = s;
      break;
    }
    last_err = errno;
    close(s);
  }
  freeaddrinfo(res);
  if (fd < 0) {
    set_err(strerror(last_err ? last_err : EADDRNOTAVAIL));
    SSL_CTX_free(ctx);
    return NULL;
  }
  struct sockaddr_storage bound;
  socklen_t blen = sizeof(bound);
  int actual_port = port;
  if (getsockname(fd, (struct sockaddr *)&bound, &blen) == 0) {
    if (bound.ss_family == AF_INET) {
      actual_port = (int)ntohs(((struct sockaddr_in *)&bound)->sin_port);
    } else if (bound.ss_family == AF_INET6) {
      actual_port = (int)ntohs(((struct sockaddr_in6 *)&bound)->sin6_port);
    }
  }
  AvantTlsListener *l = (AvantTlsListener *)calloc(1, sizeof(AvantTlsListener));
  if (!l) {
    close(fd);
    SSL_CTX_free(ctx);
    set_err("out of memory");
    return NULL;
  }
  l->fd = fd;
  l->port = actual_port;
  l->ctx = ctx;
  return (void *)l;
}

void *avant_ssl_listen(const char *host, int32_t port, const char *cert_path, const char *key_path) {
  return avant_ssl_listen_ex(host, port, cert_path, key_path, NULL);
}

int32_t avant_ssl_listener_port(void *listener_ptr) {
  AvantTlsListener *l = (AvantTlsListener *)listener_ptr;
  return l ? (int32_t)l->port : 0;
}

void *avant_ssl_accept(void *listener_ptr) {
  AvantTlsListener *l = (AvantTlsListener *)listener_ptr;
  g_ssl_err[0] = 0;
  if (!l || l->fd < 0) {
    set_err("listener is closed");
    return NULL;
  }
  int cfd;
  do {
    cfd = accept4(l->fd, NULL, NULL, SOCK_CLOEXEC);
  } while (cfd < 0 && errno == EINTR);
  if (cfd < 0) {
    set_err(strerror(errno));
    return NULL;
  }
  int one = 1;
  setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  SSL *ssl = SSL_new(l->ctx);
  if (!ssl) {
    set_err_openssl("SSL_new failed");
    close(cfd);
    return NULL;
  }
  if (SSL_set_fd(ssl, cfd) != 1) {
    set_err_openssl("SSL_set_fd failed");
    SSL_free(ssl);
    close(cfd);
    return NULL;
  }
  /* Enforce a single monotonic deadline for the entire TLS handshake. */
  int hs_rc = ssl_handshake_with_deadline(ssl, cfd, 1, 30000);
  if (hs_rc != 1) {
    if (errno == ETIMEDOUT) {
      set_err("TLS accept handshake timed out");
    } else {
      set_err_openssl("TLS accept handshake failed");
    }
    SSL_free(ssl);
    close(cfd);
    return NULL;
  }
  AvantTlsConn *c = (AvantTlsConn *)calloc(1, sizeof(AvantTlsConn));
  if (!c) {
    SSL_free(ssl);
    close(cfd);
    set_err("out of memory");
    return NULL;
  }
  c->fd = cfd;
  c->ssl = ssl;
  c->ctx = NULL; /* owned by listener */
  c->is_tls = 1;
  return (void *)c;
}

void avant_ssl_listener_close(void *listener_ptr) {
  AvantTlsListener *l = (AvantTlsListener *)listener_ptr;
  if (!l) {
    return;
  }
  if (l->fd >= 0) {
    shutdown(l->fd, SHUT_RDWR);
    close(l->fd);
    l->fd = -1;
  }
  if (l->ctx) {
    SSL_CTX_free(l->ctx);
    l->ctx = NULL;
  }
  free(l);
}

void avant_ssl_conn_close(void *conn_ptr) {
  AvantTlsConn *c = (AvantTlsConn *)conn_ptr;
  if (!c) {
    return;
  }
  if (c->ssl) {
    if (c->fd >= 0) {
      int flags = fcntl(c->fd, F_GETFL, 0);
      if (flags >= 0 && !(flags & O_NONBLOCK)) {
        (void)fcntl(c->fd, F_SETFL, flags | O_NONBLOCK);
      }
    }
    (void)SSL_shutdown(c->ssl);
    SSL_free(c->ssl);
    c->ssl = NULL;
  }
  if (c->ctx) {
    SSL_CTX_free(c->ctx);
    c->ctx = NULL;
  }
  if (c->fd >= 0) {
    close(c->fd);
    c->fd = -1;
  }
  free(c);
}

/* Accepts a plain TCP connection on a listener (for STARTTLS server testing). */
void *avant_ssl_accept_plain(void *listener_ptr) {
  AvantTlsListener *l = (AvantTlsListener *)listener_ptr;
  g_ssl_err[0] = 0;
  if (!l || l->fd < 0) {
    set_err("listener is closed");
    return NULL;
  }
  int cfd;
  do {
    cfd = accept4(l->fd, NULL, NULL, SOCK_CLOEXEC);
  } while (cfd < 0 && errno == EINTR);
  if (cfd < 0) {
    set_err(strerror(errno));
    return NULL;
  }
  int one = 1;
  setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  AvantTlsConn *c = (AvantTlsConn *)calloc(1, sizeof(AvantTlsConn));
  if (!c) {
    close(cfd);
    set_err("out of memory");
    return NULL;
  }
  c->fd = cfd;
  c->is_tls = 0;
  return (void *)c;
}

int32_t avant_ssl_server_starttls(void *conn_ptr, void *listener_ptr) {
  AvantTlsConn *c = (AvantTlsConn *)conn_ptr;
  AvantTlsListener *l = (AvantTlsListener *)listener_ptr;
  g_ssl_err[0] = 0;
  if (!c || c->fd < 0 || !l || !l->ctx) {
    set_err("invalid connection or listener");
    return -1;
  }
  if (c->is_tls) {
    return 0;
  }
  SSL *ssl = SSL_new(l->ctx);
  if (!ssl) {
    set_err_openssl("SSL_new failed");
    return -1;
  }
  if (SSL_set_fd(ssl, c->fd) != 1) {
    set_err_openssl("SSL_set_fd failed");
    SSL_free(ssl);
    return -1;
  }
  int64_t hs_timeout_ms = ssl_sock_timeout_ms(c->fd);
  int hs_rc = ssl_handshake_with_deadline(ssl, c->fd, 1, hs_timeout_ms);
  if (hs_rc != 1) {
    if (errno == ETIMEDOUT) {
      set_err("TLS server STARTTLS handshake timed out");
    } else {
      set_err_openssl("TLS server STARTTLS handshake failed");
    }
    SSL_free(ssl);
    return -1;
  }
  c->ssl = ssl;
  c->is_tls = 1;
  return 0;
}

static int ssl_poll_with_deadline(int fd, short events, const struct timespec *deadline, int *saved_errno) {
  for (;;) {
    int64_t rem = ssl_remaining_ms(deadline);
    if (rem <= 0) {
      *saved_errno = ETIMEDOUT;
      return -1;
    }
    int poll_ms = rem > 2147483647LL ? 2147483647 : (int)rem;
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = events;
    pfd.revents = 0;
    int pr = poll(&pfd, 1, poll_ms);
    if (pr > 0) {
      return 0;
    }
    if (pr == 0) {
      *saved_errno = ETIMEDOUT;
      return -1;
    }
    if (errno == EINTR) {
      continue;
    }
    *saved_errno = errno;
    return -1;
  }
}

static ssize_t ssl_read_tls_native(AvantTlsConn *c, void *dst, size_t want,
                                   int has_deadline, const struct timespec *deadline) {
  if (!has_deadline) {
    ssize_t got = 0;
    for (;;) {
      errno = 0;
      ERR_clear_error();
      got = (ssize_t)SSL_read(c->ssl, dst, (int)want);
      if (got > 0) {
        return got;
      }
      int err = SSL_get_error(c->ssl, (int)got);
      if ((err == SSL_ERROR_SYSCALL || err == SSL_ERROR_WANT_READ ||
           err == SSL_ERROR_WANT_WRITE) && errno == EINTR) {
        continue;
      }
      if (err == SSL_ERROR_ZERO_RETURN) {
        return 0;
      }
      if ((err == SSL_ERROR_SYSCALL || err == SSL_ERROR_WANT_READ ||
           err == SSL_ERROR_WANT_WRITE) && errno != 0) {
        set_err(strerror(errno));
      } else {
        set_err_openssl("TLS read failed (unexpected EOF or protocol error)");
      }
      g_ssl_status = -1;
      return -1;
    }
  }

  int orig_flags = fcntl(c->fd, F_GETFL, 0);
  if (orig_flags < 0) {
    set_err(strerror(errno));
    g_ssl_status = -1;
    return -1;
  }
  int nonblock_set = 0;
  if (!(orig_flags & O_NONBLOCK)) {
    if (fcntl(c->fd, F_SETFL, orig_flags | O_NONBLOCK) < 0) {
      set_err(strerror(errno));
      g_ssl_status = -1;
      return -1;
    }
    nonblock_set = 1;
  }

  ssize_t got = 0;
  for (;;) {
    errno = 0;
    ERR_clear_error();
    got = (ssize_t)SSL_read(c->ssl, dst, (int)want);
    if (got > 0) {
      break;
    }
    int err = SSL_get_error(c->ssl, (int)got);
    if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
      short events = (err == SSL_ERROR_WANT_READ) ? POLLIN : POLLOUT;
      int poll_err = 0;
      if (ssl_poll_with_deadline(c->fd, events, deadline, &poll_err) < 0) {
        set_err(strerror(poll_err ? poll_err : ETIMEDOUT));
        g_ssl_status = -1;
        got = -1;
        break;
      }
      continue;
    }
    if (err == SSL_ERROR_SYSCALL && errno == EINTR) {
      if (ssl_remaining_ms(deadline) <= 0) {
        set_err(strerror(ETIMEDOUT));
        g_ssl_status = -1;
        got = -1;
        break;
      }
      continue;
    }
    if (err == SSL_ERROR_ZERO_RETURN) {
      got = 0;
    } else if (err == SSL_ERROR_SYSCALL && errno != 0) {
      set_err(strerror(errno));
      g_ssl_status = -1;
      got = -1;
    } else {
      set_err_openssl("TLS read failed (unexpected EOF or protocol error)");
      g_ssl_status = -1;
      got = -1;
    }
    break;
  }

  if (nonblock_set) {
    (void)fcntl(c->fd, F_SETFL, orig_flags);
  }
  return got;
}

int64_t avant_ssl_write_bytes(void *conn_ptr, const char *data) {
  AvantTlsConn *c = (AvantTlsConn *)conn_ptr;
  g_ssl_err[0] = 0;
  g_ssl_status = 0;
  if (!c || c->fd < 0) {
    set_err("connection is closed");
    g_ssl_status = -1;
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
    deadline = ssl_deadline_after_ms(orig_timeout);
  }
  int orig_flags = -1;
  int nonblock_set = 0;
  int timeout_adjusted = 0;
  int first_iter = 1;
  size_t sent = 0;
  int failed = 0;
  if (c->is_tls && has_deadline) {
    orig_flags = fcntl(c->fd, F_GETFL, 0);
    if (orig_flags < 0) {
      set_err(strerror(errno));
      failed = 1;
    } else if (!(orig_flags & O_NONBLOCK)) {
      if (fcntl(c->fd, F_SETFL, orig_flags | O_NONBLOCK) < 0) {
        set_err(strerror(errno));
        failed = 1;
      } else {
        nonblock_set = 1;
      }
    }
  }
  while (!failed && sent < n) {
    if (!first_iter && has_deadline) {
      int64_t rem = ssl_remaining_ms(&deadline);
      if (rem <= 0) {
        set_err(strerror(ETIMEDOUT));
        failed = 1;
        break;
      }
      if (!c->is_tls) {
        ssl_set_timeout_opt(c->fd, SO_SNDTIMEO, rem);
        timeout_adjusted = 1;
      }
    }
    first_iter = 0;
    ssize_t w;
    if (c->is_tls) {
      int chunk = (n - sent > 65536) ? 65536 : (int)(n - sent);
      errno = 0;
      ERR_clear_error();
      w = (ssize_t)SSL_write(c->ssl, p + sent, chunk);
      if (w <= 0) {
        int serr = SSL_get_error(c->ssl, (int)w);
        if (has_deadline && (serr == SSL_ERROR_WANT_READ || serr == SSL_ERROR_WANT_WRITE)) {
          short events = (serr == SSL_ERROR_WANT_READ) ? POLLIN : POLLOUT;
          int poll_err = 0;
          if (ssl_poll_with_deadline(c->fd, events, &deadline, &poll_err) < 0) {
            set_err(strerror(poll_err ? poll_err : ETIMEDOUT));
            failed = 1;
            break;
          }
          continue;
        }
        if ((serr == SSL_ERROR_SYSCALL || serr == SSL_ERROR_WANT_READ ||
             serr == SSL_ERROR_WANT_WRITE) && errno == EINTR) {
          continue;
        }
        if ((serr == SSL_ERROR_SYSCALL || serr == SSL_ERROR_WANT_WRITE ||
             serr == SSL_ERROR_WANT_READ) && errno != 0) {
          set_err(strerror(errno));
        } else {
          set_err_openssl("TLS write failed");
        }
        failed = 1;
        break;
      }
    } else {
      w = send(c->fd, p + sent, n - sent, MSG_NOSIGNAL);
      if (w < 0 && errno == EINTR) {
        continue;
      }
      if (w <= 0) {
        set_err(strerror(errno ? errno : EPIPE));
        failed = 1;
        break;
      }
    }
    sent += (size_t)w;
  }
  if (nonblock_set) {
    (void)fcntl(c->fd, F_SETFL, orig_flags);
  }
  if (timeout_adjusted) {
    ssl_set_timeout_opt(c->fd, SO_SNDTIMEO, orig_timeout);
  }
  avant_gc_native_end();
  avant_task_run_take();
  avant_unpin((void *)data);
  if (failed) {
    g_ssl_status = -1;
    return -1;
  }
  return (int64_t)sent;
}

/* gc-lint: holds nothing (buf is C stack/heap memory; no heap ref held across alloc). */
char *avant_ssl_read_bytes(void *conn_ptr, int64_t max_n) {
  AvantTlsConn *c = (AvantTlsConn *)conn_ptr;
  g_ssl_err[0] = 0;
  g_ssl_status = 0;
  if (!c || c->fd < 0) {
    set_err("connection is closed");
    g_ssl_status = -1;
    return avant_str_empty();
  }
  if (max_n <= 0) {
    return avant_str_empty();
  }
  size_t want = (size_t)(max_n > 1048576 ? 1048576 : max_n);
  char stack_buf[8192];
  char *buf = (want <= sizeof(stack_buf)) ? stack_buf : (char *)malloc(want);
  if (!buf) {
    set_err("out of memory");
    g_ssl_status = -1;
    return avant_str_empty();
  }
  avant_task_run_give();
  avant_gc_native_begin();
  int64_t orig_timeout = c->read_timeout_ms;
  int has_deadline = orig_timeout > 0;
  struct timespec deadline = {0, 0};
  if (has_deadline) {
    deadline = ssl_deadline_after_ms(orig_timeout);
  }
  int timeout_adjusted = 0;
  ssize_t got = 0;
  if (c->is_tls) {
    got = ssl_read_tls_native(c, buf, want, has_deadline, &deadline);
  } else {
    for (;;) {
      got = recv(c->fd, buf, want, 0);
      if (got < 0 && errno == EINTR) {
        if (has_deadline) {
          int64_t rem = ssl_remaining_ms(&deadline);
          if (rem <= 0) {
            errno = ETIMEDOUT;
            break;
          }
          ssl_set_timeout_opt(c->fd, SO_RCVTIMEO, rem);
          timeout_adjusted = 1;
        }
        continue;
      }
      break;
    }
    if (got < 0) {
      set_err(strerror(errno));
      g_ssl_status = -1;
    }
  }
  if (timeout_adjusted) {
    ssl_set_timeout_opt(c->fd, SO_RCVTIMEO, orig_timeout);
  }
  avant_gc_native_end();
  avant_task_run_take();
  if (g_ssl_status != 0 || got <= 0) {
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

int64_t avant_ssl_read_into(void *conn_ptr, void *buf_obj, int64_t max_n) {
  AvantTlsConn *c = (AvantTlsConn *)conn_ptr;
  g_ssl_err[0] = 0;
  g_ssl_status = 0;
  if (!c || c->fd < 0) {
    set_err("connection is closed");
    g_ssl_status = -1;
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
    set_err("out of memory");
    g_ssl_status = -1;
    return -1;
  }
  avant_pin(dst);
  avant_task_run_give();
  avant_gc_native_begin();
  int64_t orig_timeout = c->read_timeout_ms;
  int has_deadline = orig_timeout > 0;
  struct timespec deadline = {0, 0};
  if (has_deadline) {
    deadline = ssl_deadline_after_ms(orig_timeout);
  }
  int timeout_adjusted = 0;
  ssize_t got = 0;
  if (c->is_tls) {
    got = ssl_read_tls_native(c, dst + cur, want, has_deadline, &deadline);
  } else {
    for (;;) {
      got = recv(c->fd, dst + cur, want, 0);
      if (got < 0 && errno == EINTR) {
        if (has_deadline) {
          int64_t rem = ssl_remaining_ms(&deadline);
          if (rem <= 0) {
            errno = ETIMEDOUT;
            break;
          }
          ssl_set_timeout_opt(c->fd, SO_RCVTIMEO, rem);
          timeout_adjusted = 1;
        }
        continue;
      }
      break;
    }
    if (got < 0) {
      set_err(strerror(errno));
      g_ssl_status = -1;
    }
  }
  if (timeout_adjusted) {
    ssl_set_timeout_opt(c->fd, SO_RCVTIMEO, orig_timeout);
  }
  avant_gc_native_end();
  avant_task_run_take();
  avant_unpin(dst);
  if (g_ssl_status != 0) {
    return -1;
  }
  if (got > 0) {
    avant_buf_set_size(buf_obj, cur + (int64_t)got);
  }
  return (int64_t)got;
}

int32_t avant_ssl_take_status(void) {
  int32_t s = g_ssl_status;
  g_ssl_status = 0;
  return s;
}

char *avant_ssl_last_err(void) {
  return avant_str_from_c_nul(g_ssl_err);
}

int32_t avant_ssl_set_timeouts(void *conn_ptr, int32_t read_ms, int32_t write_ms) {
  AvantTlsConn *c = (AvantTlsConn *)conn_ptr;
  g_ssl_err[0] = 0;
  if (!c || c->fd < 0) {
    set_err("connection is closed");
    return -1;
  }
  if (read_ms >= 0) {
    struct timeval tv;
    tv.tv_sec = read_ms / 1000;
    tv.tv_usec = (read_ms % 1000) * 1000;
    if (setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0) {
      set_err(strerror(errno));
      return -1;
    }
    c->read_timeout_ms = read_ms;
  }
  if (write_ms >= 0) {
    struct timeval tv;
    tv.tv_sec = write_ms / 1000;
    tv.tv_usec = (write_ms % 1000) * 1000;
    if (setsockopt(c->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) != 0) {
      set_err(strerror(errno));
      return -1;
    }
    c->write_timeout_ms = write_ms;
  }
  return 0;
}

/* RFC 6455 Sec-WebSocket-Accept: base64(sha1(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")). */
char *avant_ssl_ws_accept_key(const char *client_key) {
  static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
  size_t klen = 0;
  const char *kp = avant_str_bytes(client_key, &klen);
  size_t total = klen + (sizeof(guid) - 1);
  char stack_in[128];
  char *in = (total <= sizeof(stack_in)) ? stack_in : (char *)malloc(total);
  if (!in) {
    return avant_str_empty();
  }
  if (klen > 0) {
    memcpy(in, kp, klen);
  }
  memcpy(in + klen, guid, sizeof(guid) - 1);
  unsigned char sha[20];
  unsigned int shalen = 0;
  int ok = EVP_Digest(in, total, sha, &shalen, EVP_sha1(), NULL);
  if (in != stack_in) {
    free(in);
  }
  if (ok != 1 || shalen != 20) {
    return avant_str_empty();
  }
  unsigned char b64[32];
  int blen = EVP_EncodeBlock(b64, sha, 20);
  if (blen <= 0) {
    return avant_str_empty();
  }
  return avant_str_from_c((const char *)b64, (avant_int)blen);
}
