/* The WebSocket frames, both ways. The first byte chooses the reader (bit
 * 0: the server's, of a client's masked frames; else the client's, of a
 * server's) and the reader's message limit (bits 1-3: 0 to 7 times 125
 * bytes, bit 4: 64 KiB more). The server's reading takes no more bytes
 * than there are, gives no message over its limit, gives only valid UTF-8
 * as text and as a close's reason, and a frame cut short waits or fails
 * as the whole does. The client's (bit 5: the server's handshake answer
 * first; bits 6-7: the bytes in two reads, split at a quarter of them
 * each) holds the same properties, fails only with a code an endpoint
 * sends, accepts a handshake only with the accept value of its key, and
 * reads the same in two reads as in one. */
#define _GNU_SOURCE /* memmem */
#include "fuzz_check.h"

static size_t limit;
static int saw_close;
/* A digest of the events in their order (the client's two readings are
 * compared by it). */
static uint64_t events;

/* An independent UTF-8 check (RFC 3629: no overlongs, no surrogates, at
 * most U+10FFFF). */
static int utf8_ok(const unsigned char *p, size_t n) {
  size_t i = 0;
  while (i < n) {
    unsigned c = p[i];
    size_t k;
    uint32_t v;
    if (c < 0x80) { i++; continue; }
    if (c >= 0xc2 && c <= 0xdf) { k = 1; v = c & 0x1f; }
    else if (c >= 0xe0 && c <= 0xef) { k = 2; v = c & 0x0f; }
    else if (c >= 0xf0 && c <= 0xf4) { k = 3; v = c & 0x07; }
    else { return 0; }
    {
      size_t j;
      if (k >= n - i) { return 0; }
      for (j = 1; j <= k; j++) {
        if ((p[i + j] & 0xc0) != 0x80) { return 0; }
        v = (v << 6) | (p[i + j] & 0x3f);
      }
    }
    if ((k == 2 && v < 0x800) || (k == 3 && (v < 0x10000 || v > 0x10ffff)) ||
        (v >= 0xd800 && v <= 0xdfff)) {
      return 0;
    }
    i += k + 1;
  }
  return 1;
}

static void on_event(void *ctx, int kind, int is_text, const unsigned char *d,
                     size_t n, int code) {
  size_t i;
  (void)ctx;
  events = events * 1000003u + (uint64_t)(kind * 2 + is_text) + (uint64_t)code * 7;
  for (i = 0; i < n; i++) {
    events = events * 131u + d[i];
  }
  events = events * 31u + n;
  CHECK(!saw_close, "an event after the close");
  if (kind == 1) {
    CHECK(n <= limit, "a message over the server's limit");
    if (is_text) {
      CHECK(utf8_ok(d, n), "a text message that is not UTF-8");
    }
  } else if (kind == 2) {
    CHECK(n <= 123, "a close reason longer than a control frame holds");
    CHECK(utf8_ok(d, n), "a close reason that is not UTF-8");
    CHECK(code == 1005 || (code >= 1000 && code < 5000), "a close code no endpoint sends");
    saw_close = 1;
  } else {
    CHECK(n <= 125, "a control frame over 125 bytes");
  }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  unsigned char *buf;
  size_t len, used = 0;
  if (size < 1) {
    return 0;
  }
  len = size - 1;
  buf = (unsigned char *)malloc(len ? len : 1);
  if (!buf) {
    return 0;
  }
  memcpy(buf, data + 1, len);
  if (data[0] & 1) {
    int r, r_cut;
    size_t used_cut = 0;
    limit = (size_t)((data[0] >> 1) & 7) * 125 + ((data[0] >> 4) & 1) * 65536;
    saw_close = 0;
    r = seam_ws_server(buf, len, limit, on_event, NULL, &used);
    CHECK(used <= len, "the server took more bytes than there are");
    CHECK(r == 0 || r == -1 || r == 1002 || r == 1007 || r == 1009, "a failure code the server does not send");
    /* The same bytes cut at the end of the frames taken plus half of what
     * is left: the frames taken are taken again, and the reading stops at
     * the same place or waits. */
    if (r != -1 && used < len) {
      size_t cut = used + (len - used) / 2;
      memcpy(buf, data + 1, len);
      saw_close = 0;
      r_cut = seam_ws_server(buf, cut, limit, on_event, NULL, &used_cut);
      CHECK(used_cut == used, "a cut takes other frames than the whole");
      CHECK(r_cut == 0 || r_cut == r, "a cut fails where the whole does not, or otherwise");
    }
  } else {
    SeamWsClient whole, two;
    uint64_t digest;
    int hs = (data[0] >> 5) & 1;
    limit = (size_t)((data[0] >> 1) & 7) * 125 + ((data[0] >> 4) & 1) * 65536;
    saw_close = 0;
    events = 0;
    seam_ws_client(buf, len, len, hs, limit, on_event, NULL, &whole);
    digest = events;
    CHECK(whole.fail_code == 0 || whole.fail_code == -1 || whole.fail_code == 1002 ||
              whole.fail_code == 1007 || whole.fail_code == 1009,
          "a failure code the client does not send");
    CHECK(whole.left <= len, "the client holds more bytes than there are");
    if (whole.closed) {
      CHECK(whole.close_answered || whole.fail_code, "a close the client does not answer");
    }
    if (hs && whole.handshake == 1) {
      CHECK(memmem(buf, len, SEAM_WS_ACCEPT, strlen(SEAM_WS_ACCEPT)) != NULL,
            "a handshake accepted without the key's accept value");
    }
    saw_close = 0;
    events = 0;
    seam_ws_client(buf, len, (size_t)(data[0] >> 6) * len / 4, hs, limit,
                   on_event, NULL, &two);
    CHECK(events == digest && two.fail_code == whole.fail_code &&
              two.handshake == whole.handshake && two.closed == whole.closed &&
              two.close_code == whole.close_code && two.pongs == whole.pongs &&
              two.left == whole.left,
          "the client reads two reads otherwise than one");
  }
  free(buf);
  return 0;
}
