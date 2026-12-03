/* tests/fixtures/ffi/held_read.av's C half: addresses kept where no
 * collection sees them (a C array, never a root), and a read through each
 * after the objects they named died. */
#include <stdint.h>

#define HR_MAX 65536
static void *hr_kept[HR_MAX];
static int64_t hr_n;

void hr_keep(void *p) {
  if (hr_n < HR_MAX) {
    hr_kept[hr_n++] = p;
  }
}

int64_t hr_count(void) { return hr_n; }

/* The first payload word of every kept address, summed. */
int64_t hr_read_all(void) {
  int64_t sum = 0;
  int64_t i;
  for (i = 0; i < hr_n; i++) {
    sum += *(volatile const int64_t *)hr_kept[i];
  }
  return sum;
}
