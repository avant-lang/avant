#include <sys/stat.h>
#include <sys/un.h>

static void timers_close(AvantHttpServer *srv) {
  if (srv->ptimer) {
    us_timer_close(srv->ptimer);
    srv->ptimer = NULL;
  }
}

avant_int avant_http_timer_index(void *evp) {
  return ((HttpTimer *)evp)->index;
}

/* Server.every: a timer of `ms` milliseconds (1 or more, checked by
 * std.http), started when serve starts. It is a record in the server's
 * list, run by the server's one program timer (timers_fire), so it needs
 * no descriptor and cannot fail but for memory, which traps. */
void avant_http_add_timer(void *srvp, avant_int ms) {
  AvantHttpServer *srv = (AvantHttpServer *)srvp;
  HttpTimer *next;
  if (!srv) {
    return;
  }
  next = (HttpTimer *)realloc(srv->timers, sizeof(HttpTimer) * (size_t)(srv->ntimers + 1));
  if (!next) {
    avant_trap_text("out of memory adding a timer to the server");
  }
  srv->timers = next;
  next[srv->ntimers].ms = ms > INT32_MAX ? INT32_MAX : (uint32_t)ms;
  next[srv->ntimers].index = srv->ntimers;
  next[srv->ntimers].next_ns = 0;
  next[srv->ntimers].ran = 0;
  srv->ntimers++;
}

static void srv_pre(struct us_loop_t *loop) {
  (void)loop;
}

static void srv_post(struct us_loop_t *loop) {
  (void)loop;
}

/* Bound (host, port) pairs owned by live servers in this process.
 * SO_REUSEPORT lets every loop of one server share its port, but it
 * would also let a second server bind the same port; the contract is
 * that a second listen fails. The registry keeps the
 * sharing intra-server. */
typedef struct ListenReg {
  char host[64];
  int32_t port;
  AvantHttpServer *srv;
} ListenReg;

static pthread_mutex_t g_listen_mu = PTHREAD_MUTEX_INITIALIZER;
static ListenReg *g_listen_regs;
static int g_listen_n;
static int g_listen_cap;

/* Atomically checks whether (host, port) is already claimed by another
 * server and, if not, reserves it for `srv` under g_listen_mu.
 * Returns 0 on success, 1 if already taken, -1 on OOM. */
static int listen_reg_reserve(const char *host, int32_t port,
                              AvantHttpServer *srv) {
  int i;
  pthread_mutex_lock(&g_listen_mu);
  for (i = 0; i < g_listen_n; i++) {
    if (g_listen_regs[i].srv != srv &&
        g_listen_regs[i].port == port &&
        strcmp(g_listen_regs[i].host, host) == 0) {
      pthread_mutex_unlock(&g_listen_mu);
      return 1;
    }
  }
  if (g_listen_n == g_listen_cap) {
    int cap = g_listen_cap ? g_listen_cap * 2 : 8;
    ListenReg *next = (ListenReg *)realloc(g_listen_regs,
                                           (size_t)cap * sizeof(ListenReg));
    if (!next) {
      pthread_mutex_unlock(&g_listen_mu);
      return -1;
    }
    g_listen_regs = next;
    g_listen_cap = cap;
  }
  snprintf(g_listen_regs[g_listen_n].host,
           sizeof(g_listen_regs[g_listen_n].host), "%s", host);
  g_listen_regs[g_listen_n].port = port;
  g_listen_regs[g_listen_n].srv = srv;
  g_listen_n++;
  pthread_mutex_unlock(&g_listen_mu);
  return 0;
}

static void listen_reg_add(const char *host, int32_t port,
                           AvantHttpServer *srv) {
  pthread_mutex_lock(&g_listen_mu);
  if (g_listen_n == g_listen_cap) {
    int cap = g_listen_cap ? g_listen_cap * 2 : 8;
    ListenReg *next = (ListenReg *)realloc(g_listen_regs,
                                           (size_t)cap * sizeof(ListenReg));
    if (!next) {
      pthread_mutex_unlock(&g_listen_mu);
      return;
    }
    g_listen_regs = next;
    g_listen_cap = cap;
  }
  snprintf(g_listen_regs[g_listen_n].host,
           sizeof(g_listen_regs[g_listen_n].host), "%s", host);
  g_listen_regs[g_listen_n].port = port;
  g_listen_regs[g_listen_n].srv = srv;
  g_listen_n++;
  pthread_mutex_unlock(&g_listen_mu);
}

static void listen_reg_remove(AvantHttpServer *srv) {
  int i;
  pthread_mutex_lock(&g_listen_mu);
  for (i = 0; i < g_listen_n; i++) {
    if (g_listen_regs[i].srv == srv) {
      g_listen_n--;
      g_listen_regs[i] = g_listen_regs[g_listen_n];
      break;
    }
  }
  pthread_mutex_unlock(&g_listen_mu);
}

static void loop_teardown(HttpLoop *hl) {
  if (hl->sweep) {
    us_timer_close(hl->sweep);
    hl->sweep = NULL;
  }
  loop_listens_close(hl);
  free(hl->more);
  hl->more = NULL;
  if (hl->loop) {
    /* A closed listening socket waits on the loop's close list for the
     * end of the loop's turn (uSockets frees it there: it may be inside
     * its accept loop); the loop has ended or never ran, so no turn
     * comes, and each loop of a stopped server kept its socket. Freed
     * here, before the context and the loop it names. */
    us_internal_free_closed_sockets(hl->loop);
  }
  if (hl->ctx) {
    us_socket_context_free(0, hl->ctx);
    hl->ctx = NULL;
  }
  if (hl->loop) {
    us_loop_free(hl->loop);
    hl->loop = NULL;
  }
}

static void srv_teardown(AvantHttpServer *srv) {
  int i;
  /* First: a closer that found the server finishes before it is freed. */
  srv_live_remove(srv);
  listen_reg_remove(srv);
  /* Live connections free their own WsConn in srv_on_close; anything
   * registered here at teardown belongs to a socket already gone. */
  for (;;) {
    AvantWsConn *ws;
    AvantWsConn **link2 = &g_ws_all;
    pthread_mutex_lock(&g_ws_mu);
    ws = srv->ws_all;
    if (!ws) {
      pthread_mutex_unlock(&g_ws_mu);
      break;
    }
    srv->ws_all = ws->next_all;
    while (*link2 && *link2 != ws) {
      link2 = &(*link2)->next_global;
    }
    if (*link2 == ws) {
      *link2 = ws->next_global;
    }
    pthread_mutex_unlock(&g_ws_mu);
    ws_record_release(ws);
  }
  timers_close(srv);
  free(srv->timers);
  for (i = 0; i < srv->nroutes; i++) {
    free(srv->routes[i].method);
    free(srv->routes[i].path);
  }
  free(srv->routes);
  for (i = 0; i < srv->nloops; i++) {
    loop_teardown(&srv->loops[i]);
  }
  free(srv->loops);
  if (srv->unix_path) {
    unlink(srv->unix_path);
    free(srv->unix_path);
  }
  free(srv);
}

/* Creates one loop; binds it to `port` (loop 0 may pass 0 and learn
 * the ephemeral port, later loops reuse srv->port). Returns 0 ok. */
static int loop_create(AvantHttpServer *srv, HttpLoop *hl, const char *host,
                       int32_t port) {
  struct us_socket_context_options_t options;
  hl->srv = srv;
  hl->loop = us_create_loop(0, US_LOOP_CB(srv_on_wakeup), srv_pre, srv_post,
                            (unsigned int)sizeof(HttpLoop *));
  if (!hl->loop) {
    return 1;
  }
  *(HttpLoop **)us_loop_ext(hl->loop) = hl;
  memset(&options, 0, sizeof(options));
  hl->ctx = us_create_socket_context(0, hl->loop, (int)sizeof(HttpLoop *),
                                     options);
  if (!hl->ctx) {
    return 1;
  }
  *(HttpLoop **)us_socket_context_ext(0, hl->ctx) = hl;
  us_socket_context_on_open(0, hl->ctx, srv_on_open);
  us_socket_context_on_data(0, hl->ctx, srv_on_data);
  us_socket_context_on_writable(0, hl->ctx, srv_on_writable);
  us_socket_context_on_close(0, hl->ctx, srv_on_close);
  us_socket_context_on_timeout(0, hl->ctx, srv_on_timeout);
  us_socket_context_on_long_timeout(0, hl->ctx, srv_on_timeout);
  us_socket_context_on_end(0, hl->ctx, srv_on_end);
  if (port < 0) {
    hl->listen = us_socket_context_listen_unix(0, hl->ctx, host, 0,
                                               (int)sizeof(ConnNode));
  } else {
    hl->listen = us_socket_context_listen(0, hl->ctx, host, (int)port, 0,
                                          (int)sizeof(ConnNode));
  }
  if (!hl->listen) {
    return 1;
  }
  /* The deadlines' sweep (started by serve), a timer that does not keep
   * the loop running: the loop drains as before. */
  hl->sweep = us_create_timer(hl->loop, 1, (unsigned int)sizeof(HttpLoop *));
  if (!hl->sweep) {
    return 1;
  }
  *(HttpLoop **)us_timer_ext(hl->sweep) = hl;
  if (hl == &srv->loops[0]) {
    /* The program's timers' one timer (Server.every), made with the
     * first loop like its sweep, so `every` needs no descriptor of its
     * own; it does not keep the loop running either. */
    srv->ptimer = us_create_timer(hl->loop, 1, (unsigned int)sizeof(AvantHttpServer *));
    if (!srv->ptimer) {
      return 1;
    }
    *(AvantHttpServer **)us_timer_ext(srv->ptimer) = srv;
  }
  return 0;
}

/* The memory limit of the container the process runs in: the smallest
 * cgroup v2 memory.max from its own cgroup up (or cgroup v1's
 * memory.limit_in_bytes), 0 when there is none. */
static int64_t read_limit_file(const char *path) {
  char text[64];
  ssize_t n;
  long long v;
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return 0;
  }
  n = read(fd, text, sizeof text - 1);
  close(fd);
  if (n <= 0) {
    return 0;
  }
  text[n] = 0;
  if (text[0] < '0' || text[0] > '9' || sscanf(text, "%lld", &v) != 1 || v <= 0 ||
      v >= (1LL << 60)) {
    return 0;
  }
  return (int64_t)v;
}

static int64_t http_container_memory(void) {
  char line[512];
  char path[700];
  int64_t best = 0;
  FILE *f = fopen("/proc/self/cgroup", "re");
  if (f) {
    while (fgets(line, sizeof line, f)) {
      if (strncmp(line, "0::", 3) == 0) {
        char *rel = line + 3;
        char *end = rel + strlen(rel);
        while (end > rel && (end[-1] == '\n' || end[-1] == '/')) {
          *--end = 0;
        }
        for (;;) {
          int64_t v;
          snprintf(path, sizeof path, "/sys/fs/cgroup%s/memory.max", rel);
          v = read_limit_file(path);
          if (v > 0 && (best == 0 || v < best)) {
            best = v;
          }
          end = strrchr(rel, '/');
          if (!end) {
            break;
          }
          *end = 0;
        }
      }
    }
    fclose(f);
  }
  if (best == 0) {
    best = read_limit_file("/sys/fs/cgroup/memory/memory.limit_in_bytes");
  }
  return best;
}

static int http_str_has_nul(const char *s) {
  if (!s) {
    return 0;
  }
  size_t n = 0;
  const char *p = avant_str_bytes(s, &n);
  return p && n > 0 && memchr(p, 0, n) != NULL;
}

/* `loops` <= 0 means the runtime's chosen thread count. */
void *avant_http_listen(const char *host, avant_int port, avant_int max_body,
                        avant_int loops, avant_int max_message) {
  AvantHttpServer *srv;
  int n;
  int i;
  set_status(0);
  /* A port is 0..65535 and the limits and loop count C ints: anything else
   * fails like a port that cannot be bound. */
  if (http_str_has_nul(host) || port < 0 || port > 65535 || loops > 4096 || max_body < 0 || max_body > INT32_MAX || max_message > INT32_MAX) {
    set_status(1);
    return NULL;
  }
  n = loops > 0 ? (int)loops : (int)avant_pool_size_fix();
  if (n < 1) {
    n = 1;
  }
  srv = (AvantHttpServer *)calloc(1, sizeof(AvantHttpServer));
  if (!srv) {
    set_status(4);
    return NULL;
  }
  srv->max_body = (int32_t)max_body;
  srv->max_message = max_message > 0 ? (int32_t)max_message : 1048576;
  idle_limit(HTTP_IDLE_TIMEOUT_MS, &srv->idle_secs, &srv->idle_mins);
  idle_limit(HTTP_IDLE_TIMEOUT_MS, &srv->ws_idle_secs, &srv->ws_idle_mins);
  srv->ws_write_chunk = http_ws_write_chunk();
  srv->head_ms = HTTP_HEAD_TIMEOUT_MS;
  srv->rate = HTTP_MIN_RATE;
  srv->grace_ms = HTTP_RATE_GRACE_MS;
  srv->body_budget = HTTP_BODY_BUDGET;
  srv->mem_ceiling = -1;
  srv->max_conns = HTTP_MAX_CONNS;
  srv->shutdown_ms = HTTP_SHUTDOWN_MS;
  srv->reply_ms = HTTP_REPLY_MS;
  srv->loops = (HttpLoop *)calloc((size_t)n, sizeof(HttpLoop));
  if (!srv->loops) {
    free(srv);
    set_status(4);
    return NULL;
  }
  srv->nloops = n;
  if (port != 0) {
    int r = listen_reg_reserve(host, (int32_t)port, srv);
    if (r != 0) {
      free(srv->loops);
      free(srv);
      set_status(r < 0 ? 4 : 1);
      return NULL;
    }
  }
  for (i = 0; i < n; i++) {
    int32_t p = i == 0 ? (int32_t)port : srv->port;
    if (loop_create(srv, &srv->loops[i], host, p) != 0) {
      srv->nloops = i + 1;
      srv_teardown(srv);
      set_status(1);
      return NULL;
    }
    if (i == 0) {
      srv->port = us_socket_local_port(
          0, (struct us_socket_t *)srv->loops[0].listen);
    }
  }
  if (port == 0) {
    listen_reg_add(host, srv->port, srv);
  }
  srv_live_add(srv);
  return srv;
}

void *avant_http_listen_unix(const char *path, avant_int max_body,
                             avant_int max_message) {
  AvantHttpServer *srv;
  set_status(0);
  if (!path || !path[0] || http_str_has_nul(path) ||
      avant_str_n(path) >= sizeof(((struct sockaddr_un *)0)->sun_path) ||
      max_body < 0 || max_body > INT32_MAX || max_message > INT32_MAX) {
    set_status(1);
    return NULL;
  }
  srv = (AvantHttpServer *)calloc(1, sizeof(AvantHttpServer));
  if (!srv) {
    set_status(4);
    return NULL;
  }
  srv->max_body = (int32_t)max_body;
  srv->max_message = max_message > 0 ? (int32_t)max_message : 1048576;
  idle_limit(HTTP_IDLE_TIMEOUT_MS, &srv->idle_secs, &srv->idle_mins);
  idle_limit(HTTP_IDLE_TIMEOUT_MS, &srv->ws_idle_secs, &srv->ws_idle_mins);
  srv->ws_write_chunk = http_ws_write_chunk();
  srv->head_ms = HTTP_HEAD_TIMEOUT_MS;
  srv->rate = HTTP_MIN_RATE;
  srv->grace_ms = HTTP_RATE_GRACE_MS;
  srv->body_budget = HTTP_BODY_BUDGET;
  srv->mem_ceiling = -1;
  srv->max_conns = HTTP_MAX_CONNS;
  srv->shutdown_ms = HTTP_SHUTDOWN_MS;
  srv->reply_ms = HTTP_REPLY_MS;
  srv->loops = (HttpLoop *)calloc(1, sizeof(HttpLoop));
  if (!srv->loops) {
    free(srv);
    set_status(4);
    return NULL;
  }
  srv->nloops = 1;
  {
    struct stat st_unix;
    if (lstat(path, &st_unix) == 0) {
      if (!S_ISSOCK(st_unix.st_mode)) {
        srv_teardown(srv);
        set_status(1);
        return NULL;
      }
      unlink(path);
    }
  }
  if (loop_create(srv, &srv->loops[0], path, -1) != 0) {
    srv_teardown(srv);
    set_status(1);
    return NULL;
  }
  srv->unix_path = strdup(path);
  srv->port = 0;
  srv_live_add(srv);
  return srv;
}

static volatile sig_atomic_t g_prefork_stop = 0;
static struct sigaction g_prefork_old_term;
static struct sigaction g_prefork_old_int;
static int g_prefork_armed = 0;

static void prefork_sig_handler(int sig) {
  (void)sig;
  g_prefork_stop = 1;
}

void avant_http_prefork_arm_signals(void) {
  struct sigaction sa;
  g_prefork_stop = 0;
  memset(&sa, 0, sizeof(sa));
  sa.sa_handler = prefork_sig_handler;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = 0; /* no SA_RESTART so waitpid wakes on SIGTERM/SIGINT */
  if (!g_prefork_armed) {
    sigaction(SIGTERM, &sa, &g_prefork_old_term);
    sigaction(SIGINT, &sa, &g_prefork_old_int);
    g_prefork_armed = 1;
  } else {
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
  }
}

void avant_http_prefork_disarm_signals(void) {
  if (g_prefork_armed) {
    sigaction(SIGTERM, &g_prefork_old_term, NULL);
    sigaction(SIGINT, &g_prefork_old_int, NULL);
    g_prefork_armed = 0;
  }
  g_prefork_stop = 0;
}

avant_int avant_http_prefork_stopped(void) {
  return g_prefork_stop ? 1 : 0;
}

avant_int avant_http_fork_worker(void) {
  fflush(stdout);
  fflush(stderr);
  pid_t p = fork();
  if (p == 0) {
    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    g_prefork_armed = 0;
    g_prefork_stop = 0;
  }
  return (avant_int)p;
}

avant_int avant_http_wait_any(int32_t *out_status) {
  int st = 0;
  pid_t p = waitpid(-1, &st, 0);
  if (out_status) {
    if (p > 0) {
      if (WIFEXITED(st)) {
        *out_status = (int32_t)WEXITSTATUS(st);
      } else if (WIFSIGNALED(st)) {
        *out_status = -(int32_t)WTERMSIG(st);
      } else {
        *out_status = 1;
      }
    } else {
      *out_status = 0;
    }
  }
  if (p < 0) {
    return errno == EINTR ? -1 : -2;
  }
  return (avant_int)p;
}

avant_int avant_http_kill_worker(avant_int pid, avant_int sig) {
  if (pid <= 0) {
    return -1;
  }
  return (avant_int)kill((pid_t)pid, (int)sig);
}

void avant_http_exit_worker(avant_int code) {
  _exit((int)code);
}

avant_int avant_http_wait_any_nowait(int32_t *out_status) {
  int st = 0;
  pid_t p;
  do {
    p = waitpid(-1, &st, WNOHANG);
  } while (p < 0 && errno == EINTR);
  if (out_status) {
    if (p > 0) {
      if (WIFEXITED(st)) {
        *out_status = (int32_t)WEXITSTATUS(st);
      } else if (WIFSIGNALED(st)) {
        *out_status = -(int32_t)WTERMSIG(st);
      } else {
        *out_status = 1;
      }
    } else {
      *out_status = 0;
    }
  }
  if (p < 0) {
    return -2;
  }
  return (avant_int)p;
}

void avant_http_sleep_ms(int32_t ms) {
  if (ms <= 0) {
    return;
  }
  struct timespec ts;
  ts.tv_sec = ms / 1000;
  ts.tv_nsec = (long)(ms % 1000) * 1000000L;
  nanosleep(&ts, NULL);
}

int32_t avant_http_chmod_unix(const char *path, int32_t mode) {
  if (!path || !path[0] || http_str_has_nul(path) || mode <= 0) {
    return -1;
  }
  return chmod(path, (mode_t)mode) == 0 ? 0 : -1;
}

avant_int avant_http_closer_id(void *srvp) {
  AvantHttpServer *srv = (AvantHttpServer *)srvp;
  return srv ? srv->closer_id : 0;
}

/* Server.closer's close, from any thread: the server stops as close
 * stops it (its loops are woken and close their listening sockets and
 * connections; serve returns). Under g_srv_mu, so the server cannot be
 * torn down meanwhile; a server served no more is not found. A server
 * not serving yet keeps the request: serve returns at once (its wakeup
 * waits in the loop when serve starts it). Returns 1 when found. */
avant_int avant_http_close_by_id(avant_int id) {
  AvantHttpServer *srv;
  int i;
  pthread_mutex_lock(&g_srv_mu);
  for (srv = g_srv_live; srv; srv = srv->next_live) {
    if (srv->closer_id == id) {
      break;
    }
  }
  if (srv) {
    __atomic_store_n(&srv->closing, 1, __ATOMIC_RELAXED);
    for (i = 0; i < srv->nloops; i++) {
      if (srv->loops[i].loop) {
        us_wakeup_loop(srv->loops[i].loop);
      }
    }
  }
  pthread_mutex_unlock(&g_srv_mu);
  return srv ? 1 : 0;
}

avant_int avant_http_port(void *srvp) {
  AvantHttpServer *srv = (AvantHttpServer *)srvp;
  return srv ? srv->port : 0;
}

/* Loop threads follow the pool's registration model: register with
 * the collector before the first dispatch, allocate young in their own
 * young blocks while serving (the mature space before),
 * unregister after the loop has drained (no Avant frame is active
 * then). */
static void loop_hand_over(AvantHttpServer *srv, HttpLoop *dead);
static int loop_adopt_listen(AvantHttpServer *srv, HttpLoop *dead);

static void *loop_thread_main(void *arg) {
  HttpLoop *hl = (HttpLoop *)arg;
  avant_gc_register_thread();
  avant_stack_role(AVANT_STACK_LOOP);
  /* The C callback trampoline batches its roots into the current
   * frame without entering (it forwards to the entering dispatch
   * function), so a loop thread needs a base frame for the whole
   * serve, the way the serving thread already has its `serve` frame.
   * Its slots name the pinned state and a C request pointer, never a
   * nursery object, so scanning it between dispatches is safe. */
  avant_gc_enter();
  loop_run_native(hl->loop);
  avant_gc_leave();
  avant_gc_unregister_thread();
  cork_release();
  return NULL;
}

avant_int avant_http_serve(void *srvp, void *state, void *cb, void *ws_cb,
                           void *timer_cb) {
  AvantHttpServer *srv = (AvantHttpServer *)srvp;
  int i;
  int served_given;
  if (!srv || !srv->loops || srv->nloops < 1) {
    set_status(1);
    return 1;
  }
  if (__atomic_load_n(&srv->closing, __ATOMIC_RELAXED)) {
    /* A closer stopped it before it served: std.http releases it. */
    return 2;
  }
  /* srv (C memory) holds the state across every dispatch, which
   * collects; with one loop the program can stay unshared, where a young
   * collection may move it (S+). Pinned for the serve. */
  avant_pin(state);
  srv->state = state;
  srv->dispatch = (AvantHttpDispatch)cb;
  srv->ws_dispatch = (AvantHttpDispatch)ws_cb;
  srv->timer_dispatch = (AvantHttpDispatch)timer_cb;
  srv->running = 1;
  {
    /* Each program timer's first deadline is its period from now. The
     * timer's callback is set and its descriptor polled once here,
     * disarmed; timers_arm arms it. */
    int64_t now = timers_now_ns();
    for (i = 0; i < srv->ntimers; i++) {
      srv->timers[i].next_ns = now + (int64_t)srv->timers[i].ms * 1000000;
    }
    if (srv->ptimer && srv->ntimers > 0) {
      us_timer_set(srv->ptimer, US_TIMER_CB(timers_fire), 0, 0);
    }
    timers_arm(srv, now);
  }
  if (srv->mem_ceiling < 0) {
    int64_t limit = http_container_memory();
    srv->mem_ceiling = limit > 0 ? limit / 10 * 9 : 0;
  }
  {
    /* The connection limit is capped by the file-descriptor limit: past
     * it accept fails and uSockets polls the listening socket again at
     * once, a busy loop, instead of the limit's eviction. The loops keep
     * a few descriptors each (epoll, the wakeup, two timers and the first
     * loop's program timer, the listen socket), and the program keeps 64
     * for its files and clients. */
    struct rlimit rl;
    if (srv->max_conns && getrlimit(RLIMIT_NOFILE, &rl) == 0 &&
        rl.rlim_cur != RLIM_INFINITY) {
      int64_t cap = (int64_t)rl.rlim_cur - 64 - 8 * (int64_t)srv->nloops;
      if (cap < 1) {
        cap = 1;
      }
      if (srv->max_conns > cap) {
        srv->max_conns = cap;
      }
    }
  }
  {
    int iv = sweep_interval(srv);
    for (i = 0; i < srv->nloops; i++) {
      us_timer_set(srv->loops[i].sweep, US_TIMER_CB(loop_sweep), iv, iv);
    }
  }
  for (i = 1; i < srv->nloops; i++) {
    if (pthread_create(&srv->loops[i].thread, NULL, loop_thread_main,
                       &srv->loops[i]) == 0) {
      srv->loops[i].spawned = 1;
    } else {
      /* The system refused this loop's thread: its listening socket is
       * moved to the first loop (loop_adopt_listen), which accepts what
       * the kernel gives it, its backlog included, and serving continues
       * on fewer threads. The socket stays open in the port's
       * SO_REUSEPORT group throughout, so no connection reaching it is
       * refused or reset. Only when the first loop cannot take it is it
       * handed over and closed (loop_hand_over). Nothing else touches the
       * loop: its thread never ran, so a closed socket is freed now. */
      HttpLoop *hl = &srv->loops[i];
      srv->loops[i].spawned = 0;
      if (hl->listen && loop_adopt_listen(srv, hl) != 0) {
        loop_hand_over(srv, hl);
        us_internal_free_closed_sockets(hl->loop);
      }
    }
  }
  /* A task serving gives its pool run back for the whole serve, as a
   * blocking call does: the handlers this thread runs meanwhile run
   * outside the pool's count, as every other loop's do. */
  served_given = avant_task_serve_begin();
  loop_run_native(srv->loops[0].loop);
  cork_release();
  avant_gc_native_begin();
  for (i = 1; i < srv->nloops; i++) {
    if (srv->loops[i].spawned) {
      pthread_join(srv->loops[i].thread, NULL);
      srv->loops[i].spawned = 0;
    }
  }
  avant_gc_native_end();
  avant_task_serve_end(served_given);
  srv->running = 0;
  srv_teardown(srv);
  avant_unpin(state);
  return 0;
}


/* A loop whose thread the system refused: its listening socket, bound
 * with the others through SO_REUSEPORT and given its share of the port's
 * connections, is moved to the first loop, on the serving thread before
 * that loop runs: out of the refused loop's poll set and context, into the
 * first loop's, where its connections (those already in its backlog too)
 * are accepted and served as the first loop's own. The socket is never
 * closed, so the kernel keeps routing to it and no connection is lost.
 * Returns 1, with the socket where it was, when the first loop cannot take
 * it (no memory for its list, or the poll set refused it). */
static int loop_adopt_listen(AvantHttpServer *srv, HttpLoop *dead) {
  HttpLoop *first = &srv->loops[0];
  struct us_listen_socket_t *ls = dead->listen;
  struct us_poll_t *p = (struct us_poll_t *)ls;
  if (!first->more) {
    first->more = (struct us_listen_socket_t **)calloc((size_t)srv->nloops, sizeof(*first->more));
    if (!first->more) {
      return 1;
    }
  }
  us_poll_stop(p, dead->loop);
  us_internal_socket_context_unlink_listen_socket(dead->ctx, ls);
  dead->loop->num_polls--;
  us_poll_start(p, first->loop, LIBUS_SOCKET_READABLE);
#ifdef LIBUS_USE_EPOLL
  {
    /* us_poll_start does not say whether the poll set took the socket: a
     * change of its events fails when it did not. */
    struct epoll_event ev;
    ev.events = LIBUS_SOCKET_READABLE;
    ev.data.ptr = p;
    if (epoll_ctl(first->loop->fd, EPOLL_CTL_MOD, us_poll_fd(p), &ev) != 0) {
      us_poll_start(p, dead->loop, LIBUS_SOCKET_READABLE);
      us_internal_socket_context_link_listen_socket(dead->ctx, ls);
      dead->loop->num_polls++;
      return 1;
    }
  }
#endif
  us_internal_socket_context_link_listen_socket(first->ctx, ls);
  first->loop->num_polls++;
  first->more[first->nmore++] = ls;
  dead->listen = NULL;
  return 0;
}

/* A loop whose thread the system refused serves nothing, but its
 * listening socket, bound with the others through SO_REUSEPORT, took its
 * share of the connections, which nobody ever accepted: a client's
 * request waited for good. On the serving thread, before the first loop
 * runs: the connections already in the socket's backlog are accepted
 * into the first loop (which serves them as its own), and the socket is
 * closed, so the kernel routes no more to it (one arriving between the
 * two is reset, which its client sees). The loop never runs; teardown
 * frees the closed socket with it. */
static void loop_hand_over(AvantHttpServer *srv, HttpLoop *dead) {
  struct us_listen_socket_t *ls = dead->listen;
  int fd = us_poll_fd((struct us_poll_t *)ls);
  struct bsd_addr_t addr;
  LIBUS_SOCKET_DESCRIPTOR client;
  while ((client = bsd_accept_socket(fd, &addr)) != LIBUS_SOCKET_ERROR) {
    us_adopt_accepted_socket(0, srv->loops[0].ctx, client, (unsigned int)ls->socket_ext_size,
                             bsd_addr_get_ip(&addr), bsd_addr_get_ip_length(&addr));
  }
  us_listen_socket_close(0, ls);
  dead->listen = NULL;
}

/* A limit of Server's setters (std.http), set before serve: which is
 * 1 head_timeout (a, ms), 2 min_rate (a bytes a second, b the grace in
 * ms), 3 body_budget (bytes), 4 memory_ceiling (bytes), 5
 * max_connections, 6 shutdown_timeout (ms). 0 turns a limit off. A
 * negative value or one past its range (a C int; 2^62 for the byte
 * limits) is the program's error: the text of its trap is returned
 * (this thread's buffer, read at once), and std.http raises it, naming
 * the program's call; NULL when the limit is set. */
/* gc-lint: holds nothing (msg is C stack memory; name is not read after alloc). */
const char *avant_http_set_limit(void *srvp, const char *name, avant_int which,
                                 avant_int a, avant_int b) {
  AvantHttpServer *srv = (AvantHttpServer *)srvp;
  long long top = (which == 3 || which == 4) ? (1LL << 62) : (which == 7 || which == 8) ? HTTP_IDLE_MAX_MS : INT32_MAX;
  if (a < 0 || b < 0 || a > top || b > INT32_MAX) {
    char msg[200];
    int k;
    if (which == 2) {
      k = snprintf(msg, sizeof msg, "http.Server.%s(%lld, %lld): a limit is 0 (off) to %lld", name, (long long)a,
                   (long long)b, top);
    } else {
      k = snprintf(msg, sizeof msg, "http.Server.%s(%lld): a limit is 0 (off) to %lld", name, (long long)a, top);
    }
    size_t mn = (k > 0) ? ((size_t)k < sizeof msg ? (size_t)k : sizeof msg - 1) : 0;
    char *out = avant_str_alloc(mn);
    if (mn > 0) {
      memcpy(out, msg, mn);
    }
    out[mn] = 0;
    avant_str_tag(out);
    return out;
  }
  if (!srv) {
    return NULL;
  }
  switch (which) {
    case 1:
      srv->head_ms = (uint32_t)a;
      break;
    case 2:
      srv->rate = (uint32_t)a;
      srv->grace_ms = (uint32_t)b;
      break;
    case 3:
      srv->body_budget = (int64_t)a;
      break;
    case 4:
      srv->mem_ceiling = (int64_t)a;
      break;
    case 5:
      srv->max_conns = (int64_t)a;
      break;
    case 6:
      srv->shutdown_ms = (uint32_t)a;
      break;
    case 7:
      idle_limit((uint32_t)a, &srv->idle_secs, &srv->idle_mins);
      break;
    case 8:
      idle_limit((uint32_t)a, &srv->ws_idle_secs, &srv->ws_idle_mins);
      break;
    case 9:
      srv->reply_ms = (uint32_t)a;
      break;
    default:
      break;
  }
  return NULL;
}

/* At most 64 bytes of p into out (room for 4 bytes each and "..."), a
 * byte that is not printable ASCII (or is a quote or a backslash) as
 * \r, \n, \t or \xNN. */
static void escape_into(char *out, const char *p, size_t n) {
  size_t i;
  size_t k = 0;
  for (i = 0; i < n && i < 64; i++) {
    unsigned char ch = (unsigned char)p[i];
    if (ch == '\r') {
      k += (size_t)sprintf(out + k, "\\r");
    } else if (ch == '\n') {
      k += (size_t)sprintf(out + k, "\\n");
    } else if (ch == '\t') {
      k += (size_t)sprintf(out + k, "\\t");
    } else if (ch < 0x20 || ch >= 0x7f || ch == '"' || ch == '\\') {
      k += (size_t)sprintf(out + k, "\\x%02x", ch);
    } else {
      out[k++] = (char)ch;
    }
  }
  if (n > 64) {
    k += (size_t)sprintf(out + k, "...");
  }
  out[k] = 0;
}

/* RFC 9110 5.6.2: tchar, the bytes of a token (a field name). */
static int http_tchar(unsigned char ch) {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
         (ch >= '0' && ch <= '9') || (ch != 0 && strchr("!#$%&'*+-.^_`|~", ch));
}

/* The index of the first byte of s[0..n) that is not a token character,
 * n when there is none: a token is that and not empty. */
static size_t http_token_end(const char *s, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (!http_tchar((unsigned char)s[i])) {
      break;
    }
  }
  return i;
}

/* The index of the first control byte other than tab (DEL among them)
 * of s[0..n), n when there is none: what a field value may not hold. */
static size_t http_value_end(const char *s, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) {
    unsigned char ch = (unsigned char)s[i];
    if ((ch < 0x20 && ch != '\t') || ch == 0x7f) {
      break;
    }
  }
  return i;
}

/* Response.header's check. The name and the
 * value were appended to the answer's head as they came, so a value
 * holding CR LF (a redirect target or a cookie built from request data)
 * added header lines or began the body, and a second answer could
 * follow: response splitting. A name must be a token (RFC 9110 5.1) and
 * a value may hold no control character but tab (5.5: CR, LF and NUL
 * are refused, and the other controls with them); anything else is the
 * program's error: the text of its trap, naming the rule, is returned
 * (this thread's buffer, read at once) and std.http raises it at the
 * program's call (in a handler, a trap that fails its request: answered
 * 500); NULL when both are good. */
/* gc-lint: holds nothing (msg is C stack memory; name/value not read after alloc). */
const char *avant_http_header_check(const char *name, const char *value) {
  size_t nn = avant_str_n(name);
  size_t vn = avant_str_n(value);
  size_t i;
  char esc[300];
  char msg[600];
  if (nn == 0 || http_token_end(name, nn) < nn) {
    escape_into(esc, name, nn);
    int k = snprintf(msg, sizeof msg,
                     "http.Response.header name \"%s\" is not a token: a header name is letters, digits and !#$%%&'*+-.^_`|~ (RFC 9110)",
                     esc);
    size_t mn = (k > 0) ? ((size_t)k < sizeof msg ? (size_t)k : sizeof msg - 1) : 0;
    char *out = avant_str_alloc(mn);
    if (mn > 0) {
      memcpy(out, msg, mn);
    }
    out[mn] = 0;
    avant_str_tag(out);
    return out;
  }
  i = http_value_end(value, vn);
  if (i < vn) {
    escape_into(esc, name, nn);
    int k = snprintf(msg, sizeof msg,
                     "http.Response.header value of %s holds a control character (byte %u at %zu): a header value holds no CR, LF or other control character but tab (RFC 9110)",
                     esc, (unsigned)(unsigned char)value[i], i);
    size_t mn = (k > 0) ? ((size_t)k < sizeof msg ? (size_t)k : sizeof msg - 1) : 0;
    char *out = avant_str_alloc(mn);
    if (mn > 0) {
      memcpy(out, msg, mn);
    }
    out[mn] = 0;
    avant_str_tag(out);
    return out;
  }
  return NULL;
}

/* The client's request checks, the same rules
 * as Response.header's: the method, the request target and each header
 * were written into the request as given, so CR LF in any of them added
 * request lines or a second request (request splitting). Each returns
 * the index of the first byte that breaks its rule, or -1: a method
 * and a header name are tokens (an empty one gives 0), a header value
 * holds no control character but tab, and a URL (the request target
 * and the authority) holds no control character and no space (RFC 3986
 * has neither; a space would end the request line's target). The
 * client returns its HttpError, as for its other refusals; the caller
 * names the part and the byte. */
avant_int avant_http_token_bad(const char *s) {
  size_t n = avant_str_n(s);
  size_t i = http_token_end(s, n);
  return (n > 0 && i == n) ? -1 : (avant_int)i;
}

avant_int avant_http_value_bad(const char *s) {
  size_t n = avant_str_n(s);
  size_t i = http_value_end(s, n);
  return i == n ? -1 : (avant_int)i;
}

avant_int avant_http_url_bad(const char *s) {
  size_t n = avant_str_n(s);
  size_t i;
  for (i = 0; i < n; i++) {
    unsigned char ch = (unsigned char)s[i];
    if (ch <= 0x20 || ch == 0x7f) {
      return (avant_int)i;
    }
  }
  return -1;
}

avant_int avant_http_close(void *srvp) {
  AvantHttpServer *srv = (AvantHttpServer *)srvp;
  int i;
  if (!srv) {
    return 0;
  }
  if (srv->running) {
    __atomic_store_n(&srv->closing, 1, __ATOMIC_RELAXED);
    for (i = 0; i < srv->nloops; i++) {
      if (srv->loops[i].loop) {
        us_wakeup_loop(srv->loops[i].loop);
      }
    }
    return 0;
  }
  srv_teardown(srv);
  return 0;
}

