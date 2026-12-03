/* An LD_PRELOAD shim for tests/cases/test_std_http_safety.av:
 * clock_gettime(CLOCK_REALTIME) answers an hour early,
 * as if the wall clock had been stepped back between the moment a
 * deadline is read and the moment it is waited for. A deadline read
 * from the wall clock and waited for on it then lies an hour in the
 * past and the wait ends at once; one read from CLOCK_MONOTONIC and
 * waited for on it is unaffected. Built with
 * cc -shared -fPIC -o clock_step.so clock_step.c */
#define _GNU_SOURCE
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/* The real clock is read by the system call itself, not looked up with
 * dlsym: a sanitizer's allocator reads the clock while it allocates, and
 * a dlsym made inside malloc fails there. */
int clock_gettime(clockid_t clk, struct timespec *ts) {
  int rc = (int)syscall(SYS_clock_gettime, clk, ts);
  if (rc == 0 && clk == CLOCK_REALTIME) {
    ts->tv_sec -= 3600;
  }
  return rc;
}
