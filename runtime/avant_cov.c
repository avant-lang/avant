#define _GNU_SOURCE
#include "avant_rt.h"
#include "avant_gc.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
  char kind;
  char *path;
  int line;
  char *name;
} CovSlot;

typedef struct {
  char *path;
  char *show;
  int stmts;
  int stmts_hit;
  int branches;
  int branches_hit;
  int funcs;
  int funcs_hit;
  int lines;
  int lines_hit;
  int *uncovered;
  int uncovered_n;
  int uncovered_cap;
} CovFile;

static int g_inited;
static int g_nslots;
static CovSlot *g_slots;
static uint64_t *g_hits;
static size_t g_hits_bytes;
static int g_hits_fd = -1;
static char *g_map_path;

static int use_color(void) {
  int mode = -1;
  pthread_mutex_lock(&avant_env_mu);
  {
    const char *env = getenv("AVANT_COVERAGE_COLOR");
    if (env && env[0] == '0' && env[1] == 0) {
      mode = 0;
    } else if (env && env[0] == '1' && env[1] == 0) {
      mode = 1;
    }
  }
  pthread_mutex_unlock(&avant_env_mu);
  if (mode >= 0) {
    return mode;
  }
  return isatty(1);
}

static const char *cmdline_arg1(char *buf, ssize_t n) {
  char *p = buf;
  char *end = buf + n;
  while (p < end && *p) {
    p++;
  }
  if (p >= end || p + 1 >= end || p[1] == 0) {
    return NULL;
  }
  return p + 1;
}

static int is_cli_compile_cmd(const char *cmd) {
  if (!cmd) {
    return 0;
  }
  return strcmp(cmd, "compile") == 0 || strcmp(cmd, "c") == 0 ||
         strcmp(cmd, "dump") == 0 || strcmp(cmd, "d") == 0 ||
         strcmp(cmd, "bind") == 0 || strcmp(cmd, "b") == 0 ||
         strcmp(cmd, "format") == 0 || strcmp(cmd, "f") == 0;
}

static int is_cli_cmd(const char *cmd) {
  size_t n;
  if (is_cli_compile_cmd(cmd)) {
    return 1;
  }
  if (!cmd) {
    return 0;
  }
  if (strcmp(cmd, "run") == 0 || strcmp(cmd, "r") == 0) {
    return 1;
  }
  if (strcmp(cmd, "help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0) {
    return 1;
  }
  n = strlen(cmd);
  if (n >= 3 && strcmp(cmd + (n - 3), ".av") == 0) {
    return 1;
  }
  return 0;
}

static int should_report(void) {
  int forced = -1;
  const char *cmd = NULL;
  char buf[4096];
  int fd;
  ssize_t n;

  pthread_mutex_lock(&avant_env_mu);
  {
    const char *r = getenv("AVANT_COVERAGE_REPORT");
    if (r && r[0] == '0' && r[1] == 0) {
      forced = 0;
    } else if (r && r[0] == '1' && r[1] == 0) {
      forced = 1;
    }
  }
  pthread_mutex_unlock(&avant_env_mu);

  if (forced >= 0) {
    return forced;
  }

  fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
  if (fd >= 0) {
    n = read(fd, buf, (ssize_t)sizeof(buf) - 1);
    close(fd);
    if (n > 0) {
      buf[n] = 0;
      cmd = cmdline_arg1(buf, n);
    }
  }

  /* Identity compiler CLI stays quiet so `run` / `format` stdout is the
     program, not a compiler coverage table. REPORT=1 forces the table.
     A program built with --coverage (no CLI subcommand) still prints. */
  if (is_cli_cmd(cmd)) {
    return 0;
  }

  return 1;
}

static char *xstrdup(const char *s) {
  size_t n = strlen(s);
  char *p = (char *)malloc(n + 1);
  if (!p) {
    return NULL;
  }
  memcpy(p, s, n + 1);
  return p;
}

static const char *display_path(const char *path) {
  const char *rel;
  const char *mark;
  if (!path || !path[0]) {
    return "<input>";
  }
  /* Codecov matches SF: to a path in the git tree. compiler/main.av has
   * no slash before the directory, so searching only for "/compiler/"
   * used to leave the basename main.av, which matches no file. */
  rel = path;
  while (rel[0] == '.' && rel[1] == '/') {
    rel += 2;
  }
  if (strncmp(rel, "compiler/", 9) == 0 || strncmp(rel, "tests/", 6) == 0) {
    return rel;
  }
  mark = strstr(rel, "/compiler/");
  if (mark) {
    return mark + 1;
  }
  mark = strstr(rel, "/tests/");
  if (mark) {
    return mark + 1;
  }
  if (rel[0] != '/') {
    return rel;
  }
  mark = strrchr(rel, '/');
  if (mark && mark[1]) {
    return mark + 1;
  }
  return rel;
}

static int parse_map(const char *path) {
  FILE *f = fopen(path, "rbe");
  if (!f) {
    return -1;
  }

  char line[2048];
  if (!fgets(line, sizeof(line), f)) {
    fclose(f);
    return -1;
  }
  if (strncmp(line, "avant-cov ", 10) != 0) {
    fclose(f);
    return -1;
  }

  int cap = 64;
  int n = 0;
  CovSlot *slots = (CovSlot *)malloc((size_t)cap * sizeof(CovSlot));
  if (!slots) {
    fclose(f);
    return -1;
  }

  while (fgets(line, sizeof(line), f)) {
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
      line[--len] = 0;
    }
    if (len == 0) {
      continue;
    }
    char *tab1 = strchr(line, '\t');
    if (!tab1 || tab1 != line + 1) {
      continue;
    }
    char kind = line[0];
    *tab1 = 0;
    char *path_s = tab1 + 1;
    char *tab2 = strchr(path_s, '\t');
    if (!tab2) {
      continue;
    }
    *tab2 = 0;
    char *line_s = tab2 + 1;
    char *tab3 = strchr(line_s, '\t');
    char *name_s = "";
    if (tab3) {
      *tab3 = 0;
      name_s = tab3 + 1;
    }
    if (n >= cap) {
      cap *= 2;
      CovSlot *grow = (CovSlot *)realloc(slots, (size_t)cap * sizeof(CovSlot));
      if (!grow) {
        fclose(f);
        free(slots);
        return -1;
      }
      slots = grow;
    }
    slots[n].kind = kind;
    slots[n].path = xstrdup(path_s);
    slots[n].line = atoi(line_s);
    slots[n].name = xstrdup(name_s ? name_s : "");
    if (!slots[n].path || !slots[n].name) {
      fclose(f);
      return -1;
    }
    n++;
  }
  fclose(f);
  g_slots = slots;
  g_nslots = n;
  return 0;
}

static int open_hits(const char *map_path) {
  size_t n = strlen(map_path);
  char *hits_path = (char *)malloc(n + 6);
  if (!hits_path) {
    return -1;
  }
  memcpy(hits_path, map_path, n);
  memcpy(hits_path + n, ".hits", 6);

  int fd = open(hits_path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
  free(hits_path);
  if (fd < 0) {
    return -1;
  }

  g_hits_bytes = (size_t)g_nslots * sizeof(uint64_t);
  if (g_hits_bytes == 0) {
    g_hits_bytes = sizeof(uint64_t);
  }

  struct stat st;
  if (fstat(fd, &st) != 0) {
    close(fd);
    return -1;
  }
  if ((size_t)st.st_size < g_hits_bytes) {
    if (ftruncate(fd, (off_t)g_hits_bytes) != 0) {
      close(fd);
      return -1;
    }
  }

  void *map = mmap(NULL, g_hits_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (map == MAP_FAILED) {
    close(fd);
    return -1;
  }
  g_hits = (uint64_t *)map;
  g_hits_fd = fd;
  return 0;
}

static int pct_i(int hit, int tot) {
  if (tot <= 0) {
    return 100;
  }
  return (int)(((100.0 * (double)hit) / (double)tot) + 0.5);
}

static int cmp_int(const void *a, const void *b) {
  int x = *(const int *)a;
  int y = *(const int *)b;
  return x - y;
}

static int cmp_file(const void *a, const void *b) {
  const CovFile *fa = (const CovFile *)a;
  const CovFile *fb = (const CovFile *)b;
  return strcmp(fa->show, fb->show);
}

static CovFile *find_file(CovFile **files, int *n, int *cap, const char *path) {
  int i;
  for (i = 0; i < *n; i++) {
    if (strcmp((*files)[i].path, path) == 0) {
      return &(*files)[i];
    }
  }
  if (*n >= *cap) {
    int next = *cap ? *cap * 2 : 8;
    CovFile *grow = (CovFile *)realloc(*files, (size_t)next * sizeof(CovFile));
    if (!grow) {
      return NULL;
    }
    *files = grow;
    *cap = next;
  }
  CovFile *f = &(*files)[*n];
  memset(f, 0, sizeof(*f));
  f->path = xstrdup(path);
  f->show = xstrdup(display_path(path));
  (*n)++;
  return f;
}

static void add_uncovered(CovFile *f, int line) {
  int i;
  if (line <= 0) {
    return;
  }
  for (i = 0; i < f->uncovered_n; i++) {
    if (f->uncovered[i] == line) {
      return;
    }
  }
  if (f->uncovered_n >= f->uncovered_cap) {
    int next = f->uncovered_cap ? f->uncovered_cap * 2 : 8;
    int *grow = (int *)realloc(f->uncovered, (size_t)next * sizeof(int));
    if (!grow) {
      return;
    }
    f->uncovered = grow;
    f->uncovered_cap = next;
  }
  f->uncovered[f->uncovered_n++] = line;
}

static void format_uncovered(const CovFile *f, char *out, size_t cap) {
  int i;
  size_t used = 0;
  out[0] = 0;
  if (f->uncovered_n == 0) {
    return;
  }
  qsort(f->uncovered, (size_t)f->uncovered_n, sizeof(int), cmp_int);
  i = 0;
  while (i < f->uncovered_n) {
    int start = f->uncovered[i];
    int end = start;
    while (i + 1 < f->uncovered_n && f->uncovered[i + 1] == end + 1) {
      i++;
      end = f->uncovered[i];
    }
    char chunk[64];
    if (start == end) {
      snprintf(chunk, sizeof(chunk), "%d", start);
    } else {
      snprintf(chunk, sizeof(chunk), "%d-%d", start, end);
    }
    size_t clen = strlen(chunk);
    if (used > 0) {
      if (used + 1 + clen + 1 >= cap) {
        if (used + 4 < cap) {
          memcpy(out + used, "...", 4);
        }
        return;
      }
      out[used++] = ',';
    } else if (clen + 1 >= cap) {
      memcpy(out, "...", 4);
      return;
    }
    memcpy(out + used, chunk, clen + 1);
    used += clen;
    i++;
  }
}

static void dash_repeat(int n) {
  int i;
  for (i = 0; i < n; i++) {
    fputc('-', stdout);
  }
}

static void space_repeat(int n) {
  int i;
  for (i = 0; i < n; i++) {
    fputc(' ', stdout);
  }
}

static void print_border(int file_w, int uncovered_w) {
  dash_repeat(file_w + 2);
  fputs("|---------|----------|---------|---------|", stdout);
  dash_repeat(uncovered_w + 1);
  fputc('\n', stdout);
}

static void print_pct(int hit, int tot, int color, int inner) {
  int pct = pct_i(hit, tot);
  const char *c = "";
  const char *r = "";
  int num_w = inner - 2;
  if (num_w < 1) {
    num_w = 1;
  }
  if (color) {
    if (pct >= 80) {
      c = "\033[32m";
    } else if (pct >= 50) {
      c = "\033[33m";
    } else {
      c = "\033[31m";
    }
    r = "\033[0m";
  }
  printf(" %s%*d%s ", c, num_w, pct, r);
}

static const char *lcov_sf_path(const char *path) {
  return display_path(path);
}

/* The report's fixed, overwritten location (Jest's coverage/). */
#define AVANT_LCOV_DEFAULT "coverage/lcov.info"

static char *lcov_out_path(void) {
  char *copy = NULL;
  pthread_mutex_lock(&avant_env_mu);
  {
    const char *env = getenv("AVANT_COVERAGE_LCOV");
    const char *src = AVANT_LCOV_DEFAULT;
    if (env && env[0] == '0' && env[1] == 0) {
      src = NULL;
    } else if (env && env[0]) {
      src = env;
    }
    if (src) {
      size_t n = strlen(src);
      copy = (char *)malloc(n + 1);
      if (copy) {
        memcpy(copy, src, n + 1);
      }
    }
  }
  pthread_mutex_unlock(&avant_env_mu);
  return copy;
}

/* The lcov report. The map lists a file's slots together, so a slot's file
   is looked up by name only when it differs from the previous slot's; the
   slots then go into one list per file (a stable bucket sort, so each file
   keeps the map's order), and a line's count is summed in one pass over the
   file's line slots into an array indexed by line. The cost is linear in
   the slots: the compiler's own map has 150 thousand of them. Every
   allocation is made before the report file is opened, so a failure writes
   nothing. */
static void write_lcov(void) {
  FILE *out;
  int i;
  int s;
  int k;
  int file_n = 0;
  int file_cap = 0;
  CovFile *files = NULL;
  const char *path;
  char *out_path = lcov_out_path();
  int *fidx = NULL;
  int *start = NULL;
  int *pos = NULL;
  int *order = NULL;
  int *line_order = NULL;
  uint64_t *sum = NULL;
  unsigned char *seen = NULL;
  int last = -1;
  int lo = 0;
  int hi = 0;
  int widest = 0;

  if (!out_path || !g_slots || g_nslots <= 0) {
    free(out_path);
    return;
  }

  fidx = (int *)malloc((size_t)g_nslots * sizeof(int));
  if (!fidx) {
    free(out_path);
    return;
  }
  for (s = 0; s < g_nslots; s++) {
    const char *sp = g_slots[s].path ? g_slots[s].path : "";
    CovFile *f;
    if (last >= 0 && strcmp(files[last].path, sp) == 0) {
      fidx[s] = last;
      continue;
    }
    f = find_file(&files, &file_n, &file_cap, sp);
    if (!f) {
      goto done;
    }
    last = (int)(f - files);
    fidx[s] = last;
  }

  start = (int *)calloc((size_t)file_n + 1, sizeof(int));
  pos = (int *)malloc(((size_t)file_n + 1) * sizeof(int));
  order = (int *)malloc((size_t)g_nslots * sizeof(int));
  if (!start || !pos || !order) {
    goto done;
  }
  for (s = 0; s < g_nslots; s++) {
    start[fidx[s] + 1]++;
  }
  for (i = 0; i < file_n; i++) {
    if (start[i + 1] > widest) {
      widest = start[i + 1];
    }
    start[i + 1] += start[i];
  }
  for (i = 0; i < file_n; i++) {
    pos[i] = start[i];
  }
  for (s = 0; s < g_nslots; s++) {
    order[pos[fidx[s]]++] = s;
    if (g_slots[s].kind == 'L') {
      if (g_slots[s].line < lo) {
        lo = g_slots[s].line;
      }
      if (g_slots[s].line > hi) {
        hi = g_slots[s].line;
      }
    }
  }

  /* One count and one seen flag per line number, from lo (below zero only
     for a map with negative lines, which the compiler never writes) to hi,
     shared by the files and cleared after each; and the file's distinct
     lines in the order of their first slots. */
  sum = (uint64_t *)calloc((size_t)hi - (size_t)lo + 1, sizeof(uint64_t));
  seen = (unsigned char *)calloc((size_t)hi - (size_t)lo + 1, 1);
  line_order = (int *)malloc(((size_t)widest + 1) * sizeof(int));
  if (!sum || !seen || !line_order) {
    goto done;
  }

  if (strcmp(out_path, AVANT_LCOV_DEFAULT) == 0) {
    mkdir("coverage", 0777);
  }
  out = fopen(out_path, "we");
  if (!out) {
    goto done;
  }

  for (i = 0; i < file_n; i++) {
    int fn_tot = 0, fn_hit = 0;
    int br_tot = 0, br_hit = 0;
    int br_idx = 0;
    int lf = 0, lh = 0;
    int line_n = 0;
    path = lcov_sf_path(files[i].path ? files[i].path : "");
    fprintf(out, "TN:\n");
    fprintf(out, "SF:%s\n", path ? path : "<input>");

    for (k = start[i]; k < start[i + 1]; k++) {
      s = order[k];
      if (g_slots[s].kind == 'F') {
        const char *name = g_slots[s].name && g_slots[s].name[0] ? g_slots[s].name : "fn";
        fprintf(out, "FN:%d,%s\n", g_slots[s].line, name);
      }
    }
    for (k = start[i]; k < start[i + 1]; k++) {
      uint64_t hit;
      s = order[k];
      hit = g_hits ? __atomic_load_n(&g_hits[s], __ATOMIC_RELAXED) : 0;
      if (g_slots[s].kind == 'F') {
        const char *name = g_slots[s].name && g_slots[s].name[0] ? g_slots[s].name : "fn";
        fprintf(out, "FNDA:%llu,%s\n", (unsigned long long)hit, name);
        fn_tot++;
        if (hit) {
          fn_hit++;
        }
      }
    }
    fprintf(out, "FNF:%d\n", fn_tot);
    fprintf(out, "FNH:%d\n", fn_hit);

    for (k = start[i]; k < start[i + 1]; k++) {
      uint64_t hit;
      s = order[k];
      hit = g_hits ? __atomic_load_n(&g_hits[s], __ATOMIC_RELAXED) : 0;
      if (g_slots[s].kind == 'B') {
        if (hit) {
          fprintf(out, "BRDA:%d,0,%d,%llu\n", g_slots[s].line, br_idx, (unsigned long long)hit);
          br_hit++;
        } else {
          fprintf(out, "BRDA:%d,0,%d,-\n", g_slots[s].line, br_idx);
        }
        br_idx++;
        br_tot++;
      }
    }
    fprintf(out, "BRF:%d\n", br_tot);
    fprintf(out, "BRH:%d\n", br_hit);

    /* A line's count is the sum over the file's line slots on it, written
       at the first of them. */
    for (k = start[i]; k < start[i + 1]; k++) {
      int at;
      s = order[k];
      if (g_slots[s].kind != 'L') {
        continue;
      }
      at = g_slots[s].line - lo;
      if (!seen[at]) {
        seen[at] = 1;
        line_order[line_n++] = g_slots[s].line;
      }
      sum[at] += g_hits ? __atomic_load_n(&g_hits[s], __ATOMIC_RELAXED) : 0;
    }
    for (k = 0; k < line_n; k++) {
      int at = line_order[k] - lo;
      fprintf(out, "DA:%d,%llu\n", line_order[k], (unsigned long long)sum[at]);
      lf++;
      if (sum[at]) {
        lh++;
      }
      sum[at] = 0;
      seen[at] = 0;
    }
    fprintf(out, "LF:%d\n", lf);
    fprintf(out, "LH:%d\n", lh);
    fprintf(out, "end_of_record\n");
  }

  fclose(out);
done:
  for (i = 0; i < file_n; i++) {
    free(files[i].path);
    free(files[i].show);
    free(files[i].uncovered);
  }
  free(files);
  free(fidx);
  free(start);
  free(pos);
  free(order);
  free(line_order);
  free(sum);
  free(seen);
  free(out_path);
}

static void print_report(void) {
  int i;
  int file_n = 0;
  int file_cap = 0;
  CovFile *files = NULL;
  int color = use_color();
  int file_w = 10;
  int uncovered_w = 19;
  int stmts = 0, stmts_hit = 0;
  int branches = 0, branches_hit = 0;
  int funcs = 0, funcs_hit = 0;
  int lines = 0, lines_hit = 0;

  if (!g_slots || g_nslots <= 0) {
    return;
  }

  for (i = 0; i < g_nslots; i++) {
    CovFile *f = find_file(&files, &file_n, &file_cap, g_slots[i].path ? g_slots[i].path : "");
    uint64_t hit = 0;
    int show_n;
    if (!f) {
      continue;
    }
    if (g_hits && i >= 0) {
      hit = __atomic_load_n(&g_hits[i], __ATOMIC_RELAXED);
    }
    switch (g_slots[i].kind) {
      case 'S':
        f->stmts++;
        stmts++;
        if (hit) {
          f->stmts_hit++;
          stmts_hit++;
        }
        break;
      case 'B':
        f->branches++;
        branches++;
        if (hit) {
          f->branches_hit++;
          branches_hit++;
        }
        break;
      case 'F':
        f->funcs++;
        funcs++;
        if (hit) {
          f->funcs_hit++;
          funcs_hit++;
        }
        break;
      case 'L':
        f->lines++;
        lines++;
        if (hit) {
          f->lines_hit++;
          lines_hit++;
        } else {
          add_uncovered(f, g_slots[i].line);
        }
        break;
      default:
        break;
    }
    show_n = (int)strlen(f->show ? f->show : "");
    if (show_n > file_w) {
      file_w = show_n;
    }
  }

  if (file_w > 36) {
    file_w = 36;
  }

  qsort(files, (size_t)file_n, sizeof(CovFile), cmp_file);

  for (i = 0; i < file_n; i++) {
    char buf[256];
    format_uncovered(&files[i], buf, sizeof(buf));
    int n = (int)strlen(buf);
    if (n > uncovered_w) {
      uncovered_w = n;
    }
  }
  if (uncovered_w < 19) {
    uncovered_w = 19;
  }
  if (uncovered_w > 48) {
    uncovered_w = 48;
  }

  fputc('\n', stdout);
  print_border(file_w, uncovered_w);
  printf(" %-*s | %% Stmts | %% Branch | %% Funcs | %% Lines | %-*s\n", file_w, "File",
         uncovered_w, "Uncovered Line #s");
  print_border(file_w, uncovered_w);

  printf(" %-*s |", file_w, "All files");
  print_pct(stmts_hit, stmts, color, 9);
  fputc('|', stdout);
  print_pct(branches_hit, branches, color, 10);
  fputc('|', stdout);
  print_pct(funcs_hit, funcs, color, 9);
  fputc('|', stdout);
  print_pct(lines_hit, lines, color, 9);
  fputc('|', stdout);
  space_repeat(uncovered_w + 1);
  fputc('\n', stdout);

  for (i = 0; i < file_n; i++) {
    char buf[256];
    char shown[40];
    const char *name = files[i].show ? files[i].show : "";
    int nlen = (int)strlen(name);
    format_uncovered(&files[i], buf, sizeof(buf));
    if (nlen > file_w) {
      memcpy(shown, name, (size_t)file_w);
      shown[file_w] = 0;
      name = shown;
    }
    printf(" %-*s |", file_w, name);
    print_pct(files[i].stmts_hit, files[i].stmts, color, 9);
    fputc('|', stdout);
    print_pct(files[i].branches_hit, files[i].branches, color, 10);
    fputc('|', stdout);
    print_pct(files[i].funcs_hit, files[i].funcs, color, 9);
    fputc('|', stdout);
    print_pct(files[i].lines_hit, files[i].lines, color, 9);
    fputc('|', stdout);
    printf(" %-*s\n", uncovered_w, buf);
  }
  print_border(file_w, uncovered_w);

  for (i = 0; i < file_n; i++) {
    free(files[i].path);
    free(files[i].show);
    free(files[i].uncovered);
  }
  free(files);
}

/* At exit the counts are already in MAP.hits: every hit is an atomic add
 * on the file's shared mapping, which the page cache keeps coherent for
 * every process and for the reader that writes the LCOV file. No msync:
 * a synchronous write-back of the whole file at every process's exit cost
 * an instrumented suite 2.5% of its wall and made no count more exact
 * (counting in each process and adding once at exit was 1.5% faster
 * still, but loses the counts of a process a signal kills). */
static void avant_cov_exit(void) {
  write_lcov();
  if (should_report()) {
    print_report();
    fflush(stdout);
  }
  if (g_hits_fd >= 0) {
    close(g_hits_fd);
    g_hits_fd = -1;
  }
  /* Leave g_hits mapped (or heap-allocated when mmap fell back to calloc)
   * until OS process teardown: detached worker threads may still execute
   * avant_cov_hit() during atexit(), and unmapping or clearing g_hits here
   * would race with those writes or pass a calloc buffer to munmap(). */
}

void avant_cov_init(const char *map_path) {
  if (g_inited) {
    return;
  }
  g_inited = 1;
  if (!map_path || !map_path[0]) {
    return;
  }
  g_map_path = xstrdup(map_path);
  if (!g_map_path) {
    return;
  }
  if (parse_map(g_map_path) != 0) {
    return;
  }
  if (open_hits(g_map_path) != 0) {
    g_hits = (uint64_t *)calloc((size_t)(g_nslots > 0 ? g_nslots : 1), sizeof(uint64_t));
    g_hits_bytes = (size_t)(g_nslots > 0 ? g_nslots : 1) * sizeof(uint64_t);
    g_hits_fd = -1;
  }
  atexit(avant_cov_exit);
}

void avant_cov_hit(int32_t slot) {
  if (!g_hits || slot < 0 || slot >= g_nslots) {
    return;
  }
  __sync_fetch_and_add(&g_hits[slot], 1);
}
