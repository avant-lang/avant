#include "avant_rt.h"
#include "avant_gc.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Active std.base64 codec index (0=plain, 1=ssse3, 2=sse41, 3=sse42, 4=avx,
 * 5=avx2). By default this follows avant_cpu_features(); the internal
 * environment variable AVANT_BASE64_CODEC forces a specific index so tests
 * can verify every codec path against plain on the same inputs. An unknown
 * name stops the program rather than silently falling back. */
static const char *const b64_names[] = {"plain", "ssse3", "sse41", "sse42", "avx", "avx2"};
static int b64_forced = -1;
static pthread_once_t b64_once = PTHREAD_ONCE_INIT;

static void b64_init_once(void) {
  int k = 6;
  char bad[64];
  bad[0] = 0;
  pthread_mutex_lock(&avant_env_mu);
  {
    const char *v = getenv("AVANT_BASE64_CODEC");
    if (v && v[0]) {
      int i;
      k = -1;
      for (i = 0; i < 6; i++) {
        if (strcmp(v, b64_names[i]) == 0) {
          k = i;
        }
      }
      if (k < 0) {
        snprintf(bad, sizeof bad, "%s", v);
      }
    }
  }
  pthread_mutex_unlock(&avant_env_mu);
  if (k < 0) {
    fprintf(stderr, "avant runtime: AVANT_BASE64_CODEC=%s names no codec this runtime builds (plain, ssse3, sse41, sse42, avx, avx2)\n", bad);
    exit(2);
  }
  __atomic_store_n(&b64_forced, k, __ATOMIC_RELEASE);
}

avant_int avant_base64_codec(void) {
  int k = __atomic_load_n(&b64_forced, __ATOMIC_ACQUIRE);
  if (k < 0) {
    pthread_once(&b64_once, b64_init_once);
    k = __atomic_load_n(&b64_forced, __ATOMIC_ACQUIRE);
  }
  if (k < 6) {
    return k;
  }
  {
    int64_t f = avant_cpu_features();
    if (f & 32) {
      return 5;
    }
    if (f & 16) {
      return 4;
    }
    if (f & 4) {
      return 3;
    }
    if (f & 2) {
      return 2;
    }
    if (f & 1) {
      return 1;
    }
  }
  return 0;
}
