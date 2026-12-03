#define _GNU_SOURCE
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int64_t now_us(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}

static int make_listener(int *out_port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  bind(fd, (struct sockaddr *)&addr, sizeof(addr));
  listen(fd, 128);
  socklen_t len = sizeof(addr);
  getsockname(fd, (struct sockaddr *)&addr, &len);
  *out_port = ntohs(addr.sin_port);
  return fd;
}

static int tcp_connect(int port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  int one = 1;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons((uint16_t)port);
  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    close(fd);
    return -1;
  }
  return fd;
}

static SSL_CTX *make_server_ctx(const char *cert, const char *key) {
  SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
  SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
  SSL_CTX_use_certificate_chain_file(ctx, cert);
  SSL_CTX_use_PrivateKey_file(ctx, key, SSL_FILETYPE_PEM);
  return ctx;
}

static SSL *client_connect(int port, const char *ca_file, SSL_CTX **out_ctx, int *out_fd) {
  int fd = tcp_connect(port);
  SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
  SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
  SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
  SSL_CTX_load_verify_locations(ctx, ca_file, NULL);
  SSL *ssl = SSL_new(ctx);
  SSL_set_tlsext_host_name(ssl, "127.0.0.1");
  SSL_set1_host(ssl, "127.0.0.1");
  SSL_set_fd(ssl, fd);
  SSL_connect(ssl);
  *out_ctx = ctx;
  *out_fd = fd;
  return ssl;
}

typedef struct {
  int port;
  const char *cert;
  int64_t result;
} ThreadArg;

static void *bulk_client(void *p) {
  ThreadArg *a = (ThreadArg *)p;
  SSL_CTX *ctx = NULL;
  int fd = -1;
  SSL *ssl = client_connect(a->port, a->cert, &ctx, &fd);
  char buf[65536];
  int64_t total = 128LL * 1024 * 1024;
  int64_t got = 0;
  while (got < total) {
    int r = SSL_read(ssl, buf, sizeof(buf));
    if (r <= 0) break;
    got += r;
  }
  SSL_shutdown(ssl);
  SSL_free(ssl);
  SSL_CTX_free(ctx);
  close(fd);
  a->result = got;
  return NULL;
}

static void *hs_client(void *p) {
  ThreadArg *a = (ThreadArg *)p;
  int64_t ok = 0;
  char buf[16];
  for (int i = 0; i < 200; i++) {
    SSL_CTX *ctx = NULL;
    int fd = -1;
    SSL *ssl = client_connect(a->port, a->cert, &ctx, &fd);
    SSL_write(ssl, "ping", 4);
    int r = SSL_read(ssl, buf, sizeof(buf));
    if (r == 4) ok++;
    SSL_shutdown(ssl);
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    close(fd);
  }
  a->result = ok;
  return NULL;
}

static void *echo_client(void *p) {
  ThreadArg *a = (ThreadArg *)p;
  SSL_CTX *ctx = NULL;
  int fd = -1;
  SSL *ssl = client_connect(a->port, a->cert, &ctx, &fd);
  char msg[64];
  char buf[64];
  memset(msg, 'X', sizeof(msg));
  int64_t ok = 0;
  for (int i = 0; i < 5000; i++) {
    SSL_write(ssl, msg, 64);
    int got = 0;
    while (got < 64) {
      int r = SSL_read(ssl, buf + got, 64 - got);
      if (r <= 0) break;
      got += r;
    }
    if (got == 64) ok++;
  }
  SSL_shutdown(ssl);
  SSL_free(ssl);
  SSL_CTX_free(ctx);
  close(fd);
  a->result = ok;
  return NULL;
}

int main(int argc, char **argv) {
  if (argc < 3) return 1;
  const char *cert = argv[1];
  const char *key = argv[2];
  int64_t t_total = now_us();

  /* 1. bulk */
  int port = 0;
  int lfd = make_listener(&port);
  SSL_CTX *sctx = make_server_ctx(cert, key);
  ThreadArg a1 = {port, cert, 0};
  pthread_t th1;
  int64_t t0 = now_us();
  pthread_create(&th1, NULL, bulk_client, &a1);
  int cfd = accept(lfd, NULL, NULL);
  int one = 1;
  setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  SSL *ssl = SSL_new(sctx);
  SSL_set_fd(ssl, cfd);
  SSL_accept(ssl);
  char chunk[16384];
  memset(chunk, 'A', sizeof(chunk));
  int64_t total_bytes = 128LL * 1024 * 1024;
  int64_t sent = 0;
  while (sent < total_bytes) {
    int w = SSL_write(ssl, chunk, sizeof(chunk));
    if (w <= 0) break;
    sent += w;
  }
  SSL_shutdown(ssl);
  SSL_free(ssl);
  close(cfd);
  pthread_join(th1, NULL);
  int64_t t_bulk = now_us() - t0;
  SSL_CTX_free(sctx);
  close(lfd);

  /* 2. handshakes */
  lfd = make_listener(&port);
  sctx = make_server_ctx(cert, key);
  ThreadArg a2 = {port, cert, 0};
  pthread_t th2;
  t0 = now_us();
  pthread_create(&th2, NULL, hs_client, &a2);
  char sbuf[16];
  for (int i = 0; i < 200; i++) {
    cfd = accept(lfd, NULL, NULL);
    setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    ssl = SSL_new(sctx);
    SSL_set_fd(ssl, cfd);
    SSL_accept(ssl);
    SSL_read(ssl, sbuf, sizeof(sbuf));
    SSL_write(ssl, "pong", 4);
    SSL_shutdown(ssl);
    SSL_free(ssl);
    close(cfd);
  }
  pthread_join(th2, NULL);
  int64_t t_hs = now_us() - t0;
  SSL_CTX_free(sctx);
  close(lfd);

  /* 3. echo_small */
  lfd = make_listener(&port);
  sctx = make_server_ctx(cert, key);
  ThreadArg a3 = {port, cert, 0};
  pthread_t th3;
  t0 = now_us();
  pthread_create(&th3, NULL, echo_client, &a3);
  cfd = accept(lfd, NULL, NULL);
  setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  ssl = SSL_new(sctx);
  SSL_set_fd(ssl, cfd);
  SSL_accept(ssl);
  char msg[64];
  char rbuf[64];
  memset(msg, 'X', sizeof(msg));
  for (int i = 0; i < 5000; i++) {
    int got = 0;
    while (got < 64) {
      int r = SSL_read(ssl, rbuf + got, 64 - got);
      if (r <= 0) break;
      got += r;
    }
    SSL_write(ssl, msg, 64);
  }
  SSL_shutdown(ssl);
  SSL_free(ssl);
  close(cfd);
  pthread_join(th3, NULL);
  int64_t t_echo = now_us() - t0;
  SSL_CTX_free(sctx);
  close(lfd);

  int64_t total = now_us() - t_total;
  printf("bulk_bytes=%lld hs_ok=%lld echo_ok=%lld bulk_ms=%lld hs_ms=%lld echo_ms=%lld total_ms=%lld\n",
         (long long)a1.result, (long long)a2.result, (long long)a3.result,
         (long long)(t_bulk / 1000), (long long)(t_hs / 1000),
         (long long)(t_echo / 1000), (long long)(total / 1000));
  return 0;
}
