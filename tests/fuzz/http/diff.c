/* The request framing of runtime/avant_http.c against llhttp (Node's
 * HTTP/1 parser, tests/third_party/llhttp, a second opinion that shares
 * no code with Avant's HTTP/1 parser): where a request's head ends, how long its
 * body is, whether it is refused, and whether the connection stays open.
 *
 *   diff check CASES       every case of CASES read by both; status 1 when
 *                          Avant's verdict is not the one the file states,
 *                          or a case marked as agreeing disagrees, or one
 *                          marked as disagreeing agrees
 *   diff cases CASES       the same cases as a table, one row each
 *   diff gen N SEED        N generated requests (smuggling shapes: repeated
 *                          and malformed Content-Length and
 *                          Transfer-Encoding, folded lines, bare LF, odd
 *                          versions and targets, pipelined requests); each
 *                          disagreement reduced to the fewest parts that
 *                          still disagree, and the reduced shapes counted
 *
 * CASES has one case a line, `name | avant | class | request`: avant is
 * Avant's verdict (`ok HEAD+BODY keep|close`, `partial-head`,
 * `partial-body`, or the refusing status), class is `agree` or the reading
 * of a disagreement (`avant-wrong`, `llhttp-lenient`, `choice`), and the
 * request is written with C escapes (\r \n \t \\ \xHH, and \*N; for N
 * more of the byte before). Lines starting
 * with # are comments. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "llhttp.h"
#include "seam.h"

#define MAX_BODY (1L << 30)

/* ---- the two readings ---- */

typedef struct Reading {
  int kind;        /* 0 accepted, 1 partial, 2 refused */
  size_t total;    /* where the request ends (accepted) */
  size_t body;     /* its body's bytes (accepted) */
  int keep;        /* the connection stays open (accepted) */
  char what[48];   /* the refusal: a status or llhttp's error name */
} Reading;

static void read_avant(const char *buf, size_t len, Reading *r) {
  SeamRequest q;
  memset(r, 0, sizeof(*r));
  seam_request(buf, len, MAX_BODY, &q);
  if (q.verdict == SEAM_OK) {
    r->kind = 0;
    r->total = q.upgrade ? q.head_len : q.total;
    r->body = q.body_len;
    r->keep = q.keep_alive;
    snprintf(r->what, sizeof(r->what), "ok");
  } else if (q.verdict == SEAM_PARTIAL_HEAD || q.verdict == SEAM_PARTIAL_BODY) {
    r->kind = 1;
    snprintf(r->what, sizeof(r->what), "%s",
             q.verdict == SEAM_PARTIAL_HEAD ? "partial-head" : "partial-body");
  } else {
    r->kind = 2;
    snprintf(r->what, sizeof(r->what), "%d", q.verdict);
  }
}

typedef struct LlState {
  size_t body;
  int done;
  int keep;
} LlState;

static int ll_on_body(llhttp_t *p, const char *at, size_t n) {
  (void)at;
  ((LlState *)p->data)->body += n;
  return 0;
}

static int ll_on_complete(llhttp_t *p) {
  LlState *st = (LlState *)p->data;
  st->done = 1;
  st->keep = llhttp_should_keep_alive(p);
  return HPE_PAUSED;
}

static void read_llhttp(const char *buf, size_t len, Reading *r) {
  llhttp_t p;
  llhttp_settings_t settings;
  LlState st;
  llhttp_errno_t err;
  memset(r, 0, sizeof(*r));
  memset(&st, 0, sizeof(st));
  llhttp_settings_init(&settings);
  settings.on_body = ll_on_body;
  settings.on_message_complete = ll_on_complete;
  llhttp_init(&p, HTTP_REQUEST, &settings);
  p.data = &st;
  err = llhttp_execute(&p, buf, len);
  if ((err == HPE_PAUSED || err == HPE_PAUSED_UPGRADE) && st.done) {
    r->kind = 0;
    r->total = (size_t)(llhttp_get_error_pos(&p) - buf);
    r->body = st.body;
    r->keep = st.keep;
    snprintf(r->what, sizeof(r->what), "ok");
  } else if (err == HPE_PAUSED_UPGRADE) {
    /* An upgrade (or CONNECT) whose message has not completed. */
    r->kind = 0;
    r->total = (size_t)(llhttp_get_error_pos(&p) - buf);
    r->body = st.body;
    r->keep = 0;
    snprintf(r->what, sizeof(r->what), "ok");
  } else if (err == HPE_OK) {
    r->kind = 1;
    snprintf(r->what, sizeof(r->what), "partial");
  } else {
    r->kind = 2;
    snprintf(r->what, sizeof(r->what), "%s", llhttp_errno_name(err));
  }
}

/* The disagreement between two readings, "" when they agree: both refuse
 * (whatever the status), both wait for more bytes, or both accept the same
 * request ending at the same byte with the same body. Whether the
 * connection stays open is a separate disagreement, "keep". */
static const char *compare(const Reading *a, const Reading *l, char *out,
                           size_t cap) {
  out[0] = 0;
  if (a->kind != l->kind) {
    snprintf(out, cap, "A:%s L:%s", a->what, l->what);
  } else if (a->kind == 0) {
    if (a->total != l->total || a->body != l->body) {
      snprintf(out, cap, "A:ok L:ok length");
    } else if (a->keep != l->keep) {
      snprintf(out, cap, "A:ok L:ok keep");
    }
  }
  return out;
}

static void describe(const Reading *r, char *out, size_t cap) {
  if (r->kind == 0) {
    snprintf(out, cap, "ok %zu+%zu %s", r->total - r->body, r->body,
             r->keep ? "keep" : "close");
  } else {
    snprintf(out, cap, "%s", r->what);
  }
}

/* ---- escapes ---- */

static size_t unescape(const char *s, char *out) {
  size_t n = 0;
  while (*s) {
    if (*s == '\\' && s[1]) {
      s++;
      switch (*s) {
        case 'r': out[n++] = '\r'; s++; break;
        case 'n': out[n++] = '\n'; s++; break;
        case 't': out[n++] = '\t'; s++; break;
        case '0': out[n++] = 0; s++; break;
        case '\\': out[n++] = '\\'; s++; break;
        case 'x': {
          unsigned v = 0;
          int i;
          s++;
          for (i = 0; i < 2 && *s; i++, s++) {
            v = v * 16 + (unsigned)(*s <= '9' ? *s - '0' : (*s | 32) - 'a' + 10);
          }
          out[n++] = (char)v;
          break;
        }
        case '*': {
          /* \*N; : the byte before, N more times. */
          long k = strtol(s + 1, (char **)&s, 10);
          char c = n ? out[n - 1] : ' ';
          if (*s == ';') { s++; }
          while (k-- > 0) { out[n++] = c; }
          break;
        }
        default: out[n++] = *s++; break;
      }
    } else {
      out[n++] = *s++;
    }
  }
  return n;
}

static void escape(const char *p, size_t n, FILE *f) {
  size_t i;
  for (i = 0; i < n; i++) {
    unsigned char c = (unsigned char)p[i];
    if (c == '\r') { fputs("\\r", f); }
    else if (c == '\n') { fputs("\\n", f); }
    else if (c == '\t') { fputs("\\t", f); }
    else if (c == '\\') { fputs("\\\\", f); }
    else if (c < 0x20 || c >= 0x7f) { fprintf(f, "\\x%02x", c); }
    else { fputc(c, f); }
  }
}

/* ---- the cases file ---- */

static char *trim(char *s) {
  char *e;
  while (*s == ' ') { s++; }
  e = s + strlen(s);
  while (e > s && (e[-1] == ' ' || e[-1] == '\n')) { *--e = 0; }
  return s;
}

static int run_cases(const char *path, int check) {
  FILE *f = fopen(path, "r");
  static char line[65536];
  static char req[1 << 20];
  int bad = 0, n = 0, agree = 0, differ = 0;
  if (!f) {
    fprintf(stderr, "diff: cannot read %s\n", path);
    return 2;
  }
  if (!check) {
    printf("case\tavant\tllhttp\tdisagreement\tclass\n");
  }
  while (fgets(line, sizeof(line), f)) {
    char *name, *want, *cls, *text, *p;
    Reading a, l;
    char dis[96], da[64], dl[64];
    size_t len;
    if (line[0] == '#' || line[0] == '\n') {
      continue;
    }
    name = line;
    p = strstr(name, " | ");
    if (!p) { continue; }
    *p = 0; want = p + 3;
    p = strstr(want, " | ");
    if (!p) { continue; }
    *p = 0; cls = p + 3;
    p = strstr(cls, " | ");
    if (!p) { continue; }
    *p = 0; text = p + 3;
    name = trim(name); want = trim(want); cls = trim(cls);
    {
      size_t tl = strlen(text);
      if (tl && text[tl - 1] == '\n') { text[tl - 1] = 0; }
    }
    len = unescape(text, req);
    read_avant(req, len, &a);
    read_llhttp(req, len, &l);
    compare(&a, &l, dis, sizeof(dis));
    describe(&a, da, sizeof(da));
    describe(&l, dl, sizeof(dl));
    n++;
    if (dis[0]) { differ++; } else { agree++; }
    if (check) {
      int want_agree = strcmp(cls, "agree") == 0;
      if (strcmp(da, want) != 0) {
        printf("FAIL %s: Avant reads %s, the case says %s\n", name, da, want);
        bad++;
      }
      if (want_agree && dis[0]) {
        printf("FAIL %s: marked agree, but %s (llhttp: %s)\n", name, dis, dl);
        bad++;
      } else if (!want_agree && !dis[0]) {
        printf("FAIL %s: marked %s, but both read %s\n", name, cls, da);
        bad++;
      }
    } else {
      printf("%s\t%s\t%s\t%s\t%s\n", name, da, dl, dis[0] ? dis : "-", cls);
    }
  }
  fclose(f);
  printf("cases: %d, agreeing %d, disagreeing %d%s\n", n, agree, differ,
         check ? (bad ? ", FAILED" : ", as stated") : "");
  return bad ? 1 : 0;
}

/* ---- generated requests ---- */

static uint64_t rng_state;

static uint64_t rnd(void) {
  uint64_t x = rng_state;
  x ^= x << 13;
  x ^= x >> 7;
  x ^= x << 17;
  rng_state = x;
  return x;
}

static int pick(int n) { return (int)(rnd() % (uint64_t)n); }

typedef struct Part {
  const char *text;
  const char *tag;  /* NULL: the default part */
} Part;

static const Part methods[] = {
    {"GET", NULL}, {"POST", "method:POST"}, {"HEAD", "method:HEAD"},
    {"PUT", "method:PUT"}, {"OPTIONS", "method:OPTIONS"},
    {"CONNECT", "method:CONNECT"}, {"get", "method:lower"},
    {"G\x01T", "method:ctl"}, {"X-METHOD", "method:extension"},
    {"QUERY", "method:QUERY"}};
static const Part targets[] = {
    {"/", NULL}, {"/a?b=c", "target:query"}, {"*", "target:asterisk"},
    {"http://h/p", "target:absolute"}, {"h:80", "target:authority"},
    {"/a b", "target:space"}, {"/a\x7f", "target:del"}, {"", "target:empty"},
    {"/%00", "target:pct-nul"}, {"//a", "target:double-slash"}};
static const Part versions[] = {
    {"HTTP/1.1", NULL}, {"HTTP/1.0", "version:1.0"}, {"HTTP/1.2", "version:1.2"},
    {"HTTP/2.0", "version:2.0"}, {"HTTP/0.9", "version:0.9"},
    {"http/1.1", "version:lower"}, {"HTTP/1.10", "version:1.10"},
    {"HTTP/1.1 ", "version:trailing-space"}, {"HTTP/1", "version:no-minor"}};
static const Part eols[] = {{"\r\n", NULL}, {"\n", "eol:bare-lf"},
                            {"\r", "eol:bare-cr"}, {"\r\r\n", "eol:cr-cr-lf"}};

/* A header line and the tag that names its shape. */
static const Part lines_host[] = {
    {"Host: a", NULL}, {"Host: a:80", NULL}, {"Host: [::1]:8080", NULL},
    {"Host:", "host:empty"}, {"Host: a b", "host:space"},
    {"Host: a@b", "host:userinfo"}, {"Host: a/b", "host:path"},
    {"host: a", "host:lower"}, {"Host : a", "host:space-before-colon"}};
/* A Host line after the request's own: a second Host, in each shape. */
static const Part lines_host2[] = {
    {"Host: a", "host2:same"}, {"Host: b", "host2:other"}, {"Host:", "host2:empty"},
    {"host: a", "host2:lower"}, {"Host: a b", "host2:space"}, {"Host: a@b", "host2:userinfo"}};
static const Part lines_cl[] = {
    {"Content-Length: 5", "cl:5"}, {"Content-Length: 0", "cl:0"},
    {"Content-Length: 05", "cl:leading-zero"}, {"Content-Length: +5", "cl:plus"},
    {"Content-Length: -5", "cl:minus"}, {"Content-Length:  5", "cl:extra-space"},
    {"Content-Length: 5 ", "cl:trailing-space"}, {"Content-Length: 5,5", "cl:list"},
    {"Content-Length: 5, 5", "cl:list-space"}, {"Content-Length: 0x5", "cl:hex"},
    {"Content-Length: 99999999999", "cl:huge"},
    {"Content-Length: 4294967301", "cl:2^32+5"}, {"Content-Length:", "cl:empty"},
    {"Content-Length: 5\t", "cl:trailing-tab"}, {"content-length: 5", "cl:lower"},
    {"Content-Length : 5", "cl:space-before-colon"},
    {"Content-Length\t: 5", "cl:tab-before-colon"},
    {"Content_Length: 5", "cl:underscore"}, {"Content-Length: 5\x00", "cl:nul"},
    {"Content-Length: 6", "cl:6"}};
static const Part lines_te[] = {
    {"Transfer-Encoding: chunked", "te:chunked"},
    {"Transfer-Encoding: Chunked", "te:Chunked"},
    {"Transfer-Encoding: chunked, identity", "te:chunked-then-identity"},
    {"Transfer-Encoding: identity, chunked", "te:identity-then-chunked"},
    {"Transfer-Encoding: gzip, chunked", "te:gzip-chunked"},
    {"Transfer-Encoding:  chunked", "te:extra-space"},
    {"Transfer-Encoding: chunked ", "te:trailing-space"},
    {"Transfer-Encoding: xchunked", "te:xchunked"},
    {"Transfer-Encoding:", "te:empty"}, {"Transfer-Encoding: identity", "te:identity"},
    {"Transfer-Encoding : chunked", "te:space-before-colon"},
    {"transfer-encoding: chunked", "te:lower"}};
static const Part lines_other[] = {
    {"Connection: close", "conn:close"}, {"Connection: keep-alive", "conn:keep-alive"},
    {"Connection: upgrade", "conn:upgrade"}, {"Connection: close, keep-alive", "conn:both"},
    {"Upgrade: websocket", "upgrade:websocket"}, {"Upgrade: h2c", "upgrade:h2c"},
    {"Expect: 100-continue", "expect"}, {" folded", "fold:space"},
    {"\tfolded", "fold:tab"}, {"X: a\x00b", "value:nul"}, {"X: a\rb", "value:cr"},
    {"X\x7f: v", "name:del"}, {"X : v", "name:space-before-colon"},
    {": v", "name:empty"}, {"X: v", NULL}, {"X:v", NULL}, {"X:\x80\xff", "value:obs-text"},
    {"Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==", "ws:key"},
    {"Sec-WebSocket-Version: 13", "ws:version"}, {"X: v\x7f", "value:del"},
    {"Very-Long: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", NULL}};
static const Part bodies[] = {
    {"", NULL}, {"hello", "body:5"}, {"hell", "body:4"}, {"hello!", "body:6"},
    {"5\r\nhello\r\n0\r\n\r\n", "body:chunked"},
    {"5;ext=1\r\nhello\r\n0\r\n\r\n", "body:chunk-ext"},
    {"5 \r\nhello\r\n0\r\n\r\n", "body:chunk-size-space"},
    {"0x5\r\nhello\r\n0\r\n\r\n", "body:chunk-hex-prefix"},
    {"5\nhello\n0\n\n", "body:chunk-bare-lf"},
    {"ffffffffffffffffff\r\n", "body:chunk-overflow"},
    {"0\r\nX: t\r\n\r\n", "body:chunk-trailer"},
    {"5\r\nhelloXX0\r\n\r\n", "body:chunk-no-crlf"}};
static const Part nexts[] = {
    {"", NULL}, {"GET /next HTTP/1.1\r\nHost: a\r\n\r\n", "next:request"},
    {"0\r\n\r\n", "next:last-chunk"}};

#define NPARTS(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define MAX_LINES 10

typedef struct GenCase {
  int method, target, version, eol, body, next;
  int no_host;  /* the request has no Host line of its own */
  int nlines;
  const Part *lines[MAX_LINES];
  int line_eol[MAX_LINES];
} GenCase;

static void gen_case(GenCase *c) {
  int i;
  memset(c, 0, sizeof(*c));
  c->method = pick(3) ? pick(2) : pick(NPARTS(methods));
  c->target = pick(4) ? 0 : pick(NPARTS(targets));
  c->version = pick(4) ? 0 : pick(NPARTS(versions));
  c->eol = pick(8) ? 0 : pick(NPARTS(eols));
  if (pick(10)) {
    c->lines[c->nlines++] = &lines_host[pick(3) ? 0 : pick(NPARTS(lines_host))];
  } else {
    c->no_host = 1;
  }
  {
    int extra = pick(5);
    for (i = 0; i < extra && c->nlines < MAX_LINES; i++) {
      int which = pick(4);
      const Part *p = which == 0 ? &lines_cl[pick(NPARTS(lines_cl))]
                      : which == 1 ? &lines_te[pick(NPARTS(lines_te))]
                      : which == 2 ? &lines_host2[pick(NPARTS(lines_host2))]
                                   : &lines_other[pick(NPARTS(lines_other))];
      c->lines[c->nlines] = p;
      c->line_eol[c->nlines] = pick(10) ? 0 : pick(NPARTS(eols));
      c->nlines++;
    }
  }
  c->body = pick(3) ? pick(NPARTS(bodies)) : 0;
  c->next = pick(3) ? 0 : pick(NPARTS(nexts));
}

static size_t put(char *out, size_t n, const char *s, size_t sl) {
  memcpy(out + n, s, sl);
  return n + sl;
}

/* A part's bytes: a part may hold a NUL, so its length is that of the
 * text up to the end of its literal, which the tables write with no
 * embedded NUL except as the last byte of a value (cl:nul, value:nul):
 * those are spelled with the NUL inside and are measured by name. */
static size_t part_len(const Part *p) {
  if (p->tag && (strcmp(p->tag, "cl:nul") == 0)) {
    return strlen(p->text) + 1;
  }
  if (p->tag && strcmp(p->tag, "value:nul") == 0) {
    return 6;
  }
  return strlen(p->text);
}

static size_t render(const GenCase *c, char *out) {
  size_t n = 0;
  int i;
  const char *eol = eols[c->eol].text;
  n = put(out, n, methods[c->method].text, strlen(methods[c->method].text));
  n = put(out, n, " ", 1);
  n = put(out, n, targets[c->target].text, strlen(targets[c->target].text));
  n = put(out, n, " ", 1);
  n = put(out, n, versions[c->version].text, strlen(versions[c->version].text));
  n = put(out, n, eol, strlen(eol));
  for (i = 0; i < c->nlines; i++) {
    const char *le = c->line_eol[i] ? eols[c->line_eol[i]].text : eol;
    n = put(out, n, c->lines[i]->text, part_len(c->lines[i]));
    n = put(out, n, le, strlen(le));
  }
  n = put(out, n, eol, strlen(eol));
  n = put(out, n, bodies[c->body].text, strlen(bodies[c->body].text));
  n = put(out, n, nexts[c->next].text, strlen(nexts[c->next].text));
  return n;
}

static int disagrees(const GenCase *c, char *buf, char *dis, size_t cap) {
  Reading a, l;
  size_t len = render(c, buf);
  read_avant(buf, len, &a);
  read_llhttp(buf, len, &l);
  compare(&a, &l, dis, cap);
  return dis[0] != 0;
}

/* The fewest parts that keep the same disagreement: each part in turn is
 * set back to its default or its line removed, kept so when the
 * disagreement stays the same; repeated until nothing more goes. */
static void reduce(GenCase *c, char *buf, const char *want) {
  int changed = 1;
  char dis[96];
  while (changed) {
    int i;
    GenCase t;
    changed = 0;
#define TRY(field)                                                     \
    if (c->field != 0) {                                               \
      t = *c;                                                          \
      t.field = 0;                                                     \
      if (disagrees(&t, buf, dis, sizeof(dis)) && strcmp(dis, want) == 0) { \
        *c = t;                                                        \
        changed = 1;                                                   \
      }                                                                \
    }
    TRY(next) TRY(body) TRY(method) TRY(target) TRY(version) TRY(eol)
#undef TRY
    for (i = c->nlines - 1; i >= 0; i--) {
      int j;
      if (!c->lines[i]->tag && !c->line_eol[i]) {
        /* A default line (a valid Host) stays: removing it changes the
         * request's meaning, not its shape. */
        continue;
      }
      if (i == 0 && !c->no_host) {
        /* The request's own Host is set back to the default, never
         * removed: without it a request is refused for that alone. */
        if (c->lines[0] != &lines_host[0]) {
          t = *c;
          t.lines[0] = &lines_host[0];
          if (disagrees(&t, buf, dis, sizeof(dis)) && strcmp(dis, want) == 0) {
            *c = t;
            changed = 1;
          }
        }
        continue;
      }
      t = *c;
      for (j = i; j + 1 < t.nlines; j++) {
        t.lines[j] = t.lines[j + 1];
        t.line_eol[j] = t.line_eol[j + 1];
      }
      t.nlines--;
      if (disagrees(&t, buf, dis, sizeof(dis)) && strcmp(dis, want) == 0) {
        *c = t;
        changed = 1;
        continue;
      }
      if (c->line_eol[i]) {
        t = *c;
        t.line_eol[i] = 0;
        if (disagrees(&t, buf, dis, sizeof(dis)) && strcmp(dis, want) == 0) {
          *c = t;
          changed = 1;
        }
      }
    }
  }
}

static int cmp_str(const void *a, const void *b) {
  return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* The reduced case's shape: its disagreement and the tags of the parts
 * left that are not defaults, sorted. */
static void shape(const GenCase *c, const char *dis, char *out, size_t cap) {
  const char *tags[MAX_LINES + 8];
  int nt = 0, i;
  size_t n;
  if (c->no_host) { tags[nt++] = "host:none"; }
  if (methods[c->method].tag) { tags[nt++] = methods[c->method].tag; }
  if (targets[c->target].tag) { tags[nt++] = targets[c->target].tag; }
  if (versions[c->version].tag) { tags[nt++] = versions[c->version].tag; }
  if (eols[c->eol].tag) { tags[nt++] = eols[c->eol].tag; }
  for (i = 0; i < c->nlines; i++) {
    if (c->lines[i]->tag) { tags[nt++] = c->lines[i]->tag; }
    if (c->line_eol[i]) { tags[nt++] = eols[c->line_eol[i]].tag; }
  }
  if (bodies[c->body].tag) { tags[nt++] = bodies[c->body].tag; }
  if (nexts[c->next].tag) { tags[nt++] = nexts[c->next].tag; }
  qsort(tags, (size_t)nt, sizeof(tags[0]), cmp_str);
  n = (size_t)snprintf(out, cap, "%s |", dis);
  for (i = 0; i < nt && n < cap; i++) {
    n += (size_t)snprintf(out + n, cap - n, " %s", tags[i]);
  }
}

typedef struct Shape {
  char key[512];
  long count;
  char example[1024];
  size_t example_len;
} Shape;

static int cmp_shape(const void *a, const void *b) {
  const Shape *x = (const Shape *)a, *y = (const Shape *)b;
  if (x->count != y->count) { return x->count < y->count ? 1 : -1; }
  return strcmp(x->key, y->key);
}

static int run_gen(long count, uint64_t seed) {
  static char buf[8192];
  static Shape shapes[4096];
  int nshapes = 0, i;
  long n, differ = 0, agree = 0;
  rng_state = seed ? seed : 88172645463325252ULL;
  for (n = 0; n < count; n++) {
    GenCase c;
    char dis[96];
    char key[512];
    gen_case(&c);
    if (!disagrees(&c, buf, dis, sizeof(dis))) {
      agree++;
      continue;
    }
    differ++;
    {
      char want[96];
      memcpy(want, dis, sizeof(want));
      reduce(&c, buf, want);
      shape(&c, want, key, sizeof(key));
    }
    for (i = 0; i < nshapes; i++) {
      if (strcmp(shapes[i].key, key) == 0) { break; }
    }
    if (i == nshapes && nshapes < (int)(sizeof(shapes) / sizeof(shapes[0]))) {
      size_t len = render(&c, buf);
      snprintf(shapes[i].key, sizeof(shapes[i].key), "%s", key);
      shapes[i].example_len = len < sizeof(shapes[i].example) ? len : sizeof(shapes[i].example);
      memcpy(shapes[i].example, buf, shapes[i].example_len);
      nshapes++;
    }
    if (i < nshapes) { shapes[i].count++; }
  }
  qsort(shapes, (size_t)nshapes, sizeof(shapes[0]), cmp_shape);
  printf("generated: %ld, agreeing %ld, disagreeing %ld, reduced shapes %d (seed %llu)\n",
         count, agree, differ, nshapes, (unsigned long long)(seed ? seed : 88172645463325252ULL));
  printf("count\tdisagreement | parts\texample\n");
  for (i = 0; i < nshapes; i++) {
    printf("%ld\t%s\t", shapes[i].count, shapes[i].key);
    escape(shapes[i].example, shapes[i].example_len, stdout);
    printf("\n");
  }
  return 0;
}

int main(int argc, char **argv) {
  if (argc == 3 && strcmp(argv[1], "check") == 0) {
    return run_cases(argv[2], 1);
  }
  if (argc == 3 && strcmp(argv[1], "cases") == 0) {
    return run_cases(argv[2], 0);
  }
  if (argc == 4 && strcmp(argv[1], "gen") == 0) {
    return run_gen(atol(argv[2]), (uint64_t)strtoull(argv[3], NULL, 10));
  }
  fprintf(stderr, "usage: diff check CASES | diff cases CASES | diff gen N SEED\n");
  return 2;
}
