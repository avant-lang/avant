/* The client's response (fetch_complete and resp_body_frame): the end of
 * a response is found at the same byte whether it arrives at once or in
 * two reads; a response complete by its Content-Length gives exactly that
 * many bytes of body. The first byte chooses the split (bits 1-7) and
 * whether the request was a HEAD (bit 0). */
#include "fuzz_check.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  SeamResponse r;
  const char *buf;
  size_t len, split;
  if (size < 1) {
    return 0;
  }
  buf = (const char *)data + 1;
  len = size - 1;
  split = len ? (size_t)(data[0] >> 1) * len / 128 : 0;
  seam_response(buf, len, data[0] & 1, split, &r);
  CHECK(r.complete == 0 || r.complete == 1, "fetch_complete answers 0 or 1");
  CHECK(r.complete == r.complete_split, "a response complete at once is not in two reads, or the reverse");
  CHECK(r.body_status == 0 || r.body_status == 3 || r.body_status == 4, "a body status the client does not set");
  if (r.complete && r.framing == SEAM_FETCH_LENGTH) {
    CHECK(r.head_end + r.want <= len, "complete by its length past the bytes");
    if (r.status != 204 && r.status != 304) {
      CHECK(r.body_status == 0 && r.body_len == r.want, "the body is not the length the end was found by");
    }
  }
  if (r.status) {
    CHECK(r.unfold_ok, "a field without a name, or outside the bytes, after the folds are joined");
  }
  if (r.body_status == 0) {
    CHECK(r.body_len <= len, "a body longer than the response");
  }
  return 0;
}
