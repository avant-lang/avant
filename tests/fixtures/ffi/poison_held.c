/* poison_held.av's C half: a string made by the runtime's own inline
 * path whose bytes C does not write (a defect of the kind the check modes
 * look for: a string the program receives with bytes nobody wrote). */
#include <stdint.h>
/* The runtime's own header, for its inline string path. */
#include "../../../runtime/avant_rt.h"

char *ph_unwritten(int64_t n) {
  char *p = avant_str_alloc_try((uint64_t)n);
  if (!p) {
    return NULL;
  }
  p[n] = 0;
  return p;
}
