/* The fuzz kit's C half: a target program (tests/fuzz/NAME/target.av,
 * through tests/fuzz/kit.av) hands its Avant callback to libFuzzer here,
 * and names the input it replays so that a trap or a failed property says
 * which file it was.
 *
 * Built with AVANT_FUZZ_ENGINE defined (tests/fuzz/kit_engine.c, which
 * tools/fuzz.sh links against the runtime's fuzzer copy and libFuzzer),
 * avant_fuzz_drive runs LLVMFuzzerRunDriver with the arguments the
 * program was given. Built without it (the suite's replay), avant_fuzz_drive
 * says the target was not built for the engine and returns 2: the replay itself is Avant
 * (kit.av), and needs no engine and no sanitizer. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long (*g_cb)(const uint8_t *, long);
static char g_current[4096];
static int g_replaying;
static int g_reported;

static void report_current(void) {
  if (g_replaying && g_current[0] && !g_reported) {
    g_reported = 1;
    fprintf(stderr, "fuzz: the program ended while replaying %s\n", g_current);
  }
}

/* The input being replayed (a path), or "" when the replay ended. */
void avant_fuzz_current(const char *name) {
  if (!g_replaying) {
    g_replaying = 1;
    atexit(report_current);
  }
  snprintf(g_current, sizeof g_current, "%s", name ? name : "");
}

/* A property did not hold: say which and abort, so that libFuzzer keeps
 * the input as a crash and the replay ends with a signal's status. */
void avant_fuzz_fail(const char *what) {
  fprintf(stderr, "fuzz: property failed: %s\n", what ? what : "?");
  report_current();
  fflush(stderr);
  abort();
}

#ifdef AVANT_FUZZ_ENGINE
int LLVMFuzzerRunDriver(int *argc, char ***argv, int (*cb)(const uint8_t *, size_t));

/* Under the collector's check modes (AVANT_GC_VERIFY, AVANT_GC_STRESS)
 * the runtime stops a program whose new string or byte object holds a
 * word of eight 0xdb bytes, the poison its holes are filled with, taking
 * it for a payload the allocation did not zero; until that check reads
 * past the bytes of byte objects, an input holding such a run is not run
 * in those modes (the plain modes run it). */
static int g_checks = -1;

static int check_mode(void) {
  if (g_checks < 0) {
    const char *v = getenv("AVANT_GC_VERIFY");
    const char *st = getenv("AVANT_GC_STRESS");
    g_checks = (v && *v && strcmp(v, "0") != 0) || (st && *st && strcmp(st, "0") != 0);
  }
  return g_checks;
}

static int poison_run(const uint8_t *d, size_t n) {
  size_t run = 0;
  for (size_t i = 0; i < n; i++) {
    run = d[i] == 0xdb ? run + 1 : 0;
    if (run >= 8) {
      return 1;
    }
  }
  return 0;
}

static int tramp(const uint8_t *data, size_t n) {
  if (check_mode() && poison_run(data, n)) {
    return -1;
  }
  return (int)g_cb(data, (long)n);
}

/* args: the program's arguments after its name, one per line. */
long avant_fuzz_drive(long (*cb)(const uint8_t *, long), const char *prog, const char *args) {
  static char *argv_store[256];
  static char buf[16384];
  int argc = 0;
  snprintf(buf, sizeof buf, "%s", args ? args : "");
  argv_store[argc++] = (char *)(prog ? prog : "fuzz");
  char *p = buf;
  while (*p && argc < 255) {
    char *nl = strchr(p, '\n');
    if (nl) {
      *nl = 0;
    }
    if (*p) {
      argv_store[argc++] = p;
    }
    if (!nl) {
      break;
    }
    p = nl + 1;
  }
  argv_store[argc] = NULL;
  char **argv = argv_store;
  g_cb = cb;
  return LLVMFuzzerRunDriver(&argc, &argv, tramp);
}
#else
long avant_fuzz_drive(long (*cb)(const uint8_t *, long), const char *prog, const char *args) {
  (void)cb;
  (void)args;
  fprintf(stderr, "%s: built without the fuzzing engine; give --replay PATH... (tools/fuzz.sh builds it with the engine)\n", prog ? prog : "fuzz");
  return 2;
}
#endif
