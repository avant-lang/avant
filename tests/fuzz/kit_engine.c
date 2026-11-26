/* The fuzz kit's C half with the engine (tools/fuzz.sh links it with
 * libFuzzer): kit.c with LLVMFuzzerRunDriver called. */
#define AVANT_FUZZ_ENGINE 1
#include "kit.c"
