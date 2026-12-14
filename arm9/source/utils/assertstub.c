// Replacement for newlib's __assert_func.
// newlib's version prints the failed assertion with fiprintf() to stderr and then abort()s. On the 3DS stderr is the null
// device (nothing was ever shown), but the call drags the whole integer printf engine (_vfiprintf_r and friends, ~9 KB)
// into the ARM9 code region, which is full. This version keeps the observable behaviour (abort) and drops the dead print.
// Callers: qrcodegen, Lua, newlib's strtod. License: GPLv2 (same as GodMode9).
#include <stdlib.h>

void __attribute__((noreturn)) __assert_func(const char* file, int line, const char* func, const char* expr) {
    (void) file; (void) line; (void) func; (void) expr;
    abort();
}
