/* The compiler's in-process LLVM: textual LLVM IR
 * in, an object file out, through the stable LLVM C API only.
 *
 * Linked into the compiler only, never into a user program:
 * tools/build-llvm.sh compiles this file against LLVM 22.1.8 (or, with
 * LLVM_CONFIG naming another, against LLVM 20, 21 or 23) and merges
 * it with the LLVM members it needs (and libstdc++, zlib, zstd) into one
 * relocatable object, runtime/build/avant_llvm.o, whose only global
 * definitions are the avant_llvm_* functions below. The compiler binds
 * them in compiler/llvm/glue.av; no LLVM type crosses that boundary: C
 * strings and ints go in, an int status comes out, and the message of the
 * last failure is read back as an Avant string.
 *
 * Status codes (the same in compiler/llvm/glue.av):
 *   0 ok, 1 target (no native target or target machine), 2 parse (the
 *   text or file is not valid IR), 3 verify (the module fails the
 *   verifier, in the verify mode, AVANT_VERIFY=1), 4 passes (the pipeline string is invalid or failed),
 *   5 emit (the object could not be written).
 *
 * Nothing here aborts the compiler: every step uses an error-returning
 * API, and LLVM's own fatal error path (which should not be reachable for
 * a verified module) is redirected to a one-line message and exit(70).
 */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <llvm-c/Core.h>
#include <llvm-c/Error.h>
#include <llvm-c/ErrorHandling.h>
#include <llvm-c/IRReader.h>
#include <llvm-c/Analysis.h>
#include <llvm-c/Target.h>
#include <llvm-c/TargetMachine.h>
#include <llvm-c/Transforms/PassBuilder.h>
#include <llvm-c/Support.h>

#include <llvm/Config/llvm-config.h>

#include "avant_rt.h"
#include "avant_gc.h"

/* Defined in the X86 target libraries; declared here because llvm-c/Target.h
 * only offers them through macros over every configured target. */
void LLVMInitializeX86TargetInfo(void);
void LLVMInitializeX86Target(void);
void LLVMInitializeX86TargetMC(void);
void LLVMInitializeX86AsmPrinter(void);
void LLVMInitializeX86AsmParser(void);

enum {
  AVANT_LLVM_OK = 0,
  AVANT_LLVM_TARGET = 1,
  AVANT_LLVM_PARSE = 2,
  AVANT_LLVM_VERIFY = 3,
  AVANT_LLVM_PASSES = 4,
  AVANT_LLVM_EMIT = 5
};

/* The last failure's message, owned here (malloc), one per thread. */
static _Thread_local char *g_error;
static int g_initialized;

static void set_error(const char *prefix, const char *msg) {
  size_t a = strlen(prefix);
  size_t b = msg ? strlen(msg) : 0;
  char *e = (char *)malloc(a + b + 1);
  free(g_error);
  g_error = e;
  if (!e) {
    return;
  }
  memcpy(e, prefix, a);
  if (b) {
    memcpy(e + a, msg, b);
  }
  e[a + b] = 0;
  /* LLVM messages often end in a newline; the caller adds its own. */
  while (b > 0 && (e[a + b - 1] == '\n' || e[a + b - 1] == ' ')) {
    b--;
    e[a + b] = 0;
  }
}

static void clear_error(void) {
  free(g_error);
  g_error = NULL;
}

static void on_fatal(const char *reason) {
  fprintf(stderr, "avant: internal LLVM error: %s\n", reason ? reason : "(no message)");
  fflush(stderr);
  exit(70);
}

/* A measurement knob for the layout tools, beside AVANT_CODE_SHIFT below:
 * AVANT_LOOP_ALIGN=16 or 64 aligns innermost loop headers to that many
 * bytes instead of 32, a second layout axis. With loops on 32 bytes, a loop
 * sits at offset 0 or 32 of its line whatever its function's shift, so the
 * sub-line layouts give an aligned loop two placements; on 16 it takes the
 * other two. Unset, empty or 32 changes nothing; any other value fails the
 * compile with a message (finish_module). */
static int g_loop_align = 0;

static int loop_align(void) {
  int align = __atomic_load_n(&g_loop_align, __ATOMIC_RELAXED);
  if (!align) {
    align = 32;
    pthread_mutex_lock(&avant_env_mu);
    {
      const char *v = getenv("AVANT_LOOP_ALIGN");
      if (v && v[0]) {
        align = strcmp(v, "16") == 0 ? 16 : strcmp(v, "32") == 0 ? 32 : strcmp(v, "64") == 0 ? 64 : -1;
      }
    }
    pthread_mutex_unlock(&avant_env_mu);
    __atomic_store_n(&g_loop_align, align, __ATOMIC_RELAXED);
  }
  return align;
}

/* Initializes the native (x86-64) target once. 0 or AVANT_LLVM_TARGET. */
int64_t avant_llvm_init(void) {
  if (!g_initialized) {
    LLVMInstallFatalErrorHandler(on_fatal);
    LLVMInitializeX86TargetInfo();
    LLVMInitializeX86Target();
    LLVMInitializeX86TargetMC();
    LLVMInitializeX86AsmPrinter();
    LLVMInitializeX86AsmParser();
    /* Code placement: innermost loop headers aligned
     * to 32 bytes (LLVM's x86 default is 16). With every function aligned
     * to 64 (place_functions below), a loop's offset within its 64-byte
     * line no longer depends on the code before it, and a short loop
     * (up to 32 bytes) never straddles a line: Etc::Sieve's 30-byte inner
     * loop cost 13% when it did. LLVM (20 to 23) offers no per-target-machine
     * setting for it in the C API (llc's -align-loops lives in its own
     * flags library), so it is this X86 option, set once per process;
     * the compiler compiles nothing else with this LLVM.
     *
     * Switches: a jump table only from 9 cases (LLVM's default is 4).
     * A dispatch of 4 to 8 cases on data the branch predictor cannot
     * learn (an interpreter's next operation, a parser's token kind) ran
     * far slower through the table's indirect jump than as LLVM's tree
     * of compares: 29% to 40% on two interpreter loops, 3% on a third,
     * at every code layout, for a few more instructions. Larger switches
     * keep their tables: no measurement covers them yet.
     *
     * Blocks: laid out by the ext-TSP model (LLVM's default is its
     * chain-based placement), which orders a function's blocks for fewer
     * taken branches and fetch lines along the hot paths. An interpreter's
     * dispatch through a tree of compares mispredicted a tenth as often
     * with it, at every code layout (Brainfuck::Array 63 to 87 million
     * mispredictions down to 6 to 9 million, 27% faster), where the
     * chain placement's misses changed by a third with the loop's
     * address. The model's search grows faster than the square of a
     * function's blocks, so a function of more than 4096 blocks keeps the
     * chain placement: an array literal nested 990 levels deep (about
     * 6,000 blocks in one function) took 13 s to compile with the model
     * and 5 s without it. Below the limit nothing changes: the LangArena
     * programs, the suite's programs and the compiler built --release
     * have the same code with and without it (a limit of 2048 moved
     * functions of the --release compiler). */
    {
      static const char *const argv[] = {"avant", "-x86-experimental-pref-innermost-loop-alignment=5", "-min-jump-table-entries=9", "-enable-ext-tsp-block-placement", "-ext-tsp-block-placement-max-blocks=4096"};
      static const char *const argv16[] = {"avant", "-x86-experimental-pref-innermost-loop-alignment=4", "-min-jump-table-entries=9", "-enable-ext-tsp-block-placement", "-ext-tsp-block-placement-max-blocks=4096"};
      static const char *const argv64[] = {"avant", "-x86-experimental-pref-innermost-loop-alignment=6", "-min-jump-table-entries=9", "-enable-ext-tsp-block-placement", "-ext-tsp-block-placement-max-blocks=4096"};
      int a = loop_align();
      LLVMParseCommandLineOptions(5, a == 16 ? argv16 : a == 64 ? argv64 : argv, "avant");
    }
    g_initialized = 1;
  }
  return AVANT_LLVM_OK;
}

static LLVMCodeGenOptLevel codegen_level(int32_t level) {
  switch (level) {
  case 0: return LLVMCodeGenLevelNone;
  case 1: return LLVMCodeGenLevelLess;
  case 3: return LLVMCodeGenLevelAggressive;
  default: return LLVMCodeGenLevelDefault;
  }
}

/* The CPU level of the code generated: set by
 * avant_llvm_set_cpu before a compile, read by finish_module. Only LLVM's
 * target machine sees it (its optimization and code generation): the
 * module text the emitter writes, which the fixed point compares, never
 * does. 1 is x86-64 itself ("generic"), 2-4 the psABI levels x86-64-v2 to
 * x86-64-v4, 5 the compiling machine's own CPU and features (native). */
static int32_t g_cpu = 1;

/* The highest x86-64 level this machine runs (1-4). */
int64_t avant_llvm_host_level(void) {
  __builtin_cpu_init();
  if (__builtin_cpu_supports("x86-64-v4")) {
    return 4;
  }
  if (__builtin_cpu_supports("x86-64-v3")) {
    return 3;
  }
  if (__builtin_cpu_supports("x86-64-v2")) {
    return 2;
  }
  return 1;
}

/* The level of the next compiles: 1-5 as above. 0 ok, 1 out of range. */
int64_t avant_llvm_set_cpu(int64_t level) {
  if (level < 1 || level > 5) {
    return 1;
  }
  g_cpu = level;
  return 0;
}

/* The instrumentation of the code generated, for checking a program and
 * the runtime together, never for shipping: set by
 * avant_llvm_set_sanitize before a compile (the compiler's internal
 * variable AVANT_CODE_SANITIZE, compiler/llvm/driver.av), read by
 * finish_module. 0 none; 1 AddressSanitizer; 2 ThreadSanitizer; 3
 * libFuzzer's feedback: SanitizerCoverage's inline 8-bit counters, its
 * table of their functions and the comparison hooks, with
 * AddressSanitizer. Every function the module defines gets the
 * sanitizer's attribute (its pass instruments only those), and the
 * sanitizer's passes run after the mode's pipeline, where clang runs
 * them. The module text the emitter writes never sees it. */
static int32_t g_sanitize = 0;

/* The mode of the next compiles: "" none, "address", "thread" or
 * "fuzzer". 0 ok, 1 an unknown mode. */
int64_t avant_llvm_set_sanitize(const char *mode) {
  static int coverage_options;
  int32_t m;
  if (!mode || !mode[0]) {
    m = 0;
  } else if (strcmp(mode, "address") == 0) {
    m = 1;
  } else if (strcmp(mode, "thread") == 0) {
    m = 2;
  } else if (strcmp(mode, "fuzzer") == 0) {
    m = 3;
  } else {
    return 1;
  }
  if (m == 3 && !coverage_options) {
    /* SanitizerCoverage reads its kind from LLVM's options, as clang's
     * -fsanitize=fuzzer-no-link sets them. */
    const char *argv[] = {"avant", "-sanitizer-coverage-level=3", "-sanitizer-coverage-inline-8bit-counters",
                          "-sanitizer-coverage-pc-table", "-sanitizer-coverage-trace-compares"};
    LLVMParseCommandLineOptions(5, argv, NULL);
    coverage_options = 1;
  }
  g_sanitize = m;
  return 0;
}

/* The sanitizer's attribute on every function the module defines. */
static void sanitize_functions(LLVMModuleRef mod) {
  const char *name = g_sanitize == 2 ? "sanitize_thread" : "sanitize_address";
  unsigned kind = LLVMGetEnumAttributeKindForName(name, strlen(name));
  LLVMContextRef ctx = LLVMGetModuleContext(mod);
  LLVMValueRef f;
  for (f = LLVMGetFirstFunction(mod); f; f = LLVMGetNextFunction(f)) {
    if (!LLVMIsDeclaration(f)) {
      LLVMAddAttributeAtIndex(f, LLVMAttributeFunctionIndex, LLVMCreateEnumAttribute(ctx, kind, 0));
    }
  }
}

/* Every program records the level its code needs (a module that defines
 * main): `__avant_cpu_level`, read at startup by the runtime
 * (avant_rt_traps.c, avant_cpu_check), which stops with a message naming
 * the flag to rebuild with on a CPU without it. A native build records the
 * compiling machine's level with 0x100 set. */
static void record_level(LLVMModuleRef mod) {
  LLVMValueRef fmain = LLVMGetNamedFunction(mod, "main");
  LLVMValueRef g;
  int32_t level = g_cpu == 5 ? (avant_llvm_host_level() | 0x100) : g_cpu;
  if (!fmain || LLVMIsDeclaration(fmain) || LLVMGetNamedGlobal(mod, "__avant_cpu_level")) {
    return;
  }
  g = LLVMAddGlobal(mod, LLVMInt32TypeInContext(LLVMGetModuleContext(mod)), "__avant_cpu_level");
  LLVMSetInitializer(g, LLVMConstInt(LLVMInt32TypeInContext(LLVMGetModuleContext(mod)), (unsigned long long)level, 0));
  LLVMSetGlobalConstant(g, 1);
  LLVMSetLinkage(g, LLVMExternalLinkage);
}

/* A measurement knob for the layout tools (tools/layout-check.sh):
 * AVANT_CODE_SHIFT=N, N from 1 to 63, starts every function placed below
 * N bytes into its 64-byte line (N bytes of nop before its entry, never
 * run), so each loop sits at another offset within its line while the
 * functions' order and the code itself stay the same. The function
 * permutations of the layout check move code by whole lines only, and a
 * loop's offset within its line decides some tasks' times on this
 * machine's CPUs (a branch-dense loop at offset 0 instead of 32 cost a
 * task 30%). Unset, empty or 0 changes nothing; any other value fails
 * the compile with a message (finish_module). */
static char g_code_shift_buf[8];
static const char *g_code_shift = NULL;
static pthread_once_t g_code_shift_once = PTHREAD_ONCE_INIT;
static int g_code_shift_bad = 0;

static void code_shift_init(void) {
  pthread_mutex_lock(&avant_env_mu);
  {
    const char *v = getenv("AVANT_CODE_SHIFT");
    if (v && v[0] && strcmp(v, "0") != 0) {
      char *end = NULL;
      long n = strtol(v, &end, 10);
      if (*end || n < 1 || n > 63 || v[0] == '+' || v[0] == '0') {
        g_code_shift_bad = 1;
      } else {
        size_t len = strlen(v);
        if (len < sizeof g_code_shift_buf) {
          memcpy(g_code_shift_buf, v, len + 1);
          g_code_shift = g_code_shift_buf;
        } else {
          g_code_shift_bad = 1;
        }
      }
    }
  }
  pthread_mutex_unlock(&avant_env_mu);
}

static const char *code_shift(void) {
  pthread_once(&g_code_shift_once, code_shift_init);
  return g_code_shift;
}

/* Code placement: every function the module defines,
 * except the cold ones (they go to .text.unlikely), starts on a 64-byte
 * boundary. The program's code is linked after the PLT, the runtime's
 * cold and start-up code and the C start files, and after the standard
 * library's own functions; any of them growing moved every hot loop by
 * 16-byte steps and moved tasks' times by up to 14% (the WP probe). A
 * 64-byte start keeps each function's lines and loop offsets the same
 * whatever comes before it. The runtime is built the same way
 * (runtime/build.sh, -falign-functions=64). Cost: about 1% of a
 * program's own code. */
static void place_functions(LLVMModuleRef mod) {
  unsigned cold = LLVMGetEnumAttributeKindForName("cold", 4);
  const char *shift = code_shift();
  for (LLVMValueRef f = LLVMGetFirstFunction(mod); f; f = LLVMGetNextFunction(f)) {
    if (LLVMIsDeclaration(f)) {
      continue;
    }
    if (cold && LLVMGetEnumAttributeAtIndex(f, LLVMAttributeFunctionIndex, cold)) {
      continue;
    }
    if (LLVMGetAlignment(f) < 64) {
      LLVMSetAlignment(f, 64);
    }
    if (shift) {
      LLVMAttributeRef a = LLVMCreateStringAttribute(LLVMGetModuleContext(mod), "patchable-function-prefix", 25, shift, (unsigned)strlen(shift));
      LLVMAddAttributeAtIndex(f, LLVMAttributeFunctionIndex, a);
    }
  }
}

/* Verify, run the pipeline, emit. Consumes nothing; the caller disposes. */
static int32_t finish_module(LLVMModuleRef mod, const char *passes, int32_t level, const char *obj_path) {
  char *msg = NULL;
  char *triple = NULL;
  LLVMTargetRef target = NULL;
  LLVMTargetMachineRef tm = NULL;
  int32_t status = AVANT_LLVM_OK;

  if (loop_align() < 0) {
    set_error("", "AVANT_LOOP_ALIGN must be 16, 32 or 64 bytes (or unset: 32)");
    return AVANT_LLVM_TARGET;
  }
  code_shift();
  if (g_code_shift_bad) {
    set_error("", "AVANT_CODE_SHIFT must be a number of bytes from 1 to 63 (or 0, unset: no shift)");
    return AVANT_LLVM_TARGET;
  }
  /* LLVM's verifier runs in the verify mode only (AVANT_VERIFY=1, which
   * the suite, the gate, tools/letters.sh and CI turn on): the module is
   * the emitter's, from MIR the verifier checked, and every change to the
   * compiler is verified over the whole corpus in that mode, so a user's
   * compile does not prove it again. */
  int do_verify;
  pthread_mutex_lock(&avant_env_mu);
  {
    const char *vm = getenv("AVANT_VERIFY");
    do_verify = vm && strcmp(vm, "1") == 0;
  }
  pthread_mutex_unlock(&avant_env_mu);
  if (do_verify && LLVMVerifyModule(mod, LLVMReturnStatusAction, &msg)) {
    set_error("", msg);
    LLVMDisposeMessage(msg);
    return AVANT_LLVM_VERIFY;
  }
  LLVMDisposeMessage(msg);
  msg = NULL;

  /* The module's own triple when it names one, else the host's. */
  const char *mt = LLVMGetTarget(mod);
  if (mt && mt[0]) {
    triple = LLVMCreateMessage(mt);
  } else {
    triple = LLVMGetDefaultTargetTriple();
    LLVMSetTarget(mod, triple);
  }
  if (LLVMGetTargetFromTriple(triple, &target, &msg)) {
    set_error("", msg);
    LLVMDisposeMessage(msg);
    LLVMDisposeMessage(triple);
    return AVANT_LLVM_TARGET;
  }
  /* The CPU level (g_cpu: generic x86-64, x86-64-v2 to v4, or the host's
   * CPU and features), position-independent code: the link is a default
   * PIE, as the myc-llvm objects were. */
  {
    static const char *names[] = {"generic", "generic", "x86-64-v2", "x86-64-v3", "x86-64-v4"};
    if (g_cpu == 5) {
      char *host = LLVMGetHostCPUName();
      char *features = LLVMGetHostCPUFeatures();
      tm = LLVMCreateTargetMachine(target, triple, host, features, codegen_level(level), LLVMRelocPIC, LLVMCodeModelDefault);
      if (features && features[0]) {
        /* A function-level target-features attribute replaces TargetFS in LLVM
         * rather than appending to it; prepend host TargetFS so masked-off
         * features (e.g. -avx512f) stay preserved under --cpu=native. */
        size_t flen = strlen(features);
        LLVMContextRef ctx = LLVMGetModuleContext(mod);
        for (LLVMValueRef fn = LLVMGetFirstFunction(mod); fn; fn = LLVMGetNextFunction(fn)) {
          LLVMAttributeRef attr = LLVMGetStringAttributeAtIndex(fn, LLVMAttributeFunctionIndex, "target-features", 15);
          if (attr) {
            unsigned vlen = 0;
            const char *val = LLVMGetStringAttributeValue(attr, &vlen);
            if (val && vlen > 0) {
              char *merged = (char *)malloc(flen + 1 + vlen + 1);
              if (merged) {
                memcpy(merged, features, flen);
                merged[flen] = ',';
                memcpy(merged + flen + 1, val, vlen);
                merged[flen + 1 + vlen] = '\0';
                LLVMRemoveStringAttributeAtIndex(fn, LLVMAttributeFunctionIndex, "target-features", 15);
                LLVMAddAttributeAtIndex(fn, LLVMAttributeFunctionIndex, LLVMCreateStringAttribute(ctx, "target-features", 15, merged, (unsigned)(flen + 1 + vlen)));
                free(merged);
              }
            }
          }
        }
      }
      LLVMDisposeMessage(host);
      LLVMDisposeMessage(features);
    } else {
      tm = LLVMCreateTargetMachine(target, triple, names[g_cpu], "", codegen_level(level), LLVMRelocPIC, LLVMCodeModelDefault);
    }
  }
  LLVMDisposeMessage(triple);
  record_level(mod);
  if (!tm) {
    set_error("", "cannot create a target machine");
    return AVANT_LLVM_TARGET;
  }
  const char *dl = LLVMGetDataLayoutStr(mod);
  if (!dl || !dl[0]) {
    LLVMTargetDataRef td = LLVMCreateTargetDataLayout(tm);
    LLVMSetModuleDataLayout(mod, td);
    LLVMDisposeTargetData(td);
  }

  char *san_passes = NULL;
  if (g_sanitize) {
    static const char *after[] = {"", "asan", "tsan-module,function(tsan)", "sancov-module,asan"};
    size_t n = (passes ? strlen(passes) : 0) + strlen(after[g_sanitize]) + 2;
    san_passes = (char *)malloc(n);
    if (!san_passes) {
      set_error("", "out of memory");
      LLVMDisposeTargetMachine(tm);
      return AVANT_LLVM_PASSES;
    }
    snprintf(san_passes, n, "%s%s%s", passes ? passes : "", passes && passes[0] ? "," : "", after[g_sanitize]);
    sanitize_functions(mod);
    passes = san_passes;
  }
  if (passes && passes[0]) {
    LLVMPassBuilderOptionsRef opts = LLVMCreatePassBuilderOptions();
    LLVMErrorRef err = LLVMRunPasses(mod, passes, tm, opts);
    LLVMDisposePassBuilderOptions(opts);
    if (err) {
      char *em = LLVMGetErrorMessage(err);
      set_error("", em);
      LLVMDisposeErrorMessage(em);
      status = AVANT_LLVM_PASSES;
    }
  }
  free(san_passes);

  if (status == AVANT_LLVM_OK) {
    place_functions(mod);
    if (LLVMTargetMachineEmitToFile(tm, mod, (char *)obj_path, LLVMObjectFile, &msg)) {
      set_error("", msg);
      status = AVANT_LLVM_EMIT;
    }
    LLVMDisposeMessage(msg);
  }
  LLVMDisposeTargetMachine(tm);
  return status;
}

static int32_t compile_buffer(LLVMMemoryBufferRef buf, const char *passes, int32_t level, const char *obj_path) {
  LLVMContextRef ctx = LLVMContextCreate();
  LLVMModuleRef mod = NULL;
  char *msg = NULL;
  int32_t status;
#if LLVM_VERSION_MAJOR >= 22
  /* LLVMParseIRInContext is deprecated since LLVM 22; its successor does
   * not take ownership of buf, so it is disposed here either way. */
  LLVMBool failed = LLVMParseIRInContext2(ctx, buf, &mod, &msg);
  LLVMDisposeMemoryBuffer(buf);
#else
  /* Takes ownership of buf, on success and on failure. */
  LLVMBool failed = LLVMParseIRInContext(ctx, buf, &mod, &msg);
#endif
  if (failed) {
    set_error("", msg);
    LLVMDisposeMessage(msg);
    LLVMContextDispose(ctx);
    return AVANT_LLVM_PARSE;
  }
  status = finish_module(mod, passes, level, obj_path);
  LLVMDisposeModule(mod);
  LLVMContextDispose(ctx);
  return status;
}

/* Compiles the textual IR file ll_path to the object obj_path: parse,
 * verify, run the new-pass-manager pipeline `passes` (empty: none), emit
 * with codegen level `level` (0 None, 1 Less, 2 Default, 3 Aggressive). */
int64_t avant_llvm_compile_file(const char *ll_path, const char *passes, int64_t level, const char *obj_path) {
  LLVMMemoryBufferRef buf = NULL;
  char *msg = NULL;
  clear_error();
  avant_llvm_init();
  if (LLVMCreateMemoryBufferWithContentsOfFile(ll_path, &buf, &msg)) {
    set_error("cannot read: ", msg);
    LLVMDisposeMessage(msg);
    return AVANT_LLVM_PARSE;
  }
  return compile_buffer(buf, passes, level, obj_path);
}

/* The same from IR text in memory; `name` labels it in messages. */
int64_t avant_llvm_compile_text(const char *text, const char *name, const char *passes, int64_t level, const char *obj_path) {
  clear_error();
  avant_llvm_init();
  LLVMMemoryBufferRef buf = LLVMCreateMemoryBufferWithMemoryRange(text, strlen(text), name, 1);
  return compile_buffer(buf, passes, level, obj_path);
}

/* gc-lint: holds nothing (S is C memory: LLVM's messages, a C buffer). */
static char *avant_string(const char *s) {
  size_t n = s ? strlen(s) : 0;
  char *p = avant_str_alloc((uint64_t)n);
  if (n) {
    memcpy(p, s, n);
  }
  p[n] = 0;
  avant_str_tag(p);
  return p;
}

/* The message of this thread's last failure, as an Avant string ("" when
 * the last call succeeded). */
char *avant_llvm_error(void) {
  return avant_string(g_error ? g_error : "");
}

/* The linked LLVM's version, "22.1.8" (or that of the LLVM_CONFIG it was built against). */
char *avant_llvm_version(void) {
  unsigned major = 0, minor = 0, patch = 0;
  char buf[48];
  LLVMGetVersion(&major, &minor, &patch);
  snprintf(buf, sizeof buf, "%u.%u.%u", major, minor, patch);
  return avant_string(buf);
}

/* The text of a double constant in LLVM IR: the
 * shortest decimal `d.ddd…e±XX` that reads back as exactly the same bits
 * (at most 17 significant digits always do), a form every LLVM from 20 on
 * parses (LLVM 23 deprecates, and 24 removes, the `0x` + 16 hex digits form
 * the emitter wrote before); a NaN or an infinity, which have no decimal,
 * as `bitcast (i64 BITS to double)`. -0.0 keeps its sign ("-0.0e+00"). */
char *avant_llvm_f64_text(int64_t bits) {
  char buf[64];
  double v;
  int p;
  memcpy(&v, &bits, sizeof v);
  if (((uint64_t)bits >> 52 & 0x7ff) == 0x7ff) {
    snprintf(buf, sizeof buf, "bitcast (i64 %lld to double)", (long long)bits);
    return avant_string(buf);
  }
  for (p = 1; p <= 17; p++) {
    double back;
    snprintf(buf, sizeof buf, "%.*e", p, v);
    back = strtod(buf, NULL);
    if (memcmp(&back, &v, sizeof v) == 0) {
      break;
    }
  }
  return avant_string(buf);
}
