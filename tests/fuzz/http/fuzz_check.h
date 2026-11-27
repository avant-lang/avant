/* What every target of this directory shares: a property that fails
 * aborts with its reason, which libFuzzer and the replay both report. */
#ifndef AVANT_HTTP_FUZZ_CHECK_H
#define AVANT_HTTP_FUZZ_CHECK_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "seam.h"

#define CHECK(cond, why)                                                  \
  do {                                                                    \
    if (!(cond)) {                                                        \
      fprintf(stderr, "http seam property failed: %s (%s:%d)\n", why,     \
              __FILE__, __LINE__);                                        \
      abort();                                                            \
    }                                                                     \
  } while (0)

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#endif
