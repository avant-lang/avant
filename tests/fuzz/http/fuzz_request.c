/* The request head and its body's length (seam_request): every verdict
 * is one the server answers with; an accepted request ends inside the
 * bytes; and a request read from a prefix of the bytes (as they may
 * arrive) is read the same, or waits for more. The first byte chooses
 * the prefix. */
#include "fuzz_check.h"

static int known(int v) {
  return v == SEAM_OK || v == SEAM_PARTIAL_HEAD || v == SEAM_PARTIAL_BODY ||
         v == 400 || v == 411 || v == 413;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  SeamRequest whole, part;
  const char *buf;
  size_t len, cut;
  if (size < 1) {
    return 0;
  }
  buf = (const char *)data + 1;
  len = size - 1;
  seam_request(buf, len, 1 << 20, &whole);
  CHECK(known(whole.verdict), "a verdict the server does not answer with");
  if (whole.verdict == SEAM_OK || whole.verdict == SEAM_PARTIAL_BODY) {
    CHECK(whole.head_len > 0 && whole.head_len <= len, "a head that ends outside the bytes");
    CHECK(whole.total == whole.head_len + whole.body_len, "the request's end is not its head and body");
  }
  if (whole.verdict == SEAM_OK) {
    CHECK(whole.total <= len, "an accepted request that ends past the bytes");
  }
  cut = len ? (size_t)data[0] * len / 256 : 0;
  seam_request(buf, cut, 1 << 20, &part);
  CHECK(known(part.verdict), "a verdict the server does not answer with (prefix)");
  if (part.verdict == SEAM_PARTIAL_HEAD || part.verdict == SEAM_PARTIAL_BODY) {
    return 0;
  }
  CHECK(part.verdict == whole.verdict, "a prefix is refused or accepted where the whole is not");
  if (part.verdict == SEAM_OK) {
    CHECK(part.total == whole.total && part.body_len == whole.body_len &&
              part.keep_alive == whole.keep_alive && part.upgrade == whole.upgrade,
          "a prefix accepts another request than the whole");
  }
  return 0;
}
