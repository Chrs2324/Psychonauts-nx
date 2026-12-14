/* cpp_pow_host_apply in whole-game builds with the sound DLLs: a result that underflows, to a
 * subnormal value or to +0, is answered with errno ERANGE; overflow and operands outside the
 * domain still stop. */
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#define SH2_WHOLE_GAME 1
#define SH2_SOUND_DLLS 1
#include "../../runtime/guest/crt_pow_hemisphere_fixture.h"
/* 1: answered (result in *result), 0: refused with the stack untouched, -1: anything else. */
static int answer(double base, double exponent, uint16_t control, double *result) {
    double stack[8] = {exponent, base, 12, 13, 14, 15, 16, 17}, saved[8];
    memcpy(saved, stack, sizeof stack);
    int top = 0;
    cpp_crt_errno = 0;
    if (!cpp_pow_host_apply(stack, &top, control))
        return top == 0 && !memcmp(saved, stack, sizeof stack) ? 0 : -1;
    if (top != 1 || stack[0] != exponent) return -1;
    for (unsigned k = 2; k < 8; k++) if (stack[k] != saved[k]) return -1;
    *result = stack[1];
    return 1;
}
int main(void) {
    (void)cpp_pow_hemisphere_apply;
    const double tenth = (double)0.1f; /* 0.10000000149011612, the game's constant at 0x702104 */
    double r = 0.0;
    /* The Switch log, 2026-12-14: ST(1) 0.10000000149011612 to the power ST(0) 312.1920166015625. */
    if (answer(tenth, 312.1920166015625, 0x27f, &r) != 1 || fpclassify(r) != FP_SUBNORMAL || cpp_crt_errno != 34) return 91;
    const float stored = (float)r; /* the caller's fstp dword at 0x6AE636 */
    if (stored != 0.0f || signbit(stored)) return 92;
    if (answer(tenth, 2087.0, 0x27f, &r) != 1 || r != 0.0 || signbit(r) || cpp_crt_errno != 34) return 93;
    if (answer(tenth, 2.0, 0x27f, &r) != 1 || !isnormal(r) || cpp_crt_errno != 0) return 94;
    if (answer(10.0, 400.0, 0x27f, &r) != 0) return 95;                        /* overflow */
    if (answer(-2.0, 2.0, 0x27f, &r) != 0 || answer(0.0, 2.0, 0x27f, &r) != 0) return 96;
    if (answer(tenth, NAN, 0x27f, &r) != 0 || answer(INFINITY, 2.0, 0x27f, &r) != 0) return 97;
    if (answer(tenth, 312.1920166015625, 0x37f, &r) != 0) return 98;           /* 64-bit precision */
    puts("pow underflow answered; overflow and other operands refused");
    return 0;
}
