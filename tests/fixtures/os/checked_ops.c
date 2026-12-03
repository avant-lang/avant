/* The runtime's checked arithmetic entry points (avant_checked_*: the
 * calls code built by an older compiler makes for each checked
 * operation; today's compiler emits its checks inline), called from C for
 * tests/fixtures/os/checked_ops.av. checked_op(k) makes call k and
 * returns its result; the calls 1 to 11 do not overflow, 12 to 22 trap. */
#include <stdint.h>

int64_t avant_checked_add_i64(int64_t a, int64_t b);
int64_t avant_checked_sub_i64(int64_t a, int64_t b);
int64_t avant_checked_mul_i64(int64_t a, int64_t b);
uint64_t avant_checked_add_u64(uint64_t a, uint64_t b);
uint64_t avant_checked_sub_u64(uint64_t a, uint64_t b);
uint64_t avant_checked_mul_u64(uint64_t a, uint64_t b);
int64_t avant_checked_div_i64(int64_t a, int64_t b);
int64_t avant_checked_rem_i64(int64_t a, int64_t b);
uint64_t avant_checked_div_u64(uint64_t a, uint64_t b);
uint64_t avant_checked_rem_u64(uint64_t a, uint64_t b);

int64_t checked_op(int64_t k) {
  switch (k) {
    case 1: return avant_checked_add_i64(40, 2);
    case 2: return avant_checked_sub_i64(40, 2);
    case 3: return avant_checked_mul_i64(-6, 7);
    case 4: return (int64_t)avant_checked_add_u64(1, 2);
    case 5: return (int64_t)avant_checked_sub_u64(2, 1);
    case 6: return (int64_t)avant_checked_mul_u64(2, 2);
    case 7: return avant_checked_div_i64(-7, 2);
    case 8: return avant_checked_rem_i64(-7, 2);
    case 9: return avant_checked_rem_i64(INT64_MIN, -1);
    case 10: return (int64_t)(avant_checked_div_u64(UINT64_MAX, 2) >> 60);
    case 11: return (int64_t)avant_checked_rem_u64(UINT64_MAX, 2);
    case 12: return avant_checked_add_i64(INT64_MAX, 1);
    case 13: return avant_checked_sub_i64(INT64_MIN, 1);
    case 14: return avant_checked_mul_i64(INT64_MAX, 2);
    case 15: return (int64_t)avant_checked_add_u64(UINT64_MAX, 1);
    case 16: return (int64_t)avant_checked_sub_u64(0, 1);
    case 17: return (int64_t)avant_checked_mul_u64(UINT64_MAX, 2);
    case 18: return avant_checked_div_i64(1, 0);
    case 19: return avant_checked_div_i64(INT64_MIN, -1);
    case 20: return avant_checked_rem_i64(1, 0);
    case 21: return (int64_t)avant_checked_div_u64(1, 0);
    case 22: return (int64_t)avant_checked_rem_u64(1, 0);
  }
  return -1;
}
