/* One connection's bytes, the requests in them taken in order
 * (seam_stream): the same requests whether the bytes arrive at once or in
 * two reads, as the server reads again from the first byte it has not
 * taken when more arrive. The first byte chooses where the bytes split. */
#include "fuzz_check.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  const char *buf;
  size_t len, cut, end_whole, end_a, end_b;
  size_t n_whole, n_a, n_b;
  int last_whole, last_a, last_b;
  if (size < 1) {
    return 0;
  }
  buf = (const char *)data + 1;
  len = size - 1;
  n_whole = seam_stream(buf, len, 1 << 20, &end_whole, &last_whole);
  CHECK(end_whole <= len, "the requests end past the bytes");
  CHECK(n_whole <= len / 16 + 1, "more requests than the bytes can hold");
  cut = len ? (size_t)data[0] * len / 256 : 0;
  n_a = seam_stream(buf, cut, 1 << 20, &end_a, &last_a);
  CHECK(end_a <= cut, "the requests of the first read end past it");
  if (last_a != SEAM_PARTIAL_HEAD && last_a != SEAM_PARTIAL_BODY) {
    /* The first read ended the connection: so does the whole. */
    CHECK(n_a == n_whole && end_a == end_whole && last_a == last_whole,
          "the first read ends the connection where the whole does not");
    return 0;
  }
  n_b = seam_stream(buf + end_a, len - end_a, 1 << 20, &end_b, &last_b);
  CHECK(n_a + n_b == n_whole && end_a + end_b == end_whole && last_b == last_whole,
        "two reads take other requests than one");
  return 0;
}
