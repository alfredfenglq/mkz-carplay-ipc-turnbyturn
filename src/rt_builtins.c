/* IEEE-754 double <-> 64-bit integer runtime helpers for QNX 6.5 ARMv7 softfp
 * when linking with clang + ld.lld without host libgcc.a. */
#include <stdint.h>

double __floatundidf(uint64_t a) {
    if (a == 0) return 0.0;
    int sd = 64 - __builtin_clzll(a);
    int e = sd - 1;
    if (sd > 53) {
        if (sd != 55) {
            if (sd > 55) {
                a = (a >> (sd - 55)) | ((a & ((1ULL << (sd - 55)) - 1)) != 0);
            } else {
                a <<= 1;
            }
        }
        a |= (a & 4) != 0;
        a++;
        a >>= 2;
        if (a & (1ULL << 53)) { a >>= 1; e++; }
    } else {
        a <<= (53 - sd);
    }
    uint64_t bits = ((uint64_t)(e + 1023) << 52) | (a & 0x000fffffffffffffULL);
    double res;
    __builtin_memcpy(&res, &bits, sizeof(res));
    return res;
}

double __floatdidf(int64_t a) {
    if (a >= 0) return __floatundidf((uint64_t)a);
    return -__floatundidf((uint64_t)(-(uint64_t)a));
}

uint64_t __fixunsdfdi(double a) {
    uint64_t bits;
    __builtin_memcpy(&bits, &a, sizeof(bits));
    if (bits >> 63) return 0;
    int e = (int)((bits >> 52) & 0x7ff) - 1023;
    if (e < 0) return 0;
    if ((unsigned)e >= 64) return UINT64_MAX;
    uint64_t m = (bits & 0x000fffffffffffffULL) | (1ULL << 52);
    return e > 52 ? (m << (e - 52)) : (m >> (52 - e));
}

int64_t __fixdfdi(double a) {
    if (a < 0.0) return -(int64_t)__fixunsdfdi(-a);
    return (int64_t)__fixunsdfdi(a);
}
