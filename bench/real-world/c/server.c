// Real World HTTP JSON routing API server (C: epoll + SO_REUSEPORT + yyjson).
// Usage: rw_c_srv [port]
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <yyjson.h>

static _Atomic int g_stop = 0;

static void set_nb(int fd) {
  int f = fcntl(fd, F_GETFL, 0);
  if (f >= 0) fcntl(fd, F_SETFL, f | O_NONBLOCK);
}

static int handle_req(int fd, const char *buf, ssize_t n) {
  char out[512];
  int olen = 0;
  if (n >= 14 && memcmp(buf, "GET /health ", 12) == 0) {
    olen = snprintf(out, sizeof out,
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 15\r\n\r\n{\"status\":\"ok\"}");
  } else if (n >= 12 && memcmp(buf, "GET /users/", 11) == 0) {
    const char *p = buf + 11;
    int64_t id = 0;
    while (p < buf + n && *p >= '0' && *p <= '9') { id = id * 10 + (*p - '0'); p++; }
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    char name[48];
    snprintf(name, sizeof name, "user_%lld", (long long)id);
    yyjson_mut_obj_add_sint(doc, root, "id", id);
    yyjson_mut_obj_add_str(doc, root, "name", name);
    yyjson_mut_obj_add_bool(doc, root, "active", true);
    yyjson_mut_obj_add_sint(doc, root, "score", 985);
    size_t jlen = 0;
    char *js = yyjson_mut_write(doc, 0, &jlen);
    olen = snprintf(out, sizeof out,
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n\r\n%.*s",
        jlen, (int)jlen, js);
    free(js);
    yyjson_mut_doc_free(doc);
  } else if (n >= 10 && memcmp(buf, "POST /sum ", 10) == 0) {
    const char *body = strstr(buf, "\r\n\r\n");
    int64_t a = 0, b = 0;
    if (body) {
      body += 4;
      yyjson_doc *doc = yyjson_read(body, (size_t)(buf + n - body), 0);
      if (doc) {
        yyjson_val *root = yyjson_doc_get_root(doc);
        a = yyjson_get_sint(yyjson_obj_get(root, "a"));
        b = yyjson_get_sint(yyjson_obj_get(root, "b"));
        yyjson_doc_free(doc);
      }
    }
    char jb[64];
    int jlen = snprintf(jb, sizeof jb, "{\"sum\":%lld}", (long long)(a + b));
    olen = snprintf(out, sizeof out,
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\n\r\n%s", jlen, jb);
  } else if (n >= 12 && memcmp(buf, "GET /quit ", 10) == 0) {
    olen = snprintf(out, sizeof out, "HTTP/1.1 200 OK\r\nContent-Length: 3\r\nConnection: close\r\n\r\nbye");
    (void)write(fd, out, (size_t)olen);
    atomic_store(&g_stop, 1);
    return 1;
  } else {
    olen = snprintf(out, sizeof out, "HTTP/1.1 404 Not Found\r\nContent-Length: 9\r\n\r\nnot found");
  }
  (void)write(fd, out, (size_t)olen);
  return 0;
}

static void *worker(void *arg) {
  int port = *(int *)arg;
  int lfd = socket(AF_INET, SOCK_STREAM, 0);
  int one = 1;
  setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  setsockopt(lfd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof one);
  set_nb(lfd);
  struct sockaddr_in sa;
  memset(&sa, 0, sizeof sa);
  sa.sin_family = AF_INET;
  sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  sa.sin_port = htons((uint16_t)port);
  if (bind(lfd, (struct sockaddr *)&sa, sizeof sa) < 0) return NULL;
  listen(lfd, 1024);
  int ep = epoll_create1(0);
  struct epoll_event ev = {.events = EPOLLIN, .data.fd = lfd};
  epoll_ctl(ep, EPOLL_CTL_ADD, lfd, &ev);
  struct epoll_event evs[128];
  char buf[4096];
  while (!atomic_load(&g_stop)) {
    int nf = epoll_wait(ep, evs, 128, 100);
    for (int i = 0; i < nf; i++) {
      int fd = evs[i].data.fd;
      if (fd == lfd) {
        for (;;) {
          int cfd = accept(lfd, NULL, NULL);
          if (cfd < 0) break;
          setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
          set_nb(cfd);
          struct epoll_event cev = {.events = EPOLLIN, .data.fd = cfd};
          epoll_ctl(ep, EPOLL_CTL_ADD, cfd, &cev);
        }
      } else {
        ssize_t n = read(fd, buf, sizeof buf - 1);
        if (n <= 0) {
          if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
          epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL);
          close(fd);
        } else {
          buf[n] = 0;
          if (n >= 10 && memcmp(buf, "POST /sum ", 10) == 0) {
            const char *sep = strstr(buf, "\r\n\r\n");
            if (sep && buf + n == sep + 4) {
              struct pollfd pfd = {.fd = fd, .events = POLLIN};
              if (poll(&pfd, 1, 100) > 0) {
                ssize_t m = read(fd, buf + n, sizeof buf - 1 - (size_t)n);
                if (m > 0) { n += m; buf[n] = 0; }
              }
            }
          }
          if (handle_req(fd, buf, n)) {
            epoll_ctl(ep, EPOLL_CTL_DEL, fd, NULL);
            close(fd);
          }
        }
      }
    }
  }
  close(ep);
  close(lfd);
  return NULL;
}

int main(int argc, char **argv) {
  int port = argc > 1 ? atoi(argv[1]) : 18402;
  int nthr = 8;
  pthread_t th[8];
  for (int i = 0; i < nthr; i++) pthread_create(&th[i], NULL, worker, &port);
  for (int i = 0; i < nthr; i++) pthread_join(th[i], NULL);
  return 0;
}
