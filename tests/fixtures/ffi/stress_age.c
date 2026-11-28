/* tests/fixtures/ffi/stress_age.av's C half: where the collector holds an
 * object now, and its header's flags (the header is the word before the
 * payload, avant_rt.h: a 32-bit size, a 16-bit type id, the 16-bit flags). */
#include <stdint.h>

int64_t sa_addr(void *p) { return (int64_t)(uintptr_t)p; }

int64_t sa_flags(void *p) { return p ? (int64_t)((const uint16_t *)p)[-1] : -1; }
