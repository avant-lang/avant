// Real World benchmark suite (C): yyjson, libdeflate, zlib, liblz4, OpenSSL, pthread.
// Usage: rw_c <case> <data_dir>
#define _GNU_SOURCE
#include <libdeflate.h>
#include <lz4.h>
#include <openssl/sha.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>
#include <zlib.h>

static uint64_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

static uint8_t *read_file(const char *path, size_t *out_n) {
  FILE *f = fopen(path, "rb");
  if (!f) { perror(path); exit(1); }
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1);
  if (!buf) { exit(1); }
  if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) { exit(1); }
  buf[sz] = 0;
  fclose(f);
  *out_n = (size_t)sz;
  return buf;
}

static void sha256_hex(const uint8_t *data, size_t n, char out[65]) {
  unsigned char d[SHA256_DIGEST_LENGTH];
  SHA256(data, n, d);
  static const char hx[] = "0123456789abcdef";
  for (int i = 0; i < SHA256_DIGEST_LENGTH; i++) {
    out[i * 2] = hx[d[i] >> 4];
    out[i * 2 + 1] = hx[d[i] & 15];
  }
  out[64] = 0;
}

typedef struct {
  char *key;
  int64_t count;
  int64_t sum;
} Entry;

typedef struct {
  Entry *items;
  size_t len;
  size_t cap;
} Table;

static void table_add(Table *t, const char *k, size_t kn, int64_t v) {
  for (size_t i = 0; i < t->len; i++) {
    if (strlen(t->items[i].key) == kn && memcmp(t->items[i].key, k, kn) == 0) {
      t->items[i].count++;
      t->items[i].sum += v;
      return;
    }
  }
  if (t->len == t->cap) {
    t->cap = t->cap ? t->cap * 2 : 32;
    t->items = (Entry *)realloc(t->items, t->cap * sizeof(Entry));
  }
  char *dup = (char *)malloc(kn + 1);
  memcpy(dup, k, kn);
  dup[kn] = 0;
  t->items[t->len++] = (Entry){dup, 1, v};
}

static int cmp_entry(const void *a, const void *b) {
  return strcmp(((const Entry *)a)->key, ((const Entry *)b)->key);
}

static void table_digest(Table *t, char hex[65]) {
  qsort(t->items, t->len, sizeof(Entry), cmp_entry);
  size_t cap = t->len * 64 + 64, len = 0;
  char *buf = (char *)malloc(cap);
  for (size_t i = 0; i < t->len; i++) {
    if (len + 128 > cap) { cap *= 2; buf = (char *)realloc(buf, cap); }
    len += (size_t)snprintf(buf + len, cap - len, "%s=%lld:%lld\n",
                            t->items[i].key, (long long)t->items[i].count, (long long)t->items[i].sum);
    free(t->items[i].key);
  }
  sha256_hex((const uint8_t *)buf, len, hex);
  free(buf);
  free(t->items);
}

static void run_json_ingest(const char *dir) {
  char path[512];
  snprintf(path, sizeof path, "%s/records.json", dir);
  size_t n = 0;
  uint8_t *raw = read_file(path, &n);
  uint64_t t0 = now_ms();
  yyjson_doc *doc = yyjson_read((const char *)raw, n, 0);
  yyjson_val *root = yyjson_doc_get_root(doc);
  Table tbl = {0};
  size_t idx, max;
  yyjson_val *item;
  yyjson_arr_foreach(root, idx, max, item) {
    yyjson_val *act = yyjson_obj_get(item, "active");
    if (act && yyjson_get_bool(act)) {
      yyjson_val *dv = yyjson_obj_get(item, "dept");
      yyjson_val *sv = yyjson_obj_get(item, "score");
      const char *ds = yyjson_get_str(dv);
      table_add(&tbl, ds, yyjson_get_len(dv), yyjson_get_sint(sv));
    }
  }
  yyjson_doc_free(doc);
  char hex[65];
  table_digest(&tbl, hex);
  printf("ok json_ingest %llu %s\n", (unsigned long long)(now_ms() - t0), hex);
  free(raw);
}

static void run_gzip_seq(const char *dir) {
  char path[512];
  snprintf(path, sizeof path, "%s/corpus.json", dir);
  size_t n = 0;
  uint8_t *data = read_file(path, &n);
  struct libdeflate_compressor *c = libdeflate_alloc_compressor(6);
  struct libdeflate_decompressor *d = libdeflate_alloc_decompressor();
  size_t bound = libdeflate_gzip_compress_bound(c, n);
  uint8_t *gz = (uint8_t *)malloc(bound);
  uint8_t *back = (uint8_t *)malloc(n);
  uint64_t t0 = now_ms();
  size_t cn = libdeflate_gzip_compress(c, data, n, gz, bound);
  uint64_t t1 = now_ms();
  size_t out_n = 0;
  libdeflate_gzip_decompress(d, gz, cn, back, n, &out_n);
  uint64_t t2 = now_ms();
  char hex[65];
  sha256_hex(back, out_n, hex);
  printf("ok gzip_seq_comp %llu %zu\n", (unsigned long long)(t1 - t0), cn);
  printf("ok gzip_seq_decomp %llu %s\n", (unsigned long long)(t2 - t1), hex);
  libdeflate_free_compressor(c);
  libdeflate_free_decompressor(d);
  free(gz); free(back); free(data);
}

static void run_deflate_sync(const char *dir) {
  char path[512];
  snprintf(path, sizeof path, "%s/ws_msg.json", dir);
  size_t n = 0;
  uint8_t *msg = read_file(path, &n);
  const int rounds = 2000;
  size_t cap = n + 256;
  uint8_t *cbuf = (uint8_t *)malloc(cap);
  uint8_t *dbuf = (uint8_t *)malloc(n + 64);
  z_stream zs;
  memset(&zs, 0, sizeof zs);
  deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
  size_t total_c = 0, last_cn = 0;
  uint64_t t0 = now_ms();
  for (int i = 0; i < rounds; i++) {
    deflateReset(&zs);
    zs.next_in = msg; zs.avail_in = (uInt)n;
    zs.next_out = cbuf; zs.avail_out = (uInt)cap;
    deflate(&zs, Z_SYNC_FLUSH);
    last_cn = cap - zs.avail_out;
    total_c += last_cn;
  }
  uint64_t t1 = now_ms();
  deflateEnd(&zs);
  z_stream is;
  memset(&is, 0, sizeof is);
  inflateInit2(&is, -15);
  size_t last_dn = 0;
  for (int i = 0; i < rounds; i++) {
    inflateReset(&is);
    is.next_in = cbuf; is.avail_in = (uInt)last_cn;
    is.next_out = dbuf; is.avail_out = (uInt)(n + 64);
    inflate(&is, Z_SYNC_FLUSH);
    last_dn = (n + 64) - is.avail_out;
  }
  uint64_t t2 = now_ms();
  inflateEnd(&is);
  char hex[65];
  sha256_hex(dbuf, last_dn, hex);
  printf("ok deflate_sync_comp %llu %zu\n", (unsigned long long)(t1 - t0), total_c);
  printf("ok deflate_sync_decomp %llu %s\n", (unsigned long long)(t2 - t1), hex);
  free(cbuf); free(dbuf); free(msg);
}

static void run_lz4_block(const char *dir) {
  char path[512];
  snprintf(path, sizeof path, "%s/corpus.json", dir);
  size_t n = 0;
  uint8_t *data = read_file(path, &n);
  int bound = LZ4_compressBound((int)n);
  char *comp = (char *)malloc((size_t)bound);
  char *back = (char *)malloc(n);
  uint64_t t0 = now_ms();
  int cn = LZ4_compress_default((const char *)data, comp, (int)n, bound);
  uint64_t t1 = now_ms();
  int dn = LZ4_decompress_safe(comp, back, cn, (int)n);
  uint64_t t2 = now_ms();
  char hex[65];
  sha256_hex((const uint8_t *)back, (size_t)dn, hex);
  printf("ok lz4_comp %llu %d\n", (unsigned long long)(t1 - t0), cn);
  printf("ok lz4_decomp %llu %s\n", (unsigned long long)(t2 - t1), hex);
  free(comp); free(back); free(data);
}

static void run_log_etl(const char *dir) {
  char path[512];
  snprintf(path, sizeof path, "%s/access.log", dir);
  size_t n = 0;
  uint8_t *raw = read_file(path, &n);
  uint64_t t0 = now_ms();
  Table tbl = {0};
  const char *p = (const char *)raw, *end = p + n;
  while (p < end) {
    const char *nl = (const char *)memchr(p, '\n', (size_t)(end - p));
    const char *le = nl ? nl : end;
    if (le > p) {
      const char *f1 = (const char *)memchr(p, '|', (size_t)(le - p));
      const char *f2 = f1 ? (const char *)memchr(f1 + 1, '|', (size_t)(le - f1 - 1)) : NULL;
      const char *f3 = f2 ? (const char *)memchr(f2 + 1, '|', (size_t)(le - f2 - 1)) : NULL;
      const char *f4 = f3 ? (const char *)memchr(f3 + 1, '|', (size_t)(le - f3 - 1)) : NULL;
      if (f4 && (f4 - f3 - 1) == 3 && memcmp(f3 + 1, "200", 3) == 0) {
        const char *f5 = (const char *)memchr(f4 + 1, '|', (size_t)(le - f4 - 1));
        if (f5) {
          int64_t nb = 0;
          for (const char *q = f4 + 1; q < f5; q++) nb = nb * 10 + (*q - '0');
          table_add(&tbl, f2 + 1, (size_t)(f3 - f2 - 1), nb);
        }
      }
    }
    p = nl ? nl + 1 : end;
  }
  char hex[65];
  table_digest(&tbl, hex);
  printf("ok log_etl %llu %s\n", (unsigned long long)(now_ms() - t0), hex);
  free(raw);
}

typedef struct {
  const uint8_t *data;
  size_t start;
  size_t stop;
  uint64_t acc;
} CrcJob;

static void *crc_worker(void *arg) {
  CrcJob *j = (CrcJob *)arg;
  uint64_t acc = 0;
  for (size_t i = j->start; i < j->stop; i += 256) {
    acc ^= (uint64_t)libdeflate_crc32(0, j->data + i, 256);
  }
  j->acc = acc;
  return NULL;
}

static void run_parallel_crc(const char *dir) {
  char path[512];
  snprintf(path, sizeof path, "%s/records_bin.dat", dir);
  size_t n = 0;
  uint8_t *data = read_file(path, &n);
  uint64_t t0 = now_ms();
  const int W = 16;
  pthread_t th[16];
  CrcJob jobs[16];
  size_t chunk_recs = (n / 256) / (size_t)W;
  for (int i = 0; i < W; i++) {
    jobs[i].data = data;
    jobs[i].start = (size_t)i * chunk_recs * 256;
    jobs[i].stop = (i == W - 1) ? n : (size_t)(i + 1) * chunk_recs * 256;
    pthread_create(&th[i], NULL, crc_worker, &jobs[i]);
  }
  uint64_t total = 0;
  for (int i = 0; i < W; i++) {
    pthread_join(th[i], NULL);
    total ^= jobs[i].acc;
  }
  printf("ok parallel_crc %llu %016llx\n", (unsigned long long)(now_ms() - t0), (unsigned long long)total);
  free(data);
}

int main(int argc, char **argv) {
  if (argc < 2 || strcmp(argv[1], "noop") == 0) { puts("ok noop 0 0"); return 0; }
  const char *name = argv[1];
  const char *dir = argc > 2 ? argv[2] : ".";
  if (strcmp(name, "json_ingest") == 0) run_json_ingest(dir);
  else if (strcmp(name, "gzip_seq") == 0) run_gzip_seq(dir);
  else if (strcmp(name, "deflate_sync") == 0) run_deflate_sync(dir);
  else if (strcmp(name, "lz4_block") == 0) run_lz4_block(dir);
  else if (strcmp(name, "log_etl") == 0) run_log_etl(dir);
  else if (strcmp(name, "parallel_crc") == 0) run_parallel_crc(dir);
  else fprintf(stderr, "unknown case: %s\n", name);
  return 0;
}
