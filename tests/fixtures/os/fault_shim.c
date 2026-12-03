/* An LD_PRELOAD shim that makes chosen C library calls fail, for
 * tests/cases/test_os_faults.av: every way the operating system can
 * refuse a call the runtime makes (an errno, an interrupted call, a short
 * count, a slow call) is asked of each operation that makes it, and the
 * program must end in an error value or a documented trap, never a hang,
 * a crash or a leak. Built with
 *   cc -shared -fPIC -O1 -o fault_shim.so fault_shim.c -ldl
 *
 * AVANT_FAULT holds rules separated by ';', each CALL:KIND[:WHICH[:MATCH]]
 *
 *   CALL   fork; exec (execve, execv, execvp); wait (waitpid, wait4,
 *          wait); read (read, fread, getline, getdelim, recv); write
 *          (write, fwrite, send, sendmsg); close (close, fclose); open (open, open64, openat,
 *          fopen, fopen64); mkdir; rename; pipe (pipe, pipe2); accept
 *          (accept, accept4); listen (socket, bind, listen; MATCH names
 *          which); poll (poll, epoll_wait); clock (clock_gettime); sleep
 *          (nanosleep); loop (epoll_create1, epoll_create,
 *          timerfd_create, eventfd: the descriptors an event loop and its
 *          timers are made of; MATCH `epoll`, `timerfd` or `eventfd` names
 *          which); thread (pthread_create); unlink (unlink,
 *          unlinkat, remove, rmdir); stat (stat, lstat); opendir;
 *          random (getrandom, getentropy); tmpdir (mkdtemp); mmap (mmap,
 *          an anonymous or file mapping; `mib>=N` as its MATCH, mappings
 *          of N MiB or more only). The fortified forms a program built with
 *          _FORTIFY_SOURCE calls (__read_chk, __open_2, ...) count as
 *          their plain calls
 *   KIND   an errno's name (EAGAIN, EINTR, ENOSPC, ...): the call does
 *          nothing and fails with it; `partial`: a read or write moves
 *          one byte (fread and fwrite one item's byte count, rounded down
 *          to whole items, at least nothing), a short count the caller
 *          must go on from; `delay=MS`: the call is made after MS
 *          milliseconds (fork: the parent returns MS milliseconds after
 *          the child exists, the window between a child's start and the
 *          moment its parent records it); `jump=S` (clock only): the clock
 *          reads S seconds later (negative: earlier) than it is
 *   WHICH  which of the matching calls fault, counted from 1 in the order
 *          the process makes them: `*` (the default) every one, `N` the
 *          Nth only, `N+` the Nth and every later one, `%K` every Kth (an
 *          interrupted call that a retry gets past)
 *   MATCH  for a call that takes a path (open, mkdir, rename, exec), only
 *          a path holding this text; for one that takes a descriptor
 *          (read, write, close, accept, poll), `fd=N` that descriptor
 *          only, `fd>=N` those from N up, `sock` sockets only (not an
 *          event loop's eventfd, whose 8-byte writes cannot fail so);
 *          for clock, `mono` or `real`; for mmap, `mib>=N`
 *
 * AVANT_FAULT_LOG names a file that gets one line per fault made
 * ("CALL KIND #N"), so a test knows the fault was reached. Both variables
 * and LD_PRELOAD are removed from the environment when the shim loads,
 * so the programs the process starts run without it; the process's own
 * forked children (before their exec) keep it. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <pthread.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>

enum { C_FORK, C_EXEC, C_WAIT, C_READ, C_WRITE, C_CLOSE, C_OPEN, C_MKDIR, C_RENAME, C_PIPE, C_ACCEPT, C_LISTEN, C_POLL, C_CLOCK, C_SLEEP, C_LOOP, C_THREAD, C_UNLINK, C_STAT, C_OPENDIR, C_RANDOM, C_TMPDIR, C_MMAP, C_N };
static const char *const call_names[C_N] = {"fork", "exec", "wait", "read", "write", "close", "open", "mkdir", "rename", "pipe", "accept", "listen", "poll", "clock", "sleep", "loop", "thread", "unlink", "stat", "opendir", "random", "tmpdir", "mmap"};

enum { K_ERRNO, K_PARTIAL, K_DELAY, K_JUMP };
enum { W_ALL, W_ONLY, W_FROM, W_EVERY };

typedef struct {
  int call;
  int kind;
  int err;
  long arg;
  int which;
  long n;
  char match[128];
  int fd_eq, fd_ge, sock;
  long mib_ge;
  long count;
  char kind_text[32];
} Rule;

#define RULES 8
static Rule rules[RULES];
static int nrules;
static char log_path[512];

static const struct {
  const char *name;
  int value;
} errnos[] = {
    {"EPERM", EPERM}, {"ENOENT", ENOENT}, {"EINTR", EINTR}, {"EIO", EIO}, {"ENXIO", ENXIO}, {"E2BIG", E2BIG},
    {"ENOEXEC", ENOEXEC}, {"EBADF", EBADF}, {"ECHILD", ECHILD}, {"EAGAIN", EAGAIN}, {"ENOMEM", ENOMEM},
    {"EACCES", EACCES}, {"EFAULT", EFAULT}, {"EBUSY", EBUSY}, {"EEXIST", EEXIST}, {"EXDEV", EXDEV},
    {"ENOTDIR", ENOTDIR}, {"EISDIR", EISDIR}, {"EINVAL", EINVAL}, {"ENFILE", ENFILE}, {"EMFILE", EMFILE},
    {"ETXTBSY", ETXTBSY}, {"EFBIG", EFBIG}, {"ENOSPC", ENOSPC}, {"ESPIPE", ESPIPE}, {"EROFS", EROFS},
    {"EMLINK", EMLINK}, {"EPIPE", EPIPE}, {"ENAMETOOLONG", ENAMETOOLONG}, {"ELOOP", ELOOP}, {"EDQUOT", EDQUOT},
    {"ECONNABORTED", ECONNABORTED}, {"EADDRINUSE", EADDRINUSE}, {"ECONNRESET", ECONNRESET},
    {"ENOBUFS", ENOBUFS}, {"EPROTO", EPROTO}, {"ETIMEDOUT", ETIMEDOUT}, {"EWOULDBLOCK", EWOULDBLOCK},
};

static void parse_rule(char *r) {
  char *f[4] = {0, 0, 0, 0};
  int nf = 0;
  char *s = r;
  Rule *u;
  int i;
  while (nf < 4) {
    f[nf++] = s;
    s = strchr(s, ':');
    if (!s) {
      break;
    }
    *s++ = 0;
  }
  if (nf < 2 || nrules >= RULES) {
    return;
  }
  u = &rules[nrules];
  memset(u, 0, sizeof *u);
  u->call = -1;
  u->fd_eq = -1;
  u->fd_ge = -1;
  u->mib_ge = -1;
  for (i = 0; i < C_N; i++) {
    if (strcmp(f[0], call_names[i]) == 0) {
      u->call = i;
    }
  }
  if (u->call < 0) {
    return;
  }
  snprintf(u->kind_text, sizeof u->kind_text, "%s", f[1]);
  if (strcmp(f[1], "partial") == 0) {
    u->kind = K_PARTIAL;
  } else if (strncmp(f[1], "delay=", 6) == 0) {
    u->kind = K_DELAY;
    u->arg = strtol(f[1] + 6, NULL, 10);
  } else if (strncmp(f[1], "jump=", 5) == 0) {
    u->kind = K_JUMP;
    u->arg = strtol(f[1] + 5, NULL, 10);
  } else {
    u->kind = K_ERRNO;
    u->err = -1;
    for (i = 0; i < (int)(sizeof errnos / sizeof errnos[0]); i++) {
      if (strcmp(f[1], errnos[i].name) == 0) {
        u->err = errnos[i].value;
      }
    }
    if (u->err < 0) {
      return;
    }
  }
  u->which = W_ALL;
  if (nf > 2 && f[2][0] && strcmp(f[2], "*") != 0) {
    size_t k = strlen(f[2]);
    if (f[2][0] == '%') {
      u->which = W_EVERY;
      u->n = strtol(f[2] + 1, NULL, 10);
      if (u->n < 1) {
        u->n = 1;
      }
    } else if (f[2][k - 1] == '+') {
      u->which = W_FROM;
      u->n = strtol(f[2], NULL, 10);
    } else {
      u->which = W_ONLY;
      u->n = strtol(f[2], NULL, 10);
    }
  }
  if (nf > 3 && f[3][0]) {
    if (strcmp(f[3], "sock") == 0) {
      u->sock = 1;
    } else if (strncmp(f[3], "mib>=", 5) == 0) {
      u->mib_ge = atol(f[3] + 5);
    } else if (strncmp(f[3], "fd>=", 4) == 0) {
      u->fd_ge = atoi(f[3] + 4);
    } else if (strncmp(f[3], "fd=", 3) == 0) {
      u->fd_eq = atoi(f[3] + 3);
    } else {
      snprintf(u->match, sizeof u->match, "%s", f[3]);
    }
  }
  nrules++;
}

static void drop_env(const char *name) {
  extern char **environ;
  size_t k = strlen(name);
  char **p;
  char **q;
  if (!environ) {
    return;
  }
  for (p = q = environ; *p; p++) {
    if (!(strncmp(*p, name, k) == 0 && (*p)[k] == '=')) {
      *q++ = *p;
    }
  }
  *q = NULL;
}

__attribute__((constructor)) static void shim_start(void) {
  const char *v = getenv("AVANT_FAULT");
  const char *lg = getenv("AVANT_FAULT_LOG");
  if (lg) {
    snprintf(log_path, sizeof log_path, "%s", lg);
  }
  if (v) {
    char buf[1024];
    char *s;
    char *r;
    snprintf(buf, sizeof buf, "%s", v);
    for (r = strtok_r(buf, ";", &s); r; r = strtok_r(NULL, ";", &s)) {
      parse_rule(r);
    }
  }
  /* The environment is changed in place, with no allocation, before the
   * program's own code runs. */
  drop_env("AVANT_FAULT");
  drop_env("AVANT_FAULT_LOG");
  drop_env("LD_PRELOAD");
}

static void note(const Rule *u, long nth) {
  char line[160];
  int n;
  int fd;
  if (!log_path[0]) {
    return;
  }
  n = snprintf(line, sizeof line, "%s %s #%ld\n", call_names[u->call], u->kind_text, nth);
  fd = (int)syscall(SYS_openat, AT_FDCWD, log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
  if (fd >= 0) {
    (void)!syscall(SYS_write, fd, line, (size_t)n);
    syscall(SYS_close, fd);
  }
}

/* The size of the mapping mmap asks for, in MiB, while it picks. */
static __thread long cur_mib = -1;

/* The rule that applies to this call, or NULL; counts the call. */
static Rule *pick(int call, const char *path, int fd) {
  int i;
  for (i = 0; i < nrules; i++) {
    Rule *u = &rules[i];
    long nth;
    int hit;
    if (u->call != call) {
      continue;
    }
    if (u->match[0] && (!path || !strstr(path, u->match))) {
      continue;
    }
    if (u->fd_eq >= 0 && fd != u->fd_eq) {
      continue;
    }
    if (u->fd_ge >= 0 && fd < u->fd_ge) {
      continue;
    }
    if (u->mib_ge >= 0 && cur_mib < u->mib_ge) {
      continue;
    }
    if (u->sock) {
      struct stat st;
      if (fd < 0 || syscall(SYS_fstat, fd, &st) != 0 || !S_ISSOCK(st.st_mode)) {
        continue;
      }
    }
    nth = __atomic_add_fetch(&u->count, 1, __ATOMIC_SEQ_CST);
    switch (u->which) {
      case W_ONLY: hit = nth == u->n; break;
      case W_FROM: hit = nth >= u->n; break;
      case W_EVERY: hit = nth % u->n == 0; break;
      default: hit = 1; break;
    }
    if (hit) {
      note(u, nth);
      return u;
    }
  }
  return NULL;
}

static void nap(long ms) {
  struct timespec t;
  t.tv_sec = ms / 1000;
  t.tv_nsec = (ms % 1000) * 1000000L;
  while (syscall(SYS_nanosleep, &t, &t) != 0 && errno == EINTR) {
  }
}

#define REAL(T, name, ...)                                    \
  static T (*real_fn)(__VA_ARGS__);                           \
  if (!real_fn) {                                             \
    real_fn = (T(*)(__VA_ARGS__))dlsym(RTLD_NEXT, name);      \
  }

/* ---- processes */

pid_t fork(void) {
  REAL(pid_t, "fork", void)
  Rule *u = pick(C_FORK, NULL, -1);
  pid_t p;
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  p = real_fn();
  if (u && u->kind == K_DELAY && p > 0) {
    int e = errno;
    nap(u->arg);
    errno = e;
  }
  return p;
}

static int exec_fault(const char *path) {
  Rule *u = pick(C_EXEC, path, -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return 1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  return 0;
}

int execve(const char *path, char *const argv[], char *const envp[]) {
  REAL(int, "execve", const char *, char *const *, char *const *)
  if (exec_fault(path)) {
    return -1;
  }
  return real_fn(path, argv, envp);
}

int execv(const char *path, char *const argv[]) {
  REAL(int, "execv", const char *, char *const *)
  if (exec_fault(path)) {
    return -1;
  }
  return real_fn(path, argv);
}

int execvp(const char *path, char *const argv[]) {
  REAL(int, "execvp", const char *, char *const *)
  if (exec_fault(path)) {
    return -1;
  }
  return real_fn(path, argv);
}

static int wait_fault(void) {
  Rule *u = pick(C_WAIT, NULL, -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return 1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  return 0;
}

pid_t waitpid(pid_t pid, int *st, int opt) {
  REAL(pid_t, "waitpid", pid_t, int *, int)
  if (wait_fault()) {
    return -1;
  }
  return real_fn(pid, st, opt);
}

pid_t wait4(pid_t pid, int *st, int opt, struct rusage *ru) {
  REAL(pid_t, "wait4", pid_t, int *, int, struct rusage *)
  if (wait_fault()) {
    return -1;
  }
  return real_fn(pid, st, opt, ru);
}

pid_t wait(int *st) {
  return waitpid(-1, st, 0);
}

/* ---- reads and writes */

ssize_t read(int fd, void *p, size_t n) {
  Rule *u = pick(C_READ, NULL, fd);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  if (u && u->kind == K_PARTIAL && n > 1) {
    n = 1;
  }
  return syscall(SYS_read, fd, p, n);
}

ssize_t write(int fd, const void *p, size_t n) {
  Rule *u = pick(C_WRITE, NULL, fd);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  if (u && u->kind == K_PARTIAL && n > 1) {
    n = 1;
  }
  return syscall(SYS_write, fd, p, n);
}

ssize_t recv(int fd, void *p, size_t n, int flags) {
  REAL(ssize_t, "recv", int, void *, size_t, int)
  Rule *u = pick(C_READ, NULL, fd);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  if (u && u->kind == K_PARTIAL && n > 1) {
    n = 1;
  }
  return real_fn(fd, p, n, flags);
}

ssize_t send(int fd, const void *p, size_t n, int flags) {
  REAL(ssize_t, "send", int, const void *, size_t, int)
  Rule *u = pick(C_WRITE, NULL, fd);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  if (u && u->kind == K_PARTIAL && n > 1) {
    n = 1;
  }
  return real_fn(fd, p, n, flags);
}

/* A short sendmsg moves the first byte of its first part only. */
ssize_t sendmsg(int fd, const struct msghdr *m, int flags) {
  REAL(ssize_t, "sendmsg", int, const struct msghdr *, int)
  Rule *u = pick(C_WRITE, NULL, fd);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  if (u && u->kind == K_PARTIAL && m->msg_iovlen > 0 && m->msg_iov[0].iov_len > 0) {
    return send(fd, m->msg_iov[0].iov_base, 1, flags);
  }
  return real_fn(fd, m, flags);
}

/* stdio's calls fail as stdio fails: the stream's error flag set, errno
 * the reason (glibc's internal writes do not come through write above). */
size_t fread(void *p, size_t size, size_t n, FILE *f) {
  REAL(size_t, "fread", void *, size_t, size_t, FILE *)
  Rule *u = pick(C_READ, NULL, fileno(f));
  if (u && u->kind == K_ERRNO) {
    f->_flags |= 0x20; /* _IO_ERR_SEEN, as glibc sets it on any failed read */
    errno = u->err;
    return 0;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  if (u && u->kind == K_PARTIAL && size && n > 1) {
    n = 1;
  }
  return real_fn(p, size, n, f);
}

ssize_t getdelim(char **line, size_t *cap, int delim, FILE *f) {
  REAL(ssize_t, "getdelim", char **, size_t *, int, FILE *)
  Rule *u = pick(C_READ, NULL, fileno(f));
  if (u && u->kind == K_ERRNO) {
    f->_flags |= 0x20;
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  return real_fn(line, cap, delim, f);
}

ssize_t getline(char **line, size_t *cap, FILE *f) {
  return getdelim(line, cap, '\n', f);
}

size_t fwrite(const void *p, size_t size, size_t n, FILE *f) {
  REAL(size_t, "fwrite", const void *, size_t, size_t, FILE *)
  Rule *u = pick(C_WRITE, NULL, fileno(f));
  if (u && u->kind == K_ERRNO) {
    f->_flags |= 0x20;
    errno = u->err;
    return 0;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  if (u && u->kind == K_PARTIAL && size && n > 1) {
    size_t r = real_fn(p, size, n / 2, f);
    f->_flags |= 0x20;
    errno = ENOSPC;
    return r;
  }
  return real_fn(p, size, n, f);
}

ssize_t __read_chk(int fd, void *p, size_t n, size_t cap) {
  (void)cap;
  return read(fd, p, n);
}

size_t __fread_chk(void *p, size_t cap, size_t size, size_t n, FILE *f) {
  (void)cap;
  return fread(p, size, n, f);
}

ssize_t __getdelim(char **line, size_t *cap, int delim, FILE *f) {
  return getdelim(line, cap, delim, f);
}

int close(int fd) {
  Rule *u = pick(C_CLOSE, NULL, fd);
  if (u && u->kind == K_ERRNO) {
    /* Linux frees the descriptor even when close reports an error. */
    syscall(SYS_close, fd);
    errno = u->err;
    return -1;
  }
  return (int)syscall(SYS_close, fd);
}

int fclose(FILE *f) {
  REAL(int, "fclose", FILE *)
  Rule *u = pick(C_CLOSE, NULL, fileno(f));
  int r = real_fn(f);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return EOF;
  }
  return r;
}

/* ---- paths */

static int open_fault(const char *path) {
  Rule *u = pick(C_OPEN, path, -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return 1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  return 0;
}

static mode_t open_mode(int flags, va_list ap) {
  return (flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE ? (mode_t)va_arg(ap, int) : 0;
}

int open(const char *path, int flags, ...) {
  va_list ap;
  mode_t m;
  va_start(ap, flags);
  m = open_mode(flags, ap);
  va_end(ap);
  if (open_fault(path)) {
    return -1;
  }
  return (int)syscall(SYS_openat, AT_FDCWD, path, flags, m);
}

int open64(const char *path, int flags, ...) {
  va_list ap;
  mode_t m;
  va_start(ap, flags);
  m = open_mode(flags, ap);
  va_end(ap);
  if (open_fault(path)) {
    return -1;
  }
  return (int)syscall(SYS_openat, AT_FDCWD, path, flags, m);
}

int openat(int dfd, const char *path, int flags, ...) {
  va_list ap;
  mode_t m;
  va_start(ap, flags);
  m = open_mode(flags, ap);
  va_end(ap);
  if (open_fault(path)) {
    return -1;
  }
  return (int)syscall(SYS_openat, dfd, path, flags, m);
}

int openat64(int dfd, const char *path, int flags, ...) __attribute__((alias("openat")));

int __open_2(const char *path, int flags) {
  if (open_fault(path)) {
    return -1;
  }
  return (int)syscall(SYS_openat, AT_FDCWD, path, flags, 0);
}

int __open64_2(const char *path, int flags) {
  return __open_2(path, flags);
}

int __openat_2(int dfd, const char *path, int flags) {
  if (open_fault(path)) {
    return -1;
  }
  return (int)syscall(SYS_openat, dfd, path, flags, 0);
}

FILE *fopen(const char *path, const char *mode) {
  REAL(FILE *, "fopen", const char *, const char *)
  if (open_fault(path)) {
    return NULL;
  }
  return real_fn(path, mode);
}

FILE *fopen64(const char *path, const char *mode) {
  REAL(FILE *, "fopen64", const char *, const char *)
  if (open_fault(path)) {
    return NULL;
  }
  return real_fn(path, mode);
}

int mkdir(const char *path, mode_t mode) {
  Rule *u = pick(C_MKDIR, path, -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  return (int)syscall(SYS_mkdirat, AT_FDCWD, path, mode);
}

int rename(const char *from, const char *to) {
  Rule *u = pick(C_RENAME, from, -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  return (int)syscall(SYS_renameat2, AT_FDCWD, from, AT_FDCWD, to, 0);
}

int pipe(int fds[2]) {
  Rule *u = pick(C_PIPE, NULL, -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  return (int)syscall(SYS_pipe2, fds, 0);
}

int pipe2(int fds[2], int flags) {
  Rule *u = pick(C_PIPE, NULL, -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  return (int)syscall(SYS_pipe2, fds, flags);
}

/* ---- sockets */

int accept(int fd, struct sockaddr *a, socklen_t *n) {
  REAL(int, "accept", int, struct sockaddr *, socklen_t *)
  Rule *u = pick(C_ACCEPT, NULL, fd);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  return real_fn(fd, a, n);
}

int accept4(int fd, struct sockaddr *a, socklen_t *n, int flags) {
  REAL(int, "accept4", int, struct sockaddr *, socklen_t *, int)
  Rule *u = pick(C_ACCEPT, NULL, fd);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  return real_fn(fd, a, n, flags);
}

int socket(int dom, int type, int proto) {
  REAL(int, "socket", int, int, int)
  Rule *u = pick(C_LISTEN, "socket", -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  return real_fn(dom, type, proto);
}

int bind(int fd, const struct sockaddr *a, socklen_t n) {
  REAL(int, "bind", int, const struct sockaddr *, socklen_t)
  Rule *u = pick(C_LISTEN, "bind", fd);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  return real_fn(fd, a, n);
}

int listen(int fd, int backlog) {
  REAL(int, "listen", int, int)
  Rule *u = pick(C_LISTEN, "listen", fd);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  return real_fn(fd, backlog);
}

int poll(struct pollfd *fds, nfds_t n, int ms) {
  REAL(int, "poll", struct pollfd *, nfds_t, int)
  Rule *u = pick(C_POLL, NULL, n ? fds[0].fd : -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  return real_fn(fds, n, ms);
}

int __poll_chk(struct pollfd *fds, nfds_t n, int ms, size_t cap) {
  (void)cap;
  return poll(fds, n, ms);
}

/* ---- the descriptors of an event loop */

int epoll_create1(int flags) {
  REAL(int, "epoll_create1", int)
  Rule *u = pick(C_LOOP, "epoll", -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  return real_fn(flags);
}

int epoll_create(int size) {
  REAL(int, "epoll_create", int)
  Rule *u = pick(C_LOOP, "epoll", -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  return real_fn(size);
}

int timerfd_create(int clock, int flags) {
  REAL(int, "timerfd_create", int, int)
  Rule *u = pick(C_LOOP, "timerfd", -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  return real_fn(clock, flags);
}

int eventfd(unsigned int value, int flags) {
  REAL(int, "eventfd", unsigned int, int)
  Rule *u = pick(C_LOOP, "eventfd", -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  return real_fn(value, flags);
}

int epoll_wait(int ep, struct epoll_event *ev, int n, int ms) {
  REAL(int, "epoll_wait", int, struct epoll_event *, int, int)
  Rule *u = pick(C_POLL, NULL, ep);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  return real_fn(ep, ev, n, ms);
}

/* ---- time */

int clock_gettime(clockid_t clk, struct timespec *ts) {
  /* The real clock is read by the system call itself, not looked up with
   * dlsym (a dlsym inside malloc fails there). */
  Rule *u = pick(C_CLOCK, clk == CLOCK_REALTIME ? "real" : "mono", -1);
  int rc;
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  rc = (int)syscall(SYS_clock_gettime, clk, ts);
  if (rc == 0 && u && u->kind == K_JUMP) {
    ts->tv_sec += u->arg;
  }
  return rc;
}

int nanosleep(const struct timespec *req, struct timespec *rem) {
  Rule *u = pick(C_SLEEP, NULL, -1);
  if (u && u->kind == K_ERRNO && u->err == EINTR) {
    /* As a signal does: half the time slept, the rest left in rem. */
    long long ns = (long long)req->tv_sec * 1000000000LL + req->tv_nsec;
    struct timespec half;
    half.tv_sec = (time_t)(ns / 2 / 1000000000LL);
    half.tv_nsec = (long)(ns / 2 % 1000000000LL);
    if (ns < 2) {
      return (int)syscall(SYS_nanosleep, req, rem);
    }
    syscall(SYS_nanosleep, &half, NULL);
    if (rem) {
      ns -= ns / 2;
      rem->tv_sec = (time_t)(ns / 1000000000LL);
      rem->tv_nsec = (long)(ns % 1000000000LL);
    }
    errno = EINTR;
    return -1;
  }
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  return (int)syscall(SYS_nanosleep, req, rem);
}

/* ---- threads, files and directories, entropy, mappings */

int pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*f)(void *), void *arg) {
  REAL(int, "pthread_create", pthread_t *, const pthread_attr_t *, void *(*)(void *), void *)
  Rule *u = pick(C_THREAD, NULL, -1);
  if (u && u->kind == K_ERRNO) {
    return u->err;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  return real_fn(t, a, f, arg);
}

static int path_fault(int call, const char *path) {
  Rule *u = pick(call, path, -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return 1;
  }
  if (u && u->kind == K_DELAY) {
    nap(u->arg);
  }
  return 0;
}

int unlink(const char *path) {
  if (path_fault(C_UNLINK, path)) {
    return -1;
  }
  return (int)syscall(SYS_unlinkat, AT_FDCWD, path, 0);
}

int unlinkat(int dir, const char *path, int flags) {
  if (path_fault(C_UNLINK, path)) {
    return -1;
  }
  return (int)syscall(SYS_unlinkat, dir, path, flags);
}

int rmdir(const char *path) {
  if (path_fault(C_UNLINK, path)) {
    return -1;
  }
  return (int)syscall(SYS_unlinkat, AT_FDCWD, path, AT_REMOVEDIR);
}

int remove(const char *path) {
  REAL(int, "remove", const char *)
  if (path_fault(C_UNLINK, path)) {
    return -1;
  }
  return real_fn(path);
}

int stat(const char *path, struct stat *st) {
  if (path_fault(C_STAT, path)) {
    return -1;
  }
  return (int)syscall(SYS_newfstatat, AT_FDCWD, path, st, 0);
}

int lstat(const char *path, struct stat *st) {
  if (path_fault(C_STAT, path)) {
    return -1;
  }
  return (int)syscall(SYS_newfstatat, AT_FDCWD, path, st, AT_SYMLINK_NOFOLLOW);
}

DIR *opendir(const char *path) {
  REAL(DIR *, "opendir", const char *)
  if (path_fault(C_OPENDIR, path)) {
    return NULL;
  }
  return real_fn(path);
}

char *mkdtemp(char *tmpl) {
  REAL(char *, "mkdtemp", char *)
  if (path_fault(C_TMPDIR, tmpl)) {
    return NULL;
  }
  return real_fn(tmpl);
}

ssize_t getrandom(void *p, size_t n, unsigned int flags) {
  Rule *u = pick(C_RANDOM, NULL, -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  if (u && u->kind == K_PARTIAL && n > 1) {
    n = 1;
  }
  return (ssize_t)syscall(SYS_getrandom, p, n, flags);
}

int getentropy(void *p, size_t n) {
  Rule *u = pick(C_RANDOM, NULL, -1);
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return -1;
  }
  return syscall(SYS_getrandom, p, n, 0) == (long)n ? 0 : -1;
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off) {
  Rule *u;
  cur_mib = (long)(len >> 20);
  u = pick(C_MMAP, NULL, fd);
  cur_mib = -1;
  if (u && u->kind == K_ERRNO) {
    errno = u->err;
    return MAP_FAILED;
  }
  return (void *)syscall(SYS_mmap, addr, len, prot, flags, fd, off);
}
