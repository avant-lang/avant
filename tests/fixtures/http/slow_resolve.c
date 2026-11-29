/* An LD_PRELOAD shim for tests/cases/test_http_edges.av: a lookup of the
 * name slow.invalid (a name no resolver answers: .invalid is reserved)
 * is held for 4 s, as a resolver that does not answer holds it, and then
 * fails; the file named by AVANT_TEST_LOOKUP_MARK is created when the
 * lookup starts, so the program knows the lookup is in progress. Every
 * other lookup is glibc's. Built with
 * cc -shared -fPIC -o slow_resolve.so slow_resolve.c -ldl */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <netdb.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

typedef int (*getaddrinfo_fn)(const char *, const char *,
                              const struct addrinfo *, struct addrinfo **);

int getaddrinfo(const char *node, const char *service,
                const struct addrinfo *hints, struct addrinfo **res) {
  if (node && strcmp(node, "slow.invalid") == 0) {
    const char *mark = getenv("AVANT_TEST_LOOKUP_MARK");
    struct timespec ts = {4, 0};
    if (mark && mark[0]) {
      int fd = open(mark, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
      if (fd >= 0) {
        close(fd);
      }
    }
    while (nanosleep(&ts, &ts) != 0) {
    }
    return EAI_NONAME;
  }
  getaddrinfo_fn real = (getaddrinfo_fn)dlsym(RTLD_NEXT, "getaddrinfo");
  if (!real) {
    return EAI_FAIL;
  }
  return real(node, service, hints, res);
}
