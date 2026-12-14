#ifndef FW_TEST_H
#define FW_TEST_H
// Minimal test framework: CHECK macros count failures, tests are plain
// functions listed in test_main.c.

#include <math.h>
#include <stdio.h>

extern int g_checks;
extern int g_failures;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            ++g_failures;                                                                \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                     \
        }                                                                                \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                            \
    do {                                                                                 \
        ++g_checks;                                                                      \
        double _a = (double)(a), _b = (double)(b), _t = (double)(tol);                   \
        if (!(fabs(_a - _b) <= _t)) {                                                    \
            ++g_failures;                                                                \
            printf("  FAIL %s:%d: %s = %g, expected %g (+/- %g)\n", __FILE__, __LINE__, #a, \
                   _a, _b, _t);                                                          \
        }                                                                                \
    } while (0)

#endif
