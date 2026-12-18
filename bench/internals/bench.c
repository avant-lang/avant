/* Core Internals benchmark suite (C Clang baseline).
 * Uses a compact open-addressing linear-probing table (Fibonacci hash for i64,
 * FNV-1a for strings) and standard C library helpers (strstr, qsort, memcpy,
 * snprintf). Usage: bench_c <case_name>
 */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static inline uint64_t rng_next(uint64_t s) {
  return s * 6364136223846793005ULL + 1442695040888963407ULL;
}

/* ---- Int64 -> Int64 open-addressing map ---- */
typedef struct {
  int64_t k;
  int64_t v;
  uint8_t state; /* 0 empty, 1 full, 2 tomb */
} IEntry;

typedef struct {
  IEntry *e;
  size_t cap;
  size_t len;
  size_t used;
} IMap;

static inline size_t ihash(int64_t k, size_t mask) {
  return ((uint64_t)k * 11400714819323198485ULL) >> (64 - __builtin_ctzll(mask + 1)) & mask;
}

static void imap_grow(IMap *m, size_t ncap) {
  IEntry *ne = (IEntry *)calloc(ncap, sizeof(IEntry));
  size_t mask = ncap - 1;
  int shift = 64 - __builtin_ctzll(ncap);
  for (size_t i = 0; i < m->cap; i++) {
    if (m->e[i].state == 1) {
      size_t idx = ((uint64_t)m->e[i].k * 11400714819323198485ULL) >> shift;
      while (ne[idx].state == 1) idx = (idx + 1) & mask;
      ne[idx] = m->e[i];
    }
  }
  free(m->e);
  m->e = ne;
  m->cap = ncap;
  m->used = m->len;
}

static inline void imap_set(IMap *m, int64_t k, int64_t v) {
  if ((m->used + 1) * 10 >= m->cap * 7) {
    size_t ncap = m->cap ? (m->len * 10 >= m->cap * 5 ? m->cap * 2 : m->cap) : 16;
    imap_grow(m, ncap);
  }
  size_t mask = m->cap - 1;
  size_t idx = ((uint64_t)k * 11400714819323198485ULL) >> (64 - __builtin_ctzll(m->cap));
  size_t first_tomb = (size_t)-1;
  for (;;) {
    uint8_t st = m->e[idx].state;
    if (st == 0) {
      if (first_tomb != (size_t)-1) {
        idx = first_tomb;
      } else {
        m->used++;
      }
      m->e[idx].k = k;
      m->e[idx].v = v;
      m->e[idx].state = 1;
      m->len++;
      return;
    }
    if (st == 1 && m->e[idx].k == k) {
      m->e[idx].v = v;
      return;
    }
    if (st == 2 && first_tomb == (size_t)-1) first_tomb = idx;
    idx = (idx + 1) & mask;
  }
}

static inline int imap_get(const IMap *m, int64_t k, int64_t *out) {
  if (m->cap == 0) return 0;
  size_t mask = m->cap - 1;
  size_t idx = ((uint64_t)k * 11400714819323198485ULL) >> (64 - __builtin_ctzll(m->cap));
  for (;;) {
    uint8_t st = m->e[idx].state;
    if (st == 0) return 0;
    if (st == 1 && m->e[idx].k == k) { *out = m->e[idx].v; return 1; }
    idx = (idx + 1) & mask;
  }
}

static inline void imap_del(IMap *m, int64_t k) {
  if (m->cap == 0) return;
  size_t mask = m->cap - 1;
  size_t idx = ((uint64_t)k * 11400714819323198485ULL) >> (64 - __builtin_ctzll(m->cap));
  for (;;) {
    uint8_t st = m->e[idx].state;
    if (st == 0) return;
    if (st == 1 && m->e[idx].k == k) { m->e[idx].state = 2; m->len--; return; }
    idx = (idx + 1) & mask;
  }
}

/* ---- String -> Int64 open-addressing map ---- */
typedef struct {
  const char *k;
  size_t klen;
  uint64_t h;
  int64_t v;
} SEntry;

typedef struct {
  SEntry *e;
  size_t cap;
  size_t len;
} SMap;

static inline uint64_t shash(const char *s, size_t n) {
  uint64_t h = 14695981039346656037ULL;
  for (size_t i = 0; i < n; i++) {
    h ^= (unsigned char)s[i];
    h *= 1099511628211ULL;
  }
  return h ? h : 1;
}

static void smap_grow(SMap *m, size_t ncap) {
  SEntry *ne = (SEntry *)calloc(ncap, sizeof(SEntry));
  size_t mask = ncap - 1;
  for (size_t i = 0; i < m->cap; i++) {
    if (m->e[i].k) {
      size_t idx = m->e[i].h & mask;
      while (ne[idx].k) idx = (idx + 1) & mask;
      ne[idx] = m->e[i];
    }
  }
  free(m->e);
  m->e = ne;
  m->cap = ncap;
}

static inline void smap_set(SMap *m, const char *k, size_t klen, int64_t v) {
  if ((m->len + 1) * 10 >= m->cap * 7) smap_grow(m, m->cap ? m->cap * 2 : 16);
  uint64_t h = shash(k, klen);
  size_t mask = m->cap - 1;
  size_t idx = h & mask;
  while (m->e[idx].k) {
    if (m->e[idx].h == h && m->e[idx].klen == klen && memcmp(m->e[idx].k, k, klen) == 0) {
      m->e[idx].v = v;
      return;
    }
    idx = (idx + 1) & mask;
  }
  m->e[idx] = (SEntry){k, klen, h, v};
  m->len++;
}

static inline int64_t smap_get(const SMap *m, const char *k, size_t klen) {
  uint64_t h = shash(k, klen);
  size_t mask = m->cap - 1;
  size_t idx = h & mask;
  while (m->e[idx].k) {
    if (m->e[idx].h == h && m->e[idx].klen == klen && memcmp(m->e[idx].k, k, klen) == 0) {
      return m->e[idx].v;
    }
    idx = (idx + 1) & mask;
  }
  return 0;
}

static char **make_keys_str(size_t n, size_t pad, size_t *lens) {
  char **out = (char **)malloc(n * sizeof(char *));
  char *pref = (char *)malloc(pad + 1);
  memset(pref, 'x', pad);
  if (pad >= 1) pref[0] = 'k';
  if (pad >= 2) pref[1] = '_';
  pref[pad] = 0;
  for (size_t i = 0; i < n; i++) {
    out[i] = (char *)malloc(pad + 32);
    lens[i] = (size_t)snprintf(out[i], pad + 32, "%s_%zu", pref, i);
  }
  free(pref);
  return out;
}

static int cmp_i64(const void *a, const void *b) {
  int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
  return (x > y) - (x < y);
}

static char *repeat_str(const char *s, size_t times) {
  size_t sl = strlen(s);
  char *o = (char *)malloc(sl * times + 1);
  for (size_t i = 0; i < times; i++) memcpy(o + i * sl, s, sl);
  o[sl * times] = 0;
  return o;
}

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: bench_c <case>\n"); return 2; }
  const char *name = argv[1];
  volatile uint64_t sink = 0;

  if (strcmp(name, "hash_int_insert") == 0) {
    uint64_t t0 = now_ms();
    IMap m = {0};
    for (int64_t i = 0; i < 200000; i++) {
      int64_t k = (int64_t)(((uint64_t)i * 2654435761ULL) & 0x7fffffffULL);
      imap_set(&m, k, i + 1);
    }
    printf("ok %s %llu %zu\n", name, (unsigned long long)(now_ms() - t0), m.len);
    free(m.e);
    return 0;
  }
  if (strcmp(name, "hash_int_hit") == 0) {
    const uint64_t n = 100000;
    IMap m = {0};
    for (int64_t i = 0; i < (int64_t)n; i++) imap_set(&m, i, i * 3 + 7);
    uint64_t t0 = now_ms(), acc = 0, s = 12345;
    for (int i = 0; i < 2000000; i++) {
      s = rng_next(s);
      int64_t k = (int64_t)((s >> 16) % n), v = 0;
      imap_get(&m, k, &v);
      acc += (uint64_t)v;
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    free(m.e);
    return 0;
  }
  if (strcmp(name, "hash_int_miss") == 0) {
    const uint64_t n = 100000;
    IMap m = {0};
    for (int64_t i = 0; i < (int64_t)n; i++) imap_set(&m, i * 2, i);
    uint64_t t0 = now_ms(), acc = 0, s = 54321;
    for (int i = 0; i < 2000000; i++) {
      s = rng_next(s);
      int64_t k = (int64_t)(((s >> 16) % n) * 2 + 1), v = 1;
      imap_get(&m, k, &v);
      acc += (uint64_t)v;
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    free(m.e);
    return 0;
  }
  if (strcmp(name, "hash_int_update") == 0) {
    const uint64_t n = 100000;
    IMap m = {0};
    for (int64_t i = 0; i < (int64_t)n; i++) imap_set(&m, i, 0);
    uint64_t t0 = now_ms(), s = 99991;
    for (int64_t i = 0; i < 2000000; i++) {
      s = rng_next(s);
      imap_set(&m, (int64_t)((s >> 16) % n), i);
    }
    int64_t v0 = 0, v1 = 0;
    imap_get(&m, 0, &v0); imap_get(&m, (int64_t)n - 1, &v1);
    uint64_t acc = (uint64_t)v0 + (uint64_t)v1 + m.len;
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    free(m.e);
    return 0;
  }
  if (strcmp(name, "hash_int_churn") == 0) {
    const int64_t n = 100000;
    IMap m = {0};
    for (int64_t i = 0; i < n; i++) imap_set(&m, i, i);
    uint64_t t0 = now_ms();
    for (int64_t i = 0; i < 500000; i++) {
      imap_del(&m, i);
      imap_set(&m, n + i, i);
    }
    int64_t v1 = 0; imap_get(&m, n + 499999, &v1);
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)(m.len + (uint64_t)v1));
    free(m.e);
    return 0;
  }
  if (strcmp(name, "hash_int_iter") == 0) {
    const int64_t n = 100000;
    IMap m = {0};
    for (int64_t i = 0; i < n; i++) imap_set(&m, i, i * 2);
    uint64_t t0 = now_ms(), acc = 0;
    for (int r = 0; r < 200; r++) {
      for (size_t i = 0; i < m.cap; i++) {
        if (m.e[i].state == 1) acc += (uint64_t)m.e[i].k + (uint64_t)m.e[i].v;
      }
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    free(m.e);
    return 0;
  }
  if (strcmp(name, "hash_str_short_insert") == 0) {
    size_t n = 100000, *lens = (size_t *)malloc(n * sizeof(size_t));
    char **keys = make_keys_str(n, 6, lens);
    uint64_t t0 = now_ms();
    SMap m = {0};
    for (size_t i = 0; i < n; i++) smap_set(&m, keys[i], lens[i], (int64_t)i);
    printf("ok %s %llu %zu\n", name, (unsigned long long)(now_ms() - t0), m.len);
    free(m.e); free(lens);
    for (size_t i = 0; i < n; i++) free(keys[i]);
    free(keys);
    return 0;
  }
  if (strcmp(name, "hash_str_short_hit") == 0 || strcmp(name, "hash_str_long_hit") == 0) {
    int is_long = strcmp(name, "hash_str_long_hit") == 0;
    size_t n = is_long ? 20000 : 50000;
    size_t pad = is_long ? 88 : 6;
    int iters = is_long ? 500000 : 1000000;
    size_t *lens = (size_t *)malloc(n * sizeof(size_t));
    char **keys = make_keys_str(n, pad, lens);
    SMap m = {0};
    for (size_t i = 0; i < n; i++) smap_set(&m, keys[i], lens[i], (int64_t)i + 1);
    uint64_t t0 = now_ms(), acc = 0, s = is_long ? 88888 : 77777;
    for (int i = 0; i < iters; i++) {
      s = rng_next(s);
      size_t idx = (size_t)((s >> 16) % n);
      acc += (uint64_t)smap_get(&m, keys[idx], lens[idx]);
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    free(m.e); free(lens);
    for (size_t i = 0; i < n; i++) free(keys[i]);
    free(keys);
    return 0;
  }
  if (strcmp(name, "str_find") == 0) {
    char *pre = repeat_str("abcdefghij", 400);
    size_t pl = strlen(pre);
    char *hay = (char *)malloc(pl + 32);
    snprintf(hay, pl + 32, "%sNEEDLE_HEREklmnop", pre);
    volatile const char *vhay = hay;
    uint64_t t0 = now_ms(), acc = 0;
    for (int i = 0; i < 500000; i++) {
      const char *h = (const char *)vhay;
      const char *p = strstr(h, "NEEDLE_HERE");
      if (p) acc += (uint64_t)(p - h);
      __asm__ volatile("" : "+r"(h) : "r"(p) : "memory");
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    free(pre); free(hay);
    return 0;
  }
  if (strcmp(name, "str_split") == 0) {
    char *pre = repeat_str("field,", 99);
    size_t pl = strlen(pre);
    char *line = (char *)malloc(pl + 8);
    snprintf(line, pl + 8, "%slast", pre);
    size_t ll = strlen(line);
    uint64_t t0 = now_ms(), acc = 0;
    for (int i = 0; i < 20000; i++) {
      size_t cap = 16, cnt = 0;
      const char **parts = (const char **)malloc(cap * sizeof(char *));
      const char *p = line, *end = line + ll;
      for (;;) {
        if (cnt == cap) { cap *= 2; parts = (const char **)realloc(parts, cap * sizeof(char *)); }
        parts[cnt++] = p;
        const char *c = (const char *)memchr(p, ',', (size_t)(end - p));
        if (!c) break;
        p = c + 1;
      }
      acc += cnt;
      free(parts);
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    free(pre); free(line);
    return 0;
  }
  if (strcmp(name, "str_replace") == 0) {
    char *src = repeat_str("hello foo world foo! ", 48);
    size_t sl = strlen(src);
    uint64_t t0 = now_ms(), acc = 0;
    for (int i = 0; i < 50000; i++) {
      char *out = (char *)malloc(sl * 2 + 16);
      size_t ol = 0;
      const char *p = src, *q;
      while ((q = strstr(p, "foo")) != NULL) {
        size_t k = (size_t)(q - p);
        memcpy(out + ol, p, k); ol += k;
        memcpy(out + ol, "barbaz", 6); ol += 6;
        p = q + 3;
      }
      size_t rem = (size_t)((src + sl) - p);
      memcpy(out + ol, p, rem); ol += rem;
      acc += ol;
      free(out);
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    free(src);
    return 0;
  }
  if (strcmp(name, "str_trim") == 0) {
    volatile const char *vsrc = "   \t  hello_world_payload_123456  \r\n  ";
    uint64_t t0 = now_ms(), acc = 0;
    for (int i = 0; i < 2000000; i++) {
      const char *s = (const char *)vsrc;
      const char *e = s + 38;
      while (s < e && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) s++;
      while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) e--;
      acc += (uint64_t)(e - s);
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    return 0;
  }
  if (strcmp(name, "str_lower") == 0) {
    char *src = repeat_str("TheQuickBrownFoxJumpsOverTheLazyDog0123456789!@#", 5);
    size_t sl = strlen(src);
    uint64_t t0 = now_ms(), acc = 0;
    for (int i = 0; i < 200000; i++) {
      char *out = (char *)malloc(sl + 1);
      for (size_t j = 0; j < sl; j++) {
        unsigned char c = (unsigned char)src[j];
        out[j] = (char)((c >= 'A' && c <= 'Z') ? (c + 32) : c);
      }
      __asm__ volatile("" : : "r"(out) : "memory");
      acc += sl;
      free(out);
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    free(src);
    return 0;
  }
  if (strcmp(name, "str_join") == 0) {
    size_t n = 64, *lens = (size_t *)malloc(n * sizeof(size_t));
    char **parts = make_keys_str(n, 4, lens);
    uint64_t t0 = now_ms(), acc = 0;
    for (int i = 0; i < 50000; i++) {
      size_t tot = n - 1;
      for (size_t j = 0; j < n; j++) tot += lens[j];
      char *out = (char *)malloc(tot + 1);
      size_t o = 0;
      for (size_t j = 0; j < n; j++) {
        if (j) out[o++] = ',';
        memcpy(out + o, parts[j], lens[j]); o += lens[j];
      }
      __asm__ volatile("" : : "r"(out) : "memory");
      acc += o;
      free(out);
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    free(lens); for (size_t i = 0; i < n; i++) free(parts[i]); free(parts);
    return 0;
  }
  if (strcmp(name, "str_starts_ends") == 0) {
    volatile const char *vsrc = "https://example.com/api/v1/resources/items/12345/details.json";
    size_t sl = strlen((const char *)vsrc);
    uint64_t t0 = now_ms(), acc = 0;
    for (int i = 0; i < 5000000; i++) {
      const char *s = (const char *)vsrc;
      if (sl >= 8 && memcmp(s, "https://", 8) == 0) acc++;
      if (sl >= 5 && memcmp(s + sl - 5, ".json", 5) == 0) acc++;
      __asm__ volatile("" : "+r"(acc) : "r"(s) : "memory");
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    return 0;
  }
  if (strcmp(name, "arr_push_grow") == 0 || strcmp(name, "arr_push_res") == 0) {
    int res = strcmp(name, "arr_push_res") == 0;
    uint64_t t0 = now_ms(), acc = 0;
    for (int r = 0; r < 50; r++) {
      size_t cap = res ? 200000 : 0, len = 0;
      int64_t *xs = res ? (int64_t *)malloc(cap * sizeof(int64_t)) : NULL;
      for (int64_t i = 0; i < 200000; i++) {
        if (len == cap) { cap = cap ? cap * 2 : 16; xs = (int64_t *)realloc(xs, cap * sizeof(int64_t)); }
        xs[len++] = i;
      }
      acc += len + (uint64_t)xs[199999];
      free(xs);
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    return 0;
  }
  if (strncmp(name, "arr_sort_", 9) == 0) {
    size_t n = 100000;
    int64_t *base = (int64_t *)malloc(n * sizeof(int64_t));
    int reps = 10;
    if (strcmp(name, "arr_sort_rand") == 0) {
      uint64_t s = 42;
      for (size_t i = 0; i < n; i++) { s = rng_next(s); base[i] = (int64_t)(s & 0x7fffffffffffffffULL); }
      reps = 10;
    } else if (strcmp(name, "arr_sort_sorted") == 0) {
      for (size_t i = 0; i < n; i++) base[i] = (int64_t)i;
      reps = 50;
    } else if (strcmp(name, "arr_sort_rev") == 0) {
      for (size_t i = 0; i < n; i++) base[i] = (int64_t)(n - i);
      reps = 50;
    } else {
      uint64_t s = 1337;
      for (size_t i = 0; i < n; i++) { s = rng_next(s); base[i] = (int64_t)(s & 7ULL); }
      reps = 20;
    }
    uint64_t t0 = now_ms(), acc = 0;
    int64_t *xs = (int64_t *)malloc(n * sizeof(int64_t));
    for (int r = 0; r < reps; r++) {
      memcpy(xs, base, n * sizeof(int64_t));
      qsort(xs, n, sizeof(int64_t), cmp_i64);
      if (strcmp(name, "arr_sort_sorted") == 0) acc += (uint64_t)xs[n - 1];
      else if (strcmp(name, "arr_sort_rev") == 0) acc += (uint64_t)xs[0] + (uint64_t)xs[n - 1];
      else acc += (uint64_t)xs[0] + (uint64_t)xs[n / 2] + (uint64_t)xs[n - 1];
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    free(base); free(xs);
    return 0;
  }
  if (strcmp(name, "arr_sum") == 0) {
    size_t n = 200000;
    int64_t *xs = (int64_t *)malloc(n * sizeof(int64_t));
    for (size_t i = 0; i < n; i++) xs[i] = (int64_t)i;
    uint64_t t0 = now_ms(), acc = 0;
    for (int r = 0; r < 500; r++) {
      for (size_t i = 0; i < n; i++) acc += (uint64_t)xs[i];
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    free(xs);
    return 0;
  }
  if (strcmp(name, "arr_reverse") == 0) {
    size_t n = 200000;
    int64_t *xs = (int64_t *)malloc(n * sizeof(int64_t));
    for (size_t i = 0; i < n; i++) xs[i] = (int64_t)i;
    uint64_t t0 = now_ms(), acc = 0;
    for (int r = 0; r < 500; r++) {
      for (size_t i = 0; i < n / 2; i++) {
        int64_t t = xs[i]; xs[i] = xs[n - 1 - i]; xs[n - 1 - i] = t;
      }
      acc += (uint64_t)xs[0];
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    free(xs);
    return 0;
  }
  if (strcmp(name, "buf_push_byte") == 0) {
    uint64_t t0 = now_ms(), acc = 0;
    for (int r = 0; r < 50; r++) {
      char *b = (char *)malloc(200000);
      size_t len = 0;
      for (int i = 0; i < 200000; i++) b[len++] = (char)(i & 255);
      __asm__ volatile("" : : "r"(b) : "memory");
      acc += len;
      free(b);
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    return 0;
  }
  if (strcmp(name, "buf_push_str") == 0) {
    volatile const char *vchunk = "0123456789abcdef";
    uint64_t t0 = now_ms(), acc = 0;
    for (int r = 0; r < 200; r++) {
      size_t cap = 16384, len = 0;
      char *b = (char *)malloc(cap);
      for (int i = 0; i < 10000; i++) {
        if (len + 16 > cap) { cap *= 2; b = (char *)realloc(b, cap); }
        memcpy(b + len, (const char *)vchunk, 16);
        len += 16;
      }
      __asm__ volatile("" : : "r"(b) : "memory");
      acc += len;
      free(b);
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    return 0;
  }
  if (strcmp(name, "buf_fmt_i64") == 0 || strcmp(name, "buf_fmt_f64") == 0) {
    int is_f = strcmp(name, "buf_fmt_f64") == 0;
    int reps = is_f ? 10 : 20;
    uint64_t t0 = now_ms(), acc = 0;
    for (int r = 0; r < reps; r++) {
      size_t cap = 65536, len = 0;
      char *b = (char *)malloc(cap);
      for (int64_t i = 0; i < 50000; i++) {
        if (len + 48 > cap) { cap *= 2; b = (char *)realloc(b, cap); }
        int k = is_f ? snprintf(b + len, 48, "%.17g\n", (double)i * 0.123456789)
                     : snprintf(b + len, 48, "%lld\n", (long long)(i * 1234567));
        len += (size_t)k;
      }
      __asm__ volatile("" : : "r"(b) : "memory");
      acc += len;
      free(b);
    }
    printf("ok %s %llu %llu\n", name, (unsigned long long)(now_ms() - t0), (unsigned long long)acc);
    return 0;
  }
  (void)sink;
  fprintf(stderr, "unknown case: %s\n", name);
  return 2;
}
