/* The heap-state matrix's C half (tests/fixtures/heap/matrix/, built with
 * `--cc tests/fixtures/heap/matrix/matrix.c`). Each cell's program keeps
 * its container in the first field of a class Box and asks here where the
 * collector holds it: the object a path W names, its header's flags and
 * its address, and it pins that object and later unpins it. W is read
 * digit by digit from the left: 0 is the container itself, and each digit
 * K follows the container's (then that object's) word K - 1: 1 is an
 * array's element buffer or a hash's keys, 2 a hash's values, 11 the
 * element buffer of the array a Mutex or a Channel holds first.
 * The header is the word before the payload (avant_rt.h): a 32-bit size,
 * a 16-bit type id and the 16-bit flags. */
#include <stdint.h>

typedef struct {
  uint32_t size;
  uint16_t type_id;
  uint16_t flags;
} MxHeader;

void avant_pin(void *payload);
void avant_unpin(void *payload);

static void *mx_target(void *box, int64_t w) {
  void *c = box ? *(void **)box : 0;
  int64_t div = 1;
  while (div * 10 <= w) {
    div *= 10;
  }
  while (c && w > 0) {
    int64_t k = (w / div) % 10;
    c = k > 0 ? ((void **)c)[k - 1] : c;
    if (div == 1) {
      break;
    }
    div /= 10;
  }
  return c;
}

/* The target's flags, or -1 when there is none (an empty buffer). */
int64_t mx_flags(void *box, int64_t w) {
  void *p = mx_target(box, w);
  return p ? (int64_t)((MxHeader *)p - 1)->flags : -1;
}

int64_t mx_addr(void *box, int64_t w) {
  return (int64_t)(uintptr_t)mx_target(box, w);
}

/* The pinned object is kept here, so the unpin finds it after a growth
 * replaced the buffer the container holds. */
static void *mx_pinned;

void mx_pin(void *box, int64_t w) {
  mx_pinned = mx_target(box, w);
  avant_pin(mx_pinned);
}

void mx_unpin(void) {
  avant_unpin(mx_pinned);
  mx_pinned = 0;
}
