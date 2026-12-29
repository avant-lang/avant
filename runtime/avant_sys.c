#define _GNU_SOURCE
#include "avant_rt.h"
#include "avant_gc.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

/* std.fs, std.process and the prelude's second part
 * (compiler/prelude_src.av, prelude_more_source): standard input and
 * files read line by line, the file system's basics, the environment and
 * a child process's output. A program links this object only when it
 * imports one of those modules or calls read_line, so no other program
 * carries it. It shares avant_io.c's helpers (the avant_io_*
 * functions below); its own error state is read with
 * avant_sys_more_errno and avant_sys_more_signal, as avant_io.c's is with
 * avant_sys_errno and avant_sys_signal. */

/* avant_io.c's, for this object. */
char *avant_io_dup(const char *s, size_t n);
FILE *avant_io_open_read(const char *path);
FILE *avant_io_open_file(const char *path, const char *mode);
int avant_io_write_all(FILE *f, const char *p, size_t n);
int avant_io_list_names(const char *path, char ***out, int32_t *np);
void *avant_io_names_array(char **names, int32_t n);
char **avant_io_build_argv(const char *path, void *args);
void avant_io_free_argv(char **argv);
__attribute__((noreturn)) void avant_io_child_fail(int errfd, int32_t stage);
void avant_io_wait_child(int32_t pid);
int avant_io_start_claim(sigset_t *old);
void avant_io_start_child(const sigset_t *old);
void avant_io_start_done(int32_t pid, const sigset_t *old);
int32_t avant_io_wait_detach(void);
void avant_io_wait_release(int32_t slot);

static _Thread_local int32_t g_sys_errno;
static _Thread_local int32_t g_sys_signal;

static int sys_has_nul(const char *s) {
  if (!s) {
    return 0;
  }
  size_t n = 0;
  const char *p = avant_str_bytes(s, &n);
  return p && n > 0 && memchr(p, 0, n) != NULL;
}

avant_int avant_sys_more_errno(void) {
  return g_sys_errno;
}

avant_int avant_sys_more_signal(void) {
  return g_sys_signal;
}

/* ---- Lines (read_line, FileReader) --------------------------------------
 *
 * A reader is a FILE * the prelude holds as an Int; -1 is standard input.
 * A line comes without its "\n" (and a "\r" before it); the last line of
 * a file that does not end in a newline is a line too. NULL at the end of
 * the input (avant_sys_more_errno() 0) or on a read error (its errno). The read
 * blocks, so it runs native; the line is C memory until it is copied. */
static _Thread_local char *g_line;
static _Thread_local size_t g_line_cap;
static pthread_once_t g_line_once = PTHREAD_ONCE_INIT;
static pthread_key_t g_line_key;
static int g_line_keyed;
static int g_out_tty = -1;

static void cap_free(void);

static void sys_tls_exit(void *p) {
  (void)p;
  free(g_line);
  g_line = NULL;
  g_line_cap = 0;
  cap_free();
}

static void sys_line_key_make(void) {
  g_line_keyed = pthread_key_create(&g_line_key, sys_tls_exit) == 0;
}

static void sys_tls_arm(void) {
  (void)pthread_once(&g_line_once, sys_line_key_make);
  if (g_line_keyed && !pthread_getspecific(g_line_key)) {
    (void)pthread_setspecific(g_line_key, (void *)1);
  }
}

/* gc-lint: holds nothing (the line is C memory until avant_io_dup). */
char *avant_sys_read_line(avant_int handle) {
  FILE *f = handle == -1 ? stdin : (FILE *)(intptr_t)handle;
  ssize_t n;
  int e;
  if (!f) {
    g_sys_errno = EBADF;
    return NULL;
  }
  if (handle == -1) {
    /* A prompt printed without a newline shows before the program waits
     * for its answer, when a person is reading stdout. */
    int tty = __atomic_load_n(&g_out_tty, __ATOMIC_RELAXED);
    if (tty < 0) {
      tty = isatty(STDOUT_FILENO) ? 1 : 0;
      __atomic_store_n(&g_out_tty, tty, __ATOMIC_RELAXED);
    }
    if (tty) {
      fflush(stdout);
    }
  }
  int had_line = (g_line != NULL);
  avant_task_run_give();
  avant_gc_native_begin();
  for (;;) {
    errno = 0;
    n = getline(&g_line, &g_line_cap, f);
    if (n < 0 && ferror(f) && errno == EINTR) {
      clearerr(f);
      continue;
    }
    break;
  }
  if (!had_line && g_line != NULL) {
    sys_tls_arm();
  }
  e = n < 0 && ferror(f) ? (errno ? errno : EIO) : 0;
  avant_gc_native_end();
  avant_task_run_take();
  if (n < 0) {
    g_sys_errno = e;
    return NULL;
  }
  if (n > 0 && g_line[n - 1] == '\n') {
    n -= 1;
    if (n > 0 && g_line[n - 1] == '\r') {
      n -= 1;
    }
  }
  if ((uint64_t)n > (uint64_t)AVANT_SIZE_MAX) {
    g_sys_errno = EFBIG;
    return NULL;
  }
  g_sys_errno = 0;
  return avant_io_dup(g_line, (size_t)n);
}

/* file_open: the reader of a file (a directory is EISDIR), or 0 with
 * avant_sys_more_errno() telling why. */
avant_int avant_sys_open(const char *path) {
  if (sys_has_nul(path)) {
    g_sys_errno = EINVAL;
    return 0;
  }
  /* The open is native, the task's run given back (a FIFO's open waits
   * for its writer): the path is copied into C memory first. */
  char *cpath = strdup(path ? path : "");
  FILE *f;
  int e;
  if (!cpath) {
    g_sys_errno = ENOMEM;
    return 0;
  }
  avant_task_run_give();
  avant_gc_native_begin();
  f = avant_io_open_read(cpath);
  e = errno;
  avant_gc_native_end();
  avant_task_run_take();
  free(cpath);
  if (!f) {
    g_sys_errno = e;
    return 0;
  }
  g_sys_errno = 0;
  return (avant_int)(intptr_t)f;
}

void avant_sys_close(avant_int handle) {
  if (handle != 0 && handle != -1) {
    fclose((FILE *)(intptr_t)handle);
  }
}

/* ---- File-system basics (dir_exists, dir_make, file_delete, file_size,
 * dir_walk). Each sets avant_sys_more_errno(). */

/* 1: exists and is a directory; 3: exists and is a regular file;
 * 2: exists and is neither directory nor regular file (FIFO/device/socket);
 * 0: does not exist (ENOENT/ENOTDIR); -1: stat failed (g_sys_errno set). */
avant_int avant_sys_is_dir(const char *path) {
  struct stat st;
  if (sys_has_nul(path)) {
    g_sys_errno = EINVAL;
    return -1;
  }
  if (!path || path[0] == '\0') {
    g_sys_errno = ENOENT;
    return 0;
  }
  if (stat(path, &st) != 0) {
    int e = errno;
    if (e == ENOENT || e == ENOTDIR) {
      return 0;
    }
    g_sys_errno = e;
    return -1;
  }
  if (S_ISDIR(st.st_mode)) {
    return 1;
  }
  return S_ISREG(st.st_mode) ? 3 : 2;
}

/* The directory and its missing parents, mode 0777 under the umask; a
 * directory that exists already is success, anything else there EEXIST. */
avant_int avant_sys_make_dir(const char *path) {
  char buf[4096];
  size_t n;
  size_t i;
  struct stat st;
  if (sys_has_nul(path)) {
    g_sys_errno = EINVAL;
    return -1;
  }
  n = path ? strlen(path) : 0;
  if (n == 0) {
    g_sys_errno = ENOENT;
    return -1;
  }
  if (n >= sizeof buf) {
    g_sys_errno = ENAMETOOLONG;
    return -1;
  }
  memcpy(buf, path, n + 1);
  for (i = 1; i <= n; i++) {
    if (buf[i] == '/' || buf[i] == 0) {
      char keep = buf[i];
      buf[i] = 0;
      if (mkdir(buf, 0777) != 0 && errno != EEXIST) {
        g_sys_errno = errno;
        return -1;
      }
      buf[i] = keep;
    }
  }
  if (stat(path, &st) != 0) {
    g_sys_errno = errno;
    return -1;
  }
  if (!S_ISDIR(st.st_mode)) {
    g_sys_errno = EEXIST;
    return -1;
  }
  g_sys_errno = 0;
  return 0;
}

/* A file (or a link) removed; a directory is EISDIR. */
avant_int avant_sys_delete(const char *path) {
  if (sys_has_nul(path)) {
    g_sys_errno = EINVAL;
    return -1;
  }
  if (unlink(path ? path : "") != 0) {
    g_sys_errno = errno;
    return -1;
  }
  g_sys_errno = 0;
  return 0;
}

/* std.process's env_set: setenv(3), replacing a value there; -1 for a
 * name that is empty or holds '=' (EINVAL). A string from Avant may hold
 * a zero byte, which would cut the name: refused too. */
avant_int avant_sys_env_set(const char *name, const char *value) {
  if (!name || !name[0] || strchr(name, '=') || avant_str_n(name) != strlen(name)) {
    g_sys_errno = EINVAL;
    return -1;
  }
  if (value && avant_str_n(value) != strlen(value)) {
    g_sys_errno = EINVAL;
    return -1;
  }
  AVANT_GC_SCOPE(2);
  AVANT_GC_ROOT(0, &name);
  AVANT_GC_ROOT(1, &value);
  avant_gc_lock(&avant_env_mu);
  int rc = setenv(name, value ? value : "", 1);
  int e = errno;
  pthread_mutex_unlock(&avant_env_mu);
  if (rc != 0) {
    g_sys_errno = e;
    return -1;
  }
  g_sys_errno = 0;
  return 0;
}

/* std.fs's rename: from moved to to, replacing a file there (rename(2)). */
avant_int avant_sys_rename(const char *from, const char *to) {
  if (sys_has_nul(from) || sys_has_nul(to)) {
    g_sys_errno = EINVAL;
    return -1;
  }
  if (rename(from ? from : "", to ? to : "") != 0) {
    g_sys_errno = errno;
    return -1;
  }
  g_sys_errno = 0;
  return 0;
}

/* std.fs's append: body added to the end of the file, created when it is
 * not there; the bytes written, or -1 (avant_sys_more_errno). */
avant_int avant_sys_append(const char *path, const char *body) {
  FILE *f;
  size_t n;
  if (!body) {
    body = AVANT_STR_EMPTY;
  }
  n = avant_str_n(body);
  if (n > (size_t)AVANT_SIZE_MAX) {
    g_sys_errno = EFBIG;
    return -1;
  }
  /* The open, the writes and the close are native, the task's run given
   * back (a FIFO's open waits for its reader, a full pipe's write for it
   * to read): the path is copied and the body pinned first, as
   * avant_sys_write does. */
  {
    if (sys_has_nul(path)) {
      g_sys_errno = EINVAL;
      return -1;
    }
    char *cpath = strdup(path ? path : "");
    int e = 0;
    int bad = 0;
    if (!cpath) {
      g_sys_errno = ENOMEM;
      return -1;
    }
    avant_pin((void *)body);
    avant_task_run_give();
    avant_gc_native_begin();
    f = avant_io_open_file(cpath, "ab");
    if (!f) {
      bad = 1;
      e = errno;
    } else {
      errno = 0;
      if (avant_io_write_all(f, body, n) != 0) {
        bad = 1;
        e = errno;
        fclose(f);
      } else if (fclose(f) != 0) {
        bad = 1;
        e = errno;
      }
    }
    avant_gc_native_end();
    avant_task_run_take();
    avant_unpin((void *)body);
    free(cpath);
    if (bad) {
      g_sys_errno = e;
      return -1;
    }
  }
  g_sys_errno = 0;
  return (avant_int)n;
}

/* The size in bytes of what path names, or -1. */
avant_int avant_sys_size(const char *path) {
  struct stat st;
  if (sys_has_nul(path)) {
    g_sys_errno = EINVAL;
    return -1;
  }
  if (stat(path ? path : "", &st) != 0) {
    g_sys_errno = errno;
    return -1;
  }
  g_sys_errno = 0;
  return (avant_int)st.st_size;
}

avant_int avant_sys_mtime_ns(const char *path) {
  struct stat st;
  if (sys_has_nul(path)) {
    g_sys_errno = EINVAL;
    return -1;
  }
  if (stat(path ? path : "", &st) != 0) {
    g_sys_errno = errno;
    return -1;
  }
  __int128 ns = (__int128)st.st_mtim.tv_sec * 1000000000 + (__int128)st.st_mtim.tv_nsec;
  if (ns < INT64_MIN || ns > INT64_MAX) {
    g_sys_errno = EOVERFLOW;
    return -1;
  }
  g_sys_errno = 0;
  return (avant_int)(int64_t)ns;
}

/* dir_walk: every name below a directory, as a path relative to it, a
 * directory before what it holds, the names of each directory sorted. A
 * link to a directory is listed and not followed, so a cycle cannot loop.
 * In C memory until the array is built: 0, or the errno that stopped it. */
typedef struct {
  char **names;
  int32_t n;
  int32_t cap;
} WalkList;

static int walk_push(WalkList *w, const char *rel) {
  size_t len = strlen(rel);
  char *copy;
  if (w->n >= w->cap) {
    if (w->cap > AVANT_SIZE_MAX / 2) {
      return EOVERFLOW;
    }
    int32_t next = w->cap == 0 ? 64 : w->cap * 2;
    char **grown = (char **)realloc(w->names, (size_t)next * sizeof(char *));
    if (!grown) {
      return ENOMEM;
    }
    w->names = grown;
    w->cap = next;
  }
  copy = (char *)malloc(len + 1);
  if (!copy) {
    return ENOMEM;
  }
  memcpy(copy, rel, len + 1);
  w->names[w->n] = copy;
  w->n += 1;
  return 0;
}

/* gc-lint: no reference word (the list is malloc'ed C memory). */
static int walk_dir(WalkList *w, const char *root, const char *rel) {
  char *buf = (char *)malloc(8192);
  char *full;
  char *sub;
  char **names;
  int32_t n;
  int32_t i;
  int err;
  struct stat st;
  if (!buf) {
    return ENOMEM;
  }
  full = buf;
  sub = buf + 4096;
  if (snprintf(full, 4096, "%s%s%s", root, rel[0] ? "/" : "", rel) >= 4096) {
    free(buf);
    return ENAMETOOLONG;
  }
  err = avant_io_list_names(full, &names, &n);
  if (err) {
    free(buf);
    return err;
  }
  for (i = 0; i < n && !err; i++) {
    if (snprintf(sub, 4096, "%s%s%s", rel, rel[0] ? "/" : "", names[i]) >= 4096) {
      err = ENAMETOOLONG;
      break;
    }
    err = walk_push(w, sub);
    if (err) {
      break;
    }
    if (snprintf(full, 4096, "%s/%s", root, sub) >= 4096) {
      err = ENAMETOOLONG;
      break;
    }
    int r;
    while ((r = lstat(full, &st)) != 0 && errno == EINTR) {
    }
    if (r != 0) {
      if (errno != ENOENT) {
        err = errno;
      }
    } else if (S_ISDIR(st.st_mode)) {
      err = walk_dir(w, root, sub);
    }
  }
  for (i = 0; i < n; i++) {
    free(names[i]);
  }
  free(names);
  free(buf);
  return err;
}

/* gc-lint: holds nothing (the path is read before names_array allocates). */
void *avant_sys_walk(const char *path) {
  WalkList w = {NULL, 0, 0};
  int err;
  int32_t i;
  if (sys_has_nul(path)) {
    g_sys_errno = EINVAL;
    return NULL;
  }
  /* The walk is native: the path is copied out of the heap first. */
  char *root = strdup(path ? path : "");
  if (!root) {
    g_sys_errno = ENOMEM;
    return NULL;
  }
  avant_task_run_give();
  avant_gc_native_begin();
  err = walk_dir(&w, root, "");
  avant_gc_native_end();
  avant_task_run_take();
  free(root);
  g_sys_errno = err;
  if (err) {
    for (i = 0; i < w.n; i++) {
      free(w.names[i]);
    }
    free(w.names);
    return NULL;
  }
  return avant_io_names_array(w.names, w.n);
}

/* process_output: runs the program as process_run does, with the bytes of
 * input on its stdin (then the end of input) and its stdout and stderr
 * captured, read as they come so that neither pipe can fill and stall the
 * child. The status as avant_sys_run gives it (-1 with
 * avant_sys_more_errno(), -2 with avant_sys_more_signal()); the captured bytes
 * wait in C memory for avant_sys_captured. A child that stops reading its
 * input early is no error (the rest of the input is dropped, and the
 * SIGPIPE the write raises is blocked and taken back here). An output past
 * the String ceiling is EFBIG. */
static _Thread_local char *g_cap[2];
static _Thread_local size_t g_cap_n[2];

static void cap_free(void) {
  int i;
  for (i = 0; i < 2; i++) {
    free(g_cap[i]);
    g_cap[i] = NULL;
    g_cap_n[i] = 0;
  }
}

/* Moves fd onto target in the child (dup2 clears close-on-exec; an fd
 * that is already target keeps it, so it is cleared by hand). */
static void child_move(int fd, int target, int errfd) {
  if (fd == target) {
    if (fcntl(fd, F_SETFD, 0) != 0) {
      avant_io_child_fail(errfd, 2);
    }
    return;
  }
  while (dup2(fd, target) < 0) {
    if (errno == EINTR) {
      continue;
    }
    avant_io_child_fail(errfd, 2);
  }
}

typedef struct {
  char *p;
  size_t n;
  size_t cap;
  int big;
  int err;
} CapBuf;

/* One read of the child's output: 1 to go on, 0 at its end; a read that
 * fails (but for an interrupted or empty one) ends it too, its errno in
 * b->err, so the capture is an error and never a shorter output. */
static int cap_read(int fd, CapBuf *b) {
  char chunk[65536];
  ssize_t got = read(fd, chunk, sizeof chunk);
  if (got < 0) {
    if (errno == EINTR || errno == EAGAIN) {
      return 1;
    }
    b->err = errno;
    return 0;
  }
  if (got == 0) {
    return 0;
  }
  if (b->big) {
    return 1;
  }
  if (b->n + (size_t)got > (size_t)AVANT_SIZE_MAX) {
    b->big = 1;
    return 1;
  }
  if (b->n + (size_t)got > b->cap) {
    size_t next = b->cap ? b->cap * 2 : 65536;
    while (next < b->n + (size_t)got) {
      next *= 2;
    }
    char *grown = (char *)realloc(b->p, next);
    if (!grown) {
      b->big = 2;
      return 1;
    }
    b->p = grown;
    b->cap = next;
  }
  memcpy(b->p + b->n, chunk, (size_t)got);
  b->n += (size_t)got;
  return 1;
}

/* gc-lint: holds nothing (the input is copied to C memory before the fork; the path and the arguments are read before it). */
avant_int avant_sys_capture(const char *path, void *args, const char *input) {
  char **argv;
  pid_t pid;
  int st = 0;
  int fds[2];
  int in_p[2];
  int out_p[2];
  int err_p[2];
  int32_t msg[2];
  ssize_t got = 0;
  size_t in_n = input ? avant_str_n(input) : 0;
  size_t in_at = 0;
  char *in_c = NULL;
  CapBuf bufs[2];
  sigset_t pipe_set;
  sigset_t old_set;
  sigset_t pending;
  sigset_t start_mask;
  int had_pipe;
  int poll_err = 0;
  int i;
  memset(bufs, 0, sizeof bufs);
  fds[0] = fds[1] = in_p[0] = in_p[1] = out_p[0] = out_p[1] = err_p[0] = err_p[1] = -1;
  cap_free();
  g_sys_errno = 0;
  g_sys_signal = 0;
  if (in_n) {
    in_c = (char *)malloc(in_n);
    if (!in_c) {
      g_sys_errno = ENOMEM;
      return -1;
    }
    memcpy(in_c, input, in_n);
  }
  if (sys_has_nul(path)) {
    free(in_c);
    g_sys_errno = EINVAL;
    return -1;
  }
  argv = avant_io_build_argv(path ? path : "", args);
  if (!argv) {
    int e = errno;
    free(in_c);
    g_sys_errno = e ? e : ENOMEM;
    return -1;
  }
  if (pipe2(fds, O_CLOEXEC) != 0 || pipe2(in_p, O_CLOEXEC) != 0 || pipe2(out_p, O_CLOEXEC) != 0 || pipe2(err_p, O_CLOEXEC) != 0) {
    /* The pipes made before the one that failed (out of descriptors:
     * EMFILE, ENFILE) are closed, so a program that tries again does not
     * run out for good. */
    int e = errno;
    int *all[4] = {fds, in_p, out_p, err_p};
    for (i = 0; i < 4; i++) {
      if (all[i][0] >= 0) {
        close(all[i][0]);
        close(all[i][1]);
      }
    }
    g_sys_errno = e;
    avant_io_free_argv(argv);
    free(in_c);
    return -1;
  }
  fflush(stdout);
  fflush(stderr);
  /* Hold avant_env_mu across fork so a concurrent setenv/unsetenv cannot
   * leave the child's inherited environ half-mutated for execvp. */
  avant_gc_lock(&avant_env_mu);
  if (avant_io_start_claim(&start_mask)) {
    pid = fork();
    if (pid == 0) {
      avant_io_start_child(&start_mask);
    } else {
      avant_io_start_done(pid, &start_mask);
    }
  } else {
    pid = -1;
    errno = ECANCELED;
  }
  if (pid != 0) {
    int e = errno;
    pthread_mutex_unlock(&avant_env_mu);
    errno = e;
  }
  if (pid < 0) {
    g_sys_errno = errno;
    close(fds[0]);
    close(fds[1]);
    close(in_p[0]);
    close(in_p[1]);
    close(out_p[0]);
    close(out_p[1]);
    close(err_p[0]);
    close(err_p[1]);
    avant_io_free_argv(argv);
    free(in_c);
    return -1;
  }
  if (pid == 0) {
    close(fds[0]);
    close(in_p[1]);
    close(out_p[0]);
    close(err_p[0]);
    /* Relocate any pipe FD <= 2 above STDERR_FILENO so dup2 to 0/1/2 cannot clobber it. */
    int *keep[4] = { &in_p[0], &out_p[1], &err_p[1], &fds[1] };
    for (int ki = 0; ki < 4; ki++) {
      if (*keep[ki] >= 0 && *keep[ki] <= STDERR_FILENO) {
        int nf = fcntl(*keep[ki], F_DUPFD_CLOEXEC, 3);
        if (nf < 0) {
          avant_io_child_fail(fds[1], 2);
        }
        close(*keep[ki]);
        *keep[ki] = nf;
      }
    }
    child_move(in_p[0], STDIN_FILENO, fds[1]);
    child_move(out_p[1], STDOUT_FILENO, fds[1]);
    child_move(err_p[1], STDERR_FILENO, fds[1]);
    execvp(argv[0], argv);
    avant_io_child_fail(fds[1], 2);
  }
  close(fds[1]);
  close(in_p[0]);
  close(out_p[1]);
  close(err_p[1]);
  avant_io_free_argv(argv);
  sigemptyset(&pipe_set);
  sigaddset(&pipe_set, SIGPIPE);
  sigpending(&pending);
  had_pipe = sigismember(&pending, SIGPIPE);
  pthread_sigmask(SIG_BLOCK, &pipe_set, &old_set);
  /* The pipes and the process wait are native: C memory only, the
   * task's run given back. */
  avant_task_run_give();
  avant_gc_native_begin();
  for (;;) {
    got = read(fds[0], msg, sizeof msg);
    if (got >= 0 || errno != EINTR) {
      break;
    }
  }
  close(fds[0]);
  if (got == (ssize_t)sizeof msg) {
    close(in_p[1]);
    close(out_p[0]);
    close(err_p[0]);
  } else {
    struct pollfd pf[3];
    int open_out = 1;
    int open_err = 1;
    int open_in = 1;
    if (in_n == 0) {
      close(in_p[1]);
      open_in = 0;
    } else {
      fcntl(in_p[1], F_SETFL, fcntl(in_p[1], F_GETFL) | O_NONBLOCK);
    }
    while (open_out || open_err || open_in) {
      int k = 0;
      int at_out = -1;
      int at_err = -1;
      int at_in = -1;
      if (open_out) {
        pf[k].fd = out_p[0];
        pf[k].events = POLLIN;
        at_out = k++;
      }
      if (open_err) {
        pf[k].fd = err_p[0];
        pf[k].events = POLLIN;
        at_err = k++;
      }
      if (open_in) {
        pf[k].fd = in_p[1];
        pf[k].events = POLLOUT;
        at_in = k++;
      }
      if (poll(pf, (nfds_t)k, -1) < 0) {
        if (errno == EINTR) {
          continue;
        }
        /* The output cannot be read (the kernel's memory for the poll):
         * the capture fails with that reason, not with the child's end
         * that closing its pipes brings (a SIGPIPE). */
        poll_err = errno;
        break;
      }
      if (at_out >= 0 && pf[at_out].revents) {
        if (!cap_read(out_p[0], &bufs[0])) {
          close(out_p[0]);
          open_out = 0;
        }
      }
      if (at_err >= 0 && pf[at_err].revents) {
        if (!cap_read(err_p[0], &bufs[1])) {
          close(err_p[0]);
          open_err = 0;
        }
      }
      if (at_in >= 0 && pf[at_in].revents) {
        ssize_t w = write(in_p[1], in_c + in_at, in_n - in_at);
        if (w > 0) {
          in_at += (size_t)w;
        }
        if (in_at == in_n || (w < 0 && errno != EINTR && errno != EAGAIN)) {
          close(in_p[1]);
          open_in = 0;
        }
      }
    }
    if (open_out) {
      close(out_p[0]);
    }
    if (open_err) {
      close(err_p[0]);
    }
    if (open_in) {
      close(in_p[1]);
    }
  }
  while (waitpid(pid, &st, 0) < 0) {
    if (errno != EINTR) {
      st = -1;
      break;
    }
  }
  avant_gc_native_end();
  avant_io_wait_child(0);
  avant_task_run_take();
  if (!had_pipe) {
    struct timespec zero = {0, 0};
    sigpending(&pending);
    if (sigismember(&pending, SIGPIPE)) {
      sigtimedwait(&pipe_set, NULL, &zero);
    }
  }
  pthread_sigmask(SIG_SETMASK, &old_set, NULL);
  free(in_c);
  if (got == (ssize_t)sizeof msg) {
    free(bufs[0].p);
    free(bufs[1].p);
    g_sys_errno = msg[1];
    return -1;
  }
  for (i = 0; i < 2; i++) {
    g_cap[i] = bufs[i].p;
    g_cap_n[i] = bufs[i].n;
  }
  if (g_cap[0] || g_cap[1]) {
    sys_tls_arm();
  }
  if (st == -1) {
    cap_free();
    g_sys_errno = ECHILD;
    return -1;
  }
  if (poll_err || bufs[0].err || bufs[1].err) {
    cap_free();
    g_sys_errno = poll_err ? poll_err : bufs[0].err ? bufs[0].err : bufs[1].err;
    return -1;
  }
  if (bufs[0].big || bufs[1].big) {
    int oom = bufs[0].big == 2 || bufs[1].big == 2;
    cap_free();
    g_sys_errno = oom ? ENOMEM : EFBIG;
    return -1;
  }
  if (WIFSIGNALED(st)) {
    g_sys_signal = WTERMSIG(st);
    cap_free();
    return -2;
  }
  return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

/* Appends what the last capture read from the child's stdout (which 1)
 * or stderr (2) to buf and frees it: process_output_into, which writes
 * into the caller's buffers instead of allocating two Strings. 0, or
 * EFBIG when buf would pass its ceiling (nothing appended). */
avant_int avant_sys_captured_into(avant_int which, void *buf) {
  int i = which == 2 ? 1 : 0;
  int32_t at;
  size_t n = g_cap_n[i];
  uint8_t *dst;
  if (!buf) {
    free(g_cap[i]);
    g_cap[i] = NULL;
    g_cap_n[i] = 0;
    return EINVAL;
  }
  at = (int32_t)avant_buf_size(buf);
  if (n > (size_t)INT32_MAX - (size_t)at) {
    free(g_cap[i]);
    g_cap[i] = NULL;
    g_cap_n[i] = 0;
    return EFBIG;
  }
  /* RC1/RC2: the growth may collect; the Buf is a handle, its bytes
   * read after it. */
  AVANT_GC_SCOPE(1);
  AVANT_GC_ROOT(0, &buf);
  avant_buf_ensure(buf, at + (int32_t)n);
  dst = avant_buf_bytes(buf);
  if (n > 0 && dst && g_cap[i]) {
    memcpy(dst + at, g_cap[i], n);
  }
  avant_buf_set_size(buf, at + (int32_t)n);
  free(g_cap[i]);
  g_cap[i] = NULL;
  g_cap_n[i] = 0;
  return 0;
}

/* The bytes the last capture on this thread read: 1 its stdout, 2 its
 * stderr, as a String; the C copy is freed. */
/* gc-lint: holds nothing (C memory only). */
char *avant_sys_captured(avant_int which) {
  int i = which == 2 ? 1 : 0;
  char *p = avant_io_dup(g_cap[i] ? g_cap[i] : "", g_cap_n[i]);
  free(g_cap[i]);
  g_cap[i] = NULL;
  g_cap_n[i] = 0;
  return p;
}

avant_int avant_sys_rmdir(const char *path) {
  size_t n = 0;
  const char *p = avant_str_bytes(path, &n);
  if (n == 0 || memchr(p, 0, n) != NULL) {
    g_sys_errno = EINVAL;
    return -1;
  }
  char *cpath = (char *)malloc(n + 1);
  if (!cpath) {
    g_sys_errno = ENOMEM;
    return -1;
  }
  memcpy(cpath, p, n);
  cpath[n] = 0;
  int rc = rmdir(cpath);
  g_sys_errno = rc == 0 ? 0 : errno;
  free(cpath);
  return rc == 0 ? 0 : -1;
}

/* gc-lint: holds nothing (C stack buffer only). */
char *avant_sys_cwd(void) {
  char buf[4096];
  if (!getcwd(buf, sizeof(buf))) {
    g_sys_errno = errno;
    return NULL;
  }
  g_sys_errno = 0;
  return avant_io_dup(buf, strlen(buf));
}

avant_int avant_sys_pid(void) {
  return (avant_int)getpid();
}

avant_int avant_sys_env_unset(const char *name) {
  size_t n = 0;
  const char *p = avant_str_bytes(name, &n);
  if (n == 0 || memchr(p, '=', n) != NULL || memchr(p, 0, n) != NULL) {
    g_sys_errno = EINVAL;
    return -1;
  }
  char *cname = (char *)malloc(n + 1);
  if (!cname) {
    g_sys_errno = ENOMEM;
    return -1;
  }
  memcpy(cname, p, n);
  cname[n] = 0;
  avant_gc_lock(&avant_env_mu);
  int rc = unsetenv(cname);
  int saved = rc == 0 ? 0 : errno;
  pthread_mutex_unlock(&avant_env_mu);
  g_sys_errno = saved;
  free(cname);
  return rc == 0 ? 0 : -1;
}

static int remove_dir_fd(int dirfd) {
  DIR *d = fdopendir(dirfd);
  if (!d) {
    int e = errno;
    close(dirfd);
    return e;
  }
  struct dirent *de;
  int err = 0;
  while ((de = readdir(d)) != NULL) {
    if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
      continue;
    }
    struct stat st;
    if (fstatat(dirfd, de->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
      if (errno != ENOENT) {
        err = errno;
        break;
      }
      continue;
    }
    if (S_ISDIR(st.st_mode)) {
      int sub = openat(dirfd, de->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      if (sub < 0) {
        if (errno != ENOENT) {
          err = errno;
          break;
        }
        continue;
      }
      err = remove_dir_fd(sub);
      if (err != 0) {
        break;
      }
      if (unlinkat(dirfd, de->d_name, AT_REMOVEDIR) != 0 && errno != ENOENT) {
        err = errno;
        break;
      }
    } else {
      if (unlinkat(dirfd, de->d_name, 0) != 0 && errno != ENOENT) {
        err = errno;
        break;
      }
    }
  }
  closedir(d);
  return err;
}

/* Recursively remove path without following symlinks at root or children. */
avant_int avant_sys_remove_dir_all(const char *path) {
  size_t n = 0;
  const char *p = path ? avant_str_bytes(path, &n) : NULL;
  if (!p || n == 0 || memchr(p, 0, n) != NULL) {
    g_sys_errno = EINVAL;
    return -1;
  }
  char *cpath = (char *)malloc(n + 1);
  if (!cpath) {
    g_sys_errno = ENOMEM;
    return -1;
  }
  memcpy(cpath, p, n);
  while (n > 1 && cpath[n - 1] == '/') {
    n--;
  }
  cpath[n] = '\0';
  avant_task_run_give();
  avant_gc_native_begin();
  struct stat st;
  int err = 0;
  if (lstat(cpath, &st) != 0) {
    err = errno;
  } else if (S_ISDIR(st.st_mode)) {
    int fd = open(cpath, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
      err = errno;
    } else {
      err = remove_dir_fd(fd);
      if (err == 0 && rmdir(cpath) != 0) {
        err = errno;
      }
    }
  } else {
    if (unlink(cpath) != 0) {
      err = errno;
    }
  }
  avant_gc_native_end();
  avant_task_run_take();
  free(cpath);
  g_sys_errno = err;
  return err == 0 ? 0 : -1;
}

/* gc-lint: holds nothing (C stack buffer only). */
char *avant_sys_temp_dir(void) {
  char buf[4096];
  size_t len = 0;
  avant_gc_lock(&avant_env_mu);
  const char *t = getenv("TMPDIR");
  if (!t || !t[0]) {
    t = "/tmp";
  }
  len = strlen(t);
  if (len >= sizeof(buf)) {
    len = sizeof(buf) - 1;
  }
  memcpy(buf, t, len);
  buf[len] = '\0';
  pthread_mutex_unlock(&avant_env_mu);
  return avant_io_dup(buf, len);
}

/* Creates a unique empty file in TMPDIR (or /tmp) with prefix and returns its path. */
/* gc-lint: holds nothing (C stack buffer only). */
char *avant_sys_temp_file(const char *prefix) {
  size_t pn = 0;
  const char *pp = prefix ? avant_str_bytes(prefix, &pn) : NULL;
  if (!pp || pn == 0) {
    pp = "avant-";
    pn = 6;
  }
  if (memchr(pp, '/', pn) != NULL || memchr(pp, 0, pn) != NULL ||
      (pn == 1 && pp[0] == '.') || (pn == 2 && pp[0] == '.' && pp[1] == '.')) {
    g_sys_errno = EINVAL;
    return NULL;
  }
  if (pn > 64) {
    pn = 64;
  }
  char pcopy[65];
  memcpy(pcopy, pp, pn);
  pcopy[pn] = '\0';
  char tbuf[4000];
  avant_gc_lock(&avant_env_mu);
  const char *t = getenv("TMPDIR");
  if (!t || !t[0]) {
    t = "/tmp";
  }
  size_t tlen = strlen(t);
  if (tlen >= sizeof(tbuf)) {
    pthread_mutex_unlock(&avant_env_mu);
    g_sys_errno = ENAMETOOLONG;
    return NULL;
  }
  memcpy(tbuf, t, tlen + 1);
  pthread_mutex_unlock(&avant_env_mu);
  char tmpl[4096];
  int k = snprintf(tmpl, sizeof(tmpl), "%s/%sXXXXXX", tbuf, pcopy);
  if (k <= 0 || (size_t)k >= sizeof(tmpl)) {
    g_sys_errno = ENAMETOOLONG;
    return NULL;
  }
  int fd = mkostemp(tmpl, O_CLOEXEC);
  if (fd < 0) {
    g_sys_errno = errno;
    return NULL;
  }
  close(fd);
  g_sys_errno = 0;
  return avant_io_dup(tmpl, strlen(tmpl));
}

/* ---- Streaming child process (process.spawn) ----------------------------
 *
 * Launches a child process with its stdout connected to a pipe and returns
 * an opaque handle (AvantChild *) for streaming reads via read_line and
 * reaping via wait. Zero on failure (g_sys_errno set). */
typedef struct {
  pid_t pid;
  FILE *out;
  int32_t wait_slot;
} AvantChild;

/* gc-lint: holds nothing (path and args are read before fork; C memory only). */
avant_int avant_sys_spawn_stdout(const char *path, void *args) {
  char **argv;
  pid_t pid;
  int32_t wait_slot = -1;
  int fds[2] = {-1, -1};
  int out_p[2] = {-1, -1};
  int32_t msg[2];
  ssize_t got = 0;
  sigset_t start_mask;
  g_sys_errno = 0;
  g_sys_signal = 0;
  if (sys_has_nul(path)) {
    g_sys_errno = EINVAL;
    return 0;
  }
  argv = avant_io_build_argv(path ? path : "", args);
  if (!argv) {
    int e = errno;
    g_sys_errno = e ? e : ENOMEM;
    return 0;
  }
  if (pipe2(fds, O_CLOEXEC) != 0 || pipe2(out_p, O_CLOEXEC) != 0) {
    int e = errno;
    if (fds[0] >= 0) {
      close(fds[0]);
      close(fds[1]);
    }
    if (out_p[0] >= 0) {
      close(out_p[0]);
      close(out_p[1]);
    }
    avant_io_free_argv(argv);
    g_sys_errno = e;
    return 0;
  }
  fflush(stdout);
  fflush(stderr);
  avant_gc_lock(&avant_env_mu);
  if (avant_io_start_claim(&start_mask)) {
    pid = fork();
    if (pid == 0) {
      avant_io_start_child(&start_mask);
    } else {
      avant_io_start_done(pid, &start_mask);
      if (pid > 0) {
        wait_slot = avant_io_wait_detach();
      }
    }
  } else {
    pid = -1;
    errno = ECANCELED;
  }
  if (pid != 0) {
    int e = errno;
    pthread_mutex_unlock(&avant_env_mu);
    errno = e;
  }
  if (pid < 0) {
    g_sys_errno = errno;
    close(fds[0]);
    close(fds[1]);
    close(out_p[0]);
    close(out_p[1]);
    avant_io_free_argv(argv);
    return 0;
  }
  if (pid == 0) {
    close(fds[0]);
    close(out_p[0]);
    int *keep[2] = {&out_p[1], &fds[1]};
    for (int ki = 0; ki < 2; ki++) {
      if (*keep[ki] >= 0 && *keep[ki] <= STDERR_FILENO) {
        int nf = fcntl(*keep[ki], F_DUPFD_CLOEXEC, 3);
        if (nf < 0) {
          avant_io_child_fail(fds[1], 2);
        }
        close(*keep[ki]);
        *keep[ki] = nf;
      }
    }
    child_move(out_p[1], STDOUT_FILENO, fds[1]);
    if (out_p[1] != STDOUT_FILENO) {
      close(out_p[1]);
    }
    execvp(argv[0], argv);
    avant_io_child_fail(fds[1], 1);
  }
  close(fds[1]);
  close(out_p[1]);
  avant_io_free_argv(argv);
  avant_task_run_give();
  avant_gc_native_begin();
  for (;;) {
    got = read(fds[0], msg, sizeof msg);
    if (got < 0 && errno == EINTR) {
      continue;
    }
    break;
  }
  close(fds[0]);
  if (got == (ssize_t)sizeof msg) {
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
    }
    avant_io_wait_release(wait_slot);
    avant_gc_native_end();
    avant_task_run_take();
    close(out_p[0]);
    g_sys_errno = msg[1];
    return 0;
  }
  avant_gc_native_end();
  avant_task_run_take();
  FILE *f = fdopen(out_p[0], "rb");
  if (!f) {
    int e = errno;
    int st = 0;
    close(out_p[0]);
    (void)kill(pid, SIGKILL);
    avant_task_run_give();
    avant_gc_native_begin();
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
    }
    avant_io_wait_release(wait_slot);
    avant_gc_native_end();
    avant_task_run_take();
    g_sys_errno = e;
    return 0;
  }
  AvantChild *c = (AvantChild *)malloc(sizeof(AvantChild));
  if (!c) {
    int st = 0;
    fclose(f);
    (void)kill(pid, SIGKILL);
    avant_task_run_give();
    avant_gc_native_begin();
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
    }
    avant_io_wait_release(wait_slot);
    avant_gc_native_end();
    avant_task_run_take();
    g_sys_errno = ENOMEM;
    return 0;
  }
  c->pid = pid;
  c->out = f;
  c->wait_slot = wait_slot;
  g_sys_errno = 0;
  return (avant_int)(intptr_t)c;
}

avant_int avant_sys_child_pid(avant_int handle) {
  if (handle == 0) {
    return 0;
  }
  AvantChild *c = (AvantChild *)(intptr_t)handle;
  return (avant_int)c->pid;
}

/* gc-lint: holds nothing (delegates to avant_sys_read_line). */
char *avant_sys_child_read_line(avant_int handle) {
  if (handle == 0) {
    g_sys_errno = EBADF;
    return NULL;
  }
  AvantChild *c = (AvantChild *)(intptr_t)handle;
  if (!c->out) {
    g_sys_errno = 0;
    return NULL;
  }
  return avant_sys_read_line((avant_int)(intptr_t)c->out);
}

avant_int avant_sys_child_wait(avant_int handle) {
  if (handle == 0) {
    g_sys_errno = EBADF;
    return -1;
  }
  AvantChild *c = (AvantChild *)(intptr_t)handle;
  pid_t pid = c->pid;
  int32_t wait_slot = c->wait_slot;
  if (c->out) {
    fclose(c->out);
    c->out = NULL;
  }
  free(c);
  int st = 0;
  int err = 0;
  avant_task_run_give();
  avant_gc_native_begin();
  while (waitpid(pid, &st, 0) < 0) {
    if (errno == EINTR) {
      continue;
    }
    err = errno;
    break;
  }
  avant_io_wait_release(wait_slot);
  avant_gc_native_end();
  avant_task_run_take();
  if (err != 0) {
    g_sys_errno = err;
    g_sys_signal = 0;
    return -1;
  }
  if (WIFSIGNALED(st)) {
    g_sys_errno = 0;
    g_sys_signal = WTERMSIG(st);
    return -2;
  }
  g_sys_errno = 0;
  g_sys_signal = 0;
  return WIFEXITED(st) ? (avant_int)WEXITSTATUS(st) : 0;
}

/* ---- Interactive password read (std.io.read_password) -------------------
 *
 * Serializes TTY password reads, verifies ECHO is disabled before reading
 * (returning IoError instead of echoing plaintext on failure), installs
 * temporary signal handlers to restore terminal attributes on Ctrl+C /
 * SIGTERM / SIGHUP / SIGQUIT, and reads directly from STDIN_FILENO into a
 * local wiped buffer so plaintext never enters stdin's FILE buffer. */
static pthread_mutex_t g_pw_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t g_pw_sig = 0;

static void pw_on_signal(int sig) {
  g_pw_sig = sig;
}

static void sys_wipe_buf(char *p, size_t n) {
  if (p && n > 0) {
    volatile char *vp = (volatile char *)p;
    for (size_t i = 0; i < n; i++) {
      vp[i] = 0;
    }
  }
}

static int pw_tcgetattr(int fd, struct termios *t) {
  while (tcgetattr(fd, t) != 0) {
    if (errno == EINTR) {
      continue;
    }
    return -1;
  }
  return 0;
}

static int pw_tcsetattr(int fd, const struct termios *t) {
  while (tcsetattr(fd, TCSANOW, t) != 0) {
    if (errno == EINTR) {
      continue;
    }
    return -1;
  }
  return 0;
}

/* gc-lint: holds nothing (prompt copied before native read; returns avant_io_dup copy). */
char *avant_sys_read_password(const char *prompt) {
  char *pcopy = NULL;
  size_t pn = 0;
  if (prompt) {
    const char *pp = avant_str_bytes(prompt, &pn);
    if (pp && pn > 0) {
      pcopy = (char *)malloc(pn);
      if (!pcopy) {
        g_sys_errno = ENOMEM;
        return NULL;
      }
      memcpy(pcopy, pp, pn);
    }
  }
  avant_gc_lock(&g_pw_mu);
  int tty = isatty(STDIN_FILENO);
  struct termios old_t;
  struct sigaction old_sa[4];
  int sig_installed[4] = {0, 0, 0, 0};
  static const int pw_sigs[4] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT};
  int echo_disabled = 0;
  int err = 0;
  int eof = 0;
  char *buf = NULL;
  size_t len = 0;
  size_t cap = 0;
  int caught_sig = 0;

  if (tty) {
    if (pw_tcgetattr(STDIN_FILENO, &old_t) != 0) {
      err = errno ? errno : EIO;
      goto done;
    }
    g_pw_sig = 0;
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = pw_on_signal;
    sigemptyset(&sa.sa_mask);
    for (int i = 0; i < 4; i++) {
      if (sigaction(pw_sigs[i], NULL, &old_sa[i]) == 0 && old_sa[i].sa_handler != SIG_IGN) {
        if (sigaction(pw_sigs[i], &sa, NULL) == 0) {
          sig_installed[i] = 1;
        }
      }
    }
    struct termios noecho = old_t;
    noecho.c_lflag &= ~(tcflag_t)ECHO;
    if (pw_tcsetattr(STDIN_FILENO, &noecho) != 0) {
      err = errno ? errno : EIO;
      goto done;
    }
    struct termios actual;
    if (pw_tcgetattr(STDIN_FILENO, &actual) != 0 || (actual.c_lflag & ECHO) != 0) {
      err = errno ? errno : EIO;
      (void)pw_tcsetattr(STDIN_FILENO, &old_t);
      goto done;
    }
    echo_disabled = 1;
    if (pcopy && pn > 0) {
      (void)fwrite(pcopy, 1, pn, stderr);
      fflush(stderr);
    }
  }

  avant_task_run_give();
  avant_gc_native_begin();
  for (;;) {
    if (tty && g_pw_sig != 0) {
      err = EINTR;
      break;
    }
    char ch = 0;
    ssize_t got = read(STDIN_FILENO, &ch, 1);
    if (got < 0) {
      if (errno == EINTR) {
        if (tty && g_pw_sig != 0) {
          err = EINTR;
          break;
        }
        continue;
      }
      err = errno ? errno : EIO;
      break;
    }
    if (got == 0) {
      if (len == 0) {
        eof = 1;
      }
      break;
    }
    if (ch == '\n') {
      break;
    }
    if (len >= (size_t)AVANT_SIZE_MAX) {
      err = EFBIG;
      break;
    }
    if (len + 1 > cap) {
      size_t ncap = cap ? cap * 2 : 64;
      if (ncap > (size_t)AVANT_SIZE_MAX) {
        ncap = (size_t)AVANT_SIZE_MAX;
      }
      char *nbuf = (char *)malloc(ncap);
      if (!nbuf) {
        err = ENOMEM;
        break;
      }
      if (buf) {
        memcpy(nbuf, buf, len);
        sys_wipe_buf(buf, cap);
        free(buf);
      }
      buf = nbuf;
      cap = ncap;
    }
    buf[len++] = ch;
  }
  avant_gc_native_end();
  avant_task_run_take();

done:
  if (echo_disabled) {
    (void)pw_tcsetattr(STDIN_FILENO, &old_t);
    (void)fputc('\n', stderr);
    fflush(stderr);
  }
  for (int i = 0; i < 4; i++) {
    if (sig_installed[i]) {
      (void)sigaction(pw_sigs[i], &old_sa[i], NULL);
    }
  }
  if (tty) {
    caught_sig = (int)g_pw_sig;
  }
  pthread_mutex_unlock(&g_pw_mu);
  free(pcopy);

  if (caught_sig != 0) {
    sys_wipe_buf(buf, cap);
    free(buf);
    raise(caught_sig);
    g_sys_errno = EINTR;
    return NULL;
  }
  if (err != 0 || eof) {
    sys_wipe_buf(buf, cap);
    free(buf);
    g_sys_errno = err;
    return NULL;
  }
  if (len > 0 && buf[len - 1] == '\r') {
    len -= 1;
  }
  g_sys_errno = 0;
  char *out = avant_io_dup(buf ? buf : "", len);
  sys_wipe_buf(buf, cap);
  free(buf);
  return out;
}

